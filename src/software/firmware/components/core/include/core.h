/*
 * core.h – główny automat zamka: jedno zadanie z kolejką zdarzeń i jedyne
 * miejsce decyzji (co zrobić po przycisku, po komendzie z BLE, po ruchu).
 *
 * Moduły nie znają core: zgłaszają się przez własne callbacki, a main
 * podpina pod nie funkcje core_on_*. Te funkcje tylko wrzucają zdarzenie
 * do kolejki, więc można je wołać z dowolnego zadania.
 */
#pragma once

#include "esp_err.h"
#include "lock_ctrl.h"

/* Tworzy kolejkę zdarzeń. Wołać pierwsze, przed init innych modułów,
 * żeby ich callbacki od początku miały dokąd wrzucić zdarzenie. */
esp_err_t core_init(void);

/* Tworzy zadanie core. Wołać po init wszystkich modułów, bo zadanie
 * od razu czyta pozycję z lock_ctrl. */
esp_err_t core_start(void);

/* Ma typ lock_ctrl_done_cb_t: main podaje ją do lock_ctrl_init. */
void core_on_motion_done(const lock_motion_report_t *report, void *ctx);

/* TYMCZASOWE do czasu modułu io: main wykrywa krótkie naciśnięcia
 * i woła tę funkcję. Razem z io zastąpi ją adapter callbacku io
 * z gestami (krótko, X2 3 s, oba 10 s). */
typedef enum {
    CORE_BUTTON_X1,
    CORE_BUTTON_X2,
} core_button_t;
void core_on_button(core_button_t button);
