package com.foxsky.janus.ui.qr

import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.InviteQr
import com.foxsky.janus.protocol.KeyQr
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.Role
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.RGBLuminanceSource
import com.google.zxing.common.BitMatrix
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class QrMatrixTest {
    /**
     * Obraz kodu (moduły po 4 piksele, biały margines 4 modułów) i odczyt ZXing.
     * PURE_BARCODE: odczyt bez szukania kodu na zdjęciu. Szukanie robi w telefonie
     * skaner Google, a tu sprawdzamy tylko treść i rozmiar. Detektor ZXing na
     * idealnie ostrym, sztucznym obrazie myli się w ok. 3 % kodów, więc test
     * z nim byłby losowy.
     */
    private fun decode(matrix: BitMatrix): String {
        val scale = 4
        val quiet = 4
        val side = (matrix.width + 2 * quiet) * scale
        val pixels = IntArray(side * side) { i ->
            val x = (i % side) / scale - quiet
            val y = (i / side) / scale - quiet
            val dark = x in 0 until matrix.width && y in 0 until matrix.height && matrix[x, y]
            if (dark) 0xFF000000.toInt() else 0xFFFFFFFF.toInt()
        }
        val bitmap = BinaryBitmap(HybridBinarizer(RGBLuminanceSource(side, side, pixels)))
        return QRCodeReader().decode(bitmap, mapOf(DecodeHintType.PURE_BARCODE to true)).text
    }

    @Test
    fun longestInviteFitsVersion10AndReadsBack() {
        // Nazwa zamka na cały limit 32 B, więc to najdłuższe możliwe zaproszenie.
        val lockPk = SoftwareEcKey.generate().publicKeyDer
        val invite = InviteQr(LockId("0123456789ABCDEF"), 8, Role.ADMIN, lockPk, "x".repeat(32))
        val text = invite.format()
        assertEquals(280, text.length)
        val matrix = QrMatrix.encode(text)
        assertTrue("${matrix.width} modułów", matrix.width <= 57)
        assertEquals(text, decode(matrix))
    }

    @Test
    fun keyCodeReadsBack() {
        val text = KeyQr(SoftwareEcKey.generate().publicKeyDer, "Ania Żółć").format()
        assertEquals(text, decode(QrMatrix.encode(text)))
    }
}
