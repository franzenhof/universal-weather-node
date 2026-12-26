#include "rf_minrssi.h"
#include "lsensors.h"
#include "rf_idmap.h"
#include "rf_sensors.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

bool rfMinRssiParse(const char* text, int& dbm)
{
    dbm = 0;
    while (text && isspace((unsigned char)*text)) text++;
    if (!text || !*text) return true;
    char* end = nullptr;
    const long v = strtol(text, &end, 10);
    if (end == text) return false;
    while (isspace((unsigned char)*end)) end++;
    if (strncasecmp(end, "dBm", 3) == 0) end += 3;
    while (isspace((unsigned char)*end)) end++;
    if (*end) return false;
    if (v == 0) return true;   // 0 = none
    if (v < RF_MINRSSI_LO || v > RF_MINRSSI_HI) return false;
    dbm = (int)v;
    return true;
}

int rfMinRssiLookup(const char* list, uint32_t id)
{
    const char* val = nullptr;
    size_t n = 0;
    if (!rfIdMapFind(list, id, val, n)) return 0;
    char num[12];
    if (n >= sizeof(num)) return 0;
    memcpy(num, val, n);
    num[n] = '\0';
    int d;
    return rfMinRssiParse(num, d) ? d : 0;
}

bool rfMinRssiSet(char* list, size_t len, uint32_t id, int dbm)
{
    if (dbm != 0 && (dbm < RF_MINRSSI_LO || dbm > RF_MINRSSI_HI)) return false;
    char num[12];
    snprintf(num, sizeof num, "%d", dbm);
    return rfIdMapSet(list, len, id, dbm ? num : nullptr);
}

int rfMinRssiOf(uint32_t id)
{
    {
        LogicalSensor e;   // a ★ sensor: the minimum of its logical sensor
        if (lsGetBySourceId(id, e)) return e.minRssiDbm;
    }
    return rfListsMinRssi(id);   // the parsed list (rf_sensors.h RfIdLists): never the text another task may be writing
}
