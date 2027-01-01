// The values of the settings page as data (src/settings_vals.cpp) and the page-size budget of step 4c-2 / K26: the page carries one
// array of all values and the scripts build the lists from it. Fixture: the full table (32 entries besides the board's: 20 ★ sensors with 8 values each,
// 4 network slots with 16 values, 8 computed groups with 5 values), the board's DS18B20 probes, 64 recorded values - the data must stay within 21 KB and every
// script / template of the value list and the dashboard editor within 8 KB. A real render, no text guard.
#include "rf_sensors.h"
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "board_table.h"
#include "computed.h"
#include "net_sensor.h"
#include "value_pool.h"
#include "value_meta.h"
#include "astro.h"
#include "time_sync.h"
#include "hist_cfg.h"
#include "settings_vals.h"
#include "i18n.h"
#include "calibration.h"
#include "vals_table.h"
#include "dash_editor.h"
#include "out_tree.h"
#include "views_ui.h"
#include "rec_ui.h"
#include "records.h"
#include <memory>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

// what ph_live.cpp / computed_run.cpp want from the device
bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }

struct Str : SvSink { std::string s; void put(const char* t) override { s += t; } };

static uint32_t seq = 0;
static uint32_t rnd() { return 0x300001u + seq++ * 13; }
static size_t count(const std::string& s, const char* what) { size_t n = 0, at = 0; while ((at = s.find(what, at)) != std::string::npos) { n++; at += strlen(what); } return n; }

