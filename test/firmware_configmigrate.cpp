// The one-time migration of the 4.0.x value sources (src/config_migrate_ivo.cpp): numbers + bound IDs -> references.
#include "Arduino.h"
#include "board_table.h"
#include "config_migrate.h"
#include "ls_host.h"
#include "series_def.h"
#include "value_meta.h"
#include "value_out.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

static uint32_t seq = 0;
static uint32_t rnd() { return 0x400001u + seq++ * 13; }
static std::string iidOf(uint32_t sourceId) { return lsTestTable().s[lsFindBySourceId(lsTestTable(), sourceId)].internalId; }

int main()
{
    lsTestTable() = LogicalSensorTable();
    btEnsure(lsTestTable(), rnd);
    const uint32_t A = 0x300000AA, B = 0x300000BB;
    assert(lsAdd(lsTestTable(), A, "Aussen", rnd) >= 0 && lsAdd(lsTestTable(), B, "Garten", rnd) >= 0);
    const std::string a = "@" + iidOf(A), b = "@" + iidOf(B);
    const std::string bme = "@" + iidOf(btTableId(btIndexOfChip(AIR_BME280)));
    const std::string ds2 = "@" + iidOf(btTableId(btIndexOfProbe(1))) + ".temp";
    const std::string anemo = "@" + iidOf(btTableId(btIndexOfPcb(BT_PCB_ANEMOMETER)));
    const AirMask chips = airBit(AIR_BME280);
    char out[SV_COUNT][SV_REF_LEN];
    char notes[400];

    // 4.0.x defaults: everything Auto, the humidity "same" -> Auto
    CmOldSources o;
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 0 && !notes[0]);
    // temperature and humidity: 4.0.x Auto took the board's T/H chip first -> its entry (Auto now is ★ sensors only)
    assert(bme == out[SV_TEMP] && bme == out[SV_HUM]);
    for (int i = 0; i < SV_COUNT; i++) if (i != SV_TEMP && i != SV_HUM) assert(!strcmp(out[i], "auto"));
    o.hum = 0;   // humidity on Auto of its own: the chip too
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 0 && bme == out[SV_HUM]);
    // no board chip found: Auto stays Auto
    o.hum = 38;
    assert(cmStationRefs(o, lsTestTable(), 0, out, notes, sizeof notes) == 0 && !strcmp(out[SV_TEMP], "auto") && !strcmp(out[SV_HUM], "auto"));

    // board (T/H chip found; wind = the anemometer), a bound ★ sensor, by number, a probe, off
    o.sel[SV_TEMP] = 2;  strcpy(o.iid[SV_TEMP], iidOf(B).c_str());   // wireless n, bound to B (the ★ order may have changed)
    o.sel[SV_WIND] = 1;
    o.sel[SV_RAIN] = 3;                                              // wireless 2 by number = the 2nd ★ entry
    o.sel[SV_LIGHT] = 34;
    o.sel[SV_PRESS] = 1;
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 0);
    assert(b == out[SV_TEMP] && anemo == out[SV_WIND] && !strlen(out[SV_LIGHT]) && bme == out[SV_PRESS]);
    assert(a == out[SV_RAIN] || b == out[SV_RAIN]);
    assert(b == out[SV_HUM]);   // "same as the temperature": the temperature's reference (humidity is its own value now)

    // humidity: its own source, a probe as the temperature gives "same" no humidity
    o = CmOldSources();
    o.sel[SV_TEMP] = 36;   // probe 2
    int n = cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes);
    assert(ds2 == out[SV_TEMP] && !strlen(out[SV_HUM]) && n == 1 && strstr(notes, "hum"));
    o.hum = 1;   // the board's humidity
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 0 && bme == out[SV_HUM]);
    o.hum = 34;
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 0 && !strlen(out[SV_HUM]));
    o.hum = 3; strcpy(o.humIid, iidOf(A).c_str());
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 0 && a == out[SV_HUM]);

    // board with no chip found: Auto + a note (Q6); wireless n beyond the ★ list: off + a note; invalid: Auto + a note
    o = CmOldSources();
    o.sel[SV_TEMP] = 1; o.hum = 1; o.sel[SV_RAIN] = 2 + 9; o.sel[SV_UV] = 99;
    n = cmStationRefs(o, lsTestTable(), 0, out, notes, sizeof notes);
    assert(!strcmp(out[SV_TEMP], "auto") && !strcmp(out[SV_HUM], "auto") && !strlen(out[SV_RAIN]) && !strcmp(out[SV_UV], "auto"));
    assert(n == 4 && strstr(notes, "temp") && strstr(notes, "rain") && strstr(notes, "uv"));

    // a bound ID that is gone: off (never another sensor's value), with a note
    o = CmOldSources();
    o.sel[SV_TEMP] = 2; strcpy(o.iid[SV_TEMP], "L000099");
    assert(cmStationRefs(o, lsTestTable(), chips, out, notes, sizeof notes) == 2 && !strlen(out[SV_TEMP]));   // + the humidity ("same")

    // ---- the 4.0.x computed sensors -> computed values ----
    {
        lsTestTable() = LogicalSensorTable();
        vmTestTable() = ValueMetaTable();
        int e0 = lsAdd(lsTestTable(), compSensorId(0), "Greenhouse", rnd); assert(e0 >= 0 && lsSetCustomId(lsTestTable(), e0, "gh"));
        assert(lsAdd(lsTestTable(), A, "Aussen", rnd) >= 0);
        int e1 = lsAdd(lsTestTable(), compSensorId(2), "Second", rnd);     assert(e1 >= 0 && lsSetCustomId(lsTestTable(), e1, "two"));
        std::unique_ptr<CompSettingsV1> old(new CompSettingsV1());
        std::unique_ptr<CompSettings> now(new CompSettings());
        old->slot[0].on = 1;
        strcpy(old->slot[0].f[VF_TEMP], "min(a_temp, b_temp)");
        strcpy(old->slot[0].f[VF_RAIN], "ds1_temp");
        strcpy(old->slot[2].f[VF_WIND], "gh_temp + GH_hum + gh.press + ds1_temp");   // the old forms of a computed sensor are rewritten
        old->slot[2].on = 0;
        char cn[300];
        assert(cmComputed(*old, lsTestTable(), *now, cn, sizeof cn) == 0 && !cn[0]);
        assert(compRowCount(*now) == 3 && now->on[0] == 1 && now->on[2] == 0 && !now->on[1]);
        assert(now->v[0].group == 0 && !strcmp(now->v[0].key, "temp") && now->v[0].quantity == VQ_TEMPERATURE && !strcmp(now->v[0].f, "min(a_temp, b_temp)"));
        assert(!strcmp(now->v[1].key, "rain") && now->v[1].kind == VKIND_COUNTER && now->v[1].quantity == VQ_NUMBER);
        assert(now->v[2].group == 2 && !strcmp(now->v[2].key, "wind") && now->v[2].quantity == VQ_WIND_SPEED && now->v[2].kind == VKIND_WIND_SPEED);
        assert(!strcmp(now->v[2].f, "gh.temp + gh.hum + gh.press + ds1_temp"));
        // validates as a whole (the group's entries exist, keys are valid)
        CompPlan plan; CompIssue issue;
        assert(compValidate(*now, lsTestTable(), StationInputs(), plan, issue));
        // a slot without a table entry gets one; a slot that was never used stays out
        old->slot[3].f[VF_UV][0] = '1'; old->slot[3].f[VF_UV][1] = 0;
        assert(lsFindBySourceId(lsTestTable(), compSensorId(3)) < 0);
        cmComputed(*old, lsTestTable(), *now, cn, sizeof cn);
        assert(lsFindBySourceId(lsTestTable(), compSensorId(3)) >= 0 && lsFindBySourceId(lsTestTable(), compSensorId(1)) < 0);
        // (a rename `gh_temp` -> `gh.temp` never changes the length: the "too long" note cannot happen)
        cmComputed(*old, lsTestTable(), *now, cn, sizeof cn);
        // the migrated values go to the free outputs: out flag on, quantity kept, in the output collection
        cmComputedMeta(*now, lsTestTable(), vmTestTable());
        const std::string gh = iidOf(compSensorId(0));
        assert(vmOut(gh.c_str(), "temp") && vmQuantity(gh.c_str(), "temp") == VQ_TEMPERATURE && vmOut(gh.c_str(), "rain"));
        assert(!vmOut(gh.c_str(), "hum"));

        // alarms: a measurement of a computed sensor is a value reference already (alarms.cpp, ALR3 -> ALR4); a state of it never existed -> off
        AlarmRule rules[ALARM_RULES];
        rules[0].src = AS_VALUE; snprintf(rules[0].ref, sizeof rules[0].ref, "@%s.temp", gh.c_str()); rules[0].enabled = 1;
        rules[1].src = AS_STATUS; rules[1].status = AST_LEAK; strcpy(rules[1].statusIid, gh.c_str()); rules[1].enabled = 1; strcpy(rules[1].name, "leak");
        rules[2].src = AS_STATUS; rules[2].status = AST_BATTERY_LOW; strcpy(rules[2].statusIid, iidOf(A).c_str()); rules[2].enabled = 1;   // a real radio sensor: untouched
        rules[3].src = AS_VALUE; strcpy(rules[3].ref, "station.temp");
        cn[0] = 0;
        assert(cmComputedAlarms(rules, lsTestTable(), cn, sizeof cn) == 1);
        assert(rules[0].src == AS_VALUE && rules[0].enabled);
        assert(rules[1].src == AS_OFF && !rules[1].enabled && strstr(cn, "leak"));
        assert(rules[2].src == AS_STATUS && rules[3].src == AS_VALUE);

        // series on a fixed field -> the pool series of that value; the ring resolution stays the same (the history keeps its scale)
        static_assert(SF_P_TEMPERATURE != SF_TEMP, "different fields");
        assert(SERIES_FIELDS[SF_TEMP].step == SERIES_FIELDS[SF_P_TEMPERATURE].step);
        assert(SERIES_FIELDS[SF_HUM].step != SERIES_FIELDS[SF_P_HUMIDITY].step);   // humidity: 1 % -> 0.1 %: the ring scale differs
        assert(SERIES_FIELDS[SF_PRESS].step == SERIES_FIELDS[SF_P_PRESSURE].step && SERIES_FIELDS[SF_LUX].step == SERIES_FIELDS[SF_P_ILLUMINANCE].step);
        SeriesDef defs[SERIES_MAX];
        strcpy(defs[0].name, "gh temp"); strcpy(defs[0].sensorInternalId, gh.c_str()); defs[0].field = SF_TEMP;
        strcpy(defs[1].name, "gh moist"); strcpy(defs[1].sensorInternalId, gh.c_str()); defs[1].field = SF_MOIST;
        strcpy(defs[2].name, "radio"); strcpy(defs[2].sensorInternalId, iidOf(A).c_str()); defs[2].field = SF_TEMP;
        cn[0] = 0;
        const uint32_t keyBefore = seriesKey(defs[0]);
        assert(cmComputedSeries(defs, lsTestTable(), cn, sizeof cn) == 2);
        // the converted series has another stored key: its history starts again (seriesKey(), history_store.cpp), not read with another scale
        assert(defs[0].field == SF_P_TEMPERATURE && !strcmp(defs[0].valueKey, "temp") && defs[0].used());
        assert(!defs[1].used() && strstr(cn, "gh moist") && seriesKey(defs[0]) != keyBefore);
        assert(defs[2].field == SF_TEMP && defs[2].used());
    }
    std::puts("config migrate ok");
    return 0;
}
