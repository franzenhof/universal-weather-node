#include "i18n_lang.h"
#include "time_source.h"
#include "rf_band.h"
#include "time_source.h"
#include "api_info.h"
#include "lsensors.h"
#include "out_status.h"
#include "psram.h"
#if __has_include(<esp_heap_caps.h>)
#include <esp_heap_caps.h>
#endif
#if __has_include(<nvs.h>) && defined(ESP_PLATFORM)
#include <nvs.h>
#endif

// alarms_run.cpp / custom_upload.cpp (weak defaults: host builds without them)
__attribute__((weak)) void alarmChannelsConfigured(bool* ch) { for (int k = 0; k < 4; k++) ch[k] = false; }
__attribute__((weak)) void customUploadsConfigured(bool* cu) { cu[0] = cu[1] = false; }
#include "wifi_ap.h"
// wifi_ap.cpp (weak default: host builds without it)
__attribute__((weak)) void apStatus(ApStatus& out) { out = ApStatus(); }
#include "https_cert.h"
// https_esp.cpp (weak default: host builds without it)
__attribute__((weak)) void httpsStatus(HttpsStatus& out) { out = HttpsStatus(); }
#include "gnss.h"
// gnss.cpp (weak defaults: host builds without it)
__attribute__((weak)) void gnssStatus(GnssStatus& out) { out = GnssStatus(); }
__attribute__((weak)) bool gnssActive() { return false; }
#include "sensors.h"
#include "globals.h"
#include "units.h"
#include "board_io.h"
#include "heltec_board.h"
#include "uwn_link_run.h"
#include "rf_schedule.h"
#include "sources.h"
#include "station_table.h"
#include "net_sensor.h"
#include "value_pool.h"
#include "value_meta.h"
#include "board_table.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "vsensor.h"
#include "vs_store.h"
#include "reset_history.h"
#include "history.h"
#include "hist_cfg.h"
#include "time_sync.h"
#include "wx_upload.h"
#include "wx_targets.h"
#include "wind_window.h"
#include "influx_queue.h"
// wx_upload.cpp (weak default: host builds without it)
__attribute__((weak)) void influxBacklogStatus(InfluxBacklogStatus& out) { out = InfluxBacklogStatus(); }
#include "weewx_out.h"
// weewx_out.cpp (weak default: host builds without it - the output is off)
__attribute__((weak)) void weewxStatus(WeewxStatus& out) { out = WeewxStatus(); }
#include <Arduino.h>
#include <esp_timer.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#if defined(__has_include)
#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

void hostnameFromName(const char* name, char* out, size_t len)
{
    if (!len) return;
    size_t n = 0;
    bool dash = false;
    for (const char* p = name; *p && n + 1 < len && n < HOSTNAME_MAX_LEN; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (dash && n > 0) {
                // a '-' only with room for the character after it: never trailing
                if (n + 2 >= len || n + 2 > HOSTNAME_MAX_LEN) break;
                out[n++] = '-';
            }
            out[n++] = c;
            dash = false;
        } else {
            dash = true;   // collapsed; never leading or trailing
        }
    }
    out[n] = '\0';
}

void deviceHostname(char* out, size_t len)
{
    hostnameFromName(gCfg.deviceName, out, len);
    if (len && out[0] == '\0') {
        // Same MAC byte order as mqttClientId() (wifi_mqtt.cpp): the last
        // three bytes of the printed MAC.
        uint64_t mac = ESP.getEfuseMac();
        snprintf(out, len, "weathernode-%02x%02x%02x", (unsigned)((mac >> 24) & 0xFF),
                 (unsigned)((mac >> 32) & 0xFF), (unsigned)((mac >> 40) & 0xFF));
    }
}

void deviceMac(char* out, size_t len)
{
    const uint64_t m = ESP.getEfuseMac();   // byte 0 (printed first) in the lowest bits, as deviceHostname()
    snprintf(out, len, "%02X:%02X:%02X:%02X:%02X:%02X", (unsigned)(m & 0xFF), (unsigned)((m >> 8) & 0xFF), (unsigned)((m >> 16) & 0xFF),
             (unsigned)((m >> 24) & 0xFF), (unsigned)((m >> 32) & 0xFF), (unsigned)((m >> 40) & 0xFF));
}

// Internal RAM: 0 free, 1 minimum free since start, 2 largest free block;
// PSRAM (0 without): 3 total, 4 free, 5 largest block. Weak: host tests
__attribute__((weak)) size_t hostOrDeviceFreeHeap(int what)
{
#if __has_include(<esp_heap_caps.h>) && defined(ESP_PLATFORM)
    switch (what) {
        case 0:  return internalFree();   // internal RAM: PSRAM separately (psram.h)
        case 1:  return internalMinFree();
        case 3:  return psramTotal();
        case 4:  return psramFree();
        case 5:  return psramLargest();
        default: return internalLargest();
    }
#else
    return what == 0 ? 150000 : what == 1 ? 120000 : what >= 3 ? 0 : 90000;
#endif
}

