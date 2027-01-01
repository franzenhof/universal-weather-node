// The one table of the radio fixed keys (value_read.h RfKey) and what hangs on it: lookup by key, the quantity / history
// kind / wrap of a key, the placeholder field order. The values themselves are in the value pool (rf_sensors_data.cpp
// publishFixed()); nothing here reads a radio table entry.
#include "value_read.h"
#include "rf_sensors.h"
#include "value_meta.h"
#include <Arduino.h>
#include <string.h>

// The one table of the radio keys (value_read.h RfKey). Row order = VrdKey (static_assert below).
const RfKey RF_KEYS[VK_COUNT] = {
    //  key  quantity  history kind  decimals  wrap
    { "temp", VQ_TEMPERATURE, VKIND_MEASUREMENT, -1, 0 },
    { "hum", VQ_HUMIDITY, VKIND_MEASUREMENT, -1, 0 },
    { "press", VQ_PRESSURE, VKIND_MEASUREMENT, -1, 0 },
    { "wind", VQ_WIND_SPEED, VKIND_WIND_SPEED, -1, 0 },
    { "gust", VQ_WIND_SPEED, VKIND_WIND_SPEED, -1, 0 },
    { "dir", VQ_NUMBER, VKIND_DIRECTION, -1, 0 },
    { "rain", VQ_PRECIPITATION, VKIND_COUNTER, -1, 0 },
    { "uv", VQ_UV_INDEX, VKIND_MEASUREMENT, 1, 0 },
    { "lux", VQ_ILLUMINANCE, VKIND_MEASUREMENT, -1, 0 },
    { "moist", VQ_SOIL_MOISTURE, VKIND_MEASUREMENT, -1, 0 },
    { "leaf", VQ_NUMBER, VKIND_MEASUREMENT, -1, 0 },
    { "pm1", VQ_PM, VKIND_MEASUREMENT, 1, 0 },
    { "pm25", VQ_PM, VKIND_MEASUREMENT, 1, 0 },
    { "pm10", VQ_PM, VKIND_MEASUREMENT, 1, 0 },
    { "co2", VQ_CO2, VKIND_MEASUREMENT, 0, 0 },
    { "dist", VQ_NUMBER, VKIND_MEASUREMENT, 0, 0 },
    { "strikes", VQ_NUMBER, VKIND_COUNTER, -1, 256 },
    { "lightning_km", VQ_NUMBER, VKIND_MEASUREMENT, -1, 0 },
    { "ec", VQ_NUMBER, VKIND_MEASUREMENT, -1, 0 },
    { "battv", VQ_VOLTAGE, VKIND_MEASUREMENT, -1, 0 },
    { "supercap", VQ_VOLTAGE, VKIND_MEASUREMENT, -1, 0 },
    { "solar", VQ_NUMBER, VKIND_MEASUREMENT, 0, 0 },   // solar radiation W/m2 (Davis)
    { "pm4", VQ_PM, VKIND_MEASUREMENT, 1, 0 },
    { "leak", VQ_NUMBER, VKIND_MEASUREMENT, 0, 0 },   // 1 = water detected, 0 = dry
};
static_assert(sizeof(RF_KEYS) / sizeof(RF_KEYS[0]) == VK_COUNT, "RF_KEYS has one row per VrdKey");

const RfKey* rfKey(const char* key)
{
    if (!key) return nullptr;
    for (int i = 0; i < VK_COUNT; i++) if (!strcmp(key, RF_KEYS[i].key)) return &RF_KEYS[i];
    return nullptr;
}
bool vrdIsFixedKey(const char* key) { return rfKey(key) != nullptr; }
uint8_t vrdFixedQuantity(const char* key) { const RfKey* k = rfKey(key); return k ? k->quantity : (uint8_t)VQ_NUMBER; }
uint8_t vrdFixedKind(const char* key) { const RfKey* k = rfKey(key); return k ? k->kind : (uint8_t)VKIND_MEASUREMENT; }
uint32_t vrdFixedWrap(const char* key) { const RfKey* k = rfKey(key); return k ? k->wrap : 0u; }

const char* phRfField(int i)
{
    if (i < 0 || i >= PH_RF_FIELD_COUNT) return "";
    return i < VK_LUX + 1 ? RF_KEYS[i].key : i == VK_LUX + 1 ? "batt" : RF_KEYS[i - 1].key;
}
