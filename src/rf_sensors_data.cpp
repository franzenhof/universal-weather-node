// Latest wireless-sensor values (filled by rf_sensors.cpp). Kept in its own
// file without RadioLib so the JSON/telemetry host tests can link it.
#include "rf_sensors.h"
#include "rf_table.h"
#include "seqlock.h"
#include "psram.h"
#include "counter_store.h"
#include "computed.h"
#include "rf_schedule.h"
#include "VevorDecoder.h"
#include "config.h"
#include "globals.h"
#include "calibration.h"
#include "rf_stats.h"
#include "rf_names.h"
#include "rf_minrssi.h"
#include "lsensors.h"
#include "value_read.h"
#include "value_pool.h"
#include "value_meta.h"
#include <string.h>
#include <new>
#include <stdlib.h>
#include <math.h>
#include "davis_diag.h"
#include "rf_idmap.h"
#include "locks.h"
#include <mutex>
#include <atomic>

// ---- the table (rf_table.h): file-static, one SeqBox per entry, in the PSRAM when there is one ----
namespace {
typedef SeqBox<RfSensorReading> RfEntry;
RfEntry* allocTable()
{
    void* p = bigAlloc(sizeof(RfEntry) * RF_MAX_SENSORS);   // PSRAM (internal RAM without)
    if (!p) p = malloc(sizeof(RfEntry) * RF_MAX_SENSORS);
    if (!p) abort();   // 9 KB at boot
    memset(p, 0, sizeof(RfEntry) * RF_MAX_SENSORS);
    RfEntry* t = static_cast<RfEntry*>(p);
    for (int i = 0; i < RF_MAX_SENSORS; i++) { RfEntry::Write w(t[i]); *w = RfSensorReading(); }   // the defaults (proto, batteryOk ...)
    return t;
}
RfEntry* tab() { static RfEntry* const t = allocTable(); return t; }   // thread-safe first use
static_assert(sizeof(Config::rfIgnore) >= RF_MAX_SENSORS * 10 + 1, "every hidden ID must fit the stored list");
static_assert(RF_STATS_MAX >= RF_MAX_SENSORS, "every sensor of the radio table must find a rain / lightning statistics entry");
inline bool inRange(int idx) { return idx >= 0 && idx < RF_MAX_SENSORS; }
// writer side (the loop task): the entry without a copy
const RfSensorReading& now_(int idx) { return tab()[idx].peek(); }
}
// Device: the table's one writer is the loop task (rf_sensors.cpp checks the task); the host has no task.
__attribute__((weak)) void rfWriterTaskCheck() {}

#ifdef UWN_HOST_TEST_ACCESS
RfSensorReading& rfTestEntry(int idx) { return const_cast<RfSensorReading&>(tab()[idx].peek()); }
namespace { void publishMain(const RfSensorReading&, uint8_t, bool, uint32_t, bool); void publishExtras(const RfSensorReading&, uint32_t, bool); }
void rfTestPublish(int idx)
{
    const RfSensorReading& r = tab()[idx].peek();
    if (!r.used) return;
    const bool rcv = rfStateOf(r.id) != RF_STATE_MINE;
    publishExtras(r, (uint32_t)r.lastMs, rcv);
    const struct { uint8_t bit; bool has; unsigned long ms; } f[] = {
        { RF_VAL_TEMP, r.hasTemp, r.tempMs }, { RF_VAL_HUM, r.hasHumidity, r.humMs }, { RF_VAL_PRESS, r.hasPressure, r.pressMs },
        { RF_VAL_WIND, r.hasWind, r.windMs }, { RF_VAL_UV, r.hasUv, r.uvMs }, { RF_VAL_LIGHT, r.hasLight, r.lightMs } };
    for (const auto& x : f) if (x.has) publishMain(r, x.bit, false, (uint32_t)x.ms, rcv);
    if (r.hasRain) publishMain(r, 0, true, (uint32_t)r.rainMs, rcv);
}
#endif

int rfIndexOf(uint32_t id)
{
    if (!id) return -1;
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (rfIdAt(i) == id) return i;
    return -1;
}
bool rfRead(int idx, RfSensorReading& out)
{
    if (!inRange(idx)) return false;
    return tab()[idx].read(out) && out.used;
}
const SeqBox<RfSensorReading>* rfEntryOf(uint32_t id)
{
    const int i = rfIndexOf(id);
    return i < 0 ? nullptr : &tab()[i];
}
bool rfReadById(uint32_t id, RfSensorReading& out, int* idx)
{
    const int i = rfIndexOf(id);
    if (i < 0 || !rfRead(i, out) || out.id != id) return false;   // taken over between the two steps: not found
    if (idx) *idx = i;
    return true;
}
uint32_t rfIdAt(int idx)
{
    uint32_t id = 0;
    if (!inRange(idx)) return 0;
    if (!tab()[idx].readWith([&](const RfSensorReading& r) { id = r.used ? r.id : 0; })) return 0;
    return id;
}
bool rfUsed(int idx)
{
    bool used = false;
    return inRange(idx) && tab()[idx].readWith([&](const RfSensorReading& r) { used = r.used; }) && used;
}
int rfUsedCount() { int n = 0; for (int i = 0; i < RF_MAX_SENSORS; i++) n += rfUsed(i); return n; }
void rfWrite(int idx, const RfSensorReading& r)
{
    if (!inRange(idx)) return;
    rfWriterTaskCheck();
    RfEntry::Write w(tab()[idx]);
    *w = r;
}
RfWriter::RfWriter(int idx) : idx_(idx), r_(inRange(idx) ? now_(idx) : RfSensorReading()) {}
void RfWriter::commit() { rfWrite(idx_, r_); done_ = true; }
RfBox::RfBox()
{
    void* m = bigAlloc(sizeof(RfSensorReading));
    if (!m) m = malloc(sizeof(RfSensorReading));
    if (!m) abort();
    p_ = new (m) RfSensorReading();
}
RfBox::~RfBox() { free(p_); }
void rfClearAll() { for (int i = 0; i < RF_MAX_SENSORS; i++) rfWrite(i, RfSensorReading()); }
uint32_t rfAgeSec(const RfSensorReading& r, unsigned long nowMs)
{
    unsigned long age = (nowMs - r.lastMs) / 1000UL;
    // after a millis() wrap the raw difference is meaningless once the sensor is stale: at least the window
    if ((r.staleMask & RF_VAL_ANY) && age < rfFreshMs(r) / 1000UL) age = rfFreshMs(r) / 1000UL;
    return (uint32_t)age;
}
RfHiddenSeen gRfHidden[RF_HIDDEN_SEEN];
DavisDiag gDavisDiag;

#include <stdlib.h>
#include <stdio.h>
#include <FineOffsetDecoder.h>

