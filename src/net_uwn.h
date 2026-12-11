#pragma once
// The network format "Universal Weather Node" (net_sensor.h): another node of this firmware publishes its whole state as JSON
// (<prefix>/data, /api/data, json_payload.cpp). Every number of it becomes a value of the network sensor. The names are our own:
//   * a station value of the other node (`temp`, `windSpeed`, `humidityPct`, `rain1h` ...) = its station key (`temp`, `wind`, `hum`,
//     `rain_1h` ...), the names of the station table (computed.h COMP_STATION) - so `g75.hum` reads like `station.hum`;
//     two exceptions keep the keys of 4.0.x: `rainSinceStart` = `rain` (the running total of a radio sensor's key), the cycle's
//     `rain` = `rain_cycle`;
//   * a wireless sensor of the other node (rfSensors[]) = `<its custom ID>_<fixed key>` (`garten_temp`, `garten_hum`; without a
//     custom ID its radio ID);
//   * any other number: the JSON path in snake case joined with `_` (`cpuTemp` = `cpu_temp`, `status.sendFailCount` =
//     `status_send_fail_count`, `i2c.voltageV` = `i2c_voltage_v`).
// The meaning of a value (quantity, kind) comes from these tables; the units of the other node are converted to metric when the
// value arrives (its own unit fields). Pure code, host-tested (test/firmware_netsensor.cpp).
#include <stddef.h>
#include <stdint.h>
#include "value_pool.h"

// The units the other node's document names (tempUnit, windUnit, rainUnit, rainRateUnit, pressureUnit, cloudBaseUnit, windRunUnit); nullptr = metric.
struct NetUwnUnits {
    const char *temp = nullptr, *wind = nullptr, *rain = nullptr, *rainRate = nullptr, *press = nullptr, *cloudBase = nullptr, *windRun = nullptr;
};

// The key of a number at the top level of the document (`humidityPct` -> `hum`); false = not a value (apiVersion, nextCycleInSec ...).
bool netUwnTopKey(const char* jsonName, char out[VP_KEY_LEN]);
// The key of a number of a wireless sensor entry of rfSensors[]: prefix = its custom ID or radio ID, leaf = the JSON name (`temp`,
// `humidityPct`, `rainToday` ...); false = not a value (slot, type, channel, ageSec).
bool netUwnSensorKey(const char* prefix, const char* leaf, char out[VP_KEY_LEN]);
// The key of a number nested in another object / array: segments in snake case joined with `_`. `path` uses '.' between segments.
bool netUwnPathKey(const char* path, char out[VP_KEY_LEN]);

// The meaning of a pool key of a "Universal Weather Node" slot: false = a plain number.
bool netUwnMeta(const char* key, uint8_t& quantity, uint8_t& kind);
// The value of `key` in metric, from the other node's unit. Rates of change (`temp_trend`, `ptend3h`) convert without the offset; the wind run (km / mi) becomes metres.
float netUwnToMetric(const char* key, float v, const NetUwnUnits& u);

// ---- TTN: the fields of the decoder's output (chirpstack/decoder.js) of a "The Things Network" slot ----
// A value of a TTN slot has the meaning the decoder's field names (net_sensor.cpp netTtnExtract): the key table below for the decoder's
// fields (unit by the status block of the uplink), the quantity the decoder gave for a custom field (the last uplink's, per slot).
constexpr int NET_TTN_META_SLOTS = 4;   // = NET_SLOTS (net_sensor.cpp checks)
constexpr int NET_TTN_CUSTOM = 8;       // custom fields
enum NetTtnUnit : uint8_t { NTU_NONE = 0, NTU_TEMP, NTU_PRESS, NTU_WIND, NTU_RAIN, NTU_RATE };
struct NetTtnField { const char* key; uint8_t quantity; uint8_t kind; uint8_t unit; };   // kind = ValueKind
const NetTtnField* netTtnField(const char* key);                           // nullptr = a plain number
float netTtnToMetric(uint8_t unit, float v, const char* statusUnit);      // statusUnit: the uplink's status.<netTtnUnitKey> text, nullptr = metric
const char* netTtnUnitKey(uint8_t unit);                                  // "temperature_unit" ... nullptr = none
bool netTtnKeyMeta(const char* key, uint8_t& quantity, uint8_t& kind);    // a decoder field's meaning
bool netTtnMeta(int slot, const char* key, uint8_t& quantity, uint8_t& kind);   // + the custom fields of the slot's last uplink
bool netTtnCustomStore(int slot, int idx, const char* key, uint8_t quantity);  // idx 0..NET_TTN_CUSTOM-1
void netTtnCustomClearFrom(int slot, int idx);
