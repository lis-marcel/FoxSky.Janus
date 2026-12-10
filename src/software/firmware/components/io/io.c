/*
 * io.c – przyciski, LED-y, VBAT i stan ładowarki.
 *
 * Kawałek 2: zadanie budzone przerwaniem GPIO, odrzucanie drgań styków,
 *            gesty X1/X2 wg ARCHITECTURE.md, sekcja Przyciski.
 * Kawałek 3: USB_PG i CHG_STAT z BQ24040, pomiar VBAT co 60 s, wzorce LED.
 */
#include "io.h"

#include <stdatomic.h>          /* wzorce LED: zapisuje zadanie core, czyta zadanie io */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"
#include "esp_timer.h"          /* czas 64-bitowy: licznik ms w 32 bitach przepełni się po 49 dniach */

#include "adc_shared.h"
#include "pins.h"

static const char *TAG = "io";

/* Czasy gestów z ARCHITECTURE.md, sekcja Przyciski. */
#define SHORT_MAX_MS    1000
#define X2_LONG_MS      3000
#define BOTH_LONG_MS    10000
/* Drgania styków typowego przycisku trwają kilka ms. Stan uznajemy dopiero
 * po 30 ms bez zmiany, czyli po trzech kolejnych próbkach. */
#define DEBOUNCE_MS     30
/* Zasilanie nie musi reagować szybko, a dłuższy czas odrzuca drgania styków
 * złącza USB przy wkładaniu wtyczki. */
#define POWER_DEBOUNCE_MS   100
/* Okres próbkowania, gdy trwa seria albo któreś wejście jeszcze się ustala. */
#define SAMPLE_MS       10
/* Napięcie ogniwa zmienia się powoli; częstszy pomiar tylko budziłby zadanie. */
#define VBAT_PERIOD_MS  60000
/* Dzielnik 1M/1M: na ADC trafia połowa napięcia ogniwa. */
#define VBAT_DIVIDER    2
/* Pełne okresy migania (1 Hz i 5 Hz); przez pierwszą połowę LED świeci. */
#define BLINK_SLOW_MS   1000
#define BLINK_FAST_MS   200
/* ESP_LOGI z formatowaniem potrzebuje ok. 2 kB stosu; reszta to zapas. */
#define TASK_STACK      3072
/* Niżej niż core (4): zdarzenie z io core obsłuży od razu, zanim io wróci
 * do próbkowania. Wyżej niż main (1). */
#define TASK_PRIO       3

/* Wejście cyfrowe aktywne niskim z odrzucaniem drgań: przyciski, USB_PG, CHG_STAT. */
typedef struct {
    gpio_num_t pin;
    uint32_t debounce_ms;
    bool raw;               /* ostatnia próbka, true = poziom niski */
    int64_t raw_since_ms;   /* od kiedy próbka się nie zmienia */
    bool active;            /* stan po odrzuceniu drgań */
} input_t;

/* Seria: od pierwszego wciśnięcia do puszczenia obu przycisków. Daje najwyżej
 * jeden gest, dlatego po wysłaniu gestu `done` blokuje kolejne do końca serii. */
typedef struct {
    bool active;
    bool done;
    bool x1_used;           /* czy X1 był wciśnięty w tej serii */
    bool x2_used;
    int64_t start_ms;       /* pierwsze wciśnięcie */
    int64_t both_since_ms;  /* od kiedy oba są wciśnięte; -1 = nie są */
} series_t;

/* Stan wejść czyta i zmienia wyłącznie zadanie io; przerwanie tylko je budzi. */
static input_t s_x1 = { .pin = PIN_BUTTON1, .debounce_ms = DEBOUNCE_MS };
static input_t s_x2 = { .pin = PIN_BUTTON2, .debounce_ms = DEBOUNCE_MS };
static input_t s_usb = { .pin = PIN_USB_PG, .debounce_ms = POWER_DEBOUNCE_MS };
static input_t s_chg = { .pin = PIN_CHG_STAT, .debounce_ms = POWER_DEBOUNCE_MS };
static series_t s_series;
static adc_input_t s_vbat;

/* Kolejność jak w io_led_t; na schemacie D1–D3. */
static const gpio_num_t k_led_pins[] = {
    [IO_LED_BLUE] = PIN_LED1,
    [IO_LED_GREEN] = PIN_LED2,
    [IO_LED_RED] = PIN_LED3,
};
#define LED_COUNT   (sizeof k_led_pins / sizeof k_led_pins[0])
/* Atomowe, bo zapisuje je io_led_set z innego zadania niż to, które je czyta.
 * Zera na starcie to IO_LED_OFF. */
static atomic_int s_led_pattern[LED_COUNT];

