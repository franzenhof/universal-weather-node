#pragma once
// The radio plan: one place that knows who uses the SX1262 when (docs/design/radio-plan.md).
//
// Six users share the radio in the loop task: a LoRaWAN uplink, a predicted wireless-sensor packet (or a UWN-Link window),
// a virtual-sensor frame, a UWN-Link packet to send, a frequency-probe window, a chunk of a spectrum sweep (rf_spectrum.h; the lowest rank: it waits for everything). Each one asks rpFree() before it takes the radio; the plan is gathered on demand
// from the owners' own state (rf_plan_run.cpp), nothing is stored here, so nothing goes stale. Davis (exclusive task)
// stays outside; the plan is not used in Davis mode.
//
// Rank = enum order: a user yields to every use of a strictly higher rank, never to the same rank. LoRaWAN is fixed
// (it does not ask, it only occupies); the lower ones leave their window out or wait.
// Pure code, host-tested (test/firmware_rfplan.cpp).
#include <stdint.h>

enum RpUser : uint8_t { RP_LORA, RP_RX, RP_VS, RP_LINK_TX, RP_PROBE, RP_SCAN, RP_USER_COUNT };
static_assert(RP_LORA < RP_RX && RP_RX < RP_VS && RP_VS < RP_LINK_TX && RP_LINK_TX < RP_PROBE && RP_PROBE < RP_SCAN, "the rank is the enum order");

constexpr uint32_t RP_LORA_HOLD_MS = 4000;   // 1-Wire conversion (750 ms) + uplink airtime + RX1 / RX2 windows
constexpr uint32_t RP_RX_CORE_MS   = 400;    // a predicted sensor packet: its time -/+ this
constexpr uint32_t RP_VS_MARGIN_MS = 30;     // a virtual-sensor frame: its airtime + this (TX set-up)
constexpr uint32_t RP_LINK_TX_MARGIN_MS = 150;   // a UWN-Link packet: its airtime + this (the chip is set up anew: radio.begin())

// A use of the radio, [fromMs, toMs) on the millis() clock (wrap-safe). sensorId: the received sensor (RP_RX), the
// virtual-sensor slot 1.. (RP_VS), the probed sensor (RP_PROBE), else 0.
struct RpUse {
    uint32_t fromMs, toMs;
    uint8_t  user;
    uint32_t sensorId;
};

// byUser: the first conflicting use's user, RP_USER_COUNT = something else (a firmware upload).
struct RpVerdict {
    bool     free;
    uint8_t  byUser;
    uint32_t bySensorId;
};

// Is [from, to) free for `user`? ownSensorId: a received sensor's packet with this ID does not block (the frequency
// probe's own sensor; 0 = none). overRx: no received packet blocks (RP_RX, also a UWN-Link's windows) - the frequency
// probe of ONE sensor, started by the user for a limited time, goes before the other sensors' packets (one of them is
// lost now and then); with every sensor probed they are probe targets themselves and need their packets. Same rank never blocks.
RpVerdict rpCheck(const RpUse* uses, int n, uint8_t user, uint32_t from, uint32_t to, uint32_t ownSensorId = 0, bool overRx = false);

// May a long-running radio user (RP_PROBE / RP_SCAN) start now? Not while one runs (`running`: rpExclusiveUser(),
// RP_USER_COUNT = none). Both start requests are taken on the loop task in one pass (one from the web task each):
// the spectrum wins over a probe that asks in the same pass (`otherRequested`: a spectrum request is pending);
// the probe's loop runs first, so the spectrum meets the probe already running and is dropped instead.
bool rpMayStartExclusive(uint8_t want, uint8_t running, bool otherRequested);

// Collecting: keeps the cap uses that start soonest after nowMs (a full list drops the latest); sorted by start.
void rpAddNearest(RpUse* uses, int& n, int cap, const RpUse& u, uint32_t nowMs);
void rpSortByStart(RpUse* uses, int n, uint32_t nowMs);

// Waits since the start: one per episode (a user kept waiting, or leaving windows out, one after the other), assigned
// to the first blocker. Called with every verdict.
struct RpWaits {
    uint32_t waits;
    uint32_t by[RP_USER_COUNT];
};
void   rpNote(uint8_t user, const RpVerdict& v);
RpWaits rpWaitsOf(uint8_t user);
void   rpWaitsReset();   // host tests

// ---- firmware side (rf_plan_run.cpp) ----
#ifdef ARDUINO
// The uses between now and now + horizon: the LoRaWAN uplink, the predicted sensor packets, the virtual-sensor frames. The nearest cap uses, sorted by start. Not in Davis mode (0).
int rpCollect(RpUse* out, int cap, uint32_t nowMs, uint32_t horizonMs);
// rpCollect + rpCheck + a firmware upload blocking everyone but RP_RX; counts the wait.
RpVerdict rpFree(uint8_t user, uint32_t fromMs, uint32_t toMs, uint32_t ownSensorId = 0, bool overRx = false);
// The long-running radio user that owns the radio for minutes: RP_SCAN (spectrum session) or RP_PROBE (frequency probe),
// RP_USER_COUNT = none. Probe and spectrum refuse to start while the other one runs.
RpUser rpExclusiveUser();

// The status page / API (web task) read a snapshot the loop task refreshes once a second (the sensor table's "mine"
// list belongs to the loop task): the next RP_SNAPSHOT_MS of the plan (empty in Davis mode, where the plan is not used).
constexpr uint32_t RP_SNAPSHOT_MS  = 60000;
constexpr int      RP_SNAPSHOT_MAX = 40;
void rpLoop();   // loop task, every pass
void rpSnapshot(RpUse* out, int& n, uint32_t& atMs);   // out: RP_SNAPSHOT_MAX entries; atMs: when it was taken
#endif
