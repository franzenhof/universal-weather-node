# Alarms and Notifications

Rules that watch a value and notify you — by push message (ntfy, Pushover, Telegram), MQTT / Home Assistant or a webhook — when it crosses a threshold.

[← back to README](../README.md)

**Setup:** *Settings → Alarms* (own *Save* button on that tab). Pick a ready-made rule or fill in a free slot, enter at least one channel below, tick the channel in the rule, *Save*. Each channel has a **test button** (it saves the tab first); the result appears on the status page in the *Alarms* box.

**Your first alarm in three steps (ntfy, free, no account):**

1. Install the **ntfy** app on your phone and subscribe to a topic name that only you know, e.g. `uwn-frost-7k3q` (on the public server `ntfy.sh` anyone who knows the name can read the messages).
2. *Settings → Alarms*: enter the same name as the **ntfy topic**, click *Add a ready-made rule* → **frost**, tick the channel **ntfy** in the rule and *Save*.
3. Press the ntfy **test button**. *What you should see:* a message on your phone, and the result in the status page's *Alarms* box.

> **A dead sensor silences its value alarms.** A rule on a value (say *frost* on the outdoor thermometer) cannot fire while that sensor is silent: a value that is not available never raises an alarm. If you rely on a sensor, add a rule **Sensor status → silent for** (e.g. 30 minutes) for it, so you hear about the dead battery too.

## Rules

Up to **12 rules**. A rule watches **one value**:

