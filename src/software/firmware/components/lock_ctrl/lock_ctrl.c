/*
 * lock_ctrl.c – napęd zamka.
 *
 * Kawałek 1: stan bezpieczny wyjść, kanały ADC, odczyt pozycji z potencjometru.
 * Kawałek 2: zadanie modułu, move/abort, sekwencja boost → sprzęgło → silnik,
 *            koniec ruchu po dojechaniu, limicie czasu, przerwaniu lub awarii POT.
 * Kawałek 3: zablokowanie wykrywane z postępu POT, nadmierny prąd z ISEN,
 *            szczyt prądu w raporcie.
 * Później:   kanały, kalibracja i uśrednianie ADC przeniesione do adc_shared,
 *            bo z ADC1 korzysta też io (VBAT); wykrywanie odłączonego
 *            potencjometru osobną próbą z pull-upem (pot_connected);
 *            punkty gałki z kalibracji zamiast stałych krańców z konfiguracji.
 */
#include "lock_ctrl.h"

#include <stdatomic.h>          /* atomic_bool dla flag współdzielonych między zadaniami */
#include <stdlib.h>             /* abs() */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"
#include "esp_rom_sys.h"        /* esp_rom_delay_us(): czekanie krótsze niż takt FreeRTOS */
#include "esp_timer.h"          /* czas w µs: takt FreeRTOS (10 ms) jest za zgrubny na limity */

#include "adc_shared.h"
#include "pins.h"

static const char *TAG = "lock_ctrl";

/* Suwak idzie przez R14 4k7 na C7 47n; z rezystancją samego potencjometru
 * (do 2,5k) stała czasowa to ok. 0,35 ms. 2 ms to ponad 5 stałych czasowych. */
#define POT_SETTLE_US   2000
/* Próba podłączenia (pot_connected). Wewnętrzny pull-up ma ok. 45k, więc C7
 * ładuje się ze stałą ok. 2 ms; 2 takty to 10–20 ms, czyli co najmniej 4 stałe. */
#define POT_TEST_TICKS  2
/* Podłączony potencjometr 10k daje w próbie najwyżej ok. 0,5 V, odłączony
 * ok. 3,2 V (przeciw pull-upowi ciągnie wtedy tylko R17 1M). */
#define POT_TEST_OPEN_MV 1500
/* Hamowanie przed wybiegiem, żeby gałka mniej przejeżdżała cel. Do strojenia. */
#define BRAKE_MS        50
/* ESP_LOGI z formatowaniem potrzebuje ok. 2 kB stosu; reszta to zapas. */
#define TASK_STACK      3072
/* Wyżej niż zwykłe zadania aplikacji (priorytet 1), żeby pętla ruchu nie
 * czekała na core ani logi; niżej niż zadania systemowe ESP-IDF. */
#define TASK_PRIO       5

/* Stan modułu w zmiennych statycznych, a nie w obiekcie przekazywanym przez
 * uchwyt: płytka ma jeden napęd, więc druga instancja nie ma sensu. */
static lock_ctrl_config_t s_cfg;   /* kopia, żeby wywołujący nie musiał trzymać swojej */
/* Pisze je tylko set_points i tylko poza ruchem, więc zadanie w trakcie ruchu
 * czyta je bez blokady. */
static lock_points_t s_points;
static bool s_has_points;
static adc_input_t s_pot;
static adc_input_t s_isen;
/* Funkcje API odrzucają wywołania przed init: bez kanałów ADC i zadania
 * nie byłoby czym czytać pozycji ani kto miałby wykonać ruch. */
static bool s_initialized;

static lock_ctrl_done_cb_t s_done_cb;
static void *s_done_ctx;
static TaskHandle_t s_task;
/* Zapisywane w move() przed obudzeniem zadania, czytane tylko przez zadanie. */
static lock_target_t s_target;
/* Atomowe, bo piszą je inne zadania (core) niż to, które je czyta. */
static atomic_bool s_busy;    /* ustawia move(), zeruje zadanie po zakończeniu ruchu */
static atomic_bool s_abort;   /* ustawia abort(), zeruje move() przed nowym ruchem */

/* Stan spoczynku. Silnik pierwszy, żeby sprzęgło nie rozłączało się pod
 * obciążeniem; przetwornica po nich, bo zasila i silnik, i sprzęgło. */
