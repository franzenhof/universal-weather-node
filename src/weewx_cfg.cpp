#include "weewx_cfg.h"
#include "out_fields.h"
#include "value_read.h"
#include <cstring>

uint8_t wxRuleOfWindow(uint8_t ofWindow)
{
    switch (ofWindow) {
        case OWN_MAX:         return WXR_MAX;
        case OWN_MIN:         return WXR_MIN;
        case OWN_VECTOR:      return WXR_VECTOR;
        case OWN_COUNTER_SUM: return WXR_COUNTER_SUM;
        case OWN_MEAN:
        case OWN_LAST:        // no "last" in a record: the interval's mean
        default:              return WXR_MEAN;
    }
}

uint8_t wxFieldScale(const char* id)
{
    struct S { const char* id; uint8_t scale; };
    static const S t[] = {
        { "rain", 2 },                                   // 0.01 mm, up to 327 mm per interval
        { "windDir", 0 }, { "radiation", 0 },            // whole degrees, W/m2 up to 32767
        { "strikes", 0 }, { "strike_km", 0 },            // counts, whole km (as the sensors report)
    };
    for (const S& s : t) if (!strcmp(s.id, id)) return s.scale;
    const int f = ofFieldIndex(OFT_WEEWX, id);
    if (f >= 0 && (ofFields(OFT_WEEWX).f[f].flags & OFF_STATUS)) return 0;   // battery 0 / 1, reception in whole percent
    return 1;   // temperatures, humidities, pressures (1013.2 hPa), wind, UV, rain rate, soil, leaf, PM2.5
}

int wxFieldSlot(int field)
{
    if (field >= 0 && field < WX_FIXED_FIELDS) return field;
    if (field >= WX_FIXED_FIELDS && field < WX_FIXED_FIELDS + WX_FREE_ROWS) return WX_FREE_SLOT0 + (field - WX_FIXED_FIELDS);
    return -1;
}

int wxSlotField(uint8_t slot)
{
    if (slot < WX_FIXED_FIELDS) return slot;
    if (slot >= WX_FREE_SLOT0 && slot < WX_FREE_SLOT0 + WX_FREE_ROWS) return WX_FIXED_FIELDS + (slot - WX_FREE_SLOT0);
    return -1;
}

const char* wxSlotWire(uint8_t slot)
{
    return slot < WX_FIXED_FIELDS ? ofFields(OFT_WEEWX).f[slot].wire : nullptr;
}

uint8_t wxSlotScale(uint8_t slot)
{
    return slot < WX_FIXED_FIELDS ? wxFieldScale(ofFields(OFT_WEEWX).f[slot].id) : 1;
}

const char* wxSlotUnit(uint8_t slot)
{
    const char* w = wxSlotWire(slot);
    if (!w) return "";   // a free slot: its value's unit (weewx_free.h wxFreeUnit)
    // the status fields first: their columns start like the values (rainBatteryStatus is no rain amount)
    const uint8_t fl = ofFields(OFT_WEEWX).f[slot].flags;
    if (fl & OFF_STATUS_RX) return "percent";
    if (fl & OFF_STATUS_BATT) return "";   // 0 = OK, 1 = low: no unit (WeeWX has no group for it)
    struct U { const char* prefix; const char* unit; };
    static const U t[] = {   // by column name (prefix), first match
        { "windDir", "degree_compass" }, { "wind", "meter_per_second" },
        { "barometer", "mbar" }, { "pressure", "mbar" },
        { "rainRate", "mm_per_hour" }, { "rain", "mm" },
        { "radiation", "watt_per_meter_squared" }, { "UV", "uv_index" },
        { "lightning_strike_count", "count" }, { "lightning_distance", "km" },
        { "pm2_5", "microgram_per_meter_cubed" },
        { "outHumidity", "percent" }, { "inHumidity", "percent" }, { "extraHumid", "percent" },
        { "soilMoist", "percent" }, { "leafWet", "percent" },
        { "outTemp", "degree_C" }, { "inTemp", "degree_C" }, { "extraTemp", "degree_C" }, { "soilTemp", "degree_C" },
    };
    for (const U& u : t) if (!strncmp(w, u.prefix, strlen(u.prefix))) return u.unit;
    return "";
}

const char* wxRuleName(uint8_t rule)
{
    switch (rule) {
        case WXR_MAX:         return "max";
        case WXR_MIN:         return "min";
        case WXR_VECTOR:      return "vector";
        case WXR_COUNTER_SUM: return "sum";
        default:              return "mean";
    }
}

