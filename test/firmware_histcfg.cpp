// Recorded values (src/hist_cfg.cpp): reference forms, checks (kind / aggregation rules, duplicates, count, budget, locked station
// values), costs per encoding, stored form, prune, rename, the default set per present mask.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "board_table.h"
#include "computed.h"
#include "hist_cfg.h"
#include "ls_host.h"
#include "value_meta.h"
#include "value_read.h"

static HistCfg full()
{
    HistCfg c;
    mdHistory(c, 0, lsTestTable());
    return c;
}

int main()
{
    // ---- references ----
    HcRef r;
    assert(hcRefParse("station.temp", r) && r.station && !strcmp(r.key, "temp"));
    assert(hcRefParse("@L3F9A2C.soil_moisture", r) && !r.station && !strcmp(r.iid, "L3F9A2C") && !strcmp(r.key, "soil_moisture"));
    for (const char* bad : { "", "station", "station.", "station.Temp", "@L3F9A2C", "@L3F9A2C.", "@L3F9A2C.a.today", "@l3f9a2c.temp", "L3F9A2C.temp", "auto", "@L3F9A2C.abcdefghijklmnopqrstuvwx" })
        assert(!hcRefParse(bad, r));
    char out[HIST_REF_LEN];
    assert(hcRefParse("@L3F9A2C.temp", r) && hcRefFormat(r, out, sizeof out) && !strcmp(out, "@L3F9A2C.temp"));
    assert(hcRefParse("station.rain.rate", r) && hcRefFormat(r, out, sizeof out) && !strcmp(out, "station.rain.rate") && !hcRefFormat(r, out, 5));

    // a recorded view (V15): rate, avg10m, gust10m, trend1h / trend3h of a base row or a value; the others are refused
    assert(hcRefParse("station.hum.avg10m", r) && r.station && !strcmp(r.key, "hum") && r.view == VW_AVG10M);
    assert(hcRefParse("@L3F9A2C.rain.rate", r) && !r.station && !strcmp(r.key, "rain") && r.view == VW_RATE && !strcmp(r.iid, "L3F9A2C"));
    assert(hcRefParse("@L3F9A2C.soil_moisture.trend3h", r) && !strcmp(r.key, "soil_moisture") && r.view == VW_TREND3H);
    assert(hcRefParse("@L3F9A2C.temp", r) && r.view == VW_NONE && hcRefParse("station.rain.rate", r) && r.view == VW_NONE && !strcmp(r.key, "rain.rate"));   // a named row is a row
    for (const char* bad : { "station.hum.max24h", "station.hum.today", "station.sun.month", "station.hum.age", "station.nope.avg10m", "station.hum.rate", "station.wind.trend1h.x",
                             "@L3F9A2C.rain.today", "@L3F9A2C.rain.1h", "@L3F9A2C..rate", "@L3F9A2C.temp.min_today", "@L3F9A2C.a.b.rate" })
        { if (hcRefParse(bad, r)) { fprintf(stderr, "accepted: %s\n", bad); return 1; } }
    assert(hcRefParse("station.wind.gust10m", r) && !r.view && !strcmp(r.key, "wind.gust10m"));   // the named row
    assert(hcRefParse("station.gust.avg10m", r) && r.view == VW_AVG10M && !hcRefParse("station.hum.gust10m", r) && hcRefParse("station.wind_run.week", r) == false);
    assert(hcViewAllowed(VKIND_COUNTER, VW_RATE) && !hcViewAllowed(VKIND_MEASUREMENT, VW_RATE) && hcViewAllowed(VKIND_DIRECTION, VW_AVG10M) && !hcViewAllowed(VKIND_DIRECTION, VW_TREND1H) &&
           hcViewAllowed(VKIND_WIND_SPEED, VW_GUST10M) && !hcViewAllowed(VKIND_MEASUREMENT, VW_GUST10M) && !hcViewAllowed(VKIND_MEASUREMENT, VW_MAX24H) && !hcViewAllowed(VKIND_COUNTER, VW_TODAY));
    assert(hcRefParse("@L3F9A2C.rain.rate", r) && hcRefFormat(r, out, sizeof out) && !strcmp(out, "@L3F9A2C.rain.rate"));
    assert(hcRefParse("station.hum.avg10m", r) && hcRefFormat(r, out, sizeof out) && !strcmp(out, "station.hum.avg10m"));
    assert(HIST_REF_LEN >= 50 && strlen("@L3F9A2C.abcdefghijklmnopqrstuvw.trend3h") < (size_t)HIST_REF_LEN);

    // ---- aggregation rules per kind ----
    assert(hcAggAllowed(VKIND_MEASUREMENT, HAGG_MEAN) && hcAggAllowed(VKIND_MEASUREMENT, HAGG_SUM) && hcAggAllowed(VKIND_MEASUREMENT, HAGG_MIN) && hcAggAllowed(VKIND_MEASUREMENT, HAGG_MAX));
    assert(hcAggAllowed(VKIND_WIND_SPEED, HAGG_MAX) && !hcAggAllowed(VKIND_WIND_SPEED, HAGG_SUM));
    assert(hcAggAllowed(VKIND_DIRECTION, HAGG_MEAN) && !hcAggAllowed(VKIND_DIRECTION, HAGG_MAX) && !hcAggAllowed(VKIND_DIRECTION, HAGG_SUM));
    assert(hcAggAllowed(VKIND_COUNTER, HAGG_SUM) && !hcAggAllowed(VKIND_COUNTER, HAGG_MEAN) && !hcAggAllowed(VKIND_COUNTER, HAGG_MAX));
    assert(hcBandAllowed(VKIND_MEASUREMENT, HAGG_MEAN) && !hcBandAllowed(VKIND_MEASUREMENT, HAGG_SUM) && !hcBandAllowed(VKIND_DIRECTION, HAGG_MEAN) && !hcBandAllowed(VKIND_COUNTER, HAGG_SUM));
    assert(histDefaultAgg(VKIND_MEASUREMENT, "temp") == HAGG_MEAN && histDefaultAgg(VKIND_WIND_SPEED, "gust") == HAGG_MAX && histDefaultAgg(VKIND_WIND_SPEED, "wind.gust10m") == HAGG_MAX &&
           histDefaultAgg(VKIND_MEASUREMENT, "lightning_km") == HAGG_MIN && histDefaultAgg(VKIND_COUNTER, "strikes") == HAGG_SUM && histDefaultAgg(VKIND_DIRECTION, "dir") == HAGG_MEAN &&
           histDefaultAgg(VKIND_WIND_SPEED, "wind") == HAGG_MEAN);
    assert(histAggByKey("max") == HAGG_MAX && histAggByKey("nope") == -1 && !strcmp(HIST_AGG_KEYS[HAGG_SUM], "sum"));

    // ---- the node's table: a ★ sensor with a computed-free pool value, the board block ----
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    const int gi = lsAdd(lsTestTable(), 0x12345678, "Garten", lsRandom);
    assert(gi >= 0 && lsSetCustomId(lsTestTable(), gi, "garten"));
    btEnsure(lsTestTable(), lsRandom);
    char star[16];
    snprintf(star, sizeof star, "%s", lsTestTable().s[lsFindBySourceId(lsTestTable(), 0x12345678)].internalId);
    const char* bme = lsTestTable().s[btFind(lsTestTable(), btIndexOfChip(AIR_BME280))].internalId;
    char ref[HIST_REF_LEN];

    // ---- what a reference means ----
    HcInfo i;
    assert(hcResolveText("station.temp", i) && i.station && i.quantity == VQ_TEMPERATURE && i.kind == VKIND_MEASUREMENT);
    assert(hcResolveText("station.dir", i) && i.kind == VKIND_DIRECTION && hcEncoding(i).f32 == false && hcEncoding(i).step == HC_DIR_STEP);
    assert(hcResolveText("station.rain", i) && i.kind == VKIND_COUNTER && i.quantity == VQ_PRECIPITATION && hcEncoding(i).step == 0.01f);
    assert(hcResolveText("station.rain.rate", i) && i.quantity == VQ_PRECIPITATION_RATE && hcEncoding(i).f32);
    assert(!hcResolveText("station.nonsense", i));
    // what a recorded view means: the column holds the result (quantity and kind of the result, the default aggregation)
    assert(hcResolveText("station.hum.avg10m", i) && i.station && i.view == VW_AVG10M && i.quantity == VQ_HUMIDITY && i.kind == VKIND_MEASUREMENT && !strcmp(i.key, "hum"));
    assert(hcResolveText("station.dir.avg10m", i) && i.kind == VKIND_DIRECTION && hcEncoding(i).step == HC_DIR_STEP);
    assert(hcResolveText("station.gust.gust10m", i) && i.kind == VKIND_WIND_SPEED && hcDefaultAgg(i) == HAGG_MAX && hcResolveText("station.wind.avg10m", i) && !i.view);   // the last is the named row
    assert(hcResolveText("station.temp.trend1h", i) && i.quantity == VQ_TEMP_DELTA && i.kind == VKIND_MEASUREMENT);   // a temperature difference (x 1.8 for F, no offset)
    assert(hcResolveText("station.qnh.trend3h", i) && i.quantity == VQ_PRESSURE && i.kind == VKIND_MEASUREMENT);
    assert(hcResolveText("station.rain.rate", i) && !i.view && i.quantity == VQ_PRECIPITATION_RATE);                 // the named row
    assert(!hcResolveText("station.sun", i) && !hcResolveText("station.wind_run", i));                              // no increase per cycle to record
    assert(!hcResolveText("station.hum.rate", i) && !hcResolveText("station.rain.avg10m", i));            // rate of a measurement: no; avg10m of a counter: not offered
    snprintf(ref, sizeof ref, "@%s.strikes", star);
    assert(hcResolveText(ref, i) && i.kind == VKIND_COUNTER && i.wrap == 256 && i.owner == 0x12345678 && !i.station);
    snprintf(ref, sizeof ref, "@%s.dir", star);
    assert(hcResolveText(ref, i) && i.kind == VKIND_DIRECTION);
    snprintf(ref, sizeof ref, "@%s.soil_moisture", star);   // a pool value: any key of an existing sensor, a number
    assert(hcResolveText(ref, i) && i.kind == VKIND_MEASUREMENT && i.quantity == VQ_NUMBER && hcEncoding(i).f32);
    assert(vmSet(vmTestTable(), star, "soil_moisture", VQ_SOIL_MOISTURE, false));
    assert(hcResolveText(ref, i) && i.quantity == VQ_SOIL_MOISTURE && !hcEncoding(i).f32 && hcEncoding(i).step == 0.1f);
    snprintf(ref, sizeof ref, "@%s.temp", bme);
    assert(hcResolveText(ref, i) && i.quantity == VQ_TEMPERATURE && i.owner == btTableId(btIndexOfChip(AIR_BME280)));
    snprintf(ref, sizeof ref, "@%s.nonsense", bme);   // a board entry has a fixed list of values
    assert(!hcResolveText(ref, i));
    assert(!hcResolveText("@L000000.temp", i));

    // ---- the cost: int16 columns 3.7 KB, float 7.4 KB, the band three times ----
    HistValue v;
    strlcpy(v.ref, "station.temp", sizeof v.ref);
    assert(hcResolveText(v.ref, i) && hcCost(v, i) == HIST_ENTRIES * 2 && hcColumns(v) == 1);
    v.band = 1;
    assert(hcCost(v, i) == 3 * HIST_ENTRIES * 2 && hcColumns(v) == 3);
    strlcpy(v.ref, "station.rain.rate", sizeof v.ref);
    v.band = 0;
    assert(hcResolveText(v.ref, i) && hcCost(v, i) == HIST_ENTRIES * 4);
    assert(HIST_ENTRIES == 1859);

    // ---- the default set (H8) ----
    {
        HistCfg c;
        mdHistory(c, 0, lsTestTable());
        assert(c.n == 11 && !strcmp(c.v[0].ref, "station.temp") && c.v[0].band && c.v[1].band && c.v[2].band && !c.v[3].band);
        assert(hcFind(c, "station.gust") == 4 && c.v[4].agg == HAGG_DEFAULT && hcFind(c, "station.dew") >= 0 && hcFind(c, "station.uv") >= 0 && hcFind(c, "station.lux") >= 0);
        for (const char* l : { "station.temp", "station.hum", "station.qnh", "station.wind", "station.gust", "station.dir", "station.rain", "station.rain.rate" })
            assert(hcLocked(l) && hcFind(c, l) >= 0);
        assert(!hcLocked("station.dew") && !hcLocked("station.uv") && !hcLocked(nullptr));
        HcIssue is;
        assert(hcCheck(c, HIST_BUDGET, is));
        HistCfg all;
        mdHistory(all, HMP_BATTERY | HMP_UVINPUT | HMP_DS1 | HMP_DS3, lsTestTable());
        assert(all.n == 15);
        const char* bat = lsTestTable().s[btFind(lsTestTable(), btIndexOfPcb(BT_PCB_BATTERY))].internalId;
        char want[HIST_REF_LEN];
        snprintf(want, sizeof want, "@%s.volt", bat);
        assert(hcFind(all, want) >= 11);
        snprintf(want, sizeof want, "@%s.temp", lsTestTable().s[btFind(lsTestTable(), btIndexOfProbe(2))].internalId);
        assert(hcFind(all, want) >= 11 && hcCheck(all, HIST_BUDGET, is));
        // the cost of the defaults: about 78 KB (three band values, two floats, the rest int16)
        const size_t b = hcBudget(c);
        assert(b > 60 * 1024 && b < 90 * 1024);
    }

    // ---- hcCheck ----
    {
        HcIssue is;
        HistCfg c = full();
        assert(hcCheck(c, HIST_BUDGET, is) && is.err == HCE_OK);
        HistCfg d = c;   // unknown reference
        strlcpy(d.v[d.n].ref, "station.nonsense", sizeof d.v[0].ref); d.n++;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_REF && is.row == d.n - 1);
        d = c;           // duplicate
        strlcpy(d.v[d.n].ref, "station.dew", sizeof d.v[0].ref); d.n++;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_DUPLICATE);
        d = c;           // sum of a direction, mean of a counter
        d.v[hcFind(d, "station.dir")].agg = HAGG_SUM;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_AGG);
        d = c;
        d.v[hcFind(d, "station.rain")].agg = HAGG_MEAN;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_AGG);
        d = c;           // max of the dew point is fine, a band on it with max is not
        d.v[hcFind(d, "station.dew")].agg = HAGG_MAX;
        assert(hcCheck(d, HIST_BUDGET, is));
        d.v[hcFind(d, "station.dew")].band = 1;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_BAND);
        d = c;           // a band on a counter / direction
        d.v[hcFind(d, "station.rain")].band = 1;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_BAND);
        d = c;
        d.v[hcFind(d, "station.dir")].band = 1;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_BAND);
        d = c;           // a locked value cannot be removed
        const int at = hcFind(d, "station.qnh");
        for (int k = at; k + 1 < d.n; k++) d.v[k] = d.v[k + 1];
        d.n--;
        assert(!hcCheck(d, HIST_BUDGET, is) && is.err == HCE_LOCKED && !strcmp(is.why, "station.qnh"));
        d = c;           // the budget: the defaults do not fit 40 KB, nor does a long list
        assert(!hcCheck(d, 40 * 1024, is) && is.err == HCE_BUDGET);
        assert(hcCheck(d, HIST_BUDGET_NO_PSRAM, is));
        // the count: 64 values of the pool of a sensor with float columns blow the 64-limit before the budget? (64 x 3.7 KB = 238 KB fits)
        d = c;
        for (int k = 0; d.n < HIST_VALUES_MAX; k++) {
            char kk[VP_KEY_LEN];
            snprintf(kk, sizeof kk, "v%d", k);
            snprintf(d.v[d.n].ref, sizeof d.v[0].ref, "@%s.%s", star, kk);
            vmSet(vmTestTable(), star, kk, VQ_TEMPERATURE, false);
            d.n++;
        }
        assert(d.n == 64);
        assert(hcCheck(d, HIST_BUDGET * 2, is));
        d.n++;
        assert(!hcCheck(d, HIST_BUDGET * 2, is) && is.err == HCE_COUNT);
    }

    // ---- stored form ----
    {
        HistCfg c = full();
        snprintf(c.v[c.n].ref, sizeof c.v[0].ref, "@%s.soil_moisture", star);
        c.v[c.n].agg = HAGG_MAX;
        c.v[c.n].band = 0;
        c.n++;
        uint8_t blob[HC_BLOB_MAX];
        const size_t n = hcPack(c, blob, sizeof blob);
        assert(n > 2 && n <= HC_BLOB_MAX && blob[0] == HC_BLOB_VERSION && blob[1] == c.n);
        assert(hcPack(c, blob, n - 1) == 0);
        HistCfg u;
        assert(hcUnpack(u, blob, n) && u.n == c.n);
        for (int k = 0; k < c.n; k++) assert(!strcmp(u.v[k].ref, c.v[k].ref) && u.v[k].agg == c.v[k].agg && u.v[k].band == c.v[k].band);
        // damaged: a wrong version, a cut blob, trailing bytes, a bad row (dropped), too many rows
        uint8_t bad[HC_BLOB_MAX];
        memcpy(bad, blob, n);
        bad[0] = 9;
        assert(!hcUnpack(u, bad, n) && u.n == 0);
        assert(!hcUnpack(u, blob, n - 1) && u.n == 0);
        assert(!hcUnpack(u, blob, 0) && !hcUnpack(u, nullptr, 5));
        memcpy(bad, blob, n);
        bad[n] = 0;
        assert(!hcUnpack(u, bad, n + 1));
        memcpy(bad, blob, n);
        bad[3] = 'X';   // "station.temp" -> "sXation.temp": a row that is no reference is dropped, the rest stays
        assert(hcUnpack(u, bad, n) && u.n == c.n - 1);
        memcpy(bad, blob, n);
        bad[1] = 65;
        assert(!hcUnpack(u, bad, n));
    }

    // ---- prune, rename ----
    {
        HistCfg c = full();
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "@%s.soil_moisture", star);
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "@L000000.temp");   // a sensor that is gone
        assert(hcPrune(c) == 1 && c.n == 12 && hcFind(c, "@L000000.temp") < 0 && hcFind(c, "station.temp") == 0);
        char from[HIST_REF_LEN], to[HIST_REF_LEN];
        snprintf(from, sizeof from, "@%s.soil_moisture", star);
        snprintf(to, sizeof to, "@%s.moist", star);
        assert(hcRename(c, star, "soil_moisture", "moist") == 1 && hcFind(c, from) < 0 && hcFind(c, to) == 11);
        assert(hcRename(c, star, "soil_moisture", "moist") == 0 && hcRename(c, "L000000", "a", "b") == 0);
    }

    // recorded views: checks, rename follows the value, stored form (length-prefixed; a short ref gives the bytes of before)
    {
        HistCfg c = full();
        const int base = c.n;
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "@%s.strikes.rate", star);                       // a counter's rate: mean of the rates
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "station.hum.avg10m");
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "station.gust.gust10m");
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "@%s.soil_moisture.trend3h", star);
        HcIssue is;
        assert(hcCheck(c, HIST_BUDGET, is));
        c.v[base + 1].band = 1;   // the band of a recorded mean is allowed (a measurement with the mean), of the gust (max) is not
        assert(hcCheck(c, HIST_BUDGET, is));
        c.v[base + 2].band = 1;
        assert(!hcCheck(c, HIST_BUDGET, is) && is.err == HCE_BAND && is.row == base + 2);
        c.v[base + 2].band = 0;
        c.v[base + 2].agg = HAGG_SUM;
        assert(!hcCheck(c, HIST_BUDGET, is) && is.err == HCE_AGG);   // a wind speed has no sum
        c.v[base + 2].agg = HAGG_DEFAULT;
        // a rename of the value takes its views along; another value's views stay
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "@%s.moisture_x.rate", star);
        assert(hcRename(c, star, "soil_moisture", "moist") == 1);   // the one view of it; moisture_x.rate is another value
        char moved[HIST_REF_LEN];
        snprintf(moved, sizeof moved, "@%s.moist.trend3h", star);
        assert(hcFind(c, moved) == base + 3);
        // the stored form
        uint8_t blob[HC_BLOB_MAX];
        const size_t n = hcPack(c, blob, sizeof blob);
        HistCfg back;
        assert(n && hcUnpack(back, blob, n) && back.n == c.n && !strcmp(back.v[base].ref, c.v[base].ref) && !strcmp(back.v[base + 3].ref, moved));
    }
    {
        // no view in the list: the bytes are those of the build before (version 1, per row length byte + ref + agg + band)
        HistCfg c;
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "station.temp");
        c.v[0].band = 1;
        snprintf(c.v[c.n++].ref, sizeof c.v[0].ref, "@L3F9A2C.soil_moisture");
        uint8_t blob[HC_BLOB_MAX];
        const size_t n = hcPack(c, blob, sizeof blob);
        static const uint8_t WANT[] = { 1, 2, 12, 's','t','a','t','i','o','n','.','t','e','m','p', 0xFF, 1, 22, '@','L','3','F','9','A','2','C','.','s','o','i','l','_','m','o','i','s','t','u','r','e', 0xFF, 0 };
        assert(n == sizeof WANT && !memcmp(blob, WANT, n));
        // a ref of 49 characters (the longest view ref) is length-prefixed like any other and survives
        HistCfg l;
        snprintf(l.v[l.n++].ref, sizeof l.v[0].ref, "@L3F9A2C.abcdefghijklmnopqrstuvw.trend3h");
        assert(strlen(l.v[0].ref) == 40);
        const size_t m = hcPack(l, blob, sizeof blob);
        HistCfg lb;
        assert(m == 2 + 1 + 40 + 2 && hcUnpack(lb, blob, m) && lb.n == 1 && !strcmp(lb.v[0].ref, l.v[0].ref));
        assert(HC_BLOB_MAX == 2 + HIST_VALUES_MAX * (1 + (HIST_REF_LEN - 1) + 2));
    }

    // ---- the quantity table (4f): history columns ----
    assert(VP_QUANTITIES[VQ_TEMPERATURE].hstep == 0.1f && VP_QUANTITIES[VQ_PRECIPITATION].hstep == 0.01f);
    printf("histcfg ok\n");
    // counter increases: baseline, normal step, reset, wrap (strikes 255 -> 3 = 4)
    {
        HcCounter c;
        float inc = -1;
        assert(!ctStep(c, 100, 0, inc));                    // baseline
        assert(ctStep(c, 103, 0, inc) && inc == 3);
        assert(ctStep(c, 103, 0, inc) && inc == 0);
        assert(ctStep(c, 5, 0, inc) && inc == 5);           // reset: the new value
        HcCounter w;
        assert(!ctStep(w, 255, 256, inc));
        assert(ctStep(w, 3, 256, inc) && inc == 4);         // wrap
    }
    return 0;
}
