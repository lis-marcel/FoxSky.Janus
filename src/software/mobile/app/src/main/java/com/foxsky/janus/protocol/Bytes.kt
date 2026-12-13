package com.foxsky.janus.protocol

/*
 * Drobne narzędzia do bajtów, wspólne dla ramek, payloadów i kodów QR.
 */

/** Bajt bez znaku (0–255). W Kotlinie Byte ma znak, więc 0xFF to -1. */
internal fun Byte.u8(): Int = toInt() and 0xFF

/** Sklejenie bajtów, w protocol.md zapisywane jako `‖`. */
internal fun concat(vararg parts: ByteArray): ByteArray {
    val out = ByteArray(parts.sumOf { it.size })
    var pos = 0
    for (part in parts) {
        part.copyInto(out, pos)
        pos += part.size
    }
    return out
}

internal fun u8Bytes(vararg values: Int): ByteArray = ByteArray(values.size) { i ->
    require(values[i] in 0..255) { "wartość ${values[i]} nie mieści się w bajcie" }
    values[i].toByte()
}

internal fun requireLen(bytes: ByteArray, len: Int, field: String) {
    if (bytes.size != len) throw ProtocolException("$field: ${bytes.size} B zamiast $len B")
}

internal fun requireSig(sig: ByteArray, field: String) {
    if (sig.isEmpty() || sig.size > Proto.SIG_MAX_LEN) {
        throw ProtocolException("$field: ${sig.size} B, a podpis DER ma od 1 do ${Proto.SIG_MAX_LEN} B")
    }
}

/**
 * Czytanie payloadu po kolei. Za krótki payload to ProtocolException, a end()
 * pilnuje, żeby nie zostały nadmiarowe bajty: protocol.md każe zerwać
 * połączenie przy złej długości, więc nie zgadujemy, co nadawca miał na myśli.
 */
internal class ByteReader(private val buf: ByteArray) {
    private var pos = 0

    val remaining: Int get() = buf.size - pos

    fun u8(): Int {
        need(1)
        return buf[pos++].u8()
    }

    fun bytes(n: Int): ByteArray {
        need(n)
        return buf.copyOfRange(pos, pos + n).also { pos += n }
    }

    fun rest(): ByteArray = bytes(remaining)

    fun end() {
        if (remaining != 0) throw ProtocolException("$remaining nadmiarowych bajtów w payloadzie")
    }

    private fun need(n: Int) {
        if (remaining < n) throw ProtocolException("payload za krótki: potrzeba $n B, zostało $remaining B")
    }
}

/** Zapis szesnastkowy wielkimi literami, jak w kodach QR z protocol.md. */
object Hex {
    private const val DIGITS = "0123456789ABCDEF"

    fun encode(bytes: ByteArray): String {
        val sb = StringBuilder(bytes.size * 2)
        for (b in bytes) {
            val v = b.u8()
            sb.append(DIGITS[v ushr 4]).append(DIGITS[v and 0x0F])
        }
        return sb.toString()
    }

    /** Tylko wielkie litery: tak zapisuje zamek i tak mieści się w trybie alfanumerycznym QR. */
    fun decode(text: String): ByteArray {
        if (text.length % 2 != 0) throw ProtocolException("nieparzysta liczba znaków hex")
        return ByteArray(text.length / 2) { i ->
            val hi = DIGITS.indexOf(text[2 * i])
            val lo = DIGITS.indexOf(text[2 * i + 1])
            if (hi < 0 || lo < 0) throw ProtocolException("niedozwolony znak w zapisie hex")
            ((hi shl 4) or lo).toByte()
        }
    }
}

/** Nazwy (użytkownika, zamka) jako UTF-8 z limitem w bajtach, nie w znakach. */
internal object Utf8 {
    fun encode(name: String, maxBytes: Int, field: String): ByteArray {
        val bytes = name.toByteArray(Charsets.UTF_8)
        if (bytes.size > maxBytes) throw ProtocolException("$field: ${bytes.size} B UTF-8, limit $maxBytes B")
        return bytes
    }

    /** Ścisłe dekodowanie: zepsuty UTF-8 to błąd, a nie znaki zastępcze. */
    fun decode(bytes: ByteArray, field: String): String = try {
        Charsets.UTF_8.newDecoder().decode(java.nio.ByteBuffer.wrap(bytes)).toString()
    } catch (e: java.nio.charset.CharacterCodingException) {
        throw ProtocolException("$field: niepoprawny UTF-8")
    }
}
