package com.foxsky.janus.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class QrCodesTest {
    @Test
    fun parsesExampleFromProtocolMd() {
        val qr = SetupQr.parse("JANUS1:0123456789ABCDEF:00112233445566778899AABBCCDDEEFF")
        assertEquals("0123456789ABCDEF", qr.lockId.hex)
        assertArrayEquals(Hex.decode("00112233445566778899AABBCCDDEEFF"), qr.code)
        assertEquals("JANUS1:0123456789ABCDEF:00112233445566778899AABBCCDDEEFF", qr.format())
    }

    @Test
    fun setupQrRejectsLowercaseWrongLengthAndPrefix() {
        assertThrows(ProtocolException::class.java) { SetupQr.parse("JANUS1:0123456789abcdef:00112233445566778899AABBCCDDEEFF") }
        assertThrows(ProtocolException::class.java) { SetupQr.parse("JANUS1:0123456789ABCD:00112233445566778899AABBCCDDEEFF") }
        assertThrows(ProtocolException::class.java) { SetupQr.parse("JANUS2:0123456789ABCDEF:00112233445566778899AABBCCDDEEFF") }
        assertThrows(ProtocolException::class.java) { SetupQr.parse("https://example.com") }
    }

    @Test
    fun keyQrRoundTripStaysAlphanumeric() {
        val pk = ByteArray(Proto.PK_LEN) { it.toByte() }
        val text = KeyQr(pk, "Ania Żółć").format()
        assertTrue(text, text.all { it in "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:" })
        val parsed = KeyQr.parse(text)
        assertArrayEquals(pk, parsed.pk)
        assertEquals("Ania Żółć", parsed.name)
    }

    @Test
    fun keyQrAllowsEmptyName() {
        val pk = ByteArray(Proto.PK_LEN)
        assertEquals("", KeyQr.parse(KeyQr(pk, "").format()).name)
    }

    @Test
    fun inviteQrRoundTrip() {
        val lockId = LockId("0123456789ABCDEF")
        val lockPk = ByteArray(Proto.PK_LEN) { 0x42 }
        val text = InviteQr(lockId, 3, Role.ADMIN, lockPk, "Drzwi wejściowe").format()
        assertTrue(text, text.startsWith("JANUSINV1:0123456789ABCDEF:03:02:"))
        val parsed = InviteQr.parse(text)
        assertEquals(lockId, parsed.lockId)
        assertEquals(3, parsed.userId)
        assertEquals(Role.ADMIN, parsed.role)
        assertArrayEquals(lockPk, parsed.lockPk)
        assertEquals("Drzwi wejściowe", parsed.lockName)
    }

    @Test
    fun inviteQrRejectsUserIdOutOfRange() {
        val text = InviteQr(LockId("0123456789ABCDEF"), 1, Role.USER, ByteArray(Proto.PK_LEN), "").format()
        assertThrows(ProtocolException::class.java) { InviteQr.parse(text.replace(":01:", ":09:")) }
    }

    @Test
    fun inviteQrRejectsRoleZero() {
        // 0 to puste miejsce, nie rola (protocol.md), więc i w zaproszeniu jest błędem.
        val text = InviteQr(LockId("0123456789ABCDEF"), 2, Role.USER, ByteArray(Proto.PK_LEN), "").format()
        assertThrows(ProtocolException::class.java) { InviteQr.parse(text.replace(":02:03:", ":02:00:")) }
    }
}
