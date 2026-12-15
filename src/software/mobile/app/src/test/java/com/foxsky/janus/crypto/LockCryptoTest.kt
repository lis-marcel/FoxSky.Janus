package com.foxsky.janus.crypto

import com.foxsky.janus.protocol.Hex
import com.foxsky.janus.protocol.Proto
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class LockCryptoTest {
    @Test
    fun hmacMatchesRfc4231TestCase2() {
        // RFC 4231, przypadek 2: klucz "Jefe", wiadomość "what do ya want for nothing?"
        val mac = LockCrypto.hmac("Jefe".toByteArray(), "what do ya want for nothing?".toByteArray())
        assertEquals("5BDCC146BF60754E6A042426089575C75A003F089D2739839DEC58B964EC3843", Hex.encode(mac))
    }

    @Test
    fun publicKeyIsP256SpkiOf91Bytes() {
        val key = SoftwareEcKey.generate()
        assertEquals(Proto.PK_LEN, key.publicKeyDer.size)
        assertTrue(LockCrypto.isP256PublicKey(key.publicKeyDer))
    }

    @Test
    fun rejectsKeysWithOtherHeader() {
        val der = SoftwareEcKey.generate().publicKeyDer.copyOf()
        der[1] = 0x5A   // zepsuty nagłówek SPKI
        assertFalse(LockCrypto.isP256PublicKey(der))
        assertFalse(LockCrypto.isP256PublicKey(ByteArray(Proto.PK_LEN)))
    }

    @Test
    fun rejectsPointOffCurve() {
        // Zmieniony ostatni bajt Y: nagłówek i długość się zgadzają, ale punkt nie leży
        // na krzywej. mbedTLS w zamku odrzuca taki klucz, więc telefon też musi.
        val der = SoftwareEcKey.generate().publicKeyDer.copyOf()
        der[der.size - 1] = (der[der.size - 1] + 1).toByte()
        assertFalse(LockCrypto.isP256PublicKey(der))
    }

    @Test
    fun signAndVerify() {
        val key = SoftwareEcKey.generate()
        val data = "JANUS-CMD".toByteArray()
        val sig = key.sign(data)
        assertTrue(sig.size <= Proto.SIG_MAX_LEN)
        assertTrue(LockCrypto.verify(key.publicKeyDer, data, sig))
    }

    @Test
    fun verifyFailsForOtherDataOtherKeyAndGarbage() {
        val key = SoftwareEcKey.generate()
        val data = byteArrayOf(1, 2, 3)
        val sig = key.sign(data)
        assertFalse(LockCrypto.verify(key.publicKeyDer, byteArrayOf(1, 2, 4), sig))
        assertFalse(LockCrypto.verify(SoftwareEcKey.generate().publicKeyDer, data, sig))
        assertFalse(LockCrypto.verify(key.publicKeyDer, data, ByteArray(8)))
        assertFalse(LockCrypto.verify(key.publicKeyDer, data, ByteArray(0)))
    }

    @Test
    fun noncesAreFreshAnd16Bytes() {
        val a = LockCrypto.nonce()
        val b = LockCrypto.nonce()
        assertEquals(16, a.size)
        assertNotEquals(Hex.encode(a), Hex.encode(b))
    }

    @Test
    fun constantTimeEquals() {
        assertTrue(LockCrypto.constantTimeEquals(byteArrayOf(1, 2), byteArrayOf(1, 2)))
        assertFalse(LockCrypto.constantTimeEquals(byteArrayOf(1, 2), byteArrayOf(1, 3)))
        assertFalse(LockCrypto.constantTimeEquals(byteArrayOf(1, 2), byteArrayOf(1, 2, 3)))
    }
}
