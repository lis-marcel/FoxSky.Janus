package com.foxsky.janus.ui.lock

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.foxsky.janus.JanusApplication
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.protocol.LockStatus
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.session.CommandResult
import com.foxsky.janus.session.LockSession
import com.foxsky.janus.ui.details
import com.foxsky.janus.ui.label
import com.foxsky.janus.ui.message
import com.foxsky.janus.ui.userMessage
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

/**
 * Ekran „Zamek” z tablicy: stan i przyciski Otwórz/Zamknij. Stan pobiera
 * po wejściu; zamek nie wysyła go sam, więc „Odśwież” pyta ponownie
 * (np. po ręcznym przekręceniu gałki).
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LockScreen(app: JanusApplication, paired: PairedLock, onUsers: () -> Unit, onBack: () -> Unit) {
    val scope = rememberCoroutineScope()
    var status by remember { mutableStateOf<LockStatus?>(null) }
    var busy by remember { mutableStateOf(false) }
    var message by remember { mutableStateOf<String?>(null) }
    var confirmRemove by remember { mutableStateOf(false) }

    /** Jedna komenda = jedno połączenie (JanusApplication.withSession). */
    fun send(command: suspend LockSession.() -> CommandResult) {
        busy = true
        message = null
        scope.launch {
            try {
                val res = app.withSession(paired, command)
                res.status?.let { status = it }      // null: zamek nie zweryfikował telefonu
                message = if (res.result == ResultCode.OK) null else res.result.message()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = e.userMessage()
            }
            busy = false
        }
    }

    LaunchedEffect(paired.lockId) { send { getStatus() } }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(paired.name) },
                navigationIcon = { TextButton(onClick = onBack) { Text("Wróć") } },
                actions = { TextButton(onClick = { confirmRemove = true }, enabled = !busy) { Text("Usuń") } },
            )
        },
    ) { padding ->
        Column(
            modifier = Modifier.fillMaxSize().padding(padding).padding(24.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(status?.lock?.label() ?: "Stan nieznany", style = MaterialTheme.typography.headlineMedium)
            status?.let { Text(it.details(), style = MaterialTheme.typography.bodyLarge) }

            Row(horizontalArrangement = Arrangement.spacedBy(16.dp), modifier = Modifier.fillMaxWidth()) {
                Button(onClick = { send { unlock() } }, enabled = !busy, modifier = Modifier.weight(1f)) {
                    Text("Otwórz")
                }
                Button(onClick = { send { lock() } }, enabled = !busy, modifier = Modifier.weight(1f)) {
                    Text("Zamknij")
                }
            }
            OutlinedButton(onClick = { send { getStatus() } }, enabled = !busy) { Text("Odśwież") }
            // USER nie ma LIST_USERS ani ADD_USER, więc tego ekranu nie zobaczy.
            if (paired.role != Role.USER) {
                OutlinedButton(onClick = onUsers, enabled = !busy) { Text("Użytkownicy") }
            }

            if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
            message?.let { Text(it, color = MaterialTheme.colorScheme.error) }

            Text(
                "Ten telefon: ${paired.role.label()}, numer ${paired.credentials.userId}" +
                    if (paired.demo) " · zamek demo" else "",
                style = MaterialTheme.typography.bodySmall,
            )
        }
    }

    if (confirmRemove) {
        AlertDialog(
            onDismissRequest = { confirmRemove = false },
            title = { Text("Usunąć zamek z telefonu?") },
            text = {
                Text(
                    "Zamek nadal będzie znał ten telefon. Z zamka usuwa go właściciel " +
                        "(lista użytkowników) albo reset przyciskami na zamku.",
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    app.lockStore.remove(paired.lockId)
                    onBack()
                }) { Text("Usuń") }
            },
            dismissButton = { TextButton(onClick = { confirmRemove = false }) { Text("Anuluj") } },
        )
    }
}
