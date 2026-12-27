// Latest wireless-sensor values (filled by rf_sensors.cpp). Kept in its own
// file without RadioLib so the JSON/telemetry host tests can link it.
#include "rf_sensors.h"
#include "rf_schedule.h"
#include "config.h"
#include "globals.h"
#include "calibration.h"
#include "rf_stats.h"
static_assert(RF_STATS_MAX >= RF_MAX_SENSORS, "every sensor of the radio table must find a rain / lightning statistics entry");
#include <string.h>
#include "davis_diag.h"

RfSensorReading gRfSensors[RF_MAX_SENSORS];
RfHiddenSeen gRfHidden[RF_HIDDEN_SEEN];
DavisDiag gDavisDiag;

#include <stdlib.h>
#include <stdio.h>
#include <FineOffsetDecoder.h>
#include "rf_minrssi.h"
#include <mutex>
#include <atomic>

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
// the model interval for learning the send interval: IT+ sends about every 4 s; the air quality
// sensors' interval depends on the power supply (10 min on battery, 60 s on USB), so none
uint32_t learnNominalMs(const RfSensorReading& r)
{
    if (r.proto == RF_PROTO_ITPLUS17 || r.proto == RF_PROTO_ITPLUS9) return 4000;
    const unsigned long n = rfNominalIntervalMs(r);
    return n >= 600000UL ? 0 : (uint32_t)n;
}
} // namespace

float rfStoreValues(RfSensorReading& r, const RfValues& v, unsigned long now, unsigned long& rainGapMs)
{
    const uint8_t wasStale = r.staleMask;
    r.lastMs = now;
    if (r.schedMs) r.periodMs = rfLearnPeriod(r.periodMs, learnNominalMs(r), now - r.schedMs);
    r.schedMs = now;
    r.staleMask &= (uint8_t)~(v.ok | RF_VAL_ANY);
    // Values not in this packet are kept (a 6-in-1 sends two alternating messages).
    // per-sensor offsets / gains (calibration.h): every output of this sensor sees the corrected value
    RfCal cal;
    if (v.ok & (RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT)) rfCalGet(gCfg.rfCal, r.id, cal);
    const float dT = cal.t10 / 10.0f, dH = cal.h10 / 10.0f;
    if (v.ok & RF_VAL_TEMP) { r.hasTemp = true;     r.tempC = v.tempC + dT;  r.tempMs = now; }
    if (v.ok & RF_VAL_HUM) {
        float h = v.humidity + dH;
        r.hasHumidity = true; r.humidity = (uint8_t)(h < 0.0f ? 0 : h > 100.0f ? 100 : (int)(h + 0.5f)); r.humMs = now;
    }
    if (v.ok & RF_VAL_WIND) {
        r.hasWind    = true;
        r.windMs     = now;
        r.windAvgMs  = v.windAvgMs * cal.wind / 1000.0f;
        r.windGustMs = v.windGustMs * cal.wind / 1000.0f;
        r.windDirDeg = v.windDirDeg;
    }
    float rainDelta = 0.0f;
    rainGapMs = 0;
    if (v.ok & RF_VAL_RAIN) {
        // Increase since the previous packet; a smaller total = sensor reset
        // (battery change). No previous value (node start): 0 - the rain while
        // the node was down is unknown.
        bool accepted = true;
        if (r.hasRain) {
            const unsigned long age = now - r.rainMs, fresh = SRC_RF_FRESH_MS;
            // expired across a millis() wrap: the age is unknown, at least the window
            const bool ageUnknown = (wasStale & RF_VAL_RAIN) && age <= fresh;
            const unsigned long elapsedMs = ageUnknown ? fresh + 1 : age;
            if (r.proto == RF_PROTO_DAVIS)
                rainDelta = rainStepMm(r.rainTotalMm, v.rainTotalMm);
            else
                accepted = filterRainTotal(r, v.rainTotalMm, elapsedMs, rainDelta);
            if (accepted && elapsedMs > fresh) rainGapMs = elapsedMs;
        }
        if (accepted) { r.hasRain = true;  r.rainTotalMm = v.rainTotalMm;  r.rainMs = now; }
        else          r.staleMask |= wasStale & RF_VAL_RAIN;   // a held total is not a fresh rain value
    }
    // per-sensor rain today / last hour and lightning statistics (rf_stats.h)
    if ((v.ok & RF_VAL_RAIN) || r.hasLightning) {
        uint32_t t, ymd;
        rfStatsClock(t, ymd);
        rfStatsLock();
        RfStat* st = rfStatFor(r.id, true);
        if (!st) {   // full: drop the statistics of sensors that left the table (ID change after a battery change) - outside the lock
            rfStatsUnlock();
            rfStatsPrune([](uint32_t id) { for (const RfSensorReading& x : gRfSensors) if (x.used && x.id == id) return true; return false; });
            rfStatsLock();
            st = rfStatFor(r.id, true);
        }
        // rain gain / WN20 preset on the increment, never on the raw counter (rate: this sensor's last 10-20 min)
        if (rainDelta > 0.0f && (cal.rain != 1000 || cal.wn20 || cal.wh40))
            rainDelta *= rfRainGain(cal, st ? rfStatRecentRate(*st, t) : 0.0f);
        if (st) {
            if (v.ok & RF_VAL_RAIN) rfStatRain(*st, rainDelta, t, ymd);
            if (r.hasLightning) rfStatLightning(*st, r.lightningCount, t, ymd);
        }
        rfStatsUnlock();
    }
    if (v.ok & RF_VAL_UV)    { r.hasUv = true;    r.uvIndex = v.uvIndex * cal.uv / 1000.0f;    r.uvMs = now; }
    if (v.ok & RF_VAL_LIGHT) { r.hasLight = true; r.lightLux = v.lightLux * cal.lux / 1000.0f; r.lightMs = now; }
    if (v.ok & RF_VAL_PRESS) { r.hasPressure = true; r.pressureHpa = v.pressureHpa; r.pressMs = now; }
    return rainDelta;
}

