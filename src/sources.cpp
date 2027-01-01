#include "sources.h"
#include "board_table.h"
#include "derived.h"
#include "globals.h"
#include "board_io.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "params.h"
#include "calibration.h"
#include "astro.h"
#include "lsensors.h"
#include "sensors.h"
#include "station_table.h"
#include "station_ref.h"
#include "value_ref.h"
#include "value_read.h"
#include "computed.h"
#include "net_sensor.h"
#include "value_meta.h"
#include <atomic>
#include "seqlock.h"
#include <FineOffsetDecoder.h>

#include <Arduino.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


namespace {
constexpr float DEG2RAD = 0.017453292519943295f;

bool boardHas(StationValue g)
{
    switch (g) {
        case SV_TEMP:   return boardThPresent;
        case SV_HUM:   return boardThPresent;
        case SV_WIND:  return gCfg.windEn;
        case SV_RAIN:  return gCfg.rainEn;
        case SV_UV:    return ioFull() && ioUvActive();
        case SV_PRESS: return boardPressPresent;
        case SV_LIGHT: return boardLightPresent;
        default:       return false;
    }
}

} // namespace
bool srcBoardHas(StationValue g) { return boardHas(g); }

float srcBoardCorr(StationValue sv, const char* key, float v)
{
    const int i = svBoardIndex(sv, srcBoardChips());
    return i >= 0 ? vmCorrectOwner(btTableId(i), key, v) : v;
}

float srcBoardFactor(StationValue sv, const char* key)
{
    const int i = svBoardIndex(sv, srcBoardChips());
    if (i < 0) return 1.0f;
    LogicalSensor e;
    if (!lsGetBySourceId(btTableId(i), e)) return 1.0f;
    float f, o;
    vmGetCorr(e.internalId, key, f, o);
    return f;
}

bool srcStationValueRef(const char* stationKey, char iid[LS_INTERNAL_ID_LEN + 1], char key[VP_KEY_LEN])
{
    iid[0] = key[0] = '\0';
    static const struct { const char* k; StationValue sv; } BASE[] = {
        { "temp", SV_TEMP }, { "hum", SV_HUM }, { "press", SV_PRESS }, { "wind", SV_WIND }, { "uv", SV_UV }, { "lux", SV_LIGHT }, { "rain.delta", SV_RAIN } };
    const bool gust = !strcmp(stationKey, "gust"), dir = !strcmp(stationKey, "dir");
    if (gust || dir) {
        const char* part = gCfg.windPartRef[gust ? 0 : 1];   // "@L3F9A2C.key": a value of its own
        const char* dot = part[0] == '@' ? strchr(part, '.') : nullptr;
        if (dot) {
            const size_t n = (size_t)(dot - part - 1);
            if (n > LS_INTERNAL_ID_LEN || !dot[1] || strlen(dot + 1) >= VP_KEY_LEN) return false;
            memcpy(iid, part + 1, n); iid[n] = '\0';
            strlcpy(key, dot + 1, VP_KEY_LEN);
            return true;
        }
    }
    StationValue sv = SV_COUNT;
    if (gust || dir) sv = SV_WIND;
    else for (const auto& b : BASE) if (!strcmp(stationKey, b.k)) sv = b.sv;
    if (sv == SV_COUNT) return false;
    const SrcPick p = srcPick(sv);
    if (!p.active || !p.internalId[0] || !p.key[0]) return false;
    strlcpy(iid, p.internalId, LS_INTERNAL_ID_LEN + 1);
    if (!(gust || dir)) { strlcpy(key, p.key, VP_KEY_LEN); return true; }
    if (strchr(gCfg.stationRef[SV_WIND], '.')) {   // the wind is a single value: no part of its own = the gust is that speed, no direction
        if (dir) { iid[0] = '\0'; return false; }
        strlcpy(key, p.key, VP_KEY_LEN);
        return true;
    }
    strlcpy(key, gust ? "gust" : "dir", VP_KEY_LEN);   // the whole sensor: its own gust / direction
    return true;
}

