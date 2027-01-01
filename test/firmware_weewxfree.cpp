// The free WeeWX columns (src/weewx_free.cpp, TODO 107): the rule of a row (by hand / Auto by the value's kind), the name check,
// the units sent to WeeWX, the NVS blob.
#include "weewx_free.h"
#include "weewx_rec.h"
#include "value_meta.h"
#include "value_pool.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <strings.h>

static bool fixedCols(const char* n) { return !strcasecmp(n, "outTemp") || !strcasecmp(n, "rain"); }

int main()
{
    // ---- rules: by hand wins, Auto by the kind ----
    assert(wxFreeRecRule(WFR_AUTO, VKIND_MEASUREMENT) == WXR_MEAN);
    assert(wxFreeRecRule(WFR_AUTO, VKIND_DIRECTION) == WXR_VECTOR);
    assert(wxFreeRecRule(WFR_AUTO, VKIND_COUNTER) == WXR_COUNTER_SUM);
    assert(wxFreeRecRule(WFR_AUTO, VKIND_WIND_SPEED) == WXR_MEAN);
    assert(wxFreeRecRule(WFR_MAX, VKIND_COUNTER) == WXR_MAX);      // a counter's highest reading, by hand
    assert(wxFreeRecRule(WFR_MIN, VKIND_MEASUREMENT) == WXR_MIN);
    assert(wxFreeRecRule(WFR_SUM, VKIND_MEASUREMENT) == WXR_COUNTER_SUM);
    assert(wxFreeRecRule(WFR_VECTOR, VKIND_MEASUREMENT) == WXR_VECTOR);
    assert(wxFreeRecRule(WFR_MEAN, VKIND_DIRECTION) == WXR_MEAN);
    for (int i = 0; i < WFR_COUNT; i++) assert(wxFreeRuleByKey(WX_FREE_RULE_KEYS[i]) == i);
    assert(wxFreeRuleByKey("last") == -1 && wxFreeRuleByKey(nullptr) == -1);

    // ---- names ----
    WxFreeTable t;
    auto check = [&](const char* n) { strcpy(t.r[3].name, n); return wxFreeNameCheck(t, 3, fixedCols); };
    assert(check("") == WFN_OK);                                  // unused row
    assert(check("co2") == WFN_OK && check("pm10_0") == WFN_OK && check("extraTemp4") == WFN_OK && check("_x") == WFN_OK);
    assert(check("4co2") == WFN_SYNTAX && check("co 2") == WFN_SYNTAX && check("co-2") == WFN_SYNTAX && check("co2;") == WFN_SYNTAX);
    assert(check("\xC3\xA4rger") == WFN_SYNTAX);                  // no UTF-8 letters
    assert(check("a234567890123456789012345678901") == WFN_OK);   // 31 characters
    assert(check("dateTime") == WFN_RESERVED && check("USUNITS") == WFN_RESERVED && check("interval") == WFN_RESERVED);
    assert(check("outTemp") == WFN_FIXED && check("RAIN") == WFN_FIXED);   // case-insensitive, as SQLite
    strcpy(t.r[7].name, "Co2");
    assert(check("co2") == WFN_DUPLICATE);
    assert(wxFreeNameCheck(t, 7, fixedCols) == WFN_DUPLICATE);    // both rows are named
    assert(wxFreeNameCheck(t, 7, nullptr) == WFN_DUPLICATE);
    t.r[7].name[0] = '\0';
    assert(check("co2") == WFN_OK);

    // ---- units: only the METRICWX unit of a WeeWX group ----
    assert(!strcmp(wxFreeUnit(VQ_TEMPERATURE, VKIND_MEASUREMENT), "degree_C"));
    assert(!strcmp(wxFreeUnit(VQ_PRESSURE, VKIND_MEASUREMENT), "mbar"));
    assert(!strcmp(wxFreeUnit(VQ_CO2, VKIND_MEASUREMENT), "ppm"));
    assert(!strcmp(wxFreeUnit(VQ_PM, VKIND_MEASUREMENT), "microgram_per_meter_cubed"));
    assert(!strcmp(wxFreeUnit(VQ_ILLUMINANCE, VKIND_MEASUREMENT), "lux"));
    assert(!strcmp(wxFreeUnit(VQ_WIND_SPEED, VKIND_WIND_SPEED), "meter_per_second"));
    assert(!strcmp(wxFreeUnit(VQ_PRECIPITATION, VKIND_COUNTER), "mm"));
    assert(!strcmp(wxFreeUnit(VQ_SOIL_MOISTURE, VKIND_MEASUREMENT), "percent"));   // percent, not WeeWX's centibar
    assert(!strcmp(wxFreeUnit(VQ_NUMBER, VKIND_DIRECTION), "degree_compass"));
    assert(!wxFreeUnit(VQ_NUMBER, VKIND_MEASUREMENT)[0] && !wxFreeUnit(VQ_ENERGY, VKIND_COUNTER)[0]);   // kWh is not WeeWX's watt_hour
    assert(!wxFreeUnit(VQ_VPD, VKIND_MEASUREMENT)[0] && !wxFreeUnit(VQ_TEMP_DELTA, VKIND_MEASUREMENT)[0] && !wxFreeUnit(VQ_COUNT, 0)[0]);
    assert(wxFreeDecimals(VQ_TEMPERATURE) == 1 && wxFreeDecimals(VQ_CO2) == 0 && wxFreeDecimals(VQ_ILLUMINANCE) == 0 && wxFreeDecimals(VQ_COUNT) == 2);

    // ---- blob ----
    WxFreeTable a;
    assert(wxFreeEmpty(a));
    uint8_t b[WX_FREE_BLOB_MAX];
    size_t n = wxFreePack(a, b, sizeof b);
    assert(n == 2 && b[0] == 1 && b[1] == 0);                      // empty: the header only
    strcpy(a.r[0].name, "co2");
    a.r[0].since = 1767225600u;
    strcpy(a.r[5].name, "extraTemp4");
    a.r[5].rule = WFR_MAX;
    a.r[9].rule = WFR_SUM;                                          // a rule without a name is kept as well
    assert(!wxFreeEmpty(a));
    n = wxFreePack(a, b, sizeof b);
    assert(n == 2 + (1 + 3 + 1 + 4) + 4 * 6 + (1 + 10 + 1 + 4) + 3 * 6 + 6 && b[1] == 10);
    WxFreeTable c;
    assert(wxFreeUnpack(c, b, n));
    for (int i = 0; i < WX_FREE_ROWS; i++)
        assert(!strcmp(c.r[i].name, a.r[i].name) && c.r[i].rule == a.r[i].rule && c.r[i].since == a.r[i].since);
    assert(wxFreePack(a, b, n - 1) == 0);                          // too small
    // every row at its longest fits the blob
    WxFreeTable full;
    for (int i = 0; i < WX_FREE_ROWS; i++) { snprintf(full.r[i].name, WX_FREE_NAME_LEN, "c%02d_%027d", i, 0); full.r[i].rule = WFR_VECTOR; full.r[i].since = 0xFFFFFFFFu; }
    assert(strlen(full.r[0].name) == WX_FREE_NAME_LEN - 1);
    assert(wxFreePack(full, b, sizeof b) == WX_FREE_BLOB_MAX);
    // damaged / foreign
    assert(!wxFreeUnpack(c, b, 1) && wxFreeEmpty(c));
    uint8_t bad[] = { 2, 0 };
    assert(!wxFreeUnpack(c, bad, sizeof bad));
    uint8_t cut[] = { 1, 1, 3, 'c', 'o' };
    assert(!wxFreeUnpack(c, cut, sizeof cut) && wxFreeEmpty(c));
    uint8_t many[] = { 1, WX_FREE_ROWS + 1 };
    assert(!wxFreeUnpack(c, many, sizeof many));
    // a row with a bad name or rule is dropped, the others stay
    uint8_t mixed[] = { 1, 3, 2, '4', 'x', 0, 0, 0, 0, 0,   3, 'c', 'o', '2', 1, 0, 0, 0, 0,   1, 'a', 9, 0, 0, 0, 0 };
    assert(wxFreeUnpack(c, mixed, sizeof mixed));
    assert(!c.r[0].name[0] && !strcmp(c.r[1].name, "co2") && c.r[1].rule == WFR_MEAN && !c.r[2].name[0]);

    printf("weewxfree ok\n");
    return 0;
}
