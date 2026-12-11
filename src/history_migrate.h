#pragma once
// The history tier blob of 4.0.x (version 4: 44-byte samples of fixed fields + the custom series' columns) as a version 5 blob
// (history.h: spine + columns), pure code (host-tested, test/firmware_historymigrate.cpp). Called by storage_migrate.cpp for
// SF_HISTORY_TIER from 4. The fixed fields become the station's recorded values and the board's entries; the series become the
// recorded values the series migration chose (histmig blob). What the node does not record any more is dropped by
// historyImport() (columns are taken by ref, part and aggregation).
#include <stddef.h>
#include <stdint.h>
#include "hist_cfg.h"

// The refs of the board entries the old fixed fields belong to ("" = none: the field is dropped).
struct HistMigRefs {
    char battery[HIST_REF_LEN] = "";    // @<iid>.volt
    char uvinput[HIST_REF_LEN] = "";    // @<iid>.volt
    char ds[3][HIST_REF_LEN] = {};      // @<iid>.temp
};
// A custom series of 4.0.x -> the recorded value it became: key = seriesKey(), encoding step of its int16 cells.
struct HistMigSeries {
    uint32_t key = 0;
    char     ref[HIST_REF_LEN] = "";
    float    step = 0.1f;
    uint8_t  agg = HAGG_MEAN;
};
constexpr int HIST_MIG_SERIES_MAX = 32;

// The v4 blob `in` as a v5 blob in `out`; returns its length, 0 = not a usable v4 blob / out too small.
size_t histMigrateTier(const uint8_t* in, size_t len, const HistMigRefs& refs, const HistMigSeries* ser, int nSer,
                       uint8_t* out, size_t outLen);

// The stored form of the series mapping (NVS blob "histmig"): [version 1][n] + per entry u32 key, u8 refLen, ref, f32 step, u8 agg.
constexpr uint8_t HIST_MIG_BLOB_VERSION = 1;
constexpr size_t  HIST_MIG_BLOB_MAX = 2 + HIST_MIG_SERIES_MAX * (4 + 1 + (HIST_REF_LEN - 1) + 4 + 1);
size_t histMigPack(const HistMigSeries* ser, int n, uint8_t* out, size_t len);   // 0 = does not fit
int    histMigUnpack(const uint8_t* in, size_t len, HistMigSeries* ser, int max);   // count, -1 = not this layout

// What the node knows for the conversion (device: the board entries' refs and the "histmig" blob; written by the boot migration
// that turned the series into recorded values). false = nothing known: only the station's values are converted. Weak default
// (host / no migration): false.
bool histMigrateContext(HistMigRefs& refs, HistMigSeries* ser, int max, int& nSer);
