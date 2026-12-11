# Changelog

All notable changes to this project. Versions follow [semantic versioning](https://semver.org) and match `firmware/version.txt`, the version the board reports.

## 0.1.0

First version.

- **Firmware** on the yngest ESP-IDF component `yngest/yngest ^0.1.0` from the ESP Component Registry: a Sensirion SCD41 in single-shot mode on every wake, CO2, temperature and humidity as one reading, deep sleep in between.
- **Device twin:** `wake_interval_s` and `co2_alert_ppm`, applied on the next wake, kept in NVS and reported back with the alert state.
- **Alert LED** that stays on through deep sleep while CO2 is at or above the threshold.
- **Updates over the air** from the first flash: two app slots, rollback, images signed by yngest.
- **Room for crash reports:** a 64 KB `coredump` partition at the end of the flash, there from the first flash because no update over the air can change the partition table later.
- **Dashboard:** read-only views and role for Supabase (`supabase/dashboard_reader.sql`) and a Grafana dashboard (`grafana/co2-dashboard.json`).
