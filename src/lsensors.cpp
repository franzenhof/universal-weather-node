#include "lsensors.h"
#include "rf_names.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <new>
#include "psram.h"
#include "reset_in_place.h"

// The one place that writes entries (friend of LogicalSensorTable): the mutators below.
struct LsAccess {
    static LogicalSensor& at(LogicalSensorTable& t, int i) { return t.s_[i]; }
    static void           bump(LogicalSensorTable& t) { t.gen_++; }
};

int LogicalSensorTable::count() const
{
    int n = 0;
    while (n < LS_MAX && s_[n].internalId[0]) n++;
    return n;
}

int lsMineCount(const LogicalSensorTable& t)
{
    int n = 0;
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) if (!lsIsBoard(t[i])) n++;
    return n;
}

int lsMineAt(const LogicalSensorTable& t, int k)
{
    if (k < 0) return -1;
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) if (!lsIsBoard(t[i]) && k-- == 0) return i;
    return -1;
}

int lsMinePos(const LogicalSensorTable& t, int idx)
{
    if (idx < 0 || idx >= LS_MAX || !t[idx].internalId[0] || lsIsBoard(t[idx])) return -1;
    int k = 0;
    for (int i = 0; i < idx; i++) if (!lsIsBoard(t[i])) k++;
    return k;
}

namespace {

// Where a new entry goes (the order invariant, lsensors.h): a board entry into the
// board block sorted by sourceId, a ★ entry at the end. -1 = that class is full.
int insertPos(const LogicalSensorTable& t, uint32_t sourceId)
{
    const int n = t.count(), mine = lsMineCount(t);
    if ((sourceId & 0xFF000000UL) != LS_BOARD_ID_BASE) return mine >= LS_MINE_MAX ? -1 : n;
    if (n - mine >= LS_BOARD_MAX || n >= LS_MAX) return -1;
    int pos = 0;
    while (pos < n && lsIsBoard(t[pos]) && t[pos].sourceId < sourceId) pos++;
    return pos;
}

void insertAt(LogicalSensorTable& t, int pos, const LogicalSensor& e)
{
    for (int i = t.count(); i > pos; i--) LsAccess::at(t, i) = t[i - 1];
    LsAccess::at(t, pos) = e;
}

// Every built-in placeholder name of the uploads, alarms and OLED screens
// (ph_live.cpp, oled_screens.cpp): a custom ID must neither equal one nor be the
// part before its "_" ("rain" + "_day"; "series" from the custom series' {series_<n>}).
const char* const BUILTIN[] = {
    "temp", "hum", "dew", "feels", "qnh", "press", "ptend3h", "wind", "gust", "dir",
    "wind_10m", "gust_10m", "dir_10m", "bft", "windrun_day",
    "rain_day", "rain_1h", "rain_24h", "rain_event", "rain_rate", "uv", "lux", "solar",
    "time_local", "time_utc", "epoch", "station", "lat", "lon",
    "clock", "date", "date_full", "ip", "u_temp", "u_wind", "u_rain", "u_rate", "u_press",
    "series_n",
};

bool isHex(char c) { return isxdigit((unsigned char)c) != 0; }

} // namespace

bool lsCustomIdIsRadioDefault(const char* customId)
{
    if (!customId) return false;
    for (int i = 0; i < 8; i++) if (!isHex(customId[i])) return false;
    const char* s = customId + 8;
    if (!*s) return true;
    if ((*s != '_' && *s != '-') || !isdigit((unsigned char)s[1])) return false;
    for (s++; *s; s++) if (!isdigit((unsigned char)*s)) return false;
    return true;
}

LsIdProblem lsCustomIdCheck(const char* customId)
{
    const size_t n = customId ? strlen(customId) : 0;
    if (n == 0) return LS_ID_EMPTY;
    if (n > LS_CUSTOM_ID_MAX) return LS_ID_TOO_LONG;
    for (size_t i = 0; i < n; i++) {
        const char c = customId[i];
        if (!isalnum((unsigned char)c) && c != '_' && c != '-') return LS_ID_CHARS;
    }
    if (n == LS_INTERNAL_ID_LEN && (customId[0] == 'L' || customId[0] == 'l')) {
        bool hex = true;
        for (size_t i = 1; i < n; i++) hex &= isHex(customId[i]);
        if (hex) return LS_ID_LOOKS_INTERNAL;
    }
    if (n > 2 && (customId[0] == 'r' || customId[0] == 'R') && (customId[1] == 'f' || customId[1] == 'F')) {
        bool hex = true;
        for (size_t i = 2; i < n; i++) hex &= isHex(customId[i]);
        if (hex) return LS_ID_LOOKS_LEGACY;
    }
    for (const char* b : BUILTIN) {
        if (!strcasecmp(b, customId)) return LS_ID_BUILTIN;
        const size_t bl = strlen(b);
        if (bl > n && b[n] == '_' && !strncasecmp(b, customId, n)) return LS_ID_BUILTIN_START;
    }
    return LS_ID_OK;
}

