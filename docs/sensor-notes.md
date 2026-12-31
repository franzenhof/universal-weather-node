# Wireless sensor notes (what we know about each model on the air)

One place for what we have learned about the radio behaviour of each wireless sensor model: frame family, send interval, repeats, transmit strength, battery encoding and quirks. It is meant for users, testers and other projects (for example rtl_433) that want to compare notes. It is not a user guide (that is [wireless-sensors.md](wireless-sensors.md)) and it does not decode byte by byte (see [fineoffset-frames.md](fineoffset-frames.md) and `tools/fo_frame.py`).

Rules for this page: every line is backed by the code, a test or the changelog; where we are not sure it says **unverified**. **Status** means:

- **real** = decoded and checked with a frame from real hardware (forum radio trace of 21 Nov 2026 in `test/firmware_fineoffset.cpp:501-560`, or the GitHub issue named).
- **published** = decoded from published frames (rtl_433 documentation and tests, see `test/firmware_fineoffset.cpp:1-5` and `:241-243`); no real frame from us yet.

Please send corrections with a [radio trace](wireless-sensors.md) of the sensor.

## General notes

- **Intervals are nominal.** The node uses the values below for timed reception and for the reception percentage (`src/rf_sensors_data.cpp:509-531`). The real interval of a sensor is learned from its packets.
- **Some sensors send more often on a change** or an event: WN35, LDS01, WH51, WH52, WH57, WS85 and WS90 (soil sensors: up to 7 packets 10 s apart instead of one in 70 s; WS85 / WS90 at the start of rain). The node keeps their nominal interval (`src/rf_sensors_data.cpp:541-553`).
- **Some sensors send every packet twice.** A WH31 repeats a packet about 44 ms after the first one; WH31 and WH52 are named in the changelog (4.2.1: "many Fine Offset sensors (e.g. WH31, WH52) repeat a packet shortly after the first"; `src/rf_probe.h:127-130`). The repeat is the same packet, not a second measurement. Which other models do this is **unverified**.
- **Some sensors transmit very strongly.** A WH31 with DCF77 (DNT version) and a WN32P were received at -27 and -31 dBm, while a normal WH31 at the same spot gave -72 dBm: about 45 dB more, side by side (forum tester, 27 Dec 2026; CHANGELOG 4.2.3, `src/rf_probe.h:143-146`). Why they are so strong is **unverified**. Keep such a sensor a few metres from the node.
- **Very strong sensors disturb the frequency probe.** A sensor received at -45 dBm or stronger fills the probe windows with its transmitter switching on, far beside its frequency. On a **V4.3** the probe bypasses the LNA for such sensors, only in their own windows (about 23 dB less gain; CHANGELOG 4.2.3, `src/rf_probe.h:143-147`). A V4.2 has no bypass. The probe's dBm values are then lower by that amount, and the log and the probe file say so. The log hint for too-strong sensors starts at -50 dBm (`RF_PROBE_STRONG_DBM`, `src/rf_probe.h:138`). Whether the probe now finishes on such sensors is not yet confirmed in the field (CHANGELOG 4.2.3).
- **Checks.** Every Fine Offset frame ends in CRC-8 and an 8-bit sum (`FineOffsetDecoder.cpp:65-69`). The WH25 / WH32 family has no family byte and only the 8-bit sum, so implausible values are rejected (`FineOffsetDecoder.cpp:198-207`).

## Fine Offset / Ecowitt / Froggit (17.241 kbit/s FSK)

All use the same sync word and the same phase as IT+ 17.241 kbit/s (`docs/wireless-sensors.md:31`). The **Family** is the first byte of the frame; **Len** the frame length in bytes (`FineOffsetDecoder.cpp:24-55`, `FineOffsetDecoder.h:22-51`). Battery: **V** = voltage, **level** = bars 0-5 (the Ecowitt app), **flag** = low-battery bit only.

### Thermo-hygro, temperature probes, pressure