WindStats srcBoardWind(WindStats w)
{
    if (!w.valid || srcResolve(SV_WIND) != SRC_IS_BOARD) return w;   // a sensor's wind comes corrected from the receiver / the pool
    w.meanMs = fmaxf(0.0f, srcBoardCorr(SV_WIND, "wind", w.meanMs));
    w.gustMs = fmaxf(0.0f, srcBoardCorr(SV_WIND, "gust", w.gustMs));
    return w;
}
namespace {

// The main value of a sensor for a station value (a small explicit table, no guessing): a radio sensor's decoded field (the
// fixed key: temp, hum, press, wind, rain, uv, lux - its pool key), a network sensor that reads another node ("Universal
// Weather Node": the other node's station keys, the same names) or a TTN device (the decoder's fields, stored under the fixed
// keys); a JSON / plain network sensor has none (its values are chosen one by one, station_ref.h SVW_CHOOSE_VALUES). A
// computed group is named as a whole by its natural key, but Auto never takes it (no pool value through Auto). The wind's gust
// and direction of a sensor as a whole are its "gust" and "dir". nullptr = none.
const char* mainKey(uint32_t owner, StationValue g, bool forAuto)
{
    const int ns = netSlotOfId(owner);
    if (ns >= 0 && !netFormatSelfDescribing(gCfg.net[ns].format)) return nullptr;
    if (forAuto && compSlotOfId(owner) >= 0) return nullptr;
    return svNaturalKey(g);
}

// Receiver state of a sensor that has a radio table entry (in place, no copy): its maker indoor ID, Ecowitt's rank.
bool indoorOf(uint32_t owner)
{
    bool in = false;
    rfWith(owner, [&](const RfSensorReading& r) { in = rfIsIndoor(r); });
    return in;
}
int rankOf(uint32_t owner, StationValue g)
{
    int k = 9;
    rfWith(owner, [&](const RfSensorReading& r) { k = srcHierarchyRank(r, g); });
    return k;
}

// Wireless wind: per path accumulator, and the last 10 min in fixed time
// buckets - coverage and memory do not depend on the packet rate (Davis ISS
// 2.56 s, WS80 4.75 s, a network source as often as it is pushed).
struct RfWindAcc {
    float  distM = 0.0f, ms = 0.0f, gustMax = 0.0f, s = 0.0f, c = 0.0f;
    int    n = 0, nDir = 0;   // samples / samples that carried a direction (a wind value without a direction part has none)
    void add(float avg, float gust, float rad, bool hasDir, uint32_t dtMs)
    {
        distM += avg * dtMs; ms += dtMs;
        if (n == 0 || gust > gustMax) gustMax = gust;
        if (hasDir) { s += sinf(rad); c += cosf(rad); nDir++; }
        n++;
    }
    void add(const RfWindAcc& o)
    {
        if (!o.n) return;
        if (n == 0 || o.gustMax > gustMax) gustMax = o.gustMax;
        distM += o.distM; ms += o.ms; s += o.s; c += o.c; n += o.n; nDir += o.nDir;
    }
};
constexpr uint32_t RF_BUCKET_MS = 15000;
static_assert(WIND_SPAN_10MIN_MS % RF_BUCKET_MS == 0, "whole buckets per 10 min");
// + 1: the oldest bucket still overlapping the 10 min (the window covers 10 to 10.25 min)
constexpr int RF_BUCKETS = WIND_SPAN_10MIN_MS / RF_BUCKET_MS + 1;
RfWindAcc   acc[SRC_PATHS];
RfWindAcc   bucket[RF_BUCKETS];   // [bucketHead] is the current one, started at bucketHeadMs
int         bucketHead = 0;
uint32_t    bucketHeadMs = 0;
bool        bucketStarted = false;
int         lastWindIdx = -1;
uint32_t    lastWindMs = 0;

WindStats statsOf(const RfWindAcc& a)
{
    WindStats w;
    if (a.n == 0 || a.ms <= 0.0f) return w;
    w.valid  = true;
    w.meanMs = a.distM / a.ms;
    w.gustMs = a.gustMax > w.meanMs ? a.gustMax : w.meanMs;
    w.dirValid = a.nDir > 0;
    if (w.dirValid) {
        int deg = (int)lroundf(atan2f(a.s, a.c) / DEG2RAD);
        w.dirDeg = (uint16_t)((deg % 360 + 360) % 360);
    }
    return w;
}

// One wind sample into every path's accumulator and the 10-min buckets: `from` says whose sample it is (a radio table index, or a
// distinct negative number for the pool values), dt = the time since that source's previous sample (12 s for the first), at most 60 s.
void windSample(int from, float avg, float gust, float dirDeg, bool hasDir)
{
    const uint32_t now = millis();
    uint32_t dt = (lastWindIdx == from && lastWindMs) ? now - lastWindMs : 12000;
    if (dt < 1000) dt = 1000;
    if (dt > 60000) dt = 60000;
    lastWindIdx = from; lastWindMs = now;
    const float rad = dirDeg * DEG2RAD;
    for (int p = 0; p < SRC_PATHS; p++) acc[p].add(avg, gust, rad, hasDir, dt);
    if (!bucketStarted) { bucketStarted = true; bucketHeadMs = now; }
    const uint32_t steps = (now - bucketHeadMs) / RF_BUCKET_MS;   // buckets begun since the current one
    for (uint32_t k = 0; k < steps && k < (uint32_t)RF_BUCKETS; k++) {
        bucketHead = (bucketHead + 1) % RF_BUCKETS;
        bucket[bucketHead] = RfWindAcc();
    }
    bucketHeadMs += steps * RF_BUCKET_MS;
    bucket[bucketHead].add(avg, gust, rad, hasDir, dt);
}
} // namespace

// Slots (0-based): the "Mine" IDs first in list order (also while not
// received: wireless 1-4 keep their meaning), then the other received sensors
// by table position - the reception order, gaps included, so a number stays
// put while another sensor drops out. Without "Mine" IDs: slot = table index
// (as always). Numbers beyond RF_MAX_SENSORS: none.
namespace {
// The "Mine" IDs, copied on first use and then kept for the whole call:
// srcCompute() resolves ~10 groups with up to 5 slot lookups each - one
// locked copy on the stack instead of a heap vector per lookup.
class MineIds {
public:
    MineIds() {}   // ids is filled by load()
    int size() const { load(); return n; }
    int pos(uint32_t id) const   // position in the list, -1 = not listed
    {
        for (int k = 0; k < size(); k++) if (ids[k] == id) return k;
        return -1;
    }
    uint32_t operator[](int k) const { load(); return ids[k]; }
private:
    void load() const { if (n < 0) n = lsMineIds(ids); }
    mutable uint32_t ids[LS_MINE_MAX];
    mutable int      n = -1;
};
// slot of table entry i (used), given the list and the "Mine" entries before it
int slotOf(const MineIds& ids, int i, int mineBefore)
{
    const int k = ids.pos(rfIdAt(i));
    if (k >= 0) return k;
    int slot = ids.size() + i - mineBefore;
    return slot < RF_MAX_SENSORS ? slot : -1;
}
int indexForSlot(const MineIds& ids, int slot)
{
    if (slot < 0 || slot >= RF_MAX_SENSORS) return -1;
    int mineBefore = 0;
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        const uint32_t id = rfIdAt(i);
        if (!id) continue;
        if (slotOf(ids, i, mineBefore) == slot) return i;
        if (ids.pos(id) >= 0) mineBefore++;
    }
    return -1;
}
}

int rfSensorIndexForSlot(int slot) { return indexForSlot(MineIds(), slot); }

int rfSlotOfIndex(int idx)
{
    if (!rfUsed(idx)) return -1;
    const MineIds ids;
    int mineBefore = 0;
    for (int i = 0; i < idx; i++) if (ids.pos(rfIdAt(i)) >= 0) mineBefore++;
    return slotOf(ids, idx, mineBefore);
}

