/*
 * core.c – główny automat zamka.
 *
 * Kawałek 1: kolejka i zadanie, stany IDLE/MOVING, przyciski X1/X2
 *            (tymczasowo z main), status lock z POT i wyniku ostatniego ruchu,
 *            okresowy log do kalibracji krańców.
 * Kawałek 2 (razem z io): gesty z io zamiast przycisków z main, przerwanie
 *            ruchu już przy wciśnięciu, gesty długie na razie tylko w logu
 *            (parowanie i reset przyjdą z modułem auth).
 * Kawałek 3 (razem z io): bateria i zasilanie z io do statusu, pomiary
 *            baterii z czasu ruchu pomijane.
 * Kawałek 4: znaczenie LED-ów, okno parowania (na razie bez auth),
 *            odmowa ruchu przy niskiej baterii.
 * Kawałek 5 (razem z auth): okno parowania tylko przy pustej liście
 *            użytkowników, reset z przycisków czyści listę w auth.
 * Kawałek 6 (razem z ble_link): ramki z BLE do auth, parowanie w oknie,
 *            wykonanie komend, RESULT na LOCK i UNLOCK po zakończeniu ruchu.
 */
#include "core.h"

#include <stdbool.h>
#include "auth.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"
#include "esp_timer.h"          /* czas 64-bitowy do terminów sygnałów LED i okna parowania */

static const char *TAG = "core";

/* Zdarzenia przychodzą rzadko (przyciski, koniec ruchu, ramki po jednej naraz);
 * 8 to zapas na serię naciśnięć, zanim core zdąży je obsłużyć. */
#define QUEUE_LEN       8
/* Najwięcej bierze weryfikacja i składanie podpisów ECDSA w auth. Zmierzone
 * na płytce: z aplikacją do 2580 B, w teście samego auth do 3700 B. */
#define TASK_STACK      6144
/* Niżej niż lock_ctrl (5), bo pętla ruchu jest pilniejsza niż decyzje;
 * wyżej niż io (3), żeby zdarzenie z io było obsłużone od razu po wysłaniu. */
#define TASK_PRIO       4
/* TYMCZASOWE: tak często logujemy pozycję, gdy nic się nie dzieje, żeby dało
 * się zmierzyć krańce. Wcześniej robił to main, ale POT może czytać tylko core. */
#define CALIB_LOG_MS    500
/* Poniżej tego napięcia ogniwa (pomiar w spoczynku) odmawiamy ruchu. Pod
 * obciążeniem ogniwo traci kilkaset mV, a BQ29728 odcina zasilanie całego
 * zamka po 144 ms poniżej 2,8 V. Zapas 0,5 V do poprawy po pomiarze spadku
 * napięcia w trakcie prawdziwego ruchu. */
#define BATTERY_MIN_MV      3300
/* Długość okna parowania z protocol.md. */
#define PAIRING_WINDOW_MS   60000
/* Czasy chwilowych sygnałów LED z ARCHITECTURE.md, sekcja Diody. */
#define SIGNAL_OK_MS        1000
#define SIGNAL_FAIL_MS      2000
#define SIGNAL_RESET_MS     2000

/* Wartości jak w polu lock statusu w protocol.md, bo trafią wprost do ramki. */
typedef enum {
    CORE_LOCK_UNKNOWN  = 0,
    CORE_LOCK_LOCKED   = 1,
    CORE_LOCK_UNLOCKED = 2,
    CORE_LOCK_JAMMED   = 3,
    CORE_LOCK_FAULT    = 4,
    CORE_LOCK_LOCKED_SINGLE = 5,
} core_lock_t;

typedef enum {
    EV_MOTION_DONE,
    EV_IO,
    EV_BLE,
} event_type_t;

/* Kolejka kopiuje zdarzenie w całości, dlatego raport ruchu, zdarzenie io
 * i ramka są tu kopiami: wskaźniki z callbacków są ważne tylko w trakcie callbacku. */
