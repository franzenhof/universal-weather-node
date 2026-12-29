#include "lock_diag.h"
#include "history.h"
#include "locks.h"
#include "psram.h"
#include "time_sync.h"
#include "storage_layout.h"
#include "reset_in_place.h"
#include <Arduino.h>
#include <esp_timer.h>
#include <math.h>
#include <new>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

namespace {

// Seconds since boot from the 64-bit esp_timer. millis()/1000 wraps from
// 4294967 back to 0 after 49.7 days while bucket ages are computed modulo
// 2^32, which would turn every pre-wrap bucket's age into ~4.29e9 s.
uint32_t uptimeSec()
{
    return (uint32_t)(esp_timer_get_time() / 1000000LL);
}

constexpr uint8_t AGG_VEC = HAGG_COUNT;   // the vector mean of a direction (internal)
constexpr float   PI_F = 3.14159265358979f;

// One accumulator per column and open bucket: mean = sum + weight, min / max / sum keep the value (n = number of values), the
// vector mean sums sin (a) and cos (b) with weights.
struct Acc { float a = 0, b = 0; uint32_t n = 0; };

// One physical column: a recorded value's value, min or max. Its cells of the three tiers are int16 x step or float32 (f32).
struct Col {
    char    ref[HIST_REF_LEN];
    uint8_t part;            // 0 value, 1 min, 2 max
    uint8_t agg;             // HAGG_* or AGG_VEC
    uint8_t f32;
    uint8_t src;             // the index of the spec (pushHistorySample()'s v[] / ok[])
    float   step;
    void*   d[HT_COUNT];     // capacity cells per tier; nullptr = not allocated
};

Col* cols = nullptr;         // HISTORY_COLS_MAX, bigAlloc
int  nCols = 0;
int  nVals = 0;              // specs of the last historyConfigure()

// The accumulators of the columns in an open bucket (HISTORY_COLS_MAX, bigAlloc)
struct OpenBucket {
    bool     started = false;
    int64_t  index = 0;          // bucket number on the aligned clock (see alignedNow())
    uint32_t endSec = 0;         // end of its window, in uptimeSec()
    bool     haveClosed = false; // not started: the window closed last (backward clock steps, openFor())
    int64_t  closedIndex = 0;
    uint32_t cycles = 0;         // cycles merged
    Acc*     acc = nullptr;
};

// One tier: a ring of finished entries, one per bucket window - also for a window without data (a gap entry), so `capacity`
// entries always span capacity x bucketSec and the entries are evenly spaced in time - plus the open bucket.
struct Tier {
    int      id;
    uint32_t* end;              // window end: uptimeSec() (a restored one may lie before the start: modulo 2^32)
    uint16_t* cyc;              // cycles merged (daily: those of its hours, saturated); weights a rebuilt open hour
    size_t   capacity;
    uint32_t bucketSec;         // nominal (daily: local days of 23 - 25 h)
    bool     localDays;         // windows are local calendar days, not k x bucketSec
    size_t   head;
    size_t   count;
    OpenBucket* open;           // the open bucket (bigAlloc: PSRAM, like the rings)
    uint32_t gen;               // historyGeneration()
};

Tier fine   = { HT_FINE,   nullptr, nullptr, HISTORY_FINE_CAPACITY,   HISTORY_FINE_BUCKET_SEC,   false, 0, 0, nullptr, 0 };
Tier coarse = { HT_HOURLY, nullptr, nullptr, HISTORY_HOURLY_CAPACITY, HISTORY_HOURLY_BUCKET_SEC, false, 0, 0, nullptr, 0 };   // hourly
Tier daily  = { HT_DAILY,  nullptr, nullptr, HISTORY_DAILY_CAPACITY,  HISTORY_DAILY_BUCKET_SEC,  true,  0, 0, nullptr, 0 };
Tier* const TIERS[HT_COUNT] = { &fine, &coarse, &daily };

// The daily tier has taken over the hourly entries up to the newest one (primeDaily()); false after an import / clear and
// before the clock sync.
bool dailyPrimed = false;

// historyImport() of the 5-min tier restored windows ending at or before this epoch: primeHour() takes those of the open hour
// over (next cycle).
bool    hourPrimePending = false;
int64_t hourPrimeUntil = 0;

// Guards the tiers' spine / cells / head / count and their open buckets and the column list. pushHistorySample() (main loop
// task) and the web task (snapshots, removals, configure) can genuinely run concurrently on the two ESP32-S3 cores: an
// in-progress head / count update read mid-write could hand back an out-of-bounds index, not just a stale value, so this needs
// a real mutex. Lock order (locks.h): a leaf, never TablesGuard inside this mutex.
SemaphoreHandle_t historyMutex = xSemaphoreCreateMutex();
// A leaf of the lock order (locks.h): the sampler resolves under TablesGuard first, releases it, then takes this.
inline void histLock()   { lockOrderEnter(LOCK_LEAF); lockTake(historyMutex, "history"); }
inline void histUnlock() { xSemaphoreGive(historyMutex); lockOrderLeave(LOCK_LEAF); }

void ensureTiers()
{
    if (!cols) {
        cols = (Col*)bigAlloc(HISTORY_COLS_MAX * sizeof(Col));
        if (!cols) abort();
        memset(cols, 0, HISTORY_COLS_MAX * sizeof(Col));
    }
    for (Tier* t : TIERS) {
        if (t->end) continue;
        t->end = (uint32_t*)bigAlloc(t->capacity * sizeof(uint32_t));
        t->cyc = (uint16_t*)bigAlloc(t->capacity * sizeof(uint16_t));
        t->open = (OpenBucket*)bigAlloc(sizeof(OpenBucket));
        if (!t->end || !t->cyc || !t->open) abort();   // 11 KB right after the start: cannot fail on a working board
        memset(t->end, 0, t->capacity * sizeof(uint32_t));
        memset(t->cyc, 0, t->capacity * sizeof(uint16_t));
        new (t->open) OpenBucket();
        t->open->acc = (Acc*)bigAlloc(HISTORY_COLS_MAX * sizeof(Acc));
        if (!t->open->acc) abort();
        for (int i = 0; i < HISTORY_COLS_MAX; i++) new (&t->open->acc[i]) Acc();
    }
}

void resetOpen(OpenBucket& b)
{
    Acc* a = b.acc;
    b = OpenBucket();
    b.acc = a;
    for (int i = 0; i < HISTORY_COLS_MAX; i++) a[i] = Acc();
}

// ---- cells ----
int16_t enc16(float v, float step)
{
    if (!isfinite(v)) return INT16_MIN;
    float x = roundf(v / step);
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32767.0f) x = -32767.0f;
    return (int16_t)x;
}
float cellGet(const Col& c, int t, size_t at)
{
    if (!c.d[t]) return NAN;
    if (c.f32) return ((const float*)c.d[t])[at];
    const int16_t r = ((const int16_t*)c.d[t])[at];
    return r == INT16_MIN ? NAN : r * c.step;
}
void cellSet(Col& c, int t, size_t at, float v)
{
    if (!c.d[t]) return;
    if (c.f32) ((float*)c.d[t])[at] = isfinite(v) ? v : NAN;
    else ((int16_t*)c.d[t])[at] = enc16(v, c.step);
}
size_t colBytes(const Col& c) { size_t n = 0; for (int t = 0; t < HT_COUNT; t++) if (c.d[t]) n += TIERS[t]->capacity * (c.f32 ? 4 : 2); return n; }

