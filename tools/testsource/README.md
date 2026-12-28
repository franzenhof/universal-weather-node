# UWN test source

A **development tool**: a small server that answers like another node's `GET /api/data`, so a node can poll it as a
network sensor (REST, format *Universal Weather Node*) and you can test the UI, derived values (absolute humidity, ET0
needs W/m²), dashboard, history, outputs, alerts and `/api/health` without radio hardware. Python 3 standard library only.

> **Never upload test data to public weather networks.** On a node fed by this server turn off every weather network
> upload (AWEKAS, Weather Underground, Windy, CWOP, Ecowitt upload, ...): fake and edge-case values would spoil their
> data, and the `dwd` values are someone else's station. Local outputs (MQTT, Home Assistant, WeeWX, CumulusMX, InfluxDB,
> alerts to your own phone) are what this tool is for.

## Run

```
podman build -t uwn-testsrc tools/testsource
podman run -d --name uwn-testsrc -p 8090:8090 uwn-testsrc
```

or without a container: `python3 tools/testsource/uwn_testsource.py --port 8090 --dwd-station 10655`.

## Profiles

| URL | Content |
|---|---|
| `http://<host>:8090/dwd/api/data` | the latest real observation of a DWD station (via [Bright Sky](https://brightsky.dev), no key): temperature, humidity, dew point, wind (km/h, 10 m, 10-min mean), gust, direction, sea-level pressure (`pressureQnh` only), rain counter / today / 1 h / rate, solar radiation `solarWm2` (kWh/m² in 10 min × 6000 = mean W/m²) and `lightLux` (× 126.7). Cached 5 min. |
| `http://<host>:8090/fake/api/data` | synthetic day cycle for Würzburg (temperature min 05:00 / max 15:00 solar time, RH inverse, wind with gusts, solar radiation following the sun, showers adding to a rain counter) plus the sensor entries `ws90` (WS90), `garten` (WH31) and `DA000001` (Davis ISS with `solarWm2`) in `rfSensors[]` |
| `http://<host>:8090/extreme/api/data` | the `fake` values with one edge case at a time, every 3 min: frost -25 °C, heat 42 °C, 35 m/s gust, heavy rain, RH 100 / 3 %, fields missing, fields `null`, HTTP 503 |

`?units=imperial` returns °F / mph / in / inHg with the matching unit fields (tests the node's conversion), e.g. `.../fake/api/data?units=imperial`.

## Status page

`http://<host>:8090/` has **one tab per profile** (dwd / fake / extreme; the tab remembers itself in the URL hash, the
header shows serving / paused and the last request; refresh every 3 s). A tab shows the URL (copy button), the
serve / pause switch, a table **Station values** (label, value, unit from the message's unit fields; a *Units* selector at
the top switches the whole page to `?units=imperial`), one card per wireless sensor entry (`rfSensors[]`: values, RSSI,
battery, age; each value is followed by the value before its last change, e.g. `9.7 °C (9.5 ↑)`, with the age of the change on hover - kept per profile and unit system in memory on the server, so it survives a page reload) and a **raw JSON** toggle with exactly what `/<profile>/api/data` returns, for comparing with the node.
For `dwd` the tab also shows the station with its name, the time of the DWD observation, the last fetch and the last
error, and a **station choice**: pick one from a short list (Würzburg 10655, Tirschenreuth-Lodermühle 05046, ...) or type
any **DWD station ID or WMO ID**; it is validated with one fetch and then used at once (cache and rain counter restart).
The choice and the switches are kept **in memory only** (a restart returns to `--dwd-station`).
A paused profile answers HTTP 503, so the node counts failed polls and the values go stale after *Fresh for* - the way to
see the staleness handling and `/api/health` DEGRADED.

## Weather situations on demand (fake and extreme)

The *fake* and *extreme* tabs have buttons that override the values for a chosen time (2 / 10 / 30 / 60 min, default 10),
with *back to normal*; the tab header shows the active situation and the time left. On `extreme` they take precedence over
the automatic cycle. Situations: rain light 1 / heavy 30 / cloudburst 80 mm/h (rain rate and the counters grow, humidity up,
solar down), storm (20 m/s, gusts 35 m/s, direction swinging), gale warning (gust 25 m/s), heat (36 °C, RH 25 %, 950 W/m²,
UV 9), tropical night (24 °C), frost (-12 °C), black ice (+0.5 °C, light rain), thunderstorm (ramps: -8 K and +2 hPa over
10 min, gusts 25 m/s, heavy rain), fog (RH 100 %, no wind, little sun) and *sensor silent* (HTTP 503). Situations are
kept in memory on the server. Scriptable:

```
curl -X POST 'http://<host>:8090/fake/scenario?name=rain_heavy&minutes=10'
curl -X POST 'http://<host>:8090/extreme/scenario?name=normal'      # or: curl -X DELETE .../fake/scenario
```

Names: `rain_light rain_heavy cloudburst storm gale heat tropical frost black_ice thunderstorm fog silent normal`.

## On the node

*Settings → Reception → Network sensors*: source **REST**, format **Universal Weather Node**, URL
`http://<this machine's IP>:8090/<profile>/api/data`, poll 60 s, fresh for 10 min (the DWD values change every 10-30 min).
For ET0 pick the sensor's `solar_wm2` (and its temperature, humidity and wind) as the inputs of *ET0* under
*Settings → Station → Derived values*; DWD wind is measured at 10 m (the node's default wind sensor height).

## What the node takes (and what not)

- Every number becomes a value (`temp`, `hum`, `wind`, `rain`, `pressure_qnh`, `dew_point` ... the names of the station table). The unit fields of the message are converted to metric.
- Solar radiation has no fixed station field in the UWN format: `solarWm2` arrives as the plain number `solar_wm2` (wireless entries as `<id>_solar_wm2`). Give it the quantity in *Settings → Values* and use it as the station's solar radiation, then ET0 works.
- The UWN message has **no time stamp**: the node sees only that the poll succeeded, not how old the data is. A DWD observation can be 10-30 min old and still counts as fresh. If DWD is unreachable the last values are served for 15 min (`--max-stale`), then HTTP 503.
- Bright Sky offers only sea-level pressure (`pressure_msl`), so `pressureAbs` is not sent for `dwd`; stations differ in what they measure (Tirschenreuth-Lodermühle sends no wind or pressure). Missing values are left out of the message.
- The DWD rain counter is built from the 10-minute precipitation of each new observation, so it only grows while the server runs.
