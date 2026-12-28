// The station value table (src/station_table.h, step 4c-2 K3): one snapshot that the loop task writes and every other task copies.
#include "globals.h"
#include "sensors.h"
#include "station_table.h"
#include "value_meta.h"
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <thread>
#include <cstring>

// K4: one row per StationKey, the key of each row
static void rowsTest()
{
    static const char* const KEYS[SK_COUNT] = { "temp", "hum", "press", "qnh", "wind", "gust", "dir", "uv", "lux", "dew", "feels", "vpd", "cloudbase", "qnh.trend3h", "wind.avg10m", "wind.gust10m", "bft", "rain.delta", "rain.today", "rain.1h", "rain.24h", "rain.rate", "rain", "solar", "dir.avg10m", "temp.min_today", "temp.max_today", "gust.max_today", "wind_run.today", "rain.yesterday", "rain.week", "rain.month", "rain.year", "rain_event", "sun.today", "sun.yesterday", "temp.trend1h", "dir_text", "ptend_text", "weather_trend", "rain.last", "rain_event_start", "warn_frost", "warn_fog", "warn_sultry", "abshum", "et0_rate", "et0_day", "sun", "wind_run" };
    static const char* const OLD[SK_COUNT] = { "temp", "hum", "press", "qnh", "wind", "gust", "dir", "uv", "lux", "dew", "feels", "vpd", "cloudbase", "ptend3h", "wind_10m", "gust_10m", "bft", "rain", "rain_day", "rain_1h", "rain_24h", "rain_rate", "rain_total", "solar", "dir_10m", "temp_min_today", "temp_max_today", "gust_max_today", "wind_run_today", "rain_yesterday", "rain_week", "rain_month", "rain_year", "rain_event", "sun_today", "sun_yesterday", "temp_trend", "dir_text", "ptend_text", "weather_trend", "last_rain", "rain_event_start", "warn_frost", "warn_fog", "warn_sultry", "abshum", "et0_rate", "et0_day", "sun", "wind_run" };
    assert(COMP_STATION_COUNT == SK_COUNT);
    for (int i = 0; i < SK_COUNT; i++) {
        assert(!strcmp(COMP_STATION[i].key, KEYS[i])); assert(stKeyIndex(KEYS[i]) == i);
        assert(!strcmp(stLegacyKey(i), OLD[i])); assert(stKeyIndexLegacy(OLD[i]) == i);   // the wire / old key of every row
    }
    assert(stKeyIndex("nope") < 0 && stKeyIndex(nullptr) < 0);
    // a row is (base, view): the named rows split, the others are their own base; the counters' base rows exist
    {
        char base[24];
        assert(stRowView(SK_RAIN_DAY, base) == VW_TODAY && !strcmp(base, "rain"));
        assert(stRowView(SK_WIND_10M, base) == VW_AVG10M && !strcmp(base, "wind"));
        assert(stRowView(SK_GUST_MAX_TODAY, base) == VW_MAX_TODAY && !strcmp(base, "gust"));
        assert(stRowView(SK_PTEND3H, base) == VW_TREND3H && !strcmp(base, "qnh"));
        assert(stRowView(SK_SUN_TODAY, base) == VW_TODAY && !strcmp(base, "sun"));
        assert(stRowView(SK_RAIN, base) == VW_DELTA && !strcmp(base, "rain") && stRowView(SK_RAIN_TOTAL, base) == VW_NONE && !strcmp(base, "rain"));
        assert(stRowView(SK_TEMP, base) == VW_NONE && !strcmp(base, "temp") && stRowView(-1, base) == VW_NONE && !base[0]);
        assert(COMP_STATION[SK_SUN].kind == VKIND_COUNTER && COMP_STATION[SK_WIND_RUN].kind == VKIND_COUNTER && stKeyIndex("sun") == SK_SUN);
        // station.sun.month / station.hum.max24h are views of a base row; station.hum.month (a counter view of a measurement) is none
        StRef r = stRefParse("sun.month");
        assert(r.ok && r.base == SK_SUN && r.view == VW_MONTH && !strcmp(r.key, "sun"));
        r = stRefParse("hum.max24h");
        assert(r.ok && r.base == SK_HUM && r.view == VW_MAX24H);
        assert(!stRefParse("hum.month").ok && !stRefParse("sun.avg1h").ok);
    }
    assert(COMP_STATION[SK_DIR_TEXT].type == STY_TEXT && COMP_STATION[SK_LAST_RAIN].type == STY_TIME &&
           COMP_STATION[SK_WARN_FOG].type == STY_BINARY && COMP_STATION[SK_TEMP].type == STY_NUMBER);
    char b[40];
    assert(stFormatText(SK_DIR_TEXT, 0, b, sizeof b) && !strcmp(b, "N"));
    assert(stFormatText(SK_DIR_TEXT, 4, b, sizeof b) && !strcmp(b, "E"));
    assert(stFormatText(SK_DIR_TEXT, 15, b, sizeof b) && !strcmp(b, "NNW") && !stFormatText(SK_DIR_TEXT, 16, b, sizeof b));
    assert(stFormatText(SK_PTEND_TEXT, 0, b, sizeof b) && !strcmp(b, "steady"));
    assert(stFormatText(SK_PTEND_TEXT, -4, b, sizeof b) && !strcmp(b, "falling very rapidly"));
    assert(stFormatText(SK_WEATHER_TREND, (float)stTrendCode("settled"), b, sizeof b) && !strcmp(b, "settled"));
    assert(stTrendCode("no change") == 5 && stTrendCode("x") < 0 && !stFormatText(SK_TEMP, 1, b, sizeof b));
}

