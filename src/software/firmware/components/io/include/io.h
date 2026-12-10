/*
 * io.h – interfejs użytkownika na zamku i czujniki zasilania: przyciski X1/X2
 * (gesty), diody LED (wzorce), napięcie ogniwa, obecność USB, ładowanie.
 *
 * io niczego nie decyduje: zgłasza zdarzenia przez callback, a co znaczy gest,
 * kolor LED-a albo niskie napięcie, ustala core.
 *
 * Kontaktron (PIN_REED) to placeholder: nie wiadomo, czy zostanie, więc io
 * go nie konfiguruje. Jeśli wróci, dojdzie zdarzenie IO_EV_DOOR na wzór IO_EV_POWER.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Gesty wg ARCHITECTURE.md, sekcja Przyciski. Seria trwa od pierwszego
 * wciśnięcia do puszczenia obu przycisków i daje najwyżej jeden gest. */
typedef enum {
    IO_BTN_PRESS,       /* początek serii; core przerywa nim ruch */
    IO_BTN_X1_SHORT,    /* X1 puszczony przed upływem 1 s, X2 nietknięty */
    IO_BTN_X2_SHORT,    /* X2 puszczony przed upływem 1 s, X1 nietknięty */
    IO_BTN_X2_LONG,     /* sam X2 trzymany 3 s; zgłaszany jeszcze w trakcie trzymania */
    IO_BTN_BOTH_LONG,   /* oba trzymane razem 10 s */
} io_button_event_t;

typedef enum {
    IO_EV_BUTTON,
    IO_EV_BATTERY,      /* raz po starcie i potem co 60 s */
    IO_EV_POWER,        /* raz po starcie i przy każdej zmianie USB_PG lub CHG_STAT */
} io_event_type_t;

typedef struct {
    io_event_type_t type;
    union {
        io_button_event_t button;
        struct {
            uint16_t mv;        /* napięcie ogniwa, już przeliczone z dzielnika */
            uint8_t percent;    /* przybliżenie z krzywej Li-ion, 0–100 */
        } battery;
        struct {
            bool usb;           /* zasilanie z USB obecne */
            bool charging;      /* ładowarka ładuje ogniwo */
        } power;
    };
} io_event_t;

/* Wywoływany z zadania io. Ma być krótki: tylko wrzucić zdarzenie
 * do kolejki core. Dzięki temu io nie zależy od core. */
typedef void (*io_event_cb_t)(const io_event_t *ev, void *ctx);

/* Nazwy od kolorów, a nie numerów, bo core wybiera LED po znaczeniu koloru. */
typedef enum {
    IO_LED_BLUE,        /* D1 */
    IO_LED_GREEN,       /* D2 */
    IO_LED_RED,         /* D3 */
} io_led_t;

typedef enum {
    IO_LED_OFF,
    IO_LED_ON,
    IO_LED_BLINK_SLOW,  /* 1 Hz */
    IO_LED_BLINK_FAST,  /* 5 Hz */
} io_led_pattern_t;

/* Konfiguruje piny i przerwania, wejście VBAT w adc_shared, tworzy zadanie.
 * Zaraz potem wysyła stan początkowy (BATTERY, POWER), więc wołać
 * po adc_shared_init i core_init. */
esp_err_t io_init(io_event_cb_t cb, void *ctx);

/* Ustawia wzorzec jednego LED-a. Można wołać z dowolnego zadania. */
void io_led_set(io_led_t led, io_led_pattern_t pattern);