static void drive_off(void)
{
    gpio_set_level(PIN_MOTOR_IN1, 0);
    gpio_set_level(PIN_MOTOR_IN2, 0);
    gpio_set_level(PIN_CLUTCH_EN, 0);
    gpio_set_level(PIN_BOOST_EN, 0);
    gpio_set_level(PIN_POT_SUPPLY, 0);
}

/* PIN_ISEN celowo nie występuje: GPIO3 obsługuje wyłącznie sterownik ADC. */
static void outputs_safe_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_BOOST_EN) | (1ULL << PIN_CLUTCH_EN) |
                        (1ULL << PIN_MOTOR_IN1) | (1ULL << PIN_MOTOR_IN2) |
                        (1ULL << PIN_POT_SUPPLY),
        .mode = GPIO_MODE_OUTPUT,
    };
    /* Poziom ustawiamy przed przełączeniem na wyjście, żeby nie było szpilki. */
    drive_off();
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

/* Błędną konfigurację odrzucamy przy starcie, a nie dopiero w trakcie ruchu,
 * kiedy silnik już kręci. */
static bool config_is_valid(const lock_ctrl_config_t *c)
{
    if (c->pot_valid_min_mv >= c->pot_valid_max_mv) {
        return false;
    }
    /* Zerowe limity wyłączyłyby zabezpieczenia ruchu. Przy zerowym progu postępu
     * stojąca gałka nigdy nie zostałaby uznana za zablokowaną. */
    if (c->pot_tolerance_mv == 0 || c->stall_window_ms == 0 || c->stall_min_progress_mv == 0 ||
        c->motion_timeout_ms == 0) {
        return false;
    }
    /* Okno postępu albo czas ignorowania prądu dłuższe niż cały ruch oznaczałyby,
     * że dane zabezpieczenie nigdy nie zdąży zadziałać przed limitem czasu. */
    if (c->stall_window_ms >= c->motion_timeout_ms) {
        return false;
    }
    return c->isen_limit_mv == 0 || c->isen_blanking_ms < c->motion_timeout_ms;
}

static bool pot_in_range(uint16_t mv)
{
    return mv >= s_cfg.pot_valid_min_mv && mv <= s_cfg.pot_valid_max_mv;
}

/* Sprawdzamy także tutaj, choć calib sprawdza punkty przy zapisie: od nich
 * zależy, gdzie stanie silnik, a wpis w NVS mógł zrobić inny firmware. */
static bool points_are_valid(const lock_points_t *p)
{
    /* Punkt poza zakresem poprawnych odczytów oznaczałby, że każdy udany
     * ruch kończy się „awarią POT”. */
    if (!pot_in_range(p->unlocked_mv) || !pot_in_range(p->single_mv) ||
        !pot_in_range(p->locked_mv)) {
        return false;
    }
    const int first = (int)p->single_mv - (int)p->unlocked_mv;
    const int second = (int)p->locked_mv - (int)p->single_mv;
    /* Przeciwne znaki znaczą, że jedno przekręcenie nie leży między krańcami. */
    if ((first > 0) != (second > 0)) {
        return false;
    }
    /* Zachodzące strefy tolerancji dałyby dwie pozycje naraz. */
    return abs(first) > 2 * (int)s_cfg.pot_tolerance_mv &&
           abs(second) > 2 * (int)s_cfg.pot_tolerance_mv;
}

/* Droga gałki od punktu „otwarty” w stronę „zamknięty”, w mV. Reszta kodu liczy
 * na niej, a nie na napięciu, więc nie musi wiedzieć, czy zamykanie zwiększa,
 * czy zmniejsza odczyt (drzwi lewe i prawe). */
static int travel_mv(uint16_t mv)
{
    const int d = (int)mv - (int)s_points.unlocked_mv;
    return s_points.locked_mv > s_points.unlocked_mv ? d : -d;
}

/* Ile zostało do celu; ujemne, gdy gałka jest już za nim. */
static int remaining_mv(lock_target_t target, uint16_t mv)
{
    const int travel = travel_mv(mv);
    return target == LOCK_TARGET_LOCKED ? travel_mv(s_points.locked_mv) - travel : travel;
}