std::vector<uint32_t> rfParseIds(const char* s)
{
    std::vector<uint32_t> ids;
    const char* p = s;
    while (*p && ids.size() < RF_MAX_SENSORS) {
        while (*p == ' ' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        char* end = nullptr;
        unsigned long v = strtoul(p, &end, 16);
        if (end == p) break;
        if (v) ids.push_back((uint32_t)v);
        p = end;
    }
    return ids;
}

unsigned long rfValueMs(const RfSensorReading& r, uint8_t bit)
{
    switch (bit) {
        case RF_VAL_TEMP:  return r.tempMs;
        case RF_VAL_HUM:   return r.humMs;
        case RF_VAL_WIND:  return r.windMs;
        case RF_VAL_RAIN:  return r.rainMs;
        case RF_VAL_UV:    return r.uvMs;
        case RF_VAL_LIGHT: return r.lightMs;
        case RF_VAL_PRESS: return r.pressMs;
        default:           return r.lastMs;
    }
}

volatile uint32_t gRfStoreCount = 0;

// view_state.cpp (the sliding sums); this weak default (host builds without it) = none
#include "view_state.h"
__attribute__((weak)) bool vwRead(uint32_t, const char*, ViewId, float&, uint32_t&) { return false; }

bool rfSensorStats(const RfSensorReading& r, RfSensorStats& o)
{
    o = RfSensorStats();
    if (!r.hasRain && !r.hasLightning) return false;
    LogicalSensor e;
    if (rfStateOf(r.id) == RF_STATE_MINE && lsGetBySourceId(r.id, e)) {   // ★: the views of the counters
        float v;
        uint32_t at;
        if (r.hasRain) {
            o.hasRainToday = ctRead(e.internalId, "rain", VW_TODAY, v) == CTR_OK;
            if (o.hasRainToday) o.rainTodayMm = v;
            o.hasRain1h = true;   // the last hour: the sliding sum; no sample in the window yet (or no window) = nothing counted = 0, as the statistics showed
            o.rain1hMm = vwRead(r.id, "rain", VW_1H, v, at) ? v : 0.0f;
        }
        if (r.hasLightning) {
            o.hasStrikesToday = ctRead(e.internalId, "strikes", VW_TODAY, v) == CTR_OK;
            if (o.hasStrikesToday) o.strikesToday = (int)lroundf(v);
            o.hasStrikes1h = true;
            o.strikes1h = vwRead(r.id, "strikes", VW_1H, v, at) ? (int)lroundf(v) : 0;
            o.hasLastStrike = ctLastEpoch(e.internalId, "strikes", o.lastStrike);
        }
        return o.hasRainToday || o.hasRain1h || o.hasStrikesToday || o.hasStrikes1h || o.hasLastStrike;
    }
    RfStat st;   // a rolled copy (rf_stats.h: readers never roll the shared entry)
    uint32_t t = 0;
    if (!rfStatSnapshot(r.id, st, t)) return false;
    if (r.hasRain) {
        o.hasRainToday = st.ymd != 0;
        o.rainTodayMm = st.rainTodayMm;
        o.hasRain1h = true;
        o.rain1hMm = rfStatRain1h(st, t);
    }
    if (r.hasLightning) {
        o.hasStrikesToday = st.ymd != 0;
        o.strikesToday = st.strikesToday;
        o.hasStrikes1h = true;
        o.strikes1h = rfStatStrikes1h(st, t);
        o.hasLastStrike = st.lastStrike != 0;
        o.lastStrike = st.lastStrike;
    }
    return true;
}

namespace {
// The decoded fields into the value pool, under the keys of the placeholders (value_read.h): "garten.temp" is a value like
// "ds1.temp". The pool is the only place values are read from (value_read.h), so every sensor of the radio table publishes -
// a ★ sensor and one that is only received (Auto without ★ sensors, the received-sensor outputs); a received one's values
// are forgotten with its table entry (forgetValues()). Only what this packet carried (okMask) is stamped with its time; the
// extras (moisture, air quality, ...) have no timestamp of their own and go with every packet that has them.
void publishMain(const RfSensorReading& r, uint8_t ok, bool rainTaken, uint32_t now, bool rcv)
{
    const uint32_t o = r.id;
    if (ok & RF_VAL_TEMP)  vpPut(o, RF_KEYS[VK_TEMP].key, r.tempC, now, rcv);
    if (ok & RF_VAL_HUM)   vpPut(o, RF_KEYS[VK_HUM].key, r.humidity, now, rcv);
    if (ok & RF_VAL_PRESS) vpPut(o, RF_KEYS[VK_PRESS].key, r.pressureHpa, now, rcv);
    if (ok & RF_VAL_WIND) {
        vpPut(o, RF_KEYS[VK_WIND].key, r.windAvgMs, now, rcv);
        vpPut(o, RF_KEYS[VK_GUST].key, r.windGustMs, now, rcv);
        vpPut(o, RF_KEYS[VK_DIR].key, r.windDirDeg, now, rcv);
    }
    if (rainTaken)         vpPut(o, RF_KEYS[VK_RAIN].key, rfRainTotalOut(r), now, rcv);
    if (ok & RF_VAL_UV)    vpPut(o, RF_KEYS[VK_UV].key, r.uvIndex, now, rcv);
    if (ok & RF_VAL_LIGHT) vpPut(o, RF_KEYS[VK_LUX].key, r.lightLux, now, rcv);
    if ((ok & RF_VAL_LIGHT) && r.hasSolar) vpPut(o, RF_KEYS[VK_SOLAR].key, r.solarWm2, now, rcv);   // Davis: with the light it is sent with
}
void publishExtras(const RfSensorReading& r, uint32_t now, bool rcv)
{
    const uint32_t o = r.id;
    if (r.hasMoisture)     vpPut(o, RF_KEYS[VK_MOIST].key, r.moisturePct, now, rcv);
    if (r.hasLeafWetness)  vpPut(o, RF_KEYS[VK_LEAF].key, r.leafWetnessPct, now, rcv);
    if (r.hasPm1)          vpPut(o, RF_KEYS[VK_PM1].key, r.pm1, now, rcv);
    if (r.hasPm25)         vpPut(o, RF_KEYS[VK_PM25].key, r.pm25, now, rcv);
    if (r.hasPm10)         vpPut(o, RF_KEYS[VK_PM10].key, r.pm10, now, rcv);
    if (r.hasPm4)          vpPut(o, RF_KEYS[VK_PM4].key, r.pm4, now, rcv);
    if (r.hasLeak)         vpPut(o, RF_KEYS[VK_LEAK].key, r.leak ? 1.0f : 0.0f, now, rcv);
    if (r.hasCo2)          vpPut(o, RF_KEYS[VK_CO2].key, r.co2Ppm, now, rcv);
    if (r.hasDistance)     vpPut(o, RF_KEYS[VK_DIST].key, r.distanceMm, now, rcv);
    if (r.hasLightning)    vpPut(o, RF_KEYS[VK_STRIKES].key, r.lightningCount, now, rcv);
    if (r.hasLightning && r.lightningKm) vpPut(o, RF_KEYS[VK_LIGHTNING_KM].key, r.lightningKm, now, rcv);
    else if (r.hasLightning)             vpPutNone(o, RF_KEYS[VK_LIGHTNING_KM].key, now, rcv);   // storm gone: no stale distance
    if (r.hasConductivity) vpPut(o, RF_KEYS[VK_EC].key, r.conductivityUsCm, now, rcv);
    if (r.batteryMv)       vpPut(o, RF_KEYS[VK_BATTV].key, r.batteryMv / 1000.0f, now, rcv);
    if (r.hasSupercap)     vpPut(o, RF_KEYS[VK_SUPERCAP].key, r.supercapV, now, rcv);
}
// rcv: a sensor that is only received (not ★) - its new keys count against the pool's VP_RECEIVED_MAX
void publishFixed(const RfSensorReading& r, uint8_t ok, bool rainTaken, uint32_t now, bool rcv)
{
    publishMain(r, ok, rainTaken, now, rcv);
    publishExtras(r, now, rcv);
}
} // namespace

void rfForgetValues(uint32_t id)
{
    if (id && rfStateOf(id) != RF_STATE_MINE) vpResetOwner(id);   // a ★ sensor's values stay (its outputs, views, history name them)
}

ReceptionVerdict rfReceptionOf(const RfSensorReading& r)
{
    if (!r.used || rfNoRadio(r.proto)) return ReceptionVerdict();
    return receptionEvaluate(r.reception, r.periodMs, (uint32_t)millis());
}

namespace {
// Phantom-rain filter limits (rfStoreValues(), rf_sensors.h). A step up to
// max(5 mm, 2 mm per minute since the last accepted total) is taken at once:
// 2 mm/min = 120 mm/h, a cloudburst; between two packets 16-49 s apart that is
// 5 mm. A confirmed larger step counts as rain up to 10 mm per minute (at
// least one minute) - DavisRainFilter's default rate of 50 tips of 0.2 mm.
constexpr float RAIN_STEP_AT_ONCE_MM = 5.0f;
constexpr float RAIN_AT_ONCE_MM_PER_MIN = 2.0f;
constexpr float RAIN_CONFIRMED_MAX_MM_PER_MIN = 10.0f;

// Rain between two totals of one sensor: a smaller total = the counter restarted from 0.
float rainStepMm(float fromTotalMm, float toTotalMm)
{
    return toTotalMm >= fromTotalMm ? toTotalMm - fromTotalMm : toTotalMm;
}

bool rainStepTakenAtOnce(float fromTotalMm, float toTotalMm, float elapsedMin)
{
    const float scaledMm = RAIN_AT_ONCE_MM_PER_MIN * elapsedMin;
    return toTotalMm >= fromTotalMm && toTotalMm - fromTotalMm <= (scaledMm > RAIN_STEP_AT_ONCE_MM ? scaledMm : RAIN_STEP_AT_ONCE_MM);
}

// The filter step for a sensor that already has a rain total. Returns true
// when totalMm is accepted (rainMm = the rain to count), false when it is held.
bool filterRainTotal(RfSensorReading& r, float totalMm, unsigned long elapsedMs, float& rainMm)
{
    const float elapsedMin = elapsedMs / 60000.0f;
    if (rainStepTakenAtOnce(r.rainTotalMm, totalMm, elapsedMin)) {   // (a held value was corrupt: dropped)
        r.rainTotalHeld = false;
        rainMm = totalMm - r.rainTotalMm;
        return true;
    }
    if (r.rainTotalHeld && rainStepTakenAtOnce(r.heldRainTotalMm, totalMm, 0.0f)) {   // confirms the held step
        r.rainTotalHeld = false;
        const float heldStepMm = rainStepMm(r.rainTotalMm, r.heldRainTotalMm);
        const float plausibleMm = RAIN_CONFIRMED_MAX_MM_PER_MIN * (elapsedMin > 1.0f ? elapsedMin : 1.0f);
        rainMm = (heldStepMm <= plausibleMm ? heldStepMm : 0.0f) + (totalMm - r.heldRainTotalMm);   // too much: re-based
        return true;
    }
    r.rainTotalHeld = true;   // (another implausible value replaces a held one)
    r.heldRainTotalMm = totalMm;
    rainMm = 0.0f;
    return false;
}
} // namespace

float rfStoreValues(RfSensorReading& r, const RfValues& v, unsigned long now, unsigned long& rainGapMs)
{
    gRfStoreCount = gRfStoreCount + 1;
    const uint8_t wasStale = r.staleMask;
    r.lastMs = now;
    const unsigned long fixedIntervalMs = rfFixedIntervalMs(r);
    const unsigned long previousPacketMs = r.schedMs;   // 0 = first packet of this entry
    // a sensor with extra packets on a change keeps its nominal interval: the
    // gap after an extra packet is a fraction of it and would be learned
    if (rfSendsOnChange(r)) r.periodMs = fixedIntervalMs;
    else if (previousPacketMs) r.periodMs = rfLearnPeriod(r.periodMs, fixedIntervalMs, now - previousPacketMs);
    // ... and such an extra packet does not move the anchor the windows are predicted from either (only a packet on the regular raster does)
    if (!rfSendsOnChange(r) || rfSchedOnRaster((uint32_t)previousPacketMs, r.periodMs, (uint32_t)now)) r.schedMs = now;
    // the previous values: a "repeat" with other values is a second transmitter (rfGapImpossible())
    const bool hadTemp = r.hasTemp, hadHumidity = r.hasHumidity;
    const float previousTempC = r.tempC;
    const uint8_t previousHumidity = r.humidity;
    r.staleMask &= (uint8_t)~(v.ok | RF_VAL_ANY);
    // Values not in this packet are kept (a 6-in-1 sends two alternating messages).
    // the corrections of the sensor's values (value x factor + offset, set in the Values tab; value_meta.h): applied here, where the value
    // enters, so every output of this sensor sees the corrected value. Only a ★ sensor has values to correct. The rain preset (WN20,
    // rate-dependent) and the soil moisture calibration stay with the sensor (calibration.h)
    char iid[LS_INTERNAL_ID_LEN + 1] = "";
    { LogicalSensor e; if (lsGetBySourceId(r.id, e)) strlcpy(iid, e.internalId, sizeof iid); }
    auto corr = [&](VrdKey k, float x) { return iid[0] ? vmCorrect(iid, RF_KEYS[k].key, x) : x; };
    RfCal cal;
    if (v.ok & RF_VAL_RAIN) rfCalGet(gCfg.rfCal, r.id, cal);
    if (v.ok & RF_VAL_TEMP) { r.hasTemp = true;     r.tempC = corr(VK_TEMP, v.tempC);  r.tempMs = now; }
    if (v.ok & RF_VAL_HUM) {
        float h = corr(VK_HUM, v.humidity);
        r.hasHumidity = true; r.humidity = (uint8_t)(h < 0.0f ? 0 : h > 100.0f ? 100 : (int)(h + 0.5f)); r.humMs = now;
    }
    if (v.ok & RF_VAL_WIND) {
        r.hasWind    = true;
        r.windMs     = now;
        r.windAvgMs  = fmaxf(0.0f, corr(VK_WIND, v.windAvgMs));
        r.windGustMs = fmaxf(0.0f, corr(VK_GUST, v.windGustMs));
        const float dir = corr(VK_DIR, v.windDirDeg);
        r.windDirDeg = dir == v.windDirDeg ? dir : dir - 360.0f * floorf(dir / 360.0f);   // a correction (an offset: the vane's mounting) stays on the circle
    }
    if (v.extra && iid[0]) {   // the extras this packet wrote into the entry (decoders): the same correction, once, here
        auto u8 = [&](VrdKey k, uint8_t& f, float top) { if (v.extra & rfExtraBit(k)) f = (uint8_t)lroundf(fminf(top, fmaxf(0.0f, corr(k, f)))); };
        auto fl = [&](VrdKey k, float& f) { if (v.extra & rfExtraBit(k)) f = fmaxf(0.0f, corr(k, f)); };
        u8(VK_MOIST, r.moisturePct, 100.0f);  u8(VK_LEAF, r.leafWetnessPct, 100.0f);  u8(VK_LIGHTNING_KM, r.lightningKm, 255.0f);
        fl(VK_PM1, r.pm1);  fl(VK_PM25, r.pm25);  fl(VK_PM10, r.pm10);  fl(VK_EC, r.conductivityUsCm);  fl(VK_SUPERCAP, r.supercapV);
        fl(VK_PM4, r.pm4);  fl(VK_SOLAR, r.solarWm2);   // Davis W/m2: the lux derived from it has its own correction (key `lux`)
        if (v.extra & rfExtraBit(VK_CO2))  r.co2Ppm = (uint16_t)lroundf(fminf(65535.0f, fmaxf(0.0f, corr(VK_CO2, r.co2Ppm))));
        if (v.extra & rfExtraBit(VK_DIST)) r.distanceMm = (uint16_t)lroundf(fminf(65535.0f, fmaxf(0.0f, corr(VK_DIST, r.distanceMm))));
        if (v.extra & rfExtraBit(VK_BATTV)) r.batteryMv = (uint16_t)lroundf(fminf(65535.0f, fmaxf(0.0f, corr(VK_BATTV, r.batteryMv / 1000.0f) * 1000.0f)));
    }
    float rainDelta = 0.0f;
    rainGapMs = 0;
    bool rainTaken = false;
    const bool rainFirst = !r.hasRain;   // no rain value since the node started (or this entry appeared)
    if (v.ok & RF_VAL_RAIN) {
        // Increase since the previous packet; a smaller total = sensor reset
        // (battery change). No previous value (node start): 0 - the rain while
        // the node was down is unknown.
        bool accepted = true;
        if (r.hasRain) {
            const unsigned long age = now - r.rainMs, fresh = rfFreshMs(r);
            // expired across a millis() wrap: the age is unknown, at least the window
            const bool ageUnknown = (wasStale & RF_VAL_RAIN) && age <= fresh;
            const unsigned long elapsedMs = ageUnknown ? fresh + 1 : age;
            if (r.proto == RF_PROTO_DAVIS || rfNoRadio(r.proto))
                rainDelta = rainStepMm(r.rainTotalMm, v.rainTotalMm);
            else
                accepted = filterRainTotal(r, v.rainTotalMm, elapsedMs, rainDelta);
            if (accepted && elapsedMs > fresh) rainGapMs = elapsedMs;
        }
        if (accepted) { r.hasRain = true;  r.rainTotalMm = v.rainTotalMm;  r.rainMs = now; rainTaken = true; }
        else          r.staleMask |= wasStale & RF_VAL_RAIN;   // a held total is not a fresh rain value
    }
    float rainFactor = 1.0f;   // the value `rain`'s correction (a counter: the offset has no meaning); read before the statistics lock
    if (iid[0] && (rainDelta > 0.0f || (rainTaken && rainFirst))) { float ro; vmGetCorr(iid, RF_KEYS[VK_RAIN].key, rainFactor, ro); }   // also for the rain while the node was down
    // per-sensor statistics (rf_stats.h): the rain buckets of every sensor (the WN20 gain reads the recent rate), the lightning of the sensors that
    // are not ★ (a ★ sensor's strikes today / last hour / last strike are views of the counter store, step 4e V11)
    if ((v.ok & RF_VAL_RAIN) || (r.hasLightning && !iid[0])) {
        uint32_t t, ymd;
        rfStatsClock(t, ymd);
        rfStatsLock();
        RfStat* st = rfStatFor(r.id, true);
        if (!st) {   // full: drop the statistics of sensors that left the table (ID change after a battery change) - outside the lock
            rfStatsUnlock();
            rfStatsPrune([](uint32_t id) { return rfIndexOf(id) >= 0; });
            rfStatsLock();
            st = rfStatFor(r.id, true);
        }
        // rain gain / WN20 preset on the increment, never on the raw counter (rate: this sensor's last 10-20 min)
        if (rainDelta > 0.0f) {   // the factor of the value `rain` (a counter: the offset has no meaning), then the preset
            float rf = rainFactor;
            if (cal.wn20) rf *= rfRainGain(cal, st ? rfStatRecentRate(*st, t) : 0.0f);
            rainDelta *= rf;
        }
        if (st) {
            if (v.ok & RF_VAL_RAIN) rfStatRain(*st, rainDelta, t, ymd);
            if (r.hasLightning && !iid[0]) rfStatLightning(*st, r.lightningCount, t, ymd);
        }
        rfStatsUnlock();
    }
    if (rainTaken) ctRadioRain(r, rainDelta, rainFirst, rainFactor);   // a ★ sensor's running total (counter_store.h)
    if (v.ok & RF_VAL_UV)    { r.hasUv = true;    r.uvIndex = fmaxf(0.0f, corr(VK_UV, v.uvIndex));      r.uvMs = now; }
    if (v.ok & RF_VAL_LIGHT) { r.hasLight = true; r.lightLux = fmaxf(0.0f, corr(VK_LUX, v.lightLux));   r.lightMs = now; }
    if (v.ok & RF_VAL_PRESS) { r.hasPressure = true; r.pressureHpa = corr(VK_PRESS, v.pressureHpa); r.pressMs = now; }

    // reception watchdog: counted only while ★ (radio sensors); a sensor that is
    // not ★ - also the old radio ID after a re-bind - keeps no window, so being
    // ★ed or re-bound starts a fresh hour
    const bool mine = iid[0] != '\0';
    publishFixed(r, v.ok, rainTaken, (uint32_t)now, !mine);   // every reading is a value of the pool (the only place values are read from)
    if (!rfNoRadio(r.proto) && mine) {
        const bool valuesDiffer = ((v.ok & RF_VAL_TEMP) && hadTemp && fabsf(r.tempC - previousTempC) >= 0.05f)
                               || ((v.ok & RF_VAL_HUM) && hadHumidity && r.humidity != previousHumidity);
        const bool impossibleGap = previousPacketMs && !rfSendsOnChange(r) && rfGapImpossible((uint32_t)(now - previousPacketMs), fixedIntervalMs, valuesDiffer);
        receptionCountPacket(r.reception, (uint32_t)now, impossibleGap);
    } else {
        receptionStop(r.reception);
    }
    return rainDelta;
}

int rfSlotFor(uint32_t id, unsigned long now, unsigned long takeOverMs, int onlyProto, bool mine)
{
    int freeIdx = -1, oldIdx = -1;
    unsigned long oldAge = 0;
    bool starSilent = false;   // onlyProto: a ★ entry of that protocol silent past takeOverMs (the one whose battery was changed?)
    for (int i = 0; i < RF_MAX_SENSORS; i++) {   // the writer side: the entries in place (this is the loop task)
        const RfSensorReading& r = now_(i);
        if (r.used && r.id == id) return i;
        if (!r.used) { if (freeIdx < 0) freeIdx = i; continue; }
        if (onlyProto && r.proto != onlyProto) continue;
        // expired (staleMask): older than any timestamp, also after a millis() wrap; heard "after" now (a time stamp from the
        // past passed as now): age 0, never a reason to evict
        unsigned long age = (r.staleMask & RF_VAL_ANY) ? ~0UL : (long)(now - r.lastMs) < 0 ? 0UL : now - r.lastMs;
        // a sensor with a window longer than the standard one (10-minute air
        // quality sensors) keeps its place between packets; the others go after
        // takeOverMs (IT+ new battery: 60 s, rf_sensors.cpp storeItPlus())
        const unsigned long fresh = rfFreshMs(r);
        const unsigned long takeOverAfterMs = fresh > SRC_RF_FRESH_MS && fresh > takeOverMs ? fresh : takeOverMs;
        if (age <= takeOverAfterMs || (oldIdx >= 0 && age <= oldAge)) continue;
        // a ★ sensor's entry is never given to a newcomer that is not ★ - also not to an IT+ new-battery frame (onlyProto): that
        // entry is what the "replaces?" proposal of the sensor list needs (rfReplaceCandidateInTable()); the newcomer gets the
        // place of a sensor that is not ★ instead, below
        if (!mine && rfStateOf(r.id) == RF_STATE_MINE) { if (onlyProto) starSilent = true; continue; }
        oldIdx = i; oldAge = age;
    }
    if (freeIdx >= 0) { RfWriter w(freeIdx); w->firstMs = now; return freeIdx; }
    if (oldIdx < 0 && (mine || starSilent)) {
        // full of other sensors heard recently: "Mine" goes first - and so does an IT+ new-battery frame while a ★ IT+ sensor of
        // that rate is silent (most likely that sensor under its new random ID)
        for (int i = 0; i < RF_MAX_SENSORS; i++) {
            const RfSensorReading& r = now_(i);
            if (rfStateOf(r.id) == RF_STATE_MINE) continue;
            unsigned long age = (r.staleMask & RF_VAL_ANY) ? ~0UL : (long)(now - r.lastMs) < 0 ? 0UL : now - r.lastMs;
            if (oldIdx < 0 || age > oldAge) { oldIdx = i; oldAge = age; }
        }
    }
    if (oldIdx >= 0) {   // sensor gone (battery change: new ID)
        rfForgetValues(now_(oldIdx).id);
        RfSensorReading blank; blank.firstMs = now; rfWrite(oldIdx, blank);
    }
    return oldIdx;
}

bool rfIsIndoor(const RfSensorReading& r)
{
    if (!r.used || r.proto != RF_PROTO_FINEOFFSET) return false;
    const uint8_t family = (uint8_t)(r.id >> 24);
    return family == FO_FAMILY_WH45 || family == FO_FAMILY_WH46 || family == FO_FAMILY_WH25;
}

constexpr uint8_t BRESSER_TYPE_SOIL = 4;   // = SENSOR_TYPE_SOIL (checked in rf_sensors.cpp; the library header is not in the host tests)

bool rfIsSoilTempSensor(const RfSensorReading& r)
{
    if (!r.used || !r.hasTemp) return false;
    if (r.proto == RF_PROTO_FINEOFFSET) return (uint8_t)(r.id >> 24) == FO_FAMILY_WN34;
    return r.proto == RF_PROTO_BRESSER && r.type == BRESSER_TYPE_SOIL;
}

// IT+ (TFA / LaCrosse, both data rates): "the sensors send about every 4 s"
// (docs/wireless-sensors.md, lib/TfaWeatherSensorReceiver/README.md); measured
// 4.07 s on a 17.241 kbit/s sensor (V4 serial log, 2026-11-27).
constexpr unsigned long IT_PLUS_INTERVAL_MS = 4000;
// Fine Offset air quality sensors: 10 min on battery, 60 s on USB.
constexpr unsigned long FO_AIR_QUALITY_BATTERY_INTERVAL_MS = 600000;

unsigned long rfNominalIntervalMs(const RfSensorReading& r)
{
    if (r.proto == RF_PROTO_ITPLUS17 || r.proto == RF_PROTO_ITPLUS9) return IT_PLUS_INTERVAL_MS;
    if (r.proto == RF_PROTO_VEVOR) return VEVOR_INTERVAL_MS;
    // Davis: (40 + ID) / 16 s (DavisDecoder.h davisIntervalUs()), 2562.5 ms for ID 1. Without it the interval was learned
    // freely, and a single packet stamped some 300 ms late made the next gap look like a shorter interval (GitHub #31: an
    // ISS at 2.56 s learned about 2.26 s, below RECEPTION_MIN_PERIOD_MS, and its reception read "unknown" for an hour)
    if (r.proto == RF_PROTO_DAVIS) {
        const uint32_t txId = r.id & 0xFF;
        return txId >= 1 && txId <= 8 ? (40u + txId) * 125u / 2u : 0;
    }
    if (r.proto != RF_PROTO_FINEOFFSET) return 0;
    switch ((uint8_t)(r.id >> 24)) {
        case FO_FAMILY_WS80: return 4750;
        case FO_FAMILY_WS90: return 8800;
        case FO_FAMILY_WH65: return 16000;
        case FO_FAMILY_WS68: return 16500;
        case FO_FAMILY_WH40: return 49000;
        case FO_FAMILY_WH31: case FO_FAMILY_WH31B: return 61000;
        case FO_FAMILY_WH25: case FO_FAMILY_WH32:  return 64000;
        case FO_FAMILY_WH51: case FO_FAMILY_WH52:  return 70000;
        case FO_FAMILY_WN34: case FO_FAMILY_WN38:  return 77000;
        case FO_FAMILY_WH57: return 79000;
        case FO_FAMILY_WN35: return 79500;
        case FO_FAMILY_WH55: return 60000;
        case FO_FAMILY_LDS01: return 80000;
        case FO_FAMILY_WH41: case FO_FAMILY_WH0290: case FO_FAMILY_WH43:
        case FO_FAMILY_WH45: case FO_FAMILY_WH46:  return FO_AIR_QUALITY_BATTERY_INTERVAL_MS;   // on battery (60 s on USB)
        default: return 0;
    }
}

unsigned long rfFixedIntervalMs(const RfSensorReading& r)
{
    const unsigned long nominalMs = rfNominalIntervalMs(r);
    if (r.proto == RF_PROTO_FINEOFFSET && nominalMs == FO_AIR_QUALITY_BATTERY_INTERVAL_MS) return 0;   // depends on the power supply
    return nominalMs;
}

bool rfSendsOnChange(const RfSensorReading& r)
{
    if (r.proto != RF_PROTO_FINEOFFSET) return false;
    const uint8_t family = (uint8_t)(r.id >> 24);
    switch (family) {   // Dirk27 (2026-12-02): these shorten their interval on a change / an event
        case FO_FAMILY_WN35: case FO_FAMILY_LDS01:               // leaf wetness, distance
        case FO_FAMILY_WH51: case FO_FAMILY_WH52:                // soil: up to 7 packets every 10 s instead of 70 s
        case FO_FAMILY_WH57:                                     // lightning
        case FO_FAMILY_WS85: case FO_FAMILY_WS90:                // start of rain
            return true;
        default:
            return false;
    }
}

unsigned long rfFreshMs(const RfSensorReading& r)
{
    if (rfIsNetProto(r.proto)) {   // network sensor: its slot's window
        const int s = netSlotOfId(r.id);
        return s >= 0 ? netFreshMs(gCfg.net[s]) : NET_FRESH_MIN_DEFAULT * 60000UL;
    }
    const unsigned long k = rfNominalIntervalMs(r) * 5 / 2;
    return k > SRC_RF_FRESH_MS ? k : SRC_RF_FRESH_MS;
}

bool rfSensorFresh(const RfSensorReading& r)
{
    return !(r.staleMask & RF_VAL_ANY) && millis() - r.lastMs <= rfFreshMs(r);
}

bool rfTableOn() { return gCfg.rfEn || netAnyOn(gCfg.net); }

bool rfSameKind(const RfSensorReading& a, const RfSensorReading& b)
{
    if (a.proto != b.proto || rfNoRadio(a.proto)) return false;   // a network / computed sensor has no battery change
    switch (a.proto) {
        case RF_PROTO_ITPLUS17:
        case RF_PROTO_ITPLUS9:    return (a.id & RF_ID_ITPLUS_HUM) == (b.id & RF_ID_ITPLUS_HUM);
        case RF_PROTO_FINEOFFSET: return (a.model == b.model) || (a.model && b.model && !strcmp(a.model, b.model));
        case RF_PROTO_BRESSER:    return a.type == b.type;
        default:                  return true;
    }
}

namespace {
bool replaceSilent(const RfSensorReading& star, unsigned long now)
{
    return (star.staleMask & RF_VAL_ANY) || now - star.lastMs > rfFreshMs(star);
}
bool replaceCandidate(const RfSensorReading& star, const RfSensorReading& c)
{
    if (!c.used || c.id == star.id || rfStateOf(c.id) != RF_STATE_RECEIVED || !rfSameKind(star, c)) return false;
    // first heard after the ★ one's last packet (a battery change: the new ID sends within seconds);
    // one that was already there while the ★ one still spoke is a neighbour
    return c.firstMs && (long)(c.firstMs - star.lastMs) > 0;
}
}

int rfReplaceCandidate(const RfSensorReading* all, int n, const RfSensorReading& star, unsigned long now)
{
    if (!replaceSilent(star, now)) return -1;   // not silent
    int found = -1;
    for (int i = 0; i < n; i++) {
        if (!replaceCandidate(star, all[i])) continue;
        if (found >= 0) return -1;
        found = i;
    }
    return found;
}

int rfReplaceCandidateInTable(const RfSensorReading& star, unsigned long now, RfSensorReading& cand)
{
    if (!replaceSilent(star, now)) return -1;
    int found = -1;
    bool ambiguous = false;
    rfForEach([&](int i, const RfSensorReading& c) {
        if (!replaceCandidate(star, c)) return true;
        if (found >= 0) { ambiguous = true; return false; }
        found = i; cand = c;
        return true;
    });
    return ambiguous ? -1 : found;
}

int rfTwinIndex(uint32_t id)
{
    const uint32_t twin = rfItPlusTwin(id);
    if (!twin) return -1;
    return rfIndexOf(twin);
}

void rfSensorsClear()
{
    rfStatsClear();
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (now_(i).used) rfForgetValues(now_(i).id);
    rfClearAll();
}

void rfExpireValues(unsigned long now)
{
    static const uint8_t bits[] = { RF_VAL_TEMP, RF_VAL_HUM, RF_VAL_WIND, RF_VAL_RAIN, RF_VAL_UV, RF_VAL_LIGHT, RF_VAL_PRESS, RF_VAL_ANY };
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        if (!now_(i).used) continue;
        RfSensorReading r, before;
        memcpy(static_cast<void*>(&r), static_cast<const void*>(&now_(i)), sizeof r);
        memcpy(static_cast<void*>(&before), static_cast<const void*>(&r), sizeof r);
        for (uint8_t b : bits)
            if (!(r.staleMask & b) && now - rfValueMs(r, b) > rfFreshMs(r)) r.staleMask |= b;
        receptionStopIfSilent(r.reception, (uint32_t)now);   // wrap-safe end of the window, like staleMask
        if (memcmp(&r, &before, sizeof r)) rfWrite(i, r);   // only a change is written
    }
    for (RfHiddenSeen& h : gRfHidden)
        if (h.id && now - h.lastMs > RF_HIDDEN_RANGE_MS) h.outOfRange = true;
}

