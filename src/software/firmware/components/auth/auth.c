/*
 * auth.c – bezpieczeństwo zamka (opis modułu w auth.h).
 *
 * Kawałek 1: tożsamość zamka (klucz P-256, lock_id, kod) i lista użytkowników
 *            w NVS, treść QR w logu, reset listy.
 * Kawałek 2: dodanie użytkownika, HELLO, COMMAND (nonce, podpis, klucz
 *            zastępczy, blokada po błędach).
 * Kawałek 3: RESULT (podpis zamka), role i argumenty, REMOVE_USER, LIST_USERS.
 * Kawałek 4: parowanie.
 */
#include "auth.h"

#include <stdio.h>
#include <string.h>
#include "bootloader_random.h"      /* entropia bez radia, na czas generowania tożsamości */
#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/constant_time.h"  /* mbedtls_ct_memcmp */
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"  /* mbedtls_platform_zeroize: tego zerowania kompilator nie usunie */
#include "mbedtls/psa_util.h"       /* mbedtls_ecdsa_raw_to_der */
#include "nvs.h"
#include "psa/crypto.h"

static const char *TAG = "auth";

#define NVS_NAMESPACE   "janus"
#define KEY_SK          "sk"
#define KEY_LOCK_ID     "lock_id"
#define KEY_CODE        "code"
#define SK_LEN          32          /* prywatny klucz P-256 to jedna liczba 256-bitowa */
#define P256_POINT_LEN  65          /* 0x04 ‖ X ‖ Y, tak eksportuje go PSA */
#define P256_RAW_SIG_LEN 64         /* r ‖ s, tak podpisuje PSA */
#define QR_PREFIX       "JANUS1"    /* wersja formatu QR z protocol.md */
#define USER_KEY_LEN    8           /* "user1"…"user8" z zerem na końcu, z zapasem */
#define NONCE_TTL_MS    5000        /* protocol.md: n_L wygasa po 5 s */
#define SIG_MIN_LEN     8           /* najkrótszy podpis DER: 30 06 02 01 r 02 01 s */
#define LOCKOUT_AFTER   5           /* tyle błędnych podpisów z rzędu włącza blokadę */
#define LOCKOUT_K_MAX   8           /* najdłuższa blokada: 2^8 s = 256 s */
#define CMD_LABEL       "JANUS-CMD"
#define RES_LABEL       "JANUS-RES"
/* Podpisy zamka deterministyczne (RFC 6979): liczba losowa podpisu wynika
 * z klucza i treści, a nie z RNG. Przy ECDSA z RNG słaba albo powtórzona
 * liczba losowa zdradza klucz prywatny. Telefon weryfikuje oba warianty
 * tak samo, więc protokół się nie zmienia. */
#define LOCK_SIG_ALG    PSA_ALG_DETERMINISTIC_ECDSA(PSA_ALG_SHA_256)
/* Etykiety z protocol.md, sekcja Parowanie. Różne etykiety sprawiają, że
 * podpisu albo tagu z jednego kroku nie da się użyć w innym. */
#define TAG_L_LABEL     "L"
#define TAG_P_LABEL     "P"
#define PAIR_LABEL      "JANUS-PAIR"
#define PAIR_RES_LABEL  "JANUS-PAIR-RES"
#define PAIR_RESP_LEN   (PROTO_PK_LEN + PROTO_NONCE_LEN + PROTO_TAG_LEN)

/* Nagłówek SubjectPublicKeyInfo dla P-256 z punktem nieskompresowanym: zawsze
 * te same 26 B (id-ecPublicKey, krzywa prime256v1, BIT STRING na 65 B punktu). */
static const uint8_t P256_SPKI_PREFIX[] = {
    0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01,
    0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00,
};
_Static_assert(sizeof(P256_SPKI_PREFIX) + P256_POINT_LEN == PROTO_PK_LEN,
               "klucz w protocol.md ma 91 B");

/* Jedno miejsce na liście, w RAM i w NVS w tym samym układzie. Same pola
 * uint8_t, więc kompilator nie wstawi wypełnienia i blob ma zawsze 109 B. */
typedef struct {
    uint8_t role;                   /* proto_role_t; PROTO_ROLE_NONE = puste miejsce */
    uint8_t name_len;
    uint8_t name[PROTO_NAME_MAX_LEN];
    uint8_t pk[PROTO_PK_LEN];
} user_slot_t;

/* Dane jednego połączenia (protocol.md, sekcja Sesja). */
typedef struct {
    bool active;                    /* w tym połączeniu był już HELLO */
    bool nonce_used;                /* n_L obsłużył już jedną komendę */
    int64_t nonce_deadline_ms;
    uint8_t user_id;                /* z HELLO, jeszcze niesprawdzony */
    uint8_t cmd;                    /* z ostatniego COMMAND, do podpisu RESULT */
    uint8_t n_p[PROTO_NONCE_LEN];
    uint8_t n_l[PROTO_NONCE_LEN];
} session_t;

/* Rozpoczęte parowanie: od PAIR_REQ w oknie do PAIR_CONFIRM. Z pk_L
 * tworzy transkrypt T z protocol.md. */
typedef struct {
    bool active;
    uint8_t pk_p[PROTO_PK_LEN];
    uint8_t n_p[PROTO_NONCE_LEN];
    uint8_t n_l[PROTO_NONCE_LEN];
} pairing_t;

/* Kawałek treści do skrótu SHA-256. Skrót liczymy po kawałku, żeby nie
 * składać podpisywanej wiadomości w buforze na stosie. */
