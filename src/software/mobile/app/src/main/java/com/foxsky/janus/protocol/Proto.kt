package com.foxsky.janus.protocol

/*
 * Stałe i kody z protocol.md. Wartości muszą się zgadzać z
 * firmware/components/protocol/include/protocol.h, więc zmieniamy je
 * najpierw w protocol.md, potem tutaj i w firmware.
 */

/** Dane niezgodne z protocol.md: zła ramka, zły payload albo zły kod QR. */
class ProtocolException(message: String) : Exception(message)

object Proto {
    const val VERSION = 1
    const val HEADER_LEN = 4

    const val LOCK_ID_LEN = 8
    const val CODE_LEN = 16
    const val NONCE_LEN = 16
    const val TAG_LEN = 32
    const val PK_LEN = 91
    const val SIG_MAX_LEN = 72
    const val STATUS_LEN = 4
    const val NAME_MAX_LEN = 16
    const val MAX_USERS = 8

    // Etykiety w podpisywanych danych: bajty ASCII bez zera na końcu,
    // tak jak strlen() w auth.c.
    val LABEL_TAG_L: ByteArray = "L".toByteArray(Charsets.US_ASCII)
    val LABEL_TAG_P: ByteArray = "P".toByteArray(Charsets.US_ASCII)
    val LABEL_PAIR: ByteArray = "JANUS-PAIR".toByteArray(Charsets.US_ASCII)
    val LABEL_PAIR_RES: ByteArray = "JANUS-PAIR-RES".toByteArray(Charsets.US_ASCII)
    val LABEL_CMD: ByteArray = "JANUS-CMD".toByteArray(Charsets.US_ASCII)
    val LABEL_RES: ByteArray = "JANUS-RES".toByteArray(Charsets.US_ASCII)
}

/**
 * Pole `type` ramki (protocol.md, „Typy ramek”). Starsza cyfra to zakres
 * (0x0_ parowanie, 0x1_ sesja), młodsza to numer kroku, więc typ nieparzysty
 * wysyła telefon, a parzysty zamek. 0x00 nie jest typem: wyzerowany bufor
 * nie może udawać ramki.
 */
enum class MsgType(val code: Int) {
    PAIR_REQ(0x01),
    PAIR_RESP(0x02),
    PAIR_CONFIRM(0x03),
    PAIR_RESULT(0x04),
    HELLO(0x11),
    CHALLENGE(0x12),
    COMMAND(0x13),
    RESULT(0x14);

    /** true dla typów wysyłanych przez telefon (nieparzyste). */
    val fromPhone: Boolean get() = code % 2 == 1

    companion object {
        fun fromCode(code: Int): MsgType =
            entries.firstOrNull { it.code == code }
                ?: throw ProtocolException("nieznany typ ramki 0x%02X".format(code))
    }
}

enum class CommandCode(val code: Int) {
    GET_STATUS(0x01),
    LOCK(0x02),
    UNLOCK(0x03),
    ADD_USER(0x10),
    REMOVE_USER(0x11),
    LIST_USERS(0x12);

    companion object {
        /** null zamiast wyjątku: zamek ma na nieznaną komendę odpowiedzieć BAD_REQUEST. */
        fun fromCode(code: Int): CommandCode? = entries.firstOrNull { it.code == code }
    }
}

/** Jedna tabela dla `result` w RESULT i `status` w PAIR_RESULT. */
enum class ResultCode(val code: Int) {
    OK(0x00),
    AUTH_FAILED(0x01),
    EXPIRED(0x02),
    LOCKED_OUT(0x03),
    FORBIDDEN(0x04),
    BAD_REQUEST(0x05),
    BUSY(0x10),
    LOW_BATTERY(0x11),
    MOTION_FAILED(0x12),
    ABORTED(0x13),
    USERS_FULL(0x20),
    USER_EXISTS(0x21),
    NO_SUCH_USER(0x22),
    PAIRING_CLOSED(0x30),
    INTERNAL_ERROR(0xFF);

    companion object {
        fun fromCode(code: Int): ResultCode =
            entries.firstOrNull { it.code == code }
                ?: throw ProtocolException("nieznany kod wyniku 0x%02X".format(code))
    }
}

/** Role 1–3. Wartość 0 oznacza puste miejsce na liście i nigdy nie jest rolą. */
enum class Role(val code: Int) {
    OWNER(1),
    ADMIN(2),
    USER(3);

    /**
     * Kogo ta rola może dodać i usunąć (protocol.md, „Użytkownicy i role”).
     * OWNER-a nikt: powstaje tylko z parowania i znika tylko z resetem.
     * Rozstrzyga zamek; aplikacja używa tego tylko, żeby nie pokazywać
     * przycisków, które i tak skończyłyby się FORBIDDEN.
     */
    fun canManage(target: Role): Boolean = when (this) {
        OWNER -> target != OWNER
        ADMIN -> target == USER
        USER -> false
    }

    companion object {
        fun fromCode(code: Int): Role =
            entries.firstOrNull { it.code == code }
                ?: throw ProtocolException("niedozwolona rola $code")
    }
}