int rfShownOrder(int* idx, int max)
{
    struct K { uint32_t id; int8_t i; int8_t slot; bool mine; };   // 8 bytes: 256 on the (web task) stack
    K k[RF_MAX_SENSORS];
    int n = 0;
    const MineIds ids;
    rfForEach([&](int i, const RfSensorReading& r) {
        if (n >= RF_MAX_SENSORS) return false;
        const int pos = ids.pos(r.id);
        k[n++] = K{ r.id, (int8_t)i, (int8_t)pos, pos >= 0 };
        return true;
    });
    // insertion sort (at most 32): ★ by position, then the others by radio ID
    for (int a = 1; a < n; a++) {
        const K x = k[a];
        int b = a - 1;
        auto before = [](const K& p, const K& q) { return p.mine != q.mine ? p.mine : p.mine ? p.slot < q.slot : p.id < q.id; };
        while (b >= 0 && before(x, k[b])) { k[b + 1] = k[b]; b--; }
        k[b + 1] = x;
    }
    if (n > max) n = max;
    for (int a = 0; a < n; a++) idx[a] = k[a].i;
    return n;
}

// Auto among wireless 1-4: Ecowitt's own order when several deliver the same
// group (Ecowitt wiki by Gyvate, section "sensor hierarchy"); lower = first,
// ties and other sensors (Bresser, IT+, Davis, other families) by number.
int srcHierarchyRank(const RfSensorReading& r, StationValue g)
{
    if (r.proto != RF_PROTO_FINEOFFSET) return 9;
    const uint8_t f = (uint8_t)(r.id >> 24);
    switch (g) {
        case SV_TEMP: case SV_HUM:   // a dedicated outdoor thermo-hygrometer first, then the arrays
            return f == FO_FAMILY_WH32 ? 0 : f == FO_FAMILY_WS90 ? 1 : f == FO_FAMILY_WS80 ? 2 : f == FO_FAMILY_WH65 ? 3 : 9;
        case SV_RAIN:   // tipping buckets before the piezo arrays
            return f == FO_FAMILY_WH40 ? 0 : f == FO_FAMILY_WN20 ? 1 : f == FO_FAMILY_WH65 ? 2 :
                   (f == FO_FAMILY_WS90 || f == FO_FAMILY_WS85) ? 3 : 9;
        case SV_WIND:   // ultrasonic before cups
            return f == FO_FAMILY_WS90 ? 0 : f == FO_FAMILY_WS80 ? 1 : f == FO_FAMILY_WS85 ? 2 : f == FO_FAMILY_WH65 ? 3 :
                   f == FO_FAMILY_WS68 ? 4 : 9;
        case SV_UV: case SV_LIGHT:
            return f == FO_FAMILY_WS90 ? 0 : f == FO_FAMILY_WS80 ? 1 : f == FO_FAMILY_WH65 ? 2 : f == FO_FAMILY_WS68 ? 3 : 9;
        default:
            return 9;
    }
}

// ---- the bind table: a station value's reference, resolved once per change ----
// kind of what the reference names; the live part (is it delivering now) is checked on every call.
namespace {
// BK_SENSOR: a sensor as a whole (its main value, mainKey(), read live); BK_VALUE: one value of the pool by its key.
enum BindKind : uint8_t { BK_OFF = 0, BK_AUTO, BK_NONE /* names nothing that exists */, BK_PROBE, BK_CHIP, BK_PCB, BK_SENSOR, BK_VALUE };
struct Bind {
    uint8_t  kind = BK_NONE;
    int8_t   probe = -1, chip = -1, pcb = -1;
    uint32_t sourceId = 0;            // the entry's table ID
    char     key[VP_KEY_LEN] = "";    // BK_VALUE: the pool key
};
// A bind with the generations it was resolved at (a SeqBox: written under the table lock, read as a copy).
struct BindSlot {
    Bind     b;
    uint32_t cfgGen, tabGen;
};
SeqBox<BindSlot> bindSlots[SV_COUNT];
}
volatile uint32_t gSvGen = 1;

namespace {
Bind resolveBind(int sv, const char* text)
{
    Bind b;
    ValueRef r;
    if (!vrParse(text, r)) return b;   // a stored text that is no reference: names nothing
    if (r.kind == VR_OFF) { b.kind = BK_OFF; return b; }
    if (r.kind == VR_AUTO) { b.kind = BK_AUTO; return b; }
    if (r.kind != VR_SENSOR && r.kind != VR_VALUE) return b;
    LogicalSensor s;
    if (!lsGetByInternalId(r.internalId, s)) return b;
    b.sourceId = s.sourceId;
    const char* nat = svNaturalKey((StationValue)sv);
    const bool natural = r.kind == VR_SENSOR || (nat && !strcmp(r.key, nat));
    if (lsIsBoard(s)) {
        const int bi = btIndexOfTableId(s.sourceId);
        if (btIsProbe(bi))     { b.kind = r.kind == VR_SENSOR || !strcmp(r.key, "temp") ? BK_PROBE : BK_NONE; b.probe = (int8_t)bi; }
        else if (btIsPcb(bi))  { b.kind = r.kind == VR_SENSOR ? BK_PCB : BK_NONE; b.pcb = (int8_t)btPcbOfIndex(bi); }
        else if (btIsChip(bi)) { b.chip = (int8_t)btChipOfIndex(bi); b.kind = natural ? BK_CHIP : BK_VALUE; }
    } else {
        // the whole sensor (its main value, live), or a radio sensor's value named by its natural key (the same: 4.0.x named it so);
        // any other single value of the pool (network / computed sensors' natural keys included: the wind's parts are then chosen)
        const uint32_t hi = s.sourceId & 0xFF000000UL;
        const bool radio = hi != 0xE1000000UL && hi != 0xE2000000UL;   // NET_ID_BASE, COMP_ID_BASE
        b.kind = r.kind == VR_SENSOR || (natural && radio) ? BK_SENSOR : BK_VALUE;
    }
    if (b.kind == BK_VALUE) strlcpy(b.key, r.key[0] ? r.key : (nat ? nat : ""), sizeof(b.key));
    return b;
}

// The bind of a station value: copy under the seqlock; rebuilt when the reference text or the sensor table changed.
Bind bindOf(int sv)
{
    SeqBox<BindSlot>& s = bindSlots[sv];
    BindSlot c;
    uint32_t ver = 0;
    if (s.read(c, &ver) && ver && c.cfgGen == gSvGen && c.tabGen == lsGen()) return c.b;   // else stale (or never built)
    TablesGuard g;   // writers of the reference and of the table hold this lock: text and table are consistent here
    const uint32_t cg = gSvGen, tg = lsGen();
    const Bind nb = resolveBind(sv, gCfg.stationRef[sv]);
    SeqBox<BindSlot>::Write w(s);
    w->b = nb; w->cfgGen = cg; w->tabGen = tg;
    return nb;
}

AirMask boardChips()
{
    AirMask m = 0;
    uint8_t a;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, a)) m |= airBit((AirChip)i);
    return m;
}

