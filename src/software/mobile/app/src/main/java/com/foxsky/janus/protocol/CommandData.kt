package com.foxsky.janus.protocol

/*
 * Treść `args` komend i `data` odpowiedzi (protocol.md, tabela „Komendy”).
 */

/** Identyfikator zamka: 8 B, w aplikacji trzymany jako 16 znaków hex (łatwe porównywanie i zapis). */
@JvmInline
value class LockId(val hex: String) {
    init {
        if (hex.length != Proto.LOCK_ID_LEN * 2) throw ProtocolException("lock_id ma ${hex.length} znaków zamiast 16")
        Hex.decode(hex)   // sprawdza znaki
    }

    val bytes: ByteArray get() = Hex.decode(hex)

    override fun toString(): String = hex

    companion object {
        fun of(bytes: ByteArray): LockId {
            requireLen(bytes, Proto.LOCK_ID_LEN, "lock_id")
            return LockId(Hex.encode(bytes))
        }
    }
}

/** ADD_USER args: `pk` (91 B), `role u8`, `name_len u8`, `name` (UTF-8, do 16 B). */
class AddUserArgs(val pk: ByteArray, val role: Role, val name: String) {
    init {
        requireLen(pk, Proto.PK_LEN, "pk")
        Utf8.encode(name, Proto.NAME_MAX_LEN, "name")
    }

    fun encode(): ByteArray {
        val nameBytes = Utf8.encode(name, Proto.NAME_MAX_LEN, "name")
        return concat(pk, u8Bytes(role.code, nameBytes.size), nameBytes)
    }

    companion object {
        /** Rola OWNER przejdzie dekodowanie; odrzucić ją (BAD_REQUEST) ma zamek, tak jak w auth.c. */
        fun decode(args: ByteArray): AddUserArgs {
            val r = ByteReader(args)
            val pk = r.bytes(Proto.PK_LEN)
            val role = Role.fromCode(r.u8())
            val nameLen = r.u8()
            if (nameLen > Proto.NAME_MAX_LEN) throw ProtocolException("name_len $nameLen > ${Proto.NAME_MAX_LEN}")
            val name = Utf8.decode(r.bytes(nameLen), "name")
            r.end()
            return AddUserArgs(pk, role, name)
        }
    }
}

/** REMOVE_USER args: `user_id u8`. */
object RemoveUserArgs {
    fun encode(userId: Int): ByteArray = u8Bytes(userId)

    fun decode(args: ByteArray): Int {
        val r = ByteReader(args)
        return r.u8().also { r.end() }
    }
}

/** ADD_USER data przy OK: nadany `user_id u8`. */
object AddUserData {
    fun encode(userId: Int): ByteArray = u8Bytes(userId)

    fun decode(data: ByteArray): Int {
        val r = ByteReader(data)
        val userId = r.u8().also { r.end() }
        if (userId !in 1..Proto.MAX_USERS) throw ProtocolException("nadany user_id $userId poza zakresem 1–${Proto.MAX_USERS}")
        return userId
    }
}

/** Jeden wpis z LIST_USERS (bez klucza publicznego, tak jak w ramce). */
class UserEntry(val userId: Int, val role: Role, val name: String)

/** LIST_USERS data: dla każdego zajętego miejsca `user_id u8`, `role u8`, `name_len u8`, `name`. */
object UserListData {
    fun encode(users: List<UserEntry>): ByteArray = concat(*users.map { u ->
        val nameBytes = Utf8.encode(u.name, Proto.NAME_MAX_LEN, "name")
        concat(u8Bytes(u.userId, u.role.code, nameBytes.size), nameBytes)
    }.toTypedArray())

    fun decode(data: ByteArray): List<UserEntry> {
        val r = ByteReader(data)
        val users = mutableListOf<UserEntry>()
        while (r.remaining > 0) {
            val userId = r.u8()
            if (userId !in 1..Proto.MAX_USERS) throw ProtocolException("user_id $userId poza zakresem 1–${Proto.MAX_USERS}")
            val role = Role.fromCode(r.u8())
            val nameLen = r.u8()
            if (nameLen > Proto.NAME_MAX_LEN) throw ProtocolException("name_len $nameLen > ${Proto.NAME_MAX_LEN}")
            users += UserEntry(userId, role, Utf8.decode(r.bytes(nameLen), "name"))
        }
        if (users.size > Proto.MAX_USERS) throw ProtocolException("${users.size} użytkowników, limit ${Proto.MAX_USERS}")
        return users
    }
}