typedef struct {
    event_type_t type;
    union {
        lock_motion_report_t motion;
        io_event_t io;
        ble_link_event_t ble;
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
/* Ostatnie wartości z io do statusu (protocol.md, sekcja Status). io wysyła
 * je zaraz po starcie, więc kopie są aktualne bez funkcji odczytu z io. */
static uint16_t s_battery_mv;
static uint8_t s_battery_percent;
static bool s_usb;
static bool s_charging;
/* conn_id połączenia, które czeka na RESULT z trwającego ruchu; 0 = nikt nie
 * czeka (ruch z przycisku albo telefon się rozłączył). */
static uint32_t s_motion_conn_id;
/* Odpowiedź do telefonu. Poza stosem, bo ma 230 B, a używa jej tylko core. */
static uint8_t s_resp[PROTO_RSP_PAYLOAD_MAX_LEN];

/* Chwilowy sygnał LED po zdarzeniu; po s_signal_until_ms LED-y wracają
 * do stanu bazowego. Nowy sygnał zastępuje poprzedni. */
typedef enum {
    SIGNAL_NONE,
    SIGNAL_OK,
    SIGNAL_FAIL,
    SIGNAL_RESET,
} signal_t;
static signal_t s_signal;
static int64_t s_signal_until_ms;
/* Koniec okna parowania; 0 = okno zamknięte. Otwiera się tylko przy pustej
 * liście użytkowników; zamyka je czas albo udane parowanie. */
static int64_t s_pairing_until_ms;
/* Wzorce ostatnio wysłane do io. io_led_set wołamy tylko przy zmianie,
 * żeby nie budzić zadania io bez potrzeby. Zera to IO_LED_OFF, jak w io po starcie. */
static io_led_pattern_t s_led_shown[IO_LED_RED + 1];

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
    case LOCK_POS_LOCKED_SINGLE:
        /* Po nieudanym ruchu ważniejsze jest zablokowanie: rygiel miał dojechać
         * do końca, a stanął w połowie. */
        if (!s_last_motion_failed) {
            return CORE_LOCK_LOCKED_SINGLE;
        }
        break;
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
    case CORE_LOCK_LOCKED_SINGLE: return "LOCKED_SINGLE";
    }
    return "?";
}