// ---- accumulation ----
// A value (weight w: 1 for a cycle, an entry's cycles for a rebuilt open hour, 1 for an hour into a day or a bucket into a
// downsampled point). Mean averages the means, min / max take the extreme, a sum adds, a direction adds unit vectors.
void accAdd(Acc& k, const Col& c, float v, uint32_t w)
{
    if (!isfinite(v) || !w) return;
    switch (c.agg) {
        case HAGG_MIN:  k.a = k.n ? fminf(k.a, v) : v; k.n++; break;
        case HAGG_MAX:  k.a = k.n ? fmaxf(k.a, v) : v; k.n++; break;
        case HAGG_SUM:  k.a += v; k.n++; break;
        case AGG_VEC: { const float r = v * PI_F / 180.0f; k.a += sinf(r) * w; k.b += cosf(r) * w; k.n += w; break; }
        default:        k.a += v * w; k.n += w; break;   // mean
    }
}
float accValue(const Col& c, const Acc& k)
{
    if (!k.n) return NAN;
    switch (c.agg) {
        case HAGG_MIN: case HAGG_MAX: case HAGG_SUM: return k.a;
        case AGG_VEC: { float d = atan2f(k.a, k.b) * 180.0f / PI_F; if (d < 0) d += 360.0f; if (d >= 360.0f) d -= 360.0f; return d; }
        default: return k.a / (float)k.n;
    }
}
void mergeCycle(OpenBucket& b, const float* v, const bool* ok)
{
    if (v && ok)
        for (int i = 0; i < nCols; i++) {
            const int s = cols[i].src;
            if (s < nVals && ok[s]) accAdd(b.acc[i], cols[i], v[s], 1);
        }
    b.cycles++;
}

// A finished entry of tier `ti` into an open bucket with weight w
void mergeEntry(OpenBucket& b, int ti, size_t at, uint32_t w = 1)
{
    for (int i = 0; i < nCols; i++) accAdd(b.acc[i], cols[i], cellGet(cols[i], ti, at), w);
    b.cycles += TIERS[ti]->cyc[at];
}

// Bucket alignment. Buckets are fixed windows of the "aligned clock" = uptime + clockOffset: (k x bucketSec, (k + 1) x
// bucketSec]. Before the first time sync the offset is 0 (windows aligned to uptime); once the clock is synced it is
// epoch - uptime, so the windows sit on wall-clock boundaries (:00, :05, ... and full hours, UTC = local for whole-hour time
// zones). The offset is kept unless it moves by more than 2 s: the two clocks' seconds tick independently, so their
// difference jitters by 1 s.
int64_t clockOffset = 0;
bool    clockOffsetFromEpoch = false;

int64_t floorDiv(int64_t a, int64_t b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

int64_t alignedNow(uint32_t nowSec)
{
    int64_t epoch;
    if (epochNow(epoch)) {
        int64_t off = epoch - (int64_t)nowSec;
        if (!clockOffsetFromEpoch || off - clockOffset > 2 || clockOffset - off > 2) {
            clockOffset = off;
            clockOffsetFromEpoch = true;
        }
    }
    return (int64_t)nowSec + clockOffset;
}

// An uptime bucket end on the aligned clock. Restored ends that lie before
// this start are "negative" uptimes (modulo 2^32): read as int32 - real
// uptimes stay far below 2^31 s.
int64_t alignedOf(uint32_t uptimeEnd) { return (int64_t)(int32_t)uptimeEnd + clockOffset; }

// ---- Local calendar days (daily tier). Only on the main task: TZ is only
// changed there (time_sync.cpp), so localtime_r / mktime need no lock. ----
// Days since 1970-01-01 of a civil date and back (H. Hinnant's algorithms).
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
void civilFromDays(int64_t z, int& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = (int)((int64_t)yoe + era * 400 + (m <= 2));
}
int64_t localDayOf(int64_t epoch)
{
    const time_t t = (time_t)epoch;
    struct tm lt;
    localtime_r(&t, &lt);
    return daysFromCivil(lt.tm_year + 1900, (unsigned)lt.tm_mon + 1, (unsigned)lt.tm_mday);
}
int64_t localMidnight(int64_t day)   // epoch of local 00:00 of that day
{
    int y;
    unsigned m, d;
    civilFromDays(day, y, m, d);
    struct tm lt;
    memset(&lt, 0, sizeof(lt));
    lt.tm_year = y - 1900;
    lt.tm_mon = (int)m - 1;
    lt.tm_mday = (int)d;
    lt.tm_isdst = -1;
    return (int64_t)mktime(&lt);
}

// Window k of a tier on the aligned clock: (end(k - 1), end(k)]. Fixed
// tiers: end(k) = (k + 1) x bucketSec; daily: local midnight after day k.
int64_t windowIndex(const Tier& t, int64_t aligned)
{
    return t.localDays ? localDayOf(aligned - 1) : floorDiv(aligned - 1, t.bucketSec);
}
int64_t windowEnd(const Tier& t, int64_t idx)
{
    return t.localDays ? localMidnight(idx + 1) : (idx + 1) * (int64_t)t.bucketSec;
}
// A day may be an hour shorter or longer than bucketSec (DST)
uint32_t windowSlack(const Tier& t) { return t.localDays ? 3600 : 0; }


void feedDaily(size_t coarseAt);

// Appends one ring entry (vals per column, NaN = gap; nullptr = all gaps)
void appendEntry(Tier& t, uint32_t endSec, uint16_t cycles, const float* vals)
{
    t.end[t.head] = endSec;
    t.cyc[t.head] = cycles;
    for (int i = 0; i < nCols; i++) cellSet(cols[i], t.id, t.head, vals ? vals[i] : NAN);
    t.head = (t.head + 1) % t.capacity;
    if (t.count < t.capacity) t.count++;
    t.gen++;
}

void appendGap(Tier& t, uint32_t endSec) { appendEntry(t, endSec, 0, nullptr); }

// Finishes the open bucket (a gap entry if it has no value at all) - nextIdx = the window of the next value - and records the
// windows skipped in between (cycles longer than the bucket) as gaps; never more of them than fit between the closed bucket's
// end and now in uptime, so a clock step (first sync, NTP correction) cannot produce a run of fake gaps. After a step
// backwards a window can come again: it is a new entry then, and the closed bucket's end is clamped to now so the ring stays
// in time order.
void closeOpen(Tier& t, uint32_t nowSec, int64_t nextIdx)
{
    OpenBucket& b = *t.open;
    uint32_t endSec = (int32_t)(nowSec - b.endSec) >= 0 ? b.endSec : nowSec;
    float vals[HISTORY_COLS_MAX];
    bool any = false;
    for (int i = 0; i < nCols; i++) { vals[i] = accValue(cols[i], b.acc[i]); any |= isfinite(vals[i]); }
    const size_t at = t.head;
    appendEntry(t, endSec, any ? (uint16_t)(b.cycles > 0xFFFF ? 0xFFFF : b.cycles) : 0, any ? vals : nullptr);
    if (&t == &coarse) feedDaily(at);
    if (nextIdx > b.index + 1) {
        uint64_t skipped = (uint64_t)(nextIdx - b.index - 1);
        uint64_t fit = (nowSec - endSec + windowSlack(t)) / t.bucketSec;
        if (skipped > fit) skipped = fit;
        if (skipped > t.capacity) skipped = t.capacity;
        uint32_t e = endSec;
        for (uint64_t k = 1; k <= skipped; k++) {
            e += (uint32_t)(windowEnd(t, b.index + (int64_t)k) - windowEnd(t, b.index + (int64_t)k - 1));
            appendGap(t, e);
        }
    }
    const int64_t closed = b.index;
    resetOpen(b);
    b.haveClosed = true;
    b.closedIndex = closed;
}

// The open bucket of window idx (aligned clock), started if needed. After historyImport() the windows between the restored
// entries and it become gaps.
OpenBucket& openFor(Tier& t, uint32_t nowSec, int64_t idx)
{
    OpenBucket& b = *t.open;
    // The clock stepped back (time_sync.h: a better time source corrected it) by up to one window: stay in the open window
    // until the clock has passed it again - no window twice, no day twice; its end (uptime) moves with the clock. Steps further
    // back close it (closeOpen() ends it now, not in the future) and start over, but never in a window that already has an
    // entry.
    if (b.started && (idx == b.index || idx == b.index - 1)) {
        idx = b.index;
        const uint32_t e = (uint32_t)(windowEnd(t, idx) - clockOffset);
        if ((int32_t)(e - b.endSec) > 0) b.endSec = e;
    }
    if (b.started && idx != b.index) closeOpen(t, nowSec, idx);
    if (!b.started) {
        if (b.haveClosed && idx <= b.closedIndex && t.count) {   // back at or before the closed window
            const int64_t lastIdx = windowIndex(t, alignedOf(t.end[(t.head + t.capacity - 1) % t.capacity]));
            if (idx <= lastIdx) idx = lastIdx + 1;   // at most the next window: the newest entry ends now at the latest
        }
        b.started = true;
        b.index = idx;
        b.endSec = (uint32_t)(windowEnd(t, idx) - clockOffset);
        if (t.count) {
            const int64_t last = alignedOf(t.end[(t.head + t.capacity - 1) % t.capacity]);
            int64_t j = windowIndex(t, last) + 1;
            if (idx - j > (int64_t)t.capacity) j = idx - (int64_t)t.capacity;
            for (; j < idx; j++) {
                const int64_t e = windowEnd(t, j);
                if (e > last) appendGap(t, (uint32_t)(e - clockOffset));
            }
        }
    }
    return b;
}

// Adds the just-finished cycle (ended at nowSec) to the tier: to the bucket whose window contains that end time.
void pushTier(Tier& t, uint32_t nowSec, int64_t aligned, const float* v, const bool* ok)
{
    OpenBucket& b = openFor(t, nowSec, windowIndex(t, aligned));
    mergeCycle(b, v, ok);
}

// A finished hourly entry into its local day (the day in which it ends). The day closes as soon as its last hour is in. Hourly
// entries before the clock sync (uptime windows) are taken over by primeDaily() once it is synced.
void feedDaily(size_t at)
{
    if (!dailyPrimed || !clockOffsetFromEpoch) return;
    const uint32_t endSec = coarse.end[at];
    const int64_t aligned = alignedOf(endSec);
    OpenBucket& b = openFor(daily, endSec, windowIndex(daily, aligned));
    mergeEntry(b, HT_HOURLY, at);
    if (aligned >= windowEnd(daily, b.index)) closeOpen(daily, endSec, b.index + 1);
}

// The daily tier takes over the hourly entries it does not have yet - after the clock sync and after a restore: days the node
// was off around, the hours of the open day (so a restart does not lose the day so far), and with an empty daily tier
// everything the hourly tier holds. Caller holds historyMutex; clock synced.
void primeDaily()
{
    dailyPrimed = true;
    resetOpen(*daily.open);
    const bool have = daily.count > 0;
    const int64_t lastDay = have ? alignedOf(daily.end[(daily.head + daily.capacity - 1) % daily.capacity]) : 0;
    const size_t start = coarse.count < coarse.capacity ? 0 : coarse.head;
    for (size_t i = 0; i < coarse.count; i++) {
        const size_t at = (start + i) % coarse.capacity;
        if (have && alignedOf(coarse.end[at]) <= lastDay) continue;
        feedDaily(at);
    }
}

// The open hour takes over the restored 5-min buckets that lie in it (the cycles of the hour before the restart; this run's
// cycles are already in it), each weighted by its number of cycles, so the hour's means, extremes and sums come out as without
// the restart (except the cycles of the 5-min bucket open at the restart and the time the node was off). Caller holds
// historyMutex; clock synced, coarse.open started on the wall clock.
void primeHour()
{
    hourPrimePending = false;
    OpenBucket& b = *coarse.open;
    if (!b.started) return;
    const int64_t from = windowEnd(coarse, b.index - 1), to = windowEnd(coarse, b.index);
    const size_t start = fine.count < fine.capacity ? 0 : fine.head;
    for (size_t i = 0; i < fine.count; i++) {
        const size_t at = (start + i) % fine.capacity;
        const int64_t e = alignedOf(fine.end[at]);
        if (e <= from || e > to || e > hourPrimeUntil || !fine.cyc[at]) continue;
        mergeEntry(b, HT_FINE, at, fine.cyc[at]);
    }
}

int findCol(const char* ref, int part)
{
    if (!ref) return -1;
    for (int i = 0; i < nCols; i++) if (cols[i].part == part && !strcmp(cols[i].ref, ref)) return i;
    return -1;
}

void freeCol(Col& c)
{
    for (int t = 0; t < HT_COUNT; t++) { free(c.d[t]); c.d[t] = nullptr; }
}

} // namespace