const char* rfProtoName(int proto)
{
    switch (proto) {
        case RF_PROTO_ITPLUS17:   return "IT+ 17.241 kbit/s";
        case RF_PROTO_ITPLUS9:    return "IT+ 9.579 kbit/s";
        case RF_PROTO_FINEOFFSET: return "Fine Offset";
        case RF_PROTO_DAVIS:      return "Davis";
        case RF_PROTO_VEVOR:      return "VEVOR";
        case RF_PROTO_MQTT:       return "MQTT";
        case RF_PROTO_REST:       return "REST";
        case RF_PROTO_TTN:        return "TTN";
        case RF_PROTO_LINK:       return "UWN-Link";
        default:                  return "Bresser";
    }
}

const int RF_PHASES[RF_PHASE_COUNT] = { RF_PROTO_BRESSER, RF_PROTO_ITPLUS17, RF_PROTO_ITPLUS9, RF_PROTO_VEVOR };

int rfPhaseIndex(int phase)
{
    for (int i = 0; i < RF_PHASE_COUNT; i++) if (RF_PHASES[i] == phase) return i;
    return -1;
}

int rfPhaseSet(int protoSet)
{
    int p = protoSet & (RF_PROTO_BRESSER | RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9 | RF_PROTO_VEVOR);
    if (protoSet & RF_PROTO_FINEOFFSET) p |= RF_PROTO_ITPLUS17;   // same receive phase
    return p ? p : RF_PROTO_BRESSER;
}

