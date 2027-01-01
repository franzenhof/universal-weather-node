# WeeWX driver for the Universal Weather Node

A [WeeWX](https://weewx.com) 5 driver for the Universal Weather Node (firmware 4.x). It takes the node's live values and its own archive records. If WeeWX, the network or the node was down for a while, WeeWX fills the gap from the node's archive at the next start or reconnect.

Python standard library only, no extra packages. The driver is MIT licensed.

## Prerequisites

- WeeWX 5.x (Python 3.7 or newer).
- A node with the **WeeWX output** switched on (*Settings > Outputs > WeeWX*): choose the archive interval (1, 5, 10 or 15 min) and the fields. "Keep across restarts" keeps the archive on flash, so a node restart does not lose it.
- The node must be reachable from the WeeWX host (same network). The node is not meant for the public internet.

## Install

1. The ready ZIP is in this folder: [`weewx-uwn-1.1.0.zip`](weewx-uwn-1.1.0.zip) (also attached to the GitHub releases; up to driver 1.0.1 named `uwn-<version>.zip`). `python3 tools/weewx/build_zip.py` builds it again from the files here.
2. Download it, install it and set it as the driver (WeeWX before 5.7 cannot install from a GitHub URL directly, it needs the downloaded file; `curl -L -o` works as well as `wget -O`):

```
wget -O /tmp/weewx-uwn-1.1.0.zip https://github.com/franzenhof/universal-weather-node/raw/main/tools/weewx/weewx-uwn-1.1.0.zip
weectl extension install /tmp/weewx-uwn-1.1.0.zip
weectl station reconfigure --driver=user.uwn
```

3. Edit `weewx.conf`: the install adds a `[UWN]` section with every key, its default and a comment; set `host` (name or IP of the node), the rest only if needed. An existing `[UWN]` section is kept, missing keys are added. Make WeeWX take the node's archive records (the default in a new `weewx.conf`):

```
[StdArchive]
    record_generation = hardware
```

4. Restart WeeWX.

Test the node without WeeWX (no WeeWX needed, only Python 3):

```
python3 bin/user/uwn.py --host 192.168.1.50 [--port 80] [--https [--insecure]] [--since <unix time>] [--records-only]
```

It prints `/api/weewx`, a few record pages and then the live events.

## Settings (`[UWN]`)

| Key | Default | |
|---|---|---|
| `host` | | node name or IP |
| `port` | 80 (443 with `https = True`) | web port |
| `https` | False | use HTTPS |
| `verify_tls` | True | False accepts the node's self-signed certificate (the connection stays encrypted, the node is not verified) |
| `timeout` | 45 | seconds without data before reconnecting (the node pings every 20 s) |
| `max_backoff` | 60 | longest wait between reconnects in seconds |
| `archive_wait` | 20 | at the end of an archive period: seconds to wait for the node's record of that period (it follows the loop packet that ends the period by about a second) |
| `page_limit` | 500 | records per request when reading `/api/weewx/records` (the node allows at most 500) |

## How it works

- With `record_generation = hardware` WeeWX stores the node's archive records; it does not build them from loop packets. The archive interval is the one set on the node (WeeWX reads it at start; after a change on the node restart WeeWX).
- Loop packets come from the live stream. `rain` and `lightning_strike_count` in a loop packet are the increase since the previous packet.
- At start (`genStartupRecords`) and after every dropped connection the driver reads the missing records from the node, oldest first, and skips what WeeWX already has: no duplicates.
- Only one live client can connect to a node at a time: a new connection replaces the old one (after a network cut the old one is usually dead but still open). Only a client over the other protocol (HTTP vs HTTPS) gets "busy", and the driver retries. If the WeeWX output is off on the node, the driver says so in the log and retries every minute.

## Units

All values are METRICWX (`usUnits` 17): degC, %, hPa, m/s, mm, mm/h, W/m2, km. **`soilMoist1-4` and `leafWet1-2` are percent**, not centibar / leaf wetness count: the driver marks these columns as `group_percent` and does not convert. A column the node has no value for is absent, never 0.

## Free columns (node firmware 4.2.6 and later)

Under *Settings > Outputs > WeeWX > Field mapping > Free columns* the node sends any of its values under a column name you choose (e.g. `co2`, `pm10_0`, `extraTemp4`, or a name of your own). `/api/weewx` lists them with `"free": true` and the WeeWX unit of the value. The driver (1.1.0 and later) gives a column WeeWX does not know the unit group of that unit (e.g. `degree_C` = `group_temperature`, `meter` = `group_altitude`); a column WeeWX knows keeps its group. Values without a fitting WeeWX group (kWh, kPa, g/m3, plain numbers) go in as they are.

WeeWX only stores a column that is in its database. Add a new one once, with WeeWX stopped:

```
weectl database add-column co2
```

The driver names the free columns in the log at start, as a reminder.

## Uninstall

```
weectl extension uninstall uwn
```

and set another driver (`weectl station reconfigure --driver=...`).
