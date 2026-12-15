package com.foxsky.janus.ui

import com.foxsky.janus.protocol.LockState
import com.foxsky.janus.protocol.LockStatus
import com.foxsky.janus.protocol.ProtocolException
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.session.UntrustedLockException
import com.foxsky.janus.transport.TransportException

/*
 * Teksty dla użytkownika w jednym miejscu: kody z protokołu zamieniamy na zdania
 * mówiące, co się stało i co zrobić. Czysty Kotlin, bez zasobów Androida.
 */

fun LockState.label(): String = when (this) {
    LockState.LOCKED -> "Zamknięty"
    LockState.UNLOCKED -> "Otwarty"
    LockState.JAMMED -> "Zacięty"
    LockState.FAULT -> "Awaria czujnika położenia"
    LockState.UNKNOWN -> "Położenie nieznane"
}

fun LockStatus.details(): String =
    "Bateria $batteryPercent %" + if (charging) " · ładowanie" else ""

fun Role.label(): String = when (this) {
    Role.OWNER -> "właściciel"
    Role.ADMIN -> "administrator"
    Role.USER -> "użytkownik"
}

fun ResultCode.message(): String = when (this) {
    ResultCode.OK -> "Gotowe."
    ResultCode.AUTH_FAILED -> "Zamek nie rozpoznał tego telefonu. Mógł zostać usunięty z listy."
    ResultCode.EXPIRED -> "Odpowiedź przyszła za późno. Spróbuj jeszcze raz."
    ResultCode.LOCKED_OUT -> "Po kilku błędnych próbach zamek chwilowo nie przyjmuje komend. Odczekaj chwilę."
    ResultCode.FORBIDDEN -> "Twoja rola na to nie pozwala."
    ResultCode.BAD_REQUEST -> "Zamek nie zrozumiał komendy. Czy aplikacja i zamek mają tę samą wersję protokołu?"
    ResultCode.BUSY -> "Zamek jest w ruchu. Spróbuj za chwilę."
    ResultCode.LOW_BATTERY -> "Bateria za słaba na ruch. Naładuj zamek."
    ResultCode.MOTION_FAILED -> "Gałka nie dojechała do końca. Sprawdź, czy rygiel się nie zacina."
    ResultCode.ABORTED -> "Ruch przerwany."
    ResultCode.USERS_FULL -> "Lista użytkowników jest pełna."
    ResultCode.USER_EXISTS -> "Ten telefon już jest na liście."
    ResultCode.NO_SUCH_USER -> "Nie ma takiego użytkownika."
    ResultCode.PAIRING_CLOSED -> "Zamek nie jest w trybie parowania albo ma już właściciela."
    ResultCode.INTERNAL_ERROR -> "Błąd wewnętrzny zamka."
}

/** Wyjątki z session/ i transport/ jako komunikat; szczegół techniczny w nawiasie, do testów. */
fun Throwable.userMessage(): String = when (this) {
    is TransportException -> "Brak połączenia z zamkiem ($message)."
    is UntrustedLockException ->
        "Odpowiedź nie pochodzi od tego zamka, więc została odrzucona ($message)."
    is ProtocolException -> "Zamek odpowiedział niezgodnie z protokołem ($message)."
    else -> "Nieoczekiwany błąd: ${message ?: javaClass.simpleName}."
}
