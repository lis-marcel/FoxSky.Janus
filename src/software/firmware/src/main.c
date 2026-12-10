/*
 * main.c – punkt startowy firmware'u Janusa.
 *
 * app_main inicjalizuje moduły i oddaje decyzje modułowi core.
 * Do kawałka 3 modułu io (LED-y) zostaje tu tymczasowe mruganie LED3.
 */
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "pins.h"
#include "adc_shared.h"
#include "core.h"
#include "io.h"
#include "lock_ctrl.h"

static const char *TAG = "janus";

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

static void leds_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_LED1) | (1ULL << PIN_LED2) | (1ULL << PIN_LED3),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_set_level(PIN_LED1, LED_OFF);
    gpio_set_level(PIN_LED2, LED_OFF);
    gpio_set_level(PIN_LED3, LED_OFF);
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

void app_main(void)
{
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
    ESP_ERROR_CHECK(core_start());

    leds_init();
    ESP_LOGI(TAG, "Janus firmware, etap 1: X1 zamyka, X2 otwiera (po puszczeniu), "
                  "wciśnięcie w ruchu przerywa");

    /* TYMCZASOWE do kawałka 3 io: LED3 zmienia stan co 0,5 s jako znak,
     * że program działa. */
    bool led_on = false;
    for (;;) {
        led_on = !led_on;
        gpio_set_level(PIN_LED3, led_on ? LED_ON : LED_OFF);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
