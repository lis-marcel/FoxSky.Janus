@file:OptIn(ExperimentalUuidApi::class)

package com.foxsky.janus.transport

import android.Manifest
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.pm.PackageManager
import com.foxsky.janus.protocol.LockId
import com.juul.kable.Filter
import com.juul.kable.Peripheral
import com.juul.kable.Scanner
import com.juul.kable.State
import com.juul.kable.WriteType
import com.juul.kable.characteristicOf
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.uuid.ExperimentalUuidApi
import kotlin.uuid.Uuid

// protocol.md, „Transport”: usługa i dwie charakterystyki, MTU co najmniej 247.
private val SERVICE = Uuid.parse("3c450001-2df2-40f5-abf6-261be2810e24")
private val REQ = characteristicOf(SERVICE, Uuid.parse("3c450002-2df2-40f5-abf6-261be2810e24"))
private val RSP = characteristicOf(SERVICE, Uuid.parse("3c450003-2df2-40f5-abf6-261be2810e24"))
private const val MTU_MIN = 247
private const val ATT_HEADER_LEN = 3

/**
 * Połączenie BLE z jednym zamkiem. Ramka telefonu idzie zapisem z odpowiedzią
 * do REQ, odpowiedź zamka przychodzi powiadomieniem RSP. Bez parowania BLE
 * i szyfrowania łącza: bezpieczeństwo dają podpisy w session/, a ta klasa
 * tylko przenosi bajty, jak ble_link po stronie zamka.
 */
class BleTransport internal constructor(
    private val peripheral: Peripheral,
    private val responses: Channel<ByteArray>,
) : LockTransport {
    @Volatile
    private var open = true

    override suspend fun exchange(frame: ByteArray, timeoutMs: Long): ByteArray {
        if (!open) throw TransportException("połączenie zamknięte")
        // Na każdą ramkę zamek wysyła jedną odpowiedź. Coś, co już leży w kolejce,
        // to spóźniona odpowiedź na poprzednią ramkę: wyrzucamy, żeby jej nie pomylić.
        while (responses.tryReceive().isSuccess) Unit
        val reply = try {
            withTimeoutOrNull(timeoutMs) {
                peripheral.write(REQ, frame, WriteType.WithResponse)
                responses.receiveCatching()
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            close()
            throw TransportException("zapis do zamka się nie udał", e)
        }
        if (reply == null) {
            close()
            throw TransportException("zamek nie odpowiedział w $timeoutMs ms")
        }
        reply.getOrNull()?.let { return it }
        // Kolejka zamknięta: zamek się rozłączył (zła ramka, limit 30 s, zasięg).
        close()
        throw TransportException("zamek zerwał połączenie")
    }

    override suspend fun close() {
        if (!open) return
        open = false
        withContext(NonCancellable) {
            try {
                peripheral.disconnect()
            } finally {
                peripheral.close()
            }
        }
    }
}

/** Znajduje zamek po `lock_id` z reklamy i nawiązuje połączenie. */
class BleConnector(private val context: Context) : LockConnector {

    override suspend fun connect(lockId: LockId): LockTransport {
        checkReady()
        // Zamek wysyła w reklamie Service Data: UUID usługi ‖ lock_id. Filtr działa
        // w systemie, więc aplikacja nie dostaje reklam innych zamków ani urządzeń.
        val scanner = Scanner {
            filters { match { serviceData = listOf(Filter.ServiceData(SERVICE, lockId.bytes)) } }
        }
        val advertisement = try {
            withTimeoutOrNull(SCAN_TIMEOUT_MS) { scanner.advertisements.first() }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            throw TransportException("skanowanie BLE się nie udało", e)
        } ?: throw TransportException("nie widać zamka; jest w zasięgu i ma zasilanie?")
        return open(Peripheral(advertisement))     // Kable sam prosi o MTU 517 przed odkryciem usług
    }

    private suspend fun open(peripheral: Peripheral): BleTransport {
        try {
            val connection = withTimeoutOrNull(CONNECT_TIMEOUT_MS) { peripheral.connect() }
                ?: throw TransportException("połączenie trwało za długo")
            // Zamek zrywa połączenie, gdy MTU < 247, więc sprawdzamy to od razu,
            // zamiast dostać niejasne zerwanie przy pierwszej ramce.
            val mtu = peripheral.maximumWriteValueLengthForType(WriteType.WithResponse) + ATT_HEADER_LEN
            if (mtu < MTU_MIN) throw TransportException("MTU $mtu, a protokół wymaga $MTU_MIN")

            val responses = Channel<ByteArray>(Channel.UNLIMITED)
            val subscribed = CompletableDeferred<Unit>()
            connection.launch {
                try {
                    // onSubscription: Kable woła je po włączeniu powiadomień (zapisie CCCD).
                    peripheral.observe(RSP, onSubscription = { subscribed.complete(Unit) })
                        .collect { responses.send(it) }
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    responses.close(e)
                }
            }
            // Strumień observe przetrwałby rozłączenie, więc o zerwaniu mówi stan
            // połączenia: zamknięta kolejka budzi exchange czekający na odpowiedź.
            peripheral.scope.launch {
                peripheral.state.first { it is State.Disconnected }
                responses.close()
            }
            // Przed pierwszą ramką powiadomienia muszą być włączone, inaczej zamek zerwie.
            withTimeoutOrNull(SUBSCRIBE_TIMEOUT_MS) { subscribed.await() }
                ?: throw TransportException("nie udało się włączyć powiadomień RSP")
            return BleTransport(peripheral, responses)
        } catch (e: Exception) {
            withContext(NonCancellable) {
                try {
                    peripheral.disconnect()
                } finally {
                    peripheral.close()
                }
            }
            throw if (e is TransportException || e is CancellationException) e
            else TransportException("połączenie z zamkiem się nie udało", e)
        }
    }

    /** Lepszy komunikat niż wyjątek z głębi systemu, gdy brak uprawnień albo Bluetooth jest wyłączony. */
    private fun checkReady() {
        if (PERMISSIONS.any { context.checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }) {
            throw TransportException("brak uprawnień Bluetooth; zezwól aplikacji w ustawieniach")
        }
        val adapter = context.getSystemService(BluetoothManager::class.java)?.adapter
        if (adapter == null || !adapter.isEnabled) throw TransportException("Bluetooth jest wyłączony")
    }

    companion object {
        /** Uprawnienia z manifestu, o które prosi MainActivity. */
        val PERMISSIONS = arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)

        // Zamek nadaje reklamę co 200 ms, ale system oddaje wyniki skanowania z opóźnieniem.
        private const val SCAN_TIMEOUT_MS = 10_000L
        private const val CONNECT_TIMEOUT_MS = 10_000L
        private const val SUBSCRIBE_TIMEOUT_MS = 3_000L
    }
}
