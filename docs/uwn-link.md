# UWN-Link — LoRa from a far node to your home node

[← back to README](../README.md)

A node far away, with no Wi-Fi and no LoRaWAN coverage, sends its measurements over plain LoRa to another Universal Weather Node at home. The home node takes them as a [network sensor](network-sensors.md): names, history, Home Assistant, virtual sensors — like any other sensor. No server, no account, no port forwarding.

## Why not LoRaWAN / TTN?

LoRaWAN needs a gateway and a network server. The node's radio chip hears one channel and one spreading factor at a time, while LoRaWAN devices hop over several channels, so a LoRaWAN server inside the node would be large and fragile. If you want LoRaWAN, use an own gateway with ChirpStack or [TTN](network-sensors.md#the-things-network-ttn) — both stay supported. UWN-Link is the simple alternative for far nodes and one home node: up to **four far nodes** per home node (see below). Both outputs can be on at the same time (LoRaWAN and UWN-Link are independent).

## Band, power, legal limits

- Frequency 869.525 MHz, LoRa, 125 kHz, coding rate 4/5, private sync word, CRC on. Only the spreading factor (SF7–SF12, default SF10) is a setting; it must be the same on both nodes.
- This is the ETSI band 869.4–869.65 MHz: **10 % duty cycle** (360 s an hour) and up to **500 mW ERP (27 dBm)**. The node keeps an airtime ledger of its own for this band; a packet that would exceed the 360 s is skipped and counted (status page, `/api/info` `uwnLink.send.skipped`).
- The TX power setting is the radiated power at the antenna connector (default 14 dBm). The board clamps it to what its front end can do (the settings page shows the maximum of your board). The legal limit of 27 dBm ERP includes the antenna gain: with a gain antenna set the power lower. Staying within the law is your job.
- Check the rules of your country outside the EU.

## Set-up

**Far node** (Settings → LoRaWAN, section *UWN-Link send*):

1. Make a key: `openssl rand -hex 16` gives 32 hex digits. Keep it secret.
2. Switch the output on, enter the key, choose the spreading factor and the interval (30–1200 s, default 300 s). The page shows the airtime of a packet and its share of the 10 %.
3. Save. The *Link ID* shown on the page (8 hex digits) belongs to this node.

The payload is the binary payload of LoRaWAN FPort 3, with the same field selection as the LoRaWAN uplink (including your custom fields). Wind and rain are summed since the last UWN-Link packet.

**Home node** (Settings → Reception → Network sensors):

1. Add a network sensor of type *UWN-Link (LoRa)*.
2. Enter the same key and the same spreading factor. The link ID of the far node may be left empty: the first sender with the right key is taken and kept. Enter it to accept only that sender.
3. Save. The status page shows *searching* until the first packet arrives, then *interval learned*, the RSSI / SNR and the counter.

The values appear like a TTN sensor's: the decoder's field names (`bme280_temperature_c`, `wind_speed_avg`, `custom1` …), usable in formulas, history, outputs and virtual sensors.

## Several far nodes

Every network-sensor slot (there are four) may be a UWN-Link: one far node per slot, so up to **four far nodes** reach one home node. Each slot has its own link ID, key, counter and receive window, its own values (name, history, Home Assistant ...) and its own *Accept the next counter* button. The link ID in the frame header selects the slot; only that slot's key is tried. Rules:

- **One spreading factor.** The radio has one setting, so all link slots must use the same SF; the settings page refuses to save different ones.
- **Link IDs are unique.** Two slots with the same ID are refused. A slot with an empty ID takes the first unknown sender with its key; if exactly one slot is waiting, it takes it. With two or more empty slots nobody takes an unknown sender, so give all slots but one their ID (shown on the far node). A frame whose ID no slot knows is counted as *other link ID* (the same count on every slot).
- **Collisions.** Two far nodes that send at the same moment destroy each other's packets. The far node therefore shifts its send raster by a fixed part of the interval, derived from its link ID: (ID mod 16) / 16 x interval. Senders with the same interval spread over 16 positions automatically; choosing *different* intervals (or intervals that are no multiples of each other) helps further. Check *lost* on the status page of each slot: a regular loss on one slot points to a collision. The offset delays the first packet after a start by up to 15/16 of the interval.
- **Airtime.** The 10 % duty cycle is per transmitter; the home node only receives.

Each slot has its own learned interval and window; the predicted windows of all locked slots are windows of the link in the radio plan, and the free listening covers all slots.

## How the home node listens

**In short:** the home node learns when the far node sends and is ready at that moment; the rest of the time it listens for the link anyway, and your FSK wireless sensors keep their turns. You don't have to set anything.

In more detail - the radio is shared with the FSK wireless sensors, and the sensors are predicted too:

1. **A known sensor's predicted packet comes first** (the radio plan shows it as the sensor's receive time). Because every sensor is predicted, a home node that only has Ecowitt / Fine Offset / Bresser sensors works fine: their packets are not lost to the link.
2. **The link's own predicted window** opens around the time the next packet is due and is taken even if a sensor's packet is due.
3. **All the rest of the time the radio listens to the link** - also before the first packet, so the search for the far node is fast (most of its packets are heard right away) and a delayed packet is still caught outside its window.
4. **An FSK slot, normally one tenth of the time**, keeps the FSK receiver's search going: one full rotation of the enabled FSK phases (5-39 s, depending on the sensor families) every ten times its length, so new or lost FSK sensors are still found - just slower than without a link (a new sensor needs a few packets more). The share is a fixed rule, not a setting, and it rises when sensors have to be found again:
   - **After the start** (and after the receive settings changed) the FSK search has priority for at most 5 minutes, until every sensor expected (the ★ sensors, else those seen in the last 24 h) has its learned interval again. The link has only its predicted windows meanwhile; if it has never been locked since the start it still searches for half of the time.
   - **Afterwards**, while a sensor seen in the last hour has no learned interval (it was lost and not found again), the FSK search gets 30 % of the free time until it is locked again.
   - Otherwise 10 %.
   The status line shows the current share ("FSK search 30 % of free time").

