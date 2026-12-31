#include "out_fields_run.h"
#include "globals.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "sources.h"
#include "value_read.h"
#include <string.h>

namespace {
// The sensor has the key: a value in the pool (value_read.h vrdPeek(), a stale one too).
bool hasKey(uint32_t id, VrdKey k) { float v; bool fresh; return vrdPeek(id, RF_KEYS[k].key, v, fresh); }

// The n-th ★ sensor (in ★ order) that fits the rule: the soil temperature by the sensor's family (receiver state), the others by
// the values it has.
bool autoFits(uint8_t rule, uint32_t id)
{
    switch (rule) {
        case OA_SOIL:  { bool soil = false; rfWith(id, [&](const RfSensorReading& r) { soil = rfIsSoilTempSensor(r); }); return soil; }
        case OA_LEAF:  return hasKey(id, VK_LEAF);
        case OA_AIR:   return hasKey(id, VK_PM25);
        case OA_SNOW:  return hasKey(id, VK_DIST);
        case OA_MOIST: return hasKey(id, VK_MOIST);
        case OA_LIGHTNING: return hasKey(id, VK_STRIKES);
        default:       return false;
    }
}
} // namespace

uint32_t ofAutoRfId(uint8_t rule, int n)
{
    int seen = 0;
    const int stars = lsMineCount();
    for (int k = 0; k < stars; k++) {
        const uint32_t id = rfIdAt(rfSensorIndexForSlot(k));
        if (id && autoFits(rule, id) && seen++ == n) return id;
    }
    return 0;
}

bool ofAutoRead(uint8_t rule, int n, const char* key, float& v)
{
    if (!key || !key[0]) return false;
    const uint32_t id = ofAutoRfId(rule, n);
    uint32_t age;
    return id && vrdRead(id, key, v, age);
}

bool ofReadValueRef(const char* ref, const PhLive* live, float& v)
{
    if (!ref || !ref[0]) return false;
    if (!strncmp(ref, "station.", 8) && !live) return false;
    PhValue o;
    if (!phLiveLookup(ref, o, const_cast<PhLive*>(live)) || o.kind == PK_TEXT) return false;
    v = o.v;
    return true;
}

bool ofSensorState(const char* internalId, OfSensorState st, float& v, bool reportedOnly)
{
    LogicalSensor e;   // the logical sensor's current radio ID (lsensors.h; copied under its lock)
    const uint32_t rid = internalId && internalId[0] && lsGetByInternalId(internalId, e) ? e.sourceId : 0;
    RfBox sBox; RfSensorReading& s = *sBox;
    if (!rid || !rfReadById(rid, s)) return false;   // a JSON network sensor has no entry: no state
    const bool alive = !(s.staleMask & RF_VAL_ANY) && millis() - s.lastMs <= rfFreshMs(s);
    if (st == OSS_BATTERY_LOW) {
        if (reportedOnly && (s.proto == RF_PROTO_REST || s.proto == RF_PROTO_MQTT)) return false;
        v = s.batteryOk ? 0 : 1;
        return alive;
    }
    const ReceptionVerdict rx = rfReceptionOf(s);   // unknown (no interval yet, silent): no value
    v = rx.percent;
    return rx.known;
}

bool ofRefSensor(const char* ref, char iid[LS_INTERNAL_ID_LEN + 1])
{
    iid[0] = '\0';
    if (!ref || !ref[0]) return false;
    if (ref[0] == '@') {
        const char* dot = strchr(ref, '.');
        const size_t n = dot ? (size_t)(dot - ref - 1) : strlen(ref + 1);
        if (n != LS_INTERNAL_ID_LEN) return false;
        memcpy(iid, ref + 1, n);
        iid[n] = '\0';
        return true;
    }
    if (strncmp(ref, "station.", 8)) return false;
    char base[VP_KEY_LEN];   // the row without its view ("wind.avg10m" -> "wind"); the rain counter's base row is "rain.delta"
    strlcpy(base, ref + 8, sizeof base);
    if (char* d = strchr(base, '.')) *d = '\0';
    if (!strcmp(base, "rain")) strlcpy(base, "rain.delta", sizeof base);
    char key[VP_KEY_LEN];
    return srcStationValueRef(base, iid, key) && iid[0];
}

