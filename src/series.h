#pragma once
// The custom series of 4.0.x (series_def.h) are gone: step 4f turned each into a recorded value (hist_cfg.h) and a dashboard chart
// (dash_cfg.h). What is left is the definitions' store, read once at start from the old "series" key so that
// configMigrateHistory() (config_migrate_history.h) can convert them; it empties the store and removes the key.
#include "series_def.h"

SeriesDef* seriesDefs();               // SERIES_MAX entries (PSRAM block, allocated on first use)
void seriesLock();
void seriesUnlock();
class SeriesGuard {
public:
    SeriesGuard()  { seriesLock(); }
    ~SeriesGuard() { seriesUnlock(); }
    SeriesGuard(const SeriesGuard&) = delete;
    SeriesGuard& operator=(const SeriesGuard&) = delete;
};
// The stored form of all slots / all slots from it, under the lock (config.cpp seriesLoad()).
size_t     seriesPackLocked(char* out, size_t len);
void       seriesUnpackLocked(const char* s);
void       seriesDefsChanged();        // (the 4g migration of computed sensors marks its changes; no consumer any more)
