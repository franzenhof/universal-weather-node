#include "rf_names.h"
#include "globals.h"
#include "lsensors.h"
#include "rf_idmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rfNameClean(char* s)
{
    size_t n = 0;
    for (const char* p = s; *p; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7F || c == '|') continue;
        s[n++] = (char)c;
    }
    s[n] = '\0';
    while (n && s[n - 1] == ' ') s[--n] = '\0';
    size_t lead = 0;
    while (s[lead] == ' ') lead++;
    if (lead) { memmove(s, s + lead, strlen(s + lead) + 1); n -= lead; }
    if (n > RF_NAME_MAX) {   // cut on a character boundary (no continuation byte at the cut)
        n = RF_NAME_MAX;
        while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        s[n] = '\0';
        while (n && s[n - 1] == ' ') s[--n] = '\0';
    }
}

bool rfNameLookup(const char* list, uint32_t id, char* out, size_t len)
{
    if (len) out[0] = '\0';
    const char* val = nullptr;
    size_t n = 0;
    if (!rfIdMapFind(list, id, val, n)) return false;
    if (n >= len) n = len ? len - 1 : 0;
    if (len) { memcpy(out, val, n); out[n] = '\0'; }
    return true;
}

bool rfNameSet(char* list, size_t len, uint32_t id, const char* name)
{
    char clean[RF_NAME_MAX * 2 + 1];
    snprintf(clean, sizeof(clean), "%s", name ? name : "");
    rfNameClean(clean);
    return rfIdMapSet(list, len, id, clean);
}

RfNameBuf rfNameOf(uint32_t id)
{
    RfNameBuf b;
    {
        LogicalSensor e;   // a ★ sensor: the name of its logical sensor
        if (lsGetBySourceId(id, e)) { snprintf(b.s, sizeof b.s, "%s", e.displayName); return b; }
    }
    rfNameLookup(gCfg.rfNames, id, b.s, sizeof(b.s));
    return b;
}

RfLabel rfLabelOf(uint32_t id)
{
    static_assert(sizeof(RfLabel::customId) == LS_CUSTOM_ID_MAX + 1 && sizeof(RfLabel::internalId) == LS_INTERNAL_ID_LEN + 1, "RfLabel fits a logical sensor");
    RfLabel l;
    rfIdFormat(id, l.radio);
    LogicalSensor e;
    if (lsGetBySourceId(id, e)) {
        memcpy(l.customId, e.customId, sizeof l.customId);
        memcpy(l.displayName, e.displayName, sizeof l.displayName);
        memcpy(l.internalId, e.internalId, sizeof l.internalId);
    } else {
        snprintf(l.customId, sizeof l.customId, "rf%s", l.radio);   // never equal to a custom ID (lsCustomIdProblem refuses rf + hex)
        l.internalId[0] = '\0';
        rfNameLookup(gCfg.rfNames, id, l.displayName, sizeof l.displayName);
    }
    return l;
}
