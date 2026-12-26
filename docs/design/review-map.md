# Review map (package R0 of [plan-review.md](../plan-review.md))

State 2026-12-25, `main` after 4.1.17. Basis for packages R1–R8: which code, UI and docs belong to a feature, and which resources features share (where side effects come from).

Size: `src/*.cpp` ~60 000 lines (`web_api.cpp` alone 10 800), plus the page headers in `include/` (`chart_page.h`, `settings_pages.h`, `form_ui.h` …).

## 1. Features → code → UI → docs

| # | Feature | Main code | UI (Settings tab → section) | Docs | Package |
|---|---|---|---|---|---|
| F1 | Setup access point, first start | `portal.cpp`, `portal_pages.h`, `wifi_ap*.cpp` | Display Wi-Fi QR code, AP *WeatherNode-XXXX*; System → Network / Own access point | installation.md *Setup Access Point*, settings.md | R1 |
| F2 | Setup wizard (8 steps) | `setup_wizard.*`, wizard pages in `web_api.cpp` | first visit; System → *Setup wizard* | installation.md *Setup Wizard* | R1 |
| F3 | Board detection, V4 Full / Light / bare | `heltec_board.*`, `board_io.*`, `board_table.*`, `partition_check.*` | System → Hardware | pcb.md, minimal-build.md | R1 |
| F4 | Air sensors on I²C (BME280 …), DS18B20 | `sensors.cpp`, `air_chips.h`, `i2c_extra.h`, `board_sensors.h` | Reception → *Bus* (I²C), board probes | minimal-build.md | R1 / R3 |
| F5 | Wireless reception Fine Offset / Bresser / IT+ | `rf_sensors*.cpp`, `rf_fsk17.h`, `rf_band.h`, `rf_autosearch.*`, `rf_names/minrssi/idmap/keys`, `rf_stats.*` | Reception → *Wireless receiver*, sensor table (Mine / Received / Hidden) | wireless-sensors.md | R2 |
| F6 | Davis (one / several transmitters) | `davis_rx.*` (own task, core 1), `davis_diag.h` | Reception → *Davis diagnostics* (only in Davis mode) | wireless-sensors.md *Davis* | R2 |
| F7 | Radio plan / send-interval learning | `rf_plan*.cpp`, `rf_schedule.*`, `reception_window.*` | status page radio share | design/radio-plan.md | R2 |
| F8 | Frequency probe, spectrum, radio trace | `rf_probe*.cpp`, `rf_spectrum*.cpp`, `rf_trace.*`, `spectrum_page.h` | sensor table actions, spectrum page | wireless-sensors.md | R2 |
| F9 | Virtual sensors (868 MHz send) | `vsensor.*`, `vs_run.*`, `vs_store.*` | Outputs → Virtual sensors | virtual-sensors.md | R2 / R5 |
| F10 | UWN-Link (send / receive) | `uwn_link*.cpp`, `net_uwn.*` | Outputs → UWN-Link send; Reception → network sensors (link slot) | uwn-link.md | R5 |
| F11 | Network sensors (MQTT / REST / TTN / ESPHome) | `net_sensor.cpp`, `net_run.cpp`, `net_check.*` | Reception → Network sensors | network-sensors.md | R5 |
| F12 | Sensor list, IDs, names | `lsensors.*`, `names.*`, `pool_names.*`, `value_rename.h` | Advanced → Sensors | settings.md *Sensor list* | R3 |
| F13 | Value pool, freshness, units | `value_pool.*`, `value_read.*`, `value_ref.*`, `value_meta.*`, `units.*`, `unit_math.h` | Advanced → Values | values.md | R3 |
| F14 | Corrections (at the sensor) | `calibration*.cpp`, `uv_calibration.h` | Advanced → Sensors (± per row) | settings.md *Calibration* | R3 |
| F15 | Station rows, derived values | `station_table.*`, `station_ref.*`, `station_derived.*`, `derived*.cpp`, `sources.cpp` | Station | values.md, design/station-graph.md | R3 |
| F16 | Formulas / computed values | `formula.*`, `computed*.cpp` | Advanced → Calculations | settings.md *Computed values*, design/formula-language.md | R3 |
| F17 | Measurement cycle, wind / rain windows | `main.cpp loop()`, `wind_window.*`, `rain_stats.*`, `counter*.cpp`, `pulse_counter.*` | Advanced → Values → Measurement | values.md *Measurement and Aggregation* | R3 |
| F18 | WeeWX (records, loop, backfill) | `weewx_*.cpp`, driver in `weewx/` | Outputs → WeeWX | weewx.md | R4 |
| F19 | MQTT / Home Assistant / ioBroker | `wifi_mqtt.cpp`, `ha_*.cpp`, `value_ha.*`, `mqtt_session.h` | Outputs → MQTT / Home Assistant | mqtt-home-assistant.md, iobroker.md | R4 |
| F20 | Output trees, filters, field names | `out_*.cpp`, `out_tree.h`, `json_payload.*` | Outputs (every section) | design/inputs-values-outputs.md | R4 / R5 |
| F21 | REST API, `/metrics`, InfluxDB | `web_api.cpp`, `api_info.*`, `metrics.*`, `influx*.cpp` | Outputs → InfluxDB, Prometheus | api.md | R5 |
| F22 | Loxone UDP | `loxone*.cpp` | Outputs → Loxone | loxone.md | R5 |
| F23 | Weather networks, custom GETs | `wx_upload.cpp` (own task), `wx_requests.*`, `wx_formats.*`, `wx_fields.*`, `awekas.*`, `custom_upload.*`, `placeholders.*` | Outputs → Weather networks | weather-networks.md | R5 |
| F24 | LoRaWAN (TTN / own) | `lora_*.cpp`, `lw_*.cpp`, `payload*.cpp`, `params.*` | Outputs → LoRaWAN | lorawan.md, settings.md *Downlink* | R5 |
| F25 | Firmware update check / install / OTA | `fw_update.*`, `gh_update.h`, `ota_*.cpp` | System → Firmware update check, Firmware upload | installation.md *Firmware Update* | R6 |
| F26 | Settings store, sanitize, migrate, backup / restore, reset | `config*.cpp`, `settings_backup*.cpp`, `settings_reset*.cpp`, `storage_*.cpp` | System → Backup, Reset | settings.md *Backup and Restore*, design/storage-layout.md | R6 |
| F27 | Web server, login, HTTPS | `http_server.*`, `http_util.*`, `https_*.cpp`, `web_api.cpp` (own task) | System → Web & access, HTTPS | settings.md *Web UI*, *HTTPS* | R6 |
| F28 | Dashboard, views, history, charts | `chart_page.h`, `dash_cfg.*`, `views*.cpp`, `view_*.cpp`, `history*.cpp`, `hist_*.cpp`, `series*.cpp` | Display → dashboard editor; Advanced → Values (recorded) | web-dashboard.md | R7 |
| F29 | OLED display, screensaver, button, LED | `oled_*.cpp`, `screensaver.*`, `display_takeover.*`, `button_logic.h`, `status_led.*` | Display → Built-in display | settings.md *Display* | R7 |
| F30 | Alarms, notifications, strike watch | `alarms*.cpp`, `alarm_queue.h`, `notify.*`, `strike_watch.*` | Alarms | alarms.md | R7 |
| F31 | Records, astro, sunshine | `records*.cpp`, `astro*.cpp` | Values / dashboard | values.md *Records*, *Sun and Moon* | R7 |
| F32 | Time (NTP, GNSS, LoRaWAN), GNSS | `time_sync.*`, `time_source.*`, `gnss*.cpp`, `nmea.*` | Basics → Time, GNSS | settings.md *GNSS module* | R1 / R6 |
| F33 | Battery guard, low power, V4 Full I/O | `battery_guard.*`, `low_power.*`, `board_io.cpp`, `vedirect.*` | Reception → Inputs & outputs (PCB only) | pcb.md | R6 |

