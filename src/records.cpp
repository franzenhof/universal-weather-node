#include "records.h"
#include "time_source.h"
#include "units.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

const char* const REC_STATION_REFS[RQ_COUNT] = { "station.temp", "station.hum", "station.qnh", "station.gust", "station.rain.rate" };

namespace {
constexpr uint32_t RECORDS_MAGIC = 0x52454331;    // "REC1": the "v1" blob (the station's part)
constexpr uint32_t RECORDS2_MAGIC = 0x52454332;   // "REC2": the "v2" blob (the store)

uint32_t ymdOf(const struct tm& t) { return (uint32_t)((t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday); }

uint32_t fnv1a(const uint8_t* p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

void isoTime(char* out, size_t len, uint32_t t)
{
    time_t tt = (time_t)t;
    struct tm u;
    gmtime_r(&tt, &u);
    snprintf(out, len, "%04d-%02d-%02dT%02d:%02d:%02dZ", u.tm_year + 1900, u.tm_mon + 1, u.tm_mday, u.tm_hour, u.tm_min, u.tm_sec);
}

int stationQty(const char* ref)
{
    for (int q = 0; q < RQ_COUNT; q++) if (!strcmp(ref, REC_STATION_REFS[q])) return q;
    return -1;
}

bool newerMagic(const uint8_t* in, size_t len, uint32_t mine)
{
    if (!in || len < 4) return false;
    uint32_t magic;
    memcpy(&magic, in, 4);
    // "REC" + the version digit in the lowest byte (little-endian in flash)
    return (magic & 0xFFFFFF00u) == (mine & 0xFFFFFF00u) && (magic & 0xFFu) > (mine & 0xFFu);
}
} // namespace

bool recLocked(const char* ref) { return ref && stationQty(ref) >= 0; }

int recFind(const RecStore& s, const char* ref)
{
    if (!ref) return -1;
    for (int i = 0; i < s.n; i++) if (!strcmp(s.e[i].ref, ref)) return i;
    return -1;
}

bool recAdd(RecStore& s, const char* ref)
{
    if (!ref || !ref[0] || strlen(ref) >= REC_REF_LEN) return false;
    if (recFind(s, ref) >= 0) return true;
    if (s.n >= REC_VALUES_MAX) return false;
    RecEntry& e = s.e[s.n++];
    memset(&e, 0, sizeof e);
    strlcpy(e.ref, ref, sizeof e.ref);
    const int q = stationQty(ref);
    e.maxOnly = q >= 0 && !recHasMin((uint8_t)q);
    return true;
}

bool recRemove(RecStore& s, const char* ref)
{
    const int i = recFind(s, ref);
    if (i < 0 || recLocked(ref)) return false;
    for (int j = i; j + 1 < s.n; j++) s.e[j] = s.e[j + 1];
    memset(&s.e[--s.n], 0, sizeof(RecEntry));
    return true;
}

void recDefaults(RecStore& s)
{
    for (int q = 0; q < RQ_COUNT; q++) recAdd(s, REC_STATION_REFS[q]);
}

int recRename(RecStore& s, const char* iid, const char* from, const char* to)
{
    char f[REC_REF_LEN], t[REC_REF_LEN];
    if ((size_t)snprintf(f, sizeof f, "@%s.%s", iid, from) >= sizeof f || (size_t)snprintf(t, sizeof t, "@%s.%s", iid, to) >= sizeof t) return 0;
    const int i = recFind(s, f);
    if (i < 0 || recFind(s, t) >= 0) return 0;
    strlcpy(s.e[i].ref, t, sizeof s.e[i].ref);
    return 1;
}

bool recRoll(RecStore& s, const struct tm& local)
{
    const uint32_t ymd = ymdOf(local);
    if (ymd == s.ymd || ymdSteppedBack((int32_t)ymd, (int32_t)s.ymd)) return false;   // stepped back over midnight: stay
    const bool month = s.ymd && ymd / 100 != s.ymd / 100, year = s.ymd && ymd / 10000 != s.ymd / 10000;
    for (int i = 0; i < s.n; i++) {
        RecSet& r = s.e[i].s;
        if (s.ymd) {   // after a gap of several days "yesterday" is the last day the node saw
            r.mn[RP_YESTERDAY] = r.mn[RP_TODAY];
            r.mx[RP_YESTERDAY] = r.mx[RP_TODAY];
        }
        if (month) r.mn[RP_MONTH] = r.mx[RP_MONTH] = RecVal{};
        if (year) r.mn[RP_YEAR] = r.mx[RP_YEAR] = RecVal{};
        r.mn[RP_TODAY] = r.mx[RP_TODAY] = RecVal{};
    }
    if (month) s.rainDay[0] = RecVal{};
    if (year) s.rainDay[1] = RecVal{};
    s.ymd = ymd;
    return true;
}

void recUpdate(RecStore& s, int i, float v, uint32_t t, float tol)
{
    if (i < 0 || i >= s.n || !isfinite(v) || !t) return;
    RecEntry& e = s.e[i];
    static const uint8_t periods[] = { RP_TODAY, RP_MONTH, RP_YEAR, RP_ALL };
    for (uint8_t p : periods) {
        RecVal& mx = e.s.mx[p];
        if (!mx.t || v > mx.v + tol) mx = RecVal{ v, t };
        if (!e.maxOnly) {
            RecVal& mn = e.s.mn[p];
            if (!mn.t || v < mn.v - tol) mn = RecVal{ v, t };
        }
    }
}

void recDailyRain(RecStore& s, float mm)
{
    const uint32_t t = s.ymd;   // the local date (yyyymmdd), not a time
    if (!isfinite(mm) || mm <= 0.0f || !t) return;
    for (RecVal& d : s.rainDay)
        if (!d.t || mm > d.v) d = RecVal{ mm, t };
}

void recReset(RecStore& s, bool allTime)
{
    for (int i = 0; i < s.n; i++) {
        RecSet& r = s.e[i].s;
        for (int p = 0; p < RP_COUNT; p++)
            if (allTime || p != RP_ALL) r.mn[p] = r.mx[p] = RecVal{};
    }
    s.rainDay[0] = s.rainDay[1] = RecVal{};
    if (allTime) s.rainDay[2] = RecVal{};
}

namespace {
int64_t localMidnightOf(struct tm t, int dayShift, bool firstOfMonth, bool firstOfYear)
{
    t.tm_hour = t.tm_min = t.tm_sec = 0;
    if (firstOfYear) t.tm_mon = 0;
    if (firstOfYear || firstOfMonth) t.tm_mday = 1;
    t.tm_mday += dayShift;
    t.tm_isdst = -1;
    return (int64_t)mktime(&t);
}
} // namespace

int recRebuild(RecStore& s, int i, int64_t from, int64_t to, const struct tm& nowLocal, int64_t nowEpoch, RecExtremeFn fn, void* ctx)
{
    if (i < 0 || i >= s.n || !fn) return 0;
    RecEntry& e = s.e[i];
    const int64_t today = localMidnightOf(nowLocal, 0, false, false);
    int64_t lo[RP_COUNT], hi[RP_COUNT];
    lo[RP_TODAY] = today;                                           hi[RP_TODAY] = nowEpoch + 600;
    lo[RP_YESTERDAY] = localMidnightOf(nowLocal, -1, false, false); hi[RP_YESTERDAY] = today;
    lo[RP_MONTH] = localMidnightOf(nowLocal, 0, true, false);       hi[RP_MONTH] = nowEpoch + 600;
    lo[RP_YEAR] = localMidnightOf(nowLocal, 0, false, true);        hi[RP_YEAR] = nowEpoch + 600;
    lo[RP_ALL] = 0;                                                 hi[RP_ALL] = nowEpoch + 600;
    int changed = 0;
    for (int p = 0; p < RP_COUNT; p++) {
        for (int m = 0; m < 2; m++) {
            const bool wantMax = m == 1;
            if (!wantMax && e.maxOnly) continue;
            RecVal& rv = wantMax ? e.s.mx[p] : e.s.mn[p];
            if (!rv.t || (int64_t)rv.t < from || (int64_t)rv.t > to) continue;
            RecVal n{};
            if (!fn(e.ref, wantMax, lo[p], hi[p], n, ctx)) n = RecVal{};
            rv = n;
            changed++;
        }
    }
    return changed;
}

// ---- "v2" ----
size_t recEncode(const RecStore& s, uint8_t* out, size_t len)
{
    size_t o = 0;
    auto put = [&](const void* p, size_t n) { if (o + n > len) { o = len + 1; return; } memcpy(out + o, p, n); o += n; };
    const uint32_t magic = RECORDS2_MAGIC;
    put(&magic, 4);
    put(&s.ymd, 4);
    put(s.rainDay, sizeof s.rainDay);
    const uint8_t n = (uint8_t)(s.n < 0 ? 0 : s.n > REC_VALUES_MAX ? REC_VALUES_MAX : s.n);
    put(&n, 1);
    for (int i = 0; i < n; i++) {
        const RecEntry& e = s.e[i];
        const uint8_t l = (uint8_t)strnlen(e.ref, REC_REF_LEN - 1);
        put(&l, 1);
        put(e.ref, l);
        put(&e.maxOnly, 1);
        put(&e.s, sizeof e.s);
    }
    if (o > len || o + 4 > len) return 0;
    const uint32_t h = fnv1a(out, o);
    memcpy(out + o, &h, 4);
    return o + 4;
}

void recClear(RecStore& s)
{
    s.ymd = 0;
    memset(s.rainDay, 0, sizeof s.rainDay);
    s.n = 0;
    memset(s.e, 0, sizeof s.e);
}

// Two passes: the whole blob is checked first, then decoded straight into out (no ~4 KB temporary: the caller's buffer is in the
// PSRAM, the web task's stack is small). An invalid blob leaves out untouched.
bool recDecode(const uint8_t* in, size_t len, RecStore& out)
{
    if (!in || len < 4 + 4 + sizeof(out.rainDay) + 1 + 4) return false;
    uint32_t magic, h;
    memcpy(&magic, in, 4);
    memcpy(&h, in + len - 4, 4);
    if (magic != RECORDS2_MAGIC || h != fnv1a(in, len - 4)) return false;
    const size_t end = len - 4;
    const size_t head = 4 + 4 + sizeof(out.rainDay);
    const uint8_t n = in[head];
    if (n > REC_VALUES_MAX) return false;
    size_t o = head + 1;
    for (int i = 0; i < n; i++) {
        if (o + 1 > end) return false;
        const uint8_t l = in[o++];
        if (!l || l >= REC_REF_LEN || o + l + 1 + sizeof(RecSet) > end) return false;
        o += l + 1 + sizeof(RecSet);
    }
    if (o != end) return false;
    recClear(out);
    memcpy(&out.ymd, in + 4, 4);
    memcpy(out.rainDay, in + 8, sizeof out.rainDay);
    o = head + 1;
    for (int i = 0; i < n; i++) {
        const uint8_t l = in[o++];
        RecEntry& e = out.e[out.n++];
        memcpy(e.ref, in + o, l); e.ref[l] = '\0'; o += l;
        e.maxOnly = in[o++] ? 1 : 0;
        memcpy(&e.s, in + o, sizeof e.s); o += sizeof e.s;
    }
    return true;
}

bool recBlobIsNewer(const uint8_t* in, size_t len) { return newerMagic(in, len, RECORDS2_MAGIC); }

// ---- the station's part, "v1" ----
void recToLegacy(const RecStore& s, Records& out)
{
    out = Records();
    out.ymd = s.ymd;
    memcpy(out.rainDay, s.rainDay, sizeof out.rainDay);
    for (int q = 0; q < RQ_COUNT; q++) {
        const int i = recFind(s, REC_STATION_REFS[q]);
        if (i < 0) continue;
        memcpy(out.mn[q], s.e[i].s.mn, sizeof out.mn[q]);
        memcpy(out.mx[q], s.e[i].s.mx, sizeof out.mx[q]);
        if (!recHasMin((uint8_t)q)) memset(out.mn[q], 0, sizeof out.mn[q]);
    }
}

void recFromLegacy(const Records& r, RecStore& out)
{
    recClear(out);
    out.ymd = r.ymd;
    memcpy(out.rainDay, r.rainDay, sizeof out.rainDay);
    recDefaults(out);
    for (int q = 0; q < RQ_COUNT; q++) {
        const int i = recFind(out, REC_STATION_REFS[q]);
        if (i < 0) continue;
        if (recHasMin((uint8_t)q)) memcpy(out.e[i].s.mn, r.mn[q], sizeof r.mn[q]);
        memcpy(out.e[i].s.mx, r.mx[q], sizeof r.mx[q]);
    }
}

void recordsEncode(const Records& r, uint8_t* out)
{
    const uint32_t magic = RECORDS_MAGIC;
    memcpy(out, &magic, 4);
    memcpy(out + 4, &r, sizeof(Records));
    const uint32_t h = fnv1a(out, 4 + sizeof(Records));
    memcpy(out + 4 + sizeof(Records), &h, 4);
}

bool recordsDecode(const uint8_t* in, size_t len, Records& out)
{
    if (len != RECORDS_BLOB_SIZE) return false;
    uint32_t magic, h;
    memcpy(&magic, in, 4);
    memcpy(&h, in + 4 + sizeof(Records), 4);
    if (magic != RECORDS_MAGIC || h != fnv1a(in, 4 + sizeof(Records))) return false;
    memcpy(&out, in + 4, sizeof(Records));
    return true;
}

bool recordsBlobIsNewer(const uint8_t* in, size_t len) { return newerMagic(in, len, RECORDS_MAGIC); }

// ---- /api/records ----
void recordsJson(JsonDocument& doc, const RecStore& s, const Config& c, bool clockValid, RecInfoFn info, void* ctx)
{
    doc.clear();
    doc["apiVersion"] = 1;
    doc["valid"] = clockValid && s.ymd != 0;   // false: clock not synced yet / nothing recorded
    doc["tempUnit"]     = temperatureUnitLabel(c);
    doc["pressureUnit"] = pressureUnitLabel(c);
    doc["windUnit"]     = windSpeedUnitLabel(c);
    doc["rainUnit"]     = rainUnitLabel(c);
    doc["rainRateUnit"] = rainRateUnitLabel(c);
    static const char* const periods[RP_COUNT] = { "today", "yesterday", "month", "year", "allTime" };
    static const char* const minKeys[RQ_COUNT] = { "tempMin", "humidityMin", "pressureMin", nullptr, nullptr };
    static const char* const maxKeys[RQ_COUNT] = { "tempMax", "humidityMax", "pressureMax", "gustMax", "rainRateMax" };
    auto conv = [&c](uint8_t q, float v) -> float {
        switch (q) {
            case RQ_TEMP:     return roundf(temperatureForOutput(v, c) * 10.0f) / 10.0f;
            case RQ_HUM:      return roundf(v);
            case RQ_PRESS:    return c.unitSystem == 1 ? roundf(pressureForOutput(v, c) * 100.0f) / 100.0f : roundf(v * 10.0f) / 10.0f;
            case RQ_GUST:     return roundf(windSpeedForOutput(v, c) * 10.0f) / 10.0f;
            default:          return roundf(rainRateForOutput(v, c) * 100.0f) / 100.0f;
        }
    };
    char ts[24];
    int st[RQ_COUNT];
    for (int q = 0; q < RQ_COUNT; q++) st[q] = recFind(s, REC_STATION_REFS[q]);
    for (int p = 0; p < RP_COUNT; p++) {
        JsonObject o = doc[periods[p]].to<JsonObject>();
        for (int q = 0; q < RQ_COUNT; q++) {
            if (st[q] < 0) continue;
            const RecSet& r = s.e[st[q]].s;
            if (minKeys[q] && r.mn[p].t) {
                JsonObject e = o[minKeys[q]].to<JsonObject>();
                e["value"] = conv((uint8_t)q, r.mn[p].v);
                isoTime(ts, sizeof(ts), r.mn[p].t); e["time"] = ts;
            }
            if (r.mx[p].t) {
                JsonObject e = o[maxKeys[q]].to<JsonObject>();
                e["value"] = conv((uint8_t)q, r.mx[p].v);
                isoTime(ts, sizeof(ts), r.mx[p].t); e["time"] = ts;
            }
        }
        const int rd = p == RP_MONTH ? 0 : p == RP_YEAR ? 1 : p == RP_ALL ? 2 : -1;
        if (rd >= 0 && s.rainDay[rd].t) {
            JsonObject e = o["rainDayMax"].to<JsonObject>();
            e["value"] = c.unitSystem == 1 ? roundf(rainForOutput(s.rainDay[rd].v, c) * 100.0f) / 100.0f
                                           : roundf(s.rainDay[rd].v * 10.0f) / 10.0f;
            const uint32_t d = s.rainDay[rd].t;   // yyyymmdd (local)
            snprintf(ts, sizeof(ts), "%04lu-%02lu-%02lu", (unsigned long)(d / 10000), (unsigned long)(d / 100 % 100), (unsigned long)(d % 100));
            e["date"] = ts;
        }
    }
    if (!info) return;
    // every other value with records: name, quantity, unit (configured), the periods with min / max
    JsonArray vals = doc["values"].to<JsonArray>();
    for (int i = 0; i < s.n; i++) {
        const RecEntry& e = s.e[i];
        RecInfo ri;
        if (recLocked(e.ref) || !info(e.ref, ri, ctx)) continue;
        JsonObject v = vals.add<JsonObject>();
        v["ref"] = (const char*)e.ref;
        v["name"] = (const char*)ri.name;
        v["quantity"] = ri.quantity;
        v["unit"] = unitLabelOf(ri.kind, ri.unit, c);
        const bool inch = (ri.kind == PK_RAIN || ri.kind == PK_RATE) && unitDefault(ri.kind, c) == UNIT_IN;   // inches need a decimal more
        const int dec = ri.decimals + (inch ? 1 : 0);
        v["decimals"] = dec;
        const float m = powf(10.0f, (float)dec);
        for (int p = 0; p < RP_COUNT; p++) {
            JsonObject o = v[periods[p]].to<JsonObject>();
            for (int k = 0; k < 2; k++) {
                const RecVal& rv = k ? e.s.mx[p] : e.s.mn[p];
                if (!rv.t) continue;
                JsonObject x = o[k ? "max" : "min"].to<JsonObject>();
                x["value"] = roundf(unitOut(ri.kind, rv.v, c) * m) / m;
                isoTime(ts, sizeof(ts), rv.t); x["time"] = ts;
            }
        }
    }
}
