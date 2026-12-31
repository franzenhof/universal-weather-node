# Davis with other wireless sensors and LoRaWAN (TODO 103, rejected)

Status: **rejected 2026-12-30, nothing built - kept as the reason why Davis stays exclusive.** With two Davis
transmitters (the usual case) the gaps are fragmented; every switch puts the one timing-critical receiver at risk
(late time stamps, errors when setting the radio up again, on US 915 up to ~2 min to find a lost transmitter again);
it would need tests in three bands with few Davis testers; the gain is one 20-30 USD board, while the other sensors
would lose ~15 % of their packets. Instead: a second node coupled with a network sensor
([wireless sensors](../wireless-sensors.md#davis-wireless), Davis limits). Virtual sensors keep sending in the gap.
The numbers below are estimates from the code's defaults, never measured.

## Today

With *Wireless sensor type* = Davis a FreeRTOS task owns the SX1262 (`davis_rx.cpp`) and follows the hop sequence of
each transmitter. LoRaWAN is paused and no other wireless protocol is received; the radio plan (`rf_plan.h`) is not
used. One exception exists already: **virtual sensors send in the gap after a Davis packet** (`vsDavisSendInGap()`,
`VsDavisGap`): only after a packet that confirmed the hop prediction, only until `nextExpectedUs - guard`, then the
task sets the radio up for Davis again (`dr.begin()`).

## Idea

Use the same gap to **receive** the other protocols (Bresser, Fine Offset 17.24 kbit/s, IT+ 9.58 kbit/s) and, as a
second step, to send a **LoRaWAN uplink**. The Davis task stays the owner of the radio and decides when it lends it;
Davis always goes first.

## How much time is free

Per transmitter one packet every 2.5625 s (ID 1; each higher ID 62.5 ms longer). The Davis task needs the radio from
`guard` (40 ms) before the predicted packet to `window` (25 ms) after it, plus the switch to the other set-up and back
(`VS_DAVIS_SWITCH_US` = 60 ms each way, a full `radio.begin()`; an RX-only switch may be faster - measure).

- One transmitter: busy about (40 + 25 + 2 x 60) / 2563 = **~7 %**, free ~93 %.
- Two transmitters (ISS + anemometer transmitter, a common setup): the gap ends before the next packet of *either*; ~14 %
  busy, but the free pieces are shorter and change as the two periods drift against each other (ID 1 and ID 2 differ
  by 62.5 ms per packet, so the pattern repeats about every 40 packets).
- No gaps at all while a transmitter is searched (acquisition up to ~131 s on US 915, after a loss): Davis exclusive
  until every configured transmitter is tracked again.

## Receiving other sensors in the gaps

- After a confirmed Davis packet (the existing condition) the task hands the gap to a **gap receiver**: it sets up
  the FSK phase, listens, and returns the radio at `nextExpectedUs - guard - switch`.
- Which phase: the existing schedule (`rf_schedule.h`, `rfSchedDuePhase()`): a known sensor's predicted packet first,
  otherwise the rotation (`rfNextPhaseLru`), which finds new sensors.
- A packet that starts too late to finish before the gap ends is lost (its end would fall into the Davis window).
- A packet that falls into a Davis window is lost. Expected loss for the other sensors: about the busy share,
  **~7 % with one Davis transmitter, ~14 % with two**, more with several FSK phases in rotation. Sensors that repeat
  their packet (check per family) lose less.
- Virtual-sensor frames first (short, fixed time), the receiver takes the rest of the gap.

## LoRaWAN (second step)

A class-A uplink needs the radio for the airtime plus RX1 (1 s after the end) and RX2 (2 s after the end): at SF7
about 2.1 s, which barely fits into one gap with one transmitter and not with two; at higher spreading factors it
never fits.

Proposal: **accept one or two missed Davis packets per uplink.** The hopper keeps following the sequence by time
without a packet (misses are counted, the transmitter is only lost after 12 in a row: `lostAfter`), so at one uplink
per base cycle (typically 5 min) that costs 1-2 of ~117 packets, below 2 %. Start the uplink right after a confirmed
packet so the Davis prediction is fresh; no join attempts while a transmitter is searched; no uplink at all while one
is searched. To check: rain and wind gust are not lost by a missed packet (the ISS sends running totals and the gust
rides on several packets; verify in the decoder).

## Settings (no magic)

Two explicit check boxes in the Davis box, both off by default:

- *Also receive other wireless sensors (between the Davis packets)*
- *LoRaWAN uplinks while Davis runs (costs 1-2 Davis packets per uplink)*

The status page shows per user the share of gaps used, the Davis misses and resyncs (already counted) and per other
sensor its reception rate (already there), so the cost is visible.

## Measure first (before building)

On a node with a real Davis (EU 868 at home; US 915 with a tester):

1. Switch time SX1262 Davis set-up <-> FSK phase (RX only) and back, with RadioLib calls as used today: is 60 ms
   right, or 5-10 ms?
2. A test build that only *listens* in the gaps (one FSK phase, no decoding changes): Davis misses and resyncs per
   hour against the same hour without it, and the other sensors' packets per hour against Auto mode without Davis.
3. Two Davis transmitters: the same, to see the short gaps.

Acceptance: Davis misses at most a few per hour more than without, **no** additional resync; the other sensors at
least 80 % of their packets.

## Code shape

- A pure planner (host-tested), generalised from `vsDavisGapFrames()` / `vsDavisGapAllows()`: given the gap, the
  switch time, the virtual-sensor frames and the predicted packets of the other sensors, what goes into this gap and
  until when. A simulation like `test/firmware_rfphases.cpp` with one and two Davis transmitters and a set of Ecowitt
  and Bresser sensors gives the expected loss.
- The Davis task calls it after a confirmed packet, as it calls `vsDavisSendInGap()` today; received frames go through
  the normal decoder path into the sensor table (loop task), as in Auto mode.
- The radio plan stays outside in Davis mode; the gap planner is the Davis-mode counterpart.
- 4.x only (the old line gets bug fixes only).

## Open questions

- Does a missed packet lose any value (gust, rain rate) beyond the 2.5 s it covers?
- Is the alternative simply a second node coupled with the network sensor (20-30 USD) good enough for most users,
  so this is only worth it for single-node installations?
