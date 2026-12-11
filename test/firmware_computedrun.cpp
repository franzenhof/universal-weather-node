// Computed values, device side (src/computed_run.cpp): the cycle writes the pool in dependency order with the two
// stages around the station values, no value now = a value without a number, the stores and what reads them.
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

    // stage A: only the values without station.*, in dependency order within one cycle
    compCycle(CP_A);
    float v;
    assert(read(G1, "base", v) && near(v, 5) && read(G0, "mid", v) && near(v, 10) && read(G0, "top", v) && near(v, 11));
    assert(!read(G0, "dew", v) && !read(G1, "twice", v) && !read(G1, "chain", v));   // B not run yet
    assert(!read(G1, "nodata", v) && compLastErr(7) == FE_OK && !read(G1, "bad", v) && compLastErr(6) == FE_ARGS && compLastErr(2) == FE_OK);
    // the station values are resolved (here: the snapshot changes), then stage B sees THIS cycle's values
    stTestSnap().tempC = 25.0f;
    compCycle(CP_TEMP); compCycle(CP_REST);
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
    compCycle(CP_A); compCycle(CP_TEMP); compCycle(CP_REST);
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
    compCycle(CP_A);
    VpSample after; assert(vpRead(slot, after) && after.atMs == before.atMs);
    s->on[1] = 1;
    assert(compSettingsWrite(*s));

    // a key that disappears leaves the pool; the others stay
    assert(vpFind(G1, "base") >= 0);
    put(*s, 2, 1, "base2", "5");
    assert(compSettingsWrite(*s));
    assert(vpFind(G1, "base") < 0 && vpFind(G1, "twice") < 0);   // the group's pool was reset
    assert(!compDefinesKey(G1, "base") && compDefinesKey(G1, "base2"));
    compCycle(CP_A);
    assert(vpFind(G1, "base2") >= 0);

    // freshness: computed values and network values use the same window
    assert(valueFreshMs(G0) >= 1000);

    // loop through the station: a station source on a stage-B value is refused, on a stage-A value it is not
    {
        put(*s, 3, 0, "dew", "dewpoint(station.temp, station.hum)", VQ_TEMPERATURE);
        assert(compSettingsWrite(*s));
        assert((compStationUse(G0, "dew") > 0) && (compStationUse(G1, "chain") > 0) && !(compStationUse(G0, "top") > 0) && !(compStationUse(G1, "base2") > 0));
        SvWhy w;
        const std::string refB = "@" + iid(G0) + ".dew";
        assert(!svRefCheck(SV_TEMP, refB.c_str(), w) && w == SVW_LOOP);
        const std::string refA = "@" + iid(G0) + ".top";
        w = SVW_OK;
        // a station value takes a value of the right quantity only: top is a plain number, temperature needs a temperature
        put(*s, 0, 0, "top", "gh.mid + 1", VQ_TEMPERATURE);
        assert(compSettingsWrite(*s));
        assert(svRefCheck(SV_TEMP, refA.c_str(), w));
        // the sensor form on a computed entry: the natural key (temp) of a stage-B value is a loop too
        put(*s, 8, 0, "temp", "station.temp + 0", VQ_TEMPERATURE);
        assert(compSettingsWrite(*s));
        assert(!svRefCheck(SV_TEMP, ("@" + iid(G0)).c_str(), w) && w == SVW_LOOP);
        assert(compOn());
    }

    // Auto never picks a computed group: with a computed "temp" present the station still reads its own source
    {
        assert(compDefinesKey(G0, "temp"));
        float t;
        assert(compStationRead("temp", t) && near(t, 25.0f));
    }

    // the humidity's source may use station.temp (the temperature is resolved first): stage T runs after the temperature,
    // before the humidity is read; one that uses station.hum (itself) or a later station value is a loop
    {
        put(*s, 9, 1, "hum_t", "station.temp * 2", VQ_HUMIDITY);            // T
        put(*s, 10, 1, "hum_t2", "air.hum_t + 1", VQ_HUMIDITY);             // T through a T value
        put(*s, 11, 1, "hum_self", "station.hum + 1", VQ_HUMIDITY);         // uses station.hum
        put(*s, 12, 1, "hum_dew", "station.dew + 1", VQ_HUMIDITY);          // dew uses the humidity
        put(*s, 13, 1, "hum_p", "station.press + station.temp", VQ_HUMIDITY);   // another station value than the temperature
        put(*s, 14, 1, "t_t", "station.temp + 1", VQ_TEMPERATURE);          // a temperature that uses the temperature
        assert(compSettingsWrite(*s));
        assert(compStationUse(G1, "hum_t") == 1 && compStationUse(G1, "hum_t2") == 1 && compStationUse(G1, "hum_self") == 2);
        assert(compStationUse(G1, "hum_dew") == 2 && compStationUse(G1, "hum_p") == 2 && compStationUse(G1, "base2") == 0);
        const std::string t1 = "@" + iid(G1) + ".hum_t", t2 = "@" + iid(G1) + ".hum_t2", self = "@" + iid(G1) + ".hum_self";
        const std::string dew = "@" + iid(G1) + ".hum_dew", hp = "@" + iid(G1) + ".hum_p";
        SvWhy w;
        assert(svRefCheck(SV_HUM, t1.c_str(), w) && svRefCheck(SV_HUM, t2.c_str(), w));
        assert(!svRefCheck(SV_HUM, self.c_str(), w) && w == SVW_LOOP);
        assert(!svRefCheck(SV_HUM, dew.c_str(), w) && w == SVW_LOOP);
        assert(!svRefCheck(SV_HUM, hp.c_str(), w) && w == SVW_LOOP);
        const std::string tt = "@" + iid(G1) + ".t_t";
        assert(!svRefCheck(SV_TEMP, tt.c_str(), w) && w == SVW_LOOP);       // not for the temperature itself
        // the plan: A, then T (dependency order), then the rest
        CompSettings cs; compSettingsRead(cs);
        std::unique_ptr<CompPlan> plan(new CompPlan());
        CompIssue issue;
        bool ok = false;
        lsWithTable([&](const LogicalSensorTable& t) { ok = compValidate(cs, t, *plan, issue); });
        assert(ok && plan->nT >= 2 && plan->n >= plan->nA + plan->nT);
        for (int q = 0; q < plan->nA; q++) assert(!plan->stageB[plan->order[q]]);
        for (int q = plan->nA; q < plan->nA + plan->nT; q++) assert(plan->stageT[plan->order[q]]);
        for (int q = plan->nA + plan->nT; q < plan->n; q++) assert(plan->stageB[plan->order[q]] && !plan->stageT[plan->order[q]]);
        // evaluation: the T phase computes it from the temperature, no later than that - the humidity is read afterwards
        stTestSnap().tempC = 17.0f; stTestSnap().humValid = false;
        vpClearAll();
        assert(compCycle(CP_A) > 0);
        assert(!read(G1, "hum_t", v));
        assert(compCycle(CP_TEMP) >= 2);
        assert(read(G1, "hum_t", v) && near(v, 34.0f) && read(G1, "hum_t2", v) && near(v, 35.0f));
        assert(!read(G1, "hum_self", v));                                    // still waits for the humidity
        compCycle(CP_REST);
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
        compCycle(CP_A); compCycle(CP_TEMP); compCycle(CP_REST);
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
        compCycle(CP_A); compCycle(CP_TEMP); compCycle(CP_REST);
        OutValue o[16];
        const int c = collectOut(o, 16, OB_LEGACY);
        bool temp = false, wind = false;
        for (int i = 0; i < c; i++) {
            if (!strcmp(o[i].key, "temp") && near(o[i].v, 21.5f)) temp = true;
            if (!strcmp(o[i].key, "wind") && near(o[i].v, 3.0f)) wind = true;
        }
        assert(temp && wind);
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
    }
    puts("ok");
    return 0;
}
