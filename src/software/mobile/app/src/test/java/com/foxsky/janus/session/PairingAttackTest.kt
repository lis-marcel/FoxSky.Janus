package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.Frame
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.PairConfirm
import com.foxsky.janus.protocol.PairReq
import com.foxsky.janus.protocol.PairResp
import com.foxsky.janus.protocol.PairResult
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.SetupQr
import com.foxsky.janus.protocol.SignedData
import com.foxsky.janus.transport.TransportException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Ataki na parowanie: napastnik w zasięgu radia, który nie zna kodu z naklejki. */
class PairingAttackTest {
    private val rig = LockRig().also { it.lock.openPairingWindow() }
    private val phoneKey = SoftwareEcKey.generate()
    private val attackerKey = SoftwareEcKey.generate()

    private fun pairThrough(setup: SetupQr = rig.lock.setupQr, edit: (Frame) -> Frame = { it }) =
        rig.withConnection { transport ->
            val mitm = Mitm(transport).also { it.editResponse = edit }
            Pairing(mitm, phoneKey).pairOwner(setup)
        }

    @Test
    fun wrongStickerStopsPhoneBeforeConfirm() {
        val wrong = SetupQr(rig.lock.setupQr.lockId, ByteArray(16) { 7 })
        expectThrows<UntrustedLockException> { pairThrough(wrong) }
        assertTrue(rig.lock.users.isEmpty())        // PAIR_CONFIRM nie został wysłany
    }

    @Test
    fun swappedLockKeyIsDetected() {
        // Napastnik udaje zamek: podsuwa swój pk_L i sam podpisuje wynik „OK”.
        // Bez kodu nie policzy tylko tag_L dla nowego transkryptu i to go zdradza.
        expectThrows<UntrustedLockException> {
            rig.withConnection { transport ->
                val mitm = Mitm(transport)
                var forgedT = ByteArray(0)
                mitm.editResponse = { frame ->
                    when (frame.type) {
                        MsgType.PAIR_RESP -> {
                            val fake = PairResp(attackerKey.publicKeyDer, PairResp.decode(frame.payload).nL, ByteArray(32))
                            forgedT = SignedData.transcript(PairReq.decode(mitm.requests.last().payload), fake)
                            Frame(MsgType.PAIR_RESP, fake.encode())
                        }
                        MsgType.PAIR_RESULT -> {
                            val sig = attackerKey.sign(SignedData.pairResult(forgedT, ResultCode.OK, 1))
                            Frame(MsgType.PAIR_RESULT, PairResult(ResultCode.OK, 1, sig).encode())
                        }
                        else -> frame
                    }
                }
                Pairing(mitm, phoneKey).pairOwner(rig.lock.setupQr)
            }
        }
        assertTrue(rig.lock.users.isEmpty())
    }

    @Test
    fun forgedFailureAfterRealSuccessIsDetected() {
        // Zamek zapisał właściciela, a napastnik zamienia wynik na AUTH_FAILED.
        // Gdyby telefon uwierzył, użytkownik nie wiedziałby, że zamek ma właściciela.
        expectThrows<UntrustedLockException> {
            pairThrough { frame ->
                if (frame.type != MsgType.PAIR_RESULT) return@pairThrough frame
                val forged = PairResult(ResultCode.AUTH_FAILED, 0, attackerKey.sign(frame.payload))
                Frame(MsgType.PAIR_RESULT, forged.encode())
            }
        }
        assertEquals(1, rig.lock.users.size)
    }

    @Test
    fun unsignedResultAfterConfirmIsRejected() {
        // Niepodpisany PAIRING_CLOSED wolno wysłać tylko na PAIR_REQ.
        expectThrows<UntrustedLockException> {
            pairThrough { frame ->
                if (frame.type != MsgType.PAIR_RESULT) return@pairThrough frame
                Frame(MsgType.PAIR_RESULT, PairResult(ResultCode.PAIRING_CLOSED, 0, ByteArray(0)).encode())
            }
        }
    }

    @Test
    fun lockAllowsOneConfirmPerRequest() {
        rig.withConnection { transport ->
            val req = PairReq(attackerKey.publicKeyDer, LockCrypto.nonce())
            transport.request(MsgType.PAIR_REQ, req.encode(), RESPONSE_TIMEOUT_MS, MsgType.PAIR_RESP)
            // Zgadywany tag_P: zamek odmawia podpisanym AUTH_FAILED...
            val guess = PairConfirm(LockCrypto.randomBytes(32), attackerKey.sign(byteArrayOf(0))).encode()
            val first = transport.request(MsgType.PAIR_CONFIRM, guess, RESPONSE_TIMEOUT_MS, MsgType.PAIR_RESULT)
            val result = PairResult.decode(first.payload)
            assertEquals(ResultCode.AUTH_FAILED, result.status)
            assertTrue(result.signed)
            // ...a druga próba bez nowego PAIR_REQ zrywa połączenie. Każda próba to więc
            // nowe n_L, a 128-bitowego kodu i tak nie da się zgadnąć w 60-sekundowym oknie.
            expectThrows<TransportException> {
                transport.request(MsgType.PAIR_CONFIRM, guess, RESPONSE_TIMEOUT_MS, MsgType.PAIR_RESULT)
            }
        }
        assertTrue(rig.lock.users.isEmpty())
    }
}
