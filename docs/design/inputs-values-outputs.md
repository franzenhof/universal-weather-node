# Inputs → values → outputs — design (draft for review)

Status: draft 2026-12-06, to be agreed with the maintainer before building. Planned as the main topic of a later 4.x minor release; cut into steps that are each useful on their own (see [Steps](#steps)). Builds on the logical sensors of [A5c](a5c-logical-sensors.md) (internal ID / custom ID / display name).

## Why

Many users watch more than a classic weather station: a greenhouse, soil moisture, a battery and its solar panel, a cellar. The firmware was built around fixed **combination sensors** (temperature + humidity + pressure + wind + rain …) wired to fixed places. That shows in several places:

- A network sensor has one key field per *weather* field (temperature … illuminance). A Zigbee plant sensor's `soil_moisture` has nowhere to go (wsf, 2026-12-06). Setting the keys up was hard to check: the status page only said "no assigned value in the message", not which values arrived.
- The board's BME280 feeds the "Board" value source, but it cannot get a custom series (chart): the series' *Board* group has DS18B20, MLX90614, SCD41, INA, ADS1115, but not the air chip.
- Voltages, currents, CO₂ and the like exist as values, but each needed its own field in the series table, the payload, Home Assistant and so on.

**Goal:** everything the node measures or receives is a named value with its meaning attached; every output can take any of them. The weather logic (station values, dew point, QNH, rain statistics, weather networks) stays. It becomes one consumer among others instead of the wiring.

## Today: three ways of mapping

| Where | Mapped by |
|---|---|
| Value sources, extra values | a **★ sensor** (the whole device; the field follows from the place) |
| Virtual sensors, formulas, custom uploads, alarm texts, OLED screens | a **value name** (`rf300007DD_temp`, `bme280_temp`, `ds1`, …; `src[VF_COUNT][VS_SRC_LEN]` in `vsensor.h`) |
| Network sensors | **key fields** inside the receiver (`NetSlotCfg::key[VF_COUNT]`) |

Plus fixed lists that each name their own values: custom series (`SeriesField`), the LoRaWAN payload (`BinField`), the JSON / MQTT data, HA discovery.

## Target: three layers

```
INPUTS (central sensor list)     VALUES (all named)              OUTPUTS (own page)
Radio:   WH31 "garten"      →    garten.temp, garten.hum    →    Virtual WH31: temp = innen.temp …
Board:   BME280 "innen"     →    innen.temp, innen.press    →    AWEKAS, WU, Ecowitt upload, LoRaWAN
Network: Zigbee "pflanze1"  →    pflanze1.soil_moisture     →    MQTT, Home Assistant, InfluxDB,
Davis:   "davis"            →    davis.rain.today           →    charts, alarms, custom uploads …
```

### Inputs: the central sensor list

Everything the node reads or receives is one entry in **one list**: radio sensors, board chips (BME280 / BMP / SHT / …), DS18B20 probes, the PCB inputs (anemometer, rain gauge, AUX, analog inputs), INA / ADS / MLX / SCD, network sensors, computed sensors. Each entry, as A5c already does for radio sensors:

- **internal ID**, fixed, given by the node. Everything stored inside the node refers to it, so a rename breaks nothing.
- **custom ID**, freely chosen. It is the prefix of the value names.
- **display name**.
- the **values** it delivers, each with its metadata (below).

The source's own settings stay with the source and are only shown / linked from the list: I²C address, DS18B20 ROM binding, MQTT topic or URL, the formula, the radio channel, minimum signal.

Today radio, network and computed sensors are already ★ logical sensors; board sensors have a name and a custom ID (`board_sensors.h`) but live in their own list in `Config`. Moving them into the central list is step 2.

**Network sensors receive everything.** Format *JSON*: every numeric value of the message becomes a value, nested keys flattened (`weather.temp` → value `weather_temp`), up to a fixed number per slot (e.g. 16). No key fields any more. The status page shows what arrived:
`Network sensor 1: temperature 7 · humidity 93 · soil_moisture 4 · battery 100`.
The values' meaning (quantity, unit) is set once in the sensor list; until then a value is a plain number. Formats *Universal Weather Node* and *TTN* keep their fixed decoding and add the LoRaWAN custom fields (below).

### Values: names and metadata

**Name:** `<custom ID>.<value>[.<view>]` — **one separator, the dot** (decided 2026-12-06): `innen.temp`, `pflanze1.soil_moisture`, `davis.rain.today`. Mixing `_` and `.` was considered and dropped (as hard to teach as `.` vs `->`). Two parts = the current value, three = a [view](#kinds-and-views).

- Unambiguous because neither part may contain a dot: custom IDs allow `a-z 0-9 _ -` (no dot), value names are the sensor's keys with a nested JSON path flattened by `_` (`weather.temp` → `weather_temp`).
- It also fixes a limit of today's form: `<id>_<value>` is split at the **last** `_` (`lsensors.h`), which breaks as soon as a value name has an underscore (`soil_moisture`).
- The name does **not** carry the source (`board.bme280.temp` was considered): replacing the BME280 by a WH32 or a Zigbee sensor with the same custom ID keeps every chart, formula, upload and alarm working.
- **Custom IDs:** start with a letter (`1garten` already fails in formulas today: read as a broken number), no dot (as today), and **no `-` any more** (today the formula parser guesses with "the longest known name wins" next to the minus operator); the migration turns `-` into `_` and reports IDs that start with a digit.
- **Formulas:** names start with a letter or `_`, numbers with a digit or `.digit`, so `garten.temp` and `1.5` never clash; the tokenizer takes a dot *inside* a name (there is no dot operator). Views starting with a digit (`davis.rain.1h`) are unambiguous after a name — covered by tests.
- **Placeholders:** `{innen.temp:.1}` — decimals stay after the `:`; the name part allows the dot.
- **Targets that do not take dots:**

  | Target | Limit | Done as |
  |---|---|---|
  | Home Assistant | `unique_id` / `object_id` only `[a-z0-9_]` | dot → `_` (`innen_temp`); the `unique_id` uses the internal ID anyway |
  | Prometheus `/metrics` | no dot in metric or label *names* | names as label *values*: `uwn_value{sensor="innen",value="temp"}` |
  | JSON (API, MQTT) | dotted keys trouble jq, Telegraf, Node-RED | nested objects: `{"innen":{"temp":21.4}}` |
  | Network JSON | a key with a dot in the source (`"pm2.5"`) | → `pm2_5`; a clash gets a suffix |
  | Loxone | recognises values by text, dot untested | stays `_` until tested |

- Today's names (`bme280_temp`, `{rf17000008_temp}`) are rewritten by the [migration](#migration) in formulas, placeholders, alarm texts and virtual sensors, and accepted as input while the migration exists.

**Metadata** per value:

| Field | Example | Used by |
|---|---|---|
| quantity | temperature, humidity, pressure, voltage, current, power, soil moisture, CO₂, PM2.5, illuminance, … or *number* | unit conversion, HA `device_class`, LoRaWAN slot check, chart grouping |
| unit, decimals | V, 2 | display, API, HA |
| aggregation | mean / sum / min / max | history buckets (as `SeriesAgg` today) |
| freshness | max age before "stale" | every consumer |

Radio and board sensors bring their metadata from the decoder / driver; network values get it in the sensor list. One quantity table (key, unit, step, decimals, default aggregation, HA class) replaces the per-list tables (`SERIES_FIELDS`, the payload scales, the HA entity lists) — the same idea as `SERIES_FIELDS` today, for all values.

### Kinds and views

The **kind** of a value decides how it is aggregated and which **views** it offers. The user picks a view where a value is mapped (output page, charts, formulas): `davis.rain.today` for AWEKAS, `davis.rain.total` and `davis.rain.1h` for Home Assistant.

| Kind | Examples | Views |
|---|---|---|
| **measurement** (default) | temperature, humidity, voltage, pressure | `.avg10m` `.avg1h`, `.min_today` `.max_today`, `.min24h` `.max24h`, `.trend3h` (e.g. pressure tendency), `.age` |
| **counter** | rain, pulses, lightning, kWh | `.total` (running count), `.delta` (since the last cycle), `.rate` (per hour), `.10m` `.1h` `.24h` (sliding sums), `.today` `.yesterday` `.week` `.month` `.year`, `.last` (time of the last increase, e.g. last rain) |
| **direction** | wind direction | `.avg10m` (vector mean: 350° and 10° give 0°, not 180°) |
| **wind speed** | wind, gust | `.avg10m`, `.gust10m` (WMO window) |

- A counter also fixes the rest: a reset (battery change) causes no jump, HA gets `state_class: total_increasing`, charts sum.
- **Who knows the kind:** radio decoders and board drivers bring it (rain is a counter, wind direction a direction). For network values the user picks it from these few kinds; default *measurement*.
- **Quantities on demand:** the views come from the kind, not the quantity, so a Zigbee energy meter set to *counter* gets `.today` etc. at once. A new **quantity** (energy in kWh with HA `device_class: energy`, gas, water …) is only added to the quantity table when someone asks for it; until then the value is a counter with a free unit.
- **Data:** for the station values almost everything exists (rain statistics, the 10-min wind window, history tiers, records, pressure tendency). For any other value the cheap views (`.total`, `.delta`, `.rate`, `.min_today` / `.max_today`, `.age`: a few running numbers) are always there; sliding windows (`.1h`, `.24h`, `.avg10m`) need a ring buffer — available for values that have a chart anyway, otherwise switched on per value and counted in the memory budget.
- The default mapping uses the views the outputs send today.
- Values computed from several values (dew point, feels-like, QNH) stay own values (`station.dew` …), not views.

### Station values: ordinary values with a fixed name

*Revised 2026-12-06 (maintainer's question: are the fixed fields for outdoor temperature etc. still needed?).* The station needs exactly one temperature, humidity, pressure, wind, rain, UV and light for its own logic (dew point, QNH, rain statistics, sunshine, dashboard, history, records). So these **seven places stay, as fixed names** — but they are **ordinary values, no separate mechanism**: `station.temp`, `station.hum`, `station.press`, `station.wind` (speed / gust / direction together), `station.rain`, `station.uv`, `station.light`.

Each of them has a **source**, a [value reference](#value-references) like every output field: *Auto* (default, as today: board sensor first, then ★ order), a sensor (all its matching values), or a single value (`gewaechshaus.temp`). Wind stays one sensor by default (speed, gust, direction belong together); mixing is possible.

- The place is fixed, its source is free. Dew point, QNH and the others are fixed consumers of `station.*`.
- Today's *Value sources* page is the editor of exactly these references; nothing else changes for the user.
- **Auto skips indoor sensors.** A flag *indoor* per board sensor (like the radio sensors' indoor ID, `rfIsIndoor`) makes Auto pass it over; the flag does not stop a hand-picked source. A board BME280 inside the housing is the common case (found on the test node, 2026-12-06).

### Value references

One mechanism replaces three (value sources, extra values, the fixed fields of the uploads). A **reference** is stored as text and resolved to a value:

| Form | Meaning |
|---|---|
| `auto` | the first sensor that delivers this field (board, then ★ order; indoor ones skipped) — only where the field has a rule (station values, extra values) |
| `station` | the station value of that field (`station.temp`) — the default of every output field |
| `@L3F9A2C` | a sensor (internal ID); the field follows from the place, as the ★ source does today |
| `@L3F9A2C.soil_moisture[.view]` | one value of a sensor, optionally with a view |
| *(empty)* | off, nothing is reported |

Stored with the internal ID (a rename breaks nothing), shown with the custom ID. Resolved once per configuration change; the lookup of a reference is the same name resolution the formulas and placeholders use (`rfRadioIdOfPlaceholder`, the value pool).

### Outputs: their own page

Two kinds:

| | Examples | How they are filled |
|---|---|---|
| **Free outputs** | MQTT, Home Assistant, InfluxDB, `/metrics`, REST API, **charts**, alarms, custom uploads | pick values or whole subtrees; the rest follows from the metadata |
| **Fixed outputs** | AWEKAS, Weather Underground, Wetternetzwerk.pro, Ecowitt-protocol upload, virtual sensors, LoRaWAN | the target defines the fields; each field gets a value (default: the station value) |

- **Charts: recording and display are two things** (decided 2026-12-06).
  - **History is a property of the value** (value list: a tick *History*, with the memory it takes — 3.6 KB per value today — and an upper limit). A recorded value serves the dashboard, `/api/history`, the sliding views (`.24h`) and the records alike.
  - **The dashboard is an output with its own configuration:** a chart is an object with a title, **one or more curves** (values with history, each with a colour; e.g. `innen.temp` + `garten.temp` + `gewaechshaus.temp`), one axis per unit, at most two (left / right), and an order / group on the dashboard. A value may appear in several charts without being recorded twice.
  - **Shortcut:** next to *History* in the value list a button *Create chart* adds a chart with just this value. Picking a value without history in the chart configuration offers the tick right there.
  - **Default:** today's charts (temperature, humidity, pressure, wind, rain …) are the preset of this configuration; *Default mapping* brings them back.
  - This replaces the custom series (fixed `SeriesField` list). Until then the board's air sensor is in that list (`SF_BTEMP`, `SF_BHUM`, `SF_BPRESS`, 2026-12-06).
- **MQTT:** the tree follows the sensor list (`station/…`, `sensors/<custom ID>/<value>`); subtrees can be shown / hidden; one JSON or one topic per value.
- **Home Assistant:** discovery from the metadata — a voltage becomes `device_class: voltage` in V without code per value.
- **Fixed outputs:** every field of the target (AWEKAS temperature, WU soil moisture 1, …) holds a [value reference](#value-references); default `station` for the weather fields and `auto` for the extra ones, so nothing needs mapping out of the box. A field may point to any value, so AWEKAS can get other soil moistures than WU. The **extra values** (today one global list, `Config::extraSrc[]`) are these fields; the global list goes when the last output has moved. The reference is stored per output and field as short text (internal ID + key); an output's fields are rendered from one table of the target's fields (`mapping_defaults.*` also holds their defaults).
- **Virtual sensors** are mapped explicitly, as today.

**Compatibility:** 4.x is released and people have automations on today's MQTT topics and HA entities. The default selection of each free output is exactly today's tree / entities; that is a preset of the generic mechanism, not a second code path (see [Migration](#migration)).

## Out of the box: default mapping

A new node with a weather station must still work without touching the mapping. The defaults are **ordinary entries**, exactly as if the user had made them: visible, editable, nothing hidden behind them.

- **Station values default to *Auto*** (as today: board sensor first, then ★ 1–4, the first one that delivers the value). *Auto* is an explicit, visible choice in the field, not a hidden fallback; it survives sensor changes.
- **Outputs refer to station values, not to sensors.** AWEKAS temperature = *station temperature*, HA = today's entity set, LoRaWAN slots = today's content, the MQTT tree = today's tree. A new weather sensor taken over (★) therefore reaches every output without any mapping step.
- **Extra values default to *Auto*** where they are today (soil, leaf, air, snow: the ★ sensors of that kind in ★ order).
- **One table of defaults** (`mapping_defaults.*`, host-tested) is used by: the first start, the reset buttons below, and as the target of the [migration](#migration). So "default" means the same everywhere.

**Back to the defaults:** a button **Default mapping** per area — *Station values*, each output, and *everything* — writes the default entries again, after a confirmation that lists what will change. Sensors, their IDs and names, the source settings and the history stay; only the mapping is reset. Whoever has configured themselves into a corner gets back with one click; whoever changed only AWEKAS resets only AWEKAS.

**Optional, later:** *Fix to the current sensors* — turns an *Auto* into the sensor it resolves to now (for users who want no automatic switching when a sensor drops out).

## LoRaWAN

The compact binary format (version 4, `payload.h`) already works with slots: a variable-length presence mask (7 field bits per byte, bit 7 = another byte follows), only fields whose bit is set are sent, each field has a fixed size and scale (41 fields, `BinField`), and `dropNextGroup()` removes the least important groups when the data rate is slow.

### Fixed slots, freely assignable

Each existing slot gets a value from the pool. Default: the station value it carries today, so nothing changes without a choice. The slot keeps its encoding and size, so it only accepts values of its quantity (a temperature slot takes temperatures, i16 ×10). The decoder is unchanged.

### Custom fields

New slots appended to the mask (e.g. 8), switched on per checkbox. The mask is extensible, so old decoders skip nothing they know. Because a fixed decoder cannot know what a custom field holds, each one carries its quantity:

`[quantity code: 1 byte][value: 2 bytes]` — the code fixes scale and unit (temperature ×10, voltage ×1000, % ×10, CO₂ ×1, number ×100 …). **3 bytes per field.**

- The standard decoder shows `custom_3: 12.84 V (voltage)`.
- The node's **decoder download** is generated from the configuration and puts in the names (`gwh_akku_voltage`). The names never go on air.
- Custom fields get a **priority** for `dropNextGroup()`.
- The quantity code table is versioned with the decoder (1 byte = 256 codes).
- **Receive side:** the network sensor *Universal Weather Node via TTN* takes the custom fields as values with their metadata (`rannungen_custom3`, voltage, V); they get a name in the sensor list like any other value — chart and outputs at the receiving node without programming.

### Airtime first: reuse fixed slots

Custom fields cost airtime. The settings page says so, with the tip to **reuse a fixed slot of the same quantity** that is not needed otherwise (e.g. the DS18B20 #3 temperature slot for an indoor temperature, the AUX voltage slot for a battery voltage): 2 bytes instead of 3, no mask byte more, and the standard decoder already knows the unit. The generated decoder can still name it correctly.

### Live calculator on the LoRaWAN page (no backend)

The page shows, as you tick and assign, the payload and its cost — computed in the browser:

- **Payload size:** version byte + mask bytes + the sizes of the selected fields. The field table (key, size, quantity, drop group) is emitted into the page from the **same table** the encoder uses — today the sizes are implicit in `payload_binary.cpp`, so step 5 makes them an explicit table, and a host test checks that the encoder's output length matches the table for every field combination.
- **Airtime** per data rate (Semtech formula: 13 bytes LoRaWAN overhead, CR 4/5, explicit header, CRC, low-data-rate optimisation at SF11/12 125 kHz). Example: 20 bytes payload → SF7 72 ms, SF9 247 ms, SF10 453 ms, SF12 1810 ms; 44 bytes → 108 / 349 / 657 / 2630 ms.
- **Fits / does not fit** per data rate (EU868: 51 bytes at DR0–2, 115 at DR3, 222 at DR4–5; US915 DR0 11 bytes) and **what `dropNextGroup()` would drop**, in order.
- **Shortest interval** at 1 % duty cycle (airtime × 100) and against TTN's fair-use 30 s per day, for the configured uplink interval.
- Values that are absent at a given cycle cost nothing (bit clear); the calculator shows the worst case (all present) and notes this.

## Migration

A migration is needed (4.x is released, unlike before 4.0.0), but **only for a limited time**: there are perhaps 20 installations, so it is not carried along forever (maintainer, 2026-12-06).

- **Once at boot:** the new firmware converts the stored settings into the new form, writes them, and from then on reads only the new form. The conversion code sits in one file (`config_migrate_*.cpp`) with its host test.
- **Removed after two minor releases** (or about three months, whichever is later): the file and its test go.
- **Upgrade path instead of eternal compatibility:** the README (*Current release*) and the release notes show the path for old installations, e.g. `3.x → 4.0.12 → 4.1.0 → current` (each arrow keeps the settings; 3.x → 4.x still needs the one USB flash of the `-factory.bin`). The update check offers the intermediate version as the next step when the installed one is older than the oldest version the migration still reads.
- **Settings backups** of older firmware restore through the same conversion while it exists; afterwards they are refused with a clear message.
- **Cost while it exists:** flash only (a few KB of code, no RAM at run time — it runs once at boot and its buffers are freed); the real cost is code to keep correct and tested, hence the time limit.
- **No permanent compatibility paths:** the new generic outputs get **today's output as their default selection** (MQTT tree, HA entities, Influx fields, `/metrics`), not as a second code path. Whoever changes the selection gets the new form; nothing old is kept alongside.

What is converted:

- value sources → station values (same meaning);
- extra values → the fixed outputs' per-field mapping;
- custom series → charts on value names (a series stores the internal ID + field today; the field maps to the value);
- network sensor key fields → the slot receives everything; the old key → metadata of that value (quantity from the field it was in);
- LoRaWAN: fixed slots keep their current content; no custom fields.
- value names `<id>_<value>` → `<id>.<value>` in formulas, placeholders (custom uploads, alarm texts, OLED screens) and virtual sensors.

## Steps

Each step is useful alone:

1. **Network sensors receive all values** (status page lists them, metadata in the sensor list); every value can get a chart; values usable as value names in formulas, virtual sensors and computed sensors. Quick win before it (built 2026-12-06): the board's air sensor (temperature / humidity / station pressure) as board values in the custom series.
2. **Board sensors and PCB inputs in the central sensor list**, all with internal ID, custom ID, name.
3. **Free outputs generic:** MQTT tree with selection, HA discovery from metadata, InfluxDB, `/metrics`; today's output as the default selection.
4. **Value references and the fixed outputs.**
   - 4a (done): *Default mapping* buttons on the value sources and the extra values; values of a sensor as a table (value, now, to the outputs, quantity).
   - 4b: the *indoor* flag of board sensors (Auto skips them); the reference type (parse / resolve / stored form, host-tested) and the one defaults table `mapping_defaults.*`.
   - 4c: the station values as `station.*` values with their reference (the Value sources page edits them); the extra values become references; the weather networks (WU, Weather Cloud, Wetternetzwerk.pro, AWEKAS, Ecowitt) read their fields through references, one output after the other, each in its own commit, the global extra list removed after the last. Split (2026-12-06): **4c-1** = the station values and the *Values* tab ([design below](#step-4c-1-design)); **4c-2** = the settings page in its final layout (tabs *Sources* / *Sensors* / *Values* / *Outputs*, dashboard editor, page < 150 KB), one station value table, the free outputs on one path with a selection per output, the fixed outputs (weather networks, extra values, virtual sensors) and the alarms through references, the network sensors without key fields ([design below](#step-4c-2-design); 5 agent sessions).
   - 4g: **computed values** ([design below](#computed-values-design)): a computed sensor is a group with its own custom ID and a free list of named formulas; every result is an ordinary pool value. Replaces the four fixed-field computed sensors. Built after 4c-1, before 4f; order of the remaining work (maintainer, 2026-12-06): 4g → 4f → 4c-2 → 4e → 5 → release.
   - 4d: the central sensor list shown as one list (★ and board entries together; the storage is one table since the merge of `lsens` and `bsens`: board block first, ★ entries after it, see `src/lsensors.h`). **Done:** Settings → Sensors starts with one list (name, custom ID, indoor for every entry, ★ order, value table per row); the radio and network sections keep only their source-specific settings.
   - 4e: **kinds and views** (see [Kinds and views](#kinds-and-views)): measurement / counter / direction / wind speed with their views; cheap views always, sliding windows only for values with history or switched on. [Design below](#step-4e-design).
   - 4f: **history and dashboard charts** (see Outputs, *Charts*): *History* as a tick on the value, the dashboard as an output with charts of several curves; replaces the custom series and the provisional `SF_P_<quantity>` format; the series "Innen (BME280)" (today `SF_BTEMP`) must survive the migration. [Design below](#step-4f-design).
   - 4c-2: see 4c above; design: [Step 4c-2 design](#step-4c-2-design). Builds on the station Auto rules of 2026-12-07 (indoor flag removed, temperature Auto = ★ radio sensors only, humidity Auto = the temperature sensor's humidity, loop check per station value).
   - U: **unify - done 2026-12-07** (cleanup before 4c-2, no new function): the sensor table, the radio table and the value metadata behind accessors (storage private, compiler-enforced), one value reader and one freshness rule, one key table per sensor family, one unit conversion, one name parser and lookup chain for every field, one NVS blob load / save, a seqlock template, lock guards and a documented lock order. Order: 4f → **U** → 4c-2 → 4e → 5 → release. [Design below](#step-u-design-unify).
   - Rules for custom IDs (see Values, *Name*): must start with a letter, no `-` any more (not yet enforced: `lsCustomIdCheck` still allows `-` and a leading digit); the boot migration turns `-` into `_` and reports IDs starting with a digit. On the pre-merge list.
5. **LoRaWAN:** explicit field table, fixed slots assignable, custom fields with quantity code, generated decoder, live calculator, receive side in the TTN network sensor. [Design below](#step-5-design-lorawan).

### Step 4c-1 design

*Agreed 2026-12-06 (maintainer decisions Q1–Q7 at the end), built on branch `ivo`.* Goal: the *Values* tab shows the concept — station values with a reference each, and every value of every sensor in one table. 4c-2 (extra values, weather networks) follows.

**Findings in today's code** (what the design has to bridge):

- `srcCompute()` reads two kinds of values only: the **board globals** (`boardTempC`, `boardHumidity`, `boardPressAbs`, `boardLux`, the anemometer / rain gauge / UV input paths, `boardProbeTempC()`) and the **fixed fields of `gRfSensors`** (`tempC`, `humidity` …, freshness by `RF_VAL_*`). Network sensors (E1…) and computed sensors (E2…) are in `gRfSensors` with their fixed fields (from the key fields / formulas), so they already work as a *sensor* source. Nothing reads the **value pool** (board values, network extras).
- Radio sensors put **nothing** into the pool: `garten.temp` exists only as a fixed field (`ph_live.cpp` `rfLookup()` / `phSensorValue()` read fixed field first, then pool). The per-value tables of 4d therefore show board and network-extra values, but no radio values. **Decided (Q7): every received value is an ordinary value** — `rfStoreValues()`, the one place the readings of radio, network and computed sensors are stored, also publishes the ★ sensor's present fixed fields to the pool under their natural keys (below, D14).
- The **PCB inputs** (anemometer, rain gauge, UV input) are not in the sensor table yet (step 2 did probes and I²C chips only), so "board wind" has no reference.
- `srcResolve()` resolves from scratch on every call (≈40 call sites, several locks per call); the settings POST writes `gCfg` in place on the web task.

**Decisions**

| # | Decision | Reason |
|---|---|---|
| D1 | Seven station values `SV_TEMP=0, SV_WIND, SV_RAIN, SV_UV, SV_LIGHT, SV_PRESS, SV_HUM` — the `SrcGroup` order with humidity appended (as `sources.cpp` already does internally with `SG_HUM = SG_COUNT`). `SrcGroup` stays for the wire (payload bits, JSON keys, HA groups). | No churn in the ≈40 `srcActive()` / `srcResolve()` callers. |
| D2 | Each holds a reference (`value_ref.h`): `auto`, `@L…` (sensor), `@L….key` (single value), `""` (off). `station` and views are refused for station values. | Grammar of the concept; views come with 4e. |
| D3 | **Wind, rain, UV: `auto` / sensor / off only.** Temperature, humidity, pressure, light: also a single value. | Wind is accumulated per packet (`srcRfPacket()`, 10-min buckets) and rain is a counter (delta per packet, gap spreading, `sensor_totals`) — a pool value has no packet hook and no reset handling until the counter kind (4e). UV has no quantity in `VpQuantity` yet (open question Q4). No wind mixing in 4c-1. |
| D4 | **Humidity has its own reference, default `auto`; "same as the temperature" goes.** | Auto uses the same rule for both, so with defaults they pick the same sensor; a hand-picked temperature sensor gets the same sensor for humidity by choosing it. The migration copies the temperature's reference where 4.0.x had "same" (no change for existing nodes). |
| D5 | **Auto unchanged:** board native path first (indoor board chip skipped for temp / hum), then the ★ sensors in ★ order (indoor skipped for temp / hum), without ★ the first four received in Ecowitt order. Auto never picks a probe or a pool value. | Out-of-the-box behaviour stays exactly as 4.0.x; pool values have no meaning until a quantity is set. |
| D6 | **The PCB inputs get board entries:** board indices appended after the chips (`BT_COUNT = BS_PROBES + AIR_CHIP_COUNT + 3`, 21 ≤ `LS_BOARD_MAX`): anemometer, rain gauge, UV input; default custom IDs `anemometer`, `raingauge`, `uvinput` (must pass `lsCustomIdCheck`, host test). Existing table IDs (E3000001…) keep their meaning. Shown in the sensor list only when the PCB is allowed and the input is on (`windEn`, `rainEn`, `ioUvActive()`). They publish **no pool values** in 4c-1 (rain is a counter → 4e; wind / UV follow with 4e too). | A board anemometer must be referable (`@L….`); appending keeps stored IDs. |
| D7 | **One value reader** `src/value_read.{h,cpp}`: `bool vrdRead(uint32_t owner, const char* key, float& v, uint32_t& ageMs)` — fixed field of the owner's `gRfSensors` entry (the `PH_RF_FIELDS` keys, freshness as `rfLookup()`), else the pool slot (freshness `netValueFreshMs()`); `int vrdKeys(owner, keys[], max)` = present fixed fields then pool keys; `uint8_t vrdFixedQuantity(key)` (temp → temperature, hum → humidity, press → pressure, lux → illuminance, moist → soil moisture, pm1/pm25/pm10 → PM, co2 → CO₂, else number). `rfLookup()` / `phSensorValue()` / `valueNowText()` use it. | One definition of "the values of a sensor" for the station resolution, the *Values* table and the placeholders. |
| D8 | **Resolution** (a reference → what `srcCompute()` reads), per station value: *probe entry* (sensor or `.temp`) → the probe (temperature only); *board chip entry* (sensor or its natural key `temp`/`hum`/`press`/`lux`) → the board native path while that chip is the chosen one for the kind (`airThChip` / `airPressChip` / `airLightChip`), another key of a chip (`mlx90614.sky`, `ads1115.ain1`) → its pool value; *PCB entry* → the board native path of its group; *★ entry* (radio, network, computed; sensor or its natural key) → `gRfSensors` index by `sourceId` with `radioHas()`, another key → the pool value of that owner. Unknown / removed entry → nothing (as today: never another sensor's value). Calibration (`calTemp()` …) and QNH / QFF apply after the source, for every kind. | Natural keys of a sensor and the sensor form mean the same, so a single value of a radio sensor needs no new path. |
| D9 | `srcResolve()` keeps its `int` result; new `SRC_IS_VALUE = -3` for a pool pick (active, neither board nor radio). `SRC_IS_BOARD` means **only** the board's native path of that group (so `srcBoardRain()` / `srcBoardLight()` stay correct). Light from a pool value: sunshine duration counted in `srcUpdateCycle()` (cycle length, lux ≥ threshold), like `srcBoardLight()`. Solar W/m² only from a radio pick (as today). | Keeps every caller; no wrong board value behind a pool pick. |
| D10 | Wire outputs unchanged: payload source bits (0 none, 1 board, 2 wireless — a pool pick by its owner: board ID → 1, else 2), JSON `sources` strings `board` / `radio:<ID>` / `none` (a pool pick shows its owner the same way), schema unchanged. | No contract change for decoders and API users. |
| D11 | **Resolved once per change, published lock-free:** a bind table (7 entries: kind, probe / chip, `sourceId`, key, cached pool slot; ≈ 250 bytes, internal RAM, fixed) stamped with three generations — config refs (`gSvGen`), sensor table (`LogicalSensorTable::gen`, bumped by every mutator that adds / removes an entry or changes `sourceId`: `lsAdd`, `lsRemove`, `lsRebindRadioId`, `lsAppend`, `lsUnpack`), pool (`vpGeneration()`). A reader copies its entry under a **seqlock** (pattern of `value_pool.cpp`); on a stale stamp it rebuilds under `LsGuard` (writer lock and table read in one, microseconds, nothing blocking inside), re-checking the stamp first. `gCfg.stationRef[]` is written only through `svSetRef()` (under `LsGuard`, bumps `gSvGen`) or before the tasks start; `saveConfig()` / the portal's whole-`Config` copy bump `gSvGen` as a backstop. Per call only the live part stays: Auto's search, freshness, `rfIndexOfId()`. | No text parsing or table lookups per cycle; no torn reference read on core 1 while the web task saves. |
| D12 | **Storage:** `Config::stationRef[SV_COUNT][SV_REF_LEN]`, `SV_REF_LEN = 1 + 7 + 1 + (VP_KEY_LEN − 1) + 1 = 33` (no view); NVS keys `sref0`…`sref6` (strings). Replaces `srcSel[6]`, `sourceInternalId[6][8]`, `humSel`, `humInternalId` (+168 bytes in `Config`). Defaults `auto` ×7 (`mapping_defaults`: `mdStationRef(sv)`, `mdApplyStation()` writes them; `firmware_mappingdefaults` checks the initialisers agree). | Seven short strings belong in `Config` (portal / backup copy semantics); the many output-field references of 4c-2 go into their own blob in PSRAM. |
| D14 | **Radio, network and computed readings go into the pool.** *(2026-12-10: the pool is the only source of measured values — every table sensor publishes, ★ or not, and is forgotten when its entry is taken over or removed unless it is ★; Auto and a whole ★ sensor resolve the station values from the pool by owner + main key (`sources.cpp` `mainKey()`); the radio table is receiver state only.)* `rfStoreValues()` (every reading of a ★ sensor passes it; the extras of the Fine Offset frames are set just before it) publishes the fields the packet carried under the keys of the placeholders: `temp hum press wind gust dir rain uv lux` (stamped with the packet time) and, with every packet that has them, `moist leaf pm1 pm25 pm10 co2 dist`. One spelling: `VRD_FIXED_KEYS` in `value_read.h`, used by the pool, `PH_RF_FIELDS` and the reader. Sensors that are not ★ publish nothing (neighbours would fill the pool). `rain` is the sensor's total as it is reported (`rfRainTotalOut()`). The **out flag of these values defaults to off** (they already reach MQTT / HA through the sensor's own entities), their default quantity is `vrdFixedQuantity()`. Capacity: `VP_SLOTS` 512 (PSRAM, 44 bytes a slot = 22 KB), `VP_PER_OWNER` 32 (4 network sensors × 9 fixed + 16 numbers of the message; a message takes at most `NET_EXTRA_MAX` = 16 numbers), the counted-refusals table `VP_DROP_OWNERS` 64; 32 ★ sensors with all 16 fixed fields fit (host test). Concurrency as the pool is designed: the writers are the radio / loop task and the network task, every writer takes the pool's mutex for a few memory writes, readers copy slots under the seqlock. | The concept: every received value is an ordinary value (`garten.temp` like `ds1.temp`); the *Values* table shows radio values like all others. |
| D13 | **Old numbers stay a write-only input** (permanent, `station_ref.cpp`): `svRefFromOldSel(sv, sel, iid, table, out)` — 0 → `auto`; 1 (board) → the board entry of that group (temp / hum: the chosen T/H chip, press / light: the chosen chip, wind / rain / UV: the PCB entry); none found → refused; 2–33 → the bound `iid` if valid, else the n-th ★ entry, none → refused (received-only "wireless n" beyond the ★ list goes away); 34 → off; 35–37 → `@<probe entry>.temp`; 38 (humidity only) → the temperature's reference (a probe → off). Used by the parameters and by the migration. | LoRaWAN downlinks carry only `int16`; the README parameter table is a wire contract. |

**Affected places**

| Place | What happens |
|---|---|
| `src/station_ref.{h,cpp}` (new, pure) | `StationValue`, `SV_REF_LEN`, `svRefCheck(sv, text, why)` (D2 / D3 forms; with the tables: entry known, single value's quantity matches — `vmQuantity` / `vrdFixedQuantity`), `svRefFromOldSel()` (D13), the board entry of a group. |
| `src/value_read.{h,cpp}` (new) | D7. |
| `src/sources.{h,cpp}` | `srcSel` / `srcBindSel` / `srcFormValue` / `srcSetFormId` / `srcHum*` / `srcBoundInternalId` / `SRC_SAME` / `SRC_DS1` removed; bind table + seqlock (D11), resolution (D8 / D9), `svSetRef()`, `srcSetOldSel(sv, sel)` (params), `srcPick(sv, SrcPickInfo&)` (kind, entry internal ID, key, for the pages). `SrcSel` numbers stay as the parameter contract only. |
| `src/board_table.*`, `board_publish.cpp` | PCB entries (D6); `btFieldValid` knows them (no keys). |
| `src/lsensors.*` | `gen` member (not packed, ignored by `lsEqual`), bumped by the mutators of D11. |
| `src/config.{h,cpp}`, `config_sanitize.cpp` | D12; invalid stored text → `auto`. |
| `src/mapping_defaults.*` | `mdStationRef()`, `mdApplyStation()` on references. |
| `src/params.cpp` | 45–49, 54, 69 through `srcSetOldSel()` (D13); 45 also sets the humidity to the temperature's reference (as "same" did); refused number → `false`. `docs/settings.md` rows 45–49 / 54 / 69 reworded. |
| `src/web_api.cpp` *Values* tab | Section **Station values** (replaces *Value sources*, anchor `valuesrc` kept): rows temp, hum, press, wind, rain, UV, light; per row a select `sv_<name>` — *Auto*, optgroup *Sensors* (board entries that deliver it now, ★ entries — all, marked "not received" when silent), optgroup *Values* (temp / hum / press / light only: every value of every sensor whose quantity matches, shown `customId.key`), *Off*; the stored reference is the option value (shown with custom IDs, stored with internal IDs — no `vrFromShown` needed); a chosen entry that no longer offers itself stays listed as "not found". After the select the resolved source and value: `Auto → garten.temp: −1.1 °C` (from `srcPick()` and `gSrc`; wind / rain: source only). *Default mapping* button `data-defmap='sv_'` (the JS `src` / `xsrc` special case goes), `data-def='auto'`. The extra values stay below as they are (4c-2). POST: per present `sv_*` field `svRefCheck()` → `svSetRef()`, else the field's rejection text. |
| `src/web_api.cpp` *Values* tab, new section **Values** | All values of all sensors, grouped by sensor in table order (one sub-header per sensor: name, custom ID, source kind), rows `customId.key` / now / quantity / to the outputs, from `vrdKeys()`. Pool values: the 4d controls (`vo_` / `vq_`, `takeValueMeta()` unchanged). The fixed fields of ★ sensors are pool values too (D14): they have the same controls (quantity default `vrdFixedQuantity`, out flag default off). Sits after *Station values*, before the custom series. |
| `src/web_api.cpp` sensor list | The value sub-table goes; the values cell keeps its summary plus a link `→ Values (n)` to `#values`. |
| Status page, *Sources* line | Per station value `Temperature: Auto → garten` / `garten.weather_temp` / `bme280` / `ds1` / off, from `srcPick()`; shown when a reference is not `auto` or the radio is on (as now). |
| `json_payload.cpp`, `api_info.cpp` | `sources` built from `srcResolve()` as now (D10); no schema change. |
| `lora_payload.cpp` `srcBits()` | D10. |
| `wifi_mqtt.cpp` HA groups | `off[g]` = reference empty. |
| `rf_trace.cpp` dump | Prints the references (stored form) instead of numbers. |
| `src/portal.cpp` | The *value sources* field (`srcs`) goes: the portal is for network basics, the settings page does the rest (Q3). |
| Setup wizard, OLED | Nothing (they do not touch the sources; OLED only `srcActive()`). |
| Settings backup | Fields `sv_*` carry the stored form (the ★ table travels with the backup, so internal IDs match). `SETTINGS_BACKUP_VERSION` 3; a version-2 file's `srcair` … `srchum` are converted by the migration file before the POST (below). |
| i18n | New: section titles *Station values* / *Values*, optgroups *Sensors* / *Values*, row labels (reuse the existing ones where they fit), "Auto →", "with the sensor", rejections (*quantity does not match*, *wind / rain / UV take a sensor*, *unknown sensor*), PCB entry names. Removed with their code: *same as the temperature*, *board sensor*, *wireless slot empty / not received*, the portal's sources label, the old value-source hints. |
| Docs | `docs/wireless-sensors.md` *Value Sources* → *Station values* (links of `doc_links.test.js` follow), `docs/settings.md` (parameters, *Values* tab), `docs/values.md`, `CHANGELOG` (ivo section). |

**Migration** (`src/config_migrate_ivo.cpp` + `config_migrate.h`, the one file of this rework's conversions; removed per [Migration](#migration)):

- `cmStationRefs(const CmOldSources& old, const LogicalSensorTable& t, AirMask chips, char out[SV_COUNT][SV_REF_LEN], CmReport&)` — pure: the 4.0.x `src0…src5` + `srciid0…5` + `srchum` + `srchiid` through `svRefFromOldSel()`; where that refuses (board with no chip found, "wireless n" beyond the ★ list): `auto` for board (with a report line), off for wireless n (report line).
- Runs **once at boot after `sensorsInit()`** (the chosen chips must be known for "board"): new keys missing and old keys present → convert, write `sref*`, remove the old keys, log the report (serial log + one status-page note until the next save). No old keys → defaults. ivo dev builds still store the 4.0.x keys, so the same path covers them.
- Backup: `cmBackupSources(JsonObject set, table)` turns a version-2 file's `srcair` … `srcpress` / `srchum` (internal IDs or numbers) into `sv_*` with the same function; the restored ★ table is in place first.

**Tests**

- New `test/firmware_stationref.cpp`: `svRefCheck` per station value (allowed / refused forms, `station`, views, wind / rain / UV value form, quantity mismatch); `svRefFromOldSel` for every number class (0, 1 per group incl. PCB and chip entries, 2–33 bound / unbound / beyond ★, 34, 35–37, 38 with sensor / auto / probe temperature).
- New `test/firmware_valueread.cpp`: fixed field before pool, freshness of both, `vrdKeys` order, `vrdFixedQuantity`.
- `firmware_srcbind.cpp` / `firmware_srclive.cpp` / `firmware_rf.cpp` (and the few lines in `rfauto`, `calibration`, `influx`, `metrics`, `payload`, `records_store`, `telemetry`): set sources through `srcSetOldSel()` / `svSetRef()` instead of `gCfg.srcSel`; new cases: each reference form resolves (radio, network E1, computed E2, board chip, chip not chosen → nothing, probe, PCB, pool value of a network sensor, pool value of a board chip), Auto with indoor board chip and indoor ★ skipped, removed entry → nothing, battery re-bind (`lsRebindRadioId`) followed via `gen`, cache rebuilt on each of the three generations, humidity independent of temperature, `SRC_IS_VALUE` not counted as board in `srcBoardRain` / `srcBoardLight`, sunshine from a pool light value, `srcBits` by owner.
- New `test/firmware_configmigrate.cpp`: every 4.0.x combination → references, "same" handling, report lines, backup v2 conversion.
- `firmware_boardtable.cpp`: PCB entries, old indices / IDs unchanged, default IDs valid. `firmware_lsensors.cpp`: `gen` bumped by each mutator, not by readers / `lsEqual`. `firmware_mappingdefaults.cpp`: references. `firmware_backup.cpp`: version 3. `i18n.test.js` / `doc_links.test.js` follow. Registered in `test/firmware_runtime.test.js`.

**Cut into commits** (too big for one): (1) `value_read`, `station_ref`, PCB board entries, `lsensors` `gen` — additive, no behaviour change, with their tests; (2) station values on references: `Config` / NVS, `sources.cpp` binds, params, *Station values* section, status line, trace, HA groups, portal field, docs, tests; (3) migration + backup v3 (must land together with (2) before anyone flashes a node with settings — flash only after (3)); (4) the *Values* section and the slimmer sensor list.

**Decisions on the open questions (maintainer, 2026-12-06)**

- Q1 Humidity: "same as the temperature" goes; humidity has its own reference, default `auto`; the migration copies the temperature's reference where "same" was set (D4).
- Q2 Parameters 45–49 / 54 / 69 stay as a write-only number → reference mapping (`svRefFromOldSel`, D13).
- Q3 The *value sources* field of the portal is dropped.
- Q4 No UV quantity now (comes on demand, with 4e); UV stays sensor-only.
- Q5 PCB entries get the default custom IDs `anemometer`, `raingauge`, `uvinput`; they publish no pool values in 4c-1 (D6).
- Q6 Migration: "board" with no chip found at boot → `auto`, with a line in the log.
- Q7 Radio sensors' values **do** go into the value pool (D14); their out flag defaults to off; the *Values* table shows them like all others, no "with the sensor" special case.

### Computed values design

*Step 4g, decisions at the end of this section.* Goal: a computed sensor is a **group** — one entry of the sensor table with its own custom ID (`sourceId` E2…) — holding a **free list of named formulas**. Each formula gives one value `<custom ID>.<key>` with a quantity and a kind; the value lands in the value pool like any other, so it can be a station source, go to the free outputs, a chart, an alarm or another formula. A VPD is `gh.vpd` in kPa, not a "temperature".

**Findings in today's code**

- `computed.h` / `computed.cpp` / `computed_run.cpp`: `COMP_SLOTS = 4`, per slot `on` + one formula per `VF_*` field (9 × 201 bytes), ~7.2 KB `CompSettings` in PSRAM behind its own `std::mutex`, NVS blob `compsens` (version 1). `compCycle()` (main loop, before the sources) evaluates slot after slot and writes the results through `netToRfValues()` / `rfStoreValues()` into **`gRfSensors`** as a pseudo radio sensor (`RF_PROTO_COMPUTED`, IDs E2000001…E2000004); since D14 `rfStoreValues()` also mirrors them into the pool under the fixed keys.
- Loops are prevented by numbering: a formula may read computed sensors with a **lower slot number** only (`lookup()` refuses the same or a later slot), and no main values (`temp`, `hum` …) at all.
- **Formula names:** the tokenizer already takes dotted names (`garten.temp`, `davis.rain.1h`; `dotInName()`), `FORMULA_NAME_MAX = 47`; the "longest known name wins" rule still handles `-` in custom IDs. Names resolve through `phSensorValue()` → `rfIndexOfPlaceholder()` (fixed field of a `gRfSensors` entry) → `poolLookup()` (pool, `rfRadioIdOfPlaceholder()`); `lsOfPlaceholder()` / `splitName()` splits at the first `.` (else the last `_`). Formulas are **stored as typed** (custom IDs, `garten_temp`, `rf3_temp`, `rfE2000001_temp` all occur), so a custom-ID rename breaks them today.
- **Functions:** `min max avg abs round clamp valid default isday dewpoint rh_at`. `formulaDewPoint()` duplicates `derived.h dewPointC()`. `derived.h` already has `vpdKpa`, `windChillC`, `heatIndexC`, `feelsLikeC`, `cloudBaseM` — not reachable from formulas. **Absolute humidity exists nowhere.**
- **4c-1 station resolution already treats E2 entries as pool-only** (`sources.cpp` bind: `hi == 0xE2000000` → `BK_VALUE` under the natural key `temp` / `hum` / `press` / `lux`); wind / rain / UV from an E2 entry give nothing already (D3). **Auto** still finds a computed sensor through `gRfSensors` (★ order, `radioHas()`).
- Consumers that see a computed sensor only because it sits in `gRfSensors`: alarms `AS_RF` (`alarms_run.cpp rfValue()`), custom series with a fixed field (`series.cpp sensorOf()`), HA per-sensor devices (`ha_rf.cpp`), MQTT `<prefix>/rf/<id>` and the JSON `rfSensors[]` (`json_payload.cpp`), `/metrics` and Influx per-sensor rows, Loxone `rf<n>_…`, OLED wireless screens, the status page box *Computed sensors* (`web_api.cpp` `compsensors`).
- `VpQuantity` has no wind speed, length, absolute humidity or VPD; `VpQuantityInfo::isTemp` is the only unit conversion a pool value gets (pressure and speed are never converted); `poolLookup()` returns `PK_PLAIN` for every non-board value, so `{comp.temp}` loses its °F conversion once it comes from the pool.
- Settings backup = the form fields (`cs<n>on`, `cs<n>_<field>`); restore goes through the settings POST (`applyCompForm()`).

**Decisions**

| # | Decision | Reason |
|---|---|---|
| C1 | **Groups and values.** Up to `COMP_GROUPS = 8` groups, IDs `compSensorId(j)` = E2000001…E2000008 (j = group index, fixed for the life of the group; a new group takes the lowest free j). The group's custom ID, display name and indoor flag live in its `gLogicalSensors` entry as today (edited in the sensor list); the computed store keeps only `on` per group. Up to `COMP_VALUES = 40` values in all, at most `VP_PER_OWNER` (32) per group. | The sensor table already is the place for IDs and names. 40 ≥ 4.0.x's maximum 4 × 9 = 36, so the migration never drops a formula. |
| C2 | **A value** = `group`, `key`, `formula`, `quantity` (`VpQuantity`), `kind` (new `ValueKind`: measurement / counter / direction / wind speed, `value_meta.h`; stored now, used by 4e). Key: 1–23 characters `a-z 0-9 _`, starting with a letter, unique in its group, `vpMakeKey(key) == key`. The keys of the fixed fields (`temp`, `hum` …) are allowed and mean the same as for a radio sensor (station sensor form reads them, D8). | One value per formula, metadata attached; the kind costs one byte now and saves a format change in 4e. |
| C3 | **Quantity and kind belong to the definition**, not to `gValueMeta`: `vmDefaultQuantity()` returns the computed value's quantity for an E2 owner. `gValueMeta` holds only the **out flag** of computed values (Values table, as for every value). The Values table shows the quantity of an E2 value as text with a link to its row in *Computed values* (no second editor on the same form). | A computed value's meaning is part of its definition, as a decoder brings a radio value's; one editor per field avoids two inputs for one setting in one POST; `VM_MAX` (64, internal RAM) is not eaten by 40 computed values. |
| C4 | **Results only in the pool**, nothing in `gRfSensors` any more: per value `vpPut(compSensorId(g), key, v, now)`; a formula without a value now writes **"no value"** through a new pool writer `vpPutNone(owner, key, now)` (slot and key stay, `has = false`, so a station source / output behind it delivers nothing instead of an old value — as `staleMask` did). `RF_PROTO_COMPUTED` and its special cases go (number 35 stays reserved); `compSlotOfId()` stays (E2 range refused for radio frames). `rfTableOn()` no longer includes `compOn()`. On a save that changes a group's keys: `vpResetOwner(group)` (old keys vanish, new ones arrive with the next cycle). | The concept (every value an ordinary value) and the end of the pseudo-sensor pattern; readers already check `VpSample::has`. |
| C5 | **Evaluation order: by dependency, not by number.** At load and at every save `compOrder()` (pure) parses each formula once with a collecting lookup (every `if` branch is parsed, so every name counts), builds the graph of computed-value references and sorts it topologically (Kahn, 40 nodes). A cycle (also a value naming itself) **refuses the save** with the cycle spelt out: `gh.a → gh.b → gh.a`. `compCycle()` evaluates in that order, so a value always sees the new results of the values it uses within the same cycle. The order (`uint8_t order[COMP_VALUES]`) is kept in RAM, not stored. | The user never has to order formulas or groups; loops are found where they are made. |
| C6 | **Names in formulas:** every value of every sensor (`<custom ID>.<key>[.age]`, the older `_` / `rf…` forms while they exist), computed values of any group (C5 orders them), `sunalt`, `hour`. **Still no main values / `station.*`** (a computed value may feed a station value: loop across the station). `poolLookup()` treats a key the group defines as *known* (`compDefinesKey(owner, key)`), so a formula naming a value that has no result yet (or is just being added) is not an error. | Same rule set as today minus the numbering; a computed value is found exactly like a network sensor's. |
| C7 | **Stored as typed, rewritten on rename.** Formulas keep the custom-ID spelling the user sees. New pure `formulaRewriteNames(src, map, ctx, out, len)` walks the tokens (names only — keywords, functions, numbers untouched) and replaces each name the callback maps. Used by: (a) the migration (`_` / `rf…` forms → `<custom ID>.<key>`), (b) a **custom-ID rename** of any entry (all computed formulas), (c) a **key rename** of a computed value (all computed formulas). A result over `FORMULA_MAX_LEN` keeps the old text and is reported. | Formulas stay readable in the page and the backup; the rename problem of the open list is solved for formulas (placeholders already store internal IDs). |
| C8 | **A key rename follows the structured references** in one helper `valueKeyRenamed(internalId, old, new)`: computed formulas (C7), the `gValueMeta` entry, station references `@L….old`, series pool keys, alarm values (C10). Free texts (custom uploads, alarm messages, OLED screens) are not rewritten; the save note lists the old name. | A rename must not silently cut a chart or an alarm; free texts are the user's prose. |
| C9 | **Locking: the computed store is guarded by `LsGuard`** (its own `std::mutex` goes). Writers are the web task (save, restore) and the boot load; `compCycle()` (loop task) copies one value (≈230 bytes) under the guard, releases it, evaluates (the lookups take the guard themselves, recursive), then writes the pool (pool mutex, never under the guard). `vmDefaultQuantity()` reads the store under the guard it already holds. The last result code per value (`lastErr[COMP_VALUES]`, status page) is a byte array written only by the loop task. | The definitions belong to the sensor table; one lock, no nesting with a second one (rule of `lsensors.h`). |
| C10 | **Alarms on any value:** new source `AS_VALUE` (internal ID + key, read through `vrdRead()`; kind for units from the quantity). `AlarmRule` gains `valueKey[VP_KEY_LEN]`; blob magic `ALR3` (`alarmsDecode()` keeps reading `ALR2`). The value select is the grouped one below. | Required ("alarms" on computed values), and the migration needs a target for `AS_RF` rules on computed sensors. |
| C11 | **New formula functions**, all through `derived.h` (one definition with the station's derived values; `formulaDewPoint()` goes, `formula.cpp` links `derived.cpp`): `dewpoint(t, rh)` (exists), `rh_at(rh, t_measured, t_target)` (exists), **`feelslike(t, rh, wind)`** (`feelsLikeC`; `rh` / `wind` without a value = that part does not apply, exactly as the station's feels-like; no `t` = no value), **`heatindex(t, rh)`**, **`windchill(t, wind)`**, **`cloudbase(t, rh)`** (m above the station, `cloudBaseM(t, dewPointC(t, rh))`), **`abshum(t, rh)`** (g/m³, new `absHumidityGm3()` in `derived.*`: 216.7 · e / (273.15 + t), e = 6.112 hPa · exp(17.62 t / (243.12 + t)) · rh / 100), **`vpd(t, rh)`** (kPa, `vpdKpa`). Units metric (°C, %, m/s). | The derived weather values the maintainer named, with the same numbers the station shows. |
| C12 | **New quantities**, appended to `VpQuantity` (stored indices stay): `wind_speed` (m/s, step 0.1, 1 decimal, HA `wind_speed`), `distance` (m, step 1, 0 decimals, HA `distance`), `absolute_humidity` (g/m³, step 0.01, 1 decimal, HA class only if HA has one — check, else none), `vpd` (kPa, step 0.01, 2 decimals, HA `pressure`). `VpQuantityInfo::isTemp` becomes `PhKind kind` (`PK_TEMP`, `PK_PRESS`, `PK_SPEED`, else `PK_PLAIN`; `isTemp` callers use `kind == PK_TEMP`); `poolLookup()` returns the quantity's kind, so every pool value is converted like the station's. `vrdFixedQuantity()`: `wind` / `gust` → `wind_speed`. One `SF_P_*` series field per new quantity (the static_assert). Rain, UV, direction stay *number* until 4e. | The templates need them; imperial units hang on the quantity (open list) and `{comp.temp}` keeps its °F. |
| C13 | **Default out flag off** for new computed values (as for every value); the migration sets it **on** for the migrated ones (they reached MQTT / HA / Influx / `/metrics` as a ★ sensor before). | Uniform rule "nothing is sent until selected"; no output lost by the upgrade. |
| C14 | **Save is atomic per section:** any error in *Computed values* (bad key, duplicate key, formula error, cycle, unknown group, quantity / kind unknown, per-group limit) refuses the whole section and lists every error; the rest of the settings form is saved. | Rows depend on each other (names, renames, order); a half-taken list is worse than none. |

**Storage** (`computed.h`, pure):

```
constexpr int COMP_GROUPS = 8, COMP_VALUES = 40;
struct CompValue {                      // 228 bytes
    uint8_t group = 0xFF;               // 0xFF = free row
    uint8_t quantity = VQ_NUMBER;       // VpQuantity
    uint8_t kind = 0;                   // ValueKind (measurement)
    char    key[VP_KEY_LEN] = "";       // 24
    char    f[FORMULA_MAX_LEN + 1] = "";
};
struct CompSettings {
    uint8_t   on[COMP_GROUPS] = {};     // a group exists when its gLogicalSensors entry exists
    CompValue v[COMP_VALUES];           // used rows packed at the front, sorted by group, then page position
};                                      // ≈ 9.1 KB, PSRAM (bigAlloc), as today
```

- NVS blob **`compvals`** (new key; `STORED_COMPUTED_VALUES_VERSION = 1`, new `SF_COMPUTED_VALUES` format id): `[version][on bitmask: 1 byte][rows n]` then per row `group quantity kind keyLen key formulaLen formula`. Max 3 + 40 × 228 = 9 123 bytes (< `STORED_BLOB_READ_MAX` 32 KB, static_assert); typical a few hundred bytes. `compPack()` / `compFromPayload()` refuse rows with an invalid key, a group ≥ `COMP_GROUPS` or lengths beyond the limits (whole blob = damaged → defaults, as today).
- The old key `compsens` is read only by the migration and removed after the conversion.
- RAM besides: `order[40]`, `lastErr[40]` (80 bytes internal), no per-cycle allocation beyond one `CompValue` copy (heap, as `compCycle()` does today with a slot).

**Formula resolution and evaluation**

- `compCycle()` (unchanged place in `main.cpp`, before `srcUpdateCycle()`): for each index in `order`: skip rows of a group that is off or has no table entry; copy the row under `LsGuard`; `formulaEval()` with `unknownIsMissing = true`; `vpPut` / `vpPutNone`; `lastErr[i]` = the result code. Wind / rain from a computed value get **no packet hook** (no `srcRfPacket()`): they are plain values until 4e (station wind / rain / UV take no single value, D3).
- Freshness: computed values are rewritten every cycle; their owner's window is the default `SRC_RF_FRESH_MS` (`vrdOwnerFreshMs()` / `netValueFreshMs()` for E2: check both give the same).
- `compCheck(const CompSettings& candidate, int row, const char* formula, const char* extraNames)` for the page: the candidate list's names are known (value: the current pool value or none), plus `extraNames` (comma-separated `customId.key` of rows only on the page so far, sent by the live check). `POST /api/computed/check` takes `f`, `names` (instead of `slot`); `docs/api/openapi.yaml` follows.
- `compOrder(const CompSettings&, const LogicalSensorTable&, uint8_t order[], char* why, size_t whyLen)` → false = cycle, `why` = the cycle in custom-ID names.

**UI: Settings → Sensors → *Computed values*** (replaces *Computed sensors*, anchor `compsens` kept)

- One block per group: header `name (customId)` with the group's *on* tick and a *Delete computed sensor* button (removes the table entry, its rows, its meta and pool values, after a confirm that lists who still uses its values: formulas, station references, series, alarms). Under it a table of its values: **key** · **formula** (the live result below it, as today) · **quantity** select · **kind** select · ↑↓ (page order only, no effect on evaluation) · ✕.
- **+ Add computed sensor** shows a free group block with a **custom ID** field (`cg<j>id`, checked with `lsCustomIdCheck()`, taken only when the entry does not exist yet — a restore brings the entry with the ★ table) and an optional display name.
- **+ Value** in a group opens the **template chooser** inline: a select *What* — *Dew point*, *Feels like*, *Cloud base*, *Absolute humidity*, *VPD*, *Humidity at another temperature*, *Free formula* — and, for the normal case, **one sensor select** listing the sensors that deliver every input the template needs (by quantity: temperature + humidity, plus wind speed for *Feels like*). Picking a sensor fills key, quantity, kind and formula at once: *Dew point* + `gh` → key `dew`, temperature, `dewpoint(gh.temp, gh.hum)`. **Inputs…** unfolds one select per named input (t, rh, wind; *rh_at*: rh, t measured, t target), each grouped by sensor and filtered by quantity, for mixing sensors. The formula stays editable afterwards; the template is not stored (the formula is the truth).
- **Templates table** `COMP_TEMPLATES[]` (pure, `computed.cpp`): id, i18n label, key, quantity, kind, inputs (name + quantity), formula pattern (`dewpoint({t}, {rh})`); emitted into the page as JSON; host test: every pattern with sample names parses (`FE_OK`) and fits 200 characters with two 16 + 1 + 23-character names.
- **Hint, not a block — template:** when the chosen `t` and `rh` come from **different sensors** and the humidity's sensor is not a computed group, the chooser shows: *Humidity from keller, temperature from garten: relative humidity belongs to the temperature it was measured at.* If the humidity's sensor also has a temperature value: a button *Use rh_at* replaces `{rh}` by `rh_at(keller.hum, keller.temp, garten.temp)` in the formula. Pure client-side (the data blob has each value's sensor).
- **Hint — *Values* tab, station values:** below the humidity row when `srcPick(SV_TEMP)` and `srcPick(SV_HUM)` both resolve and their entries differ, and the humidity's owner is not a computed group: *Temperature from garten, humidity from keller — dew point, QFF and feels-like combine them.* Plus, when keller has a temperature value, a link *Create keller humidity at garten's temperature* → `#compsens` with the *Humidity at another temperature* template prefilled (URL hash `tpl=rh_at&rh=keller.hum&tm=keller.temp&tt=garten.temp`). Pure decision `svHumMismatch(tempPick, humPick, table)` in `station_ref.cpp`, host-tested.
- **Mapping selects (clarity), one helper for all:** `valueSelect(html, name, selected, quantityMask, opts)` renders *Auto* / *Off* where the place allows them, then **one optgroup per sensor** in table order (`name (customId) · kind`), its values **filtered by quantity**, option text `garten.temp · 7.4 °C` (current value; "—" when none). Used by the station-value selects (replaces 4c-1's flat *Values* optgroup), the alarm value select (C10); the template input selects are built in the page from the same data, emitted once as JSON `VALS = [{id, iid, name, kind, values: [{k, q, now}]}]` (≈ 40 bytes a value). The resolved value after each station select stays (4c-1).
- **Form fields:** `cg<j>on`, `cg<j>id` (new group), `cg<j>del`; rows `cv<i>g` (group), `cv<i>k`, `cv<i>f`, `cv<i>q` (quantity key), `cv<i>t` (kind key), `cv<i>p` (position on the page, set by the page script; missing = i). 40 rows rendered, free ones hidden (pattern of today's free slots); the POST packs the used rows sorted by (group, `p`).
- **Status page:** the box *Computed sensors* lists per group `name (customId)` and per value `vpd 1.24 kPa` or its error / *no value* (from `lastErr` and the pool); shown when any group is on.

**Affected places**

| Place | What happens |
|---|---|
| `src/computed.{h,cpp}` | Rewritten: C1 / C2 / storage, `compPack` / `compFromPayload`, `compKeyCheck`, `compOrder` (C5), `COMP_TEMPLATES`, `compEvalValue`. |
| `src/computed_run.cpp` | Store under `LsGuard` (C9), `compCycle` into the pool (C4), `compCheck` (new signature), `compDefinesKey`, `compValueQuantity` (for `vmDefaultQuantity`, weak default `false` like `compOn` in `rf_sensors_data.cpp`), `lastErr`. `apply()`, `rfBitOf()`, `radioOf()` and the slot rule go. |
| `src/formula.{h,cpp}` | C11 functions; `formulaRewriteNames` (C7); the dew point through `derived.h`. |
| `src/derived.{h,cpp}` | `absHumidityGm3()`. |
| `src/value_pool.{h,cpp}` | Four quantities (C12), `PhKind kind` instead of `isTemp`, `vpPutNone()`. |
| `src/value_meta.*`, `src/value_read.cpp` | `ValueKind` enum; `vmDefaultQuantity()` for E2 (C3); `vrdFixedQuantity` wind / gust. |
| `src/series_def.*`, `series.cpp`, `history.cpp`, `json_payload.cpp`, `series_store.cpp` | `SF_P_*` for the new quantities; `isTemp` → `kind == PK_TEMP`. |
| `src/ph_live.cpp` | `poolLookup()`: known also by `compDefinesKey()`; kind from the quantity (C12). Placeholders `{gh.vpd}` / stored `{@L…_temp}` of computed groups resolve through the pool (fixed-field path finds no `gRfSensors` entry). |
| `src/sources.cpp`, `station_ref.cpp` | Station sensor form / single value on an E2 entry: unchanged (already the pool). **Auto no longer picks a computed group** (it is not in `gRfSensors`; consistent with D5 "Auto never picks a pool value"). `svHumMismatch()`. `svRefCheck()` single-value quantity check sees computed quantities through `vmQuantity()`. |
| `src/alarms.*`, `alarms_run.cpp`, alarm settings in `web_api.cpp` | C10. |
| `src/rf_sensors.h`, `rf_sensors_data.cpp`, `rf_sensors.cpp` | `RF_PROTO_COMPUTED` paths removed (stale special case, `rfNoRadio`, proto name), `rfTableOn()` without `compOn()`, `idAccepted()` keeps refusing E2. |
| `src/ha_rf.cpp` | Computed groups are not HA per-sensor devices any more: E2 entries are left out of the announced set, so the stored `harfids` logic clears their old retained configs once. Their values reach HA through `value_ha` (out flag, C13). |
| `src/json_payload.cpp`, `api_info.cpp`, MQTT `<prefix>/rf/<id>`, `/metrics`, Influx, Loxone, OLED wireless screens | Computed groups disappear from the per-radio-sensor lists (`rfSensors[]`, `rf/<id>` topics, per-sensor metrics / Influx rows, `rf<n>_…` lines, OLED sensor pages); their values appear in the free outputs (MQTT `values`, HA, Influx, `/metrics` `uwn_value`) by the out flag. **API change → release note.** Custom OLED screens and texts use placeholders: unchanged. |
| `src/web_api.cpp` | *Computed values* editor + templates + `applyCompForm()` rewrite (C14) + live check; status box; *Values* tab: station-value selects through `valueSelect()`, humidity hint, E2 rows show quantity read-only; sensor list kind text for E2 unchanged (`compSlotOfId`); placeholder box: `sunalt` / `hour` through the new `compCheck`. (Leave the uncommitted change in this file alone until it is committed.) |
| `src/config.cpp`, `storage_layout.h`, `main.cpp` | `compvals` load / save; `SF_COMPUTED_VALUES`; boot order: `lsLoad` → `compSettingsLoad` → `compOrder`; migration call (below). |
| Custom IDs | A rename in the sensor list runs C7 (b) over the computed formulas; the save note names formulas that did not fit. |
| Virtual sensors | Their value names resolve through the pool like placeholders: a field `gh_temp` / `gh.temp` keeps working. `VS_SRC_LEN = 16` stays the limit (4c-2 turns them into references); no rename rewrite here (4c-2). |
| Extra values | Nothing (computed sensors never had soil / leaf / PM fields). |
| Settings backup | Fields `cg*` / `cv*`; a file with `cs<n>…` fields (4.0.x v2 and ivo v3 alike) converted by `cmBackupComputed()` before the POST (presence of the old fields, no version bump: v3 is unreleased). The ★ table (with the E2 entries) is restored first. |
| i18n | New: section and button texts, template labels, input labels (t / rh / wind / measured at / target), quantity names of C12, kind names, hints, errors (key invalid / duplicate, cycle, group full, *loop: …*), alarm *value* source. Removed: *Computed sensor n*, the field-based hints. |
| Docs | `docs/settings.md` *Computed sensors* → *Computed values* (fields, limits, templates, order rule), `docs/design/formula-language.md` (functions, order by dependency, rename), `docs/alarms.md` (value source), `docs/api/openapi.yaml` (check endpoint, `rfSensors[]` without E2), `docs/network-sensors.md` link anchor, `CHANGELOG` (ivo section, incl. the API / HA entity change). |

**Migration** (in `src/config_migrate_ivo.cpp` + `config_migrate.h`, with the other conversions of this rework):

- `cmComputed(const CompSettingsV1& old, LogicalSensorTable& t, CompSettings& out, CmComputedReport&)` — pure. Per old slot n with any formula or `on`: group j = n (same E2 ID, so the ★ entry, its internal ID, custom ID and name stay; missing entry and formulas present → `lsAdd(compSensorId(n))`, report line); `on[j]` = old `on`; per non-empty field one row: `temp`→`temp`/temperature/measurement, `hum`→`hum`/humidity, `press`→`press`/pressure, `wind`→`wind`/wind_speed/wind speed, `gust`→`gust`/wind_speed/wind speed, `dir`→`dir`/number/direction, `rain`→`rain`/number/counter, `uv`→`uv`/number, `lux`→`lux`/illuminance. Keys equal the old field keys, so every stored placeholder `{@L…_temp}` and name `gh.temp` keeps its meaning.
- Formula names rewritten to `<custom ID>.<key>` with `formulaRewriteNames()` (`gh_temp`, `rf3_temp`, `rf17000008_temp`, `rfE2000001_temp`, `@L…`-free forms); too long → old text kept + report line (the old forms still resolve while the migration exists).
- Out flags: `vmSet(…, out = 1)` for every migrated row (C13).
- **Alarms** `AS_RF` on a computed group's internal ID: `AF_TEMP / HUM / WIND / GUST / UV / LUX` → `AS_VALUE` with key `temp hum wind gust uv lux`; `AF_SILENT_MIN` / `AF_BATTERY_LOW` / others → rule switched off + report line.
- **Series** with a fixed field on a computed group: `SF_TEMP / HUM / PRESS / LUX …` → `SF_P_<quantity>` + key; the history ring is kept where the scales are equal (host test asserts `SERIES_FIELDS[old].step == VP_QUANTITIES[q].step` for each mapped pair; a pair that differs is listed as "history restarts" in the report).
- **Station references** pointing at a computed group for wind / rain / UV: left as they are (they deliver nothing since 4c-1 already) + report line suggesting *Auto*.
- Runs **once at boot after `lsLoad()`** and before the first `compCycle()`: `compvals` missing and `compsens` present → convert, write `compvals`, the changed ★ table, `vmeta`, alarms, series; remove `compsens`; log the report (serial + status note until the next save). ivo dev builds still store `compsens`, so the same path covers them.
- Backup: `cmBackupComputed(JsonObject set)` turns `cs<n>on` / `cs<n>_<field>` into `cg<n>on` / `cv<i>*` with the same mapping (names rewritten against the restored table).

**Tests**

- `firmware_formula.cpp`: each new function against `derived.h` numbers (incl. `abshum(20, 50) ≈ 8.62`, `vpd(25, 50) ≈ 1.58`), no-value rules (`feelslike(t, NaN, NaN) = t` when neither applies, `feelslike(NaN, …)` none), wrong argument counts; `formulaRewriteNames`: dotted / `_` / `rf…` names, keywords and function names untouched, numbers (`1.5`, `.5`) untouched, `-` custom IDs, result too long → false. Registration: `formula` and `computed` link `src/derived.cpp`.
- `firmware_derived.cpp`: `absHumidityGm3` reference points (0 °C / 100 % ≈ 4.85, 20 / 50 ≈ 8.62, 30 / 80 ≈ 24.2 g/m³).
- `firmware_computed.cpp` (rewritten): pack / unpack round trip, damaged / cut / trailing bytes, invalid key / group refused; `compKeyCheck`; `compOrder`: chain inside a group, across groups (higher j used by lower j), diamond, self loop, 2- and 3-cycles with the spelt-out names, dependency through an untaken `if` branch; templates (above).
- New `firmware_computedrun.cpp` (host runtime): `compCycle` writes the pool in dependency order within one cycle, failed formula → `has = false` immediately, group off → no writes, key change → `vpResetOwner`, `poolLookup` knows a defined key before its first result, station single value / sensor form on an E2 entry (`temp`) resolves, Auto skips computed groups, `vmDefaultQuantity` for E2, alarm `AS_VALUE` on a computed value, `vpPutNone` keeps the key listed by `vrdKeys`.
- `firmware_valuepool.cpp`: `vpPutNone`; quantities table (keys unique, `PhKind`). `firmware_seriesdef.cpp`: one `SF_P_*` per quantity, steps match.
- `firmware_alarms.cpp`: `AS_VALUE` evaluation, `ALR3` encode / decode, `ALR2` decode.
- `firmware_configmigrate.cpp`: every field mapping, `on` without formulas, missing ★ entry, formula rewrite incl. cross-slot names and too long, out flags, alarms (each `AF_*` class), series (equal / differing step), station wind ref note. `firmware_backup.cpp`: `cs*` → `cg*` / `cv*`.
- `firmware_stationref.cpp`: `svHumMismatch` (same sensor, different sensors, humidity from a computed group, one side unresolved).
- `firmware_harf.cpp`: an E2 entry is not announced and its stored configs are cleared. `i18n.test.js` / `doc_links.test.js` follow; new C++ tests registered in `test/firmware_runtime.test.js`.

**Cut into commits** (each builds and keeps `node --test test/` green):

1. **Groundwork, pure, no behaviour change except units:** C11 functions + `absHumidityGm3` + `formulaRewriteNames`; C12 quantities, `PhKind` in the quantity table, `poolLookup` kind, `SF_P_*`, `vrdFixedQuantity` wind / gust; `ValueKind`; `vpPutNone`; i18n of quantities / kinds; tests.
2. **Alarms on any value** (C10) with the grouped `valueSelect()` helper (first user); tests, `docs/alarms.md`.
3. **Computed values core:** new store / blob / `compOrder` / `compCycle` into the pool / `LsGuard`; consumers (C4: `RF_PROTO_COMPUTED` removal, `rfTableOn`, `ha_rf` filter, `ph_live` known, `vmDefaultQuantity`); editor UI without templates, POST (C14), live check, status box, Values-tab E2 rows; docs / openapi; tests.
4. **Migration + backup conversion** (must land together with 3 before a node with settings is flashed — flash only after 4).
5. **Templates and hints:** `COMP_TEMPLATES`, the chooser with one-sensor fill and *Inputs…*, the rh_at hint in the chooser, the station humidity hint on the *Values* tab, the station-value selects through `valueSelect()` (grouped, filtered, current value).
6. **Renames:** custom-ID rename rewrites computed formulas (C7 b), key rename through `valueKeyRenamed()` (C8); tests.

**Decisions (maintainer, 2026-12-06; built in step 4g)**

- Q1 Capacity 8 groups / 40 values / 32 per group. Q2 Evaluation by dependency, loops refused at save with the names. Q3 Alarms on any value (`AS_VALUE`, ALR3) in this step.
- Q4 Out flag off for new computed values, on for migrated ones. Q5 HA: groups lose their device, values come back as `val_<internal ID>_<key>` entities (release note). Q6 Auto no longer picks a computed group.
- Q7 **Changed:** `station.*` IS allowed in formulas. Two stages: A = values without `station.*`, then the station values are resolved, then B = values with `station.*` (dependency order within each stage; `compCycle(false)` before `srcUpdateCycle()`, `compCycle(true)` after). A station source pointing at a stage-B value is refused on save (`SVW_LOOP`, also when a stage-B value is saved under a source that already points at it).
- Q8 The section is saved atomically. Q9 Key renames follow structured references, free texts not. Q10 Four new quantities (wind speed, distance, absolute humidity, VPD); rain / UV / direction stay *number*. Q11 Backup version stays 3. Q12 `feelslike` leaves out the part with missing humidity / wind, like the station.
- Q13 **Done:** `vpd(t, rh, t_leaf)` with the optional leaf temperature (derived.h `vpdLeafKpa`). Q14 Station wind / rain from a computed value stays with step 4e (counter kind); the migration notes such references.
- **Station group:** predefined, not deletable `station` group in the Values section, formulas shown read-only (`station.dew = dewpoint(station.temp, station.hum)`); computed by the existing station code with the same numbers; readable as `station.<key>`.
- **No functional loss:** the OLED sensor screens read computed groups' values from the pool; migrated values get the out flag on so MQTT / HA / InfluxDB / metrics show them through the free outputs (tested). **Loxone: computed values** — the old fixed computed output (`rf<slot>_*` of a computed slot) is not rebuilt in 4g; TODO in step 4c-2 (Loxone as a free output).

### Step 4f design

*Design 2026-12-06, decisions on the open questions at the end of this subsection (all accepted).* Goal (concept: Outputs → *Charts: recording and display are two things*): **History is a property of the value** (a tick per value), **the dashboard is an output** with its own list of charts (title + curves of recorded values, colours, at most two axes, order / group). Replaces the custom series (`series*.cpp`, `series_def.*`, `series_store.cpp`) **and** the fixed station sample of the history (`HistorySample`): one recording mechanism for all values, the station values included.

**Findings in today's code**

- `history.cpp` (1558 lines) keeps **three tiers** — fine 288 × 5 min (24 h), hourly 840 × 1 h (35 d), daily 731 local days (2 y) — of a fixed 44-byte `HistorySample` (temperature mean / min / max, humidity and QNH mean / min / max, wind speed / gust / last direction, rain rate / amount, LiPo battery, UV volts / index, DS18B20 × 3 by **bus position**, cycle count, `validMask`) plus, per custom series slot, a parallel `int16_t` ring (`Tier::ser[i][at]`, same index as the sample ring; 3.6 KB per series for all three tiers). All in PSRAM (`bigAlloc`), under one FreeRTOS `historyMutex`. Fed once per base cycle by `pushHistorySample(seriesNowValues(), seriesNowOk())` (`main.cpp`) from the globals (`gSrc`, `windSpeedMs`, `rainMM`, `batteryVolt`, `gIo`, `bus1Temps`) and `seriesCycle()`'s values. Daily tier fed from finished hours; open hour / day rebuilt after a restart (`primeHour()` / `primeDaily()`, weighted by `cycles`).
- **Consumers besides the dashboard:** `historyPressureAgo()` (pressure tendency, `derived_now.cpp`, `wx_upload.cpp`), `historyTempAgo()` (1-h trend, `sources.cpp` temperature 12 h ago), `historyRainSum()` (rain 1 h / 24 h for `derived_now.cpp` and the weather uploads), `historyExtreme()` (records rebuild after a removal, `records_store.cpp`), `historyRemove()` by `HistoryGroup` (`/api/history/remove`), `/api/info` `history.tiers / ranges`.
- **Persistence** (`history_store.cpp`): own NVS partition `history` (1.5 MB), one blob per tier (`fine` / `coarse` / `daily`, version 4: header + samples + series section keyed by `seriesKey()`), saved every 30 min when the tier's generation moved, before planned restarts and after a removal; restored after the clock sync, older versions through the `storageMigrateBlob(SF_HISTORY_TIER, …)` hook. Max live 201 kB, wear ≈ 2.4 page erases a day with 32 series. The **history backup** file (`history_backup.h`) carries the same tier blobs as sections.
- **Custom series:** 32 slots `SeriesDef` (name, ★ internal ID / board, `SeriesField`, pool key for `SF_P_<quantity>`, aggregation override mean / sum / min / max), NVS string `series`; `seriesCycle()` reads each value (fixed fields of `gRfSensors`, board globals, pool), lightning strikes as the increase of an 8-bit counter. They also feed `/api/data` `series[]`, MQTT data, HA `series_<n>` entities, InfluxDB / `/metrics` series fields and the placeholder `{series_<n>}`. The 4g migration (`cmComputedSeries`) already turns computed-sensor series into `SF_P_*`.
- Values the series can record that are **not in the pool yet:** radio lightning strikes / distance, conductivity (EC), radio battery voltage, supercap voltage; the board's LiPo voltage and the UV input's voltage / index (no board entry publishes them; 4c-1 D6 deferred the PCB entries' values).
- **Dashboard** (`include/chart_page.h`): fixed `CARDS` (hero temperature + tiles with sparklines) and fixed `CHARTS` (temperature + client-side dew point, humidity, pressure, wind speed + gust, rain rate, rain amount as bars, battery, UV voltage, UV index, DS18B20 × 3) reading the flat arrays of `/api/history`; one extra chart per custom series (`syncSeriesCharts`, colour by slot); compass rose from direction / speed; comparison with the previous period; min / max band; mark-and-remove dialog per chart; CSV export; sensor page `#sensor=` (charts of the groups the sensor feeds + its series). Records table from `/api/records` (station only).
- `VP_QUANTITIES[].step` is the series' ring step today: `number` 0.01 (overflows at 327.67), `power` 0.1 W (3.2 kW), `precipitation` 0.1 mm (a 0.254 mm tip stored as 0.3: +18 %); none of the 4g quantities fits a wind direction (0–360°) at 0.01.

**Decisions**

| # | Decision | Reason |
|---|---|---|
| H1 | **One mechanism.** A tier = a **spine** (per entry: window end `uint32`, cycles `uint16`; 6 bytes) + **columns** (one value per entry, same index). Every recorded value — the station's too — is 1 or 3 columns. `HistorySample`, `validMask`, `HistoryGroup`, `SeriesDef` and the series rings go. | The concept (history belongs to the value) without a second path for the station; the spine is exactly what the series rings already share today. |
| H2 | **Tiers, windows, alignment, open buckets, daily-from-hourly, `primeHour` / `primeDaily`, downsampling to `HISTORY_MAX_POINTS`, gaps as entries: unchanged.** Only what a window holds changes. | Proven behaviour (DST days, restarts, clock sync); the sliding views of 4e read the fine / hourly tier. |
| H3 | **A recorded value** = reference + aggregation + band flag, stored in `HistCfg` (new `src/hist_cfg.{h,cpp}`, pure). Reference: `station.<key>` or `@<internal ID>.<key>` (the value-reference single-value form, `value_ref.h`; no view). Rename of a custom ID: nothing to do (internal ID). | One identity for config, rings, flash blob, API and dashboard; rename-safe. |
| H4 | **Aggregation by kind** (what 4f needs now; the user-set kind of network values comes with 4e): *measurement* → mean (override min / max / sum allowed), optional **band** = two more columns min / max (measurement + mean only); *wind speed* → mean, the keys `gust` / `gust_10m` → max; *direction* → **vector mean** (Σ sin, Σ cos in the open bucket, weighted like a mean; stored 0.1°); *counter* → **sum of increases** per bucket (the sampler gives the increase since the previous sample: a decrease counts as a reset — increase = the new value — or, for a value with a wrap modulus, `new + wrap − old`; first sample after start = baseline, nothing counted). Kind of a value: computed → its definition (C2); station → a new `kind` column in `COMP_STATION`; ★ fixed keys → new `vrdFixedKind()` (dir → direction, wind / gust → wind speed, rain / strikes → counter, strikes wrap 256); everything else measurement. Default aggregation per value: `histDefaultAgg(kind, key)` (gust → max, `lightning_km` → min, counter → sum, else mean). | Mean of a rain total or of 350° / 10° is wrong; the four kinds are what the concept defines, the minimum is implemented now and 4e only adds the user's choice for network values. |
| H5 | **Column encoding from the quantity table:** new fields in `VpQuantityInfo`: `hstep` (history step; **0 = float32**) and `zeroBase` (chart axis starts at 0). `int16 × hstep` for every quantity except `number` and `power` (float32, 4 bytes); `precipitation` hstep **0.01** (327 mm per bucket, clamped; display stays 1 decimal); direction kind always 0.1° int16 whatever the quantity. Gap = `INT16_MIN` / NaN. **Changing a recorded value's quantity rescales its columns in place** (decode old, encode new, clamp); changing its aggregation restarts it (cleared); band on → two empty columns, band off → freed. | Fixes the overflow / rounding of today's series scales; a quantity correction must not cost the history. |
| H6 | **Cost and limits:** int16 column 3.6 KB (1859 entries × 2), float32 7.3 KB, band × 3; spine 11 KB. Limits **`HIST_VALUES_MAX = 64` recorded values and `HIST_BUDGET = 256 KB` of columns** (PSRAM), whichever comes first; without a running PSRAM 96 KB (station defaults + about 3 more, as `seriesLimit()` = 4 today). The station defaults (H8) cost ≈ 78 KB, so ≈ 48 int16 values remain. The Values tab shows the cost per row and *History: 142 of 256 KB · 21 of 64 values*; a save over the limit refuses the newly ticked values (listed), keeps the rest. | Today's 80 + 116 KB, a bit more room than 32 series; flash and wear below stay safe. |
| H7 | **Sampler `histCycle()`** (loop task, replaces `seriesCycle()` and `mergeIntoBucket()`; same place in `main.cpp`): builds `float v[]` / `bool ok[]` per column in config order — station keys through `phStationLookup()` on the cycle's `PhLive` (metric values; `station.rain` = the cycle's `rainMM` as an increase), other values through `vrdRead(owner, key)` (freshness included), counter increases from the sampler's own `last[]` — then `pushHistorySample(v, ok)`. The reference → owner (`sourceId`) / key / kind / encoding list is the sampler's own array, rebuilt when `histCfgGen`, `LogicalSensorTable::gen` or `vpGeneration()` changes (copy under `LsGuard`, never inside `historyMutex`). | One read path for every value (the D7 reader); no lookups by text per cycle (open list: *Lookups*). |
| H8 | **Station history = recorded station values.** Default set (`mdHistory()` in `mapping_defaults`, host-tested): **locked on** (tick shown checked and disabled, reason in the title: trends, rain sums, records, dashboard): `station.temp` (band), `station.hum` (band), `station.qnh` (band), `station.wind`, `station.gust` (max), `station.dir` (vector mean), `station.rain` (counter, new `COMP_STATION` key: precipitation, kind counter), `station.rain_rate`. **On by default, free:** `station.dew`, `station.uv`, `battery.volt` (when the LiPo input is on), `uvinput.volt` (when the UV input is active), `ds1.temp`…`ds3.temp` (bound probes). | Same charts and consumers as today; the dew point becomes a recorded value instead of a dashboard computation (no magic, D: *No magic*). |
| H9 | **New pool values** so that everything today's history / series record is a value: fixed keys appended to `VRD_FIXED_KEYS` — `strikes` (counter, wrap 256), `lightning_km` (number, agg min; 0 = none detected is not published), `ec` (number, µS/cm), `battv` (voltage, radio battery), `supercap` (voltage) — published by `publishFixed()`; PCB entry **`battery`** (`BT_PCB_BATTERY` appended, 22 ≤ `LS_BOARD_MAX` 24, custom ID `battery`, listed when `lipoEn`) publishes `volt`; **`uvinput`** publishes `volt` and, when calibrated, `uv`. Out flags default off (D14 rule). | Migration targets for every `SeriesField` and every column of the old sample. |
| H10 | **Consumers on references:** `historyAgo(ref, ageSec, v)` replaces `historyPressureAgo` / `historyTempAgo` (callers pass `station.qnh` / `station.temp`); `historySum(ref, windowSec)` replaces `historyRainSum` (`station.rain`; 4e's `.1h` / `.24h` use it for any counter); `historyExtreme(ref, wantMax, …)` uses the band columns (gust: max column); `historyRemove(ref, from, to)` removes all columns of a value (rebuild of coarser tiers from finer ones as today, per column). Records' rebuild maps `RQ_*` → `station.temp / hum / qnh / gust / rain_rate`. `station.rain` stays **not removable** (rain statistics live elsewhere, as today). The cached column index per consumer reference is looked up once per `histCfgGen`. | Same functions, one generic implementation. |
| H11 | **Records stay station-only** (`records.*` unchanged except the rebuild mapping). *Superseded 2026-12-11 (maintainer decision 9, 4.1.0): records per value by a tick in the value list (`records.h` RecStore, up to 32 values, the station's five locked on, `v1` migrated).* Per-value extremes come as views in 4e (`.min_today`, `.max24h` — the latter from the rings). | Records have periods, a store and a table of their own; duplicating them per value is 4e's views. |
| H12 | **Persistence, tier blob version 5:** `"UWH" 5`, `u16 count`, `u16 bucketMin`, `u32 savedEpoch`, `u8 nCols`; spine `count × (u32 end epoch, u16 cycles)`; per column `u8 refLen, ref, u8 part (0 value, 1 min, 2 max), u8 agg, u8 enc (0 int16, 1 float32), f32 step`, then `count` entries. **Import takes a column whose ref + part + agg match** a configured column and **rescales** when step / encoding differ; anything else is dropped (that value's history restarts). Save rule, partition, reserve, 30-min cadence, `historySaveSoon()`, newer-version guard: unchanged. Max blob sizes from the budget: fine ≈ 41 KB, hourly ≈ 120 KB, daily ≈ 105 KB; wear ≈ 48 × 41 + 24 × 120 + 105 kB ≈ 5 MB a day over 1.5 MB = ≈ 3.3 erases per page and day (≈ 80 years at 100 k cycles); live ≤ 267 kB + one rewrite copy. History backup: same sections (now v5 blobs), `HB_VERSION` unchanged. | Self-describing columns survive renames of keys (H13), quantity changes and config edits between save and restore. |
| H13 | **Life cycle:** key rename (`valueKeyRenamed()`, C8) renames the ref in `HistCfg`, in the dashboard config and in the RAM column ids (history follows); sensor deleted → its recorded values and curves pruned at the save (`hcPrune` / `dashPrune`, like `vmPrune`), rings freed, the flash blob drops them at the next save; a value that stops arriving keeps recording gaps (config untouched). *Delete the chart history* (Settings → System) clears all columns, not the config. | A rename must not cut a chart; a deleted sensor must not hold 3.6 KB. |
| H14 | **`/api/history` new format** (`apiVersion` + 1, release note): `range`, `res`, `bucketSec`, `nowEpoch`, `ageSec[]` as today, then `values: [{ref, name (custom-ID form), sensor (internal ID; absent for station), quantity, unit, decimals, kind, agg, zero, v[], min[], max[] (band only)}]`, in config order, units converted by the quantity's `PhKind` as `/api/data`. Optional `v=<ref>,<ref>…` (refs or names) selects values. Built under `historyMutex` into a compact float snapshot (selected columns × points, downsampled; ≤ ≈ 115 KB PSRAM worst case), mutex released, then written as text through `ChunkedPrint` (no `JsonDocument` per number). **`format=1`** returns today's flat station fields (`temp`, `tempMin` … `ds18b20_2`, units) from the station / board columns, without `series[]`, **while the migration exists** (external dashboards, e.g. the separate public dashboard project, move in that time). | Columns are open-ended, a flat name list is not; the snapshot keeps the mutex short and memory bounded. |
| H15 | **Dashboard config** `DashCfg` (new `src/dash_cfg.{h,cpp}`, pure): up to **24 charts × 6 curves**; chart = `title[32]` (a title starting with `@` is an i18n key of the dashboard, used by the preset so it follows the language), `group[24]` (optional heading, shown when it changes between neighbours), curves = `{ref, rgb}`. **Derived, not stored:** axes (curve units in curve order: first unit left, second right, a third is refused on save), bars + range total (aggregation sum), band (the value's band flag), comparison overlay (first curve), axis from zero (`zeroBase` or sum). NVS blob `dash` (version 1, ≈ 7 KB max, PSRAM copy); written only by the web task (settings POST, restore) and at boot. Every curve needs a recorded value (refused otherwise, with the hint). | All of the concept's chart properties, the rest follows from the values' metadata (free outputs rule). |
| H16 | **Preset = today's dashboard** (`mdDashboard()`): Temperature (`station.temp` + `station.dew`), Humidity, Pressure (QNH), Wind (`station.wind` + `station.gust`), Rain rate, Rain amount (`station.rain`, bars), Battery (`battery.volt`), UV voltage (`uvinput.volt`), UV index (`station.uv`), External temperatures (`ds1.temp`…`ds3.temp`), today's colours. A chart without data in the window is hidden (as today). **Default mapping** button in the editor writes the preset again (after a confirm listing removed charts); migrated custom-series charts are not part of the preset. Cards (hero + tiles), compass rose, records, astro stay fixed station elements reading their station refs. | "Default" means today's view, as for every other mapping. |
| H17 | **`GET /api/dashboard`** (public like `/api/history`, CORS list): `charts: [{title, group, curves: [{ref, name, color}]}]`. The page fetches it once (and after a settings save), then `/api/history?…&v=` with the union of the charts' and cards' refs. | One request per refresh as today; the history response carries the metadata. |
| H18 | **Values tab:** per value row a column **History**: tick `vh_<internal ID>_<key>` (station: `vh_station_<key>`), its cost (3.6 / 7.3 / 11 KB), and when ticked a select `va_…` (default / mean / min / max / sum / mean with min-max band — only the choices H4 allows for the kind) plus a button **Create chart** (page script: adds a chart with this value to the dashboard editor, ticks History, marks the form dirty, note *chart added — saved with the settings*). Budget line above the table. POST: `takeHistory()` next to `takeValueMeta()`. | The concept's tick and shortcut. |
| H19 | **Chart editor: Outputs tab, section *Dashboard*** (anchor `dashboard`): one row per chart — title, group, ↑↓, ✕, curves (value select = the grouped `valueSelect()` of 4g, all values; those without history marked *no history*; picking one shows *Record history (3.6 KB)* which **sets the Values tab's `vh_` tick** by script — no second field of the same name), colour (`<input type=color>`), + curve, live unit / axis note (*left °C · right %*, *third unit not possible*). + chart, *Default mapping*. Fields `dc<i>t`, `dc<i>g`, `dc<i>p`, `dc<i>c<j>`, `dc<i>k<j>`, `dc<i>del`; 24 rows rendered, free ones hidden (pattern of the computed values). **Section saved atomically** (C14 pattern): any error (unknown value, no history, three units, limits) refuses the whole section and lists all. | Dashboard is an output; one editor per setting. |
| H20 | **Concurrency:** `HistCfg` and `DashCfg` are written by the web task only (and at boot before the tasks); `historyConfigure(const HistCfg&)` (web task, after a save / restore / migration) allocates / frees / rescales columns **under `historyMutex`** (as `historySeriesConfigure` today) and bumps `histCfgGen`; `pushHistorySample` (loop), `historyAgo` / `historySum` / `historyExtreme` (loop), `/api/history`, `historyRemove`, export (web / loop) take the same mutex for short work. The sampler's resolve copies the sensor table under `LsGuard` outside `historyMutex` (lock order: never `LsGuard` inside `historyMutex`). Nothing blocking in a `portMUX`. | Same pattern as today, one more writer path already existing. |

**Storage of the config** (`hist_cfg.h`, pure):

```
constexpr int HIST_VALUES_MAX = 64;
constexpr int HIST_REF_LEN = 33;              // "@L3F9A2C." + key 23 + NUL; "station.<key>"
struct HistValue { char ref[HIST_REF_LEN] = ""; uint8_t agg = SA_DEFAULT; uint8_t band = 0; };   // 35 B
struct HistCfg { HistValue v[HIST_VALUES_MAX]; int n = 0; };   // ≈ 2.3 KB, PSRAM, used rows packed, config order
```

NVS blob **`histvals`** (version 1: `[ver][n]` + per row `refLen ref agg band`), new `SF_HISTORY_VALUES` format id. Pure functions: `hcCheck(cfg, table, why)` (refs valid, unique, kind / agg allowed, budget, count), `hcCost(value)` / `hcBudget(cfg)`, `hcPrune`, `hcRename`, `hcPack` / `hcUnpack`, `mdHistory(cfg, presentMask)`.

**Migration** (`src/config_migrate_history.cpp` + `config_migrate.h`; removed with the others):

- **Config, once at boot** after `lsLoad()`, the 4g migration (`cmComputedSeries`) and `sensorsInit()` (chips known), before `historyConfigure()`: `histvals` missing → `HistCfg` = `mdHistory()` + one recorded value per used series slot, `DashCfg` = preset + **one chart per series** (title = the series name, colour = today's slot colour), in slot order. Series → reference: `SF_P_*` → `@iid.<valueKey>` (and `vmSet` quantity when it differs from the default); `SF_BTEMP / BHUM / BPRESS` → the chosen T/H / pressure chip's entry `.temp / .hum / .press` (so **"Innen (BME280)" becomes `bme280.temp` with its chart and history**); `SF_SKY / CLOUD` → MLX entry `sky / cloud`; `SF_BCO2` → SCD41 `co2`; `SF_VBUS / AMPS / WATTS` → INA `volt / amps / watts`; `SF_AIN1..4` → ADS `ain1..4`; `SF_DS1..3` → probe entries `.temp`; radio `SF_TEMP / HUM / PRESS / UV / LUX / MOIST / LEAF / PM25 / PM10 / CO2 / LDIST` → `temp hum press uv lux moist leaf pm25 pm10 co2 dist`; `SF_STRIKES / DIST / EC / BATT / SUPERCAP` → H9 keys. The series' aggregation override → `agg` where H4 allows it, else the default + report line. Two series on the same value → one recorded value, two charts (report line if the aggregations differed). Out flag **on** for every migrated value (they reached MQTT / HA / InfluxDB / `/metrics` as series; HA entity `series_<n>` → `val_<iid>_<key>`: release note). Placeholders `{series_<n>[:…]}` in custom uploads, alarm texts and OLED screens rewritten to `{<custom ID>.<key>[:…]}` (C7-style token rewrite; too long → kept + report). The mapping **old `seriesKey` → (ref, step)** is written as NVS blob `histmig` for the tier conversion below. Old key `series` removed after the conversion. Report in the serial log + status note (as 4c-1 / 4g).
- **Tier blobs v4 → v5** through the existing `storageMigrateBlob(SF_HISTORY_TIER, 4, …)` hook (runs at restore, after the clock sync): spine from `bucketEndSec` / `cycles`; columns `station.temp` (+min / max) from `tempCx10…` (step 0.1), `station.hum` (+min / max) from `humidityX2…` (step 0.5 → rescaled to 0.1 on import), `station.qnh` (+min / max), `station.wind` / `station.gust` (step 0.01, rescaled), `station.dir` (the old *last* direction, step 1), `station.rain` (0.01), `station.rain_rate` (0.01 → float), `battery.volt` (0.01), `uvinput.volt` (0.001 → 0.01), `station.uv` (0.01 → float), `dsN.temp` from `ds18b20X10[N]` (bus position N → probe entry N: the same unless probes were re-bound; report line), validity from `validMask` / the sentinels; each series section by `histmig` → its ref with the old `SERIES_FIELDS` step (rescaled on import). A series without a `histmig` entry is dropped. `histmig` is deleted once all three tiers are stored as v5. The converter is pure (host-tested); old `SeriesField` / `seriesKey()` / `seriesUnpack()` code it needs moves into this file (frozen copy).
- **Settings backup:** a file with `se<n>*` fields → `cmBackupSeries(JsonObject set, table)` turns them into `vh_*` / `va_*` and `dc<i>*` (preset + one chart per series) before the POST; backup version stays 3 (unreleased). **History backup** of 4.0.x: its v4 sections go through the same hook on restore (series only with a `histmig` on that node; else dropped + log line).

**Affected places**

| Place | What happens |
|---|---|
| `src/history.{h,cpp}` | Rewritten around spine + columns (H1–H5, H10, H12, H20): `pushHistorySample(const float*, const bool*)` per column, `historyConfigure(const HistCfg&)`, `historyAgo` / `historySum` / `historyExtreme` / `historyRemove` by ref, `historyColumnsBytes()`; `HistorySample`, `HistoryGroup`, series rings removed; export / import v5 with rescale; `buildHistoryJson` → snapshot + streamed writer (H14), `format=1` writer. |
| `src/history_store.cpp` | Blob sizes from the budget (comment / wear numbers updated); v4 → v5 through the hook. |
| `src/hist_cfg.{h,cpp}` (new, pure) | H3, H6, storage above, `histDefaultAgg`. |
| `src/dash_cfg.{h,cpp}` (new, pure) | H15, `dashCheck` (units ≤ 2, refs recorded), pack / unpack, `dashPrune` / `dashRename`, `mdDashboard()`. |
| `src/hist_sample.cpp` (new) | `histCycle()` (H7), counter state, resolve cache. |
| `src/mapping_defaults.*` | `mdHistory()`, `mdDashboard()`. |
| `src/value_pool.*` | `hstep`, `zeroBase` (H5); precipitation hstep 0.01. |
| `src/value_read.*`, `rf_sensors_data.cpp` | H9 keys, `vrdFixedKind()`, wrap. |
| `src/computed.*` | `COMP_STATION` gains `kind` and the key `rain` (precipitation, counter). |
| `src/board_table.*`, `board_publish.cpp` | `battery` PCB entry, `uvinput` values (H9). |
| `src/series.{h,cpp}`, `series_def.{h,cpp}`, `series_store.cpp` | **Removed** (frozen bits in the migration file). |
| `src/json_payload.cpp`, `wifi_mqtt.cpp` (HA `series_<n>`), `influx.cpp`, `metrics.cpp`, `ph_live.cpp` / `web_api.cpp` (`{series_<n>}`) | Series outputs removed; the values reach them through the out flag (free outputs). **API / HA change → release note.** |
| `src/derived_now.cpp`, `sources.cpp`, `wx_upload.cpp`, `records_store.cpp` | Calls on refs (H10). |
| `src/main.cpp` | `seriesCycle()` → `histCycle()`; `historySeriesConfigure` → `historyConfigure`; boot order: migrations → `histvals` / `dash` load → `historyConfigure`. |
| `src/config.cpp`, `storage_layout.h`, `settings_reset_esp.cpp` | `histvals`, `dash`, `histmig` keys; `SF_HISTORY_VALUES`, `SF_DASHBOARD`; `STORED_HISTORY_TIER_VERSION` 5; reset clears them (back to the defaults). |
| `src/web_api.cpp` | Values tab History column + budget + *Create chart* (H18), `takeHistory()`; Outputs tab *Dashboard* editor (H19) + atomic save; custom series section removed; `/api/dashboard` (H17); `/api/history` `v=` / `format=1`; `/api/history/remove` by `value=<ref>` (old names `temp`, `hum`, `press`, `wind`, `uv`, `battery`, `ds1..3` mapped while the migration exists; `seriesN` refused); `valueKeyRenamed()` also `hcRename` / `dashRename` / history columns; sensor delete prunes. (Coordinate with the agent currently editing this file.) |
| `src/api_info.cpp` | `history.budget {usedBytes, maxBytes, values, maxValues}`; tiers / ranges unchanged. |
| `include/chart_page.h` | `CHARTS` / `syncSeriesCharts` → charts from `/api/dashboard` (multi curves, left / right axis per unit, colours, group headings, bars / band / comparison derived); data from `values[]` by ref (unit conversion by `quantity`); cards / compass / tiles read `station.*` refs; dew point no longer computed client-side; sensor page = auto charts of all recorded values of that sensor (by `sensor`, one chart per unit); CSV = all loaded values (column `name [unit]`); remove dialog lists the chart's curves (`value=<ref>`), `station.rain` not offered. |
| `src/history_backup*` | Nothing but comments (sections are the tier blobs). |
| i18n | New: History column / cost / budget texts, *Create chart*, *chart added*, *no history*, *Record history*, Dashboard section texts (title, group, curve, colour, + chart, + curve, axis note, *third unit*, errors), `@` preset titles reuse the dashboard's keys, aggregation names (reuse series ones), PCB entry *battery*. Removed: custom series texts. |
| Docs | `docs/settings.md` (Values: History; Outputs: Dashboard; series section gone), `docs/values.md`, `docs/api/openapi.yaml` + `schemas/history.schema.json` (new format, `format=1`, `v=`), new `/api/dashboard` schema, `docs/dashboard*` if present, `CHANGELOG` (API, HA entities, `{series_<n>}` rewrite), README API notes; `doc_links.test.js` follows. |

**Tests**

- New `test/firmware_histcfg.cpp`: ref forms, `hcCheck` (kind / agg rules, duplicates, count and budget, locked station values cannot be removed), cost per encoding / band, pack / unpack / damaged blob, prune, rename, `mdHistory` per present mask, `histDefaultAgg`.
- New `test/firmware_dashcfg.cpp`: pack / unpack, ≤ 2 units (°C + % ok, °C + % + hPa refused, two temperatures one axis), curve without history refused, prune / rename, preset equals today's chart list.
- `test/firmware_history.cpp` (rewritten on columns, existing cases kept: windows, gaps, DST days, restart prime, downsampling, removal and rebuild, extremes, import ordering): per aggregation (mean, min, max, sum, vector mean 350° + 10° = 0°, counter increases with reset and wrap 255 → 3 = 4), band columns, float32 columns, quantity change rescales, agg change clears, v5 export / import round trip, import with other step / encoding / missing column, `historyAgo` / `historySum` on refs, budget refusal.
- New `test/firmware_historymigrate.cpp`: v4 blob → v5 for every station field (values, gaps, sentinels), series sections through a `histmig` map, unknown series dropped, rescale numbers (humidity 0.5 → 0.1 exact, wind 0.01 → 0.1 rounded).
- `test/firmware_configmigrate.cpp`: every `SeriesField` → ref (incl. `SF_BTEMP` → chosen chip entry), agg mapping, duplicate series, out flags, `{series_<n>}` rewrite, `histmig` content; `firmware_backup.cpp`: `se<n>*` → `vh_*` / `dc*`.
- `firmware_valueread.cpp` (H9 keys, `vrdFixedKind`), `firmware_boardtable.cpp` (battery entry, old IDs unchanged), `firmware_valuepool.cpp` (`hstep`, `zeroBase`), `firmware_mappingdefaults.cpp` (`mdHistory`, `mdDashboard`), `firmware_records*.cpp` (rebuild on refs), `firmware_seriesdef.cpp` removed, `firmware_history_remove.cpp` on refs; `firmware_api.cpp` / `api_contract.test.js` (new history format, `format=1` equals the old flat fields for the station data); dashboard JS tests (pattern of `dashboard_spark.test.js`): axis assignment, bars / band derivation, charts from config, hidden empty charts. Registered in `test/firmware_runtime.test.js`.

**Cut into commits** (each builds and keeps `node --test test/` green):

1. **Groundwork, additive:** `hstep` / `zeroBase`; H9 pool keys + `vrdFixedKind` + battery / uvinput values; `COMP_STATION` kind + `rain`; `hist_cfg` and `dash_cfg` pure modules with `mdHistory` / `mdDashboard`; tests.
2. **History engine on columns** with the station set only (no temporary adapter for the series): engine, sampler, consumers on refs, v5 persistence, v4 hook for the station fields, `/api/history` new format + `format=1`, remove by ref, `/api/info` budget; the dashboard page switched to `format=1` for this commit only. Custom series charts are absent in this commit (dev branch, not flashed).
3. **Series replaced:** boot migration (config, `histmig`, placeholders, out flags), series section of the v4 hook, backup conversion, series modules and outputs removed, Values tab History column + `takeHistory()`. (2) and (3) land before any node with settings is flashed.
4. **Dashboard as an output:** `/api/dashboard`, `chart_page.h` generic charts (curves, axes, colours, groups), cards / compass / sensor page / CSV / remove on refs, page back on the new format.
5. **Chart editor:** Outputs → *Dashboard* (H19), *Create chart* and the in-editor History tick, *Default mapping*; docs, CHANGELOG, i18n completion.

Flash the test node only after (4); check the history restore of "Innen (BME280)" (series → `bme280.temp`) and the station charts against the pre-update CSV export.

**Decisions (built in step 4f)**

- Generic columns for the station values too (one recording mechanism, no separate station block).
- Locked on: `station.temp`, `hum`, `qnh`, `wind`, `gust`, `dir`, `rain`, `rain_rate`; dew, UV, battery, UV volts, probes are on by default but free.
- `/api/history`: new format (`values[]` by reference, `apiVersion` stays 1 with `nowEpoch`); the flat 4.0.x fields only as `format=1` while the migration exists.
- Records stay station-only (rebuilt from the station refs); per-value extremes are 4e views.
- Limits: 64 recorded values, 256 KB of PSRAM for the columns (96 KB without PSRAM); dashboard 24 charts x 6 curves.
- Wind direction is the vector mean from now on (old buckets keep their value); direction is stored as int16 x 0.05 degree (0.1 would end at 327.6), `number` / `power` float32.
- Axes are derived from the curve order (first unit left); no per-curve axis setting.
- Migrated series values get the out flag on: the Home Assistant `series_<n>` entities become `val_<iid>_<key>` (CHANGELOG note).
- The dew point in the temperature chart is the recorded `station.dew`, not computed in the page.
- Optional group heading per chart, empty by default.
- Sensor page: automatic charts of the sensor's recorded values (page side, from `/api/history` `values[]`).
- DS18B20 history: bus position maps to the probe entry; a mismatch after re-binding is accepted (report line).
- `{series_<n>}` placeholders are rewritten to value names by the migration; afterwards they are not accepted.
- Deviations from the draft: `mdHistory` lives in `hist_cfg.*`; the dashboard form fields use the prefix `dh` (`dc<i>` is taken by the OLED screens); `series_def.*` and `series_store.cpp` stay as the legacy store the migration reads.

### Step U design (unify)

*Design 2026-12-06, decisions on the open questions at the end of this subsection (all accepted).* Goal: before 4c-2 adds more readers and outputs, every concept that exists twice exists once — and the compiler, not a reviewer, keeps it that way. **No new function, no stored layout change.** Output changes only where two copies disagreed today (listed under *Visible changes*). Not in U (stays 4c-2): station values out of the loose globals, alarms `AS_TEMP…AS_UV` → `AS_VALUE`, `valueSelect` everywhere, `wx_upload` Agg, `ExtraSlot`, network key fields, free outputs onto one path.

**Findings (audit, checked against `c38f96d`)**

- **Sensor table:** `gLogicalSensors` is a public global; **169 lines in 21 files** outside `lsensors.cpp` touch it, **69 `gLogicalSensors.s[i]`** element accesses (34 in `web_api.cpp`). Five hand-written whole-table copies into a heap array (`web_api.cpp` ×4 `ents[LS_MAX]` = 3.4 KB internal heap each, `ph_live.cpp phBoardNames`) and one raw loop (`rf_sensors.cpp:231`). The lock rule "web task may read directly" is a convention nobody can check. The same recursive mutex (`LsGuard`, 113 uses) also guards **`gValueMeta`** (24 direct uses in 5 files) and the **computed store** (`computed_run.cpp`) — documented in `value_meta.h` / `computed.h`, not in `lsensors.h`, whose comment "no other lock is ever taken while it is held" is wrong today (`vpResetOwner()` → pool writer mutex inside it, `web_api.cpp` ≈ l. 6819; `netLock()` inside it ≈ l. 3457).
- **Radio table:** `gRfSensors[32]` (≈ 290 B per entry, **9.2 KB internal `.bss`**) is a public array: **137 lines in 20 files** (metrics 28, web_api 31, sources 23, extra_values 11), 114 more in 13 test files, **no lock**. Writers are all in the loop task (radio, Davis `storeValues()`, `netApply()`), readers also on the web task (`/metrics`, status page) and the upload task (`json_payload.cpp`): torn multi-field reads are possible (slot take-over changes `id` / `used` / values under a reader). The ID → index search is written **9 times** (`sources.cpp rfIndexOfId`, `value_read.cpp indexOfOwner`, `ha_rf.cpp:426`, `rf_sensors.cpp:560`, `rf_sensors_data.cpp:219 / 403`, `web_api.cpp` ×3).
- **Value reading:** `vrdRead()` exists, but `voCollect()` (MQTT, InfluxDB, `/metrics`) and `ph_live.cpp poolLookup()` read the pool themselves (`vpFind` + `vpRead`). For a radio fixed key they read the **pool copy** (no `staleMask`, no rain-hold rule; `rfStoreValues()` → `publishFixed()`) while `vrdRead()` reads **`gRfSensors`** — two freshness answers for the same value. Freshness windows: `rfFreshMs()`, `vrdOwnerFreshMs()`, a **weak** `netValueFreshMs()` (net_run.cpp overrides), `BT_FRESH_MS`, passed around as a function pointer. The millis()-wrap age clamp is copied 3× (`json_payload.cpp:136`, `metrics.cpp:129`, `web_api.cpp:1623`).
- **Key tables:** the radio keys live in `VRD_FIXED_KEYS` + `fixedPresent()` (switch on index) + `vrdFixedRead()` (strcmp chain) + `vrdFixedQuantity` / `Kind` / `Wrap` + `ph_live.cpp rfLookup()` (own kind / decimals chain) + `PH_RF_FIELDS` + `srcRfValueFresh()` with its own spellings (`"humidity"`, `"light"`, `"pressure"`, `"any"`); the board keys in `btFieldValid()`, `board_publish.cpp` literals, `value_meta.cpp boardKeyQuantity()`, the `poolLookup()` board branch (`temp` / `sky` → °C, `press` → hPa), `web_api.cpp entryValueKeys()` (own `X[]` list), the station-ref offer logic and `svBoardEntry()`. **Divergence:** radio `rain` is precipitation in placeholders (`PK_RAIN`, mm / in) but `VQ_NUMBER` in the Values tab, HA discovery and alarms.
- **Units:** the PhKind switch exists 6×: `alarmToDisplay` / `alarmUnitLabel` (alarms.cpp), `quantityForOutput` / `quantityUnitLabel` (history_json.cpp), `web_api.cpp valueText()` (converts **only** temperature: a pool pressure or wind speed shows metric for imperial users), `web_api.cpp phUnit()` (guesses `%` from a name ending in `_hum` — misses `x.hum`), `oled_screens.cpp` default unit, `placeholders.cpp phFormat()` token switch. The primitives in `units.cpp` (`temperatureForOutput` …, 109 call sites for fixed station fields) are fine and stay.
- **Names:** formulas (`computed_run.cpp lookup` → `phSensorValue`), virtual sensors (`vs_run.cpp lookup`: `ds1..3` straight from `bus1Temps[]`, bypassing the probe entries' pool values; `rain_total`), alarm texts / uploads / OLED (`phLiveLookup`), value refs (`vrParse`) and placeholders (`lsOfPlaceholder` / `splitName`: first `.` else last `_`, `rf<ID>_`, `rf<N>_`, stored `@L…_key`) parse names in four different ways.
- **NVS blobs:** compare-then-write written 4× (`tableSave`, `vmSave`, `vsSettingsSave`, `compSettingsSave`) plus `blobSave` (histvals / dash); alarms and custom uploads write unconditionally; the read block (`isKey` / `getBytesLength` / `new[]` / `getBytes` / `storedBlobLoad` with scratch) is copied ≈ 19× (config.cpp ×9, alarms ×2, custom_upload, sensor_totals_store, history_backup_esp, https_esp, reset_history_esp, records_store, wx_upload rain, hist_sample histmig).
- **Concurrency helpers:** the seqlock is hand-written twice (`value_pool.cpp Slot`, `sources.cpp` bind slot); `netLock()` / `netUnlock()` 11 bare pairs (web_api 7, wx_upload 2, net_run 2); the only written lock order is in `alarms.h` (alarms → table) and `history.cpp` (never the table inside `historyMutex`).

**Decisions**

| # | Decision | Reason |
|---|---|---|
| U1 | **One lock for the three config tables, renamed `TablesGuard`** (`src/tables_lock.h`): sensor table, value metadata, computed store. No own lock for `gValueMeta` / `CompSettings`. | Readers need them together (`vmQuantity()` = table + computed + meta; `compOrder()` = table + computed); three locks would add an order between them for nothing. The rename makes the coverage visible at every call site. |
| U2 | **Sensor table encapsulated:** the node's instance is file-static in new `src/lsensors_node.cpp` (allocated in PSRAM at boot, internal fallback); `extern gLogicalSensors` goes. `LogicalSensorTable::s` becomes **private** (read: `const LogicalSensor& operator[](int) const`, `count()`, `gen()`; write: only the `ls*` mutators, declared `friend`). Readers get **copies** (`lsGet*`) or a **per-entry copy-out iteration** (`lsForEach`, lock per entry); pure helpers that need the whole table run inside `lsWithTable()`; writers inside `lsEdit()` or through named setters. `gValueMeta` the same way (`vm*` accessors, file-static). | Compiler-enforced: no file can touch an entry without the lock. Per-entry copy keeps the lock short and the stack small (60 B); the four 3.4 KB heap copies disappear. |
| U3 | **Radio table encapsulated, full:** storage file-static in `rf_sensors_data.cpp`, **PSRAM** (internal fallback), each entry in a `SeqBox<RfSensorReading>` (U14). One writer task (loop) writes through `RfWriter w(idx)` (RAII: seq odd → even); every reader copies (`rfRead`, `rfReadById`, `rfForEach`); **one** `rfIndexOf(id)`. | 137 + 114 lines is mechanical work, and the alternative (a lookup function only) leaves the torn reads of the web / upload tasks. Single writer → seqlock without a writer mutex. PSRAM frees 9.2 KB internal RAM. |
| U4 | **`vrdRead()` is the only reader of a value.** Fixed key of a table sensor → the entry copy through the key table (U6), freshness from `staleMask` + the per-value time; any other key → the pool. `voCollect()` calls `vrdRead()` per value (its `freshMs` parameter goes); `ph_live` `rfLookup` / `poolLookup` / `phSensorValue` collapse into `nameRead()` (U9) on top of `vrdRead()`. The pool copy of the fixed keys stays (key listing, history sampler, 4c-2) but **no reader reads it directly**. | One answer for one value. Fixed-first keeps non-★ sensors and the wrap rule working without changing what is stored. |
| U5 | **One freshness rule `valueFreshMs(owner)`** in `value_read.cpp`: board entry → `BT_FRESH_MS`; computed group → max(3 × measure interval, `SRC_RF_FRESH_MS`); network slot → `netFreshMs(gCfg.net[s])`; table sensor → `rfFreshMs(copy)`; else `SRC_RF_FRESH_MS`. Removes `vrdOwnerFreshMs`, the weak `netValueFreshMs`, the function-pointer parameters. **One age helper** `ageMs(nowMs, atMs)` and `rfAgeSec(const RfSensorReading&, nowMs)` (clamped to the window when `staleMask & RF_VAL_ANY`) for the three copies. **Pool expiry:** `vpExpire(nowMs)` (loop, once a minute) clears `has` of a slot older than `valueFreshMs(owner)` — the pool's counterpart of `staleMask`, so a value from 49.7 days ago never looks fresh after the millis() wrap. | Five windows and two clamps become one each; the wrap case was only handled for radio fields. |
| U6 | **One key table per sensor family**, `constexpr`, in flash. Radio: `RF_KEYS[VK_COUNT]` = `{key, quantity, kind, phDecimals, freshBit, wrap, present(r), get(r), atMs(r)}` (captureless lambdas), `static_assert` on the count against `VrdKey`; `batt` is a separate flag row (not a measured value). Board: `BOARD_KEYS[]` = `{key, quantity, phDecimals, offeredBy (bit mask of entry kinds: probe, air T/H, air pressure, air light, MLX, SCD41, INA, ADS, PCB UV, PCB battery), natural station value}`. Everything listed under *Key tables* above reads them; `srcRfValueFresh(idx, "humidity")` becomes `rfValueFresh(const RfSensorReading&, VrdKey)` (spellings gone). **Radio `rain` = `VQ_PRECIPITATION`, kind counter** everywhere (fixes the divergence; placeholders were right). `phDecimals` carries today's placeholder decimals (`uv` 1, `pm*` 1, `co2` / `dist` 0, else the placeholder default) so templates print exactly as before. | Ten parallel lists for two key sets; adding a key in 4c-2 / 4e touches one row. |
| U7 | **Central unit conversion** in `units.{h,cpp}`: `UnitId` (metric, °F, km/h, mph, kn, in, inHg …), `unitDefault(kind, cfg)`, `unitConvert(kind, v, unit)`, `unitOut(kind, v, cfg)`, `unitIn(kind, shown, cfg)`, `unitLabel(quantity, cfg)` (with `°` for temperatures, the quantity's metric unit for `PK_PLAIN`), `unitByToken(kind, tok)` (placeholder `:f`, `:kmh` …). The six copies are replaced; `PhValue` gains `quantity` so a label never comes from the name (fixes `x.hum`). The `*ForOutput` primitives stay as the implementation and for fixed station fields. | Concept: imperial units hang on the quantity, one place for all values. |
| U8 | **Values tab and every value text convert all kinds** (`valueText()` on `unitOut`): pressure in inHg, wind in km/h / mph / kn, rain in in, like `/api/data` and the dashboard. | Today only temperature converts — a visible inconsistency between the Values tab and the rest. |
| U9 | **One name parser and one lookup chain.** `nameParse(text, table, NameRef&)` (pure) accepts **only** the current forms: a built-in name (`PH_LIVE_NAMES` + `rain_total`), `station.<key>`, `<custom ID>.<key>[.<view>]`, stored `@<internal ID>.<key>[.<view>]` (custom ID case-insensitive). `nameRead(const NameRef&, const PhLive*, PhValue&)` is the chain: built-in → `PhLive`; station → `phStationLookup`; value → owner → `vrdRead` + key table / `vmQuantity` for kind and decimals; view `.age`. Used by formulas, virtual sensors, alarm texts, custom / weather uploads, OLED screens (their display-only names first), value refs (`vrParse` keeps the ref grammar, its sensor part calls the same splitter). Virtual sensors read `ds1..3` as the probe entries' values (pool), not `bus1Temps[]`. | Four parsers → one; a name means the same in every field. |
| U10 | **Old forms only in the migration:** `cmNamesRewrite()` (`config_migrate_ivo.cpp`, boot + backup restore, idempotent) rewrites `rf<ID>_k`, `rf<N>_k`, `<cid>_k`, stored `@L…_k`, VS `dsN` (→ `<probe N custom ID>.temp`) in formulas, VS sources, custom uploads, alarm texts, OLED screens to the dotted form (stored `@iid.key`). Unresolvable ones (no table entry: a non-★ `rf<ID>_`) stay as text + report line. A form that types an old spelling is refused with the new spelling as the hint. **This changes stored text contents (no layout, no version):** see *Flash safety*. | The concept's rule (old forms through the migration only); the "boot rewrite of old names before the merge" already decided for `ivo`. |
| U11 | **NVS blob helpers** `src/storage_blob.{h,cpp}`: `blobSave(Preferences&, key, data, n)` (compare-then-write, compare buffer from PSRAM, `checkWrite` logging) and `BlobLoad` (RAII: reads the key, runs `storedBlobLoad` with its own scratch; `payload()`, `size()`, `ok()`). Replace the five saves, the unconditional writes of alarms / custom uploads, and the read blocks; `history_store` tier blobs and LoRaWAN session buffers keep their own code (sessions / no version byte). | One read path, one write path; fewer flash writes for alarms and custom uploads. |
| U12 | **Lock order, documented in `src/locks.h`, checked in the host runtime:** level 1 `alarmsLock`; level 2 `TablesGuard`; level 3 leaves (`NetGuard`, pool writer, `historyMutex`, VS store, custom upload, `wxMutex`, `loxMutex`, gnss, time sync, storage gate) — a leaf never takes another lock; level 4 `portMUX` (nothing blocking inside). A lock may only take locks of a **higher** level. The host shims record the held level per thread and `abort()` on a violation (as `lsLock` already aborts inside a critical section). | The whole suite then proves the order on every tested path, without grep guards. |
| U13 | **`NetGuard`** (RAII over `netLock` / `netUnlock`, `net_sensor.h`) replaces the 11 bare pairs; the bare functions become private to `net_run.cpp`. | No unlock missed on an early return. |
| U14 | **`SeqBox<T>`** (`src/seqlock.h`): `static_assert(std::is_trivially_copyable<T>)`, `read(T&)` (bounded retries, false when a writer stays inside), `Write` RAII; used by the value pool slots, the station bind slots (`sources.cpp`) and the radio entries. Writer exclusion is the caller's (pool: writer mutex; radio: single writer task). | The pattern exists twice and a third copy is coming; one tested implementation. |

**API sketch (before → after)**

```
// tables_lock.h (was LsGuard in lsensors.h)
class TablesGuard;                                    // sensor table, value metadata, computed store

// lsensors.h (pure, host-tested) — the type stays, its array goes private
class LogicalSensorTable {
public:  const LogicalSensor& operator[](int i) const; int count() const; uint32_t gen() const;
private: LogicalSensor s_[LS_MAX]; uint32_t gen_ = 0;  friend int lsAdd(...); friend void lsRemove(...); ...
};
// lsensors_node.h (the node's table; replaces extern gLogicalSensors, lsCopyBy*, lsSnapshot*, lsMineIds vector)
enum LsKinds : uint8_t { LSK_BOARD = 1, LSK_RADIO = 2, LSK_NETWORK = 4, LSK_COMPUTED = 8, LSK_ALL = 15 };
bool     lsGet(int idx, LogicalSensor& out);
bool     lsGetByInternalId(const char* iid, LogicalSensor& out, int* idx = nullptr);
bool     lsGetByCustomId(const char* cid, LogicalSensor& out, int* idx = nullptr);
bool     lsGetBySourceId(uint32_t sourceId, LogicalSensor& out, int* idx = nullptr);
uint32_t lsGen();
int      lsMineIds(uint32_t (&out)[LS_MINE_MAX]);
template <class F> void lsForEach(uint8_t kinds, F&& f);   // f(int idx, const LogicalSensor& copy) -> bool (false = stop)
template <class F> auto lsWithTable(F&& f);                // f(const LogicalSensorTable&) under TablesGuard (only leaf locks inside)
template <class F> auto lsEdit(F&& f);                     // f(LogicalSensorTable&) under TablesGuard; web task / boot
bool lsSetDisplayName(int idx, const char* name);  bool lsSetCustomIdAt(int idx, const char* cid);
bool lsSetFlag(int idx, uint8_t flag, bool on);    bool lsSetMinRssi(int idx, int8_t dbm);
// templates reach the storage through non-template trampolines: void lsWithTableImpl(void (*)(const LogicalSensorTable&, void*), void*)
// — no std::function, no heap

// rf_table.h (was gRfSensors[] + 9 searches)
int  rfIndexOf(uint32_t id);                               // -1 = not in the table
bool rfRead(int idx, RfSensorReading& out);                // seqlock copy; false = unused
bool rfReadById(uint32_t id, RfSensorReading& out, int* idx = nullptr);
template <class F> void rfForEach(F&& f);                  // f(int idx, const RfSensorReading& copy) for used entries
class RfWriter { public: explicit RfWriter(int idx); ~RfWriter(); RfSensorReading* operator->(); RfSensorReading& operator*(); };
void rfClearAll();
bool rfValueFresh(const RfSensorReading& r, VrdKey k);     // was srcRfValueFresh(idx, "humidity")
uint32_t rfAgeSec(const RfSensorReading& r, uint32_t nowMs);

// value_read.h
bool vrdRead(uint32_t owner, const char* key, float& v, uint32_t& ageMs);   // unchanged signature, the only reader
unsigned long valueFreshMs(uint32_t owner);                // was rfFreshMs / vrdOwnerFreshMs / netValueFreshMs / BT_FRESH_MS
int  voCollect(OutValue* out, int max);                    // was (…, nowMs, freshMs)
struct RfKey    { const char* key; uint8_t quantity, kind; int8_t phDecimals; uint8_t freshBit; uint16_t wrap;
                  bool (*present)(const RfSensorReading&); float (*get)(const RfSensorReading&); uint32_t (*atMs)(const RfSensorReading&); };
extern const RfKey RF_KEYS[VK_COUNT];                      // replaces VRD_FIXED_KEYS, fixedPresent, vrdFixed*, rfLookup chain, PH_RF_FIELDS
const RfKey* rfKey(const char* key);
// board_table.h
struct BoardKey { const char* key; uint8_t quantity; int8_t phDecimals; uint16_t offeredBy; int8_t station; };
extern const BoardKey BOARD_KEYS[];                        // replaces btFieldValid lists, boardKeyQuantity, entryValueKeys X[], svBoardEntry rules
bool btOffers(int boardIndex, const char* key, AirMask chips);
int  btKeys(int boardIndex, AirMask chips, char (*keys)[VP_KEY_LEN], int max);

// units.h
enum UnitId : uint8_t { UNIT_METRIC = 0, UNIT_F, UNIT_KMH, UNIT_MPH, UNIT_KN, UNIT_IN, UNIT_INHG };
UnitId      unitDefault(PhKind k, const Config& c);
float       unitConvert(PhKind k, float metric, UnitId u);
float       unitOut(PhKind k, float metric, const Config& c);
float       unitIn(PhKind k, float shown, const Config& c);
const char* unitLabel(uint8_t quantity, const Config& c);
UnitId      unitByToken(PhKind k, const char* token);      // "f" "kmh" "mph" "kn" "in" "inhg"; UNIT_METRIC = not a unit token

// names.h (pure parser) + ph_live.h (chain)
enum NameKind : uint8_t { NK_NONE = 0, NK_BUILTIN, NK_STATION, NK_VALUE };
struct NameRef { NameKind kind; uint8_t builtin; char iid[LS_INTERNAL_ID_LEN + 1]; char key[VP_KEY_LEN]; char view[VR_VIEW_LEN]; };   // ≈ 52 B
bool nameParse(const char* text, const LogicalSensorTable& t, NameRef& out);
bool nameRead(const NameRef& r, const PhLive* live, PhValue& out);
bool nameLookup(const char* text, const PhLive* live, PhValue& out);   // parse (lsWithTable) + read: what PhLookup callers use
int  cmNamesRewrite(char* text, size_t cap, const LogicalSensorTable& t, char* notes, size_t notesLen);   // migration only

// storage_blob.h
bool blobSave(Preferences& p, const char* key, const uint8_t* data, size_t n);
class BlobLoad { public: BlobLoad(Preferences& p, const char* key, StoredFormat f, uint8_t current, size_t payloadLen, size_t max);
                 bool ok() const; const uint8_t* payload() const; size_t size() const; };   // buffers in PSRAM, freed by the destructor

// seqlock.h, locks.h, net_sensor.h
template <class T> class SeqBox { public: bool read(T& out) const; class Write; };
class NetGuard;   // netLock() / netUnlock() private to net_run.cpp
```

**Affected places**

| Place | Count | What happens |
|---|---|---|
| `gLogicalSensors` outside `lsensors*.cpp` | 169 lines / 21 files (web_api 79, config 13, sources 12, rf_sensors_data 11, board_table 10) + 260 test lines / 22 files | `lsGet*` / `lsForEach` / `lsWithTable` / `lsEdit`; the 5 whole-table copies and the raw loop go. |
| `LogicalSensorTable.s[...]` in pure modules | ≈ 20 (computed 3, config_migrate_computed 7, config_migrate_history 2, station_ref 5, board_table, dash_cfg, hist_cfg) | `t[i]` read access; writes through the mutators. |
| `LsGuard` | 113 | → `TablesGuard` (rename); many disappear into the accessors. |
| `gValueMeta` | 24 / 5 files | `vm*` accessors, file-static. |
| `gRfSensors` | 137 lines / 20 files + 114 test lines / 13 files | `rfRead` / `rfForEach` / `RfWriter`; writers: `rf_sensors.cpp` ×3, `davis_rx.cpp`, `net_sensor.cpp`, `rf_sensors_data.cpp`. |
| ID → index searches | 9 | `rfIndexOf()`. |
| Pool read outside `vrdRead` | `value_out.cpp` 2, `ph_live.cpp` 2, `pool_names.cpp` 1 | via `vrdRead` / `vrdKeys`. |
| Freshness windows / age clamp | `rfFreshMs` callers 10, `netValueFreshMs` 6, clamp ×3 | `valueFreshMs`, `rfAgeSec`. |
| Radio key lists | 7 (VRD_FIXED_KEYS, fixedPresent, vrdFixedRead, vrdFixedQuantity / Kind / Wrap, rfLookup, PH_RF_FIELDS) + `srcRfValueFresh` 23 call sites | `RF_KEYS`, `rfValueFresh(r, VK_*)`. |
| Board key lists | 6 (btFieldValid, board_publish keys, boardKeyQuantity, poolLookup branch, entryValueKeys, svBoardEntry / offer logic) | `BOARD_KEYS`, `btOffers`, `btKeys`. |
| Unit switches | 6 copies + placeholder tokens + OLED default | `unitOut` / `unitLabel` / `unitByToken`. |
| Name parsers | `lsOfPlaceholder` / `splitName`, `rfRadioIdOfPlaceholder`, `rfIndexOfPlaceholder`, `phSensorValue`, `poolLookup`, `vs_run lookup`, `computed_run lookup` (name part) | `nameParse` / `nameRead`; `lsPlaceholdersToStored` / `ToCustomId` become `nameToStored` / `nameToShown` over the same parser. |
| NVS blob code | 5 compare-then-write copies, 2 unconditional writers, ≈ 19 read blocks | `blobSave`, `BlobLoad`. |
| Seqlocks / net pairs | 2 hand-written / 11 pairs | `SeqBox`, `NetGuard`. |

**Concurrency rules (after U)**

- **Tables (`TablesGuard`):** writers = web task (settings POST, `/api/rf/sensor`, restore) and boot; readers anywhere, only through the accessors. Inside a guarded section: in-memory work and leaf locks (pool writer, `NetGuard`) only; never `alarmsLock`, never NVS / network / display I/O. `lsForEach` releases the lock between entries: an iteration on another task may see a table changed half-way (an entry skipped or seen twice); callers that need a consistent set compare `lsGen()` before / after or use `lsWithTable`.
- **Radio table:** single writer = loop task (radio, Davis hand-over, network apply, expiry, reset of the table). `RfWriter` asserts the task on the device (`xTaskGetCurrentTaskHandle()` against the loop handle, debug log + abort in dev builds). Readers on any task copy one entry at a time; no lock held across a copy.
- **Pool:** unchanged (writer mutex + per-slot `SeqBox`); `vpExpire` is one more writer under the same mutex.
- **Order:** alarms → tables → one leaf → portMUX; checked by the host shims (U12). `historyMutex` is a leaf: the history sampler resolves under `TablesGuard` first, releases it, then takes `historyMutex` (as 4f does).

**RAM / stack**

- Internal RAM: **−9.2 KB** `.bss` (radio table to PSRAM), **−3.4 KB** (sensor table to PSRAM), `gValueMeta` likewise if it is internal today (to measure). +4 B per radio entry for the seq counter (in PSRAM).
- Transient heap: the four 3.4 KB `ents` copies and the `lsSnapshot*` vectors (web task, `ha_rf.cpp`) go → per-entry copies on the stack.
- Stack: an `lsForEach` frame 60 B + the lambda; an `rfRead` copy ≈ 290 B; `NameRef` ≈ 52 B; never a whole-table copy on a stack. Worst nested case on the web task (radio copy inside a table iteration) ≈ 0.4 KB against a 6.7 KB low point; upload task (`json_payload` radio loop) ≈ 0.3 KB against 5.6 KB. The Sonnet agent records `uxTaskGetStackHighWaterMark` of web / upload / loop before and after on the V4 test node.
- Cost: the radio scheduler loops (`rf_sensors.cpp scheduledPhase`, `rfSensorsPacketDue`) copy every used entry each call: ≤ 32 × 290 B from PSRAM, estimated < 100 µs. Measure; above 200 µs the writer keeps a small `SeqBox` schedule mirror (`{proto, schedMs, periodMs, mine}` × 32) instead.
- Flash: key tables `constexpr`; net code size expected to shrink (removed copies).

**Visible changes** (release note / CHANGELOG lines; everything else must print byte-identical):

- Radio `rain` values: quantity precipitation (Values tab unit mm / in, HA `device_class: precipitation` for values with the out flag, alarm unit).
- Values tab and other value texts: pressure, wind and rain in the configured units (was: only temperature).
- `{x.hum}`-style placeholders in the placeholder list get their `%` unit.
- Old name spellings are rewritten once at boot (U10); typing one in a form is refused with the new spelling.

**Flash safety:** no blob layout or version changes. **One stored-content change:** U10 rewrites names inside stored texts once (idempotent; 4.0.x backups through the same function on restore). It lands in the last commit and is the only commit after which a flashed node should not go back to an earlier `ivo` build. All other commits are flash-safe in both directions.

**Tests**

Behaviour guarded by the existing suites (must stay green unchanged except the mechanical move to the accessors): `firmware_lsensors`, `firmware_valueread`, `firmware_valuepool`, `firmware_valuemeta`, `firmware_valueref`, `firmware_placeholders`, `firmware_formula`, `firmware_computed` / `computedrun`, `firmware_vsensor`, `firmware_alarms`, `firmware_metrics`, `firmware_influx`, `firmware_telemetry`, `firmware_harf`, `firmware_valueha`, `firmware_api` + `api_contract.test.js`, `firmware_srcbind` / `srcrefs` / `srclive` / `stationref`, `firmware_rf` / `fineoffset` / `davis` / `netsensor` / `extravalues`, `firmware_oledcustom`, `firmware_histcfg` / `history*`, `firmware_configmigrate*`, `firmware_backup`, `firmware_storage`, `firmware_sensortotals`, `firmware_records_store`, `firmware_resethistory`, `firmware_https`. New:

- `test/firmware_seqlock.cpp`: `SeqBox` read / write, a reader during an open write retries and fails after the bound, two threads hammering (host `std::thread`) never see a torn struct.
- `test/firmware_units.cpp`: table over every `PhKind` × unit system × `windUnitMs` (value and label), `unitIn(unitOut(x)) == x`, every placeholder token, labels per quantity (incl. `°`, `%` for humidity).
- `test/firmware_valuekeys.cpp`: `RF_KEYS` per key against a filled `RfSensorReading` (present / value / time / quantity / kind / wrap / freshness bit) and the **old placeholder decimals**; `BOARD_KEYS` / `btOffers` against a literal table of today's `btFieldValid` + `entryValueKeys` results for every board index × chip mask.
- `test/firmware_freshness.cpp`: for a radio, a network, a board and a computed value the same answer from `vrdRead`, `voCollect`, `nameLookup` and the history sampler — fresh, just stale, after `staleMask`, after a simulated millis() wrap (pool expiry).
- `test/firmware_names.cpp`: `nameParse` forms (built-in, `station.*`, custom ID any case, `@iid`, views, too long, unknown), refused old forms; `cmNamesRewrite` for `rf<ID>_`, `rf<N>_`, `<cid>_`, `@L…_`, `dsN` with renamed probes, unknown kept + report, idempotent second run.
- `test/firmware_storageblob.cpp`: `blobSave` writes nothing when equal (write counter in the host `Preferences` shim), writes when different; `BlobLoad` current / older (hook) / newer (refused) / damaged / missing.
- Lock order: the host shims' level check (U12) makes every existing test a check; one test provokes a wrong order in a child process and expects the abort.
- Output identity: before the first commit, the agent captures the outputs of the existing host fixtures (`/api/data`, MQTT data, `/metrics`, Influx lines, placeholder renders, Values tab HTML) into `test/fixtures/unify/`; a test compares them after each commit — differences allowed only for the *Visible changes* (commits U4 / U5 / U9 update the fixtures with the change named in the commit message).

**Cut into commits** (Sonnet; each builds for V4, keeps `node --test test/` green, flash-safe unless said):

1. **Groundwork:** `seqlock.h` (`SeqBox`) used by the pool and the bind slots; `locks.h` with the order and the host level check; `TablesGuard` (rename of `LsGuard`, comments in `lsensors.h` / `value_meta.h` / `computed.h` fixed); `NetGuard`. Output fixtures captured. Tests: seqlock, lock order.
2. **Blob helpers:** `storage_blob.*`; every save / read block moved; tests.
3. **Radio table, API:** `rf_table.h` (`rfIndexOf`, `rfRead`, `rfReadById`, `rfForEach`, `RfWriter`, `rfAgeSec`), readers outside `web_api` / `metrics` switched file by file, the 9 searches replaced.
4. **Radio table, private:** `web_api`, `metrics`, tests moved; storage file-static in PSRAM with `SeqBox`; writers through `RfWriter`; task assert. Stack / timing measured on the V4.
5. **Key tables + units:** `RF_KEYS`, `BOARD_KEYS`, `rfValueFresh(r, VK_*)`, `units.*` additions, `PhValue::quantity`; the six unit copies, `valueText`, `phUnit`, OLED, placeholder tokens; radio rain → precipitation. Visible changes 1–3; fixtures updated; tests units / valuekeys.
6. **One reader:** `valueFreshMs`, `vrdRead` on the entry copy + key table, `voCollect` and `ph_live` on `vrdRead`, `vpExpire`; `vrdOwnerFreshMs` / weak `netValueFreshMs` removed. Test freshness.
7. **Sensor table + value metadata, API:** `lsensors_node.*` (accessors, templates with trampolines, setters), `vm*` accessors; callers switched (`web_api` in the same commit: the per-entry iteration replaces the four copies).
8. **Sensor table private:** `s` private, `extern gLogicalSensors` / `gValueMeta` removed, tables in PSRAM, tests moved.
9. **Names (stored-content change):** `names.*` parser, `nameRead` / `nameLookup` chain for formulas, virtual sensors (probe entries instead of `bus1Temps`), alarms, uploads, OLED, value refs; `cmNamesRewrite` at boot and on restore; old parsers removed; form refusal with hint; docs (`docs/settings.md`, `docs/values.md` placeholder spelling), CHANGELOG (visible changes), i18n for the hint. Test names. **Flash the test node after this commit** (V4 + the V3 line is not affected: `main`-only feature work); check alarm texts, a custom upload, an OLED screen, a formula and a virtual sensor with a DS18B20 against the pre-update output.

**Decisions on the open questions (2026-12-06, coordinator, all recommended answers accepted)**

1. One lock for the three tables, renamed `TablesGuard` (U1).
2. Radio table fully encapsulated (U3), not only a lookup function.
3. Radio and sensor table in PSRAM; fallback = schedule mirror if the radio scheduler loop gets slower than 200 us.
4. `vrdRead` reads the radio fields first (U4); pool-only is not part of U.
5. Non-star `rf<ID>_` names in stored texts stay as text with a report line, no value.
6. Radio `rain` is precipitation everywhere; CHANGELOG line.
7. The Values tab converts all kinds to the configured units (U8).
8. A missing probe / chip writes "no value" at once (`board_publish.cpp` `vpPutNone`).
9. A typed old spelling in a form is refused with the new spelling as the hint.
10. `gValueMeta` is encapsulated in U as well (same lock, same pattern).

**Implementation status and deviations (2026-12-06, built on `ivo`)**

- Built: U1 + U2 (groundwork and blob helpers, one commit), U3 + U4 (radio table API and private storage, one commit), U5 (radio key table `RF_KEYS`, one unit table in `units.h`, radio rain as precipitation; the board key table `BOARD_KEYS` and `PhValue::quantity` are NOT built), U6 (one freshness rule `valueFreshMs`, `voCollect` and the placeholder lookup on `vrdRead`, `vpExpire`). U7 / U8 (sensor table and value metadata behind accessors, private, PSRAM) and U9 (names, boot rewrite of old spellings, form refusal) followed: see the U9 entry below. **Step U is done.**
- Deviations: commits U1+U2 and U3+U4 were merged because the hunks of the two are interleaved in the same files; `RfWriter` is a working copy that is committed in one short seqlock section (decoders take locks and call outputs, an open write would make readers give up); `rfTestEntry()` exists only under `UWN_HOST_TEST_ACCESS` (host tests set the table up by hand); the writer-task check on the device logs once instead of aborting; `RF_KEYS` is `const` with plain static functions (flash, constant initialisation); `phRfField(i)` replaces the array `PH_RF_FIELDS`; the `mph` placeholder factor is now the output factor 2.23694 (was 2.236936).
- Measurement for U3 / U4 on the V4: with debug mode on the loop task logs once a minute `RF table: scheduler loops N calls, avg X us, max Y us, used entries Z, loop task stack low B bytes` (`rf_sensors.cpp`); `/api/info` `stackFree` has the web / upload task lows. Limit from the design: above 200 us per call the writer keeps a schedule mirror instead.
- **U9 (built 2026-12-07):** `src/names.{h,cpp}` (pure): `nameParse()` -> `NameRef {kind, builtin, owner, iid, key, view}` for the current forms only, `nameBuiltinOf()`, `nameOldSpelling()` (the older forms: `<cid>_<key>`, `@iid_<key>`, `rf<ID>_`, `rf<N>_`, also dotted `rf<N>.<key>`, bare `ds1` for a virtual sensor's source; `NO_REWRITE` / `NO_LOST`), `namesToStored()` / `namesToShown()` (replace `lsPlaceholdersToStored` / `ToCustomId`), `namesMigrateTemplate()`. `nameRead()` in `ph_live.cpp` is the chain (built-in -> `PhLive`, station, value -> radio fixed field first, else `vrdRead`; `*known` keeps the "known, no value now" answer formulas need); `phLiveLookup()` stays the PhLookup entry point (parse + `nameRead`), so no caller changed; `phSensorValue`, `poolLookup`, `rfRadioIdOfPlaceholder`, `rfIndexOfPlaceholder`, `lsOfPlaceholder`, `splitName` and the virtual sensors' `bus1Temps` branch are gone (`ds1`-`ds3` are the probe entries' pool values; `rain_total` is a built-in name). The rewrite `cmNamesRewrite()` / `cmBackupNames()` is `src/config_migrate_names.cpp` (a new file: it needs `formula.cpp`, which `config_migrate_ivo.cpp`'s other users do not link), run by `configMigrateNames()` (`config.cpp`, `main.cpp` after `configMigrateHistory()`; every start, idempotent) and in `handleSettingsRestore()`; lost names go to the serial log and the status page notes. Formulas get the custom ID form (a rename follows them as text), templates and virtual sensor sources the stored `@iid.key` form. Typed old spellings: `phStore()` refuses the field (like a too long one) and the result page names the spelling to write (`set_old_name`); the virtual sensors' source fields too (including the bare `ds1`); formula errors for an unknown name add the hint (`set_old_name_use`). The placeholder list no longer offers `rf<ID>_` names of received-only sensors. Deviations: no separate `nameLookup()` (it is `phLiveLookup()`); the `PhValue::quantity` / `BOARD_KEYS` items of U6 / U7 are still not built; the old name checks in `firmware_srcbind` / `boardtable` / `netsensor` / `lsensors` moved to `firmware_names`; `firmware_unify`'s placeholder line was typed with the old spellings and now uses the current ones (the fixture is unchanged).

### Step 4c-2 design

*Design 2026-12-07, decisions on the open questions at the end of this subsection (all accepted). Written for 5 Sonnet sessions (see* Cut *).* Goal: the settings page gets its final layout, and every output reads values the same way. In detail:

- the tabs *Basics | Sources | Sensors | Values | Outputs | Alarms | Display | System*;
- the dashboard editor fixed (the 5 points of the 2026-12-06 user test);
- the page under 150 KB;
- the station values in one table instead of loose globals;
- the free outputs (MQTT, Home Assistant, InfluxDB, `/metrics`, Loxone) on **one** code path, each with its own selection, today's output as the preset, entity IDs and topics kept;
- the fixed outputs (weather networks, extra values, virtual sensors) and the alarms on value references;
- network sensors without key fields.

**Prerequisite (being built now, separate commit before 4c-2):** the station Auto rules of 2026-12-07:

- the *indoor* flag is gone;
- temperature Auto = ★ radio sensors in ★ order only (maker indoor IDs excluded); pressure and light keep the board first;
- humidity Auto = the temperature source's humidity, else empty with the hint *choose a source – or convert another sensor's humidity* (`rh_at` template);
- a loop check per station value, in order (temperature before humidity).

This design assumes those rules and does not repeat D5 of 4c-1.

**Findings in today's code** (`74a80e4`, counted with grep)

- **Settings page:** 7 tabs (`renderSettings()`, `web_api.cpp` ≈ l. 4626). The *Sensors* tab mixes four kinds of section:
  - acquisition: receiver, radio as text, network slots, I²C, PCB I/O, Davis diagnostics;
  - the central list (`renderSensorList`);
  - computation: *Computed values* (`renderComputedSensors`);
  - GNSS.

  The *Values* tab has the old box *Value sources* (`valuesrc`: `renderStationValues` + `renderExtraValues`) above the value list.

  **Measured 195 KB** on the test node. The biggest sections: `vsensors` 19.5, `valuelist` 18.5, `netsensors` 18, `compsens` 14, `valuesrc` 11 KB. Two techniques exist and are used only in places:
  - `valueSelect(…, VS_LAZY / VS_LIST)` (one shared option list, used by the alarms);
  - `<template class='frt'>` rows (computed values, alarms).
- **Dashboard editor** (`renderDashboardEditor`, l. 6530):
  - the title is a bare text field that shows `@` keys;
  - "+ curve" is only a small button;
  - the curve select is a flat list (no optgroups, no values without history);
  - charts have ↑ only, curves have neither ↑ nor ↓;
  - every chart is always expanded;
  - a third unit is reported only by the server after saving.
- **Station values live in loose globals:** `gSrc` (86 lines / 14 files), `windSpeedMs` (22 / 11), `windCycleValid` (11 / 9), `rainRateMmH` (28 / 16), `rainMMSinceStart` (21 / 8), `gIo.uvIndex` (21 / 10). The radio-or-board UV choice (`uvBoard` / `uvRadio` / `uvIndexRadio`) is repeated in 11 files. There are two enums for the same seven places: `StationValue` (`station_ref.h`) and `SrcGroup` (`sources.h`, `SG_HUM = SG_COUNT`).
- **Free outputs have two paths:**
  - *Hand-written:* 82 `publishDiscoveryEntity()` calls in `wifi_mqtt.cpp` (≈ 60 station / board entities, unique ID `<client>_<key>`); `ha_rf.cpp ENTITIES[]` (26 per-sensor entities, unique ID `<client>_rf_<iid>_<key>`, device `<client>_rf_<iid>`); `metrics.cpp` station gauges + `uwn_rf_*` (≈ 25 families); `influx.cpp` main line + `_rf` lines with their own field names; `json_payload.cpp addRfSensorJson()` + the station fields of `buildJsonPayload()` (shared by `/api/data`, MQTT `<prefix>/data` and Loxone).
  - *Generic:* `voCollect()` → `values{}` / `val_<iid>_<key>` / `uwn_value` / Influx value lines, gated by the one `ValueMeta::out` flag.
- **Fixed outputs:**
  - `wx_upload.cpp` keeps its own `Agg` / `Reading` per target (means, max gust, circular direction mean, `wind10` for the WMO wind) and reads `gSrc` and the globals directly.
  - The extra values are one global list `Config::extraSrc[EV_COUNT]` (17 slots). `extraResolve()` reads the radio table directly; Auto = n-th ★ sensor with `rfIsSoilTempSensor` / `hasLeafWetness` / `hasPm25` / `hasDistance` / `hasMoisture`.
  - Formatter inputs: `AwekasData`, `WxObs` (WOW, CWOP), `EcowittObs`, and `ExtraValues` for the extra tails (`wuExtraQuery`, `wcloudExtraQuery`, `awekasExtraQuery`).
  - The Ecowitt-protocol upload is a custom-upload protocol (`CUSTOM_UPLOADS = 2`) that reads station names through `phLiveLookup()` + `extraCollect()`.
- **Alarms:** `AS_TEMP … AS_UV` (12 station sources), `AS_FROST / FOG / SULTRY`, `AS_RF` + `AlarmRfField` (10 value fields + silent / battery / reception / leak), `AS_VALUE` (4g). Blob `ALR3`.
- **Network sensors:** `NetSlotCfg::key[VF_COUNT][32]`, in a union with `NetTtnCfg`, stored as raw bytes `netsens`. `netToRfValues()` maps the 9 fields into the fixed `RfValues` (humidity rounded, wind memo for plain topics). The numbers beyond the key fields already go to the pool (`NET_EXTRA_MAX` 16). A JSON / plain slot is a radio-table entry E1….
- **Loxone** walks the telemetry document (`loxone_lines.cpp`). Computed values are missing since 4g (TODO in *To calculate / open*).
- **Virtual sensors:** `VS_SRC_LEN` is already 48. The sources are free-text names (stored `@iid.key` since U9); there is no `valueSelect` yet.
- **Quantity selects:** the value list uses the index (`vq_` / `vqsel`, `<template id='vqt'>`); the computed values use the key (`cv<i>q`, `<template id='cvq'>`).

**Decisions**

| # | Decision | Reason |
|---|---|---|
| K1 | **Tabs** `basics, sources, sensors, values, outputs, alarms, display, system` (one entry more in the `tabs[]` list and the script's ids). *Sources* = acquisition only; *Sensors* = the central list + *Newly received / hidden*; *Values* = computation on top, the list of all values below; *Outputs* = overview + every output with its own selection. GNSS → *Basics* after *Time*. | Maintainer decisions of 2026-12-06 / 07 (`ivo-rework`). |
| K2 | **Overview + collapsible sections** (pattern for *Sources* and *Outputs*). At the top a table, one row per source / output: name · status (from `out_status` / `gNetStatus` / radio statistics, e.g. `LoRaWAN · off`, `MQTT · connected · 12 s ago`, `Network 2 · REST · 3 values · 40 s ago`) · jump link `#id`. Sections are rendered with `sectionStart(…, folded = true)`: open when the function is on, or when the URL hash points into the section. | One look shows what is active; long tabs stay short. |
| K3 | **One station value table** `src/station_table.{h,cpp}` replaces the loose globals. Rows = `COMP_STATION` (moved here and extended, K4); `enum StationKey` in the same order (`static_assert` per row key). Storage: `StationSnap { float v[SK_COUNT]; uint64_t ok; uint32_t cycle, atMs; }` in a `SeqBox`. The single writer is the loop task (`stPublish()` at the end of `srcUpdateCycle()` + the derived values). Readers: `stRead(SK_*, float&)` and `stSnapshot(StationSnap&)`. `srcLive()` keeps its on-demand twin for the displays (`stLiveSnapshot()`, same functions). `gSrc`, `windSpeedMs`, `windGustMs`, `windDirection`, `windCycleValid`, `rainRateMmH`, `rainMM`, `rainMMSinceStart` and the UV choice become file-static (written once, in `main.cpp` / `sources.cpp` / `sensors.cpp`) or go. Every reader uses the table. The per-path wind / rain windows (`PathValues`, `srcRfWind(path)`) stay, fed from the same cycle sample. | The UV choice in 11 places and wind validity in 9 become one row each; outputs, alarms, the history sampler and placeholders read one thing. |
| K4 | **Station rows** (one table: key, quantity, kind, formula, **type** number / text / timestamp / binary, text formatter). The existing 23 rows plus what today's outputs send as station fields: `solar`, `dir_10m` (vector mean, from `wind10`), `temp_min_today`, `temp_max_today`, `gust_max_today`, `wind_run_today`, `rain_total` (since start), `rain_yesterday`, `rain_week`, `rain_month`, `rain_year`, `rain_event`, `sun_today`, `sun_yesterday`, `temp_trend`. Rows that are not numbers keep a numeric code, and the type's formatter makes the text at the output: `dir_text`, `ptend_text`, `weather_trend`, `last_rain` / `rain_event_start` (epoch), `warn_frost` / `warn_fog` / `warn_sultry` (binary). | Everything an output sends about the station is a station value, so the hand-written station code can go (K10). |
| K5 | **One enum:** `StationValue` stays, `SrcGroup` goes. The wire functions (payload source bits, JSON `sources`, parameters 45–49 / 54) take `StationValue` below `SV_WIRE_COUNT = 6` (humidity has no wire place, as today). `srcGroupKey` → `svWireKey`, `SG_AIR` → `SV_TEMP`; ≈ 40 mechanical call sites. | Two names for the same seven places. |
| K6 | **Wind as a package, and single values for wind / rain / UV.** The wind row offers: *Auto* / a sensor (its speed, gust and direction together) / *Values…*. *Values…* unfolds three selects — speed (required), gust (optional: none = speed), direction (optional: none = not reported) — stored in `Config::stationRef[SV_WIND]` (speed) + new `Config::windPartRef[2][SV_REF_LEN]` (gust, direction). How the station reads a single value: wind / gust / direction per cycle from the pool, a new sample when the value's time stamp moved (the 10-min buckets take samples of any rate); rain as a counter, the increase per cycle with the 4f rule (`hist_sample` counter logic: a decrease = reset, wrap); UV as a value of the new quantity `uv_index` (K24). **Supersedes 4c-1 D3 and 4g Q14** (decision Q1). | After K22 a network JSON sensor has no fixed fields. Without this, a station wind from MQTT / REST would be lost. |
| K7 | **`valueSelect` everywhere** a value is picked: station rows, wind parts, weather-network fields (K14), virtual sensor sources (K19), alarm values, the dashboard curve select, the computed-value template inputs. One shared list per page (`VS_LIST`, now JSON `VALS`, K26); each select is `VS_LAZY`, filtered on the client by quantity mask and kind. **The quantity select by key:** the value list's `vq_<iid>_<key>` takes the quantity key (`temperature`) like `cv<i>q`; one `<template id='vqt'>` with keys; the POST accepts only keys (an index is refused — no stored data carries the index, the form is not stored). | One picker, one look, one filter rule. |
| K8 | **Output selection lives in the output.** Per value a bit mask in the value metadata: `enum OutBit { OB_MQTT, OB_HA, OB_INFLUX, OB_METRICS, OB_LOXONE, OB_COUNT }` (`uint16_t`, room for 16). `ValueMeta` v2 = `internalId[8] key[24] quantity kind outMask(u16) outSet(u16) inUnit(u8)`; bit b counts as set when `outSet` has it, else `mdOutDefault(b, owner class, key)` applies. An entry equal to every default is removed. `VM_MAX` 64 → **256** (PSRAM, 39 B each = 9.8 KB). Station values use the reserved owner `VM_STATION = "station"` (8 bytes with its NUL; `lsIsInternalId()` refuses it, so it never clashes). The *Values* tab shows only **read-only badges** "goes to: MQTT · HA · InfluxDB · /metrics · Loxone · AWEKAS · WU · LoRaWAN …" (the free outputs from the mask, the fixed ones from the references that resolve to the value). | Decision of 2026-12-07 (selection in the output); `outSet` makes *Default mapping* per output a one-bit clear. |
| K9 | **Output defaults = today's output** (`mdOutDefault()` in `mapping_defaults`, one table, host-tested against fixtures captured from the old code). *MQTT / Loxone:* everything today's telemetry document carries (station rows, ★ radio fixed keys, the board values that are in the JSON today); other pool values off. *HA:* every station / board value that has an entity today; ★ radio keys with an `ENTITIES` row. *InfluxDB:* the main-line fields and the `_rf` fields. */metrics:* the station gauges and the `uwn_rf_*` families. Values that had `out = 1` before: all bits that flag fed (migration). New values (a new network key, a new computed value): off everywhere. | Nothing changes on update; "nothing is sent until selected" holds for new values. |
| K10 | **One path for the free outputs:** `src/out_collect.{h,cpp}`: `outForEach(OutBit b, F f)` walks the station rows, then the table sensors (`lsForEach`, values by `vrdKeys`; the status rows `rssi` / `age` / `battery` of radio entries from a small `RF_STATUS_KEYS` table), then — only if the output's *Received sensors (not ★)* switch is on (`Config::outRxMask`, default today's) — the received-only radio entries (`rfForEach`, `RF_KEYS`). Each item reaching `f` is effective-selected and carries owner class, internal ID, custom ID, key, quantity, kind, type, value, age and its **wire names** (K11). The writers: <ul><li>MQTT / API / Loxone: one telemetry writer (K12)</li><li>HA: discovery from `out_collect` (K13)</li><li>InfluxDB lines</li><li>`/metrics` (K15)</li></ul> Removed: the 82 hand calls in `wifi_mqtt.cpp` (except the system entities, K13), `ha_rf.cpp ENTITIES` / `publishConfig`, `value_ha.cpp`'s separate announce loop, the `metrics.cpp` station / rf families, the `influx.cpp` hand lines, `voCollect()`, and `addRfSensorJson()`'s field code. | Concept: today's output is a preset of the generic mechanism, not a second path. |
| K11 | **Wire names table** `src/out_names.{h,cpp}` (pure, `constexpr`): for (owner class, key) → `json` (telemetry name: `temp`, `humidityPct`, `pressureQnh`, …; radio `rfSensors[]` names `temp`, `humidityPct`, `windSpeed` …), `ha` (entity key, name, `device_class`, `state_class`, unit function, binary, diagnostic), `influx` (main-line / `_rf` field: `temperature`, `wind_speed`, `rain_total` …). Station and radio keys come from the `RF_KEYS` / station table; the rows add only the names. Values without a row: the generic names (`values{cid:{key}}`, `val_<iid>_<key>`, Influx value line). | Keeps every name of an existing install without code per value. |
| K12 | **Telemetry writer** `buildJsonPayload(doc, pv, OutBit filter)`: the station part as a loop over the station rows with their `json` names and unit functions; `rfSensors[]` as a loop over `RF_KEYS` + status rows; `values{}` from `outForEach`. Filters: `/api/data` = `OB_ALL` (the REST API is the node's read contract, schema unchanged, Q3); MQTT `<prefix>/data` and `<prefix>/rf/<cid>` = `OB_MQTT`; Loxone = `OB_LOXONE`. Preset ⇒ byte-identical to today (the U fixtures in `test/fixtures/unify/` extended and compared). Optional **one topic per value** (`Config::mqttPerValue`, default off): `<prefix>/station/<key>` and `<prefix>/sensors/<cid>/<key>`, plain numbers, not retained (Q13). | One writer for three consumers; the API contract and the network sensor format *Universal Weather Node* (which reads another node's `<prefix>/data`) stay valid. |
| K13 | **HA: stable IDs for the preset.** `haUniqueKey(item)`: <ul><li>station row with an `ha` name → unique ID `<client>_<legacy>`, config topic `homeassistant/<sensor\|binary_sensor>/<client>/<legacy>/config`, the node device</li><li>★ radio key with an `ha` name → `<client>_rf_<iid>_<legacy>`, device `<client>_rf_<iid>` (state topic `<prefix>/rf/<cid>` as today)</li><li>board value with an `ha` name (`sky_temperature`, `co2`, `dc_voltage`, `battery`, `uv_sensor_volts`, …) → `<client>_<legacy>`</li><li>anything else → `<client>_val_<iid>_<key>` (as 4g / 4f)</li></ul> Value templates point at the same telemetry fields as today. HA keys its entity registry by `unique_id`, so entity IDs, names the user changed, and long-term statistics stay. **System entities** (CPU temperature, reset reason, free heap, uptime, cycle, send failures, firmware update, moon phase / illumination) are not values: they stay a small fixed table `HA_SYSTEM[]` with one switch per output (*System values*, default on). The announced set is stored as a list of 32-bit hashes of the unique IDs, NVS blob `haann` (≤ 512 × 4 B), replacing `harfids` and the `haSeen` groups. Unselecting a value publishes its empty retained config once. HA is greyed out (and its tree disabled) while MQTT is off; the button *Like MQTT* copies the MQTT bits into HA. | Existing automations and dashboards in HA keep working; one announce / remove logic for all entities. |
| K14 | **Fixed outputs through references.** `src/out_fields.{h,cpp}` (pure): **one field table per target** — `AWEKAS_FIELDS[]`, `WU_FIELDS[]`, `WCLOUD_FIELDS[]`, `WNETPRO_FIELDS[]`, `WINDY_FIELDS[]`, `OSEM_FIELDS[]`, `WOW_FIELDS[]`, `CWOP_FIELDS[]`, `ECOWITT_FIELDS[]` (per custom-upload slot with protocol Ecowitt) — with rows `{id, wire key, label TextId, quantity mask, kind, default ref, auto rule (kind + ordinal), flags (no Auto)}`. The defaults are exactly what is sent today: <ul><li>`station.temp` / `hum` / `qnh` / `press`, `station.wind_10m` / `gust_10m` / `dir_10m`, `station.rain_day` / `rain_1h` / `rain_rate` / `rain_event` / week / month / year, `station.uv`, `station.solar`, `station.lux`, `station.sun_today`, `station.ptend3h`, `station.dew`</li><li>the extra fields `auto` (soil temperature 1–4, leaf 1–2, PM, snow, soil moisture 1–4)</li><li>**indoor and extra humidity fields: empty, no Auto**</li></ul> `mapping_defaults` reads the default column (`mdFieldRef(target, id)`). Stored: NVS blob **`orefs`** (`[ver][n]` + `target id refLen ref` per non-default field; ≤ 192 entries; PSRAM copy `OutRefs` ≈ 7 KB). Resolution: a bind cache per field (stamped with `orefsGen`, `lsGen()`, `vpGeneration()`, pattern of 4c-1 D11). `auto` = the old rule (n-th ★ sensor that delivers the field's quantity / kind, in ★ order: soil temperature = `rfIsSoilTempSensor`, leaf = `leaf`, PM = `pm25`, snow = `dist`, moisture = `moist`), done by the resolver through `vrdKeys` / `RF_KEYS` instead of reading the radio table. **`Config::extraSrc`, `ExtraSlot`, `ExtraValues`, `extraResolve()`, `extraCollect()` are removed** once the last target reads its fields. `Config::extraSnowZeroMm` stays as the snow field's parameter (Q10). | The concept's fixed outputs; one table per target, defaults in one place. |
| K15 | **`/metrics` on the path, Prometheus convention now** (decided 2026-12-06 for "after step 4", now because the station gauges go): one metric family per quantity `uwn_<quantity>_<unit>{sensor="<cid>\|station",value="<key>",source="radio\|board\|network\|computed\|station"}` (`uwn_temperature_celsius`, `uwn_pressure_hpa` — pressure stays hPa — `uwn_wind_speed_mps`, …; counters `_total`); system metrics `uwn_build_info`, heap per region, Wi-Fi, radio, LoRa, outputs, virtual sensors. HELP / TYPE lines. **Old names replaced without a transition**; release note one sentence. | Maintainer decision (`metrics-rework-after-step4`); avoids building the old families on the new path only to drop them. |
| K16 | **InfluxDB on the path:** the main line (measurement `weather` or the configured one) = selected station rows by their `influx` names; `<meas>_rf` lines = selected keys of radio entries (tags `sensor`, `radio_id`, `model`, `name`, `channel` as today); every other selected value as today's value lines. Preset ⇒ identical lines (fixture). | Influx dashboards keep their fields. |
| K17 | **Loxone = a free output** with its own tree (`OB_LOXONE`, Q4). Lines from the filtered telemetry document as today (`<prefix>_<name>`, `rf<n>_…` / `<cid>_<key>`); computed and other pool values come through `values{}` (`<cid>_<key>`; dot → `_`, as in the targets table). Closes the 4g TODO. | Loxone gets what MQTT can get; the walk stays. |
| K18 | **`wx_upload` without its own `Agg` / `Reading`:** per target a `FieldWindow` (one entry per field of the target table: sum / count for measurement, max for the gust keys, Σ sin / Σ cos for direction, last value for counter / period rows). It is fed in `pushCycle()` (loop task, per base cycle) from the field's resolved reference through `stRead` / `vrdRead`, and taken + cleared at the upload (`wxMutex`). WMO wind stays: the defaults are `station.wind_10m` / `gust_10m` / `dir_10m`, which are taken as they are (no second mean). The formatter inputs (`AwekasData`, `WxObs`, `EcowittObs`, the extra query builders) stay pure and host-tested; each target's fill function now reads its field array instead of `Reading` / `ExtraValues`. `phLiveLookup()` in the Ecowitt fill goes (fields). | Same numbers as today (fixture), one aggregation by kind, any value as a field; the 4e views can later replace the window by `.avg10m`. |
| K19 | **Virtual sensors:** the field sources become `valueSelect` (lazy, filtered by the field's quantity); stored form unchanged (`@iid.key`, `VS_SRC_LEN` 48). The settings rows come from a `<template>` (K26). | Same picker everywhere; no stored change. |
| K20 | **Alarms on references.** `AlarmSrc` new: `AS_OFF = 0, AS_VALUE, AS_STATUS, AS_FROST, AS_FOG, AS_SULTRY`. `AlarmRule`: `rfField`, `sensorInternalId[8]` and `valueKey[24]` are replaced by `char ref[VR_TEXT_MAX]` (`station.<key>` or `@iid.key`) and `uint8_t status` (`AST_SILENT_MIN, AST_BATTERY_LOW, AST_RECEPTION_PCT, AST_LEAK`) + `char statusIid[8]`. Unit and kind come from the reference's quantity (station rows: their quantity). Mapping: <ul><li>station sources → `station.temp` / `feels` / `hum` / `dew` / `qnh` / `ptend3h` / `wind` / `gust` / `rain_rate` / `rain_day` / `rain_1h` / `uv`</li><li>`AS_RF` value fields → `@iid.temp` / `hum` / `wind` / `gust` / `uv` / `lux` / `lightning_km` / `moist` / `co2` / `pm25`</li><li>silent / battery / reception / leak → `AS_STATUS`</li></ul> Templates: storm = `station.ptend3h < −6`, rain starts = `station.rain_rate > 0`. `alarmCapMask()` goes (status capabilities: silent / battery always, reception for radio, leak when the sensor reports one). Blob **`ALR4`** under a new key `alarms4`. | One value source; the sensor-status alarms keep their own meaning. |
| K21 | **Value select in the alarm rule** = the shared lazy list (all values, station rows first), plus a status select when *Sensor status* is chosen. `alarmsJson()` gives `ref`, `refName` (custom-ID form) and `status`; `docs/api/schemas/alarms.schema.json` follows (API change → release note). | — |
| K22 | **Network sensors receive everything** (the rest of step 1): <ul><li>`NetSlotCfg` loses `key[VF_COUNT]` (the union keeps `NetTtnCfg`).</li><li>*JSON:* every number of the message is a value; nested keys flattened with `_` (`weather.temp` → `weather_temp`); a dot in a key → `_` (`pm2.5` → `pm2_5`); a clash gets a suffix `_2`. Up to `NET_VALUES_MAX = 24` per slot (≤ `VP_PER_OWNER` 32).</li><li>*Plain:* the slot subscribes `<addr>/+` (the wildcard is added by the node; the user's text stays wildcard-free); value key = the last topic level.</li><li>JSON and plain slots **leave the radio table** (like the computed groups, 4g C4): values only in the pool, status (age, count, dropped) from `gNetStatus`.</li><li>The formats *Universal Weather Node* and *TTN* keep their fixed decoding into the radio table (remote stations) and add their extras to the pool as today.</li><li>Meaning per value in the value list: quantity, kind (measurement / counter / direction / wind speed) and **input unit** (`inUnit`, a `UnitId`; e.g. a message in °F or km/h is converted once at `netApply()` through `unitIn`, Q8).</li><li>The status page lists the values that arrived: `Network sensor 1: temperature 7 · humidity 93 · soil_moisture 4`.</li></ul> | The concept's network sensor; the `soil_moisture` case of 2026-12-06. |
| K23 | **Station values from pool-only sensors are explicit.** A sensor-form reference (`@iid`) on a sensor without natural keys (network JSON / plain, computed group) is refused at save with the hint *choose its values* — never matched by quantity. The migration (below) rewrites the existing ones to single values / wind parts. | No hidden matching ("no magic"). |
| K24 | **New quantity `uv_index`** (appended to `VpQuantity`: no unit, step 0.1, 1 decimal, no HA class, history `int16 × 0.1`), used by `station.uv`, the radio key `uv`, the UV input's `uv`, the weather-network UV fields' filter. `vrdFixedQuantity("uv")` → `uv_index`. | The field filters and the station UV single value need it (4c-1 Q4 deferred it "on demand": the demand is here, Q7). |
| K25 | **Dashboard editor** (Outputs → *Display* → *Dashboard*), all five points: <ol><li>**Title:** a text field with `<datalist>` of the translated preset titles; a title equal to a translated preset is stored as its `@` key (so it follows the language), shown translated; **empty = automatic title**: the quantity name when all curves share one quantity (*Temperature*), else the curve names joined by ` · `. No `@` key is ever visible.</li><li>**+ Curve:** a visible button per chart. The select is grouped by sensor (optgroups from `VALS`, station first) and includes values without history, marked *(history will be switched on)*; picking one ticks the value's history (the hidden `vh_` field of the value list, K26) and shows the cost. The colour is automatic: the next palette colour unused in this chart.</li><li>**↑ and ↓** on every chart and every curve (the missing ↓ is a bug).</li><li>**Compact collapsed cards:** title (or the automatic title in italics), curve chips (colour dot + name), axis info *left °C · right %*, ↑ ↓ ✕. A click expands the card (title, group, curves with colour / ↑ ↓ / ✕, + Curve). *+ Chart* and *Default mapping* at the bottom. A third unit is reported at once on the card (chip marked, note); the server check stays.</li><li>**Expanded card:** a 24-h preview (small canvas, `/api/history?range=24h&v=<the chart's refs>`, fetched on the first expand, no library) and a link *Show on the dashboard* → `/#chart-<n>`; `chart_page.h` gives each chart the anchor `chart-<n>` and scrolls to it.</li></ol> | The user test of 2026-12-06 ("works well, hard to use"); all five approved. |
| K26 | **Settings page < 150 KB** (4f technique, everywhere). <ul><li>**One shared data blob** `VALS` per page, built streaming per entry copy (`lsForEach`, `RfBox`): `[ref, cid, key, sensor index, quantity, kind, now text, hist flag, effective mask, outSet]` ≈ 60 B per value, plus `SENS = [[cid, name, kind]]`.</li><li>Rendered on the client from it and a `<template>`: the value list rows (History tick, aggregation select, quantity select, badges), the output trees, the dashboard selects, the station rows' options, the weather-network field rows (`FIELDS` = the field tables once, ≈ 3 KB), the virtual sensor slots, the network slots (no key fields any more) and the computed rows (only their stored texts sent).</li><li>Forms without JS: the tab stays readable with values and stored choices, but editing these tables needs JS (as the dashboard editor and the alarms already do).</li><li>Budget (fixture: 32 ★, 4 network slots × 16 values, 8 computed groups × 5 values, 64 recorded values): data ≤ 25 KB, every section ≤ 8 KB, page ≤ 150 KB, checked by a host test that renders the page with that fixture.</li></ul> | Measured 195 KB; the new trees and field tables would add more if rendered on the server. |

**UI per tab** (anchors kept where docs link to them; a moved section keeps its `id`, the tab follows from the hash)

- **Basics:** language, device, location, **GNSS** (`gnss`, moved here after *Time*), time, units, web access.
- **Sources** (`sources`): overview table (K2). Rows:
  - *Radio reception* (on / off, band, sensors received, last packet);
  - *Network 1–4* (type, format, values, last message, error);
  - *Bus / board*: I²C chips found, ADS1115, INA shunt, PCB inputs on, DS18B20 bound n / found m;
  - *Davis* (when present).

  Sections, collapsed unless active:
  - *Radio receiver* (`receiver`) + *Radio as text* (`rftext`) + *Davis diagnostics*;
  - *Network sensors* (`netsensors`: type, format, address, freshness, poll; the values arrived as read-only text with a link to the value list);
  - *Bus and board* (`i2c`, ADS1115, INA shunt, PCB inputs `io`, **DS18B20 assignment**: the ROM ↔ probe-slot binding moves here from the sensor list).
- **Sensors** (`sensors`):
  - the central list (`renderSensorList`: name, custom ID, ★ order, value summary + `→ Values (n)`);
  - the block **Newly received / hidden** (`rfsensors`): the discover list with ★ / ○ / ✕, min dBm, correction, re-bind (moved from the receiver section, refreshed by `/api/settings/rfsensors` as now).
- **Values** (`values`):
  - **Computation** on top:
    - the predefined group **`station`** (`station`, alias anchor `valuesrc`): the 7 source rows (temperature, humidity, pressure, wind as a package (K6), rain, UV, light), each with its lazy reference select inline (*Auto* / sensor / value, filtered by quantity), the resolved value after it (`Auto → garten.temp: 7.4 °C`), and the humidity hint (built in the Auto commit); then the derived rows (dew, feels, vpd, cloudbase, qnh, ptend3h, wind_10m …) with read-only formulas / notes; *Default mapping* (`data-defmap`) at the group;
    - then the user's **computed groups** (`compsens`, the 4g editor moved here unchanged).
  - **Values** below (`valuelist`): every value grouped by sensor, station first. Columns: name, now, quantity (select, or text for computed / station), history (tick, aggregation, cost, *Create chart*), read-only badges *goes to …* (K8); the budget line above. For network values: kind and input unit selects as well.
  - The separate *Value sources* / *Extra values* boxes are gone (the extra values are fields of their outputs now).
  - *Measurement* and *Calibration* stay at the end of the tab.
- **Outputs** (`outputs`): overview table (K2). Groups (an `<h3>` each), sections collapsed unless enabled:
  - **Display:** *Dashboard* (`dashboard`, K25).
  - **Home automation:** *MQTT / Home Assistant* (connection, the MQTT tree, the HA tree with *Like MQTT*, greyed without MQTT, one topic per value option), *InfluxDB* (connection + tree), *Loxone* (connection + tree), */metrics* (URL hint + tree).
  - **Weather services:** *Weather networks* (per network: credentials + its field table — field label, lazy `valueSelect` filtered by the field's quantity, the resolved value, *Default mapping* per network), *Custom uploads* (an Ecowitt-protocol slot shows its field table).
  - **Radio:** *LoRaWAN*, *Virtual sensors*.

  The **selection tree** of a free output (built on the client from `VALS` / `SENS`): one node per sensor (station first) with a tri-state switch that sets all its values, the values as switches under it; the *Received sensors (not ★)* switch and, for HA / MQTT, the *System values* switch; *Default mapping* per output. Form: on submit the script writes one hidden field per output `om<b>` = the changed entries `ref=0|1,…` (only differences against what was rendered); `omdef<b>=1` = default mapping of that output.
- **Alarms, Display, System:** unchanged except the alarm value select (K21).

**Storage changes**

| Data | Before | After | Key |
|---|---|---|---|
| Value metadata | `vmeta` v1, 64 × (iid, key, quantity, out) | v2, 256 × (iid, key, quantity, kind, outMask, outSet, inUnit), PSRAM | `vmeta2` |
| Fixed output fields | `Config::extraSrc[17][8]` (`xsrc0…16`) | `OutRefs` blob, non-default fields only | `orefs` |
| Wind parts | — | `Config::windPartRef[2][33]` | `swg`, `swd` |
| Alarms | `ALR3`, `AlarmRule` with `rfField` / `sensorInternalId` / `valueKey` | `ALR4`, `ref` / `status` / `statusIid` | `alarms4` |
| Network slots | `netsens` (1 + `sizeof(net)`, keys in the union) | without keys; per slot `NET_VALUES_MAX` | `netsens2` |
| HA announced | `harfids`, `haSeen` groups | 32-bit hashes of the unique IDs | `haann` |
| Output switches | — | `Config::outRxMask`, `outSysMask` (u8), `mqttPerValue` | `outrx`, `outsys`, `mqttpv` |
| Quantities | — | `VQ_UV_INDEX` appended (stored indices stay) | — |

**Migration** (`src/config_migrate_outputs.cpp` + `config_migrate.h`, test `test/firmware_configmigrate_outputs.cpp`; removed with the other conversions per [Migration](#migration))

- **Old keys (decided 2026-12-10, replaces the rollback safety of 4f):** every converted item is written under a **new key**; the old key (`vmeta`, `xsrc*`, the `ALR3` blob, `netsens`, `harfids`, the HA group key, `lstotal`) is removed as soon as the new key is stored (`cmOldKeysCommit()` at the end of the first start and after the saves that write a guard; `counterStoreLoad()` for `lstotal`). A flash back to 4.0.x is not supported.
- `cmValueMeta(v1 → v2)`: `out = 1` → `outSet = outMask = OB_MQTT | OB_HA | OB_INFLUX | OB_METRICS` (+ `OB_LOXONE` if the 4.0.x walk reached `values{}`; checked against the fixture in the commit), quantity kept, kind from the default.
- `cmExtraRefs(extraSrc → OutRefs)`: per old slot and every target field that used it (table `CM_EXTRA_USERS`: e.g. `EV_SOIL2` → AWEKAS `soiltemp2`, WU / Wetternetzwerk.pro `soiltemp2f`, Ecowitt `tf_ch2`):
  - `auto` → `auto` where the field has Auto;
  - ★ internal ID → `@iid`;
  - `board` → the chosen T/H chip's entry (`@<chip iid>`);
  - `ds1..3` → `@<probe iid>.temp`;
  - `""` → `""`.

  Only fields that differ from the default are stored. Report lines for unresolvable values.
- `cmAlarms(ALR3 / ALR2 → ALR4)` with the K20 mapping. Two cases are switched off with a report line: a rule on a missing sensor, and an `AS_RF` field the sensor cannot deliver.
- `cmNetSlots(netsens → netsens2)`, per JSON / plain slot with keys:
  - the value key = the flattened `key[f]` (`vpMakeKey`);
  - `vmSet` quantity / kind from the field: temperature, humidity, pressure, wind_speed (wind / gust, kind wind speed), number with kind direction (dir), precipitation with kind counter (rain), `uv_index`, illuminance;
  - `valueKeyRenamed(iid, <natural key>, <new key>)` for every structured reference (station refs, field refs, alarms, history, dashboard, computed formulas, virtual sensors);
  - station sensor-form refs on that slot → single values; wind → speed / gust / direction parts (K6 / K23);
  - TTN / UWN slots unchanged.
- `cmHaAnnounced`: `harfids` + the seen groups → the hashes of the unique IDs those entities have, so the first discovery run removes nothing and re-creates nothing.
- **Settings backup** (`cmBackupOutputs(JsonObject set, table)`, version stays 3):
  - `xsrc*` → `of<target>_<id>`;
  - old alarm fields → new;
  - `nk<slot>_<f>` → value metadata fields;
  - `vo_*` → `om*`.

  A 4.0.x backup goes through the same function.

**Affected places**

| Place | What happens |
|---|---|
| `src/web_api.cpp` | Tabs (K1), overviews (K2), sections moved (Sources / Sensors / Values / Outputs), `renderStationValues` → the station group in *Computation*, `renderExtraValues` removed, value list / VS / network / computed rows on `VALS` + templates (K26), output trees + `applyOutSel()`, weather-network field tables + `applyOutRefs()`, alarm value / status select, dashboard editor (K25), quantity select by key (K7), badges, page-size fixture hook. |
| `include/chart_page.h` | Anchors `chart-<n>`, scroll on hash; nothing else. |
| `src/station_table.{h,cpp}` (new) | K3 / K4; `COMP_STATION` moves here from `computed.cpp`. |
| `src/sources.{h,cpp}`, `station_ref.*` | `SrcGroup` removed (K5), `windPartRef`, single-value wind / rain / UV sampling (K6), K23 check, `stPublish()`. |
| `main.cpp`, `sensors.cpp`, `globals.h`, `derived_now.cpp`, `rain_stats.cpp` | Globals file-static / removed; writers publish into the station table. |
| `json_payload.cpp`, `api_info.cpp`, `lora_payload.cpp`, `oled_screens.cpp`, `ph_live.cpp`, `records_store.cpp`, `hist_sample.cpp`, `alarms_run.cpp`, `wx_upload.cpp`, `metrics.cpp`, `influx.cpp`, `wifi_mqtt.cpp`, `loxone*.cpp` | Read the station table (K3); the free outputs on `out_collect` (K10–K17). |
| `src/out_collect.{h,cpp}`, `src/out_names.{h,cpp}` (new) | K10, K11. |
| `src/value_meta.*`, `value_out.*`, `mapping_defaults.*` | v2, `OutBit`, `mdOutDefault`, `VM_STATION`; `voCollect` removed. |
| `src/ha_rf.cpp`, `value_ha.cpp`, `ha_groups.h` | Folded into one discovery on `out_collect` with `haUniqueKey` (K13); `ENTITIES` names → `out_names`. |
| `src/out_fields.{h,cpp}` (new), `extra_values.*` (removed), `wx_formats.*`, `awekas.*`, `custom_upload.*` | K14, K18. |
| `src/alarms.*`, `alarms_run.cpp` | K20 / K21. |
| `src/net_sensor.*`, `net_run.cpp`, `net_json.h`, `rf_sensors*.cpp` | K22; JSON / plain no longer in the radio table. |
| `src/value_pool.*`, `value_read.cpp`, `units.*` | `VQ_UV_INDEX`, `inUnit` conversion. |
| `src/vsensor.*`, `vs_run.cpp` | Nothing stored; UI only (K19). |
| `src/config.{h,cpp}`, `config_sanitize.cpp`, `storage_layout.h`, `settings_backup.cpp`, `settings_reset*.cpp` | New keys and formats (table above), `cmOldKeysCommit()` once the new key is stored, reset clears them. |
| `src/params.cpp` | Parameters 45–49 / 54 on `StationValue`; nothing else. |
| i18n | Tab *Sources*, overview texts, group headings, tree texts (*Received sensors*, *System values*, *Like MQTT*, *goes to*), dashboard texts (automatic title, *history will be switched on*, *Show on the dashboard*, preview), wind parts, field labels per target, alarm status texts, network kind / input unit, K23 hint, quantity *UV index*. Removed: extra-value texts, value-source texts, key field texts, alarm field texts that went. |
| Docs | `docs/settings.md` (tab structure, outputs, field tables), `docs/values.md`, `docs/network-sensors.md` (no key fields), `docs/alarms.md`, `docs/home-assistant*.md` / MQTT topic docs, `docs/metrics*.md` (new names), `docs/api/openapi.yaml` + `alarms.schema.json`, README API notes, `CHANGELOG` (ivo section: `/metrics` names, alarm API, network sensor keys, Loxone values); `doc_links.test.js` anchors. |

**Concurrency**

- **Station table:** single writer (loop task) through `SeqBox::Write`. Readers (web, upload, MQTT, history) copy one snapshot of ≈ 200 B; no lock.
- **`OutRefs`, value metadata, wind parts:** under `TablesGuard` (level 2). Writers are the web task (POST, restore) and the boot. The field bind cache is rebuilt under `TablesGuard`, then copied out. The `FieldWindow`s are a leaf under `wxMutex` (level 3): `pushCycle()` resolves first, releases `TablesGuard`, then takes `wxMutex` — never the other way round (U12 order, checked by the host shims).
- **`out_collect`:** per item an entry copy (`lsForEach`, `RfBox`, `vrdRead`); no lock is held while the writer formats or publishes. MQTT / HA run on the MQTT task, Influx on the upload task, `/metrics` on the web task.
- **The HA announced set** belongs to the MQTT task only (loaded at connect, saved there).
- **Alarm rules:** `alarmsLock` (level 1) as today. Resolving a rule's reference takes `TablesGuard` inside it (allowed order).
- **Network sensors:** `netApply()` writes the pool only (pool writer mutex); no radio-table writer for JSON / plain any more.

**RAM / stack**

- **PSRAM:** value metadata 9.8 KB (was 2.4), `OutRefs` ≈ 7 KB, `FieldWindow`s ≈ 9 targets × 32 fields × 16 B = 4.6 KB (the 8 `Agg` go), the HA announced set 2 KB.
- **Internal RAM:** the station snapshot ≈ 200 B; −`ExtraValues` copies on the upload task; −`Config::extraSrc` (136 B); +`windPartRef` (66 B).
- **Web task (low point 6.7 KB):** `VALS` and the trees are streamed into `HtmlOut` from per-entry copies (one `LogicalSensor` ≈ 60 B + one `RfBox` pointer + one `VrdKeyList` on the heap, as `valueSelect` does now). No whole-table copy, no `JsonDocument` for the page data. HA discovery documents use the PSRAM allocator (as now). The agent records the web / MQTT / upload stack lows (`/api/info` `stackFree`) before and after sessions B and C on the V4.
- **Flash:** −82 hand discovery calls, −`ENTITIES` code, −`metrics` / `influx` hand families, −`extra_values.cpp`, −`Agg` / `Reading` code; +tables. Expected smaller overall.

**Tests**

- New `firmware_stationtable.cpp`: rows ↔ `StationKey` order, publish / read / snapshot, types and formatters, no torn read (threads), UV / wind validity in one place.
- New `firmware_outcollect.cpp`: effective mask (entry, `outSet`, defaults per owner class and output), station rows first, received-only switch, status rows, a new value off by default, default mapping per output clears only its bit.
- New `firmware_outnames.cpp`: every legacy name of the preset is unique per output; HA unique IDs / config topics of the preset **equal a fixture captured from the old code** (station + 2 ★ + board chips + I²C extras).
- **Output identity** (extends `test/fixtures/unify/`, captured before the first commit of session C): `/api/data`, MQTT `data` and `rf/<cid>`, HA discovery set, Influx lines, Loxone lines — byte-identical with the preset. `/metrics` gets a new fixture (K15).
- New `firmware_outfields.cpp`: each target table (ids unique, defaults valid refs, quantity masks), `mdFieldRef`, `OutRefs` pack / unpack / damaged, resolver (station, sensor form, single value, `auto` n-th rule against the old `extraResolve` results for a fixture radio table, indoor without Auto).
- `firmware_wxformats.cpp` / `firmware_awekas.cpp` / `firmware_wxupload*.cpp`: `FieldWindow` means, max, vector mean, counter last; each target's output with default fields **equals the old output** for a fixture cycle sequence.
- `firmware_alarms.cpp`: `ALR4` round trip, `AS_VALUE` on station refs and sensor values, `AS_STATUS` each field, templates.
- `firmware_netsensor.cpp`: flattening, dot keys, clash suffix, limit, plain `+` topics, input unit conversion, JSON slot not in the radio table, status listing.
- `firmware_srcbind.cpp` / `firmware_srclive.cpp`: wind parts (speed only, + gust, + direction), wind / rain / UV from pool values (per-cycle sample, counter reset / wrap), K23 refusal.
- `firmware_configmigrate_outputs.cpp`: every item of *Migration*, old keys kept until commit, idempotent second boot, backup conversion.
- **Settings page size:** a host test renders the page with the K26 fixture and asserts < 150 KB and every section ≤ 8 KB (no grep guard: a real render).
- Dashboard JS (pattern `dashboard_spark.test.js`): automatic title, auto colour, third-unit detection, ↑ / ↓ moves, preview request URL.
- `i18n.test.js`, `doc_links.test.js`, `api_contract.test.js` follow. New tests registered in `test/firmware_runtime.test.js`.

**Cut into commits — 5 agent sessions** (Sonnet builds, Opus reviews each session). Every commit builds for V4 and keeps `node --test test/` green. **Stored-format commits** are marked **[SF]**: each carries its own migration and keeps the old keys (rollback by flashing the previous build works until the first save), so none must be flashed without its migration — they are in the same commit.

*Session A — page layout and dashboard editor (flash-safe):*
1. Tabs: *Sources* tab, sections moved, GNSS → Basics, *Newly received / hidden* block, DS18B20 assignment under *Bus and board*, *Computation* block in *Values* (station group rows + computed groups moved), `valuesrc` box removed (alias anchor), overviews for *Sources* and *Outputs*, grouped collapsible output sections; i18n; doc anchors.
2. Dashboard editor K25 (+ `chart_page.h` anchors); JS tests.
3. Page slimming K26 (`VALS`, client-side value list / VS / network / computed rows, quantity select by key K7); page-size test; measure on the test node.

*Session B — station table, enums, value selects (flash-safe):*

4. `station_table` + K4 rows, globals removed, UV / wind validity once, readers switched; output fixtures byte-identical. **Built (4c-2/7, /8):** the UV choice is made once in `srcCompute()` (`SrcValues::uvIndexValid` / `uvIndex`); `StationSnap` (`SrcValues` + `PathValues base` + `rainTotalMm`) in one `SeqBox`, written through `stUpdate()`, read by `stSnap()`; `StationSnap::windOk()`. **Not built (moves to session C, where the outputs read the rows):** the K4 row extension (`StationKey` enum, the 15 extra rows, text formatters) and `COMP_STATION` moving into `station_table.cpp` — the loose globals are gone, the table itself is still the named struct.
5. `SrcGroup` → `StationValue` (K5). **Built (4c-2/5).**
6. `valueSelect` in station rows (lazy), virtual sensors (K19), computed template inputs, dashboard curves; `VQ_UV_INDEX` (K24). **Built (4c-2/9):** the virtual sensor fields are value selects (`data-st`: the station's values are offered too, `station.rain_total` is a row now), `VQ_UV_INDEX`; station rows, alarms, template inputs and dashboard curves were done in 4c-2/3 and /4.

*Session C — free outputs on one path:* **Built (4c-2/10 – /13), in a reduced form:** K4 rows complete (/10); value metadata v2 with `outSet` / `outMask` per output, `VM_STATION`, `VM_MAX` 256, `out_names` (the wire names = today's output = `mdOutDefault`), migration from the v1 blob `vmeta` to `vmeta2` (/11); the free outputs read the selection but the **hand-written code stays as the preset** instead of being folded into one generic path: MQTT / Loxone take the deselected fields out of the whole document (`out_filter`, `/api/data` stays whole), HA gates its named entities and rf entities (unique IDs unchanged, so `haUniqueKey` / `haann` were not needed yet), InfluxDB gates its main and `_rf` fields, `/metrics` is on the Prometheus names (/12); selection trees, *Default mapping*, *Like MQTT*, badges (/13). **Not built:** folding the hand code (82 entity calls, `ha_rf` `ENTITIES`, `value_ha`, the Influx hand lines, `addRfSensorJson`, `voCollect`) into `outForEach`; `haUniqueKey` + `haann` replacing `harfids` / `haSeen`; `HA_SYSTEM[]` switch; one topic per value (`mqttPerValue`); the *Received sensors (not ★)* switch (`outRxMask`); board entries beyond the 24 (`LS_BOARD_MAX`); board values (`sky`, `co2` ...) have no name in the tables, so they follow the generic path only. **Session C3 (4c-2/16 – /18):** golden fixtures of every free output for two configurations (`test/fixtures/outputs_golden/`, captured before the fold; HA sections compared sorted by topic) with the node device's discovery moved to `ha_discovery.cpp` behind a publish callback (/16); the selection tree as a real tree with drawn lines and +/− expanders, ★ sensors without a reading listed again (/17); Home Assistant from tables (`ha_entities.cpp`: `HA_NODE`, `HA_SYSTEM`, one unit table, templates, `haUniqueKey` used by the node, ★ and value paths; `ha_rf` names of fixed keys from `out_names`) (/18). **Session C4 (4c-2/20 – /21):** the history cell on one line and `net1` .. `net4` as the default custom ID of network entries (/20); InfluxDB main / `_rf` lines on `RF_KEYS` + `out_names` with the line's field order in its own table (`INFLUX_MAIN`, `INFLUX_RF`: the order is a wire format), `addRfSensorJson()`'s fixed keys through `rfJsonFixed()` (names from `out_names`, conversion / rounding per key; the interleaved non-key fields - rainToday, solar, lightning statistics, leak, pm4 - stay hand code), golden fixtures `c_rf_all` / `c_rf_all_imperial` of a sensor with every key captured before the fold, the Home Assistant *System values* switch (`Config::haSystemEn`, default on) (/21). **Decisions of 2026-12-07 and what they became (4c-2/23 - /25):** (1) *One walk:* the contract of the outputs is the **value table order** (station rows, then the value table in its order). `outForEach(bits, walk, f)` is the one walker: `OW_NAMED` adds the values written under a fixed name (per-value MQTT), `OW_NO_NUMBER` keeps selected values without a current number (Home Assistant stays announced), the pool is read only for the number; `voCollect()` is gone, `OutList` is a collector over the walk; golden fixtures byte-identical (/23). (2) *Board values with HA names:* `onBoardName(output, entry, key)` / `onBoardOfHa()` (chips and PCB inputs by entry; INA219 / INA226 both deliver the power values: one deselected is enough), `vmDefaultOut()` decides today's output by the entry; the node's board entities follow the board value's selection, default = today's set (/24). (3) *`haann`:* one stored set (NVS blob `haann`, PSRAM copy, <= 512 entries of 35 B: kind, flags, owner, entity key - what the config topic needs, not a hash) for the node's entities, a ★ sensor's entities and the selected values (`ha_announced.{h,cpp}`). Rule: **an announced entity stays wanted until explicitly unwanted** (deselected, function / system switch / source off, sensor or value deleted), never because a sensor, group or chip is silent or not received since the start: the node entities announced because a value group / I2C chip was seen carry the flag `HAF_SEEN`, which replaces `haseen` (the groups-seen byte) and the RAM-only `i2cSeen`; a source set to Off forgets its group. The rf path stores the entities per sensor (replaces `harfids`; an entry `*` stands for every entity of an owner and comes from the conversion), a deselected entity is removed though the sensor has not sent the value since the start; the value path removes what is stored but no longer selected - also after a restart, also for a deleted sensor. Conversion: the first run after the update reads the old keys (groups byte, announced list), announces / removes exactly as before and stores; the old keys are erased only after the first successful save of the new form (rollback-safe, like 4f); host test from config B's old state (`firmware_outputs_golden.cpp`: same entities after a restart, nothing announced removed, seen stays seen, Off forgets) and `firmware_haann.cpp` (/25). **Still open:** one topic per value is built; the *Received sensors* switch is built; board entries beyond the 24 (`LS_BOARD_MAX`) and HA names for the I/O-block values beyond the table above are not.

7. **[SF]** Value metadata v2 (`OutBit`, `outSet`, `VM_STATION`, `VM_MAX` 256, `inUnit` field) + migration; `out_names`, `out_collect`, `mdOutDefault` (pure, tests); fixtures captured **before** this commit.
8. Telemetry writer with filters (`/api/data`, MQTT, Loxone, K12 / K17), one-topic-per-value option.
9. **[SF]** HA on the path (K13, `haann` + migration from `harfids` / groups), hand discovery code and `ha_rf` / `value_ha` folded.
10. InfluxDB (K16) and `/metrics` (K15) on the path; `voCollect` removed.
11. Output trees in *Outputs*, *Like MQTT*, default mapping per output, *Values* badges (K8).

*Session D — fixed outputs and alarms:*

12. `out_fields` tables + `OutRefs` store + resolver + `mdFieldRef` (additive, pure, tests).
13. **[SF]** `wx_upload` on fields (`FieldWindow`, all 8 networks + Ecowitt upload), field tables UI, `extraSrc` / `extra_values` removed + migration.
14. **[SF]** Alarms K20 / K21 (`ALR4` + migration, UI, API schema).

*Session E — network sensors and wind parts:*

15. **[SF]** K22 / K23 / K6: network slots without keys (`netsens2` + migration incl. `valueKeyRenamed` and the station ref rewrite), JSON / plain out of the radio table, input unit, wind parts and pool wind / rain / UV for the station.
16. Docs, CHANGELOG / release-note lines (`/metrics`, alarm API, network keys, Loxone values, HA unchanged), final page-size and stack measurement. **Flash the test node** (Rannungen) after this commit; check against a pre-update capture: HA entity list (no new / lost entities), MQTT `data`, Influx lines, one weather network upload, an alarm, a network sensor, the dashboard editor.

Commits 7–10 should not be flashed one by one on the field node (7 alone is safe; 8–10 change outputs — flash after 11). 13 and 14 are each safe alone.

**Decisions on the open questions (2026-12-07, all recommended answers accepted)**

- **Q1** Yes: station wind / rain / UV from single pool values now (K6; lifts 4c-1 D3 and 4g Q14).
- **Q2** Yes: `/metrics` to the Prometheus convention now, old names replaced (K15).
- **Q3** Yes: `/api/data` stays unfiltered (the read contract); only MQTT / Loxone are filtered (K12).
- **Q4** Yes: Loxone is a free output with its own tree (K17).
- **Station sub-groups in the selection tree (session C2, one table, `OB_SG` in `include/out_tree.h`):** *Temperature and humidity* = temp, hum, dew, feels, vpd, cloudbase, temp_trend; *Wind* = wind, gust, dir, wind_10m, gust_10m, dir_10m, bft, dir_text, wind_run_today; *Rain* = rain, rain_day, rain_1h, rain_24h, rain_rate, rain_total, rain_yesterday, rain_week, rain_month, rain_year, rain_event, last_rain, rain_event_start; *Statistics* = temp_min_today, temp_max_today, gust_max_today, sun_today, sun_yesterday; *Warnings* = warn_frost, warn_fog, warn_sultry. Not listed (pressure, light, UV, solar, pressure tendency, weather trend) stay directly under the station node.
- **Q5** Board entries now (`LS_BOARD_MAX` 24 → 32, if the stored table blob allows it; to be checked in session C), not HA / MQTT *System values*.
- **Q6** Yes: a sensor's tree switch is a UI convenience only; new values later follow the output default (off).
- **Q7** Yes: quantity `uv_index` now (K24).
- **Q8** Yes: input unit per network value (K22).
- **Q9** Yes: generic `FieldWindow` (same numbers as today); 4e may switch the default to `.avg10m`.
- **Q10** Yes: `extraSnowZeroMm` stays as the snow field's parameter.
- **Q11** Yes: one *Received sensors (not ★)* switch per output, default today's.
- **Q12** Yes: system entities are a fixed table with one switch per output, not values.
- **Q13** Yes: one MQTT topic per value as an option (default off, not retained).
- **Q14** Yes: automatic chart title = the quantity name if all curves share one, else the names joined.
- **Q15** Accepted: without JS the new tables are shown read-only (the dashboard editor and the alarms already need JS).

### Step 4e design

*Design 2026-12-08 (Opus), for the maintainer's decision; open questions with recommended answers at the end.* Goal (concept: [Kinds and views](#kinds-and-views)): every value offers the **views of its kind** under one name form `<id>.<key>.<view>`, in formulas, placeholders, value references, charts, alarms and every output. The station is the predefined computed group: its stateful values (rain sums, the 10-min wind, the pressure tendency, today's extremes, sunshine) **become views of `station.*`**, and the stores that hold them today (rain statistics, records, sensor totals, the WMO wind ring, the history) are the **backing store** of those views, not a second tracker. Complete, no light version.

**Findings in today's code** (`7cd330f`)

- **The kind is stored and partly used:** `ValueKind` (`value_meta.h`: measurement / counter / direction / wind speed) per value (`vmKind()`; computed definition, network value metadata, `RF_KEYS` kind, `COMP_STATION` column). Used only by the history aggregation (4f H4: vector mean, counter = sum of increases via `hcCounterStep()` in `hist_cfg.cpp`, its own `HcCounter` state in `hist_sample.cpp`) and the `FieldWindow`s of `wx_upload`.
- **Views are parsed, not served:** `nameParse()` / `vrParse()` accept `<cid>.<key>.<view>` and `@iid.key.view` (`VR_VIEW_LEN` 16); `valueRead()` (`ph_live.cpp`) answers only `.age`, every other view is "no value". The station branch of `nameParse()` copies everything after `station.` into `key` (a view is not split off). `station.` is parsed by hand in 12 places (`names.cpp`, `hist_cfg.cpp`, `alarms.cpp` ×2, `alarms_run.cpp`, `out_fields.cpp` ×3, `out_fields_run.cpp` ×2, `web_api.cpp` ×2); `out_fields.cpp` recognises the WMO wind by the text suffix `_10m`. Station refs refuse views (4c-1 D2), `hcRefParse()` refuses them (4f H3, `HIST_REF_LEN` 33).
- **The station's stateful values are 23 rows of `COMP_STATION`** (`station_table.cpp`, `StationKey` = the wire order of the outputs, `out_names.cpp STATION[]` indexed by it), each read by its own code in `ph_live.cpp phStationLookup()` / `extraRow()`:

  | Row today | Read from (the backing store) |
  |---|---|
  | `wind_10m`, `gust_10m`, `dir_10m`, `bft` | `wxDailyStats().wind10` = the WMO ring (`WindRing` for the board anemometer, `srcRfWind(…, 10 min)` for radio), pulse-weighted |
  | `ptend3h`, `ptend_text`, `weather_trend` | `historyAgo("station.qnh", 3 h)` (`derived_now.cpp`) |
  | `temp_trend` | `historyAgo("station.temp", 1 h)`, K, **not** converted for °F |
  | `rain_1h`, `rain_24h` | `historySum("station.rain", …)` |
  | `rain_day`, `rain_yesterday`, `rain_week` / `_month` / `_year`, `last_rain`, `sun_today` / `_yesterday`, `wind_run_today`, `rain_event`, `rain_event_start` | `RainRecord` (`rain_stats.h`: today / yesterday by local day, ISO week / month / year, pending while the clock is unknown, start values typed in; RTC RAM + NVS blob v3, 84 B, written at most hourly) |
  | `temp_min_today`, `temp_max_today`, `gust_max_today` | `Records` today (`records.h`; also humidity, QNH, rain rate; NVS) |
  | `rain` (the cycle's increase), `rain_rate`, `rain_total` (since the start) | the station snapshot (`StationSnap.base`, `rainSinceStartMm()`); `rain_rate` = `rainRateFor()` (`main.cpp`: the path window when ≥ 5 min, else the rolling 5-min rate) |

- **Per-sensor counters exist twice:** `sensor_totals` (★ rain total and LDS01 heater count, reset-free across battery change and restart, start value, NVS `lstotal`) and `rf_stats` (RAM, ≤ 12 sensors incl. received-only: rain today / 1 h, strikes today / 1 h / last strike, the 10–20-min rate for the WN20 rain gain); `rfSensors[]` reads `rainToday`, `rain1h`, `lightningToday`, `lightning1h`, `lastLightning` from `rf_stats` (lost at a restart).
- **Stored places that name station rows:** `histvals` (locked `station.rain_rate`), the tier blobs (column ref `station.rain_rate`), `dash` (rain-rate chart), `alarms4` (`station.ptend3h` / `rain_day` / `rain_1h` / `rain_rate` from the 4c-2 migration and the storm template), `orefs` (only non-default fields), computed formulas (`station.*` allowed, 4g Q7), virtual sensor sources (`station.*` offered since 4c-2/9), `{station.…}` placeholders, `vmeta2` entries of owner `VM_STATION` (output bits by row key). The output defaults (`out_fields.cpp F_ST`, `mdOutDefault`, `mdHistory`, `mdDashboard`) are code. The built-in template names (`rain_day`, `wind_10m`, `ptend3h`, … `PH_LIVE_NAMES`) are a separate vocabulary.
- `chart_page.h` names `station.rain_rate` in `STATION_FIELDS`, `STATION_UNITS`, `LABEL_KEYS`, `GROUP_REFS`; `history_json.cpp` (`format=1`) maps it to `rainRate`.

**Decisions**

| # | Decision | Reason |
|---|---|---|
| V1 | **One view table** `src/views.{h,cpp}` (pure, `constexpr`): `enum ViewId : uint8_t` (0 = none) and per view `{name, kinds (bit mask), backing class, result rule, HA state_class}`. The views (concept table + V2): <ul><li>**measurement** and **wind speed:** `avg10m` `avg1h` `min_today` `max_today` `min24h` `max24h` `trend1h` `trend3h` `age`; wind speed also `gust10m`</li><li>**counter:** `total` `delta` `rate` `10m` `1h` `24h` `today` `yesterday` `week` `month` `year` `last` `age`</li><li>**direction:** `avg10m` (vector mean) `age`</li></ul> Result rule: same quantity (avg, min, max, sums, periods, total, delta, gust); `rate` = quantity per hour (`precipitation` → `precipitation_rate`, else *number* with unit `<unit>/h`); `trend*` = a difference (new `PK_TEMP_DELTA` in `units.*`: × 1.8 for °F, no offset; pressure / speed linear as today); `last` = epoch (type time, like `last_rain`); `age` = seconds. A view not offered for the value's kind is not a name (parser refuses it; the formula error names the kind's views). | One closed list: 1 byte in every store, one place for parser, UI, HA, history rules. |
| V2 | **Additions to the concept list:** `trend1h` (needed for today's `temp_trend`); wind speed gets the measurement views (min / max today, 24 h: "highest gust today" is `station.gust.max_today`). Nothing else. | Every stateful station row must have a view; no view without a user. |
| V3 | **Counter semantics.** The **bare value** of a counter is its reading as delivered (★ radio rain: the reset-free total of the sensor entry as today, `rfRainTotalOut`; a network meter: the meter reading). `total` = the node's **reset-free running total** (persistent, start value settable); `delta` = increase in the last measurement cycle; `rate` = increase per hour over the last cycle, over at least the last 5 minutes (the `rainRateFor()` rule, so `station.rain.rate` equals today's `rain_rate`); `10m` / `1h` / `24h` sliding sums; `today` … `year` by local calendar (ISO week, Monday), with the clock unknown increases wait in `pending` and go into today at the first known day (the `RainRecord` rule); `last` = UTC time of the last increase. **Reset handling, one rule** (`counter.h`, moved from `hist_cfg.cpp hcCounterStep`): first reading = baseline (restored from the store after a restart, so a meter's rise while the node was off counts); `cur ≥ last` → `cur − last`; `cur < last` → with a wrap modulus (strikes 256) `cur + wrap − last`, else a reset (battery change, meter restart): increase = `cur`. A source that computes its own increase (radio rain through the rain filter with gap spreading and the restart cap, the station's rain / sunshine / wind run) feeds the **increase** instead of the reading (`ctAddIncrease`), so nothing is counted twice. | Concept: a reset causes no jump. One rule for all counters; the radio-specific filters stay where they are. |
| V4 | **Backing classes** (column of V1): <ul><li>**cheap** (always, every value, no switch): `age`, `min_today` / `max_today` (+ time), all counter views except `10m` / `1h` / `24h`</li><li>**window** (switched on per value, V6): `10m`, `avg10m`, `gust10m`, and — when the value is not recorded — `1h`, `24h`, `avg1h`, `min24h`, `max24h`, `trend1h`, `trend3h`</li><li>**history** (the value is recorded and has no window): `1h` / `24h` (sums of a counter column), `avg1h` (fine-tier means), `trend1h` / `trend3h` (`historyAgo`), `min24h` / `max24h` only from **band** columns</li></ul> Rule: **one source per view** — a window, when the value has one, serves all its views; else the history what it holds; else the view has no value (and the UI says why, V13). | Concept: cheap views always, sliding windows only for values with history or switched on; no view with two answers. |
| V5 | **Cheap state** `ViewCheap` (measurement: min, max, their epochs, ymd; 24 B) in an array **parallel to the pool slots** (index = slot, a per-slot allocation epoch from `value_pool` resets it when the slot is reused) plus one row per station base row; each entry in a `SeqBox`. RAM only; at boot a recorded value's `min_today` / `max_today` is primed from today's fine / hourly buckets (band columns, else means). Station `temp` / `hum` / `qnh` / `gust` (and `rain.rate` max) take them from `Records` (V9), not from `ViewCheap`. | Few bytes per value; no NVS wear for every value; the station's persisted extremes stay where they are. |
| V6 | **Windows** `src/view_window.{h,cpp}` (pure ring + device table): one ring per switched-on value, three resolutions: 10 × 1 min, 12 × 5 min, 24 × 1 h. Bucket by kind: measurement / wind speed `{Σv, n, min, max}` (16 B, max = gust for `gust10m`), counter `{Σ increase}` (4 B), direction `{Σsin, Σcos, n}` (1-min part only). Cost: measurement / wind 736 B, counter 184 B, direction 120 B. Sliding sums / means over the buckets covering the span (the oldest bucket weighted by its overlap); a window younger than its span answers over what it holds (as `WindRing::stats`). Switched on by a tick **Sliding views** per value in the Values tab (`vw_<iid>_<key>`, station `vw_station_<key>`), stored as the list `ViewCfg` (refs, ≤ `VW_MAX` 96), budget **`VW_BUDGET` 48 KB PSRAM** (8 KB without PSRAM); a save over the budget refuses the newly ticked ones (listed), keeps the rest (4f H6 pattern). **Defaults** (`mdViews()` in `mapping_defaults`): the `rain` and `strikes` values of ★ sensors (for the `rfSensors[]` hour sums, V11). RAM only; a recorded value's 5-min / 1-h parts are primed from the history at boot. | Concept wording ("switched on per value, counted in the memory budget"); same tick-plus-budget pattern as the history. |
| V7 | **Counter store** `src/counter_store.{h,cpp}` **replaces `sensor_totals`**: entries `{internalId, key, feed (increase / reading), radioId, lastRaw, rawKnown, total, CounterPeriods}` (≈ 88 B), `CT_MAX` 96, PSRAM; every counter-kind value of a table sensor gets an entry at its first reading (★ radio rain and the LDS01 heater count keep their restart-catch-up rule: `stRain()` / `stHeat()` become the radio feed functions). `CounterPeriods` (`counter.h`, pure) is `RainPeriods` + `RainDaily`'s counter part generalised (today, yesterday, week, month, year, pending, last, keys) — **one calendar algorithm** for every counter. NVS blob **`ctotals`** v1, ≤ 96 × 88 B ≈ 8.4 KB, written by the `rainSaveDue()` rule (change + hourly / day change / before a planned restart). The start value field of a ★ sensor sets `total` (as today the total). Full store → that value has no counter views and cannot be recorded (Values tab says so). | Maintainer: sensor totals are the backing store of the views, not a second tracker; the totals of ★ sensors keep their meaning. |
| V8 | **The station's three counters keep their store:** `RainRecord` **v4** = three `CounterPeriods` (rain, sunshine s, wind run m) + rain event + pending, RTC RAM + NVS (≈ 180 B). So `station.sun` and `station.wind_run` get every counter view (sunshine this month is new). Written under the new key `rainrec4`; the v3 blob (`rainrec`) is **written alongside** from the same data while the migration exists (frozen encoder in the migration file), so a rollback finds current totals. | RTC RAM survives soft restarts without NVS writes (low-power mode); one algorithm (V7), two stores. |
| V9 | **The station is a group of base rows; its stateful rows become named views.** `COMP_STATION` keeps **every `StationKey` row in today's wire order** (byte-identical outputs), but a row is now `(base key, view)`: <ul><li>base rows: `temp hum press qnh wind gust dir uv lux dew feels vpd cloudbase bft rain solar dir_text ptend_text weather_trend rain_event rain_event_start warn_*`, plus new counter rows **`sun`**, **`wind_run`** (appended, no wire names: not in today's output)</li><li>named views and their backing: `wind_10m` → `station.wind.avg10m`, `gust_10m` → `station.wind.gust10m`, `dir_10m` → `station.dir.avg10m` (WMO ring); `ptend3h` → `station.qnh.trend3h`, `temp_trend` → `station.temp.trend1h` (history); `rain_1h` / `rain_24h` → `station.rain.1h` / `.24h` (history); `rain_day` → `station.rain.today`, `rain_yesterday`, `rain_week` / `_month` / `_year` → `.yesterday` `.week` `.month` `.year`, `last_rain` → `station.rain.last`, `sun_today` / `sun_yesterday` → `station.sun.today` / `.yesterday`, `wind_run_today` → `station.wind_run.today` (`RainRecord` v4); `temp_min_today` / `temp_max_today` → `station.temp.min_today` / `.max_today`, `gust_max_today` → `station.gust.max_today` (`Records`); `rain_rate` → `station.rain.rate` (the station snapshot, V3 rule); **`rain` (the cycle's increase) → `station.rain.delta`; `rain_total` → `station.rain`** (the bare counter = its reading, V3)</li></ul> Each named view keeps its **existing reader** (`extraRow()` etc., unchanged numbers). A view of a station row that is not named (e.g. `station.hum.max24h`, `station.sun.month`) goes through the generic engine (V4: Records / `RainRecord` first, then window / history / cheap). `bft`, `dir_text`, `ptend_text`, `weather_trend`, `rain_event*`, `warn_*` stay base rows (derived from values: concept, "computed values stay own values"). | Maintainer decision (station = predefined computed group, stateful values = views); the wire order and every reader stay, so outputs need no fixture change. |
| V10 | **Old row names: migrated, not kept.** The canonical name is the view (`station.rain.today`); the old spellings are an **alias table** `ST_VIEW_ALIASES[]` (`config_migrate_views.cpp`, removed with the migration), read only by the loaders (V20) and the `nameOldSpelling()` hint (a typed `station.rain_day` is refused with *write `station.rain.today`*, U9 rule). The wire names (HA unique IDs / entity keys, JSON `rainToday`, Influx `rain_today`, LoRaWAN) come from `out_names` by `StationKey` and **do not change**. | One name per value (no permanent aliases), but nothing visible outside the settings changes. |
| V11 | **`rf_stats` shrinks to the radio input side:** the WN20 rain gain's recent rate and the `rfSensors[]` fields of **received-only (○)** sensors. For **★** sensors `rainToday` / `rain1h` / `lightningToday` / `lightning1h` / `lastLightning` are the views `rain.today` / `rain.1h` / `strikes.today` / `strikes.1h` / `strikes.last` (persistent: they survive a restart now — CHANGELOG line). The default window tick (V6) keeps `1h` available without history. | No second tracker for ★ sensors; the ○ sensors are not in the pool (4c-1 D14), so they keep the small RAM statistics. |
| V12 | **Names everywhere.** One parser for the station part: `stRefParse(text, StRef{row, base, view})` in `station_table.cpp`, used by `nameParse()` (station branch splits key / view), `vrParse` callers, `hcRefParse`, alarms, out fields (the `_10m` suffix test becomes the view test `avg10m` / `gust10m`), web forms — the 12 hand parsers go. `nameParse()` / `vrParse()` validate the view against V1 for the value's kind (`vmKind()`; station: the row's kind). **Where views are allowed:** formulas (also station views; a view of a computed value reads the previous cycle, V18), placeholders `{garten.rain.today:.1}`, alarm refs, out-field refs, virtual sensor sources, MQTT / HA / InfluxDB / `/metrics` / Loxone selection, history (V15), charts (curves of recorded refs only, as 4f). **Not allowed:** station source refs (`sv_*`, wind parts) — 4c-1 D2 stays (a station value from a 10-min mean would hide its own window). `VR_VIEW_LEN` 16 stays (longest view `min_today` 9). | The grammar exists; this makes it mean something in every field. |
| V13 | **UI.** <ul><li>**Value selects** (`valueSelect`, lazy, `VALS`): after picking a value, a small **view select** appears (— current value — / the kind's views from the `VIEWS` table emitted once, ≈ 0.5 KB); the stored ref gets `.view`. Picking a window view of a value without window and without history shows *Sliding views will be switched on (0.7 KB)* and ticks the value's `vw_` field by script (K25 pattern).</li><li>**Values tab:** per row the tick *Sliding views* with its cost, the budget line *Windows: 9 of 48 KB · 12 of 96*; an expander **Views** per row that fetches `GET /api/views?v=<ref>` and lists every view with its value and source (*window* / *history* / *records* / *rain statistics*), or why there is none (*needs sliding views or history*, *clock not set*).</li><li>**Station group** (Values → Computation): the named views are listed under their base row (rain: today, 1 h, 24 h, yesterday, week, month, year, rate, last) with their values; the old row names are gone from the page.</li><li>**Output trees:** a value node expands to its views (children, lazy), each a switch; station sub-groups (`OB_SG`) list the named views under their base (Rain → rain → today …).</li></ul> | Views are picked where values are picked; the page weight stays bounded (views are not in `VALS`). |
| V14 | **Outputs of views.** Selection per view in a new table **`ViewMeta`** `{iid, key, view, outMask, outSet}` (37 B, `VWM_MAX` 128, PSRAM, `TablesGuard`, NVS blob `vwmeta` v1); default of a named station view = today's output (`mdOutDefault` by `StationKey`, as now), of every other view = off. Free outputs on the one walk (`outForEach`): station named views stay in their place and names (preset byte-identical); other selected views: <ul><li>MQTT / API telemetry: a separate object `views{"<cid>":{"<key>":{"<view>":v}}}` (no dotted keys, no type change of `values{}`); one topic per value: `<prefix>/sensors/<cid>/<key>/<view>`</li><li>HA: unique ID `<client>_val_<iid>_<key>_<view>`, name *garten rain today*; state_class by V1: bare counter and `total` → `total_increasing`, `today` … `year` → `total_increasing` (HA treats the drop at the period start as a new cycle), sliding sums / `delta` / `rate` / avg / min / max / trend → `measurement`, `yesterday` → none, `last` → `device_class: timestamp`, `age` → `duration` (diagnostic)</li><li>InfluxDB value line: tag `view=<view>`</li><li>`/metrics`: label `view="<view>"` on the quantity family (gauge; the bare counter stays `_total`); the station named views appear as `value="rain",view="today"` (name change, release note one sentence)</li><li>Loxone: `<cid>_<key>_<view>`</li></ul> `/api/data` stays as it is (the read contract; 4c-2 Q3); every view is readable through `GET /api/views?v=<ref>[,<ref>…]` (public like `/api/history`, `docs/api/openapi.yaml`). | Views reach every output the same way values do; nothing changes in the preset. |
| V15 | **History of views:** a recorded ref may carry a view from the set `rate`, `avg10m`, `gust10m`, `trend1h`, `trend3h` (charts of rain intensity, WMO wind, pressure tendency); the others are refused (derivable: the chart sums / the band / the value itself). `HIST_REF_LEN` 33 → `VR_TEXT_MAX` (50); the `histvals` rows and the tier columns are length-prefixed (no layout change). The sampler reads views through `vwRead()`; **counters are recorded from the counter store's `delta`** (the sampler's own `HcCounter` state goes: one counter state per value). Locked station set: `station.rain.rate` replaces `station.rain_rate`; `station.rain` stays (a counter column holds increases, so its content is unchanged). | "History of views" without a second recording path. |
| V16 | **Weather networks and LoRaWAN:** the field defaults (`F_ST`) become the named views (`station.wind.avg10m`, `station.rain.today`, `station.qnh.trend3h`, …) — same numbers; `FieldWindow` stays (it aggregates between uploads; a WMO view is taken as it is, as today). LoRaWAN reads the same `StationKey` rows (step 5 maps slots). | Same output, names follow. |
| V17 | **Engine and reading.** `vwRead(owner, key, view, float& v, uint32_t& atMs)` (owner `VM_STATION` for station rows) dispatches by V4 / V9; `nameRead()` (`ph_live.cpp`) calls it for any view (the `.age` special case goes into it). The ref → target resolution `{owner, key, view, backing, slot / window / store index}` is cached per generation (`lsGen()`, `vpGeneration()`, `histCfgGen`; 4c-1 D11 pattern). | No text parsing per read. |
| V18 | **Ticks** `viewsCycle(VC_SENSORS)` before `compCycle(CP_A)` (table sensors' readings: cheap state, counter reading-feed steps, windows) and `viewsCycle(VC_DERIVED)` after `compCycle(CP_REST)` (station rows, computed values), both before `histCycle()`. Once per base cycle; local date once per cycle (`gViewYmd`, atomic); readers roll copies lazily to the current date (a read just after midnight shows today = 0, yesterday = the old today, `rf_stats` pattern). A formula reading a view of a **computed** value sees the previous cycle (documented). | One writer pass per cycle on the loop task, fresh for the consumers that follow. |
| V19 | **Concurrency:** writers on core 1 (loop task: `viewsCycle`, the radio increase feed, the station counters in `wx_upload`'s cycle). Web task: start values and counter resets (`ctMutex`), window configuration after a save (`vwMutex`). Readers (web, upload, MQTT, loop): `ViewCheap` by `SeqBox` copy (no lock); counter store entry copied under **`ctMutex`** (leaf, level 3; replaces the `StGuard` spin lock); a window view computed under **`vwMutex`** (leaf, 46 buckets, µs, no copy); history views through `historyMutex` (leaf). `vwRead()` takes **one** leaf at a time and never holds `TablesGuard` while taking one (the resolver copies its target under `TablesGuard` first) — U12 order, checked by the host shims. Named station views use their existing paths (`stSnap()` `SeqBox`, records snapshot, `wxDailyStats()` under `wxMutex`). | The documented lock order; nothing blocking in a `portMUX`. |
| V20 | **Migration, rollback-safe until the first save** (4c-2 guarantee, without new keys for the text stores): <ul><li>**Alias-on-load:** every loader of a store that can hold station names (`compvals` formulas, `alarms4`, `orefs`, virtual sensor sources, custom upload / alarm text / OLED templates, `histvals`, `dash`) passes its texts through `cmViewNames()` (`ST_VIEW_ALIASES` → canonical) in RAM; the stored bytes stay untouched. `vmeta2` entries of `VM_STATION` with a renamed key → `ViewMeta` rows in RAM (`vmeta2` untouched).</li><li>**The one ambiguous name** `station.rain` (old: the cycle's increase; new: the reading) is rewritten to `station.rain.delta` in value contexts (formulas, placeholders, alarms, out fields, virtual sensors) only while the marker **`vwnm`** is 0; in history / chart refs it stays (a counter column holds increases either way).</li><li>**Commit:** after the first successful settings save, `cmViewsCommit()` writes **`vwnm` = 1 first**, then every affected store from RAM, then `vwmeta`; a power cut in between leaves old texts that the aliases (independent of the marker) still read — only an old formula with the per-cycle `station.rain` would read the total (accepted: practically unused).</li><li>**History tier blobs:** until the commit, `historyExport()` writes the column ref of a renamed locked value in its old spelling (`station.rain_rate`), so the previous build still imports it; `historyImport()` maps old spellings through the aliases.</li><li>New keys `ctotals`, `rainrec4`, `vwcfg`, `vwmeta`: the old keys `lstotal`, `rainrec` stay and are **written alongside** (frozen encoders) while the migration exists; `lstotal` → `ctotals` and `rainrec` v3 → v4 converted once at boot when the new key is missing.</li><li>**Settings backup:** a 4.0.x / earlier-ivo file goes through `cmViewNames()` before the POST (version stays 3).</li></ul> | Maintainer: rollback-safe; one conversion table; the unavoidable meaning change of `station.rain` is gated and bounded. |
| V21 | **Built-in template names stay** (`{rain_day}`, `{wind_10m}`, `{ptend3h}` …, `PH_LIVE_NAMES`): they read the same backing as the named views (one reader per row), documented as the short form of `{station.rain.today}` etc. | Custom-upload templates of 4.0.x users keep working; they are a vocabulary, not a second value. See Q7. |

**Storage changes**

| Data | Before | After | Key | |
|---|---|---|---|---|
| Counter totals | `lstotal` (★ rain / heat, 26 B × 32) | counter store, 96 × 88 B, periods per counter | `ctotals` (`lstotal` converted once, then removed) | **[SF]** |
| Rain statistics | `RainRecord` v3 (84 B) | v4: 3 × `CounterPeriods` + event (≈ 180 B) | `rainrec4` (+ v3 alongside) | **[SF]** |
| Window ticks | — | `ViewCfg` refs, ≤ 96 | `vwcfg` | new |
| View output bits | `vmeta2` `VM_STATION` rows by old key | `ViewMeta` 128 × 37 B | `vwmeta` | new |
| Names in texts / refs | old station row names | canonical views, at the commit | (same keys) + `vwnm` | **[SF-text]** |
| Recorded refs | `HIST_REF_LEN` 33 | 50 (length-prefixed rows) | `histvals` | text |

**Affected places**

| Place | What happens |
|---|---|
| `src/views.{h,cpp}` (new, pure) | V1 table, `viewByName`, `viewOffered(kind, view)`, result quantity / kind / type, HA state_class. |
| `src/counter.h` (new, pure), `rain_stats.*` | V3 step rule, `CounterPeriods` (roll, add, pending, start values, pack); `RainRecord` v4 on it, v3 decode kept. `hist_cfg.cpp hcCounterStep` removed. |
| `src/counter_store.{h,cpp}` (new), `sensor_totals*` (removed), `rf_sensors_data.cpp` | V7; radio feed through `ctRadioRain` / `ctRadioHeat`; settings start values. |
| `src/view_window.{h,cpp}` (new), `src/view_cheap.cpp` (new), `src/view_read.cpp` (new) | V5, V6, V17, V18; `/api/views` builder. |
| `src/value_pool.*` | per-slot allocation epoch; `vpForEachUsed` for the tick. |
| `src/station_table.*`, `computed.h` | V9 row = (base, view), `sun` / `wind_run` rows, `stRefParse`, `stKeyIndex(base, view)`. |
| `src/ph_live.cpp`, `names.cpp`, `value_ref.cpp` | V12 parsing / validation; `valueRead` → `vwRead`; station views by row. |
| `src/hist_cfg.*`, `hist_sample.cpp`, `history.cpp`, `history_json.cpp`, `mapping_defaults.*`, `dash_cfg.cpp` | V15; `station.rain.rate` in `mdHistory` / `mdDashboard`; `format=1` maps it to `rainRate`. |
| `src/records*.cpp`, `wx_upload.cpp`, `derived_now.cpp` | backing readers exposed to `vwRead` (no new tracker); sunshine / wind run into `RainRecord` v4. |
| `src/rf_stats.*`, `json_payload.cpp`, `web_api.cpp` (status rows) | V11. |
| `src/out_names.*`, `out_collect`, `ha_entities.cpp`, `influx.cpp`, `metrics.cpp`, `loxone_lines.cpp`, `json_payload.cpp` | V14 (`views{}`, view entities / lines / labels); preset unchanged. |
| `src/value_meta.*` + new `view_meta.*` | V14 `ViewMeta`, `TablesGuard`. |
| `src/out_fields*.cpp`, `alarms*.cpp`, `vs_run.cpp`, `computed*.cpp` | V12 / V16 names; `_10m` test → view; alarm station list canonical. |
| `src/config.cpp`, `storage_layout.h`, `settings_backup.cpp`, `settings_reset*.cpp`, `src/config_migrate_views.cpp` (new) | V20; new keys; reset clears them. |
| `src/web_api.cpp`, `include/vals_table.h`, `include/out_tree.h` | V13; `VIEWS` table; `vw_` ticks + budget; Views expander; tree children; `OB_SG` by (key, view). |
| `include/chart_page.h` | `station.rain_rate` → `station.rain.rate` (4 maps). |
| `src/main.cpp` | V18 ticks; counter store / window load and save hooks. |
| i18n | view names (13 + 9), *Sliding views*, cost / budget, *Views*, sources of a view, reasons, *will be switched on*, `sun` / `wind_run` row names, the old-spelling hint. Removed: the 23 old row labels that became views (reuse where the text fits). |
| Docs | `docs/values.md` (kinds, views, counter rules, station names), `docs/settings.md` (Values tab, ticks), `docs/design/formula-language.md` (views), `docs/home-assistant*.md` (view entities), `docs/metrics*.md` (`view` label), `docs/api/openapi.yaml` (`/api/views`, `views{}` in MQTT docs), `CHANGELOG` (station names, ★ rain / lightning today survive a restart, sunshine / wind run periods, `/metrics` labels). |

**RAM / stack**

- **PSRAM:** `ViewCheap` 512 × 28 B ≈ 14 KB; windows ≤ 48 KB (budget); counter store 8.4 KB; `ViewMeta` 4.7 KB; `ViewCfg` 96 × 50 B ≈ 4.8 KB; resolution cache 96 × 40 B ≈ 4 KB. Total ≤ 84 KB.
- **Internal RAM:** ≈ 0 new (station `ViewCheap` rows in PSRAM too); the `sensor_totals` table goes (its entries move into the PSRAM counter store); RTC RAM +96 B (`RainRecord` v4).
- **Stack:** `vwRead` ≤ 200 B (one counter entry copy 88 B or a bucket loop); `viewsCycle` walks slots with one `VpSample` + one `ViewCheap` copy (< 300 B, loop task); `/api/views` streams through `HtmlOut` / `ChunkedPrint` (no `JsonDocument`). Measure loop / web / MQTT lows (`/api/info stackFree`) before and after on the V4.
- **Time:** `viewsCycle` ≤ 512 seqlock reads + ≤ 96 window updates per cycle: < 2 ms (measure; debug log once a minute like the radio scheduler).
- **Flash / NVS:** + ~15 KB code; `ctotals` ≤ 8.4 KB, written hourly at most (wear as the rain record).

**Tests**

- New `firmware_views.cpp`: V1 table (names unique, kinds, result quantity / PhKind, HA classes), parser forms per kind (`garten.rain.today` ok, `garten.temp.today` refused, digits-first views after a name, station views split, old row names refused with hint).
- New `firmware_counter.cpp`: step rule (baseline, increase, reset to 0 and to a lower value, wrap 255 → 3 = 4, restore after restart counts the rise), `CounterPeriods` (day / ISO week over New Year / month / year roll, pending while the clock is unknown, start values, gap of several days clears yesterday) — the `firmware_rainstats.cpp` cases kept on top of it.
- New `firmware_counterstore.cpp`: increase vs reading feed (no double count for ★ rain), ★ radio restart cap kept, battery re-bind keeps the total, full store, pack / unpack / damaged, `lstotal` conversion and dual write.
- New `firmware_viewwindow.cpp`: sums / means / min / max / gust / vector mean (350° + 10° = 0°) per resolution, partial overlap weighting, young window, priming from history, budget refusal.
- New `firmware_viewread.cpp`: one source per view (window > history > none), history-served `1h` / `24h` / `avg1h` / `trend*` / band min / max, cheap min / max today with day roll and lazy reader roll, slot reuse resets, `rate` = `rainRateFor()` for station and a counter (≥ 5 min rule), every named station view equals its old row value (fixture cycle sequence).
- `firmware_outputs_golden.cpp` / `test/fixtures/outputs_golden/`: **byte-identical** for the preset (both configurations); new fixture lines only for selected views (`views{}`, view entities, Influx tag, `/metrics` labels incl. the station named views' new labels). `firmware_metrics.cpp` fixture updated (named in the commit).
- `firmware_rfstats.cpp` (○ only), `firmware_api.cpp` / `api_contract.test.js` (`/api/views`, `/api/data` unchanged, `format=1` `rainRate`), `firmware_histcfg.cpp` (allowed views, ref length 50), `firmware_history.cpp` (counter columns from `delta`, no boot loss), `firmware_alarms.cpp` (view refs), `firmware_outfields.cpp` (defaults on views, `_10m` rule gone), `firmware_configmigrate_views.cpp` (aliases in every store, `station.rain` context rule and `vwnm`, commit order, power cut between marker and stores, history export spelling before / after the commit, `rainrec` v3 → v4, backup), `firmware_names.cpp`, dashboard JS tests (`station.rain.rate`), `i18n.test.js`, `doc_links.test.js`. Registered in `test/firmware_runtime.test.js`.

**Cut into commits** (Sonnet builds, Opus reviews; each builds for V4 and keeps `node --test test/` green; **[SF]** = stored format, carries its migration and keeps the old keys):

1. **Groundwork, pure, flash-safe:** `views.*` (V1 / V2), `counter.h` (V3 rule + `CounterPeriods`; `rain_stats` on it with v3 behaviour unchanged; `hcCounterStep` moved), `stRefParse` + the 12 hand parsers replaced (no grammar change yet: views still refused where they are today), `PK_TEMP_DELTA`; tests views / counter / rainstats.
2. **Engine, flash-safe:** `ViewCheap`, windows (RAM, `vwcfg` + `mdViews` defaults, new key only), `vwRead` / resolution cache / ticks (V17 / V18), `nameRead` views, `/api/views`; formulas, placeholders, alarms and out fields accept views of **sensor** values (V12, without station renames); tests viewwindow / viewread.
3. **[SF] Counter store and rain record:** `counter_store` replaces `sensor_totals` (`ctotals`, `lstotal` written alongside), `RainRecord` v4 (`rainrec4`, v3 alongside) with `sun` / `wind_run`, history counters from `delta`, `rf_stats` reduced (V11); CHANGELOG line; tests counterstore / history / rfstats.
4. **[SF-text] Station named views:** V9 rows, `station.rain` / `.delta` semantics, `station.rain.rate` (V15: views in history refs, `HIST_REF_LEN` 50), defaults (`F_ST`, `mdHistory`, `mdDashboard`, alarm station list, `OB_SG`), `chart_page.h`, `format=1`; migration V20 (aliases, marker, commit, export spelling, backup); golden fixtures byte-identical. Flash only with this commit's migration (it is in it); rollback works until the first save.
5. **Outputs of views:** `ViewMeta` (`vwmeta`, new key; `VM_STATION` rows moved in RAM, written at the commit), `views{}` / per-value topics / HA view entities / Influx tag / `/metrics` label / Loxone; trees with view children; fixtures for selected views; `/metrics` fixture updated.
6. **UI:** view select after every value select, *Sliding views* tick + budget, Views expander, station group listing named views, history tick for the allowed views; docs, CHANGELOG, i18n 5 languages; page-size test (< 150 KB stays).

**Flash the test node after 6**; check against a pre-update capture: HA entity list (nothing new / lost), MQTT `data`, Influx lines, one weather-network upload, the rain statistics and records across the update, a ★ rain sensor's `rainToday` across a restart, the dashboard rain-rate chart, a formula with `gh.temp.avg1h`, and a rollback to the previous build before the first save.

**Decisions on the open questions (2026-12-08, all recommended answers accepted)**

- **Q1** `station.rain` = the reading (running total since the start); the cycle's increase = `station.rain.delta` (gated by `vwnm`).
- **Q2** The pressure tendency is `station.qnh.trend3h`.
- **Q3** `trend1h` added; wind speed gets the measurement views.
- **Q4** `rain_rate` becomes `station.rain.rate` (generic `rate` rule); history may record `rate` / `avg10m` / `gust10m` / `trend1h` / `trend3h`.
- **Q5** Windows are switched on by a tick per value (script ticks it when a view is picked); no hidden allocation.
- **Q6** `rf_stats` only for received-only (○) sensors and the WN20 gain; ★ fields come from views (persistent).
- **Q7** Built-in template names (`{rain_day}` ...) are kept as the short vocabulary.
- **Q8** Sunshine and wind run are station counters with all period views (`RainRecord` v4).
- **Q9** `/metrics`: views as a `view` label, station named views as `value="rain",view="today"`.
- **Q10** Generic `min_today` / `max_today` in RAM only, refilled from the history at boot when recorded.
- **Q11** No glitch filter for generic (network) counters; a drop and return counts as a reset.
- **Q12** Rollback until the first save (V20), `lstotal` / `rainrec` written alongside while the migration exists.
- **Q13** Budget 48 KB / 96 windows (8 KB without PSRAM).
- **Q14** `/api/data` without views; views via `/api/views` and the outputs.

### Step 5 design (LoRaWAN)

*Design 2026-12-10 (Opus), on the maintainer's decisions of 2026-12-08 (below as M1–M8); open questions with recommended answers at the end.* Goal (concept: [LoRaWAN](#lorawan)): the fixed slots of the binary payload take any value of their quantity, up to 8 custom fields carry any value with a quantity code, the decoder names them, the settings page shows size and airtime live, and the TTN network sensor receives the custom fields. Built solid, without extras: LoRaWAN is rare among users (M7).

**Maintainer decisions (2026-12-08, fixed)**

- M1 The default payload stays **exactly v4**, byte for byte; v5 only when a fixed slot is remapped or a custom field is on.
- M2 Fixed slots get a value reference (default = today's content), only values of the **same quantity**.
- M3 Up to 8 custom fields: 1-byte quantity code + 2-byte value, fixed scaling per quantity; a 4-byte variant for counters / big totals; too big for the data rate → custom fields dropped from the back.
- M4 Decoder: generic by quantity code (`custom1: {quantity, value}`) **plus** a node-generated name table at the top of the decoder; without or with a stale table the values still arrive under generic names.
- M5 Live calculator in the browser (size, airtime SF7–SF12, 1 % duty cycle at the interval, TTN 30 s/day, warning at SF12 with the remap tip); its field table from the same source as the encoder, host-tested against the encoder.
- M6 The receive side (network sensor *Universal Weather Node via TTN*) decodes v5 with custom fields in every setup, per slot (normally one LoRaWAN UWN): generic by code, names from the table if present.
- M7 LoRaWAN is rare; solid, no extras.
- M8 No field configuration by downlink, no parallel payload formats.

**Findings in today's code** (`cc08432`)

- `encodeBinary()` (`payload_binary.cpp`) is hand-written: per group flag of `Measurements` it writes the fields in ascending bit order (checked: the code order is the bit order 0–41), sizes and scales only in the code. `BIN_FIELD_COUNT` = 42 → the mask needs at most 6 bytes; `uint64_t` mask. `BIN_MAX_SIZE` 96.
- `dropNextGroup(Measurements&)` is shared by CayenneLPP and binary (order: debug, AUX pulses, AUX analog, sources, light, UV, wind 2, fan speed, output power, I/O status, Victron, LiPo, DS18B20 #2 / #1 / #0, temperature/humidity/pressure, rain, wind). `docs/lorawan.md` lists it without *sources* / *light* (doc slip, fixed with this step).
- `Measurements` is already in **output units** (imperial bit 6 of the status byte: °F, inHg ×100, in ×1000, mph; metric wind km/h or m/s by bit 7).
- `chirpstack/decoder.js` refuses `version > 4` ("unsupported binary protocol version") — an old decoder therefore fails loudly on v5 instead of mislabelling. It is embedded by `tools/version.py` (`include/decoder_js.h`) and served by `/decoder` (portal and web server, `portalSendDecoder()`).
- Every value the slots carry already exists as a value: station rows (`station.temp`, `qnh`, `press`, `wind`, `dir`, `uv`, `lux`, `rain` …), board entries (`ds1.temp`, `battery.volt`, `aux.volt` / `pulses` / `pulses_total`, `wind2.*`, `fan.rpm`, `victron.batt_v` …, `board_publish.cpp`).
- The fixed outputs already have the whole machinery: `out_fields.{h,cpp}` (one `OfField` table per target, quantity mask, default ref), the `orefs` store with only non-default entries, `ofReadRef()` (station snapshot + value reader, freshness), `renderFieldMapping()` / `valueSelect()` and the POST loop over `of<target>_<field>`. `OF_FIELDS_MAX` 40, `OF_REFS_MAX` 224.
- TTN receive (`net_sensor.cpp`): `netTtnFilter()` whitelists 9 keys of `decoded_payload` (+ units, battery flag, signal); `netTtnExtract()` fills `VsValues` only — **no pool values** from TTN today. `netValueMeta()` gives the sender's meaning only for `NET_FMT_UWN`.
- RadioLib's band tables (`LoRaWANBand_t::payloadLenMax[]`, `dataRates[]`) hold the per-DR limits of every region; the node already asks the stack for the current limit before each uplink.

**Decisions**

| # | Decision | Reason |
|---|---|---|
| L1 | **One field table** `BIN_FIELDS[BIN_FIELD_COUNT]` in new `src/payload_fields.{h,cpp}` (pure, index = bit, `static_assert` on the count): `{id, decoder key, width (U8, U8X2, U16, I16, U32), scale metric, scale imperial, unit class (none / temp / press / wind / rain / rain rate), quantity mask, kind, drop group, remappable}`. The drop order is a list of groups `BIN_GROUPS[]` (name, members), today's order. Sizes, the calculator, the encoder, the drop logic and the slot UI read only this table. | "Same source" (M5) by construction instead of by convention. |
| L2 | **Table-driven encoder.** `binFromMeasurements(m) → BinValues {double v[42], v2 (fan duty of the U8X2 field), uint64_t present, uint8_t status, version, custom[8]}` holds every v4 quirk (wind direction without NaN check, humidity u8 ×2 clamped, AUX pulses clamped at 65535, UV index capped at `UV_INDEX_REPORT_MAX`, Victron CS / ERR only when ≥ 0, `double` keeps the u32 totals exact). `encodeBinaryValues(bv, out)` walks the table. `binDropNextGroup(bv)` clears a group's bits. `encodeBinary(Measurements)` / `encodeBinaryFitted` stay as thin wrappers (tests, callers unchanged). CayenneLPP keeps `dropNextGroup(Measurements&)`; a test checks both drop orders name the same groups. | The v4 bytes are proven equal by a frozen oracle (tests), and slot overrides become one assignment instead of new flags in `Measurements`. |
| L3 | **v5 layout:** `[5][mask 1–6 bytes][fixed fields as v4][custom mask: 1 byte][per present custom field: code 1 byte + value 2 or 4 bytes]`. The custom part is left out entirely when no custom field is present in this uplink (the decoder reads it only while bytes remain). Custom mask bit n = custom field n+1, so a stale field in the middle does not shift the numbering. | Remap-only v5 costs 0 bytes; a configured but absent custom field costs nothing; custom fields cost no fixed-mask bytes (bits 42+ would need mask bytes up to the 7th: +4 bytes for a station whose fields end at bit 14). |
| L4 | **When v5:** decided by the **configuration**, not per uplink: some fixed slot holds a reference other than its standard content or *off*, or some custom field is set. **Off** for a fixed slot is not a remap: the slot is simply absent, payload **stays v4** (old decoders handle a missing field). | M1. Off is the cheapest airtime saver and needs no decoder change. |
| L5 | **The code byte:** bits 0–6 = quantity code, **bit 7 = 4-byte value**. The width is on air, so a decoder that does not know a code (newer firmware) still skips it correctly and reports the raw number. Quantity code = **`VpQuantity` ordinal** (already append-only: stored indices stay). `LW_QUANTITIES[VQ_COUNT]` = `{exp10, mul, signed}` (value = raw × mul / 10^exp10) with `static_assert(… == VQ_COUNT)`: a new quantity cannot be added without its wire scaling. Value = `raw / 10^exp10` (exp10 may be negative); encoding rounds and **clamps** to the width's range (as v4), NaN / stale = bit clear. | One byte, self-describing width, no second quantity list to keep in step. |
| L6 | **Custom fields are always metric** (the unit of `VP_QUANTITIES`), independent of the imperial bit; the decoder labels the unit from the code. Pool values and station rows are metric already, so no conversion on either side. | One rule per code (M3 "fixed scaling"); the receiving node converts nothing. (Q1) |
| L7 | **Fixed slots: no on-air remap signal.** A remapped slot keeps its encoding, scale, unit class and quantity, so its number decodes correctly under the generic key (`ds18b20_2_c` = a temperature in the status byte's unit). The value is converted to the slot's output unit (`temperatureForOutput()` … by the unit class) before encoding. Its meaning comes from the name table. | The slot keeps its quantity (M2), so the decoder needs no flag; bytes saved. |
| L8 | **Which slots are remappable** (31 of 42): every slot that carries one measured value. Not remappable: status (6), the five debug fields (15–19), I/O status (20), heater / fan duty (24, two values), value sources (33), Victron charge state / error (38, 39: codes). Quantity per slot = the quantity of its content (temperature: 11–14; pressure: 9, 10; humidity: 8; wind speed: 1, 2, 29, 30; direction: 0, 28 = number **and kind direction**; precipitation: 4, 5; precipitation rate: 3; voltage: 7, 21, 26, 31, 36; current: 27, 35; power: 37; UV index: 32; illuminance: 34; percent: 41; number: 22, 23, 25, 40). A *number* slot takes any value of quantity number (expert user, GIGO). | M2; the same quantity check the other fixed outputs use. |
| L9 | **Slots and custom fields are the fixed output `OFT_LORAWAN`** of `out_fields`: one `LW_FIELDS[]` table = the 31 slot rows (id, quantity, kind from `BIN_FIELDS`, default **`fixed`**) + `c1`…`c8` (all quantities, default `""` = off). New keyword **`fixed`** = "the slot's standard content as in v4", valid only in rows with the new flag `OFF_LORA_SLOT` (`ofRefValid`). Stored in `orefs` (non-default entries only). `OF_FIELDS_MAX` stays 40 (39 rows; the table check exists), `OF_REFS_MAX` 224 → 264 (blob max ≈ 17 KB < 32 KB). The 4-byte choice of a custom field: `Config::lwWide` (u8, bit n = `c<n+1>`, NVS `lwwide`). | Store, validation, reset, prune, value selects, POST and backup exist; LoRa adds rows and one byte. |
| L10 | **Runtime:** `buildBinaryPacket()` = `binFromMeasurements(currentMeasurements(pv))` → `lwApply(bv)`: one `orefsTargetRefs(OFT_LORAWAN)` copy; per slot with a non-`fixed` reference: `""` clears the bit, else `ofReadRef()` (fresh value → converted by the unit class → set, else clear); per custom field with a reference: code = the value's quantity (the helper the alarms use, `alarmRefQuantity()`, moved to `value_read` as `vrdRefQuantity()`) \| bit 7 from `lwWide`, value through `ofReadRef()`; version per L4. Values read at the uplink, no windows (a slot's default keeps today's own wind window of the LoRa path). `BIN_MAX_SIZE` 96 → 144 (96 + 1 + 8 × 5 = 137). | One read per uplink on the main loop; nothing cached that could go stale. |
| L11 | **Drop order:** `debug` → **`custom 8` … `custom 1`** → today's order. A remapped slot drops with its slot's group. The status page / log names them (`custom 3`). | M3 "from the back"; the custom fields are the user's extras, the station and power values go last as today. (Q2) |
| L12 | **Decoder** (`chirpstack/decoder.js`, still one file, ES5): accepts versions 1–5; v5 = v4 parsing + the custom part; a table `UWN_QUANTITIES[code] = {key, unit, exp10, signed}` (keys = `VP_QUANTITIES` keys: `voltage`, `temperature` …). Output per custom field: `custom<n>: {quantity, unit, value}`; unknown code: `{quantity: "code_<c>", unit: "", value: raw}`. **Name table** at the top, between fixed markers: `// UWN-NAMES-BEGIN` … `var UWN_NAMES = {};` … `// UWN-NAMES-END`. Applied **additively** at the end of `parseBin()`: for each entry `generic key → name` whose generic key is in the result, `result[name] = value` and, for a custom field, `custom<n>.name = name`. No generic key is ever removed or renamed. | M4. A stale table can at worst add a wrong extra name, never hide a value; existing integrations keep their keys. |
| L13 | **Generated names:** from the stored reference, shown form flattened: `@iid.key[.view]` → `<custom ID>_<key>[_<view>]` (`vpMakeKey` rules), `station.<key>[.view]` → `station_<key>[_<view>]`; a clash gets `_2` … `_9`; only remapped slots and custom fields get an entry. `src/lw_names.{h,cpp}` (pure: refs + a resolver callback → block text, JS string escaping). | Names never go on air (concept); readable, valid JSON keys. |
| L14 | **Served decoder:** `/decoder` (portal and web server, `portalSendDecoder()`) streams `DECODER_JS` up to `UWN-NAMES-BEGIN`, the generated block, the rest after `UWN-NAMES-END`. `GET /decoder?names=1` returns only the block (for the *Copy* button). The file in the repo keeps the empty table. | One decoder for everyone; the node's copy carries its names. |
| L15 | **Receive side** (TTN slot, live MQTT and storage poll alike): `netTtnFilter()` also whitelists `custom1`…`custom8` (`quantity`, `value`, `name`). `netTtnExtract()` gains a `NetExtra&` out: per `custom<n>` with a numeric `value` an entry with key = `vpMakeKey(name)` when a valid name is present, else `custom<n>`, and the quantity `vpQuantityByKey(quantity)` (unknown → number). `NetValue` gets a `uint8_t quantity` (`VQ_COUNT` = not given; JSON slots leave it). The entries travel the existing way (net box → `netApply()` → `vpPut()`), `convertInputs()` skips TTN like UWN (metric on air). `netValueMeta()` answers for TTN slots from a per-slot RAM map `{key, quantity}[8]` written by `netApply()` — the sender's meaning, like UWN. `NET_ERR_NO_VALUES` only when neither the 9 fixed keys nor a custom field arrived. | M6: decodes through the decoder's generic part, whatever the table; per slot, so any number of LoRaWAN UWNs. |
| L16 | **CayenneLPP ignores the field configuration.** With payload format CayenneLPP the section says "binary format only" and the slot table is hidden (`DepScope` on `payfmt`). | M8: no parallel formats. |
| L17 | **No migration.** New feature: no `orefs` entries for `OFT_LORAWAN` = v4 exactly as today; `lwwide` missing = 0. The backup carries `of<lorawan>_*` like the other targets plus `lwwide`. | — |

**Wire quantity table** (code = `VpQuantity` ordinal; value = raw / 10^exp; 2-byte range shown, 4 bytes = the same scale in i32 / u32)

| Code | Quantity | Unit | exp | Signed | 2-byte range / step |
|---|---|---|---|---|---|
| 0 | number | – | 2 | yes | ±327.67 / 0.01 |
| 1 | temperature | °C | 1 | yes | ±3276.7 / 0.1 |
| 2 | humidity | % | 1 | no | 0–6553.5 / 0.1 |
| 3 | pressure | hPa | 1 | no | 0–6553.5 / 0.1 |
| 4 | voltage | V | 2 | yes | ±327.67 / 0.01 |
| 5 | current | A | 2 | yes | ±327.67 / 0.01 |
| 6 | power | W | 0 | yes | ±32 767 / 1 |
| 7 | soil_moisture | % | 1 | no | 0–6553.5 / 0.1 |
| 8 | co2 | ppm | 0 | no | 0–65 535 / 1 |
| 9 | pm | µg/m³ | 1 | no | 0–6553.5 / 0.1 |
| 10 | illuminance | lx | 0, step 2 | no | 0–131 070 / 2 (4 bytes beyond) |
| 11 | percent | % | 1 | yes | ±3276.7 / 0.1 |
| 12 | wind_speed | m/s | 2 | no | 0–655.35 / 0.01 |
| 13 | distance | m | 2 | yes | ±327.67 / 0.01 (cloud base, wind run: 4 bytes) |
| 14 | absolute_humidity | g/m³ | 2 | no | 0–655.35 / 0.01 |
| 15 | vpd | kPa | 2 | no | 0–655.35 / 0.01 |
| 16 | precipitation | mm | 1 | no | 0–6553.5 / 0.1 (totals: 4 bytes) |
| 17 | precipitation_rate | mm/h | 2 | no | 0–655.35 / 0.01 |
| 18 | uv_index | – | 1 | no | 0–6553.5 / 0.1 |
| 19 | energy | kWh | 3 | no | 0–65.535 / 0.001; 4 bytes 0–4 294 967 kWh |

**Encoder interface** (`payload_fields.h`, pure)

```cpp
enum BinWidth : uint8_t { BW_U8, BW_U8X2, BW_U16, BW_I16, BW_U32 };
enum BinUnit  : uint8_t { BU_NONE, BU_TEMP, BU_PRESS, BU_WIND, BU_RAIN, BU_RAIN_RATE };
struct BinFieldInfo { const char* id; const char* decKey; uint8_t width; float scale, scaleImp; uint8_t unit;
                      uint32_t quantities; uint8_t kind; uint8_t group; bool remap; };
extern const BinFieldInfo BIN_FIELDS[BIN_FIELD_COUNT];
struct BinGroup { const char* name; uint64_t bits; };
extern const BinGroup BIN_GROUPS[];             // drop order; the custom fields are handled before index 1 (after debug)
struct LwQuantity { int8_t exp10; bool isSigned; };
extern const LwQuantity LW_QUANTITIES[VQ_COUNT];
constexpr int LW_CUSTOM_MAX = 8;
struct BinCustom { bool on = false, has = false; uint8_t code = 0; double v = 0; };   // code bit 7 = 4 bytes
struct BinValues { double v[BIN_FIELD_COUNT] = {}; double v2 = 0; uint64_t present = 0; uint8_t version = 4; BinCustom c[LW_CUSTOM_MAX]; };
size_t      binFieldSize(int bit);
size_t      lwPayloadSize(const BinValues& bv);  // = the encoder's length, from the table only
BinValues   binFromMeasurements(const Measurements& m);
size_t      encodeBinaryValues(const BinValues& bv, uint8_t* out);
const char* binDropNextGroup(BinValues& bv);     // "debug", "custom 8" … "custom 1", then today's groups
size_t      encodeBinaryFittedValues(BinValues bv, uint8_t* out, size_t limit, char* dropped, size_t droppedSize);
```

**UI** (Outputs tab, section LoRaWAN, `DepScope` `loraen=1` and binary format; values selects rendered from `VALS` as the other fixed outputs, K26)

- **Payload fields** (`<details>`, closed by default): one row per remappable slot — label (today's content, e.g. *DS18B20 #3*), size in bytes, a value select filtered by the slot's quantity (direction slots: kind direction) with *Standard (DS18B20 #3)* = `fixed`, the matching values, *Off*; the value now. *Default mapping* button (`data-defmap='of<lorawan>_'`).
- **Custom fields:** the used rows plus *+ Add* (the `FREE_SENTINEL` pattern); per row a value select (all quantities), *4 bytes* tick (`lwwide`), and the code's line from the table above (*voltage · 0.01 V · ±327.67 V*). The tick is never set automatically (no magic); the line shows the range so the user sees when 4 bytes are needed.
- **Tip line** (static): *Every custom field costs 3–5 bytes. A fixed slot of the same quantity that you do not need costs 2 and is known to every decoder — remap it instead.*
- **Calculator** (cached script `include/lw_calc_ui.h`, served like `views_ui.h`, no backend): page data `LWF` = per bit `[id, size, group]` and the custom sizes (from `BIN_FIELDS`), `LWNOW` = the present mask of `binFromMeasurements()` at render time (what the node would send now, before fitting), `LWG` = the group order, `LWDR` = the configured region's uplink data rates `[SF, BW, payloadLenMax]` from RadioLib's band table. The script follows the form live: slot select `fixed` → bit of `LWNOW`, a value → present (worst case), *Off* → absent; custom rows → 3 or 5 bytes. Shows: payload bytes (1 + mask bytes of the highest bit + fields + custom part); per SF7…SF12 the airtime (Semtech formula: 13 bytes LoRaWAN overhead, CR 4/5, preamble 8, explicit header, CRC, low-data-rate optimisation at SF11/12 125 kHz), fits / does not fit (`payloadLenMax`) and, when it does not fit, the groups `dropNextGroup` would leave out in order; the shortest interval at 1 % duty cycle (airtime × 100) and for TTN fair use (airtime × 86 400 / 30 s) against the interval field `uplinksec`, red when the interval is shorter. Notes: worst case (absent values cost nothing), MAC answers (FOpts) can take a few bytes. **Warning** when the payload does not fit at the slowest data rate: *Does not fit at SF12: custom fields would be left out. Remap unused fixed slots instead.*
- **Decoder:** the existing download (now with the names), plus *Copy names block* (fetches `/decoder?names=1`) and the hint *Paste the decoder again in TTN / ChirpStack after changing the fields; without the names block the values arrive as `custom1` … and under the slot names.*
- i18n: section / column titles, *Standard (…)*, *Off*, *4 bytes*, tip, calculator labels and warnings, copy button, hint, the LPP note (5 languages).

**Affected places**

| Place | What happens |
|---|---|
| `src/payload_fields.{h,cpp}` (new, pure) | L1, L2, L5, the interface above. |
| `src/payload_binary.cpp`, `payload.h` | Encoder on the table, v5 part, `BIN_MAX_SIZE` 144, `dropNextGroup` kept for LPP. |
| `src/lora_payload.cpp` | `buildBinaryPacket()` through `lwApply()` (L10); LPP unchanged. |
| `src/out_fields.{h,cpp}`, `out_fields_run.cpp` | `OFT_LORAWAN` (`"lorawan"`), `LW_FIELDS[]`, `OFF_LORA_SLOT`, keyword `fixed`, `OF_REFS_MAX` 264, `lwIsV5(refs)`. Windows: none for this target. |
| `src/config.*`, `config_sanitize.cpp` | `lwWide`, NVS `lwwide`. |
| `src/value_read.*`, `alarms*` | `vrdRefQuantity()` (moved `alarmRefQuantity()`). |
| `src/lw_names.{h,cpp}` (new) | L13; `portal.cpp` / `web_api.cpp` `/decoder` (L14). |
| `chirpstack/decoder.js` | L12. |
| `src/net_sensor.*`, `net_json.h`, `net_run.cpp`, `wx_upload.cpp` (`TtnFetch`, `ttnApply`, live message), `value_read.cpp` | L15. |
| `src/web_api.cpp`, `include/lw_calc_ui.h` (new) | UI. |
| Docs | `docs/lorawan.md` (v5 layout, code table, slots, names block, calculator, drop order incl. custom and the *sources* / *light* slip), `docs/network-sensors.md` (TTN custom fields), `docs/settings.md`, CHANGELOG (ivo). |

**Tests**

- **v4 byte-identical:** `test/payload_v4_oracle.cpp` = a **frozen copy** of today's `encodeBinary()` / `dropNextGroup()` / `encodeBinaryFitted()` (namespace `oracle`, never edited). New `test/firmware_payloadfields.cpp`: 200 000 seeded random `Measurements` (every group flag, imperial on / off, wind unit, NaN / ±inf / out-of-range / negative values, UV edges, u32 totals > 2²⁴) → `encodeBinary()` bytes == oracle bytes, and `encodeBinaryFitted()` at limits 11 / 51 / 115 / 242 → same bytes and same dropped list; plus a hand golden of the docs' 34-byte example.
- **Table == encoder:** for the same random cases and random v5 configurations (custom 0–8, widths, absent ones, remaps) `lwPayloadSize()` == encoded length; table invariants (index = bit, every non-remappable row has no quantity, every remappable row exactly one quantity (direction: number + kind), groups cover every bit exactly once, both drop orders name the same groups, `LW_QUANTITIES` complete).
- **v5 round trip** (`payload_roundtrip.test.js` extended): C++ encodes → `decoder.js` decodes: remap-only (= v4 bytes but version 5, same output plus `proto_version` 5), every quantity code in 2 and 4 bytes incl. negative / clamped / rounding, a middle custom field absent, unknown code (raw, width respected), truncated custom part → error; the JS `UWN_QUANTITIES` == the C++ table (dumped by the host binary). Old cases (v1–v4) unchanged.
- **Names:** new `test/firmware_lwnames.cpp` (generation, views, station rows, clashes, length, escaping; served decoder = file with the block replaced, markers exactly once in `decoder.js`); `decoder.test.js`: table applied additively, stale entry ignored, empty table = generic only.
- **Out fields:** `firmware_outfields.cpp`: `fixed` only in LoRa slot rows, quantity masks, `c1`…`c8` default off, `lwIsV5()` (off ≠ remap), `ofSet("fixed")` removes the entry, reset target.
- **Receive side, end to end:** new `test/lorawan_e2e.test.js`: host binary encodes v5 → `decoder.js` (with and without names) → wrapped as a TTN storage line and as a live MQTT message → host binary with `netTtnFilter()` + `netTtnExtract()` → fixed values, custom keys (`custom2` / the name), values and quantities; v4 payload → as today, no extras; an unknown quantity string → number.
- **Calculator:** new `test/lw_calc_ui.test.js` runs the script from `include/lw_calc_ui.h` with the table of the host binary: size == encoder length for random combinations; airtime 20 bytes → SF7 72 ms, SF9 247 ms, SF10 453 ms, SF12 1810 ms, 44 bytes → 108 / 349 / 657 / 2630 ms; duty / TTN intervals; the SF12 warning and the drop list.
- `firmware_netsensor.cpp` (filter / extract unit cases), `i18n.test.js`, `doc_links.test.js`, the settings page-size test; registered in `test/firmware_runtime.test.js`.

**Cut into commits** (Sonnet builds, Opus reviews; each builds for V4 and keeps `node --test test/` green)

1. **Field table, table-driven encoder, v5 on the wire, decoder** (pure, flash-safe, no behaviour change: nothing configures v5): `payload_fields.*`, encoder / drop on `BinValues`, `BIN_MAX_SIZE`, oracle + payloadfields tests, `decoder.js` v5 + quantity table + empty names block, round-trip tests, `docs/lorawan.md` v5 section (*update the decoder before you configure fields*). Q3's quantity, if accepted, lands here (appended `VpQuantity`, `VP_QUANTITIES` row, HA class).
2. **Configuration, runtime, names, receive side:** `OFT_LORAWAN` rows / `fixed` / `lwwide`, `lwApply()` in `buildBinaryPacket()`, `vrdRefQuantity()`, `lw_names` + `/decoder` with names, TTN custom fields into the pool with their quantity; tests outfields / lwnames / e2e / netsensor; `docs/network-sensors.md`.
3. **UI and docs:** the section, the calculator script, i18n 5 languages, `docs/settings.md`, CHANGELOG; calculator test, page size.

**Test with hardware after 3:** V4 test node with today's TTN decoder → v4 unchanged (compare a raw uplink before / after the update). Then: paste the new decoder with names, remap DS18B20 #3 → a board / radio temperature, add two custom fields (a voltage, a 4-byte counter) → TTN console shows `custom1/2` with names; the receiving node's TTN slot lists `custom…` / named values with quantity; force SF12 (ADR off, DR0) → custom fields left out in order, status page names them.

**Decisions on the open questions (2026-12-10)**

- **Q1** Custom fields are always metric (L6).
- **Q2** Drop order: `debug` → `custom 8` … `custom 1` → AUX pulses → … (L11, as recommended).
- **Q3** The `energy` quantity (kWh, exp 3, HA `energy`) is added now (`VQ_ENERGY`, series field `SF_P_ENERGY`, code 19); the Victron yield slot (bit 40) accepts energy or number.
- **Q4** Receiving-node key of a custom field = the name from the table when present, else `custom<n>` (L15).
- **Q5** *Off* of a fixed slot stays v4 (L4).
- **Q6 (changed)** The receiving node (*Universal Weather Node via TTN*) puts **all** decoded fields into the value pool as values - the 9 fixed keys as before and every other numeric field of `decoded_payload` (generic keys such as `ds18b20_2_c`, `custom<n>` / its name, `victron_*` ...) - with the quantity from the decoder output (`custom<n>.quantity`) or the key table, like the other network sensors that deliver all their values.
- **Q7 (changed)** Illuminance on air: 2 bytes with a **2 lx step** (0-131 070 lx), 4 bytes beyond; the fixed slot 34 stays a `u32` in lux (v4).
- **Q8** Region limits in the calculator come from RadioLib's band table (no own copy).

## To calculate / open

- Size of the value pool (values × name + metadata + last value) — PSRAM, internal RAM untouched.
- MQTT data message size (already ~3.7 KB) with a free tree; one topic per value as the alternative.
- Number of HA entities with many values (only selected ones get discovery).
- `VS_SRC_LEN` = 16 is too short for `pflanze1.soil_moisture.today` (28); longer names change the virtual sensor and computed sensor stored forms.
- **Renaming a custom ID:** formulas and placeholders store the name as text. Either they are rewritten on rename, or they store the internal ID and show the name.
- The presence mask is a `uint64_t` (64 fields); 41 + custom fields fit, more needs a wider mask.
- Loxone (`rf<slot>_temp`): free or fixed output?
- **TODO (step 4c-2) Loxone: computed values.** Loxone walks `rfSensors` of `/api/data`; computed groups are no longer in the radio sensor table, so their values (`<customId>_<key>`) are not sent to Loxone until Loxone becomes a free output reading the value pool (the `out` flag). Migrated values have the out flag on for that.
- **Concurrency of the value pool:** written by the radio task, the MQTT callback and the network task, read by the web server and the outputs. Nothing that can block inside a `portMUX` (lesson of the `lsUnlock` crash, 2026-12-05): an own mutex or a seqlock copy — Opus design and review.
- **Lookups:** names are resolved to indices once per configuration change and cached, not compared as strings every cycle.
- **Stored forms:** longer names (up to ~50 characters with a view) change the stored forms of virtual sensors, computed sensors, series and alarms — all through the migration, with tests.
- **Imperial units** hang on the quantity, one place for all values.
- **Internal RAM:** the pool goes into PSRAM; measured before and after with a full sensor set.

## Not changing

- The node stays a measuring station that receives directly; network sensors stay an explicit, labelled source type.
- No command frames, no raw send path (868 MHz policy); switching stays wired.
