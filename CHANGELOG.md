# Changelog

Release notes of the Universal Weather Node firmware, newest first. Binaries are in [`firmware/`](firmware/).

[← back to README](README.md)

## 3.0.11

Firmware: [`universal-weather-node-3.0.11.bin`](firmware/universal-weather-node-3.0.11.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.11-factory.bin`](firmware/universal-weather-node-3.0.11-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Fixed**
- **Records, *Rain per day*:** the *Today* and *Yesterday* columns showed "–"; they show the day totals now (month, year and all time keep the largest day).
- **Status page, English words:** the *Firmware update* row showed the update check's English state ("up to date", "not checked yet", "check failed …"); it is in the page's language now.

**New**
- **Cloud base in feet on a metric station:** *Cloud base unit* (m or ft, *Settings → Basics → Units*, metric only; imperial is always ft) for the dashboard, JSON, MQTT and Home Assistant (GitHub #26).

**Changed**
- **Update check:** a node that still has the update address of the 2.0.0 test versions (beta.2 to rc.4, November 2026) is no longer moved to the GitHub releases list on its own; enter `https://api.github.com/repos/franzenhof/universal-weather-node/releases` under *Settings → System → Firmware update* if the check fails.

## 3.0.10

Firmware: [`universal-weather-node-3.0.10.bin`](firmware/universal-weather-node-3.0.10.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.10-factory.bin`](firmware/universal-weather-node-3.0.10-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.9:** *Install now*, or OTA with the file *without* `-factory`. Settings, LoRaWAN session and rain totals stay. If the update check reports "unexpected reply (IncompleteInput)", install the file by hand once; 3.0.10 has the fix.
- **From 3.0.8 or earlier:** as for [3.0.9](#309).

**Changed**
- **Fine Offset receiver on 868.35 MHz** (only Fine Offset selected; was 868.3 MHz): the measured Ecowitt sensors send at 868.344-868.346 MHz, so they now sit in the middle of the receive filter with room for crystal tolerance on both sides (measurements: SonneKF, wetterstationsforum.info). IT+ alone and IT+ shared with Fine Offset stay.

**Fixed**
- **Streamed replies wait for each byte** (update check): a reply arriving with a short pause between two parts could end mid-document ("unexpected reply (IncompleteInput)"); the secure connection reports "no byte yet" like an error (GitHub #25, found with *Install now* on 4.2.2).
- **The update check never offers a test version** (a release marked *pre-release*, or a version like `3.1.0-beta.1`): before, a version-like pre-release would have been offered to every node.
- **A rollback no longer claims a crash:** the bootloader drops an update that is restarted for any reason before it is confirmed (60 s and the first measurement cycle), a USB reset from a serial monitor or a power cut included; message and log now say so.

## 3.0.9

Firmware: [`universal-weather-node-3.0.9.bin`](firmware/universal-weather-node-3.0.9.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.9-factory.bin`](firmware/universal-weather-node-3.0.9-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.8:** *Install now*, or OTA with the file *without* `-factory`. Settings, LoRaWAN session and rain totals stay.
- **From 3.0.7 or earlier:** as for [3.0.8](#308).

**Changed**
- **WS68 battery voltage:** the WS68 anemometer now reports its battery voltage (20 mV steps, as the WS80) besides *battery ok*, in the sensor table, the radio trace and the outputs. Confirmed against an Ecowitt GW3000, which reports the same 1.82 V for the sensor (GitHub #23).
- **Battery level of the WH55 and the air quality sensors:** these sensors send 0-5 bars like the Ecowitt app shows; the status page now shows *battery 3/5* next to *battery low*, and `/api/data` / MQTT carry `batteryLevel` (only for sensors that send a level). USB-powered air quality sensors show no level. The WH57 sends the same level (two Ecowitt gateways agree); before, the node read it as two bits and called a level-1 battery ok.
- **LDS01 battery voltage:** byte 4 is the voltage in 20 mV steps, confirmed by a forum tester's Ecowitt gateway (2.78 V); the LDS01 now shows it like the WS80, *battery low* below 2.4 V (2 × AA, assumed).

**Fixed**
- **Saving the settings could write a half-changed sensor list:** the save read the "Mine", hidden and minimum-signal lists while another task (the sensor table, a downlink, MQTT) might be changing them. It now writes a copy taken under the lists' lock. Rare; no known report.

## 3.0.8

Firmware: [`universal-weather-node-3.0.8.bin`](firmware/universal-weather-node-3.0.8.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.8-factory.bin`](firmware/universal-weather-node-3.0.8-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.x / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged. The update check of 3.0.7 and earlier often fails with *unexpected reply* (see below) and may not show 3.0.8, so install it by hand.

**Changed**
- **Davis reception no longer marked experimental:** a UK Vantage Pro2 (EU 868 MHz) runs with WeeWX without gaps (GitHub #13); docs and the settings / status texts say so.

**Fixed**
- **Update check failed with "unexpected reply":** the node asked GitHub with HTTP/1.0, and GitHub then often sends the releases list without a length and stops it after 8 to 33 KB (whenever the reply is not served from its cache). The check now asks with HTTP/1.1, where the reply comes chunked and complete (GitHub #20). Until 3.0.8 is installed, update with the file by hand (OTA upload). A failed or cut-off check is now tried again after an hour instead of the next day.

## 3.0.7

Firmware: [`universal-weather-node-3.0.7.bin`](firmware/universal-weather-node-3.0.7.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.7-factory.bin`](firmware/universal-weather-node-3.0.7-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.x / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged. From this version on, a new firmware that crashes before it is confirmed is replaced by the previous one at the next start.

**Fixed**
- **Bresser pool thermometer, soil, leakage, particulate-matter, CO2 and lightning sensors delivered no values:** they got a row in the sensor list but nothing else. Now mapped (`src/rf_bresser_map.h`): temperature, soil moisture, leak, PM1 / 2.5 / 10, CO2, lightning (8-bit count, distance only above 0). Not yet tested on hardware; HCHO / VOC stays a table row.
- **Third receive phase never reached:** with a learned Bresser sensor every 12-16 s plus 17.241 kbit/s (Fine Offset / IT+ 17) and IT+ 9.579 kbit/s sensors, the rotation restarted behind the scheduled phase after every window, so an IT+ 9.579 kbit/s sensor was never found. The rotation now goes to the phase listened to least recently (10-minute simulation: IT+ 9.579 visited every 40-50 s instead of never).
- **Wireless sensors switched off:** the radio chip is now put into standby instead of being left in receive mode.
- **MQTT alarm event without a value:** an event whose value was missing (e.g. an all-clear after the value went away) published a made-up `"value": 0.00`; now `"value": null`.
- **Davis: transmitter without anemometer reported calm:** an ISS without wind sensor (or a T/H-only one) sends speed 0 and direction 0 in every packet; that was stored as measured calm wind. Wind now counts once a non-zero speed or direction was seen from the transmitter. Also: a packet of the old channel is no longer read as one of the new after a tune, the receiver status is reset when the receiver starts, and rain rate and 10-minute gust disappear after 10 minutes without packets instead of showing the last value.
- **Home Assistant:** the entities are announced again at once when the unit system or the wind unit changes (before: only at the next reconnect, so Home Assistant kept the old unit for new values). The lightning counter entity of the WH57 / Bresser lightning sensor now counts on past 255 (its 8-bit counter wrapped back to 0 and showed as a new meter cycle).
- **Weather networks, notifications and custom uploads: no more hanging request:** every outgoing HTTP request (also TLS and the CWOP session) now has an overall limit of 20 s (an update check 20 s to the start of the reply, 60 s in all); before, a server that trickled bytes could keep the upload task busy for as long as it liked.
- **Settings that could not be written to the flash were reported as saved:** `saveConfig()` now returns whether the write worked; the settings page, the first-setup page and the portal say "Saving failed ..." in plain words (and nothing is restarted) instead of "Saved". **Update rollback:** a freshly installed firmware that crashes before it is confirmed (60 s up and the first measurement cycle, or a planned restart after 15 s) is replaced by the previous one by the bootloader; the status page says so.
- **First setup:** the setup portal now stays open until something was saved (no timeout while the node has never been set up), and only a save counts as set up: leaving or a timeout opens the portal again at the next start. A LoRa-only node keeps working without Wi-Fi once something was saved. Until the setup wizard is finished the display stays on and shows `Open in browser: http://<address>`, or `No Wi-Fi set / Hold PRG 3 s`.
- **WH31 showed 62.3 °C for a missing temperature:** the raw value 0x3FF (no reading) is now left out; the humidity is kept.
- **Hidden list and minimum signals read while being saved:** the receiver read *hidden sensors* and *minimum signal* on every packet while the web page, a LoRaWAN downlink or MQTT rewrote them, so a hidden sensor could slip in for a packet. The lists are now changed only under a lock (the Mine list's writers too) and the receiver works on a parsed copy taken once per change.
- **Short hidden ID hid the wrong Ecowitt sensor:** a short ID such as `B2` in the hidden list was replaced by the full ID of the first sensor that matched it (with two WH31 on the same short ID, the wrong one could be hidden for good). A short entry in the hidden list now stays as it is and hides every sensor whose short ID it is, but never a ★ sensor; *Received* on one of them removes the short entry. (A short ID in the Mine list is still replaced by the full ID when the sensor is heard.)
- **Phantom sensors from radio noise:** IT+ and WH25 / WN32 frames have a weak check (CRC-8, 8-bit sum), so noise could create a sensor or write a wrong value into a ★ sensor. A frame of these types is now taken only when it agrees with the previous frame of its ID (within 10 min: 3 °C, 15 %, 3 hPa); a real new sensor or a real jump shows up with its second frame. The radio trace shows a held frame as *held*.
- **Rain / lightning statistics for 12 sensors only:** with 12 or more rain or lightning sensors in range (neighbours included) a later sensor got no rain today / 1 h and its WN20 rain factor was skipped. Now 32, one per table place; departed sensors are cleared outside the critical section.
- **Display orientation from the start:** the *rotated by 180°* setting is applied right after the settings are read, so the start screen is rotated too (the display initialisation reset it and it was applied only in the main loop; the *cfgdata missing* error screen comes before the settings can be read and stays unrotated).

## 3.0.6

Firmware: [`universal-weather-node-3.0.6.bin`](firmware/universal-weather-node-3.0.6.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.6-factory.bin`](firmware/universal-weather-node-3.0.6-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.x / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged.

**Fixed**
- **DS18B20 probes: sporadic bad readings (CRC errors).** Some probes (copies) report the conversion done at once; the node then read the probe while it was still measuring and got a scratchpad with a bad checksum. The probes are now read only after the datasheet's conversion time (750 ms at 12 bits); the loop goes on meanwhile. The log says once after the start when a probe on the bus reports done too early (*probably a copy, or wired with two wires only; it is read after 760 ms anyway*).
- **Wind vane calibration:** a calibration sample and the measurement loop could read the ADC at the same time; the reads are now serialised.

## 3.0.5

Firmware: [`universal-weather-node-3.0.5.bin`](firmware/universal-weather-node-3.0.5.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.5-factory.bin`](firmware/universal-weather-node-3.0.5-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.x / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged.

**Fixed**
- **Wireless sensors: wrong send interval stuck.** One packet stamped late (a short gap, e.g. 3.1 s with an IT+ sensor that sends every 4.07 s) set the learned interval too short, and it never came back: every longer gap counted as an outlier, so the receive windows sat at the wrong times. A short gap now corrects only towards the model's interval (IT+ about 4 s, the Fine Offset intervals; not the air quality sensors), and a learned interval off it is re-anchored by the next gap that fits (from 4.1.14).
- **Admin password longer than 32 characters:** the field took at most 32 characters, and a longer pasted password was cut without a word - the login with the full password then failed. Now up to 64 characters, and the field says so (settings page, setup wizard, config portal) (from 4.1.14).

## 3.0.4

Firmware: [`universal-weather-node-3.0.4.bin`](firmware/universal-weather-node-3.0.4.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.4-factory.bin`](firmware/universal-weather-node-3.0.4-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.x / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged.

**Fixed**
- **Wrong send interval learned:** a gap of about 1.5 intervals (one packet stored late, the next on time) could replace a sensor's interval with a shorter one that then stuck - an IT+ TX29 sending every 4.05 s was planned at 3.1 s (receive windows and the reception percentage wrong). A shorter interval is now only taken from a single gap (from 4.1.13).
- **MQTT with TLS ignored the memory gate:** the TLS handshake (~50 KB for a moment) of the MQTT connection started even while another HTTPS request ran or a heavy web page was built - on the V3 without PSRAM the heap could run out. It now waits for the gate like the other HTTPS requests (next try in 10 s, no failure counted) (from 4.1.13).

## 3.0.3

Firmware: [`universal-weather-node-3.0.3.bin`](firmware/universal-weather-node-3.0.3.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.3-factory.bin`](firmware/universal-weather-node-3.0.3-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.x / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged.

- **Davis: the offset that found the transmitter is remembered.** After a stable lock the node stores the frequency offset in use (NVS `davis`, written only when it moved by 3 kHz or more, at most once an hour) and the next search after a restart starts there, but only with the *Davis offset* it was learned with (change the setting and the new offset wins); a stale one costs one scan, then the normal order follows. While searching, the status page and the summary show the offset tried now (was the setting); the radio trace header in Davis mode counts the Davis packets (was *0 packets since start*) and shows the per-ID RSSI range (was *0..0*). (From 4.1.0, where it came with the faster US search.)
- **Deep-discharge protection for the LiPo.** The Heltec only charges its battery and has no low-voltage cutoff. With the LiPo measurement on, the node now goes into deep sleep below the new *Battery cutoff* (right below *LiPo measurement*, default 3.30 V, 0 = off), after three low readings in a row. It wakes every 10 minutes and starts again 0.3 V above the cutoff (USB or solar), or at once with the PRG button. Rain totals, records, history and the LoRaWAN session are saved first. Important for hobby LiPos without a protection board and for solar setups. (Also in 4.1.0.)

## 3.0.2

Firmware: [`universal-weather-node-3.0.2.bin`](firmware/universal-weather-node-3.0.2.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.2-factory.bin`](firmware/universal-weather-node-3.0.2-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.0 / 3.0.1 / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged. **WN32 / WN32P owners:** their IDs now appear as in the Ecowitt app (`C6` instead of `6C`) — enter them again in the ID / hidden lists and mark them ★ again.

- **Fix — WN32 / WN32P IDs now as the Ecowitt app shows them:** the two hex digits of the 8-bit ID were swapped (a WN32 shown as `6C` in the Ecowitt app is `C6`). **After the update, re-enter WN32 / WN32P IDs** in the wireless sensor ID list, the hidden list and ★ marks. There is no automatic conversion. Thanks to Dirk27 for the report.
- **Serial log:** the second frame of a Fine Offset sensor's double transmission (WH31, WH51, WN32, …) is marked `(repeat)`.
- **Fix: dashboard card *Sun & moon*:** moonrise and moonset are two rows now; on one line ("07:12 / none today") they could run past the card. Reported by Dirk27.

## 3.0.1

Firmware: [`universal-weather-node-3.0.1.bin`](firmware/universal-weather-node-3.0.1.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.1-factory.bin`](firmware/universal-weather-node-3.0.1-factory.bin) (first installation, USB at `0x0`). For the Heltec V3 (and a V4 on this line).

**Updating**
- **From 3.0.0 / 2.0.x:** OTA with the file *without* `-factory` over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged.

- **Fix: DS18B20 never found on a Heltec V4 on PCB v2.0** (1-Wire on GPIO43): the OneWire library (2.3.8) refuses to drive any pin above 33 — right for the classic ESP32, wrong for the ESP32-S3 — so no reset pulse reached the bus. Fixed in an own copy of the library (`lib/OneWire`, see its `FORK.md`). The V3 (1-Wire on GPIO5) was not affected.
- **LDS01 heater-on count counts on past 255:** the sensor sends an 8-bit counter; the node now takes it at the first packet and adds only its increases, so the value no longer falls back to 0 after 255 (a jump of more than 50 at once, e.g. a battery change, is not counted). A console's *HoC* is its own settable total and differs.
- **Wireless sensor list:** PM2.5 and CO₂ values show their unit (µg/m³, ppm).
- **Pages after a restart** (settings that need a restart, Wi-Fi change, setup wizard): the page now waits until the node answers again and then opens the settings (the dashboard after the wizard). Before, it reloaded once after 20 s - a node still booting left the browser's error page, and the reload re-sent the form.
- **Display setting "Battery voltage top right":** the hint now says where it shows: top right on the other screens, on the classic status screen in its battery line.

## 3.0.0

Firmware: [`universal-weather-node-3.0.0.bin`](firmware/universal-weather-node-3.0.0.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-3.0.0-factory.bin`](firmware/universal-weather-node-3.0.0-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8). The continuation of 2.0.5 under a new number: **this line is legacy now** — it gets bug fixes, no new functions. All new functions come with **4.0.0**, which runs on the **Heltec V4 only**; for a new station, use a V4.

**Updating**
- **From 2.0.x:** OTA with either file over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged (no decoder update needed).
- **A V4 that should get the new functions:** not this file — 4.0.0 needs one USB installation of its `-factory.bin` ([Coming from 2.x or 3.x](https://github.com/franzenhof/universal-weather-node/blob/main/docs/installation.md#coming-from-2x-or-3x) on `main`).
- **From 1.x or an older 2.0.0 beta:** see the notes of [2.0.0](#200) — use the file *without* `-factory`.

- **New version number, same firmware line:** same boards, same settings, and an OTA update from 2.0.x works as before; only the number changes. From now on the major version matches the Heltec board: 3.x for the V3 (the V4 runs it too), 4.x for the V4 only, which needs one USB installation.
- **Firmware upload:** a refused file shows the reason again (e.g. "different partition table"); the settings page cleared it before showing it.
- **Setup wizard after a reset:** the dashboard offers the wizard again after every restart (factory reset, settings reset) — before, a browser that had seen it once in the same session (cookie `wnSetup=1`) went straight to the dashboard. The cookie now holds an ID of the start.
- **Latitude / longitude with a decimal comma:** the settings and the setup wizard accept `49,88` as well as `49.88` (stored with a point).
- **IT+ temperatures without float residue:** JSON and MQTT / Home Assistant showed e.g. `-2.400002` °C for an IT+ sensor; the decoder now computes in tenths.
- **Home Assistant: wireless value groups only when delivered:** with wireless sensors on, temperature, humidity, pressure, wind, rain, UV and light (with sunshine) were always announced — a temperature-only station had ~30 entities that stayed *unknown*. Now a group is announced once a source has delivered it, at once also for a sensor added later; the node remembers it across restarts (no entity flapping, names and areas in HA stay), a source set to *Off* removes it.
- **Web interface:** the "not found" page breaks its lines instead of showing a literal `\n\n`.
- **IT+ sensors with the same ID kept apart:** IT+ has only 64 IDs, so a neighbour's sensor may share yours — its values then landed in your sensor (seen on a test node: 10 °C / 98 % from a humidity sensor under the ID of a temperature-only one, which also set the day's maximum). A sensor **with humidity** now gets `1` in the third-last digit of its ID (`170001xx` / `090001xx`), so a temperature-only and a temperature/humidity sensor stay two rows; the sensor table marks both *ID shared* (`/api/data`: `idTwin`). **Update note:** an IT+ sensor with humidity changes its ID from `170000xx` to `170001xx` — select it again as value source / ★.
- **Minimum signal per wireless sensor (expert setting):** *Settings → Sensors* (advanced): a *Min. dBm* column in the sensor table and the text field *Minimum signal per sensor* (`ID:dBm|…`, field `rfminrssi`); weaker packets of that ID are dropped (not counted, shown as IGNORED in the radio trace) — hides a neighbour's twin sensor with the same ID. Default: none.
- **Firmware 4.x is for the Heltec V4 only:** the update check offers 2.x (and a possible 3.x) only, and the firmware upload refuses a 4.x file (it would not run on a V3; a V4 needs the 4.x `-factory.bin` once over USB).
- **No phantom rain from one bad packet (Fine Offset, Bresser):** a rain total that drops or jumps up is now held until the next packet confirms it, like the Davis rain filter. A single corrupt packet whose checksum happened to pass is dropped instead of adding its whole total (and then the real total again) as rain; a real counter restart or a cloudburst is counted one packet later.
- **WS69 pressure:** the pressure extension after a WH65 frame is only taken with a station pressure of 300–1100 hPa. Random bytes that passed its checks by chance (about one WH65 frame in 65 536) could report e.g. 0 hPa as pressure and relabel the sensor as WS69.
- **Receive watchdog for the wireless-sensor receiver:** when the receiver has heard no frame of any kind and was not restarted for 10 min, it is restarted (logged; the count is in the radio trace header). One failed re-arm after a packet could otherwise leave a receiver that listens to one protocol only, without LoRaWAN, deaf until a reboot.
- **Web interface review (B13):** in the setup wizard (step 2) the ★ / hide buttons of the first sensor row work (they posted the wizard form); the settings page and the wizard no longer hold the weather-network / Loxone locks while sending a page to a slow browser; after a save that restarts the node, no other save (★ button, downlink, a second settings POST — answered with a note) can put the old settings back before the restart, and a wizard step applies only the fields it changed; a firmware upload becomes the boot image only after the whole request was received; number fields must be whole numbers (`12abc` is refused), coordinates refuse `nan` / `inf`, the version-list URL can be cleared, `webadminpw_clear` never empties the admin password, a partial POST keeps a custom screen's layout.
- **Storage review (B13):** a restore drops every field the page does not have (it stopped after 96) and a refused restore no longer shows a change report; the weather-network intervals and the altitude are clamped to the form's ranges when loaded (a stored 0 uploaded on every pass); the **factory reset** (downlink `0xFF`, MQTT `factoryReset`) now also clears the alarm channels (tokens) and the custom uploads (URLs may carry keys) — the alarms kept notifying the previous owner — and no save running at that moment can write the old settings back before the restart.
- **Radio review (B13):** an IT+ sensor with a new battery takes over its old place after 60 s again; the hidden-sensor list and the auto search's candidate list are safe across the 49.7-day `millis()` wrap; leaving Davis mode never deletes the receive task while it may hold the radio (a task that does not stop within 10 s restarts the node).
- **Outputs review (B13):** **MQTT:** only the main loop touches the MQTT connection (the status page read the TLS connection from the web task — sporadic disconnects, worst case a crash); a **retained** message on `<prefix>/cmd` is ignored (a retained `restart` caused a restart loop), nothing runs while *MQTT commands* is off, a `params` entry without `value` is refused; a broker that drops the session within 60 s (e.g. two nodes with the same name) no longer causes a reconnect storm; security *verified* without a CA certificate does not connect (status *verified TLS: no CA certificate*) instead of silently not verifying. **Home Assistant:** entities of a switched-off function are removed; numeric entities have a state class (long-term statistics; sums `total_increasing`), wind speeds `wind_speed`, the rain rate `precipitation_intensity`; DS18B20, sun / moon, wind 2, heater / fan, Victron templates no longer log errors while their object is missing. **Alarms:** minimum duration and repeat work past 49.7 days uptime (a pending rule raised at once, repeats fired at once); a message dropped from a full queue while another was being sent no longer passes its channels to the next one or swallows it; the MQTT alarm topics are published without holding the alarm lock; `{message}` and other text placeholders are no longer cut at 95 characters; a webhook / custom upload whose URL or body does not fit is not sent (status *too long, not sent*) instead of sent cut. **Weather networks:** an unknown wind direction is left out instead of sent as 0° (north); replies are read only as far as needed (a large error page no longer fills the memory); the update check no longer reads an error object as *up to date*. **Loxone:** a host name is resolved in the network stack's own task (it ran in the main loop, beside that task). Smaller: per-sensor rain / lightning statistics and today's records are no longer written by the web task.
- **Time review (B13b):** per-sensor rain / lightning hours no longer reset every 49.7 days on a node without a clock. Smaller: local times on the status page, in weather-network uploads, in placeholders (custom uploads, alarm texts) and in radio-trace file names are formatted under the time-zone lock (a time zone saved at that moment could give one wrong time); sun elevation / sunshine by radiation use the cached day's location (no torn coordinate while the settings are saved).
- **Board / sensors review (B13b):** the 10-min wind of a wireless wind sensor really covers 10 minutes — it held the last 80 packets, only ~3.4 min with a Davis ISS (2.56 s) and ~6 min with a WS80, so weather networks and the *10 min* LoRaWAN / MQTT setting got a shorter mean and gust; it is now kept in 15-s time buckets (less RAM, independent of the packet rate). The fan's *minimum PV power* condition has a release band (off only below the limit minus 10 %, at least 1 W), so PV power around the limit no longer switches the fan every second. The 2nd anemometer sends no value for a cycle without an accepted sample (it repeated the previous cycle's). The daily-rain records include the last cycle of the day. Smaller: a non-finite pressure change gives no tendency instead of *rising very rapidly*; corrected code comments.
- **Dashboard review (B13b):** a wireless sensor's *rain today* / *rain 1 h* follow the unit choice (they stayed in the device unit); a custom series of pressure, voltage or CO2 auto-scales instead of starting its axis at 0; the page works in browsers that block site storage (it stayed on *Loading...*); the identical-data check ignores the ticking sensor ages (every poll redrew everything); no overlapping requests on a slow link, no polling in a hidden tab, records and history fetched at most once a minute; the *Capture* button of the wind vane calibration ignores a double tap and a reply without a value; the hourly rain bars no longer merge the two 02:xx hours of the autumn clock change; sun / moon times and record tooltips use the page language; the help page keeps code spans literal; the trend charts have a text label for screen readers.
- **Display review (B13b):** a short PRG press while the display is on shows the next screen (it only restarted the timeout); the long press (config portal) needs a press seen held since it started - a bounced or lost edge could open the portal after a brief tap; in *always on* mode a press no longer switches the display off and on again after 20 s; shorter French / Spanish / Portuguese texts that were cut off on the 128-px display; the classic screen shows humidity only when the source has a value; the custom-screen preview has its own UTF-8 decoder state; invalid UTF-8 bytes in a custom screen text are dropped.
- **Infrastructure review (B13b):** a full alarm queue (ntfy / Pushover unreachable) no longer drops a pending notification for an alarm that only reports over MQTT. Before the setup is done and while no admin password is set, a wizard step without login can only change the fields of that step (it could send the whole settings form). A wizard step and a downlink changing the same setting at the same moment no longer mix the two values into a third one. Log lines from different tasks no longer tear (text and line end are written in one step). Smaller: the button acts again after two lost edges following a press that ended the screensaver; a page decompressed for a client without gzip that fails or whose client leaves is closed instead of ending as a complete page, and `gzip;q=0` counts as *no gzip*; the MQTT stable-session timer starts after the connect (a slow TLS handshake no longer counts).
- **Known limit (not fixed in 3.x):** the Arduino web server parses a request's arguments before any login check and without a limit; one request with thousands of `&` in its query string (from any device on the LAN, no login needed) runs a 3.x node (V3 or V4) out of memory and it restarts ("crash (panic)"). Settings and data are not affected and no code can be injected. The parsing happens inside the Arduino library, out of reach of the firmware; the 4.x line (Heltec V4) has its own web server with limits. Keep a 3.x node on a trusted network — see [Troubleshooting](docs/troubleshooting.md).
- **Known limit (not fixed in 3.x):** in the setup wizard, Safari may not show the login dialog after the step that sets the admin password and keeps loading; quitting and reopening Safari (or another browser) continues with the login. Several browsers open on the node at once may ask for the password again now and then.
- **Known limit:** no GNSS module on the V4's GNSS connector with 3.x — its lines (PPS, reset) are GPIO41/42, where 3.x looks for the BME280 (I²C), and the node hangs and restarts. GNSS is a 4.x function.

## 2.0.5

Firmware: [`universal-weather-node-2.0.5.bin`](firmware/universal-weather-node-2.0.5.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-2.0.5-factory.bin`](firmware/universal-weather-node-2.0.5-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8) — a small update of the 2.0.x line.

**Updating**
- **From 2.0.x:** OTA with either file over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged (no decoder update needed). **Check the value sources once** (*Settings → Value sources*) and save.
- **From 1.x or an older 2.0.0 beta:** see the notes of [2.0.0](#200) — use the file *without* `-factory`.

- **Value sources, binding corrected:** the settings page and the settings backup now use the sensor's ID instead of its number. In 2.0.2–2.0.4, saving any setting while the chosen sensor was not received (e.g. right after a restart) could bind the source to a different sensor, and a source changed in the Wi-Fi portal was ignored. **Please check the value sources once after the update.** A sensor that gets a new ID with a battery change has to be chosen again.
- **Placeholders by sensor ID:** `{rf300007DD_temp}` works like `{rf1_temp}` (custom screens, custom uploads, alarm texts) but keeps meaning that sensor when the list changes; *Available placeholders* inserts this form, the numbers still work. A line of a custom screen may have 63 characters (was 39).
- **LDS01:** the API field `heaterActive` (and *heat* in the radio trace) is gone — the bit behind it marks the faster transmissions after a change of distance, not the heater. The heat-on count is its low byte only.

## 2.0.4

Firmware: [`universal-weather-node-2.0.4.bin`](firmware/universal-weather-node-2.0.4.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-2.0.4-factory.bin`](firmware/universal-weather-node-2.0.4-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8) — a small update of the 2.0.x line.

**Updating**
- **From 2.0.x:** OTA with either file over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged (no decoder update needed).
- **From 1.x or an older 2.0.0 beta:** see the notes of [2.0.0](#200) — use the file *without* `-factory`.

- **LDS01 on the dashboard:** the sensor card now shows the distance in mm.

## 2.0.3

Firmware: [`universal-weather-node-2.0.3.bin`](firmware/universal-weather-node-2.0.3.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-2.0.3-factory.bin`](firmware/universal-weather-node-2.0.3-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8) — a small update of the 2.0.x line.

**Updating**
- **From 2.0.2 (or earlier 2.0.x):** OTA with either file over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged (no decoder update needed).
- **From 1.x or an older 2.0.0 beta:** see the notes of [2.0.0](#200) — use the file *without* `-factory`.

- **WN30 naming:** a temperature-only WN30 that sends `0xFF` (no reading) in the humidity byte is now correctly shown as **WN30** on the status page and dashboard, instead of WH31 (thanks Dirk for the annotated screenshot).
- **Dashboard sensor kinds:** thermo-hygro sensors are labelled correctly again — a WH31 (temperature + humidity) is a *Thermo-hygro sensor* and a WN32P an *Indoor sensor (temperature, humidity, pressure)*, instead of all showing *Temperature probe*. The LDS01 laser sensor now shows as *Distance sensor* instead of *Weather station* (thanks Dirk).

## 2.0.2

Firmware: [`universal-weather-node-2.0.2.bin`](firmware/universal-weather-node-2.0.2.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-2.0.2-factory.bin`](firmware/universal-weather-node-2.0.2-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8) — a small update of the 2.0.x line.

**Updating**
- **From 2.0.1 (or 2.0.0):** OTA with either file over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged (no decoder update needed).
- **From 1.x or an older 2.0.0 beta:** see the notes of [2.0.0](#200) — use the file *without* `-factory`.

- **Display:** new placeholder `{date_full}` for the custom screens — the date with the year (DD.MM.YYYY / MM/DD/YYYY); `{date}` stays compact without the year.
- **Radio trace:** the *one sensor ID* filter now also matches a short ID (e.g. `2801` or `802801` for a sensor shown as `54802801`), so a targeted capture no longer stays empty when only the lower part of the ID was entered.
- **New sensor — LDS01:** the laser distance sensor is now decoded (distance / air gap in mm and the heater-on count). The values show on the status page, in `/api/data` and MQTT, as Home Assistant entities and as a chartable history series; the radio trace prints them instead of "values not decoded yet" (confirmed against the console readings in Dirk's trace — thanks).
- **Value sources:** a quantity set to *Wireless N* now stays on the chosen sensor by its ID. Re-sorting the sensors in the status page or re-reading them after a restart no longer moves a value source to a different sensor (thanks Dirk). Settings saved before this update keep working and bind to the sensor the next time you save the value sources.

## 2.0.1

Firmware: [`universal-weather-node-2.0.1.bin`](firmware/universal-weather-node-2.0.1.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-2.0.1-factory.bin`](firmware/universal-weather-node-2.0.1-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8) — a small update of the 2.0.x line.

**Updating**
- **From 2.0.0:** OTA with either file over *Settings → System → Firmware update*. Settings, LoRaWAN session, rain totals and the payload format are unchanged (no decoder update needed).
- **From 1.x or an older 2.0.0 beta:** see the notes of [2.0.0](#200) — use the file *without* `-factory`.
- The status LED keeps its setting: a node with *Heartbeat LED* on shows *Heartbeat (2 s)*.

- **Radio trace:** the time frame of a WH31 with radio clock (DCF77) no longer says "values not decoded yet" — the time was always decoded (thanks Michael for the trace right after a battery change).
- **Docs:** WN20 rain counting confirmed by Ecowitt (0.1 mm counter, +3 per tip and +4 on every sixth; one tip = 0.317 mm) — thanks Gyvate.
- **Docs:** the Fine Offset sensors tested with real frames are listed (WS90, WH31 / WN31, WN30, WN34, WN38, WH40, WN20, WH51, WH52, WH55, WH57, WN35, WH45, WN32P, WN32 — from Dirk's and Michael's traces); WS80, WS85, WS68 and WH65 / WS69 are still untested.
- **Radio trace:** while a capture runs, unknown frames in the Fine Offset / IT+ phase are recorded with up to 64 bytes instead of 32 (e.g. Ecowitt IoT devices).
- **Status LED** (*Settings → Display*, formerly *Heartbeat LED*): besides the heartbeat (2 s) the white LED can flash for every valid packet of your ★ sensors or of every sensor — you see at the node that the sensors arrive. Existing settings are kept.

## 2.0.0

Firmware: [`universal-weather-node-2.0.0.bin`](firmware/universal-weather-node-2.0.0.bin) (OTA / USB at `0x10000`) and [`universal-weather-node-2.0.0-factory.bin`](firmware/universal-weather-node-2.0.0-factory.bin) (first installation, USB at `0x0`). For the **Heltec WiFi LoRa 32 V3 and V4** (V4: ESP32-S3R2; not the V4-R8). The first release since **1.1.1** — it sums up 1.2.0-beta.1, 1.3.0-beta.1/2 and all 2.0.0 betas and release candidates (details in their sections below; the beta and release-candidate binaries were removed with this release — use 2.0.0).

**Updating**
- **From 1.1.1 (or a 1.x / 2.0.0 beta):** OTA with **`universal-weather-node-2.0.0.bin`** (the file *without* `-factory`; 1.x and 2.0.0-beta.2 or older must never get the factory file). The partition table is unchanged since 1.1.1, settings, LoRaWAN session and rain totals are kept. **Update the payload decoder on ChirpStack / TTN first** — compact binary format version 4 ([`decoder.js`](chirpstack/decoder.js) reads versions 1–4).
- **From a 2.0.0 release candidate:** either file over *Settings → System → Firmware update*. From rc.5 or older, check the notes of [rc.6](#200-rc6) (value source *Off*, *Auto* with ★ sensors).
- New functions are off or keep the previous behaviour by default. New: the values are evaluated every **30 s** (*Measurement cycle*), independent of the LoRaWAN interval, which stays as it was.

**Hardware**
- **Heltec WiFi LoRa 32 V4** (V4.2 / V4.3) next to the V3: detected by itself, RF front end (GC1109 / KCT8103L) controlled, transmit power corrected for the PA, native-USB log; its **2 MB PSRAM is used** (chart history, large buffers, HTTPS) — custom series and memory have more room there.
- **PCB v2.0** (KiCad, SMD, sockets for a V3 *or* a V4): own power supply, heater and fan outputs with temperature control, AUX analog / pulse inputs, UV input, isolated Victron VE.Direct, second wind sensor, switched 1-Wire and vane supply, hardware revision ID (detected by itself). Rev 1.2 / 1.3 keep working.
- **Low-power mode** for LoRa-only nodes (light sleep between samples).

**Wireless sensors — received directly with the LoRa chip, no extra hardware**
- **Bresser** (5/6/7-in-1, thermo-hygro, soil, lightning, leak …), **Ecowitt / Froggit (Fine Offset)** — WS90, WS85, WS80, WS68, WH65/WS69, WH24, WH31/WN31/DP50, WN30, WN32/WN32P, WN34, WN38, WH40, WN20, WH51, WH52, WH55, WH57, WN35, WH41/WH43/WH45/WH46, LDS01 (listed) —, **TFA / LaCrosse IT+**, **Davis** Vantage Pro2 / Vue (experimental).
- Up to **32 sensors**: *Mine* (★) / *Received* / *Hidden*, names, Ecowitt IDs, battery and signal, auto search for the sensor type, timed switching between families (e.g. Bresser and Ecowitt together), *Only my sensors*.
- **Value sources** per value group (temperature/humidity, wind, rain, UV, light, pressure): board, a wireless sensor 1–32 or *Auto* (your ★ order, Ecowitt's sensor hierarchy).
- **Calibration** per sensor (offsets, factors, WN20 rain correction), WH51 two-point calibration, wind-direction calibration wizard.
- **Radio trace** for support: every packet with raw bytes, reception rate and read delay per sensor ([how a frame is decoded](docs/fineoffset-frames.md)).
- **Custom series:** soil moisture, lightning, leaf wetness, PM, CO₂, probes … with their own charts (up to 4 on a V3, 8 on a V4).

**Outputs**
- **LoRaWAN:** compact binary format version 4 (variable presence mask, fitted to the data rate) or CayenneLPP; duty-cycle aware.
- **MQTT and Home Assistant** (discovery, one device per wireless sensor, TLS), **Loxone** UDP.
- **Weather networks:** AWEKAS, Weather Underground, Weathercloud, Wetternetzwerk.pro, Windy, openSenseMap, Met Office WOW — plus **custom uploads** (GET / POST with placeholders).
- **Alarms and notifications:** up to 12 rules (values, wireless sensors, frost, fog, sultry, leak, battery …) to ntfy, Pushover, Telegram, MQTT or a webhook.
- Per-output **send status**; each output keeps its own interval and wind / rain window.

**Web interface**
- **Dashboard:** live values, wind compass and rose, rain totals, sun and moon, records (today to all time), trend charts for 24 h and 7 days kept across restarts and updates, derived values (dew point, feels like, vapour pressure deficit, trends, weather trend, rain week / month / year).
- **Settings in tabs**, setup wizard, five languages (EN, DE, FR, ES, PT), **firmware update in the browser**, settings backup / restore, install as an app, dark mode.
- **Display:** weather screens, two custom screens with live preview, orientation, battery voltage, heartbeat LED.
- **HTTP API** as a documented, versioned contract (`/api/data`, `/api/history`, `/api/info`, `/api/records`, CORS, mDNS), with a mock server for your own displays.

**System**
- Arduino-ESP32 2.0.17 (ESP-IDF 4.4.7); HTTPS only with enough memory; free heap and stack on the status page; settings storage checked at the start (data of another firmware is cleared); many robustness fixes from a review of the whole firmware.

### Changes since 2.0.0-rc.8

- **Free stack on the status page:** the lowest free stack so far of the loop, web and upload tasks (FreeRTOS high-water mark), also in `/api/info` as `system.stackFree` (`loop`, `web`, `wxUpload`, bytes) — a value near 0 warns before a stack overflow like the one fixed in rc.8.
- **Reset buttons: cross-site check added** — `POST /api/settings/reset` (rc.6) was missing the same-origin check every other state-changing request has; a foreign web page could have reset the records or deleted the chart history in a browser logged in to the node.
- **Static IP: the message names the field** — a rejected static IP now says which field is missing or invalid (e.g. *static IP: gateway missing or invalid – nothing changed*) instead of only "invalid address"; on a newly set-up node the gateway is empty and has to be filled in together with the address (forum report).
- **PSRAM (Heltec V4) is used – it never was before:** up to rc.8 the build lacked the switch that lets the Arduino core start the PSRAM (`BOARD_HAS_PSRAM`), so a V4 ran with the V3's memory (the V4 radio trace in the forum: 87 KiB free). Now: the chart history, the 10-min wind window and – automatically – every buffer of 4 KB and more (radio trace, HTTPS / TLS, Wi-Fi) go to the PSRAM; on a V3 they stay in internal RAM as before. The memory figures (status page, `/api/info` `heapFree` / `heapMin` / `heapLargest`, the HTTPS memory guard) now count internal RAM only; a running PSRAM shows as its own status-page row and as `system.psram` in `/api/info`. A V4 whose PSRAM still does not start says so on the status page, and the boot log repeats the driver's reason (it goes to UART0 only, never seen over the V4's USB log).
- **Radio trace of a tester evaluated (forum, rc.8 with 21 Ecowitt sensors), and what came of it:**
  - **LDS01 recognised:** the laser distance sensor sends 19-byte Fine Offset frames (family `0x54`) every 80 s; it now appears in the sensor table with ID, signal and packets (mark it ★, name it). Its values are not decoded yet – the trace file shows the raw bytes.
  - **The trace file shows the reception rate:** per sensor, how many of the transmissions expected from its send interval arrived (`5 of 6 sent (83 %)`, the repeat that WH31, WH51, WN32, … send ~60 ms later is not counted twice), and how long packets waited for the firmware (*read delay*). Reason: the WS90 in the trace arrived only about one time in three although it was one of the strongest sensors – the next trace shows where that comes from.
  - Real frames of all 15 sensor models in the trace are now regression tests of the decoders; WH57 counts strikes as a running total (stays at its value between storms).
- **Display: the bottom line is fully visible again** — the six text lines of the classic screen (and of the config portal and the LoRaWAN result) were 11 px apart, so the last one (*RF: n sensor(s)* / uplink result) was cut off at the bottom on every V3 and V4 since the first version; now they fit the 64 px (forum report). The big-value screens moved their last line up by one pixel.
- **Display: three new options** under *Settings → Display* (all off by default, existing nodes look as before): **orientation** rotated by 180° (a V4 held like in Meshtastic showed the text upside down), **battery voltage top right** on every screen (the Heltec's LiPo, *USB* without one — also without the LiPo measurement for the outputs) and a **heartbeat LED** (the Heltec's white LED on GPIO35 flashes every 2 s while the firmware runs, also with the display off). Forum suggestions.
- **Settings page: typing in the Display and System tabs no longer lags** — every keystroke there cost the browser 0.2–0.4 s (Safari, Chrome on macOS and Windows; with a few characters the Mac's spinning wheel). Cause: the ~350 fields of the Alarms tab sat inside the settings form, reassociated with their own form by `form='aform'`; the browsers' autofill / password handling went through them on every keystroke in a field after them. The Alarms tab is now its own form after the settings form (measured: 0–1 ms per keystroke in every tab). Present since the Alarms tab exists.
- **Own measurement cycle, decoupled from LoRaWAN:** new setting *Measurement cycle* (*Settings → Measurement*, 10–600 s, default **30 s**). The values — status page, REST API, display, chart, records, alarms — are evaluated that often; LoRaWAN, MQTT and Loxone send on their own intervals as before, each with its own wind and rain window (a 300-s uplink still covers 300 s). Up to rc.8 the cycle was the LoRaWAN interval, even with LoRaWAN off — on a node with the default 300 s the dashboard values changed only every 5 minutes. The first cycle now completes 30 s after a start (was a whole interval), so values, display and the chart's first point are there at once. LoRa-only low-power mode keeps the LoRaWAN interval as its cycle. The setting formerly called *LoRaWAN / measurement interval* is now *LoRaWAN uplink interval*.
- **Log: cycle summary at most once a minute** (`[Cycle … wind samples] …`), and *Wind: no valid sample* only when it starts — with a short measurement cycle these lines pushed everything else out of the 4-KB log.
- **WN30 by its name:** a WH31 frame without humidity is the temperature-only WN30 (forum note) — model *WN30*, on the dashboard a temperature probe instead of a thermo-hygro sensor; IT+ and other temperature-only sensors likewise.
- **Radio-clock time of a WH31 with a time receiver** (e.g. the DNT version with DCF77, forum question): its time frame (family `0x52`, decoded as in rtl_433) is recognised and shown on the status page (*Radio-clock time*, with the sensor's ID and how long ago) and in the radio trace — it no longer appears as an unknown frame. Not used as the node's clock yet.
- **Custom series — own charts for soil moisture, lightning & co.:** *Settings → Sensors → Custom series*: a free-text name, a source (wireless sensor or the board's DS18B20 probes) and a value — soil moisture, leaf wetness, lightning (strikes per bucket from the sensor's counter), storm distance, PM2.5 / PM10, CO₂, soil conductivity, temperature, humidity, pressure, illuminance, UV, battery or super capacitor voltage. Each gets its own chart on the dashboard (24 h / 7 days), with the series' name as title. Up to 4 series on a V3, 8 with PSRAM (V4); memory (~0.9 KB each) only for series that are set up; saved with the history (format version 2, older saved histories are still read). `/api/history` carries them as `series`.
- **Available placeholders, with their current values:** a list under the custom screens, the custom uploads and the alarm texts shows every placeholder that has a value right now (wireless sensors with their name); a click inserts it at the cursor of the field used last. Loaded only when opened (`GET /api/placeholders`).
- **Display: two custom screens** under *Settings → Display*: title plus 5 small lines, or title plus a large value and 2 lines, filled with placeholders as for the custom uploads (`Garden {rf2_temp:.1}{u_temp}`) — in the device's units, with `{clock}`, `{date}`, `{ip}` and the unit labels on top; a missing value shows as `--`. A preview below each screen draws it with the current values, also before saving (redrawn while typing, at most one request at a time, or with a button) (`POST /api/display/preview`). Tick them under *Screens* to include them in the rotation.
- **Framework: Arduino-ESP32 2.0.17 (ESP-IDF 4.4.7)** instead of 2.0.11 (4.4.5) – the last 2.x release (PlatformIO `espressif32 @ 6.11.0`), no code changes needed. Measured on a V3: 1–4 KB more free internal RAM (after start 256 instead of 247 KB, lowest value 132 instead of 128 KB, largest block 127 instead of 123 KB). The new bootloader comes with the factory image; an OTA update keeps the old one, which works too (tested).
- **Dashboard names WN32P and WN32 by their role:** *Indoor sensor (temperature, humidity, pressure)* and *Outdoor sensor (temperature, humidity)* instead of the generic thermo-hygro sensor of the WH31 (forum suggestion).

## 2.0.0-rc.8

Firmware: `universal-weather-node-2.0.0-rc.8.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.8-factory.bin` (first installation, USB at `0x0`). **Fix release — needed for every new installation** (rc.5 to rc.7 could not start on a new node); running nodes: update when convenient, nothing to check afterwards.

- **New nodes did not start (restart loop, no `WeatherNode` Wi-Fi) — since 2.0.0-rc.5:** the settings structure has grown to about 7 KB (alarms, custom uploads, sensor names, MQTT certificate), and the setup portal held four copies of it on the 24-KB loop-task stack — on the first start of a new node (and with the PRG button) it overflowed (`Stack overflow in task loopTask`). The portal now writes the settings in place and keeps its snapshot on the heap; saving the wind-direction calibration from the web settings (8-KB web task) no longer puts a copy on the stack either. The log shows the free stack when the portal starts and saves. Thanks to Dirk for the log. (The rc.7 fix for a settings area left by another firmware stays — it was not the cause here.)

## 2.0.0-rc.7

Firmware: `universal-weather-node-2.0.0-rc.7.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.7-factory.bin` (first installation, USB at `0x0`). A small fix release on top of rc.6; nothing to check after the update.

- **Settings storage with data of another firmware:** if *cfgdata* is not usable as settings storage — e.g. after Meshtastic, whose file system lies at the same flash address, and flashing only the factory image without erasing — the node now erases that partition at the start and comes up like a new one (setup portal) instead of failing to start. Erasing the whole chip when flashing (ESPHome web flasher: *Erase device*) still is the cleanest way.

## 2.0.0-rc.6

Firmware: `universal-weather-node-2.0.0-rc.6.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.6-factory.bin` (first installation, USB at `0x0`). Update from rc.5 under Settings → System → Firmware update; from rc.4 or older through the config portal (in a normal browser, see [installation](docs/installation.md#firmware-update-ota)).

**Check after the update** (release candidate: no conversion of old settings):
- a **value source set to *Off*** has to be set again (the value changed from `6` to `34`; otherwise it reads *Wireless 5*);
- value sources on ***Auto*** with ★ sensors now follow the order of your ★ list (arrows) — put the sensor that should feed the outputs first;
- wrong **rain-rate records** from a short MQTT / Loxone cycle can be cleared under Settings → System → Records.

- **Radio trace moved to the log page:** start, stop, download and discard are now on the password-protected log page (`/api/log`, box *Radio trace*); the status page keeps one compact row with the state and progress of a capture and a link there, so visitors no longer see buttons that end in a password prompt. After start / stop / discard the browser returns to the log page. The hex-ID field only appears when the filter *only this ID* is chosen. `/api/rf/trace` and `/api/davis/log` are unchanged.
- **Chart history kept across restarts and updates:** the 7-day (hourly) values are saved to the settings flash every 24 h, both ranges (24 h and 7 days) before every planned restart — firmware update, settings that need a restart, restart command. After the start they are restored as soon as the clock is synced; the time the node was off shows as gaps. The 24-h values are only a hand-over (removed after the restore), so a power cut loses them and at most a day of hourly values. The settings always come first: the history is not saved if less than 16 KB of the 64-KB settings partition would stay free. New in `/api/info`: `system.settingsStoreUsed` / `settingsStoreFree`.
- **Rain rate over at least 5 minutes:** with a short cycle (MQTT or Loxone every few seconds) the rate was the rain of that cycle divided by its length, so one 0.2-mm tip in a 10-s cycle read 72 mm/h (two tips 144 mm/h) — in the status page, records, chart history, MQTT, weather networks, alarms and on the display. The rate now uses a rolling window of at least 5 minutes (a send window that is already 5 minutes or longer keeps its own); amounts are unchanged. Wrong rain-rate records from before can be cleared under Settings → System → Records (reset).
- **Readable links in dark mode:** links (also visited ones) use the teal accent colour instead of the browser's default blue / purple on all pages; the help page and the wind-direction calibration now follow the dark theme too (help: also the theme chosen on the dashboard), and form controls and scrollbars match the theme (`color-scheme`).
- **Bresser together with Ecowitt / Froggit or IT+ (timed switching):** instead of plain alternating (about half of the packets missed) the receiver learns each sensor's send interval from its packets and switches to that sensor's data rate about 1 s before its next packet is due; in between the data rates are listened to in turn as before (finds new sensors). With sensors marked ★ only those are followed. Simulated 98–100 % of the packets for a Bresser station with a WH65, WS80 or WH31; field test pending. Status page: *timed reception for n sensors*. New module `src/rf_schedule.cpp` (host-tested).
- **Wireless sensor table updates itself:** under Settings → Sensors newly received sensors are appended every 5 s and signal / values refreshed while the page is open (new `GET /api/settings/rfsensors`, the table alone); cells with a field — a name being typed, a changed state — are never replaced. It only refreshes while the *Sensors* tab is shown and no firmware upload runs (the web server keeps a single login nonce; a refresh during an upload made the upload start over and ask for the password).
- **Wireless sensor type *All types*:** keeps listening to Bresser, IT+ and Fine Offset with timed switching and stores nothing (unlike *Auto*, which stops at the first type it finds) — to see everything in range or for sensors of several brands. Parameter 50 value `15`.
- **Value sources: every wireless sensor 1–32** (was 1–4): the source lists offer every sensor that is received or ★ (with its name and ID, no empty placeholders); *Auto* still only looks at 1–4. **Changed parameter value:** *Off* is now `34` (was `6`; Wireless n = n + 1, i.e. `2`–`33`) — **a value source set to *Off* has to be set again once after the update** (it would otherwise read Wireless 5).
- **Value source *Auto* follows your ★ order:** with ★ sensors *Auto* takes, after the board sensor, the first ★ sensor (in the order of the ★ list, arrows on the settings page) that delivers the value — all ★ sensors, not only the first four, and the order you set is the priority (before: wireless 1–4 in Ecowitt's sensor order). Sensors that are not ★ are no longer used by *Auto* while any sensor is ★. Without ★ sensors nothing changes (wireless 1–4, Ecowitt's order). **Check the value sources after the update** if you rely on *Auto* with several sensors delivering the same value.
- **Pulse inputs settle after the start:** wind, rain and the AUX pulse input / 2nd anemometer are not counted for the first 10 s after the start (a burst on the wind line right after an update showed as a 226-km/h gust in the chart history; the records were not affected, the clock was not set yet).
- **Reset values with buttons:** under Settings → System → *Reset values* buttons (with a confirmation, effective at once, no *Save*): reset the records (today to this year, or all incl. all-time), the new **Delete chart history** (both ranges, also the copy in flash — e.g. to remove an outlier), **Reset rain statistics** (today … year, last rain, rain since start, also the flash copy), **Reset sunshine duration** and, on PCB v2.0, **Reset AUX pulse total** (before only by downlink / MQTT command). New `POST /api/settings/reset`; parameter 64 for the records is unchanged.
- **Docs: WN20 rain correction** — the plain per-sensor rain factor **0.908** is now the recommended way (`ID:0:0:0.908`, wiki factor up to 5 mm/h); the rate-dependent `wn20` preset is marked experimental (no wiki figures above 10 mm/h yet). The WH40 preset equals the plain factor 1.016.
- **Docs: updating from the config portal on a phone** — use Chrome / Safari at `http://192.168.4.1/update`, not the automatic sign-in window: with an admin password set, Android's window can't show the password prompt and only reports *Webpage not available* (`ERR_HTTP_RESPONSE_CODE_FAILURE`) (forum report, update rc.4 → rc.5).

## 2.0.0-rc.5

Firmware: `universal-weather-node-2.0.0-rc.5.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.5-factory.bin` (first installation, USB at `0x0`).

Payload format unchanged except two new bits in the value-source field; existing nodes keep their settings and behave as before (pressure source *Auto* = the BME280 when one is detected).

**Portal-only functions in the web settings** (the config portal stays for the first setup and for nodes without Wi-Fi / web interface):
* **Wind-direction calibration:** *Settings → Sensors → Sensor calibration → Calibrate (guided)* opens the portal's 8- / 16-position wizard (`/calibrate`, live ADC reading, saved without a restart). Admin login, same-origin save; only on boards with a wind-vane input. See [Settings](docs/settings.md#wind-direction-calibration).
* **Payload decoder download** (ChirpStack / TTN, matching the firmware) in *Settings → Outputs → LoRaWAN* (`/decoder`, no login, as in the portal).
* **Switch Wi-Fi or the web interface off** (LoRaWAN-only node) in *Settings → System* (advanced) with a warning and a confirmation checkbox; refused unless LoRaWAN is enabled and joined, so the node stays reachable via the config portal (PRG 3 s) or a LoRaWAN downlink. See [Settings](docs/settings.md#switching-wi-fi-or-the-web-interface-off).
* New API routes in [OpenAPI](docs/api/openapi.yaml): `GET /decoder`, `GET /calibrate`, `GET /calibrate/sample`, `POST /calibrate/save`.
* The *Firmware update* section shows no live / restart tag (it is an action, not a setting).

**From the Ecowitt wiki (by Gyvate):**
* **Freshness per sensor type:** sensors that send only every 10 minutes (WH41 / WH43, WH45 / WH46 on battery) stay valid for 25 minutes (2.5 × their interval) instead of 5 — values, stale marks, Home Assistant availability and their table place; they never end the *Auto* search.
* **WS90 / WS80 on an external supply** (firmware ≥ 1.6.0 reports 0 V): *external power* instead of *battery low*.
* **WH40 preset** (`…:wh40`, ×1.016: its 0.1016 mm tips are reported as 0.1 mm).
* **Auto value sources** among wireless 1–4 follow Ecowitt's sensor order (e.g. wind WS90 > WS80 > WS85 > WS69 > WS68, rain WH40 > WN20 > WS69 > piezo).
* **WH51 raw AD** (`soilMoistureAd`) and an optional two-point soil-moisture calibration per sensor (`…:ad=AD0-AD100`).

**Easier forms:** fields that do not apply are hidden while you edit (static IP, MQTT, weather networks, Loxone, LoRaWAN, custom upload body, webhook body, display timing, wizard MQTT) — without JavaScript everything stays visible. The alarm form: *Monitor* / *Measurement* labels, a list of known sensors (name or model, Ecowitt ID) instead of typing the hex ID, measurements limited to what the sensor provides, no thresholds for yes/no values.

**Firmware update in the web interface:** *Settings → System → Firmware update* uploads a firmware file (`universal-weather-node-<version>.bin`, or the `-factory.bin` from 2.0.0-rc.1 on) with a progress bar, then restarts with a countdown back to the status page — no detour through the config portal anymore. Same checks as the portal (wrong files, a different partition table or low memory are refused before anything is written); only with an admin password (Digest login, same-origin), otherwise the portal remains the way. HTTPS requests, notifications, uploads and LoRaWAN uplinks wait during the upload. The status page links there when a newer version is available. Behind a reverse proxy allow uploads of ~2.5 MB. See [Firmware Update](docs/installation.md#firmware-update-ota).

**Install as an app (home screen):** app icons, a web app manifest (name = device name) and the head tags on every page — *Add to Home Screen* on iOS, *Install app* on Android / desktop. Over https (e.g. behind a reverse proxy) a small service worker keeps the last dashboard and its data available offline (*Offline – last data from …*); settings, setup, log, OTA and POSTs are never cached, and a firmware update renews the cache. See [Install as an App](docs/web-dashboard.md#install-as-an-app-home-screen).

**Per-sensor factors and WN20 correction:** the per-sensor calibration (*Settings → Sensors → Sensor calibration*) also takes factors for rain, wind (mean and gust), UV index and illuminance (`ID:t:h:rain:wind:uv:light`; older `ID:t:h` entries keep working). The rain factor applies to the counter's increments, never to the raw counter shown. Optional **WN20 preset** (`…:wn20`) after the Ecowitt wiki: 0.908 up to 5 mm/h, 0.773 above (verified up to 10 mm/h).

**Auto search no longer locks onto a neighbour's weak sensor:** the type is saved only after 3 valid packets from one sensor within 10 min with a mean signal ≥ −105 dBm (V4: −85 dBm); after 30 min with only weak sensors the best one is taken and marked *signal very weak*. The status page shows the search candidates; the wizard shows the type found with *Search again*. (A field node had saved the type after one packet of a neighbour's IT+ sensor at −114 dBm — the first confirmed real IT+ reception.)

**HTTPS with a memory margin:** a field node fell to 21 KiB free while a Pushover test ran next to a settings save. HTTPS requests (notifications, https weather networks, custom uploads, update check) now start only with ≥ 70 KiB free and ≥ 24 KiB in one free block (the TLS record buffers are two separate ~16.7 KB allocations), and not while a heavy page (settings, status, wizard, backup / restore) is being built; meanwhile those pages answer *busy, try again* (503) when a TLS request runs with little memory. The debug log shows the heap before / after each HTTPS request. (The TLS buffers themselves are fixed at 16 KB in the prebuilt libraries of this toolchain.)

**Heltec V4 on PCB v2.0 (firmware part):** pin map for the V4 sockets (wind direction GPIO6, wind speed GPIO44, rain GPIO16, 1-Wire GPIO43, vane supply GPIO34, VE.Direct RX 33 / TX 45), revision ID on GPIO15 (a V4 without it stays the wireless build), log over native USB (UART0 stays off on every V4). Status page: *v2.0 detected · Heltec V4 sockets*. Not yet tested on real hardware.

**PCB v2.0: Heltec V3 or V4** — see [Heltec V3 or V4 on the PCB](docs/pcb.md). The board has a second socket set for the Heltec WiFi LoRa 32 V4 (J19 / J20, 2.54 mm toward J1, plus the 1×2 socket J21 for the V4's GPIO15 / 16); fit **one** set only. On a V4 the board uses GPIO6 (wind direction), 44 (wind speed), 16 (rain), 43 (1-Wire), 34 (vane supply), 15 (revision ID) and 45 (VE.Direct TX, 100k pull-down R65); the V4's RF-front-end and USB pins stay unconnected. The V4's 5V pin (its USB VBUS) is fed through two LM66100 ideal diodes (U8 / U9: ≈ 4.9 V at the V4, no reverse current into a running USB host, USB-only mode powers the board); keep "remove JP8 and VIN before USB" for switched-off computers and always on the V3. GPIO19 / J16 pin 5 is now labelled VANE. Moved: JP8, JP12, J14 and the VE.Direct isolation gap; U2 / U3 now use the UMW SN74LVC2G14DBVR second source (the TI part was nearly out of stock); new V4 enclosure variant `3dprint/v20-v4/`. DRC 0 errors. *Not yet built — verify the points in `pcb/v2.0/CHECKLIST.md` on the first prototype.*

**Dashboard link stays visible in the navigation (GitHub #2):** the dashboard now has the same five links as the other pages (Dashboard highlighted) and the language menu at the same place.

**Less static RAM (about 10 KB):** the device log keeps the last 4 KB (was 8 KB, the log page shows correspondingly fewer lines); the history rings use 32 instead of 36 bytes per bucket (same JSON); the config portal's CA-certificate buffers (4.4 KB) are taken from the heap only while the portal runs.

**Smaller firmware:** the built-in help and the dashboard page are stored gzip-compressed and sent with `Content-Encoding: gzip` (the browser decompresses them; clients without gzip get them inflated on the node) — about 260 KB less flash.

**From tester feedback (rc.4)**
* **Rain per wireless sensor:** the sensor's own counter is now labelled *counter* (it counts since the sensor's last battery change, e.g. 6898.6 mm on a WH65); new **rain today** and **rain in the last hour** per sensor from the counter's increments (`rainToday`, `rain1h` in `rfSensors`, MQTT `<prefix>/rf/<ID>`, Home Assistant *Rain Today* `total_increasing`, Loxone `rfN_rainToday`). RAM only.
* **Lightning (WH57):** strikes today / last hour and the time of the last strike from the counter's increments (`lightningToday`, `lightning1h`, `lastLightning`; HA *Lightning Strikes Today*, *Last Lightning*); the raw counter is only a diagnostic now (HA *Lightning Counter*).
* **Wind direction** on the dashboard cards and the status page as compass point + degrees (*NE 45°*) instead of an arrow that was read as a trend.
* **Ecowitt IDs:** shown next to ours (*ID 900181A2 (Ecowitt 181A2)*, JSON `ecowittId`); the short form is accepted in the Mine / Hidden lists and replaced by the full ID when the sensor is heard.
* **Sensor names** (e.g. *Hochbeet*, 24 characters) in the sensor table and the setup wizard: dashboard, status page, JSON `name`, Home Assistant device *&lt;name&gt; (&lt;model&gt;)*; in the settings backup. The wizard's sensor list no longer reloads while you type.
* **Sensor battery voltage** (`batteryV`) where the sensor sends it (WH51, WN34, WH40 …).
* **Fix:** a save could be refused with "static IP (invalid address)" although static IP was not touched — a static IP stored without a valid gateway (config portal) failed every later save. Now an unchanged or switched-off static IP is never checked, an empty address means DHCP, and the portal only stores a complete static address.
* **Battery on the display:** no more "Bat: 0.000V" — with LiPo measurement off nothing is shown, below 2.5 V *USB* (also on the status page).
* **PCB v2.0 on a V3:** with VE.Direct off, its TX pin (GPIO34) is driven high — the ADuM121N isolator draws about 1 mA instead of 3.9 mA with a floating input.
* **`/api/info` `system`:** uptime, free heap, minimum free heap and largest free block (bytes); the status page shows the largest block too — for watching a node over days.
* Less static RAM: the config portal's firmware-upload buffers (6 KB) are allocated only when an upload starts.
* Installation: tips for downloading the `.bin` (not the GitHub page), Chrome/Edge, the first DHCP and reopening the portal.

**Davis phantom-rain filter** — see [Settings](docs/settings.md#settings-reference) (*Davis (diagnostics)*).
* An implausible jump of the Davis tip counter (a corrupt packet that passed the CRC, a decrement that is not a 7-bit wrap, a counter reset) is held until the next counter packet confirms or contradicts it: a corrupt value is dropped, a confirmed jump is rain if it fits the per-minute limit, else the counter is re-based without counting it. Logged to the device log and the radio trace. Settings (advanced): filter on / off, tips per packet without confirmation (8), max. tips per minute (50). Heavy rain passes unchanged.

**OLED weather screens** — see [Display](docs/settings.md#display).
* New settings tab *Display*: on for 20 s after PRG (default, as before), always on, or N minutes after PRG; screens classic status, temperature, wind, rain, pressure (with tendency arrow and trend word), status (IP, `.local` name, RSSI, sensors, active alarms) with rotation; brightness; night-off hours. A short PRG press while the display is on shows the next screen. Texts in the device language.

**Less static RAM:** the log download buffer (8 KB) and the settings handler's copy of the configuration (5 KB) are now taken from the heap only while needed.

**Alarms and notifications** — see [Alarms and Notifications](docs/alarms.md).
* Up to 12 alarm rules on any main or derived value, the frost / fog / sultry warnings or a value of a wireless sensor (leak, lightning distance, soil moisture, CO2, PM2.5, silent for N minutes, battery low …): above / below, raise and clear threshold (hysteresis), minimum duration, repeat interval, all clear, priority 1–5, message templates with placeholders in the device language. Ready-made rules: frost, fog / dew, sultry, storm (pressure falling ≥ 6 hPa / 3 h), rain starts. Unavailable (stale) values never raise or clear an alarm.
* Channels: ntfy (server, topic, token, tags), Pushover (incl. emergency priority with retry / expire), Telegram, MQTT (retained `<prefix>/alarm/<n>` state per rule, events to `<prefix>/alarm`, one Home Assistant binary sensor per rule) and a webhook (GET / POST with a JSON body template). One request at a time on the upload task, waits for enough memory for TLS, retries with back-off; a test button per channel. Tokens are write-only, never logged, and only in a settings backup with *include passwords and keys*.
* New settings tab *Alarms* (own form), parameter 66 (rules on / off), `GET /api/alarms` ([schema](docs/api/schemas/alarms.schema.json)), `/api/data` `alarms` (active rules, shown as dashboard badges), status-page box *Alarms*, send status per channel in `/api/info` `outputs.status`.

**Custom uploads and more weather networks** — see [Weather Networks](docs/weather-networks.md).
* Two custom HTTP uploads: URL template, GET / POST with a body template, interval; placeholders such as `{temp}`, `{wind:kmh}`, `{qnh:inhg}`, `{rain_day:in}`, `{temp:.1}`, `{time_utc}`, `{rf3_temp}` (URL-encoded in URLs, JSON-escaped in JSON bodies) — the same engine as the alarm messages and webhook.
* **Met Office WOW** (WU-style, per its data-format page; WOW has announced its closure) and **CWOP** (APRS weather report over APRS-IS `cwop.aprs.net:14580`, passcode −1 for CWOP IDs, position from latitude / longitude). Not added, as no public upload specification could be verified: PWSWeather, Windguru, Windfinder.

**Smaller firmware:** the built-in help (documentation) was stored twice in flash; now once (about 290 KB less).

**Calibration** — see [Calibration](docs/settings.md#calibration).
* Offsets for temperature (K), humidity (%) and the station pressure (hPa, before the QNH reduction), factors for rain and wind speed / gust — applied after the value source, for board and wireless sensors alike, so every output (status, dashboard, `/api/data`, MQTT / Home Assistant, LoRaWAN, Loxone, weather networks, records, derived values) sees the corrected value. Parameters 59–63, *Settings → Sensors → Sensor calibration*.
* Per wireless sensor: temperature / humidity offsets by sensor ID (`ID:temperature:humidity`, up to 32), applied when a packet is stored — they also correct that sensor's own values (`rfSensors`, `<prefix>/rf/<ID>`, its HA device).

**Records** — see [Records](docs/values.md#records).
* Min / max with time of temperature, humidity, pressure (QNH), max gust and rain rate, and the largest daily rain — today, yesterday, this month, this year, all time; local-midnight roll-over; one flash record written at most hourly and before planned restarts. New `GET /api/records` ([schema](docs/api/schemas/records.schema.json)), dashboard panel *Records*, `/api/data` `tempMinToday` / `tempMaxToday` / `gustMaxToday` (also MQTT, three HA entities, Loxone). Reset in *Settings → System* (parameter 64, all-time separately). The dashboard's former *Records (min · avg · max)* panel is now called *Chart range*.

**Send status per output** — status page and `/api/info` `outputs.status`: for LoRaWAN, MQTT, Home Assistant discovery, Loxone and each weather network the last success, the last error (time, code, short text — no URLs or keys) and the failures in a row.

**Settings backup and restore** — see [Backup and Restore](docs/settings.md#backup-and-restore).
* *Settings → System*: download all settings as `uwn-settings-<host>-<date>.json` (passwords and keys only when ticked, with a warning) and restore from such a file — validated like a manual save, the changes are listed, restart if needed; files of a newer major format are refused; the LoRaWAN session stays untouched. `GET /api/settings/backup`, `POST /api/settings/restore`.

**Sun and moon** — see [Sun and Moon](docs/values.md#sun-and-moon).
* Computed on the node from latitude / longitude, no internet: sunrise, sunset, civil twilight, solar noon, day length, sun elevation, clear-sky solar maximum, moonrise / moonset / transit, moon illumination and phase; polar day / night and days without moonrise or moonset handled. `/api/data` `astro`, dashboard panel *Sun & moon* (with a hint when the location is missing, also in the settings), HA timestamp entities *Sunrise / Sunset / Moonrise / Moonset*, *Moon Phase*, *Moon Illumination*, Loxone `astro…` (minutes since midnight). Tested against U.S. Naval Observatory values (sun ±1 min, moon ±3 min).
* Sunshine duration optionally by solar radiation ≥ 0.4 × clear-sky maximum (WMO-like) for a W/m² sensor (Davis solar radiation); parameter 65.
* Latitude / longitude are now used on the node (and still only sent to AWEKAS).

**Setup wizard** — see [Setup Wizard](docs/installation.md#setup-wizard).
* After the first start or a factory reset the dashboard opens a step-by-step wizard (`/setup`, five languages): language → wireless station (live list, mark ★ / hide ✕, "I have no wireless sensors") → location (name, altitude, optional position and time zone from the browser) → units → admin password (strongly recommended) → optional outputs (MQTT / Home Assistant, weather networks, Loxone) → summary. Skip, back and "later" on every step; it never blocks the dashboard (once per browser session, gone for good when finished or closed). Each step posts to the normal settings handler; restart fields are applied by one restart at the end. Open without login only while no admin password is set and the setup is not done; can be started again in *Settings → System*. New parameter 58 (setup done; existing nodes count as done), `POST /setup/done`. The portal's start text now points to the wizard.
* The language step preselects *Auto* (follows the browser) instead of the detected language.
* The Wi-Fi-change result banner and the radio-trace start errors are now translated; German "Freier Heap" → "Freier Arbeitsspeicher".

**Web interface in five languages** — see [Language](docs/settings.md#web-settings-page) and [Translations](docs/development.md#translations-web-interface).
* Status, settings (all tabs, hints, sensor table, messages after saving), log, radio-trace and firmware-update pages, the wind-calibration page and the setup portal's parameter labels in **English, German, French, Spanish and Portuguese**; technical names (JSON keys, topics, parameter names, units, sensor models) stay as they are. The help page (documentation) stays English; WiFiManager's built-in portal pages too.
* New setting **Language** (*Settings → Basics*, parameter **57**, portal field `uilang`): *Auto* (each browser's `Accept-Language`, region tags such as `de-AT` count) or a fixed language. A language menu on every page (and the dashboard's) sets a per-browser choice (cookie `wnLang`), shared between the dashboard and the other pages; the dashboard otherwise follows the device setting. `/api/info` `device.language`.
* One source for all texts: `i18n/*.json`, compiled into flash at build time (`tools/i18n_gen.py`); a test fails on missing keys or differing placeholders.
* The settings, status and log pages are now streamed in small chunks instead of being built as one large string (the settings page needed ~36 KB of contiguous heap and answered 503 on a fragmented heap).

**Settings in tabs, wireless sensors Mine / Received / Hidden** — see [Web Settings Page](docs/settings.md#web-settings-page) and [Mine, Received, Hidden](docs/wireless-sensors.md#mine-received-hidden).
* The settings page has tabs **Basics**, **Sensors**, **Outputs**, **System** (deep links `#sensors` …; one *Save*, back on the same tab; without JavaScript all tabs are shown). **Show advanced options** (remembered in the browser) reveals the expert fields, hidden by default: Davis diagnostics, CPU frequency, debug mode, the sensor ID lists as text, I/O scale factors, the update version-list URL. All fields keep their meaning; the intervals of MQTT / LoRaWAN wind values moved to *Outputs*.
* **Wireless sensor table** (tab Sensors): every sensor with number, ID, kind, signal, age and values, and its state — ★ **Mine** (the former ID list: numbered first in this order, wireless 1–4 = value sources, Home Assistant device; arrows change the order), ○ **Received** (output everywhere, numbered after the ★ ones, no HA device) or ✕ **Hidden** (new hidden list: never stored, numbered or output — REST, MQTT, HA, Loxone, sources). Hidden sensors still in range are listed collapsed, with *unhide*.
* **Only my sensors** (new switch): on = only ★ sensors are received, like an ID list before; off = all except hidden, ★ first. **Existing nodes with an ID list start with it on (identical behaviour), without one off.** With it off and some ★ sensors, the others now get numbers after them (before, a list excluded them).
* Status page: ★ / ✕ buttons per sensor and "*n* hidden sensors in range". New `POST /api/rf/sensor` (`id`, `action=mine|received|hide|up|down`), parameters **55** (only my sensors) and **56** (empty the hidden list), portal fields `rfignore` / `rfonly`, `rfSensors[].mine` in `/api/data` / MQTT, `/api/info` `wireless` (counts). A ★ sensor always gets a table place (it takes the one of the other sensor heard longest ago).

**Pressure as a value source** — see [Value Sources](docs/wireless-sensors.md#value-sources).
* New setting *Source: pressure* (web settings, portal field `srcs` as sixth value, **parameter 54**): *Auto* (BME280 first, then wireless 1–4 that send pressure — indoor sensors are fine here), *Board*, *Wireless 1–4*, *Off*. Wireless barometers: Ecowitt / Froggit **WS69** with pressure module and **WN32P / WH25 / WH32B**; Bresser, IT+ and Davis transmitters send none.
* The sensors' station pressure is reduced to sea level with the configured altitude by the same formula as the BME280 path, so `pressureAbs` / `pressureQnh`, the 3-h tendency and weather trend, history, Home Assistant (pressure entities now also announced with wireless sensors on), weather networks, LoRaWAN and the display work with either source. Freshness per value as for the other groups (5 min); per-sensor `stale` can now list `pressure`.
* JSON / `/api/info`: `sources.pressure`; `/api/info` `available.pressure` follows the source. LoRaWAN value-source field (CayenneLPP Ch 16 / binary field 33): bits 10–11 = pressure (existing bits unchanged; older firmware leaves them 0 → `none`); decoder updated.

**AWEKAS: more fields** — see [Weather Networks](docs/weather-networks.md).
* Now also sent (positions per the AWEKAS upload API): **UV index** (UV source), **brightness** in lux (light source), **sunshine hours today** (the node's sunshine statistics, with a light source), **pressure tendency** (−2…2 from the 3-h tendency classes) and **solar radiation** in W/m² — only measured (Davis solar radiation sensor as the light source; then no brightness, the Davis lux value is only an approximation). Soil temperature stays empty.

## 2.0.0-rc.4

Firmware: `universal-weather-node-2.0.0-rc.4.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.4-factory.bin` (first installation, USB at `0x0`). Payload format unchanged; existing nodes keep their settings (also the sensor ID list and the *Wireless 1–4* value-source choices).

**Up to 32 wireless sensors** — see [Wireless sensors](docs/wireless-sensors.md).
* The node now receives up to **32** wireless sensors at the same time (was 4) and *Wireless sensor IDs* takes up to 32 IDs — a fixed table reserved at start, no per-sensor memory allocation at run time (no heap fragmentation). Each sensor has a number 1–32 (`rfSensors[].slot`): its position in the ID list, else the reception order. Only 1–4 can be value sources — *Wireless 1–4*, *Auto* and parameters 45–49 keep their meaning; sensors 5–32 are reported everywhere but never feed the main values.
* All of them appear on the status page (*Wireless n · ID …*), as dashboard cards (with `#n`), in `/api/data` / MQTT `rfSensors[]` (`slot` 1–32, at most 32 items), on Loxone as `rf1_…` … `rf32_…` (was limited to slots 1–9 in the code, 1–4 in practice) and in the settings hint of received IDs.
* MQTT: the data message is streamed into the connection instead of being serialized into a copy first (~5 KB with 32 sensors), so the MQTT client buffer no longer grows to the message size.
* An ID list saved by an older firmware loads unchanged (the stored string is the same; the field only got longer). After a downgrade, a list longer than 47 characters would be read as empty (= accept any sensor).

**Home Assistant: one device per wireless sensor** — see [Wireless sensors in Home Assistant](docs/mqtt-home-assistant.md#wireless-sensors-in-home-assistant).
* New MQTT topic **`<prefix>/rf/<ID>`** per received sensor (its `rfSensors[]` object), published after each data message.
* Every sensor whose ID is in *Wireless sensor IDs* gets its own HA device (*"<model> <ID>"*, connected via the node) with entities only for the values it sends: temperature, humidity, wind speed / gust / direction, rain total (`total_increasing`), UV, illuminance, solar radiation, soil moisture, lightning count / distance; diagnostics battery low, signal strength, last packet age, supercap voltage. Unavailable when the sensor has not been heard for 5 min. Configs go out 4 per second (worst case 32 sensors × 16 entities: a little over 2 min). Sensors not in the list (neighbours) get no device; with an empty list there are none (the status page and the settings hint say so).
* Removing an ID from the list deletes its device in HA (retained configs cleared); the announced IDs are remembered across restarts.

**More Ecowitt / Froggit sensors (decoded from published frames, not yet tested with real sensors)** — see [Wireless sensors](docs/wireless-sensors.md).
* Received in the same 17.24 kbit/s phase as the other Fine Offset sensors (no switching): air quality **WH41**, **WH0290**, **WH43**, **WH45 / DP250**, **WH46** (PM1 / PM2.5 / PM4 / PM10, CO₂, temperature, humidity, USB power), leak **WH55 / DP70** (alarm, sensitivity, raw value, channel), leaf wetness **WN35 / DP10**, soil **WH52** (temperature, moisture, EC), and the thermo-hygro(-baro) family without a family code **WN32P** (WH25 / WH32B / WN32B, with station pressure) and **WN32** / WN32EP (WH32 / DP40).
* New per-sensor values in `rfSensors[]` / `<prefix>/rf/<ID>`: `pressure` (node pressure unit), `pm25`, `pm10`, `pm10Estimated`, `pm1`, `pm4`, `co2Ppm`, `externalPower`, `leak`, `leakHighSensitivity`, `leakRaw`, `leafWetnessPct`, `conductivityUsCm`; WH55 also `channel`. They are per sensor only (no new value-source groups); a WS69 with pressure module now also reports its `pressure`.
* Home Assistant: new per-sensor entities *Pressure*, *PM2.5*, *PM10*, *PM1*, *PM4*, *CO2*, *Leak* (binary sensor, `moisture`), *Leaf Wetness*, *Soil Conductivity* (25 possible entities per sensor, all cleared when an ID is removed). Loxone `rfN_pm25`, `rfN_co2Ppm`, `rfN_leak`, … Status page and dashboard cards (all five languages; new kind *Leaf wetness sensor*).
* A WH31 frame with 0 % humidity (outside the WH31's range, e.g. from a temperature-only WN30) no longer reports humidity.

**Radio trace ("Funk-Mitschnitt") for support** — see [Capturing a radio trace for us](docs/wireless-sensors.md#capturing-a-radio-trace-for-us).
* Status page, box *Wireless sensors*: **Start capture** for 5 / 15 / 60 min, recording all packets, only unknown / failed packets, or one sensor ID; progress (packets, buffer fill, time left), *Stop*, *Discard* and **Download diagnostic file** (`uwn-rftrace-<hostname>-<YYYYMMDD-HHMM>.txt`).
* Every packet of every receive phase — Bresser, IT+ 17.241 / 9.579 kbit/s, Fine Offset (+ IT+) 17.241 kbit/s, Davis — with uptime / local time, phase, RSSI, result (OK / IGNORED / FAILED / UNKNOWN), the failed check (CRC, sum, digest, family code), decoded model, ID and values, and the raw bytes; also frames that fail their checks or come from unknown families. Header with firmware, board, receive settings, ID list, sensor table and statistics per phase and per ID over the whole capture — never Wi-Fi, MQTT, admin, LoRaWAN or weather-network credentials (host-tested); it does contain the neighbours' sensors in range, which the page and the file say.
* About 26 KB of RAM, allocated only when a capture starts (refused if the free heap is too low), kept for the download until *Discard*, a new start or a restart.
* REST: `POST /api/rf/trace` (start / stop / clear) and `GET /api/rf/trace` (file; `?status` = progress JSON), Digest, same-origin POST, no CORS.
* The Davis sniffer capture is now this trace: Davis mode starts an open-ended one (unless a trace is running); `/api/davis/log` keeps working and returns the same text. Davis diagnostics settings unchanged.
* Receiver libraries: `TfaWeatherSensor::getRaw()` (IT+ frames before decoding) and a raw-frame hook in the Bresser fork (`WeatherSensor::setRawHook()`, see its FORK.md).

**Davis Vantage Pro2 / Vue wireless (experimental, not yet tested with a real station)** — see [Davis wireless](docs/wireless-sensors.md#davis-wireless).
* New *Wireless sensor type* **Davis (exclusive)** (parameter 50 / portal `rfproto` = `17`): receives an EU 868 MHz Vantage Pro2 / Vue ISS or anemometer transmitter 6332 with the SX1262 and follows its 5-channel hop sequence (acquisition with frequency-offset scan, tracking with period PLL, re-acquisition after 12 misses, optional software AFC). Exclusive: **LoRaWAN is paused** (status page: *LoRaWAN paused: Davis mode*) and no other wireless sensors are received; *Auto (search)* never selects it.
* Values (temperature, humidity, wind every 2.5 s, rain from the bucket-tip counter with wrap, UV, solar radiation, battery flag, Vue supercap) appear as wireless sensor `DA0000ii` and feed the value sources; new `rfSensors[].solarWm2`.
* Field-test tools, all live without reflashing (web settings *Davis (diagnostics)*): transmitter ID, frequency offset, offset scan, AFC, RX window / guard, channel table, receiver bandwidth, rain collector, station model, **sniffer** (every packet with raw bytes, CRC, decoded value and timing error to the log, per-minute summary) and **raw capture** on one channel; status page box *Davis*, `davis` object in `/api/data` / MQTT, full capture at the new `GET /api/davis/log`.
* New library `lib/DavisSensorReceiver` (own, MIT): decoder and hop state machine host-tested against published sample packets and a simulated transmitter.

**HTTP API for your own displays and apps** — the JSON endpoints are now a documented, versioned contract: [Building Your Own Display or App](docs/api.md).
* **Contract files:** [OpenAPI 3.1](docs/api/openapi.yaml) for every HTTP endpoint and JSON Schemas (2020-12) for [`/api/data`](docs/api/schemas/data.schema.json) (= MQTT data topic), [`/api/history`](docs/api/schemas/history.schema.json) and [`/api/info`](docs/api/schemas/info.schema.json) — every field with type, unit (or unit field), range and when it is present. Example responses of five setups in [`docs/api/examples/`](docs/api/examples/), generated by the real firmware serializers; a contract test fails when the firmware emits an undocumented field or the examples drift.
* **`apiVersion`** (`1`) in `/api/data`, the MQTT data topic, `/api/history` and `/api/info`. Within one version fields are only added; renames, removals or type/unit changes need version 2. Not sent to Loxone (UDP).
* **New `GET /api/info`:** device name and mDNS host name, firmware version, board / PCB revision, units of every value, enabled outputs (Wi-Fi, MQTT, LoRaWAN, Loxone, weather networks — no addresses, IDs or keys), which value groups are available and their sources, cycle length, history ranges. No authentication.
* **CORS:** `/api/data`, `/api/history` and `/api/info` send `Access-Control-Allow-Origin: *` and `Cache-Control: no-store` and answer `OPTIONS` preflights — a page from any origin can read the node. Settings and log stay same-origin with Digest authentication.
* **mDNS:** the node is reachable as `<device-name>.local` (lower case, other characters as `-`; unnamed: `weathernode-<MAC>`) and announces `_http._tcp` and `_weathernode._tcp` with TXT `api=1`, `path=/api/info`, while Wi-Fi is up and the web API is on.
* **Tools:** a [mock server](tools/api-mock/README.md) (Python standard library) serves the examples with drifting values, and [`examples/simple-display/index.html`](examples/simple-display/index.html) is a dependency-free template display.
* Other JSON output unchanged. New link check for the documentation (`test/doc_links.test.js`).

**Fixes**
* Value sources: *Auto* no longer takes the temperature / humidity from an **indoor sensor** (Ecowitt WH45 / WH46, WN32P / WH25) in wireless 1–4 — without an ID list it could otherwise feed the outdoor temperature. *Wireless n* can still select one explicitly.
* Status page: the wireless receiver no longer says "listening … between LoRaWAN uplinks" when LoRaWAN is off.
* Dashboard: the Ecowitt **WN34** shows as *Temperature probe* (DE *Temperaturfühler*, all five languages) and the **WN38** as *Black globe thermometer* instead of *Pool thermometer*; Bresser pool sensors unchanged. The JSON `type` stays `3` (documented: use `model`).
* **History buckets covered twice their span:** a bucket only closed with the first cycle at least 5 min (1 h) after its first cycle, so with the default 300-s cycle every 5-min bucket held two cycles and the "24 h" chart reached back ~48 h (the 7-day one ~8 days at 1-h cycles; trends and rain 1 h/24 h were based on these wider buckets). Buckets are now fixed windows — on the wall clock once it is synced, on the uptime before — and a cycle counts in the window it ends in; one point per window (windows without a cycle are gaps), so 288 points are exactly 24 h and 168 exactly 7 days.
* **Hostname:** the Wi-Fi/DHCP hostname is now the same sanitised name as mDNS (`weather-mast` for "Weather Mast", `weathernode-<MAC>` without a name; was the raw device name, and in practice often the ESP default because it was set after the Wi-Fi mode), also in the Wi-Fi change test and the setup portal; shown on the status page.

## 2.0.0-rc.3

Firmware: `universal-weather-node-2.0.0-rc.3.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.3-factory.bin` (first installation, USB at `0x0`). Payload format and settings unchanged.

**Heltec WiFi LoRa 32 V4**
* Same firmware image for V3 and V4; the board is detected by flash size (setting *Heltec board*: Auto / V3 / V4). The V4's RF front end (V4.2 GC1109 / V4.3 KCT8103L, detected at boot) is switched for receive and transmit like Meshtastic does, put to sleep with the radio, and the radio's TX power is reduced by the amplifier gain so LoRaWAN stays at the regional limit (EU868 16 dBm).
* V4 = build without PCB only: PCB revision, board wind / rain, 1-Wire and the v2.0 I/O are disabled (GPIO2/5/7 drive the front end); status page and JSON (`status.board`, `status.boardFem`) show the board. V4-R8 is reported as not supported. *(Since confirmed on real V4.2 and V4.3 hardware.)*

**Documentation**
* README reduced to a short landing page with a Quick Start and an "I want to …" signpost; topics moved to [`docs/`](docs/) (installation, wireless sensors, minimal build, web dashboard, MQTT / Home Assistant, weather networks, Loxone, values, settings, LoRaWAN, PCB, troubleshooting, development), changelog to `CHANGELOG.md`. The device's built-in help page joins README, docs and changelog into one offline page.

## 2.0.0-rc.2

Firmware: `universal-weather-node-2.0.0-rc.2.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.2-factory.bin` (first installation, USB at `0x0`). Payload format unchanged (no decoder update needed); existing nodes keep their settings.

**Easier start for a Wi-Fi station with a wireless sensor**
* **New defaults for new nodes** (existing nodes keep their settings): Wi-Fi and web dashboard **on**, LoRaWAN **off**, wireless sensors **on**, board wind / rain sensors **off**. Enter the Wi-Fi in the portal — done.
* **Wireless sensor type *Auto (search)*** (new default, parameter 50 value `16`): cycles through Bresser, 17.241 kbit/s (Ecowitt / Froggit + IT+) and IT+ 9.579 kbit/s and stores the type of the first sensor it hears (respecting the ID list). The display shows the node's URL and the search state when LoRaWAN is off.
* Portal and web settings start with the basic fields; LoRaWAN moved to the end as *optional*.
* README restructured: Quick Start for the wireless station first, PCB and LoRaWAN further down.

**New values**
* **Rain this week / month / year** (`rainWeek`, `rainMonth`, `rainYear`; ISO week, local time) in JSON/MQTT, Home Assistant (`total_increasing`), status page and dashboard.
* **Rain and sunshine statistics survive power cuts and firmware updates** (setting *Keep rain statistics over a power cut*, parameter 51, default on): today, yesterday, week, month, year, sunshine and last rain are saved to flash in one 68-byte record at most once per hour and before every planned restart (OTA, settings, `0x02`) — a power cut loses at most the last hour. All restarts go through one function that saves first. RTC data in one fixed block, so new firmware builds no longer reset the daily values.
* **Vapour pressure deficit** `vpd` (kPa).

**Dashboard redesign**
* Warning badges, a large "now" block (temperature with feels-like, trend, today's min/max; humidity with dew point and VPD; pressure with tendency arrow; wind; rain; UV with WHO colour), rain panel from rate to year, derived values panel, wireless sensor cards (model, ID, signal, age, battery, supercap, stale values, source chips), dew point in the temperature chart, rain bars per hour / day; everything without data is hidden. All languages updated.

**Loxone**
* **UDP push** to a Loxone Miniserver (one `name=value` datagram per value, optional prefix, own interval; parameters 52/53) and documented **Virtual HTTP Input** recognition for `/api/data`. `rfSensors` entries now carry `slot` (1–4); `radioBatteryLow` is always present while wireless sensors are on.

## 2.0.0-rc.1

Firmware: `universal-weather-node-2.0.0-rc.1.bin` (OTA / USB at `0x10000`) and `universal-weather-node-2.0.0-rc.1-factory.bin` (first installation, USB at `0x0`). Release candidate for 2.0.0; settings and payload format unchanged since 2.0.0-beta.3.

* **OTA with either file:** the portal's firmware upload also accepts the `-factory` image and writes only its firmware part (from `0x10000`), after checking that its partition table matches the node's; otherwise refused with a hint to flash over USB. Nodes on 2.0.0-beta.2 or older still need the file without `-factory`.
* **Fine Offset WS85 / WS90:** the voltage of the solar-charged super capacitor as `supercapV` in `rfSensors` and on the status page — only for these stations, other sensors don't get the key.
* Docs: prototype disclaimers removed; PCB and LoRaWAN marked optional in the introduction (Heltec V3 + a wireless station is enough, BME280 recommended); 3D-printable enclosure for the minimal wireless build (`3dprint/case_minimal.py`, 12.5 × 4.5 mm cable slot for the Dupont plugs).

## 2.0.0-beta.3

Firmware binary: `universal-weather-node-2.0.0-beta.3.bin` (application image for OTA or USB). Same hardware support and beta status as 2.0.0-beta.2; existing settings keep their meaning, payload format unchanged (no decoder update needed).

**Ecowitt / Froggit (Fine Offset)**
* **868 MHz sensors:** WH65/WS69, WS68, WS80, WS85, WS90, WH31/DP50, WN34, WN38, WH40, WN20, WH51, WH57 — received in the same 17.241 kbit/s phase as IT+ (*Wireless sensor type* values 8, 10, 14, 9). New library `lib/FineOffsetSensorReceiver` (own, MIT). `rfSensors` gains `model`, `channel`, `soilMoisturePct`, `lightningCount`, `lightningDistKm`. Not yet tested with real sensors.

**Docs**
* **Installing in the browser:** step-by-step guide with [web.esphome.io](https://web.esphome.io) and the new **factory image** `universal-weather-node-<version>-factory.bin` (bootloader, partition table and firmware in one file, flashed at `0x0`) — no PlatformIO needed for the first installation.
* **OTA file check:** the portal's firmware upload (`/update`) refuses a `-factory` image or any non-firmware file before writing anything (a factory image in the app slot would leave a node that doesn't boot); the upload page names the right file.
* Wiring graphic for the [minimal wireless build](docs/minimal-build.md) (Heltec V3 + BME280 on four wires, USB-C power); architecture note: sensors are read directly, Wi-Fi is output only.

## 2.0.0-beta.2

Firmware binary: `universal-weather-node-2.0.0-beta.2.bin` (application image for OTA or USB). Same hardware support and beta status as 2.0.0-beta.1. **Update the payload decoder on ChirpStack/TTN first** (binary format version 4). New settings keep the previous behavior by default (MQTT interval 0 = like the LoRaWAN interval, wind values *interval*, value sources *Auto*, wireless sensors off); the wind sample interval default changes to 1 s for new installations, stored values are mapped to 1 s or 3 s.

**Wireless sensors and value sources**
* **Wireless sensors (Bresser, 868 MHz):** the LoRa chip receives Bresser 5/6/7-in-1 stations and other Bresser sensors between LoRaWAN uplinks (setting *Wireless sensors*, parameter 44, optional ID filter). Values on the status page and as `rfSensors` in `/api/data` / MQTT. Uses a fork of BresserWeatherSensorReceiver (MIT) in `lib/`, adapted to the shared transceiver and RadioLib 7.
* **Value sources:** per group (temperature/humidity, wind, rain, UV, light) *Auto* (board first, then wireless 1–4 with values not older than 5 min), *Board*, *Wireless 1–4* or *Off* — for LoRaWAN, MQTT/JSON, Home Assistant, weather networks, history and display (settings, portal field `srcs`, parameters 45–49). Wireless wind is aggregated per path like the anemometer (interval / 10 min); rain only adds increases of the selected source, so switching never jumps. New: `sources`, `lightLux`, `radioBatteryLow` in JSON; CayenneLPP Ch 15/16; wireless UV index; temperature/humidity no longer require a BME280 (pressure still does). Decoder updated (versions 1–4).

**LoRaWAN**
* **Compact binary format version 4** (always sent; decoder reads versions 1–4 — update it on ChirpStack/TTN **before** the firmware): variable-length presence mask (1–6 bytes instead of 4), UV voltage and index as separate fields (bits 31/32, no flag byte), new fields value sources (33) and illuminance (34), Victron values as separate fields (26, 35–41) instead of a fixed 14-byte block. A value that is not available takes no space; no existing value was removed. Typical station 1–3 bytes smaller than in 2.0.0-beta.1, minimal packet 3 instead of 6 bytes.
* Rejoin automatically after 288 uplinks in a row without any downlink (3 × the ADR acknowledgement window); if that does not help, the threshold doubles up to 2304 uplinks, any downlink resets it. A session that had stopped receiving downlinks — uplinks fine, ADR stuck at SF12, queued commands never delivered — previously stayed that way until the next restart.
* Failed joins are retried after 1, 2, 4 … minutes, at most every 60 min, instead of every minute — protects the join duty cycle and the DevNonce budget during network outages.
* **LoRaWAN airtime:** the uplink interval is stretched automatically to keep 1 % airtime at slow data rates (shown on the status page).

**Measurement and aggregation**
* **Separate aggregation per path:** LoRaWAN, MQTT and the weather networks keep their own windows; one send no longer resets the values of another. Rain: one running total, each path reports the difference since its own last send (interface unchanged).
* **MQTT interval** (setting, parameter 41): MQTT can publish faster than LoRaWAN, e.g. every 5 s; `0` keeps the old behavior (like the LoRaWAN interval).
* **Gust = highest 3-s mean** (WMO) instead of the highest single sample; **wind sample interval** 1 s (new default) or 3 s — other values map to a step (parameter 2 keeps working).
* **Wind values per path** (parameters 42/43): *interval* (since the last send, for downstream aggregation such as Grafana) or *10 min* (WMO values of the last 10 minutes from a 10-min ring buffer).
* **Weather networks** always get 10-min WMO wind values, independent of their upload interval.
* BME280 read every 10 s (at least once per base cycle) instead of every sub-sample. Docs: new section *Measurement and Aggregation*.

**Derived values, statistics and networks (all computed on the node)**
* **Derived values:** dew point, feels like (wind chill / heat index), cloud base, compass wind direction, 3-h pressure tendency with a weather trend, 1-h temperature trend, rain last hour / 24 h / yesterday and the time of the last rain, sunshine duration today / yesterday (Bresser 7-in-1 light), frost / fog / sultry warnings — in JSON/MQTT, Home Assistant (warnings as binary sensors), status page and dashboard tiles. The decoder adds dew point, feels like, cloud base, compass text and warnings from the decoded values (payload unchanged).
* **Weather networks:** Windy (PWS API v2) and openSenseMap (senseBox, sensor-ID mapping); dew point, rain of the last hour and UV index to the networks that take them; wind chill / heat index to Weathercloud.
* **Firmware update check** (optional, daily): newer version on the status page, in JSON and Home Assistant.
* History stores the rain per bucket in 0.01 mm (was 0.1 mm).

**TFA / LaCrosse IT+ wireless sensors**
* *Wireless sensor type* (web settings, portal `rfproto`, parameter 50): Bresser or TFA / LaCrosse IT+ temperature/humidity sensors (17.241 and/or 9.579 kbit/s, alternating every 5 s with both; Bresser + IT+ alternating is selectable but not recommended). IDs `170000xx` / `090000xx`, `protocol` in `rfSensors`. New library `lib/TfaWeatherSensorReceiver` (own, MIT, same pattern as the Bresser fork). Decoder checked against a published frame; not yet tested with real sensors. WeatherHub / Mobile Alerts not supported yet.

**Hardware (PCB v2.0)**
* **J18 DC jack** 5.5 × 2.1 mm (optional THT, LCSC C381116) parallel to J3 for 12 V / 24 V plug-in supplies, centre positive, up to 24 V / 5 A; F7, D1 and R45 moved beside it, VIN paths 1.5 mm wide. Case: knock-out in the left wall. Gerber/BOM/CPL/THT list regenerated, DRC clean.

**Web settings**
* **Wi-Fi network on the web settings page:** name and password can be changed in normal operation. The new network is tested for 60 s without a restart and only stored if the node connects; otherwise it returns to the previous network and shows a notice. *Store without test* pre-provisions a network that is not in range yet.

**Robustness (review of the whole firmware)**
* **Wireless sensors:** freshness is judged **per value** (a station that keeps sending wind but loses its temperature part drops only the temperature after 5 min; `stale` in `rfSensors`, *(stale)* on the status page) — also for the Bresser 6-in-1, whose library flags were cumulative (fork change 8). Sensor places are freed after 5 min of silence and when the ID list changes; IT+ battery changes are re-learned. Rain after a reception gap is spread instead of spiking the rain rate; values stay stale across the 49-day `millis()` wrap.
* **LoRaWAN:** the session is saved after every uplink; the EU868 1 % duty cycle is enforced by RadioLib (a too-early uplink is deferred, not counted as a failure; safe across the `millis()` wrap); send paths are at most 2 s early instead of half a cycle (LoRaWAN no longer sends more often than set); downlink commands only on FPort 1; the binary and CayenneLPP encoders leave out non-finite values; exact 32-bit AUX totals in CayenneLPP; the decoder reports truncated or unknown payloads in `errors`.
* **Inputs:** the user button works again after low-power sleep (the wake-up left its interrupt level-triggered) and press/release events can't be lost; no double count of a pulse just before light sleep; any number of PCNT counter wraps; rain reset (`0x01`) no longer shortens per-uplink rain amounts; BME280 readings outside its range (−40…85 °C, 300…1100 hPa, 0…100 %) are dropped; VE.Direct `---` means unavailable; wind fields are left out when a window has no valid sample; wind 2 gust is a 3-s gust, its mean pulse-weighted.
* **Settings:** stored values are re-checked at boot (out-of-range values reset or clamped); heater full-power temperature ≤ switch-on temperature; time-zone changes are applied on the main task.
* **Web / Wi-Fi / MQTT:** Wi-Fi change keeps the previous network from the driver (a short disconnect could store the untested one), needs DHCP for another network and a gateway/DNS answer before it is kept; portal values with `'` are no longer cut off, secrets are not prefilled, the admin password protects `/update` and ArduinoOTA; settings posts from other sites are refused and missing fields keep their value; MQTT/HA IDs sanitised, full MAC for unnamed nodes; MQTT reconnect back-off up to 5 min with shorter timeouts; update-check tag validated and escaped, GitHub lists streamed; weather-network uploads after an outage restart their averaging window; rain before the first time sync counts as today; dashboard wind unit follows the device setting.
* **Derived values:** rain 1 h / 24 h never longer than the window; 1-h / 3-h trends only after enough history; version compare ignores `-dirty` and case.

**Status page and diagnostics**
* Status page: new **LoRaWAN** box (data rate/SF, channel, TX power, device address, frame counter, last downlink with RSSI/SNR, uplinks since the last downlink vs. the rejoin limit, rejoins since start) and in **Device** the CPU temperature, the cause of the last restart and the minimum free heap.
* `/api/data` and MQTT JSON: `cpuTemp`/`cpuTempUnit` are now always included (previously debug mode only), plus `resetReason`; Home Assistant discovery offers both (*CPU Temperature*, *Last Restart*) without debug mode.
* Status page: the wireless receiver's pause during a LoRaWAN uplink is shown as normal (*paused for a LoRaWAN uplink*) instead of as an error.

## 2.0.0-beta.1

Firmware binary: `universal-weather-node-2.0.0-beta.1.bin` (application image for OTA or USB with the existing compatible partition table). First firmware for the PCB v2.0 prototype order; still supports Rev 1.2 and 1.3 (select the revision manually on older boards). Beta: nothing has been tested on v2.0 hardware yet; a release candidate follows after prototype bring-up and a field test.

**Changes since 1.3.0-beta.2:**
* Heater output J12: 0.1 Hz time-proportional control (10 s cycle, 1 % steps) from an independent timer task instead of 100 Hz PWM; the cycle keeps running during blocking sensor/LoRa calls, duty changes keep the cycle phase, the portal/OTA still latches both outputs off. Fan PWM stays at 100 Hz.
* Dashboard: the rain tile and the rain amount chart show the total over the selected range (Σ 24 h / Σ 7 days, or the buffered span after a restart) instead of the last cycle's amount.
* UV input default divider scale 1.1 for JP10 1-2 (0–3.3 V), matching the changed v2.0 divider (R52 100k); 1.66534 for JP10 2-3 is unchanged. Existing saved settings are kept.
* PCB v2.0 fabrication data finished for prototypes: VIN + USB power with manual disconnect (JP8), fewer extended parts, separate THT list, preview-matched CPL (Q7 centroid), probe pads TP6/TP7 and a bottom S/N field.

**Validation:** PlatformIO build and all six host test files passed (firmware runtime regressions, payload/decoder round trips, VE.Direct, PCB v2.0 design/BOM/CPL checks). This does not replace physical hardware or LoRaWAN field testing.

## 1.3.0-beta.2

Firmware binary: `universal-weather-node-1.3.0-beta.2.bin` (application image for OTA or USB with the existing compatible partition table). Supports PCB Rev 1.2, 1.3 and 2.0; select **1.2** or **1.3** manually on older boards, since hardware auto-detection only identifies v2.0. If the installed partition table lacks `cfgdata`, perform a full USB flash with the current partition table rather than application-only OTA. Field testing on these boards remains outstanding.

**Reliability fixes:**
* Abort a stuck DS18B20 conversion after 1 s and retry next cycle instead of indefinitely blocking measurements and telemetry.
* Shut down and latch heater/fan outputs off before entering the configuration portal; restart to resume normal output control.
* Serialize complete REST/MQTT telemetry rather than truncating it to a fixed 1024-byte buffer.
* Initialize sensors and Wi-Fi before LoRa initialization/join; retry failed radio/join attempts no more often than every 60 s. A single join exchange remains synchronous. Ten send failures trigger a cleared-session rejoin instead of restarting the whole device.
* Apply web changes to `lowPowerEn` and `vanePowerSave` even when no restart-required setting changes.
* Include a standalone second wind sensor in both LoRa payload formats.
* Fail closed when configured battery/PV output limits cannot be evaluated because VE.Direct is disabled, invalid or stale.

**Validation:** PlatformIO build and all four host test files passed, including five real-module C++ regression programs. This does not replace physical hardware or LoRaWAN field testing.

**PCB documentation and exports:** the current v2.0 board includes 14 back-side operating-reference blocks / 100 lines at 0.8 mm or larger. Gerber/drill, BOM and CPL were refreshed on 2026-11-03; see [Custom PCB](docs/pcb.md#custom-pcb) and the [assembly checklist](pcb/v2.0/CHECKLIST.md) before ordering.

## 1.3.0-beta.1

Firmware binary: [`firmware/universal-weather-node-1.3.0-beta.1.bin`](firmware/) (OTA or USB). Untested on PCB v2.0 hardware so far; on Rev 1.2/1.3 boards it behaves like 1.2.0-beta.1 plus the payload fitting below.

**Second wind sensor** (`wind2Mode`, params 33/34, PCB v2.0): anemometer at AUX `PULSE`, optional vane at AUX `AIN`; LPP Ch 2/6/7, binary bits 28–30, JSON `wind2`. AUX pulses are now also counted in low-power mode.

**Low-power mode** (`lowPowerEn`, param 31): light sleep between sub-samples in LoRa-only operation, wind/rain pulses counted while sleeping, SX1262 asleep between uplinks; on PCB v2.0 the wind-vane supply is switched off between readings (`vanePowerSave`, param 32). PCB v2.0: switched vane supply (GPIO19, Q6), UV analog input (GPIO3), R8 populated and activated with jumper JP2, separate I²C pull-up headers JP1 (SDA) and JP11 (SCL), with one empty 2.54 mm grid row between them.

**Hardware v2.0 (new default, `pcb/v2.0/`, KiCad):** SMD redesign for JLCPCB, 100 × 100 mm, M3 holes 92 × 92 mm; protected two-pin VIN input 6–29.2 V (P-channel reverse-polarity switch Q7, bidirectional SMBJ30CA TVS) and 5 V buck (LMR36520). No external 5 V terminal input. Two-pin JP8 connects the buck to the shared 5 V rail; disconnect VIN and remove JP8 before connecting Heltec USB-C. Use one source at a time. Original Davis RJ11 jacks with their screw terminals below each (one TVS per line protects both); I²C, 1-Wire, AUX and UV screw terminals; J17 UV input (GPIO3) with a 3.3/5 V range jumper; wind-vane supply switched by GPIO19; heater (low side) and selectable 5 V/VIN fan (high side) outputs with tacho; isolated Victron VE.Direct; hardware revision ID on GPIO20, test pads and expansion header. See the current KiCad schematic and checklist under `pcb/v2.0/` and the refreshed production exports described above. The Fritzing design moved from `pcblayout/` to `pcb/v1.3/`.

**Firmware for PCB v2.0** (see [Inputs and Outputs](docs/pcb.md#inputs-and-outputs-pcb-v20)), every function off by default:
* Board detection through the revision ID on GPIO20; PCB revision `20` (manual override possible).
* AUX analog input (scalable for the 0–5 V divider) and AUX pulse counter with a total kept across restarts (downlink `0x06` / MQTT `resetAuxPulses` resets it).
* Heater and fan outputs: off / on / auto by temperature (1 K hysteresis), PWM power — the heater's auto mode scales its power with the temperature (default 10 % at 4 °C up to 100 % at −10 °C), fan auto optionally only with PV power; battery lockout from the Victron voltage.
* Fan tacho with rpm and stall detection.
* Victron VE.Direct reception (battery V/A, PV V/W, yield today, charge state, error, SOC).
* Settings in the portal, on the web settings page (live) and as parameters 15–30 (downlink `0x10`, MQTT); status page sections *Outputs* and *Victron VE.Direct*; MQTT JSON, Home Assistant discovery, CayenneLPP channels 3/5/10/11/20–22/30/31 and binary fields 20–27; decoder and tests updated.

**Payload:** the compact binary format (FPort 3) is now the default for new nodes. Both formats are fitted to the current data rate before every uplink (least important field groups are left out, see [Payload Formats](docs/lorawan.md#payload-formats)) — previously an oversized CayenneLPP payload at SF10–SF12 was rejected by the LoRaWAN stack, counted as a send failure and led to a restart after 10 of them.

**Renamed:** the project is now **universal-weather-node** (formerly lorawan-weather-node) — repository, documentation, PCB files and silkscreen, firmware binaries (`firmware/universal-weather-node-<version>.bin`), payload decoder and the Home Assistant device model. Device-side identifiers stay unchanged so existing installations keep working: Wi-Fi portal SSID `WeatherNode`, MQTT client ID / default topic prefix `weathernode-…`, OTA hostname `weather-node`.

**Docs:** BME280 RJ45 pinout corrected (SCL is pin 2, GND pins 1, 3, 4, 6 — as on the board silkscreen).

## 1.2.0-beta.1

**New:**
* Direct uploads to AWEKAS, Weather Underground, Weathercloud and Wetternetzwerk.pro over Wi-Fi (see [Weather Networks](docs/weather-networks.md)), with NTP time sync and a daily rain total kept in RTC RAM.
* `/status` reworked: status dot per connection (LoRaWAN, WiFi incl. RSSI, MQTT, NTP) and per weather network, rain today, auto-reload; same look as the dashboard.
* `/api/settings` now covers every setting except the WiFi network and calibration wizard; live vs. restart sections; secrets are write-only; Digest instead of Basic authentication.
* Dashboard: synchronized hover/touch crosshair with tooltips (time, all series, wind direction), sharp HiDPI rendering, gradient area fills.
* README restructured (getting started → usage → reference), weather network badges.

## 1.1.1

**Fixes:**
* BME280 is now hot-pluggable: it was only detected once at boot, so a sensor connected later was ignored until reset, and an unplugged one kept reporting its last values as present. While absent it is now re-probed every sub-sample and fully re-initialized when it answers again (also restoring the humidity config a power-cycled chip loses); a failed or NAN measurement marks it absent.
* BME280 cycle averages are divided by the number of valid BME280 readings instead of all sub-samples, so a sensor (un)plugged mid-cycle no longer skews the average.

## 1.1.0

**Payload changes — update `decoder.js` in ChirpStack together with this firmware** (the new decoder still decodes payloads from older firmware):
* Compact binary format **version 2**: in imperial mode rain is encoded ×1000 (0.001 in) and pressure ×100 (0.01 inHg) — previously a single 0.2 mm tip (0.008 in) was sent as 0 and pressure had ≈ 3.4 hPa resolution; rain since start is `u32` (previously wrapped above 6553.5 mm). Metric values are unchanged.
* CayenneLPP: imperial pressure is sent with 0.01 inHg resolution (decoder divides by 10 when the imperial bit is set); debug channels Ch203 (free heap) and Ch204 (uptime, 0.1 h) are now *Generic Sensor* (previously saturated at 327).
* All values are rounded instead of truncated and clamped instead of wrapped; the decoder no longer rounds rain to 0.1.

**Fixes:**
* Wind-direction calibration was lost when the portal closed after *Save Calibration* — the portal wrote its pre-calibration state back.
* DS18B20 probes were never detected on PCB Rev 1.3: the bus was searched once at boot while its supply was still switched off. It is now searched every cycle after power-up, which also makes the probes hot-pluggable as documented.
* Live web/REST rain values (`rain`, `rainRate`) were overwritten by every 3 s sub-sample (mostly 0, or 240 mm/h for a single tip); they now show the last completed cycle.
* `rainMMSinceStart` did not survive restarts as documented (`RTC_DATA_ATTR` is re-initialized on every non-deep-sleep boot); it now survives restarts and watchdog resets and only resets on power loss or downlink `0x01`.
* Dashboard history ages broke after 49.7 days of uptime (`millis()` wrap); it now uses a 64-bit uptime. Same for the debug uptime and the display timeout.
* A short button press showed stale display content; the display is now redrawn, and the boot screen shows a first real reading.
* PCNT counter wrap (every 32767 pulses) produced a negative delta: one rejected wind sample per wrap, and negative rain after ≈ 6553 mm.
* Heap leak on every failed join attempt (a new `LoRaWANNode` was allocated per retry).
* Possible race in `webApiStop()` that could restart the web server right before the config portal took port 80.
* Input validation: wind-direction offset limited to ±180° in the portal (out-of-range NVS values no longer produce 65xxx°); web settings and MQTT values outside the int16 range are rejected instead of wrapping (`65836` → `300`), and invalid web settings are reported instead of silently ignored.
* Default MQTT port is 1883, matching the default "no TLS" mode (was 8883).

**Other:** `ParamId` enum instead of magic numbers (`applyDownlinkParam()` renamed to `applyParam()`); dashboard/log HTML moved from `web_api.cpp` into `include/`; `partition_repair` renamed to `partition_check` (it only detects); compact binary encoder split out as host-testable C++ with new decoder and round-trip tests; generated headers are no longer tracked and only release builds are copied to `firmware/`; README: build & flash, tests, LoRaWAN session & join, corrected payload sizes and data-rate limits, RC filter values (incl. wind-direction filter C11 = 1 µF), rain accumulator and DS18B20 behavior.
