#include "value_ref.h"
#include "views.h"
#include "board_table.h"
#include <stdio.h>
#include <string.h>

namespace {
bool lowerKeyChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }
bool fitsKey(const char* s, size_t n) { if (!n || n >= VP_KEY_LEN) return false; for (size_t i = 0; i < n; i++) if (!lowerKeyChar(s[i])) return false; return true; }
}

bool vrParse(const char* text, ValueRef& r)
{
    r = ValueRef();
    if (!text || !text[0]) return true;   // off
    if (!strcmp(text, "auto"))    { r.kind = VR_AUTO; return true; }
    if (!strcmp(text, "station")) { r.kind = VR_STATION; return true; }
    if (text[0] != '@' || strlen(text + 1) < LS_INTERNAL_ID_LEN) return false;
    memcpy(r.internalId, text + 1, LS_INTERNAL_ID_LEN);
    r.internalId[LS_INTERNAL_ID_LEN] = 0;
    if (!lsIsInternalId(r.internalId)) { r = ValueRef(); return false; }
    const char* rest = text + 1 + LS_INTERNAL_ID_LEN;
    if (!*rest) { r.kind = VR_SENSOR; return true; }
    if (*rest != '.') { r = ValueRef(); return false; }
    rest++;
    const char* dot = strchr(rest, '.');
    const size_t kn = dot ? (size_t)(dot - rest) : strlen(rest);
    if (!fitsKey(rest, kn)) { r = ValueRef(); return false; }
    memcpy(r.key, rest, kn); r.key[kn] = 0;
    if (dot) {
        const size_t vn = strlen(dot + 1);
        if (!vn || vn >= VR_VIEW_LEN) { r = ValueRef(); return false; }
        for (size_t i = 0; i < vn; i++) if (!lowerKeyChar(dot[1 + i])) { r = ValueRef(); return false; }
        memcpy(r.view, dot + 1, vn); r.view[vn] = 0;
        if (viewByName(r.view) == VW_NONE) { r = ValueRef(); return false; }   // views.h: a closed list
    }
    r.kind = VR_VALUE;
    return true;
}

size_t vrFormat(const ValueRef& r, char* out, size_t len)
{
    int n = 0;
    switch (r.kind) {
        case VR_OFF:     n = snprintf(out, len, "%s", ""); break;
        case VR_AUTO:    n = snprintf(out, len, "auto"); break;
        case VR_STATION: n = snprintf(out, len, "station"); break;
        case VR_SENSOR:  n = snprintf(out, len, "@%s", r.internalId); break;
        case VR_VALUE:   n = r.view[0] ? snprintf(out, len, "@%s.%s.%s", r.internalId, r.key, r.view)
                                       : snprintf(out, len, "@%s.%s", r.internalId, r.key); break;
    }
    return n >= 0 && (size_t)n < len ? (size_t)n : 0;
}

// The custom ID of an internal ID in the table, "" = unknown.
static const char* customIdOf(const char* internalId)
{
    static thread_local char buf[LS_CUSTOM_ID_MAX + 1];
    LogicalSensor e;
    if (lsGetByInternalId(internalId, e)) { snprintf(buf, sizeof(buf), "%s", e.customId); return buf; }
    return "";
}

size_t vrToShown(const char* stored, char* out, size_t len)
{
    ValueRef r;
    if (!vrParse(stored, r) || (r.kind != VR_SENSOR && r.kind != VR_VALUE)) return (size_t)snprintf(out, len, "%s", stored ? stored : "") < len ? strlen(out) : 0;
    const char* cid = customIdOf(r.internalId);
    if (!cid[0]) return (size_t)snprintf(out, len, "%s", stored) < len ? strlen(out) : 0;   // unknown sensor: shown as stored
    int n = r.kind == VR_SENSOR ? snprintf(out, len, "%s", cid)
          : r.view[0]           ? snprintf(out, len, "%s.%s.%s", cid, r.key, r.view)
                                : snprintf(out, len, "%s.%s", cid, r.key);
    return n >= 0 && (size_t)n < len ? (size_t)n : 0;
}

bool vrFromShown(const char* shown, char* out, size_t len)
{
    if (!shown || !shown[0] || !strcmp(shown, "auto") || !strcmp(shown, "station") || shown[0] == '@') {
        ValueRef r;
        if (!vrParse(shown, r)) return false;
        if (r.kind == VR_OFF) { if (len) out[0] = 0; return true; }
        return vrFormat(r, out, len) > 0;
    }
    char cid[LS_CUSTOM_ID_MAX + 1];
    const char* dot = strchr(shown, '.');
    const size_t cn = dot ? (size_t)(dot - shown) : strlen(shown);
    if (!cn || cn > LS_CUSTOM_ID_MAX) return false;
    memcpy(cid, shown, cn); cid[cn] = 0;
    const char* iid = nullptr;
    char idbuf[LS_INTERNAL_ID_LEN + 1];
    {
        LogicalSensor e;
        if (lsGetByCustomId(cid, e)) { snprintf(idbuf, sizeof(idbuf), "%s", e.internalId); iid = idbuf; }
    }
    if (!iid) return false;
    char text[VR_TEXT_MAX];
    snprintf(text, sizeof(text), "@%s%s%s", idbuf, dot ? "." : "", dot ? dot + 1 : "");
    ValueRef r;
    if (!vrParse(text, r)) return false;
    return vrFormat(r, out, len) > 0;
}
