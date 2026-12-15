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
- BLE bez parowania i bez szyfrowania łącza (bez SMP). Bezpieczeństwo jest w warstwie aplikacji, a parowanie BLE ze stałym kluczem niczego by do niego nie dodało. Charakterystyki nie wymagają szyfrowania, więc Android nie pokazuje systemowego okna parowania.
- Zamek przyjmuje jedno połączenie naraz i w jego trakcie się nie rozgłasza. Połączenie trwa najwyżej 30 s (sekcja Zasady bezpieczeństwa), więc po tym czasie zamek znowu jest widoczny. Napastnik w zasięgu może zajmować to jedno połączenie, łącząc się co 30 s od nowa. Przed zagłuszaniem radia i tak nie ma obrony, a przyciski na zamku działają zawsze.
- Jedna usługa GATT z dwiema charakterystykami:

| Element | UUID | Właściwości |
|---|---|---|
| usługa Janus | `3C450001-2DF2-40F5-ABF6-261BE2810E24` | – |
| `REQ` | `3C450002-2DF2-40F5-ABF6-261BE2810E24` | write (z potwierdzeniem), telefon → zamek |
| `RSP` | `3C450003-2DF2-40F5-ABF6-261BE2810E24` | notify, zamek → telefon |

- UUID-y są losowe (wersja 4) i różnią się tylko numerem w pierwszej grupie, więc w logach i w nRF Connect od razu widać, która to charakterystyka. Tabela podaje zapis tekstowy, jak w `UUID.fromString`. W powietrzu BLE przesyła UUID od ostatniego bajtu (little-endian).
- Przed pierwszą ramką telefon negocjuje MTU 247 i włącza powiadomienia `RSP` (CCCD). Wtedy każda ramka mieści się w jednym zapisie i jednym powiadomieniu (największa, RESULT z LIST_USERS, ma 4 + 230 = 234 B, a powiadomienie mieści MTU − 3 = 244 B), więc protokół nie dzieli ramek na części.
- Ramka: `ver u8 | type u8 | len u16 | payload[len]`, `ver = 1`. Jeden zapis `REQ` i jedno powiadomienie `RSP` to dokładnie jedna ramka.
- Żądanie i odpowiedź: każda ramka telefonu dostaje dokładnie jedną odpowiedź albo zerwanie połączenia. Telefon wysyła następną ramkę dopiero po odpowiedzi na poprzednią, a zamek nie wysyła nic bez żądania.
- Ramka niezgodna z protokołem kończy się zerwaniem połączenia bez odpowiedzi. Uczciwy telefon takiej ramki nie wyśle, więc nie ma komu wyjaśniać błędu. Niezgodna jest ramka:
  - ze złą wersją albo złą długością (`len` różne od długości zapisu minus 4, payload niezgodny z tabelami niżej),
  - z typem nieznanym, wysyłanym przez zamek albo nieoczekiwanym w danym kroku (np. COMMAND bez HELLO),
  - wysłana przed odpowiedzią na poprzednią, przy MTU poniżej 247 albo bez włączonych powiadomień `RSP`.

### Typy ramek

| `type` | Nazwa | Kierunek |
|---|---|---|
| 0x01 | PAIR_REQ | T→Z |
| 0x02 | PAIR_RESP | Z→T |
| 0x03 | PAIR_CONFIRM | T→Z |
| 0x04 | PAIR_RESULT | Z→T |
| 0x11 | HELLO | T→Z |
| 0x12 | CHALLENGE | Z→T |
| 0x13 | COMMAND | T→Z |
| 0x14 | RESULT | Z→T |

- Starsza cyfra to zakres, jak w kodach wyniku: 0x0_ parowanie, 0x1_ sesja. Młodsza to numer kroku z tabel w sekcjach Parowanie i Sesja, więc typ nieparzysty wysyła telefon, a parzysty zamek. Nowe wiadomości dopisujemy bez przenumerowania.
- 0x00 nie jest typem: wyzerowany bufor nie może udawać ramki (tak samo jak przy rolach).

## Reklamy BLE
Gdy nie ma połączenia, zamek rozgłasza się zawsze (reklama łączliwa, legacy, najwyżej 31 B).

