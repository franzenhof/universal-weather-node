// One freshness rule (src/value_read.cpp valueFreshMs): a radio, a network and a board value get the same answer from
// vrdRead, voCollect and the placeholder lookup - fresh, just stale, after staleMask - and vrdExpire clears an old pool
// value so it never looks fresh again after a millis() wrap.
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "rf_sensors.h"
#include "rf_fsk17.h"
#include "board_table.h"
#include "net_sensor.h"
#include "value_read.h"
#include "value_out.h"
#include "value_meta.h"
#include "value_pool.h"
#include "ph_live.h"
#include "astro.h"
#include "time_sync.h"
#include <cassert>
#include <cstdio>
#include <cstring>

bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }

static const uint32_t RADIO = 0x300000AA, NET0 = 0xE1000001UL;

static bool viaVrd(uint32_t owner, const char* key) { float v; uint32_t a; return vrdRead(owner, key, v, a); }
static bool viaOut(const char* sensor, const char* key)
{
    bool has = false;   // outForEach lists the values that have a current number (named and generic alike)
    outForEach(OB_MQTT, [&](const OutItem& i) { if (!strcmp(i.sensor, sensor) && !strcmp(i.key, key)) has = true; });
    return has;
}
static bool viaName(const char* name)
{
    PhLive l; phLiveInit(l, nullptr, false);
    PhValue v;
    return phLiveLookup(name, v, &l);
}

