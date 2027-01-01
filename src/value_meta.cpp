#include "value_meta.h"
#include <math.h>
#include "board_table.h"
#include "storage_layout.h"
#include "value_read.h"
#include "computed.h"
#include "net_sensor.h"
#include "station_table.h"
#include <string.h>
#include <stdlib.h>
#include <new>
#include <atomic>
#include "psram.h"
#include "units.h"
#include "reset_in_place.h"

// ---- the node's table (value_meta.h): file-static, in the PSRAM when there is one ----
namespace {
ValueMetaTable* allocNode()
{
    void* p = bigAlloc(sizeof(ValueMetaTable));   // PSRAM (internal RAM without)
    if (!p) p = malloc(sizeof(ValueMetaTable));
    if (!p) abort();   // 2 KB at first use
    return new (p) ValueMetaTable();
}
ValueMetaTable& node() { static ValueMetaTable* const t = allocNode(); return *t; }   // thread-safe first use
std::atomic<uint32_t> gGen(1);
}
#ifdef UWN_HOST_TEST_ACCESS
ValueMetaTable& vmTestTable() { return node(); }
#endif
void vmWithTableImpl(VmViewFn fn, void* ctx) { TablesGuard g; fn(node(), ctx); }
void vmEditImpl(VmEditFn fn, void* ctx)      { TablesGuard g; fn(node(), ctx); gGen++; }
uint32_t vmGen()                              { return gGen; }
void vmTouch()                                { gGen++; }
void vmSnapshotTable(ValueMetaTable& out)    { TablesGuard g; out = node(); }
void vmReplace(const ValueMetaTable& t)      { TablesGuard g; node() = t; gGen++; }

// computed_run.cpp; weak defaults for the host tests without it
__attribute__((weak)) bool compValueQuantity(uint32_t, const char*, uint8_t&) { return false; }
__attribute__((weak)) bool compValueKind(uint32_t, const char*, uint8_t&) { return false; }

const char* const VALUE_KIND_KEYS[VKIND_COUNT] = { "measurement", "counter", "direction", "wind_speed" };

int vmKindByKey(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < VKIND_COUNT; i++) if (!strcmp(key, VALUE_KIND_KEYS[i])) return i;
    return -1;
}

// Board sensors' value keys and what they measure (the keys of board_table.h btFieldValid()).
static uint8_t boardKeyQuantity(const char* key)
{
    if (!strcmp(key, "temp") || !strcmp(key, "sky")) return VQ_TEMPERATURE;
    if (!strcmp(key, "hum")) return VQ_HUMIDITY;
    if (!strcmp(key, "press")) return VQ_PRESSURE;
    if (!strcmp(key, "lux")) return VQ_ILLUMINANCE;
    if (!strcmp(key, "cloud")) return VQ_PERCENT;
    if (!strcmp(key, "co2")) return VQ_CO2;
    if (!strcmp(key, "volt")) return VQ_VOLTAGE;
    if (!strcmp(key, "amps")) return VQ_CURRENT;
    if (!strcmp(key, "watts")) return VQ_POWER;
    if (!strcmp(key, "uv")) return VQ_UV_INDEX;
    if (!strcmp(key, "wind") || !strcmp(key, "gust")) return VQ_WIND_SPEED;   // the 2nd wind sensor (m/s)
    if (!strcmp(key, "duty") || !strcmp(key, "soc")) return VQ_PERCENT;       // heater / fan duty, Victron state of charge
    if (!strcmp(key, "batt_v")) return VQ_VOLTAGE;
    if (!strcmp(key, "batt_a") || !strcmp(key, "load_a")) return VQ_CURRENT;
    if (!strcmp(key, "pv_w")) return VQ_POWER;
    return VQ_NUMBER;   // ain1..4: the unit is the analog input's own setting
}

namespace {
bool isStation(const char* internalId) { return internalId && !strcmp(internalId, VM_STATION); }

// A value key of the table: a pool key (vpMakeKey form), or - for the station - a row key, which is "<base>.<view>" for a named view.
bool vmKeyOk(const char* internalId, const char* key)
{
    if (!key) return false;
    if (isStation(internalId) && stKeyIndex(key) >= 0) return true;
    char k[VP_KEY_LEN];
    return vpMakeKey(key, k) && !strcmp(k, key);
}
bool validOwner(const char* internalId) { return isStation(internalId) || lsIsInternalId(internalId); }
}

