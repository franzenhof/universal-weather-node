#pragma once
// The recorded values on the device (hist_cfg.h, history.h): the node's HistCfg and DashCfg (PSRAM copies behind one lock) and
// the sampler that hands the history engine one number per recorded value per measurement cycle.
//
// HistCfg / DashCfg are not part of Config (Config is copied whole): NVS blobs "histvals" and "dash" (config.cpp), written by
// saveConfig(), read at boot. Writers: the settings POST / restore (web task) and the boot code; readers take a copy.
#include <stddef.h>
#include <stdint.h>
#include "dash_cfg.h"
#include "hist_cfg.h"

// Copies under the lock (HistCfg ~2 KB, DashCfg ~6 KB: callers keep them off the stack - unique_ptr / bigAlloc).
void histCfgRead(HistCfg& out);
void dashCfgRead(DashCfg& out);
// Replaces the stored list (the caller has checked it with hcCheck() / dashCheck()); histCfgWrite() also applies it to the
// engine (histSync()).
void histCfgWrite(const HistCfg& c);
void dashCfgWrite(const DashCfg& d);
// The stored forms for saveConfig() / the loaders (config.cpp): 0 = nothing / does not fit; unpack false = not this layout.
size_t histCfgPackLocked(uint8_t* out, size_t len);
bool   histCfgUnpackLocked(const uint8_t* in, size_t len);
size_t dashCfgPackLocked(uint8_t* out, size_t len);
bool   dashCfgUnpackLocked(const uint8_t* in, size_t len);

// The budget in bytes of columns: HIST_BUDGET with a running PSRAM, HIST_BUDGET_NO_PSRAM without.
size_t histBudget();

// Resolves the stored refs (takes TablesGuard itself) and gives the engine the specs when they differ from what it has: a value
// whose sensor is gone is left out, a changed quantity / aggregation / band reconfigures its columns. After every change of the
// list or of the sensors / value meta (web task, boot) and at the start of every cycle.
void histSync();

// Once per finished measurement cycle (main loop), instead of the old seriesCycle() + pushHistorySample(): histSync(), reads
// every recorded value (station.<key>: compStationRead(), already the increase for rain; sensor values: vrdRead()), turns a
// counter into its increase since the previous cycle, pushes the cycle into the history.
void histCycle();

// The value of a reference now (station.<key> / @iid.<key>, with a view where hcRefParse() takes one), as the sampler reads it:
// a counter's reading, not its increase. Takes TablesGuard to resolve; false = no value / not resolvable. The records (records.h).
bool histReadNow(const char* ref, float& v);

// The defaults (H8 / H16): the locked station values plus the free defaults whose source is there now, and today's dashboard
// charts for them. Takes TablesGuard itself. For the first start, the reset and *Default mapping*.
void histCfgDefaults(HistCfg& h, DashCfg& d);

// Drops the recorded values (and their curves) of sensors that are not in the table any more (hcPrune / dashPrune; station values
// stay); the settings POST calls it after the sensor changes. Returns the number of recorded values dropped.
int histPrune();
