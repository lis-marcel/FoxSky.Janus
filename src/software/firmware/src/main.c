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
#include "core.h"
#include "io.h"
#include "lock_ctrl.h"

static const char *TAG = "janus";

/* TYMCZASOWE: test auth bez telefonu (auth_selftest.c), do usunięcia z ble_link. */
void auth_selftest_run(void);

/* TYMCZASOWE, do integracji z core (kawałek 3 ble_link): odpowiedzi na niby,
 * żeby sprawdzić ramki z nRF Connect bez podpisów. Wołane z zadania NimBLE. */
static void ble_event_test(const ble_link_event_t *ev, void *ctx)
{
    (void)ctx;
    static const uint8_t payload[PROTO_RSP_PAYLOAD_MAX_LEN] = { 0xAA, 0xBB, 0xCC };
    const unsigned long id = (unsigned long)ev->conn_id;
    if (ev->type != BLE_LINK_EV_FRAME) {
        ESP_LOGI(TAG, "ble_link: zdarzenie %d, połączenie %lu", ev->type, id);
        return;
    }
    ESP_LOGI(TAG, "ble_link: ramka 0x%02X, %u B, połączenie %lu", ev->frame.type,
             ev->frame.len, id);
    switch (ev->frame.type) {
    case PROTO_FRAME_HELLO:
        ble_link_send(ev->conn_id, PROTO_FRAME_CHALLENGE, payload, PROTO_NONCE_LEN);
        /* Nikt już nie czeka, więc druga odpowiedź ma dać ESP_ERR_INVALID_STATE. */
        ESP_LOGI(TAG, "druga odpowiedź: %s", esp_err_to_name(
                 ble_link_send(ev->conn_id, PROTO_FRAME_CHALLENGE, payload, PROTO_NONCE_LEN)));
        break;
    case PROTO_FRAME_COMMAND:       /* największa możliwa ramka: 234 B */
        ble_link_send(ev->conn_id, PROTO_FRAME_RESULT, payload, sizeof(payload));
        break;
    case PROTO_FRAME_PAIR_REQ:      /* bez odpowiedzi: następna ramka ma zerwać połączenie */
        break;
    default:                        /* PAIR_CONFIRM: zerwanie na polecenie core */
        ble_link_disconnect(ev->conn_id);
        break;
    }
}

/*
 * TYMCZASOWE wartości do pierwszego uruchomienia: krańców jeszcze nie znamy,
 * ruchu w tym kawałku nie ma, więc niczym nie ryzykujemy. Po pomiarze
 * wpisujemy tu prawdziwe krańce i zakres poprawnych odczytów.
 */
static const lock_ctrl_config_t k_lock_cfg = {
    .pot_locked_mv = 1000,
    .pot_unlocked_mv = 2000,
    .pot_tolerance_mv = 50,
    .pot_valid_min_mv = 150,
    .pot_valid_max_mv = 3050,
    .forward_increases_pot = true,
    .stall_window_ms = 300,
    .stall_min_progress_mv = 20,
    .isen_limit_mv = 0,         /* ISEN zwarte do masy: pomiar prądu wyłączony */
    .isen_blanking_ms = 0,
    /* Zmierzone: narastanie +12V z 3,6 do 12 V trwa ok. 2,8 ms (bez obciążenia).
     * 10 ms to najkrótsze sensowne czekanie przy takcie FreeRTOS 10 ms. */
    .boost_settle_ms = 10,
    .clutch_engage_ms = 100,
    .motion_timeout_ms = 3000,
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
    /* TYMCZASOWE: ok. 8 s przed startem reszty. Napęd w tym czasie stoi,
     * z tych samych powodów co przed lock_ctrl_init (komentarz niżej). */
    auth_selftest_run();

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
    ESP_ERROR_CHECK(io_init(core_on_io_event, NULL));
    /* lock_id do reklam bierze main z auth, więc ble_link nie zależy od auth. */
    uint8_t lock_id[PROTO_LOCK_ID_LEN];
    auth_lock_id(lock_id);
    ESP_ERROR_CHECK(ble_link_init(lock_id, ble_event_test, NULL));
    ESP_ERROR_CHECK(core_start());

    ESP_LOGI(TAG, "Janus firmware, etap 1: X1 zamyka, X2 otwiera (po puszczeniu), "
                  "wciśnięcie w ruchu przerywa");
}