uint8_t vmDefaultQuantity(const char* internalId, const char* key)
{
    if (!internalId || !key) return VQ_NUMBER;
    if (isStation(internalId)) { const CompStationValue* sv = compStationFind(key); return sv ? sv->quantity : (uint8_t)VQ_NUMBER; }
    LogicalSensor e;
    if (!lsGetByInternalId(internalId, e)) return VQ_NUMBER;
    if (lsIsBoard(e)) return boardKeyQuantity(key);
    uint8_t q;
    if (compValueQuantity(e.sourceId, key, q)) return q;   // a computed value's meaning is part of its definition
    uint8_t nk;
    if (netValueMeta(e.sourceId, key, q, nk)) return q;     // another node's value (network format "Universal Weather Node")
    return vrdFixedQuantity(key);   // a ★ sensor's fixed fields have their meaning; every other value is a number
}

uint8_t vmDefaultKind(const char* internalId, const char* key)
{
    if (!internalId || !key) return VKIND_MEASUREMENT;
    if (isStation(internalId)) { const CompStationValue* sv = compStationFind(key); return sv ? sv->kind : (uint8_t)VKIND_MEASUREMENT; }
    LogicalSensor e;
    if (!lsGetByInternalId(internalId, e) || lsIsBoard(e)) return VKIND_MEASUREMENT;
    return vmDefaultKindOf(e, key);
}

uint8_t vmDefaultKindOf(const LogicalSensor& e, const char* key)
{
    if (!key || lsIsBoard(e)) return VKIND_MEASUREMENT;
    uint8_t k, q;
    if (compValueKind(e.sourceId, key, k)) return k;
    if (netValueMeta(e.sourceId, key, q, k)) return k;
    return vrdIsFixedKey(key) ? vrdFixedKind(key) : (uint8_t)VKIND_MEASUREMENT;
}

uint8_t vmKindOf(const LogicalSensor& e, const char* key)
{
    TablesGuard g;
    const int i = vmFind(node(), e.internalId, key);
    return i >= 0 && node().e[i].kind ? node().e[i].kind : vmDefaultKindOf(e, key);
}

int vmFind(const ValueMetaTable& t, const char* internalId, const char* key)
{
    if (!internalId || !key) return -1;
    for (int i = 0; i < t.n; i++) if (!strcmp(t.e[i].internalId, internalId) && !strcmp(t.e[i].key, key)) return i;
    return -1;
}

uint8_t vmKind(const char* internalId, const char* key)
{
    TablesGuard g;
    const int i = vmFind(node(), internalId, key);
    return i >= 0 && node().e[i].kind ? node().e[i].kind : vmDefaultKind(internalId, key);
}

uint8_t vmQuantity(const char* internalId, const char* key)
{
    TablesGuard g;
    const int i = vmFind(node(), internalId, key);
    return i >= 0 ? node().e[i].quantity : vmDefaultQuantity(internalId, key);
}

OutClass vmClassOf(const char* internalId, const char* key)
{
    if (isStation(internalId)) return OCL_STATION;
    LogicalSensor e;
    if (!internalId || !lsGetByInternalId(internalId, e)) return OCL_OTHER;
    if (lsIsBoard(e)) return OCL_BOARD;
    return key && vrdIsFixedKey(key) && (e.sourceId & 0xFF000000UL) != COMP_ID_BASE ? OCL_RADIO : OCL_OTHER;
}

bool vmDefaultOut(const char* internalId, const char* key, OutBit b)
{
    const OutClass cl = vmClassOf(internalId, key);
    LogicalSensor e;
    if (cl == OCL_BOARD && key && lsGetByInternalId(internalId, e)) return onBoardName(b, btIndexOfTableId(e.sourceId), key) != nullptr;   // by the entry, not the bare key
    return mdOutDefault(b, cl, key);
}

bool vmOutOnIn(const ValueMetaTable& t, const char* internalId, const char* key, OutBit b)
{
    if (internalId && !strcmp(internalId, VM_STATION) && stBaseOnlyKey(key)) return false;   // no number of its own (a stored flag is ignored)
    const int i = vmFind(t, internalId, key);
    if (i >= 0 && (t.e[i].outSet & (1u << b))) return (t.e[i].outMask & (1u << b)) != 0;
    return vmDefaultOut(internalId, key, b);
}

bool vmOutOn(const char* internalId, const char* key, OutBit b)
{
    TablesGuard g;
    return vmOutOnIn(node(), internalId, key, b);
}

bool vmOutExplicit(const char* internalId, const char* key, OutBit b)
{
    TablesGuard g;
    if (internalId && !strcmp(internalId, VM_STATION) && stBaseOnlyKey(key)) return false;
    const int i = vmFind(node(), internalId, key);
    return i >= 0 && (node().e[i].outSet & node().e[i].outMask & (1u << b));
}

