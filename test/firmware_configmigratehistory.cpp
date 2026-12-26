// The 4.0.x custom series -> recorded values, dashboard charts, out flags, placeholders (src/config_migrate_history.cpp).
#include "config_migrate_history.h"
#include "board_table.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>

static uint32_t rndv = 0x100;
static const char* gI = nullptr;
static std::string R(const char* key) { return std::string("@") + gI + "." + key; }
static uint32_t rnd() { return rndv += 0x111; }

// a fake resolver: every ref is a plain measurement, a counter for "strikes"
static bool fakeResolve(const HcRef& r, HcInfo& out)
{
    out = HcInfo();
    out.valid = true;
    strlcpy(out.key, r.key, sizeof out.key);
    strlcpy(out.iid, r.iid, sizeof out.iid);
    out.station = r.station;
    if (!strcmp(r.key, "strikes")) { out.kind = VKIND_COUNTER; out.wrap = 256; }
    return true;
}

int main()
{
    LogicalSensorTable t;
    btEnsure(t, rnd);
    // a ★ sensor
    const int ei = lsAdd(t, 0x300000DD, "Garten", rnd);
    assert(ei >= 0);
    const char* I = t.s[ei].internalId;
    gI = I;
    const AirMask chips = airBit(AIR_BME280);

    SeriesDef defs[SERIES_MAX];
    auto set = [&](int i, const char* name, uint8_t field, const char* iid, const char* key = "") {
        strcpy(defs[i].name, name); defs[i].field = field; strcpy(defs[i].sensorInternalId, iid); strcpy(defs[i].valueKey, key);
    };
    set(0, "Boden", SF_MOIST, I);
    set(1, "Blitze", SF_STRIKES, I);
    set(2, "Innen (BME280)", SF_BTEMP, "");
    set(3, "Pool", SF_P_TEMPERATURE, I, "pool_temp");
    set(4, "Gone", SF_TEMP, "LFFFFFF");            // sensor not in the table
    set(5, "Boden 2", SF_MOIST, I);         // the same value again
    defs[5].agg = SA_MAX;

    char ref[HIST_REF_LEN];
    assert(cmSeriesRef(defs[0], t, chips, ref) && !strcmp(ref, R("moist").c_str()));
    assert(cmSeriesRef(defs[2], t, chips, ref) && !strncmp(ref, "@", 1) && strstr(ref, ".temp"));
    assert(!cmSeriesRef(defs[4], t, chips, ref));
    assert(!cmSeriesRef(defs[2], t, 0, ref));      // no air chip: not convertible

    std::unique_ptr<HistCfg> h(new HistCfg());
    std::unique_ptr<DashCfg> d(new DashCfg());
    HistMigSeries map[HIST_MIG_SERIES_MAX];
    int nMap = 0;
    char notes[512];
    const int notesN = cmSeries(defs, t, chips, *h, *d, map, nMap, notes, sizeof notes, fakeResolve);
    assert(h->n == 4 && d->n == 5);                 // moist, strikes, bme280 temp, pool temp; Gone dropped; Boden 2 shares the value but gets a chart
    assert(notesN == 2 && strstr(notes, "Gone") && strstr(notes, "Boden 2"));   // the dropped one and the other aggregation
    assert(hcFind(*h, R("strikes").c_str()) >= 0 && h->v[hcFind(*h, R("strikes").c_str())].agg == HAGG_DEFAULT);
    assert(nMap == 5 && map[1].agg == HAGG_SUM && map[1].key == seriesKey(defs[1]));
    assert(!strcmp(d->ch[0].title, "Boden") && d->ch[0].n == 1 && !strcmp(d->ch[0].c[0].ref, R("moist").c_str()));
    assert(!strcmp(d->ch[2].title, "Innen (BME280)"));

    // out flags
    ValueMetaTable vm;
    assert(cmSeriesMeta(defs, t, chips, vm) >= 4);
    assert(vmFind(vm, I, "moist") >= 0 && vmMetaOut(vm.e[vmFind(vm, I, "moist")]));
    const int pm = vmFind(vm, I, "pool_temp");
    assert(pm >= 0 && vm.e[pm].quantity == VQ_TEMPERATURE && vmMetaOut(vm.e[pm]));

    // placeholders
    char out[128];
    int kept = 0;
    assert(cmSeriesPlaceholders(defs, t, chips, "Boden {series_1} und {series_2:1} {series_4} {series_5} x", out, sizeof out, &kept) == 2);
    assert(!strcmp(out, (std::string("Boden {@") + I + "_moist} und {@" + I + "_strikes:1} {series_4} {series_5} x").c_str()) && kept == 2);   // pool_temp: an underscore; slot 5: Gone
    {   // a 4.0.x settings backup: se<N> fields -> vh_ / va_ / vo_ and the dashboard
        JsonDocument doc;
        JsonObject set = doc.to<JsonObject>();
        set["se0n"] = "Boden"; set["se0a"] = (int)SA_MAX; set["se0v"] = (std::string(I) + ":" + std::to_string(SF_MOIST)).c_str();
        set["se1n"] = "Blitze"; set["se1s"] = I; set["se1f"] = (int)SF_STRIKES; set["se1a"] = (int)SA_SUM;
        set["unrelated"] = "x";
        assert(cmBackupSeries(set, t, chips, fakeResolve));
        assert(!strcmp(set[(std::string("vh_") + I + "_moist").c_str()] | "", "1"));
        assert(!strcmp(set[(std::string("vo_") + I + "_moist").c_str()] | "", "1"));
        assert(!strcmp(set[(std::string("va_") + I + "_moist").c_str()] | "", "max"));
        assert(set[(std::string("va_") + I + "_strikes").c_str()].isNull());   // the default (sum) is not written
        assert(!strcmp(set["vh_station_temp"] | "", "1"));
        assert(set["dhn"].as<int>() >= 3 && !set["se0n"].is<const char*>() && !strcmp(set["unrelated"] | "", "x"));
        bool found = false;
        for (int i = 0; i < set["dhn"].as<int>(); i++) {
            char f[16]; snprintf(f, sizeof f, "dh%dt", i);
            if (!strcmp(set[f] | "", "Blitze")) { found = true; snprintf(f, sizeof f, "dh%dc0", i); assert(!strcmp(set[f] | "", R("strikes").c_str())); }
        }
        assert(found);
        JsonDocument none; JsonObject s2 = none.to<JsonObject>(); s2["a"] = 1;
        assert(!cmBackupSeries(s2, t, chips, fakeResolve));
    }
    printf("configmigrate_history ok\n");
    return 0;
}