void historyAllocate()
{
    histLock();
    ensureTiers();
    histUnlock();
}

void historyClear()
{
    histLock();
    ensureTiers();
    for (Tier* t : TIERS) { t->head = 0; t->count = 0; resetOpen(*t->open); t->gen++; }
    dailyPrimed = false;
    hourPrimePending = false;
    histUnlock();
}

void pushHistorySample(const float* v, const bool* ok)
{
    uint32_t nowSec = uptimeSec();

    histLock();
    ensureTiers();
    int64_t aligned = alignedNow(nowSec);
    pushTier(fine, nowSec, aligned, v, ok);
    pushTier(coarse, nowSec, aligned, v, ok);   // a finished hour goes on into its day
    if (hourPrimePending && clockOffsetFromEpoch) primeHour();
    if (!dailyPrimed && clockOffsetFromEpoch) primeDaily();
    histUnlock();
}

// ---- configuration ----
void historyConfigure(const HistSpec* specs, int n)
{
    histLock();
    ensureTiers();
    // the new column list (value, then min and max with a band), data taken over from the old column of the same ref / part /
    // aggregation (rescaled when the quantity changed), else fresh
    Col* const old = cols;
    Col* fresh = (Col*)bigAlloc(HISTORY_COLS_MAX * sizeof(Col));
    if (!fresh) { histUnlock(); return; }
    memset(fresh, 0, HISTORY_COLS_MAX * sizeof(Col));
    int nn = 0;
    int map[HISTORY_COLS_MAX];   // new column -> old column it took its accumulators from, -1 = fresh
    bool usedOld[HISTORY_COLS_MAX] = {};
    auto add = [&](const HistSpec& s, int part, uint8_t agg, int src) {
        if (nn >= HISTORY_COLS_MAX) return;
        Col c;
        memset(&c, 0, sizeof c);
        strlcpy(c.ref, s.ref, sizeof c.ref);
        c.part = (uint8_t)part;
        c.agg = agg;
        c.f32 = s.f32 ? 1 : 0;
        c.step = s.f32 ? 0.0f : s.step;
        c.src = (uint8_t)src;
        int o = -1;
        for (int i = 0; i < nCols; i++) if (!usedOld[i] && old[i].part == part && old[i].agg == agg && !strcmp(old[i].ref, c.ref)) { o = i; break; }
        bool ok = true;
        const size_t cell = c.f32 ? 4 : 2;
        for (int t = 0; t < HT_COUNT && ok; t++) {
            c.d[t] = bigAlloc(TIERS[t]->capacity * cell);
            if (!c.d[t]) { ok = false; break; }
            for (size_t k = 0; k < TIERS[t]->capacity; k++) {   // gaps; the old data converts over below
                if (c.f32) ((float*)c.d[t])[k] = NAN; else ((int16_t*)c.d[t])[k] = INT16_MIN;
            }
        }
        if (!ok) { freeCol(c); return; }   // no memory: the value stays off
        if (o >= 0) {
            usedOld[o] = true;
            for (int t = 0; t < HT_COUNT; t++)
                for (size_t k = 0; k < TIERS[t]->capacity; k++) cellSet(c, t, k, cellGet(old[o], t, k));
        }
        fresh[nn] = c;
        map[nn] = o;
        nn++;
    };
    int nvOk = 0;
    for (int i = 0; i < n; i++) {
        const HistSpec& s = specs[i];
        const uint8_t agg = s.vec ? AGG_VEC : s.agg;
        const int before = nn;
        add(s, 0, agg, i);
        if (nn == before) continue;
        nvOk++;
        if (s.band) { add(s, 1, HAGG_MIN, i); add(s, 2, HAGG_MAX, i); }
    }
    (void)nvOk;
    // accumulators of the open buckets follow their column
    for (Tier* t : TIERS) {
        Acc keep[HISTORY_COLS_MAX];
        for (int i = 0; i < nn; i++) keep[i] = map[i] >= 0 ? t->open->acc[map[i]] : Acc();
        for (int i = 0; i < HISTORY_COLS_MAX; i++) t->open->acc[i] = i < nn ? keep[i] : Acc();
        t->gen++;
    }
    for (int i = 0; i < nCols; i++) freeCol(old[i]);
    memcpy(old, fresh, HISTORY_COLS_MAX * sizeof(Col));
    free(fresh);
    nCols = nn;
    nVals = n;
    histUnlock();
}

