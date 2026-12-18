/*
 * Copyright 2026 The yngest Authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A CO2 sensor that sleeps, built on the yngest SDK. A Sensirion SCD41 measures CO2, temperature and
 * humidity once per wake, the reading goes to yngest and on to your database, and the LED
 * lights while CO2 is above the alert threshold.
 *
 * Every wake: start a single-shot measurement, connect while the sensor works (it needs 5 s),
 * sync the twin (wake interval and alert threshold), read the sensor, send one reading, set
 * the LED, sleep. The sensor stays powered and idle while the board sleeps, which keeps its
 * automatic self-calibration working. Pressing BOOT wakes the board for a reading right away.
 *
 * The board must run for years without anyone pressing its reset button, so no wake may hang: the
 * wake guard ends a wake after MAX_AWAKE_S, a failure sends the board to sleep instead of into a
 * reset loop, and every reading after a reset says why the board reset.
 *
 * Endpoints, device root, claim code and Wi-Fi credentials come from the yngest_cfg
 * partition, so this one build runs on any board. menuconfig values are the fallback.
 */
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"
#include "scd4x.h"
#include "yngest.h"

static const char *TAG = "co2_sensor";

#define LED_GPIO ((gpio_num_t)CONFIG_CO2_LED_GPIO)
#define BUTTON_GPIO ((gpio_num_t)CONFIG_CO2_BUTTON_GPIO)
#if CONFIG_CO2_LED_ACTIVE_LOW
#define LED_ON_LEVEL 0
#else
#define LED_ON_LEVEL 1
#endif

/* What the twin may set, and the limits the board accepts. */
#define INTERVAL_MIN_S 30 /* the sensor needs 5 s per shot, connecting takes a few more */
#define INTERVAL_MAX_S 86400
#define ALERT_MIN_PPM 400
#define ALERT_MAX_PPM 5000

/* The slowest good wake: Wi-Fi 20 s, time 10 s, connect and twin 30 s, send 15 s, and an enrolment
 * on the first boot. Anything longer hangs, and the guard ends it. */
#define MAX_AWAKE_S 150

extern const char root_start[] asm("_binary_device_root_crt_start");

/* RTC memory survives deep sleep, so the board remembers its state between wakes. */
RTC_DATA_ATTR static uint32_t s_wakes;
RTC_DATA_ATTR static uint32_t s_interval_s;
RTC_DATA_ATTR static uint16_t s_alert_ppm;
RTC_DATA_ATTR static bool s_alert;
RTC_DATA_ATTR static bool s_sensor_ready; /* false: bring the sensor to idle before the next shot */

static EventGroupHandle_t s_wifi;
static volatile bool s_wifi_stopping;
#define WIFI_UP BIT0

/* ---------- LED ---------- */

static void led_set(bool on)
{
    gpio_set_level(LED_GPIO, on ? LED_ON_LEVEL : !LED_ON_LEVEL);
}

static void led_init(void)
{
    gpio_hold_dis(LED_GPIO); /* released from the hold of the last deep sleep */
    gpio_reset_pin(LED_GPIO);
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
    led_set(s_alert);
}

/* ---------- settings from the twin ---------- */

static uint32_t interval_s(void)
{
    return s_interval_s ? s_interval_s : CONFIG_YNGEST_WAKE_INTERVAL_S;
}

static uint16_t alert_ppm(void)
{
    return s_alert_ppm ? s_alert_ppm : CONFIG_CO2_ALERT_PPM;
}

/* RTC memory is gone after a power loss. A copy in NVS gives the board its interval and
 * threshold back at once, before Wi-Fi and the twin answer. Written only when a value
 * changes, so flash sees a write per change, not per wake. */
static void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("co2_sensor", NVS_READWRITE, &h) == ESP_OK) {
        uint32_t interval = 0;
        uint16_t ppm = 0;
        bool dirty = nvs_get_u32(h, "interval", &interval) != ESP_OK || interval != s_interval_s;
        dirty = nvs_get_u16(h, "alert_ppm", &ppm) != ESP_OK || ppm != s_alert_ppm || dirty;
        if (dirty) {
            nvs_set_u32(h, "interval", s_interval_s);
            nvs_set_u16(h, "alert_ppm", s_alert_ppm);
            nvs_commit(h);
        }
        nvs_close(h);
    }
}

static void settings_restore(void)
{
    nvs_handle_t h;
    if (nvs_open("co2_sensor", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "interval", &s_interval_s);
        nvs_get_u16(h, "alert_ppm", &s_alert_ppm);
        nvs_close(h);
    }
}

