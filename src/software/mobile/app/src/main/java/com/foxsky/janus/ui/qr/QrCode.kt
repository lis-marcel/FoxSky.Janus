package com.foxsky.janus.ui.qr

import android.content.Context
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import com.google.mlkit.vision.barcode.common.Barcode
import com.google.mlkit.vision.codescanner.GmsBarcodeScannerOptions
import com.google.mlkit.vision.codescanner.GmsBarcodeScanning
import kotlin.math.floor

/**
 * Kod QR do pokazania na ekranie. Zawsze czarne na białym, także w ciemnym
 * motywie: skanery szukają ciemnych modułów na jasnym tle. Biały margines
 * to strefa ciszy, bez której skaner nie znajdzie krawędzi kodu.
 */
@Composable
fun QrCode(text: String, modifier: Modifier = Modifier) {
    val matrix = remember(text) { QrMatrix.encode(text) }
    Canvas(modifier.aspectRatio(1f).background(Color.White).padding(16.dp)) {
        // Całe piksele na moduł: przy ułamkowych między modułami zostają
        // jasne szczeliny, które utrudniają skanowanie.
        val cell = floor(size.minDimension / matrix.width)
        val origin = (size.minDimension - cell * matrix.width) / 2
        for (y in 0 until matrix.height) {
            for (x in 0 until matrix.width) {
                if (matrix[x, y]) {
                    drawRect(Color.Black, Offset(origin + x * cell, origin + y * cell), Size(cell, cell))
                }
            }
        }
    }
}

/**
 * Skaner kodów z Google Play: sam pokazuje podgląd aparatu, więc aplikacja nie
 * potrzebuje uprawnienia do aparatu. Gdy użytkownik zamknie skaner, nic się nie dzieje.
 */
fun scanQr(context: Context, onText: (String) -> Unit, onError: (String) -> Unit) {
    val options = GmsBarcodeScannerOptions.Builder().setBarcodeFormats(Barcode.FORMAT_QR_CODE).build()
    GmsBarcodeScanning.getClient(context, options).startScan()
        .addOnSuccessListener { barcode -> onText(barcode.rawValue.orEmpty()) }
        .addOnFailureListener { e -> onError("Skaner kodów niedostępny (${e.message}).") }
}
