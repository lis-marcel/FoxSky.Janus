package com.foxsky.janus.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class FrameCodecTest {
    @Test
    fun encodesHeaderLittleEndian() {
        val frame = FrameCodec.encode(MsgType.CHALLENGE, ByteArray(300) { 7 })
        // ver = 1, type = 0x12, len = 300 = 0x012C -> 2C 01
        assertArrayEquals(byteArrayOf(0x01, 0x12, 0x2C, 0x01), frame.copyOf(4))
        assertEquals(304, frame.size)
    }

    @Test
    fun roundTrip() {
        val payload = byteArrayOf(1, 2, 3)
        val decoded = FrameCodec.decode(FrameCodec.encode(MsgType.HELLO, payload))
        assertEquals(MsgType.HELLO, decoded.type)
        assertArrayEquals(payload, decoded.payload)
    }

    @Test
    fun emptyPayloadIsAllowed() {
        val decoded = FrameCodec.decode(byteArrayOf(0x01, 0x11, 0x00, 0x00))
        assertEquals(MsgType.HELLO, decoded.type)
        assertEquals(0, decoded.payload.size)
    }

    @Test
    fun rejectsWrongVersion() {
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(byteArrayOf(0x02, 0x11, 0x00, 0x00)) }
    }

    @Test
    fun rejectsUnknownType() {
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(byteArrayOf(0x01, 0x7F, 0x00, 0x00)) }
        // 0x10 był typem HELLO w moim pierwszym szkicu; w protocol.md to już nie jest typ
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(byteArrayOf(0x01, 0x10, 0x00, 0x00)) }
    }

    @Test
    fun zeroIsNotAType() {
        // wyzerowany bufor nie może udawać ramki
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(ByteArray(4)) }
    }

    @Test
    fun rejectsLengthMismatch() {
        // len = 2, a payload ma 1 B (urwana ramka) albo 3 B (sklejone ramki)
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(byteArrayOf(0x01, 0x11, 0x02, 0x00, 9)) }
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(byteArrayOf(0x01, 0x11, 0x02, 0x00, 9, 9, 9)) }
    }

    @Test
    fun rejectsShorterThanHeader() {
        assertThrows(ProtocolException::class.java) { FrameCodec.decode(byteArrayOf(0x01, 0x11, 0x00)) }
    }

    @Test
    fun typeCodesMatchProtocolMd() {
        val expected = mapOf(
            MsgType.PAIR_REQ to 0x01, MsgType.PAIR_RESP to 0x02, MsgType.PAIR_CONFIRM to 0x03,
            MsgType.PAIR_RESULT to 0x04, MsgType.HELLO to 0x11, MsgType.CHALLENGE to 0x12,
            MsgType.COMMAND to 0x13, MsgType.RESULT to 0x14,
        )
        expected.forEach { (type, code) -> assertEquals(type.name, code, type.code) }
    }

    @Test
    fun oddTypesComeFromPhone() {
        val fromPhone = MsgType.entries.filter { it.fromPhone }
        assertEquals(listOf(MsgType.PAIR_REQ, MsgType.PAIR_CONFIRM, MsgType.HELLO, MsgType.COMMAND), fromPhone)
        assertTrue(MsgType.entries.filterNot { it.fromPhone }.all { it.code % 2 == 0 })
    }
}
