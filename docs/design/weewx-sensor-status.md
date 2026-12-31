# WeeWX: sensor status fields (GitHub #29) — design

Status: **built** for 4.2.6 (beta.3).

## Goal

Battery state and reception of the radio sensors reach WeeWX in its standard `wview_extended` columns. The Seasons skin then fills its *Sensor Status* section by itself (WeeWX 5 `skin.conf` lists all of these columns under `sensor_connections` / `sensor_batteries`). This works for every radio sensor (Ecowitt, Bresser, TFA, Davis …), not only Davis. There are no voltage columns: WeeWX has no standard column per sensor for them, and the mV already show on the status page, the dashboard and MQTT.

## Fields (22 new, all in `wview_extended`, checked in WeeWX 5)

| Column | Meaning | Default | Record rule |
|---|---|---|---|
| `rxCheckPercent` | reception of the main sensor, 0–100 % | `auto` | mean, 0 decimals |
| `txBatteryStatus` | battery of the main sensor, 0 = OK, 1 = low | `auto` | max, 0 decimals |
| `outTempBatteryStatus` | battery of the sensor that delivers `outTemp` | `auto` | max |
| `windBatteryStatus` | … `windSpeed` | `auto` | max |
| `rainBatteryStatus` | … `rain` | `auto` | max |
| `uvBatteryStatus` | … `UV` | `auto` | max |
| `signal1`–`8` | reception of the sensor chosen for that number, % | off | mean |
| `batteryStatus1`–`8` | battery of the sensor chosen for that number | off | max |

- **Main sensor** (`auto` of `rxCheckPercent` / `txBatteryStatus`) = the sensor that delivers `outTemp`. For a Davis ISS it is the ISS; for a WS90 it is the WS90.
- **`auto` of `xxxBatteryStatus`** = the sensor that delivers that field's value, resolved in the same way as the field's own reference. Where the field is off, or its source is not a radio sensor (a board chip; a REST / MQTT network sensor, which has no entry in the radio table), the status field is left empty: WeeWX shows nothing. TTN / UWN-Link network sensors have an entry with the far sensor's battery flag; their reception is unknown (no radio window).
- **`signalN` / `batteryStatusN`** are off by default. The user picks a sensor for each (`@<ID>`). There is no automatic numbering ("no magic"): the numbers would shift whenever a sensor is added.
- **Max for the battery**: a single "low" in the interval makes the record say low. The sensors report low only from the voltage threshold on, so it does not flicker.
- **Reception** = the same figure as on the status page and in the alarms (`rfReceptionOf`). Unknown (no interval measured yet, sensor silent) = no sample. A silent sensor drops out of the record; it does not count as 0 %.

## References

The new fields take `auto` or a **sensor** reference (`@L3F9A2C`, `VR_SENSOR`, already in `value_ref.h`). A value (`@L3F9A2C.temp`) or `station` is refused (`ofRefValid`). The field table marks them `OFF_STATUS_BATT` / `OFF_STATUS_RX`; `auto` has the rule `OA_STATUS`, `autoN` = the index of the source field. Some columns are longer than a field id may be (15 characters): their id is short (`bat_out`, `bat_wind` …), the column is the wire name.

The value comes from one helper shared with the alarms (`out_fields_run.h`): `ofSensorState(internalId, OSS_BATTERY_LOW | OSS_RECEPTION_PCT, v)`; false = unknown, silent or not a radio sensor. `auto` is resolved in the WeeWX output, which holds every field's reference: `ofStatusRef()` gives the source field's reference, and `ofRefSensor()` finds the sensor behind it (`@iid…` directly, `station.<key>` through `srcStationValueRef`).

The alarms keep their behaviour; their host tests guard that.

## Record format: 32 → 64 slots, compatible

Today there are 32 fields, and the record stores a u32 slot mask. New layout:

```
u32 ts | u8 interval | u32 mask | [u32 maskHigh] | i16 × popcount
```

`maskHigh` is present only when **bit 7 of the interval byte** is set (intervals are 1 / 5 / 10 / 15, so the bit is free).

- **Old records:** byte for byte unchanged. Records already on flash and in RAM stay valid, with no conversion.
- **New firmware:** writes the bit only when a high slot has a value. A node without the new fields writes exactly the old format.
- **Downgrade** to an older 4.x: its frame scan computes the size from the low mask only, so the CRC of a record with the bit does not match and the scan skips it (interval 0x8x would fail its plausibility check too). Only those records are lost, the rest stays readable. This is acceptable for a beta; it goes in the changelog.
- **Touches:** `WxRecord::mask` → `uint64_t`, `wxRecSize`, `wxRecEncode` / `wxRecDecode`, the frame scan in `weewx_store.cpp` (it reads the mask at a fixed offset), `WxBuilder` / `WxLive` masks (`gatedMask`, `curMask_`, `hasRef_` …), `weewx_out.h` `fields`, `wxPlan(enabledMask)`, `WX_SLOTS` 64 and the static_assert on the table.
- The record still has at most 64 × 2 B values; `WX_REC_MAX` grows to 4 + 1 + 8 + 128 = 141 B. `OF_FIELDS_MAX` 40 → 56, `OF_REFS_MAX` 384 → 448 (PSRAM), the flash reader's stack buffer 256 → 320 B.

## LOOP packets

`weewx_live` uses the same slot table, so the new columns reach the LOOP packets and `/api/weewx` without code of their own. This will be checked when building.

## Driver `tools/weewx/bin/user/uwn.py`

Add `signal1`–`8` to the columns labelled `group_percent`. (`rxCheckPercent` already has it in WeeWX; the battery columns have no unit.) Nothing else: the driver passes columns through.

## Not part of this

- Voltages (mV), battery bars (WH55): no standard column.
- RSSI: `signalN` carries the reception rate, which is easier to read than dBm and matches the status page.
- The MQTT records request (#28): Rich wants time to think. When it comes, it reuses the same records (`/api/weewx/records`), so this change prepares it.

## Tests

- `firmware_weewxrec`: encode/decode old format (byte-identical) and extended format, size, a mask with only high bits, the plausibility check.
- `firmware_weewxstore`: scan with mixed old/new frames.
- `firmware_weewx*` cfg: the reference rules (sensor allowed, value refused, `auto`).
- Alarms: unchanged results through `rfSensorStatus`.
- `tools/weewx/tests/test_uwn.py`: `signal1` labelled percent.
- On the device: .101 with WeeWX in the container, Seasons skin shows *Sensor Status*.

## Docs

`docs/weewx.md`: a section on sensor status (which columns, `auto`, choosing sensors for 1–8). CHANGELOG 4.2.6.
