package com.foxsky.janus

import android.app.Application
import com.foxsky.janus.crypto.KeystoreKey
import com.foxsky.janus.crypto.PhoneKey
import com.foxsky.janus.data.LockStore
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.SetupQr
import com.foxsky.janus.session.FakeLock
import com.foxsky.janus.session.LockSession
import com.foxsky.janus.session.Pairing
import com.foxsky.janus.session.PairingOutcome
import com.foxsky.janus.transport.BleConnector
import com.foxsky.janus.transport.FakeLockConnector
import com.foxsky.janus.transport.LockTransport
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext
import java.util.concurrent.CopyOnWriteArrayList

/**
 * Obiekty wspólne dla całej aplikacji, tworzone raz na proces: klucz telefonu,
 * lista zamków i połączenia. Zamiast biblioteki do wstrzykiwania zależności
 * ekrany dostają ten obiekt i wołają jego funkcje.
 */
class JanusApplication : Application() {
    /** Przy pierwszym uruchomieniu Keystore generuje klucz, stąd lazy. */
    val phoneKey: PhoneKey by lazy { KeystoreKey.getOrCreate() }

    val lockStore: LockStore by lazy {
        val prefs = getSharedPreferences("janus", MODE_PRIVATE)
        LockStore(
            read = { prefs.getString(KEY_LOCKS, null) },
            write = { prefs.edit().putString(KEY_LOCKS, it).apply() },
        )
    }

    private val ble by lazy { BleConnector(this) }

    // Tryb demo: symulowane zamki w pamięci procesu, z opóźnieniem jak przy BLE.
    private val demoLocks = CopyOnWriteArrayList<FakeLock>()
    private val demoConnector = FakeLockConnector(demoLocks, delayMs = DEMO_DELAY_MS)

    /** Nowy symulowany zamek z otwartym oknem parowania, jak po przytrzymaniu X2. */
    fun newDemoLock(): SetupQr {
        val lock = FakeLock()
        lock.openPairingWindow()
        demoLocks += lock
        return lock.setupQr
    }

    suspend fun pairOwner(setup: SetupQr, demo: Boolean): PairingOutcome =
        withTransport(setup.lockId, demo) { Pairing(it, phoneKey).pairOwner(setup) }

    /**
     * Jedna czynność to jedno połączenie: skan, połączenie, komendy, rozłączenie.
     * Zamek i tak zrywa połączenie po 30 s, a tak nikt nie trzyma go bez potrzeby.
     */
    suspend fun <T> withSession(lock: PairedLock, block: suspend LockSession.() -> T): T =
        withTransport(lock.lockId, lock.demo) { LockSession(it, phoneKey, lock.credentials).block() }

    private suspend fun <T> withTransport(lockId: LockId, demo: Boolean, block: suspend (LockTransport) -> T): T =
        // Poza wątkiem UI: podpis w Keystore i Bluetooth potrafią chwilę trwać.
        withContext(Dispatchers.IO) {
            val transport = (if (demo) demoConnector else ble).connect(lockId)
            try {
                block(transport)
            } finally {
                withContext(NonCancellable) { transport.close() }
            }
        }

    private companion object {
        const val KEY_LOCKS = "locks"
        const val DEMO_DELAY_MS = 300L
    }
}
