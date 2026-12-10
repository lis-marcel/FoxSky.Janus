# pins.h zostaje w src/ (tak ustala CLAUDE.md), stąd prywatna ścieżka do niego.
# Zależności są prywatne, bo io.h używa tylko typów standardowych i esp_err_t.
# adc_shared: pomiar VBAT przez wspólny, chroniony mutexem ADC1.
idf_component_register(SRCS "io.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "../../src"
                       PRIV_REQUIRES adc_shared esp_driver_gpio esp_timer)
