#include "pv_topics.h"
#include "globals.h"
#include "station_table.h"
#include "computed.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

namespace {
constexpr int    PV_MAX = 192;       // remembered topics (a value is 1 or 2); more are still published, but not cleared again
constexpr size_t PV_TOPIC = 112;
enum : uint8_t { K_META = 0, K_VALUE = 1 };
struct Entry {
    char     topic[PV_TOPIC];
    uint32_t hash;                   // of the meta payload (0 = publish again)
    uint8_t  kind;
    bool     seen;
    OutValue id;                     // what the topic belongs to (for PvOut::selected)
};
Entry* tab = nullptr;
int    n = 0;
bool   allocTried = false;

bool ensure()
{
    if (!tab && !allocTried) { allocTried = true; tab = static_cast<Entry*>(bigAlloc(sizeof(Entry) * PV_MAX)); }
    return tab != nullptr;
}

uint32_t fnv(const char* s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    return h ? h : 1;
}

Entry* find(const char* topic)
{
    for (int i = 0; i < n; i++) if (!strcmp(tab[i].topic, topic)) return &tab[i];
    return nullptr;
}

Entry* add(const char* topic, uint8_t kind, const OutValue& v)
{
    if (strlen(topic) >= PV_TOPIC || n >= PV_MAX) return nullptr;
    Entry* e = &tab[n++];
    snprintf(e->topic, PV_TOPIC, "%s", topic);
    e->hash = 0; e->kind = kind; e->seen = true; e->id = v;
    return e;
}

// The tail of the topic after the branch: "station/<key>" or "sensors/<custom ID>/<key>[/<view>]"
void tail(char* out, size_t len, const OutValue& v)
{
    if (v.station) snprintf(out, len, "station/%s", v.key);
    else if (v.view != VW_NONE) snprintf(out, len, "sensors/%s/%s/%s", v.sensor, v.key, viewName((ViewId)v.view));
    else snprintf(out, len, "sensors/%s/%s", v.sensor, v.key);
}
}  // namespace

void pvValueTopic(char* out, size_t len, const char* prefix, const OutValue& v)
{
    char t[96];
    tail(t, sizeof t, v);
    snprintf(out, len, "%s/%s", prefix, t);
}

void pvMetaTopic(char* out, size_t len, const char* prefix, const OutValue& v)
{
    char t[96];
    tail(t, sizeof t, v);
    snprintf(out, len, "%s/meta/%s", prefix, t);
}

bool pvMetaJson(char* out, size_t len, const OutValue& v)
{
    uint8_t kind;
    if (v.station) {   // the station rows carry their legacy key in the walk of the outputs
        int row = stKeyIndexLegacy(v.key);
        if (row < 0) row = stKeyIndex(v.key);
        kind = row >= 0 ? COMP_STATION[row].kind : (uint8_t)VKIND_MEASUREMENT;
    } else kind = vmKind(v.internalId, v.key);
    const bool direction = kind == VKIND_DIRECTION && v.view == VW_NONE;
    const uint8_t q = v.quantity < VQ_COUNT ? v.quantity : (uint8_t)VQ_NUMBER;
    const ViewDef& vd = viewDef((ViewId)v.view);
    const bool time = v.view != VW_NONE && vd.result == VWR_TIME;
    char name[LS_CUSTOM_ID_MAX + VP_KEY_LEN + VIEW_NAME_MAX + 3];
    if (v.view == VW_NONE) snprintf(name, sizeof name, "%s %s", v.sensor, v.key);
    else snprintf(name, sizeof name, "%s %s %s", v.sensor, v.key, viewName((ViewId)v.view));
    JsonDocument doc;
    doc["name"] = name;
    const char* unit = time ? "s" : direction ? "\xC2\xB0" : outUnitLabel(q, gCfg);
    if (unit[0]) doc["unit"] = unit;
    doc["quantity"] = VP_QUANTITIES[q].key;
    doc["type"] = "number";
    if (!time) {
        if (direction) { doc["min"] = 0; doc["max"] = 360; }
        else if (q == VQ_HUMIDITY || q == VQ_PERCENT || q == VQ_SOIL_MOISTURE) { doc["min"] = 0; doc["max"] = 100; }
    }
    if (doc.overflowed()) return false;
    return measureJson(doc) < len && serializeJson(doc, out, len) < len;
}

void pvBegin()
{
    for (int i = 0; i < n; i++) tab[i].seen = false;
}

void pvValue(const PvOut& o, const OutValue& v, bool perValue, bool retain)
{
    char topic[192], payload[24];
    pvValueTopic(topic, sizeof topic, o.prefix, v);
    snprintf(payload, sizeof payload, v.view != VW_NONE && viewDef((ViewId)v.view).result == VWR_TIME ? "%.0f" : "%g", (double)outShown(v, gCfg));   // an epoch in full
    o.publish(topic, payload, strlen(payload), retain, o.ctx);
    const bool track = ensure();
    if (retain && track && strlen(topic) < PV_TOPIC) {
        Entry* e = find(topic);
        if (!e) e = add(topic, K_VALUE, v);
        if (e) e->seen = true;
    }
    if (!perValue) return;
    char meta[256], json[256];
    pvMetaTopic(meta, sizeof meta, o.prefix, v);
    if (!pvMetaJson(json, sizeof json, v)) return;
    Entry* e = track && strlen(meta) < PV_TOPIC ? find(meta) : nullptr;
    const uint32_t h = fnv(json);
    if (e) { e->seen = true; if (e->hash == h) return; }
    if (!o.publish(meta, json, strlen(json), true, o.ctx)) return;
    if (!e && track) e = add(meta, K_META, v);
    if (e) e->hash = h;
}

void pvEnd(const PvOut& o, bool perValue, bool retain)
{
    for (int i = 0; i < n;) {
        Entry& e = tab[i];
        const bool wanted = e.kind == K_META ? perValue : retain;
        if (wanted && (e.seen || (o.selected && o.selected(e.id, o.ctx)))) { i++; continue; }
        if (!o.publish(e.topic, "", 0, true, o.ctx)) { i++; continue; }   // retried next cycle
        tab[i] = tab[n - 1];
        n--;
    }
}

void pvConnected()
{
    for (int i = 0; i < n; i++) tab[i].hash = 0;
}

int pvTrackedForTest() { return n; }
void pvResetForTest() { n = 0; }
