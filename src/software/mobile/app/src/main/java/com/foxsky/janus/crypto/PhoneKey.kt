package com.foxsky.janus.crypto

import java.security.KeyPair
import java.security.KeyPairGenerator
import java.security.Signature
import java.security.spec.ECGenParameterSpec

/**
 * Klucz podpisujący telefonu. Klucz prywatny nie wychodzi poza implementację:
 * na telefonie siedzi w Android Keystore (krok 6), a na zewnątrz widać tylko
 * klucz publiczny i gotowe podpisy.
 */
interface PhoneKey {
    /** Klucz publiczny jako SubjectPublicKeyInfo DER, 91 B (protocol.md, „Formaty”). */
    val publicKeyDer: ByteArray

    /** ECDSA P-256 z SHA-256; podpis w DER, do 72 B. */
    fun sign(data: ByteArray): ByteArray
}

/**
 * Klucz programowy, trzymany w pamięci procesu. Tylko do testów na PC
 * i do symulowanego zamka: prawdziwy telefon używa Keystore, z którego
 * klucza prywatnego nie da się odczytać.
 */
class SoftwareEcKey private constructor(private val keyPair: KeyPair) : PhoneKey {
    override val publicKeyDer: ByteArray get() = keyPair.public.encoded

    override fun sign(data: ByteArray): ByteArray =
        Signature.getInstance(LockCrypto.SIGNATURE_ALGORITHM).run {
            initSign(keyPair.private)
            update(data)
            sign()
        }

    companion object {
        fun generate(): SoftwareEcKey {
            val generator = KeyPairGenerator.getInstance("EC")
            generator.initialize(ECGenParameterSpec("secp256r1"))
            return SoftwareEcKey(generator.generateKeyPair())
        }
    }
}
