package com.foxsky.janus.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class MessagesTest {
    private fun bytes(n: Int, v: Int) = ByteArray(n) { v.toByte() }

    private val pk = bytes(Proto.PK_LEN, 0x11)
    private val nonce = bytes(Proto.NONCE_LEN, 0x22)
    private val sig72 = bytes(Proto.SIG_MAX_LEN, 0x33)

    @Test
    fun pairReqRoundTripAndExactLength() {
        val decoded = PairReq.decode(PairReq(pk, nonce).encode())
        assertArrayEquals(pk, decoded.pkP)
        assertArrayEquals(nonce, decoded.nP)
        assertThrows(ProtocolException::class.java) { PairReq.decode(bytes(Proto.PK_LEN + Proto.NONCE_LEN + 1, 0)) }
    }

    @Test
    fun pairRespRoundTrip() {
        val tag = bytes(Proto.TAG_LEN, 0x44)
        val decoded = PairResp.decode(PairResp(pk, nonce, tag).encode())
        assertArrayEquals(tag, decoded.tagL)
        assertEquals(91 + 16 + 32, PairResp(pk, nonce, tag).encode().size)
    }

    @Test
    fun pairResultWithoutSignatureOnlyAsFormat() {
        // PAIRING_CLOSED przychodzi bez sig_L: format to dopuszcza, ocena należy do parowania
        val closed = PairResult.decode(u8Bytes(ResultCode.PAIRING_CLOSED.code, 0))
        assertEquals(ResultCode.PAIRING_CLOSED, closed.status)
        assertFalse(closed.signed)

        val ok = PairResult.decode(PairResult(ResultCode.OK, 1, sig72).encode())
        assertEquals(1, ok.userId)
        assertTrue(ok.signed)
    }

    @Test
    fun helloAndChallenge() {
        val hello = Hello.decode(Hello(3, nonce).encode())
        assertEquals(3, hello.userId)
        assertEquals(17, Hello(3, nonce).encode().size)
        assertThrows(ProtocolException::class.java) { Challenge.decode(bytes(15, 0)) }
    }

    @Test
    fun commandLayoutMatchesProtocolMd() {
        val args = byteArrayOf(5)
        val sig = byteArrayOf(0x30, 0x01)
        val encoded = CommandMsg(CommandCode.REMOVE_USER.code, args, sig).encode()
        // cmd, args_len, args, sig_P
        assertArrayEquals(byteArrayOf(0x11, 0x01, 0x05, 0x30, 0x01), encoded)

        val decoded = CommandMsg.decode(encoded)
        assertEquals(0x11, decoded.cmd)
        assertArrayEquals(args, decoded.args)
        assertArrayEquals(sig, decoded.sigP)
    }

    @Test
    fun largestCommandIs183Bytes() {
        // protocol.md: ADD_USER z najdłuższą nazwą i podpisem 72 B to 1 + 1 + 109 + 72 = 183 B
        val args = AddUserArgs(pk, Role.USER, "x".repeat(Proto.NAME_MAX_LEN)).encode()
        assertEquals(109, args.size)
        assertEquals(183, CommandMsg(CommandCode.ADD_USER.code, args, sig72).encode().size)
    }

    @Test
    fun commandWithUnknownCodeStillDecodes() {
        // zamek musi sprawdzić podpis, zanim odpowie BAD_REQUEST
        val decoded = CommandMsg.decode(CommandMsg(0x7E, ByteArray(0), sig72).encode())
        assertEquals(0x7E, decoded.cmd)
        assertEquals(null, CommandCode.fromCode(decoded.cmd))
    }

    @Test
    fun commandWithoutSignatureIsRejected() {
        assertThrows(ProtocolException::class.java) { CommandMsg.decode(byteArrayOf(0x01, 0x00)) }
    }

    @Test
    fun resultRoundTripAndStatus() {
        val status = LockStatus(LockState.LOCKED, DoorState.CLOSED, 87, charging = true).encode()
        val decoded = ResultMsg.decode(ResultMsg(ResultCode.OK, status, ByteArray(0), sig72).encode())
        assertEquals(ResultCode.OK, decoded.result)
        assertEquals(LockState.LOCKED, decoded.lockStatus.lock)
        assertEquals(87, decoded.lockStatus.batteryPercent)
        assertTrue(decoded.lockStatus.charging)
    }

    @Test
    fun largestResultIs230Bytes() {
        // protocol.md: LIST_USERS z 8 użytkownikami o nazwach 16 B: 1 + 4 + 1 + 152 + 72 = 230 B
        val users = (1..8).map { UserEntry(it, if (it == 1) Role.OWNER else Role.USER, "y".repeat(16)) }
        val data = UserListData.encode(users)
        assertEquals(152, data.size)
        val payload = ResultMsg(ResultCode.OK, ByteArray(4), data, sig72).encode()
        assertEquals(230, payload.size)
        assertEquals(234, FrameCodec.encode(MsgType.RESULT, payload).size)
    }

    @Test
    fun statusMapsUnknownValuesToUnknown() {
        val s = LockStatus.decode(byteArrayOf(9, 7, 50, 0))
        assertEquals(LockState.UNKNOWN, s.lock)
        assertEquals(DoorState.UNKNOWN, s.door)
        assertEquals(LockState.FAULT, LockStatus.decode(byteArrayOf(4, 0, 50, 0)).lock)
    }

    @Test
    fun doorCodesMatchProtocol() {
        // Wartości wprost z protocol.md: test ma wyłapać zmianę po jednej stronie.
        val doors = (0..2).map { LockStatus.decode(byteArrayOf(1, it.toByte(), 50, 0)).door }
        assertEquals(listOf(DoorState.UNKNOWN, DoorState.CLOSED, DoorState.OPEN), doors)
    }
}
