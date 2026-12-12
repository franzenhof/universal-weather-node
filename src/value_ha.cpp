#include "value_ha.h"
#include "ha_entities.h"
#include "ha_announced.h"
#include "value_meta.h"
#include "view_meta.h"
#include "value_out.h"
#include "globals.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>
#include <vector>

void vhEntityKey(char* out, size_t len, const char* key, ViewId view)
{
    if (view == VW_NONE) snprintf(out, len, "%s", key);
    else snprintf(out, len, "%s_%s", key, viewName(view));
}

void vhConfigTopic(char* out, size_t len, const char* clientId, const char* internalId, const char* key, ViewId view)
{
    char ek[48];
    vhEntityKey(ek, sizeof ek, key, view);
    snprintf(out, len, "homeassistant/sensor/%s/val_%s_%s/config", clientId, internalId, ek);
}

bool vhConfigJson(std::string& out, const VhOut& o, const OutValue& v)
{
    if (!v.internalId[0] || !v.sensor[0] || !v.key[0] || v.quantity >= VQ_COUNT) return false;
    const VpQuantityInfo& q = VP_QUANTITIES[v.quantity];
    const ViewId view = (ViewId)v.view;
    if (view != VW_NONE && (view >= VW_COUNT || !viewName(view)[0])) return false;
    const ViewHa vha = viewDef(view).ha;
    char uid[112], ek[48], name[LS_CUSTOM_ID_MAX + VP_KEY_LEN + VIEW_NAME_MAX + 3], tpl[240];
    vhEntityKey(ek, sizeof ek, v.key, view);
    haUniqueKey(uid, sizeof uid, HID_VALUE, o.clientId, v.internalId, ek);
    if (view == VW_NONE) snprintf(name, sizeof name, "%s %s", v.sensor, v.key);
    else snprintf(name, sizeof name, "%s %s %s", v.sensor, v.key, viewName(view));
    // bracket access: "values" is also a dict method in the template engine; a missing value reads as unknown
    if (view == VW_NONE)
        snprintf(tpl, sizeof tpl, "{{ ((value_json['values'] | default({}))['%s'] | default({}))['%s'] | default(None) }}",
                 v.sensor, v.key);
    else if (vha == VWH_TIMESTAMP)   // an epoch: HA wants an ISO 8601 time with its zone; 0 / missing reads as unknown
        snprintf(tpl, sizeof tpl, "{%% set t = ((((value_json['views'] | default({}))['%s'] | default({}))['%s'] | default({}))['%s'] | default(0)) %%}"
                 "{{ (t | int | timestamp_custom('%%Y-%%m-%%dT%%H:%%M:%%S+00:00', false)) if t else None }}",
                 v.sensor, v.key, viewName(view));
    else
        snprintf(tpl, sizeof tpl, "{{ (((value_json['views'] | default({}))['%s'] | default({}))['%s'] | default({}))['%s'] | default(None) }}",
                 v.sensor, v.key, viewName(view));
    JsonDocument doc;
    doc["name"] = name;
    doc["unique_id"] = uid;
    doc["state_topic"] = o.stateTopic;
    doc["value_template"] = tpl;
    if (vha == VWH_TIMESTAMP) doc["device_class"] = "timestamp";
    else if (vha == VWH_DURATION) { doc["device_class"] = "duration"; doc["unit_of_measurement"] = "s"; doc["entity_category"] = "diagnostic"; }
    else {
        const char* unit = outUnitLabel(v.quantity, gCfg);   // the number in values{} is in the device units (out_filter.h)
        if (unit[0]) doc["unit_of_measurement"] = unit;
        if (q.haClass) doc["device_class"] = q.haClass;
    }
    // the value itself of a counter counts up (a reset is a new cycle for HA); a view by its own rule (views.h)
    const bool counter = view == VW_NONE && !v.station && vmKind(v.internalId, v.key) == VKIND_COUNTER;
    const char* stateClass = view == VW_NONE ? (counter ? "total_increasing" : "measurement")
                           : vha == VWH_TOTAL_INCREASING ? "total_increasing" : vha == VWH_MEASUREMENT ? "measurement" : nullptr;
    if (stateClass) doc["state_class"] = stateClass;
    if (vha != VWH_TIMESTAMP && vha != VWH_DURATION) {   // inches / inHg need two decimals
        const UnitId u = unitDefault(q.kind, gCfg);
        doc["suggested_display_precision"] = (u == UNIT_IN || u == UNIT_INHG) && q.decimals < 2 ? 2 : q.decimals;
    }
    doc["availability_topic"] = o.availTopic;
    doc["payload_available"] = "online";
    doc["payload_not_available"] = "offline";
    JsonObject d = doc["device"].to<JsonObject>();
    d["identifiers"].to<JsonArray>().add(o.clientId);
    d["name"] = o.deviceName;
    d["manufacturer"] = "DIY";
    d["model"] = "Universal Weather Node";
    d["sw_version"] = o.swVersion;
    if (doc.overflowed()) return false;
    out.clear();
    serializeJson(doc, out);
    return true;
}