namespace {
HistRefMapFn gRefToDisk = nullptr, gRefFromDisk = nullptr;
// the column's name in a stored tier blob (until the names of step 4e are saved: the old spelling, config_migrate_views.h)
size_t diskRef(const char* ref, char* out)
{
    if (gRefToDisk) gRefToDisk(ref, out, HIST_REF_LEN); else strlcpy(out, ref, HIST_REF_LEN);
    return strlen(out);
}
}

void historySetRefMapper(HistRefMapFn toDisk, HistRefMapFn fromDisk) { gRefToDisk = toDisk; gRefFromDisk = fromDisk; }

void historyRenameRef(const char* from, const char* to)
{
    if (!from || !to || strlen(to) >= HIST_REF_LEN) return;
    histLock();
    ensureTiers();
    bool any = false;
    for (int i = 0; i < nCols; i++) if (!strcmp(cols[i].ref, from)) { strlcpy(cols[i].ref, to, sizeof cols[i].ref); any = true; }
    if (any) for (Tier* t : TIERS) t->gen++;
    histUnlock();
}

size_t historyColumnsBytes()
{
    histLock();
    ensureTiers();
    size_t n = 0;
    for (int i = 0; i < nCols; i++) n += colBytes(cols[i]);
    histUnlock();
    return n;
}

int historyColumnCount()
{
    histLock();
    ensureTiers();
    const int n = nCols;
    histUnlock();
    return n;
}

const HistoryRangeDef HISTORY_RANGES[HISTORY_RANGE_COUNT] = {
    { "24h", 86400 }, { "7d", 7 * 86400 }, { "30d", 30 * 86400 }, { "1y", 365 * 86400 },
};
const char* const HISTORY_TIER_NAMES[HT_COUNT] = { "5m", "1h", "1d" };

uint32_t historyTierBucketSec(int tier)
{
    return tier == HT_FINE ? HISTORY_FINE_BUCKET_SEC : tier == HT_HOURLY ? HISTORY_HOURLY_BUCKET_SEC : HISTORY_DAILY_BUCKET_SEC;
}
size_t historyTierCapacity(int tier)
{
    return tier == HT_FINE ? HISTORY_FINE_CAPACITY : tier == HT_HOURLY ? HISTORY_HOURLY_CAPACITY : HISTORY_DAILY_CAPACITY;
}

bool historyParseQuery(const char* range, const char* end, const char* res, HistoryQuery& q)
{
    q = HistoryQuery{};
    for (const HistoryRangeDef& r : HISTORY_RANGES)
        if (range && !strcmp(range, r.name)) { q.range = r.name; q.rangeSec = r.sec; }
    if (end && *end) {
        char* rest = nullptr;
        const long long v = strtoll(end, &rest, 10);
        if (*rest || v <= 0) return false;
        q.endEpoch = (int64_t)v;
    }
    if (res && *res) {
        for (int i = 0; i < HT_COUNT; i++) if (!strcmp(res, HISTORY_TIER_NAMES[i])) q.res = (int8_t)i;
        if (q.res < 0) return false;
    }
    return true;
}

void historyPlan(uint32_t rangeSec, uint32_t depthSec, int res, int& tier, uint32_t& group)
{
    tier = HT_DAILY;
    if (res >= 0 && res < HT_COUNT) tier = res;
    else
        for (int i = 0; i < HT_COUNT; i++)
            if ((uint64_t)historyTierCapacity(i) * historyTierBucketSec(i) >= depthSec) { tier = i; break; }
    const uint32_t bucket = historyTierBucketSec(tier);
    const uint32_t nominal = (rangeSec + bucket - 1) / bucket;
    group = (uint32_t)((nominal + HISTORY_MAX_POINTS - 1) / HISTORY_MAX_POINTS);
    if (group < 1) group = 1;
}

size_t historyRangeMaxPoints(uint32_t rangeSec)
{
    int tier;
    uint32_t group;
    historyPlan(rangeSec, rangeSec, -1, tier, group);
    size_t n = rangeSec / historyTierBucketSec(tier);
    if (n > historyTierCapacity(tier)) n = historyTierCapacity(tier);
    return (n + group - 1) / group;
}


