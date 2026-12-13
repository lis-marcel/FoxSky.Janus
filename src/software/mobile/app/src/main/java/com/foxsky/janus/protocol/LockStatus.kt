package com.foxsky.janus.protocol

/** Pole `lock` statusu (protocol.md, „Status”). Zawsze liczone z bieżącego odczytu potencjometru. */
enum class LockState(val code: Int) {
    UNKNOWN(0),
    LOCKED(1),
    UNLOCKED(2),
    JAMMED(3),
    FAULT(4),
}

/** Pole `door`. UNKNOWN: wartość spoza 0/1, bo obsługa kontaktronu jest jeszcze „do ustalenia”. */
enum class DoorState {
    CLOSED,
    OPEN,
    UNKNOWN,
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
        when (door) {
            DoorState.CLOSED -> 0
            DoorState.OPEN -> 1
            DoorState.UNKNOWN -> 0xFF
        },
        batteryPercent,
        if (charging) 0x01 else 0x00,
    )

    companion object {
        fun decode(bytes: ByteArray): LockStatus {
            requireLen(bytes, Proto.STATUS_LEN, "status")
            // Nieznane wartości (np. z nowszego firmware) pokazujemy jako „nie wiadomo”,
            // zamiast zrywać sesję: status służy tylko do wyświetlenia.
            val lock = LockState.entries.firstOrNull { it.code == bytes[0].u8() } ?: LockState.UNKNOWN
            val door = when (bytes[1].u8()) {
                0 -> DoorState.CLOSED
                1 -> DoorState.OPEN
                else -> DoorState.UNKNOWN
            }
            return LockStatus(lock, door, bytes[2].u8().coerceAtMost(100), (bytes[3].u8() and 0x01) != 0)
        }
    }
}
