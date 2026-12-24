# Radio plan (TODO 77, spectrum TODO 78)

One place that knows who uses the SX1262 when. Code: `src/rf_plan.h` / `rf_plan.cpp` (pure, host-tested in `test/firmware_rfplan.cpp`) and `src/rf_plan_run.cpp` (the device side).

## Users and ranks

The rank is the enum order `RpUser`; a user yields to every use of a **strictly higher** rank and never to the same rank.

| Rank | User | Use in the plan | Asks? |
|------|------|-----------------|-------|
| 1 | `RP_LORA` | the uplink at the end of the base cycle (or right now, while the 1-Wire conversion runs): 4 s from the cycle end (conversion up to 750 ms, uplink airtime, RX1 / RX2) | no - fixed, it only occupies |
| 2 | `RP_RX` | each followed sensor's predicted packet (`rf_schedule.h` prediction), its time +/- 400 ms; also a [UWN-Link](../uwn-link.md) receive window predicted from the learned interval (the link's ID); the window is anchored on the frame counter and adapts: it widens only by what a packet outside or near its edge needs (250 ms steps), narrows again after 4 packets well inside, and its centre follows the lateness. | no - it only occupies | In the time between predicted uses the link listens freely (renewed every 2 s, closed for a sensor's predicted packet, a probe / spectrum session, or the FSK slot = 1/10 of the time, one rotation of the FSK phases long) | no - the receiver follows the schedule |
| 3 | `RP_VS` | each armed virtual-sensor slot's next frame: from its due time, airtime + 30 ms | yes: waits at most 3 s (`VS_MAX_DEFER_MS`), then sends anyway |
| 4 | `RP_LINK_TX` | nothing is stored: a [UWN-Link](../uwn-link.md) packet asks before it is sent (airtime + 150 ms) | yes: the packet waits for the next cycle (fixed send raster: the next slot does not move; later than half an interval = skipped) |
| 5 | `RP_PROBE` | the running frequency-probe window (informational) | yes: leaves a window out |
| 6 | `RP_SCAN` | nothing is stored: the [spectrum](../wireless-sensors.md#spectrum-band-overview) asks for each chunk of a sweep (at most about 150 ms) | yes: waits for a free slot, receiving runs normally meanwhile |

Rules: LoRaWAN blocks everyone (in EU868 it also counts against, and waits for, the shared 1 % airtime ledger of `vsensor.h` - `vsLoraUplinkAllows()`); a sensor packet blocks the virtual sensors and the probe, except a packet of the probe's *own* sensor (that is what it listens for) - and none when the probe runs for **one** sensor (`overRx`: started by the user for a limited time, it goes before the other sensors' packets; one of them is missed now and then; with *All sensors* they are probe targets and need their packets); a virtual-sensor frame blocks the probe; the probe blocks nobody. The spectrum sweep (`RP_SCAN`) is the lowest rank: it yields to every other user (the probe's own-sensor exception does not apply to it) and blocks nobody, so it never appears in the plan or the snapshot. A firmware update blocks every user except the receiver: one shared state (`src/fw_update.h`: browser upload, "Install now" / MQTT `installUpdate`, ArduinoOTA in the portal; `fwUpdateBegin()` is atomic, so two updates never run at once), asked by this plan, the TLS gate, the LoRaWAN uplink, virtual sensors, probe and spectrum; a running RF trace is stopped when an update begins. The probe and the spectrum exclude each other at start (`rpExclusiveUser()`). The battery guard takes the radio before deep sleep outside the plan on purpose (nothing runs afterwards). Intervals are half-open `[from, to)` on `millis()`, compared with int32 differences (wrap-safe).

## How

Nothing is stored: `rpCollect()` asks the owners for their uses between now and now + horizon (`rfSensorsPlanUses()`, `vsPlanUses()`, the LoRaWAN flags `gLoraUplinkNextCycle` / `gLoraUplinkPending`, the probe window), keeps the nearest 32 and `rpFree()` checks them with `rpCheck()`. It runs in the loop task (the radio table's single writer and the "mine" list belong to it). The status page and `/api/info` read a snapshot of the next 60 s that the loop task refreshes once a second.

The waits are counted per episode (a user kept waiting, or leaving windows out, one after the other) and assigned to the first blocker; shown on the status page and as `/api/info` `radioPlan.waits`.

## What stays outside

- **Davis** (`davis_rx.cpp`): an exclusive task that owns the radio; the plan is inactive in Davis mode (virtual sensors use the gaps after Davis packets, see [virtual sensors](../virtual-sensors.md)).
- **LoRaWAN calls**: made as before (blocking in the loop task); the plan only tells the others when.
- No reservation of time in the future by the users, no queue, no new task: a user that does not fit now asks again on its next pass.
