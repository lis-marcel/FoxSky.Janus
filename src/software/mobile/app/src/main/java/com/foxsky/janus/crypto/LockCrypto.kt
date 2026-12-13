package com.foxsky.janus.crypto

import com.foxsky.janus.protocol.Hex
import com.foxsky.janus.protocol.Proto
import java.security.GeneralSecurityException
import java.security.KeyFactory
import java.security.MessageDigest
import java.security.PublicKey
import java.security.SecureRandom
import java.security.Signature
import java.security.spec.X509EncodedKeySpec
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/**
 * Operacje kryptograficzne potrzebne aplikacji, wyłącznie na API platformy
 * (java.security i javax.crypto są i na PC, i na Androidzie), bez bibliotek.
 */
object LockCrypto {
    const val SIGNATURE_ALGORITHM = "SHA256withECDSA"
    private const val HMAC_ALGORITHM = "HmacSHA256"

    /**
     * Nagłówek SubjectPublicKeyInfo dla P-256 z punktem nieskompresowanym.
     * Ten sam co P256_SPKI_PREFIX w auth.c: zamek przyjmuje tylko klucze
     * z dokładnie tym nagłówkiem, więc telefon sprawdza to samo.
     */
    private val P256_SPKI_PREFIX = Hex.decode("3059301306072A8648CE3D020106082A8648CE3D030107034200")

    private val random = SecureRandom()

    /** 91 B, stały nagłówek, punkt nieskompresowany (0x04) i poprawny klucz EC. */
    fun isP256PublicKey(der: ByteArray): Boolean =
        der.size == Proto.PK_LEN &&
            der.copyOf(P256_SPKI_PREFIX.size).contentEquals(P256_SPKI_PREFIX) &&
            der[P256_SPKI_PREFIX.size] == 0x04.toByte() &&
            parsePublicKey(der) != null

    /**
     * true tylko dla poprawnego podpisu. Zły klucz, zepsuty DER albo podpis
     * do innych danych to po prostu false: odpowiedź bez poprawnego podpisu
     * zamka aplikacja odrzuca, bez rozróżniania powodu.
     */
    fun verify(publicKeyDer: ByteArray, data: ByteArray, signatureDer: ByteArray): Boolean {
        if (signatureDer.isEmpty() || signatureDer.size > Proto.SIG_MAX_LEN) return false
        if (!isP256PublicKey(publicKeyDer)) return false
        val key = parsePublicKey(publicKeyDer) ?: return false
        return try {
            Signature.getInstance(SIGNATURE_ALGORITHM).run {
                initVerify(key)
                update(data)
                verify(signatureDer)
            }
        } catch (e: GeneralSecurityException) {
            false
        }
    }

    /** HMAC-SHA256 (tag_L, tag_P w parowaniu), wynik 32 B. */
    fun hmac(key: ByteArray, data: ByteArray): ByteArray =
        Mac.getInstance(HMAC_ALGORITHM).run {
            init(SecretKeySpec(key, HMAC_ALGORITHM))
            doFinal(data)
        }

    /**
     * Porównanie tagów w stałym czasie. Zwykłe contentEquals kończy na
     * pierwszej różnicy, więc czas odpowiedzi zdradzałby, ile bajtów się zgadza.
     */
    fun constantTimeEquals(a: ByteArray, b: ByteArray): Boolean = MessageDigest.isEqual(a, b)

    /** Nonce `n_P` (16 B) z kryptograficznego generatora liczb losowych. */
    fun nonce(): ByteArray = randomBytes(Proto.NONCE_LEN)

    fun randomBytes(n: Int): ByteArray = ByteArray(n).also { random.nextBytes(it) }

    private fun parsePublicKey(der: ByteArray): PublicKey? = try {
        KeyFactory.getInstance("EC").generatePublic(X509EncodedKeySpec(der))
    } catch (e: GeneralSecurityException) {
        null
    }
}
