package com.foxsky.janus

import android.content.pm.PackageManager
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.transport.BleConnector
import com.foxsky.janus.ui.add.AddLockScreen
import com.foxsky.janus.ui.key.MyKeyScreen
import com.foxsky.janus.ui.lock.LockScreen
import com.foxsky.janus.ui.locks.LockListScreen
import com.foxsky.janus.ui.theme.JanusTheme
import com.foxsky.janus.ui.users.AddUserScreen
import com.foxsky.janus.ui.users.UsersScreen

/** Jedyna aktywność: prosi o uprawnienia BLE i pokazuje ekrany Compose. */
class MainActivity : ComponentActivity() {
    // Odmowa niczego tu nie blokuje: BleConnector zgłosi brak uprawnień przy połączeniu,
    // a tryb demo działa i bez nich.
    private val askPermissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {}

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        val missing = BleConnector.PERMISSIONS.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isNotEmpty()) askPermissions.launch(missing.toTypedArray())

        val app = application as JanusApplication
        setContent {
            JanusTheme { JanusNavigation(app) }
        }
    }
}

/** Kilka ekranów nie potrzebuje biblioteki nawigacji: wystarczy stan „który ekran” i obsługa „wstecz”. */
private sealed interface Screen {
    data object Locks : Screen
    data object AddLock : Screen
    data object MyKey : Screen

    /** Ekrany jednego zamka. */
    sealed interface ForLock : Screen {
        val lockId: LockId
    }

    data class Lock(override val lockId: LockId) : ForLock
    data class Users(override val lockId: LockId) : ForLock
    data class AddUser(override val lockId: LockId) : ForLock
}

/** Dokąd prowadzi „wstecz”. */
private fun Screen.back(): Screen = when (this) {
    Screen.Locks, Screen.AddLock, Screen.MyKey, is Screen.Lock -> Screen.Locks
    is Screen.Users -> Screen.Lock(lockId)
    is Screen.AddUser -> Screen.Users(lockId)
}

@Composable
private fun JanusNavigation(app: JanusApplication) {
    var screen by remember { mutableStateOf<Screen>(Screen.Locks) }
    BackHandler(enabled = screen != Screen.Locks) { screen = screen.back() }

    when (val current = screen) {
        Screen.Locks -> {
            val locks by app.lockStore.locks.collectAsState()
            LockListScreen(
                locks = locks,
                onOpen = { screen = Screen.Lock(it.lockId) },
                onAddLock = { screen = Screen.AddLock },
                onMyKey = { screen = Screen.MyKey },
            )
        }
        Screen.AddLock -> AddLockScreen(
            app = app,
            onPaired = { screen = Screen.Lock(it) },
            onBack = { screen = Screen.Locks },
        )
        Screen.MyKey -> MyKeyScreen(
            app = app,
            onJoined = { screen = Screen.Lock(it) },
            onBack = { screen = Screen.Locks },
        )
        is Screen.ForLock -> {
            val paired = app.lockStore.find(current.lockId)
            if (paired == null) {
                // Zamek usunięty z telefonu: wracamy do listy.
                LaunchedEffect(current) { screen = Screen.Locks }
            } else {
                when (current) {
                    is Screen.Lock -> LockScreen(
                        app = app,
                        paired = paired,
                        onUsers = { screen = Screen.Users(paired.lockId) },
                        onBack = { screen = current.back() },
                    )
                    is Screen.Users -> UsersScreen(
                        app = app,
                        paired = paired,
                        onAddUser = { screen = Screen.AddUser(paired.lockId) },
                        onBack = { screen = current.back() },
                    )
                    is Screen.AddUser -> AddUserScreen(app = app, paired = paired, onDone = { screen = current.back() })
                }
            }
        }
    }
}
