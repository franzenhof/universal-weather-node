#pragma once
// What a value means and whether it goes to the free outputs (docs/design/inputs-values-outputs.md, step 3).
// One entry per (sensor internal ID, value key) that differs from the default: the quantity (value_pool.h
// VpQuantity: unit, decimals, Home Assistant device_class, history scale) and the flag `out` = send this value to
// the free outputs (MQTT data, Home Assistant, InfluxDB, /metrics). Default: board values have their fixed
// meaning (temp = temperature ...), every other value is a plain number, and nothing is sent - so today's output
// stays exactly as it is until someone selects a value.
// Version 2 (step 4c-2 C): per output a bit (out_names.h OutBit): outSet = the bits that are decided in the entry, outMask =
// what they were decided to; a bit that is not decided follows today's output (mdOutDefault()). The old flag `out` = the four
// legacy bits decided on. Station values have the reserved owner VM_STATION.
// Persisted as the NVS blob "vmeta2" (config.cpp; "vmeta" = version 1, read once and removed after the first save), guarded by TablesGuard (tables_lock.h), the one lock of the sensor table, the value metadata and the computed store.
// Pure code, host-tested (test/firmware_valuemeta.cpp).
#include <stddef.h>
#include <stdint.h>
#include <type_traits>
#include "lsensors.h"
#include "out_names.h"
#include "value_pool.h"

constexpr int VM_MAX = 256;
// The owner of the station's rows ("station.temp"): reserved, no sensor has it (lsIsInternalId() refuses it: no leading 'L' + 6 chars).
constexpr const char* VM_STATION = "station";

// What a computed value stands for beyond its unit (computed.h; stored now, used by the counter / wind accumulation of
// the station values later): an ordinary measurement, a running counter (rain total), a direction (degrees, circular),
// a wind speed. Stored form = the index; key = text in the editor / API.
enum ValueKind : uint8_t { VKIND_MEASUREMENT = 0, VKIND_COUNTER, VKIND_DIRECTION, VKIND_WIND_SPEED, VKIND_COUNT };
extern const char* const VALUE_KIND_KEYS[VKIND_COUNT];   // "measurement", "counter", "direction", "wind_speed"
int vmKindByKey(const char* key);                        // -1 = unknown

struct ValueMeta {
    char    internalId[LS_INTERNAL_ID_LEN + 1] = "";   // the sensor ("L3F9A2C"), "" = free entry
    char    key[VP_KEY_LEN] = "";
    uint8_t quantity = VQ_NUMBER;
    uint8_t kind = 0;                // ValueKind (stored for pool values; 0 = the default of the value)
    uint16_t outMask = 0;            // per OutBit: the decided value
    uint16_t outSet = 0;             // per OutBit: 1 = decided here, 0 = today's output (mdOutDefault)
    uint8_t inUnit = 0;              // input unit of a network value (step 4c-2 E; 0 = the quantity's)
    float   corrF = 1.0f, corrO = 0.0f;   // the correction: value x corrF + corrO, applied where the value enters (identity = no correction)
};
struct ValueMetaTable {
    ValueMeta e[VM_MAX];
    int n = 0;                       // entries, packed at the front
};

