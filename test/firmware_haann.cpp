// The stored set of announced Home Assistant entities (src/ha_announced.cpp): topics, add / drop, the blob round trip, the cap, and the
// conversion bookkeeping (the old keys are erased only after the first successful save of the new form).
#include "ha_announced.h"
#include "views.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "psram.h"
#include <vector>

void* bigAlloc(size_t n) { return malloc(n); }
static std::vector<uint8_t> blob;
static bool failSave = false;
static int saves = 0;
size_t haAnnLoadBlob(uint8_t* out, size_t cap) { if (blob.size() > cap) return 0; if (!blob.empty()) memcpy(out, blob.data(), blob.size()); return blob.size(); }
bool haAnnSaveBlob(const uint8_t* d, size_t n) { if (failSave) return false; blob.assign(d, d + n); saves++; return true; }

static HaAnn mk(uint8_t kind, const char* owner, const char* key, uint8_t flags = 0)
{
    HaAnn a; a.kind = kind; a.flags = flags;
    snprintf(a.owner, sizeof a.owner, "%s", owner); snprintf(a.key, sizeof a.key, "%s", key);
    return a;
}

int main()
{
    char t[160];
    haAnnTopic(t, sizeof t, "n1", mk(HAK_NODE, "", "wind_speed"));
    assert(!strcmp(t, "homeassistant/sensor/n1/wind_speed/config"));
    haAnnTopic(t, sizeof t, "n1", mk(HAK_NODE, "", "alarm_1", HAF_BINARY));
    assert(!strcmp(t, "homeassistant/binary_sensor/n1/alarm_1/config"));
    haAnnTopic(t, sizeof t, "n1", mk(HAK_NODE, "", "firmware", HAF_UPDATE));
    assert(!strcmp(t, "homeassistant/update/n1/firmware/config"));
    haAnnTopic(t, sizeof t, "n1", mk(HAK_RF, "L3F9A2C", "battery", HAF_BINARY));
    assert(!strcmp(t, "homeassistant/binary_sensor/n1/rf_L3F9A2C_battery/config"));
    haAnnTopic(t, sizeof t, "n1", mk(HAK_VALUE, "L3F9A2C", "soil_moisture"));
    assert(!strcmp(t, "homeassistant/sensor/n1/val_L3F9A2C_soil_moisture/config"));

    blob.clear(); haAnnResetForTest(true);
    assert(!haAnnConverted(HAK_NODE) && haAnnCount(HAK_RF) == 0 && haAnnSave());   // nothing changed: no write
    assert(saves == 0);
    assert(haAnnAdd(mk(HAK_RF, "L3F9A2C", "temp")) && haAnnAdd(mk(HAK_RF, "L3F9A2C", "temp")) && haAnnCount(HAK_RF) == 1);   // once
    assert(haAnnAdd(mk(HAK_VALUE, "L3F9A2C", "temp")) && haAnnAdd(mk(HAK_NODE, "", "temp", HAF_SEEN)));
    assert(haAnnHas(mk(HAK_RF, "L3F9A2C", "temp")) && haAnnHasOwner(HAK_VALUE, "L3F9A2C") && !haAnnHasOwner(HAK_RF, "L111111"));
    haAnnMarkConverted(HAK_NODE);

    // the save never touches the old keys (cmOldKeysCommit() does, once "haann" is stored: config_oldkeys.h)
    failSave = true;
    assert(!haAnnSave());
    failSave = false;
    assert(haAnnSave() && saves == 1);
    assert(haAnnSave() && saves == 1);   // unchanged: nothing written
    haAnnMarkConverted(HAK_RF);
    assert(haAnnSave());

    // a restart: the same set, with flags and the converted bits
    haAnnResetForTest(false);
    assert(haAnnConverted(HAK_NODE) && haAnnConverted(HAK_RF) && !haAnnConverted(HAK_VALUE));
    HaAnn a;
    assert(haAnnCount(HAK_RF) == 1 && haAnnCount(HAK_NODE) == 1 && haAnnAt(HAK_NODE, 0, a) && (a.flags & HAF_SEEN) && !strcmp(a.key, "temp"));
    assert(!haAnnAt(HAK_NODE, 1, a));

    // drop, drop by owner; a legacy radio ID (8 hex digits) is a full owner
    assert(haAnnAdd(mk(HAK_RF, "9000342B", "*")) && haAnnHasOwner(HAK_RF, "9000342B"));
    haAnnDrop(mk(HAK_RF, "L3F9A2C", "temp"));
    assert(!haAnnHas(mk(HAK_RF, "L3F9A2C", "temp")) && haAnnHasOwner(HAK_VALUE, "L3F9A2C"));
    haAnnDropOwner(HAK_RF, "9000342B");
    assert(haAnnCount(HAK_RF) == 0);

    // the cap: refused, nothing breaks
    blob.clear(); haAnnResetForTest(true);
    int added = 0;
    for (int i = 0; i < HA_ANN_MAX + 5; i++) { char k[24]; snprintf(k, sizeof k, "v%d", i); added += haAnnAdd(mk(HAK_VALUE, "L3F9A2C", k)) ? 1 : 0; }
    assert(added == HA_ANN_MAX && haAnnSave());
    haAnnResetForTest(false);
    assert(haAnnCount(HAK_VALUE) == HA_ANN_MAX);
    // a blob of an unknown layout is ignored
    blob.assign(10, 0xFF);
    haAnnResetForTest(false);
    assert(haAnnCount(HAK_VALUE) == 0 && !haAnnConverted(HAK_NODE));
    // views (step 4e/5): the view is part of the identity; the blob stays version 1 until an entry has one (the previous firmware reads it)
    blob.clear(); haAnnResetForTest(true);
    assert(haAnnAdd(mk(HAK_VALUE, "L3F9A2C", "rain")) && haAnnSave());
    const uint8_t v1 = blob[0];
    HaAnn vw = mk(HAK_VALUE, "L3F9A2C", "rain");
    vw.view = VW_TODAY;
    assert(!haAnnHas(vw) && haAnnAdd(vw) && haAnnHas(vw) && haAnnCount(HAK_VALUE) == 2 && haAnnSave());
    assert(v1 == 1 && blob[0] == 2);
    char topic[160];
    haAnnTopic(topic, sizeof topic, "node1", vw);
    assert(!strcmp(topic, "homeassistant/sensor/node1/val_L3F9A2C_rain_today/config"));
    haAnnResetForTest(false);
    assert(haAnnCount(HAK_VALUE) == 2 && haAnnHas(vw) && haAnnHas(mk(HAK_VALUE, "L3F9A2C", "rain")));
    HaAnn r0, r1;
    assert(haAnnAt(HAK_VALUE, 0, r0) && haAnnAt(HAK_VALUE, 1, r1) && r0.view == 0 && r1.view == VW_TODAY);
    haAnnDrop(vw);
    assert(haAnnHas(mk(HAK_VALUE, "L3F9A2C", "rain")) && !haAnnHas(vw) && haAnnSave() && blob[0] == 1);   // no view left: version 1 again
    puts("haann ok");
    return 0;
}
