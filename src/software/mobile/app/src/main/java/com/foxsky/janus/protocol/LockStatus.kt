package com.foxsky.janus.protocol

/** Pole `lock` statusu (protocol.md, „Status”). Zawsze liczone z bieżącego odczytu potencjometru. */
enum class LockState(val code: Int) {
    UNKNOWN(0),
    LOCKED(1),
    UNLOCKED(2),
    JAMMED(3),
    FAULT(4),
}

/** Pole `door`. Dopóki zamek nie obsługuje kontaktronu, zawsze wysyła UNKNOWN. */
enum class DoorState(val code: Int) {
    UNKNOWN(0),
    CLOSED(1),
    OPEN(2),
}

/** Status (4 B): `lock u8`, `door u8`, `battery u8` (%), `flags u8` (bit 0: ładowanie). */
class LockStatus(
    val lock: LockState,
    val door: DoorState,
    val batteryPercent: Int,
    val charging: Boolean,
) {
    fun encode(): ByteArray = u8Bytes(
        lock.code,
        door.code,
        batteryPercent,
        if (charging) 0x01 else 0x00,
    )

    companion object {
        fun decode(bytes: ByteArray): LockStatus {
            requireLen(bytes, Proto.STATUS_LEN, "status")
            // Nieznane wartości (np. z nowszego firmware) pokazujemy jako „nie wiadomo”,
            // zamiast zrywać sesję: status służy tylko do wyświetlenia.
            val lock = LockState.entries.firstOrNull { it.code == bytes[0].u8() } ?: LockState.UNKNOWN
            val door = DoorState.entries.firstOrNull { it.code == bytes[1].u8() } ?: DoorState.UNKNOWN
            return LockStatus(lock, door, bytes[2].u8().coerceAtMost(100), (bytes[3].u8() and 0x01) != 0)
        }
    }
}
