# Protokół BLE Janus – szkic v0.1

Status: szkic do wspólnego przeglądu. Zmiany protokołu zawsze najpierw tutaj, potem w kodzie.

## Założenia
- Zamek przyjmuje komendy wyłącznie przez BLE. Transport BLE traktujemy jako niezaufany; całe bezpieczeństwo jest w warstwie aplikacji.
- Każda komenda jest podpisana kluczem telefonu (ECDSA P-256, SHA-256) i związana z jednorazowym nonce zamka.
- Komendy nie są szyfrowane: liczy się autentyczność i świeżość, a nie poufność komendy „otwórz”.
- Zamek przechowuje wyłącznie klucze publiczne telefonów.

## Formaty
- Klucz publiczny: SubjectPublicKeyInfo DER (91 B). Android: `X509EncodedKeySpec`; mbedTLS: `mbedtls_pk_parse_public_key`, `mbedtls_pk_write_pubkey_der`.
- Podpis: DER, do 72 B. Android: `Signature("SHA256withECDSA")`; mbedTLS 4 (ESP-IDF 6): `mbedtls_pk_sign`, `mbedtls_pk_verify`. Funkcje `mbedtls_ecdsa_*` są w mbedTLS 4 prywatne; warstwa PK sama zamienia DER na surowe `r ‖ s`, którego używa PSA.
- Liczby wielobajtowe: little-endian. `‖` oznacza sklejenie bajtów.

## Transport
- Jedna usługa GATT (UUID do ustalenia), dwie charakterystyki:
  - `REQ` (write): telefon → zamek
  - `RSP` (notify): zamek → telefon
- Telefon po połączeniu negocjuje MTU 247.
- Ramka: `ver u8 | type u8 | len u16 | payload[len]`, `ver = 1`.
- Ramka niezgodna z protokołem (zła wersja, typ nieoczekiwany w danym kroku, zła długość) kończy się zerwaniem połączenia bez odpowiedzi. Uczciwy telefon takiej ramki nie wyśle, więc nie ma komu wyjaśniać błędu.

## Tożsamość zamka
Przy pierwszym uruchomieniu zamek generuje:
- parę kluczy P-256 (`sk_L`, `pk_L`),
- `lock_id` (8 B, losowy),
- kod konfiguracyjny `code` (16 B, losowy).

`lock_id` i `code` trafiają do kodu QR na naklejce wewnątrz obudowy. Treść QR: `JANUS1:<lock_id>:<code>`, oba pola szesnastkowo wielkimi literami (16 i 32 znaki), np. `JANUS1:0123456789ABCDEF:00112233445566778899AABBCCDDEEFF`.
- `1` w prefiksie to wersja formatu QR, niezależna od `ver` ramki.
- Same wielkie litery, cyfry i `:` mieszczą się w trybie alfanumerycznym QR, więc kod jest mniejszy niż w trybie bajtowym.
- Zamek wypisuje tę treść w logu przez USB przy każdym starcie, więc zgubioną naklejkę da się odtworzyć. Kto ma dostęp do USB, jest już w środku i może też zrobić reset.

## Użytkownicy i role
Zamek ma 8 miejsc na użytkowników. `user_id` to numer miejsca, 1–8; 0 znaczy „brak użytkownika”. Nowy użytkownik dostaje najniższy wolny numer, więc właściciel (parowanie jest możliwe tylko przy pustej liście) ma zawsze 1.

| `role` | Nazwa | Skąd | Może dodawać i usuwać |
|---|---|---|---|
| 0 | – | puste miejsce, nigdy rola użytkownika | – |
| 1 | OWNER | tylko z parowania | ADMIN, USER |
| 2 | ADMIN | ADD_USER od OWNER | USER |
| 3 | USER | ADD_USER od OWNER albo ADMIN | – |

- 0 nie jest rolą, żeby wyzerowany bufor albo puste miejsce nie znaczyły przypadkiem OWNER.
- OWNER jest dokładnie jeden. ADD_USER nie nadaje roli OWNER, a REMOVE_USER nie usuwa OWNER-a (także on sam siebie). Zmiana właściciela: reset przyciskami i nowe parowanie. Dzięki temu lista jest niepusta wtedy i tylko wtedy, gdy ma właściciela.
- ADMIN zarządza tylko użytkownikami z rolą USER: o tym, kto zarządza listą, decyduje wyłącznie OWNER.
- Nazwa: UTF-8, do 16 B. OWNER ma pustą nazwę (`name_len = 0`), bo PAIR_REQ nie przenosi nazwy.
- Roli istniejącego użytkownika nie da się zmienić: trzeba go usunąć i dodać ponownie.