int rfProtoSetFor(int cfgProto)
{
    if (cfgProto == RF_PROTO_AUTO) return RF_PROTO_RADIO;
    if (cfgProto == RF_PROTO_DAVIS) return 0;
    int p = cfgProto & RF_PROTO_RADIO;
    return p ? p : RF_PROTO_BRESSER;
}

int rfNextPhase(int phaseSet, int cur)
{
    int k = rfPhaseIndex(cur);
    if (k < 0) k = RF_PHASE_COUNT - 1;   // unknown: start with the first
    for (int i = 0; i < RF_PHASE_COUNT; i++) {
        k = (k + 1) % RF_PHASE_COUNT;
        if (phaseSet & RF_PHASES[k]) return RF_PHASES[k];
    }
    return RF_PROTO_BRESSER;
}

int rfNextPhaseLru(int phaseSet, const uint32_t lastVisit[RF_PHASE_COUNT], uint32_t now)
{
    int best = 0;
    uint32_t bestAge = 0;
    for (int i = 0; i < RF_PHASE_COUNT; i++) {
        const int ph = RF_PHASES[i];
        if (!(phaseSet & ph)) continue;
        const uint32_t age = now - lastVisit[i];
        if (!best || age > bestAge) { best = ph; bestAge = age; }   // a tie keeps the earlier one in the order
    }
    return best ? best : RF_PROTO_BRESSER;
}

