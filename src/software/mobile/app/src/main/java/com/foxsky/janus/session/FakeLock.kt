package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.AddUserArgs
import com.foxsky.janus.protocol.AddUserData
import com.foxsky.janus.protocol.CommandCode
import com.foxsky.janus.protocol.DoorState
import com.foxsky.janus.protocol.Frame
import com.foxsky.janus.protocol.FrameCodec
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.LockState
import com.foxsky.janus.protocol.LockStatus
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.protocol.RemoveUserArgs
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.SetupQr
import com.foxsky.janus.protocol.UserEntry
import com.foxsky.janus.protocol.UserListData

/**
 * Symulowany zamek: logika firmware'u w pamięci, bez BLE i bez napędu.
 * auth.c odtwarza FakeLockAuth z FakeLockPairing, a ta klasa to, co core robi
 * z ramką (BUSY, LOW_BATTERY, ruch, zamknięcie okna po parowaniu). Do testów
 * protokołu na PC i do trybu demo aplikacji bez płytki.
 *
 * Stan czujników (pozycję gałki, baterię, trwający ruch) testy ustawiają
 * wprost, a ruch kończy się od razu. Zegar jest parametrem, żeby testy
 * mogły „przewinąć” 5 s ważności n_L albo czas blokady bez czekania.
 */
class FakeLock(
    private val clock: () -> Long = System::currentTimeMillis,
    lockKey: PhoneKey = SoftwareEcKey.generate(),
    lockId: LockId = LockId.of(LockCrypto.randomBytes(Proto.LOCK_ID_LEN)),
    code: ByteArray = LockCrypto.randomBytes(Proto.CODE_LEN),
) {
    private val auth = FakeLockAuth(clock, lockKey, lockId)
    private val pairing = FakeLockPairing(auth, lockKey, code)

    /** Treść naklejki z wnętrza obudowy. */
    val setupQr = SetupQr(lockId, code.copyOf())
    val lockPk: ByteArray get() = auth.lockPk.copyOf()

    var lockState = LockState.LOCKED        // pozycja gałki z potencjometru
    var batteryPercent = 80
    var charging = false
    var lowBattery = false                  // ogniwo poniżej 3,3 V: odmowa ruchu
    var busy = false                        // trwa ruch, np. z przycisku na zamku
    var motionFails = false                 // ruch nie dojedzie do celu (zablokowanie)

    private var pairingUntil = Long.MIN_VALUE
    private var connected = false

    /** Lista w zamku, do sprawdzania w testach i podglądu w trybie demo. */
    @get:Synchronized
    val users: List<UserEntry> get() = UserListData.decode(auth.userList())

    /** Przytrzymanie X2 przez 3 s. Przy niepustej liście core odmawia okna (czerwona dioda). */
    @Synchronized
    fun openPairingWindow(): Boolean {
        if (!auth.usersEmpty()) return false
        pairingUntil = clock() + PAIRING_WINDOW_MS
        return true
    }

    /** Oba przyciski przez 10 s: pusta lista, klucz zamka i kod zostają. */
    @Synchronized
    fun resetUsers() = auth.usersClear()

    /** Zamek przyjmuje jedno połączenie naraz; false, gdy już jest połączony. */
    @Synchronized
    fun connect(): Boolean {
        if (connected) return false
        connected = true
        resetSession()
        return true
    }

    @Synchronized
    fun disconnect() {
        connected = false
        resetSession()
    }

    /**
     * Ramka telefonu → ramka odpowiedzi. null: ramka niezgodna z protokołem,
     * zamek zrywa połączenie bez odpowiedzi (protocol.md, „Transport”).
     */
    @Synchronized
    fun receive(frame: ByteArray): ByteArray? {
        if (!connected) return null
        val reply = try {
            dispatch(FrameCodec.decode(frame))
        } catch (e: ProtocolException) {
            null
        }
        if (reply == null) disconnect()
        return reply?.let { FrameCodec.encode(it.type, it.payload) }
    }

    private fun resetSession() {
        auth.sessionReset()
        pairing.reset()
    }

    private fun dispatch(frame: Frame): Frame? = when (frame.type) {
        MsgType.PAIR_REQ -> pairing.begin(frame.payload, clock() < pairingUntil)
        MsgType.PAIR_CONFIRM -> pairing.finish(frame.payload)?.let { (reply, status) ->
            if (status == ResultCode.OK) pairingUntil = Long.MIN_VALUE    // core zamyka okno
            reply
        }
        MsgType.HELLO -> Frame(MsgType.CHALLENGE, auth.hello(frame.payload))
        MsgType.COMMAND -> command(frame.payload)
        else -> null                        // typ, który wysyła zamek, a nie telefon
    }

    /** auth rozstrzyga, czy wolno; czy da się teraz (BUSY, LOW_BATTERY), ustala core. */
    private fun command(payload: ByteArray): Frame? {
        val checked = auth.commandCheck(payload) ?: return null
        val motion = checked.cmd == CommandCode.LOCK.code || checked.cmd == CommandCode.UNLOCK.code
        var data = ByteArray(0)
        val result = when {
            checked.result != ResultCode.OK -> checked.result
            busy -> ResultCode.BUSY
            motion && lowBattery -> ResultCode.LOW_BATTERY
            else -> execute(checked).also { data = it.second }.first
        }
        // Przy BUSY pozycja jest w ruchu, więc lock = UNKNOWN (protocol.md, „Kody wyniku”).
        val lock = if (result == ResultCode.BUSY) LockState.UNKNOWN else lockState
        // door: kontaktron jeszcze nieobsługiwany, więc UNKNOWN, jak w firmware.
        val status = LockStatus(lock, DoorState.UNKNOWN, batteryPercent, charging).encode()
        return Frame(MsgType.RESULT, auth.resultBuild(result, status, data))
    }

    private fun execute(checked: FakeLockAuth.Checked): Pair<ResultCode, ByteArray> {
        val none = ByteArray(0)
        return when (CommandCode.fromCode(checked.cmd)) {
            CommandCode.LOCK -> move(LockState.LOCKED) to none
            CommandCode.UNLOCK -> move(LockState.UNLOCKED) to none
            CommandCode.ADD_USER -> {
                val user = AddUserArgs.decode(checked.args)     // auth już je sprawdził
                val (result, userId) = auth.userAdd(FakeLockAuth.UserSlot(user.pk, user.role, user.name))
                result to if (result == ResultCode.OK) AddUserData.encode(userId) else none
            }
            CommandCode.REMOVE_USER -> auth.userRemove(RemoveUserArgs.decode(checked.args)) to none
            CommandCode.LIST_USERS -> ResultCode.OK to auth.userList()
            else -> ResultCode.OK to none   // GET_STATUS
        }
    }

    private fun move(target: LockState): ResultCode {
        if (motionFails || lockState == LockState.FAULT) {
            // FAULT: pozycji nie da się zmierzyć, więc zamek nie rusza i FAULT zostaje.
            if (lockState != LockState.FAULT) lockState = LockState.JAMMED
            return ResultCode.MOTION_FAILED
        }
        lockState = target
        return ResultCode.OK
    }

    private companion object {
        const val PAIRING_WINDOW_MS = 60_000L   // protocol.md: 60 s po przytrzymaniu X2
    }
}