static void log_status(const char *when)
{
    uint16_t pot_mv;
    const core_lock_t lock = lock_state_read(&pot_mv);
    ESP_LOGI(TAG, "%s: lock %s, POT %u mV", when, lock_name(lock), pot_mv);
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void signal_start(signal_t signal, uint32_t duration_ms)
{
    s_signal = signal;
    s_signal_until_ms = now_ms() + duration_ms;
}

static void led_show(io_led_t led, io_led_pattern_t pattern)
{
    if (s_led_shown[led] != pattern) {
        s_led_shown[led] = pattern;
        io_led_set(led, pattern);
    }
}

/* Znaczenie kolorów z ARCHITECTURE.md, sekcja Diody. Wzorce liczymy od zera
 * z bieżącego stanu core, zamiast włączać i gasić diody w każdym miejscu
 * osobno: wtedy nie da się zapomnieć zgasić diody po zmianie stanu. */
static void leds_update(int64_t now)
{
    if (s_signal != SIGNAL_NONE && now >= s_signal_until_ms) {
        s_signal = SIGNAL_NONE;
    }
    if (s_pairing_until_ms != 0 && now >= s_pairing_until_ms) {
        s_pairing_until_ms = 0;
        ESP_LOGI(TAG, "okno parowania zamknięte");
    }

    /* Stan bazowy: na baterii wszystko zgaszone, przy USB energii nie oszczędzamy. */
    io_led_pattern_t green = !s_usb ? IO_LED_OFF : s_charging ? IO_LED_BLINK_SLOW : IO_LED_ON;
    io_led_pattern_t red = IO_LED_OFF;
    io_led_pattern_t blue = s_pairing_until_ms != 0 ? IO_LED_BLINK_SLOW : IO_LED_OFF;

    /* Chwilowy sygnał przykrywa stan bazowy, a trwający ruch przykrywa
     * wszystko na zielonej. */
    switch (s_signal) {
    case SIGNAL_OK:
        green = IO_LED_ON;
        break;
    case SIGNAL_FAIL:
        red = IO_LED_BLINK_FAST;
        break;
    case SIGNAL_RESET:
        blue = IO_LED_ON;
        red = IO_LED_ON;
        break;
    case SIGNAL_NONE:
        break;
    }
    if (s_moving) {
        green = IO_LED_BLINK_FAST;
    }

    led_show(IO_LED_GREEN, green);
    led_show(IO_LED_RED, red);
    led_show(IO_LED_BLUE, blue);
}

/* Ile czekać na zdarzenie: najwyżej CALIB_LOG_MS, a krócej, jeśli wcześniej
 * kończy się sygnał LED albo okno parowania. */
static TickType_t wait_ticks(int64_t now)
{
    int64_t wait_ms = CALIB_LOG_MS;
    if (s_signal != SIGNAL_NONE && s_signal_until_ms - now < wait_ms) {
        wait_ms = s_signal_until_ms - now;
    }
    if (s_pairing_until_ms != 0 && s_pairing_until_ms - now < wait_ms) {
        wait_ms = s_pairing_until_ms - now;
    }
    /* W górę do pełnego taktu: zaokrąglenie w dół dałoby 0 przy czasie
     * krótszym niż takt i pętlę bez czekania. */
    return wait_ms <= 0 ? 0 : (TickType_t)((wait_ms + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS);
}

/* Odpowiedź albo zerwanie (protocol.md). Wyniku ble_link_send nie sprawdzamy:
 * po nieudanym wysłaniu zrywa sam ble_link, a rozłączony telefon nie czeka. */
static void result_send(uint32_t conn_id, proto_result_t result, const uint8_t *data,
                        uint8_t data_len)
{
    uint16_t pot_mv;
    /* W trakcie ruchu (np. BUSY) POT czyta lock_ctrl, więc pozycji nie znamy. */
    const core_lock_t lock = s_moving ? CORE_LOCK_UNKNOWN : lock_state_read(&pot_mv);
    const uint8_t status[PROTO_STATUS_LEN] = {
        (uint8_t)lock,
        PROTO_DOOR_UNKNOWN,             /* kontaktron nieobsługiwany */
        s_battery_percent,
        s_charging ? PROTO_STATUS_FLAG_CHARGING : 0,
    };
    size_t len = 0;
    if (auth_result_build(result, status, data, data_len, s_resp, sizeof(s_resp), &len) != ESP_OK) {
        ble_link_disconnect(conn_id);   /* przyczynę loguje auth */
        return;
    }
    ESP_LOGI(TAG, "RESULT 0x%02X, lock %s", result, lock_name(lock));
    ble_link_send(conn_id, PROTO_FRAME_RESULT, s_resp, len);
}

/* OK znaczy tu, że ruch się zaczął; jak się skończył, powie EV_MOTION_DONE.
 * Kody z protocol.md, bo powód odmowy idzie też do telefonu. */
static proto_result_t start_motion(lock_target_t target)
{
    /* Nieznane napięcie (nie było jeszcze udanego pomiaru, s_battery_mv = 0)
     * traktujemy jak za niskie, tak jak lock_ctrl nieznaną pozycję jak awarię. */
    if (s_battery_mv < BATTERY_MIN_MV) {
        ESP_LOGW(TAG, "bateria %u mV, poniżej %u mV: odmawiam ruchu", s_battery_mv,
                 BATTERY_MIN_MV);
        signal_start(SIGNAL_FAIL, SIGNAL_FAIL_MS);
        return PROTO_RES_LOW_BATTERY;
    }
    /* Awarii POT nie sprawdzamy tutaj: lock_ctrl sam odmawia ruchu bez
     * wiarygodnej pozycji i zgłasza POT_FAULT, więc ta reguła jest w jednym miejscu. */
    const esp_err_t err = lock_ctrl_move(target);
    if (err == ESP_ERR_NOT_ALLOWED) {
        ESP_LOGW(TAG, "brak kalibracji gałki: odmawiam ruchu");
        signal_start(SIGNAL_FAIL, SIGNAL_FAIL_MS);
        return PROTO_RES_NOT_CALIBRATED;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "lock_ctrl_move: %s", esp_err_to_name(err));
        return PROTO_RES_INTERNAL_ERROR;
    }
    s_moving = true;
    return PROTO_RES_OK;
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
        /* Parowanie tylko bez właściciela (protocol.md). Odmowę pokazujemy
         * czerwoną diodą, żeby przytrzymanie nie kończyło się niczym. */
        if (!auth_users_empty()) {
            ESP_LOGW(TAG, "X2 3 s: lista użytkowników niepusta, parowanie niedostępne");
            signal_start(SIGNAL_FAIL, SIGNAL_FAIL_MS);
            break;
        }
        /* Ponowne przytrzymanie w otwartym oknie liczy 60 s od nowa. */
        s_pairing_until_ms = now_ms() + PAIRING_WINDOW_MS;
        ESP_LOGI(TAG, "X2 3 s: okno parowania na %d s", PAIRING_WINDOW_MS / 1000);
        auth_identity_log();
        break;
    case IO_BTN_BOTH_LONG:
        /* Przyczynę błędu loguje auth; tu tylko nie udajemy udanego resetu. */
        if (auth_users_clear() != ESP_OK) {
            signal_start(SIGNAL_FAIL, SIGNAL_FAIL_MS);
            break;
        }
        signal_start(SIGNAL_RESET, SIGNAL_RESET_MS);
        ESP_LOGI(TAG, "oba 10 s: lista użytkowników wyczyszczona");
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
        /* Pod obciążeniem silnika napięcie ogniwa spada, więc pomiar z ruchu
         * zaniżyłby stan baterii. Następny przyjdzie za 60 s. */
        if (s_moving) {
            ESP_LOGI(TAG, "bateria %u mV w trakcie ruchu: pomijam", ev->battery.mv);
            break;
        }
        s_battery_mv = ev->battery.mv;
        s_battery_percent = ev->battery.percent;
        ESP_LOGI(TAG, "bateria: %u mV, %u %%", s_battery_mv, s_battery_percent);
        break;
    case IO_EV_POWER:
        s_usb = ev->power.usb;
        s_charging = ev->power.charging;
        ESP_LOGI(TAG, "zasilanie: USB %s, ładowanie %s", s_usb ? "tak" : "nie",
                 s_charging ? "tak" : "nie");
        break;
    }
}