typedef struct {
    const void *data;
    size_t len;
} part_t;

static nvs_handle_t s_nvs;
static psa_key_id_t s_lock_key = PSA_KEY_ID_NULL;   /* sk_L w PSA */
static psa_key_id_t s_code_key = PSA_KEY_ID_NULL;   /* kod jako klucz HMAC */
static uint8_t s_lock_pk[PROTO_PK_LEN];             /* pk_L w formacie z protocol.md */
static uint8_t s_lock_id[PROTO_LOCK_ID_LEN];
static uint8_t s_code[PROTO_CODE_LEN];
/* Indeks = user_id - 1, bo user_id 0 znaczy „brak użytkownika”. */
static user_slot_t s_users[PROTO_MAX_USERS];
static session_t s_session;
static pairing_t s_pairing;
/* Blokada tylko w RAM: restart wymaga dostępu do zamka od środka (protocol.md). */
static uint8_t s_fail_count;
static uint8_t s_lockout_k;
static int64_t s_lockout_until_ms;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Klucz NVS miejsca nazwany jak user_id, żeby w narzędziach NVS było widać numer. */
static void user_key(uint8_t user_id, char key[USER_KEY_LEN])
{
    snprintf(key, USER_KEY_LEN, "user%u", (unsigned)user_id);
}

/* Wielkie litery: treść QR mieści się wtedy w trybie alfanumerycznym. */
static void to_hex(const uint8_t *in, size_t len, char *out)
{
    static const char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0x0F];
    }
    out[2 * len] = '\0';
}

/* Blob o znanej długości. Inna długość to inny format niż w tym firmware,
 * a nie brak wpisu, więc zwracamy błąd zamiast udawać puste miejsce. */
static esp_err_t blob_read(const char *key, void *out, size_t len)
{
    size_t got = len;
    esp_err_t err = nvs_get_blob(s_nvs, key, out, &got);
    if (err == ESP_OK && got != len) {
        err = ESP_ERR_INVALID_SIZE;
    }
    return err;
}

static bool sha256_parts(const part_t *parts, size_t n, uint8_t hash[32])
{
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    psa_status_t st = psa_hash_setup(&op, PSA_ALG_SHA_256);
    for (size_t i = 0; i < n && st == PSA_SUCCESS; i++) {
        st = psa_hash_update(&op, parts[i].data, parts[i].len);
    }
    size_t hash_len = 0;
    if (st == PSA_SUCCESS) {
        st = psa_hash_finish(&op, hash, 32, &hash_len);
    }
    psa_hash_abort(&op);            /* po finish nic nie robi, po błędzie zwalnia operację */
    return st == PSA_SUCCESS;
}

/* Podpis zamka w formacie z protocol.md (DER). PSA daje surowe r ‖ s,
 * więc zamieniamy je na DER, tak jak robi to warstwa PK. */
static bool lock_sign(const part_t *parts, size_t n, uint8_t *sig, size_t sig_size,
                      size_t *sig_len)
{
    uint8_t hash[32];
    uint8_t raw[P256_RAW_SIG_LEN];
    size_t raw_len = 0;
    if (!sha256_parts(parts, n, hash)) {
        return false;
    }
    if (psa_sign_hash(s_lock_key, LOCK_SIG_ALG, hash, sizeof(hash), raw, sizeof(raw),
                      &raw_len) != PSA_SUCCESS) {
        return false;
    }
    return mbedtls_ecdsa_raw_to_der(256, raw, raw_len, sig, sig_size, sig_len) == 0;
}

/* Pierwszy start. Radio jest jeszcze wyłączone, więc bez bootloader_random_enable
 * RNG dawałby tylko liczby pseudolosowe, a z nich dałoby się odtworzyć klucz
 * zamka i kod. PSA w ESP-IDF bierze losowość wprost z esp_fill_random przy
 * każdym wywołaniu, więc wystarczy otoczyć tym samo generowanie. */
static esp_err_t identity_generate(void)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    /* Prawo eksportu tylko tutaj: klucz musi raz trafić do NVS. */
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT);

    psa_key_id_t key = PSA_KEY_ID_NULL;
    bootloader_random_enable();
    psa_status_t st = psa_generate_key(&attr, &key);
    esp_fill_random(s_lock_id, sizeof(s_lock_id));
    esp_fill_random(s_code, sizeof(s_code));
    bootloader_random_disable();

    uint8_t sk[SK_LEN];
    size_t sk_len = 0;
    if (st == PSA_SUCCESS) {
        st = psa_export_key(key, sk, sizeof(sk), &sk_len);
    }
    psa_destroy_key(key);           /* dla PSA_KEY_ID_NULL nic nie robi */
    psa_reset_key_attributes(&attr);

    esp_err_t err = (st == PSA_SUCCESS && sk_len == SK_LEN) ? ESP_OK : ESP_FAIL;
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, KEY_SK, sk, SK_LEN);
    }
    mbedtls_platform_zeroize(sk, sizeof(sk));
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, KEY_LOCK_ID, s_lock_id, sizeof(s_lock_id));
    }
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, KEY_CODE, s_code, sizeof(s_code));
    }
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    ESP_RETURN_ON_ERROR(err, TAG, "nowa tożsamość (PSA %d)", (int)st);
    ESP_LOGW(TAG, "nowa tożsamość zamka: wydrukuj nową naklejkę z kodem QR");
    return ESP_OK;
}

