// One name parser (src/names.cpp), the lookup chain behind it (src/ph_live.cpp nameRead), the older spellings (nameOldSpelling,
// the typed-form hint, the boot / restore rewrite cmNamesRewrite / cmBackupNames).
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "names.h"
#include "board_table.h"
#include "config_migrate.h"
#include "net_sensor.h"
#include "ph_live.h"
#include "value_pool.h"
#include "astro.h"
#include "time_sync.h"
#include <ArduinoJson.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }

static uint32_t seq = 0;
static uint32_t rnd() { return 0x100001u + seq++ * 7; }

static NameRef parse(const LogicalSensorTable& t, const char* s)
{
    NameRef r;
    nameParse(s, t, r);
    return r;
}
static std::string oldTo(const LogicalSensorTable& t, const char* s, bool bare, bool stored, NameOld* what = nullptr)
{
    char out[64];
    const NameOld o = nameOldSpelling(t, s, bare, stored, out, sizeof out);
    if (what) *what = o;
    return o == NO_REWRITE ? out : "";
}

int main()
{
    // ---- a table: a ★ sensor "garten_sued" (radio 17000008, ★ 1), "b-2" (★ 2), the board block (ds1 .. ds3, chips) ----
    LogicalSensorTable p;
    btEnsure(p, rnd);
    LogicalSensor x;
    strcpy(x.internalId, "L3F9A2C"); strcpy(x.customId, "garten_sued"); x.sourceId = 0x17000008; assert(lsAppend(p, x));
    strcpy(x.internalId, "L0A0B0C"); strcpy(x.customId, "b-2");         x.sourceId = 0x900181A2; assert(lsAppend(p, x));
    const int de = btFind(p, 0);
    char dsIid[LS_INTERNAL_ID_LEN + 1];
    strcpy(dsIid, p[de].internalId);

    // ---- nameParse: the current forms only ----
    NameRef r = parse(p, "temp");
    assert(r.kind == NK_BUILTIN && !strcmp(nameBuiltin(r.builtin), "temp"));
    r = parse(p, "rain_total");
    assert(r.kind == NK_BUILTIN && !strcmp(nameBuiltin(r.builtin), NAME_RAIN_TOTAL));
    r = parse(p, "wind_10m");
    assert(r.kind == NK_BUILTIN && !strcmp(nameBuiltin(r.builtin), "wind_10m"));
    r = parse(p, "station.dew");
    assert(r.kind == NK_STATION && !strcmp(r.key, "dew"));
    r = parse(p, "Station.dew");
    assert(r.kind == NK_STATION);
    r = parse(p, "garten_sued.temp");
    assert(r.kind == NK_VALUE && !strcmp(r.iid, "L3F9A2C") && !strcmp(r.key, "temp") && !r.view[0] && r.owner == 0x17000008);
    r = parse(p, "B-2.Soil_Moisture");   // custom ID and key in any case
    assert(r.kind == NK_VALUE && !strcmp(r.iid, "L0A0B0C") && !strcmp(r.key, "soil_moisture"));
    r = parse(p, "b-2.rain.today");
    assert(r.kind == NK_VALUE && !strcmp(r.key, "rain") && !strcmp(r.view, "today"));
    r = parse(p, "@L3F9A2C.temp");
    assert(r.kind == NK_VALUE && !strcmp(r.iid, "L3F9A2C") && r.owner == 0x17000008);
    r = parse(p, "@L3F9A2C.temp.age");
    assert(r.kind == NK_VALUE && !strcmp(r.view, "age"));
    r = parse(p, "ds1.temp");
    assert(r.kind == NK_VALUE && r.owner == btTableId(0));
    for (const char* no : { "", "x", "garten_sued", ".temp", "garten_sued.", "garten_sued..temp", "garten_sued.temp.", "nobody.temp",
                            "@L3F9A2D.temp", "@garten_sued.temp", "@L3F9A2C", "garten_sued.te mp", "garten_sued.te-mp",
                            // the older spellings are no names
                            "garten_sued_temp", "@L3F9A2C_temp", "rf17000008_temp", "rf2_temp", "rf2.temp", "ds1", "ds1_temp", "station",
                            "station.", "rain_day.x" }) {
        const NameRef n = parse(p, no);
        if (!strcmp(no, "station")) { assert(n.kind == NK_BUILTIN); continue; }
        assert(n.kind == NK_NONE);
    }
    {   // too long: key 23 + view 15 are the limits
        char big[96];
        snprintf(big, sizeof big, "b-2.%s", std::string(VP_KEY_LEN, 'a').c_str());
        assert(parse(p, big).kind == NK_NONE);
        snprintf(big, sizeof big, "b-2.k.%s", std::string(VR_VIEW_LEN, 'a').c_str());
        assert(parse(p, big).kind == NK_NONE);
        snprintf(big, sizeof big, "%s.temp", std::string(LS_CUSTOM_ID_MAX + 1, 'a').c_str());
        assert(parse(p, big).kind == NK_NONE);
    }

    // ---- the older spellings: every form, both target spellings ----
    NameOld w;
    assert(oldTo(p, "garten_sued_temp", false, false) == "garten_sued.temp");
    assert(oldTo(p, "garten_sued_temp", false, true) == "@L3F9A2C.temp");
    assert(oldTo(p, "garten_sued_hum", false, false) == "garten_sued.hum");   // a key without '_': split at the last one
    assert(oldTo(p, "B-2_TEMP", false, false) == "b-2.temp");                 // custom ID and key in any case
    assert(oldTo(p, "@L3F9A2C_temp", false, false) == "garten_sued.temp");
    assert(oldTo(p, "@L3F9A2C_temp", false, true) == "@L3F9A2C.temp");
    assert(oldTo(p, "rf17000008_temp", false, true) == "@L3F9A2C.temp");     // radio ID
    assert(oldTo(p, "rf2_uv", false, true) == "@L0A0B0C.uv");                // ★ number (the 2nd ★ entry, not the 2nd table entry)
    assert(oldTo(p, "rf1_batt", false, false) == "garten_sued.batt");
    assert(oldTo(p, "rf2.temp", false, true) == "@L0A0B0C.temp");            // the dotted legacy spelling
    assert(oldTo(p, "ds1_temp", false, false) == "ds1.temp");                // the board entry's custom ID
    assert(oldTo(p, "ds1", true, true) == "@" + std::string(dsIid) + ".temp");   // a virtual sensor's bare probe
    assert(oldTo(p, "ds1", true, false) == "ds1.temp");
    assert(oldTo(p, "ds1", false, true) == "");                              // bare names are only a virtual sensor's
    assert(oldTo(p, "ds4", true, true) == "");
    // renamed probe: the bare "ds1" still means probe 1
    {
        LogicalSensorTable q = p;
        assert(lsSetCustomId(q, btFind(q, 0), "keller"));
        assert(oldTo(q, "ds1", true, false) == "keller.temp");
        assert(oldTo(q, "ds1_temp", false, false) == "");                    // the custom ID is gone: nothing to point at
        assert(oldTo(q, "keller_temp", false, false) == "keller.temp");
    }
    // not rewritten: current names, built-ins, unknown sensors, plain words
    oldTo(p, "rf3_uv", false, true, &w);               assert(w == NO_LOST);    // a ★ number without an entry
    oldTo(p, "rf30000001_temp", false, true, &w);      assert(w == NO_LOST);    // a received-only sensor: no table entry
    oldTo(p, "rf30000001.temp", false, true, &w);      assert(w == NO_LOST);
    for (const char* no : { "garten_sued.temp", "@L3F9A2C.temp", "temp", "wind_10m", "time_local", "rain_total", "station.dew",
                            "x_y", "nobody_temp", "_temp", "garten_sued_", "@L3F9A2D_temp", "rf", "rf_temp", "rfx_temp", "" }) {
        oldTo(p, no, false, true, &w);
        assert(w == NO_NONE);
    }

    // ---- templates: typed -> stored, stored -> shown, the hint, the one-time rewrite ----
    char out[200], back[200];
    NameHint h;
    assert(namesToStored(p, "T {garten_sued.temp:f:.1} H {B-2.hum} {temp} {x_y} {\"j\":1}", out, sizeof out, &h));
    assert(std::string(out) == "T {@L3F9A2C.temp:f:.1} H {@L0A0B0C.hum} {temp} {x_y} {\"j\":1}" && !h.old[0]);
    assert(namesToShown(p, out, back, sizeof back));
    assert(std::string(back) == "T {garten_sued.temp:f:.1} H {b-2.hum} {temp} {x_y} {\"j\":1}");
    // an older spelling typed: not stored, the first one is the hint (shown spelling), the text stays as typed
    assert(namesToStored(p, "{garten_sued.temp} {rf2_uv} {garten_sued_hum}", out, sizeof out, &h));
    assert(std::string(out) == "{@L3F9A2C.temp} {rf2_uv} {garten_sued_hum}" && std::string(h.old) == "rf2_uv" && std::string(h.use) == "b-2.uv");
    assert(namesToStored(p, "{rf30000001_temp}", out, sizeof out, &h) && !h.old[0] && std::string(out) == "{rf30000001_temp}");   // lost: no hint
    // stored stays stored; an unknown internal ID stays as it is in both directions; views and '_' in keys
    assert(namesToStored(p, "{@L3F9A2C.temp}{@L999999.temp}", out, sizeof out) && std::string(out) == "{@L3F9A2C.temp}{@L999999.temp}");
    assert(namesToShown(p, "{@L999999.temp} {", back, sizeof back) && std::string(back) == "{@L999999.temp} {");
    assert(namesToStored(p, "{b-2.rain.today} {garten_sued.soil_moisture:.1}", out, sizeof out)
           && std::string(out) == "{@L0A0B0C.rain.today} {@L3F9A2C.soil_moisture:.1}");
    // an older stored form is not shown (it is rewritten at boot); a rename changes what is shown
    assert(namesToShown(p, "{@L3F9A2C_temp}", back, sizeof back) && std::string(back) == "{@L3F9A2C_temp}");
    {
        LogicalSensorTable q = p;
        assert(lsSetCustomId(q, 0 + lsFindByInternalId(q, "L3F9A2C"), "beet"));
        assert(namesToShown(q, "{@L3F9A2C.temp}", back, sizeof back) && std::string(back) == "{beet.temp}");
    }
    char small[12];
    assert(!namesToStored(p, "{garten_sued.temp}", small, sizeof small) && strlen(small) == sizeof small - 1);
    assert(namesToStored(p, nullptr, out, sizeof out) && !out[0]);
    int changed, lost;
    char lostName[48];
    assert(namesMigrateTemplate(p, "a {garten_sued_temp:f} b {rf17000008_hum} {rf2_uv} {rf3_uv} {rf30000001_temp} {temp} {@L3F9A2C_press}",
                                out, sizeof out, &changed, &lost, lostName, sizeof lostName));
    assert(std::string(out) == "a {@L3F9A2C.temp:f} b {@L3F9A2C.hum} {@L0A0B0C.uv} {rf3_uv} {rf30000001_temp} {temp} {@L3F9A2C.press}");
    assert(changed == 4 && lost == 2 && std::string(lostName) == "rf3_uv");

    // ---- cmNamesRewrite: templates, formulas, sources; idempotent; the report ----
    char notes[400] = "";
    char tpl[120] = "{garten_sued_temp} {rf30000001_temp}";
    assert(cmNamesRewrite(tpl, sizeof tpl, CMN_TEMPLATE, p, "alarm text", notes, sizeof notes) == 1);
    assert(std::string(tpl) == "{@L3F9A2C.temp} {rf30000001_temp}");
    assert(std::string(notes).find("alarm text: rf30000001_temp: not in the sensor list") == 0);
    assert(cmNamesRewrite(tpl, sizeof tpl, CMN_TEMPLATE, p, "alarm text", nullptr, 0) == 0);          // second run: nothing changes
    {
        char f[200] = "avg(garten_sued_temp, rf2_hum, ds1_temp) * 2 - b-2_temp + station.dew + garten_sued.press + rf30000001_temp";
        notes[0] = '\0';
        assert(cmNamesRewrite(f, sizeof f, CMN_FORMULA, p, "formula", notes, sizeof notes) == 4);
        assert(std::string(f) == "avg(garten_sued.temp, b-2.hum, ds1.temp) * 2 - b-2.temp + station.dew + garten_sued.press + rf30000001_temp");
        assert(std::string(notes).find("formula: rf30000001_temp") == 0);
        assert(cmNamesRewrite(f, sizeof f, CMN_FORMULA, p, "formula", nullptr, 0) == 0);              // idempotent
    }
    {
        char s1[48] = "ds1", s2[48] = "rf2_hum", s3[48] = "@L3F9A2C_temp", s4[48] = "wind", s5[48] = "garten_sued.temp";
        assert(cmNamesRewrite(s1, sizeof s1, CMN_SOURCE, p, "virtual sensor", nullptr, 0) == 1 && std::string(s1) == "@" + std::string(dsIid) + ".temp");
        assert(cmNamesRewrite(s2, sizeof s2, CMN_SOURCE, p, "virtual sensor", nullptr, 0) == 1 && std::string(s2) == "@L0A0B0C.hum");
        assert(cmNamesRewrite(s3, sizeof s3, CMN_SOURCE, p, "virtual sensor", nullptr, 0) == 1 && std::string(s3) == "@L3F9A2C.temp");
        assert(cmNamesRewrite(s4, sizeof s4, CMN_SOURCE, p, "virtual sensor", nullptr, 0) == 0 && std::string(s4) == "wind");
        assert(cmNamesRewrite(s5, sizeof s5, CMN_SOURCE, p, "virtual sensor", nullptr, 0) == 0 && std::string(s5) == "garten_sued.temp");
    }
    {   // a result that does not fit is left alone and reported
        char t2[16] = "{rf2_hum}";           // 9 -> "{@L0A0B0C.hum}" = 14: fits
        assert(cmNamesRewrite(t2, sizeof t2, CMN_TEMPLATE, p, "x", nullptr, 0) == 1);
        char t3[12] = "{rf2_hum}";           // the result (14) does not fit 12
        notes[0] = '\0';
        assert(cmNamesRewrite(t3, sizeof t3, CMN_TEMPLATE, p, "x", notes, sizeof notes) == 0 && std::string(t3) == "{rf2_hum}");
        assert(std::string(notes).find("does not fit") != std::string::npos);
    }

    // ---- cmBackupNames: the fields of a settings backup ----
    {
        JsonDocument d;
        JsonObject set = d.to<JsonObject>();
        set["a0_msg"] = "{garten_sued_temp} too warm";
        set["a3_cmsg"] = "{rf2_hum}";
        set["whurl"] = "http://x/?t={rf17000008_temp}";
        set["whbody"] = "{\"t\":{garten_sued.temp}}";
        set["cu1url"] = "http://y/?h={b-2_hum}";
        set["cu1body"] = "";
        set["dc0t"] = "{rf2_temp}";
        set["dc2l4"] = "{garten_sued_hum:.0}";
        set["vs0_temp"] = "ds1";
        set["vs1_hum"] = "rf2_hum";
        set["cv5f"] = "garten_sued_temp + b-2_hum";
        set["cv5k"] = "garten_sued_temp";      // not a text field: untouched
        set["vs0t"] = 3;                       // not a string: untouched
        set["a0_name"] = "{garten_sued_temp}"; // not a template field: untouched
        char nt[200] = "";
        lsWithTable([&](const LogicalSensorTable&) {});
        const int n = cmBackupNames(set, p, nt, sizeof nt);
        assert(n == 10);
        assert(std::string(set["a0_msg"].as<const char*>()) == "{@L3F9A2C.temp} too warm");
        assert(std::string(set["a3_cmsg"].as<const char*>()) == "{@L0A0B0C.hum}");
        assert(std::string(set["whurl"].as<const char*>()) == "http://x/?t={@L3F9A2C.temp}");
        assert(std::string(set["whbody"].as<const char*>()) == "{\"t\":{garten_sued.temp}}");
        assert(std::string(set["cu1url"].as<const char*>()) == "http://y/?h={@L0A0B0C.hum}");
        assert(std::string(set["dc0t"].as<const char*>()) == "{@L0A0B0C.temp}");
        assert(std::string(set["dc2l4"].as<const char*>()) == "{@L3F9A2C.hum:.0}");
        assert(std::string(set["vs0_temp"].as<const char*>()) == "@" + std::string(dsIid) + ".temp");
        assert(std::string(set["vs1_hum"].as<const char*>()) == "@L0A0B0C.hum");
        assert(std::string(set["cv5f"].as<const char*>()) == "garten_sued.temp + b-2.hum");
        assert(std::string(set["cv5k"].as<const char*>()) == "garten_sued_temp" && set["vs0t"].as<int>() == 3);
        assert(std::string(set["a0_name"].as<const char*>()) == "{garten_sued_temp}");
        assert(cmBackupNames(set, p, nullptr, 0) == 0);   // idempotent
    }

    // ---- the chain on the node's table: a name means the same through phLiveLookup, nameRead and a formula's lookup ----
    {
        hostNow = 1000000;
        lsTestTable() = LogicalSensorTable();
        vmTestTable() = ValueMetaTable();
        vpClearAll();
        const uint32_t NET0 = 0xE1000001UL;
        const int e = lsAdd(lsTestTable(), NET0, nullptr, lsRandom);
        assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "ext"));
        btEnsure(lsTestTable(), lsRandom);
        vpPut(NET0, "soil", 33.0f, (uint32_t)hostNow);
        vpPut(btTableId(0), "temp", 7.5f, (uint32_t)hostNow);
        PhLive l;
        phLiveInit(l, nullptr, false);
        PhValue v;
        assert(phLiveLookup("ext.soil", v, &l) && v.v == 33.0f);
        char st[40];
        snprintf(st, sizeof st, "@%s.soil", lsTestTable().s[lsFindBySourceId(lsTestTable(), NET0)].internalId);   // btEnsure put the board block in front
        assert(phLiveLookup(st, v, &l) && v.v == 33.0f);
        assert(phLiveLookup("EXT.soil.age", v, &l) && v.v == 0.0f);
        assert(phLiveLookup("ds1.temp", v, &l) && v.kind == PK_TEMP && v.v == 7.5f);
        assert(!phLiveLookup("ext_soil", v, &l) && !phLiveLookup("ds1_temp", v, &l) && !phLiveLookup("rf1_temp", v, &l) && !phLiveLookup("ds1", v, &l));
        assert(!phLiveLookup("ext.soil.today", v, &l));   // views: only .age
        // a network value that has not arrived is known, without a value (a saved formula must not fail before it)
        {
            NameRef n = parse(lsTestTable(), "ext.never");
            bool known = false;
            assert(n.kind == NK_VALUE && !nameRead(n, nullptr, v, &known) && known);
            n = parse(lsTestTable(), "ds1.zzz");
            assert(!nameRead(n, nullptr, v, &known) && !known);
            n = parse(lsTestTable(), "temp");
            assert(!nameRead(n, nullptr, v, &known) && !known);   // a built-in name needs the snapshot
        }
    }
    // ---- the station's named views (step 4e): a station name parses, reads like the row it replaced, station.rain.rate ----
    {
        lsTestTable() = LogicalSensorTable();
        for (const char* ok : { "station.rain.today", "station.wind.avg10m", "station.qnh.trend3h", "station.temp.trend1h", "station.rain", "station.rain.delta", "station.rain.rate" }) {
            NameRef n;
            assert(nameParse(ok, lsTestTable(), n) && n.kind == NK_STATION && !strcmp(n.key, ok + 8));
        }
        NameRef n;
        for (const char* no : { "station.rain_day", "station.wind_10m", "station.rain.nope" }) assert(!nameParse(no, lsTestTable(), n) || n.kind == NK_STATION);   // an old spelling is no row (the reader finds nothing)
        std::string rainRaw = gCfg.stationRef[SV_RAIN]; const auto rainEn = gCfg.rainEn;
        hostSrcNum(SV_RAIN, SRC_BOARD); gCfg.rainEn = 1;
        PhLive l;
        phLiveInit(l, nullptr, false);
        l.rainRateMmH = 1.5f; l.rainMm = 0.4f; l.rainTotalMm = 12.0f;
        PhValue a, b;
        assert(phStationLookup("rain.rate", a, l) && a.kind == PK_RATE && a.v == 1.5f && phLiveLookup("rain_rate", b, &l) && b.v == a.v);
        assert(phStationLookup("rain.delta", a, l) && a.v == 0.4f);       // the cycle's increase: what `station.rain` was
        assert(phStationLookup("rain", a, l) && a.v == 12.0f);            // the reading: what `station.rain_total` was
        assert(!phStationLookup("rain_rate", a, l) && !phStationLookup("rain_total", a, l));
        svSetRef(SV_RAIN, rainRaw.c_str()); gCfg.rainEn = rainEn;
    }
    puts("names: ok");
    return 0;
}