unsigned long rfPhaseDwellMs(int phase, bool fineOffsetPhase)
{
    if (phase == RF_PROTO_BRESSER) return RF_DWELL_BRESSER_MS;
    if (phase == RF_PROTO_VEVOR)   return RF_DWELL_VEVOR_MS;
    return fineOffsetPhase ? RF_DWELL_FINEOFFSET_MS : RF_DWELL_ITPLUS_MS;
}

int rfAutoDetectedProto(int receivedProto)
{
    switch (receivedProto) {
        case RF_PROTO_BRESSER:    return RF_PROTO_BRESSER;
        case RF_PROTO_ITPLUS17:
        case RF_PROTO_FINEOFFSET: return RF_PROTO_ITPLUS17 | RF_PROTO_FINEOFFSET;
        case RF_PROTO_ITPLUS9:    return RF_PROTO_ITPLUS9;
        case RF_PROTO_VEVOR:      return RF_PROTO_VEVOR;
        default:                  return 0;
    }
}

bool rfAutoShouldLock(int cfgProto, bool idAccepted)
{
    return cfgProto == RF_PROTO_AUTO && idAccepted;
}

// ---- sensor states ----

namespace {
bool inList(const std::vector<uint32_t>& v, uint32_t id)
{
    for (uint32_t x : v) if (x == id) return true;
    return false;
}
void removeId(std::vector<uint32_t>& v, uint32_t id)
{
    for (size_t i = 0; i < v.size();) { if (v[i] == id) v.erase(v.begin() + i); else i++; }
}
}

