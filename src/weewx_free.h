#pragma once
// WeeWX output: the free columns (TODO 107, GitHub discussion #33). Under the fixed columns of the field table (out_fields.cpp
// WEEWX_FIELDS) come WX_FREE_ROWS free rows: a column name chosen by the user, any value of the node (the field's reference in
// orefs, `of11_free<n>`) and a rule. What this file keeps per row: the name, the rule and `since` - the time from which the
// records carry the row's current meaning (a new name or another value sets it: older records stored on the node go out without
// that column, never under the new name). NVS blob "wxfree" (config.cpp).
//
// The free rows have record slots of their own, WX_FREE_SLOT0 + row (weewx_rec.h: float32 values, no scale). Pure code,
// host-tested (test/firmware_weewxfree.cpp); the node's table is in weewx_out.cpp.
#include <cstddef>
#include <cstdint>

constexpr int     WX_FREE_ROWS     = 24;
constexpr size_t  WX_FREE_NAME_LEN = 32;   // incl. the terminator: up to 31 characters
constexpr uint8_t WX_FREE_SLOT0    = 64;   // the record slot of free row 0 (weewx_rec.h WX_FIXED_SLOTS)

// The rule of a free row: Auto (from the value's kind) or one chosen by hand. Stored as the number: appended, never inserted.
enum WxFreeRule : uint8_t { WFR_AUTO = 0, WFR_MEAN, WFR_MAX, WFR_MIN, WFR_VECTOR, WFR_SUM, WFR_COUNT };
extern const char* const WX_FREE_RULE_KEYS[WFR_COUNT];   // "auto" "mean" "max" "min" "vector" "sum" (the form, the backup)
int wxFreeRuleByKey(const char* key);                     // -1 = unknown

struct WxFreeRow {
    char     name[WX_FREE_NAME_LEN] = "";   // the WeeWX column, "" = the row is not used
    uint8_t  rule = WFR_AUTO;
    uint32_t since = 0;                     // Unix seconds; records before it go out without this column
};
struct WxFreeTable {
    WxFreeRow r[WX_FREE_ROWS];
};

// The record rule (weewx_rec.h WxRule) of a free row: the rule chosen by hand, else by the kind of its value (value_meta.h
// ValueKind): a direction = vector mean, a counter = the sum of its increases, everything else = the mean.
uint8_t wxFreeRecRule(uint8_t freeRule, uint8_t valueKind);

// What is wrong with the name of row `row` (the other rows: duplicates). isFixed(name) = a column of the fixed table (the caller's
// test, case-insensitive). "" is fine (the row is unused).
enum WxFreeNameCheck : uint8_t { WFN_OK = 0, WFN_SYNTAX, WFN_RESERVED, WFN_FIXED, WFN_DUPLICATE };
WxFreeNameCheck wxFreeNameCheck(const WxFreeTable& t, int row, bool (*isFixed)(const char* name));

// The WeeWX unit of a value's quantity (value_pool.h VpQuantity) as a free column sends it: only where the node's unit is the
// METRICWX unit of a WeeWX group ("degree_C", "mbar", "ppm", "lux" ...); "" = no WeeWX group fits (a plain number, kWh, kPa, g/m3,
// a temperature difference): the value goes out as it is, without a group. A direction (kind, value_meta.h) is "degree_compass".
const char* wxFreeUnit(uint8_t quantity, uint8_t valueKind);
// The decimals a free column is written with (the quantity's, value_pool.cpp).
uint8_t wxFreeDecimals(uint8_t quantity);

// NVS blob "wxfree": byte 0 = version (1), byte 1 = rows, per row: nameLen(1) name rule(1) since(4, little endian).
// Only the rows up to the last used one are written. 0 = buffer too small.
constexpr size_t WX_FREE_BLOB_MAX = 2 + WX_FREE_ROWS * (1 + (WX_FREE_NAME_LEN - 1) + 1 + 4);
size_t wxFreePack(const WxFreeTable& t, uint8_t* out, size_t len);
// false = damaged / unknown version (t is then empty). A row with a bad name or rule is dropped (empty).
bool   wxFreeUnpack(WxFreeTable& t, const uint8_t* in, size_t len);
bool   wxFreeEmpty(const WxFreeTable& t);

// What the JSON of the records and of /api/weewx needs of the free rows: the table and the quantity / kind of each row's value
// (resolved from its reference by the device, weewx_out.cpp weewxCols()).
struct WxCols {
    WxFreeTable t;
    uint8_t     quantity[WX_FREE_ROWS] = {};   // VpQuantity
    uint8_t     kind[WX_FREE_ROWS] = {};       // ValueKind
};