bool vmOut(const char* internalId, const char* key)
{
    TablesGuard g;
    const int i = vmFind(node(), internalId, key);
    return i >= 0 && (node().e[i].outSet & node().e[i].outMask) != 0;
}

namespace {
// An entry that says nothing the defaults do not say is removed.
bool entryIsDefault(const ValueMeta& m)
{
    return m.outSet == 0 && m.kind == 0 && m.inUnit == 0 && m.corrF == 1.0f && m.corrO == 0.0f && m.quantity == vmDefaultQuantity(m.internalId, m.key);
}
// The entry of (id, key) - created when there is room. nullptr = full.
ValueMeta* entryFor(ValueMetaTable& t, const char* internalId, const char* key)
{
    int at = vmFind(t, internalId, key);
    if (at < 0) {
        if (t.n >= VM_MAX) return nullptr;
        at = t.n++;
        t.e[at] = ValueMeta();
        snprintf(t.e[at].internalId, sizeof(t.e[at].internalId), "%s", internalId);   // not memcpy: the text may be shorter
        snprintf(t.e[at].key, sizeof(t.e[at].key), "%s", key);                        // than the field (read past its end)
        t.e[at].quantity = vmDefaultQuantity(internalId, key);
    }
    return &t.e[at];
}
void dropIfDefault(ValueMetaTable& t, const char* internalId, const char* key)
{
    const int i = vmFind(t, internalId, key);
    if (i < 0 || !entryIsDefault(t.e[i])) return;
    for (int j = i; j + 1 < t.n; j++) t.e[j] = t.e[j + 1];
    t.e[--t.n] = ValueMeta();
}
}

bool vmSet(ValueMetaTable& t, const char* internalId, const char* key, uint8_t quantity, bool out)
{
    if (!validOwner(internalId) || !vmKeyOk(internalId, key) || quantity >= VQ_COUNT) return false;
    ValueMeta* m = vmFind(t, internalId, key) >= 0 ? &t.e[vmFind(t, internalId, key)] : nullptr;
    uint16_t set = m ? m->outSet : 0, mask = m ? m->outMask : 0;
    for (int b = 0; b < OB_COUNT; b++) {
        if (!(OB_LEGACY & (1u << b))) continue;
        if (out) { set |= 1u << b; mask |= 1u << b; }
        else if (vmDefaultOut(internalId, key, (OutBit)b)) { set |= 1u << b; mask &= (uint16_t)~(1u << b); }   // default on: decided off
        else { set &= (uint16_t)~(1u << b); mask &= (uint16_t)~(1u << b); }
    }
    if (!m && quantity == vmDefaultQuantity(internalId, key) && !set) return true;   // nothing to remember
    if (!m) { m = entryFor(t, internalId, key); if (!m) return false; }
    m->quantity = quantity; m->outSet = set; m->outMask = mask;
    dropIfDefault(t, internalId, key);
    return true;
}

bool vmSetQuantity(ValueMetaTable& t, const char* internalId, const char* key, uint8_t quantity)
{
    if (!validOwner(internalId) || !vmKeyOk(internalId, key) || quantity >= VQ_COUNT) return false;
    if (vmFind(t, internalId, key) < 0 && quantity == vmDefaultQuantity(internalId, key)) return true;   // nothing to remember
    ValueMeta* m = entryFor(t, internalId, key);
    if (!m) return false;
    m->quantity = quantity;
    dropIfDefault(t, internalId, key);
    return true;
}

bool vmSetCorr(ValueMetaTable& t, const char* internalId, const char* key, float factor, float offset)
{
    if (!validOwner(internalId) || !vmKeyOk(internalId, key) || !isfinite(factor) || !isfinite(offset) || factor == 0.0f) return false;
    if (vmFind(t, internalId, key) < 0 && factor == 1.0f && offset == 0.0f) return true;   // nothing to remember
    ValueMeta* m = entryFor(t, internalId, key);
    if (!m) return false;
    m->corrF = factor; m->corrO = offset;
    dropIfDefault(t, internalId, key);
    return true;
}

void vmGetCorr(const char* internalId, const char* key, float& factor, float& offset)
{
    factor = 1.0f; offset = 0.0f;
    TablesGuard g;
    const int i = vmFind(node(), internalId, key);
    if (i >= 0) { factor = node().e[i].corrF; offset = node().e[i].corrO; }
}

