#pragma once
// One-time migration of the 4.0.x custom series (step 4f): every used series slot becomes a recorded value (hist_cfg.h) and a
// chart of the dashboard (dash_cfg.h); the series' sensor values go to the free outputs (out flag), the {series_<n>}
// placeholders of the texts are rewritten, and the old key -> reference mapping is kept as the "histmig" blob for the history
// tier conversion (history_migrate.h). Pure code, host-tested (test/firmware_configmigrate_history.cpp); config.cpp /
// main.cpp run it once at boot, after the sensor table, the 4g migration and the air chips are known.
#include <stddef.h>
#include <ArduinoJson.h>
#include "air_chips.h"
#include "dash_cfg.h"
#include "hist_cfg.h"
#include "history_migrate.h"
#include "lsensors.h"
#include "series_def.h"
#include "value_meta.h"

// The reference of a series' value: a ★ / network sensor's `@<internal ID>.<key>`, a board value by its entry (a DS18B20 probe,
// the chosen air chip, MLX / SCD41 / INA / ADS). false = the entry is not in the table (chip gone, probe slot missing).
bool cmSeriesRef(const SeriesDef& d, const LogicalSensorTable& t, AirMask chips, char out[HIST_REF_LEN]);

// Converts the used slots of defs into recorded values in h (after the defaults: a ref already there stays, a different
// aggregation is reported) and one chart per series in d (title = the series name, one curve). map[] receives the old key ->
// (ref, cell step, effective aggregation) of every converted slot (*nMap). `fn` resolves the references (kind / quantity,
// hcResolve() on the device). Series that cannot be converted are listed in notes (one line each). Returns the number of notes.
int cmSeries(const SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, AirMask chips, HistCfg& h, DashCfg& d,
             HistMigSeries* map, int& nMap, char* notes, size_t notesLen, HcResolveFn fn);

// The converted values go to the free outputs (they reached MQTT / HA / InfluxDB / /metrics as series): out flag on, the
// quantity kept (a pool series' own, else the value's current one). Returns the number of values changed.
int cmSeriesMeta(const SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, AirMask chips, ValueMetaTable& vm);

// {series_<n>[:fmt]} in a text -> {@<internal ID>_<key>[:fmt]} (the stored placeholder form); a placeholder whose key contains
// an underscore (not expressible) or of a slot that was not converted stays and is counted in *kept. Returns the number of
// placeholders rewritten; out is always set (cut at len - 1, then *kept is raised too).
int cmSeriesPlaceholders(const SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, AirMask chips, const char* in, char* out,
                         size_t len, int* kept);

// A settings backup of 4.0.x (`se<N>n` / `se<N>v` | `se<N>s` + `se<N>f` / `se<N>k` / `se<N>q` / `se<N>a`) -> the form fields of this
// version: `vh_<iid>_<key>` (+ `va_`, `vb_`) for every recorded value, `vo_` (out) for the converted sensors' values, and the whole
// dashboard `dhn` / `dh<i>t` / `dh<i>c0` / `dh<i>k0` (the default charts plus one per series). The `se*` fields are removed. false = the
// backup has no series fields (nothing changed).
bool cmBackupSeries(JsonObject set, const LogicalSensorTable& t, AirMask chips, HcResolveFn fn);

// The refs of the board entries the 4.0.x tier's fixed fields belong to (battery, UV input, probes 1-3), from the sensor table.
// A field whose entry is missing stays "" (its column is dropped by the conversion). The caller holds TablesGuard on the device.
void histMigRefsFrom(const LogicalSensorTable& t, HistMigRefs& refs);
