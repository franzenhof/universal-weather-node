#pragma once
// Rain this week (ISO 8601 week, Monday start), this month and this year in
// local time - pure bookkeeping without Arduino/NVS, so the host tests can
// drive it (wx_upload.cpp keeps the totals in RTC RAM and does the NVS I/O).
//
// Also the daily bookkeeping (rain/sunshine today and yesterday, last rain)
// and the rain collected while the clock is unknown: all of it forms one
// RainRecord, which is what the flash copy holds (RAIN_BLOB_*).
//
// Flash budget: rainSaveDue() allows a write only when the record changed
// since the last write AND either an hour has passed since it, the local day
// changed or the copy belongs to an earlier week/month/year - at most 24
// hourly writes plus one at the day roll-over per day, even with rain in
// every measurement cycle. rainFlushDue() adds one write per planned restart
// (OTA, restart command, settings) and restarts the hourly interval. Each
// write is a single small NVS blob in the cfgdata partition.
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// Plain aggregate without member initialisers: it also lives in RTC RAM
// (RTC_NOINIT_ATTR), where a constructor would zero it at every boot.
struct RainPeriods {
    int32_t weekKey;    // ISO week-numbering year * 100 + ISO week (e.g. 202647); 0 = not known yet
    int32_t monthKey;   // yyyymm
    int32_t yearKey;    // yyyy
    float   weekMm, monthMm, yearMm;
};

int32_t rainIsoWeekKey(const struct tm& lt);   // from tm_year, tm_yday, tm_wday
int32_t rainMonthKey(const struct tm& lt);
int32_t rainYearKey(const struct tm& lt);

// Moves the totals onto the periods of lt: a total whose period has passed
// (stored key differs) starts again at 0, the others continue - e.g. a new
// month keeps the year; a new year resets month and year, the week only if
// 1 January starts a new ISO week (a week running over New Year continues).
// Returns true if anything changed.
bool rainPeriodsRoll(RainPeriods& p, const struct tm& lt);
// Start values typed in (mm, < 0 = keep): the totals of the current periods
// (call rainPeriodsRoll() first); the next period starts at 0 as always.
void rainPeriodsApplyStart(RainPeriods& p, float weekMm, float monthMm, float yearMm);

// Adds rain (mm, >= 0) to all three totals.
void rainPeriodsAdd(RainPeriods& p, float mm);

bool rainPeriodsEqual(const RainPeriods& a, const RainPeriods& b);

// A plausible copy (from NVS): known keys, finite non-negative totals.
bool rainPeriodsValid(const RainPeriods& p);

// Daily bookkeeping in local days. Plain aggregate (RTC RAM, see above).
struct RainDaily {
    int32_t ymd;           // local date (yyyymmdd) the totals belong to; 0 = not known yet
    float   mm;            // rain today
    int32_t prevYmd;       // date of the "yesterday" values; 0 = unknown
    float   prevMm;        // rain yesterday
    float   sunSec;        // sunshine today, s
    float   prevSunSec;    // sunshine yesterday, s
    int64_t lastRainEpoch; // UTC time of the last rain increment, 0 = unknown
};

// Wind run today and the current rain event (TODO 33). Plain aggregate (RTC RAM).
// A rain event starts with the first rain after RAIN_EVENT_GAP_SEC without
// rain and is over once that long passes without rain again.
struct RainExtra {
    float   windRunM;          // wind run today, m (counted while the clock is known)
    float   eventMm;           // rain of the last event
    int64_t eventStartEpoch;   // UTC start of that event, 0 = none
};
constexpr int64_t RAIN_EVENT_GAP_SEC = 6 * 3600;

// Step 4e V8: the sunshine (s) and the wind run (m) have their week / month / year too (the counters `station.sun`,
// `station.wind_run`), and the wind run its yesterday. Their today / yesterday / pending stay in RainDaily / RainExtra
// (sunSec, prevSunSec, pendingSunSec / windRunM), so the three counters are the CounterPeriods of
// rainRecordCounters(): rain, sun, wind run.
struct RainExt {
    RainPeriods sunP, windP;
    float       windPrevM;   // wind run yesterday (valid when prevYmd of RainDaily is the day before today)
};
enum RainCounter : uint8_t { RCT_RAIN = 0, RCT_SUN, RCT_WIND_RUN, RCT_COUNT };

// Everything the flash copy holds. pendingMm/pendingSunSec: collected while
// the clock was unknown (date of "today" not known yet), added to today at
// the next roll-over with a known clock.
struct RainRecord {
    RainDaily   d;
    RainPeriods p;
    float       pendingMm, pendingSunSec;
    RainExtra   x;
    RainExt     e;
};

int32_t rainYmd(const struct tm& lt);           // yyyymmdd
int32_t rainYmdDayNumber(int32_t ymd);          // days since 1970-01-01 (proleptic Gregorian)

// Moves "today" to "yesterday" when the local date has moved on by exactly
// one day; after a longer gap (node off) "yesterday" is cleared (unknown).
// A never dated record (ymd 0) just gets the date. Returns true if changed.
bool rainDailyRoll(RainDaily& d, int32_t ymd);

// Roll-over of the whole record onto the local date lt: daily, week/month/
// year, then the pending rain/sunshine goes into today (and the periods).
// Returns true if anything changed.
bool rainRecordRoll(RainRecord& r, const struct tm& lt);

