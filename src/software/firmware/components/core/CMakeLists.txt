# lock_ctrl jest zależnością publiczną, bo core.h używa typów z lock_ctrl.h.
# FreeRTOS i log to wspólne zależności każdego komponentu ESP-IDF.
idf_component_register(SRCS "core.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lock_ctrl)