namespace {
// What the node announced in this connection (to re-announce a value whose name or quantity changed); what was announced at all is the
// stored set (ha_announced.h: kind VALUE, owner = the internal ID, key = the value), which also survives a restart.
struct Announced {
    char internalId[LS_INTERNAL_ID_LEN + 1];
    char key[VP_KEY_LEN];
    uint8_t view;
    char sensor[LS_CUSTOM_ID_MAX + 1];   // the name the config carries
    uint8_t quantity;
};
std::vector<Announced> announced;

HaAnn annOf(const char* internalId, const char* key, uint8_t view)
{
    HaAnn a;
    a.kind = HAK_VALUE;
    a.view = view;
    snprintf(a.owner, sizeof a.owner, "%s", internalId);
    snprintf(a.key, sizeof a.key, "%s", key);
    return a;
}
}

void vhConnected() { announced.clear(); }

int vhPoll(const VhOut& o, const OutValue* sel, int n, int budget)
{
    int sent = 0;
    // removals: a stored value that is not selected (any more: deselected, its sensor or value deleted) - also after a restart
    HaAnn st;
    for (int k = 0; haAnnAt(HAK_VALUE, k, st);) {
        bool wanted = false;
        for (int i = 0; i < n && !wanted; i++) wanted = !strcmp(sel[i].internalId, st.owner) && !strcmp(sel[i].key, st.key) && sel[i].view == st.view;
        if (wanted) { k++; continue; }
        char topic[160];
        vhConfigTopic(topic, sizeof topic, o.clientId, st.owner, st.key, (ViewId)st.view);
        if (!o.publish(topic, "", 0, true, o.ctx)) { k++; continue; }   // retried on the next poll
        sent++;
        haAnnDrop(st);   // the next entry is at index k now
        for (size_t j = 0; j < announced.size(); j++)
            if (!strcmp(announced[j].internalId, st.owner) && !strcmp(announced[j].key, st.key) && announced[j].view == st.view) { announced.erase(announced.begin() + (long)j); break; }
    }
    for (int i = 0; i < n && budget > 0; i++) {
        int at = -1;
        for (size_t k = 0; k < announced.size() && at < 0; k++)
            if (!strcmp(sel[i].internalId, announced[k].internalId) && !strcmp(sel[i].key, announced[k].key) && sel[i].view == announced[k].view) at = (int)k;
        if (at >= 0 && !strcmp(announced[at].sensor, sel[i].sensor) && announced[at].quantity == sel[i].quantity) continue;
        std::string json;
        char topic[160];
        if (!vhConfigJson(json, o, sel[i])) continue;
        vhConfigTopic(topic, sizeof topic, o.clientId, sel[i].internalId, sel[i].key, (ViewId)sel[i].view);
        budget--;
        haAnnAdd(annOf(sel[i].internalId, sel[i].key, sel[i].view));   // remembered before the config goes out
        if (!o.publish(topic, json.c_str(), json.size(), true, o.ctx)) continue;
        sent++;
        Announced a;
        snprintf(a.internalId, sizeof a.internalId, "%s", sel[i].internalId);
        snprintf(a.key, sizeof a.key, "%s", sel[i].key);
        a.view = sel[i].view;
        snprintf(a.sensor, sizeof a.sensor, "%s", sel[i].sensor);
        a.quantity = sel[i].quantity;
        if (at >= 0) announced[at] = a; else announced.push_back(a);
    }
    haAnnSave();
    return sent;
}
