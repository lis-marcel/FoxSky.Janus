package com.foxsky.janus.ui.key

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.foxsky.janus.JanusApplication
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.protocol.InviteQr
import com.foxsky.janus.protocol.KeyQr
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Proto
import com.foxsky.janus.ui.qr.QrCode
import com.foxsky.janus.ui.qr.scanQr
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Ekran „Mój klucz” z tablicy, dla telefonu dołączającego do cudzego zamka:
 * pokazuje klucz publiczny telefonu jako QR, a potem przyjmuje zaproszenie.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun MyKeyScreen(app: JanusApplication, onJoined: (LockId) -> Unit, onBack: () -> Unit) {
    val context = LocalContext.current
    var publicKey by remember { mutableStateOf<ByteArray?>(null) }
    var name by remember { mutableStateOf("") }
    var inviteText by remember { mutableStateOf("") }
    var message by remember { mutableStateOf<String?>(null) }
    val nameOk = name.trim().toByteArray(Charsets.UTF_8).size <= Proto.NAME_MAX_LEN
    val keyText = remember(publicKey, name) {
        publicKey?.takeIf { nameOk }?.let { KeyQr(it, name.trim()).format() }
    }

    // Za pierwszym razem Keystore generuje klucz, a to trwa chwilę: nie w wątku UI.
    LaunchedEffect(Unit) { publicKey = withContext(Dispatchers.IO) { app.phoneKey.publicKeyDer } }

    fun join(text: String) {
        message = try {
            val lock = PairedLock.fromInvite(InviteQr.parse(text.trim()))
            if (app.lockStore.find(lock.lockId) != null) {
                // Nie nadpisujemy działających danych cudzym albo starym zaproszeniem.
                "Ten zamek już jest w telefonie. Usuń go najpierw, jeśli chcesz zapisać go od nowa."
            } else {
                app.lockStore.put(lock)
                onJoined(lock.lockId)
                null
            }
        } catch (e: ProtocolException) {
            "To nie jest zaproszenie do zamka Janus (${e.message})."
        }
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Mój klucz") },
                navigationIcon = { TextButton(onClick = onBack) { Text("Wróć") } },
            )
        },
    ) { padding ->
        Column(
            modifier = Modifier.fillMaxSize().padding(padding).padding(16.dp).verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text("1. Pokaż klucz administratorowi", style = MaterialTheme.typography.titleMedium)
            Text(
                "Administrator zamka skanuje ten kod w „Użytkownicy” → „Dodaj użytkownika”. " +
                    "Kod zawiera tylko klucz publiczny tego telefonu i nazwę poniżej.",
                style = MaterialTheme.typography.bodyMedium,
            )
            OutlinedTextField(
                value = name,
                onValueChange = { name = it },
                label = { Text("Twoja nazwa (opcjonalnie)") },
                isError = !nameOk,
                supportingText = if (!nameOk) {
                    { Text("Najwyżej ${Proto.NAME_MAX_LEN} bajtów (polskie litery zajmują po 2).") }
                } else null,
                singleLine = true,
                modifier = Modifier.fillMaxWidth(),
            )
            when {
                keyText != null -> QrCode(keyText, Modifier.fillMaxWidth())
                publicKey == null -> CircularProgressIndicator()
            }

            Text("2. Zeskanuj zaproszenie", style = MaterialTheme.typography.titleMedium)
            Text(
                "Po dodaniu administrator pokaże zaproszenie. Zeskanuj je z jego ekranu, " +
                    "a zamek zapisze się w tym telefonie.",
                style = MaterialTheme.typography.bodyMedium,
            )
            Button(onClick = { scanQr(context, onText = ::join, onError = { message = it }) }) {
                Text("Zeskanuj zaproszenie")
            }
            OutlinedTextField(
                value = inviteText,
                onValueChange = { inviteText = it },
                label = { Text("albo wklej treść kodu (JANUSINV1:…)") },
                singleLine = true,
                modifier = Modifier.fillMaxWidth(),
            )
            OutlinedButton(onClick = { join(inviteText) }, enabled = inviteText.isNotBlank()) {
                Text("Zapisz zamek z wklejonego kodu")
            }
            message?.let { Text(it, color = MaterialTheme.colorScheme.error) }
        }
    }
}
