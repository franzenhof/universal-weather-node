#include "counter_store.h"
#include "psram.h"
#include "rf_sensors.h"
#include "time_source.h"
#include <Arduino.h>
#include <math.h>
#include <mutex>
#include "locks.h"
#include "reset_in_place.h"
#include <new>
#include <stdlib.h>
#include <string.h>

volatile bool gCounterStoreDirty = false;

namespace {
std::mutex ctMutex;   // leaf
CtEntry*   tab = nullptr;
constexpr uint8_t HEAT_MAX_STEP = 50;          // = rfHeatCountStep()
constexpr float   RATE_WINDOW_SEC = 300.0f;    // the rain rate rule: over at least 5 minutes (main.cpp RAIN_RATE_MIN_MS)
constexpr float   RATE_MIN_SEC = 60.0f;        // less observed than this: no rate yet

CtEntry* table()
{
    if (!tab) {
        void* p = bigAlloc(sizeof(CtEntry) * CT_MAX);
        if (!p) return nullptr;
        memset(p, 0, sizeof(CtEntry) * CT_MAX);
        tab = static_cast<CtEntry*>(p);
    }
    return tab;
}

CtEntry* find(const char* iid, const char* key)   // under ctMutex
{
    CtEntry* t = table();
    if (!t || !iid || !iid[0] || !key) return nullptr;
    for (int i = 0; i < CT_MAX; i++) if (t[i].iid[0] && !strcmp(t[i].iid, iid) && !strcmp(t[i].key, key)) return &t[i];
    return nullptr;
}

CtEntry* get(const char* iid, const char* key, CtFeed feed)   // under ctMutex; creates; nullptr = full / bad
{
    if (CtEntry* e = find(iid, key)) return e;
    CtEntry* t = table();
    if (!t || !iid || !iid[0] || !key || !key[0] || strlen(key) >= VP_KEY_LEN) return nullptr;
    for (int i = 0; i < CT_MAX; i++)
        if (!t[i].iid[0]) {
            t[i] = CtEntry();
            strlcpy(t[i].iid, iid, sizeof t[i].iid);
            strlcpy(t[i].key, key, sizeof t[i].key);
            t[i].feed = feed;
            return &t[i];
        }
    return nullptr;
}

// An increase into the entry: pend, total, the periods (rolled to the date first)
void addIncrease(CtEntry& e, float inc, const CtClock& c)
{
    if (!(inc > 0.0f) || !isfinite(inc)) return;
    if (c.known) cpRoll(e.per, c.lt);
    e.pend += inc;
    e.total += inc;
    cpAdd(e.per, inc, c.known, c.epoch);
    gCounterStoreDirty = true;
}

float rateOf(const CtEntry& e)
{
    const float sec = e.rPrevSec + e.rCurSec;
    if (sec < RATE_MIN_SEC) return NAN;
    return (e.rPrevInc + e.rCurInc) / sec * 3600.0f;
}

void putU32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
uint32_t getU32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
void putF(uint8_t* p, float f) { uint32_t v; memcpy(&v, &f, 4); putU32(p, v); }
float getF(const uint8_t* p) { const uint32_t v = getU32(p); float f; memcpy(&f, &v, 4); return f; }
void putD(uint8_t* p, double d) { uint64_t v; memcpy(&v, &d, 8); putU32(p, (uint32_t)v); putU32(p + 4, (uint32_t)(v >> 32)); }
double getD(const uint8_t* p) { const uint64_t v = (uint64_t)getU32(p) | (uint64_t)getU32(p + 4) << 32; double d; memcpy(&d, &v, 8); return d; }

bool plausible(const CtEntry& e)
{
    auto okF = [](float v) { return isfinite(v) && v >= 0.0f && v < 1.0e9f; };
    const CounterPeriods& c = e.per;
    return lsIsInternalId(e.iid) && e.key[0] && e.feed <= CTF_INCREASE && isfinite(e.total) && e.total >= 0.0 && isfinite(e.lastRaw) &&
           okF(c.today) && okF(c.yesterday) && okF(c.p.weekMm) && okF(c.p.monthMm) && okF(c.p.yearMm) && okF(c.pending) && c.lastEpoch >= 0;
}
} // namespace

CtClock ctClockOfYmd(int32_t ymd)
{
    CtClock c;
    if (!ymd) return c;
    const int32_t days = ymdDayNumber(ymd);
    time_t t = (time_t)days * 86400 + 12 * 3600;   // noon of that day (UTC): the calendar fields of the date
    struct tm u;
    gmtime_r(&t, &u);
    c.lt = u;
    c.known = true;
    c.epoch = (int64_t)t;
    return c;
}