// ---- reading for the API ----
bool historySnapshot(const HistoryQuery& q, const char* const* refs, int nRefs, HistSnapshot& out)
{
    resetInPlace(out);
    const uint32_t nowSec = uptimeSec();
    // window end as an age; a past end only with the synced clock
    uint32_t ageEnd = 0;
    int64_t epoch;
    const bool synced = epochNow(epoch);
    if (q.endEpoch && synced && q.endEpoch < epoch) {
        const int64_t a = epoch - q.endEpoch;
        ageEnd = a > 0x7FFFFFFF ? 0x7FFFFFFF : (uint32_t)a;
    }
    int tier;
    uint32_t group;
    const uint64_t depth = (uint64_t)ageEnd + q.rangeSec;
    historyPlan(q.rangeSec, depth > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)depth, q.res, tier, group);
    out.tier = tier;
    out.bucketSec = historyTierBucketSec(tier) * group;
    out.synced = synced;
    out.nowEpoch = synced ? epoch : 0;

    // the scratch of the pass (~5 KB: the open point, the downsampling and the open bucket) is not on the web task's stack
    struct Scratch { float vals[HISTORY_COLS_MAX]; Acc gacc[HISTORY_COLS_MAX]; Acc oacc[HISTORY_COLS_MAX]; };
    void* sm = bigAlloc(sizeof(Scratch));
    if (!sm) return false;
    Scratch* scr = new (sm) Scratch();
    struct Free { void* p; ~Free() { free(p); } } scratchFree{ sm };

    histLock();
    ensureTiers();
    const Tier& tr = *TIERS[tier];
    // the selected values: part-0 columns (in config order) wanted by refs, with their band columns
    int sel[HISTORY_COLS_MAX];     // selected column indices
    int selVal[HIST_VALUES_MAX][3];
    int nSel = 0, nv = 0;
    for (int i = 0; i < nCols; i++) {
        if (cols[i].part != 0 || nv >= HIST_VALUES_MAX) continue;
        bool want = nRefs <= 0;
        for (int r = 0; r < nRefs && !want; r++) want = refs[r] && !strcmp(refs[r], cols[i].ref);
        if (!want) continue;
        selVal[nv][0] = nSel; sel[nSel++] = i;
        selVal[nv][1] = selVal[nv][2] = -1;
        for (int j = 0; j < nCols; j++)
            if (cols[j].part && !strcmp(cols[j].ref, cols[i].ref)) { selVal[nv][cols[j].part] = nSel; sel[nSel++] = j; }
        nv++;
    }
    // points: an upper bound first
    size_t inWindow = 0;
    for (size_t i = 0; i < tr.count; i++) {
        const size_t at = (tr.count < tr.capacity ? 0 : tr.head);
        const uint32_t age = (uint32_t)(nowSec - tr.end[(at + i) % tr.capacity]);
        if (age >= ageEnd && age - ageEnd < q.rangeSec) inWindow++;
    }
    const size_t maxP = inWindow / (group ? group : 1) + 3;
    const size_t cells = nSel * maxP;
    float* block = (float*)bigAlloc(cells * sizeof(float) + maxP * sizeof(uint32_t) + 16);
    if (!block) { histUnlock(); return false; }
    out.mem = block;
    out.age = (uint32_t*)(block + cells);
    out.n = nv;
    for (int k = 0; k < nv; k++) {
        strlcpy(out.val[k].ref, cols[sel[selVal[k][0]]].ref, sizeof(out.val[k].ref));
        out.val[k].v = block + selVal[k][0] * maxP;
        out.val[k].mn = selVal[k][1] >= 0 ? block + selVal[k][1] * maxP : nullptr;
        out.val[k].mx = selVal[k][2] >= 0 ? block + selVal[k][2] * maxP : nullptr;
    }
    size_t np = 0;
    auto addPoint = [&](uint32_t age, const float* vals) {
        if (np >= maxP) return;
        out.age[np] = age;
        for (int s = 0; s < nSel; s++) block[s * maxP + np] = vals[s];
        np++;
    };
    float* const vals = scr->vals;
    Acc* const gacc = scr->gacc;   // downsampling: the open point (group > 1)
    bool gUsed = false;
    int64_t gKey = 0;
    uint32_t gAge = 0;
    auto flush = [&]() {
        if (!gUsed) return;
        for (int s = 0; s < nSel; s++) { vals[s] = accValue(cols[sel[s]], gacc[s]); gacc[s] = Acc(); }
        addPoint(gAge, vals);
        gUsed = false;
    };
    // Oldest-first: before the buffer first wraps, that's simply index 0; once full, head already points at the oldest
    // (next-to-overwrite) slot.
    const size_t start = (tr.count < tr.capacity) ? 0 : tr.head;
    const int64_t nowAligned = (int64_t)nowSec + clockOffset;
    const int64_t groupSec = (int64_t)tr.bucketSec * group;
    for (size_t i = 0; i < tr.count; i++) {
        const size_t at = (start + i) % tr.capacity;
        const uint32_t age = (uint32_t)(nowSec - tr.end[at]);   // modulo 2^32: restored ends may lie before the start
        if (age < ageEnd || age - ageEnd >= q.rangeSec) continue;
        if (group <= 1) {
            for (int s = 0; s < nSel; s++) vals[s] = cellGet(cols[sel[s]], tier, at);
            addPoint(age, vals);
            continue;
        }
        const int64_t key = floorDiv(nowAligned - (int64_t)age - 1, groupSec);
        if (gUsed && key != gKey) flush();
        for (int s = 0; s < nSel; s++) accAdd(gacc[s], cols[sel[s]], cellGet(cols[sel[s]], tier, at), 1);
        gUsed = true;
        gKey = key;
        gAge = age;
    }
    flush();

    if (ageEnd == 0) {
        // the open bucket as one extra, newest ("age" 0) point whenever it has at least one value, so the chart doesn't sit on
        // "no data yet" for the bucket's whole window right after boot or a clear - a live preview naturally gets more
        // representative as the bucket fills, same as any in-progress average. The open day (daily tier) is its finished
        // hours plus the open hour.
        Acc* const oacc = scr->oacc;
        for (int i = 0; i < nCols; i++) oacc[i] = tr.open->acc[i];
        if (&tr == &daily) {
            const OpenBucket& o = *daily.open;
            const OpenBucket& h = *coarse.open;
            bool inDay = false;
            if (h.started && clockOffsetFromEpoch && dailyPrimed) {
                if (o.started) inDay = (int32_t)(o.endSec - h.endSec) >= 0;
                else inDay = !daily.count || (int32_t)(h.endSec - daily.end[(daily.head + daily.capacity - 1) % daily.capacity]) > 0;
            }
            if (inDay) for (int i = 0; i < nCols; i++) accAdd(oacc[i], cols[i], accValue(cols[i], h.acc[i]), 1);
        }
        bool any = false;
        for (int s = 0; s < nSel; s++) { vals[s] = accValue(cols[sel[s]], oacc[sel[s]]); any |= isfinite(vals[s]); }
        if (any) addPoint(0, vals);
    }
    out.points = np;
    histUnlock();
    return true;
}

void historySnapshotFree(HistSnapshot& s)
{
    free(s.mem);
    resetInPlace(s);
}

// ---- consumers ----
namespace {
// Fine-tier cell of column ci closest to ageSec ago, judged by the bucket's end. Only a bucket that is at least ageSec - 5 min
// and at most ageSec + 10 min old counts: its average then covers a time at least the nominal age back (a "1 h" trend needs
// about an hour of uptime, the 3-h tendency about 3 h), and a slightly older one bridges a missing bucket (gap).
constexpr long AGO_EARLY_SEC = 300, AGO_LATE_SEC = 600;
}

bool historyRecorded(const char* ref)
{
    histLock();
    ensureTiers();
    const bool r = findCol(ref, 0) >= 0;
    histUnlock();
    return r;
}

bool historyAgo(const char* ref, uint32_t ageSec, float& v)
{
    histLock();
    ensureTiers();
    const int ci = findCol(ref, 0);
    bool found = false;
    if (ci >= 0) {
        const uint32_t nowSec = uptimeSec();
        long bestDiff = 0;
        for (size_t i = 0; i < fine.count; i++) {
            const float x = cellGet(cols[ci], HT_FINE, i);
            if (!isfinite(x)) continue;
            const long diff = (long)(uint32_t)(nowSec - fine.end[i]) - (long)ageSec;
            if (diff < -AGO_EARLY_SEC || diff > AGO_LATE_SEC) continue;
            if (!found || labs(diff) < labs(bestDiff)) { bestDiff = diff; v = x; found = true; }
        }
    }
    histUnlock();
    return found;
}

// A finished fine bucket covers the window (end - 5 min, end] and holds the sum of the cycles that ended in it. It counts only
// if that whole window lies within the requested one, so the sum never covers more than windowSec (it may miss up to one
// bucket, 5 min, at the old end). The open bucket - everything since the newest finished one - always counts.
float historySum(const char* ref, uint32_t windowSec)
{
    const uint32_t nowSec = uptimeSec();
    float sum = 0.0f;
    histLock();
    ensureTiers();
    const int ci = findCol(ref, 0);
    if (ci >= 0) {
        for (size_t k = 0; k < fine.count; k++) {   // newest first
            const size_t at = (fine.head + fine.capacity - 1 - k) % fine.capacity;
            if ((uint32_t)(nowSec - fine.end[at] + fine.bucketSec) > windowSec) break;
            const float x = cellGet(cols[ci], HT_FINE, at);
            if (isfinite(x)) sum += x;
        }
        const float o = accValue(cols[ci], fine.open->acc[ci]);
        if (isfinite(o)) sum += o;
    }
    histUnlock();
    return sum;
}

