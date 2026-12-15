package com.foxsky.janus.ui.users

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.foxsky.janus.JanusApplication
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.protocol.AddUserArgs
import com.foxsky.janus.protocol.KeyQr
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.ui.label
import com.foxsky.janus.ui.message
import com.foxsky.janus.ui.qr.QrCode
import com.foxsky.janus.ui.qr.scanQr
import com.foxsky.janus.ui.userMessage
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

/**
 * Dodanie telefonu do zamka (protocol.md, „Kody QR między telefonami”):
 * klucz z ekranu nowego telefonu → ADD_USER → zaproszenie na tym ekranie.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AddUserScreen(app: JanusApplication, paired: PairedLock, onDone: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var keyText by remember { mutableStateOf("") }
    val key = remember(keyText) {
        try {
            KeyQr.parse(keyText.trim())
        } catch (e: ProtocolException) {
            null
        }
    }
    var name by remember(key) { mutableStateOf(key?.name.orEmpty()) }
    var role by remember { mutableStateOf(Role.USER) }
    var invite by remember { mutableStateOf<String?>(null) }    // treść QR po udanym ADD_USER
    var busy by remember { mutableStateOf(false) }
    var message by remember { mutableStateOf<String?>(null) }
    val nameOk = name.trim().toByteArray(Charsets.UTF_8).size <= Proto.NAME_MAX_LEN
    // ADMIN może dodać tylko USER-a, więc wybór roli widzi wyłącznie OWNER.
    val roles = listOf(Role.USER, Role.ADMIN).filter { paired.role.canManage(it) }

    fun add(newKey: KeyQr) {
        busy = true
        message = null
        scope.launch {
            try {
                val res = app.withSession(paired) { addUser(AddUserArgs(newKey.pk, role, name.trim())) }
                if (res.result == ResultCode.OK) {
                    invite = paired.inviteFor(res.addedUserId!!, role).format()
                } else {
                    message = res.result.message()
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = e.userMessage()
            }
            busy = false
        }
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Dodaj użytkownika") },
                navigationIcon = { TextButton(onClick = onDone, enabled = !busy) { Text("Wróć") } },
            )
        },
    ) { padding ->
        Column(
            modifier = Modifier.fillMaxSize().padding(padding).padding(16.dp).verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            val code = invite
            if (code == null) {
                Text("1. Klucz nowego telefonu", style = MaterialTheme.typography.titleMedium)
                Text(
                    "Na nowym telefonie otwórz „Mój klucz” i zeskanuj kod z jego ekranu. " +
                        "Dodawaj tylko telefon, który masz przed sobą.",
                    style = MaterialTheme.typography.bodyMedium,
                )
                OutlinedButton(
                    onClick = { scanQr(context, onText = { keyText = it }, onError = { message = it }) },
                    enabled = !busy,
                ) { Text("Zeskanuj klucz") }
                OutlinedTextField(
                    value = keyText,
                    onValueChange = { keyText = it },
                    label = { Text("albo wklej treść kodu (JANUSKEY1:…)") },
                    isError = keyText.isNotBlank() && key == null,
                    singleLine = true,
                    enabled = !busy,
                    modifier = Modifier.fillMaxWidth(),
                )
                if (key != null) {
                    Text("2. Nazwa i rola", style = MaterialTheme.typography.titleMedium)
                    OutlinedTextField(
                        value = name,
                        onValueChange = { name = it },
                        label = { Text("Nazwa na liście użytkowników") },
                        isError = !nameOk,
                        supportingText = if (!nameOk) {
                            { Text("Najwyżej ${Proto.NAME_MAX_LEN} bajtów (polskie litery zajmują po 2).") }
                        } else null,
                        singleLine = true,
                        enabled = !busy,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    if (roles.size > 1) {
                        roles.forEach { r ->
                            Row(verticalAlignment = Alignment.CenterVertically) {
                                RadioButton(selected = role == r, onClick = { role = r }, enabled = !busy)
                                Text(r.label() + if (r == Role.ADMIN) " (dodaje i usuwa użytkowników)" else "")
                            }
                        }
                    }
                    Button(onClick = { add(key) }, enabled = !busy && nameOk) { Text("Dodaj do zamka") }
                }
            } else {
                Text("3. Zaproszenie", style = MaterialTheme.typography.titleMedium)
                Text(
                    "Telefon jest już w zamku. Na nowym telefonie wybierz „Mój klucz” → " +
                        "„Zeskanuj zaproszenie” i zeskanuj ten kod. Kod nie zawiera nic tajnego, " +
                        "a później pokaże go też dotknięcie użytkownika na liście.",
                    style = MaterialTheme.typography.bodyMedium,
                )
                QrCode(code, Modifier.fillMaxWidth())
                Button(onClick = onDone, modifier = Modifier.fillMaxWidth()) { Text("Gotowe") }
            }
            if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
            message?.let { Text(it, color = MaterialTheme.colorScheme.error) }
        }
    }
}
