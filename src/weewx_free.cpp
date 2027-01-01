#include "weewx_free.h"
#include "weewx_rec.h"
#include "value_meta.h"
#include "value_pool.h"
#include <cstring>
#include <strings.h>

const char* const WX_FREE_RULE_KEYS[WFR_COUNT] = { "auto", "mean", "max", "min", "vector", "sum" };

int wxFreeRuleByKey(const char* key)
{
    for (int i = 0; key && i < WFR_COUNT; i++) if (!strcmp(key, WX_FREE_RULE_KEYS[i])) return i;
    return -1;
}

uint8_t wxFreeRecRule(uint8_t freeRule, uint8_t valueKind)
{
    switch (freeRule) {
        case WFR_MEAN:   return WXR_MEAN;
        case WFR_MAX:    return WXR_MAX;
        case WFR_MIN:    return WXR_MIN;
        case WFR_VECTOR: return WXR_VECTOR;
        case WFR_SUM:    return WXR_COUNTER_SUM;
        default:         break;
    }
    if (valueKind == VKIND_DIRECTION) return WXR_VECTOR;
    if (valueKind == VKIND_COUNTER) return WXR_COUNTER_SUM;
    return WXR_MEAN;
}

namespace {
bool nameSyntaxOk(const char* n)
{
    const size_t len = strlen(n);
    if (!len || len >= WX_FREE_NAME_LEN) return false;
    if (!((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= 'a' && n[0] <= 'z') || n[0] == '_')) return false;
    for (size_t i = 1; i < len; i++) {
        const char c = n[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}
// The keys of a record besides the columns (weewx_live.cpp wxRecordJson) and WeeWX's own record key.
bool reserved(const char* n) { return !strcasecmp(n, "dateTime") || !strcasecmp(n, "usUnits") || !strcasecmp(n, "interval"); }
}   // namespace

WxFreeNameCheck wxFreeNameCheck(const WxFreeTable& t, int row, bool (*isFixed)(const char* name))
{
    if (row < 0 || row >= WX_FREE_ROWS) return WFN_SYNTAX;
    const char* n = t.r[row].name;
    if (!n[0]) return WFN_OK;
    if (!nameSyntaxOk(n)) return WFN_SYNTAX;
    if (reserved(n)) return WFN_RESERVED;
    if (isFixed && isFixed(n)) return WFN_FIXED;
    for (int i = 0; i < WX_FREE_ROWS; i++)   // SQLite column names are case-insensitive
        if (i != row && !strcasecmp(t.r[i].name, n)) return WFN_DUPLICATE;
    return WFN_OK;
}

const char* wxFreeUnit(uint8_t q, uint8_t valueKind)
{
    if (valueKind == VKIND_DIRECTION) return "degree_compass";
    switch (q) {
        case VQ_TEMPERATURE:        return "degree_C";
        case VQ_HUMIDITY:
        case VQ_SOIL_MOISTURE:
        case VQ_PERCENT:            return "percent";
        case VQ_PRESSURE:           return "mbar";
        case VQ_VOLTAGE:            return "volt";
        case VQ_CURRENT:            return "amp";
        case VQ_POWER:              return "watt";
        case VQ_CO2:                return "ppm";
        case VQ_PM:                 return "microgram_per_meter_cubed";
        case VQ_ILLUMINANCE:        return "lux";
        case VQ_WIND_SPEED:         return "meter_per_second";
        case VQ_DISTANCE:           return "meter";
        case VQ_PRECIPITATION:      return "mm";
        case VQ_PRECIPITATION_RATE: return "mm_per_hour";
        case VQ_UV_INDEX:           return "uv_index";
        default:                    return "";   // number, g/m3, kPa (WeeWX's pressure group is mbar), kWh (watt_hour), a difference
    }
}

uint8_t wxFreeDecimals(uint8_t q) { return q < VQ_COUNT ? VP_QUANTITIES[q].decimals : 2; }

bool wxFreeEmpty(const WxFreeTable& t)
{
    for (const WxFreeRow& r : t.r) if (r.name[0] || r.rule != WFR_AUTO || r.since) return false;
    return true;
}

size_t wxFreePack(const WxFreeTable& t, uint8_t* out, size_t len)
{
    int rows = 0;
    for (int i = 0; i < WX_FREE_ROWS; i++)
        if (t.r[i].name[0] || t.r[i].rule != WFR_AUTO || t.r[i].since) rows = i + 1;
    if (!out || len < 2) return 0;
    out[0] = 1;
    out[1] = (uint8_t)rows;
    size_t p = 2;
    for (int i = 0; i < rows; i++) {
        const WxFreeRow& r = t.r[i];
        const size_t nl = strnlen(r.name, WX_FREE_NAME_LEN - 1);
        if (p + 1 + nl + 1 + 4 > len) return 0;
        out[p++] = (uint8_t)nl;
        memcpy(out + p, r.name, nl); p += nl;
        out[p++] = r.rule;
        for (int b = 0; b < 4; b++) out[p++] = (uint8_t)(r.since >> (8 * b));
    }
    return p;
}

bool wxFreeUnpack(WxFreeTable& t, const uint8_t* in, size_t len)
{
    t = WxFreeTable();
    if (!in || len < 2 || in[0] != 1 || in[1] > WX_FREE_ROWS) return false;
    const int rows = in[1];
    size_t p = 2;
    for (int i = 0; i < rows; i++) {
        if (p + 1 > len) { t = WxFreeTable(); return false; }
        const size_t nl = in[p++];
        if (nl >= WX_FREE_NAME_LEN || p + nl + 1 + 4 > len) { t = WxFreeTable(); return false; }
        WxFreeRow r;
        memcpy(r.name, in + p, nl); r.name[nl] = '\0'; p += nl;
        r.rule = in[p++];
        for (int b = 0; b < 4; b++) r.since |= (uint32_t)in[p++] << (8 * b);
        if ((r.name[0] && (!nameSyntaxOk(r.name) || reserved(r.name))) || r.rule >= WFR_COUNT) continue;   // a bad row stays empty
        t.r[i] = r;
    }
    return true;
}
