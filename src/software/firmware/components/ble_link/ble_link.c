/*
 * ble_link.c – transport BLE (opis modułu w ble_link.h).
 *
 * Kawałek 1: start NimBLE, reklamy z lock_id, połączenie i rozłączenie,
 *            limit 30 s na połączenie.
 * Kawałek 2: usługa GATT (REQ, RSP), MTU, nagłówek ramki, wysyłanie
 *            i zrywanie na polecenie core.
 */
#include "ble_link.h"

#include <stdatomic.h>                      /* stan połączenia: pisze zadanie NimBLE, czyta core */
#include <stdbool.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "host/ble_hs.h"
#include "host/util/util.h"                 /* ble_hs_util_ensure_addr */
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "ble_link";

#define DEVICE_NAME         "Janus"     /* protocol.md: taka sama w każdym zamku */
#define CONN_LIMIT_MS       30000       /* protocol.md: połączenie najwyżej 30 s */
/* Co tyle zamek nadaje reklamę. Krócej to szybsze znalezienie przez telefon,
 * dłużej to mniejszy pobór prądu; do strojenia w testach wydajnościowych. */
#define ADV_INTERVAL_MS     200

/* Powiadomienie ATT ma 3 B własnego nagłówka, reszta MTU to nasza ramka.
 * Dzięki temu warunkowi protokół nie musi dzielić ramek. */
_Static_assert(PROTO_HEADER_LEN + PROTO_RSP_PAYLOAD_MAX_LEN <= PROTO_MTU_MIN - 3,
               "największa ramka musi się mieścić w jednym powiadomieniu");

/* UUID-y z protocol.md: 3C45xxxx-2DF2-40F5-ABF6-261BE2810E24, różnią się tylko
 * numerem xxxx. BLE_UUID128_INIT bierze bajty od ostatniego, bo tak UUID idzie
 * w powietrzu. */
#define JANUS_UUID(n) BLE_UUID128_INIT(                 \
    0x24, 0x0E, 0x81, 0xE2, 0x1B, 0x26, 0xF6, 0xAB,     \
    0xF5, 0x40, 0xF2, 0x2D, (n), 0x00, 0x45, 0x3C)
static const ble_uuid128_t SVC_UUID = JANUS_UUID(0x01);
static const ble_uuid128_t REQ_UUID = JANUS_UUID(0x02);
static const ble_uuid128_t RSP_UUID = JANUS_UUID(0x03);

static ble_link_event_cb_t s_cb;
static void *s_ctx;
static uint8_t s_own_addr_type;
/* Treść pola Service Data: UUID usługi ‖ lock_id (protocol.md, Reklamy BLE).
 * NimBLE wpisuje ją do reklamy tak, jak jest, razem z UUID. */
static uint8_t s_svc_data[sizeof(SVC_UUID.value) + PROTO_LOCK_ID_LEN];
static uint16_t s_rsp_handle;       /* numer atrybutu RSP, nadaje go NimBLE przy rejestracji */
/* Stan połączenia zmienia tylko zadanie NimBLE: zdarzenia GAP, zapisy REQ
 * i limit 30 s idą przez jego kolejkę zdarzeń. Atomowe jest to, co czyta też
 * zadanie core w ble_link_send i ble_link_disconnect. */
static _Atomic uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static _Atomic uint32_t s_conn_id;
static bool s_rsp_subscribed;       /* telefon włączył powiadomienia RSP */
static struct ble_npl_callout s_conn_limit;
/* conn_id połączenia, które czeka na odpowiedź; 0 = nikt nie czeka (numery
 * zaczynają się od 1). Numer zamiast bool: jedna operacja atomowa sprawdza
 * wtedy naraz, że ktoś czeka i że to wciąż to samo połączenie. */
static _Atomic uint32_t s_awaiting;

static int gap_event(struct ble_gap_event *event, void *arg);

static void emit(ble_link_event_type_t type)
{
    const ble_link_event_t ev = { .type = type, .conn_id = s_conn_id };
    s_cb(&ev, s_ctx);
}