static lock_pos_t classify_pot(uint16_t mv)
{
    /* Awaria sprawdzana pierwsza: strefa krańca jest z zewnątrz otwarta,
     * a odczyt spoza zakresu nigdy nie jest pozycją. */
    if (!pot_in_range(mv)) {
        return LOCK_POS_FAULT;
    }
    if (!s_has_points) {
        return LOCK_POS_UNKNOWN;
    }
    /* Za krańcem to nadal kraniec: przy kalibracji gałka mogła nie stać
     * na samym oporze, a dalej przekręcony rygiel nie jest mniej zamknięty. */
    const int tol = s_cfg.pot_tolerance_mv;
    if (remaining_mv(LOCK_TARGET_LOCKED, mv) <= tol) {
        return LOCK_POS_LOCKED;
    }
    if (remaining_mv(LOCK_TARGET_UNLOCKED, mv) <= tol) {
        return LOCK_POS_UNLOCKED;
    }
    if (abs((int)mv - (int)s_points.single_mv) <= tol) {
        return LOCK_POS_LOCKED_SINGLE;
    }
    return LOCK_POS_UNKNOWN;
}

/* Wymaga włączonego POT_SUPPLY. Błąd ADC (także zbyt długo zajęty ADC1)
 * traktujemy jak awarię POT: nie znamy pozycji, więc nie wolno kręcić. */
static bool pot_sample(uint16_t *mv)
{
    return adc_shared_read_mv(&s_pot, mv) == ESP_OK &&
           classify_pot(*mv) != LOCK_POS_FAULT;
}

/* Czy suwak jest podłączony. Z samej pozycji tego nie widać: krańce zajmują
 * oba końce skali, a suwak ściągnięty do masy przez R17 daje ok. 8 mV, czyli
 * to samo co gałka na krańcu. Przy POT_SUPPLY = 0 oba końce potencjometru są na masie,
 * więc pull-up podniesie napięcie tylko wtedy, gdy suwak wisi w powietrzu.
 * Wołać przy wyłączonym POT_SUPPLY, czyli nigdy w pętli ruchu. */
static bool pot_connected(void)
{
    static int last = -1;   /* log tylko przy zmianie, bo pozycję czytamy często */
    uint16_t mv = 0;
    gpio_pullup_en(PIN_POT);
    vTaskDelay(POT_TEST_TICKS);
    const esp_err_t err = adc_shared_read_mv(&s_pot, &mv);
    gpio_pullup_dis(PIN_POT);       /* zawsze, bo zafałszowałby pomiar pozycji */
    /* Nieudany odczyt jak brak potencjometru: w obu przypadkach nie znamy pozycji. */
    const bool connected = err == ESP_OK && mv < POT_TEST_OPEN_MV;
    if (connected != last) {
        last = connected;
        if (connected) {
            ESP_LOGI(TAG, "potencjometr podłączony (próba %u mV)", mv);
        } else {
            ESP_LOGE(TAG, "potencjometr odłączony (próba %u mV)", mv);
        }
    }
    return connected;
}

static void pot_power_on(void)
{
    gpio_set_level(PIN_POT_SUPPLY, 1);
    /* Aktywne czekanie, bo przy FREERTOS_HZ=100 najkrótszy vTaskDelay to 10 ms. */
    esp_rom_delay_us(POT_SETTLE_US);
}

/* Pełny pomiar pozycji poza pętlą ruchu. Potencjometr zasilamy tylko na ten
 * czas: stale włączony brałby ok. 0,3 mA z baterii, a zamek przez większość
 * życia śpi. Odłączony potencjometr to FAULT i 0 mV. */
static esp_err_t position_measure(lock_pos_t *pos, uint16_t *pot_mv)
{
    *pos = LOCK_POS_FAULT;
    *pot_mv = 0;
    if (!pot_connected()) {
        return ESP_OK;
    }
    pot_power_on();
    const esp_err_t err = adc_shared_read_mv(&s_pot, pot_mv);
    gpio_set_level(PIN_POT_SUPPLY, 0);
    ESP_RETURN_ON_ERROR(err, TAG, "odczyt POT");
    *pos = classify_pot(*pot_mv);
    return ESP_OK;
}

/* Czekanie po jednym takcie (10 ms), żeby abort działał także w trakcie
 * ustalania 12 V i zazębiania sprzęgła. Zwraca true, gdy przerwano. */
static bool wait_ms_or_abort(uint32_t ms)
{
    const int64_t end_us = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < end_us) {
        if (atomic_load(&s_abort)) {
            return true;
        }
        vTaskDelay(1);
    }
    return atomic_load(&s_abort);
}

