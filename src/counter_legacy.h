#pragma once
// The record format of the old running totals ("lstotal"/"v1", 4.0.2 .. ivo step 4e/2): one record per ★ sensor with its rain
// total and LDS01 heater-on count. The counter store (counter_store.h) replaced the table; this codec stays to convert the key
// once at the first start of the new firmware (then the key is removed) and as the layout of the backup file's totals
// (history_backup.h HB_TOTALS). Pure, host-tested (test/firmware_counterstore.cpp).
#include <stddef.h>
#include <stdint.h>
#include "lsensors.h"

struct SensorTotal {
    char     internalId[LS_INTERNAL_ID_LEN + 1] = "";   // "" = free entry
    uint32_t radioId      = 0;       // the sensor the raw counters below are from
    bool     hasRain      = false;   // rainMm valid
    bool     rainRawKnown = false;   // rainRawMm valid (a packet seen)
    bool     hasHeat      = false;
    bool     heatRawKnown = false;
    float    rainMm       = 0.0f;    // the running total
    float    rainRawMm    = 0.0f;    // the sensor's own counter in its last packet
    uint32_t heat         = 0;
    uint8_t  heatRaw      = 0;
};

struct SensorTotals {
    SensorTotal t[LS_MINE_MAX];
    uint32_t savedEpoch = 0;   // unix s of the last save, 0 = unknown
};

// NVS blob: [version][count][saved epoch u32][count x 26-byte records]
constexpr size_t ST_RECORD_BYTES = 26;
constexpr size_t ST_BLOB_MAX = 6 + LS_MINE_MAX * ST_RECORD_BYTES;
size_t stPack(const SensorTotals& s, uint8_t* out, size_t len);   // byte 0 (the version) is left 0: the caller writes it
bool   stUnpack(const uint8_t* payload, size_t len, SensorTotals& s);   // payload = after the version byte
const SensorTotal* stFind(const SensorTotals& s, const char* internalId);
SensorTotal*       stGet(SensorTotals& s, const char* internalId);   // creates; nullptr = full
