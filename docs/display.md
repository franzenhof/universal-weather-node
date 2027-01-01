# The Display

What the small screen on the Heltec board shows, when it is on, how to turn it and what the setup screens mean.

[← back to README](../README.md)

The Heltec V4 has a built-in **128 × 64 pixel OLED**. It is switched on and off by itself (it wears out when it is lit all day), so a dark display is normal. All options are in *Settings → Display* ([every setting in detail](settings.md#display)); they apply at once, no restart.

## Waking it up and moving on

| You do | What happens |
|--------|--------------|
| **Press PRG briefly** | Display off: it switches on. Display on with several screens ticked: the **next screen**. |
| **Hold PRG for 3 s** | Opens the [setup access point](installation.md#setup-access-point); the display shows its Wi-Fi QR code (see below). Held again while it is open: closes it, the display shows the values again. |
| **Settings → Display → Switch the display on now** | Same as a short press, for a node whose button is behind a closed case. |

*What you should see:* after a short press the display lights up with the first ticked screen; with more than one screen ticked it changes by itself every few seconds (*Next screen every*, default 5 s).

How long it stays on is the setting *Display on*:

- **for 20 s after PRG** (default): dark until you press the button.
- **for N minutes after PRG**: the same, with a time of your choice (1–120 min).
- **always**: lit all the time, except in the night hours. At night a press still lights it for 20 s.

After every start the display is lit for **10 minutes** (for the address on the status screen, for example after the setup). Until the setup wizard is finished it stays on, also at night, and shows where to open the node.

**Night off** (*Night off from / until*, local hours 0-23, for example 22 and 6; equal = never) switches an *always* display off at night. It needs the node's clock; without a valid time the night hours are not applied.

## Screens

Tick the screens you want under *Display → Screens*; the display cycles through the ticked ones. Default: *classic* and the Wi-Fi QR code (which exists only while the node's [own access point](settings.md#own-access-point) runs).

| Screen | Shows |
|--------|-------|
| **Classic** | The screen of older firmware: wind (direction, speed, gust), the cycle counter and rain, temperature / humidity / pressure, battery (if measured), and at the bottom the result of the last LoRaWAN uplink; without LoRaWAN the node's address (*http://...*) and the state of the wireless receiver (*RF: searching sensor...*, or the number of sensors) |
| **Temperature** | Big temperature, humidity, dew point, feels like |
| **Wind** | Mean speed, gust, compass point and degrees |
| **Rain** | Rain today, last hour, rain rate |
| **Pressure** | Sea-level pressure, change in 3 hours with an arrow, weather trend word |
| **Status** | Address and Wi-Fi signal, `<name>.local`, number of wireless sensors, number of active alarms |
| **Custom 1 / 2** | Two screens with lines of your own ([placeholders](settings.md#custom-screens)) |
| **Wi-Fi QR code** | Only while the node's own access point runs: the join code with name, password and address |

A screen without a value shows *no data* (or `--`): the source is not there yet or not set ([values](values.md)).

Optional: **battery voltage** top right on every screen (*USB* without a battery), **brightness** and **orientation** (*normal* or *rotated by 180°*). The orientation is applied from the start screen on. Exception: the *cfgdata missing* error screen appears before the settings can be read and is always shown in the normal orientation.

## The setup screens

While the node is being set up the display shows only the way in:

1. **Setup access point open** (new node, or after PRG for 3 s): a **Wi-Fi QR code** on the left, on the right the network name `WeatherNode-XXXX`, *no password* (it is an open network), the address `192.168.4.1` and the number of phones joined (e.g. `1 / 8`). Scan the code with the phone's camera and the phone joins. The display is dimmed a little here, because a bright code is hard for a phone camera to read.
2. **After the Wi-Fi was chosen in the wizard** (step 3): the node has moved into your network. The display shows a **QR code of its new address** (`http://<ip>/`), *Setup: in your Wi-Fi* and the address as text. Put the phone back into your Wi-Fi, scan the code and the wizard goes on with step 4. This screen stays until the wizard is finished.
Without LoRaWAN the two bottom lines of the classic screen also help until the wizard is finished: *Open in browser:* with the address once the node is in your network, or *No Wi-Fi set / Hold PRG 3 s* when no network is stored and the setup access point is closed.

More: [Setup access point](installation.md#setup-access-point), [Setup wizard](installation.md#setup-wizard).

## Screensaver

An always-lit display burns in. The **screensaver** takes the display over now and then for a few seconds: a *brief blank*, a *moving dot*, a *walking figure* that reacts to the weather, or *weather icons*. Settings: *Screensaver*, *every* (1-60 min), *lasts* (3-30 s). It runs only while the display is on, and a press of PRG ends it. The figure's animations: [Screensaver: the walking figure](settings.md#screensaver-the-walking-figure).

## Status LED

The white LED on the board is separate from the display: off, a heartbeat every 2 s, a flash per packet of your ★ sensors or per packet of any sensor (*Display → Status LED*). It works with the display off.

## Troubleshooting

| Symptom | Check |
|---------|-------|
| Display stays dark | Press PRG briefly (the default is dark until pressed). *Display on = always* is dark in the night hours. |
| Display shows *cfgdata missing!* | The flash has the wrong partition table: install the `-factory.bin` over USB ([Troubleshooting](troubleshooting.md)). |
| Upside down | *Settings → Display → Orientation*. |
| The QR code does not scan | Hold the phone 15-20 cm away and still; or choose `WeatherNode-XXXX` in the phone's Wi-Fi list and open `http://192.168.4.1`. |
