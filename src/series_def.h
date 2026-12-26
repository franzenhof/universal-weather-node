#pragma once
// Custom series ("eigene Messreihen", Settings -> Values): values that are
// not one of the main weather values - soil moisture, lightning, leaf
// wetness, PM2.5, CO2, a DS18B20 probe ... - get their own chart. Each has a
// free-text name and a source: a logical sensor (★, lsensors.h, by its
// internal ID) and one of its values, or a probe on the board (no ID). The
// aggregation into the history buckets (all three tiers and the downsampled
// points of /api/history alike) has a default per value - mean; lightning
// strikes = sum of the counter's increments per bucket; storm distance =
// minimum - and may be set per series: mean, minimum, maximum or sum.
//
// This part has no firmware dependencies (host-tested,
// test/firmware_seriesdef.cpp): the value table, the stored form (one NVS
// string) and the int16 scaling of the history rings. The values per cycle:
// series.cpp; the rings: history.cpp.
#include <stddef.h>
#include <stdint.h>
#include "value_pool.h"   // VP_KEY_LEN, VpQuantity: the pool series

constexpr int SERIES_MAX      = 32;   // slots (Heltec V4, rings and definitions in the PSRAM)
constexpr int SERIES_NAME_LEN = 24;   // bytes incl. terminator
constexpr int16_t SERIES_GAP  = INT16_MIN;   // "no value" in a ring entry

enum SeriesField : uint8_t {
    SF_TEMP = 0, SF_HUM, SF_MOIST, SF_LEAF, SF_STRIKES, SF_DIST, SF_PM25, SF_PM10, SF_CO2,
    SF_EC, SF_PRESS, SF_LUX, SF_UV, SF_BATT, SF_SUPERCAP,
    SF_DS1, SF_DS2, SF_DS3,   // board DS18B20 probes 1-3 (no sensorInternalId)
    SF_LDIST,                 // LDS01 laser distance (air gap / level), mm
    // board I2C values (sensors.h I2cExtra)
    SF_SKY, SF_CLOUD,         // MLX90614 sky temperature, cloud cover
    SF_BCO2,                  // SCD41 CO2
    SF_VBUS, SF_AMPS, SF_WATTS,   // INA226 / INA219
    SF_AIN1, SF_AIN2, SF_AIN3, SF_AIN4,   // ADS1115 inputs (unit: Config::ain, seriesFieldUnit())
    SF_BTEMP, SF_BHUM, SF_BPRESS,         // the board's air sensor (BME280 / SHT4x / BMP…: boardTempC, boardHumidity, boardPressAbs)
    // a value of the pool (value_pool.h) of a ★ network sensor: one entry per VpQuantity, in that order (scale, unit,
    // HA class come from the quantity), the value itself is SeriesDef::valueKey
    SF_P_NUMBER, SF_P_TEMPERATURE, SF_P_HUMIDITY, SF_P_PRESSURE, SF_P_VOLTAGE, SF_P_CURRENT, SF_P_POWER,
    SF_P_SOIL_MOISTURE, SF_P_CO2, SF_P_PM, SF_P_ILLUMINANCE, SF_P_PERCENT,
    SF_P_WIND_SPEED, SF_P_DISTANCE, SF_P_ABS_HUMIDITY, SF_P_VPD, SF_P_PRECIPITATION, SF_P_PRECIPITATION_RATE, SF_P_UV_INDEX, SF_P_ENERGY,
    SF_P_TEMP_DELTA,
    SF_COUNT
};
constexpr uint8_t SF_POOL_FIRST = SF_P_NUMBER;
static_assert(SF_COUNT - SF_POOL_FIRST == VQ_COUNT, "one series field per quantity");
inline bool seriesIsPool(uint8_t f) { return f >= SF_POOL_FIRST && f < SF_COUNT; }
inline uint8_t seriesPoolQuantity(uint8_t f) { return (uint8_t)(f - SF_POOL_FIRST); }
enum SeriesAgg : uint8_t { SA_MEAN = 0, SA_SUM, SA_MIN, SA_MAX, SA_COUNT, SA_DEFAULT = 0xFF };
extern const char* const SERIES_AGG_KEYS[SA_COUNT];   // stored form, API: "mean", "sum", "min", "max"
int seriesAggByKey(const char* key);                  // -1 = unknown

