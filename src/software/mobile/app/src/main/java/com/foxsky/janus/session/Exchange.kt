package com.foxsky.janus.session

import com.foxsky.janus.protocol.Frame
import com.foxsky.janus.protocol.FrameCodec
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.transport.LockTransport
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext

/*
 * Wspólne dla parowania i sesji: wymiana jednej ramki i reakcja na błędy.
 */

/**
 * Odpowiedź, której telefon nie może przypisać temu zamkowi: brak albo zły
 * podpis zamka, zły tag_L. Przyczyną może być inny zamek, uszkodzona ramka
 * albo napastnik; aplikacja traktuje je tak samo i niczego z takiej
 * odpowiedzi nie pokazuje.
 */
class UntrustedLockException(message: String) : Exception(message)

/** Na odpowiedź bez ruchu: weryfikacja i podpis ECDSA w zamku. Do sprawdzenia na płytce. */
internal const val RESPONSE_TIMEOUT_MS = 2_000L

/** protocol.md: na RESULT po LOCK i UNLOCK telefon czeka do 14 s, bo zamek odpowiada po ruchu (do 13 s). */
internal const val MOTION_TIMEOUT_MS = 14_000L

/** Kody, przy których zamek nie sprawdził podpisu albo go odrzucił: status to wtedy same zera. */
internal val UNVERIFIED_RESULTS = setOf(ResultCode.AUTH_FAILED, ResultCode.EXPIRED, ResultCode.LOCKED_OUT)

/** Jedna ramka i odpowiedź. Typ spoza [expected] to ramka niezgodna z protokołem. */
internal suspend fun LockTransport.request(
    type: MsgType,
    payload: ByteArray,
    timeoutMs: Long,
    vararg expected: MsgType,
): Frame {
    val reply = FrameCodec.decode(exchange(FrameCodec.encode(type, payload), timeoutMs))
    if (reply.type !in expected) throw ProtocolException("na ${type.name} zamek odpowiedział ${reply.type.name}")
    return reply
}

/**
 * Po każdym błędzie rozłączamy. Nie wiadomo wtedy, czy zamek odpowie jeszcze
 * na poprzednią ramkę, a protokół nie pozwala wysłać następnej przed
 * odpowiedzią. NonCancellable: rozłączenie ma się wykonać także wtedy, gdy
 * błędem jest anulowanie (np. użytkownik zamknął ekran).
 */
internal suspend inline fun <T> LockTransport.closeOnError(block: () -> T): T = try {
    block()
} catch (e: Throwable) {
    withContext(NonCancellable) { close() }
    throw e
}
