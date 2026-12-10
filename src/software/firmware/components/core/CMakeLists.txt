# lock_ctrl i io są zależnościami publicznymi, bo core.h używa ich typów.
# FreeRTOS i log to wspólne zależności każdego komponentu ESP-IDF.
idf_component_register(SRCS "core.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lock_ctrl io)
