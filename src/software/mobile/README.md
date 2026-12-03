# Janus – aplikacja Android

Projekt tworzymy kreatorem Android Studio, a nie ręcznie, bo kreator generuje Gradle wrapper i konfigurację zgodne z Twoją wersją Studio.

## Utworzenie projektu
Android Studio → New Project → **Empty Activity** (Jetpack Compose):
- Name: `Janus`
- Package name: `com.foxsky.janus`
- Save location: ten katalog (`src/software/mobile`)
- Language: Kotlin
- Minimum SDK: **API 31 (Android 12)**
- Build configuration language: Kotlin DSL

Dlaczego API 31: od Androida 12 BLE ma własne uprawnienia (`BLUETOOTH_SCAN`, `BLUETOOTH_CONNECT`) i nie wymaga uprawnienia do lokalizacji. Obsługa starszych wersji to dodatkowy kod uprawnień bez wartości dla pracy.

## Planowane warstwy
- `ble/` – skanowanie, połączenie, GATT
- `crypto/` – klucze w Android Keystore, podpisy, HMAC parowania
- `protocol/` – kodowanie i dekodowanie ramek wg `../protocol.md`
- `ui/` – ekrany: lista zamków, zamek, parowanie, użytkownicy
