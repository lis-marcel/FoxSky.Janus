/*
 * lock_ctrl.h – napęd zamka: przetwornica 12 V, sprzęgło elektromagnetyczne,
 * silnik (DRV8251), pozycja gałki z potencjometru, prąd silnika z ISEN
 * (napięcie na rezystorze pomiarowym między ISEN a masą).
 *
 * Moduł nie podejmuje decyzji (kto może otworzyć, kiedy). Wykonuje jeden ruch
 * na polecenie i zgłasza wynik przez callback. Decyzje są w core.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    LOCK_TARGET_LOCKED,
    LOCK_TARGET_UNLOCKED,
} lock_target_t;

/* Napięcia potencjometru w trzech położeniach gałki, z kalibracji. Mogą rosnąć
 * albo maleć od otwartego do zamkniętego (drzwi lewe i prawe), byle single
 * leżał między krańcami. */
typedef struct {
    uint16_t unlocked_mv;
    uint16_t single_mv;      /* zamknięty na jedno przekręcenie */
    uint16_t locked_mv;      /* zamknięty do końca */
} lock_points_t;

/* Pozycja odczytana z potencjometru w tej chwili. Nigdy nie jest pamiętana,
 * bo gałkę można przekręcić ręcznie. UNKNOWN = między punktami albo brak punktów. */
typedef enum {
    LOCK_POS_UNKNOWN,
    LOCK_POS_LOCKED,
    LOCK_POS_LOCKED_SINGLE,  /* zamknięty na jedno przekręcenie */
    LOCK_POS_UNLOCKED,
    LOCK_POS_FAULT,          /* potencjometr odłączony albo odczyt poza zakresem montażu */
} lock_pos_t;

/* Każdy wynik oznacza, że silnik, sprzęgło i przetwornica są już wyłączone. */
typedef enum {
    LOCK_MOTION_OK,          /* dojechał do celu (albo już tam był) */
    LOCK_MOTION_STALLED,     /* POT nie zbliża się do celu: rygiel stoi, ktoś trzyma
                                gałkę albo zły kierunek w konfiguracji */
    LOCK_MOTION_OVERCURRENT, /* prąd ponad próg (tylko gdy isen_limit_mv > 0) */
    LOCK_MOTION_TIMEOUT,     /* twardy limit czasu, ostatnia linia obrony */
    LOCK_MOTION_POT_FAULT,   /* bez wiarygodnej pozycji nie wolno kręcić */
    LOCK_MOTION_ABORTED,     /* przerwany przez lock_ctrl_abort() */
} lock_motion_result_t;

typedef struct {
    lock_target_t target;
    lock_motion_result_t result;
    lock_pos_t final_pos;    /* odczyt po zwolnieniu sprzęgła, już bez napędu */
    uint16_t final_pot_mv;   /* do kalibracji krańców w testach przekładni */
    uint32_t duration_ms;    /* do testów wydajnościowych i strojenia limitów */
    uint16_t peak_isen_mv;   /* w mV, bo przelicznik na mA zależy od rezystora na ISEN */
} lock_motion_report_t;

/* Wywoływany z zadania lock_ctrl. Ma być krótki: tylko wrzucić zdarzenie
 * do kolejki core. Dzięki temu lock_ctrl nie zależy od core. */
typedef void (*lock_ctrl_done_cb_t)(const lock_motion_report_t *report, void *ctx);

/* Wartości stałe dla konstrukcji urządzenia. Punkty gałki są osobno
 * (lock_points_t), bo zależą od drzwi i zmieniają się w trakcie pracy. */
typedef struct {
    /* Potencjometr */
    uint16_t pot_tolerance_mv;      /* jak blisko punktu uznajemy, że gałka w nim stoi */
    uint16_t pot_valid_min_mv;      /* poniżej: urwany suwak lub zasilanie (R17 ściąga do 0) */
    uint16_t pot_valid_max_mv;      /* powyżej: urwana masa potencjometru */
    bool     forward_increases_pot; /* czy IN1=1/IN2=0 zwiększa napięcie POT */

    /* Wykrywanie zablokowania */
    uint32_t stall_window_ms;       /* w tym oknie odległość do celu musi zmaleć... */
    uint16_t stall_min_progress_mv; /* ...co najmniej o tyle */
    uint16_t isen_limit_mv;         /* 0 = wyłączone (na razie ISEN zwarte do masy) */
    uint32_t isen_blanking_ms;      /* ignorujemy prąd rozruchowy tuż po starcie */

    /* Czasy */
    uint32_t boost_settle_ms;       /* ustalenie 12 V przed włączeniem sprzęgła */
    uint32_t clutch_engage_ms;      /* zazębienie sprzęgła przed startem silnika */
    uint32_t motion_timeout_ms;     /* twardy limit samego ruchu silnika */
} lock_ctrl_config_t;

/* Ustawia wyjścia w stan bezpieczny, przygotowuje wejścia POT i ISEN
 * w adc_shared (więc wołać po adc_shared_init), tworzy zadanie modułu. */
esp_err_t lock_ctrl_init(const lock_ctrl_config_t *cfg,
                         lock_ctrl_done_cb_t done_cb, void *ctx);

/* Ustawia punkty gałki. Bez nich moduł nie rusza silnikiem, a pozycja to UNKNOWN.
 * Wołać z main przed startem core albo z zadania core, jak lock_ctrl_move.
 * ESP_ERR_INVALID_ARG: punkty poza zakresem, za blisko siebie albo w złej
 * kolejności (zostają poprzednie); ESP_ERR_INVALID_STATE: trwa ruch. */
esp_err_t lock_ctrl_set_points(const lock_points_t *points);

/* Zleca ruch i od razu wraca; wynik przyjdzie w done_cb.
 * ESP_ERR_INVALID_STATE, jeśli ruch już trwa: nie kolejkujemy poleceń.
 * ESP_ERR_NOT_ALLOWED, jeśli nie ustawiono punktów. */
esp_err_t lock_ctrl_move(lock_target_t target);

/* Przerywa trwający ruch (np. niski VBAT). Bez ruchu nic nie robi. */
void lock_ctrl_abort(void);

/* Czyta pozycję teraz (zasilanie POT włączane tylko na pomiar). Najpierw
 * sprawdza, czy potencjometr jest podłączony, więc trwa do ok. 25 ms.
 * ESP_ERR_INVALID_STATE w trakcie ruchu, bo wtedy POT czyta pętla ruchu. */
esp_err_t lock_ctrl_read_position(lock_pos_t *pos, uint16_t *pot_mv);
