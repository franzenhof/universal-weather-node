#include "ph_live.h"
#include "names.h"
#include "value_pool.h"
#include "value_read.h"
#include "value_meta.h"
#include "computed.h"
#include "config.h"
#include "air_chips.h"
#include "board_sensors.h"
#include "board_table.h"
#include "globals.h"
#include "sources.h"
#include "station_table.h"
#include "sensors.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_io.h"
#include "time_sync.h"
#include "records.h"
#include "derived.h"
#include "view_state.h"
#include "views.h"
#include <memory>
#include <new>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void phLiveInit(PhLive& l, const WindStats* w10, bool liveScalars)
{
    l = PhLive();
    const StationSnap stn = stSnap();
    l.live = liveScalars ? srcLive() : static_cast<const SrcValues&>(stn);   // display: newest per packet; else the cycle snapshot
    l.rainMm = stn.base.rainMm; l.rainRateMmH = stn.base.rainRateMmH; l.rainTotalMm = stn.rainTotalMm;
    if (w10) {
        l.windValid = w10->valid && srcActive(SV_WIND);
        l.windMs = w10->meanMs; l.gustMs = w10->gustMs; l.dirDeg = w10->dirValid ? w10->dirDeg : stn.base.windDirDeg;
    } else {
        l.windValid = stn.windOk();
        l.windMs = stn.base.windSpeedMs; l.gustMs = stn.base.windGustMs; l.dirDeg = stn.base.windDirDeg;
    }
    derivedNow(l.d, l.windMs, l.dirDeg);
    int64_t e;
    if (epochNow(e)) {
        time_t t = (time_t)e;
        struct tm u, lt;
        gmtime_r(&t, &u);
        localTimeOf(t, lt);
        strftime(l.timeUtc, sizeof(l.timeUtc), "%Y-%m-%d %H:%M:%S", &u);
        strftime(l.timeLocal, sizeof(l.timeLocal), "%Y-%m-%d %H:%M:%S", &lt);
        snprintf(l.epoch, sizeof(l.epoch), "%lld", (long long)e);
    }
}

// view_state.cpp (the views of a value); this weak default (host builds without it) = none
__attribute__((weak)) bool vwRead(uint32_t, const char*, ViewId, float&, uint32_t&) { return false; }