// ---- Persistence (history_store.cpp writes the blobs to NVS) ----
// Blob: "UWH" 5, u16 count, u16 bucket length in minutes (5, 60, 1440), u32 epoch at saving, u8 columns; the spine (count x u32
// wall-clock (epoch) window end instead of the uptime, u16 cycles), oldest first; per column u8 refLen, ref, u8 part, u8 agg,
// u8 enc (0 int16, 1 float32), f32 step, then `count` cells in the same order. A restore takes a column whose ref, part and
// aggregation match a configured one (rescaled when step / encoding differ). Version 4 (4.0.x: 44-byte samples) goes through
// history_migrate.cpp. Little endian (ESP32 and the host tests).
namespace {
constexpr uint8_t HISTORY_BLOB_VERSION = STORED_HISTORY_TIER_VERSION;   // storage_layout.h
constexpr size_t  BLOB_COL_FIXED = 1 + 1 + 1 + 1 + 4;                   // refLen, part, agg, enc, step

// The epoch end of the window before E (a bucket end of this run, possibly
// still on uptime windows from before the clock sync): restored windows
// end at or before it, so they never overlap this run's first window.
int64_t boundaryBefore(const Tier& t, int64_t E)
{
    const int64_t idx = windowIndex(t, E);
    int64_t b = windowEnd(t, idx - 1);
    if (b > E - (int64_t)t.bucketSec + (int64_t)windowSlack(t)) b = windowEnd(t, idx - 2);
    return b;
}
} // namespace

uint32_t historyGeneration(HistoryTier tier)
{
    histLock();
    const uint32_t g = TIERS[tier]->gen;
    histUnlock();
    return g;
}

size_t historyBlobMaxSize(HistoryTier tier)
{
    histLock();
    ensureTiers();
    const size_t cap = historyTierCapacity(tier);
    size_t n = HISTORY_BLOB_HEADER + cap * 6;
    char dr[HIST_REF_LEN];
    for (int i = 0; i < nCols; i++) if (cols[i].d[tier]) n += BLOB_COL_FIXED + diskRef(cols[i].ref, dr) + cap * (cols[i].f32 ? 4 : 2);
    histUnlock();
    return n;
}

size_t historyExport(HistoryTier tier, uint8_t* out, size_t cap)
{
    const uint32_t nowSec = uptimeSec();
    histLock();
    ensureTiers();
    alignedNow(nowSec);
    const Tier& t = *TIERS[tier];
    size_t n = 0;
    int nc = 0;
    size_t need = HISTORY_BLOB_HEADER + t.count * 6;
    char dr[HIST_REF_LEN];
    for (int i = 0; i < nCols; i++) if (cols[i].d[tier]) { nc++; need += BLOB_COL_FIXED + diskRef(cols[i].ref, dr) + t.count * (cols[i].f32 ? 4 : 2); }
    if (clockOffsetFromEpoch && t.count && out && cap >= need) {
        const uint16_t count = (uint16_t)t.count, bucketMin = (uint16_t)(t.bucketSec / 60);
        const uint32_t savedEpoch = (uint32_t)((int64_t)nowSec + clockOffset);
        out[0] = 'U'; out[1] = 'W'; out[2] = 'H'; out[3] = HISTORY_BLOB_VERSION;
        memcpy(out + 4, &count, 2);
        memcpy(out + 6, &bucketMin, 2);
        memcpy(out + 8, &savedEpoch, 4);
        out[12] = (uint8_t)nc;
        n = HISTORY_BLOB_HEADER;
        const size_t start = t.count < t.capacity ? 0 : t.head;
        for (size_t i = 0; i < t.count; i++) {
            const size_t at = (start + i) % t.capacity;
            const uint32_t e = (uint32_t)alignedOf(t.end[at]);
            memcpy(out + n, &e, 4); n += 4;
            memcpy(out + n, &t.cyc[at], 2); n += 2;
        }
        for (int c = 0; c < nCols; c++) {
            const Col& cl = cols[c];
            if (!cl.d[tier]) continue;
            const size_t rl = diskRef(cl.ref, dr);
            out[n++] = (uint8_t)rl;
            memcpy(out + n, dr, rl); n += rl;
            out[n++] = cl.part; out[n++] = cl.agg; out[n++] = cl.f32;
            memcpy(out + n, &cl.step, 4); n += 4;
            for (size_t i = 0; i < t.count; i++) {
                const size_t at = (start + i) % t.capacity;
                if (cl.f32) { memcpy(out + n, (const float*)cl.d[tier] + at, 4); n += 4; }
                else { memcpy(out + n, (const int16_t*)cl.d[tier] + at, 2); n += 2; }
            }
        }
    }
    histUnlock();
    return n;
}

StoredVersionAction historyBlobVersionAction(const uint8_t* in, size_t n)
{
    if (!in || n < 4 || in[0] != 'U' || in[1] != 'W' || in[2] != 'H') return STORED_TAKE;
    return storedVersionAction(in[3], HISTORY_BLOB_VERSION);
}

namespace {
struct BlobCol {
    const uint8_t* ref; uint8_t refLen, part, agg, enc; float step; size_t off;
};
// The header and column table of a v5 blob; false = not valid / not for this tier. cols: room for HISTORY_COLS_MAX.
bool parseBlob(HistoryTier tier, const uint8_t* in, size_t n, uint16_t& count, int& nc, BlobCol* bc)
{
    if (tier >= HT_COUNT || !in || n < HISTORY_BLOB_HEADER || in[0] != 'U' || in[1] != 'W' || in[2] != 'H' || in[3] != HISTORY_BLOB_VERSION) return false;
    uint16_t bucketMin;
    memcpy(&count, in + 4, 2);
    memcpy(&bucketMin, in + 6, 2);
    const size_t capacity = historyTierCapacity(tier);
    if (bucketMin * 60UL != historyTierBucketSec(tier) || count > capacity) return false;
    nc = in[12];
    if (nc > HISTORY_COLS_MAX) return false;
    size_t at = HISTORY_BLOB_HEADER + (size_t)count * 6;
    if (n < at) return false;
    for (int i = 0; i < nc; i++) {
        if (at + 1 > n) return false;
        BlobCol& b = bc[i];
        b.refLen = in[at];
        if (!b.refLen || b.refLen >= HIST_REF_LEN || at + BLOB_COL_FIXED + b.refLen > n) return false;
        b.ref = in + at + 1;
        b.part = in[at + 1 + b.refLen];
        b.agg = in[at + 2 + b.refLen];
        b.enc = in[at + 3 + b.refLen];
        memcpy(&b.step, in + at + 4 + b.refLen, 4);
        if (b.part > 2 || b.enc > 1 || (!b.enc && !(b.step > 0.0f))) return false;
        at += BLOB_COL_FIXED + b.refLen;
        b.off = at;
        at += (size_t)count * (b.enc ? 4 : 2);
        if (at > n) return false;
    }
    return at == n;
}
float blobCell(const uint8_t* in, const BlobCol& b, size_t i)
{
    if (b.enc) { float f; memcpy(&f, in + b.off + i * 4, 4); return f; }
    int16_t r;
    memcpy(&r, in + b.off + i * 2, 2);
    return r == INT16_MIN ? NAN : r * b.step;
}
}

