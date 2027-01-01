# Minimal Wireless Build (no custom PCB)

A wireless-only station without the custom PCB: a Heltec V4, an optional BME280 on four jumper wires and your Bresser, TFA IT+, Ecowitt / Froggit or Davis sensors.

[← back to README](../README.md)

For a wireless station (Bresser 5/6/7-in-1, TFA / LaCrosse IT+ or Ecowitt / Froggit sensors) the custom PCB is optional: the Heltec module receives the sensors itself, and a **BME280** module adds the air pressure. Built, printed and in use on the test nodes (December 2026); the enclosure is in [`3dprint/`](../3dprint/README.md).

| Part | Notes |
|------|-------|
| Heltec WiFi LoRa 32 **V4** (not V4-R8) | with an **868 MHz** antenna (EU; 915 MHz in the USA / Canada — see [915 MHz](wireless-sensors.md#usa--canada-915-mhz); the same 863–928 MHz board for Davis AU in Australia — see [921 MHz](wireless-sensors.md#australia-921-mhz-davis-only); not the 433 or 470–510 MHz versions); never power it without the antenna. The V4 works in this build without PCB or on the custom PCB V4 Full / V4 Light. If you can choose, take a **V4.3 with SAW filter for your band**: Heltec sells the V4.3 with or without it, and **the SAW filter is band-specific** (one part for 868 MHz, another for 915 MHz) — order the band option of your sensors (*863–870 MHz* in Europe, *902–928 MHz* in the USA / Canada and for Davis AU). A board with the 868 MHz filter hears next to nothing at 915 MHz (and the other way round); without SAW filter the board covers both. The filter in front of the receive amplifier lowers the noise floor by 6–9 dB in Heltec's own field test ([Heltec: SAW filter for the V4](https://wiki.heltec.org/news/saw/saw)); near a router or an LTE antenna it keeps strong out-of-band signals from overloading the receiver. Older V4.1 / V4.2 boards have no filter there and work, but are more sensitive to such interference. Optional: a Heltec GNSS module on the V4's GNSS connector, see [GNSS module](#gnss-module-optional) |
| BME280 module (I²C, 3.3 V) — *recommended* | air pressure (+ optionally temperature / humidity); address **0x76** or **0x77** (both are found). Instead or in addition: BMP390, BMP280, SHT45 — see [air sensors](#air-sensors-bme280-bmp390-bmp280-sht4x) |
| USB-C power supply 5 V, ≥ 1 A | the Heltec's own USB-C socket |
| Bresser station, TFA IT+ or Ecowitt / Froggit sensor | see [Wireless Sensors](wireless-sensors.md) |

<!-- help:skip -->
<p align="center">
  <img src="../pictures/minimal-wireless-build.png" alt="Minimal wireless build: Heltec V4 powered over USB-C, optional BME280 on 3V3 / GND / 47 / 48, optional GNSS module on the GNSS connector, Bresser, TFA IT+ or Ecowitt / Froggit sensors over 868 MHz" width="100%">
</p>
<!-- /help:skip -->

**Settings: nothing to change.** With the defaults the node listens for your wireless sensors (type *Auto*, see the [quick start](wireless-sensors.md#quick-start-wireless-station)) and finds a BME280 on its own. Only the antenna must be on the **LoRa** socket and, outside Europe, the region must be set ([setup wizard](installation.md#setup-wizard), step 6).

*What you should see:* after the wiring and the setup, wizard step 7 (*What is connected?*) lists the BME280 with its temperature, humidity and pressure. The dashboard shows them after the first measurement cycle (30 s); the status page lists your wireless sensors within a few minutes, a Bresser sensor sending every 12-16 s. Nothing from the BME280? Check the four wires, the 3.3 V supply and the address (0x76 / 0x77) - see [Troubleshooting](troubleshooting.md).

**Wiring** (four wires, Heltec pin labels; keep them short, < 30 cm — there is no protection circuitry without the PCB). The BME280 has its own I²C bus:

| BME280 | Heltec V4 |
|--------|-----------|
| VIN / VCC | **3V3** (3V3 header) |
| GND | **GND** |
| SDA | **47** (5V header, pin 13) |
| SCL | **48** (5V header, pin 14) |

On the V4, 3V3 / GND sit on the 3V3 header and 47 / 48 on the opposite (5V) header, so the four wires come from both rows. If you solder the V4's pin headers yourself, first cover the display and the u.FL connectors with tape (flux and solder spatter are hard to remove), and hold the headers straight by plugging them into a breadboard or a pair of socket strips while soldering. 41 / 42 belong to the V4's GNSS connector (PPS and the module's reset).

**Old wiring still works:** a V4 with the BME280 on 41/42 (the wiring of older firmware) is found when nothing answers on 47/48 and the GNSS module is off; the status page and the log then say *"on the old pins 41/42 — works; move it to GPIO47/48 for a GNSS module"*. With the GNSS module switched on, 41/42 are never used for I²C.

## Optional extras

Other I²C chips on the same four wires, alone or together with the BME280. The node finds them by itself.

### Air sensors: BME280, BMP390, BMP280, SHT4x

Firmware 4.x (from 4.0.6) finds these chips on the same four wires, alone or in any mix — the modules simply sit side by side on 3V3 / GND / SDA / SCL (the light sensors below too):

| Chip | Measures | I²C address |
|------|----------|-------------|
| **SHT45** (any SHT4x) | temperature, humidity | 0x44 |
| **BME280** | temperature, humidity, pressure | 0x76 or 0x77 |
| **BMP390** (BMP388 too) | pressure | 0x76 or 0x77 |
| **BMP280** | pressure | 0x76 or 0x77 |
| **BMP581** (BMP585 too) | pressure — Bosch's most accurate (±0.3 hPa absolute, very low drift) | 0x47 or 0x46 |

- **Which chip feeds which value:** temperature and humidity from the SHT4x, else the BME280; pressure from the BMP581, else the BMP390, else the BME280, else the BMP280. The temperature of a BMP581 / BMP390 / BMP280 (its own chip temperature) is never used as the air temperature. A chip that is not used stays as a spare: if the first one fails, the next takes over at once and gives the value back when the first answers again.
- **0x76 and 0x77** hold at most two of the Bosch chips (BME280, BMP390, BMP280): set one module to the other address (most boards: the SDO pad / jumper — to GND = 0x76, to 3V3 = 0x77). Two chips of the same kind: only the first is used.
- **SHT45 + BMP390** is the precise pair: ±1 %rH / ±0.1 °C and a quiet pressure for the 3-h tendency. A BME280 inside the node's box reads too warm — put the hygrometer in a radiation shield (see [example setups](example-setups.md)).
- Status page: *I²C sensors* lists the chips found, their addresses and what each one delivers (°C, %, hPa, lx or *spare*); `/api/info` → `hardware.airSensors`. All chips are hot-pluggable.
- **BMP280** confirmed on a Heltec V4 with a real module (GitHub #17; a faulty module showed up in the I²C test as raw values that never change). *BMP581, BMP390 and SHT4x: not yet confirmed with real modules — host-tested only.*

### Light sensors: VEML7700, BH1750

From 4.0.6 the same four wires also take a light sensor for the illuminance (*Source: light* = Auto or Board) and the sunshine duration, without a WS90 or Bresser 7-in-1:

| Chip | I²C address | Range |
|------|-------------|-------|
| **VEML7700** (Vishay) — the one to buy | 0x10 | 0 to about 120 klx, full sun included (Vishay's correction for high light applied) |
| **BH1750** (ROHM; GY-30 / GY-302 modules) | 0x23 (ADDR to GND or open), 0x5C (ADDR to 3V3) | 0 to about 120 klx with the shortest measurement time |

- Both set their range themselves (sun / dusk) between two readings. With both, the VEML7700 is used and the BH1750 is the spare.
- **Mounting:** level, under the open sky, **not** inside the radiation shield of the hygrometer. The bare modules are not weatherproof: a clear, waterproof cap over the chip; it takes a little light away, which only matters for the sunshine threshold (15 000 lx).
- **Lux, not W/m²:** both measure like the eye. Sunshine duration works on lux (*Sunshine duration* = illuminance threshold); `station.solar` (W/m²) is the illuminance / *lx per W/m²* (default 126.7), an approximation, marked ≈ on the status page.
- *BH1750 checked on a Heltec V4 with a GY-30 module (2026-12-02): plugged in while running, found at 0x23, light source Auto → Board, 17 lx indoors, about 1 000 lx under a phone torch. The switch to the full-sun range (above 10 klx) is host-tested only; the VEML7700 too.*

### More I2C sensors

Also from 4.0.6, on the same four wires, found by themselves and hot-pluggable like the air sensors:

| Chip | I²C address | What the node does with it |
|------|-------------|----------------------------|
| **SHT3x** (SHT30 / SHT31 / SHT35) | 0x44 or 0x45 | temperature and humidity — after an SHT4x, before an HTU21D / BME280 |
| **HTU21D / SHT21 / Si7021** (GY-21 modules) | 0x40 | temperature and humidity — after the SHT3x, before the BME280. An INA can run beside it only on 0x41 (A0 bridge on the INA module) |
| **AHT20** (often on one board with a BMP280) | 0x38 | temperature and humidity — after the BME280; with the BMP280 on the same board a complete air sensor |
| **MLX90614** (infrared thermometer) | 0x5A | **sky temperature** looking straight up, and from it the **cloud cover**: the air temperature (the selected source) minus the sky temperature — 25 K and more = clear (0 %), 5 K and less = overcast (100 %), linear in between. An estimate: very dry, cold air and fog shift it |
| **SCD41** (CO₂, photoacoustic NDIR) | 0x62 | CO₂ in ppm, a new value every 5 s. Its own temperature / humidity are shown on the status page only (warmed inside the module) |
| **INA226** / **INA219** | 0x40 or 0x41 | voltage, current and power of a DC circuit (battery, solar panel, consumer) through the module's shunt. Set the shunt under *Settings → Reception → Bus and board → More I²C sensors* (most modules: 100 mΩ, R100). With both, the INA226 is used |
| **ADS1115** (4-channel 16-bit ADC) | 0x48 or 0x49 | four **analog inputs** (AIN0–AIN3 against GND, 0–4 V). Per input a name, a unit and two points of a straight line, e.g. a 4–20 mA sensor over a 150 Ω resistor: 0.6 V → 0 and 3.0 V → 100. Only inputs with a name are read |

Where the values go: status page, `/api/data` → `i2c` (MQTT data topic too), Home Assistant (one entity each; they appear when the sensor answers for the first time), placeholders `{sky}` `{cloud}` `{co2}` `{volt}` `{amps}` `{watts}` `{ain1}`–`{ain4}` (uploads, display pages, **virtual sensors** — e.g. an analog sensor sent on to an Ecowitt console), and as *Board* values for the [custom series](settings.md#recorded-values-and-charts) (dashboard history, InfluxDB, Prometheus). Not in the LoRaWAN payload.

- **MLX90614:** needs a free view of the sky — glass and acrylic block the infrared. Mount it pointing straight up, under a small rain shield that leaves the view free (or accept that rain on the window reads as "overcast"). SMBus at most 100 kHz: the bus runs at 50 kHz.
- **SCD41:** for indoor air; outdoors the CO₂ is nearly constant. Its automatic self-calibration expects fresh air now and then.
- **Analog inputs:** the series history keeps two decimals within ±327 — scale the unit so the values fit (e.g. m instead of mm).
- *Checked on a Heltec V4: a GY-21 (HTU21D) plugged in while running (2026-12-02). The others are host-tested only so far.*

**DS18B20 (optional, from 4.0.5):** temperature probes on the 1-Wire bus, the same GPIO as on the PCBs. Up to 3 probes, found by themselves (also when plugged in later); they appear on the status page, in the API, MQTT and the history, as on the boards.

| DS18B20 | Heltec V4, firmware 4.x |
|---------|-------------------------|
| VDD (red) | **3V3** |
| GND (black) | **GND** |
| DQ (yellow) | **43** (5V header, pin 6) |
| pull-up | **4.7 kΩ between DQ and 3V3** — fit it yourself; many DS18B20 modules / probe adapter boards already have one |

Without the PCB there is no protection on the line (the PCBs have a TVS diode, a series resistor, a fuse and a switched supply): keep the cable reasonably short and away from mains wiring. No parasite power: VDD must be connected. GPIO43 is also the ESP32's boot-log UART (TX); that does not disturb the probes.

**Settings:** nothing to change for this build — the defaults are made for it: board wind and rain sensors **off**, *Wireless sensors* **on** with *Wireless sensor type* **Auto (search)**, LoRaWAN **off**, Wi-Fi and the web dashboard **on**. Enter your Wi-Fi in the setup wizard and the node finds the station by itself. Optional, in the web settings:

1. Mark your station ★ *Mine* (status page button or *Settings → Reception*), and hide (✕) neighbours' stations in range — see [Mine, Received, Hidden](wireless-sensors.md#mine-received-hidden).
2. *Source: temperature* = **★1** (the humidity follows: *same as temperature*) (your first ★ sensor) if the BME280 sits close to the warm module (not needed with the [enclosure](#minimal-wireless-build-no-custom-pcb) below, whose BME280 chamber is thermally separated). The BME280 provides the air pressure (QNH) by default (*Source: pressure* = Auto), which is not affected by its location; without a BME280 an Ecowitt WS69 pressure module or WN32P can provide it.
3. MQTT / weather networks / LoRaWAN as needed.

Everything else — dashboard, Home Assistant, LoRaWAN, weather networks, derived values — works as on the boards. Not available without the PCB: Davis / wired wind and rain, UV, AUX, heater/fan, Victron, the wide-range and protected power input. DS18B20 probes work without the PCB too (above).

## GNSS module (optional)

Heltec sells a GNSS module for the V4's GNSS connector (UC6580 dual-band; some bundles an L76K). On this build (V4 **without** PCB, or on the V4 Light) it gives the exact time without internet — the best time source, e.g. at the airfield ([airfield.md](airfield.md)) — plus position and altitude. Plug it into the GNSS connector, move the BME280 to **47/48** (above), then switch it on under *Settings → Basics → GNSS module* (restart). The status page shows fix, satellites, HDOP, position, altitude and when the clock last took the GNSS time; see [Settings → GNSS module](settings.md#gnss-module).

Pins the firmware uses (the V4's GNSS connector, checked on a V4.3 with the Heltec GNSS module): GPIO34 module supply (LOW = on), GPIO39 module TX → ESP RX, GPIO38 ESP TX → module RX, GPIO40 wake (held HIGH), GPIO41 PPS, GPIO42 reset (held HIGH). UART at 9600 / 115200 / 38400 baud, found automatically.

**Never on the V4 Full PCB:** it uses GPIO34 and 38–42 itself ([pcb.md](pcb.md)); the settings do not offer GNSS there. **The V4 Light** leaves these pins free (its BME280 is on 47/48 already), so the module works there too ([V4 Light](pcb.md#weather-node-v4-light)).

**Display:** until the setup wizard is finished the built-in OLED stays on and shows where to open the node (the Wi-Fi QR code of the setup access point with the address, later *Open in browser: http://…*; on a node without Wi-Fi *hold PRG 3 s* shows the QR code again); afterwards it shows the status screen for 20 s after a press of the PRG button (**press PRG briefly to wake the display**); *Settings → Display* can keep it on (with night-off hours) and rotate through big weather screens — temperature, wind, rain, pressure, status ([Display](settings.md#display)).

**Enclosure:** a 3D-printable wall-mount case for this build is in [`3dprint/`](../3dprint/README.md#minimal-wireless-build-enclosure-bare-heltec-v4--bme280-optional-gnss-no-pcb) (`case_minimal.py`, STL/STEP in `3dprint/minimal/`). The Heltec sits in the upper chamber — no screws through the board, display window, PRG/RST pushers, USB-C opening, an SMA bulkhead for an external 868 MHz antenna, a bay for the optional GNSS module (patch antenna up, only the lid above) and a knock-out in the top wall for an optional R-SMA bulkhead (WiFi antenna). The BME280 has its own louvred chamber below, separated by a double wall with a ventilated air gap so the ESP32's heat does not reach it; the only link is a 12.5 × 4.5 mm cable slot (wide enough for the Dupont plugs), sealed with hot glue after wiring. *Drawn for the V4 and the 4.x wiring (3V3 / GND on one header, 47 / 48 on the other); the GNSS module size, the RST button and the u.FL positions are placeholders.* Print in PETG (easy) or, for strong sun, ASA-GF (plain ASA tends to warp), without supports; for a sheltered place (under a roof or eave), not waterproof. *Printed and in use. Changes after the first print: a closed 2.1 mm skirt on the inside of the lid around the display window (it ends 0.4 mm above the display glass; a 1 mm clear PETG/acrylic sheet glued into the window recess is recommended against dirt) and the cable slot moved sideways, clear of the saddle post. Measure your BME280 module and check the fit before printing.*

<!-- help:skip -->
<p align="center"><img src="../pictures/case-minimal.png" alt="3D-printed enclosure for the minimal wireless build: Heltec chamber on top, ventilated air gap, louvred BME280 chamber below" width="40%"></p>

<p align="center"><img src="../pictures/case-minimal-print-parts.jpg" alt="Printed minimal case: body, both lids, Heltec V4 with antenna and the BME280 module" width="32%"></p>

<p align="center"><img src="../pictures/case-minimal-print-closed.jpg" alt="Printed minimal case, closed, with the external 868 MHz antenna on the SMA bulkhead and the OLED in the window" width="32%"> <img src="../pictures/case-minimal-print-open.jpg" alt="Printed minimal case opened: Heltec V4 on the saddles, GNSS module in its bay, BME280 chamber behind" width="32%"> <img src="../pictures/case-minimal-print-chambers.jpg" alt="Printed minimal case opened from the front: electronics chamber and the BME280 chamber with the Dupont wires through the cable tunnel" width="26%"></p>
<p align="center"><em>The first print (ASA-GF on a Prusa MK3S+ in an enclosure), in use. The current files add a closed shaft around the display window and move the cable tunnel clear of the post.</em></p>
<!-- /help:skip -->
