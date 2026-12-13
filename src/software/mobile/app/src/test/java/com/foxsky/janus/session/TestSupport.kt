package com.foxsky.janus.session

import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.AddUserArgs
import com.foxsky.janus.protocol.Frame
import com.foxsky.janus.protocol.FrameCodec
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.transport.FakeLockTransport
import com.foxsky.janus.transport.LockTransport
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals

/*
 * Wspólne dla testów sesji: symulowany zamek z ręcznym zegarem, telefony
 * z kluczami programowymi i „napastnik w środku” podmieniający ramki.
 */

/** Telefon: klucz i to, co zapamiętał o zamku. */
internal class Phone(val key: PhoneKey, val credentials: LockCredentials)

internal class LockRig {
    /** Zegar zamka w ms; testy przesuwają go zamiast czekać. */
    var now = 1_000_000L
    val lock = FakeLock(clock = { now })

    fun connect(): FakeLockTransport = FakeLockTransport.connect(lock)

    /** Właściciel sparowany przez okno X2, jak przy pierwszym montażu. */
    fun pairOwner(key: PhoneKey = SoftwareEcKey.generate()): Phone {
        lock.openPairingWindow()
        val outcome = withConnection { Pairing(it, key).pairOwner(lock.setupQr) }
        return Phone(key, (outcome as PairingOutcome.Paired).credentials)
    }

    /** Nowy telefon dodany przez [admin]; dane jak z kodu zaproszenia. */
    fun addMember(admin: Phone, role: Role, name: String = ""): Phone {
        val key = SoftwareEcKey.generate()
        val res = session(admin) { addUser(AddUserArgs(key.publicKeyDer, role, name)) }
        assertEquals(ResultCode.OK, res.result)
        return Phone(key, LockCredentials(admin.credentials.lockId, admin.credentials.lockPk, res.addedUserId!!))
    }

    /** Jedno połączenie z sesją telefonu; zamyka je także po wyjątku. */
    fun <T> session(phone: Phone, block: suspend LockSession.() -> T): T =
        withConnection { LockSession(it, phone.key, phone.credentials).block() }

    fun <T> withConnection(block: suspend (LockTransport) -> T): T = runBlocking {
        val transport = connect()
        try {
            block(transport)
        } finally {
            transport.close()
        }
    }
}

/**
 * assertThrows, w którym blok może wołać funkcje suspend: lambda funkcji
 * inline wykonuje się w kontekście wołającego.
 */
internal inline fun <reified E : Throwable> expectThrows(block: () -> Unit): E {
    try {
        block()
    } catch (e: Throwable) {
        if (e is E) return e
        throw e
    }
    throw AssertionError("oczekiwano ${E::class.java.simpleName}")
}

/**
 * Napastnik między telefonem a zamkiem: widzi i może podmienić każdą ramkę,
 * bo BLE nie jest szyfrowane (protocol.md, „Transport”).
 */
internal class Mitm(private val inner: LockTransport) : LockTransport {
    val requests = mutableListOf<Frame>()
    val responses = mutableListOf<Frame>()
    var editRequest: (Frame) -> Frame = { it }
    var editResponse: (Frame) -> Frame = { it }

    override suspend fun exchange(frame: ByteArray, timeoutMs: Long): ByteArray {
        val request = editRequest(FrameCodec.decode(frame)).also { requests += it }
        val raw = inner.exchange(FrameCodec.encode(request.type, request.payload), timeoutMs)
        val response = editResponse(FrameCodec.decode(raw)).also { responses += it }
        return FrameCodec.encode(response.type, response.payload)
    }

    override suspend fun close() = inner.close()
}