void rfFormatIds(const std::vector<uint32_t>& ids, char* out, size_t len)
{
    if (!len) return;
    out[0] = '\0';
    size_t n = 0;
    for (uint32_t id : ids) {
        if (n + 11 >= len) break;
        n += (size_t)snprintf(out + n, len - n, "%s%08lX", n ? ", " : "", (unsigned long)id);
    }
}

bool rfEcowittId(uint32_t id, uint32_t& shortId)
{
    static const uint8_t fam[] = { 0x20, 0x24, 0x25, 0x30, 0x32, 0x34, 0x35, 0x37, 0x38, 0x40, 0x41, 0x42, 0x43, 0x45,
                                   0x46, 0x51, 0x55, 0x57, 0x68, 0x80, 0x85, 0x90, 0xA2 };   // FineOffsetDecoder.h FO_FAMILY_*
    const uint8_t f = (uint8_t)(id >> 24);
    bool fo = false;
    for (uint8_t x : fam) if (x == f) fo = true;
    if (!fo) return false;
    const bool id8 = f == 0x30 || f == 0x37 || f == 0x25 || f == 0x32;   // WH31 (channel in bits 8-15), WH25 / WH32
    shortId = id8 ? (id & 0xFF) : (id & 0xFFFFFF);
    return true;
}