namespace {
bool num(PhValue& o, PhKind k, float v, int dec = -1) { o.kind = k; o.v = v; o.decimals = (int8_t)dec; return true; }
bool text(PhValue& o, const char* s) { if (!s || !*s) return false; o.kind = PK_TEXT; o.text = s; return true; }

// A fixed key of a sensor in the radio table (its decoded field in the pool, the placeholder decimals of the key); "batt" the receiver's flag.
bool rfLookup(uint32_t owner, const char* f, PhValue& o)
{
    float v;
    uint32_t age;
    if (!vrdRead(owner, f, v, age)) return false;   // present and fresh (value_read.cpp: the one definition)
    const RfKey* k = rfKey(f);   // "batt": no row, a plain number
    return k ? num(o, VP_QUANTITIES[k->quantity].kind, v, k->phDecimals) : num(o, PK_PLAIN, v);
}
// A sensor's value by NameRef (names.h) through vrdRead() (the value pool): a radio sensor's fixed key with the placeholder
// decimals of the key, the pool values that have no fixed key ("<id>.soil_moisture", "<id>.weather_temp" of a network sensor),
// board and computed values - and the view ".age" (seconds since the last update). *known: the name is
// a value the sensor has or can have (any valid key of a network sensor: what arrives is only known after the first message,
// so a saved formula must not fail before it; a computed value is known before its first result).
bool valueRead(const NameRef& r, PhValue& o, bool* known)
{
    const uint32_t owner = r.owner;
    const char* key = r.key;
    ViewId view = VW_NONE;
    if (r.view[0]) {
        view = viewByName(r.view);
        if (view == VW_NONE) return false;
    }
    const bool age = view == VW_AGE;
    bool fixed = !strcmp(key, "batt");
    for (int k = 0; k < PH_RF_FIELD_COUNT && !fixed; k++) fixed = !strcmp(key, phRfField(k));
    const int slot = vpFind(owner, key);
    const int net = netSlotOfId(owner);
    const int board = btIndexOfTableId(owner);
    if (known) *known = (fixed && !age) || slot >= 0 || net >= 0 || (board >= 0 && btFieldValid(board, key)) || compDefinesKey(owner, key);
    if (view != VW_NONE && !age) {   // the other views of the value (views.h): windows, today's extremes, the history
        float vv;
        uint32_t at;
        if (!vwRead(owner, key, view, vv, at)) return false;
        PhKind base = PK_PLAIN;
        int dec = -1;
        LogicalSensor e;
        if (board >= 0) base = !strcmp(key, "temp") || !strcmp(key, "sky") ? PK_TEMP : !strcmp(key, "press") ? PK_PRESS : PK_PLAIN;
        else {
            const RfKey* rk = fixed ? rfKey(key) : nullptr;
            const uint8_t q = rk ? rk->quantity : lsGetBySourceId(owner, e) ? vmQuantity(e.internalId, key) : (uint8_t)VQ_NUMBER;
            const VpQuantityInfo& qi = VP_QUANTITIES[q < VQ_COUNT ? (int)q : (int)VQ_NUMBER];
            base = qi.kind;
            if (qi.kind == PK_PLAIN && q != VQ_NUMBER) dec = (int)qi.decimals;
        }
        return num(o, viewResultKind(view, base), vv, dec);
    }
    if (!age && fixed) {
        if (rfIndexOf(owner) >= 0 && rfLookup(owner, key, o)) return true;
    }
    float sv;
    uint32_t ageMs;
    if (age) return vrdAge(owner, key, ageMs) && num(o, PK_PLAIN, ageMs / 1000.0f, 0);   // the sample's own time: also when it is stale
    if (!vrdRead(owner, key, sv, ageMs)) return false;   // the one reader: fresh by valueFreshMs()
    if (board >= 0)   // board values have a known meaning (unit conversion in the display)
        return num(o, !strcmp(key, "temp") || !strcmp(key, "sky") ? PK_TEMP : !strcmp(key, "press") ? PK_PRESS : PK_PLAIN, sv);
    // a ★ / network / computed value: converted like the station's by what it measures (value_meta.h)
    LogicalSensor e;
    const uint8_t q = lsGetBySourceId(owner, e) ? vmQuantity(e.internalId, key) : (uint8_t)VQ_NUMBER;
    const VpQuantityInfo& qi = VP_QUANTITIES[q < VQ_COUNT ? (int)q : (int)VQ_NUMBER];
    return num(o, qi.kind, sv, qi.kind == PK_PLAIN && q != VQ_NUMBER ? (int)qi.decimals : -1);
}

bool builtinRead(const char* n, const PhLive& l, PhValue& o);
} // namespace

// A view of a station base row that is no named row of its own (names.h NK_STATION with a view): the view engine under the owner
// "station" (view_state.h), the result in the kind of the view's rule from the row's quantity.
bool phStationViewRead(const char* key, ViewId view, PhValue& o)
{
    const int row = stKeyIndex(key);
    if (row < 0 || view == VW_NONE) return false;
    float v;
    uint32_t at;
    if (!vwRead(VW_STATION_OWNER, key, view, v, at)) return false;
    const uint8_t q = COMP_STATION[row].quantity;
    const VpQuantityInfo& qi = VP_QUANTITIES[q < VQ_COUNT ? (int)q : (int)VQ_NUMBER];
    return num(o, viewResultKind(view, qi.kind), v, qi.kind == PK_PLAIN && q != VQ_NUMBER ? (int)qi.decimals : -1);
}

int phBoardNames(char names[][BS_ID_MAX + 8], int max)
{
    // the values the board sensors published (board_publish.cpp): "<custom ID>.<value>"
    LogicalSensor e[BT_COUNT];
    int ne = 0;
    for (int i = 0; i < BT_COUNT; i++) if (btGet(i, e[ne])) ne++;
    int n = 0;
    for (int i = 0; i < ne; i++) {
        int slots[VP_PER_OWNER];
        const int c = vpOwnerSlots(e[i].sourceId, slots, VP_PER_OWNER);
        for (int k = 0; k < c && n < max; k++) {
            char key[VP_KEY_LEN];
            // a name that does not fit is left out (a cut name would name another value)
            if (vpKeyOf(slots[k], key) && snprintf(names[n], BS_ID_MAX + 8, "%s.%s", e[i].customId, key) < (int)(BS_ID_MAX + 8)) n++;
        }
    }
    return n;
}