int rfSlotFor(uint32_t id, unsigned long now, unsigned long takeOverMs, int onlyProto, bool mine)
{
    int freeIdx = -1, oldIdx = -1;
    unsigned long oldAge = 0;
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        const RfSensorReading& r = gRfSensors[i];
        if (r.used && r.id == id) return i;
        if (!r.used) { if (freeIdx < 0) freeIdx = i; continue; }
        if (onlyProto && r.proto != onlyProto) continue;
        // expired (staleMask): older than any timestamp, also after a millis() wrap
        unsigned long age = (r.staleMask & RF_VAL_ANY) ? ~0UL : now - r.lastMs;
        // a sensor with a window longer than the standard one (10-minute air
        // quality sensors) keeps its place between packets; the others go after
        // takeOverMs (IT+ new battery: 60 s, rf_sensors.cpp storeItPlus())
        const unsigned long fresh = rfFreshMs(r);
        const unsigned long takeOverAfterMs = fresh > SRC_RF_FRESH_MS && fresh > takeOverMs ? fresh : takeOverMs;
        if (age > takeOverAfterMs && (oldIdx < 0 || age > oldAge)) { oldIdx = i; oldAge = age; }
    }
    if (freeIdx >= 0) return freeIdx;
    if (oldIdx < 0 && mine) {
        // full of other sensors heard recently: "Mine" goes first
        for (int i = 0; i < RF_MAX_SENSORS; i++) {
            const RfSensorReading& r = gRfSensors[i];
            if (rfStateOf(r.id) == RF_STATE_MINE) continue;
            unsigned long age = (r.staleMask & RF_VAL_ANY) ? ~0UL : now - r.lastMs;
            if (oldIdx < 0 || age > oldAge) { oldIdx = i; oldAge = age; }
        }
    }
    if (oldIdx >= 0) gRfSensors[oldIdx] = RfSensorReading();   // sensor gone (battery change: new ID)
    return oldIdx;
}

bool rfIsIndoor(const RfSensorReading& r)
{
    if (!r.used || r.proto != RF_PROTO_FINEOFFSET) return false;
    const uint8_t family = (uint8_t)(r.id >> 24);
    return family == FO_FAMILY_WH45 || family == FO_FAMILY_WH46 || family == FO_FAMILY_WH25;
}

unsigned long rfNominalIntervalMs(const RfSensorReading& r)
{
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
        case FO_FAMILY_WH45: case FO_FAMILY_WH46:  return 600000;   // on battery (60 s on USB)
        default: return 0;
    }
}

unsigned long rfFreshMs(const RfSensorReading& r)
{
    const unsigned long k = rfNominalIntervalMs(r) * 5 / 2;
    return k > SRC_RF_FRESH_MS ? k : SRC_RF_FRESH_MS;
}

int rfTwinIndex(uint32_t id)
{
    const uint32_t twin = rfItPlusTwin(id);
    if (!twin) return -1;
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == twin) return i;
    return -1;
}

void rfSensorsClear()
{
    rfStatsClear();
    for (RfSensorReading& r : gRfSensors) r = RfSensorReading();
}

