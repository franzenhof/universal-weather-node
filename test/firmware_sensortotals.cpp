// Running totals of ★ sensors (src/sensor_totals.cpp): rain total and LDS01
// heater-on count as a console keeps them - start value, increases, battery
// change (re-bind), node restart (stored blob), the outputs of rfStoreValues().
#include "globals.h"
#include "ls_host.h"
#include "rf_sensors.h"
#include "rf_fsk17.h"
#include "sensor_totals.h"
#include "storage_layout.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

static uint32_t epochNowHost = 0;
bool sensorTotalsEpoch(uint32_t& t) { t = epochNowHost; return t != 0; }

static const uint32_t A = 0x40000AAA, B = 0x40000BBB, N = 0x40000CCC;

static void rain(RfSensorReading& r, float totalMm)
{
    RfValues v;
    v.ok = RF_VAL_RAIN; v.rainTotalMm = totalMm;
    unsigned long gap;
    hostNow += 16000;
    rfStoreValues(r, v, hostNow, gap);
}

int main()
{
    // ---- pure steps ----
    {
        SensorTotal c;
        stRain(c, A, 100.0f, 0.0f, true, 5.0f);          // the start: the sensor's counter
        assert(c.hasRain && near(c.rainMm, 100.0f));
        stRain(c, A, 100.3f, 0.3f, false, 5.0f);         // the filter's increase
        assert(near(c.rainMm, 100.3f));
        c.rainMm = 1234.5f;                              // a start value typed in
        stRain(c, A, 100.6f, 0.3f, false, 5.0f);
        assert(near(c.rainMm, 1234.8f));
        stRain(c, A, 103.6f, 0.0f, true, 5.0f);          // node restart: 3 mm while it was down
        assert(near(c.rainMm, 1237.8f));
        stRain(c, A, 120.0f, 0.0f, true, 5.0f);          // more than the cap: only the new baseline
        assert(near(c.rainMm, 1237.8f) && near(c.rainRawMm, 120.0f));
        stRain(c, B, 121.0f, 0.0f, true, 5.0f);          // another radio ID (battery change): baseline only
        assert(near(c.rainMm, 1237.8f));
        stRain(c, B, 121.5f, 0.5f, false, 5.0f);
        assert(near(c.rainMm, 1238.3f));
        assert(near(stRestartCapMm(-1.0f), 5.0f) && near(stRestartCapMm(60.0f), 120.0f));

        SensorTotal h;
        stHeat(h, A, 0x25);
        assert(h.hasHeat && h.heat == 0x25);
        h.heat = 773;                                    // the console's HoC
        stHeat(h, A, 0x26); assert(h.heat == 774);
        stHeat(h, A, 0x26); assert(h.heat == 774);
        h.heatRaw = 0xFF; stHeat(h, A, 0x01); assert(h.heat == 776);   // 8-bit wrap
        stHeat(h, A, 0x90); assert(h.heat == 776);                     // a jump > 50: not counted
        stHeat(h, B, 0x05); assert(h.heat == 776 && h.heatRaw == 0x05); // another sensor: baseline
        stHeat(h, B, 0x07); assert(h.heat == 778);
    }

    // ---- table, prune, blob round trip ----
    {
        hostSetMine("40000AAA, 40000BBB");
        SensorTotals s;
        SensorTotal* a = stGet(s, gLogicalSensors.s[0].internalId);
        SensorTotal* b = stGet(s, gLogicalSensors.s[1].internalId);
        assert(a && b && a != b && stFind(s, gLogicalSensors.s[0].internalId) == a);
        stRain(*a, A, 50.0f, 0.0f, true, 5.0f);
        stHeat(*b, B, 9);
        b->heat = 300;
        s.savedEpoch = 1795000000;
        uint8_t blob[ST_BLOB_MAX];
        const size_t n = stPack(s, blob, sizeof blob);
        assert(n == 6 + 2 * ST_RECORD_BYTES);
        blob[0] = STORED_SENSOR_TOTALS_VERSION;
        size_t len = 0;
        uint8_t scratch[ST_BLOB_MAX];
        const uint8_t* p = storedBlobLoad(SF_SENSOR_TOTALS, blob, n, STORED_SENSOR_TOTALS_VERSION, 0, scratch, sizeof scratch, &len);
        SensorTotals back;
        assert(p && stUnpack(p, len, back) && back.savedEpoch == 1795000000);
        const SensorTotal* a2 = stFind(back, gLogicalSensors.s[0].internalId);
        const SensorTotal* b2 = stFind(back, gLogicalSensors.s[1].internalId);
        assert(a2 && a2->hasRain && a2->rainRawKnown && near(a2->rainMm, 50.0f) && a2->radioId == A && !a2->hasHeat);
        assert(b2 && b2->hasHeat && b2->heat == 300 && b2->heatRaw == 9 && !b2->hasRain);
        assert(!stUnpack(p, len - 1, back));                      // a cut blob is refused
        lsRemove(gLogicalSensors, 0);                             // no longer ★: dropped
        assert(stPrune(s, gLogicalSensors) && !stFind(s, a2->internalId) && stFind(s, gLogicalSensors.s[0].internalId));
    }

    // ---- through rfStoreValues(): what the node reports ----
    {
        gSensorTotals = SensorTotals();
        hostSetMine("40000AAA");
        RfSensorReading r;
        r.used = true; r.id = A; r.proto = RF_PROTO_FINEOFFSET;
        rain(r, 10.0f);
        assert(near(rfRainTotalOut(r), 10.0f) && gSensorTotalsDirty);
        assert(sensorTotalsSetRain(gLogicalSensors.s[0].internalId, 500.0f));
        rain(r, 10.4f);
        assert(near(rfRainTotalOut(r), 500.4f) && near(r.rainTotalMm, 10.4f));   // the sensor's own counter stays
        // node restart: a new reading, the totals as stored
        RfSensorReading r2;
        r2.used = true; r2.id = A; r2.proto = RF_PROTO_FINEOFFSET;
        rain(r2, 11.4f);
        assert(near(rfRainTotalOut(r2), 501.4f));
        // battery change: the ★ entry re-bound to the new radio ID, its counter from 0
        assert(lsRebindRadioId(gLogicalSensors, 0, B));
        RfSensorReading r3;
        r3.used = true; r3.id = B; r3.proto = RF_PROTO_FINEOFFSET;
        rain(r3, 0.0f);
        rain(r3, 0.2f);
        assert(near(rfRainTotalOut(r3), 501.6f));
        // not ★: the sensor's own counter
        RfSensorReading o;
        o.used = true; o.id = N; o.proto = RF_PROTO_FINEOFFSET;
        rain(o, 7.0f);
        assert(near(rfRainTotalOut(o), 7.0f) && !stFind(gSensorTotals, "L000000"));

        // LDS01 heater count of a ★ sensor: the console's value goes on
        hostSetMine("40000CCC");
        RfSensorReading l;
        l.used = true; l.id = N;
        rfHeatCountStep(l, 0x25); sensorTotalsHeat(l);
        assert(l.heatCount == 0x25);
        assert(sensorTotalsSetHeat(gLogicalSensors.s[0].internalId, 773));
        rfHeatCountStep(l, 0x26); sensorTotalsHeat(l);
        assert(l.heatCount == 774);
        SensorTotal got;
        assert(sensorTotalsGet(gLogicalSensors.s[0].internalId, got) && got.heat == 774);
    }

    std::puts("sensortotals ok");
    return 0;
}
