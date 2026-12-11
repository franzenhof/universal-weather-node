#include "config_migrate.h"
#include "value_ref.h"
#include <stdio.h>
#include <string.h>

namespace {
// The field a key stood for in the radio table: its fixed key, quantity and kind (what the value now means).
struct Field { const char* key; uint8_t quantity; uint8_t kind; int station; };
const Field FIELDS[VF_COUNT] = {
    /* VF_TEMP */ { "temp",  VQ_TEMPERATURE,  VKIND_MEASUREMENT, SV_TEMP },
    /* VF_HUM  */ { "hum",   VQ_HUMIDITY,     VKIND_MEASUREMENT, SV_HUM },
    /* VF_PRESS*/ { "press", VQ_PRESSURE,     VKIND_MEASUREMENT, SV_PRESS },
    /* VF_WIND */ { "wind",  VQ_WIND_SPEED,   VKIND_WIND_SPEED,  -1 },
    /* VF_GUST */ { "gust",  VQ_WIND_SPEED,   VKIND_WIND_SPEED,  -1 },
    /* VF_DIR  */ { "dir",   VQ_NUMBER,       VKIND_DIRECTION,   -1 },
    /* VF_RAIN */ { "rain",  VQ_PRECIPITATION, VKIND_COUNTER,    -1 },
    /* VF_UV   */ { "uv",    VQ_UV_INDEX,     VKIND_MEASUREMENT, SV_UV },
    /* VF_LUX  */ { "lux",   VQ_ILLUMINANCE,  VKIND_MEASUREMENT, SV_LIGHT },
};
}

int cmNetSlots(const CmNetSlotV2 in[NET_SLOTS], NetSlotCfg out[NET_SLOTS], CmNetValue vals[CM_NET_VALUES_MAX], char* notes, size_t notesLen)
{
    int n = 0;
    if (notes && notesLen) notes[0] = '\0';
    for (int i = 0; i < NET_SLOTS; i++) {
        const CmNetSlotV2& o = in[i];
        NetSlotCfg& c = out[i];
        c = NetSlotCfg();
        c.type = o.type; c.format = o.format; c.freshMin = o.freshMin; c.pollSec = o.pollSec;
        memcpy(c.addr, o.addr, sizeof c.addr);
        c.addr[sizeof c.addr - 1] = '\0';
        if (o.format == NET_FMT_TTN) { c.ttn = o.ttn; continue; }
        if (o.format != NET_FMT_JSON && o.format != NET_FMT_PLAIN) continue;   // "Universal Weather Node": no keys
        bool multi = false;
        for (int f = 0; f < VF_COUNT; f++) {
            char key[33];
            memcpy(key, o.key[f], 32);
            key[32] = '\0';
            if (!key[0]) continue;
            const char* text = key;
            if (o.format == NET_FMT_PLAIN) {   // the key is the rest of the topic below the prefix: the new key is its last level
                const char* slash = strrchr(key, '/');
                if (slash) { text = slash + 1; multi = true; }
            }
            CmNetValue& v = vals[n];
            v.slot = (uint8_t)i; v.field = (uint8_t)f;
            strlcpy(v.from, FIELDS[f].key, sizeof v.from);
            if (!vpMakeKey(text, v.to)) continue;
            n++;
        }
        if (multi && notes && notesLen) {
            const size_t at = strlen(notes);
            snprintf(notes + at, notesLen - at, "network sensor %d: a plain topic with several levels is not received by the new subscription (%s/+): put the levels into the prefix\n", i + 1, c.addr);
        }
    }
    return n;
}

void cmNetMeta(const CmNetValue* vals, int n, const LogicalSensorTable& t, ValueMetaTable& vm)
{
    for (int i = 0; i < n; i++) {
        const int e = lsFindBySourceId(t, netSensorId(vals[i].slot));
        if (e < 0) continue;
        const Field& f = FIELDS[vals[i].field];
        const char* iid = t[e].internalId;
        vmSetQuantity(vm, iid, vals[i].to, f.quantity);
        vmSetKind(vm, iid, vals[i].to, f.kind);
        for (int b = 0; b < OB_COUNT; b++) if (OB_LEGACY & (1u << b)) vmSetOutBit(vm, iid, vals[i].to, (OutBit)b, true);
    }
}

int cmNetStationRefs(const CmNetValue* vals, int n, const LogicalSensorTable& t, char refs[SV_COUNT][SV_REF_LEN])
{
    int changed = 0;
    for (int sv = 0; sv < SV_COUNT; sv++) {
        ValueRef r;
        if (!vrParse(refs[sv], r) || r.kind != VR_SENSOR) continue;
        const int e = lsFindByInternalId(t, r.internalId);
        const int slot = e < 0 ? -1 : netSlotOfId(t[e].sourceId);
        if (slot < 0) continue;
        for (int i = 0; i < n; i++) {
            if (vals[i].slot != slot || FIELDS[vals[i].field].station != sv) continue;
            snprintf(refs[sv], SV_REF_LEN, "@%s.%s", r.internalId, vals[i].to);
            changed++;
            break;
        }
    }
    return changed;
}