// Rain of one measurement cycle (mm, > 0 counts). clockKnown false: into
// the pending bucket (the date of today is not known yet). epoch: UTC now.
void rainRecordAddRain(RainRecord& r, float mm, bool clockKnown, int64_t epoch);
void rainRecordAddSun(RainRecord& r, float sec, bool clockKnown);
// Wind run of one cycle (m, > 0 counts); dropped while the clock is unknown.
void rainRecordAddWindRun(RainRecord& r, float m, bool clockKnown);
// The current rain event at UTC now: its rain (mm) and start, or false
// (no rain for RAIN_EVENT_GAP_SEC, or none known).
bool rainEventNow(const RainRecord& r, int64_t now, float& mm, int64_t& startEpoch);

// The record as three counters (counter.h: today / yesterday / week / month / year / pending / last), and back (the rain event stays).
struct CounterPeriods;
void rainRecordCounters(const RainRecord& r, CounterPeriods out[RCT_COUNT]);
void rainRecordSetCounters(RainRecord& r, const CounterPeriods in[RCT_COUNT]);
// The extension of a record that came from a version 1-3 copy (or from the RTC RAM of an older firmware): the periods of sunshine /
// wind run start with today's value, the wind run's yesterday with 0.
void rainRecordDeriveExt(RainRecord& r);

bool rainDailyValid(const RainDaily& d);
bool rainRecordEqual(const RainRecord& a, const RainRecord& b);
// Worth a flash copy: dated periods (clock was known once) and a plausible rest.
bool rainRecordValid(const RainRecord& r);

// Flash copy (NVS blob, little-endian, explicit field offsets - independent
// of struct padding):
//   version 3 (RAIN_BLOB_SIZE = 84 bytes): u16 version, u16 size (total
//     blob length), RainDaily (i32 ymd, f32 mm, i32 prevYmd, f32 prevMm,
//     f32 sunSec, f32 prevSunSec, i64 lastRainEpoch), RainPeriods (i32 week,
//     month, year keys, f32 week/month/year mm), f32 pendingMm, f32 pendingSunSec,
//     RainExtra (f32 windRunM, f32 eventMm, i64 eventStartEpoch).
//   version 4 (RAIN_BLOB4_SIZE = 136 bytes, key "rainrec4"): the version 3 fields (header version 4, size 136), then RainExt (sun and
//     wind run RainPeriods: i32 week, month, year keys, f32 week/month/year sums each; f32 wind run yesterday). The version 3 blob is
//     written alongside under the old key (a rollback finds current totals; rainBlobsChoose() notices an older firmware that ran in between).
//   version 2 (68 bytes): the same without RainExtra - read (wind run and
//     rain event start empty), overwritten by a version 3 blob at the next write.
//   version 1 (28 bytes, older firmware, key "periods"): u32 version = 1 +
//     RainPeriods only - read and migrated (daily values empty), overwritten
//     by a version 2 blob under the same key at the next write.
// A different version or size (future layout) is not taken: it must bump
// the version and migrate here.
constexpr uint16_t RAIN_BLOB_VERSION = 3;
constexpr size_t   RAIN_BLOB_SIZE    = 84;
constexpr size_t   RAIN_BLOB_V2_SIZE = 68;
constexpr size_t   RAIN_BLOB_V1_SIZE = 28;
constexpr uint16_t RAIN_BLOB4_VERSION = 4;
constexpr size_t   RAIN_BLOB4_SIZE    = 136;
// The version 3 blob (frozen: what the previous firmware reads); the extension is not in it.
void rainBlobEncode(const RainRecord& r, uint8_t out[RAIN_BLOB_SIZE]);
void rainBlobEncode4(const RainRecord& r, uint8_t out[RAIN_BLOB4_SIZE]);
// Returns the version read (4, 3, 2, or 1 = migrated from the old periods-only
// blob) or 0 if the blob is not usable (out unchanged then). Before version 4 the extension is derived (rainRecordDeriveExt()).
int  rainBlobDecode(const uint8_t* b, size_t len, RainRecord& out);
// The record to start from, given what NVS holds under "rainrec4" (b4) and under the old key (b3): the version 4 copy, unless the
// version 3 copy is not what version 4 would have written alongside - an older firmware ran in between and kept the totals in its
// copy: then that one (extension derived). Either may be missing. Returns the version used (4 or 1-3), 0 = none usable.
int  rainBlobsChoose(const uint8_t* b4, size_t len4, const uint8_t* b3, size_t len3, RainRecord& out);

constexpr int64_t RAIN_SAVE_MIN_INTERVAL_SEC = 3600;

struct RainSaveState {
    bool        saved = false;      // NVS holds `last` (written or loaded at boot)
    RainRecord  last = {};          // what NVS holds
    int64_t     lastSaveSec = 0;    // uptime (s) of the last write / of the boot load
    int32_t     lastYmd = 0;        // local date (yyyymmdd) of the previous check; 0 = none yet
};

// Call once per measurement cycle with the current record (clock known),
// the uptime in seconds and the local date. Returns true if the record must
// be written to NVS now and updates st as written. persistEn false (setting
// "rainPersist" off): never true - the totals then live in RTC RAM only.
bool rainSaveDue(RainSaveState& st, const RainRecord& cur, int64_t nowSec, int32_t ymd, bool persistEn);

// Right before a planned restart (OTA, restart command, settings): true if
// the record differs from the copy in NVS (and is worth saving) - written
// once, a second call without changes returns false. Restarts the hourly
// interval like any write. Never true with persistEn false.
bool rainFlushDue(RainSaveState& st, const RainRecord& cur, int64_t nowSec, bool persistEn);

// The write failed (NVS full / error): retried at the next hourly slot.
void rainSaveFailed(RainSaveState& st);
