# Installation and First Setup

How to put the firmware on a new Heltec board from the browser, set the node up with the setup wizard and update it later over Wi-Fi.

A community guide with screenshots: [Universal Weather Node in the foshk wiki](https://foshk-wiki.eu/doku.php?id=dataloggers#the_universal_weather_node) (by Gyvate).

[← back to README](../README.md)

## Installing the Firmware (browser, no software)

The firmware is installed **once over USB, directly from the web browser** — no PlatformIO, no Python, no drivers on most computers. After that, updates go over Wi-Fi ([OTA](#firmware-update-ota)).

> **Heltec WiFi LoRa 32 V4 only** (ESP32-S3R2, 16 MB flash, 2 MB PSRAM). On any other board (or a V4-R8) this firmware stops with a message on the display. The RF front end (V4.2 GC1109 / V4.3 KCT8103L) is switched automatically, and the radio's TX power is reduced by the amplifier gain so the radiated power stays at the LoRaWAN regional limit (EU868: 16 dBm). The V4 runs [without PCB](minimal-build.md) or on the custom PCB [V4 Full or V4 Light](pcb.md#which-board) (detected by the revision ID on GPIO15). The serial log goes over the native USB. **Running 3.x on a V4?** See [Upgrading from 3.x to 4.x](#upgrading-from-3x-to-4x). The Heltec V3 and the old PCBs are legacy: firmware line 3.x on the [branch `3.x`](https://github.com/franzenhof/universal-weather-node/tree/3.x), bug fixes only.

**Two files per release in [`firmware/`](../firmware/) — pick the right one:**

| File | Contains | Use it for | How |
|------|----------|------------|-----|
| `universal-weather-node-<version>-factory.bin` | bootloader + partition table (with `cfgdata`) + firmware, one complete image | **first installation** of a new board, or repairing a board that no longer starts | over **USB**, in the browser (steps below) or esptool at address **`0x0`** |
| `universal-weather-node-<version>.bin` | the firmware (application) only | **updates** of a node that already runs this firmware | over **Wi-Fi** ([OTA](#firmware-update-ota), *Settings → System → Firmware update*), or USB at address `0x10000` |

> **Which file for OTA?** A node running 4.x accepts **both** files: of a `-factory` file only the firmware part is written (bootloader and partition table can't be changed over OTA; if the file's partition table differs from the node's, the upload is refused — flash it over USB then). When in doubt, take the file without `-factory`.

**You need:** a computer with **Chrome or Edge** (desktop; Firefox only with a WebSerial add-on — reported working by a user, not tested by us; Safari can't talk to USB devices), a **USB-C data cable** (some cables only charge — if no device shows up, try another one), the Heltec WiFi LoRa 32 V4 with its **868 MHz antenna connected** (never power the board without the antenna).

> **The right antenna socket:** the V4 has **two** u.FL sockets that look the same. The **LoRa** socket (868 / 915 MHz) sits at the short end **opposite the USB-C port**; the other one is for 2.4 GHz Wi-Fi / Bluetooth (on the board with display Wi-Fi uses the antenna in the display holder). On the wrong socket the node still receives sensors right next to it, but weakly (around −90 to −100 dBm) and hardly any further away — the most common cause of poor reception (forum, December 2026).

1. **Download the firmware.** In [`firmware/`](../firmware/) click the newest **`universal-weather-node-<version>-factory.bin`** and then the **download button** (*Download raw file*), or take the file from the release's *Assets*. Use the **`-factory`** file (see the table above).
   - **Check the file:** a `-factory.bin` is about 4 MB (4.1.17: 3.9 MB). A file of a few hundred KB, or one that opens as text, is the GitHub **web page** that some browsers (often Firefox with "Save link as …") save instead of the firmware — download it again with *Download raw file* or from the release assets.
2. **Connect the board.** Plug the Heltec into the computer with the USB-C cable. On a V4 Full PCB: disconnect the external power and remove JP8 first.
3. **Open the flasher.** In Chrome or Edge go to **[web.esphome.io](https://web.esphome.io)** (ESPHome's web flasher — it works for any ESP32 firmware, ESPHome itself is not needed).
4. Click **CONNECT** and choose the serial port of the board in the browser's list — the V4 has no USB-serial chip, it shows up with the ESP32-S3's own USB, e.g. *USB JTAG/serial debug unit*, *cu.usbmodem…* (macOS) or *COM3* (Windows) — then *Connect*.
   - **No port in the list?** Try another cable (a data cable, not a charge-only one) or USB port; no driver is needed.
5. Click **INSTALL**, choose the downloaded **`…-factory.bin`** and confirm with **INSTALL**. Wait until *Installation complete* (about 1 minute). Don't unplug the board meanwhile. *What you should see:* a progress bar in the flasher, then *Installation complete*.
   - **Another firmware ran on the board before** (e.g. Meshtastic)? Tick **Erase device** when asked, so no data of the old firmware is left in the flash.
   - **Fails to connect / "failed to enter bootloader"?** Put the board into download mode by hand: hold the **PRG** button, press and release **RST**, release **PRG** — then click *INSTALL* again.
6. Press **RST** on the board (or unplug and plug in again). The node opens its own **setup access point** and the display shows a Wi-Fi QR code — continue with [Setup Access Point](#setup-access-point): scan the QR code with your phone. *What you should see:* the display lights up with a Wi-Fi QR code and the name `WeatherNode-XXXX`.

**Good to know**
- **Chrome or Edge on a desktop computer** is needed for flashing in the browser (Web Serial). Firefox has no Web Serial of its own; with a WebSerial add-on it worked for a user (not tested by us). Safari and phones cannot do it.
- **The first Wi-Fi connection can take up to a minute** after the setup saved the network (the router's DHCP has to hand out an address); the display shows the IP address once it is connected.
- **Reopen the setup access point at any time:** hold the **PRG** button for **3 s** (the display shows the Wi-Fi QR code again), then join `WeatherNode-XXXX` again. On a node that is set up, the phone's sign-in window opens the network settings: log in with the admin password (a form, as the sign-in window shows no login dialog), tap the network in the list, enter its password, save. While the setup access point is open, the node does not try its old network (each attempt would take the access point off its channel for a few seconds); after 10 minutes without use it closes and the node tries again. To close it at once: hold **PRG** for 3 s again, or *Close setup access point* on the status page or under *Settings → System*.
- Our own partition layout (with the `cfgdata` settings partition) is part of the `-factory` file, so nothing has to be set up by hand. Settings stored by an earlier installation of 4.x are kept — except the **Wi-Fi network**: the `-factory` image also overwrites the area where the Wi-Fi driver stores it, so hold the **PRG** button for 3 s (the setup access point does not open by itself, the settings are still there), open the web interface and choose the network again. (*Erase device* in the flasher erases everything.)
- **Alternative flasher:** Espressif's [esptool-js](https://espressif.github.io/esptool-js/) (also in Chrome/Edge): *Connect*, then *Flash Address* **`0x0`**, choose the `-factory` file, *Program*. The old desktop *ESPHome-Flasher* program is no longer maintained — use the web flasher instead.
- **Updating later:** use [OTA](#firmware-update-ota) — with the normal `universal-weather-node-<version>.bin` (always safe) or with the `-factory` file. The `-factory` file over USB also works and keeps the settings, except the Wi-Fi network (choose it again: PRG 3 s opens the [setup access point](#setup-access-point)).
- **A browser/USB flasher always needs the `-factory` file.** web.esphome.io and esptool-js write the chosen file as a complete image at address `0x0`, so an update over USB must use `-factory` too. The normal `.bin` (without `-factory`) is an **application-only** image for the node's own [OTA update page](#firmware-update-ota) — flashing it at `0x0` with a browser flasher lands at the wrong offset and the board no longer starts (blinking display). The fix is simply to re-flash the `-factory` file; to update *without* a cable, use the OTA page instead.

No Wi-Fi where the node stands (e.g. a model airfield)? After the first setup it can open a Wi-Fi network of its own for the dashboard: [At the Airfield](airfield.md).

## Upgrading from 3.x to 4.x

A V4 that runs the old firmware **3.x** changes to **4.x** with **one USB installation** (the partition table changed; there is no update over Wi-Fi for this step). Plan about 15 minutes; the node is off the air meanwhile.

1. **Back up the settings in the old firmware:** *Settings → System → Backup and restore → Download settings* ([details](settings.md#backup-and-restore)). Without **include passwords and keys** the file holds no secrets, except the addresses of network sensors (a URL can carry a token) (you enter Wi-Fi, admin, MQTT, weather-network and alarm secrets and the LoRaWAN AppKey again); with the box ticked it holds them in plain text — keep it private.
2. **Flash the 4.x `-factory.bin` over USB** as in [Installing the Firmware](#installing-the-firmware-browser-no-software). This erases the node's settings and the stored Wi-Fi.
3. **Join the setup access point** (`WeatherNode-XXXX`, [Setup Access Point](#setup-access-point)) and go through the [setup wizard](#setup-wizard); step 3 takes your Wi-Fi.
4. **Restore the backup:** *Settings → System → Backup and restore → Restore settings from a file*. Invalid values are listed and keep their old value.
5. **BME280 without PCB:** 4.x expects it on **GPIO47/48** ([wiring](minimal-build.md)); on the old pins 41/42 it keeps working until you switch on a GNSS module.
6. **Mark your wireless sensors ★ again** and check the value sources (*Settings → Reception*, *Sensors*, *Values*; see [Custom ID, name, re-bind](wireless-sensors.md#mine-received-hidden)).

**What is not carried over:** settings 4.x does not know (`board`, `pcbver`, I/O fields without a V4 Full PCB) are dropped; the LoRaWAN session (the node joins again); the chart history, rain statistics and records; the ★ list and everything that referred to a wireless sensor by its radio ID (start empty, set up again on [logical sensors](wireless-sensors.md#mine-received-hidden)); the wind-direction calibration table ([wizard](settings.md#wind-direction-calibration)). Outputs name wireless sensors by their custom ID (MQTT `<prefix>/rf/<custom ID>`, Loxone `<custom ID>_temp` instead of `rfN_temp` — rename the inputs once); Home Assistant gets new devices for the ★ sensors.

**Why not over the air?** The 3.x partition table has two 3.2 MB application slots; 4.x needs two 6 MB slots and a `history` partition, and over the air only the application can be written. The update check of 3.x never offers 4.x, and its upload page refuses a 4.x file.

## Setup Access Point

**First start:** a new node (or one after *Erase everything* / a factory reset) opens a **setup access point** by itself. It stays open until something was saved — no time limit (read this guide, walk out to the node, take your time). Once something was saved it closes after **10 minutes without a request**.

1. The display shows a **Wi-Fi QR code**, the network name `WeatherNode-XXXX` (XXXX = the last four hex digits of the node's MAC address) (an **open network**, no password — a node without a display can be set up too) and the address **192.168.4.1**.
2. **Scan the QR code** with your phone's camera: the phone joins the network. Without a QR scanner choose `WeatherNode-XXXX` in the Wi-Fi list.
3. The phone usually opens the page by itself (captive portal). If not, open **http://192.168.4.1** in the browser.
4. The [setup wizard](#setup-wizard) starts. Step 3 (*Network*) connects the node to your Wi-Fi.

*What you should see:* the phone reports that it joined `WeatherNode-XXXX` (perhaps with the note *no internet*), then the wizard page opens with step 1, *Language*; the display shows the number of phones joined (e.g. `1 / 8`).

**Opening it again later:** on a node without Wi-Fi (LoRaWAN only), or one that is not reachable in your network:

| How | |
|-----|---|
| **Button** | Hold the user button (**PRG**) for **at least 3 seconds** during operation |
| **LoRaWAN downlink** | Send byte `0x03` (takes effect after the current send cycle) |
| **MQTT** | Command `{"cmd":"setupAp"}` (the old name `portal` still works), see [MQTT commands](mqtt-home-assistant.md#mqtt-topics) |

The display shows the QR code of the setup access point again; scan it, and the normal web interface with **all settings** opens. If the node's own access point is set to *always* (see [At the Airfield](airfield.md)), PRG shows the QR code of **that** network instead.

> Don't hold the button while powering on or resetting — that starts the ESP32 bootloader instead of the firmware.

- **Joining your Wi-Fi** is tested for up to 60 s. If it fails, the node stays as it was and the wizard says so.
- The setup access point is also the way back if you switched Wi-Fi off: see [switching Wi-Fi or the web interface off](settings.md#switching-wi-fi-or-the-web-interface-off).
- **Language:** the *Language* setting is for the web pages.

## Setup Wizard

After the first start (and after a [reset](settings.md#reset)) the **setup wizard** (`/setup`) opens by itself when you join the [setup access point](#setup-access-point); later the first visit of the dashboard opens it — in the browser's language. It opens once per browser session and start: after any restart (a reset, *Erase everything*) it comes again until it is finished or closed with *Later*. The browser remembers it in the session cookie `wnSetup` (an ID of the start, nothing else). The web pages use only such technically needed cookies (`wnSetup`, `wnDev` / `wnLang` for the language); they stay between your browser and the node, no tracking, so there is no cookie banner. It never locks you out: every step has **Skip**, **Back** and **Later** (closes the wizard for good), and nothing in it is required.

| Step | What you do |
|------|-------------|
| 1 Language | The node's language (prefilled from the browser; the page's own per-browser language menu is hidden inside the wizard) |
| 2 Admin password | Strongly recommended — the setup access point is an open network, so this comes first; see below. The browser that sets it finishes the wizard without logging in |
| 3 Network | How the node is connected: **join an existing Wi-Fi** (the button *Search networks* lists the networks in reach; pick one and type its password), **own access point** (mode *always*, with its own network name and password, see [At the Airfield](airfield.md)) or **no Wi-Fi** (LoRaWAN only). With a Wi-Fi chosen the node moves there and the setup access point closes; the display then shows a QR code of the node's new address (and the address as text): phone back into your Wi-Fi, scan it — or type the address, `<name>.local`, or the IP from your router — log in with the admin password, and the wizard goes on with step 4. From here the node already runs; the rest can also be done later in *Settings*. If it cannot join within 60 s, nothing is stored and the setup access point stays |
| 4 Location | Station name (also its network name `<name>.local`), **altitude** (needed for the sea-level pressure), latitude / longitude (optional, *Use my position* only where the browser allows it — on plain `http://` usually not, then type it in) and the time zone (a list of common zones, pre-selected from the browser; *Other* takes a POSIX string; the summary shows the zone's name). **No altitude is set on a new node:** until you enter one the node shows the station pressure but no sea-level pressure (the dashboard and the summary say *enter the altitude*). From here on everything is optional: **Later** ends the wizard, and Settings has all of it |
| 5 Units | Metric / imperial, wind in m/s, km/h or mph |
| 6 Your weather station | First the **region** of your wireless sensors: Europe (868 MHz), USA / Canada (915 MHz) or Australia (921 MHz, Davis only) — the sensor search listens in that band. Then the node lists the wireless sensors it hears (refreshes every 10 s; while *Auto* still searches it says so). Strongest signal first (the most likely yours), each with its type in plain words (*TFA / LaCrosse IT+*, *Bresser 5/6/7-in-1*, *Fine Offset / Ecowitt / Froggit*) and the signal as *good* / *weak* next to the dBm. One toggle per row: **★ Mine** (fixed numbers, a Home Assistant device each; filled while it is yours) or **✕ Not mine** (hides a neighbour's sensor) — or the secondary button *I have no wireless sensors* switches reception off |
| 7 What is connected? | Read-only, saves nothing (refreshes every 5 s): the detected board (*V4 Full*, *V4 Light* or none = wireless station) with the live wind speed / direction and rain of its inputs (only on a board, only while the input is on), the DS18B20 probes (also *found · read error* when a probe answers with a bad checksum) and the I²C chips (BME280 …) with their values. Without a board it names the Heltec's own pins for probes and chips; with nothing connected it says so — fine for a pure wireless station |
| 8 Summary | What was set, links to dashboard, status and settings, **Finish**, and **Next steps**: links to *Settings → Outputs* for MQTT / Home Assistant, weather networks, Loxone and [WeeWX](weewx.md); with a Wi-Fi joined, the node's address in your network (IP and `<name>.local`) |

Outputs are **not** part of the wizard: they need accounts or keys, so you set them up later in *Settings → Outputs*.

*What you should see:* after step 3 the display shows a QR code of the node's address in your network; after **Finish** the node restarts if a setting needs it, and the dashboard shows the first values after one measurement cycle (30 s by default).

Every step is saved through the normal settings handler (same checks as the settings page; invalid values are shown on the same step). Settings that need a restart (station name, MQTT …) are saved at once but applied by **one restart at *Finish***.

**Security:** while **no admin password is set and the wizard is not finished**, the wizard — and the settings it posts — works **without a login**, so a new node can be set up from any device in your network (as the open setup access point does). Against pages of other web sites reaching it through a name of their own (DNS rebinding), the open wizard answers only requests addressed to the node's **IP address** or its **own host name** (`<name>.local`, with or without a domain): open it by the address on the display or `http://<name>.local`. Step 1 warns about this; step 2 sets the password. Once a password is set the browser asks for it (user `admin`) — except the browser that set it in the wizard, which finishes the wizard without a login; once the wizard is finished or closed, a node without a password keeps the settings page locked as before. **Password forgotten to set?** Unplug the node for a moment and plug it in again: for **15 minutes** after this power-on, the password step `/setup?step=2` opens without a login (only that step; a restart by software or a crash does not open it). Or open the [setup access point](#setup-access-point) with PRG (3 s) and set the password in the wizard. Start the wizard again any time under **Settings → System → Setup wizard** (parameter 58 = 0 offers it again on the next dashboard visit).

## Firmware Update (OTA)

### In the web interface

**No way back from 4.1 to 4.0.x.** The first start of 4.1 converts the 4.0.x settings, records and counters and then removes the old keys; 4.0.x cannot read the new layout. Flashing 4.0.x again is not supported. Make a [settings backup](settings.md#backup-and-restore) and a [history backup](settings.md#history-backup) before the update if you want to be able to start over.

**Before every update, download the settings and the history** (*Settings → System → Backup and restore* and *History backup*): an update normally keeps everything, but a failed one, a power cut during it or a USB installation of the `-factory.bin` can lose it. To set up a second node from a backup see [Moving to a new node](settings.md#moving-to-a-new-node).

With a **web settings admin password** set: **Settings → System → Firmware update**, choose **`universal-weather-node-<version>.bin`** from [`firmware/`](../firmware/) (the `-factory.bin` works too; only its firmware part is written) and click **Upload and install**. A progress bar shows the upload; the node checks the file while it streams it into the inactive OTA partition, verifies it and restarts (about 20 s; rain statistics, records and all settings are kept). The page then opens the status page — check the firmware version there. Files that are not an ESP32 application image, a factory file with a different partition table or too little free memory are refused before anything is written; the running firmware stays active. The node also refuses an application image of another project and the **3.x firmware** (built for the Heltec V3 / V4 with ESP-IDF 4: its settings and partition table do not fit this node) with a plain message; older 4.x files are accepted. **If the new firmware does not start:** a freshly installed image counts as *new* until it has run for 60 s and finished its first measurement cycle; if it is restarted before that, the bootloader starts the previous firmware again and the status page says *Update to x.y.z was restarted in its first minute*, with the cause under *Last restart* (a crash, a power cut or a USB reset - opening a serial monitor resets the board; then just install again). While the upload runs, HTTPS requests (weather networks, notifications, update check), custom uploads and LoRaWAN uplinks wait. Without JavaScript the form is posted normally and the node answers with a result page.

The **status page** shows a newer version found by the update check on top, with its release notes and a link to this section.

**Install now** (no download to the computer): with the update check on its default GitHub releases URL, the section shows *Available: &lt;version&gt; · Release notes* and an **Install now** button. After a confirmation the node fetches the release record from `api.github.com` over TLS verified against GitHub's root certificates (it names the file `universal-weather-node-<version>.bin`, its size and SHA-256), downloads the file from the release and writes it through the same checks as an upload. The new firmware becomes the boot one only if size and SHA-256 match; on any error (no connection, a release without a SHA-256, a wrong file) the running firmware stays and the page shows the reason. Progress shows on the page; the node then restarts like after an upload. API: `POST /api/ota/github` (`v` = the offered version), progress `GET /api/ota/github`.

The button **Check for updates now** is always there: it asks the update URL once, only when you click (also with the daily check off, which never contacts the server by itself), and then offers **Install now** if a newer version exists. API: `POST /api/ota/check`, result `GET /api/ota/check`.

**Test versions (beta):** before a release, test versions named `x.y.z-beta.N` may come out as GitHub *pre-releases*, for testers. The update check offers them only with **Offer test versions** on (*Settings → System → Firmware update check*, off by default); otherwise it skips every pre-release and every version with a suffix like `-beta.1`. The status page and this section call an offered one *test version*; **Install now** works the same. A test version sorts below its release (`4.2.4-beta.2` < `4.2.4`), so a node on a test version gets the release normally once it is out — switch the option off again to get only releases from then on. Changing the option checks again at once when the daily check is on.

Without an admin password the web interface refuses the upload (set one under *Settings → System*). The request is protected like the other settings changes (Digest login, same-origin check). API: `POST /api/ota` ([OpenAPI](api/openapi.yaml)).

> **Behind a reverse proxy** (e.g. for HTTPS) the upload goes through the proxy like any other request — the page uses relative URLs. Allow request bodies of at least **~5 MB** (a firmware file is about 3.8 MB, a `-factory` file about 3.9 MB; nginx' default `client_max_body_size` is 1 MB, e.g. `client_max_body_size 8m;`) and a generous timeout, or upload directly over the node's local address.

### Only through the web interface

The firmware is uploaded only through the web interface (*Settings → System → Firmware update*, or **Install now**). There is no separate upload page on the setup access point and no network upload from PlatformIO any more. If the node is not in your network, open the [setup access point](#setup-access-point) with PRG (3 s) and use the web interface there; for a first installation or a repair use [USB flashing](#installing-the-firmware-browser-no-software).

OTA requires an existing compatible partition table with `cfgdata`; it cannot prepare a new board or repair an older table. Use [USB flashing](development.md#build--flash) in that case. Heater/fan outputs resume according to saved settings after the restart.

## Building from Source

To build and flash with PlatformIO instead (bootloader, partition table and app over USB, or esptool by hand), see [Build & Flash](development.md#build--flash). Where settings live and what each one does: [Configuration](settings.md).
