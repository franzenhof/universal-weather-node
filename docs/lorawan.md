# LoRaWAN

LoRaWAN is optional (off by default) — for sites without Wi-Fi. This page covers the payload decoder for ChirpStack and TTN, join and session handling, downlink commands, the payload formats and the low-power mode. Parameter changes by downlink (`0x10`) are listed in [Settings](settings.md#parameter-update-via-downlink-0x10).

[← back to README](../README.md)

## ChirpStack Decoder

[`chirpstack/decoder.js`](../chirpstack/decoder.js) decodes both payload formats for ChirpStack v3 and v4. You can also download it from the web settings (*Settings → Outputs → LoRaWAN → Payload decoder*) — always matching the running firmware.

1. ChirpStack: *Device Profiles → Codec → JavaScript codec functions*
2. Paste the contents of `decoder.js` and save.

**Example output:**

```json
{
  "wind_direction_deg": 247,
  "wind_speed_avg": 12.30,
  "wind_gust": 18.50,
  "rain_rate_mmh": 0.00,
  "rain_cycle_mm": 0.0,
  "rain_since_start_mm": 14.2,
  "cycle_counter": 42,
  "status": {
    "bme280_present": true,
    "bus1_has_sensors": true,
    "send_fail_count": 0,
    "wind_speed_unit": "m/s"
  },
  "battery_v": 3.98,
  "bme280_humidity_pct": 67.5,
  "bme280_pressure_qnh_hpa": 1013.2,
  "bme280_pressure_abs_hpa": 952.1,
  "bme280_temperature_c": 21.3,
  "ds18b20_0_c": 18.6,
  "ds18b20_1_c": 19.1
}
```

> `rain_since_start_mm` is a running total. The difference between two packets is the rain in between — even if packets were lost.

## The Things Network (TTN)

Works the same way, no firmware changes needed:

1. Set the **region** in the web settings (Europe: `EU868`).
2. In TTN, create an **OTAA** device (LoRaWAN 1.0.x, or 1.1 with NwkKey = AppKey) and copy DevEUI / JoinEUI / AppKey into the web settings.
3. Paste `chirpstack/decoder.js` unchanged as the *Custom Javascript formatter* (Uplink) in TTN (it has `decodeUplink()`).

**Fair use:** TTN's public Sandbox limits each node to **30 seconds uplink airtime and 10 downlinks per day**. Choose the interval from the actual payload size and data rate using an [airtime calculator](https://avbentem.github.io/airtime-calculator/ttn/eu868); **60–300 s is not automatically compliant**, especially at high spreading factors. Disable unused sensors and debug fields. A 34-byte binary payload fits every EU868 data rate, but not every region/data rate. Private networks still have regional duty-cycle limits. See [TTN's policy](https://www.thethingsnetwork.org/docs/lorawan/duty-cycle/) and [Airtime limits](#airtime-limits): set *LoRaWAN network* to TTN and the node keeps the 30 s itself.

**Showing the node on another node:** another node of this firmware can take the uplinks of a device from TTN — live over TTN's MQTT server, with the Storage Integration as fill-in — and show it as a [network sensor](network-sensors.md#the-things-network-ttn) (a far-away station at home). The same works with a node's **own** device as a range test: the status page then shows the gateways, RSSI and SNR of its own uplinks.

### Airtime limits

*Settings → Outputs → LoRaWAN → LoRaWAN network* says which limit applies (field `lwnet`, default TTN):

| Network | Limit | Shortest interval |
|---|---|---|
| **The Things Network** | fair use: 30 s uplink airtime a day | airtime × 2880 |
| **Own LoRaWAN network**, e.g. ChirpStack | only the region's duty cycle (EU868 and most others: 1 %; US915 / AU915: none) | airtime × 100 (1 %); no stretching without a duty cycle |

The region's duty cycle comes from the LoRaWAN stack's band table (RadioLib) and applies to TTN as well; TTN's fair use is the stricter of the two at 1 %.

The *uplink interval* is a wish. Before each uplink the node stretches the wait to the shortest interval of the chosen network at the **airtime of its last uplink** (RadioLib's time on air of that uplink: the real size including MAC answers, at the data rate really used), plus 2 s of slack — instead of letting the LoRaWAN stack refuse the uplink. Example: SF7 and 20 bytes (72 ms) allow an uplink every 207 s on TTN; SF12 (1.8 s) every 87 min on TTN or every 3 min under 1 %. When the stretched interval is longer than the configured one, the status page shows it next to the configured one (*Uplink interval*, LoRaWAN section). Before the first uplink no airtime is known: the first uplink goes at the configured time. When ADR switches to a slower data rate, the next uplink still uses the old airtime; the stack's own 1 % check then holds that one uplink back (the window is kept, nothing is lost), and from then on the new airtime counts. The calculator of the settings page uses the same limits with the Semtech formula for the configured payload (worst case).

## Join and Session

- **Join:** OTAA. The AppKey is used as both AppKey and NwkKey, so LoRaWAN **1.0.x and 1.1** network servers both work.
- Join nonces are persisted to avoid reuse across normal restarts. Erasing flash can remove that state; coordinate a reset/reprovisioning with the network server rather than assuming a flash erase is harmless.
- **A planned restart keeps the session** (settings saved — also by the setup wizard or a restored backup —, firmware update): right before it the node stores the session (keys, frame counters) in flash, the next start takes it over **without a join** and erases the copy at once, so it is used only once. Log: `LoRaWAN: session from before the restart restored, no join needed.` Saves the join airtime and the node is back online with its first uplink.
- **A new join** after a crash, watchdog reset or power loss (no copy is kept), after the **restart command** (downlink `0x02`, MQTT `restart`: the deliberate "start over"), after a change of keys or region (the kept session no longer matches and is dropped), and when the network does not answer (below).
- **Silent session → rejoin:** with ADR on, the node asks for a network answer after 64 uplinks without a downlink and the network server must reply within 32 more. After **288 uplinks in a row without any downlink** (3 × (64 + 32)) the session is treated as broken and the node rejoins (log: `No downlink for 288 uplinks …`). At a 300 s interval that is 24 h, at 60 s about 5 h. If the rejoin does not help (still no downlink at all), the threshold doubles each time up to 2304 uplinks (8 days at 300 s); any received downlink resets it to 288. Before this, a session that stopped receiving downlinks stayed stuck at SF12 until the next restart.
- Sensors, I/O and Wi-Fi start **before** the first join attempt. Radio initialization,
  provisioning or join failures do not trap the node in a startup retry loop:
  measurements, history and Wi-Fi/MQTT remain available. Join attempts: the
  first comes 1 min after the start, then after failures the waits are
  2, 4, 8 … minutes, at most 60 min, and the wait is back to 1 min after a
  successful join (each attempt costs airtime and a DevNonce; a fixed 1-min retry
  during a network outage would break the LoRaWAN join duty cycle and use up the
  65 536 nonces in about 45 days). Each individual RadioLib join exchange still blocks
  the main loop for several seconds, like an uplink; pulse counters keep running.
  Logs report failures; check keys and region in *Settings → Outputs → LoRaWAN*.
- After 10 consecutive uplink failures, the node schedules a new join instead
  of restarting the whole device and losing its chart history.

## Downlink Commands

Send application commands on **FPort 1**, as **unconfirmed Class-A downlinks**. The node listens after its next uplink; reception is not guaranteed. Do not enable Class B/C for this firmware.

**FPort 0 is reserved for LoRaWAN MAC commands**, not application control. Commands on any other FPort are ignored. In ChirpStack's queue, select FPort `1` and HEX payload `03` to open the setup access point (equivalent Base64: `Aw==`). Binary uplinks on FPort 3 do not change the command port.

Single-byte commands:

| Byte | Action |
|------|--------|
| `0x01` | Reset the rain total ("since start") |
| `0x02` | Restart (new join) |
| `0x03` | Opens the [setup access point](installation.md#setup-access-point) (after the current cycle) |
| `0x04` | Debug mode on (saved) |
| `0x05` | Debug mode off (saved) |
| `0x06` | Reset the AUX pulse total (V4 Full) |
| `0xFF` | [Reset settings](settings.md#reset): every setting to its default, but Wi-Fi, static IP, device name, own access point, admin password, language and the LoRaWAN keys / session stay (the node stays reachable); measurement data stays. Erasing everything is only on the settings page |

## Payload Formats

Choose with **Payload format** in the settings or downlink parameter `10`. The [decoder](../chirpstack/decoder.js) handles both automatically (by FPort) and produces the same JSON fields.

| FPort | Format | Size (wind + rain + BME280 + 3 × DS18B20 + LiPo) |
|-------|--------|------------------------------------------------|
| 3 | **Compact binary (default)** | **34 bytes** — fits every EU868 data rate, even DR0/SF12 |
| 1 | CayenneLPP | 62 bytes — needs DR3/SF9 or faster on EU868 |

EU868 payload limits: DR0–DR2 (SF12–SF10) 51 bytes, DR3 (SF9) 115 bytes, DR4–DR7 (SF8 … SF7 and the 250 kHz channel) 242 bytes (US915 DR0: only 11 bytes). The calculator in the settings shows the table of your region. UV adds 2 bytes per value (voltage, index) to compact binary and 7 bytes to CayenneLPP for voltage/status, or 11 bytes with the index.

**Fitting into the data rate:** before every uplink the node asks the LoRaWAN stack how many bytes the current data rate allows (ADR may switch to SF12 at any time; pending MAC answers are taken into account). If the payload is larger, it leaves out the least important field groups until it fits, in this order: debug → custom fields 8 … 1 ([version 5](#version-5-custom-fields)) → AUX pulses → AUX analog → value sources → light → UV → wind 2 → fan speed → output power → I/O status → Victron → LiPo → DS18B20 #2, #1, #0 → BME280 → rain → wind. The status byte always stays. Missing fields simply don't appear in the decoded JSON for that uplink; the rain total since start is a counter, so a skipped value is caught up by the next uplink. The log and the status page (`/status`, LoRaWAN row) show what the last uplink left out. CayenneLPP generally drops more fields than binary — use binary unless your backend needs CayenneLPP.

New nodes start with the binary format; nodes that already have a stored setting keep it.

### CayenneLPP Channels

| Channel | Type | Content | Unit (Metric / Imperial) | Present when |
|---------|------|---------|--------------------------|--------------|
| Ch 1 | Direction | Wind direction | ° | wind on |
| Ch 1 | Analog Input | Average wind speed | m/s or km/h / mph (metric *mph* setting: m/s, status bit 7 set) | wind on |
| Ch 2 | Analog Input | Wind gust | m/s or km/h / mph | wind on |
| Ch 3 | Analog Input | Rain rate | mm/h / in/h | rain on |
| Ch 1 | Distance | Rain this cycle (0.001 resolution) | mm / in | rain on |
| Ch 2 | Distance | Rain since start (0.001 resolution) | mm / in | rain on |
| Ch 2 | Digital Input | Status bits (BME280, 1-Wire, send failures, wind unit, imperial) | bitfield: bit 6 = imperial (wind mph), bit 7 = wind in m/s (0 = km/h; ignored with bit 6). The metric *mph* wind setting has no bit of its own and is sent as m/s with bit 7 set | always |
| Ch 200 | Digital Input | Cycle counter | 0–255 | debug |
| Ch 201 | Temperature | CPU temperature | °C / °F | debug |
| Ch 202 | Digital Input | Send failure counter | 0–255 | debug |
| Ch 203 | Generic Sensor | Free heap | KiB | debug |
| Ch 204 | Generic Sensor | Uptime (0.1 h) | h | debug |
| Ch 1 | Voltage | LiPo voltage | V | LiPo on |
| Ch 1 | Rel. Humidity | Humidity (selected [source](wireless-sensors.md#station-values)) | % | source delivers humidity |
| Ch 1 | Baro. Pressure | Pressure QNH (selected [source](wireless-sensors.md#station-values): BME280 or wireless) | hPa / inHg ×10 | source delivers pressure |
| Ch 2 | Baro. Pressure | Pressure absolute (station pressure of the selected source) | hPa / inHg ×10 | source delivers pressure |
| Ch 1 | Temperature | Temperature (selected source: BME280 or wireless) | °C / °F | source delivers temperature |
| Ch 2–4 | Temperature | DS18B20 probe 0–2 | °C / °F | probe found |
| Ch 3 | Digital Input | I/O status bits (see below) | bitfield | any V4 Full I/O function on |
| Ch 5 | Analog Input | AUX analog input | V | AUX analog on |
| Ch 10 / 11 | Generic Sensor | AUX pulses this cycle / since power-on | count | AUX pulse on |
| Ch 2 | Direction | 2nd wind vane | ° | 2nd wind sensor, mode 2 |
| Ch 6 / 7 | Analog Input | 2nd anemometer speed / gust | km/h, m/s or mph | 2nd wind sensor on |
| Ch 12 | Voltage | UV sensor terminal voltage | V | board UV source, valid voltage |
| Ch 13 | Analog Input | UV index (calibrated board index or wireless sensor) | index, resolution 0.01 | index available |
| Ch 14 | Digital Input | UV flags: bit 0 board voltage present, bit 1 index present | bitfield | UV group present |
| Ch 15 | Generic Sensor | Illuminance | lx | light source delivers |
| Ch 16 | Generic Sensor | Value sources: 2 bits per group (bits 0–1 temp/hum, 2–3 wind, 4–5 rain, 6–7 UV, 8–9 light, 10–11 pressure: 0 none, 1 board, 2 wireless), bit 15 wireless battery low. Older firmware sends 0 in bits 10–11 (decoded as `none`) | bitfield | wireless sensors on |
| Ch 20 / 21 | Digital Output | Heater / fan power | % | heater or fan not off |
| Ch 22 | Generic Sensor | Fan speed | rpm | tacho on |
| Ch 30 | Voltage | Victron battery voltage | V | VE.Direct data |
| Ch 30 | Analog Input | Victron battery current (negative = discharge) | A | VE.Direct data |
| Ch 31 | Analog Input | Victron load output current | A | MPPT reports it |
| Ch 31 | Voltage | Victron PV voltage | V | VE.Direct data |
| Ch 30 | Power | Victron PV power | W | VE.Direct data |
| Ch 30 | Energy | Victron yield today | kWh | VE.Direct data |
| Ch 30 | Percentage | Victron state of charge | % | BMV / SmartShunt |
| Ch 30 / 31 | Digital Input | Victron charge state (`CS`) / error code (`ERR`) | code | VE.Direct data |

- Rain uses the CayenneLPP *Distance* type, but the values are **mm (or in), not meters** — use the provided decoder.
- In imperial mode the pressure field carries inHg ×10 (0.01 inHg resolution); the decoder divides by 10 again.
- The decoder keeps the field names `bme280_pressure_qnh_hpa` / `bme280_pressure_abs_hpa` (and `bme280_temperature_c` …) for compatibility; the values come from the selected [pressure source](wireless-sensors.md#station-values), which may be a wireless sensor (`sources.pressure`).
- All values are rounded and clamped to the field's range (never wrapped). Analog Input covers ±327.67.
- Sizes: minimal 7–15 bytes, full 62 bytes, full with debug 84 bytes. The V4 Full I/O block adds up to 62 bytes (every function on, all Victron fields), wireless sensors add up to 12 bytes (Ch 15 light, Ch 16 sources) — use the binary format on slow data rates.
- **I/O status bits** (Ch 3 / binary bit 20): bit 0 heater on, bit 1 fan on, bit 2 fan stalled, bit 3 battery lockout active, bit 4 VE.Direct on but no data. The decoder returns them as `io_status.*`; the Victron charge state additionally as text (`victron_charge_state_text`: off, fault, bulk, absorption, float, …).

### Compact Binary Format

Layout (version 4): `[version: 1 byte][presence mask: 1–6 bytes][fields...]`. The mask has a **variable length**: each byte carries 7 field bits (bit 0–6 = fields 7k…7k+6), bit 7 set = another mask byte follows; bytes after the highest present field are left out. Only fields whose bit is set are included, in bit order; values are big-endian, rounded and clamped. **A value that is not available takes no space** — e.g. a station with only wind, rain and a BME280 needs a 2-byte mask, a Victron charger without SOC sends no SOC field. The firmware always sends version 4.

| Bit | Field | Encoding | Present when |
|-----|-------|----------|--------------|
| 0 | Wind direction | `u16`, ° | wind on |
| 1 | Wind speed (avg) | `i16`, ×100 | wind on |
| 2 | Wind gust | `i16`, ×100 | wind on |
| 3 | Rain rate | `i16`, ×100, mm/h or in/h | rain on |
| 4 | Rain (cycle) | `u16`, ×10 mm / ×1000 in | rain on |
| 5 | Rain since start | `u32`, ×10 mm / ×1000 in | rain on |
| 6 | Status byte | `u8`, same bits as CayenneLPP | always |
| 7 | Battery voltage | `u16`, ×100, V | LiPo on |
| 8 | Humidity | `u8`, ×2, % | selected source delivers humidity |
| 9 | Pressure QNH | `u16`, ×10 hPa / ×100 inHg | pressure source delivers |
| 10 | Pressure absolute | `u16`, ×10 hPa / ×100 inHg | pressure source delivers |
| 11 | Temperature (selected source) | `i16`, ×10, °C or °F | source delivers temperature |
| 12–14 | DS18B20 probe 0–2 | `i16`, ×10, °C or °F | probe found |
| 15 | Cycle counter | `u8` | debug |
| 16 | CPU temperature | `i16`, ×10 | debug |
| 17 | Send failure counter | `u8` | debug |
| 18 | Free heap | `u16`, KiB | debug |
| 19 | Uptime | `u16`, ×10, hours | debug |
| 20 | I/O status | `u8`, bits as Ch 3 | any V4 Full I/O function on |
| 21 | AUX analog | `u16`, ×1000, V | AUX analog on |
| 22 | AUX pulses (cycle) | `u16`, clamped at 65535 | AUX pulse on |
| 23 | AUX pulses total | `u32` | AUX pulse on |
| 24 | Heater / fan power | 2 × `u8`, % | heater or fan not off |
| 25 | Fan speed | `u16`, rpm | tacho on |
| 26 | Victron battery voltage (v1–v3: whole VE.Direct block, see below) | `u16`, ×100, V | VE.Direct data |
| 27 | Victron load output current | `i16`, ×100, A | MPPT reports it |
| 28 | 2nd wind vane direction | `u16`, ° | 2nd wind sensor, mode 2 |
| 29 / 30 | 2nd anemometer speed / gust | `i16`, ×100 | 2nd wind sensor on |
| 31 | UV sensor terminal voltage | `u16`, ×1000, V | board UV source, valid voltage |
| 32 | UV index (calibrated board index or wireless sensor) | `u16`, ×100 | index available |
| 33 | Value sources | `u16`, same bits as CayenneLPP Ch 16 | wireless sensors on |
| 34 | Illuminance | `u32`, lx | light source delivers |
| 35 | Victron battery current (negative = discharge) | `i16`, ×100, A | VE.Direct data |
| 36 / 37 | Victron PV voltage / PV power | `u16` ×100 V / `u16` W | VE.Direct data |
| 38 / 39 | Victron charge state (`CS`) / error code (`ERR`) | `u8` each | VE.Direct data |
| 40 | Victron yield today | `u16`, ×100, kWh | VE.Direct data |
| 41 | Victron state of charge | `u16`, ×10, % | BMV / SmartShunt |

Typical sizes: wind + rain + BME280 + 3 × DS18B20 + LiPo 34 bytes; everything incl. debug, the V4 Full I/O block, all Victron values, UV, light and sources at most 90 bytes; with eight custom fields (4 bytes each) up to 137 (encoder buffer 144).

### Version 5: custom fields

Version 5 is version 4 plus an optional **custom part** after the fixed fields: `[custom mask: 1 byte][per present field: code 1 byte + value 2 or 4 bytes]`. The mask byte has bit n set for custom field n + 1; a field without a value in this uplink is simply absent and the whole custom part is left out when no custom field has a value (a version 5 payload without custom values is the version 4 payload with the version byte 5). The node sends version 5 only when custom fields or remapped slots are configured; without them it sends version 4, byte for byte as before. **Update the decoder in ChirpStack / TTN before you configure fields** — an older decoder refuses version 5 with *unsupported binary protocol version* instead of showing wrong values.

The **code byte**: bits 0–6 = the quantity, bit 7 = 4-byte value (so even a decoder that does not know a quantity can skip it and show the raw number). Custom fields are always **metric**, independent of the imperial setting. Value = `raw × step`, rounded and clamped to the width (never wrapped); 4 bytes use the same step with `i32` / `u32`.

| Code | Quantity | Unit | Step | Signed | 2-byte range |
|-----:|----------|------|-----:|:------:|--------------|
| 0 | `number` | | 0.01 | yes | ±327.67 |
| 1 | `temperature` | °C | 0.1 | yes | ±3276.7 |
| 2 | `humidity` | % | 0.1 | no | 0–6553.5 |
| 3 | `pressure` | hPa | 0.1 | no | 0–6553.5 |
| 4 | `voltage` | V | 0.01 | yes | ±327.67 |
| 5 | `current` | A | 0.01 | yes | ±327.67 |
| 6 | `power` | W | 1 | yes | ±32 767 |
| 7 | `soil_moisture` | % | 0.1 | no | 0–6553.5 |
| 8 | `co2` | ppm | 1 | no | 0–65 535 |
| 9 | `pm` | µg/m³ | 0.1 | no | 0–6553.5 |
| 10 | `illuminance` | lx | **2** | no | 0–131 070 |
| 11 | `percent` | % | 0.1 | yes | ±3276.7 |
| 12 | `wind_speed` | m/s | 0.01 | no | 0–655.35 |
| 13 | `distance` | m | 0.01 | yes | ±327.67 |
| 14 | `absolute_humidity` | g/m³ | 0.01 | no | 0–655.35 |
| 15 | `vpd` | kPa | 0.01 | no | 0–655.35 |
| 16 | `precipitation` | mm | 0.1 | no | 0–6553.5 |
| 17 | `precipitation_rate` | mm/h | 0.01 | no | 0–655.35 |
| 18 | `uv_index` | | 0.1 | no | 0–6553.5 |
| 19 | `energy` | kWh | 0.001 | no | 0–65.535 |
| 20 | `temp_delta` | K | 0.1 | yes | ±3276.7 |

The decoder returns each custom field as `custom1` … `custom8` = `{ "quantity": "voltage", "unit": "V", "value": 12.34 }`; an unknown code (a newer firmware) as `{ "quantity": "code_<n>", "unit": "", "value": <raw> }`. In the fitting order (below) the custom fields are left out right after *debug*, from custom 8 down to custom 1.

### Configuring the fields

*Settings → Outputs → LoRaWAN → Payload fields* (binary format; with CayenneLPP the section says so and does nothing):

- **Fixed slots.** One row per slot that carries one measured value (31 of the 42 bits; the status byte, debug, I/O status, heater / fan power, value sources and the Victron charge state / error are not remappable). *Standard* is the content as before; a value of the **same quantity** (temperature for a temperature slot, …) puts that value in the slot — the slot keeps its encoding, its decoder key and its unit, and the value is converted to the unit of the payload (°F, mph, … by your unit setting). *Off* leaves the slot out and saves its bytes **without** changing the payload version, so no decoder update is needed. A slot of a group that is normally absent (DS18B20 #3 without that probe) is switched on by choosing a value.
- **Custom fields.** Up to 8, each a value of any sensor or the station with its quantity (the select offers all of them), always metric. The column *Width* has the *4 bytes* tick (never set automatically) for big values: counters, totals, full sun beyond 131 070 lx; the line next to the field shows the step and the 2-byte range of its quantity. A custom field costs 3 bytes (5 with 4 bytes); a fixed slot of the same quantity that you do not need costs 2 and every decoder knows it — remapping it is cheaper. The × of a row removes the field (its value select becomes empty and the row is hidden); it takes effect on *Save*.
- **Calculator.** Below the fields: the payload size in bytes (worst case: every configured value counts as present), and per data rate of your region the airtime (Semtech formula, 13 bytes of LoRaWAN overhead), what the node would leave out there (its drop order), the shortest interval for the **region's duty cycle** (1 %: airtime × 100; *no limit in this region* on US915 / AU915) and for **TTN's 30 s a day** (airtime × 2880) — the column of the chosen *LoRaWAN network* is highlighted — and the **airtime a day** at your *uplink interval* (e.g. *19.8 s of 30 s*; own network against the region's duty cycle, 864 s at 1 %). Only the cell whose limit your interval breaks turns red. The row of the data rate of the last uplink is marked, and a line above the table sums up: size, uplinks a day at the interval, and whether that fits at the last data rate (before the first uplink the data rate is not known yet). A warning appears when the payload does not fit at SF12 and custom fields exist: they would be left out there. MAC answers of the network (FOpts) can take a few more bytes.

### Naming the fields

Names never go on air. The decoder carries a **name table** between the markers `// UWN-NAMES-BEGIN` and `// UWN-NAMES-END` (`var UWN_NAMES = {};` in the file of the repository): `generic key → name`, e.g. `"custom2": "garten_batt_v"`, `"ds18b20_2_c": "garten_temp"`. The decoder applies it **additively**: the generic key (`custom2`, `ds18b20_2_c`) stays and the name is added next to it (a custom field also gets `name`; a fixed slot's name is listed in `uwn_names`, e.g. `"garten_temp": "ds18b20_2_c"`, so a receiving node knows its unit and meaning), so existing integrations keep working; a stale entry of a field that is not in the uplink is ignored and without a table the values still arrive under their generic keys. The node generates the table from your configuration (a value of a sensor `@id.key` becomes `<custom ID>_<key>`, a station row `station_<key>`; a clash gets `_2` …) and serves it with the decoder: `/decoder` is the decoder **with your names**, `/decoder?names=1` only the block between the markers. **Paste the decoder again in TTN / ChirpStack after you change the fields** — or replace just the block.

**Older versions** (firmware up to 2.0.0-beta.1), still read by the [decoder](../chirpstack/decoder.js): a fixed 4-byte little-endian mask; bit 26 was one 14-byte VE.Direct block (battery V/A, PV V/W, charge state, error, yield, SOC; missing values `0xFFFF` / `0x8000` / `0xFF`); **version 3** added a 5-byte UV group at bit 31 (voltage, index, flags), packets without UV stayed **version 2**. Update the decoder on ChirpStack/TTN **before** installing firmware that sends version 4.

> **Version 1** (firmware ≤ 1.0.4) used ×10 for imperial rain/pressure too (a 0.2 mm tip became 0) and `u16` for rain since start. The decoder still reads version 1; metric values are identical in both.

## Time Sources and Network Time (DeviceTimeReq)

The node's clock ("today" for rain, records and the daily history, local timestamps, the display clock) comes from the best **fresh** time source, in this fixed order:

| Priority | Source | Fresh for | Accuracy class |
|---|---|---|---|
| 1 | **GNSS module** on a V4 without PCB ([settings](settings.md#gnss-module)); only with a fix (RMC status *A*) | 1 h | 20 ms with PPS, else 1 s |
| 2 | **NTP** (Wi-Fi; lwIP asks every 3 h) | 24 h | 50 ms |
| 3 | **DCF77 radio-clock sensor** (WH31 / WN31 DNT, *Radio-clock time* on the status page) | 25 h | 2 s |
| 4 | **Phone** — the browser time the dashboard sends once per page load (`POST /api/time`); taken over the [own access point](airfield.md), or from the LAN only while no source is fresh | 24 h | 2 s |
| 5 | **LoRaWAN** `DeviceTimeReq` | 26 h | 1 s |

A source is fresh for its window after its last time. A worse source never changes the clock while a better one is fresh; once the better one is stale, the next time from a worse source is taken. A time within the source's accuracy only confirms the clock (no step). The status page (*Clock*) and `/api/info` (`measurement.clockSource`, `clockSourceAgeSec`, `clockSourceFresh`) show the source; the log has a line `Time: source ntp -> lorawan` on every change and `Time: clock set from … (±… ms)` on every step.

- **GNSS:** the time of an RMC sentence with status *A* (or a ZDA during a fix); with the PPS pulse on GPIO41 the edge before the sentence marks its second (if the sentence came within 900 ms of it), otherwise the moment the line was read. Lines read after a stall of the main loop (LoRaWAN join, light sleep) are not used for the clock. Once the clock follows GNSS it is re-confirmed once a minute.
- **DCF77 sensor:** the frames carry the local time of the time signal (CET / CEST); the node converts it with its time zone setting, so that must be the sensor's zone. A time is used only once **two consecutive frames agree** (their difference by the frames and by the node's uptime within 3 s + 1 ms per second between them) — a corrupt frame alone never sets the clock. Times in the repeated hour at the end of summer time (02:00–03:00) are refused. The WH31 sends its time only after a battery change and then about once a day (~02:00).
- **LoRaWAN:** the node adds the MAC command `DeviceTimeReq` (LoRaWAN 1.0.3, one byte in FOpts) to a normal uplink: with the first uplink after every join, then once a day — **every 6 h in [low-power mode](#low-power-mode-lora-only)**, where the clock drifts more in light sleep. Unanswered requests are repeated after 1 h (RadioLib keeps the request queued until a downlink comes). **No request while a better source (NTP …) is fresh**, so a Wi-Fi node with NTP costs no downlinks. The network server answers in the next downlink (ChirpStack v4 and TTN support it); RadioLib converts the GPS time to Unix time (GPS epoch 1980-01-06, minus 18 leap seconds) and advances it from the end of the uplink to the moment it is read. The status page (*LoRaWAN → Network time*) shows the last answer and when the next request goes out; `/api/info` → `measurement.loraTimeReqInSec`.
- **Clock steps backwards** (a better source corrects a clock that was ahead): the history buckets do not jump back — the open 5-min / hour / day bucket simply lasts until the clock has passed it again (a step of more than one window ends it and starts a new one, never in a window that already has an entry); "today" in the records, the rain statistics and the per-sensor rain stays on the current day when the step crosses midnight by up to a day.

## Low-Power Mode (LoRa only)

For battery/solar installs without Wi-Fi: with **`lowPowerEn = 1`** (web settings, downlink param 31) the node no longer idles between sub-samples but goes into **light sleep** until the next one. RAM, the LoRaWAN session and the chart history stay intact; the SX1262 sleeps between uplinks.

- **Wind speed and rain** wake the chip on every edge of the reed contacts and are counted in software while it sleeps (the hardware pulse counters are not clocked in light sleep). Works on every PCB revision.
- **Samples** (wind, gust, direction every wind sample interval; BME280 every 10 s) run as before. With 3-s wind sampling the node wakes less often.
- **Wind-vane supply** (V4 Full / V4 Light): with **`vanePowerSave = 1`** (default) the potentiometer is only powered for ~100 ms around each reading (the filter, τ ≈ 15 ms, settles in that time, spent in light sleep). Set it to `0` for vanes that need continuous power.
- **VE.Direct:** the node stays awake for the last ~2.5 s before each uplink to catch a frame.
- Only active while **Wi-Fi is off**, **wireless sensors are off** (the LoRa chip would have to keep listening) and neither heater nor fan is running (their PWM stops in light sleep). Wind, rain and AUX pulses (counter or 2nd anemometer) are counted while sleeping. The user button still wakes the node and turns the display on.
- **No UWN-Link reception.** A node that receives UWN-Link packets (it listens in windows, also without wireless sensors) sleeps through those windows in low-power mode and loses the packets: leave low-power mode off on a UWN-Link home node. (Sending UWN-Link packets from a low-power node is fine.)
- The power saving still has to be measured on real hardware.
