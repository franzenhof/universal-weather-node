#include "config_migrate.h"
#include "names.h"
#include "formula.h"
#include <stdio.h>
#include <string.h>

namespace {
struct FormulaCtx { const LogicalSensorTable* t; int changed = 0, lost = 0; char lostName[48] = ""; };

bool mapName(const char* name, char* repl, size_t len, void* ctx)
{
    FormulaCtx& c = *static_cast<FormulaCtx*>(ctx);
    switch (nameOldSpelling(*c.t, name, false, false, repl, len)) {
        case NO_REWRITE: c.changed++; return true;
        case NO_LOST: if (!c.lost++) strlcpy(c.lostName, name, sizeof c.lostName); return false;
        default: return false;
    }
}

// "<prefix><digits>" -> rest after the digits
bool afterIndex(const char* k, const char* prefix, const char*& rest)
{
    const size_t n = strlen(prefix);
    if (strncmp(k, prefix, n) || k[n] < '0' || k[n] > '9') return false;
    rest = k + n;
    while (*rest >= '0' && *rest <= '9') rest++;
    return true;
}

bool fieldKind(const char* k, CmNameText& kind)
{
    const char* r;
    kind = CMN_TEMPLATE;
    if (!strcmp(k, "whurl") || !strcmp(k, "whbody")) return true;
    if (afterIndex(k, "a", r)) return !strcmp(r, "_msg") || !strcmp(r, "_cmsg");
    if (afterIndex(k, "cu", r)) return !strcmp(r, "url") || !strcmp(r, "body");
    if (afterIndex(k, "dc", r)) return !strcmp(r, "t") || (r[0] == 'l' && r[1] >= '0' && r[1] <= '9' && !r[2]);
    if (afterIndex(k, "vs", r)) { kind = CMN_SOURCE; return r[0] == '_' && r[1]; }
    if (afterIndex(k, "cv", r)) { kind = CMN_FORMULA; return !strcmp(r, "f"); }
    return false;
}

void note(char* notes, size_t len, const char* what, const char* msg, const char* name)
{
    if (!notes || !len) return;
    const size_t at = strlen(notes);
    if (at + 1 < len) snprintf(notes + at, len - at, "%s: %s%s%s\n", what, name ? name : "", name ? ": " : "", msg);
}
} // namespace

int cmNamesRewrite(char* text, size_t cap, CmNameText kind, const LogicalSensorTable& t, const char* what, char* notes, size_t notesLen)
{
    if (!text || !text[0] || !cap) return 0;
    char out[320];   // the longest stored text (custom upload body: 256)
    int changed = 0, lost = 0;
    char lostName[48] = "";
    bool fit = true;
    if (kind == CMN_FORMULA) {
        FormulaCtx c;
        c.t = &t;
        bool any = false;
        fit = formulaRewriteNames(text, mapName, &c, out, sizeof out, &any);
        changed = any ? c.changed : 0;
        lost = c.lost;
        strlcpy(lostName, c.lostName, sizeof lostName);
    } else if (kind == CMN_SOURCE) {
        char use[48];
        switch (nameOldSpelling(t, text, true, true, use, sizeof use)) {
            case NO_REWRITE: strlcpy(out, use, sizeof out); changed = 1; break;
            case NO_LOST: lost = 1; strlcpy(lostName, text, sizeof lostName); break;
            default: break;
        }
    } else {
        fit = namesMigrateTemplate(t, text, out, sizeof out, &changed, &lost, lostName, sizeof lostName);
    }
    if (lost) note(notes, notesLen, what, "not in the sensor list, no value", lostName);
    if (!changed) return 0;
    if (!fit || strlen(out) >= cap) { note(notes, notesLen, what, "rewritten text does not fit, kept", nullptr); return 0; }
    strlcpy(text, out, cap);
    return changed;
}

int cmBackupNames(JsonObject set, const LogicalSensorTable& t, char* notes, size_t notesLen)
{
    int total = 0;
    for (JsonPair kv : set) {
        const char* k = kv.key().c_str();
        CmNameText kind;
        if (!fieldKind(k, kind) || !kv.value().is<const char*>()) continue;
        char buf[320];
        strlcpy(buf, kv.value().as<const char*>(), sizeof buf);
        const int n = cmNamesRewrite(buf, sizeof buf, kind, t, k, notes, notesLen);
        if (n) { kv.value().set(buf); total += n; }
    }
    return total;
}
