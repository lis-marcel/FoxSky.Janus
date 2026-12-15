package com.foxsky.janus.crypto

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.PrivateKey
import java.security.Signature
import java.security.spec.ECGenParameterSpec

/**
 * Klucz telefonu w Android Keystore. Klucz prywatny powstaje i zostaje
 * w sprzętowym magazynie telefonu (TEE): aplikacja dostaje tylko uchwyt do
 * podpisywania, a nie jego bajty, więc nie da się go skopiować ani wykraść
 * z kopii zapasowej. Jeden klucz na telefon, ten sam dla wszystkich zamków.
 */
class KeystoreKey private constructor(private val privateKey: PrivateKey, private val der: ByteArray) : PhoneKey {
    override val publicKeyDer: ByteArray get() = der.copyOf()

    override fun sign(data: ByteArray): ByteArray =
        Signature.getInstance(LockCrypto.SIGNATURE_ALGORITHM).run {
            initSign(privateKey)
            update(data)
            sign()
        }

    companion object {
        private const val PROVIDER = "AndroidKeyStore"
        private const val ALIAS = "janus-phone-key"

        /** Klucz z Keystore; przy pierwszym uruchomieniu aplikacji tworzy go. */
        fun getOrCreate(): KeystoreKey {
            val store = KeyStore.getInstance(PROVIDER).apply { load(null) }
            if (!store.containsAlias(ALIAS)) {
                val spec = KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_SIGN)
                    .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
                    .setDigests(KeyProperties.DIGEST_SHA256)
                    .build()
                KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, PROVIDER).run {
                    initialize(spec)
                    generateKeyPair()
                }
            }
            val privateKey = store.getKey(ALIAS, null) as PrivateKey
            // Klucz publiczny Keystore oddaje w certyfikacie; encoded to SubjectPublicKeyInfo.
            val der = store.getCertificate(ALIAS).publicKey.encoded
            // Gdyby telefon zakodował go inaczej (np. z jawnymi parametrami krzywej),
            // zamek by go odrzucił; lepiej wiedzieć od razu niż przy parowaniu.
            check(LockCrypto.isP256PublicKey(der)) { "Keystore dał klucz w innym formacie niż 91 B SPKI" }
            return KeystoreKey(privateKey, der)
        }
    }
}
