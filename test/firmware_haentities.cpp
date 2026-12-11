// The Home Assistant tables (src/ha_entities.cpp): every station row Home Assistant had an entity for is in the node's table once, the
// unique IDs are the ones of the old code (test/fixtures/unify/ha_ids.txt), templates and units as the discovery wrote them by hand.
#include "ha_entities.h"
#include "out_names.h"
#include "station_table.h"
#include "globals.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

int main()
{
    // the station rows with an HA name (out_names.h) = the station rows of HA_NODE, each once
    std::set<int> rows;
    for (int i = 0; i < HA_NODE_COUNT; i++) {
        const HaNodeEntity& e = HA_NODE[i];
        assert(haNodeKey(e) && haNodeField(e) && e.name);
        if (e.row < 0) { assert(e.key && e.field); continue; }
        assert(!e.key && !e.field && e.row < SK_COUNT);
        assert(rows.insert(e.row).second);
    }
    for (int r = 0; r < SK_COUNT; r++)
        assert((onName(OB_HA, OCL_STATION, COMP_STATION[r].key) != nullptr) == (rows.count(r) == 1));
    // keys unique across the node's device
    std::set<std::string> keys;
    for (int i = 0; i < HA_NODE_COUNT; i++) assert(keys.insert(haNodeKey(HA_NODE[i])).second);
    for (int i = 0; i < HA_SYSTEM_COUNT; i++) assert(HA_SYSTEM[i].row < 0 && keys.insert(haNodeKey(HA_SYSTEM[i])).second);

    // the unique IDs of the old code
    std::ifstream f("test/fixtures/unify/ha_ids.txt");
    assert(f);
    std::string line;
    int n = 0;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string kind, key;
        ls >> kind >> key;
        char id[96];
        if (kind == "station") { haUniqueKey(id, sizeof id, HID_NODE, "garden-node", nullptr, key.c_str()); assert(id == "garden-node_" + key); }
        else { assert(kind == "rf"); haUniqueKey(id, sizeof id, HID_RF, "garden-node", "L3F9A2C", key.c_str()); assert(id == "garden-node_rf_L3F9A2C_" + key); }
        n++;
    }
    assert(n > 80);
    char id[96];
    haUniqueKey(id, sizeof id, HID_VALUE, "garden-node", "L3F9A2C", "soil_moisture");
    assert(!strcmp(id, "garden-node_val_L3F9A2C_soil_moisture"));   // value_ha.h
    assert(haIdHash("a") == 0xE40C292Cu && haIdHash("") == 2166136261u);

    // templates and units
    char t[160];
    haTemplate(t, sizeof t, HT_PLAIN, "i2c.skyTemp");
    assert(!strcmp(t, "{{ value_json.i2c.skyTemp | default(None) }}"));
    haTemplate(t, sizeof t, HT_NESTED, "wind2.speed");
    assert(!strcmp(t, "{{ (value_json.wind2 | default({})).speed | default(None) }}"));
    haTemplate(t, sizeof t, HT_FLAG, "warnings.frost");
    assert(!strcmp(t, "{{ 'ON' if value_json.warnings is defined and value_json.warnings.frost else 'OFF' }}"));
    gCfg.unitSystem = 0;
    assert(!strcmp(haUnitText(HU_TDELTA), "K") && !strcmp(haUnitText(HU_KMMI), "km") && !haUnitText(HU_NONE));
    gCfg.unitSystem = 1;
    assert(!strcmp(haUnitText(HU_TDELTA), "\xC2\xB0" "F") && !strcmp(haUnitText(HU_MFT), "ft"));
    gCfg.unitSystem = 0;
    printf("Firmware haentities regressions passed.\n");
    return 0;
}