/* Uchwyt NimBLE połączenia conn_id albo NONE, gdy tego połączenia już nie ma.
 * Najpierw uchwyt, potem numer: gap_event zmienia je w odwrotnej kolejności,
 * więc zgodny numer znaczy, że uchwyt nie należy do następnego telefonu. */
static uint16_t handle_of(uint32_t conn_id)
{
    const uint16_t handle = s_conn_handle;
    return conn_id == s_conn_id ? handle : BLE_HS_CONN_HANDLE_NONE;
}

static bool sent_by_phone(uint8_t type)
{
    return type == PROTO_FRAME_PAIR_REQ || type == PROTO_FRAME_PAIR_CONFIRM ||
           type == PROTO_FRAME_HELLO || type == PROTO_FRAME_COMMAND;
}

/* Reguły ramki z protocol.md (Transport), które da się sprawdzić bez
 * znajomości treści. Zwraca opis naruszenia do logu albo NULL, gdy ramka jest
 * poprawna i leży już w *ev. */
static const char *frame_read(uint16_t conn_handle, const struct os_mbuf *om,
                              ble_link_event_t *ev)
{
    if (ble_att_mtu(conn_handle) < PROTO_MTU_MIN) {
        return "MTU poniżej 247";
    }
    if (!s_rsp_subscribed) {
        return "powiadomienia RSP wyłączone";
    }
    if (s_awaiting != 0) {
        return "ramka przed odpowiedzią na poprzednią";
    }
    const size_t total = OS_MBUF_PKTLEN(om);
    uint8_t head[PROTO_HEADER_LEN];
    if (total < sizeof(head) || os_mbuf_copydata(om, 0, sizeof(head), head) != 0) {
        return "zapis krótszy niż nagłówek";
    }
    if (head[0] != PROTO_VERSION) {
        return "zła wersja";
    }
    if (!sent_by_phone(head[1])) {
        return "zły typ";
    }
    const size_t len = head[2] | (size_t)head[3] << 8;      /* little-endian */
    /* Limit payloadu chroni bufor zdarzenia, zgodność z zapisem to reguła protokołu. */
    if (len != total - sizeof(head) || len > sizeof(ev->frame.payload) ||
        os_mbuf_copydata(om, sizeof(head), len, ev->frame.payload) != 0) {
        return "zła długość";
    }
    ev->frame.type = (proto_frame_type_t)head[1];
    ev->frame.len = (uint16_t)len;
    return NULL;
}

/* Zapis REQ, w zadaniu NimBLE. */
static int req_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr_handle;
    (void)arg;
    ble_link_event_t ev = { .type = BLE_LINK_EV_FRAME, .conn_id = s_conn_id };
    const char *violation = frame_read(conn_handle, ctxt->om, &ev);
    if (violation != NULL) {
        ESP_LOGW(TAG, "połączenie %lu: %s, zrywam", (unsigned long)ev.conn_id, violation);
        ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        return BLE_ATT_ERR_UNLIKELY;
    }
    /* Przed callbackiem, bo odpowiedź może wyjść, zanim callback wróci. */
    s_awaiting = ev.conn_id;
    s_cb(&ev, s_ctx);
    return 0;
}

/* RSP nie da się czytać ani zapisać, więc NimBLE tego nie woła, ale bez
 * callbacku odrzuca definicję charakterystyki. */
static int rsp_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)ctxt;
    (void)arg;
    return BLE_ATT_ERR_UNLIKELY;
}

/* Bez flag szyfrowania: transport jest niezaufany, podpisy sprawdza auth.
 * Deskryptor CCCD (włączanie powiadomień) NimBLE dodaje do RSP sam. */
static const struct ble_gatt_svc_def GATT_SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = (const struct ble_gatt_chr_def[]) {
            { .uuid = &REQ_UUID.u, .access_cb = req_access, .flags = BLE_GATT_CHR_F_WRITE },
            { .uuid = &RSP_UUID.u, .access_cb = rsp_access, .flags = BLE_GATT_CHR_F_NOTIFY,
              .val_handle = &s_rsp_handle },
            { 0 },                  /* koniec listy */
        },
    },
    { 0 },
};

