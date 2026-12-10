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
    PROTO_RES_USERS_FULL     = 0x20,
    PROTO_RES_USER_EXISTS    = 0x21,
    PROTO_RES_NO_SUCH_USER   = 0x22,
    PROTO_RES_PAIRING_CLOSED = 0x30,
    PROTO_RES_INTERNAL_ERROR = 0xFF,
} proto_result_t;

/* Wartości pola type ramki dojdą razem z ble_link. */
