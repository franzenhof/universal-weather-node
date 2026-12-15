# Station fields = predefined formulas with changeable inputs (TODO 53)

Status: agreed 2026-12-14 / 15; built step by step ([plan-4x.md C10](../plan-4x.md)): graph, levels, save checks, section in its own Settings tab *Station* (steps 1–4, released in 4.1.6), the derived fields as formulas with inputs / own value (step 5, `src/station_derived.h`; derived fields take base fields or sensor values as inputs, not other derived fields).

## Why

Gyvate (wsf #131) computed a UV index from `station.lux` and picked that formula as the station's UV source. The save
refused it (SVW_LOOP) and the old source stayed, without him noticing. The rule behind it is coarse: today a computed
value that reads *any* `station.*` may not feed the station (one hard-coded exception: the humidity may come from a
formula that reads only `station.temp`). UV from `station.lux` is no loop at all, the rule just cannot tell.

The cause is the fixed evaluation order of a cycle:

1. stage A: formulas that read no `station.*`
2. resolve the station values (`srcUpdateCycle`)
3. stage T: formulas that read only `station.temp`, then resolve again (the humidity may use one)
4. stage B: all other formulas

Every new legitimate case would need another stage. Instead the stages go: every value is a node of one dependency
graph, resolved in dependency order, and only real cycles are refused.

## The model

**Every `station.*` field has a predefined formula with named inputs - the default.** Per field the user either keeps
the predefined formula and changes its **inputs**, or sets **an own value** instead (any value: a sensor's value or an
own formula); the predefined formula's text itself is never edited. This is the mechanism the formula templates already have (`CompTemplate`, inputs `CI_TEMP`, `CI_HUM` ...,
the editor's input selects).

| field | predefined formula | inputs (default) |
|---|---|---|
| `station.temp` | `{t}` | t = **Auto** |
| `station.hum`, `press`, `uv`, `lux` | `{x}` | x = **Auto** |
| `station.wind` | `{w}` + gust + direction | w = **Auto** (gust / direction as today, `windPartRef`) |
| `station.rain` | `{r}` | r = **Auto** |
| `station.dew` | `dewpoint({t}, {rh})` | t = `station.temp`, rh = `station.hum` |
| `station.feels` | `feelslike({t}, {rh}, {w})` | `station.temp`, `station.hum`, `station.wind` |
| `station.vpd` | `vpd({t}, {rh})` | `station.temp`, `station.hum` |
| `station.cloudbase` | `cloudbase({t}, {rh})` | `station.temp`, `station.hum` |
| `station.qnh` | QNH: `qnh({p}, {alt})` · QFF: built in | p = `station.press`, alt = the station altitude (setting); QFF (setting) stays built in (12 h temperature) |

- **Base fields** (temp, hum, press, uv, lux, wind, rain) have one input: it **is** today's source select (Auto /
  board / a sensor / one value / a formula value / off). Storage unchanged (`stationRef`, `windPartRef`).
- **Derived fields** (dew, feels, vpd, cloudbase, qnh) get input selects; default = the other station fields, so they
  follow the station as today. New storage: about 12 references (~ 400 bytes NVS). No migration (defaults = today).
- **Auto** is an input value of the base fields only (first ★ sensor with a value, as today).
- **Own value** (derived fields): instead of the predefined formula the field takes one chosen value, e.g. a sensor
  that delivers the dew point itself, or an own formula (`mydew.dew`). One more reference per derived field.
- **One evaluation path (decided 2026-12-15):** a predefined field **is** a formula of the formula language, with its
  inputs put in, and the formula engine computes it like an own formula - not a separate C path in `derivedNow()`.
  What the page shows is exactly what is computed ("no magic"). The functions exist (`dewpoint`, `feelslike`, `vpd`,
  `cloudbase`, same C code); **new: `qnh(p, alt)`** (sea-level pressure, `seaLevelPressureHpa`), documented in
  formula-language.md and usable in own formulas too. QFF stays built in (12 h temperature of the selected source).
- The predefined formula's text is **not editable**: another computation is an own formula, set as the own value -
  the predefined formulas stay the same everywhere (docs, weather services, forum answers).

The **defaults are 1:1 the behaviour of today**; outputs (HA, MQTT, Prometheus, InfluxDB, weather services, LoRaWAN,
WeeWX, display) must not change by a single byte with the defaults (host test: a snapshot of every output).

