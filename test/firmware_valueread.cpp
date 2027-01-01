// The one reader of a sensor's values (src/value_read.cpp) and the publishing of every table sensor's readings into the value
// pool (rfStoreValues(), src/rf_sensors_data.cpp): every received value is an ordinary value, "garten.temp" like "ds1.temp"; the
// pool is the only place values are read from (the radio table is the receiver's state).
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "rf_fsk17.h"
#include "board_table.h"
#include "value_read.h"
#include "value_meta.h"
#include "value_pool.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static const uint32_t A = 0x300000AA, N = 0xE1000001UL;

static RfSensorReading& put(int i, uint32_t id, uint8_t proto = RF_PROTO_FINEOFFSET)
{
    RfSensorReading r;
    r.used = true; r.id = id; r.proto = proto;
    rfTestEntry(i) = r;
    return rfTestEntry(i);
}
static bool poolHas(uint32_t owner, const char* key, float& v)
{
    VpSample s;
    const int slot = vpFind(owner, key);
    if (slot < 0 || !vpRead(slot, s) || !s.has) return false;
    v = s.v;
    return true;
}

int main()
{
    hostNow = 100000;
    gCfg.rfEn = 1;
    vpClearAll();
    rfClearAll();
    hostSetMine("300000AA");

    // ---- the keys and their meaning ----
    assert(VK_COUNT == 24 && !strcmp(RF_KEYS[VK_LEAK].key, "leak") && !strcmp(RF_KEYS[VK_SOLAR].key, "solar") && !strcmp(RF_KEYS[VK_PM4].key, "pm4") && !strcmp(RF_KEYS[VK_TEMP].key, "temp") && !strcmp(RF_KEYS[VK_DIST].key, "dist"));
    assert(vrdIsFixedKey("lux") && vrdIsFixedKey("pm25") && !vrdIsFixedKey("batt") && !vrdIsFixedKey("soil_moisture") && !vrdIsFixedKey(nullptr));
    assert(vrdFixedQuantity("temp") == VQ_TEMPERATURE && vrdFixedQuantity("hum") == VQ_HUMIDITY && vrdFixedQuantity("press") == VQ_PRESSURE);
    assert(vrdFixedQuantity("lux") == VQ_ILLUMINANCE && vrdFixedQuantity("moist") == VQ_SOIL_MOISTURE && vrdFixedQuantity("co2") == VQ_CO2);
    assert(vrdFixedQuantity("pm1") == VQ_PM && vrdFixedQuantity("pm25") == VQ_PM && vrdFixedQuantity("pm10") == VQ_PM);
    assert(vrdFixedQuantity("wind") == VQ_WIND_SPEED && vrdFixedQuantity("gust") == VQ_WIND_SPEED && vrdFixedQuantity("dir") == VQ_NUMBER && vrdFixedQuantity("rain") == VQ_PRECIPITATION && vrdFixedQuantity("nonsense") == VQ_NUMBER);

    // history kinds and counter wrap (4f): direction / wind speed / counters; strikes wrap at 256
    assert(vrdFixedKind("dir") == VKIND_DIRECTION && vrdFixedKind("wind") == VKIND_WIND_SPEED && vrdFixedKind("gust") == VKIND_WIND_SPEED);
    assert(vrdFixedKind("rain") == VKIND_COUNTER && vrdFixedKind("strikes") == VKIND_COUNTER && vrdFixedKind("temp") == VKIND_MEASUREMENT && vrdFixedKind("x") == VKIND_MEASUREMENT);
    assert(vrdFixedWrap("strikes") == 256 && vrdFixedWrap("rain") == 0 && vrdFixedWrap(nullptr) == 0);
    assert(vrdFixedQuantity("battv") == VQ_VOLTAGE && vrdFixedQuantity("supercap") == VQ_VOLTAGE && vrdFixedQuantity("ec") == VQ_NUMBER);
    assert(vrdIsFixedKey("strikes") && vrdIsFixedKey("lightning_km") && vrdIsFixedKey("ec") && vrdIsFixedKey("battv") && vrdIsFixedKey("supercap"));

    // ---- a ★ sensor's packet: its fixed fields are pool values under the placeholder keys ----
    RfSensorReading& r = put(0, A);
    RfValues v;
    v.ok = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT | RF_VAL_PRESS;
    v.tempC = 21.5f; v.humidity = 63; v.windAvgMs = 3.0f; v.windGustMs = 5.5f; v.windDirDeg = 270; v.rainTotalMm = 12.0f;
    v.uvIndex = 4.0f; v.lightLux = 30000.0f; v.pressureHpa = 1004.0f;
    r.hasMoisture = true; r.moisturePct = 41;                   // the extras are set by the decoder before the store
    r.hasPm25 = true; r.pm25 = 7.5f; r.hasCo2 = true; r.co2Ppm = 640;
    unsigned long gap;
    rfStoreValues(r, v, hostNow, gap);
    float x;
    assert(poolHas(A, "temp", x) && x == 21.5f && poolHas(A, "hum", x) && x == 63 && poolHas(A, "press", x) && x == 1004.0f);
    assert(poolHas(A, "wind", x) && x == 3.0f && poolHas(A, "gust", x) && x == 5.5f && poolHas(A, "dir", x) && x == 270);
    assert(poolHas(A, "rain", x) && x == 12.0f && poolHas(A, "uv", x) && x == 4.0f && poolHas(A, "lux", x) && x == 30000.0f);
    assert(poolHas(A, "moist", x) && x == 41 && poolHas(A, "pm25", x) && x == 7.5f && poolHas(A, "co2", x) && x == 640);
    assert(!poolHas(A, "leaf", x) && !poolHas(A, "pm1", x) && !poolHas(A, "dist", x) && !poolHas(A, "batt", x));
    // every published key is one of the fixed keys (one spelling), and the reader lists exactly them
    int slots[VP_PER_OWNER];
    const int n = vpOwnerSlots(A, slots, VP_PER_OWNER);
    assert(n == 12);
    for (int i = 0; i < n; i++) { char k[VP_KEY_LEN]; assert(vpKeyOf(slots[i], k) && vrdIsFixedKey(k)); }
    char keys[VP_PER_OWNER][VP_KEY_LEN];
    assert(vrdKeys(A, keys, VP_PER_OWNER) == 12 && !strcmp(keys[0], "temp") && !strcmp(keys[1], "hum") && !strcmp(keys[2], "press"));
    assert(!strcmp(keys[3], "wind") && !strcmp(keys[6], "rain") && !strcmp(keys[9], "moist"));

    // ---- the values of 4f: lightning strikes / storm distance (0 km = none detected, not published), EC, battery volts, supercap ----
    {
        lsAdd(lsTestTable(), 0x300000DDu, nullptr, lsRandom);   // a ★ sensor publishes its values
        RfSensorReading& l = put(1, 0x300000DDu);
        RfValues lv;
        lv.ok = RF_VAL_TEMP; lv.tempC = 10.0f;
        l.hasLightning = true; l.lightningCount = 255; l.lightningKm = 0;
        l.hasConductivity = true; l.conductivityUsCm = 812.0f; l.batteryMv = 2950; l.hasSupercap = true; l.supercapV = 3.8f;
        unsigned long lg;
        rfStoreValues(l, lv, hostNow, lg);
        float y;
        assert(poolHas(0x300000DDu, "strikes", y) && y == 255 && !poolHas(0x300000DDu, "lightning_km", y));
        assert(poolHas(0x300000DDu, "ec", y) && y == 812.0f && poolHas(0x300000DDu, "battv", y) && y > 2.94f && y < 2.96f && poolHas(0x300000DDu, "supercap", y) && y == 3.8f);
        l.lightningKm = 12;
        rfStoreValues(l, lv, hostNow, lg);
        assert(poolHas(0x300000DDu, "lightning_km", y) && y == 12);
        uint32_t age;
        assert(vrdRead(0x300000DDu, "strikes", y, age) && y == 255 && vrdRead(0x300000DDu, "lightning_km", y, age) && y == 12);
        l.lightningKm = 0;
        assert(vrdRead(0x300000DDu, "lightning_km", y, age) && y == 12);   // the entry is no source: a value changes with its packet
        rfStoreValues(l, lv, hostNow, lg);
        assert(!vrdRead(0x300000DDu, "lightning_km", y, age));   // 0 = none detected: no value
        l = RfSensorReading();
        vpResetOwner(0x300000DDu);
        lsRemove(lsTestTable(), lsFindBySourceId(lsTestTable(), 0x300000DDu));
    }

    // ---- only what the packet carried is stamped: a wind-only packet leaves the temperature's time alone ----
    hostNow += 2000;
    RfValues w; w.ok = RF_VAL_WIND; w.windAvgMs = 4.0f; w.windGustMs = 6.0f; w.windDirDeg = 10;
    rfStoreValues(r, w, hostNow, gap);
    VpSample s;
    assert(vpRead(vpFind(A, "temp"), s) && s.atMs == 100000 && vpRead(vpFind(A, "wind"), s) && s.atMs == hostNow && s.v == 4.0f);

    // ---- the reader: the pool's value with its own age; "batt" is the receiver's flag of the entry ----
    uint32_t age = 99;
    assert(vrdRead(A, "temp", x, age) && x == 21.5f && age == 2000);
    assert(vrdRead(A, "wind", x, age) && x == 4.0f && age == 0);
    assert(vrdRead(A, "batt", x, age) && x == 1.0f);
    assert(vrdRead(A, "co2", x, age) && x == 640);
    assert(!vrdRead(A, "leaf", x, age) && !vrdRead(A, "nonsense", x, age) && !vrdRead(0, "temp", x, age) && !vrdRead(0x300000BB, "temp", x, age));
    // a stale value is not read
    hostNow += SRC_RF_FRESH_MS + 1000;
    assert(!vrdRead(A, "temp", x, age));
    assert(valueFreshMs(A) == rfFreshMs(r) && valueFreshMs(btTableId(0)) == BT_FRESH_MS && valueFreshMs(0x300000BB) == SRC_RF_FRESH_MS);

    // ---- a value that is not a fixed field is the pool's, with its freshness window ----
    vpPut(A, "extra", 7.0f, (uint32_t)hostNow);
    assert(vrdRead(A, "extra", x, age) && x == 7.0f && age == 0);
    hostNow += rfFreshMs(r) + 1;
    assert(!vrdRead(A, "extra", x, age));
    vpPut(A, "extra", 8.0f, (uint32_t)hostNow);
    // order of the keys: the fixed fields that are present first, then the pool's others
    assert(vrdKeys(A, keys, VP_PER_OWNER) == 13 && !strcmp(keys[12], "extra"));
    assert(vrdKeys(A, keys, 3) == 3);

    // ---- a sensor that is only received publishes too (Auto without ★, the received-sensor outputs); its values go with its entry ----
    RfSensorReading& nb = put(1, 0x300000BB);
    RfValues t; t.ok = RF_VAL_TEMP; t.tempC = 10.0f;
    rfStoreValues(nb, t, hostNow, gap);
    assert(vrdRead(0x300000BB, "temp", x, age) && x == 10.0f && vrdReceived(0x300000BB));
    rfForgetValues(0x300000BB);   // taken over / removed / the table reset
    assert(vpFind(0x300000BB, "temp") < 0);
    rfForgetValues(A);            // a ★ sensor keeps its values (outputs, views and history name them)
    assert(vpFind(A, "temp") >= 0);
    rfStoreValues(nb, t, hostNow, gap);
    rfSensorsClear();
    assert(vpFind(0x300000BB, "temp") < 0 && vpFind(A, "temp") >= 0 && !vrdReceived(0x300000BB));
    put(0, A); put(1, 0x300000BB);
    // but a network sensor (★ entry) does, next to its numbers of the message
    assert(lsAdd(lsTestTable(), N, "Net", lsRandom) >= 0);
    RfSensorReading& ns = put(2, N, RF_PROTO_MQTT);
    rfStoreValues(ns, t, hostNow, gap);
    assert(poolHas(N, "temp", x) && x == 10.0f && vrdRead(N, "temp", x, age) && x == 10.0f);
    // the pool holds 32 ★ sensors with all their fixed fields: no refusals
    vpClearAll();
    std::string ids;
    for (int i = 0; i < 32; i++) { char b[16]; snprintf(b, sizeof b, "%s%08X", i ? ", " : "", 0x30001000u + (unsigned)i); ids += b; }
    hostSetMine(ids.c_str());
    assert(lsMineCount() == 32);
    rfClearAll();
    for (int i = 0; i < 32; i++) {
        RfSensorReading& q = put(i, 0x30001000u + (uint32_t)i);
        RfValues all; all.ok = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT | RF_VAL_PRESS;
        q.hasMoisture = q.hasPm1 = q.hasPm25 = q.hasPm10 = q.hasCo2 = q.hasLeafWetness = q.hasDistance = true;
        rfStoreValues(q, all, hostNow, gap);
        assert(vpDropped(q.id) == 0 && vpOwnerSlots(q.id, slots, VP_PER_OWNER) == 16);
    }

    puts("Firmware valueread regressions passed.");
    return 0;
}