bool historyBlobCheck(HistoryTier tier, const uint8_t* in, size_t n)
{
    BlobCol* bc = (BlobCol*)malloc(HISTORY_COLS_MAX * sizeof(BlobCol));
    if (!bc) return false;
    uint16_t count;
    int nc;
    const bool ok = parseBlob(tier, in, n, count, nc, bc);
    free(bc);
    return ok;
}

// Restored windows go in front of what was recorded since the start (the ring of this run), windows in between as gaps, so
// there is one entry per window; the newest `capacity` entries are kept.
int historyImport(HistoryTier tier, const uint8_t* in, size_t n)
{
    BlobCol* bc = (BlobCol*)malloc(HISTORY_COLS_MAX * sizeof(BlobCol));
    if (!bc) return -1;
    uint16_t count;
    int nb;
    if (!parseBlob(tier, in, n, count, nb, bc)) { free(bc); return -1; }
    Tier& t = *TIERS[tier];

    const uint32_t nowSec = uptimeSec();
    histLock();
    ensureTiers();
    alignedNow(nowSec);
    if (!clockOffsetFromEpoch) { histUnlock(); free(bc); return -1; }
    // which blob column feeds each configured column (same ref, part and aggregation)
    int from[HISTORY_COLS_MAX];
    for (int c = 0; c < nCols; c++) {
        from[c] = -1;
        const size_t rl = strlen(cols[c].ref);
        for (int j = 0; j < nb && from[c] < 0; j++) {
            if (bc[j].part != cols[c].part || bc[j].agg != cols[c].agg) continue;
            char br[HIST_REF_LEN];   // the blob's name, taken to the current spelling
            memcpy(br, bc[j].ref, bc[j].refLen); br[bc[j].refLen] = '\0';
            if (gRefFromDisk) { char m[HIST_REF_LEN]; gRefFromDisk(br, m, sizeof m); strlcpy(br, m, sizeof br); }
            if (strlen(br) == rl && !memcmp(br, cols[c].ref, rl)) from[c] = j;
        }
    }
    // epoch end of the last window before this run's data
    int64_t boundary;
    if (t.count) {
        const size_t start = t.count < t.capacity ? 0 : t.head;
        boundary = boundaryBefore(t, alignedOf(t.end[start]));
    } else if (t.open->started) {
        boundary = boundaryBefore(t, alignedOf(t.open->endSec));   // endSec: uptime (index may be pre-sync)
    } else {
        boundary = windowEnd(t, windowIndex(t, (int64_t)nowSec + clockOffset) - 1);
    }

    // temporary, PSRAM (bigAlloc)
    uint32_t* mEnd = (uint32_t*)bigAlloc(t.capacity * sizeof(uint32_t));
    uint16_t* mCyc = (uint16_t*)bigAlloc(t.capacity * sizeof(uint16_t));
    // where each merged entry came from: >= 0 ring index of this run, -1 a gap, <= -2 blob entry -2 - i
    int16_t* origin = (int16_t*)bigAlloc(t.capacity * sizeof(int16_t));
    float* tmp = (float*)bigAlloc(t.capacity * sizeof(float));
    if (!mEnd || !mCyc || !origin || !tmp) { free(mEnd); free(mCyc); free(origin); free(tmp); free(bc); histUnlock(); return -1; }
    auto blobEnd = [&](int i) { uint32_t e; memcpy(&e, in + HISTORY_BLOB_HEADER + (size_t)i * 6, 4); return e; };
    auto blobCyc = [&](int i) { uint16_t c; memcpy(&c, in + HISTORY_BLOB_HEADER + (size_t)i * 6 + 4, 2); return c; };
    // newest first into a temporary ring: this run's entries, gaps, restored
    size_t m = 0;
    for (size_t k = 0; k < t.count && m < t.capacity; k++) {
        const size_t at = (t.head + t.capacity - 1 - k) % t.capacity;
        origin[m] = (int16_t)at;
        mEnd[m] = t.end[at];
        mCyc[m++] = t.cyc[at];
    }
    int64_t lastRestored = INT64_MIN;
    for (int i = count - 1; i >= 0; i--) {
        if ((int64_t)blobEnd(i) <= boundary) { lastRestored = blobEnd(i); break; }
    }
    int restoredCount = 0;
    if (lastRestored != INT64_MIN) {
        const int64_t bi = windowIndex(t, boundary), li = windowIndex(t, lastRestored);
        for (int64_t g = 0; g < bi - li && m < t.capacity; g++) {
            origin[m] = -1;
            mEnd[m] = (uint32_t)(windowEnd(t, bi - g) - clockOffset);
            mCyc[m++] = 0;
        }
        for (int i = count - 1; i >= 0 && m < t.capacity; i--) {
            if ((int64_t)blobEnd(i) > boundary) continue;
            origin[m] = (int16_t)(-2 - i);
            mEnd[m] = (uint32_t)((int64_t)blobEnd(i) - clockOffset);   // uptime (may wrap: ages are modulo 2^32)
            mCyc[m++] = blobCyc(i);
            restoredCount++;
        }
    }
    if (restoredCount) {
        // the columns first (the values of this run are read from the ring positions before they move)
        for (int c = 0; c < nCols; c++) {
            if (!cols[c].d[tier]) continue;
            for (size_t i = 0; i < m; i++) {
                const int o = origin[m - 1 - i];
                float v = NAN;
                if (o >= 0) v = cellGet(cols[c], tier, (size_t)o);
                else if (o <= -2 && from[c] >= 0) v = blobCell(in, bc[from[c]], (size_t)(-2 - o));
                tmp[i] = v;
            }
            for (size_t i = 0; i < t.capacity; i++) cellSet(cols[c], tier, i, i < m ? tmp[i] : NAN);
        }
        for (size_t i = 0; i < m; i++) { t.end[i] = mEnd[m - 1 - i]; t.cyc[i] = mCyc[m - 1 - i]; }   // oldest first
        t.count = m;
        t.head = m % t.capacity;
        t.gen++;
        // the daily tier takes the restored hours over at the next cycle (primeDaily()), the open hour the restored 5-min
        // buckets (primeHour())
        if (&t != &fine) dailyPrimed = false;
        else { hourPrimePending = true; hourPrimeUntil = boundary; }
    }
    free(mEnd); free(mCyc); free(origin); free(tmp); free(bc);
    histUnlock();
    return restoredCount;
}