static esp_err_t identity_load(void)
{
    uint8_t sk[SK_LEN];
    esp_err_t err = blob_read(KEY_SK, sk, SK_LEN);
    if (err == ESP_OK) {
        err = blob_read(KEY_LOCK_ID, s_lock_id, sizeof(s_lock_id));
    }
    if (err == ESP_OK) {
        err = blob_read(KEY_CODE, s_code, sizeof(s_code));
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        /* Brak któregoś wpisu: pierwszy start albo zapis przerwany zanikiem
         * zasilania. QR wypisujemy dopiero po pełnym zapisie, więc naklejki
         * jeszcze nie ma i całość można wygenerować od nowa. Potem czytamy
         * klucz z NVS jak przy każdym starcie: ta sama ścieżka jest od razu
         * sprawdzona. */
        ESP_RETURN_ON_ERROR(identity_generate(), TAG, "generowanie");
        err = blob_read(KEY_SK, sk, SK_LEN);
    }
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(sk, sizeof(sk));
        ESP_LOGE(TAG, "odczyt tożsamości: %s", esp_err_to_name(err));
        return err;
    }

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    /* Tylko podpis, bez eksportu: po starcie prywatny klucz nie opuszcza PSA.
     * Polityka wskazuje dokładnie algorytm, którym podpisujemy. */
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&attr, LOCK_SIG_ALG);
    psa_status_t st = psa_import_key(&attr, sk, SK_LEN, &s_lock_key);
    psa_reset_key_attributes(&attr);
    mbedtls_platform_zeroize(sk, sizeof(sk));
    ESP_RETURN_ON_FALSE(st == PSA_SUCCESS, ESP_FAIL, TAG, "import klucza zamka: %d", (int)st);

    /* pk_L raz na starcie: służy za klucz zastępczy przy nieznanym user_id,
     * a w kawałku 4 trafi do PAIR_RESP. */
    size_t point_len = 0;
    memcpy(s_lock_pk, P256_SPKI_PREFIX, sizeof(P256_SPKI_PREFIX));
    st = psa_export_public_key(s_lock_key, s_lock_pk + sizeof(P256_SPKI_PREFIX),
                               P256_POINT_LEN, &point_len);
    ESP_RETURN_ON_FALSE(st == PSA_SUCCESS && point_len == P256_POINT_LEN, ESP_FAIL, TAG,
                        "klucz publiczny zamka: %d", (int)st);

    /* Kod jako klucz HMAC w PSA: tagi parowania liczy PSA, a kopia kodu
     * w RAM służy już tylko do wypisania QR. */
    psa_key_attributes_t code_attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&code_attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&code_attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&code_attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    st = psa_import_key(&code_attr, s_code, sizeof(s_code), &s_code_key);
    psa_reset_key_attributes(&code_attr);
    ESP_RETURN_ON_FALSE(st == PSA_SUCCESS, ESP_FAIL, TAG, "import kodu: %d", (int)st);
    return ESP_OK;
}

static esp_err_t users_load(void)
{
    for (uint8_t id = 1; id <= PROTO_MAX_USERS; id++) {
        user_slot_t *slot = &s_users[id - 1];
        char key[USER_KEY_LEN];
        user_key(id, key);
        const esp_err_t err = blob_read(key, slot, sizeof(*slot));
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            memset(slot, 0, sizeof(*slot));     /* puste miejsce nie ma wpisu */
            continue;
        }
        ESP_RETURN_ON_ERROR(err, TAG, "odczyt %s", key);
        /* Uszkodzonego wpisu nie traktujemy jak pustego miejsca: gdyby to był
         * OWNER, pusta lista otworzyłaby parowanie. */
        ESP_RETURN_ON_FALSE(slot->role >= PROTO_ROLE_OWNER && slot->role <= PROTO_ROLE_USER &&
                            slot->name_len <= PROTO_NAME_MAX_LEN,
                            ESP_ERR_INVALID_STATE, TAG, "%s: uszkodzony wpis", key);
    }
    return ESP_OK;
}

static unsigned users_count(void)
{
    unsigned n = 0;
    for (size_t i = 0; i < PROTO_MAX_USERS; i++) {
        n += s_users[i].role != PROTO_ROLE_NONE;
    }
    return n;
}

void auth_identity_log(void)
{
    char lock_id_hex[2 * PROTO_LOCK_ID_LEN + 1];
    char code_hex[2 * PROTO_CODE_LEN + 1];
    to_hex(s_lock_id, sizeof(s_lock_id), lock_id_hex);
    to_hex(s_code, sizeof(s_code), code_hex);
    ESP_LOGI(TAG, "QR: " QR_PREFIX ":%s:%s", lock_id_hex, code_hex);

    /* Początek klucza publicznego: po restarcie ma być ten sam, inaczej
     * telefony przestaną ufać odpowiedziom zamka. Pomijamy nagłówek SPKI
     * i bajt 0x04, bo są takie same w każdym kluczu. */
    char pk_hex[2 * 8 + 1];
    to_hex(s_lock_pk + sizeof(P256_SPKI_PREFIX) + 1, 8, pk_hex);
    ESP_LOGI(TAG, "klucz zamka: %s...", pk_hex);
}

esp_err_t auth_init(void)
{
    ESP_RETURN_ON_FALSE(s_lock_key == PSA_KEY_ID_NULL, ESP_ERR_INVALID_STATE, TAG,
                        "już zainicjalizowany");
    /* ESP-IDF inicjalizuje PSA przy starcie systemu, ale to jego wewnętrzna
     * kolejność. Kolejne wywołanie po udanym nic nie robi. */
    ESP_RETURN_ON_FALSE(psa_crypto_init() == PSA_SUCCESS, ESP_FAIL, TAG, "psa_crypto_init");
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &s_nvs), TAG, "nvs_open");
    ESP_RETURN_ON_ERROR(identity_load(), TAG, "tożsamość");
    ESP_RETURN_ON_ERROR(users_load(), TAG, "lista użytkowników");
    auth_identity_log();
    ESP_LOGI(TAG, "użytkownicy: %u z %d", users_count(), PROTO_MAX_USERS);
    return ESP_OK;
}

