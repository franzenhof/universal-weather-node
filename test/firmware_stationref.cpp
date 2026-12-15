// The station values' references (src/station_ref.cpp): which forms each station value takes, and the 4.0.x number
// settings as a write-only input.
#include "Arduino.h"
#include "board_table.h"
#include "computed.h"
#include "value_pool.h"
#include "ls_host.h"
#include "station_ref.h"
#include "globals.h"
#include "value_meta.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static uint32_t seq = 0;
static uint32_t rnd() { return 0x400001u + seq++ * 13; }
static std::string iidOf(uint32_t sourceId) { return lsTestTable().s[lsFindBySourceId(lsTestTable(), sourceId)].internalId; }
// computed_run.cpp stand-in: group E2000001 defines the key "uv" only
bool compDefinesKey(uint32_t owner, const char* key) { return owner == 0xE2000001UL && !strcmp(key, "uv"); }
static bool ok(StationValue sv, const std::string& ref) { SvWhy w; return svRefCheck(sv, ref.c_str(), w); }
static SvWhy why(StationValue sv, const std::string& ref) { SvWhy w; svRefCheck(sv, ref.c_str(), w); return w; }

int main()
{
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    btEnsure(lsTestTable(), rnd);
    const uint32_t A = 0x300000AA, B = 0x300000BB;
    assert(lsAdd(lsTestTable(), A, "Aussen", rnd) >= 0 && lsAdd(lsTestTable(), B, "Garten", rnd) >= 0 && lsAdd(lsTestTable(), 0xE1000001UL, "Net", rnd) >= 0);
    const std::string a = "@" + iidOf(A), b = "@" + iidOf(B), net = "@" + iidOf(0xE1000001UL);
    const std::string bme = "@" + iidOf(btTableId(btIndexOfChip(AIR_BME280))), sht = "@" + iidOf(btTableId(btIndexOfChip(AIR_SHT3X)));
    const std::string ds1 = "@" + iidOf(btTableId(btIndexOfProbe(0))), ds3 = "@" + iidOf(btTableId(btIndexOfProbe(2)));
    const std::string anemo = "@" + iidOf(btTableId(btIndexOfPcb(BT_PCB_ANEMOMETER))), rain = "@" + iidOf(btTableId(btIndexOfPcb(BT_PCB_RAINGAUGE))), uv = "@" + iidOf(btTableId(btIndexOfPcb(BT_PCB_UVINPUT)));
    const std::string ina = "@" + iidOf(btTableId(btIndexOfChip(AIR_INA226)));

    // ---- names, order, sizes ----
    static_assert(SV_TEMP == 0 && SV_WIND == 1 && SV_RAIN == 2 && SV_UV == 3 && SV_LIGHT == 4 && SV_PRESS == 5 && SV_HUM == 6, "the StationValue order, humidity appended");
    assert(!strcmp(svName(SV_TEMP), "temp") && !strcmp(svName(SV_HUM), "hum") && !strcmp(svName(SV_LIGHT), "light") && !strcmp(svName(SV_COUNT), ""));
    assert(!strcmp(svNaturalKey(SV_LIGHT), "lux") && !strcmp(svNaturalKey(SV_WIND), "wind") && !strcmp(svNaturalKey(SV_RAIN), "rain") && !strcmp(svNaturalKey(SV_UV), "uv"));
    assert(svQuantity(SV_PRESS) == VQ_PRESSURE && svQuantity(SV_WIND) == VQ_WIND_SPEED && svQuantity(SV_RAIN) == VQ_PRECIPITATION && svQuantity(SV_UV) == VQ_UV_INDEX);
    assert(strlen("@L3F9A2C.") + VP_KEY_LEN <= SV_REF_LEN);

    // ---- the PCB entries' default IDs are valid custom IDs ----
    for (int k = 0; k < BT_PCB_COUNT; k++) {
        char id[BS_ID_MAX + 1];
        btDefaultId(btIndexOfPcb(k), id, sizeof id);
        assert(lsCustomIdCheck(id) == LS_ID_OK);
        assert(lsFindByCustomId(lsTestTable(), id) == lsFindBySourceId(lsTestTable(), btTableId(btIndexOfPcb(k))));
    }

    // ---- allowed forms for every station value ----
    for (int i = 0; i < SV_COUNT; i++) {
        const StationValue sv = (StationValue)i;
        assert(ok(sv, "") && ok(sv, "auto") && ok(sv, a));
        gCfg.net[0].format = NET_FMT_UWN;                                                   // a network sensor that reads another node has the meaning of its values
        assert(ok(sv, net));
        gCfg.net[0].format = NET_FMT_JSON;                                                  // a JSON / plain sensor has no fixed values: one of its values (K23)
        assert(why(sv, net) == SVW_CHOOSE_VALUES);
        gCfg.net[0].format = NET_FMT_TTN;
        assert(ok(sv, net));
        gCfg.net[0].format = NET_FMT_JSON;
        assert(why(sv, "station") == SVW_FORBIDDEN && why(sv, a + ".temp.avg10m") == SVW_FORBIDDEN);   // no "station", no views
        assert(why(sv, "bogus") == SVW_FORM && why(sv, "@L3F9") == SVW_FORM && why(sv, a + ".Bad") == SVW_FORM);
        assert(why(sv, "@L000000") == SVW_UNKNOWN);
    }
    // a single value: temperature / humidity / pressure / light with a matching quantity
    assert(ok(SV_TEMP, a + ".temp") && ok(SV_HUM, a + ".hum") && ok(SV_PRESS, b + ".press") && ok(SV_LIGHT, b + ".lux"));
    assert(why(SV_TEMP, a + ".hum") == SVW_QUANTITY && why(SV_HUM, a + ".temp") == SVW_QUANTITY && why(SV_LIGHT, a + ".press") == SVW_QUANTITY);
    assert(why(SV_TEMP, net + ".weather_temp") == SVW_QUANTITY);                     // a plain number until the user says what it is
    assert(vmSet(vmTestTable(), iidOf(0xE1000001UL).c_str(), "weather_temp", VQ_TEMPERATURE, false));
    assert(ok(SV_TEMP, net + ".weather_temp"));                                       // its quantity set: now a temperature
    assert(ok(SV_TEMP, bme + ".temp") && ok(SV_HUM, bme + ".hum") && ok(SV_PRESS, bme + ".press") && ok(SV_LIGHT, bme + ".lux"));
    assert(why(SV_TEMP, bme + ".bogus") == SVW_UNKNOWN);                              // a chip knows its keys
    assert(why(SV_TEMP, ina + ".volt") == SVW_QUANTITY && ok(SV_TEMP, ds1 + ".temp") && why(SV_TEMP, ds1 + ".hum") == SVW_UNKNOWN);
    // wind (the speed), rain (a counter), UV: a single value of the matching quantity too
    assert(ok(SV_WIND, a + ".wind") && ok(SV_RAIN, a + ".rain") && ok(SV_UV, a + ".uv"));       // a radio sensor's fixed keys carry their quantity
    for (StationValue sv : { SV_WIND, SV_RAIN, SV_UV }) assert(why(sv, a + ".temp") == SVW_QUANTITY);
    assert(why(SV_WIND, a + ".gust") == SVW_OK && why(SV_WIND, a + ".dir") == SVW_QUANTITY);    // the gust is a wind speed too; the direction is a part, not the speed
    {   // the wind's parts: empty, or a value of a sensor (the gust a wind speed, the direction a plain number)
        SvWhy w;
        assert(windPartFormOk("") && windPartFormOk((a + ".gust").c_str()) && !windPartFormOk("auto") && !windPartFormOk(a.c_str()) && !windPartFormOk((a + ".gust.avg10m").c_str()));
        assert(windPartCheck(0, "", w) && windPartCheck(0, (a + ".gust").c_str(), w) && windPartCheck(1, (a + ".dir").c_str(), w));
        assert(!windPartCheck(0, (a + ".dir").c_str(), w) && w == SVW_QUANTITY && !windPartCheck(1, (a + ".gust").c_str(), w) && w == SVW_QUANTITY);
        assert(!windPartCheck(0, "@L000000.gust", w) && w == SVW_UNKNOWN && !windPartCheck(2, "", w) && w == SVW_FORM);
    }
    // which board entries serve which value
    assert(ok(SV_TEMP, ds1) && why(SV_HUM, ds1) == SVW_WRONG_KIND && why(SV_PRESS, ds1) == SVW_WRONG_KIND);
    assert(ok(SV_WIND, anemo) && ok(SV_RAIN, rain) && ok(SV_UV, uv));
    assert(why(SV_TEMP, anemo) == SVW_WRONG_KIND && why(SV_RAIN, anemo) == SVW_WRONG_KIND && why(SV_WIND, rain) == SVW_WRONG_KIND && why(SV_UV, anemo) == SVW_WRONG_KIND);
    assert(why(SV_WIND, bme) == SVW_WRONG_KIND && why(SV_RAIN, sht) == SVW_WRONG_KIND && ok(SV_TEMP, bme) && ok(SV_LIGHT, sht));
    assert(why(SV_TEMP, anemo + ".temp") == SVW_WRONG_KIND);                          // a PCB input has no values yet (and is no temperature)

    // ---- the board entry of a station value ----
    char id[LS_INTERNAL_ID_LEN + 1];
    AirMask chips = airBit(AIR_BME280);
    assert(svBoardEntry(SV_TEMP, lsTestTable(), chips, id) && bme == std::string("@") + id);
    assert(svBoardEntry(SV_HUM, lsTestTable(), chips, id) && bme == std::string("@") + id);
    assert(svBoardEntry(SV_PRESS, lsTestTable(), chips, id) && bme == std::string("@") + id);
    assert(!svBoardEntry(SV_LIGHT, lsTestTable(), chips, id));                       // no light chip found
    chips |= airBit(AIR_SHT3X) | airBit(AIR_BH1750);
    assert(svBoardEntry(SV_TEMP, lsTestTable(), chips, id) && sht == std::string("@") + id);   // the chosen T/H chip, not the BME280
    assert(svBoardEntry(SV_PRESS, lsTestTable(), chips, id) && bme == std::string("@") + id);
    assert(svBoardEntry(SV_LIGHT, lsTestTable(), chips, id) && iidOf(btTableId(btIndexOfChip(AIR_BH1750))) == id);
    assert(svBoardEntry(SV_WIND, lsTestTable(), 0, id) && anemo == std::string("@") + id);
    assert(svBoardEntry(SV_RAIN, lsTestTable(), 0, id) && rain == std::string("@") + id && svBoardEntry(SV_UV, lsTestTable(), 0, id) && uv == std::string("@") + id);
    assert(!svBoardEntry(SV_TEMP, lsTestTable(), 0, id));
    assert(!svBoardEntry(SV_WIND, LogicalSensorTable(), 0, id));                       // the entry is missing

    // ---- the 4.0.x numbers as a write-only input ----
    char out[SV_REF_LEN];
    chips = airBit(AIR_BME280);
    for (int i = 0; i < SV_COUNT; i++) {   // 0 = auto, 34 = off, for every value
        assert(svRefFromOldSel((StationValue)i, 0, "", lsTestTable(), chips, "", out) && !strcmp(out, "auto"));
        assert(svRefFromOldSel((StationValue)i, 34, "", lsTestTable(), chips, "", out) && !out[0]);
        assert(!svRefFromOldSel((StationValue)i, 39, "", lsTestTable(), chips, "", out) && !out[0]);
        assert(!svRefFromOldSel((StationValue)i, -1, "", lsTestTable(), chips, "", out));
    }
    // 1 = board: the chip of that group, the PCB input
    assert(svRefFromOldSel(SV_TEMP, 1, "", lsTestTable(), chips, "", out) && bme == out);
    assert(svRefFromOldSel(SV_HUM, 1, "", lsTestTable(), chips, "", out) && bme == out);
    assert(svRefFromOldSel(SV_PRESS, 1, "", lsTestTable(), chips, "", out) && bme == out);
    assert(!svRefFromOldSel(SV_LIGHT, 1, "", lsTestTable(), chips, "", out) && !out[0]);   // no light chip: refused
    assert(svRefFromOldSel(SV_WIND, 1, "", lsTestTable(), 0, "", out) && anemo == out);
    assert(svRefFromOldSel(SV_RAIN, 1, "", lsTestTable(), 0, "", out) && rain == out && svRefFromOldSel(SV_UV, 1, "", lsTestTable(), 0, "", out) && uv == out);
    assert(!svRefFromOldSel(SV_TEMP, 1, "", lsTestTable(), 0, "", out));                    // no chip at all
    // 2-33 = wireless n: the bound internal ID, else the n-th ★ entry, else refused
    assert(svRefFromOldSel(SV_TEMP, 3, iidOf(B).c_str(), lsTestTable(), chips, "", out) && b == out);   // bound
    assert(svRefFromOldSel(SV_TEMP, 3, "", lsTestTable(), chips, "", out) && b == out);                  // number 3 = the 2nd ★ entry
    assert(svRefFromOldSel(SV_RAIN, 2, "", lsTestTable(), chips, "", out) && a == out);
    assert(svRefFromOldSel(SV_TEMP, 4, "", lsTestTable(), chips, "", out) && net == out);
    assert(!svRefFromOldSel(SV_TEMP, 5, "", lsTestTable(), chips, "", out) && !out[0]);                  // beyond the ★ list: refused
    assert(svRefFromOldSel(SV_TEMP, 5, iidOf(A).c_str(), lsTestTable(), chips, "", out) && a == out);    // the bound ID wins over the number
    assert(svRefFromOldSel(SV_TEMP, 5, "L000000", lsTestTable(), chips, "", out) == false);              // an ID not in the table, number beyond
    assert(!svRefFromOldSel(SV_TEMP, 2, "L000000", lsTestTable(), chips, "", out) && !out[0]);           // a bound ID that is gone: refused (never another sensor's value)
    // 35-37 = DS18B20: temperature only
    assert(svRefFromOldSel(SV_TEMP, 35, "", lsTestTable(), chips, "", out) && (ds1 + ".temp") == out);
    assert(svRefFromOldSel(SV_TEMP, 37, "", lsTestTable(), chips, "", out) && (ds3 + ".temp") == out);
    assert(ok(SV_TEMP, out));
    assert(!svRefFromOldSel(SV_HUM, 35, "", lsTestTable(), chips, "", out) && !svRefFromOldSel(SV_WIND, 36, "", lsTestTable(), chips, "", out));
    // 38 = humidity "same as the temperature": the temperature's reference; a probe has no humidity
    assert(svRefFromOldSel(SV_HUM, 38, "", lsTestTable(), chips, "auto", out) && !strcmp(out, "auto"));
    assert(svRefFromOldSel(SV_HUM, 38, "", lsTestTable(), chips, b.c_str(), out) && b == out);
    assert(svRefFromOldSel(SV_HUM, 38, "", lsTestTable(), chips, bme.c_str(), out) && bme == out);
    assert(svRefFromOldSel(SV_HUM, 38, "", lsTestTable(), chips, (ds1 + ".temp").c_str(), out) && !out[0]);   // a probe: off
    assert(svRefFromOldSel(SV_HUM, 38, "", lsTestTable(), chips, "", out) && !out[0]);                         // temperature off: off
    assert(!svRefFromOldSel(SV_TEMP, 38, "", lsTestTable(), chips, "auto", out));                             // only the humidity has "same"
    assert(!svRefFromOldSel(SV_HUM, 38, "", lsTestTable(), chips, "garbage", out));


    // ---- the humidity hint: another sensor than the temperature's ----
    {
        lsTestTable() = LogicalSensorTable();
        const uint32_t K = 0x300000C1, G = 0x300000C2;
        assert(lsAdd(lsTestTable(), K, "Keller", rnd) >= 0 && lsAdd(lsTestTable(), G, "Garten", rnd) >= 0);
        assert(lsAdd(lsTestTable(), compSensorId(0), "Calc", rnd) >= 0);
        const std::string k = iidOf(K), g = iidOf(G), c = iidOf(compSensorId(0));
        assert(!svHumMismatch(k.c_str(), k.c_str(), lsTestTable()).mismatch);            // the same sensor
        assert(!svHumMismatch("", k.c_str(), lsTestTable()).mismatch && !svHumMismatch(g.c_str(), "", lsTestTable()).mismatch);   // one side unresolved
        assert(!svHumMismatch(g.c_str(), c.c_str(), lsTestTable()).mismatch);            // humidity from a computed group: the user's formula
        assert(!svHumMismatch(g.c_str(), "L000099", lsTestTable()).mismatch);            // not in the table
        vpClearAll();
        SvHumHint h = svHumMismatch(g.c_str(), k.c_str(), lsTestTable());
        assert(h.mismatch && !h.humTempKey[0]);                                            // keller delivers no temperature
        vpPut(K, "temp", 8.0f, 1000);
        h = svHumMismatch(g.c_str(), k.c_str(), lsTestTable());
        assert(h.mismatch && !strcmp(h.humTempKey, "temp"));                               // ... now it does: rh_at can be offered
    }
    {   // which sensors the source select offers as a whole (svWholeOffered): a whole sensor is read by its natural key
        assert(svWholeOffered(SV_UV, 0xE2000001UL) && !svWholeOffered(SV_TEMP, 0xE2000001UL));   // computed: only with that key
        assert(!svWholeOffered(SV_UV, 0xE2000002UL));                                             // a group without it
        gCfg.net[0].format = NET_FMT_JSON;
        assert(!svWholeOffered(SV_TEMP, 0xE1000001UL));                                           // JSON / plain: values only
        gCfg.net[0].format = NET_FMT_UWN;
        assert(svWholeOffered(SV_TEMP, 0xE1000001UL));
        gCfg.net[0] = NetSlotCfg();
        assert(svWholeOffered(SV_UV, A));                                                         // a radio sensor
    }
    puts("Firmware stationref regressions passed.");
    return 0;
}
