# Network Sensors

*Settings → Reception → Network sensors*. Firmware 4.x, Heltec V4.

A network sensor takes values that arrive **over the network** — an MQTT topic or a URL that returns JSON — and puts them into the sensor table next to the wireless sensors. From there they work like any other sensor: value sources, ★ / custom ID / display name, placeholders, history, dashboard, `/api/data`, MQTT out, Home Assistant, weather networks, LoRaWAN and [virtual sensors](virtual-sensors.md).

The node stays a measuring station and works fully without them. Network sensors are off by default and are a normal, opt-in source: what one of them feeds is your choice, made in the value sources like for a wireless sensor. Two things are built in:

- **Visible origin:** the protocol is shown as **MQTT**, **REST** or **TTN** instead of a radio protocol everywhere the sensor appears (status page, settings sensor table, value-source select, dashboard sensor list and sensor page, `rfSensors[].protocol` in the API, the Home Assistant device model); the Home Assistant device names its source as the *manufacturer*: *The Things Network*, *Universal Weather Node* (a node read with the ready-made format) or *REST source* / *MQTT source*.
- **Staleness:** every network sensor has a freshness window (default **10 min**, 1–1440 min). A value that has not been refreshed within it is **stale**, like a wireless sensor that went silent: it is no longer used as a source and shows as stale. A dropped VPN, broker or server therefore never freezes an old value as current.

## Use case

A second station of your own, 200 km away and far too far for LoRa, connected over a VPN: its node publishes `<prefix>/data` to your broker (or its `/api/data` is reachable). On the home node, network sensor 1 = MQTT, format *Universal Weather Node*, topic `rannungen/data` — and the remote station shows on the home dashboard with its own name, history and Home Assistant device.

