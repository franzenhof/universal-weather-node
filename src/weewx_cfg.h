#pragma once
// WeeWX output (plan C9, step 4): the pure part of the output's configuration - which
// rule, scale and wrap each record slot gets from the field table (out_fields.h
// OFT_WEEWX, one slot per field), and how deep the two tiers can go within their
// budgets. Host-tested (test/firmware_weewxcfg.cpp); the device glue is weewx_out.cpp.
#include "weewx_rec.h"
#include "weewx_free.h"
#include "weewx_store.h"
#include "value_ref.h"
#include <cstddef>
#include <cstdint>

constexpr uint8_t WX_RAM_DAYS_MAX    = 7;
constexpr uint8_t WX_INTERVALS[]     = { 1, 5, 10, 15 };
constexpr size_t  WX_FS_BLOCK        = 4096;   // LittleFS rounds every day file up to a block

// The record rule of a field's window rule (out_fields.h OfWindow; the numbers differ).
uint8_t wxRuleOfWindow(uint8_t ofWindow);
// Decimals of a WeeWX field in the record (int16: barometer 1013.2 hPa at 1, rain 0.01 mm at 2).
uint8_t wxFieldScale(const char* id);
// The record slot of an OFT_WEEWX field: a fixed column's place in the table (slots 0-63, out_fields.h WX_FIXED_FIELDS), free row k
// WX_FREE_SLOT0 + k; -1 past the table. And back: the field of a slot, -1 = none (slots 54-63 are kept for new fixed columns).
int wxFieldSlot(int field);
int wxSlotField(uint8_t slot);
// The WeeWX column of a fixed record slot (= the OFT_WEEWX field's wire name), nullptr past the fixed columns (a free slot's name
// is its row's, WxCols).
const char* wxSlotWire(uint8_t slot);
// The decimals of a record slot (wxFieldScale of its field).
uint8_t wxSlotScale(uint8_t slot);
// The unit of a record slot in WeeWX's unit names, as the node sends it (METRICWX: degree_C, mbar,
// meter_per_second, mm ...; soil moisture and leaf wetness are percent, not WeeWX's centibar / count).
const char* wxSlotUnit(uint8_t slot);
// "mean", "max", "min", "vector", "sum" (WxRule).
const char* wxRuleName(uint8_t rule);
// The wrap modulus of the value a field's reference reads (the 8-bit strike counter: 256), 0 = none.
uint16_t wxRefWrap(int field, const char* ref);

// The slot table from the field references (OFT_WEEWX rows, orefsTargetRefs): spec has
// WX_SLOTS entries; returns the number of slots (WX_SLOTS). enabled = the fields with a
// reference (bit = slot): what a record holds at most. A free row counts only with a name and a
// reference; its rule is free->r[k].rule, Auto by freeKind[k] (ValueKind of its value; nullptr =
// a measurement: the mean). free nullptr = no free column.
uint8_t wxBuildSpec(const char (*refs)[VR_TEXT_MAX], WxSlotSpec* spec, WxMask& enabled,
                    const WxFreeTable* free = nullptr, const uint8_t* freeKind = nullptr);

// What the set depth needs and what fits: per day records x record size (enabled mask),
// the RAM ring cut to WX_RING_BYTES, the flash days cut to the budget (half the files
// partition) and WX_FLASH_DAYS_MAX. Settings outside their range are clamped first.
struct WxPlan {
    uint8_t  intervalMin = 5;
    uint32_t recsPerDay = 0;
    size_t   recBytes = 0;             // one record (RAM; flash adds the frame)
    uint8_t  ramDaysSet = 0, ramDays = 0;
    size_t   ringBytes = 0;            // the PSRAM ring to allocate
    uint8_t  flashDaysSet = 0, flashDays = 0;
    size_t   flashDayBytes = 0;        // one day file incl. the block rounding
    size_t   flashBytes = 0;           // flashDays x flashDayBytes
};
WxPlan wxPlan(int intervalMin, int ramDays, int flashDays, WxMask enabledMask, size_t flashBudget);

// Settings as the form / NVS give them -> valid values (interval one of 1/5/10/15, else 5;
// RAM days 1..7; flash days 1..14).
int wxClampInterval(int minutes);
int wxClampRamDays(int days);
int wxClampFlashDays(int days);