| Gdzie | Pole AD | Treść |
|---|---|---|
| reklama (29 B) | Flags (0x01) | 0x06: LE General Discoverable, bez BR/EDR |
| | Service Data, 128-bit UUID (0x21) | UUID usługi Janus ‖ `lock_id` (8 B, kolejność bajtów jak w QR) |
| odpowiedź na skanowanie (7 B) | Complete Local Name (0x09) | `Janus`, takie samo w każdym zamku |

- Aplikacja szuka zamka po `lock_id`, który zna z naklejki (parowanie) albo z własnej listy zamków. Na Androidzie: `ScanFilter.Builder().setServiceData(ParcelUuid(uuidUsługi), lockId)`. Bez `lock_id` w reklamie musiałaby łączyć się po kolei z każdym zamkiem w zasięgu, bo protokół nie ma wiadomości „kim jesteś”.
- Service Data, a nie lista UUID usług z danymi producenta: lista z jednym 128-bitowym UUID (18 B) i dane producenta z `lock_id` (12 B) razem z Flags nie mieszczą się w 31 B, a Service Data niesie UUID i `lock_id` w 26 B. Dane producenta wymagałyby też numeru firmy nadanego przez Bluetooth SIG.
- `lock_id` nie jest tajny (tajny jest `code`). Stały identyfikator zdradza zresztą już stały adres BLE zamka, a zamek wisi na drzwiach, więc śledzenie go nic nie daje.
- Reklama nie zawiera stanu zamka ani informacji o oknie parowania. Stan zamka zamek zdradza tylko w RESULT po poprawnym podpisie (sekcja Zasady bezpieczeństwa).
- Nazwa jest dla ludzi (np. nRF Connect w testach); aplikacja z niej nie korzysta.

## Tożsamość zamka
Przy pierwszym uruchomieniu zamek generuje:
- parę kluczy P-256 (`sk_L`, `pk_L`),
- `lock_id` (8 B, losowy),
- kod konfiguracyjny `code` (16 B, losowy).

`lock_id` i `code` trafiają do kodu QR na naklejce wewnątrz obudowy. Treść QR: `JANUS1:<lock_id>:<code>`, oba pola szesnastkowo wielkimi literami (16 i 32 znaki), np. `JANUS1:0123456789ABCDEF:00112233445566778899AABBCCDDEEFF`.
- `1` w prefiksie to wersja formatu QR, niezależna od `ver` ramki.
- Same wielkie litery, cyfry i `:` mieszczą się w trybie alfanumerycznym QR, więc kod jest mniejszy niż w trybie bajtowym.
- Zamek wypisuje tę treść w logu przez USB przy każdym starcie i przy otwarciu okna parowania, więc zgubioną naklejkę da się odtworzyć. Kto ma dostęp do USB, jest już w środku i może też zrobić reset.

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

### Kody QR między telefonami
Protokół BLE nie przenosi klucza nowego telefonu do administratora ani `lock_id` i `pk_L` do nowego telefonu. Oba telefony wymieniają je twarzą w twarz, kodami QR na ekranach. Formaty, tak jak naklejka, mają tylko wielkie litery, cyfry i `:` (tryb alfanumeryczny QR), więc dane binarne i nazwy są zapisane szesnastkowo. Cyfra w prefiksie to wersja formatu.

| Kod | Treść | Kto pokazuje |
|---|---|---|
| klucz | `JANUSKEY1:<pk>:<name>` | nowy telefon („Mój klucz”) |
| zaproszenie | `JANUSINV1:<lock_id>:<user_id>:<role>:<pk_L>:<lock_name>` | administrator, po udanym ADD_USER |

