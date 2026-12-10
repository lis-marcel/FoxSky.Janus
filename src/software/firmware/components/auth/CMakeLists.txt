# protocol jest publiczne, bo auth.h używa jego typów.
# nvs_flash: tożsamość i lista; mbedtls: PSA i PK (klucze, podpisy, skróty);
# bootloader_support: źródło entropii bez radia (bootloader_random_enable);
# esp_timer: ważność n_L i czas blokady.
idf_component_register(SRCS "auth.c"
                       INCLUDE_DIRS "include"
                       REQUIRES protocol
                       PRIV_REQUIRES bootloader_support esp_timer mbedtls nvs_flash)