RfHiddenMatch rfHiddenEntryMatch(uint32_t entry, uint32_t id)
{
    if (!id || !entry) return RF_HID_NONE;
    if (entry == id) return RF_HID_EXACT;
    uint32_t eco = 0;
    return entry < 0x1000000UL && rfEcowittId(id, eco) && entry == eco ? RF_HID_SHORT : RF_HID_NONE;
}

RfHiddenMatch rfHiddenMatchIn(const std::vector<uint32_t>& hidden, uint32_t id)
{
    RfHiddenMatch m = RF_HID_NONE;
    for (uint32_t x : hidden) {
        const RfHiddenMatch e = rfHiddenEntryMatch(x, id);
        if (e == RF_HID_EXACT) return e;
        if (e == RF_HID_SHORT) m = e;
    }
    return m;
}

RfHiddenMatch RfIdLists::hiddenMatch(uint32_t id) const { return rfHiddenMatchIn(hidden, id); }

int RfIdLists::minRssiOf(uint32_t id) const
{
    for (const auto& e : minRssi) if (e.first == id) return e.second;
    return 0;
}

// ---- the lists' lock and their parsed copy (rf_sensors.h RfIdLists) ----
namespace {
std::mutex            listsMutex;      // a leaf (locks.h): taken alone, nothing else inside
RfIdLists             lists;           // under listsMutex
std::atomic<uint32_t> listsGen{0};     // 0 = not built yet

// "ID:dBm|ID:dBm" -> the valid entries, the first one per ID (what rfMinRssiLookup() finds)
void parseMinRssi(const char* text, std::vector<std::pair<uint32_t, int8_t>>& out)
{
    out.clear();
    for (const char* p = text; p && *p;) {
        const char* sep = strchr(p, '|');
        const char* stop = sep ? sep : p + strlen(p);
        uint32_t id = 0;
        const char* end = nullptr;
        if (rfIdParse(p, id, &end) && id && end < stop && *end == ':') {
            char num[12];
            const size_t n = (size_t)(stop - end - 1);
            int dbm = 0;
            if (n < sizeof num) { memcpy(num, end + 1, n); num[n] = '\0'; if (!rfMinRssiParse(num, dbm)) dbm = 0; }
            bool seen = false;
            for (const auto& e : out) seen = seen || e.first == id;
            if (dbm && !seen) out.push_back({ id, (int8_t)dbm });
        }
        p = sep ? sep + 1 : stop;
    }
}
// under listsMutex
void rebuildLocked()
{
    lists.hidden = rfParseIds(gCfg.rfIgnore);
    parseMinRssi(gCfg.rfMinRssi, lists.minRssi);
    uint32_t g = listsGen.load() + 1;
    if (!g) g = 1;   // 0 stays "not built"
    listsGen.store(g);
}
void buildIfNeededLocked() { if (!listsGen.load()) rebuildLocked(); }
}

uint32_t rfListsGeneration() { return listsGen.load(); }

uint32_t rfListsCopy(RfIdLists& out)
{
    LeafLock g(listsMutex);
    buildIfNeededLocked();
    out = lists;
    return listsGen.load();
}

RfHiddenMatch rfListsHiddenMatch(uint32_t id)
{
    LeafLock g(listsMutex);
    buildIfNeededLocked();
    return lists.hiddenMatch(id);
}

int rfListsMinRssi(uint32_t id)
{
    LeafLock g(listsMutex);
    buildIfNeededLocked();
    return lists.minRssiOf(id);
}

