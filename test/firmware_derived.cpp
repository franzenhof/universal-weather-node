// Derived weather values (src/derived.cpp): dew point, VPD, wind chill, heat
// index, cloud base, compass text, pressure tendency, warnings, versions.
#include "derived.h"
#include <cassert>
#include <cmath>
#include <cstring>

static bool near(float a, float b, float eps) { return std::fabs(a - b) < eps; }

int main()
{
    // dew point (Magnus): 20 °C / 50 % -> 9.3 °C; 100 % -> the air temperature
    assert(near(dewPointC(20.0f, 50.0f), 9.3f, 0.1f));
    assert(near(dewPointC(5.0f, 100.0f), 5.0f, 0.01f));
    assert(near(dewPointC(-10.0f, 80.0f), -12.9f, 0.2f));

    // vapour pressure deficit (Magnus, same constants): 25 °C / 50 % -> 1.58 kPa,
    // 100 % -> 0, 0 % -> the full saturation pressure (3.17 kPa at 25 °C)
    assert(near(vpdKpa(25.0f, 50.0f), 1.58f, 0.01f));
    assert(vpdKpa(25.0f, 100.0f) == 0.0f && vpdKpa(25.0f, 120.0f) == 0.0f);
    assert(near(vpdKpa(25.0f, 0.0f), 3.16f, 0.02f) && vpdKpa(25.0f, -5.0f) == vpdKpa(25.0f, 0.0f));
    assert(near(vpdKpa(20.0f, 60.0f), 0.935f, 0.01f) && near(vpdKpa(0.0f, 80.0f), 0.122f, 0.005f));
    // consistent with the dew point: e(Td) = e_s(T) * RH
    assert(near(vpdKpa(20.0f, 50.0f), vpdKpa(20.0f, 0.0f) - vpdKpa(dewPointC(20.0f, 50.0f), 0.0f), 0.01f));

    // absolute humidity (g/m3): 0 °C / 100 % -> 4.85, 20 / 50 -> 8.62, 30 / 80 -> 24.2; humidity clamped to 0..100 %
    assert(near(absHumidityGm3(0.0f, 100.0f), 4.85f, 0.02f));
    assert(near(absHumidityGm3(20.0f, 50.0f), 8.62f, 0.02f));
    assert(near(absHumidityGm3(30.0f, 80.0f), 24.2f, 0.05f));
    assert(absHumidityGm3(20.0f, 0.0f) == 0.0f && absHumidityGm3(20.0f, -5.0f) == 0.0f);
    assert(absHumidityGm3(20.0f, 120.0f) == absHumidityGm3(20.0f, 100.0f));
    // leaf VPD: the leaf at air temperature gives the air's VPD; a cooler leaf less (it can go negative: condensation)
    assert(near(vpdLeafKpa(25.0f, 50.0f, 25.0f), vpdKpa(25.0f, 50.0f), 0.001f));
    assert(near(vpdLeafKpa(25.0f, 50.0f, 22.0f), 1.06f, 0.02f) && vpdLeafKpa(25.0f, 50.0f, 22.0f) < vpdKpa(25.0f, 50.0f));
    assert(vpdLeafKpa(25.0f, 100.0f, 20.0f) < 0.0f);

    // wind chill: -10 °C at 30 km/h -> -19.5 °C; not above 10 °C or below 4.8 km/h
    assert(near(windChillC(-10.0f, 30.0f / 3.6f), -19.5f, 0.2f));
    assert(windChillC(12.0f, 10.0f) == 12.0f && !windChillApplies(12.0f, 10.0f));
    assert(!windChillApplies(0.0f, 1.0f));

    // heat index: 32 °C / 70 % -> about 40.6 °C (NWS table: 90 °F/70 % = 105 °F)
    assert(near(heatIndexC(32.2f, 70.0f), 40.6f, 0.6f));
    assert(heatIndexC(20.0f, 90.0f) == 20.0f);

    // feels like picks wind chill, heat index or the temperature
    assert(near(feelsLikeC(-10.0f, 80.0f, true, 30.0f / 3.6f, true), -19.5f, 0.2f));
    assert(near(feelsLikeC(32.2f, 70.0f, true, 1.0f, true), 40.6f, 0.6f));
    assert(feelsLikeC(15.0f, 60.0f, true, 5.0f, true) == 15.0f);

    // cloud base: 125 m per K spread
    assert(near(cloudBaseM(20.0f, 12.0f), 1000.0f, 0.1f));
    assert(cloudBaseM(5.0f, 5.2f) == 0.0f);

    // compass text
    assert(!strcmp(windDirText(0), "N") && !strcmp(windDirText(359), "N"));
    assert(!strcmp(windDirText(22), "NNE") && !strcmp(windDirText(180), "S"));
    assert(!strcmp(windDirText(-90), "W") && !strcmp(windDirText(300), "WNW"));

    // pressure tendency classes and trend text
    assert(pressureTendency(0.05f) == PT_STEADY);
    // Beaufort (WMO table, 0.1 m/s)
    assert(beaufortFromMs(0.0f) == 0 && beaufortFromMs(0.24f) == 0 && beaufortFromMs(0.3f) == 1);
    assert(beaufortFromMs(1.54f) == 1 && beaufortFromMs(1.56f) == 2 && beaufortFromMs(5.4f) == 3 && beaufortFromMs(5.5f) == 4);
    assert(beaufortFromMs(10.8f) == 6 && beaufortFromMs(24.4f) == 9 && beaufortFromMs(32.6f) == 11 && beaufortFromMs(32.7f) == 12);
    assert(beaufortFromMs(60.0f) == 12);
    assert(pressureTendency(-1.0f) == PT_FALLING_SLOWLY);
    assert(pressureTendency(2.0f) == PT_RISING);
    assert(pressureTendency(-4.0f) == PT_FALLING_QUICKLY);
    assert(pressureTendency(7.0f) == PT_RISING_VERY_RAPIDLY);
    assert(pressureTendency(NAN) == PT_STEADY);   // no tendency, not "rising very rapidly"
    assert(!strcmp(pressureTendencyText(PT_FALLING_SLOWLY), "falling slowly"));
    assert(!strcmp(weatherTrendText(-6.5f, 1000.0f), "storm warning"));
    assert(!strcmp(weatherTrendText(-2.0f, 1010.0f), "worsening"));
    assert(!strcmp(weatherTrendText(2.0f, 1010.0f), "improving"));
    assert(!strcmp(weatherTrendText(0.5f, 1025.0f), "settled"));
    assert(!strcmp(weatherTrendText(0.5f, 995.0f), "unsettled"));
    assert(!strcmp(weatherTrendText(0.5f, 1010.0f), "no change"));

    // warnings
    assert(weatherWarnings(-1.0f, 50.0f, true) == WARN_FROST);
    assert(weatherWarnings(8.0f, 98.0f, true) == WARN_FOG);
    assert(weatherWarnings(26.0f, 70.0f, true) == WARN_SULTRY);   // dew point ~20 °C
    assert(weatherWarnings(15.0f, 60.0f, false) == 0);

    // versions
    assert(compareVersions("2.0.0-beta.3", "2.0.0-beta.2") > 0);
    assert(compareVersions("2.0.0", "2.0.0-beta.9") > 0);
    assert(compareVersions("2.0.0-beta.10", "2.0.0-beta.9") > 0);
    assert(compareVersions("2.0.0-beta.2-3-gabc1234-dirty", "2.0.0-beta.2") == 0);
    assert(compareVersions("2.1.0-beta.1", "2.0.0") > 0);
    assert(compareVersions("v1.1.1", "1.1.1") == 0);
    assert(compareVersions("1.10.0", "1.9.9") > 0);
    assert(compareVersions("dev", "2.0.0") == 0);
    assert(compareVersions("2.0.0-dirty", "2.0.0") == 0);              // bare git-describe "dirty"
    assert(compareVersions("2.0.0-DIRTY", "2.0.0-beta.1") > 0);
    assert(compareVersions("2.0.0-RC.1", "2.0.0-beta.3") > 0);         // tags compare case-insensitively
    assert(compareVersions("2.0.0-Beta.3", "2.0.0-beta.3") == 0);
    assert(compareVersions("2.0.0-rc.1-dirty", "2.0.0-rc.1") == 0);
        {   // QFF: the standard atmosphere's temperature gives QNH; colder air raises it (about 0.25 hPa/K at 559 m)
        const float qnh = seaLevelPressureHpa(961.2f, 559);
        const float std = 15.0f - 0.0065f * 559;
        assert(fabsf(qffPressureHpa(961.2f, 559, std, -1.0f) - qnh) < 0.15f);
        const float cold = qffPressureHpa(961.2f, 559, -3.0f, -1.0f);
        assert(cold - qnh > 3.3f && cold - qnh < 4.0f);
        assert(qffPressureHpa(961.2f, 559, 20.0f, 80.0f) < qffPressureHpa(961.2f, 559, 20.0f, -1.0f));   // moist air: lighter
        assert(fabsf(qffPressureHpa(1013.0f, 0, 5.0f, 50.0f) - 1013.0f) < 0.001f);
    }
    {   // ET0, FAO-56 Example 19 (hourly ET0): N'Diaye, Senegal, 16 deg 13' N, 16 deg 15' W, 8 m, 1 October (day 274), local time
        // = UTC - 1 (the example's Lz = 15 deg W); u2 given (wind height 2 m), pressure from the altitude
        const double lat = 16.0 + 13.0 / 60.0, lon = -(16.0 + 15.0 / 60.0);
        const int64_t oct1 = 1790812800;   // 2026-10-01 00:00 UTC (not a leap year: day 274)
        // 14-15 h: T 38 degC, RH 52 %, u2 3.3 m/s, Rs 2.450 MJ m-2 h-1 -> ET0 0.63 mm/h (the midpoint 14:30 local = 15:30 UTC)
        const float day = et0HourlyMm(38.0f, 52.0f, 3.3f, 2.450f / 0.0036f, NAN, lat, lon, 8.0f, oct1 + 15 * 3600 + 1800, 2.0f);
        assert(near(day, 0.63f, 0.03f));
        // 02-03 h: T 28 degC, RH 90 %, u2 1.9 m/s, Rs 0 -> ET0 0.0 mm/h (night: Rs/Rso 0.8, G = 0.5 Rn)
        const float night = et0HourlyMm(28.0f, 90.0f, 1.9f, 0.0f, NAN, lat, lon, 8.0f, oct1 + 3 * 3600 + 1800, 2.0f);
        assert(night >= 0.0f && night < 0.03f);
        // the station's pressure instead of the altitude's (101.2 kPa at 8 m): nearly the same
        assert(near(et0HourlyMm(38.0f, 52.0f, 3.3f, 680.6f, 1012.0f, lat, lon, 8.0f, oct1 + 15 * 3600 + 1800, 2.0f), day, 0.005f));
        // the wind from 10 m is converted down to 2 m (u2 = u10 x 0.748): 3.3 / 0.748 m/s at 10 m gives the same ET0
        assert(near(et0HourlyMm(38.0f, 52.0f, 3.3f / 0.748f, 680.6f, NAN, lat, lon, 8.0f, oct1 + 15 * 3600 + 1800, 10.0f), day, 0.01f));
        // no value: an input missing, a wind height below 1 m
        assert(std::isnan(et0HourlyMm(NAN, 52.0f, 3.3f, 680.6f, NAN, lat, lon, 8.0f, oct1, 2.0f)));
        assert(std::isnan(et0HourlyMm(38.0f, 52.0f, 3.3f, NAN, NAN, lat, lon, 8.0f, oct1, 2.0f)));
        assert(std::isnan(et0HourlyMm(38.0f, 52.0f, 3.3f, 680.6f, NAN, lat, lon, 8.0f, oct1, 0.5f)));
    }
    {   // today's ET0 sum across a restart: kept with a check word; random RTC contents (power-on) are never taken for a sum
        Et0Day d; d.ymd = 20261001; d.mm = 2.35f; d.has = true;
        Et0DayKept k;
        et0DayKeep(d, k);
        Et0Day r;
        assert(et0DayRestore(k, r) && r.ymd == 20261001 && r.mm == 2.35f && r.has);
        Et0DayKept bad = k; bad.mm = 9.0f;
        Et0Day u; u.ymd = 7;
        assert(!et0DayRestore(bad, u) && u.ymd == 7);                  // changed without a new check: not taken, d unchanged
        bad = k; bad.magic ^= 1u;
        assert(!et0DayRestore(bad, u));
        Et0DayKept junk; memset(&junk, 0xA5, sizeof junk);
        assert(!et0DayRestore(junk, u));
        et0DayAdd(r, 20261002, 0.1f, 60.0f);                            // restored on the next day: starts at 0 as before
        assert(r.ymd == 20261002 && r.mm < 0.01f);
    }
    {   // today's ET0 sum: rate x cycle, a new day starts at 0, no clock / no rate / a long gap adds nothing
        Et0Day d;
        et0DayAdd(d, 0, 0.5f, 60.0f);
        assert(d.ymd == 0 && d.mm == 0.0f && !d.has);
        et0DayAdd(d, 20261001, NAN, 60.0f);
        assert(d.ymd == 20261001 && !d.has);   // a station without ET0: no sum (not 0 mm)
        et0DayAdd(d, 20261001, 0.0f, 60.0f);
        assert(d.has && d.mm == 0.0f);         // night: a rate of 0 is a value
        for (int i = 0; i < 60; i++) et0DayAdd(d, 20261001, 0.6f, 60.0f);   // one hour at 0.6 mm/h
        assert(near(d.mm, 0.6f, 0.001f));
        et0DayAdd(d, 20261001, 0.6f, 3600.0f);   // a gap over 30 min: not extrapolated
        assert(near(d.mm, 0.6f, 0.001f));
        et0DayAdd(d, 20261002, NAN, 60.0f);    // midnight: the new day starts empty
        assert(d.ymd == 20261002 && d.mm == 0.0f && !d.has);
        et0DayAdd(d, 20261002, 0.3f, 120.0f);
        assert(d.has && near(d.mm, 0.01f, 0.0001f));
    }
    return 0;
}