// The node's table is private to value_meta.cpp (PSRAM, internal RAM as the fallback); every access holds TablesGuard
// (tables_lock.h), the same lock as the sensor table: vmWithTable() reads, vmEdit() changes it (the lambda runs under
// the lock, no I/O in it); results go out through captured variables. Never put a ValueMetaTable (10 KB) on a task
// stack: vmSnapshotTable() copies into the caller's box.
typedef void (*VmViewFn)(const ValueMetaTable& t, void* ctx);
typedef void (*VmEditFn)(ValueMetaTable& t, void* ctx);
void vmWithTableImpl(VmViewFn fn, void* ctx);
void vmEditImpl(VmEditFn fn, void* ctx);
template <class F> void vmWithTable(F&& f)
{
    typedef typename std::remove_reference<F>::type Fn;
    struct T { static void call(const ValueMetaTable& t, void* c) { (*static_cast<Fn*>(c))(t); } };
    vmWithTableImpl(&T::call, &f);
}
template <class F> void vmEdit(F&& f)
{
    typedef typename std::remove_reference<F>::type Fn;
    struct T { static void call(ValueMetaTable& t, void* c) { (*static_cast<Fn*>(c))(t); } };
    vmEditImpl(&T::call, &f);
}
// Counts every change of the node's table (edit, replace): an output that announces by selection compares it.
uint32_t vmGen();
void vmTouch();                                   // counts a change that is not an edit of this table (the view selection, view_meta.h)
void vmSnapshotTable(ValueMetaTable& out);        // the whole table as a copy (NVS save)
void vmReplace(const ValueMetaTable& t);          // load / restore / reset
bool vmSetNode(const char* internalId, const char* key, uint8_t quantity, bool out);   // vmSet() on the node's table, under the lock
#ifdef UWN_HOST_TEST_ACCESS
ValueMetaTable& vmTestTable();                    // host tests only: the node's table itself (single-threaded)
#endif

// The meaning a value has without an entry: the station row's, a board sensor's value by its key, a ★ sensor's fixed field
// (value_read.h vrdFixedQuantity), else a number.
uint8_t vmDefaultQuantity(const char* internalId, const char* key);
// The class of an owner's value for the output tables (out_names.h): VM_STATION = the station's rows, a table sensor's fixed key
// of a radio / network entry = OCL_RADIO, a board entry = OCL_BOARD, else OCL_OTHER.
OutClass vmClassOf(const char* internalId, const char* key);
// Is the value in today's output b without an entry? The station row / fixed key by its class and key, a board value by its entry
// and key (out_names.h onBoardName()).
bool    vmDefaultOut(const char* internalId, const char* key, OutBit b);
inline bool vmMetaOut(const ValueMeta& m) { return (m.outSet & m.outMask) != 0; }   // any bit decided on (the old flag)
int     vmFind(const ValueMetaTable& t, const char* internalId, const char* key);   // -1 = no entry
// Effective quantity (entry, else the default), under the lock.
uint8_t vmQuantity(const char* internalId, const char* key);
// Effective kind (ValueKind): the entry's when it set one (!= 0), else the value's own (the station row's, a computed value's, another
// node's, a radio sensor's fixed key's), else a measurement. Under the lock. vmDefaultKind: without the entry.
uint8_t vmKind(const char* internalId, const char* key);
uint8_t vmDefaultKind(const char* internalId, const char* key);
// The same for a sensor entry the caller holds (it need not be in the node's table: a table being checked): the entry's override of the node's metadata, else the entry's own.
uint8_t vmKindOf(const LogicalSensor& e, const char* key);
uint8_t vmDefaultKindOf(const LogicalSensor& e, const char* key);
// Only the kind / only the input unit (UnitId of units.h, 0 = the quantity's own unit) of a pool value; a result equal to the default
// removes the entry. false = refused (full, invalid key / ID / unit).
bool    vmSetKind(ValueMetaTable& t, const char* internalId, const char* key, uint8_t kind);
bool    vmSetInUnit(ValueMetaTable& t, const char* internalId, const char* key, uint8_t unit);
// The correction of a value (value x factor + offset): set / read / apply. Identity (1, 0) removes the entry's correction; the entry goes when
// it says nothing else. false = refused (full, invalid key / ID, factor 0 or not a number).
bool    vmSetCorr(ValueMetaTable& t, const char* internalId, const char* key, float factor, float offset);
void    vmGetCorr(const char* internalId, const char* key, float& factor, float& offset);   // (1, 0) without an entry; under the lock
float   vmCorrect(const char* internalId, const char* key, float v);                        // v x factor + offset, under the lock
float   vmCorrectOwner(uint32_t sourceId, const char* key, float v);                        // the same for the table entry of a source ID (no entry: v)
// Is the pool value (internalId, key) corrected where it enters (board and network values: all; a radio sensor: the keys the
// receiver corrects; computed: none)? The Values tab offers a correction only for those (settings_vals.cpp svCorrectable()).
bool    vmCorrectedAtSource(const char* internalId, const char* key);
uint8_t vmInUnit(const char* internalId, const char* key);   // the entry's input unit (UnitId), 0 = the quantity's own; under the lock
// Is the value in output b? The entry's decision, else today's output (mdOutDefault()). Under the lock.
bool    vmOutOn(const char* internalId, const char* key, OutBit b);
// Pure form of the same on a table (the caller holds the lock / owns the table).
bool    vmOutOnIn(const ValueMetaTable& t, const char* internalId, const char* key, OutBit b);
// The entry has decided the bit ON: the generic part of an output (values{}, val_ entities, the value lines) sends exactly these.
// The old flag `out` (any of the four legacy bits).
bool    vmOutExplicit(const char* internalId, const char* key, OutBit b);
bool    vmOut(const char* internalId, const char* key);
// Sets the quantity and the old flag: out true decides the four legacy bits ON, false returns them to today's output (the
// decisions are dropped, a default-on bit is decided OFF so the value stays "not sent"). An entry equal to the defaults is
// removed. false = refused (full, invalid key / ID).
bool    vmSet(ValueMetaTable& t, const char* internalId, const char* key, uint8_t quantity, bool out);
// Only the quantity (the output bits stay). An entry equal to the defaults is removed. false = refused (full, invalid key / ID).
bool    vmSetQuantity(ValueMetaTable& t, const char* internalId, const char* key, uint8_t quantity);
bool    vmSetQuantityNode(const char* internalId, const char* key, uint8_t quantity);   // under the lock
// One bit: on = in the output. A result equal to today's output drops the decision (so "Default mapping" = removing bits).
bool    vmSetOutBit(ValueMetaTable& t, const char* internalId, const char* key, OutBit b, bool on);
// Back to today's output for the bits in `bits` (all values; the quantities stay). Returns the entries changed.
int     vmResetOut(ValueMetaTable& t, uint16_t bits);
// A value got another key: its entry moves along (quantity, bits ...). false = no entry / the new key is taken or invalid.
bool    vmMove(ValueMetaTable& t, const char* internalId, const char* from, const char* to);
// Drops the entries of sensors that are in neither table any more.
void    vmPrune(ValueMetaTable& t);

