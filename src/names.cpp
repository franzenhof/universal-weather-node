#include "names.h"
#include "station_table.h"
#include "board_table.h"
#include "value_meta.h"
#include "views.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char* const PH_LIVE_NAMES[] = {
    "temp", "hum", "dew", "feels", "qnh", "press", "ptend3h", "wind", "gust", "dir",
    "wind_10m", "gust_10m", "dir_10m", "bft", "windrun_day",
    "rain_day", "rain_1h", "rain_24h", "rain_event", "rain_rate", "uv", "lux", "solar",
    "sky", "cloud", "co2", "volt", "amps", "watts", "ain1", "ain2", "ain3", "ain4",
    "time_local", "time_utc", "epoch", "station", "lat", "lon",
};
const int PH_LIVE_NAME_COUNT = sizeof(PH_LIVE_NAMES) / sizeof(PH_LIVE_NAMES[0]);

const char* nameBuiltin(uint8_t i) { return i < PH_LIVE_NAME_COUNT ? PH_LIVE_NAMES[i] : NAME_RAIN_TOTAL; }

namespace {
constexpr const char* STATION_PREFIX = "station.";   // computed.h COMP_STATION_NAME + '.'

bool keyChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }
bool isHex(char c) { return isxdigit((unsigned char)c) != 0; }

// [s, s + n) is a key / view of the current grammar; copies it lower-case into out (cap bytes)
bool lowerPart(const char* s, size_t n, char* out, size_t cap)
{
    if (!n || n >= cap) return false;
    for (size_t i = 0; i < n; i++) {
        const char c = (char)tolower((unsigned char)s[i]);
        if (!keyChar(c)) return false;
        out[i] = c;
    }
    out[n] = '\0';
    return true;
}

// the sensor part [s, s + n) of a current name: "@<internal ID>" or a custom ID; index, -1 = none
int sensorOf(const LogicalSensorTable& t, const char* s, size_t n)
{
    if (s[0] == '@') {
        if (n != LS_INTERNAL_ID_LEN + 1) return -1;
        char iid[LS_INTERNAL_ID_LEN + 1];
        memcpy(iid, s + 1, LS_INTERNAL_ID_LEN);
        iid[LS_INTERNAL_ID_LEN] = '\0';
        return lsFindByInternalId(t, iid);
    }
    if (n > LS_CUSTOM_ID_MAX) return -1;
    char cid[LS_CUSTOM_ID_MAX + 1];
    memcpy(cid, s, n);
    cid[n] = '\0';
    return lsFindByCustomId(t, cid);
}
} // namespace

bool nameBuiltinOf(const char* text, NameRef& out)
{
    out = NameRef();
    if (!text || !text[0]) return false;
    for (int i = 0; i <= PH_LIVE_NAME_COUNT; i++)
        if (!strcmp(text, nameBuiltin((uint8_t)i))) { out.kind = NK_BUILTIN; out.builtin = (uint8_t)i; return true; }
    return false;
}

bool nameParse(const char* text, const LogicalSensorTable& t, NameRef& out)
{
    if (nameBuiltinOf(text, out)) return true;
    if (!text || !text[0]) return false;
    const char* dot = strchr(text, '.');
    if (!dot || dot == text) return false;
    if (!strncasecmp(text, STATION_PREFIX, strlen(STATION_PREFIX))) {   // station.<key>: whether the key exists is for the reader
        const char* k = text + strlen(STATION_PREFIX);
        const StRef sr = stRefParse(k);
        if (!sr.ok || strlen(k) >= sizeof(out.key)) return false;
        if (sr.view != VW_NONE) {   // a view of a base row that is not a named row of its own (station.hum.max24h, station.sun.month)
            if (sr.base < 0) return false;
            strlcpy(out.key, sr.key, sizeof(out.key));
            strlcpy(out.view, viewName(sr.view), sizeof(out.view));
        } else {
            strlcpy(out.key, k, sizeof(out.key));
        }
        out.kind = NK_STATION;
        return true;
    }
    const int i = sensorOf(t, text, (size_t)(dot - text));
    if (i < 0) return false;
    const char* k = dot + 1;
    const char* vd = strchr(k, '.');
    if (!lowerPart(k, vd ? (size_t)(vd - k) : strlen(k), out.key, sizeof(out.key))) { out = NameRef(); return false; }
    if (vd && !lowerPart(vd + 1, strlen(vd + 1), out.view, sizeof(out.view))) { out = NameRef(); return false; }
    if (out.view[0]) {   // the views of the value's kind (views.h)
        const ViewId v = viewByName(out.view);
        if (v == VW_NONE || !viewOffered(vmKindOf(t[i], out.key), v)) { out = NameRef(); return false; }
    }
    strlcpy(out.iid, t[i].internalId, sizeof(out.iid));
    out.owner = t[i].sourceId;
    out.kind = NK_VALUE;
    return true;
}

