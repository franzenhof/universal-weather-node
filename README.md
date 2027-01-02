# Universal Weather Node — Wireless Sensor Receiver, Weather Station and Gateway for Bresser, Ecowitt / Froggit, TFA, Davis and VEVOR Sensors

**A €20–30 Heltec WiFi LoRa 32 V4 receives your wireless weather station directly on 868 MHz** — no console, no vendor gateway, no Raspberry Pi, no cloud — and shows, computes and passes the values on: web dashboard, **Home Assistant (MQTT)**, InfluxDB, Prometheus, Loxone, weather networks and, optionally, LoRaWAN.

**You need:** the board, an 868 MHz antenna, a USB-C power supply and your Bresser, Ecowitt / Froggit, TFA, Davis or VEVOR sensors. Nothing to solder ([what to buy](#what-to-buy)).

<!-- help:skip -->
[![Latest release](https://img.shields.io/github/v/release/franzenhof/universal-weather-node)](https://github.com/franzenhof/universal-weather-node/releases)
[![License: MIT firmware · CERN-OHL-P hardware](https://img.shields.io/badge/license-MIT%20%C2%B7%20CERN--OHL--P-green)](LICENSE-SOFTWARE)
[![Install in the browser](https://img.shields.io/badge/install-in%20the%20browser-blue)](docs/installation.md#installing-the-firmware-browser-no-software)

<p align="center">
  <img src="docs/images/overview.png" alt="Overview: wireless, board, network and computed sensors go into the Heltec WiFi LoRa 32 V4 with Universal Weather Node; outputs: OLED, web dashboard, Home Assistant, MQTT, Loxone, Prometheus, REST API, alerts, LoRaWAN, time-series databases, weather networks, webhooks, Ecowitt upload, WeeWX, CumulusMX and virtual Ecowitt / TFA sensors on 868 MHz" width="100%">
  <br><sub>Icons: <a href="https://fonts.google.com/icons">Material Symbols</a> (Google, Apache 2.0) · source: <a href="docs/images/overview.drawio">overview.drawio</a> (draw.io)</sub>
</p>

<p align="center">
  <img src="pictures/minimal-wireless-build.png" alt="Minimal wireless build: Heltec V4 powered over USB-C, optional BME280 on 3V3 / GND / 47 / 48, optional GNSS module, Bresser, VEVOR, TFA IT+ or Ecowitt / Froggit sensors over 868 MHz" width="49%">
  <a href="pictures/dashboard-new-desktop.png"><img src="pictures/dashboard-desktop-top.png" alt="Built-in web dashboard of a real station with live values, wind rose, rain totals, sun and moon and derived values (click for the whole page with records and charts)" width="49%"></a>
</p>
<!-- /help:skip -->

## Quick Start (wireless station, about 15 minutes)

**You need:** the parts from [What to Buy](#what-to-buy) and a computer with **Chrome or Edge** for the installation. A **BME280** module for the air pressure is recommended ([Minimal Wireless Build](docs/minimal-build.md)).

1. **Install the firmware in the browser** — Chrome/Edge, [web.esphome.io](https://web.esphome.io), the `-factory.bin` from [`firmware/`](firmware/). Step by step: [Installing the Firmware](docs/installation.md#installing-the-firmware-browser-no-software). *You should see:* the display lights up with a Wi-Fi QR code.
2. **Scan the QR code** with your phone: it joins the node's setup Wi-Fi `WeatherNode-XXXX` (an open network without password; the display also shows the name and the address **192.168.4.1**). The setup page opens by itself on most phones; otherwise open **http://192.168.4.1**.
3. **Follow the setup wizard:** 1 language, 2 admin password, 3 network (pick your Wi-Fi, type its password: the node moves there and the display shows a QR code of its new address — put the phone back into your Wi-Fi and scan it), 4 location and altitude, 5 units, 6 your wireless station (it finds Bresser, Ecowitt / Froggit and TFA sensors by itself: mark yours with ★, hide the neighbours'), 7 what is connected, 8 summary. After step 3 the node already runs; every later step can be skipped ([Setup Wizard](docs/installation.md#setup-wizard)). [MQTT for Home Assistant](docs/mqtt-home-assistant.md), [weather networks](docs/weather-networks.md), Loxone, [WeeWX](docs/weewx.md) and [CumulusMX](docs/weather-networks.md#cumulusmx) are set up afterwards under *Settings → Outputs*.
4. **Open the node in your own network** at the address shown on the display (or `http://<name>.local`). *You should see:* the dashboard with live values after one measurement cycle (30 s); wireless sensors appear within a few minutes.

Everything can be changed later under **Settings**. Stuck? [Troubleshooting](docs/troubleshooting.md). A community guide with screenshots: [Universal Weather Node in the foshk wiki](https://foshk-wiki.eu/doku.php?id=dataloggers#the_universal_weather_node) (by Gyvate). Wired sensors (Davis, reed switches, DS18B20 …) need one of the custom PCBs — [V4 Full or V4 Light](docs/pcb.md#which-board). [LoRaWAN](docs/lorawan.md) is off by default; switch it on for sites without Wi-Fi.

**Why not rtl_433 or a vendor gateway?** No SDR stick, no Raspberry Pi, no extra program and no cloud: the board receives the sensors itself and does everything on the ESP32 — dashboard, history, alarms, uploads. For Home Assistant you only need the MQTT broker you probably already run. Your own sensors (★) keep their name and Home Assistant entities after a battery change, even though the sensor sends a new radio ID.

## What to Buy

For a wireless station — no soldering, no custom PCB:

| Part | Notes | Approx. price |
|------|-------|---------------|
| **Heltec WiFi LoRa 32 V4** (V4.2 / V4.3, ESP32-S3R2) | The **868 MHz** version (EU). Not the V4-R8 (ESP32-S3R8). | €20–30 |
| **868 MHz antenna** | The small antenna that comes with the board is fine for sensors nearby; an external one with a u.FL-to-SMA pigtail for more range. It goes on the **LoRa u.FL socket at the end opposite the USB-C port**, not on the 2.4 GHz one ([details](docs/installation.md#installing-the-firmware-browser-no-software)). **Never power the board without an antenna.** | €0–15 |
| **USB-C power supply** 5 V, ≥ 1 A, with cable | any phone charger | €5–10 |
| **BME280 module** (I²C, 3.3 V) — *recommended* | Air pressure (trend, weather networks) on four jumper wires — see [Minimal Wireless Build](docs/minimal-build.md). Not needed if an Ecowitt WS69 pressure module or a WN32P already sends pressure. | €5–10 |
| **Your wireless sensors** | 868 MHz versions of Bresser 5/6/7-in-1 and other Bresser sensors, Ecowitt / Froggit, TFA / LaCrosse IT+; Davis Vantage Pro2 / Vue (runs stable with real stations on EU 868, US 915 and AU 921 MHz); VEVOR 7-in-1 | – |

<details>
<summary><b>More options:</b> other I²C sensors, enclosure, wired sensors and custom PCBs, USA / Canada (915 MHz)</summary>

- **Other I²C sensors on the same four wires**, alone or together: **BMP581** / **BMP390** / **BMP280** (pressure), **SHT45** / SHT4x, SHT3x, GY-21 (HTU21D / SHT21 / Si7021), AHT20 (temperature and humidity), **VEML7700** / **BH1750** (light, sunshine duration), MLX90614 (cloud cover), SCD41 (CO₂), INA226 / INA219 (voltage, current), ADS1115 (analog inputs) — see [air sensors](docs/minimal-build.md#air-sensors-bme280-bmp390-bmp280-sht4x) and [more I²C sensors](docs/minimal-build.md#more-i2c-sensors).
- **Enclosure:** a 3D-printable case with a separate ventilated BME280 chamber in [`3dprint/`](3dprint/README.md) (drawn for the V4, printed and in use), or any small box in a dry, sheltered place.
- **Wired sensors** (Davis cups and vane, reed switches, DS18B20 …): one of the custom PCBs — the [Weather Node V4 Full](docs/pcb.md#custom-pcb) (SMD, VIN 6–29 V, heater/fan, AUX, UV, VE.Direct) or the hand-solderable [Weather Node V4 Light](docs/pcb.md#weather-node-v4-light) (through-hole, USB-C power) — see [Which board?](docs/pcb.md#which-board). A DS18B20 also works on a bare V4 with your own pull-up ([Minimal Wireless Build](docs/minimal-build.md)).
- **USA / Canada:** the same board with a **915 MHz** antenna — Ecowitt / Ambient / Froggit and Davis Vantage Pro2 / Vue (both confirmed with real 915 MHz sensors by a user, December 2026) and La Crosse IT+ (not yet confirmed), receive only: see [915 MHz](docs/wireless-sensors.md#usa--canada-915-mhz). **Australia:** Davis Vantage Pro2 / Vue AU on 921 MHz (confirmed with a real station by a user, December 2026; [details](docs/wireless-sensors.md#australia-921-mhz-davis-only)).
</details>

Complete example setups with prices — Davis wired, Ecowitt, Bresser 7-in-1: [Example Setups](docs/example-setups.md). Prices are rough guides and vary by shop. For the installation you need a computer with **Chrome or Edge** once.

## Features

- 📻 **Up to 64 wireless sensors received directly (32 of them ★ yours)** — Bresser 5/6/7-in-1 and other Bresser sensors, Ecowitt / Froggit (Fine Offset) outdoor arrays, thermo-hygro, soil, rain, lightning, air quality (PM2.5, CO₂), leak and leaf-wetness sensors, TFA / LaCrosse IT+, Davis Vantage Pro2 / Vue (runs stable with real stations on 868, 915 and 921 MHz) and the VEVOR 7-in-1 station (new — testers welcome); type detected automatically. Every sensor with all its values in the dashboard, REST API and MQTT; per value you choose the source for the main readings (board or wireless, automatic fallback). *(Confirmed against real sensors, thanks to community testers: WS90, WH31 / WN30, WN34, WN38, WH40, WN20, WH51, WH52, WH55, WH57, WN35, WH45, WN32 / WN32P. A few newer arrays — WS80 / WS85 / WS68, WH65 / WS69 — are decoded from the published protocol and awaiting a live check.)*
- 🌐 **Built-in web dashboard** with live values (pushed the moment they arrive), warnings, rain totals (hour … year), wind rose, sparklines, records, sun & moon, and trend charts with a **long history** (24 h, 7 / 30 days, 1 year, period compare, CSV export; saved on the node every 30 min) — works without internet, installable as a phone app; plus a REST API and Server-Sent Events ([Web Interface](docs/web-dashboard.md), [API](docs/api.md))
- 🏠 **MQTT + Home Assistant** auto-discovery (TLS-capable) — every value, derived value and warning as an entity, plus one HA device per ★ wireless sensor (value groups announced once delivered); **Loxone** via UDP push or HTTP
- 📊 **Prometheus and InfluxDB:** a scrape endpoint `GET /metrics` and an InfluxDB v1 / v2 / VictoriaMetrics push (with a queue for outages) — no MQTT detour ([API](docs/api.md#endpoints), [Configuration](docs/settings.md#settings-reference))
- ☁️ **Direct uploads to weather networks** — AWEKAS, Weather Underground, Weathercloud, Wetternetzwerk.pro, Windy, openSenseMap, Met Office WOW, CWOP, HetWeerActueel (AWEKAS, Weather Underground, Weathercloud also take more fields through a per-network [field mapping](docs/settings.md#extra-values): indoor, soil, leaf wetness, air quality) — plus your own HTTP uploads with placeholders
- 🔔 **Alarms and push notifications** — rules such as gust, frost, leak, lightning or "sensor silent" to ntfy, Pushover, Telegram, MQTT or a webhook
- 🧭 **Your sensors, your way:** mark yours ★ (**logical sensors** with a custom ID and name that survive a battery change, with a *replaces?* offer), minimum signal per sensor against a neighbour's twin, a reception check per sensor, **recorded values with free charts**, **computed values** (formulas, e.g. WBGT) and **records for any value** — [Wireless Sensors](docs/wireless-sensors.md)
- 🛰️ **Distributed stations — network sensors:** up to 4 sensors from another node, a home-automation system or any JSON source (MQTT / REST), or **from The Things Network**: a node at the end of the world sends over LoRaWAN, the node at home gets the uplinks within seconds (TTN MQTT, TLS verified, storage fill-in) and treats them like a sensor of its own — history, Home Assistant device, and on to your Ecowitt console as a virtual sensor. No server of your own, no port forwarding ([Network Sensors](docs/network-sensors.md))
- 📡 **Virtual sensors — the node transmits, too:** its own values as Ecowitt / Fine Offset or LaCrosse / TFA IT+ sensors (WH31, WH40, WN32P, WH65, WN34, TX29 / TX35; up to 8, also in Davis mode), e.g. a wired Davis shown as a WH65 at your Ecowitt gateway ([Virtual Sensors](docs/virtual-sensors.md))
- 📶 **Own Wi-Fi access point** for places without Wi-Fi (model airfield): phones join with a QR code from the display, see the dashboard and set the node's clock ([At the Airfield](docs/airfield.md))
- 🔐 **Optional HTTPS** with your own or a self-generated certificate, login brake against password guessing, reset in two steps (*Reset settings* / *Erase everything*) ([Configuration](docs/settings.md#https))
- 🕒 **Time without internet:** the clock follows the best source — NTP, a DCF77 radio-clock sensor, a phone with the dashboard open, LoRaWAN network time, optionally a GNSS module ([Time sources](docs/lorawan.md#time-sources-and-network-time-devicetimereq))
- 🩺 **Diagnostics:** crash report with core dump download, restart history, task watchdogs, radio trace ([Configuration](docs/settings.md#web-settings-page), [Troubleshooting](docs/troubleshooting.md))
- 🖥️ **Display:** live values per received packet, status LED per packet, screensaver with small animations ([The Display](docs/display.md), [settings](docs/settings.md#display))
- 🧮 **Computed on the node:** dew point, feels-like, cloud base, VPD, 3-h pressure tendency with a weather trend, temperature trend, rain last hour / 24 h / today / yesterday / week / month / year, sunshine duration, frost / fog / sultry warnings, WMO wind (3-s gusts, 10-min values)
- 🧩 **Everything runs on the ESP32** — no PC, Raspberry Pi, script or cloud service; sensors are read directly, Wi-Fi is output (network sensors are an explicit opt-in)
- 🔧 **Set up from your phone** — browser installation, setup access point with QR code, setup wizard, web settings, firmware updates over Wi-Fi; a built-in **radio trace** (diagnostic file) helps us add new sensors; install the dashboard as an **app on the phone's home screen** (offline over HTTPS)
- 📡 **Optional:** LoRaWAN (ChirpStack / TTN) for sites without Wi-Fi, and a custom PCB for Davis and other wired sensors, heater/fan outputs, UV, Victron VE.Direct

<!-- help:skip -->
<p>
  <img src="pictures/badges/awekas.svg" alt="AWEKAS" height="40">
  <img src="pictures/badges/wunderground.svg" alt="Weather Underground" height="40">
  <img src="pictures/badges/weathercloud.svg" alt="Weathercloud" height="40">
  <img src="pictures/badges/wetternetzwerk-pro.svg" alt="Wetternetzwerk.pro" height="40">
</p>
<!-- /help:skip -->

| Board | Firmware |
|-------|----------|
| **Heltec WiFi LoRa 32 V4** (V4.2 / V4.3, ESP32-S3**R2**) — **recommended** | **4.x**, all functions (one USB installation with the `-factory.bin`) |
| Heltec V4 with ESP32-S3**R8** | not supported |

> **Buy a V4.** The PSRAM features, the own access point, virtual sensors, HTTPS, the long history and InfluxDB / Prometheus run on the **V4 only**.

**New in 4.0.0** (Heltec V4 only; details in the [Changelog](CHANGELOG.md), coming from 3.x: [upgrade](docs/installation.md#upgrading-from-3x-to-4x)):
- Runs on Arduino-ESP32 3.3 / ESP-IDF 5 with a new web server (several browser tabs at once, one login) and a 16 MB layout with two 6 MB application slots and its own partition for the chart history, saved every 30 minutes. Tested on a Heltec V4.3.
- Uses the V4's 2 MB PSRAM: device log 64 KB, radio trace 256 KB, up to 64 recorded values with free dashboard charts.
- Prometheus endpoint `GET /metrics` (checked against the exposition format and scraped by VictoriaMetrics v1.157.0; not yet run against a Prometheus server itself) and an InfluxDB / VictoriaMetrics push (tested against VictoriaMetrics v1.157.0, including the backfill after an outage; not yet against InfluxDB itself; off by default).
- Long history on the node (hourly values 35 days, daily values 2 years) with zoom, pan and period compare in the dashboard; live push to the dashboard; sparklines, CSV export, a page per wireless sensor.
- ★ sensors as logical sensors (custom ID, name, battery-change re-bind), network sensors (MQTT / REST / The Things Network), up to 64 recorded values with free dashboard charts, reception check, 8 virtual sensors (also IT+ TX29 / TX35, also in Davis mode).
- Own Wi-Fi access point (model airfield), phone time and time sources, optional HTTPS (own or generated certificate), login brake, reset in two steps, crash report with core dump.
- Live values on the display per received packet (not yet checked on the OLED), status LED for received packets, LDS01 distance sensor, the radio trace keeps 64-byte unknown frames, V4 Light board detection (the V4 Light board is built and tested; the V4 Full is not built yet).

**Current release:** [4.2.6](firmware/universal-weather-node-4.2.6.bin) ([factory image](firmware/universal-weather-node-4.2.6-factory.bin) for the first installation) for the **Heltec V4** — see the [Changelog](CHANGELOG.md#426). The Heltec V3 and the old PCBs (Rev 1.2 / 1.3, v2.0) are legacy: firmware line 3.x on the [branch `3.x`](https://github.com/franzenhof/universal-weather-node/tree/3.x), bug fixes only.

## Documentation

New here? **[Start here](docs/README.md)** walks you from the parts to the first dashboard. Unknown word? [Glossary](docs/glossary.md).

**Start**

| I want to … | Read |
|-------------|------|
| install the firmware, first setup (setup access point, wizard), update over Wi-Fi | [Installation and First Setup](docs/installation.md) |
| build a station without the custom PCB | [Minimal Wireless Build](docs/minimal-build.md) |
| receive my Bresser / Ecowitt / Froggit / TFA / Davis / VEVOR sensors, record a radio trace | [Wireless Sensors](docs/wireless-sensors.md) |
| compare example setups (Davis wired, Ecowitt, Bresser 7-in-1) with prices | [Example Setups](docs/example-setups.md) |
| see what the display shows and how to wake it | [The Display](docs/display.md) |
| fix a problem | [Troubleshooting](docs/troubleshooting.md) |

**Connect**

| I want to … | Read |
|-------------|------|
| connect Home Assistant (MQTT) | [MQTT and Home Assistant](docs/mqtt-home-assistant.md) |
| use the node as the radio receiver of a WeeWX station | [WeeWX](docs/weewx.md) |
| feed CumulusMX (JSON station, every value incl. extra sensors) | [CumulusMX](docs/weather-networks.md#cumulusmx) |
| upload to AWEKAS, Weather Underground, Windy, CWOP … or any HTTP service | [Weather Networks](docs/weather-networks.md) |
| connect ioBroker (MQTT with metadata, Ecowitt listener, LoRaWAN) | [ioBroker](docs/iobroker.md) |
| feed a Loxone Miniserver | [Loxone](docs/loxone.md) |

**More**

| I want to … | Read |
|-------------|------|
| see what others do with it: Ecowitt without a cloud, model airfield, push alarms … | [Use Cases](docs/use-cases.md) |
| see the dashboard, status page or REST API | [Web Interface](docs/web-dashboard.md) |
| get a push message (ntfy, Pushover, Telegram), MQTT or webhook alarm | [Alarms and Notifications](docs/alarms.md) |
| take the values of another station or a home-automation sensor over MQTT / REST as a sensor | [Network Sensors](docs/network-sensors.md) |
| bring a far-away LoRaWAN node (TTN) home | [Network Sensors → The Things Network](docs/network-sensors.md#the-things-network-ttn) |
| bring a far-away node home over plain LoRa, no gateway, no server | [UWN-Link](docs/uwn-link.md) |
| show the node's own values as an Ecowitt sensor at a gateway or console | [Virtual Sensors](docs/virtual-sensors.md) |
| show the dashboard on phones where there is no Wi-Fi (model airfield) | [At the Airfield: the Node's Own Wi-Fi](docs/airfield.md) |
| use LoRaWAN (ChirpStack / TTN), payload formats, low-power mode | [LoRaWAN](docs/lorawan.md) |
| find out on which frequency my Ecowitt / TFA sensors really send, see the band as a waterfall | [Frequency probe](docs/wireless-sensors.md#frequency-probe), [Spectrum](docs/wireless-sensors.md#spectrum-band-overview) |
| wire Davis and other sensors with the PCB, order the PCB | [Custom PCB and Wired Sensors](docs/pcb.md) |

**Reference**

| I want to … | Read |
|-------------|------|
| look up all settings and parameter IDs | [Configuration](docs/settings.md) |
| understand measurement, derived values and units | [Measurement, Derived Values and Units](docs/values.md) |
| build my own display / app | [HTTP API for Your Own Display](docs/api.md) — contract, examples, mock server |
| build from source and run the tests; read the code | [Developer Notes](docs/development.md), [Architecture](docs/architecture.md) |
| send a radio trace for a new sensor, report a bug, contribute | [Contributing](CONTRIBUTING.md) |
| see what changed between versions | [Changelog](CHANGELOG.md) |

---

## How It Fits Together

The node reads every sensor **directly** — 868 MHz radio decoded by its own LoRa chip, or wired inputs, I²C / 1-Wire on the PCB — processes the values itself and **sends** them out. Over Wi-Fi it fetches nothing by default; values from another station, a home-automation system or The Things Network (MQTT / REST) enter only as an explicit, labelled [network sensor](docs/network-sensors.md) you switch on yourself.

```
 Bresser / Ecowitt / TFA / Davis ~ 868 MHz ~┐               ┌─► Wi-Fi ──► Web dashboard / REST API / phone app in your LAN
   (up to 64 wireless sensors)              │               ├─► Wi-Fi ──► MQTT broker ──► Home Assistant, ...
 BME280 (I²C, recommended) ─────────────────┤               ├─► Wi-Fi ──► AWEKAS, Weather Underground, Windy, WOW, CWOP, ...
 PCB only:                                  ├──► Weather ───┼─► Wi-Fi ──► Alarms: ntfy, Pushover, Telegram, MQTT, webhook
   Davis / generic wind + rain ─────────────┤     Node      ├─► Wi-Fi ──► Loxone (UDP / HTTP), your own HTTP uploads
   DS18B20, UV, AUX, Victron ───────────────┘  (Heltec V4)  ├─► OLED display on the board
                                                            └─► LoRaWAN (optional) ──► ChirpStack / TTN ──► Grafana, ...
```

The node runs continuously (no deep sleep). It samples the sensors every few seconds and combines the samples into one measurement per **cycle** (default 30 s); each output — LoRaWAN, MQTT, weather networks, Loxone — sends on its own interval. Alarm rules are checked every 30 s and send their message as soon as a rule fires; MQTT can publish faster than the cycle (down to seconds).

## The Project in Pictures

<!-- help:skip -->
<p align="center">
  <img src="pictures/overview.png" alt="Overview: sensor setups (up to 64 Bresser, Ecowitt / Froggit, TFA IT+, VEVOR or Davis wireless sensors, Davis and generic wired sensors, plus BME280) feed the Universal Weather Node on a Heltec V4, which sends to LoRaWAN, MQTT / Home Assistant, the web dashboard / REST API, weather networks, alarms and notifications (ntfy, Pushover, Telegram, MQTT, webhook), Loxone and the OLED, Prometheus / InfluxDB, WeeWX, CumulusMX and virtual Ecowitt / TFA sensors" width="100%">
</p>

<table>
  <tr>
    <td align="center" width="25%">
      <img src="pictures/v4-light-in-case-open.jpg" alt="V4 Light PCB with the Heltec V4 in its 3D-printed case, open, with an external antenna" width="100%">
      <br><strong>V4 Light PCB in its printed case</strong>
    </td>
    <td align="center" width="25%">
      <img src="pictures/davis-rain-wind-sensor.jpeg" alt="Davis rain and wind sensor mounted outdoors" width="100%">
      <br><strong>Davis rain &amp; wind sensor</strong>
    </td>
    <td align="center" width="50%">
      <a href="pictures/dashboard-new-desktop.png"><img src="pictures/dashboard-desktop-top.png" alt="Built-in web dashboard of a real station: live values, wind rose, rain totals hour to year, sun and moon, derived values, records, sensors and 24-hour charts (click for the whole page)" width="100%"></a>
      <br><strong>Built-in web dashboard</strong>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="pictures/case-minimal-print-closed.jpg" alt="Printed enclosure for the minimal wireless build, closed: Heltec V4 with the display in the window, BME280 chamber above, external antenna" width="100%">
      <br><strong>Enclosure for the minimal build (printed)</strong>
    </td>
    <td align="center" rowspan="2">
      <img src="pictures/dashboard-new-phone.png" alt="Web dashboard on a phone: temperature, humidity, pressure, wind and rain" width="100%">
      <br><strong>Dashboard on the phone (installable as an app)</strong>
    </td>
    <td align="center">
      <img src="pictures/grafana-wind.jpeg" alt="Grafana dashboard for wind data" width="100%">
      <br><strong>Grafana: wind data via LoRaWAN</strong>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="pictures/v4-light-assembled.jpg" alt="V4 Light PCB assembled, with the Heltec V4 plugged in" width="100%">
      <br><strong>V4 Light PCB, assembled</strong>
    </td>
    <td align="center">
      <img src="pictures/dashboard-charts.png" alt="Dashboard charts of a real station over 24 hours: temperature with dew point, humidity and pressure" width="100%">
      <br><strong>24-hour charts on the node</strong>
    </td>
  </tr>
</table>
<!-- /help:skip -->

*(Pictures are only shown on the project page, not in the device's built-in help.)*

---

## License

This project is fully open source and dual-licensed:

* **Software / firmware:** [MIT License](LICENSE-SOFTWARE) — use, modify and distribute freely.
* **Hardware (schematics, PCB, 3D files):** [CERN-OHL-P v2](LICENSE-HARDWARE) (permissive) — manufacture, modify and distribute freely.
* **Third-party code** (libraries): see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

*Developed with 🚜 and 💻 by Gerhard Massenbichler at Franzenhof.*
