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
import com.foxsky.janus.ui.lock.LockScreen
import com.foxsky.janus.ui.locks.LockListScreen
import com.foxsky.janus.ui.theme.JanusTheme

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

/** Trzy ekrany nie potrzebują biblioteki nawigacji: wystarczy stan „który ekran” i obsługa „wstecz”. */
private sealed interface Screen {
    data object Locks : Screen
    data object AddLock : Screen
    data class Lock(val lockId: LockId) : Screen
}

@Composable
private fun JanusNavigation(app: JanusApplication) {
    var screen by remember { mutableStateOf<Screen>(Screen.Locks) }
    BackHandler(enabled = screen != Screen.Locks) { screen = Screen.Locks }

    when (val current = screen) {
        Screen.Locks -> {
            val locks by app.lockStore.locks.collectAsState()
            LockListScreen(
                locks = locks,
                onOpen = { screen = Screen.Lock(it.lockId) },
                onAddLock = { screen = Screen.AddLock },
            )
        }
        Screen.AddLock -> AddLockScreen(
            app = app,
            onPaired = { screen = Screen.Lock(it) },
            onBack = { screen = Screen.Locks },
        )
        is Screen.Lock -> {
            val paired = app.lockStore.find(current.lockId)
            if (paired != null) {
                LockScreen(app = app, paired = paired, onBack = { screen = Screen.Locks })
            } else {
                // Zamek usunięty z telefonu: wracamy do listy.
                LaunchedEffect(current) { screen = Screen.Locks }
            }
        }
    }
}
