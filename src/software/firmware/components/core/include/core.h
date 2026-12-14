/*
 * core.h – główny automat zamka: jedno zadanie z kolejką zdarzeń i jedyne
 * miejsce decyzji (co zrobić po przycisku, po komendzie z BLE, po ruchu).
 *
 * Moduły nie znają core: zgłaszają się przez własne callbacki, a main
 * podpina pod nie funkcje core_on_*. Te funkcje tylko wrzucają zdarzenie
 * do kolejki, więc można je wołać z dowolnego zadania.
 */
#pragma once

#include "ble_link.h"
#include "esp_err.h"
#include "io.h"
#include "lock_ctrl.h"

/* Tworzy kolejkę zdarzeń. Wołać pierwsze, przed init innych modułów,
 * żeby ich callbacki od początku miały dokąd wrzucić zdarzenie. */
esp_err_t core_init(void);

/* Tworzy zadanie core. Wołać po init wszystkich modułów, bo zadanie
 * od razu czyta pozycję z lock_ctrl. */
esp_err_t core_start(void);

/* Ma typ lock_ctrl_done_cb_t: main podaje ją do lock_ctrl_init. */
void core_on_motion_done(const lock_motion_report_t *report, void *ctx);

/* Ma typ io_event_cb_t: main podaje ją do io_init. */
void core_on_io_event(const io_event_t *ev, void *ctx);

/* Ma typ ble_link_event_cb_t: main podaje ją do ble_link_init. */
void core_on_ble_event(const ble_link_event_t *ev, void *ctx);
