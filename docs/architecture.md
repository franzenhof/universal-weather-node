# Architecture

A short tour of the firmware (4.x, Heltec V4) for someone reading the code. It names files, it is not a manual: the user documentation is in [docs/README.md](README.md), the stored formats in [design/storage-layout.md](design/storage-layout.md).

[← back to README](../README.md)

## Tasks and cores

- **`loop()`** (`src/main.cpp`, Arduino loop task, core 1, stack raised in `getArduinoLoopTaskStackSize()`): polls everything without blocking (button, display, Wi-Fi / MQTT in `wifi_mqtt.cpp`, alarms, time sync), samples the sensors and builds one measurement per cycle. It also owns the radio: the SX1262 is shared by LoRaWAN, the wireless-sensor receivers, virtual sensors, UWN-Link, the frequency probe and the spectrum sweep, and `src/rf_plan.cpp` decides who may use it when ([design/radio-plan.md](design/radio-plan.md)).
- **`webApiTask`** (`src/web_api.cpp`, core 0): serves HTTP, so a request never waits behind a LoRaWAN uplink's airtime. The server itself is `src/http_server.cpp` (ESP-IDF `esp_http_server`, plain and TLS).
- **`wxUploadTask`** (`src/wx_upload.cpp`, core 0): weather-network uploads, custom uploads, the update check.
- **`receiveTask`** (`src/davis_rx.cpp`, core 1, priority 5): the Davis receiver, which needs tight timing.

Data shared between tasks is guarded by the helpers in `src/locks.h`, `src/seqlock.h` and `src/tables_lock.h`.

## From sensor to output

1. **Inputs.** 868 MHz receivers are libraries in `lib/` (`BresserWeatherSensorReceiver`, `TfaWeatherSensorReceiver`, `FineOffsetSensorReceiver`, `DavisSensorReceiver`), tied together by `src/rf_sensors.cpp` (`rf_*.cpp`: timing, auto search, statistics, trace). Wired sensors are in `src/sensors.cpp` and `src/board_io.cpp` (I²C, 1-Wire, wind and rain, ADC; `vedirect.cpp`, `pulse_counter.cpp`, `gnss.cpp`). Network sensors (MQTT, REST, TTN) are `src/net_sensor.cpp`, `net_run.cpp`, `net_uwn.cpp`. Every input is a logical sensor with its own ID and name (`src/lsensors.cpp`, [design/a5c-logical-sensors.md](design/a5c-logical-sensors.md)).
2. **Values.** All inputs feed one value pool (`src/value_pool.cpp`, `value_meta.cpp`, `value_read.cpp`); derived and computed values are in `derived.cpp`, `computed.cpp`, `formula.cpp`; calibration in `calibration.cpp`; long-term data in `history.cpp`, `records.cpp`, `rain_stats.cpp`. Design: [design/inputs-values-outputs.md](design/inputs-values-outputs.md).
3. **Outputs.** Each output sends on its own interval and picks its values from the pool (`value_out.cpp`, `out_names.cpp`): MQTT and Home Assistant discovery (`wifi_mqtt.cpp`, `ha_discovery.cpp`), LoRaWAN (`lora_transport.cpp`, `payload_*.cpp`), weather networks and custom uploads (`wx_upload.cpp`, `wx_formats.cpp`, `awekas.cpp`, `custom_upload.cpp`), WeeWX (`weewx_*.cpp`), CumulusMX JSON (`cmx_json.cpp`), Prometheus `/metrics` (`metrics.cpp`), InfluxDB (`influx.cpp`), Loxone (`loxone.cpp`), alarms (`alarms.cpp`), the OLED display (`main.cpp`, `screensaver.cpp`) and the REST API (`json_payload.cpp`, `web_api.cpp`).

## Settings storage

Settings live in NVS on the `cfgdata` partition: `src/config.cpp` (`loadConfigInto()` / `saveConfig()`), one namespace per owner, every own format versioned in `src/storage_layout.h` (migration hooks in `storage_migrate.cpp`, `config_migrate_*.cpp`). Writers go through `src/storage_write.h`; big blobs through `storage_blob.cpp`. Chart history is in the `history` partition, WeeWX day files on LittleFS in the `files` partition (`weewx_store_lfs.cpp`). The partition table is `partitions.csv` and cannot change over the air. Backup and restore of the settings: `src/settings_backup.cpp`; reset: `settings_reset.cpp`. Details: [design/storage-layout.md](design/storage-layout.md).

## Web server and pages

`src/web_api.cpp` registers the routes (REST API, status, settings, setup wizard); settings pages come from `include/settings_pages.h` / `include/form_ui.h`, other pages from `include/*_page.h` (`chart_page.h` is the dashboard, plus `log_page.h`, `spectrum_page.h`, `calibrate_page.h` and others). Large pages are gzipped at build time (`tools/gz_embed.py`, generated headers are git-ignored) and sent by `src/gz_send.cpp`. Texts come from `i18n/*.json` (`tools/i18n_gen.py`). The API contract is in [api.md](api.md) and `docs/api/`.

## Update path

The update check runs in `wxUploadTask` (`wx_upload.cpp`, release list of the project's GitHub repository; test versions only if the user opted in). *Install now* is `src/gh_update.h`: the release record is read over TLS, the file's size and SHA-256 are checked, then it is written through the same path as a browser upload (`src/ota_upload.h`). `src/fw_update.cpp` is the one "an update is running" state that radio, uploads and TLS ask. The new image boots as "pending verify": `main.cpp` confirms it (`esp_ota_mark_app_valid_cancel_rollback()`, rule in `src/rollback_guard.h`) after the first measurement cycle, otherwise the bootloader returns to the previous one.

## Memory

Internal RAM is scarce. Settings are loaded into PSRAM first (`src/psram.cpp`, `psram_alloc.h`, `psram_json.h`), and large or long-lived data (history, JSON buffers, tables) goes there; stacks and anything DMA-bound stay in internal RAM. `/api/info` reports heap and PSRAM use.

## Host tests

`node --test test/` runs everything without hardware. Each `test/firmware_<name>.cpp` compiles real modules from `src/` against fakes in `test/host/` (`Arduino.h`, `Preferences.h`, `RadioLib.h`, `runtime.cpp`, ...) and is registered with its source list in `test/firmware_runtime.test.js`. Other tests cover the dashboard JavaScript, the API contract, translations and document links. See [development.md](development.md#tests).