| Model | Family / Len | Interval | Battery | Notes | Status |
|---|---|---|---|---|---|
| WH31, WN31, DP50 | 0x30 / 7 | 61 s | flag (bit 2 of byte 2) | 8 channels. Repeats the packet (see above). `0x3FF` temperature = no reading | real |
| WH31B | 0x37 / 7 | 61 s | flag | same layout as WH31 | published |
| WN30, DP30 | 0x30 / 7 | 61 s | flag | temperature-only probe, sends the WH31 frame with humidity 0 or `0xFF`; the node calls it WN30 (`FineOffsetDecoder.cpp:264-269`). Humidity 1-100 % is a WH31 | forum tester, 25 Nov 2026 (`FineOffsetDecoder.cpp:267`) |
| WH31 with DCF77 / WWVB (DNT) | 0x30 / 7 and 0x52 / 11 | 61 s | flag | also sends its radio-clock time (family 0x52, BCD) after a battery change, then only about once a day after 02:00 local time (synced at 02:07 in a forum report). Received very strongly (see above). Too rare to be a time source | real (`test/firmware_fineoffset.cpp:605`) |
| WN34S / L / D, DP150, DP35 | 0x34 / 9 | 77 s | V: `(b[6] & 0x7F) * 20` mV, low below 1.2 V | sub-type 4 (WN34D) has no +40 offset; other sub-types do (`FineOffsetDecoder.cpp:284-294`) | real (sub-types 4 and 0) |
| WN38 | 0x38 / 9 | 77 s | V as WN34 | black globe thermometer | real |
| WH25, WH32B, WN32B, WN32P | no family byte (type 0xE), 8 bytes | 64 s | flag (bit 3 of byte 1) | temperature, humidity, pressure (0.1 hPa). The Ecowitt app shows the nibbles of the ID in the other order than rtl_433 (`FineOffsetDecoder.cpp:198-203`). The WN32P is received very strongly (see above) | real (WN32P) |
| WH32, WN32, WN32EP, DP40 | no family byte (type 0xD), 8 bytes | 64 s | flag | temperature, humidity, no pressure | real (WN32) |

### Outdoor arrays (wind, rain, light)

