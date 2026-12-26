#include "view_meta.h"
#include "tables_lock.h"
#include "value_meta.h"
#include "station_table.h"
#include "psram.h"
#include "reset_in_place.h"
#include <atomic>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {
ViewMetaTable* allocNode()
{
    void* p = bigAlloc(sizeof(ViewMetaTable));   // PSRAM (internal RAM without)
    if (!p) p = malloc(sizeof(ViewMetaTable));
    if (!p) abort();
    return new (p) ViewMetaTable();
}
ViewMetaTable& node() { static ViewMetaTable* const t = allocNode(); return *t; }   // thread-safe first use

bool keyOk(const char* key)
{
    char k[VP_KEY_LEN];
    return key && vpMakeKey(key, k) && !strcmp(k, key);
}
// The station is an owner too (its base rows' views, step 4e/6): "station" is the internal ID the value metadata uses for it.
bool ownerOk(const char* id) { return id && (!strcmp(id, VM_STATION) || lsIsInternalId(id)); }
void dropAt(ViewMetaTable& t, int i)
{
    for (int j = i; j + 1 < t.n; j++) t.e[j] = t.e[j + 1];
    t.e[--t.n] = ViewMeta();
}
}

void vwmSnapshot(ViewMetaTable& out) { TablesGuard g; out = node(); }
void vwmReplace(const ViewMetaTable& t) { { TablesGuard g; node() = t; } vmTouch(); }
int  vwmCount() { TablesGuard g; return node().n; }
bool vwmAt(int i, ViewMeta& out)
{
    TablesGuard g;
    if (i < 0 || i >= node().n) return false;
    out = node().e[i];
    return true;
}

int vwmFind(const ViewMetaTable& t, const char* internalId, const char* key, ViewId view)
{
    if (!internalId || !key) return -1;
    for (int i = 0; i < t.n; i++)
        if (t.e[i].view == view && !strcmp(t.e[i].internalId, internalId) && !strcmp(t.e[i].key, key)) return i;
    return -1;
}

bool vwmOutOn(const char* internalId, const char* key, ViewId view, OutBit b)
{
    TablesGuard g;
    const int i = vwmFind(node(), internalId, key, view);
    return i >= 0 && (node().e[i].outMask & (1u << b));
}

bool vwmValid(const char* internalId, const char* key, ViewId view)
{
    if (!ownerOk(internalId) || !keyOk(key) || view <= VW_NONE || view >= VW_COUNT) return false;
    if (!strcmp(internalId, VM_STATION)) {   // a base row of the station (not a named view, not a text row) of a kind that offers the view
        const int row = stKeyIndex(key);
        char base[24];
        return row >= 0 && stRowView(row, base) == VW_NONE && COMP_STATION[row].type == STY_NUMBER && stViewOffered(row, view);
    }
    LogicalSensor e;
    if (!lsGetByInternalId(internalId, e)) return false;
    return viewOffered(vmKind(internalId, key), view);
}

bool vwmSetBitIn(ViewMetaTable& t, const char* internalId, const char* key, ViewId view, OutBit b, bool on)
{
    if (!ownerOk(internalId) || !keyOk(key) || view <= VW_NONE || view >= VW_COUNT || b >= OB_COUNT) return false;
    int i = vwmFind(t, internalId, key, view);
    if (i < 0) {
        if (!on) return true;   // nothing to remember
        if (t.n >= VWM_MAX) return false;
        i = t.n++;
        t.e[i] = ViewMeta();
        strlcpy(t.e[i].internalId, internalId, sizeof(t.e[i].internalId));
        strlcpy(t.e[i].key, key, sizeof(t.e[i].key));
        t.e[i].view = (uint8_t)view;
    }
    if (on) t.e[i].outMask |= (uint16_t)(1u << b); else t.e[i].outMask &= (uint16_t)~(1u << b);
    if (!t.e[i].outMask) dropAt(t, i);
    return true;
}

bool vwmSetBit(const char* internalId, const char* key, ViewId view, OutBit b, bool on)
{
    bool ok;
    { TablesGuard g; ok = vwmSetBitIn(node(), internalId, key, view, b, on); }
    vmTouch();
    return ok;
}

int vwmResetOut(ViewMetaTable& t, uint16_t bits)
{
    int changed = 0;
    for (int i = 0; i < t.n;) {
        if (!(t.e[i].outMask & bits)) { i++; continue; }
        t.e[i].outMask &= (uint16_t)~bits;
        changed++;
        if (!t.e[i].outMask) dropAt(t, i); else i++;
    }
    return changed;
}
void vwmResetOutNode(uint16_t bits) { { TablesGuard g; vwmResetOut(node(), bits); } vmTouch(); }