struct SeriesFieldInfo {
    const char* key;      // stored form, API ("moist", "strikes" ...)
    const char* unit;     // metric unit ("" = none); temperatures follow the device units in the API
    float       step;     // ring resolution: value / step as int16 (0.1 -> one decimal)
    uint8_t     decimals; // shown
    uint8_t     agg;      // SeriesAgg: the default (a series may override it)
    bool        isTemp;   // converted to °F with imperial units
    bool        board;    // a board probe, no wireless sensor
    const char* haClass;  // Home Assistant device_class (nullptr = none)
};
extern const SeriesFieldInfo SERIES_FIELDS[SF_COUNT];
// The unit of a value: SERIES_FIELDS[].unit, the configured one for an analog input.
const char* seriesFieldUnit(uint8_t field);

struct SeriesDef {
    char     name[SERIES_NAME_LEN] = "";
    char     sensorInternalId[8] = "";      // internal ID of the logical sensor ("L3F9A2C"); "" for a board probe
    char     valueKey[VP_KEY_LEN] = "";    // pool series (seriesIsPool(field)): the value's key in its sensor, "soil_moisture"
    uint8_t  field = SF_COUNT;   // SF_COUNT = slot unused
    uint8_t  agg = SA_DEFAULT;   // SeriesAgg; SA_DEFAULT = the value's own (SERIES_FIELDS[].agg)
    bool used() const
    {
        return field < SF_COUNT && name[0] && (sensorInternalId[0] ? !SERIES_FIELDS[field].board : SERIES_FIELDS[field].board) &&
               (seriesIsPool(field) ? valueKey[0] != '\0' : valueKey[0] == '\0');
    }
};

// The aggregation in effect (SA_MEAN for an unused slot).
uint8_t seriesAgg(const SeriesDef& d);
// Sets the aggregation; the value's default is stored as SA_DEFAULT (it then
// follows a change of the value).
void    seriesSetAgg(SeriesDef& d, uint8_t agg);

// Stored form: one line per slot "name|L3F9A2C|key" (a board probe: "name|B|key"; a pool value: key "~voltage@vbat" = the
// quantity's field and the value's key),
// plus "|max" etc. when the aggregation is not the value's default;
// '\n' between; empty slots as empty lines. Unknown keys / damaged lines give
// an unused slot; a wireless line of an older firmware (radio ID, before A5c)
// too - no conversion.
constexpr size_t SERIES_PACKED_MAX = SERIES_MAX * (SERIES_NAME_LEN + 56);   // the longest stored form + terminator
size_t seriesPack(const SeriesDef defs[SERIES_MAX], char* out, size_t len);
void   seriesUnpack(const char* s, SeriesDef defs[SERIES_MAX]);
// A form value as a name: no '|', no control characters, trimmed, cut to
// SERIES_NAME_LEN - 1 bytes without splitting a UTF-8 character.
void   seriesCleanName(const char* in, char* out, size_t len);
int    seriesFieldByKey(const char* key);   // -1 = unknown

// The settings page's one combined choice per slot, "<source>:<value>": source
// "B" (board) or a logical sensor's internal ID, value the SeriesField number
// ("B:15", "L3F9A2C:2"); "" = off. The older pair of form fields (source, value:
// "B" / ID and the number) is what a settings backup holds - both are accepted.
void seriesChoiceFormat(const SeriesDef& d, char* out, size_t len);   // "" for an unused slot
// A pool value is "L3F9A2C:<field>@<key>" ("L3F9A2C:36@vbat"): *valueKey (VP_KEY_LEN bytes) receives the key;
// without valueKey a choice with a key is refused.
bool seriesChoiceParse(const char* s, char src[8], int& field, char* valueKey = nullptr);   // false = off or not a valid choice

// Identity of a slot's data (name, source, value, an aggregation other than
// the default): its stored history only belongs to a definition with the
// same key (history_store.cpp).
uint32_t seriesKey(const SeriesDef& d);

// Home Assistant discovery of a defined slot (wifi_mqtt.cpp): object id /
// unique_id suffix "series_<slot>" (stable per slot), a value template that
// picks the slot out of the data topic's "series" array (json_payload.cpp;
// None while it is missing), unit (temperatures: °C / °F with fahrenheit) and
// device class.
struct SeriesHaEntity {
    char        key[20];
    char        tmpl[160];
    const char* unit;          // "" = none
    const char* deviceClass;   // nullptr = none
};
void seriesHaEntity(int slot, const SeriesDef& d, bool fahrenheit, SeriesHaEntity& out);

// value <-> ring entry
int16_t seriesEncode(uint8_t field, float v);
float   seriesDecode(uint8_t field, int16_t raw);   // raw != SERIES_GAP
