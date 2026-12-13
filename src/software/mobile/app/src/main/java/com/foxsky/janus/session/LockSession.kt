package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.protocol.AddUserArgs
import com.foxsky.janus.protocol.AddUserData
import com.foxsky.janus.protocol.Challenge
import com.foxsky.janus.protocol.CommandCode
import com.foxsky.janus.protocol.CommandMsg
import com.foxsky.janus.protocol.Hello
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.LockStatus
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.protocol.RemoveUserArgs
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.ResultMsg
import com.foxsky.janus.protocol.SignedData
import com.foxsky.janus.protocol.UserEntry
import com.foxsky.janus.protocol.UserListData
import com.foxsky.janus.transport.LockTransport
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/**
 * Co telefon musi pamiętać o zamku, żeby wysyłać komendy: `lock_id` (wchodzi
 * do podpisu komendy), `pk_L` (sprawdza odpowiedzi) i swój `user_id` (HELLO).
 * Żadne z nich nie jest tajne; tajny jest tylko klucz prywatny telefonu.
 */
class LockCredentials(val lockId: LockId, lockPk: ByteArray, val userId: Int) {
    val lockPk: ByteArray = lockPk.copyOf()

    init {
        if (!LockCrypto.isP256PublicKey(lockPk)) throw ProtocolException("pk_L nie jest kluczem P-256")
        if (userId !in 1..Proto.MAX_USERS) throw ProtocolException("user_id $userId poza zakresem 1–${Proto.MAX_USERS}")
    }
}

/** Odpowiedź zamka z poprawnym podpisem `sig_L`. */
class CommandResult(
    val result: ResultCode,
    /** null przy AUTH_FAILED, EXPIRED i LOCKED_OUT: zamek nie zdradza wtedy stanu. */
    val status: LockStatus?,
    /** Nadany numer, tylko przy ADD_USER z OK. */
    val addedUserId: Int? = null,
    /** Lista bez kluczy, tylko przy LIST_USERS z OK. */
    val users: List<UserEntry>? = null,
)

/**
 * Komendy do jednego zamka w ramach jednego połączenia. Każda komenda to
 * HELLO → CHALLENGE → COMMAND → RESULT z nowymi nonce'ami (protocol.md, „Sesja”).
 *
 * Po każdym wyjątku połączenie jest zamknięte, a ekran łączy się od nowa.
 * Wyjątki: UntrustedLockException (zły podpis zamka), ProtocolException,
 * TransportException.
 */
class LockSession(
    private val transport: LockTransport,
    private val key: PhoneKey,
    private val credentials: LockCredentials,
) {
    // Protokół nie pozwala wysłać ramki przed odpowiedzią na poprzednią,
    // więc dwa przyciski naciśnięte szybko po sobie czekają na swoją kolej.
    private val mutex = Mutex()

    suspend fun getStatus(): CommandResult = execute(CommandCode.GET_STATUS.code)
    suspend fun lock(): CommandResult = execute(CommandCode.LOCK.code)
    suspend fun unlock(): CommandResult = execute(CommandCode.UNLOCK.code)
    suspend fun addUser(user: AddUserArgs): CommandResult = execute(CommandCode.ADD_USER.code, user.encode())
    suspend fun removeUser(userId: Int): CommandResult =
        execute(CommandCode.REMOVE_USER.code, RemoveUserArgs.encode(userId))
    suspend fun listUsers(): CommandResult = execute(CommandCode.LIST_USERS.code)

    /** Dowolna komenda; `cmd` jako liczba, żeby testy mogły wysłać także nieznaną. */
    suspend fun execute(cmd: Int, args: ByteArray = ByteArray(0)): CommandResult = mutex.withLock {
        transport.closeOnError {
            val nP = LockCrypto.nonce()
            val challenge = transport.request(
                MsgType.HELLO, Hello(credentials.userId, nP).encode(), RESPONSE_TIMEOUT_MS, MsgType.CHALLENGE,
            )
            val nL = Challenge.decode(challenge.payload).nL
            val sigP = key.sign(SignedData.command(credentials.lockId, nP, nL, cmd, args))
            val motion = cmd == CommandCode.LOCK.code || cmd == CommandCode.UNLOCK.code
            val reply = transport.request(
                MsgType.COMMAND, CommandMsg(cmd, args, sigP).encode(),
                if (motion) MOTION_TIMEOUT_MS else RESPONSE_TIMEOUT_MS, MsgType.RESULT,
            )
            val res = ResultMsg.decode(reply.payload)
            // n_P i n_L w podpisie wiążą odpowiedź z tym HELLO, a pk_L z tym
            // zamkiem: nagranego RESULT z innej sesji ani innego zamka nie da się podsunąć.
            val signed = SignedData.result(nP, nL, cmd, res.result, res.status, res.data)
            if (!LockCrypto.verify(credentials.lockPk, signed, res.sigL)) {
                throw UntrustedLockException("RESULT bez poprawnego podpisu zamka")
            }
            toResult(cmd, res)
        }
    }

    /** Podpis już sprawdzony; tu tylko zgodność treści z protocol.md („RESULT”). */
    private fun toResult(cmd: Int, res: ResultMsg): CommandResult {
        val ok = res.result == ResultCode.OK
        val withData = ok && (cmd == CommandCode.ADD_USER.code || cmd == CommandCode.LIST_USERS.code)
        if (!withData && res.data.isNotEmpty()) throw ProtocolException("niespodziewane data przy ${res.result}")
        return CommandResult(
            result = res.result,
            status = if (res.result in UNVERIFIED_RESULTS) null else res.lockStatus,
            addedUserId = if (withData && cmd == CommandCode.ADD_USER.code) AddUserData.decode(res.data) else null,
            users = if (withData && cmd == CommandCode.LIST_USERS.code) UserListData.decode(res.data) else null,
        )
    }
}