// records_store.cpp; this weak default (host builds without it) = none
__attribute__((weak)) bool recordsToday(Records&) { return false; }

namespace {
// The rows of K4 (station_table.h): numbers from the derived values and today's records; text rows give their code, flags 0 / 1,
// epochs are not numbers here (stReadTime()).
bool extraRow(int k, PhValue& o, const PhLive& l)
{
    const DerivedNow& d = l.d;
    const bool rain = srcActive(SV_RAIN);
    switch (k) {
        case SK_SOLAR: {
            float wm2;
            return srcLightSolar(wm2) && num(o, PK_PLAIN, wm2);
        }
        case SK_DIR_10M:    return d.wind10Valid && d.daily.wind10.dirValid && num(o, PK_PLAIN, d.daily.wind10.dirDeg, 0);
        case SK_WIND_RUN_TODAY: return d.windRunValid && num(o, PK_PLAIN, d.daily.windRunTodayM, 0);
        case SK_RAIN_YESTERDAY: return rain && d.rainValid && d.daily.yesterdayValid && num(o, PK_RAIN, d.daily.rainYesterdayMm);
        case SK_RAIN_WEEK:  return rain && d.rainValid && d.daily.valid && num(o, PK_RAIN, d.daily.rainWeekMm);
        case SK_RAIN_MONTH: return rain && d.rainValid && d.daily.valid && num(o, PK_RAIN, d.daily.rainMonthMm);
        case SK_RAIN_YEAR:  return rain && d.rainValid && d.daily.valid && num(o, PK_RAIN, d.daily.rainYearMm);
        case SK_RAIN_EVENT: return rain && d.rainValid && num(o, PK_RAIN, d.daily.rainEventValid ? d.daily.rainEventMm : 0.0f);
        case SK_SUN_TODAY:  return d.sunValid && d.daily.valid && num(o, PK_PLAIN, d.daily.sunTodaySec, 0);
        case SK_SUN_YESTERDAY: return d.sunValid && d.daily.valid && d.daily.yesterdayValid && num(o, PK_PLAIN, d.daily.sunYesterdaySec, 0);
        case SK_TEMP_TREND: return d.tempTrendValid && num(o, PK_TEMP_DELTA, d.tempDelta1hC, 1);   // a difference: x 1.8 for F, as /api/data
        case SK_DIR_TEXT:   return l.windValid && num(o, PK_PLAIN, (float)((int)((((l.dirDeg % 360) + 360) % 360 + 11.25f) / 22.5f) % 16), 0);
        case SK_PTEND_TEXT: return d.pressTrendValid && num(o, PK_PLAIN, (float)d.tendency, 0);
        case SK_WEATHER_TREND: { const int c = stTrendCode(d.weatherTrend); return d.pressTrendValid && c >= 0 && num(o, PK_PLAIN, (float)c, 0); }
        case SK_WARN_FROST: return d.warnValid && num(o, PK_PLAIN, (d.warnings & WARN_FROST) ? 1.0f : 0.0f, 0);
        case SK_WARN_FOG:   return d.warnValid && num(o, PK_PLAIN, (d.warnings & WARN_FOG) ? 1.0f : 0.0f, 0);
        case SK_WARN_SULTRY: return d.warnValid && num(o, PK_PLAIN, (d.warnings & WARN_SULTRY) ? 1.0f : 0.0f, 0);
        case SK_ABSHUM:     return d.absHumValid && num(o, PK_PLAIN, d.absHumGm3, 1);
        case SK_ET0_RATE:   return d.et0Valid && num(o, PK_RATE, d.et0MmH, 2);
        case SK_ET0_DAY:    return d.et0DayValid && num(o, PK_RAIN, d.et0DayMm);
        case SK_TEMP_MIN_TODAY: case SK_TEMP_MAX_TODAY: case SK_GUST_MAX_TODAY: {
            std::unique_ptr<Records> rec(new (std::nothrow) Records());   // ~430 bytes: not on the stack
            if (!rec || !recordsToday(*rec)) return false;
            const RecVal& v = k == SK_TEMP_MIN_TODAY ? rec->mn[RQ_TEMP][RP_TODAY] : k == SK_TEMP_MAX_TODAY ? rec->mx[RQ_TEMP][RP_TODAY] : rec->mx[RQ_GUST][RP_TODAY];
            return v.t && num(o, k == SK_GUST_MAX_TODAY ? PK_SPEED : PK_TEMP, v.v);
        }
        default: return false;
    }
}
} // namespace