static void handle_command(const ble_link_event_t *ev)
{
    auth_cmd_t cmd;
    proto_result_t result;
    if (auth_command_check(ev->frame.payload, ev->frame.len, &cmd, &result) != ESP_OK) {
        ble_link_disconnect(ev->conn_id);
        return;
    }
    /* Bez poprawnego podpisu nie wiadomo, kto pisze: auth zostawia wtedy
     * user_id = 0, nawet jeśli ramka podała inny. */
    ESP_LOGI(TAG, "komenda 0x%02X, użytkownik %u: 0x%02X", ev->frame.payload[0], cmd.user_id,
             result);
    uint8_t data[PROTO_USERS_DATA_MAX_LEN];
    uint8_t data_len = 0;
    if (result == PROTO_RES_OK && s_moving) {
        result = PROTO_RES_BUSY;        /* protocol.md: w ruchu dotyczy każdej komendy */
    }
    if (result == PROTO_RES_OK) {
        switch (cmd.cmd) {
        case PROTO_CMD_GET_STATUS:
            break;                      /* status idzie w każdym RESULT */
        case PROTO_CMD_LOCK:
        case PROTO_CMD_UNLOCK:
            result = start_motion(cmd.cmd == PROTO_CMD_LOCK ? LOCK_TARGET_LOCKED
                                                            : LOCK_TARGET_UNLOCKED);
            if (result == PROTO_RES_OK) {
                /* Telefon czeka na wynik ruchu: RESULT wyśle handle_motion_done. */
                s_motion_conn_id = ev->conn_id;
                return;
            }
            break;
        case PROTO_CMD_ADD_USER:
            result = auth_user_add(&cmd.add_user, &data[0]);
            data_len = 1;               /* user_id; przy innym wyniku niż OK auth pominie data */
            break;
        case PROTO_CMD_REMOVE_USER:
            result = auth_user_remove(cmd.remove_user_id);
            break;
        case PROTO_CMD_LIST_USERS:
            auth_user_list(data, &data_len);
            break;
        }
    }
    result_send(ev->conn_id, result, data, data_len);
}

static void handle_frame(const ble_link_event_t *ev)
{
    const uint8_t *payload = ev->frame.payload;
    const size_t payload_len = ev->frame.len;
    proto_frame_type_t resp_type = PROTO_FRAME_CHALLENGE;
    proto_result_t result = PROTO_RES_OK;
    size_t len = 0;
    esp_err_t err = ESP_FAIL;
    switch (ev->frame.type) {
    case PROTO_FRAME_HELLO:
        err = auth_hello(payload, payload_len, s_resp, sizeof(s_resp), &len);
        break;
    case PROTO_FRAME_COMMAND:
        handle_command(ev);             /* odpowiedź może wyjść dopiero po ruchu */
        return;
    case PROTO_FRAME_PAIR_REQ:
        /* Porównanie z zegarem, a nie samo „!= 0”: okno zamyka leds_update,
         * czyli dopiero po obsłużeniu tego zdarzenia. */
        err = auth_pair_begin(payload, payload_len, now_ms() < s_pairing_until_ms, s_resp,
                              sizeof(s_resp), &len, &result);
        resp_type = result == PROTO_RES_OK ? PROTO_FRAME_PAIR_RESP : PROTO_FRAME_PAIR_RESULT;
        break;
    case PROTO_FRAME_PAIR_CONFIRM:
        /* Okna nie sprawdzamy: parowanie zaczęte w oknie można dokończyć. */
        err = auth_pair_finish(payload, payload_len, s_resp, sizeof(s_resp), &len, &result);
        resp_type = PROTO_FRAME_PAIR_RESULT;
        if (err == ESP_OK && result == PROTO_RES_OK) {
            s_pairing_until_ms = 0;
            signal_start(SIGNAL_OK, SIGNAL_OK_MS);
        } else if (err == ESP_OK) {
            signal_start(SIGNAL_FAIL, SIGNAL_FAIL_MS);      /* okno zostaje: można powtórzyć */
        }
        break;
    default:
        break;                          /* typów zamka ble_link nie przepuszcza */
    }
    if (err != ESP_OK) {
        ble_link_disconnect(ev->conn_id);   /* naruszenie protokołu; opis loguje auth */
        return;
    }
    ble_link_send(ev->conn_id, resp_type, s_resp, len);
}

