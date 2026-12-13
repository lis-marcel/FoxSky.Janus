# Janus – aplikacja Android

Kotlin, Jetpack Compose, minSdk 31 (Android 12), AGP 9.3 z wbudowanym Kotlinem 2.4.0.

## Struktura (`app/src/main/java/com/foxsky/janus/`)

| Pakiet | Rola | Stan |
|---|---|---|
| `protocol/` | ramki, wiadomości, bajty pod podpisem, kody QR wg `../protocol.md`; czysty Kotlin | gotowe, testy |
| `crypto/` | weryfikacja podpisu, HMAC, nonce, interfejs `PhoneKey`; tylko API platformy | gotowe, testy |
| `session/` | parowanie i sesja HELLO → CHALLENGE → COMMAND → RESULT; symulowany zamek | krok 3 |
| `transport/` | `LockTransport`: BLE (Kable) i symulowany zamek | krok 3 i 5 |
| `data/` | zapamiętane zamki (DataStore) | krok 4 |
| `ui/` | ekrany Compose z tablicy, motyw | zaczęte: motyw, pusty „Moje zamki” |

`protocol/`, `crypto/` i `session/` nie zależą od Androida, więc testujemy je na PC (`app/src/test`). To one odpowiadają za bezpieczeństwo.

## Budowanie i testy
- Aplikacja: Run w Android Studio albo `gradlew assembleDebug`.
- Testy na PC: prawy klik na `app/src/test` → Run Tests albo `gradlew testDebugUnitTest`.

## Uprawnienia
- `BLUETOOTH_SCAN` z `neverForLocation`: skanowanie reklam zamka bez uprawnienia do lokalizacji.
- `BLUETOOTH_CONNECT`: połączenie GATT.
- Kopia zapasowa wyłączona (`allowBackup="false"`): klucz z Keystore do niej nie trafia, więc odtworzone zamki i tak nie dałyby się otworzyć.

## Biblioteki (dochodzą w krokach, w których są potrzebne)
- teraz: Compose UI 1.12.1, Material 3 1.4.0, activity-compose 1.13.0;
- potem: Kable (BLE), Google code scanner (odczyt QR bez uprawnienia do aparatu), ZXing core (generowanie QR), DataStore, Navigation Compose.
