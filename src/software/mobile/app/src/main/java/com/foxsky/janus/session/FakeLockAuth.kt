package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.protocol.AddUserArgs
import com.foxsky.janus.protocol.Challenge
import com.foxsky.janus.protocol.CommandCode
import com.foxsky.janus.protocol.CommandMsg
import com.foxsky.janus.protocol.Hello
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.ResultMsg
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.protocol.SignedData
import com.foxsky.janus.protocol.UserEntry
import com.foxsky.janus.protocol.UserListData
import com.foxsky.janus.protocol.u8

/**
 * auth.c symulowanego zamka: lista użytkowników, nonce, blokada po błędach,
 * role i podpis RESULT. Funkcje odpowiadają tym z auth.h i sprawdzają warunki
 * w tej samej kolejności, więc inne zachowanie FakeLock i płytki to błąd po
 * jednej ze stron. Parowanie jest w FakeLockPairing.
 *
 * Wyjątek ProtocolException i wynik null znaczą to samo co ESP_ERR_INVALID_SIZE
 * i ESP_ERR_INVALID_STATE w auth.c: zamek zrywa połączenie bez odpowiedzi.
 */
internal class FakeLockAuth(
    private val clock: () -> Long,
    private val lockKey: PhoneKey,
    val lockId: LockId,
) {
    class UserSlot(val pk: ByteArray, val role: Role, val name: String)

    /** Komenda po sprawdzeniu. result = OK znaczy, że wolno ją wykonać. */
    class Checked(val result: ResultCode, val cmd: Int, val args: ByteArray = ByteArray(0))

    val lockPk: ByteArray = lockKey.publicKeyDer

    /** Indeks = user_id - 1, bo user_id 0 znaczy „brak użytkownika”. */
    private val users = arrayOfNulls<UserSlot>(Proto.MAX_USERS)

    // Sesja jednego połączenia (protocol.md, „Sesja”).
    private var active = false              // w tym połączeniu był już HELLO
    private var nonceUsed = false
    private var nonceDeadline = 0L
    private var sessionUserId = 0           // z HELLO, jeszcze niesprawdzony
    private var sessionCmd = 0              // z ostatniego COMMAND, do podpisu RESULT
    private var nP = ByteArray(Proto.NONCE_LEN)
    private var nL = ByteArray(Proto.NONCE_LEN)

    // Blokada tylko w pamięci, jak w RAM zamka: restart ją kasuje.
    private var failCount = 0
    private var lockoutK = 0
    private var lockoutUntil = Long.MIN_VALUE

    fun usersEmpty(): Boolean = users.all { it == null }

    fun usersClear() = users.fill(null)

    fun sessionReset() {
        active = false
        nonceUsed = false
    }

    /** HELLO → treść CHALLENGE. Nie sprawdza user_id ani blokady: odpowiedź jest zawsze taka sama. */
    fun hello(payload: ByteArray): ByteArray {
        val hello = Hello.decode(payload)
        active = true
        nonceUsed = false
        sessionUserId = hello.userId
        nP = hello.nP
        nL = LockCrypto.nonce()
        nonceDeadline = clock() + NONCE_TTL_MS
        return Challenge(nL).encode()
    }

    /** COMMAND. Kolejność z protocol.md od LOCKED_OUT do FORBIDDEN (cel); null = COMMAND bez HELLO. */
    fun commandCheck(payload: ByteArray): Checked? {
        val msg = CommandMsg.decode(payload)
        if (!active) return null
        sessionCmd = msg.cmd
        val now = clock()
        // n_L zużywa każda komenda, także odrzucona: powtórka dostanie EXPIRED.
        val fresh = !nonceUsed && now <= nonceDeadline
        nonceUsed = true

        if (now < lockoutUntil) return Checked(ResultCode.LOCKED_OUT, msg.cmd)
        if (!fresh) return Checked(ResultCode.EXPIRED, msg.cmd)
        val user = users.getOrNull(sessionUserId - 1)
        // Nieznany user_id: weryfikacja na kluczu zamka (zastępczym), żeby
        // po czasie odpowiedzi nie dało się poznać, kto jest na liście.
        val signed = SignedData.command(lockId, nP, nL, msg.cmd, msg.args)
        val sigOk = LockCrypto.verify(user?.pk ?: lockPk, signed, msg.sigP)
        if (user == null || !sigOk) {
            failureRegister(now)
            return Checked(ResultCode.AUTH_FAILED, msg.cmd)
        }
        failCount = 0
        lockoutK = 0
        return Checked(authorize(user.role, msg.cmd, msg.args), msg.cmd, msg.args)
    }

    private fun failureRegister(now: Long) {
        if (++failCount < LOCKOUT_AFTER) return
        // W trakcie blokady podpisów nie sprawdzamy, więc zerowanie teraz to to
        // samo co „po końcu blokady licznik liczy od zera”.
        failCount = 0
        if (lockoutK < LOCKOUT_K_MAX) lockoutK++
        lockoutUntil = now + (1000L shl lockoutK)
    }

    /** BAD_REQUEST (komenda) → FORBIDDEN (komenda) → BAD_REQUEST (args) → FORBIDDEN (cel). */
    private fun authorize(role: Role, cmd: Int, args: ByteArray): ResultCode {
        val code = CommandCode.fromCode(cmd) ?: return ResultCode.BAD_REQUEST
        when (code) {
            CommandCode.GET_STATUS, CommandCode.LOCK, CommandCode.UNLOCK ->
                return if (args.isEmpty()) ResultCode.OK else ResultCode.BAD_REQUEST
            else -> if (role == Role.USER) return ResultCode.FORBIDDEN
        }
        return when (code) {
            CommandCode.ADD_USER -> {
                // auth.c nie sprawdza UTF-8 nazwy, a AddUserArgs tak; poza tym kolejność ta sama.
                val add = try { AddUserArgs.decode(args) } catch (e: ProtocolException) { return ResultCode.BAD_REQUEST }
                when {
                    add.role == Role.OWNER || !LockCrypto.isP256PublicKey(add.pk) -> ResultCode.BAD_REQUEST
                    canManage(role, add.role) -> ResultCode.OK
                    else -> ResultCode.FORBIDDEN
                }
            }
            CommandCode.REMOVE_USER -> {
                if (args.size != 1) return ResultCode.BAD_REQUEST
                // Puste miejsce nie ma celu do sprawdzenia: NO_SUCH_USER da wykonanie.
                val target = users.getOrNull(args[0].u8() - 1)?.role
                if (target == null || canManage(role, target)) ResultCode.OK else ResultCode.FORBIDDEN
            }
            else -> if (args.isEmpty()) ResultCode.OK else ResultCode.BAD_REQUEST     // LIST_USERS
        }
    }

    /** OWNER-a nie może dodać ani usunąć nikt: powstaje z parowania, znika z resetem. */
    private fun canManage(actor: Role, target: Role): Boolean = when (actor) {
        Role.OWNER -> target != Role.OWNER
        Role.ADMIN -> target == Role.USER
        Role.USER -> false
    }

    /** Najpierw cała lista: znany klucz to USER_EXISTS także przy pełnej liście. */
    fun userAdd(slot: UserSlot): Pair<ResultCode, Int> {
        if (users.any { it != null && it.pk.contentEquals(slot.pk) }) return ResultCode.USER_EXISTS to 0
        val free = users.indexOfFirst { it == null }       // najniższy wolny numer
        if (free < 0) return ResultCode.USERS_FULL to 0
        users[free] = slot
        return ResultCode.OK to free + 1
    }

    fun userRemove(userId: Int): ResultCode {
        val slot = users.getOrNull(userId - 1) ?: return ResultCode.NO_SUCH_USER
        // Druga linia obrony reguły „lista niepusta ⇔ jest OWNER”, jak w auth.c.
        if (slot.role == Role.OWNER) return ResultCode.FORBIDDEN
        users[userId - 1] = null
        return ResultCode.OK
    }

    fun userList(): ByteArray = UserListData.encode(
        users.mapIndexedNotNull { i, u -> u?.let { UserEntry(i + 1, it.role, it.name) } },
    )

    /** RESULT na ostatni COMMAND. Zera w status i puste data pilnuje to jedno miejsce. */
    fun resultBuild(result: ResultCode, status: ByteArray, data: ByteArray): ByteArray {
        check(active && nonceUsed) { "RESULT bez COMMAND" }
        val st = if (result in UNVERIFIED_RESULTS) ByteArray(Proto.STATUS_LEN) else status
        val d = if (result == ResultCode.OK) data else ByteArray(0)
        val sig = lockKey.sign(SignedData.result(nP, nL, sessionCmd, result, st, d))
        return ResultMsg(result, st, d, sig).encode()
    }

    private companion object {
        const val NONCE_TTL_MS = 5_000L     // protocol.md: n_L wygasa po 5 s
        const val LOCKOUT_AFTER = 5         // tyle błędnych podpisów z rzędu włącza blokadę
        const val LOCKOUT_K_MAX = 8         // najdłuższa blokada: 2^8 s = 256 s
    }
}
