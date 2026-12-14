# Changelog

All notable changes to this project. Versions follow [semantic versioning](https://semver.org) and match `firmware/version.txt`, the version the board reports.

## Unreleased

- **The board recovers from every hang by itself.** The wake guard of the yngest SDK 0.1.1 ends a wake after 150 s at the latest, with the RTC watchdog behind it. SDK 0.1.1 also fixes a deadlock that could stop the board for good between two messages.
- **The time of the readings stays right.** SDK 0.1.1 syncs the clock every hour instead of once a day; before, the readings of a board that slept 60 s at a time were stamped 14 minutes ahead after 19 hours.
- **An error no longer restarts the board in a loop.** When NVS, the network stack or Wi-Fi does not start, the board sleeps and tries again on the next wake.
- **Every reset shows in the readings:** `reason` is `brownout`, `crash`, `watchdog` or `restart` where it used to be `power_on`, and `hung` counts the wakes the guard ended.
- A held or stuck BOOT button no longer wakes the board again and again.
- A task that blocks the CPU for 10 s restarts the board.
- **The dashboard says when a sensor is offline.** After three missed wakes, "CO2 now" and the sensor table show `offline` instead of the last value, and a new panel shows how old the last reading is. The charts keep their axes when a time range has no readings, and break the line at gaps longer than 15 minutes. `dashboard.co2_sensors` lists only CO2 sensors now, not every device of the yngest project. To update: run `supabase/dashboard_reader.sql` again (the role keeps its password) and import the dashboard again.

## 0.1.0

First version.

- **Firmware** on the yngest ESP-IDF component `yngest/yngest ^0.1.0` from the ESP Component Registry: a Sensirion SCD41 in single-shot mode on every wake, CO2, temperature and humidity as one reading, deep sleep in between.
- **Device twin:** `wake_interval_s` and `co2_alert_ppm`, applied on the next wake, kept in NVS and reported back with the alert state.
- **Alert LED** that stays on through deep sleep while CO2 is at or above the threshold.
- **Updates over the air** from the first flash: two app slots, rollback, images signed by yngest.
- **Room for crash reports:** a 64 KB `coredump` partition at the end of the flash, there from the first flash because no update over the air can change the partition table later.
- **Dashboard:** read-only views and role for Supabase (`supabase/dashboard_reader.sql`) and a Grafana dashboard (`grafana/co2-dashboard.json`).
