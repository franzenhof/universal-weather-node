# Building Your Own Display or App (HTTP API)

The JSON API for third-party displays, dashboards and apps: endpoints, units, optional fields, polling, history, CORS, discovery and the stability promise.

[← back to README](../README.md)

The node deliberately has no big display of its own. Instead it offers a small, stable, documented HTTP API in your LAN — build the display you want (an e-paper frame, a wall tablet, a phone widget, a Grafana-free kiosk page) against it.

| You need | Where |
|----------|-------|
| The machine-readable contract | [`openapi.yaml`](api/openapi.yaml) (OpenAPI 3.1) and the JSON Schemas [`data`](api/schemas/data.schema.json), [`history`](api/schemas/history.schema.json), [`info`](api/schemas/info.schema.json) |
| Real responses to develop against | [`docs/api/examples/`](api/examples/) — five setups, see [Example Responses](#example-responses) |
| A node on your desk without hardware | the [mock server](../tools/api-mock/README.md) |
| A template to start from | [`examples/simple-display/index.html`](../examples/simple-display/index.html) — one dependency-free HTML file |

**Viewing the OpenAPI file:** open it in the [Swagger Editor](https://editor.swagger.io) (File → Import), or run a viewer locally from the repository root so the relative schema references resolve, e.g. `npx @redocly/cli preview-docs docs/api/openapi.yaml` (Redoc) or `docker run -p 8081:8080 -e SWAGGER_JSON=/api/openapi.yaml -v "$PWD/docs/api:/api" swaggerapi/swagger-ui` (Swagger UI on port 8081).

## Quick Start

With Wi-Fi and the web API enabled (the default) the node answers on port 80 of its IP address — or by name, see [Discovery](#discovery-mdns):

```bash
curl http://garden.local/api/info      # what this node is and what it measures (read once)
curl http://garden.local/api/data      # the current values (changes once per measurement cycle)
curl "http://garden.local/api/history?range=24h"   # charts: 5-min buckets; 7d: 1 h; 30d: 2 h; 1y: days
```

Or without hardware: `python3 tools/api-mock/mock_server.py` and use `http://localhost:8080`.

With the optional [HTTPS](settings.md#https) on, the same API also answers on `https://` (port 443, the admin's certificate or the node's generated self-signed one — `curl --cacert ca.crt https://garden.local/api/data`; the generated one is at `GET /api/https/certificate`). Port 80 keeps answering the API unless the admin chose *HTTPS only*: then every plain request gets a `307` to `https://` (follow it: `curl -L`; *redirects browser pages* sends only browser page loads there). `/api/info` → `outputs.https` says whether HTTPS runs, `outputs.httpsCertificate` with which certificate.

A minimal JavaScript client:

```js
const node = 'http://garden.local';
const info = await (await fetch(node + '/api/info')).json();
if (info.apiVersion !== 1) console.warn('unknown API version', info.apiVersion);
const d = await (await fetch(node + '/api/data')).json();
if ('temp' in d) show('Temperature', d.temp.toFixed(1) + ' °' + d.tempUnit);
if ('windSpeed' in d) show('Wind', d.windSpeed.toFixed(1) + ' ' + d.windUnit + ' ' + (d.windDirText || ''));
```

## Endpoints

| Endpoint | Auth | CORS | Content |
|----------|------|------|---------|
| `GET /api/info` | – | `*` | Device description: name, host name, firmware, board, units, outputs, available value groups, sources, cycle length, history ranges ([schema](api/schemas/info.schema.json)) |
| `GET /api/health` | – | `*` | **Health check** for simple monitors: `200` with `status` `UP` or `DEGRADED`, `503` with `DOWN` — see [Monitoring](#monitoring) |
| `GET /api/data` | – | `*` | Current measurement — the same JSON as the MQTT data topic ([schema](api/schemas/data.schema.json)) |
| `GET /api/history?range=24h` (or `7d`, `30d`, `1y`; optional `end`, `res`) | – | `*` | Bucketed history for charts, up to 2 years ([schema](api/schemas/history.schema.json)) |
| `GET /api/events` | – | `*` | **Live push** (Server-Sent Events, use `EventSource`): the `/api/data` JSON as a `data:` line whenever a wireless packet arrived or a cycle ended, at most every 2 s; `event: ping` after 20 s without data; `retry: 5000`. At most 3 subscribers, a 4th gets `503` + `Retry-After` — poll `/api/data` then |
| `GET /metrics` | – | `*` | **Prometheus** text format (v0.0.4), fixed SI units whatever the display units: one metric family per quantity and unit, `uwn_<quantity>_<unit>{sensor="<custom ID or station>",value="<key>",source="station\|radio\|network\|computed\|board"[,view="<view>"]}` (`uwn_temperature_celsius`, `uwn_pressure_hpa`, `uwn_wind_speed_mps`, `uwn_precipitation_mm`; counters end in `_total`), the values being the ones selected for `/metrics` (*Settings → Outputs*; today's gauges are the preset), the status of every wireless sensor (`uwn_rf_up`, `uwn_rf_age_seconds`, `uwn_rf_rssi_dbm`, `uwn_rf_packets_total`, `uwn_rf_battery_ok`, `uwn_rf_battery_level`, `uwn_rf_heat_count` and `uwn_rf_leak` where the sensor has them; labels `sensor`, `radio_id`, `model`, `name`, `channel`; `uwn_rf_up 0` for a silent sensor) and system values (`uwn_build_info`, uptime, heap, Wi-Fi RSSI). A station or sensor rain total is a running total (`uwn_precipitation_mm{value="rain"}`, a sensor's `uwn_precipitation_mm_total{value="rain"}`): use `increase()` (in VictoriaMetrics `increase_prometheus()` for windows that reach back to the first scrape — its `increase()` counts the starting value as an increase there). Scrape with Prometheus, VictoriaMetrics, Grafana Alloy or Telegraf; the node opens no connection of its own ([OpenAPI](api/openapi.yaml)). The *push* alternative is [InfluxDB / VictoriaMetrics](settings.md#settings-reference) |
| `GET /api/alarms` | – | `*` | [Alarm rules](alarms.md) with thresholds, channels (configured yes / no only) and state ([schema](api/schemas/alarms.schema.json)) |
| `GET /api/records` | – | `*` | [Records](values.md#records): min / max with time of today, yesterday, month, year, all time ([schema](api/schemas/records.schema.json)) |
| `GET /api/dashboard` | – | `*` | The dashboard's charts: `charts[]` with their `curves[]` (`ref`, `color`, `axis`, `unit`, `name`), as configured for the web dashboard; plus `luxPerWm2` when the sunshine light factor is set |
| `GET /api/views?v=<ref>[,<ref>…]` | – | `*` | The [views](values.md#views-in-the-outputs) of up to 8 values: `<custom ID>.<key>`, `@<internal ID>.<key>` or `station.<key>`, each with or without a view part (`station.hum.max_today` lists the views of `station.hum`); every view the value's kind offers with its number in the metric base units and its source (`cheap`, `window`, `history`, `counter`), or the reason there is none (`needs_window`, `clock`, `no_value`, `not_available`); an unknown name gives `error` |
| `GET /api/weewx`, `GET /api/weewx/records?since=<unix s>&limit=<n>`, `GET /api/weewx/live` | – | `*` | **[WeeWX](#weewx)** archive records (backfill, paged) and live push (Server-Sent Events `loop` / `archive`) for a WeeWX 5 driver ([schema](api/schemas/weewx.schema.json)); `409` while the WeeWX output is off |
| `OPTIONS` on the endpoints above | – | `*` | CORS preflight (204) |
| `/api/settings`, `/api/settings/backup`, `/api/settings/restore`, `/api/display/preview`, `/api/display/saver`, `/api/placeholders`, `/api/alarms/save`, `/api/alarms/test`, `/api/net/test`, `/api/link/repair`, `/api/log`, `/api/log/raw`, `/api/log/clear`, `/api/i2c/diag`, `/api/rf/trace`, `/api/rf/probe`, `/api/rf/spectrum`, `/api/rf/iq`, `/api/rf/iq/file`, `/spectrum`, `/api/davis/log` | Digest (`admin`) | none | Settings, log, [radio trace](wireless-sensors.md#capturing-a-radio-trace-for-us), [frequency probe](wireless-sensors.md#frequency-probe), [spectrum](wireless-sensors.md#spectrum-band-overview) and [raw I/Q capture](wireless-sensors.md#raw-iq-capture) for the owner — not for third-party UIs; POSTs are same-origin only |
| `POST /api/history/remove` (`value`, `from`, `to`) | Digest (`admin`) | none | Remove wrong values from the history: `value` = a reference of a recorded value (`station.temp`, `@<internal ID>.<key>`) or an old name (`temp`, `hum`, `press`, `wind`, `uv`, `battery`, `ds1`–`ds3`); `from` / `to` = unix seconds (`from` < `to`, `to` at most 5 min ahead, at most 2 years apart). The value becomes "no value" in all three tiers over that range, coarser buckets and the [records](values.md#records) are rebuilt from what remains. Answers `{"ok":true,"changed":n}` (entries changed) or `400` with `{"ok":false,"error":"no clock" / "bad range" / "unknown value"}`. Same-origin only; `station.rain` cannot be removed. The dashboard's *Remove wrong values* button ([how](web-dashboard.md#removing-wrong-values)) |
| `/`, `/status`, `/help`, `/help.md` | – | none | The node's own pages |
| `POST /api/time` (`ms` = Unix ms) | – | none | The dashboard's browser time for a node without internet: taken (time source `phone`) over the [own access point](airfield.md) or while the node has no fresh time; answers `result` = `set`, `confirmed`, `blocked` or `refused` and the `clockSource` (400 with `invalid`) |

All JSON is UTF-8 `application/json`, sent with chunked transfer encoding and `Cache-Control: no-store`. A JSON allocation failure (very low memory) answers `500` with a plain-text message — retry later. Unknown paths answer `404` — except for devices on the node's [own access point](airfield.md): there a foreign host name or a phone's connectivity check (`/generate_204`, `/hotspot-detect.html`, …) answers `302` to `http://192.168.4.1/` (the station LAN never sees that). `/api/info` → `outputs.accessPoint` (`off` / `fallback` / `always`), `accessPointActive`, `accessPointClients`. Details of every status code: [`openapi.yaml`](api/openapi.yaml).

### Scraping and pushing: examples

Prometheus (`prometheus.yml`) — the node answers `/metrics` without a login:

```yaml
scrape_configs:
  - job_name: uwn
    scrape_interval: 60s
    static_configs:
      - targets: ['192.168.1.50']        # the node's address (port 80); name it in `labels` if you scrape several
        labels: { station: garden }
```

VictoriaMetrics' `vmagent` takes the same `scrape_configs`. The **push** to InfluxDB / VictoriaMetrics (*Settings → Outputs → InfluxDB*) takes a write URL:

| Database | Write URL | Authorization |
|----------|-----------|---------------|
| InfluxDB 1.x | `http://192.168.1.60:8086/write?db=weather` | empty, or `Basic <base64 user:password>` |
| InfluxDB 2.x | `http://192.168.1.60:8086/api/v2/write?org=home&bucket=weather` | the API token (a bare token gets `Token ` in front) |
| VictoriaMetrics | `http://192.168.1.60:8428/write` | empty |

A wrong token shows as *login refused* in the status and as *login rejected, check the token* in the log; the pushes wait in the backlog until it is fixed.

### Monitoring

`GET /api/health` answers in a few milliseconds with a small JSON for Uptime Kuma, Home Assistant's HTTP check, Nagios or `curl` in a cron job — most of them only look at the HTTP status: `200` = `UP` or `DEGRADED`, `503` = `DOWN`. No login.

```json
{"apiVersion":1,"status":"DEGRADED","uptimeSec":86400,"version":"4.2.4",
 "checks":{"measurement":{"status":"UP","ageSec":12},"clock":{"status":"UP"},
  "memory":{"status":"UP","heapFree":108000,"largestBlock":65000},
  "outputs":{"status":"DEGRADED","failing":["mqtt","wunderground"]},
  "sensors":{"status":"UP","stale":0}}}
```

| Check | DOWN | DEGRADED |
|-------|------|----------|
| `measurement` | no measurement cycle for longer than 10 min or 3 cycles, whichever is longer (`ageSec` = since the last one) | – |
| `clock` | no valid time 5 min after the start (HTTPS uploads need it) | – |
| `memory` | too little free internal RAM for an HTTPS request (the same limit the uploads use) | less than twice that |
| `outputs` | – | an enabled output failed 3 times in a row; `failing` lists them by their `/api/info` `outputs.status` names |
| `sensors` | – | `stale` ★ wireless or network sensors that delivered since the start are silent now |

`status` is the worst of the checks. A failing upload or a silent sensor never gives `503`, so a monitor that alerts on the status code only wakes you for a node that stopped measuring, has no clock or runs out of memory. Check it with `curl`, which fails on `503`:

```sh
curl -fsS http://garden.local/api/health >/dev/null || echo "weather node DOWN"
```

In Uptime Kuma: monitor type *HTTP(s)* on `http://<node>/api/health` alerts on `DOWN`; type *HTTP(s) - Json Query* with the query `status` and the expected value `UP` also on `DEGRADED`.

## Example Responses

Generated by the real firmware serializers from deterministic test fixtures (so they are always exactly what the firmware emits — see [Contract Test](#contract-test)). Each folder holds `info.json`, `data.json`, `history-24h.json`, `history-7d.json`, `history-30d.json`, `history-1y.json`, `records.json` and `alarms.json`:

| Folder | Setup |
|--------|-------|
| [`bresser-7in1-bme280`](api/examples/bresser-7in1-bme280/) | Minimal wireless build: Heltec V4, BME280 on four wires, Bresser 7-in-1 (wind, rain, UV, light from the sensor), MQTT and two weather networks on |
| [`ecowitt-ws90-wh31-wh51-wh57`](api/examples/ecowitt-ws90-wh31-wh51-wh57/) | Ecowitt / Froggit WS90 array plus WH31 (lost: `stale`), WH51 soil moisture (battery low), WH57 lightning, a WH46 air quality, WH55 leak, WH52, WN35 and WH41, a WN34 temperature probe and a second WH31 (reported, not value sources); with ★ sensors (their order numbers the sensors): the indoor **WN32P** is sensor 3 and — without a BME280 — the **pressure source** (`sources.pressure`, `pressureAbs` / `pressureQnh` reduced with the altitude, 3-h trend), but never the temperature source; wind in km/h |
| [`pcb-v2-full`](api/examples/pcb-v2-full/) | V4 Full fully equipped: Davis wind + rain, BME280, 3 DS18B20 (one unplugged → `null`), LiPo, calibrated UV, second anemometer with vane, heater/fan, Victron MPPT; LoRaWAN + MQTT |
| [`pcb-v2-imperial`](api/examples/pcb-v2-imperial/) | Imperial units, V4 Full with AUX analog + pulse counter, heater held off by the battery lockout, debug mode, firmware update available, unnamed node |
| [`heltec-v4-wireless`](api/examples/heltec-v4-wireless/) | Heltec V4 40 minutes after power-on: Bresser 5-in-1 and a TFA IT+ sensor, clock not yet synced — so **no** daily rain totals and no trends yet |

The `pcb-v2-*` folders keep their names; they show a **V4 Full** (`pcbRev` 20). A **V4 Light** reports `pcbRev` 21 (no I/O block fields), a Heltec V4 without PCB `pcbRev` 0. `/api/info` → `hardware.bme280Pins` = the air sensors' I²C pins (old name; `[47, 48]` without PCB, `[41, 42]` on a PCB or for old wiring, then `bme280OldPins: true`); `hardware.airSensors` = the chips found, e.g. `[{"chip": "SHT4x", "address": 68, "use": ["temperature", "humidity"]}, {"chip": "BMP390", "address": 119, "use": ["pressure"]}]` (an unused spare has an empty `use`; a light sensor has `use: ["illuminance"]`); `status.bme280Present` (old name) = any air sensor found; `hardware.gnss` only while a [GNSS module](settings.md#gnss-module) is switched on: `seen`, `baud`, `fix`, `fixQuality`, `satellites`, `hdop`, `lat` / `lon` (only for a request with a valid admin login — the station position is private; without one both fields are left out), `altitudeM`, `pps`, `timeAgeSec` / `timePps` (when the clock last took the GNSS time) and the three take-over settings.

## Fields, Units and Numbers

The schemas document every field with its type, range, unit and when it is present. The essentials:

**Absent means "not available" — never guess.** A value appears only while its sensor or function delivers it: no pressure source (no BME280, no wireless barometer) → no `pressureQnh`; clock not synced yet → no `rainToday`; less than about 3 h of uptime → no `pressureTrend3h`. Never treat a missing field as 0 and never keep showing the last value as if it were current — show "–" instead. `null` occurs only inside arrays (`ds18b20` slots, history buckets) and for `batteryVolt` on a failed reading.

**Units come from the data, not from assumptions.** Every value has either a fixed unit (documented as `x-unit`) or a sibling unit field (`x-unit-field`): `temp` + `tempUnit`, `windSpeed` + `windUnit`, `rain` + `rainUnit` … The unit fields exist only together with their values; `/api/info` → `units` lists all units unconditionally (use it e.g. for `rfSensors[].temp` when the node has no temperature source).

| Quantity | Metric | Imperial | Fields |
|----------|--------|----------|--------|
| Temperature | `C` | `F` | `temp`, `dewPoint`, `feelsLike`, `ds18b20[]`, `cpuTemp`, `rfSensors[].temp` |
| Temperature change | K | °F | `tempTrend1h` |
| Pressure | `hPa` | `inHg` | `pressureAbs`, `pressureQnh`, `pressureTrend3h` |
| Wind speed | `m/s` or `km/h` (setting) | `mph` | `windSpeed`, `windGust`, `wind2.*`, `rfSensors[].wind*` |
| Rain amount | `mm` | `in` | `rain`, `rainSinceStart`, `rain1h` … `rainYear`, `et0Today` (unit field `et0Unit`), history `rainMm` (in `in` when imperial, despite the name) |
| Rain rate | `mm/h` | `in/h` | `rainRate`, `et0Rate` (unit field `et0RateUnit`) |
| Cloud base | `m` | `ft` | `cloudBase` |
| Fixed | % · deg · lx · V · A · W · kWh · kPa · g/m³ · s · min · dBm | same | `humidityPct`, `windDirDeg`, `lightLux`, `batteryVolt`, `victron.*`, `vpd`, `absHumidity`, … |

The unit system is a device setting; if your UI has its own preference, convert from whatever the node sends (the built-in dashboard does the same).

**Numbers** are JSON numbers with up to about 7 significant digits (32-bit floats). Most are **not rounded** (`"windSpeed": 4.25097`) — round for display: one decimal for temperature, wind, rain (two for inches), humidity as integer, pressure one decimal in hPa / two in inHg. Pre-rounded: `dewPoint`, `feelsLike`, `tempTrend1h` (0.1), `vpd`, `pressureTrend3h` (0.01), `cloudBase`, `sunshine*Min`, `rfSensors[].lightLux` (integers). History values are stored compactly (wind/rain rate 0.01, temperature 0.1 °C, humidity 0.5 %, pressure 0.1 hPa) and converted on output.

**Text values are machine keys** in English (`windDirText` `"SW"`, `pressureTendency` `"falling slowly"`, `weatherTrend` `"improving"`, `resetReason`, `heater.mode`): translate them in your UI; the full lists are the `enum`s in the schema.

**Light and solar radiation:** `lightLux` is the light source's illuminance, `solarWm2` the station's solar radiation (W/m², integer). A value computed from the other with *lx per W/m²* (*Settings → Station*, below the light source; default 126.7) carries its origin: `solarWm2From: "lux"` (a lux sensor: illuminance / factor), `lightLuxFrom: "solar"` (a Davis solar sensor: W/m² × factor). Without these fields the value is measured.

**Timestamps:** `/api/data` holds the values of the last *completed* cycle and has no timestamp of its own — the cycle ended about `measurement.cycleSec − nextCycleInSec` seconds ago (MQTT: at publish time). The only absolute time is `lastRain` (ISO 8601, UTC). History uses relative `ageSec`, so it does not depend on the node's clock (while the clock is synced the response also carries `nowEpoch`, the node's time when it was built: point i = `nowEpoch − ageSec[i]`). "Today" (`rainToday`, `sunshineTodayMin`) follows the device time zone (`/api/info` → `measurement.timeZone`) and exists only once the clock was synced (`measurement.clockSynced`). Where the time comes from: `measurement.clockSource` (`gnss`, `ntp`, `dcf77`, `phone`, `lorawan`, `none`), `clockSourceAgeSec` and `clockSourceFresh` (false = the clock runs on its own since that source went stale), `loraTimeReqInSec` = next LoRaWAN DeviceTimeReq (only while LoRaWAN is joined and no better source is fresh) — see [LoRaWAN → Time](lorawan.md#time-sources-and-network-time-devicetimereq). A better source can step the clock back; history does not jump back with it (a bucket simply lasts a little longer), and "today" and the records stay on the current day when the step crosses midnight by up to one day — a step back of more than a day counts as a new day.

**Wireless sensors:** `rfSensors[]` lists every received sensor (up to 64) with its *own* readings and its number `slot` (1–64: the ★ *Mine* sensors first in their order, then the others in reception order — `mine` tells which; hidden sensors never appear; the value-source choice *Wireless n* is this number, and *Auto* without ★ sensors looks only at 1–4); the same object is published per sensor on the MQTT topic `<prefix>/rf/<custom ID>` (a sensor that is only received: `<prefix>/rf/rf<radio ID>`). `id` is the **radio ID**, which most sensors change with a battery change; a ★ sensor also has `customId` (its **custom ID**, stays across a battery change — use it to follow a sensor), `internalId` (internal ID, never changes) and `displayName` (see [Wireless sensors](wireless-sensors.md#mine-received-hidden)). `/metrics` labels (`sensor`, `radio_id`, `model`, `name`, `channel`) and the InfluxDB tags of `<measurement>_rf` (`sensor`, `radio_id`, `host`, `model`, `name` if set, `channel`) use the same value — **`sensor` = the custom ID** (a sensor that is only received: `rf<radio ID>`, e.g. `rf17000023`); group by `sensor`, not by `name` (the display name) (a renamed sensor starts a new series under `name`). `type` 3 covers the Bresser pool thermometer and the Fine Offset WN34 / WN38 probes — use `model` to tell them apart; the top-level values come from the sensor selected per group in `sources` (`"board"`, `"radio:<id>"` or `"none"`). For the main display use the top-level values; use `rfSensors[]` for extra tiles (a WH31 in the greenhouse, soil moisture). Fine Offset sensors add per-sensor values outside the value groups: `pm25`, `pm10` (+ `pm10Estimated`), `pm1`, `pm4` (µg/m³), `co2Ppm`, `externalPower`, `leak` / `leakHighSensitivity` / `leakRaw` (WH55), `leafWetnessPct` (WN35), `conductivityUsCm` (WH52) and `pressure` (WN32P, station pressure in `pressureUnit` of `/api/info` — not `pressureQnh`); they have no `stale` group, use `ageSec`. A value group listed in `stale` has not been received for 5 minutes (a network sensor: its freshness window). **Network sensors** ([docs](network-sensors.md)) are in `rfSensors[]` too: `protocol` `"MQTT"` or `"REST"`, `id` `E1000001`–`E1000004`, `rssi` 0. See [Station values](wireless-sensors.md#station-values).

**Recorded values:** the history of any value is in `/api/history` `values[]`; there is no `series[]` any more (4.0.x); a value of a sensor is in `/api/data` under its sensor.

## Polling

The node is a microcontroller that serves one request at a time — be gentle:

1. Read `/api/info` once at start (again if `device.uptimeSec` went down: the node restarted; the history is restored once its clock is synced, see below).
2. Read `/api/data`; schedule the next read for `nextCycleInSec + 2` seconds (at least 5 s, at most `measurement.cycleSec`). `/api/data` does not change in between — faster polling only costs the node time.
3. Read `/api/history` after each new `/api/data` at most, typically every 5 min (`range=24h`), hourly (`7d`, `30d`) or a few times a day (`1y`) — the 24h document is about 20 KB, 30d about the same; past windows (`end`) do not change, fetch them once.
4. On a network error, back off (e.g. 10 s, 30 s, 60 s) and keep showing the last values marked as old.

A handful of clients polling like this is no burden for the node; a client hammering `/api/history` every second is.

## History Ranges and Buckets

`/api/history` returns `values[]`, one object per recorded value (`ref`, `name`, `sensor`, `quantity`, `unit`, `decimals`, `kind`, `agg`, `zero`, arrays `v`, and `min` / `max` for a value with a band); select with `v=<ref>,<ref>` (default all). `format=1` gives the flat 4.0.x fields (`temp`, `hum`, `windGust` …) while the migration exists. The charts' composition is `/api/dashboard` (`charts[].curves[]` with `ref`, `color`, `axis`, `unit`, `name`, `bars`, `band`). Element `i` of every `v` / `min` / `max` array belongs to `ageSec[i]`, the age of the end of point `i` at the time of the response — point `i` happened at *your request time − ageSec[i]*. The last element with `ageSec` 0 is the still-open bucket: a live preview of the current window (only when the window ends now). The response also names the `range`, the tier it came from (`res`) and the length of one point (`bucketSec`).

The node keeps three tiers: **5-min buckets for 24 h**, **hourly buckets for 35 days** and **local calendar days for 2 years**.

| `range` | Tier (`res`) | Point (`bucketSec`) | Points | Aggregation per point |
|---------|--------------|---------------------|--------|------------------------|
| `24h` (default) | `5m` | 5 min (300) | up to 288 + the open one | per value its `agg` (default mean; gust maximum; rain sum; wind direction the vector mean); a value with a band also has `min` / `max` (lowest / highest cycle value) |
| `7d` | `1h` | 1 h (3600) | up to 168 + the open one | same |
| `30d` | `1h` | 2 h (7200): two hourly buckets merged | up to 360 + the open one | same (means of the bucket means) |
| `1y` | `1d` | 1 day (86400; 23 / 25 h at the DST changes) | up to 365 + the open day | same; a day's mean is the mean of its hourly means, the min / max fields its extremes (from the hourly min / max), a sum its total |

**Earlier windows and period compare.** `end=<unix seconds>` ends the window there instead of now: the points whose bucket ends in (end − range, end], without the open one. "This week vs last week" = `range=7d` and `range=7d&end=<now − 604800>`; "this year vs last year" = `range=1y` and `range=1y&end=<now − 1 year>`. Without `res`, the finest tier that reaches back to end − range serves the request (5 min: 24 h, hourly: 35 days, daily: 2 years — `/api/info` `history.tiers`), so e.g. `range=24h&end=<now − 1 day>` comes from the hourly tier and `range=30d&end=<now − 30 days>` from the daily one. To compare like with like, pass the same `res` (`5m`, `1h`, `1d`) for both requests. `end` needs the node's clock (ignored while it is not synced). A malformed `end` or an unknown `res` gives HTTP 400; an unknown `range` is treated as `24h`. Ranges with more than 400 buckets are downsampled on the node (at most 400 points + the open one per series); merged points are aligned on the clock, so they stay put from poll to poll.

- `null` = no data in that bucket (sensor off or absent, node off, or no cycle ended in that window). Draw a gap, not a 0. All arrays and unit fields are always present, even when every value is `null` (empty arrays when the window holds no bucket at all).
- Buckets are fixed, back-to-back windows — on the wall clock (`:00`, `:05`, … UTC; full hours) once the node's clock is synced, on the uptime before that; days run from local midnight to midnight in the device time zone (`/api/info` → `measurement.timeZone`), so a day's `rainMm` and `tempMin` / `tempMax` match `rainToday` and the records. A measurement cycle counts in the bucket in which it **ends**. There is one point per window, so 288 points are exactly 24 h, and `ageSec` steps by `bucketSec` (one shorter step where the clock was first synced). With the default 30-s cycle a 5-min bucket holds 10 cycles, a 300-s cycle gives one per bucket; with cycles longer than the bucket (e.g. 600 s) the windows without a cycle are gaps (`null`), not filled in. The daily tier exists only with a synced clock.
- The history lives in RAM (PSRAM) and is kept across restarts: each tier is saved to flash (own `history` partition) every 30 min when it has changed, and before every planned restart or update; after the start it comes back as soon as the clock is synced (the time the node was off shows as gaps). A power cut loses at most the last 30 min of 5-min values; the current hour is rebuilt from the saved 5-min values and the current day from the saved hours. Long-term storage beyond 2 years is MQTT's / Grafana's job. `system.settingsStoreUsed` / `settingsStoreFree` in `/api/info` show the flash partition this uses (a tier is skipped when less than 16 KB would stay free).
- Every step — cycles into a bucket, hours into a day, buckets into a downsampled point — uses the value's `agg` (`mean`, `sum`, `min`, `max`); a counter (`kind: counter`, agg `sum`) is a total per point, add them up for the range.
- Rain totals: sum `station.rain` over the buckets you want. For "today" prefer `/api/data` `rainToday` (it survives restarts).

### Records

`GET /api/records` is separate from `/api/data` (which only carries today's `tempMinToday`, `tempMaxToday`, `gustMaxToday`) so the per-cycle data stays small. Per period (`today`, `yesterday`, `month`, `year`, `allTime`) an entry `{value, time}` for `tempMin/Max`, `humidityMin/Max`, `pressureMin/Max` (QNH), `gustMax`, `rainRateMax`, and `rainDayMax` `{value, date}` (month, year, all time); an entry appears once a value was recorded. Units as in `/api/data` (`tempUnit` …); `valid` is false before the first clock sync. `values` lists every other value with records (Settings → Values, column *Records*): `ref`, `name` (`wn38.temp`), `quantity`, `unit` (as configured; temperature `C` / `F`), `decimals` and per period `{min, max}` with `{value, time}`. Poll it rarely (every few minutes) — it changes at most once per cycle.

### WeeWX

For a [WeeWX](weewx.md) 5 driver: the node keeps its own archive records (*Settings → Outputs → WeeWX*: interval 1 / 5 / 10 / 15 min, RAM ring, optionally day files on flash) so WeeWX can fill a gap after an outage, and pushes live packets. Read-only, no login, CORS `*` like `/api/data`. While the output is off, `/api/weewx` says `{"enabled":false}` and the other two answer `409` with a plain message.

Values are **WeeWX columns** (the wview_extended names: `outTemp`, `outHumidity`, `barometer`, `pressure`, `windSpeed`, `windGust`, `windDir`, `rain`, `rainRate`, `radiation`, `UV`, `inTemp`, `extraTemp1`…, `soilTemp1`…, `soilMoist1`…, `leafWet1`…, `pm2_5`, `lightning_strike_count`, `lightning_distance`, and the sensor status `rxCheckPercent`, `txBatteryStatus`, `outTempBatteryStatus`, `windBatteryStatus`, `rainBatteryStatus`, `uvBatteryStatus`, `signal1`…, `batteryStatus1`…) in **METRICWX** units (`usUnits` 17: °C, %, hPa = mbar, m/s, mm, mm/h, W/m², km), with the resolution the record keeps (`decimals`). A column without a value is **absent**, never 0. `soilMoist*` and `leafWet*` are percent — WeeWX's own groups for them are centibar / count, so a driver maps them as it needs. The battery columns are `0` (OK) / `1` (low) with an empty `unit`, `rxCheckPercent` and `signal*` percent ([Sensor status](weewx.md#sensor-status)). The [free columns](weewx.md#free-columns) come under the names set on the node, in its metric unit with the decimals of their kind; in `fields` they carry `"free":true` and a `unit` only where the node's unit is the METRICWX unit of a WeeWX group (else `""`). A record the node stored before a free column got its current name or value goes out without that column.

`GET /api/weewx` — state and fields:

```json
{"enabled":true,"clockOk":true,"interval":5,"usUnits":17,"unitSystem":"METRICWX","persistent":true,
 "oldest":1765000000,"newest":1765530300,"ramRecords":288,"ramDays":7,"flashDays":14,"pageMax":500,
 "fields":[{"name":"outTemp","unit":"degree_C","rule":"mean","decimals":1},
           {"name":"windGust","unit":"meter_per_second","rule":"max","decimals":1},
           {"name":"rain","unit":"mm","rule":"sum","decimals":2},
           {"name":"co2","unit":"ppm","rule":"mean","decimals":0,"free":true}]}
```

`clockOk` false = no records are built (no valid time yet). `persistent` = the records are also on flash and survive a restart (`persistentFailed` = the checkbox is set but the flash could not be used). `oldest` / `newest` (absent while empty) span RAM and flash. `rule` says how a record is built from the measurement cycles of its interval: `mean`, `max` (gust), `min` (nearest strike), `vector` (direction), `sum` (the increases of a counter: rain, strikes; a counter that goes down is a sensor reset).

`GET /api/weewx/records?since=<unix s>&limit=<n>` — the backfill, one page:

```json
{"usUnits":17,"records":[
  {"dateTime":1765530300,"interval":5,"outTemp":-2.3,"outHumidity":91.0,"barometer":1013.2,"windSpeed":1.4,"windGust":3.1,"windDir":270,"rain":0.40},
  {"dateTime":1765530600,"interval":5,"outTemp":-2.4,"outHumidity":91.2,"barometer":1013.3,"windSpeed":0.9,"windGust":2.2,"windDir":265,"rain":0.00}
 ],"more":true,"next":1765530600}
```

Records with `dateTime > since` (exclusive; default 0 = from the oldest), oldest first, at most `limit` (default 100, at most 500). `dateTime` is the **end** of the interval (WeeWX convention), aligned to the clock (UTC multiples of the interval); the record covers `(dateTime − interval·60, dateTime]`. Each record carries its own `interval` (it may differ after a settings change). Page on with `since = next` while `more` is true; flash and RAM come as one stream without duplicates. A bad `since` / `limit` answers `400` with the reason. Intervals without any value have no record (a gap stays a gap).

`GET /api/weewx/live` — Server-Sent Events for **one** client; a new connection replaces the one in the slot (after a network cut the old one is usually dead but still open), except when the old one came over the other protocol (HTTP vs HTTPS): then the newcomer gets `503` + `Retry-After`; it has its own slot, the dashboard's `/api/events` slots stay free:

```text
event: loop
data: {"dateTime":1765530312,"outTemp":-2.4,"outHumidity":91.3,"barometer":1013.3,"windSpeed":1.1,"windGust":2.6,"windDir":268,"rain":0.00}

event: archive
data: {"dateTime":1765530600,"interval":5,"outTemp":-2.4,"outHumidity":91.2,"barometer":1013.3,"windSpeed":0.9,"windGust":2.2,"windDir":265,"rain":0.00}

event: ping
data: 1
```

- `loop` after every measurement cycle: `dateTime` = that cycle, the current value of each column. **`sum` columns** (`rain`, `lightning_strike_count`) are the **increase since the previous loop event** — absent in the first loop event after the connect (no reference yet). `lightning_distance` comes only in a loop event whose strike count rose (the distance of those strikes).
- `archive` for each new record, the same JSON as one `/records` record — from the first record closed after the connect on (older ones: `/records`). A record closes with the first measurement cycle of the next interval.
- `ping` after 20 s without events.

A client that can't take an event at once is disconnected (the node never waits on a slow socket). A driver connects `/live` first, then pages `/records` from its last stored `dateTime`, and skips `archive` events with a `dateTime` it already has — that closes the gap without duplicates. With `record_generation = hardware` WeeWX takes the archive records from the node, so the loop increases are not counted into the archive a second time.

### Sun and Moon, Alarms, Send Status

`/api/data` carries an `astro` object ([Sun and Moon](values.md#sun-and-moon)) when latitude / longitude are set and the clock is synced. `/api/data` `alarms` lists the active [alarm rules](alarms.md) (`[{n, name, priority}]`, only while one is active). `/api/info` `outputs.status` has, per enabled output (`lorawan`, `mqtt`, `haDiscovery`, `loxone`, each weather network incl. `wow` / `cwop` / `hwa`, the alarm channels `ntfy` / `pushover` / `telegram` / `webhook`, `custom1` / `custom2` and `influxdb`), `lastOkSecAgo`, `lastErrorSecAgo`, `lastError` (a short English reason such as `connection refused`, `no answer`, `host name not found`, `certificate not accepted`, `bad user name or password`, `no join accept`, or the trimmed server reply; never a URL or key — the status page shows the full sentence with what to check), `lastErrorCode` (HTTP status, negative client / radio code, or the MQTT client state) and `failsInRow` — since the last start. `influxdb` also has `backlog` — the [backfill queue](settings.md) of pushes not yet accepted by the database: `pushes`, `bytes`, `capacity`, `oldestSecAgo` (absent when empty), `droppedFull` (oldest dropped, queue full) and `droppedRejected` (refused with a 4xx), counts since the start. `outputs.influxdb` tells whether the push is on. `outputs.weewx` tells whether the WeeWX output is on; while it runs, `outputs.status.weewx` has `intervalMin`, `clockOk` (no records without a valid clock), `records` (RAM ring), `oldestSecAgo` / `newestSecAgo` (over RAM and flash), `dropped` (oldest dropped from the full ring), `lost`, `flash` (day files open), `flashFailed` and `writeErrors`; `system.weewxRing` (`used`, `capacity`, `records`, `days`, `daysSet`) is its PSRAM ring and `system.files` (`total`, `used`, `weewxBytes`, `weewxDays`) the `files` flash partition while it is mounted. `/api/info` `networkSensors` (only while a [network sensor](network-sensors.md) is on) lists per slot `slot`, `id`, `valuesDropped` (numbers of the last message not stored, limit 128) and `values` — `[{key, value, ageSec, quantity, unit, out}]` (`value` metric, `unit` its metric unit), every number the message carried, usable as `<custom ID>.<key>`; `quantity` (`number`, `temperature`, `humidity`, `pressure`, `voltage`, `current`, `power`, `soil_moisture`, `co2`, `pm`, `illuminance`, `percent`) and `out` (goes to MQTT / Home Assistant / InfluxDB / `/metrics`) are set in *Settings → Values*. `/api/info` `uwnLink` (only while [UWN-Link](uwn-link.md) is used): `send` (the far node: `active`, `linkId`, `spreadingFactor`, `txPowerDbm`, `intervalSec`, `counter`, `sent`, `lastSecAgo`, `airtimeLastHourMs` of `airtimeBudgetMs` (360000 = 10 %), `skipped` {`airtime`, `radioBusy`}, `failed`, `lastError`, `counterUsedUp`) and `receive` (the home node: an array, one entry per UWN-Link network sensor slot, up to 4 far nodes: `slot`, `spreadingFactor`, `listening`, `linkId`, `learning`, `locked`, `intervalSec`, `windowHalfSec`, `received`, `counter`, `lost`, `senderRestarts` (counter jumps of 100 or more: the far node restarted, not lost packets), `refused` {`wrongKey`, `repeats`, `otherLinkId`}, `lastSecAgo`, `rssi`, `snr`); the key is never shown, the received values are in `networkSensors`. `/api/info` `boardSensors` (once a probe or chip has published) lists `[{id, customId, name, model, values}]` of the board sensors (probes, I²C chips, PCB inputs) in the same form (`temp`, `hum`, `press`, `lux`, `sky`, `cloud`, `co2`, `volt`, `amps`, `watts`, `ain1`…`ain4`); `/api/data` and `/api/events` carry the same `boardSensors` (for the dashboard's board cards), the MQTT data document does not (its values follow the output selection). `/api/info` `system.resets` lists why the node restarted the last 10 times (newest first: `cause`, `uptimeSec` before the reset, `time`, `detail` — the reason of a planned restart or the crash), `system.starts` counts the starts, and `system.lastCrash` summarises the last crash's core dump (`task`, `pc`, `backtrace`, `reason` or `exception`, `firmware`, `elfSha`, `coreDump`) — see [Crash report](design/storage-layout.md#crash-report). `/api/info` `radioPlan` (wireless reception on, not Davis mode; [radio plan](design/radio-plan.md)): `uses` — `[{inMs, user, sensorId?}]`, the next 60 s soonest first (at most 40; `user` is `lora` uplink, `rx` a sensor's predicted packet, `vs` a virtual-sensor frame, `probe` a probe window; `sensorId` is the radio ID, for `vs` the slot) — and `waits` — per `vs` / `probe` how often it had to wait (`total`, `byLora`, `byRx`, `probe` also `byVs`) since the start. `/api/info` `virtualSensors` (only while [virtual sensors](virtual-sensors.md) are switched on): `txPowerDbm`, `airtimeLastHourMs` (the node's 868.0–868.6 MHz airtime in the last hour, virtual sensors + LoRaWAN) of `airtimeBudgetMs` (36000 = 1 %), and per configured slot `slot`, `type`, `frequencyMHz` (868.35 Ecowitt, 868.3 IT+), `enabled`, `id` (the derived table ID a receiver shows), `channel` (WH31), `fields` (frame field → value name), `sent`, `lastTxSecAgo`, `skipped` (`airtime`, `radioBusy`, `valueMissing`, `deferredDavis` — Davis mode: no gap after a Davis packet before the slot's next frame) and `lastError` (RadioLib code); in Davis mode also `davisGapFrames` (frames sent in the gaps after Davis packets) and `davisGapMaxMs` (longest gap use measured). Counts since the start.

## CORS and Browsers

`/api/info`, `/api/data`, `/metrics`, `/api/events`, `/api/history`, `/api/dashboard`, `/api/records`, `/api/views`, `/api/alarms` and `/api/weewx*` send `Access-Control-Allow-Origin: *`, so a page from **any origin** may read them — your UI does not need to be served by the node. An `OPTIONS` preflight is answered with `204` (also with `Access-Control-Allow-Private-Network: true` for Chrome's private-network checks). No credentials are involved; these endpoints never contain secrets.

The settings and log endpoints send no CORS headers and refuse cross-site POSTs — a third-party page cannot change the node's configuration.

**Mixed content:** the node speaks plain HTTP (unless the optional [HTTPS](settings.md#https) is on). A page loaded over **https** cannot fetch `http://` resources in current browsers. Serve your UI over http (any LAN web server, a Raspberry Pi, `python3 -m http.server`), open it as a local file, or package it as an app; a phone/desktop app (not a browser page) is not affected.

## Discovery (mDNS)

While Wi-Fi is connected (or the [own access point](airfield.md) runs) and the web API is on, the node announces itself by multicast DNS:

| Record | Value |
|--------|-------|
| Host name | `<hostname>.local` — the device name in lower case, every other character run → `-`, at most 31 characters (`"Weather Mast"` → `weather-mast.local`); without a name `weathernode-<last 6 MAC hex digits>`. The same name is the node's Wi-Fi/DHCP hostname (router client list). Also in `/api/info` → `device.hostname` and on the status page |
| Services | `_http._tcp` and `_weathernode._tcp`, port 80, instance name = device name; `_https._tcp` (port 443) while HTTPS runs |
| TXT | `api=1` (apiVersion), `path=/api/info` |

```bash
dns-sd -B _weathernode._tcp              # macOS: list all nodes
avahi-browse -rt _weathernode._tcp       # Linux: list with addresses and TXT
```

Browse for `_weathernode._tcp` to find every node in the LAN, then read `http://<host>:<port><path>`. `.local` names work on macOS, iOS, Windows 10+ and most Linux desktops; Android resolves them in apps via NSD, browsers on older Android versions don't — fall back to the IP address (shown on the node's display and in your router). The host name changes only with the device name (applied at the next restart).

## Versioning and Stability

Every JSON document carries `"apiVersion": 1`, and the mDNS TXT record `api=1`.

- **Within apiVersion 1, fields are only added.** A new firmware may add fields and enum values (e.g. a new `resetReason` or sensor model) — ignore what you don't know, and render unknown enum values as text.
- **Renaming or removing a field, or changing its type, unit or meaning requires apiVersion 2.** Check `apiVersion` and warn on a version you were not written for.
- Which fields *appear* depends on the hardware and settings (see [Fields, Units and Numbers](#fields-units-and-numbers)) — that is not a contract change.
- The node's HTML pages (`/`, `/status`, `/api/settings`) are not part of the contract.

### Contract Test

`node --test test/api_contract.test.js` builds the real serializers for the host, regenerates the [example responses](#example-responses) for all five fixtures and fails if they differ from the committed files, if any document violates its schema, or if the firmware emits a key the schemas do not describe. After an intended change regenerate the examples with `UPDATE_API_EXAMPLES=1 node --test test/api_contract.test.js` and update the schemas and this page. See [Tests](development.md#tests).

## MQTT Equivalence

`/api/data` and the MQTT topic `<prefix>/data` are built by the same function and carry the same fields (including `apiVersion`), schema and units — a parser written for one works for the other. Differences: MQTT is pushed every MQTT interval instead of polled; its wind values may use the WMO 10-minute window (`/api/info` → `measurement.mqttWindAggregation`) and `rain` / `rainRate` refer to the MQTT interval. There is no MQTT equivalent of `/api/info` or `/api/history`. Topics and Home Assistant: [MQTT and Home Assistant](mqtt-home-assistant.md).

## UI Recipes

**Minimal display** — temperature, humidity, pressure with tendency, wind, rain today, warnings; [`examples/simple-display/index.html`](../examples/simple-display/index.html) is a complete, dependency-free version (about 110 lines) that works against a node and the mock server:

```js
const has = (d, k) => d[k] !== undefined && d[k] !== null;
const arrow = {rising: '↗', falling: '↘', steady: '→'};
function tendencyArrow(t) { return t ? arrow[t.split(' ')[0]] || '' : ''; }   // "falling slowly" -> ↘
const text = [
  has(d, 'temp') && `${d.temp.toFixed(1)} °${d.tempUnit}`,
  has(d, 'pressureQnh') && `${d.pressureQnh.toFixed(d.pressureUnit === 'inHg' ? 2 : 1)} ${d.pressureUnit} ${tendencyArrow(d.pressureTendency)}`,
  has(d, 'rainToday') && `${d.rainToday.toFixed(1)} ${d.rainUnit} today`,
  d.warnings && d.warnings.frost && 'FROST',
].filter(Boolean);
```

**Wind rose from the history** — 16 sectors, weighted by wind speed, last 24 h:

```js
const h = await (await fetch(node + '/api/history?range=24h')).json();
const rose = new Array(16).fill(0);
h.windDirDeg.forEach((dir, i) => {
  if (dir === null || h.windSpeed[i] === null) return;
  rose[Math.round(dir / 22.5) % 16] += h.windSpeed[i];
});
const total = rose.reduce((a, b) => a + b, 0) || 1;
const shares = rose.map((v) => v / total);   // 0 = N, 4 = E, 8 = S, 12 = W
```

**Rain bars per hour** — sum the bucket amounts by the hour they ended in:

```js
const now = Date.now();
const bars = new Map();   // hour start (ms) -> rain in h.rainUnit
h.rainMm.forEach((mm, i) => {
  if (mm === null) return;
  const t = now - h.ageSec[i] * 1000;
  const hour = t - (t % 3600000);
  bars.set(hour, (bars.get(hour) || 0) + mm);
});
```

**Trend arrows** — `tempTrend1h` (K or °F per hour) and `pressureTrend3h` are ready-made; `pressureTendency` / `weatherTrend` are classified texts. **Staleness** — mark the display old when your last successful `/api/data` is older than `measurement.cycleSec` + 60 s. **Sensor battery** — `radioBatteryLow` (a source sensor) or `rfSensors[].batteryOk`. **Sensor reception** — `rfSensors[].reception` (★ radio sensors: % of the expected packets received in the last hour, `null` = not known yet) and `receptionPoor` (below 30 % over a full hour while the sensor still sends). **Shared radio ID** — `rfSensors[].idCollision` (★ radio sensors): two transmitters send with this ID, the values are mixed and `reception` is `null`; re-insert the battery of your sensor (new ID) and re-bind it.
