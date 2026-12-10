# esp_adc i esp_driver_gpio są publiczne, bo adc_shared.h używa typów
# adc_channel_t, adc_cali_handle_t i gpio_num_t.
idf_component_register(SRCS "adc_shared.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_adc esp_driver_gpio)