__attribute__((weak)) CtClock ctClockNow() { return CtClock(); }

bool ctFeedReading(const char* iid, const char* key, uint32_t wrap, float cur, const CtClock& c, float factor, float offset)
{
    if (!isfinite(cur)) return false;
    LeafLock g(ctMutex);
    CtEntry* e = get(iid, key, CTF_READING);
    if (!e || e->feed != CTF_READING) return false;
    CounterStep s;
    s.last = e->lastRaw;
    s.have = e->rawKnown;
    float inc = 0.0f;
    const bool counted = ctStep(s, cur, wrap, inc, factor, offset);
    if (!e->rawKnown || e->lastRaw != cur) gCounterStoreDirty = true;
    e->lastRaw = s.last;
    e->rawKnown = true;
    e->totalKnown = true;
    e->wraps = wrap != 0;
    if (counted) addIncrease(*e, inc, c);
    return true;
}

float ctRestartCapMm(float minutesSinceSave)
{
    const float scaled = 2.0f * minutesSinceSave;
    return scaled > 5.0f ? scaled : 5.0f;
}

namespace {
// A ★ sensor's entry of a radio ID, "" = not ★ (logical sensor table under its own lock)
bool internalIdOf(uint32_t radioId, char out[LS_INTERNAL_ID_LEN + 1])
{
    LogicalSensor e;
    if (!lsGetBySourceId(radioId, e)) return false;
    memcpy(out, e.internalId, LS_INTERNAL_ID_LEN + 1);
    return true;
}
uint32_t gSavedEpoch = 0;   // unix s of the last save (the restart catch-up of the rain)
} // namespace

void ctRadioRain(RfSensorReading& r, float deltaMm, bool first, float factor)
{
    char iid[LS_INTERNAL_ID_LEN + 1];
    if (!internalIdOf(r.id, iid)) { r.hasRainNode = false; return; }
    const CtClock c = ctClockNow();
    float cap = ctRestartCapMm(-1.0f);
    {
        LeafLock g(ctMutex);
        if (first && gSavedEpoch && c.known && c.epoch > (int64_t)gSavedEpoch) cap = ctRestartCapMm((c.epoch - gSavedEpoch) / 60.0f);
    }
    LeafLock g(ctMutex);
    CtEntry* e = get(iid, "rain", CTF_INCREASE);
    if (!e) return;
    e->feed = CTF_INCREASE;
    const float rawMm = r.rainTotalMm;
    const bool sameSensor = e->rawKnown && e->radioId == r.id;
    float inc = 0.0f;
    if (!e->totalKnown) { e->total = rawMm; e->totalKnown = true; gCounterStoreDirty = true; }   // the start: the sensor's own counter
    else if (!first) inc = deltaMm;
    else if (sameSensor && rawMm > e->lastRaw && rawMm - e->lastRaw <= cap) inc = (rawMm - e->lastRaw) * factor;   // rain while the node was down, corrected like the live increases
    else if (first) gCounterStoreDirty = true;
    addIncrease(*e, inc, c);
    if (e->radioId != r.id || e->lastRaw != rawMm || !e->rawKnown) gCounterStoreDirty = true;
    e->radioId = r.id;
    e->lastRaw = rawMm;
    e->rawKnown = true;
    r.hasRainNode = true;
    r.rainNodeMm = (float)e->total;
}

void ctRadioHeat(RfSensorReading& r)
{
    if (!r.hasHeatCount) return;
    char iid[LS_INTERNAL_ID_LEN + 1];
    if (!internalIdOf(r.id, iid)) return;
    const CtClock c = ctClockNow();
    LeafLock g(ctMutex);
    CtEntry* e = get(iid, "heat", CTF_INCREASE);
    if (!e) return;
    e->feed = CTF_INCREASE;
    const uint8_t raw = r.heatRaw;
    const bool sameSensor = e->rawKnown && e->radioId == r.id;
    if (!e->totalKnown) { e->total = raw; e->totalKnown = true; gCounterStoreDirty = true; }
    else if (sameSensor) {
        const uint8_t d = (uint8_t)(raw - (uint8_t)e->lastRaw);   // 8-bit wrap
        if (d <= HEAT_MAX_STEP) addIncrease(*e, (float)d, c);     // more = the sensor restarted: not counted
    }
    if (e->radioId != r.id || (uint8_t)e->lastRaw != raw || !e->rawKnown) gCounterStoreDirty = true;
    e->radioId = r.id;
    e->lastRaw = raw;
    e->rawKnown = true;
    r.heatCount = (uint32_t)(e->total + 0.5);
}

