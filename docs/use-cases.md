# Use Cases

What people do with the node: fourteen scenarios, each with what you need, what to set and where it is described in detail. The hardware variants with prices are in [Example Setups](example-setups.md).

[← back to README](../README.md)

| | Scenario | In short |
|---|---|---|
| [A](#a-ecowitt-sensors-without-a-cloud) | Ecowitt sensors without a cloud | a few wireless sensors → own dashboard, Home Assistant, AWEKAS |
| [B](#b-model-airfield-island-mode) | Model airfield, island mode | own Wi-Fi at the field, optionally online over LoRaWAN and a second node at home |
| [C](#c-davis-sensors-wired) | Davis sensors, wired | Vantage Pro2 sensors on the PCB, no batteries outside |
| [D](#d-a-sensor-at-the-end-of-the-world) | A sensor at the end of the world | pasture, hut, garden plot without Wi-Fi → LoRaWAN → home |
| [E](#e-sensor-of-brand-a-at-the-console-of-brand-b) | Sensor of brand A at the console of brand B | the node passes values on as an Ecowitt or IT+ sensor |
| [F](#f-garden-greenhouse-watering) | Garden, greenhouse, watering | soil moisture, frost alarm, automations in your home-automation system |
| [G](#g-observatory-and-astrophotography) | Observatory and astrophotography | sky temperature, cloud cover, dew |
| [H](#h-off-grid-station-on-solar-power) | Off-grid station on solar power | Victron charger and battery data over LoRaWAN |
| [I](#i-school-university-workshop) | School, university, workshop | several nodes, TTN, Grafana, open licences |
| [J](#j-push-alarm-for-heavy-rain-storm-or-frost) | Push alarm for heavy rain, storm or frost | a message on the phone when it matters |
| [K](#k-distributed-station-several-nodes-in-the-lan) | Distributed station | several nodes in the LAN combine their values |
| [L](#l-next-to-the-makers-console) | Next to the maker's console | the console keeps running, the node listens in |
| [M](#m-without-internet-and-cloud) | Without internet and cloud | what works entirely in your own network |
| [N](#n-loxone-and-other-udp-receivers) | Loxone and other UDP receivers | the Miniserver gets every value by UDP push: shading, wind protection, skylights |

More ideas in short [at the end](#more-ideas).

## A: Ecowitt sensors without a cloud

**Situation:** two or three Ecowitt sensors (e.g. a WS90 or WS80, a WH31 in the greenhouse, a WH40 rain gauge), and the values should stay at home — and still go to AWEKAS or Weather Underground.

**What you need:** a Heltec V4 ([Minimal Wireless Build](minimal-build.md), no PCB, no soldering) and the sensors (868 MHz versions). No Ecowitt gateway: the node receives the sensors itself.

**Set up:**

1. *Wireless sensor type* *Auto (search)* or *Fine Offset / Ecowitt / Froggit*; mark your sensors ★ *Mine*, hide the neighbours' ([Mine, Received, Hidden](wireless-sensors.md#mine-received-hidden)).
2. *Settings → Calculations → Derived station values:* which sensor feeds temperature, wind, rain … ([Station values](wireless-sensors.md#station-values)).
3. *Settings → Outputs:* MQTT with Home Assistant discovery ([MQTT and Home Assistant](mqtt-home-assistant.md)), AWEKAS / Weather Underground / Weathercloud ([Weather Networks](weather-networks.md)). Soil, leaf wetness, air quality and snow height go along through the weather network's [field mapping](settings.md#extra-values).

**Result:** the [dashboard](web-dashboard.md) in your LAN with history and records, one Home Assistant device per sensor, the uploads to the weather networks — no account with the sensor maker, no cloud in between. The node also takes a sensor out of reach of the gateway's spot, and a BME280 adds the pressure.

## B: Model airfield, island mode

**Situation:** a model airfield (or a gliding site, a camp, a boat) without Wi-Fi and often without mobile data. Pilots want wind, gusts and direction on their phone.

**What you need:** a node with wind sensors at the field — wired Davis on the PCB ([C](#c-davis-sensors-wired)) or a wireless WS80 / WS90 / Bresser 7-in-1 — and power (mains, or [solar](#h-off-grid-station-on-solar-power)).

**Set up:** *Settings → System → Own access point* to *always*, a password, the display shows a Wi-Fi QR code. Pilots scan it, the phone joins, the dashboard opens by itself — without internet and without an app. The node takes the clock from the first phone. All steps: [At the Airfield](airfield.md).

**Optionally online — over a second node at home:** the field node also sends its values over **LoRaWAN** to The Things Network ([LoRaWAN → TTN](lorawan.md#the-things-network-ttn)). A second node at home (any 4.x node with Wi-Fi) takes them as a [TTN network sensor](network-sensors.md#the-things-network-ttn) within seconds; mark it ★ and select it as the value source there, and the home node uploads the airfield's wind to **AWEKAS**, Weather Underground or Windy and shows it on its dashboard and in Home Assistant. Club members at home see the field before they drive out.

**Limits:** LoRaWAN needs a TTN gateway in range of the field — check the [TTN map](https://www.thethingsnetwork.org/map) and [ttnmapper.org](https://ttnmapper.org); otherwise an own gateway (e.g. The Things Indoor Gateway at a member's house nearby). The access point serves up to 8 phones at once.

## C: Davis sensors, wired

**Situation:** an old Davis Vantage Pro2 whose console is broken, or new Davis spare sensors — the most accurate wind and rain, no batteries outside.

**What you need:** the PCB (V4 Full or V4 Light, [PCB](pcb.md)) with the Davis anemometer and rain gauge on their RJ11 jacks, a BME280, optionally DS18B20 probes. Prices and details: [Example Setups → A](example-setups.md#a-davis-wired-sensors-on-the-custom-pcb).

**Result:** every anemometer pulse counted in hardware, the gust as the highest 3-second mean (WMO), every rain tip counted at once. Dashboard, Home Assistant, weather networks, LoRaWAN as with every other setup — and with [virtual sensors](#e-sensor-of-brand-a-at-the-console-of-brand-b) the Davis values also appear at an Ecowitt console as a WH65.

A wireless Davis ISS can be received too (confirmed on the US 915 MHz band, still experimental on 868 MHz; [Davis wireless](wireless-sensors.md#davis-wireless-experimental)).

## D: A sensor at the end of the world

**Situation:** a pasture, a mountain hut, a weekend house or a garden plot — no Wi-Fi, no internet, maybe no mains power. The values should still show at home.

**What you need:** a node at the remote site with LoRaWAN, a free TTN account, a node at home.

**How it works:** the remote node sends over LoRaWAN to TTN; the home node gets the uplinks live from TTN's MQTT server and treats them like a sensor of its own — history, value sources, Home Assistant device, and on to the Ecowitt console in the living room as a virtual WH65. No server of your own, no port forwarding. Set-up and picture: [Network Sensors → Use case](network-sensors.md#use-case).

Without mains power: see [H](#h-off-grid-station-on-solar-power).

## E: Sensor of brand A at the console of brand B

**Situation:** an Ecowitt console or gateway (GW1100, GW2000 …) at home, and a sensor it does not know: a Bresser or TFA sensor, a wired Davis anemometer, a BME280, a DS18B20 probe in the pond — or the other way round, a LaCrosse / TFA IT+ station that should show a value of another sensor.

**How it works:** the node receives or measures the value and **sends it on as an ordinary wireless sensor** — WH31, WH40, WN32P, WH65 / WS69, WN34 for Ecowitt, TX29 / TX35 for IT+, up to 8 at once. The console, the Ecowitt app, WSView or the FOSHKplugin then show it like an original sensor. Examples:

- a Bresser thermo-hygro sensor → a virtual WH31 on a free channel;
- wired Davis wind and rain → a virtual WH65 (wind, gust, direction, rain);
- the board's BME280 → a virtual WN32P (temperature, humidity, pressure);
- a sensor the gateway cannot hear (dead spot) → passed on by the node from where it does hear it.

**Set up:** *Settings → Outputs → Virtual sensors*, one slot per sensor, a value name per field (e.g. `garten_temp`). Types, fields and intervals: [Virtual Sensors](virtual-sensors.md).

**Limits:** only on **868 MHz** (Europe); on 915 MHz the virtual sensors stay off ([why](wireless-sensors.md#usa--canada-915-mhz-experimental)). The node sends only sensor frames with its own values under its own ID — never commands, never a foreign sensor's ID ([The red line](virtual-sensors.md#the-red-line)). Whether every IT+ station accepts the longer IT+ intervals is not tested yet.

## F: Garden, greenhouse, watering

**Situation:** soil moisture and soil temperature in the beds, the temperature in the greenhouse, a frost warning in spring — and watering by need, not by timer.

**What you need:** e.g. WH51 soil moisture sensors (several), a WN34 soil temperature probe, a WH31 in the greenhouse, optionally a WH55 leak sensor — all received by the node.

**Set up:**

- **Alarms on the node** ([Alarms](alarms.md)): the ready-made **frost** rule, or a rule on the greenhouse WH31 ("below 2 °C for 10 min"), a rule on a WH51's soil moisture ("below 25 %"), a leak rule — as a push message (ntfy, Pushover, Telegram), webhook or MQTT.
- **Watering in your home-automation system:** the sensors appear in Home Assistant / ioBroker over MQTT; the automation there switches the valve.
- A WH51 can be calibrated in your soil (two points, dry and wet, [Soil moisture](wireless-sensors.md#names-ecowitt-ids-rain-and-lightning-per-sensor)).

**Note:** the node itself switches nothing by radio. Valves and pumps belong wired to your local controller (Home Assistant, a PLC, a relay board), which also decides what happens when a value is missing.

## G: Observatory and astrophotography

**Situation:** is the sky clear tonight, is dew coming, is the wind too strong for the telescope?

**What you need:** an **MLX90614** infrared thermometer looking straight up (free view of the sky — glass and acrylic block the infrared), optionally a VEML7700 or BH1750 for the brightness, a BME280 or SHT4x for the dew point. All on the four I²C wires, found by themselves ([More I²C sensors](minimal-build.md#more-i2c-sensors)).

**Result:** sky temperature and **cloud cover** (air minus sky temperature: 25 K and more = clear, 5 K and less = overcast) on the status page, as placeholders `{sky}` / `{cloud}` and as Home Assistant entities — e.g. an automation that opens the roof when clear and switches the dew heater. The node's own **fog / dew** warning works as a ready-made [alarm rule](alarms.md#rules).

**Limits:** the cloud-cover thresholds (25 K / 5 K) are a first estimate, not yet checked against real nights — reports welcome. Very dry, cold air and fog shift the estimate.

## H: Off-grid station on solar power

**Situation:** a station far from any socket — a field, a hut, a model airfield — running on a solar panel and a battery.

**What you need:** the **V4 Full** PCB (wide-range input 6–29 V, VE.Direct), a Victron MPPT charge controller, a panel and a battery; wired wind and rain sensors ([C](#c-davis-sensors-wired)).

**Result:** the Victron's battery voltage and current and the load current go into the **LoRaWAN uplink** with the weather ([CayenneLPP channels](lorawan.md#cayennelpp-channels)), so you see at home whether the battery gets through the winter. The **low-power mode** lets the node sleep between samples while wind and rain pulses are still counted ([Low-Power Mode](lorawan.md#low-power-mode-lora-only)) — only while Wi-Fi and wireless sensors are off.

**Limits:** the power saving of the low-power mode is not measured on real hardware yet. An INA226 / INA219 (I²C) measures a DC circuit without a Victron, but its values are not in the LoRaWAN payload.

## I: School, university, workshop

**Situation:** a class or a course builds weather stations — each participant one node, the data in one place.

**What you need:** per participant a Heltec V4 with a BME280 (or a wireless sensor) — the [Minimal Wireless Build](minimal-build.md), installed from the browser in a few minutes; a TTN application for all nodes; optionally an own TTN gateway in the classroom.

**Result:** every node sends over LoRaWAN to TTN or over Wi-Fi to a database: [InfluxDB / VictoriaMetrics push or Prometheus `/metrics`](api.md#endpoints) → Grafana for comparing the stations. An [SCD41](minimal-build.md#more-i2c-sensors) turns a node into a CO₂ meter for the classroom. Firmware MIT, hardware CERN-OHL-P: everything may be studied, changed and passed on ([License](../README.md#license)). The [HTTP API](api.md) is documented for own displays and apps.

## J: Push alarm for heavy rain, storm or frost

**Situation:** you want to know at once when it pours (close the skylight, check the cellar drain), when a storm comes up (awning, garden furniture, the model on the field), or when frost threatens (cover the plants, drain the outdoor tap) — at home or on the way.

**What you need:** any node with rain, wind and temperature — wired or wireless — and a push service: [ntfy](https://ntfy.sh) (free, no account needed), Pushover or Telegram.

**Set up:** *Settings → Alarms*, enter a channel and press its test button; then add rules ([Alarms](alarms.md)):

| Alarm | Rule |
|---|---|
| **Heavy rain** | rain rate above e.g. 15 mm/h, or rain last hour above 10 mm; priority 4 |
| **Rain starts** | ready-made rule (rain rate above 0.1 mm/h) — the skylight warning |
| **Storm, gusts** | gust above e.g. 60 km/h for 2 min; with the all-clear message when it calms down |
| **Storm, pressure** | ready-made rule: pressure falling 6 hPa or more in 3 h — often hours before the wind |
| **Thunderstorm** | a WH57 lightning sensor: lightning distance below e.g. 10 km |
| **Frost** | ready-made rule (the node's frost warning), or temperature below 1 °C; for the greenhouse a rule on its own sensor |

Each rule has a hysteresis (raise and clear threshold), a minimum duration against single spikes, a repeat interval and a priority — Pushover's emergency priority repeats until you acknowledge it. The rules run on the node every 30 s, independent of a cloud or a home-automation server; the same alarms also go to MQTT / Home Assistant if you want.

**Limits:** a push message needs internet at the node (Wi-Fi). A sensor that went silent never raises an alarm on its values — add a *silent for* rule for the important wireless sensors, so a dead battery does not hide a storm.

## K: Distributed station, several nodes in the LAN

**Situation:** the best place for each sensor is a different one — the anemometer on the roof mast, the rain gauge in the open garden, the thermometer in a shaded meadow, the cable runs are long. Or there are several stations (house, garden house, workshop) that should show each other's values.

**How it works:** each place gets its own node; they are coupled over the LAN (or Wi-Fi, or a VPN). A node takes up to **4 other nodes** as [network sensors](network-sensors.md) with the ready-made format *Universal Weather Node* — over **REST** (`http://<other node>/api/data`, no login needed) or **MQTT** (`<prefix>/data` on your broker). It reads their temperature, humidity, station pressure, wind, gust, direction, rain, UV and light and treats each node like a sensor of its own: ★, display name, history, Home Assistant device.

**Set up:** on the main node, *Settings → Sources → Network sensors*, one slot per other node; then *Settings → Calculations → Derived station values*: wind from the roof node, rain from the garden node, temperature from the meadow node. The main node computes the derived values (dew point, feels-like …) from the combined values and uploads to the weather networks as **one** station. Every node can do the same with the others — they exchange their values in every direction, and each keeps its own dashboard.

**Limits:** a network sensor carries the other node's main values, not its individual wireless sensors (those go over MQTT per sensor, `<prefix>/rf/<custom ID>`, and can be taken as a JSON network sensor). A value that does not arrive within the freshness window (default 10 min) goes stale and is no longer used — a dropped link never freezes an old value. Far apart without LAN: LoRaWAN and TTN ([D](#d-a-sensor-at-the-end-of-the-world)).

## L: Next to the maker's console

**Situation:** there is already an Ecowitt, Froggit, Bresser, TFA or Davis console in the living room, and the family likes it. The node is to add a dashboard, history, Home Assistant and weather-network uploads — without touching what works.

**How it works:** the node **only listens** to the wireless sensors. Receiving does not disturb anything: the sensors send as before, the console receives as before, no pairing, no change at the sensors. Console and node run side by side, as long as you like — the node is simply one more receiver, like a second console. Taking it away again changes nothing either.

**Set up:** as in [A](#a-ecowitt-sensors-without-a-cloud): mark your sensors ★, choose the value sources, switch on the outputs you want. The rain total of a ★ sensor can start at the number your console shows (*Rain total* in the sensor table), and the sensor table shows the short Ecowitt IDs the console uses ([Names, Ecowitt IDs, rain and lightning per sensor](wireless-sensors.md#names-ecowitt-ids-rain-and-lightning-per-sensor)).

**Good to know:** the node transmits nothing unless you switch it on — LoRaWAN and [virtual sensors](#e-sensor-of-brand-a-at-the-console-of-brand-b) are off by default; virtual sensors use their own IDs and never a sensor's ID that the console knows. A Davis ISS received by radio is listened to the same way (experimental); wired Davis sensors are connected to one device only, the node *or* the console.

## M: Without internet and cloud

**Situation:** no internet at the site, or none wanted — the station is to run entirely in your own network, without any account or cloud. The node is built for that: it measures, computes and stores everything itself, and over Wi-Fi it fetches nothing by default.

**Works without internet:**

| | |
|---|---|
| **Measuring** | all wireless and wired sensors, derived values (dew point, feels-like, QNH / QFF, warnings), records, sun and moon |
| **Dashboard and history** | in your LAN or on the node's [own Wi-Fi](airfield.md); history up to 2 years on the node, kept across restarts and updates; [history backup](settings.md#history-backup) as a file |
| **Home automation** | MQTT to a broker in your LAN, Home Assistant discovery, ioBroker, [Loxone](loxone.md), the [HTTP API](api.md) |
| **Databases** | InfluxDB / VictoriaMetrics in your LAN, Prometheus scraping `/metrics` → Grafana |
| **Alarms** | to MQTT / Home Assistant, a webhook in your LAN, or an [ntfy](https://ntfy.sh) server of your own (the server address is a setting) |
| **Time** | an NTP server in your LAN (e.g. the router; the time server is a setting), a GNSS module, a DCF77 radio-clock WH31, the phone on the dashboard, LoRaWAN network time |
| **LoRaWAN** | with an own gateway and ChirpStack in your network instead of TTN |
| **Distributed** | several nodes exchange their values over the LAN ([K](#k-distributed-station-several-nodes-in-the-lan)); [virtual sensors](#e-sensor-of-brand-a-at-the-console-of-brand-b) to a console |
| **Firmware update** | upload the `.bin` file in *Settings → System → Firmware update* (downloaded elsewhere) |

**Needs internet:** the weather networks (AWEKAS, Weather Underground, Windy …), push messages over the public ntfy.sh, Pushover or Telegram, the update check, TTN and a TTN network sensor.

**Set up:** nothing special — leave the weather networks and the update check off, point MQTT, the time server and the alarm channels at addresses in your network. Without a time source at all the node still measures; "today", the records and the history wait for the clock.

## N: Loxone and other UDP receivers

**Situation:** a Loxone Miniserver runs the house — blinds, awning, skylights, heating — and should react to the own weather station instead of an internet weather service: retract the awning in a gust, close the skylight when it rains, shade by the sun's position.

**How it works:** the node **pushes** every value as a small UDP datagram `name=value` to the Miniserver, after each measurement cycle or at its own interval — no LoxBerry, no polling, no cloud. Main values (temperature, wind, gust, direction, rain rate, rain today, pressure …), derived values (dew point, feels-like, pressure tendency, frost / fog warnings), **sun and moon** (sunrise, sunset, sun elevation, clear-sky radiation — for shading) and every ★ wireless sensor under its custom ID (`greenhouse_temp`, `garden_soilMoisturePct` …).

**Set up:**

1. Node: *Settings → Outputs → Loxone (UDP)* — the Miniserver's IP, port (default 7000), optionally a prefix to tell several nodes apart.
2. Loxone Config: a *Virtual UDP Input* on that port and one *Virtual UDP Input Command* per value, e.g. `windGust=\v`, `rainRate=\v`, `astroSunElevation=\v`.

All names and the alternative (the Miniserver polls `/api/data` as a *Virtual HTTP Input*): [Loxone](loxone.md).

**Other receivers:** the same plain `name=value` datagrams can be read by any UDP listener — Node-RED (*udp in*), a small script, a PLC — without a broker.

**Good to know:** a value that is not valid at the moment (sensor silent) is not sent, so Loxone keeps its last value — let the Miniserver watch the age (`S_age` per sensor) for safety functions like wind protection. The Miniserver switches the motors, wired, as before; the node only delivers the readings. *The UDP push is not yet tested with a real Miniserver — reports welcome.*

## More ideas

- **Snow height:** an Ecowitt LDS01 laser distance sensor above the ground → snow height on the dashboard and to AWEKAS (field 13, with the snow-free distance, [field mapping](settings.md#extra-values)).
- **A second station of your own, far away:** its values over MQTT or REST (e.g. over a VPN) on the home dashboard, with its own history and Home Assistant device ([Network Sensors](network-sensors.md#use-case)).
- **Own display:** an e-paper frame or a wall tablet against the documented HTTP API ([Building Your Own Display or App](api.md)).
- **Range test:** a node points a TTN network sensor at its own device and sees the gateways, RSSI and SNR of its own uplinks ([Network Sensors → TTN](network-sensors.md#the-things-network-ttn)).

Your setup is not here? Tell us — in the [issues](https://github.com/franzenhof/universal-weather-node/issues) or the forums.
