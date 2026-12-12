# Using the Node with WeeWX

The node as the **radio front end** of a [WeeWX](https://weewx.com) station: it receives Davis, Ecowitt, Bresser and TFA sensors (and its own BME280, DS18B20 …) directly, sends the values over MQTT, and WeeWX takes them with the **MQTTSubscribe** extension. WeeWX keeps the archive, the reports and the uploads; the node replaces the console / WeatherLink Live / gateway or an `rtldavis` SDR setup.

[← back to README](../README.md)

Without WeeWX the node runs on its own (dashboard, history, records, [weather networks](weather-networks.md)); with WeeWX you can leave all of that off and use it only as the receiver.

## 1. The node

1. **MQTT** (*Settings → Outputs → MQTT*): broker host and port, optional user / password and a topic prefix, e.g. `weather`. The node then publishes the measurement JSON on `weather/data` at every MQTT interval (see [MQTT topics](mqtt-home-assistant.md#mqtt-topics)).
2. **Station values** (*Settings → Values → Station values*): choose which sensor feeds the station's temperature, humidity, wind, rain, pressure … — e.g. the Davis ISS for outside, the BME280 for pressure. These go out as the fixed fields `temp`, `humidityPct`, `windSpeed` … (below).
3. **Further values** (an inside BME280, bedroom thermometers, soil moisture …): tick them in the MQTT tree of *Settings → Outputs → MQTT*. They appear under `values` with their custom ID: `"values": {"bme280": {"temp": 21.4, "hum": 38.2, "press": 948.3}}`. Name a sensor in *Settings → Sensors* (custom ID `inside` → `values.inside.temp`).
4. **Units:** every number is in the node's *Units* setting (*Settings → Basics*; metric wind speed in km/h or m/s), each fixed field with a sibling `…Unit` field. Since 4.1.1 the `values` follow the same setting. Pick one setting and give WeeWX the matching `units` (below); don't switch it later, or the archive gets mixed units.

The MQTT interval is the packet interval WeeWX sees. 60 s is a good start; wind speed and gust are the mean and highest gust **of the interval**, rain (`rain`) the amount **of the interval**.

## 2. WeeWX: MQTTSubscribe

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

**With *Imperial*** on the node: `degree_F`, `inHg`, `mile_per_hour`, `inch`, `inch_per_hour` and `unit_system = US`. **Metric with m/s:** `meter_per_second`. The `units` of each field tell WeeWX what arrives; WeeWX converts to its own unit system. `ignore = True` on the topic keeps the text fields (`windUnit`, `status` …) and everything you don't map out of the packets.

**More sensors:** every ticked value is `values_<custom ID>_<key>`, e.g. a bedroom thermometer with the custom ID `bed1` → `values_bed1_temp` → `extraTemp1`, `values_bed1_hum` → `extraHumid1`; a soil sensor `values_plant1_soil_moisture` → `soilMoist1`. The value names are listed in *Settings → Values → Values*.

**One topic per value** (*Also one topic per value* in the MQTT settings) sends each ticked value as a plain number on `weather/sensors/<custom ID>/<key>` (station values on `weather/station/<key>`). MQTTSubscribe reads that with `type = individual`; the JSON topic above is usually simpler because one message carries a full packet.

## Good to know

- **Time stamp:** the data message carries no time field. MQTTSubscribe then stamps the packet itself; see its *Date-Time processing* wiki page for the options.
- **No backfill:** MQTT delivers live packets only. If WeeWX or the broker was down, WeeWX does not get the gap from the node (the node keeps its own history for its dashboard; [history backup](settings.md#history-backup) exports it, but not in a WeeWX format).
- **`rainSinceStart`** is a running total since the node's start (for your own differencing). Take `rain` (amount of the interval) for WeeWX; a lost MQTT message then loses that interval's rain, the node's own `rainToday` still has it.
- **Davis diagnostics** (`davis` object: channel, offset, packets) are for tuning the reception and may change; leave them out of WeeWX.
- **Uploads:** let either WeeWX or the node upload to Weather Underground & co., not both for the same station ID.

Questions or a config that works for you: [GitHub issues](https://github.com/franzenhof/universal-weather-node/issues).