void auth_lock_id(uint8_t lock_id[PROTO_LOCK_ID_LEN])
{
    memcpy(lock_id, s_lock_id, PROTO_LOCK_ID_LEN);
}

bool auth_users_empty(void)
{
    return users_count() == 0;
}

esp_err_t auth_users_clear(void)
{
    /* Od końca: OWNER (miejsce 1) znika ostatni. Gdy zapis przerwie się
     * w połowie, na liście zostaje właściciel, więc nadal „lista niepusta
     * ⇔ jest OWNER” i nikt obcy nie sparuje się z niedoczyszczoną listą. */
    for (uint8_t id = PROTO_MAX_USERS; id >= 1; id--) {
        char key[USER_KEY_LEN];
        user_key(id, key);
        const esp_err_t err = nvs_erase_key(s_nvs, key);
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {   /* puste miejsce nie ma wpisu */
            ESP_LOGE(TAG, "usuwanie %s: %s", key, esp_err_to_name(err));
            return err;
        }
        /* RAM po NVS: przy błędzie lista w RAM zgadza się z tym, co zamek
         * wczyta po restarcie. */
        memset(&s_users[id - 1], 0, sizeof(s_users[0]));
    }
    ESP_RETURN_ON_ERROR(nvs_commit(s_nvs), TAG, "nvs_commit");
    ESP_LOGI(TAG, "lista użytkowników wyczyszczona");
    return ESP_OK;
}

proto_result_t auth_user_add(const auth_new_user_t *user, uint8_t *user_id)
{
    /* Warunki z auth.h sprawdza wołający; tu tylko nie dopuszczamy wyjścia
     * poza bufor nazwy ani zapisu pustej roli. */
    if (user->name_len > PROTO_NAME_MAX_LEN || user->role == PROTO_ROLE_NONE) {
        return PROTO_RES_INTERNAL_ERROR;
    }
    /* Najpierw cała lista: klucz, który już jest, to USER_EXISTS także przy
     * pełnej liście, bo ta odpowiedź więcej mówi telefonowi. */
    int free_idx = -1;
    for (int i = 0; i < PROTO_MAX_USERS; i++) {
        if (s_users[i].role == PROTO_ROLE_NONE) {
            if (free_idx < 0) {
                free_idx = i;           /* najniższy wolny numer (protocol.md) */
            }
        } else if (memcmp(s_users[i].pk, user->pk, PROTO_PK_LEN) == 0) {
            return PROTO_RES_USER_EXISTS;
        }
    }
    if (free_idx < 0) {
        return PROTO_RES_USERS_FULL;
    }

    user_slot_t slot = { .role = (uint8_t)user->role, .name_len = user->name_len };
    memcpy(slot.name, user->name, user->name_len);
    memcpy(slot.pk, user->pk, PROTO_PK_LEN);
    const uint8_t id = (uint8_t)(free_idx + 1);
    char key[USER_KEY_LEN];
    user_key(id, key);
    esp_err_t err = nvs_set_blob(s_nvs, key, &slot, sizeof(slot));
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "zapis %s: %s", key, esp_err_to_name(err));
        return PROTO_RES_INTERNAL_ERROR;
    }
    /* RAM po NVS, jak przy czyszczeniu: lista w RAM = lista po restarcie. */
    s_users[free_idx] = slot;
    *user_id = id;
    ESP_LOGI(TAG, "dodany użytkownik %u, rola %u", id, slot.role);
    return PROTO_RES_OK;
}

void auth_session_reset(void)
{
    memset(&s_session, 0, sizeof(s_session));
    memset(&s_pairing, 0, sizeof(s_pairing));
}

esp_err_t auth_hello(const uint8_t *hello, size_t hello_len,
                     uint8_t *resp, size_t resp_size, size_t *resp_len)
{
    ESP_RETURN_ON_FALSE(hello_len == 1 + PROTO_NONCE_LEN, ESP_ERR_INVALID_SIZE, TAG,
                        "HELLO: zła długość");
    ESP_RETURN_ON_FALSE(resp_size >= PROTO_NONCE_LEN, ESP_ERR_INVALID_ARG, TAG, "bufor CHALLENGE");
    s_session.active = true;
    s_session.nonce_used = false;
    s_session.user_id = hello[0];
    memcpy(s_session.n_p, hello + 1, PROTO_NONCE_LEN);
    /* HELLO przychodzi przez BLE, więc radio działa i esp_fill_random daje
     * liczby prawdziwie losowe. Przewidywalny n_L pozwoliłby przygotować
     * podpisaną komendę zawczasu. */
    esp_fill_random(s_session.n_l, PROTO_NONCE_LEN);
    s_session.nonce_deadline_ms = now_ms() + NONCE_TTL_MS;
    memcpy(resp, s_session.n_l, PROTO_NONCE_LEN);
    *resp_len = PROTO_NONCE_LEN;
    return ESP_OK;
}

/* Podpis telefonu (DER) pod treścią złożoną z części. Klucz publiczny
 * parsujemy za każdym razem: to ułamek czasu weryfikacji, a lista trzyma
 * klucze w formacie z ramki. */