bool ofReadRef(int target, int field, const char* ref, const PhLive* live, float& v)
{
    const OfTable t = ofFields(target);
    if (field < 0 || field >= t.n || !ref || !ref[0]) return false;
    const OfField& f = t.f[field];
    if (f.flags & OFF_STATUS) {   // ref = the field's own sensor or, for `auto`, its source field's reference (ofStatusRef)
        char iid[LS_INTERNAL_ID_LEN + 1];
        return ofRefSensor(ref, iid) && ofSensorState(iid, (f.flags & OFF_STATUS_RX) ? OSS_RECEPTION_PCT : OSS_BATTERY_LOW, v, true);
    }
    bool ok = false;
    if (!strcmp(ref, "auto")) {
        ok = ofAutoRead(f.autoRule, f.autoN, ofSensorKey(target, field), v);
    } else {
        char name[VR_TEXT_MAX + 16];
        if (!strncmp(ref, "station.", 8)) {
            if (!live) return false;
            strlcpy(name, ref, sizeof name);
        } else if (strlen(ref) == 1 + LS_INTERNAL_ID_LEN) {   // a bare sensor: the field's natural value
            const char* k = ofSensorKey(target, field);
            if (!k[0]) return false;
            snprintf(name, sizeof name, "%s.%s", ref, k);
        } else {
            strlcpy(name, ref, sizeof name);
        }
        ok = ofReadValueRef(name, live, v);
    }
    if (ok && (f.flags & OFF_SNOW)) {
        float cm;
        ok = extraSnowDepthCm(gCfg.extraSnowZeroMm, (unsigned)(v < 0 ? 0 : v), cm);
        if (ok) v = cm;
    }
    return ok;
}

void ofReadTarget(int target, const OutRefs& refs, const PhLive* live, WxFieldVals& vals)
{
    const OfTable t = ofFields(target);
    vals = WxFieldVals();
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) {
        char ref[VR_TEXT_MAX];
        ofRefOf(refs, target, i, ref, sizeof ref);
        vals.has[i] = ofReadRef(target, i, ref, live, vals.v[i]);
    }
}

void ofReadFeed(int target, const char (*refs)[VR_TEXT_MAX], const PhLive* live, OfFeed* feed)
{
    const OfTable t = ofFields(target);
    for (int i = 0; i < OF_FIELDS_MAX; i++) feed[i] = OfFeed();
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) {
        const char* ref = refs[i];
        if (!ref[0]) continue;
        OfFeed& d = feed[i];
        d.use = true;
        d.has = ofReadRef(target, i, ref, live, d.v);
        const char* fb = ofFallbackRef(target, i, ref);
        if (fb) {
            d.fb = true;
            d.fbMode = t.f[i].window;
            d.hasFb = ofReadRef(target, i, fb, live, d.fv);
        } else {
            d.mode = ofWindowOf(target, i, ref);
        }
    }
}

void ofApplyFeed(int target, const OfFeed* feed, FieldWindowFb* wins)
{
    const OfTable t = ofFields(target);
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) {
        const OfFeed& d = feed[i];
        if (!d.use) continue;
        if (d.fb) fwFeedFb(wins[i], d.fbMode, d.has, d.v, d.hasFb, d.fv);
        else if (d.has) fwAdd(wins[i].primary, d.mode, d.v);
    }
}

bool ofWindowsEmpty(int target, const FieldWindowFb* wins)
{
    const OfTable t = ofFields(target);
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) if (wins[i].primary.n || wins[i].fallback.n) return false;
    return true;
}

void ofClearWindows(int target, FieldWindowFb* wins)
{
    const OfTable t = ofFields(target);
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) fwClearFb(wins[i]);
}

bool ofTakeWindows(int target, FieldWindowFb* wins, WxFieldVals& vals)
{
    const OfTable t = ofFields(target);
    vals = WxFieldVals();
    const bool any = !ofWindowsEmpty(target, wins);
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) vals.has[i] = fwValueFb(wins[i], vals.v[i]);
    ofClearWindows(target, wins);
    return any;
}
