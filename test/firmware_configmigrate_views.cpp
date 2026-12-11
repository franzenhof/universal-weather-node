// The station's rows as views (step 4e): the old spellings are rewritten in memory (cmView*), the marker decides what a bare
// `station.rain` is, history column names follow the first save, an old backup file is rewritten.
#include "Arduino.h"
#include "config_migrate_views.h"
#include "station_table.h"
#include <ArduinoJson.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static std::string formula(const char* f, bool total)
{
    char b[200];
    strlcpy(b, f, sizeof b);
    cmViewFormula(b, sizeof b, total);
    return b;
}
static std::string tpl(const char* f, bool total)
{
    char b[200];
    strlcpy(b, f, sizeof b);
    cmViewTemplate(b, sizeof b, total);
    return b;
}
static std::string ref(const char* f, bool total, CmViewCtx c = CMV_VALUE)
{
    char b[64];
    strlcpy(b, f, sizeof b);
    cmViewRef(b, sizeof b, total, c);
    return b;
}

int main()
{
    // every renamed row: old key -> the row's key (both ways), and the new key is a row
    int renamedRows = 0;
    for (int i = 0; i < COMP_STATION_COUNT; i++) {
        const char* old = stLegacyKey(i);
        if (!strcmp(old, COMP_STATION[i].key)) { assert(!cmViewKey(old, false, CMV_VALUE) || stKeyIndex(old) != i); continue; }
        renamedRows++;
        if (!strcmp(old, "rain")) continue;   // the ambiguous one: below
        const char* nk = cmViewKey(old, false, CMV_VALUE);
        assert(nk && !strcmp(nk, COMP_STATION[i].key) && stKeyIndex(nk) == i);
        assert(ref((std::string("station.") + old).c_str(), false) == std::string("station.") + COMP_STATION[i].key);
    }
    assert(renamedRows == 22);
    assert(!cmViewKey("temp", false, CMV_VALUE) && !cmViewKey("rain_event", false, CMV_VALUE) && !cmViewKey("rain.today", false, CMV_VALUE));

    // the ambiguous name: the marker (total) decides
    assert(ref("station.rain", false) == "station.rain.delta" && ref("station.rain", true) == "station.rain");
    assert(ref("station.rain_total", false) == "station.rain" && ref("station.rain_total", true) == "station.rain");
    // history / dashboard: both stay (the column of the increases is `station.rain`), the renamed rate follows
    assert(ref("station.rain", false, CMV_HISTORY) == "station.rain" && ref("station.rain_total", false, CMV_HISTORY) == "station.rain_total");
    assert(ref("station.rain_rate", false, CMV_HISTORY) == "station.rain.rate");
    // refs of sensors and unknown names are not touched
    assert(ref("@L3F9A2C.rain_day", false) == "@L3F9A2C.rain_day" && ref("station.temp", false) == "station.temp" && ref("station.nope", false) == "station.nope");
    assert(ref("STATION.rain_day", false) == "station.rain.today");

    // formulas: names only
    assert(formula("station.rain_day * 25.4 + station.rain", false) == "station.rain.today * 25.4 + station.rain.delta");
    assert(formula("station.rain_day * 25.4 + station.rain", true) == "station.rain.today * 25.4 + station.rain");
    assert(formula("max(station.wind_10m, station.gust_10m) - station.ptend3h", true) == "max(station.wind.avg10m, station.wind.gust10m) - station.qnh.trend3h");
    assert(formula("garten.rain_day + rain_day", false) == "garten.rain_day + rain_day");   // a sensor's value and a bare word stay
    assert(formula("station.rain.today", false) == "station.rain.today");                   // idempotent

    // templates: {station.x} and {station.x:suffix}; the short vocabulary {rain_day} stays
    assert(tpl("Rain {station.rain_day:in} / {rain_day} / {station.temp_max_today} {station.rain}", false) ==
           "Rain {station.rain.today:in} / {rain_day} / {station.temp.max_today} {station.rain.delta}");
    assert(tpl("{station.rain_rate}", true) == "{station.rain.rate}" && tpl("{station.rain}", true) == "{station.rain}");

    // the hint for a typed old name
    char use[48];
    assert(cmViewHint("station.rain_day", use, sizeof use) && !strcmp(use, "station.rain.today"));
    assert(!cmViewHint("station.rain.today", use, sizeof use) && !cmViewHint("station.rain", use, sizeof use) && !cmViewHint("garten.rain_day", use, sizeof use));

    // history column names: the old spelling until the first save wrote the new one; an import takes both
    char b[33];
    cmViewsSetCommitted(false);
    cmViewHistoryRefToDisk("station.rain.rate", b, sizeof b); assert(!strcmp(b, "station.rain_rate"));
    cmViewHistoryRefToDisk("station.rain", b, sizeof b); assert(!strcmp(b, "station.rain"));
    cmViewHistoryRefToDisk("station.temp", b, sizeof b); assert(!strcmp(b, "station.temp"));
    cmViewHistoryRefToDisk("@L3F9A2C.temp", b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    cmViewHistoryRefFromDisk("station.rain_rate", b, sizeof b); assert(!strcmp(b, "station.rain.rate"));
    cmViewHistoryRefFromDisk("station.rain.rate", b, sizeof b); assert(!strcmp(b, "station.rain.rate"));
    cmViewHistoryRefFromDisk("station.rain", b, sizeof b); assert(!strcmp(b, "station.rain"));
    cmViewsSetCommitted(true);
    cmViewHistoryRefToDisk("station.rain.rate", b, sizeof b); assert(!strcmp(b, "station.rain.rate"));
    cmViewsSetCommitted(false);

    // a backup of before version 5
    {
        JsonDocument d;
        deserializeJson(d, "{\"format\":\"uwn-settings\",\"version\":4,\"settings\":{\"cv0f\":\"station.rain_day*2+station.rain\",\"a0_msg\":\"{station.wind_10m}\","
                           "\"of0_rain_day\":\"station.rain_day\",\"vs0_rain\":\"station.rain_total\",\"unitsys\":\"1\"},"
                           "\"valueMeta\":[{\"id\":\"station\",\"key\":\"rain_year\"},{\"id\":\"L3F9A2C\",\"key\":\"rain_year\"}],"
                           "\"history\":[{\"ref\":\"station.rain_rate\"},{\"ref\":\"station.rain\"}],"
                           "\"dashboard\":[{\"title\":\"x\",\"curves\":[{\"ref\":\"station.rain_rate\"}]}]}");
        assert(cmBackupViews(d) == 8);
        JsonObject s = d["settings"];
        assert(std::string(s["cv0f"].as<const char*>()) == "station.rain.today*2+station.rain.delta" && std::string(s["a0_msg"].as<const char*>()) == "{station.wind.avg10m}");
        assert(std::string(s["of0_rain_day"].as<const char*>()) == "station.rain.today" && std::string(s["vs0_rain"].as<const char*>()) == "station.rain");
        assert(std::string(d["valueMeta"][0]["key"].as<const char*>()) == "rain.year" && std::string(d["valueMeta"][1]["key"].as<const char*>()) == "rain_year");
        assert(std::string(d["history"][0]["ref"].as<const char*>()) == "station.rain.rate" && std::string(d["history"][1]["ref"].as<const char*>()) == "station.rain");
        assert(std::string(d["dashboard"][0]["curves"][0]["ref"].as<const char*>()) == "station.rain.rate");
        d["version"] = 5;
        d["settings"]["cv0f"] = "station.rain_day";
        assert(cmBackupViews(d) == 0 && std::string(d["settings"]["cv0f"].as<const char*>()) == "station.rain_day");   // version 5: names are current
    }
    puts("configmigrate_views: ok");
    return 0;
}