// Settings partition "cfgdata" (NVS): bytes used / free (32-byte entries); weak: host tests
__attribute__((weak)) size_t hostOrDeviceSettingsStore(bool freePart)
{
#if __has_include(<nvs.h>) && defined(ESP_PLATFORM)
    nvs_stats_t st;
    if (nvs_get_stats("cfgdata", &st) != ESP_OK) return 0;
    return (freePart ? st.free_entries : st.used_entries) * 32;
#else
    return freePart ? 45000 : 14000;
#endif
}

// Task stack never used so far (bytes, FreeRTOS high-water mark), -1 = no
// such task; weak: host tests. Tasks: loopTask (24 KB), the web server's "httpd" (12 KB, every page and API handler) and
// "httpdTls" (12 KB, the HTTPS server's own httpd task; TLS on top), wxUpload (12 KB) - a value near 0 is the warning before
// a stack overflow.
#if defined(ESP_PLATFORM)
int webServerStackFree(bool tls);   // web_api.cpp
#endif
__attribute__((weak)) int hostOrDeviceStackFree(const char* task)
{
#if defined(ESP_PLATFORM)
    if (!strcmp(task, "httpd") || !strcmp(task, "httpdTls")) return webServerStackFree(task[5] == 'T');   // both tasks are named "httpd"
    TaskHandle_t h = xTaskGetHandle(task);
    return h ? (int)uxTaskGetStackHighWaterMark(h) : -1;
#else
    return !strcmp(task, "loopTask") ? 15000 : !strcmp(task, "httpd") ? 2800 : 6500;
#endif
}

// A core dump of the last crash is in flash (admin download); weak: host tests
__attribute__((weak)) bool hostOrDeviceCoreDumpStored()
{
#if defined(ESP_PLATFORM)
    size_t a, n;
    return resetHistoryCoreDump(a, n);
#else
    return true;
#endif
}

namespace {
void putUtc(JsonObject o, const char* key, uint32_t epoch)
{
    char iso[24];
    isoUtcText(iso, sizeof(iso), epoch);
    o[key] = (const char*)iso;   // const char*: copied (a char array would be kept by pointer)
}

struct Hex {   // "0x4200abcd"
    char s[12];
    explicit Hex(uint32_t x) { snprintf(s, sizeof(s), "0x%08lx", (unsigned long)x); }
    const char* str() const { return s; }   // const char*: ArduinoJson copies it
};

// Reset history and the last crash (reset_history.h)
void putResets(JsonObject sys)
{
    const ResetHistory& h = resetHistory();
    sys["starts"] = h.starts;
    JsonArray a = sys["resets"].to<JsonArray>();
    for (int i = 0; i < h.count && i < RESET_HISTORY_LEN; i++) {
        const ResetRecord& r = h.rec[i];
        JsonObject e = a.add<JsonObject>();
        e["cause"] = resetCauseKey(r.cause);
        if (r.flags & RR_UPTIME_KNOWN) e["uptimeSec"] = r.uptimeSec;
        if (r.flags & RR_TIME_KNOWN) putUtc(e, "time", r.epoch);
        if (r.detail[0]) e["detail"] = (const char*)r.detail;
        if (r.flags & RR_CRASH) e["crash"] = true;
    }
    const CrashSummary& c = h.lastCrash;
    if (!c.valid) return;
    JsonObject k = sys["lastCrash"].to<JsonObject>();
    if (c.epoch) putUtc(k, "time", c.epoch);
    k["task"] = (const char*)c.task;
    k["pc"] = Hex(c.pc).str();
    JsonArray bt = k["backtrace"].to<JsonArray>();
    for (int i = 0; i < c.depth && i < 8; i++) bt.add(Hex(c.backtrace[i]).str());
    if (c.backtraceCorrupted) k["backtraceCorrupted"] = true;
    if (c.reason[0]) k["reason"] = (const char*)c.reason;
    // an abort / assert / watchdog brings its own text; only a CPU exception has none - then its cause
    if (const char* ex = c.reason[0] ? nullptr : xtensaExceptionName(c.exceptionCause)) {
        k["exception"] = ex;
        k["exceptionAddress"] = Hex(c.exceptionAddress).str();
    }
    k["firmware"] = (const char*)c.firmware;
    k["elfSha"]   = (const char*)c.elfSha;
    k["coreDump"] = hostOrDeviceCoreDumpStored();
}
} // namespace

