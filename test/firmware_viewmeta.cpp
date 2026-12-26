// The views selected for the free outputs (src/view_meta.cpp) and how the one walk of the outputs lists them (src/value_out.cpp).
#include "Arduino.h"
#include "board_table.h"
#include "value_meta.h"
#include "view_meta.h"
#include "value_out.h"
#include "globals.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

// the engine of the views is not part of this program: a number from the view's id; "nothing" has none
bool vwRead(uint32_t owner, const char* key, ViewId view, float& v, uint32_t& atMs)
{
    if (owner != 0xE1000001UL || !strcmp(key, "nothing")) return false;
    v = (float)view * 2.0f; atMs = 7;
    return true;
}
bool stReadNumber(const char*, float&) { return false; }

static uint32_t seq = 0;
static uint32_t rnd() { return 0x200001u + seq++ * 11; }

int main()
{
    lsTestTable() = LogicalSensorTable();
    btEnsure(lsTestTable(), rnd);
    const int ls = lsAdd(lsTestTable(), 0xE1000001UL, "Pflanze", rnd);
    assert(ls >= 0 && lsSetCustomId(lsTestTable(), ls, "pflanze1"));
    const char* net = lsTestTable().s[ls].internalId;
    vmTestTable() = ValueMetaTable();
    vwmReplace(ViewMetaTable());

    // ---- validity: the view must be offered by the value's kind; the station is not served yet ----
    assert(vwmValid(net, "soil_moisture", VW_AVG1H) && vwmValid(net, "soil_moisture", VW_AGE) && !vwmValid(net, "soil_moisture", VW_TODAY));
    assert(!vwmValid(net, "soil_moisture", VW_NONE) && !vwmValid(net, "Bad", VW_AVG1H) && !vwmValid("L000000x", "a", VW_AVG1H));
    // the station: a base row of a number type, a view of its kind; not a named view, not a text row, not a wrong kind
    assert(vwmValid(VM_STATION, "hum", VW_MAX24H) && vwmValid(VM_STATION, "rain", VW_MONTH) && vwmValid(VM_STATION, "sun", VW_MONTH));
    assert(!vwmValid(VM_STATION, "hum", VW_MONTH) && !vwmValid(VM_STATION, "rain.today", VW_AVG1H) && !vwmValid(VM_STATION, "nope", VW_AVG1H) && !vwmValid(VM_STATION, "dir_text", VW_AGE));
    assert(vwmSetBit(VM_STATION, "hum", VW_MAX24H, OB_MQTT, true) && vwmOutOn(VM_STATION, "hum", VW_MAX24H, OB_MQTT) && vwmCount() == 1);
    vwmPruneNode();   // the station is not a sensor of the table: its entries stay
    assert(vwmCount() == 1);
    assert(vwmSetBit(VM_STATION, "hum", VW_MAX24H, OB_MQTT, false) && vwmCount() == 0);
    assert(vmSetKind(vmTestTable(), net, "rain_x", VKIND_COUNTER));
    assert(vwmValid(net, "rain_x", VW_TODAY) && vwmValid(net, "rain_x", VW_LAST) && !vwmValid(net, "rain_x", VW_AVG10M));

    // ---- set / clear / default off ----
    const uint32_t g0 = vmGen();
    assert(!vwmOutOn(net, "soil_moisture", VW_AVG1H, OB_MQTT) && vwmCount() == 0);
    assert(vwmSetBit(net, "soil_moisture", VW_AVG1H, OB_MQTT, true) && vwmSetBit(net, "soil_moisture", VW_AVG1H, OB_HA, true) && vwmCount() == 1);
    assert(vmGen() != g0);   // the outputs that announce by selection follow
    assert(vwmOutOn(net, "soil_moisture", VW_AVG1H, OB_MQTT) && !vwmOutOn(net, "soil_moisture", VW_AVG1H, OB_INFLUX) && !vwmOutOn(net, "soil_moisture", VW_MAX24H, OB_MQTT));
    assert(vwmSetBit(net, "soil_moisture", VW_AVG1H, OB_MQTT, false) && vwmCount() == 1 && !vwmOutOn(net, "soil_moisture", VW_AVG1H, OB_MQTT));
    assert(vwmSetBit(net, "soil_moisture", VW_AVG1H, OB_HA, false) && vwmCount() == 0);   // no bit left: no entry
    assert(vwmSetBit(net, "soil_moisture", VW_AVG1H, OB_HA, false) && vwmCount() == 0);   // off on nothing: nothing to remember
    ViewMetaTable t;
    assert(!vwmSetBitIn(t, net, "soil_moisture", VW_NONE, OB_MQTT, true) && !vwmSetBitIn(t, net, "Bad", VW_AVG1H, OB_MQTT, true));
    assert(!vwmSetBitIn(t, net, "soil_moisture", VW_AVG1H, OB_COUNT, true));

    // ---- the table is full at VWM_MAX ----
    for (int i = 0; i < VWM_MAX; i++) { char k[8]; snprintf(k, sizeof k, "k%d", i); assert(vwmSetBitIn(t, net, k, VW_AVG1H, OB_MQTT, true)); }
    assert(!vwmSetBitIn(t, net, "one_more", VW_AVG1H, OB_MQTT, true) && t.n == VWM_MAX);
    assert(vwmSetBitIn(t, net, "k0", VW_AVG1H, OB_HA, true));   // an existing entry still changes

    // ---- reset an output: "Default mapping" ----
    t = ViewMetaTable();
    assert(vwmSetBitIn(t, net, "a", VW_AVG1H, OB_MQTT, true) && vwmSetBitIn(t, net, "a", VW_AVG1H, OB_HA, true) && vwmSetBitIn(t, net, "b", VW_MAX24H, OB_HA, true));
    assert(vwmResetOut(t, obMask(OB_HA)) == 2 && t.n == 1 && !strcmp(t.e[0].key, "a") && t.e[0].outMask == obMask(OB_MQTT));

    // ---- a value got another key: its views move along; a taken key keeps its own ----
    assert(vwmSetBitIn(t, net, "a", VW_TREND1H, OB_MQTT, true) && vwmSetBitIn(t, net, "c", VW_TREND1H, OB_MQTT, true));
    assert(vwmMove(t, net, "a", "c") && vwmFind(t, net, "c", VW_AVG1H) >= 0 && vwmFind(t, net, "c", VW_TREND1H) >= 0 && vwmFind(t, net, "a", VW_AVG1H) < 0);
    assert(t.n == 3);   // c.trend1h existed: the moved a.trend1h stays under a
    assert(vwmFind(t, net, "a", VW_TREND1H) >= 0);

    // ---- blob ----
    t = ViewMetaTable();
    assert(vwmSetBitIn(t, net, "soil_moisture", VW_AVG1H, OB_MQTT, true) && vwmSetBitIn(t, net, "soil_moisture", VW_AVG1H, OB_LOXONE, true) && vwmSetBitIn(t, net, "rain_x", VW_YEAR, OB_HA, true));
    uint8_t blob[VWM_BLOB_MAX];
    const size_t n = vwmPack(t, blob, sizeof blob);
    assert(n == 3 + VWM_REC_SIZE * 2 && VWM_REC_SIZE == 35 && vwmPack(t, blob, n - 1) == 0);
    ViewMetaTable u;
    assert(vwmUnpack(u, blob, n) && u.n == 2);
    assert(vwmFind(u, net, "soil_moisture", VW_AVG1H) == 0 && u.e[0].outMask == (obMask(OB_MQTT) | obMask(OB_LOXONE)) && vwmFind(u, net, "rain_x", VW_YEAR) == 1);
    uint8_t bad[VWM_BLOB_MAX];
    memcpy(bad, blob, n); bad[0] = 9;
    assert(!vwmUnpack(u, bad, n) && u.n == 0);                      // another layout: empty
    assert(!vwmUnpack(u, blob, n - 1) && u.n == 0);                 // cut off
    memcpy(bad, blob, n); bad[3 + LS_INTERNAL_ID_LEN + 1 + VP_KEY_LEN] = 99;   // an unknown view: the entry is dropped
    assert(vwmUnpack(u, bad, n) && u.n == 1 && !strcmp(u.e[0].key, "rain_x"));

    // ---- prune: the sensor is gone ----
    vwmReplace(t);
    vwmPruneNode();
    assert(vwmCount() == 2);
    lsRemove(lsTestTable(), lsFindByInternalId(lsTestTable(), net));
    const uint32_t g1 = vmGen();
    vwmPruneNode();
    assert(vwmCount() == 0 && vmGen() != g1);
    vwmPruneNode();
    assert(vmGen() == g1 + 1 || vmGen() == g1);   // nothing left to prune: no change counted (an unchanged table must not re-announce)

    // ---- the result's quantity (views.h result rule) ----
    assert(viewResultQuantity(VW_AVG1H, VQ_TEMPERATURE) == VQ_TEMPERATURE && viewResultQuantity(VW_RATE, VQ_PRECIPITATION) == VQ_PRECIPITATION_RATE);
    assert(viewResultQuantity(VW_RATE, VQ_NUMBER) == VQ_NUMBER && viewResultQuantity(VW_TREND3H, VQ_PRESSURE) == VQ_PRESSURE && viewResultQuantity(VW_TREND1H, VQ_TEMPERATURE) == VQ_TEMP_DELTA);
    assert(viewResultQuantity(VW_LAST, VQ_PRECIPITATION) == VQ_NUMBER && viewResultQuantity(VW_AGE, VQ_TEMPERATURE) == VQ_NUMBER);

    // ---- the walk: views come after the values, with their number, the result's quantity and the sensor's custom ID ----
    const int l2 = lsAdd(lsTestTable(), 0xE1000001UL, "Pflanze", rnd);
    assert(l2 >= 0 && lsSetCustomId(lsTestTable(), l2, "pflanze1"));
    net = lsTestTable().s[l2].internalId;
    vmTestTable() = ValueMetaTable();
    assert(vmSetQuantity(vmTestTable(), net, "temp_x", VQ_TEMPERATURE) && vmSetOutBit(vmTestTable(), net, "temp_x", OB_MQTT, true));
    t = ViewMetaTable();
    assert(vwmSetBitIn(t, net, "temp_x", VW_AVG1H, OB_MQTT, true) && vwmSetBitIn(t, net, "temp_x", VW_TREND1H, OB_MQTT, true) && vwmSetBitIn(t, net, "temp_x", VW_MAX24H, OB_HA, true));
    assert(vwmSetBitIn(t, net, "nothing", VW_AVG1H, OB_MQTT, true));
    vwmReplace(t);
    OutValue o[8]; int c = 0;
    outForEach(obMask(OB_MQTT), (uint8_t)OW_NO_NUMBER, [&](const OutValue& i) { if (c < 8) o[c++] = i; });
    assert(c == 4);   // the generic part: the value, then its views; the other output's view is not listed
    assert(o[0].view == VW_NONE && !strcmp(o[0].key, "temp_x"));
    assert(o[1].view == VW_AVG1H && !strcmp(o[1].sensor, "pflanze1") && o[1].has && o[1].v == (float)VW_AVG1H * 2.0f && o[1].quantity == VQ_TEMPERATURE && !o[1].station);
    assert(o[2].view == VW_TREND1H && o[2].quantity == VQ_TEMP_DELTA);      // a temperature difference (R-19 a): x 1.8 for F, no offset
    {   // what an output sends of it: 2 K -> 3.6 F with imperial units (was 2 next to degrees F), the unit label follows
        Config cm, ci; ci.unitSystem = 1;
        OutValue d = o[2]; d.v = 2.0f;
        assert(outShown(d, cm) == 2.0f && fabsf(outShown(d, ci) - 3.6f) < 1e-5f);
        assert(!strcmp(outUnitLabel(d.quantity, ci), "\xC2\xB0" "F") && !strcmp(outUnitLabel(d.quantity, cm), "\xC2\xB0" "C"));
    }
    assert(o[3].view == VW_AVG1H && !strcmp(o[3].key, "nothing") && !o[3].has);   // selected, no number: only with OW_NO_NUMBER
    c = 0;
    outForEach(obMask(OB_MQTT), (uint8_t)0, [&](const OutValue& i) { if (c < 8) o[c++] = i; });
    assert(c == 2 && o[0].view == VW_AVG1H && o[1].view == VW_TREND1H);
    c = 0;
    outForEach(OB_HA, [&](const OutItem& i) { if (c < 8) o[c++] = i; });   // the named walk (per-value topics) lists the views too
    assert(c == 1 && o[0].view == VW_MAX24H && o[0].has);
    c = 0;
    outForEach(OB_MQTT, [&](const OutItem& i) { if (c < 8) o[c++] = i; });
    assert(c == 2 && o[0].view == VW_AVG1H && o[1].view == VW_TREND1H);   // (the value has no number in the pool; the view without one is not listed)
    printf("viewmeta ok\n");
    return 0;
}