// ---- the older spellings ----

namespace {
// "rf" + 8 hex (radio ID) or 1-2 digits (★ number): the part [s, s + n) names a wireless sensor the old way
bool legacyRf(const char* s, size_t n, bool& hex8)
{
    if (n < 3 || strncmp(s, "rf", 2)) return false;
    bool digits = true, hex = true;
    for (size_t i = 2; i < n; i++) { digits &= s[i] >= '0' && s[i] <= '9'; hex &= isHex(s[i]); }
    hex8 = n == 10 && hex;
    return hex8 || (digits && n <= 4);
}

int legacyIndex(const LogicalSensorTable& t, const char* s, size_t n)
{
    bool hex8;
    if (!legacyRf(s, n, hex8)) return -1;
    if (hex8) {
        char h[9];
        memcpy(h, s + 2, 8);
        h[8] = '\0';
        return lsFindBySourceId(t, (uint32_t)strtoul(h, nullptr, 16));
    }
    return lsMineAt(t, atoi(s + 2) - 1);   // slot = ★ number
}

// entry the sensor part of an old name points at: "@<internal ID>", "rf<ID>" / "rf<N>", a custom ID
int oldSensorOf(const LogicalSensorTable& t, const char* s, size_t n, bool& lostRf)
{
    bool hex8;
    lostRf = false;
    if (legacyRf(s, n, hex8)) {
        const int i = legacyIndex(t, s, n);
        if (i >= 0) return i;
        // not a ★ sensor: an "rfN" may still be a custom ID that is no longer reserved; else the name is lost
        const int c = sensorOf(t, s, n);
        lostRf = c < 0;
        return c;
    }
    return sensorOf(t, s, n);
}

bool emit(const LogicalSensorTable& t, int idx, const char* key, bool stored, char* out, size_t len)
{
    const int n = stored ? snprintf(out, len, "@%s.%s", t[idx].internalId, key) : snprintf(out, len, "%s.%s", t[idx].customId, key);
    if (n < 0 || (size_t)n >= len) return false;
    NameRef chk;
    return nameParse(out, t, chk) && chk.kind == NK_VALUE;   // only a name the parser reads comes out
}
} // namespace

NameOld nameOldSpelling(const LogicalSensorTable& t, const char* text, bool bareProbe, bool stored, char* out, size_t len)
{
    if (!text || !text[0] || !len) return NO_NONE;
    out[0] = '\0';
    NameRef cur;
    if (nameParse(text, t, cur)) return NO_NONE;
    const size_t tl = strlen(text);
    if (bareProbe && tl == 3 && text[0] == 'd' && text[1] == 's' && text[2] >= '1' && text[2] <= '0' + BS_PROBES) {
        const int i = btFind(t, btIndexOfProbe(text[2] - '1'));
        return i >= 0 && emit(t, i, "temp", stored, out, len) ? NO_REWRITE : NO_NONE;
    }
    const char* sep = strchr(text, '.');   // the older forms split at the first '.', else the last '_'
    if (!sep) sep = strrchr(text, '_');
    if (!sep || sep == text || !sep[1]) return NO_NONE;
    bool lostRf;
    const int i = oldSensorOf(t, text, (size_t)(sep - text), lostRf);
    if (lostRf) return NO_LOST;
    if (i < 0) return NO_NONE;
    char key[64];
    const size_t kn = strlen(sep + 1);
    if (kn >= sizeof key) return NO_NONE;
    memcpy(key, sep + 1, kn + 1);
    for (char* c = key; *c; c++) *c = (char)tolower((unsigned char)*c);
    if (!emit(t, i, key, stored, out, len)) { out[0] = '\0'; return NO_NONE; }
    return strcmp(out, text) ? NO_REWRITE : NO_NONE;
}

