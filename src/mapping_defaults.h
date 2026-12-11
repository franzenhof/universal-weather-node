#pragma once
// The one table of mapping defaults (docs/design/inputs-values-outputs.md, "Out of the box"): used by the first
// start (the Config initialisers must agree - test/firmware_mappingdefaults.cpp), the "Default mapping" buttons of
// the settings page, and as the target of the migration. "Default" means the same everywhere.
#include "config.h"
#include "extra_values.h"
#include "out_fields.h"
#include "sources.h"
#include "value_ref.h"

// Station values: every reference (Config::stationRef) back to Auto.
inline const char* mdStationRef(int sv /* StationValue */) { return sv >= 0 && sv < SV_COUNT ? "auto" : ""; }
void mdApplyStation(Config& c);

// The default reference of an output field (what the target sends today): mdFieldRef(target, id), out_fields.h - the station row
// for a weather field, Auto for an extra one, empty for the indoor and extra humidity fields.