static bool signature_ok(const uint8_t pk[PROTO_PK_LEN], const part_t *parts, size_t n,
                         const uint8_t *sig, size_t sig_len)
{
    uint8_t hash[32];
    if (!sha256_parts(parts, n, hash)) {
        return false;
    }
    mbedtls_pk_context ctx;
    mbedtls_pk_init(&ctx);
    int ret = mbedtls_pk_parse_public_key(&ctx, pk, PROTO_PK_LEN);
    if (ret == 0) {
        ret = mbedtls_pk_verify(&ctx, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sig_len);
    }
    mbedtls_pk_free(&ctx);
    return ret == 0;
}

static void failure_register(int64_t now)
{
    if (++s_fail_count < LOCKOUT_AFTER) {
        return;
    }
    /* Zerujemy już teraz: w trakcie blokady podpisów nie sprawdzamy, więc to
     * to samo co „po końcu blokady licznik liczy od zera”. */
    s_fail_count = 0;
    if (s_lockout_k < LOCKOUT_K_MAX) {
        s_lockout_k++;
    }
    s_lockout_until_ms = now + (1000LL << s_lockout_k);
    ESP_LOGW(TAG, "%d błędnych podpisów z rzędu: blokada na %d s", LOCKOUT_AFTER,
             1 << s_lockout_k);
}

/* Kogo rola actor może dodać i usunąć (protocol.md, Użytkownicy i role).
 * OWNER-a nie może nikt: powstaje tylko z parowania i znika tylko z resetem. */
static bool role_can_manage(uint8_t actor, uint8_t target)
{
    switch (actor) {
    case PROTO_ROLE_OWNER:
        return target == PROTO_ROLE_ADMIN || target == PROTO_ROLE_USER;
    case PROTO_ROLE_ADMIN:
        return target == PROTO_ROLE_USER;
    default:
        return false;
    }
}

/* Klucz z ADD_USER: dokładnie P-256 w SPKI z punktem nieskompresowanym (stały
 * nagłówek), a punkt leży na krzywej (sprawdza to parsowanie). Zły klucz na
 * liście dawałby potem tylko AUTH_FAILED, więc odrzucamy go od razu. */
static bool pk_valid(const uint8_t pk[PROTO_PK_LEN])
{
    if (memcmp(pk, P256_SPKI_PREFIX, sizeof(P256_SPKI_PREFIX)) != 0) {
        return false;
    }
    mbedtls_pk_context ctx;
    mbedtls_pk_init(&ctx);
    const int ret = mbedtls_pk_parse_public_key(&ctx, pk, PROTO_PK_LEN);
    mbedtls_pk_free(&ctx);
    return ret == 0;
}

/* args ADD_USER: pk, role, name_len, name. BAD_REQUEST przy złym formacie,
 * potem FORBIDDEN (cel), gdy nadawca nie może nadać tej roli. */
static proto_result_t add_user_args(auth_cmd_t *cmd, const uint8_t *args, uint8_t args_len)
{
    const size_t fixed_len = PROTO_PK_LEN + 2;
    if (args_len < fixed_len) {
        return PROTO_RES_BAD_REQUEST;
    }
    const uint8_t role = args[PROTO_PK_LEN];
    const uint8_t name_len = args[PROTO_PK_LEN + 1];
    if (name_len > PROTO_NAME_MAX_LEN || args_len != fixed_len + name_len) {
        return PROTO_RES_BAD_REQUEST;
    }
    /* OWNER powstaje tylko z parowania, więc tu to zła wartość, a nie zakaz. */
    if ((role != PROTO_ROLE_ADMIN && role != PROTO_ROLE_USER) || !pk_valid(args)) {
        return PROTO_RES_BAD_REQUEST;
    }
    auth_new_user_t *user = &cmd->add_user;
    memcpy(user->pk, args, PROTO_PK_LEN);
    user->role = (proto_role_t)role;
    user->name_len = name_len;
    memcpy(user->name, args + fixed_len, name_len);
    return role_can_manage(cmd->role, role) ? PROTO_RES_OK : PROTO_RES_FORBIDDEN;
}

/* Kolejność z protocol.md: BAD_REQUEST (komenda) → FORBIDDEN (komenda) →
 * BAD_REQUEST (args) → FORBIDDEN (cel). Przy OK argumenty są już w *cmd. */
static proto_result_t command_authorize(auth_cmd_t *cmd, const uint8_t *args, uint8_t args_len)
{
    switch (cmd->cmd) {
    case PROTO_CMD_GET_STATUS:
    case PROTO_CMD_LOCK:
    case PROTO_CMD_UNLOCK:
        return args_len == 0 ? PROTO_RES_OK : PROTO_RES_BAD_REQUEST;    /* każda rola */
    case PROTO_CMD_ADD_USER:
    case PROTO_CMD_REMOVE_USER:
    case PROTO_CMD_LIST_USERS:
        break;
    default:
        return PROTO_RES_BAD_REQUEST;
    }
    if (cmd->role != PROTO_ROLE_OWNER && cmd->role != PROTO_ROLE_ADMIN) {
        return PROTO_RES_FORBIDDEN;     /* listą zarządzają tylko OWNER i ADMIN */
    }
    switch (cmd->cmd) {
    case PROTO_CMD_ADD_USER:
        return add_user_args(cmd, args, args_len);
    case PROTO_CMD_REMOVE_USER: {
        if (args_len != 1) {
            return PROTO_RES_BAD_REQUEST;
        }
        const uint8_t id = args[0];
        cmd->remove_user_id = id;
        /* Puste miejsce albo numer spoza 1–8 nie ma celu do sprawdzenia:
         * NO_SUCH_USER zwróci dopiero wykonanie (protocol.md). */
        const uint8_t target = (id >= 1 && id <= PROTO_MAX_USERS) ? s_users[id - 1].role
                                                                  : PROTO_ROLE_NONE;
        return (target == PROTO_ROLE_NONE || role_can_manage(cmd->role, target))
               ? PROTO_RES_OK : PROTO_RES_FORBIDDEN;
    }
    default:                            /* LIST_USERS */
        return args_len == 0 ? PROTO_RES_OK : PROTO_RES_BAD_REQUEST;
    }
}

