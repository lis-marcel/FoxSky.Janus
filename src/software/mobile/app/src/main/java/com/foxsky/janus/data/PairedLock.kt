package com.foxsky.janus.data

import com.foxsky.janus.protocol.Hex
import com.foxsky.janus.protocol.InviteQr
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.session.LockCredentials

/**
 * Zamek zapamiętany w telefonie: nazwa dla użytkownika, rola i dane do komend.
 * [demo]: symulowany zamek z trybu demo, żyje tylko do zamknięcia aplikacji.
 */
class PairedLock(
    val name: String,
    val credentials: LockCredentials,
    val role: Role,
    val demo: Boolean = false,
) {
    val lockId: LockId get() = credentials.lockId

    /** Zaproszenie dla nowego użytkownika, z nazwą zamka przyciętą do limitu kodu QR. */
    fun inviteFor(userId: Int, role: Role): InviteQr =
        InviteQr(lockId, userId, role, credentials.lockPk, name.utf8Prefix(InviteQr.LOCK_NAME_MAX_LEN))

    /**
     * Jeden wiersz tekstu: wersja;lock_id;pk_L;user_id;rola;nazwa. Wszystko
     * w hex, więc średnik ani nowa linia w nazwie niczego nie zepsują.
     * Nic tu nie jest tajne, dlatego zwykły zapis w pamięci aplikacji wystarcza.
     */
    fun encode(): String = listOf(
        FORMAT,
        lockId.hex,
        Hex.encode(credentials.lockPk),
        credentials.userId.toString(),
        role.code.toString(),
        Hex.encode(name.toByteArray(Charsets.UTF_8)),
    ).joinToString(SEPARATOR)

    companion object {
        private const val FORMAT = "1"
        private const val SEPARATOR = ";"

        /** Zamek z zaproszenia zeskanowanego z ekranu administratora. */
        fun fromInvite(invite: InviteQr): PairedLock = PairedLock(
            name = invite.lockName.ifBlank { "Zamek" },
            credentials = LockCredentials(invite.lockId, invite.lockPk, invite.userId),
            role = invite.role,
        )

        /** @throws ProtocolException zepsuty albo nieznany wiersz */
        fun decode(line: String): PairedLock {
            val f = line.split(SEPARATOR)
            if (f.size != 6 || f[0] != FORMAT) throw ProtocolException("nieznany zapis zamka")
            val userId = f[3].toIntOrNull() ?: throw ProtocolException("user_id: ${f[3]}")
            val role = Role.fromCode(f[4].toIntOrNull() ?: throw ProtocolException("rola: ${f[4]}"))
            val name = String(Hex.decode(f[5]), Charsets.UTF_8)
            return PairedLock(name, LockCredentials(LockId(f[1]), Hex.decode(f[2]), userId), role)
        }
    }
}

/** Najdłuższy początek, który w UTF-8 mieści się w [maxBytes], bez cięcia znaku w połowie. */
internal fun String.utf8Prefix(maxBytes: Int): String {
    var bytes = 0
    var end = 0
    while (end < length) {
        val cp = codePointAt(end)
        val size = when {
            cp < 0x80 -> 1
            cp < 0x800 -> 2
            cp < 0x10000 -> 3
            else -> 4
        }
        if (bytes + size > maxBytes) break
        bytes += size
        end += Character.charCount(cp)
    }
    return substring(0, end)
}