// The values an owner (network slot / board entry) published in the value pool: key, value (metric), its age, what it
// means (quantity, its metric unit) and whether it goes to the outputs. /api/info networkSensors[] / boardSensors[].
static void addPoolValues(JsonObject o, uint32_t owner, const char* internalId, uint32_t nowMs)
{
    JsonArray vals = o["values"].to<JsonArray>();
    int slots[VP_PER_OWNER];
    const int n = vpOwnerSlots(owner, slots, VP_PER_OWNER);
    for (int k = 0; k < n; k++) {
        VpSample s;
        char key[VP_KEY_LEN];
        if (!vpRead(slots[k], s) || !s.has || !vpKeyOf(slots[k], key)) continue;
        JsonObject e = vals.add<JsonObject>();
        e["key"] = key;
        e["value"] = s.v;
        e["ageSec"] = (nowMs - s.atMs) / 1000;
        const VpQuantityInfo& q = VP_QUANTITIES[internalId[0] ? (int)vmQuantity(internalId, key) : (int)VQ_NUMBER];
        e["quantity"] = q.key;
        if (q.unit[0]) e["unit"] = q.unit;
        e["out"] = internalId[0] && vmOut(internalId, key);
    }
}

void addBoardSensorsJson(JsonDocument& doc)
{
    const uint32_t nowMs = millis();
    JsonArray bs;
    for (int i = 0; i < BT_COUNT; i++) {
        const uint32_t owner = btTableId(i);
        int slots[1];
        if (!vpOwnerSlots(owner, slots, 1)) continue;   // nothing published (absent probe / chip)
        if (bs.isNull()) bs = doc["boardSensors"].to<JsonArray>();
        JsonObject o = bs.add<JsonObject>();
        char idb[12], iid[LS_INTERNAL_ID_LEN + 1] = "", cid[LS_CUSTOM_ID_MAX + 1] = "", name[LS_DISPLAY_NAME_MAX + 1] = "";
        snprintf(idb, sizeof(idb), "%08lX", (unsigned long)owner);
        { LogicalSensor le; if (btGet(i, le)) { strlcpy(iid, le.internalId, sizeof(iid)); strlcpy(cid, le.customId, sizeof(cid)); strlcpy(name, le.displayName, sizeof(name)); } }
        o["id"] = idb;
        o["customId"] = cid;
        if (name[0]) o["name"] = name;
        if (btIsProbe(i)) o["model"] = "DS18B20";
        else if (btIsChip(i)) o["model"] = airChipName((AirChip)btChipOfIndex(i));
        addPoolValues(o, owner, iid, nowMs);
    }
}

// Which outputs of out_status.h are switched on (api_info.h)
void outputsEnabled(bool on[OUT_COUNT])
{
    static_assert(WXT_COUNT == OUT_NOTIFY_FIRST - OUT_WX_FIRST, "one output per weather network");
    const bool wifi = gCfg.wifiEn;
    const bool base[OUT_WX_FIRST] = { (bool)gCfg.loraEn, wifi && gCfg.mqttEn, wifi && gCfg.mqttEn, wifi && gCfg.loxEn };
    for (int i = 0; i < OUT_COUNT; i++) on[i] = i < OUT_WX_FIRST && base[i];
    for (int t = 0; t < WXT_COUNT; t++) on[OUT_WX_FIRST + t] = wifi && wxTargetEnabled(gCfg, t);   // the uploader's enable rule (wx_targets.h)
    bool ch[4] = {}, cu[2] = {};   // alarm channels and custom uploads: configured = on
    alarmChannelsConfigured(ch);
    customUploadsConfigured(cu);
    for (int k = 0; k < 4; k++) on[OUT_NOTIFY_FIRST + k] = wifi && ch[k];
    for (int k = 0; k < 2; k++) on[OUT_CUSTOM_FIRST + k] = wifi && cu[k];
    on[OUT_INFLUX] = wifi && gCfg.influxEn && gCfg.influxUrl[0];
}

