/*
 * A small driver for the Sensirion SCD41 CO2 sensor (SCD4x family) over I2C, single shot only.
 * Command codes, timings, conversions and the CRC are from the Sensirion SCD4x datasheet.
 * Copyright 2026 The yngest Authors
 * SPDX-License-Identifier: Apache-2.0
 */
#include "scd4x.h"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "scd4x";

#define SCD4X_ADDR 0x62
#define SCD4X_I2C_HZ 100000 /* the sensor allows 400 kHz; 100 kHz is safer on jumper wires with weak pull-ups */
#define SCD4X_XFER_MS 100

/* Commands (datasheet, command overview) and their execution times in ms */
#define CMD_STOP_PERIODIC 0x3f86 /* 500 ms */
#define CMD_WAKE_UP 0x36f6       /* 30 ms, the sensor does not acknowledge it */
#define CMD_SERIAL 0x3682        /* 1 ms */
#define CMD_SINGLE_SHOT 0x219d   /* 5000 ms */
#define CMD_DATA_READY 0xe4b8    /* 1 ms */
#define CMD_READ 0xec05          /* 1 ms */

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static int64_t s_shot_started_us;

/* CRC-8, polynomial 0x31, init 0xff, over each 16-bit word */
static uint8_t crc8(const uint8_t *data, int len)
{
    uint8_t crc = 0xff;
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static esp_err_t send_cmd(uint16_t cmd)
{
    uint8_t buf[2] = {cmd >> 8, cmd & 0xff};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), SCD4X_XFER_MS);
}

/* "Send command and fetch result": write the command, wait its execution time, read n words with CRC. */
static esp_err_t read_words(uint16_t cmd, uint32_t exec_ms, uint16_t *words, int n)
{
    esp_err_t err = send_cmd(cmd);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(exec_ms) + 1);
    uint8_t buf[9];
    err = i2c_master_receive(s_dev, buf, (size_t)n * 3, SCD4X_XFER_MS);
    if (err != ESP_OK) {
        return err;
    }
    for (int i = 0; i < n; i++) {
        if (crc8(&buf[i * 3], 2) != buf[i * 3 + 2]) {
            ESP_LOGW(TAG, "CRC mismatch in word %d of command 0x%04x", i, cmd);
            return ESP_ERR_INVALID_CRC;
        }
        words[i] = (uint16_t)(buf[i * 3] << 8 | buf[i * 3 + 1]);
    }
    return ESP_OK;
}

esp_err_t scd4x_init(gpio_num_t sda, gpio_num_t scl)
{
    i2c_master_bus_config_t bus = {
        .i2c_port = -1, /* any free port */
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus, &s_bus);
    if (err != ESP_OK) {
        return err;
    }
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = SCD4X_ADDR,
        .scl_speed_hz = SCD4X_I2C_HZ,
    };
    return i2c_master_bus_add_device(s_bus, &dev, &s_dev);
}

esp_err_t scd4x_prepare(void)
{
    send_cmd(CMD_WAKE_UP); /* no acknowledge by design, so the result says nothing */
    vTaskDelay(pdMS_TO_TICKS(30));
    esp_err_t err = send_cmd(CMD_STOP_PERIODIC);
    vTaskDelay(pdMS_TO_TICKS(500));
    return err;
}

esp_err_t scd4x_serial(uint64_t *serial)
{
    uint16_t w[3];
    esp_err_t err = read_words(CMD_SERIAL, 1, w, 3);
    if (err == ESP_OK) {
        *serial = ((uint64_t)w[0] << 32) | ((uint64_t)w[1] << 16) | w[2];
    }
    return err;
}

esp_err_t scd4x_start_single_shot(void)
{
    s_shot_started_us = esp_timer_get_time();
    return send_cmd(CMD_SINGLE_SHOT);
}

esp_err_t scd4x_read(scd4x_reading_t *out, uint32_t timeout_ms)
{
    /* No command may be sent while the single shot runs, so wait out its time first. */
    int64_t ready_at = s_shot_started_us + (int64_t)SCD4X_SINGLE_SHOT_MS * 1000;
    int64_t now = esp_timer_get_time();
    if (now < ready_at) {
        vTaskDelay(pdMS_TO_TICKS((ready_at - now) / 1000) + 1);
    }
    int64_t give_up = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    uint16_t status = 0;
    esp_err_t err;
    for (;;) {
        err = read_words(CMD_DATA_READY, 1, &status, 1);
        if (err == ESP_OK && (status & 0x07ff) != 0) {
            break; /* the lowest 11 bits are 0 while no data is ready */
        }
        if (esp_timer_get_time() > give_up) {
            return err == ESP_OK ? ESP_ERR_TIMEOUT : err;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    uint16_t w[3];
    err = read_words(CMD_READ, 1, w, 3);
    if (err != ESP_OK) {
        return err;
    }
    out->co2_ppm = w[0];
    out->temp_c = -45.0f + 175.0f * (float)w[1] / 65535.0f;
    out->rh_pct = 100.0f * (float)w[2] / 65535.0f;
    return ESP_OK;
}

void scd4x_deinit(void)
{
    if (s_dev) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    if (s_bus) {
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
    }
}