/* The app applies desired settings and reports them back, so the delta becomes empty. */
static void on_desired(const char *desired_json, void *ctx)
{
    ESP_LOGI(TAG, "desired: %s", desired_json);
    cJSON *d = cJSON_Parse(desired_json);
    cJSON *rep = cJSON_CreateObject();

    const cJSON *wi = cJSON_GetObjectItemCaseSensitive(d, "wake_interval_s");
    if (cJSON_IsNumber(wi) && wi->valuedouble >= INTERVAL_MIN_S && wi->valuedouble <= INTERVAL_MAX_S) {
        s_interval_s = (uint32_t)wi->valuedouble;
        ESP_LOGI(TAG, "wake interval is now %u s", (unsigned)s_interval_s);
    } else if (wi) {
        ESP_LOGW(TAG, "desired.wake_interval_s must be %d to %d, kept %u", INTERVAL_MIN_S, INTERVAL_MAX_S, (unsigned)interval_s());
    }
    cJSON_AddNumberToObject(rep, "wake_interval_s", interval_s());

    const cJSON *ap = cJSON_GetObjectItemCaseSensitive(d, "co2_alert_ppm");
    if (cJSON_IsNumber(ap) && ap->valuedouble >= ALERT_MIN_PPM && ap->valuedouble <= ALERT_MAX_PPM) {
        s_alert_ppm = (uint16_t)ap->valuedouble;
        ESP_LOGI(TAG, "CO2 alert threshold is now %u ppm", (unsigned)s_alert_ppm);
    } else if (ap) {
        ESP_LOGW(TAG, "desired.co2_alert_ppm must be %d to %d, kept %u", ALERT_MIN_PPM, ALERT_MAX_PPM, (unsigned)alert_ppm());
    }
    cJSON_AddNumberToObject(rep, "co2_alert_ppm", alert_ppm());

    settings_save();

    char *rs = cJSON_PrintUnformatted(rep);
    if (rs) {
        yngest_report(rs);
        cJSON_free(rs);
    }
    cJSON_Delete(rep);
    cJSON_Delete(d);
}

/* ---------- Wi-Fi ---------- */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi, WIFI_UP);
        if (!s_wifi_stopping) {
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "Wi-Fi up, address " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s_wifi, WIFI_UP);
    }
}

static bool wifi_connect(uint32_t timeout_ms)
{
    wifi_config_t wc = {0};
    if (yngest_provisioning_get("wifi_ssid", (char *)wc.sta.ssid, sizeof(wc.sta.ssid)) != ESP_OK) {
        strlcpy((char *)wc.sta.ssid, CONFIG_CO2_WIFI_SSID, sizeof(wc.sta.ssid));
    }
    if (yngest_provisioning_get("wifi_pass", (char *)wc.sta.password, sizeof(wc.sta.password)) != ESP_OK) {
        strlcpy((char *)wc.sta.password, CONFIG_CO2_WIFI_PASSWORD, sizeof(wc.sta.password));
    }
    if (wc.sta.ssid[0] == '\0') {
        ESP_LOGE(TAG, "no Wi-Fi SSID: write wifi_ssid into the yngest_cfg partition or set it in menuconfig");
        return false;
    }
    s_wifi = xEventGroupCreate();
    if (s_wifi == NULL || esp_netif_create_default_wifi_sta() == NULL) {
        ESP_LOGE(TAG, "no memory for Wi-Fi");
        return false;
    }
    /* No ESP_ERROR_CHECK here: it would restart the board at once, and again, until the battery is
     * empty. Offline, the reading stays queued and the next wake tries again. */
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init);
    if (err == ESP_OK) {
        err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi did not start (%s)", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "connecting to Wi-Fi %s", (char *)wc.sta.ssid);
    return xEventGroupWaitBits(s_wifi, WIFI_UP, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms)) & WIFI_UP;
}

/* ---------- sensor ---------- */