// The chip the board's native path of this group reads (air_chips.h preference order), -1 = none
int chosenChip(StationValue g, AirMask m)
{
    switch (g) {
        case SV_TEMP: case SV_HUM: return airThChip(m);
        case SV_PRESS:            return airPressChip(m);
        case SV_LIGHT:            return airLightChip(m);
        default:                  return -1;
    }
}

struct Pick {
    // srcResolve(): SRC_NONE, SRC_IS_BOARD, a radio table index (the sensor has an entry: its packets drive wind / rain / sunshine,
    // srcRfPacket()) or SRC_IS_VALUE (no packet hook: sampled once per cycle, srcPoolSample()). The value itself is always the pool's.
    int      r = SRC_NONE;
    int      probe = -1;       // SRC_IS_BOARD through a DS18B20 probe
    float    v = 0.0f;         // a sensor's value (the pool's)
    uint32_t owner = 0;        // a sensor's table ID (0 = board / none)
    char     key[VP_KEY_LEN] = "";   // the value's key
    bool     whole = false;    // a sensor as a whole: the wind's gust / direction are its own main keys
};

// The value (owner, key) now into p: a sensor pick; false = no fresh value (p untouched).
bool sensorPick(Pick& p, uint32_t owner, const char* key, bool whole)
{
    float v;
    uint32_t age;
    if (!owner || !key || !vrdRead(owner, key, v, age)) return false;
    const int idx = rfIndexOf(owner);
    if (idx >= 0 && !rfTableOn()) return false;   // radio and network sensors switched off: their entries count no more
    p.r = idx >= 0 ? idx : SRC_IS_VALUE;
    p.v = v; p.owner = owner; p.whole = whole;
    strlcpy(p.key, key, sizeof(p.key));
    return true;
}

// Auto: pressure / light / wind / rain / UV: board first (the native path), then the ★ sensors in ★ order (each by its main value:
// radio, a network sensor reading another node, TTN), without ★ the wireless slots 1-4 in Ecowitt's order. Temperature: only
// the ★ sensors (the board, probes and pool values are never picked by Auto), sensors with a maker indoor ID (rfIsIndoor) stay
// out; without any ★ there is no temperature source (only what is unambiguous is Auto: the user marks the own sensor). Humidity
// has its own rule (humAuto).
Pick autoPick(StationValue g, const MineIds& mine)
{
    Pick p;
    if (g != SV_TEMP && boardHas(g)) { p.r = SRC_IS_BOARD; return p; }
    if (mine.size() > 0 || g == SV_TEMP) {
        for (int k = 0; k < mine.size(); k++) {
            const uint32_t id = mine[k];
            if (g == SV_TEMP && indoorOf(id)) continue;
            if (sensorPick(p, id, mainKey(id, g, true), true)) return p;
        }
        return p;
    }
    int bestRank = 99;
    for (int slot = 0; slot < RF_SOURCE_SLOTS; slot++) {
        const uint32_t id = rfIdAt(indexForSlot(mine, slot));
        if (!id || (g == SV_TEMP && indoorOf(id))) continue;   // indoor sensors never feed the (outdoor) temperature by themselves
        Pick c;
        if (!sensorPick(c, id, mainKey(id, g, true), true)) continue;
        const int rank = rankOf(id, g);   // ties: the lower number
        if (rank < bestRank) { p = c; bestRank = rank; }
    }
    return p;
}

Pick pickOf(StationValue g, const MineIds& mine);

// Humidity Auto: the humidity of the sensor that delivers station.temp now (whatever the temperature's reference is: Auto, a
// sensor, a single value of a sensor), when that sensor has one; else no source.
Pick humAuto(const MineIds& mine)
{
    Pick p;
    const Pick t = pickOf(SV_TEMP, mine);
    if (t.probe >= 0) return p;
    if (t.r == SRC_IS_BOARD) { if (boardHas(SV_HUM)) p.r = SRC_IS_BOARD; }
    else if (t.owner && sensorPick(p, t.owner, svNaturalKey(SV_HUM), t.whole) && t.r == SRC_IS_VALUE) p.r = SRC_IS_VALUE;   // as the temperature's
    return p;
}

