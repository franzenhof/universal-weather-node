# Documentation

Where to start and where to find what. New here? Follow the path below once; everything else is by goal.

[← back to the project README](../README.md)

## Start here: a wireless station in six steps

For a Heltec V4 with your Bresser, Ecowitt / Froggit, TFA or Davis sensors, no custom PCB. Each step ends with what you should see.

1. **Buy** the board, an antenna and a power supply: [What to Buy](../README.md#what-to-buy) (examples with prices: [Example Setups](example-setups.md)). *You should see:* a Heltec WiFi LoRa 32 V4 with an 868 MHz antenna on the LoRa socket.
2. **Install the firmware** in the browser, over USB: [Installing the Firmware](installation.md#installing-the-firmware-browser-no-software). *You should see:* the display shows a Wi-Fi QR code.
3. **Set up** with your phone: scan the QR code, follow the wizard (language, password, your Wi-Fi, location, units): [Setup Access Point](installation.md#setup-access-point) and [Setup Wizard](installation.md#setup-wizard). *You should see:* the display shows a QR code of the node's address in your network.
4. **Mark your sensors ★:** [Quick start for wireless sensors](wireless-sensors.md#quick-start-wireless-station). *You should see:* your sensors in the status page's *Wireless sensors* box.
5. **Add the air pressure** (recommended): a BME280 on four wires, [Minimal Wireless Build](minimal-build.md). *You should see:* temperature, humidity and pressure on the dashboard.
6. **Connect one output:** [Home Assistant](mqtt-home-assistant.md), [WeeWX](weewx.md) or a [weather network](weather-networks.md), all under *Settings → Outputs*. *You should see:* the node as a device in Home Assistant, or the first upload accepted.

Something not working: [Troubleshooting](troubleshooting.md). A word you don't know: [Glossary](glossary.md).

## By goal

| I want to … | Read |
|-------------|------|
| see what the display shows, wake it up, turn it | [The Display](display.md) |
| understand the dashboard, the status page, the page per sensor | [Web Interface](web-dashboard.md) |
| change a setting, find what a field does | [Configuration](settings.md) |
| know what a value means, how it is measured and aggregated | [Values](values.md) |
| get a message when something happens (frost, gust, a silent sensor) | [Alarms and Notifications](alarms.md) |
| use ioBroker or Loxone | [ioBroker](iobroker.md), [Loxone](loxone.md) |
| bring a far-away node home (LoRaWAN / TTN, plain LoRa, another station over MQTT / REST) | [Network Sensors](network-sensors.md), [UWN-Link](uwn-link.md), [LoRaWAN](lorawan.md) |
| know how a sensor model behaves on the air (interval, repeats, strength, battery) | [Wireless Sensor Notes](sensor-notes.md) |
| let the node transmit values as an Ecowitt or TFA sensor | [Virtual Sensors](virtual-sensors.md) |
| use the node where there is no Wi-Fi (model airfield) | [At the Airfield](airfield.md) |
| wire wired sensors (Davis cups and vane, reed switches, DS18B20), order the PCB | [Custom PCB and Wired Sensors](pcb.md) |
| see what others do with it | [Use Cases](use-cases.md) |
| fetch the values from my own program or display | [HTTP API](api.md) |
| build from source, run the tests; read the code | [Developer Notes](development.md), [Architecture](architecture.md), [Contributing](../CONTRIBUTING.md) |
