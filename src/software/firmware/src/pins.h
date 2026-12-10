/*
 * pins.h – przypisanie pinów płytki Janus v1.1 (ESP32-C6-MINI-1-H8)
 *
 * Źródło: schemat, arkusz MCU PINOUT (21.11.2026).
 * Każda zmiana tutaj musi zgadzać się ze schematem. Nie zgadujemy pinów.
 */
#pragma once

#include "driver/gpio.h"

/* --- Wejścia --- */
#define PIN_REED        GPIO_NUM_0   /* kontaktron drzwi, pull-up 1M na płytce */
#define PIN_USB_PG      GPIO_NUM_1   /* zasilanie z USB obecne, aktywne niskim */
#define PIN_VBAT_SENSE  GPIO_NUM_2   /* ADC, dzielnik 1M/1M z ogniwa, 100n na wejściu ADC */
#define PIN_ISEN        GPIO_NUM_3   /* ADC, prąd silnika: napięcie na rezystorze
                                        pomiarowym na pinie ISEN DRV8251.
                                        NIGDY nie ustawiać jako wyjście. */
#define PIN_BUTTON1     GPIO_NUM_4   /* aktywny niskim, pull-up 10k, budzi z deep sleep */
#define PIN_BUTTON2     GPIO_NUM_5   /* aktywny niskim, pull-up 10k, budzi z deep sleep */
#define PIN_POT         GPIO_NUM_6   /* ADC1_CH6, suwak potencjometru pozycji */
#define PIN_CHG_STAT    GPIO_NUM_20  /* status ładowarki, aktywne niskim */

/* --- Wyjścia --- */
#define PIN_POT_SUPPLY  GPIO_NUM_7   /* zasilanie potencjometru (włączać tylko na pomiar) */
#define PIN_BOOST_EN    GPIO_NUM_14  /* przetwornica 12 V (TPS61087), 1 = wł. */
#define PIN_CLUTCH_EN   GPIO_NUM_15  /* sprzęgło przez Q1 (AO3400), 1 = wł., pull-down 100k */
#define PIN_MOTOR_IN1   GPIO_NUM_18  /* DRV8251 IN1 */
#define PIN_MOTOR_IN2   GPIO_NUM_19  /* DRV8251 IN2 */

/* LED-y aktywne niskim: anoda na 3V3, więc 0 = świeci, 1 = zgaszona. */
#define PIN_LED1        GPIO_NUM_22  /* D1, niebieska, pin 28 modułu */
#define PIN_LED2        GPIO_NUM_17  /* D2, zielona, pin 30 modułu (RXD0) */
#define PIN_LED3        GPIO_NUM_16  /* D3, czerwona, pin 31 modułu (TXD0),
                                        miga przy starcie od logów ROM */

#define LED_ON   0
#define LED_OFF  1

/*
 * DRV8251: IN1/IN2 = 1/0 przód, 0/1 tył, 0/0 wybieg (potem uśpienie), 1/1 hamowanie.
 * GPIO8 i GPIO9 to piny strap (rozruch), GPIO12/13 to natywny USB. Nie używać.
 */
