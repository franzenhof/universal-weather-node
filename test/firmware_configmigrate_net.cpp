// The migration of the 4.0.x network sensors (key fields in the slots, blob "netsens") to values without key fields
// (src/config_migrate_net.cpp, net_sensor.h): the slots, the meaning of the values, the station references, the renamed references
// of the fields of the weather networks (out_refs_store.h).
#include "config_migrate.h"
#include "ls_host.h"
#include "out_refs_store.h"
#include "units.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <memory>

static std::string iidOf(uint32_t id) { const int i = lsFindBySourceId(lsTestTable(), id); return i >= 0 ? lsTestTable().s[i].internalId : ""; }

int main()
{
    static_assert(offsetof(CmNetSlotV2, key) == 166 && offsetof(CmNetSlotV2, ttn) == 166, "the key area starts after the address");
    CmNetSlotV2 old[NET_SLOTS];
    memset(old, 0, sizeof old);
    old[0].type = NET_MQTT; old[0].format = NET_FMT_JSON; old[0].freshMin = 20; old[0].pollSec = 60; strcpy(old[0].addr, "home/weather");
    strcpy(old[0].key[VF_TEMP], "main.temp"); strcpy(old[0].key[VF_HUM], "main.humidity"); strcpy(old[0].key[VF_RAIN], "rain.total");
    strcpy(old[0].key[VF_UV], "uv"); strcpy(old[0].key[VF_WIND], "wind.speed"); strcpy(old[0].key[VF_DIR], "wind.deg");
    old[1].type = NET_MQTT; old[1].format = NET_FMT_PLAIN; old[1].freshMin = 10; old[1].pollSec = 60; strcpy(old[1].addr, "esphome/garden/");
    strcpy(old[1].key[VF_TEMP], "temperature/state"); strcpy(old[1].key[VF_PRESS], "pressure");
    old[2].type = NET_REST; old[2].format = NET_FMT_UWN; old[2].freshMin = 10; old[2].pollSec = 120; strcpy(old[2].addr, "http://g75/api/data");
    strcpy(old[2].key[VF_TEMP], "junk");                          // a stale key of a format without keys: never carried over
    old[3].type = NET_REST; old[3].format = NET_FMT_TTN; old[3].freshMin = 30; old[3].pollSec = 90;
    strcpy(old[3].ttn.app, "garten"); strcpy(old[3].ttn.dev, "uwn-1"); strcpy(old[3].ttn.apiKey, "NNSXS.secret"); old[3].ttn.cluster = NET_TTN_NAM1; old[3].ttn.live = 1;

    NetSlotCfg out[NET_SLOTS];
    CmNetValue vals[CM_NET_VALUES_MAX];
    char notes[300];
    const int n = cmNetSlots(old, out, vals, notes, sizeof notes);
    assert(n == 8);
    assert(out[0].type == NET_MQTT && out[0].format == NET_FMT_JSON && out[0].freshMin == 20 && !strcmp(out[0].addr, "home/weather"));
    assert(out[1].format == NET_FMT_PLAIN && !strcmp(out[1].addr, "esphome/garden/") && out[2].format == NET_FMT_UWN && out[2].type == NET_REST && out[2].pollSec == 120);
    assert(out[3].format == NET_FMT_TTN && !strcmp(out[3].ttn.app, "garten") && !strcmp(out[3].ttn.dev, "uwn-1") && !strcmp(out[3].ttn.apiKey, "NNSXS.secret") &&
           out[3].ttn.cluster == NET_TTN_NAM1 && out[3].ttn.live == 1 && out[3].freshMin == 30);
    // the key fields, in slot / field order: JSON paths flattened, a plain topic's last level
    struct W { int slot, field; const char *from, *to; };
    const W want[] = { { 0, VF_TEMP, "temp", "main_temp" }, { 0, VF_HUM, "hum", "main_humidity" }, { 0, VF_WIND, "wind", "wind_speed" }, { 0, VF_DIR, "dir", "wind_deg" },
                       { 0, VF_RAIN, "rain", "rain_total" }, { 0, VF_UV, "uv", "uv" }, { 1, VF_TEMP, "temp", "state" }, { 1, VF_PRESS, "press", "pressure" } };
    for (int i = 0; i < 8; i++) assert(vals[i].slot == want[i].slot && vals[i].field == want[i].field && !strcmp(vals[i].from, want[i].from) && !strcmp(vals[i].to, want[i].to));
    assert(strstr(notes, "network sensor 2") && strstr(notes, "several levels") && !strstr(notes, "network sensor 1"));   // the multi-level plain topic is reported

    // the sensor table: both slots are ★ sensors; the meaning of the values
    lsTestTable() = LogicalSensorTable();
    assert(lsAdd(lsTestTable(), netSensorId(0), "Wetter", [] () -> uint32_t { return 0xA0001u; }) >= 0);
    assert(lsAdd(lsTestTable(), netSensorId(1), "Garten", [] () -> uint32_t { return 0xA0002u; }) >= 0);
    const std::string i0 = iidOf(netSensorId(0)), i1 = iidOf(netSensorId(1));
    ValueMetaTable* vm = new ValueMetaTable();
    cmNetMeta(vals, n, lsTestTable(), *vm);
    auto q = [&](const std::string& iid, const char* k) { const int i = vmFind(*vm, iid.c_str(), k); return i >= 0 ? (int)vm->e[i].quantity : -1; };
    auto kind = [&](const std::string& iid, const char* k) { const int i = vmFind(*vm, iid.c_str(), k); return i >= 0 ? (int)vm->e[i].kind : -1; };
    assert(q(i0, "main_temp") == VQ_TEMPERATURE && q(i0, "main_humidity") == VQ_HUMIDITY && q(i0, "wind_speed") == VQ_WIND_SPEED && kind(i0, "wind_speed") == VKIND_WIND_SPEED);
    assert(q(i0, "rain_total") == VQ_PRECIPITATION && kind(i0, "rain_total") == VKIND_COUNTER && kind(i0, "wind_deg") == VKIND_DIRECTION);
    assert(q(i1, "pressure") == VQ_PRESSURE && q(i1, "state") == VQ_TEMPERATURE);                       // a temperature called "state"
    assert(q(i0, "uv") == -1);                                                                         // the fixed key `uv`: the default already says UV index
    // the outputs that sent them as radio values keep them (the four legacy bits); the fixed key keeps today's default
    assert(vmOutOnIn(*vm, i0.c_str(), "main_temp", OB_HA) && vmOutOnIn(*vm, i0.c_str(), "main_temp", OB_MQTT) && vmOutOnIn(*vm, i0.c_str(), "main_temp", OB_INFLUX) && vmOutOnIn(*vm, i0.c_str(), "main_temp", OB_METRICS));
    assert(!vmOutOnIn(*vm, i0.c_str(), "main_other", OB_HA));
    delete vm;

    // station references that named a network sensor as a whole follow the field; a sensor of another kind is left alone
    char refs[SV_COUNT][SV_REF_LEN];
    for (int sv = 0; sv < SV_COUNT; sv++) strcpy(refs[sv], "auto");
    snprintf(refs[SV_TEMP], SV_REF_LEN, "@%s", i0.c_str());
    snprintf(refs[SV_HUM], SV_REF_LEN, "@%s", i0.c_str());
    snprintf(refs[SV_PRESS], SV_REF_LEN, "@%s", i1.c_str());
    snprintf(refs[SV_LIGHT], SV_REF_LEN, "@%s", i0.c_str());         // slot 0 has no illuminance key: stays as it is
    snprintf(refs[SV_UV], SV_REF_LEN, "@%s.uv", i0.c_str());         // a single value: not touched here (the key rename handles it)
    assert(cmNetStationRefs(vals, n, lsTestTable(), refs) == 3);
    char b[SV_REF_LEN];
    snprintf(b, sizeof b, "@%s.main_temp", i0.c_str()); assert(!strcmp(refs[SV_TEMP], b));
    snprintf(b, sizeof b, "@%s.main_humidity", i0.c_str()); assert(!strcmp(refs[SV_HUM], b));
    snprintf(b, sizeof b, "@%s.pressure", i1.c_str()); assert(!strcmp(refs[SV_PRESS], b));
    snprintf(b, sizeof b, "@%s", i0.c_str()); assert(!strcmp(refs[SV_LIGHT], b) && !strcmp(refs[SV_WIND], "auto"));

    // the fields of the weather networks that read a renamed value
    std::unique_ptr<OutRefs> empty(new OutRefs());
    orefsReplace(*empty);
    assert(orefsSet(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp1"), "@L111111.temp") && orefsSet(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp2"), "@L111111.temp.avg10m") &&
           orefsSet(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp3"), "@L111111.temperature") && orefsSet(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp4"), "@L222222.temp"));
    assert(orefsRename("@L111111.temp", "@L111111.main_temp") == 2);
    char r[VR_TEXT_MAX];
    orefsRefOf(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp1"), r, sizeof r); assert(!strcmp(r, "@L111111.main_temp"));
    orefsRefOf(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp2"), r, sizeof r); assert(!strcmp(r, "@L111111.main_temp.avg10m"));
    orefsRefOf(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp3"), r, sizeof r); assert(!strcmp(r, "@L111111.temperature"));   // another key: untouched
    orefsRefOf(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "soil_temp4"), r, sizeof r); assert(!strcmp(r, "@L222222.temp"));         // another sensor: untouched

    // the unit a message arrives in becomes metric once (the input unit of a value)
    assert(unitToMetric(PK_TEMP, 50.0f, UNIT_F) == 10.0f && unitToMetric(PK_SPEED, 36.0f, UNIT_KMH) == 10.0f && unitToMetric(PK_RAIN, 1.0f, UNIT_IN) == 25.4f);
    assert(unitToMetric(PK_PRESS, 1.0f, UNIT_INHG) == 33.8639f && unitToMetric(PK_PLAIN, 5.0f, UNIT_F) == 5.0f && unitToMetric(PK_TEMP, 5.0f, UNIT_METRIC) == 5.0f);

    printf("Firmware configmigrate_net regressions passed.\n");
    return 0;
}