/* Szczyt zapisujemy także przy wyłączonym progu: z raportów zwykłych ruchów
 * dobierzemy próg, zanim go włączymy. Zwraca true, gdy trzeba przerwać ruch. */
static bool isen_too_high(uint16_t *peak_mv)
{
    uint16_t mv = 0;
    const bool ok = adc_shared_read_mv(&s_isen, &mv) == ESP_OK;
    if (ok && mv > *peak_mv) {
        *peak_mv = mv;
    }
    if (s_cfg.isen_limit_mv == 0) {
        return false;
    }
    /* Nieznany prąd traktujemy jak za duży, tak jak nieznaną pozycję jak awarię POT. */
    return !ok || mv > s_cfg.isen_limit_mv;
}

static void motor_run(bool increase_pot)
{
    /* Kierunek wynika z potencjometru; forward_increases_pot ustalamy raz na płytce. */
    const bool forward = (increase_pot == s_cfg.forward_increases_pot);
    gpio_set_level(PIN_MOTOR_IN1, forward ? 1 : 0);
    gpio_set_level(PIN_MOTOR_IN2, forward ? 0 : 1);
}

/* Sam przebieg ruchu. Napędu tu nie wyłączamy: robi to wywołujący, w jednym
 * miejscu dla każdego wyniku, więc żaden return nie zostawi włączonego silnika. */
static lock_motion_result_t motion_execute(lock_target_t target, uint16_t *peak_isen_mv)
{
    const int tol = s_cfg.pot_tolerance_mv;
    uint16_t mv;

    /* Start czytamy przed włączeniem czegokolwiek: przy awarii POT albo gałce
     * już u celu przetwornica w ogóle nie rusza. */
    if (!pot_sample(&mv)) {
        return LOCK_MOTION_POT_FAULT;
    }
    if (remaining_mv(target, mv) <= tol) {
        return LOCK_MOTION_OK;
    }
    /* Kierunek wynika z punktów i jest stały na cały ruch. Gdy gałka minie cel,
     * zatrzymujemy się zamiast cofać, bo cofanie mogłoby się zamienić
     * w oscylację wokół celu. */
    const bool increase = (target == LOCK_TARGET_LOCKED) ==
                          (s_points.locked_mv > s_points.unlocked_mv);

    gpio_set_level(PIN_BOOST_EN, 1);
    if (wait_ms_or_abort(s_cfg.boost_settle_ms)) {
        return LOCK_MOTION_ABORTED;
    }
    gpio_set_level(PIN_CLUTCH_EN, 1);
    if (wait_ms_or_abort(s_cfg.clutch_engage_ms)) {
        return LOCK_MOTION_ABORTED;
    }

    motor_run(increase);
    const int64_t motor_start_us = esp_timer_get_time();
    /* Limit liczony od startu silnika: motion_timeout_ms dotyczy samego ruchu,
     * czasy przetwornicy i sprzęgła mają własne parametry. */
    const int64_t deadline_us = motor_start_us + (int64_t)s_cfg.motion_timeout_ms * 1000;
    /* Prąd rozruchowy jest wielokrotnie większy od roboczego; bez tego okna
     * każdy start silnika wyglądałby jak zablokowanie. */
    const int64_t blanking_end_us = motor_start_us + (int64_t)s_cfg.isen_blanking_ms * 1000;
    /* Postęp sprawdzamy w kolejnych oknach: na początku okna zapamiętujemy
     * odległość do celu, na końcu sprawdzamy, o ile zmalała. */
    int64_t window_start_us = motor_start_us;
    int window_start_remaining = remaining_mv(target, mv);

    for (;;) {
        if (atomic_load(&s_abort)) {
            return LOCK_MOTION_ABORTED;
        }
        if (!pot_sample(&mv)) {
            return LOCK_MOTION_POT_FAULT;
        }
        /* Wartość ujemna znaczy, że gałka minęła cel między odczytami,
         * co też kończy ruch. */
        const int remaining = remaining_mv(target, mv);
        if (remaining <= tol) {
            return LOCK_MOTION_OK;
        }
        const int64_t now_us = esp_timer_get_time();
        if (now_us >= deadline_us) {
            return LOCK_MOTION_TIMEOUT;
        }
        if (now_us >= blanking_end_us && isen_too_high(peak_isen_mv)) {
            return LOCK_MOTION_OVERCURRENT;
        }
        if (now_us - window_start_us >= (int64_t)s_cfg.stall_window_ms * 1000) {
            /* Za mały postęp obejmuje też ruch od celu (postęp ujemny),
             * czyli błędne forward_increases_pot w konfiguracji. */
            if (window_start_remaining - remaining < s_cfg.stall_min_progress_mv) {
                return LOCK_MOTION_STALLED;
            }
            window_start_us = now_us;
            window_start_remaining = remaining;
        }
        /* Jeden takt (10 ms) to okres próbkowania POT; przy okazji oddajemy
         * procesor zadaniom o niższym priorytecie, np. BLE i core. */
        vTaskDelay(1);
    }
}

