package com.foxsky.janus.ui.add

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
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
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.foxsky.janus.JanusApplication
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.protocol.SetupQr
import com.foxsky.janus.session.PairingOutcome
import com.foxsky.janus.ui.message
import com.foxsky.janus.ui.userMessage
import com.google.mlkit.vision.barcode.common.Barcode
import com.google.mlkit.vision.codescanner.GmsBarcodeScannerOptions
import com.google.mlkit.vision.codescanner.GmsBarcodeScanning
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

/**
 * Ekran „Dodaj zamek” z tablicy: kod z naklejki, okno parowania na zamku,
 * parowanie i zapis zamku w telefonie. Kod można zeskanować albo wkleić
 * (np. z logu zamka, zanim jest wydrukowana naklejka).
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AddLockScreen(app: JanusApplication, onPaired: (LockId) -> Unit, onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var setupText by remember { mutableStateOf("") }
    var name by remember { mutableStateOf("Drzwi") }
    var busy by remember { mutableStateOf(false) }
    var message by remember { mutableStateOf<String?>(null) }
    val setup = remember(setupText) {
        try {
            SetupQr.parse(setupText.trim())
        } catch (e: ProtocolException) {
            null
        }
    }

    fun pair(qr: SetupQr, demo: Boolean) {
        busy = true
        message = null
        scope.launch {
            message = try {
                when (val outcome = app.pairOwner(qr, demo)) {
                    is PairingOutcome.Paired -> {
                        val lock = PairedLock(name.trim().ifEmpty { "Zamek" }, outcome.credentials, Role.OWNER, demo)
                        app.lockStore.put(lock)
                        onPaired(lock.lockId)
                        null
                    }
                    PairingOutcome.WindowClosed -> "Zamek nie jest w trybie parowania albo ma już właściciela. " +
                        "Przytrzymaj X2 przez 3 s i naciśnij „Paruj” w ciągu minuty."
                    is PairingOutcome.Rejected -> outcome.status.message()
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                e.userMessage()
            }
            busy = false
        }
    }

    // Skaner z Google Play: sam pokazuje podgląd aparatu, więc aplikacja nie
    // potrzebuje uprawnienia do aparatu.
    fun scan() {
        val options = GmsBarcodeScannerOptions.Builder().setBarcodeFormats(Barcode.FORMAT_QR_CODE).build()
        GmsBarcodeScanning.getClient(context, options).startScan()
            .addOnSuccessListener { barcode -> setupText = barcode.rawValue.orEmpty() }
            .addOnFailureListener { e -> message = "Skaner kodów niedostępny (${e.message})." }
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Dodaj zamek") },
                navigationIcon = { TextButton(onClick = onBack, enabled = !busy) { Text("Wróć") } },
            )
        },
    ) { padding ->
        Column(
            modifier = Modifier.fillMaxSize().padding(padding).padding(16.dp).verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text("1. Kod z naklejki", style = MaterialTheme.typography.titleMedium)
            Text("Naklejka jest wewnątrz obudowy zamka.", style = MaterialTheme.typography.bodyMedium)
            OutlinedButton(onClick = ::scan, enabled = !busy) { Text("Zeskanuj kod QR") }
            OutlinedTextField(
                value = setupText,
                onValueChange = { setupText = it },
                label = { Text("albo wklej treść kodu (JANUS1:…)") },
                isError = setupText.isNotBlank() && setup == null,
                supportingText = if (setupText.isNotBlank() && setup == null) {
                    { Text("To nie jest kod z naklejki zamka Janus.") }
                } else null,
                singleLine = true,
                enabled = !busy,
                modifier = Modifier.fillMaxWidth(),
            )
            OutlinedTextField(
                value = name,
                onValueChange = { name = it },
                label = { Text("Nazwa zamka w telefonie") },
                singleLine = true,
                enabled = !busy,
                modifier = Modifier.fillMaxWidth(),
            )

            Text("2. Parowanie", style = MaterialTheme.typography.titleMedium)
            Text(
                "Przytrzymaj przycisk X2 na zamku przez 3 s, a potem naciśnij „Paruj”. " +
                    "Zamek czeka minutę i przyjmuje tylko pierwszego właściciela.",
                style = MaterialTheme.typography.bodyMedium,
            )
            Button(onClick = { setup?.let { pair(it, demo = false) } }, enabled = setup != null && !busy) {
                Text("Paruj")
            }
            if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
            message?.let { Text(it, color = MaterialTheme.colorScheme.error) }

            HorizontalDivider()
            TextButton(onClick = { pair(app.newDemoLock(), demo = true) }, enabled = !busy) {
                Text("Dodaj zamek demo (bez płytki)")
            }
            Text(
                "Symulowany zamek w pamięci telefonu, z tym samym protokołem co prawdziwy. " +
                    "Znika po zamknięciu aplikacji.",
                style = MaterialTheme.typography.bodySmall,
            )
        }
    }
}
