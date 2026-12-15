package com.foxsky.janus.data

import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.ProtocolException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * Lista zamków w telefonie. Ekrany obserwują [locks] i odświeżają się same.
 * Zapis to jeden tekst (wiersz na zamek), a skąd go czytać i gdzie zapisać,
 * mówią [read] i [write]: w aplikacji SharedPreferences, w testach zmienna.
 * Zamki demo trzymamy tylko w pamięci, bo ich symulacja i tak znika z procesem.
 */
class LockStore(
    private val read: () -> String?,
    private val write: (String) -> Unit,
) {
    private val state = MutableStateFlow(load())
    val locks: StateFlow<List<PairedLock>> = state.asStateFlow()

    fun find(lockId: LockId): PairedLock? = state.value.firstOrNull { it.lockId == lockId }

    /** Dodaje albo podmienia zamek o tym samym lock_id (np. po resecie zamka i nowym parowaniu). */
    @Synchronized
    fun put(lock: PairedLock) {
        state.value = state.value.filter { it.lockId != lock.lockId } + lock
        save()
    }

    /** Usuwa zamek tylko z telefonu; zamek nadal zna ten telefon, dopóki go nie usunie właściciel. */
    @Synchronized
    fun remove(lockId: LockId) {
        state.value = state.value.filter { it.lockId != lockId }
        save()
    }

    private fun load(): List<PairedLock> =
        read().orEmpty().lines().filter { it.isNotBlank() }.mapNotNull { line ->
            // Zepsuty wiersz pomijamy, żeby jeden błąd nie zabrał całej listy.
            try {
                PairedLock.decode(line)
            } catch (e: ProtocolException) {
                null
            }
        }

    private fun save() = write(state.value.filter { !it.demo }.joinToString("\n") { it.encode() })
}
