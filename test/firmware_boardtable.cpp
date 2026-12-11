// Board sensors in the sensor list (src/board_table.cpp): entries, IDs, name resolution, stored forms.
#include "Arduino.h"
#include "board_table.h"
#include "names.h"
#include "globals.h"
#include "sources.h"
#include "net_sensor.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static uint32_t seq = 0;
static uint32_t rnd() { return 0x100001u + seq++ * 7; }

int main()
{
    // ---- table IDs ----
    static_assert(BT_COUNT == BS_PROBES + AIR_CHIP_COUNT + 9, "one entry per probe slot, chip and PCB input");
    assert(btTableId(0) == 0xE3000001UL && btIndexOfTableId(0xE3000001UL) == 0 && btIndexOfTableId(btTableId(BT_COUNT - 1)) == BT_COUNT - 1);
    assert(btIndexOfTableId(0xE3000000UL) == -1 && btIndexOfTableId(btTableId(BT_COUNT - 1) + 1) == -1 && btIndexOfTableId(0xE1000001UL) == -1);
    assert(!btIsBoardId(0) && !btIsBoardId(0xE1000001UL) && !btIsBoardId(0xE2000001UL) && !btIsBoardId(0x17000008UL));
    assert(btIsBoardId(btTableId(3)));
    // the PCB inputs come after the chips (the stored table IDs keep their meaning)
    assert(btIsProbe(2) && !btIsProbe(3) && btIsChip(btIndexOfChip(0)) && btIsChip(btIndexOfChip(AIR_CHIP_COUNT - 1)) && !btIsChip(btIndexOfPcb(0)));
    assert(btIndexOfPcb(0) == BS_PROBES + AIR_CHIP_COUNT && btIsPcb(btIndexOfPcb(BT_PCB_UVINPUT)) && !btIsPcb(BT_COUNT) && !btIsPcb(btIndexOfChip(0)));
    assert(btIndexOfChip(AIR_BME280) == BS_PROBES + AIR_BME280 && btTableId(btIndexOfChip(AIR_BME280)) == 0xE3000001UL + BS_PROBES + AIR_BME280);
    assert(btChipOfIndex(btIndexOfChip(AIR_SCD41)) == AIR_SCD41 && btChipOfIndex(btIndexOfPcb(0)) == -1 && btPcbOfIndex(btIndexOfPcb(2)) == 2 && btPcbOfIndex(0) == -1);
    for (int k = 0; k < BT_PCB_COUNT; k++) {
        char d[BS_ID_MAX + 1];
        btDefaultId(btIndexOfPcb(k), d, sizeof d);
        assert(lsCustomIdCheck(d) == LS_ID_OK && !btFieldValid(btIndexOfPcb(k), "temp"));   // valid custom IDs
    }
    { char d[BS_ID_MAX + 1]; btDefaultId(btIndexOfPcb(BT_PCB_ANEMOMETER), d, sizeof d); assert(!strcmp(d, "anemometer"));
      btDefaultId(btIndexOfPcb(BT_PCB_RAINGAUGE), d, sizeof d); assert(!strcmp(d, "raingauge"));
      btDefaultId(btIndexOfPcb(BT_PCB_UVINPUT), d, sizeof d); assert(!strcmp(d, "uvinput"));
      btDefaultId(btIndexOfPcb(BT_PCB_BATTERY), d, sizeof d); assert(!strcmp(d, "battery")); }
    // the PCB values of 4f: the UV input delivers volt + uv, the battery input volt; the wind / rain inputs none
    assert(btFieldValid(btIndexOfPcb(BT_PCB_UVINPUT), "volt") && btFieldValid(btIndexOfPcb(BT_PCB_UVINPUT), "uv") && !btFieldValid(btIndexOfPcb(BT_PCB_UVINPUT), "amps"));
    assert(btFieldValid(btIndexOfPcb(BT_PCB_BATTERY), "volt") && !btFieldValid(btIndexOfPcb(BT_PCB_BATTERY), "uv"));
    assert(!btFieldValid(btIndexOfPcb(BT_PCB_ANEMOMETER), "volt") && !btFieldValid(btIndexOfPcb(BT_PCB_RAINGAUGE), "volt"));
    // the I/O block entries (step 4c-2 C): fixed keys per entry; the stored table of an older build (22 board entries) gets them from btEnsure()
    assert(btFieldValid(btIndexOfPcb(BT_PCB_AUX), "volt") && btFieldValid(btIndexOfPcb(BT_PCB_AUX), "pulses_total") && !btFieldValid(btIndexOfPcb(BT_PCB_AUX), "rpm"));
    assert(btFieldValid(btIndexOfPcb(BT_PCB_WIND2), "gust") && btFieldValid(btIndexOfPcb(BT_PCB_WIND2), "dir") && !btFieldValid(btIndexOfPcb(BT_PCB_WIND2), "volt"));
    assert(btFieldValid(btIndexOfPcb(BT_PCB_HEATER), "duty") && btFieldValid(btIndexOfPcb(BT_PCB_FAN), "rpm") && btFieldValid(btIndexOfPcb(BT_PCB_FAN), "duty"));
    assert(btFieldValid(btIndexOfPcb(BT_PCB_VICTRON), "soc") && btFieldValid(btIndexOfPcb(BT_PCB_VICTRON), "yield_kwh") && !btFieldValid(btIndexOfPcb(BT_PCB_VICTRON), "volt"));
    assert(BT_COUNT <= LS_BOARD_MAX && BT_COUNT > 24 && btIndexOfPcb(BT_PCB_UVINPUT) == BS_PROBES + AIR_CHIP_COUNT + 2);   // the old entries keep their index

    // ---- a new table: every entry with its default custom ID, unique internal IDs ----
    lsTestTable() = LogicalSensorTable();
    LogicalSensorTable& t = lsTestTable();
    btEnsure(t, rnd);
    assert(t.count() == BT_COUNT);
    for (int i = 0; i < BT_COUNT; i++) {
        const int e = btFind(t, i);
        assert(e >= 0 && t.s[e].sourceId == btTableId(i) && lsIsInternalId(t.s[e].internalId));
        char def[BS_ID_MAX + 1];
        btDefaultId(i, def, sizeof(def));
        assert(!strcmp(t.s[e].customId, def));          // the default is a valid custom ID for every probe / chip (else the hex ID stayed)
        for (int j = 0; j < i; j++) assert(strcmp(t.s[e].internalId, t.s[btFind(t, j)].internalId) && strcasecmp(t.s[e].customId, t.s[btFind(t, j)].customId));
    }
    char id[BS_ID_MAX + 1];
    btGetId(btIndexOfProbe(0), id, sizeof(id));
    assert(!strcmp(id, "ds1"));
    btGetId(btIndexOfChip(AIR_BME280), id, sizeof(id));
    assert(!strcmp(id, "bme280"));
    btEnsure(t, rnd);                                    // again: nothing added
    assert(t.count() == BT_COUNT);

    // ---- the values a sensor can deliver ----
    assert(btFieldValid(0, "temp") && !btFieldValid(0, "hum") && !btFieldValid(BT_COUNT, "temp") && !btFieldValid(-1, "temp"));
    assert(btFieldValid(btIndexOfChip(AIR_BME280), "press") && btFieldValid(btIndexOfChip(AIR_BME280), "hum") && !btFieldValid(btIndexOfChip(AIR_BME280), "co2"));
    assert(btFieldValid(btIndexOfChip(AIR_SCD41), "co2") && btFieldValid(btIndexOfChip(AIR_MLX90614), "cloud"));
    assert(btFieldValid(btIndexOfChip(AIR_INA226), "watts") && btFieldValid(btIndexOfChip(AIR_ADS1115), "ain4") && !btFieldValid(btIndexOfChip(AIR_ADS1115), "ain5"));

    // ---- names resolve to the table ID; the stored form survives a rename ----
    auto ownerOf = [&](const char* name, const char* key) {   // names.h: the owner and the key of a name, 0 = not a sensor's value
        NameRef r;
        return nameParse(name, t, r) && r.kind == NK_VALUE && !strcmp(r.key, key) ? r.owner : 0u;
    };
    assert(ownerOf("ds1.temp", "temp") == btTableId(0));
    assert(ownerOf("DS1.temp", "temp") == btTableId(0));                         // custom IDs: any case
    assert(ownerOf("bme280.press", "press") == btTableId(btIndexOfChip(AIR_BME280)));
    assert(ownerOf("nobody.temp", "temp") == 0);
    char out[96], back[96];
    assert(namesToStored(t, "T {bme280.temp:f:.1} {ds1.temp} {temp}", out, sizeof(out)));
    char want[96];
    const int be = btFind(t, btIndexOfChip(AIR_BME280)), de = btFind(t, 0);
    snprintf(want, sizeof(want), "T {@%s.temp:f:.1} {@%s.temp} {temp}", t.s[be].internalId, t.s[de].internalId);
    assert(!strcmp(out, want));
    assert(btSetId(0, "keller") && btSetId(btIndexOfChip(AIR_BME280), "innen"));
    assert(namesToShown(t, out, back, sizeof(back)) && !strcmp(back, "T {innen.temp:f:.1} {keller.temp} {temp}"));   // a rename changes what is shown, not what is stored
    assert(ownerOf("@L000000.temp", "temp") == 0);
    char stored[40];
    snprintf(stored, sizeof(stored), "@%s.temp", t.s[de].internalId);
    assert(ownerOf(stored, "temp") == btTableId(0));
    assert(ownerOf("ds1.temp", "temp") == 0);                                    // renamed: the old custom ID is free again

    // ---- custom IDs are unique over the one table ----
    const int ls = lsAdd(lsTestTable(), 0x17000008, "Garten", rnd);
    assert(ls >= 0 && lsSetCustomId(lsTestTable(), ls, "garten"));
    assert(btIdTaken("garten", -1) && btIdTaken("GARTEN", -1));                              // a ★ sensor's
    assert(btIdTaken("keller", -1) && !btIdTaken("keller", 0));                              // a board entry's: not its own
    assert(!btIdTaken("neu", -1));
    assert(!btSetId(btIndexOfChip(AIR_BME280), "keller"));                                   // refused: used by another entry
    assert(!btSetId(0, "a b") && !btSetId(0, "L3F9A2C"));                                    // invalid / internal-ID shape
    assert(btSetId(0, "") && !strcmp(t.s[de].customId, "ds1"));                              // "" = the default

    // ---- name, reset ----
    btSetName(0, "Kellerfühler");
    btGetName(0, id, sizeof(id));
    assert(!strcmp(id, "Kellerfühler"));
    assert(btSetId(0, "keller"));
    btReset(t, 0);
    btGetName(0, id, sizeof(id));
    assert(!id[0]);
    btGetId(0, id, sizeof(id));
    assert(!strcmp(id, "ds1"));

    // ---- the stored table ----
    uint8_t blob[LS_BLOB_MAX];
    const size_t n = lsPack(t, blob, sizeof(blob));
    assert(n > 0);
    LogicalSensorTable u;
    assert(lsUnpack(u, blob, n) && lsEqual(t, u) && u.count() == BT_COUNT + 1);   // + the ★ entry added above
    // a table stored by the build with 22 board entries: the I/O block entries are added by btEnsure(), the old ones keep their IDs
    {
        LogicalSensorTable old;
        btEnsure(old, rnd);
        const int firstNew = btFind(old, btIndexOfPcb(BT_PCB_AUX));
        for (int k = 0; k < 5; k++) lsRemove(old, firstNew);
        assert(old.count() == BT_COUNT - 5);
        uint8_t ob[LS_BLOB_MAX];
        const size_t on = lsPack(old, ob, sizeof ob);
        LogicalSensorTable nu;
        assert(on > 0 && lsUnpack(nu, ob, on) && nu.count() == BT_COUNT - 5);
        btEnsure(nu, rnd);
        assert(nu.count() == BT_COUNT);
        for (int i = 0; i < BT_COUNT - 5; i++) assert(!strcmp(nu[i].internalId, old[i].internalId));
        for (int i = 0; i < BT_COUNT; i++) assert(btFind(nu, i) == i);
    }
    // btEnsure on a table that holds ★ entries only: the board entries go to the front, in board-index order
    {
        LogicalSensorTable star;
        lsAdd(star, 0x17000008, "Garten", rnd); lsAdd(star, 0x17000009, "Beet", rnd);
        btEnsure(star, rnd);
        assert(star.count() == BT_COUNT + 2 && lsMineCount(star) == 2);
        for (int i = 0; i < BT_COUNT; i++) assert(star.s[i].sourceId == btTableId(i) && lsIsBoard(star.s[i]));
        assert(star.s[BT_COUNT].sourceId == 0x17000008 && star.s[BT_COUNT + 1].sourceId == 0x17000009 && lsMineAt(star, 1) == BT_COUNT + 1);
    }
    LogicalSensorTable partial;                         // a table with a missing entry (a new chip kind): completed, the others kept
    lsAppend(partial, t.s[de]);
    btEnsure(partial, rnd);
    assert(partial.count() == BT_COUNT && !strcmp(partial.s[0].internalId, t.s[de].internalId));
    // ---- the old keys pn/pi/cn/ci taken over ----
    btReset(t, 0); btReset(t, BS_PROBES);
    btAdoptOld(BS_PROBES, "Innen", "h48innen");
    btGetName(BS_PROBES, id, sizeof(id)); assert(!strcmp(id, "Innen"));
    btGetId(BS_PROBES, id, sizeof(id));   assert(!strcmp(id, "h48innen"));
    btAdoptOld(BS_PROBES, "Anders", "zweite");           // already customised: kept
    btGetName(BS_PROBES, id, sizeof(id)); assert(!strcmp(id, "Innen"));
    btGetId(BS_PROBES, id, sizeof(id));   assert(!strcmp(id, "h48innen"));
    btAdoptOld(0, "", "h48innen");                       // taken by another entry: left at the default
    btGetId(0, id, sizeof(id)); assert(!strcmp(id, "ds1"));
    btAdoptOld(0, "", "");                               // nothing stored: nothing changes
    btGetId(0, id, sizeof(id)); assert(!strcmp(id, "ds1"));
    puts("board table ok");
    return 0;
}
