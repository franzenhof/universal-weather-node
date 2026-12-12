// Home Assistant discovery of the selected values (src/value_ha.cpp).
#include "Arduino.h"
#include "value_ha.h"
#include "ha_announced.h"
#include "view_meta.h"
#include "globals.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct Msg { std::string topic, payload; bool retain; };
static std::vector<Msg> sentMsgs;
static bool failNext = false;
static bool pub(const char* t, const char* p, size_t len, bool r, void*)
{
    if (failNext) { failNext = false; return false; }
    sentMsgs.push_back({t, std::string(p, len), r});
    return true;
}

static OutValue mk(const char* id, const char* sensor, const char* key, uint8_t q)
{
    OutValue v{};
    snprintf(v.internalId, sizeof v.internalId, "%s", id);
    snprintf(v.sensor, sizeof v.sensor, "%s", sensor);
    snprintf(v.key, sizeof v.key, "%s", key);
    v.quantity = q; v.has = true; v.v = 1.5f;
    return v;
}

int main()
{
    const VhOut o{"node1", "My Node", "4.0", "uwn/node1/data", "uwn/node1/status", pub, nullptr};
    char topic[160];
    vhConfigTopic(topic, sizeof topic, "node1", "L3F9A2C", "soil_moisture");
    assert(!strcmp(topic, "homeassistant/sensor/node1/val_L3F9A2C_soil_moisture/config"));

    OutValue a = mk("L3F9A2C", "pflanze1", "soil_moisture", VQ_SOIL_MOISTURE);
    std::string j;
    assert(vhConfigJson(j, o, a));
    assert(j.find("\"unique_id\":\"node1_val_L3F9A2C_soil_moisture\"") != std::string::npos);
    assert(j.find("\"name\":\"pflanze1 soil_moisture\"") != std::string::npos);
    assert(j.find("\"state_class\":\"measurement\"") != std::string::npos);
    assert(j.find("\"state_topic\":\"uwn/node1/data\"") != std::string::npos);
    assert(j.find("['pflanze1']") != std::string::npos && j.find("['soil_moisture']") != std::string::npos);
    assert(j.find("\"device_class\":\"moisture\"") != std::string::npos);
    printf("%s\n", j.c_str());
    // plain number: no unit, no device class
    OutValue n = mk("L3F9A2C", "pflanze1", "foo", VQ_NUMBER);
    assert(vhConfigJson(j, o, n) && j.find("device_class") == std::string::npos);
    assert(!vhConfigJson(j, o, mk("", "x", "y", VQ_NUMBER)));

    // announce with a budget, then nothing again
    OutValue sel[3] = {a, n, mk("L111111", "h48", "temp", VQ_TEMPERATURE)};
    vhConnected();
    assert(vhPoll(o, sel, 3, 2) == 2 && sentMsgs.size() == 2 && sentMsgs[0].retain);
    assert(vhPoll(o, sel, 3, 2) == 1 && sentMsgs.size() == 3);
    assert(vhPoll(o, sel, 3, 2) == 0 && sentMsgs.size() == 3);
    // the 3 announced values are stored: after a restart (RAM forgotten, the stored set read again) a value that is no longer selected is
    // removed - also one whose sensor is gone from the tables (here: nothing selected at all)
    sentMsgs.clear();
    vhConnected();
    haAnnResetForTest(false);
    assert(haAnnCount(HAK_VALUE) == 3);
    assert(vhPoll(o, sel, 1, 4) == 3 && sentMsgs.size() == 3);   // sel[0] announced again (the RAM list is empty), the other two removed
    assert(sentMsgs[0].payload.empty() && sentMsgs[0].topic == "homeassistant/sensor/node1/val_L3F9A2C_foo/config");
    assert(haAnnCount(HAK_VALUE) == 1);
    // a failed publish is retried
    haAnnResetForTest(true);
    sentMsgs.clear();
    vhConnected();
    failNext = true;
    assert(vhPoll(o, sel, 1, 4) == 0);
    assert(vhPoll(o, sel, 1, 4) == 1);
    // rename of the sensor: re-announced with the new name, same topic
    sentMsgs.clear();
    sel[0] = mk("L3F9A2C", "neu", "soil_moisture", VQ_SOIL_MOISTURE);
    assert(vhPoll(o, sel, 1, 4) == 1 && sentMsgs[0].payload.find("neu soil_moisture") != std::string::npos);
    // deselected: cleared with an empty retained payload (not budget limited), once
    sentMsgs.clear();
    assert(vhPoll(o, sel, 0, 0) == 1 && sentMsgs[0].payload.empty() && sentMsgs[0].retain
           && sentMsgs[0].topic == "homeassistant/sensor/node1/val_L3F9A2C_soil_moisture/config");
    assert(vhPoll(o, sel, 0, 0) == 0);
    // reconnect: all again
    sentMsgs.clear();
    vhPoll(o, sel, 1, 4);
    vhConnected();
    assert(vhPoll(o, sel, 1, 4) == 1);
    // ---- views (view_meta.h): an entity of their own, announced and removed by (owner, key, view) ----
    haAnnResetForTest(true);
    vhConnected();
    sentMsgs.clear();
    vhConfigTopic(topic, sizeof topic, "node1", "L3F9A2C", "rain", VW_TODAY);
    assert(!strcmp(topic, "homeassistant/sensor/node1/val_L3F9A2C_rain_today/config"));
    auto view = [&](const char* key, ViewId v, uint8_t q) { OutValue x = mk("L3F9A2C", "garten", key, q); x.view = v; return x; };
    OutValue today = view("rain", VW_TODAY, VQ_PRECIPITATION);
    assert(vhConfigJson(j, o, today));
    assert(j.find("\"unique_id\":\"node1_val_L3F9A2C_rain_today\"") != std::string::npos && j.find("\"name\":\"garten rain today\"") != std::string::npos);
    assert(j.find("['views']") != std::string::npos && j.find("['today']") != std::string::npos);
    assert(j.find("\"state_class\":\"total_increasing\"") != std::string::npos && j.find("\"device_class\":\"precipitation\"") != std::string::npos);
    const struct { ViewId v; const char* stateClass; const char* devClass; } RULES[] = {
        { VW_TOTAL, "total_increasing", nullptr }, { VW_WEEK, "total_increasing", nullptr }, { VW_YEAR, "total_increasing", nullptr },
        { VW_DELTA, "measurement", nullptr }, { VW_RATE, "measurement", nullptr }, { VW_1H, "measurement", nullptr },
        { VW_AVG1H, "measurement", nullptr }, { VW_MAX_TODAY, "measurement", nullptr }, { VW_TREND3H, "measurement", nullptr },
        { VW_YESTERDAY, nullptr, nullptr }, { VW_LAST, nullptr, "timestamp" }, { VW_AGE, nullptr, "duration" } };
    for (const auto& r : RULES) {
        assert(vhConfigJson(j, o, view("rain", r.v, VQ_NUMBER)));
        assert(r.stateClass ? j.find(std::string("\"state_class\":\"") + r.stateClass + "\"") != std::string::npos : j.find("state_class") == std::string::npos);
        assert(r.devClass ? j.find(std::string("\"device_class\":\"") + r.devClass + "\"") != std::string::npos : j.find("device_class") == std::string::npos);
    }
    assert(vhConfigJson(j, o, view("rain", VW_AGE, VQ_NUMBER)) && j.find("\"unit_of_measurement\":\"s\"") != std::string::npos && j.find("\"entity_category\":\"diagnostic\"") != std::string::npos);
    assert(vhConfigJson(j, o, view("rain", VW_LAST, VQ_NUMBER)) && j.find("timestamp_custom") != std::string::npos);
    {   // 4.1.1: the unit follows the device units (the number in values{} is converted the same way, out_filter.cpp)
        OutValue t = mk("L3F9A2C", "garten", "temp", VQ_TEMPERATURE);
        assert(vhConfigJson(j, o, t) && j.find("\"unit_of_measurement\":\"\xC2\xB0" "C\"") != std::string::npos);
        gCfg.unitSystem = 1;
        assert(vhConfigJson(j, o, t) && j.find("\"unit_of_measurement\":\"\xC2\xB0" "F\"") != std::string::npos);
        OutValue p = mk("L3F9A2C", "garten", "press", VQ_PRESSURE);
        assert(vhConfigJson(j, o, p) && j.find("\"unit_of_measurement\":\"inHg\"") != std::string::npos && j.find("\"suggested_display_precision\":2") != std::string::npos);
        OutValue h = mk("L3F9A2C", "garten", "hum", VQ_HUMIDITY);
        assert(vhConfigJson(j, o, h) && j.find("\"unit_of_measurement\":\"%\"") != std::string::npos);
        assert(vhConfigJson(j, o, view("temp", VW_TREND3H, VQ_NUMBER)) && j.find("unit_of_measurement") == std::string::npos);   // a difference: no scale
        t.v = 20.0f;
        assert(outShown(t, gCfg) > 67.99f && outShown(t, gCfg) < 68.01f && outShown(h, gCfg) == h.v);
        gCfg.unitSystem = 0;
        assert(outShown(t, gCfg) == 20.0f);
    }
    OutValue bad = view("rain", (ViewId)200, VQ_NUMBER);
    assert(!vhConfigJson(j, o, bad));
    // the value and two of its views are three entities
    OutValue vsel[3] = { mk("L3F9A2C", "garten", "rain", VQ_PRECIPITATION), today, view("rain", VW_YEAR, VQ_PRECIPITATION) };
    assert(vhPoll(o, vsel, 3, 10) == 3 && sentMsgs.size() == 3 && vhPoll(o, vsel, 3, 10) == 0);
    assert(sentMsgs[1].topic == "homeassistant/sensor/node1/val_L3F9A2C_rain_today/config");
    // the stored set tells them apart; after a restart one view deselected is removed alone
    haAnnResetForTest(false);
    assert(haAnnCount(HAK_VALUE) == 3);
    sentMsgs.clear();
    vhConnected();
    assert(vhPoll(o, vsel, 2, 10) == 3);   // two announced again (RAM list empty), the year view removed
    assert(sentMsgs[0].payload.empty() && sentMsgs[0].topic == "homeassistant/sensor/node1/val_L3F9A2C_rain_year/config");
    assert(haAnnCount(HAK_VALUE) == 2);
    // the view's name changed its sensor name: re-announced; the bare value keeps its own announcement
    sentMsgs.clear();
    vsel[1].sensor[0] = 'G';
    assert(vhPoll(o, vsel, 2, 10) == 1 && sentMsgs[0].topic == "homeassistant/sensor/node1/val_L3F9A2C_rain_today/config");
    // a counter value itself counts up
    assert(vhConfigJson(j, o, mk("L3F9A2C", "garten", "rain", VQ_PRECIPITATION)) && j.find("\"state_class\":\"measurement\"") != std::string::npos);
    printf("ok\n");
    return 0;
}
