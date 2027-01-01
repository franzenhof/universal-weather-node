# Measurement, Derived Values and Units

How the node measures and aggregates each value, what it derives from them, which units it uses and how it checks for new firmware.

[← back to README](../README.md)

## Measurement Principles

**Wind speed:** the anemometer's reed switch closes once per revolution; the ESP32's hardware pulse counter counts without CPU load. Davis: 1 revolution/s = 2.25 mph = 3.62 km/h. The **gust** is the highest **3-second mean** (WMO) — see [Measurement and Aggregation](#measurement-and-aggregation). A sub-sample above 78 m/s (281 km/h, the Davis anemometer's rated maximum) is dropped as implausible.

**Start-up:** for **10 s after the start** the board's pulse inputs (wind, rain, AUX pulses / 2nd anemometer) are read but not counted, while lines and outputs settle — a burst on the wind line right after an update once showed as a 226-km/h gust.

**Wind direction:** the Davis vane is a 20 kΩ potentiometer; the voltage (0–3.3 V) maps linearly to 0–359°, plus the north offset. A 10 kΩ / 1 µF filter (τ on the order of 15 ms including the vane resistance) reduces noise; component references differ between PCB revisions. The cycle value is a **vector average** (sin/cos), so 350° and 10° average to 0°, not 180°.

```
raw (0–4095) → map to 0–359° → + offset → mod 360
```

**Rain:** one pulse per bucket tip (Davis: 0.2 mm).

```
Rain [mm]        = pulses × rainMmPerTip
Rain rate [mm/h] = rain [mm] / (window length [ms] / 3,600,000)
```

The window is the cycle (or the output's own send interval), but **at least 5 minutes**: with a shorter cycle (e.g. MQTT every 10 s) the rate is taken over the last 5–5.5 minutes instead, so a single 0.2-mm tip reads 2.4 mm/h, not 72 mm/h. Right after the start the rain so far is spread over 5 minutes. The amounts (rain per cycle, rain today …) are not affected.

"Rain since start" survives restarts, watchdog resets and OTA updates; only a power cut, downlink `0x01` or *Reset rain statistics* (*Settings → System → Reset values*) resets it.

**Temperature probes (DS18B20):** up to 3 probes, found automatically every cycle (hot-pluggable). The order follows their ROM addresses. The probes are read 760 ms after the conversion was started (the datasheet's 750 ms at 12 bits), not when the bus reports the conversion done: some probes (copies) report it at once and would be read mid-measurement, with a bad checksum. The log notes such a probe once after the start (*reports its measurement done after 0 ms … probably a copy, or wired with two wires only*); nothing to do, its values are right. A probe on two wires (parasite power, DQ and GND only) cannot signal either - wire VDD to 3.3 V. The loop goes on meanwhile. A probe that still reads with a bad checksum is read again up to two more times, then its value is empty for this cycle; the switched bus supply is turned off on the V4 Full / V4 Light after reading, and the next cycle searches the bus again.

**Air pressure (BME280 or a wireless sensor with a barometer, see [value sources](wireless-sensors.md#station-values)):** the station pressure is converted to sea level (QNH) using the configured altitude — the same formula for both (with the *QFF* option of *Sea-level pressure* the DWD's reduction formula is used instead, see [Settings](settings.md)):

```
QNH = absolute pressure × (1 - 0.0000226 × altitude[m])^(-5.255)
```

The air sensors (BME280, BMP581, BMP390, BMP280, SHT4x — any mix, see [air sensors](minimal-build.md#air-sensors-bme280-bmp390-bmp280-sht4x)) are **hot-pluggable**: a missing chip is probed again at every slow sample and re-initialized as soon as it answers. Temperature / humidity come from the SHT4x, else the BME280; pressure from the BMP390, else the BME280, else the BMP280.

## Measurement and Aggregation

The node samples once and aggregates **separately for every transmission path**, so LoRaWAN, MQTT and the weather networks can use different intervals without disturbing each other.

**Sampling and resolution per sensor**

| Sensor | Sampled | Resolution | Notes |
|---|---|---|---|
| Wind speed | every **wind sample interval** (1 s or 3 s): pulses counted by hardware since the last sample | Davis: 1 pulse/s = 1.006 m/s; over a 3-s gust window 0.34 m/s | pulses are never lost between samples; means are pulse-weighted (pulses / time) |
| Wind direction | with every wind sample | 1° (pot. vane, 12-bit ADC averaged) or the calibrated table steps | vector average (sin/cos): 350° and 10° → 0° |
| Rain | pulses counted continuously, read with every wind sample | 1 tip (Davis 0.2 mm) | one running total (`rainSinceStart`); each path reports the difference since its own last send |
| Air sensors (BME280 / SHT4x: temperature, humidity; BME280 / BMP581 / BMP390 / BMP280: pressure) | every 10 s, at least once per base cycle | BME280: 0.01 °C / 0.008 %rH / 0.18 Pa (sensor) | average of the readings in the base cycle |
| DS18B20 | once per base cycle (~750 ms conversion) | 0.0625 °C | |
| UV, AUX analog, 2nd anemometer (V4 Full) | with every wind sample | 12-bit ADC | average / gust per base cycle |
| Battery, CPU temperature | once per base cycle | | |

**Base cycle:** the **measurement cycle** (*Settings → Values → Measurement*, default 30 s), independent of the send intervals. At its end the status page, REST API (`/api/data`), display, dashboard history, records and alarms get the cycle's values, and every output whose own interval is up sends — LoRaWAN, MQTT and Loxone each keep their own window (wind mean / gust and rain since their last send), so a 300-s LoRaWAN uplink still covers 300 s. If a send interval is not a multiple of the measurement cycle, the cycle shortens to the greatest common divisor (60 s and an MQTT interval of 90 s → 30 s; never below 10 s — otherwise the shortest interval); an output can also be faster than the cycle. The first cycle completes 30 s after the start. **LoRa-only low-power mode** keeps the old behaviour: the cycle is the LoRaWAN interval, the node sleeps in between. Up to rc.8 the base cycle was the shortest send interval (the LoRaWAN interval even with LoRaWAN off), so e.g. the chart got a value only every 5 minutes.

**Gust:** the highest 3-second mean (WMO-No. 8). With 1-s sampling that is the pulses of the last three samples, with 3-s sampling one sample. A single 1-s spike is therefore averaged out, as at official stations. 3-s sampling uses fixed, non-overlapping windows: slightly fewer wake-ups (low-power mode), but a peak that straddles two windows reads a little lower. Faster sampling than 1 s does not improve the 3-s gust; at 0.5 s one pulse would already be 2 m/s.

**Aggregation per path**

| Path | Interval | Wind speed / gust / direction | Rain | BME280, DS18B20, other |
|---|---|---|---|---|
| LoRaWAN | LoRaWAN interval (stretched for 1 % airtime) | *Interval*: mean, highest 3-s gust and vector-mean direction since the last uplink — or *10 min* (setting) | since the last uplink; rate = amount / window | latest base-cycle values |
| MQTT | MQTT interval | *Interval* since the last publish — or *10 min* (setting) | since the last publish | latest base-cycle values |
| Weather networks | each network's upload interval | always **10-min WMO values**: 10-min mean, highest 3-s gust and vector-mean direction of the last 10 minutes | rate averaged over the upload window, daily total | averaged over the upload window |
| Status page, REST, dashboard history | base cycle | base cycle (interval) | since the last base cycle | base cycle |

- **Interval** is the right choice when the data is aggregated further downstream (e.g. Grafana computing 10-minute means: average the means, take the `max()` of the gusts, vector-average the direction — and use only one path per measurement, LoRaWAN *or* MQTT).
- **10 min** delivers ready-to-use values comparable with official stations, for receivers without their own aggregation (e.g. Home Assistant). Do **not** average these again downstream — that smears the means and counts gusts several times.
- The wind ring keeps the last 10 minutes of wind samples (about 4 KB). A wireless wind source is kept in 15-s buckets (10 to 10.25 min, about 1 KB), whatever its packet rate (Davis 2.56 s, WS80 4.75 s, a network source as often as it is pushed). After a restart the 10-min values cover the buffered span only.
- **Timing:** the node only waits the remaining time of each interval, so measuring and sending don't add up. The minimum configurable LoRaWAN interval (5 s) is not a legal transmit interval: the node stretches it to keep **1 % airtime** at the current data rate (SF7, 27 bytes: ~7 s; SF12: ~150 s; shown on the status page). On TTN also apply the [daily fair-use budget](lorawan.md#the-things-network-ttn).

## Derived Values

Computed on the node from the measured values — the same numbers in JSON/MQTT, Home Assistant, on the status page, the dashboard and (where supported) the weather networks. LoRaWAN carries no extra bytes: the [decoder](../chirpstack/decoder.js) computes dew point, feels like, cloud base, the compass text and the warnings from the decoded values itself (`dew_point`, `feels_like`, `cloud_base_m`, `wind_direction_text`, `warnings`).

| Value | How | Needs |
|-------|-----|-------|
| Dew point | Magnus formula (17.62 / 243.12 °C) | temperature + humidity |
| Feels like | wind chill (JAG/TI, at ≤ 10 °C and wind > 4.8 km/h), else heat index (NWS, from 26.7 °C), else the air temperature | temperature (+ wind / humidity) |
| Cloud base | 125 m per K of temperature − dew point spread, above the station (cumulus estimate) | temperature + humidity |
| Pressure tendency (3 h) | QNH now minus 3 h ago: *steady* (< 0.1 hPa), *slowly* (< 1.6), normal (< 3.6), *quickly* (< 6), *very rapidly* | pressure source (BME280 or a wireless barometer), 3 h of history after a start |
| Weather trend | barometer rule of thumb: *storm warning* (falling ≥ 6 hPa / 3 h), *worsening* (≥ 1.6), *improving* (rising ≥ 1.6), else *settled* (QNH ≥ 1020), *unsettled* (< 1000) or *no change* — not a forecast model | as above |
| Temperature trend (1 h) | now minus 1 h ago | 1 h of history (shown after about 1 h, the pressure tendency after about 3 h) |
| Rain last hour / 24 h | sum of the 5-min history buckets (fixed 5-min windows, each with the cycles that ended in it) that lie completely inside the window, plus the current one — never longer than 1 h / 24 h, at most one bucket shorter (since start if shorter) | rain source |
| Rain this week / month / year | ISO week (Monday start), calendar month and year, local time (NTP); kept like the daily values below | rain source, time |
| Rain today / yesterday, last rain | local days (NTP); kept in RTC RAM and — with *Keep rain statistics over a power cut* (default on) — saved to flash at most once per hour and before every planned restart or update, so updates lose nothing and a power cut at most the last hour (after a cut of two or more days *yesterday* is unknown); rain before the first time sync after a restart counts as today | rain source, time |
| Sunshine today / yesterday | time with the selected light source ≥ 15 000 lx — an estimate of the WMO 120 W/m² threshold; a lux sensor sees global, not direct radiation. Option (*Settings → Values → Measurement → Sunshine duration*, parameter 65): solar radiation ≥ 0.4 × the clear-sky maximum at the current sun elevation (above 3°) — closer to the WMO definition, for a W/m² sensor (Davis solar radiation) with latitude / longitude set; or the Météo-France threshold (same sensor), see [Sunshine duration methods](#sunshine-duration-methods) | light source (VEML7700 / BH1750 on the board, Bresser 7-in-1, Davis solar) |
| 10-min wind (WMO) | mean speed of the last 10 minutes, highest 3-s gust in them, vector-mean direction — the values the weather networks get; with a wireless anemometer from its packets | wind source |
| Beaufort | force 0–12 of the 10-min mean wind (WMO table, speed rounded to 0.1 m/s) | wind source |
| Wind run today | the distance the wind travelled since local midnight: each cycle's mean wind × the cycle's length (a gap over 30 min counts nothing); kept like the daily rain values below | wind source, time |
| Rain event | rain since the first rain after **6 h without rain**; 0 once 6 h pass without rain again (with the start time); kept like the daily rain values below | rain source, time |
| Vapour pressure deficit (VPD) | saturation minus actual vapour pressure (Magnus), kPa — for plants / greenhouses | temperature + humidity |
| Absolute humidity (`station.abshum`) | water vapour per volume of air, g/m³: 216.7 · e / (273.15 + T), e from the Magnus formula — always g/m³ | temperature + humidity |
| Reference evapotranspiration ET0 (`station.et0_rate`, `station.et0_day`) | FAO-56 Penman-Monteith for an hourly step (FAO Irrigation and Drainage Paper 56, eq. 53): what a short, well-watered grass surface would evaporate, in mm/h (in/h with imperial units); the net radiation from the measured solar radiation and the sun's position at the node's latitude, longitude, altitude and time; the wind converted from the set *Wind sensor height* (*Settings → Values*, below the derived values, default 10 m) to 2 m; the pressure from the station's absolute pressure (none: from the altitude). At night Rs/Rso = 0.8 as in FAO-56 Example 19. `et0_day` is today's sum (rate × cycle length since local midnight, in mm / in); it is kept across a restart (update, watchdog), a power cut starts it again at 0 | temperature, humidity, wind, **solar radiation in W/m²** (`station.solar`: a sensor that sends W/m², e.g. Davis solar radiation, or a lux-only light source converted with *lx per W/m²*, default 126.7 - an approximation, a real W/m² sensor is better), latitude / longitude / altitude, time |
| Warnings | *frost* (T ≤ 0 °C), *fog/dew* (spread ≤ 1 K and RH ≥ 95 %), *sultry* (dew point ≥ 16 °C) | temperature (+ humidity) |

Which sensor feeds each value group is set with the [value sources](wireless-sensors.md#station-values); with *Auto* the board sensor comes first, then your ★ sensors in their order (the arrows on the settings page); without ★ sensors sensors 1–4 in Ecowitt's sensor order (not for the temperature: that needs a ★ sensor) (e.g. wind WS90 > WS80 > WS85 > WS69 > WS68, rain WH40 > WN20 > WS69 > the piezo arrays) and otherwise by number.

All values above use the **calibrated** main values (offsets / factors applied where the value enters, at its sensor, see [Calibration](settings.md#calibration)).

Longer statistics (summer/frost days, multi-year series) are a job for your database — e.g. InfluxDB/Grafana or Home Assistant's long-term statistics fed by MQTT; the node keeps up to 2 years of [history](api.md#history-ranges-and-buckets) (daily values), plus the records below.

### Records

Minimum and maximum **with their time** of temperature, humidity, pressure (QNH), the maximum gust and rain rate, plus the largest **daily rain** — for **today, yesterday, this month, this year and all time** (the daily rain: month, year, all time). Fed every measurement cycle from the selected (calibrated) values; the gust is the cycle gust of the wind source, the rain rate the cycle value (over at least 5 minutes, see above). Days, months and years roll over at local midnight (time zone setting), so the records need the clock (NTP); before the first sync nothing is recorded. "Yesterday" is the last day the node saw.

**Records of any value** (4.1.0): *Settings → Values → Values*, column **Records** — tick it on any numeric measurement (a measurement or wind speed, not a counter, direction or text) whose *History* is ticked, e.g. a WN38 globe temperature, a soil sensor, CO₂ or a computed WBGT; the node keeps the same periods (minimum and maximum with time) for it. Up to **32 values** with the station's five (~4 KB of PSRAM and flash); the line under the list counts them, more are refused when saving. The station's temperature, humidity, pressure, gust and rain rate are entries like the others, always ticked (they feed today's extremes and the dashboard). Unticking a value deletes its records at *Save*. A value whose sensor is deleted loses its records; a renamed key keeps them. After a restart today's minimum / maximum is refilled from the value's history (that is why History is needed), and removing values from the history (dashboard *Remove values*) rebuilds the records of that value over the range.

Kept in flash (namespace `records`, key `v2`, up to ~3.9 KB; the station's part also in the old layout `v1`, ~430 bytes, for a rollback): written at most once per hour, at the day change, after a change of the ticks and before every planned restart or update — a power cut loses at most the last hour. The first start of 4.1.0 takes the station's records of 4.0 over unchanged. Reset in *Settings → System → Reset values* (today … this year, or everything including all time; parameter 64) — for all values with records. The [history backup](settings.md#history-backup) carries them.

Output: the full set in `GET /api/records` ([API](api.md#records); the other values in `values`) and the dashboard's *Records* panel (one row per value); today's minimum / maximum temperature and maximum gust also in `/api/data` (`tempMinToday`, `tempMaxToday`, `gustMaxToday`) and therefore in MQTT, Home Assistant (*Temperature Min / Max Today*, *Gust Max Today*) and Loxone.

### Sun and Moon

Computed on the node from latitude / longitude (*Settings → Basics → Location* or wizard step 4) and the clock — no internet service: **sunrise, sunset** (upper limb, standard refraction −0.833°), **civil twilight** begin / end (−6°), **solar noon**, **day length**, the current **sun elevation**, the **clear-sky solar maximum** (Haurwitz model, W/m²), **moonrise, moonset, moon transit** (highest point), **moon illumination** and **phase** (eight phases). Events belong to the local day; one that does not happen that day is left out — polar day / night (`polar`), days without moonrise or moonset. Accuracy: sun about ±1 min, moon about ±2 min against the U.S. Naval Observatory (tested). Own implementation of the published NOAA / Meeus solar equations and the Astronomical Almanac's low-precision moon series.

Output: the `astro` object in `/api/data` (only with a location and a synced clock; times in UTC ISO 8601), the dashboard's *Sun & moon* panel (with a hint when the location is missing), Home Assistant (*Sunrise*, *Sunset*, *Moonrise*, *Moonset* as timestamps, *Moon Phase*, *Moon Illumination*) and Loxone (`astro…`, times as minutes since local midnight).

### Sunshine duration methods

*Settings → Values → Measurement → Sunshine duration* (parameter 65):

- **Illuminance ≥ 15000 lx** (default): any light source, an estimate of the WMO 120 W/m² threshold.
- **Solar radiation ≥ 0.4 × clear-sky maximum** (WMO-like): the sun is above 3° and the measured global radiation reaches 0.4 × the Haurwitz clear-sky maximum for the current sun elevation.
- **Solar radiation > Météo-France threshold**: the sun is above 3° and the measured global radiation exceeds `(0.73 + 0.06 · cos(2π · doy / 365)) · 1080 · sin(h)^1.25` W/m², with h the sun elevation in degrees and doy the day of the year (UTC). Implemented from the published formula; it was validated at about 44° N against a pyranometer. It tends to count more sunshine than the 0.4 × clear-sky rule in hazy or low-sun conditions. In forums it is also called the "Plévenon formula".

Both radiation methods need W/m² and latitude / longitude; without them the illuminance threshold is used. W/m² comes from a sensor that sends it (Davis solar radiation). Sensors that only send illuminance (Ecowitt WS68 / WS80 / WS90 / WH65) are used through the setting *Illuminance ↔ W/m²: lx per W/m²* (default 126.7, the factor of Ecowitt consoles; 0 = off): W/m² = illuminance / factor, only when no sensor value in W/m² exists — the same `station.solar` the outputs get. This is an approximation (the ratio depends on the spectrum and on clouds), and the Météo-France coefficients were validated with a pyranometer, not with a lux sensor, so expect a deviation (parameter 70, value × 10). References: Météo-France method as discussed on [Infoclimat](https://forums.infoclimat.fr/f/topic/17151-calcul-duree-ensoleillement/); WMO / Vuerich, [Sunshine Duration](http://meteo-sciez.fr/O1_07_Vuerich_Sunshine_Duration.pdf); WeeWX extension [sunduration](https://github.com/Jterrettaz/sunduration).

## Value names

One spelling names a value everywhere it can be written: formulas of computed values, the sources of virtual sensors, alarm texts, the webhook, custom uploads, display screens.

| Name | Meaning |
|---|---|
| `temp`, `rain_day`, `time_local` … | the built-in values of the station (the placeholder list in the settings shows them) |
| `station.<key>` | the station's resolved values (`station.dew`, `station.vpd` …) |
| `<custom ID>.<key>[.<view>]` | a value of a sensor: `garten.temp`, `ext.soil_moisture`, `ds1.temp`; custom IDs and keys in any case, the view `.age` gives the seconds since the last update |

Texts are stored with the sensor's internal ID (`@L3F9A2C.temp`), so renaming a custom ID breaks nothing; formulas keep the custom ID and follow a rename.

The older spellings (`garten_temp`, `rf17000008_temp`, `rf3_temp`, `@L3F9A2C_temp`, a virtual sensor's bare `ds1`) are **rewritten once** in everything that is stored - at start and when a settings backup is restored. A name that has no sensor to point at (an `rf<ID>_` of a sensor that is only received and not ★, an `rf<N>_` of an empty slot) stays as text, gives no value and is listed on the status page. In a form an older spelling is **refused**, and the message names the spelling to write instead.

### Station names (views)

The station's stateful values are views of a base value, written `station.<value>.<view>`. Home Assistant, JSON, InfluxDB, MQTT topics and the LoRaWAN payload keep their names (`/metrics` writes the named views as `value="rain",view="rate"`, the running total as `value="rain"`); only the names you type (formulas, placeholders, alarms, output fields, recorded values, charts) changed. An old name is read in the new form when the node starts and is written in the new form with the first save.

| Before | Now | Before | Now |
|---|---|---|---|
| `wind_10m` | `station.wind.avg10m` | `rain_day` | `station.rain.today` |
| `gust_10m` | `station.wind.gust10m` | `rain_yesterday` | `station.rain.yesterday` |
| `dir_10m` | `station.dir.avg10m` | `rain_week` / `rain_month` / `rain_year` | `station.rain.week` / `.month` / `.year` |
| `ptend3h` | `station.qnh.trend3h` | `rain_1h` / `rain_24h` | `station.rain.1h` / `.24h` |
| `temp_trend` | `station.temp.trend1h` | `rain_rate` | `station.rain.rate` |
| `temp_min_today` / `temp_max_today` | `station.temp.min_today` / `.max_today` | `last_rain` | `station.rain.last` |
| `gust_max_today` | `station.gust.max_today` | `sun_today` / `sun_yesterday` | `station.sun.today` / `.yesterday` |
| `wind_run_today` | `station.wind_run.today` | `rain` (the cycle's increase) | `station.rain.delta` |
| `rain_total` | `station.rain` (the reading) | | |

The short placeholder names (`{rain_day}`, `{wind_10m}`, `{ptend3h}` ...) stay as they are.

Every other view a base row offers works the same way: `station.hum.max24h`, `station.temp.avg1h`, `station.wind.min_today`, `station.sun.month`, `station.wind_run.week` (the base rows `sun` and `wind_run` are counters of the rain record and offer `today` ... `year` and `last`). Today's minimum / maximum and the counter periods need nothing; the sliding views (`avg1h`, `min24h`, `trend1h`, `10m` ...) need a window (*Sliding views*, the ref `station.<key>` in the list, shared with the sensors' windows and their 48 KB budget) or a recorded history of the base row. A history may record the views `rate` (of a counter), `avg10m`, `gust10m`, `trend1h` and `trend3h` as values of their own (`station.hum.avg10m`, `garten.rain.rate`); the column holds the view's result, the other views are derived from the value, its band or the chart. In the dashboard editor a curve has a view select for these; picking one records the view with the next save.

### Views in the outputs

Besides the value itself, a sensor's value can send any view it offers (its kind decides which: measurement `avg10m` `avg1h` `min_today` `max_today` `min24h` `max24h` `trend1h` `trend3h` `age`, counter `total` `delta` `rate` `10m` `1h` `24h` `today` `yesterday` `week` `month` `year` `last` `age`, direction `avg10m` `age`). Nothing is sent until a view is selected for an output; a view that has no number yet (window not filled, no history) is left out until it has one.

| Output | Where the view goes |
|---|---|
| MQTT / REST data | `views{"<custom ID>":{"<key>":{"<view>":number}}}` next to `values{}`; one topic per value: `<prefix>/sensors/<custom ID>/<key>/<view>` |
| Home Assistant | an entity `<node>_val_<internal ID>_<key>_<view>`, name *garten rain today*; state class `total_increasing` for `total` and the periods `today` ... `year` (HA treats the drop at the start of a period as a new cycle), `measurement` for sliding sums, `delta`, `rate`, averages, extremes and trends, none for `yesterday`; `last` is a `timestamp`, `age` a diagnostic `duration` |
| InfluxDB | one line `<measurement>_values,sensor=<custom ID>,view=<view>` per sensor and view |
| `/metrics` | the label `view="<view>"` on the family of the result's quantity (a `rate` of a depth is `uwn_precipitation_rate_mm_per_hour`, other results are plain numbers) |
| Loxone | `<custom ID>_<key>_<view>` |

The results are in the value's own unit (a `rate` per hour, a `trend` a difference, `last` an epoch, `age` seconds); `/api/data` stays as it is, every view is readable through `GET /api/views`. A value of the kind *counter* itself is sent to Home Assistant as `total_increasing`.

The station's base rows send views the same way (`station.hum.max24h`, `station.sun.month`, `station.wind_run.week`): topic `<prefix>/sensors/station/hum/max24h`, `views{"station":{"hum":{"max24h":v}}}`, entity `<node>_val_station_hum_max24h`. A named station view (`station.rain.today`) is a row of its own and keeps its place and wire name. **Sunshine and wind run** have sliding windows like the rain (`station.sun.10m`, `.1h`, `.24h`, `station.wind_run.1h` ...) once *Sliding views* is ticked for the row. How views are picked in the settings (view select, *Sliding views*, the *Views* list, the output trees) is in [Settings](settings.md#values-of-the-sensors).

## Units (Metric/Imperial)

One switch, **Units**, sets the unit for everything the node sends and shows:

| Units | Wind | Rain | Temperature | Pressure | Cloud base |
|-------|------|------|-------------|----------|------------|
| Metric | km/h, m/s or mph | mm, mm/h | °C | hPa | m or ft |
| Imperial | mph | in, in/h | °F | inHg | ft |

- Wind direction, humidity and battery voltage are always °, % and V.
- **LoRaWAN:** values are converted before sending; a status bit tells the decoder which units are in use. Imperial rain and pressure use a finer resolution on the wire.
- **MQTT/REST:** field names stay the same; the `*Unit` fields tell you the unit.
- **Values of the sensors** (`values` / `views` in the MQTT data, *one topic per value*, Home Assistant, Loxone) follow the same switch (4.1.1). **`/metrics`** (Prometheus base units) and **InfluxDB** stay metric. A single value in another unit: a computed value with `convert()` ([formula language](design/formula-language.md)).
- **Home Assistant:** units update on the next MQTT reconnect.
- The dashboard has its own Metric/Imperial toggle that only affects your browser.
- Internally the node always calculates in m/s, mm, °C and hPa; the weather networks always get the units their protocol expects.

## Firmware Update Check

With *Check daily for newer firmware* on (web settings, *Firmware update check*; off by default), the node asks a version list once a day (an hour after a failed try) — by default this project's GitHub releases (`https://api.github.com/repos/franzenhof/universal-weather-node/releases`; nodes that still have the former internal Gitea URL are moved to it automatically), any Gitea `…/tags` or GitHub `…/releases` URL works — and shows a newer version on top of the status page and in *Settings → System → Firmware update* (with a link to the release notes), as `firmwareUpdate` in JSON, MQTT and Home Assistant. With a GitHub releases URL, **Install now** there downloads the release's `universal-weather-node-<version>.bin` and installs it after a confirmation (admin password needed): the file size and SHA-256 come from the release record, read over TLS verified against GitHub's root certificates, and the new firmware becomes the boot one only if both match — on any error the running firmware stays. Otherwise install it by hand ([OTA](installation.md#firmware-update-ota)). Pre-releases count: `2.0.0-beta.3` is newer than `2.0.0-beta.2`, `2.0.0` newer than any `2.0.0-beta` (tags compared case-insensitively, a `-dirty` build counts as the release). GitHub release lists are read with `per_page=5` and streamed, so long release notes don't exhaust the heap.
