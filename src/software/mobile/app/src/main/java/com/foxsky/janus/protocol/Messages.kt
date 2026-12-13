package com.foxsky.janus.protocol

/*
 * Payloady wiadomości z protocol.md: tylko format bajtów, bez kryptografii.
 * Każda klasa sprawdza długości pól w konstruktorze, więc obiekt z błędnymi
 * polami nie powstanie ani przy dekodowaniu, ani przy budowaniu w aplikacji.
 *
 * Pola ByteArray: zwykłe klasy zamiast data class, bo data class porównuje
 * tablice po referencji i equals() udawałby, że działa.
 */

/** PAIR_REQ: `pk_P` (91 B), `n_P` (16 B). */
class PairReq(val pkP: ByteArray, val nP: ByteArray) {
    init {
        requireLen(pkP, Proto.PK_LEN, "pk_P")
        requireLen(nP, Proto.NONCE_LEN, "n_P")
    }

    fun encode(): ByteArray = concat(pkP, nP)

    companion object {
        fun decode(p: ByteArray): PairReq {
            val r = ByteReader(p)
            return PairReq(r.bytes(Proto.PK_LEN), r.bytes(Proto.NONCE_LEN)).also { r.end() }
        }
    }
}

/** PAIR_RESP: `pk_L` (91 B), `n_L` (16 B), `tag_L` (32 B). */
class PairResp(val pkL: ByteArray, val nL: ByteArray, val tagL: ByteArray) {
    init {
        requireLen(pkL, Proto.PK_LEN, "pk_L")
        requireLen(nL, Proto.NONCE_LEN, "n_L")
        requireLen(tagL, Proto.TAG_LEN, "tag_L")
    }

    fun encode(): ByteArray = concat(pkL, nL, tagL)

    companion object {
        fun decode(p: ByteArray): PairResp {
            val r = ByteReader(p)
            return PairResp(r.bytes(Proto.PK_LEN), r.bytes(Proto.NONCE_LEN), r.bytes(Proto.TAG_LEN))
                .also { r.end() }
        }
    }
}

/** PAIR_CONFIRM: `tag_P` (32 B), `sig_P` (reszta payloadu). */
class PairConfirm(val tagP: ByteArray, val sigP: ByteArray) {
    init {
        requireLen(tagP, Proto.TAG_LEN, "tag_P")
        requireSig(sigP, "sig_P")
    }

    fun encode(): ByteArray = concat(tagP, sigP)

    companion object {
        fun decode(p: ByteArray): PairConfirm {
            val r = ByteReader(p)
            return PairConfirm(r.bytes(Proto.TAG_LEN), r.rest())
        }
    }
}

/**
 * PAIR_RESULT: `status u8`, `user_id u8`, `sig_L`. Przy PAIRING_CLOSED zamek
 * nie ma jeszcze z telefonem wspólnego `pk_L`, więc wysyła ją bez podpisu.
 * Czy brak podpisu jest dopuszczalny, rozstrzyga logika parowania, nie format.
 */
class PairResult(val status: ResultCode, val userId: Int, val sigL: ByteArray) {
    init {
        if (userId !in 0..Proto.MAX_USERS) throw ProtocolException("user_id $userId poza zakresem 0–${Proto.MAX_USERS}")
        if (sigL.isNotEmpty()) requireSig(sigL, "sig_L")
    }

    val signed: Boolean get() = sigL.isNotEmpty()

    fun encode(): ByteArray = concat(u8Bytes(status.code, userId), sigL)

    companion object {
        fun decode(p: ByteArray): PairResult {
            val r = ByteReader(p)
            return PairResult(ResultCode.fromCode(r.u8()), r.u8(), r.rest())
        }
    }
}

/** HELLO: `user_id u8`, `n_P` (16 B). */
class Hello(val userId: Int, val nP: ByteArray) {
    init {
        requireLen(nP, Proto.NONCE_LEN, "n_P")
        if (userId !in 0..255) throw ProtocolException("user_id $userId nie mieści się w bajcie")
    }

    fun encode(): ByteArray = concat(u8Bytes(userId), nP)

    companion object {
        fun decode(p: ByteArray): Hello {
            val r = ByteReader(p)
            return Hello(r.u8(), r.bytes(Proto.NONCE_LEN)).also { r.end() }
        }
    }
}

/** CHALLENGE: `n_L` (16 B). */
class Challenge(val nL: ByteArray) {
    init {
        requireLen(nL, Proto.NONCE_LEN, "n_L")
    }

    fun encode(): ByteArray = nL.copyOf()

    companion object {
        fun decode(p: ByteArray): Challenge = Challenge(p)
    }
}

/**
 * COMMAND: `cmd u8`, `args_len u8`, `args`, `sig_P`. `cmd` jako liczba, a nie
 * CommandCode: zamek musi umieć przeczytać ramkę z nieznaną komendą, sprawdzić
 * podpis i dopiero wtedy odpowiedzieć BAD_REQUEST.
 */
class CommandMsg(val cmd: Int, val args: ByteArray, val sigP: ByteArray) {
    init {
        if (cmd !in 0..255) throw ProtocolException("cmd $cmd nie mieści się w bajcie")
        if (args.size > 255) throw ProtocolException("args ${args.size} B nie mieszczą się w args_len")
        requireSig(sigP, "sig_P")
    }

    /** Część payloadu pod podpisem `sig_P`: wszystko przed samym podpisem. */
    val signedBody: ByteArray get() = body(cmd, args)

    fun encode(): ByteArray = concat(signedBody, sigP)

    companion object {
        fun body(cmd: Int, args: ByteArray): ByteArray = concat(u8Bytes(cmd, args.size), args)

        fun decode(p: ByteArray): CommandMsg {
            val r = ByteReader(p)
            val cmd = r.u8()
            val args = r.bytes(r.u8())
            return CommandMsg(cmd, args, r.rest())
        }
    }
}

/** RESULT: `result u8`, `status` (4 B), `data_len u8`, `data`, `sig_L`. */
class ResultMsg(val result: ResultCode, val status: ByteArray, val data: ByteArray, val sigL: ByteArray) {
    init {
        requireLen(status, Proto.STATUS_LEN, "status")
        if (data.size > 255) throw ProtocolException("data ${data.size} B nie mieszczą się w data_len")
        requireSig(sigL, "sig_L")
    }

    /** Część payloadu pod podpisem `sig_L`: wszystko przed samym podpisem. */
    val signedBody: ByteArray get() = body(result, status, data)

    val lockStatus: LockStatus get() = LockStatus.decode(status)

    fun encode(): ByteArray = concat(signedBody, sigL)

    companion object {
        fun body(result: ResultCode, status: ByteArray, data: ByteArray): ByteArray =
            concat(u8Bytes(result.code), status, u8Bytes(data.size), data)

        fun decode(p: ByteArray): ResultMsg {
            val r = ByteReader(p)
            val result = ResultCode.fromCode(r.u8())
            val status = r.bytes(Proto.STATUS_LEN)
            val data = r.bytes(r.u8())
            return ResultMsg(result, status, data, r.rest())
        }
    }
}