/* Start the single shot first, so the 5 s measurement runs while Wi-Fi and TLS connect. */
static bool sensor_start(void)
{
    if (scd4x_init((gpio_num_t)CONFIG_CO2_I2C_SDA_GPIO, (gpio_num_t)CONFIG_CO2_I2C_SCL_GPIO) != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus did not start");
        return false;
    }
    if (!s_sensor_ready) {
        /* After power on, a reset or an error: wake the sensor and stop a periodic measurement. */
        scd4x_prepare();
        uint64_t serial = 0;
        esp_err_t err = scd4x_serial(&serial);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "no answer from the SCD41 at 0x62 on SDA %d, SCL %d (%s): check the wiring",
                     CONFIG_CO2_I2C_SDA_GPIO, CONFIG_CO2_I2C_SCL_GPIO, esp_err_to_name(err));
            return false;
        }
        ESP_LOGI(TAG, "SCD41 serial 0x%012llx", (unsigned long long)serial);
    }
    if (scd4x_start_single_shot() != ESP_OK) {
        ESP_LOGE(TAG, "single shot not started");
        s_sensor_ready = false;
        return false;
    }
    s_sensor_ready = true;
    return true;
}

static const char *wake_reason(void)
{
    switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_TIMER:
        return "timer";
#if SOC_PM_SUPPORT_EXT0_WAKEUP
    case ESP_SLEEP_WAKEUP_EXT0:
        return "button";
#endif
    case ESP_SLEEP_WAKEUP_GPIO:
        return "button";
    default:
        break;
    }
    /* Not a wake from sleep: say why the board started over, so a problem in the field shows in
     * the database and not only on a serial cable. */
    switch (esp_reset_reason()) {
    case ESP_RST_BROWNOUT:
        return "brownout"; /* the supply voltage dropped: a weak charger, cable or battery */
    case ESP_RST_PANIC:
        return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return "watchdog";
    case ESP_RST_SW:
        return "restart"; /* for example into a new firmware */
    default:
        return "power_on";
    }
}

static bool woke_from_sleep(void)
{
    return esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_UNDEFINED;
}

/* One small JSON reading. Without a sensor answer it says so, so the gap shows in the database. */
static void build_reading(char *out, size_t len, const scd4x_reading_t *m, const char *reason)
{
    cJSON *r = cJSON_CreateObject();
    if (m) {
        cJSON_AddNumberToObject(r, "co2_ppm", m->co2_ppm);
        cJSON_AddNumberToObject(r, "temp_c", (int)(m->temp_c * 10 + (m->temp_c < 0 ? -0.5f : 0.5f)) / 10.0);
        cJSON_AddNumberToObject(r, "rh_pct", (int)(m->rh_pct * 10 + 0.5f) / 10.0);
        cJSON_AddBoolToObject(r, "alert", s_alert);
    } else {
        cJSON_AddStringToObject(r, "error", "sensor");
    }
    cJSON_AddNumberToObject(r, "wake", s_wakes);
    cJSON_AddStringToObject(r, "reason", reason);
    if (yngest_guard_trips() > 0) {
        cJSON_AddNumberToObject(r, "hung", yngest_guard_trips()); /* wakes the guard had to end */
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        cJSON_AddNumberToObject(r, "rssi", ap.rssi);
    }
    if (!cJSON_PrintPreallocated(r, out, (int)len, false)) {
        snprintf(out, len, "{\"wake\":%u,\"reason\":\"%s\"}", (unsigned)s_wakes, reason);
    }
    cJSON_Delete(r);
}

/* ---------- sleep ---------- */

static void sleep_now(void)
{
    uint32_t s = interval_s();
    led_set(s_alert);
    gpio_hold_en(LED_GPIO); /* the alert LED stays as it is while the board sleeps */
#if SOC_GPIO_SUPPORT_HOLD_IO_IN_DSLP && !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
    gpio_deep_sleep_hold_en();
#endif
    esp_sleep_enable_timer_wakeup((uint64_t)s * 1000000ULL);
    /* A button that is held or stuck would wake the board again at once, for ever: leave it out of
     * this sleep, the timer still wakes the board. */
    gpio_set_direction(BUTTON_GPIO, GPIO_MODE_INPUT);
    gpio_pullup_en(BUTTON_GPIO);
    vTaskDelay(1);
    bool pressed = gpio_get_level(BUTTON_GPIO) == 0;
    if (pressed) {
        ESP_LOGW(TAG, "BOOT is pressed or GPIO %d is held low: only the timer wakes the board this time", BUTTON_GPIO);
    }
#if SOC_PM_SUPPORT_EXT0_WAKEUP
    if (!pressed && esp_sleep_is_valid_wakeup_gpio(BUTTON_GPIO)) {
        esp_sleep_enable_ext0_wakeup(BUTTON_GPIO, 0);
    }
#elif SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
    if (!pressed && esp_sleep_is_valid_wakeup_gpio(BUTTON_GPIO)) {
        esp_deep_sleep_enable_gpio_wakeup(1ULL << BUTTON_GPIO, ESP_GPIO_WAKEUP_GPIO_LOW);
    }
#endif
    ESP_LOGI(TAG, "alert %s, sleeping for %u s (press BOOT to measure now)", s_alert ? "on" : "off", (unsigned)s);
    yngest_before_sleep(); /* after a power loss, yngest then knows the board was asleep */
    esp_deep_sleep_start();
}

