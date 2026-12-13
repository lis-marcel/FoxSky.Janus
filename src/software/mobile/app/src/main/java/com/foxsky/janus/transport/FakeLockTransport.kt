package com.foxsky.janus.transport

import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.session.FakeLock
import kotlinx.coroutines.delay

/**
 * Połączenie z symulowanym zamkiem zamiast BLE. [delayMs] udaje czas
 * odpowiedzi (np. ruch gałki w trybie demo); opóźnienie dłuższe niż limit
 * czasu kończy się tak jak cisza w BLE: TransportException i rozłączenie.
 */
class FakeLockTransport private constructor(
    private val lock: FakeLock,
    private val delayMs: Long,
) : LockTransport {
    private var open = true

    override suspend fun exchange(frame: ByteArray, timeoutMs: Long): ByteArray {
        if (!open) throw TransportException("połączenie zamknięte")
        if (delayMs > timeoutMs) {
            delay(timeoutMs)
            close()
            throw TransportException("brak odpowiedzi w $timeoutMs ms")
        }
        delay(delayMs)
        return lock.receive(frame) ?: run {
            open = false                    // zamek już się rozłączył sam
            throw TransportException("zamek zerwał połączenie")
        }
    }

    override suspend fun close() {
        if (!open) return
        open = false
        lock.disconnect()
    }

    companion object {
        /** Odpowiednik skanowania i połączenia BLE: zamek przyjmuje jedno połączenie naraz. */
        fun connect(lock: FakeLock, delayMs: Long = 0): FakeLockTransport {
            if (!lock.connect()) throw TransportException("zamek ma już inne połączenie")
            return FakeLockTransport(lock, delayMs)
        }
    }
}

/** Tryb demo aplikacji: „skanowanie” wybiera symulowany zamek po `lock_id` z jego naklejki. */
class FakeLockConnector(private val locks: List<FakeLock>, private val delayMs: Long = 0) : LockConnector {
    override suspend fun connect(lockId: LockId): LockTransport {
        val lock = locks.firstOrNull { it.setupQr.lockId == lockId }
            ?: throw TransportException("w zasięgu nie ma zamka $lockId")
        return FakeLockTransport.connect(lock, delayMs)
    }
}
