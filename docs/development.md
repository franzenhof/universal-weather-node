# Developer Notes

Building and flashing from source, host-side tests, robustness measures, config storage, the project structure, libraries and technical notes.

[← back to README](../README.md)

## Build & Flash

Install [PlatformIO](https://platformio.org/install) (VS Code extension or CLI), clone/download this repository and run commands from its root. Use a USB **data** cable, and select the serial device if more than one is connected.

Environment `heltec_wifi_lora_32_V4` (pioarduino `55.03.313` = Arduino core 3.3.13 / ESP-IDF 5.5; Heltec V4, 16 MB flash, quad PSRAM).:

```bash
pio run                 # build
pio run -t upload       # build + flash over USB (bootloader, partition table and app)
pio device monitor      # serial log, 115200 baud
```

- **A new board must be flashed over USB once** — this writes the custom partition table. After that, use OTA.
- [`firmware/`](../firmware/) contains per release the **application image** `universal-weather-node-<version>.bin` (OTA, or flashed at `0x10000`) and, from 2.0.0-beta.3, the **factory image** `universal-weather-node-<version>-factory.bin` (bootloader + partition table + boot_app0 + application, flashed at `0x0` — see [Installing the Firmware](installation.md#installing-the-firmware-browser-no-software)). The build writes it with `esptool merge_bin` ([`tools/version.py`](../tools/version.py)); `pio run` leaves it in `.pio/build/<env>/firmware-factory.bin`. Manual esptool flashing with the separate parts, for this project's 16 MB layout:

```bash
esptool.py --chip esp32s3 write_flash --flash_size 16MB \
  0x0     bootloader.bin \
  0x8000  partitions.bin \
  0xe000  boot_app0.bin \
  0x10000 firmware.bin          # or firmware/universal-weather-node-<version>.bin
```

Or everything in one go with the factory image: `esptool.py --chip esp32s3 write_flash 0x0 firmware/universal-weather-node-<version>-factory.bin`.

- **Versioning:** [`tools/version.py`](../tools/version.py) stamps the build with `git describe` and generates `include/generated_version.h`, `include/decoder_js.h` and `include/readme_md.h` (git-ignored). Only release builds — an exact tag on a clean tree, or `FW_VERSION=1.2.3 pio run` — are copied to `firmware/`. Tags are written without a leading `v` (e.g. `2.0.0-beta.1`); a leading `v` is stripped from the version anyway.
- **Documentation in the firmware:** `tools/version.py` combines README.md, the `docs/` pages and CHANGELOG.md into one Markdown page for the built-in help (`include/readme_md.h`). Links between the files become in-page anchors, links to other repository files become absolute GitHub URLs. Blocks between `<!-- help:skip -->` and `<!-- /help:skip -->` (pictures, badges) are left out — the renderer supports plain Markdown only.
- **App icons and service worker:** the home-screen icons in `pictures/icon/` (`icon-192.png`, `icon-512.png`, `icon-maskable-512.png`, `apple-touch-icon.png` 180 px opaque, `favicon-32.png`; palette PNGs, ~14 KB) are made by `tools/make_icon.py`; `tools/version.py` embeds them unchanged (no gzip) together with the service worker `web/sw.js` (its cache name gets the firmware version) into the git-ignored `include/web_assets.h`. The manifest is built at run time (`src/web_manifest.cpp`, device name and language). Tests: `test/pwa.test.js`, `test/firmware_manifest.cpp`.
- **Compressed web assets:** the help Markdown and the dashboard page (`include/chart_page.h`, a raw string you edit as usual) are stored **gzip-compressed** in flash: `tools/version.py` writes `include/readme_md.h` and `include/chart_page_gz.h` (git-ignored) with `tools/gz_embed.py` (level 9, mtime 0, no file name — the same source always gives the same bytes). `src/gz_send.cpp` sends them with `Content-Encoding: gzip`, `Vary: Accept-Encoding` and the compressed `Content-Length`; every browser decompresses them. A client without `Accept-Encoding: gzip` (e.g. `curl` without `--compressed`) gets the plain bytes, inflated on the fly by the ESP32-S3 ROM inflater (`tinfl`, about 43 KB of heap only while sending; `406` if that much is not free). The dashboard gets the device language from the cookie `wnDev` set with the page, so the page itself stays a fixed file. Check: `curl -s --compressed http://<node>/help.md | head` and `curl -sI http://<node>/` (shows `Content-Encoding: gzip` only when asked with `-H 'Accept-Encoding: gzip'`). `test/gz_embed.test.js` checks that the bytes decompress to exactly the source.

## Tests

Host-side, no hardware needed: Node.js and a C++11 compiler (`c++`, `g++` or `clang++`). Run a normal PlatformIO build first to restore ArduinoJson for the runtime regressions.

```bash
node --test test/*.test.js           # all test files: firmware runtime regressions, API contract, doc links, PCB V4 Full BOM/CPL checks
```

The suite covers decoding/encoder round trips, VE.Direct parsing, PCB V4 Full design/BOM/CPL consistency (needs python3), and the real-module C++ regression programs `test/firmware_*.cpp` (about 70) with deterministic hardware fakes (sensors, I/O, LoRa transport, telemetry and payloads, radio decoders, web and storage logic). The **API contract test** (`test/api_contract.test.js`) regenerates the [example responses](api.md#example-responses) of `/api/data`, `/api/history` and `/api/info` with the real serializers, compares them with `docs/api/examples/`, validates them against `docs/api/schemas/` and fails on any JSON key the schemas don't describe — after an intended change: `UPDATE_API_EXAMPLES=1 node --test test/api_contract.test.js`. The **translation check** (`test/i18n.test.js`) fails if a key is missing in a language, placeholders or HTML tags differ from English, an ASCII apostrophe would break an attribute, or the sources use an unknown / leave an unused key. The **link check** (`test/doc_links.test.js`) resolves every relative link and `#anchor` in the Markdown files. See [test/README](../test/README) for individual commands. It does not qualify real radio timing, wiring, thermal behavior or physical board compatibility.

## Robustness

- **Watchdog** (120 s): the main loop subscribes after setup and unsubscribes before entering a blocking operation. A radio call that hangs during normal operation can still trigger it.
- **Automatic rejoin** after 10 consecutive send failures, or after 288 uplinks in a row without any downlink (see [Join and Session](lorawan.md#join-and-session)): clear the session and retry after 60 s without rebooting or clearing chart history.
- **EU868 duty cycle** (1 %) is enforced by RadioLib on top of the interval stretching; an uplink that would exceed it is deferred to the next cycle and not counted as a send failure.
- **LoRaWAN session** (frame counter, nonces) is saved after every uplink.
- **Stored settings** are re-checked at boot; out-of-range values are clamped or reset to their default.
- **MQTT** reconnects back off from 15 s to at most 5 min while the broker is unreachable, so the main loop is not blocked by repeated connect timeouts.
- **Button** via interrupt — a short press is never missed, even during LoRa airtime or after low-power sleep.
- **Display** is off in normal operation (turns on for 20 s with a short press) and stays on during startup to show errors.
- **ADC averaging** over 8 samples for wind direction and battery.

## Debug Mode

For bench tests and diagnostics. Adds cycle counter, CPU temperature, send failure counter, free heap and uptime to the LoRaWAN payload (channels 200+) and to the MQTT/REST JSON. `sendFailCount` is always included in the JSON. Off by default to save airtime.

## Translations (web interface)

All user-visible texts of the node's own pages (settings, status, log, radio trace, firmware update) live in **`i18n/<lang>.json`** — `en.json` is the master (key → English text), `de`, `fr`, `nl` carry the same keys. `tools/i18n_gen.py` (run by `tools/version.py` before every build and by the host tests) turns them into `include/i18n_keys.h` (`enum TextId`: `T_<key>`) and `include/i18n_table.h` (the strings in flash, a missing translation falls back to English); both are generated and not in git.

- In C++: `T(T_key)` returns the text in the request's language (`selectLanguage()` in each web handler; `src/i18n.h`), `TF(T_key, a, b, …)` fills placeholders `{0}`, `{1}`, … — write whole sentences with placeholders instead of gluing fragments, so every language can use its own word order.
- **Add a text:** add the key to `en.json` and to the four other files, use it in the code; `python3 tools/i18n_gen.py` and `node --test test/i18n.test.js` check it.
- Keys are grouped by prefix: `c_` common, `set_`/`opt_` settings, `st_` status, `tr_` radio trace, `wz_` setup wizard, `cal_` calibration page, `ota_` firmware update, `log_` log page, `dv_` pressure tendency / weather trend words.
- Keep HTML tags, entities and placeholders as in English; use ’ instead of `'` in translations; never translate JSON keys, topics, parameter names, units or model names.
- The dashboard (`include/chart_page.h`) keeps its own `I18N` object for its client-side texts, with the same four languages and the shared language selection (cookie `wnLang`, device setting `SERVER_LANG`).

## Config Storage and the cfgdata Partition

Settings live in their own NVS partition, `cfgdata`, separate from the Wi-Fi credentials and from other firmware projects that use the same namespace name.

OTA updates never rewrite the partition table. A board OTA-updated from firmware older than `cfgdata` therefore doesn't have it: the display shows **"cfgdata missing! USB reflash needed"** and the node halts (the SDK forbids writing the partition table at runtime). Fix: flash once over USB, then re-check the settings in the web interface.

## Project Structure

```
├── src/
│   ├── main.cpp             # setup/loop, sampling, button, LoRaWAN send
│   ├── lora_transport.h/.cpp # Radio/join retries, session reconnect, joined status
│   ├── config.h/.cpp        # Config struct, NVS load/save
│   ├── partition_check.h/.cpp  # Detects a missing "cfgdata" partition
│   ├── globals.h            # Shared live state between the modules
│   ├── sensors.h/.cpp       # Pins, pulse counters, ADC, sensor reads
│   ├── board_io.h/.cpp      # PCB revision ID (V4 Full / V4 Light); V4 Full: AUX inputs, heater/fan, tacho, VE.Direct
│   ├── vedirect.h/.cpp      # Victron VE.Direct text-protocol parser (host-testable)
│   ├── payload.h            # Measurements struct + compact binary layout
│   ├── payload_binary.cpp   # Compact binary encoder (host-testable)
│   ├── lora_payload.h/.cpp  # CayenneLPP encoder
│   ├── history.h/.cpp       # Chart history tiers in the PSRAM (history_store.cpp: saved to the history partition)
│   ├── wind_window.h/.cpp   # Wind ring buffer, 3-s gust, per-path windows (host-tested)
│   ├── rf_sensors.h/.cpp    # 868 MHz wireless sensors (Bresser, IT+, Fine Offset) on the shared SX1262
│   ├── sources.h/.cpp       # value sources: board or wireless sensor per measured group
│   ├── derived.h/.cpp       # dew point, feels like, cloud base, tendency, warnings, version compare (pure)
│   ├── derived_now.h/.cpp   # snapshot of the derived values from history and daily totals
│   ├── serial_log.h/.cpp    # Serial output + in-RAM log for /api/log
│   ├── device_pages.h/.cpp  # /decoder download, /calibrate page
│   ├── setup_wizard.h/.cpp  # setup wizard steps and their fields (/setup, rendered in web_api.cpp)
│   ├── wifi_ap.h/.cpp       # setup access point and own access point (softAP, captive DNS, QR state)
│   ├── params.h/.cpp        # Parameter IDs + commands (LoRaWAN, MQTT, web)
│   ├── json_payload.h/.cpp  # Measurement JSON (MQTT + REST)
│   ├── api_info.h/.cpp      # /api/info, API version, mDNS host name (docs/api.md)
│   ├── units.h/.cpp         # Metric/Imperial conversion
│   ├── wifi_mqtt.h/.cpp     # Wi-Fi/MQTT, Home Assistant discovery, MQTT commands
│   ├── web_api.h/.cpp       # REST API (CORS), mDNS, status page, settings page
│   ├── time_sync.h/.cpp     # NTP + time zone
│   └── wx_upload.h/.cpp     # Weather network uploads, daily totals, firmware update check
├── include/
│   ├── chart_page.h         # Dashboard (/)
│   ├── log_page.h           # Log viewer (/api/log)
│   ├── help_page.h          # Help page renderer (/help)
│   ├── calibrate_page.h     # Wind-direction calibration (/calibrate)
│   └── generated_version.h, decoder_js.h, readme_md.h   # generated, git-ignored
├── lib/BresserWeatherSensorReceiver/  # Fork (MIT) of the Bresser 868 MHz decoder, see FORK.md
├── lib/TfaWeatherSensorReceiver/     # TFA / LaCrosse IT+ 868 MHz receiver + decoder (own, MIT), see its README
├── lib/FineOffsetSensorReceiver/    # Fine Offset (Ecowitt / Froggit) 868 MHz receiver + decoder (own, MIT)
├── lib/DavisSensorReceiver/         # Davis Vantage Pro2 / Vue receiver, 868 MHz and US 915 MHz (own, MIT; stable with real stations on EU 868, US 915 and AU 921 MHz)
├── chirpstack/decoder.js    # Payload decoder (ChirpStack v3/v4, TTN)
├── test/                    # Decoder, round-trip, VE.Direct, firmware runtime, API contract and link tests
├── docs/api/                # OpenAPI file, JSON Schemas, generated example responses
├── examples/simple-display/ # Minimal third-party display (one HTML file)
├── tools/api-mock/          # Mock node for UI development (Python stdlib)
├── tools/version.py         # Pre-build script: version, decoder, help (README + docs), translation headers
├── tools/i18n_gen.py        # i18n/*.json -> include/i18n_keys.h, i18n_table.h
├── i18n/                    # Web interface texts: en.json (master), de, fr, nl
├── partitions.csv           # Partition table (with cfgdata)
├── firmware/                # Release binaries (OTA)
├── pictures/                # Photos, screenshots, badges; overview.png is rendered from tools/overview/ (render.sh, headless Chrome)
├── 3dprint/                 # v4-full/ indoor case, minimal case; STL/STEP/CAD and assembly guide
├── pcb/v4-full/             # V4 Full: KiCad project, renders, schematic PDF; production/ = Gerber, JLCPCB BOM/CPL
├── pcb/v4-light/            # V4 Light (THT): KiCad project, renders, schematic PDF; production/ = Gerber, BOM
├── platformio.ini
├── docs/                    # Documentation pages (linked from the README)
├── CHANGELOG.md
└── README.md
```

## Libraries

Versions are pinned exactly in `platformio.ini`, so every build uses the same libraries; an update is a deliberate change (edit the version, build, run the tests, check on the device).

| Library | Version | Purpose |
|---------|---------|---------|
| RadioLib | 7.8.1 | SX1262 driver, LoRaWAN stack (OTAA join, nonces stored by the firmware) |
| ESP8266 and ESP32 OLED driver for SSD1306 displays (ThingPulse) | 4.6.2 | OLED display |
| CayenneLPP | 1.6.1 | Payload encoding |
| Adafruit BME280 + Unified Sensor | 2.3.0 / 1.1.15 | BME280 driver |
| Adafruit BMP280, Adafruit BMP3XX | 3.0.0 / 2.1.6 | BMP280 and BMP390 drivers (the SHT4x needs none: `src/air_chips.h`) |
| Adafruit BusIO | 1.17.4 | I²C/SPI abstraction used by the sensor driver |
| OneWire, DallasTemperature | 2.3.8 / 4.0.6 | DS18B20 |
| ArduinoJson | 7.4.3 | JSON (MQTT, REST, discovery) |
| PubSubClient | 2.8 | MQTT client |
| BresserWeatherSensorReceiver | fork of 0.44.0 in `lib/` | Bresser 868 MHz sensor decoding (MIT, see `lib/BresserWeatherSensorReceiver/FORK.md`) |
| TfaWeatherSensorReceiver | 0.1.0 in `lib/` (own) | TFA / LaCrosse IT+ 868 MHz sensor receiving and decoding (MIT) |
| FineOffsetSensorReceiver | 0.1.0 in `lib/` (own) | Fine Offset (Ecowitt / Froggit) 868 MHz sensor receiving and decoding (MIT; format from the rtl_433 documentation) |
| WiFi, WiFiClientSecure, HTTPClient | ESP32 core | Wi-Fi, TLS, uploads |
| esp_http_server | ESP-IDF | web interface and REST API (`src/http_server.*`: the WebServer API on top) |

## Technical Notes

- **CPU frequency ≥ 80 MHz:** the pulse counter's filter runs on the APB clock, which only stays at 80 MHz in PLL mode.
- **1-Wire objects are created at runtime** (`new`), because the pin depends on the PCB revision.
- **ADC linearity:** the ESP32-S3 ADC is non-linear near its range limits. Wind-direction accuracy depends on the sensor, supply and calibration; there is no qualified universal error bound. The battery measurement uses a calibration factor.
- **Tasks:** web serving and weather-network uploads run on core 0; sampling and LoRaWAN run on core 1. Web-server access, history, logs and upload state use mutexes; the LoRa joined flag is atomic. Some live configuration fields are `volatile`, which does not by itself provide general thread synchronization.
- **Local access:** the web server uses unencrypted HTTP unless the optional [HTTPS](settings.md#https) is on. Digest authentication protects the login password, not settings-form contents. The setup access point is an open network (a node without a display could not show a password) and HTTP is unencrypted: what is typed during the setup (Wi-Fi and admin password) can be read by anyone in radio range for that time. It closes once something is saved and nobody used it for 10 minutes; set it up in a trusted environment. MQTT TLS mode 2 verifies the broker; mode 1 only encrypts.
- **Weather Underground uses HTTPS** without certificate verification (encrypted, not authenticated — same as MQTT TLS mode 1).
