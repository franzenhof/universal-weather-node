# Formula language (design, TODO 41)

Status: **decided 2026-12-04, built 2026-12-04** (`src/formula.cpp`, settings: [computed sensors](../settings.md#computed-values)). Used by **computed sensors** (TODO 41): a ★ sensor kind whose values (temperature, humidity, pressure, …) each come from a formula; the sensor then works everywhere a ★ sensor works (value sources, alarms, series, placeholders, Home Assistant).

A formula is **one expression**, not a program: a spreadsheet-style formula (functions like `min(…)`) with a BASIC-style `if`. No variables, no loops, no text, no user functions. What it computes is visible in the formula itself: no hidden conversions or fallbacks (design decision 2026-12-04).

## Lexical rules

- **English only** for keywords and functions.
- Keywords and function names are **case-insensitive** (`IF` = `if`, `Min` = `min`); value names are written as defined (custom IDs, built-in names).
- Numbers: `12`, `-3.5`, `0.25` — decimal **point** only (the comma separates parameters).
- Whitespace and line breaks anywhere between tokens.

## Values

- **Every value of every sensor** by custom ID (`garden.temp`, `gh.vpd`; the old `garden_temp` still resolves), board sensors (`ds1.temp`, `bme280.press`), computed values of any group, and the station's own values as `station.<key>` (`station.temp`, `station.dew`, …). Evaluation is by **dependency** (a loop is refused at save); values that use `station.*` run after the station values are resolved (stage B) and cannot feed a station source.
- `sunalt` — sun elevation in degrees (negative below the horizon).
- `hour` — local time as a number, 0 … 23.99 (14:30 = 14.5).
- A rename of a custom ID rewrites the names in computed formulas (`formulaRewriteNames`: names only, never keywords, functions or numbers).
- All values are **metric**, whatever the display units: °C, %, hPa, m/s, mm, mm/h, lx, W/m². A formula therefore means the same on a node set to °F / mph.

## Operators

| | Spoken form (docs, examples) | Also accepted |
|---|---|---|
| arithmetic | `+ - * /`, `^` (power), `mod` (modulo) and parentheses | `%` for `mod` |
| comparison | `< > <= >= = <>` | `==` for `=`, `!=` for `<>` |
| logic | `and or not` | `&&` for `and`, `\|\|` for `or`, `!` for `not` |

There is no assignment, so `=` and `==` both mean "equal". The documentation and all examples use only the spoken forms; the C forms are silent aliases for people who type them by habit.

Precedence, highest first: `^` · unary `-` / `not` · `* / mod` · `+ -` · comparisons · `and` · `or`. Parentheses as usual.

- `^` is the **power**, as in a spreadsheet and in BASIC (not C's bitwise XOR). It binds tighter than a sign in front, so `-2^2` = −4 as in mathematics (a spreadsheet gives +4), and it groups from the right: `2^3^2` = 2^9. The exponent may have a sign (`2^-1` = 0.5). A power that is not defined gives no value: `(-8)^0.5`, `0^-1`. Each `^` counts as one nesting level.
- `mod` (or `%`) is the **remainder with the sign of the divisor**, as in a spreadsheet's MOD (C's `%` keeps the sign of the dividend): `-30 mod 360` = 330, so `(dir - 10) mod 360` stays within 0 … 360. Works with fractions (`7.5 mod 2` = 1.5); `mod 0` gives no value, like a division by 0.

Only numbers exist: true = 1, false = 0 (a condition is true when it is not 0).

## if

```
if <condition> then <value>
[elseif <condition> then <value>]…
else <value>
endif
```

- `else` is **mandatory** — every case has a value, nothing is left to a silent default.
- `if … endif` is an expression with a value: `if … endif + 1`, `max(if … endif, 0)` and `if … endif + if … endif` work without extra rules; `endif` ends it, so `if c then a else b + 1` is never ambiguous.

## Missing values ("no value")

A value is missing when its sensor is stale or not received, or the value does not exist.

- Arithmetic and comparisons with a missing value give **no value**; an `if` whose condition is missing gives **no value**.
- `min`, `max`, `avg` **skip** missing parameters; all missing = no value.
- A fallback only explicitly: `valid(x)` (1 / 0) and `default(x, y, …)` (the first parameter that has a value).
- Division by 0 gives no value.
- A formula that gives no value makes the value source deliver nothing (like a silent sensor).

## Functions (first set)

| Function | Result |
|---|---|
| `min(a, b, …)`, `max(a, b, …)`, `avg(a, b, …)` | smallest / largest / mean of the parameters that have a value (1–16 parameters) |
| `abs(x)` | absolute value |
| `sqrt(x)` | square root (x below 0: no value) |
| `exp(x)` | e to the power x (a result too large: no value) |
| `round(x, n)` | rounded to n decimals (n = 0 … 4) |
| `clamp(x, lo, hi)` | x limited to lo … hi |
| `valid(x)` | 1 if x has a value, else 0 (never missing itself) |
| `default(a, b, …)` | the first parameter that has a value |
| `isday(a, b)` | 1 from sunrise + a minutes to sunset + b minutes, else 0 (a, b may be negative: `isday(60, -60)` = day starts 1 h after sunrise, ends 1 h before sunset); no value without a location |
| `dewpoint(t, rh)` | dew point in °C (Magnus formula, like the derived dew point) |
| `rh_at(rh, t_measured, t_target)` | relative humidity moved to another temperature through the dew point (e.g. a WH31's humidity for a DS18B20's temperature), limited to 0 … 100 % |
| `wetbulb(t, rh)` | psychrometric wet-bulb temperature in °C (Stull 2011; about 5–99 %, −20 … 50 °C) |
| `wbgt(globe, t, rh)` | wet-bulb globe temperature in °C, outdoor form of ISO 7243: 0.7 · wetbulb(t, rh) + 0.2 · globe + 0.1 · t (the natural wet bulb approximated by the psychrometric one) |
| `qnh(p, alt)` | the station pressure p (hPa) reduced to sea level from alt metres (QNH, the altitude rounded to whole metres) — the formula of `station.qnh` with QNH: `qnh(station.press, <altitude setting>)` |
| `et0(t, rh, wind, solar[, press])` | reference evapotranspiration in mm/h, FAO-56 Penman-Monteith for an hourly step (`derived.h` `et0HourlyMm`): solar radiation in W/m², pressure in hPa (left out or without a value: from the altitude, FAO-56 eq. 7); latitude, longitude, altitude, the clock and the *Wind sensor height* come from the node — without them no value. The formula of `station.et0_rate` |
| `convert(x, "from", "to")` | x converted between two units of the same kind (4.1.1). The units are the only text in a formula, in quotes (`"` or the typographic quotes of a phone keyboard), case-insensitive: temperature `C` `F` `K`; pressure `hPa` `mbar` `Pa` `kPa` `inHg` `mmHg` `psi`; speed `m/s` `km/h` `mph` `kn` `ft/s`; length / rain `mm` `cm` `m` `km` `in` `ft` `mi`; rain rate `mm/h` `in/h`. Every value in a formula is metric (°C, hPa, m/s, mm, mm/h), so the first unit is usually that one: `convert(bme280.temp, "C", "F")`. A result out of the metric unit gets the quantity *Number* — with *Temperature* the outputs and the dashboard would convert it a second time (the settings page warns). Unknown units and units of different kinds (`"C"` → `"hPa"`) are refused when saving. |

**Not yet:** values from the past (`ago(x, 60)`, mean of the last hour — needs a history for arbitrary values), variables, text (beyond the units of `convert()`), user functions. History functions are the first candidate once someone needs them (asked in wetterstationsforum #97).

## Limits

- At most 200 characters per formula, nesting depth 8, 16 parameters per function.
- Checked when saved: an error is shown with its position (`unknown name 'gartn_t' at 14`, `'else' expected at 52`); a formula with an error is not saved.
- Compiled to a small bytecode at save / start, evaluated once per measurement cycle. The settings page shows the current result next to the field.

## Examples

```
if isday(60, -60) then min(garden_t, north_ds) else garden_t endif
rh_at(wh31_h, wh31_t, north_ds)
default(garden_t, north_ds)
if wind > 10 then garden_t elseif sunalt > 5 then min(garden_t, north_ds) else avg(garden_t, north_ds) endif
```