void rfExpireValues(unsigned long now)
{
    static const uint8_t bits[] = { RF_VAL_TEMP, RF_VAL_HUM, RF_VAL_WIND, RF_VAL_RAIN, RF_VAL_UV, RF_VAL_LIGHT, RF_VAL_PRESS, RF_VAL_ANY };
    for (RfSensorReading& r : gRfSensors) {
        if (!r.used) continue;
        for (uint8_t b : bits)
            if (!(r.staleMask & b) && now - rfValueMs(r, b) > rfFreshMs(r)) r.staleMask |= b;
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
        default:                  return "Bresser";
    }
}

int rfPhaseSet(int protoSet)
{
    int p = protoSet & (RF_PROTO_BRESSER | RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9);
    if (protoSet & RF_PROTO_FINEOFFSET) p |= RF_PROTO_ITPLUS17;   // same receive phase
    return p ? p : RF_PROTO_BRESSER;
}

int rfProtoSetFor(int cfgProto)
{
    if (cfgProto == RF_PROTO_AUTO) return RF_PROTO_ALL;
    if (cfgProto == RF_PROTO_DAVIS) return 0;
    int p = cfgProto & RF_PROTO_ALL;
    return p ? p : RF_PROTO_BRESSER;
}

int rfNextPhase(int phaseSet, int cur)
{
    for (int i = 0; i < 3; i++) {
        cur = cur == RF_PROTO_ITPLUS9 ? RF_PROTO_BRESSER : cur << 1;
        if (phaseSet & cur) return cur;
    }
    return RF_PROTO_BRESSER;
}

int rfNextPhaseLru(int phaseSet, const uint32_t lastVisit[3], uint32_t now)
{
    int best = 0;
    uint32_t bestAge = 0;
    for (int i = 0; i < 3; i++) {
        const int ph = RF_PROTO_BRESSER << i;
        if (!(phaseSet & ph)) continue;
        const uint32_t age = now - lastVisit[i];
        if (!best || age > bestAge) { best = ph; bestAge = age; }   // a tie keeps the earlier one in the order
    }
    return best ? best : RF_PROTO_BRESSER;
}

unsigned long rfPhaseDwellMs(int phase, bool fineOffsetPhase)
{
    if (phase == RF_PROTO_BRESSER) return RF_DWELL_BRESSER_MS;
    return fineOffsetPhase ? RF_DWELL_FINEOFFSET_MS : RF_DWELL_ITPLUS_MS;
}

