#include "series_def.h"
#include "hash_util.h"
#include "lsensors.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

//                                 key        unit      step   dec agg      temp   board  HA device class
const SeriesFieldInfo SERIES_FIELDS[SF_COUNT] = {
    /* SF_TEMP     */ { "temp",     "\xC2\xB0" "C", 0.1f,  1, SA_MEAN, true,  false, "temperature" },
    /* SF_HUM      */ { "hum",      "%",        1.0f,  0, SA_MEAN, false, false, "humidity" },
    /* SF_MOIST    */ { "moist",    "%",        1.0f,  0, SA_MEAN, false, false, "moisture" },
    /* SF_LEAF     */ { "leaf",     "%",        1.0f,  0, SA_MEAN, false, false, nullptr },
    /* SF_STRIKES  */ { "strikes",  "",         1.0f,  0, SA_SUM,  false, false, nullptr },
    /* SF_DIST     */ { "dist",     "km",       1.0f,  0, SA_MIN,  false, false, "distance" },
    /* SF_PM25     */ { "pm25",     "\xC2\xB5g/m\xC2\xB3", 1.0f, 0, SA_MEAN, false, false, "pm25" },
    /* SF_PM10     */ { "pm10",     "\xC2\xB5g/m\xC2\xB3", 1.0f, 0, SA_MEAN, false, false, "pm10" },
    /* SF_CO2      */ { "co2",      "ppm",      1.0f,  0, SA_MEAN, false, false, "carbon_dioxide" },
    /* SF_EC       */ { "ec",       "\xC2\xB5S/cm", 1.0f, 0, SA_MEAN, false, false, "conductivity" },
    /* SF_PRESS    */ { "press",    "hPa",      0.1f,  1, SA_MEAN, false, false, "pressure" },
    /* SF_LUX      */ { "lux",      "lx",       10.0f, 0, SA_MEAN, false, false, "illuminance" },
    /* SF_UV       */ { "uv",       "",         0.1f,  1, SA_MEAN, false, false, nullptr },
    /* SF_BATT     */ { "batt",     "V",        0.01f, 2, SA_MEAN, false, false, "voltage" },
    /* SF_SUPERCAP */ { "supercap", "V",        0.01f, 2, SA_MEAN, false, false, "voltage" },
    /* SF_DS1      */ { "ds1",      "\xC2\xB0" "C", 0.1f,  1, SA_MEAN, true,  true,  "temperature" },
    /* SF_DS2      */ { "ds2",      "\xC2\xB0" "C", 0.1f,  1, SA_MEAN, true,  true,  "temperature" },
    /* SF_DS3      */ { "ds3",      "\xC2\xB0" "C", 0.1f,  1, SA_MEAN, true,  true,  "temperature" },
    /* SF_LDIST    */ { "distance", "mm",       1.0f,  0, SA_MEAN, false, false, "distance" },
    /* SF_SKY      */ { "sky",      "\xC2\xB0" "C", 0.1f,  1, SA_MEAN, true,  true,  "temperature" },
    /* SF_CLOUD    */ { "cloud",    "%",        1.0f,  0, SA_MEAN, false, true,  nullptr },
    /* SF_BCO2     */ { "co2b",     "ppm",      1.0f,  0, SA_MEAN, false, true,  "carbon_dioxide" },
    /* SF_VBUS     */ { "volt",     "V",        0.01f, 2, SA_MEAN, false, true,  "voltage" },
    /* SF_AMPS     */ { "amps",     "A",        0.001f, 3, SA_MEAN, false, true, "current" },
    /* SF_WATTS    */ { "watts",    "W",        0.1f,  1, SA_MEAN, false, true,  "power" },
    /* SF_AIN1     */ { "ain1",     "",         0.01f, 2, SA_MEAN, false, true,  nullptr },
    /* SF_AIN2     */ { "ain2",     "",         0.01f, 2, SA_MEAN, false, true,  nullptr },
    /* SF_AIN3     */ { "ain3",     "",         0.01f, 2, SA_MEAN, false, true,  nullptr },
    /* SF_AIN4     */ { "ain4",     "",         0.01f, 2, SA_MEAN, false, true,  nullptr },
    /* SF_BTEMP    */ { "btemp",    "\xC2\xB0" "C", 0.1f,  1, SA_MEAN, true,  true,  "temperature" },
    /* SF_BHUM     */ { "bhum",     "%",        1.0f,  0, SA_MEAN, false, true,  "humidity" },
    /* SF_BPRESS   */ { "bpress",   "hPa",      0.1f,  1, SA_MEAN, false, true,  "pressure" },
    // pool values: the scale of the quantity (value_pool.cpp VP_QUANTITIES, checked in test/firmware_seriesdef.cpp)
    /* SF_P_NUMBER */ { "~number",        "",         0.01f, 2, SA_MEAN, false, false, nullptr },
    /* SF_P_TEMPERATURE */ { "~temperature", "\xC2\xB0" "C", 0.1f, 1, SA_MEAN, true, false, "temperature" },
    /* SF_P_HUMIDITY */ { "~humidity",    "%",        0.1f,  1, SA_MEAN, false, false, "humidity" },
    /* SF_P_PRESSURE */ { "~pressure",    "hPa",      0.1f,  1, SA_MEAN, false, false, "pressure" },
    /* SF_P_VOLTAGE */ { "~voltage",      "V",        0.01f, 2, SA_MEAN, false, false, "voltage" },
    /* SF_P_CURRENT */ { "~current",      "A",        0.01f, 2, SA_MEAN, false, false, "current" },
    /* SF_P_POWER  */ { "~power",         "W",        0.1f,  1, SA_MEAN, false, false, "power" },
    /* SF_P_SOIL_MOISTURE */ { "~soil_moisture", "%", 0.1f,  1, SA_MEAN, false, false, "moisture" },
    /* SF_P_CO2    */ { "~co2",           "ppm",      1.0f,  0, SA_MEAN, false, false, "carbon_dioxide" },
    /* SF_P_PM     */ { "~pm",            "\xC2\xB5g/m\xC2\xB3", 0.1f, 1, SA_MEAN, false, false, "pm25" },
    /* SF_P_ILLUMINANCE */ { "~illuminance", "lx",    10.0f, 0, SA_MEAN, false, false, "illuminance" },
    /* SF_P_PERCENT */ { "~percent",      "%",        0.1f,  1, SA_MEAN, false, false, nullptr },
    /* SF_P_WIND_SPEED */ { "~wind_speed", "m/s",      0.1f,  1, SA_MEAN, false, false, "wind_speed" },
    /* SF_P_DISTANCE */ { "~distance",    "m",        1.0f,  0, SA_MEAN, false, false, "distance" },
    /* SF_P_ABS_HUMIDITY */ { "~absolute_humidity", "g/m\xC2\xB3", 0.01f, 1, SA_MEAN, false, false, nullptr },
    /* SF_P_VPD    */ { "~vpd",           "kPa",      0.01f, 2, SA_MEAN, false, false, "pressure" },
    /* SF_P_PRECIPITATION */ { "~precipitation", "mm",    0.1f,  1, SA_MEAN, false, false, "precipitation" },
    /* SF_P_PRECIPITATION_RATE */ { "~precipitation_rate", "mm/h", 0.1f, 1, SA_MEAN, false, false, "precipitation_intensity" },
    /* SF_P_UV_INDEX */ { "~uv_index",     "",         0.1f,  1, SA_MEAN, false, false, nullptr },
    /* SF_P_ENERGY */ { "~energy",         "kWh",      0.01f, 2, SA_MEAN, false, false, "energy" },
    /* SF_P_TEMP_DELTA */ { "~temp_delta", "\xC2\xB0" "C", 0.01f, 1, SA_MEAN, false, false, nullptr },   // a difference: no offset (isTemp would add one)
};