Pick pickOf(StationValue g, const MineIds& mine)
{
    Pick p;
    const Bind b = bindOf((int)g);
    switch (b.kind) {
        case BK_AUTO:  p = g == SV_HUM ? humAuto(mine) : autoPick(g, mine); break;
        case BK_PROBE: {
            float t;
            if (g == SV_TEMP && boardProbeTempC(b.probe, t)) { p.r = SRC_IS_BOARD; p.probe = b.probe; }
            break;
        }
        case BK_CHIP:  // the board's native path while this chip is the chosen one for the group
            if (b.chip >= 0 && chosenChip(g, boardChips()) == b.chip && boardHas(g)) p.r = SRC_IS_BOARD;
            break;
        case BK_PCB:
            if (((b.pcb == BT_PCB_ANEMOMETER && g == SV_WIND) || (b.pcb == BT_PCB_RAINGAUGE && g == SV_RAIN) || (b.pcb == BT_PCB_UVINPUT && g == SV_UV)) && boardHas(g)) p.r = SRC_IS_BOARD;
            break;
        case BK_SENSOR:   // through its table ID (a radio sensor's current radio ID: survives a battery change and reordering)
            sensorPick(p, b.sourceId, mainKey(b.sourceId, g, false), true);
            break;
        case BK_VALUE:
            if (sensorPick(p, b.sourceId, b.key, false)) p.r = SRC_IS_VALUE;   // a single value: sampled per cycle, never a packet hook
            break;
        default: break;   // off, or names nothing: no value (never another sensor's)
    }
    return p;
}
} // namespace

int srcResolve(StationValue g) { return g <= SV_HUM ? pickOf(g, MineIds()).r : SRC_NONE; }

void svSetRef(int sv, const char* ref)
{
    if (sv < 0 || sv >= SV_COUNT) return;
    TablesGuard g;
    strlcpy(gCfg.stationRef[sv], ref ? ref : "", sizeof(gCfg.stationRef[sv]));
    gSvGen = gSvGen + 1;
}

bool srcSetOldSel(int sv, int sel)
{
    if (sv < 0 || sv >= SV_COUNT || !srcSelValidFor(sv, sel)) return false;
    char out[SV_REF_LEN];
    {
        bool ok = false;
        lsWithTable([&](const LogicalSensorTable& t) { ok = svRefFromOldSel((StationValue)sv, sel, "", t, boardChips(), gCfg.stationRef[SV_TEMP], out); });
        if (!ok) return false;
    }
    svSetRef(sv, out);
    return true;
}

AirMask srcBoardChips() { return boardChips(); }

SrcPick srcPick(int sv)
{
    SrcPick sp;
    if (sv < 0 || sv >= SV_COUNT) return sp;
    const MineIds mine;
    const Pick p = pickOf((StationValue)sv, mine);
    sp.active = p.r != SRC_NONE;
    if (!sp.active) return sp;
    uint32_t sourceId = 0;
    const char* nat = svNaturalKey((StationValue)sv);
    if (nat) strlcpy(sp.key, nat, sizeof(sp.key));
    if (p.owner) {
        sourceId = p.owner;
        strlcpy(sp.key, p.key, sizeof(sp.key));
        if (p.r >= 0) { sp.isRadioIndex = true; sp.radioIndex = p.r; }
    }
    else if (p.probe >= 0) { sourceId = btTableId(btIndexOfProbe(p.probe)); strlcpy(sp.key, "temp", sizeof(sp.key)); }
    else {   // the board's native path: the chip / PCB input behind it
        AirMask m = boardChips();
        char iid[LS_INTERNAL_ID_LEN + 1];
        lsWithTable([&](const LogicalSensorTable& t) { if (svBoardEntry((StationValue)sv, t, m, iid)) strlcpy(sp.internalId, iid, sizeof(sp.internalId)); });
        return sp;
    }
    LogicalSensor e;
    if (lsGetBySourceId(sourceId, e)) strlcpy(sp.internalId, e.internalId, sizeof(sp.internalId));
    return sp;
}

const char* svWireKey(StationValue g)
{
    static const char* const keys[SV_WIRE_COUNT] = { "tempHum", "wind", "rain", "uv", "light", "pressure" };
    return g < SV_WIRE_COUNT ? keys[g] : "";
}

// The table ID behind a pick: a radio / network sensor's, the pool value's owner.
static void describe(const Pick& p, char* out, int len)
{
    if (p.r == SRC_NONE)          snprintf(out, len, "none");
    else if (p.r == SRC_IS_BOARD) snprintf(out, len, "board");
    else if (btIsBoardId(p.owner)) snprintf(out, len, "board");
    else                          snprintf(out, len, "radio:%08lX", (unsigned long)p.owner);
}

void srcDescribe(StationValue g, char* out, int len) { describe(pickOf(g, MineIds()), out, len); }
void srcDescribeHum(char* out, int len) { describe(pickOf(SV_HUM, MineIds()), out, len); }

static uint16_t bitsOf(const MineIds& mine)
{
    uint16_t bits = 0;
    for (int g = 0; g < SV_WIRE_COUNT; g++) {
        const Pick p = pickOf((StationValue)g, mine);
        const int r = p.r;
        // 0 none, 1 board, 2 wireless; a pool value by its owner
        const bool board = r == SRC_IS_BOARD || (r == SRC_IS_VALUE && btIsBoardId(p.owner));
        uint16_t v = r == SRC_NONE ? 0 : (board ? 1 : 2);
        bits |= (uint16_t)(v << (2 * g));
        bool low = false;   // the receiver's battery flag of a sensor with a radio entry
        if (p.owner) rfWith(p.owner, [&](const RfSensorReading& e) { low = !e.batteryOk; });
        if (low) bits |= 0x8000;
    }
    return bits;
}

uint16_t srcBits() { return bitsOf(MineIds()); }

// The temperature of the selected source 12 h ago for QFF (history.cpp; weak
// default for the host tests without it), refreshed once per cycle by
// srcUpdateCycle() - NAN = not known (then QFF takes the current temperature).
__attribute__((weak)) bool historyAgo(const char*, uint32_t, float&) { return false; }
static volatile float temp12hAgoC = NAN;

