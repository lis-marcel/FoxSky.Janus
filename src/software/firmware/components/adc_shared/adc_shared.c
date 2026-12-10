/*
 * adc_shared.c – wspólny ADC1: jednostka, kalibracja wejść, odczyt pod mutexem.
 *
 * Kod kanału, kalibracji i uśredniania pochodzi z lock_ctrl. Przeniesiony tutaj,
 * żeby io czytało VBAT tym samym odczytem i pod tą samą blokadą co POT.
 */
#include "adc_shared.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"

static const char *TAG = "adc_shared";

/* Pojedynczy odczyt ADC w C6 szumi na kilka mV; średnia z kilku próbek
 * wystarcza, a trwa ułamek milisekundy. */
#define ADC_SAMPLES     8
/* Jedyne tłumienie obejmujące pełny zakres napięć z potencjometru.
 * VBAT po dzielniku 1M/1M (1,5–2,1 V) też się w nim mieści. */
#define ADC_ATTEN       ADC_ATTEN_DB_12
/* Dwa takty, czyli co najmniej 10 ms. Przy jednym takcie limit mógłby minąć
 * po ułamku milisekundy, gdy czekanie zaczyna się tuż przed przerwaniem
 * zegara. Jeden odczyt trwa ułamek milisekundy, więc to duży zapas.
 * Czekanie bez limitu byłoby groźne: pętla ruchu stanęłaby z włączonym
 * silnikiem, a limit czasu ruchu sprawdza właśnie ta pętla. */
#define LOCK_TIMEOUT_TICKS  2

static adc_oneshot_unit_handle_t s_unit;
/* Mutex, a nie semafor binarny: zadanie trzymające mutex dziedziczy priorytet
 * zadania, które na niego czeka. Gdy lock_ctrl czeka na odczyt VBAT z io,
 * io dokończy go z priorytetem lock_ctrl i nie wywłaszczy go nic pośredniego. */
static SemaphoreHandle_t s_lock;

esp_err_t adc_shared_init(void)
{
    /* s_lock jest ostatnim krokiem init, więc służy też za znacznik „gotowy”. */
    ESP_RETURN_ON_FALSE(s_lock == NULL, ESP_ERR_INVALID_STATE, TAG, "już zainicjalizowany");
    const adc_oneshot_unit_init_cfg_t cfg = { .unit_id = ADC_UNIT_1 };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&cfg, &s_unit), TAG, "jednostka ADC1");
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "mutex");
    return ESP_OK;
}

esp_err_t adc_shared_input_init(gpio_num_t pin, adc_input_t *in)
{
    ESP_RETURN_ON_FALSE(in, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_INVALID_STATE, TAG, "brak init");

    adc_unit_t unit;
    /* Kanał wyznaczamy z numeru pinu, żeby jedynym źródłem pinów był pins.h. */
    ESP_RETURN_ON_ERROR(adc_oneshot_io_to_channel(pin, &unit, &in->chan), TAG,
                        "GPIO%d nie jest wejściem ADC", pin);
    ESP_RETURN_ON_FALSE(unit == ADC_UNIT_1, ESP_ERR_INVALID_ARG, TAG,
                        "GPIO%d nie należy do ADC1", pin);

    const adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    /* Pod mutexem, choć init zwykle biegnie przed jakimkolwiek odczytem:
     * wtedy zasada „każdy dostęp do ADC1 pod mutexem” nie ma wyjątków. */
    if (xSemaphoreTake(s_lock, LOCK_TIMEOUT_TICKS) != pdTRUE) {
        ESP_LOGE(TAG, "ADC1 zajęty za długo");
        return ESP_ERR_TIMEOUT;
    }
    const esp_err_t err = adc_oneshot_config_channel(s_unit, in->chan, &chan_cfg);
    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_ERROR(err, TAG, "konfiguracja kanału GPIO%d", pin);

    /* C6 kompensuje przesunięcie zera osobno dla każdego kanału,
     * dlatego każde wejście ma własny uchwyt kalibracji. */
    const adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = in->chan,
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    return adc_cali_create_scheme_curve_fitting(&cali_cfg, &in->cali);
}

/* Wynik w mV po kalibracji, nie surowe kody ADC: progi w modułach są w mV,
 * więc nie zależą od egzemplarza układu. */
esp_err_t adc_shared_read_mv(const adc_input_t *in, uint16_t *out_mv)
{
    ESP_RETURN_ON_FALSE(in && out_mv, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_INVALID_STATE, TAG, "brak init");

    if (xSemaphoreTake(s_lock, LOCK_TIMEOUT_TICKS) != pdTRUE) {
        ESP_LOGE(TAG, "ADC1 zajęty za długo");
        return ESP_ERR_TIMEOUT;
    }
    /* Mutex trzymamy przez wszystkie próbki, żeby średnia pochodziła z jednego
     * kanału bez przerw. Pętla kończy się na pierwszym błędzie zamiast wyjść
     * przez ESP_RETURN_ON_ERROR, bo takie wyjście pominęłoby oddanie mutexu. */
    int sum = 0;    /* int wystarcza: 8 próbek po najwyżej ok. 3300 mV to ok. 26 400 */
    esp_err_t err = ESP_OK;
    for (int i = 0; i < ADC_SAMPLES && err == ESP_OK; i++) {
        int mv = 0;
        err = adc_oneshot_get_calibrated_result(s_unit, in->cali, in->chan, &mv);
        sum += mv;
    }
    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_ERROR(err, TAG, "odczyt ADC");

    *out_mv = (uint16_t)(sum / ADC_SAMPLES);
    return ESP_OK;
}
