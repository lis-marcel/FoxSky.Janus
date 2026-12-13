package com.foxsky.janus.protocol

/*
 * Dokładne bajty, które podpisujemy (ECDSA) albo uwierzytelniamy (HMAC).
 * Jedno miejsce dla telefonu i symulowanego zamka: jeśli tu jest błąd,
 * prawdziwy zamek odrzuci każdy podpis, a testy z firmware go wyłapią.
 */
object SignedData {
    /** Transkrypt parowania `T = pk_P ‖ n_P ‖ pk_L ‖ n_L`. */
    fun transcript(req: PairReq, resp: PairResp): ByteArray = concat(req.pkP, req.nP, resp.pkL, resp.nL)

    /** Wejście HMAC dla `tag_L`: `"L" ‖ T`. */
    fun tagL(t: ByteArray): ByteArray = concat(Proto.LABEL_TAG_L, t)

    /** Wejście HMAC dla `tag_P`: `"P" ‖ T`. */
    fun tagP(t: ByteArray): ByteArray = concat(Proto.LABEL_TAG_P, t)

    /** Dane `sig_P` w PAIR_CONFIRM: `"JANUS-PAIR" ‖ T`. */
    fun pairConfirm(t: ByteArray): ByteArray = concat(Proto.LABEL_PAIR, t)

    /** Dane `sig_L` w PAIR_RESULT: `"JANUS-PAIR-RES" ‖ T ‖ status ‖ user_id`. */
    fun pairResult(t: ByteArray, status: ResultCode, userId: Int): ByteArray =
        concat(Proto.LABEL_PAIR_RES, t, u8Bytes(status.code, userId))

    /** Dane `sig_P` w COMMAND: `"JANUS-CMD" ‖ lock_id ‖ n_P ‖ n_L ‖ cmd ‖ args_len ‖ args`. */
    fun command(lockId: LockId, nP: ByteArray, nL: ByteArray, cmd: Int, args: ByteArray): ByteArray =
        concat(Proto.LABEL_CMD, lockId.bytes, nP, nL, CommandMsg.body(cmd, args))

    /** Dane `sig_L` w RESULT: `"JANUS-RES" ‖ n_P ‖ n_L ‖ cmd ‖ result ‖ status ‖ data_len ‖ data`. */
    fun result(nP: ByteArray, nL: ByteArray, cmd: Int, result: ResultCode, status: ByteArray, data: ByteArray): ByteArray =
        concat(Proto.LABEL_RES, nP, nL, u8Bytes(cmd), ResultMsg.body(result, status, data))
}
