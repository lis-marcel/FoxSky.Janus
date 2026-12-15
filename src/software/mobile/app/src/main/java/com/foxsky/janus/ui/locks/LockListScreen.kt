package com.foxsky.janus.ui.locks

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExtendedFloatingActionButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.foxsky.janus.data.PairedLock
import com.foxsky.janus.ui.label

/** Ekran „Moje zamki” z tablicy: lista zamków zapisanych w telefonie. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LockListScreen(
    locks: List<PairedLock>,
    onOpen: (PairedLock) -> Unit,
    onAddLock: () -> Unit,
    onMyKey: () -> Unit,
) {
    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Moje zamki") },
                actions = { TextButton(onClick = onMyKey) { Text("Mój klucz") } },
            )
        },
        floatingActionButton = {
            ExtendedFloatingActionButton(onClick = onAddLock) { Text("+ Dodaj zamek") }
        },
    ) { padding ->
        if (locks.isEmpty()) {
            Box(Modifier.fillMaxSize().padding(padding), contentAlignment = Alignment.Center) {
                Text(
                    "Nie masz jeszcze żadnego zamka. Dodaj go kodem z naklejki wewnątrz obudowy " +
                        "albo poproś administratora zamka o zaproszenie („Mój klucz”).",
                    style = MaterialTheme.typography.bodyLarge,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(32.dp),
                )
            }
        } else {
            LazyColumn(Modifier.fillMaxSize().padding(padding)) {
                items(locks, key = { it.lockId.hex }) { lock ->
                    ListItem(
                        headlineContent = { Text(lock.name) },
                        supportingContent = {
                            Text(lock.role.label() + if (lock.demo) " · zamek demo" else "")
                        },
                        modifier = Modifier.clickable { onOpen(lock) },
                    )
                    HorizontalDivider()
                }
            }
        }
    }
}
