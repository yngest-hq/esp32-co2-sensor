# Changelog

All notable changes to this project. Versions follow [semantic versioning](https://semver.org) and match `firmware/version.txt`, the version the board reports.

## 0.1.0

First public version, 15 December 2026.

- **Firmware** on the yngest ESP-IDF component `yngest/yngest ^0.1.2` from the ESP Component Registry, for ESP-IDF 5.3 to 5.5 (the SDK does not build on 6.x yet, and the build says so): a Sensirion SCD41 in single-shot mode on every wake, CO2, temperature and humidity as one reading, deep sleep in between.
- **Device twin:** `wake_interval_s` and `co2_alert_ppm`, applied on the next wake, kept in NVS and reported back with the alert state.
- **Alert LED** that stays on through deep sleep while CO2 is at or above the threshold.
- **Updates over the air** from the first flash: two app slots, rollback, images signed by yngest.
- **Room for crash reports:** a 64 KB `coredump` partition at the end of the flash, there from the first flash because no update over the air can change the partition table later.
- **Room for encrypted keys:** a 4 KB `nvs_keys` partition, for the same reason. Unused until you turn on flash encryption.
- **The board recovers from every hang by itself.** The wake guard of the yngest SDK ends a wake after 150 s at the latest, with the RTC watchdog behind it. A task that blocks the CPU for 10 s restarts the board.
- **Errors sleep, they do not restart.** When NVS, the network stack, Wi-Fi or the server does not answer, the board sleeps and tries again on the next wake; up to 16 readings wait on the board.
- **The time of the readings stays right:** the SDK syncs the clock every hour.
- **Every reset shows in the readings:** `reason` is `power_on`, `restart`, `brownout`, `crash` or `watchdog`, and `hung` counts the wakes the guard ended.
- A held or stuck BOOT button does not wake the board again and again.
- **Dashboard:** read-only views and role for Supabase (`supabase/dashboard_reader.sql`) and a Grafana dashboard (`grafana/co2-dashboard.json`). After three missed wakes, "CO2 now" and the sensor table show `offline` instead of the last value, and a panel shows how old the last reading is. The charts keep their axes when a time range has no readings, and break the line at gaps longer than 15 minutes.