**A sensor at the end of the world:** a node on a pasture, a mountain hut or a model airfield — no Wi-Fi, no internet — sends its sensor over LoRaWAN to The Things Network; the node at home gets the uplinks live from TTN and passes them on, e.g. as a virtual WH65 to the Ecowitt console in the living room. Free TTN account, no server of your own, no port forwarding: see [The Things Network](#the-things-network-ttn).

![A sensor at the end of the world: LoRaWAN, The Things Network, network sensor, virtual sensor](../pictures/ttn-usecase.png)

Other examples: a Zigbee or ESPHome sensor that already publishes to your broker, a sensor of a home automation system with a REST API, a public weather API for comparison.

**Nodes can be chained.** A node's values are an input of the next one — over Wi-Fi (MQTT or REST, format *Universal Weather Node*), over LoRa ([UWN-Link](uwn-link.md)) or over LoRaWAN / TTN — and every node sends them on in its own outputs: weather networks, Home Assistant, virtual sensors for a console, LoRaWAN. So one radio per node is no limit: a second node receives what the first cannot (another band, a Davis station next to Ecowitt sensors) and hands it over, or translates it into another format (e.g. Davis values as virtual Ecowitt sensors for a console; EU band). Combine them as far as you need.

## Every number is a value

A network sensor has **no key fields**: with the JSON format (also REST and *Universal Weather Node*) **every number of a message** is received as a value of the sensor, and so is the payload of every plain topic. What a value *means* is set where all values are managed:

- **Name:** a nested path is joined with `_` and written in lower case: `weather.temp` becomes `weather_temp`, `list.0.main.temp` becomes `list_0_main_temp`, `Soil Moisture` becomes `soil_moisture`. In use the name goes behind the sensor's custom ID with a dot: `pflanze1.soil_moisture`. Plain numbers: the last topic level is the name.
- **Meaning:** in *Settings → Values* every value of a network sensor (JSON / plain) has its **quantity** (temperature, humidity, pressure, wind speed, precipitation, UV index, illuminance, voltage ... ), its **kind** (*measurement*, *counter* - a running total like a rain gauge's, *direction*, *wind speed*) and the **unit its messages use** (°C / °F, m/s / km/h / mph / kn, mm / in, hPa / inHg): the node converts the value to metric once when it arrives. Default: a plain *number*, a measurement, the base unit.
- **Where it works:** station values (also wind with gust and direction, rain, UV - [Wireless sensors](wireless-sensors.md#station-values)), history and dashboard, formulas of [computed values](settings.md#computed-values), [virtual sensors](virtual-sensors.md), [weather network fields](weather-networks.md), [alarms](alarms.md), [placeholders](weather-networks.md#placeholders), and the outputs you select in them.
- **Limit:** at most **128 values per sensor** (in the order of the message); further numbers are counted and the status page says how many were not stored. Booleans and text are not values.
- **What arrived:** the status page lists per network sensor `name value` of the first dozen values (with its age once it is older than the freshness window), *Settings → Values* all of them. The same list is in `/api/info` → `networkSensors`.
- **Not arrived yet:** a name that has not arrived yet is accepted in a formula and has no value until it arrives (like a silent sensor).
- **A whole sensor is no station value:** a JSON / plain sensor has no fixed values, so a station value names one of its values (temperature = `wetter.main_temp`), never the whole sensor. Format *Universal Weather Node* and *TTN* are different: their values have the meaning of the other node.

**Updating from 4.0.x:** the key fields are converted once. The value a key field named keeps its meaning (quantity, kind, outputs) under the name of its path (`main.temp` → `main_temp`); station values, recorded values, charts, alarms and weather-network fields that used the old fixed names (`temp`, `hum` ...) follow. A plain topic with several levels (`temperature/state`) is not received by the new subscription `<prefix>/+`: put the levels into the prefix (the status page shows nothing arriving; the update notes name the slot).

## Settings

Up to **4** network sensors. Per sensor:

| Setting | Meaning |
|---|---|
| Source | off / **MQTT** / **REST (HTTP GET)** |
| Format | **JSON, every number is a value** · **Plain number, a topic per value below a prefix** (MQTT only) · **Universal Weather Node** (all values of another node of this firmware) · **Universal Weather Node via TTN** (REST only, see [below](#the-things-network-ttn)) · **ESPHome** (an ESPHome device: over MQTT its MQTT component, over REST its web server - see [below](#esphome)) |
| Cluster, Application ID, Device ID, API key | Only for *via TTN* (they replace *Topic / URL*): see [The Things Network](#the-things-network-ttn) |
| Topic / URL | MQTT: the exact topic (no `+` / `#`). Plain numbers: the prefix - the node subscribes to `<prefix>/+` (a trailing `/` is optional) and the last topic level is the value's name. ESPHome: over MQTT the device's `topic_prefix` (by default its node name, e.g. `esp-ozon`), over REST its address `http://esp-ozon.local` (login: `http://user:password@esp-ozon.local`). REST: an `http://` or `https://` URL. A topic or URL can have at most 159 characters |
| Fresh for (min) | 1–1440, default 10: longer than the send / poll interval of the source |
| Poll every (s) | REST only, 30–3600, default 60 |

The ID is fixed per slot: **E1000001 … E1000004**. Switching a slot on makes it a **★ sensor** at once (value sources, custom ID, Home Assistant device, *only my sensors*); give it a display name and custom ID in the sensor table as usual. Settings backup: like every setting — a token in a REST URL goes into the backup too.

**Units:** the values are kept in metric (°C, %, hPa, m/s, mm). A JSON / plain value in another unit gets its *input unit* in the Values tab. A rain value is a **running counter** (kind *counter*): the station counts the increase, a smaller value counts as a restart of the counter. The *Universal Weather Node* format reads the other node's unit fields and converts imperial, km/h and inHg itself.

**Wind** as a station value is a speed with its gust and direction as two more values (*Settings → Station*): each is an ordinary value of the sensor, read once per measurement cycle.

**Time stamp:** the time the message or reply arrived. A **retained** MQTT message counts as received when the node subscribes (after every reconnect) — publish without retain, or the value looks fresh for one freshness window after a reconnect.

## MQTT

- Needs the **MQTT output** to be on (*Settings → Outputs → MQTT*): the node subscribes on the same broker. The status page says so when it is off.
- **JSON:** one topic, the values as the numbers of one JSON object; messages up to 8 KB (the buffer grows to that while an MQTT network sensor is on; it is taken from the PSRAM).
- **Plain number:** one topic per value, the payload just a number (`21.4`). The node subscribes to `<prefix>/+`: prefix `esphome/garden/` receives `esphome/garden/temperature` as the value `temperature`.
- **Universal Weather Node:** the `<prefix>/data` topic of another node of this firmware: **all its values** with its own names - the station values like our station rows (`temp`, `hum`, `press`, `wind`, `gust`, `dir`, `dew`, `rain_1h` ...; `rain` is its running total, `rain_cycle` the cycle's amount), every wireless sensor `<its custom ID>_<key>` (`garten_temp`, `garten_hum`, ...), and the other numbers (`cpu_temp`, `status_send_fail_count` ...), in metric (its unit fields `tempUnit`, `windUnit`, `rainUnit`, `pressureUnit` ... are converted). That node's MQTT interval (*Settings → Outputs*, default = the LoRaWAN interval, 5 min) must be shorter than the freshness window.

## ESPHome

An [ESPHome](https://esphome.io) device (ozone sensor, accelerometer, anything with an ESPHome component) delivers all its sensors to the node - no JSON, no topic per value to enter. One network sensor per ESPHome device, format **ESPHome**, in one of two ways:

- **MQTT** (source *MQTT*, *Topic / URL* = the device's topic prefix): the values come the moment the device sends them; needs a broker (the one of this node's MQTT output). Described first below.
- **REST** (source *REST*, *Topic / URL* = the device's address): no broker; the node asks the device every *Poll every* seconds - see [ESPHome without MQTT](#esphome-without-mqtt-rest).

ESPHome's `mqtt:` component publishes every entity on its own topic below the prefix; the node subscribes to:

| Topic | Payload | In the node |
|---|---|---|
| `<prefix>/sensor/<object_id>/state` | a number (`41.7`); `nan` while the sensor has no reading | the value `<object_id>`; `nan` / empty: that value has no value from now on (not the last number; not an error) |
| `<prefix>/binary_sensor/<object_id>/state` | `ON` / `OFF` | the value `<object_id>`: 1 / 0 |
| `<prefix>/status` | `online` / `offline` (ESPHome's birth message and last will) | the status page shows *device online*, or that the device went offline and when; *offline*: every value of the device has no value from then on |

Text sensors (`text_sensor`) are not taken - a value is a number. Switches, numbers, lights and the other entities are not read either. The value's name is the object_id in the [usual form](#every-number-is-a-value) (`Ozone ppb` → `ozone_ppb`); in use it goes behind the sensor's custom ID: `ozon.ozone_ppb`. ESPHome sends in the unit its YAML says (`unit_of_measurement`): give the value its quantity and *input unit* in *Settings → Values* like any JSON / plain value.

Minimal YAML (on the ESPHome side):

```yaml
esphome:
  name: esp-ozon

mqtt:
  broker: 192.168.1.10        # the broker of this node's MQTT output
  username: esphome           # if the broker wants a login
  password: !secret mqtt_password
  # topic_prefix: esp-ozon    # the default: the node name
  # discovery: false          # optional: no Home Assistant MQTT discovery from this device

sensor:
  - platform: adc
    pin: GPIO34
    name: "Ozone ppb"         # object_id ozone_ppb -> esp-ozon/sensor/ozone_ppb/state
    update_interval: 60s
```

In the node: network sensor *MQTT*, format *ESPHome*, *Topic / URL* `esp-ozon`. After the next message the status page lists `ozone_ppb 41.7` under the sensor, and *Settings → Values* has the row for its quantity and unit.

- The `mqtt:` component can run **next to the Home Assistant API** (`api:`). A device with `api:` that no Home Assistant connects to restarts every 15 min (`reboot_timeout`): set `reboot_timeout: 0s` under `api:` or remove `api:`.
- **Freshness:** while the device's `status` is *online* and the node's MQTT connection is up, the **last value of every topic stays current** — it does not go stale after *Fresh for*. ESPHome sends a binary sensor (and a sensor behind a `delta` filter) only when it changes, so a door that stays shut for a day is still *closed*, not *no value*. The node re-stamps those values every 30 s (the dashboard shows them as fresh). When the device goes *offline* (its last will) all its values are *no value* at once; when the node's MQTT connection is down, or the device has no `status` topic yet, the values age normally and go stale after *Fresh for*.
- ESPHome publishes a sensor on every `update_interval` (filters such as `delta` or `throttle` may send less often): without a `status` topic set *Fresh for* longer than that.
- ESPHome retains its states by default: after every reconnect of the node the last state counts as received (see *Time stamp* above). The `status` topic is retained too: *offline* stays until the device is back.
- *Nothing received yet on `esp-ozon/sensor/+/state`* on the status page: is `mqtt:` in the YAML, with the broker of this node, and is the prefix right (`mosquitto_sub -v -t 'esp-ozon/#'` shows what the device sends)?

### ESPHome without MQTT (REST)

With ESPHome's `web_server:` component the node needs no broker: source **REST**, format **ESPHome**, *Topic / URL* = the device's address, e.g. `http://esp-ozon.local` (or its IP address).

- **What the node reads:** every *Poll every* seconds it opens the device's event stream `/events` once. Right after connecting ESPHome sends the state of **every entity**; the node reads that burst (until no new line has come for 0.6 s, at most 4 s) and closes the connection - no connection stays open, and one network sensor takes all values of the device.
- **The values:** the same as over MQTT - every sensor a value, binary sensors 1 / 0, text sensors and other entities not taken. The name comes from the sensor's name in the [usual form](#every-number-is-a-value) (`Ozone ppb` → `ozone_ppb`, the same as its object_id over MQTT), so switching a device between MQTT and REST keeps its values and their settings. A sensor without a reading (`NA`) gives no value this time.
- **Login:** if the YAML sets `auth:` under `web_server:`, write it into the address: `http://user:password@esp-ozon.local`. The node asks without a login first and answers the way the device wants - **Digest** (the default of ESPHome from 2027.1) or **Basic**. The password is part of the address: it is in the settings backup like any URL with a token, and never in the log or on the status page (they show the host only).
- **Plain HTTP only:** ESPHome's web server has no TLS; keep the device in your own network.
- **Freshness:** the values are as old as the last poll; set *Fresh for* longer than *Poll every* (the default 10 min with 60 s is fine). An unreachable device shows the connection error on the status page, its values go stale after *Fresh for*.

```yaml
web_server:
  port: 80
  # auth:                      # optional: then http://user:password@esp-ozon.local in the node
  #   username: uwn
  #   password: !secret web_password
```

The event stream is the same in the web server versions 1, 2 and 3; the node reads the entity ids of ESPHome before and after 2026.8 (`sensor-ozone_ppb` / `sensor/Ozone ppb`) and the chunked replies of ESP-IDF builds.

## REST

- The node fetches the URL every *Poll every* seconds (first right after switching on) in its upload task — never in the measurement loop — with the same HTTP client and limits as the weather-network uploads (connect and reply time-outs of a few seconds). `https://` is encrypted but not verified (like the uploads) and starts only with enough free memory (it waits otherwise).
- The reply must be **HTTP 200** with a JSON body. A non-200 reply, invalid JSON or a reply without any number is counted as failed and shown on the status page (`HTTP 404`, *no valid JSON*, *no value*); the values stay as they were and go stale after the freshness window.
- **Universal Weather Node:** `http://<other node>/api/data` (no login needed).
- The URL is not written to the log; the status page shows only its host.

## The Things Network (TTN)

**What it is for:** a node far away on **LoRaWAN**, shown at home. The remote node sends its measurements as LoRaWAN uplinks to The Things Network (TTN, [LoRaWAN](lorawan.md#the-things-network-ttn)); this node gets the newest uplink of that device from TTN's **MQTT server** (live) and its **Storage Integration** (polled) and shows it as a network sensor — with the remote node's own name, history, value sources and Home Assistant device. Because it is an ordinary sensor, it can be passed on, e.g. through [virtual sensors](virtual-sensors.md) to an Ecowitt console. The uplinks are decoded by TTN with this firmware's [decoder](../chirpstack/decoder.js) as the application's uplink payload formatter, so no key mapping is needed.

**Set up (TTN console):**

1. In the application, activate *Integrations → Storage Integration* (*Message storage*). The Things Stack Sandbox (the free community network) keeps the uplinks for **24 h** at no charge.
2. *API keys → Add API key* with **only** the right *Read application traffic (uplink and downlink)*.
3. Use the logic of [`chirpstack/decoder.js`](../chirpstack/decoder.js) as the application's (or the device's) uplink *Payload formatter* (as in [LoRaWAN → TTN](lorawan.md#the-things-network-ttn)): this node reads its field names (`bme280_temperature_c`, `wind_speed_avg`, `status.temperature_unit` …) from `decoded_payload`.

**On this node:** source *REST*, format *Universal Weather Node via TTN*, then the cluster (**eu1**, nam1 or au1 → `<cluster>.cloud.thethings.network`), the *Application ID*, the *Device ID* (TTN IDs: lowercase letters, digits and `-`, up to 36 characters) and the *API key* (`NNSXS…`, about 98 characters). *Test connection* makes one request with the form's values (nothing is saved) and shows the last uplink with its age, the gateways with RSSI and SNR, the values it would take, or what is wrong: *API key invalid or without the right*, *application / device unknown or Storage Integration not activated*, *no uplink stored in the last 24 h*, *TLS certificate check failed (clock?)*.

- **Live (MQTT):** *on by default* for a new TTN slot. The node keeps one MQTT connection to TTN's server (`<cluster>.cloud.thethings.network`, port **8883, TLS verified** the same way; user `<application-id>@ttn`, password = the API key, topic `v3/<application-id>@ttn/devices/<device-id>/up`, only uplinks). A new uplink arrives **within seconds** instead of up to a minute or two. While MQTT is up the Storage Integration is **not** polled; it is polled once after every (re)connect (the newest uplink missed while down) and at the *Poll every* interval while MQTT is down, so the storage still fills in after a disconnect. The same rules apply to both paths: only an uplink newer than the last one is taken (the same or an older one is ignored). Cost: one permanent TLS connection, about **10 KB PSRAM** plus an 8 KB message buffer (PSRAM) and under 1 KB internal RAM per live slot; it runs in the upload task, never in the loop task, so radio reception does not wait for it. Reconnects wait 10 s, 30 s, 60 s, then 5 min; the key needs only *Read application traffic*. The status page shows *MQTT live since …, last message …, n reconnect(s)*, or *REST (MQTT reconnecting)* with the reason (*API key invalid or without "Read application traffic"*, *not authorized*, TLS certificate, no connection, …). *Test connection* still tests the REST (storage) side only. Switch *Live* off for the former REST-only behaviour.
- **Poll every:** 60–300 s is plenty (the remote node sends every few minutes); there is no use in polling faster than it sends. **Fresh for** must be longer than its send interval plus the delay below.
- **All decoded fields are values:** besides the station values (temperature, humidity, pressure, wind, rain total, UV, light) **every other number of the decoder's output** becomes a value of the sensor with its meaning — `battery_v` a voltage, `ds18b20_2_c` a temperature, `victron_yield_today_kwh` energy, `aux_pulses_total` a counter, … (the units of the other node's `status.*_unit` are converted to metric; a field the node does not know is a plain number). The **custom fields** of a [version 5 payload](lorawan.md#version-5-custom-fields) arrive as `custom1` … `custom8` with the quantity the decoder reports (`voltage`, `energy` …; an unknown code is a plain number). If the sender pasted its [names block](lorawan.md#naming-the-fields) into the decoder, a custom field comes under that **name** instead (`garten_batt_v`); until it does, it is `custom<n>` — pasting the names later gives the value a new key once (charts of the old key stop). A remapped fixed slot keeps its decoder key (`ds18b20_2_c`) and, with the names block, is also there under the name — with the same unit conversion and meaning as the decoder key (the decoder lists it in `uwn_names`; a decoder from before 4.1.0 does not, then the name is a plain number). The text and blocks of the decoder output (`status`, `io_status`, `sources`, `warnings`) are no values.
- **Delay and age:** TTN writes the storage in batches, so an uplink arrives here some tens of seconds after it was received by the gateway. The node asks only for uplinks newer than the last one (`after=` its `received_at`) and takes the uplink's own time: the sensor list and the dashboard show its **true age**, and a value goes stale at the right moment. An empty reply or the same uplink again is *nothing new* — the value is not refreshed and goes stale after the freshness window like a silent radio sensor. After a restart the newest stored uplink is fetched; if it is older than the freshness window it counts as stale at once (status: *newest uplink older than the freshness window*).
- **Values:** temperature, humidity, **station** pressure, wind speed, gust, direction, rain (running total since the start of the remote node), UV index and illuminance, converted to metric from the decoder's `status.*_unit`. A value the remote node left out of an uplink (the node drops field groups at low LoRaWAN data rates) is not taken; the other values stay as they were. The battery flag `wireless_battery_low` of the remote node's wireless sensors becomes this sensor's battery status (a *battery low* alarm rule works on it); the LiPo voltage is not judged.
- **Signal:** the sensor list shows the best gateway's RSSI of the last uplink (the sensor's *dBm*); the status page also shows the number of gateways and the SNR, and the Home Assistant device has a *Signal Strength* entity.
- **Security:** the request carries your API key, so **TLS is verified** here — unlike other `https://` network sensors — against the root certificates built into the firmware (ESP-IDF's bundle of the common public certificate authorities, including Let's Encrypt, which TTN uses). That needs a **synchronised clock**: until it is set, the slot waits (status *waiting …*). The key is a write-only secret like the MQTT password: never shown again, never logged, in the settings backup only if you tick *with secrets*; an empty key field keeps the stored one.

**Range test of your own node:** a node whose own LoRaWAN uplinks go to TTN can point a TTN network sensor at **its own device**: the status page then shows the gateways, RSSI and SNR of its own uplinks. Give that slot no value source — it is only meant for the signal; its values are the node's own and would only come back delayed.

## UWN-Link (LoRa)

A far node without Wi-Fi or LoRaWAN coverage sends its measurements over plain LoRa; add a network sensor of type *UWN-Link (LoRa)* here with the same key and spreading factor. Its values arrive like a TTN sensor's. See [UWN-Link](uwn-link.md).

## Status and API

The status page lists each network sensor under *Wireless sensors*: source, topic (or the host of the URL; TTN: cluster / application / device), messages received and the last one, the last error (TTN also gateways, RSSI and SNR). Its values appear in the sensor list with their age (no signal strength; a TTN sensor shows the RSSI of its last uplink).

In `/api/data` → `rfSensors[]` a network sensor has `"protocol": "MQTT"`, `"REST"` or `"TTN"`, `id` `E100000n`, `rssi` 0 (TTN: the best gateway's RSSI) and `batteryOk` true (TTN: from `wireless_battery_low`); a value older than the freshness window is listed in `stale`. Its Home Assistant device has no *Signal Strength*, *Battery* or *Reception* entity (a network sensor reports none of them; TTN has *Signal Strength*). With 868 MHz reception switched off, network sensors alone keep the sensor table (and its outputs) in use.
