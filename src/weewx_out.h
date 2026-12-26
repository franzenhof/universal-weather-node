#pragma once
// WeeWX output (plan C9, step 4): the device side - settings, the PSRAM ring, the flash
// tier, the builder fed by the measurement loop. The pure parts are weewx_rec.h (records,
// builder, ring), weewx_store.h (flash tier) and weewx_cfg.h (slot table, budgets).
//
// Data flow:
//   measurement loop (wxUploadPushCycle)  weewxCycle(): reads the field references and
//       values, feeds the builder; a closed interval's record goes into a small pending
//       queue. No flash, no ring, no network here; only the builder lock (held for the
//       feed itself, microseconds).
//   upload task (wxUploadTask, every ~1 s)  weewxService(): follows the settings
//       (switch on / off, interval, depths, checkbox, field table), moves the pending
//       records into the ring and - with the checkbox - into the day files, publishes
//       the status. Flash writes happen only here.
//   web server (step 5)  weewxReadSince(): one stream over both tiers.
//
// Locks (both leaves of locks.h, never held together): the builder lock (builder +
// pending queue: measurement loop, upload task) and the store lock (ring + WxStore +
// mount: upload task, readers). Off: nothing allocated, no work, nothing mounted; the
// two mutexes are created at the first switch-on and kept.
#include "weewx_cfg.h"
#include "weewx_store.h"
#include "weewx_live.h"
#include "value_ref.h"
#include <cstddef>
#include <cstdint>

struct PhLive;

struct WeewxStatus {
    bool     on = false;            // the output runs (wifiEn + weewxEn, state allocated)
    bool     clockOk = false;       // records are built (NTP / GNSS time valid)
    bool     ring = false;          // PSRAM ring allocated
    bool     persist = false;       // checkbox "keep across restarts" set
    bool     flash = false;         // flash tier open (files partition mounted)
    bool     flashFailed = false;   // the checkbox is set but mounting / opening failed
    WxPlan   plan;                  // interval, set / effective depths, sizes
    uint32_t records = 0;           // in the ring
    uint32_t ringUsed = 0, ringCap = 0;
    uint32_t oldestTs = 0, newestTs = 0;   // over both tiers; 0 = none
    uint32_t dropped = 0;           // ring: oldest records dropped to make room
    uint32_t lost = 0;              // records the upload task did not take in time (pending queue full)
    WxStoreStatus store;            // flash tier (zero while closed)
    uint32_t fields = 0;            // slots with a reference (bit = slot = OFT_WEEWX field)
    uint8_t  rule[WX_SLOTS] = {};   // WxRule per slot
};
void   weewxStatus(WeewxStatus& out);   // the snapshot of the last service pass (any task)
size_t weewxFlashBudget();             // half of the `files` partition: the flash tier's budget (0 = no partition)

// Measurement loop, once per cycle (wxUploadPushCycle). rows: a scratch buffer of
// OF_FIELDS_MAX references (the caller's). Returns at once while the output is off.
void weewxCycle(const PhLive* live, char (*rows)[VR_TEXT_MAX]);
// A ★ lightning sensor's count changed (strike_watch.h, main loop): while a live client listens and the lightning count
// field reads a count that changed, an extra loop packet with the new strikes and the distance goes out at once.
void weewxOnStrike();
// Upload task, every pass (also without Wi-Fi: the records are kept for the backfill).
void weewxService();
// The same, between the requests of one upload pass (upload task only, like weewxService): at most once per second, so a close request
// (WX_CLOSE_LATE_S) is served within seconds also while a pass of slow uploads is running.
void weewxServiceBetween();
// Step 5 (API): records with ts > sinceTs over both tiers, oldest first, at most
// maxRecords. fn runs under the store lock: copy / serialise only, no network.
size_t weewxReadSince(uint32_t sinceTs, size_t maxRecords, WxRing::Visit fn, void* ctx);

// Step 5 (/api/weewx/live, the web server task): a live client connected - resets the loop
// packets, archive events start after the newest record; false = the output is off.
bool weewxLiveBegin();
// The last live client left: the measurement loop stops feeding loop packets.
void weewxLiveEnd();
// A loop packet or a new record waits for the live client.
bool weewxLivePending();
// Writes what waits as SSE events: "archive" (new records, oldest first, up to 2 per call: an event stays well below the socket buffer),
// then "loop" (weewx_live.h WxLoop). Copies under the locks, writes outside them.
void weewxLiveEvents(WxSink& o);