// weak default for builds / host tests without the config (the analog units live there)
__attribute__((weak)) const char* seriesAinUnit(int) { return ""; }

const char* seriesFieldUnit(uint8_t field)
{
    if (field >= SF_AIN1 && field <= SF_AIN4) return seriesAinUnit(field - SF_AIN1);
    return field < SF_COUNT ? SERIES_FIELDS[field].unit : "";
}

const char* const SERIES_AGG_KEYS[SA_COUNT] = { "mean", "sum", "min", "max" };

int seriesAggByKey(const char* key)
{
    for (int i = 0; key && i < SA_COUNT; i++)
        if (!strcmp(SERIES_AGG_KEYS[i], key)) return i;
    return -1;
}

uint8_t seriesAgg(const SeriesDef& d)
{
    if (d.field >= SF_COUNT) return SA_MEAN;
    return d.agg < SA_COUNT ? d.agg : SERIES_FIELDS[d.field].agg;
}

void seriesSetAgg(SeriesDef& d, uint8_t agg)
{
    d.agg = (agg >= SA_COUNT || (d.field < SF_COUNT && agg == SERIES_FIELDS[d.field].agg)) ? (uint8_t)SA_DEFAULT : agg;
}

int seriesFieldByKey(const char* key)
{
    for (int i = 0; key && i < SF_COUNT; i++)
        if (!strcmp(SERIES_FIELDS[i].key, key)) return i;
    return -1;
}

