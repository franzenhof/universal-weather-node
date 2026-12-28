# Contributing to Universal Weather Node

Thank you for considering a contribution. New sensors, bug reports, translations, documentation, code and hardware are all welcome. You don't have to be an embedded C++ developer to help.

## Ways to contribute

1. **Radio traces for new or misbehaving sensors.** This is the most valuable help: it lets us add Bresser, Ecowitt / Froggit, TFA / LaCrosse, Davis and other 868 / 915 MHz sensors.
2. **Testing and bug reports** on your own hardware.
3. **Translations** (`i18n/`): improve the existing languages (English, German, French, Dutch).
4. **Documentation** (`docs/`): clearer setup steps, wiring examples, your use case.
5. **Code and hardware**: firmware, web interface, enclosures (`3dprint/`), PCBs (`pcb/`).

## Radio trace for a new sensor

If a wireless sensor is not recognised, shows wrong values or is received only now and then, the node can record what the sensor actually sends. No SDR stick is needed: the trace is recorded by the node itself.

**Please send traces from the node only, not rtl_433 or other SDR captures.** Our decoders and tests are built on the node's own trace format.

1. Capture a trace as described in [Capturing a radio trace for us](docs/wireless-sensors.md#capturing-a-radio-trace-for-us). In short: log page (`/api/log`), box *Radio trace*, filter *only unknown / failed packets* (or *only this ID*), 15 minutes, then *Download diagnostic file*.
2. [Open an issue with the template *New sensor / radio trace*](https://github.com/franzenhof/universal-weather-node/issues/new/choose) and attach the file, together with:
   - brand and exact model of the sensor (e.g. *Bresser 7-in-1*, *Ecowitt WS90*),
   - the band (868 or 915 MHz),
   - what the sensor's own display or console showed during the capture (e.g. `21.4 °C, 54 %, wind 12 km/h NNE`).

The trace contains the IDs and readings of all sensors in range, your neighbours' too, but never passwords, keys or your coordinates.

## Reporting bugs

Please check the [existing issues](https://github.com/franzenhof/universal-weather-node/issues) first, then use the template *Bug report*. Helpful details:

- board (e.g. Heltec WiFi LoRa 32 V4.3) and connected sensors (e.g. BME280),
- firmware version as shown on the status page (e.g. `4.0.11`),
- what you did, what happened, what you expected,
- after a crash or unexpected restart: the line *Last crash … in task … at …* from the status page.

**Never attach the core dump to a public issue.** It holds the node's memory at the time of the crash, passwords included. If we need it, we will ask for it privately.

See also [Troubleshooting](docs/troubleshooting.md).

## Code contributions

### Branches

- **`main` (4.x):** Heltec WiFi LoRa 32 **V4** (ESP32-S3R2 with PSRAM). All development happens here.
- **`3.x`:** the old line for the Heltec **V3**. Bug fixes only.

Open pull requests against `main`. Bug fixes are carried over to `3.x` by the maintainer, so you don't have to do it twice.

### How pull requests are taken over

The GitHub repository is a mirror of the project's own repository. A pull request is therefore not merged with the button: the maintainer takes the change over into the main repository, and it arrives back here with the next export. The pull request is then closed, and your contribution is credited in the commit message and the changelog.

### Setup and tests

- Build and test instructions: [Developer Notes](docs/development.md); a short tour of the code: [Architecture](docs/architecture.md).
- Host tests, no hardware needed: `node --test test/*.test.js`. Every pull request is built and tested automatically by GitHub Actions.
- New decoders and fixes need a test: C++ host tests are `test/firmware_<name>.cpp`, registered in `test/firmware_runtime.test.js`. A new decoder needs a real trace as test data.
- Texts in the web interface: `i18n/en.json` is the master; every key must exist in all four languages (en, de, fr, nl) and be used in the source ([Translations](docs/development.md#translations-web-interface)). A new language means more than one JSON file, so please open an issue first.
- Dashboard: edit `include/chart_page.h`; the build creates the compressed copy.
- Internal RAM is scarce: large or long-lived buffers belong in PSRAM.
- One feature or fix per pull request.

### What we don't accept

- **Code under GPL or other copyleft licenses.** The project is MIT / CERN-OHL-P. Protocols may be understood from any source, but code is not copied from GPL projects.
- **Transmit functions for command frames or a raw-send path** on 868 / 915 MHz.

### Pull request checklist

- [ ] Builds without new warnings (`pio run -e heltec_wifi_lora_32_V4`).
- [ ] `node --test test/` passes; new tests for new decoders or fixes.
- [ ] Documentation (`docs/`, `README.md`) and translations (`i18n/`) updated when user-visible behaviour or settings changed.
- [ ] The description explains what was changed and why.

## Licensing

By contributing you agree that your contribution is licensed under the project's licenses:

- **Software, firmware, web interface:** [MIT License](LICENSE-SOFTWARE)
- **Hardware, PCBs, 3D models:** [CERN-OHL-P v2](LICENSE-HARDWARE)
