# Third-party notices

The firmware is MIT-licensed ([LICENSE-SOFTWARE](LICENSE-SOFTWARE)). It contains or links the following third-party code. Each library keeps its own licence file in its source (`lib/` or the PlatformIO library folder); only names, licences and links are listed here.

## Libraries in the firmware

| Library | Licence | Where |
|---------|---------|-------|
| [RadioLib](https://github.com/jgromes/RadioLib) 7.8.1 (Jan Gromeš) | MIT | PlatformIO library; SX1262 / LoRaWAN |
| [BresserWeatherSensorReceiver](https://github.com/matthias-bs/BresserWeatherSensorReceiver) (matthias-bs, fork in `lib/`, see its `FORK.md`) | MIT | `lib/BresserWeatherSensorReceiver` |
| OneWire 2.3.8 (Jim Studt, Paul Stoffregen and contributors; fork in `lib/`, see its `FORK.md`) | MIT-style | `lib/OneWire` |
| [ArduinoJson](https://arduinojson.org) 7.4.3 (Benoît Blanchon) | MIT | PlatformIO library |
| [PubSubClient](https://github.com/knolleary/pubsubclient) 2.8 (Nick O'Leary) | MIT | PlatformIO library |
| [WiFiManager](https://github.com/tzapu/WiFiManager) 2.0.17 (tzapu) | MIT | PlatformIO library |
| [DallasTemperature](https://github.com/milesburton/Arduino-Temperature-Control-Library) 4.0.6 (Miles Burton) | MIT | PlatformIO library |
| [CayenneLPP](https://github.com/ElectronicCats/CayenneLPP) 1.6.1 (ElectronicCats) | MIT | PlatformIO library |
| [ESP8266 and ESP32 OLED driver for SSD1306 displays](https://github.com/ThingPulse/esp8266-oled-ssd1306) 4.6.2 (Daniel Eichhorn, ThingPulse) | MIT | PlatformIO library |
| [Adafruit BME280](https://github.com/adafruit/Adafruit_BME280_Library) 2.3.0 (Limor Fried, Kevin Townsend) | BSD-3-Clause | PlatformIO library |
| [Adafruit BMP280](https://github.com/adafruit/Adafruit_BMP280_Library) 3.0.0 | MIT | PlatformIO library |
| [Adafruit BMP3XX](https://github.com/adafruit/Adafruit_BMP3XX) 2.1.6 | BSD-3-Clause (Bosch Sensortec) | PlatformIO library |
| [Adafruit BusIO](https://github.com/adafruit/Adafruit_BusIO) 1.17.4 | MIT | PlatformIO library |
| [Adafruit Unified Sensor](https://github.com/adafruit/Adafruit_Sensor) 1.1.15 | Apache-2.0 | PlatformIO library |
| TfaWeatherSensorReceiver, FineOffsetSensorReceiver, DavisSensorReceiver | MIT | own code in `lib/` |
| [Arduino-ESP32](https://github.com/espressif/arduino-esp32) 3.3.x / ESP-IDF 5 (Espressif) | LGPL-2.1-or-later (Arduino core, per its `package.json`) / Apache-2.0 (ESP-IDF) | platform (pioarduino) |

The versions are the ones pinned in `platformio.ini`; each library's full licence text is in its own folder.

## Methods from other projects

| Project | Licence | What we took |
|---------|---------|--------------|
| [SX1262-LS](https://github.com/SAMS0N1TE/SX1262-LS) (© 2026 SAMS0N1TE) | MIT | Raw I/Q output of the SX1262 (register 0x0587, the clock on BUSY and the I/Q sign on MISO, settle time, restore) for the [raw I/Q capture](docs/wireless-sensors.md#raw-iq-capture); own implementation, no code copied |
| [sx1262-re](https://github.com/jeffersonpimenta/sx1262-re) (© 2026 Jefferson Pimenta) | MIT | The same I/Q output, sign timing per filter width; own implementation, no code copied |
