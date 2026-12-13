package com.foxsky.janus

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import com.foxsky.janus.ui.locks.LockListScreen
import com.foxsky.janus.ui.theme.JanusTheme

/**
 * Jedyna aktywność. Ekrany to funkcje Compose, przełączane nawigacją
 * (dojdzie razem z resztą ekranów z tablicy).
 */
class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            JanusTheme {
                LockListScreen(onAddLock = {})
            }
        }
    }
}