int main()
{
    hostNow = 1000000;
    gCfg.rfEn = 1;
    vpClearAll();
    rfClearAll();
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    int e = lsAdd(lsTestTable(), RADIO, nullptr, lsRandom); assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "mast"));
    e = lsAdd(lsTestTable(), NET0, nullptr, lsRandom);      assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "ext"));
    btEnsure(lsTestTable(), lsRandom);
    const int be = btFind(lsTestTable(), btIndexOfChip(AIR_BME280));
    assert(be >= 0 && lsSetCustomId(lsTestTable(), be, "bme"));
    const uint32_t BOARD = btTableId(btIndexOfChip(AIR_BME280));
    const char* ids[3] = { lsTestTable().s[lsFindBySourceId(lsTestTable(), RADIO)].internalId, lsTestTable().s[lsFindBySourceId(lsTestTable(), NET0)].internalId, lsTestTable().s[be].internalId };
    for (int i = 0; i < 3; i++) assert(vmSet(vmTestTable(), ids[i], "temp", VQ_TEMPERATURE, true));

    // a radio sensor (entry + pool copy), a network slot (pool value), a board chip (pool value)
    {
        RfSensorReading& r = rfTestEntry(0);
        r.used = true; r.id = RADIO; r.proto = RF_PROTO_FINEOFFSET;
        RfValues v; v.ok = RF_VAL_TEMP; v.tempC = 4.5f;
        unsigned long gap;
        rfStoreValues(r, v, hostNow, gap);
    }
    vpPut(NET0, "temp", 11.0f, (uint32_t)hostNow);
    vpPut(BOARD, "temp", 21.0f, (uint32_t)hostNow);
    gCfg.net[0].freshMin = 10;   // the network slot's window: 10 min

    auto all = [&](bool want) {
        assert(viaVrd(RADIO, "temp") == want && viaVrd(NET0, "temp") == want && viaVrd(BOARD, "temp") == want);
        assert(viaOut("mast", "temp") == want && viaOut("ext", "temp") == want && viaOut("bme", "temp") == want);
        assert(viaName("mast.temp") == want && viaName("ext.temp") == want && viaName("bme.temp") == want);
    };
    all(true);
    // just before the windows end: still fresh (radio 5 min, network 10 min, board 10 min)
    hostNow += SRC_RF_FRESH_MS - 1000;
    assert(viaVrd(RADIO, "temp") && viaOut("mast", "temp") && viaName("mast.temp"));
    // just after the radio window: the radio value is stale everywhere, the others are not
    hostNow += 2000;
    assert(!viaVrd(RADIO, "temp") && !viaOut("mast", "temp") && !viaName("mast.temp"));
    assert(viaVrd(NET0, "temp") && viaOut("ext", "temp") && viaName("ext.temp"));
    // after the longer windows: everything is stale
    hostNow += 10 * 60000UL;
    all(false);
    // a new radio packet makes it fresh again; the pool's expiry stops it for good once it expired (the radio values are pool values)
    {
        RfSensorReading& r = rfTestEntry(0);
        RfValues v; v.ok = RF_VAL_TEMP; v.tempC = 5.0f;
        unsigned long gap;
        rfStoreValues(r, v, hostNow, gap);
    }
    assert(viaVrd(RADIO, "temp") && viaOut("mast", "temp") && viaName("mast.temp"));
    vrdExpire((uint32_t)hostNow + SRC_RF_FRESH_MS + 1000);   // the minute-tick after the window; hostNow stands for a wrapped millis()
    assert(!viaVrd(RADIO, "temp") && !viaOut("mast", "temp") && !viaName("mast.temp"));

    // pool expiry: a pool value older than its window is cleared by vrdExpire - after a millis() wrap its age (now - atMs)
    // would look young again; the slot stays listed
    vpPut(NET0, "soil", 3.0f, (uint32_t)hostNow);
    assert(viaVrd(NET0, "soil"));
    vrdExpire((uint32_t)hostNow + 11 * 60000UL);   // the minute-tick, 11 minutes later: the value is older than the 10 min window
    int slot = vpFind(NET0, "soil");
    VpSample s;
    assert(slot >= 0 && vpRead(slot, s) && !s.has);
    hostNow += 49UL * 86400000UL + 17UL * 3600000UL;   // ~49.7 days: the 32-bit age of the old stamp is small again
    assert(!viaVrd(NET0, "soil"));
    // a fresh value is not touched
    vpPut(BOARD, "press", 1000.0f, (uint32_t)hostNow);
    vrdExpire((uint32_t)hostNow + 1000);
    assert(viaVrd(BOARD, "press"));
    // a sensor that is only received (not ★): part of an output while its "Received sensors" switch is on (Config::outRxMask)
    {
        rfClearAll();
        RfSensorReading& r = rfTestEntry(1);
        r.used = true; r.id = 0x300000BB; r.proto = RF_PROTO_FINEOFFSET;
        RfValues v; v.ok = RF_VAL_TEMP; v.tempC = 7.0f;
        unsigned long gap;
        rfStoreValues(r, v, hostNow, gap);
        auto listed = [&](OutBit b) { int n = 0; outForEach(b, [&](const OutItem& i) { if (!strncmp(i.sensor, "rf", 2) && !strcmp(i.key, "temp")) n++; }); return n; };
        gCfg.outRxMask = obMask(OB_MQTT);
        assert(listed(OB_MQTT) == 1 && listed(OB_INFLUX) == 0 && outRxAllows(obMask(OB_MQTT), false) && !outRxAllows(obMask(OB_INFLUX), false));
        assert(outRxAllows(obMask(OB_INFLUX), true));                  // a ★ sensor is always part of it
        gCfg.outRxMask = 0;
        assert(listed(OB_MQTT) == 0);
        // per key, as a ★ sensor's values (R-19 e): the humidity of the last full message is too old, the sensor itself is fresh
        // (its temperature-only messages still arrive): only the temperature is sent
        RfValues h; h.ok = RF_VAL_HUM; h.humidity = 60;
        rfStoreValues(r, h, hostNow - SRC_RF_FRESH_MS - 60000UL, gap);
        rfStoreValues(r, v, hostNow, gap);
        assert(rfSensorFresh(r));
        auto keyListed = [&](const char* key) { int n = 0; outForEach(OB_MQTT, [&](const OutItem& i) { if (!strncmp(i.sensor, "rf", 2) && !strcmp(i.key, key)) n++; }); return n; };
        gCfg.outRxMask = obMask(OB_MQTT);
        assert(keyListed("temp") == 1 && keyListed("hum") == 0);
        rfStoreValues(r, h, hostNow, gap);                             // fresh again: sent again
        assert(keyListed("hum") == 1);
        gCfg.outRxMask = 0;
    }
    printf("Firmware freshness regressions passed.\n");
    return 0;
}