/* Nazwa do logów, żeby przy testach nie sprawdzać kolejności w enumie. */
static const char *result_name(lock_motion_result_t result)
{
    switch (result) {
    case LOCK_MOTION_OK:          return "OK";
    case LOCK_MOTION_STALLED:     return "STALLED";
    case LOCK_MOTION_OVERCURRENT: return "OVERCURRENT";
    case LOCK_MOTION_TIMEOUT:     return "TIMEOUT";
    case LOCK_MOTION_POT_FAULT:   return "POT_FAULT";
    case LOCK_MOTION_ABORTED:     return "ABORTED";
    }
    return "?";
}

/* Zadanie wykonujące ruchy. Bez polecenia śpi i nie zużywa procesora. */
static void lock_ctrl_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* Powiadomienie zadania zamiast kolejki: dzięki s_busy naraz czeka
         * najwyżej jedno polecenie, a sam cel leży w s_target. */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        /* Kopia lokalna, żeby cały ruch i raport dotyczyły tego samego celu. */
        const lock_target_t target = s_target;
        /* Czas od polecenia do wyłączenia napędu, czyli to, co widzi użytkownik. */
        const int64_t start_us = esp_timer_get_time();

        lock_motion_report_t r = { .target = target, .result = LOCK_MOTION_POT_FAULT };
        if (pot_connected()) {
            pot_power_on();     /* na cały ruch, bo pętla czyta POT co 10 ms */
            r.result = motion_execute(target, &r.peak_isen_mv);
        }

        /* Jedyne miejsce wyłączenia napędu po ruchu, wspólne dla każdego wyniku.
         * IN1=IN2=1 to w DRV8251 hamowanie: zwiera uzwojenie silnika. */
        gpio_set_level(PIN_MOTOR_IN1, 1);
        gpio_set_level(PIN_MOTOR_IN2, 1);
        vTaskDelay(pdMS_TO_TICKS(BRAKE_MS));
        drive_off();

        /* Odczyt po zwolnieniu sprzęgła: raport pokazuje, gdzie gałka
         * naprawdę została, a nie gdzie była w chwili decyzji o stopie.
         * Błąd odczytu zostawia FAULT. */
        position_measure(&r.final_pos, &r.final_pot_mv);
        /* Przewód suwaka urwany w trakcie zamykania wygląda w pętli jak
         * dojechanie do celu. Silnik wtedy staje, ale sukcesu nie zgłaszamy. */
        if (r.result == LOCK_MOTION_OK && r.final_pos == LOCK_POS_FAULT) {
            r.result = LOCK_MOTION_POT_FAULT;
        }
        r.duration_ms = (uint32_t)((esp_timer_get_time() - start_us) / 1000);

        ESP_LOGI(TAG, "ruch do %s: %s, POT %u mV, ISEN szczyt %u mV, %lu ms",
                 target == LOCK_TARGET_LOCKED ? "LOCKED" : "UNLOCKED",
                 result_name(r.result), r.final_pot_mv, r.peak_isen_mv,
                 (unsigned long)r.duration_ms);

        /* Zwalniamy przed callbackiem: core może w odpowiedzi od razu zlecić
         * kolejny ruch, a obsłuży go to samo zadanie po powrocie z callbacku. */
        atomic_store(&s_busy, false);
        s_done_cb(&r, s_done_ctx);
    }
}