## Parowanie właściciela
Dozwolone tylko przy pustej liście użytkowników, w oknie 60 s po przytrzymaniu przycisku X2 przez 3 s. Okno musi być otwarte w chwili PAIR_REQ; parowanie rozpoczęte w oknie można dokończyć (połączenie i tak trwa najwyżej 30 s).

| # | Kierunek | Typ | Payload |
|---|---|---|---|
| 1 | T→Z | PAIR_REQ | `pk_P`, `n_P` (16 B) |
| 2 | Z→T | PAIR_RESP | `pk_L`, `n_L` (16 B), `tag_L` (32 B) |
| 3 | T→Z | PAIR_CONFIRM | `tag_P` (32 B), `sig_P` |
| 4 | Z→T | PAIR_RESULT | `status u8`, `user_id u8`, `sig_L` |

- `T = pk_P ‖ n_P ‖ pk_L ‖ n_L` (transkrypt)
- `tag_L = HMAC-SHA256(code, "L" ‖ T)`: telefon sprawdza, że rozmawia z zamkiem znającym kod.
- `tag_P = HMAC-SHA256(code, "P" ‖ T)`, `sig_P = Sign(sk_P, "JANUS-PAIR" ‖ T)`: zamek sprawdza, że telefon zna kod i ma klucz prywatny.
- `sig_L = Sign(sk_L, "JANUS-PAIR-RES" ‖ T ‖ status ‖ user_id)`: telefon sprawdza go kluczem `pk_L` z PAIR_RESP (potwierdzonym przez `tag_L`) i odrzuca PAIR_RESULT bez poprawnego podpisu. Bez tego napastnik w zasięgu radia mógłby podrobić np. AUTH_FAILED, gdy zamek już zapisał właściciela.
- Po sukcesie zamek zapisuje telefon jako OWNER z `user_id` = 1.
- `status` przyjmuje kody z sekcji „Kody wyniku”: OK, AUTH_FAILED (zły `tag_P` albo `sig_P`), PAIRING_CLOSED, INTERNAL_ERROR. `user_id` ma znaczenie tylko przy OK, inaczej 0.
- PAIR_REQ poza oknem parowania albo przy niepustej liście: zamek od razu odpowiada PAIR_RESULT z PAIRING_CLOSED (zamiast PAIR_RESP), bez `sig_L`. Telefon nie ma jeszcze zaufanego `pk_L`, a ta odpowiedź niczego w zamku nie zmienia.

## Sesja (każda komenda)

| # | Kierunek | Typ | Payload |
|---|---|---|---|
| 1 | T→Z | HELLO | `user_id u8`, `n_P` (16 B) |
| 2 | Z→T | CHALLENGE | `n_L` (16 B) |
| 3 | T→Z | COMMAND | `cmd u8`, `args_len u8`, `args`, `sig_P` |
| 4 | Z→T | RESULT | `result u8`, `status` (4 B), `data_len u8`, `data`, `sig_L` |

- `sig_P = Sign(sk_P, "JANUS-CMD" ‖ lock_id ‖ n_P ‖ n_L ‖ cmd ‖ args_len ‖ args)`, czyli podpis obejmuje cały payload COMMAND przed `sig_P`.
- `sig_P` zajmuje resztę payloadu za `args`. Dzięki `args_len` zamek znajduje podpis także przy nieznanej komendzie, a podpis sprawdza przed BAD_REQUEST (patrz kolejność kodów). Największy COMMAND (ADD_USER): 1 + 1 + 109 + 72 = 183 B.
- `sig_L = Sign(sk_L, "JANUS-RES" ‖ n_P ‖ n_L ‖ cmd ‖ result ‖ status ‖ data_len ‖ data)`
- `n_L` pochodzi ze sprzętowego RNG, obsługuje jedną komendę i wygasa po 5 s (liczone do odebrania COMMAND).

