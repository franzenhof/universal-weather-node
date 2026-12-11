#include "history_migrate.h"
#include <math.h>
#include <string.h>

bool __attribute__((weak)) histMigrateContext(HistMigRefs&, HistMigSeries*, int, int& nSer) { nSer = 0; return false; }

namespace {
// the 4.0.x sample (history.cpp of 4.0.x), 44 bytes, little endian
struct OldSample {
    uint32_t bucketEndSec;
    int16_t  windSpeedX100, windGustX100;
    uint16_t windDirDeg;
    int16_t  rainRateX100;
    uint16_t rainAmountX100;
    int16_t  tempCx10, tempMinCx10, tempMaxCx10;
    uint16_t pressureQnhX10, pressMinX10, pressMaxX10;
    uint16_t batteryVoltX100, uvVoltsX1000, uvIndexX100;
    int16_t  ds18b20X10[3];
    uint16_t cycles;
    uint8_t  validMask, humidityX2, humMinX2, humMaxX2;
};
static_assert(sizeof(OldSample) == 44, "the 4.0.x sample");
constexpr size_t OLD_HEADER = 12;
constexpr uint8_t V_WIND = 1, V_RAIN = 2, V_BME = 4, V_LIPO = 8, V_UV = 16, V_HUM = 32, V_PRESS = 64, V_UVV = 128;
constexpr int16_t GAP = INT16_MIN;
constexpr int16_t DS_INVALID = -1270;
constexpr uint8_t AGG_VEC_BLOB = HAGG_COUNT;   // history.cpp AGG_VEC: the vector mean in a blob

struct ColSpec {
    char ref[HIST_REF_LEN];
    uint8_t part, agg;
    float step;
    int field;       // which value (switch below), >= 100: a series
    int serIdx;
};
enum { F_TEMP, F_HUM, F_QNH, F_WIND, F_GUST, F_DIR, F_RAIN, F_RATE, F_BAT, F_UVV, F_UV, F_DS0, F_DS1, F_DS2 };

int16_t cellOf(const OldSample& s, int field, int part, bool& ok)
{
    ok = true;
    switch (field) {
        case F_TEMP: if (s.validMask & V_BME) return part == 0 ? s.tempCx10 : part == 1 ? s.tempMinCx10 : s.tempMaxCx10; break;
        case F_HUM:  if (s.validMask & V_HUM) return part == 0 ? s.humidityX2 : part == 1 ? s.humMinX2 : s.humMaxX2; break;
        case F_QNH:  if (s.validMask & V_PRESS) return (int16_t)(part == 0 ? s.pressureQnhX10 : part == 1 ? s.pressMinX10 : s.pressMaxX10); break;
        case F_WIND: if (s.validMask & V_WIND) return s.windSpeedX100; break;
        case F_GUST: if (s.validMask & V_WIND) return s.windGustX100; break;
        case F_DIR:  if (s.validMask & V_WIND) return (int16_t)s.windDirDeg; break;   // degrees, step 1
        case F_RAIN: if (s.validMask & V_RAIN) return (int16_t)(s.rainAmountX100 > 32767 ? 32767 : s.rainAmountX100); break;
        case F_RATE: if (s.validMask & V_RAIN) return s.rainRateX100; break;
        case F_BAT:  if (s.validMask & V_LIPO) return (int16_t)(s.batteryVoltX100 > 32767 ? 32767 : s.batteryVoltX100); break;
        case F_UVV:  if (s.validMask & V_UVV) return (int16_t)(s.uvVoltsX1000 > 32767 ? 32767 : s.uvVoltsX1000); break;
        case F_UV:   if ((s.validMask & V_UV) && s.uvIndexX100 != 0xFFFF) return (int16_t)s.uvIndexX100; break;
        case F_DS0: case F_DS1: case F_DS2: { const int16_t v = s.ds18b20X10[field - F_DS0]; if (v != DS_INVALID) return v; break; }
        default: break;
    }
    ok = false;
    return GAP;
}
} // namespace

