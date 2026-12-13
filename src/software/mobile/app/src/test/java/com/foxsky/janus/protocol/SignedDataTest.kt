package com.foxsky.janus.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Test

/**
 * Układ bajtów pod podpisem, sprawdzany ręcznie złożonymi tablicami.
 * Jeśli tu coś się nie zgadza z auth.c, prawdziwy zamek odrzuci każdy podpis.
 */
class SignedDataTest {
    private val lockId = LockId("0102030405060708")
    private val nP = ByteArray(16) { 0xA0.toByte() }
    private val nL = ByteArray(16) { 0xB0.toByte() }

    @Test
    fun commandSignedBytes() {
        val args = byteArrayOf(0x05)
        val expected = "JANUS-CMD".toByteArray(Charsets.US_ASCII) +
            byteArrayOf(1, 2, 3, 4, 5, 6, 7, 8) + nP + nL +
            byteArrayOf(0x11, 0x01, 0x05)   // cmd = REMOVE_USER, args_len = 1, args
        assertArrayEquals(expected, SignedData.command(lockId, nP, nL, CommandCode.REMOVE_USER.code, args))
    }

    @Test
    fun resultSignedBytes() {
        val status = byteArrayOf(1, 0, 87, 0)
        val data = byteArrayOf(4)
        val expected = "JANUS-RES".toByteArray(Charsets.US_ASCII) + nP + nL +
            byteArrayOf(0x10) +                    // cmd = ADD_USER
            byteArrayOf(0x00) + status +           // result = OK, status
            byteArrayOf(0x01) + data               // data_len, data
        assertArrayEquals(expected, SignedData.result(nP, nL, CommandCode.ADD_USER.code, ResultCode.OK, status, data))
    }

    @Test
    fun pairingSignedBytes() {
        val req = PairReq(ByteArray(91) { 1 }, ByteArray(16) { 2 })
        val resp = PairResp(ByteArray(91) { 3 }, ByteArray(16) { 4 }, ByteArray(32))
        val t = req.pkP + req.nP + resp.pkL + resp.nL
        assertArrayEquals(t, SignedData.transcript(req, resp))
        assertArrayEquals("L".toByteArray() + t, SignedData.tagL(t))
        assertArrayEquals("P".toByteArray() + t, SignedData.tagP(t))
        assertArrayEquals("JANUS-PAIR".toByteArray() + t, SignedData.pairConfirm(t))
        assertArrayEquals(
            "JANUS-PAIR-RES".toByteArray() + t + byteArrayOf(0x00, 0x01),
            SignedData.pairResult(t, ResultCode.OK, 1),
        )
    }
}