esp_err_t auth_command_check(const uint8_t *command, size_t command_len,
                             auth_cmd_t *cmd, proto_result_t *result)
{
    /* Układ: cmd, args_len, args, a reszta to sig_P. */
    ESP_RETURN_ON_FALSE(command_len >= 2, ESP_ERR_INVALID_SIZE, TAG, "COMMAND za krótki");
    const uint8_t args_len = command[1];
    const size_t signed_len = 2 + (size_t)args_len;
    ESP_RETURN_ON_FALSE(command_len >= signed_len + SIG_MIN_LEN &&
                        command_len <= signed_len + PROTO_SIG_MAX_LEN,
                        ESP_ERR_INVALID_SIZE, TAG, "COMMAND: zła długość");
    ESP_RETURN_ON_FALSE(s_session.active, ESP_ERR_INVALID_STATE, TAG, "COMMAND bez HELLO");

    memset(cmd, 0, sizeof(*cmd));
    s_session.cmd = command[0];
    const int64_t now = now_ms();
    /* n_L zużywa każda komenda, także odrzucona: powtórka dostanie EXPIRED. */
    const bool fresh = !s_session.nonce_used && now <= s_session.nonce_deadline_ms;
    s_session.nonce_used = true;

    if (now < s_lockout_until_ms) {
        *result = PROTO_RES_LOCKED_OUT;
        return ESP_OK;
    }
    if (!fresh) {
        *result = PROTO_RES_EXPIRED;
        return ESP_OK;
    }

    const uint8_t id = s_session.user_id;
    const user_slot_t *user = NULL;
    if (id >= 1 && id <= PROTO_MAX_USERS && s_users[id - 1].role != PROTO_ROLE_NONE) {
        user = &s_users[id - 1];
    }
    /* sig_P z protocol.md: "JANUS-CMD" ‖ lock_id ‖ n_P ‖ n_L ‖ wszystko
     * w COMMAND przed sig_P. */
    const part_t parts[] = {
        { CMD_LABEL, sizeof(CMD_LABEL) - 1 },   /* bez zera na końcu */
        { s_lock_id, sizeof(s_lock_id) },
        { s_session.n_p, PROTO_NONCE_LEN },
        { s_session.n_l, PROTO_NONCE_LEN },
        { command, signed_len },
    };
    /* Nieznany user_id: weryfikujemy na kluczu zamka (zastępczym), żeby
     * odpowiedź trwała tyle samo. Wynik i tak będzie AUTH_FAILED. */
    const bool sig_ok = signature_ok(user != NULL ? user->pk : s_lock_pk, parts,
                                     sizeof(parts) / sizeof(parts[0]), command + signed_len,
                                     command_len - signed_len);
    if (user == NULL || !sig_ok) {
        failure_register(now);
        *result = PROTO_RES_AUTH_FAILED;
        return ESP_OK;
    }
    s_fail_count = 0;
    s_lockout_k = 0;

    cmd->user_id = id;
    cmd->role = (proto_role_t)user->role;
    cmd->cmd = (proto_cmd_t)command[0];
    *result = command_authorize(cmd, command + 2, args_len);
    return ESP_OK;
}

proto_result_t auth_user_remove(uint8_t user_id)
{
    if (user_id < 1 || user_id > PROTO_MAX_USERS ||
        s_users[user_id - 1].role == PROTO_ROLE_NONE) {
        return PROTO_RES_NO_SUCH_USER;
    }
    /* Zakaz jest już w command_authorize; tu druga linia obrony reguły
     * „lista niepusta ⇔ jest OWNER”, na której opiera się parowanie. */
    if (s_users[user_id - 1].role == PROTO_ROLE_OWNER) {
        return PROTO_RES_FORBIDDEN;
    }
    char key[USER_KEY_LEN];
    user_key(user_id, key);
    esp_err_t err = nvs_erase_key(s_nvs, key);
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usuwanie %s: %s", key, esp_err_to_name(err));
        return PROTO_RES_INTERNAL_ERROR;
    }
    memset(&s_users[user_id - 1], 0, sizeof(s_users[0]));     /* RAM po NVS */
    ESP_LOGI(TAG, "usunięty użytkownik %u", user_id);
    return PROTO_RES_OK;
}

void auth_user_list(uint8_t data[PROTO_USERS_DATA_MAX_LEN], uint8_t *data_len)
{
    /* Bez kluczy publicznych (protocol.md): 8 kluczy po 91 B nie zmieściłoby
     * się w jednej ramce, a aplikacja ich nie potrzebuje. */
    size_t n = 0;
    for (uint8_t id = 1; id <= PROTO_MAX_USERS; id++) {
        const user_slot_t *user = &s_users[id - 1];
        if (user->role == PROTO_ROLE_NONE) {
            continue;
        }
        data[n++] = id;
        data[n++] = user->role;
        data[n++] = user->name_len;
        memcpy(data + n, user->name, user->name_len);
        n += user->name_len;
    }
    *data_len = (uint8_t)n;             /* najwyżej PROTO_USERS_DATA_MAX_LEN = 152 */
}

