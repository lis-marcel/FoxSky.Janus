/*
 * core.c – główny automat zamka.
 *
 * Kawałek 1: kolejka i zadanie, stany IDLE/MOVING, przyciski X1/X2
 *            (tymczasowo z main), status lock z POT i wyniku ostatniego ruchu,
 *            okresowy log do kalibracji krańców.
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
 * wyżej niż main (1), żeby tymczasowa pętla przycisków nie opóźniała zdarzeń. */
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
    EV_BUTTON,
} event_type_t;

/* Kolejka kopiuje zdarzenie w całości, dlatego raport ruchu jest tu kopią:
 * wskaźnik z callbacku lock_ctrl jest ważny tylko w trakcie callbacku. */
typedef struct {
    event_type_t type;
    union {
        lock_motion_report_t motion;
        core_button_t button;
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

static void handle_button(core_button_t button)
{
    if (s_moving) {
        /* Naciśnięcie w trakcie ruchu to ręczne zatrzymanie. Wynik ABORTED
         * przyjdzie zwykłym zdarzeniem z lock_ctrl. */
        ESP_LOGI(TAG, "przycisk w trakcie ruchu: przerywam");
        lock_ctrl_abort();
        return;
    }
    const lock_target_t target = (button == CORE_BUTTON_X1) ? LOCK_TARGET_LOCKED
                                                            : LOCK_TARGET_UNLOCKED;
    /* Awarii POT nie sprawdzamy tutaj: lock_ctrl sam odmawia ruchu bez
     * wiarygodnej pozycji i zgłasza POT_FAULT, więc ta reguła jest w jednym miejscu. */
    const esp_err_t err = lock_ctrl_move(target);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "lock_ctrl_move: %s", esp_err_to_name(err));
        return;
    }
    s_moving = true;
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
        case EV_BUTTON:
            handle_button(ev.button);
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

void core_on_button(core_button_t button)
{
    const event_t ev = { .type = EV_BUTTON, .button = button };
    /* Bez czekania: wołający (pętla przycisków) nie może stanąć,
     * a zgubione naciśnięcie przy pełnej kolejce niczym nie grozi. */
    if (xQueueSend(s_queue, &ev, 0) != pdTRUE) {
        ESP_LOGW(TAG, "kolejka pełna, naciśnięcie pominięte");
    }
}