// ---- templates ----

namespace {
typedef bool (*PhRewrite)(const LogicalSensorTable& t, const char* name, char* out, size_t len, void* ctx);

// copies in -> out, replacing the name of every "{name}" / "{name:sfx}" that rw() rewrites
bool rewrite(const LogicalSensorTable& t, const char* in, char* out, size_t len, PhRewrite rw, void* ctx)
{
    if (!len) return false;
    size_t n = 0;
    bool fit = true;
    auto put = [&](const char* s, size_t k) {
        for (size_t i = 0; i < k; i++) { if (n + 1 < len) out[n++] = s[i]; else fit = false; }
    };
    for (const char* s = in ? in : ""; *s; ) {
        const char* close = *s == '{' ? strchr(s, '}') : nullptr;
        if (!close || close - s > 64) { put(s, 1); s++; continue; }
        const char* colon = (const char*)memchr(s, ':', (size_t)(close - s));
        const char* nameEnd = colon ? colon : close;
        char name[65];
        const size_t k = (size_t)(nameEnd - s - 1);
        memcpy(name, s + 1, k);
        name[k] = '\0';
        char repl[64];
        if (rw(t, name, repl, sizeof repl, ctx)) {
            put("{", 1);
            put(repl, strlen(repl));
            put(nameEnd, (size_t)(close - nameEnd + 1));
        } else {
            put(s, (size_t)(close - s + 1));
        }
        s = close + 1;
    }
    out[n] = '\0';
    return fit;
}

bool toStored(const LogicalSensorTable& t, const char* name, char* out, size_t len, void* ctx)
{
    if (name[0] == '@') return false;   // stored already
    NameRef r;
    if (nameParse(name, t, r)) {
        if (r.kind != NK_VALUE) return false;
        snprintf(out, len, r.view[0] ? "@%s.%s.%s" : "@%s.%s", r.iid, r.key, r.view);
        return true;
    }
    NameHint* h = static_cast<NameHint*>(ctx);
    char use[48];
    if (h && !h->old[0] && nameOldSpelling(t, name, false, false, use, sizeof use) == NO_REWRITE) {
        strlcpy(h->old, name, sizeof h->old);
        strlcpy(h->use, use, sizeof h->use);
    }
    return false;
}

bool toShown(const LogicalSensorTable& t, const char* name, char* out, size_t len, void*)
{
    if (name[0] != '@') return false;
    NameRef r;
    if (!nameParse(name, t, r) || r.kind != NK_VALUE) return false;
    const int i = lsFindByInternalId(t, r.iid);
    if (i < 0) return false;
    snprintf(out, len, r.view[0] ? "%s.%s.%s" : "%s.%s", t[i].customId, r.key, r.view);
    return true;
}

struct Mig { int changed = 0, lost = 0; char* lostName; size_t lostLen; };
bool toMigrated(const LogicalSensorTable& t, const char* name, char* out, size_t len, void* ctx)
{
    Mig& m = *static_cast<Mig*>(ctx);
    switch (nameOldSpelling(t, name, false, true, out, len)) {
        case NO_REWRITE: m.changed++; return true;
        case NO_LOST:
            if (!m.lost++ && m.lostName && m.lostLen) strlcpy(m.lostName, name, m.lostLen);
            return false;
        default: return false;
    }
}
} // namespace

bool namesToStored(const LogicalSensorTable& t, const char* in, char* out, size_t len, NameHint* hint)
{
    if (hint) *hint = NameHint();
    return rewrite(t, in, out, len, toStored, hint);
}

bool namesToShown(const LogicalSensorTable& t, const char* in, char* out, size_t len) { return rewrite(t, in, out, len, toShown, nullptr); }

bool namesMigrateTemplate(const LogicalSensorTable& t, const char* in, char* out, size_t len, int* changed, int* lost,
                          char* lostName, size_t lostLen)
{
    Mig m;
    m.lostName = lostName;
    m.lostLen = lostLen;
    if (lostName && lostLen) lostName[0] = '\0';
    const bool fit = rewrite(t, in, out, len, toMigrated, &m);
    if (changed) *changed = m.changed;
    if (lost) *lost = m.lost;
    return fit;
}