/* Przybliżona krzywa napięcia ogniwa Li-ion w spoczynku. Końce ustalone dla
 * zamka: 3,0 V = 0 % (BQ29728 odcina dopiero przy 2,8 V), 4,2 V = 100 %
 * (napięcie ładowania BQ24040). Punkty pośrednie są typowe dla ogniw NMC,
 * do poprawienia po pomiarze rozładowania naszego ogniwa. */
static const struct {
    uint16_t mv;
    uint8_t percent;
} k_vbat_curve[] = {
    { 3000, 0 }, { 3450, 10 }, { 3620, 30 }, { 3730, 50 },
    { 3880, 70 }, { 4080, 90 }, { 4200, 100 },
};
#define VBAT_POINTS (sizeof k_vbat_curve / sizeof k_vbat_curve[0])

static io_event_cb_t s_cb;
static void *s_ctx;
static TaskHandle_t s_task;
static bool s_initialized;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* W górę do pełnego taktu: zaokrąglenie w dół dałoby 0 przy czasie krótszym
 * niż takt i zadanie kręciłoby się w pętli zamiast spać. */
static TickType_t ms_to_ticks_ceil(int64_t ms)
{
    return ms <= 0 ? 0 : (TickType_t)((ms + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS);
}

/* Nowy stan przyjmujemy dopiero, gdy próbka trzyma się debounce_ms. Liczymy
 * czas, a nie liczbę próbek, bo zbocza z drgań budzą zadanie dodatkowo
 * i próbki nie przychodzą równo co SAMPLE_MS. Zwraca true przy zmianie stanu. */
static bool input_update(input_t *in, int64_t now)
{
    const bool raw = gpio_get_level(in->pin) == 0;   /* aktywne niskim */
    if (raw != in->raw) {
        in->raw = raw;
        in->raw_since_ms = now;
    } else if (raw != in->active && now - in->raw_since_ms >= in->debounce_ms) {
        in->active = raw;
        return true;
    }
    return false;
}

/* Stan początkowy bez odczekiwania: core potrzebuje go zaraz po starcie,
 * a zmianę tuż po starcie złapie zwykłe filtrowanie. */
static void input_reset(input_t *in, int64_t now)
{
    in->raw = in->active = gpio_get_level(in->pin) == 0;
    in->raw_since_ms = now;
}

static bool input_settling(const input_t *in)
{
    return in->raw != in->active;
}

static void emit_button(io_button_event_t button)
{
    /* Nazwy do logu, żeby przy testach nie sprawdzać kolejności w enumie. */
    static const char *const names[] = {
        [IO_BTN_PRESS] = "PRESS",         [IO_BTN_X1_SHORT] = "X1_SHORT",
        [IO_BTN_X2_SHORT] = "X2_SHORT",   [IO_BTN_X2_LONG] = "X2_LONG",
        [IO_BTN_BOTH_LONG] = "BOTH_LONG",
    };
    ESP_LOGI(TAG, "przycisk: %s", names[button]);
    const io_event_t ev = { .type = IO_EV_BUTTON, .button = button };
    s_cb(&ev, s_ctx);
}

static void series_update(int64_t now)
{
    const bool x1 = s_x1.active;
    const bool x2 = s_x2.active;

    if (!s_series.active) {
        if (!x1 && !x2) {
            return;
        }
        s_series = (series_t){ .active = true, .start_ms = now, .both_since_ms = -1 };
        emit_button(IO_BTN_PRESS);
    }
    s_series.x1_used |= x1;
    s_series.x2_used |= x2;

    if (!x1 && !x2) {
        /* Koniec serii. Krótkie naciśnięcie liczy się dopiero tutaj, po puszczeniu:
         * dzięki temu przytrzymanie X2 albo wciśnięcie obu nie wykona po drodze
         * akcji pojedynczego przycisku. */
        const bool is_short = !s_series.done && now - s_series.start_ms < SHORT_MAX_MS;
        if (is_short && !s_series.x2_used) {
            emit_button(IO_BTN_X1_SHORT);
        } else if (is_short && !s_series.x1_used) {
            emit_button(IO_BTN_X2_SHORT);
        }
        s_series.active = false;
        return;
    }
    if (s_series.done) {
        return;
    }

    if (x1 && x2) {
        if (s_series.both_since_ms < 0) {
            s_series.both_since_ms = now;
        }
        if (now - s_series.both_since_ms >= BOTH_LONG_MS) {
            emit_button(IO_BTN_BOTH_LONG);
            s_series.done = true;
        }
    } else {
        /* Puszczenie jednego z pary zeruje licznik: 10 s liczy się od chwili,
         * gdy wciśnięte są oba. */
        s_series.both_since_ms = -1;
        /* Zgłaszamy jeszcze w trakcie trzymania, żeby core mógł dać znak LED-em,
         * że już można puścić. */
        if (x2 && !s_series.x1_used && now - s_series.start_ms >= X2_LONG_MS) {
            emit_button(IO_BTN_X2_LONG);
            s_series.done = true;
        }
    }
}

static void emit_power(void)
{
    const io_event_t ev = {
        .type = IO_EV_POWER,
        .power = { .usb = s_usb.active, .charging = s_chg.active },
    };
    s_cb(&ev, s_ctx);
}

static uint8_t vbat_percent(uint16_t mv)
{
    if (mv <= k_vbat_curve[0].mv) {
        return 0;
    }
    for (size_t i = 1; i < VBAT_POINTS; i++) {
        if (mv < k_vbat_curve[i].mv) {
            /* Interpolacja liniowa między sąsiednimi punktami krzywej. */
            const int dmv = k_vbat_curve[i].mv - k_vbat_curve[i - 1].mv;
            const int dpct = k_vbat_curve[i].percent - k_vbat_curve[i - 1].percent;
            return (uint8_t)(k_vbat_curve[i - 1].percent +
                             (mv - k_vbat_curve[i - 1].mv) * dpct / dmv);
        }
    }
    return 100;     /* powyżej 4,2 V: w trakcie ładowania */
}

static void vbat_measure(void)
{
    uint16_t adc_mv;
    /* Nieudany odczyt pomijamy: core zostaje przy poprzedniej wartości,
     * a następna próba będzie za VBAT_PERIOD_MS. */
    if (adc_shared_read_mv(&s_vbat, &adc_mv) != ESP_OK) {
        ESP_LOGW(TAG, "odczyt VBAT nieudany");
        return;
    }
    const uint16_t mv = adc_mv * VBAT_DIVIDER;
    const io_event_t ev = {
        .type = IO_EV_BATTERY,
        .battery = { .mv = mv, .percent = vbat_percent(mv) },
    };
    s_cb(&ev, s_ctx);
}

/* Okres migania wzorca; 0 dla świecenia ciągłego i zgaszenia. */
static int64_t blink_period_ms(int pattern)
{
    switch (pattern) {
    case IO_LED_BLINK_SLOW: return BLINK_SLOW_MS;
    case IO_LED_BLINK_FAST: return BLINK_FAST_MS;
    default:                return 0;
    }
}

/* Faza migania liczona z zegara, a nie z licznika przełączeń: LED-y z tym
 * samym wzorcem migają razem, a spóźniona pobudka nie rozjeżdża rytmu. */
static void leds_apply(int64_t now)
{
    for (size_t i = 0; i < LED_COUNT; i++) {
        const int pattern = atomic_load(&s_led_pattern[i]);
        const int64_t period = blink_period_ms(pattern);
        const bool on = period ? (now % period) < period / 2 : pattern == IO_LED_ON;
        gpio_set_level(k_led_pins[i], on ? LED_ON : LED_OFF);
    }
}

/* Najbliższa chwila, w której któryś migający LED zmieni stan. */
static int64_t leds_next_change_ms(int64_t now)
{
    int64_t next = INT64_MAX;
    for (size_t i = 0; i < LED_COUNT; i++) {
        const int64_t half = blink_period_ms(atomic_load(&s_led_pattern[i])) / 2;
        if (half > 0 && now - now % half + half < next) {
            next = now - now % half + half;
        }
    }
    return next;
}

/* Czy trzeba dalej próbkować: trwa seria albo któreś wejście jeszcze się ustala. */
static bool inputs_busy(void)
{
    return s_series.active || input_settling(&s_x1) || input_settling(&s_x2) ||
           input_settling(&s_usb) || input_settling(&s_chg);
}

static void io_task(void *arg)
{
    (void)arg;
    /* Stan początkowy dla core: zasilanie od razu, VBAT w pierwszym obiegu. */
    input_reset(&s_usb, now_ms());
    input_reset(&s_chg, now_ms());
    emit_power();
    int64_t vbat_due_ms = now_ms();

    for (;;) {
        /* Najpierw próbka, potem sen, więc pierwszy obieg odczyta także przycisk
         * wciśnięty już przy starcie, choć nie było zbocza. */
        const int64_t now = now_ms();
        input_update(&s_x1, now);
        input_update(&s_x2, now);
        series_update(now);

        /* Oba wejścia trzeba sprawdzić w każdym obiegu, stąd bez skracania ||. */
        bool power_changed = input_update(&s_usb, now);
        power_changed |= input_update(&s_chg, now);
        if (power_changed) {
            emit_power();
        }
        if (now >= vbat_due_ms) {
            vbat_measure();
            vbat_due_ms = now + VBAT_PERIOD_MS;
        }
        leds_apply(now);

        /* Śpimy do najbliższego terminu: próbka w trakcie zmian, zmiana LED-a
         * albo pomiar VBAT. Przerwanie i io_led_set budzą wcześniej. Zbocze
         * między próbką a zaśnięciem nie przepada: powiadomienie czeka na odebranie. */
        int64_t next = vbat_due_ms;
        if (inputs_busy() && now + SAMPLE_MS < next) {
            next = now + SAMPLE_MS;
        }
        const int64_t led_next = leds_next_change_ms(now);
        if (led_next < next) {
            next = led_next;
        }
        ulTaskNotifyTake(pdTRUE, ms_to_ticks_ceil(next - now));
    }
}

/* Przerwanie tylko budzi zadanie: w przerwaniu nie da się odczekać drgań styków.
 * Bez IRAM_ATTR, bo usługa przerwań GPIO jest zainstalowana bez flagi IRAM:
 * w trakcie zapisu do flash przerwanie poczeka kilka ms, co wejściom nie szkodzi. */
static void gpio_isr(void *arg)
{
    (void)arg;
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

esp_err_t io_init(io_event_cb_t cb, void *ctx)
{
    ESP_RETURN_ON_FALSE(!s_initialized, ESP_ERR_INVALID_STATE, TAG, "już zainicjalizowany");
    ESP_RETURN_ON_FALSE(cb, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    s_cb = cb;
    s_ctx = ctx;

    /* LED-y: poziom „zgaszona” ustawiamy przed przełączeniem na wyjście,
     * żeby nie mignęły przy starcie. */
    uint64_t led_mask = 0;
    for (size_t i = 0; i < LED_COUNT; i++) {
        gpio_set_level(k_led_pins[i], LED_OFF);
        led_mask |= 1ULL << k_led_pins[i];
    }
    const gpio_config_t led_cfg = { .pin_bit_mask = led_mask, .mode = GPIO_MODE_OUTPUT };
    ESP_RETURN_ON_ERROR(gpio_config(&led_cfg), TAG, "piny LED");

    /* Bez wewnętrznych rezystorów: przyciski mają R4/R5 10k do 3V3, a wyjścia
     * open-drain BQ24040 (PG, CHG) pull-upy na płytce. Przerwanie na obu
     * zboczach budzi zadanie przy każdej zmianie. */
    static const gpio_num_t k_in_pins[] = { PIN_BUTTON1, PIN_BUTTON2, PIN_USB_PG, PIN_CHG_STAT };
    uint64_t in_mask = 0;
    for (size_t i = 0; i < sizeof k_in_pins / sizeof k_in_pins[0]; i++) {
        in_mask |= 1ULL << k_in_pins[i];
    }
    const gpio_config_t in_cfg = {
        .pin_bit_mask = in_mask,
        .mode = GPIO_MODE_INPUT,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&in_cfg), TAG, "piny wejść");
    ESP_RETURN_ON_ERROR(adc_shared_input_init(PIN_VBAT_SENSE, &s_vbat), TAG, "wejście VBAT");

    /* Zadanie przed przerwaniami: procedura przerwania budzi s_task,
     * więc zadanie musi już istnieć. */
    ESP_RETURN_ON_FALSE(xTaskCreate(io_task, "io", TASK_STACK, NULL, TASK_PRIO, &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "zadanie io");

    /* Usługa przerwań GPIO jest wspólna dla całego programu. Jeśli zainstalował
     * ją już inny moduł, ESP_ERR_INVALID_STATE nie jest błędem. */
    const esp_err_t err = gpio_install_isr_service(0);
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG,
                        "usługa przerwań GPIO");
    /* Jedna procedura dla wszystkich wejść: zadanie i tak sprawdza każde
     * z nich przy każdej pobudce. */
    for (size_t i = 0; i < sizeof k_in_pins / sizeof k_in_pins[0]; i++) {
        ESP_RETURN_ON_ERROR(gpio_isr_handler_add(k_in_pins[i], gpio_isr, NULL), TAG,
                            "przerwanie GPIO%d", k_in_pins[i]);
    }

    s_initialized = true;
    ESP_LOGI(TAG, "gotowy");
    return ESP_OK;
}

void io_led_set(io_led_t led, io_led_pattern_t pattern)
{
    /* Zły argument to błąd w programie, a nie stan do obsłużenia przez core,
     * dlatego tylko log zamiast kodu błędu. */
    if (!s_initialized || (unsigned)led >= LED_COUNT || (unsigned)pattern > IO_LED_BLINK_FAST) {
        ESP_LOGE(TAG, "io_led_set: brak init albo zły argument (%d, %d)", (int)led, (int)pattern);
        return;
    }
    atomic_store(&s_led_pattern[led], pattern);
    /* Budzimy zadanie, żeby zmiana była widoczna od razu, a nie przy
     * najbliższej pobudce, która może wypaść nawet za 60 s. */
    xTaskNotifyGive(s_task);
}
