# ioBroker

Four ways to get the node's values into [ioBroker](https://www.iobroker.net/): MQTT (with the broker inside ioBroker or an external one), the Ecowitt protocol straight into the *sainlogic* adapter, and LoRaWAN. Commands go back on the MQTT command topic.

[← back to README](../README.md)

Thanks to Bluefox in the ioBroker forum for the tips this page is built on.

## MQTT

Set up MQTT once in *Settings → Outputs → MQTT* (broker, user / password, topic prefix — see [MQTT and Home Assistant](mqtt-home-assistant.md)). The node publishes the measurement JSON on `<prefix>/data` and one JSON per wireless sensor on `<prefix>/rf/<custom ID>`; with *Also one topic per value* also every selected value on its own topic. Which way into ioBroker depends on where the broker runs.

### The ioBroker *mqtt* adapter as the broker (node → ioBroker directly)

Install the **mqtt** adapter, set it to *Server / broker* (port e.g. `1883`, user and password if you want) and enter its host, port and credentials in the node. The adapter creates a state for every topic the node publishes. This works best with the **per-value topics** (below): every value is a state of its own. `<prefix>/data` arrives as one JSON text state.

### The *mqtt-client* adapter to an external broker

With a broker of its own (Mosquitto, the one of Home Assistant, ...) install the **mqtt-client** adapter and subscribe to the node's topics, e.g. `<prefix>/rf/+` and `<prefix>/data`. From adapter version **4.1.0** it can turn a JSON message into one state per field: tick [*Split JSON into states for topics*](https://github.com/iobroker-community-adapters/ioBroker.mqtt-client#split-json-into-states-for-topics) (the adapter's documentation has the exact wording and the per-subscription switch) for `<prefix>/rf/+` and `<prefix>/data`. Then `temp`, `humidityPct` or the entries below `values` become states, and every wireless sensor gets its own folder.

### One topic per value, with metadata

*Settings → Outputs → MQTT → Also one topic per value* publishes the values MQTT has selected as plain numbers (in the units of *Settings → Basics → Units*):

| Topic | Content |
|-------|---------|
| `<prefix>/station/<value>` | e.g. `garden/station/temp` = `21.5` |
| `<prefix>/sensors/<custom ID>/<value>` | e.g. `garden/sensors/greenhouse/hum` = `55`; a selected view adds `/<view>` |
| `<prefix>/meta/station/<value>`, `<prefix>/meta/sensors/<custom ID>/<value>` | a **retained** description of the value, see below |

The description is a JSON on a branch of its own, **not** below the value topic (ioBroker would otherwise make a child of a state):

```json
{"name":"greenhouse hum","unit":"%","quantity":"humidity","type":"number","min":0,"max":100}
```

`name` is the custom ID and the value, `unit` follows the *Units* setting (the unit of the number), `quantity` is the kind of value. `min` / `max` appear only where they are natural: humidity, percentages and soil moisture 0–100, wind direction 0–360; there are none for temperature or pressure. The node publishes the descriptions after every (re)connect and when the unit, a name or the selection changes. A value that is deselected or renamed, or the option switched off, gets an empty retained message on its old description topic: nothing stale stays in the broker. A value that is silent (a weak sensor without a current number) keeps its description and retained value. After a restart of the node the node no longer knows what it published before: a description of a value deselected *before* the restart stays in the broker until you delete the topic there.

The option **Keep the last value in the broker (retained)** publishes the per-value topics retained (default off): after a restart of ioBroker or of the broker the values are there at once instead of after the next cycle. The catch: if the node fails, the last value stays. Whether the node runs is shown by `<prefix>/status` (`online` / `offline`, via last will). Switching the option off clears the retained value topics again (empty retained messages). `<prefix>/data` and `<prefix>/rf/...` are never retained.

## Ecowitt upload straight into ioBroker

The node can send to any Ecowitt receiver like a gateway's *Customized upload* (see [Weather Networks → Custom upload](weather-networks.md#custom-upload)). The ioBroker adapter [**sainlogic**](https://github.com/phifogg/ioBroker.sainlogic) can listen for it:

1. In the adapter choose the connection type **listener** with protocol **Ecowitt**, and an own path and port (default `45000`).
2. In the node: *Settings → Outputs → Custom uploads*, method **Ecowitt protocol**, URL `http://<ioBroker address>:45000/<path of the adapter>` (the same path as in the adapter), an interval.

No broker is involved; the adapter creates its states from the Ecowitt field names (`tempf`, `humidity`, `baromrelin` ...; imperial units, converted by the adapter).

## LoRaWAN (not yet tested by us)

For a node without Wi-Fi, or a far-away one on The Things Network / ChirpStack, the adapter [**lorawan**](https://github.com/BenAhrdt/ioBroker.lorawan) (BenAhrdt) reads the decoded uplinks from the network server. Use our [payload decoder](../chirpstack/decoder.js) there (see [LoRaWAN](lorawan.md)), so the adapter gets named fields. Downlinks for parameters work as described in [LoRaWAN → Downlink commands](lorawan.md#downlink-commands). *We have not tried this combination ourselves yet — please report what you find.*

## Commands

With *MQTT commands* on, the node listens on `<prefix>/cmd` (JSON, see [MQTT and Home Assistant](mqtt-home-assistant.md)). In ioBroker write the JSON to a state mapped to that topic **without retain**: a retained command is ignored by the node (a retained `restart` would otherwise repeat on every reconnect). With the *mqtt* adapter as broker, set the state's publish option to *not retained*.
