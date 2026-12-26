#include "config_migrate_views.h"
#include <atomic>
#include <ctype.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "formula.h"
#include "station_table.h"

namespace {
std::atomic<bool> gCommitted{false};

// A row whose key changed: its legacy key and current key.
bool renamed(int row) { return COMP_STATION[row].legacy && strcmp(COMP_STATION[row].legacy, COMP_STATION[row].key); }

// the ambiguous old key: "rain" (the increase) and the old reading "rain_total"; they have no column of their own in the history
bool ambiguous(const char* oldKey) { return !strcmp(oldKey, "rain") || !strcmp(oldKey, "rain_total"); }

int rowOfOld(const char* oldKey, bool total, CmViewCtx ctx)
{
    if (!oldKey || !oldKey[0]) return -1;
    if (ambiguous(oldKey) && (ctx == CMV_HISTORY || (total && !strcmp(oldKey, "rain")))) return -1;
    for (int i = 0; i < COMP_STATION_COUNT; i++) if (renamed(i) && !strcmp(COMP_STATION[i].legacy, oldKey)) return i;
    return -1;
}

struct Ctx { bool total = false; int changed = 0; };
bool mapName(const char* name, char* repl, size_t len, void* c)
{
    Ctx& x = *static_cast<Ctx*>(c);
    if (strncasecmp(name, "station.", 8)) return false;
    const char* nk = cmViewKey(name + 8, x.total, CMV_VALUE);
    if (!nk) return false;
    const int n = snprintf(repl, len, "station.%s", nk);
    if (n < 0 || (size_t)n >= len) return false;
    x.changed++;
    return true;
}
}

bool cmViewsCommitted() { return gCommitted.load(); }
void cmViewsSetCommitted(bool v) { gCommitted.store(v); }

const char* cmViewKey(const char* oldKey, bool total, CmViewCtx ctx)
{
    const int r = rowOfOld(oldKey, total, ctx);
    return r < 0 ? nullptr : COMP_STATION[r].key;
}

int cmViewRef(char* ref, size_t cap, bool total, CmViewCtx ctx)
{
    if (!ref || strncasecmp(ref, "station.", 8)) return 0;
    const char* nk = cmViewKey(ref + 8, total, ctx);
    if (!nk) return 0;
    char out[64];
    const int n = snprintf(out, sizeof out, "station.%s", nk);
    if (n < 0 || (size_t)n >= sizeof out || (size_t)n >= cap) return 0;
    memcpy(ref, out, (size_t)n + 1);
    return 1;
}

int cmViewFormula(char* text, size_t cap, bool total)
{
    if (!text || !text[0] || !cap || !strcasestr(text, "station.")) return 0;
    char out[FORMULA_MAX_LEN + 64];
    Ctx c;
    c.total = total;
    bool any = false;
    if (!formulaRewriteNames(text, mapName, &c, out, sizeof out, &any) || !any || strlen(out) >= cap) return 0;
    strlcpy(text, out, cap);
    return c.changed;
}

int cmViewTemplate(char* text, size_t cap, bool total)
{
    if (!text || !text[0] || !cap || !strcasestr(text, "{station.")) return 0;
    char out[512];
    size_t o = 0;
    int changed = 0;
    for (const char* s = text; *s; ) {
        const char* close = *s == '{' ? strchr(s, '}') : nullptr;
        if (!close || close - s > 64 || strncasecmp(s + 1, "station.", 8)) { if (o + 1 >= sizeof out) return 0; out[o++] = *s++; continue; }
        const char* colon = (const char*)memchr(s, ':', (size_t)(close - s));
        const char* nameEnd = colon ? colon : close;
        char name[65];
        const size_t k = (size_t)(nameEnd - s - 1);
        memcpy(name, s + 1, k); name[k] = '\0';
        char repl[64];
        const char* nk = cmViewKey(name + 8, total, CMV_VALUE);
        size_t add;
        if (nk) {
            add = (size_t)snprintf(repl, sizeof repl, "{station.%s", nk);
            changed++;
        } else { memcpy(repl, s, k + 1); repl[k + 1] = '\0'; add = k + 1; }
        const size_t tail = (size_t)(close - nameEnd + 1);
        if (o + add + tail + 1 >= sizeof out) return 0;
        memcpy(out + o, repl, add); o += add;
        memcpy(out + o, nameEnd, tail); o += tail;
        s = close + 1;
    }
    if (!changed || o >= cap) return 0;
    out[o] = '\0';
    memcpy(text, out, o + 1);
    return changed;
}

