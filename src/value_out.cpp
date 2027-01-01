#include "value_out.h"
#include "value_read.h"
#include "board_table.h"
#include "computed.h"
#include "config.h"
#include "globals.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "rf_names.h"
#include "station_table.h"
#include "view_state.h"
#include <memory>
#include <stdio.h>
#include <string.h>

// ph_live.cpp: a station row's number now; this weak default (host builds without it) = none
__attribute__((weak)) bool stReadNumber(const char*, float&) { return false; }
// view_state.cpp: the value of a view; this weak default (host builds without it) = none
__attribute__((weak)) bool vwRead(uint32_t, const char*, ViewId, float&, uint32_t&) { return false; }

namespace {
// The generic part: the value table in its order (station rows and sensors as they are in the table), the values an entry decided
// ON for one of `bits` that the output has no fixed name for. The table is read under its lock, the pool only for the number.
void walkGeneric(uint16_t bits, uint8_t walk, OutItemFn fn, void* ctx)
{
    vmWithTable([&](const ValueMetaTable& vm) {
    for (int i = 0; i < vm.n; i++) {
        const ValueMeta& m = vm.e[i];
        if (!(m.outSet & m.outMask & bits)) continue;
        // a value the output writes under a fixed name (the named part: today's field / entity / line) is not repeated here
        uint16_t generic = 0;
        for (int b = 0; b < OB_COUNT; b++)
            if (((bits & m.outSet & m.outMask) >> b & 1) && !vmDefaultOut(m.internalId, m.key, (OutBit)b)) generic |= (uint16_t)(1u << b);
        if (!generic) continue;
        OutValue o;
        memcpy(o.internalId, m.internalId, sizeof(o.internalId));
        memcpy(o.key, m.key, sizeof(o.key));
        o.quantity = m.quantity; o.has = false; o.v = 0.0f; o.ageMs = 0; o.view = VW_NONE;
        if (!strcmp(m.internalId, VM_STATION)) {   // a station row: from the station table (numbers and flags; texts and epochs are not numbers)
            const CompStationValue* sv = compStationFind(m.key);
            if (!sv || sv->type == STY_TEXT || sv->type == STY_TIME || stBaseOnlyKey(m.key)) continue;   // sun, wind_run: only their views (GitHub #32)
            snprintf(o.sensor, sizeof(o.sensor), "%s", COMP_STATION_NAME);
            o.station = true;
            o.has = stReadNumber(m.key, o.v);
            if (!o.has) o.v = 0.0f;
        } else {
            LogicalSensor ls;
            if (!lsGetByInternalId(m.internalId, ls) || !ls.sourceId) continue;   // the sensor is gone: not sent (vmPrune() drops the entry at the next save)
            snprintf(o.sensor, sizeof(o.sensor), "%s", ls.customId);
            o.station = false;
            float v; uint32_t age;
            if (vrdRead(ls.sourceId, m.key, v, age)) { o.has = true; o.v = v; o.ageMs = age; }   // fixed key of a table sensor: the entry; else the pool
        }
        if (o.has || (walk & OW_NO_NUMBER)) fn(o, ctx);
    }
    });
}

// The selected views of the outputs in `bits` (one entry at a time under the lock: the read of a view takes other locks).
void walkViews(uint16_t bits, uint8_t walk, OutItemFn fn, void* ctx)
{
    for (int i = 0;; i++) {
        ViewMeta m;
        if (!vwmAt(i, m)) break;
        if (!(m.outMask & bits)) continue;
        const bool station = !strcmp(m.internalId, VM_STATION);
        LogicalSensor ls;
        if (!station && (!lsGetByInternalId(m.internalId, ls) || !ls.sourceId)) continue;   // the sensor is gone (vwmPrune() drops the entry at the next save)
        OutValue o;
        memcpy(o.internalId, m.internalId, sizeof(o.internalId));
        memcpy(o.key, m.key, sizeof(o.key));
        snprintf(o.sensor, sizeof(o.sensor), "%s", station ? COMP_STATION_NAME : ls.customId);
        o.view = m.view; o.station = station; o.ageMs = 0;
        o.quantity = viewResultQuantity((ViewId)m.view, vmQuantity(m.internalId, m.key));
        uint32_t at;
        o.has = vwRead(station ? VW_STATION_OWNER : ls.sourceId, m.key, (ViewId)m.view, o.v, at);
        if (!o.has) o.v = 0.0f;
        else o.ageMs = (uint32_t)millis() - at;
        if (o.has || (walk & OW_NO_NUMBER)) fn(o, ctx);
    }
}
}  // namespace

