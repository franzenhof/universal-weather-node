// The one unit table (src/units.h): every kind x unit system x windUnitMs - value and label - and the round trip, the
// placeholder tokens, the fixed station-field functions that stand on it.
#include "units.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

static bool near(float a, float b) { return std::fabs(a - b) <= 1e-4f * (1.0f + std::fabs(b)); }

int main()
{
    Config metricMs, metricKmh, imperial;
    metricMs.unitSystem = 0; metricMs.windUnitMs = 1;
    metricKmh.unitSystem = 0; metricKmh.windUnitMs = 0;
    imperial.unitSystem = 1; imperial.windUnitMs = 1;   // imperial overrides windUnitMs
    Config metricMph;
    metricMph.unitSystem = 0; metricMph.windUnitMs = 2;   // UK mix: metric, wind in mph

    // temperature
    assert(unitDefault(PK_TEMP, metricMs) == UNIT_METRIC && unitDefault(PK_TEMP, imperial) == UNIT_F);
    assert(near(unitOut(PK_TEMP, 20.0f, metricMs), 20.0f) && near(unitOut(PK_TEMP, 20.0f, imperial), 68.0f));
    assert(!strcmp(unitLabelOf(PK_TEMP, "", metricMs), "C") && !strcmp(unitLabelOf(PK_TEMP, "", imperial), "F"));
    assert(!strcmp(unitLabelOf(PK_TEMP, "", metricMs, true), "\xC2\xB0" "C") && !strcmp(unitLabelOf(PK_TEMP, "", imperial, true), "\xC2\xB0" "F"));
    // wind: m/s, km/h, mph
    assert(unitDefault(PK_SPEED, metricMs) == UNIT_METRIC && unitDefault(PK_SPEED, metricKmh) == UNIT_KMH && unitDefault(PK_SPEED, imperial) == UNIT_MPH);
    assert(near(unitOut(PK_SPEED, 10.0f, metricMs), 10.0f) && near(unitOut(PK_SPEED, 10.0f, metricKmh), 36.0f) && near(unitOut(PK_SPEED, 10.0f, imperial), 22.3694f));
    assert(!strcmp(unitLabelOf(PK_SPEED, "", metricMs), "m/s") && !strcmp(unitLabelOf(PK_SPEED, "", metricKmh), "km/h") && !strcmp(unitLabelOf(PK_SPEED, "", imperial), "mph"));
    assert(unitDefault(PK_SPEED, metricMph) == UNIT_MPH && unitDefault(PK_TEMP, metricMph) == UNIT_METRIC && unitDefault(PK_PRESS, metricMph) == UNIT_METRIC);
    assert(near(unitOut(PK_SPEED, 10.0f, metricMph), 22.3694f) && !strcmp(unitLabelOf(PK_SPEED, "", metricMph), "mph"));
    assert(!strcmp(windSpeedUnitLabel(metricMph), "mph") && near(windSpeedForOutput(10.0f, metricMph), 22.3694f));
    // rain depth / rate, pressure
    assert(near(unitOut(PK_RAIN, 25.4f, imperial), 1.0f) && near(unitOut(PK_RAIN, 25.4f, metricMs), 25.4f));
    assert(!strcmp(unitLabelOf(PK_RAIN, "", imperial), "in") && !strcmp(unitLabelOf(PK_RAIN, "", metricMs), "mm"));
    assert(!strcmp(unitLabelOf(PK_RATE, "", imperial), "in/h") && !strcmp(unitLabelOf(PK_RATE, "", metricMs), "mm/h"));
    assert(near(unitOut(PK_PRESS, 1013.25f, imperial), 29.92f) && near(unitOut(PK_PRESS, 1013.25f, metricMs), 1013.25f));
    assert(!strcmp(unitLabelOf(PK_PRESS, "", imperial), "inHg") && !strcmp(unitLabelOf(PK_PRESS, "", metricMs), "hPa"));
    // cloud base: m, ft on a metric station with the cloud base unit ft, always ft with imperial (GitHub #26)
    Config metricFt; metricFt.unitSystem = 0; metricFt.cloudBaseFt = 1;
    assert(!strcmp(cloudBaseUnitLabel(metricMs), "m") && near(cloudBaseForOutput(1000.0f, metricMs), 1000.0f));
    assert(!strcmp(cloudBaseUnitLabel(metricFt), "ft") && near(cloudBaseForOutput(1000.0f, metricFt), 3280.84f));
    assert(!strcmp(cloudBaseUnitLabel(imperial), "ft") && near(cloudBaseForOutput(1000.0f, imperial), 3280.84f));
    assert(unitDefault(PK_TEMP, metricFt) == UNIT_METRIC);   // only the cloud base changes
    // plain: the quantity's own unit, never converted
    assert(!strcmp(unitLabelOf(PK_PLAIN, "%", imperial), "%") && !strcmp(unitLabelOf(PK_PLAIN, "", imperial), ""));
    assert(near(unitOut(PK_PLAIN, 55.0f, imperial), 55.0f) && near(unitOut(PK_TEXT, 7.0f, imperial), 7.0f));

    // round trip: what a user types in the device units comes back as the metric value
    const Config* cfgs[] = { &metricMs, &metricKmh, &imperial, &metricMph };
    const PhKind kinds[] = { PK_TEMP, PK_SPEED, PK_RAIN, PK_RATE, PK_PRESS, PK_PLAIN };
    for (const Config* c : cfgs)
        for (PhKind k : kinds)
            for (float x : { -12.5f, 0.0f, 3.25f, 998.7f }) assert(near(unitIn(k, unitOut(k, x, *c), *c), x));

    // placeholder tokens
    assert(unitByToken(PK_TEMP, "f") == UNIT_F && unitByToken(PK_TEMP, "kmh") == UNIT_METRIC);
    assert(unitByToken(PK_SPEED, "kmh") == UNIT_KMH && unitByToken(PK_SPEED, "mph") == UNIT_MPH && unitByToken(PK_SPEED, "kn") == UNIT_KN && unitByToken(PK_SPEED, "f") == UNIT_METRIC);
    assert(unitByToken(PK_RAIN, "in") == UNIT_IN && unitByToken(PK_RATE, "in") == UNIT_IN && unitByToken(PK_PRESS, "inhg") == UNIT_INHG && unitByToken(PK_PLAIN, "in") == UNIT_METRIC);
    assert(near(unitConvert(PK_SPEED, 10.0f, UNIT_KN), 19.43844f));
    assert(!strcmp(unitToken(UNIT_F), "f") && !strcmp(unitToken(UNIT_INHG), "inhg") && unitToken(UNIT_METRIC) == nullptr);
    for (PhKind k : kinds) for (const Config* c : cfgs) {   // the token of the default unit leads back to it (the OLED's defUnit)
        const UnitId u = unitDefault(k, *c);
        assert(u == UNIT_METRIC || unitByToken(k, unitToken(u)) == u);
    }

    // decimals in the shown unit (GitHub #19: inHg history rounded to 0.1 inHg = 3.4 hPa steps)
    assert(unitDecimals(PK_PRESS, UNIT_INHG, 1) == 2 && unitDecimals(PK_PRESS, UNIT_INHG, 3) == 3 && unitDecimals(PK_PRESS, UNIT_METRIC, 1) == 1);
    assert(unitDecimals(PK_RAIN, UNIT_IN, 1) == 2 && unitDecimals(PK_RATE, UNIT_IN, 1) == 2 && unitDecimals(PK_RAIN, UNIT_METRIC, 1) == 1);
    assert(unitDecimals(PK_TEMP, UNIT_F, 1) == 1 && unitDecimals(PK_SPEED, UNIT_MPH, 1) == 1 && unitDecimals(PK_PLAIN, UNIT_INHG, 1) == 1);

    // the fixed station-field functions are the same table
    for (const Config* c : cfgs) {
        assert(near(windSpeedForOutput(7.0f, *c), unitOut(PK_SPEED, 7.0f, *c)) && !strcmp(windSpeedUnitLabel(*c), unitLabelOf(PK_SPEED, "", *c)));
        assert(near(temperatureForOutput(7.0f, *c), unitOut(PK_TEMP, 7.0f, *c)) && !strcmp(temperatureUnitLabel(*c), unitLabelOf(PK_TEMP, "", *c)));
        assert(near(rainForOutput(7.0f, *c), unitOut(PK_RAIN, 7.0f, *c)) && near(rainRateForOutput(7.0f, *c), unitOut(PK_RATE, 7.0f, *c)));
        assert(near(pressureForOutput(900.0f, *c), unitOut(PK_PRESS, 900.0f, *c)) && !strcmp(pressureUnitLabel(*c), unitLabelOf(PK_PRESS, "", *c)));
    }
    printf("Firmware units regressions passed.\n");
    return 0;
}
