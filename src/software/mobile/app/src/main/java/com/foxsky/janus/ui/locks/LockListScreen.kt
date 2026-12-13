package com.foxsky.janus.ui.locks

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExtendedFloatingActionButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.tooling.preview.Preview
import com.foxsky.janus.ui.theme.JanusTheme

/**
 * Ekran „Moje zamki” z tablicy. Na razie pusty stan: lista zamków i
 * dodawanie zamka dojdą z warstwami session/ i data/ (krok 3 i 4).
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LockListScreen(onAddLock: () -> Unit) {
    Scaffold(
        topBar = { TopAppBar(title = { Text("Moje zamki") }) },
        floatingActionButton = {
            ExtendedFloatingActionButton(onClick = onAddLock) { Text("+ Dodaj zamek") }
        },
    ) { padding ->
        Box(
            modifier = Modifier
                .fillMaxSize()
                .padding(padding),
            contentAlignment = Alignment.Center,
        ) {
            Text("Nie masz jeszcze żadnego zamka.", style = MaterialTheme.typography.bodyLarge)
        }
    }
}

@Preview
@Composable
private fun LockListScreenPreview() {
    JanusTheme {
        LockListScreen(onAddLock = {})
    }
}