uint16_t wxRefWrap(int field, const char* ref)
{
    if (!ref || !ref[0] || !strncmp(ref, "station.", 8)) return 0;   // station rows are no raw sensor counters
    char key[VR_TEXT_MAX] = "";
    const char* dot = ref[0] == '@' ? strchr(ref, '.') : nullptr;
    if (dot) {   // "@iid.key[.view]"
        strncpy(key, dot + 1, sizeof key - 1);
        if (char* v = strchr(key, '.')) *v = 0;
    } else {     // "auto" / "@iid": the field's natural key
        strncpy(key, ofSensorKey(OFT_WEEWX, field), sizeof key - 1);
    }
    const uint32_t w = key[0] ? vrdFixedWrap(key) : 0;
    return w <= 0xFFFF ? (uint16_t)w : 0;
}

uint8_t wxBuildSpec(const char (*refs)[VR_TEXT_MAX], WxSlotSpec* spec, WxMask& enabled, const WxFreeTable* free, const uint8_t* freeKind)
{
    const OfTable t = ofFields(OFT_WEEWX);
    enabled = WxMask();
    for (uint8_t i = 0; i < WX_SLOTS; i++) spec[i] = WxSlotSpec();
    for (int f = 0; f < t.n; f++) {
        const int slot = wxFieldSlot(f);
        if (slot < 0) continue;
        const char* ref = refs[f];
        WxSlotSpec& s = spec[slot];
        if (wxIsFreeSlot((uint8_t)slot)) {
            const int k = f - WX_FIXED_FIELDS;
            if (!free || !free->r[k].name[0] || !ref[0]) continue;   // unused row: no slot
            s.rule = wxFreeRecRule(free->r[k].rule, freeKind ? freeKind[k] : 0);
            s.scale = 0;   // a float slot: no scale
        } else {
            s.rule  = wxRuleOfWindow(ofWindowOf(OFT_WEEWX, f, ref));
            s.scale = wxFieldScale(t.f[f].id);
            if (!ref[0]) continue;
        }
        s.wrap = s.rule == WXR_COUNTER_SUM ? wxRefWrap(f, ref) : 0;
        enabled.set((uint8_t)slot);
    }
    return WX_SLOTS;
}

int wxClampInterval(int minutes)
{
    for (uint8_t m : WX_INTERVALS) if (minutes == m) return m;
    return 5;
}
int wxClampRamDays(int days) { return days < 1 ? 1 : (days > WX_RAM_DAYS_MAX ? WX_RAM_DAYS_MAX : days); }
int wxClampFlashDays(int days) { return days < 1 ? 1 : (days > WX_FLASH_DAYS_MAX ? WX_FLASH_DAYS_MAX : days); }

WxPlan wxPlan(int intervalMin, int ramDays, int flashDays, WxMask enabledMask, size_t flashBudget)
{
    WxPlan p;
    p.intervalMin  = (uint8_t)wxClampInterval(intervalMin);
    p.ramDaysSet   = (uint8_t)wxClampRamDays(ramDays);
    p.flashDaysSet = (uint8_t)wxClampFlashDays(flashDays);
    p.recsPerDay   = 1440u / p.intervalMin;
    p.recBytes     = wxRecSize(enabledMask);

    const size_t ramDay = (size_t)p.recsPerDay * p.recBytes;
    const size_t ramFit = WX_RING_BYTES / ramDay;   // >= 2 even at 1 min with all 64 fields (test)
    p.ramDays   = (uint8_t)(p.ramDaysSet < ramFit ? p.ramDaysSet : (ramFit ? ramFit : 1));
    p.ringBytes = (size_t)p.ramDays * ramDay;
    if (p.ringBytes > WX_RING_BYTES) p.ringBytes = WX_RING_BYTES;

    p.flashDayBytes = (size_t)p.recsPerDay * (p.recBytes + WX_FRAME_OVERHEAD);
    p.flashDayBytes = (p.flashDayBytes + WX_FS_BLOCK - 1) / WX_FS_BLOCK * WX_FS_BLOCK;
    const size_t flashFit = flashBudget / p.flashDayBytes;
    p.flashDays  = (uint8_t)(p.flashDaysSet < flashFit ? p.flashDaysSet : (flashFit ? flashFit : 1));
    p.flashBytes = (size_t)p.flashDays * p.flashDayBytes;
    return p;
}