int rfAutoDetectedProto(int receivedProto)
{
    switch (receivedProto) {
        case RF_PROTO_BRESSER:    return RF_PROTO_BRESSER;
        case RF_PROTO_ITPLUS17:
        case RF_PROTO_FINEOFFSET: return RF_PROTO_ITPLUS17 | RF_PROTO_FINEOFFSET;
        case RF_PROTO_ITPLUS9:    return RF_PROTO_ITPLUS9;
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
std::mutex            listsMutex;      // a leaf: taken alone, nothing else inside
RfIdLists             lists;           // under listsMutex
std::atomic<uint32_t> listsGen{0};     // 0 = not built yet

// "ID:dBm|ID:dBm" -> per ID what rfMinRssiLookup() finds (its first entry), the IDs with a minimum only
void parseMinRssi(const char* text, std::vector<std::pair<uint32_t, int8_t>>& out)
{
    out.clear();
    std::vector<uint32_t> seen;
    for (const char* p = text; p && *p;) {
        char* end = nullptr;
        const unsigned long v = strtoul(p, &end, 16);
        const char* sep = strchr(p, '|');
        const char* stop = sep ? sep : p + strlen(p);
        if (end != p && *end == ':' && end < stop && v && !inList(seen, (uint32_t)v)) {
            seen.push_back((uint32_t)v);
            const int dbm = rfMinRssiLookup(text, (uint32_t)v);
            if (dbm) out.push_back({ (uint32_t)v, (int8_t)dbm });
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
    std::lock_guard<std::mutex> g(listsMutex);
    buildIfNeededLocked();
    out = lists;
    return listsGen.load();
}

RfHiddenMatch rfListsHiddenMatch(uint32_t id)
{
    std::lock_guard<std::mutex> g(listsMutex);
    buildIfNeededLocked();
    return lists.hiddenMatch(id);
}

int rfListsMinRssi(uint32_t id)
{
    std::lock_guard<std::mutex> g(listsMutex);
    buildIfNeededLocked();
    return lists.minRssiOf(id);
}

void rfListsTexts(char* ids, size_t idsLen, char* ignore, size_t ignoreLen, char* minRssi, size_t minRssiLen)
{
    std::lock_guard<std::mutex> g(listsMutex);
    if (idsLen) strlcpy(ids, gCfg.rfIds, idsLen);
    if (ignoreLen) strlcpy(ignore, gCfg.rfIgnore, ignoreLen);
    if (minRssiLen) strlcpy(minRssi, gCfg.rfMinRssi, minRssiLen);
}

void rfListsEditImpl(void (*fn)(void*), void* ctx)
{
    std::lock_guard<std::mutex> g(listsMutex);
    fn(ctx);
    rebuildLocked();
}

bool rfNormalizeShortId(uint32_t fullId)
{
    uint32_t s;
    if (!rfEcowittId(fullId, s)) return false;
    bool changed = false;
    rfListsEdit([&] {   // only the "Mine" list: a short hidden entry stays short (RfIdLists)
        std::vector<uint32_t> ids = rfParseIds(gCfg.rfIds);
        bool hit = false;
        for (uint32_t& x : ids) if (x != fullId && x == s && x < 0x1000000UL) { x = fullId; hit = true; }
        if (!hit) return;
        std::vector<uint32_t> uniq;   // the full ID may already be listed too
        for (uint32_t x : ids) if (!inList(uniq, x)) uniq.push_back(x);
        rfFormatIds(uniq, gCfg.rfIds, sizeof(gCfg.rfIds));
        changed = true;
    });
    return changed;
}

RfSensorState rfStateOf(uint32_t id)
{
    const RfHiddenMatch h = rfListsHiddenMatch(id);
    if (h == RF_HID_EXACT) return RF_STATE_HIDDEN;
    if (inList(rfParseIds(gCfg.rfIds), id)) return RF_STATE_MINE;   // a short hidden entry never hides a "Mine" sensor (RfIdLists)
    return h == RF_HID_SHORT ? RF_STATE_HIDDEN : RF_STATE_RECEIVED;
}

bool rfOnlyMineActive() { return gCfg.rfOnlyMine && !rfParseIds(gCfg.rfIds).empty(); }

bool rfIdAccepted(uint32_t id)
{
    RfSensorState st = rfStateOf(id);
    if (st == RF_STATE_HIDDEN) return false;
    return st == RF_STATE_MINE || !rfOnlyMineActive();
}

bool rfSetState(uint32_t id, RfSensorState st)
{
    if (!id) return false;
    bool ok = true;
    rfListsEdit([&] {   // the lists as they are now, the whole change under the lists' lock
        std::vector<uint32_t> mine = rfParseIds(gCfg.rfIds), hidden = rfParseIds(gCfg.rfIgnore);
        if (st == RF_STATE_MINE && !inList(mine, id) && mine.size() >= (size_t)RF_MAX_SENSORS) { ok = false; return; }
        if (st == RF_STATE_HIDDEN && !inList(hidden, id) && hidden.size() >= (size_t)RF_MAX_SENSORS) { ok = false; return; }
        if (st != RF_STATE_MINE) removeId(mine, id);
        if (st == RF_STATE_RECEIVED) {
            // every entry that hides it - also a short Ecowitt one, which then no longer hides the other sensors with that ID
            // either (they can be hidden by their full IDs); a "Mine" sensor ignores short entries, so Mine leaves them alone
            for (size_t i = 0; i < hidden.size();) {
                if (rfHiddenEntryMatch(hidden[i], id) != RF_HID_NONE) hidden.erase(hidden.begin() + i); else i++;
            }
        }
        if (st == RF_STATE_MINE) removeId(hidden, id);
        if (st == RF_STATE_MINE && !inList(mine, id)) mine.push_back(id);
        if (st == RF_STATE_HIDDEN && !inList(hidden, id)) hidden.push_back(id);
        rfFormatIds(mine, gCfg.rfIds, sizeof(gCfg.rfIds));
        rfFormatIds(hidden, gCfg.rfIgnore, sizeof(gCfg.rfIgnore));
    });
    return ok;
}

bool rfMoveMine(uint32_t id, int dir)
{
    bool moved = false;
    rfListsEdit([&] {   // the "Mine" list's writers share the lists' lock (rf_sensors.h)
        std::vector<uint32_t> mine = rfParseIds(gCfg.rfIds);
        for (size_t i = 0; i < mine.size(); i++) {
            if (mine[i] != id) continue;
            size_t j = dir < 0 ? i - 1 : i + 1;
            if ((dir < 0 && i == 0) || j >= mine.size()) return;
            uint32_t t = mine[i]; mine[i] = mine[j]; mine[j] = t;
            rfFormatIds(mine, gCfg.rfIds, sizeof(gCfg.rfIds));
            moved = true;
            return;
        }
    });
    return moved;
}

void rfRemoveRejected()
{
    for (RfSensorReading& r : gRfSensors)
        // Davis (exclusive mode) knows no "Only my sensors", but a hidden one goes too
        if (r.used && (r.proto == RF_PROTO_DAVIS ? rfStateOf(r.id) == RF_STATE_HIDDEN : !rfIdAccepted(r.id)))
            r = RfSensorReading();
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