// Sea-level pressure of v (after calibration): QFF with the measured air when set (Config::pressReduction) and a pressure and
// a temperature are there (built in); else the qnh field's formula (station_derived.h, by default qnh(station.press, <altitude>)).
static void seaLevelOf(SrcValues& v)
{
    if (!altitudeKnown(gCfg.altitudeM) && gCfg.pressReduction == 1) return;   // no altitude entered: no QFF (the formula path below checks it itself)
    if (gCfg.pressReduction == 1 && v.pressValid) {
        if (v.tempValid) {
            const float t12 = temp12hAgoC;
            const float t = isnan(t12) ? v.tempC : 0.5f * (v.tempC + t12);
            v.pressSeaHpa = qffPressureHpa(v.pressAbsHpa, gCfg.altitudeM, t, v.humValid ? v.humidity : -1.0f);
        } else {
            v.pressSeaHpa = seaLevelPressureHpa(v.pressAbsHpa, gCfg.altitudeM);
        }
        v.qnhValid = true;
        return;
    }
    if (gCfg.pressReduction == 1) return;
    DfSource s;
    s.src = &v;
    float q;
    v.qnhValid = dfEval(DF_QNH, s, q);
    if (v.qnhValid) v.pressSeaHpa = q;
}

// Side-effect-free: fill v from the current board and wireless readings using
// the same source selection the cycle uses. srcUpdateCycle() stores the result
// in the station table (station_table.h); srcLive() returns it for the display without touching any state.
void srcCompute(SrcValues& v)
{
    v = SrcValues();
    const MineIds mine;   // one copy for all groups
    Pick p = pickOf(SV_TEMP, mine);   // a sensor's value is the pool's (p.v), the board's its native path
    // a sensor's value comes corrected from the pool; the board's native path gets its entry's correction here (srcBoardCorr):
    // every value is corrected once, at its sensor - the station itself has no correction (TODO 87)
    if (p.probe >= 0) {
        float t;
        if (boardProbeTempC(p.probe, t)) { v.tempValid = true; v.tempC = vmCorrectOwner(btTableId(btIndexOfProbe(p.probe)), "temp", t); }
    } else if (p.r == SRC_IS_BOARD) {
        v.tempValid = true;  v.tempC = srcBoardCorr(SV_TEMP, "temp", boardTempC);
    } else if (p.owner) {
        v.tempValid = true;  v.tempC = p.v;
    }
    // humidity: a station value of its own (by default Auto: the humidity of the sensor that delivers the temperature, else
    // none); a source of its own is taken as it measures - no conversion
    p = pickOf(SV_HUM, mine);
    if (p.r == SRC_IS_BOARD) { v.humValid = true; v.humidity = srcBoardCorr(SV_HUM, "hum", boardHumidity); }
    else if (p.owner)        { v.humValid = true; v.humidity = p.v; }
    if (v.humValid) v.humidity = v.humidity < 0.0f ? 0.0f : v.humidity > 100.0f ? 100.0f : v.humidity;
    p = pickOf(SV_UV, mine);
    if (p.r == SRC_IS_BOARD) {
        v.uvBoard = true;
        if (gIo.uvIndexCalibrated && isfinite(gIo.uvIndex)) { v.uvIndexValid = true; v.uvIndex = fmaxf(0.0f, srcBoardCorr(SV_UV, "uv", gIo.uvIndex)); }
    } else if (p.owner) { v.uvIndexValid = true; v.uvIndex = p.v; }
    p = pickOf(SV_LIGHT, mine);
    if (p.r == SRC_IS_BOARD) { v.lightValid = true; v.lightLux = fmaxf(0.0f, srcBoardCorr(SV_LIGHT, "lux", boardLux)); }
    else if (p.owner)        { v.lightValid = true; v.lightLux = p.v; }
    p = pickOf(SV_PRESS, mine);
    if (p.r == SRC_IS_BOARD) { v.pressValid = true; v.pressAbsHpa = srcBoardCorr(SV_PRESS, "press", boardPressAbs); }
    else if (p.owner)        { v.pressValid = true; v.pressAbsHpa = p.v; }
    seaLevelOf(v);
    v.rfBatteryLow = (bitsOf(mine) & 0x8000) != 0;
}

// The selection into the station table: computed aside, stored in one short bracket (the compute reads the radio table and
// takes locks - never inside the seqlock write).
static void srcPublish()
{
    SrcValues v;
    srcCompute(v);
    stUpdate([&v](StationSnap& s) { static_cast<SrcValues&>(s) = v; });
}

volatile uint32_t gSrcCycleCount = 0;
static volatile uint32_t lastCycleMs = 0;   // millis() of the last cycle (srcLastCycleMs(): any task)
// Sunshine sink (wx_upload.cpp); weak default so the host tests link without it.
__attribute__((weak)) void wxAddSunshine(float) {}
void srcUpdateCycle()
{
    calMoveStationCorr();   // old station corrections to their sensor, once its source is known (calibration.h)
    float t12;
    temp12hAgoC = historyAgo("station.temp", 12 * 3600UL, t12) ? t12 : NAN;
    srcPublish();
    gSrcCycleCount = gSrcCycleCount + 1;
    // light from a pool value has no packet hook: the sunshine duration is counted per cycle (the cycle's length, lux over
    // the threshold), like srcBoardLight() for the board
    const uint32_t now = millis();
    uint32_t dt = lastCycleMs ? now - lastCycleMs : 0;
    lastCycleMs = now;
    if (dt > 60000) dt = 60000;
    const StationSnap stn = stSnap();
    if (dt >= 1000 && stn.lightValid && srcResolve(SV_LIGHT) == SRC_IS_VALUE && stn.lightLux >= SUNSHINE_LUX_THRESHOLD) wxAddSunshine(dt / 1000.0f);
}

void srcRecompute() { srcPublish(); }

uint32_t srcLastCycleMs() { return lastCycleMs; }

const char* srcPressSeaName() { return gCfg.pressReduction == 1 ? "QFF" : "QNH"; }

SrcValues srcLive() { SrcValues v; srcCompute(v); return v; }