Examples:
- Gyvate: `station.uv` input x = his formula `uvcalc.uv` (which reads `station.lux`) - allowed, no cycle.
- Dew point of one particular sensor: `station.dew` inputs t = `ws90.temp`, rh = `ws90.hum`.
- Humidity from a formula over `station.temp` (today's stage T special case): just an input, no special rule.

### What stays built in

Fields with history or state are no formula of current values: `qnh.trend3h`, `wind.avg10m` / `gust10m` /
`dir.avg10m`, `rain.today` / `.1h` / `.24h` / `.week` / ..., `temp.min_today` / `.max_today`, `sun.*`, `wind_run.*`,
`rain_event*`, the trend texts, the warnings; and the 12 h temperature that QFF needs. They stay built-in nodes: they
read their base field (e.g. `rain.today` reads `station.rain`), keep their state as today, have no input select, and
may be read by formulas.

## Where in the settings

- **Outputs → Station** (first section): the station is the profile the fixed outputs read (weather services, HA
  station, LoRaWAN payload, display / dashboard, WeeWX). One row per field: name and a select *predefined* (default) / *own
  value*; predefined shows the formula as text and one select per input, own value one value select. The built-in history fields are listed below, read-only ("follows station.rain" ...).
- **Calculations**: only the user's own formula groups.
- **Value list**: unchanged (`station.temp`, `station.dew`, ...).
- Not in the sensor list: the station is no sensor (no custom ID, cannot be removed).
- Formula names stay `station.<key>`; formulas may keep reading `station.*` - it is the value the station currently
  has from its inputs (changing the temperature sensor once moves every formula that reads `station.temp` along).

## Resolution

One graph: nodes = the user's formula values + the station fields (+ the built-in history fields as leaves after their
base field). Edges: a formula → every name it reads; a station field → its inputs (predefined) or its one own value.

Semantics per cycle (the definition): every node starts *open*; `need(node)`: *done* → take the value; *in progress* →
a cycle; *open* → mark *in progress*, `need()` every input, compute, mark *done*. Every node is computed once.

Implementation (refined 2026-12-14 from the code): **levels**. The order is computed once per cycle (as `compOrder` does
today, Kahn over bit masks); a formula's level = max(level of the rows it reads, level + 1 of every station field it reads);
a station field's level = the level of the value its input names (0 for a sensor / Auto). Per cycle: run level 0, publish
the station, run level 1, publish, … — the general form of today's stages A / T / B. Same result as resolving recursively,
no stack, the existing code path. Build plan: [plan-4x.md C10](../plan-4x.md).

## Cycle check at save

Everything that adds an edge is checked: a station input, a formula, a computed group, a custom ID rename (it rewrites
formulas). A cycle refuses the save with the path in names, e.g. `station.uv -> uvcalc.uv -> station.uv`, shown **at the
field** that closes it (not only in the banner - the part of #131 that hurt most).

**Auto**: which sensor Auto takes can change at run time (a sensor drops out). The save check adds an edge to **every**
candidate Auto could take, so no outage can make a cycle appear later. (Today Auto never takes a computed group, so in
practice Auto adds no edge into the formulas; the rule keeps it safe if that ever changes.)

## Code (estimate)

- `computed.cpp` `compOrder`: nodes = formula values + station fields; edges from formulas and station inputs; the
  stages A / T / B, `stageB` / `stageT`, `compStationLoop` and `SVW_LOOP` go (replaced by "cycle: path").
- `computed_run.cpp`, `main.cpp`: one walk in plan order instead of `compCycle(CP_A / CP_TEMP / CP_REST)` with
  `srcRecompute()` in between; a base field is resolved (`sources.cpp`) when its node is reached.
- `station_table.cpp`: the formula rows (dew, feels, vpd, cloudbase) get named inputs; qnh too.
- `station_ref.cpp`: input refs of the derived fields (Config rows, NVS), checks via the graph.
- Settings: the station section moves from Calculations to Outputs, input selects for the derived fields, the error at
  the field.
- Docs: settings.md (station, formulas), formula-language.md (`station.*` = the station's current value).
- Wire formats (LoRaWAN source bits / parameters 45-49, 54): unchanged; the new inputs have no wire number.

## Tests

- Graph / order: UV from a formula over `station.lux` allowed; humidity from a formula over `station.temp` allowed;
  `station.uv` from a formula reading `station.uv` refused with its path; a longer cycle across two formulas and a
  station field; dew point inputs set to a sensor; dew point as an own value (a sensor's dew point, an own formula); Auto candidates counted at save.
- Run: `computedrun` gives today's values with the defaults; Gyvate's case gives the UV.
- Outputs snapshot with defaults unchanged (HA discovery, MQTT, /metrics, Influx line, Ecowitt / WU / AWEKAS strings,
  LoRaWAN payload).
- Save: a formula edit that closes a cycle through an existing station input is refused at the formula.

## Build order

1. **(a)** Graph + save check + walk in order, station section under Outputs with today's base inputs. Removes A / T / B
   and fixes #131.
2. **(b)** Derived fields (dew, feels, vpd, cloudbase, qnh): input selects and the *own value* choice.

## Open points

None. Decided 2026-12-15 (user): QFF incl. its 12 h temperature stays built in (not selectable); the section's
title under Outputs: "Station - the values the weather services, Home Assistant, LoRaWAN and the display receive";
predefined fields are evaluated as formulas of the formula language, new function `qnh(p, alt)`.
