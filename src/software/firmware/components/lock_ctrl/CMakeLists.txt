# pins.h zostaje w src/ (tak ustala CLAUDE.md), stąd prywatna ścieżka do niego.
# adc_shared jest prywatne, bo lock_ctrl.h nie używa już typów ADC:
# jednostkę i mutex ADC1 trzyma adc_shared.
idf_component_register(SRCS "lock_ctrl.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "../../src"
                       PRIV_REQUIRES adc_shared esp_driver_gpio esp_rom esp_timer)