void srcBoardRain(float mm)
{
    if (srcResolve(SV_RAIN) == SRC_IS_BOARD) rainSinceStartAdd(mm * srcBoardFactor(SV_RAIN, "rain"));   // the rain gauge entry's factor
}

// Sunshine by radiation (astro_store.cpp); weak default: not available
__attribute__((weak)) bool astroSunnyByRadiation(float, int, bool&) { return false; }

namespace {
int      lastLightIdx = -1;
uint32_t lastLightMs  = 0;
uint32_t lastBoardLightMs = 0;

// Rain that fell while the rain sensor was not heard (see srcRfPacket()).
constexpr unsigned long RAIN_SPREAD_MAX_MS = 3600000UL;
int      lateRainIdx   = -1;
float    lateRainMm    = 0.0f;
float    lateRainPerMs = 0.0f;
uint32_t lateRainMs    = 0;
}

void srcBoardLight(float lux)
{
    // sunshine duration like a wireless light packet: the time since the
    // previous board sample counts as sunny if this one is above the threshold
    // (illuminance only; a board sensor has no W/m2 for sunMethod 1 / 2)
    const uint32_t now = millis();
    uint32_t dt = lastBoardLightMs ? now - lastBoardLightMs : 10000;
    lastBoardLightMs = now;
    if (srcResolve(SV_LIGHT) != SRC_IS_BOARD) return;
    if (dt < 1000) dt = 1000;
    if (dt > 60000) dt = 60000;
    if (lux >= SUNSHINE_LUX_THRESHOLD) wxAddSunshine(dt / 1000.0f);
}

namespace {
// Rain into the station's running total from the source `from` (a radio table index, or POOL_RAIN_FROM for a pool counter), after
// the rain factor (calibration.h). After an outage (gapMs > 0) the increase holds all the rain since the sensor was last heard.
// Counted at once it would look like a burst (every path's rain rate = amount / its send interval), so it is released at its
// average rate over the outage (at most 1 h) with the following samples instead - late, but the total stays complete.
void rainIn(int from, float mm, unsigned long gapMs)
{
    // mm comes corrected: a radio / network sensor's increase by its value `rain` (rf_sensors_data.cpp), the board's by srcBoardRain()
    const uint32_t now = millis();
    if (gapMs && mm > 0.0f) {
        if (lateRainIdx != from) lateRainMm = 0.0f;   // another source's rest: not the selected source
        lateRainIdx   = from;
        lateRainMm   += mm;
        lateRainPerMs = lateRainMm / (float)(gapMs < RAIN_SPREAD_MAX_MS ? gapMs : RAIN_SPREAD_MAX_MS);
        lateRainMs    = now;
        mm            = 0.0f;
    } else if (lateRainIdx == from && lateRainMm > 0.0f) {
        float part = lateRainPerMs * (float)(now - lateRainMs);
        if (part > lateRainMm) part = lateRainMm;
        lateRainMm -= part;
        mm         += part;
        lateRainMs  = now;
    }
    if (mm > 0.0f) rainSinceStartAdd(mm);
}

// A wind sample of a sensor as a whole from the pool: its mean, gust (at least the mean) and direction.
void windOf(int from, uint32_t owner)
{
    float avg, gust, dir;
    uint32_t age;
    if (!vrdRead(owner, "wind", avg, age)) return;
    if (!vrdRead(owner, "gust", gust, age) || gust < avg) gust = avg;
    const bool hasDir = vrdRead(owner, "dir", dir, age);
    windSample(from, avg, gust, hasDir ? dir : 0.0f, hasDir);
}
} // namespace

bool srcLightSolar(float& wm2, bool* fromLux)
{
    if (fromLux) *fromLux = false;
    const Pick p = pickOf(SV_LIGHT, MineIds());
    uint32_t age;
    if (p.owner && vrdRead(p.owner, "solar", wm2, age)) return true;   // measured: always first
    // illuminance only (Ecowitt WS68 / WS80 / WS90, a board VEML7700 ...): lux / the factor of Settings -> Values (0 = off)
    float lux = 0.0f;
    bool haveLux = true;
    if (p.r == SRC_IS_BOARD) lux = fmaxf(0.0f, srcBoardCorr(SV_LIGHT, "lux", boardLux));   // as the station's lux (srcStation)
    else if (p.owner) lux = p.v;
    else haveLux = false;
    if (!sunWm2For(false, 0.0f, haveLux, lux, gCfg.sunLuxFactor10, wm2)) return false;
    if (fromLux) *fromLux = true;
    return true;
}

bool srcLightLuxFromSolar()
{
    const Pick p = pickOf(SV_LIGHT, MineIds());
    float wm2;
    uint32_t age;
    return p.owner && vrdRead(p.owner, "solar", wm2, age);
}

void srcRfPacket(int idx, bool hasWind, float rainDeltaMm, bool hasLight, unsigned long rainGapMs)
{
    // the values are the pool's (published by rfStoreValues() before this call); the entry only says whose packet it is
    if (srcResolve(SV_RAIN) == idx) rainIn(idx, rainDeltaMm, rainGapMs);
    const uint32_t id = rfIdAt(idx);
    if (hasLight && srcResolve(SV_LIGHT) == idx) {
        // sunshine duration: the time since the previous light packet of this
        // sensor counts as sunny if this packet is above the threshold
        uint32_t now = millis();
        uint32_t dt = (lastLightIdx == idx && lastLightMs) ? now - lastLightMs : 12000;
        if (dt < 1000) dt = 1000;
        if (dt > 60000) dt = 60000;
        lastLightIdx = idx; lastLightMs = now;
        // Settings: illuminance threshold, or (sunMethod 1 / 2, a W/m2 sensor, location
        // set) solar radiation by the WMO-like or the Meteo-France rule (astro.h)
        float lux, wm2, native;
        uint32_t age;
        if (!vrdRead(id, "lux", lux, age)) return;
        bool sunny = lux >= SUNSHINE_LUX_THRESHOLD, byRad;
        // W/m2: the sensor's own value, else lux / "lx per W/m2" if that setting is on (never converted silently)
        if ((gCfg.sunMethod == 1 || gCfg.sunMethod == 2) &&
            sunWm2For(vrdRead(id, "solar", native, age), native, true, lux, gCfg.sunLuxFactor10, wm2) &&
            astroSunnyByRadiation(wm2, gCfg.sunMethod, byRad)) sunny = byRad;
        if (sunny) wxAddSunshine(dt / 1000.0f);
    }
    if (hasWind && srcResolve(SV_WIND) == idx) windOf(idx, id);   // the time this packet stands for: since the previous one of the same sensor
}

