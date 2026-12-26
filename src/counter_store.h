#pragma once
// The counter store (docs/design/inputs-values-outputs.md, step 4e V7): one entry per counter-kind value of a table sensor, kept
// across restarts. It replaces the running totals of the ★ sensors (sensor_totals, key "lstotal") and is the backing store of the
// counter views total / delta / rate / today / yesterday / week / month / year / last. One reset rule and one calendar
// (counter.h) for every counter.
//
// An entry has a feed:
//  - CTF_READING: the value's reading is fed once per cycle (viewsCycle): ctStep gives the increase (first reading = baseline,
//    reset / wrap handled); `total` is the reset-free running total, it starts at 0 (the increases since the node counts it).
//  - CTF_INCREASE: the source computes its own increase (★ radio rain through the rain filter with gap spreading and the restart
//    cap, the LDS01 heater count) and feeds it (ctRadioRain / ctRadioHeat, the old stRain / stHeat rules); `total` starts at the
//    sensor's own counter, or a start value typed in.
// The increases collect in `pend`; ctTick() (once per cycle, loop task) turns them into `delta` (what the history records and
// the windows sum) and keeps the 5-minute rate state. The periods (CounterPeriods) take every increase at once.
//
// Writers: the loop task (radio packets, viewsCycle). Readers: any task, entries copied under ctMutex (a leaf lock, never taken
// with another lock held except TablesGuard -> ctMutex in ctPrune). Stored as NVS blob "ctotals"/"v1" (counter_store_nvs.cpp);
// the old "lstotal"/"v1" record (4.0.x, counter_legacy.h) is converted once and removed; a flash back to 4.0.x is not supported.
// Pure + host-tested (test/firmware_counterstore.cpp).
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "counter.h"
#include "counter_legacy.h"
#include "lsensors.h"
#include "value_pool.h"
#include "views.h"

constexpr int CT_MAX = 96;
enum CtFeed : uint8_t { CTF_READING = 0, CTF_INCREASE = 1 };

struct CtEntry {
    char     iid[LS_INTERNAL_ID_LEN + 1];   // "" = free
    char     key[VP_KEY_LEN];
    uint8_t  feed;
    bool     rawKnown;      // lastRaw valid (a reading / packet seen)
    bool     totalKnown;    // total valid
    bool     wraps;         // CTF_READING with a wrap modulus (strikes): the baseline is not kept across a restart
    uint32_t radioId;       // CTF_INCREASE of a radio sensor: the radio ID lastRaw is from
    float    lastRaw;       // the last reading (CTF_READING) / the sensor's own counter in its last packet (CTF_INCREASE)
    double   total;
    CounterPeriods per;
    // RAM only
    float    pend, delta;
    bool     deltaValid;
    uint32_t lastTickSec;
    float    rPrevInc, rPrevSec, rCurInc, rCurSec;
};

// The local time of "now" for the periods. Weak: the device reads the clock (counter_store_nvs.cpp), the host default is "unknown".
struct CtClock { bool known = false; struct tm lt = {}; int64_t epoch = 0; };
CtClock ctClockNow();
// The clock of a local date (yyyymmdd, 0 = unknown) and the epoch time(): what viewsCycle() ticks with.
CtClock ctClockOfYmd(int32_t ymd);

// ---- feeding (loop task) ----
// A reading of a value (viewsCycle, once per cycle per counter value of a table sensor). false = not counted: an entry of the
// other feed (the radio's own increase), or the store is full.
// factor / offset: the value's correction when cur is corrected (board, network: vmCorrectedAtSource()); counter.h ctStep().
bool ctFeedReading(const char* iid, const char* key, uint32_t wrap, float cur, const CtClock& c, float factor = 1.0f, float offset = 0.0f);
// ★ radio rain / LDS01 heater count of a radio packet: the old stRain() / stHeat() rules on the store's entries. No-ops for a
// sensor that is not ★.
struct RfSensorReading;
// factor: the value `rain`'s correction factor, applied to the rain counted while the node was down (the live deltaMm is already corrected)
void ctRadioRain(RfSensorReading& r, float deltaMm, bool first, float factor = 1.0f);
void ctRadioHeat(RfSensorReading& r);
// Once per cycle: pend -> delta, rate state, the periods rolled to the date. nowSec = the monotonic seconds counter.
void ctTick(uint32_t nowSec, const CtClock& c);

// The rain counted while the node was down may be up to this: 5 mm, or 2 mm per minute since the totals were saved (the rain
// filter's limits); minutes < 0 = unknown.
float ctRestartCapMm(float minutesSinceSave);

// ---- reading (any task) ----
enum CtResult : uint8_t { CTR_OK = 0, CTR_NO_ENTRY, CTR_NO_VALUE, CTR_CLOCK };
// One counter view of the entry: total delta rate today yesterday week month year last (10m / 1h / 24h are windows, not here).
CtResult ctRead(const char* iid, const char* key, ViewId view, float& v);
// The increase of the last cycle (the history's counter column). false = no entry / not primed yet.
bool ctDelta(const char* iid, const char* key, float& inc);
bool ctHas(const char* iid, const char* key);
bool ctGet(const char* iid, const char* key, CtEntry& out);
// The last increase's UTC time (the strikes' "last strike"); false = none.
bool ctLastEpoch(const char* iid, const char* key, int64_t& epoch);

// The settings page: the start value of a ★ sensor's total (creates the entry); false = not possible (full)
bool ctSetTotal(const char* iid, const char* key, double total);
bool ctGetRain(const char* iid, float& mm);          // false = none yet
bool ctGetHeat(const char* iid, uint32_t& n);
bool ctSetRain(const char* iid, float mm);
bool ctSetHeat(const char* iid, uint32_t n);

// ---- persistence ----
// NVS blob "ctotals"/"v1": [version][count][saved epoch u32][count x CT_RECORD_BYTES]
constexpr size_t CT_RECORD_BYTES = 102;
constexpr size_t CT_BLOB_MAX = 6 + (size_t)CT_MAX * CT_RECORD_BYTES;
size_t ctPack(uint8_t* out, size_t len, uint32_t savedEpoch);     // byte 0 (the version) is left 0
bool   ctUnpack(const uint8_t* payload, size_t len, uint32_t* savedEpoch = nullptr);   // replaces the store; false = damaged (store unchanged)
bool   ctCheck(const uint8_t* payload, size_t len);   // the same check, the store untouched (a history backup's HB_CTOTALS before it is written)
// Drops the entries of sensors no longer in the table; true = something dropped.
bool   ctPrune(const LogicalSensorTable& t);
// The old record of the ★ sensors' rain / heater totals, made from the entries (the backup file's HB_TOTALS, history_backup.h).
void   ctLegacyExport(SensorTotals& out, uint32_t savedEpoch);
// The old record into the store (converts "lstotal" when "ctotals" is missing): only entries that are not there yet. true = the
// store changed.
bool   ctLegacyImport(const SensorTotals& in);
extern volatile bool gCounterStoreDirty;   // set by every change, cleared by the saver
void   ctClearAll();                       // hosts only

// counter_store_nvs.cpp (ESP only): load at start, save when changed (first change at once, then hourly; a day change; at once for a
// start value), before a planned restart. The load converts an old "lstotal" (saved as "ctotals" first, then removed).
void counterStoreLoad();
bool counterStoreSave();   // false = not written (stored by a newer firmware, no memory, NVS write failed)
void counterStorePoll();
void counterStoreSaveSoon();   // from another task (a start value): the next poll saves
void counterStoreFlush();      // before a planned restart: saves if changed
