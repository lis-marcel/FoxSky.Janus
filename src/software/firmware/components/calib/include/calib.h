/*
 * calib.h – kalibracja gałki: użytkownik ustawia ręką trzy położenia
 * (otwarty, zamknięty na jedno przekręcenie, zamknięty do końca), a moduł
 * sprawdza ich napięcia, zapisuje je w NVS i przekazuje do lock_ctrl.
 * Opis kroków i gestów: ARCHITECTURE.md, sekcja Kalibracja.
 *
 * calib pilnuje tylko kolejności i poprawności punktów. Gesty, diody i limit
 * czasu na krok należą do core.
 *
 * Wszystkie funkcje poza calib_load (main, przed startem zadań) woła wyłącznie
 * zadanie core, więc stan kalibracji nie potrzebuje mutexa. Z tego samego
 * zadania core zleca ruchy, więc w trakcie pomiaru punktu silnik stoi.
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* Położenie, na które czeka moduł. Kolejność jak w ARCHITECTURE.md. */
typedef enum {
    CALIB_STEP_UNLOCKED,    /* otwarty */
    CALIB_STEP_SINGLE,      /* zamknięty na jedno przekręcenie */
    CALIB_STEP_LOCKED,      /* zamknięty do końca */
} calib_step_t;

typedef enum {
    CALIB_NEXT,             /* punkt przyjęty, czekamy na następny */
    CALIB_DONE,             /* komplet zapisany i przekazany do lock_ctrl; koniec kalibracji */
    CALIB_REJECTED,         /* gałka się rusza, awaria POT albo zły odstęp; krok bez zmian */
    CALIB_SAVE_FAILED,      /* błąd zapisu; działają stare punkty, krok bez zmian,
                               więc ostatni punkt można zapisać jeszcze raz */
} calib_result_t;

/* Wczytuje punkty z NVS (namespace "janus") i przekazuje je do lock_ctrl.
 * Wołać po nvs_flash_init i lock_ctrl_init. ESP_ERR_NOT_FOUND = zamek nie był
 * kalibrowany. Żaden błąd nie jest powodem do zatrzymania startu: bez punktów
 * lock_ctrl odmawia ruchu, a kalibrację można zrobić od nowa. */
esp_err_t calib_load(void);

/* Zaczyna od pierwszego kroku, także w trakcie kalibracji. Dotychczasowe
 * punkty działają, dopóki nowy komplet nie zostanie zapisany. */
void calib_start(void);

/* Mierzy bieżące położenie gałki jako punkt dla bieżącego kroku.
 * Trwa do ok. 0,25 s, bo sprawdza, czy gałka stoi. */
calib_result_t calib_capture(void);

/* Kończy bez zapisu. Poza kalibracją nic nie robi. */
void calib_cancel(void);

bool calib_active(void);

/* Ma znaczenie tylko w trakcie kalibracji. */
calib_step_t calib_step(void);
