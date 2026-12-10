# Protokół BLE Janus – szkic v0.1

Status: szkic do wspólnego przeglądu. Zmiany protokołu zawsze najpierw tutaj, potem w kodzie.

## Założenia
- Zamek przyjmuje komendy wyłącznie przez BLE. Transport BLE traktujemy jako niezaufany; całe bezpieczeństwo jest w warstwie aplikacji.
- Każda komenda jest podpisana kluczem telefonu (ECDSA P-256, SHA-256) i związana z jednorazowym nonce zamka.
- Komendy nie są szyfrowane: liczy się autentyczność i świeżość, a nie poufność komendy „otwórz”.
- Zamek przechowuje wyłącznie klucze publiczne telefonów.

## Formaty
- Klucz publiczny: SubjectPublicKeyInfo DER (91 B). Android: `X509EncodedKeySpec`; mbedTLS: `mbedtls_pk_parse_public_key`, `mbedtls_pk_write_pubkey_der`.
- Podpis: DER, do 72 B. Android: `Signature("SHA256withECDSA")`; mbedTLS: `mbedtls_ecdsa_read_signature`, `mbedtls_ecdsa_write_signature`.
- Liczby wielobajtowe: little-endian. `‖` oznacza sklejenie bajtów.

## Transport
- Jedna usługa GATT (UUID do ustalenia), dwie charakterystyki:
  - `REQ` (write): telefon → zamek
  - `RSP` (notify): zamek → telefon
- Telefon po połączeniu negocjuje MTU 247.
- Ramka: `ver u8 | type u8 | len u16 | payload[len]`, `ver = 1`.

## Tożsamość zamka
Przy pierwszym uruchomieniu zamek generuje:
- parę kluczy P-256 (`sk_L`, `pk_L`),
- `lock_id` (8 B, losowy),
- kod konfiguracyjny `code` (16 B, losowy).

`lock_id` i `code` trafiają do kodu QR na naklejce wewnątrz obudowy.

## Parowanie właściciela
Dozwolone tylko przy pustej liście użytkowników, w oknie 60 s po przytrzymaniu przycisku X2 przez 3 s.

| # | Kierunek | Typ | Payload |
|---|---|---|---|
| 1 | T→Z | PAIR_REQ | `pk_P`, `n_P` (16 B) |
| 2 | Z→T | PAIR_RESP | `pk_L`, `n_L` (16 B), `tag_L` (32 B) |
| 3 | T→Z | PAIR_CONFIRM | `tag_P` (32 B), `sig_P` |
| 4 | Z→T | PAIR_RESULT | `status u8`, `user_id u8` |

- `T = pk_P ‖ n_P ‖ pk_L ‖ n_L` (transkrypt)
- `tag_L = HMAC-SHA256(code, "L" ‖ T)`: telefon sprawdza, że rozmawia z zamkiem znającym kod.
- `tag_P = HMAC-SHA256(code, "P" ‖ T)`, `sig_P = Sign(sk_P, "JANUS-PAIR" ‖ T)`: zamek sprawdza, że telefon zna kod i ma klucz prywatny.
- Po sukcesie zamek zapisuje telefon jako OWNER.

## Sesja (każda komenda)

| # | Kierunek | Typ | Payload |
|---|---|---|---|
| 1 | T→Z | HELLO | `user_id u8`, `n_P` (16 B) |
| 2 | Z→T | CHALLENGE | `n_L` (16 B) |
| 3 | T→Z | COMMAND | `cmd u8`, `args`, `sig_P` |
| 4 | Z→T | RESULT | `result u8`, `status`, `sig_L` |

- `sig_P = Sign(sk_P, "JANUS-CMD" ‖ lock_id ‖ n_P ‖ n_L ‖ cmd ‖ args)`
- `sig_L = Sign(sk_L, "JANUS-RES" ‖ n_P ‖ n_L ‖ cmd ‖ result ‖ status)`
- `n_L` pochodzi ze sprzętowego RNG, obsługuje jedną komendę i wygasa po 5 s.

### Komendy

| cmd | Nazwa | Rola | args |
|---|---|---|---|
| 0x01 | GET_STATUS | każda | – |
| 0x02 | LOCK | każda | – |
| 0x03 | UNLOCK | każda | – |
| 0x10 | ADD_USER | OWNER, ADMIN | `pk`, `role u8`, `name_len u8`, `name` (UTF-8, do 16 B) |
| 0x11 | REMOVE_USER | OWNER, ADMIN | `user_id u8` |
| 0x12 | LIST_USERS | OWNER, ADMIN | – |

### Status (4 B)
`lock u8` (0 UNKNOWN, 1 LOCKED, 2 UNLOCKED, 3 JAMMED, 4 FAULT), `door u8` (0 CLOSED, 1 OPEN), `battery u8` (%), `flags u8` (bit 0: ładowanie).

`lock` jest zawsze liczony z bieżącego odczytu potencjometru:
- LOCKED / UNLOCKED: gałka stoi na krańcu (także po ręcznym przekręceniu);
- JAMMED: gałka stoi między krańcami, ostatni ruch nie dojechał do celu (zablokowanie, nadmierny prąd albo limit czasu), a od tamtej pory zamek nie odczytał gałki na krańcu;
- UNKNOWN: gałka stoi między krańcami bez nieudanego ruchu (np. przekręcona ręcznie albo ruch przerwany);
- FAULT: odczyt potencjometru poza zakresem montażu, np. urwany przewód. Pozycji nie da się zmierzyć, więc zamek odmawia ruchu.

## Zasady bezpieczeństwa
- Nieznany `user_id` i błędny podpis dają tę samą odpowiedź (brak możliwości sprawdzenia, kto jest na liście).
- Stan zamka zdradzany wyłącznie w RESULT po poprawnym podpisie.
- Po 5 błędnych podpisach z rzędu globalna blokada na 2^k s (k rośnie do 8).
- Połączenie dłuższe niż 30 s zamek zrywa.
- Reset (oba przyciski naraz przez 10 s): czyści listę użytkowników; klucz zamka i kod zostają.

## Do ustalenia
- UUID usługi i charakterystyk
- kody `result` i `status` PAIR_RESULT
- reklamy BLE: co zamek rozgłasza (nazwa, `lock_id`?)
- pole `door` w statusie, dopóki kontaktron nie jest obsługiwany (np. nowa wartość UNKNOWN albo usunięcie pola)
- później: SET_NET_CONFIG (Wi-Fi/MQTT, zaszyfrowane do `pk_L`)
