package com.foxsky.janus.protocol

/*
 * Treść kodów QR z protocol.md. Wszystko wielkimi literami, cyframi i ':',
 * więc kody mieszczą się w trybie alfanumerycznym QR.
 */

private fun fields(text: String, prefix: String, count: Int): List<String> {
    val parts = text.trim().split(':')
    if (parts.firstOrNull() != prefix) throw ProtocolException("to nie jest kod $prefix")
    if (parts.size != count) throw ProtocolException("kod $prefix ma ${parts.size} pól zamiast $count")
    return parts
}

private fun hexField(text: String, len: Int, field: String): ByteArray {
    if (text.length != len * 2) throw ProtocolException("$field: ${text.length} znaków zamiast ${len * 2}")
    return Hex.decode(text)
}

/** Naklejka z wnętrza obudowy: `JANUS1:<lock_id>:<code>`. */
class SetupQr(val lockId: LockId, val code: ByteArray) {
    init {
        requireLen(code, Proto.CODE_LEN, "code")
    }

    fun format(): String = "$PREFIX:${lockId.hex}:${Hex.encode(code)}"

    companion object {
        const val PREFIX = "JANUS1"

        fun parse(text: String): SetupQr {
            val f = fields(text, PREFIX, 3)
            return SetupQr(LockId.of(hexField(f[1], Proto.LOCK_ID_LEN, "lock_id")), hexField(f[2], Proto.CODE_LEN, "code"))
        }
    }
}

/** „Mój klucz” nowego telefonu: `JANUSKEY1:<pk>:<name>`, nazwa jako hex UTF-8 (do 16 B). */
class KeyQr(val pk: ByteArray, val name: String) {
    init {
        requireLen(pk, Proto.PK_LEN, "pk")
        Utf8.encode(name, Proto.NAME_MAX_LEN, "name")
    }

    fun format(): String = "$PREFIX:${Hex.encode(pk)}:${Hex.encode(Utf8.encode(name, Proto.NAME_MAX_LEN, "name"))}"

    companion object {
        const val PREFIX = "JANUSKEY1"

        fun parse(text: String): KeyQr {
            val f = fields(text, PREFIX, 3)
            val nameBytes = Hex.decode(f[2])
            if (nameBytes.size > Proto.NAME_MAX_LEN) throw ProtocolException("name: ${nameBytes.size} B, limit ${Proto.NAME_MAX_LEN} B")
            return KeyQr(hexField(f[1], Proto.PK_LEN, "pk"), Utf8.decode(nameBytes, "name"))
        }
    }
}

/**
 * Zaproszenie od administratora: `JANUSINV1:<lock_id>:<user_id>:<role>:<pk_L>:<lock_name>`.
 * Rola to tylko podpowiedź dla ekranów nowego telefonu; o uprawnieniach decyduje zamek.
 */
class InviteQr(val lockId: LockId, val userId: Int, val role: Role, val lockPk: ByteArray, val lockName: String) {
    init {
        if (userId !in 1..Proto.MAX_USERS) throw ProtocolException("user_id $userId poza zakresem 1–${Proto.MAX_USERS}")
        requireLen(lockPk, Proto.PK_LEN, "pk_L")
        Utf8.encode(lockName, LOCK_NAME_MAX_LEN, "lock_name")
    }

    fun format(): String = listOf(
        PREFIX,
        lockId.hex,
        Hex.encode(u8Bytes(userId)),
        Hex.encode(u8Bytes(role.code)),
        Hex.encode(lockPk),
        Hex.encode(Utf8.encode(lockName, LOCK_NAME_MAX_LEN, "lock_name")),
    ).joinToString(":")

    companion object {
        const val PREFIX = "JANUSINV1"
        const val LOCK_NAME_MAX_LEN = 32

        fun parse(text: String): InviteQr {
            val f = fields(text, PREFIX, 6)
            val nameBytes = Hex.decode(f[5])
            if (nameBytes.size > LOCK_NAME_MAX_LEN) throw ProtocolException("lock_name: ${nameBytes.size} B, limit $LOCK_NAME_MAX_LEN B")
            return InviteQr(
                lockId = LockId.of(hexField(f[1], Proto.LOCK_ID_LEN, "lock_id")),
                userId = hexField(f[2], 1, "user_id")[0].u8(),
                role = Role.fromCode(hexField(f[3], 1, "role")[0].u8()),
                lockPk = hexField(f[4], Proto.PK_LEN, "pk_L"),
                lockName = Utf8.decode(nameBytes, "lock_name"),
            )
        }
    }
}