bool stReadTime(int key, const PhLive& l, int64_t& epoch)
{
    if (!l.d.rainValid) return false;
    if (key == SK_LAST_RAIN)        { epoch = l.d.daily.lastRainEpoch; return epoch > 0; }
    if (key == SK_RAIN_EVENT_START) { epoch = l.d.daily.rainEventStartEpoch; return l.d.daily.rainEventValid && epoch > 0; }
    return false;
}

bool phStationLookup(const char* key, PhValue& o, const PhLive& l)
{
    const CompStationValue* sv = compStationFind(key);
    if (!sv) return false;
    const int row = (int)(sv - COMP_STATION);
    if (row >= SK_SOLAR) return extraRow(row, o, l);
    if (!strcmp(sv->key, "rain.delta")) return srcActive(SV_RAIN) && num(o, PK_RAIN, l.rainMm);   // the cycle's rain (an increase)
    if (sv->placeholder) return builtinRead(sv->placeholder, l, o);
    if (!strcmp(sv->key, "vpd"))       return l.d.vpdValid && num(o, PK_PLAIN, l.d.vpdKpa, 2);
    if (!strcmp(sv->key, "cloudbase")) return l.d.cloudValid && num(o, PK_PLAIN, l.d.cloudBaseM, 0);
    return false;
}