void buildInfoJson(JsonDocument& doc, bool withPosition)
{
    const StationSnap stn = stSnap();
    doc.clear();
    doc["apiVersion"] = API_VERSION;

    JsonObject dev = doc["device"].to<JsonObject>();
    dev["name"] = gCfg.deviceName;   // "" = none set
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    dev["hostname"] = host;
    char mac[18];
    deviceMac(mac, sizeof(mac));
    dev["mac"] = mac;
    dev["uptimeSec"] = (unsigned long)(esp_timer_get_time() / 1000000LL);
    // memory (bytes): watch heapMin / heapLargest over days for a leak or fragmentation
    JsonObject sys = doc["system"].to<JsonObject>();
    sys["uptimeSec"]   = (unsigned long)(esp_timer_get_time() / 1000000LL);
    sys["heapFree"]    = (unsigned long)hostOrDeviceFreeHeap(0);
    sys["heapMin"]     = (unsigned long)hostOrDeviceFreeHeap(1);
    sys["heapLargest"] = (unsigned long)hostOrDeviceFreeHeap(2);
    if (const size_t ps = hostOrDeviceFreeHeap(3)) {   // only a board whose PSRAM runs (V4)
        JsonObject p = sys["psram"].to<JsonObject>();
        p["total"]   = (unsigned long)ps;
        p["free"]    = (unsigned long)hostOrDeviceFreeHeap(4);
        p["largest"] = (unsigned long)hostOrDeviceFreeHeap(5);
    }
    WeewxStatus wxo;
    weewxStatus(wxo);
    if (wxo.ring) {   // the WeeWX output's PSRAM ring (weewx_out.h)
        JsonObject r = sys["weewxRing"].to<JsonObject>();
        r["used"]     = wxo.ringUsed;
        r["capacity"] = wxo.ringCap;
        r["records"]  = wxo.records;
        r["days"]     = wxo.plan.ramDays;
        r["daysSet"]  = wxo.plan.ramDaysSet;
    }
    if (wxo.flash) {  // the `files` partition (LittleFS): mounted only while a user needs it - now the WeeWX day files
        JsonObject f = sys["files"].to<JsonObject>();
        f["total"]      = (unsigned long)wxo.store.fsTotal;
        f["used"]       = (unsigned long)wxo.store.fsUsed;
        f["weewxBytes"] = (unsigned long)wxo.store.bytes;
        f["weewxDays"]  = wxo.store.files;
    }
    sys["settingsStoreUsed"] = (unsigned long)hostOrDeviceSettingsStore(false);
    sys["settingsStoreFree"] = (unsigned long)hostOrDeviceSettingsStore(true);
    {   // stack never used per task (bytes)
        JsonObject sf = sys["stackFree"].to<JsonObject>();
        static const char* const tasks[][2] = { { "loop", "loopTask" }, { "web", "httpd" }, { "webTls", "httpdTls" }, { "wxUpload", "wxUpload" } };
        for (const auto& t : tasks) {
            const int v = hostOrDeviceStackFree(t[1]);
            if (v >= 0) sf[t[0]] = v;
        }
    }
    putResets(sys);
    // Language setting of the web interface (a UI may follow it); "auto" = browser
    dev["language"] = uiLangName(gCfg.uiLang);

    // Web UI options (Settings -> System -> Web & access): the dashboard reads them once
    JsonObject ui = doc["ui"].to<JsonObject>();
    ui["flashOnChange"] = gCfg.uiFlashEn;
    ui["showAge"]       = gCfg.uiAgeEn;

    JsonObject fw = doc["firmware"].to<JsonObject>();
    fw["version"] = FIRMWARE_VERSION;
    char upd[24];
    wxUpdateAvailable(upd, sizeof(upd));
    if (upd[0]) fw["updateAvailable"] = upd;

    JsonObject hw = doc["hardware"].to<JsonObject>();
    hw["board"]  = "V4";
    if (gBoard.fem != FEM_NONE) hw["boardFem"] = femName(gBoard.fem);
    hw["pcbRev"] = boardPcbAllowed() ? gCfg.pcbVersion : 0;   // same as status.pcbRev in /api/data
    {   // air sensor pins (heltec_board.h bmePinSelect; old key names) and the chips found
        int sda, scl;
        bool oldWiring;
        sensorsAirBus(sda, scl, oldWiring);
        JsonArray bp = hw["bme280Pins"].to<JsonArray>();
        bp.add(sda);
        bp.add(scl);
        hw["bme280OldPins"] = oldWiring;
        JsonArray as = hw["airSensors"].to<JsonArray>();
        AirMask mask = 0;
        for (int i = 0; i < AIR_CHIP_COUNT; i++) { uint8_t a; if (sensorsAirChip((AirChip)i, a)) mask |= airBit((AirChip)i); }
        for (int i = 0; i < AIR_CHIP_COUNT; i++) {
            uint8_t addr;
            if (!sensorsAirChip((AirChip)i, addr)) continue;
            JsonObject o = as.add<JsonObject>();
            o["chip"] = airChipName((AirChip)i);
            o["address"] = addr;
            JsonArray use = o["use"].to<JsonArray>();
            if (airThChip(mask) == i) { use.add("temperature"); use.add("humidity"); }
            if (airPressChip(mask) == i) use.add("pressure");
            if (airLightChip(mask) == i) use.add("illuminance");
        }
    }
    if (gnssActive()) {   // GNSS module (gnss.h)
        GnssStatus g;
        gnssStatus(g);
        JsonObject gn = hw["gnss"].to<JsonObject>();
        gn["seen"] = g.seen;
        gn["baud"] = g.baud;
        gn["fix"] = g.fix;
        gn["fixQuality"] = g.quality;
        gn["satellites"] = g.sats;
        if (g.hdop > 0) gn["hdop"] = roundf(g.hdop * 10.0f) / 10.0f;
        if (g.posOk && withPosition) {   // the position: admin only (api_info.h)
            gn["lat"] = round(g.lat * 1e5) / 1e5;
            gn["lon"] = round(g.lon * 1e5) / 1e5;
        }
        if (g.altOk) gn["altitudeM"] = roundf(g.altM * 10.0f) / 10.0f;
        gn["pps"] = g.pps;
        if (g.timeUsed) {
            gn["timeAgeSec"] = g.timeAgeSec;
            gn["timePps"] = g.timePps;
        }
        gn["takeTime"] = gCfg.gnssTime != 0;
        gn["takePosition"] = gCfg.gnssLoc != 0;
        gn["takeAltitude"] = gCfg.gnssLoc != 0;
    }

    const bool imperial = gCfg.unitSystem == 1;
    JsonObject u = doc["units"].to<JsonObject>();
    u["system"]    = imperial ? "imperial" : "metric";
    u["temp"]      = temperatureUnitLabel(gCfg);
    u["pressure"]  = pressureUnitLabel(gCfg);
    u["wind"]      = windSpeedUnitLabel(gCfg);
    u["rain"]      = rainUnitLabel(gCfg);
    u["rainRate"]  = rainRateUnitLabel(gCfg);
    u["cloudBase"] = cloudBaseUnitLabel(gCfg);
    u["tempTrend"] = imperial ? "F" : "K";

    JsonObject m = doc["measurement"].to<JsonObject>();
    m["cycleSec"] = gBaseCycleMs ? (unsigned long)(gBaseCycleMs / 1000) : (unsigned long)gCfg.uplinkIntervalSec;
    m["windSampleSec"] = windSampleSecNormalized(gCfg.sampleSec);
    m["mqttWindAggregation"] = gCfg.mqttWindAgg == 1 ? "10min" : "interval";
    if (altitudeKnown(gCfg.altitudeM)) m["altitudeM"] = gCfg.altitudeM;
    else m["altitudeM"] = nullptr;   // none entered: no sea-level pressure (the dashboard says so)
    m["pressureReduction"] = gCfg.pressReduction == 1 ? "qff" : "qnh";   // how pressureQnh is reduced (sources.cpp)
    m["clockSynced"] = timeIsValid();
    m["timeZone"] = gCfg.timeZone;
    {   // time source (time_sync.h)
        TimeSyncStatus ts;
        timeSyncStatus(ts);
        m["clockSource"] = timeSourceName(ts.source);
        if (ts.source != TSRC_NONE) {
            m["clockSourceAgeSec"] = ts.ageSec;
            m["clockSourceFresh"] = ts.fresh;
        }
        if (ts.loraNextSec >= 0) m["loraTimeReqInSec"] = ts.loraNextSec;
    }

    JsonArray ranges = doc["history"]["ranges"].to<JsonArray>();
    for (const HistoryRangeDef& rd : HISTORY_RANGES) {
        int tier;
        uint32_t group;
        historyPlan(rd.sec, rd.sec, -1, tier, group);
        JsonObject r = ranges.add<JsonObject>();
        r["range"] = rd.name;
        r["bucketSec"] = historyTierBucketSec(tier) * group;
        r["maxPoints"] = historyRangeMaxPoints(rd.sec);
        r["res"] = HISTORY_TIER_NAMES[tier];
    }
    JsonArray tiers = doc["history"]["tiers"].to<JsonArray>();
    for (int i = 0; i < HT_COUNT; i++) {
        JsonObject r = tiers.add<JsonObject>();
        r["res"] = HISTORY_TIER_NAMES[i];
        r["bucketSec"] = historyTierBucketSec(i);
        r["capacity"] = historyTierCapacity(i);
    }
    {   // what the recorded values take (Settings -> Values -> History)
        JsonObject b = doc["history"]["budget"].to<JsonObject>();
        b["usedBytes"] = (uint32_t)historyColumnsBytes();
        b["maxBytes"] = (uint32_t)HIST_BUDGET;
        b["columns"] = historyColumnCount();
        b["maxValues"] = HIST_VALUES_MAX;
    }

    // Network sensors (net_sensor.h) and board sensors (board_table.h): the values each one delivered (value_pool.h)
    // with what they mean and whether they go to the outputs (value_meta.h)
    {
        const uint32_t nowMs = millis();
        JsonArray ns;
        for (int i = 0; i < NET_SLOTS; i++) {
            if (!netOn(gCfg.net[i])) continue;
            if (ns.isNull()) ns = doc["networkSensors"].to<JsonArray>();
            const uint32_t owner = netSensorId(i);
            JsonObject o = ns.add<JsonObject>();
            o["slot"] = i + 1;
            char idb[12];
            snprintf(idb, sizeof(idb), "%08lX", (unsigned long)owner);
            o["id"] = idb;
            o["valuesDropped"] = gNetStatus[i].valuesDropped;
            char iid[LS_INTERNAL_ID_LEN + 1] = "";
            { LogicalSensor le; if (lsGetBySourceId(owner, le)) strlcpy(iid, le.internalId, sizeof(iid)); }
            addPoolValues(o, owner, iid, nowMs);
        }
    }
    addBoardSensorsJson(doc);

    {   // UWN-Link (uwn_link.h, docs/uwn-link.md): the far node's send and the home node's receive - never the key
        bool linkRx = false;
        for (int i = 0; i < NET_SLOTS; i++) if (gCfg.net[i].type == NET_LINK) linkRx = true;
        if (gCfg.linkTxEn || linkRx) {
            const uint32_t nowMs = millis();
            JsonObject ul = doc["uwnLink"].to<JsonObject>();
            char idb[12];
            if (gCfg.linkTxEn) {
                const UlTxStatus t = ulTxStatus();
                JsonObject s = ul["send"].to<JsonObject>();
                snprintf(idb, sizeof(idb), "%08lX", (unsigned long)t.linkId);
                s["active"] = t.active;
                s["linkId"] = idb;
                s["spreadingFactor"] = gCfg.linkTxSf;
                s["txPowerDbm"] = ulPowerOutDbm(gCfg.linkTxDbm);
                s["intervalSec"] = gCfg.linkTxSec;
                s["counter"] = t.counter;
                s["sent"] = t.sent;
                if (t.lastSentMs) s["lastSecAgo"] = (nowMs - t.lastSentMs) / 1000;
                s["airtimeLastHourMs"] = t.airLastHourMs;
                s["airtimeBudgetMs"] = UL_BAND_BUDGET_MS;
                JsonObject sk = s["skipped"].to<JsonObject>();
                sk["airtime"] = t.skippedBudget;
                sk["radioBusy"] = t.skippedBusy;
                sk["late"] = t.skippedLate;
                s["failed"] = t.failed;
                if (t.lastError) s["lastError"] = t.lastError;
                if (t.usedUp) s["counterUsedUp"] = true;
            }
            if (linkRx) {   // one entry per UWN-Link network sensor slot
              JsonArray rxa = ul["receive"].to<JsonArray>();
              for (int li = 0; li < NET_SLOTS; li++) {
                if (gCfg.net[li].type != NET_LINK) continue;
                const UlRxStatus r = ulRxStatus(li);
                JsonObject s = rxa.add<JsonObject>();
                s["slot"] = li + 1;
                s["spreadingFactor"] = r.sf;
                s["listening"] = r.keyOk && r.radioOk;
                if (r.paired) { snprintf(idb, sizeof(idb), "%08lX", (unsigned long)r.linkId); s["linkId"] = idb; }
                s["learning"] = r.learning && !r.paired;
                s["locked"] = r.locked;
                if (r.locked) { s["intervalSec"] = r.periodMs / 1000; s["windowHalfSec"] = (RF_SCHED_EARLY_MS + r.widenMs) / 1000.0f; }
                if (r.sharePercent >= 0) s["linkSharePercent"] = r.sharePercent;
                s["received"] = r.accepted;
                if (r.accepted) s["counter"] = r.last;
                s["lost"] = r.lost;
                s["senderRestarts"] = r.restarts;
                JsonObject rf = s["refused"].to<JsonObject>();
                rf["wrongKey"] = r.badMic;
                rf["repeats"] = r.replays;
                rf["otherLinkId"] = r.otherId;
                if (r.lastPacketMs) {
                    s["lastSecAgo"] = (nowMs - r.lastPacketMs) / 1000;
                    s["rssi"] = r.rssi;
                    s["snr"] = r.snr;
                }
              }
            }
        }
    }

    // Outputs/integrations: on/off only - never hosts, IDs or keys.
    const bool wifi = gCfg.wifiEn;
    JsonObject out = doc["outputs"].to<JsonObject>();
    out["wifi"]         = wifi;
    out["webApi"]       = wifi && gCfg.webApiEn;
    out["mqtt"]         = wifi && gCfg.mqttEn;
    out["mqttCommands"] = wifi && gCfg.mqttEn && gCfg.mqttCtrlEn;
    out["lorawan"]      = (bool)gCfg.loraEn;
    out["loxone"]       = wifi && gCfg.loxEn;
    out["updateCheck"]  = wifi && gCfg.updateCheckEn;
    out["influxdb"]     = wifi && gCfg.influxEn && gCfg.influxUrl[0];
    out["weewx"]        = wifi && gCfg.weewxEn;
    {   // own access point (wifi_ap.h): mode, running, devices on it
        ApStatus ap;
        apStatus(ap);
        out["accessPoint"]       = apModeName(ap.mode);
        out["accessPointActive"] = ap.active;
        if (ap.active) out["accessPointClients"] = ap.clients;
    }
    {   // HTTPS (https_cert.h): off / on / why it did not start; running: whose certificate
        HttpsStatus hs;
        httpsStatus(hs);
        out["https"] = httpsStateName((HttpsState)hs.state);
        if (hs.state == HTTPS_RUNNING) out["httpsCertificate"] = httpsCertSourceName((HttpsCertSource)hs.source);
    }
    JsonArray wx = out["weatherNetworks"].to<JsonArray>();
    {   // the uploader's enable rule (wx_targets.h)
        static const char* const WX_API_NAMES[WXT_COUNT] = { "awekas", "wunderground", "weathercloud", "wetternetzwerk", "windy",
                                                             "opensensemap", "wow", "cwop", "hwa" };
        for (int t = 0; t < WXT_COUNT; t++) if (wifi && wxTargetEnabled(gCfg, t)) wx.add(WX_API_NAMES[t]);
    }
    // Send status of every enabled output (out_status.h): times as age, short
    // local reason / trimmed server reply, never URLs or keys.
    {
        const OutStatus* os = outSnapshotForWebTask();   // send status per output (out_status.h)
        bool on[OUT_COUNT];
        outputsEnabled(on);
        JsonObject stat = out["status"].to<JsonObject>();
        const uint32_t now = millis();
        for (uint8_t i = 0; i < OUT_COUNT; i++)
            if (on[i]) outStatusJson(stat[outStatusKey(i)].to<JsonObject>(), os[i], now);
        if (wxo.on) {   // WeeWX archive records (weewx_out.h)
            JsonObject w = stat["weewx"].to<JsonObject>();
            w["intervalMin"] = wxo.plan.intervalMin;
            w["clockOk"]     = wxo.clockOk;
            w["records"]     = wxo.records;
            int64_t e;
            if (epochNow(e)) {
                if (wxo.oldestTs && e >= (int64_t)wxo.oldestTs) w["oldestSecAgo"] = (uint32_t)(e - wxo.oldestTs);
                if (wxo.newestTs && e >= (int64_t)wxo.newestTs) w["newestSecAgo"] = (uint32_t)(e - wxo.newestTs);
            }
            w["dropped"]     = wxo.dropped;
            w["lost"]        = wxo.lost;
            w["flash"]       = wxo.flash;
            if (wxo.persist && !wxo.flash) w["flashFailed"] = wxo.flashFailed;
            if (wxo.flash) w["writeErrors"] = wxo.store.writeErrors;
        }
        if (on[OUT_INFLUX]) {   // backfill queue (influx_queue.h)
            InfluxBacklogStatus ib;
            influxBacklogStatus(ib);
            if (ib.active) {
                JsonObject b = stat["influxdb"]["backlog"].to<JsonObject>();
                b["pushes"]          = ib.pushes;
                b["bytes"]           = ib.bytes;
                b["capacity"]        = ib.capacity;
                int64_t e;
                if (ib.oldestEpoch && epochNow(e) && e >= (int64_t)ib.oldestEpoch) b["oldestSecAgo"] = (uint32_t)(e - ib.oldestEpoch);
                b["droppedFull"]     = ib.droppedFull;
                b["droppedRejected"] = ib.droppedRejected;
            }
        }
    }

    // Value groups /api/data currently carries (same conditions as
    // buildJsonPayload()) - a UI builds its tiles from this.
    const bool v2 = ioFull();
    JsonObject a = doc["available"].to<JsonObject>();
    a["temp"]            = stn.tempValid;
    a["humidity"]        = stn.humValid;
    a["pressure"]        = stn.pressValid;
    a["wind"]            = srcActive(SV_WIND);
    a["rain"]            = srcActive(SV_RAIN);
    a["uvIndex"]         = stn.uvFromRadio() || (v2 && stn.uvIndexValid);
    a["light"]           = stn.lightValid;
    a["ds18b20Probes"]   = bus1Count;
    a["battery"]         = (bool)gCfg.lipoEn;
    a["wirelessSensors"] = (bool)gCfg.rfEn;
    a["uvSensorVolts"]   = v2 && stn.uvBoard;
    a["wind2"]           = v2 && gCfg.wind2Mode != 0;
    a["auxAnalog"]       = v2 && ioAuxAinActive();
    a["auxPulses"]       = v2 && gCfg.auxPulseEn && !gCfg.wind2Mode;
    a["heater"]          = v2 && gCfg.heaterMode != 0;
    a["fan"]             = v2 && (gCfg.fanMode || gCfg.tachoEn);
    a["victron"]         = v2 && gCfg.veDirectEn;

    // Wireless sensor states (counts only; the IDs are in /api/data rfSensors)
    JsonObject ws = doc["wireless"].to<JsonObject>();
    ws["bandMHz"]       = rfBandMhz(gCfg.rfBand);   // 868 (EU) or 915 (US: Fine Offset, receive only), rf_band.h
    ws["onlyMine"]      = rfOnlyMineActive();
    ws["mine"]          = lsMineCount();
    {
        RfIdLists l;   // the parsed copy (rf_sensors.h)
        rfListsCopy(l);
        ws["hidden"]    = (int)l.hidden.size();
    }
    ws["hiddenInRange"] = rfHiddenInRange(millis());

    // Virtual sensors (vsensor.h), only while switched on: per configured
    // slot its type, derived ID, value names and counters; band airtime.
    VsSettingsCopy vsCfg = vsSwitchedOn() ? vsSettingsCopy() : VsSettingsCopy();
    if (vsCfg) {
        JsonObject vs = doc["virtualSensors"].to<JsonObject>();
        vs["txPowerDbm"]        = vsCfg->txPowerDbm;
        vs["airtimeLastHourMs"] = (uint32_t)gVsBandLastHourMs;
        vs["airtimeBudgetMs"]   = VS_BAND_BUDGET_MS;
        if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {   // frames go in the gaps after Davis packets (vs_run.h)
            vs["davisGapFrames"] = (uint32_t)gVsDavisGapFrames;
            vs["davisGapMaxMs"]  = (uint32_t)((gVsDavisGapMaxUs + 999) / 1000);
        }
        uint8_t mac[6];
        const uint64_t m = ESP.getEfuseMac();   // byte 0 in the lowest bits, as vsNodeMac()
        for (int i = 0; i < 6; i++) mac[i] = (uint8_t)(m >> (8 * i));
        JsonArray sl = vs["slots"].to<JsonArray>();
        const uint32_t now = millis();
        for (int i = 0; i < VS_SLOTS; i++) {
            const VsSlotCfg& c = vsCfg->slot[i];
            if (c.type == VS_OFF || c.type >= VS_TYPE_COUNT) continue;
            const VsSlotStatus& st = gVsStatus[i];
            JsonObject e = sl.add<JsonObject>();
            e["slot"]    = i + 1;
            e["type"]    = VS_TYPES[c.type].key;
            e["frequencyMHz"] = VS_TYPES[c.type].freqMhz;   // Fine Offset 868.35, IT+ 868.3
            e["enabled"] = (bool)c.enabled;
            char id[12];
            snprintf(id, sizeof(id), "%08lX", (unsigned long)vsSlotTableId(c, i, mac));
            e["id"] = id;
            // a received sensor has the same ID (vs_run.h vsIdReceived(); this file is host-built without vs_run)
            rfForEach([&](int, const RfSensorReading& r) { if (vsIdCollides(c, i, mac, r.id)) { e["idReceived"] = true; return false; } return true; });
            if (c.type == VS_WH31) e["channel"] = c.channel;
            JsonObject f = e["fields"].to<JsonObject>();
            // (const char*): copied - a char array would be kept by pointer (ArduinoJson 7), and vsCfg is freed before serializing
            for (int k = 0; k < VF_COUNT; k++) if (c.src[k][0]) f[vsFieldKey((uint8_t)k)] = (const char*)c.src[k];
            e["sent"] = st.sent;
            if (st.sent) e["lastTxSecAgo"] = (now - st.lastTxMs) / 1000;
            JsonObject k = e["skipped"].to<JsonObject>();
            k["airtime"]      = st.skipBudget;
            k["radioBusy"]    = st.skipBusy;
            k["valueMissing"] = st.skipMissing;
            k["deferredDavis"] = st.deferDavis;
            if (st.lastError) e["lastError"] = st.lastError;
        }
    }

    JsonObject src = doc["sources"].to<JsonObject>();
    char d[24];
    for (int g = 0; g < SV_WIRE_COUNT; g++) { srcDescribe((StationValue)g, d, sizeof(d)); src[svWireKey((StationValue)g)] = d; }
    srcDescribeHum(d, sizeof(d)); src["hum"] = d;   // the humidity source (tempHum = the temperature)
}