- `pk`, `pk_L`: 91 B, 182 znaki. `lock_id`: 16 znaków. `user_id`: 2 znaki, nadany w `data` odpowiedzi na ADD_USER; nowy telefon potrzebuje go do HELLO.
- `role`: 2 znaki, rola nadana w ADD_USER (02 ADMIN, 03 USER). Nowy telefon nie może jej sprawdzić w zamku (USER nie ma LIST_USERS), więc dostaje ją w zaproszeniu i na jej podstawie pokazuje albo ukrywa zarządzanie użytkownikami. To tylko podpowiedź dla ekranów: o uprawnieniach decyduje rola zapisana w zamku.
- `name`: nazwa proponowana dla nowego użytkownika, UTF-8 do 16 B, może być pusta. Administrator może ją zmienić przed ADD_USER.
- `lock_name`: nazwa zamka z telefonu administratora, UTF-8 do 32 B, może być pusta. Zamek jej nie zna; to tylko podpowiedź dla nowego telefonu.
- Przebieg: nowy telefon pokazuje klucz → administrator skanuje go i wysyła ADD_USER → administrator pokazuje zaproszenie → nowy telefon skanuje je i zapisuje zamek.
- Żaden z kodów nie zawiera sekretu. Komendę podpisze tylko telefon, którego klucz dopisało ADD_USER, a `pk_L` służy wyłącznie do sprawdzania `sig_L`.
- Kodu QR nie da się podrobić zdalnie, ale można podsunąć fałszywy na ekranie. Dlatego administrator dodaje tylko telefon, który ma przed sobą, i zaproszenie skanuje się z jego ekranu.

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
- W jednym połączeniu telefon może wykonać kilka komend, każdą od nowego HELLO. Nowy HELLO unieważnia poprzednie `n_L`.

### RESULT
- Zamek podpisuje każdy RESULT, także odmowę. Telefon odrzuca każdą odpowiedź bez poprawnego `sig_L`, więc nie potrzebuje osobnych reguł dla kodów błędu.
- `status` jest wypełniony tylko po poprawnym podpisie komendy. Przy AUTH_FAILED, EXPIRED i LOCKED_OUT to 4 bajty zer.
- `data` jest niepusta tylko przy OK, i to tylko dla ADD_USER i LIST_USERS (patrz tabela komend). W pozostałych przypadkach `data_len = 0`.
- Na LOCK i UNLOCK zamek odpowiada dopiero po zakończeniu ruchu, ze statusem odczytanym po ruchu. Ruch silnika trwa najwyżej 13 s (zwykle ok. 9 s, patrz „Pozycja gałki”), a telefon czeka na RESULT do 14 s: zapas jest na sprzęgło, odczyt pozycji i podpisy.
- Rozłączenie w trakcie ruchu nie przerywa ruchu, a RESULT przepada. Telefon sprawdza wynik przez GET_STATUS w następnym połączeniu.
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
| 0x10 | BUSY | trwa ruch (z przycisku albo z innej sesji) albo kalibracja; dotyczy każdej komendy | tak, `lock` = UNKNOWN |
| 0x11 | LOW_BATTERY | odmowa ruchu: ogniwo poniżej 3,3 V albo brak pomiaru | tak |
| 0x12 | MOTION_FAILED | ruch nie dojechał do celu (zablokowanie, nadmierny prąd, limit czasu, błąd potencjometru); powód widać w `lock` (JAMMED albo FAULT) | tak |
| 0x13 | ABORTED | ruch przerwany przyciskiem na zamku | tak |
| 0x14 | NOT_CALIBRATED | odmowa ruchu: zamek nie ma zapisanych punktów gałki (sekcja „Pozycja gałki”) | tak, `lock` = UNKNOWN albo FAULT |
| 0x20 | USERS_FULL | ADD_USER przy zajętych wszystkich 8 miejscach | tak |
| 0x21 | USER_EXISTS | ADD_USER z kluczem, który już jest na liście | tak |
| 0x22 | NO_SUCH_USER | REMOVE_USER z `user_id`, pod którym nikogo nie ma | tak |
| 0x30 | PAIRING_CLOSED | PAIR_REQ poza oknem parowania albo przy niepustej liście | (tylko PAIR_RESULT) |
| 0xFF | INTERNAL_ERROR | błąd po stronie zamka, np. nieudany zapis do NVS | tak |

Kolejność sprawdzania w zamku, gdy pasuje kilka kodów: LOCKED_OUT → EXPIRED → AUTH_FAILED → BAD_REQUEST (nieznana komenda) → FORBIDDEN (komenda) → BAD_REQUEST (złe `args`) → FORBIDDEN (cel: nadawana rola albo rola usuwanego) → BUSY → LOW_BATTERY (tylko LOCK i UNLOCK) → NOT_CALIBRATED (tylko LOCK i UNLOCK) → wykonanie.

