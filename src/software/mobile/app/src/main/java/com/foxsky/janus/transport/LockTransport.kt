package com.foxsky.janus.transport

import com.foxsky.janus.protocol.LockId

/**
 * Połączenie z jednym zamkiem (protocol.md, „Transport”): telefon wysyła
 * ramkę i czeka na dokładnie jedną odpowiedź. Warstwa nie zna treści
 * wiadomości ani kryptografii, tak jak ble_link w firmware, więc tę samą
 * sesję da się uruchomić na BLE i na symulowanym zamku.
 */
interface LockTransport {
    /**
     * Wysyła jedną ramkę (z nagłówkiem) i zwraca jedną ramkę odpowiedzi.
     *
     * @throws TransportException połączenie zerwane (także przez zamek, który
     *   tak kończy ramkę niezgodną z protokołem) albo brak odpowiedzi w [timeoutMs].
     */
    suspend fun exchange(frame: ByteArray, timeoutMs: Long): ByteArray

    /** Rozłącza. Kolejne [exchange] rzucają [TransportException]. */
    suspend fun close()
}

/**
 * Nawiązuje połączenie z zamkiem o danym `lock_id`: przy BLE to skanowanie
 * reklam z tym `lock_id`, połączenie, MTU 247 i włączenie powiadomień RSP.
 * Interfejs pozwala ekranom nie wiedzieć, czy rozmawiają z płytką czy z symulacją.
 */
fun interface LockConnector {
    suspend fun connect(lockId: LockId): LockTransport
}

/** Błąd łącza, a nie protokołu: zerwanie, brak odpowiedzi, zamek zajęty innym połączeniem. */
class TransportException(message: String, cause: Throwable? = null) : Exception(message, cause)