bool outRxAllows(uint16_t bits, bool mine) { return mine || (gCfg.outRxMask & bits) != 0; }

void outForEachImpl(uint16_t bits, uint8_t walk, OutItemFn fn, void* ctx)
{
    if (!(walk & OW_NAMED)) { walkGeneric(bits, walk, fn, ctx); walkViews(bits, walk, fn, ctx); return; }
    OutBit b = OB_MQTT;
    for (int k = 0; k < OB_COUNT; k++) if (bits >> k & 1) { b = (OutBit)k; break; }
    OutItem it;
    it.has = true; it.ageMs = 0; it.view = VW_NONE;
    for (int i = 0; i < SK_COUNT; i++) {
        const CompStationValue& row = COMP_STATION[i];
        if (row.type == STY_TEXT || row.type == STY_TIME || !vmOutOn(VM_STATION, row.key, b)) continue;
        if (!stReadNumber(row.key, it.v)) continue;
        snprintf(it.internalId, sizeof it.internalId, "%s", VM_STATION);
        snprintf(it.sensor, sizeof it.sensor, "%s", COMP_STATION_NAME);
        snprintf(it.key, sizeof it.key, "%s", stLegacyKey(i));   // the topic / line key stays (views as labels: step 4e/5)
        it.quantity = vmQuantity(VM_STATION, row.key); it.station = true;
        fn(it, ctx);
    }
    struct KeyBuf { char k[VP_PER_OWNER][VP_KEY_LEN]; };
    std::unique_ptr<KeyBuf> keys(new (std::nothrow) KeyBuf());   // 768 B: not on a task stack
    if (!keys) return;
    lsForEach(LSK_ALL, [&](int, const LogicalSensor& e) {
        if (!e.sourceId) return;
        const int n = vrdKeys(e.sourceId, keys->k, VP_PER_OWNER);
        for (int k = 0; k < n; k++) {
            float v; uint32_t age;
            if (!vmOutOn(e.internalId, keys->k[k], b) || !vrdRead(e.sourceId, keys->k[k], v, age)) continue;
            snprintf(it.internalId, sizeof it.internalId, "%s", e.internalId);
            snprintf(it.sensor, sizeof it.sensor, "%s", e.customId);
            snprintf(it.key, sizeof it.key, "%s", keys->k[k]);
            it.quantity = vmQuantity(e.internalId, keys->k[k]); it.station = false; it.v = v;
            fn(it, ctx);
        }
    });
    walkViews(obMask(b), 0, fn, ctx);
    if (!((gCfg.outRxMask >> b) & 1) || !rfTableOn()) return;
    rfForEach([&](int, const RfSensorReading& r) {
        if (rfLabelOf(r.id).mine() || !rfSensorFresh(r)) return;
        const RfLabel l = rfLabelOf(r.id);
        for (int k = 0; k < VK_COUNT; k++) {
            const RfKey& rk = RF_KEYS[k];
            float v;
            uint32_t age;
            // only a fresh value, as for a ★ sensor above: a key the sensor stopped sending (a 6-in-1 whose second message is no
            // longer heard) is not repeated with its last number while the sensor's other values still arrive
            if (!mdOutDefault(b, OCL_RADIO, rk.key) || !vrdRead(r.id, rk.key, v, age)) continue;
            it.internalId[0] = '\0';
            snprintf(it.sensor, sizeof it.sensor, "%s", l.customId);
            snprintf(it.key, sizeof it.key, "%s", rk.key);
            it.quantity = rk.quantity; it.station = false; it.v = v;
            fn(it, ctx);
        }
    });
}