namespace {
bool builtinRead(const char* n, const PhLive& l, PhValue& o)
{
    const DerivedNow& d = l.d;
    if (!strcmp(n, "temp"))      return l.live.tempValid && num(o, PK_TEMP, l.live.tempC);
    if (!strcmp(n, "hum"))       return l.live.humValid && num(o, PK_PLAIN, l.live.humidity);   // its own source: also without a temperature
    if (!strcmp(n, "dew"))       return d.dewValid && num(o, PK_TEMP, d.dewPointC);
    if (!strcmp(n, "feels"))     return d.feelsValid && num(o, PK_TEMP, d.feelsLikeC);
    if (!strcmp(n, "qnh"))       return l.live.qnhValid && num(o, PK_PRESS, l.live.pressSeaHpa);
    if (!strcmp(n, "press"))     return l.live.pressValid && num(o, PK_PRESS, l.live.pressAbsHpa);
    if (!strcmp(n, "ptend3h"))   return d.pressTrendValid && num(o, PK_PRESS, d.pressDelta3hHpa);
    if (!strcmp(n, "wind"))      return l.windValid && num(o, PK_SPEED, l.windMs);
    if (!strcmp(n, "gust"))      return l.windValid && num(o, PK_SPEED, l.gustMs);
    if (!strcmp(n, "dir"))       return l.windValid && num(o, PK_PLAIN, l.dirDeg);
    if (!strcmp(n, "wind_10m"))  return d.wind10Valid && num(o, PK_SPEED, d.daily.wind10.meanMs);
    if (!strcmp(n, "gust_10m"))  return d.wind10Valid && num(o, PK_SPEED, d.daily.wind10.gustMs);
    if (!strcmp(n, "dir_10m"))   return d.wind10Valid && d.daily.wind10.dirValid && num(o, PK_PLAIN, d.daily.wind10.dirDeg, 0);
    if (!strcmp(n, "bft"))       return d.wind10Valid && num(o, PK_PLAIN, d.beaufort, 0);
    if (!strcmp(n, "windrun_day")) return d.windRunValid && num(o, PK_PLAIN, d.daily.windRunTodayM / 1000.0f, 1);   // km
    const bool rain = srcActive(SV_RAIN);
    if (!strcmp(n, "rain_day"))  return rain && d.daily.valid && num(o, PK_RAIN, d.daily.rainTodayMm);
    if (!strcmp(n, "rain_1h"))   return rain && d.rainValid && num(o, PK_RAIN, d.rain1hMm);
    if (!strcmp(n, "rain_24h"))  return rain && d.rainValid && num(o, PK_RAIN, d.rain24hMm);
    if (!strcmp(n, "rain_event")) return rain && d.rainValid && num(o, PK_RAIN, d.daily.rainEventValid ? d.daily.rainEventMm : 0.0f);
    if (!strcmp(n, "rain_rate")) return rain && num(o, PK_RATE, l.rainRateMmH);
    if (!strcmp(n, "uv")) {
        return l.live.uvIndexValid && num(o, PK_PLAIN, l.live.uvIndex, 1);
    }
    if (!strcmp(n, "lux"))       return l.live.lightValid && num(o, PK_PLAIN, l.live.lightLux);
    if (!strcmp(n, "solar")) {
        float wm2;
        return srcLightSolar(wm2) && num(o, PK_PLAIN, wm2);
    }
    // board I2C values (sensors.h I2cExtra)
    if (!strcmp(n, "sky"))   return gI2c.skyOk && num(o, PK_TEMP, gI2c.skyC);
    if (!strcmp(n, "cloud")) return gI2c.skyOk && num(o, PK_PLAIN, gI2c.cloudPct, 0);
    if (!strcmp(n, "co2"))   return gI2c.co2Ok && num(o, PK_PLAIN, gI2c.co2Ppm, 0);
    if (!strcmp(n, "volt"))  return gI2c.powerOk && num(o, PK_PLAIN, gI2c.busV, 2);
    if (!strcmp(n, "amps"))  return gI2c.powerOk && num(o, PK_PLAIN, gI2c.currentA, 3);
    if (!strcmp(n, "watts")) return gI2c.powerOk && num(o, PK_PLAIN, gI2c.powerW, 1);
    if (n[0] == 'a' && n[1] == 'i' && n[2] == 'n' && n[3] >= '1' && n[3] <= '4' && !n[4]) {
        const int ch = n[3] - '1';
        return gI2c.ainOk[ch] && num(o, PK_PLAIN, gI2c.ain[ch], 2);
    }
    if (!strcmp(n, "time_utc"))   return text(o, l.timeUtc);
    if (!strcmp(n, "time_local")) return text(o, l.timeLocal);
    if (!strcmp(n, "epoch"))      return text(o, l.epoch);
    if (!strcmp(n, "station"))    return text(o, gCfg.deviceName);
    if (!strcmp(n, "lat"))        return text(o, gCfg.latitude);
    if (!strcmp(n, "lon"))        return text(o, gCfg.longitude);
    if (!strcmp(n, NAME_RAIN_TOTAL)) return srcActive(SV_RAIN) && num(o, PK_RAIN, l.rainTotalMm);   // the station's running total
    return false;
}
} // namespace

bool nameRead(const NameRef& r, const PhLive* live, PhValue& o, bool* known)
{
    if (known) *known = false;
    switch (r.kind) {
        case NK_BUILTIN: return live && builtinRead(nameBuiltin(r.builtin), *live, o);
        case NK_STATION:
            if (r.view[0]) return phStationViewRead(r.key, viewByName(r.view), o);
            return live && phStationLookup(r.key, o, *live);
        case NK_VALUE:   return valueRead(r, o, known);
        default:         return false;
    }
}

bool phLiveLookup(const char* n, PhValue& o, void* ctx)
{
    NameRef r;
    bool ok = nameBuiltinOf(n, r);
    if (!ok) lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(n, t, r); });   // the table only for sensor names
    return ok && nameRead(r, static_cast<const PhLive*>(ctx), o);
}

void stNumbersEach(StNumberFn fn, void* ctx)
{
    std::unique_ptr<PhLive> l(new (std::nothrow) PhLive());   // not on the loop task's stack
    if (!l) return;
    phLiveInit(*l, nullptr, false);
    for (int i = 0; i < COMP_STATION_COUNT; i++) {
        if (COMP_STATION[i].type != STY_NUMBER) continue;
        PhValue o;
        if (phStationLookup(COMP_STATION[i].key, o, *l)) fn(i, o.v, ctx);
    }
}

bool stReadNumber(const char* key, float& v)
{
    PhLive l;
    phLiveInit(l, nullptr, false);
    PhValue o;
    if (!phStationLookup(key, o, l)) return false;
    v = o.v;
    return true;
}