void app_main(void)
{
    if (yngest_guard_start(MAX_AWAKE_S) != ESP_OK) {
        ESP_LOGE(TAG, "the wake guard did not start, a hang would keep the board awake");
    }
    s_wakes++;
    const char *reason = wake_reason();
    bool cold_boot = !woke_from_sleep(); /* RTC memory is gone, settings come from NVS */
    if (cold_boot) {
        s_sensor_ready = false;
    }
    led_init();
    ESP_LOGI(TAG, "wake %u, reason %s", (unsigned)s_wakes, reason);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* Never erase silently: the device key lives here. */
        ESP_LOGE(TAG, "NVS needs an erase (%s); that would delete the device identity", esp_err_to_name(err));
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no NVS (%s), so no identity: trying again on the next wake", esp_err_to_name(err));
        sleep_now();
    }
    if (cold_boot) {
        settings_restore();
        ESP_LOGI(TAG, "cold boot: %u s and %u ppm from NVS until the twin answers", (unsigned)interval_s(), (unsigned)alert_ppm());
    }

    yngest_step("start sensor"); /* the last steps go to yngest if the board ever crashes */
    bool measuring = sensor_start();

    if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK) {
        ESP_LOGE(TAG, "network stack did not start, trying again on the next wake");
        sleep_now();
    }
    const yngest_config_t cfg = {
        .mqtt_endpoint = CONFIG_YNGEST_MQTT_ENDPOINT,
        .device_endpoint = CONFIG_YNGEST_DEVICE_ENDPOINT,
        .claim_code = CONFIG_YNGEST_CLAIM_CODE,
        .fw_version = NULL, /* the version in the image: version.txt, PROJECT_VER */
        .root_ca_pem = strstr(root_start, "BEGIN CERTIFICATE") ? root_start : NULL,
        .wake_interval_s = interval_s(),
    };
    if (yngest_init(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "yngest not configured, see the log above");
        sleep_now();
    }
    yngest_on_desired(on_desired, NULL);

    yngest_step("wifi");
    bool online = wifi_connect(20000);
    if (online) {
        err = yngest_wake(30000);
        online = err == ESP_OK;
        if (!online) {
            ESP_LOGW(TAG, "wake failed (%s)", esp_err_to_name(err));
        }
    }

    /* The twin is applied now, so the alert uses the current threshold. */
    scd4x_reading_t m;
    bool have = false;
    if (measuring) {
        yngest_step("read sensor");
        err = scd4x_read(&m, 2000);
        if (err == ESP_OK) {
            have = true;
            s_alert = m.co2_ppm >= alert_ppm();
            led_set(s_alert);
            ESP_LOGI(TAG, "CO2 %u ppm, %.1f C, %.1f %%RH, alert at %u ppm: %s", m.co2_ppm, m.temp_c, m.rh_pct,
                     (unsigned)alert_ppm(), s_alert ? "ON" : "off");
        } else {
            ESP_LOGE(TAG, "reading the SCD41 failed (%s)", esp_err_to_name(err));
            s_sensor_ready = false;
        }
    }
    scd4x_deinit();

    if (online) {
        /* Report the alert and the settings in use every wake, so the twin always shows what the
         * LED shows and which threshold the board applies, also before anything was desired. */
        char rep[96];
        snprintf(rep, sizeof(rep), "{\"alert\":%s,\"co2_alert_ppm\":%u,\"wake_interval_s\":%u}",
                 s_alert ? "true" : "false", (unsigned)alert_ppm(), (unsigned)interval_s());
        yngest_report(rep);
    }
    char reading[CONFIG_YNGEST_QUEUE_PAYLOAD_MAX];
    build_reading(reading, sizeof(reading), have ? &m : NULL, reason);
    ESP_LOGI(TAG, "reading: %s", reading);
    if (yngest_send(reading) != ESP_OK) {
        ESP_LOGW(TAG, "reading not queued");
    }
    if (online) {
        yngest_flush_and_disconnect(15000);
    } else {
        ESP_LOGW(TAG, "offline, %u readings stay queued for the next wake", (unsigned)yngest_queued());
    }
    s_wifi_stopping = true;
    esp_wifi_stop();
    sleep_now();
}
