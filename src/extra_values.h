#pragma once
// "Extra values": the values beyond the node's main ones (indoor temperature /
// humidity, soil temperature, extra humidity, leaf wetness, particulates, snow
// height, soil moisture) that any output may use (the weather networks). One central assignment in the
// settings (Values -> Value sources -> Extra values, Config::extraSrc[]): per
// slot Auto, a ★ sensor, or off. Host-tested (test/firmware_extravalues.cpp).
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "lsensors.h"   // lsIsInternalId()

enum ExtraSlot : uint8_t {
    EV_INDOOR = 0,                                // indoor temperature + humidity
    EV_SOIL1, EV_SOIL2, EV_SOIL3, EV_SOIL4,       // soil temperature 1..4
    EV_HUM1, EV_HUM2, EV_HUM3, EV_HUM4,           // extra humidity 1..4
    EV_LEAF1, EV_LEAF2,                           // leaf wetness 1..2
    EV_AIR,                                       // PM1, PM2.5, PM10
    EV_SNOW,                                      // snow height (LDS01 distance)
    EV_MOIST1, EV_MOIST2, EV_MOIST3, EV_MOIST4,   // soil moisture 1..4 (appended: keeps the keys xsrc0..12)
    EV_COUNT
};
// Stored values of Config::extraSrc[slot]: "auto", a ★ sensor's internal ID,
// "board" (indoor only: the node's own I2C air sensor), "ds1".."ds3" (indoor /
// soil: a DS18B20 probe, temperature only) or "" = off.
constexpr const char* EXTRA_AUTO  = "auto";
constexpr const char* EXTRA_BOARD = "board";
// extraResolve() result: the node's own I2C air sensor (indoor slot); -1 = nothing
constexpr int EXTRA_RES_BOARD = -2;
// "ds1".."ds3": a DS18B20 probe on the board (temperature slots: indoor, soil)
inline int extraProbe(const char* v)   // 0-based probe, -1 = not a probe value
{
    return v && v[0] == 'd' && v[1] == 's' && v[2] >= '1' && v[2] <= '3' && !v[3] ? v[2] - '1' : -1;
}
inline bool extraIsTempSlot(int slot) { return slot == EV_INDOOR || (slot >= EV_SOIL1 && slot <= EV_SOIL4); }

// The slots without Auto: the firmware cannot tell an indoor sensor (WH31,
// WH32) from an outdoor one, so these only take an explicit assignment.
inline bool extraHasAuto(int slot) { return slot != EV_INDOOR && !(slot >= EV_HUM1 && slot <= EV_HUM4); }
inline const char* extraSrcDefault(int slot) { return extraHasAuto(slot) ? EXTRA_AUTO : ""; }

inline bool extraSrcValid(int slot, const char* v)
{
    if (!v || !v[0]) return true;
    if (!strcmp(v, EXTRA_AUTO)) return extraHasAuto(slot);
    if (slot == EV_INDOOR && !strcmp(v, EXTRA_BOARD)) return true;
    if (extraProbe(v) >= 0) return extraIsTempSlot(slot);
    return lsIsInternalId(v);
}

// All values in metric units, as the sensors deliver them.
struct ExtraValues {
    bool hasIndoorTemp = false;  float indoorTempC = 0;
    bool hasIndoorHum = false;   float indoorHum = 0;
    bool hasSoil[4] = {};        float soilTempC[4] = {};
    bool hasHum[4] = {};         float hum[4] = {};
    bool hasLeaf[2] = {};        float leafPct[2] = {};      // WN35, 0-100 %
    bool hasPm1 = false, hasPm25 = false, hasPm10 = false;
    float pm1 = 0, pm25 = 0, pm10 = 0;                       // ug/m3
    bool hasSnow = false;        float snowCm = 0;           // needs Config::extraSnowZeroMm
    bool hasMoist[4] = {};       float moistPct[4] = {};     // WH51 / WH52, % as the sensor sends it - never converted
};

// gRfSensors[] index of the sensor the slot uses now (Auto resolved: only ★
// sensors, in ★ order, never a neighbour's), EXTRA_RES_BOARD for the board's
// I2C air sensor, -1 = none (off, not received, no match). Only the received
// ★ sensors can be matched by Auto. Safe from the upload task.
int extraResolve(int slot);

// Fills x from the resolved sensors. A value is only taken when the sensor has
// it and its last packet is at most SRC_RF_FRESH_MS old; a silent / removed
// sensor gives nothing (never another sensor's value). Snow height only with
// Config::extraSnowZeroMm > 0.
void extraCollect(ExtraValues& x);

// Snow depth in cm from a laser distance sensor (LDS01) looking down at the
// ground: (zeroMm - distanceMm) / 10, never below 0. false = zeroMm is 0 (the
// distance without snow is not set): nothing to send.
inline bool extraSnowDepthCm(unsigned zeroMm, unsigned distanceMm, float& cm)
{
    if (!zeroMm) return false;
    cm = distanceMm >= zeroMm ? 0.0f : (float)(zeroMm - distanceMm) / 10.0f;
    return true;
}

// The distance (mm) the snow slot's LDS01 reports now, false = none / not fresh
// (settings page hint for the snow-free distance).
bool extraSnowDistanceNow(unsigned& mm);
