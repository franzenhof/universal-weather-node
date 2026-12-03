# Network Sensors

*Settings → Sensors → Network sensors* (shown with *Show advanced options*). Firmware 4.x, Heltec V4.

A network sensor takes values that arrive **over the network** — an MQTT topic or a URL that returns JSON — and puts them into the sensor table next to the wireless sensors. From there they work like any other sensor: value sources, ★ / custom ID / display name, placeholders, history, dashboard, `/api/data`, MQTT out, Home Assistant, weather networks, LoRaWAN and [virtual sensors](virtual-sensors.md).

The node stays a measuring station and works fully without them. Network sensors are off by default and are a normal, opt-in source: what one of them feeds is your choice, made in the value sources like for a wireless sensor. Two things are built in:

- **Visible origin:** the protocol is shown as **MQTT**, **REST** or **TTN** instead of a radio protocol everywhere the sensor appears (status page, settings sensor table, value-source select, dashboard sensor list and sensor page, `rfSensors[].protocol` in the API, the Home Assistant device model); the Home Assistant device names its source as the *manufacturer*: *The Things Network*, *Universal Weather Node* (a node read with the ready-made format) or *REST source* / *MQTT source*.
- **Staleness:** every network sensor has a freshness window (default **10 min**, 1–1440 min). A value that has not been refreshed within it is **stale**, like a wireless sensor that went silent: it is no longer used as a source and shows as stale. A dropped VPN, broker or server therefore never freezes an old value as current.

## Use case

A second station of your own, 200 km away and far too far for LoRa, connected over a VPN: its node publishes `<prefix>/data` to your broker (or its `/api/data` is reachable). On the home node, network sensor 1 = MQTT, format *Universal Weather Node*, topic `rannungen/data` — and the remote station shows on the home dashboard with its own name, history and Home Assistant device.

