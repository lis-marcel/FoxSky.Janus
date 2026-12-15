/*
 * calib.c – kalibracja gałki: kolejność kroków, sprawdzanie punktów, NVS.
 */
#include "calib.h"

#include <stdlib.h>             /* abs() */
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"
#include "nvs.h"

#include "lock_ctrl.h"

static const char *TAG = "calib";

/* Ten sam namespace co auth: to jeden zestaw danych zamka. Każdy moduł ma
 * własny uchwyt i własne klucze. */
#define NVS_NAMESPACE   "janus"
#define KEY_POINTS      "knob_points"
/* Jeden odczyt pozycji trwa 12–22 ms (próba podłączenia i pomiar), więc seria
 * obejmuje co najmniej 0,1 s: tyle wystarczy, żeby zauważyć kręcenie gałką. */
#define READS           10
/* Szum uśrednionego odczytu to kilka mV, a 20 mV to ok. 6 stopni gałki. */
#define MAX_SPREAD_MV   20
/* Musi być większy niż dwie tolerancje lock_ctrl (2 * 200 mV), bo inaczej
 * strefy sąsiednich punktów by się zachodziły. To ok. 0,4 obrotu gałki, a
 * prawdziwe punkty dzieli cały obrót, więc uczciwego punktu nie odrzuci. */
#define MIN_GAP_MV      500

/* Układ wpisu w NVS. Trzy pola uint16_t, więc kompilator nie wstawi wypełnienia. */
_Static_assert(sizeof(lock_points_t) == 6, "punkty w NVS mają 6 B");

static nvs_handle_t s_nvs;
static bool s_active;
static calib_step_t s_step;
/* Punkty zebrane w tej kalibracji. Osobno od punktów w lock_ctrl, żeby
 * przerwana kalibracja niczego nie zmieniła. */
static lock_points_t s_new;

static const char *step_name(calib_step_t step)
{
    switch (step) {
    case CALIB_STEP_UNLOCKED: return "otwarty";
    case CALIB_STEP_SINGLE:   return "jedno przekręcenie";
    case CALIB_STEP_LOCKED:   return "zamknięty";
    }
    return "?";
}

/* Średnia z serii odczytów, o ile gałka w tym czasie stała. Gałkę trzyma ręka,
 * więc pojedynczy odczyt mógłby trafić w połowę ruchu. */
static bool knob_read_steady(uint16_t *mv)
{
    uint16_t min = UINT16_MAX;
    uint16_t max = 0;
    uint32_t sum = 0;
    for (int i = 0; i < READS; i++) {
        lock_pos_t pos;
        uint16_t v;
        if (lock_ctrl_read_position(&pos, &v) != ESP_OK || pos == LOCK_POS_FAULT) {
            ESP_LOGW(TAG, "brak wiarygodnego odczytu potencjometru");
            return false;
        }
        min = v < min ? v : min;
        max = v > max ? v : max;
        sum += v;
    }
    if (max - min > MAX_SPREAD_MV) {
        ESP_LOGW(TAG, "gałka się rusza: %u–%u mV", min, max);
        return false;
    }
    *mv = (uint16_t)(sum / READS);
    return true;
}

/* Wszystkie trzy punkty w jednym wpisie: NVS podmienia wpis w całości, więc
 * po zaniku zasilania zostaje albo stary, albo nowy komplet, nigdy mieszanka. */
static esp_err_t points_save(const lock_points_t *points)
{
    ESP_RETURN_ON_ERROR(nvs_set_blob(s_nvs, KEY_POINTS, points, sizeof(*points)), TAG,
                        "zapis punktów");
    return nvs_commit(s_nvs);
}

esp_err_t calib_load(void)
{
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &s_nvs), TAG, "nvs_open");
    lock_points_t points;
    size_t len = sizeof(points);
    const esp_err_t err = nvs_get_blob(s_nvs, KEY_POINTS, &points, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        /* Zwykły stan nowego zamka, więc ostrzeżenie, a nie błąd. */
        ESP_LOGW(TAG, "zamek nieskalibrowany");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_RETURN_ON_ERROR(err, TAG, "odczyt punktów");
    ESP_RETURN_ON_FALSE(len == sizeof(points), ESP_ERR_INVALID_SIZE, TAG, "zły rozmiar wpisu");
    /* Wartości sprawdza lock_ctrl i to on loguje przyjęte albo odrzucone punkty. */
    return lock_ctrl_set_points(&points);
}

void calib_start(void)
{
    s_active = true;
    s_step = CALIB_STEP_UNLOCKED;
    ESP_LOGI(TAG, "start, ustaw gałkę: %s", step_name(s_step));
}

/* Odrzuca drugie naciśnięcie bez przekręcenia gałki. */
static bool far_enough(uint16_t mv, uint16_t previous_mv)
{
    if (abs((int)mv - (int)previous_mv) >= MIN_GAP_MV) {
        return true;
    }
    ESP_LOGW(TAG, "%s: %u mV, za blisko poprzedniego punktu", step_name(s_step), mv);
    return false;
}

/* Każdy punkt porównujemy z poprzednim od razu, a nie na końcu: użytkownik widzi
 * błąd przy tym położeniu gałki, które trzeba poprawić. */
calib_result_t calib_capture(void)
{
    uint16_t mv;
    if (!s_active || !knob_read_steady(&mv)) {
        return CALIB_REJECTED;
    }
    ESP_LOGI(TAG, "%s: %u mV", step_name(s_step), mv);
    switch (s_step) {
    case CALIB_STEP_UNLOCKED:
        s_new.unlocked_mv = mv;
        s_step = CALIB_STEP_SINGLE;
        break;
    case CALIB_STEP_SINGLE:
        if (!far_enough(mv, s_new.unlocked_mv)) {
            return CALIB_REJECTED;
        }
        s_new.single_mv = mv;
        s_step = CALIB_STEP_LOCKED;
        break;
    case CALIB_STEP_LOCKED:
        if (!far_enough(mv, s_new.single_mv)) {
            return CALIB_REJECTED;
        }
        /* Napięcie ma się zmieniać cały czas w jedną stronę: cofnięcie gałki
         * znaczy, że któryś z punktów nie był tym, o który prosił zamek. */
        if ((mv > s_new.single_mv) != (s_new.single_mv > s_new.unlocked_mv)) {
            ESP_LOGW(TAG, "gałka przekręcona w złą stronę");
            return CALIB_REJECTED;
        }
        s_new.locked_mv = mv;
        /* Najpierw NVS: punkty, na których zamek działa, mają przetrwać restart. */
        if (points_save(&s_new) != ESP_OK || lock_ctrl_set_points(&s_new) != ESP_OK) {
            return CALIB_SAVE_FAILED;
        }
        s_active = false;
        return CALIB_DONE;
    }
    ESP_LOGI(TAG, "ustaw gałkę: %s", step_name(s_step));
    return CALIB_NEXT;
}

void calib_cancel(void)
{
    if (s_active) {
        s_active = false;
        ESP_LOGI(TAG, "przerwana, punkty bez zmian");
    }
}

bool calib_active(void)
{
    return s_active;
}

calib_step_t calib_step(void)
{
    return s_step;
}
