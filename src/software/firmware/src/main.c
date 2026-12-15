/*
 * main.c – punkt startowy firmware'u Janusa.
 *
 * app_main inicjalizuje moduły i oddaje decyzje modułowi core, po czym
 * się kończy: dalej pracują zadania modułów.
 */
#include "esp_log.h"
#include "nvs_flash.h"

#include "adc_shared.h"
#include "auth.h"
#include "ble_link.h"
#include "calib.h"
#include "core.h"
#include "io.h"
#include "lock_ctrl.h"

static const char *TAG = "janus";

/*
 * TYMCZASOWE, dopóki kalibracji nie da się uruchomić przyciskami: punkty zamka
 * bazowego dla zamka bez wpisu w NVS, żeby napęd działał jak dotąd. Z tolerancją 200 mV krańce są tam, gdzie były: zamknięty do
 * 200 mV, otwarty od 3100 mV. Punkt jednego przekręcenia jest obliczony, a nie
 * zmierzony: jeden obrót gałki (ok. 1170 mV) od najwyższego odczytu (3210 mV).
 */
static const lock_points_t k_base_points = {
    .unlocked_mv = 3300,
    .single_mv = 2040,
    .locked_mv = 0,
};

/*
 * Liczby zamka bazowego, z których wynikają poniższe wartości (pełna droga
 * 2,75 obrotu gałki, przełożenie 1:3,64, ok. 1170 mV na obrót): protocol.md,
 * Pozycja gałki.
 *
 * Krańce mogą leżeć przy obu końcach skali, więc zakres poprawnych odczytów
 * obejmuje wszystko. Odłączony potencjometr (ok. 8 mV) wykrywa osobna próba
 * w lock_ctrl.
 *
 * TYMCZASOWE są nadal kierunek i czas sprzęgła, do sprawdzenia z przekładnią.
 */
static const lock_ctrl_config_t k_lock_cfg = {
    .pot_tolerance_mv = 200,
    .pot_valid_min_mv = 0,
    .pot_valid_max_mv = 3400,
    .forward_increases_pot = false,
    /* Zmierzone na drzwiach: 2 obroty gałki trwają ok. 7 s, czyli ok. 330 mV/s
     * na potencjometrze i ok. 100 mV w jednym oknie. Próg 20 mV przepuszcza
     * więc nawet ruch pięć razy wolniejszy (rozruch, przeskoki mechanizmu). */
    .stall_window_ms = 300,
    .stall_min_progress_mv = 20,
    .isen_limit_mv = 0,         /* ISEN zwarte do masy: pomiar prądu wyłączony */
    .isen_blanking_ms = 0,
    /* Zmierzone: narastanie +12V z 3,6 do 12 V trwa ok. 2,8 ms (bez obciążenia).
     * 10 ms to najkrótsze sensowne czekanie przy takcie FreeRTOS 10 ms. */
    .boost_settle_ms = 10,
    .clutch_engage_ms = 100,
    /* Ostatnia linia obrony, gdy postęp jest, ale za wolny. Droga między
     * progami trwa ok. 9 s; reszta to zapas na ruch wolniejszy o 1/4. Ta sama
     * liczba jest w protocol.md, bo telefon czeka na wynik niewiele dłużej. */
    .motion_timeout_ms = 13000,
};

void app_main(void)
{
    /*
     * NVS trzyma tożsamość zamka i listę użytkowników. Przy błędzie nie
     * kasujemy partycji, jak robią przykłady ESP-IDF: zniknęłyby bez śladu
     * klucz zamka i właściciel. Lepiej, żeby błąd był widoczny w logu.
     */
    ESP_ERROR_CHECK(nvs_flash_init());
    /*
     * auth przed adc_shared: przy pierwszym starcie generuje klucz z entropią
     * z SAR ADC (bootloader_random_enable), co przestawia przetwornik.
     * adc_shared_init konfiguruje go potem od nowa.
     */
    ESP_ERROR_CHECK(auth_init());

    /*
     * ADC1 to jeden przetwornik dla POT, ISEN i VBAT. Jednostkę i mutex
     * trzyma adc_shared, więc startuje przed modułami, które czytają ADC.
     * Zanim lock_ctrl_init ustawi wyjścia, napęd i tak stoi: R30 i R21
     * ściągają BOOST_EN i bramkę sprzęgła do masy, DRV8251 ściąga IN1/IN2
     * wewnętrznymi 100k, a bez przetwornicy na +12V jest ok. 3,6 V, poniżej
     * progu UVLO DRV8251 (min. 4,15 V).
     */
    ESP_ERROR_CHECK(adc_shared_init());

    /* Kolejność z core.h: kolejka przed modułami, zadanie core po nich. */
    ESP_ERROR_CHECK(core_init());
    ESP_ERROR_CHECK(lock_ctrl_init(&k_lock_cfg, core_on_motion_done, NULL));
    /* Bez ESP_ERROR_CHECK: zamek bez kalibracji ma działać dalej (BLE, przyciski),
     * tylko bez ruchu. Przyczynę loguje calib. */
    if (calib_load() != ESP_OK) {
        ESP_ERROR_CHECK(lock_ctrl_set_points(&k_base_points));      /* TYMCZASOWE */
    }
    ESP_ERROR_CHECK(io_init(core_on_io_event, NULL));
    /* lock_id do reklam bierze main z auth, więc ble_link nie zależy od auth. */
    uint8_t lock_id[PROTO_LOCK_ID_LEN];
    auth_lock_id(lock_id);
    ESP_ERROR_CHECK(ble_link_init(lock_id, core_on_ble_event, NULL));
    ESP_ERROR_CHECK(core_start());

    ESP_LOGI(TAG, "Janus firmware, etap 1: X1 zamyka, X2 otwiera (po puszczeniu), "
                  "wciśnięcie w ruchu przerywa");
}
