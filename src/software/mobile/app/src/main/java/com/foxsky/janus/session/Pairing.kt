package com.foxsky.janus.session

import com.foxsky.janus.crypto.LockCrypto
import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.PairConfirm
import com.foxsky.janus.protocol.PairReq
import com.foxsky.janus.protocol.PairResp
import com.foxsky.janus.protocol.PairResult
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.SetupQr
import com.foxsky.janus.protocol.SignedData
import com.foxsky.janus.transport.LockTransport

/** Wynik parowania właściciela (protocol.md, „Parowanie właściciela”). */
sealed interface PairingOutcome {
    /** Telefon jest właścicielem (user_id 1). Te dane aplikacja zapisuje na stałe. */
    class Paired(val credentials: LockCredentials) : PairingOutcome

    /**
     * Niepodpisana odmowa na PAIR_REQ: okno parowania zamknięte albo zamek ma
     * już właściciela. Napastnik może ją podrobić, ale niczego tym nie zyska:
     * odpowiedź nic w zamku nie zmienia, a użytkownik po prostu spróbuje znowu.
     */
    data object WindowClosed : PairingOutcome

    /** Podpisana odmowa po PAIR_CONFIRM: AUTH_FAILED, PAIRING_CLOSED albo INTERNAL_ERROR. */
    class Rejected(val status: ResultCode) : PairingOutcome
}

/**
 * Parowanie z punktu widzenia telefonu. Kod z naklejki uwierzytelnia obie
 * strony: tag_L dowodzi telefonowi, że zamek zna kod (więc pk_L jest
 * prawdziwy), a tag_P dowodzi tego samego zamkowi. Kodu nie wysyłamy.
 */
class Pairing(private val transport: LockTransport, private val key: PhoneKey) {

    /**
     * @throws UntrustedLockException zły tag_L albo podpis PAIR_RESULT
     * @throws ProtocolException odpowiedź niezgodna z protocol.md
     * @throws com.foxsky.janus.transport.TransportException zerwane połączenie
     */
    suspend fun pairOwner(setup: SetupQr): PairingOutcome = transport.closeOnError {
        val req = PairReq(key.publicKeyDer, LockCrypto.nonce())
        val first = transport.request(
            MsgType.PAIR_REQ, req.encode(), RESPONSE_TIMEOUT_MS, MsgType.PAIR_RESP, MsgType.PAIR_RESULT,
        )
        if (first.type == MsgType.PAIR_RESULT) {
            val closed = PairResult.decode(first.payload)
            // Jedyna niepodpisana odpowiedź w protokole, więc tylko w dokładnie tej postaci.
            if (closed.status != ResultCode.PAIRING_CLOSED || closed.userId != 0 || closed.signed) {
                throw ProtocolException("na PAIR_REQ dozwolony jest tylko niepodpisany PAIRING_CLOSED")
            }
            return@closeOnError PairingOutcome.WindowClosed
        }

        val resp = PairResp.decode(first.payload)
        val t = SignedData.transcript(req, resp)
        // Bez tego sprawdzenia napastnik podsunąłby własny pk_L, a potem
        // podpisywał nim fałszywe odpowiedzi „zamka”.
        val expectedTagL = LockCrypto.hmac(setup.code, SignedData.tagL(t))
        if (!LockCrypto.constantTimeEquals(expectedTagL, resp.tagL)) {
            throw UntrustedLockException("zamek nie zna kodu z naklejki")
        }
        if (!LockCrypto.isP256PublicKey(resp.pkL)) throw ProtocolException("pk_L nie jest kluczem P-256")

        val confirm = PairConfirm(LockCrypto.hmac(setup.code, SignedData.tagP(t)), key.sign(SignedData.pairConfirm(t)))
        val reply = transport.request(MsgType.PAIR_CONFIRM, confirm.encode(), RESPONSE_TIMEOUT_MS, MsgType.PAIR_RESULT)
        val result = PairResult.decode(reply.payload)
        // Po PAIR_CONFIRM każdy wynik musi być podpisany. Inaczej napastnik podrobiłby
        // np. AUTH_FAILED, gdy zamek już zapisał telefon jako właściciela.
        if (!LockCrypto.verify(resp.pkL, SignedData.pairResult(t, result.status, result.userId), result.sigL)) {
            throw UntrustedLockException("PAIR_RESULT bez poprawnego podpisu zamka")
        }
        if (result.status != ResultCode.OK) return@closeOnError PairingOutcome.Rejected(result.status)
        // Parowanie jest możliwe tylko przy pustej liście, więc właściciel ma zawsze 1.
        if (result.userId != 1) throw ProtocolException("właściciel dostał user_id ${result.userId} zamiast 1")
        PairingOutcome.Paired(LockCredentials(setup.lockId, resp.pkL, result.userId))
    }
}
