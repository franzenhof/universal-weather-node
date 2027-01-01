#include "rf_band.h"
#include "time_source.h"
#include "json_payload.h"
#include "time_source.h"
#include "value_read.h"
#include "out_names.h"
#include "globals.h"
#include "units.h"
#include <Arduino.h>
#include <DallasTemperature.h>
#include "board_io.h"
#include "heltec_board.h"
#include "sources.h"
#include "station_table.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "davis_diag.h"
#include "derived_now.h"
#include "sensors.h"
#include "api_info.h"
#include "records.h"
#include "astro.h"
#include "alarms.h"
#include "rf_stats.h"
#include "rf_names.h"
#include "i2c_extra.h"
#include "config.h"
#include <esp_timer.h>
#include <time.h>
#include <memory>
#include <new>

const char* gResetReason = "unknown";

unsigned long gBaseCycleMs = 0;   // base cycle length, set by loop() (0 = not yet known)

// Unit-neutral field names (temp, pressureAbs, ...) — the actual unit used
// depends on gCfg.unitSystem and is always given by a sibling "*Unit" field
// (same pattern as the pre-existing windUnit), so consumers don't need to
// hardcode an assumption about which system is active.
// Derived values (derived_now.h): dew point, feels-like, cloud base, trends,
// rolling and daily rain, sunshine, warnings, firmware update.
static void addDerivedJson(JsonDocument& doc, float windMs, int dirDeg)
{
    DerivedNow d;
    derivedNow(d, windMs, dirDeg);
    bool imperial = gCfg.unitSystem == 1;
    if (d.dewValid)   doc["dewPoint"]  = roundf(temperatureForOutput(d.dewPointC, gCfg) * 10.0f) / 10.0f;
    if (d.vpdValid) {
        doc["vpd"]     = roundf(d.vpdKpa * 100.0f) / 100.0f;
        doc["vpdUnit"] = "kPa";
    }
    if (d.feelsValid) doc["feelsLike"] = roundf(temperatureForOutput(d.feelsLikeC, gCfg) * 10.0f) / 10.0f;
    if (d.cloudValid) {
        doc["cloudBase"]     = (long)lroundf(cloudBaseForOutput(d.cloudBaseM, gCfg));
        doc["cloudBaseUnit"] = cloudBaseUnitLabel(gCfg);
    }
    if (d.absHumValid) {
        doc["absHumidity"]     = roundf(d.absHumGm3 * 10.0f) / 10.0f;
        doc["absHumidityUnit"] = "g/m\xC2\xB3";
    }
    if (d.et0Valid) {   // reference evapotranspiration (FAO-56): in the rain units
        doc["et0Rate"]     = rainRateForOutput(d.et0MmH, gCfg);
        doc["et0RateUnit"] = rainRateUnitLabel(gCfg);
    }
    if (d.et0DayValid) {
        doc["et0Today"] = rainForOutput(d.et0DayMm, gCfg);
        doc["et0Unit"]  = rainUnitLabel(gCfg);
    }
    if (d.windDirText) doc["windDirText"] = d.windDirText;
    if (d.wind10Valid) {   // WMO 10-min values (the ones the weather networks get): mean, highest 3-s gust, vector direction
        const WindStats& w = d.daily.wind10;
        doc["windSpeed10min"] = roundf(windSpeedForOutput(w.meanMs, gCfg) * 10.0f) / 10.0f;
        doc["windGust10min"]  = roundf(windSpeedForOutput(w.gustMs, gCfg) * 10.0f) / 10.0f;
        if (w.dirValid) doc["windDir10min"] = w.dirDeg;
        doc["windUnit"]  = windSpeedUnitLabel(gCfg);
        doc["beaufort"]  = d.beaufort;
    }
    if (d.windRunValid) {
        doc["windRunToday"] = roundf(d.daily.windRunTodayM / (imperial ? 1609.344f : 1000.0f) * 10.0f) / 10.0f;
        doc["windRunUnit"]  = imperial ? "mi" : "km";
    }
    if (d.pressTrendValid) {
        doc["pressureTrend3h"]  = roundf(pressureForOutput(d.pressDelta3hHpa, gCfg) * 100.0f) / 100.0f;   // linear: fine for a difference
        doc["pressureTendency"] = pressureTendencyText(d.tendency);
        doc["weatherTrend"]     = d.weatherTrend;
    }
    if (d.tempTrendValid) doc["tempTrend1h"] = roundf(d.tempDelta1hC * (imperial ? 1.8f : 1.0f) * 10.0f) / 10.0f;
    if (d.rainValid) {
        doc["rain1h"]  = rainForOutput(d.rain1hMm, gCfg);
        doc["rain24h"] = rainForOutput(d.rain24hMm, gCfg);
        if (d.daily.valid) {
            doc["rainToday"] = rainForOutput(d.daily.rainTodayMm, gCfg);
            doc["rainWeek"]  = rainForOutput(d.daily.rainWeekMm, gCfg);    // ISO week, Monday start
            doc["rainMonth"] = rainForOutput(d.daily.rainMonthMm, gCfg);
            doc["rainYear"]  = rainForOutput(d.daily.rainYearMm, gCfg);
        }
        if (d.daily.yesterdayValid) doc["rainYesterday"] = rainForOutput(d.daily.rainYesterdayMm, gCfg);
        auto isoUtc = [](int64_t epoch, char (&iso)[24]) { isoUtcText(iso, sizeof(iso), epoch); };
        char iso[24];
        if (d.daily.lastRainEpoch > 0) { isoUtc(d.daily.lastRainEpoch, iso); doc["lastRain"] = iso; }
        // the current rain event (since the first rain after 6 h without; 0 once 6 h pass without rain)
        doc["rainEvent"] = rainForOutput(d.daily.rainEventValid ? d.daily.rainEventMm : 0.0f, gCfg);
        if (d.daily.rainEventValid) { isoUtc(d.daily.rainEventStartEpoch, iso); doc["rainEventStart"] = iso; }
    }
    if (d.sunValid && d.daily.valid) {
        doc["sunshineTodayMin"] = (long)(d.daily.sunTodaySec / 60.0f);
        if (d.daily.yesterdayValid) doc["sunshineYesterdayMin"] = (long)(d.daily.sunYesterdaySec / 60.0f);
    }
    if (d.warnValid) {
        JsonObject w = doc["warnings"].to<JsonObject>();
        w["frost"]  = (d.warnings & WARN_FROST) != 0;
        w["fog"]    = (d.warnings & WARN_FOG) != 0;
        w["sultry"] = (d.warnings & WARN_SULTRY) != 0;
    }
    char upd[24];
    wxUpdateAvailable(upd, sizeof(upd));
    if (upd[0]) doc["firmwareUpdate"] = upd;
}

