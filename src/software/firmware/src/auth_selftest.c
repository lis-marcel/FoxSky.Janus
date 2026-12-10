/*
 * auth_selftest.c – TYMCZASOWY test modułu auth bez telefonu i bez BLE.
 * Usuniemy go razem z wywołaniem w main, gdy ruszy ble_link.
 *
 * Udaje telefony: generuje ich klucze P-256, paruje właściciela i podpisuje
 * COMMAND tak jak aplikacja (protocol.md). Odpowiada jak przyszły core
 * (sprawdzenie, wykonanie komend listy, RESULT) i każdą odpowiedź zamka
 * sprawdza tak jak telefon: tag_L, podpis PAIR_RESULT i RESULT kluczem pk_L
 * z PAIR_RESP, zera w status, pole data. Podpisywane treści składa w jednym
 * buforze, a nie po kawałku jak auth, więc błąd w kolejności pól wyszedłby
 * jako AUTH_FAILED albo zły podpis.
 *
 * Na starcie czyści listę użytkowników: prawdziwych jeszcze nie ma, a bez tego
 * każdy restart dodawałby nowe klucze testowe, aż do USERS_FULL.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/pk.h"
#include "mbedtls/psa_util.h"       /* mbedtls_ecdsa_raw_to_der */
#include "nvs.h"
#include "psa/crypto.h"

#include "auth.h"

static const char *TAG = "auth_test";

/* Z zapasem; zmierzone zużycie wypisujemy na końcu, przyda się do stosu core. */
#define TEST_STACK      8192
#define CMD_LABEL       "JANUS-CMD"
#define RES_LABEL       "JANUS-RES"
#define PAIR_LABEL      "JANUS-PAIR"
#define PAIR_RES_LABEL  "JANUS-PAIR-RES"
#define UNKNOWN_CMD     0x7F
#define T_LEN           (2 * PROTO_PK_LEN + 2 * PROTO_NONCE_LEN)    /* transkrypt parowania */
#define ARGS_MAX        (PROTO_PK_LEN + 2 + PROTO_NAME_MAX_LEN)     /* ADD_USER */
#define RESULT_MAX      (2 + PROTO_STATUS_LEN + PROTO_USERS_DATA_MAX_LEN + PROTO_SIG_MAX_LEN)

static TaskHandle_t s_caller;
static mbedtls_pk_context s_lock_pub;   /* pk_L z PAIR_RESP, do sprawdzania odpowiedzi */
static uint8_t s_lock_id[PROTO_LOCK_ID_LEN];
static uint8_t s_code[PROTO_CODE_LEN];
static uint8_t s_n_p[PROTO_NONCE_LEN];
static uint8_t s_n_l[PROTO_NONCE_LEN];
static uint8_t s_frame[2 + ARGS_MAX + PROTO_SIG_MAX_LEN];
static size_t s_frame_len;
static int s_errors;
static int s_signed_ok;

static void expect_true(const char *what, bool ok)
{
    if (ok) {
        ESP_LOGI(TAG, "OK    %s", what);
    } else {
        s_errors++;
        ESP_LOGE(TAG, "BŁĄD  %s", what);
    }
}

static void expect(const char *what, proto_result_t got, proto_result_t want)
{
    if (got == want) {
        ESP_LOGI(TAG, "OK    %s: 0x%02X", what, got);
    } else {
        s_errors++;
        ESP_LOGE(TAG, "BŁĄD  %s: 0x%02X, oczekiwano 0x%02X", what, got, want);
    }
}

/* Telefon zna lock_id i kod z naklejki; test bez aparatu czyta je z NVS. */
static void sticker_read(void)
{
    nvs_handle_t nvs;
    size_t len = sizeof(s_lock_id);
    ESP_ERROR_CHECK(nvs_open("janus", NVS_READONLY, &nvs));
    ESP_ERROR_CHECK(nvs_get_blob(nvs, "lock_id", s_lock_id, &len));
    len = sizeof(s_code);
    ESP_ERROR_CHECK(nvs_get_blob(nvs, "code", s_code, &len));
    nvs_close(nvs);
}

