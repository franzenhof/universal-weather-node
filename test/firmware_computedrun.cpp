// Computed values, device side (src/computed_run.cpp): the cycle writes the pool in dependency order, level by level
// around the station values, no value now = a value without a number, the stores and what reads them.
#include "Arduino.h"
#include "computed.h"
#include "globals.h"
#include "ls_host.h"
#include "ph_live.h"
#include "station_ref.h"
#include "value_meta.h"
#include "value_pool.h"
#include "value_read.h"
#include "net_sensor.h"
#include "value_out.h"
#include "config_migrate.h"
#include "astro.h"
#include "time_sync.h"
#include "station_table.h"
#include "view_state.h"
#include "derived_now.h"
#include "station_derived.h"
#include "sources.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

// the view engine's answer for the station's humidity (the engine itself: test/firmware_viewread.cpp)
bool vwRead(uint32_t owner, const char* key, ViewId view, float& v, uint32_t& at)
{
    if (owner != VW_STATION_OWNER || strcmp(key, "hum") || view != VW_MAX24H) return false;
    v = 77.0f; at = 0;
    return true;
}

// the generic part of the outputs in `bits`, selected values without a number included (outForEach, value_out.h)
static int collectOut(OutValue* out, int max, uint16_t bits)
{
    int n = 0;
    outForEach(bits, (uint8_t)OW_NO_NUMBER, [&](const OutValue& i) { if (n < max) out[n++] = i; });
    return n;
}

// what computed_run.cpp / ph_live.cpp want from the device
bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }

static uint32_t seq = 0;
static uint32_t rnd() { return 0x500001u + seq++ * 17; }
static const uint32_t G0 = compSensorId(0), G1 = compSensorId(1);

static void put(CompSettings& s, int i, int group, const char* key, const char* f, uint8_t q = VQ_NUMBER)
{
    s.v[i].group = (uint8_t)group; s.v[i].quantity = q;
    strcpy(s.v[i].key, key); strcpy(s.v[i].f, f);
}
static bool read(uint32_t owner, const char* key, float& v)
{
    uint32_t age;
    return vrdRead(owner, key, v, age);
}
static std::string iid(uint32_t sourceId) { return lsTestTable().s[lsFindBySourceId(lsTestTable(), sourceId)].internalId; }
static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }
// one level of this cycle's plan by hand (the station snapshot set by the test in between, no publish)
static int level(int k)
{
    CompPlan plan;
    return compPlanNow(plan) ? compCycle(plan, k) : 0;
}