### RESULT
- Zamek podpisuje każdy RESULT, także odmowę. Telefon odrzuca każdą odpowiedź bez poprawnego `sig_L`, więc nie potrzebuje osobnych reguł dla kodów błędu.
- `status` jest wypełniony tylko po poprawnym podpisie komendy. Przy AUTH_FAILED, EXPIRED i LOCKED_OUT to 4 bajty zer.
- `data` jest niepusta tylko przy OK, i to tylko dla ADD_USER i LIST_USERS (patrz tabela komend). W pozostałych przypadkach `data_len = 0`.
- Na LOCK i UNLOCK zamek odpowiada dopiero po zakończeniu ruchu, ze statusem odczytanym po ruchu. Telefon czeka na RESULT do ok. 3,5 s.
- Największy RESULT (LIST_USERS z 8 użytkownikami): 1 + 4 + 1 + 152 + 72 = 230 B payloadu, mieści się w MTU 247.

### Komendy

| cmd | Nazwa | Rola | args | `data` przy OK |
|---|---|---|---|---|
| 0x01 | GET_STATUS | każda | – | – |
| 0x02 | LOCK | każda | – | – |
| 0x03 | UNLOCK | każda | – | – |
| 0x10 | ADD_USER | OWNER, ADMIN | `pk`, `role u8` (ADMIN albo USER), `name_len u8`, `name` (UTF-8, do 16 B) | `user_id u8` (nadany) |
| 0x11 | REMOVE_USER | OWNER, ADMIN | `user_id u8` | – |
| 0x12 | LIST_USERS | OWNER, ADMIN | – | dla każdego zajętego miejsca: `user_id u8`, `role u8`, `name_len u8`, `name` (bez kluczy publicznych) |

Rola nadawcy pochodzi z listy w zamku, nie z ramki. Kogo dana rola może dodać i usunąć: sekcja „Użytkownicy i role”.

### Kody wyniku
Jedna tabela dla `result` w RESULT i `status` w PAIR_RESULT. Zakresy: 0x0_ autoryzacja, 0x1_ ruch, 0x2_ użytkownicy, 0x3_ parowanie, więc nowe kody dopisujemy bez przenumerowania.

| Kod | Nazwa | Kiedy | `status` |
|---|---|---|---|
| 0x00 | OK | komenda wykonana; przy LOCK i UNLOCK gałka dojechała do celu albo już tam stała | tak |
| 0x01 | AUTH_FAILED | nieznany `user_id` albo błędny podpis (celowo jeden kod); w parowaniu zły `tag_P` albo `sig_P` | zera |
| 0x02 | EXPIRED | `n_L` wygasł albo został już użyty; nie liczy się do blokady, telefon może od razu zacząć od HELLO | zera |
| 0x03 | LOCKED_OUT | trwa blokada po błędnych podpisach; zamek nie sprawdza podpisu | zera |
| 0x04 | FORBIDDEN | podpis poprawny, rola nie pozwala na komendę albo na jej cel (nadawaną rolę, usuwanego użytkownika) | tak |
| 0x05 | BAD_REQUEST | podpis poprawny, komenda nieznana albo złe `args` (także ADD_USER z rolą inną niż ADMIN i USER) | tak |
| 0x10 | BUSY | trwa ruch (z przycisku albo z innej sesji); dotyczy każdej komendy | tak, `lock` = UNKNOWN |
| 0x11 | LOW_BATTERY | odmowa ruchu: ogniwo poniżej 3,3 V albo brak pomiaru | tak |
| 0x12 | MOTION_FAILED | ruch nie dojechał do celu (zablokowanie, nadmierny prąd, limit czasu, błąd potencjometru); powód widać w `lock` (JAMMED albo FAULT) | tak |
| 0x13 | ABORTED | ruch przerwany przyciskiem na zamku | tak |
| 0x20 | USERS_FULL | ADD_USER przy zajętych wszystkich 8 miejscach | tak |
| 0x21 | USER_EXISTS | ADD_USER z kluczem, który już jest na liście | tak |
| 0x22 | NO_SUCH_USER | REMOVE_USER z `user_id`, pod którym nikogo nie ma | tak |
| 0x30 | PAIRING_CLOSED | PAIR_REQ poza oknem parowania albo przy niepustej liście | (tylko PAIR_RESULT) |
| 0xFF | INTERNAL_ERROR | błąd po stronie zamka, np. nieudany zapis do NVS | tak |

