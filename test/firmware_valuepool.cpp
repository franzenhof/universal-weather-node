// Value pool (src/value_pool.cpp): keys, slots per owner, reset, the quantity
// hook, and the lock-free reader against a writer on another thread (a torn
// slot - key of one value with the number of another - must never be seen).
#include "value_pool.h"
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

int main()
{
    char k[VP_KEY_LEN];
    // ---- keys ----
    assert(vpMakeKey("Soil_Moisture", k) && !strcmp(k, "soil_moisture"));
    assert(vpMakeKey("weather.temp", k) && !strcmp(k, "weather_temp"));
    assert(vpMakeKey("pm2.5", k) && !strcmp(k, "pm2_5"));
    assert(vpMakeKey("list.0.main.temp", k) && !strcmp(k, "list_0_main_temp"));
    assert(vpMakeKey("__a--b__", k) && !strcmp(k, "a_b"));
    assert(!vpMakeKey("", k) && !vpMakeKey("...", k) && !vpMakeKey(nullptr, k));
    assert(vpMakeKey("abcdefghijklmnopqrstuvwxyz0123", k) && strlen(k) == VP_KEY_LEN - 1);

    // ---- put / find / read ----
    vpClearAll();
    assert(vpFind(1, "temp") == -1);
    const uint32_t g0 = vpGeneration();
    const int a = vpPut(1, "temp", 21.5f, 1000);
    const int b = vpPut(1, "soil_moisture", 4.0f, 1001);
    const int c = vpPut(2, "temp", -3.0f, 1002);
    assert(a >= 0 && b >= 0 && c >= 0 && a != b && a != c);
    assert(vpGeneration() > g0);
    assert(vpFind(1, "temp") == a && vpFind(2, "temp") == c && vpFind(1, "nope") == -1 && vpFind(3, "temp") == -1);
    VpSample s;
    assert(vpRead(a, s) && s.has && s.v == 21.5f && s.atMs == 1000);
    const uint32_t g1 = vpGeneration();
    assert(vpPut(1, "temp", 22.0f, 2000) == a);                 // same key: the same slot, no new generation
    assert(vpGeneration() == g1);
    assert(vpRead(a, s) && s.v == 22.0f && s.atMs == 2000);
    assert(!vpRead(-1, s) && !vpRead(VP_SLOTS, s) && !vpRead(40, s));
    static_assert(VP_SLOTS >= 32 * 16 && VP_PER_OWNER >= 9 + 16, "room for 32 ★ sensors with all fixed fields, a network sensor's fixed fields and its 16 numbers");
    int list[VP_PER_OWNER];
    assert(vpOwnerSlots(1, list, VP_PER_OWNER) == 2 && list[0] == a && list[1] == b);   // arrival order
    assert(vpOwnerSlots(9, list, VP_PER_OWNER) == 0);
    assert(vpKeyOf(b, k) && !strcmp(k, "soil_moisture") && vpOwnerOf(b) == 1);
    assert(vpPut(0, "x", 1, 0) == -1 && vpPut(1, "", 1, 0) == -1 && vpPut(1, "abcdefghijklmnopqrstuvwxyz", 1, 0) == -1);

    assert(vpQuantityByKey("voltage") == VQ_VOLTAGE && vpQuantityByKey("x") == -1);
    assert(vpPut(7, "vbat", 3.9f, 5) >= 0);
    {   // quantities: unique keys, the conversion kind of the table, the appended ones keep the old indices
        for (int i = 0; i < VQ_COUNT; i++) {
            assert(vpQuantityByKey(VP_QUANTITIES[i].key) == i);
            assert(VP_QUANTITIES[i].step > 0.0f && VP_QUANTITIES[i].hstep >= 0.0f && VP_QUANTITIES[i].decimals <= 4);
        }
        assert(VQ_PERCENT == 11 && VQ_WIND_SPEED == 12 && VQ_DISTANCE == 13 && VQ_ABS_HUMIDITY == 14 && VQ_VPD == 15 && VQ_PRECIPITATION == 16 && VQ_PRECIPITATION_RATE == 17 && VQ_UV_INDEX == 18 && VQ_ENERGY == 19 && VQ_TEMP_DELTA == 20 && VQ_COUNT == 21);
        // R-19 a: a temperature difference converts x 1.8 (no offset) and keeps the plain number's storage resolution (a recorded trend column)
        assert(!strcmp(VP_QUANTITIES[VQ_TEMP_DELTA].key, "temp_delta") && VP_QUANTITIES[VQ_TEMP_DELTA].kind == PK_TEMP_DELTA && !VP_QUANTITIES[VQ_TEMP_DELTA].haClass);
        assert(VP_QUANTITIES[VQ_TEMP_DELTA].step == VP_QUANTITIES[VQ_NUMBER].step && VP_QUANTITIES[VQ_TEMP_DELTA].hstep == VP_QUANTITIES[VQ_NUMBER].hstep);
        assert(!strcmp(VP_QUANTITIES[VQ_ENERGY].key, "energy") && !strcmp(VP_QUANTITIES[VQ_ENERGY].unit, "kWh") && !strcmp(VP_QUANTITIES[VQ_ENERGY].haClass, "energy"));
        assert(!strcmp(VP_QUANTITIES[VQ_UV_INDEX].key, "uv_index") && VP_QUANTITIES[VQ_UV_INDEX].hstep == 0.1f && VP_QUANTITIES[VQ_UV_INDEX].unit[0] == '\0');
        assert(VP_QUANTITIES[VQ_TEMPERATURE].kind == PK_TEMP && VP_QUANTITIES[VQ_PRESSURE].kind == PK_PRESS &&
               VP_QUANTITIES[VQ_WIND_SPEED].kind == PK_SPEED && VP_QUANTITIES[VQ_VPD].kind == PK_PLAIN &&
               VP_QUANTITIES[VQ_NUMBER].kind == PK_PLAIN && VP_QUANTITIES[VQ_HUMIDITY].kind == PK_PLAIN);
        assert(!strcmp(VP_QUANTITIES[VQ_WIND_SPEED].unit, "m/s") && !strcmp(VP_QUANTITIES[VQ_VPD].unit, "kPa") &&
               !strcmp(VP_QUANTITIES[VQ_DISTANCE].unit, "m") && !strcmp(VP_QUANTITIES[VQ_ABS_HUMIDITY].unit, "g/m\xC2\xB3"));
        assert(!strcmp(VP_QUANTITIES[VQ_WIND_SPEED].haClass, "wind_speed") && !strcmp(VP_QUANTITIES[VQ_DISTANCE].haClass, "distance") &&
               !strcmp(VP_QUANTITIES[VQ_VPD].haClass, "pressure") && VP_QUANTITIES[VQ_ABS_HUMIDITY].haClass == nullptr);
        assert(VP_QUANTITIES[VQ_PRECIPITATION].kind == PK_RAIN && !strcmp(VP_QUANTITIES[VQ_PRECIPITATION].unit, "mm") && !strcmp(VP_QUANTITIES[VQ_PRECIPITATION].haClass, "precipitation"));
        // history columns: int16 x hstep, float32 where hstep is 0 (number, power, rates); precipitation 0.01 mm
        assert(VP_QUANTITIES[VQ_PRECIPITATION].hstep == 0.01f && VP_QUANTITIES[VQ_NUMBER].hstep == 0.0f && VP_QUANTITIES[VQ_POWER].hstep == 0.0f);
        assert(VP_QUANTITIES[VQ_TEMPERATURE].hstep == 0.1f && VP_QUANTITIES[VQ_HUMIDITY].hstep == 0.1f && VP_QUANTITIES[VQ_WIND_SPEED].hstep == 0.01f);
        assert(VP_QUANTITIES[VQ_PRECIPITATION].zeroBase && VP_QUANTITIES[VQ_ILLUMINANCE].zeroBase && !VP_QUANTITIES[VQ_TEMPERATURE].zeroBase);
        assert(VP_QUANTITIES[VQ_PRECIPITATION_RATE].kind == PK_RATE && !strcmp(VP_QUANTITIES[VQ_PRECIPITATION_RATE].unit, "mm/h") &&
               !strcmp(VP_QUANTITIES[VQ_PRECIPITATION_RATE].haClass, "precipitation_intensity") && VP_QUANTITIES[VQ_PRECIPITATION_RATE].hstep == 0.0f);
    }
    {   // vpPutNone: the key stays listed, the value is gone at once; a new key is created; a value comes back
        const int n = vpPutNone(8, "vpd", 50);
        assert(n >= 0 && vpFind(8, "vpd") == n && vpRead(n, s) && !s.has && s.atMs == 50);
        assert(vpOwnerSlots(8, list, VP_PER_OWNER) == 1 && vpKeyOf(list[0], k) && !strcmp(k, "vpd"));
        assert(vpPut(8, "vpd", 1.2f, 60) == n && vpRead(n, s) && s.has && s.v == 1.2f);
        assert(vpPutNone(8, "vpd", 70) == n && vpRead(n, s) && !s.has);
        const uint32_t g = vpGeneration();
        assert(vpPutNone(8, "vpd", 80) == n && vpGeneration() == g);   // existing slot: no new generation
        assert(vpPutNone(0, "x", 1) == -1 && vpPutNone(8, "", 1) == -1);
        vpResetOwner(8);
        assert(vpFind(8, "vpd") == -1);
    }

    // ---- per-owner and pool limits ----
    for (int i = 0; i < VP_PER_OWNER + 3; i++) {
        char key[16]; snprintf(key, sizeof key, "v%d", i);
        const int r = vpPut(3, key, (float)i, 10);
        assert((i < VP_PER_OWNER) == (r >= 0));
    }
    assert(vpDropped(3) == 3 && vpDropped(1) == 0);
    assert(vpPut(3, "v0", 99.0f, 11) >= 0);                      // an existing key still updates when the owner is full
    assert(vpOwnerSlots(3, list, VP_PER_OWNER) == VP_PER_OWNER);
    for (int o = 10; o < 10 + VP_SLOTS / VP_PER_OWNER + 1; o++)                              // the pool itself fills up
        for (int i = 0; i < VP_PER_OWNER; i++) { char key[16]; snprintf(key, sizeof key, "k%d", i); vpPut((uint32_t)o, key, 1, 0); }
    assert(vpPut(30, "late", 1, 0) == -1 && vpDropped(30) == 1);

    // ---- reset: slots are free again, other owners untouched, a new key may take the room ----
    vpResetOwner(3);
    assert(vpFind(3, "v0") == -1 && vpDropped(3) == 0 && vpOwnerSlots(3, list, VP_PER_OWNER) == 0);
    assert(vpFind(1, "temp") == a);
    const int again = vpPut(30, "late", 5, 0);
    assert(again >= 0 && vpRead(again, s) && s.v == 5.0f);
    const int back = vpPut(3, "v0", 1.0f, 1);                    // the owner may deliver again
    assert(back >= 0 && vpOwnerOf(back) == 3);

    // ---- received sensors (not ★): together at most VP_RECEIVED_MAX slots; ★ / station / board / computed keep their room ----
    vpClearAll();
    for (int o = 0; o < VP_RECEIVED_MAX / 8; o++)                // 32 neighbours' sensors with 8 values each
        for (int i = 0; i < 8; i++) { char key[16]; snprintf(key, sizeof key, "k%d", i); assert(vpPut(0x40000000u + (uint32_t)o, key, 1, 0, true) >= 0); }
    assert(vpPut(0x41000000u, "temp", 1, 0, true) == -1 && vpDropped(0x41000000u) == 1);   // one more neighbour: refused
    assert(vpPut(0x40000000u, "k0", 2, 1, true) >= 0);           // its existing keys still update
    assert(vpPut(0x300000AAu, "temp", 1, 0) >= 0);               // a ★ sensor's new key: room
    vpResetOwner(0x40000001u);                                   // a neighbour leaves the table: its room is free again
    assert(vpPut(0x41000000u, "temp", 1, 0, true) >= 0);
    vpClearAll();

    // ---- reader on another thread while the writer rewrites a slot (seqlock) ----
    vpClearAll();
    assert(vpPut(5, "x", 0.0f, 0) >= 0);
    std::atomic<bool> stop(false);
    std::atomic<int> bad(0), reads(0);
    std::thread reader([&] {
        while (!stop) {
            VpSample r;
            if (vpRead(0, r) && r.has) {
                reads++;
                // the writer always stores v == atMs: a torn read shows two different numbers
                if ((uint32_t)r.v != r.atMs) bad++;
            }
            char kk[VP_KEY_LEN];
            if (vpKeyOf(0, kk) && strcmp(kk, "x") && strcmp(kk, "y")) bad++;
        }
    });
    for (uint32_t i = 1; i <= 300000; i++) {
        vpPut(5, "x", (float)(i & 0xFFFFFF), i & 0xFFFFFF);
        if (i % 50000 == 0) { vpResetOwner(5); vpPut(5, i % 100000 ? "y" : "x", (float)i, i); }
    }
    stop = true;
    reader.join();
    assert(bad == 0);
    assert(reads > 0);
    puts("value pool ok");
    return 0;
}
