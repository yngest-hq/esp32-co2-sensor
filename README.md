# ESP32 CO2 monitor: SCD41, Supabase, Grafana

yngest aims to make secure IoT development easy for AI agents. Agents already build the app, the database and the website. Once a physical device is part of the product, they also need the parts that are easy to leave out and hard to add later: an identity for every device, certificates that renew, signed updates, and a connection that keeps working for years in the field.

yngest puts these parts into one service between your devices and your own database. Your agent sets it up through MCP, and the steps that change your devices wait for your passkey: firmware updates, new data routes, deletions and revokes every time, new devices unless you trusted the agent for an hour in that project. Settings need no passkey, and every change is in the audit log. Each device makes its own key on the chip and gets its own certificate. A device twin carries settings to a device that sleeps, a buffer takes the peaks before they reach your database, and signed firmware updates arrive over the air. Your data lands in your own database; yngest holds it only briefly on the way.

This project shows it on one finished product: an end-to-end CO2 monitor that your coding agent can set up: an ESP32 with a Sensirion SCD41 measures CO2, temperature and humidity, sleeps between readings, and every reading lands as a row in your Supabase project. A Grafana dashboard shows the readings and the state of every sensor. The LED on the board lights while CO2 is above a threshold you set in the device twin, even while the board sleeps.