// A fixed key of a wireless sensor into its rfSensors[] field (the name from out_names.h, the one table of names), in the node's
// units. Only when the sensor has the key (its value in the pool, value_read.h vrdPeek(): a stale one too); the conversion and
// rounding are the field's own (they differ). Returns whether the sensor has the key.
static bool rfJsonFixed(JsonObject o, const RfSensorReading& r, VrdKey k, bool* fresh = nullptr)
{
    float v;
    bool f;
    if (!vrdPeek(r.id, RF_KEYS[k].key, v, f)) return false;
    if (fresh) *fresh = f;
    const char* n = onName(OB_MQTT, OCL_RADIO, RF_KEYS[k].key);
    if (!n) return true;
    switch (k) {
        case VK_TEMP:  o[n] = temperatureForOutput(v, gCfg); break;
        case VK_HUM:   o[n] = (int)lroundf(v); break;
        case VK_WIND:  o[n] = windSpeedForOutput(v, gCfg); break;
        case VK_GUST:  o[n] = windSpeedForOutput(v, gCfg); break;
        case VK_DIR:   o[n] = (int)lroundf(v); break;
        case VK_RAIN:  o[n] = rainForOutput(v, gCfg); break;   // a ★ sensor: its running total (counter_store.h), else the sensor's own counter
        case VK_UV:    o[n] = v; break;
        case VK_LUX:   o[n] = (long)lroundf(v); break;
        case VK_MOIST: o[n] = (int)lroundf(v); break;
        case VK_LEAF:  o[n] = (int)lroundf(v); break;
        case VK_PM1:   o[n] = roundf(v * 10.0f) / 10.0f; break;
        case VK_PM25:  o[n] = roundf(v * 10.0f) / 10.0f; break;   // ug/m3
        case VK_PM10:  o[n] = roundf(v * 10.0f) / 10.0f; break;
        case VK_CO2:   o[n] = (long)lroundf(v); break;
        case VK_DIST:  o[n] = (long)lroundf(v); break;   // LDS01 laser distance (air gap)
        case VK_STRIKES: o[n] = (int)lroundf(v); break;   // the sensor's 8-bit counter (wraps): diagnostic
        case VK_LIGHTNING_KM: o[n] = (int)lroundf(v); break;   // a distance was seen (0 = none: no value)
        case VK_EC:    o[n] = (long)lroundf(v); break;
        case VK_BATTV: o[n] = roundf((float)lroundf(v * 1000.0f) / 10.0f) / 100.0f; break;   // the voltage the sensor reports (diagnostic), from its mV
        case VK_SUPERCAP: o[n] = roundf(v * 10.0f) / 10.0f; break;   // only stations with one (WS85/WS90, Davis Vue)
        case VK_PRESS: {   // station pressure (not reduced to sea level), in the node's pressure unit
            const float p = pressureForOutput(v, gCfg);
            o[n] = gCfg.unitSystem == 1 ? roundf(p * 100.0f) / 100.0f : roundf(p * 10.0f) / 10.0f;
            break;
        }
        default: break;
    }
    return true;
}

