package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.protocol.Frame
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.PairConfirm
import com.foxsky.janus.protocol.PairReq
import com.foxsky.janus.protocol.PairResp
import com.foxsky.janus.protocol.PairResult
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.protocol.SignedData

/**
 * Parowanie właściciela po stronie symulowanego zamka (auth_pair_begin
 * i auth_pair_finish z auth.c). Okno parowania zna FakeLock, tak jak core.
 */
internal class FakeLockPairing(
    private val auth: FakeLockAuth,
    private val lockKey: PhoneKey,
    private val code: ByteArray,
) {
    /** Rozpoczęte parowanie: PAIR_REQ w oknie i n_L, czekamy na PAIR_CONFIRM. */
    private var req: PairReq? = null
    private var nL = ByteArray(Proto.NONCE_LEN)

    fun reset() {
        req = null
    }

    /** PAIR_REQ → PAIR_RESP albo niepodpisany PAIR_RESULT z PAIRING_CLOSED. */
    fun begin(payload: ByteArray, windowOpen: Boolean): Frame {
        val request = PairReq.decode(payload)
        req = null                          // każdy PAIR_REQ zaczyna od zera
        if (!windowOpen || !auth.usersEmpty()) {
            // Bez podpisu: telefon nie ma jeszcze zaufanego pk_L (protocol.md).
            return Frame(MsgType.PAIR_RESULT, PairResult(ResultCode.PAIRING_CLOSED, 0, ByteArray(0)).encode())
        }
        if (!LockCrypto.isP256PublicKey(request.pkP)) throw ProtocolException("PAIR_REQ: zły klucz")
        nL = LockCrypto.nonce()
        val tagL = LockCrypto.hmac(code, SignedData.tagL(transcript(request)))
        req = request
        return Frame(MsgType.PAIR_RESP, PairResp(auth.lockPk, nL, tagL).encode())
    }

    /**
     * PAIR_CONFIRM → podpisany PAIR_RESULT i jego status (FakeLock zamyka
     * nim okno). null: PAIR_CONFIRM bez PAIR_REQ, zamek zrywa połączenie.
     */
    fun finish(payload: ByteArray): Pair<Frame, ResultCode>? {
        val request = req ?: return null
        val confirm = PairConfirm.decode(payload)
        req = null                          // jedna próba na PAIR_REQ
        val t = transcript(request)
        // Porównanie w stałym czasie, jak mbedtls_ct_memcmp w auth.c.
        val tagOk = LockCrypto.constantTimeEquals(LockCrypto.hmac(code, SignedData.tagP(t)), confirm.tagP)
        val sigOk = LockCrypto.verify(request.pkP, SignedData.pairConfirm(t), confirm.sigP)

        var userId = 0
        val status = when {
            !tagOk || !sigOk -> ResultCode.AUTH_FAILED
            !auth.usersEmpty() -> ResultCode.PAIRING_CLOSED     // drugi OWNER złamałby zasady
            else -> {
                // OWNER bez nazwy: PAIR_REQ jej nie przenosi.
                val (added, id) = auth.userAdd(FakeLockAuth.UserSlot(request.pkP, Role.OWNER, ""))
                if (added == ResultCode.OK) userId = id
                added
            }
        }
        // T w podpisie wiąże wynik z tym parowaniem: nagranego wyniku nie da się podsunąć później.
        val sig = lockKey.sign(SignedData.pairResult(t, status, userId))
        return Frame(MsgType.PAIR_RESULT, PairResult(status, userId, sig).encode()) to status
    }

    /** T = pk_P ‖ n_P ‖ pk_L ‖ n_L. tag_L nie wchodzi do T, więc na jego miejscu mogą być zera. */
    private fun transcript(request: PairReq): ByteArray =
        SignedData.transcript(request, PairResp(auth.lockPk, nL, ByteArray(Proto.TAG_LEN)))
}
