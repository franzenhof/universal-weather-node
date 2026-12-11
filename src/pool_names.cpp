#include "pool_names.h"
#include "value_read.h"
#include "value_pool.h"
#include "sources.h"
#include "net_sensor.h"
#include "ph_live.h"
#include "lsensors.h"
#include "names.h"
#include <ctype.h>
#include <string.h>

namespace {
bool isNameChar(char c) { return isalnum((unsigned char)c) || c == '_' || c == '.' || c == '@'; }

// out already holds name as one of its comma separated entries
bool listed(const char* out, const char* name)
{
    const size_t n = strlen(name);
    for (const char* p = out; *p;) {
        const char* e = strstr(p, ", ");
        const size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == n && !strncmp(p, name, n)) return true;
        if (!e) break;
        p = e + 2;
    }
    return false;
}

// a name of the pool (not fixed) value of a network sensor that has not arrived
bool missing(const char* name)
{
    NameRef r;
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(name, t, r); });
    if (!ok || r.kind != NK_VALUE || !r.owner || netSlotOfId(r.owner) < 0) return false;
    for (int k = 0; k < PH_RF_FIELD_COUNT; k++) if (!strcmp(r.key, phRfField(k))) return false;
    return vpFind(r.owner, r.key) < 0;
}
}

int notReceivedNames(const char* text, bool inBraces, char* out, size_t outLen)
{
    if (!text || !out || !outLen) return 0;
    int added = 0, depth = 0;
    for (const char* p = text; *p;) {
        if (*p == '{') { depth++; p++; continue; }
        if (*p == '}') { if (depth) depth--; p++; continue; }
        if (!isNameChar(*p)) { p++; continue; }
        const char* s = p;
        while (isNameChar(*p)) p++;
        char name[48];
        size_t n = (size_t)(p - s);
        while (n && s[n - 1] == '.') n--;   // "sentence end."
        if ((inBraces && !depth) || n == 0 || n >= sizeof(name) || !memchr(s, '.', n)) continue;
        if (!isalpha((unsigned char)s[0]) && s[0] != '@') continue;   // numbers, "1.5"
        memcpy(name, s, n); name[n] = '\0';
        if (!missing(name) || listed(out, name)) continue;
        const size_t used = strlen(out);
        if (used + n + 3 > outLen) return added;
        if (used) { out[used] = ','; out[used + 1] = ' '; memcpy(out + used + 2, name, n + 1); }
        else memcpy(out, name, n + 1);
        added++;
    }
    return added;
}