With wireless reception switched off the node listens for the link all the time. Not in Davis mode. The status page shows the share of the radio time of the last 10 minutes (link vs. sensors).

## Details: timing and counter

**The window adapts.** The frame counter is the sender's slot index (it also advances for a skipped slot), so the receiver knows exactly how many packets it missed and when every counter was due. It keeps an anchor (time and counter of a received packet), measures each packet's lateness against the expected time of its counter, and learns the interval as time / counter difference over the anchor (the longer apart, the more precise). The window starts at +/-1.2 s around the predicted time. A predicted packet that does not come widens it by one second; a packet that comes in the outer 20 % of the window or outside it widens it by what is needed (in steps of 0.25 s); the width is limited to 5 s or 15 % of the interval, whichever is more, and shrinks by 0.25 s after four packets in a row inside the inner 80 %. The window centre follows the lateness (half of a deviation outside the window at once, jitter slowly), so a sender whose packets are always 2 s late is caught at its usual time with a narrow window, and jitter of +/-1 s does not make the window grow. With debug mode on, every accepted packet is logged with its lateness, the centre offset and the half width. One delayed packet does not look like a new interval: a deviating interval (more than 10 %) is taken when the next packet confirms it, so a changed interval of the far node (60 s to 30 s) is followed after two packets. After eight silent intervals the prediction ends and the free listening goes on.

**The far node keeps a fixed raster.** Its send slots are `start + n x interval`. A packet that finds the radio busy (a LoRaWAN uplink of the far node itself, a sensor packet) is held and tried again every 200 ms within its slot tolerance (up to 2 s, at most half the cycle); then it is given up for this slot. The next slot stays where it was, so the receiver's prediction does not drift. If a LoRaWAN uplink and a link packet fall on the same cycle end, the link packet goes first (it is short) so its time stays exact; the uplink follows right after. A packet that would be later than half an interval is skipped and counted (*too late* on the status page, `skipped.late` in `/api/info`) instead of going out close to the next one; the counter advances for every skipped slot (airtime used up and updates included), so it counts as lost packets at the receiver. A restart of the far node makes the counter jump by 2 to about 100; the receiver counts a jump of 100 or more as *sender restarts* and a smaller one as lost packets, so a restart usually shows as lost packets.

**Tips.** Avoid a UWN-Link interval that is a multiple of the far node's LoRaWAN interval (30 s link with 10 s LoRaWAN: every link slot meets an uplink and is delayed); the raster and the adaptive window cope with it, but a packet delayed by more than half an interval is skipped. A longer LoRaWAN interval on the far node costs the link fewer packets. Check *lost* and the window width on the status page after a change.

## Range

SF12 reaches farthest and uses about four times the airtime of SF10. A good antenna high above ground and a clear view help far more than power. Start with SF10 and look at RSSI / SNR on the status page: SNR below about −15 dB at SF10 means packets get lost (the *lost* counter shows gaps).

## Security and repeats

Frames are encrypted and authenticated with AES-128-CCM (8-byte MIC); the header (link ID, counter) is authenticated, the nonce is made of link ID and counter. A frame with a wrong key is refused and counted as *wrong key*.

Replay protection tolerates lost packets: the home node accepts any counter **higher** than the last accepted one (gaps are normal). It keeps the last counter in flash at most every 10 minutes or 100 packets. The far node saves a high-water mark every 100 packets and jumps ahead by 100 after a restart, so a counter is never used twice (the jump shows as lost packets once).

The 32-bit counter never wraps: a repeated counter would repeat the encryption nonce and the home node would refuse the sender for ever. Near its end (`0xFFFFFF00`) the far node stops sending, logs it and shows *frame counter used up - set a new key on both nodes* on the status page (`counterUsedUp` in `/api/info`); the jump after a restart is clamped the same way. To be honest about it: at the shortest interval of 30 s the counter lasts about 4000 years - this is about correctness, not about practice.

**A new key starts a new counter space.** The far node starts counting again from the beginning when its key is changed, and the home node forgets its stored counter when its key is changed (both keep only a 32-bit tag of the key, never the key itself). So changing the key on both nodes is also the way to start over cleanly.

If the far node is re-flashed or reset to factory settings, its counter starts again and the home node refuses the packets as repeats. Press **Accept the next counter** at the network sensor; the next authentic packet is taken. While the link ID field is empty this also forgets the learned sender.

## Limits

- Up to four far nodes per home node (one UWN-Link network sensor each), all with the same spreading factor.
- Measurement data only — **never commands** — and no acknowledgement.
- The name table of the node's `/decoder` is not applied: custom fields are `custom1` … `custom8`.
- 10 % duty cycle: at SF10 a 300 s interval uses about 1 % of the allowance; SF12 with a 30 s interval would not fit.

The reference frame for other implementations: key `000102030405060708090a0b0c0d0e0f`, link ID `12345678`, counter 7, payload `ABCDEFGHIJKLMNOP` gives `554c017856341207000000e040bac10672177fafe9ac61325d1bd65f3216f362472f1a` (header `U L 01`, link ID and counter little endian, nonce = link ID, counter, `01`, four zero bytes; header as authenticated data).
