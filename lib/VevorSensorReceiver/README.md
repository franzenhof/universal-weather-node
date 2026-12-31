# VevorSensorReceiver

Receiver and decoder for the outdoor sensor of the **VEVOR 7-in-1 wireless weather station**
(YT60231, 868 MHz EU; YT60234, 915 MHz US; also sold as R53 / R56) with a **Semtech SX1262** and
[RadioLib](https://github.com/jgromes/RadioLib) 7.x - written for
[universal-weather-node](../../README.md), kept self-contained like `FineOffsetSensorReceiver` next to it. MIT license.

> **Status:** written from the protocol as public sources describe it (rtl_433's decoder, read for the
> protocol only, and the MIT ESPHome component `parrel/esphome-vevor-7in1`); host-tested against the
> published example frame (`test/firmware_vevor.cpp`). **Not yet tested with a real sensor.** Reports welcome.

| | |
|---|---|
| Radio | 2-FSK, ±37 kHz, about 11.26 kBd, preamble `AA AA AA`, sync `CA CA 54`, 21-byte frame; EU window 868.15 MHz / 467 kHz (public reports name 868.35 and 867.98 MHz), US 915.0 MHz |
| Interval | one burst every 20 s, the frame twice in it |
| Values | temperature, humidity, wind mean + gust, direction, rain counter (0.233 mm), UV index, light (lux), battery bit (not confirmed) |
| Check | 8-bit sum of bytes 0-18, byte 20 = byte 18 + 1 |

The frame layout is in [`src/VevorDecoder.h`](src/VevorDecoder.h).
