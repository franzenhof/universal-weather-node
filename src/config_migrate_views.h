#pragma once
// The station's stateful rows became views (docs/design/inputs-values-outputs.md, step 4e V9 / V10 / V20): `station.rain_day` is
// `station.rain.today`, `station.wind_10m` is `station.wind.avg10m`, ... The old spellings (CompStationValue::legacy) are read by
// the loaders only: every stored text that names a station row is rewritten IN MEMORY at start (configMigrateViews(), config.cpp);
// the stores keep the old bytes until the first save (a rollback to the previous build finds what it wrote). The wire names (Home
// Assistant, JSON, InfluxDB, LoRaWAN) do not change.
//
// The one ambiguous name is `station.rain`: it was the measurement cycle's increase, it is the reading (the running total) now.
// The marker `vwnm` (NVS "config") says which meaning the stored texts have: absent / 0 = the old one (rewritten to
// `station.rain.delta`), 1 = the new one (the first save wrote it, together with every text in the new spelling).
// Pure code, host-tested (test/firmware_configmigrate_views.cpp).
#include <stddef.h>
#include <stdint.h>
#include <ArduinoJson.h>
#include "computed.h"

// The marker: true = a bare `station.rain` in a stored text is the reading. RAM copy of the NVS key; the loader sets it.
bool cmViewsCommitted();
void cmViewsSetCommitted(bool v);

// Which kind of store a text comes from: names of values (formulas, templates, alarms, output fields, virtual sensors, value
// metadata) or the recorded values / dashboard curves (the history column `station.rain` holds the cycle's increases either way,
// and `station.rain_total` has no column of its own now).
enum CmViewCtx : uint8_t { CMV_VALUE = 0, CMV_HISTORY };

// The current key of an old station key ("rain_day" -> "rain.today"); nullptr = not an old key (or the same). `total`: a bare
// "rain" is the reading (not rewritten).
const char* cmViewKey(const char* oldKey, bool total, CmViewCtx ctx);

// "station.<old key>" -> "station.<current key>" in place (a reference, also `{station.x}` without braces); anything else is left.
// Returns 1 when changed; a result that does not fit cap leaves the text.
int cmViewRef(char* ref, size_t cap, bool total, CmViewCtx ctx);
// A formula: every name `station.<old key>` of the formula is rewritten (numbers, functions, other names stay). Returns the count.
int cmViewFormula(char* text, size_t cap, bool total);
// A placeholder template: the names of `{station.<old key>}` / `{station.<old key>:suffix}`. Returns the count.
int cmViewTemplate(char* text, size_t cap, bool total);

// The old spelling of a typed `station.<old key>` for the "write ... instead" hint; false = not an old spelling.
bool cmViewHint(const char* name, char* use, size_t len);

// The history column names (history.cpp): until the first save wrote the new spelling a stored tier blob carries the old one
// (`station.rain_rate`), so the previous build still imports it; an import takes both. out is HIST_REF_LEN long.
void cmViewHistoryRefToDisk(const char* ref, char* out, size_t len);
void cmViewHistoryRefFromDisk(const char* ref, char* out, size_t len);

// A settings backup of before the names of step 4e (version < 5): the station names of its form fields (formulas `cv<i>f`, templates, refs of
// the weather-network fields, alarms and virtual sensors) and of its sections "valueMeta" / "history" / "dashboard" in the current
// spelling; a bare `station.rain` was the cycle's increase there. `doc` is the whole file. Returns the number of names rewritten.
int cmBackupViews(JsonDocument& doc);
