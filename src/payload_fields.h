#pragma once
// The field table of the compact binary payload (FPort 3) - ONE source for the encoder, the drop logic, the size / airtime
// calculator of the settings page and the slot UI (docs/design/inputs-values-outputs.md, step 5, L1-L5). Pure code, no Arduino
// (host-tested: test/firmware_payloadfields.cpp; the v4 bytes are checked against a frozen copy of the old encoder).
//
// Layout of version 5 = version 4 plus an optional custom part: [5][mask 1-6 bytes][fixed fields as v4]
// [custom mask: 1 byte][per present custom field: code 1 byte (bits 0-6 quantity = VpQuantity ordinal, bit 7 = 4-byte value)
// + value 2 or 4 bytes, big endian]. The custom part is left out when no custom field is present in the uplink.
#include "payload.h"
#include "value_pool.h"
#include "value_meta.h"   // ValueKind

enum BinWidth : uint8_t { BW_U8 = 0, BW_U8X2, BW_U16, BW_I16, BW_U32 };
enum BinUnit  : uint8_t { BU_NONE = 0, BU_TEMP, BU_PRESS, BU_WIND, BU_RAIN, BU_RAIN_RATE };   // how the output unit applies to the slot
constexpr uint8_t BIN_NO_GROUP = 255;

struct BinFieldInfo {
    const char* id;          // stored form of the slot ("ds3", "wind_dir")
    const char* decKey;      // the decoder's key of the field (chirpstack/decoder.js)
    uint8_t     width;       // BinWidth
    bool        raw;         // an integer on air (no scaling, not finite-checked): direction, status, counters, codes
    float       scale;       // metric: raw = value * scale
    float       scaleImp;    // imperial output (status bit 6)
    uint8_t     unit;        // BinUnit
    uint32_t    quantities;  // bit per VpQuantity a remapped slot accepts (0 = not remappable)
    uint8_t     kind;        // ValueKind of the slot (direction slots: VKIND_DIRECTION), else VKIND_MEASUREMENT
    uint8_t     group;       // index into BIN_GROUPS, BIN_NO_GROUP = never dropped (status)
    bool        remap;       // a slot may hold another value of its quantity
};
extern const BinFieldInfo BIN_FIELDS[BIN_FIELD_COUNT];

struct BinGroup { const char* name; uint64_t bits; };   // the order is the drop order (after debug come the custom fields)
extern const BinGroup BIN_GROUPS[];
extern const int BIN_GROUP_COUNT;
constexpr int BG_DEBUG = 0;

// What a quantity looks like on air (custom fields, always metric): value = raw * mul / 10^exp10.
struct LwQuantity { uint8_t exp10; uint8_t mul; bool isSigned; };
extern const LwQuantity LW_QUANTITIES[];   // VQ_COUNT rows (static_assert in payload_fields.cpp)

constexpr int LW_CUSTOM_MAX = 8;
struct BinCustom {
    bool    on = false;     // configured
    bool    has = false;    // a value is present in this uplink
    uint8_t code = 0;       // quantity | 0x80 = 4 bytes
    double  v = 0;          // metric
};
struct BinValues {
    double   v[BIN_FIELD_COUNT] = {};
    double   v2 = 0;                  // the second byte of the output duty field (fan %)
    uint64_t present = 0;             // bit = field on air
    uint32_t groupOn = 0;             // bit = group of BIN_GROUPS is active (what dropNextGroup() looks at)
    uint8_t  version = 4;
    BinCustom c[LW_CUSTOM_MAX];
};

size_t binFieldSize(int bit);                         // bytes of a fixed field (0 for a bit out of range)
size_t binCustomSize(const BinCustom& c);             // 3 or 5
size_t lwPayloadSize(const BinValues& bv);            // the encoder's length, from the table only
BinValues binFromMeasurements(const Measurements& m); // every v4 quirk of the old encoder
// A slot takes a value (bit set, its group active) / is left out.
void binPut(BinValues& bv, int bit, double v);
void binClear(BinValues& bv, int bit);
size_t encodeBinaryValues(const BinValues& bv, uint8_t* out);     // out must hold BIN_MAX_SIZE
// The least important group still on air: "debug", then "custom 8" ... "custom 1", then today's order. nullptr = nothing left.
const char* binDropNextGroup(BinValues& bv);
size_t encodeBinaryFittedValues(BinValues bv, uint8_t* out, size_t limit, char* dropped = nullptr, size_t droppedSize = 0);
// Raw wire value of a custom field (clamped to the width): the calculator and the tests use it too.
long long lwRaw(uint8_t code, double v);