size_t histMigrateTier(const uint8_t* in, size_t len, const HistMigRefs& refs, const HistMigSeries* ser, int nSer,
                       uint8_t* out, size_t outLen)
{
    if (!in || !out || len < OLD_HEADER + 1 || in[0] != 'U' || in[1] != 'W' || in[2] != 'H' || in[3] != 4) return 0;
    uint16_t count;
    memcpy(&count, in + 4, 2);
    const size_t samplesEnd = OLD_HEADER + (size_t)count * sizeof(OldSample);
    if (len < samplesEnd + 1) return 0;
    const int oldSer = in[samplesEnd];
    if (len != samplesEnd + 1 + (size_t)oldSer * (4 + (size_t)count * 2)) return 0;

    // the columns: the station's and the board's values, then the series that have a mapping (one per ref)
    ColSpec cs[3 * 3 + 11 + HIST_MIG_SERIES_MAX];
    int nc = 0;
    auto add = [&](const char* ref, int part, uint8_t agg, float step, int field, int si) {
        if (!ref[0] || nc >= (int)(sizeof cs / sizeof cs[0])) return;
        strlcpy(cs[nc].ref, ref, sizeof cs[nc].ref);
        cs[nc].part = (uint8_t)part; cs[nc].agg = agg; cs[nc].step = step; cs[nc].field = field; cs[nc].serIdx = si;
        nc++;
    };
    for (int p = 0; p < 3; p++) add("station.temp", p, HAGG_MEAN, 0.1f, F_TEMP, -1);
    for (int p = 0; p < 3; p++) add("station.hum", p, HAGG_MEAN, 0.5f, F_HUM, -1);
    for (int p = 0; p < 3; p++) add("station.qnh", p, HAGG_MEAN, 0.1f, F_QNH, -1);
    add("station.wind", 0, HAGG_MEAN, 0.01f, F_WIND, -1);
    add("station.gust", 0, HAGG_MAX, 0.01f, F_GUST, -1);
    add("station.dir", 0, AGG_VEC_BLOB, 1.0f, F_DIR, -1);
    add("station.rain", 0, HAGG_SUM, 0.01f, F_RAIN, -1);
    add("station.rain.rate", 0, HAGG_MEAN, 0.01f, F_RATE, -1);
    add(refs.battery, 0, HAGG_MEAN, 0.01f, F_BAT, -1);
    add(refs.uvinput, 0, HAGG_MEAN, 0.001f, F_UVV, -1);
    add("station.uv", 0, HAGG_MEAN, 0.01f, F_UV, -1);
    for (int i = 0; i < 3; i++) add(refs.ds[i], 0, HAGG_MEAN, 0.1f, F_DS0 + i, -1);
    // series: old column k (by its position in the blob) -> mapping by key; a ref used twice keeps the first
    const uint8_t* sp = in + samplesEnd + 1;
    int serCol[HIST_MIG_SERIES_MAX];   // old column -> index into ser, -1
    for (int k = 0; k < oldSer && k < HIST_MIG_SERIES_MAX; k++) {
        uint32_t key;
        memcpy(&key, sp + (size_t)k * (4 + (size_t)count * 2), 4);
        serCol[k] = -1;
        for (int j = 0; j < nSer; j++) {
            if (ser[j].key != key) continue;
            bool dup = false;
            for (int c = 0; c < nc; c++) if (!strcmp(cs[c].ref, ser[j].ref)) dup = true;
            if (!dup) { serCol[k] = j; add(ser[j].ref, 0, ser[j].agg, ser[j].step, 100 + k, j); }
            break;
        }
    }
    if (nc > 255) return 0;

    // size
    size_t need = 13 + (size_t)count * 6;
    for (int c = 0; c < nc; c++) need += 1 + strlen(cs[c].ref) + 3 + 4 + (size_t)count * 2;
    if (need > outLen) return 0;
    memcpy(out, in, 12);
    out[3] = 5;
    out[12] = (uint8_t)nc;
    size_t n = 13;
    for (uint16_t i = 0; i < count; i++) {
        OldSample s;
        memcpy(&s, in + OLD_HEADER + (size_t)i * sizeof s, sizeof s);
        memcpy(out + n, &s.bucketEndSec, 4);
        memcpy(out + n + 4, &s.cycles, 2);
        n += 6;
    }
    for (int c = 0; c < nc; c++) {
        const size_t rl = strlen(cs[c].ref);
        out[n++] = (uint8_t)rl;
        memcpy(out + n, cs[c].ref, rl); n += rl;
        out[n++] = cs[c].part; out[n++] = cs[c].agg; out[n++] = 0;   // int16 cells
        memcpy(out + n, &cs[c].step, 4); n += 4;
        for (uint16_t i = 0; i < count; i++) {
            int16_t v = GAP;
            if (cs[c].field >= 100) {
                const int k = cs[c].field - 100;
                memcpy(&v, sp + (size_t)k * (4 + (size_t)count * 2) + 4 + (size_t)i * 2, 2);
            } else {
                OldSample s;
                memcpy(&s, in + OLD_HEADER + (size_t)i * sizeof s, sizeof s);
                bool ok;
                v = cellOf(s, cs[c].field, cs[c].part, ok);
            }
            memcpy(out + n, &v, 2); n += 2;
        }
    }
    return n;
}

size_t histMigPack(const HistMigSeries* ser, int n, uint8_t* out, size_t len)
{
    if (n < 0 || n > HIST_MIG_SERIES_MAX) return 0;
    size_t at = 2;
    if (len < at) return 0;
    out[0] = HIST_MIG_BLOB_VERSION;
    out[1] = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        const size_t rl = strlen(ser[i].ref);
        if (at + 4 + 1 + rl + 4 + 1 > len) return 0;
        memcpy(out + at, &ser[i].key, 4); at += 4;
        out[at++] = (uint8_t)rl;
        memcpy(out + at, ser[i].ref, rl); at += rl;
        memcpy(out + at, &ser[i].step, 4); at += 4;
        out[at++] = ser[i].agg;
    }
    return at;
}

int histMigUnpack(const uint8_t* in, size_t len, HistMigSeries* ser, int max)
{
    if (!in || len < 2 || in[0] != HIST_MIG_BLOB_VERSION) return -1;
    const int n = in[1];
    if (n > max || n > HIST_MIG_SERIES_MAX) return -1;
    size_t at = 2;
    for (int i = 0; i < n; i++) {
        if (at + 5 > len) return -1;
        ser[i] = HistMigSeries();
        memcpy(&ser[i].key, in + at, 4); at += 4;
        const size_t rl = in[at++];
        if (rl >= HIST_REF_LEN || at + rl + 5 > len) return -1;
        memcpy(ser[i].ref, in + at, rl); ser[i].ref[rl] = 0; at += rl;
        memcpy(&ser[i].step, in + at, 4); at += 4;
        ser[i].agg = in[at++];
    }
    return at == len ? n : -1;
}
