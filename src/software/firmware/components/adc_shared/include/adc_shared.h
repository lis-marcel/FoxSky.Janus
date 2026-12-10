/*
 * adc_shared.h – wspólny dostęp do ADC1 dla lock_ctrl (POT, IPROPI) i io (VBAT).
 *
 * Sterownik ESP-IDF nie czeka na zajęty przetwornik, tylko od razu zwraca
 * błąd. Bez wspólnej blokady odczyt VBAT mógłby zepsuć odczyt POT w pętli
 * ruchu i zakończyć ruch fałszywym POT_FAULT. Moduł trzyma jedyną jednostkę
 * ADC1 i szereguje wszystkie odczyty mutexem.
 */
#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"

/* Jedno wejście analogowe. Pamięć trzyma moduł, który z niego korzysta
 * (zmienna statyczna), więc adc_shared nic nie alokuje dla wejść. */
typedef struct {
    adc_channel_t chan;
    adc_cali_handle_t cali;
} adc_input_t;

/* Tworzy jednostkę ADC1 i mutex. Wołać raz w main, przed init modułów,
 * które czytają ADC. */
esp_err_t adc_shared_init(void);

/* Przygotowuje wejście na pinie z pins.h: kanał ADC1, tłumienie 12 dB,
 * kalibracja. Pin spoza ADC1 daje błąd. */
esp_err_t adc_shared_input_init(gpio_num_t pin, adc_input_t *in);

/* Średnia z kilku próbek po kalibracji, w mV. Gdy ADC czyta inne zadanie,
 * czeka na swoją kolej zamiast od razu zwracać błąd. */
esp_err_t adc_shared_read_mv(const adc_input_t *in, uint16_t *out_mv);