// One wireless sensor (rfSensors[] item, also the MQTT topic <prefix>/rf/<custom ID or rf+radio ID>).
void addRfSensorJson(JsonObject o, int i, const RfSensorReading& r)
{
    const RfLabel l = rfLabelOf(r.id);   // copied under the logical sensor table's lock
    o["id"]        = (const char*)l.radio;            // the radio ID (compatibility; changes with a battery change)
    if (l.mine()) {                      // a logical sensor (lsensors.h)
        o["customId"] = (const char*)l.customId;
        o["internalId"] = (const char*)l.internalId;
    }
    uint32_t eco;
    if (r.proto == RF_PROTO_FINEOFFSET && rfEcowittId(r.id, eco)) {   // as the Ecowitt app / console shows it
        char e[9];   // up to 8 hex digits
        snprintf(e, sizeof(e), "%lX", (unsigned long)eco);
        o["ecowittId"] = e;
    }
    if (l.displayName[0]) o["displayName"] = (const char*)l.displayName;   // user-defined (Settings → wireless sensor table)
    // wireless sensor number 1-32 (ID list order, else reception order); 1-4
    // are the value-source slots. Missing = not in the ID list (not possible
    // while the list filters the reception).
    int slot = rfSlotOfIndex(i);
    if (slot >= 0) o["slot"] = slot + 1;
    o["mine"] = rfStateOf(r.id) == RF_STATE_MINE;   // in the "Mine" list: numbered first, Home Assistant device
    o["type"]      = r.type;
    o["protocol"]  = rfProtoName(r.proto);
    if (r.model)   o["model"]   = r.model;      // Fine Offset: "WS90", "WH31", ...
    if (r.channel) o["channel"] = r.channel;    // WH31
    o["rssi"]      = (int)lroundf(r.rssi);
    o["ageSec"]    = rfAgeSec(r, millis());
    const uint32_t twin = rfItPlusTwin(r.id);   // IT+: another sensor with the same IT+ ID is received too
    if (twin && rfIndexOf(twin) >= 0) { char tw[9]; snprintf(tw, sizeof tw, "%08lX", (unsigned long)twin); o["idTwin"] = tw; }
    o["batteryOk"] = r.batteryOk;
    if (l.mine() && !rfNoRadio(r.proto)) {   // reception watchdog (reception_window.h): packets received / expected, last hour
        const ReceptionVerdict rx = rfReceptionOf(r);
        if (rx.known) o["reception"] = rx.percent;
        else          o["reception"] = nullptr;
        o["receptionPoor"] = rx.poor;
        o["idCollision"] = rx.idCollision;   // two transmitters suspected on this radio ID (reception unknown then)
    }
    // the values: the pool's (value_read.h); the entry adds only receiver state and the decoders' diagnostics
    // values not received for more than their window (the sensor still sends others): the "stale" list below
    static const char* const staleKeys[VK_LUX + 1] = { "temp", "humidity", "pressure", "wind", nullptr, nullptr, "rain", "uv", "light" };   // the names in the API
    bool fresh[VK_LUX + 1] = {}, has[VK_LUX + 1] = {};
    auto fixedF = [&](VrdKey k) { has[k] = rfJsonFixed(o, r, k, &fresh[k]); return has[k]; };
    rfJsonFixed(o, r, VK_BATTV);
    if (r.batteryLevel != 0xFF) o["batteryLevel"] = r.batteryLevel;   // 0..5 bars, only for sensors that send a level
    for (const VrdKey k : { VK_TEMP, VK_HUM, VK_WIND, VK_GUST, VK_DIR, VK_RAIN }) fixedF(k);
    RfSensorStats st;   // ★: the views of the counters, else the RAM statistics (rf_sensors.h)
    rfSensorStats(r, st);
    if (has[VK_RAIN]) {
        const int dec = gCfg.unitSystem == 1 ? 2 : 1;
        const float k = dec == 2 ? 100.0f : 10.0f;
        if (st.hasRainToday) o["rainToday"] = roundf(rainForOutput(st.rainTodayMm, gCfg) * k) / k;
        if (st.hasRain1h) o["rain1h"] = roundf(rainForOutput(st.rain1hMm, gCfg) * k) / k;
    }
    fixedF(VK_UV);
    fixedF(VK_LUX);
    if (rfJsonFixed(o, r, VK_MOIST) && r.moistureAd != 0xFFFF) o["soilMoistureAd"] = r.moistureAd;   // WH51 raw AD (calibration)
    float v;
    bool vf;
    if (vrdPeek(r.id, RF_KEYS[VK_SOLAR].key, v, vf)) o["solarWm2"] = (long)lroundf(v);       // Davis: solar radiation
    rfJsonFixed(o, r, VK_SUPERCAP);
    if (vrdPeek(r.id, RF_KEYS[VK_STRIKES].key, v, vf)) {
        rfJsonFixed(o, r, VK_STRIKES);
        rfJsonFixed(o, r, VK_LIGHTNING_KM);
        if (st.hasStrikesToday) o["lightningToday"] = st.strikesToday;
        if (st.hasStrikes1h) o["lightning1h"] = st.strikes1h;
        if (st.hasLastStrike) {
            char iso[24]; isoUtcText(iso, sizeof(iso), st.lastStrike);
            o["lastLightning"] = iso;
        }
    }
    // Fine Offset per-sensor values (latest packet; no value-source groups)
    fixedF(VK_PRESS);
    rfJsonFixed(o, r, VK_PM25);
    if (rfJsonFixed(o, r, VK_PM10) && r.pm10Estimated) o["pm10Estimated"] = true;
    rfJsonFixed(o, r, VK_PM1);
    if (vrdPeek(r.id, RF_KEYS[VK_PM4].key, v, vf)) o["pm4"] = roundf(v * 10.0f) / 10.0f;
    rfJsonFixed(o, r, VK_CO2);
    if (r.extPower) o["externalPower"] = true;
    if (r.hasLeak) {
        o["leak"] = r.leak;
        o["leakHighSensitivity"] = r.leakHighSensitivity;
        o["leakRaw"] = r.leakRaw;
    }
    rfJsonFixed(o, r, VK_LEAF);
    rfJsonFixed(o, r, VK_EC);
    rfJsonFixed(o, r, VK_DIST);
    if (r.lightningTotalKnown) o["lightningTotal"] = r.lightningTotal;   // strike counter past 255 (rfLightningCountStep()): the HA counter entity
    if (r.hasHeatCount) o["heatCount"] = r.heatCount;   // LDS01 heater-on count (rfHeatCountStep())
    // the stale list, in the order of the API (4.0.x)
    static const VrdKey vk[7] = { VK_TEMP, VK_HUM, VK_WIND, VK_RAIN, VK_UV, VK_LUX, VK_PRESS };
    JsonArray stale;
    for (const VrdKey k : vk)
        if (has[k] && !fresh[k]) {
            if (stale.isNull()) stale = o["stale"].to<JsonArray>();
            stale.add(staleKeys[k]);
        }
}

