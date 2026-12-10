# lock_ctrl i io są zależnościami publicznymi, bo core.h używa ich typów.
# esp_timer jest prywatne: tylko core.c liczy nim terminy sygnałów LED.
# auth jest prywatne: core.c pyta go o listę użytkowników, core.h go nie używa.
# FreeRTOS i log to wspólne zależności każdego komponentu ESP-IDF.
idf_component_register(SRCS "core.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lock_ctrl io
                       PRIV_REQUIRES auth esp_timer)
