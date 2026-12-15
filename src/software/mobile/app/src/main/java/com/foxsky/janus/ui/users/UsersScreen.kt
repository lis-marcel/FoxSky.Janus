package com.foxsky.janus.ui.users

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExtendedFloatingActionButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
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
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.foxsky.janus.JanusApplication
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.protocol.UserEntry
import com.foxsky.janus.session.CommandResult
import com.foxsky.janus.session.LockSession
import com.foxsky.janus.ui.label
import com.foxsky.janus.ui.message
import com.foxsky.janus.ui.qr.QrCode
import com.foxsky.janus.ui.userMessage
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

/**
 * Ekran „Użytkownicy” z tablicy, dla OWNER i ADMIN: lista z zamka (LIST_USERS)
 * i usuwanie (REMOVE_USER). Lista jest zawsze świeża z zamka, bo telefon nie
 * wie, co w międzyczasie zmienił inny administrator. Dotknięcie użytkownika
 * pokazuje jego zaproszenie jeszcze raz.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun UsersScreen(app: JanusApplication, paired: PairedLock, onAddUser: () -> Unit, onBack: () -> Unit) {
    val scope = rememberCoroutineScope()
    var users by remember { mutableStateOf<List<UserEntry>?>(null) }
    var busy by remember { mutableStateOf(false) }
    var message by remember { mutableStateOf<String?>(null) }
    var toRemove by remember { mutableStateOf<UserEntry?>(null) }
    var selected by remember { mutableStateOf<UserEntry?>(null) }

    /** Opcjonalna zmiana, a po niej LIST_USERS w tym samym połączeniu. */
    fun refresh(change: (suspend LockSession.() -> CommandResult)? = null) {
        busy = true
        message = null
        scope.launch {
            try {
                val (changed, list) = app.withSession(paired) { change?.invoke(this) to listUsers() }
                val refused = changed?.takeIf { it.result != ResultCode.OK } ?: list.takeIf { it.result != ResultCode.OK }
                message = refused?.result?.message()
                list.users?.let { users = it }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = e.userMessage()
            }
            busy = false
        }
    }

    LaunchedEffect(paired.lockId) { refresh() }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Użytkownicy") },
                navigationIcon = { TextButton(onClick = onBack) { Text("Wróć") } },
            )
        },
        floatingActionButton = {
            if (!busy && (users?.size ?: Proto.MAX_USERS) < Proto.MAX_USERS) {
                ExtendedFloatingActionButton(onClick = onAddUser) { Text("+ Dodaj użytkownika") }
            }
        },
    ) { padding ->
        Column(Modifier.fillMaxSize().padding(padding)) {
            if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
            message?.let { Text(it, color = MaterialTheme.colorScheme.error, modifier = Modifier.padding(16.dp)) }
            users?.let {
                Text(
                    "Zajęte miejsca: ${it.size} z ${Proto.MAX_USERS}",
                    style = MaterialTheme.typography.bodyMedium,
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
                )
            }
            LazyColumn(Modifier.fillMaxSize()) {
                items(users.orEmpty(), key = { it.userId }) { user ->
                    val me = user.userId == paired.credentials.userId
                    // Zaproszenie ma sens dla każdego poza właścicielem (z parowania) i tym telefonem.
                    val invitable = user.role != Role.OWNER && !me
                    ListItem(
                        headlineContent = { Text(user.displayName() + if (me) " (ten telefon)" else "") },
                        supportingContent = { Text("${user.role.label()} · numer ${user.userId}") },
                        trailingContent = {
                            // Przycisk tylko tam, gdzie zamek się zgodzi; i tak rozstrzyga zamek.
                            if (paired.role.canManage(user.role)) {
                                TextButton(onClick = { toRemove = user }, enabled = !busy) { Text("Usuń") }
                            }
                        },
                        modifier = if (invitable) Modifier.clickable { selected = user } else Modifier,
                    )
                    HorizontalDivider()
                }
            }
        }
    }

    selected?.let { user ->
        // Zaproszenie da się odtworzyć z samej listy: zawiera dane zamka oraz numer
        // i rolę z LIST_USERS, a nic tajnego. Wystarczy, gdy pierwsze nie zostało zeskanowane.
        AlertDialog(
            onDismissRequest = { selected = null },
            title = { Text("Zaproszenie: ${user.displayName()}") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    Text("Na telefonie tej osoby: „Mój klucz” → „Zeskanuj zaproszenie”.")
                    QrCode(paired.inviteFor(user.userId, user.role).format(), Modifier.fillMaxWidth())
                }
            },
            confirmButton = { TextButton(onClick = { selected = null }) { Text("Zamknij") } },
        )
    }

    toRemove?.let { user ->
        AlertDialog(
            onDismissRequest = { toRemove = null },
            title = { Text("Usunąć: ${user.displayName()}?") },
            text = { Text("Ten telefon przestanie otwierać zamek od razu. Żeby wrócić, trzeba go dodać od nowa.") },
            confirmButton = {
                TextButton(onClick = {
                    toRemove = null
                    refresh { removeUser(user.userId) }
                }) { Text("Usuń") }
            },
            dismissButton = { TextButton(onClick = { toRemove = null }) { Text("Anuluj") } },
        )
    }
}

/** OWNER z parowania nie ma nazwy (PAIR_REQ jej nie przenosi). */
private fun UserEntry.displayName(): String = when {
    name.isNotEmpty() -> name
    role == Role.OWNER -> "Właściciel"
    else -> "Bez nazwy"
}