## 2. Shared resources (where side effects come from)

### Execution contexts

| Context | Core / prio | Runs |
|---|---|---|
| `loop()` (Arduino task) | core 1 | button, display, strike watch, MQTT poll, I/O, GNSS, time, Loxone DNS, alarms poll, counter store; samples; **cycle end**: `computeFinalValues` → DS18B20 conversion → UWN-Link → LoRaWAN (blocking airtime) → MQTT → Loxone → history / astro / wx push / records; then `loraPoll`, `rfSensorsLoop`, `netLoop`, `vsLoop`, `rpLoop`; `vTaskDelay(50)` |
| `webApi` task | core 0, prio 1, 8 KB | HTTP server, settings pages, API |
| `wxUpload` task | core 0, prio 1, 12 KB | every 1 s: Influx capture, **`weewxService()`**, (Wi-Fi up:) update install / check, alarm notify, custom uploads, TTN MQTT, REST network sensors, weather networks |
| `davis` task | core 1, prio 5, 4 KB | Davis hop receive |

**Side-effect hotspots to check in R2–R5:** the LoRaWAN uplink blocks `loop()` for its airtime + receive windows (radio sensors, display, button wait); the DS18B20 conversion delays the cycle's sends ~750 ms; the frequency probe can hold the cycle up to `RF_PROBE_CYCLE_WAIT_MS`; `wxUpload` serialises all HTTP clients (a slow server delays WeeWX records only if `weewxService` waits — it runs first, before the Wi-Fi check).

