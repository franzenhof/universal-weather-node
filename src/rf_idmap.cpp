#include "rf_idmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool rfIdParse(const char* s, uint32_t& id, const char** end)
{
    char* e = nullptr;
    const unsigned long v = strtoul(s, &e, 16);
    if (end) *end = e;
    id = e == s ? 0 : (uint32_t)v;
    return e != s;
}

void rfIdFormat(uint32_t id, char* out)
{
    snprintf(out, 9, "%08lX", (unsigned long)id);
}

bool rfIdMapFind(const char* list, uint32_t id, const char*& val, size_t& n)
{
    for (const char* p = list; p && *p;) {
        uint32_t v = 0;
        const char* end = nullptr;
        const bool ok = rfIdParse(p, v, &end);
        const char* sep = strchr(p, '|');
        const char* stop = sep ? sep : p + strlen(p);
        if (ok && *end == ':' && v == id) {
            val = end + 1;
            n = (size_t)(stop - end - 1);
            return true;
        }
        p = sep ? sep + 1 : stop;
    }
    return false;
}

bool rfIdMapSet(char* list, size_t len, uint32_t id, const char* value)
{
    char* out = (char*)malloc(len);
    if (!out) return false;
    size_t n = 0;
    out[0] = '\0';
    bool ok = true;
    for (const char* p = list; *p;) {   // keep the valid entries of the other IDs
        const char* sep = strchr(p, '|');
        const char* stop = sep ? sep : p + strlen(p);
        uint32_t v = 0;
        const char* end = nullptr;
        if (rfIdParse(p, v, &end) && *end == ':' && end < stop && v != id && stop > end + 1) {
            const size_t k = (size_t)(stop - p);
            if (n + k + 2 > len) { ok = false; break; }
            if (n) out[n++] = '|';
            memcpy(out + n, p, k);
            n += k;
            out[n] = '\0';
        }
        p = sep ? sep + 1 : stop;
    }
    if (ok && value && *value) {
        const int k = snprintf(out + n, len - n, "%s%lX:%s", n ? "|" : "", (unsigned long)id, value);
        if (k < 0 || (size_t)k >= len - n) ok = false;
    }
    if (ok) memcpy(list, out, strlen(out) + 1);
    free(out);
    return ok;
}