// ---- Removing wrong values (historyRemove(), historyExtreme()) ----
// A removed range becomes "no value" in every tier. Coarser entries are rebuilt from the finer tier's remaining entries where
// that holds their whole window; a day older than the hourly tier (35 days) or an hour older than the 5-min tier (24 h) cannot
// be rebuilt and loses the value entirely. Uses no local-time functions (the daily windows come from the neighbouring
// entries): the web task calls it, TZ is only changed on the main task.
namespace {
// The entries of a tier, oldest first: the ring index and the window (st, e] on the aligned clock. Daily windows run from the
// previous entry's end.
template <typename F>
void eachEntry(const Tier& t, F fn)
{
    const size_t start = t.count < t.capacity ? 0 : t.head;
    int64_t prevEnd = 0;
    for (size_t i = 0; i < t.count; i++) {
        const size_t at = (start + i) % t.capacity;
        const int64_t e = alignedOf(t.end[at]);
        const int64_t st = t.localDays ? (i ? prevEnd : e - (int64_t)t.bucketSec) : e - (int64_t)t.bucketSec;
        prevEnd = e;
        if (!fn(at, st, e)) return;
    }
}

// Whole windows of `t` (st .. e) lie within the entries of `finer`
bool covers(const Tier& finer, int64_t st, int64_t e)
{
    if (!finer.count) return false;
    const size_t first = finer.count < finer.capacity ? 0 : finer.head;
    const size_t last = (finer.head + finer.capacity - 1) % finer.capacity;
    return alignedOf(finer.end[first]) - (int64_t)finer.bucketSec <= st && alignedOf(finer.end[last]) >= e;
}

// finer entries ending in (st, e] into the accumulators of the columns ci[0..nc) (weight: their cycles for the 5-min tier into
// an hour, else 1); skip: entries up to that end are left out (primeHour() has not taken them over yet)
void rebuildCols(Acc* const* tgt, const int* ci, int nc, const Tier& finer, bool weighted, int64_t st, int64_t e, int64_t skipUntil = INT64_MIN)
{
    eachEntry(finer, [&](size_t at, int64_t, int64_t fe) {
        if (fe <= st || fe <= skipUntil) return true;
        if (fe > e) return false;
        const uint16_t w = weighted ? finer.cyc[at] : 1;
        if (!w) return true;
        for (int k = 0; k < nc; k++) accAdd(*tgt[k], cols[ci[k]], cellGet(cols[ci[k]], finer.id, at), w);
        return true;
    });
}

// One tier's finished entries overlapping [from, to]. finerChanged: the finer tier lost values in this call, so a covered entry
// is rebuilt (else it stays as it is).
int removeInTier(Tier& t, const Tier* finer, bool finerChanged, int64_t from, int64_t to, const int* ci, int nc)
{
    int changed = 0;
    eachEntry(t, [&](size_t at, int64_t st, int64_t e) {
        if (e <= from || st >= to) return true;
        float before[3], after[3];
        for (int k = 0; k < nc; k++) before[k] = cellGet(cols[ci[k]], t.id, at);
        if (finer && covers(*finer, st, e)) {
            if (!finerChanged) return true;
            Acc acc[3];
            Acc* tgt[3] = { &acc[0], &acc[1], &acc[2] };
            rebuildCols(tgt, ci, nc, *finer, finer == &fine, st, e);
            for (int k = 0; k < nc; k++) cellSet(cols[ci[k]], t.id, at, accValue(cols[ci[k]], acc[k]));
        } else {
            for (int k = 0; k < nc; k++) cellSet(cols[ci[k]], t.id, at, NAN);
        }
        bool diff = false;
        for (int k = 0; k < nc; k++) {
            after[k] = cellGet(cols[ci[k]], t.id, at);
            diff |= (isfinite(before[k]) != isfinite(after[k])) || (isfinite(before[k]) && before[k] != after[k]);
        }
        if (diff) changed++;
        return true;
    });
    if (changed) t.gen++;
    return changed;
}

int colsOf(const char* ref, int ci[3])
{
    int nc = 0;
    for (int part = 0; part < 3; part++) { const int c = findCol(ref, part); if (c >= 0) ci[nc++] = c; }
    return nc;
}
} // namespace

int historyRemove(const char* ref, int64_t from, int64_t to)
{
    histLock();
    ensureTiers();
    alignedNow(uptimeSec());
    int total = -1;
    if (clockOffsetFromEpoch) {
        int ci[3];
        const int nc = colsOf(ref, ci);
        total = -2;
        if (nc > 0) {
            total = 0;
            if (from > to) { histUnlock(); return 0; }
            const int f = removeInTier(fine, nullptr, false, from, to, ci, nc);
            const int h = removeInTier(coarse, &fine, f > 0, from, to, ci, nc);
            const int d = removeInTier(daily, &coarse, h > 0, from, to, ci, nc);
            total = f + h + d;

            // the open buckets: the values of the range out of them
            OpenBucket& fo = *fine.open;
            if (fo.started) {
                const int64_t e = alignedOf(fo.endSec);
                if (e > from && e - (int64_t)fine.bucketSec < to) for (int k = 0; k < nc; k++) fo.acc[ci[k]] = Acc();
            }
            OpenBucket& ho = *coarse.open;
            if (ho.started) {
                const int64_t e = alignedOf(ho.endSec), st = e - (int64_t)coarse.bucketSec;
                if (e > from && st < to) {
                    // the open hour is its cycles so far: back from the (cleaned) 5-min entries and the open 5-min bucket
                    Acc* tgt[3];
                    for (int k = 0; k < nc; k++) { ho.acc[ci[k]] = Acc(); tgt[k] = &ho.acc[ci[k]]; }
                    rebuildCols(tgt, ci, nc, fine, true, st, e, hourPrimePending ? hourPrimeUntil : INT64_MIN);
                    if (fo.started && alignedOf(fo.endSec) > st && alignedOf(fo.endSec) <= e && fo.cycles)
                        for (int k = 0; k < nc; k++)
                            accAdd(ho.acc[ci[k]], cols[ci[k]], accValue(cols[ci[k]], fo.acc[ci[k]]), (uint32_t)(fo.cycles > 0xFFFF ? 0xFFFF : fo.cycles));
                }
            }
            OpenBucket& dopen = *daily.open;
            if (dopen.started && dailyPrimed) {
                const int64_t e = alignedOf(dopen.endSec);
                const int64_t st = daily.count ? alignedOf(daily.end[(daily.head + daily.capacity - 1) % daily.capacity]) : e - 90000;
                if (e > from && st < to) {
                    Acc* tgt[3];
                    for (int k = 0; k < nc; k++) { dopen.acc[ci[k]] = Acc(); tgt[k] = &dopen.acc[ci[k]]; }
                    rebuildCols(tgt, ci, nc, coarse, false, st, e);
                }
            }
        }
    }
    histUnlock();
    return total;
}

bool historyExtreme(const char* ref, bool wantMax, int64_t from, int64_t to, float& v, int64_t& t)
{
    histLock();
    ensureTiers();
    const int64_t nowAligned = alignedNow(uptimeSec());
    bool found = false;
    int ci = findCol(ref, wantMax ? 2 : 1);   // the band's column, else the value's own
    if (ci < 0) ci = findCol(ref, 0);
    if (ci >= 0 && clockOffsetFromEpoch) {
        auto consider = [&](float x, int64_t e) {
            if (e <= from || e > to || !isfinite(x)) return;
            if (!found || (wantMax ? x > v : x < v)) { v = x; t = e; found = true; }
        };
        // the finest tier reaching back to `from` - or, on a young node, back as far as any tier does
        int64_t oldest[HT_COUNT], global = INT64_MAX;
        for (int i = 0; i < HT_COUNT; i++) {
            const Tier& tr = *TIERS[i];
            oldest[i] = INT64_MAX;
            if (!tr.count) continue;
            const size_t first = tr.count < tr.capacity ? 0 : tr.head;
            oldest[i] = alignedOf(tr.end[first]) - (int64_t)tr.bucketSec;
            if (oldest[i] < global) global = oldest[i];
        }
        const int64_t want = from > global ? from : global;
        int tier = HT_DAILY;
        for (int i = 0; i < HT_COUNT; i++) if (oldest[i] != INT64_MAX && oldest[i] <= want) { tier = i; break; }
        const Tier& tr = *TIERS[tier];
        eachEntry(tr, [&](size_t at, int64_t, int64_t e) { consider(cellGet(cols[ci], tier, at), e); return e <= to; });
        // the open buckets (the open day also holds nothing of the open hour): end = now at the latest
        auto openOne = [&](const OpenBucket& b) {
            if (!b.started) return;
            const int64_t e = alignedOf(b.endSec);
            consider(accValue(cols[ci], b.acc[ci]), e < nowAligned ? e : nowAligned);
        };
        openOne(*tr.open);
        if (tier == HT_DAILY && dailyPrimed) openOne(*coarse.open);
    }
    histUnlock();
    return found;
}