int main()
{
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    vpClearAll();
    int e = lsAdd(lsTestTable(), G0, "gh", rnd); assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "gh"));
    e = lsAdd(lsTestTable(), G1, "air", rnd);    assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "air"));

    static_cast<SrcValues&>(stTestSnap()) = SrcValues();
    stTestSnap().tempValid = true; stTestSnap().tempC = 20.0f; stTestSnap().humValid = true; stTestSnap().humidity = 50.0f;

    std::unique_ptr<CompSettings> s(new CompSettings());
    s->on[0] = s->on[1] = 1;
    // page order is the opposite of the dependency order; B uses station.*
    put(*s, 0, 0, "top",  "gh.mid + 1");               // A, third
    put(*s, 1, 0, "mid",  "air.base * 2");             // A, second
    put(*s, 2, 1, "base", "5");                        // A, first
    put(*s, 3, 0, "dew",  "dewpoint(station.temp, station.hum)", VQ_TEMPERATURE);   // B
    put(*s, 4, 1, "twice", "station.temp * 2");        // B
    put(*s, 5, 1, "chain", "gh.dew + air.twice");      // B through both
    put(*s, 6, 1, "bad",  "dewpoint(1)");              // a formula error (wrong number of parameters)
    put(*s, 7, 1, "nodata", "nope + 1");              // a name gone since the save: no value, no error
    put(*s, 8, 1, "hmax", "station.hum.max24h + 1");   // B: a view of a station base row (the view engine)
    assert(compSettingsWrite(*s));
    assert(compOn() && compDefinesKey(G0, "top") && compDefinesKey(G1, "base") && !compDefinesKey(G0, "base") && !compDefinesKey(0x300000AAu, "top"));
    uint8_t q;
    assert(compValueQuantity(G0, "dew", q) && q == VQ_TEMPERATURE && !compValueQuantity(G0, "zzz", q));
    assert(vmDefaultQuantity(iid(G0).c_str(), "dew") == VQ_TEMPERATURE && vmQuantity(iid(G0).c_str(), "dew") == VQ_TEMPERATURE);

    // level 0: only the values without station.*, in dependency order within one cycle
    level(0);
    float v;
    assert(read(G1, "base", v) && near(v, 5) && read(G0, "mid", v) && near(v, 10) && read(G0, "top", v) && near(v, 11));
    assert(!read(G0, "dew", v) && !read(G1, "twice", v) && !read(G1, "chain", v));   // level 1 not run yet
    assert(!read(G1, "nodata", v) && compLastErr(7) == FE_OK && !read(G1, "bad", v) && compLastErr(6) == FE_ARGS && compLastErr(2) == FE_OK);
    // the station values are resolved (here: the snapshot changes), then level 1 sees THIS cycle's values
    stTestSnap().tempC = 25.0f;
    level(1); level(2);
    assert(read(G1, "twice", v) && near(v, 50));
    assert(read(G0, "dew", v) && near(v, dewPointC(25.0f, 50.0f)));
    assert(read(G1, "chain", v) && near(v, dewPointC(25.0f, 50.0f) + 50.0f));
    assert(compStationRead("temp", v) && near(v, 25.0f) && !compStationRead("nope", v));
    assert(read(G1, "hmax", v) && near(v, 78.0f));

    // station.dew read through the live placeholders is the station's own number
    {
        PhLive l;
        phLiveInit(l, nullptr, false);
        PhValue o;
        assert(phLiveLookup("station.dew", o, &l) && near(o.v, dewPointC(25.0f, 50.0f)));
        assert(phLiveLookup("station.vpd", o, &l) && o.v > 0 && phLiveLookup("station.cloudbase", o, &l));
        assert(!phLiveLookup("station.nope", o, &l));
        // a view of a base row goes to the view engine, also without a live snapshot (formulas)
        assert(phLiveLookup("station.hum.max24h", o, &l) && near(o.v, 77.0f) && !phLiveLookup("station.hum.min24h", o, &l));
        const FormulaResult fr = compCheck("station.hum.max24h + 1");
        assert(fr.err == FE_OK);
    }

    // a failing formula: no number NOW (not the last good one); the key stays in the list
    stTestSnap().humValid = false;
    put(*s, 3, 0, "dew", "if station.hum > 0 then 1 endif", VQ_TEMPERATURE);   // station.hum has no value now
    assert(compSettingsWrite(*s));
    level(0); level(1); level(2);
    assert(!read(G0, "dew", v));
    char keys[VP_PER_OWNER][VP_KEY_LEN];
    bool have = false;
    const int nk = vrdKeys(G0, keys, VP_PER_OWNER);
    for (int i = 0; i < nk; i++) if (!strcmp(keys[i], "dew")) have = true;
    assert(have);
    stTestSnap().humValid = true;

    // a group that is off writes nothing (and its old values are not refreshed)
    s->on[1] = 0;
    assert(compSettingsWrite(*s));
    const int slot = vpFind(G1, "base");
    VpSample before; assert(slot >= 0 && vpRead(slot, before));
    delay(5);
    level(0);
    VpSample after; assert(vpRead(slot, after) && after.atMs == before.atMs);
    s->on[1] = 1;
    assert(compSettingsWrite(*s));

    // a key that disappears leaves the pool; the others stay
    assert(vpFind(G1, "base") >= 0);
    put(*s, 2, 1, "base2", "5");
    assert(compSettingsWrite(*s));
    assert(vpFind(G1, "base") < 0 && vpFind(G1, "twice") < 0);   // the group's pool was reset
    assert(!compDefinesKey(G1, "base") && compDefinesKey(G1, "base2"));
    level(0);
    assert(vpFind(G1, "base2") >= 0);

    // freshness: computed values and network values use the same window
    assert(valueFreshMs(G0) >= 1000);

    // a cycle through the station: a station source on a value that reads that station field is refused with the path; a value
    // that reads other station fields (or is level 0) is fine
    {
        put(*s, 3, 0, "dew", "dewpoint(station.temp, station.hum)", VQ_TEMPERATURE);
        assert(compSettingsWrite(*s));
        SvWhy w;
        char path[96];
        const std::string refB = "@" + iid(G0) + ".dew";
        assert(!svRefCheck(SV_TEMP, refB.c_str(), w, path, sizeof(path)) && w == SVW_CYCLE);
        assert(strstr(path, "station.temp") && strstr(path, "gh.dew") && strstr(path, " -> "));
        assert(svRefCheck(SV_TEMP, refB.c_str(), w) == false && w == SVW_CYCLE);   // the path is optional
        const std::string refA = "@" + iid(G0) + ".top";
        w = SVW_OK;
        // a station value takes a value of the right quantity only: top is a plain number, temperature needs a temperature
        put(*s, 0, 0, "top", "gh.mid + 1", VQ_TEMPERATURE);
        assert(compSettingsWrite(*s));
        assert(svRefCheck(SV_TEMP, refA.c_str(), w));
        // the sensor form on a computed entry: the natural key (temp) of a value that reads station.* is a cycle too
        put(*s, 8, 0, "temp", "station.temp + 0", VQ_TEMPERATURE);
        assert(compSettingsWrite(*s));
        assert(!svRefCheck(SV_TEMP, ("@" + iid(G0)).c_str(), w) && w == SVW_CYCLE);
        assert(compOn());
    }

    // Auto never picks a computed group: with a computed "temp" present the station still reads its own source
    {
        assert(compDefinesKey(G0, "temp"));
        float t;
        assert(compStationRead("temp", t) && near(t, 25.0f));
    }

    // the humidity's source may use station.temp (the temperature is resolved first): it runs at level 1,
    // before the humidity is read; one that uses station.hum (itself) or a later station value is a cycle
    {
        put(*s, 9, 1, "hum_t", "station.temp * 2", VQ_HUMIDITY);            // T
        put(*s, 10, 1, "hum_t2", "air.hum_t + 1", VQ_HUMIDITY);             // T through a T value
        put(*s, 11, 1, "hum_self", "station.hum + 1", VQ_HUMIDITY);         // uses station.hum
        put(*s, 12, 1, "hum_dew", "station.dew + 1", VQ_HUMIDITY);          // dew uses the humidity
        put(*s, 13, 1, "hum_p", "station.press + station.temp", VQ_HUMIDITY);   // another station value than the temperature
        put(*s, 14, 1, "t_t", "station.temp + 1", VQ_TEMPERATURE);          // a temperature that uses the temperature
        assert(compSettingsWrite(*s));
        const std::string t1 = "@" + iid(G1) + ".hum_t", t2 = "@" + iid(G1) + ".hum_t2", self = "@" + iid(G1) + ".hum_self";
        const std::string dew = "@" + iid(G1) + ".hum_dew", hp = "@" + iid(G1) + ".hum_p";
        SvWhy w;
        assert(svRefCheck(SV_HUM, t1.c_str(), w) && svRefCheck(SV_HUM, t2.c_str(), w));
        char path[96];
        assert(!svRefCheck(SV_HUM, self.c_str(), w, path, sizeof(path)) && w == SVW_CYCLE && strstr(path, "station.hum") && strstr(path, "air.hum_self"));
        assert(!svRefCheck(SV_HUM, dew.c_str(), w) && w == SVW_CYCLE);      // the dew point reads the humidity
        assert(svRefCheck(SV_HUM, hp.c_str(), w));                          // other station fields than its own: no cycle
        const std::string tt = "@" + iid(G1) + ".t_t";
        assert(!svRefCheck(SV_TEMP, tt.c_str(), w) && w == SVW_CYCLE);      // not for the temperature itself
        // the station's humidity from hum_t: its readers wait for the publish after level 1 (C10 levels; 4.1's stage T)
        snprintf(gCfg.stationRef[SV_HUM], sizeof(gCfg.stationRef[SV_HUM]), "%s", t1.c_str());
        CompSettings cs; compSettingsRead(cs);
        std::unique_ptr<CompPlan> plan(new CompPlan());
        bool ok = false;
        lsWithTable([&](const LogicalSensorTable& t) {
            StationInputs in;
            compStationInputs(cs, t, gCfg.stationRef, gCfg.windPartRef, in);
            ok = compOrder(cs, t, in, *plan, nullptr, 0);
        });
        assert(ok && plan->fieldLevel[SV_HUM] == 1 && plan->maxLevel == 2);
        for (int q = 1; q < plan->n; q++) assert(plan->level[plan->order[q - 1]] <= plan->level[plan->order[q]]);
        // evaluation: level 1 computes it from the temperature, the humidity is published, level 2 reads it
        stTestSnap().tempC = 17.0f; stTestSnap().humValid = false;
        vpClearAll();
        assert(compPlanNow(*plan) && plan->maxLevel == 2);
        assert(compCycle(*plan, 0) > 0);                                     // level 0 is published by srcUpdateCycle()
        assert(!read(G1, "hum_t", v));
        assert(compCycle(*plan, 1) >= 2);
        assert(read(G1, "hum_t", v) && near(v, 34.0f) && read(G1, "hum_t2", v) && near(v, 35.0f));
        assert(!read(G1, "hum_self", v));                                    // still waits for the humidity
        assert(compCycle(*plan, 2) >= 2);
        snprintf(gCfg.stationRef[SV_HUM], sizeof(gCfg.stationRef[SV_HUM]), "auto");
        stTestSnap().tempC = 25.0f; stTestSnap().humValid = true;
        put(*s, 9, 1, "", ""); put(*s, 10, 1, "", ""); put(*s, 11, 1, "", ""); put(*s, 12, 1, "", ""); put(*s, 13, 1, "", ""); put(*s, 14, 1, "", "");
        assert(compSettingsWrite(*s));
    }

    // a cycle among the values: the store refuses to plan (nothing runs), the write says so
    {
        CompSettings c;
        c.on[0] = 1;
        put(c, 0, 0, "a", "gh.b"); put(c, 1, 0, "b", "gh.a");
        assert(!compSettingsWrite(c));
        vpClearAll();
        level(0); level(1); level(2);
        assert(vpFind(G0, "a") < 0);
    }

    // migrated values reach the free outputs (MQTT / HA / Influx / metrics all read outForEach): out flag on + a value in the pool
    {
        CompSettingsV1 v1;
        v1.slot[0].on = 1;
        strcpy(v1.slot[0].f[VF_TEMP], "21.5");
        strcpy(v1.slot[0].f[VF_WIND], "3");
        char cn[200];
        CompSettings mig;
        vmTestTable() = ValueMetaTable();
        assert(cmComputed(v1, lsTestTable(), mig, cn, sizeof cn) == 0);
        cmComputedMeta(mig, lsTestTable(), vmTestTable());
        assert(compSettingsWrite(mig));
        vpClearAll();
        level(0); level(1); level(2);
        OutValue o[16];
        const int c = collectOut(o, 16, OB_LEGACY);
        bool temp = false, wind = false;
        for (int i = 0; i < c; i++) {
            if (!strcmp(o[i].key, "temp") && near(o[i].v, 21.5f)) temp = true;
            if (!strcmp(o[i].key, "wind") && near(o[i].v, 3.0f)) wind = true;
        }
        assert(temp && wind);
        // GitHub #32: a stored HA flag on station.sun (a base row without a number of its own) sends nothing, not even an empty entity;
        // a flag on a station row that has a number still goes out
        assert(vmSetOutBit(vmTestTable(), VM_STATION, "sun", OB_HA, true) && vmSetOutBit(vmTestTable(), VM_STATION, "wind_run", OB_MQTT, true));
        assert(vmSetOutBit(vmTestTable(), VM_STATION, "solar", OB_MQTT, true));   // off by default: a generic value
        const int c2 = collectOut(o, 16, (uint16_t)(obMask(OB_HA) | obMask(OB_MQTT)));
        bool base = false, control = false;
        for (int i = 0; i < c2; i++) {
            if (o[i].station && (!strcmp(o[i].key, "sun") || !strcmp(o[i].key, "wind_run"))) base = true;
            if (o[i].station && !strcmp(o[i].key, "solar")) control = true;
        }
        assert(!base && control);
    }

    // the whole cycle through the real loop (compStationCycle: levels with the station's publishes by srcUpdateCycle() /
    // srcRecompute()): every station value of THIS cycle, also over formulas that read the station (C10)
    {
        CompSettings c;
        c.on[0] = c.on[1] = 1;
        put(c, 0, 1, "lux", "50000", VQ_ILLUMINANCE);                     // level 0
        put(c, 1, 0, "uv",  "station.lux / 10000", VQ_UV_INDEX);          // Gyvate: UV over station.lux, level 1
        put(c, 2, 1, "t",   "17", VQ_TEMPERATURE);                         // level 0
        put(c, 3, 1, "hum", "station.temp * 2", VQ_HUMIDITY);              // humidity over station.temp, level 1
        put(c, 4, 0, "p",   "station.hum + station.uv + 960", VQ_PRESSURE);   // level 2: reads two level-1 fields
        put(c, 5, 0, "pp",  "station.press + 1", VQ_PRESSURE);             // level 3: reads the level-2 field
        put(c, 6, 0, "gust", "station.wind + 1", VQ_WIND_SPEED);          // a gust part that reads the wind
        put(c, 7, 1, "w",   "3", VQ_WIND_SPEED);
        assert(compSettingsWrite(c));
        const std::string g0 = "@" + iid(G0), g1 = "@" + iid(G1);
        {   // the save checks: UV over station.lux and the chain are fine, a field fed by a value that reads it is a cycle
            SvWhy w;
            char path[96];
            assert(svRefCheck(SV_UV, (g0 + ".uv").c_str(), w) && svRefCheck(SV_PRESS, (g0 + ".p").c_str(), w));
            assert(!svRefCheck(SV_PRESS, (g0 + ".pp").c_str(), w, path, sizeof(path)) && w == SVW_CYCLE && strstr(path, "station.press") && strstr(path, "gh.pp"));
            svSetRef(SV_WIND, (g1 + ".w").c_str());   // a single value as the wind: its gust is a second value
            assert(!windPartCheck(0, (g0 + ".gust").c_str(), w, path, sizeof(path)) && w == SVW_CYCLE && strstr(path, "station.wind") && strstr(path, "gh.gust"));
            assert(windPartCheck(1, "", w));
            // a 4.1 config stored that gust cycle unchecked: an unrelated candidate is not refused for it
            strlcpy(gCfg.windPartRef[0], (g0 + ".gust").c_str(), sizeof(gCfg.windPartRef[0]));
            assert(svRefCheck(SV_UV, (g0 + ".uv").c_str(), w, path, sizeof(path)) && !path[0]);
            assert(!svRefCheck(SV_PRESS, (g0 + ".pp").c_str(), w) && w == SVW_CYCLE);   // a new cycle still is
            gCfg.windPartRef[0][0] = '\0';
            svSetRef(SV_WIND, "auto");
        }
        svSetRef(SV_LIGHT, (g1 + ".lux").c_str());
        svSetRef(SV_UV, (g0 + ".uv").c_str());
        svSetRef(SV_TEMP, (g1 + ".t").c_str());
        svSetRef(SV_HUM, (g1 + ".hum").c_str());
        svSetRef(SV_PRESS, (g0 + ".p").c_str());
        std::unique_ptr<CompPlan> plan(new CompPlan());
        assert(compPlanNow(*plan) && plan->maxLevel == 3);
        assert(plan->fieldLevel[SV_LIGHT] == 0 && plan->fieldLevel[SV_UV] == 1 && plan->fieldLevel[SV_HUM] == 1 && plan->fieldLevel[SV_PRESS] == 2);
        static_cast<SrcValues&>(stTestSnap()) = SrcValues();
        vpClearAll();
        const uint32_t cycles = gSrcCycleCount;
        compStationCycle();
        assert(gSrcCycleCount == cycles + 1);                              // the once-per-cycle parts ran once
        const StationSnap st = stSnap();
        assert(st.lightValid && near(st.lightLux, 50000.0f));
        assert(st.uvIndexValid && near(st.uvIndex, 5.0f));                 // the station UV in the same cycle
        assert(st.tempValid && near(st.tempC, 17.0f) && st.humValid && near(st.humidity, 34.0f));
        assert(st.pressValid && near(st.pressAbsHpa, 999.0f));             // 34 + 5 + 960
        assert(read(G0, "pp", v) && near(v, 1000.0f));                     // read the pressure published after level 2
        // a change reaches the station in the cycle it happens in (not one cycle late)
        put(c, 0, 1, "lux", "20000", VQ_ILLUMINANCE);
        put(c, 2, 1, "t", "20", VQ_TEMPERATURE);
        assert(compSettingsWrite(c));
        compStationCycle();
        const StationSnap st2 = stSnap();
        assert(near(st2.uvIndex, 2.0f) && near(st2.humidity, 40.0f) && near(st2.pressAbsHpa, 1002.0f));
        assert(read(G0, "pp", v) && near(v, 1003.0f));
        // a cycle through a station field (stored unchecked): the save says so, the cycle still runs the rows without the
        // station's edges (as 4.1: the field reads last cycle's value)
        put(c, 1, 0, "uv", "station.uv + 1", VQ_UV_INDEX);
        assert(!compSettingsWrite(c) && compPlanNow(*plan) && plan->fieldLevel[SV_UV] == 0);
        compStationCycle();
        assert(near(stSnap().uvIndex, 2.0f) && read(G0, "uv", v) && near(v, 3.0f) && near(stSnap().humidity, 40.0f));
        // without a plan (a cycle among the values) the station is still published once
        CompSettings bad;
        bad.on[0] = 1;
        put(bad, 0, 0, "a", "gh.b"); put(bad, 1, 0, "b", "gh.a");
        assert(!compSettingsWrite(bad) && !compPlanNow(*plan));
        compStationCycle();
        assert(gSrcCycleCount == cycles + 4 && !stSnap().tempValid);       // the temperature's row is gone
        for (int k = 0; k < SV_COUNT; k++) svSetRef(k, "auto");
        static_cast<SrcValues&>(stTestSnap()) = SrcValues();
    }

    // the derived fields (C10 step 5): formulas of the formula language, computed by the engine; inputs and an own value
    {
        char f[FORMULA_MAX_LEN + 1];
        assert(dfFormula(DF_DEW, f, sizeof f) && !strcmp(f, "dewpoint(station.temp, station.hum)"));
        assert(dfFormula(DF_FEELS, f, sizeof f) && !strcmp(f, "feelslike(station.temp, station.hum, station.wind)"));
        assert(dfFormula(DF_VPD, f, sizeof f) && !strcmp(f, "vpd(station.temp, station.hum)"));
        assert(dfFormula(DF_CLOUDBASE, f, sizeof f) && !strcmp(f, "cloudbase(station.temp, station.hum)"));
        gCfg.altitudeM = 312;
        assert(dfFormula(DF_QNH, f, sizeof f) && !strcmp(f, "qnh(station.press, 312)"));
        gCfg.pressReduction = 1;
        assert(!dfFormula(DF_QNH, f, sizeof f) && !f[0]);   // QFF: built in
        gCfg.pressReduction = 0;
        for (int i = 0; i < DF_COUNT; i++) assert(dfIsDefault(i));
        // the defaults compute what the C code computes
        static_cast<SrcValues&>(stTestSnap()) = SrcValues();
        stTestSnap().tempValid = true; stTestSnap().tempC = 12.5f; stTestSnap().humValid = true; stTestSnap().humidity = 81.0f;
        DerivedNow d;
        derivedNow(d, 3.0f, 0);
        assert(d.dewValid && d.dewPointC == dewPointC(12.5f, 81.0f) && d.vpdValid && d.vpdKpa == vpdKpa(12.5f, 81.0f));
        assert(d.cloudValid && d.cloudBaseM == cloudBaseM(12.5f, dewPointC(12.5f, 81.0f)));
        assert(d.feelsValid && d.feelsLikeC == feelsLikeC(12.5f, 81.0f, true, 3.0f, srcActive(SV_WIND)));
        // inputs from another sensor's values, an own value
        CompSettings c;
        c.on[1] = 1;
        put(c, 0, 1, "t", "10", VQ_TEMPERATURE);
        put(c, 1, 1, "h", "80", VQ_HUMIDITY);
        put(c, 2, 1, "d", "3.5", VQ_TEMPERATURE);
        put(c, 3, 1, "p", "1000", VQ_PRESSURE);
        c.on[0] = 1;
        put(c, 4, 0, "x", "station.dew + 1", VQ_TEMPERATURE);
        assert(compSettingsWrite(c));
        vpClearAll();
        compStationCycle();
        const std::string a = "@" + iid(G1), g = "@" + iid(G0);
        SvWhy w;
        char path[96];
        assert(dfRefCheck(DF_DEW, 0, (a + ".t").c_str(), w) && dfRefCheck(DF_DEW, 1, (a + ".h").c_str(), w));
        assert(!dfRefCheck(DF_DEW, 0, (a + ".h").c_str(), w) && w == SVW_QUANTITY);       // a humidity is no temperature
        assert(!dfRefCheck(DF_DEW, 0, "station.hum", w) && w == SVW_QUANTITY && dfRefCheck(DF_DEW, 0, "station.temp", w));
        assert(!dfRefCheck(DF_DEW, 0, "station.dew", w) && w == SVW_FORM);                 // no derived field as an input
        assert(!dfRefCheck(DF_DEW, 0, "@L000000.t", w) && w == SVW_UNKNOWN);
        assert(!dfRefCheck(DF_DEW, -1, (a + ".h").c_str(), w) && w == SVW_QUANTITY);
        dfSetRef(DF_DEW, 0, (a + ".t").c_str());
        dfSetRef(DF_DEW, 1, (a + ".h").c_str());
        assert(!dfIsDefault(DF_DEW) && dfFormula(DF_DEW, f, sizeof f) && !strcmp(f, "dewpoint(air.t, air.h)"));
        derivedNow(d, 0.0f, 0);
        assert(d.dewValid && d.dewPointC == dewPointC(10.0f, 80.0f));
        float v;
        assert(compStationRead("dew", v) && v == dewPointC(10.0f, 80.0f));
        compStationCycle();
        assert(read(G0, "x", v) && near(v, dewPointC(10.0f, 80.0f) + 1.0f));         // a reader of station.dew sees it
        // an own value instead of the predefined formula
        assert(dfRefCheck(DF_DEW, -1, (a + ".d").c_str(), w));
        dfSetRef(DF_DEW, -1, (a + ".d").c_str());
        assert(dfFormula(DF_DEW, f, sizeof f) && !strcmp(f, "air.d"));
        stTestSnap().tempValid = true; stTestSnap().tempC = 12.5f; stTestSnap().humValid = true; stTestSnap().humidity = 81.0f;
        derivedNow(d, 0.0f, 0);
        assert(d.dewValid && near(d.dewPointC, 3.5f) && d.cloudValid && d.cloudBaseM == cloudBaseM(12.5f, dewPointC(12.5f, 81.0f)));
        // a cycle through a derived field is refused, with its path
        assert(!dfRefCheck(DF_DEW, -1, (g + ".x").c_str(), w, path, sizeof path) && w == SVW_CYCLE && !strcmp(path, "gh.x -> station.dew -> gh.x"));
        dfSetRef(DF_DEW, -1, "");
        dfSetRef(DF_DEW, 0, "");
        assert(!dfRefCheck(DF_DEW, 0, (g + ".x").c_str(), w, path, sizeof path) && w == SVW_CYCLE && strstr(path, "station.dew"));
        dfSetRef(DF_DEW, 1, "");
        // qnh from another pressure: the sea-level pressure has a value without a station pressure
        assert(dfRefCheck(DF_QNH, 0, (a + ".p").c_str(), w));
        dfSetRef(DF_QNH, 0, (a + ".p").c_str());
        compStationCycle();
        const StationSnap st = stSnap();
        assert(st.qnhValid && st.pressSeaHpa == seaLevelPressureHpa(1000.0f, 312));
        dfSetRef(DF_QNH, 0, "");
        compStationCycle();
        assert(!stSnap().qnhValid);
        // the status page's label follows the inputs the feels-like really reads: station 30 degC / 70 % = heat index; other inputs (10 degC / 80 %) = none;
        // an own value = none
        stTestSnap().tempValid = true; stTestSnap().tempC = 30.0f; stTestSnap().humValid = true; stTestSnap().humidity = 70.0f;
        derivedNow(d, 0.0f, 0);
        assert(d.feelsValid && d.heatIndex && !d.windChill && d.feelsLikeC == heatIndexC(30.0f, 70.0f));
        dfSetRef(DF_FEELS, 0, (a + ".t").c_str());
        dfSetRef(DF_FEELS, 1, (a + ".h").c_str());
        derivedNow(d, 0.0f, 0);
        assert(d.feelsValid && !d.heatIndex && !d.windChill && d.feelsLikeC == 10.0f);
        float iv;
        DfSource ds;
        ds.src = &stTestSnap();
        assert(dfInputNow(DF_FEELS, 0, ds, iv) && iv == 10.0f && dfInputNow(DF_FEELS, 1, ds, iv) && iv == 80.0f);
        assert(!dfInputNow(DF_FEELS, 2, ds, iv) && !dfInputNow(DF_FEELS, 3, ds, iv));   // no wind (windOn false); no such input
        dfSetRef(DF_FEELS, 0, "");
        dfSetRef(DF_FEELS, 1, "");
        dfSetRef(DF_FEELS, -1, (a + ".d").c_str());
        derivedNow(d, 0.0f, 0);
        assert(d.feelsValid && near(d.feelsLikeC, 3.5f) && !d.heatIndex && !d.windChill && dfHasOwnValue(DF_FEELS));
        dfSetRef(DF_FEELS, -1, "");
        assert(!dfHasOwnValue(DF_FEELS));
        for (int i = 0; i < DF_COUNT; i++) assert(dfIsDefault(i));
        static_cast<SrcValues&>(stTestSnap()) = SrcValues();
    }

    // a custom-ID rename follows into the stored formulas (names only), the others are untouched
    {
        CompSettings r;
        r.on[0] = 1;
        put(r, 0, 0, "a", "air.base + 1");
        put(r, 1, 1, "base", "5 + gh.zz");
        assert(compSettingsWrite(r));
        assert(compCustomIdRenamed("air", "luft") == 1 && compCustomIdRenamed("air", "air") == 0 && compCustomIdRenamed("nope", "x") == 0);
        CompSettings back;
        compSettingsRead(back);
        assert(!strcmp(back.v[0].f, "luft.base + 1") && !strcmp(back.v[1].f, "5 + gh.zz"));
        assert(compCustomIdRenameFits("luft", "garten") && compCustomIdRenameFits("luft", "luft") && compCustomIdRenameFits("nope", "x"));
    }
    // R-19 b: a longer custom ID that pushes one formula over FORMULA_MAX_LEN is refused BEFORE the rename (the settings keep the old ID);
    // compRenameName() would leave that formula on the old name, silently without a value
    {
        CompSettings r;
        r.on[0] = 1;
        std::string f = "air.base";
        while (f.size() + strlen(" + air.base") <= FORMULA_MAX_LEN - 4) f += " + air.base";   // 186-196 characters, 17 names
        put(r, 0, 0, "a", f.c_str());
        put(r, 1, 1, "base", "1");
        assert(compSettingsWrite(r));
        // the check and the rename agree
        for (const char* to : { "ai", "aire", "luft2", "garten_ost" }) {
            const bool fits = compCustomIdRenameFits("air", to);
            CompSettings c; compSettingsRead(c);
            int notFit = 0;
            compRenameName(c, "air", to, false, &notFit);
            assert(fits == (notFit == 0));
        }
        assert(compCustomIdRenameFits("air", "ai") && !compCustomIdRenameFits("air", "garten_ost"));
        CompSettings back;
        compSettingsRead(back);
        assert(!strcmp(back.v[0].f, f.c_str()));                           // the check wrote nothing
    }
    puts("ok");
    return 0;
}
