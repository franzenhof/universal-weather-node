// WeeWX output configuration (src/weewx_cfg.cpp): the window rule -> record rule mapping
// (the enums differ), scales, the strike counter's wrap, the slot table from the field
// references, the settings clamps and the depth cut to the RAM / flash budgets.
#include "weewx_cfg.h"
#include "out_fields.h"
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
        uint32_t defMask = 0;
        for (int i = 0; i < t.n; i++) {
            strncpy(rows[i], t.f[i].def, VR_TEXT_MAX - 1);
            if (rows[i][0]) defMask |= 1u << i;
        }
        WxSlotSpec spec[WX_SLOTS];
        uint32_t enabled = 0;
        assert(wxBuildSpec(rows, spec, enabled) == t.n && enabled == defMask);
        assert(spec[fRain].rule == WXR_COUNTER_SUM && spec[fRain].scale == 2 && spec[fRain].wrap == 0);
        assert(spec[fStrikes].rule == WXR_COUNTER_SUM && spec[fStrikes].wrap == 256);
        const int fGust = ofFieldIndex(OFT_WEEWX, "windGust"), fDir = ofFieldIndex(OFT_WEEWX, "windDir"), fKm = ofFieldIndex(OFT_WEEWX, "strike_km");
        assert(spec[fGust].rule == WXR_MAX && spec[fDir].rule == WXR_VECTOR && spec[fKm].rule == WXR_MIN);
        const int fIn = ofFieldIndex(OFT_WEEWX, "inTemp");
        assert(!(enabled >> fIn & 1));                              // off by default
        rows[fIn][0] = 0;
        strcpy(rows[fIn], "station.temp");
        wxBuildSpec(rows, spec, enabled);
        assert(enabled >> fIn & 1);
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
        // 1 min, all 32 fields: the ring is cut to what fits in 512 KB, never above
        p = wxPlan(1, 7, 14, 0xFFFFFFFFu, FILES_HALF);
        assert(p.recBytes == WX_REC_MAX && p.ramDaysSet == 7 && p.ramDays == WX_RING_BYTES / (1440u * WX_REC_MAX));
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
