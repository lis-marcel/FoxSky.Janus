package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.CommandCode
import com.foxsky.janus.protocol.CommandMsg
import com.foxsky.janus.protocol.Frame
import com.foxsky.janus.protocol.LockState
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.ResultMsg
import com.foxsky.janus.transport.FakeLockTransport
import com.foxsky.janus.transport.TransportException
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Ataki na komendy: powtórki nagranych ramek, podrobione odpowiedzi, zgadywanie podpisu. */
class SessionAttackTest {
    private val rig = LockRig()
    private val owner = rig.pairOwner()
    private val stranger = Phone(SoftwareEcKey.generate(), owner.credentials)   // podszywa się pod user_id 1

    @Test
    fun responseSignedByAnotherLockIsRejected() {
        val wrongPk = LockCredentials(owner.credentials.lockId, FakeLock().lockPk, 1)
        rig.withConnection { transport ->
            expectThrows<UntrustedLockException> { LockSession(transport, owner.key, wrongPk).getStatus() }
            // Po błędzie sesja się rozłącza: kolejna ramka już nie pójdzie.
            expectThrows<TransportException> { LockSession(transport, owner.key, owner.credentials).getStatus() }
        }
    }

    @Test
    fun recordedResultCannotBeReplayed() {
        // Napastnik nagrywa „zamknięte, OK” i odtwarza je przy następnym LOCK,
        // żeby telefon pokazał zamknięcie, którego nie było.
        rig.withConnection { transport ->
            val mitm = Mitm(transport)
            val session = LockSession(mitm, owner.key, owner.credentials)
            assertEquals(ResultCode.OK, session.lock().result)
            val recorded = mitm.responses.last()
            mitm.editResponse = { if (it.type == MsgType.RESULT) recorded else it }
            expectThrows<UntrustedLockException> { session.lock() }
        }
    }

    @Test
    fun recordedCommandCannotBeReplayed() {
        val recorded: List<Frame> = rig.withConnection { transport ->
            val mitm = Mitm(transport)
            LockSession(mitm, owner.key, owner.credentials).unlock()
            mitm.requests.toList()                  // HELLO i COMMAND z UNLOCK
        }
        rig.lock.lockState = LockState.LOCKED       // ktoś zamknął przyciskiem
        val (hello, command) = recorded
        val results = rig.withConnection { transport ->
            transport.request(hello.type, hello.payload, RESPONSE_TIMEOUT_MS, MsgType.CHALLENGE)
            List(2) {
                val reply = transport.request(command.type, command.payload, RESPONSE_TIMEOUT_MS, MsgType.RESULT)
                ResultMsg.decode(reply.payload).result
            }
        }
        // Nowy n_L, a podpis jest pod starym; drugi raz n_L jest już zużyty.
        assertEquals(listOf(ResultCode.AUTH_FAILED, ResultCode.EXPIRED), results)
        assertEquals(LockState.LOCKED, rig.lock.lockState)
    }

    @Test
    fun unknownUserAndBadSignatureLookTheSame() {
        val unknownId = Phone(owner.key, LockCredentials(owner.credentials.lockId, owner.credentials.lockPk, 5))
        for (phone in listOf(stranger, unknownId)) {
            val res = rig.session(phone) { unlock() }
            assertEquals(ResultCode.AUTH_FAILED, res.result)
            assertNull(res.status)                  // bez poprawnego podpisu zamek nie zdradza stanu
        }
        assertEquals(LockState.LOCKED, rig.lock.lockState)
    }

    @Test
    fun lockoutDoublesUntilGoodSignature() {
        fun fail5() = repeat(5) { assertEquals(ResultCode.AUTH_FAILED, rig.session(stranger) { getStatus() }.result) }
        fun ownerResult() = rig.session(owner) { getStatus() }.result

        fail5()
        assertEquals(ResultCode.LOCKED_OUT, ownerResult())     // blokada jest globalna
        rig.now += 2_000
        fail5()                                                // druga z rzędu: 4 s
        rig.now += 2_000
        assertEquals(ResultCode.LOCKED_OUT, ownerResult())
        rig.now += 2_000
        assertEquals(ResultCode.OK, ownerResult())             // poprawny podpis zeruje k
        fail5()
        rig.now += 2_000
        assertEquals(ResultCode.OK, ownerResult())             // znowu 2 s, a nie 8 s
    }

    @Test
    fun nonceExpiresAfter5Seconds() {
        fun unlockAfter(delayMs: Long) = rig.withConnection { transport ->
            val mitm = Mitm(transport)
            mitm.editRequest = { if (it.type == MsgType.COMMAND) rig.now += delayMs; it }
            LockSession(mitm, owner.key, owner.credentials).unlock()
        }
        val late = unlockAfter(5_001)
        assertEquals(ResultCode.EXPIRED, late.result)
        assertNull(late.status)
        assertEquals(LockState.LOCKED, rig.lock.lockState)
        assertEquals(ResultCode.OK, unlockAfter(5_000).result)
    }

    @Test
    fun protocolViolationsDropConnection() {
        val command = CommandMsg(CommandCode.UNLOCK.code, ByteArray(0), owner.key.sign(byteArrayOf(1))).encode()
        rig.withConnection { transport ->           // COMMAND bez HELLO
            expectThrows<TransportException> { transport.request(MsgType.COMMAND, command, RESPONSE_TIMEOUT_MS) }
        }
        rig.withConnection { transport ->           // typ, który wysyła tylko zamek
            expectThrows<TransportException> { transport.request(MsgType.CHALLENGE, LockCrypto.nonce(), RESPONSE_TIMEOUT_MS) }
        }
        rig.withConnection { expectThrows<TransportException> { rig.connect() } }   // drugie połączenie
    }

    @Test
    fun silentLockEndsConnection() = runBlocking {
        val transport = FakeLockTransport.connect(rig.lock, delayMs = RESPONSE_TIMEOUT_MS + 500)
        expectThrows<TransportException> { LockSession(transport, owner.key, owner.credentials).getStatus() }
        assertTrue(rig.lock.connect())              // telefon się rozłączył, zamek znowu wolny
    }
}
