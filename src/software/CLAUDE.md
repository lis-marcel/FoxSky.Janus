# FoxSky.Janus – instrukcje dla Claude

Janus to praca inżynierska Marcela: elektroniczny zamek dokładany od wewnątrz do istniejącego zamka z gałką (bez przeróbek mechanicznych). Silnik przez sprzęgło przekręca gałkę, ESP32-C6 steruje napędem, telefon z Androidem steruje zamkiem przez BLE.

## Struktura repo
- `src/pcb/` – projekt płytki (Altium), `src/casing/` – obudowa
- `src/software/firmware/` – firmware zamka (PlatformIO, ESP-IDF)
- `src/software/mobile/` – aplikacja Android (Kotlin)
- `src/software/protocol.md` – specyfikacja protokołu BLE, wspólna dla obu stron
- `doc/` – opis tematu i dokumenty pracy

## Jak pracujemy (najważniejsze)
Marcel pisze kod z pomocą AI, ale ma rozumieć każdą linię i obronić ją na egzaminie.
1. Przed nowym modułem zaproponuj jego interfejs (plik `.h` albo interfejs w Kotlinie) i opisz go w kilku zdaniach. Czekaj na akceptację, zanim napiszesz implementację.
2. Implementuj kawałkami do ok. 150 linii. Po każdym kawałku napisz w 2–5 zdaniach, co robi i dlaczego tak, oraz co sprawdzić na płytce.
3. Komentarze w kodzie po polsku i wyjaśniają „dlaczego”, nie „co”. Nazwy funkcji, typów i zmiennych po angielsku.
4. `src/software/protocol.md` jest źródłem prawdy. Zmiana protokołu: najpierw specyfikacja, potem kod po obu stronach.
5. Bez nowych bibliotek i zależności bez pytania.
6. Nie rób commitów ani pushy. Marcel commituje sam.
7. Trzymaj się zakresu. Teraz bazowe minimum: napęd, BLE, zabezpieczenia, aplikacja. Wi-Fi/MQTT, BTHome i OTA są na później.
8. Gdy czegoś nie wiesz o sprzęcie, zapytaj. Nie zgaduj pinów ani wartości elementów.

## Sprzęt i bezpieczeństwo
- Piny wyłącznie z `src/software/firmware/src/pins.h`.
- GPIO3 (ISEN, prąd silnika) nigdy nie może być wyjściem.
- Na starcie wyjścia napędu (BOOST_EN, CLUTCH_EN, MOTOR_IN1/IN2) jawnie na 0.
- Każdy ruch silnika ma limit czasu i kończy się wyłączeniem silnika, sprzęgła i przetwornicy.
- Gałkę można przekręcić ręcznie w każdej chwili, więc pozycję zawsze czytamy z potencjometru, nigdy jej nie pamiętamy.
- Zamek bazowy: pełna droga gałki to 2,75 obrotu, a przełożenie 1 : 3,64 zamienia ją na ok. 10 obrotów potencjometru (10 kΩ, 3600°). Liczby i progi: `protocol.md`, sekcja Pozycja gałki.
- Płytka v1.1 nie ma kwarcu 32 kHz (wpływa na pobór prądu w uśpieniu z BLE).

## Bieżący etap
Gotowe i przetestowane na płytce: etap 0 (toolchain, wgrywanie, logi), `lock_ctrl` (z wykrywaniem odłączonego potencjometru), `adc_shared`, `io`, `core` (przyciski, LED-y, bateria, zasilanie, okno parowania, komendy z BLE), `auth` (tożsamość, lista użytkowników, sesja, role, parowanie) i `ble_link`. Parowanie, otwieranie i zamykanie działają z aplikacji. Aplikacja ma wszystkie ekrany bazowego minimum (zamki, parowanie, zamek, użytkownicy, dodawanie użytkownika, mój klucz); zarządzanie użytkownikami czeka na potwierdzenie na prawdziwym zamku. Następne: uśpienie z BLE i pobór prądu (zacząć od pomiaru w spoczynku), strojenie napędu z przekładnią (czas sprzęgła, hamowanie, zapas na krańcach), pomiary wydajności do pracy.
(Marcel aktualizuje tę linię po każdym zamkniętym etapie.)

## Architektura i protokół (ładowane na starcie)
<!-- Ścieżki importów liczą się względem tego pliku (src/software/), nie katalogu roboczego. -->
@ARCHITECTURE.md
@protocol.md

## Budowanie
- Firmware (w `src/software/firmware/`): `pio run`, `pio run -t upload`, `pio device monitor`
- Aplikacja: Android Studio, projekt w `src/software/mobile/`
