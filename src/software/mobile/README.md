# Janus – aplikacja Android

Kotlin, Jetpack Compose, minSdk 31 (Android 12), AGP 9.3 z wbudowanym Kotlinem 2.4.0.

## Struktura (`app/src/main/java/com/foxsky/janus/`)

| Pakiet | Rola | Stan |
|---|---|---|
| `protocol/` | ramki, wiadomości, bajty pod podpisem, kody QR wg `../protocol.md`; czysty Kotlin | gotowe, testy |
| `crypto/` | weryfikacja podpisu, HMAC, nonce; `PhoneKey`: klucz w Android Keystore (`KeystoreKey`) i programowy do testów | gotowe, testy |
| `session/` | parowanie (`Pairing`) i sesja HELLO → CHALLENGE → COMMAND → RESULT (`LockSession`); symulowany zamek (`FakeLock`) | gotowe, testy |
| `transport/` | `LockTransport`, `LockConnector`: BLE na Kable (`BleTransport`) i symulowany zamek | gotowe; BLE do sprawdzenia z płytką |
| `data/` | zapamiętane zamki (`LockStore`, SharedPreferences) | gotowe, testy |
| `ui/` | ekrany Compose z tablicy | „Moje zamki”, „Dodaj zamek”, „Zamek”; reszta później |

`protocol/`, `crypto/` i `session/` nie zależą od Androida, więc testujemy je na PC (`app/src/test`). To one odpowiadają za bezpieczeństwo.

## Symulowany zamek
`FakeLock` odtwarza w pamięci logikę firmware'u: `auth.c` (lista użytkowników, nonce, blokada po błędach, role, parowanie) i to, co `core` robi z ramką (BUSY, LOW_BATTERY, ruch, zamknięcie okna po parowaniu). Służy do testów na PC i do trybu demo aplikacji bez płytki (`FakeLockConnector`). Testy ustawiają stan czujników wprost i przesuwają zegar zamka zamiast czekać.

Testy w `session/` sprawdzają zwykłą pracę, role i scenariusze ataku: podmieniony klucz zamka w parowaniu, podrobiony wynik parowania, powtórzenie nagranej komendy i odpowiedzi, odpowiedź innego zamka, blokadę po błędnych podpisach, wygasły nonce. Gdy zamek z płytki zachowa się inaczej niż `FakeLock`, któraś strona odbiega od `protocol.md`.

## Pierwsze uruchomienie z płytką
1. Zamek z firmware'em, w którym `core` obsługuje ramki z `ble_link`. Treść kodu z naklejki (`JANUS1:…`) zamek wypisuje w logu przy starcie i po przytrzymaniu X2 (okno parowania).
2. Aplikacja: „Dodaj zamek”, zeskanuj albo wklej kod, przytrzymaj X2 przez 3 s, „Paruj”.
3. Ekran „Zamek”: Otwórz, Zamknij, Odśwież. Każda czynność to osobne połączenie (skan, połączenie, komenda, rozłączenie).

Bez płytki: „Dodaj zamek demo” paruje z `FakeLock` w pamięci telefonu, tym samym kodem sesji co z prawdziwym zamkiem.

## Budowanie i testy
- Aplikacja: Run w Android Studio albo `gradlew assembleDebug`.
- Testy na PC: prawy klik na `app/src/test` → Run Tests albo `gradlew testDebugUnitTest`.

## Uprawnienia
- `BLUETOOTH_SCAN` z `neverForLocation`: skanowanie reklam zamka bez uprawnienia do lokalizacji.
- `BLUETOOTH_CONNECT`: połączenie GATT.
- Kopia zapasowa wyłączona (`allowBackup="false"`): klucz z Keystore do niej nie trafia, więc odtworzone zamki i tak nie dałyby się otworzyć.

## Biblioteki (dochodzą w krokach, w których są potrzebne)
- teraz: Compose UI 1.12.1, Material 3 1.4.0, activity-compose 1.13.0, kotlinx-coroutines 1.11.0, Kable 0.46.0 (BLE; ostatnie wydanie zbudowane Kotlinem 2.4), Google code scanner 16.1.0 (odczyt QR bez uprawnienia do aparatu);
- potem: ZXing core (generowanie kodów QR do udostępniania). DataStore i Navigation Compose okazały się zbędne: jedna lista zamków mieści się w SharedPreferences, a trzy ekrany przełącza zwykły stan w `MainActivity`.
