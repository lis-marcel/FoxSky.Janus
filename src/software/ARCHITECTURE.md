# Janus – architektura oprogramowania (v0.2, 3.12.2026)

Ten plik to tekstowa wersja tablicy z claude.ai (https://claude.ai/artifact/LLFzG3AC44123Khg8T4rfL). Dla kodu źródłem prawdy jest ten plik i `protocol.md`, nie tablica.

## Decyzje
- Sterowanie zamkiem wyłącznie przez BLE. Każda komenda podpisana kluczem telefonu (ECDSA P-256).
- Najpierw bazowe minimum: napęd, BLE, zabezpieczenia, aplikacja. Wi-Fi/MQTT to etap 2.
- Etap 2: Wi-Fi tylko do wysyłania statusu do Home Assistant (MQTT). Zamek niczego z sieci nie przyjmuje.
- Firmware: PlatformIO + ESP-IDF (NimBLE, mbedTLS, NVS). Aplikacja: Android, Kotlin, minSdk 31.
- Bez automatycznego otwierania. Zamek otwiera się tylko po świadomej akcji: w aplikacji albo przyciskiem na samym zamku, od wewnątrz (obrona przed atakiem przekaźnikowym).
- Prototyp bez Flash Encryption i Secure Boot: eFuse'y są nieodwracalne, a zamek trzyma tylko klucze publiczne telefonów.

## Moduły firmware'u
Każdy moduł to osobny komponent ESP-IDF w `firmware/components/<nazwa>/` z własnym nagłówkiem.

| Moduł | Odpowiedzialność |
|---|---|
| core | jedno zadanie z kolejką zdarzeń; główny automat stanów; jedyne miejsce z decyzjami |
| lock_ctrl | automat napędu: boost, sprzęgło, silnik, pozycja z POT, prąd z ISEN, limity czasu |
| calib | kalibracja gałki: kolejność kroków, sprawdzanie punktów, zapis w NVS, przekazanie punktów do lock_ctrl; bez własnego zadania |
| io | przyciski (gesty), wzorce LED, VBAT, USB_PG, CHG_STAT; kontaktron na razie nieobsługiwany (placeholder) |
| adc_shared | wspólny ADC1 dla lock_ctrl (POT, ISEN) i io (VBAT): jednostka, kalibracja kanałów, odczyt w mV pod jednym mutexem; bez własnego zadania i zdarzeń |
| ble_link | GATT (żądanie/odpowiedź), reklamy, MTU |
| auth | klucz zamka, kod konfiguracyjny, lista użytkowników w NVS, parowanie, weryfikacja podpisów, nonce, blokada po błędach, role; rozstrzyga, czy komendę wolno wykonać, i podpisuje odpowiedzi; bez własnego zadania |
| protocol | sam nagłówek: stałe z `protocol.md` (rozmiary, role, komendy, kody wyniku) wspólne dla auth, core i ble_link |
| net (etap 2) | Wi-Fi + MQTT: połącz, wyślij, rozłącz |

Moduły komunikują się wyłącznie zdarzeniami wysyłanymi do `core` (np. gesty przycisków, ramka z BLE, MOTION_DONE, pomiar baterii). Nie ma stanu współdzielonego między zadaniami.
auth jest biblioteką bez zadania. Jego funkcje woła wyłącznie zadanie core (poza `auth_init` i `auth_lock_id` w main): ble_link wrzuca odebraną ramkę do kolejki core, a core pyta auth, czy komendę wolno wykonać. Lista użytkowników, nonce i licznik błędów mają więc jednego właściciela, a auth nie potrzebuje mutexa. Tak samo działa calib: woła go tylko core (poza `calib_load` w main), a czas, diody i gesty kalibracji zostają w core. Podpis ECDSA wstrzymuje na swój czas core, ale nie ruch, bo pętlę ruchu prowadzi zadanie lock_ctrl.
Jedynym wspólnym zasobem jest przetwornik ADC1. Sterownik ESP-IDF nie czeka na zajęty przetwornik, tylko od razu zwraca błąd, więc odczyt VBAT mógłby zepsuć odczyt POT w trakcie ruchu. Dlatego wszystkie odczyty idą przez `adc_shared`, który szereguje je mutexem.

### Automat lock_ctrl
IDLE → ENGAGE (BOOST_EN, sprzęgło) → MOVING (POT, ISEN, limit czasu) → RELEASE → wynik: OK / STALLED / OVERCURRENT / TIMEOUT / POT_FAULT / ABORTED.
Status JAMMED nie jest wynikiem lock_ctrl: ustala go core na podstawie wyniku ruchu i bieżącej pozycji.
Gałkę można przekręcić ręcznie, więc pozycja jest zawsze odczytywana z potencjometru, nigdy pamiętana.
Pełna droga gałki (2,75 obrotu) to dzięki przełożeniu 1 : 3,64 prawie cały zakres potencjometru (10 obrotów). Daje to najlepszą rozdzielczość, ok. 1170 mV na obrót gałki, ale prawie bez zapasu na krańcach: potencjometr trzeba zamontować tak, żeby nie doszedł do swojego ogranicznika przed gałką. Samych napięć montaż nie musi trafić, bo punkty pochodzą z kalibracji. Liczby: `protocol.md`, sekcja Pozycja gałki.
Kierunek ruchu też wynika z punktów: lock_ctrl kręci od jednego krańca do drugiego, niezależnie od tego, w którą stronę rośnie napięcie. Odczyt za krańcem to nadal kraniec.
Krańce leżą przy obu końcach skali, więc odłączony potencjometr (ok. 8 mV) wyglądałby jak gałka na krańcu. Dlatego przed każdym pomiarem poza ruchem oraz przed ruchem i po nim lock_ctrl robi próbę: przy wyłączonym zasilaniu potencjometru włącza wewnętrzny pull-up na pinie suwaka. Podłączony potencjometr trzyma napięcie nisko (ok. 0,3–0,5 V), odłączony pozwala mu wzrosnąć do ok. 3,2 V i wtedy pozycja to FAULT. Próba nie wykrywa przerwy w samym przewodzie zasilania albo masy potencjometru.

### Status zamka
lock: UNKNOWN / LOCKED / UNLOCKED / JAMMED / FAULT / LOCKED_SINGLE (zamknięty na jedno przekręcenie); door: UNKNOWN / CLOSED / OPEN (na razie zawsze UNKNOWN, bo kontaktron jest nieobsługiwany); battery: %; ładowanie: tak/nie. Znaczenie wartości `lock`: `protocol.md`, sekcja Status.

### Przyciski (na zamku, od wewnątrz)
- X1 krótko: zamknij. X2 krótko: otwórz.
- Naciśnięcie w trakcie ruchu przerywa ruch od razu, przy wciśnięciu, a nie przy puszczeniu. Gest z tego samego naciśnięcia core pomija, żeby po przerwaniu nie ruszył nowy ruch.
- X1 przez 3 s: kalibracja gałki (sekcja Kalibracja), zgłaszana jeszcze w trakcie trzymania, jak okno parowania. Tylko w trybie kalibracji przyciski znaczą co innego niż na tej liście.
- X2 przez 3 s: okno parowania (tylko przy pustej liście użytkowników). Gest jest zgłaszany jeszcze w trakcie trzymania, żeby core mógł dać znak LED-em.
- Oba naraz przez 10 s: reset listy użytkowników. Czas liczy się od chwili, gdy wciśnięte są oba.
- Krótkie naciśnięcie to puszczenie przed upływem 1 s. Liczy się dopiero po puszczeniu przycisku. Dzięki temu przytrzymanie X2 do parowania nie otworzy najpierw zamka, a wciśnięcie obu nie wykona akcji tego, który został wciśnięty pierwszy.
- Przytrzymanie, które nie stało się ani krótkim naciśnięciem, ani gestem długim (np. X2 puszczony po 2 s), nic nie robi: przerwana próba parowania nie otworzy zamka.
- Po rozpoznanym geście przyciski są ignorowane, dopóki oba nie zostaną puszczone.
- Wykrywanie gestów (drgania styków, czas przytrzymania) robi io, a znaczenie gestów ustala core.

### Kalibracja
Użytkownik pokazuje zamkowi trzy położenia gałki, a zamek zapisuje ich napięcia. Gałkę kręci się ręką: w trybie kalibracji silnik nie rusza, bo bez punktów nie wiadomo, gdzie go zatrzymać.

| Krok | Położenie gałki | Niebieska dioda |
|---|---|---|
| 1 | otwarty | 1 błysk, przerwa |
| 2 | zamknięty na jedno przekręcenie | 2 błyski, przerwa |
| 3 | zamknięty do końca | 3 błyski, przerwa |

| Gest w trybie kalibracji | Działanie |
|---|---|
| X1 krótko | zapisz punkt; przyjęty: następny krok, odrzucony: ten sam krok |
| X1 przez 3 s | zacznij od kroku 1 |
| X2 krótko albo przez 3 s | wyjdź bez zapisu |
| oba naraz przez 10 s | wyjdź bez zapisu i zrób zwykły reset listy użytkowników |
| brak gestu przez 60 s | wyjdź bez zapisu |

- Kolejność od otwartego do zamkniętego wymaga kręcenia w jedną stronę, więc luz przekładni działa przy każdym punkcie tak samo.
- Punkt jest przyjęty, gdy potencjometr jest podłączony, gałka stoi (kolejne odczyty różnią się najwyżej o 20 mV), a od poprzedniego punktu dzieli go co najmniej 500 mV. Trzeci punkt musi leżeć po tej samej stronie co drugi. Odrzuca to przypadkowe drugie naciśnięcie bez przekręcenia gałki i pomyloną kolejność.
- Komplet trafia do NVS dopiero po trzecim punkcie, jednym wpisem. Przerwana kalibracja i zanik zasilania zostawiają poprzednie punkty.
- Wejście w kalibrację zamyka okno parowania. Na komendy z BLE zamek odpowiada w tym czasie BUSY.
- Bez kalibracji zamek odmawia ruchu (`protocol.md`, NOT_CALIBRATED). Reset listy użytkowników nie kasuje punktów: opisują drzwi, a nie właściciela.

### Diody, bateria, zasilanie
- LED-y aktywne niskim: D1 niebieska (LED1), D2 zielona (LED2), D3 czerwona (LED3). io udostępnia wzorce (wyłączona, włączona, miganie wolne, miganie szybkie, 1–3 błyski z przerwą), a znaczenie kolorów ustala core:

| Sytuacja | LED |
|---|---|
| spoczynek na baterii | wszystkie zgaszone (oszczędność energii) |
| ruch trwa | zielona miga szybko |
| ruch udany, udane parowanie albo przyjęty punkt kalibracji | zielona świeci 1 s |
| ruch nieudany (zablokowanie, awaria POT), odmowa ruchu przy niskiej baterii, odmowa okna parowania (lista niepusta), nieudane parowanie, nieudany reset listy, odmowa ruchu bez kalibracji, odrzucony punkt albo kalibracja zakończona przez upływ czasu | czerwona miga szybko 2 s |
| okno parowania (60 s po przytrzymaniu X2) | niebieska miga wolno |
| reset listy użytkowników (oba przyciski 10 s) | niebieska i czerwona świecą 2 s |
| kalibracja | niebieska błyska 1, 2 albo 3 razy (numer kroku); zielona nie pokazuje wtedy ładowania, żeby było widać przyjęcie punktu |
| USB podłączone | zielona miga wolno w trakcie ładowania, świeci po naładowaniu |

- Ogniwo 18650 chronione przez BQ29728: odcina ogniwo, gdy napięcie spadnie poniżej 2,8 V na dłużej niż 144 ms. Wtedy gaśnie cały zamek, także pod obciążeniem silnika.
- Dlatego core odmawia ruchu, gdy ostatni pomiar w spoczynku jest poniżej 3,3 V albo pomiaru jeszcze nie ma. 0,5 V zapasu ma pokryć spadek napięcia pod obciążeniem; próg poprawimy po pomiarze tego spadku w trakcie prawdziwego ruchu.
- io mierzy napięcie co 60 s i przelicza je na procent według kilku punktów krzywej Li-ion: 3,0 V = 0 %, 4,2 V = 100 %. Punkty pośrednie są przybliżone, do poprawienia po pomiarze rozładowania naszego ogniwa. Próg niskiej baterii ustala core.
- Procent jest przybliżony: w trakcie ładowania zawyżony (mierzymy napięcie ładowania), a w trakcie ruchu zaniżony (spadek pod obciążeniem). Dlatego core pomija pomiary z czasu ruchu.
- Ładowarka BQ24040: USB_PG (zasilanie z USB obecne) i CHG_STAT (trwa ładowanie), oba aktywne niskim, z pull-upami na płytce. CHG_STAT jest niski tylko w trakcie cyklu ładowania. Po zakończeniu ładowania, po upływie limitu czasu ładowarki i przy braku ogniwa jest wysoki. Doładowania po spadku napięcia o 100 mV nie są sygnalizowane.
- Kontaktron (PIN_REED): placeholder. Nie wiadomo, czy zostanie, więc io go nie konfiguruje.
- Przerwanie GPIO budzi zadanie io. Tylko w trakcie aktywności io próbkuje wejścia co 10 ms, a potem znowu śpi. Przy uśpieniu zamek będą budzić te same piny.

## Klucze i sekrety
- Telefon: para P-256 w Android Keystore (nieeksportowalna), opcjonalnie z wymogiem biometrii.
- Zamek przy pierwszym uruchomieniu generuje parę P-256, `lock_id` (8 B) i kod konfiguracyjny (16 B). Przy każdym starcie i przy otwarciu okna parowania wypisuje `lock_id` i kod przez USB jako treść QR na naklejkę wewnątrz obudowy (format: `protocol.md`).
- Bez radia sprzętowy RNG w ESP32-C6 daje tylko liczby pseudolosowe. Tożsamość powstaje przed włączeniem BLE, więc auth włącza na ten czas wewnętrzne źródło entropii (`bootloader_random_enable`). To źródło korzysta z SAR ADC, dlatego `auth_init` działa przed `adc_shared_init`.
- Zamek podpisuje deterministycznym ECDSA (RFC 6979): liczba losowa podpisu wynika z klucza i treści, a nie z RNG. Przy zwykłym ECDSA słaba albo powtórzona liczba losowa zdradza klucz prywatny. Telefon weryfikuje oba warianty tak samo.
- NVS (namespace `janus`): klucz zamka, `lock_id`, kod, do 8 slotów użytkowników {klucz publiczny, rola OWNER/ADMIN/USER, nazwa}, punkty kalibracji gałki; numer slotu to `user_id`. Role i ich uprawnienia: `protocol.md`.
- Szczegóły formatów i wiadomości: `protocol.md`.

## Aplikacja (warstwy)
Kotlin, Jetpack Compose, minSdk 31. Pakiety w `mobile/app/src/main/java/com/foxsky/janus/`:
- `protocol/`: ramki, wiadomości, bajty pod podpisem, kody QR wg `protocol.md`,
- `crypto/`: weryfikacja podpisu, HMAC, nonce, `PhoneKey` (klucz w Android Keystore),
- `session/`: parowanie i sesja z podpisami oraz symulowany zamek (FakeLock) do rozwoju i testów bez sprzętu,
- `transport/`: `LockTransport`, implementacje BLE (Kable) i symulowana,
- `data/`: zapamiętane zamki (SharedPreferences; nic w nich nie jest tajne),
- `ui/`: ekrany Compose (lista zamków, zamek, parowanie, użytkownicy, mój klucz).

`protocol/`, `crypto/` i `session/` nie zależą od Androida i są testowane na PC. Szczegóły: `mobile/README.md`.

## Testy
- Kryptografia testowana na PC po obu stronach (`pio test -e native`, testy JVM) na wspólnych wektorach: co podpisze Kotlin, musi zweryfikować C.
- Funkcjonalne: powtórzenie nagranej ramki (nRF Connect), obcy klucz, blokada po błędach, usunięty użytkownik, parowanie bez kodu, ręczne przekręcenie gałki w trakcie ruchu.
- Wydajnościowe: czas od kliknięcia do ruchu, czas weryfikacji podpisu, zasięg BLE, pobór prądu.

## Ograniczenia
Atak przekaźnikowy (łagodzony świadomą akcją), pobór prądu bez kwarcu 32 kHz (płytka v1.1), brak zdalnych zaproszeń i dostępu czasowego (zamek nie ma zegara). Po utracie telefonu właściciela zostaje reset przyciskami, nowe parowanie i ponowne dodanie wszystkich użytkowników.

## Na później (nie implementujemy teraz)
Wi-Fi/MQTT, BTHome, zdalne zaproszenia, szyfrowanie całej sesji, OTA, Flash Encryption + Secure Boot, auto-zamykanie po zamknięciu drzwi.