static void adv_start(void)
{
    /* Flags i Service Data to 29 z 31 B reklamy, więc nazwa idzie
     * do odpowiedzi na skanowanie. */
    const struct ble_hs_adv_fields adv = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .svc_data_uuid128 = s_svc_data,
        .svc_data_uuid128_len = sizeof(s_svc_data),
    };
    const struct ble_hs_adv_fields rsp = {
        .name = (const uint8_t *)DEVICE_NAME,
        .name_len = sizeof(DEVICE_NAME) - 1,
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,     /* każdy może się połączyć */
        .disc_mode = BLE_GAP_DISC_MODE_GEN,     /* widoczny bez limitu czasu */
        .itvl_min = BLE_GAP_ADV_ITVL_MS(ADV_INTERVAL_MS),
        .itvl_max = BLE_GAP_ADV_ITVL_MS(ADV_INTERVAL_MS),
    };
    int rc = ble_gap_adv_set_fields(&adv);
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&rsp);
    }
    if (rc == 0) {
        rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    }
    if (rc != 0) {
        /* Bez reklamy zamka nie da się znaleźć, ale przyciski dalej działają. */
        ESP_LOGE(TAG, "start reklamy: %d", rc);
    }
}

/* Wywoływany w zadaniu NimBLE, jak zdarzenia GAP: callout wrzuca zdarzenie
 * do kolejki NimBLE, a nie woła funkcji z zadania timera. */
static void conn_limit_expired(struct ble_npl_event *ev)
{
    (void)ev;
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        ESP_LOGW(TAG, "połączenie %lu trwa %d s: zrywam", (unsigned long)s_conn_id,
                 CONN_LIMIT_MS / 1000);
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            /* Reklama skończyła się próbą połączenia, więc zaczynamy od nowa. */
            ESP_LOGW(TAG, "nieudane połączenie: %d", event->connect.status);
            adv_start();
            break;
        }
        s_rsp_subscribed = false;   /* bez bondingu każde połączenie włącza je od nowa */
        s_conn_id++;                /* numer przed uchwytem, patrz handle_of */
        s_conn_handle = event->connect.conn_handle;
        ble_npl_callout_reset(&s_conn_limit, ble_npl_time_ms_to_ticks32(CONN_LIMIT_MS));
        ESP_LOGI(TAG, "połączenie %lu", (unsigned long)s_conn_id);
        emit(BLE_LINK_EV_CONNECTED);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ble_npl_callout_stop(&s_conn_limit);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_awaiting = 0;             /* spóźniona odpowiedź nie ma już dokąd iść */
        ESP_LOGI(TAG, "rozłączenie %lu, powód 0x%X", (unsigned long)s_conn_id,
                 event->disconnect.reason);
        emit(BLE_LINK_EV_DISCONNECTED);
        adv_start();                /* bez połączenia zamek ma być widoczny */
        break;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %u", event->mtu.value);
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_rsp_handle) {
            s_rsp_subscribed = event->subscribe.cur_notify;
            ESP_LOGI(TAG, "powiadomienia RSP %s", s_rsp_subscribed ? "włączone" : "wyłączone");
        }
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        /* Reklama bez limitu czasu nie powinna się kończyć bez połączenia,
         * ale gdyby tak się stało, zamek nie może zostać niewidoczny. */
        if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
            adv_start();
        }
        break;
    default:
        break;
    }
    return 0;
}

/* Stos BLE gotowy (po starcie i po każdym resecie): ustalamy adres
 * i zaczynamy się rozgłaszać. */
static void on_sync(void)
{
    /* Stały adres publiczny z eFuse, bez losowania: protocol.md zakłada
     * stały adres zamka, a aplikacja może go zapamiętać. */
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) {
        rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    }
    uint8_t addr[6] = { 0 };
    if (rc == 0) {
        rc = ble_hs_id_copy_addr(s_own_addr_type, addr, NULL);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "adres BLE: %d", rc);
        return;
    }
    /* Adres od ostatniego bajtu, tak jak pokazuje go nRF Connect. */
    ESP_LOGI(TAG, "adres %02X:%02X:%02X:%02X:%02X:%02X, w reklamie lock_id:", addr[5],
             addr[4], addr[3], addr[2], addr[1], addr[0]);
    ESP_LOG_BUFFER_HEX(TAG, s_svc_data + sizeof(SVC_UUID.value), PROTO_LOCK_ID_LEN);
    adv_start();
}