The project is a solution built on the [yngest](https://yngest.com) ESP-IDF SDK (`yngest/yngest` from the ESP Component Registry). Everything about the sensor is in this project: the SCD41 driver, the measurement, the alert and the LED. The SDK connects it: the key made on the chip, enrolment with a one-time claim code, the device twin, and readings over mutual TLS that survive deep sleep until the server acknowledged them.

```
ESP32 + SCD41 ──mutual TLS──▶ yngest (twin, buffer) ──route──▶ Supabase: yngest.messages ──read-only view──▶ Grafana
      ▲                              │
      └──── co2_alert_ppm, wake_interval_s from the twin (next wake)
```

A reading, as the firmware sends it:

```json
{"co2_ppm":1098,"temp_c":20.3,"rh_pct":53.9,"alert":true,"wake":1,"reason":"power_on","rssi":-60}
```

The SDK wraps every reading in the yngest message envelope (`msg_id`, the measurement time `ts`, the firmware version `fw`). `reason` is `timer` or `button` after sleep, and after a reset why the board started over: `power_on`, `restart` (new firmware), `brownout` (the supply voltage dropped), `crash` or `watchdog`. `hung` appears when the wake guard had to end wakes that hung, with their number. When the sensor does not answer, the reading says `"error":"sensor"` instead of the three values, so a gap shows in the database.

| Twin key (desired) | Range | Default | What it does |
|---|---|---|---|
| `wake_interval_s` | 30 to 86400 | 300 | Seconds between readings |
| `co2_alert_ppm` | 400 to 5000 | 1000 | The LED lights while CO2 is at or above this value |

The board reports both back on every wake, plus `alert`, so the twin shows what the LED shows. Interval and threshold are kept in NVS too, so after a power cut the board uses them before the twin answers.

## What you need

| Part | Why |
|---|---|
| ESP32 dev board with 4 MB flash ("ESP32 DevKit V1" or "NodeMCU-32S" kind) | Wi-Fi, deep sleep, a blue LED on GPIO2 and a BOOT button |
| Sensirion SCD41 on a breakout board, for example the SEK-SCD41 evaluation kit with its 4-wire jumper cable | A photoacoustic CO2 sensor (400 to 5000 ppm) with a single-shot mode for boards that sleep |
| USB cable **with data lines** | Many cheap cables only charge |
| ESP-IDF 5.3 to 5.5 (not 6.x yet), `pip install esptool esp-idf-nvs-partition-gen` | Build, flash, write the provisioning partition |
| A 2.4 GHz Wi-Fi, a Supabase project, a Grafana Cloud account (free tier) | Network, database, dashboard |

## Wiring

The SEK-SCD41 board has a 4-pin JST PH connector. Its jumper cable carries, from pin 1: yellow SCL, black GND, red VDD, green SDA (Sensirion, "Technical Description SEK-SCD41", table 2). Other SCD41 breakouts label their pins: go by the labels, not by the colours.

| Sensor pin | SEK-SCD41 wire | ESP32 pin | Label on the board |
|---|---|---|---|
| VDD | red | 3.3 V | **3V3** or 3.3V (not 5V or VIN) |
| GND | black | GND | GND |
| SDA | green | GPIO21 | **`D21`** on DevKit V1 boards (between `D19` and RX0), 21, G21, IO21 or P21 on others |
| SCL | yellow | GPIO22 | **`D22`** on DevKit V1 boards (between TX0 and `D23`), 22, G22, IO22 or P22 on others |

Boards print the GPIO number in different ways: `D21` on the 30-pin ESP32 DevKit V1, "21", "G21" or "IO21" on NodeMCU-32S, DevKitC and similar boards. They all mean GPIO21. Do not confuse it with a pin that only has 21 in a longer name, such as RX2 or TX2.

The SCD41 runs from 2.4 to 5.5 V, but the ESP32 pins take 3.3 V only, so power the sensor from 3V3. I2C needs pull-ups on SDA and SCL. The firmware turns on the ESP32's internal pull-ups and runs the bus at 100 kHz, which works on the short jumper cable (tested without external resistors). With longer wires, or `no answer from the SCD41`, add 10 kΩ from SDA to 3V3 and from SCL to 3V3. Other pins: `idf.py menuconfig`, menu "CO2 sensor".

## With your coding agent

1. Click **Use this template** on [github.com/yngest-hq/esp32-co2-sensor](https://github.com/yngest-hq/esp32-co2-sensor), or clone it: `git clone https://github.com/yngest-hq/esp32-co2-sensor`.
2. Add the MCP servers: yngest (`claude mcp add --transport http yngest https://mcp.yngest.com/mcp`), Supabase and Grafana (`claude mcp add grafana https://mcp.grafana.com/mcp --transport http --header "X-Grafana-URL: https://<your stack>.grafana.net"`).
3. Ask: "Set up this CO2 monitor with my Supabase and my Grafana." The agent follows [AGENTS.md](AGENTS.md). You confirm device actions with your passkey, choose the database password of the dashboard role, wire the sensor and put the board into download mode.

## By hand

### 1. Build

```bash
cd firmware
idf.py set-target esp32
idf.py build
```

The first build downloads `yngest/yngest` from the ESP Component Registry (`firmware/main/idf_component.yml`, the line `idf.py add-dependency "yngest/yngest^0.2.0"` writes). Nothing about your Wi-Fi, your device or the server is compiled in, so one build runs on every board of that chip.

### 2. Route and device

Create a yngest project, a route of type `supabase` with your project's connection string (`route.test` checks it), and a device:

> Create a device "office-air-1" in my yngest project, wake interval 300 seconds, and give me its claim code.

`device.create` waits for your passkey. The answer has the claim code (one board, once, within 7 days) and a `provisioning` block with `root_pem`, `mqtt_uri` and `device_uri`. For firmware updates, save `signing_key.public_key_pem` from `firmware.list` as `fw-key.pem`.

### 3. Provisioning partition

In a folder **outside the repository** (it holds your Wi-Fi password): `device-root.pem` (the `root_pem`), `fw-key.pem` and `yngest_cfg.csv`:

```
key,type,encoding,value
yngest,namespace,,
mqtt_uri,data,string,mqtts://ingest.eu.yngest.com:8883
device_uri,data,string,https://device.eu.yngest.com:8443
claim_code,data,string,clm_...
root_pem,file,string,device-root.pem
fw_key,file,string,fw-key.pem
wifi_ssid,data,string,My WiFi
wifi_pass,data,string,my wifi password
```

```bash
python -m esp_idf_nvs_partition_gen generate yngest_cfg.csv yngest_cfg.bin 0x6000
```

### 4. Flash

Everything at once, erasing the chip first. Boards that do not enter download mode by themselves (`Wrong boot mode detected (0x13)`): hold BOOT, press and release EN, release BOOT, then esptool with `--before no_reset`.

```bash
python -m esptool --chip esp32 --port PORT -b 460800 --before no_reset write_flash --erase-all \
  0x1000 build/bootloader/bootloader.bin 0x8000 build/partition_table/partition-table.bin \
  0xf000 build/ota_data_initial.bin 0x20000 build/esp32_co2_sensor.bin 0x12000 CFG/yngest_cfg.bin
```

Press EN and watch it with `idf.py -p PORT monitor`. The first boot makes the key on the chip, enrols and sends the first reading. A wake that cannot reach the server keeps its reading on the board and sends it with the next wake.

```
I (643) co2_sensor: wake 1, reason power_on
I (653) co2_sensor: cold boot: 300 s and 1000 ppm from NVS until the twin answers
I (1193) co2_sensor: SCD41 serial 0x35635f073b37
I (1553) yngest: recovery key made on the chip
I (1553) yngest: init, firmware 0.2.0, not enrolled yet, 0 readings queued
I (10393) co2_sensor: Wi-Fi up, address 10.2.253.79
I (19423) yngest: enrolled as dev_1y9qld69kio7lxvd in prj_nh0dxrzczj24g4nh, certificate valid until 2027-12-18T15:23:08Z
I (22833) yngest: first wake after a cold boot: asking for the full desired state
I (22953) co2_sensor: CO2 871 ppm, 21.7 C, 48.4 %RH, alert at 1000 ppm: off
I (22963) co2_sensor: reading: {"co2_ppm":871,"temp_c":21.7,"rh_pct":48.4,"alert":false,"wake":1,"reason":"power_on","rssi":-69}
I (23463) yngest: 1 readings sent and acknowledged
I (24103) co2_sensor: alert off, sleeping for 300 s (press BOOT to measure now)
```

### 5. Change the threshold through the twin

> Set the CO2 alert of office-air-1 to 1500 ppm and the wake interval to 60 seconds.

`twin.set_desired` with `{"co2_alert_ppm":1500,"wake_interval_s":60}`. On the next wake (BOOT wakes it at once):

```
I (9190) co2_sensor: desired: {"co2_alert_ppm":1500,"wake_interval_s":60}
I (9190) co2_sensor: wake interval is now 60 s
I (9190) co2_sensor: CO2 alert threshold is now 1500 ppm
I (9220) co2_sensor: CO2 812 ppm, 20.5 C, 53.3 %RH, alert at 1500 ppm: off
I (9460) yngest: 1 readings sent and acknowledged
I (9670) co2_sensor: alert off, sleeping for 60 s (press BOOT to measure now)
```

### 6. Dashboard

1. In the Supabase SQL editor, run [supabase/dashboard_reader.sql](supabase/dashboard_reader.sql). It creates two views (`dashboard.co2_readings`, `dashboard.co2_sensors`) and a role `dashboard_reader` that may only read them. Then set its password yourself: `alter role dashboard_reader password '...';`.
2. In Grafana Cloud, add a PostgreSQL data source: host and port of the **session pooler** from Supabase's **Connect** dialog (for example `aws-1-eu-west-2.pooler.supabase.com:5432`), database `postgres`, user `dashboard_reader.<your project ref>`, TLS mode `require`.
3. Import [grafana/co2-dashboard.json](grafana/co2-dashboard.json) and pick that data source: CO2 over time with lines at 1000 and 1500 ppm, the current value and the age of the last reading per sensor, temperature, humidity, and a table of the sensors from the device twin. A sensor that missed three wakes shows as `offline` instead of its last value, and the charts keep their axes with a gap.

### 7. Update over the air

The board is flashed over USB once. Every later firmware arrives through yngest, signed, without anyone pressing a button: `partitions.csv` has two app slots (`ota_0`, `ota_1`), the bootloader rolls back an image that cannot connect (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`), and `fw_key` in `yngest_cfg` is the public key every image is checked against.

Change something you can see, for example two short blinks when a reading was acknowledged, in `main/main.c`:

```c
static void led_blink_ack(void)
{
    ESP_LOGI(TAG, "reading acknowledged: two blinks");
    for (int i = 0; i < 2; i++) {
        led_set(!s_alert);
        vTaskDelay(pdMS_TO_TICKS(120));
        led_set(s_alert);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}
```

and call it after `yngest_flush_and_disconnect(15000)` when `yngest_queued() == 0`. Set `version.txt` to a version the yngest project has not seen yet, for example `0.2.1` (versions are unique per project), build, then:

> Upload build/esp32_co2_sensor.bin as version 0.2.1 and put it on office-air-1.

`firmware.upload` stores and signs the image (the agent PUTs the file to the `upload_url` it returns), `firmware.assign` sets it as the desired firmware. On its next wake the board downloads it, checks size, SHA-256 and signature, restarts into it and reports the new version in the twin. The new image runs on trial until it has connected once:

The log below is from a project that already had 0.1.1 to 0.1.4, so the update was 0.1.5:

```
I (29950) yngest: firmware 0.1.5 assigned (1035856 bytes), installing it after this wake
I (29970) co2_sensor: CO2 853 ppm, 21.1 C, 52.5 %RH, alert at 1500 ppm: off
I (30120) yngest: 1 readings sent and acknowledged
I (32650) yngest: downloading firmware 0.1.5 into ota_1
I (69760) yngest: firmware 0.1.5 verified and installed in ota_1, restarting into it
...
I (550) app_init: App version:      0.1.5
I (642) co2_sensor: wake 1, reason restart
I (1232) yngest: new firmware on trial in ota_1: it must connect on this wake, or the device goes back to the previous one
I (1242) yngest: init, firmware 0.1.5, dev_y5fxdowmezk2xgzl, 0 readings queued
I (10012) yngest: new firmware connected: ota_1 marked valid
I (10082) co2_sensor: CO2 785 ppm, 21.2 C, 52.3 %RH, alert at 1500 ppm: off
I (10352) yngest: 1 readings sent and acknowledged
I (10392) co2_sensor: reading acknowledged: two blinks
I (10952) co2_sensor: alert off, sleeping for 60 s (press BOOT to measure now)
```

## How the measurement works

The SCD41 has a single-shot mode for devices that sleep: one command, 5 seconds later one value of CO2, temperature and humidity (Sensirion SCD4x datasheet, section 3.11). The board starts the shot first thing after waking and connects while the sensor measures, so a whole wake takes 6 to 10 seconds, depending on the Wi-Fi.

The sensor stays powered while the ESP32 sleeps. Its automatic self-calibration only works when it is not power-cycled between shots, and it is tuned for one shot every 5 minutes, which is why the default interval is 300 seconds. It assumes the sensor sees fresh outside air (about 400 ppm) at least once a week. Shorter intervals are fine for watching it on the desk; for a long run below 5 minutes, the datasheet explains how to scale the calibration periods.

The temperature is the sensor's own, with Sensirion's default offset of 4 °C meant for periodic mode. In single-shot mode it may read a little low: compare it with a thermometer.

The driver is `firmware/main/scd4x.c`: about 150 lines on the ESP-IDF I2C master driver, with the CRC check of every word.

## Why it runs without a reset button

A sensor on a shelf has nobody to restart it, so nothing in the firmware may wait for ever:

- **Wake guard.** The first line of `app_main()` is `yngest_guard_start(150)`. A wake that takes longer than 150 seconds, whatever it hangs in, ends in deep sleep and the next one starts clean. Should even that fail, the chip's RTC watchdog resets it in hardware 30 seconds later.
- **Errors sleep, they do not restart.** Without Wi-Fi, server or sensor the board goes back to sleep and tries again on the next wake. Up to 16 readings wait in RTC memory and are sent once the network is back. A restart loop would empty a battery.
- **A blocked CPU restarts the board** (`CONFIG_ESP_TASK_WDT_PANIC`), and the brown-out detector does the same when the voltage drops.
- **A stuck button cannot keep it awake.** While BOOT is held, only the timer wakes the board.
- **Resets show in your database.** The first reading after a reset carries the reason, see above.

## When the board crashes

After a crash, a watchdog, a hang the wake guard ended, a brown-out, a rollback or a power loss, the board sends one crash report with its next connection, next to the readings. It says why the board started over, the last steps of that wake (`start sensor`, `wifi`, `read sensor`, plus the SDK's own), the last warnings and errors, and after a crash the cause, the backtrace and the SHA-256 of the image. After a power loss it says whether the board was awake or asleep, because the firmware leaves a marker right before deep sleep. The core dump lives in the `coredump` partition until yngest has the report, and the SDK stores at most 8 reports a day, so a crash loop cannot wear out the flash. Turn the backtrace into lines of code with the ELF of that build: `xtensa-esp32-elf-addr2line -pfiaC -e build/esp32_co2_sensor.elf 0x400d1234`.

To mark a step of your own, call `yngest_step("what the board does now")` before it. Steps live in RTC memory and cost no flash write.

## Why this is secure

- The board makes its own key on the chip and enrols once with a one-time claim code. No key, password or token is compiled into the firmware, and the same build runs on every board.
- The board trusts only the private yngest device roots, and every connection is mutual TLS with its own certificate, renewed before it expires.
- The database password stays with yngest's route, never on the device. A stolen sensor cannot write into your database, and revoking its certificate cuts it off alone.
- The dashboard reads through a role that can only `SELECT` two views, with a 10-second statement timeout. It cannot see the yngest tables or write anything.
- Every device action your agent starts waits for your passkey: creating the device (or once for an hour of trust in this project), every firmware update and every new route. Changing its twin needs no passkey and lands in the audit log.

## When it does not work

| Symptom | Fix |
|---|---|
| `no answer from the SCD41 at 0x62` | Check the wiring against the table, VDD on 3V3, SDA and SCL not swapped. Add 10 kΩ pull-ups |
| `reading the SCD41 failed (ESP_ERR_INVALID_CRC)` | Noise on the bus: shorter wires, external pull-ups |
| `Wrong boot mode detected (0x13)` | Hold BOOT, press and release EN, release BOOT, then esptool with `--before no_reset` |
| `no Wi-Fi` in the log | A 2.4 GHz network, SSID and password spelled exactly in `yngest_cfg.csv`. For another network, build `yngest_cfg.bin` again and write only it: `write_flash 0x12000 CFG/yngest_cfg.bin`. The identity stays |
| `enrolment: cannot reach https://...:8443` or `wake failed (ESP_ERR_TIMEOUT)` | Mostly a weak signal (`rssi` -80 or lower): the reading waits on the board, the next wake tries again. If it never works, the network may block port 8443 or 8883 |
| `version ... exists in this project` from `firmware.upload` | Every image needs a new version: raise `firmware/version.txt` and build again |
| The board went silent after you pressed BOOT and EN together | It waits in download mode: press EN alone |
| Readings stop on a power bank or charger, the board's power LED is off | Many power banks switch off when a device draws almost nothing, which is what a sleeping board does. Use a plain USB charger, or a power bank with a low-current mode |
| `"reason":"brownout"` in the readings | The supply voltage dropped, mostly when Wi-Fi starts: a better charger or a shorter, thicker cable |
| `"hung"` in the readings, or `still awake at the deadline` in the log | The wake guard ended a wake that hung. The last log lines before it show where |
| No rows in the database although the log says `acknowledged` | Check the route: `route.list` and `route.test` |
| Grafana: `ChunkLoadError: Loading chunk … failed` in a panel | Your browser could not load one of Grafana's own files, after a Grafana update or a network drop. Reload the page. The data is not affected |
| Grafana: a sensor shows `offline` | It missed three wakes. Check its power and Wi-Fi; `twin.get` shows when yngest last saw it |
| Grafana: `password authentication failed` | The user is `dashboard_reader.<project ref>` on the session pooler, not `dashboard_reader` alone |
| Grafana: `permission denied for table messages` | Query the views in schema `dashboard`, not the yngest tables |

## License

Apache-2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE). Contributions: [CONTRIBUTING.md](CONTRIBUTING.md). Security reports: [SECURITY.md](SECURITY.md).

Product and company names mentioned here are trademarks of their respective owners. yngest is not affiliated with or endorsed by them.