void ctTick(uint32_t nowSec, const CtClock& c)
{
    LeafLock g(ctMutex);
    CtEntry* t = table();
    if (!t) return;
    for (int i = 0; i < CT_MAX; i++) {
        CtEntry& e = t[i];
        if (!e.iid[0]) continue;
        e.delta = e.pend;
        e.pend = 0.0f;
        e.deltaValid = e.rawKnown && e.totalKnown;
        if (e.lastTickSec && nowSec > e.lastTickSec && nowSec - e.lastTickSec <= 3600) {
            const float dt = (float)(nowSec - e.lastTickSec);
            e.rCurInc += e.delta;
            e.rCurSec += dt;
            if (e.rCurSec >= RATE_WINDOW_SEC) { e.rPrevInc = e.rCurInc; e.rPrevSec = e.rCurSec; e.rCurInc = e.rCurSec = 0.0f; }
        } else if (e.lastTickSec) {   // a long pause: start the rate over
            e.rPrevInc = e.rPrevSec = e.rCurInc = e.rCurSec = 0.0f;
        }
        e.lastTickSec = nowSec;
        if (c.known && cpRoll(e.per, c.lt)) gCounterStoreDirty = true;
    }
}

CtResult ctRead(const char* iid, const char* key, ViewId view, float& v)
{
    CtEntry e;
    {
        LeafLock g(ctMutex);
        const CtEntry* p = find(iid, key);
        if (!p || !p->totalKnown) return CTR_NO_ENTRY;
        e = *p;
    }
    switch (view) {
        case VW_TOTAL: v = (float)e.total; return CTR_OK;
        case VW_DELTA: if (!e.deltaValid) return CTR_NO_VALUE; v = e.delta; return CTR_OK;
        case VW_RATE: { const float r = rateOf(e); if (!isfinite(r)) return CTR_NO_VALUE; v = r; return CTR_OK; }
        case VW_LAST: return cpView(e.per, VW_LAST, v) ? CTR_OK : CTR_NO_VALUE;
        case VW_TODAY: case VW_YESTERDAY: case VW_WEEK: case VW_MONTH: case VW_YEAR: {
            const CtClock c = ctClockNow();
            if (!c.known) return CTR_CLOCK;
            cpRoll(e.per, c.lt);   // on the copy: a read just after midnight shows today = 0, yesterday = the old today
            return cpView(e.per, view, v) ? CTR_OK : CTR_NO_VALUE;
        }
        default: return CTR_NO_VALUE;
    }
}

bool ctDelta(const char* iid, const char* key, float& inc)
{
    LeafLock g(ctMutex);
    const CtEntry* p = find(iid, key);
    if (!p || !p->deltaValid) return false;
    inc = p->delta;
    return true;
}

bool ctHas(const char* iid, const char* key)
{
    LeafLock g(ctMutex);
    return find(iid, key) != nullptr;
}

bool ctGet(const char* iid, const char* key, CtEntry& out)
{
    LeafLock g(ctMutex);
    const CtEntry* p = find(iid, key);
    if (!p) return false;
    out = *p;
    return true;
}

bool ctLastEpoch(const char* iid, const char* key, int64_t& epoch)
{
    LeafLock g(ctMutex);
    const CtEntry* p = find(iid, key);
    if (!p || p->per.lastEpoch <= 0) return false;
    epoch = p->per.lastEpoch;
    return true;
}

bool ctSetTotal(const char* iid, const char* key, double total)
{
    LeafLock g(ctMutex);
    CtEntry* e = get(iid, key, CTF_INCREASE);
    if (!e) return false;
    e->total = total;
    e->totalKnown = true;
    gCounterStoreDirty = true;
    return true;
}

bool ctGetRain(const char* iid, float& mm)
{
    CtEntry e;
    if (!ctGet(iid, "rain", e) || !e.totalKnown) return false;
    mm = (float)e.total;
    return true;
}

bool ctGetHeat(const char* iid, uint32_t& n)
{
    CtEntry e;
    if (!ctGet(iid, "heat", e) || !e.totalKnown) return false;
    n = (uint32_t)(e.total + 0.5);
    return true;
}