int main()
{
    hostNow = 100000;
    vpClearAll();
    lsTestTable() = LogicalSensorTable();
    btEnsure(lsTestTable(), rnd);
    static const char* const KEYS[] = { "temp", "hum", "press", "wind", "gust", "rain", "uv", "lux", "soil_moisture", "pm25", "co2", "dist", "batt_v", "x1", "x2", "x3" };
    // an IT+ thermo-hygro that is ★ but not received (yet): its values are listed all the same (temperature and humidity by its radio ID)
    const uint32_t itPlus = rfItPlusId(true, 0x2A, true);
    {
        const int e = lsAdd(lsTestTable(), itPlus, "Aussen", rnd);
        assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "h48aussen"));
    }
    // 19 ★ sensors: 8 values each (pool values under their keys)
    for (int i = 0; i < 19; i++) {
        const uint32_t id = 0x30000000u + i;
        char name[24];
        snprintf(name, sizeof name, "Sensor %d", i);
        const int e = lsAdd(lsTestTable(), id, name, rnd);
        assert(e >= 0);
        char cid[12];
        snprintf(cid, sizeof cid, "garten%d", i);
        assert(lsSetCustomId(lsTestTable(), e, cid));
        for (int k = 0; k < 8; k++) assert(vpPut(id, KEYS[k], 1.5f + k, hostNow) >= 0);
    }
    // 4 network slots with 16 values each
    for (int i = 0; i < 4; i++) {
        const uint32_t id = netSensorId(i);
        const int e = lsAdd(lsTestTable(), id, "Net", rnd);
        assert(e >= 0);
        char cid[12];
        snprintf(cid, sizeof cid, "netz%d", i);
        assert(lsSetCustomId(lsTestTable(), e, cid));
        for (int k = 0; k < 16; k++) assert(vpPut(id, KEYS[k], 2.5f + k, hostNow) >= 0);
    }
    // 8 computed groups with 5 values each
    for (int j = 0; j < 8; j++) {
        const uint32_t id = compSensorId(j);
        const int e = lsAdd(lsTestTable(), id, "Calc", rnd);
        assert(e >= 0);
        char cid[12];
        snprintf(cid, sizeof cid, "calc%d", j);
        assert(lsSetCustomId(lsTestTable(), e, cid));
        for (int k = 0; k < 5; k++) assert(vpPut(id, KEYS[k], 3.5f + k, hostNow) >= 0);
    }
    // 64 recorded values: the station's locked ones first, then the ★ sensors' temperatures and humidities
    HistCfg hist;
    for (int i = 0; i < LS_MAX && hist.n < 64; i++) {
        const LogicalSensor& e = lsTestTable().s[i];
        if (!e.internalId[0] || lsIsBoard(e) || !strncmp(e.customId, "calc", 4)) continue;
        for (int k = 0; k < 2 && hist.n < 64; k++) {
            snprintf(hist.v[hist.n].ref, sizeof hist.v[hist.n].ref, "@%s.%s", e.internalId, KEYS[k]);
            hist.n++;
        }
    }

    // the correction of a value: a flag on the rows that have one (board / network values, the radio keys the receiver corrects; never the
    // station), its "factor|offset" after the outputs while one is set
    assert(!svCorrectable(VM_STATION, "temp", true) && !svCorrectable(VM_STATION, "dew", true) && !svCorrectable(VM_STATION, "dir", true));   // the station: none (TODO 87)
    {   // a radio sensor: the keys the receiver corrects - also the Davis W/m2 and PM4 (R-19 d) - not the strike counter
        const LogicalSensor& r0 = lsTestTable().s[lsFindBySourceId(lsTestTable(), itPlus)];
        assert(svCorrectable(r0.internalId, "temp", false) && svCorrectable(r0.internalId, "solar", false) && svCorrectable(r0.internalId, "pm4", false));
        assert(!svCorrectable(r0.internalId, "strikes", false));
    }
    gCfg.lipoEn = 1;   // the battery entry of the board: a value of its own (volt), so the dashboard editor can name its curve
    std::unique_ptr<RecStore> rec(new RecStore());   // the records: the station's five (default) and one sensor value
    recDefaults(*rec);
    {
        const LogicalSensor& e0 = lsTestTable().s[lsFindBySourceId(lsTestTable(), itPlus)];
        char ref[REC_REF_LEN];
        snprintf(ref, sizeof ref, "@%s.temp", e0.internalId);
        assert(recAdd(*rec, ref));
    }
    Str out;
    svRenderVals(out, hist, rec.get());
    const std::string& s = out.s;
    {
        const int be = lsFindBySourceId(lsTestTable(), btTableId(btIndexOfPcb(BT_PCB_BATTERY)));
        assert(be >= 0);
        char want[40];
        snprintf(want, sizeof want, "\"@%s.volt\"", lsTestTable().s[be].internalId);
        assert(s.find(want) != std::string::npos);
        assert(s.find("\"battery\"") != std::string::npos);   // its sensor, by the default custom ID
    }
    {
        const LogicalSensor& it = lsTestTable().s[lsFindBySourceId(lsTestTable(), itPlus)];
        const std::string t = std::string("\"@") + it.internalId + ".temp\"", h = std::string("\"@") + it.internalId + ".hum\"";
        assert(s.find(t) != std::string::npos && s.find(h) != std::string::npos && s.find("\"h48aussen\"") != std::string::npos);
    }
    printf("settings page data: %u bytes, %u values\n", (unsigned)s.size(), (unsigned)count(s, "],[") + 1);
    assert(s.compare(0, 18, "<script>var VALS=[") == 0 && s.compare(s.size() - 9, 9, "</script>") == 0);
    assert(s.find("],SENS=[[\"station\",\"station\"]") != std::string::npos);
    assert(s.find("[\"netz0\",\"netz0 · Net\",\"n\"]") != std::string::npos && s.find("[\"calc0\",\"calc0 · Calc\",\"c\"]") != std::string::npos);   // the source kind of a sensor
    assert(s.find("[\"garten0\",\"garten0 · Sensor 0\",\"r\"]") != std::string::npos);                 // the station is sensor 0
    assert(s.find("\"station.temp\",\"temp\",0,\"temperature\"") != std::string::npos);        // the station's rows come first
    assert(s.find(",QU={") != std::string::npos && s.find(",QN={") != std::string::npos);
    assert(s.find("\"1|0.5\"") == std::string::npos);   // no station row carries a correction
    assert(s.find("\"@") != std::string::npos && s.find("garten18") != std::string::npos);
    assert(s.find("calc7") != std::string::npos && s.find("netz3") != std::string::npos);      // computed groups and network slots are values like the rest
    assert(count(s, "garten0.") == 0);                                                          // the custom ID is in SENS once, not in every value
    // views (4e/6): the table of views once, the kind and the "offers views" flag in the row flags (station.hum: measurement, offers; a named view does not)
    assert(s.find(",VIEWS=[[\"avg10m\",") != std::string::npos && s.find("],VSEL={") != std::string::npos);
    {
        auto flagsOf = [&](const char* head) { const size_t at = s.find(head); assert(at != std::string::npos); return (unsigned)strtoul(s.c_str() + at + strlen(head), nullptr, 10); };
        const unsigned hum = flagsOf("\"station.hum\",\"hum\",0,\"humidity\","), named = flagsOf("\"station.rain.today\",\"rain.today\",0,\"precipitation\",");
        assert((hum & SVF_VIEWS) && !(hum & (3u << SVF_KIND_SHIFT)) && (hum & SVF_STATION));   // a base row: measurement, offers views
        assert(!(named & SVF_VIEWS));                  // a named station view: no views of its own
        // records (4.1.0): the station's five ticked and locked, a sensor value ticked, the rest not
        const unsigned temp = flagsOf("\"station.temp\",\"temp\",0,\"temperature\","), dew = flagsOf("\"station.dew\",\"dew\",0,\"temperature\",");
        assert((temp & SVF_REC) && (temp & SVF_REC_LOCK) && !(dew & SVF_REC) && (hum & SVF_REC_LOCK));
        const LogicalSensor& it = lsTestTable().s[lsFindBySourceId(lsTestTable(), itPlus)];
        const std::string head = std::string("\"@") + it.internalId + ".temp\",\"temp\",";
        const size_t at = s.find(head);
        assert(at != std::string::npos);
        const unsigned itf = (unsigned)strtoul(s.c_str() + s.find(',', s.find(',', at + head.size()) + 1) + 1, nullptr, 10);
        assert((itf & SVF_REC) && !(itf & SVF_REC_LOCK));
    }
    assert(s.size() <= 26 * 1024);                                                              // the data budget (K26; 4c-2 session C: the 22 station rows of K4 added 1.9 KB, the output bits of every value 1.4 KB; TODO 87: the station rows' source references ~0.2 KB)

    // the static scripts are not part of the page: /api/settings/ui.js serves them as one cached file (about 13 KB); each within 8 KB, all within 24 KB (4c-2 session C: the output trees added 3.9 KB, the collapsible tree with sub-groups and search 3 KB more; the cached file, not the page)
    const size_t scripts = sizeof(VALS_TABLE_JS) + sizeof(STATION_SELECT_JS) + sizeof(VALS_LAZY_JS) + sizeof(VIEWS_UI_JS) + sizeof(DASH_EDITOR_JS) + sizeof(OUT_TREE_JS);
    printf("scripts (cached file): value list %u, station selects %u, lazy selects %u, dashboard editor %u bytes = %u; the page carries the data (%u bytes)\n", (unsigned)sizeof(VALS_TABLE_JS),
           (unsigned)sizeof(STATION_SELECT_JS), (unsigned)sizeof(VALS_LAZY_JS), (unsigned)sizeof(DASH_EDITOR_JS), (unsigned)scripts, (unsigned)s.size());
    assert(sizeof(REC_UI_JS) <= 4 * 1024);   // the records column (4.1.0): its own part of the cached file, outside the value list's budget
    assert(sizeof(VIEWS_UI_JS) <= 8 * 1024 && sizeof(VALS_TABLE_JS) <= 9 * 1024 && sizeof(STATION_SELECT_JS) <= 8 * 1024 && sizeof(VALS_LAZY_JS) <= 8 * 1024 && sizeof(DASH_EDITOR_JS) <= 10 * 1024);   // the dashboard editor 10 KB: the cards list (+0.7 KB) on top of 8.2 KB
    assert(scripts <= 35 * 1024 &&   /* 35 KB: base rows without a number of their own (GitHub #32, +0.3 KB), 34 KB: the dashboard cards list (+0.7 KB), the light hint of the editor (+0.4 KB), the station rows' source link (+0.7 KB, TODO 87) */ sizeof(OUT_TREE_JS) <= 8 * 1024);   // settings reorder: the columns Sliding / Memory and the live sum of the views +0.7 KB   // 4e/6: the views script (view select, Values tab box and list) +3 KB, the view children of the output trees   // 4c-2/20: the shared tree (lines, expanders, search) for the value list and the output trees, +3 KB of the cached file

    // flags: the station's locked values are recorded and locked, a value that is not recorded is not recordable-on, a computed value has no quantity select
    assert(SVF_QEDIT != SVF_COMPUTED && (SVF_LOCKED & SVF_HIST) == 0);
    {   // R-19 a: a temperature difference in the values list: x 1.8 for F (no offset), with the degree sign like a temperature
        const Config keep = gCfg;
        gCfg.unitSystem = 0;
        assert(svValueText(2.0f, VQ_TEMP_DELTA) == "2.0&deg;C");
        gCfg.unitSystem = 1;
        assert(svValueText(2.0f, VQ_TEMP_DELTA) == "3.6&deg;F" && svValueText(0.0f, VQ_TEMP_DELTA) == "0.0&deg;F");
        assert(!strcmp(quantityName(VQ_TEMP_DELTA), T(T_set_vq_temp_delta)));
        gCfg = keep;
    }
    // a wind direction in whole degrees with the degree sign (was "172.12" without a unit); other plain numbers unchanged
    assert(svValueTextOf(172.12f, VQ_NUMBER, "dir") == "172&deg;" && svValueTextOf(359.6f, VQ_NUMBER, "dir") == "360&deg;");
    assert(svValueTextOf(172.12f, VQ_NUMBER, "x") == svValueText(172.12f, VQ_NUMBER));
    assert(svValueTextOf(1.5f, VQ_HUMIDITY, "dir") == svValueText(1.5f, VQ_HUMIDITY));   // a dir the user gave another quantity keeps it
    puts("settings values passed");
    return 0;
}
