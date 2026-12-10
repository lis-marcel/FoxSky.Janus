# Sam nagłówek, bez plików .c: komponent istnieje po to, żeby auth, core
# i ble_link dołączały protocol.h przez REQUIRES, jak każdy inny moduł.
idf_component_register(INCLUDE_DIRS "include")
