# OneWire – universal-weather-node fork

Upstream: https://github.com/PaulStoffregen/OneWire, release 2.3.8 (as installed by PlatformIO
`paulstoffregen/OneWire@2.3.8`). MIT-style license (Jim Studt, Paul Stoffregen and contributors), kept in
`OneWire.cpp`. Only `OneWire.cpp`, `OneWire.h` and `util/` are included.

## Change

1. **`directModeOutput()` on the ESP32-S3** (`util/OneWire_direct_gpio.h`): upstream refuses output on every pin
   above 33 ("pins above 33 can be only inputs") - true for GPIO34-39 of the classic ESP32, wrong for the
   ESP32-S3, where every GPIO can drive. With the 1-Wire bus on GPIO43 (Heltec V4 without PCB, V4 Full, V4 Light,
   and the V4 on PCB v2.0 in 3.x; the V3 uses GPIO5) the line was never pulled low: no reset pulse, no presence pulse, "no sensor
   found". The check now applies to the classic ESP32 only (`CONFIG_IDF_TARGET_ESP32`).

`platformio.ini` ignores the registry OneWire (`lib_ignore = OneWire`, which DallasTemperature pulls in as a
dependency), so this copy (library name `OneWireUwn`, header `OneWire.h`) is the only one built.