bool vwmMove(ViewMetaTable& t, const char* internalId, const char* from, const char* to)
{
    if (!keyOk(to)) return false;
    bool any = false;
    for (int i = 0; i < t.n; i++) {
        if (strcmp(t.e[i].internalId, internalId) || strcmp(t.e[i].key, from)) continue;
        if (vwmFind(t, internalId, to, (ViewId)t.e[i].view) >= 0) continue;
        strlcpy(t.e[i].key, to, sizeof(t.e[i].key));
        any = true;
    }
    return any;
}
void vwmMoveNode(const char* internalId, const char* from, const char* to) { { TablesGuard g; vwmMove(node(), internalId, from, to); } vmTouch(); }

void vwmPrune(ViewMetaTable& t)
{
    for (int i = 0; i < t.n;) {
        LogicalSensor e;
        if (!strcmp(t.e[i].internalId, VM_STATION) || lsGetByInternalId(t.e[i].internalId, e)) i++; else dropAt(t, i);
    }
}
void vwmPruneNode()
{
    bool changed;
    { TablesGuard g; const int n = node().n; vwmPrune(node()); changed = node().n != n; }
    if (changed) vmTouch();
}

size_t vwmPack(const ViewMetaTable& t, uint8_t* out, size_t len)
{
    const size_t need = 3 + VWM_REC_SIZE * (size_t)t.n;
    if (!out || len < need) return 0;
    out[0] = 1; out[1] = (uint8_t)(t.n & 0xFF); out[2] = (uint8_t)(t.n >> 8);
    uint8_t* p = out + 3;
    for (int i = 0; i < t.n; i++, p += VWM_REC_SIZE) {
        memcpy(p, t.e[i].internalId, LS_INTERNAL_ID_LEN + 1);
        memcpy(p + LS_INTERNAL_ID_LEN + 1, t.e[i].key, VP_KEY_LEN);
        p[LS_INTERNAL_ID_LEN + 1 + VP_KEY_LEN] = t.e[i].view;
        p[LS_INTERNAL_ID_LEN + 2 + VP_KEY_LEN] = (uint8_t)(t.e[i].outMask & 0xFF);
        p[LS_INTERNAL_ID_LEN + 3 + VP_KEY_LEN] = (uint8_t)(t.e[i].outMask >> 8);
    }
    return need;
}

bool vwmUnpack(ViewMetaTable& t, const uint8_t* in, size_t len)
{
    resetInPlace(t);
    if (!in || len < 3 || in[0] != 1) return false;
    const int cnt = in[1] | (in[2] << 8);
    if (cnt > VWM_MAX || len != 3 + VWM_REC_SIZE * (size_t)cnt) return false;
    const uint8_t* p = in + 3;
    for (int i = 0; i < cnt; i++, p += VWM_REC_SIZE) {
        ViewMeta m;
        memcpy(m.internalId, p, LS_INTERNAL_ID_LEN + 1); m.internalId[LS_INTERNAL_ID_LEN] = '\0';
        memcpy(m.key, p + LS_INTERNAL_ID_LEN + 1, VP_KEY_LEN); m.key[VP_KEY_LEN - 1] = '\0';
        m.view = p[LS_INTERNAL_ID_LEN + 1 + VP_KEY_LEN];
        m.outMask = (uint16_t)(p[LS_INTERNAL_ID_LEN + 2 + VP_KEY_LEN] | (p[LS_INTERNAL_ID_LEN + 3 + VP_KEY_LEN] << 8));
        m.outMask &= OB_ALL;
        if (!ownerOk(m.internalId) || !keyOk(m.key) || m.view <= VW_NONE || m.view >= VW_COUNT || !m.outMask) continue;
        if (vwmFind(t, m.internalId, m.key, (ViewId)m.view) >= 0) continue;
        t.e[t.n++] = m;
    }
    return true;
}

uint8_t viewResultQuantity(ViewId v, uint8_t q)
{
    switch (viewDef(v).result) {
        case VWR_SAME: return q;
        case VWR_RATE: return q == VQ_PRECIPITATION ? (uint8_t)VQ_PRECIPITATION_RATE : (uint8_t)VQ_NUMBER;
        case VWR_DIFF: return q == VQ_TEMPERATURE ? (uint8_t)VQ_TEMP_DELTA : q;   // a temperature difference: x 1.8 for F, no offset
        default:       return VQ_NUMBER;
    }
}
