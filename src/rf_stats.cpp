#include "rf_stats.h"
#include "time_source.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <new>
#include "psram.h"

void rfStatRoll(RfStat& s, uint32_t t, uint32_t ymd)
{
    // new local day (or the clock just became known); a step back over
    // midnight stays on the day
    if (ymd && ymd != s.ymd && !ymdSteppedBack((int32_t)ymd, (int32_t)s.ymd)) {
        if (s.ymd) { s.rainTodayMm = 0.0f; s.strikesToday = 0; }
        s.ymd = ymd;
    }
    uint32_t b = t / 600;
    if (b < s.bucket && s.bucket - b < 6) b = s.bucket;   // clock stepped back by < 1 h: stay in the bucket
    if (b != s.bucket) {
        const uint32_t steps = b > s.bucket ? b - s.bucket : 6;   // time went back (clock set): start over
        for (uint32_t k = 1; k <= steps && k <= 6; k++) {
            s.rainB[(s.bucket + k) % 6] = 0;
            s.strikeB[(s.bucket + k) % 6] = 0;
        }
        if (b < s.bucket) { memset(s.rainB, 0, sizeof(s.rainB)); memset(s.strikeB, 0, sizeof(s.strikeB)); }
        s.bucket = b;
    }
}

void rfStatRain(RfStat& s, float mm, uint32_t t, uint32_t ymd)
{
    rfStatRoll(s, t, ymd);
    if (!(mm > 0.0f) || !isfinite(mm)) return;
    s.rainTodayMm += mm;
    uint16_t& b = s.rainB[s.bucket % 6];
    const long add = lroundf(mm * 100.0f);
    b = (uint16_t)(b + add > 65535 ? 65535 : b + add);
}

int rfStatLightning(RfStat& s, uint8_t count, uint32_t t, uint32_t ymd)
{
    rfStatRoll(s, t, ymd);
    if (!s.countValid) { s.countValid = true; s.lastCount = count; return 0; }
    const uint8_t d = (uint8_t)(count - s.lastCount);   // 8-bit wrap
    s.lastCount = count;
    if (d == 0 || d > 50) return 0;                     // nothing new, or a counter reset (battery change)
    s.strikesToday = (uint16_t)(s.strikesToday + d);
    uint8_t& b = s.strikeB[s.bucket % 6];
    b = (uint8_t)(b + d > 255 ? 255 : b + d);
    if (ymd) s.lastStrike = t;
    return d;
}

float rfStatRain1h(RfStat& s, uint32_t t)
{
    rfStatRoll(s, t, 0);
    uint32_t sum = 0;
    for (uint16_t v : s.rainB) sum += v;
    return sum / 100.0f;
}

float rfStatRecentRate(RfStat& s, uint32_t t)
{
    rfStatRoll(s, t, 0);
    const uint32_t mm100 = (uint32_t)s.rainB[s.bucket % 6] + s.rainB[(s.bucket + 5) % 6];
    const float hours = (600 + t % 600) / 3600.0f;
    return mm100 / 100.0f / hours;
}

int rfStatStrikes1h(RfStat& s, uint32_t t)
{
    rfStatRoll(s, t, 0);
    int sum = 0;
    for (uint8_t v : s.strikeB) sum += v;
    return sum;
}

namespace {
struct StatTable { RfStat s[RF_STATS_MAX]; };
// allocated at the first use, outside every critical section (rfStatsLock() takes it before it enters one)
StatTable& table()
{
    static StatTable* const t = [] {
        void* p = bigAlloc(sizeof(StatTable));   // PSRAM (internal RAM without)
        if (!p) abort();                         // ~3 KB at the first rain / lightning packet
        return new (p) StatTable();
    }();
    return *t;
}
portMUX_TYPE statsMux = portMUX_INITIALIZER_UNLOCKED;
}

void rfStatsLock()   { (void)table(); portENTER_CRITICAL(&statsMux); }
void rfStatsUnlock() { portEXIT_CRITICAL(&statsMux); }

RfStat* rfStatFor(uint32_t id, bool create)
{
    if (!id) return nullptr;
    RfStat* const stats = table().s;
    for (int i = 0; i < RF_STATS_MAX; i++) if (stats[i].id == id) return &stats[i];
    if (!create) return nullptr;
    for (int i = 0; i < RF_STATS_MAX; i++) if (!stats[i].id) { stats[i] = RfStat(); stats[i].id = id; return &stats[i]; }
    return nullptr;   // full: no statistics for this sensor
}

void rfStatsClear()
{
    rfStatsLock();
    for (RfStat& s : table().s) s = RfStat();
    rfStatsUnlock();
}

bool rfStatSnapshot(uint32_t id, RfStat& out, uint32_t& t)
{
    if (!id) return false;
    uint32_t ymd;
    rfStatsClock(t, ymd);
    bool found = false;
    rfStatsLock();
    for (const RfStat& s : table().s) if (s.id == id) { out = s; found = true; break; }
    rfStatsUnlock();
    if (found) rfStatRoll(out, t, ymd);
    return found;
}

void rfStatsPrune(bool (*used)(uint32_t id))
{
    uint32_t ids[RF_STATS_MAX];
    rfStatsLock();
    for (int i = 0; i < RF_STATS_MAX; i++) ids[i] = table().s[i].id;
    rfStatsUnlock();
    for (int i = 0; i < RF_STATS_MAX; i++) if (ids[i] && used(ids[i])) ids[i] = 0;   // outside: used() reads the radio table
    rfStatsLock();
    for (int i = 0; i < RF_STATS_MAX; i++) if (ids[i] && table().s[i].id == ids[i]) table().s[i] = RfStat();   // still the same sensor
    rfStatsUnlock();
}

__attribute__((weak)) bool rfStatsClock(uint32_t& t, uint32_t& ymd)
{
    t = millis() / 1000;
    ymd = 0;
    return false;
}
