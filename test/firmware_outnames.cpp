// The output name tables (src/out_names.cpp, step 4c-2 C): today's output is the preset. The Home Assistant keys must be keys the
// old code announced (test/fixtures/unify/ha_ids.txt, captured from wifi_mqtt.cpp / ha_rf.cpp before the change), because the
// entity key is the unique ID's suffix: a changed key would be a new entity in HA.
#include "Arduino.h"
#include "out_names.h"
#include "board_table.h"
#include "station_table.h"
#include "value_read.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>

int main()
{
    std::set<std::string> station, rf;
    std::ifstream f("test/fixtures/unify/ha_ids.txt");
    assert(f && "fixture missing");
    std::string kind, key, line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        const size_t sp = line.find(' ');
        (line.substr(0, sp) == "station" ? station : rf).insert(line.substr(sp + 1));
    }
    assert(station.size() > 60 && rf.size() == 31);

    // every HA name of a station row / radio key is an entity key of the old code
    int haStation = 0, haRf = 0;
    for (int i = 0; i < SK_COUNT; i++) {
        const char* n = onName(OB_HA, OCL_STATION, COMP_STATION[i].key);
        if (!n) continue;
        haStation++;
        if (!station.count(n)) { fprintf(stderr, "station %s: HA key %s was not announced by the old code\n", COMP_STATION[i].key, n); return 1; }
    }
    for (int i = 0; i < VK_COUNT; i++) {
        const char* n = onName(OB_HA, OCL_RADIO, RF_KEYS[i].key);
        if (!n) continue;
        haRf++;
        if (!rf.count(n)) { fprintf(stderr, "radio %s: HA key %s was not announced by the old ha_rf\n", RF_KEYS[i].key, n); return 1; }
        // two radio keys never share an entity key
        for (int j = i + 1; j < VK_COUNT; j++) { const char* m = onName(OB_HA, OCL_RADIO, RF_KEYS[j].key); assert(!m || strcmp(n, m)); }
    }
    assert(haStation >= 40 && haRf >= 17);

    // the telemetry field exists for every radio key and every station row but solar; Loxone shares the telemetry names.
    // solar (W/m² of the light sensors), pm4 and leak only feed the pool; no existing output names them
    for (int i = 0; i < VK_COUNT; i++) {
        if (i == VK_SOLAR || i == VK_PM4 || i == VK_LEAK) { assert(!onName(OB_MQTT, OCL_RADIO, RF_KEYS[i].key) && !onName(OB_HA, OCL_RADIO, RF_KEYS[i].key)); continue; }
        assert(onName(OB_MQTT, OCL_RADIO, RF_KEYS[i].key) && onName(OB_LOXONE, OCL_RADIO, RF_KEYS[i].key) == onName(OB_MQTT, OCL_RADIO, RF_KEYS[i].key));
    }
    for (int i = 0; i < SK_COUNT; i++) assert((onName(OB_MQTT, OCL_STATION, COMP_STATION[i].key) != nullptr) == (i != SK_SOLAR && i != SK_SUN && i != SK_WIND_RUN));   // the base rows of the counters have no wire name
    // spot checks of names that must never change (topics, fields, lines of an existing install)
    assert(!strcmp(onName(OB_MQTT, OCL_STATION, "qnh"), "pressureQnh") && !strcmp(onName(OB_INFLUX, OCL_STATION, "qnh"), "pressure_sea"));
    assert(!strcmp(onName(OB_INFLUX, OCL_RADIO, "lux"), "illuminance") && !strcmp(onName(OB_MQTT, OCL_RADIO, "moist"), "soilMoisturePct"));
    assert(!strcmp(onName(OB_HA, OCL_STATION, "rain.today"), "rain_today") && !strcmp(onName(OB_HA, OCL_RADIO, "strikes"), "lightning_count"));
    assert(!onName(OB_INFLUX, OCL_STATION, "dew") && !onName(OB_METRICS, OCL_STATION, "vpd") && !onName(OB_HA, OCL_RADIO, "battv"));
    // nothing named: pool values, computed values, board values, unknown keys
    assert(!onName(OB_MQTT, OCL_OTHER, "temp") && !onName(OB_MQTT, OCL_BOARD, "sky") && !onName(OB_MQTT, OCL_STATION, "nope") && !onName(OB_MQTT, OCL_RADIO, nullptr));
    assert(mdOutDefault(OB_MQTT, OCL_STATION, "temp") && !mdOutDefault(OB_MQTT, OCL_OTHER, "temp"));
    assert(obByKey("loxone") == OB_LOXONE && obByKey("ha") == OB_HA && obByKey("nope") < 0 && obMask(OB_METRICS) == 8 && OB_LEGACY == 15 && OB_ALL == 31);
    // the reverse lookup of the entity keys
    assert(onStationRowOfHa("rain_today") == SK_RAIN_DAY && onStationRowOfHa("light") == SK_LUX && onStationRowOfHa("cpu_temp") < 0 && onStationRowOfHa(nullptr) < 0);
    assert(!strcmp(onRadioKeyOfHa("light"), "lux") && !strcmp(onRadioKeyOfHa("lightning_distance"), "lightning_km") && !onRadioKeyOfHa("rssi") && !onRadioKeyOfHa(nullptr));
    for (int i = 0; i < SK_COUNT; i++) { const char* n = onName(OB_HA, OCL_STATION, COMP_STATION[i].key); if (n) assert(onStationRowOfHa(n) == i); }
    for (int i = 0; i < VK_COUNT; i++) { const char* n = onName(OB_HA, OCL_RADIO, RF_KEYS[i].key); if (n) assert(!strcmp(onRadioKeyOfHa(n), RF_KEYS[i].key)); }
    // the form field of the selection: ob_<output>_<owner 7>_<key>
    { int b; std::string o, k;
      assert(obParseField("ob_mqtt_L3F9A2C_soil_moisture", b, o, k) && b == OB_MQTT && o == "L3F9A2C" && k == "soil_moisture");
      assert(obParseField("ob_loxone_station_rain_year", b, o, k) && b == OB_LOXONE && o == "station" && k == "rain_year");
      assert(!obParseField("ob_nope_L3F9A2C_temp", b, o, k) && !obParseField("ob_mqtt_L3F9A2C", b, o, k) && !obParseField("ob_mqtt_L3F9A2Cx_temp", b, o, k) &&
             !obParseField("vo_L3F9A2C_temp", b, o, k) && !obParseField("ob_mqtt_L3F9A2C_", b, o, k) && !obParseField(nullptr, b, o, k)); }
    // board values by the entry: the bare key is ambiguous (duty, volt), the entry is not
    assert(!strcmp(onBoardName(OB_HA, btIndexOfChip(AIR_SCD41), "co2"), "co2") && !strcmp(onBoardName(OB_HA, btIndexOfPcb(BT_PCB_HEATER), "duty"), "heater_duty"));
    assert(!strcmp(onBoardName(OB_HA, btIndexOfPcb(BT_PCB_FAN), "duty"), "fan_duty") && !strcmp(onBoardName(OB_HA, btIndexOfPcb(BT_PCB_BATTERY), "volt"), "battery"));
    assert(!strcmp(onBoardName(OB_HA, btIndexOfPcb(BT_PCB_UVINPUT), "volt"), "uv_sensor_volts") && !strcmp(onBoardName(OB_HA, btIndexOfProbe(1), "temp"), "ds18b20_1"));
    assert(!onBoardName(OB_HA, btIndexOfChip(AIR_BME280), "temp") && !onBoardName(OB_HA, btIndexOfPcb(BT_PCB_HEATER), "rpm") && !onBoardName(OB_MQTT, btIndexOfChip(AIR_SCD41), "co2"));
    {
        int idx[2]; const char* key = nullptr;
        assert(onBoardOfHa("dc_voltage", idx, &key) == 2 && !strcmp(key, "volt") && idx[0] == btIndexOfChip(AIR_INA219) && idx[1] == btIndexOfChip(AIR_INA226));
        assert(onBoardOfHa("heater_duty", idx, &key) == 1 && idx[0] == btIndexOfPcb(BT_PCB_HEATER) && !strcmp(key, "duty") && onBoardOfHa("temp", idx, &key) == 0);
        for (int i = 0; i < BT_COUNT; i++)   // every named board value is found again from its entity key
            for (const char* k : { "temp", "sky", "cloud", "co2", "volt", "amps", "watts", "ain1", "ain2", "ain3", "ain4", "pulses", "pulses_total", "wind", "gust", "dir", "duty", "rpm", "batt_v", "batt_a", "pv_w", "yield_kwh", "soc", "load_a" }) {
                const char* n = onBoardName(OB_HA, i, k);
                if (n) { int found = onBoardOfHa(n, idx, &key); assert(found >= 1 && !strcmp(key, k) && (idx[0] == i || (found == 2 && idx[1] == i))); }
            }
    }
    puts("out names ok");
    return 0;
}