| Value | Unit (as in the unit setting) |
|-------|-------------------------------|
| **A value** (*Any value (station or sensor) …*) | one choice for everything: the station's own values (`station.temp`, `station.feels`, `station.dew`, `station.qnh`, `station.qnh.trend3h`, `station.wind`, `station.rain.rate`, `station.rain.today`, `station.uv` …) and every value of every entry in the sensor list - radio, network, computed and board values (e.g. `gh.vpd`, `garten.temp`, `pflanze1.soil_moisture`, `teich.lightning_km`). The select lists the station first, then the sensors as groups with each value and its current number; the unit and the unit conversion (°F, mph, …) follow what the value measures (*Settings → Values*). Same freshness rules as everywhere (a stale value is not available). The rule shows the resolved value (*now …*). |
| Frost / fog-dew / sultry warning | 1 = warning on ([Warnings](values.md#derived-values)) |
| **Sensor status** (*Sensor status …*, a ★ sensor by its internal ID) | **silent for** (minutes since the last packet), **battery low** (1 = low), **reception** (% of the expected packets in the last hour, radio sensors; e.g. below 30 for 60 min — see [Reception watchdog](wireless-sensors.md#reception-watchdog)), **leak** (1 = water, sensors that report one) |

All values are the calibrated ones of the selected [value sources](wireless-sensors.md#station-values).

**The form shows only what applies** (with JavaScript; without it all fields stay visible and work the same): a free slot only *Monitor*; *Sensor* and *State* only for *Sensor status …*, *Value* only for *Any value …*; *State* lists only what that sensor reports (plus *silent for* and *battery low*); no thresholds for yes/no values (warnings, leak, battery low — they raise at 1 and clear at 0). The server still checks every combination. A rule is stored as a **value reference** (`station.<key>` or `@<internal ID>.<key>`): renaming a sensor's custom ID or a value's key keeps it. Rules made with 4.0.x are converted when the node starts (the old settings stay until the first save; a *lightning distance* rule now sees no value while no strike is reported instead of 999 km).

**A value that disappears:** a raised *value* rule whose value has been missing for 90 s (three evaluation intervals) clears like any other all-clear (so *lightning distance* clears after the last strike); its message says *no value* instead of a number (`{value}` = *no value*, `{unit}` empty); a rule that is not raised and has no value stays quiet. State rules do not do this - a silent sensor is exactly what *silent for* watches.

| Setting | Meaning |
|---------|---------|
| Raise when the value is above / below the threshold | the comparison |
| Raise threshold / clear threshold | **Hysteresis:** raised when the value passes the raise threshold, cleared only when it reaches the clear threshold (above: value ≤ clear; below: value ≥ clear). For warnings and yes/no values use 0.5 for both. |
| Minimum duration | the condition must hold this long (minutes) before the alarm is raised — e.g. gusts above 20 m/s for 5 min |
| Repeat every | while raised, notify again after this many minutes (0 = once) |
| Priority | 1 (lowest) … 5 (urgent): ntfy priority 1–5; Pushover −2 … 2 (5 = emergency, repeated until acknowledged, see *retry / expire*); Telegram silent for 1–2 |
| Channels | ntfy, Pushover, Telegram, MQTT, webhook |
| Notify the all clear | also send a message when the alarm clears |
| Name, message, all-clear message | texts; empty = default text in the device language (*Settings → Basics → Language*; *Auto* = English) |

Evaluated every **30 s**, and at once when a ★ lightning sensor reports a new strike. A value that is **not available** — wireless sensor silent for more than 5 minutes, no source selected, clock not yet synced for *rain today* — never raises an alarm and does not clear a raised one at once (a raised *value* rule clears after 90 s without a value, see below), and a pending *minimum duration* starts over. The exception is *silent for*, which keeps counting while a sensor is gone. *Reception* is not available until the watchdog knows a rate (learned interval, 10 minutes of data) and while the sensor is silent for an hour. Alarm states live in RAM: after a restart a rule raises again if the condition still holds.

**Ready-made rules** (*Add a ready-made rule*, goes into the first free slot): **frost**, **fog / dew**, **sultry** (the node's [warnings](values.md#derived-values)), **storm** (pressure falling ≥ 6 hPa in 3 h, clears at −3 hPa, priority 4) **rain starts** (rain rate above 0.1 mm/h, cleared when it stops, no all clear) and **thunderstorm nearby** (the first ★ lightning sensor, e.g. the WH57: a strike within 10 km raises it at once, priority 4; it clears beyond 15 km, or 90 s after the distance is no longer available - the sensor reports no distance or goes silent; needs a ★ lightning sensor). Adjust them afterwards.

Parameter **66** switches rules on and off by LoRaWAN downlink (bit n = rule n + 1, see [parameters](settings.md#parameter-update-via-downlink-0x10)); everything else is set on the web page (or by a [settings backup](settings.md#backup-and-restore)).

### Messages and placeholders

Message templates may use **`{name}`** (rule name), **`{value}`**, **`{unit}`**, **`{threshold}`** (the raise threshold; the clear threshold in an all-clear message), **`{sensor}`** (wireless sensor: its name, else its custom ID), **`{state}`** (`raised` / `cleared` / `test`), **`{priority}`**, **`{rule}`**, **`{time}`** (local) and every placeholder of the [custom upload](weather-networks.md#placeholders), e.g. `{temp}`, `{wind:kmh}`. Default: `{name}: {value} {unit} (limit {threshold} {unit})`.

## Channels

| Channel | What you enter | Request |
|---------|----------------|---------|
| [ntfy](https://ntfy.sh) | server (default `https://ntfy.sh`), topic, optional access token, tags (comma-separated, e.g. `warning,snowflake`) | `POST` JSON `{topic, title, message, priority, tags}` to the server root; token as `Authorization: Bearer` |
| [Pushover](https://pushover.net) | application token, user key; retry / expire for emergency priority (≥ 30 s / ≤ 10800 s) | `POST https://api.pushover.net/1/messages.json` (form) |
| [Telegram](https://core.telegram.org/bots/api#sendmessage) | bot token (from @BotFather), chat ID | `POST https://api.telegram.org/bot<token>/sendMessage` JSON `{chat_id, text}` |
| MQTT | *MQTT alarm events* on | see below |
| Webhook | URL (GET), or URL + JSON body (POST) — both with placeholders | URL placeholders URL-encoded, body placeholders JSON-escaped, `Content-Type: application/json` |

Example webhook body: `{"alarm":"{name}","state":"{state}","value":"{value}","unit":"{unit}","station":"{station}"}` - keep `{value}` in quotes: in the test message it is empty and in an all-clear after the value went away it is the text *no value*, so without quotes the JSON would be invalid. `{message}` is inserted whole (up to 199 characters). **Home Assistant** (an automation with a *Webhook* trigger; not yet run against a live Home Assistant by us): webhook URL `http://<home-assistant>:8123/api/webhook/<your-webhook-id>`, method POST, the body above. In the automation, the trigger's data is available as `trigger.json.alarm`, `trigger.json.state` and `trigger.json.value`. **Node-RED:** an *http in* node (POST) receives the same body as `msg.payload`. With the values filled in, the URL may have up to 511 characters and the body up to 639; a longer one is not sent (status *too long, not sent*) rather than sent cut off.

- **One request at a time**, sent by the same background task as the weather networks — never in parallel with an upload. HTTPS needs a lot of memory (see [Memory and HTTPS](troubleshooting.md)): a request starts only with at least 70 KiB free and 24 KiB in one free block, and not while a settings / status page is being built — **a notification can therefore be delayed** by a few seconds (busy page) or, with little memory, longer (retries after 10 s, doubling up to 5 min). A failed request is tried up to 4 times in all (retries after 15 s, doubling up to 5 min); the queue holds 6 messages (the oldest is dropped when full).
- The status page (*Alarms* box) and `/api/info` `outputs.status` (`ntfy`, `pushover`, `telegram`, `webhook`) show the last success / error of each channel.
- **Tokens and keys are write-only** fields like the other passwords, never shown, never logged (a log line names only the channel and the HTTP status) and not in `/api/alarms`. In the [settings backup](settings.md#backup-and-restore) they — and the webhook URL, which may carry a key — are only included with *include passwords and keys*.

## MQTT and Home Assistant

With MQTT on, every rule's state is published **retained** to `<prefix>/alarm/<n>` (`ON` / `OFF`; empty when the rule is deleted), and Home Assistant gets one **binary sensor** per rule (*Alarm &lt;name&gt;*, device class `problem`) — independent of the rule's channels. With *MQTT alarm events* on, rules with the MQTT channel also publish each event to `<prefix>/alarm` (not retained):

```json
{"rule": 1, "name": "Frost", "state": "raised", "value": -0.40, "unit": "°C", "priority": 3}
```

`state` is `raised`, `repeat` or `cleared`; `value` is `null` in an all-clear because the value went away (e.g. the last lightning strike); a test sends `{"rule":0,"name":"test","state":"test"}`. Details: [MQTT and Home Assistant](mqtt-home-assistant.md#alarms).

## API and pages

- `GET /api/alarms` — rules, thresholds (configured units), state and which channels are configured (yes / no only) ([schema](api/schemas/alarms.schema.json)).
- `/api/data` `alarms` — the active rules `[{n, name, priority}]` (only while one is active); the dashboard shows them as badges next to the frost / fog / storm warnings.
- Status page: *Alarms* box with the active rules (since when) and each configured channel's send status.