int main()
{
    rowsTest();
    // nothing written yet: an empty snapshot
    StationSnap s = stSnap();
    assert(!s.tempValid && !s.uvIndexValid && !s.base.windValid && s.rainTotalMm == 0.0f);

    // a change is one bracket; the copy shows all of it
    const float t = 12.5f;
    stUpdate([t](StationSnap& w) { w.tempValid = true; w.tempC = t; w.base.windValid = true; w.base.windGustMs = 9.0f; });
    s = stSnap();
    assert(s.tempValid && s.tempC == 12.5f && s.base.windValid && s.base.windGustMs == 9.0f);
    assert(stBasePath().windGustMs == 9.0f);

    // the UV choice is one place: a wireless sensor's index is "from radio", the board's is not
    stUpdate([](StationSnap& w) { w.uvIndexValid = true; w.uvIndex = 4.0f; w.uvBoard = false; });
    assert(stSnap().uvFromRadio());
    stUpdate([](StationSnap& w) { w.uvBoard = true; });
    assert(stSnap().uvIndexValid && !stSnap().uvFromRadio());

    // the rain total of the accumulator is mirrored into the table
    const float before = rainSinceStartMm();
    rainSinceStartAdd(1.5f);
    assert(std::fabs(rainSinceStartMm() - before - 1.5f) < 1e-5f && stSnap().rainTotalMm == rainSinceStartMm());
    resetRainAccumulator();
    assert(rainSinceStartMm() == 0.0f && stSnap().rainTotalMm == 0.0f);

    // readers never see half a change: the writer keeps two fields equal, the reader checks them while the writer runs
    stUpdate([](StationSnap& w) { w.base.windSpeedMs = 0.0f; w.base.windGustMs = 0.0f; });
    std::atomic<bool> stop(false);
    std::thread writer([&] {
        for (int i = 1; !stop.load(); i++) stUpdate([i](StationSnap& w) { w.base.windSpeedMs = (float)i; w.base.windGustMs = (float)i; });
    });
    for (int i = 0; i < 20000; i++) {
        const StationSnap c = stSnap();
        assert(c.base.windSpeedMs == c.base.windGustMs || (c.base.windSpeedMs == 0.0f && c.base.windGustMs == 0.0f));
    }
    stop = true;
    writer.join();
    {   // R-19 a: the 1-h temperature change is a temperature difference (MQTT / HA station rows: x 1.8 for F, no offset)
        const CompStationValue* tr = compStationFind("temp.trend1h");
        assert(tr && tr->quantity == VQ_TEMP_DELTA && vmQuantity(VM_STATION, "temp.trend1h") == VQ_TEMP_DELTA);
    }
    puts("station table passed");
    return 0;
}
