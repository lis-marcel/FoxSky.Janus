# lock_ctrl, io i ble_link są zależnościami publicznymi, bo core.h używa ich typów.
# esp_timer jest prywatne: tylko core.c liczy nim terminy sygnałów LED.
# auth jest prywatne: woła go core.c (lista, parowanie, komendy), core.h go nie używa.
# FreeRTOS i log to wspólne zależności każdego komponentu ESP-IDF.
idf_component_register(SRCS "core.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lock_ctrl io ble_link
                       PRIV_REQUIRES auth esp_timer)
