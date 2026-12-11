#include "ha_announced.h"
#include "psram.h"
#include "views.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
constexpr uint8_t VERSION = 1;          // written while no entry has a view: the previous firmware reads it
constexpr uint8_t VERSION_VIEWS = 2;    // + a view byte per entry (step 4e/5)
constexpr size_t REC = 1 + 1 + 9 + 24;   // kind binary owner key
constexpr size_t REC_V = REC + 1;
constexpr size_t BLOB_MAX = 4 + REC_V * HA_ANN_MAX;

struct State {
    HaAnn*  e = nullptr;     // in order of adding
    int     n = 0;
    bool    loaded = false;
    bool    dirty = false;
    uint8_t conv = 0;        // bit per HaAnnKind: seeded from the old keys
};
State s;

bool eq(const HaAnn& a, const HaAnn& b) { return a.kind == b.kind && a.view == b.view && !strcmp(a.owner, b.owner) && !strcmp(a.key, b.key); }

void load()
{
    if (s.loaded) return;
    s.loaded = true;
    if (!s.e) {
        s.e = static_cast<HaAnn*>(bigAlloc(sizeof(HaAnn) * HA_ANN_MAX));
        if (!s.e) return;
    }
    s.n = 0; s.dirty = false; s.conv = 0;
    uint8_t* b = static_cast<uint8_t*>(bigAlloc(BLOB_MAX));
    if (!b) return;
    const size_t len = haAnnLoadBlob(b, BLOB_MAX);
    if (len >= 4 && (b[0] == VERSION || b[0] == VERSION_VIEWS)) {
        const size_t rec = b[0] == VERSION_VIEWS ? REC_V : REC;
        const int cnt = b[2] | (b[3] << 8);
        if (cnt <= HA_ANN_MAX && len == 4 + rec * (size_t)cnt) {
            s.conv = b[1];
            const uint8_t* p = b + 4;
            for (int i = 0; i < cnt; i++, p += rec) {
                HaAnn& e = s.e[s.n];
                e = HaAnn();
                e.kind = p[0]; e.flags = p[1];
                memcpy(e.owner, p + 2, 9); memcpy(e.key, p + 11, 24);
                if (rec == REC_V) e.view = p[REC];
                e.owner[8] = '\0'; e.key[23] = '\0';
                if (e.kind <= HAK_VALUE) s.n++;
            }
        }
    }
    free(b);
}

int find(const HaAnn& e)
{
    load();
    for (int i = 0; i < s.n; i++) if (eq(s.e[i], e)) return i;
    return -1;
}
}  // namespace

// weak stand-ins (host builds): the blob lives in RAM
namespace { uint8_t* ramBlob = nullptr; size_t ramLen = 0; }
__attribute__((weak)) size_t haAnnLoadBlob(uint8_t* out, size_t cap)
{
    if (!ramBlob || ramLen > cap) return 0;
    memcpy(out, ramBlob, ramLen);
    return ramLen;
}
__attribute__((weak)) bool haAnnSaveBlob(const uint8_t* data, size_t len)
{
    free(ramBlob);
    ramBlob = static_cast<uint8_t*>(malloc(len));
    if (!ramBlob) { ramLen = 0; return false; }
    memcpy(ramBlob, data, len); ramLen = len;
    return true;
}

void haAnnTopic(char* out, size_t len, const char* clientId, const HaAnn& e)
{
    const char* comp = (e.flags & HAF_UPDATE) ? "update" : (e.flags & HAF_BINARY) ? "binary_sensor" : "sensor";
    if (e.kind == HAK_NODE)       snprintf(out, len, "homeassistant/%s/%s/%s/config", comp, clientId, e.key);
    else if (e.kind == HAK_RF)    snprintf(out, len, "homeassistant/%s/%s/rf_%s_%s/config", comp, clientId, e.owner, e.key);
    else if (e.view)              snprintf(out, len, "homeassistant/sensor/%s/val_%s_%s_%s/config", clientId, e.owner, e.key, viewName((ViewId)e.view));
    else                          snprintf(out, len, "homeassistant/sensor/%s/val_%s_%s/config", clientId, e.owner, e.key);
}

bool haAnnHas(const HaAnn& e) { return find(e) >= 0; }

bool haAnnHasOwner(HaAnnKind kind, const char* owner)
{
    load();
    for (int i = 0; i < s.n; i++) if (s.e[i].kind == kind && !strcmp(s.e[i].owner, owner)) return true;
    return false;
}

bool haAnnAdd(const HaAnn& e)
{
    if (find(e) >= 0) return true;
    if (!s.e || s.n >= HA_ANN_MAX) return false;
    s.e[s.n++] = e;
    s.dirty = true;
    return true;
}

void haAnnDrop(const HaAnn& e)
{
    const int i = find(e);
    if (i < 0) return;
    memmove(&s.e[i], &s.e[i + 1], sizeof(HaAnn) * (size_t)(s.n - i - 1));
    s.n--;
    s.dirty = true;
}

void haAnnDropOwner(HaAnnKind kind, const char* owner)
{
    load();
    for (int i = 0; i < s.n;) {
        if (s.e[i].kind == kind && !strcmp(s.e[i].owner, owner)) { memmove(&s.e[i], &s.e[i + 1], sizeof(HaAnn) * (size_t)(s.n - i - 1)); s.n--; s.dirty = true; }
        else i++;
    }
}

int haAnnCount(HaAnnKind kind)
{
    load();
    int c = 0;
    for (int i = 0; i < s.n; i++) c += s.e[i].kind == kind;
    return c;
}

bool haAnnAt(HaAnnKind kind, int k, HaAnn& out)
{
    load();
    for (int i = 0; i < s.n; i++) if (s.e[i].kind == kind && k-- == 0) { out = s.e[i]; return true; }
    return false;
}

bool haAnnConverted(HaAnnKind kind) { load(); return (s.conv >> kind) & 1; }
void haAnnMarkConverted(HaAnnKind kind) { load(); if (!((s.conv >> kind) & 1)) { s.conv |= (uint8_t)(1u << kind); s.dirty = true; } }

bool haAnnSave()
{
    load();
    if (!s.dirty) return true;
    uint8_t* b = static_cast<uint8_t*>(bigAlloc(BLOB_MAX));
    if (!b) return false;
    bool views = false;
    for (int i = 0; i < s.n; i++) views = views || s.e[i].view;
    const size_t rec = views ? REC_V : REC;
    b[0] = views ? VERSION_VIEWS : VERSION; b[1] = s.conv; b[2] = (uint8_t)(s.n & 0xFF); b[3] = (uint8_t)(s.n >> 8);
    uint8_t* p = b + 4;
    for (int i = 0; i < s.n; i++, p += rec) {
        p[0] = s.e[i].kind; p[1] = s.e[i].flags;
        memcpy(p + 2, s.e[i].owner, 9); memcpy(p + 11, s.e[i].key, 24);
        if (views) p[REC] = s.e[i].view;
    }
    const bool ok = haAnnSaveBlob(b, 4 + rec * (size_t)s.n);
    free(b);
    if (!ok) return false;
    s.dirty = false;
    // the old keys "harfids" / "haseen" go with the write (haAnnSaveBlob(), config_oldkeys.h)
    return true;
}

void haAnnResetForTest(bool clearStore)
{
    s.loaded = false; s.n = 0; s.dirty = false; s.conv = 0;
    if (clearStore) { free(ramBlob); ramBlob = nullptr; ramLen = 0; }
}