static void on_reset(int reason)
{
    /* Po resecie NimBLE sam zgłosi rozłączenie i znowu wywoła on_sync. */
    ESP_LOGE(TAG, "reset stosu BLE: %d", reason);
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();              /* wraca dopiero po nimble_port_stop, czyli nigdy */
    nimble_port_freertos_deinit();
}

esp_err_t ble_link_init(const uint8_t lock_id[PROTO_LOCK_ID_LEN],
                        ble_link_event_cb_t cb, void *ctx)
{
    ESP_RETURN_ON_FALSE(cb != NULL, ESP_ERR_INVALID_ARG, TAG, "brak callbacku");
    ESP_RETURN_ON_FALSE(s_cb == NULL, ESP_ERR_INVALID_STATE, TAG, "już zainicjalizowany");
    s_cb = cb;
    s_ctx = ctx;
    memcpy(s_svc_data, SVC_UUID.value, sizeof(SVC_UUID.value));
    memcpy(s_svc_data + sizeof(SVC_UUID.value), lock_id, PROTO_LOCK_ID_LEN);

    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "nimble_port_init");
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    /* Najpierw policzenie atrybutów (NimBLE rezerwuje na nie pamięć), potem
     * rejestracja. Musi być przed startem zadania NimBLE. */
    int rc = ble_gatts_count_cfg(GATT_SERVICES);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(GATT_SERVICES);
    }
    ESP_RETURN_ON_FALSE(rc == 0, ESP_FAIL, TAG, "usługa GATT: %d", rc);
    /* Nazwa także w usłudze GAP, bo telefony czytają ją po połączeniu. */
    ESP_RETURN_ON_FALSE(ble_svc_gap_device_name_set(DEVICE_NAME) == 0, ESP_FAIL, TAG, "nazwa");
    ble_npl_callout_init(&s_conn_limit, nimble_port_get_dflt_eventq(), conn_limit_expired, NULL);
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

esp_err_t ble_link_send(uint32_t conn_id, proto_frame_type_t type,
                        const uint8_t *payload, size_t len)
{
    ESP_RETURN_ON_FALSE(len <= PROTO_RSP_PAYLOAD_MAX_LEN, ESP_ERR_INVALID_SIZE, TAG,
                        "za długa odpowiedź");
    const uint16_t handle = handle_of(conn_id);
    /* Zdejmujemy oczekiwanie przed wysłaniem: telefon może przysłać następną
     * ramkę zaraz po odpowiedzi. Bez logu błędu, bo rozłączenie w trakcie
     * ruchu to zwykła sytuacja. */
    uint32_t expected = conn_id;
    if (handle == BLE_HS_CONN_HANDLE_NONE ||
        !atomic_compare_exchange_strong(&s_awaiting, &expected, 0)) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint8_t head[PROTO_HEADER_LEN] = {
        PROTO_VERSION, (uint8_t)type, (uint8_t)len, (uint8_t)(len >> 8),
    };
    int rc = BLE_HS_ENOMEM;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(head, sizeof(head));
    if (om != NULL && os_mbuf_append(om, payload, len) == 0) {
        rc = ble_gatts_notify_custom(handle, s_rsp_handle, om);     /* zwalnia om także przy błędzie */
    } else if (om != NULL) {
        os_mbuf_free_chain(om);
    }
    if (rc != 0) {
        /* Telefon ma dostać odpowiedź albo zerwanie (protocol.md), inaczej
         * czekałby na próżno do własnego limitu czasu. */
        ESP_LOGE(TAG, "wysłanie odpowiedzi: %d, zrywam", rc);
        ble_link_disconnect(conn_id);
        return ESP_FAIL;
    }
    return ESP_OK;
}

void ble_link_disconnect(uint32_t conn_id)
{
    const uint16_t handle = handle_of(conn_id);
    if (handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
    }
}
