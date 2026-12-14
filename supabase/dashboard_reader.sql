-- Read-only access for a dashboard (Grafana) to the CO2 readings, and nothing else.
-- Copyright 2026 The yngest Authors
-- SPDX-License-Identifier: Apache-2.0
--
-- Run it once in the SQL editor of your Supabase project, after yngest wrote its first rows
-- (the route creates yngest.messages and yngest.device_twins). Then set the password yourself:
--
--   alter role dashboard_reader password 'a long random password';
--
-- Never put that password into a file or a repository. The dashboard connects through the
-- session pooler with the user name dashboard_reader.<your project ref>.
--
-- Why a separate role: the dashboard sees only the two views below, read only, with a short
-- statement timeout. It cannot read other tables, write anything or see the yngest tables directly.

create schema if not exists dashboard;

-- One row per CO2 reading. The views run with the rights of their owner, so the reader needs no
-- access to yngest.messages itself.
create or replace view dashboard.co2_readings as
select m.ts,
       m.device_id,
       (m.payload->>'co2_ppm')::int    as co2_ppm,
       (m.payload->>'temp_c')::numeric as temp_c,
       (m.payload->>'rh_pct')::numeric as rh_pct,
       (m.payload->>'alert')::boolean  as alert,
       m.fw
from yngest.messages m
where m.payload ? 'co2_ppm';

-- The state of every CO2 sensor: what its twin last reported, when it was last seen, and its
-- latest reading. The twin in this database changes only when the device talks to yngest, so a
-- sensor that lost power would look asleep forever. Here it is "offline" after three missed
-- wakes, and its CO2 value is empty then, so nobody takes an old number for the current air.
create or replace view dashboard.co2_sensors as
select t.device_id,
       case when t.last_seen > now() - s.silence then t.status else 'offline' end as status,
       t.last_seen,
       t.firmware_version,
       (t.reported->>'co2_alert_ppm')::int as co2_alert_ppm,
       s.wake_interval_s,
       (t.reported->>'alert')::boolean     as alert,
       r.ts                                as last_reading,
       case when r.ts > now() - s.silence then r.co2_ppm end as co2_ppm
from yngest.device_twins t
cross join lateral (
  select (t.reported->>'wake_interval_s')::int as wake_interval_s,
         3 * make_interval(secs => greatest(coalesce((t.reported->>'wake_interval_s')::int, 300), 60)) as silence
) s
left join lateral (
  select m.ts, (m.payload->>'co2_ppm')::int as co2_ppm
  from yngest.messages m
  where m.device_id = t.device_id and m.payload ? 'co2_ppm'
  order by m.ts desc
  limit 1
) r on true
-- Only CO2 sensors: other devices of the same yngest project do not report an alert threshold.
where t.reported ? 'co2_alert_ppm';

do $$
begin
  if not exists (select from pg_roles where rolname = 'dashboard_reader') then
    create role dashboard_reader login;
  end if;
end
$$;

alter role dashboard_reader set statement_timeout = '10s';
revoke all on schema dashboard from public;
-- Supabase's API roles get nothing here, so the views never show up in the Data API.
do $$
begin
  if exists (select from pg_roles where rolname = 'anon') then
    revoke all on all tables in schema dashboard from anon, authenticated;
  end if;
end
$$;
grant usage on schema dashboard to dashboard_reader;
grant select on dashboard.co2_readings, dashboard.co2_sensors to dashboard_reader;
