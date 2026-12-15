/*
 * auth.h – bezpieczeństwo zamka: tożsamość (klucz P-256, lock_id, kod
 * konfiguracyjny), lista użytkowników w NVS, parowanie właściciela,
 * sprawdzanie komend (nonce, podpis, blokada po błędach, role)
 * i podpisywanie odpowiedzi.
 *
 * auth zna treść (payload) wiadomości z protocol.md, ale nie ramkę: ver, type
 * i len obsługuje ble_link. auth rozstrzyga, czy komendę wolno wykonać;
 * czy da się ją wykonać teraz (BUSY, LOW_BATTERY) i jak, ustala core.
 *
 * Wszystkie funkcje poza auth_init i auth_lock_id (main, przed startem
 * zadań) woła wyłącznie zadanie core, więc stan
 * auth (lista, nonce, licznik błędów) ma jednego właściciela i nie potrzebuje
 * mutexa. Sesja jest jedna, bo ble_link przyjmuje jedno połączenie naraz.
 *
 * Funkcje z payloadem zwracają ESP_ERR_INVALID_SIZE dla payloadu niezgodnego
 * z protocol.md i ESP_ERR_INVALID_STATE dla wiadomości nie w swoim kroku
 * (np. COMMAND bez HELLO). W obu przypadkach połączenie zostaje zerwane bez
 * odpowiedzi. Kod wyniku z protocol.md idzie osobno, w *result.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "protocol.h"

/* Nowy użytkownik z ADD_USER, już sprawdzony: klucz to P-256, rola ADMIN albo USER. */
typedef struct {
    uint8_t pk[PROTO_PK_LEN];
    proto_role_t role;
    uint8_t name_len;
    char name[PROTO_NAME_MAX_LEN];      /* UTF-8 bez zera na końcu, jak w ramce */
} auth_new_user_t;

/* Komenda, którą wolno wykonać. Rola pochodzi z listy w zamku, nie z ramki. */
typedef struct {
    uint8_t user_id;
    proto_role_t role;
    proto_cmd_t cmd;
    union {
        auth_new_user_t add_user;       /* ADD_USER */
        uint8_t remove_user_id;         /* REMOVE_USER */
    };
} auth_cmd_t;

/* Wczytuje z NVS (namespace "janus") tożsamość zamka i listę użytkowników;
 * przy pierwszym starcie generuje klucz, lock_id i kod. Przy każdym starcie
 * wypisuje w logu treść QR: zgubioną naklejkę da się odtworzyć, a kto ma
 * dostęp do USB, jest już w środku i może zrobić reset.
 * Wołać w main po nvs_flash_init i przed adc_shared_init: przy pierwszym
 * starcie źródłem entropii jest SAR ADC, które adc_shared potem konfiguruje. */
esp_err_t auth_init(void);

/* Treść QR z naklejki i początek klucza zamka do logu. Poza startem core woła
 * to przy otwarciu okna parowania: kod jest potrzebny właśnie wtedy, a linie
 * z samego startu łatwo przegapić, zanim otworzy się konsola USB. */
void auth_identity_log(void);

/* lock_id do reklam BLE. Nie zmienia się od auth_init, więc main odczytuje
 * go przed startem zadań i podaje do ble_link_init: ble_link nie zależy
 * wtedy od auth. */
void auth_lock_id(uint8_t lock_id[PROTO_LOCK_ID_LEN]);

/* Parowanie wolno tylko bez właściciela, a pusta lista to brak właściciela. */
bool auth_users_empty(void);

/* Reset z przycisków: czyści listę w NVS. Klucz zamka i kod zostają. */
esp_err_t auth_users_clear(void);

/* Przy nowym połączeniu i po rozłączeniu: nonce i rozpoczęte parowanie
 * nie mogą przejść do następnego połączenia. */
void auth_session_reset(void);

/* PAIR_REQ. Przy otwartym oknie i pustej liście resp to PAIR_RESP, a *result
 * = OK; inaczej resp to PAIR_RESULT z PAIRING_CLOSED. Okno zna core (przycisk
 * X2), a listę auth, więc core podaje tylko stan okna. */
esp_err_t auth_pair_begin(const uint8_t *req, size_t req_len, bool window_open,
                          uint8_t *resp, size_t resp_size, size_t *resp_len,
                          proto_result_t *result);

/* PAIR_CONFIRM -> PAIR_RESULT (podpisany). Sprawdza tag_P i sig_P, przy OK
 * zapisuje telefon jako OWNER. *result (OK, AUTH_FAILED, INTERNAL_ERROR)
 * jest też w resp; core zamyka nim okno i wybiera sygnał LED. */
esp_err_t auth_pair_finish(const uint8_t *confirm, size_t confirm_len,
                           uint8_t *resp, size_t resp_size, size_t *resp_len,
                           proto_result_t *result);

/* HELLO -> CHALLENGE. Losuje nowe n_L, poprzednie przestaje działać.
 * Nie sprawdza user_id ani blokady: odpowiedź na HELLO jest zawsze taka sama,
 * więc nic nie zdradza, a kolejność kodów dotyczy COMMAND. */
esp_err_t auth_hello(const uint8_t *hello, size_t hello_len,
                     uint8_t *resp, size_t resp_size, size_t *resp_len);

/* COMMAND. Sprawdza w kolejności z protocol.md od LOCKED_OUT do FORBIDDEN
 * (cel). *result = OK znaczy, że *cmd wolno wykonać; BUSY i LOW_BATTERY
 * sprawdza dalej core. Każde wywołanie zużywa n_L, także nieudane,
 * więc powtórzona ramka dostanie EXPIRED. */
esp_err_t auth_command_check(const uint8_t *command, size_t command_len,
                             auth_cmd_t *cmd, proto_result_t *result);

/* Wykonanie komend użytkowników, po auth_command_check i sprawdzeniach core. */
proto_result_t auth_user_add(const auth_new_user_t *user, uint8_t *user_id); /* OK, USERS_FULL, USER_EXISTS, INTERNAL_ERROR */
proto_result_t auth_user_remove(uint8_t user_id);                            /* OK, NO_SUCH_USER, INTERNAL_ERROR */
void auth_user_list(uint8_t data[PROTO_USERS_DATA_MAX_LEN], uint8_t *data_len);

/* RESULT na ostatni COMMAND tej sesji, podpisany sig_L. Przy AUTH_FAILED,
 * EXPIRED i LOCKED_OUT auth sam wpisuje zera w status, cokolwiek poda core:
 * regułę „stan tylko po poprawnym podpisie” pilnuje jedno miejsce.
 * Na LOCK i UNLOCK core woła tę funkcję dopiero po ruchu. */
esp_err_t auth_result_build(proto_result_t result, const uint8_t status[PROTO_STATUS_LEN],
                            const uint8_t *data, uint8_t data_len,
                            uint8_t *resp, size_t resp_size, size_t *resp_len);