// NVS blob v3: byte 0 = version, bytes 1-2 = entries (little endian), then per entry internalId[8] key[24] quantity kind
// outMask(2) outSet(2) inUnit corrF(4) corrO(4). Version 2 (read only): the same without the correction. Version 1 (read only): byte 1 = entries, per entry internalId[8] key[24] quantity out.
constexpr size_t VM_REC_SIZE_V2 = (LS_INTERNAL_ID_LEN + 1) + VP_KEY_LEN + 1 + 1 + 2 + 2 + 1;
constexpr size_t VM_REC_SIZE = VM_REC_SIZE_V2 + 8;   // version 3: + corrF, corrO (float, little endian)
constexpr size_t VM_REC_SIZE_V1 = (LS_INTERNAL_ID_LEN + 1) + VP_KEY_LEN + 2;
constexpr size_t VM_BLOB_MAX = 3 + VM_REC_SIZE * VM_MAX;
size_t vmPack(const ValueMetaTable& t, uint8_t* out, size_t len);   // 0 = buffer too small
// A version 1 blob (the old flag becomes the four legacy bits) or a version 2 blob; false = not these layouts (t then empty); bad
// entries dropped. *wasV1 (optional) = it was version 1: the caller saves it as v2 and removes the old key.
bool   vmUnpack(ValueMetaTable& t, const uint8_t* in, size_t len, bool* wasV1 = nullptr);
