// One topic per value + meta topics (src/pv_topics.cpp).
#include "Arduino.h"
#include "pv_topics.h"
#include "globals.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct Msg { std::string topic, payload; bool retain; };
static std::vector<Msg> sent;
static bool pub(const char* t, const char* p, size_t len, bool r, void*) { sent.push_back({t, std::string(p, len), r}); return true; }

static OutValue mk(const char* sensor, const char* key, uint8_t q, float v, bool station = false)
{
    OutValue o{};
    snprintf(o.internalId, sizeof o.internalId, "%s", station ? "station" : "L3F9A2C");
    snprintf(o.sensor, sizeof o.sensor, "%s", sensor);
    snprintf(o.key, sizeof o.key, "%s", key);
    o.quantity = q; o.has = true; o.v = v; o.station = station; o.view = VW_NONE;
    return o;
}
static std::vector<std::string> selectedSet;   // "sensor/key" still selected
static bool sel(const OutValue& v, void*)
{
    std::string k = std::string(v.sensor) + "/" + v.key;
    for (auto& x : selectedSet) if (x == k) return true;
    return false;
}
static const Msg* find(const char* topic)
{
    for (auto& m : sent) if (m.topic == topic) return &m;
    return nullptr;
}
static void cycle(const PvOut& o, const std::vector<OutValue>& items, bool perValue, bool retain)
{
    pvBegin();
    if (perValue) for (auto& i : items) pvValue(o, i, perValue, retain);
    pvEnd(o, perValue, perValue && retain);
}

int main()
{
    const PvOut o{"uwn/n1", pub, nullptr, sel};
    selectedSet = {"garden/temp", "garden/hum"};
    OutValue t = mk("garden", "temp", VQ_TEMPERATURE, 21.5f);
    OutValue h = mk("garden", "hum", VQ_HUMIDITY, 55);
    OutValue st = mk("station", "temp", VQ_TEMPERATURE, 20, true);
    char tp[160];
    pvValueTopic(tp, sizeof tp, "uwn/n1", t);  assert(!strcmp(tp, "uwn/n1/sensors/garden/temp"));
    pvValueTopic(tp, sizeof tp, "uwn/n1", st); assert(!strcmp(tp, "uwn/n1/station/temp"));
    pvMetaTopic(tp, sizeof tp, "uwn/n1", t);   assert(!strcmp(tp, "uwn/n1/meta/sensors/garden/temp"));
    pvMetaTopic(tp, sizeof tp, "uwn/n1", st);  assert(!strcmp(tp, "uwn/n1/meta/station/temp"));

    char js[256];
    assert(pvMetaJson(js, sizeof js, t));
    printf("%s\n", js);
    assert(!strcmp(js, "{\"name\":\"garden temp\",\"unit\":\"\xC2\xB0\x43\",\"quantity\":\"temperature\",\"type\":\"number\"}"));
    assert(pvMetaJson(js, sizeof js, h) && strstr(js, "\"min\":0,\"max\":100"));

    // first cycle: values not retained, meta retained
    pvResetForTest();
    std::vector<OutValue> items{t, h};
    cycle(o, items, true, false);
    assert(find("uwn/n1/sensors/garden/temp") && !find("uwn/n1/sensors/garden/temp")->retain && find("uwn/n1/sensors/garden/temp")->payload == "21.5");
    assert(find("uwn/n1/meta/sensors/garden/temp")->retain && find("uwn/n1/meta/sensors/garden/hum"));
    assert(sent.size() == 4 && pvTrackedForTest() == 2);
    // second cycle: values again, meta only once
    sent.clear();
    cycle(o, items, true, false);
    assert(sent.size() == 2);
    // a new connection: meta again
    pvConnected(); sent.clear();
    cycle(o, items, true, false);
    assert(sent.size() == 4);
    // unit switch: the meta of the temperature changes (and the value)
    sent.clear();
    gCfg.unitSystem = 1;
    cycle(o, items, true, false);
    assert(sent.size() == 3);
    assert(find("uwn/n1/meta/sensors/garden/temp")->payload.find("\xC2\xB0""F") != std::string::npos);
    gCfg.unitSystem = 0;
    // a silent value (no number: not in the walk, but still selected) keeps its meta, however long
    for (int i = 0; i < 10; i++) { sent.clear(); cycle(o, {t}, true, false); assert(!find("uwn/n1/meta/sensors/garden/hum")); }
    assert(pvTrackedForTest() == 2);
    // deselected: cleared with an empty retained message
    selectedSet = {"garden/temp"};
    sent.clear();
    cycle(o, {t}, true, false);
    const Msg* m = find("uwn/n1/meta/sensors/garden/hum");
    assert(m && m->payload.empty() && m->retain);
    assert(pvTrackedForTest() == 1);
    // rename: the old topic is cleared, the new one published
    OutValue t2 = mk("bed", "temp", VQ_TEMPERATURE, 1);
    selectedSet = {"bed/temp"};   // the old custom ID is gone
    sent.clear(); cycle(o, {t2}, true, false);
    assert(find("uwn/n1/meta/sensors/garden/temp") && find("uwn/n1/meta/sensors/garden/temp")->payload.empty());
    // retained values on: published retained and remembered; switched off: cleared at once
    sent.clear();
    cycle(o, {t2}, true, true);
    assert(find("uwn/n1/sensors/bed/temp")->retain && pvTrackedForTest() == 2);
    sent.clear();
    cycle(o, {t2}, true, false);
    m = find("uwn/n1/sensors/bed/temp");
    assert(m && !m->retain);   // the live value, not retained
    bool cleared = false;
    for (auto& x : sent) cleared = cleared || (x.topic == "uwn/n1/sensors/bed/temp" && x.payload.empty() && x.retain);
    assert(cleared && pvTrackedForTest() == 1);
    // option off: meta cleared at once, no value topics
    sent.clear();
    cycle(o, {t2}, false, false);
    assert(sent.size() == 1 && sent[0].topic == "uwn/n1/meta/sensors/bed/temp" && sent[0].payload.empty() && pvTrackedForTest() == 0);
    printf("ok\n");
    return 0;
}
