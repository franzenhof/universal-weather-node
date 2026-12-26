#pragma once
// Which views of a value go to the free outputs (docs/design/inputs-values-outputs.md, step 4e V14): one entry per (sensor internal ID,
// value key, view) with the outputs (out_names.h OutBit) the view is selected for. Default of every view: off (the preset has no view
// but the station's named rows, which keep their bits in value_meta.h). Unlike the value metadata an entry exists only while a bit
// is set. Persisted as the NVS blob "vwmeta" (config.cpp), guarded by TablesGuard (tables_lock.h) like the value metadata; a change
// counts in vmGen() so the outputs that announce by selection (Home Assistant) follow.
// Pure code, host-tested (test/firmware_viewmeta.cpp).
#include <stddef.h>
#include <stdint.h>
#include "lsensors.h"
#include "out_names.h"
#include "value_pool.h"
#include "views.h"

constexpr int VWM_MAX = 128;

struct ViewMeta {
    char     internalId[LS_INTERNAL_ID_LEN + 1] = "";
    char     key[VP_KEY_LEN] = "";
    uint8_t  view = VW_NONE;       // ViewId
    uint16_t outMask = 0;          // per OutBit: the view is in the output
};
struct ViewMetaTable {
    ViewMeta e[VWM_MAX];
    int n = 0;                     // entries, packed at the front
};

// The node's table is private to view_meta.cpp (PSRAM, internal RAM as the fallback). Never put a ViewMetaTable (4.6 KB) on a task stack
// of the web or loop task without need: vwmSnapshot() copies into the caller's box.
void vwmSnapshot(ViewMetaTable& out);          // the whole table (NVS save, backup)
void vwmReplace(const ViewMetaTable& t);       // load / restore / reset
int  vwmCount();
bool vwmAt(int i, ViewMeta& out);              // entry i of the table (a copy under the lock); false past the end
bool vwmOutOn(const char* internalId, const char* key, ViewId view, OutBit b);
// Edit under the lock (web task): one bit of one view. Refused (false) = invalid owner / key / view, or the table is full. The view
// must be offered by the kind of the value (views.h viewOffered(), vmKind()) - the caller's check on a table being edited is vwmValid().
bool vwmSetBit(const char* internalId, const char* key, ViewId view, OutBit b, bool on);
// The pure forms on a table the caller owns (host tests, the backup reader, the form handler's snapshot).
bool vwmSetBitIn(ViewMetaTable& t, const char* internalId, const char* key, ViewId view, OutBit b, bool on);
int  vwmFind(const ViewMetaTable& t, const char* internalId, const char* key, ViewId view);   // -1 = none
bool vwmValid(const char* internalId, const char* key, ViewId view);   // names a view of a table sensor's value (not the station: step 4e leftover)
// Drops the bits of `bits` (all views) - "Default mapping" of an output; returns the entries changed.
int  vwmResetOut(ViewMetaTable& t, uint16_t bits);
void vwmResetOutNode(uint16_t bits);
// A value got another key: its entries move along. false = none moved / the new key already has the view.
bool vwmMove(ViewMetaTable& t, const char* internalId, const char* from, const char* to);
void vwmMoveNode(const char* internalId, const char* from, const char* to);
// Drops the entries of sensors that are no longer in the sensor table.
void vwmPrune(ViewMetaTable& t);
void vwmPruneNode();

// NVS blob v1: byte 0 = version, bytes 1-2 = entries (little endian), then per entry internalId[8] key[24] view outMask(2).
constexpr size_t VWM_REC_SIZE = (LS_INTERNAL_ID_LEN + 1) + VP_KEY_LEN + 1 + 2;
constexpr size_t VWM_BLOB_MAX = 3 + VWM_REC_SIZE * VWM_MAX;
size_t vwmPack(const ViewMetaTable& t, uint8_t* out, size_t len);   // 0 = buffer too small
bool   vwmUnpack(ViewMetaTable& t, const uint8_t* in, size_t len);  // false = not this layout (t then empty); bad entries dropped

// The quantity of a view's result from the value's own (views.h result rule): the same, a rate of a depth = precipitation rate, a
// difference of a temperature = a temperature difference (VQ_TEMP_DELTA), of a pressure / speed the same, everything else a plain number.
uint8_t viewResultQuantity(ViewId v, uint8_t quantity);