const char* lsCustomIdProblem(const char* customId)
{
    static const char* const TEXT[] = { nullptr, "empty", "too long (16 characters at most)", "only a-z, 0-9, _ and -",
        "looks like an internal ID (L + 6 hex digits)", "looks like an old wireless placeholder (rf + number)",
        "a built-in placeholder name", "the start of a built-in placeholder name" };
    return TEXT[lsCustomIdCheck(customId)];
}

int lsFindByInternalId(const LogicalSensorTable& t, const char* internalId)
{
    if (!internalId || !internalId[0]) return -1;
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) if (!strcmp(t[i].internalId, internalId)) return i;
    return -1;
}

int lsFindByCustomId(const LogicalSensorTable& t, const char* customId)
{
    if (!customId || !customId[0]) return -1;
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) if (!strcasecmp(t[i].customId, customId)) return i;
    return -1;
}

int lsFindBySourceId(const LogicalSensorTable& t, uint32_t sourceId)
{
    if (!sourceId) return -1;
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) if (t[i].sourceId == sourceId) return i;
    return -1;
}

void lsNewInternalId(const LogicalSensorTable& t, uint32_t (*rnd)(), char out[LS_INTERNAL_ID_LEN + 1])
{
    do snprintf(out, LS_INTERNAL_ID_LEN + 1, "L%06lX", (unsigned long)(rnd() & 0xFFFFFFUL));
    while (lsFindByInternalId(t, out) >= 0);
}

// 1..4 for the table ID of a network slot (net_sensor.h NET_ID_BASE + n), else 0.
static int lsNetDefaultSlot(uint32_t sourceId)
{
    const uint32_t n = sourceId ^ 0xE1000000UL;
    return n >= 1 && n <= 4 ? (int)n : 0;
}

int lsAdd(LogicalSensorTable& t, uint32_t sourceId, const char* displayName, uint32_t (*rnd)())
{
    if (!sourceId || lsFindBySourceId(t, sourceId) >= 0) return -1;
    const int pos = insertPos(t, sourceId);
    if (pos < 0) return -1;
    LogicalSensor e;
    lsNewInternalId(t, rnd, e.internalId);
    char base[9];
    const int net = lsNetDefaultSlot(sourceId);
    if (net) snprintf(base, sizeof base, "net%d", net);   // a network slot: readable (net1 .. net4), not E1000001
    else     snprintf(base, sizeof base, "%08lX", (unsigned long)sourceId);
    snprintf(e.customId, sizeof e.customId, "%s", base);
    // "_2", "_3" ... until unique ('_', not '-': a formula reads a '-' as a minus unless the longer name is known); the table
    // holds far fewer than 1000 entries (% 1000: the compiler sees the bound)
    for (unsigned k = 2; k < 1000 && lsFindByCustomId(t, e.customId) >= 0; k++) snprintf(e.customId, sizeof e.customId, "%s_%u", base, k % 1000u);
    if (displayName) {
        snprintf(e.displayName, sizeof e.displayName, "%s", displayName);
        rfNameClean(e.displayName);
    }
    e.sourceId = sourceId;
    insertAt(t, pos, e);
    LsAccess::bump(t);
    return pos;
}

bool lsSetCustomId(LogicalSensorTable& t, int idx, const char* customId)
{
    if (idx < 0 || idx >= t.count() || lsCustomIdProblem(customId)) return false;
    const int other = lsFindByCustomId(t, customId);
    if (other >= 0 && other != idx) return false;
    snprintf(LsAccess::at(t, idx).customId, sizeof(LsAccess::at(t, idx).customId), "%s", customId);
    return true;
}

bool lsSetDisplayName(LogicalSensorTable& t, int idx, const char* name)
{
    if (idx < 0 || idx >= t.count()) return false;
    snprintf(LsAccess::at(t, idx).displayName, sizeof(LsAccess::at(t, idx).displayName), "%s", name ? name : "");
    return true;
}

bool lsSetMinRssi(LogicalSensorTable& t, int idx, int8_t dbm)
{
    if (idx < 0 || idx >= t.count()) return false;
    LsAccess::at(t, idx).minRssiDbm = dbm;
    return true;
}

bool lsRebindRadioId(LogicalSensorTable& t, int idx, uint32_t radioId)
{
    if (idx < 0 || idx >= t.count() || !radioId) return false;
    const int other = lsFindBySourceId(t, radioId);
    if (other >= 0 && other != idx) return false;
    LsAccess::at(t, idx).sourceId = radioId;
    LsAccess::bump(t);
    return true;
}

