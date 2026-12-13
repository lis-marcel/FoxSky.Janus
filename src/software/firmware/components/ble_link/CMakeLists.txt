# protocol jest publiczne, bo ble_link.h używa jego typów.
# bt to NimBLE (host i kontroler BLE) z ESP-IDF; prywatne, bo ble_link.h
# nie pokazuje typów NimBLE.
idf_component_register(SRCS "ble_link.c"
                       INCLUDE_DIRS "include"
                       REQUIRES protocol
                       PRIV_REQUIRES bt)
