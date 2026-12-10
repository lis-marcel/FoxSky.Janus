# Pliki źródłowe wymieniamy jawnie: każdy nowy plik dopisujemy tutaj.
# Kolejne moduły (core, lock_ctrl, auth, ...) trafią do katalogu components/.
# auth_selftest.c jest TYMCZASOWY: test auth bez telefonu, do usunięcia z ble_link.
idf_component_register(SRCS "main.c" "auth_selftest.c"
                       INCLUDE_DIRS ".")