void seriesChoiceFormat(const SeriesDef& d, char* out, size_t len)
{
    if (!len) return;
    if (!d.used()) { out[0] = '\0'; return; }
    if (seriesIsPool(d.field)) snprintf(out, len, "%s:%d@%s", d.sensorInternalId, (int)d.field, d.valueKey);
    else snprintf(out, len, "%s:%d", SERIES_FIELDS[d.field].board ? "B" : d.sensorInternalId, (int)d.field);
}

bool seriesChoiceParse(const char* s, char src[8], int& field, char* valueKey)
{
    src[0] = '\0';
    field = -1;
    if (valueKey) valueKey[0] = '\0';
    const char* colon = s ? strchr(s, ':') : nullptr;
    if (!colon || colon == s || colon - s > 7) return false;
    char id[8];
    memcpy(id, s, (size_t)(colon - s));
    id[colon - s] = '\0';
    if (strcmp(id, "B") && !lsIsInternalId(id)) return false;
    char* end = nullptr;
    const long f = strtol(colon + 1, &end, 10);
    if (end == colon + 1 || f < 0 || f >= SF_COUNT) return false;
    char key[VP_KEY_LEN] = "";
    if (*end == '@') {   // a pool value: the field is its quantity's, the key follows
        if (!seriesIsPool((uint8_t)f) || !valueKey || strlen(end + 1) >= VP_KEY_LEN) return false;
        if (!vpMakeKey(end + 1, key) || strcmp(key, end + 1)) return false;
    } else if (*end || seriesIsPool((uint8_t)f)) return false;
    if (valueKey) memcpy(valueKey, key, VP_KEY_LEN);
    memcpy(src, id, sizeof(id));
    field = (int)f;
    return true;
}

void seriesCleanName(const char* in, char* out, size_t len)
{
    if (!len) return;
    const unsigned char* s = (const unsigned char*)(in ? in : "");
    while (*s == ' ') s++;
    size_t n = 0;
    for (; *s; s++) {
        if (*s < 0x20 || *s == 0x7F || *s == '|') continue;
        size_t need = *s < 0x80 ? 1 : (*s & 0xE0) == 0xC0 ? 2 : (*s & 0xF0) == 0xE0 ? 3 : (*s & 0xF8) == 0xF0 ? 4 : 1;
        if (need > 1) {
            size_t k = 1;
            while (k < need && (s[k] & 0xC0) == 0x80) k++;
            if (k < need) continue;
        }
        if (n + need > len - 1) break;
        memmove(out + n, s, need);   // in == out allowed
        n += need;
        s += need - 1;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = '\0';
}

size_t seriesPack(const SeriesDef defs[SERIES_MAX], char* out, size_t len)
{
    if (!len) return 0;
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < SERIES_MAX; i++) {
        const SeriesDef& d = defs[i];
        const bool own = d.used() && d.agg < SA_COUNT && d.agg != SERIES_FIELDS[d.field].agg;
        int w = d.used() ? snprintf(out + n, len - n, "%s%s|%s|%s%s%s%s%s", i ? "\n" : "", d.name, d.sensorInternalId[0] ? d.sensorInternalId : "B",
                                    SERIES_FIELDS[d.field].key, seriesIsPool(d.field) ? "@" : "", seriesIsPool(d.field) ? d.valueKey : "",
                                    own ? "|" : "", own ? SERIES_AGG_KEYS[d.agg] : "")
                         : snprintf(out + n, len - n, "%s", i ? "\n" : "");
        if (w < 0 || n + (size_t)w >= len) { out[n] = '\0'; return n; }
        n += (size_t)w;
    }
    return n;
}

