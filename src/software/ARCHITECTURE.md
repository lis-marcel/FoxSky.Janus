# Janus – architektura oprogramowania (v0.2, 3.12.2026)

Ten plik to tekstowa wersja tablicy z claude.ai (https://claude.ai/artifact/LLFzG3AC44123Khg8T4rfL). Dla kodu źródłem prawdy jest ten plik i `protocol.md`, nie tablica.

## Decyzje
- Sterowanie zamkiem wyłącznie przez BLE. Każda komenda podpisana kluczem telefonu (ECDSA P-256).
- Najpierw bazowe minimum: napęd, BLE, zabezpieczenia, aplikacja. Wi-Fi/MQTT to etap 2.
- Etap 2: Wi-Fi tylko do wysyłania statusu do Home Assistant (MQTT). Zamek niczego z sieci nie przyjmuje.
- Firmware: PlatformIO + ESP-IDF (NimBLE, mbedTLS, NVS). Aplikacja: Android, Kotlin, minSdk 31.
- Bez automatycznego otwierania. Zamek otwiera się tylko po świadomej akcji w aplikacji (obrona przed atakiem przekaźnikowym).
- Prototyp bez Flash Encryption i Secure Boot: eFuse'y są nieodwracalne, a zamek trzyma tylko klucze publiczne telefonów.

## Moduły firmware'u
Każdy moduł to osobny komponent ESP-IDF w `firmware/components/<nazwa>/` z własnym nagłówkiem.

| Moduł | Odpowiedzialność |
|---|---|
| core | jedno zadanie z kolejką zdarzeń; główny automat stanów; jedyne miejsce z decyzjami |
| lock_ctrl | automat napędu: boost, sprzęgło, silnik, pozycja z POT, prąd z ISEN, limity czasu |
| io | przyciski (krótkie/długie), wzorce LED, kontaktron, VBAT, USB_PG, CHG_STAT |
| ble_link | GATT (żądanie/odpowiedź), reklamy, MTU |
| auth | klucz zamka, kod konfiguracyjny, lista użytkowników w NVS, weryfikacja podpisów, nonce, blokada po błędach |
| net (etap 2) | Wi-Fi + MQTT: połącz, wyślij, rozłącz |

Moduły komunikują się wyłącznie zdarzeniami wysyłanymi do `core` (np. BTN_LONG, REED_CHANGED, CMD_VERIFIED, MOTION_DONE, VBAT_LOW). Nie ma stanu współdzielonego między zadaniami.

### Automat lock_ctrl
IDLE → ENGAGE (BOOST_EN, sprzęgło) → MOVING (POT, ISEN, limit czasu) → RELEASE → LOCKED / UNLOCKED / JAMMED / UNKNOWN.
Gałkę można przekręcić ręcznie, więc pozycja jest zawsze odczytywana z potencjometru, nigdy pamiętana.

### Status zamka
lock: UNKNOWN / LOCKED / UNLOCKED / JAMMED; door: CLOSED / OPEN; battery: %; ładowanie: tak/nie.

## Klucze i sekrety
- Telefon: para P-256 w Android Keystore (nieeksportowalna), opcjonalnie z wymogiem biometrii.
- Zamek przy pierwszym uruchomieniu generuje parę P-256, `lock_id` (8 B) i kod konfiguracyjny (16 B). Wypisuje `lock_id` i kod przez USB jako treść QR na naklejkę wewnątrz obudowy.
- NVS (namespace `janus`): klucz zamka, kod, do 8 slotów użytkowników {id, klucz publiczny, rola OWNER/ADMIN/USER, nazwa}.
- Szczegóły formatów i wiadomości: `protocol.md`.

## Aplikacja (warstwy)
`ble/` (skan, połączenie, GATT), `crypto/` (Keystore, podpisy, HMAC), `protocol/` (ramki wg `protocol.md`), `ui/` (lista zamków, zamek, parowanie, użytkownicy).

## Testy
- Kryptografia testowana na PC po obu stronach (`pio test -e native`, testy JVM) na wspólnych wektorach: co podpisze Kotlin, musi zweryfikować C.
- Funkcjonalne: powtórzenie nagranej ramki (nRF Connect), obcy klucz, blokada po błędach, usunięty użytkownik, parowanie bez kodu, ręczne przekręcenie gałki w trakcie ruchu.
- Wydajnościowe: czas od kliknięcia do ruchu, czas weryfikacji podpisu, zasięg BLE, pobór prądu.

## Ograniczenia
Atak przekaźnikowy (łagodzony świadomą akcją), pobór prądu bez kwarcu 32 kHz (płytka v1.1), brak zdalnych zaproszeń i dostępu czasowego (zamek nie ma zegara).

## Na później (nie implementujemy teraz)
Wi-Fi/MQTT, BTHome, zdalne zaproszenia, szyfrowanie całej sesji, OTA, Flash Encryption + Secure Boot, auto-zamykanie po zamknięciu drzwi.