bool ctSetRain(const char* iid, float mm) { return ctSetTotal(iid, "rain", mm); }
bool ctSetHeat(const char* iid, uint32_t n) { return ctSetTotal(iid, "heat", (double)n); }

bool ctPrune(const LogicalSensorTable& lt)
{
    LeafLock g(ctMutex);
    CtEntry* t = table();
    bool dropped = false;
    for (int i = 0; t && i < CT_MAX; i++)
        if (t[i].iid[0] && lsFindByInternalId(lt, t[i].iid) < 0) { t[i] = CtEntry(); dropped = true; }
    if (dropped) gCounterStoreDirty = true;
    return dropped;
}

// record: iid[8] key[24] feed[1] flags[1] radioId[4] lastRaw[4] total[8] | ymd prevYmd today yesterday weekKey monthKey yearKey
// weekMm monthMm yearMm pending (4 each) lastEpoch[8]
size_t ctPack(uint8_t* out, size_t len, uint32_t savedEpoch)
{
    static_assert(LS_INTERNAL_ID_LEN + 1 == 8 && VP_KEY_LEN == 24, "record layout");
    if (len < 6) return 0;
    LeafLock g(ctMutex);
    size_t n = 6;
    uint8_t count = 0;
    const CtEntry* t = table();
    for (int i = 0; t && i < CT_MAX; i++) {
        const CtEntry& e = t[i];
        if (!e.iid[0] || !e.totalKnown) continue;
        if (n + CT_RECORD_BYTES > len) return 0;
        uint8_t* p = out + n;
        memset(p, 0, CT_RECORD_BYTES);
        memcpy(p, e.iid, strlen(e.iid));
        memcpy(p + 8, e.key, strlen(e.key));
        p[32] = e.feed;
        p[33] = (e.rawKnown ? 1 : 0) | (e.totalKnown ? 2 : 0) | (e.wraps ? 4 : 0);
        putU32(p + 34, e.radioId);
        putF(p + 38, e.lastRaw);
        putD(p + 42, e.total);
        const CounterPeriods& c = e.per;
        putU32(p + 50, (uint32_t)c.ymd); putU32(p + 54, (uint32_t)c.prevYmd);
        putF(p + 58, c.today); putF(p + 62, c.yesterday);
        putU32(p + 66, (uint32_t)c.p.weekKey); putU32(p + 70, (uint32_t)c.p.monthKey); putU32(p + 74, (uint32_t)c.p.yearKey);
        putF(p + 78, c.p.weekMm); putF(p + 82, c.p.monthMm); putF(p + 86, c.p.yearMm);
        putF(p + 90, c.pending);
        putU32(p + 94, (uint32_t)((uint64_t)c.lastEpoch & 0xFFFFFFFFu)); putU32(p + 98, (uint32_t)((uint64_t)c.lastEpoch >> 32));
        n += CT_RECORD_BYTES;
        count++;
    }
    out[0] = 0;   // the version byte: written by the caller (STORED_COUNTER_STORE_VERSION)
    out[1] = count;
    putU32(out + 2, savedEpoch);
    return n;
}

namespace {
// The payload into fresh[CT_MAX] (zeroed by the caller); false = damaged.
bool decodeInto(const uint8_t* payload, size_t len, CtEntry* fresh)
{
    if (len < 5) return false;
    const uint8_t count = payload[0];
    if (count > CT_MAX || len != 5 + (size_t)count * CT_RECORD_BYTES) return false;
    bool ok = true;
    for (int i = 0; i < count && ok; i++) {
        const uint8_t* p = payload + 5 + (size_t)i * CT_RECORD_BYTES;
        CtEntry& e = fresh[i];
        memcpy(e.iid, p, LS_INTERNAL_ID_LEN);
        memcpy(e.key, p + 8, VP_KEY_LEN - 1);
        e.feed = p[32];
        e.rawKnown = p[33] & 1;
        e.totalKnown = p[33] & 2;
        e.wraps = p[33] & 4;
        e.radioId = getU32(p + 34);
        e.lastRaw = getF(p + 38);
        e.total = getD(p + 42);
        CounterPeriods& c = e.per;
        c.ymd = (int32_t)getU32(p + 50); c.prevYmd = (int32_t)getU32(p + 54);
        c.today = getF(p + 58); c.yesterday = getF(p + 62);
        c.p.weekKey = (int32_t)getU32(p + 66); c.p.monthKey = (int32_t)getU32(p + 70); c.p.yearKey = (int32_t)getU32(p + 74);
        c.p.weekMm = getF(p + 78); c.p.monthMm = getF(p + 82); c.p.yearMm = getF(p + 86);
        c.pending = getF(p + 90);
        c.lastEpoch = (int64_t)((uint64_t)getU32(p + 94) | (uint64_t)getU32(p + 98) << 32);
        ok = plausible(e);
        for (int j = 0; ok && j < i; j++) ok = strcmp(fresh[j].iid, e.iid) || strcmp(fresh[j].key, e.key);
        if (e.feed == CTF_READING && e.wraps) e.rawKnown = false;   // a wrapping counter (strikes) starts from a new baseline: the rise while the node was off is not known
    }
    return ok;
}
}  // namespace

