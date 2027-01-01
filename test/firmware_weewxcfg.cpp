// WeeWX output configuration (src/weewx_cfg.cpp): the window rule -> record rule mapping
// (the enums differ), scales, the strike counter's wrap, the slot table from the field
// references, the settings clamps and the depth cut to the RAM / flash budgets.
#include "weewx_cfg.h"
#include "out_fields.h"
#include "value_meta.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static const size_t FILES_HALF = 0x230000 / 2;   // partitions.csv `files`

int main()
{
    // ---- rule mapping: by meaning, not by number ----
    assert(wxRuleOfWindow(OWN_MEAN) == WXR_MEAN && wxRuleOfWindow(OWN_MAX) == WXR_MAX);
    assert(wxRuleOfWindow(OWN_MIN) == WXR_MIN && wxRuleOfWindow(OWN_VECTOR) == WXR_VECTOR);
    assert(wxRuleOfWindow(OWN_COUNTER_SUM) == WXR_COUNTER_SUM && wxRuleOfWindow(OWN_LAST) == WXR_MEAN);

    // ---- scales ----
    assert(wxFieldScale("rain") == 2 && wxFieldScale("windDir") == 0 && wxFieldScale("strikes") == 0);
    assert(wxFieldScale("outTemp") == 1 && wxFieldScale("barometer") == 1);
    assert(wxQuantize(1085.0f, wxFieldScale("barometer")) < WX_RAW_MAX);   // the highest sea-level pressure fits

    // ---- wrap: only the strike counter ----
    const int fStrikes = ofFieldIndex(OFT_WEEWX, "strikes"), fRain = ofFieldIndex(OFT_WEEWX, "rain");
    assert(fStrikes >= 0 && fRain >= 0);
    assert(wxRefWrap(fStrikes, "auto") == 256 && wxRefWrap(fStrikes, "@L3F9A2C") == 256);
    assert(wxRefWrap(fStrikes, "@L3F9A2C.strikes") == 256 && wxRefWrap(fStrikes, "@L3F9A2C.strikes.day") == 256);
    assert(wxRefWrap(fRain, "station.rain") == 0 && wxRefWrap(fRain, "@L3F9A2C.rain") == 0 && wxRefWrap(fRain, "") == 0);

    // ---- slot table from the defaults ----
    {
        const OfTable t = ofFields(OFT_WEEWX);
        static char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
        WxMask defMask = 0;
        for (int i = 0; i < t.n; i++) {
            strncpy(rows[i], t.f[i].def, VR_TEXT_MAX - 1);
            if (rows[i][0]) defMask |= wxBit((uint8_t)i);
        }
        assert(!defMask.hi && t.n == WX_FIXED_FIELDS + WX_FREE_ROWS);   // the free rows are off by default
        WxSlotSpec spec[WX_SLOTS];
        WxMask enabled = 0;
        assert(wxBuildSpec(rows, spec, enabled) == WX_SLOTS && enabled == defMask);
        assert(spec[fRain].rule == WXR_COUNTER_SUM && spec[fRain].scale == 2 && spec[fRain].wrap == 0);
        assert(spec[fStrikes].rule == WXR_COUNTER_SUM && spec[fStrikes].wrap == 256);
        const int fGust = ofFieldIndex(OFT_WEEWX, "windGust"), fDir = ofFieldIndex(OFT_WEEWX, "windDir"), fKm = ofFieldIndex(OFT_WEEWX, "strike_km");
        assert(spec[fGust].rule == WXR_MAX && spec[fDir].rule == WXR_VECTOR && spec[fKm].rule == WXR_MIN);
        const int fIn = ofFieldIndex(OFT_WEEWX, "inTemp");
        assert(!enabled.test((uint8_t)fIn));                        // off by default
        rows[fIn][0] = 0;
        strcpy(rows[fIn], "station.temp");
        wxBuildSpec(rows, spec, enabled);
        assert(enabled.test((uint8_t)fIn));
        // the sensor status fields (slots past 31): battery = highest, reception = mean, whole numbers; the numbered ones off
        const int fRx = ofFieldIndex(OFT_WEEWX, "rxCheckPercent"), fTx = ofFieldIndex(OFT_WEEWX, "txBatteryStatus");
        const int fBr = ofFieldIndex(OFT_WEEWX, "bat_rain"), fS1 = ofFieldIndex(OFT_WEEWX, "signal1"), fB8 = ofFieldIndex(OFT_WEEWX, "batteryStatus8");
        assert(fRx >= 32 && fTx > fRx && fBr > fTx && fS1 > fBr && fB8 == WX_FIXED_FIELDS - 1 && WX_FIXED_FIELDS <= WX_FIXED_SLOTS && t.n <= OF_FIELDS_MAX);
        assert(spec[fRx].rule == WXR_MEAN && spec[fRx].scale == 0 && spec[fTx].rule == WXR_MAX && spec[fTx].scale == 0);
        assert(spec[fBr].rule == WXR_MAX && spec[fS1].rule == WXR_MEAN && spec[fB8].rule == WXR_MAX);
        assert(enabled.test((uint8_t)fRx) && enabled.test((uint8_t)fBr) && !enabled.test((uint8_t)fS1) && !enabled.test((uint8_t)fB8));
        // columns and units: a battery column is no rain amount or wind speed, though it starts like one
        assert(!strcmp(wxSlotWire((uint8_t)fBr), "rainBatteryStatus") && !strcmp(wxSlotUnit((uint8_t)fBr), ""));
        assert(!strcmp(wxSlotUnit((uint8_t)ofFieldIndex(OFT_WEEWX, "bat_wind")), "") && !strcmp(wxSlotUnit((uint8_t)ofFieldIndex(OFT_WEEWX, "bat_out")), ""));
        assert(!strcmp(wxSlotWire((uint8_t)ofFieldIndex(OFT_WEEWX, "bat_out")), "outTempBatteryStatus"));
        assert(!strcmp(wxSlotUnit((uint8_t)fRx), "percent") && !strcmp(wxSlotUnit((uint8_t)fS1), "percent") && !strcmp(wxSlotUnit((uint8_t)fTx), ""));
        assert(!strcmp(wxSlotUnit((uint8_t)fRain), "mm") && !strcmp(wxSlotUnit((uint8_t)ofFieldIndex(OFT_WEEWX, "windSpeed")), "meter_per_second"));
        assert(!strcmp(wxSlotUnit((uint8_t)ofFieldIndex(OFT_WEEWX, "outTemp")), "degree_C"));
        assert(wxSlotWire((uint8_t)WX_FIXED_FIELDS) == nullptr && wxSlotWire(WX_FREE_SLOT0) == nullptr);   // a free slot's name is its row's
        assert(!wxSlotUnit(WX_FREE_SLOT0)[0]);

        // ---- the free rows (weewx_free.h): field <-> slot, a slot only with a name and a value ----
        assert(wxFieldSlot(0) == 0 && wxFieldSlot(WX_FIXED_FIELDS - 1) == WX_FIXED_FIELDS - 1);
        assert(wxFieldSlot(WX_FIXED_FIELDS) == WX_FREE_SLOT0 && wxFieldSlot(WX_FIXED_FIELDS + WX_FREE_ROWS - 1) == WX_FREE_SLOT0 + WX_FREE_ROWS - 1);
        assert(wxFieldSlot(t.n) == -1 && wxFieldSlot(-1) == -1);
        for (int f = 0; f < t.n; f++) assert(wxSlotField((uint8_t)wxFieldSlot(f)) == f);
        assert(wxSlotField(WX_FIXED_FIELDS) == -1 && wxSlotField(63) == -1 && wxSlotField(WX_FREE_SLOT0 + WX_FREE_ROWS) == -1);   // kept free
        const int f1 = ofFieldIndex(OFT_WEEWX, "free1"), f3 = ofFieldIndex(OFT_WEEWX, "free3"), f24 = ofFieldIndex(OFT_WEEWX, "free24");
        assert(f1 == WX_FIXED_FIELDS && f24 == t.n - 1 && (t.f[f1].flags & OFF_WX_FREE));
        strcpy(rows[f1], "@L3F9A2C.co2");
        strcpy(rows[f3], "station.dir");
        strcpy(rows[f24], "@L3F9A2C.strikes");
        WxFreeTable ft;
        strcpy(ft.r[0].name, "co2");
        strcpy(ft.r[2].name, "windDirAvg");
        ft.r[23].rule = WFR_MAX;   // no name: no slot
        const uint8_t kinds[WX_FREE_ROWS] = { VKIND_MEASUREMENT, 0, VKIND_DIRECTION };
        wxBuildSpec(rows, spec, enabled);
        assert(!enabled.hi);                                        // without the table: no free column
        wxBuildSpec(rows, spec, enabled, &ft, kinds);
        assert(enabled.test(WX_FREE_SLOT0) && enabled.test(WX_FREE_SLOT0 + 2) && !enabled.test(WX_FREE_SLOT0 + 1) && !enabled.test(WX_FREE_SLOT0 + 23));
        assert(spec[WX_FREE_SLOT0].rule == WXR_MEAN && spec[WX_FREE_SLOT0 + 2].rule == WXR_VECTOR && spec[WX_FREE_SLOT0].scale == 0);
        assert(enabled.lo == (defMask.lo | wxBit((uint8_t)fIn).lo));   // the fixed part unchanged
        strcpy(ft.r[23].name, "strikes_max");
        wxBuildSpec(rows, spec, enabled, &ft, kinds);
        assert(enabled.test(WX_FREE_SLOT0 + 23) && spec[WX_FREE_SLOT0 + 23].rule == WXR_MAX && spec[WX_FREE_SLOT0 + 23].wrap == 0);
        ft.r[23].rule = WFR_SUM;                                    // a counter by hand: the strike counter's wrap
        wxBuildSpec(rows, spec, enabled, &ft, kinds);
        assert(spec[WX_FREE_SLOT0 + 23].rule == WXR_COUNTER_SUM && spec[WX_FREE_SLOT0 + 23].wrap == 256);
        ft.r[0].rule = WFR_AUTO;
        wxBuildSpec(rows, spec, enabled, &ft, nullptr);             // no kinds: Auto = the mean
        assert(spec[WX_FREE_SLOT0 + 2].rule == WXR_MEAN);
        rows[f1][0] = 0;                                            // a name without a value: no slot
        wxBuildSpec(rows, spec, enabled, &ft, kinds);
        assert(!enabled.test(WX_FREE_SLOT0));
    }

    // ---- clamps ----
    assert(wxClampInterval(1) == 1 && wxClampInterval(15) == 15 && wxClampInterval(2) == 5 && wxClampInterval(0) == 5);
    assert(wxClampRamDays(0) == 1 && wxClampRamDays(9) == 7 && wxClampRamDays(3) == 3);
    assert(wxClampFlashDays(-1) == 1 && wxClampFlashDays(20) == 14);

    // ---- budgets ----
    {
        const uint32_t m12 = 0xFFF;                                 // 12 fields: 33 B
        WxPlan p = wxPlan(5, 7, 7, m12, FILES_HALF);
        assert(p.recsPerDay == 288 && p.recBytes == 33 && p.ramDays == 7 && p.ringBytes == 7u * 288 * 33);
        assert(p.flashDays == 7 && p.flashDayBytes % WX_FS_BLOCK == 0 && p.flashDayBytes >= 288u * 36);
        // 1 min, all 64 fixed slots: the ring is cut to what fits in 512 KB, never above (still 2 days)
        p = wxPlan(1, 7, 14, WxMask(~0ull), FILES_HALF);
        assert(p.ramDays == 2 && p.recBytes == 141 && p.ramDaysSet == 7);
        assert(p.ramDays < 7 && p.ringBytes <= WX_RING_BYTES);
        // 1 min, every column there is (54 fixed + 24 free): one day in RAM, the flash tier holds the rest
        p = wxPlan(1, 7, 14, WxMask((1ull << WX_FIXED_FIELDS) - 1, (1u << WX_FREE_ROWS) - 1), FILES_HALF);
        assert(p.recBytes == 17 + 2 * 54 + 4 * 24 && p.ramDays == 1 && p.ringBytes <= WX_RING_BYTES);
        // every slot of the format: still one day
        p = wxPlan(1, 7, 14, WxMask(~0ull, ~0u), FILES_HALF);
        assert(p.recBytes == WX_REC_MAX && p.ramDaysSet == 7 && p.ramDays == WX_RING_BYTES / (1440u * WX_REC_MAX) && p.ramDays == 1);
        assert(p.ramDays < 7 && p.ringBytes <= WX_RING_BYTES);
        assert(p.flashDays < 14 && p.flashBytes <= FILES_HALF);    // flash cut to half the partition
        // 1 min, 12 fields: 14 flash days fit (plan: ~600 KB)
        p = wxPlan(1, 7, 14, m12, FILES_HALF);
        assert(p.flashDays == 14 && p.flashBytes <= FILES_HALF && p.ramDays == 7);
        // invalid settings are clamped before planning; a tiny budget still keeps one day
        p = wxPlan(3, 0, 99, m12, 1000);
        assert(p.intervalMin == 5 && p.ramDaysSet == 1 && p.flashDaysSet == 14 && p.flashDays == 1);
        // no field at all: header-only records, still a valid ring size
        p = wxPlan(15, 7, 7, 0, FILES_HALF);
        assert(p.recBytes == WX_REC_HDR && p.ringBytes == 7u * 96 * WX_REC_HDR);
    }

    printf("Firmware WeeWX config regressions passed.\n");
    return 0;
}
