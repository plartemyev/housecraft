# Energy and utilities

Status: draft v2 (2026-12-16). Related decision: D10 (sensor series stay on the
hub). Uses meters and events from 02; feeds component C5 of the projections in 04.
Parked with the hub (D44): the sensor series and their transport need it; until
it returns, meters are read and typed by hand (13 §3).

## 1. Scope

- Electricity: grid import, per-circuit consumption (later), tariffs and cost, power
  balance.
- Backup: the generator and the UPS.
- Heat: the boiler and winter demand.
- Water: the well, its pumps and filters.
- Boats and other engines: fuel and hours.
- Outages: log, statistics, cost.
- Later: sensor series for per-room meters and temperatures.

## 2. Model

| Record | Fields | Notes |
| --- | --- | --- |
| `meter` | `measure_unit`, `mode` (`cumulative`, `interval`), `on_unit_id?`, `parent_meter_id?` | Main inlet, per-circuit sub-meters, generator hour meter and kWh meter, water meter, engine hours |
| `reading` | `meter_id`, `at`, `value`, `source` (`manual`, `estimated`), `note` | An event (`reading.add`); high-rate `mqtt`/`http` samples go to `series`, not the event log. A correction is a new reading with a note |
| `tariff` | `utility`, `valid_from`, `valid_to`, `currency`, `subscription_minor` | One or more `tariff_zone` rows: price per unit and a schedule. Any number of zones — single-rate, day and night, peak — is data |
| `run_session` | `unit_id`, `started_at`, `ended_at`, `hours`, `fuel`, `load_note`, `outage_id?` | One row per generator run or boat trip |
| `outage` | `started_at`, `ended_at?` (empty while open), `notes` | `outage.open`, then `outage.close` |
| `maintenance_plan` | `unit_id`, `interval_kind`, `interval_value`, `tasks` | Interval in hours, days or distance; due dates come from meter readings |
| `service_event` | `unit_id`, `on`, `task`, `cost_minor` | Links to stock through `stock.out` (filters, oil, belts) |
| `series` | `key`, `measure_unit`, `interval_s`, `meter_id?`, `location_id?` | `key` is the MQTT topic/ingest mapping; raw samples stay on the hub |

Fuel is ordinary inventory. A fuel is a lot-tracked kind stored in cans (02 §4.1);
refuelling the generator is `stock.out`; buying fuel is an order with a delivery.
Shelf life applies to fuel too, which is how a stockpile gets rotated.

## 3. Derived metrics

| Metric | Computation |
| --- | --- |
| Consumption over a period | Difference of cumulative readings; meter replacement handled explicitly |
| Electricity cost | Σ zone energy × zone price + fixed charges. A zone split needs interval data; otherwise an estimated ratio, flagged as estimated |
| Generator burn rate | Fuel ÷ run hours, rolling over the last N sessions |
| Generator cost per kWh | (burn rate × fuel price + maintenance share) ÷ output; needs a kWh meter or a load estimate |
| Power balance | Grid import + generator output = Σ sub-meters + unallocated |
| UPS autonomy | Usable kWh ÷ current load; usable = capacity × allowed depth of discharge × state of charge |
| Outage statistics | Count, total hours, longest, by year and season; fuel per outage |
| Heat demand | Energy ÷ heating degree-days; `HDD(day) = max(0, T_base − T_out_mean)`, `T_base` configurable |
| Days of heat left | Fuel on hand ÷ burn rate at the current weather |
| Filter life | Volume or days since the last change, against the cartridge's rating |

Metering of the backup generator is a project of its own (balancing the power budget
during an outage). The records above are its landing place: when that project
produces hours, output or consumption, they arrive as readings and run sessions
without a change of model.

## 4. Sensor ingestion

- **Boundary.** Controllers on the LAN publish to an MQTT broker; the hub subscribes
  and maps topics to series (`series` records hold the mapping, so it is data). The
  hub also accepts pushes over HTTPS with a separate token (`POST /api/v1/ingest/series`).
  Until the controllers are on a bus, readings are typed by hand.
- **Storage.** Raw series on the hub; hourly and daily rollups (mean, minimum,
  maximum, energy) are computed on the hub and served to devices through the
  utilities API (`/api/v1/utilities/rollups`), where clients cache them; they are not
  event-log events.
- **Requirements for hardware.** Works without internet; buffers while the hub is
  down; no cloud account.
- **Candidate classes**, to be matched against what is installed: DIN-rail Modbus
  energy meters on RS-485 for per-circuit measurement; Wi-Fi energy modules with a
  local MQTT or HTTP interface; Zigbee or 1-wire temperature sensors through a
  coordinator or microcontroller nodes; a current clamp or an hour-meter pulse
  counter on the generator.
- **First rule to configure.** Where winters are hard, a freeze alarm: an alert when
  an indoor sensor drops below a threshold or a heating circuit stops drawing power.
- Telemetry is not part of the event log and never waits for approval (08 §3).

## 5. Reports

Electricity per day, week and month; cost by tariff zone; the outage log with fuel
used; generator performance; the heating season; water and filter schedule; a
resilience dashboard with hours of generator runtime and days of heat left.

## 6. Deferred to implementation

Left to the build, as listed in 01 §8:

- Hardware classes to match against what is installed, once the controllers are on
  a bus.
- Which MQTT broker runs on site, and whether controllers buffer while it is down.