### Locks (from `locks.h` order check and the sources)
`tablesLock` (sensor / station tables), `historyMutex`, `wxMutex`, `rainNvsMutex`, `alarmsLock` / alarms `mtx`, `loxMutex`, `serverMutex` (web), `lsMutex` (config, recursive), `adcMutex`, weewx `bLock` / `sLock` + `snapMux`, value pool `writerMutex`, `station_table gWriters`, net `cfgMutex` / `boxMutex` / `testMutex`, `view_state cfgMutex` / `winMutex`, `time_sync tzLock` / `srcLock`, `storage_write gateMutex`, `vs_store storeMutex`, `counter_store ctMutex`, `records_store mtx`, `out_refs_store mtx`, `restart_request reqMutex`, `gnss lock`, `custom_upload mtx`; spinlocks (`portMUX`) in rf_trace, rf_stats, rf_plan_run, rf_probe_run, rf_spectrum_run, uwn_link_run, davis_rx, vs_run, lora_transport, out_status, wifi_mqtt, wifi_ap, https_esp, board_io (heater), astro_store, settings_reset_esp, main (button). R-check: lock order with `LeafLock`, no blocking call under a `portMUX`.

### Persistent storage
NVS namespaces: `config` (23 openers - nearly all settings), `records`, `davis`, `cupload`, `alarms`; LittleFS: history, WeeWX day files (`weewx_store_lfs`), blobs (`storage_blob`). Check in R6: writers outside the storage gate, power loss mid-write, NVS full.

### Radio (SX1262) users
FSK sensor reception (`rf_sensors`), Davis (exclusive, pauses LoRaWAN), LoRaWAN uplink + RX windows, UWN-Link send / receive windows, virtual-sensor send, frequency probe, spectrum, raw trace, firmware update (no uplink while it runs). Arbitration: radio plan (`rf_plan_run.cpp`) + airtime ledger (`vsLoraUplinkAllows`, duty cycle).

### Measurement timing
Base cycle = gcd(measurement cycle, LoRaWAN, MQTT, Loxone, Link) unless < 10 s (`main.cpp:1250`); each output keeps its own window (`pathDue`). WeeWX closes records by the clock (`WX_CLOSE_LATE_S`), not by the cycle.

## 3. UI map (settings)

Tab row: **Basics · Reception · Station · Advanced (Sensors · Calculations · Values) · Outputs · Alarms · Display · System** (`web_api.cpp:5901`, one page per tab, form posts only its fields).

| Tab | Sections (in order) |
|---|---|
| Basics | Language · Device (name) · Location (altitude, lat / lon, GNSS live) · Time (zone, NTP) · GNSS module (not on V4 Full) · Units |
| Reception | sources overview · Wireless receiver (band, on, type, only mine, RX boost) · sensor table (live) · Network sensors · Bus (I²C) · Inputs & outputs (PCB only) · board probes · Davis diagnostics (Davis mode only) |
| Station | station values (which input feeds each field) |
| Advanced → Sensors | sensor list (IDs, names, corrections) |
| Advanced → Calculations | formula groups |
| Advanced → Values | value list · Measurement (cycle) |
| Outputs | overview · MQTT / HA · Loxone · InfluxDB · WeeWX · Prometheus · Weather networks (+ custom GETs) · LoRaWAN · UWN-Link send · Virtual sensors |
| Alarms | rules, notifications (own form) |
| Display | dashboard editor · built-in display |
| System | Network · Own access point · Firmware update check · Web & access · Hardware · Setup wizard · Backup · History backup · Firmware upload · Records · Reset · Diagnostics |

First observations for R7b (to be checked, not findings yet): the measurement cycle - asked about by a WeeWX user - sits under *Advanced → Values* at the end of a long list; *Display* mixes the web dashboard editor with the OLED; *System* has 12 sections of very different weight (daily: none; rare: most); the minimal-build user needs Basics, Reception (receiver + table), Station, one output - the rest could fold away.

## 4. Docs map

| User question | Page today | Notes for R8 |
|---|---|---|
| What is it, what do I buy? | README *What to Buy*, example-setups.md, use-cases.md | three entry pages overlap (README, example-setups, use-cases) |
| How do I start (minimal build)? | README *Quick Start* → installation.md → minimal-build.md | path jumps between three pages; minimal-build.md is about wiring, not the whole path |
| Which sensors work, how to add them? | wireless-sensors.md (260 lines) | Mine / Received / Hidden is the key step for beginners, sits in the middle |
| Values, units, cycle | values.md, settings.md | settings.md (544 lines) is a reference, hard as a guide |
| WeeWX / HA / ioBroker / Loxone / networks | weewx.md, mqtt-home-assistant.md, iobroker.md, loxone.md, weather-networks.md | good per goal; need a common "before you start" |
| Dashboard | web-dashboard.md | ends with REST endpoints (belongs to api.md) |
| Something does not work | troubleshooting.md (37 lines) | thin; reception problems (antenna socket!) belong here |
| PCB / wired | pcb.md (591 lines) | fine as separate track |
| Developers | development.md, api.md, design/ | fine |

**Minimal-build reading order (target for R8):** README (what / buy) → *Getting started* (flash → setup access point → wizard → mark sensors ★ → dashboard) → one goal page (WeeWX / HA / weather network) → troubleshooting. Everything else as reference.