float vmCorrect(const char* internalId, const char* key, float v)
{
    float f, o;
    vmGetCorr(internalId, key, f, o);
    if (f == 1.0f && o == 0.0f) return v;
    const float c = v * f + o;
    // a direction stays on the circle (an offset is the vane's mounting) - for every path: radio, board, network
    return strcmp(key, "dir") ? c : c - 360.0f * floorf(c / 360.0f);
}

bool vmCorrectedAtSource(const char* internalId, const char* key)
{
    LogicalSensor e;
    if (!internalId || !key || !lsGetByInternalId(internalId, e)) return false;
    if (lsIsBoard(e) || netSlotOfId(e.sourceId) >= 0) return true;          // the pool write corrects every value of these
    if (compSlotOfId(e.sourceId) >= 0) return false;                         // computed: its formulas are its own
    // the radio keys the receiver corrects (rf_sensors_data.cpp rfStoreValues(): not the strike counter)
    for (const char* k : { "temp", "hum", "press", "wind", "gust", "dir", "rain", "uv", "lux", "moist", "leaf", "pm1", "pm25", "pm10", "co2",
                           "dist", "ec", "battv", "supercap", "lightning_km", "solar", "pm4" })
        if (!strcmp(key, k)) return true;
    return false;
}

float vmCorrectOwner(uint32_t sourceId, const char* key, float v)
{
    LogicalSensor e;
    return lsGetBySourceId(sourceId, e) ? vmCorrect(e.internalId, key, v) : v;   // the sensor's lock is released before the table's
}

uint8_t vmInUnit(const char* internalId, const char* key)
{
    TablesGuard g;
    const int i = vmFind(node(), internalId, key);
    return i >= 0 ? node().e[i].inUnit : 0;
}

bool vmSetKind(ValueMetaTable& t, const char* internalId, const char* key, uint8_t kind)
{
    if (!validOwner(internalId) || !vmKeyOk(internalId, key) || kind >= VKIND_COUNT) return false;
    if (kind == vmDefaultKind(internalId, key)) kind = 0;   // the default: nothing to remember
    if (vmFind(t, internalId, key) < 0 && !kind) return true;
    ValueMeta* m = entryFor(t, internalId, key);
    if (!m) return false;
    m->kind = kind;
    dropIfDefault(t, internalId, key);
    return true;
}

bool vmSetInUnit(ValueMetaTable& t, const char* internalId, const char* key, uint8_t unit)
{
    if (!validOwner(internalId) || !vmKeyOk(internalId, key) || unit > UNIT_INHG) return false;
    if (vmFind(t, internalId, key) < 0 && !unit) return true;
    ValueMeta* m = entryFor(t, internalId, key);
    if (!m) return false;
    m->inUnit = unit;
    dropIfDefault(t, internalId, key);
    return true;
}

bool vmSetOutBit(ValueMetaTable& t, const char* internalId, const char* key, OutBit b, bool on)
{
    if (!validOwner(internalId) || !vmKeyOk(internalId, key) || b >= OB_COUNT) return false;
    const bool def = vmDefaultOut(internalId, key, b);
    const int i = vmFind(t, internalId, key);
    if (i < 0 && on == def) return true;   // nothing to remember
    ValueMeta* m = entryFor(t, internalId, key);
    if (!m) return false;
    if (on == def) { m->outSet &= (uint16_t)~(1u << b); m->outMask &= (uint16_t)~(1u << b); }
    else { m->outSet |= (uint16_t)(1u << b); if (on) m->outMask |= (uint16_t)(1u << b); else m->outMask &= (uint16_t)~(1u << b); }
    dropIfDefault(t, internalId, key);
    return true;
}

bool vmMove(ValueMetaTable& t, const char* internalId, const char* from, const char* to)
{
    const int i = vmFind(t, internalId, from);
    if (i < 0 || !vmKeyOk(internalId, to) || vmFind(t, internalId, to) >= 0) return false;
    strlcpy(t.e[i].key, to, sizeof(t.e[i].key));
    return true;
}

int vmResetOut(ValueMetaTable& t, uint16_t bits)
{
    int changed = 0;
    for (int i = 0; i < t.n; ) {
        ValueMeta& m = t.e[i];
        if (m.outSet & bits) { m.outSet &= (uint16_t)~bits; m.outMask &= (uint16_t)~bits; changed++; }
        if (entryIsDefault(m)) { for (int j = i; j + 1 < t.n; j++) t.e[j] = t.e[j + 1]; t.e[--t.n] = ValueMeta(); }
        else i++;
    }
    return changed;
}

