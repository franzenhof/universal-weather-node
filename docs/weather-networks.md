# Weather Networks

Uploads straight from the node to AWEKAS, Weather Underground, Weathercloud, Wetternetzwerk.pro, Windy, openSenseMap, Met Office WOW, CWOP and HetWeerActueel — and to any other HTTP service with a [custom upload](#custom-upload).

[← back to README](../README.md)

<!-- help:skip -->
<p>
  <a href="https://www.awekas.at"><img src="../pictures/badges/awekas.svg" alt="AWEKAS" height="40"></a>
  <a href="https://www.wunderground.com/pws/overview"><img src="../pictures/badges/wunderground.svg" alt="Weather Underground" height="40"></a>
  <a href="https://weathercloud.net"><img src="../pictures/badges/weathercloud.svg" alt="Weathercloud" height="40"></a>
  <a href="https://wetternetzwerk.pro"><img src="../pictures/badges/wetternetzwerk-pro.svg" alt="Wetternetzwerk.pro" height="40"></a>
</p>
<!-- /help:skip -->

Share your data with the big community weather networks — **straight from the node over Wi-Fi**, no extra server needed.

**Setup:**

1. Register your station with the network and note its station ID and key/password.
2. Open **Settings → Outputs → Weather networks** on the node.
3. Enter the ID and key, click *Save*. That's it — the first upload follows after one interval.
4. Check **Status**: the network's dot turns 🟢 after the first accepted upload.

| Network | What you enter | Interval (default) |
|---------|----------------|--------------------|
| [AWEKAS](https://www.awekas.at) | User name + password | 300 s (minimum) |
| [Weather Underground](https://www.wunderground.com/pws/overview) | Station ID + station key | 300 s |
| [Weathercloud](https://weathercloud.net) | ID + key (register the device as type "Other") | 600 s (free accounts) |
| [Wetternetzwerk.pro](https://wetternetzwerk.pro) | Station ID + key | 60 s |
| [Windy](https://stations.windy.com) | Station ID + station password (*My stations*, API v2) | 300 s (minimum) |
| [openSenseMap](https://opensensemap.org) | senseBox ID, access token and the sensor IDs (see below) | 300 s |
| [Met Office WOW](https://wow.metoffice.gov.uk) | Site ID + authentication key (6-digit PIN) | 300 s (minimum) |
| [HetWeerActueel](https://www.hetweeractueel.nl) (HWA, Dutch / Belgian community) | Station ID + password, as issued by HetWeerActueel; register the station there first | 300 s (minimum) |
| [CWOP](http://www.wxqa.com) (APRS-IS) | CWOP ID (e.g. `CW1234`) or a ham callsign + APRS-IS passcode (`-1` for CWOP IDs); optional *APRS-IS server* (`host` or `host:port`, empty = `cwop.aprs.net:14580`); needs latitude / longitude | 600 s (minimum 300) |

**What gets sent:** wind as **10-minute WMO values** — 10-min mean, highest 3-s gust and vector-mean direction of the last 10 minutes (a direction that is not known, e.g. calm, is left out — never sent as 0° = north; CWOP `...`), independent of the upload interval, so the station compares with others (see [Measurement and Aggregation](values.md#measurement-and-aggregation)) — air pressure (sea level: QNH or QFF as set in the *Station* tab), humidity, temperature, **rain since midnight** and, for AWEKAS/Weathercloud, the rain rate. Also, where the network takes them: **dew point** (Weather Underground, Wetternetzwerk.pro, Weathercloud, Windy, openSenseMap, WOW: the station's `station.dew` — its formula with the inputs you chose, or its own value — mean over the window like the temperature; a field of its own in the target's mapping), **rain of the last hour** (Weather Underground, Wetternetzwerk.pro, Windy, openSenseMap), wind chill / heat index (Weathercloud) the **UV index** (AWEKAS, Weather Underground, Weathercloud, Windy, openSenseMap), and for AWEKAS also brightness, sunshine hours, solar radiation and the pressure tendency (table below). Wind, rain, temperature, humidity and UV come from the selected [value source](wireless-sensors.md#station-values) (board sensor or a wireless sensor). Latitude/longitude are optional and are sent to AWEKAS and CWOP (CWOP needs them). **A value that is missing is left out of the request** — rain of the day, of the last hour and the rain rate each on their own, and the gust likewise (the mean wind is never sent in its place); nothing is sent as 0 that was not measured. Only AWEKAS has fixed positions, where a missing value stays an empty field. Weathercloud gets no `time=` (the server stamps the request; the format of that parameter is not documented).

**AWEKAS fields** (upload API `eingabe_pruefung.php`, one `val` parameter with 25 semicolon-separated positions; empty = not available):

| # | Field | Sent |
|---|-------|------|
| 1–4 | user, password (MD5), date, time | always (local date/time) |
| 5–8 | temperature °C, humidity %, air pressure hPa (sea level: QNH or QFF as set in the *Station* tab), rain today mm | from the selected [value sources](wireless-sensors.md#station-values) |
| 9, 10, 16 | wind km/h, direction °, gust km/h | 10-min WMO values |
| 11, 12 | weather condition, warning text | empty |
| 13 | snow height cm | an assigned LDS01 and its snow-free distance, see [More values](#awekas-more-values) (else empty) |
| 14 | language | `en` |
| 15 | pressure tendency (−2 strongly falling … 2 strongly rising) | from the 3-h tendency: *steady* 0, *slowly* / normal ±1, *quickly* / *very rapidly* ±2 (needs 3 h of pressure history) |
| 17 | solar radiation W/m² | `station.solar`: a Davis solar radiation sensor as the light source, or a lux sensor's illuminance / *lx per W/m²* (default 126.7, as Ecowitt gateways send it; 0 = off, see [Settings](settings.md)) |
| 18 | UV index | UV source (wireless or calibrated board UV) |
| 19 | brightness lux | light source (not for the Davis solar sensor, whose lux is computed from W/m²) |
| 20 | sunshine hours today | the node's sunshine duration (needs a light source and the clock) |
| 21 | soil temperature °C | the sensor assigned to *Soil temperature 1* (else empty) |
| 22 | rain rate mm/h | rain source |
| 23–25 | software, longitude, latitude | `UWN_` and the firmware version (development builds `UWN_<version>-dev`); position if set |

#### AWEKAS: more values

Beyond the main values, AWEKAS takes further measurements. They come from the network's **field mapping** (*Settings → Outputs → Weather networks*, the network's card, *Field mapping*: a value select per field, *Auto* where a field has it; [details](settings.md#extra-values)); AWEKAS sends, as far as the assigned sensors deliver them fresh:

| Extra value | Sent to AWEKAS as |
|-------------|-------------------|
| Indoor temperature + humidity | `indoortemp`, `indoorhumidity` |
| Soil temperature 1–4 | `soiltemp1`…`soiltemp4` (soil 1 is also field 21) |
| Humidity 1–4 | `hum1`…`hum4` |
| Soil moisture 1–4 | `soilmoisture1`…`soilmoisture4` (% as the sensor sends it — never converted to cbar; AWEKAS shows the unit that fits the station) |
| Leaf wetness 1–2 | `leafwetness1`, `leafwetness2` (0–100 %) |
| Air quality | `AqPM1`, `AqPM2.5`, `AqPM10` (only those the sensor reports) |
| Snow height | field 13 (needs the snow-free distance of the LDS01) |

A silent or removed sensor sends nothing — never another sensor's value.

#### Extra values in the other networks

The same fields (mapped in each network's [field mapping](settings.md#extra-values)) go to the networks whose upload protocol has a parameter for them (only what the assigned sensors deliver fresh; the rest is simply not sent):

| Extra value | Weather Underground, Wetternetzwerk.pro | Weathercloud | Others |
|-------------|------------------------------------------|--------------|--------|
| Indoor temperature + humidity | `indoortempf` (°F), `indoorhumidity` | `tempin` (°C × 10), `humin` | – |
| Soil temperature 1–4 | `soiltempf`, `soiltemp2f`…`soiltemp4f` (°F) | – (no soil-temperature parameter) | – |
| Humidity 1–4 | – | – | – |
| Soil moisture 1–4 | `soilmoisture`, `soilmoisture2`…`soilmoisture4` (%) | – | – |
| Leaf wetness 1–2 | `leafwetness`, `leafwetness2` (%) | – (its `leafwet` is an index 0–15) | – |
| PM2.5 / PM10 | `AqPM2.5`, `AqPM10` (µg/m³) | `pm25`, `pm10` (µg/m³, whole numbers) | – |
| PM1, snow height | – | – | – |

Windy, openSenseMap, Met Office WOW and CWOP get no extra values. Wetternetzwerk.pro speaks the Weather Underground protocol and receives the same parameters (unknown ones are ignored by the server). **HetWeerActueel** gets the Weather Underground parameters from the table plus its own: `temp5f` (grass temperature, °F: a field of its mapping, empty by default and without *Auto* - choose the sensor), `solarradiation` (W/m², `station.solar`: measured, e.g. Davis, or lux / *lx per W/m²*) and `weeklyrainin`, `monthlyrainin`, `yearlyrainin` (rain this week / month / year, inches).

**The reply:** the upload asks AWEKAS for its JSON reply. The status of the network (*Status* page, *Outputs*) shows it as a short text: *stored*; *partly stored — rejected: …; disabled: …* (values AWEKAS found implausible, or sensors disabled in your AWEKAS account); *not stored: user or password wrong*; *not stored: too many requests*. When AWEKAS' minimum upload interval for your station is longer than the interval set here, the text adds *(AWEKAS minimum interval N s)* — then raise the interval.

**HetWeerActueel** (hwaportal.nl): `GET https://hwaportal.nl/weatherstation/<ID><PASSWORD>/index.php?action=updateraw&ID=<ID>&PASSWORD=<password>&dateutc=…` — the folder in the path is the station ID and the password joined (`HWA` + `12345` → `HWA12345`), the query is the Weather Underground request (imperial values, UTC time, 10-min WMO wind, `rainin` / `dailyrainin`) plus `solarradiation`, `temp5f`, `weeklyrainin`, `monthlyrainin`, `yearlyrainin` and `softwaretype=UWN_<version>`; what has no value is left out. The station has to be registered with HetWeerActueel first. Success = any HTTP 2xx (the portal may answer `success` or nothing); the reply `INVALIDPASSWORDID` is shown as "ID or password wrong". Interval 300–3600 s (default 300), no RapidFire.

**Met Office WOW** ([data formats](https://wow.metoffice.gov.uk/support/dataformats)): `GET http://wow.metoffice.gov.uk/automaticreading` with `siteid`, `siteAuthenticationKey`, `dateutc` (UTC), `softwaretype` and WU-style imperial values: `tempf`, `humidity`, `dewptf`, `baromin` (QNH or QFF as set), `windspeedmph`, `windgustmph`, `winddir` (10-min WMO wind), `dailyrainin`. Success = HTTP 200. `rainin` ("rain since the previous observation") is not sent. *WOW has announced that it will close and no longer accepts new registrations.*

**CWOP** (Citizen Weather Observer Program): one APRS weather report per interval over a short TCP session to `cwop.aprs.net:14580` or the *APRS-IS server* you enter (`host` or `host:port`, without a port 14580; radio amateurs with a callsign and passcode can use e.g. `rotate.aprs2.net` or a regional server such as `euro.aprs2.net` — CWOP IDs stay on the CWOP default) — login `user CW1234 pass -1 vers UWN <version>`, then the packet, then close. Format (APRS 1.01 complete weather report with position and UTC timestamp, path `TCPIP*`):

```
CW1234>APRS,TCPIP*:@201230z4748.00N/01302.40E_220/004g010t045r000p012P005h85b10132UWN
```

`_ddd/sss` wind direction / 10-min mean (mph), `g` gust (mph), `t` temperature (°F, `t-05` below 0 °F), `r` / `p` / `P` rain of the last hour / 24 h / since local midnight (hundredths of an inch), `h` humidity (`00` = 100 %), `b` pressure (QNH or QFF as set, tenths of hPa); a missing wind or temperature is sent as dots, other missing groups are left out. Accepted when the server answers the login (`# logresp`). The position is the node's latitude / longitude (rounded to 0.01 minute, about 20 m).

**Not supported** (no publicly documented upload API that could be verified): **PWSWeather** (said to accept the Weather Underground protocol, but there is no official specification), **Windguru** (its upload API page is no longer reachable) and **Windfinder** (uploads only through partner hardware such as Meteobridge). A [custom upload](#custom-upload) can reach any of them whose protocol you know.

**openSenseMap:** create a senseBox with the sensors you want and copy each sensor's ID into *openSenseMap sensor IDs* as `key=sensorId`, comma-separated, e.g. `temp=5f1c…,hum=5f1d…,press=5f1e…`. Keys and units: `temp` °C, `hum` %, `press` hPa (sea level), `wind` / `gust` m/s, `dir` °, `rain` mm (last hour), `rainday` mm (today), `dew` °C, `uv` index, `lux` lx. The access token is sent as the `Authorization` header (boxes with authentication, the default for new boxes).

**Good to know:**

- 🕐 **Needs the correct time.** The node gets it via NTP as soon as Wi-Fi is up (time zone and server are in Settings, default Central Europe). Until then it collects data but doesn't send.
- 🌧️ **Rain today** (and the other rain and sunshine statistics) survives restarts and firmware updates, and — with *Keep rain statistics over a power cut* (default on, see [Derived Values](values.md#derived-values)) — also a power cut, saved to flash at most once per hour.
- ⚡ **Never slows the station down.** Uploads run in the background; an unreachable server doesn't affect measuring or LoRaWAN.
- ⚠️ **Enable each network in only one place.** The same uploads also exist in the separate *weather-data-bridge* project (for LoRaWAN-only stations, fed via MQTT). If both send to the same station, every reading arrives twice.

## Troubleshooting

| What you see | Likely cause | What to do |
|--------------|--------------|------------|
| *login refused* (HTTP 401 / 403) | wrong station ID, key or password; for Weather Underground the *station key*, not the account password | copy the ID and key again from the network's station page |
| AWEKAS *not stored: user or password wrong* | the AWEKAS account password was changed, or the user name has a typo | enter user name and password again (the node sends the password as MD5) |
| *no answer* / *server did not answer within 20 s, aborted* (log) | the server is down or very slow; a request is cut after 20 s in all | nothing to do, the next upload tries again; if it stays, check the network's status page |
| *not found* (HTTP 404) | wrong station ID, or a network that moved its upload address | check the ID; look for a newer firmware |
| *too many requests* (HTTP 429) | interval shorter than the network allows | raise the interval (Weathercloud free accounts 600 s) |
| the first upload does not come | no valid time yet, or no Wi-Fi | wait for NTP (see *Good to know*); check the Wi-Fi |
| a value is missing on the network's page | the station has no value for it (sensor silent, field not mapped) — it is left out, not sent as 0 | check the field mapping and the sensor on the status page |
| `https` / `http` question | **AWEKAS is sent over plain HTTP** (`http://data.awekas.at`, the legacy upload has no TLS); its password travels only as an MD5 hash, which is no protection against someone who can read the traffic. Use a password for AWEKAS that you use nowhere else | — |

## Custom Upload

Up to **two custom uploads** (*Settings → Outputs → Custom uploads*) send to any HTTP(S) service: a **URL template**, **GET** or **POST** with an optional **body template**, and an **interval** (60–3600 s). The values are inserted from [placeholders](#placeholders); a body that starts with `{` or `[` is sent as `application/json` with the values JSON-escaped, any other body as `text/plain`. Example (a Weather Underground-style server):

```
https://example.org/update?ID=MYSTATION&PASSWORD=secret&dateutc={time_utc}&tempf={temp:f}&humidity={hum}&baromin={qnh:inhg}&windspeedmph={wind:mph}&windgustmph={gust:mph}&winddir={dir}&dailyrainin={rain_day:in}
```

A placeholder whose value is not available (no source, stale sensor) is left empty. The URL template may have up to 511 characters; with the values filled in, the URL may have up to 511 characters and the body up to 1023 (the body template itself up to 255); a longer one is **not sent** (it would be cut, e.g. invalid JSON) — the status page shows *URL too long, not sent* / *body too long, not sent*. Wind is the **10-minute WMO wind** like for the networks above; the first upload follows one interval after enabling or a restart; success = HTTP 2xx. The status page lists each custom upload with its last result (also `/api/info` `outputs.status.custom1` / `custom2`). The URL may carry a key: it is treated like a password in the [settings backup](settings.md#backup-and-restore) and never logged.

### Ecowitt protocol

Method **Ecowitt protocol** makes a custom upload send like an Ecowitt gateway's *Customized upload* (protocol *Ecowitt*): a form POST (`application/x-www-form-urlencoded`) with Ecowitt's field names in imperial units, built by the node — the body template is not used. For software that takes Ecowitt gateways: **WeeWX** (interceptor driver), **CumulusMX** ([set-up](#cumulusmx)), **Meteobridge**, **Meteotemplate**, **Home Assistant's Ecowitt integration** (*Settings → Devices → Add integration → Ecowitt*: it shows the URL to enter, e.g. `http://<HA>:<port>/<token>`). URL e.g. `http://<host>:<port>/data/report/` (the path the receiver expects).

| Field | Value |
|-------|-------|
| `PASSKEY` | MD5 of the node's MAC in upper-case hex, like a gateway's (stable; identifies the station at the receiver) |
| `stationtype`, `model`, `freq`, `runtime`, `dateutc` | `UWN_<version>`, `UWN`, `868M` / `915M` (radio band), uptime in s, UTC time |
| `tempf`, `humidity`, `baromrelin`, `baromabsin` | the main values: temperature, humidity, QNH and station pressure |
| `winddir`, `windspeedmph`, `windgustmph`, `maxdailygust` | wind, gust and direction **now** (as a gateway sends them; the receivers build their own averages), today's highest gust; for the 10-min WMO values pick `station.wind.avg10m` / `station.wind.gust10m` / `station.dir.avg10m` in the field mapping |
| `rainratein`, `eventrainin`, `hourlyrainin`, `dailyrainin`, `weeklyrainin`, `monthlyrainin`, `yearlyrainin` | rain rate, [rain event](values.md#derived-values), last hour, today, week, month, year |
| `uv`, `solarradiation` | UV index, solar radiation (W/m², `station.solar`: Davis or lux / factor) |
| `tempinf` / `humidityin`, `tf_ch1`–`tf_ch4`, `humidity1`–`humidity4`, `soilmoisture1`–`4`, `leafwetness_ch1`–`2`, `pm25_ch1` | the [field mapping](settings.md#extra-values): indoor, soil temperature, extra humidity, soil moisture, leaf wetness, PM2.5 |

A value without a source is left out. Not sent: batteries and the per-channel sensors beyond those fields (map them in the field mapping). Checked against Home Assistant's Ecowitt library (`aioecowitt`): every field above is recognised; and against CumulusMX 5.3.3 (below).

#### CumulusMX

CumulusMX takes the node's data in two ways: the **JSON station** (below, the better fit) or the node as an Ecowitt gateway ([further down](#cumulusmx-as-an-ecowitt-gateway)).

**CumulusMX JSON** (CumulusMX 4.1.0 and newer, where the *JSON* station type arrived; tested with CumulusMX 5.3.3):

1. **CumulusMX:** *Settings → Station settings → General settings*: station type **JSON**, input **HTTP**. Save and restart CumulusMX.
2. **Node:** *Settings → Outputs → Custom uploads*: URL `http://<CumulusMX address>:8998/station/json` (8998 is CumulusMX's default port), method **CumulusMX JSON**, interval e.g. 60 s.

The node POSTs a JSON document (`application/json`) in metric units that it declares itself (`units`: °C, m/s, mm, hPa); `lastupdated` is the Unix time of the measurement. Each value is left out when it has no source. The field mapping (the same as for the Ecowitt protocol; the small grey text of a field is its place in the JSON) says which value goes where:

| JSON | Field (default) |
|------|-----------------|
| `temperature.outdoor` / `indoor` / `dewpoint`, `humidity.outdoor` / `indoor` | temperature, indoor temperature (off), dew point; humidity, indoor humidity (off) |
| `wind.speed`, `wind.gust10m`, `wind.direction` | `station.wind.avg10m`, `station.wind.gust10m`, `station.dir.avg10m`; CumulusMX refuses wind data without the gust, so without a gust all three are left out; north is sent as 360 |
| `rain.counter`, `rain.rate` | `station.rain`: the **running total since the start** (an ever-increasing counter; CumulusMX builds day and year from it and copes with a reset: it restarts at 0 after a power loss, not after a restart). For a total that survives every restart, map the field to the rain total of a ★ sensor (`<sensor>.rain.total`); rain rate |
| `pressure.sealevel` / `absolute` | QNH (`station.qnh`), station pressure |
| `solar.irradiation`, `solar.uvi` | solar radiation (W/m²), UV index |
| `extratemp[n]`, `soiltemp[n]`, `soilmoisture[n]`, `leafwetness[n]`, `airquality[1]` | extra temperature *n* and extra humidity *n* (both off; one entry per index), soil temperature *n* and soil moisture *n* (1–4, ★ sensors), leaf wetness 1–2, PM2.5 and PM10 |

The index of an entry is the **number of its field**, so it never moves when a sensor drops out (the entry is only missing for a while). Not sent yet: batteries and reception, lightning, laser distance, CO₂, user temperatures.

#### CumulusMX as an Ecowitt gateway

Tested with CumulusMX 5.3.3 (build 5034): the node takes the place of an Ecowitt gateway, CumulusMX logs and charts the values as with a gateway.

1. **CumulusMX:** *Settings → Station settings → General settings*: manufacturer **Ecowitt and clones**, station type **HTTP (Ecowitt)**; set the units (CumulusMX converts from the imperial values itself). Save and restart CumulusMX.
2. **Node:** *Settings → Outputs → Custom uploads*: URL `http://<CumulusMX address>:8998/station/ecowitt` (8998 is CumulusMX's default port), method **Ecowitt protocol**, interval 60 s or shorter.
3. **Wind:** leave the field mapping at its default (`station.wind`, `station.gust`, `station.dir`: the values now). CumulusMX builds its own averages and gusts from them, as it does with a gateway; with the 10-min values it would average averages.
4. **Indoor values** (optional): CumulusMX expects indoor temperature and humidity and writes a warning to its log on every upload without them. Map the indoor temperature / humidity fields to a board chip (e.g. `bme280.temp`) or a sensor indoors; without them everything else works.

What CumulusMX needs at least is temperature, pressure and wind; without them it skips the data (*Minimum data set … not available* in its log). Rain: CumulusMX counts from the first upload it receives, so the rain of the day before that is not in CumulusMX (the node keeps it). The node's custom upload status shows *OK* as soon as CumulusMX answers.

### Placeholders

`{name}` or `{name:suffix}`; the suffixes are a **unit** and/or **decimals** `.0`–`.4` in any order, e.g. `{temp:f}`, `{wind:kmh:.0}`, `{temp:.2}`. Without a unit suffix the value is metric. Values are URL-encoded in the URL and JSON-escaped in a JSON body; braces that are not a placeholder (`{"a":1}`) stay as they are; unknown names render as nothing.

| Placeholder | Value | Unit suffixes (default first) | Default decimals |
|-------------|-------|-------------------------------|------------------|
| `{temp}`, `{dew}`, `{feels}` | air temperature, dew point, feels like | `c`, `f` | 1 |
| `{hum}` | relative humidity % | – | 0 |
| `{qnh}`, `{press}` | sea-level pressure (QNH), station pressure | `hpa`, `inhg` (2 decimals) | 1 |
| `{ptend3h}` | pressure change in 3 h | `hpa`, `inhg` | 1 |
| `{wind}`, `{gust}` | 10-min mean wind, highest 3-s gust | `ms`, `kmh`, `mph`, `kn` | 1 |
| `{dir}` | wind direction ° | – | 0 |
| `{wind_10m}`, `{gust_10m}`, `{dir_10m}` | the same 10-min values anywhere (alarms, display; in an upload equal to `{wind}` `{gust}` `{dir}`) | as `{wind}`; ° | 1, 1, 0 |
| `{bft}` | Beaufort force of the 10-min mean | – | 0 |
| `{windrun_day}` | wind run today, km | – | 1 |
| `{rain_day}`, `{rain_1h}`, `{rain_24h}` | rain today (local midnight), last hour, last 24 h | `mm`, `in` (2 decimals) | 1 |
| `{rain_event}` | rain of the current rain event (since the first rain after 6 h without; 0 after 6 h dry) | `mm`, `in` (2 decimals) | 1 |
| `{rain_rate}` | rain rate | `mm` (mm/h), `in` (in/h) | 1 |
| `{uv}`, `{lux}`, `{solar}` | UV index, illuminance lx, solar radiation W/m² (`station.solar`: Davis or lux / factor) | – | 1, 0, 0 |
| `{time_utc}`, `{time_local}` | `YYYY-MM-DD hh:mm:ss` (UTC / local) | – | – |
| `{epoch}` | Unix time (s) | – | – |
| `{station}`, `{lat}`, `{lon}` | device name, latitude, longitude (as entered) | – | – |
| `{<custom ID>.temp}`, `{<custom ID>.hum}`, `{<custom ID>.press}`, `{<custom ID>.wind}`, `{<custom ID>.gust}`, `{<custom ID>.dir}`, `{<custom ID>.rain}`, `{<custom ID>.uv}`, `{<custom ID>.lux}`, `{<custom ID>.batt}`, and as far as the sensor sends them `{<custom ID>.moist}`, `{<custom ID>.leaf}`, `{<custom ID>.pm1}`, `{<custom ID>.pm25}`, `{<custom ID>.pm10}`, `{<custom ID>.co2}`, `{<custom ID>.dist}` | a ★ wireless sensor by its custom ID (e.g. `{garten.temp}`; a network sensor's other numbers: `{<custom ID>.<name>}`; saved as `{@<internal ID>.temp}`, so it keeps meaning that sensor — see [Wireless sensors](wireless-sensors.md#mine-received-hidden)); a sensor that is only received (not ★) has no placeholder; the older spellings `{garten_temp}`, `{rf300007DD_temp}`, `{rf1_temp}` are rewritten once at start and on a settings restore (a form refuses them and names the new spelling): temperature, humidity, station pressure, wind, gust, direction, rain total (the sensor's counter), UV, lux, battery (1 = OK), soil moisture (%), leaf wetness (%), PM1 / PM2.5 / PM10 (µg/m³), CO2 (ppm), laser distance (mm) | as above | as above |
| `{<id>.temp}`, `{<id>.hum}`, `{<id>.press}`, `{<id>.lux}` | a [board sensor](settings.md#sensor-list) by its custom ID: a DS18B20 probe's temperature (`{ds1.temp}` by default), an I²C chip's values as the board's air sensor (`{bme280.temp}`, `{bme280.hum}`, `{bme280.press}`, `{veml7700.lux}` by default) | as above | as above |

The [alarm messages and webhook](alarms.md#messages-and-placeholders) use the same placeholders plus the rule's own.

*Logos above are simple illustrations made for this project, not the networks' official logos.*
