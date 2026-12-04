// Computed sensors: device side (computed.h) - the settings in the PSRAM, the
// formula values, the cycle that writes the slots into the sensor table.
#include "computed.h"
#include "astro.h"
#include "globals.h"
#include "lsensors.h"
#include "net_sensor.h"
#include "ph_live.h"
#include "psram.h"
#include "rf_sensors.h"
#include "sources.h"
#include "time_sync.h"
#include <ctype.h>
#include <stdlib.h>
#include <math.h>
#include <memory>
#include <mutex>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace {
std::mutex    storeMutex;
CompSettings* store = nullptr;

// Created on first use (under the lock), in the PSRAM on the V4.
CompSettings& storeLocked()
{
    if (!store) {
        void* p = bigAlloc(sizeof(CompSettings));
        if (!p) abort();   // at boot: nothing sensible works without ~7 KB
        store = new (p) CompSettings();
    }
    return *store;
}

struct Ctx { int self; };

// The radio ID a sensor variable names (0 = none / a board sensor).
uint32_t radioOf(const char* n)
{
    // "rfE2000002_temp": the ID from the name - the sensor may not be in the table yet
    if (!strncmp(n, "rf", 2)) {
        size_t k = 0;
        while (k < 8 && isxdigit((unsigned char)n[2 + k])) k++;
        if (k == 8 && n[10] == '_') return (uint32_t)strtoul(n + 2, nullptr, 16);
    }
    const char* field = nullptr;
    const int i = rfIndexOfPlaceholder(n, &field);
    if (i >= 0) return gRfSensors[i].id;
    LsGuard g;
    const int ls = lsOfPlaceholder(gLogicalSensors, n, &field);
    return ls >= 0 ? gLogicalSensors.s[ls].radioId : 0;
}

// Sensor variables only (computed.h): board sensors, ★ sensors, computed
// sensors with a lower number; plus sunalt and hour.
bool lookup(const char* n, float& v, void* ctx)
{
    const int self = static_cast<Ctx*>(ctx)->self;
    if (!strcmp(n, "sunalt")) {
        double el; int64_t rise, set, now; int8_t polar;
        v = astroSunNow(el, rise, set, polar, now) ? (float)el : NAN;
        return true;
    }
    if (!strcmp(n, "hour")) {
        struct tm lt;
        v = localTimeNow(lt) ? lt.tm_hour + lt.tm_min / 60.0f + lt.tm_sec / 3600.0f : NAN;
        return true;
    }
    if (!phSensorValue(n, v)) return false;
    const int s = compSlotOfId(radioOf(n));
    return s < 0 || s < self;   // the same or a later computed sensor: no such name for this one (no loops)
}

float isday(float a, float b, void*)
{
    double el; int64_t rise, set, now; int8_t polar;
    if (!astroSunNow(el, rise, set, polar, now)) return NAN;
    if (polar) return polar > 0 ? 1.0f : 0.0f;
    if (!rise || !set) return NAN;
    return now >= rise + (int64_t)lroundf(a * 60.0f) && now < set + (int64_t)lroundf(b * 60.0f) ? 1.0f : 0.0f;
}

FormulaEnv envFor(Ctx& c)
{
    FormulaEnv e;
    e.lookup = lookup;
    e.isday = isday;
    e.ctx = &c;
    return e;
}

// RF_VAL_* of a value field
uint8_t rfBitOf(int f)
{
    switch (f) {
        case VF_TEMP:  return RF_VAL_TEMP;
        case VF_HUM:   return RF_VAL_HUM;
        case VF_PRESS: return RF_VAL_PRESS;
        case VF_WIND: case VF_GUST: case VF_DIR: return RF_VAL_WIND;
        case VF_RAIN:  return RF_VAL_RAIN;
        case VF_UV:    return RF_VAL_UV;
        case VF_LUX:   return RF_VAL_LIGHT;
        default:       return 0;
    }
}

// One slot's values into the table, like a network sensor's message
// (net_sensor.cpp netApply()); a formula without a value now makes that value
// stale at once (a value source then delivers nothing, not the last value).
void apply(int slot, const CompSlotCfg& c, const VsValues& vs, unsigned long now)
{
    const uint32_t id = compSensorId(slot);
    RfValues v;
    NetWindMemo memo;
    netToRfValues(NET_FMT_JSON, vs, memo, v);
    uint8_t wanted = 0;
    for (int f = 0; f < VF_COUNT; f++) if (c.f[f][0]) wanted |= rfBitOf(f);
    const uint8_t missing = wanted & ~v.ok;
    if (v.ok && rfIdAccepted(id)) {
        const int idx = rfSlotFor(id, now, SRC_RF_FRESH_MS, 0, rfStateOf(id) == RF_STATE_MINE);
        if (idx >= 0) {
            RfSensorReading& r = gRfSensors[idx];
            r.used      = true;
            r.id        = id;
            r.type      = 0;
            r.decoder   = 0;
            r.proto     = RF_PROTO_COMPUTED;
            r.rssi      = 0.0f;
            r.batteryOk = true;
            r.packets++;
            unsigned long rainGapMs;
            const float rainDelta = rfStoreValues(r, v, now, rainGapMs);
            srcRfPacket(idx, v.ok & RF_VAL_WIND, rainDelta, v.ok & RF_VAL_LIGHT, rainGapMs);
            r.staleMask |= missing;
            return;
        }
    }
    for (int i = 0; i < RF_MAX_SENSORS; i++)   // nothing to store: what is left goes stale now
        if (gRfSensors[i].used && gRfSensors[i].id == id) gRfSensors[i].staleMask |= wanted;
}
} // namespace

void compSettingsRead(CompSettings& out)
{
    std::lock_guard<std::mutex> g(storeMutex);
    out = storeLocked();
}

void compSettingsWrite(const CompSettings& in)
{
    std::lock_guard<std::mutex> g(storeMutex);
    storeLocked() = in;
}

void compSlotRead(int slot, CompSlotCfg& out)
{
    if (slot < 0 || slot >= COMP_SLOTS) { out = CompSlotCfg(); return; }
    std::lock_guard<std::mutex> g(storeMutex);
    out = storeLocked().slot[slot];
}

bool compOn()
{
    std::lock_guard<std::mutex> g(storeMutex);
    return compAnyOn(storeLocked());
}

void compCycle()
{
    std::unique_ptr<CompSlotCfg> c(new (std::nothrow) CompSlotCfg());   // 1.8 KB: not on the loop stack
    if (!c) return;
    for (int i = 0; i < COMP_SLOTS; i++) {   // in order: a later slot sees the earlier ones' new values
        compSlotRead(i, *c);
        if (!c->on) continue;
        Ctx ctx{ i };
        VsValues vs;
        uint8_t err[VF_COUNT];
        FormulaEnv env = envFor(ctx);
        env.unknownIsMissing = true;   // a sensor gone since the save (chip not found, ★ removed): no value, see default()
        compEvalSlot(*c, env, vs, err);
        apply(i, *c, vs, millis());
    }
}

FormulaResult compCheck(int slot, const char* formula)
{
    Ctx ctx{ slot };
    return formulaEval(formula, envFor(ctx));
}