bool cmViewHint(const char* name, char* use, size_t len)
{
    if (!name || !use || !len || strncasecmp(name, "station.", 8)) return false;
    const char* nk = cmViewKey(name + 8, true, CMV_VALUE);   // a typed bare "rain" is the new one
    if (!nk) return false;
    snprintf(use, len, "station.%s", nk);
    return true;
}

void cmViewHistoryRefToDisk(const char* ref, char* out, size_t len)
{
    strlcpy(out, ref ? ref : "", len);
    if (cmViewsCommitted() || !ref || strncmp(ref, "station.", 8)) return;
    const int r = stKeyIndex(ref + 8);
    if (r < 0 || !renamed(r) || ambiguous(COMP_STATION[r].legacy)) return;
    snprintf(out, len, "station.%s", COMP_STATION[r].legacy);
}

void cmViewHistoryRefFromDisk(const char* ref, char* out, size_t len)
{
    strlcpy(out, ref ? ref : "", len);
    if (cmViewRef(out, len, true, CMV_HISTORY) == 0) strlcpy(out, ref ? ref : "", len);
}

namespace {
bool formulaField(const char* k)   // cv<digits>f
{
    if (k[0] != 'c' || k[1] != 'v' || !isdigit((unsigned char)k[2])) return false;
    const char* p = k + 2;
    while (isdigit((unsigned char)*p)) p++;
    return p[0] == 'f' && !p[1];
}

int fixText(JsonVariant v, bool formula)
{
    const char* t = v.as<const char*>();
    if (!t || !t[0]) return 0;
    char buf[320];
    strlcpy(buf, t, sizeof buf);
    int n = 0;
    if (formula) n = cmViewFormula(buf, sizeof buf, false);
    else if (!strncasecmp(buf, "station.", 8)) n = cmViewRef(buf, sizeof buf, false, CMV_VALUE);
    else n = cmViewTemplate(buf, sizeof buf, false);
    if (n) v.set(buf);   // copied: a String owned by the document
    return n;
}
}

int cmBackupViews(JsonDocument& doc)
{
    if ((doc["version"] | 0) >= 5) return 0;
    int total = 0;
    for (JsonPair kv : doc["settings"].as<JsonObject>()) {
        if (!kv.value().is<const char*>()) continue;
        total += fixText(kv.value(), formulaField(kv.key().c_str()));
    }
    for (JsonVariant e : doc["valueMeta"].as<JsonArray>()) {
        if (strcmp(e["id"] | "", COMP_STATION_NAME)) continue;
        const char* k = e["key"] | "";
        const char* nk = cmViewKey(k, false, CMV_VALUE);
        if (nk) { e["key"] = (const char*)nk; total++; }   // nk points to the row table (static)
    }
    for (JsonVariant e : doc["history"].as<JsonArray>()) {
        const char* r = e["ref"] | "";
        char buf[64];
        strlcpy(buf, r, sizeof buf);
        if (cmViewRef(buf, sizeof buf, false, CMV_HISTORY)) { e["ref"] = buf; total++; }
    }
    for (JsonVariant ch : doc["dashboard"].as<JsonArray>()) {
        JsonArray curves = ch["curves"];   // named: GCC -Wdangling-reference on the proxy chain
        for (JsonVariant c : curves) {
            char buf[64];
            strlcpy(buf, c["ref"] | "", sizeof buf);
            if (cmViewRef(buf, sizeof buf, false, CMV_HISTORY)) { c["ref"] = buf; total++; }
        }
    }
    return total;
}
