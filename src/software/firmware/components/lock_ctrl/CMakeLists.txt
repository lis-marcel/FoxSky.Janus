# pins.h zostaje w src/ (tak ustala CLAUDE.md), stąd prywatna ścieżka do niego.
# esp_adc jest publiczne, bo lock_ctrl.h używa typu adc_oneshot_unit_handle_t.
idf_component_register(SRCS "lock_ctrl.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "../../src"
                       REQUIRES esp_adc
                       PRIV_REQUIRES esp_driver_gpio esp_rom esp_timer)
