// Value metadata and the list of values the free outputs send (src/value_meta.cpp, src/value_out.cpp).
#include "Arduino.h"
#include "board_table.h"
#include "value_meta.h"
#include "station_table.h"
#include "value_out.h"
#include "globals.h"
#include "net_sensor.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

// the generic part of the outputs in `bits`, selected values without a number included (outForEach, value_out.h)
static int collectOut(OutValue* out, int max, uint16_t bits)
{
    int n = 0;
    outForEach(bits, (uint8_t)OW_NO_NUMBER, [&](const OutValue& i) { if (n < max) out[n++] = i; });
    return n;
}

static uint32_t seq = 0;
static uint32_t rnd() { return 0x200001u + seq++ * 11; }

int main()
{
    lsTestTable() = LogicalSensorTable();
    btEnsure(lsTestTable(), rnd);   // the board block first, the network sensor after it
    const int ls = lsAdd(lsTestTable(), 0xE1000001UL, "Pflanze", rnd);
    assert(ls >= 0 && lsSetCustomId(lsTestTable(), ls, "pflanze1"));
    const char* net = lsTestTable().s[ls].internalId;
    const char* bme = lsTestTable().s[btFind(lsTestTable(), btIndexOfChip(AIR_BME280))].internalId;
    const char* ds1 = lsTestTable().s[btFind(lsTestTable(), 0)].internalId;

    // ---- defaults: board values have a meaning, others are numbers, nothing is sent ----
    assert(vmQuantity(bme, "temp") == VQ_TEMPERATURE && vmQuantity(bme, "press") == VQ_PRESSURE && vmQuantity(bme, "hum") == VQ_HUMIDITY);
    assert(vmQuantity(ds1, "temp") == VQ_TEMPERATURE && vmQuantity(bme, "ain1") == VQ_NUMBER && vmQuantity(net, "soil_moisture") == VQ_NUMBER);
    assert(!vmOut(bme, "temp") && !vmOut(net, "soil_moisture"));
    assert(vmDefaultQuantity(net, "temp") == VQ_TEMPERATURE && vmDefaultQuantity(net, "soil_moisture") == VQ_NUMBER);   // a ★ sensor's fixed field has its meaning

    // ---- set / change / remove ----
    ValueMetaTable& t = vmTestTable();
    t = ValueMetaTable();
    assert(vmSet(t, net, "soil_moisture", VQ_SOIL_MOISTURE, true) && t.n == 1);
    assert(vmQuantity(net, "soil_moisture") == VQ_SOIL_MOISTURE && vmOut(net, "soil_moisture"));
    assert(vmSet(t, net, "soil_moisture", VQ_SOIL_MOISTURE, false) && t.n == 1 && !vmOut(net, "soil_moisture") && vmQuantity(net, "soil_moisture") == VQ_SOIL_MOISTURE);
    assert(vmSet(t, bme, "temp", VQ_TEMPERATURE, true) && t.n == 2);          // the default meaning, but sent
    assert(vmSet(t, bme, "temp", VQ_TEMPERATURE, false) && t.n == 1);         // default and not sent: no entry
    assert(vmSet(t, net, "soil_moisture", VQ_NUMBER, false) && t.n == 0);     // back to the defaults
    assert(!vmSet(t, "L000000x", "a", VQ_NUMBER, true) && !vmSet(t, net, "Bad", VQ_NUMBER, true) && !vmSet(t, net, "", VQ_NUMBER, true));
    assert(!vmSet(t, net, "a", VQ_COUNT, true) && t.n == 0);
    for (int i = 0; i < VM_MAX; i++) { char k[8]; snprintf(k, sizeof k, "k%d", i); assert(vmSet(t, net, k, VQ_VOLTAGE, true)); }
    assert(!vmSet(t, net, "one_more", VQ_VOLTAGE, true) && t.n == VM_MAX);    // full
    assert(vmSet(t, net, "k0", VQ_CURRENT, true));                            // an existing entry still changes

    // ---- blob ----
    t = ValueMetaTable();
    assert(vmSet(t, net, "soil_moisture", VQ_SOIL_MOISTURE, true) && vmSet(t, bme, "press", VQ_PRESSURE, true) && vmSet(t, net, "vbat", VQ_VOLTAGE, false));
    uint8_t blob[VM_BLOB_MAX];
    const size_t n = vmPack(t, blob, sizeof blob);
    assert(n == 3 + VM_REC_SIZE * 3 && vmPack(t, blob, n - 1) == 0 && VM_REC_SIZE == 47 && VM_REC_SIZE_V2 == 39);
    ValueMetaTable u;
    assert(vmUnpack(u, blob, n) && u.n == 3 && !strcmp(u.e[0].key, "soil_moisture") && u.e[2].quantity == VQ_VOLTAGE && vmMetaOut(u.e[1]) && u.e[1].outSet == OB_LEGACY);
    assert(!vmUnpack(u, blob, n - 1) && u.n == 0);                            // damaged length
    blob[0] = 9;
    assert(!vmUnpack(u, blob, n));                                            // another version
    blob[0] = STORED_VALUE_META_VERSION; blob[3 + 0] = 'X';                   // an entry with a damaged ID is dropped, the rest kept
    assert(vmUnpack(u, blob, n) && u.n == 2);
    // the correction of a value (value x factor + offset): kept in the blob, identity = no entry, a version 2 blob reads without it
    {
        ValueMetaTable saved = t;   // t is the node's table
        ValueMetaTable c;
        assert(vmSetCorr(c, net, "vbat", 1.0f, 0.0f) && c.n == 0);            // identity: nothing to remember
        assert(vmSetCorr(c, net, "vbat", 1.02f, -0.1f) && c.n == 1 && c.e[0].corrF == 1.02f && c.e[0].corrO == -0.1f);
        assert(!vmSetCorr(c, net, "vbat", 0.0f, 1.0f) && !vmSetCorr(c, net, "vbat", NAN, 0.0f) && !vmSetCorr(c, "L000000x", "a", 2.0f, 0.0f));
        assert(vmSetCorr(c, VM_STATION, "temp", 1.0f, 0.5f) && c.n == 2);
        uint8_t cb[VM_BLOB_MAX];
        const size_t cn = vmPack(c, cb, sizeof cb);
        ValueMetaTable d;
        assert(vmUnpack(d, cb, cn) && d.n == 2 && d.e[0].corrF == 1.02f && d.e[0].corrO == -0.1f && d.e[1].corrF == 1.0f && d.e[1].corrO == 0.5f);
        // a version 2 blob (without the correction) is read, the corrections are identity
        uint8_t v2[3 + VM_REC_SIZE_V2 * 2];
        v2[0] = STORED_VALUE_META_VERSION_V2; v2[1] = 2; v2[2] = 0;
        for (int i = 0; i < 2; i++) memcpy(v2 + 3 + i * VM_REC_SIZE_V2, cb + 3 + i * VM_REC_SIZE, VM_REC_SIZE_V2);
        assert(vmUnpack(d, v2, sizeof v2) && d.n == 2 && d.e[0].corrF == 1.0f && d.e[0].corrO == 0.0f);
        // a damaged factor (0, not a number) reads as identity
        float zero = 0.0f; memcpy(cb + 3 + VM_REC_SIZE_V2, &zero, 4);
        assert(vmUnpack(d, cb, cn) && d.e[0].corrF == 1.0f && d.e[0].corrO == 0.0f);
        // the entry goes when it says nothing else; the correction survives a rename (vmMove)
        assert(vmSetCorr(c, net, "vbat", 1.0f, 0.0f) && vmFind(c, net, "vbat") < 0);
        assert(vmSetCorr(c, net, "a", 2.0f, 0.0f) && vmMove(c, net, "a", "b") && c.e[vmFind(c, net, "b")].corrF == 2.0f);
        // read through the node's table
        t = c;
        float cf, co;
        vmGetCorr(VM_STATION, "temp", cf, co); assert(cf == 1.0f && co == 0.5f);
        assert(vmCorrect(VM_STATION, "temp", 20.0f) == 20.5f && vmCorrect(VM_STATION, "hum", 20.0f) == 20.0f);
        // a corrected direction stays on 0..360 (board / network paths had 350 + 20 = 370)
        t = c;
        assert(vmSetCorr(t, VM_STATION, "dir", 1.0f, 20.0f));
        assert(vmCorrect(VM_STATION, "dir", 350.0f) == 10.0f && vmCorrect(VM_STATION, "dir", 100.0f) == 120.0f);
        assert(vmSetCorr(t, VM_STATION, "dir", 1.0f, -30.0f) && vmCorrect(VM_STATION, "dir", 10.0f) == 340.0f);
        t = saved;
    }

    // ---- prune: a sensor that is gone takes its entries along ----
    assert(vmSet(t, net, "soil_moisture", VQ_SOIL_MOISTURE, true));
    lsRemove(lsTestTable(), lsFindByInternalId(lsTestTable(), net));   // the board entries stay
    vmPrune(t);
    assert(t.n == 1 && !strcmp(t.e[0].internalId, bme));
    const int ls2 = lsAdd(lsTestTable(), 0xE1000001UL, "Pflanze", rnd);       // back, with a new internal ID
    assert(ls2 >= 0 && lsSetCustomId(lsTestTable(), ls2, "pflanze1"));
    net = lsTestTable().s[ls2].internalId;

    // ---- the list the outputs send ----
    t = ValueMetaTable();
    assert(vmSet(t, net, "soil_moisture", VQ_SOIL_MOISTURE, true) && vmSet(t, net, "vbat", VQ_VOLTAGE, true) && vmSet(t, net, "unused", VQ_NUMBER, false));
    assert(vmSet(t, bme, "temp", VQ_TEMPERATURE, true));
    vpClearAll();
    vpPut(0xE1000001UL, "soil_moisture", 31.5f, 1000);
    vpPut(btTableId(btIndexOfChip(AIR_BME280)), "temp", 21.5f, 1000);
    OutValue o[8];
    hostNow = 2000;
    int c = collectOut(o, 8, OB_LEGACY);
    assert(c == 3);                                                            // selected only; "unused" is not
    assert(!strcmp(o[0].sensor, "pflanze1") && !strcmp(o[0].key, "soil_moisture") && o[0].has && o[0].v == 31.5f && o[0].quantity == VQ_SOIL_MOISTURE && o[0].ageMs == 1000);
    assert(!strcmp(o[1].key, "vbat") && !o[1].has);                            // selected, never received
    assert(!strcmp(o[2].sensor, "bme280") && o[2].has && o[2].v == 21.5f);
    gCfg.net[0].freshMin = 60;                                                 // the network slot's own window: 60 min, the board value's is 10 min
    hostNow = 1000 + 11 * 60000UL;
    c = collectOut(o, 8, OB_LEGACY);                                                       // the board value is stale, the network one is not
    assert(c == 3 && o[0].has && !o[2].has);
    hostNow = 2000;
    assert(collectOut(o, 2, OB_LEGACY) == 2);                                 // at most max
    lsRemove(lsTestTable(), lsFindByInternalId(lsTestTable(), net));
    c = collectOut(o, 8, OB_LEGACY);
    assert(c == 1 && !strcmp(o[0].sensor, "bme280"));                          // a removed sensor's entries are not sent

    // ---- version 2: a bit per output; today's output is the default (step 4c-2 C) ----
    t = ValueMetaTable();
    const int ls3 = lsAdd(lsTestTable(), 0xE1000001UL, "Pflanze", rnd);       // the network sensor again (removed above)
    assert(ls3 >= 0 && lsSetCustomId(lsTestTable(), ls3, "pflanze1"));
    net = lsTestTable().s[ls3].internalId;
    assert(vmClassOf(VM_STATION, "temp") == OCL_STATION && vmClassOf(bme, "temp") == OCL_BOARD && vmClassOf(net, "temp") == OCL_RADIO &&
           vmClassOf(net, "soil_moisture") == OCL_OTHER);
    assert(vmDefaultQuantity(VM_STATION, "temp") == VQ_TEMPERATURE && vmDefaultQuantity(VM_STATION, "rain.year") == VQ_PRECIPITATION);
    vmReplace(t);
    assert(vmOutOn(VM_STATION, "temp", OB_MQTT) && vmOutOn(VM_STATION, "temp", OB_LOXONE) && vmOutOn(VM_STATION, "rain.year", OB_MQTT));
    assert(!vmOutOn(VM_STATION, "rain.year", OB_INFLUX) && vmOutOn(VM_STATION, "rain", OB_INFLUX) && !vmOutOn(VM_STATION, "solar", OB_MQTT));
    assert(vmOutOn(net, "temp", OB_MQTT) && vmOutOn(net, "temp", OB_HA) && !vmOutOn(net, "battv", OB_HA) && !vmOutOn(net, "soil_moisture", OB_MQTT));
    assert(!vmOutOn(bme, "temp", OB_MQTT));
    // a decision against the default stays an entry; back to the default removes it
    assert(vmSetOutBit(t, VM_STATION, "temp", OB_MQTT, false) && t.n == 1 && t.e[0].outSet == 1 && t.e[0].outMask == 0);
    vmReplace(t);
    assert(!vmOutOn(VM_STATION, "temp", OB_MQTT) && vmOutOn(VM_STATION, "temp", OB_HA) && !vmOut(VM_STATION, "temp"));
    assert(vmSetOutBit(t, VM_STATION, "temp", OB_MQTT, true) && t.n == 0);
    assert(vmSetOutBit(t, VM_STATION, "solar", OB_INFLUX, true) && t.n == 1 && vmSetOutBit(t, net, "soil_moisture", OB_LOXONE, true) && t.n == 2);
    vmReplace(t);
    assert(vmOutOn(VM_STATION, "solar", OB_INFLUX) && vmOutExplicit(VM_STATION, "solar", OB_INFLUX) && !vmOutExplicit(VM_STATION, "solar", OB_MQTT) && vmOut(net, "soil_moisture"));
    // GitHub #32: the base rows without a number of their own go to no output, a stored decision is ignored; their views do
    assert(stBaseOnlyKey("sun") && stBaseOnlyKey("wind_run") && !stBaseOnlyKey("rain") && !stBaseOnlyKey("sun.today") && !stBaseOnlyKey("temp"));
    assert(vmSetOutBit(t, VM_STATION, "sun", OB_MQTT, true) && vmSetOutBit(t, VM_STATION, "sun", OB_HA, true));
    vmReplace(t);
    for (int b = 0; b < OB_COUNT; b++) assert(!vmOutOn(VM_STATION, "sun", (OutBit)b) && !vmOutExplicit(VM_STATION, "sun", (OutBit)b) && !vmOutOn(VM_STATION, "wind_run", (OutBit)b));
    assert(vmSetOutBit(t, VM_STATION, "sun.today", OB_MQTT, true));
    vmReplace(t);
    assert(vmOutOn(VM_STATION, "sun.today", OB_MQTT));
    assert(vmSetOutBit(t, VM_STATION, "sun", OB_MQTT, false) && vmSetOutBit(t, VM_STATION, "sun", OB_HA, false) && vmSetOutBit(t, VM_STATION, "sun.today", OB_MQTT, false));
    vmReplace(t);
    assert(!vmSetOutBit(t, "nope", "x", OB_MQTT, true) && !vmSetOutBit(t, net, "Bad", OB_MQTT, true) && !vmSetOutBit(t, net, "x", OB_COUNT, true));
    // the old flag: the four legacy bits decided on; a default-on bit is decided OFF when the flag is cleared
    assert(vmSet(t, VM_STATION, "temp", VQ_TEMPERATURE, false));
    t = ValueMetaTable();
    assert(vmSet(t, VM_STATION, "rain.year", VQ_PRECIPITATION, true) && t.e[0].outSet == OB_LEGACY && t.e[0].outMask == OB_LEGACY);
    assert(vmSet(t, VM_STATION, "rain.year", VQ_PRECIPITATION, false) && t.n == 1 && t.e[0].outSet == (1u << OB_MQTT | 1u << OB_HA) && t.e[0].outMask == 0);   // default-on in MQTT / HA: decided off
    // reset: back to today's output for the bits asked
    assert(vmSetOutBit(t, VM_STATION, "solar", OB_LOXONE, true) && vmResetOut(t, 1u << OB_MQTT) >= 1);
    assert(vmFind(t, VM_STATION, "rain.year") >= 0 && (t.e[vmFind(t, VM_STATION, "rain.year")].outSet & (1u << OB_MQTT)) == 0);
    // entries of the station are kept by the prune, a key rename moves the entry along
    vmPrune(t);
    assert(vmFind(t, VM_STATION, "solar") >= 0);
    assert(vmSetOutBit(t, net, "soil_moisture", OB_METRICS, true) && vmMove(t, net, "soil_moisture", "wetness") && vmFind(t, net, "soil_moisture") < 0 && vmFind(t, net, "wetness") >= 0);
    assert(!vmMove(t, net, "nothing", "x") && !vmMove(t, net, "wetness", "Bad Key"));
    // the stored form: 3-byte header, a count above 255 fits; a version 1 blob converts (the old flag = four legacy bits)
    {
        ValueMetaTable big;
        for (int i = 0; i < VM_MAX; i++) { char k[8]; snprintf(k, sizeof k, "k%d", i); assert(vmSetOutBit(big, net, k, OB_INFLUX, true)); }
        assert(big.n == VM_MAX);
        std::vector<uint8_t> b(VM_BLOB_MAX);
        const size_t bn = vmPack(big, b.data(), b.size());
        ValueMetaTable back;
        bool v1 = true;
        assert(bn == VM_BLOB_MAX && vmUnpack(back, b.data(), bn, &v1) && !v1 && back.n == VM_MAX && back.e[255].outSet == (1u << OB_INFLUX) && back.e[255].outMask == back.e[255].outSet);
        uint8_t old[2 + 3 * VM_REC_SIZE_V1] = {};
        old[0] = 1; old[1] = 2;
        memcpy(old + 2, net, LS_INTERNAL_ID_LEN + 1);
        memcpy(old + 2 + 8, "vbat", 5);
        old[2 + 8 + 24] = VQ_VOLTAGE; old[2 + 8 + 24 + 1] = 1;
        memcpy(old + 2 + VM_REC_SIZE_V1, net, LS_INTERNAL_ID_LEN + 1);
        memcpy(old + 2 + VM_REC_SIZE_V1 + 8, "idle", 5);
        old[2 + VM_REC_SIZE_V1 + 8 + 24] = VQ_NUMBER; old[2 + VM_REC_SIZE_V1 + 8 + 24 + 1] = 0;
        ValueMetaTable conv;
        assert(vmUnpack(conv, old, 2 + 2 * VM_REC_SIZE_V1, &v1) && v1 && conv.n == 2);
        assert(conv.e[0].quantity == VQ_VOLTAGE && conv.e[0].outSet == OB_LEGACY && conv.e[0].outMask == OB_LEGACY && conv.e[1].outSet == 0);
        { ValueMetaTable bad; assert(!vmUnpack(bad, old, 2 + VM_REC_SIZE_V1, &v1) && bad.n == 0); }   // a length that does not fit
        // a v1 value with the flag on keeps coming out of the generic path of every legacy output after the conversion
        vmReplace(conv);
        vpClearAll(); vpPut(0xE1000001UL, "vbat", 3.7f, 1000); hostNow = 2000;
        OutValue ov[4];
        assert(collectOut(ov, 4, obMask(OB_INFLUX)) == 1 && collectOut(ov, 4, obMask(OB_LOXONE)) == 0 && collectOut(ov, 4, OB_ALL) == 1);
    }
    // the quantity alone: the output bits stay (the value list posts the quantity of every value on every save)
    t = ValueMetaTable();
    assert(vmSetOutBit(t, net, "soil_moisture", OB_INFLUX, true) && vmSetQuantity(t, net, "soil_moisture", VQ_SOIL_MOISTURE) && t.n == 1);
    assert(t.e[0].quantity == VQ_SOIL_MOISTURE && t.e[0].outSet == (1u << OB_INFLUX) && t.e[0].outMask == t.e[0].outSet);
    assert(vmSetOutBit(t, net, "soil_moisture", OB_INFLUX, false) && t.n == 1 && vmSetQuantity(t, net, "soil_moisture", VQ_NUMBER) && t.n == 0);   // all defaults: no entry
    assert(vmSetQuantity(t, net, "soil_moisture", VQ_NUMBER) && t.n == 0 && !vmSetQuantity(t, "nope", "x", VQ_NUMBER) && !vmSetQuantity(t, net, "x", VQ_COUNT));
    // a station row in the generic path: only the numbers, from the station table (the host build has no reader: no value)
    t = ValueMetaTable();
    assert(vmSetOutBit(t, VM_STATION, "solar", OB_METRICS, true) && vmSetOutBit(t, VM_STATION, "dir_text", OB_METRICS, true));
    vmReplace(t);
    OutValue so[4];
    assert(collectOut(so, 4, obMask(OB_METRICS)) == 1 && so[0].station && !strcmp(so[0].sensor, "station") && !strcmp(so[0].key, "solar"));
    // a value the output writes under a fixed name is not listed again by the generic part: station "temp" has a name in
    // every legacy output (an entry from the old flag decides all four bits), "temp.min_today" has none in InfluxDB
    t = ValueMetaTable();
    assert(vmSet(t, VM_STATION, "temp", VQ_TEMPERATURE, true) && vmSetOutBit(t, VM_STATION, "temp.min_today", OB_INFLUX, true));
    for (int i = 0; i < t.n; i++) if (!strcmp(t.e[i].key, "temp")) { t.e[i].outSet = OB_LEGACY; t.e[i].outMask = OB_LEGACY; }
    vmReplace(t);
    OutValue dn[4];
    assert(collectOut(dn, 4, obMask(OB_INFLUX)) == 1 && !strcmp(dn[0].key, "temp.min_today"));
    assert(collectOut(dn, 4, obMask(OB_MQTT)) == 0);   // "temp" is named there; "temp.min_today" was decided for InfluxDB only
    puts("value meta ok");
    return 0;
}
