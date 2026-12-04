/*
 * lock_ctrl.c – napęd zamka.
 *
 * Kawałek 1: stan bezpieczny wyjść, kanały ADC, odczyt pozycji z potencjometru.
 * Kawałek 2: zadanie modułu, move/abort, sekwencja boost → sprzęgło → silnik,
 *            koniec ruchu po dojechaniu, limicie czasu, przerwaniu lub awarii POT.
 * Kawałek 3: zablokowanie wykrywane z postępu POT, nadmierny prąd z IPROPI,
 *            szczyt prądu w raporcie.
 */
#include "lock_ctrl.h"

#include <stdatomic.h>          /* atomic_bool dla flag współdzielonych między zadaniami */
#include <stdlib.h>             /* abs() */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_check.h"          /* ESP_RETURN_ON_*: zaloguj błąd i wyjdź w jednej linii */
#include "esp_log.h"
#include "esp_rom_sys.h"        /* esp_rom_delay_us(): czekanie krótsze niż takt FreeRTOS */
#include "esp_timer.h"          /* czas w µs: takt FreeRTOS (10 ms) jest za zgrubny na limity */

#include "pins.h"

static const char *TAG = "lock_ctrl";

/* Suwak idzie przez R14 4k7 na C7 47n; z rezystancją samego potencjometru
 * (do 2,5k) stała czasowa to ok. 0,35 ms. 2 ms to ponad 5 stałych czasowych. */
#define POT_SETTLE_US   2000
/* Pojedynczy odczyt ADC w C6 szumi na kilka mV; średnia z kilku próbek
 * wystarcza, a trwa ułamek milisekundy. */
#define ADC_SAMPLES     8
/* Jedyne tłumienie obejmujące pełny zakres napięć z potencjometru. */
#define ADC_ATTEN       ADC_ATTEN_DB_12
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
static adc_oneshot_unit_handle_t s_adc;
static adc_channel_t s_pot_chan;
static adc_channel_t s_isen_chan;
static adc_cali_handle_t s_pot_cali;
static adc_cali_handle_t s_isen_cali;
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

/* Silnik pierwszy, żeby sprzęgło nie rozłączało się pod obciążeniem;
 * przetwornica ostatnia, bo zasila i silnik, i sprzęgło. */
static void drive_off(void)
{
    gpio_set_level(PIN_MOTOR_IN1, 0);
    gpio_set_level(PIN_MOTOR_IN2, 0);
    gpio_set_level(PIN_CLUTCH_EN, 0);
    gpio_set_level(PIN_BOOST_EN, 0);
}

/* Pełny stan spoczynku, łącznie z zasilaniem POT. Po ruchu używamy drive_off(),
 * bo POT musi jeszcze zostać włączony na odczyt pozycji końcowej. */
