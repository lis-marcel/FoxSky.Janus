# Janus – oprogramowanie

| Katalog | Zawartość |
|---|---|
| `firmware/` | firmware zamka, ESP32-C6, PlatformIO + ESP-IDF |
| `mobile/` | aplikacja Android w Kotlinie |
| `ARCHITECTURE.md` | architektura, decyzje i zakres (tekstowa wersja tablicy z claude.ai) |
| `protocol.md` | protokół BLE między aplikacją a zamkiem (źródło prawdy dla obu stron) |

## Etap 0: pierwsze uruchomienie firmware'u
1. Zainstaluj PlatformIO (wtyczka do VS Code albo `pip install platformio`).
2. W `firmware/` uruchom `pio run`. Za pierwszym razem PlatformIO pobierze toolchain i ESP-IDF (kilka minut).
3. Podłącz płytkę przez USB-C i wgraj: `pio run -t upload`.
4. Otwórz logi: `pio device monitor`.

Oczekiwany wynik:
- w logach `Janus firmware, etap 0`,
- LED1 miga co 0,5 s,
- silnik, sprzęgło i przetwornica 12 V pozostają wyłączone.

Jeśli wgrywanie nie łapie portu: przytrzymaj BOOT, krótko zewrzyj EN (reset), puść BOOT i spróbuj ponownie.