void seriesUnpack(const char* s, SeriesDef defs[SERIES_MAX])
{
    for (int i = 0; i < SERIES_MAX; i++) defs[i] = SeriesDef();
    if (!s) return;
    const char* p = s;
    for (int i = 0; i < SERIES_MAX && p; i++) {
        const char* end = strchr(p, '\n');
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        char line[96];
        const size_t k = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
        memcpy(line, p, k);
        line[k] = '\0';
        char* a = strchr(line, '|');
        char* b = a ? strchr(a + 1, '|') : nullptr;
        if (a && b) {
            *a = '\0';
            *b = '\0';
            char* c = strchr(b + 1, '|');   // the aggregation, if not the default
            if (c) *c = '\0';
            char* at = strchr(b + 1, '@');   // a pool value: "~voltage@vbat"
            if (at) *at = '\0';
            const int f = seriesFieldByKey(b + 1);
            SeriesDef d;
            if (at && f >= 0 && !seriesIsPool((uint8_t)f)) { p = end ? end + 1 : nullptr; continue; }   // a key on a fixed field: damaged
            if (at && f >= 0 && seriesIsPool((uint8_t)f)) {
                char key[VP_KEY_LEN];
                if (strlen(at + 1) < VP_KEY_LEN && vpMakeKey(at + 1, key) && !strcmp(key, at + 1)) memcpy(d.valueKey, key, VP_KEY_LEN);
            }
            seriesCleanName(line, d.name, sizeof(d.name));
            if (lsIsInternalId(a + 1)) memcpy(d.sensorInternalId, a + 1, sizeof(d.sensorInternalId));   // anything else: a board probe (or an old radio ID: dropped by used())
            d.field = f < 0 ? (uint8_t)SF_COUNT : (uint8_t)f;
            const int g = c ? seriesAggByKey(c + 1) : -1;
            seriesSetAgg(d, g < 0 ? (uint8_t)SA_DEFAULT : (uint8_t)g);   // an unknown one: the default
            if (d.used()) defs[i] = d;
        }
        p = end ? end + 1 : nullptr;
    }
}

uint32_t seriesKey(const SeriesDef& d)
{
    // FNV-1a over name, ID and value
    uint32_t h = FNV1A_INIT;
    auto mix = [&h](const void* p, size_t n) { h = fnv1a(p, n, h); };
    mix(d.name, strlen(d.name));
    if (d.sensorInternalId[0]) mix(d.sensorInternalId, strlen(d.sensorInternalId));
    else { const uint32_t board = 0; mix(&board, sizeof(board)); }   // as before A5c: a board series keeps its history
    mix(&d.field, 1);
    if (seriesIsPool(d.field)) mix(d.valueKey, strlen(d.valueKey));
    if (d.field < SF_COUNT && d.agg < SA_COUNT && d.agg != SERIES_FIELDS[d.field].agg) mix(&d.agg, 1);   // the default: keys as before
    return h ? h : 1;
}

void seriesHaEntity(int slot, const SeriesDef& d, bool fahrenheit, SeriesHaEntity& out)
{
    const SeriesFieldInfo& fi = SERIES_FIELDS[d.field < SF_COUNT ? d.field : (uint8_t)SF_MOIST];
    snprintf(out.key, sizeof(out.key), "series_%d", slot + 1);
    snprintf(out.tmpl, sizeof(out.tmpl),
             "{{ (value_json.series | default([]) | selectattr('slot', 'eq', %d) | map(attribute='value') | first) | default(None) }}",
             slot + 1);
    out.unit = fi.isTemp ? (fahrenheit ? "\xC2\xB0" "F" : "\xC2\xB0" "C") : seriesFieldUnit(d.field);
    out.deviceClass = fi.haClass;
}

int16_t seriesEncode(uint8_t field, float v)
{
    if (field >= SF_COUNT || !isfinite(v)) return SERIES_GAP;
    const float x = roundf(v / SERIES_FIELDS[field].step);
    if (x > 32767.0f) return 32767;
    if (x < -32767.0f) return -32767;
    return (int16_t)x;
}

float seriesDecode(uint8_t field, int16_t raw)
{
    return field < SF_COUNT ? raw * SERIES_FIELDS[field].step : 0.0f;
}