esp_err_t auth_result_build(proto_result_t result, const uint8_t status[PROTO_STATUS_LEN],
                            const uint8_t *data, uint8_t data_len,
                            uint8_t *resp, size_t resp_size, size_t *resp_len)
{
    /* RESULT odpowiada na COMMAND tej sesji; bez niego nie ma czego podpisać. */
    ESP_RETURN_ON_FALSE(s_session.active && s_session.nonce_used, ESP_ERR_INVALID_STATE, TAG,
                        "RESULT bez COMMAND");
    /* Stan zamka tylko po poprawnym podpisie, data tylko przy OK (protocol.md).
     * Pilnujemy tego tutaj, cokolwiek poda wołający. */
    const bool verified = result != PROTO_RES_AUTH_FAILED && result != PROTO_RES_EXPIRED &&
                          result != PROTO_RES_LOCKED_OUT;
    if (result != PROTO_RES_OK) {
        data_len = 0;
    }
    const size_t head_len = 1 + PROTO_STATUS_LEN + 1 + data_len;
    ESP_RETURN_ON_FALSE(resp_size >= head_len + PROTO_SIG_MAX_LEN, ESP_ERR_INVALID_ARG, TAG,
                        "bufor RESULT");
    resp[0] = (uint8_t)result;
    if (verified) {
        memcpy(resp + 1, status, PROTO_STATUS_LEN);
    } else {
        memset(resp + 1, 0, PROTO_STATUS_LEN);
    }
    resp[1 + PROTO_STATUS_LEN] = data_len;
    if (data_len > 0) {
        memcpy(resp + 2 + PROTO_STATUS_LEN, data, data_len);
    }

    /* sig_L = Sign(sk_L, "JANUS-RES" ‖ n_P ‖ n_L ‖ cmd ‖ result ‖ status ‖
     * data_len ‖ data); wszystko od result to początek resp. n_P wiąże
     * odpowiedź z tym HELLO, więc nagranej odpowiedzi nie da się podsunąć
     * telefonowi później. */
    const part_t parts[] = {
        { RES_LABEL, sizeof(RES_LABEL) - 1 },
        { s_session.n_p, PROTO_NONCE_LEN },
        { s_session.n_l, PROTO_NONCE_LEN },
        { &s_session.cmd, 1 },
        { resp, head_len },
    };
    size_t sig_len = 0;
    ESP_RETURN_ON_FALSE(lock_sign(parts, sizeof(parts) / sizeof(parts[0]), resp + head_len,
                                  resp_size - head_len, &sig_len),
                        ESP_FAIL, TAG, "podpis RESULT");
    *resp_len = head_len + sig_len;
    return ESP_OK;
}

