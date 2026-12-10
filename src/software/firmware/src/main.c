/*
 * main.c – punkt startowy firmware'u Janusa.
 *
 * app_main inicjalizuje moduły i oddaje decyzje modułowi core.
 * Do czasu modułu io zostaje tu tymczasowa pętla przycisków i mruganie LED1.
 */
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

#include "pins.h"
#include "core.h"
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
    .isen_limit_mv = 0,         /* IPROPI zwarte do masy: pomiar prądu wyłączony */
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

/* TYMCZASOWE do czasu modułu io, który przejmie przyciski razem z gestami.
 * Bez wewnętrznych rezystorów, bo na płytce są R4/R5 10k do 3V3. */
static void test_buttons_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_BUTTON1) | (1ULL << PIN_BUTTON2),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

void app_main(void)
{
    /*
     * ADC1 to jeden przetwornik dla POT, IPROPI i VBAT; jego uchwyt da się
     * utworzyć tylko raz, więc robi to main i rozdaje modułom.
     * Zanim lock_ctrl_init ustawi wyjścia, napęd i tak stoi: R30 i R21
     * ściągają BOOST_EN i bramkę sprzęgła do masy, a bez 12 V silnik nie ruszy.
     */
    adc_oneshot_unit_handle_t adc;
    const adc_oneshot_unit_init_cfg_t adc_cfg = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&adc_cfg, &adc));

    /* Kolejność z core.h: kolejka przed modułami, zadanie core po nich. */
    ESP_ERROR_CHECK(core_init());
    ESP_ERROR_CHECK(lock_ctrl_init(&k_lock_cfg, adc, core_on_motion_done, NULL));
    ESP_ERROR_CHECK(core_start());

    leds_init();
    test_buttons_init();
    ESP_LOGI(TAG, "Janus firmware, etap 1: X1 zamyka, X2 otwiera, przycisk w ruchu przerywa");

    /* Przyciski próbkujemy co 20 ms: dłużej niż typowe drgania styków,
     * a reakcja wciąż natychmiastowa. LED1 zmienia stan co 25. obieg (0,5 s)
     * jako znak, że program działa. */
    bool led_on = false;
    bool prev_b1 = false;
    bool prev_b2 = false;
    for (int loop = 0;; loop++) {
        const bool b1 = gpio_get_level(PIN_BUTTON1) == 0;
        const bool b2 = gpio_get_level(PIN_BUTTON2) == 0;
        /* Na razie liczy się samo wciśnięcie; liczenie po puszczeniu
         * (potrzebne dla długich gestów) dojdzie w io. */
        if (b1 && !prev_b1) {
            core_on_button(CORE_BUTTON_X1);
        }
        if (b2 && !prev_b2) {
            core_on_button(CORE_BUTTON_X2);
        }
        prev_b1 = b1;
        prev_b2 = b2;

        if (loop % 25 == 0) {
            led_on = !led_on;
            gpio_set_level(PIN_LED3, led_on ? LED_ON : LED_OFF);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