REMOVE_USER pustego miejsca nie ma celu do sprawdzenia i kończy się NO_SUCH_USER przy wykonaniu. Nic to nie zdradza, bo OWNER i ADMIN i tak widzą listę.

### Status (4 B)
`lock u8` (0 UNKNOWN, 1 LOCKED, 2 UNLOCKED, 3 JAMMED, 4 FAULT, 5 LOCKED_SINGLE), `door u8` (0 UNKNOWN, 1 CLOSED, 2 OPEN), `battery u8` (%), `flags u8` (bit 0: ładowanie).

- `door`: 0 znaczy „nie wiadomo”, tak jak w `lock`. Dopóki zamek nie obsługuje kontaktronu, zawsze wysyła 0, a aplikacja nie pokazuje stanu drzwi.
- `battery`: przybliżenie z napięcia ogniwa (3,0 V = 0 %, 4,2 V = 100 %), z ostatniego pomiaru poza ruchem silnika. W trakcie ładowania zawyżone.
- bit 0 `flags`: trwa cykl ładowania (wyjście CHG ładowarki). Po naładowaniu bit gaśnie, mimo że USB jest dalej podłączone.

`lock` jest zawsze liczony z bieżącego odczytu potencjometru:
- LOCKED / UNLOCKED: gałka stoi na krańcu (także po ręcznym przekręceniu);
- LOCKED_SINGLE: gałka stoi w punkcie „zamknięty na jedno przekręcenie”. To tylko rozpoznawany stan, a nie cel ruchu: LOCK zawsze zamyka do końca;
- JAMMED: gałka stoi między krańcami (także w punkcie jednego przekręcenia), ostatni ruch nie dojechał do celu (zablokowanie, nadmierny prąd albo limit czasu), a od tamtej pory zamek nie odczytał gałki na krańcu;
- UNKNOWN: gałka stoi między punktami bez nieudanego ruchu (np. przekręcona ręcznie albo ruch przerwany), trwa ruch albo kalibracja, albo zamek nie jest skalibrowany;
- FAULT: potencjometr odłączony albo odczyt poza zakresem montażu. Pozycji nie da się zmierzyć, więc zamek odmawia ruchu.

#### Pozycja gałki
Zamek zna trzy punkty: otwarty, zamknięty na jedno przekręcenie i zamknięty do końca. Każdy to napięcie potencjometru, które użytkownik zapisuje w kalibracji przyciskami na zamku (`ARCHITECTURE.md`, sekcja Kalibracja). Punkt jednego przekręcenia leży między dwoma pozostałymi, a kierunek jest dowolny: przy drzwiach lewych i prawych napięcie rośnie w przeciwne strony.

Bez kalibracji zamek nie rusza silnikiem (NOT_CALIBRATED) i zgłasza `lock` = UNKNOWN. Z domyślnymi wartościami mógłby na innych drzwiach zgłosić LOCKED, choć rygiel nie jest wysunięty.

Telefon punktów nie zna i nie potrzebuje. Liczby w tabeli dotyczą zamków, na których testujemy Janusa; wynika z nich m.in. czas oczekiwania na RESULT. Zamek o dłuższej drodze gałki wymaga innego przełożenia.

| Wielkość | Wartość |
|---|---|
| pełna droga gałki | 2,75 obrotu |
| potencjometr | 10 obrotów (3600°), 10 kΩ |
| przełożenie gałka → potencjometr | 1 : 3,64 (2,75 obrotu gałki = ok. 10 obrotów potencjometru) |
| zakres odczytu potencjometru | 0 do ok. 3210 mV, ok. 1170 mV na obrót gałki |
| LOCKED, UNLOCKED | od 200 mV przed punktem i wszystko za nim |
| LOCKED_SINGLE | do 200 mV od punktu w obie strony |
| najmniejszy odstęp sąsiednich punktów | 500 mV |
| prędkość gałki | 2 obroty w ok. 7 s (pomiar na drzwiach) |
| droga między krańcami | do 2,75 obrotu gałki, ok. 9–10 s |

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
- Reset (oba przyciski naraz przez 10 s): czyści listę użytkowników; klucz zamka, kod i kalibracja zostają.

## Do ustalenia
- później: SET_NET_CONFIG (Wi-Fi/MQTT, zaszyfrowane do `pk_L`)