static void drive_all_off(void)
{
    drive_off();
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
    drive_all_off();
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

/* Błędną konfigurację odrzucamy przy starcie, a nie dopiero w trakcie ruchu,
 * kiedy silnik już kręci. */
static bool config_is_valid(const lock_ctrl_config_t *c)
{
    if (c->pot_valid_min_mv >= c->pot_valid_max_mv) {
        return false;
    }
    /* Krańce poza zakresem poprawnych odczytów oznaczałyby, że każdy udany
     * ruch kończy się „awarią POT”. */
    if (c->pot_locked_mv < c->pot_valid_min_mv || c->pot_locked_mv > c->pot_valid_max_mv ||
        c->pot_unlocked_mv < c->pot_valid_min_mv || c->pot_unlocked_mv > c->pot_valid_max_mv) {
        return false;
    }
    /* Zachodzące strefy tolerancji dałyby pozycję jednocześnie LOCKED i UNLOCKED. */
    if (abs((int)c->pot_locked_mv - (int)c->pot_unlocked_mv) <= 2 * (int)c->pot_tolerance_mv) {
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

/* Przygotowuje jeden kanał na wspólnym uchwycie ADC1 z main. Konfiguracja
 * kanału nie tworzy nowej jednostki, więc nie koliduje z innymi modułami. */
static esp_err_t adc_channel_init(gpio_num_t pin, adc_channel_t *chan, adc_cali_handle_t *cali)
{
    adc_unit_t unit;
    /* Kanał wyznaczamy z numeru pinu, żeby jedynym źródłem pinów był pins.h. */
    ESP_RETURN_ON_ERROR(adc_oneshot_io_to_channel(pin, &unit, chan), TAG,
                        "GPIO%d nie jest wejściem ADC", pin);
    ESP_RETURN_ON_FALSE(unit == ADC_UNIT_1, ESP_ERR_INVALID_ARG, TAG,
                        "GPIO%d nie należy do ADC1", pin);

    const adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc, *chan, &chan_cfg), TAG,
                        "konfiguracja kanału GPIO%d", pin);

    /* C6 kompensuje przesunięcie zera osobno dla każdego kanału,
     * dlatego każdy kanał ma własny uchwyt kalibracji. */
    const adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = *chan,
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    return adc_cali_create_scheme_curve_fitting(&cali_cfg, cali);
}

/* Wynik w mV po kalibracji, nie surowe kody ADC: krańce w konfiguracji
 * są w mV, więc nie zależą od egzemplarza układu. */
static esp_err_t adc_read_mv(adc_channel_t chan, adc_cali_handle_t cali, uint16_t *out_mv)
{
    /* int wystarcza: 8 próbek po najwyżej ok. 3300 mV to ok. 26 400. */
    int sum = 0;
    for (int i = 0; i < ADC_SAMPLES; i++) {
        int mv;
        ESP_RETURN_ON_ERROR(adc_oneshot_get_calibrated_result(s_adc, cali, chan, &mv), TAG,
                            "odczyt ADC");
        sum += mv;
    }
    *out_mv = (uint16_t)(sum / ADC_SAMPLES);
    return ESP_OK;
}

static lock_pos_t classify_pot(uint16_t mv)
{
    /* Awaria sprawdzana pierwsza: strefa tolerancji krańca może sięgać poza
     * zakres poprawnych odczytów, a odczyt spoza zakresu nigdy nie jest pozycją. */
    if (mv < s_cfg.pot_valid_min_mv || mv > s_cfg.pot_valid_max_mv) {
        return LOCK_POS_FAULT;
    }
    if (abs((int)mv - (int)s_cfg.pot_locked_mv) <= s_cfg.pot_tolerance_mv) {
        return LOCK_POS_LOCKED;
    }
    if (abs((int)mv - (int)s_cfg.pot_unlocked_mv) <= s_cfg.pot_tolerance_mv) {
        return LOCK_POS_UNLOCKED;
    }
    return LOCK_POS_UNKNOWN;
}

/* Wymaga włączonego POT_SUPPLY. Błąd ADC traktujemy jak awarię POT:
 * w obu przypadkach nie znamy pozycji, więc nie wolno kręcić. */
static bool pot_sample(uint16_t *mv)
{
    return adc_read_mv(s_pot_chan, s_pot_cali, mv) == ESP_OK &&
           classify_pot(*mv) != LOCK_POS_FAULT;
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
    const bool ok = adc_read_mv(s_isen_chan, s_isen_cali, &mv) == ESP_OK;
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
    const int target_mv = (target == LOCK_TARGET_LOCKED) ? s_cfg.pot_locked_mv
                                                         : s_cfg.pot_unlocked_mv;
    const int tol = s_cfg.pot_tolerance_mv;
    uint16_t mv;

    /* Start czytamy przed włączeniem czegokolwiek: przy awarii POT albo gałce
     * już u celu przetwornica w ogóle nie rusza. */
    if (!pot_sample(&mv)) {
        return LOCK_MOTION_POT_FAULT;
    }
    if (abs(target_mv - (int)mv) <= tol) {
        return LOCK_MOTION_OK;
    }
    /* Kierunek ustalony raz na cały ruch. Gdy gałka minie cel, zatrzymujemy się
     * zamiast cofać, bo cofanie mogłoby się zamienić w oscylację wokół celu. */
    const bool increase = target_mv > (int)mv;
    /* Mnożnik kierunku: dir * (cel - POT) to odległość do celu mierzona
     * w kierunku ruchu, dodatnia, dopóki gałka nie minie celu. */
    const int dir = increase ? 1 : -1;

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
    int window_start_remaining = dir * (target_mv - (int)mv);

    for (;;) {
        if (atomic_load(&s_abort)) {
            return LOCK_MOTION_ABORTED;
        }
        if (!pot_sample(&mv)) {
            return LOCK_MOTION_POT_FAULT;
        }
        /* Wartość ujemna znaczy, że gałka minęła cel między odczytami,
         * co też kończy ruch. */
        const int remaining = dir * (target_mv - (int)mv);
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

        /* POT zasilony przez cały ruch, bo pętla czyta go co 10 ms. */
        gpio_set_level(PIN_POT_SUPPLY, 1);
        esp_rom_delay_us(POT_SETTLE_US);

        lock_motion_report_t r = { .target = target };
        r.result = motion_execute(target, &r.peak_isen_mv);

        /* Jedyne miejsce wyłączenia napędu po ruchu, wspólne dla każdego wyniku.
         * IN1=IN2=1 to w DRV8251A hamowanie: zwiera uzwojenie silnika. */
        gpio_set_level(PIN_MOTOR_IN1, 1);
        gpio_set_level(PIN_MOTOR_IN2, 1);
        vTaskDelay(pdMS_TO_TICKS(BRAKE_MS));
        drive_off();

        /* Odczyt po zwolnieniu sprzęgła: raport pokazuje, gdzie gałka
         * naprawdę została, a nie gdzie była w chwili decyzji o stopie. */
        r.final_pos = pot_sample(&r.final_pot_mv) ? classify_pot(r.final_pot_mv) : LOCK_POS_FAULT;
        gpio_set_level(PIN_POT_SUPPLY, 0);
        r.duration_ms = (uint32_t)((esp_timer_get_time() - start_us) / 1000);

        ESP_LOGI(TAG, "ruch do %s: %s, POT %u mV, IPROPI szczyt %u mV, %lu ms",
                 target == LOCK_TARGET_LOCKED ? "LOCKED" : "UNLOCKED",
                 result_name(r.result), r.final_pot_mv, r.peak_isen_mv,
                 (unsigned long)r.duration_ms);

        /* Zwalniamy przed callbackiem: core może w odpowiedzi od razu zlecić
         * kolejny ruch, a obsłuży go to samo zadanie po powrocie z callbacku. */
        atomic_store(&s_busy, false);
        s_done_cb(&r, s_done_ctx);
    }
}

esp_err_t lock_ctrl_init(const lock_ctrl_config_t *cfg, adc_oneshot_unit_handle_t adc,
                         lock_ctrl_done_cb_t done_cb, void *ctx)
{
    /* Drugie wywołanie w trakcie ruchu wyłączyłoby napęd za plecami automatu. */
    ESP_RETURN_ON_FALSE(!s_initialized, ESP_ERR_INVALID_STATE, TAG, "już zainicjalizowany");
    /* Stan bezpieczny przed sprawdzeniem argumentów: nawet błędne wywołanie
     * nie zostawi napędu w nieznanym stanie. */
    outputs_safe_init();

    ESP_RETURN_ON_FALSE(cfg && adc && done_cb, ESP_ERR_INVALID_ARG, TAG, "brak argumentu");
    ESP_RETURN_ON_FALSE(config_is_valid(cfg), ESP_ERR_INVALID_ARG, TAG, "błędna konfiguracja");
    s_cfg = *cfg;
    s_adc = adc;
    s_done_cb = done_cb;
    s_done_ctx = ctx;

    ESP_RETURN_ON_ERROR(adc_channel_init(PIN_POT, &s_pot_chan, &s_pot_cali), TAG, "kanał POT");
    ESP_RETURN_ON_ERROR(adc_channel_init(PIN_ISEN, &s_isen_chan, &s_isen_cali), TAG, "kanał IPROPI");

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

esp_err_t lock_ctrl_move(lock_target_t target)
{
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "brak init");
    ESP_RETURN_ON_FALSE(target == LOCK_TARGET_LOCKED || target == LOCK_TARGET_UNLOCKED,
                        ESP_ERR_INVALID_ARG, TAG, "zły cel");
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

    /* Potencjometr zasilamy tylko na czas pomiaru: stale włączony brałby
     * ok. 0,3 mA z baterii, a zamek przez większość życia śpi. */
    gpio_set_level(PIN_POT_SUPPLY, 1);
    /* Aktywne czekanie, bo przy FREERTOS_HZ=100 najkrótszy vTaskDelay to 10 ms. */
    esp_rom_delay_us(POT_SETTLE_US);
    uint16_t mv = 0;
    const esp_err_t err = adc_read_mv(s_pot_chan, s_pot_cali, &mv);
    gpio_set_level(PIN_POT_SUPPLY, 0);
    ESP_RETURN_ON_ERROR(err, TAG, "odczyt POT");

    *pot_mv = mv;
    *pos = classify_pot(mv);
    return ESP_OK;
}
