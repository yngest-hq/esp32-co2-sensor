/*
 * A small driver for the Sensirion SCD41 CO2 sensor (SCD4x family) over I2C, single shot only.
 * Command codes, timings, conversions and the CRC are from the Sensirion SCD4x datasheet.
 * Copyright 2026 The yngest Authors
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Time the sensor needs for one single shot of CO2, temperature and humidity (datasheet maximum). */
#define SCD4X_SINGLE_SHOT_MS 5000

typedef struct {
    uint16_t co2_ppm;
    float temp_c;
    float rh_pct;
} scd4x_reading_t;

/** Open the I2C bus (100 kHz, internal pull-ups on) and add the sensor at address 0x62. */
esp_err_t scd4x_init(gpio_num_t sda, gpio_num_t scl);

/**
 * Bring the sensor to a known idle state after the board was powered or reset: wake it up in case
 * it was powered down, and stop a periodic measurement in case one was running. Takes about 0.5 s.
 */
esp_err_t scd4x_prepare(void);

/** Read the serial number, which also tells whether the sensor answers at all. */
esp_err_t scd4x_serial(uint64_t *serial);

/** Start one single-shot measurement. The result is ready SCD4X_SINGLE_SHOT_MS later. */
esp_err_t scd4x_start_single_shot(void);

/**
 * Wait until the measurement started by scd4x_start_single_shot() is ready, at most timeout_ms,
 * then read it. Every word is checked with its CRC.
 */
esp_err_t scd4x_read(scd4x_reading_t *out, uint32_t timeout_ms);

/** Release the I2C bus. */
void scd4x_deinit(void);

#ifdef __cplusplus
}
#endif
