// Prometheus /metrics exposition (src/metrics.cpp): format, labels, SI units,
// per-sensor families, and the rfEn / Wi-Fi gating.
#include "globals.h"
#include "ls_host.h"
#include "sensors.h"
#include "sources.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_io.h"
#include "metrics.h"
#include "lsensors.h"
#include "station_table.h"
#include "value_meta.h"
#include "value_pool.h"
#include <cstring>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <string>

// Override the weak heap accessor (api_info.cpp is not linked into this test).
size_t hostOrDeviceFreeHeap(int what) { return what == 1 ? 90000 : 123456; }

static bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }
// the station's derived rows (ph_live.cpp in the firmware; not linked here): a dew point for the selection test
bool stReadNumber(const char* key, float& v) { if (!strcmp(key, "dew")) { v = 4.5f; return true; } return false; }

static int count(const std::string& s, const std::string& sub)
{
    int n = 0;
    for (size_t p = 0; (p = s.find(sub, p)) != std::string::npos; p += sub.size()) n++;
    return n;
}

int main()
{
    gCfg.rfEn = 1;

    // selected-source weather values
    stTestSnap().tempValid = true;  stTestSnap().tempC = 12.5f;
    stTestSnap().humValid = true;   stTestSnap().humidity = 61.0f;
    stTestSnap().pressValid = stTestSnap().qnhValid = true; stTestSnap().pressAbsHpa = 1013.2f; stTestSnap().pressSeaHpa = 1019.0f;
    stTestSnap().lightValid = true; stTestSnap().lightLux = 54000.0f;
    stTestSnap().uvIndexValid = true;    stTestSnap().uvIndex = 3.0f;

    // two wireless sensors: a WS90 (wind, no channel) and a WH31 (temp+hum, channel 7)
    RfSensorReading& a = rfTestEntry(0);
    a.used = true; a.id = 0x900181A2; a.model = "WS90"; a.rssi = -72.0f; a.packets = 125; a.batteryOk = true;
    a.hasTemp = true; a.tempC = 4.2f;
    a.hasWind = true; a.windAvgMs = 3.5f; a.windGustMs = 7.1f; a.windDirDeg = 180.0f;

    RfSensorReading& b = rfTestEntry(1);
    b.used = true; b.id = 0x300007DD; b.model = "WH31"; b.channel = 7; b.rssi = -74.0f; b.packets = 207; b.batteryOk = false;
    b.hasTemp = true; b.tempC = 21.3f;
    b.hasHumidity = true; b.humidity = 55.0f;
    rfTestPublish(0); rfTestPublish(1);   // what rfStoreValues() publishes (the pool is the only place values are read from)

    // the WH31 is a ★ sensor (logical sensor): labelled by its key and name; the WS90 is received only
    lsTestTable() = LogicalSensorTable();
    assert(lsAdd(lsTestTable(), 0x300007DD, "Keller Nord", lsRandom) == 0 && lsSetCustomId(lsTestTable(), 0, "keller"));

    // the custom series of 4.0.x are values now: no uwn_series metric
    std::string out;
    buildMetrics(out, -55, true);
    assert(!has(out, "uwn_series"));
    assert(!has(out, lsTestTable().s[0].internalId) && !has(out, "{id="));   // never the internal ID; the old id label is gone

    // rain (board gauge): the running total since the start, never the last cycle's amount
    const std::string rainSel = gCfg.stationRef[SV_RAIN]; const auto rainEn = gCfg.rainEn;
    hostSrcNum(SV_RAIN, SRC_BOARD); gCfg.rainEn = 1;
    stTestSnap().base.rainMm = 0.4f; rainSinceStartAdd((123.4f) - rainSinceStartMm()); stTestSnap().base.rainRateMmH = 1.2f;
    buildMetrics(out, -55, true);
    assert(has(out, "uwn_precipitation_mm{sensor=\"station\",value=\"rain\",source=\"station\"} 123.400\n") && !has(out, "} 0.4"));
    svSetRef(SV_RAIN, rainSel.c_str()); gCfg.rainEn = rainEn;
    buildMetrics(out, -55, true);

    // system
    assert(has(out, "# TYPE uwn_up gauge\nuwn_up 1\n"));
    assert(has(out, "uwn_uptime_seconds "));
    assert(has(out, "uwn_heap_free_bytes 123456\n"));
    assert(has(out, "uwn_heap_min_bytes 90000\n"));
    assert(has(out, "uwn_wifi_rssi_dbm -55\n"));

    // selected source, SI units, integer vs decimal formatting
    assert(has(out, "uwn_temperature_celsius{sensor=\"station\",value=\"temp\",source=\"station\"} 12.500\n"));
    assert(has(out, "uwn_humidity_percent{sensor=\"station\",value=\"hum\",source=\"station\"} 61\n"));           // whole number: no decimals
    assert(has(out, "uwn_pressure_hpa{sensor=\"station\",value=\"press\",source=\"station\"} 1013.200\n"));
    assert(has(out, "uwn_pressure_hpa{sensor=\"station\",value=\"qnh\",source=\"station\"} 1019\n"));
    assert(has(out, "uwn_uv_index{sensor=\"station\",value=\"uv\",source=\"station\"} 3\n"));
    assert(has(out, "uwn_illuminance_lux{sensor=\"station\",value=\"lux\",source=\"station\"} 54000\n"));
    {   // a sea-level pressure from another input than the station pressure (station_derived.h): qnh without press
        stTestSnap().pressValid = false;
        std::string o2;
        buildMetrics(o2, -55, true);
        assert(has(o2, "value=\"qnh\",source=\"station\"} 1019\n") && !has(o2, "value=\"press\",source=\"station\"}"));
        stTestSnap().pressValid = true;
    }

    // per-sensor families, labels and types
    assert(has(out, "# TYPE uwn_rf_packets_total counter\n"));
    assert(has(out, "uwn_rf_up{sensor=\"rf900181A2\",radio_id=\"900181A2\",model=\"WS90\",name=\"\"} 1\n"));
    assert(has(out, "uwn_temperature_celsius{sensor=\"rf900181A2\",value=\"temp\",source=\"radio\"} 4.200\n"));
    assert(has(out, "uwn_rf_packets_total{sensor=\"rf900181A2\",radio_id=\"900181A2\",model=\"WS90\",name=\"\"} 125\n"));
    assert(has(out, "uwn_wind_speed_mps{sensor=\"rf900181A2\",value=\"wind\",source=\"radio\"} 3.500\n"));
    assert(has(out, "uwn_rf_battery_ok{sensor=\"rf900181A2\",radio_id=\"900181A2\",model=\"WS90\",name=\"\"} 1\n"));
    // the WH31 carries its channel as a label and is "battery low"
    assert(has(out, "uwn_humidity_percent{sensor=\"keller\",value=\"hum\",source=\"radio\"} 55\n"));
    assert(has(out, "uwn_rf_battery_ok{sensor=\"keller\",radio_id=\"300007DD\",model=\"WH31\",name=\"Keller Nord\",channel=\"7\"} 0\n"));
    // collision case: a ★ sensor whose custom ID equals the radio ID of the received-only WS90 - separate series
    assert(lsSetCustomId(lsTestTable(), lsFindBySourceId(lsTestTable(), 0x300007DD), "900181A2"));
    buildMetrics(out, -55, true);
    assert(has(out, "uwn_rf_up{sensor=\"900181A2\",radio_id=\"300007DD\"") && has(out, "uwn_rf_up{sensor=\"rf900181A2\",radio_id=\"900181A2\""));
    assert(lsSetCustomId(lsTestTable(), lsFindBySourceId(lsTestTable(), 0x300007DD), "keller"));
    buildMetrics(out, -55, true);

    // each metric family has exactly one HELP/TYPE header even with two sensors
    assert(count(out, "# TYPE uwn_temperature_celsius ") == 1);
    assert(count(out, "uwn_temperature_celsius{") == 3);   // the station and both sensors have temperature

    // families no sensor has are omitted entirely
    assert(!has(out, "uwn_co2_ppm"));
    assert(!has(out, "uwn_soil_moisture_percent"));
    assert(!has(out, "uwn_humidity_percent{sensor=\"rf900181A2\""));   // the WS90 sent no humidity

    // a silent sensor: up 0, its age, no measured values (they would look current); RSSI / packets stay
    hostNow = 10UL * 60UL * 1000UL;
    rfTestEntry(0).lastMs = 0;                       // WS90: last packet 10 min ago
    rfTestEntry(1).lastMs = rfTestEntry(1).tempMs = rfTestEntry(1).humMs = hostNow - 5000;   // WH31: 5 s ago (its values too: a ★ sensor's values are read per value)
    rfTestPublish(1);
    buildMetrics(out, -55, true);
    assert(has(out, "uwn_rf_up{sensor=\"rf900181A2\",radio_id=\"900181A2\",model=\"WS90\",name=\"\"} 0\n"));
    assert(has(out, "uwn_rf_age_seconds{sensor=\"rf900181A2\",radio_id=\"900181A2\",model=\"WS90\",name=\"\"} 600\n"));
    assert(!has(out, "uwn_temperature_celsius{sensor=\"rf900181A2\""));
    assert(!has(out, "uwn_wind_speed_mps{sensor=\"rf900181A2\""));
    assert(has(out, "uwn_rf_packets_total{sensor=\"rf900181A2\""));
    assert(has(out, "uwn_rf_up{sensor=\"keller\",radio_id=\"300007DD\",model=\"WH31\",name=\"Keller Nord\",channel=\"7\"} 1\n"));
    assert(has(out, "uwn_temperature_celsius{sensor=\"keller\""));
    hostNow = 0; rfTestEntry(0).lastMs = rfTestEntry(1).lastMs = rfTestEntry(1).tempMs = rfTestEntry(1).humMs = 0;
    rfTestPublish(0); rfTestPublish(1);

    // Wi-Fi down -> no RSSI line; rfEn off -> no per-sensor families
    gCfg.rfEn = 0;
    buildMetrics(out, 0, false);
    assert(!has(out, "uwn_wifi_rssi_dbm"));
    assert(!has(out, "uwn_rf_up"));
    assert(has(out, "uwn_temperature_celsius{sensor=\"station\",value=\"temp\",source=\"station\"} 12.500\n"));   // non-RF values still there

    // the selection (value_meta.h): a station row off for /metrics is gone, the sensors' values follow their entry, one family per quantity
    gCfg.rfEn = 1;
    buildMetrics(out, -55, true);
    assert(has(out, "# TYPE uwn_build_info gauge\nuwn_build_info{version=\"") && has(out, "\"} 1\n# HELP uwn_uptime_seconds"));
    assert(has(out, "# HELP uwn_temperature_celsius ") && !has(out, "uwn_rf_temperature") && !has(out, "uwn_value"));
    assert(vmSetOutBit(vmTestTable(), VM_STATION, "temp", OB_METRICS, false));
    const char* kiid = lsTestTable().s[lsFindBySourceId(lsTestTable(), 0x300007DD)].internalId;
    assert(vmSetOutBit(vmTestTable(), kiid, "hum", OB_METRICS, false));
    buildMetrics(out, -55, true);
    assert(!has(out, "value=\"temp\",source=\"station\"") && has(out, "value=\"hum\",source=\"station\""));
    assert(!has(out, "uwn_humidity_percent{sensor=\"keller\"") && has(out, "uwn_temperature_celsius{sensor=\"keller\""));
    // a counter key of a sensor is a counter family: rain_total of a sensor
    rfTestEntry(1).hasRain = true; rfTestEntry(1).rainTotalMm = 12.5f; rfTestPublish(1);
    buildMetrics(out, -55, true);
    assert(has(out, "# TYPE uwn_precipitation_mm_total counter\n") && has(out, "uwn_precipitation_mm_total{sensor=\"keller\",value=\"rain\",source=\"radio\"} 12.500\n"));
    // a value outside today's output: only when an entry decided it ON (the generic part), as its quantity's family
    vpPut(0x300007DD, "wetness", 33.0f, 0);
    assert(vmSetOutBit(vmTestTable(), kiid, "wetness", OB_METRICS, true) && vmSetOutBit(vmTestTable(), kiid, "wetness", OB_METRICS, true));
    buildMetrics(out, -55, true);
    assert(has(out, "uwn_number{sensor=\"keller\",value=\"wetness\",source=\"radio\"} 33\n"));
    // a station row without a metric of its own (dew), ticked: written once by the station loop, not again by the generic part
    assert(vmSetOutBit(vmTestTable(), VM_STATION, "dew", OB_METRICS, true));
    buildMetrics(out, -55, true);
    assert(count(out, "value=\"dew\"") == 1);
    // station humidity has its own source: still there when the temperature is missing
    stTestSnap().tempValid = false;
    buildMetrics(out, -55, true);
    assert(has(out, "value=\"hum\",source=\"station\"") && !has(out, "value=\"temp\",source=\"station\""));
    stTestSnap().tempValid = true;
    vmTestTable() = ValueMetaTable();
    // a NaN station value stays a valid Prometheus sample
    stTestSnap().tempC = NAN;
    buildMetrics(out, -55, true);
    assert(has(out, "value=\"temp\",source=\"station\"} NaN"));
    stTestSnap().tempC = 12.5f;
    printf("Firmware metrics regressions passed.\n");
    return 0;
}