| Model | Family / Len | Interval | Battery | Notes | Status |
|---|---|---|---|---|---|
| WH65 / WH24 | 0x24 / 17 | 16 s | flag (bit 3 of byte 3) | **units differ:** the WH24 uses wind steps of 1.12 and rain tips of 0.3 mm, the WH65 0.51 and 0.254 mm; the node has a setting for it (`FineOffsetDecoder.cpp:110-134`) | published (rtl_433 reading in `test/firmware_fineoffset.cpp:79`) |
| WS69 | 0x24 / 25 | 16 s | flag | a WH65 frame plus 8 bytes with a 17-bit pressure (Pa) and its own CRC. The extension bytes have no known meaning; the node accepts them only if the pressure is "none" (`0x1FFFF`) or 300-1100 hPa, because noise after a WH65 frame passes both checks about once in 65536 frames (`FineOffsetDecoder.cpp:135-147`) | published |
| WS68 (WH68) | 0x68 / 16 | 16.5 s | V: `b[6] * 20` mV, ok above `0x20` | 0x5B = 1.82 V, the same value an Ecowitt GW3000 reports (`FineOffsetDecoder.cpp:330-333`). Light and UV | real (GitHub #23) |
| WS80 | 0x80 / 18 | 4.75 s | V: `b[6] * 20` mV, ok above 2.4 V | 0 V (`b[6] == 0`) = external power, not a flat battery. WS80 likely like WS90: **unverified** (`FineOffsetDecoder.cpp:159-168`) | published |
| WS85 | 0x85 / 28 | nominal: none in the table (default case); sends more often at the start of rain | V: `b[4] * 20` mV, ok above 2.4 V | wind and piezo rain; solar super-capacitor voltage in `b[17]`: 0.1 V in the lower 6 bits, `0xFF` = not reported (`FineOffsetDecoder.cpp:150-157`, `:347-355`) | published |
| WS90 | 0x90 / 32 | 8.8 s | V: `b[6] * 20` mV, ok above 2.4 V | **0 V = external power** (firmware 1.6.0 and newer, Ecowitt wiki by Gyvate; `FineOffsetDecoder.cpp:166-168`). Super-capacitor voltage as WS85. Piezo rain; sends more often at the start of rain | real (battery 3.2 V, super-capacitor 2.9 V in the trace) |

Wind in these frames is 9 bit: the high bits sit in a flags byte (`setWind9`, `FineOffsetDecoder.cpp:97-108`).

### Rain gauges

| Model | Family / Len | Interval | Battery | Notes | Status |
|---|---|---|---|---|---|
| WH40, WH5360, DP80 | 0x40 / 9 | 49 s | V: `(b[4] & 0x1F) * 100` mV, ok at 1.0 V or more (0 = unknown, treated as ok) | rain in 0.1 mm | real |
| WN20 | 0x20 / 10 | no entry in the table (default case: 0) | V: `b[4] * 20` mV, ok above 1.8 V (2 x AAA) | rain in 0.1 mm. **WH40 and WN20 have different frames**, see [fineoffset-frames.md](fineoffset-frames.md) | real |

### Soil, leaf, lightning, leak, distance

| Model | Family / Len | Interval | Battery | Notes | Status |
|---|---|---|---|---|---|
| WH51, DP100 | 0x51 / 14 | 70 s; faster on a change | V: `(b[4] & 0x1F) * 100` mV, low below 1.3 V (one AA; NiMH at 1.2 V reads as low) | raw AD value for a two-point calibration | real |
| WH52 | 0xA2 / 24 | 70 s; faster on a change | **not decoded** (the published byte and scaling are not settled; `FineOffsetDecoder.cpp:403`) | repeats the packet. Bits 7-5 of `b[4]` are a "transmission boost counter". Conductivity = 20-bit value / 25.6, empirical scaling | real |
| WN35, DP10 | 0x35 / 11 | 79.5 s; faster on a change | V: `b[8] * 20` mV, low below 1.2 V | leaf wetness in `b[7]` | real |
| WH57, WH31L, DP60 | 0x57 / 9 | 79 s; the interval restarts at a strike | **level** in `b[4]`, 0-5, low at 0 / 1; the node shows *battery 3/5* | two Ecowitt gateways agree: `05` = level 5 and, after a battery change, `04` = level 4 (GitHub #23), `03` = level 3 (forum tester). The strike counter is a running counter, not "per interval" | real |
| WH55, DP70 | 0x55 / 10 (+2 unknown bytes) | 60 s and at once when the alarm starts | **level** in `b[4]`, 1-5, ok above 1; the node shows it as *battery 3/5* | frame byte `04` = level 4 on a GW3000 (GitHub #23). Frames with `b[4] > 6` are rejected as other protocols with a leading 0x55 (WH1050, TFA 30.3151) | real |
| LDS01 | 0x54 / 19 | 80 s; about every 10 s for a while after a change of distance | V: `b[4] * 20` mV (`8B` = 2.78 V, the same value a forum tester's Ecowitt gateway reports), low below 2.4 V (2 × AA, assumed) | distance = low 12 bits of `b[6..7]` in mm. Bit `0x40` of `b[6]` is set only in the fast extra frames (a fast-send flag, inferred from the timing). `b[15]` = low byte of the console's heat-on count. In one trace the console showed 1328-1332 mm and the frames 1321 / 1322: unexplained | real (a forum tester's trace; distance and count matched the console) |

### Air quality

| Model | Family / Len | Interval | Battery | Notes | Status |
|---|---|---|---|---|---|
| WH41, WH0290 (Ambient / Misol PM25) | 0x41, 0x42 / 8 | 10 min on battery, 60 s on USB (not fixed, depends on power) | **level** 0-5 from three bits split over two bytes; low at 1 or less; level 6 = USB power; the node shows the level as *battery 3/5* (none on USB) | PM2.5; the PM10 value is an estimate of the sensor (`pm10Estimated`) (`FineOffsetDecoder.cpp:176-189`) | published |
| WH43 | 0x43 / 10 | as WH41 | level as WH41, shown as *battery n/5* | layout documented, no real frame published | published (built from the layout) |
| WH45, WH0295, DP250 | 0x45 / 15 | as WH41 | level as WH41, shown as *battery n/5* | temperature, humidity, PM2.5, PM10, CO2 | real |
| WH46 | 0x46 / 21 | as WH41 | level as WH41, shown as *battery n/5* | as WH45 plus PM1 and PM4 | published |

## Davis (19.2 kbit/s GFSK, channel hopping)

Davis Vantage Pro2 / Vue ISS and the anemometer transmitter kit. The packet is 10 bytes: type, battery-low bit and transmitter ID in byte 0, wind speed and direction in bytes 1-2, a value of the message type in bytes 3-5, CRC-16 in bytes 6-7 (`DavisDecoder.h:1-14`).

| Topic | What we know | Status |
|---|---|---|
| Interval | `(40 + ID) / 16` s: 2.5625 s for ID 1 to 3.0 s for ID 8. Each packet is on the next of the hop channels (`DavisDecoder.h:124`, `docs/wireless-sensors.md`, Davis section) | real |
| Battery | one **flag** (bit 3 of byte 0); no voltage of the transmitter itself (`DavisDecoder.cpp:98`) | real |
| Super-capacitor voltage (message 0x2, Vue and newer ISS) | 10-bit value / 300 V; `0x3FF` = none. The node shows it as a diagnostic with a question mark, so the scaling is not settled: **unverified** (`DavisDecoder.cpp:158-162`, `src/davis_rx.cpp:360`) | published |
| Solar cell voltage (message 0x7, Vue) | 10-bit value / 300 V, same remarks (`DavisDecoder.cpp:163-167`) | published |
| Message types | 0x4 UV, 0x5 rain-tip time, 0x6 solar radiation, 0x8 temperature, 0x9 gust, 0xA humidity, 0xE rain counter (7 bit). 0x3 and 0xC are unidentified, 0xF (soil / leaf) is not decoded (`DavisDecoder.h:19-30`) | published |
| Temperature | digital sensor only; an old analog thermistor is not decoded (`DavisDecoder.cpp:121-133`) | published |
| Wind | speed in whole mph. A transmitter without anemometer sends speed 0 and direction 0 in every packet; speed 0 with direction 0 means "no direction" (`DavisDecoder.cpp:99-101`; CHANGELOG 4.2.0) | real |
| Rain | bucket-tip counter, 7 bit; `0x80` = no rain collector (`DavisDecoder.cpp:143-146`) | real |
| Several transmitters | one hopper per transmitter ID (up to 8). The timing windows of ID 1 and 2 overlap every ~107 s and one packet can be missed (`DavisMulti.h:1-16`). Real: an ISS plus a wind transmitter (US, GitHub #12) and two ISS (Australia, reported by mail) | real |
| Bands | EU 868 MHz, US 915 MHz and Australia 921 MHz run with real stations (EU: GitHub #13, US: GitHub #12, Australia: by mail; CHANGELOG 4.2.1) | real |
| Repeaters | a packet relayed by a repeater is recognised by its CRC, but repeaters are not supported (`DavisDecoder.h:35-37`, `docs/wireless-sensors.md`) | published |

Davis is an exclusive mode: no other wireless sensor and no LoRaWAN at the same time ([wireless-sensors.md](wireless-sensors.md#davis-wireless)).

## Bresser (FSK, library fork)

Decoded with a fork of the BresserWeatherSensorReceiver library (`lib/BresserWeatherSensorReceiver/FORK.md`). The node does not add to the radio facts of the library; the notes below are what our docs state.

| Topic | What we know | Status |
|---|---|---|
| Models | 5-in-1, 6-in-1, 7-in-1, 8-in-1, 3-in-1 stations, professional rain gauge, thermo-hygro (`docs/wireless-sensors.md:29`) | real |
| Interval | about every 12 s (`docs/wireless-sensors.md:37`); 12-16 s depending on the model (`:13`, `:181`) | real |
| Battery | one OK flag (`WeatherSensor.h:377`) | real |
| Pool thermometer, soil, leakage, particulate matter, CO2, lightning, HCHO / VOC | decoded from the library's frame formats, not tested with hardware (`docs/wireless-sensors.md:29`). The soil sensor reports 16 steps, 0-99 % | published |

## La Crosse / TFA IT+ (17.241 and 9.579 kbit/s)

| Topic | What we know | Status |
|---|---|---|
| Interval | about 4 s; measured 4.07 s on a 17.241 kbit/s sensor (`src/rf_sensors_data.cpp:502-505`) | real |
| ID | 6 bits, chosen at random after every battery change; a neighbour can have the same ID. The second probe of a two-probe sensor gets the ID + 64 (`ItPlusDecoder.cpp:21,28`) | real |
| Battery | two flags: new battery (set for a while after a battery change) and weak battery (`ItPlusDecoder.cpp:22-23`) | real |
| Humidity | a sensor without humidity element is flagged in the frame; the node shows it under a different ID range (`170001xx` with humidity, `090001xx`; `docs/wireless-sensors.md:30`) | real |
| 17.241 kbit/s | TFA 30.3143.IT, 30.3144.IT, 30.3147.IT, 30.3157.IT, 30.3159.IT; TX21 / 25 / 27 / 29-IT | real |
| 9.579 kbit/s | TFA 30.3155.WD, 30.3156.WD; TX35-IT, TX37 (`lib/TfaWeatherSensorReceiver/README.md:11-16`) | real |
| Not supported | TFA WeatherHub / Mobile Alerts, KlimaLogg (38.4 kbit/s) (`lib/TfaWeatherSensorReceiver/README.md:18`) | |

## Frequencies

What the receiver listens on, and what the [frequency probe](wireless-sensors.md#frequency-probe) measured on real sensors.

| Sensors | Band | Receiver set to | Measured carrier and deviation | Status |
|---|---|---|---|---|
| Fine Offset / Ecowitt / Froggit | EU 868 MHz | 868.350 MHz (up to 4.2.3 868.300; 868.280 when shared with IT+) (`src/rf_band.h`) | WH31 (two sensors) 868.344 / 868.345 MHz, WH57 868.346 MHz, deviation ±35 kHz each (forum tester's probe, 4.2.1, 27 Dec 2026). A WH65 in the same run gave 868.344 MHz ±34 kHz, but it was received weakly and the run probed all sensors at once, so other sensors' packets may have filled its windows: **unverified** | real |
| Fine Offset / Ecowitt / Ambient | US 915 MHz | 915.000 MHz, filter 312 kHz (FCC test report of the WH31B; `src/rf_band.h:8-13`) | not probed yet | real (reception, GitHub #23) |
| La Crosse / TFA IT+ | EU 868 MHz | 868.260 MHz (868.280 shared) | EU sensors measured 0-80 kHz below their nominal 868.3 MHz (`src/rf_band.h:17`) | real |
| La Crosse IT+ US | US 915 MHz | 914.960 MHz (914.980 shared), the EU offset assumed | not confirmed with a US sensor (`src/rf_band.h:14-20`) | unverified |
| Bresser | EU 868 MHz | 868.300 MHz (library) | not probed yet (the probe takes Bresser since 4.2.6) | real (reception) |
| Davis | EU 868 MHz | 5 hop channels 868.059-868.540 MHz, measured table; the classic table is a setting (`lib/DavisSensorReceiver/src/DavisHopper.cpp:5-9`) | | real |
| Davis | US 915 / AU 921 MHz | 51 hop channels each, 902.4-927.5 MHz (US) and 918-926 MHz (AU) (`src/rf_band.h:21-26`) | | real |

A sensor received at about -45 dBm or stronger cannot be probed with the LNA on; see the general notes above.

## Example frames

Real frames as the radio delivered them (hex, after the sync word), with what the node's decoder reads from them, metric. Every one is a fixed test case in `test/firmware_fineoffset.cpp` (the WS68 frame from GitHub #23), so a change in a decoder that alters these values fails the tests. To follow one byte by byte see [fineoffset-frames.md](fineoffset-frames.md).

| Model | Frame | Decoded | Source |
|---|---|---|---|
| WS90 | `900181A20000A089C25908F00C003FFFB4E50F01965D0A4F943737F3FDA315D9` | 5.0 °C, 89 %, wind 0.8 / gust 1.2 m/s 240°, rain total 40.6 mm, UV 0.0, 0 lx, supercap 2.9 V, battery 3200 mV (ok) | forum trace, 21 Nov 2026 |
| WH45 | `4500394902662B4014801B0201B0FC` | 21.4 °C, 43 %, PM2.5 2, PM10 3, CO2 513 ppm (ok) | forum trace, 21 Nov 2026 |
| WN35 | `35002C1D0003D05D55ADB0` | leaf 93 %, battery 1700 mV (ok) | forum trace, 21 Nov 2026 |
| WN34 | `34007A6F40B54A57B3` | 18.1 °C, battery 1480 mV (ok) | forum trace, 21 Nov 2026 |
| WN34 | `3400A3C901BC4829CE` | 4.4 °C, battery 1440 mV (ok) | forum trace, 21 Nov 2026 |
| WN38 | `380029174020556592` | 3.2 °C, battery 1700 mV (ok) | forum trace, 21 Nov 2026 |
| WH31 | `30DBB2812970D7` | ch 4, 24.1 °C, 41 % (ok) | forum trace, 21 Nov 2026 |
| WH40 | `40018EB8911C9AA674` | rain total 732.2 mm, battery 1700 mV (ok) | forum trace, 21 Nov 2026 |
| WH40 | `40018EB8901C9AE0AD` | rain total 732.2 mm, battery 1600 mV (ok) | forum trace, 21 Nov 2026 |
| WN20 | `20002AA492159D047FB5` | rain total 553.3 mm, battery 2920 mV (ok) | forum trace, 21 Nov 2026 |
| WH55 | `5500ED880302BB3EE4AC` | ch 1, leak no (ok) | forum trace, 21 Nov 2026 |
| WH51 | `510F651B0F7F11F87FFFFFFF9C8F` | moisture 17 %, battery 1500 mV (ok) | forum trace, 21 Nov 2026 |
| WH57 | `57413CFF033F5968D6` | strikes 89 (ok) | forum trace, 21 Nov 2026 |
| WH52 | `A20042FF01CA1C3C300CAE1604FC5352854A7AD55304B2D2` | 5.8 °C, moisture 28 %, 127 uS/cm (ok) | forum trace, 21 Nov 2026 |
| WH52 | `A200825202661761302E2126764A938674D67BD84A0930F4` | 21.4 °C, moisture 23 %, 461 uS/cm (ok) | forum trace, 21 Nov 2026 |
| WN32P | `ECE267242761E105` | 21.5 °C, 36 %, 1008.1 hPa (ok) | forum trace, 21 Nov 2026 |
| WN32 | `D6C1BF5AFFFFAE6C` | 4.7 °C, 90 % (ok) | forum trace, 21 Nov 2026 |
| WS68 | `6800045A08A75B0FFFFF07840A0A53CF` | wind 0.7 / gust 1.0 m/s 132°, UV 1.0, 22150 lx, battery 1820 mV (ok) | GitHub #23 |
| LDS01 | `548028018C64052940000007093FEC1A66FF15` | distance 1321 mm, heat count 26 (ok) | forum trace, 21 Nov 2026 |

## How to add to this page

Send a radio trace of the sensor (see [wireless-sensors.md](wireless-sensors.md)) and what the console or gateway shows at the same moment. A frame next to the console's own reading is what turns a "published" row into a "real" one, as it did for the WS68 battery voltage (GitHub #23).