Kolejność sprawdzania w zamku, gdy pasuje kilka kodów: LOCKED_OUT → EXPIRED → AUTH_FAILED → BAD_REQUEST (nieznana komenda) → FORBIDDEN (komenda) → BAD_REQUEST (złe `args`) → FORBIDDEN (cel: nadawana rola albo rola usuwanego) → BUSY → LOW_BATTERY (tylko LOCK i UNLOCK) → wykonanie.

REMOVE_USER pustego miejsca nie ma celu do sprawdzenia i kończy się NO_SUCH_USER przy wykonaniu. Nic to nie zdradza, bo OWNER i ADMIN i tak widzą listę.

### Status (4 B)
`lock u8` (0 UNKNOWN, 1 LOCKED, 2 UNLOCKED, 3 JAMMED, 4 FAULT), `door u8` (0 CLOSED, 1 OPEN), `battery u8` (%), `flags u8` (bit 0: ładowanie).

- `battery`: przybliżenie z napięcia ogniwa (3,0 V = 0 %, 4,2 V = 100 %), z ostatniego pomiaru poza ruchem silnika. W trakcie ładowania zawyżone.
- bit 0 `flags`: trwa cykl ładowania (wyjście CHG ładowarki). Po naładowaniu bit gaśnie, mimo że USB jest dalej podłączone.

`lock` jest zawsze liczony z bieżącego odczytu potencjometru:
- LOCKED / UNLOCKED: gałka stoi na krańcu (także po ręcznym przekręceniu);
- JAMMED: gałka stoi między krańcami, ostatni ruch nie dojechał do celu (zablokowanie, nadmierny prąd albo limit czasu), a od tamtej pory zamek nie odczytał gałki na krańcu;
- UNKNOWN: gałka stoi między krańcami bez nieudanego ruchu (np. przekręcona ręcznie albo ruch przerwany);
- FAULT: odczyt potencjometru poza zakresem montażu, np. urwany przewód. Pozycji nie da się zmierzyć, więc zamek odmawia ruchu.

## Zasady bezpieczeństwa
- Nieznany `user_id` i błędny podpis dają tę samą odpowiedź (brak możliwości sprawdzenia, kto jest na liście). Przy nieznanym `user_id` zamek i tak weryfikuje podpis, na kluczu zastępczym, żeby po czasie odpowiedzi nie dało się poznać, czy `user_id` jest na liście. Oba przypadki liczą się do blokady.
- Stan zamka zdradzany wyłącznie w RESULT po poprawnym podpisie.
- Blokada po błędach:
  - Każdy AUTH_FAILED na COMMAND zwiększa licznik błędów. Poprawny podpis zeruje licznik i `k`.
  - Nieudane parowanie nie zmienia licznika: wymaga przycisku na zamku i kodu z naklejki, a przy pustej liście nie ma komend do zablokowania.
  - Po 5 błędach z rzędu zamek włącza globalną blokadę na 2^k s. `k` = 1 przy pierwszej blokadzie i rośnie o 1 przy każdej następnej, do 8 (od 2 s do 256 s).
  - Po końcu blokady licznik liczy od zera.
  - EXPIRED i LOCKED_OUT nie zmieniają licznika (przy LOCKED_OUT zamek nie sprawdza podpisu).
  - Stan blokady jest tylko w RAM: restart wymaga dostępu do zamka od środka.
- Połączenie dłuższe niż 30 s zamek zrywa.
- Reset (oba przyciski naraz przez 10 s): czyści listę użytkowników; klucz zamka i kod zostają.

## Do ustalenia
- UUID usługi i charakterystyk
- wartości pola `type` ramki (PAIR_REQ … RESULT)
- reklamy BLE: co zamek rozgłasza (nazwa, `lock_id`?)
- pole `door` w statusie, dopóki kontaktron nie jest obsługiwany (np. nowa wartość UNKNOWN albo usunięcie pola)
- później: SET_NET_CONFIG (Wi-Fi/MQTT, zaszyfrowane do `pk_L`)
