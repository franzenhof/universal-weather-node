# Glossary

The words this documentation uses, in plain language, in alphabetical order.

[← back to README](../README.md)

**Admin password** — the password of the node's web interface (user `admin`). Set in the [setup wizard](installation.md#setup-wizard) (step 2) or under *Settings → System*. Without it the settings are locked once the wizard is finished.

**Base cycle** — the measurement cycle, shortened if an output sends more often (to the greatest common divisor of the intervals, never below 10 s). At its end all values are evaluated once. See [Measurement and Aggregation](values.md#measurement-and-aggregation).

**Custom ID** — the short name you give a ★ sensor (letters, digits, `_`, `-`). It stays the same after a battery change and appears in MQTT topics, Home Assistant and formulas, e.g. `garden.temp`. See [Mine, Received, Hidden](wireless-sensors.md#mine-received-hidden).

**Hidden (✕)** — a wireless sensor you told the node to ignore (usually a neighbour's). It is not stored and not sent anywhere.

**Measurement cycle** — how often the node evaluates its values for the status page, display, dashboard, records and alarms. Default 30 s, set between 10 and 600 s (the *Measurement* setting in the Values settings). The outputs (LoRaWAN, MQTT, weather networks) send on their own intervals. See [Measurement and Aggregation](values.md#measurement-and-aggregation).

**Mine (★)** — a wireless sensor you marked as yours. It becomes a *logical sensor*: it keeps its number, name and Home Assistant device when the battery change gives it a new radio ID. The other states are *Received* (○, heard but not marked) and *Hidden* (✕). See [Mine, Received, Hidden](wireless-sensors.md#mine-received-hidden).

**Node** — the Heltec board with this firmware: the thing you flash, set up and open in the browser (`<name>.local`). Not to be confused with the *station*.

**Radio ID** — the number a wireless sensor sends with every packet. Many sensors get a new one at every battery change; the ★ sensor's custom ID stays.

**Radio plan** — the node's one radio chip has to receive your sensors, send LoRaWAN and (optionally) send virtual sensors. The radio plan decides who uses it when, so that a sensor's expected packet is not lost to something else. See [Radio plan](design/radio-plan.md).

**RSSI** — the signal strength of a received packet in dBm. Closer to 0 is stronger; the setup wizard calls a sensor *good* at -85 dBm or stronger, otherwise *weak*. See [Wireless Sensors](wireless-sensors.md).

**Setup access point** — the node's temporary open Wi-Fi network `WeatherNode-XXXX` (no password), used for the first setup: it opens by itself on a new node, with the PRG button held for 3 s, and at every start with Wi-Fi on but no network stored. See [Setup Access Point](installation.md#setup-access-point).

**Station** — the weather station as a whole, or the outdoor set of wireless sensors (*your wireless station*). In the settings, *station values* are the main readings (temperature, humidity, pressure, wind, rain ...) that the outputs send; you choose which sensor feeds each one.

**Value** — one measured or computed number with a name, a unit and a source, e.g. `garden.temp`. Everything the outputs send or the dashboard draws is a value. See [Measurement, Derived Values and Units](values.md).

**Value pool** — the node's table of the named values its sensors deliver (wireless, wired and network sensors). Settings, formulas, alarms and outputs look values up there by name.

**View** — a way of looking at one value: the value itself, or e.g. its 10-minute average, today's maximum or the rain of the last hour. A view is written after the value, `station.rain.today`. See [Station names (views)](values.md#station-names-views).

**Wireless station** — an outdoor weather station that sends its measurements by radio (868 MHz, in some regions 915 or 921 MHz), e.g. a Bresser 7-in-1 or an Ecowitt array. The node receives it directly, no console needed.

**★ sensor** — see *Mine*.
