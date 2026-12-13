package com.foxsky.janus.protocol

/** Ramka: `ver u8 | type u8 | len u16 (LE) | payload[len]` (protocol.md, „Transport”). */
class Frame(val type: MsgType, val payload: ByteArray)

object FrameCodec {
    private const val MAX_PAYLOAD = 0xFFFF   // tyle mieści pole len

    fun encode(type: MsgType, payload: ByteArray): ByteArray {
        if (payload.size > MAX_PAYLOAD) throw ProtocolException("payload ${payload.size} B nie mieści się w polu len")
        val header = u8Bytes(Proto.VERSION, type.code, payload.size and 0xFF, payload.size ushr 8)
        return concat(header, payload)
    }

    /**
     * Odrzuca ramkę ze złą wersją, nieznanym typem albo polem len niezgodnym
     * z rzeczywistą długością. Jedna ramka to jedno powiadomienie BLE, więc len
     * musi się zgadzać dokładnie: nie sklejamy ramek z kilku powiadomień.
     */
    fun decode(frame: ByteArray): Frame {
        if (frame.size < Proto.HEADER_LEN) {
            throw ProtocolException("ramka ma ${frame.size} B, mniej niż nagłówek")
        }
        val ver = frame[0].u8()
        if (ver != Proto.VERSION) throw ProtocolException("nieobsługiwana wersja ramki $ver")
        val type = MsgType.fromCode(frame[1].u8())
        val len = frame[2].u8() or (frame[3].u8() shl 8)
        if (len != frame.size - Proto.HEADER_LEN) {
            throw ProtocolException("pole len = $len, a payload ma ${frame.size - Proto.HEADER_LEN} B")
        }
        return Frame(type, frame.copyOfRange(Proto.HEADER_LEN, frame.size))
    }
}
