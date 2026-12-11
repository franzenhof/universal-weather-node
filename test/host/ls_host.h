#pragma once
// Host-test helpers for the logical sensor table (src/lsensors.h): set the ★
// sensors from an ID list (as the old "Mine" text list) and read them back.
#include "lsensors.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_table.h"
#include "sources.h"
#include <string>
#include <vector>

inline void hostSetMine(const char* list)
{
    lsTestTable() = LogicalSensorTable();
    for (uint32_t id : rfParseIds(list)) lsAdd(lsTestTable(), id, nullptr, lsRandom);
}

inline std::string hostMine()
{
    char b[RF_MAX_SENSORS * 10 + 1];
    rfFormatIds(lsMineIdList(), b, sizeof b);
    return b;
}

// The 4.0.x number setting of a station value (sources.h SrcSel) as a reference - for tests written in those numbers:
//   0 auto, 34 off, 1 board (a chip's / the PCB input's entry, found or not), 2.. = the sensor of wireless slot n: the n-th
//   ★ entry, else the received sensor of that slot (a ★ entry is added for it; hostSrcNum(.., SRC_AUTO) removes those again).
inline std::vector<uint32_t>& hostTempStars() { static std::vector<uint32_t> v; return v; }
inline void hostDropTempStars()
{
    for (uint32_t id : hostTempStars()) { const int e = lsFindBySourceId(lsTestTable(), id); if (e >= 0) lsRemove(lsTestTable(), e); }
    hostTempStars().clear();
}
inline void hostPick(int sv, int rfIndex, const char* key = "")
{
    const uint32_t id = rfTestEntry(rfIndex).id;
    int e = lsFindBySourceId(lsTestTable(), id);
    if (e < 0) { e = lsAdd(lsTestTable(), id, nullptr, lsRandom); hostTempStars().push_back(id); }
    char ref[SV_REF_LEN];
    snprintf(ref, sizeof ref, "@%s%s%s", lsTestTable().s[e].internalId, key[0] ? "." : "", key);
    svSetRef(sv, ref);
}
inline void hostSrcNum(int sv, int sel)
{
    if (sel == SRC_AUTO) { hostDropTempStars(); svSetRef(sv, "auto"); return; }
    if (sel == SRC_OFF) { svSetRef(sv, ""); return; }
    if (sel == SRC_BOARD) {
        btEnsure(lsTestTable(), lsRandom);
        const int index = sv == SV_WIND ? btIndexOfPcb(BT_PCB_ANEMOMETER) : sv == SV_RAIN ? btIndexOfPcb(BT_PCB_RAINGAUGE) :
                          sv == SV_UV ? btIndexOfPcb(BT_PCB_UVINPUT) : btIndexOfChip(AIR_BME280);
        char ref[SV_REF_LEN];
        snprintf(ref, sizeof ref, "@%s", lsTestTable().s[btFind(lsTestTable(), index)].internalId);
        svSetRef(sv, ref);
        return;
    }
    if (sel >= SRC_DS1 && sel < SRC_SAME) {   // DS18B20 probe: its entry's temperature
        btEnsure(lsTestTable(), lsRandom);
        char ref[SV_REF_LEN];
        snprintf(ref, sizeof ref, "@%s.temp", lsTestTable().s[btFind(lsTestTable(), btIndexOfProbe(sel - SRC_DS1))].internalId);
        svSetRef(sv, ref);
        return;
    }
    int mine = -1;   // the n-th ★ entry that is not one of the helper's temporary ones
    {
        int n = 0;
        for (int e = 0; e < lsTestTable().count(); e++) {
            if (lsIsBoard(lsTestTable().s[e])) continue;
            bool temp = false;
            for (uint32_t id : hostTempStars()) temp |= lsTestTable().s[e].sourceId == id;
            if (temp) continue;
            if (n++ == sel - SRC_RF1) { mine = e; break; }
        }
    }
    if (mine >= 0) { char ref[SV_REF_LEN]; snprintf(ref, sizeof ref, "@%s", lsTestTable().s[mine].internalId); svSetRef(sv, ref); return; }
    const int idx = rfSensorIndexForSlot(sel - SRC_RF1);
    if (idx >= 0) hostPick(sv, idx);
    else svSetRef(sv, "@L000000");   // a slot nobody holds: names nothing
}
