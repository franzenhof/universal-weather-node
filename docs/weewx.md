# Using the Node with WeeWX

The node as the **radio front end** of a [WeeWX](https://weewx.com) station: it receives Davis, Ecowitt, Bresser and TFA sensors (and its own BME280, DS18B20 …) directly. WeeWX keeps the archive, the reports and the uploads; the node replaces the console / WeatherLink Live / gateway or an `rtldavis` SDR setup.

[← back to README](../README.md)

Without WeeWX the node runs on its own (dashboard, history, records, [weather networks](weather-networks.md)); with WeeWX you can leave all of that off and use it only as the receiver.

Two ways to get the values into WeeWX:

- **The WeeWX driver** (`user.uwn`, [`tools/weewx`](../tools/weewx/README.md)) — recommended. Live values and the node's own archive records, with backfill after an outage.
- **MQTTSubscribe** — the simple alternative: live values over MQTT, no backfill. [Jump to it](#option-b-mqttsubscribe).

## Quick start (driver)

1. Node: *Settings → Outputs → WeeWX*: switch **Enable WeeWX output** on, archive interval 5 min, save.
2. Download and install the extension: `wget -O /tmp/weewx-uwn-1.1.0.zip https://github.com/franzenhof/universal-weather-node/raw/main/tools/weewx/weewx-uwn-1.1.0.zip`, then `weectl extension install /tmp/weewx-uwn-1.1.0.zip` (the ZIP is [`tools/weewx/weewx-uwn-1.1.0.zip`](../tools/weewx/weewx-uwn-1.1.0.zip) in the repository; also attached to the GitHub releases).
3. `weectl station reconfigure --driver=user.uwn`, set `host = <node address>` in `[UWN]` and `record_generation = hardware` in `[StdArchive]`.
4. For metric units set `target_unit = METRICWX` in `[StdConvert]` before the database is created (WeeWX's default is US).
5. Keep the node's measurement cycle at 30–60 s, restart WeeWX. Details below.

*What you should see:* the node's status page shows the WeeWX output as *On - the first record comes at the end of the current 5-min interval*, later the number of records kept; in WeeWX a new archive record arrives every 5 minutes with the node's time stamp.

## Option A: the WeeWX driver

### What it does

- **Loop packets** come from the node's live stream `/api/weewx/live` (Server-Sent Events).
- **Archive records** are made by the node, aligned to the clock, with the interval you set on the node. With `record_generation = hardware` WeeWX stores these records with the node's time stamps; it does not build them from loop packets. A record is normally closed within 20 s after its period ends (a long upload can delay it; the driver's gap fill then catches up), also when the node's measurement cycle is longer, and the node then sends a loop packet without values so WeeWX fetches it at once (WeeWX asks for a record on the first loop packet more than `archive_delay`, default 15 s, after the period's end; with a larger `archive_delay` the record waits for the next measurement cycle). A record is the mean of the cycles in its period: with a 300 s cycle and a 5-min interval it holds one measurement. **Keep the measurement cycle (*Settings → Values → Measurement*) at most half the archive interval**, best 30–60 s: at a 5-min interval at most 150 s.
- **Backfill:** at the start of WeeWX, and after every dropped connection, the driver reads the missing records from `/api/weewx/records`, oldest first, and skips what WeeWX already has. So a WeeWX stop, a network cut or a node restart leaves no gap, as long as the node still holds the records (see the depth below).

The node is not meant for the public internet; WeeWX and the node must be on the same network. The driver is MIT licensed, Python standard library only, WeeWX 5.x.

### 1. The node

*Settings → Outputs → WeeWX* (see [Settings](settings.md)):

1. Switch **Enable WeeWX output** on.
2. **Archive interval:** 1, 5, 10 or 15 min.
3. **Depth in RAM:** 1–7 days. The records are kept in the node's PSRAM.
4. Optional **Keep across restarts** with **Depth on flash** up to 14 days. Without it the records are in RAM only and are gone after a restart; with it every record is also written to day files on the `files` partition.
5. The field mapping below the form decides which node value feeds which WeeWX column (the fields are listed [below](#fields)).

The depth is cut to what fits. The settings page says so, and the status shows it: e.g. at 1 min the RAM holds 6 of the 7 days set.

Records are made only with a valid clock (NTP, GNSS, or the clock the RTC kept across a soft restart). Before that `/api/weewx/records` returns an empty list.

### 2. WeeWX

The extension ZIP is in the repository: [`tools/weewx/weewx-uwn-1.1.0.zip`](../tools/weewx/weewx-uwn-1.1.0.zip) (also attached to the GitHub releases). Download it first: WeeWX before 5.7 cannot install from a GitHub URL directly (it takes the file name from a header GitHub does not send; fixed in WeeWX 5.7). `curl -L -o` works as well as `wget -O`:

```
wget -O /tmp/weewx-uwn-1.1.0.zip https://github.com/franzenhof/universal-weather-node/raw/main/tools/weewx/weewx-uwn-1.1.0.zip
weectl extension install /tmp/weewx-uwn-1.1.0.zip
weectl station reconfigure --driver=user.uwn
```

The install adds a `[UWN]` section to `weewx.conf` with every key, its default and a comment (driver 1.0.1 and later). Set the node's address there and let WeeWX take the node's records:

```ini
[UWN]
    driver = user.uwn
    host = 192.168.1.50      # name or IP of the node
    port = 80

[StdArchive]
    record_generation = hardware
```

For metric units also set the unit system of WeeWX's database now (**before the database is created**, it cannot be changed afterwards): in `[StdConvert]` `target_unit = METRICWX` (or `METRIC`). A stock `weewx.conf` has `US`; the node sends METRICWX and WeeWX converts, see *Units* below.

Restart WeeWX. WeeWX reads the archive interval from the node at start; after you change it on the node, restart WeeWX.

All keys of `[UWN]`:

| Key | Default | |
|---|---|---|
| `host` | | node name or IP |
| `port` | 80 (443 with `https = True`) | web port |
| `https` | False | use HTTPS |
| `verify_tls` | True | False accepts the node's self-signed certificate (the connection stays encrypted, the node is not verified) |
| `timeout` | 45 | seconds without data before reconnecting (the node pings every 20 s) |
| `max_backoff` | 60 | longest wait between reconnects in seconds |
| `archive_wait` | 20 | at the end of an archive period: seconds to wait for the node's record of that period (it follows the loop packet that ends the period by about a second) |
| `page_limit` | 500 | records per request when reading `/api/weewx/records` (the node allows at most 500) |

Test the node without WeeWX (only Python 3): `python3 bin/user/uwn.py --host 192.168.1.50` prints `/api/weewx`, a few record pages and then the live events. More in the [driver README](../tools/weewx/README.md).

### Fields

The node sends these WeeWX columns, all in **METRICWX** units (`usUnits` 17). A column the node has no value for is absent in the record, never 0. The rule says how a record is built from the measurement cycles of its interval.

| WeeWX column | Unit (METRICWX) | Rule per interval | Default source |
|---|---|---|---|
| `outTemp` | degree_C | mean | station temperature |
| `outHumidity` | percent | mean | station humidity |
| `barometer` | mbar (hPa) | mean | station pressure at sea level (QNH) |
| `pressure` | mbar (hPa) | mean | station pressure (absolute) |
| `windSpeed` | meter_per_second | mean | station wind |
| `windGust` | meter_per_second | max | station gust (highest of the interval) |
| `windDir` | degree_compass | vector | station wind direction (vector mean) |
| `rain` | mm | sum | station rain (increases of the rain counter) |
| `rainRate` | mm_per_hour | mean | station rain rate |
| `radiation` | watt_per_meter_squared | mean | station solar radiation |
| `UV` | uv_index | mean | station UV index |
| `inTemp` | degree_C | mean | off until you map a value |
| `inHumidity` | percent | mean | off until you map a value |
| `extraTemp1-3` | degree_C | mean | off until you map a value |
| `extraHumid1-3` | percent | mean | off until you map a value |
| `soilTemp1-4` | degree_C | mean | Auto: the soil temperature sensors |
| `soilMoist1-4` | percent | mean | Auto: the soil moisture sensors |
| `leafWet1-2` | percent | mean | Auto: the leaf wetness sensors |
| `pm2_5` | microgram_per_meter_cubed | mean | Auto: the air quality sensor |
| `lightning_strike_count` | count | sum | Auto: the lightning sensor (increases of its counter) |
| `lightning_distance` | km | min | Auto: the lightning sensor (nearest strike) |
| `rxCheckPercent` | percent | mean | Auto: reception of the sensor behind `outTemp` (the main transmitter) |
| `txBatteryStatus` | 0 = OK, 1 = low | max | Auto: battery of the sensor behind `outTemp` |
| `outTempBatteryStatus`, `windBatteryStatus`, `rainBatteryStatus`, `uvBatteryStatus` | 0 / 1 | max | Auto: battery of the sensor behind `outTemp`, `windSpeed`, `rain`, `UV` |
| `signal1-8` | percent | mean | off until you choose a sensor: its reception |
| `batteryStatus1-8` | 0 / 1 | max | off until you choose a sensor: its battery |

The columns of the station (`outTemp` … `UV`) follow the station values of the node; the others you map in the field mapping. For anything else there are the [free columns](#free-columns). The sensor status columns are described [below](#sensor-status). **`soilMoist` and `leafWet` are percent:** WeeWX's own unit groups for them are centibar and a count, so the driver marks these columns as `group_percent` and does not convert them. The full format is in the [API](api.md#weewx).

### Free columns

Below the fixed columns the field mapping has **24 free rows** (*Settings → Outputs → WeeWX → Field mapping → Free columns*): a WeeWX column name of your choice, any value of the node (a sensor's value, a station row, a computed value or formula) and a rule. Use them for the columns WeeWX has but the table above does not (`co2`, `pm1_0`, `pm10_0`, `extraTemp4`–`8`, `extraHumid4`–`8` …), for columns a former driver wrote (e.g. the names of the GW1000 driver), or for columns of your own.

- **Name:** letters, digits and `_`, not starting with a digit, at most 31 characters; not a fixed column of the table above, not twice, not `dateTime`, `usUnits` or `interval` (SQLite ignores the case, so the node does too). A row without a name is not sent.
- **Rule:** *Auto* takes the value's kind: a direction gives the vector mean, a counter (a rain total, an energy meter) the sum of its increases, anything else the mean of the interval. Or choose *Mean*, *Highest*, *Lowest*, *Vector mean* or *Sum of increases* by hand — e.g. *Highest* for the highest temperature of the interval.
- **Units:** the value goes out in the node's metric unit, with the decimals of its kind. `/api/weewx` names the WeeWX unit where the node's unit is the METRICWX unit of a WeeWX group (°C, %, hPa, V, A, W, ppm, µg/m³, lux, m/s, m, mm, mm/h, UV index, compass degrees); the driver (1.1.0 and later) gives a column WeeWX does not know that group. A column WeeWX knows keeps its own group. Values without a fitting group (kWh, kPa, g/m³, plain numbers) go in as they are.
- **The database:** every free column is in the loop packets and the archive records WeeWX receives, whether the database has it or not, so alarms, `StdCalibrate` and other services can use it. WeeWX only *archives* the columns of its database: to keep a value, add its column once, with WeeWX stopped: `weectl database add-column co2`. A value you only need live (e.g. a leak state for an alarm) needs no column. The driver names the free columns in the WeeWX log at start.
- **Renaming:** a new name or another value makes the row a new column from now on: records the node still holds from before go out without it, never under the new name.
- **Memory:** a free value takes 4 bytes per record (the fixed columns 2), so large numbers (lux, CO2, kWh totals) keep their precision. At 1 min with every column there is, the RAM ring holds 1 day; the line under the form shows what fits.

### Sensor status

The battery and reception columns fill the **Sensor Status** section of the Seasons skin (WeeWX 5 lists all of them in its `skin.conf`; it shows the section once a column has data). They come from the node's radio sensors — Ecowitt, Bresser, TFA, Davis … A board chip or a REST / MQTT network sensor has no battery or reception state, so its status column stays empty; a TTN or UWN-Link network sensor passes on the battery flag of its far sensor (no reception rate).

- **Battery** (`…BatteryStatus`, `batteryStatus1-8`): `0` = OK, `1` = low, as the sensor reports it. One "low" in the interval makes the record say low. While a sensor is silent, there is no value.
- **Reception** (`rxCheckPercent`, `signal1-8`): the share of the sensor's packets the node received, in percent — the same figure as on the status page. Before the node knows the sensor's send interval, and while the sensor is silent, there is no value (not 0).
- **Auto** on `rxCheckPercent`, `txBatteryStatus` and `outTemp…`, `wind…`, `rain…`, `uvBatteryStatus` takes the sensor that delivers that column's value now. With a Davis ISS this is the ISS each time; with a WH32 for the temperature and a WS90 for wind and rain, the battery of each sensor gets its own column. If the column is off or fed by a board chip, the status column stays empty.
- **1 to 8:** choose a ★ sensor for each in the field mapping (*Settings → Outputs → WeeWX → Field mapping*). The node does not number them by itself: the numbers would move whenever a sensor is added.
- **No voltages:** WeeWX has no standard column per sensor for a battery voltage. The node shows the voltages the sensors send (WH51, WN34, WH40 …) on its status page, the dashboard and MQTT.
- **Driver 1.0.2 and later** marks `signal1-8` as percent (WeeWX has no unit group for them). With driver 1.0.1 the values arrive as well, without the unit.

### Good to know

- **Units:** the node sends METRICWX. WeeWX stores in the unit system of its database; a stock `weewx.conf` has `StdConvert` `target_unit = US`, so the database then holds °F and inHg. That is WeeWX's normal conversion; the reports show the units of the skin. To store metric, set `target_unit = METRICWX` (or `METRIC`) in `[StdConvert]` **before the database is created**.
- **Changing the field mapping:** a change of the mapping (which node value feeds which column) restarts the period that is running, including the rain reference: the rain that fell in the interval already started is lost, as with an interval change. Change the mapping right after a record was written.
- **Changing the interval:** the period running at the moment of saving is dropped, and the new interval starts fresh. Older records keep their own interval (each record carries it).
- **First switch-on of "Keep across restarts":** the `files` partition is formatted once (under a second on our test node). The serial log then shows esp_littlefs errors such as `Corrupted dir pair … mount failed (-84)`, followed by the node's own line `WeeWX: 'files' partition formatted for first use - … harmless`. Those errors belong to the formatting.
- **Lightning:** the WH57 transmits right after it detects a strike, with its running count and the distance of the last strike. The node checks the counts of its ★ lightning sensors once a second and sends an extra loop packet as soon as the one in this field rose (`lightning_strike_count` = the new strikes, `lightning_distance`), so WeeWX sees a strike within a few seconds, not with the next 30-s cycle. Strikes within a few seconds can arrive together in one packet. The archive records keep the sum and the nearest distance of the interval.
- **Clock set far ahead:** a record dated more than 1 hour ahead of a set clock is refused (the log says so), and at the start of the node stored records dated more than 1 day ahead are deleted once, so a clock that was wrong once does not block the archive until real time catches up.
- **One live client:** the live stream has one slot for the driver. A new connection replaces the old one, so WeeWX started again after a network cut gets the stream at once. Only a client over the other protocol (HTTP vs HTTPS) gets "busy" and retries. The dashboard's live updates are separate and not affected.
- **Output off:** while the output is off on the node, the driver says so in the WeeWX log and retries every minute.
- **Backup power:** the node records only while it runs. If it should keep recording through a power cut, power it from a USB power bank with pass-through, a LiFePO4 mini-UPS or 12 V with a converter. We have not tested these; with "Keep across restarts" the records that exist survive a power cut either way.
- **Uploads:** let either WeeWX or the node upload to Weather Underground & co., not both for the same station ID.

To remove the driver: `weectl extension uninstall uwn`, then set another driver.

## Option B: MQTTSubscribe

The node sends the values over MQTT, and WeeWX takes them with the **MQTTSubscribe** extension. Simpler to set up, but live only: no backfill, and the archive is built by WeeWX from the packets it sees.

### 1. The node

1. **MQTT** (*Settings → Outputs → MQTT*): broker host and port, optional user / password and a topic prefix, e.g. `weather`. The node then publishes the measurement JSON on `weather/data` at every MQTT interval (see [MQTT topics](mqtt-home-assistant.md#mqtt-topics)).
2. **Station values** (*Settings → Station*): choose which sensor feeds the station's temperature, humidity, wind, rain, pressure … — e.g. the Davis ISS for outside, the BME280 for pressure. These go out as the fixed fields `temp`, `humidityPct`, `windSpeed` … (below).
3. **Further values** (an inside BME280, bedroom thermometers, soil moisture …): tick them in the MQTT tree of *Settings → Outputs → MQTT*. They appear under `values` with their custom ID: `"values": {"bme280": {"temp": 21.4, "hum": 38.2, "press": 948.3}}`. Name a sensor in *Settings → Values → Sensors* (custom ID `inside` → `values.inside.temp`).
4. **Units:** every number is in the node's *Units* setting (*Settings → Basics*; metric wind speed in km/h, m/s or mph), each fixed field with a sibling `…Unit` field. Since 4.1.1 the `values` follow the same setting. Pick one setting and give WeeWX the matching `units` (below); don't switch it later, or the archive gets mixed units.

The MQTT interval is the packet interval WeeWX sees. 60 s is a good start; wind speed and gust are the mean and highest gust **of the interval**, rain (`rain`) the amount **of the interval**.

### 2. WeeWX: MQTTSubscribe

Install MQTTSubscribe as its documentation says (it moved to [github.com/weewx-mqtt/subscribe](https://github.com/weewx-mqtt/subscribe); the old [bellrichm/WeeWX-MQTTSubscribe](https://github.com/bellrichm/WeeWX-MQTTSubscribe) wiki describes every option). It runs as the **driver** (the node is the station) or as a **service** next to another driver (e.g. the node only adds inside or extra sensors to a Vantage console).

Example for the driver, node on **Metric** with wind in **km/h** (the default), prefix `weather`:

```ini
[MQTTSubscribeDriver]
    driver = user.MQTTSubscribe
    host = 192.168.1.10          # your broker
    port = 1883
    # username = …
    # password = …

    [[topics]]
        unit_system = METRIC
        [[[message]]]
            type = json           # nested keys become values_bme280_temp (delimiter _)

        [[[weather/data]]]
            ignore = True         # take only the fields mapped below

            [[[[temp]]]]
                name = outTemp
                units = degree_C
                ignore = False
            [[[[humidityPct]]]]
                name = outHumidity
                units = percent
                ignore = False
            [[[[pressureAbs]]]]
                name = pressure
                units = hPa
                ignore = False
            [[[[pressureQnh]]]]
                name = barometer
                units = hPa
                ignore = False
            [[[[windSpeed]]]]
                name = windSpeed
                units = km_per_hour
                ignore = False
            [[[[windGust]]]]
                name = windGust
                units = km_per_hour
                ignore = False
            [[[[windDirDeg]]]]
                name = windDir
                units = degree_compass
                ignore = False
            [[[[rain]]]]
                name = rain
                units = mm
                ignore = False
            [[[[rainRate]]]]
                name = rainRate
                units = mm_per_hour
                ignore = False
            [[[[values_bme280_temp]]]]
                name = inTemp
                units = degree_C
                ignore = False
            [[[[values_bme280_hum]]]]
                name = inHumidity
                units = percent
                ignore = False
```

**With *Imperial*** on the node: `degree_F`, `inHg`, `mile_per_hour`, `inch`, `inch_per_hour` and `unit_system = US`. **Metric with m/s:** `meter_per_second`; **metric with mph:** `mile_per_hour`. The `units` of each field tell WeeWX what arrives; WeeWX converts to its own unit system. `ignore = True` on the topic keeps the text fields (`windUnit`, `status` …) and everything you don't map out of the packets.

**More sensors:** every ticked value is `values_<custom ID>_<key>`, e.g. a bedroom thermometer with the custom ID `bed1` → `values_bed1_temp` → `extraTemp1`, `values_bed1_hum` → `extraHumid1`; a soil sensor `values_plant1_moist` → `soilMoist1`. The value names are listed in *Settings → Values → Values*.

**One topic per value** (*Also one topic per value* in the MQTT settings) sends each ticked value as a plain number on `weather/sensors/<custom ID>/<key>` (station values on `weather/station/<key>`). MQTTSubscribe reads that with `type = individual`; the JSON topic above is usually simpler because one message carries a full packet.

### Good to know (MQTTSubscribe)

- **Time stamp:** the data message carries no time field. MQTTSubscribe then stamps the packet itself; see its *Date-Time processing* wiki page for the options.
- **No backfill:** MQTT delivers live packets only. If WeeWX or the broker was down, WeeWX does not get the gap from the node (the node keeps its own history for its dashboard; [history backup](settings.md#history-backup) exports it, but not in a WeeWX format).
- **`rainSinceStart`** is a running total since the node's start (for your own differencing). Take `rain` (amount of the interval) for WeeWX; a lost MQTT message then loses that interval's rain, the node's own `rainToday` still has it.
- **Davis diagnostics** (`davis` object: channel, offset, packets) are for tuning the reception and may change; leave them out of WeeWX.
- **Uploads:** let either WeeWX or the node upload to Weather Underground & co., not both for the same station ID.

Questions or a config that works for you: [GitHub issues](https://github.com/franzenhof/universal-weather-node/issues).