bool vmSetNode(const char* internalId, const char* key, uint8_t quantity, bool out) { TablesGuard g; gGen++; return vmSet(node(), internalId, key, quantity, out); }
bool vmSetQuantityNode(const char* internalId, const char* key, uint8_t quantity) { TablesGuard g; gGen++; return vmSetQuantity(node(), internalId, key, quantity); }

void vmPrune(ValueMetaTable& t)
{
    int w = 0;
    for (int i = 0; i < t.n; i++) {
        LogicalSensor e;
        if (!isStation(t.e[i].internalId) && !lsGetByInternalId(t.e[i].internalId, e)) continue;
        if (w != i) t.e[w] = t.e[i];
        w++;
    }
    for (int i = w; i < t.n; i++) t.e[i] = ValueMeta();
    t.n = w;
}

size_t vmPack(const ValueMetaTable& t, uint8_t* out, size_t len)
{
    if (len < 3 + VM_REC_SIZE * (size_t)t.n) return 0;
    out[0] = STORED_VALUE_META_VERSION;
    out[1] = (uint8_t)(t.n & 0xFF);
    out[2] = (uint8_t)(t.n >> 8);
    size_t p = 3;
    for (int i = 0; i < t.n; i++) {
        const ValueMeta& m = t.e[i];
        memcpy(out + p, m.internalId, LS_INTERNAL_ID_LEN + 1); p += LS_INTERNAL_ID_LEN + 1;
        memcpy(out + p, m.key, VP_KEY_LEN); p += VP_KEY_LEN;
        out[p++] = m.quantity;
        out[p++] = m.kind;
        out[p++] = (uint8_t)(m.outMask & 0xFF); out[p++] = (uint8_t)(m.outMask >> 8);
        out[p++] = (uint8_t)(m.outSet & 0xFF);  out[p++] = (uint8_t)(m.outSet >> 8);
        out[p++] = m.inUnit;
        memcpy(out + p, &m.corrF, 4); p += 4;
        memcpy(out + p, &m.corrO, 4); p += 4;
    }
    return p;
}

bool vmUnpack(ValueMetaTable& t, const uint8_t* in, size_t len, bool* wasV1)
{
    resetInPlace(t);
    if (wasV1) *wasV1 = false;
    if (!in || len < 2) return false;
    const bool v1 = in[0] == STORED_VALUE_META_VERSION_V1, v2 = in[0] == STORED_VALUE_META_VERSION_V2;
    if (!v1 && !v2 && in[0] != STORED_VALUE_META_VERSION) return false;
    const size_t head = v1 ? 2 : 3, rec = v1 ? VM_REC_SIZE_V1 : v2 ? VM_REC_SIZE_V2 : VM_REC_SIZE;
    if (len < head) return false;
    const size_t n = v1 ? in[1] : (size_t)in[1] | ((size_t)in[2] << 8);
    if (n > (size_t)VM_MAX || len != head + rec * n) return false;
    if (wasV1) *wasV1 = v1;
    size_t p = head;
    for (size_t i = 0; i < n; i++) {
        ValueMeta m;
        memcpy(m.internalId, in + p, LS_INTERNAL_ID_LEN + 1); p += LS_INTERNAL_ID_LEN + 1;
        memcpy(m.key, in + p, VP_KEY_LEN); p += VP_KEY_LEN;
        m.quantity = in[p++];
        if (v1) { if (in[p++]) { m.outSet = m.outMask = OB_LEGACY; } }   // the old flag: the four legacy bits decided on
        else {
            m.kind = in[p++];
            m.outMask = (uint16_t)(in[p] | (in[p + 1] << 8)); p += 2;
            m.outSet = (uint16_t)(in[p] | (in[p + 1] << 8)); p += 2;
            m.inUnit = in[p++];
            if (!v2) {
                memcpy(&m.corrF, in + p, 4); p += 4;
                memcpy(&m.corrO, in + p, 4); p += 4;
                if (!isfinite(m.corrF) || !isfinite(m.corrO) || m.corrF == 0.0f) { m.corrF = 1.0f; m.corrO = 0.0f; }
            }
            m.outSet &= OB_ALL; m.outMask &= m.outSet;
            if (m.kind >= VKIND_COUNT) m.kind = 0;
        }
        m.internalId[LS_INTERNAL_ID_LEN] = '\0';
        m.key[VP_KEY_LEN - 1] = '\0';
        if (!validOwner(m.internalId) || !vmKeyOk(m.internalId, m.key) || m.quantity >= VQ_COUNT || vmFind(t, m.internalId, m.key) >= 0) continue;
        t.e[t.n++] = m;
    }
    return true;
}