void lsRemove(LogicalSensorTable& t, int idx)
{
    const int n = t.count();
    if (idx < 0 || idx >= n) return;
    for (int i = idx; i + 1 < n; i++) LsAccess::at(t, i) = t[i + 1];
    LsAccess::at(t, n - 1) = LogicalSensor();
    LsAccess::bump(t);
}

void lsMove(LogicalSensorTable& t, int idx, int delta)
{
    const int j = idx + delta, n = t.count();
    if (idx < 0 || idx >= n || j < 0 || j >= n || lsIsBoard(t[idx]) || lsIsBoard(t[j])) return;   // never across the board block
    const LogicalSensor tmp = t[idx];
    LsAccess::at(t, idx) = t[j];
    LsAccess::at(t, j) = tmp;
}

std::vector<uint32_t> lsRadioIds(const LogicalSensorTable& t)
{
    std::vector<uint32_t> ids;
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) if (t[i].sourceId && !lsIsBoard(t[i])) ids.push_back(t[i].sourceId);
    return ids;
}

size_t lsPack(const LogicalSensorTable& t, uint8_t* out, size_t len)
{
    const int n = t.count();
    const size_t need = 2 + LS_REC_SIZE * (size_t)n;
    if (len < need) return 0;
    memset(out, 0, need);
    out[0] = LS_BLOB_VERSION;
    out[1] = (uint8_t)n;
    uint8_t* p = out + 2;
    for (int i = 0; i < n; i++) {
        const LogicalSensor& e = t[i];
        memcpy(p, e.internalId, sizeof e.internalId);   p += sizeof e.internalId;
        memcpy(p, e.customId, sizeof e.customId);   p += sizeof e.customId;
        memcpy(p, e.displayName, sizeof e.displayName); p += sizeof e.displayName;
        for (int b = 0; b < 4; b++) *p++ = (uint8_t)(e.sourceId >> (8 * b));
        *p++ = (uint8_t)e.minRssiDbm;
        *p++ = e.flags;
    }
    return need;
}

bool lsEqual(const LogicalSensorTable& a, const LogicalSensorTable& b)
{
    if (a.count() != b.count()) return false;
    for (int i = 0; i < a.count(); i++) {
        const LogicalSensor &x = a[i], &y = b[i];
        if (strcmp(x.internalId, y.internalId) || strcmp(x.customId, y.customId) || strcmp(x.displayName, y.displayName) || x.sourceId != y.sourceId || x.minRssiDbm != y.minRssiDbm || x.flags != y.flags)
            return false;
    }
    return true;
}

bool lsAppend(LogicalSensorTable& t, const LogicalSensor& e)
{
    if (!lsIsInternalId(e.internalId) || lsCustomIdProblem(e.customId) || lsFindByInternalId(t, e.internalId) >= 0 || lsFindByCustomId(t, e.customId) >= 0 ||
        (e.sourceId && lsFindBySourceId(t, e.sourceId) >= 0))
        return false;
    const int pos = insertPos(t, e.sourceId);
    if (pos < 0) return false;
    LogicalSensor c = e;
    rfNameClean(c.displayName);
    insertAt(t, pos, c);
    LsAccess::bump(t);
    return true;
}

bool lsUnpack(LogicalSensorTable& t, const uint8_t* in, size_t len)
{
    resetInPlace(t);
    // version 1 = the released 4.0.x layout: no flags byte, no board entries (every entry is a ★ entry)
    // migration from 4.0.x backups (docs/design/inputs-values-outputs.md, Migration)
    const bool v1 = len >= 2 && in && in[0] == 1;
    const size_t rec = v1 ? LS_REC_SIZE_V1 : LS_REC_SIZE;
    if (!in || len < 2 || (in[0] != LS_BLOB_VERSION && !v1) || in[1] > LS_MAX || len != 2 + rec * in[1]) return false;
    const uint8_t* p = in + 2;
    for (int i = 0; i < in[1]; i++) {
        LogicalSensor e;
        memcpy(e.internalId, p, sizeof e.internalId);   p += sizeof e.internalId;
        memcpy(e.customId, p, sizeof e.customId);   p += sizeof e.customId;
        memcpy(e.displayName, p, sizeof e.displayName); p += sizeof e.displayName;
        e.internalId[sizeof e.internalId - 1] = e.customId[sizeof e.customId - 1] = e.displayName[sizeof e.displayName - 1] = '\0';   // never trust stored strings
        e.sourceId = 0;
        for (int b = 0; b < 4; b++) e.sourceId |= (uint32_t)*p++ << (8 * b);
        e.minRssiDbm = (int8_t)*p++;
        e.flags = v1 ? 0 : *p++;
        lsAppend(t, e);
    }
    // a network entry still on the hex default (E1000001) gets the readable one (net1); a user-set ID, or a taken net<n>, stays
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++) {
        const int net = lsNetDefaultSlot(t[i].sourceId);
        char hex[9], want[9];
        snprintf(hex, sizeof hex, "%08lX", (unsigned long)t[i].sourceId);
        snprintf(want, sizeof want, "net%d", net);
        if (net && !strcmp(t[i].customId, hex) && lsFindByCustomId(t, want) < 0) snprintf(LsAccess::at(t, i).customId, sizeof(LsAccess::at(t, i).customId), "%s", want);
    }
    return true;
}

