/*
 * ble_link.h – transport BLE z protocol.md (sekcje Transport i Reklamy BLE):
 * reklamy z lock_id, usługa GATT z REQ i RSP, MTU, nagłówek ramki,
 * jedno połączenie naraz i limit 30 s na połączenie.
 *
 * ble_link zna ramkę, ale nie treść wiadomości: sprawdza ver, type i len,
 * a payload oddaje przez callback. Kroki sesji sprawdza auth, a decyzje
 * podejmuje core, tak jak przy io i lock_ctrl.
 *
 * Naruszenia widoczne bez znajomości treści (zła wersja lub długość, typ
 * spoza T→Z, ramka przed odpowiedzią na poprzednią, MTU poniżej 247, brak
 * włączonych powiadomień) ble_link kończy sam: zrywa połączenie i nie
 * zgłasza ramki. Pozostałe wykrywa auth, a core zrywa przez ble_link_disconnect.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "protocol.h"

typedef enum {
    BLE_LINK_EV_CONNECTED,
    BLE_LINK_EV_DISCONNECTED,   /* z każdego powodu: telefon, zerwanie, limit 30 s */
    BLE_LINK_EV_FRAME,          /* ramka telefonu z poprawnym nagłówkiem */
} ble_link_event_type_t;

typedef struct {
    ble_link_event_type_t type;
    /* Numer połączenia, nowy przy każdym połączeniu. core oddaje go
     * w ble_link_send, więc spóźniona odpowiedź (np. RESULT po ruchu)
     * nie trafi do telefonu, który połączył się w międzyczasie. Uchwyt
     * połączenia NimBLE się do tego nie nadaje, bo bywa używany ponownie. */
    uint32_t conn_id;
    struct {                                /* tylko BLE_LINK_EV_FRAME */
        proto_frame_type_t type;            /* zawsze typ T→Z */
        uint16_t len;
        uint8_t payload[PROTO_REQ_PAYLOAD_MAX_LEN];
    } frame;
} ble_link_event_t;

/* Wywoływany z zadania NimBLE. Ma być krótki: tylko wrzucić zdarzenie
 * do kolejki core, bo w tym czasie stos BLE nie obsługuje radia. */
typedef void (*ble_link_event_cb_t)(const ble_link_event_t *ev, void *ctx);

/* Włącza BLE, rejestruje usługę i zaczyna rozgłaszać lock_id.
 * Wołać po core_init (callback ma dokąd wrzucać) i po auth_init (lock_id). */
esp_err_t ble_link_init(const uint8_t lock_id[PROTO_LOCK_ID_LEN],
                        ble_link_event_cb_t cb, void *ctx);

/* Odpowiedź na ostatnią ramkę telefonu jako powiadomienie RSP; nagłówek
 * dokłada ble_link. ESP_ERR_INVALID_STATE, gdy połączenia conn_id już nie ma
 * albo telefon nie czeka na odpowiedź (zamek nie wysyła nic bez żądania). */
esp_err_t ble_link_send(uint32_t conn_id, proto_frame_type_t type,
                        const uint8_t *payload, size_t len);

/* Zrywa połączenie bez odpowiedzi (naruszenie wykryte przez auth).
 * Gdy połączenia conn_id już nie ma, nic nie robi. */
void ble_link_disconnect(uint32_t conn_id);