**A sensor at the end of the world:** a node on a pasture, a mountain hut or a model airfield — no Wi-Fi, no internet — sends its sensor over LoRaWAN to The Things Network; the node at home gets the uplinks live from TTN and passes them on, e.g. as a virtual WH65 to the Ecowitt console in the living room. Free TTN account, no server of your own, no port forwarding: see [The Things Network](#the-things-network-ttn).

![A sensor at the end of the world: LoRaWAN, The Things Network, network sensor, virtual sensor](../pictures/ttn-usecase.png)

Other examples: a Zigbee or ESPHome sensor that already publishes to your broker, a sensor of a home automation system with a REST API, a public weather API for comparison.

## Settings

Up to **4** network sensors. Per sensor:

| Setting | Meaning |
|---|---|
| Source | off / **MQTT** / **REST (HTTP GET)** |
| Format | **JSON, a key per value** · **Plain number, a topic per value** (MQTT only) · **Universal Weather Node** (preset) · **Universal Weather Node via TTN** (REST only, see [below](#the-things-network-ttn)) |
| Cluster, Application ID, Device ID, API key | Only for *via TTN* (they replace *Topic / URL* and the keys): see [The Things Network](#the-things-network-ttn) |
| Topic / URL | MQTT: the exact topic (no `+` / `#`). Plain numbers: the part in front of each value's topic (may be empty). REST: an `http://` or `https://` URL |
| Fresh for (min) | 1–1440, default 10: longer than the send / poll interval of the source |
| Poll every (s) | REST only, 30–3600, default 60 |
| Temperature, humidity, pressure, wind speed, gust, wind direction, rain (running total), UV index, illuminance | JSON: the key, a dotted path for nested keys (`temp`, `main.temperature`, `list.0.main.temp` — a number indexes an array). Plain numbers: the rest of the topic (no `+` / `#`). Empty = not taken. Not shown for the preset |

The ID is fixed per slot: **E1000001 … E1000004**. Switching a slot on makes it a **★ sensor** at once (value sources, custom ID, Home Assistant device, *only my sensors*); give it a display name and custom ID in the sensor table as usual. Settings backup: like every setting — a token in a REST URL goes into the backup too.

**Units:** °C, %, hPa (station pressure), m/s, ° and mm. **Rain is a running total** (like a rain gauge's counter); the node counts the increase, a smaller total counts as a restart of the counter. The *Universal Weather Node* preset reads the other node's unit fields and converts imperial, km/h and inHg itself.

**Wind** needs the mean speed. Plain topics (one value per message): a gust or direction is kept for the next speed value. JSON, REST and the preset: each message stands alone — a message without a gust has the gust = mean speed, one without a direction has 0°; nothing is carried over from an earlier message.

**Time stamp:** the time the message or reply arrived. A **retained** MQTT message counts as received when the node subscribes (after every reconnect) — publish without retain, or the value looks fresh for one freshness window after a reconnect.

## MQTT

- Needs the **MQTT output** to be on (*Settings → Outputs → MQTT*): the node subscribes on the same broker. The status page says so when it is off.
- **JSON:** one topic, the values as keys of one JSON object. Only the mapped keys are kept while parsing, so a large message costs little memory; messages up to 8 KB (the buffer grows to that while an MQTT network sensor is on; it is taken from the PSRAM).
- **Plain number:** one topic per value, the payload just a number (`21.4`). Topic = *Topic / URL* + the value's key, e.g. prefix `esphome/garden/` + `temperature/state`.
- **Universal Weather Node:** the `<prefix>/data` topic of another node of this firmware. Taken: `temp`, `humidityPct`, `pressureAbs` (station pressure of the other station), `windSpeed`, `windGust`, `windDirDeg`, `rainSinceStart`, `uvIndex`, `lightLux` with `tempUnit`, `windUnit`, `rainUnit`, `pressureUnit`. That node's MQTT interval (*Settings → Outputs*, default = the LoRaWAN interval, 5 min) must be shorter than the freshness window.

## REST

- The node fetches the URL every *Poll every* seconds (first right after switching on) in its upload task — never in the measurement loop — with the same HTTP client and limits as the weather-network uploads (connect and reply time-outs of a few seconds). `https://` is encrypted but not verified (like the uploads) and starts only with enough free memory (it waits otherwise).
- The reply must be **HTTP 200** with a JSON body; it is parsed while it streams in, kept to the mapped keys. A non-200 reply, invalid JSON or a reply without any mapped value is counted as failed and shown on the status page (`HTTP 404`, *no valid JSON*, *no mapped value*); the values stay as they were and go stale after the freshness window.
- **Universal Weather Node:** `http://<other node>/api/data` (no login needed; firmware 2.x and 4.x).
- The URL is not written to the log; the status page shows only its host.

## The Things Network (TTN)

**What it is for:** a node far away on **LoRaWAN**, shown at home. The remote node sends its measurements as LoRaWAN uplinks to The Things Network (TTN, [LoRaWAN](lorawan.md#the-things-network-ttn)); this node gets the newest uplink of that device from TTN's **MQTT server** (live) and its **Storage Integration** (polled) and shows it as a network sensor — with the remote node's own name, history, value sources and Home Assistant device. Because it is an ordinary sensor, it can be passed on, e.g. through [virtual sensors](virtual-sensors.md) to an Ecowitt console. The uplinks are decoded by TTN with this firmware's [decoder](../chirpstack/decoder.js) as the application's uplink payload formatter, so no key mapping is needed.

**Set up (TTN console):**

1. In the application, activate *Integrations → Storage Integration* (*Message storage*). The Things Stack Sandbox (the free community network) keeps the uplinks for **24 h** at no charge.
2. *API keys → Add API key* with **only** the right *Read application traffic (uplink and downlink)*.
3. Use the logic of [`chirpstack/decoder.js`](../chirpstack/decoder.js) as the application's (or the device's) uplink *Payload formatter* (as in [LoRaWAN → TTN](lorawan.md#the-things-network-ttn)): this node reads its field names (`bme280_temperature_c`, `wind_speed_avg`, `status.temperature_unit` …) from `decoded_payload`.

**On this node:** source *REST*, format *Universal Weather Node via TTN*, then the cluster (**eu1**, nam1 or au1 → `<cluster>.cloud.thethings.network`), the *Application ID*, the *Device ID* (TTN IDs: lowercase letters, digits and `-`, up to 36 characters) and the *API key* (`NNSXS…`, about 98 characters). *Test connection* makes one request with the form's values (nothing is saved) and shows the last uplink with its age, the gateways with RSSI and SNR, the values it would take, or what is wrong: *API key invalid or without the right*, *application / device unknown or Storage Integration not activated*, *no uplink stored in the last 24 h*, *TLS certificate check failed (clock?)*.

- **Live (MQTT):** *on by default* for a new TTN slot. The node keeps one MQTT connection to TTN's server (`<cluster>.cloud.thethings.network`, port **8883, TLS verified** against the same ISRG Root X1; user `<application-id>@ttn`, password = the API key, topic `v3/<application-id>@ttn/devices/<device-id>/up`, only uplinks). A new uplink arrives **within seconds** instead of up to a minute or two. While MQTT is up the Storage Integration is **not** polled; it is polled once after every (re)connect (the newest uplink missed while down) and at the *Poll every* interval while MQTT is down, so the storage still fills in after a disconnect. The same rules apply to both paths: only an uplink newer than the last one is taken (the same or an older one is ignored). Cost: one permanent TLS connection, about **10 KB PSRAM** plus an 8 KB message buffer (PSRAM) and under 1 KB internal RAM per live slot; it runs in the upload task, never in the loop task, so radio reception does not wait for it. Reconnects wait 10 s, 30 s, 60 s, then 5 min; the key needs only *Read application traffic*. The status page shows *MQTT live since …, last message …, n reconnect(s)*, or *REST (MQTT reconnecting)* with the reason (*API key invalid or without "Read application traffic"*, *not authorized*, TLS certificate, no connection, …). *Test connection* still tests the REST (storage) side only. Switch *Live* off for the former REST-only behaviour.
- **Poll every:** 60–300 s is plenty (the remote node sends every few minutes); there is no use in polling faster than it sends. **Fresh for** must be longer than its send interval plus the delay below.
- **Delay and age:** TTN writes the storage in batches, so an uplink arrives here some tens of seconds after it was received by the gateway. The node asks only for uplinks newer than the last one (`after=` its `received_at`) and takes the uplink's own time: the sensor list and the dashboard show its **true age**, and a value goes stale at the right moment. An empty reply or the same uplink again is *nothing new* — the value is not refreshed and goes stale after the freshness window like a silent radio sensor. After a restart the newest stored uplink is fetched; if it is older than the freshness window it counts as stale at once (status: *newest uplink older than the freshness window*).
- **Values:** temperature, humidity, **station** pressure, wind speed, gust, direction, rain (running total since the start of the remote node), UV index and illuminance, converted to metric from the decoder's `status.*_unit`. A value the remote node left out of an uplink (the node drops field groups at low LoRaWAN data rates) is not taken; the other values stay as they were. The battery flag `wireless_battery_low` of the remote node's wireless sensors becomes this sensor's battery status (a *battery low* alarm rule works on it); the LiPo voltage is not judged.
- **Signal:** the sensor list shows the best gateway's RSSI of the last uplink (the sensor's *dBm*); the status page also shows the number of gateways and the SNR, and the Home Assistant device has a *Signal Strength* entity.
- **Security:** the request carries your API key, so **TLS is verified** here — unlike other `https://` network sensors — against the built-in ISRG Root X1 certificate (Let's Encrypt, which TTN uses; valid until 2035). That needs a **synchronised clock**: until it is set, the slot waits (status *waiting …*). The key is a write-only secret like the MQTT password: never shown again, never logged, in the settings backup only if you tick *with secrets*; an empty key field keeps the stored one.

**Range test of your own node:** a node whose own LoRaWAN uplinks go to TTN can point a TTN network sensor at **its own device**: the status page then shows the gateways, RSSI and SNR of its own uplinks. Give that slot no value source — it is only meant for the signal; its values are the node's own and would only come back delayed.

## Status and API

The status page lists each network sensor under *Wireless sensors*: source, topic (or the host of the URL; TTN: cluster / application / device), messages received and the last one, the last error (TTN also gateways, RSSI and SNR). Its values appear in the sensor list with their age (no signal strength; a TTN sensor shows the RSSI of its last uplink).

In `/api/data` → `rfSensors[]` a network sensor has `"protocol": "MQTT"`, `"REST"` or `"TTN"`, `id` `E100000n`, `rssi` 0 (TTN: the best gateway's RSSI) and `batteryOk` true (TTN: from `wireless_battery_low`); a value older than the freshness window is listed in `stale`. Its Home Assistant device has no *Signal Strength*, *Battery* or *Reception* entity (a network sensor reports none of them; TTN has *Signal Strength*). With 868 MHz reception switched off, network sensors alone keep the sensor table (and its outputs) in use.
