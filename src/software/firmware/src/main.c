/*
 * main.c – punkt startowy firmware'u Janusa.
 *
 * Etap 1, kawałek 1: lock_ctrl ustawia napęd w stan bezpieczny i czyta
 * potencjometr; tutaj logujemy pozycję co 0,5 s, żeby zmierzyć krańce.
 * Docelowo app_main tylko inicjalizuje moduły i oddaje sterowanie modułowi core.
 */
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

#include "pins.h"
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

static void on_motion_done(const lock_motion_report_t *report, void *ctx)
{
    /* Na razie nic nie zleca ruchu; docelowo tu będzie wysłanie zdarzenia do core. */
    (void)report;
    (void)ctx;
}

static const char *pos_name(lock_pos_t pos)
{
    switch (pos) {
    case LOCK_POS_LOCKED:   return "LOCKED";
    case LOCK_POS_UNLOCKED: return "UNLOCKED";
    case LOCK_POS_FAULT:    return "FAULT";
    default:                return "UNKNOWN";
    }
}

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

/* TYMCZASOWE do testu kawałka 2; docelowo przyciski obsłuży moduł io.
 * Bez wewnętrznych rezystorów, bo na płytce są R4/R5 10k do 3V3. */
static void test_buttons_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_BUTTON1) | (1ULL << PIN_BUTTON2),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

/* Przycisk w trakcie ruchu przerywa go, żeby dało się sprawdzić abort. */
static void test_button_pressed(lock_target_t target)
{
    if (lock_ctrl_move(target) == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "ruch trwa, przerywam");
        lock_ctrl_abort();
    }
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
    ESP_ERROR_CHECK(lock_ctrl_init(&k_lock_cfg, adc, on_motion_done, NULL));

    leds_init();
    test_buttons_init();
    ESP_LOGI(TAG, "Janus firmware, etap 1: BUTTON1 zamyka, BUTTON2 otwiera");

    /* Przyciski próbkujemy co 20 ms: dłużej niż typowe drgania styków,
     * a reakcja wciąż natychmiastowa. Reszta pętli wykonuje się co 25. obieg. */
    bool led_on = false;
    bool prev_b1 = false;
    bool prev_b2 = false;
    for (int loop = 0;; loop++) {
        const bool b1 = gpio_get_level(PIN_BUTTON1) == 0;
        const bool b2 = gpio_get_level(PIN_BUTTON2) == 0;
        if (b1 && !prev_b1) {
            test_button_pressed(LOCK_TARGET_LOCKED);
        }
        if (b2 && !prev_b2) {
            test_button_pressed(LOCK_TARGET_UNLOCKED);
        }
        prev_b1 = b1;
        prev_b2 = b2;

        if (loop % 25 == 0) {
            led_on = !led_on;
            gpio_set_level(PIN_LED1, led_on ? LED_ON : LED_OFF);
            lock_pos_t pos;
            uint16_t pot_mv;
            /* W trakcie ruchu zwraca INVALID_STATE, więc wtedy nic nie logujemy. */
            if (lock_ctrl_read_position(&pos, &pot_mv) == ESP_OK) {
                ESP_LOGI(TAG, "POT %4u mV  %s", pot_mv, pos_name(pos));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
