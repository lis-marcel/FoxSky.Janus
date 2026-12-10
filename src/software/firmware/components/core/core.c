/*
 * core.c – główny automat zamka.
 *
 * Kawałek 1: kolejka i zadanie, stany IDLE/MOVING, przyciski X1/X2
 *            (tymczasowo z main), status lock z POT i wyniku ostatniego ruchu,
 *            okresowy log do kalibracji krańców.
 * Kawałek 2 (razem z io): gesty z io zamiast przycisków z main, przerwanie
 *            ruchu już przy wciśnięciu, gesty długie na razie tylko w logu
 *            (parowanie i reset przyjdą z modułem auth).
 */
#include "core.h"

#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"

static const char *TAG = "core";

/* Zdarzenia przychodzą rzadko (przyciski, koniec ruchu); 8 to zapas na serię
 * naciśnięć, zanim core zdąży je obsłużyć. */
#define QUEUE_LEN       8
/* ESP_LOGI z formatowaniem potrzebuje ok. 2 kB stosu; reszta to zapas. */
#define TASK_STACK      3072
/* Niżej niż lock_ctrl (5), bo pętla ruchu jest pilniejsza niż decyzje;
 * wyżej niż io (3), żeby zdarzenie z io było obsłużone od razu po wysłaniu. */
#define TASK_PRIO       4
/* TYMCZASOWE: tak często logujemy pozycję, gdy nic się nie dzieje, żeby dało
 * się zmierzyć krańce. Wcześniej robił to main, ale POT może czytać tylko core. */
#define CALIB_LOG_MS    500

/* Wartości jak w polu lock statusu w protocol.md, bo trafią wprost do ramki. */
typedef enum {
    CORE_LOCK_UNKNOWN  = 0,
    CORE_LOCK_LOCKED   = 1,
    CORE_LOCK_UNLOCKED = 2,
    CORE_LOCK_JAMMED   = 3,
    CORE_LOCK_FAULT    = 4,
} core_lock_t;

typedef enum {
    EV_MOTION_DONE,
    EV_IO,
} event_type_t;

/* Kolejka kopiuje zdarzenie w całości, dlatego raport ruchu i zdarzenie io
 * są tu kopiami: wskaźniki z callbacków są ważne tylko w trakcie callbacku. */
typedef struct {
    event_type_t type;
    union {
        lock_motion_report_t motion;
        io_event_t io;
    };
} event_t;

static QueueHandle_t s_queue;
static TaskHandle_t s_task;
/* Stan automatu. Czyta i zmienia go wyłącznie zadanie core,
 * więc w przeciwieństwie do flag lock_ctrl nie musi być atomowy. */
static bool s_moving;
/* Jedyna rzecz pamiętana po ruchu: czy nie dojechał do celu. Samej pozycji
 * nie pamiętamy, bo gałkę można przekręcić ręcznie. */
static bool s_last_motion_failed;
/* Czy bieżąca seria naciśnięć przerwała ruch. Ustawiane przy każdym PRESS,
 * czyli na początku serii; gest z takiej serii pomijamy, bo inaczej
 * puszczenie X1 po przerwaniu od razu zleciłoby nowy ruch. */
static bool s_series_aborted;

/* Reguły z protocol.md, sekcja Status. Wołać tylko poza ruchem: w trakcie
 * ruchu read_position zwraca błąd, bo POT czyta wtedy lock_ctrl. */
static core_lock_t lock_state_read(uint16_t *pot_mv)
{
    lock_pos_t pos;
    if (lock_ctrl_read_position(&pos, pot_mv) != ESP_OK) {
        /* Nieudany odczyt ADC traktujemy jak awarię POT: w obu
         * przypadkach nie znamy pozycji. */
        *pot_mv = 0;
        return CORE_LOCK_FAULT;
    }
    switch (pos) {
    case LOCK_POS_LOCKED:
    case LOCK_POS_UNLOCKED:
        /* Gałka na krańcu kasuje JAMMED: jeśli potem znowu stanie pomiędzy,
         * to przez rękę, a nie przez nieudany ruch. */
        s_last_motion_failed = false;
        return pos == LOCK_POS_LOCKED ? CORE_LOCK_LOCKED : CORE_LOCK_UNLOCKED;
    case LOCK_POS_FAULT:
        return CORE_LOCK_FAULT;
    case LOCK_POS_UNKNOWN:
        break;
    }
    return s_last_motion_failed ? CORE_LOCK_JAMMED : CORE_LOCK_UNKNOWN;
}

static const char *lock_name(core_lock_t lock)
{
    switch (lock) {
    case CORE_LOCK_UNKNOWN:  return "UNKNOWN";
    case CORE_LOCK_LOCKED:   return "LOCKED";
    case CORE_LOCK_UNLOCKED: return "UNLOCKED";
    case CORE_LOCK_JAMMED:   return "JAMMED";
    case CORE_LOCK_FAULT:    return "FAULT";
    }
    return "?";
}

static void log_status(const char *when)
{
    uint16_t pot_mv;
    const core_lock_t lock = lock_state_read(&pot_mv);
    ESP_LOGI(TAG, "%s: lock %s, POT %u mV", when, lock_name(lock), pot_mv);
}

