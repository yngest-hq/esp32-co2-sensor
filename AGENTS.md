# AGENTS: esp32-co2-sensor

An end-to-end CO2 monitor: ESP32 plus Sensirion SCD41, readings into the user's Supabase through yngest, a Grafana dashboard on a read-only view. The project is a solution on top of the yngest ESP-IDF SDK (`yngest/yngest` from the ESP Component Registry). The sensor code belongs to the project; from yngest it uses only the public SDK functions: `yngest_init`, `yngest_on_desired`, `yngest_wake`, `yngest_report`, `yngest_send`, `yngest_flush_and_disconnect`, `yngest_queued`, `yngest_provisioning_get`, `yngest_guard_start`, `yngest_guard_trips`. Updates over the air are part of the SDK and need no code in the project.

## Device rules (apply from the first firmware)

1. Every device gets its own identity, the key is generated on the device.
2. Certificates renew automatically inside a renewal window, with a recovery path for devices that missed it.
3. The device sets its clock (SNTP) before the first TLS connection.
4. Devices trust a long-lived private root, not a public server certificate.
5. Devices never connect to the application database. A buffer sits in between.
6. Reconnects use exponential backoff with jitter.
7. Apps read and write device state through the twin, never directly to the device.
8. The first firmware contains a signed update path.
9. Every message carries firmware version and timestamp.
10. One device can be revoked alone, and every identity, firmware version and update is recorded.

yngest does these as a service, in public beta. Start with its `guide.get`.

## Layout

| Path | Content |
|---|---|
| `firmware/` | ESP-IDF project: SCD41 single shot per wake, readings, alert LED, twin settings, deep sleep |
| `firmware/main/scd4x.c` | The SCD41 driver (I2C master, CRC check), part of the project |
| `firmware/main/idf_component.yml` | `yngest/yngest ^0.2.0` from the registry, nothing else |
| `supabase/dashboard_reader.sql` | Views `dashboard.co2_readings`, `dashboard.co2_sensors` and the read-only role `dashboard_reader` |
| `grafana/co2-dashboard.json` | The dashboard: CO2 over time, current value or `offline`, age of the last reading, temperature, humidity, sensors from the twin |

## Keep it running

The board must run for years without a reset button. When you change the firmware: keep `yngest_guard_start()` the first call in `app_main()`, give every wait a limit, and after an error call `sleep_now()` instead of `ESP_ERROR_CHECK` or `esp_restart()`.

## Steps for an agent

The human needs the MCP servers of yngest, Supabase and Grafana in the agent, the sensor wired as in the README, and the board on USB.

1. yngest: `project.create` (or reuse one), `route.create` type `supabase` with the session pooler connection string of the user's project and `create_tables` on, then `route.test`.
2. `device.create` with `expected_wake_interval_s` 300 (the human confirms with a passkey). Write `device-root.pem` (`provisioning.root_pem`), `fw-key.pem` (`signing_key.public_key_pem` from `firmware.list`) and `yngest_cfg.csv` into a folder **outside the repository**, ask the human for the Wi-Fi credentials, generate `yngest_cfg.bin`.
3. Build `firmware/` (`idf.py set-target esp32 && idf.py build`), tell the human to put the board into download mode, flash everything with `--erase-all` (README step 4), watch the serial log for `readings sent and acknowledged`.
4. Supabase: after the first rows exist, run `supabase/dashboard_reader.sql`. Ask the human to set the role's password with `alter role dashboard_reader password '...'` themselves. Never generate, store or echo that password.
5. Grafana: `create_datasource` of type `grafana-postgresql-datasource` with the session pooler host and port, database `postgres`, `sslmode` `require`. The Grafana MCP server sets neither the user nor the password: let the human enter the user `dashboard_reader.<project ref>` and the password in Grafana. Then `update_dashboard` with `grafana/co2-dashboard.json`, replacing `${DS_SUPABASE}` with the data source uid.
6. Settings go through the twin: `twin.set_desired` `{"co2_alert_ppm": 1000}` or `{"wake_interval_s": 300}` (no passkey; every change is in the audit log). The board applies them on its next wake and reports them back; the dashboard's sensor table shows the reported values.

7. Updates: the board is flashed over USB once. Every later change to a board that keeps its identity goes over yngest: bump `firmware/version.txt`, build, `firmware.upload` (PUT the image to `upload_url`), `firmware.assign` (passkey). The board installs it on its next wake, checks the signature with `fw_key` and rolls back if the new image cannot connect. `firmware.list` and `twin.get` (`reported.firmware`) show the progress.

## Keep out of the repository

The Supabase connection string (only in `route.create`), the claim code and Wi-Fi credentials (only in the provisioning folder), the `dashboard_reader` password (only in Supabase and Grafana).