/* HMAC-SHA256(code, …) z protocol.md, po kawałku jak skrót. */
static bool hmac_parts(const part_t *parts, size_t n, uint8_t tag[PROTO_TAG_LEN])
{
    psa_mac_operation_t op = PSA_MAC_OPERATION_INIT;
    psa_status_t st = psa_mac_sign_setup(&op, s_code_key, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    for (size_t i = 0; i < n && st == PSA_SUCCESS; i++) {
        st = psa_mac_update(&op, parts[i].data, parts[i].len);
    }
    size_t tag_len = 0;
    if (st == PSA_SUCCESS) {
        st = psa_mac_sign_finish(&op, tag, PROTO_TAG_LEN, &tag_len);
    }
    psa_mac_abort(&op);             /* po finish nic nie robi, po błędzie zwalnia operację */
    return st == PSA_SUCCESS && tag_len == PROTO_TAG_LEN;
}

/* label ‖ T, gdzie T = pk_P ‖ n_P ‖ pk_L ‖ n_L (protocol.md, Parowanie).
 * Wpisuje 5 części; wołający może dopisać kolejne za nimi. */
static size_t transcript_parts(part_t *parts, const char *label)
{
    parts[0] = (part_t){ label, strlen(label) };
    parts[1] = (part_t){ s_pairing.pk_p, PROTO_PK_LEN };
    parts[2] = (part_t){ s_pairing.n_p, PROTO_NONCE_LEN };
    parts[3] = (part_t){ s_lock_pk, PROTO_PK_LEN };
    parts[4] = (part_t){ s_pairing.n_l, PROTO_NONCE_LEN };
    return 5;
}

esp_err_t auth_pair_begin(const uint8_t *req, size_t req_len, bool window_open,
                          uint8_t *resp, size_t resp_size, size_t *resp_len,
                          proto_result_t *result)
{
    ESP_RETURN_ON_FALSE(req_len == PROTO_PK_LEN + PROTO_NONCE_LEN, ESP_ERR_INVALID_SIZE, TAG,
                        "PAIR_REQ: zła długość");
    ESP_RETURN_ON_FALSE(resp_size >= PAIR_RESP_LEN, ESP_ERR_INVALID_ARG, TAG, "bufor PAIR_RESP");
    /* Każdy PAIR_REQ zaczyna od zera, także po nieudanej próbie. */
    memset(&s_pairing, 0, sizeof(s_pairing));
    if (!window_open || !auth_users_empty()) {
        /* Bez podpisu: telefon nie ma jeszcze zaufanego pk_L (protocol.md). */
        resp[0] = PROTO_RES_PAIRING_CLOSED;
        resp[1] = 0;
        *resp_len = 2;
        *result = PROTO_RES_PAIRING_CLOSED;
        return ESP_OK;
    }
    /* Klucz spoza P-256 to też payload niezgodny z protocol.md. */
    ESP_RETURN_ON_FALSE(pk_valid(req), ESP_ERR_INVALID_SIZE, TAG, "PAIR_REQ: zły klucz");
    memcpy(s_pairing.pk_p, req, PROTO_PK_LEN);
    memcpy(s_pairing.n_p, req + PROTO_PK_LEN, PROTO_NONCE_LEN);
    esp_fill_random(s_pairing.n_l, PROTO_NONCE_LEN);    /* przez BLE, więc jak w HELLO */

    /* PAIR_RESP = pk_L ‖ n_L ‖ tag_L. tag_L dowodzi telefonowi, że rozmawia
     * z zamkiem znającym kod z naklejki, a więc i że pk_L jest prawdziwy. */
    part_t parts[5];
    const size_t n = transcript_parts(parts, TAG_L_LABEL);
    ESP_RETURN_ON_FALSE(hmac_parts(parts, n, resp + PROTO_PK_LEN + PROTO_NONCE_LEN), ESP_FAIL,
                        TAG, "tag_L");
    memcpy(resp, s_lock_pk, PROTO_PK_LEN);
    memcpy(resp + PROTO_PK_LEN, s_pairing.n_l, PROTO_NONCE_LEN);
    s_pairing.active = true;
    *resp_len = PAIR_RESP_LEN;
    *result = PROTO_RES_OK;
    ESP_LOGI(TAG, "parowanie: PAIR_REQ w oknie");
    return ESP_OK;
}

esp_err_t auth_pair_finish(const uint8_t *confirm, size_t confirm_len,
                           uint8_t *resp, size_t resp_size, size_t *resp_len,
                           proto_result_t *result)
{
    ESP_RETURN_ON_FALSE(s_pairing.active, ESP_ERR_INVALID_STATE, TAG, "PAIR_CONFIRM bez PAIR_REQ");
    ESP_RETURN_ON_FALSE(confirm_len >= PROTO_TAG_LEN + SIG_MIN_LEN &&
                        confirm_len <= PROTO_TAG_LEN + PROTO_SIG_MAX_LEN,
                        ESP_ERR_INVALID_SIZE, TAG, "PAIR_CONFIRM: zła długość");
    ESP_RETURN_ON_FALSE(resp_size >= 2 + PROTO_SIG_MAX_LEN, ESP_ERR_INVALID_ARG, TAG,
                        "bufor PAIR_RESULT");
    /* Jedna próba na PAIR_REQ: następna dostanie nowe n_L, a więc i inny tag. */
    s_pairing.active = false;

    part_t parts[6];
    uint8_t tag_p[PROTO_TAG_LEN];
    size_t n = transcript_parts(parts, TAG_P_LABEL);
    /* Porównanie w stałym czasie: zwykłe memcmp kończy na pierwszym różnym
     * bajcie, więc po czasie odpowiedzi zdradza, ile bajtów tagu się zgadza. */
    const bool tag_ok = hmac_parts(parts, n, tag_p) &&
                        mbedtls_ct_memcmp(tag_p, confirm, PROTO_TAG_LEN) == 0;
    n = transcript_parts(parts, PAIR_LABEL);
    const bool sig_ok = signature_ok(s_pairing.pk_p, parts, n, confirm + PROTO_TAG_LEN,
                                     confirm_len - PROTO_TAG_LEN);

    proto_result_t status = PROTO_RES_AUTH_FAILED;
    uint8_t user_id = 0;
    if (!tag_ok || !sig_ok) {
        ESP_LOGW(TAG, "parowanie odrzucone: tag_P %s, sig_P %s", tag_ok ? "dobry" : "zły",
                 sig_ok ? "dobry" : "zły");
    } else if (!auth_users_empty()) {
        /* Dziś nieosiągalne (jedno połączenie, a przy pustej liście nikt nie
         * doda użytkownika), ale drugi OWNER złamałby zasady z protocol.md. */
        status = PROTO_RES_PAIRING_CLOSED;
    } else {
        auth_new_user_t owner = { .role = PROTO_ROLE_OWNER };  /* bez nazwy (protocol.md) */
        memcpy(owner.pk, s_pairing.pk_p, PROTO_PK_LEN);
        status = auth_user_add(&owner, &user_id);   /* przy pustej liście OK albo błąd NVS */
        if (status != PROTO_RES_OK) {
            user_id = 0;
        }
    }

    /* PAIR_RESULT = status ‖ user_id ‖ sig_L, gdzie sig_L podpisuje
     * "JANUS-PAIR-RES" ‖ T ‖ status ‖ user_id. T wiąże wynik z tym
     * parowaniem, więc nagranego wyniku nie da się podsunąć później. */
    resp[0] = (uint8_t)status;
    resp[1] = user_id;
    n = transcript_parts(parts, PAIR_RES_LABEL);
    parts[n++] = (part_t){ resp, 2 };
    size_t sig_len = 0;
    const bool signed_ok = lock_sign(parts, n, resp + 2, resp_size - 2, &sig_len);
    memset(&s_pairing, 0, sizeof(s_pairing));
    ESP_RETURN_ON_FALSE(signed_ok, ESP_FAIL, TAG, "podpis PAIR_RESULT");
    *resp_len = 2 + sig_len;
    *result = status;
    if (status == PROTO_RES_OK) {
        ESP_LOGI(TAG, "sparowano właściciela, user_id %u", user_id);
    }
    return ESP_OK;
}