static void handle_ble(const ble_link_event_t *ev)
{
    if (ev->type == BLE_LINK_EV_FRAME) {
        handle_frame(ev);
        return;
    }
    /* Połączenie albo rozłączenie. Nonce i rozpoczęte parowanie nie mogą
     * przejść do następnego telefonu. Trwającego ruchu nie przerywamy: zamek
     * w pół drogi to gorszy stan niż brak odpowiedzi. */
    auth_session_reset();
    s_motion_conn_id = 0;
}

static proto_result_t motion_result(lock_motion_result_t result)
{
    switch (result) {
    case LOCK_MOTION_OK:
        return PROTO_RES_OK;
    case LOCK_MOTION_ABORTED:
        return PROTO_RES_ABORTED;
    case LOCK_MOTION_STALLED:
    case LOCK_MOTION_OVERCURRENT:
    case LOCK_MOTION_TIMEOUT:
    case LOCK_MOTION_POT_FAULT:
        break;                          /* powód widać w polu lock: JAMMED albo FAULT */
    }
    return PROTO_RES_MOTION_FAILED;
}

static void handle_motion_done(const lock_motion_report_t *report)
{
    s_moving = false;
    /* ABORTED to celowe zatrzymanie, a awarię POT pokaże sam odczyt (FAULT),
     * więc żadne z nich nie jest zablokowaniem. */
    s_last_motion_failed = report->result == LOCK_MOTION_STALLED ||
                           report->result == LOCK_MOTION_OVERCURRENT ||
                           report->result == LOCK_MOTION_TIMEOUT;
    /* Przerwanie to celowa akcja użytkownika, więc nie sygnalizujemy go
     * jako błędu. Awaria POT już tak, bo zamek nie może się ruszyć. */
    if (report->result == LOCK_MOTION_OK) {
        signal_start(SIGNAL_OK, SIGNAL_OK_MS);
    } else if (report->result != LOCK_MOTION_ABORTED) {
        signal_start(SIGNAL_FAIL, SIGNAL_FAIL_MS);
    }
    /* Świeży odczyt zamiast final_pos z raportu: status liczy jedna funkcja,
     * a 2 ms na pomiar nie ma tu znaczenia. */
    log_status("po ruchu");
    if (s_motion_conn_id != 0) {
        result_send(s_motion_conn_id, motion_result(report->result), NULL, 0);
        s_motion_conn_id = 0;
    }
}

static void core_task(void *arg)
{
    (void)arg;
    log_status("start");
    for (;;) {
        event_t ev;
        if (xQueueReceive(s_queue, &ev, wait_ticks(now_ms())) == pdTRUE) {
            switch (ev.type) {
            case EV_MOTION_DONE:
                handle_motion_done(&ev.motion);
                break;
            case EV_IO:
                handle_io(&ev.io);
                break;
            case EV_BLE:
                handle_ble(&ev.ble);
                break;
            }
        } else if (!s_moving && s_pairing_until_ms == 0) {
            /* TYMCZASOWE: bez zdarzeń log do kalibracji krańców (wypada też
             * na końcu sygnału LED). W trakcie ruchu POT czyta lock_ctrl,
             * a w oknie parowania log milczy, żeby kod QR nie uciekł z ekranu. */
            log_status("okresowo");
        }
        /* Po każdym zdarzeniu i po każdym upływie czasu: zmiana stanu albo
         * koniec sygnału mogły zmienić to, co mają pokazywać LED-y. */
        leds_update(now_ms());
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

void core_on_ble_event(const ble_link_event_t *ev, void *ctx)
{
    (void)ctx;
    const event_t e = { .type = EV_BLE, .ble = *ev };
    /* Bez limitu: po zgubionej ramce telefon nie dostałby odpowiedzi ani
     * zerwania, a zgubione rozłączenie zostawiłoby starą sesję. Czeka zadanie
     * NimBLE, ale core na nie nigdy nie czeka, więc się nie zakleszczą. */
    xQueueSend(s_queue, &e, portMAX_DELAY);
}
