/*
 * protocol.h – stałe z protocol.md w jednym miejscu dla auth, core i ble_link.
 * Same definicje, bez kodu. Wartości muszą się zgadzać z aplikacją, więc
 * zmieniamy je najpierw w protocol.md, potem tutaj.
 */
#pragma once

#define PROTO_LOCK_ID_LEN   8
#define PROTO_CODE_LEN      16
#define PROTO_NONCE_LEN     16
#define PROTO_TAG_LEN       32      /* HMAC-SHA256 */
#define PROTO_PK_LEN        91      /* SubjectPublicKeyInfo DER, P-256 */
#define PROTO_SIG_MAX_LEN   72      /* ECDSA DER ma zmienną długość */
#define PROTO_STATUS_LEN    4
#define PROTO_NAME_MAX_LEN  16
#define PROTO_MAX_USERS     8
/* data w LIST_USERS: user_id, role i name_len plus nazwa dla każdego miejsca */
#define PROTO_USERS_DATA_MAX_LEN  (PROTO_MAX_USERS * (3 + PROTO_NAME_MAX_LEN))

typedef enum {
    PROTO_ROLE_NONE  = 0,   /* puste miejsce; zera w buforze nie mogą znaczyć OWNER */
    PROTO_ROLE_OWNER = 1,
    PROTO_ROLE_ADMIN = 2,
    PROTO_ROLE_USER  = 3,
} proto_role_t;

typedef enum {
    PROTO_CMD_GET_STATUS  = 0x01,
    PROTO_CMD_LOCK        = 0x02,
    PROTO_CMD_UNLOCK      = 0x03,
    PROTO_CMD_ADD_USER    = 0x10,
    PROTO_CMD_REMOVE_USER = 0x11,
    PROTO_CMD_LIST_USERS  = 0x12,
} proto_cmd_t;

typedef enum {
    PROTO_RES_OK             = 0x00,
    PROTO_RES_AUTH_FAILED    = 0x01,
    PROTO_RES_EXPIRED        = 0x02,
    PROTO_RES_LOCKED_OUT     = 0x03,
    PROTO_RES_FORBIDDEN      = 0x04,
    PROTO_RES_BAD_REQUEST    = 0x05,
    PROTO_RES_BUSY           = 0x10,
    PROTO_RES_LOW_BATTERY    = 0x11,
    PROTO_RES_MOTION_FAILED  = 0x12,
    PROTO_RES_ABORTED        = 0x13,
    PROTO_RES_NOT_CALIBRATED = 0x14,
    PROTO_RES_USERS_FULL     = 0x20,
    PROTO_RES_USER_EXISTS    = 0x21,
    PROTO_RES_NO_SUCH_USER   = 0x22,
    PROTO_RES_PAIRING_CLOSED = 0x30,
    PROTO_RES_INTERNAL_ERROR = 0xFF,
} proto_result_t;

/* Status, pole door. 0 znaczy „nie wiadomo”, jak w lock: wyzerowany bufor
 * nie może twierdzić, że drzwi są zamknięte. */
typedef enum {
    PROTO_DOOR_UNKNOWN = 0,
    PROTO_DOOR_CLOSED  = 1,
    PROTO_DOOR_OPEN    = 2,
} proto_door_t;

#define PROTO_STATUS_FLAG_CHARGING  0x01    /* bit 0 pola flags */

/* Ramka (protocol.md, Transport): ver u8, type u8, len u16, payload[len]. */
#define PROTO_VERSION       1
#define PROTO_HEADER_LEN    4
/* Przy mniejszym MTU największa ramka nie mieści się w jednym powiadomieniu. */
#define PROTO_MTU_MIN       247
/* Największe payloady w obu kierunkach: COMMAND z ADD_USER (cmd, args_len,
 * pk, role, name_len, name, sig_P) = 183 B i RESULT z LIST_USERS = 230 B. */
#define PROTO_REQ_PAYLOAD_MAX_LEN  (2 + PROTO_PK_LEN + 2 + PROTO_NAME_MAX_LEN + PROTO_SIG_MAX_LEN)
#define PROTO_RSP_PAYLOAD_MAX_LEN  (1 + PROTO_STATUS_LEN + 1 + PROTO_USERS_DATA_MAX_LEN + \
                                    PROTO_SIG_MAX_LEN)

/* Starsza cyfra to zakres (0x0_ parowanie, 0x1_ sesja), młodsza to numer
 * kroku, więc nieparzyste wysyła telefon, a parzyste zamek. 0 nie jest
 * typem: wyzerowany bufor nie może udawać ramki. */
typedef enum {
    PROTO_FRAME_PAIR_REQ     = 0x01,
    PROTO_FRAME_PAIR_RESP    = 0x02,
    PROTO_FRAME_PAIR_CONFIRM = 0x03,
    PROTO_FRAME_PAIR_RESULT  = 0x04,
    PROTO_FRAME_HELLO        = 0x11,
    PROTO_FRAME_CHALLENGE    = 0x12,
    PROTO_FRAME_COMMAND      = 0x13,
    PROTO_FRAME_RESULT       = 0x14,
} proto_frame_type_t;