namespace {
// The part of the wind a value reference names (gust, direction): the value now, false = not set / no fresh value. A sensor as a
// whole: its own keys.
bool windPart(const Pick& p, int part, float& v)
{
    uint32_t age;
    if (p.whole) return vrdRead(p.owner, part == 0 ? "gust" : "dir", v, age);
    char ref[SV_REF_LEN];
    { TablesGuard g; strlcpy(ref, gCfg.windPartRef[part], sizeof(ref)); }
    ValueRef r;
    LogicalSensor e;
    return ref[0] && vrParse(ref, r) && r.kind == VR_VALUE && lsGetByInternalId(r.internalId, e) && vrdRead(e.sourceId, r.key, v, age);
}

// The time stamp of a pool value (millis() of its last update), false = none / not fresh.
bool poolStamp(uint32_t owner, const char* key, uint32_t& at)
{
    VpSample s;
    const int slot = vpFind(owner, key);
    if (slot < 0 || !vpRead(slot, s) || !s.has || (uint32_t)millis() - s.atMs > valueFreshMs(owner)) return false;
    at = s.atMs;
    return true;
}

constexpr int POOL_WIND_FROM = -100;   // windSample(): the pool value's own id (a radio table index is >= 0)
constexpr int POOL_RAIN_FROM = -101;   // rainIn(): the pool counter's
uint32_t poolWindAt = 0;
uint32_t poolRainAt = 0, poolRainOwner = 0;
char     poolRainKey[VP_KEY_LEN] = "";
float    poolRainLast = 0.0f;
bool     poolRainHave = false;
}

void srcPoolSample()
{
    // a wind / rain without a packet hook (a single value, or a sensor without a radio entry: a network sensor fed by REST / MQTT)
    const MineIds mine;
    const Pick pw = pickOf(SV_WIND, mine);
    uint32_t at;
    if (pw.r == SRC_IS_VALUE && poolStamp(pw.owner, pw.key, at) && at != poolWindAt) {
        poolWindAt = at;
        const float avg = pw.v;
        float gust = avg, dir = 0.0f;
        const bool hasGust = windPart(pw, 0, gust);
        if (!hasGust || gust < avg) gust = avg;
        const bool hasDir = windPart(pw, 1, dir);
        windSample(POOL_WIND_FROM, avg, gust, hasDir ? dir : 0.0f, hasDir);
    }
    const Pick pr = pickOf(SV_RAIN, mine);
    // another path counts the rain now (the sensor got a radio table entry, or the board gauge): the pool counter's base is
    // forgotten, so that coming back here only sets a new base - the increase meanwhile was counted there (no double count). A
    // stale value (SRC_NONE) keeps the base: the outage's increase is spread below.
    if (pr.r != SRC_IS_VALUE && pr.r != SRC_NONE) poolRainHave = false;
    if (pr.r == SRC_IS_VALUE && poolStamp(pr.owner, pr.key, at) && at != poolRainAt) {
        // a running counter: the increase since the last value counts; a smaller value is a reset (the counter starts again at 0); the
        // first value (or another counter) only sets the base - switching the source never jumps (sources.h). A sample after more than
        // the owner's freshness window: an outage, its increase is spread like a radio sensor's (rainIn()).
        const float total = pr.v;
        const bool same = poolRainHave && poolRainOwner == pr.owner && !strcmp(poolRainKey, pr.key);
        const float delta = !same ? 0.0f : total >= poolRainLast ? total - poolRainLast : total;
        const unsigned long gap = same && at - poolRainAt > valueFreshMs(pr.owner) ? at - poolRainAt : 0;
        poolRainAt = at;
        poolRainHave = true; poolRainOwner = pr.owner; strlcpy(poolRainKey, pr.key, sizeof(poolRainKey)); poolRainLast = total;
        rainIn(POOL_RAIN_FROM, delta, gap);
    }
}

void svSetWindPart(int part, const char* ref)
{
    if (part < 0 || part > 1) return;
    TablesGuard g;
    strlcpy(gCfg.windPartRef[part], ref ? ref : "", sizeof(gCfg.windPartRef[part]));
    gSvGen = gSvGen + 1;
}

WindStats srcRfWind(int path, bool tenMin)
{
    if (!tenMin) {
        if (path < 0 || path >= SRC_PATHS) return WindStats();
        return statsOf(acc[path]);
    }
    // bucket k back ends at bucketHeadMs - (k - 1) * RF_BUCKET_MS: taken while
    // that end lies within the last 10 min
    const uint32_t age = millis() - bucketHeadMs, span = WIND_SPAN_10MIN_MS + RF_BUCKET_MS;
    RfWindAcc t;
    for (int k = 0; bucketStarted && k < RF_BUCKETS && age < span && k * RF_BUCKET_MS < span - age; k++)
        t.add(bucket[(bucketHead + RF_BUCKETS - k) % RF_BUCKETS]);
    return statsOf(t);
}

void srcRfWindReset(int path)
{
    if (path >= 0 && path < SRC_PATHS) acc[path] = RfWindAcc();
}

int srcParamId(StationValue g)
{
    return g == SV_PRESS ? PARAM_SRC_PRESSURE : PARAM_SRC_TEMP_HUM + (int)g;
}