// ---- the node's table (lsensors.h): private, in the PSRAM, every access under TablesGuard ----
namespace {
LogicalSensorTable* allocNode()
{
    void* p = bigAlloc(sizeof(LogicalSensorTable));   // PSRAM (internal RAM without)
    if (!p) p = malloc(sizeof(LogicalSensorTable));
    if (!p) abort();   // 3 KB at first use
    return new (p) LogicalSensorTable();
}
LogicalSensorTable& node() { static LogicalSensorTable* const t = allocNode(); return *t; }   // thread-safe first use
}

#ifdef UWN_HOST_TEST_ACCESS
LogicalSensorTable& lsTestTable() { return node(); }
#endif

uint8_t lsKindOf(const LogicalSensor& e)
{
    switch (e.sourceId >> 24) {
        case 0xE3: return LSK_BOARD;
        case 0xE1: return LSK_NETWORK;
        case 0xE2: return LSK_COMPUTED;
        default:   return LSK_RADIO;
    }
}

namespace {
bool fill(int i, LogicalSensor& out, int* idx)
{
    if (idx) *idx = i;
    out = i >= 0 ? node()[i] : LogicalSensor();
    return i >= 0;
}
}

bool lsGet(int idx, LogicalSensor& out)
{
    TablesGuard g;
    return fill(idx >= 0 && idx < node().count() ? idx : -1, out, nullptr);
}
bool lsGetByInternalId(const char* internalId, LogicalSensor& out, int* idx)
{
    TablesGuard g;
    return fill(lsFindByInternalId(node(), internalId), out, idx);
}
bool lsGetByCustomId(const char* customId, LogicalSensor& out, int* idx)
{
    TablesGuard g;
    return fill(lsFindByCustomId(node(), customId), out, idx);
}
bool lsGetBySourceId(uint32_t sourceId, LogicalSensor& out, int* idx)
{
    TablesGuard g;
    return fill(lsFindBySourceId(node(), sourceId), out, idx);
}
bool lsMineEntry(int k, LogicalSensor& out, int* idx)
{
    TablesGuard g;
    return fill(lsMineAt(node(), k), out, idx);
}
int lsMinePosBySourceId(uint32_t sourceId)
{
    TablesGuard g;
    return lsMinePos(node(), lsFindBySourceId(node(), sourceId));
}
uint32_t lsGen()  { TablesGuard g; return node().gen(); }
int      lsCount() { TablesGuard g; return node().count(); }
int      lsMineCount() { TablesGuard g; return lsMineCount(node()); }

int lsMineIds(uint32_t (&out)[LS_MINE_MAX])
{
    int n = 0;
    TablesGuard g;
    const LogicalSensorTable& t = node();
    for (int i = 0; i < LS_MAX && t[i].internalId[0]; i++)
        if (t[i].sourceId && !lsIsBoard(t[i]) && n < LS_MINE_MAX) out[n++] = t[i].sourceId;
    return n;
}

void lsForEachImpl(uint8_t kinds, LsEachFn fn, void* ctx)
{
    for (int i = 0; i < LS_MAX; i++) {
        LogicalSensor c;   // one entry (56 bytes) at a time, the lock is not held while fn runs
        {
            TablesGuard g;
            if (i >= node().count()) return;
            c = node()[i];
        }
        if (!(lsKindOf(c) & kinds)) continue;
        if (!fn(i, c, ctx)) return;
    }
}
void lsWithTableImpl(LsViewFn fn, void* ctx) { TablesGuard g; fn(node(), ctx); }
void lsEditImpl(LsEditFn fn, void* ctx)      { TablesGuard g; fn(node(), ctx); }
void lsSnapshotTable(LogicalSensorTable& out) { TablesGuard g; out = node(); }
void lsReplace(const LogicalSensorTable& t)   { TablesGuard g; node() = t; }
bool lsSetDisplayName(int idx, const char* name)     { TablesGuard g; return lsSetDisplayName(node(), idx, name); }
bool lsSetMinRssi(int idx, int8_t dbm)               { TablesGuard g; return lsSetMinRssi(node(), idx, dbm); }