void rfListsTexts(char* ignore, size_t ignoreLen, char* minRssi, size_t minRssiLen)
{
    LeafLock g(listsMutex);
    if (ignoreLen) strlcpy(ignore, gCfg.rfIgnore, ignoreLen);
    if (minRssiLen) strlcpy(minRssi, gCfg.rfMinRssi, minRssiLen);
}

void rfListsEditImpl(void (*fn)(void*), void* ctx)
{
    LeafLock g(listsMutex);
    fn(ctx);
    rebuildLocked();
}

RfSensorState rfStateOf(uint32_t id)
{
    const RfHiddenMatch h = rfListsHiddenMatch(id);   // the lists' lock is released before the sensor table's is taken
    if (h == RF_HID_EXACT) return RF_STATE_HIDDEN;
    LogicalSensor e;   // radio path: a lookup, microseconds (lsensors.h)
    if (lsGetBySourceId(id, e)) return RF_STATE_MINE;   // a short hidden entry never hides a ★ sensor (rf_sensors.h RfIdLists)
    return h == RF_HID_SHORT ? RF_STATE_HIDDEN : RF_STATE_RECEIVED;
}

bool rfOnlyMineActive() { return gCfg.rfOnlyMine && lsMineCount() > 0; }

bool rfIdAccepted(uint32_t id)
{
    RfSensorState st = rfStateOf(id);
    if (st == RF_STATE_HIDDEN) return false;
    return st == RF_STATE_MINE || !rfOnlyMineActive();
}

bool rfSetState(uint32_t id, RfSensorState st)
{
    if (!id) return false;
    RfIdLists before;
    rfListsCopy(before);
    if (st == RF_STATE_HIDDEN && before.hiddenMatch(id) != RF_HID_EXACT && before.hidden.size() >= (size_t)RF_MAX_SENSORS) return false;   // full: nothing changes
    bool ok = true;
    lsEdit([&](LogicalSensorTable& t) {   // a writer (web task): the whole change under the table's lock
        const int mine = lsFindBySourceId(t, id);
        if (st == RF_STATE_MINE && mine < 0) {
            // take over: a logical sensor (lsensors.h) with the received-only name
            // and minimum signal, which then live in its entry
            const int i = lsAdd(t, id, rfNameOf(id), lsRandom);
            if (i < 0) { ok = false; return; }
            lsSetMinRssi(t, i, (int8_t)before.minRssiOf(id));
            rfNameSet(gCfg.rfNames, sizeof(gCfg.rfNames), id, "");
            rfListsEdit([&] { rfMinRssiSet(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), id, 0); });
        }
        if (st != RF_STATE_MINE && mine >= 0) {
            // given up: name and minimum signal go back to the received-only lists
            rfNameSet(gCfg.rfNames, sizeof(gCfg.rfNames), id, t[mine].displayName);
            const int8_t dbm = t[mine].minRssiDbm;
            rfListsEdit([&] { rfMinRssiSet(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), id, dbm); });
            lsRemove(t, mine);
        }
    });
    if (!ok) return false;
    rfListsEdit([&] {   // the list as it is now (applyParam() may have cleared it meanwhile)
        std::vector<uint32_t> hidden = rfParseIds(gCfg.rfIgnore);
        if (st == RF_STATE_RECEIVED) {
            // every entry that hides it - also a short Ecowitt one, which then no longer hides the other sensors with that ID
            // either (they can be hidden by their full IDs); a ★ sensor ignores short entries, so ★ leaves them alone
            for (size_t i = 0; i < hidden.size();) {
                if (rfHiddenEntryMatch(hidden[i], id) != RF_HID_NONE) hidden.erase(hidden.begin() + i); else i++;
            }
        }
        if (st == RF_STATE_MINE) removeId(hidden, id);
        if (st == RF_STATE_HIDDEN && !inList(hidden, id) && hidden.size() < (size_t)RF_MAX_SENSORS) hidden.push_back(id);
        rfFormatIds(hidden, gCfg.rfIgnore, sizeof(gCfg.rfIgnore));
    });
    return true;
}

bool rfMoveMine(uint32_t id, int dir)
{
    bool moved = false;
    lsEdit([&](LogicalSensorTable& t) {   // a writer
        const int i = lsFindBySourceId(t, id), pos = lsMinePos(t, i);
        const int to = pos < 0 ? -1 : lsMineAt(t, pos + (dir < 0 ? -1 : 1));
        if (pos < 0 || to < 0) return;
        lsMove(t, i, dir < 0 ? -1 : 1);
        moved = true;
    });
    return moved;
}

bool rfMoveMineTo(uint32_t id, int pos)
{
    bool moved = false;
    lsEdit([&](LogicalSensorTable& t) {   // a writer: step by step, so the ★ block stays packed and the board entries stay put
        int i = lsFindBySourceId(t, id), p = lsMinePos(t, i);
        if (p < 0 || pos < 0 || pos >= lsMineCount(t) || pos == p) return;
        while (p != pos) {
            const int d = pos < p ? -1 : 1, j = lsMineAt(t, p + d);
            lsMove(t, i, j - i);
            i = j;
            p += d;
        }
        moved = true;
    });
    return moved;
}

void rfRemoveRejected()
{
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        const RfSensorReading& r = now_(i);
        // Davis (exclusive mode) knows no "Only my sensors", but a hidden one goes too
        if (r.used && (r.proto == RF_PROTO_DAVIS ? rfStateOf(r.id) == RF_STATE_HIDDEN : !rfIdAccepted(r.id))) {
            rfForgetValues(r.id);
            rfWrite(i, RfSensorReading());
        }
    }
}

void rfNoteHidden(uint32_t id, const char* model, float rssi, unsigned long now)
{
    int slot = -1;
    for (int i = 0; i < RF_HIDDEN_SEEN && slot < 0; i++) if (gRfHidden[i].id == id) slot = i;
    for (int i = 0; i < RF_HIDDEN_SEEN && slot < 0; i++) if (!gRfHidden[i].id) slot = i;
    if (slot < 0) {   // full: the one heard longest ago
        slot = 0;
        for (int i = 1; i < RF_HIDDEN_SEEN; i++)
            if (now - gRfHidden[i].lastMs > now - gRfHidden[slot].lastMs) slot = i;
    }
    RfHiddenSeen& h = gRfHidden[slot];
    if (h.id != id) { h = RfHiddenSeen(); h.id = id; }
    if (model) h.model = model;
    h.rssi = rssi;
    h.lastMs = now;
    h.outOfRange = false;
    h.packets++;
}

bool rfHiddenSeenInRange(const RfHiddenSeen& h, unsigned long now)
{
    return h.id && !h.outOfRange && now - h.lastMs <= RF_HIDDEN_RANGE_MS && rfStateOf(h.id) == RF_STATE_HIDDEN;
}

int rfHiddenInRange(unsigned long now)
{
    int n = 0;
    for (const RfHiddenSeen& h : gRfHidden) if (rfHiddenSeenInRange(h, now)) n++;
    return n;
}