/* Klucz telefonu i jego SPKI DER przez mbedTLS, niezależnie od stałego
 * nagłówka w auth.c. mbedtls_pk_write_pubkey_der pisze od końca bufora. */
static psa_key_id_t phone_new(uint8_t pk[PROTO_PK_LEN])
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t key = PSA_KEY_ID_NULL;
    ESP_ERROR_CHECK(psa_generate_key(&attr, &key) == PSA_SUCCESS ? ESP_OK : ESP_FAIL);

    mbedtls_pk_context ctx;
    uint8_t der[128];
    mbedtls_pk_init(&ctx);
    ESP_ERROR_CHECK(mbedtls_pk_copy_public_from_psa(key, &ctx) == 0 ? ESP_OK : ESP_FAIL);
    const int n = mbedtls_pk_write_pubkey_der(&ctx, der, sizeof(der));
    mbedtls_pk_free(&ctx);
    ESP_ERROR_CHECK(n == PROTO_PK_LEN ? ESP_OK : ESP_ERR_INVALID_SIZE);
    memcpy(pk, der + sizeof(der) - n, PROTO_PK_LEN);
    return key;
}

/* Podpis telefonu. PSA daje surowe r ‖ s; w ramkach jest DER, jak z Androida. */
static size_t phone_sign(psa_key_id_t phone, const uint8_t *msg, size_t len, uint8_t *sig)
{
    uint8_t raw[64];
    size_t raw_len = 0, der_len = 0;
    ESP_ERROR_CHECK(psa_sign_message(phone, PSA_ALG_ECDSA(PSA_ALG_SHA_256), msg, len, raw,
                                     sizeof(raw), &raw_len) == PSA_SUCCESS ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(mbedtls_ecdsa_raw_to_der(256, raw, raw_len, sig, PROTO_SIG_MAX_LEN,
                                             &der_len) == 0 ? ESP_OK : ESP_FAIL);
    return der_len;
}

/* Telefon sprawdza podpis zamka kluczem pk_L z PAIR_RESP. */
static bool lock_sig_ok(const uint8_t *msg, size_t len, const uint8_t *sig, size_t sig_len)
{
    uint8_t hash[32];
    size_t hash_len = 0;
    return psa_hash_compute(PSA_ALG_SHA_256, msg, len, hash, sizeof(hash), &hash_len) ==
           PSA_SUCCESS &&
           mbedtls_pk_verify(&s_lock_pub, MBEDTLS_MD_SHA256, hash, hash_len, sig, sig_len) == 0;
}

/* HMAC-SHA256(code, label ‖ T) po stronie telefonu. */
static void phone_tag(const uint8_t code[PROTO_CODE_LEN], char label, const uint8_t t[T_LEN],
                      uint8_t tag[PROTO_TAG_LEN])
{
    uint8_t msg[1 + T_LEN];
    msg[0] = (uint8_t)label;
    memcpy(msg + 1, t, T_LEN);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_key_id_t key = PSA_KEY_ID_NULL;
    size_t tag_len = 0;
    ESP_ERROR_CHECK(psa_import_key(&attr, code, PROTO_CODE_LEN, &key) == PSA_SUCCESS ? ESP_OK
                                                                                     : ESP_FAIL);
    ESP_ERROR_CHECK(psa_mac_compute(key, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, sizeof(msg), tag,
                                    PROTO_TAG_LEN, &tag_len) == PSA_SUCCESS ? ESP_OK : ESP_FAIL);
    psa_destroy_key(key);
}

/* PAIR_REQ. Przy PAIR_RESP sprawdza tag_L, składa T i bierze pk_L. */
static proto_result_t pair_request(const uint8_t pk[PROTO_PK_LEN], bool window_open,
                                   uint8_t t[T_LEN])
{
    uint8_t req[PROTO_PK_LEN + PROTO_NONCE_LEN];
    uint8_t resp[PROTO_PK_LEN + PROTO_NONCE_LEN + PROTO_TAG_LEN];
    size_t len = 0;
    proto_result_t res = PROTO_RES_INTERNAL_ERROR;
    memcpy(req, pk, PROTO_PK_LEN);
    esp_fill_random(req + PROTO_PK_LEN, PROTO_NONCE_LEN);
    ESP_ERROR_CHECK(auth_pair_begin(req, sizeof(req), window_open, resp, sizeof(resp), &len, &res));
    if (res != PROTO_RES_OK) {
        expect_true("PAIRING_CLOSED: 2 B bez podpisu",
                    len == 2 && resp[0] == PROTO_RES_PAIRING_CLOSED && resp[1] == 0);
        return res;
    }
    memcpy(t, req, sizeof(req));                                /* pk_P ‖ n_P */
    memcpy(t + sizeof(req), resp, PROTO_PK_LEN + PROTO_NONCE_LEN);  /* pk_L ‖ n_L */
    uint8_t tag[PROTO_TAG_LEN];
    phone_tag(s_code, 'L', t, tag);
    expect_true("tag_L w PAIR_RESP",
                len == sizeof(resp) && memcmp(tag, resp + PROTO_PK_LEN + PROTO_NONCE_LEN,
                                              PROTO_TAG_LEN) == 0);
    mbedtls_pk_free(&s_lock_pub);
    mbedtls_pk_init(&s_lock_pub);
    ESP_ERROR_CHECK(mbedtls_pk_parse_public_key(&s_lock_pub, resp, PROTO_PK_LEN) == 0 ? ESP_OK
                                                                                      : ESP_FAIL);
    return res;
}

/* PAIR_CONFIRM. code i signer pozwalają podrobić tag_P albo sig_P. */
static proto_result_t pair_confirm(const uint8_t t[T_LEN], const uint8_t code[PROTO_CODE_LEN],
                                   psa_key_id_t signer, uint8_t *user_id)
{
    uint8_t confirm[PROTO_TAG_LEN + PROTO_SIG_MAX_LEN];
    uint8_t msg[sizeof(PAIR_RES_LABEL) - 1 + T_LEN + 2];
    phone_tag(code, 'P', t, confirm);
    memcpy(msg, PAIR_LABEL, sizeof(PAIR_LABEL) - 1);
    memcpy(msg + sizeof(PAIR_LABEL) - 1, t, T_LEN);
    const size_t sig_len = phone_sign(signer, msg, sizeof(PAIR_LABEL) - 1 + T_LEN,
                                      confirm + PROTO_TAG_LEN);

    uint8_t resp[2 + PROTO_SIG_MAX_LEN];
    size_t len = 0;
    proto_result_t res = PROTO_RES_INTERNAL_ERROR;
    ESP_ERROR_CHECK(auth_pair_finish(confirm, PROTO_TAG_LEN + sig_len, resp, sizeof(resp), &len,
                                     &res));
    /* sig_L = Sign(sk_L, "JANUS-PAIR-RES" ‖ T ‖ status ‖ user_id) */
    memcpy(msg, PAIR_RES_LABEL, sizeof(PAIR_RES_LABEL) - 1);
    memcpy(msg + sizeof(PAIR_RES_LABEL) - 1, t, T_LEN);
    memcpy(msg + sizeof(PAIR_RES_LABEL) - 1 + T_LEN, resp, 2);
    const bool ok = lock_sig_ok(msg, sizeof(msg), resp + 2, len - 2) && resp[0] == res &&
                    (res == PROTO_RES_OK || resp[1] == 0);
    s_signed_ok += ok;
    expect_true("PAIR_RESULT podpisany przez zamek", ok);
    *user_id = resp[1];
    return res;
}

static void hello(uint8_t user_id)
{
    uint8_t req[1 + PROTO_NONCE_LEN] = { user_id };
    esp_fill_random(s_n_p, sizeof(s_n_p));
    memcpy(req + 1, s_n_p, sizeof(s_n_p));
    size_t len = 0;
    ESP_ERROR_CHECK(auth_hello(req, sizeof(req), s_n_l, sizeof(s_n_l), &len));
}

/* COMMAND podpisany kluczem phone. corrupt = podpis innej treści niż wysłana. */
static void build_command(psa_key_id_t phone, uint8_t cmd, const uint8_t *args,
                          uint8_t args_len, bool corrupt)
{
    uint8_t msg[sizeof(CMD_LABEL) - 1 + PROTO_LOCK_ID_LEN + 2 * PROTO_NONCE_LEN + 2 + ARGS_MAX];
    size_t n = 0;
    memcpy(msg + n, CMD_LABEL, sizeof(CMD_LABEL) - 1);
    n += sizeof(CMD_LABEL) - 1;
    memcpy(msg + n, s_lock_id, PROTO_LOCK_ID_LEN);
    n += PROTO_LOCK_ID_LEN;
    memcpy(msg + n, s_n_p, PROTO_NONCE_LEN);
    n += PROTO_NONCE_LEN;
    memcpy(msg + n, s_n_l, PROTO_NONCE_LEN);
    n += PROTO_NONCE_LEN;
    msg[n++] = corrupt ? (cmd ^ 0x01) : cmd;
    msg[n++] = args_len;
    if (args_len > 0) {
        memcpy(msg + n, args, args_len);
        n += args_len;
    }
    s_frame[0] = cmd;
    s_frame[1] = args_len;
    if (args_len > 0) {
        memcpy(s_frame + 2, args, args_len);
    }
    s_frame_len = 2 + args_len + phone_sign(phone, msg, n, s_frame + 2 + args_len);
}

/* RESULT od zamka, sprawdzony jak w telefonie: podpis kluczem pk_L, zera
 * w status bez poprawnego podpisu komendy, data tylko przy OK. */
static void result_check(proto_result_t res, const uint8_t *data, uint8_t data_len)
{
    static const uint8_t status[PROTO_STATUS_LEN] = { 1, 0, 77, 0 };
    static const uint8_t zeros[PROTO_STATUS_LEN] = { 0 };
    uint8_t resp[RESULT_MAX];
    size_t len = 0;
    ESP_ERROR_CHECK(auth_result_build(res, status, data, data_len, resp, sizeof(resp), &len));

    const size_t head_len = 2 + PROTO_STATUS_LEN + resp[1 + PROTO_STATUS_LEN];
    uint8_t msg[sizeof(RES_LABEL) - 1 + 2 * PROTO_NONCE_LEN + 1 + RESULT_MAX];
    size_t n = 0;
    memcpy(msg + n, RES_LABEL, sizeof(RES_LABEL) - 1);
    n += sizeof(RES_LABEL) - 1;
    memcpy(msg + n, s_n_p, PROTO_NONCE_LEN);
    n += PROTO_NONCE_LEN;
    memcpy(msg + n, s_n_l, PROTO_NONCE_LEN);
    n += PROTO_NONCE_LEN;
    msg[n++] = s_frame[0];                  /* cmd */
    memcpy(msg + n, resp, head_len);
    n += head_len;

    const bool verified = res != PROTO_RES_AUTH_FAILED && res != PROTO_RES_EXPIRED &&
                          res != PROTO_RES_LOCKED_OUT;
    const bool ok = lock_sig_ok(msg, n, resp + head_len, len - head_len) && resp[0] == res &&
                    memcmp(resp + 1, verified ? status : zeros, PROTO_STATUS_LEN) == 0 &&
                    resp[1 + PROTO_STATUS_LEN] == (res == PROTO_RES_OK ? data_len : 0);
    if (ok) {
        s_signed_ok++;
    } else {
        s_errors++;
        ESP_LOGE(TAG, "BŁĄD  RESULT na wynik 0x%02X", res);
    }
}

/* Jak przyszły core: sprawdzenie, wykonanie komend listy (status i ruch to
 * sprawa core), RESULT. Zwraca kod, który trafił do RESULT. */
static proto_result_t exchange(int64_t *duration_us, uint8_t *data, uint8_t *data_len)
{
    auth_cmd_t cmd;
    proto_result_t res = PROTO_RES_INTERNAL_ERROR;
    const int64_t t0 = esp_timer_get_time();
    ESP_ERROR_CHECK(auth_command_check(s_frame, s_frame_len, &cmd, &res));
    if (duration_us != NULL) {
        *duration_us = esp_timer_get_time() - t0;
    }

    uint8_t out[PROTO_USERS_DATA_MAX_LEN];
    uint8_t out_len = 0;
    if (res == PROTO_RES_OK && cmd.cmd == PROTO_CMD_ADD_USER) {
        res = auth_user_add(&cmd.add_user, &out[0]);
        out_len = res == PROTO_RES_OK ? 1 : 0;
    } else if (res == PROTO_RES_OK && cmd.cmd == PROTO_CMD_REMOVE_USER) {
        res = auth_user_remove(cmd.remove_user_id);
    } else if (res == PROTO_RES_OK && cmd.cmd == PROTO_CMD_LIST_USERS) {
        auth_user_list(out, &out_len);
    }
    result_check(res, out, out_len);
    if (data != NULL) {
        memcpy(data, out, out_len);
        *data_len = out_len;
    }
    return res;
}

static proto_result_t command(psa_key_id_t phone, uint8_t user_id, uint8_t cmd,
                              const uint8_t *args, uint8_t args_len)
{
    hello(user_id);
    build_command(phone, cmd, args, args_len, false);
    return exchange(NULL, NULL, NULL);
}

static uint8_t add_args(uint8_t args[ARGS_MAX], const uint8_t pk[PROTO_PK_LEN], uint8_t role,
                        const char *name)
{
    const uint8_t name_len = (uint8_t)strlen(name);
    memcpy(args, pk, PROTO_PK_LEN);
    args[PROTO_PK_LEN] = role;
    args[PROTO_PK_LEN + 1] = name_len;
    memcpy(args + PROTO_PK_LEN + 2, name, name_len);
    return PROTO_PK_LEN + 2 + name_len;
}

/* Parowanie (kawałek 4). Na końcu owner jest OWNER-em z numerem 1. */
static void test_pairing(psa_key_id_t owner, const uint8_t owner_pk[PROTO_PK_LEN])
{
    uint8_t pk_other[PROTO_PK_LEN], t[T_LEN], bad_code[PROTO_CODE_LEN];
    const psa_key_id_t other = phone_new(pk_other);
    memcpy(bad_code, s_code, sizeof(bad_code));
    bad_code[0] ^= 0x01;
    uint8_t id = 0;

    expect("PAIR_REQ przy zamkniętym oknie", pair_request(owner_pk, false, t),
           PROTO_RES_PAIRING_CLOSED);
    expect("PAIR_REQ w oknie", pair_request(owner_pk, true, t), PROTO_RES_OK);
    expect("PAIR_CONFIRM z innym kodem", pair_confirm(t, bad_code, owner, &id),
           PROTO_RES_AUTH_FAILED);
    uint8_t dummy[PROTO_TAG_LEN + 8] = { 0 }, resp[2 + PROTO_SIG_MAX_LEN];
    size_t len = 0;
    proto_result_t res;
    expect_true("drugi PAIR_CONFIRM: zerwanie",
                auth_pair_finish(dummy, sizeof(dummy), resp, sizeof(resp), &len, &res) ==
                ESP_ERR_INVALID_STATE);
    expect("PAIR_REQ w oknie", pair_request(owner_pk, true, t), PROTO_RES_OK);
    expect("PAIR_CONFIRM podpisany innym kluczem", pair_confirm(t, s_code, other, &id),
           PROTO_RES_AUTH_FAILED);
    expect("PAIR_REQ w oknie", pair_request(owner_pk, true, t), PROTO_RES_OK);
    expect("PAIR_CONFIRM poprawny", pair_confirm(t, s_code, owner, &id), PROTO_RES_OK);
    expect_true("OWNER ma numer 1", id == 1);
    expect("PAIR_REQ przy niepustej liście", pair_request(pk_other, true, t),
           PROTO_RES_PAIRING_CLOSED);
    psa_destroy_key(other);
}

/* Role i lista (kawałek 3). Zostawia na liście tylko OWNER-a (numer 1). */
static void test_users(psa_key_id_t owner)
{
    uint8_t pk_admin[PROTO_PK_LEN], pk_user[PROTO_PK_LEN], args[ARGS_MAX];
    const psa_key_id_t admin = phone_new(pk_admin);
    const psa_key_id_t user = phone_new(pk_user);
    const uint8_t id1 = 1, id2 = 2, id3 = 3, id7 = 7;
    uint8_t n;

    n = add_args(args, pk_admin, PROTO_ROLE_ADMIN, "admin");
    expect("OWNER dodaje ADMIN", command(owner, 1, PROTO_CMD_ADD_USER, args, n), PROTO_RES_OK);
    n = add_args(args, pk_user, PROTO_ROLE_ADMIN, "u");
    expect("ADMIN dodaje ADMIN", command(admin, 2, PROTO_CMD_ADD_USER, args, n),
           PROTO_RES_FORBIDDEN);
    n = add_args(args, pk_user, PROTO_ROLE_USER, "user");
    expect("ADMIN dodaje USER", command(admin, 2, PROTO_CMD_ADD_USER, args, n), PROTO_RES_OK);
    expect("ten sam klucz drugi raz", command(admin, 2, PROTO_CMD_ADD_USER, args, n),
           PROTO_RES_USER_EXISTS);
    n = add_args(args, pk_user, PROTO_ROLE_OWNER, "x");
    expect("ADD_USER z rolą OWNER", command(owner, 1, PROTO_CMD_ADD_USER, args, n),
           PROTO_RES_BAD_REQUEST);
    n = add_args(args, pk_user, PROTO_ROLE_USER, "x");
    args[PROTO_PK_LEN - 1] ^= 0x01;         /* ostatni bajt Y: punkt poza krzywą */
    expect("klucz spoza krzywej", command(owner, 1, PROTO_CMD_ADD_USER, args, n),
           PROTO_RES_BAD_REQUEST);

    expect("USER: LIST_USERS", command(user, 3, PROTO_CMD_LIST_USERS, NULL, 0),
           PROTO_RES_FORBIDDEN);
    expect("ADMIN usuwa OWNER", command(admin, 2, PROTO_CMD_REMOVE_USER, &id1, 1),
           PROTO_RES_FORBIDDEN);
    expect("OWNER usuwa siebie", command(owner, 1, PROTO_CMD_REMOVE_USER, &id1, 1),
           PROTO_RES_FORBIDDEN);
    expect("usunięcie pustego miejsca", command(admin, 2, PROTO_CMD_REMOVE_USER, &id7, 1),
           PROTO_RES_NO_SUCH_USER);

    static const uint8_t list[] = {
        1, PROTO_ROLE_OWNER, 0,
        2, PROTO_ROLE_ADMIN, 5, 'a', 'd', 'm', 'i', 'n',
        3, PROTO_ROLE_USER, 4, 'u', 's', 'e', 'r',
    };
    uint8_t data[PROTO_USERS_DATA_MAX_LEN], data_len = 0;
    hello(1);
    build_command(owner, PROTO_CMD_LIST_USERS, NULL, 0, false);
    expect("LIST_USERS", exchange(NULL, data, &data_len), PROTO_RES_OK);
    expect_true("LIST_USERS: treść", data_len == sizeof(list) && memcmp(data, list, sizeof(list)) == 0);

    expect("ADMIN usuwa USER", command(admin, 2, PROTO_CMD_REMOVE_USER, &id3, 1), PROTO_RES_OK);
    expect("OWNER usuwa ADMIN", command(owner, 1, PROTO_CMD_REMOVE_USER, &id2, 1), PROTO_RES_OK);
    expect("usunięty ADMIN wysyła komendę", command(admin, 2, PROTO_CMD_GET_STATUS, NULL, 0),
           PROTO_RES_AUTH_FAILED);

    /* Podpis deterministyczny: ta sama treść daje ten sam podpis. */
    static const uint8_t status[PROTO_STATUS_LEN] = { 0 };
    uint8_t r1[RESULT_MAX], r2[RESULT_MAX];
    size_t l1 = 0, l2 = 0;
    ESP_ERROR_CHECK(auth_result_build(PROTO_RES_OK, status, NULL, 0, r1, sizeof(r1), &l1));
    ESP_ERROR_CHECK(auth_result_build(PROTO_RES_OK, status, NULL, 0, r2, sizeof(r2), &l2));
    expect_true("ta sama treść, ten sam podpis", l1 == l2 && memcmp(r1, r2, l1) == 0);

    psa_destroy_key(admin);
    psa_destroy_key(user);
}

/* Nonce, podpis i blokada (kawałek 2). phone to OWNER z numerem 1. */
static void test_session(psa_key_id_t phone)
{
    int64_t t_known = 0, t_unknown = 0;
    hello(1);
    build_command(phone, PROTO_CMD_GET_STATUS, NULL, 0, false);
    expect("poprawny podpis", exchange(&t_known, NULL, NULL), PROTO_RES_OK);
    expect("powtórka tej samej ramki", exchange(NULL, NULL, NULL), PROTO_RES_EXPIRED);
    expect("nieznana komenda, poprawny podpis", command(phone, 1, UNKNOWN_CMD, NULL, 0),
           PROTO_RES_BAD_REQUEST);

    hello(1);                               /* błędy 1 i 2 */
    build_command(phone, PROTO_CMD_GET_STATUS, NULL, 0, true);
    expect("zły podpis", exchange(NULL, NULL, NULL), PROTO_RES_AUTH_FAILED);
    hello(PROTO_MAX_USERS);                 /* lista ma tylko numer 1 */
    build_command(phone, PROTO_CMD_GET_STATUS, NULL, 0, false);
    expect("nieznany user_id", exchange(&t_unknown, NULL, NULL), PROTO_RES_AUTH_FAILED);
    ESP_LOGI(TAG, "czas auth_command_check: znany %lld us, nieznany %lld us", t_known, t_unknown);

    hello(1);
    vTaskDelay(pdMS_TO_TICKS(5100));
    build_command(phone, PROTO_CMD_GET_STATUS, NULL, 0, false);
    expect("komenda po 5,1 s", exchange(NULL, NULL, NULL), PROTO_RES_EXPIRED);

    for (int i = 0; i < 3; i++) {           /* błędy 3, 4 i 5 włączają blokadę 2 s */
        hello(1);
        build_command(phone, PROTO_CMD_GET_STATUS, NULL, 0, true);
        expect("zły podpis", exchange(NULL, NULL, NULL), PROTO_RES_AUTH_FAILED);
    }
    expect("poprawny podpis w trakcie blokady", command(phone, 1, PROTO_CMD_GET_STATUS, NULL, 0),
           PROTO_RES_LOCKED_OUT);
    vTaskDelay(pdMS_TO_TICKS(2100));
    expect("poprawny podpis po blokadzie", command(phone, 1, PROTO_CMD_GET_STATUS, NULL, 0),
           PROTO_RES_OK);

    auth_session_reset();
    auth_cmd_t cmd;
    proto_result_t res;
    expect_true("COMMAND bez HELLO: zerwanie",
                auth_command_check(s_frame, s_frame_len, &cmd, &res) == ESP_ERR_INVALID_STATE);
}

static void selftest_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "start (TYMCZASOWY test auth, ok. 10 s)");
    sticker_read();
    mbedtls_pk_init(&s_lock_pub);
    uint8_t owner_pk[PROTO_PK_LEN];
    const psa_key_id_t owner = phone_new(owner_pk);
    ESP_ERROR_CHECK(auth_users_clear());

    test_pairing(owner, owner_pk);
    test_users(owner);
    test_session(owner);

    psa_destroy_key(owner);
    mbedtls_pk_free(&s_lock_pub);
    ESP_LOGI(TAG, "koniec: %d błędów, %d odpowiedzi z poprawnym podpisem zamka; "
                  "stos: najmniej wolnego %u B z %d B",
             s_errors, s_signed_ok, (unsigned)uxTaskGetStackHighWaterMark(NULL), TEST_STACK);
    xTaskNotifyGive(s_caller);
    vTaskDelete(NULL);
}

void auth_selftest_run(void)
{
    /* Osobne zadanie, bo zadanie główne ma tylko 3584 B stosu. Czekamy na
     * koniec testu, żeby auth miał jednego wołającego naraz, jak w auth.h. */
    s_caller = xTaskGetCurrentTaskHandle();
    xTaskCreate(selftest_task, "auth_test", TEST_STACK, NULL, 5, NULL);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}