esp_err_t lock_ctrl_init(const lock_ctrl_config_t *cfg, lock_ctrl_done_cb_t done_cb, void *ctx)
{
    /* Drugie wywołanie w trakcie ruchu wyłączyłoby napęd za plecami automatu. */
    ESP_RETURN_ON_FALSE(!s_initialized, ESP_ERR_INVALID_STATE, TAG, "już zainicjalizowany");
    /* Stan bezpieczny przed sprawdzeniem argumentów: nawet błędne wywołanie
     * nie zostawi napędu w nieznanym stanie. */
    outputs_safe_init();

    ESP_RETURN_ON_FALSE(cfg && done_cb, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    ESP_RETURN_ON_FALSE(config_is_valid(cfg), ESP_ERR_INVALID_ARG, TAG, "błędna konfiguracja");
    s_cfg = *cfg;
    s_done_cb = done_cb;
    s_done_ctx = ctx;

    ESP_RETURN_ON_ERROR(adc_shared_input_init(PIN_POT, &s_pot), TAG, "wejście POT");
    ESP_RETURN_ON_ERROR(adc_shared_input_init(PIN_ISEN, &s_isen), TAG, "wejście ISEN");

    /* Zadanie tworzymy na końcu: jeśli wcześniejszy krok zawiedzie,
     * nie zostanie zadanie bez skonfigurowanego ADC. */
    ESP_RETURN_ON_FALSE(xTaskCreate(lock_ctrl_task, "lock_ctrl", TASK_STACK, NULL, TASK_PRIO,
                                    &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "zadanie lock_ctrl");
    /* Dopiero teraz API przyjmuje wywołania, czyli po udanym przejściu wszystkich kroków. */
    s_initialized = true;
    ESP_LOGI(TAG, "gotowy");
    return ESP_OK;
}

esp_err_t lock_ctrl_set_points(const lock_points_t *points)
{
    ESP_RETURN_ON_FALSE(points, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "brak init");
    /* Zmiana punktów w ruchu przestawiłaby cel pod pracującym silnikiem. */
    ESP_RETURN_ON_FALSE(!atomic_load(&s_busy), ESP_ERR_INVALID_STATE, TAG, "trwa ruch");
    ESP_RETURN_ON_FALSE(points_are_valid(points), ESP_ERR_INVALID_ARG, TAG,
                        "złe punkty: %u / %u / %u mV", points->unlocked_mv,
                        points->single_mv, points->locked_mv);
    s_points = *points;
    s_has_points = true;
    ESP_LOGI(TAG, "punkty: otwarty %u, jedno przekręcenie %u, zamknięty %u mV",
             points->unlocked_mv, points->single_mv, points->locked_mv);
    return ESP_OK;
}

esp_err_t lock_ctrl_move(lock_target_t target)
{
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "brak init");
    ESP_RETURN_ON_FALSE(target == LOCK_TARGET_LOCKED || target == LOCK_TARGET_UNLOCKED,
                        ESP_ERR_INVALID_ARG, TAG, "zły cel");
    /* Bez punktów nie wiadomo, gdzie zatrzymać silnik. Bez logu błędu, bo przed
     * pierwszą kalibracją to zwykły stan; odmowę opisuje core. */
    if (!s_has_points) {
        return ESP_ERR_NOT_ALLOWED;
    }
    /* Sprawdzenie i zajęcie w jednym kroku: z dwóch równoczesnych wywołań
     * przejdzie tylko jedno. */
    bool expected = false;
    if (!atomic_compare_exchange_strong(&s_busy, &expected, true)) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Abort sprzed tego polecenia nie może przerwać nowego ruchu. */
    atomic_store(&s_abort, false);
    /* Cel zapisany przed obudzeniem: zadanie czyta s_target dopiero po
     * otrzymaniu powiadomienia, więc zawsze widzi już nową wartość. */
    s_target = target;
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

void lock_ctrl_abort(void)
{
    /* Bez ruchu flaga nic nie robi, a move() i tak ją czyści. */
    atomic_store(&s_abort, true);
}

esp_err_t lock_ctrl_read_position(lock_pos_t *pos, uint16_t *pot_mv)
{
    ESP_RETURN_ON_FALSE(pos && pot_mv, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "brak init");
    /* W trakcie ruchu POT czyta zadanie; wyłączenie tu zasilania POT
     * zepsułoby mu odczyt. Wywołujący dostanie pozycję w raporcie.
     * Założenie: move() i read_position() woła to samo zadanie (core),
     * więc między tym sprawdzeniem a odczytem ruch nie może się zacząć. */
    if (atomic_load(&s_busy)) {
        return ESP_ERR_INVALID_STATE;
    }

    return position_measure(pos, pot_mv);
}
