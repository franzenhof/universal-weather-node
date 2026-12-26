#pragma once
// The values a free output sends (docs/design/inputs-values-outputs.md, step 3): the selected ones (value_meta.h
// `out`), with their sensor's custom ID, quantity and current number, in metric units. MQTT data, Home Assistant,
// InfluxDB and /metrics all read this one list, so what is selected is the same everywhere.
#include <stdint.h>
#include <new>
#include <type_traits>
#include <stdlib.h>
#include "lsensors.h"
#include "out_names.h"
#include "psram.h"
#include "units.h"
#include "value_meta.h"
#include "value_pool.h"
#include "view_meta.h"
#include "views.h"

// One value of an output: the item outForEach() hands out (and what OutList collects).
struct OutValue {
    char     internalId[LS_INTERNAL_ID_LEN + 1];   // the sensor's internal ID (VM_STATION for the rows)
    char     sensor[LS_CUSTOM_ID_MAX + 1];   // the sensor's custom ID (the first part of the value's name); "station" for the rows; "rf<radio ID>" for a sensor that is only received
    char     key[VP_KEY_LEN];                // the value
    uint8_t  quantity;                       // VpQuantity
    bool     has;                            // false: selected, but no current value (never received, stale); only with OW_NO_NUMBER
    float    v;                              // metric (temperatures in °C)
    uint32_t ageMs;
    uint8_t  view;                           // ViewId: VW_NONE = the value itself; else a view of it (view_meta.h; quantity = the result's)
    bool     station;                        // a station row ("station.rain_year"): internalId = VM_STATION, sensor = "station"
};
typedef OutValue OutItem;

// What the walk lists (outForEach, the ONE way an output reads its values):
//  - station rows first, then the value table (value_meta.h) in its order - that order is the contract of the outputs;
//  - OW_NAMED: also the values today's output writes under a fixed name (a station row, a ★ sensor's fixed key; selected by their
//    entry or by default, and the sensors that are only received when the output's *Received sensors* switch is on). Without it
//    only the generic part: the values an entry decided ON that the output has no fixed name for (values{}, val_ entities, value lines);
//  - the selected views of table sensors' values (view_meta.h) come last in both forms, as items with `view` set (never named: no
//    output has a fixed field for them);
//  - OW_NO_NUMBER: also a selected value without a current number (Home Assistant keeps its entity announced); only with the generic
//    part. The pool is read for the number only.
// bits: OB_* masks (obMask()); a value is listed when it is decided ON for any of them (OW_NAMED: one output).
enum OutWalk : uint8_t { OW_NAMED = 1, OW_NO_NUMBER = 2 };
typedef void (*OutItemFn)(const OutValue&, void*);
void outForEachImpl(uint16_t bits, uint8_t walk, OutItemFn fn, void* ctx);
// f runs with no lock held for OW_NAMED; the generic walk calls f under the table lock (TablesGuard): keep it to copying.
template <class F> void outForEach(uint16_t bits, uint8_t walk, F&& f)
{
    typedef typename std::remove_reference<F>::type Fn;
    struct T { static void call(const OutValue& i, void* c) { (*static_cast<Fn*>(c))(i); } };
    outForEachImpl(bits, walk, &T::call, &f);
}
// Every value that output b has ON (named and generic) with a current number; the number is metric.
template <class F> void outForEach(OutBit b, F&& f) { outForEach(obMask(b), (uint8_t)OW_NAMED, static_cast<F&&>(f)); }

// May a sensor be part of the outputs in `bits`? A ★ sensor always; one that is only received when the *Received sensors (not ★)*
// switch (Config::outRxMask) of one of the outputs is on.
bool outRxAllows(uint16_t bits, bool mine);

// The number an output sends (MQTT values / views / one topic per value, Home Assistant, Loxone): metric -> the device units
// (Settings -> Basics -> Units and the wind unit), by the value's quantity, like the fixed station fields. A quantity without a
// unit kind (humidity, voltage, a time ...) stays as it is; a temperature difference converts x 1.8 (no offset). /metrics and InfluxDB stay metric (4.1.1).
inline float outShown(const OutValue& o, const Config& c)
{
    return o.quantity < VQ_COUNT ? unitOut(VP_QUANTITIES[o.quantity].kind, o.v, c) : o.v;
}
// The unit of such a number ("\xC2\xB0" "F", "inHg", "mph", "in" ... or the quantity's own unit, "" = none).
inline const char* outUnitLabel(uint8_t quantity, const Config& c)
{
    if (quantity >= VQ_COUNT) return "";
    return unitLabelOf(VP_QUANTITIES[quantity].kind, VP_QUANTITIES[quantity].unit, c, true);
}

constexpr int OUT_LIST_MAX = VM_MAX + VWM_MAX;
// A list of up to OUT_LIST_MAX values (the PSRAM when there is one: ~25 KB, never on a task stack or in internal RAM).
struct OutList {
    OutValue* v = nullptr;
    int       n = 0;
    // the generic part of the outputs in `bits`, selected values without a number included (those that need one check `has`)
    explicit OutList(uint16_t bits)
    {
        v = static_cast<OutValue*>(bigAlloc(sizeof(OutValue) * OUT_LIST_MAX));
        if (v) outForEach(bits, (uint8_t)OW_NO_NUMBER, [this](const OutValue& i) { if (n < OUT_LIST_MAX) v[n++] = i; });
    }
    ~OutList() { free(v); }
    OutList(const OutList&) = delete;
    OutList& operator=(const OutList&) = delete;
};