// astro_store.cpp: weak default (host builds without it) = no location
__attribute__((weak)) bool astroJson(JsonObject) { return false; }
// alarms_run.cpp: weak defaults (host builds without it) = no alarms
__attribute__((weak)) int alarmsActiveCount() { return 0; }
__attribute__((weak)) void alarmsActiveJson(JsonArray) {}
// Today's records (records_store.cpp; this weak default = none, for host builds without it)
__attribute__((weak)) bool recordsToday(Records&) { return false; }

void buildJsonPayload(JsonDocument& doc, const PathValues* pv)
{
    const StationSnap stn = stSnap();
    doc.clear();
    PathValues g;
    if (!pv) {   // REST/status page: the base cycle's values (the station table)
        g = stn.base;
        pv = &g;
    }
    doc["apiVersion"] = API_VERSION;   // api_info.h: additive changes only within one version

    if (srcActive(SV_WIND) && pv->windValid) {   // no valid sample in the window: left out
        doc["windDirDeg"] = pv->windDirDeg;
        doc["windSpeed"]  = windSpeedForOutput(pv->windSpeedMs, gCfg);
        doc["windGust"]   = windSpeedForOutput(pv->windGustMs,  gCfg);
        doc["windUnit"]   = windSpeedUnitLabel(gCfg);
    }
    if (srcActive(SV_RAIN)) {
        doc["rainRate"]        = rainRateForOutput(pv->rainRateMmH, gCfg);
        doc["rainRateUnit"]    = rainRateUnitLabel(gCfg);
        doc["rain"]            = rainForOutput(pv->rainMm, gCfg);
        doc["rainSinceStart"]  = rainForOutput(stn.rainTotalMm, gCfg);
        doc["rainUnit"]        = rainUnitLabel(gCfg);
    }
    if (stn.tempValid) {   // selected source (BME280 or wireless sensor)
        doc["temp"]         = temperatureForOutput(stn.tempC, gCfg);
        doc["tempUnit"]     = temperatureUnitLabel(gCfg);
        if (stn.humValid) doc["humidityPct"] = stn.humidity;
    }
    if (alarmsActiveCount()) alarmsActiveJson(doc["alarms"].to<JsonArray>());   // active alarm rules (alarms.h)
    {   // sun and moon (astro.h): only with latitude / longitude and the clock
        JsonObject a = doc["astro"].to<JsonObject>();
        if (!astroJson(a)) doc.remove("astro");
    }
    {   // today's extremes (records.h) - the complete set: GET /api/records
        // per call (~430 bytes, not on the stack): the loop task and the web task both build payloads
        std::unique_ptr<Records> todayBuf(new (std::nothrow) Records());
        if (todayBuf && recordsToday(*todayBuf)) {
            const Records& today = *todayBuf;
            const RecVal& tn = today.mn[RQ_TEMP][RP_TODAY];
            const RecVal& tx = today.mx[RQ_TEMP][RP_TODAY];
            const RecVal& gx = today.mx[RQ_GUST][RP_TODAY];
            if (tn.t) doc["tempMinToday"] = roundf(temperatureForOutput(tn.v, gCfg) * 10.0f) / 10.0f;
            if (tx.t) doc["tempMaxToday"] = roundf(temperatureForOutput(tx.v, gCfg) * 10.0f) / 10.0f;
            if (gx.t) doc["gustMaxToday"] = roundf(windSpeedForOutput(gx.v, gCfg) * 10.0f) / 10.0f;
        }
    }
    // the station pressure of the selected source; the sea-level pressure of the qnh field (station_derived.h: it may have another input)
    if (stn.pressValid) doc["pressureAbs"] = pressureForOutput(stn.pressAbsHpa, gCfg);
    if (stn.qnhValid)   doc["pressureQnh"] = pressureForOutput(stn.pressSeaHpa, gCfg);
    if (stn.pressValid || stn.qnhValid) doc["pressureUnit"] = pressureUnitLabel(gCfg);
    if (bus1Count > 0) {
        // One entry per scanned slot, null for a slot that's since gone
        // disconnected — not skipped — so index i always means "probe i"
        // to every consumer (wifi_mqtt.cpp's Home Assistant discovery
        // templates hardcode ds18b20[i] per slot; a skipping array would
        // silently shift a later probe's reading into an earlier probe's
        // entity instead of going "unavailable" as intended).
        JsonArray ds18b20 = doc["ds18b20"].to<JsonArray>();
        for (int i = 0; i < bus1Count; i++)
            if (bus1Temps[i] != DEVICE_DISCONNECTED_C)
                ds18b20.add(temperatureForOutput(bus1Temps[i], gCfg));
            else
                ds18b20.add(nullptr);
        doc["ds18b20Unit"] = temperatureUnitLabel(gCfg);
    }
    {   // further I2C sensors (sensors.h I2cExtra): only what is there
        JsonObject x;
        auto obj = [&]() -> JsonObject { if (x.isNull()) x = doc["i2c"].to<JsonObject>(); return x; };
        auto r = [](float v, float k) { return roundf(v * k) / k; };
        if (gI2c.skyOk) {
            obj()["skyTemp"] = r(temperatureForOutput(gI2c.skyC, gCfg), 10.0f);
            obj()["cloudCoverPct"] = lroundf(gI2c.cloudPct);
        }
        if (gI2c.co2Ok) obj()["co2Ppm"] = lroundf(gI2c.co2Ppm);
        if (gI2c.powerOk) {
            obj()["voltageV"] = r(gI2c.busV, 100.0f);
            obj()["currentA"] = r(gI2c.currentA, 1000.0f);
            obj()["powerW"]   = r(gI2c.powerW, 10.0f);
        }
        for (int ch = 0; ch < ADS_CHANNELS; ch++) {
            if (!gI2c.ainOk[ch]) continue;
            AinDef d;
            ainParse(gCfg.ain[ch], d);
            JsonArray a = obj()["analog"].is<JsonArray>() ? obj()["analog"].as<JsonArray>() : obj()["analog"].to<JsonArray>();
            JsonObject e = a.add<JsonObject>();
            e["input"] = ch + 1;
            e["name"]  = (const char*)d.name;
            e["value"] = r(gI2c.ain[ch], 100.0f);
            if (d.unit[0]) e["unit"] = (const char*)d.unit;
            e["volts"] = r(gI2c.ainV[ch], 10000.0f);
        }
        if (!x.isNull() && gI2c.skyOk) x["skyTempUnit"] = temperatureUnitLabel(gCfg);
    }
    if (gCfg.lipoEn) {
        doc["batteryVolt"] = batteryVolt;
    }

    // V4 Full I/O block - each object only while its function is enabled.
    if (ioFull()) {
        if (stn.uvBoard) {
            doc["uvEnabled"] = true;
            doc["uvIndexCalibrated"] = gIo.uvIndexCalibrated;
            if (isfinite(gIo.uvSensorVolts)) {
                doc["uvSensorVolts"] = gIo.uvSensorVolts;
                doc["uvSensorVoltsUnit"] = "V";
            }
            if (gIo.uvIndexCalibrated && isfinite(gIo.uvIndex)) {
                doc["uvIndex"] = gIo.uvIndex;
                doc["uvIndexUnit"] = "index";
            }
        }
        if (ioAuxAinActive()) doc["auxAnalogV"] = gIo.auxAinV;
        if (gCfg.wind2Mode && gIo.wind2Valid) {   // no accepted sample this cycle: left out
            JsonObject w2 = doc["wind2"].to<JsonObject>();
            w2["speed"] = windSpeedForOutput(gIo.wind2SpeedMs, gCfg);
            w2["gust"]  = windSpeedForOutput(gIo.wind2GustMs,  gCfg);
            if (ioWind2DirActive()) w2["dirDeg"] = gIo.wind2DirDeg;
        }
        if (gCfg.auxPulseEn && !gCfg.wind2Mode) {
            doc["auxPulses"]      = gIo.auxPulsesCycle;
            doc["auxPulsesTotal"] = gIo.auxPulsesTotal;
        }
        if (gCfg.heaterMode) {
            JsonObject h = doc["heater"].to<JsonObject>();
            h["mode"]    = gCfg.heaterMode == 2 ? "auto" : "on";
            h["on"]      = gIo.heaterOn;
            h["dutyPct"] = gIo.heaterDuty;
        }
        if (gCfg.fanMode || gCfg.tachoEn) {
            JsonObject f = doc["fan"].to<JsonObject>();
            f["mode"]    = gCfg.fanMode == 2 ? "auto" : (gCfg.fanMode == 1 ? "on" : "off");
            f["on"]      = gIo.fanOn;
            f["dutyPct"] = gIo.fanDuty;
            if (gCfg.tachoEn) {
                f["rpm"]     = (int)lroundf(gIo.fanRpm);
                f["stalled"] = gIo.fanStalled;
            }
        }
        if (gCfg.veDirectEn) {
            JsonObject v = doc["victron"].to<JsonObject>();
            v["valid"] = gIo.veValid;
            if (gIo.veValid) {
                const VeDirectValues& ve = gIo.ve;
                if (!isnan(ve.battV))         v["batteryV"]      = ve.battV;
                if (!isnan(ve.battA))         v["batteryA"]      = ve.battA;
                if (!isnan(ve.pvV))           v["pvV"]           = ve.pvV;
                if (!isnan(ve.pvW))           v["pvW"]           = ve.pvW;
                if (!isnan(ve.yieldTodayKwh)) v["yieldTodayKWh"] = ve.yieldTodayKwh;
                if (!isnan(ve.socPct))        v["socPct"]        = ve.socPct;
                if (!isnan(ve.loadA))         v["loadA"]         = ve.loadA;
                if (ve.chargeState >= 0)      v["chargeState"]   = ve.chargeState;
                if (ve.error >= 0)            v["error"]         = ve.error;
            }
        }
    }

    if (stn.uvFromRadio()) {
        doc["uvIndex"]     = stn.uvIndex;
        doc["uvIndexUnit"] = "index";
    }
    if (stn.lightValid) {
        doc["lightLux"] = stn.lightLux;
        if (srcLightLuxFromSolar()) doc["lightLuxFrom"] = "solar";   // W/m2 x "lx per W/m2" (a Davis ISS)
    }
    {
        float wm2;
        bool fromLux;
        if (srcLightSolar(wm2, &fromLux)) {   // station.solar: measured, or lux / "lx per W/m2"
            if (fromLux && stn.lightValid) wm2 = stn.lightLux / (gCfg.sunLuxFactor10 / 10.0f);   // from the lightLux of this document
            doc["solarWm2"] = (long)lroundf(wm2);
            if (fromLux) doc["solarWm2From"] = "lux";
        }
    }
    if (rfTableOn()) {
        JsonObject src = doc["sources"].to<JsonObject>();
        char d[24];
        for (int g = 0; g < SV_WIRE_COUNT; g++) { srcDescribe((StationValue)g, d, sizeof(d)); src[svWireKey((StationValue)g)] = d; }
        srcDescribeHum(d, sizeof(d)); src["hum"] = d;   // the humidity source (tempHum = the temperature)
        doc["radioBatteryLow"] = stn.rfBatteryLow;   // always (also false): a consumer that keeps the last value (Loxone) must see it clear
    }

    addDerivedJson(doc, pv->windSpeedMs, pv->windDirDeg);

    JsonObject status       = doc["status"].to<JsonObject>();
    status["bme280Present"] = boardThPresent || boardPressPresent;   // any board air sensor (old name kept)
    status["bus1Present"]   = bus1Count > 0;
    status["sendFailCount"] = sendFailCount;
    status["pcbRev"]        = boardPcbAllowed() ? gCfg.pcbVersion : 0;   // 0 = no PCB (wireless station)
    status["board"]         = "V4";
    if (gBoard.fem != FEM_NONE) status["boardFem"] = femName(gBoard.fem);
    status["uvEnabled"]     = ioFull() && ioUvActive();
    status["uvIndexCalibrated"] = ioFull() && ioUvActive() && gIo.uvIndexCalibrated;
    if (gIo.battLockout) status["batteryLowLockout"] = true;

    // Time left until the current measurement cycle completes and the next
    // transmit/publish happens (clamped to 0 — a cycle boundary can be
    // crossed between millis() here and the next loop() iteration).
    unsigned long sendTargetMs = gBaseCycleMs ? gBaseCycleMs : (unsigned long)gCfg.uplinkIntervalSec * 1000UL;
    unsigned long elapsedMs    = millis() - lastSendMs;
    doc["nextCycleInSec"] = (elapsedMs < sendTargetMs) ? (sendTargetMs - elapsedMs) / 1000 : 0;

    // ESP32-S3 die temperature (typically 10-20 K above ambient) - for
    // spotting an overheating enclosure, not an air temperature.
    doc["cpuTemp"]     = temperatureForOutput(cpuTemperature, gCfg);
    doc["cpuTempUnit"] = temperatureUnitLabel(gCfg);
    doc["resetReason"] = gResetReason;

    // Wireless sensors (rf_sensors.cpp): latest values per sensor, units as configured.
    if (rfTableOn()) {
        JsonArray rf = doc["rfSensors"].to<JsonArray>();
        rfForEach([&](int i, const RfSensorReading& r) { addRfSensorJson(rf.add<JsonObject>(), i, r); });
    }

    // Davis (exclusive) receiver diagnostics (davis_rx.cpp)
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {
        const DavisDiag& d = gDavisDiag;
        JsonObject dv = doc["davis"].to<JsonObject>();
        static const char* const states[4] = { "acquire", "track", "lost", "raw" };
        dv["running"]      = d.running;
        dv["state"]        = states[d.state & 3];
        if (d.txId) dv["txId"] = d.txId;
        dv["model"]        = gCfg.davisModel ? "vue" : "vp2";
        dv["channelTable"] = rfBandAu(gCfg.rfBand) ? "au" : rfBandUs(gCfg.rfBand) ? "us" : gCfg.davisTable ? "classic" : "measured";   // the band's table (rf_band.h)
        dv["channel"]      = d.channel;
        if (d.freqMHz > 0.0f) dv["freqMHz"] = (double)lround((double)d.freqMHz * 10000.0) / 10000.0;
        if (d.periodMs > 0.0f) dv["periodMs"] = roundf(d.periodMs * 100.0f) / 100.0f;
        dv["offsetKhz"]        = roundf(d.offsetHz / 100.0f) / 10.0f;
        dv["offsetLearnedKhz"] = roundf(d.learnedOffsetHz / 100.0f) / 10.0f;
        float sync = davisSyncPct(d);
        if (sync >= 0.0f) dv["syncPct"] = roundf(sync * 10.0f) / 10.0f;
        dv["packets"]      = d.packets;
        dv["crcErrors"]    = d.crcErrors;
        dv["otherPackets"] = d.otherPackets;
        dv["misses"]       = d.misses;
        dv["resyncs"]      = d.resyncs;
        if (d.havePacket) {
            dv["lastPacketAgeSec"] = (millis() - d.lastPacketMs) / 1000;
            dv["lastRssi"]         = (int)lroundf(d.lastRssi);
        }
        if (d.haveTiming)  dv["lastTimingErrMs"] = roundf(d.lastTimingErrUs / 100.0f) / 10.0f;
        if (d.hasRainRate) dv["rainRate"]  = rainRateForOutput(d.rainRateMmH, gCfg);
        if (d.hasGust)     dv["gust10Min"] = windSpeedForOutput(d.gust10MinMs, gCfg);
        if (d.txCount > 1) {   // several transmitters: each one (the first = the fields above)
            JsonArray txs = dv["transmitters"].to<JsonArray>();
            for (int i = 0; i < d.txCount && i < DAVIS_DIAG_MAX_TX; i++) {
                const DavisTxDiag& x = d.tx[i];
                JsonObject o = txs.add<JsonObject>();
                o["txId"]    = x.id;
                o["state"]   = states[x.state & 3];
                o["packets"] = x.packets;
                o["misses"]  = x.misses;
                o["resyncs"] = x.resyncs;
                const float sp = davisSyncPct(x);
                if (sp >= 0.0f) o["syncPct"] = roundf(sp * 10.0f) / 10.0f;
                o["offsetLearnedKhz"] = roundf(x.learnedOffsetHz / 100.0f) / 10.0f;
                if (x.havePacket) {
                    o["lastPacketAgeSec"] = (millis() - x.lastPacketMs) / 1000;
                    o["lastRssi"]         = (int)lroundf(x.lastRssi);
                }
                if (x.hasRainRate) o["rainRate"]  = rainRateForOutput(x.rainRateMmH, gCfg);
                if (x.hasGust)     o["gust10Min"] = windSpeedForOutput(x.gust10MinMs, gCfg);
            }
        }
        dv["sniffer"]    = gCfg.davisSniffer != 0;
        dv["rawCapture"] = gCfg.davisRaw != 0;
        if (d.radioError) dv["radioError"] = d.radioError;
        JsonArray msgs = dv["messages"].to<JsonArray>();
        for (int t = 0; t < 16; t++) {
            const DavisTypeDiag& m = d.types[t];
            if (!m.count) continue;
            JsonObject o = msgs.add<JsonObject>();
            o["type"]   = t;
            o["name"]   = davisDiagTypeName((uint8_t)t);
            o["count"]  = m.count;
            o["ageSec"] = (millis() - m.lastMs) / 1000;
            char hex[13];
            for (int i = 0; i < 6; i++) snprintf(hex + 2 * i, 3, "%02X", m.bytes[i]);
            o["bytes"]  = hex;
            o["text"]   = m.text;
        }
    }

    if (gCfg.debugMode) {
        doc["cycle"]       = loopCount;
        doc["freeHeapKiB"] = (float)ESP.getFreeHeap() / 1024.0f;
        // esp_timer (64 bit) rather than millis(), which wraps after 49.7 days.
        doc["uptimeH"]     = (float)(esp_timer_get_time() / 1000000LL) / 3600.0f;
    }
}