static void start_motion(lock_target_t target)
{
    /* Awarii POT nie sprawdzamy tutaj: lock_ctrl sam odmawia ruchu bez
     * wiarygodnej pozycji i zgłasza POT_FAULT, więc ta reguła jest w jednym miejscu. */
    const esp_err_t err = lock_ctrl_move(target);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "lock_ctrl_move: %s", esp_err_to_name(err));
        return;
    }
    s_moving = true;
}

static void handle_button(io_button_event_t button)
{
    if (button == IO_BTN_PRESS) {
        /* Naciśnięcie w trakcie ruchu to ręczne zatrzymanie, od razu przy
         * wciśnięciu. Wynik ABORTED przyjdzie zwykłym zdarzeniem z lock_ctrl. */
        s_series_aborted = s_moving;
        if (s_moving) {
            ESP_LOGI(TAG, "przycisk w trakcie ruchu: przerywam");
            lock_ctrl_abort();
        }
        return;
    }
    /* Bez wyścigu: PRESS i gest tej samej serii idą jedną kolejką, w kolejności
     * wysłania, więc flaga zawsze dotyczy serii, z której pochodzi gest. */
    if (s_series_aborted) {
        ESP_LOGI(TAG, "gest z serii, która przerwała ruch: pomijam");
        return;
    }
    switch (button) {
    case IO_BTN_X1_SHORT:
        start_motion(LOCK_TARGET_LOCKED);
        break;
    case IO_BTN_X2_SHORT:
        start_motion(LOCK_TARGET_UNLOCKED);
        break;
    case IO_BTN_X2_LONG:
        ESP_LOGI(TAG, "X2 3 s: okno parowania (jeszcze bez modułu auth)");
        break;
    case IO_BTN_BOTH_LONG:
        ESP_LOGI(TAG, "oba 10 s: reset listy użytkowników (jeszcze bez modułu auth)");
        break;
    case IO_BTN_PRESS:
        break;      /* obsłużony wyżej */
    }
}

static void handle_io(const io_event_t *ev)
{
    switch (ev->type) {
    case IO_EV_BUTTON:
        handle_button(ev->button);
        break;
    case IO_EV_BATTERY:
    case IO_EV_POWER:
        break;      /* kawałek 3: io jeszcze ich nie wysyła */
    }
}

static void handle_motion_done(const lock_motion_report_t *report)
{
    s_moving = false;
    /* ABORTED to celowe zatrzymanie, a awarię POT pokaże sam odczyt (FAULT),
     * więc żadne z nich nie jest zablokowaniem. */
    s_last_motion_failed = report->result == LOCK_MOTION_STALLED ||
                           report->result == LOCK_MOTION_OVERCURRENT ||
                           report->result == LOCK_MOTION_TIMEOUT;
    /* Świeży odczyt zamiast final_pos z raportu: status liczy jedna funkcja,
     * a 2 ms na pomiar nie ma tu znaczenia. */
    log_status("po ruchu");
}

static void core_task(void *arg)
{
    (void)arg;
    log_status("start");
    for (;;) {
        event_t ev;
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(CALIB_LOG_MS)) != pdTRUE) {
            /* Cisza przez CALIB_LOG_MS. W trakcie ruchu POT czyta lock_ctrl. */
            if (!s_moving) {
                log_status("okresowo");
            }
            continue;
        }
        switch (ev.type) {
        case EV_MOTION_DONE:
            handle_motion_done(&ev.motion);
            break;
        case EV_IO:
            handle_io(&ev.io);
            break;
        }
    }
}

esp_err_t core_init(void)
{
    ESP_RETURN_ON_FALSE(s_queue == NULL, ESP_ERR_INVALID_STATE, TAG, "już zainicjalizowany");
    s_queue = xQueueCreate(QUEUE_LEN, sizeof(event_t));
    ESP_RETURN_ON_FALSE(s_queue != NULL, ESP_ERR_NO_MEM, TAG, "kolejka");
    return ESP_OK;
}

esp_err_t core_start(void)
{
    ESP_RETURN_ON_FALSE(s_queue != NULL, ESP_ERR_INVALID_STATE, TAG, "brak init");
    ESP_RETURN_ON_FALSE(s_task == NULL, ESP_ERR_INVALID_STATE, TAG, "już uruchomiony");
    ESP_RETURN_ON_FALSE(xTaskCreate(core_task, "core", TASK_STACK, NULL, TASK_PRIO,
                                    &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "zadanie core");
    return ESP_OK;
}

void core_on_motion_done(const lock_motion_report_t *report, void *ctx)
{
    (void)ctx;
    const event_t ev = { .type = EV_MOTION_DONE, .motion = *report };
    /* Bez limitu: zgubione zakończenie ruchu zostawiłoby core na zawsze
     * w MOVING. Czeka zadanie lock_ctrl, które po ruchu i tak nic nie robi. */
    xQueueSend(s_queue, &ev, portMAX_DELAY);
}

void core_on_io_event(const io_event_t *ev, void *ctx)
{
    (void)ctx;
    const event_t e = { .type = EV_IO, .io = *ev };
    /* Bez czekania: zadanie io nie może stanąć, bo w tym czasie nie widziałoby
     * przycisków, a zgubione naciśnięcie przy pełnej kolejce niczym nie grozi. */
    if (xQueueSend(s_queue, &e, 0) != pdTRUE) {
        ESP_LOGW(TAG, "kolejka pełna, zdarzenie io pominięte");
    }
}
