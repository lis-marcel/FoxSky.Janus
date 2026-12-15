package com.foxsky.janus.ui.qr

import com.google.zxing.BarcodeFormat
import com.google.zxing.EncodeHintType
import com.google.zxing.common.BitMatrix
import com.google.zxing.qrcode.QRCodeWriter
import com.google.zxing.qrcode.decoder.ErrorCorrectionLevel

/**
 * Moduły kodu QR (czarne i białe kwadraty) dla treści z protocol.md.
 * Czysty Kotlin z ZXing, więc da się go sprawdzić testem na PC.
 */
object QrMatrix {
    /**
     * Bez marginesu: strefę ciszy dokłada ekran, rysując kod na białym tle.
     * Poziom korekcji M (ok. 15 %): najdłuższe zaproszenie (280 znaków) daje
     * kod 57 × 57 modułów, łatwy do zeskanowania z ekranu. Wyższy poziom
     * zrobiłby kod gęstszy, a ekran nie brudzi się jak naklejka.
     */
    fun encode(text: String): BitMatrix = QRCodeWriter().encode(
        text,
        BarcodeFormat.QR_CODE,
        0,
        0,
        mapOf(EncodeHintType.MARGIN to 0, EncodeHintType.ERROR_CORRECTION to ErrorCorrectionLevel.M),
    )
}