bool ctCheck(const uint8_t* payload, size_t len)
{
    CtEntry* fresh = static_cast<CtEntry*>(malloc(sizeof(CtEntry) * CT_MAX));
    if (!fresh) return false;
    memset(fresh, 0, sizeof(CtEntry) * CT_MAX);
    const bool ok = decodeInto(payload, len, fresh);
    free(fresh);
    return ok;
}

bool ctUnpack(const uint8_t* payload, size_t len, uint32_t* savedEpoch)
{
    CtEntry* fresh = static_cast<CtEntry*>(malloc(sizeof(CtEntry) * CT_MAX));
    if (!fresh) return false;
    memset(fresh, 0, sizeof(CtEntry) * CT_MAX);
    bool ok = decodeInto(payload, len, fresh);
    if (ok) {
        LeafLock g(ctMutex);
        CtEntry* t = table();
        if (!t) ok = false;
        else {
            memcpy(t, fresh, sizeof(CtEntry) * CT_MAX);
            if (savedEpoch) *savedEpoch = getU32(payload + 1);
            gSavedEpoch = getU32(payload + 1);
        }
    }
    free(fresh);
    return ok;
}

void ctLegacyExport(SensorTotals& out, uint32_t savedEpoch)
{
    resetInPlace(out);
    out.savedEpoch = savedEpoch;
    LeafLock g(ctMutex);
    const CtEntry* t = table();
    for (int i = 0; t && i < CT_MAX; i++) {
        const CtEntry& e = t[i];
        if (!e.iid[0] || !e.totalKnown || e.feed != CTF_INCREASE) continue;
        const bool rain = !strcmp(e.key, "rain"), heat = !strcmp(e.key, "heat");
        if (!rain && !heat) continue;
        SensorTotal* c = stGet(out, e.iid);
        if (!c) continue;
        if (rain) { c->hasRain = true; c->rainRawKnown = e.rawKnown; c->rainMm = (float)e.total; c->rainRawMm = e.lastRaw; if (e.radioId) c->radioId = e.radioId; }
        else      { c->hasHeat = true; c->heatRawKnown = e.rawKnown; c->heat = (uint32_t)(e.total + 0.5); c->heatRaw = (uint8_t)e.lastRaw; if (!c->radioId) c->radioId = e.radioId; }
    }
}

bool ctLegacyImport(const SensorTotals& in)
{
    LeafLock g(ctMutex);
    bool changed = false;
    auto take = [&](const char* iid, const char* key, bool has, bool rawKnown, double total, float raw, uint32_t radioId) {
        if (!has) return;
        if (find(iid, key)) return;
        CtEntry* e = get(iid, key, CTF_INCREASE);
        if (!e) return;
        e->feed = CTF_INCREASE;
        e->total = total;
        e->totalKnown = true;
        e->rawKnown = rawKnown;
        e->lastRaw = raw;
        e->radioId = radioId;
        changed = true;
    };
    for (const SensorTotal& c : in.t) {
        if (!c.internalId[0]) continue;
        take(c.internalId, "rain", c.hasRain, c.rainRawKnown, (double)c.rainMm, c.rainRawMm, c.radioId);
        take(c.internalId, "heat", c.hasHeat, c.heatRawKnown, (double)c.heat, (float)c.heatRaw, c.radioId);
    }
    if (changed) gCounterStoreDirty = true;
    return changed;
}

void ctClearAll()
{
    LeafLock g(ctMutex);
    if (tab) memset(tab, 0, sizeof(CtEntry) * CT_MAX);
    gCounterStoreDirty = false;
    gSavedEpoch = 0;
}
