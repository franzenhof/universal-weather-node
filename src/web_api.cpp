#include <functional>
#include "rf_band.h"
#include "settings_pages.h"
#include "web_api.h"
#include "value_rename.h"
#include "counter_store.h"
#include "config_oldkeys.h"
#include "json_copy.h"
#include <WiFi.h>   // no longer pulled in by WebServer.h (Arduino-ESP32 3.x)
#include "system_restart.h"
#include "globals.h"
#include "params.h"
#include "config_limits.h"
#include "config_merge.h"
#include "board_io.h"
#include "heltec_board.h"
#include "psram.h"
#include "psram_json.h"
#include "sources.h"
#include "station_table.h"
#include "computed.h"
#include "out_fields_run.h"
#include "out_refs_store.h"
#include "lora_payload.h"
#include "payload_fields.h"
#include "json_payload.h"
#include "metrics.h"
#include "history.h"
#include "wifi_mqtt.h"
#define README_MD_DEFINE   // the one definition of README_MD / HELP_PAGE_HTML (readme_md.h, help_page.h)
#include "readme_md.h"
#include "help_page.h"
#include "log_page.h"
#include "chart_page_gz.h"   // the dashboard, gzip (tools/gz_embed.py; source: chart_page.h)
#include "gz_send.h"
#include "web_manifest.h"
#include "web_assets.h"   // icons + service worker (tools/version.py, git-ignored)
#include "tls_gate.h"
#include "rf_autosearch.h"
#include "generated_version.h"
#include "serial_log.h"
#include "units.h"
#include "corr_units.h"
#include "time_sync.h"
#include "wx_upload.h"
#include "wx_targets.h"
#include <esp_timer.h>
#include <esp_app_desc.h>
#include "support_report.h"
#include "lora_transport.h"
#include "wind_window.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "davis_rx.h"
#include "status_led.h"
#include "rf_trace.h"
#include "rf_probe_run.h"
#include "rf_spectrum.h"
#include "rf_iq_run.h"
#include "spectrum_page.h"
#include "ota_upload.h"
#include "fw_update.h"
#include "gh_update.h"
#include "i18n.h"
#include "update_state.h"
#include "setup_wizard.h"
#include <esp_system.h>
#include "records.h"
#include "out_status.h"
#include "calibration.h"
#include "tz_list.h"
#include "astro.h"
#include "rf_stats.h"
#include "rf_names.h"
#include "lsensors.h"
#include "board_table.h"
#include "mapping_defaults.h"
#include "overview_rows.h"
#include "station_ref.h"
#include "value_read.h"
#include "value_ref.h"
#include "rf_minrssi.h"
#include "ph_live.h"
#include "series.h"
#include "hist_sample.h"
#include "view_state.h"
#include "config_migrate_history.h"
#include "history_json.h"
#include "dash_cfg.h"
#include "dash_issue.h"
#include "dash_editor.h"
#include "vals_table.h"
#include "out_tree.h"
#include "views_ui.h"
#include "lw_calc_ui.h"
#include "form_ui.h"
#include "rec_ui.h"
#include "lw_apply.h"
#include "lw_interval.h"
#include "settings_vals.h"
#include "i2c_extra.h"
#include "vsensor.h"
#include "vs_run.h"
#include "uwn_link_run.h"
#include "rf_schedule.h"
#include "rf_plan.h"
#include "vs_store.h"
#include "reset_history.h"
#include "settings_reset.h"
#include "value_pool.h"
#include "value_meta.h"
#include "view_meta.h"
#include "pool_names.h"
#include "net_json.h"   // net_sensor.h + the TTN helpers
#include "history.h"
#include "sensors.h"
#include "net_check.h"
#include <esp_heap_caps.h>
#include "settings_backup.h"
#include "settings_backup_values.h"
#include "config_migrate.h"
#include "config_migrate_views.h"
#include "names.h"
#include "alarms.h"
#include "custom_upload.h"
#include "influx_queue.h"
#include "weewx_out.h"
#include "oled_screens.h"
#include <algorithm>
#include <memory>
#include <vector>
#include "davis_diag.h"
#include "conn_error.h"
#include "derived_now.h"
#include "station_derived.h"
#include "api_info.h"
#include "health.h"
#include "gnss.h"
#include "gnss_logic.h"
#include "device_pages.h"   // /decoder, /calibrate*: page helpers and handlers

#include <Arduino.h>
#include <esp_random.h>
#include <new>
#include "http_server.h"   // esp_http_server with the WebServer API
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include "loxone.h"
#include "syslog_fmt.h"
#include "syslog_run.h"
#include "wifi_ap.h"
#include "https_cert.h"
#include "qr_code.h"
#include "history_backup.h"
#include "history_backup_esp.h"
#include "wx_formats.h"
#include <esp_mac.h>
#include <esp_task_wdt.h>

// The k-th ★ entry (★ order = wireless number k+1; the board block comes first in the table, lsensors.h). 0 <= k < lsMineCount().
static LogicalSensor starEntry(int k) { LogicalSensor e; lsMineEntry(k, e); return e; }   // a copy (the table is private, lsensors.h)
// The computed groups' entries (a few, 56 bytes each).
static std::vector<LogicalSensor> computedEntries()
{
    std::vector<LogicalSensor> v;
    lsForEach(LSK_COMPUTED, [&v](int, const LogicalSensor& e) { v.push_back(e); });
    return v;
}

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

std::atomic<bool> gDisplayWakeRequest{false};   // web_api.h

// A settings save made by the USER (settings POST / restore, wizard): it may store a guard of a 4.0.x key still waiting
// (config_oldkeys.h).
// false = the settings did not reach the flash (saveConfig()): the caller says so, never "saved".
// Every save from the web interface makes the node provisioned: no setup access point by itself any more (first_setup.h, F8)
static bool saveConfigByUser(Config& c)
{
    c.provisioned = 1;
    gCfg.provisioned = 1;   // (c may be the copy for a restart: the running node counts as set up at once)
    const bool ok = saveConfig(c);
    cmOldKeysCommit();
    return ok;
}

namespace {
HttpServer server(80);
}
int webServerStackFree(bool tls) { return server.stackFree(tls); }   // /api/info stackFree (api_info.cpp)
namespace {
bool      serverStarted = false;

// This start's ID for the wizard cookie (setup_wizard.h); esp_random() is a
// true random number once the radio runs, the first call comes from a request.
uint32_t wizardBootId()
{
    static uint32_t id = esp_random();
    return id;
}

// Guards `server` (begin/stop) and `serverStarted` themselves — separate
// from history.cpp's own mutex, which guards different data (the ring
// buffer). webApiTask (core 0, see webApiSetup() below) starts and stops the
// server with the Wi-Fi state. The request handlers run on the server's own task
// (http_server.cpp) and never take this mutex: server.stop() waits for a
// running handler, so a handler waiting here would deadlock it.
SemaphoreHandle_t serverMutex = xSemaphoreCreateMutex();
TaskHandle_t      webApiTaskHandle = nullptr;

// Streams a JsonDocument to the client as chunked transfer-encoding, one
// bounded buffer at a time. Used by handleApiHistory() below instead of
// measureJson()+serializeJson() (which walked the whole document twice —
// once just to precompute Content-Length — doubling ArduinoJson's traversal
// cost on every poll). setContentLength(CONTENT_LENGTH_UNKNOWN) before
// send() switches HttpServer to "Transfer-Encoding: chunked", every
// sendContent() is one chunk, and the terminating zero-length chunk follows
// once the handler returns (http_server.cpp). Same Print-subclass pattern as SerialLog (serial_log.h).
class ChunkedPrint : public Print
{
public:
    explicit ChunkedPrint(HttpServer& srv) : server_(srv) {}

    size_t write(uint8_t b) override { return write(&b, 1); }

    size_t write(const uint8_t* data, size_t len) override
    {
        size_t remaining = len;
        while (remaining) {
            size_t space = sizeof(buf_) - fill_;
            size_t n     = remaining < space ? remaining : space;
            memcpy(buf_ + fill_, data, n);
            fill_ += n;
            data  += n;
            remaining -= n;
            if (fill_ == sizeof(buf_)) flushChunk();
        }
        return len;
    }

    void flush() override { flushChunk(); }

private:
    void flushChunk()
    {
        if (fill_) {
            server_.sendContent(buf_, fill_);
            fill_ = 0;
        }
    }

    HttpServer& server_;
    char       buf_[512];
    size_t     fill_ = 0;
};

// A streamed HTML page (settings, status, ...): chunked transfer encoding
// through ChunkedPrint's 512-byte buffer, so no page needs one large
// contiguous String (the settings page was ~36 KB). The handlers append with
// += like to a String; finish() sends the rest.
// Settings backup (handleSettingsBackup): the settings page is rendered into
// nothing while every form field's name and value is recorded here.
JsonObject gCapture;            // null = normal page output
bool       gCaptureSecrets = false;

class HtmlOut
{
public:
    // Sends the status line and headers right away (not while capturing).
    HtmlOut(HttpServer& srv, int code) : out_(srv), discard_(!gCapture.isNull())
    {
        if (discard_) return;
        srv.sendHeader("Cache-Control", "no-store");
        srv.setContentLength(CONTENT_LENGTH_UNKNOWN);
        srv.send(code, "text/html; charset=utf-8", "");
    }
    HtmlOut& operator+=(const char* s)   { if (s && !discard_) { const size_t n = strlen(s); out_.write((const uint8_t*)s, n); bytes_ += n; } return *this; }
    HtmlOut& operator+=(const String& s) { if (!discard_) { out_.write((const uint8_t*)s.c_str(), s.length()); bytes_ += s.length(); } return *this; }
    HtmlOut& operator+=(const __FlashStringHelper* s) { return *this += reinterpret_cast<const char*>(s); }
    HtmlOut& operator+=(char c)          { if (!discard_) { out_.write((uint8_t)c); bytes_++; } return *this; }
    HtmlOut& operator+=(int v)           { return num("%d", v); }
    HtmlOut& operator+=(unsigned v)      { return num("%u", v); }
    HtmlOut& operator+=(long v)          { return num("%ld", v); }
    HtmlOut& operator+=(unsigned long v) { return num("%lu", v); }
    void finish() { if (!discard_) out_.flush(); }
    size_t bytes() const { return bytes_; }   // written so far (the size log of the settings page)

private:
    template <class V> HtmlOut& num(const char* fmt, V v)
    {
        char b[16];
        int n = snprintf(b, sizeof(b), fmt, v);
        if (!discard_) { out_.write((const uint8_t*)b, n > 0 ? (size_t)n : 0); bytes_ += n > 0 ? (size_t)n : 0; }
        return *this;
    }
    ChunkedPrint out_;
    bool         discard_;
    size_t       bytes_ = 0;
};

// Write-only fields are recorded by fieldSecret() (only when asked for); text
// fields that may carry a key (webhook / custom-upload URLs) likewise.
// Fields of the Alarms tab belong to their own form (form='aform', which also
// encloses them - rendered after the settings form): the main settings form
// stays small enough for the web server's argument parser.
const char* gFieldForm = nullptr;
void formAttr(HtmlOut& html) { if (gFieldForm) { html += "' form='"; html += gFieldForm; } }

void capture(const char* name, const String& value)
{
    if (gCapture.isNull() || (backupIsSecret(name) && !gCaptureSecrets)) return;
    if (!gCaptureSecrets && backupIsNetAddress(name)) {   // a network sensor's address may carry a login or token: not in a backup without secrets
        char clean[256];
        backupStripCredentials(value.c_str(), clean, sizeof(clean));
        gCapture[name] = String(clean);
        return;
    }
    gCapture[name] = value;
}

// Read-only JSON API for third-party UIs (docs/api.md): /api/data,
// /api/history and /api/info may be read from any origin (CORS "*"; no
// credentials, nothing secret in them). /api/settings and /api/log* get no
// CORS headers: they stay same-origin + Digest (see requireAuth()).
void sendPublicApiHeaders()
{
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.sendHeader("Cache-Control", "no-store");
}

// CORS preflight (OPTIONS) for the read-only endpoints. A plain GET needs
// none, but a client adding a header (e.g. Cache-Control) triggers one.
// Allow-Private-Network: Chrome's Private Network Access preflight for a
// page from a public origin reading a node in the LAN.
void handlePublicApiOptions()
{
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
    server.sendHeader("Access-Control-Allow-Headers", "*");
    server.sendHeader("Access-Control-Allow-Private-Network", "true");
    server.sendHeader("Access-Control-Max-Age", "86400");
    server.send(204);
}

// Streams a document built by the API builders (chunked, see ChunkedPrint).
void sendJsonDoc(JsonDocument& doc, const char* what)
{
    sendPublicApiHeaders();
    if (doc.overflowed()) {
        dbgSerial.printf("API %s: JSON allocation failed.\n", what);
        server.send(500, "text/plain", "JSON allocation failed");
        return;
    }
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    ChunkedPrint out(server);
    serializeJson(doc, out);
    out.flush();
}

// GET /api/events: the /api/data JSON pushed as Server-Sent Events (one
// "data:" line per change - a received packet or the end of a measurement
// cycle - at most every SSE_MIN_MS; an "event: ping" after SSE_PING_MS of silence).
// Public like /api/data; at most HttpServer::SSE_MAX subscribers.
constexpr uint32_t SSE_MIN_MS  = 2000;
constexpr uint32_t SSE_PING_MS = 20000;

void sseBuildData(String& out)
{
    static JsonDocument doc(psramJsonAllocator());   // static: runs on the server task like handleApiData()
    buildJsonPayload(doc);
    addBoardSensorsJson(doc);   // the dashboard's board cards (not in the MQTT document)
    serializeJson(doc, out);
}

void handleApiEvents()
{
    if (server.sseAccept()) return;
    server.sendHeader("Retry-After", "10");
    sendPublicApiHeaders();
    server.send(503, "text/plain; charset=utf-8", "too many event subscribers");
}

// ---- WeeWX (plan C9 step 5, weewx_live.h; contract in docs/api.md) ----
// Read-only and public like /api/data. Off: a plain 409, nothing allocated.

// WxSink onto a chunked response (ChunkedPrint's 512-byte buffer) or a String.
class WxChunkSink : public WxSink {
public:
    explicit WxChunkSink(ChunkedPrint& p) : p_(p) {}
    void put(const char* s, size_t n) override { p_.write((const uint8_t*)s, n); }
    using WxSink::put;
private:
    ChunkedPrint& p_;
};
class WxStringSink : public WxSink {
public:
    explicit WxStringSink(String& s) : s_(s) {}
    void put(const char* s, size_t n) override { s_.concat(s, n); }
    using WxSink::put;
private:
    String& s_;
};

bool weewxOffAnswer(const WeewxStatus& st)
{
    if (st.on) return false;
    sendPublicApiHeaders();
    server.send(409, "text/plain; charset=utf-8",
                "The WeeWX output is off. Switch it on under Settings > Outputs > WeeWX (Wi-Fi must be on too).");
    return true;
}

// GET /api/weewx: on / off, interval, units, the fields and the range the node holds.
void handleApiWeewx()
{
    WeewxStatus st;
    weewxStatus(st);
    sendPublicApiHeaders();
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    std::unique_ptr<WxCols> cols(new (std::nothrow) WxCols());
    if (cols) weewxCols(*cols);
    ChunkedPrint out(server);
    WxChunkSink o(out);
    wxInfoJson(st, o, cols.get());
    out.flush();
}

// GET /api/weewx/records?since=<Unix s>&limit=<n>: archive records with dateTime > since,
// oldest first. The page is copied out of the store (encoded, PSRAM) under its lock, then
// written outside it; one record more than asked tells whether more follow.
void handleApiWeewxRecords()
{
    WeewxStatus st;
    weewxStatus(st);
    if (weewxOffAnswer(st)) return;
    uint32_t since;
    uint16_t limit;
    if (const char* err = wxParsePage(server.arg("since").c_str(), server.arg("limit").c_str(), since, limit)) {
        sendPublicApiHeaders();
        server.send(400, "text/plain; charset=utf-8", err);
        return;
    }
    struct Page { uint8_t* buf; size_t cap, used, n; };
    const size_t cap = ((size_t)limit + 1) * WX_REC_MAX;
    std::unique_ptr<uint8_t, BigFree> buf((uint8_t*)bigAlloc(cap));
    if (!buf) {
        sendPublicApiHeaders();
        server.sendHeader("Retry-After", "10");
        server.send(503, "text/plain; charset=utf-8", "Not enough free memory for this page right now - retry later or ask for fewer records (limit=).");
        return;
    }
    Page pg{ buf.get(), cap, 0, 0 };
    weewxReadSince(since, (size_t)limit + 1, [](const WxRecord& r, void* c) {
        Page& p = *static_cast<Page*>(c);
        const size_t n = wxRecEncode(r, p.buf + p.used, p.cap - p.used);
        if (!n) return false;
        p.used += n; p.n++;
        return true;
    }, &pg);
    const bool more = pg.n > limit;
    std::unique_ptr<WxCols> cols(new (std::nothrow) WxCols());   // the free columns' names (without: left out)
    if (cols) weewxCols(*cols);
    sendPublicApiHeaders();
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    ChunkedPrint out(server);
    WxChunkSink o(out);
    wxPageHead(o);
    uint32_t next = since;
    size_t off = 0;
    for (size_t i = 0; i < pg.n && i < limit; i++) {
        WxRecord r;
        const size_t n = wxRecDecode(pg.buf + off, pg.used - off, r);
        if (!n) break;
        off += n;
        wxPageRecord(r, i == 0, o, cols.get());
        next = r.ts;
    }
    wxPageTail(more, next, o);
    out.flush();
}

// GET /api/weewx/live: Server-Sent Events "loop" (each measurement cycle) and "archive" (each
// new record) for one client (the WeeWX driver) on its own slot.
void handleApiWeewxLive()
{
    WeewxStatus st;
    weewxStatus(st);
    if (weewxOffAnswer(st)) return;
    if (server.sseAccept(HttpServer::SSE_CH_WEEWX)) {
        weewxLiveBegin();
        return;
    }
    server.sendHeader("Retry-After", "10");
    sendPublicApiHeaders();
    server.send(503, "text/plain; charset=utf-8", "Another WeeWX client is connected to /api/weewx/live (one at a time).");
}

std::atomic<bool> weewxPushQueued{false};   // one push in the server's queue at a time

void sseBuildWeewx(String& out)
{
    weewxPushQueued = false;
    WxStringSink o(out);
    weewxLiveEvents(o);
}

// webApiTask: queues a push when something changed (or a keep-alive ping)
void ssePoll()
{
    static const HttpServer::SseJob DASH_DATA{ sseBuildData, HttpServer::SSE_CH_DASH, false };
    static const HttpServer::SseJob DASH_PING{ nullptr, HttpServer::SSE_CH_DASH, false };
    static const HttpServer::SseJob WEEWX_EVENTS{ sseBuildWeewx, HttpServer::SSE_CH_WEEWX, true };
    static const HttpServer::SseJob WEEWX_PING{ nullptr, HttpServer::SSE_CH_WEEWX, false };
    const uint32_t now = millis();

    // WeeWX: loop packets / records as they come (the client's own slot); a ping after SSE_PING_MS of silence
    static bool weewxLive = false;
    static uint32_t weewxLastMs = 0;
    const bool live = server.sseClients(HttpServer::SSE_CH_WEEWX) > 0;
    if (live != weewxLive) { weewxLive = live; if (!live) { weewxLiveEnd(); weewxPushQueued = false; } weewxLastMs = now; }
    if (live && !weewxPushQueued.load()) {
        if (weewxLivePending()) {
            weewxPushQueued = true;
            if (server.ssePublish(WEEWX_EVENTS)) weewxLastMs = now; else weewxPushQueued = false;
        } else if (now - weewxLastMs >= SSE_PING_MS && server.ssePublish(WEEWX_PING)) {
            weewxLastMs = now;
        }
    }

    static uint32_t seenRf = 0, seenCycle = 0, lastMs = 0;
    if (server.sseClients() <= 0) { seenRf = gRfStoreCount; seenCycle = gSrcCycleCount; return; }
    if (now - lastMs < SSE_MIN_MS) return;
    const bool changed = gRfStoreCount != seenRf || gSrcCycleCount != seenCycle;
    if (!changed && now - lastMs < SSE_PING_MS) return;
    if (server.ssePublish(changed ? DASH_DATA : DASH_PING)) {
        seenRf = gRfStoreCount; seenCycle = gSrcCycleCount; lastMs = now;
    }
}

void handleApiData()
{
    // static: retains its underlying buffer across requests instead of
    // growing it from scratch and freeing it every call — safe because
    // the server runs one handler at a time on its one task (see ChunkedPrint's comment above); buildJsonPayload()
    // clears the content (not the buffer) at its own top (see buildJsonPayload()).
    static JsonDocument doc(psramJsonAllocator());
    buildJsonPayload(doc);
    addBoardSensorsJson(doc);   // the dashboard's board cards (not in the MQTT document)
    sendJsonDoc(doc, "telemetry");
}

// Records (records.h): extremes of today ... all time. No secrets, no auth.
void handleApiRecords()
{
    static JsonDocument doc(psramJsonAllocator());   // static: see handleApiData()
    static RecStore* r = nullptr;   // ~4 KB in the PSRAM, not on the web task's stack (only the web task serves this)
    if (!r) { void* p = bigAlloc(sizeof(RecStore)); if (!p) { server.send(503, "text/plain", "low memory"); return; } r = new (p) RecStore(); }
    recordsStoreSnapshot(*r);
    struct tm lt;
    const bool clock = localTimeNow(lt);
    if (clock) recRoll(*r, lt);   // no cycle since midnight yet: "today" empty, yesterday shifted
    // the values besides the station's: the shown name and the quantity (unresolvable now: left out)
    auto info = [](const char* ref, RecInfo& out, void*) -> bool {
        HcInfo hi;
        { TablesGuard g; if (!hcResolveText(ref, hi) || !hi.valid) return false; }
        vrToShown(ref, out.name, sizeof out.name);
        const VpQuantityInfo& q = VP_QUANTITIES[hi.quantity < VQ_COUNT ? hi.quantity : VQ_NUMBER];
        out.quantity = q.key; out.unit = q.unit; out.kind = q.kind; out.decimals = q.decimals;
        return true;
    };
    recordsJson(doc, *r, gCfg, clock, info);
    sendJsonDoc(doc, "records");
}

// GET /api/views?v=<name>[,<name>...]: every view of the value's kind (views.h) with its value, the source that answers it
// (cheap / window / history) or why there is none. A name is "<custom ID>.<key>", "@<internal ID>.<key>" or "station.<key>", with or without a view part (the views of the base value are listed); at most 8.
// Public like /api/history. Values in the metric base units (the same quantity as the value; trends are differences).
void handleApiViews()
{
    static JsonDocument doc(psramJsonAllocator());   // static: see handleApiData()
    doc.clear();
    JsonArray arr = doc["values"].to<JsonArray>();
    const String v = server.arg("v");
    for (int i = 0, from = 0, n = 0; i <= (int)v.length() && n < 8; i++) {
        if (i < (int)v.length() && v[i] != ',') continue;
        if (i > from && i - from < 64) {
            char name[64];
            memcpy(name, v.c_str() + from, i - from); name[i - from] = '\0';
            n++;
            uint32_t owner = 0;
            char key[VP_KEY_LEN] = "";
            const bool ok = vwApiResolve(name, owner, key, sizeof key);
            JsonObject o = arr.add<JsonObject>();
            o["ref"] = jcopy(name);   // copied: the String is gone by the time the document is sent
            if (!ok) { o["error"] = "unknown value"; from = i + 1; continue; }
            char iid[LS_INTERNAL_ID_LEN + 1];
            uint8_t kind = 0;
            if (vwKindOf(owner, key, iid, kind)) o["kind"] = VALUE_KIND_KEYS[kind];
            ViewLine lines[VW_COUNT];
            const int c = vwDescribe(owner, key, lines, VW_COUNT);
            JsonArray va = o["views"].to<JsonArray>();
            for (int k = 0; k < c; k++) {
                JsonObject x = va.add<JsonObject>();
                x["view"] = viewName(lines[k].view);
                if (lines[k].ok) {
                    x["value"] = lines[k].v;
                    x["source"] = lines[k].source == VWS_WINDOW ? "window" : lines[k].source == VWS_HISTORY ? "history" : lines[k].source == VWS_COUNTER ? "counter" : "cheap";
                } else {
                    x["reason"] = lines[k].why == VWY_NEEDS_WINDOW ? "needs_window" : lines[k].why == VWY_CLOCK ? "clock"
                                : lines[k].why == VWY_NO_COUNTER_STORE ? "not_available" : "no_value";
                }
            }
        }
        from = i + 1;
    }
    sendJsonDoc(doc, "views");
}

// Heavy pages while an HTTPS request runs with little free memory: "busy, try
// again" instead of risking both (tls_gate.h). Never blocks.
bool webBusyRefused()
{
    if (!webShouldRefuse(tlsRunning(millis()), internalFree())) return false;
    server.sendHeader("Retry-After", "5");
    server.send(503, "text/plain; charset=utf-8", T(T_c_busy_retry));
    return true;
}

// GET /api/health (health.h): UP / DEGRADED = 200, DOWN = 503 - for monitors that look at the status code. Public, cheap:
// the figures the status page shows, no pool or history reads.
void handleApiHealth()
{
    HealthInputs in;
    const uint32_t now = millis();
    in.uptimeSec = (uint32_t)(esp_timer_get_time() / 1000000LL);
    const uint32_t last = srcLastCycleMs();
    in.measureAgeSec = last ? (now - last) / 1000 : in.uptimeSec;
    in.cycleSec = gBaseCycleMs ? (uint32_t)(gBaseCycleMs / 1000) : gCfg.uplinkIntervalSec;
    in.clockValid = timeIsValid();
    in.heapFree = internalFree();
    in.heapLargest = internalLargest();
    in.psramLargest = psramLargest();
    bool on[OUT_COUNT];
    outputsEnabled(on);
    const OutStatus* os = outSnapshotForWebTask();
    for (uint8_t i = 0; i < OUT_COUNT; i++) if (on[i] && healthOutFailing(os[i])) in.outFailing |= 1UL << i;
    rfForEach([&](int, const RfSensorReading& r) {
        if (r.lastMs && !rfSensorFresh(r) && rfStateOf(r.id) == RF_STATE_MINE) in.sensorsStale++;
    });
    const HealthResult res = healthEvaluate(in);
    JsonDocument doc(psramJsonAllocator());   // ~0.5 KB, freed at the end
    healthJson(doc, in, res, FIRMWARE_VERSION);
    String body;
    serializeJson(doc, body);
    sendPublicApiHeaders();
    server.send(res.overall == HS_DOWN ? 503 : 200, "application/json", body);
}

// Device description for third-party UIs (api_info.h). No secrets, no auth.
// Public (CORS *). The GNSS position only for a request that carries a valid
// admin login (a browser logged in to the settings sends it along); a
// request without credentials is never challenged or braked here.
void handleApiInfo()
{
    static JsonDocument doc(psramJsonAllocator());   // static: see handleApiData()
    const bool admin = gCfg.webAdminPass[0] && server.hasCredentials() && server.authenticate("admin", gCfg.webAdminPass);
    buildInfoJson(doc, admin);
    if (gCfg.rfEn && !rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {   // the radio plan (rf_plan.h; not used in Davis mode)
        RpUse uses[RP_SNAPSHOT_MAX];
        int n = 0;
        uint32_t at = 0;
        rpSnapshot(uses, n, at);
        const uint32_t now = (uint32_t)millis();
        JsonObject rp = doc["radioPlan"].to<JsonObject>();
        JsonArray ua = rp["uses"].to<JsonArray>();
        static const char* const names[RP_USER_COUNT] = { "lora", "rx", "vs", "link", "probe", "scan" };
        for (int i = 0; i < n; i++) {
            if ((int32_t)(uses[i].toMs - now) <= 0) continue;
            JsonObject o = ua.add<JsonObject>();
            const int32_t in = (int32_t)(uses[i].fromMs - now);
            o["inMs"] = in > 0 ? in : 0;
            o["user"] = names[uses[i].user];
            if (uses[i].sensorId) o["sensorId"] = uses[i].sensorId;
        }
        JsonObject wa = rp["waits"].to<JsonObject>();
        for (uint8_t user : { (uint8_t)RP_VS, (uint8_t)RP_PROBE }) {
            const RpWaits w = rpWaitsOf(user);
            JsonObject o = wa[names[user]].to<JsonObject>();
            o["total"] = w.waits;
            o["byLora"] = w.by[RP_LORA];
            o["byRx"] = w.by[RP_RX];
            if (user == RP_PROBE) o["byVs"] = w.by[RP_VS];
        }
    }
    sendJsonDoc(doc, "info");
}

// ---- Own access point (wifi_ap.h) ----
// The request came in over the own AP (its address, not the station LAN's).
bool requestOnAp()
{
    uint8_t a[4];
    return apIsActive() && server.localIPv4(a) && !memcmp(a, AP_IP, 4);
}

// Set by serverStart(): HTTPS waits for the station address (a generated
// certificate is made for it) - webApiTask restarts the server once Wi-Fi is up.
bool httpsWaitingForStation = false;
// Set by handleHttpsRegenerate(): webApiTask erases the generated pair and
// restarts the server (which makes a new one) once the answer has gone out.
volatile unsigned long httpsRegenerateAtMs = 0;

// The station address (Wi-Fi client); false = not connected.
bool stationIpv4(uint8_t out[4])
{
    if (!wifiIsConnected()) return false;
    const IPAddress ip = WiFi.localIP();
    for (int i = 0; i < 4; i++) out[i] = ip[i];
    return out[0] || out[1] || out[2] || out[3];
}

// Before every route: an AP client asking for a foreign host (every name
// resolves to the node) or a connectivity-check path gets a redirect to
// the dashboard - phones then show their "sign in to the network" sheet with
// it (docs/airfield.md). The station LAN is never redirected.
bool captivePreRoute()
{
    if (!requestOnAp()) return false;
    apNoteRequest();   // keeps the setup access point open (wifi_ap.h)
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    if (!captiveRedirect(server.header("Host").c_str(), server.uri().c_str(), host)) return false;
    // a set-up node (PRG held 3 s to change the network): straight to the network settings (behind the login form)
    server.sendHeader("Location", String("http://") + AP_IP_TEXT + (gCfg.setupDone && apSetupActive() ? "/api/settings?tab=system" : "/"));
    server.sendHeader("Cache-Control", "no-store");
    server.send(302, "text/html; charset=utf-8", String("<a href='http://") + AP_IP_TEXT + "/'>" + AP_IP_TEXT + "</a>");
    return true;
}

// Port 80 while HTTPS runs (https_cert.h): "redirects browser pages" sends a
// browser opening a page (GET / HEAD accepting text/html) to the same URL on
// https://, "HTTPS only" every request - the API and a firmware upload too
// (answered before the body is read). 307: temporary, so a browser does not
// remember it once HTTPS is switched off again (no HSTS for the same reason).
// The own access point always stays on HTTP; while HTTPS does not run,
// port 80 serves everything.
bool httpsPreRoute()
{
    if (!server.tlsRunning() || server.requestTls() || gCfg.httpPortMode == HTTP_PORT_KEEP) return false;
    const HTTPMethod m = server.method();
    const bool page = httpRequestIsBrowserPage(m == HTTP_GET || m == HTTP_HEAD, server.header("Accept").c_str());
    if (!httpsShouldRedirect(true, gCfg.httpPortMode, false, requestOnAp(), page)) return false;
    char url[HOSTNAME_MAX_LEN + 1100];   // host + a URI of up to CONFIG_HTTPD_MAX_URI_LEN
    if (!httpsRedirectUrl(server.header("Host").c_str(), server.rawUri(), 443, url, sizeof(url))) return false;
    server.sendHeader("Location", url);
    server.sendHeader("Cache-Control", "no-store");
    server.send(307, "text/plain; charset=utf-8", url);
    return true;
}

bool webPreRoute() { return captivePreRoute() || httpsPreRoute(); }

// POST /api/time, ms=<Unix ms>: the browser's time, sent once per dashboard
// load. Taken as the time source "phone" (time_sync.h) when it came over the
// own AP or the node has no fresh time; the time sources still keep a fresh
// better one (NTP, DCF77 ...). Public: the worst a stranger can do is what a
// wrong phone clock does - and only while nothing better is fresh.
void handleApiTime()
{
    const uint64_t rx = uptimeMs64();
    const String v = server.arg("ms");
    char* end = nullptr;
    const long long ms = strtoll(v.c_str(), &end, 10);
    const PhoneTimeVerdict pv = v.length() && end && !*end ? phoneTimeCheck(ms, requestOnAp(), timeBestFresh()) : PT_INVALID;
    const char* result = "invalid";
    if (pv == PT_REFUSED) result = "refused";
    else if (pv == PT_OFFER) {
        switch (timePhoneOffer(ms, rx)) {
            case TimeSources::TS_SET:       result = "set"; break;
            case TimeSources::TS_CONFIRMED: result = "confirmed"; break;
            case TimeSources::TS_BLOCKED:   result = "blocked"; break;
            default:                        result = "invalid"; break;
        }
    }
    TimeSyncStatus ts;
    timeSyncStatus(ts);
    server.send(strcmp(result, "invalid") ? 200 : 400, "application/json",
                String("{\"result\":\"") + result + "\",\"clockSource\":\"" + timeSourceName(ts.source) + "\"}");
}

// Prometheus metrics (metrics.h): the same public data as /api/data in SI base
// units, no login — scraped by Prometheus / VictoriaMetrics / Grafana Alloy /
// Telegraf. CORS like the other read-only endpoints.
void handleMetrics()
{
    const bool up = wifiIsConnected();
    std::string out;
    buildMetrics(out, up ? (int)WiFi.RSSI() : 0, up);
    sendPublicApiHeaders();
    server.send(200, "text/plain; version=0.0.4; charset=utf-8", out.c_str());
}

// ---- Home screen / installed app (docs/web-dashboard.md "Install as an app") ----
void sendStaticBytes(const uint8_t* data, size_t len, const char* type)
{
    server.sendHeader("Cache-Control", "public, max-age=604800");
    server.send_P(200, type, (const char*)data, len);
}
void handleIcon192()       { sendStaticBytes(ICON_192, ICON_192_LEN, "image/png"); }
void handleIcon512()       { sendStaticBytes(ICON_512, ICON_512_LEN, "image/png"); }
void handleIconMaskable()  { sendStaticBytes(ICON_MASKABLE_512, ICON_MASKABLE_512_LEN, "image/png"); }
void handleAppleTouch()    { sendStaticBytes(APPLE_TOUCH_ICON, APPLE_TOUCH_ICON_LEN, "image/png"); }
void handleFavicon()       { sendStaticBytes(FAVICON_32, FAVICON_32_LEN, "image/png"); }   // /favicon.ico too: a PNG (every browser takes it)

// Service worker (web/sw.js): only registered by the dashboard in a secure context
void handleServiceWorker()
{
    server.sendHeader("Cache-Control", "no-cache");
    server.sendHeader("Service-Worker-Allowed", "/");
    server.send_P(200, "application/javascript; charset=utf-8", (const char*)SW_JS, SW_JS_LEN);
}

// Web app manifest (web_manifest.h)
void handleManifest()
{
    JsonDocument doc(psramJsonAllocator());
    buildManifest(doc, gCfg);
    String out;
    serializeJson(doc, out);
    server.sendHeader("Cache-Control", "no-cache");
    server.send(200, "application/manifest+json", out);
}

// Rendered README help page, works fully offline (no CDN dependency) — see
// include/help_page.h.
void handleHelp()
{
    server.send_P(200, "text/html; charset=utf-8", HELP_PAGE_HTML);
}

void handleHelpMd()
{
    sendGzipAsset(server, README_MD_GZ, README_MD_GZ_LEN, README_MD_LEN, "text/plain; charset=utf-8");
}

// ---------------------------------------------------------------------------
// Shared look of the server-rendered pages (/status, /api/settings): same
// CSS custom properties/palette as the dashboard (chart_page.h), so all
// pages read as one UI. The one-line script only applies the theme stored
// by the dashboard's toggle — both pages work unchanged without JS.
// ---------------------------------------------------------------------------
const char PAGE_CSS[] PROGMEM = R"CSS(<style>
:root{--bg:#f4f6f8;--panel:#fff;--border:#dde3e9;--text:#1a2028;--dim:#62707c;--accent:#0f9d94;--link:#0b7f78;--ok:#2e9d57;--warn:#c98a12;--bad:#d0443a;}
@media (prefers-color-scheme: dark){:root:not([data-theme="light"]){--bg:#12161b;--panel:#1a2028;--border:#2a323c;--text:#e7ecf1;--dim:#8996a3;--accent:#3fd0c9;--link:#3fd0c9;--ok:#4cc27a;--warn:#e0a63e;--bad:#ef6a5f;}}
:root[data-theme="dark"]{--bg:#12161b;--panel:#1a2028;--border:#2a323c;--text:#e7ecf1;--dim:#8996a3;--accent:#3fd0c9;--link:#3fd0c9;--ok:#4cc27a;--warn:#e0a63e;--bad:#ef6a5f;}
*{box-sizing:border-box;}
body{font-family:-apple-system,'Segoe UI',Roboto,sans-serif;background:var(--bg);color:var(--text);max-width:1000px;margin:0 auto;padding:0 1rem 2rem;}
@media(min-width:1500px){body{max-width:1340px;}}
.rft.lwslots select{width:20rem;max-width:100%;}
.crow{display:flex;gap:0.4rem;align-items:center;}.crow select{flex:1;min-width:0;}.crow input{width:6.5rem;flex:none;}.crow button{flex:none;width:auto;}
.srcl{display:grid;grid-template-columns:max-content 1fr;gap:0.1rem 0.9rem;font-family:-apple-system,'Segoe UI',Roboto,sans-serif;font-size:0.9rem;}
nav{display:flex;flex-wrap:wrap;gap:1.1rem;padding:0.9rem 0;border-bottom:1px solid var(--border);margin-bottom:1rem;}
a:where(:link,:visited){color:var(--link);}
:root{color-scheme:light dark;}:root[data-theme="light"]{color-scheme:light;}:root[data-theme="dark"]{color-scheme:dark;}
nav a{color:var(--dim);text-decoration:none;font-size:0.9rem;}
nav a:hover,nav a:focus,nav a.on{color:var(--accent);}nav a.on{font-weight:600;}
h3{margin:0 0 0.25rem;}
.sub{color:var(--dim);font-size:0.85rem;margin:0 0 1rem;}
section{background:var(--panel);border:1px solid var(--border);border-radius:10px;padding:0.75rem 0.9rem;margin-bottom:0.9rem;}
h4{margin:0 0 0.5rem;font-size:0.85rem;color:var(--dim);text-transform:uppercase;letter-spacing:0.04em;}
table{width:100%;border-collapse:collapse;}
td{padding:0.4rem 0.25rem;border-top:1px solid var(--border);vertical-align:top;}
tr:first-child td{border-top:0;}
td:first-child{color:var(--dim);width:38%;}
.num{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;}
.dot{display:inline-block;width:0.6rem;height:0.6rem;border-radius:50%;margin-right:0.45rem;}
.ok{background:var(--ok);}.warn{background:var(--warn);}.bad{background:var(--bad);}.off{background:var(--border);}
.dim,small{color:var(--dim);font-size:0.8rem;}
.tag{font-size:0.7rem;border-radius:4px;padding:0.05rem 0.35rem;margin-left:0.4rem;text-transform:none;letter-spacing:0;border:1px solid currentColor;}
.tag.live{color:var(--ok);}.tag.restart{color:var(--warn);}
.banner{border-radius:8px;padding:0.6rem 0.8rem;margin-bottom:0.9rem;border:1px solid;}
.banner.okb{border-color:var(--ok);}.banner.badb{border-color:var(--bad);}
[hidden]{display:none!important;}.wxhide{display:none!important;}@media(min-width:760px){.fmap>label{grid-template-columns:minmax(140px,26%) minmax(0,1fr) 11rem 5.5rem;}.fmap>label>span{grid-column:1;}.fmap>label>select:not(.vview){grid-column:2;}.fmap>label>select.vview{grid-column:3;}.fmap>label>small{grid-column:4;}.fmap>label>small:empty{display:none;}.fmap>label>input{grid-column:2/5;justify-self:start;width:auto;}}
label{display:grid;grid-template-columns:minmax(150px,38%) 1fr;gap:0.6rem;align-items:center;padding:0.35rem 0;border-top:1px solid var(--border);}
section>label:first-of-type,section>h4+label,details.fold>label:first-of-type{border-top:0;}
label small{display:block;}
input,select,textarea{font:inherit;background:var(--bg);color:var(--text);border:1px solid var(--border);border-radius:6px;padding:0.35rem 0.5rem;width:100%;}
input[type=checkbox]{width:1.1rem;height:1.1rem;justify-self:start;accent-color:var(--accent);}
textarea{font-family:ui-monospace,Consolas,monospace;font-size:0.75rem;}
.clear{display:inline-flex;gap:0.3rem;align-items:center;margin-top:0.25rem;font-size:0.8rem;color:var(--dim);border:0;padding:0;}
.ro{font-family:inherit;}
button,a.btn{font:inherit;background:var(--accent);color:#fff;border:0;border-radius:6px;padding:0.4rem 1rem;cursor:pointer;display:inline-block;text-decoration:none;width:auto;line-height:1.3;}
a.btn:hover,button:hover{filter:brightness(1.08);}
#ssave{padding:0.55rem 1.6rem;}
.sbar{position:sticky;bottom:0;z-index:5;display:flex;flex-wrap:wrap;gap:0.6rem;align-items:center;justify-content:flex-end;padding:0.6rem 0;margin-top:0.6rem;background:var(--bg);border-top:1px solid var(--border);}
.sbar .unsaved,.sbar .discard{display:none;}.sbar .unsaved{margin-right:auto;font-weight:600;color:var(--accent);}
.sbar.dirty .unsaved{display:inline;}.sbar.dirty .discard{display:inline-block;background:var(--panel);color:var(--text);border:1px solid var(--border);}
.tabs a.dirty::after{content:' \2022';color:var(--accent);}
.ro button,.ro a.btn{padding:0.25rem 0.8rem;margin:0.1rem 0.3rem 0.1rem 0;}
label.chk{display:flex;gap:0.6rem;align-items:flex-start;border-top:0;}label.chk input{margin-top:0.2rem;flex:none;}
section details{margin:0.45rem 0;}section summary{cursor:pointer;font-weight:600;}
div.note{margin:0.6rem 0;}
details.more{margin:0.15rem 0 0;}details.more>summary{display:list-item;font-weight:400;font-size:inherit;color:var(--accent);}
details.more[open]>summary{margin-bottom:0.2rem;}
details.fold{margin:0;}details.fold>summary{display:list-item;}details.fold>summary>h4{display:inline;}details.fold[open]>summary{margin-bottom:0.4rem;}
.slot,details.card{border:1px solid var(--border);border-radius:8px;padding:0.3rem 0.8rem 0.5rem;margin:0.7rem 0;background:var(--bg);}
details.card{padding:0.4rem 0.8rem;}details.card[open]{padding-bottom:0.5rem;}
.slot>h4{margin:0.3rem 0 0.4rem;}.slot>h4+label,.slot>label:first-child,details.card>summary+label{border-top:0;}
.js .fr{display:none;}.gone{opacity:.55;}.vflash{outline:2px solid #d9a400;outline-offset:2px;}.vc .vcf{display:none;}.vc.on .vcf{display:inline;}.vc.on .vcb{display:none;}.vcf input{width:4.2em;}
.addbtn{display:none;margin:0.2rem 0 0.4rem;}.js .addbtn{display:inline-block;}.js .addbtn.nomore{display:none!important;}
.tabs{display:flex;flex-wrap:wrap;gap:0.4rem;margin:0 0 0.9rem;}
.phl{columns:17rem;column-gap:1.5rem;}.phr{break-inside:avoid;}.phh{margin-top:0.4rem;}.phe{column-span:all;}
.tabs a{color:var(--dim);text-decoration:none;border:1px solid var(--border);border-radius:6px;padding:0.35rem 0.8rem;background:var(--panel);}
.tabs a.on{color:var(--accent);border-color:var(--accent);}
.tabs.sub{margin-top:-0.45rem;}.tabs.sub a{font-size:0.85rem;padding:0.2rem 0.65rem;}
.tab>h3{margin:1.2rem 0 0.3rem;font-size:1rem;color:var(--dim);}
.ovs{margin-left:0.8rem;font-weight:400;color:var(--dim);font-size:0.85rem;}
.dhh{display:flex;flex-wrap:wrap;gap:0.5rem;align-items:center;cursor:pointer;}.dhh .dhbt{margin-left:auto;}.dhchip{font-size:0.85rem;}
.dhbad{color:var(--bad);}.dhb{margin-top:0.5rem;}.dhb>input{margin:0.2rem 0;}.dhc{display:flex;gap:0.3rem;align-items:center;margin:0.25rem 0;}
.dhc select{flex:1;width:auto;}.dhc input[type=color]{width:2.4rem;padding:0;flex:none;}.dhp{margin:0.4rem 0;}
.ov{margin:0.3rem 0 0.8rem;}.ov td:nth-child(2){color:var(--dim);}.ov td:last-child{text-align:right;white-space:nowrap;}
table.rft{display:block;max-width:100%;overflow-x:auto;}
.rft td,.rft th{font-size:0.85rem;padding:0.3rem 0.25rem;text-align:left;border-top:1px solid var(--border);}
.rft td:first-child{width:auto;color:var(--text);}.rft th{color:var(--dim);font-weight:normal;}
.rft select{width:auto;padding:0.15rem 0.3rem;}.sb{padding:0.15rem 0.5rem;font-size:0.8rem;margin:0 0.1rem;}
form.inl{display:inline;}
.tvt,.tvt ul{list-style:none;margin:0;padding:0;}.tvt{padding-left:0.6rem;}.tvt ul{margin-left:0.6rem;}
.tvt li{position:relative;padding-left:1.2rem;}.tvt li::before{content:'';position:absolute;left:0;top:0;bottom:0;border-left:1px solid var(--border);}
.tvt li.tvl::before{bottom:auto;height:0.85rem;}.tvt li::after{content:'';position:absolute;left:0;top:0.85rem;width:1rem;border-top:1px solid var(--border);}
.tvh{display:flex;align-items:center;gap:0.35rem;min-height:1.7rem;}.tvcnt{margin-left:auto;white-space:nowrap;}
.tvt label{display:inline-flex;align-items:center;gap:0.3rem;padding:0;border-top:0;}.tvv>label{min-height:1.7rem;white-space:nowrap;}
.tvx{position:absolute;left:-0.45rem;top:0.4rem;z-index:1;width:0.9rem;height:0.9rem;margin:0;padding:0;border:1px solid var(--dim);border-radius:2px;background:var(--panel);color:var(--text);font:0.75rem/0.8rem monospace;cursor:pointer;}
.tvx::before{content:'+';}.tvx[aria-expanded=true]::before{content:'\2212';}.obdis{opacity:0.5;pointer-events:none;}.obq{margin:0.3rem 0;}
.vr,.vmh{display:grid;grid-template-columns:minmax(6rem,1.2fr) minmax(4rem,0.8fr) minmax(4rem,1fr) minmax(6rem,1.2fr) minmax(8rem,1.6fr) minmax(3rem,auto) minmax(5.5rem,auto) 3.6rem;gap:0.4rem;align-items:center;min-height:1.7rem;font-size:0.85rem;}
.vr{align-items:start;padding:0.35rem 0;border-bottom:1px solid var(--border);}.vr code{overflow-wrap:anywhere;word-break:break-all;}.vmh{color:var(--dim);padding-left:1.8rem;}.vh{display:flex;flex-wrap:wrap;align-items:center;gap:0.25rem;}.vh>.vhm,.vh>.vh2{flex-basis:100%;}.vh2{display:none;}.vh2.on{display:flex;flex-wrap:wrap;align-items:center;gap:0.3rem;margin-top:0.2rem;}.vh2.on label{white-space:nowrap;}.vk{overflow-wrap:anywhere;}.vw{white-space:nowrap;}.vwm{text-align:right;white-space:nowrap;}#vwsum.over,#recsum.over{color:var(--bad);}.vrc{text-align:center;}.vbar{display:flex;gap:0.4rem;align-items:center;}.vbar .obq{flex:1;margin:0;}#vdet[aria-pressed=true]{background:transparent;border-color:var(--accent);color:var(--accent);}
.vsim .vr,.vsim .vmh{grid-template-columns:minmax(0,2fr) minmax(0,1fr) minmax(0,1.4fr);}
.vsim .vr>:nth-child(3),.vsim .vr>:nth-child(4),.vsim .vr>:nth-child(n+6),.vsim .vmh>:nth-child(3),.vsim .vmh>:nth-child(4),.vsim .vmh>:nth-child(n+6),.vsim .vh>small:not(.vhm),.vsim .vh2.on,.vsim .vdx{display:none;}.vr select{width:auto;max-width:100%;padding:0.15rem 0.3rem;}.vr>*{min-width:0;}
.lng{width:auto;margin-left:auto;padding:0.15rem 0.3rem;font-size:0.8rem;}
@media (max-width:560px){label{grid-template-columns:1fr;gap:0.25rem;}td:first-child{width:45%;}.rft .hm{display:none;}}
</style>)CSS";

// Appends `s` with the five HTML-special characters escaped — for config
// strings (device name, MQTT host, server replies) placed into page text or
// attribute values.
template <class Out>
void appendEscaped(Out& html, const char* s)
{
    for (; *s; s++) {
        switch (*s) {
            case '&':  html += "&amp;";  break;
            case '<':  html += "&lt;";   break;
            case '>':  html += "&gt;";   break;
            case '"':  html += "&quot;"; break;
            case '\'': html += "&#39;";  break;
            default:   html += *s;       break;
        }
    }
}

// The language of this request (i18n.h): the browser's own choice (cookie
// wnLang, set by the language menu / the dashboard), else the Language
// setting, else Accept-Language. Every page / error handler calls it first.
void selectLanguage()
{
    i18nSet(i18nLangFor(gCfg.uiLang, server.header("Cookie").c_str(), server.header("Accept-Language").c_str()));
}

// A JavaScript string literal ('...') of a (translated) text.
void jsString(HtmlOut& html, const char* s)
{
    html += '\'';
    for (; *s; s++) {
        if (*s == '\'' || *s == '\\') html += '\\';
        if (*s == '<') { html += "\\x3c"; continue; }   // no "</script>" inside
        html += *s;
    }
    html += '\'';
}

// refreshSec > 0 without afterRestart: the page reloads itself every refreshSec.
// With afterRestart (a page answering a POST that restarts the node): after
// refreshSec the page waits until the node answers again, then opens
// afterRestart (a GET) - reloading the POST's own URL would resend the form or
// hit a node that is still booting and stay on the browser's error page.
// Without JavaScript a plain refresh to afterRestart.
// The Wi-Fi change: test running, or how the last one ended (settings page and wizard).
static void wifiChangeBanner(HtmlOut& html)
{
    if (wifiChangeBusy()) {
        html += "<div class='banner okb'>"; html += T(T_set_testing_wifi); html += "</div>";
        return;
    }
    const WifiChangeOutcome wr = wifiChangeResult();
    if (wr.kind == WIFI_CHG_NONE) return;
    String ssid, extra;
    appendEscaped(ssid, wr.ssid);
    appendEscaped(extra, wr.extra);
    const bool bad = wr.kind == WIFI_CHG_ABORTED || wr.kind >= WIFI_CHG_FAIL_UNREACHABLE;
    static const TextId texts[] = { T_set_wifi_chg_stored, T_set_wifi_chg_aborted, T_set_wifi_chg_switched,
                                    T_set_wifi_chg_unreachable, T_set_wifi_chg_no_net };
    TextId t = texts[wr.kind - 1];
    if (bad && wr.kind != WIFI_CHG_ABORTED && !wr.extra[0]) t = T_set_wifi_chg_fail_none;   // no network before: nothing to go back to
    html += "<div class='banner "; html += bad ? "badb" : "okb"; html += "'>";
    html += TF(t, ssid, extra); html += "</div>";
}

void pageStart(HtmlOut& html, const char* title, const char* activeHref, int refreshSec = 0, const char* afterRestart = nullptr)
{
    const char* name = gCfg.deviceName[0] ? gCfg.deviceName : "WeatherNode";
    html += "<!DOCTYPE html><html lang='"; html += langCode(i18nCurrent());
    html += "'><head><meta charset='utf-8'><meta name='viewport' content='width=device-width, initial-scale=1'>";
    if (refreshSec > 0 && afterRestart) {
        html += "<noscript><meta http-equiv='refresh' content='"; html += refreshSec; html += ";url="; html += afterRestart; html += "'></noscript>"
                "<script>(function(){var u="; jsString(html, afterRestart);
        html += ";function p(){var c=new AbortController(),t=setTimeout(function(){c.abort();},3000);"
                "fetch('/favicon-32.png?'+Date.now(),{cache:'no-store',signal:c.signal})"
                ".then(function(){location.href=u;},function(){clearTimeout(t);setTimeout(p,2000);});}"
                "setTimeout(p,"; html += refreshSec * 1000; html += ");})();</script>";
    } else if (refreshSec > 0) { html += "<meta http-equiv='refresh' content='"; html += refreshSec; html += "'>"; }
    html += "<title>"; appendEscaped(html, name); html += ' '; html += title; html += "</title>";
    // home screen / installed app (handleManifest(), the icons below)
    html += "<link rel='manifest' href='/manifest.webmanifest'><link rel='icon' type='image/png' sizes='32x32' href='/favicon-32.png'>"
            "<link rel='apple-touch-icon' href='/apple-touch-icon.png'>"
            "<meta name='theme-color' content='#f4f6f8' media='(prefers-color-scheme: light)'>"
            "<meta name='theme-color' content='#12161b' media='(prefers-color-scheme: dark)'>"
            "<meta name='mobile-web-app-capable' content='yes'><meta name='apple-mobile-web-app-capable' content='yes'>"
            "<meta name='apple-mobile-web-app-title' content='";
    appendEscaped(html, name); html += "'>";
    html += FPSTR(PAGE_CSS);
    html += "<script>try{var t=localStorage.getItem('wnTheme');if(t)document.documentElement.setAttribute('data-theme',t);}catch(e){}"
            // data-dep (DepScope): show a field only while its condition holds
            "document.addEventListener('DOMContentLoaded',function(){var d=document;"
            "function val(n){var f=d.querySelector('[name=\"'+n+'\"]');if(!f)return null;return f.type=='checkbox'?(f.checked?'1':'0'):f.value;}"
            "function ok(c){var m=c.match(/^(\\w+)(!?=)(.*)$/);if(!m)return true;var v=val(m[1]);if(v===null)return true;"
            "var h=m[3].split('|').indexOf(v)>=0;return m[2]=='='?h:!h;}"
            "function upd(){d.querySelectorAll('[data-dep]').forEach(function(e){e.hidden=!e.getAttribute('data-dep').split(',').some(function(a){return a.split('&').every(ok);});});}"
            "d.addEventListener('change',upd);d.addEventListener('input',upd);upd();});</script>";
    html += "</head><body><nav>";
    const struct { const char* href; TextId text; } links[] = {
        { "/", T_c_dashboard }, { "/status", T_c_status }, { "/api/log", T_c_log },
        { "/api/settings", T_c_settings }, { "/help", T_c_help },
    };
    for (auto& l : links) {
        html += "<a href='"; html += l.href; html += "'";
        if (!strcmp(l.href, activeHref)) html += " class='on'";
        html += ">"; html += T(l.text); html += "</a>";
    }
    // per-browser language (cookie + the dashboard's localStorage key); "" = the device setting
    html += "<select id='lng' class='lng' title='"; html += T(T_c_lang_browser); html += "' aria-label='"; html += T(T_c_lang_browser);
    html += "' onchange=\"var v=this.value;try{if(v)localStorage.setItem('wnLang',v);"
            "else localStorage.removeItem('wnLang');}catch(e){}document.cookie='wnLang='+v+';path=/;max-age='+(v?31536000:0)+';SameSite=Lax';"
            "location.reload();\"><option value=''>";
    html += T(T_c_lang_device);
    html += "</option>";
    static const char* const names[LANG_COUNT] = { "English", "Deutsch", "Fran&ccedil;ais", "Nederlands" };
    String cookie = server.header("Cookie");
    for (uint8_t l = 0; l < LANG_COUNT; l++) {
        html += "<option value='"; html += langCode(l); html += "'";
        String c = String("wnLang=") + langCode(l);
        if (cookie.indexOf(c) >= 0) html += " selected";
        html += ">"; html += names[l]; html += "</option>";
    }
    html += "</select></nav><h3>"; appendEscaped(html, name); html += ' '; html += title; html += "</h3>";
}

// "42 s ago" / "7 min ago" / "3.5 h ago" for a millis() timestamp (texts:
// c_ago_s / c_ago_min / c_ago_h, word order per language).
String agoSeconds(unsigned long s)
{
    if (s < 60)   return TF(T_c_ago_s, String(s));
    if (s < 3600) return TF(T_c_ago_min, String(s / 60));
    return TF(T_c_ago_h, String(s / 3600.0f, 1));
}
String agoText(unsigned long atMs) { return agoSeconds((millis() - atMs) / 1000); }

// Radio plan rows (rf_plan.h): what uses the radio in the next 60 s, and how often virtual sensors / the probe had to wait.
String radioPlanUsesText()
{
    RpUse uses[RP_SNAPSHOT_MAX];
    int n = 0;
    uint32_t at = 0;
    rpSnapshot(uses, n, at);
    const uint32_t now = (uint32_t)millis();
    String out;
    int shown = 0;
    for (int i = 0; i < n; i++) {
        const RpUse& u = uses[i];
        if ((int32_t)(u.toMs - now) <= 0) continue;
        if (shown == 8) { out += " &middot; &hellip;"; break; }
        const int32_t in = (int32_t)(u.fromMs - now);
        char id[12];
        snprintf(id, sizeof id, "%08lX", (unsigned long)u.sensorId);
        if (shown) out += " &middot; ";
        out += "+" + String((in > 0 ? in : 0) / 1000.0f, 1) + " s ";
        out += u.user == RP_LORA ? String(T(T_st_rp_lora)) : u.user == RP_RX ? TF(T_st_rp_rx, id)
             : u.user == RP_VS ? TF(T_st_rp_vs, String((unsigned long)u.sensorId)) : String(T(T_st_rp_probe));
        shown++;
    }
    return shown ? out : String(T(T_st_rp_nothing));
}

String radioPlanWaitsText()
{
    String out;
    for (uint8_t user : { (uint8_t)RP_VS, (uint8_t)RP_PROBE }) {
        const RpWaits w = rpWaitsOf(user);
        if (!w.waits) continue;
        if (out.length()) out += " &middot; ";
        out += String(user == RP_VS ? T(T_st_rpw_vs) : T(T_st_rp_probe)) + " " + String((unsigned long)w.waits);
        String by;
        auto add = [&](uint8_t who, const char* name) { if (w.by[who]) { if (by.length()) by += ", "; by += String(name) + " " + String((unsigned long)w.by[who]); } };
        add(RP_LORA, T(T_st_rp_lora));
        add(RP_RX, T(T_st_rpw_by_rx));
        add(RP_VS, T(T_st_rpw_by_vs));
        if (by.length()) out += " (" + by + ")";
    }
    return out.length() ? out : String(T(T_st_rpw_none));
}
// "in 7 min" / "in 3.5 h"
String inSeconds(unsigned long s)
{
    if (s < 3600) return TF(T_c_in_min, String((s + 59) / 60));
    return TF(T_c_in_h, String(s / 3600.0f, 1));
}

// ---- reset history / crash report (reset_history.h) ----
const char* resetCauseText(uint8_t cause)
{
    switch (cause) {
        case RC_POWER_ON:       return T(T_rc_power_on);
        case RC_EXTERNAL:       return T(T_rc_external);
        case RC_SOFTWARE:       return T(T_rc_software);
        case RC_PANIC:
        case RC_CPU_LOCKUP:     return T(T_rc_crash);
        case RC_TASK_WATCHDOG:  return T(T_rc_watchdog_task);
        case RC_INT_WATCHDOG:   return T(T_rc_watchdog_int);
        case RC_OTHER_WATCHDOG: return T(T_rc_watchdog);
        case RC_BROWNOUT:
        case RC_POWER_GLITCH:   return T(T_rc_brownout);
        case RC_USB:
        case RC_JTAG:           return T(T_rc_usb);
        default:                return T(T_rc_unknown);
    }
}

// "42 s" / "17 min" / "5.3 h" - a running time
String durationText(uint32_t s)
{
    if (s < 120)  return String(s) + " s";
    if (s < 7200) return String(s / 60) + " min";
    return String(s / 3600.0f, 1) + " h";
}

// Local "2026-11-27 10:04" of a UTC epoch
String localDateTime(uint32_t epoch)
{
    const time_t t = (time_t)epoch;
    struct tm lt;
    localTimeOf(t, lt);
    char b[20];
    strftime(b, sizeof(b), "%Y-%m-%d %H:%M", &lt);
    return String(b);
}

// "crash (loopTask: LoadProhibited) · after 5.3 h · 2026-11-27 10:04"
String resetRecordText(const ResetRecord& r)
{
    String v = resetCauseText(r.cause);
    if (r.detail[0]) { v += " <span class='dim'>("; appendEscaped(v, r.detail); v += ")</span>"; }
    if (r.flags & RR_UPTIME_KNOWN) { v += " &middot; "; v += TF(T_st_reset_after, durationText(r.uptimeSec)); }
    if (r.flags & RR_TIME_KNOWN) { v += " &middot; "; v += localDateTime(r.epoch); }
    return v;
}

// "in task loopTask at 0x4200abcd: LoadProhibited (address 0x00000000) · 2026-11-27 10:04"
String crashSummaryText(const CrashSummary& c)
{
    char pc[12];
    snprintf(pc, sizeof(pc), "0x%08lx", (unsigned long)c.pc);
    String task;
    appendEscaped(task, c.task);
    String v = TF(T_st_crash_in, task, String(pc));
    const char* ex = c.reason[0] ? nullptr : xtensaExceptionName(c.exceptionCause);
    if (c.reason[0]) { v += ": "; appendEscaped(v, c.reason); }
    else if (ex) {
        char a[12];
        snprintf(a, sizeof(a), "0x%08lx", (unsigned long)c.exceptionAddress);
        v += ": "; v += ex; v += " <span class='dim'>("; v += a; v += ")</span>";
    }
    if (c.epoch) { v += " &middot; "; v += localDateTime(c.epoch); }
    return v;
}

// Time source names for the status page (time_source.h)
const char* timeSourceText(TimeSource s)
{
    static const TextId names[TSRC_COUNT] = { T_st_tsrc_ntp, T_st_tsrc_gnss, T_st_tsrc_ntp, T_st_tsrc_dcf77, T_st_tsrc_phone, T_st_tsrc_lorawan };
    return T(names[s < TSRC_COUNT ? s : TSRC_NTP]);
}

// Wireless sensor types (gCfg.rfProto / parameter 50) for the settings
// select and the status page.
struct RfTypeEntry { int value; TextId text; };
const RfTypeEntry RF_TYPES[] = {
    { RF_PROTO_AUTO, T_rft_auto },
    { RF_PROTO_ALL, T_rft_all },
    { RF_PROTO_BRESSER, T_rft_bresser },
    { RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9, T_rft_itplus_both },
    { RF_PROTO_ITPLUS17, T_rft_itplus17 },
    { RF_PROTO_ITPLUS9, T_rft_itplus9 },
    { RF_PROTO_FINEOFFSET, T_rft_fineoffset },
    { RF_PROTO_ITPLUS17 | RF_PROTO_FINEOFFSET, T_rft_itplus17_fo },
    { RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9 | RF_PROTO_FINEOFFSET, T_rft_itplus_both_fo },
    { RF_PROTO_BRESSER | RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9, T_rft_bresser_itplus },
    { RF_PROTO_BRESSER | RF_PROTO_FINEOFFSET, T_rft_bresser_fo },
    { RF_PROTO_VEVOR, T_rft_vevor },
    { RF_PROTO_VEVOR | RF_PROTO_FINEOFFSET, T_rft_vevor_fo },
    { RF_PROTO_DAVIS, T_rft_davis },
};
constexpr size_t RF_TYPE_COUNT = sizeof(RF_TYPES) / sizeof(RF_TYPES[0]);

String rfSensorTypeText(int v)
{
    for (const RfTypeEntry& t : RF_TYPES) if (t.value == v) return T(t.text);
    return TF(T_st_bit_mask, String(v));
}

void addRow(HtmlOut& html, const String& label, const String& value)
{
    html += "<tr><td>" + label + "</td><td class='num'>" + value + "</td></tr>";
}

// One connection/service row: status dot (ok/warn/bad/off), name, details.
void addStateRow(HtmlOut& html, const char* cls, const char* label, const String& detail)
{
    html += "<tr><td><span class='dot "; html += cls; html += "'></span>";
    html += label; html += "</td><td>"; html += detail; html += "</td></tr>";
}

// Status page, Connections: remote syslog (syslog_run.h); only when a server is set.
void addSyslogRow(HtmlOut& html)
{
    if (!gCfg.syslogHost[0]) return;
    const SyslogStatus s = syslogStatus();
    String d = String(T(T_st_lox_to)) + " ";
    appendEscaped(d, gCfg.syslogHost);
    if (s.ip[0]) d += " <span class='dim'>(" + String(s.ip) + ")</span>";
    const char* cls = "ok";
    if (!gCfg.wifiEn)        { cls = "bad"; d += String(" &middot; ") + T(T_st_needs_wifi_plain); }
    else if (!s.on)          { cls = "bad"; d += String(" &middot; ") + T(T_st_syslog_invalid); }
    else if (!s.resolved)    { cls = "warn"; d += String(" &middot; ") + T(T_st_syslog_not_found); }
    d += " &middot; " + TF(T_st_syslog_counts, String(s.sent), String(s.failed + s.dropped));
    if (s.lastSendMs) d += " &middot; " + agoText(s.lastSendMs);
    if (s.failed + s.dropped) cls = !strcmp(cls, "ok") ? "warn" : cls;
    addStateRow(html, cls, "Syslog", d);
}

// Status page, Connections: Loxone UDP output.
void addLoxoneRow(HtmlOut& html)
{
    if (!gCfg.loxEn) { addStateRow(html, "off", "Loxone UDP", String("<span class='dim'>") + T(T_c_disabled) + "</span>"); return; }
    const LoxoneStatus& ls = loxoneStatus();
    String d = String(T(T_st_lox_to)) + " ";
    loxoneLock();
    appendEscaped(d, gCfg.loxHost[0] ? gCfg.loxHost : T(T_st_no_host));
    loxoneUnlock();
    d += ":" + String(gCfg.loxPort);
    if (ls.ipValid) d += " <span class='dim'>(" + ls.ip.toString() + ")</span>";
    d += " &middot; " + (gCfg.loxSec ? TF(T_c_every_s, String(gCfg.loxSec)) : String(T(T_st_every_cycle)));
    const char* cls = "ok";
    if (!gCfg.wifiEn)       { cls = "bad"; d += String(" &middot; ") + T(T_st_needs_wifi_plain); }
    if (ls.everSent) {
        d += " &middot; " + TF(T_st_lox_last_set, agoText(ls.lastSendMs), String(ls.lastValues));
        if (ls.lastFailed) { cls = "warn"; d += ", " + TF(T_st_n_failed, String(ls.lastFailed)); }
    } else {
        cls = "warn";
        d += String(" &middot; ") + T(T_st_nothing_sent_yet);
    }
    if (ls.errors) {
        d += " &middot; " + TF(T_st_n_errors, String(ls.errors));
        if (ls.lastError) d += ", " + TF(T_st_last_error, ls.lastError, agoText(ls.lastErrorMs));
    } else if (ls.lastError) {
        d += String(" &middot; ") + ls.lastError;   // DNS problem before any set
    }
    const OutStatus* os = outSnapshotForWebTask();   // send status per output (out_status.h)
    if (os[OUT_LOXONE].fails) d += " &middot; " + TF(T_st_out_fails_row, String(os[OUT_LOXONE].fails));
    addStateRow(html, cls, "Loxone UDP", d);
}

// A connection error in plain words (conn_error.h) in the page's language,
// escaped: "<target>: <sentence>: “<detail>” (<codes>)"; without a target the
// address actually used, if known
String connErrHtml(const ConnErr& e, const char* target = nullptr, const char* detail = nullptr)
{
    char t[96] = "";
    if (target) strlcpy(t, target, sizeof(t));
    else connErrTarget(nullptr, e.port, e.ip, t, sizeof(t));
    std::unique_ptr<char[]> buf(new (std::nothrow) char[640]);
    if (!buf) return String();
    connErrSentence(e, i18nCurrent(), t, detail, buf.get(), 640);
    String out;
    appendEscaped(out, buf.get());
    return out;
}

// "<br><small>last OK … · last error …: <plain words> (code) · n failures in a row</small>" (out_status.h)
String outStatusLine(const OutStatus& s, const char* target = nullptr)
{
    const bool showErr = outStatusShowError(s, millis());   // an old error of an OK output stays hidden (out_status.h)
    if (!s.hasOk && !showErr) return String();
    String d = "<br><small>";
    if (s.hasOk) d += TF(T_st_out_last_ok, agoText(s.okMs));
    if (showErr) {
        if (s.hasOk) d += " &middot; ";
        d += TF(T_st_out_last_err, agoText(s.errMs)) + ": ";
        if (s.ce.kind != CE_NONE) {
            d += connErrHtml(s.ce, target, connErrIsHttp(s.ce.kind) ? s.err : nullptr);
        } else {
            if (s.code) d += String(s.code) + " ";
            d += "&ldquo;"; appendEscaped(d, s.err); d += "&rdquo;";
        }
    }
    if (s.fails) d += " &middot; " + TF(T_st_out_fails_row, String(s.fails));
    return d + "</small>";
}

// The update check's state (wx_upload.cpp updateStatus, English) in the page language: the known states translated, a failure with its
// English detail
String updateStatusText(const char* st)
{
    const TextId id = updateStateText(st);
    if (id != T_set_ota_check_failed) return T(id);
    String e; appendEscaped(e, st);
    return TF(T_set_ota_check_failed, e);
}

void addWeatherNetworkRows(HtmlOut& html)
{
    const OutStatus* os = outSnapshotForWebTask();   // send status per output (out_status.h)
    int wxIdx = 0;
    WxTargetStatus st[WX_TARGET_COUNT];
    wxUploadStatus(st);
    String off;   // the networks not set up: one row with their names instead of one row each
    for (const WxTargetStatus& s : st) {
        String d;
        const char* cls;
        if (!s.enabled) {
            if (off.length()) off += " &middot; ";
            off += s.name;
            wxIdx++;
            continue;
        } else if (s.lastAttemptMs == 0) {
            cls = "warn";
            d   = TF(T_st_wx_enabled_no_upload, String(s.intervalSec));
            if (s.lastReply[0]) { d += " <span class='dim'>("; appendEscaped(d, s.lastReply); d += ")</span>"; }
        } else if (s.lastOkMs == s.lastAttemptMs) {
            cls = "ok";
            d   = TF(T_st_wx_ok, agoText(s.lastOkMs));
        } else {
            cls = "bad";
            d   = TF(T_st_wx_failed, agoText(s.lastAttemptMs)) + ": ";
            if (s.lastErr.kind != CE_NONE) {
                d += connErrHtml(s.lastErr, nullptr, connErrIsHttp(s.lastErr.kind) ? s.lastReply : nullptr);
            } else {
                if (s.lastHttpCode > 0) d += "HTTP " + String(s.lastHttpCode) + ", ";
                d += "&ldquo;"; appendEscaped(d, s.lastReply); d += "&rdquo;";
            }
            d += " &middot; " + TF(T_st_wx_last_success, s.lastOkMs ? agoText(s.lastOkMs) : String(T(T_c_never)));
        }
        if (s.enabled && s.lastAttemptMs) {
            d += "<br><small>" + TF(T_st_wx_counts, String(s.okCount), String(s.failCount), String(s.intervalSec));
            const OutStatus& o = os[OUT_WX_FIRST + wxIdx];
            if (o.fails) d += " &middot; " + TF(T_st_out_fails_row, String(o.fails));
            if (outStatusShowError(o, millis()) && o.hasOk && s.lastOkMs == s.lastAttemptMs)   // OK now, an error less than 1 h ago
                d += " &middot; " + TF(T_st_out_last_err, agoText(o.errMs));
            d += "</small>";
        }
        wxIdx++;
        addStateRow(html, cls, s.name, d);
    }
    if (off.length()) addStateRow(html, "off", T(T_st_wx_not_configured), "<small class='dim'>" + off + "</small>");
}

// Settings -> Outputs -> Weather networks: the summary line of a network's card after its name: "on, every 300 s . OK . last upload 3 min
// ago" with the status page's dot, or "not configured".
String wxCardState(const WxTargetStatus& s, bool on)
{
    if (!on) return String("<small class='dim'>") + T(T_st_not_configured) + "</small>";
    const char* cls = "warn";
    String d = TF(T_set_wxcard_on, String(s.intervalSec));
    if (s.enabled && s.lastAttemptMs) {
        if (s.lastOkMs == s.lastAttemptMs) { cls = "ok"; d += " &middot; " + TF(T_st_wx_ok, agoText(s.lastOkMs)); }
        else { cls = "bad"; d += " &middot; " + TF(T_st_wx_failed, agoText(s.lastAttemptMs)); }
    }
    return String("<span class='dot ") + cls + "'></span><small class='dim'>" + d + "</small>";
}

// Status page box "Davis": receiver state and the last value per message type.
// Per-sensor buttons Mine / not Mine and Hide (POST /api/rf/sensor, Digest
// like the settings). Status page: one small form per sensor, back to the
// status page (rfQuickActions). Setup wizard step 6: its rows are inside the
// wizard's own form, and a form inside a form is dropped by the HTML parser
// (the first row's buttons would post the wizard form) - so there the
// buttons point with form='qa<ID>' to a form rendered after the wizard's
// (rfQuickActionButtons + rfQuickActionForm, back = "setup": to step 6).
namespace {
// formId: nullptr = the buttons belong to the form around them
String rfQuickActionButtons(uint32_t id, const char* formId)
{
    String owner;
    if (formId) { owner = " form='"; owner += formId; owner += "'"; }
    String f;
    if (rfStateOf(id) == RF_STATE_MINE)
        f += String("<button class='sb'") + owner + " name='action' value='received' title='" + T(T_st_qa_unmine) + "'>&#9734;</button>";
    else
        f += String("<button class='sb'") + owner + " name='action' value='mine' title='" + T(T_st_qa_mine) + "'>&#9733;</button>";
    f += String("<button class='sb'") + owner + " name='action' value='hide' title='" + T(T_st_qa_hide) + "'>&#10005;</button>";
    return f;
}

// The form with the sensor's hidden fields; formId: its id attribute (or nullptr)
String rfQuickActionFormStart(uint32_t id, const char* back, const char* formId)
{
    char ids[12];
    snprintf(ids, sizeof(ids), "%08lX", (unsigned long)id);
    String f = "<form class='inl' method='POST' action='/api/rf/sensor'";
    if (formId) { f += " id='"; f += formId; f += "'"; }
    f += "><input type='hidden' name='redirect' value='1'>";
    if (back) { f += "<input type='hidden' name='back' value='"; f += back; f += "'>"; }
    f += "<input type='hidden' name='id' value='";
    f += ids;
    f += "'>";
    return f;
}

void quickActionFormId(uint32_t id, char out[12]) { snprintf(out, 12, "qa%08lX", (unsigned long)id); }
} // namespace

String rfQuickActions(uint32_t id)
{
    return " " + rfQuickActionFormStart(id, nullptr, nullptr) + rfQuickActionButtons(id, nullptr) + "</form>";
}

// radio trace (defined further down)
void addRfTraceStatusRow(HtmlOut& html);
void addNetStatusRows(HtmlOut& html);
void addRfTraceControls(HtmlOut& html);
void addRfProbeControls(HtmlOut& html);
void addRfSensorTable(HtmlOut& html);
void sendRfTraceFile(bool attachment);

void addDavisBox(HtmlOut& html)
{
    const DavisDiag& d = gDavisDiag;
    html += "<section><h4>"; html += T(T_st_davis_box); html += "</h4><table>";
    if (!d.running) {
        addStateRow(html, "bad", T(T_st_receiver), d.radioError ? TF(T_st_radio_error, String(d.radioError)) : String(T(T_st_not_running)));
    } else {
        const char* cls = d.state == DAVIS_DIAG_TRACK ? "ok" : d.state == DAVIS_DIAG_RAW ? "warn" : "warn";
        String st = String(davisDiagStateName(d.state));
        if (d.state == DAVIS_DIAG_ACQUIRE) st += String(" &middot; ") + T(T_st_dv_acquire);
        if (d.state == DAVIS_DIAG_LOST)    st += String(" &middot; ") + T(T_st_dv_lost);
        if (d.state == DAVIS_DIAG_RAW)     st += String(" &middot; ") + T(T_st_dv_raw);
        if (d.radioError) { cls = "bad"; st += " &middot; " + TF(T_st_radio_error, String(d.radioError)); }
        addStateRow(html, cls, T(T_st_state), st);
    }
    addRow(html, T(T_st_transmitter_id), d.txId ? String(d.txId) + (gCfg.davisTxId ? "" : T(T_st_first_heard))
                                          : String(gCfg.davisTxId ? String(gCfg.davisTxId) + " <span class='dim'>(" + T(T_st_dv_set_not_heard) + ")</span>" : T(T_st_first_heard_none_yet)));
    float sync = davisSyncPct(d);
    addRow(html, T(T_st_sync), sync >= 0.0f ? String(sync, 1) + " % <span class='dim'>(" + TF(T_st_dv_slots, String(d.trackSlots - d.misses), String(d.trackSlots)) + ")</span>"
                                      : String(T(T_st_not_tracked_yet)));
    addRow(html, T(T_st_last_packet), d.havePacket ? agoText(d.lastPacketMs) + " &middot; RSSI " + String(d.lastRssi, 0) + " dBm" +
                                (d.haveTiming ? " &middot; " + TF(T_st_dv_timing, String(d.lastTimingErrUs / 1000.0f, 1)) : String())
                                : String(T(T_st_none_yet)));
    addRow(html, T(T_st_packets_crc_errors_other_misses), String(d.packets) + " / " + String(d.crcErrors) + " / " + String(d.otherPackets) +
                 " / " + String(d.misses) + (d.resyncs ? " &middot; " + TF(T_st_dv_resyncs, String(d.resyncs)) : String()));
    addRow(html, T(T_st_channel), String(d.channel) + " &middot; " + String(d.freqMHz, 4) + " MHz <span class='dim'>(" +
                 TF(rfBandAu(gCfg.rfBand) ? T_st_dv_table_au : rfBandUs(gCfg.rfBand) ? T_st_dv_table_us
                    : gCfg.davisTable ? T_st_dv_table_classic : T_st_dv_table_measured, String(gCfg.davisRxBw / 10.0f, 1)) + ")</span>");
    addRow(html, T(T_st_period), d.periodMs > 0.0f ? String(d.periodMs, 2) + " ms" : String(T(T_st_unknown_until_the_id_is)));
    addRow(html, T(T_st_frequency_offset), TF(T_st_dv_offset, String(d.offsetHz / 1000.0f, 1), String(d.learnedOffsetHz / 1000.0f, 1)) +
                 (gCfg.davisScanKhz ? " <span class='dim'>(" + TF(T_st_dv_scan, String(gCfg.davisScanKhz)) + ")</span>" : String()) +
                 (gCfg.davisAfc ? T(T_st_afc_on) : String()));
    if (d.hasRainRate) addRow(html, T(T_st_rain_rate_iss), String(rainRateForOutput(d.rainRateMmH, gCfg), 2) + " " + rainRateUnitLabel(gCfg));
    if (d.hasGust)     addRow(html, T(T_st_10_min_gust_iss), String(windSpeedForOutput(d.gust10MinMs, gCfg), 1) + " " + windSpeedUnitLabel(gCfg));
    for (int i = 1; i < d.txCount && i < DAVIS_DIAG_MAX_TX; i++) {   // further transmitters: one row each
        const DavisTxDiag& x = d.tx[i];
        String v = davisDiagStateName(x.state);
        const float sp = davisSyncPct(x);
        if (sp >= 0.0f) v += " &middot; " + String(T(T_st_sync)) + " " + String(sp, 1) + " %";
        v += " &middot; " + (x.havePacket ? agoText(x.lastPacketMs) + " &middot; RSSI " + String(x.lastRssi, 0) + " dBm" : String(T(T_st_none_yet)));
        v += " &middot; " + String(x.learnedOffsetHz / 1000.0f, 1) + " kHz";
        if (x.resyncs) v += " &middot; " + TF(T_st_dv_resyncs, String(x.resyncs));
        if (x.hasGust) v += " &middot; " + String(T(T_st_10_min_gust_iss)) + " " + String(windSpeedForOutput(x.gust10MinMs, gCfg), 1) + " " + windSpeedUnitLabel(gCfg);
        addRow(html, TF(T_st_dv_tx_more, String(x.id)), v);
    }
    if (!gCfg.davisTxId && gCfg.davisTxMore)   // the extra IDs need a set transmitter ID (davisTxIds)
        addStateRow(html, "warn", T(T_set_dv_more), T(T_st_dv_more_ignored));
    if (d.txCount > 1 && (!strcmp(gCfg.stationRef[SV_WIND], "auto") || !strcmp(gCfg.stationRef[SV_RAIN], "auto")))
        addStateRow(html, "warn", T(T_st_sources), T(T_st_dv_pick_sources));   // Auto takes the first transmitter received
    for (int i = 0; i < d.txCount && i < DAVIS_DIAG_MAX_TX; i++) {   // a received transmitter not ★: Auto never takes its temperature
        const uint8_t id = i ? d.tx[i].id : d.txId;
        if (id && (i ? d.tx[i].havePacket : d.havePacket) && rfStateOf(RF_ID_DAVIS | id) != RF_STATE_MINE)
            addStateRow(html, "warn", TF(T_st_dv_tx_more, String(id)).c_str(), TF(T_st_dv_not_mine, String(id)));
    }
    for (int t = 0; t < 16; t++) {
        const DavisTypeDiag& m = d.types[t];
        if (!m.count) continue;
        char hex[20];
        snprintf(hex, sizeof(hex), "%02X %02X %02X %02X %02X %02X", m.bytes[0], m.bytes[1], m.bytes[2], m.bytes[3], m.bytes[4], m.bytes[5]);
        String v; appendEscaped(v, m.text);
        addRow(html, TF(T_st_dv_message, String(t, HEX), davisDiagTypeName((uint8_t)t)),
               v + " &middot; " + agoText(m.lastMs) + " &middot; " + String(m.count) + "&times; <span class='dim'><code>" + hex + "</code></span>");
    }
    addRow(html, T(T_st_sniffer), String(T(gCfg.davisSniffer ? T_c_on : T_c_off)) +
                 (gCfg.davisRaw ? " &middot; <b>" + TF(T_st_dv_raw_ch, String(gCfg.davisRawCh)) + "</b>" : String()) +
                 " &middot; <a href='/api/log'>" + T(T_c_log) + "</a> &middot; <a href='/api/davis/log'>" + T(T_st_dv_capture) + "</a>");
    html += "</table></section>";
}

// Derived texts of /api/data (English API values) for the status page.
const char* trDerived(const char* en)
{
    static const struct { const char* en; TextId t; } map[] = {
        { "falling very rapidly", T_dv_falling_very_rapidly }, { "falling quickly", T_dv_falling_quickly },
        { "falling", T_dv_falling }, { "falling slowly", T_dv_falling_slowly }, { "steady", T_dv_steady },
        { "rising slowly", T_dv_rising_slowly }, { "rising", T_dv_rising }, { "rising quickly", T_dv_rising_quickly },
        { "rising very rapidly", T_dv_rising_very_rapidly },
        { "improving", T_dv_improving }, { "worsening", T_dv_worsening }, { "storm warning", T_dv_storm_warning },
        { "settled", T_dv_settled }, { "unsettled", T_dv_unsettled }, { "no change", T_dv_no_change },
    };
    for (const auto& m : map) if (en && !strcmp(en, m.en)) return T(m.t);
    return en ? en : "";
}

// Compass point "NNW" in the page language (c_compass: 16 comma-separated points from N).
String trCompass(const char* en)
{
    static const char* const pts[16] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
    int k = -1;
    for (int i = 0; i < 16; i++) if (en && !strcmp(en, pts[i])) k = i;
    if (k < 0) return en ? en : "";
    const char* p = T(T_c_compass);
    for (int i = 0; i < k && p; i++) { p = strchr(p, ','); if (p) p++; }
    if (!p) return en;
    const char* e = strchr(p, ',');
    return e ? String(p).substring(0, e - p) : String(p);
}

// Auto search in progress: every candidate with its packets and signal (rf_autosearch.h)
void addAutoSearchRows(HtmlOut& html)
{
    const AutoSearch& as = rfAutoSearchState();
    const float thr = autoRssiThreshold(true);
    for (const AutoCand& c : as.c) {
        if (!c.id) continue;
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)c.id);
        const bool weak = c.meanRssi() < thr;
        addStateRow(html, weak ? "warn" : "ok", (String(T(T_st_auto_candidate)) + " " + id).c_str(),
                    TF(T_st_auto_cand_info, rfProtoName(c.proto), String(c.inWindow), String(AUTO_MIN_PACKETS),
                       String(c.meanRssi(), 0)) + (weak ? String(" &middot; ") + T(T_st_auto_weak) : String()));
    }
}

// The HTTPS line of the status page and the settings (https_cert.h): running
// with which certificate (generated / uploaded, CN, names, end date, a
// generated one that no longer names the station address), or why not.
String httpsStatusText(const HttpsStatus& hs)
{
    String d;
    if (hs.state == HTTPS_RUNNING) {
        d = TF(T_st_https_on, String(hs.port));
        d += " &middot; "; d += T(hs.source == HTTPS_SOURCE_GENERATED ? T_st_https_generated : T_st_https_uploaded);
        if (hs.subject[0]) { d += " &middot; "; appendEscaped(d, hs.subject); }
        char names[160];
        if (httpsCertNamesText(hs.names, names, sizeof(names))) { d += " &middot; "; appendEscaped(d, names); }
        if (hs.notAfter[0]) { d += " &middot; "; d += TF(T_st_https_until, String(hs.notAfter)); }
        if (gCfg.httpPortMode == HTTP_PORT_REDIRECT_PAGES) { d += " &middot; "; d += T(T_st_https_redirect); }
        else if (gCfg.httpPortMode == HTTP_PORT_HTTPS_ONLY) { d += " &middot; "; d += T(T_st_https_only); }
        uint8_t ip[4];
        if (hs.source == HTTPS_SOURCE_GENERATED && stationIpv4(ip) && !httpsCertNamesHaveIpv4(hs.names, ip)) {
            char ipText[16];
            snprintf(ipText, sizeof(ipText), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
            d += " &middot; <b>"; d += TF(T_st_https_ip_not_covered, String(ipText)); d += "</b>";
        }
        if (hs.uploadedRejected) { d += " &middot; "; d += T(T_st_https_uploaded_rejected); }
        return d;
    }
    const TextId why = hs.state == HTTPS_WAITING_FOR_NETWORK ? T_st_https_waiting : hs.state == HTTPS_GENERATE_FAILED ? T_st_https_generate_failed
                     : hs.state == HTTPS_LOW_MEMORY ? T_st_https_low_memory : T_st_https_start_failed;
    d = T(why);
    if (hs.code) { char c[16]; snprintf(c, sizeof(c), " (%s0x%04X)", hs.code < 0 ? "-" : "", (unsigned)(hs.code < 0 ? -hs.code : hs.code)); d += c; }
    if (hs.uploadedRejected) { d += " &middot; "; d += T(T_st_https_uploaded_rejected); }
    return d + " &middot; " + T(T_st_https_plain_only);
}


// Health overview: latest readings, device state, and whether every
// transport/upload is actually working. Plain server-rendered HTML with no
// JS dependency (a fast check for curl/monitoring or a JS-disabled browser);
// reloads itself every 30 s.
String srcSensorText(const char* d);   // below, next to sensorWho()
String sensorKind(const LogicalSensor& e, int ri);
String srcStatusText(int sv);

String boardProbeLabel(int s);   // board sensors, below
String boardChipValues(AirChip c, AirMask mask);
String valueNowText(uint32_t owner, const char* key, uint8_t q);   // defined with the settings page below

// What a bound DS18B20 slot shows without a value: not measured yet / not on the bus / on the bus but unreadable (bad CRC)
static String probeEmptyHtml(int p)
{
    String v = "<span class='dim'>";
    const int fails = boardProbeFailCycles(p);
    if (fails > 0) v += TF(T_set_bs_read_error, String(fails));
    else v += T(oneWireMeasured() ? T_set_bs_absent : T_set_bs_pending);
    return v + "</span>";
}

// An I2C chip that was found but stopped answering (sensors.cpp sensorsAirChipMissing): it stays listed until it answers again
// or the bus is searched again, so a loose wire does not just make it vanish
static String chipLostHtml(int samples)
{
    return String("<span style='color:var(--warn)'>&#9888; ") + TF(T_set_bs_chip_lost, String(samples)) + "</span>";
}

// Status page: the board sensors box (TODO 37) - one row per I2C chip with its
// own readings (also when it is not the selected source), per DS18B20 probe
// slot, and the further I2C values. Nothing detected: no box.

// Status page, box "Computed values": per group its name and the values with the current number, or the reason there is none.
void addComputedStatusRows(HtmlOut& html)
{
    std::unique_ptr<CompSettings> cs(new (std::nothrow) CompSettings());
    if (!cs) return;
    compSettingsRead(*cs);
    const std::vector<LogicalSensor> all = computedEntries();
    bool any = false;
    for (int j = 0; j < COMP_GROUPS; j++) {
        const LogicalSensor* e = nullptr;
        for (const LogicalSensor& x : all) if (x.sourceId == compSensorId(j)) e = &x;
        if (!e) continue;
        any = true;
        String head; appendEscaped(head, e->customId);
        if (e->displayName[0]) { head += " &middot; "; appendEscaped(head, e->displayName); }
        addRow(html, head, cs->on[j] ? String(T(T_cs_on)) : String(T(T_se_off)));
        for (int i = 0; i < COMP_VALUES; i++) {
            const CompValue& v = cs->v[i];
            if (!v.used() || v.group != j) continue;
            String name; appendEscaped(name, e->customId); name += '.'; appendEscaped(name, v.key);
            String val = valueNowText(compSensorId(j), v.key, v.quantity);
            const uint8_t le = compLastErr(i);
            if (cs->on[j] && le != 255 && le != FE_OK) { val += " <span class='dim'>("; val += T(T_cs_status_err); val += ")</span>"; }
            addRow(html, name, val);
        }
    }
    if (!any) addRow(html, T(T_cs_title), T(T_cs_no_value));
}

void addBoardSensorsBox(HtmlOut& html, JsonDocument& doc)
{
    const AirMask mask = boardAirMask();
    bool probes = false;
    for (int s = 0; s < BS_PROBES; s++) probes |= gCfg.probeRom[s] != 0;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) { uint8_t a; probes |= sensorsAirChipMissing((AirChip)i, a) > 0; }   // a chip that dropped out
    if (!mask && !probes && !bus1Count) return;
    html += "<section id='boardsensors'><h4>"; html += T(T_set_bs_title); html += "</h4><table>";
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        uint8_t addr;
        const bool found = sensorsAirChip((AirChip)i, addr);
        const int lost = found ? 0 : sensorsAirChipMissing((AirChip)i, addr);
        if (!found && !lost) continue;
        char tech[24]; snprintf(tech, sizeof(tech), "%s 0x%02X", airChipName((AirChip)i), addr);
        String label;
        char cname[BS_NAME_MAX + 1]; btGetName(btIndexOfChip(i), cname, sizeof(cname));
        if (cname[0]) { appendEscaped(label, cname); label += " <span class='dim'>("; label += tech; label += ")</span>"; }
        else label = tech;
        String v = lost ? chipLostHtml(lost) : boardChipValues((AirChip)i, mask);
        char id[BS_ID_MAX + 1]; btGetId(btIndexOfChip(i), id, sizeof(id));
        if (!v.length()) v = T(T_st_air_spare);
        v += " <span class='dim'>&middot; "; appendEscaped(v, id); v += "</span>";
        addRow(html, label, v);
    }
    JsonArray ds = doc["ds18b20"].as<JsonArray>();
    for (int s = 0; s < BS_PROBES; s++) {
        float t;
        const bool now = boardProbeTempC(s, t);
        if (!now && !gCfg.probeRom[s]) continue;
        String v;
        if (now && s < (int)ds.size() && !ds[s].isNull()) v = String(ds[s].as<float>(), 1) + "&deg;" + doc["ds18b20Unit"].as<const char*>();
        else v = probeEmptyHtml(s);
        char id[BS_ID_MAX + 1]; btGetId(btIndexOfProbe(s), id, sizeof(id));
        v += " <span class='dim'>&middot; "; appendEscaped(v, id); v += "</span>";
        addRow(html, boardProbeLabel(s), v);
    }
    // further I2C values (sensors.h I2cExtra)
    if (gI2c.skyOk)
        addRow(html, T(T_st_sky), String(temperatureForOutput(gI2c.skyC, gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg) +
                                  " &middot; " + TF(T_st_cloud, String(lroundf(gI2c.cloudPct))));
    if (gI2c.co2Ok)
        addRow(html, T(T_st_co2), String(lroundf(gI2c.co2Ppm)) + " ppm <span class='dim'>(" + String(gI2c.co2TempC, 1) + " &deg;C, " +
                                  String(gI2c.co2Hum, 0) + " % " + T(T_st_co2_inside) + ")</span>");
    if (gI2c.powerOk)
        addRow(html, T(T_st_power), String(gI2c.busV, 2) + " V &middot; " + String(gI2c.currentA, 3) + " A &middot; " + String(gI2c.powerW, 1) + " W");
    for (int ch = 0; ch < ADS_CHANNELS; ch++) {
        if (!gI2c.ainOk[ch]) continue;
        AinDef d;
        ainParse(gCfg.ain[ch], d);
        String lbl = TF(T_set_ain_input, String(ch + 1)) + " &middot; ";
        appendEscaped(lbl, d.name);
        String v = String(gI2c.ain[ch], 2);
        if (d.unit[0]) { v += ' '; appendEscaped(v, d.unit); }
        v += " <span class='dim'>(" + String(gI2c.ainV[ch], 3) + " V)</span>";
        addRow(html, lbl.c_str(), v);
    }
    html += "</table></section>";
}

// Any network sensor slot configured (net_sensor.h)?
static bool netAnyOn()
{
    bool on = false;
    {
        NetGuard ng;
        for (int i = 0; i < NET_SLOTS && !on; i++) on = netOn(gCfg.net[i]);
    }
    return on;
}

// DEBUG guard for the web server task's 12 KB stack (httpd, plain and TLS) (step U: copies of table entries live off the stack, rf_table.h RfBox): with debug
// mode on, a big page that leaves less than 4 KB unused is logged with the lowest value seen so far.
struct StackGuard {
    const char* what;
    explicit StackGuard(const char* w) : what(w) {}
    ~StackGuard()
    {
        if (!gCfg.debugMode) return;
        const unsigned low = (unsigned)uxTaskGetStackHighWaterMark(nullptr);
        if (low < 4096) dbgSerial.printf("Web task: stack low point %u bytes after '%s'\n", low, what);
    }
};

// The version offered by the update check, for a page: escaped, a test version named as such.
static String updateVersionHtml(const char* up, bool test)
{
    String u;
    appendEscaped(u, up);
    return test ? TF(T_upd_test_version, u) : u;
}

void renderSetupApClose(HtmlOut& html, bool inSettings);

void handleStatusPage()
{
    const StationSnap stn = stSnap();
    StackGuard stackGuard("status page");
    JsonDocument doc(psramJsonAllocator());
    buildJsonPayload(doc);

    HtmlOut html(server, 200);
    pageStart(html, T(T_c_status), "/status", 30);
    html += "<p class='sub'>"; html += TF(T_st_sub, FIRMWARE_VERSION); html += "</p>";
    if (gCfg.updateCheckEn) {   // a newer firmware (update check): on top, with its notes and the way to install it
        char up[24]; bool test; wxUpdateAvailable(up, sizeof(up), &test);
        if (up[0]) {
            char notes[GH_NOTES_LEN]; wxUpdateNotes(notes, sizeof(notes));
            html += "<div class='banner okb'><b>"; html += TF(T_st_fw_banner, updateVersionHtml(up, test)); html += "</b>";
            if (notes[0]) { html += " &middot; <a href='"; html += notes; html += "' target='_blank' rel='noopener'>"; html += T(T_upd_notes); html += "</a>"; }
            html += " &middot; <a href='/api/settings?tab=system'>"; html += T(T_upd_goto); html += "</a></div>";
        }
    }

    html += "<section><h4>"; html += T(T_st_measurements); html += "</h4><table>";
    bool srcSet = rfTableOn();
    for (int g = 0; g < SV_COUNT; g++) srcSet |= strcmp(gCfg.stationRef[g], "auto") != 0;
    if (srcSet) {   // which sensor feeds each value (settings "Value sources")
        const TextId names[SV_COUNT] = { T_st_src_temp, T_st_src_wind, T_st_src_rain, T_st_src_uv, T_st_src_light, T_st_src_pressure, T_st_src_hum };
        const int order[SV_COUNT] = { SV_TEMP, SV_HUM, SV_WIND, SV_RAIN, SV_UV, SV_LIGHT, SV_PRESS };   // as the page always showed them
        String v = "<div class='srcl'>";   // one source per line: name | source
        for (int k = 0; k < SV_COUNT; k++) {
            const int g = order[k];
            v += String("<span class='dim'>") + T(names[g]) + "</span><span>" + srcStatusText(g) + "</span>";
        }
        v += "</div>";
        if (stn.rfBatteryLow) v += String("<b>") + T(T_st_wireless_battery_low) + "</b>";
        addRow(html, T(T_st_sources), v);
    }
    if (!recordsAvailable()) addRow(html, T(T_set_rec_col), String("<b>") + T(T_st_records_off) + "</b>");   // records.h: no memory at start
    if (configMigrationNotes()[0]) {   // the one-time conversion of the 4.0.x value sources left something out (config_migrate.h)
        String n = configMigrationNotes();
        n.trim(); n.replace("\n", "; ");
        addRow(html, T(T_st_sources), "<span class='dim'>" + TF(T_st_src_migrated, n) + "</span>");
    }
    if (srcActive(SV_WIND)) {
        addRow(html, T(T_st_wind_direction),     String(doc["windDirDeg"].as<int>()) + "&deg;" +
                                           (doc["windDirText"].is<const char*>() ? " (" + trCompass(doc["windDirText"].as<const char*>()) + ")" : String()));
        addRow(html, T(T_st_wind_speed),         String(doc["windSpeed"].as<float>(), 1) + " " + doc["windUnit"].as<const char*>());
        addRow(html, T(T_st_wind_gust),          String(doc["windGust"].as<float>(),  1) + " " + doc["windUnit"].as<const char*>());
    }
    if (srcActive(SV_RAIN)) {
        bool dailyValid;
        float dailyMm = wxDailyRainMm(dailyValid);
        addRow(html, T(T_st_rain_rate),          String(doc["rainRate"].as<float>(), 2)       + " " + doc["rainRateUnit"].as<const char*>());
        addRow(html, T(T_st_rain_this_cycle),  String(doc["rain"].as<float>(), 2)           + " " + doc["rainUnit"].as<const char*>());
        addRow(html, T(T_st_rain_today),         String(rainForOutput(dailyMm, gCfg), 2) + " " + rainUnitLabel(gCfg) +
                                           (dailyValid ? "" : T(T_st_clock_not_synced_yet)));
        addRow(html, T(T_st_rain_last_hour_24_h), String(doc["rain1h"].as<float>(), 2) + " / " + String(doc["rain24h"].as<float>(), 2) +
                                           " " + doc["rainUnit"].as<const char*>());
        if (doc["rainYesterday"].is<float>())
            addRow(html, T(T_st_rain_yesterday), String(doc["rainYesterday"].as<float>(), 2) + " " + doc["rainUnit"].as<const char*>());
        if (doc["rainWeek"].is<float>())
            addRow(html, T(T_st_rain_this_week_month_year), String(doc["rainWeek"].as<float>(), 2) + " / " +
                   String(doc["rainMonth"].as<float>(), 2) + " / " + String(doc["rainYear"].as<float>(), 2) + " " +
                   doc["rainUnit"].as<const char*>() + (gCfg.rainPersist ? "" : T(T_st_ram_only_lost_on_power)));
        else
            addRow(html, T(T_st_rain_this_week_month_year), T(T_st_after_the_first_clock_sync));
        addRow(html, T(T_st_rain_since_start),   String(doc["rainSinceStart"].as<float>(), 2) + " " + doc["rainUnit"].as<const char*>());
        if (doc["lastRain"].is<const char*>()) {
            String lr = doc["lastRain"].as<const char*>();
            int y, mo, d, h, mi;
            if (sscanf(lr.c_str(), "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) == 5) {
                // UTC string: no TZ (mktime() would read it on this task)
                const int64_t t = (int64_t)ymdDayNumber(y * 10000 + mo * 100 + d) * 86400 + h * 3600 + mi * 60;
                long ageMin = (long)(((int64_t)time(nullptr) - t) / 60);
                addRow(html, T(T_st_last_rain), ageMin < 60   ? TF(T_st_ago_min, String(ageMin)) :
                                                ageMin < 2880 ? TF(T_st_ago_hours, String(ageMin / 60)) :
                                                                TF(T_st_ago_days, String(ageMin / 1440)));
            }
        }
    }
    if (stn.tempValid)
        addRow(html, T(T_st_temperature),        String(doc["temp"].as<float>(), 1) + "&deg;" + doc["tempUnit"].as<const char*>());
    if (stn.humValid)
        addRow(html, T(T_st_humidity),           String(doc["humidityPct"].as<float>(), 1) + " %");
    if (stn.pressValid)
        addRow(html, T(T_st_pressure_absolute),String(doc["pressureAbs"].as<float>(), 1) + " " + doc["pressureUnit"].as<const char*>());
    if (stn.qnhValid) {   // the qnh field may have another input than the station pressure (station_derived.h)
        addRow(html, TF(T_st_pressure_qnh, srcPressSeaName()), String(doc["pressureQnh"].as<float>(), 1) + " " + doc["pressureUnit"].as<const char*>());
        if (doc["pressureTrend3h"].is<float>()) {
            float d3 = doc["pressureTrend3h"].as<float>();
            addRow(html, T(T_st_pressure_tendency_3_h), String(d3 >= 0 ? "+" : "") + String(d3, gCfg.unitSystem == 1 ? 2 : 1) + " " +
                   doc["pressureUnit"].as<const char*>() + " &middot; " + trDerived(doc["pressureTendency"].as<const char*>()) +
                   " &middot; " + TF(T_st_trend, String("<b>") + trDerived(doc["weatherTrend"].as<const char*>()) + "</b>"));
        } else {
            addRow(html, T(T_st_pressure_tendency_3_h), T(T_st_available_3_h_after_start));
        }
    } else if (stn.pressValid && !altitudeKnown(gCfg.altitudeM)) {   // no altitude entered: say why there is no sea-level pressure
        addRow(html, TF(T_st_pressure_qnh, srcPressSeaName()), T(T_wz_sum_alt_unset));
    }
    if (doc["dewPoint"].is<float>())
        addRow(html, T(T_st_dew_point),          String(doc["dewPoint"].as<float>(), 1) + "&deg;" + doc["tempUnit"].as<const char*>());
    if (doc["vpd"].is<float>())
        addRow(html, T(T_st_vapour_pressure_deficit), String(doc["vpd"].as<float>(), 2) + " kPa");
    if (doc["absHumidity"].is<float>())
        addRow(html, T(T_st_abs_humidity), String(doc["absHumidity"].as<float>(), 1) + " g/m&sup3;");
    if (doc["et0Rate"].is<float>()) {
        const bool in = gCfg.unitSystem == 1;
        String v = String(doc["et0Rate"].as<float>(), in ? 3 : 2) + " " + doc["et0RateUnit"].as<const char*>();
        if (doc["et0Today"].is<float>())
            v += " <span class='dim'>&middot; " + TF(T_st_today, String(doc["et0Today"].as<float>(), in ? 2 : 1) + " " + doc["et0Unit"].as<const char*>()) + "</span>";
        addRow(html, T(T_st_et0), v);
    }
    if (doc["feelsLike"].is<float>()) {
        DerivedNow dn;
        derivedNow(dn, stn.base.windSpeedMs, stn.base.windDirDeg);
        addRow(html, T(T_st_feels_like),         String(doc["feelsLike"].as<float>(), 1) + "&deg;" + doc["tempUnit"].as<const char*>() +
               (dn.windChill ? T(T_st_wind_chill) : dn.heatIndex ? T(T_st_heat_index) : ""));
    }
    if (doc["tempTrend1h"].is<float>()) {
        float t1 = doc["tempTrend1h"].as<float>();
        addRow(html, T(T_st_temperature_trend_1_h), String(t1 >= 0 ? "+" : "") + String(t1, 1) + " K" +
               (gCfg.unitSystem == 1 ? " <span class='dim'>(&deg;F)</span>" : ""));
    }
    if (doc["cloudBase"].is<long>())
        addRow(html, T(T_st_cloud_base),         String(doc["cloudBase"].as<long>()) + " " + doc["cloudBaseUnit"].as<const char*>() +
               " <span class='dim'>(" + T(T_st_above_station) + ")</span>");
    if (doc["sunshineTodayMin"].is<long>()) {
        long m = doc["sunshineTodayMin"].as<long>();
        String v = TF(T_st_h_min, String(m / 60), String(m % 60));
        if (doc["sunshineYesterdayMin"].is<long>()) {
            long y = doc["sunshineYesterdayMin"].as<long>();
            v += " <span class='dim'>&middot; " + TF(T_st_yesterday, TF(T_st_h_min, String(y / 60), String(y % 60))) + "</span>";
        }
        addRow(html, T(T_st_sunshine_today), v);
    }
    if (doc["warnings"].is<JsonObject>()) {
        JsonObject w = doc["warnings"];
        String v;
        if (w["frost"])  { v += T(T_st_warn_frost);  v += ' '; }
        if (w["fog"])    { v += T(T_st_warn_fog);    v += ' '; }
        if (w["sultry"]) { v += T(T_st_warn_sultry); v += ' '; }
        if (v.length()) addRow(html, T(T_st_warnings), "<b>" + v + "</b>");
    }
    if (gCfg.lipoEn) {   // below 2.5 V: no battery connected, running from USB
        const float bv = doc["batteryVolt"].as<float>();
        addRow(html, T(T_st_battery), bv < BATTERY_PRESENT_V ? String(T(T_st_usb_power)) : String(bv, 3) + " V");
    }
    if (stn.uvFromRadio()) addRow(html, T(T_st_uv_index), String(stn.uvIndex, 1));
    {   // light and solar radiation; a value computed from the other with "lx per W/m2" (Settings -> Values) says so
        const String factor = String(gCfg.sunLuxFactor10 > 0 ? gCfg.sunLuxFactor10 / 10.0f : RF_DAVIS_LUX_PER_WM2, 1);
        if (stn.lightValid) {
            String v = String((long)lroundf(stn.lightLux)) + " lx";
            if (srcLightLuxFromSolar()) v = "&asymp; " + v + " (" + TF(T_st_from_solar, factor) + ")";
            addRow(html, T(T_st_illuminance), v);
        }
        float wm2;
        bool fromLux;
        if (srcLightSolar(wm2, &fromLux)) {
            if (fromLux && stn.lightValid) wm2 = stn.lightLux / (gCfg.sunLuxFactor10 / 10.0f);   // from the illuminance row above
            String v = String((long)lroundf(wm2)) + " W/m&sup2;";
            if (fromLux) v = "&asymp; " + v + " (" + TF(T_st_from_lux, factor) + ")";
            addRow(html, T(T_st_solar_radiation), v);
        }
    }
    if (ioFull() && stn.uvBoard) {
        if (doc["uvSensorVolts"].is<float>())
            addRow(html, T(T_st_uv_sensor_voltage), String(doc["uvSensorVolts"].as<float>(), 3) + " V");
        addRow(html, T(T_st_uv_index_calibration), gIo.uvIndexCalibrated ? T(T_st_calibrated) : T(T_st_not_calibrated));
        if (doc["uvIndex"].is<float>())
            addRow(html, T(T_st_uv_index), String(doc["uvIndex"].as<float>(), 2));
    }
    if (ioFull() && gCfg.wind2Mode && gIo.wind2Valid) {
        const char* wu = windSpeedUnitLabel(gCfg);
        if (ioWind2DirActive()) addRow(html, T(T_st_wind_2_direction), String(gIo.wind2DirDeg) + "&deg;");
        addRow(html, T(T_st_wind_2_speed), String(windSpeedForOutput(gIo.wind2SpeedMs, gCfg), 1) + " " + wu);
        addRow(html, T(T_st_wind_2_gust),  String(windSpeedForOutput(gIo.wind2GustMs,  gCfg), 1) + " " + wu);
    }
    if (ioFull() && ioAuxAinActive()) addRow(html, T(T_st_aux_analog_input), String(gIo.auxAinV, 3) + " V");
    if (ioFull() && gCfg.auxPulseEn && !gCfg.wind2Mode) addRow(html, T(T_st_aux_pulses), TF(T_st_aux_pulses_val, String(gIo.auxPulsesCycle),
                                          String(gIo.auxPulsesTotal)));
    html += "</table></section>";

    if (ioFull() && (gCfg.heaterMode || gCfg.fanMode || gCfg.tachoEn)) {
        const TextId modeText[] = { T_c_off, T_c_on, T_c_auto };
        html += "<section><h4>"; html += T(T_st_outputs); html += "</h4><table>";
        if (gCfg.heaterMode)
            addStateRow(html, gIo.heaterOn ? "ok" : "off", T(T_st_heater_j12),
                        (gIo.heaterOn ? TF(T_st_on_pct, String(gIo.heaterDuty)) : String(T(T_c_off))) +
                        " &middot; " + TF(T_st_mode, T(modeText[constrain((int)gCfg.heaterMode, 0, 2)])));
        if (gCfg.fanMode || gCfg.tachoEn) {
            String d = gIo.fanOn ? TF(T_st_on_pct, String(gIo.fanDuty)) : String(T(T_c_off));
            d += " &middot; " + TF(T_st_mode, T(modeText[constrain((int)gCfg.fanMode, 0, 2)]));
            if (gCfg.tachoEn) d += " &middot; " + String((int)lroundf(gIo.fanRpm)) + " rpm";
            addStateRow(html, gIo.fanStalled ? "bad" : (gIo.fanOn ? "ok" : "off"), T(T_st_fan_j13),
                        gIo.fanStalled ? d + " &middot; <b>" + T(T_st_no_tacho) + "</b>" : d);
        }
        if (gIo.battLockout)
            addStateRow(html, "warn", T(T_st_battery_lockout), TF(T_st_outputs_held, String(gCfg.outMinBattDv / 10.0f, 1)));
        html += "</table></section>";
    }

    if (ioFull() && gCfg.veDirectEn) {
        static const struct { int cs; TextId text; } csText[] = {
            { 0, T_cs_off }, { 2, T_cs_fault }, { 3, T_cs_bulk }, { 4, T_cs_absorption }, { 5, T_cs_float }, { 7, T_cs_equalize },
            { 245, T_cs_starting }, { 247, T_cs_auto_eq }, { 252, T_cs_external } };
        const VeDirectValues& ve = gIo.ve;
        html += "<section><h4>Victron VE.Direct</h4><table>";
        if (!gIo.veValid) {
            addStateRow(html, "bad", T(T_st_connection), T(T_st_no_valid_data_check_the));
        } else {
            if (!isnan(ve.battV)) addRow(html, T(T_st_battery_voltage), String(ve.battV, 2) + " V");
            if (!isnan(ve.battA)) addRow(html, T(T_st_battery_current), String(ve.battA, 2) + " A");
            if (!isnan(ve.socPct)) addRow(html, T(T_st_state_of_charge), String(ve.socPct, 1) + " %");
            if (!isnan(ve.loadA))  addRow(html, T(T_st_load_output_current), String(ve.loadA, 2) + " A");
            if (!isnan(ve.pvV))   addRow(html, T(T_st_pv_voltage), String(ve.pvV, 2) + " V");
            if (!isnan(ve.pvW))   addRow(html, T(T_st_pv_power), String(ve.pvW, 0) + " W");
            if (!isnan(ve.yieldTodayKwh)) addRow(html, T(T_st_yield_today), String(ve.yieldTodayKwh, 2) + " kWh");
            if (ve.chargeState >= 0) {
                String t = String(ve.chargeState);
                for (const auto& c : csText) if (c.cs == ve.chargeState) { t = T(c.text); break; }
                addRow(html, T(T_st_charge_state), t);
            }
            if (ve.error >= 0)
                addStateRow(html, ve.error ? "bad" : "ok", T(T_st_error), ve.error ? TF(T_st_code, String(ve.error)) : String(T(T_c_none)));
        }
        html += "</table></section>";
    }

    html += "<section><h4>"; html += T(T_st_connections); html += "</h4><table>";
    const String disabled = String("<span class='dim'>") + T(T_c_disabled) + "</span>";
    const OutStatus* os = outSnapshotForWebTask();   // send status per output (out_status.h)
    const char* fmtName = gCfg.payloadFormat ? T(T_st_binary) : "CayenneLPP";
    if (!gCfg.loraEn)            addStateRow(html, "off", "LoRaWAN", disabled);
    else if (davisLoraPaused())  addStateRow(html, "warn", "LoRaWAN", T(T_st_lorawan_paused_davis_mode_the));
    else if (!loraReady())      addStateRow(html, "warn", "LoRaWAN", T(T_st_not_joined_automatic_retries_measurem) + outStatusLine(os[OUT_LORAWAN]));
    else if (sendFailCount == 0 && lastPayloadDropped[0])
        addStateRow(html, "warn", "LoRaWAN", TF(T_st_uplinks_ok, fmtName) + " &middot; " + TF(T_st_left_out, lastPayloadDropped) + outStatusLine(os[OUT_LORAWAN]));
    else if (sendFailCount == 0) addStateRow(html, "ok",  "LoRaWAN", TF(T_st_uplinks_ok, fmtName) + outStatusLine(os[OUT_LORAWAN]));
    else                         addStateRow(html, "bad", "LoRaWAN", TF(T_st_send_failures, String(sendFailCount)) + outStatusLine(os[OUT_LORAWAN]));

    if (!gCfg.wifiEn) {
        addStateRow(html, "off", "WiFi", disabled);
    } else if (wifiIsConnected()) {
        String d;
        appendEscaped(d, WiFi.SSID().c_str());
        char host[HOSTNAME_MAX_LEN + 1];
        deviceHostname(host, sizeof(host));   // DHCP and mDNS name
        char mac[18];
        deviceMac(mac, sizeof(mac));
        d += " &middot; " + WiFi.localIP().toString() + " &middot; " + String(host) + ".local &middot; " +
             String(WiFi.RSSI()) + " dBm &middot; MAC " + mac;
        addStateRow(html, "ok", "WiFi", d);
    } else {
        const ConnErr we = wifiLastConnectError();
        char mac[18];
        deviceMac(mac, sizeof(mac));   // for the router's MAC filter / client list, the reason it may refuse the node
        addStateRow(html, "bad", "WiFi", String(T(T_st_disconnected)) + " &middot; MAC " + mac +
                    (we.kind != CE_NONE ? "<br><small>" + connErrHtml(we, WiFi.SSID().c_str()) + "</small>" : String()));
    }

    {   // own access point (wifi_ap.h) and its join QR code
        ApStatus ap;
        apStatus(ap);
        if (ap.mode != AP_OFF) {
            String ssid;
            appendEscaped(ssid, ap.ssid);
            if (ap.passInvalid) addStateRow(html, "bad", T(T_st_ap), ssid + " &middot; " + T(T_st_ap_no_pass));
            else if (ap.active) addStateRow(html, "ok", T(T_st_ap), TF(T_st_ap_on, ssid, String(ap.channel), String(ap.clients), String(AP_MAX_CLIENTS)));
            else if (ap.mode == AP_ALWAYS) addStateRow(html, "warn", T(T_st_ap), ssid + " &middot; " + T(T_st_not_running));
            else addStateRow(html, "off", T(T_st_ap), ssid + " &middot; " + T(T_st_ap_standby));
            struct Work { char text[WIFI_QR_TEXT_MAX]; QrCode q; };   // ~630 bytes: PSRAM, not internal RAM or the handler's stack
            std::unique_ptr<Work, void (*)(void*)> w((Work*)heap_caps_malloc(sizeof(Work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
            // the QR carries the Wi-Fi password in clear: only for visitors already on the AP (the status page is public in the LAN)
            if (w && requestOnAp() && apQrText(w->text, sizeof(w->text)) && qrEncode((const uint8_t*)w->text, strlen(w->text), QR_ECC_M, w->q)) {
                String svg = "<div style='width:180px;max-width:100%'>";
                qrSvg(w->q, [](const char* piece, void* arg) { *(String*)arg += piece; }, &svg);
                svg += "</div>";
                html += "<tr><td>"; html += T(T_st_ap_qr); html += "</td><td>"; html += svg; html += "</td></tr>";
            }
        }
    }

    if (apSetupActive()) {   // the setup access point (PRG 3 s, first start): open, and the way to close it
        String v = T(T_st_setup_ap_open);
        addStateRow(html, "warn", T(T_st_setup_ap), v);
        html += "<tr><td></td><td>"; renderSetupApClose(html, false); html += "</td></tr>";
    }

    {   // HTTPS (https_cert.h): only once enabled - then running, or why not
        HttpsStatus hs;
        httpsStatus(hs);
        if (hs.state != HTTPS_OFF) addStateRow(html, hs.state == HTTPS_RUNNING ? "ok" : "bad", "HTTPS", httpsStatusText(hs));
    }

    if (!gCfg.mqttEn) {
        addStateRow(html, "off", "MQTT", disabled);
    } else {
        String d;
        appendEscaped(d, gCfg.mqttHost);
        d += ":" + String(gCfg.mqttPort);
        addStateRow(html, mqttIsConnected() ? "ok" : "bad", "MQTT",
                    String(T(mqttIsConnected() ? T_st_connected : T_st_disconnected)) + " &middot; " + d + outStatusLine(os[OUT_MQTT]));
        if (!gCfg.haDiscEn)
            addStateRow(html, "off", T(T_st_ha_discovery), disabled);
        else if (os[OUT_HA].hasOk || os[OUT_HA].hasErr)
            addStateRow(html, os[OUT_HA].fails ? "bad" : "ok", T(T_st_ha_discovery), outStatusLine(os[OUT_HA]).substring(4));
    }

    addLoxoneRow(html);
    addSyslogRow(html);

    {   // clock and its time source (time_sync.h)
        struct tm lt;
        TimeSyncStatus ts;
        timeSyncStatus(ts);
        if (localTimeNow(lt) && ts.source != TSRC_NONE) {
            char buf[40];
            strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S %Z", &lt);
            addStateRow(html, ts.fresh ? "ok" : "warn", T(T_st_clock),
                        TF(ts.fresh ? T_st_clock_from : T_st_clock_stale, buf, timeSourceText(ts.source), agoSeconds(ts.ageSec)));
        } else {
            addStateRow(html, "warn", T(T_st_clock), T(T_st_clock_waiting));
        }
    }
    html += "</table></section>";

    html += "<section><h4>"; html += T(T_st_weather_networks); html += "</h4><table>";
    addWeatherNetworkRows(html);
    {   // custom uploads (custom_upload.h)
        for (int i = 0; i < CUSTOM_UPLOADS; i++) {
            customUploadLock();
            const bool on = customUploads()[i].url[0] != '\0';
            customUploadUnlock();
            if (!on) continue;
            const OutStatus& o = os[OUT_CUSTOM_FIRST + i];
            const String line = outStatusLine(o);
            addStateRow(html, o.fails ? "bad" : (o.hasOk ? "ok" : "warn"), TF(T_cu_url, String(i + 1)).c_str(),
                        line.length() ? line.substring(4) : String(T(T_st_nothing_sent_yet)));
        }
    }
    if (gCfg.wifiEn && gCfg.influxEn && gCfg.influxUrl[0]) {   // InfluxDB push + backfill queue (influx_queue.h)
        const OutStatus& o = os[OUT_INFLUX];
        InfluxBacklogStatus ib;
        influxBacklogStatus(ib);
        const String line = outStatusLine(o);
        String d = line.length() ? line.substring(4) : String(T(T_st_nothing_sent_yet));
        const char* cls = o.fails ? "bad" : (o.hasOk ? "ok" : "warn");
        if (ib.active && ib.pushes > 1) {   // 1 = the push being sent normally
            int64_t e;
            const String age = (ib.oldestEpoch && epochNow(e) && e >= (int64_t)ib.oldestEpoch)
                               ? agoSeconds((unsigned long)(e - ib.oldestEpoch)) : String("?");
            d += "<br><small>" + TF(T_st_influx_backlog, String(ib.pushes), String((ib.bytes + 1023) / 1024),
                                    String(ib.capacity / 1024), age) + "</small>";
            if (!o.fails) cls = "warn";
        }
        if (ib.active && (ib.droppedFull || ib.droppedRejected))
            d += "<br><small>" + TF(T_st_influx_dropped, String(ib.droppedFull), String(ib.droppedRejected)) + "</small>";
        if (!ib.active) d += "<br><small>" + String(T(T_st_influx_no_queue)) + "</small>";
        addStateRow(html, cls, "InfluxDB", d);
    }
    {   // WeeWX archive records (weewx_out.h)
        WeewxStatus w;
        weewxStatus(w);
        if (w.on) {
            int64_t e;
            const bool now = epochNow(e);
            auto age = [&](uint32_t ts) { return now && e >= (int64_t)ts ? agoSeconds((unsigned long)(e - ts)) : String("?"); };
            String d;
            const char* cls = "ok";
            if (!w.clockOk) { d = T(T_st_weewx_clock); cls = "warn"; }
            else if (!w.records && !w.newestTs) d = TF(T_st_weewx_first, String((unsigned)w.plan.intervalMin));
            else d = TF(T_st_weewx_records, String(w.records)) + " &middot; " + TF(T_st_weewx_span, age(w.oldestTs), age(w.newestTs));
            if (w.flash) d += "<br><small>" + TF(T_st_weewx_flash_on, String((unsigned)w.store.files)) + "</small>";
            else if (w.persist && w.flashFailed) { d += "<br><small>" + String(T(T_st_weewx_flash_failed)) + "</small>"; cls = "warn"; }
            if (!w.ring) { d += "<br><small>" + String(T(T_st_weewx_no_ring)) + "</small>"; cls = "warn"; }
            if (w.dropped || w.lost || w.store.writeErrors)
                d += "<br><small>" + TF(T_st_weewx_dropped, String(w.dropped), String(w.lost), String(w.store.writeErrors)) + "</small>";
            if (w.store.writeErrors) cls = "warn";
            addStateRow(html, cls, "WeeWX", d);
        }
    }
    html += "</table></section>";

    {   // alarms (alarms.h): active rules and the channels' send status
        std::unique_ptr<AlarmRule[]> rules(new (std::nothrow) AlarmRule[ALARM_RULES]);
        std::unique_ptr<AlarmState[]> st(new (std::nothrow) AlarmState[ALARM_RULES]);
        std::unique_ptr<AlarmChannels> ch(new (std::nothrow) AlarmChannels());
        if (rules && st && ch) {
            alarmsSnapshot(rules.get(), st.get());
            alarmsLock();
            *ch = alarmsChannels();
            alarmsUnlock();
            int defined = 0;
            for (int i = 0; i < ALARM_RULES; i++) defined += rules[i].src != AS_OFF;
            if (defined) {
                html += "<section id='alarms'><h4>"; html += T(T_st_alarms); html += "</h4><table>";
                int active = 0;
                for (int i = 0; i < ALARM_RULES; i++) {
                    if (!st[i].active) continue;
                    active++;
                    String name;
                    appendEscaped(name, rules[i].name[0] ? rules[i].name : alarmSrcKey(rules[i].src));
                    addStateRow(html, rules[i].priority >= 4 ? "bad" : "warn", name.c_str(),
                                TF(T_st_al_active, agoSeconds(alarmClockSec() - st[i].since)));
                }
                if (!active) addStateRow(html, "ok", T(T_st_alarms), TF(T_st_al_none, String(defined)));
                const bool conf[4] = { ch->ntfyTopic[0] != 0, ch->poToken[0] && ch->poUser[0], ch->tgToken[0] && ch->tgChat[0], ch->whUrl[0] != 0 };
                static const char* const names[4] = { "ntfy", "Pushover", "Telegram", "Webhook" };
                for (int c = 0; c < 4; c++) {
                    if (!conf[c]) continue;
                    const OutStatus& o = os[OUT_NOTIFY_FIRST + c];
                    const String line = outStatusLine(o);
                    addStateRow(html, o.fails ? "bad" : (o.hasOk ? "ok" : "off"), names[c],
                                line.length() ? line.substring(4) : String(T(T_st_nothing_sent_yet)));
                }
                html += "</table></section>";
            }
        }
    }

    if (gCfg.loraEn) {
        html += "<section><h4>LoRaWAN</h4><table>";
        const LoraDiag& ld = gLoraDiag;
        if (!ld.haveUplink) {
            addRow(html, T(T_st_uplinks), T(T_st_none_since_start));
        } else {
            // DR0-5 = SF12-SF7 at 125 kHz in EU868 and the other 1-channel-plan
            // regions; US915/AU915 use a different table, show the DR only there.
            String dr = "DR" + String(ld.dataRate);
            bool euLike = strncmp(gCfg.region, "US", 2) != 0 && strncmp(gCfg.region, "AU", 2) != 0;
            if (euLike && ld.dataRate <= 5) dr += " (SF" + String(12 - ld.dataRate) + ")";
            dr += " &middot; " + String(ld.freqMHz, 1) + " MHz &middot; " + String(ld.txPowerDbm) + " dBm";
            if (gBoard.fem != FEM_NONE)
                dr += " <span class='dim'>(SX1262 " + String(femChipPowerDbm(ld.txPowerDbm, gBoard.fem)) + " dBm + " +
                      femName(gBoard.fem) + " PA)</span>";
            addRow(html, T(T_st_last_uplink), dr);
            unsigned long cfgMs = (unsigned long)gCfg.uplinkIntervalSec * 1000UL;
            if (ld.intervalMs > cfgMs)
                addRow(html, T(T_st_uplink_interval), TF(T_st_uplink_stretched, String(ld.intervalMs / 1000), String(gCfg.uplinkIntervalSec),
                                                         T(gCfg.lwNet == LWNET_OWN ? T_st_lw_limit_duty : T_st_lw_limit_ttn)));
            if (ld.budgetDeferrals) addRow(html, T(T_st_lw_budget_deferred), String((unsigned long)ld.budgetDeferrals));
            char addr[12];
            snprintf(addr, sizeof(addr), "%08lX", (unsigned long)ld.devAddr);
            addRow(html, T(T_st_device_address_fcnt_up), String(addr) + " &middot; " + String(ld.fCntUp));
        }
        if (ld.haveDownlink) {
            addRow(html, T(T_st_last_downlink), agoText(ld.lastDownlinkMs) + " &middot; RSSI " + String(ld.lastDlRssi, 0) + " dBm &middot; SNR " +
                                          String(ld.lastDlSnr, 1) + " dB");
        } else {
            addRow(html, T(T_st_last_downlink), T(T_st_none_since_start));
        }
        if (ld.rejoinThreshold)
            addRow(html, T(T_st_uplinks_without_downlink), String(ld.uplinksWithoutDownlink) + " / " + String(ld.rejoinThreshold) +
                   " <span class='dim'>(" + T(T_st_rejoin_limit) + ")</span>");
        addRow(html, T(T_st_rejoins_since_start), String(ld.rejoins));
        {   // DeviceTimeReq (time_sync.h)
            TimeSyncStatus ts;
            timeSyncStatus(ts);
            String v = ts.loraAnswered ? TF(T_st_lora_time_last, agoSeconds(ts.loraAnswerAgeSec)) : String(T(T_st_lora_time_none));
            if (ts.loraNextSec == 0)     v += " &middot; " + TF(T_st_lora_time_next, T(T_st_lora_time_with_uplink));
            else if (ts.loraNextSec > 0) v += " &middot; " + TF(T_st_lora_time_next, inSeconds((unsigned long)ts.loraNextSec));
            else if (loraReady() && ts.fresh && ts.source < TSRC_LORAWAN)
                v += " &middot; " + TF(T_st_lora_time_not_needed, timeSourceText(ts.source));
            addRow(html, T(T_st_lora_time), v);
        }
        html += "</table></section>";
    }

    addBoardSensorsBox(html, doc);

    // the sensor table (rf_sensors.h): radio sensors in the wireless box, network
    // sensors (REST / MQTT / TTN) in their own box; ★ numbers are the same in both
    // computed groups (computed.h) are no radio sensors: their own box lists the values
    bool radioSeen = false, netSeen = false;
    rfForEach([&](int, const RfSensorReading& r) { (rfIsNetProto(r.proto) ? netSeen : radioSeen) = true; });
    const bool compBox = compOn();
    const bool netBox = rfTableOn() && (netSeen || netAnyOn());
    const bool radioBox = rfTableOn() && (gCfg.rfEn || radioSeen);
    // the sensors in the dashboard's order: ★ by number, then the others by radio ID (sources.h rfShownOrder)
    auto forEachShown = [&](const std::function<void(int, const RfSensorReading&)>& f) {
        int order[RF_MAX_SENSORS];
        const int n = rfShownOrder(order, RF_MAX_SENSORS);
        RfBox box;
        for (int k = 0; k < n; k++) if (rfRead(order[k], *box)) f(order[k], *box);
    };
    auto sensorRow = [&](int i, const RfSensorReading& r) {
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)r.id);
        unsigned long ago = (millis() - r.lastMs) / 1000;
        bool gone = (r.staleMask & RF_VAL_ANY) && ago < rfFreshMs(r) / 1000;   // millis() wrapped
        const String agoV = gone ? "&gt;" + agoSeconds(rfFreshMs(r) / 1000) : agoSeconds(ago);
        String v = rfNoRadio(r.proto) && r.proto != RF_PROTO_TTN && r.proto != RF_PROTO_LINK ? agoV : TF(T_st_age_rssi, agoV, String(r.rssi, 0));   // a network sensor has no signal, except TTN's (its last uplink at the best gateway)
        if (!r.batteryOk) v += String(" &middot; <b>") + T(T_st_battery_low) + "</b>";
        if (r.batteryLevel != 0xFF) v += " &middot; " + TF(T_st_battery_level, String(r.batteryLevel));
        // the values: the pool's (value_read.h vrdPeek(): a stale one with its mark); the entry adds receiver state and diagnostics
        float x[VK_COUNT];
        bool has[VK_COUNT], fr[VK_COUNT];
        for (int k = 0; k < VK_COUNT; k++) has[k] = vrdPeek(r.id, RF_KEYS[k].key, x[k], fr[k]);
        if (has[VK_BATTV]) v += " &middot; " + String(x[VK_BATTV], 2) + " V";
        if (rfStateOf(r.id) == RF_STATE_MINE) {   // reception watchdog (reception_window.h), ★ radio sensors
            const ReceptionVerdict rx = rfReceptionOf(r);
            if (rx.known) v += " &middot; " + TF(T_st_reception, String(rx.percent));
            if (rx.poor)  v += String(" &middot; <b class='warnt'>&#9888; ") + T(T_st_reception_poor) + "</b>";
            if (rx.idCollision)   // two transmitters on this radio ID (reception_window.h)
                v += String(" &middot; <b class='warnt'>&#9888; ") + T(T_st_id_collision) + "</b> " + T(T_st_id_collision_fix);
        }
        auto stale = [&fr](VrdKey k) { return fr[k] ? String() : String(T(T_st_stale)); };
        if (has[VK_TEMP])  v += " &middot; " + String(temperatureForOutput(x[VK_TEMP], gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg) + stale(VK_TEMP);
        if (has[VK_HUM])   v += " &middot; " + String((int)lroundf(x[VK_HUM])) + " %" + stale(VK_HUM);
        if (has[VK_WIND])  v += " &middot; " + TF(T_st_wind_gust_v, String(windSpeedForOutput(x[VK_WIND], gCfg), 1),
                                String(windSpeedForOutput(has[VK_GUST] ? x[VK_GUST] : x[VK_WIND], gCfg), 1)) + " " + windSpeedUnitLabel(gCfg) +
                                " &middot; " + trCompass(windDirText((int)lroundf(x[VK_DIR]))) + " " +
                                String((int)lroundf(x[VK_DIR])) + "&deg;" + stale(VK_WIND);
        RfSensorStats rst;   // ★: views of the counters, else the RAM statistics (rf_sensors.h)
        rfSensorStats(r, rst);
        if (has[VK_RAIN]) {
            const int dec = gCfg.unitSystem == 1 ? 2 : 1;
            const String ru = String(" ") + rainUnitLabel(gCfg);
            if (rst.hasRainToday) v += " &middot; " + TF(T_st_rf_rain_today, String(rainForOutput(rst.rainTodayMm, gCfg), dec) + ru);
            if (rst.hasRain1h) v += " &middot; " + TF(T_st_rain_1h, String(rainForOutput(rst.rain1hMm, gCfg), dec) + ru);
            v += " &middot; <span class='dim'>" + TF(T_st_rain_total, String(rainForOutput(x[VK_RAIN], gCfg), 1) + ru) + "</span>" + stale(VK_RAIN);
        }
        if (has[VK_UV])    v += " &middot; UV " + String(x[VK_UV], 1) + stale(VK_UV);
        if (has[VK_LUX])   v += " &middot; " + String((long)lroundf(x[VK_LUX])) + " lx" + stale(VK_LUX);
        if (has[VK_MOIST]) v += " &middot; " + TF(T_st_soil_moisture, String((int)lroundf(x[VK_MOIST])));
        if (has[VK_SOLAR]) v += " &middot; " + TF(T_st_solar, String((long)lroundf(x[VK_SOLAR])));
        if (has[VK_SUPERCAP]) v += " &middot; " + TF(T_st_supercap, String(x[VK_SUPERCAP], 1));
        if (has[VK_STRIKES]) {   // strikes from the counter's increments; the counter itself only as diagnostic
            if (rst.hasStrikesToday) v += " &middot; " + TF(T_st_strikes_today, String(rst.strikesToday));
            if (rst.hasStrikes1h) v += " &middot; " + TF(T_st_strikes_1h, String(rst.strikes1h));
            if (rst.hasLastStrike) {
                time_t tt = (time_t)rst.lastStrike;
                struct tm lt; localTimeOf(tt, lt);
                char hm[8]; strftime(hm, sizeof(hm), "%H:%M", &lt);
                v += " &middot; " + TF(T_st_last_strike, hm);
            }
            if (has[VK_LIGHTNING_KM]) v += " &middot; " + TF(T_st_storm_km, String((int)lroundf(x[VK_LIGHTNING_KM])));
            v += " &middot; <span class='dim'>" + TF(T_st_lightning_count, String((int)lroundf(x[VK_STRIKES]))) + "</span>";
        }
        if (has[VK_PRESS]) v += " &middot; " + String(pressureForOutput(x[VK_PRESS], gCfg), gCfg.unitSystem == 1 ? 2 : 1) +
                                " " + pressureUnitLabel(gCfg);
        if (has[VK_PM25])  v += " &middot; PM2.5 " + String(x[VK_PM25], 1) + " &micro;g/m&sup3;";
        if (has[VK_PM10])  v += String(" &middot; PM10 ") + (r.pm10Estimated ? String(T(T_st_est)) + " " : String()) + String(x[VK_PM10], 1) + " &micro;g/m&sup3;";
        if (has[VK_PM1])   v += " &middot; PM1 " + String(x[VK_PM1], 1) + " &micro;g/m&sup3;";
        if (has[VK_PM4])   v += " &middot; PM4 " + String(x[VK_PM4], 1) + " &micro;g/m&sup3;";
        if (has[VK_CO2])   v += " &middot; CO&#8322; " + String((long)lroundf(x[VK_CO2])) + " ppm";
        if (r.extPower)    v += String(" &middot; ") + T(T_st_usb_powered);
        if (r.hasLeak)     v += String(" &middot; ") + (r.leak ? String("<b>") + T(T_st_leak) + "</b>" : String(T(T_st_dry))) + " (" +
                                TF(r.leakHighSensitivity ? T_st_leak_raw_high : T_st_leak_raw_low, String(r.leakRaw)) + ")";
        if (has[VK_LEAF])  v += " &middot; " + TF(T_st_leaf_wetness, String((int)lroundf(x[VK_LEAF])));
        if (has[VK_EC])    v += " &middot; EC " + String((long)lroundf(x[VK_EC])) + " &micro;S/cm";
        if (has[VK_DIST])  v += " &middot; " + TF(T_st_distance, String((long)lroundf(x[VK_DIST])));
        if (r.hasHeatCount)    v += " &middot; <span class='dim'>" + TF(T_st_heat_count, String(r.heatCount), String(r.heatRaw)) + "</span>";
        String kind = r.proto == RF_PROTO_BRESSER ? TF(T_st_type_n, String(r.type)) : String(rfProtoName(r.proto));
        if (r.model)   kind += String(" ") + r.model;
        if (r.channel) kind += " ch " + String(r.channel);
        const RfLabel lb = rfLabelOf(r.id);   // ★: the name, else the custom ID; received only: its name if set
        const int star = rfStateOf(r.id) == RF_STATE_MINE ? lsMinePosBySourceId(r.id) : -1;
        String label = star >= 0 ? "&#9733;" + String(star + 1) + " " : String();   // "★2 Garten · ID ..."
        const char* shown = lb.mine() ? lb.shown() : lb.displayName;
        if (shown[0]) { appendEscaped(label, shown); label += " &middot; "; }
        uint32_t eco;
        String ecoText;
        if (r.proto == RF_PROTO_FINEOFFSET && rfEcowittId(r.id, eco)) { char e[8]; snprintf(e, sizeof(e), "%lX", (unsigned long)eco); ecoText = TF(T_st_ecowitt_id, e); }
        addRow(html, label + "ID " + id + ecoText + " (" + kind + ")", v + rfQuickActions(r.id));
    };
    auto haRow = [&]() {
        if (gCfg.mqttEn && !rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {
            size_t listed = lsMineIdList().size();
            if (listed)
                addRow(html, T(T_st_home_assistant), TF(T_st_ha_devices, String((unsigned)listed)));
            else
                addRow(html, T(T_st_home_assistant), T(T_st_no_device_per_wireless_sensor));
        }
    };
    if (radioBox) {   // 868 / 915 MHz reception
        html += "<section id='rfsensors'><h4>"; html += T(T_st_wireless_box); html += "</h4><table>";
        if (gCfg.rfEn) addRow(html, T(T_set_rf_band), rfBandName(gCfg.rfBand));
        if (!gCfg.rfEn) addRow(html, T(T_st_receiver), T(T_st_wireless_sensors_are_off));
        else if (rfDavisMode(gCfg.rfEn, gCfg.rfProto))
            addStateRow(html, gDavisDiag.running ? "ok" : "bad", T(T_st_receiver), T(T_st_davis_exclusive_mode_see_the));
        else if (rfSensorsReceiving())
            addStateRow(html, "ok", T(T_st_receiver), TF(gCfg.loraEn ? T_st_listening_lora : T_st_listening, rfSensorsListening()) +
                        " &middot; " + TF(T_st_packets_since_start, String(rfSensorsPacketsTotal())) +
                        (rfSensorsScheduled() ? String(" &middot; ") + TF(T_st_rf_scheduled, String(rfSensorsScheduled())) : String()));
        else if (rfSensorsLastError() == 0)   // LoRaWAN uses the chip right now (uplink + receive windows)
            addStateRow(html, "ok", T(T_st_receiver), String(T(gCfg.loraEn ? T_st_paused_for_a_lorawan_uplink : T_st_starting)) + " &middot; " +
                        TF(T_st_packets_since_start, String(rfSensorsPacketsTotal())));
        else
            addStateRow(html, "bad", T(T_st_receiver), TF(T_st_not_receiving, String(rfSensorsLastError())));
        {   // radio-clock time sent by a WH31 with a time receiver (family 0x52)
            RfRadioClock rc;
            if (rfRadioClock(rc)) {
                char v[64];
                snprintf(v, sizeof(v), "%04u-%02u-%02u %02u:%02u:%02u &middot; ID %02X &middot; ", rc.year, rc.month, rc.day,
                         rc.hour, rc.minute, rc.second, rc.stationId);
                addRow(html, T(T_st_rf_clock), String(v) + TF(T_st_rf_clock_ago, String((millis() - rc.rxMs) / 60000UL)));
            }
        }
        if (gCfg.rfEn) {   // the radio plan (rf_plan.h)
            const bool davisMode = rfDavisMode(gCfg.rfEn, gCfg.rfProto);
            addRow(html, T(T_st_rp_title), davisMode ? String(T(T_st_rp_davis)) : radioPlanUsesText());
            if (!davisMode) addRow(html, T(T_st_rpw_title), radioPlanWaitsText());
        }
        if (!gCfg.rfEn) {
        } else if (gCfg.rfProto == RF_PROTO_DAVIS)
            addRow(html, T(T_st_sensor_type), rfSensorTypeText(gCfg.rfProto));
        else if (gCfg.rfProto == RF_PROTO_AUTO) {
            addStateRow(html, "warn", T(T_st_sensor_type), T(lsMineCount() ? T_st_auto_searching_mine : T_st_auto_searching));
            addAutoSearchRows(html);   // candidates so far (rf_autosearch.h)
        } else if (rfSensorsDetectedProto())
            addStateRow(html, rfAutoLockedWeak() ? "warn" : "ok", T(T_st_sensor_type),
                        TF(T_st_detected_type, rfSensorTypeText(rfSensorsDetectedProto())) +
                        " <span class='dim'>(" + T(T_st_auto_saved) + ")</span>" +
                        (rfAutoLockedWeak() ? String(" &middot; <b>") + T(T_st_auto_weak) + "</b>" : String()));
        else
            addRow(html, T(T_st_sensor_type), rfSensorTypeText(gCfg.rfProto));
        forEachShown([&](int i, const RfSensorReading& r) { if (!rfNoRadio(r.proto)) sensorRow(i, r); });
        {
            int hidden = rfHiddenInRange(millis());
            if (hidden)
                addRow(html, T(T_st_hidden_sensors), TF(T_st_hidden_in_range, String(hidden)));
        }
        if (!radioSeen && gCfg.rfEn) addRow(html, T(T_st_sensors), T(T_st_none_received_yet_bresser_sensors));
        haRow();
        addRfTraceStatusRow(html);
        html += "</table></section>";
        if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) addDavisBox(html);
    }
    if (netBox) {   // REST / MQTT / TTN (net_sensor.h)
        html += "<section id='netsensors'><h4>"; html += T(T_set_net); html += "</h4><table>";
        forEachShown([&](int i, const RfSensorReading& r) { if (rfIsNetProto(r.proto)) sensorRow(i, r); });
        addNetStatusRows(html);
        if (!radioBox) haRow();
        html += "</table></section>";
    }
    if (compBox) {   // computed values (computed.h): per group its values with the current number or the reason there is none
        html += "<section id='compsensors'><h4>"; html += T(T_cs_title); html += "</h4><table>";
        addComputedStatusRows(html);
        if (!radioBox && !netBox) haRow();
        html += "</table></section>";
    }

    if (vsActive()) {   // virtual sensors (vsensor.h): own box next to the wireless sensors
        html += "<section id='vsensors'><h4>"; html += T(T_set_vs); html += "</h4><table>";
        uint8_t mac[6];
        vsNodeMac(mac);
        for (int i = 0; i < VS_SLOTS; i++) {
            const VsSlotCfg c = vsSlotRead(i);
            if (!c.enabled || c.type == VS_OFF) continue;
            const VsSlotStatus s = gVsStatus[i];
            char id[12];
            snprintf(id, sizeof(id), "%08lX", (unsigned long)vsSlotTableId(c, i, mac));
            String v = String(VS_TYPES[c.type].model) + " " + id + " &middot; " + String(VS_TYPES[c.type].kbps, 3) + " kbit/s &middot; ";
            if (vsIdReceived(c, i)) {   // a real sensor in range has this ID
                v += "<span style='color:var(--warn)'>&#9888; "; v += T(T_st_vs_id_taken); v += "</span> &middot; ";
            }
            v += s.sent ? TF(T_st_vs_sent, String((unsigned long)s.sent), agoText(s.lastTxMs))
                            : String(T(T_st_vs_never));
            if (s.skipBudget || s.skipBusy || s.skipMissing || s.deferDavis) {
                v += " <span class='dim'>(";
                if (s.skipBudget || s.skipBusy || s.skipMissing)
                    v += TF(T_st_vs_skipped, String((unsigned long)s.skipBudget), String((unsigned long)s.skipBusy),
                            String((unsigned long)s.skipMissing));
                if (s.deferDavis) {
                    if (s.skipBudget || s.skipBusy || s.skipMissing) v += ", ";
                    v += TF(T_st_vs_deferred_davis, String((unsigned long)s.deferDavis));
                }
                if (s.lastError) { v += ", "; v += s.lastError; }
                v += ")</span>";
            }
            addRow(html, TF(T_set_vs_slot, String(i + 1)), v);
        }
        addRow(html, T(T_st_vs_airtime), TF(T_st_vs_airtime_val, String(gVsBandLastHourMs / 1000.0f, 1), String(VS_BAND_BUDGET_MS / 1000)));
        if (rfDavisMode(gCfg.rfEn, gCfg.rfProto))   // frames in the gaps after Davis packets (vs_run.h)
            addRow(html, T(T_st_vs_davis_gap), TF(T_st_vs_davis_gap_val, String((unsigned long)gVsDavisGapFrames),
                                                   String((unsigned long)((gVsDavisGapMaxUs + 999) / 1000))));
        html += "</table></section>";
    }

    if (gCfg.linkTxEn) {   // UWN-Link send (uwn_link.h)
        html += "<section id='uwnlink'><h4>"; html += T(T_st_ul_tx_title); html += "</h4><table>";
        const UlTxStatus u = ulTxStatus();
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)u.linkId);
        String v;
        if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) v = String("<b class='warnt'>") + T(T_st_ul_davis) + "</b>";
        else if (!ulKeyValid(gCfg.linkTxKey)) v = String("<b class='warnt'>") + T(T_st_ul_no_key) + "</b>";
        else if (u.usedUp) v = String("<b class='warnt'>") + T(T_st_ul_used_up) + "</b>";
        else {
            v = TF(T_st_ul_tx, id, String("SF") + String(gCfg.linkTxSf) + ", " + String(ulPowerOutDbm(gCfg.linkTxDbm)) + " dBm", String((unsigned long)u.sent),
                   u.sent ? agoText(u.lastSentMs) : String("-"));
            v += " &middot; " + TF(T_st_ul_tx_air, String((unsigned long)u.counter), String(u.airLastHourMs / 1000.0f, 1), String(UL_BAND_BUDGET_MS / 1000));
            if (u.skippedBudget || u.skippedBusy || u.skippedLate || u.failed) {
                v += " &middot; <span class='dim'>" + TF(T_st_ul_tx_skipped, String((unsigned long)u.skippedBudget), String((unsigned long)u.skippedBusy), String((unsigned long)u.skippedLate), String((unsigned long)u.failed));
                if (u.lastError) { v += " ("; v += u.lastError; v += ")"; }
                v += "</span>";
            }
        }
        addRow(html, T(T_set_ul_en), v);
        html += "</table></section>";
    }

    html += "<section><h4>"; html += T(T_st_device); html += "</h4><table>";
    if (gCfg.debugMode) addRow(html, T(T_st_measurement_cycle), String(doc["cycle"].as<int>()));
    addRow(html, T(T_st_next_measurement_in), String(doc["nextCycleInSec"].as<uint32_t>()) + " s");
    {
        String b = "Heltec WiFi LoRa 32 V4";
        b += gBoard.fem == FEM_KCT8103L ? ".3 (KCT8103L front end)" : ".2 (GC1109 front end)";
        b += " <span class='dim'>(" + TF(T_st_board_detected, String(gBoard.flashBytes >> 20)) + ")</span>";
        addRow(html, T(T_st_board), b);
    }
    if (boardPcbAllowed())
        addRow(html, T(T_st_pcb_revision), String(T(boardPcbFull() ? T_st_v4_full_detected : T_st_v4_light_detected)) +
                                           " &middot; " + T(T_st_v4_sockets));
    else
        addRow(html, "PCB",            T(T_st_heltec_v4_wireless_build_only));
    {   // air sensors and their pins (heltec_board.h bmePinSelect): "SHT4x 0x44 (°C, %) · BMP390 0x77 (hPa) · BME280 0x76 (spare)"
        int sda, scl;
        bool oldWiring;
        sensorsAirBus(sda, scl, oldWiring);
        AirMask mask = 0; uint8_t addr;
        for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, addr)) mask |= airBit((AirChip)i);
        String v;
        for (int i = 0; i < AIR_CHIP_COUNT; i++) {
            if (!sensorsAirChip((AirChip)i, addr)) continue;
            char a[24];
            snprintf(a, sizeof(a), "%s 0x%02X", airChipName((AirChip)i), addr);
            if (v.length()) v += " &middot; ";
            v += a;
            const bool th = airThChip(mask) == i, p = airPressChip(mask) == i, lx = airLightChip(mask) == i;
            v += " <span class='dim'>(";
            if (th) v += "&deg;C, %";
            if (th && p) v += ", ";
            if (p) v += "hPa";
            if (lx) v += "lx";
            const AirChip ac = (AirChip)i;
            const char* own = ac == AIR_MLX90614 ? "&deg;C, %" : ac == AIR_SCD41 ? "ppm" : ac == AIR_ADS1115 ? "V" :
                              (airPowerChip(mask) == i) ? "V, A, W" : nullptr;
            if (own) { if (th || p || lx) v += ", "; v += own; }
            if (!th && !p && !lx && !own) v += T(T_st_air_spare);
            v += ")</span>";
        }
        if (!mask) v = T(T_st_not_detected);
        v += " <span class='dim'>(GPIO" + String(sda) + "/" + String(scl) + " SDA/SCL)</span>";
        if (oldWiring) { v += " &middot; <b class='warnt'>&#9888; "; v += T(T_st_bme_old_pins); v += "</b>"; }
        addRow(html, T(T_st_air_sensors), v);
    }
    if (gnssActive()) {   // GNSS module (gnss.h)
        GnssStatus g;
        gnssStatus(g);
        String v;
        if (!g.seen) v = TF(T_st_gnss_searching, String((unsigned long)g.baud));
        else if (!g.fix) v = TF(T_st_gnss_nofix, String((unsigned)g.sats)) + " <span class='dim'>(" + String((unsigned long)g.baud) + " baud)</span>";
        else v = TF(T_st_gnss_fix, String((unsigned)g.sats), String(g.hdop, 1)) + " <span class='dim'>(" + String((unsigned long)g.baud) + " baud)</span>";
        if (g.pps) { v += " &middot; "; v += T(T_st_gnss_pps); }
        addRow(html, T(T_st_gnss), v);
        if (g.posOk) {
            String p = String(g.lat, 5) + ", " + String(g.lon, 5);
            if (g.altOk) p += " &middot; " + String(g.altM, 0) + " m";
            addRow(html, T(T_st_gnss_pos), p);
        }
        addRow(html, T(T_st_gnss_time), g.timeUsed ? agoSeconds(g.timeAgeSec) + " <span class='dim'>(" + T(g.timePps ? T_st_gnss_pps : T_st_gnss_nmea) + ")</span>"
                                                   : String(T(T_st_gnss_time_none)));
    }
    addRow(html, T(T_st_cpu_temperature),    String(doc["cpuTemp"].as<float>(), 1) + "&deg;" + doc["cpuTempUnit"].as<const char*>() +
                                       " <span class='dim'>(" + T(T_st_chip_above) + ")</span>");
    addRow(html, T(T_st_uptime),             durationText((uint32_t)(esp_timer_get_time() / 1000000)));   // 64-bit timer like /api/info (millis() wraps after 49.7 days)
    if (gCfg.updateCheckEn) {
        char st[64]; wxUpdateStatus(st, sizeof(st));
        char up[24]; bool test; wxUpdateAvailable(up, sizeof(up), &test);
        String v;
        if (up[0]) {
            v = "<b>" + TF(T_st_available, updateVersionHtml(up, test)) + "</b> &middot; <a href='/api/settings?tab=system'>" + T(T_ota_title) + "</a>";
        }
        else       v = updateStatusText(st);
        addRow(html, T(T_st_firmware_update), v);
    }
    if (gRollbackFrom[0]) {   // the bootloader dropped a new image that did not survive its start (main.cpp rollbackBoot)
        String v; appendEscaped(v, gRollbackFrom);
        addRow(html, T(T_st_firmware_update), "<b>" + TF(T_st_rollback, v) + "</b>");
    }
    {   // reset history (reset_history.h): the last restart, the ones before, the last crash
        const ResetHistory& h = resetHistory();
        addRow(html, T(T_st_last_restart), h.count ? resetRecordText(h.rec[0]) : String(gResetReason));
        if (h.count > 1) {
            String v = "<details><summary>"; v += TF(T_st_restarts_n, String(h.count - 1)); v += "</summary>";
            for (int i = 1; i < h.count; i++) { if (i > 1) v += "<br>"; v += resetRecordText(h.rec[i]); }
            v += "</details>";
            addRow(html, T(T_st_restarts), v);
        }
        if (h.lastCrash.valid) addRow(html, T(T_st_last_crash), crashSummaryText(h.lastCrash));
    }
    addRow(html, T(T_st_free_heap),          TF(T_st_heap, String((float)internalFree() / 1024.0f, 1),
                                       String((float)internalMinFree() / 1024.0f, 1)) + " &middot; " +
                                       TF(T_st_heap_largest, String((float)internalLargest() / 1024.0f, 1)));
    if (psramActive())                      // V4: PSRAM in use (psram.h)
        addRow(html, T(T_st_psram), TF(T_st_psram_val, String((unsigned)(psramTotal() / 1024)), String((unsigned)(psramFree() / 1024))));
    else if (gBoard.psramCap > 0)           // on the chip but not started: the boot log says why
        addRow(html, T(T_st_psram), TF(T_st_psram_failed, String(gBoard.psramCap == PSRAM_CAP_8MB ? 8 : 2)));
    {   // storage users: the WeeWX ring in the PSRAM, the `files` partition while mounted
        WeewxStatus w;
        weewxStatus(w);
        if (w.ring)
            addRow(html, T(T_st_weewx_ring), TF(T_st_weewx_ring_val, String((unsigned)((w.ringUsed + 1023) / 1024)),
                                                String((unsigned)(w.ringCap / 1024)), String(w.records), String((unsigned)w.plan.ramDays)));
        if (w.flash)
            addRow(html, T(T_st_files), TF(T_st_files_weewx, String((unsigned)((w.store.bytes + 1023) / 1024)), String((unsigned)w.store.files))
                                        + " &middot; " + TF(T_st_files_free, String((unsigned)((w.store.fsTotal - w.store.fsUsed) / 1024)),
                                                            String((unsigned)(w.store.fsTotal / 1024))));
    }
    {   // stack never used per task (api_info.h): near 0 = close to a stack overflow
        String v;
        static const char* const tasks[][2] = { { "Loop", "loopTask" }, { "Web", "httpd" }, { "Upload", "wxUpload" } };
        for (const auto& t : tasks) {
            const int f = hostOrDeviceStackFree(t[1]);
            if (f < 0) continue;
            if (v.length()) v += " &middot; ";
            v += String(t[0]) + " " + String((float)f / 1024.0f, 1) + " KiB";
        }
        if (v.length()) addRow(html, T(T_st_stack_free), v);
    }
    html += "</table></section>";

    html += "<p class='dim'><a href='/api/data'>"; html += T(T_st_raw_json); html += "</a></p></body></html>";
    html.finish();
}

// Gates both viewing and saving the settings page behind HTTP Digest Auth
// (browser's built-in login prompt) using the admin password configured via
// the setup (wizard / settings). Digest rather than Basic: the settings page can change
// LoRaWAN keys and MQTT credentials, and Basic would put the password on
// the (unencrypted) network in plain text with every request. No password
// set at all -> access is refused outright rather than prompting for one
// that can never match.
// TODO 70 (setup_wizard.h): this start was a power-on, and the node runs less than 15 min - the password step is open
static bool wizardPasswordWindowNow()
{
    static const bool powerOn = esp_reset_reason() == ESP_RST_POWERON;
    return wizardPasswordWindow(gCfg, powerOn, millis());
}

// The same for the setup access point of a set-up node (PRG held 3 s): the phone's captive-portal window cannot show the Digest
// dialog, so the login there is the password form (/setup/login), and this cookie stands for it - only for requests over the
// setup access point and only while it runs (requireAuth()). New for every opening of it, gone with every restart.
char apSession[24] = "";    // "wnAp=<16 hex digits>", "" = none
static bool apSessionWas = false;   // the setup access point ran at the last check: a new opening gets a new session
static String wizardLoginPage(const String& next, bool wrong, bool settings = false);

// A request over the setup access point while it runs (PRG held 3 s, or a new node's first start)
static bool requestOnSetupAp() { return apSetupActive() && requestOnAp(); }

bool requireAuth()
{
    if (gCfg.webAdminPass[0] == '\0') {
        server.send(403, "text/plain; charset=utf-8", TF(T_st_forbidden_no_admin_password_configure, String(WIZ_PW_STEP)));
        return false;
    }
    if (apSetupActive() != apSessionWas) { apSessionWas = apSetupActive(); apSession[0] = '\0'; }   // opened or closed: none yet
    if (requestOnSetupAp()) {
        if (apSession[0] && cookieHas(server.header("Cookie").c_str(), apSession)) return true;
        if (server.authenticate("admin", gCfg.webAdminPass)) return true;   // a browser that shows the dialog
        // the dialog, and behind it the password form: a phone's captive-portal window shows only the form
        const String next = server.method() == HTTP_GET ? String(server.rawUri()) : String("/api/settings?tab=system");
        server.requestAuthentication(DIGEST_AUTH, "WeatherNode settings", wizardLoginPage(next, false, true).c_str());
        return false;
    }
    if (!server.authenticate("admin", gCfg.webAdminPass)) {
        server.requestAuthentication(DIGEST_AUTH, "WeatherNode settings");
        return false;
    }
    return true;
}

// CSRF guard for state-changing POSTs. The browser re-sends cached Digest
// credentials with any request to the node, so a foreign web page could
// otherwise submit the settings form for a logged-in user. Browsers mark
// the page a form was sent from in Origin (or at least Referer): its host
// must be the one the request is addressed to (Host). Requests carrying
// neither header (curl, scripts) are allowed - they carry no browser-cached
// credentials. "Origin: null" (sandboxed/privacy contexts) is refused.
// The setup wizard and what it posts: open while no admin password is set
// and the setup is not done (a new node in its own network - the wizard's
// password step closes it), else the normal Digest login (setup_wizard.h).
// The browser that set the admin password in the open wizard (step 2) finishes the wizard without a login: the phone's
// captive-portal window shows no login dialog (it would end in a bare 401). Random per setup, only for the wizard's own
// routes (POL_WIZARD, /setup), gone at "Finish" / "Later" (handleSetupDone) and with every restart.
char wizSession[24] = "";   // "wnWiz=<16 hex digits>", "" = none

static String wizardLoginPage(const String& next, bool wrong, bool settings)
{
    const char* title = T(settings ? T_ap_login_title : T_wz_login_title);   // settings: over the setup access point (PRG)
    String h;
    h.reserve(900);
    h += "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
         "<title>"; h += title; h += "</title><style>body{font-family:system-ui,sans-serif;max-width:26rem;margin:2rem auto;padding:0 1rem}"
         "input{width:100%;box-sizing:border-box;padding:0.6rem;font-size:1.1rem;margin:0.4rem 0 0.8rem}button{padding:0.6rem 1.2rem;font-size:1.1rem}"
         ".bad{color:#c33}</style></head><body><h2>"; h += title; h += "</h2>";
    if (wrong) { h += "<p class='bad'>"; h += T(T_wz_login_wrong); h += "</p>"; }
    h += "<form method='POST' action='/setup/login'><input type='hidden' name='next' value='";
    appendEscaped(h, next.c_str());
    h += "'><label>"; h += T(T_set_admin_password); h += " (admin)<input type='password' name='pw' autocomplete='current-password' autofocus></label>"
         "<button type='submit'>"; h += T(T_wz_login_btn); h += "</button></form></body></html>";
    return h;
}

bool requireWizardAuth(int step = 0)
{
    if (wizSession[0] && !gCfg.setupDone && cookieHas(server.header("Cookie").c_str(), wizSession)) return true;
    if (wizardOpenAccess(gCfg) || (step == WIZ_PW_STEP && wizardPasswordWindowNow())) {   // no login: only by the node's IP address or host name (DNS rebinding)
        char host[HOSTNAME_MAX_LEN + 1];
        deviceHostname(host, sizeof(host));
        if (wizardHostAllowed(server.hostHeader().c_str(), host)) return true;
        server.send(403, "text/plain; charset=utf-8", TF(T_st_open_by_ip, String(host)));
        return false;
    }
    if (!gCfg.setupDone && gCfg.webAdminPass[0] && !server.authenticate("admin", gCfg.webAdminPass)) {
        // the wizard with a password set: the login dialog, and as the page behind it a password form (a phone's
        // captive-portal window shows no dialog and forgets the session cookie when it is closed)
        server.requestAuthentication(DIGEST_AUTH, "WeatherNode settings", wizardLoginPage(step > 0 ? "/setup?step=" + String(step) : String("/setup"), false).c_str());
        return false;
    }
    return requireAuth();
}

bool sameOriginRequest()
{
    String src = server.header("Origin");
    if (src.isEmpty()) src = server.header("Referer");
    if (src.isEmpty()) return true;
    int start = src.indexOf("://");
    if (start < 0) return false;
    start += 3;
    int end = src.indexOf('/', start);
    String host = end < 0 ? src.substring(start) : src.substring(start, end);
    if (host.isEmpty() || !host.equalsIgnoreCase(server.hostHeader())) {
        dbgSerial.printf("Web: cross-site POST refused (from '%s', host '%s')\n", host.c_str(), server.hostHeader().c_str());
        return false;
    }
    return true;
}

bool requireSameOrigin()
{
    if (sameOriginRequest()) return true;
    server.send(403, "text/plain; charset=utf-8", T(T_st_forbidden_cross_site_request_open));
    return false;
}


// The tab row of the Log page (device log, radio trace, frequency probe, spectrum, I2C test, report): ?tab=log|trace|probe|i2c|report; the spectrum tab is the page /spectrum.
// The old anchors (#rftrace, #rfprobe) of earlier links lead to their tab.
static const struct { const char* id; TextId label; } LOG_TABS[] = {
    { "log", T_log_tab_log }, { "trace", T_st_radio_trace_short }, { "probe", T_pr_title }, { "spectrum", T_sp_title }, { "i2c", T_log_tab_i2c },
    { "report", T_log_tab_report },
};

static void addLogTabs(HtmlOut& html, const char* current, bool script)
{
    html += "<div class='tabs'>";
    for (const auto& t : LOG_TABS) {
        // the spectrum page (chart and waterfall) stays its own page, /spectrum
        html += !strcmp(t.id, "spectrum") ? "<a href='/spectrum" : "<a href='/api/log?tab="; if (strcmp(t.id, "spectrum")) html += t.id;
        html += !strcmp(t.id, current) ? "' class='on'>" : "'>"; html += T(t.label); html += "</a>";
    }
    html += "</div>";
    if (script)
        html += "<script>(function(){var m={rftrace:'trace',rfprobe:'probe',i2c:'i2c'},t=m[location.hash.slice(1)];"
                "if(t&&t!=new URLSearchParams(location.search).get('tab'))location.replace('/api/log?tab='+t);})();</script>";
}

// Log page, tab I2C test: run, state, download (the sensor task does the test, sensors.cpp).
static void addI2cControls(HtmlOut& html)
{
    const I2cDiagState st = sensorsI2cDiagState();
    html += "<section><h4>"; html += T(T_log_tab_i2c); html += "</h4><p class='dim'>"; html += T(T_i2c_note); html += "</p><p>";
    if (st == I2C_DIAG_WAITING) html += String("<b>") + T(T_i2c_waiting) + "</b>";
    else if (st == I2C_DIAG_DONE) html += String("<b>") + T(T_i2c_done) + "</b> <a href='/api/i2c/diag?format=text'>" + T(T_i2c_download) + "</a>";
    else html += T(T_i2c_none);
    html += "</p><form method='POST' action='/api/i2c/diag'><input type='hidden' name='redirect' value='1'><button type='submit'>"; html += T(T_i2c_run);
    html += "</button></form></section>";
}

// Log page, tab Report for an issue: what is in it, the download (handleSupportReport).
static void addReportControls(HtmlOut& html)
{
    html += "<section><h4>"; html += T(T_log_tab_report); html += "</h4><p class='dim'>"; html += T(T_rep_note);
    html += "</p><form method='GET' action='/api/report'><button type='submit'>"; html += T(T_rep_download); html += "</button></form></section>";
}

void handleLogPage()
{
    const String tab = server.arg("tab");
    const char* cur = "log";
    for (const auto& t : LOG_TABS) if (tab == t.id && tab != "spectrum") cur = t.id;
    const bool i2c = !strcmp(cur, "i2c");
    HtmlOut html(server, 200);
    pageStart(html, T(T_log_title), "/api/log", i2c && sensorsI2cDiagState() == I2C_DIAG_WAITING ? 3 : 0);
    html += FPSTR(LOG_PAGE_STYLE);
    addLogTabs(html, cur, true);
    if (!strcmp(cur, "trace")) addRfTraceControls(html);
    else if (!strcmp(cur, "probe")) addRfProbeControls(html);
    else if (i2c) addI2cControls(html);
    else if (!strcmp(cur, "report")) addReportControls(html);
    if (strcmp(cur, "log")) { html += "</body></html>"; html.finish(); return; }
    html += "<h4>"; html += T(T_log_title); html += "</h4>";
    html += "<p class='sub'>"; html += T(T_log_intro); html += "</p>";
    html += "<button class='logbtn' id='toggle'>"; html += T(T_log_pause); html += "</button>";
    html += "<button class='logbtn' id='clear'>"; html += T(T_log_clear); html += "</button>";
    html += "<pre id='log'>"; html += T(T_log_loading); html += "</pre>";
    html += "<script>var L={pause:"; jsString(html, T(T_log_pause)); html += ",resume:"; jsString(html, T(T_log_resume));
    html += ",failed:"; jsString(html, T(T_log_failed)); html += "};</script>";
    html += FPSTR(LOG_PAGE_SCRIPT);
    html += "</body></html>";
    html.finish();
}

// POST /api/i2c/diag: the sensor task runs the I2C test at its next air measurement; GET: the last report as a text file.
void handleI2cDiagPost()
{
    sensorsI2cDiagRequest();
    if (server.hasArg("redirect")) {
        server.sendHeader("Location", "/api/log?tab=i2c");
        server.send(303, "text/plain", "see /api/log");
        return;
    }
    server.send(202, "application/json", "{\"ok\":true}");
}

void handleI2cDiagGet()
{
    const std::string report = sensorsI2cDiagReport();
    if (report.empty()) { server.send(404, "text/plain; charset=utf-8", T(T_i2c_none)); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-i2c-") + host + ".txt\"");
    server.send(200, "text/plain; charset=utf-8", report.c_str());
}

// Settings -> System, buttons "reset records" / "delete chart history" /
// "reset rain / sunshine statistics" / "reset AUX pulse total": what =
// records (today .. this year), recordsall (also all-time), history, rain,
// sunshine or aux.
// Done in the loop (records / history store), back to the System tab.
void handleSettingsReset()
{
    const String w = server.arg("what");
    if (w == "records" || w == "recordsall") recordsResetRequest(w == "recordsall");
    else if (w == "history") historyClearRequest();
    else if (w == "rain") rainStatsReset();
    else if (w == "sunshine") sunshineStatsReset();
    else if (w == "aux") cmdResetAuxPulses();
    else { server.send(400, "text/plain", "what: records, recordsall, history, rain, sunshine or aux"); return; }
    server.sendHeader("Location", "/api/settings?tab=system");
    server.send(303, "text/plain", "");
}

// Deliberate crash to test the crash report (reset_history.h): admin, same
// origin, and the typed word CRASH - never reachable by a stray click.
void handleCrashTest()
{
    if (server.arg("confirm") != "CRASH") { server.send(400, "text/plain; charset=utf-8", T(T_set_crash_test_bad)); return; }
    const bool hang = server.arg("kind") == "watchdog";
    dbgSerial.printf("Crash test requested (%s).\n", hang ? "watchdog" : "panic");
    crashTestRequest(hang ? CRASH_TEST_WATCHDOG : CRASH_TEST_PANIC);
    server.send(200, "text/plain; charset=utf-8", T(T_set_crash_test_started));
}

// The two resets (settings_reset.h): admin, same origin and a typed word -
// RESET for the settings, ERASE for everything. Done by the loop a second
// later, after this answer.
void handleSystemReset()
{
    const bool everything = server.arg("what") == "everything";
    if (server.arg("confirm") != (everything ? "ERASE" : "RESET")) {
        server.send(400, "text/plain; charset=utf-8", T(everything ? T_set_erase_all_bad : T_set_reset_settings_bad));
        return;
    }
    dbgSerial.printf("%s requested (web).\n", everything ? "Erase everything" : "Reset settings");
    if (!storageResetRequest(everything ? STORAGE_RESET_ERASE_EVERYTHING : STORAGE_RESET_SETTINGS)) {
        server.send(503, "text/plain; charset=utf-8", T(T_tr_err_alloc));
        return;
    }
    server.send(200, "text/plain; charset=utf-8", T(everything ? T_set_erase_all_started : T_set_reset_settings_started));
}

// The core dump of the last crash, as stored (raw: header + ELF + checksum).
// Admin only: it holds RAM contents (credentials among them).
void handleCoreDump()
{
    size_t addr, size;
    if (!resetHistoryCoreDump(addr, size)) { server.send(404, "text/plain; charset=utf-8", T(T_set_crash_none)); return; }
    constexpr size_t CHUNK = 4096;
    std::unique_ptr<uint8_t, void (*)(void*)> buf((uint8_t*)bigAlloc(CHUNK), free);
    if (!buf) { server.send(503, "text/plain", "low memory, try again"); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-coredump-") + host + "-" +
                                             resetHistory().lastCrash.elfSha + ".bin\"");
    server.setContentLength(size);
    server.send(200, "application/octet-stream", "");
    for (size_t off = 0; off < size; off += CHUNK) {
        const size_t n = size - off < CHUNK ? size - off : CHUNK;
        if (!resetHistoryCoreDumpRead(addr + off, buf.get(), n)) break;
        server.sendContent((const char*)buf.get(), n);
    }
}

// The running generated HTTPS certificate (PEM, public: every TLS handshake
// sends it anyway) - to trust it once on a PC / phone. Never the key.
// application/x-x509-ca-cert: iOS and Android offer to install it.
void handleHttpsCertificate()
{
    HttpsStatus hs;
    httpsStatus(hs);
    HttpsPem pem;
    if (hs.source != HTTPS_SOURCE_GENERATED || !httpsPemLoad(pem, HTTPS_PAIR_GENERATED) || !pem.certLen) {
        server.send(404, "text/plain; charset=utf-8", TF(T_c_not_found, server.uri()));
        return;
    }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    // a name that says what it is in the downloads folder: "Universal-Weather-Node-heltecv4-CA.crt"
    server.sendHeader("Content-Disposition", String("attachment; filename=\"Universal-Weather-Node-") + host + "-CA.crt\"");
    server.send(200, "application/x-x509-ca-cert", pem.cert);
}

// "Generate new certificate" (Settings -> System -> HTTPS): admin, same
// origin. webApiTask erases the generated pair and restarts the server a
// second after this answer; the start makes a new one for the current name
// and address.
void handleHttpsRegenerate()
{
    if (!gCfg.httpsEn) { server.send(409, "text/plain; charset=utf-8", T(T_set_https_regenerate_off)); return; }
    dbgSerial.println("Web: new HTTPS certificate requested.");
    httpsRegenerateAtMs = (millis() + 1000) | 1;
    HtmlOut html(server, 200);
    pageStart(html, T(T_c_settings), "/api/settings");
    html += "<div class='banner okb'>"; html += T(T_set_https_regenerate_started);
    html += " <a href='/api/settings?tab=system'>"; html += T(T_c_settings); html += "</a></div>"
            "<script>setTimeout(function(){location.href='/api/settings?tab=system';},8000);</script></body></html>";
    html.finish();
}

// The settings' wireless sensor table alone (live refresh, see handleSettingsGet()).
// GET /api/settings/hint?id=<text id>: the text of a long hint (hintMore) in the page language, for the script that opens it.
void handleSettingsHint()
{
    const long id = server.arg("id").toInt();
    if (id <= 0 || id >= (long)T_COUNT_) { server.send(404, "text/plain", "no such text"); return; }
    server.sendHeader("Cache-Control", "private, max-age=3600");
    server.send(200, "text/html; charset=utf-8", T((TextId)id));
}

// GET /api/settings/ui.js: the settings page's static scripts (value list, station selects, lazy selects, dashboard editor) as one cached
// file; the page links it with the firmware version and the size in the URL.
size_t settingsUiJsLen() { return sizeof(VALS_TABLE_JS) + sizeof(STATION_SELECT_JS) + sizeof(VALS_LAZY_JS) + sizeof(VIEWS_UI_JS) + sizeof(DASH_EDITOR_JS) + sizeof(OUT_TREE_JS) + sizeof(LW_CALC_JS) + sizeof(REC_UI_JS) + sizeof(FORM_UI_JS) - 9; }
void handleSettingsUiJs()
{
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.setContentLength(settingsUiJsLen());
    server.send(200, "application/javascript; charset=utf-8", "");
    server.sendContent(VALS_TABLE_JS, sizeof(VALS_TABLE_JS) - 1);
    server.sendContent(STATION_SELECT_JS, sizeof(STATION_SELECT_JS) - 1);
    server.sendContent(VALS_LAZY_JS, sizeof(VALS_LAZY_JS) - 1);
    server.sendContent(VIEWS_UI_JS, sizeof(VIEWS_UI_JS) - 1);   // after the lazy selects: its view selects follow them
    server.sendContent(DASH_EDITOR_JS, sizeof(DASH_EDITOR_JS) - 1);
    server.sendContent(OUT_TREE_JS, sizeof(OUT_TREE_JS) - 1);
    server.sendContent(LW_CALC_JS, sizeof(LW_CALC_JS) - 1);
    server.sendContent(REC_UI_JS, sizeof(REC_UI_JS) - 1);     // the records column of the value list (valsTable calls recCol)
    server.sendContent(FORM_UI_JS, sizeof(FORM_UI_JS) - 1);   // after the value list: valsTable calls its vhBack on DOMContentLoaded
}

void handleRfSensorTable()
{
    HtmlOut html(server, 200);
    addRfSensorTable(html);
    html.finish();
}

void handleLogRaw()
{
    // the whole ring (64 KB in the PSRAM), copied for sending
    const size_t cap = dbgSerial.capacity() + 1;
    std::unique_ptr<char[]> buf(new (std::nothrow) char[cap]);
    if (!buf) { server.send(503, "text/plain", "low memory, try again"); return; }
    const size_t n = dbgSerial.snapshot(buf.get(), cap);
    server.setContentLength(n);
    server.send(200, "text/plain; charset=utf-8", "");
    server.sendContent(buf.get(), n);
}

// Davis sniffer capture: now the radio trace (Davis mode starts
// one); same file as GET /api/rf/trace, shown inline.
void handleDavisLog()
{
    sendRfTraceFile(false);
}

// ---- Radio trace (rf_trace.h): status page rows, REST handlers ----
char rfTraceMessage[200] = "";   // result of the last start/stop (shown once on the status page)

String rfTraceFilterText(const RfTraceStatus& st)
{
    if (st.filter == RF_TRACE_PROBLEMS) return T(T_tr_only_problems);
    if (st.filter == RF_TRACE_ONE_ID) {
        char b[12];
        snprintf(b, sizeof(b), "%08lX", (unsigned long)st.filterId);
        return TF(T_tr_only_id, b);
    }
    return T(T_tr_all);
}

// State line (recording / finished, filter, progress, time left).
String rfTraceStateText(const RfTraceStatus& st)
{
    String v = st.running ? String("<b>") + T(T_tr_recording) + "</b>" : String(T(T_tr_finished));
    if (!st.running && st.stopReason[0]) {
        // the reasons rf_trace.cpp / this file set (English in the trace file)
        const char* r = !strcmp(st.stopReason, "time is up") ? T(T_tr_reason_time) :
                        !strcmp(st.stopReason, "stopped by the user") ? T(T_tr_reason_user) :
                        !strcmp(st.stopReason, "Davis mode left") ? T(T_tr_reason_davis) : nullptr;
        v += " (";
        if (r) v += r; else appendEscaped(v, st.stopReason);
        v += ")";
    }
    v += " &middot; " + rfTraceFilterText(st) + " &middot; " +
         TF(T_tr_progress, String(st.seen), String(st.recorded), String(st.usedBytes * 100UL / RF_TRACE_SIZE));
    if (st.overwrittenBytes) v += String(" (") + T(T_tr_overwritten) + ")";
    if (st.running) v += " &middot; " + (st.durationMs ? TF(T_tr_min_left, String((st.leftMs + 59999) / 60000))
                                                       : String(T(T_tr_until_stopped)) + (st.autoStarted ? String(" (") + T(T_tr_davis_mode) + ")" : String()));
    return v;
}

// A network sensor's address for the status page: the MQTT topic, or only
// the host of a URL (the rest may carry a token).
String netAddrText(const NetSlotCfg& c)
{
    String a;
    if (c.format == NET_FMT_TTN) {   // not secret: the IDs
        a = String(netTtnClusterKey(c.ttn.cluster)) + " / " + c.ttn.app + " / " + c.ttn.dev;
    } else if (c.type == NET_REST) {
        const char* h = strstr(c.addr, "://");
        h = h ? h + 3 : c.addr;
        const char* end = h + strcspn(h, "/?#");
        for (const char* at = h; at < end; at++) if (*at == '@') h = at + 1;   // user:password@
        a = String(h).substring(0, (unsigned)(end - h));
    } else {
        a = c.addr;
        if (netFormatPrefix(c.format)) a += "&hellip;";   // a prefix (plain / ESPHome)
    }
    String out;
    appendEscaped(out, a.c_str());
    return out;
}

// Status page: one row per network sensor (net_sensor.h) - what it listens to, how it goes.
void addNetStatusRows(HtmlOut& html)
{
    static const TextId errText[] = { T_st_net_never, T_st_net_err_http, T_st_net_err_json, T_st_net_err_values,
                                      T_st_net_err_refused, T_st_net_err_wait, T_st_net_err_tls, T_st_net_err_old };
    for (int i = 0; i < NET_SLOTS; i++) {
        std::unique_ptr<NetSlotCfg> c(new (std::nothrow) NetSlotCfg());
        if (!c) return;
        { NetGuard ng; *c = gCfg.net[i]; }
        if (!netOn(*c)) continue;
        const NetSlotStatus st = gNetStatus[i];
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)netSensorId(i));
        const bool ttn = c->format == NET_FMT_TTN;
        const bool link = c->type == NET_LINK;
        String v = String(link ? "UWN-Link " : c->type == NET_MQTT ? "MQTT " : ttn ? "TTN " : "REST ") + (link ? String("SF") + String(netLinkSf(*c)) : netAddrText(*c)) + " &middot; ";
        const bool esp = c->format == NET_FMT_ESPHOME && c->type == NET_MQTT;   // over REST the poll's errors tell what is wrong
        String pfx;   // ESPHome: the topic prefix in the messages
        if (esp) { appendEscaped(pfx, c->addr); while (pfx.endsWith("/")) pfx.remove(pfx.length() - 1); }
        if (st.received) v += TF(T_st_net_received, String((unsigned long)st.received), agoText(st.lastOkMs));
        else if (esp) v += "<b class='warnt'>" + TF(T_st_net_esp_never, pfx) + "</b>";
        else v += T(T_st_net_never);
        if (esp && st.avail == NET_AVAIL_ONLINE) { v += " &middot; "; v += T(T_st_net_esp_online); }
        else if (esp && st.avail == NET_AVAIL_OFFLINE) v += " &middot; <b class='warnt'>" + TF(T_st_net_esp_offline, pfx, agoText(st.availMs)) + "</b>";
        if (st.lastErr != NET_ERR_NONE && st.lastErr < sizeof(errText) / sizeof(errText[0])) {
            v += " &middot; <b class='warnt'>";
            v += st.lastErr == NET_ERR_HTTP ? (st.http.kind != CE_NONE ? connErrHtml(st.http) : TF(T_st_net_err_http, String(st.lastHttp)))
                                            : String(T(errText[st.lastErr]));
            v += "</b>";
        }
        if (link) {   // the far node's packets: its link ID, signal, counter, whether the interval is learned
            const UlRxStatus u = ulRxStatus(i);
            if (u.davis) v += " &middot; <b class='warnt'>" + String(T(T_st_ul_davis)) + "</b>";
            else if (!u.keyOk) v += " &middot; <b class='warnt'>" + String(T(T_st_ul_no_key)) + "</b>";
            else {
                char lid[12];
                snprintf(lid, sizeof(lid), "%08lX", (unsigned long)u.linkId);
                v += " &middot; " + (u.paired ? String("ID ") + lid : String(T(T_st_ul_rx_waiting)));
                if (u.lastPacketMs) v += " &middot; " + TF(T_st_ul_rx_signal, String(u.rssi), String(u.snr, 1), String((unsigned long)u.last), String((unsigned long)u.lost));
                v += " &middot; " + TF(T_st_ul_rx_fsk, String(u.fskSharePercent), String(u.fskMode == UL_FSK_START ? T(T_st_ul_rx_fsk_start) : u.fskMode == UL_FSK_RECOVER ? T(T_st_ul_rx_fsk_recover) : T(T_st_ul_rx_fsk_normal)));
                if (u.restarts) v += " &middot; " + TF(T_st_ul_rx_restarts, String((unsigned long)u.restarts));
                v += " &middot; " + (u.locked ? TF(T_st_ul_rx_locked, String((unsigned long)(u.periodMs / 1000))) : String(T(T_st_ul_rx_search)));
                if (u.sharePercent >= 0)
                    v += " &middot; " + TF(T_st_ul_rx_share, String(u.sharePercent), String(100 - u.sharePercent), String((RF_SCHED_EARLY_MS + u.widenMs) / 1000.0f, 1));
                if (u.badMic || u.replays || u.otherId)
                    v += " &middot; <b class='warnt'>" + TF(T_st_ul_rx_refused, String((unsigned long)u.badMic), String((unsigned long)u.replays), String((unsigned long)u.otherId)) + "</b>";
            }
        }
        if (ttn && st.gateways)   // the remote node's last uplink: signal at the best gateway
            v += " &middot; " + TF(T_st_net_ttn_signal, String(st.gateways), String(st.rssi), String(st.snr, 1));
        if (ttn && c->ttn.live) {   // the transport: MQTT live, or the storage (REST) while MQTT is down
            const NetLiveStatus ls = gNetLive[i];
            static const TextId liveErr[] = { T_st_net_never, T_st_net_live_err_tls, T_st_net_live_err_connect, T_st_net_live_err_timeout,
                                              T_st_net_live_err_credentials, T_st_net_live_err_unauthorized, T_st_net_live_err_server,
                                              T_st_net_live_err_lost, T_st_net_live_err_wait };
            if (ls.up) {
                v += " &middot; " + TF(T_st_net_live_up, agoText(ls.sinceMs), ls.lastMsgMs ? agoText(ls.lastMsgMs) : String(T(T_st_net_never)), String((unsigned long)ls.reconnects));
            } else if (ls.on) {
                v += " &middot; " + TF(T_st_net_live_down, String((unsigned long)ls.reconnects));
                if (ls.err != NLE_NONE && ls.err < sizeof(liveErr) / sizeof(liveErr[0])) { v += " <b class='warnt'>"; v += T(liveErr[ls.err]); v += "</b>"; }
            }
        }
        if (ttn && !netTtnCfgValid(*c)) { v += " &middot; <b class='warnt'>"; v += T(T_st_net_ttn_incomplete); v += "</b>"; }
        if (c->type == NET_MQTT && !(gCfg.wifiEn && gCfg.mqttEn)) { v += " &middot; <b class='warnt'>"; v += T(T_st_net_no_mqtt); v += "</b>"; }
        {   // what arrived (value pool): key value unit, older than the freshness window with its age
            int vs[VP_PER_OWNER];
            const int nv = vpOwnerSlots(netSensorId(i), vs, VP_PER_OWNER);
            String list;
            const unsigned long fresh = netFreshMs(*c);
            int shown = 0, more = 0;   // a node of this firmware as the source has ~70 values: the page lists the first dozen, the Values tab all
            for (int k = 0; k < nv; k++) {
                VpSample sm;
                char key[VP_KEY_LEN];
                if (!vpRead(vs[k], sm) || !sm.has || !vpKeyOf(vs[k], key)) continue;
                if (shown >= 12) { more++; continue; }
                shown++;
                char num[24];
                snprintf(num, sizeof(num), "%.4g", (double)sm.v);
                if (list.length()) list += " &middot; ";
                list += key;
                list += ' ';
                list += num;
                const unsigned long age = millis() - sm.atMs;
                if (age > fresh) list += " (" + TF(T_st_net_value_old, String(age / 60000UL)) + ")";
            }
            if (more) list += " &middot; " + TF(T_st_net_values_more, String(more));
            if (list.length()) v += "<br>" + list;
            if (st.valuesDropped) v += "<br>" + TF(T_st_net_values_dropped, String(st.valuesDropped));
        }
        String label;   // like the other sensors: its name, else its custom ID, then the radio-style ID
        { const RfLabel lb = rfLabelOf(netSensorId(i)); appendEscaped(label, lb.shown()); }
        addRow(html, label + " &middot; " + TF(T_set_net_slot, String(i + 1)) + " &middot; ID " + id, v);
    }
}

// Status page: one compact row; the controls live on the (password
// protected) log page, so a visitor sees no buttons that end in a login.
void addRfTraceStatusRow(HtmlOut& html)
{
    const RfTraceStatus st = rfTraceStatusNow();
    String v;
    if (st.allocated) v += rfTraceStateText(st) + "<br>";
    v += T(T_tr_on_log_page);
    addRow(html, T(T_st_radio_trace_short), v);
}

// Log page: the full radio trace controls (start / stop / download / discard).
void addRfTraceControls(HtmlOut& html)
{
    const RfTraceStatus st = rfTraceStatusNow();
    String v;
    if (rfTraceMessage[0]) { v += "<b>"; appendEscaped(v, rfTraceMessage); v += "</b><br>"; rfTraceMessage[0] = '\0'; }
    if (!gCfg.rfEn && !st.allocated) v += String(T(T_st_wireless_sensors_are_off)) + "<br>";
    if (st.allocated) {
        v += rfTraceStateText(st);
        v += String("<br><a href='/api/rf/trace'>") + T(T_tr_download) + "</a> ";
        v += "<form method='POST' action='/api/rf/trace' style='display:inline'><input type='hidden' name='redirect' value='1'>";
        if (st.running) v += String("<button name='action' value='stop'>") + T(T_tr_stop) + "</button> ";
        v += String("<button name='action' value='clear'>") + T(T_tr_discard) + "</button></form>";
        v += String("<br><span class='dim'>") + T(T_tr_kept) + "</span><br>";
    }
    if (!st.running) {
        v += "<form method='POST' action='/api/rf/trace'><input type='hidden' name='redirect' value='1'>"
             "<input type='hidden' name='action' value='start'>"
             "<select name='minutes'><option value='5'>5 min</option><option value='15' selected>15 min</option>"
             "<option value='60'>60 min</option></select> "
             "<select name='filter'><option value='all'>";
        v += T(T_tr_all);
        v += "</option><option value='problems'>";
        v += T(T_tr_only_unknown);
        v += "</option><option value='id'>";
        v += T(T_tr_only_this_id);
        // only shown while "only this ID" is selected (data-dep, see pageStart())
        v += "</option></select> <input name='id' size='9' maxlength='8' data-dep='filter=id' placeholder='";
        v += T(T_tr_hex_id);
        v += "'> <button type='submit'>";
        v += T(T_tr_start);
        v += "</button></form>";
    }
    v += String("<span class='dim'>") + T(T_tr_note) + "</span>";
    html += "<section><h4>"; html += T(T_st_radio_trace); html += "</h4><p>"; html += v; html += "</p></section>";
}

void rfTraceWriteChunked(const char* s, size_t n, void* ctx)
{
    static_cast<Print*>(ctx)->write((const uint8_t*)s, n);
}

String rfTraceReceiverInfo()
{
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {   // the Davis receiver counts its own packets (davis_rx.cpp)
        const DavisDiag& d = gDavisDiag;
        return String("Davis exclusive mode, ") + davisDiagStateName(d.state) + ", " + String(d.packets) +
               " packets of the transmitter, " + String(d.crcErrors) + " CRC fail, " + String(d.otherPackets) +
               " other, " + String(d.misses) + " missed since start";
    }
    String r = rfSensorsReceiving() ? String("receiving, now listening to ") + rfSensorsListening()
             : String("not receiving (last radio error ") + String(rfSensorsLastError()) + ")";
    r += ", " + String(rfSensorsPacketsTotal()) + " packets since start";
    if (rfSensorsWatchdogRestarts()) r += ", " + String(rfSensorsWatchdogRestarts()) + " receiver restarts by the receive watchdog";
    if (rfSensorsDetectedProto()) r += ", auto search found type " + String(rfSensorsDetectedProto());
    if (rfSensorsScheduled()) r += ", timed reception for " + String(rfSensorsScheduled()) + " sensors";
    return r;
}

void sendRfTraceFile(bool attachment)
{
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    if (attachment) {
        char name[96];
        rfTraceFileName(name, sizeof(name), host);
        server.sendHeader("Content-Disposition", String("attachment; filename=\"") + name + "\"");
    }
    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/plain; charset=utf-8", "");
    ChunkedPrint out(server);
    String info = rfTraceReceiverInfo();
    rfTraceWriteFile(rfTraceWriteChunked, &out, host, info.c_str());
    out.flush();
}

void sendRfTraceStatusJson(bool ok, const char* error)
{
    const RfTraceStatus st = rfTraceStatusNow();
    JsonDocument doc(psramJsonAllocator());
    doc["ok"] = ok;
    if (error && error[0]) doc["error"] = error;
    doc["allocated"] = st.allocated;
    doc["running"] = st.running;
    static const char* const filters[] = { "all", "problems", "id" };
    doc["filter"] = filters[st.filter <= RF_TRACE_ONE_ID ? st.filter : 0];
    if (st.filter == RF_TRACE_ONE_ID) {
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)st.filterId);
        doc["id"] = id;
    }
    doc["autoStarted"] = st.autoStarted;
    doc["durationSec"] = st.durationMs / 1000;
    doc["elapsedSec"] = st.elapsedMs / 1000;
    doc["leftSec"] = st.leftMs / 1000;
    doc["packets"] = st.seen;
    doc["lines"] = st.recorded;
    doc["bufferBytes"] = st.usedBytes;
    doc["bufferSize"] = (uint32_t)RF_TRACE_SIZE;
    doc["overwrittenBytes"] = st.overwrittenBytes;
    if (!st.running && st.stopReason[0]) doc["stopReason"] = st.stopReason;
    String body;
    serializeJson(doc, body);
    server.sendHeader("Cache-Control", "no-store");
    server.send(ok ? 200 : 409, "application/json", body);
}

void handleRfTraceGet()
{
    if (server.hasArg("status")) { sendRfTraceStatusJson(true, nullptr); return; }
    sendRfTraceFile(true);
}

void handleRfTracePost()
{
    String action = server.arg("action");
    bool ok = true;
    char err[160] = "";
    if (action == "start") {
        long minutes = server.hasArg("minutes") ? server.arg("minutes").toInt() : 15;
        String f = server.arg("filter");
        RfTraceFilter filter = f == "problems" ? RF_TRACE_PROBLEMS : f == "id" ? RF_TRACE_ONE_ID : RF_TRACE_ALL;
        uint32_t id = (uint32_t)strtoul(server.arg("id").c_str(), nullptr, 16);
        if (minutes < 1 || minutes > (long)RF_TRACE_MAX_MIN) { ok = false; strlcpy(err, TF(T_tr_minutes_range, String((unsigned long)RF_TRACE_MAX_MIN)).c_str(), sizeof(err)); }
        else if (!gCfg.rfEn) { ok = false; strlcpy(err, T(T_st_wireless_sensors_are_off), sizeof(err)); }
        else if (filter == RF_TRACE_ONE_ID && !id) { ok = false; strlcpy(err, T(T_st_enter_the_sensor_id_hex), sizeof(err)); }
        else {
            ok = rfTraceStart((uint32_t)minutes * 60000UL, filter, id, false, err, sizeof(err));
            // rf_trace.cpp's reasons are English (trace file, log): shown in the page language
            String why = !strncmp(err, "not enough free memory", 22)
                       ? TF(T_tr_err_heap, String((unsigned)(rfTraceFreeHeap() / 1024)),
                            String((unsigned)((RF_TRACE_SIZE + RF_TRACE_HEAP_RESERVE) / 1024 + 2)))
                       : !strncmp(err, "memory allocation", 17) ? String(T(T_tr_err_alloc))
                       : !strncmp(err, "invalid", 7) ? String(T(T_tr_err_invalid)) : String(err);
            if (!ok) strlcpy(err, why.c_str(), sizeof(err));
        }
        strlcpy(rfTraceMessage, (ok ? TF(T_tr_started, String(minutes)) : TF(T_tr_not_started, err)).c_str(), sizeof(rfTraceMessage));
        dbgSerial.printf("Radio trace: %s\n", rfTraceMessage);
    } else if (action == "stop") {
        rfTraceStop("stopped by the user");
        strlcpy(rfTraceMessage, T(T_st_capture_stopped_download_the_file), sizeof(rfTraceMessage));
    } else if (action == "clear") {
        rfTraceClear();
        strlcpy(rfTraceMessage, T(T_st_capture_discarded_memory_freed), sizeof(rfTraceMessage));
    } else {
        ok = false;
        snprintf(err, sizeof(err), "action must be start, stop or clear");
    }
    if (server.hasArg("redirect")) {
        server.sendHeader("Location", "/api/log?tab=trace");
        server.send(303, "text/plain", "see /api/log");
        return;
    }
    rfTraceMessage[0] = '\0';
    sendRfTraceStatusJson(ok, err);
}

// ---- Frequency probe (rf_probe_run.h): Log page box, REST handlers ----
String rfKindText(const RfSensorReading& r);   // below (wireless sensor table)
char rfProbeMessage[200] = "";   // result of the last start / stop (shown once on the log page)

const char* rfProbeErrorText(RfProbeStart e)
{
    switch (e) {
        case RF_PROBE_E_OFF:   return T(T_st_wireless_sensors_are_off);
        case RF_PROBE_E_DAVIS: return T(T_pr_err_davis);
        case RF_PROBE_E_BAND:  return T(T_pr_err_band);
        case RF_PROBE_E_PROTO: return T(T_pr_err_proto);
        case RF_PROBE_E_MEMORY: return T(T_tr_err_alloc);
        case RF_PROBE_E_SPECTRUM: return T(T_pr_err_spectrum);
        case RF_PROBE_E_IQ:       return T(T_iq_err_blocks);
        case RF_PROBE_E_UPLOAD: return T(T_sp_err_upload);
        default:               return "";
    }
}

String rfProbeStateText(const RfProbeSensor& s)
{
    switch (s.stage) {
        case RF_PS_COARSE: return T(T_pr_st_coarse);
        case RF_PS_FINE:   return T(T_pr_st_fine);
        case RF_PS_FAILED: return T(T_pr_st_none);
        default: break;
    }
    const String carrier = String((double)s.centerMhz + s.carrierKhz / 1000.0, 3);
    if (s.result == RF_PR_TWO_PEAKS) return TF(T_pr_res_two, carrier, String((double)s.deviationKhz, 0));
    return TF(T_pr_res_one, carrier);
}

// Log page: the frequency probe box (start / stop / progress / download).
void addRfProbeControls(HtmlOut& html)
{
    const RfProbeStatus st = rfProbeStatusNow();
    String v;
    if (rfProbeMessage[0]) { v += "<b>"; appendEscaped(v, rfProbeMessage); v += "</b><br>"; rfProbeMessage[0] = '\0'; }
    v += String("<span class='dim'>") + T(T_pr_note) + "</span><br>";
    if (st.haveData) {
        v += st.active ? TF(T_pr_running, String((unsigned)((st.remainingSec + 59) / 60))) : String(T(T_pr_finished));
        v += "<br>";
        if (!st.sensors) v += String(T(T_pr_none)) + "<br>";
        for (int i = 0; i < st.sensors; i++) {
            RfProbeSensor s;
            const char* model = nullptr;
            if (!rfProbeSensorCopy(i, s, &model)) continue;
            char id[12];
            snprintf(id, sizeof(id), "%08lX", (unsigned long)s.id);
            v += TF(T_pr_row, id, model ? model : "", rfProbeStateText(s), String(rfProbeSampleCount(s)));
            const RfProbeHints hint = rfProbeHints(i);
            if (hint.lnaBypassed) v += String("<br><span class='dim'>&nbsp;&nbsp;") + T(T_pr_hint_bypass) + "</span>";
            if (hint.tooLong)     v += String("<br><span class='dim'>&nbsp;&nbsp;") + T(hint.tooLongStrong ? T_pr_hint_strong : T_pr_hint_other) + "</span>";
            v += "<br>";
        }
        v += String("<a href='/api/rf/probe?format=text'>") + T(T_pr_download) + "</a> ";
    }
    v += "<form method='POST' action='/api/rf/probe'";
    if (st.haveData) v += " style='display:inline'";
    v += "><input type='hidden' name='redirect' value='1'>";
    if (st.active) {
        v += String("<button name='action' value='stop'>") + T(T_tr_stop) + "</button></form>";
    } else {
        v += "<input type='hidden' name='action' value='start'>"
             "<select name='minutes'><option value='60'>1 h</option><option value='120'>2 h</option>"
             "<option value='180' selected>3 h</option><option value='240'>4 h</option></select> "
             "<select name='id'><option value=''>";
        v += T(T_pr_all_sensors);
        v += "</option>";
        int offered = 0;
        rfForEach([&](int, const RfSensorReading& r) {   // the sensors the probe could take now (rf_probe_run.cpp)
            if (!rfProbeSensorFits(r, gCfg.rfBand)) return;
            char id[12];
            snprintf(id, sizeof(id), "%08lX", (unsigned long)r.id);
            LogicalSensor le;
            v += "<option value='"; v += id; v += "'>";
            if (lsGetBySourceId(r.id, le)) { appendEscaped(v, le.displayName[0] ? le.displayName : le.customId); v += " &ndash; "; }
            v += id; v += " ("; appendEscaped(v, rfKindText(r).c_str()); v += ")</option>";
            offered++;
        });
        v += "</select> ";
        if (!offered) v += String("<span class='dim'>") + T(T_pr_no_sensors) + "</span> ";
        v += "<button type='submit'>";
        v += T(T_pr_start);
        v += "</button></form>";
    }
    html += "<section><h4><span id='rfprobe'>"; html += T(T_pr_title); html += "</span></h4><p>"; html += v; html += "</p></section>";
}

void sendRfProbeJson(bool ok, const char* error)
{
    const RfProbeStatus st = rfProbeStatusNow();
    JsonDocument doc(psramJsonAllocator());
    doc["ok"] = ok;
    if (error && error[0]) doc["error"] = error;
    doc["running"] = st.active;
    doc["remainingSec"] = st.remainingSec;
    doc["band"] = rfBandName(st.band);
    doc["centerMHz"] = serialized(String((double)st.centerMhz, 3));
    if (!st.active && st.stopReason[0]) doc["stopReason"] = st.stopReason;
    JsonArray list = doc["sensors"].to<JsonArray>();
    for (int i = 0; i < st.sensors; i++) {
        RfProbeSensor s;
        const char* model = nullptr;
        if (!rfProbeSensorCopy(i, s, &model)) continue;
        JsonObject o = list.add<JsonObject>();
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)s.id);
        o["id"] = id;
        if (model) o["model"] = model;
        static const char* const states[] = { "coarse", "fine", "done", "failed" };
        o["state"] = states[s.stage <= RF_PS_FAILED ? s.stage : 0];
        o["samples"] = rfProbeSampleCount(s);
        const RfProbeHints hint = rfProbeHints(i);
        if (hint.lnaBypassed) o["lnaBypassed"] = true;   // the dBm values are about 23 dB lower
        if (hint.tooLong)     o["tooLong"] = hint.tooLongStrong ? "strong" : "other";   // far too long signals: received very strongly / probably another transmitter
        if (s.stage == RF_PS_DONE || s.stage == RF_PS_FAILED) {
            o["result"] = s.result == RF_PR_TWO_PEAKS ? "two_peaks" : s.result == RF_PR_ONE_PEAK ? "one_peak" : "no_peaks";
        }
        if (s.stage == RF_PS_DONE) {
            o["carrierMHz"] = serialized(String((double)s.centerMhz + s.carrierKhz / 1000.0, 4));
            if (s.result == RF_PR_TWO_PEAKS) o["deviationKHz"] = serialized(String((double)s.deviationKhz, 1));
            JsonArray pk = o["peakRssi"].to<JsonArray>();
            for (int k = 0; k < s.peaks; k++) pk.add((int)s.peakRssi[k]);
        }
        o["centerMHz"] = serialized(String((double)s.centerMhz, 3));   // this sensor's centre (VEVOR: its own frequency)
        JsonArray sp = o["spectrum"].to<JsonArray>();   // [offset kHz from the sensor's centerMHz, RSSI dBm, flag: 0 invalid, 1 signal, 2 no energy]
        for (int k = 0; k < rfProbeSampleCount(s); k++) {
            JsonArray e = sp.add<JsonArray>();
            e.add(serialized(String(s.samples[k].off2 / 2.0f, 1)));
            e.add((int)s.samples[k].rssi);
            e.add((int)s.samples[k].flag);
        }
    }
    String body;
    serializeJson(doc, body);
    server.sendHeader("Cache-Control", "no-store");
    server.send(ok ? 200 : 409, "application/json", body);
}

// Diagnosis: the RSSI course of the last probe window (GET /api/rf/probe?trace=1), written in chunks (8400 values).
static void sendRfProbeTrace()
{
    static RfProbeTraceMeta meta;
    int8_t* bins = static_cast<int8_t*>(bigAlloc(RF_PROBE_TRACE_BINS));
    if (!bins) { server.send(503, "application/json", "{\"ok\":false}"); return; }
    const bool have = rfProbeTraceCopy(meta, bins);
    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    ChunkedPrint out(server);
    if (!have) { out.print("{\"ok\":true,\"valid\":false}"); out.flush(); free(bins); return; }
    static const char* const flags[] = { "invalid", "signal", "no-energy" };
    char b[400];
    snprintf(b, sizeof b, "{\"ok\":true,\"valid\":true,\"id\":\"%08lX\",\"mhz\":%.4f,\"flag\":\"%s\",\"noise\":%.1f,\"p99\":%.1f,\"thr\":%.1f,"
             "\"bursts\":%u,\"accepted\":%u,\"airUs\":%lu,\"dueUs\":%ld,\"startUs\":%lu,\"lengthUs\":%lu,\"samples\":%lu,\"binUs\":%u,\"bins\":[",
             (unsigned long)meta.id, (double)meta.mhz, meta.flag < 3 ? flags[meta.flag] : "?", (double)meta.noise, (double)meta.p99, (double)meta.thr,
             (unsigned)meta.bursts, (unsigned)meta.accepted, (unsigned long)meta.airUs, (long)meta.dueUs, (unsigned long)meta.startUs,
             (unsigned long)meta.lengthUs, (unsigned long)meta.samples, (unsigned)RF_PROBE_TRACE_BIN_US);
    out.print(b);
    int n = RF_PROBE_TRACE_BINS;
    while (n > 0 && bins[n - 1] == -128) n--;   // bins after the window's end
    for (int i = 0; i < n; i++) { snprintf(b, sizeof b, i ? ",%d" : "%d", (int)bins[i]); out.print(b); }
    out.print("]}");
    out.flush();
    free(bins);
}

void handleRfProbeGet()
{
    if (server.arg("trace") == "1") { sendRfProbeTrace(); return; }
    if (server.arg("format") != "text") { sendRfProbeJson(true, nullptr); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-rfprobe-") + host + ".txt\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/plain; charset=utf-8", "");
    ChunkedPrint out(server);
    rfProbeWriteFile(rfTraceWriteChunked, &out, host);
    out.flush();
}

void handleRfProbePost()
{
    const String action = server.arg("action");
    bool ok = true;
    char err[160] = "";
    if (action == "start") {
        const long minutes = server.hasArg("minutes") ? server.arg("minutes").toInt() : (long)RF_PROBE_DEFAULT_MIN;
        const uint32_t id = (uint32_t)strtoul(server.arg("id").c_str(), nullptr, 16);
        const RfProbeStart r = minutes < 0 ? RF_PROBE_E_MINUTES : rfProbeStart((uint32_t)minutes, id);
        ok = r == RF_PROBE_STARTED;
        if (r == RF_PROBE_E_MINUTES) strlcpy(err, TF(T_pr_err_minutes, String((unsigned long)RF_PROBE_MIN_MIN), String((unsigned long)RF_PROBE_MAX_MIN)).c_str(), sizeof(err));
        else strlcpy(err, rfProbeErrorText(r), sizeof(err));
        strlcpy(rfProbeMessage, (ok ? TF(T_pr_started, String(minutes)) : TF(T_pr_not_started, err)).c_str(), sizeof(rfProbeMessage));
        dbgSerial.printf("Frequency probe: %s\n", rfProbeMessage);
    } else if (action == "stop") {
        rfProbeStop();
        strlcpy(rfProbeMessage, T(T_pr_stopped), sizeof(rfProbeMessage));
    } else {
        ok = false;
        snprintf(err, sizeof(err), "action must be start or stop");
    }
    if (server.hasArg("redirect")) {
        server.sendHeader("Location", "/api/log?tab=probe");
        server.send(303, "text/plain", "see /api/log");
        return;
    }
    rfProbeMessage[0] = '\0';
    sendRfProbeJson(ok, err);
}

// ---- Spectrum / band overview (rf_spectrum.h): page /spectrum, GET / POST /api/rf/spectrum ----
String rfSpecErrorText(RfSpecStart e)
{
    switch (e) {
        case RF_SPEC_E_RUNNING: return T(T_sp_err_running);
        case RF_SPEC_E_MINUTES: return TF(T_sp_err_minutes, String((unsigned long)RF_SPEC_MIN_MIN), String((unsigned long)RF_SPEC_MAX_MIN));
        case RF_SPEC_E_STEP:    return T(T_sp_err_step);
        case RF_SPEC_E_DAVIS:   return T(T_sp_err_davis);
        case RF_SPEC_E_BAND:    return T(T_sp_err_band);
        case RF_SPEC_E_PROBE:   return T(T_sp_err_probe);
        case RF_SPEC_E_IQ:      return T(T_iq_err_blocks);
        case RF_SPEC_E_UPLOAD:  return T(T_sp_err_upload);
        case RF_SPEC_E_MEMORY:  return T(T_sp_err_memory);
        default:                return "";
    }
}

// Why the last session ended, in the page language ("" while running or before the first one).
String rfSpecStopText(const RfSpecStatus& st)
{
    const String code = String((int)st.detail);
    switch (st.stop) {
        case RF_SPEC_STOP_USER:     return T(T_sp_stop_user);
        case RF_SPEC_STOP_TIME:     return T(T_sp_stop_time);
        case RF_SPEC_STOP_SETTINGS: return T(T_sp_stop_settings);
        case RF_SPEC_STOP_RADIO:    return TF(T_sp_stop_radio, code);
        default:                    return "";
    }
}

void printJsonText(Print& out, const String& s)
{
    out.print('"');
    for (size_t i = 0; i < s.length(); i++) {
        const char c = s[i];
        if (c == '"' || c == '\\') { out.print('\\'); out.print(c); }
        else if ((uint8_t)c < 0x20) out.print(' ');
        else out.print(c);
    }
    out.print('"');
}

// The progress and, with rows, the sweeps from `since` on (at most 40 per answer; "more" = ask again at once):
// each row is [ms since the start, dBm per point ...] (-128 = no value).
void sendRfSpectrumJson(bool ok, const String& error, uint32_t since, bool withRows)
{
    const RfSpecStatus st = rfSpectrumStatus();
    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(ok ? 200 : 409, "application/json", "");
    ChunkedPrint out(server);
    out.print(ok ? "{\"ok\":true" : "{\"ok\":false");
    if (error.length()) { out.print(",\"error\":"); printJsonText(out, error); }
    String stateText, info;
    if (st.active) stateText = TF(T_sp_running, String((unsigned long)((st.remainingSec + 59) / 60)));
    else stateText = st.haveData ? rfSpecStopText(st) : String(T(T_sp_idle));
    if (st.haveData)
        info = TF(T_sp_info, String((unsigned long)st.total), String(st.points), String((double)st.sweepMs / 1000.0, 1));
    out.printf(",\"running\":%s,\"session\":%lu,\"band\":\"%s\",\"startKHz\":%lu,\"stepKHz\":%u,\"points\":%d,"
               "\"remainingSec\":%lu,\"sweepMs\":%lu,\"sweeps\":%lu,\"first\":%lu",
               st.active ? "true" : "false", (unsigned long)st.session, rfBandName(st.band),
               (unsigned long)st.startKhz, (unsigned)st.stepKhz, st.points, (unsigned long)st.remainingSec, (unsigned long)st.sweepMs,
               (unsigned long)st.total, (unsigned long)st.first);
    if (st.haveData && !st.active) {
        static const char* const stops[] = { "", "user", "time", "settings", "radio" };
        out.printf(",\"stop\":\"%s\",\"detail\":%d", stops[st.stop <= RF_SPEC_STOP_RADIO ? st.stop : 0], (int)st.detail);
    }
    out.print(",\"stateText\":"); printJsonText(out, stateText);
    out.print(",\"info\":"); printJsonText(out, info);
    uint32_t next = since;
    if (withRows && st.haveData) {
        out.print(",\"rows\":[");
        int8_t* buf = static_cast<int8_t*>(malloc(8 * RF_SPEC_MAX_POINTS));
        uint32_t t[8];
        int sent = 0;
        while (buf && sent < 40) {
            int points = 0;
            const int n = rfSpectrumRows(next, 8, buf, t, points, next);
            if (!n) break;
            for (int r = 0; r < n; r++) {
                out.printf("%s[%lu", sent + r ? "," : "", (unsigned long)t[r]);
                for (int i = 0; i < points; i++) out.printf(",%d", (int)buf[(size_t)r * points + i]);
                out.print(']');
            }
            sent += n;
        }
        free(buf);
        out.print(']');
    }
    out.printf(",\"next\":%lu,\"more\":%s}", (unsigned long)next, withRows && next < st.total ? "true" : "false");
    out.flush();
}

void handleRfSpectrumGet()
{
    sendRfSpectrumJson(true, "", (uint32_t)strtoul(server.arg("since").c_str(), nullptr, 10), true);
}

void handleRfSpectrumPost()
{
    const String action = server.arg("action");
    bool ok = true;
    String err;
    if (action == "start") {
        const long minutes = server.hasArg("minutes") ? server.arg("minutes").toInt() : (long)RF_SPEC_DEFAULT_MIN;
        const long step = server.hasArg("step") ? server.arg("step").toInt() : 10L;
        const RfSpecStart r = minutes < 0 ? RF_SPEC_E_MINUTES
                            : rfSpectrumStart(step < 0 ? 0 : (uint32_t)step, (uint32_t)minutes);
        ok = r == RF_SPEC_STARTED;
        if (!ok) err = TF(T_sp_not_started, rfSpecErrorText(r));
        dbgSerial.printf("Spectrum: %s\n", ok ? TF(T_sp_started, String(minutes)).c_str() : err.c_str());
    } else if (action == "stop") {
        rfSpectrumStop();
    } else {
        ok = false;
        err = "action must be start or stop";
    }
    sendRfSpectrumJson(ok, err, 0, false);
}

// ---- raw I/Q capture (rf_iq_run.h, TODO 106) ----

String rfIqStartErrorText(RfIqStart e, const RfIqRequest& r)
{
    const RfIqStatus st = rfIqStatusNow();
    switch (e) {
        case RF_IQ_E_RUNNING: return T(T_iq_e_running);
        case RF_IQ_E_DAVIS:   return T(T_iq_e_davis);
        case RF_IQ_E_BUSY:    return T(T_iq_e_busy);
        case RF_IQ_E_UPLOAD:  return T(T_iq_e_upload);
        case RF_IQ_E_FREQ:    return T(T_iq_e_freq);
        case RF_IQ_E_SECONDS: return TF(T_iq_e_seconds, String((unsigned long)RF_IQ_MIN_SEC), String((unsigned long)RF_IQ_MAX_SEC));
        case RF_IQ_E_WAIT:    return TF(T_iq_e_wait, String((unsigned long)RF_IQ_WAIT_MIN_SEC), String((unsigned long)RF_IQ_WAIT_MAX_SEC));
        case RF_IQ_E_LEVEL:   return TF(T_iq_e_level, String(RF_IQ_DET_MIN, 2), String(RF_IQ_DET_MAX, 2), String((unsigned long)RF_IQ_PRE_MAX_MS),
                                        String((unsigned long)RF_IQ_POST_MAX_MS));
        case RF_IQ_E_MEMORY:  return TF(T_iq_e_memory, String((unsigned long)r.seconds),
                                        String((unsigned long)(r.filter == RF_IQ_WIDE ? st.maxSecWide : st.maxSecNarrow)));
        case RF_IQ_E_READING: return T(T_iq_e_reading);
        default:              return "";
    }
}

String rfIqStateText(const RfIqStatus& st)
{
    switch (st.state) {
        case RF_IQ_WAITING: return T(T_iq_st_starting);
        case RF_IQ_RECORDING:
            if (st.req.trigger == RF_IQ_TRIG_SIGNAL)
                return TF(T_iq_st_listening, String((unsigned long)st.segmentsNow), String((unsigned long)st.waitLeftSec));
            return TF(T_iq_st_recording, String((unsigned long)st.req.seconds));
        case RF_IQ_DONE: {
            const RfIqHeader& h = st.result;
            String t = TF(T_iq_st_done, String(h.sampleRate ? (double)h.samples / h.sampleRate : 0.0, 2),
                          String((double)h.centreHz / 1e6, 3), String((double)h.bwHz / 1000.0, 1), String((unsigned long)(st.bytes / 1024)));
            if (h.trigger == RF_IQ_TRIG_SIGNAL)
                t += " " + TF(T_iq_st_parts, String((unsigned long)h.segments), String(h.sampleRate ? (double)h.streamSamples / h.sampleRate : 0.0, 1));
            if (h.filled) t += " " + TF(T_iq_st_gaps, String((unsigned long)h.gaps), String((unsigned long)h.filled));
            return t;
        }
        case RF_IQ_FAILED: {
            String why;
            switch (st.fail) {
                case RF_IQ_F_CANCELLED: why = T(T_iq_f_cancelled); break;
                case RF_IQ_F_TIMEOUT:   why = T(T_iq_f_timeout); break;
                case RF_IQ_F_RADIO:     why = TF(T_iq_f_radio, String((long)st.detail)); break;
                case RF_IQ_F_SAMPLER:   why = TF(T_iq_f_sampler, String((long)st.detail)); break;
                case RF_IQ_F_NO_CLOCK:  why = T(T_iq_f_noclock); break;
                case RF_IQ_F_SETTINGS:  why = T(T_iq_f_settings); break;
                default: break;
            }
            return TF(T_iq_st_failed, why);
        }
        default: return T(T_iq_st_idle);
    }
}

void sendRfIqJson(bool ok, const String& error)
{
    const RfIqStatus st = rfIqStatusNow();
    static const char* const states[] = { "idle", "waiting", "recording", "done", "failed" };
    static const char* const fails[] = { "", "cancelled", "timeout", "radio", "sampler", "noClock", "settings" };
    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(ok ? 200 : 409, "application/json", "");
    ChunkedPrint out(server);
    out.print(ok ? "{\"ok\":true" : "{\"ok\":false");
    if (error.length()) { out.print(",\"error\":"); printJsonText(out, error); }
    out.printf(",\"state\":\"%s\",\"session\":%lu", states[st.state <= RF_IQ_FAILED ? st.state : 0], (unsigned long)st.session);
    out.print(",\"stateText\":"); printJsonText(out, rfIqStateText(st));
    const bool sig = st.req.trigger == RF_IQ_TRIG_SIGNAL;
    out.printf(",\"centreKHz\":%lu,\"filter\":\"%s\",\"seconds\":%lu,\"trigger\":\"%s\"", (unsigned long)st.req.centreKhz,
               st.req.filter == RF_IQ_WIDE ? "wide" : "narrow", (unsigned long)st.req.seconds, sig ? "signal" : "now");
    if (sig)
        out.printf(",\"waitSec\":%lu,\"threshold\":%.3f,\"preMs\":%u,\"postMs\":%u", (unsigned long)st.req.waitSec,
                   st.req.threshold / 1000.0, (unsigned)st.req.preMs, (unsigned)st.req.postMs);
    if (st.state == RF_IQ_RECORDING && sig)
        out.printf(",\"parts\":%u,\"keptSamples\":%lu,\"waitLeftSec\":%lu", (unsigned)st.segmentsNow, (unsigned long)st.keptNow,
                   (unsigned long)st.waitLeftSec);
    if (st.state == RF_IQ_FAILED) out.printf(",\"fail\":\"%s\",\"detail\":%ld", fails[st.fail <= RF_IQ_F_SETTINGS ? st.fail : 0], (long)st.detail);
    if (st.state == RF_IQ_DONE) {
        const RfIqHeader& h = st.result;
        out.printf(",\"result\":{\"bytes\":%lu,\"centreHz\":%lu,\"sampleRate\":%lu,\"bwHz\":%lu,\"samples\":%lu,\"filled\":%lu,\"gaps\":%lu,"
                   "\"unixTime\":%lu,\"parts\":%u,\"listenedSamples\":%lu,\"mux\":[%u,%u]}",
                   (unsigned long)st.bytes, (unsigned long)h.centreHz, (unsigned long)h.sampleRate, (unsigned long)h.bwHz,
                   (unsigned long)h.samples, (unsigned long)h.filled, (unsigned long)h.gaps, (unsigned long)h.unixTime,
                   (unsigned)h.segments, (unsigned long)h.streamSamples, (unsigned)h.muxOld, (unsigned)h.muxNew);
    }
    out.printf(",\"maxSeconds\":{\"narrow\":%lu,\"wide\":%lu}}", (unsigned long)st.maxSecNarrow, (unsigned long)st.maxSecWide);
    out.flush();
}

void handleRfIqGet() { sendRfIqJson(true, ""); }

// POST /api/rf/iq: action=start (mhz, filter=narrow|wide, seconds, trigger=now|signal; signal: wait = listening time in s,
// threshold 0.10-0.90, pre / post = ms kept before / after each signal), action=stop (ends a capture early, keeping what
// it has), action=discard (frees the result).
void handleRfIqPost()
{
    const String action = server.arg("action");
    bool ok = true;
    String err;
    if (action == "start") {
        RfIqRequest r;
        const double mhz = server.hasArg("mhz") ? server.arg("mhz").toDouble() : (rfBandUs(gCfg.rfBand) ? 915.0 : 868.3);
        r.centreKhz = mhz > 0 ? (uint32_t)lround(mhz * 1000.0) : 0;
        r.filter = server.arg("filter") == "wide" ? RF_IQ_WIDE : RF_IQ_NARROW;
        const long sec = server.hasArg("seconds") ? server.arg("seconds").toInt() : (long)RF_IQ_DEFAULT_SEC;
        r.seconds = sec < 0 ? 0 : (uint32_t)sec;
        r.trigger = server.arg("trigger") == "signal" ? RF_IQ_TRIG_SIGNAL : RF_IQ_TRIG_NOW;
        if (server.hasArg("threshold") && server.arg("threshold").length())
            r.threshold = (uint16_t)constrain(lround(server.arg("threshold").toDouble() * 1000.0), 0L, 1000L);
        if (server.hasArg("pre") && server.arg("pre").length()) r.preMs = (uint16_t)constrain(server.arg("pre").toInt(), 0L, 60000L);
        if (server.hasArg("post") && server.arg("post").length()) r.postMs = (uint16_t)constrain(server.arg("post").toInt(), 0L, 60000L);
        const long w = server.hasArg("wait") ? server.arg("wait").toInt() : (long)RF_IQ_WAIT_DEFAULT_SEC;
        r.waitSec = w < 0 ? 0 : (uint32_t)w;
        const RfIqStart e = rfIqStart(r);
        ok = e == RF_IQ_STARTED;
        if (!ok) err = TF(T_iq_not_started, rfIqStartErrorText(e, r));
        if (!ok) dbgSerial.printf("I/Q capture: %s\n", err.c_str());
    } else if (action == "stop") {
        rfIqStop();
    } else if (action == "discard") {
        rfIqDiscard();
    } else {
        ok = false;
        err = "action must be start, stop or discard";
    }
    sendRfIqJson(ok, err);
}

// GET /api/rf/iq/file: the last capture. format=sigmf (default): a SigMF archive (tar: .sigmf-meta + .sigmf-data as ci8),
// converted while sending (signal trigger: one SigMF capture per kept part); format=uwniq: as stored (header, segment
// table, packed signs, rf_iq.h; 8 times smaller).
void handleRfIqFile()
{
    uint32_t bytes = 0;
    RfIqHeader h;
    const RfIqSegment* seg = nullptr;
    if (!rfIqFileBegin(bytes, h, seg)) { server.send(404, "text/plain; charset=utf-8", T(T_iq_no_file)); return; }
    const bool compact = server.arg("format") == "uwniq";
    constexpr size_t CHUNK = 4096;
    std::unique_ptr<uint8_t, void (*)(void*)> buf((uint8_t*)malloc(CHUNK), free);
    std::unique_ptr<uint8_t, void (*)(void*)> raw((uint8_t*)(compact ? nullptr : malloc(CHUNK / 8)), free);
    if (!buf || (!compact && !raw)) { rfIqFileEnd(); server.send(503, "text/plain", "low memory, try again"); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char base[80];
    snprintf(base, sizeof base, "uwn-iq-%s-%lukHz-%lu", host, (unsigned long)(h.centreHz / 1000), (unsigned long)h.unixTime);
    char disp[120];
    snprintf(disp, sizeof disp, "attachment; filename=\"%s.%s\"", base, compact ? "uwniq" : "sigmf");
    server.sendHeader("Content-Disposition", disp);
    if (compact) {
        server.setContentLength(bytes);
        server.send(200, "application/octet-stream", "");
        for (uint32_t off = 0; off < bytes;) {
            const size_t n = rfIqFileRead(off, buf.get(), CHUNK);
            if (!n) break;
            server.sendContent((const char*)buf.get(), n);
            off += (uint32_t)n;
        }
        rfIqFileEnd();
        return;
    }
    const size_t metaMax = RF_IQ_SIGMF_META_FIXED + (size_t)h.segments * RF_IQ_SIGMF_META_PER_SEGMENT;
    std::unique_ptr<char, void (*)(void*)> metaBuf((char*)bigAlloc(metaMax), free);
    const size_t metaLen = metaBuf ? rfIqSigmfMeta(metaBuf.get(), metaMax, h, seg) : 0;
    if (!metaLen) { rfIqFileEnd(); server.send(503, "text/plain", "low memory, try again"); return; }
    const char* meta = metaBuf.get();
    const uint32_t samples = h.samples;
    server.setContentLength(rfIqSigmfArchiveBytes((uint32_t)metaLen, samples));
    server.send(200, "application/x-tar", "");
    const uint32_t mtime = h.unixTime;
    auto block = [&](const uint8_t* p, size_t n) { server.sendContent((const char*)p, n); };
    auto pad = [&](uint32_t n) {
        const uint32_t z = rfIqTarPadded(n) - n;
        if (!z) return;
        memset(buf.get(), 0, z);
        block(buf.get(), z);
    };
    char name[100];
    snprintf(name, sizeof name, "%s.sigmf-meta", base);
    rfIqTarHeader(buf.get(), name, (uint32_t)metaLen, mtime);
    block(buf.get(), RF_IQ_TAR_BLOCK);
    block((const uint8_t*)meta, metaLen);
    pad((uint32_t)metaLen);
    snprintf(name, sizeof name, "%s.sigmf-data", base);
    rfIqTarHeader(buf.get(), name, samples * 2, mtime);
    block(buf.get(), RF_IQ_TAR_BLOCK);
    // CHUNK / 2 samples per piece: their CHUNK / 8 packed bytes, read from behind the file header
    for (uint32_t s = 0; s < samples;) {
        const uint32_t n = samples - s < CHUNK / 2 ? samples - s : (uint32_t)(CHUNK / 2);
        const uint32_t from = s / 4, len = (s + n + 3) / 4 - from;
        if (rfIqFileRead(RF_IQ_HEADER_BYTES + h.segments * RF_IQ_SEGMENT_BYTES + from, raw.get(), len) != len) break;
        rfIqToCi8(raw.get(), s - from * 4, n, (int8_t*)buf.get());
        block(buf.get(), n * 2);
        s += n;
    }
    pad(samples * 2);
    memset(buf.get(), 0, 2 * RF_IQ_TAR_BLOCK);
    block(buf.get(), 2 * RF_IQ_TAR_BLOCK);
    rfIqFileEnd();
}

void renderIqSection(HtmlOut& html)
{
    const double mhz = rfBandUs(gCfg.rfBand) ? 915.0 : 868.3;
    html += "<section><h4>"; html += T(T_iq_title); html += "</h4><p class='dim'>"; html += T(T_iq_note); html += "</p>";
    html += "<div class='spf'><label>"; html += T(T_iq_freq);
    html += "<input id='iqf' type='number' step='0.001' min='150' max='960' value='"; html += String(mhz, 3);
    html += "' style='width:7em'></label><label>"; html += T(T_iq_filter);
    html += "<select id='iqb'><option value='narrow'>"; html += T(T_iq_narrow); html += "</option><option value='wide'>";
    html += T(T_iq_wide); html += "</option></select></label><label>"; html += T(T_iq_seconds);
    html += "<input id='iqs' type='number' min='"; html += String((unsigned long)RF_IQ_MIN_SEC); html += "' max='";
    html += String((unsigned long)RF_IQ_MAX_SEC); html += "' value='"; html += String((unsigned long)RF_IQ_DEFAULT_SEC);
    html += "' style='width:4em'></label></div><div class='spf'><label>"; html += T(T_iq_trigger);
    html += "<select id='iqt'><option value='now'>"; html += T(T_iq_trig_now); html += "</option><option value='signal'>";
    html += T(T_iq_trig_signal); html += "</option></select></label></div><div class='spf' id='iqsig' hidden><label>"; html += T(T_iq_wait);
    html += "<input id='iqw' type='number' min='"; html += String((unsigned long)RF_IQ_WAIT_MIN_SEC); html += "' max='";
    html += String((unsigned long)RF_IQ_WAIT_MAX_SEC); html += "' value='"; html += String((unsigned long)RF_IQ_WAIT_DEFAULT_SEC);
    html += "' style='width:5em'></label><label>"; html += T(T_iq_threshold);
    html += "<input id='iqth' type='number' step='0.01' min='"; html += String(RF_IQ_DET_MIN, 2); html += "' max='"; html += String(RF_IQ_DET_MAX, 2);
    html += "' value='"; html += String(RF_IQ_DET_DEFAULT, 2); html += "' style='width:5em'></label><label>"; html += T(T_iq_pre);
    html += "<input id='iqpre' type='number' min='0' max='"; html += String((unsigned long)RF_IQ_PRE_MAX_MS); html += "' value='";
    html += String((unsigned long)RF_IQ_PRE_DEFAULT_MS); html += "' style='width:4em'></label><label>"; html += T(T_iq_post);
    html += "<input id='iqpost' type='number' min='0' max='"; html += String((unsigned long)RF_IQ_POST_MAX_MS); html += "' value='";
    html += String((unsigned long)RF_IQ_POST_DEFAULT_MS); html += "' style='width:4em'></label></div><div class='spf'><button id='iqgo'>"; html += T(T_iq_start);
    html += "</button><button id='iqstop' disabled>"; html += T(T_iq_cancel); html += "</button><a id='iqdl' href='/api/rf/iq/file' hidden>";
    html += T(T_iq_download); html += "</a><a id='iqdlc' href='/api/rf/iq/file?format=uwniq' hidden>"; html += T(T_iq_download_compact);
    html += "</a><button id='iqdel' hidden>"; html += T(T_iq_discard);
    html += "</button></div><p id='iqerr'></p><p id='iqst' class='dim'></p><p id='iqmax' class='dim'></p></section>";
    html += "<script>(function(){var M="; jsString(html, T(T_iq_max)); html += ";";
    html += R"JS(
function $(i){return document.getElementById(i)}
function show(j){$('iqst').textContent=j.stateText||'';$('iqerr').textContent=j.error||'';
var busy=j.state=='waiting'||j.state=='recording';$('iqgo').disabled=busy;$('iqstop').disabled=!(busy&&j.trigger=='signal');
$('iqdl').hidden=$('iqdlc').hidden=$('iqdel').hidden=j.state!='done';
if(j.maxSeconds)$('iqmax').textContent=M.replace('{0}',j.maxSeconds.narrow).replace('{1}',j.maxSeconds.wide);
clearTimeout(window.iqT);if(busy)window.iqT=setTimeout(poll,1000)}
function poll(){fetch('/api/rf/iq').then(function(r){return r.json()}).then(show).catch(function(){window.iqT=setTimeout(poll,2000)})}
function post(b){fetch('/api/rf/iq',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(b)}).then(function(r){return r.json()}).then(show)}
$('iqt').onchange=function(){$('iqsig').hidden=$('iqt').value!='signal'};
$('iqgo').onclick=function(){post({action:'start',mhz:$('iqf').value,filter:$('iqb').value,seconds:$('iqs').value,trigger:$('iqt').value,wait:$('iqw').value,threshold:$('iqth').value,pre:$('iqpre').value,post:$('iqpost').value})};
$('iqstop').onclick=function(){post({action:'stop'})};
$('iqdel').onclick=function(){post({action:'discard'})};
poll()})();</script>)JS";
}

void handleSpectrumPage()
{
    HtmlOut html(server, 200);
    pageStart(html, T(T_sp_title), "/api/log");
    html += FPSTR(SPECTRUM_PAGE_STYLE);
    addLogTabs(html, "spectrum", false);
    html += "<section><h4>"; html += T(T_sp_title); html += "</h4><p class='dim'>"; html += T(T_sp_note); html += "</p>";
    html += "<div class='spf'><label>"; html += T(T_sp_step);
    html += "<select id='sps'><option value='5'>5</option><option value='10' selected>10</option><option value='25'>25</option></select></label><label>";
    html += T(T_sp_minutes);
    html += "<input id='spd' type='number' min='"; html += String((unsigned long)RF_SPEC_MIN_MIN);
    html += "' max='"; html += String((unsigned long)RF_SPEC_MAX_MIN);
    html += "' value='"; html += String((unsigned long)RF_SPEC_DEFAULT_MIN);
    html += "' style='width:5em'></label><button id='spstart'>"; html += T(T_sp_start);
    html += "</button><button id='spstop' disabled>"; html += T(T_sp_stop);
    html += "</button></div><p id='sperr'></p><p id='spst' class='dim'></p></section>";
    html += "<canvas id='cv'></canvas>";
    html += "<script>var L={current:"; jsString(html, T(T_sp_current)); html += ",maxhold:"; jsString(html, T(T_sp_maxhold));
    html += ",markFo:"; jsString(html, T(T_sp_mark_fo)); html += ",markLw:"; jsString(html, T(T_sp_mark_lw));
    html += ",legend:"; jsString(html, T(T_sp_legend)); html += ",noise:"; jsString(html, T(T_sp_noise)); html += ",waiting:"; jsString(html, T(T_sp_waiting));
    html += ",failed:"; jsString(html, T(T_sp_failed)); html += "};</script>";
    html += FPSTR(SPECTRUM_PAGE_SCRIPT);
    renderIqSection(html);
    html += "</body></html>";
    html.finish();
}

// POST /api/rf/sensor: id=<hex>, action=mine|received|hide|up|down (status
// page buttons, scripts). Saved at once.
void handleRfSensorPost()
{
    uint32_t id = (uint32_t)strtoul(server.arg("id").c_str(), nullptr, 16);
    String a = server.arg("action");
    bool ok = id != 0;
    if (ok) {
        if      (a == "mine")     ok = rfSetState(id, RF_STATE_MINE);
        else if (a == "received") ok = rfSetState(id, RF_STATE_RECEIVED);
        else if (a == "hide")     ok = rfSetState(id, RF_STATE_HIDDEN);
        else if (a == "up")       ok = rfMoveMine(id, -1);
        else if (a == "down")     ok = rfMoveMine(id, 1);
        else ok = false;
    }
    if (ok) ok = saveConfig(gCfg);
    if (server.hasArg("redirect")) {
        server.sendHeader("Location", server.arg("back") == "setup" ? "/setup?step=6" : "/status");
        server.send(303, "text/plain", "see /status");
        return;
    }
    char body[96];
    snprintf(body, sizeof(body), "{\"ok\":%s,\"state\":\"%s\"}", ok ? "true" : "false",
             !id ? "" : rfStateOf(id) == RF_STATE_MINE ? "mine" : rfStateOf(id) == RF_STATE_HIDDEN ? "hidden" : "received");
    server.send(ok ? 200 : 409, "application/json", body);
}

// Settings → Display: switch the display on as with a PRG press (for a node
// whose button is behind a closed case); loop() does it (web_api.h)
void handleDisplayWake()
{
    gDisplayWakeRequest = true;
    server.send(200, "text/plain", "ok");
}

void handleLogClear()
{
    dbgSerial.clear();
    server.send(200, "text/plain", "cleared");
}

// The dashboard (its own texts in chart_page.h) with the device's Language setting
// in the cookie wnDev ('' = Auto); the page hides its body until the language is in (first paint, chart_page.h).
void handleChartPage()
{
    // first visits after a new start / factory reset: the setup wizard (once per browser session)
    if (wizardAutoStart(gCfg, wizardCookieShown(server.header("Cookie").c_str(), wizardBootId()), requestOnAp() && !apSetupActive())) {
        // language, password and network done (the node is reachable here by its address): on with the optional steps
        server.sendHeader("Location", gCfg.webAdminPass[0] && wifiIsConnected() ? "/setup?step=4" : "/setup");
        server.send(302);
        return;
    }
    // the device language for the page's script (the page itself is a fixed gzip file)
    if (uiLangToLang(gCfg.uiLang) >= 0)
        server.sendHeader("Set-Cookie", String("wnDev=") + langCode((uint8_t)uiLangToLang(gCfg.uiLang)) + "; Path=/; SameSite=Lax");
    else
        server.sendHeader("Set-Cookie", "wnDev=; Path=/; Max-Age=0; SameSite=Lax");
    sendGzipAsset(server, CHART_PAGE_GZ, CHART_PAGE_GZ_LEN, CHART_PAGE_LEN, "text/html; charset=utf-8", "no-store");
}

// /chart itself moved to "/" (it's the page most visitors actually want) —
// redirect rather than 404 for anything that bookmarked/linked the old path.
void handleChartRedirect()
{
    server.sendHeader("Location", "/");
    server.send(302);
}

// ---------------------------------------------------------------------------
// Settings page: every setting except the WiFi network itself (SSID/
// password live in ESP-IDF's own storage and are changed via the setup
// access point / wizard). The guided wind-direction calibration (/calibrate) and the
// decoder download (/decoder) are served by portal_pages.h / portal.cpp,
// linked from here. Gated by the admin password (requireAuth).
//
// Two kinds of fields, marked per section:
//  - live:    applied immediately, no restart (operational parameters via
//             applyParam() — same validation as LoRaWAN downlink 0x10 / the
//             MQTT "set" command — plus calibration, weather networks, time,
//             admin password)
//  - restart: LoRaWAN keys/region, network/MQTT, PCB revision — only read at
//             boot, so the node saves and restarts (losing the in-RAM chart
//             history) when any of them actually changed
//
// Passwords/keys are never sent back to the browser: secret fields render
// empty, an empty submission keeps the stored value, and optional secrets
// get an explicit "remove" checkbox. wifiEn/webApiEn can only be switched
// off (System) with a confirmation and while LoRaWAN is joined
// (radioOffCheck(), net_check.h) - the page locks itself out.
// ---------------------------------------------------------------------------

// Same list as isSupportedRegion() (config.cpp), for the <select>.
const char* const LORA_REGIONS[] = { "EU868", "US915", "AU915", "AS923", "IN865", "KR920", "CN470" };

// A field that applies live inside a section tagged "restart" (the section
// tag says what its fields do; a live field among restart ones is marked
// itself): labelStart() adds the small live tag.
bool liveField = false;

// A hint with a short part (always shown) and the long part in a small closed
// <details> (works without JS): the short text must stand on its own, the long
// one keeps all the facts. Both come from i18n (key and key_more).
String hintMoreText(const String& shortTxt, const String& moreTxt)
{
    String s = shortTxt;
    s += "<details class='more'><summary>"; s += T(T_c_more); s += "</summary>"; s += moreTxt; s += "</details>";
    return s;
}
// The long part of a fixed hint is not part of the page (74 of them were 20 KB): the closed <details> carries its text id, the page script
// fetches GET /api/settings/hint?id=<n> when it is opened first.
String hintMore(TextId shortId, TextId moreId)
{
    String s = T(shortId);
    s += "<details class='more' data-m='"; s += (unsigned)moreId; s += "'><summary>"; s += T(T_c_more); s += "</summary></details>";
    return s;
}

// tag = false: an action section without settings (e.g. the firmware upload),
// so neither "live" nor "restart" applies.
// folded = true: a diagnostics section, closed with its heading visible (works
// without JS); it ends with "</details></section>".
// Size of the settings page by section (a debug aid: the page was 373 KB once and the ESP's web server has little room): the
// section that just ended is recorded when the next one starts; settingsPageSizeLog() prints them after the page.
struct SectionSize { const char* title; size_t bytes; };
SectionSize gSectionSizes[40];
int         gSectionCount = 0;
size_t      gSectionAt = 0;
void sectionSizeMark(HtmlOut& html, const char* next)
{
    if (html.bytes() < gSectionAt) gSectionCount = 0;   // a new page
    if (gSectionCount > 0) gSectionSizes[gSectionCount - 1].bytes = html.bytes() - gSectionAt;
    if (gSectionCount < 40) gSectionSizes[gSectionCount++] = { next, 0 };
    gSectionAt = html.bytes();
}
void settingsPageSizeLog(HtmlOut& html)
{
    sectionSizeMark(html, "");
    gSectionCount--;
    dbgSerial.printf("Settings page: %u bytes;", (unsigned)html.bytes());
    for (int i = 0; i < gSectionCount; i++) if (gSectionSizes[i].bytes >= 4096) dbgSerial.printf(" %.28s=%u", gSectionSizes[i].title, (unsigned)gSectionSizes[i].bytes);
    dbgSerial.println();
    gSectionCount = 0; gSectionAt = 0;
}
// open = a folded section that starts open (the function is on); the page script also opens it when the URL hash points into it.
// status = a one-line state in the summary of a folded section ("on · last OK 12 s ago"), readable without opening it.
void sectionStart(HtmlOut& html, const char* title, bool restart, const char* note = nullptr,
                  bool tag = true, const char* id = nullptr, bool folded = false, bool open = false, const char* status = nullptr)
{
    sectionSizeMark(html, title);
    html += "<section";
    if (id) { html += " id='"; html += id; html += "'"; }
    html += folded ? (open ? "><details class='fold' open><summary><h4>" : "><details class='fold'><summary><h4>") : "><h4>";
    html += title;
    if (tag) {
        html += restart ? "<span class='tag restart'>" : "<span class='tag live'>";
        html += T(restart ? T_c_tag_restart : T_c_tag_live);
        html += "</span>";
    }
    html += "</h4>";
    if (folded) {
        if (status && status[0]) { html += "<span class='ovs'>"; html += status; html += "</span>"; }
        html += "</summary>";
    }
    if (note) { html += "<div class='dim note'>"; html += note; html += "</div>"; }
}

// Dependent fields: while gDep is set, the fields get data-dep and are shown
// only when the condition holds (script in pageStart(); without JS all stay
// visible). Syntax: "name=v1|v2", "name!=v" (v may be empty: "not empty"),
// conditions joined with "&", alternatives with ",". Hidden fields are still
// posted with their (unchanged) values - the POST handler works as before.
const char* gDep = nullptr;
struct DepScope {
    const char* prev;
    explicit DepScope(const char* d) : prev(gDep) { gDep = d; }
    ~DepScope() { gDep = prev; }
};

void sectionEnd(HtmlOut& html, bool folded) { html += folded ? "</details></section>" : "</section>"; }

// The overview of a tab (Sources, Outputs): one row per source / output: name, state, a jump link to its section (which opens).
void overviewStart(HtmlOut& html) { html += "<table class='rft ov'>"; }
void overviewRow(HtmlOut& html, const char* name, const String& state, const char* anchor)
{
    html += "<tr><td>"; html += name; html += "</td><td>"; html += state; html += "</td><td><a href='#"; html += anchor; html += "'>&darr;</a></td></tr>";
}
void overviewEnd(HtmlOut& html) { html += "</table>"; }
// "on · detail" / "off" for an overview row
String ovState(bool on, const String& detail = String())
{
    if (!on) return String(T(T_c_off));
    String t = T(T_c_on);
    if (detail.length()) { t += " &middot; "; t += detail; }
    return t;
}

// "last OK 12 s ago" / "nothing yet" of an output (out_status.h)
String outLastText(OutId o)
{
    const OutStatus& st = outSnapshotForWebTask()[o];
    return st.hasOk ? TF(T_st_out_last_ok, agoText(st.okMs)) : String(T(T_set_ov_nothing_yet));
}

void labelStart(HtmlOut& html, const char* label, const char* hint)
{
    html += "<label";
    if (gDep) { html += " data-dep='"; html += gDep; html += "'"; }
    html += "><span>"; html += label;
    if (liveField) { html += "<span class='tag live'>"; html += T(T_c_tag_live); html += "</span>"; }
    if (hint) { html += "<small>"; html += hint; html += "</small>"; }
    html += "</span>";
}

// Templates with placeholders (OLED screens, custom uploads, alarm texts,
// webhook): stored with a sensor's internal ID ("{@L3F9A2C.temp}"), shown
// and typed with its custom ID ("{garten.temp}"; names.h). The older spellings
// ({garten_temp}, {rf3_temp}) are rewritten once at boot and on a restore (config_migrate.h);
// typed into a form they are refused with the current spelling as the hint (phStore()).
String phShow(const char* stored)
{
    const size_t n = strlen(stored) * 2 + 24;   // a key may be longer than "@" + the internal ID
    std::unique_ptr<char[]> b(new (std::nothrow) char[n]);
    if (!b) return String(stored);
    lsWithTable([&](const LogicalSensorTable& t) { namesToShown(t, stored, b.get(), n); });
    return String(b.get());
}
// Names of network values not received yet in what this save stores (formulas, placeholder templates): a note, not
// an error (pool_names.h). Collected while the POST is processed, shown with the result.
char gNotReceived[160];
int gChartAdded = -1;   // the dashboard chart a Values-tab 📈 just created (its index), shown with a link after the save
void noteNotReceived(const char* text, bool inBraces) { notReceivedNames(text, inBraces, gNotReceived, sizeof(gNotReceived)); }
String notReceivedMessage()
{
    String m;
    for (const char* p = gNotReceived; *p;) {
        const char* e = strstr(p, ", ");
        const String name = e ? String(p).substring(0, (unsigned)(e - p)) : String(p);
        if (m.length()) m += "<br>";
        m += TF(T_set_pool_not_received, name);
        if (!e) break;
        p = e + 2;
    }
    return m;
}
// An older name spelling typed into a form (names.h): refused, with the current spelling as the hint; collected while the POST
// is processed, shown with the result (like gNotReceived).
char gOldName[2][48];   // [0] what was typed, [1] what to write
void noteOldName(const char* typed, const char* use)
{
    if (gOldName[0][0]) return;
    strlcpy(gOldName[0], typed, sizeof(gOldName[0]));
    strlcpy(gOldName[1], use, sizeof(gOldName[1]));
}
String oldNameMessage() { return gOldName[0][0] ? "<br>" + TF(T_set_old_name, String(gOldName[0]), String(gOldName[1])) : String(); }
// After a Values-tab 📈: where the new chart is (the end of the dashboard) and that it fills with the history from now on.
String chartAddedMessage(int n) { return n >= 0 ? "<br>" + TF(T_set_chart_added, String(n)) : String(); }
// the current spelling of an older one ("" = not an older spelling of a sensor in the list); bareProbe: a virtual sensor's "ds1"
String oldNameUse(const char* name, bool bareProbe)
{
    char use[48] = "";
    if (cmViewHint(name, use, sizeof use)) return String(use);   // station.rain_day -> station.rain.today
    NameOld o = NO_NONE;
    lsWithTable([&](const LogicalSensorTable& t) { o = nameOldSpelling(t, name, bareProbe, false, use, sizeof(use)); });
    return o == NO_REWRITE ? String(use) : String();
}
// typed -> stored form; fit = false: longer than cap - 1 bytes, or an older name spelling (refused, see above)
String phStore(const String& typed, size_t cap, bool& fit)
{
    noteNotReceived(typed.c_str(), true);
    std::unique_ptr<char[]> b(new (std::nothrow) char[cap]);
    if (!b) { fit = false; return typed; }
    NameHint hint;
    lsWithTable([&](const LogicalSensorTable& t) { fit = namesToStored(t, typed.c_str(), b.get(), cap, &hint); });
    if (hint.old[0]) { noteOldName(hint.old, hint.use); fit = false; }
    else {   // a template that names an old station row: {station.rain_day}
        char use[48];
        for (const char* p = typed.c_str(); (p = strstr(p, "{station.")) != nullptr; p++) {
            const char* e = p + 1;
            while (*e && *e != '}' && *e != ':') e++;
            char nm[48];
            const size_t n = (size_t)(e - (p + 1));
            if (n >= sizeof nm) continue;
            memcpy(nm, p + 1, n); nm[n] = '\0';
            if (cmViewHint(nm, use, sizeof use)) { noteOldName(nm, use); fit = false; break; }
        }
    }
    return String(b.get());
}

// The hint of a sensor-type constant (pulse factor, UV slope / offset): the fine correction of the single device is the ± of its value row
static String fineCorrHint(const char* base) {
    String h = base; h += " &middot; <a href='/api/settings?tab=values'>"; h += T(T_set_fine_corr); h += "</a>";
    return h;
}

void fieldText(HtmlOut& html, const char* name, const char* label, const String& value,
               size_t maxLen, const char* hint = nullptr, const char* type = "text")
{
    capture(name, value);
    labelStart(html, label, hint);
    html += "<input type='"; html += type; html += "' name='"; html += name; formAttr(html); html += "' value='";
    appendEscaped(html, value.c_str());
    html += "' maxlength='"; html += (unsigned)maxLen; html += "'";
    if (!strcmp(type, "number")) html += " step='any'";
    html += "></label>";
}

void fieldCheck(HtmlOut& html, const char* name, const char* label, bool checked, const char* hint = nullptr)
{
    capture(name, checked ? "1" : "0");
    labelStart(html, label, hint);
    html += "<input type='checkbox' name='"; html += name; formAttr(html); html += "'";
    if (checked) html += " checked";
    // sent after the checkbox: arg() returns the first value ("on" if
    // checked), so a missing field means "not in this form", not "off"
    html += "><input type='hidden' name='"; html += name; formAttr(html); html += "' value='0'></label>";
}

struct Option { int value; const char* text; };

void fieldSelect(HtmlOut& html, const char* name, const char* label, int current,
                 const Option* opts, size_t count, const char* hint = nullptr)
{
    capture(name, String(current));
    labelStart(html, label, hint);
    html += "<select name='"; html += name; formAttr(html); html += "'>";
    for (size_t i = 0; i < count; i++) {
        html += "<option value='"; html += opts[i].value; html += "'";
        if (opts[i].value == current) html += " selected";
        html += ">"; html += opts[i].text; html += "</option>";
    }
    html += "</select></label>";
}

// Time zone: a list of common zones (tz_list.h) that fills the POSIX text
// field "tz", which is what is posted and stored (the select has no name).
// Without JavaScript only the text field shows. A stored string that is not
// in the list selects "Other" and keeps the text field visible.
// window.tzSync() re-reads the text field (the wizard's browser suggestion).
void fieldTimeZone(HtmlOut& html, const char* name, const char* current, size_t maxLen, const char* otherHint)
{
    html += "<div id='tzsw' style='display:none'>";
    labelStart(html, T(T_set_tz_select), nullptr);
    html += "<select id='tzsel'>";
    for (int i = 0; i < TZ_ZONE_COUNT; i++) {
        html += "<option value='"; appendEscaped(html, TZ_ZONES[i].posix); html += "'>"; html += TZ_ZONES[i].label; html += "</option>";
    }
    html += "<option value=''>"; html += T(T_set_tz_other); html += "</option></select></label></div>";
    fieldText(html, name, T(T_set_time_zone_posix_tz), current, maxLen, otherHint);
    html += "<script>(function(){var s=document.getElementById('tzsel'),i=document.querySelector('input[name=tz]');if(!s||!i)return;"
            "var l=i.parentNode,w=document.getElementById('tzsw');"
            "function sync(){s.value=i.value;if(s.value!==i.value)s.value='';l.style.display=s.value===''?'':'none';}"
            "s.onchange=function(){if(s.value!=='')i.value=s.value;sync();};"
            "window.tzSync=sync;w.style.display='contents';sync();})();</script>";
}

// The stored value of a write-only field - for a backup that includes secrets.
String secretValue(const char* name)
{
    static const struct { const char* name; const char* value; } secrets[] = {
        { "webadminpw", gCfg.webAdminPass }, { "mqttpass", gCfg.mqttPass }, { "awkpass", gCfg.awekasPass },
        { "wukey", gCfg.wuStationKey }, { "wckey", gCfg.wcloudKey }, { "wnpkey", gCfg.wnetproKey }, { "hwapw", gCfg.hwaPass },
        { "windypw", gCfg.windyPass }, { "osemtok", gCfg.osemToken }, { "influxtok", gCfg.influxToken },
        { "appass", gCfg.apPass }, { "ultxkey", gCfg.linkTxKey } };   // every name of backupIsSecret() (settings_backup.cpp)
    for (const auto& e : secrets) if (!strcmp(e.name, name)) return e.value;
    if (!strcmp(name, "appkey")) {
        char hex[33];
        for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02X", gCfg.appKey[i]);
        return hex;
    }
    if (!strcmp(name, "wifipass")) return wifiCurrentPassword();
    if (!strcmp(name, "httpskey")) { HttpsPem pem; httpsPemLoad(pem); return pem.key; }
    if (!strcmp(name, "wowpin")) return gCfg.wowPin;
    if (name[0] == 'n' && name[1] == 's' && name[2] >= '0' && name[2] < '0' + NET_SLOTS && name[3] == 'l' && name[4] == 'k' && !name[5]) {   // a UWN-Link slot's AES key
        NetGuard ng;
        return gCfg.net[name[2] - '0'].type == NET_LINK ? String(gCfg.net[name[2] - '0'].ttn.apiKey) : String();
    }
    if (name[0] == 'n' && name[1] == 's' && name[2] >= '0' && name[2] < '0' + NET_SLOTS && name[3] == 'k') {   // a TTN network sensor's API key
        NetGuard ng;
        return gCfg.net[name[2] - '0'].format == NET_FMT_TTN ? String(gCfg.net[name[2] - '0'].ttn.apiKey) : String();
    }
    String v;
    alarmsLock();
    const AlarmChannels& ch = alarmsChannels();
    if      (!strcmp(name, "nttok"))  v = ch.ntfyToken;
    else if (!strcmp(name, "potok"))  v = ch.poToken;
    else if (!strcmp(name, "pouser")) v = ch.poUser;
    else if (!strcmp(name, "tgtok"))  v = ch.tgToken;
    else if (!strcmp(name, "whurl"))  v = ch.whUrl;
    alarmsUnlock();
    if (v.length()) return v;
    if (!strncmp(name, "cu", 2) && name[2] >= '0' && name[2] < '0' + CUSTOM_UPLOADS && !strcmp(name + 3, "url")) {
        customUploadLock();
        v = customUploads()[name[2] - '0'].url;
        customUploadUnlock();
    }
    return v;
    return String();
}

void fieldSecret(HtmlOut& html, const char* name, const char* label, bool isSet, bool clearable,
                 size_t maxLen, const char* hint = nullptr)
{
    if (gCaptureSecrets && backupIsSecret(name)) { String v = secretValue(name); if (v.length()) capture(name, v); }
    labelStart(html, label, hint);
    html += "<span><input type='password' autocomplete='new-password' name='"; html += name; formAttr(html);
    html += "' maxlength='"; html += (unsigned)maxLen;
    html += "' placeholder='"; html += T(isSet ? T_set_pw_set : T_set_pw_not_set); html += "'>";
    if (clearable && isSet) {
        html += "<span class='clear'><input type='checkbox' name='"; html += name; html += "_clear";
        formAttr(html); html += "'>"; html += T(T_set_remove); html += "</span>";
    }
    html += "</span></label>";
}

void fieldReadonly(HtmlOut& html, const char* label, const String& value, const char* hint = nullptr)
{
    labelStart(html, label, hint);
    html += "<span class='ro'>"; html += value; html += "</span></label>";
}

String hexOf(uint64_t v)
{
    char buf[17];
    uint64ToHex(v, buf, sizeof(buf));
    return buf;
}

// ---- Wireless sensor table (settings, tab Sensors) ----

// "WS90", "Bresser type 1", "IT+" ...
String rfKindText(const RfSensorReading& r)
{
    if (r.model) return r.model;
    if (r.proto == RF_PROTO_BRESSER) return TF(T_set_bresser_type, String(r.type));
    return rfProtoName(r.proto);
}

// The sensor has a value of the fixed key k (the pool's, value_read.h: a stale one too).
static bool rfHasKey(uint32_t id, VrdKey k) { float v; bool fresh; return vrdPeek(id, RF_KEYS[k].key, v, fresh); }

// Short values for the table: "12.3 &deg;C &middot; 70 % &middot; ..."
String rfValuesShort(const RfSensorReading& r)
{
    String v;
    auto add = [&v](const String& t) { if (v.length()) v += " &middot; "; v += t; };
    float x;
    bool fresh;
    auto pk = [&](VrdKey k) { return vrdPeek(r.id, RF_KEYS[k].key, x, fresh); };   // the pool's value (value_read.h)
    if (pk(VK_TEMP))    add(String(temperatureForOutput(x, gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg));
    if (pk(VK_HUM))     add(String((int)lroundf(x)) + " %");
    if (pk(VK_WIND))    add(TF(T_set_tv_wind, String(windSpeedForOutput(x, gCfg), 1) + " " + windSpeedUnitLabel(gCfg)));
    RfSensorStats st;   // today (rf_sensors.h)
    rfSensorStats(r, st);
    if (pk(VK_RAIN)) {
        if (st.hasRainToday) add(TF(T_st_rf_rain_today, String(rainForOutput(st.rainTodayMm, gCfg), 1) + " " + rainUnitLabel(gCfg)));
        else add(TF(T_st_rain_total, String(rainForOutput(x, gCfg), 1) + " " + rainUnitLabel(gCfg)));
    }
    if (pk(VK_PRESS))   add(String(pressureForOutput(x, gCfg), gCfg.unitSystem == 1 ? 2 : 1) + " " + pressureUnitLabel(gCfg));
    if (pk(VK_LUX))     add(String((long)lroundf(x)) + " lx");
    if (pk(VK_MOIST))   add(TF(T_set_tv_soil, String((int)lroundf(x))));
    if (pk(VK_PM25))    add("PM2.5 " + String(x, 0) + " &micro;g/m&sup3;");
    if (pk(VK_CO2))     add("CO2 " + String((long)lroundf(x)) + " ppm");
    // the single-purpose sensors' values (WN35 leaf wetness, WH52 conductivity, LDS01 distance, UV): without them such a sensor showed nothing
    if (pk(VK_UV))      add("UV " + String(x, 1));
    if (pk(VK_LEAF))    add(TF(T_st_leaf_wetness, String((int)lroundf(x))));
    if (pk(VK_EC))      add("EC " + String((long)lroundf(x)) + " &micro;S/cm");
    if (pk(VK_DIST))    add(TF(T_st_distance, String((long)lroundf(x))));
    if (r.hasLeak)      add(r.leak ? String("<b>") + T(T_st_leak) + "</b>" : String(T(T_st_dry)));
    if (st.hasStrikesToday) add(TF(T_st_strikes_today, String(st.strikesToday)));
    if (!r.batteryOk)   add(T(T_set_battery_low));
    return v;
}

void rfStateSelect(HtmlOut& html, const char* id, RfSensorState st)
{
    static const char* const vals[3]  = { "r", "m", "h" };
    const char* const texts[3] = { T(T_opt_9675_received), T(T_set_9733_mine), T(T_opt_10005_hidden) };
    html += "<select name='rfst_"; html += id; html += "'>";
    for (int k : { 1, 0, 2 }) {
        html += "<option value='"; html += vals[k]; html += "'";
        if (k == (int)st) html += " selected";
        html += ">"; html += texts[k]; html += "</option>";
    }
    html += "</select><input type='hidden' name='rfso_"; html += id; html += "' value='"; html += vals[st]; html += "'>";
}


// The ★ order control of a row (radio table and sensor list): one position select that jumps straight there (form_ui.h posts it as
// rfmoveto and brings the page back to the row `rowId` after the reload). The server still takes rfmove (+-1) from API clients.
static void moveControls(HtmlOut& html, const char* ids, int pos, int total, const char* rowId)
{
    if (total < 2) return;
    html += "<select class='mvpos' data-id='"; html += ids; html += "' data-back='"; html += rowId; html += "' title='"; html += T(T_set_move_to); html += "'>";
    for (int k = 0; k < total; k++) { html += "<option value='"; html += k + 1; html += "'"; if (k == pos) html += " selected"; html += ">"; html += k + 1; html += "</option>"; }
    html += "</select>";
}

void addRfSensorTable(HtmlOut& html)
{
    sectionStart(html, T(T_set_wireless_sensors), false,
                 hintMore(T_set_9733_mine_numbered_first_in, T_set_9733_mine_numbered_first_in_more).c_str(), true, "rftable");
    const unsigned long now = millis();
    // (re-bind, "replaces ...?" and the shared radio ID of a ★ sensor: its row in the sensor list, Sensors tab)
    html += "<table class='rft'><tr><th>#</th><th>"; html += T(T_set_th_state); html += "</th><th>"; html += T(T_set_th_radio_id); html += "</th><th>";
    html += T(T_set_th_name); html += "</th><th title='"; html += T(T_set_th_minrssi_hint); html += "'>";
    html += T(T_set_th_minrssi); html += "</th><th>";
    html += T(T_set_th_sensor); html += "</th><th class='hm'>"; html += T(T_set_th_signal); html += "</th><th class='hm'>";
    html += T(T_set_th_values); html += "</th><th></th></tr>";
    const std::vector<uint32_t> mine = lsMineIdList();
    bool any = false;
    auto row = [&](int slot, uint32_t id, int idx, RfSensorState st, size_t minePos) {
        any = true;
        RfBox rdBox; RfSensorReading& rd = *rdBox;   // the entry, copied once for the whole row
        const bool have = idx >= 0 && rfRead(idx, rd);
        char ids[12];
        snprintf(ids, sizeof(ids), "%08lX", (unsigned long)id);
        html += "<tr id='rfr_"; html += ids; html += "'><td>";
        if (slot >= 0) html += String(slot + 1);
        html += "</td><td>";
        rfStateSelect(html, ids, st);
        html += "</td><td class='num'>"; html += ids;
        LogicalSensor lsEntry;   // logical sensor: internal ID, re-bind (radio ID)
        const int ls = st == RF_STATE_MINE && lsGetBySourceId(id, lsEntry) ? 0 : -1;
        if (ls >= 0) {
            html += "<br><small class='dim' title='"; html += T(T_set_internal_id); html += "'>"; html += lsEntry.internalId; html += "</small>";
        }
        uint32_t eco;
        if (rfEcowittId(id, eco) && (!have || rd.proto == RF_PROTO_FINEOFFSET)) {
            char e[8]; snprintf(e, sizeof(e), "%lX", (unsigned long)eco);
            html += "<br><small class='dim'>Ecowitt "; html += e; html += "</small>";
        }
        if (ls < 0 && rfTwinIndex(id) >= 0) {   // IT+ ID shared with another received sensor (rfItPlusTwin()); a ★ one: in the sensor list
            html += "<br><small style='color:var(--warn)' title='"; html += T(T_set_rf_twin_hint); html += "'>&#9888; ";
            html += T(T_set_rf_twin); html += "</small>";
        }
        // user-defined name (rf_names.h); a ★ sensor's name and custom ID are edited in the sensor list
        html += "</td><td>";
        if (ls < 0) {
            html += "<input name='rfname_"; html += ids; html += "' maxlength='24' size='10' placeholder='"; html += T(T_set_th_name);
            html += "' value='"; appendEscaped(html, rfNameOf(id)); html += "'>";
        } else {
            const LogicalSensor& le = lsEntry;
            html += "<b>"; appendEscaped(html, le.displayName[0] ? le.displayName : le.customId); html += "</b>";
            // running totals (counter_store.h): a start value, e.g. the console's; the shown value goes along so
            // that only a typed change is applied (the total may grow between showing and saving)
            float totRain = 0.0f;
            uint32_t totHeat = 0;
            const bool hasTotRain = ctGetRain(lsEntry.internalId, totRain), hasTotHeat = ctGetHeat(lsEntry.internalId, totHeat);
            const RfSensorReading* sr = have ? &rd : nullptr;
            auto totalField = [&](const char* key, TextId label, const String& value, const char* unit) {
                html += "<br><small class='dim'>"; html += T(label); html += "</small> <span style='white-space:nowrap'><input name='"; html += key;
                html += lsEntry.internalId; html += "' size='7' inputmode='decimal' title='"; html += T(T_set_total_hint);
                html += "' value='"; html += value; html += "'><input type='hidden' name='"; html += key; html += "o_";
                html += lsEntry.internalId; html += "' value='"; html += value; html += "'>";
                if (unit) { html += " "; html += unit; }
                html += "</span>";
            };
            float poolRain;
            bool poolRainFresh;
            const bool hasPoolRain = sr && vrdPeek(id, "rain", poolRain, poolRainFresh);   // the sensor's rain value (value_read.h)
            if (hasPoolRain || hasTotRain)
                totalField("rftotr_", T_set_total_rain, String(rainForOutput(hasTotRain ? totRain : poolRain, gCfg), 1), rainUnitLabel(gCfg));
            if ((sr && sr->hasHeatCount) || hasTotHeat)
                totalField("rftoth_", T_set_total_heat, String(hasTotHeat ? totHeat : sr->heatCount), nullptr);
        }
        {   // what stays with the sensor (calibration.h: rfCal): the rain preset and the soil moisture calibration; the offsets and factors of its
            // values are corrections of the Values tab

            RfCal cal;
            rfCalGet(gCfg.rfCal, id, cal);
            const RfSensorReading* r = have ? &rd : nullptr;
            const bool preset = cal.wn20 || cal.wh40;
            const bool showT = false, showH = false, showWind = false, showUv = false, showLux = false,   // (the posted snapshot keeps their empty places)
                       showRain = !r || rfHasKey(id, VK_RAIN) || preset,
                       showAd = (r && rfHasKey(id, VK_MOIST)) || cal.ad0 != cal.ad100;
            if (showRain || showAd) {
                auto num = [](double v, int dec) { String t = String(v, dec); if (t.indexOf('.') >= 0) { while (t.endsWith("0")) t.remove(t.length() - 1); if (t.endsWith(".")) t.remove(t.length() - 1); } return t; };
                const String vt, vh, vr, vw, vu, vl,
                             va = cal.ad0 != cal.ad100 ? String(cal.ad0) : String(), vb = cal.ad0 != cal.ad100 ? String(cal.ad100) : String();
                const int pr = cal.wn20 ? 1 : 0;
                String sum;   // summary: what is set
                auto part = [&](const String& p) { if (sum.length()) sum += " &middot; "; sum += p; };
                if (pr) part("WN20");
                if (cal.ad0 != cal.ad100) part("AD " + va + "&ndash;" + vb);
                // what was shown, for the save: a row is applied only if its values were changed (rfco_)
                String snap;
                html += "<details class='corr'><summary>"; html += T(T_set_corr);
                if (sum.length()) { html += ": <b>"; html += sum; html += "</b>"; }
                html += "</summary>";
                auto field = [&](bool show, char key, TextId label, const String& v, const char* step) {
                    snap += '|';
                    if (!show) return;
                    snap += v;
                    html += "<small class='dim'>"; html += T(label); html += "</small> <input type='number' step='"; html += step;
                    html += "' name='rfc"; html += key; html += "_"; html += ids; html += "' value='"; html += v; html += "'><br>";
                };
                field(showT, 't', T_set_corr_t, vt, "any"); field(showH, 'h', T_set_corr_h, vh, "any");
                field(showRain, 'r', T_set_corr_rain, vr, "any"); field(showWind, 'w', T_set_corr_wind, vw, "any");
                field(showUv, 'u', T_set_corr_uv, vu, "any"); field(showLux, 'l', T_set_corr_lux, vl, "any");
                field(showAd, 'a', T_set_corr_ad0, va, "1"); field(showAd, 'b', T_set_corr_ad100, vb, "1");
                if (showRain) {
                    html += "<small class='dim'>"; html += T(T_set_corr_preset); html += "</small> <select name='rfcp_"; html += ids; html += "'>";
                    const TextId pl[2] = { T_set_corr_preset_none, T_set_corr_preset_wn20 };
                    for (int k = 0; k < 2; k++) {
                        html += "<option value='"; html += k; html += "'"; if (k == pr) html += " selected"; html += ">"; html += T(pl[k]); html += "</option>";
                    }
                    html += "</select><br>";
                    snap += String(pr);
                }
                html += "<small class='dim'>"; html += hintMore(T_set_corr_hint, T_set_corr_hint_more).c_str(); html += "</small>";
                html += "<input type='hidden' name='rfco_"; html += ids; html += "' value='"; html += snap; html += "'></details>";
            }
        }
        html += "</td>";
        // minimum signal (rf_minrssi.h)
        html += "<td><input name='rfminrssi_"; html += ids; html += "' maxlength='4' size='4' placeholder='&ndash;' value='";
        if (const int mr = rfMinRssiOf(id)) html += String(mr);
        html += "'></td><td>";
        if (have) {
            const RfSensorReading& r = rd;
            html += rfKindText(r) + "</td><td class='hm'>" + (rfNoRadio(r.proto) && r.proto != RF_PROTO_TTN && r.proto != RF_PROTO_LINK ? String() : String(r.rssi, 0) + " dBm &middot; ") + agoText(r.lastMs) +
                    "</td><td class='hm'>" + rfValuesShort(r);
        } else if (const int ns = netSlotOfId(id); ns >= 0) {   // ★ network sensor (not in the radio table): kind and freshness from its state
            uint8_t type, fmt;
            { NetGuard ng; type = (uint8_t)gCfg.net[ns].type; fmt = (uint8_t)gCfg.net[ns].format; }
            const NetSlotStatus nst = gNetStatus[ns];
            html += String(T(T_set_ov_net)) + " &middot; " +
                    (netKindName(type, fmt)[0] ? netKindName(type, fmt) : T(T_se_off)) + "</td><td class='hm'>";
            html += nst.received ? agoText(nst.lastOkMs) : String(T(T_st_net_never));
            html += "</td><td class='hm'>";
        } else if (compSlotOfId(id) >= 0) {   // ★ computed group
            html += "<span class='dim'>"; html += T(T_cs_kind); html += "</span></td><td class='hm'></td><td class='hm'>";
        } else {
            html += "<span class='dim'>"; html += T(T_set_not_received); html += "</span></td><td class='hm'></td><td class='hm'>";
        }
        html += "</td><td>";
        if (st == RF_STATE_MINE) {
            char rid[16]; snprintf(rid, sizeof(rid), "rfr_%s", ids);
            moveControls(html, ids, (int)minePos, (int)mine.size(), rid);
        }
        html += "</td></tr>";
    };
    for (size_t k = 0; k < mine.size(); k++) {
        row((int)k, mine[k], rfIndexOf(mine[k]), RF_STATE_MINE, k);
    }
    for (int slot = (int)mine.size(); slot < RF_MAX_SENSORS; slot++) {
        int idx = rfSensorIndexForSlot(slot);
        if (idx >= 0) row(slot, rfIdAt(idx), idx, RF_STATE_RECEIVED, 0);
    }
    for (int i = 0; i < RF_MAX_SENSORS; i++) {   // beyond number 32 (no slot): still listed
        const uint32_t rid = rfIdAt(i);
        if (rid && rfSlotOfIndex(i) < 0 && rfStateOf(rid) != RF_STATE_MINE) row(-1, rid, i, RF_STATE_RECEIVED, 0);
    }
    html += "</table>";
    if (!any) { html += "<p class='dim' id='rfnone'>"; html += T(T_set_no_sensor_yet); html += "</p>"; }
    if (rfOnlyMineActive()) { html += "<p class='dim'>"; html += T(T_set_only_mine_note); html += "</p>"; }

    int hiddenNear = 0;
    for (const RfHiddenSeen& h : gRfHidden)
        if (rfHiddenSeenInRange(h, now)) hiddenNear++;
    html += "<details><summary>" + TF(T_set_hidden_in_range, String(hiddenNear)) + "</summary>";
    if (hiddenNear) {
        html += "<table class='rft'>";
        for (const RfHiddenSeen& h : gRfHidden) {
            if (!rfHiddenSeenInRange(h, now)) continue;
            char ids[12];
            snprintf(ids, sizeof(ids), "%08lX", (unsigned long)h.id);
            html += "<tr><td>";
            rfStateSelect(html, ids, RF_STATE_HIDDEN);
            html += "</td><td class='num'>"; html += ids; html += "</td><td>"; html += h.model ? h.model : "";
            html += "</td><td>" + String(h.rssi, 0) + " dBm &middot; " + agoText(h.lastMs) + "</td></tr>";
        }
        html += "</table><p class='dim'>"; html += T(T_set_unhide_note); html += "</p>";
    }
    // all hidden IDs as text, folded: the bulk way, and IDs of sensors that are not in range (hide a neighbour in advance, also by Ecowitt short ID)
    html += "<details><summary>"; html += T(T_set_hidden_ids_as_text); html += "</summary>";
    fieldText  (html, "rfignore", T(T_set_hidden_ids_as_text), gCfg.rfIgnore, sizeof(gCfg.rfIgnore) - 1, T(T_set_hex_comma_separated_max_322));
    html += "</details></details>";
    // what the sensor table edits per row (names and minimum signal of received-only sensors, corrections) is stored as lists; a backup holds
    // the lists as text, a restore reads them as before (the settings POST takes rfnames / rfminrssi / rfcal)
    capture("rfnames", String(gCfg.rfNames));
    capture("rfminrssi", String(gCfg.rfMinRssi));
    {
        constexpr size_t RFC_LEN = 2400;   // the text form with gains is longer than the stored one
        std::unique_ptr<char[]> rfc(new (std::nothrow) char[RFC_LEN]);
        if (rfc) { rfCalFormatText(gCfg.rfCal, rfc.get(), RFC_LEN); capture("rfcal", String(rfc.get())); }
    }
    html += "</section>";
}

// What the table of the Reception tab lists, by kind: the ★ sensors (radio, network, computed: the kind column of addRfSensorTable) and
// the other received radio sensors. The overview's count comes from here, so it says what the table shows.
struct RfTableCount { int radio = 0, net = 0, comp = 0; int total() const { return radio + net + comp; } };
static RfTableCount rfTableCount()
{
    RfTableCount c;
    for (const uint32_t id : lsMineIdList()) {
        if (rfIndexOf(id) >= 0) c.radio++;
        else if (netSlotOfId(id) >= 0) c.net++;
        else if (compSlotOfId(id) >= 0) c.comp++;
        else c.radio++;   // a ★ radio sensor not heard just now
    }
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        const uint32_t id = rfIdAt(i);
        if (id && rfStateOf(id) != RF_STATE_MINE) c.radio++;
    }
    return c;
}

// ---- Outputs -> Virtual sensors (vsensor.h, docs/virtual-sensors.md) ----
// Field names: vsen, vsdbm, per slot vs<i>t (type), vs<i>e (on), vs<i>c
// (WH31 channel), vs<i>_<field> (value name, placeholder form). The ID is
// shown, never asked for: it is derived from the node (vsDeriveId()).
const TextId VS_FIELD_TEXT[VF_COUNT] = { T_se_f_temp, T_se_f_hum, T_se_f_press, T_al_src_wind, T_al_src_gust,
    T_set_vs_f_dir, T_set_vs_f_rain, T_se_f_uv, T_se_f_lux };

// What a field can carry (bit q = VpQuantity q): the value select offers the values of these quantities.
void valueSelect(HtmlOut& html, const char* name, const char* current, uint32_t quantityMask, const char* emptyText, bool withStation = false,
                 const char* defRef = nullptr, const char* autoText = nullptr, const char* autoValue = "auto");
constexpr uint32_t VS_FIELD_QUANTITIES[VF_COUNT] = { 1u << VQ_TEMPERATURE, 1u << VQ_HUMIDITY, 1u << VQ_PRESSURE, 1u << VQ_WIND_SPEED, 1u << VQ_WIND_SPEED,
    1u << VQ_NUMBER, 1u << VQ_PRECIPITATION, 1u << VQ_UV_INDEX, 1u << VQ_ILLUMINANCE };

void placeholderBox(HtmlOut& html, const char* ctx, const char* fieldRe);

// the index a free slot's <template> is rendered with; the page script replaces it with the slot index (and 10000 = the shown number)
constexpr int FREE_SENTINEL = 9999;

// "+ Add ..." button of a list that shows only the used slots: JS (renderSettings) reveals the next free slot of the
// group `grp` (rendered with class fr and data-g, posted all the same). Without JS every slot stays visible.
void addButton(HtmlOut& html, const char* grp, TextId text, const char* dep = nullptr)
{
    html += "<button type='button' class='addbtn' data-add='"; html += grp; html += "'";
    if (dep) { html += " data-dep='"; html += dep; html += "'"; }
    html += ">"; html += T(text); html += "</button>";
}

// Lowest virtual-sensor power this board really sends (dBm at the antenna):
// the SX1262 minimum plus the V4's PA gain (heltec_board.h), never below VS_DBM_MIN.
static int vsMinDbmOnBoard()
{
    const int m = femMinOutputDbm(gBoard.fem);
    return m > VS_DBM_MIN ? (m < VS_DBM_MAX ? m : VS_DBM_MAX) : VS_DBM_MIN;
}

void renderVirtualSensors(HtmlOut& html)
{
    VsSettingsCopy vs = vsSettingsCopy();   // 1.2 KB: on the heap (PSRAM), not on this task's stack
    int vsUsed = 0;
    if (vs) for (int i = 0; i < VS_SLOTS; i++) vsUsed += vs->slot[i].type != VS_OFF;
    sectionStart(html, T(T_set_vs), false, hintMore(T_set_vs_note, T_set_vs_note_more).c_str(), true, "vsens", true, false,
                 ovState(vs && vs->enabled, vsUsed ? TF(T_set_ov_slots_used, String(vsUsed), String(VS_SLOTS)) : String(T(T_set_ov_none))).c_str());
    if (!rfBandTxAllowed(gCfg.rfBand)) { html += "<p><b>"; html += T(T_set_vs_us_off); html += "</b></p>"; }
    if (!vs) { html += "</details></section>"; return; }
    const VsSlotCfg* cfg = vs->slot;
    fieldCheck(html, "vsen", T(T_set_vs_en), vs->enabled);
    DepScope depOn("vsen=1");
    const String dbmHint = hintMoreText(T(T_set_vs_dbm_hint), TF(T_set_vs_dbm_hint_more, String(vsMinDbmOnBoard())));
    fieldText(html, "vsdbm", T(T_set_vs_dbm), String((int)vs->txPowerDbm), 3, dbmHint.c_str(), "number");
    uint8_t mac[6];
    vsNodeMac(mac);
    Option types[VS_TYPE_COUNT];
    types[0] = { VS_OFF, T(T_se_off) };
    for (int t = 1; t < VS_TYPE_COUNT; t++) types[t] = { t, VS_TYPES[t].model };
    Option chans[8];
    static const char* const chText[8] = { "1", "2", "3", "4", "5", "6", "7", "8" };
    for (int k = 0; k < 8; k++) chans[k] = { k + 1, chText[k] };
    char n[24], dep[64];
    // a slot in use is rendered; the free ones come from one <template> (the script makes a slot of it: 9999 = the index, 10000 = the
    // shown number). While capturing (settings backup) every slot is walked, as the backup holds all of them.
    const bool capturing = !gCapture.isNull();
    String freeSlots;
    auto renderSlot = [&](int i, const VsSlotCfg& c, bool tpl) {
        html += c.type == VS_OFF && !tpl ? "<div class='slot fr' data-g='vs' data-dep='vsen=1'>" : "<div class='slot' data-dep='vsen=1'>";
        html += "<h4>"; html += TF(T_set_vs_slot, String(i + 1)); html += "</h4>";
        snprintf(n, sizeof(n), "vs%dt", i);
        fieldSelect(html, n, T(T_set_vs_type), c.type, types, VS_TYPE_COUNT, i == 0 ? hintMore(T_set_vs_type_hint, T_set_vs_type_hint_more).c_str() : nullptr);
        char depSlot[24];   // d1 points into it while the inner scopes reuse dep
        snprintf(depSlot, sizeof(depSlot), "vsen=1&vs%dt!=0", i);
        DepScope d1(depSlot);
        snprintf(n, sizeof(n), "vs%de", i);
        fieldCheck(html, n, T(T_set_vs_slot_en), c.enabled);
        if (c.type != VS_OFF) {
            char id[12];
            snprintf(id, sizeof(id), "%08lX", (unsigned long)vsSlotTableId(c, i, mac));
            fieldReadonly(html, T(T_set_vs_id), id, T(T_set_vs_id_hint));
        }
        {
            snprintf(dep, sizeof(dep), "vsen=1&vs%dt=%d", i, (int)VS_WH31);
            DepScope d2(dep);
            snprintf(n, sizeof(n), "vs%dc", i);
            fieldSelect(html, n, T(T_st_channel), c.channel >= 1 && c.channel <= 8 ? c.channel : 1, chans, 8);
        }
        for (int f = 0; f < VF_COUNT; f++) {
            String alt;
            for (int t = 1; t < VS_TYPE_COUNT; t++)
                if (VS_TYPES[t].fields & (1u << f)) { if (alt.length()) alt += '|'; alt += t; }
            snprintf(dep, sizeof(dep), "vsen=1&vs%dt=%s", i, alt.c_str());
            DepScope d3(dep);
            snprintf(n, sizeof(n), "vs%d_%s", i, vsFieldKey((uint8_t)f));
            capture(n, String(c.src[f]));
            labelStart(html, T(VS_FIELD_TEXT[f]), i == 0 && f == VF_TEMP ? T(T_set_vs_src_hint) : nullptr);
            valueSelect(html, n, c.src[f], VS_FIELD_QUANTITIES[f], "&ndash;", true);   // the value to send in this field: the station's or any sensor's value of that quantity
            html += "</label>";
        }
        html += "</div>";
    };
    for (int i = 0; i < VS_SLOTS; i++) {
        if (cfg[i].type == VS_OFF && !capturing) { if (freeSlots.length()) freeSlots += ','; freeSlots += i; continue; }
        renderSlot(i, cfg[i], false);
    }
    if (freeSlots.length()) {
        html += "<template class='frt' data-g='vs' data-free='"; html += freeSlots; html += "'>";
        renderSlot(FREE_SENTINEL, VsSlotCfg(), true);
        html += "</template>";
    }
    addButton(html, "vs", T_set_add_vs, "vsen=1");
    html += "</details></section>";
}

// ---- Sensors -> Network sensors (net_sensor.h, docs/network-sensors.md) ----
// Field names per slot: ns<i>t (type), ns<i>f (format), ns<i>a (topic / URL),
// ns<i>m (freshness, min), ns<i>p (REST poll, s), ns<i>_<value> (key).
// The current values a chip delivers, as text ("22.6 °C · 41 % · 945.3 hPa"); "" = none.
String boardChipValues(AirChip c, AirMask mask)
{
    String v;
    auto add = [&v](const String& s) { if (v.length()) v += " &middot; "; v += s; };
    const String tu = String("&deg;") + temperatureUnitLabel(gCfg);
    if (airThChip(mask) == c && boardThPresent) {
        add(String(temperatureForOutput(boardTempC, gCfg), 1) + tu);
        add(String(boardHumidity, 0) + " %");
    }
    if (airPressChip(mask) == c && boardPressPresent) add(String(boardPressAbs, 1) + " hPa");
    if (airLightChip(mask) == c && boardLightPresent) add(String((long)lroundf(boardLux)) + " lx");
    if (c == AIR_MLX90614 && gI2c.skyOk) add(String(temperatureForOutput(gI2c.skyC, gCfg), 1) + tu);
    if (c == AIR_SCD41 && gI2c.co2Ok) add(String(lroundf(gI2c.co2Ppm)) + " ppm");
    if (airPowerChip(mask) == c && gI2c.powerOk) add(String(gI2c.busV, 2) + " V &middot; " + String(gI2c.currentA, 3) + " A");
    if (c == AIR_ADS1115) for (int ch = 0; ch < ADS_CHANNELS; ch++) if (gI2c.ainOk[ch]) add("AIN" + String(ch + 1) + " " + String(gI2c.ain[ch], 2));
    return v;
}

// The name to show for probe slot s / chip c: its name, else the technical one.
String boardProbeLabel(int s)
{
    char pname[BS_NAME_MAX + 1]; btGetName(btIndexOfProbe(s), pname, sizeof(pname));
    if (pname[0]) { String n; appendEscaped(n, pname); return n + " <span class='dim'>(DS18B20)</span>"; }
    return TF(T_set_bs_probe, String(s + 1));
}

void renderDashboardEditor(HtmlOut& html);   // below, with the other history / dashboard functions
const char* kindName(uint8_t k);              // the kind of a value in the page language (computed values, below)
void renderValsData(HtmlOut& html);

String valueText(float v, uint8_t q) { return String(svValueText(v, q).c_str()); }
String valueNowText(uint32_t owner, const char* key, uint8_t q) { return String(svValueNow(owner, key, q).c_str()); }
void jsonEscapeInto(String& out, const char* s) { std::string t; svJsonStr(t, s); out += t.c_str(); }

// One select over the values of the sensor list (value_ref.h form "@L3F9A2C.temp" as the option value): one optgroup per sensor in
// table order ("custom ID &middot; name"), its values filtered by quantity (bit q of quantityMask = VpQuantity q), option text
// "garten.temp &middot; 7.4 &deg;C". The select holds only its current choice (and emptyText as the "" option, nullptr = none); the
// script fills the rest from the page's VALS data (vals_table.h lazyFill), so a list of 40 values is not repeated in every rule and
// every input. A stored choice that is not offered is kept. Used by the alarm rules and the template chooser of the computed values.
String svRefShown(const char* ref);
void valueSelect(HtmlOut& html, const char* name, const char* current, uint32_t quantityMask, const char* emptyText, bool withStation, const char* defRef, const char* autoText,
                 const char* autoValue)
{
    html += "<select name='"; html += name; formAttr(html); html += "' class='vlazy' data-cur='"; if (current) appendEscaped(html, current); html += "'";
    if (withStation) html += " data-st";
    if (defRef) { html += " data-def='"; appendEscaped(html, defRef); html += "'"; }   // the default mapping button
    if (quantityMask != 0xFFFFFFFFu) {
        html += " data-q='";
        bool first = true;
        for (int q = 0; q < VQ_COUNT; q++) if ((quantityMask >> q) & 1u) { if (!first) html += ','; first = false; html += VP_QUANTITIES[q].key; }
        html += "'";
    }
    html += ">";
    if (emptyText) { html += "<option value=''>"; html += emptyText; html += "</option>"; }
    if (autoText) { html += "<option value='"; html += autoValue; html += "' data-keep"; if (current && !strcmp(current, autoValue)) html += " selected"; html += ">"; html += autoText; html += "</option>"; }   // Auto (weather networks) / the slot's standard content (LoRaWAN `fixed`)
    if (current && current[0] && !(autoText && !strcmp(current, autoValue))) { html += "<option value='"; appendEscaped(html, current); html += "' selected>"; appendEscaped(html, svRefShown(current).c_str()); html += "</option>"; }
    html += "</select>";
}

// Settings -> Sensors -> Sensors: ONE list of everything the node reads or receives (the logical sensor table, lsensors.h) in table order
// (board block first, then the ★ entries), where names and IDs are assigned. Per row: source, name, custom ID (internal ID small),
// the current values, ★ order arrows; below it the values' output choice (value_meta.h). Fields: board
// bpn / bpi / bpr / bpf (probe slot) and bcn / bci (chip) as before; ★ and network entries
// rfname_<source ID hex> / rfcustomid_<internal ID>. Source-specific settings stay in the
// receiver, radio list, network and I2C sections.
void renderSensorList(HtmlOut& html)
{
    sectionStart(html, T(T_set_sl_title), false, hintMore(T_set_sl_note, T_set_sl_note_more).c_str(), true, "sensorlist");
    {   // received radio sensors that are not ★ yet: taken over in the radio table (Sources tab)
        int fresh = 0;
        rfForEach([&](int, const RfSensorReading& c) { if (rfStateOf(c.id) == RF_STATE_RECEIVED) fresh++; });
        if (fresh) { html += "<p class='note'>"; html += TF(T_set_rf_new_notice, String(fresh)); html += "</p>"; }
    }
    const AirMask mask = boardAirMask();
    const int mineTotal = lsMineCount();
    int radioNamed = 0;   // ★ entries whose custom ID is still the radio ID the node gave them (lsCustomIdIsRadioDefault)
    html += "<table class='rft sl'><tr><th>"; html += T(T_set_bs_sensor); html += "</th><th>"; html += T(T_set_th_name); html += " / "; html += T(T_set_th_custom_id);
    html += "</th><th>"; html += T(T_set_th_values); html += "</th><th></th></tr>";
    bool any = false;
    int minePos = 0;
    char k[8], rom[24];
    for (int i = 0; i < LS_MAX; i++) {
        LogicalSensor entry; if (!lsGet(i, entry)) break;   // one copy at a time: the texts call functions that take the lock themselves
        const LogicalSensor& e = entry;
        const bool board = lsIsBoard(e);
        String src, vals, acts;      // source cell, values summary, actions of a ★ radio sensor (after the order arrows)
        int nkeys = 0;
        int probe = -1, chip = -1, pcb = -1, bidx = -1;
        char defId[BS_ID_MAX + 1] = "", curId[BS_ID_MAX + 1] = "", curName[BS_NAME_MAX + 1] = "";
        const char* effId = e.customId;
        if (board) {
            bidx = btIndexOfTableId(e.sourceId);
            if (bidx < 0) continue;
            btDefaultId(bidx, defId, sizeof(defId));
            btGetId(bidx, curId, sizeof(curId)); btGetName(bidx, curName, sizeof(curName));
            if (!strcmp(curId, defId)) curId[0] = '\0';
            effId = curId[0] ? curId : defId;
            if (btIsPcb(bidx)) {   // the PCB inputs (anemometer, rain gauge, UV input): listed while the input is on
                const int k = btPcbOfIndex(bidx);
                if (!pcbListed(k)) continue;
                pcb = k;
                static const TextId PCB_TEXT[BT_PCB_COUNT] = { T_set_bs_pcb_anemometer, T_set_bs_pcb_rain, T_set_bs_pcb_uv, T_set_bs_pcb_battery,
                    T_set_bs_pcb_aux, T_set_bs_pcb_wind2, T_set_bs_pcb_heater, T_set_bs_pcb_fan, T_set_bs_pcb_victron };
                src = T(PCB_TEXT[k]);
                vals = "<span class='dim'>PCB</span>";
            } else if (bidx < BS_PROBES) {
                probe = bidx;
                if (!gCfg.probeRom[probe]) continue;   // free slot
                float t;
                const bool here = boardProbeTempC(probe, t);
                bsRomText(gCfg.probeRom[probe], rom, sizeof(rom));
                src = TF(T_set_bs_probe, String(probe + 1)); src += "<br><small class='dim'>"; src += rom; src += "</small>";
                if (here) { vals = String(temperatureForOutput(t, gCfg), 1); vals += "&deg;"; vals += temperatureUnitLabel(gCfg); }
                else { vals = probeEmptyHtml(probe); }
            } else {
                chip = bidx - BS_PROBES;
                uint8_t addr;
                const bool found = sensorsAirChip((AirChip)chip, addr);
                const int lost = found ? 0 : sensorsAirChipMissing((AirChip)chip, addr);
                if (!found && !lost) continue;   // never found
                char a[24]; snprintf(a, sizeof(a), "%s 0x%02X", airChipName((AirChip)chip), addr);
                src = a;
                if (lost) vals = chipLostHtml(lost);
                else {
                    vals = boardChipValues((AirChip)chip, mask);
                    if (!vals.length()) vals = String("<span class='dim'>") + T(T_st_air_spare) + "</span>";
                }
            }
        } else {
            const int slot = netSlotOfId(e.sourceId);
            if (slot >= 0) {   // network sensor
                uint8_t type;
                { NetGuard ng; type = (uint8_t)gCfg.net[slot].type; }
                src = TF(T_set_net_slot, String(slot + 1)); src += "<br><small class='dim'>";
                src += netKindName(type, NET_FMT_JSON)[0] ? netKindName(type, NET_FMT_JSON) : T(T_se_off); src += "</small>";
            } else if (compSlotOfId(e.sourceId) >= 0) {   // computed group (computed.h): its values are defined in Computed values
                src = TF(T_cs_slot, String(compSlotOfId(e.sourceId) + 1)); src += "<br><small class='dim'><a href='#compsens'>"; src += T(T_cs_title); src += "</a></small>";
            } else {           // radio sensor: ★ number, kind, radio ID; its maintenance (re-bind, replaces?, shared radio ID) as actions
                char ids[12]; snprintf(ids, sizeof(ids), "%08lX", (unsigned long)e.sourceId);
                RfBox rdBox; RfSensorReading& rd = *rdBox;
                const bool have = rfReadById(e.sourceId, rd);
                src = "&#9733;" + String(minePos + 1) + " ";
                if (have) { src += "<b>"; src += rfKindText(rd); src += "</b>"; vals = rfValuesShort(rd); }
                else { src += "<span class='dim'>"; src += T(T_set_not_received); src += "</span>"; }
                src += "<br><small class='num dim'>"; src += ids; src += "</small>";
                if (rfTwinIndex(e.sourceId) >= 0) {   // IT+ ID shared with another received sensor (rfItPlusTwin())
                    src += "<br><small style='color:var(--warn)' title='"; src += T(T_set_rf_twin_hint); src += "'>&#9888; "; src += T(T_set_rf_twin); src += "</small>";
                }
                if (have) {   // "New sensor ... replaces <name>?" (battery change, rfReplaceCandidate()): one click re-binds
                    RfBox candBox; RfSensorReading& cand = *candBox;
                    if (rfReplaceCandidateInTable(rd, millis(), cand) >= 0) {
                        char hex[12]; snprintf(hex, sizeof(hex), "%08lX", (unsigned long)cand.id);
                        acts += "<p class='note'>"; String who; appendEscaped(who, e.displayName[0] ? e.displayName : e.customId);
                        acts += TF(T_set_replaces_q, hex, rfKindText(cand), "<b>" + who + "</b>");
                        acts += " <button class='sb' name='rfreplace' value='"; acts += e.internalId; acts += ":"; acts += hex; acts += "'>";
                        acts += T(T_set_replaces_btn); acts += "</button></p>";
                    }
                }
                String opts;   // re-bind: received, not ★, not hidden, of the same kind (as far as the ★ one is known)
                rfForEach([&](int, const RfSensorReading& c) {
                    if (rfStateOf(c.id) != RF_STATE_RECEIVED || (have && !rfSameKind(rd, c))) return;
                    char ch[12]; snprintf(ch, sizeof(ch), "%08lX", (unsigned long)c.id);
                    opts += "<option value='"; opts += ch; opts += "'>"; opts += ch; opts += " &middot; "; opts += rfKindText(c); opts += "</option>";
                });
                if (opts.length()) {
                    acts += "<select name='rfrebind_"; acts += e.internalId; acts += "' title='"; acts += T(T_set_rebind_hint); acts += "'>";
                    acts += "<option value=''>"; acts += T(T_set_rebind); acts += " &hellip;</option>"; acts += opts; acts += "</select>";
                }
            }
        }
        {
            std::unique_ptr<VrdKeyList> kl(new (std::nothrow) VrdKeyList());
            nkeys = kl ? entryValueKeys(e, mask, *kl) : 0;
        }
        any = true;
        const int mp = board ? -1 : minePos++;
        char ids[12]; snprintf(ids, sizeof(ids), "%08lX", (unsigned long)e.sourceId);
        html += "<tr"; if (!board) { html += " id='slr_"; html += ids; html += "'"; } html += "><td>"; html += src;
        html += "</td><td>";
        const char* const nameField = probe >= 0 ? "bpn" : chip >= 0 ? "bcn" : "bpcn";
        const int bn = probe >= 0 ? probe : chip >= 0 ? chip : pcb;   // the number inside the group of its kind
        if (board) {
            snprintf(k, sizeof(k), "%s%d", nameField, bn);
            capture(k, String(curName));
            html += "<input name='"; html += k; html += "' maxlength='24' size='10' placeholder='"; html += T(T_set_th_name); html += "' value='"; appendEscaped(html, curName); html += "'><br>";
            snprintf(k, sizeof(k), "%s%d", probe >= 0 ? "bpi" : chip >= 0 ? "bci" : "bpci", bn);
            capture(k, String(curId));
            html += "<input name='"; html += k; html += "' maxlength='16' size='10' title='"; html += T(T_set_bs_id_hint); html += "' placeholder='"; html += defId; html += "' value='"; appendEscaped(html, curId); html += "'>";
        } else {
            html += "<input name='rfname_"; html += ids; html += "' maxlength='24' size='10' placeholder='"; html += T(T_set_th_name);
            html += "' value='"; appendEscaped(html, e.displayName); html += "'><br>";
            html += "<input name='rfcustomid_"; html += e.internalId; html += "' maxlength='16' size='10' title='"; html += T(T_set_custom_id_hint_more);
            html += "' placeholder='"; html += T(T_set_th_custom_id); html += "' value='"; appendEscaped(html, e.customId); html += "'>";
            if (lsCustomIdIsRadioDefault(e.customId)) radioNamed++;
        }
        html += " <small class='dim' title='"; html += T(T_set_internal_id); html += "'>"; html += e.internalId; html += "</small>";
        html += "</td><td>"; html += vals;
        if (nkeys) { html += "<br><a href='#valuelist'>&rarr; "; html += T(T_set_th_values); html += " ("; html += nkeys; html += ")</a>"; }
        html += "</td><td>";
        if (!board) {
            char rid[16]; snprintf(rid, sizeof(rid), "slr_%s", ids);
            moveControls(html, ids, mp, mineTotal, rid);
            if (acts.length()) { html += "<br>"; html += acts; }
        }
        html += "</td></tr>";
    }
    if (!any) { html += "<tr><td colspan='4' class='dim'>"; html += T(T_set_no_sensor_yet); html += "</td></tr>"; }
    html += "</table>";
    if (radioNamed) { html += "<p class='note'>"; html += TF(T_set_custom_id_tip, String(radioNamed)); html += "</p>"; }   // until each has a name of its own
    if (mineTotal) { html += "<div class='dim note'>"; html += hintMore(T_set_custom_id_hint, T_set_custom_id_hint_more); html += "</div>"; }
    html += "</section>";
}

// The selection tree of a free output (ui.js outTrees(): built in the browser from VALS when the section is opened; the boxes that
// changed are posted as ob_<output>_<id>). `like` = a button copying the MQTT selection (Home Assistant); `needsMqtt` = the tree is
// greyed out while MQTT is off (Home Assistant reads its values from the MQTT data).
void renderOutputTree(HtmlOut& html, const char* out, TextId title, bool like, bool needsMqtt)
{
    html += "<div class='otree' data-o='"; html += out; html += "'"; if (needsMqtt) html += " data-needs='mqtten'";
    html += " data-g='"; appendEscaped(html, T(T_set_ob_group)); html += "' data-c='"; appendEscaped(html, T(T_set_ob_count)); html += "' data-sg='";
    { static const TextId SG[] = { T_set_ob_sg_th, T_set_ob_sg_press, T_set_ob_sg_wind, T_set_ob_sg_rain, T_set_ob_sg_light, T_set_ob_sg_stat, T_set_ob_sg_warn };   // the order of TV_SGO (vals_table.h)
      for (size_t i = 0; i < sizeof(SG) / sizeof(SG[0]); i++) { if (i) html += "|"; appendEscaped(html, T(SG[i])); } }
    html += "'><h4>"; html += T(title); html += "</h4><div class='dim'>"; html += hintMore(T_set_ob_hint, T_set_ob_hint_more);
    html += "</div><p><button class='sb' name='obreset' value='"; html += out; html += "'>"; html += T(T_set_map_default); html += "</button>";
    if (like) { html += " <button type='button' class='sb oblike'>"; html += T(T_set_ob_like); html += "</button>"; }
    html += "</p>";
    // the switches of the output: the sensors that are only received (not ★), and for MQTT one topic per value
    const int bit = obByKey(out);
    if (bit >= 0 && bit != OB_HA) {
        char nm[16]; snprintf(nm, sizeof nm, "outrx_%s", out);
        fieldCheck(html, nm, T(T_set_ob_rx), (gCfg.outRxMask >> bit) & 1);
    }
    if (bit == OB_MQTT) {
        fieldCheck(html, "mqttpv", T(T_set_ob_pervalue), gCfg.mqttPerValue);
        fieldCheck(html, "mqttpvr", T(T_set_ob_pvretain), gCfg.mqttPvRetain, hintMore(T_set_ob_pvretain_hint, T_set_ob_pvretain_hint_more).c_str());
    }
    if (bit == OB_HA) {
        fieldCheck(html, "hadisc", T(T_set_ob_ha_disc), gCfg.haDiscEn, T(T_set_ob_ha_disc_hint));
        fieldCheck(html, "hasys", T(T_set_ob_ha_system), gCfg.haSystemEn);
    }
    html += "<p><input type='search' class='obq' placeholder='"; appendEscaped(html, T(T_set_ob_search)); html += "'></p>";
    if (needsMqtt) { html += "<p class='dim obneeds' hidden>"; html += T(T_set_ob_ha_needs); html += "</p>"; }
    html += "<div class='obbody dim'>&hellip;</div></div>";
}

// Settings -> Values -> Values: every value of every sensor (entries in table order, a sub-header per sensor, the station first),
// with the output choice (value_meta.h): rows customId.key / now / "to the outputs" / quantity / history. The rows are built in the
// browser from the page's VALS data (settings_vals.h, vals_table.h): the same fields as before, vo_ / vq_ / vh_ / va_ / vb_.
void renderValueList(HtmlOut& html)
{
    sectionStart(html, T(T_set_th_values), false, hintMore(T_set_vals_note, T_set_vals_note_more).c_str(), true, "valuelist");
    html += "<template id='hagg'><option value=''>"; html += T(T_set_vm_hist_default); html += "</option>";
    { static const TextId AGG[HAGG_COUNT] = { T_se_agg_mean, T_se_agg_sum, T_se_agg_min, T_se_agg_max };
      for (uint8_t a = 0; a < HAGG_COUNT; a++) { html += "<option value='"; html += HIST_AGG_KEYS[a]; html += "'>"; html += T(AGG[a]); html += "</option>"; } }
    html += "</template><template id='vqt'>";
    for (int i = 0; i < VQ_COUNT; i++) { html += "<option value='"; html += VP_QUANTITIES[i].key; html += "'>"; html += quantityName((uint8_t)i); html += "</option>"; }
    // the simple view (class vsim, the default): per row the name, the value now and the History tick; "Details" shows the other
    // columns (goes to, quantity, records, sliding, memory) - only hidden by CSS, so their fields are posted the same in both views
    html += "</template><div id='vtab' class='vsim'><div class='dim note vdx'>"; html += hintMore(T_set_vm_note, T_set_vm_note_more); html += "</div>";
    {
        std::unique_ptr<HistCfg> hv(new (std::nothrow) HistCfg());
        if (hv) {
            histCfgRead(*hv);
            html += "<div class='dim note'>";
            html += TF(T_set_hist_budget, String((unsigned)((hcBudget(*hv) + 512) / 1024)), String((unsigned)(histBudget() / 1024)), String(hv->n), String(HIST_VALUES_MAX));
            html += "</div>";
        }
    }
    html += "<p class='vbar'><input type='search' id='vsearch' class='obq' placeholder='"; appendEscaped(html, T(T_set_ob_search));
    html += "'> <button type='button' class='sb' id='vdet' aria-pressed='false' title='"; appendEscaped(html, T(T_set_vm_details_hint)); html += "'>";
    html += T(T_set_vm_details); html += "</button></p>";
    html += "<div class='vmh'><span>"; html += T(T_set_bs_value); html += "</span><span>"; html += T(T_set_vm_now);
    html += "</span><span title='"; html += T(T_set_vm_out_hint); html += "'>"; html += T(T_set_vm_out); html += "</span><span>"; html += T(T_set_vm_quantity);
    html += "</span><span title='"; html += T(T_set_vm_history_hint); html += "'>"; html += T(T_set_vm_history); html += "</span><span title='"; html += T(T_set_rec_col_hint); html += "'>"; html += T(T_set_rec_col);
    html += "</span><span title='"; html += T(T_set_vw_col_hint); html += "'>"; html += T(T_set_vw_col);
    html += "</span><span class='vwm'>"; html += T(T_set_vw_mem); html += "</span></div><div id='vbody'></div></div>";
    // the view chosen last is kept for this browser (localStorage)
    html += "<script>(function(){var w=document.getElementById('vtab'),b=document.getElementById('vdet');"
            "function set(on){w.classList.toggle('vsim',!on);b.setAttribute('aria-pressed',on?'true':'false');}"
            "var on=false;try{on=localStorage.getItem('wnValsDetails')==='1';}catch(e){}set(on);"
            "b.addEventListener('click',function(){on=!on;set(on);try{localStorage.setItem('wnValsDetails',on?'1':'0');}catch(e){}});})();</script>";
    {   // the sliding views' memory against the budget: the ticked rows (stored now), kept up to date by the script (views_ui.h valsExtra)
        std::unique_ptr<ViewCfg> vc(new (std::nothrow) ViewCfg());
        if (vc) {
            vwCfgRead(*vc);
            const size_t used = (size_t)vc->n * vwCost();
            char kb[12];
            snprintf(kb, sizeof kb, "%.1f", (double)used / 1024.0);
            html += "<div class='dim note"; if (used > vwBudget() || vc->n > VW_MAX) html += " over"; html += "' id='vwsum'>";
            html += TF(T_set_vw_sum, String(kb), String((unsigned)(vwBudget() / 1024))); html += "</div>";
        }
    }
    html += "<div class='dim note' id='recsum'></div>";   // the values with records against the limit (rec_ui.h)
    html += "<script>document.addEventListener('DOMContentLoaded',function(){valsTable({V:VALS,S:SENS,QN:QN,L:{rc:{mx:"; html += REC_VALUES_MAX; html += ",sum:"; jsString(html, T(T_set_rec_sum));
    html += ",h:"; jsString(html, T(T_set_rec_tick_hint)); html += ",nh:"; jsString(html, T(T_set_rec_needs_hist)); html += ",lk:"; jsString(html, T(T_set_rec_locked));
    html += ",dr:"; jsString(html, T(T_set_rec_drop)); html += "},vw:{c:";
    html += (unsigned)vwCost(); html += ",bu:"; html += (unsigned)vwBudget(); html += ",mx:"; html += VW_MAX; html += ",sum:"; jsString(html, T(T_set_vw_sum));
    html += ",h:"; jsString(html, T(T_set_vw_tick_hint)); html += ",b:"; jsString(html, T(T_set_vw_btn));
    html += ",er:"; jsString(html, T(T_set_vw_err)); html += ",n:"; jsString(html, T(T_set_vw_none));
    html += ",sr:{window:"; jsString(html, T(T_set_vw_src_window)); html += ",history:"; jsString(html, T(T_set_vw_src_history)); html += ",counter:"; jsString(html, T(T_set_vw_src_counter));
    html += ",cheap:"; jsString(html, T(T_set_vw_src_cheap)); html += "},wy:{needs_window:"; jsString(html, T(T_set_vw_why_needs_window)); html += ",clock:"; jsString(html, T(T_set_vw_why_clock));
    html += ",no_value:"; jsString(html, T(T_set_vw_why_no_value)); html += ",not_available:"; jsString(html, T(T_set_vw_why_not_available)); html += "}},st:";
    jsString(html, T(T_set_vals_station)); html += ",cs:"; jsString(html, T(T_cs_own_title)); html += ",lk:"; jsString(html, T(T_set_vm_hist_locked));
    html += ",sr:"; jsString(html, T(T_set_vm_src)); html += ",sh:"; jsString(html, T(T_set_vm_src_hint));
    html += ",cr:"; jsString(html, T(T_set_vm_corr)); html += ",cu:"; jsString(html, T(T_set_vm_corr_unit));
    html += ",ca:"; jsString(html, T(T_set_vm_corr_dir)); html += ",cd:"; jsString(html, T(T_set_vm_corr_dir_hint));
    html += ",bd:"; jsString(html, T(T_set_vm_hist_band)); html += ",ch:"; jsString(html, T(T_set_vm_create_chart));
    html += ",hs:"; jsString(html, T(T_set_vm_hist_save_first)); html += ",hu:"; jsString(html, T(T_set_vm_hist_stops));
    html += ",kn:["; for (int k2 = 0; k2 < VKIND_COUNT; k2++) { if (k2) html += ','; jsString(html, kindName((uint8_t)k2)); }
    html += "],k:{r:"; jsString(html, T(T_set_vals_kind_radio)); html += ",b:"; jsString(html, T(T_set_vals_kind_board));
    html += ",n:"; jsString(html, T(T_set_vals_kind_network)); html += ",c:"; jsString(html, T(T_set_vals_kind_computed));
    html += "},sg:{th:"; jsString(html, T(T_set_ob_sg_th)); html += ",press:"; jsString(html, T(T_set_ob_sg_press)); html += ",light:"; jsString(html, T(T_set_ob_sg_light)); html += ",wind:"; jsString(html, T(T_set_ob_sg_wind)); html += ",rain:"; jsString(html, T(T_set_ob_sg_rain));
    html += ",stat:"; jsString(html, T(T_set_ob_sg_stat)); html += ",warn:"; jsString(html, T(T_set_ob_sg_warn));
    html += "}}});});</script></section>";
}

// Settings -> LoRaWAN: the UWN-Link send output (uwn_link.h). Read at every packet - no restart.
void renderUwnLinkSend(HtmlOut& html)
{
    sectionStart(html, T(T_set_ul_title), false, hintMore(T_set_ul_note, T_set_ul_note_more).c_str(), true, "uwnlink", true, false, ovState(gCfg.linkTxEn != 0).c_str());
    fieldCheck (html, "ultxen", T(T_set_ul_en), gCfg.linkTxEn);
    if (!rfBandTxAllowed(gCfg.rfBand)) { html += "<p><b>"; html += T(T_set_ul_band_off); html += "</b></p>"; }
    {
        DepScope dep("ultxen=1");
        fieldText  (html, "ultxsec", T(T_set_ul_int), String(gCfg.linkTxSec), 4, T(T_set_ul_int_hint), "number");
        Option sfs[UL_SF_MAX - UL_SF_MIN + 1];
        static const char* const sfNames[] = { "SF7", "SF8", "SF9", "SF10", "SF11", "SF12" };
        for (int k = 0; k <= UL_SF_MAX - UL_SF_MIN; k++) sfs[k] = { UL_SF_MIN + k, sfNames[k] };
        fieldSelect(html, "ultxsf", T(T_set_ul_sf), gCfg.linkTxSf, sfs, UL_SF_MAX - UL_SF_MIN + 1, T(T_set_ul_sf_hint));
        fieldText  (html, "ultxdbm", T(T_set_ul_power), String(gCfg.linkTxDbm), 2, TF(T_set_ul_power_hint, String(ulMaxPowerDbm())).c_str(), "number");
        fieldSecret(html, "ultxkey", T(T_set_ul_key), gCfg.linkTxKey[0], true, 32, T(T_set_ul_key_hint));
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)ulOwnLinkId());
        fieldReadonly(html, T(T_set_ul_id), String("<code>") + id + "</code>", T(T_set_ul_id_hint));
        const uint32_t bytes = [] {   // what the payload is now: the fields the node has a value for (the settings page's LoRaWAN calculator)
            BinValues bv;
            bv.present = lwPresentNow();
            return (uint32_t)lwPayloadSize(bv);
        }();
        const int sf = gCfg.linkTxSf < UL_SF_MIN ? UL_SF_MIN : gCfg.linkTxSf > UL_SF_MAX ? UL_SF_MAX : gCfg.linkTxSf;
        const uint32_t air = ulAirtimeMs(sf, ulFrameLen(bytes));
        fieldReadonly(html, T(T_set_ul_air), TF(T_set_ul_air_val, String(sf), String((unsigned long)bytes), String(air / 1000.0f, 2),
                                                 String(ulBudgetPercent(air, (uint32_t)gCfg.linkTxSec), 1)));
    }
    html += "</details></section>";
}

void renderNetworkSensors(HtmlOut& html)
{
    bool anyNet = false;
    { NetGuard ng; for (int i = 0; i < NET_SLOTS; i++) anyNet |= gCfg.net[i].type != NET_OFF; }
    sectionStart(html, T(T_set_net), false, hintMore(T_set_net_note, T_set_net_note_more).c_str(), true, "netsensors", true, anyNet);
    html += "<div class='dim note'>"; html += T(T_set_net_values_hint); html += " "; html += hintMore(T_set_vm_note, T_set_vm_note_more); html += "</div>";
    const Option types[NET_TYPE_COUNT] = { { NET_OFF, T(T_se_off) }, { NET_MQTT, "MQTT" }, { NET_REST, "REST (HTTP GET)" }, { NET_LINK, T(T_set_net_type_link) } };
    const Option formats[NET_FMT_COUNT] = { { NET_FMT_JSON, T(T_set_net_fmt_json) }, { NET_FMT_PLAIN, T(T_set_net_fmt_plain) },
                                            { NET_FMT_UWN, "Universal Weather Node" }, { NET_FMT_TTN, "Universal Weather Node via TTN" },
                                            { NET_FMT_ESPHOME, "ESPHome" } };
    std::unique_ptr<NetSlotCfg> cBuf(new (std::nothrow) NetSlotCfg());
    if (!cBuf) { html += "</details></section>"; return; }
    NetSlotCfg& c = *cBuf;
    char n[24], dep[48];
    // slots in use are rendered, the free ones come from one <template> (see the virtual sensors); a backup walks all of them
    const bool capturing = !gCapture.isNull();
    String freeSlots;
    auto renderSlot = [&](int i, bool tpl) {
        char id[12] = "";
        if (!tpl) snprintf(id, sizeof(id), "%08lX", (unsigned long)netSensorId(i));
        html += c.type == NET_OFF && !tpl ? "<div class='slot fr' data-g='ns'>" : "<div class='slot'>";   // free: shown by "+ Add network sensor"
        html += "<h4>"; html += TF(T_set_net_slot, String(i + 1));
        if (id[0]) { html += " <small class='dim'>ID "; html += id; html += "</small>"; }
        html += "</h4>";
        snprintf(n, sizeof(n), "ns%dt", i);
        fieldSelect(html, n, T(T_set_net_type), c.type, types, NET_TYPE_COUNT, i == 0 ? T(T_set_net_type_hint) : nullptr);
        snprintf(dep, sizeof(dep), "ns%dt!=0", i);
        DepScope d1(dep);
        {   // MQTT / REST: the format and the address (UWN-Link has neither: its settings follow)
            char depF[48];
            snprintf(depF, sizeof(depF), "ns%dt=%d|%d", i, (int)NET_MQTT, (int)NET_REST);
            DepScope dF(depF);
            snprintf(n, sizeof(n), "ns%df", i);
            fieldSelect(html, n, T(T_set_net_format), c.format < NET_FMT_LINK ? c.format : NET_FMT_JSON, formats, NET_FMT_COUNT - 1, i == 0 ? T(T_set_net_format_hint) : nullptr);   // UWN-Link is the type, not a format of these
        }
        {   // UWN-Link receive (uwn_link.h): the far node's link ID, the spreading factor, the key; the settings live in fields of the slot (net_sensor.h)
            char depL[48];
            snprintf(depL, sizeof(depL), "ns%dt=%d", i, (int)NET_LINK);
            DepScope dL(depL);
            const bool link = c.type == NET_LINK;
            html += "<div class='dim note' data-dep='"; html += depL; html += "'>"; html += T(T_set_ul_rx_note); html += "</div>";
            snprintf(n, sizeof(n), "ns%dla", i);
            fieldText(html, n, T(T_set_ul_rx_id), link ? c.addr : "", 8, i == 0 ? T(T_set_ul_rx_id_hint) : nullptr);
            Option sfs[UL_SF_MAX - UL_SF_MIN + 1];
            static const char* const sfNames[] = { "SF7", "SF8", "SF9", "SF10", "SF11", "SF12" };
            for (int k = 0; k <= UL_SF_MAX - UL_SF_MIN; k++) sfs[k] = { UL_SF_MIN + k, sfNames[k] };
            snprintf(n, sizeof(n), "ns%dls", i);
            fieldSelect(html, n, T(T_set_ul_sf), link ? netLinkSf(c) : UL_SF_DEFAULT, sfs, UL_SF_MAX - UL_SF_MIN + 1, i == 0 ? T(T_set_ul_sf_hint) : nullptr);
            snprintf(n, sizeof(n), "ns%dlk", i);
            fieldSecret(html, n, T(T_set_ul_key), link && c.ttn.apiKey[0], false, 32, i == 0 ? T(T_set_ul_rx_key_hint) : nullptr);
            html += "<p data-dep='"; html += depL; html += "'><button type='button' class='sb' data-ulrepair='"; html += i; html += "'>"; html += T(T_set_ul_repair);
            html += "</button> <span class='dim'></span></p><div class='dim note' data-dep='"; html += depL; html += "'>"; html += T(T_set_ul_repair_hint); html += "</div>";
        }
        {   // ESPHome: what to enter, what the device needs
            char depE[48];
            snprintf(depE, sizeof(depE), "ns%dt=%d&ns%df=%d", i, (int)NET_MQTT, i, (int)NET_FMT_ESPHOME);
            html += "<div class='dim note' data-dep='"; html += depE; html += "'>"; html += hintMore(T_set_net_esp_hint, T_set_net_esp_hint_more); html += "</div>";
            snprintf(depE, sizeof(depE), "ns%dt=%d&ns%df=%d", i, (int)NET_REST, i, (int)NET_FMT_ESPHOME);
            html += "<div class='dim note' data-dep='"; html += depE; html += "'>"; html += hintMore(T_set_net_esp_rest_hint, T_set_net_esp_rest_hint_more); html += "</div>";
        }
        {
            char depA[48];
            snprintf(depA, sizeof(depA), "ns%dt=%d|%d&ns%df!=%d", i, (int)NET_MQTT, (int)NET_REST, i, (int)NET_FMT_TTN);
            DepScope dA(depA);
            snprintf(n, sizeof(n), "ns%da", i);
            fieldText(html, n, T(T_set_net_addr), c.addr, NET_ADDR_LEN - 1, i == 0 ? hintMore(T_set_net_addr_hint, T_set_net_addr_hint_more).c_str() : nullptr);
        }
        {   // Universal Weather Node via TTN
            char depT[48];
            snprintf(depT, sizeof(depT), "ns%dt=%d&ns%df=%d", i, (int)NET_REST, i, (int)NET_FMT_TTN);
            DepScope dT(depT);
            const bool ttn = c.format == NET_FMT_TTN;
            const Option clusters[NET_TTN_CLUSTER_COUNT] = { { NET_TTN_EU1, "eu1" }, { NET_TTN_NAM1, "nam1" }, { NET_TTN_AU1, "au1" } };
            snprintf(n, sizeof(n), "ns%dc", i);
            fieldSelect(html, n, T(T_set_net_ttn_cluster), ttn ? c.ttn.cluster : NET_TTN_EU1, clusters, NET_TTN_CLUSTER_COUNT, i == 0 ? hintMore(T_set_net_ttn_cluster_hint, T_set_net_ttn_cluster_hint_more).c_str() : nullptr);
            snprintf(n, sizeof(n), "ns%dapp", i);
            fieldText(html, n, T(T_set_net_ttn_app), ttn ? c.ttn.app : "", NET_TTN_ID_LEN, i == 0 ? T(T_set_net_ttn_id_hint) : nullptr);
            snprintf(n, sizeof(n), "ns%ddev", i);
            fieldText(html, n, T(T_set_net_ttn_dev), ttn ? c.ttn.dev : "", NET_TTN_ID_LEN);
            snprintf(n, sizeof(n), "ns%dk", i);
            fieldSecret(html, n, T(T_set_net_ttn_key), ttn && c.ttn.apiKey[0], false, NET_TTN_KEY_LEN, i == 0 ? hintMore(T_set_net_ttn_key_hint, T_set_net_ttn_key_hint_more).c_str() : nullptr);
            snprintf(n, sizeof(n), "ns%dlv", i);
            fieldCheck(html, n, T(T_set_net_ttn_live), ttn ? c.ttn.live != 0 : true, i == 0 ? hintMore(T_set_net_ttn_live_hint, T_set_net_ttn_live_hint_more).c_str() : nullptr);   // on for a new slot
            html += "<p data-dep='"; html += depT; html += "'><button type='button' class='sb' data-nettest='"; html += i; html += "'>"; html += T(T_set_net_test);   // TTN only (handleNetTestStart)
            html += "</button> <span class='dim' id='nettest"; html += i; html += "' style='white-space:pre-line'></span></p>";
        }
        snprintf(n, sizeof(n), "ns%dm", i);
        fieldText(html, n, T(T_set_net_fresh), String(c.freshMin), 4, i == 0 ? T(T_set_net_fresh_hint) : nullptr, "number");
        {
            char depP[48];
            snprintf(depP, sizeof(depP), "ns%dt=%d", i, (int)NET_REST);
            DepScope d2(depP);
            snprintf(n, sizeof(n), "ns%dp", i);
            fieldText(html, n, T(T_set_net_poll), String(c.pollSec), 4, T(T_set_net_poll_hint), "number");
        }
        html += "</div>";
    };
    for (int i = 0; i < NET_SLOTS; i++) {
        { NetGuard ng; c = gCfg.net[i]; }
        if (c.type == NET_OFF && !capturing) { if (freeSlots.length()) freeSlots += ','; freeSlots += i; continue; }
        renderSlot(i, false);
    }
    if (freeSlots.length()) {
        c = NetSlotCfg();
        html += "<template class='frt' data-g='ns' data-free='"; html += freeSlots; html += "'>";
        renderSlot(FREE_SENTINEL, true);
        html += "</template>";
    }
    addButton(html, "ns", T_set_add_net);
    // the TTN format is offered for REST only (the plain-number format for MQTT only); "Test connection" runs
    // one request with the slot's fields (nothing is saved) and polls for the result
    html += "<script>document.addEventListener('DOMContentLoaded',function(){var d=document;"
            "d.addEventListener('click',function(e){var b=e.target.closest&&e.target.closest('[data-ulrepair]');if(!b)return;var r=b.nextElementSibling;"
            "fetch('/api/link/repair',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'slot='+(parseInt(b.getAttribute('data-ulrepair'))+1)}).then(function(x){r.textContent=x.ok?'" + String(T(T_set_ul_repair_done)) + "':'" + String(T(T_set_ul_repair_failed)) + "';})"
            ".catch(function(){r.textContent='" + String(T(T_set_ul_repair_failed)) + "';});});"
            "function bind(i){var t=d.querySelector('[name=ns'+i+'t]'),f=d.querySelector('[name=ns'+i+'f]');if(!t||!f)return;"
            "function u(){var h=false;for(var o of f.options){o.hidden=(o.value=='3'&&t.value!='2')||(o.value=='1'&&t.value=='2');}"
            "if(f.selectedOptions[0]&&f.selectedOptions[0].hidden){f.value='0';f.dispatchEvent(new Event('change',{bubbles:true}));}}"
            "t.addEventListener('change',u);u();"
            "var b=d.querySelector('[data-nettest=\"'+i+'\"]'),r=d.getElementById('nettest'+i);if(!b||!r)return;"
            "function poll(){fetch('/api/net/test').then(function(x){return x.json();}).then(function(j){r.textContent=j.text;"
            "if(j.state==1)setTimeout(poll,1500);else b.disabled=false;}).catch(function(){b.disabled=false;});}"
            "b.addEventListener('click',function(){var p=new URLSearchParams();"
            "d.querySelectorAll('[name^=ns'+i+']').forEach(function(e){p.append(e.name,e.value);});p.append('slot',i);"
            "b.disabled=true;r.textContent='" + String(T(T_set_net_test_running)) + "';"
            "fetch('/api/net/test',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:p.toString()})"
            "  .then(function(x){if(x.ok)poll();else{r.textContent='" + String(T(T_set_net_test_failed)) + "';b.disabled=false;}})"
            "  .catch(function(){b.disabled=false;});});}"
            "for(var i=0;i<" + String(NET_SLOTS) + ";i++)bind(i);"
            "(window.wnAdded=window.wnAdded||[]).push(function(e){e.querySelectorAll('select').forEach(function(s){var m=/^ns(\\d+)t$/.exec(s.name);if(m)bind(+m[1]);});});});</script>";
    html += "</details></section>";
}

// The result of a formula as text (computed sensors, settings page): "now: 18.5" or the error with its position.
String compResultText(const FormulaResult& r)
{
    switch (r.err) {
        case FE_OK: {
            if (!r.has) return T(T_cs_no_value);
            char b[24];
            if (fabsf(r.value) >= 1e9f) { snprintf(b, sizeof(b), "%.4g", r.value); return TF(T_cs_now, String(b)); }   // %.2f would not fit
            snprintf(b, sizeof(b), "%.2f", r.value);
            for (char* e = b + strlen(b) - 1; e > b && strchr(b, '.') && (*e == '0' || *e == '.'); e--) { const bool dot = *e == '.'; *e = '\0'; if (dot) break; }
            return TF(T_cs_now, String(b));
        }
        case FE_EMPTY:        return String();
        case FE_TOO_LONG:     return TF(T_cs_err_too_long, String((unsigned)FORMULA_MAX_LEN));
        case FE_TOO_DEEP:     return TF(T_cs_err_too_deep, String(FORMULA_MAX_DEPTH), String(r.pos));
        case FE_EXPECTED:     return TF(T_cs_err_expected, String(r.arg), String(r.pos));
        case FE_UNKNOWN_NAME: {
            String m = TF(T_cs_err_unknown_name, String(r.arg), String(r.pos));
            const String use = oldNameUse(r.arg, false);   // an older spelling: say what to write
            return use.length() ? m + " - " + TF(T_set_old_name_use, use) : m;
        }
        case FE_UNKNOWN_FUNC: return TF(T_cs_err_unknown_func, String(r.arg), String(r.pos));
        case FE_ARGS:         return TF(T_cs_err_args, String(r.arg), String(r.pos));
        case FE_UNIT:         return TF(T_cs_err_unit, String(r.arg), String(r.pos));
        case FE_UNIT_MIX:     return TF(T_cs_err_unit_mix, String(r.arg), String(r.pos));
        default:              return TF(T_cs_err_syntax, String(r.pos));
    }
}

// The kind of a computed value in the page language.
const char* kindName(uint8_t k)
{
    static const TextId KT[VKIND_COUNT] = { T_set_vk_measurement, T_set_vk_counter, T_set_vk_direction, T_set_vk_wind_speed };
    return T(KT[k < VKIND_COUNT ? k : 0]);
}

// Settings -> Sensors -> Computed values (computed.h): one block per group - its on tick, the delete tick and a table of
// its values (key, formula with its current result below, quantity, kind, order, remove). Name and custom ID of a group
// come from the sensor list (it is one of its entries); a new group asks for its custom ID here. 40 value rows are
// rendered in all (the used ones, then free ones that "+ Value" reveals), the POST packs the used rows by (group, position).
// Fields: cg<j>on / cg<j>del / cg<j>id / cg<j>name, rows cv<i>g / k / f / q / t / p.
void renderStationValues(HtmlOut& html);
void renderComputedSensors(HtmlOut& html)
{
    sectionStart(html, T(T_cs_own_title), false, hintMore(T_cs_note, T_cs_note_more).c_str(), true, "compsens");
    std::unique_ptr<CompSettings> cs(new (std::nothrow) CompSettings());
    if (!cs) { html += "</section>"; return; }
    compSettingsRead(*cs);
    const std::vector<LogicalSensor> all = computedEntries();
    html += "<script>var KEYH="; jsString(html, T(T_cs_key_chars)); html += ",IDH="; jsString(html, T(T_cs_id_chars)); html += ",CVW="; jsString(html, T(T_cs_warn_convert)); html += ";</script>";   // the hints of the key / ID filters (form_ui.h)
    placeholderBox(html, "formula", "^cv\\d+f$");   // above the groups, as in the other forms with placeholders
    {   // the template chooser: one for the page, it fills the first free row of the chosen group (the formula stays editable)
        static const TextId TPL_TEXT[] = { T_cs_tpl_dewpoint, T_cs_tpl_feelslike, T_cs_tpl_cloudbase, T_cs_tpl_abshum, T_cs_tpl_vpd, T_cs_tpl_vpdleaf, T_cs_tpl_rhat, T_cs_tpl_wbgt,
                                           T_cs_tpl_et0, T_cs_tpl_temp_f, T_cs_tpl_press_inhg, T_cs_tpl_wind_mph, T_cs_tpl_rain_in, T_cs_tpl_free };
        static const TextId IN_TEXT[CI_COUNT] = { T_cs_in_t, T_cs_in_rh, T_cs_in_w, T_cs_in_tm, T_cs_in_tt, T_cs_in_tl, T_cs_in_tg, T_cs_in_ta, T_cs_in_ha, T_cs_in_p, T_cs_in_rain, T_cs_in_solar };
        static const char* const IN_ID[CI_COUNT] = { "t", "rh", "w", "tm", "tt", "tl", "tg", "ta", "ha", "p", "r", "s" };
        static_assert(sizeof(TPL_TEXT) / sizeof(TPL_TEXT[0]) == 14, "one text per template");
        std::vector<int> groups;
        for (int j = 0; j < COMP_GROUPS; j++) for (const LogicalSensor& x : all) if (x.sourceId == compSensorId(j)) groups.push_back(j);
        html += "<details class='cvtpl' id='cvtpl' data-h1='"; appendEscaped(html, T(T_cs_hint_hum)); html += "' data-h2='"; appendEscaped(html, T(T_cs_tpl_pick)); html += "' data-h3='"; appendEscaped(html, T(T_cs_tpl_nofree)); html += "' data-comp='";
        for (size_t g = 0; g < groups.size(); g++) for (const LogicalSensor& x : all) if (x.sourceId == compSensorId(groups[g])) { if (g) html += ','; appendEscaped(html, x.customId); }
        html += "'><summary>"; html += T(T_cs_tpl_title); html += "</summary><div class='slot'>";
        html += "<label><span>"; html += T(T_cs_tpl_group); html += "</span><select class='tplg'>";
        for (int j : groups) for (const LogicalSensor& x : all) if (x.sourceId == compSensorId(j)) { html += "<option value='"; html += j; html += "'>"; appendEscaped(html, x.customId); html += "</option>"; }
        html += "</select></label><label><span>"; html += T(T_cs_tpl_what); html += "</span><select class='tplw'>";
        for (int i = 0; i < COMP_TEMPLATE_COUNT; i++) { html += "<option value='"; html += COMP_TEMPLATES[i].id; html += "'>"; html += T(TPL_TEXT[i]); html += "</option>"; }
        html += "</select></label><label><span>"; html += T(T_cs_tpl_sensor); html += "</span><select class='tpls'></select></label>";
        html += "<details><summary>"; html += T(T_cs_tpl_inputs); html += "</summary>";
        static const uint32_t MASK_T = 1u << VQ_TEMPERATURE, MASK_H = 1u << VQ_HUMIDITY, MASK_W = 1u << VQ_WIND_SPEED,
                              MASK_P = 1u << VQ_PRESSURE, MASK_R = 1u << VQ_PRECIPITATION;
        const uint32_t masks[CI_COUNT] = { MASK_T, MASK_H, MASK_W, MASK_T, MASK_T, MASK_T, MASK_T, MASK_T, MASK_H, MASK_P, MASK_R, 1u << VQ_NUMBER };   // solar W/m2: a plain number
        for (int c = 0; c < CI_COUNT; c++) {
            html += "<label class='tpli' data-i='"; html += IN_ID[c]; html += "'><span>"; html += T(IN_TEXT[c]); html += "</span>";
            char nm[16]; snprintf(nm, sizeof(nm), "cvtpl_%s", IN_ID[c]);
            // the outdoor air of the WBGT: the station's values offered too and preselected (the sensor pick fills only the globe)
            const bool air = c == CI_AIR_TEMP || c == CI_AIR_HUM;
            valueSelect(html, nm, air ? (c == CI_AIR_TEMP ? "station.temp" : "station.hum") : "", masks[c], "&ndash;", air);
            html += "</label>";
        }
        html += "</details><p><button type='button' class='btn tpladd'>"; html += T(T_cs_tpl_add); html += "</button> <span class='dim tplmsg'></span></p>";
        html += "<p class='dim tplhint' style='display:none'><span></span> <button type='button' class='btn tplrh' style='display:none'>"; html += T(T_cs_use_rhat); html += "</button></p>";
        html += "</div></details><script>var CVTPL=[";
        for (int i = 0; i < COMP_TEMPLATE_COUNT; i++) {
            const CompTemplate& t = COMP_TEMPLATES[i];
            if (i) html += ',';
            html += "{id:'"; html += t.id; html += "',k:'"; html += t.key; html += "',q:'"; html += VP_QUANTITIES[t.quantity].key; html += "',t:'"; html += VALUE_KIND_KEYS[t.kind];
            html += "',i:["; for (int c = 0; c < 4 && t.inputs[c] != CI_COUNT; c++) { if (c) html += ','; html += "'"; html += IN_ID[t.inputs[c]]; html += "'"; }
            html += "],p:'"; html += t.pattern; html += "'}";
        }
        html += "];</script>";
    }
    {   // the quantity and kind options of every row: once per page (the rows' selects are filled from these on load)
        html += "<template id='cvq'>";
        for (int q = 0; q < VQ_COUNT; q++) { html += "<option value='"; html += VP_QUANTITIES[q].key; html += "'>"; html += quantityName((uint8_t)q); html += "</option>"; }
        html += "</template><template id='cvk'>";
        for (int k2 = 0; k2 < VKIND_COUNT; k2++) { html += "<option value='"; html += VALUE_KIND_KEYS[k2]; html += "'>"; html += kindName((uint8_t)k2); html += "</option>"; }
        html += "</template>";
    }
    // Groups and rows: only the used ones are rendered; a new group / row comes from a <template> (index FREE_SENTINEL, the script
    // replaces it; 9998 in a row = its group), instead of 8 empty group boxes and 40 rows with their selects.
    int idx = 0;
    char n[24];
    auto row = [&](const CompValue* v, int i, int jg) {
        char nk[16], nf[16], nq[16], nt[16], np[16], ng[16];
        snprintf(nk, sizeof(nk), "cv%dk", i); snprintf(nf, sizeof(nf), "cv%df", i); snprintf(nq, sizeof(nq), "cv%dq", i);
        snprintf(nt, sizeof(nt), "cv%dt", i); snprintf(np, sizeof(np), "cv%dp", i); snprintf(ng, sizeof(ng), "cv%dg", i);
        const char* k = v ? v->key : ""; const char* f = v ? v->f : "";
        if (v) { capture(nk, k); capture(nf, f); capture(nq, VP_QUANTITIES[v->quantity].key); capture(nt, VALUE_KIND_KEYS[v->kind]); capture(ng, String(jg)); capture(np, String(i)); }
        html += "<tr class='cvr'><td><input type='hidden' name='"; html += ng; html += "' value='"; html += jg; html += "'><input type='hidden' name='"; html += np; html += "' value='"; html += i;
        html += "'>";
        if (v) { html += "<input type='hidden' name='cv"; html += i; html += "o' value='"; appendEscaped(html, k); html += "'>"; }   // the key as saved: a change is a rename
        html += "<input name='"; html += nk; html += "' maxlength='"; html += (unsigned)(VP_KEY_LEN - 1); html += "' pattern='[a-z][a-z0-9_]*' size='10' class='cvk' value='"; appendEscaped(html, k); html += "'></td><td>";
        html += "<input name='"; html += nf; html += "' maxlength='"; html += (unsigned)FORMULA_MAX_LEN; html += "' class='cvf' value='"; appendEscaped(html, f); html += "'>";
        String res = f[0] ? compResultText(compCheck(f)) : String();
        html += "<br><small class='csr dim' data-r='"; html += nf; html += "'>"; appendEscaped(html, res.c_str()); html += "</small><small class='csw warnc' style='display:none'><br></small></td><td><select name='"; html += nq;
        html += "' class='cvsel' data-l='cvq' data-v='"; if (v) html += VP_QUANTITIES[v->quantity].key; html += "'></select></td><td><select name='"; html += nt;
        html += "' class='cvsel' data-l='cvk' data-v='"; if (v) html += VALUE_KIND_KEYS[v->kind]; html += "'></select></td>";
        html += "<td class='cvb'><button type='button' class='sb' data-mv='-1' title='"; html += T(T_set_up); html += "'>&uarr;</button>"
                "<button type='button' class='sb' data-mv='1' title='"; html += T(T_set_down); html += "'>&darr;</button>"
                "<button type='button' class='sb' data-rm='1' title='"; html += T(T_cs_remove); html += "'>&#10005;</button></td></tr>";
    };
    auto groupBox = [&](const LogicalSensor* e, int j) {
        char blk[8]; snprintf(blk, sizeof(blk), "%d", j);
        html += "<div class='slot cgb' data-j='"; html += j; html += "' data-cid='";
        if (e) appendEscaped(html, e->customId);
        html += "'>";
        if (e) {
            html += "<h4>"; appendEscaped(html, e->customId);
            if (e->displayName[0]) { html += " &middot; "; appendEscaped(html, e->displayName); }
            html += " <small class='dim'>ID "; char id[12]; snprintf(id, sizeof(id), "%08lX", (unsigned long)compSensorId(j)); html += id; html += "</small></h4>";
            snprintf(n, sizeof(n), "cg%don", j);
            fieldCheck(html, n, T(T_cs_on), cs->on[j] != 0, j == 0 ? T(T_cs_on_hint) : nullptr);
            snprintf(n, sizeof(n), "cg%ddel", j);
            html += "<label><span>"; html += T(T_cs_delete); html += "<small>"; html += T(T_cs_delete_hint); html += "</small></span><input type='checkbox' name='"; html += n; html += "' value='1'></label>";
        } else {   // a new group: its custom ID and name
            html += "<h4>"; html += T(T_cs_new); html += "</h4>";
            snprintf(n, sizeof(n), "cg%did", j);
            html += "<label><span>"; html += T(T_set_th_custom_id); html += "<small>"; html += T(T_cs_new_hint); html += "</small></span><input name='"; html += n; html += "' maxlength='"; html += (unsigned)LS_CUSTOM_ID_MAX; html += "' pattern='[A-Za-z0-9_\\-]+' class='cgid'></label>";   // lsCustomIdCheck's characters (form_ui.h idFilter)
            snprintf(n, sizeof(n), "cg%dname", j);
            html += "<label><span>"; html += T(T_set_th_name); html += "</span><input name='"; html += n; html += "' maxlength='24'></label>";
            snprintf(n, sizeof(n), "cg%don", j);
            html += "<input type='hidden' name='"; html += n; html += "' value='1'>";   // a new group starts switched on
        }
        html += "<table class='rft cvt' id='cvt"; html += blk; html += "'><tr><th>"; html += T(T_cs_col_key); html += "</th><th>"; html += T(T_cs_col_formula); html += "</th><th>"; html += T(T_set_vm_quantity);
        html += "</th><th>"; html += T(T_cs_col_kind); html += "</th><th></th></tr>";
        if (e) for (int i = 0; i < COMP_VALUES; i++) if (cs->v[i].used() && cs->v[i].group == j) row(&cs->v[i], idx++, j);
        html += "</table><button type='button' class='addbtn' data-add='cvrow' data-gv='"; html += blk; html += "' data-into='cvt"; html += blk; html += "'>"; html += T(T_cs_add_value); html += "</button>";
        html += "</div>";
    };
    String freeGroups;
    for (int j = 0; j < COMP_GROUPS; j++) {
        const LogicalSensor* e = nullptr;
        for (const LogicalSensor& x : all) if (x.sourceId == compSensorId(j)) e = &x;
        if (e) groupBox(e, j);
        else { if (freeGroups.length()) freeGroups += ','; freeGroups += j; }
    }
    if (freeGroups.length()) {
        html += "<template class='frt' data-g='cg' data-free='"; html += freeGroups; html += "'>";
        groupBox(nullptr, FREE_SENTINEL);
        html += "</template>";
    }
    {   // the free row indices (after the used ones) and the row prototype
        String freeRows;
        for (int i = idx; i < COMP_VALUES; i++) { if (freeRows.length()) freeRows += ','; freeRows += i; }
        html += "<template class='frt' data-g='cvrow' data-free='"; html += freeRows; html += "'>";
        row(nullptr, FREE_SENTINEL, FREE_SENTINEL - 1);
        html += "</template>";
    }
    addButton(html, "cg", T_cs_add);
    // result while typing (600 ms after the last key), order buttons, remove buttons; all by delegation (rows and groups can be added)
    html += "<script>document.addEventListener('DOMContentLoaded',function(){var d=document,tm={};"
            "function fillSel(root){root.querySelectorAll('select.cvsel').forEach(function(s){s.innerHTML=d.getElementById(s.getAttribute('data-l')).innerHTML;"
            "var o=s.querySelector('option[value=\\''+s.getAttribute('data-v')+'\\']');if(o)o.defaultSelected=true;s.selectedIndex=o?o.index:0;});}"
            "fillSel(d);(window.wnAdded=window.wnAdded||[]).push(fillSel);"
            "function names(){var a=[];d.querySelectorAll('.cgb').forEach(function(b){var c=b.getAttribute('data-cid')||(b.querySelector('.cgid')||{}).value||'';"
            "if(!c)return;b.querySelectorAll('.cvr').forEach(function(r){var k=r.querySelector('.cvk').value;if(k)a.push(c+'.'+k);});});return a.join(',');}"
            "d.addEventListener('input',function(ev){var e=ev.target;if(!e.classList||!e.classList.contains('cvf'))return;var o=e.parentNode.querySelector('.csr');if(!o)return;"
            "clearTimeout(tm[e.name]);tm[e.name]=setTimeout(function(){"
            "var p=new URLSearchParams();p.append('f',e.value);p.append('names',names());"
            "fetch('/api/computed/check',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:p.toString(),credentials:'same-origin'})"
            ".then(function(x){return x.ok?x.text():'';}).then(function(t){o.textContent=t;}).catch(function(){});},600);});"
            // convert() out of the metric unit (the target is not C / hPa / m/s / mm / mm/h / m) with a quantity other than Number:
            // the outputs and the dashboard would convert the value again - a hint under the formula, saving stays possible
            "var MET=['c','\u00b0c','hpa','mbar','m/s','mm','mm/h','m'];"
            "function cw(r){var w=r.querySelector('.csw'),f=r.querySelector('.cvf'),q=r.querySelector('select[name$=q]');if(!w||!f||!q)return;"
            "var re=/convert\\s*\\([^\"\u201c\u201d\u201e]*[\"\u201c\u201d\u201e][^\"\u201c\u201d\u201e]*[\"\u201c\u201d\u201e]\\s*,\\s*[\"\u201c\u201d\u201e]([^\"\u201c\u201d\u201e]*)/gi,m,away=false;"
            "while((m=re.exec(f.value)))if(MET.indexOf(m[1].trim().toLowerCase())<0)away=true;"
            "var on=away&&q.value&&q.value!='number';w.style.display=on?'':'none';w.lastChild&&w.lastChild.nodeType==3?w.lastChild.nodeValue=CVW:w.appendChild(d.createTextNode(CVW));}"
            "d.addEventListener('input',function(ev){var r=ev.target.closest&&ev.target.closest('.cvr');if(r&&ev.target.classList.contains('cvf'))cw(r);});"
            "d.addEventListener('change',function(ev){var r=ev.target.closest&&ev.target.closest('.cvr');if(r)cw(r);});"
            "d.querySelectorAll('.cvr').forEach(cw);"
            "function renumber(t){var n=0;t.querySelectorAll('.cvr').forEach(function(r){r.querySelector('input[name$=p]').value=n++;});}"
            "d.addEventListener('click',function(ev){var b=ev.target.closest&&ev.target.closest('.cvt button');if(!b)return;var t=b.closest('.cvt'),r=b.closest('tr');"
            "if(b.hasAttribute('data-rm')){r.querySelectorAll('input.cvk,input.cvf').forEach(function(x){x.value='';});r.style.display='none';return;}"
            "var dir=+b.getAttribute('data-mv');var o=dir<0?r.previousElementSibling:r.nextElementSibling;"
            "if(!o||!o.classList.contains('cvr'))return;if(dir<0)r.parentNode.insertBefore(r,o);else r.parentNode.insertBefore(o,r);renumber(t);});"
            // the template chooser: inputs by sensor (one sensor fills them all), the formula from the pattern, the rh_at hint
            "var C=d.getElementById('cvtpl');if(!C||typeof CVTPL=='undefined')return;"
            "var W=C.querySelector('.tplw'),S=C.querySelector('.tpls'),G=C.querySelector('.tplg'),M=C.querySelector('.tplmsg'),H=C.querySelector('.tplhint'),B=C.querySelector('.tplrh');"
            "function tpl(){for(var i=0;i<CVTPL.length;i++)if(CVTPL[i].id==W.value)return CVTPL[i];}"
            "function inSel(id){return C.querySelector('.tpli[data-i='+id+'] select');}"
            "function nm(sel){var o=sel&&sel.options[sel.selectedIndex];return o&&o.value?o.text.split(' \u00b7 ')[0]:'';}"
            "function grp(sel,l){var g=sel.querySelectorAll('optgroup');for(var i=0;i<g.length;i++)if(g[i].label==l&&g[i].children.length)return g[i];}"
            "function groups(sel){var a=[];sel.querySelectorAll('optgroup').forEach(function(g){a.push(g.label);});return a;}"
            "function show(){var t=tpl();C.querySelectorAll('.tpli').forEach(function(l){l.style.display=t.i.indexOf(l.getAttribute('data-i'))>=0?'':'none';});"
            "S.innerHTML='';var r=bySens(t);if(!r.length){S.disabled=true;return;}S.disabled=false;var f=inSel(r[0]);"
            "groups(f).forEach(function(l){if(r.every(function(i){return grp(inSel(i),l);})){var o=d.createElement('option');o.value=o.textContent=l;S.appendChild(o);}});"
            "pick();}"
            // the inputs a sensor fills: not those that offer the station's values (the WBGT's outdoor air keeps station.temp / station.hum)
            "function bySens(t){return t.i.filter(function(i){return !inSel(i).hasAttribute('data-st');});}"
            "function pick(){var t=tpl();if(!S.value)return;bySens(t).forEach(function(i){var g=grp(inSel(i),S.value);if(g)inSel(i).value=g.children[0].value;});hint();}"
            // a unit template (to_*): the input's custom ID in front of the key, so two conversions in one group do not collide (bme280_temp_f)
            "function key(t){if(t.id.indexOf('to_')!=0)return t.k;var n=nm(inSel(t.i[0])).split('.')[0].toLowerCase().replace(/[^a-z0-9_]/g,'_');"
            "return ((n?n+'_':'')+t.k).slice(0," + String((unsigned)(VP_KEY_LEN - 1)) + ").replace(/_+$/,'');}"
            "function formula(rh){var t=tpl(),s=t.p;t.i.forEach(function(i){var n=nm(inSel(i));if(i=='rh'&&rh)n=rh;s=s.split('{'+i+'}').join(n);});return s;}"
            "function hint(){var t=tpl(),sp=H.querySelector('span');H.style.display='none';B.style.display='none';B.removeAttribute('data-rh');"
            "if(t.i.indexOf('t')<0||t.i.indexOf('rh')<0||t.id=='rhat')return;var tn=nm(inSel('t')),rn=nm(inSel('rh'));if(!tn||!rn)return;"
            "var ts=tn.split('.')[0],rs=rn.split('.')[0];if(ts==rs||(C.getAttribute('data-comp')||'').split(',').indexOf(rs)>=0)return;"
            "sp.textContent=C.getAttribute('data-h1').replace('{0}',rs).replace('{1}',ts);H.style.display='';"
            "var opts=inSel('t').options,rt='';for(var i=0;i<opts.length;i++)if(opts[i].value&&opts[i].text.indexOf(rs+'.')==0){rt=opts[i].text.split(' \u00b7 ')[0];break;}"
            "if(rt){B.style.display='';B.setAttribute('data-rh','rh_at('+rn+', '+rt+', '+tn+')');}}"
            "function put(f,k,q,kd){var g=G.value,b=null;d.querySelectorAll('.cgb').forEach(function(x){if(x.getAttribute('data-j')==g)b=x;});"
            "if(!b)return false;var r=null;b.querySelectorAll('.cvr').forEach(function(x){if(!r&&!x.querySelector('.cvk').value&&!x.querySelector('.cvf').value)r=x;});"
            "if(!r){var ab=b.querySelector('.addbtn');if(!ab||ab.classList.contains('nomore'))return false;ab.click();var rs=b.querySelectorAll('.cvr');r=rs[rs.length-1];}"
            "if(!r)return false;r.style.display='';r.querySelector('.cvk').value=k;var fe=r.querySelector('.cvf');fe.value=f;"
            "r.querySelector('select[name$=q]').value=q;r.querySelector('select[name$=t]').value=kd;fe.dispatchEvent(new Event('input',{bubbles:true}));return true;}"
            // the group select lists every group box shown on the page, saved or new, by its current custom ID
            "function refG(){var cur=G.value,ids=[],h='';d.querySelectorAll('.cgb').forEach(function(x){"
            "var c=x.getAttribute('data-cid')||(x.querySelector('.cgid')||{}).value||'';if(!c)return;"
            "ids.push(c);var o=d.createElement('option');o.value=x.getAttribute('data-j');o.textContent=c;h+=o.outerHTML;});"
            "G.innerHTML=h;if(cur)G.value=cur;if(G.selectedIndex<0&&G.options.length)G.selectedIndex=0;C.setAttribute('data-comp',ids.join(','));}"
            "d.addEventListener('input',function(ev){if(ev.target.classList&&ev.target.classList.contains('cgid')){refG();hint();}});"
            "d.addEventListener('click',function(){setTimeout(refG,0);});refG();"
            "W.addEventListener('change',show);S.addEventListener('change',pick);C.querySelectorAll('.tpli select').forEach(function(s){s.addEventListener('change',hint);});"
            "C.querySelector('.tpladd').addEventListener('click',function(){var t=tpl();M.textContent='';"
            "if(t.i.some(function(i){return !nm(inSel(i));})){M.textContent=C.getAttribute('data-h2');return;}"
            "if(!put(formula(),key(t),t.q,t.t))M.textContent=C.getAttribute('data-h3');});"
            "B.addEventListener('click',function(){var r=B.getAttribute('data-rh');if(r)put(formula(r),tpl().k,tpl().q,tpl().t);});"
            "d.querySelectorAll('a.tplink').forEach(function(a){a.addEventListener('click',function(){C.open=true;W.value=a.getAttribute('data-tpl');show();"
            "['rh','tm','tt'].forEach(function(i){var s=inSel(i),n=a.getAttribute('data-'+i);for(var k=0;k<s.options.length;k++)if(s.options[k].text.split(' \u00b7 ')[0]==n)s.value=s.options[k].value;});});});"
            "show();});</script>";
    html += "</section>";
}

// POST /api/computed/check (f, names): the result text of a formula as the cycle would compute it now; names = the
// "customId.key" of the rows on the page (also those not saved yet).
void handleComputedCheck()
{
    const String f = server.arg("f");
    const String names = server.arg("names");
    server.send(200, "text/plain; charset=utf-8", compResultText(compCheck(f.c_str(), names.c_str())));
}

// ---- Settings tab "Alarms" (alarms.h, docs/alarms.md) ----
// Field names: a<i>_<x> per rule slot, nt* / po* / tg* / wh* for the channels.
// "Garten &middot; 900181A2" with a name, else the radio ID
String sensorWho(const LogicalSensor& e)
{
    char h[12]; snprintf(h, sizeof(h), "%08lX", (unsigned long)e.sourceId);
    String w;
    if (e.displayName[0]) { appendEscaped(w, e.displayName); w += " &middot; "; }
    w += h;
    return w;
}

// The kind of a ★ sensor for the selects: "wireless, IT+" / "network, REST" (net_sensor.h).
// ri = its index in the radio table (rf_table.h; -1 = not received: a radio sensor's family is then unknown).
String sensorKind(const LogicalSensor& e, int ri)
{
    const int ns = netSlotOfId(e.sourceId);
    if (ns >= 0) return TF(T_set_kind_network, netKindName(gCfg.net[ns].type, gCfg.net[ns].format));
    if (compSlotOfId(e.sourceId) >= 0) return T(T_cs_kind);
    RfBox rdBox; RfSensorReading& rd = *rdBox;
    if (!rfRead(ri, rd)) return T(T_set_kind_wireless);
    switch (rd.proto) {
        case RF_PROTO_ITPLUS17: case RF_PROTO_ITPLUS9: return TF(T_set_kind_wireless_fam, "IT+");
        case RF_PROTO_FINEOFFSET: return TF(T_set_kind_wireless_fam, "Ecowitt");
        case RF_PROTO_DAVIS:      return TF(T_set_kind_wireless_fam, "Davis");
        case RF_PROTO_VEVOR:      return TF(T_set_kind_wireless_fam, "VEVOR");
        case RF_PROTO_MQTT: case RF_PROTO_REST: case RF_PROTO_TTN: case RF_PROTO_LINK: return TF(T_set_kind_network, rfProtoName(rd.proto));
        default:                  return TF(T_set_kind_wireless_fam, "Bresser");
    }
}

// "&#9733;2 Garten &middot; 900181A2 (wireless, IT+)", not received: "(wireless, not received)". Received = a radio entry, or fresh values
// in the pool (a network sensor fed by REST / MQTT has no radio entry: value_read.h vrdReceived()).
String sensorOption(int k, const LogicalSensor& e)
{
    const int ri = rfSensorIndexForSlot(k);
    return TF(vrdReceived(e.sourceId) ? T_set_wireless_slot : T_set_wireless_slot_not_received, String(k + 1), sensorWho(e), sensorKind(e, ri));
}

// The status page's text for srcDescribe(): "radio:17000008" -> "&#9733;1 Garten" (the ★ number and
// its name, else its ID); "board" / "none" as they are.
String srcSensorText(const char* d)
{
    if (strncmp(d, "radio:", 6)) return d;
    const uint32_t id = (uint32_t)strtoul(d + 6, nullptr, 16);
    LogicalSensor e;
    if (!lsGetBySourceId(id, e)) return d + 6;
    String t = "&#9733;" + String(lsMinePosBySourceId(id) + 1) + " ";
    if (e.displayName[0]) appendEscaped(t, e.displayName); else t += d + 6;
    return t;
}

// ---- Station values (station_ref.h): one select per station value, the stored reference as the option value ----
// "customId" or "customId.key" of an entry's reference, for the page; a stored text that names no entry is shown as it is.
String svRefShown(const char* ref)
{
    char shown[LS_CUSTOM_ID_MAX + 2 + VP_KEY_LEN + 8];
    vrToShown(ref, shown, sizeof(shown));
    String s; appendEscaped(s, shown);
    return s;
}

// What a station value is fed by now: "Auto &rarr; garten.temp: -1.1 &deg;C"; wind / rain / UV: the source only.
String svResolvedText(int sv)
{
    const char* ref = gCfg.stationRef[sv];
    if (!ref[0]) return String();
    const SrcPick p = srcPick(sv);
    String what;
    if (!p.active) what = T(T_set_extra_none);
    else if (p.internalId[0]) {
        char cid[LS_CUSTOM_ID_MAX + 1];
        { LogicalSensor e; strlcpy(cid, lsGetByInternalId(p.internalId, e) ? e.customId : "", sizeof(cid)); }
        appendEscaped(what, cid);
        if (p.key[0]) { what += "."; what += p.key; }
    } else what = T(T_set_extra_none);
    String v;
    if (p.active) {
        const SrcValues s = stSnap();
        const int dec = sv == SV_LIGHT ? 0 : 1;
        if (sv == SV_TEMP && s.tempValid) v = String(temperatureForOutput(s.tempC, gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg);
        else if (sv == SV_HUM && s.humValid) v = String(s.humidity, 1) + " %";
        else if (sv == SV_PRESS && s.pressValid) v = String(s.pressAbsHpa, 1) + " hPa";
        else if (sv == SV_LIGHT && s.lightValid) v = String(s.lightLux, dec) + " lx";
        else if (sv == SV_UV && s.uvIndexValid) v = String(s.uvIndex, 1);
    }
    String t = !strcmp(ref, "auto") ? TF(T_set_sv_auto_to, what) : what;
    if (v.length()) { t += ": "; t += v; }
    return t;
}

// The last refusal per station field (a save that did not take the choice), RAM only, shown once under the field.
char gSvRefusal[SV_COUNT][200];
constexpr TextId DF_LABEL[DF_COUNT] = { T_st_dew_point, T_st_feels_like, T_st_vapour_pressure_deficit, T_st_cloud_base, T_set_press_red, T_st_abs_humidity, T_st_et0 };
char gDfRefusal[200];             // the same for the derived fields (own value or one input): the last one of a save only, the rest are in the rejected list
int8_t gDfRefusalOf = -1;         // the field it belongs to

// The derived fields (station_derived.h): per field a mode - the predefined formula, written as text with one select in place of each
// input (the station field it defaults to, or one value of a sensor), or one own value of a sensor taken as it is. Posted as dfo_<key>
// (the own value, "" = predefined) and dfi_<key>_<input>; the mode select is not posted: it only shows one of the two and clears the own value.
void renderDerivedFields(HtmlOut& html)
{
    DfRefs refs;
    int altitude;
    bool qff;
    { TablesGuard g; refs = gCfg.derivedRef; altitude = gCfg.altitudeM; qff = gCfg.pressReduction == 1; }
    html += "<style>.dfp select,.dfo select{width:auto;min-width:0;display:inline-block;field-sizing:content}@media(min-width:600px){.dfp{white-space:nowrap}.dfp.dfl{white-space:normal}}.dfv{white-space:nowrap;text-align:right}</style><h4>"; html += T(T_cs_df_title); html += "</h4><p class='dim note'>"; html += T(T_cs_df_note); html += "</p><table class='rft'>";
    for (int df = 0; df < DF_COUNT; df++) {
        const DfInfo& f = DF_INFO[df];
        html += "<tr><td><b>"; html += T(DF_LABEL[df]); html += "</b><br><code class='dim'>station."; html += f.key; html += "</code></td><td>";
        if (df == DF_QNH && qff) { html += T(T_cs_df_qff); html += "</td><td class='dfv' data-k='"; html += f.key; html += "'></td></tr>"; continue; }
        char oname[24];
        snprintf(oname, sizeof oname, "dfo_%s", f.key);
        const bool ownMode = refs.own[df][0] != '\0';
        capture(oname, String(refs.own[df]));
        html += "<select class='dfmode' data-k='"; html += f.key; html += "'><option value='0'"; if (!ownMode) html += " selected"; html += ">"; html += T(T_cs_df_mode_formula);
        html += "</option><option value='1'"; if (ownMode) html += " selected"; html += ">"; html += T(T_cs_df_mode_own); html += "</option></select> ";
        html += f.nIn > 3 ? "<span class='dfp dfl'" : "<span class='dfp'"; if (ownMode) html += " hidden"; html += "><code>";
        for (const char* p = f.pattern; *p;) {
            const char* open = strchr(p, '{');
            const char* close = open ? strchr(open, '}') : nullptr;
            String lit;
            lit.concat(p, (unsigned)(open && close ? open - p : strlen(p)));
            html += lit;
            if (!close) break;
            const size_t l = (size_t)(close - open - 1);
            if (l == 3 && !strncmp(open + 1, "alt", 3)) html += String(altitude);
            for (int i = 0; i < f.nIn; i++) {
                if (strlen(f.inName[i]) != l || strncmp(open + 1, f.inName[i], l)) continue;
                char name[32], def[24];
                snprintf(name, sizeof name, "dfi_%s_%s", f.key, f.inName[i]);
                snprintf(def, sizeof def, "%s.%s", COMP_STATION_NAME, f.inDefault[i]);
                capture(name, String(refs.in[f.slot + i]));
                valueSelect(html, name, refs.in[f.slot + i], 1u << f.inQuantity[i], def, false, "", nullptr);
            }
            p = close + 1;
        }
        html += "</code></span><span class='dfo'"; if (!ownMode) html += " hidden"; html += ">";
        valueSelect(html, oname, refs.own[df], 1u << f.quantity, T(T_cs_df_own_pick), false, "", nullptr);
        html += "</span>";
        if (gDfRefusalOf == df) {   // the last refusal, shown once under its field (the save rejected it; the old choice stays)
            html += "<p class='note'><b class='warnt'>&#9888; "; appendEscaped(html, gDfRefusal); html += "</b></p>";
            gDfRefusalOf = -1;
        }
        html += "</td><td class='dfv' data-k='"; html += f.key; html += "'></td></tr>";   // its value now (stationSelects fills it from VALS)
    }
    html += "</table>";
    {   // the anemometer's height: what et0 converts the wind from (m, one decimal)
        char wh[8];
        snprintf(wh, sizeof wh, "%d.%d", (int)gCfg.windHeight10 / 10, (int)gCfg.windHeight10 % 10);
        fieldText(html, "windh", T(T_set_wind_height), String(wh), 5, T(T_set_wind_height_hint), "number");
    }
    // the mode shows one of the two; the predefined one posts no own value; "Default mapping" or a cleared own value = predefined
    html += R"JS(<script>document.addEventListener('DOMContentLoaded',function(){document.querySelectorAll('select.dfmode').forEach(function(m){
var r=m.parentNode,p=r.querySelector('.dfp'),o=r.querySelector('.dfo'),v=o.querySelector('select');
function u(){var w=m.value==='1';p.hidden=w;o.hidden=!w;}
m.addEventListener('change',function(){if(m.value!=='1')v.value='';u();});
v.addEventListener('change',function(){if(v.value==='')m.value='0';u();});u();});
if(window.CSS&&CSS.supports('field-sizing','content'))return;
var c=document.createElement('canvas').getContext('2d');
function fit(s){var o=s.options[s.selectedIndex],cs=getComputedStyle(s);c.font=cs.font;
s.style.width=Math.ceil(c.measureText(o?o.text:'').width+parseFloat(cs.paddingLeft)+parseFloat(cs.paddingRight)+26)+'px';}
function all(){document.querySelectorAll('.dfp select,.dfo select').forEach(fit);}
document.addEventListener('change',function(e){if(e.target.matches('.dfp select,.dfo select'))fit(e.target);});
window.addEventListener('load',all);document.addEventListener('focusout',function(e){if(e.target.matches&&e.target.matches('.dfp select,.dfo select'))fit(e.target);});});</script>)JS";
}

void renderStationValues(HtmlOut& html)
{
    const TextId labels[SV_COUNT] = { T_set_src_temp, T_set_source_wind, T_set_source_rain, T_set_source_uv, T_set_source_light, T_opt_source_pressure, T_set_src_hum };
    const AirMask mask = boardAirMask();
    // The text of every table entry as an option of a "sensor" choice, once (SSEL, by internal ID); every select holds only its current
    // choice and the list of the IDs it offers (data-s), the script fills the rest from SSEL and the page's VALS (K26).
    html += "<script>var SSEL={";
    {
        int minePos = 0;
        bool first = true;
        for (int i = 0; i < LS_MAX; i++) {
            LogicalSensor entry; if (!lsGet(i, entry)) break;
            const LogicalSensor& e = entry;
            {   // a JSON / plain network sensor has no natural values: it is no choice as a whole (svRefCheck refuses it), only its values are
                const int ns = netSlotOfId(e.sourceId);
                if (ns >= 0 && !netFormatSelfDescribing(gCfg.net[ns].format)) { minePos++; continue; }
            }
            String text;
            if (lsIsBoard(e)) {
                appendEscaped(text, e.customId);
                text += " <span class='dim'>("; text += T(T_set_grp_board); text += ")</span>";
            } else text = sensorOption(minePos++, e);
            String t = first ? "" : ",";
            first = false;
            jsonEscapeInto(t, e.internalId); t += ':'; jsonEscapeInto(t, text.c_str());
            html += t;
        }
    }
    html += "};</script>";
    html += "<div class='slot' id='station'><span id='valuesrc'></span><p class='dim note'>"; html += hintMore(T_set_value_sources_note, T_set_value_sources_note_more); html += "</p>";
    // shown in reading order (the enum keeps the stored / parameter order)
    static const StationValue ORDER[SV_COUNT] = { SV_TEMP, SV_HUM, SV_PRESS, SV_WIND, SV_RAIN, SV_UV, SV_LIGHT };
    for (const StationValue s : ORDER) {
        const int sv = (int)s;
        const char* cur = gCfg.stationRef[sv];
        String offerIds;            // the internal IDs of the sensors this value offers (their values of the matching quantity)
        String wholeIds;            // of these, the ones offered as a whole sensor (svWholeOffered)
        bool known = !cur[0] || !strcmp(cur, "auto");
        String curText;             // the text of the current choice (a value: "garten.temp . 7.4 C")
        ValueRef curRef; const bool curParsed = vrParse(cur, curRef);
        for (int i = 0; i < LS_MAX; i++) {
            LogicalSensor entry; if (!lsGet(i, entry)) break;   // one copy at a time: the texts call functions that take the lock themselves
            const LogicalSensor& e = entry;
            if (lsIsBoard(e)) {
                const int bi = btIndexOfTableId(e.sourceId);
                bool offer = false;
                if (btIsProbe(bi)) offer = s == SV_TEMP && gCfg.probeRom[bi];
                else if (btIsPcb(bi)) {
                    const int k = btPcbOfIndex(bi);
                    offer = (k == BT_PCB_ANEMOMETER && s == SV_WIND && srcBoardHas(SV_WIND)) || (k == BT_PCB_RAINGAUGE && s == SV_RAIN && srcBoardHas(SV_RAIN)) ||
                            (k == BT_PCB_UVINPUT && s == SV_UV && srcBoardHas(SV_UV));
                } else if (btIsChip(bi)) {
                    const int ch = btChipOfIndex(bi);
                    offer = (s == SV_TEMP || s == SV_HUM) ? airThChip(mask) == ch : s == SV_PRESS ? airPressChip(mask) == ch : s == SV_LIGHT ? airLightChip(mask) == ch : false;
                }
                if (!offer) continue;
            }
            if (offerIds.length()) offerIds += ',';
            offerIds += e.internalId;
            const bool whole = lsIsBoard(e) || svWholeOffered(s, e.sourceId);
            if (whole) { if (wholeIds.length()) wholeIds += ','; wholeIds += e.internalId; }
            if (curParsed && !strcmp(curRef.internalId, e.internalId) && curRef.kind == VR_SENSOR) {
                known = true;
                if (!whole) appendEscaped(curText, e.customId);   // a stored pick no longer offered: kept and shown by name
            }
            if (curParsed && !strcmp(curRef.internalId, e.internalId) && curRef.kind == VR_VALUE) {   // every value of the entry whose quantity matches
                std::unique_ptr<VrdKeyList> kl(new (std::nothrow) VrdKeyList());   // 3 KB: not on the task stack
                const int nk = kl ? vrdKeys(e.sourceId, kl->k, VP_PER_OWNER) : 0;
                for (int j = 0; j < nk; j++)
                    if (!strcmp(kl->k[j], curRef.key) && vmQuantity(e.internalId, kl->k[j]) == svQuantity(s)) {
                        known = true;
                        appendEscaped(curText, e.customId); curText += "."; curText += kl->k[j]; curText += " &middot; "; curText += valueNowText(e.sourceId, kl->k[j], svQuantity(s));
                    }
            }
        }
        if (!known) curText = TF(T_set_sv_not_found, svRefShown(cur));
        const char* name = svName(s);
        char field[16]; snprintf(field, sizeof(field), "sv_%s", name);
        String hint = sv == SV_TEMP   ? hintMore(T_set_used_for_lorawan_mqtt_weather, T_set_used_for_lorawan_mqtt_weather_more) :
                      sv == SV_PRESS  ? hintMore(T_set_station_pressure_bme280_or_a, T_set_station_pressure_bme280_or_a_more) :
                      sv == SV_LIGHT  ? hintMore(T_set_light_source_hint, T_set_light_source_hint_more) :
                      sv == SV_RAIN   ? String(T(T_set_switching_keeps_the_rain_totals)) :
                      sv == SV_HUM    ? hintMore(T_set_src_hum_hint, T_set_src_hum_hint_more) : String();
        if (sv == SV_TEMP && !strcmp(cur, "auto") && !srcPick(SV_TEMP).active) { if (hint.length()) hint += "<br>"; hint += T(T_set_temp_auto_none); }
        const String now = svResolvedText(sv);
        if (now.length()) { if (hint.length()) hint += "<br>"; hint += "<b>"; hint += now; hint += "</b>"; }
        const String curS = cur;
        capture(field, curS);
        String label = T(labels[sv]); label += " <span class='dim'>station."; label += name; label += "</span>";
        labelStart(html, label.c_str(), hint.length() ? hint.c_str() : nullptr);
        html += "<select name='"; html += field; formAttr(html); html += "' class='svsel' data-def='"; html += mdStationRef(sv);
        html += "' data-cur='"; appendEscaped(html, cur); html += "' data-s='"; html += offerIds; html += "' data-w='"; html += wholeIds;
        html += "' data-q='"; html += VP_QUANTITIES[svQuantity(s)].key;
        html += "' data-auto='"; appendEscaped(html, T(sv == SV_TEMP ? T_opt_auto_temp_star : sv == SV_HUM ? T_opt_auto_hum_temp : T_opt_auto_board_first_then_wireless));
        html += "'>";
        // the current choice only; the script builds the list around it
        if (!cur[0]) { html += "<option value='' selected>"; html += T(T_opt_off_not_reported); html += "</option>"; }
        else if (!strcmp(cur, "auto")) { html += "<option value='auto' selected>"; appendEscaped(html, T(sv == SV_TEMP ? T_opt_auto_temp_star : sv == SV_HUM ? T_opt_auto_hum_temp : T_opt_auto_board_first_then_wireless)); html += "</option>"; }
        else { html += "<option value='"; appendEscaped(html, cur); html += "' selected>"; html += curText.length() ? curText : String(cur); html += "</option>"; }
        html += "</select></label>";
        if (gSvRefusal[sv][0]) {   // the last refusal of this field, shown once (the save rejected it; the old choice stays)
            html += "<p class='note'><b class='warnt'>&#9888; "; appendEscaped(html, gSvRefusal[sv]); html += "</b></p>";
            gSvRefusal[sv][0] = '\0';
        }
        if (s == SV_PRESS) {   // sea-level pressure of the station: QNH or QFF (sources.cpp)
            const Option redOpts[] = { { 0, T(T_set_press_red_qnh) }, { 1, T(T_set_press_red_qff) } };
            fieldSelect(html, "pressred", T(T_set_press_red), gCfg.pressReduction, redOpts, 2, hintMore(T_set_press_red_hint, T_set_press_red_hint_more).c_str());
        }
        if (s == SV_LIGHT) {   // lux <-> W/m2 of the light source (sources.cpp srcLightSolar), also for the radiation sunshine methods
            char lf[16] = "";
            if (gCfg.sunLuxFactor10 > 0) snprintf(lf, sizeof lf, "%d.%d", (int)gCfg.sunLuxFactor10 / 10, (int)gCfg.sunLuxFactor10 % 10);
            fieldText(html, "sunluxf", T(T_set_sun_lux_factor), String(lf), 7, hintMore(T_set_sun_lux_factor_hint, T_set_sun_lux_factor_hint_more).c_str(), "number");
        }
        if (s == SV_WIND) {   // a single value as the wind is the speed: its gust and direction are two more values (Config::windPartRef)
            html += "<div id='windparts'"; if (!(curParsed && curRef.kind == VR_VALUE)) html += " hidden"; html += ">";
            for (int part = 0; part < 2; part++) {
                const char* pc = gCfg.windPartRef[part];
                capture(part ? "sv_windd" : "sv_windg", String(pc));
                labelStart(html, T(part ? T_set_wind_part_dir : T_set_wind_part_gust), part ? nullptr : T(T_set_wind_parts_hint));
                valueSelect(html, part ? "sv_windd" : "sv_windg", pc, 1u << (part ? VQ_NUMBER : VQ_WIND_SPEED), T(part ? T_set_wind_part_none_dir : T_set_wind_part_none_gust), false, "", nullptr);
                html += "</label>";
            }
            html += "</div>";
            html += R"JS(<script>document.addEventListener('DOMContentLoaded',function(){var s=document.querySelector('[name=sv_wind]'),d=document.getElementById('windparts');if(!s||!d)return;
function u(){d.hidden=!/^@[^.]+\./.test(s.value);}s.addEventListener('change',u);u();});</script>)JS";
        }
        if (s == SV_HUM && !strcmp(cur, "auto") && srcPick(SV_TEMP).active && !srcPick(SV_HUM).active) {   // Auto: the temperature's sensor has no humidity
            html += "<p class='dim note'>";
            html += TF(T_set_hum_none, String("<a href='#compsens' class='tplink' data-tpl='rhat' data-tt='station.temp'>") + T(T_set_hum_none_link) + "</a>");
            html += "</p>";
        }
        if (s == SV_HUM) {   // a humidity from another sensor than the temperature: the dew point, QFF and feels-like combine the two
            const SrcPick tp = srcPick(SV_TEMP), hp = srcPick(SV_HUM);
            SvHumHint hint;
            String tc, hc, tcRaw, hcRaw;
            lsWithTable([&](const LogicalSensorTable& t) {
                hint = svHumMismatch(tp.active ? tp.internalId : "", hp.active ? hp.internalId : "", t);
                const int te = lsFindByInternalId(t, tp.internalId), he = lsFindByInternalId(t, hp.internalId);
                if (te >= 0) tcRaw = t[te].customId;
                if (he >= 0) hcRaw = t[he].customId;
            });
            if (hint.mismatch) {
                appendEscaped(tc, tcRaw.c_str()); appendEscaped(hc, hcRaw.c_str());
                html += "<p class='dim note'>"; html += TF(T_set_hum_mismatch, tc, hc);
                if (hint.humTempKey[0] && tp.key[0]) {
                    html += " <a href='#compsens' class='tplink' data-tpl='rhat' data-rh='"; html += hc; html += ".hum' data-tm='"; html += hc; html += "."; html += hint.humTempKey;
                    html += "' data-tt='"; html += tc; html += "."; html += tp.key; html += "'>"; html += TF(T_set_hum_create, hc, tc); html += "</a>";
                }
                html += "</p>";
            }
        }
    }
    renderDerivedFields(html);
    html += "<script>document.addEventListener('DOMContentLoaded',function(){stationSelects({SSEL:SSEL,V:VALS,S:SENS,L:{gs:";
    jsString(html, T(T_set_sv_grp_sensors)); html += ",gv:"; jsString(html, T(T_set_sv_grp_values)); html += ",off:"; jsString(html, T(T_opt_off_not_reported));
    html += "}});});</script>";
    html += "<table class='rft ov' style='display:table;width:100%'><tbody id='stder'></tbody></table>";   // the derived values: read-only, built from VALS
    html += "<p><button type='button' class='btn' data-defmap='sv_,dfo_,dfi_'>"; html += T(T_set_map_default);
    html += "</button> <span class='dim'>"; html += T(T_set_map_default_hint); html += "</span></p></div>";
}

// The status page's text for a station value: "Auto &rarr; garten", "garten.weather_temp", "bme280", "ds1", "off" (the custom ID
// of the entry that feeds it, with the value for a single value).
String srcStatusText(int sv)
{
    const char* ref = gCfg.stationRef[sv];
    if (!ref[0]) return String(T(T_se_off));
    const SrcPick p = srcPick(sv);
    String what;
    if (p.active && p.internalId[0]) {
        char cid[LS_CUSTOM_ID_MAX + 1] = "";
        { LogicalSensor e; if (lsGetByInternalId(p.internalId, e)) strlcpy(cid, e.customId, sizeof(cid)); }
        appendEscaped(what, cid);
        ValueRef r;
        if (vrParse(ref, r) && r.kind == VR_VALUE) { what += "."; what += r.key; }
    } else if (p.active) {
        char d[24]; srcDescribe((StationValue)sv, d, sizeof(d)); what = srcSensorText(d);
    } else what = T(T_set_extra_none);
    return !strcmp(ref, "auto") ? TF(T_set_sv_auto_to, what) : what;
}

// The fields of the fixed outputs (out_fields.h): per target the value each field sends - a value select (grouped by sensor, filtered by
// the field's quantities, with Auto where the field has one), the value it resolves to now, and "Default mapping" for the target.
// Posted as of<target>_<field id>; the stored form is orefs (out_refs_store.h).
// The ★ sensors as <option>s (value = prefix + internal ID; the name, else the kind, and the Ecowitt / radio ID), the one whose
// value is `selected` marked; a selected ID no longer in the table stays as its own option (the alarm rules, the WeeWX status fields).
void starSensorOptions(HtmlOut& html, const char* selected, const char* prefix)
{
    bool listed = !selected[0];
    for (int k = 0; k < lsMineCount(); k++) {
        const LogicalSensor& e = starEntry(k);
        const int ri = rfSensorIndexForSlot(k);
        RfBox srCopyBox; RfSensorReading& srCopy = *srCopyBox;
        const RfSensorReading* sr = rfRead(ri, srCopy) ? &srCopy : nullptr;
        char hex[12], val[LS_INTERNAL_ID_LEN + 4];
        snprintf(hex, sizeof(hex), "%08lX", (unsigned long)e.sourceId);
        snprintf(val, sizeof(val), "%s%s", prefix, e.internalId);
        html += "<option value='"; html += val; html += "'";
        if (!strcmp(val, selected)) { html += " selected"; listed = true; }
        html += ">";
        if (e.displayName[0]) appendEscaped(html, e.displayName); else html += sr ? rfKindText(*sr) : String(e.customId);
        uint32_t eco;
        html += " &middot; ";
        if (sr && sr->proto == RF_PROTO_FINEOFFSET && rfEcowittId(e.sourceId, eco)) { char ec[8]; snprintf(ec, sizeof(ec), "%lX", (unsigned long)eco); html += ec; }
        else html += hex;
        html += "</option>";
    }
    if (!listed) { html += "<option value='"; appendEscaped(html, selected); html += "' selected>"; appendEscaped(html, selected); html += "</option>"; }
}

String ofFieldLabel(const char* id)
{
    static const struct { const char* id; TextId t; } L[] = {
        { "temp", T_of_f_temp }, { "hum", T_of_f_hum }, { "dew", T_of_f_dew }, { "press", T_of_f_press }, { "press_abs", T_of_f_press_abs }, { "rain_day", T_of_f_rain_day },
        { "rain_1h", T_of_f_rain_1h }, { "rain_24h", T_of_f_rain_24h }, { "rain_rate", T_of_f_rain_rate }, { "rain_event", T_of_f_rain_event },
        { "rain_week", T_of_f_rain_week }, { "rain_month", T_of_f_rain_month }, { "rain_year", T_of_f_rain_year }, { "wind", T_of_f_wind },
        { "gust", T_of_f_gust }, { "dir", T_of_f_dir }, { "gust_max", T_of_f_gust_max }, { "uv", T_of_f_uv }, { "solar", T_of_f_solar },
        { "lux", T_of_f_lux }, { "sunshine", T_of_f_sunshine }, { "tendency", T_of_f_tendency }, { "indoor_temp", T_of_f_indoor_temp },
        { "indoor_hum", T_of_f_indoor_hum }, { "rain_total", T_of_f_rain_total } };
    for (size_t i = 0; i < sizeof L / sizeof L[0]; i++) if (!strcmp(L[i].id, id)) return T(L[i].t);
    const size_t n = strlen(id);
    if (n && id[n - 1] >= '1' && id[n - 1] <= '4') {
        const String d(id[n - 1]);
        if (!strncmp(id, "soil_temp", 9)) return TF(T_set_extra_soil, d);
        if (!strncmp(id, "xtemp", 5)) return TF(T_of_f_xtemp, d);
        if (!strncmp(id, "moist", 5)) return TF(T_set_extra_moist, d);
        if (!strncmp(id, "hum", 3)) return TF(T_set_extra_hum, d);
        if (!strncmp(id, "leaf", 4)) return TF(T_set_extra_leaf, d);
    }
    if (!strcmp(id, "pm1")) return "PM1";
    if (!strcmp(id, "pm25")) return "PM2.5";
    if (!strcmp(id, "pm10")) return "PM10";
    if (!strcmp(id, "snow")) return T(T_set_extra_snow);
    // the WeeWX sensor status fields
    if (!strcmp(id, "rxCheckPercent")) return T(T_of_f_rx_main);
    if (!strcmp(id, "txBatteryStatus")) return T(T_of_f_bat_main);
    static const struct { const char* id; TextId t; } B[] = { { "bat_out", T_of_f_temp }, { "bat_wind", T_of_f_wind }, { "bat_rain", T_of_f_rain_total }, { "bat_uv", T_of_f_uv } };
    for (const auto& b : B) if (!strcmp(b.id, id)) return TF(T_of_f_bat_of, String(T(b.t)));
    if (n && id[n - 1] >= '1' && id[n - 1] <= '8') {
        const String d(id[n - 1]);
        if (!strncmp(id, "signal", 6)) return TF(T_of_f_signal_n, d);
        if (!strncmp(id, "batteryStatus", 13)) return TF(T_of_f_battery_n, d);
    }
    return id;
}

// The free WeeWX columns (weewx_free.h, TODO 107): per row the column name (wxfn<n>), the value (of11_free<n>, orefs) and the rule
// (wxfr<n>: auto / mean / max / min / vector / sum). rows = the WeeWX table's references.
bool wxIsFixedColumn(const char* name);   // below, with the settings POST
void renderWeewxFreeRows(HtmlOut& html, const char (*rows)[VR_TEXT_MAX], const PhLive* live)
{
    std::unique_ptr<WxFreeTable> ft(new (std::nothrow) WxFreeTable());
    if (!ft) return;
    weewxFreeGet(*ft);
    const OfTable tab = ofFields(OFT_WEEWX);
    html += "<h4>"; html += T(T_of_free_title); html += "</h4><p class='dim note'>"; html += T(T_of_free_note); html += "</p>";
    html += "<table class='rft' id='wxfree'><tr><th></th><th>"; html += T(T_of_free_col); html += "</th><th>"; html += T(T_of_free_value);
    html += "</th><th>"; html += T(T_of_free_rule); html += "</th></tr>";
    static const TextId RULES[WFR_COUNT] = { T_of_rule_auto, T_of_rule_mean, T_of_rule_max, T_of_rule_min, T_of_rule_vector, T_of_rule_sum };
    // the column names of WeeWX's wview_extended schema as suggestions for the name field, without the fixed columns of the table above
    static const char* const WX_SCHEMA[] = { "altimeter", "appTemp", "cloudbase", "co", "co2", "consBatteryVoltage", "dewpoint", "ET",
        "extraHumid1", "extraHumid2", "extraHumid3", "extraHumid4", "extraHumid5", "extraHumid6", "extraHumid7", "extraHumid8",
        "extraTemp1", "extraTemp2", "extraTemp3", "extraTemp4", "extraTemp5", "extraTemp6", "extraTemp7", "extraTemp8",
        "forecast", "hail", "hailRate", "heatindex", "heatingTemp", "heatingVoltage", "humidex", "inDewpoint", "inHumidity", "inTemp",
        "leafTemp1", "leafTemp2", "leafWet1", "leafWet2", "lightning_distance", "lightning_disturber_count", "lightning_energy",
        "lightning_noise_count", "lightning_strike_count", "luminosity", "maxSolarRad", "nh3", "no2", "noise", "o3", "pb", "pm10_0",
        "pm1_0", "pm2_5", "radiation", "referenceVoltage", "snow", "snowDepth", "snowMoisture", "snowRate", "so2",
        "soilMoist1", "soilMoist2", "soilMoist3", "soilMoist4", "soilTemp1", "soilTemp2", "soilTemp3", "soilTemp4",
        "supplyVoltage", "windchill", "windGustDir", "windrun" };
    html += "<datalist id='wxcols'>";
    for (const char* c : WX_SCHEMA) if (!wxIsFixedColumn(c)) { html += "<option value='"; html += c; html += "'>"; }
    html += "</datalist>";
    for (int k = 0; k < WX_FREE_ROWS; k++) {
        const int field = WX_FIXED_FIELDS + k;
        const OfField& f = tab.f[field];
        const WxFreeRow& r = ft->r[k];
        char n[40], nn[12], nr[12];
        snprintf(n, sizeof n, "of%d_%s", (int)OFT_WEEWX, f.id);
        snprintf(nn, sizeof nn, "wxfn%d", k + 1);
        snprintf(nr, sizeof nr, "wxfr%d", k + 1);
        capture(n, String(rows[field]));
        capture(nn, String(r.name));
        capture(nr, String(WX_FREE_RULE_KEYS[r.rule < WFR_COUNT ? r.rule : 0]));
        // an unused row (no name, no value) is a free slot: hidden until "+ Add column" (posted all the same; without JS all rows show)
        html += (r.name[0] || rows[field][0]) ? "<tr>" : "<tr class='fr' data-g='wxfree'>";
        html += "<td class='num'>"; html += String(k + 1); html += "</td><td><input type='text' list='wxcols' name='"; html += nn; formAttr(html);
        html += "' maxlength='"; html += String((unsigned)(WX_FREE_NAME_LEN - 1)); html += "' pattern='[A-Za-z_][A-Za-z0-9_]*' size='14' value='";
        appendEscaped(html, r.name); html += "'></td><td>";
        valueSelect(html, n, rows[field], f.quantities, "&ndash;", true, f.def, nullptr);
        float v;
        if (live && r.name[0] && ofReadRef(OFT_WEEWX, field, rows[field], live, v)) {
            char b[24]; snprintf(b, sizeof b, "%.4g", (double)v); html += " <small class='dim'>"; html += TF(T_of_now, String(b)); html += "</small>";
        }
        html += "</td><td><select name='"; html += nr; formAttr(html); html += "'>";
        for (int q = 0; q < WFR_COUNT; q++) {
            html += "<option value='"; html += WX_FREE_RULE_KEYS[q]; html += "'"; if (q == r.rule) html += " selected"; html += ">"; html += T(RULES[q]); html += "</option>";
        }
        html += "</select></td></tr>";
    }
    html += "</table>";
    addButton(html, "wxfree", T_of_free_add);
}

void renderFieldMapping(HtmlOut& html, int target, const char* name, const PhLive* live)
{
    const OfTable tab = ofFields(target);
    html += "<details class='fmap'><summary>"; appendEscaped(html, name); html += " &middot; "; html += T(T_of_title); html += "</summary>";
    html += "<div class='dim note'>"; html += hintMore(T_of_note, T_of_note_more); html += "</div>";
    // WeeWX (GitHub #33): the list is long; a view switch, no form of its own (form='wxview' names none: not posted, not "edited"), form_ui.h wxUsedHidden
    if (target == OFT_WEEWX) { html += "<label><span>"; html += T(T_of_wx_used); html += "</span><input type='checkbox' class='wxused' form='wxview'></label>"; }
    std::unique_ptr<char[]> refs(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);
    if (!refs) { html += "</details>"; return; }
    char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(refs.get());
    orefsTargetRefs(target, rows, OF_FIELDS_MAX);
    char prefix[12];
    snprintf(prefix, sizeof prefix, "of%d_", target);
    bool statusNoted = false;
    for (int i = 0; i < tab.n && i < OF_FIELDS_MAX; i++) {
        const OfField& f = tab.f[i];
        if (f.flags & OFF_WX_FREE) break;   // the free WeeWX columns: their own table below
        char n[40];
        snprintf(n, sizeof n, "%s%s", prefix, f.id);
        if ((f.flags & OFF_STATUS) && !statusNoted) { html += "<p class='dim note'>"; html += T(T_of_status_note); html += "</p>"; statusNoted = true; }
        capture(n, String(rows[i]));
        String label = ofFieldLabel(f.id);
        if (strcmp(label.c_str(), f.wire)) { label += " <small class='dim'>"; label += f.wire; label += "</small>"; }   // WeeWX: label = column
        labelStart(html, label.c_str(), nullptr);
        if (f.flags & OFF_STATUS) {   // a state of a sensor: the ★ sensors as a whole (value_ref.h `@iid`), Auto = the sensor of the source field
            html += "<select name='"; html += n; formAttr(html); html += "' data-def='"; appendEscaped(html, f.def); html += "'>";
            html += "<option value=''"; if (!rows[i][0]) html += " selected"; html += ">&ndash;</option>";
            if (f.autoRule == OA_STATUS) { html += "<option value='auto'"; if (!strcmp(rows[i], "auto")) html += " selected"; html += ">"; html += T(T_of_auto_status); html += "</option>"; }
            starSensorOptions(html, strcmp(rows[i], "auto") ? rows[i] : "", "@");
            html += "</select>";
        } else {
            valueSelect(html, n, rows[i], f.quantities, "&ndash;", true, f.def, f.autoRule != OA_STATION && f.autoRule != OA_NONE ? T(T_of_auto) : nullptr);
        }
        float v;
        if (live && ofReadRef(target, i, ofStatusRef(target, i, rows), live, v)) { char b[24]; snprintf(b, sizeof b, "%.4g", (double)v); html += " <small class='dim'>"; html += TF(T_of_now, String(b)); html += "</small>"; }
        else if ((f.flags & OFF_SNOW) && !gCfg.extraSnowZeroMm && ofAutoRead(OA_SNOW, 0, "dist", v)) {
            // the LDS01 is there, but no snow height without the distance to the bare ground (field below the networks)
            html += " <small class='dim'>"; html += TF(T_of_snow_need_zero, String((long)lroundf(v))); html += "</small>";
        }
        html += "</label>";
    }
    if (target == OFT_WEEWX) renderWeewxFreeRows(html, rows, live);
    html += "<p><button type='button' class='btn' data-defmap='"; html += prefix; html += "'>"; html += T(T_set_map_default);
    html += "</button></p></details>";
}

// The line under a custom field: what its quantity looks like on air (payload_fields.h LW_QUANTITIES): "voltage - step 0.01 V - range +-327.67 V".
String lwWireLine(uint8_t q)
{
    if (q >= VQ_COUNT) return String();
    const LwQuantity& w = LW_QUANTITIES[q];
    double step = w.mul;
    for (int i = 0; i < w.exp10; i++) step /= 10.0;
    char s[24], r[32];
    snprintf(s, sizeof s, "%g", step);
    if (w.isSigned) snprintf(r, sizeof r, "&plusmn;%g", 32767.0 * step); else snprintf(r, sizeof r, "0&ndash;%g", 65535.0 * step);
    String unit = VP_QUANTITIES[q].unit;
    if (!unit.length()) unit = "";
    return TF(T_set_lw_wire, String(quantityName(q)), String(s), unit, String(r));
}

// Settings -> Outputs -> LoRaWAN: the fixed slots of the binary payload take another value of their quantity (or are switched off), up to 8 custom
// fields carry any value, and a calculator shows size, airtime and what is left out (include/lw_calc_ui.h). Posted as of10_<slot id> (orefs) and
// lww<n> (the 4-byte choice).
void renderLoraPayloadFields(HtmlOut& html)
{
    { DepScope dep("payfmt=0"); html += "<p class='dim note'>"; html += T(T_set_lw_lpp); html += "</p>"; }
    DepScope dep("payfmt=1");
    std::unique_ptr<char[]> buf(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);
    std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
    if (!buf) return;
    if (live) phLiveInit(*live, nullptr, false);
    char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(buf.get());
    orefsTargetRefs(OFT_LORAWAN, rows, OF_FIELDS_MAX);
    const OfTable tab = ofFields(OFT_LORAWAN);
    char prefix[12];
    snprintf(prefix, sizeof prefix, "of%d_", (int)OFT_LORAWAN);
    html += "<div id='lwbox'><details class='fmap'><summary>"; html += T(T_set_lw_title); html += "</summary>";
    html += "<p class='dim note'>"; html += T(T_set_lw_note); html += "</p>";
    html += "<table class='rft lwslots'><tr><th>"; html += T(T_set_lw_slot); html += "</th><th>"; html += T(T_set_lw_bytes); html += "</th><th>"; html += T(T_set_lw_value); html += "</th></tr>";
    int row = 0;
    for (int bit = 0; bit < BIN_FIELD_COUNT && row < LW_SLOT_ROWS; bit++) {
        if (!BIN_FIELDS[bit].remap) continue;
        const OfField& f = tab.f[row];
        char n[40];
        snprintf(n, sizeof n, "%s%s", prefix, f.id);
        capture(n, String(rows[row]));
        html += "<tr data-bit='"; html += String(bit); html += "'><td>"; html += f.wire; html += "</td><td class='num'>"; html += String((unsigned)binFieldSize(bit)); html += "</td><td>";
        valueSelect(html, n, rows[row], f.quantities, T(T_set_lw_off), true, f.def, TF(T_set_lw_standard, String(f.wire)).c_str(), "fixed");
        float v;
        if (live && strcmp(rows[row], "fixed") && rows[row][0] && ofReadRef(OFT_LORAWAN, row, rows[row], live.get(), v)) {
            char b[24]; snprintf(b, sizeof b, "%.4g", (double)v); html += " <small class='dim'>"; html += TF(T_of_now, String(b)); html += "</small>";
        }
        html += "</td></tr>";
        row++;
    }
    html += "</table><p><button type='button' class='btn' data-defmap='"; html += prefix; html += "'>"; html += T(T_set_map_default); html += "</button></p>";
    html += "<h4>"; html += T(T_set_lw_custom); html += "</h4><table class='rft' id='lwct'><tr><th></th><th>"; html += T(T_set_lw_value); html += "</th><th title='";
    appendEscaped(html, T(T_set_lw_width_hint)); html += "'>"; html += T(T_set_lw_width); html += "</th><th></th><th></th></tr>";
    for (int c = 0; c < LW_CUSTOM_ROWS; c++) {
        const OfField& f = tab.f[LW_SLOT_ROWS + c];
        const char* ref = rows[LW_SLOT_ROWS + c];
        char n[40], w[8];
        snprintf(n, sizeof n, "%s%s", prefix, f.id);
        snprintf(w, sizeof w, "lww%d", c + 1);
        capture(n, String(ref));
        capture(w, (gCfg.lwWide >> c) & 1 ? "1" : "0");
        const bool used = ref[0] != 0;
        html += used ? "<tr data-lwc='" : "<tr class='fr' data-g='lwc' data-lwc='"; html += String(c + 1); html += "'><td>"; html += f.wire; html += "</td><td>";
        valueSelect(html, n, ref, f.quantities, "&ndash;", true, f.def, nullptr);
        html += "</td><td><label><input type='checkbox' name='"; html += w; formAttr(html); html += "'"; if ((gCfg.lwWide >> c) & 1) html += " checked";
        html += "><input type='hidden' name='"; html += w; formAttr(html); html += "' value='0'> "; html += T(T_set_lw_wide); html += "</label></td><td class='dim'>";
        if (used) html += lwWireLine(alarmRefQuantity(ref));
        html += "</td><td><button type='button' class='sb' data-lwrm='1' title='"; html += T(T_set_lw_remove); html += "'>&#10005;</button></td></tr>";
    }
    html += "</table><p class='dim note'>"; html += T(T_set_lw_width_hint); html += "</p>";
    addButton(html, "lwc", T_set_lw_add);
    html += "<p class='dim note'>"; html += T(T_set_lw_tip); html += "</p></details>";
    // the calculator: the field table (size, drop group), the drop order, what goes out now, the region's data rates
    html += "<h4>"; html += T(T_set_lw_calc_title); html += "</h4><div id='lwcalc'></div>";
    html += "<script>var LWF=[";
    for (int i = 0; i < BIN_FIELD_COUNT; i++) { if (i) html += ','; html += "["; html += String((unsigned)binFieldSize(i)); html += ","; html += String(BIN_FIELDS[i].group == BIN_NO_GROUP ? -1 : (int)BIN_FIELDS[i].group); html += "]"; }
    html += "],LWG=[";
    for (int g = 0; g < BIN_GROUP_COUNT; g++) { if (g) html += ','; jsString(html, BIN_GROUPS[g].name); }
    html += "],LWNOW=[";
    const uint64_t now = lwPresentNow();
    bool first = true;
    for (int i = 0; i < BIN_FIELD_COUNT; i++) if ((now >> i) & 1) { if (!first) html += ','; first = false; html += String(i); }
    html += "],LWDR=[";
    LwRate rates[16];
    const int nr = lwRegionRates(gCfg.region, rates, 16);
    for (int i = 0; i < nr; i++) { if (i) html += ','; html += "["; html += String(rates[i].dr); html += ","; html += String(rates[i].sf); html += ","; html += String(rates[i].bwKhz); html += ","; html += String(rates[i].maxLen); html += "]"; }
    html += "],LWDC="; html += String((unsigned long)lwRegionDutyMsPerHour(gCfg.region));   // the region's duty cycle (ms an hour, 0 = none)
    html += ",LWCUR="; html += gLoraDiag.haveUplink ? String((int)gLoraDiag.dataRate) : String("-1");   // the DR of the last uplink, -1 = none yet
    html += ",LWT={b:"; jsString(html, T(T_set_lw_calc_bytes)); html += ",mx:"; jsString(html, T(T_set_lw_calc_max)); html += ",at:"; jsString(html, T(T_set_lw_calc_airtime));
    html += ",dc:"; jsString(html, T(T_set_lw_calc_duty)); html += ",tn:"; jsString(html, T(T_set_lw_calc_ttn)); html += ",dr:"; jsString(html, T(T_set_lw_calc_left_out));
    html += ",w:"; jsString(html, T(T_set_lw_calc_warn)); html += ",n:"; jsString(html, T(T_set_lw_calc_note));
    html += ",pd:"; jsString(html, T(T_set_lw_calc_per_day)); html += ",of:"; jsString(html, T(T_set_lw_calc_of)); html += ",cu:"; jsString(html, T(T_set_lw_calc_current));
    html += ",s1:"; jsString(html, T(T_set_lw_calc_sum)); html += ",fi:"; jsString(html, T(T_set_lw_calc_fits)); html += ",nf:"; jsString(html, T(T_set_lw_calc_nofit));
    html += ",nu:"; jsString(html, T(T_set_lw_calc_no_uplink)); html += ",nd:"; jsString(html, T(T_set_lw_calc_no_duty)); html += "};</script></div>";
}

// Further I2C sensors (i2c_extra.h): the ADS1115 inputs (name, unit, two
// points volts -> value) and the INA shunt. Expert option.
// Settings -> Sources -> Bus and board: the I2C chips found (chip, address, pins, the values and the sensor they go to) and a button to look again.
void renderBusChips(HtmlOut& html)
{
    int sda = -1, scl = -1;
    bool old = false;
    sensorsAirBus(sda, scl, old);
    const AirMask mask = boardAirMask();
    html += "<table class='rft'><tr><th>"; html += T(T_set_bus_chip); html += "</th><th>"; html += T(T_set_bus_addr); html += "</th><th>"; html += T(T_set_bus_pins);
    html += "</th><th>"; html += T(T_set_bus_values); html += "</th></tr>";
    int n = 0;
    for (int c = 0; c < AIR_CHIP_COUNT; c++) {
        uint8_t a;
        if (!sensorsAirChip((AirChip)c, a)) continue;
        n++;
        char ad[8]; snprintf(ad, sizeof(ad), "0x%02X", a);
        html += "<tr><td><b>"; html += airChipName((AirChip)c); html += "</b></td><td class='num'>"; html += ad; html += "</td><td class='num'>SDA "; html += String(sda);
        html += " / SCL "; html += String(scl); html += "</td><td>";
        LogicalSensor e;
        if (lsGetBySourceId(btTableId(btIndexOfChip(c)), e)) {
            char cid[BS_ID_MAX + 1];
            entryCustomId(e, cid);
            std::unique_ptr<VrdKeyList> kl(new (std::nothrow) VrdKeyList());
            const int nk = kl ? entryValueKeys(e, mask, *kl) : 0;
            html += "<b>"; appendEscaped(html, cid); html += "</b>";
            for (int k = 0; k < nk; k++) { html += k ? ", " : ": "; appendEscaped(html, kl->k[k]); }
        }
        html += "</td></tr>";
    }
    if (!n) { html += "<tr><td colspan='4' class='dim'>"; html += T(T_set_bus_none); html += "</td></tr>"; }
    html += "</table><p><button class='sb' name='i2crescan' value='1'>"; html += T(T_set_bus_rescan); html += "</button> <small class='dim'>"; html += T(T_set_bus_rescan_hint);
    html += "</small> <a href='/api/log?tab=i2c'>"; html += T(T_set_bus_test_link); html += "</a></p>";
}

void renderI2cSection(HtmlOut& html)
{
    // A setting of a chip shows normally while the chip is found, greyed with "not found" while it is not but was set, and not at all while it is
    // neither (nothing to set up for hardware that is not there).
    uint8_t a;
    const bool ina = sensorsAirChip(AIR_INA226, a) || sensorsAirChip(AIR_INA219, a), ads = sensorsAirChip(AIR_ADS1115, a);
    bool anyAin = false;
    for (int ch = 0; ch < ADS_CHANNELS; ch++) { AinDef d0; ainParse(gCfg.ain[ch], d0); anyAin |= d0.on(); }
    const bool shuntSet = gCfg.inaShuntMohm != 100;
    sectionStart(html, T(T_set_i2c), false, hintMore(T_set_i2c_note, T_set_i2c_note_more).c_str(), true, "i2c", true, ina || ads || anyAin);
    renderBusChips(html);
    if (ina || shuntSet) {
        html += ina ? "<div>" : "<div class='gone'>";
        fieldText(html, "inashunt", T(T_set_ina_shunt), String((int)gCfg.inaShuntMohm), 5, T(T_set_ina_shunt_hint), "number");
        if (!ina) { html += "<small class='dim'>"; html += T(T_set_bs_absent); html += "</small>"; }
        html += "</div>";
    }
    char n[8];
    if (ads || anyAin) {
        for (int ch = 0; ch < ADS_CHANNELS; ch++) {
            AinDef d;
            ainParse(gCfg.ain[ch], d);
            if (!ads && !d.on()) continue;   // not found: only what was set
            html += d.on() ? (ads ? "<details class='card' open><summary>" : "<details class='card gone' open><summary>") : "<details class='card fr' data-g='ain'><summary>";
            html += TF(T_set_ain_input, String(ch + 1)); html += " &middot; ";
            if (d.on()) { appendEscaped(html, d.name); html += " &middot; {ain"; html += (unsigned)(ch + 1); html += '}'; if (!ads) { html += " &middot; "; html += T(T_set_bs_absent); } }
            else html += T(T_se_free);
            html += "</summary>";
            String now;
            if (gI2c.ainOk[ch]) now = TF(T_set_ain_now, String(gI2c.ainV[ch], 3), String(gI2c.ain[ch], 2) + (d.unit[0] ? String(" ") + d.unit : String("")));
            snprintf(n, sizeof(n), "ain%dn", ch); fieldText(html, n, T(T_set_ain_name), String(d.name), AIN_NAME_LEN - 1, now.length() ? now.c_str() : T(T_set_ain_name_hint));
            snprintf(n, sizeof(n), "ain%du", ch); fieldText(html, n, T(T_set_ain_unit), String(d.unit), AIN_UNIT_LEN - 1);
            snprintf(n, sizeof(n), "ain%da", ch); fieldText(html, n, T(T_set_ain_v0), String(d.v0, 3), 10, nullptr, "number");
            snprintf(n, sizeof(n), "ain%dx", ch); fieldText(html, n, T(T_set_ain_x0), String(d.x0, 3), 10, nullptr, "number");
            snprintf(n, sizeof(n), "ain%db", ch); fieldText(html, n, T(T_set_ain_v1), String(d.v1, 3), 10, nullptr, "number");
            snprintf(n, sizeof(n), "ain%dy", ch); fieldText(html, n, T(T_set_ain_x1), String(d.x1, 3), 10, T(T_set_ain_points_hint), "number");
            html += "</details>";
        }
        if (ads) addButton(html, "ain", T_set_add_ain);
    }
    html += "</details></section>";
}

// "Available placeholders" (GET /api/placeholders): loaded when opened; a
// click inserts the placeholder into the last field (of those matching
// fieldRe, a JS regular expression on the name) that had the focus. The
// script is in renderSettings() - no code runs per keystroke.
void placeholderBox(HtmlOut& html, const char* ctx, const char* fieldRe)
{
    html += "<details class='phb' data-ctx='"; html += ctx; html += "' data-f='"; html += fieldRe;
    if (!strcmp(ctx, "alarm")) { html += "' data-ev='"; html += T(T_ph_event); }
    html += "'><summary>"; html += T(T_ph_title); html += "</summary><p class='dim'>"; html += T(T_ph_hint);
    html += "</p><div class='phl'></div></details>";
}

void renderAlarmsTab(HtmlOut& html)
{
    static const TextId srcText[AS_COUNT] = { T_al_src_off, T_al_src_value, T_al_src_status, T_al_src_frost, T_al_src_fog, T_al_src_sultry };
    static const TextId stText[AST_COUNT] = { T_al_rf_silent, T_al_rf_battery, T_al_rf_reception, T_al_rf_leak };
    static const char* const chName[AC_COUNT] = { "ntfy", "Pushover", "Telegram", "MQTT", "Webhook" };
    std::unique_ptr<AlarmRule[]> rules(new (std::nothrow) AlarmRule[ALARM_RULES]);
    std::unique_ptr<AlarmState[]> st(new (std::nothrow) AlarmState[ALARM_RULES]);
    if (!rules || !st) return;
    alarmsSnapshot(rules.get(), st.get());
    std::unique_ptr<AlarmChannels> chBuf(new (std::nothrow) AlarmChannels());
    if (!chBuf) return;
    alarmsLock();
    *chBuf = alarmsChannels();
    alarmsUnlock();
    const AlarmChannels& ch = *chBuf;

    sectionStart(html, T(T_al_rules), false, hintMore(T_al_rules_note, T_al_rules_note_more).c_str(), true, "rules");
    Option srcOpts[AS_COUNT];
    for (int k = 0; k < AS_COUNT; k++) srcOpts[k] = { k, T(srcText[k]) };
    Option stOpts[AST_COUNT];
    for (int k = 0; k < AST_COUNT; k++) stOpts[k] = { k, T(stText[k]) };
    const Option cmpOpts[] = { { 1, T(T_al_above) }, { 0, T(T_al_below) } };
    const Option prioOpts[] = { { 1, "1" }, { 2, "2" }, { 3, "3" }, { 4, "4" }, { 5, T(T_al_prio5) } };
    char n[16];
    // a rule slot: used ones in place; the free ones (all but one prototype) only come from a <template> (tpl: index FREE_SENTINEL, replaced
    // by the script with the next free index) - 11 free rules were most of this tab. While capturing (backup) every slot is rendered, nothing is sent.
    auto renderRule = [&](int i, const AlarmRule& r, const AlarmState& as, bool tpl) {
        const PhKind k = alarmKind(r);
        const char* unit = alarmUnit(r, gCfg);
        html += "<details class='al card'><summary>";
        if (tpl) html += "<span class='sn'>"; html += String(i + 1); if (tpl) html += "</span>"; html += " &middot; ";
        if (r.src == AS_OFF) { html += "<span class='dim'>"; html += T(T_al_free); html += "</span>"; }
        else {
            appendEscaped(html, r.name[0] ? r.name : T(srcText[r.src]));
            html += as.active ? " &middot; <b class='warnt'>&#9888; " : " &middot; <span class='dim'>";
            html += T(as.active ? T_al_state_active : (r.enabled ? T_al_state_ok : T_al_state_off));
            html += as.active ? "</b>" : "</span>";
        }
        html += "</summary>";
        auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "a%d_%s", i, x); return (const char*)n; };
        // dependent fields (DepScope): a free slot shows only "Monitor"; sensor fields only for
        // "Wireless sensor …"; thresholds not for yes/no values (warnings, leak, battery low)
        char dUsed[24], dRf[24], dNum[96];
        snprintf(dUsed, sizeof(dUsed), "a%d_src!=0", i);
        snprintf(dRf, sizeof(dRf), "a%d_src=%d", i, AS_STATUS);
        snprintf(dNum, sizeof(dNum), "a%d_src!=0|%d|%d|%d|%d,a%d_src=%d&a%d_ast!=%d|%d", i, AS_FROST, AS_FOG, AS_SULTRY, AS_STATUS,
                 i, AS_STATUS, i, AST_LEAK, AST_BATTERY_LOW);
        fieldCheck (html, nm("en"),   T(T_al_enabled), r.enabled);
        fieldSelect(html, nm("src"),  T(T_al_value), r.src, srcOpts, AS_COUNT);
        DepScope usedDep(dUsed);
        fieldText  (html, nm("name"), T(T_al_name), r.name, sizeof(r.name) - 1);
        {   // the ★ sensors (logical sensors by internal ID, lsensors.h - only those
            // can be watched), plus the rule's own if no longer in the table
            DepScope rfDep(dRf);
            capture(nm("rfsel"), String(r.statusIid));
            labelStart(html, T(T_al_sensor_id), nullptr);
            html += "<select name='"; html += nm("rfsel"); formAttr(html); html += "' class='alsel' data-rule='"; html += i; html += "'>";
            html += "<option value=''>&ndash;</option>";
            starSensorOptions(html, r.statusIid, "");
            html += "</select></label>";
        }
        {
            DepScope rfDep(dRf);
            fieldSelect(html, nm("ast"),  T(T_al_sensor_value), r.status, stOpts, AST_COUNT);
        }
        {   // any value: the station's rows and every sensor's values (grouped by sensor, with the current number)
            char dVal[24];
            snprintf(dVal, sizeof(dVal), "a%d_src=%d", i, AS_VALUE);
            DepScope valDep(dVal);
            const char* cur = r.src == AS_VALUE ? r.ref : "";
            capture(nm("vsel"), String(cur));
            labelStart(html, T(T_al_value), nullptr);
            valueSelect(html, nm("vsel"), cur, 0xFFFFFFFFu, "&ndash;", true);
            if (r.src == AS_VALUE && as.valid) { char b[24]; snprintf(b, sizeof b, "%.4g", (double)alarmToDisplay(k, as.value, gCfg)); html += " <small class='dim'>"; html += TF(T_of_now, String(b)); if (unit[0]) { html += ' '; html += unit; } html += "</small>"; }
            html += "</label>";
        }
        fieldSelect(html, nm("cmp"),  T(T_al_cmp), r.above, cmpOpts, 2);
        const String u = unit[0] ? String(" (") + unit + ")" : String();
        {
            DepScope numDep(dNum);
            fieldText  (html, nm("raise"), (String(T(T_al_raise)) + u).c_str(), String(alarmToDisplay(k, r.raise, gCfg), 2), 10, nullptr, "number");
            fieldText  (html, nm("clear"), (String(T(T_al_clear)) + u).c_str(), String(alarmToDisplay(k, r.clear, gCfg), 2), 10, T(T_al_clear_hint), "number");
        }
        fieldText  (html, nm("dur"),  T(T_al_dur), String(r.minDurationMin), 5, nullptr, "number");
        fieldText  (html, nm("rep"),  T(T_al_rep), String(r.repeatMin), 5, T(T_al_rep_hint), "number");
        fieldSelect(html, nm("prio"), T(T_al_prio), r.priority, prioOpts, 5);
        for (int c = 0; c < AC_COUNT; c++) {
            char cn[8];
            snprintf(cn, sizeof(cn), "ch%d", c);
            fieldCheck(html, nm(cn), (String(T(T_al_channel)) + ": " + chName[c]).c_str(), r.channels & (1 << c));
        }
        fieldCheck (html, nm("clr"),  T(T_al_allclear), r.allClear);
        fieldText  (html, nm("msg"),  T(T_al_msg), phShow(r.msg), sizeof(r.msg) - 1, T(T_al_msg_hint));
        fieldText  (html, nm("cmsg"), T(T_al_cmsg), phShow(r.clearMsg), sizeof(r.clearMsg) - 1);
        html += "</details>";
    };
    const bool capturing = !gCapture.isNull();
    String freeList;
    int firstFree = -1;
    for (int i = 0; i < ALARM_RULES; i++) {
        if (rules[i].src == AS_OFF && !capturing) { if (firstFree < 0) firstFree = i; else freeList += ','; freeList += i; continue; }
        renderRule(i, rules[i], st[i], false);
    }
    if (firstFree >= 0) {
        html += "<template class='frt' data-g='al' data-free='"; html += freeList; html += "'>";
        renderRule(FREE_SENTINEL, AlarmRule(), AlarmState(), true);
        html += "</template>";
    }
    addButton(html, "al", T_set_add_rule);
    {   // which states each known sensor reports (filters the "State" list; silent / battery: always)
        html += "<script>var ALCAP={";
        bool first = true;
        for (int k = 0; k < lsMineCount(); k++) {   // by internal ID (the select's values); received ★ sensors only
            RfBox xBox; RfSensorReading& x = *xBox;
            if (!rfRead(rfSensorIndexForSlot(k), x)) continue;
            html += first ? "'" : ",'"; first = false;
            html += starEntry(k).internalId; html += "':[";
            const uint8_t mask = alarmStatusMask(!rfNoRadio(x.proto), x.hasLeak);
            bool f2 = true;
            for (int k = 0; k < AST_COUNT; k++) if (alarmStatusAvailable((uint8_t)k, mask)) { if (!f2) html += ","; html += k; f2 = false; }
            html += "]";
        }
        html += "};(function(){var d=document;function cap(root){root.querySelectorAll('select.alsel').forEach(function(s){"
                "var f=d.querySelector('[name=\"a'+s.getAttribute('data-rule')+'_ast\"]');"
                "function upd(){var c=ALCAP[s.value];if(!f)return;for(var o of f.options)o.hidden=!!c&&c.indexOf(+o.value)<0;}"
                "s.addEventListener('change',upd);upd();});}"
                "(window.wnAdded=window.wnAdded||[]).push(cap);d.addEventListener('DOMContentLoaded',function(){cap(d);});})();</script>";
    }
    const Option tplOpts[] = { { -1, "&ndash;" }, { 0, T(T_al_src_frost) }, { 1, T(T_al_src_fog) }, { 2, T(T_al_src_sultry) },
                               { 3, T(T_al_tpl_storm) }, { 4, T(T_al_tpl_rain) }, { ALARM_TPL_THUNDER, T(T_al_tpl_thunder) } };
    static_assert(ALARM_TEMPLATES == 6, "one option per template");
    fieldSelect(html, "altpl", T(T_al_tpl), -1, tplOpts, sizeof tplOpts / sizeof tplOpts[0], T(T_al_tpl_hint));
    html += "</section>";

    sectionStart(html, T(T_al_channels), false, T(T_al_channels_note), true, "channels");
    auto testBtn = [&html](int c) {
        html += "<p><button class='sb' form='aform' formaction='/api/alarms/test' name='testch' value='"; html += c; html += "'>";
        html += T(T_al_test); html += "</button></p>";
    };
    // one collapsible block per channel, open when it is set up (the fields are posted open or closed)
    auto chStart = [&html](bool open, int c) {
        html += open ? "<details class='card' open><summary>" : "<details class='card'><summary>";
        html += chName[c]; html += "</summary>";
    };
    chStart(ch.ntfyTopic[0], AC_NTFY);
    fieldText  (html, "nturl",   T(T_al_ntfy_url), ch.ntfyUrl, sizeof(ch.ntfyUrl) - 1);
    fieldText  (html, "nttopic", T(T_al_ntfy_topic), ch.ntfyTopic, sizeof(ch.ntfyTopic) - 1);
    fieldSecret(html, "nttok",   T(T_al_ntfy_token), ch.ntfyToken[0], true, sizeof(ch.ntfyToken) - 1, "optional");
    fieldText  (html, "nttags",  T(T_al_ntfy_tags), ch.ntfyTags, sizeof(ch.ntfyTags) - 1);
    testBtn(AC_NTFY);
    html += "</details>";
    chStart(ch.poToken[0] || ch.poUser[0], AC_PUSHOVER);
    fieldSecret(html, "potok",   T(T_al_po_token), ch.poToken[0], true, sizeof(ch.poToken) - 1);
    fieldSecret(html, "pouser",  T(T_al_po_user), ch.poUser[0], true, sizeof(ch.poUser) - 1);
    fieldText  (html, "poretry", T(T_al_po_retry), String(ch.poRetrySec), 5, nullptr, "number");
    fieldText  (html, "poexp",   T(T_al_po_expire), String(ch.poExpireSec), 5, nullptr, "number");
    testBtn(AC_PUSHOVER);
    html += "</details>";
    chStart(ch.tgToken[0], AC_TELEGRAM);
    fieldSecret(html, "tgtok",   T(T_al_tg_token), ch.tgToken[0], true, sizeof(ch.tgToken) - 1);
    fieldText  (html, "tgchat",  T(T_al_tg_chat), ch.tgChat, sizeof(ch.tgChat) - 1);
    testBtn(AC_TELEGRAM);
    html += "</details>";
    chStart(ch.mqttEn, AC_MQTT);
    fieldCheck (html, "almqtt",  T(T_al_mqtt), ch.mqttEn, hintMore(T_al_mqtt_hint, T_al_mqtt_hint_more).c_str());
    testBtn(AC_MQTT);
    html += "</details>";
    const Option methods[] = { { 0, "GET" }, { 1, "POST" } };
    chStart(ch.whUrl[0], AC_WEBHOOK);
    fieldText  (html, "whurl",   T(T_al_wh_url), phShow(ch.whUrl), sizeof(ch.whUrl) - 1, T(T_al_wh_url_hint));
    fieldSelect(html, "whpost",  T(T_al_wh_method), ch.whPost, methods, 2);
    { DepScope dep("whpost=1"); fieldText(html, "whbody", T(T_al_wh_body), phShow(ch.whBody), sizeof(ch.whBody) - 1, T(T_al_wh_body_hint)); }
    testBtn(AC_WEBHOOK);
    html += "</details>";
    placeholderBox(html, "alarm", "^(a\\d+_c?msg|whurl|whbody)$");
    html += "</section>";
}

// Custom uploads (custom_upload.h), in the Outputs tab
void renderCustomUploads(HtmlOut& html)
{
    std::unique_ptr<CustomUpload[]> u(new (std::nothrow) CustomUpload[CUSTOM_UPLOADS]);
    if (!u) return;
    customUploadLock();
    for (int i = 0; i < CUSTOM_UPLOADS; i++) u[i] = customUploads()[i];
    customUploadUnlock();
    int nUrl = 0;
    for (int i = 0; i < CUSTOM_UPLOADS; i++) nUrl += u[i].url[0] != 0;
    sectionStart(html, T(T_cu_title), false, hintMore(T_cu_note, T_cu_note_more).c_str(), true, "uploads", true, false,
                 ovState(nUrl > 0, TF(T_set_ov_n_networks, String(nUrl))).c_str());
    placeholderBox(html, "upload", "^cu\\d(url|body)$");   // above the first upload
    const Option methods[] = { { CU_GET, "GET" }, { CU_POST, "POST" }, { CU_ECOWITT, T(T_cu_ecowitt) }, { CU_CMX, T(T_cu_cmx) } };
    char n[12];
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "cu%d%s", i, x); return (const char*)n; };
        html += u[i].url[0] ? "<div class='slot'>" : "<div class='slot fr' data-g='cu'>";
        fieldText  (html, nm("url"),  TF(T_cu_url, String(i + 1)).c_str(), phShow(u[i].url), sizeof(u[i].url) - 1, T(T_cu_url_hint));
        fieldSelect(html, nm("post"), T(T_al_wh_method), u[i].post, methods, 4,
                    i == 0 ? (String(T(T_cu_ecowitt_hint)) + "<br>" + T(T_cu_cmx_hint)).c_str() : nullptr);
        char dPost[16];
        snprintf(dPost, sizeof(dPost), "cu%dpost=1", i);
        { DepScope dep(dPost); fieldText(html, nm("body"), T(T_cu_body), phShow(u[i].body), sizeof(u[i].body) - 1, T(T_al_wh_body_hint)); }
        fieldText  (html, nm("int"),  T(T_cu_int), String(u[i].intervalSec), 4, "60&ndash;3600", "number");
        // the fields of the Ecowitt protocol and of the CumulusMX JSON upload (out_fields.h): each shown for its own method
        for (const uint8_t method : { CU_ECOWITT, CU_CMX }) {
            char dep[16];
            snprintf(dep, sizeof(dep), "cu%dpost=%d", i, method);
            DepScope scope(dep);
            if (u[i].post == method || !gCapture.isNull()) {
                std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
                if (live) phLiveInit(*live, nullptr, false);
                char title[40];
                snprintf(title, sizeof(title), "%s %d", method == CU_CMX ? T(T_cu_cmx) : T(T_cu_ecowitt), i + 1);
                renderFieldMapping(html, (method == CU_CMX ? OFT_CMX1 : OFT_ECOWITT1) + i, title, live.get());
            }
        }
        html += "</div>";
    }
    addButton(html, "cu", T_set_add_upload);
    html += "</details></section>";
}

String gRestoreReport;   // what a settings restore changed: shown once on the next settings page

// A copy of gCfg taken under the locks of the fields other tasks read and
// the web task writes (weather networks, location / time: wxUploadLock;
// Loxone host / prefix: loxoneLock). The pages are streamed from it, so no
// lock is held across socket sends (a slow client would stall the main
// loop, which takes the same locks). ~7 KB: heap / PSRAM, not the stack.
std::unique_ptr<Config> lockedConfigCopy()
{
    std::unique_ptr<Config> c(new (std::nothrow) Config());
    if (!c) return c;
    wxUploadLock();
    loxoneLock();
    *c = gCfg;
    loxoneUnlock();
    wxUploadUnlock();
    return c;
}

// ---- the overviews of the Sources and Outputs tabs (one row per source / output: name, state, jump link) ----
void renderSourcesOverview(HtmlOut& html)
{
    overviewStart(html);
    {   // radio: on / off, band, the sensors in the radio table
        int n = 0;
        rfForEach([&](int, const RfSensorReading&) { n++; });
        overviewRow(html, T(T_set_wireless_receiver),
                    ovState(gCfg.rfEn != 0, String(T(rfBandAu(gCfg.rfBand) ? T_set_rf_band_au : rfBandUs(gCfg.rfBand) ? T_set_rf_band_us : T_set_rf_band_eu)) + " &middot; " + TF(T_set_ov_n_sensors, String(n))),
                    "receiver");
    }
    {   // the table under the receiver: the radio, network and computed sensors it lists
        const RfTableCount c = rfTableCount();
        overviewRow(html, T(T_set_wireless_sensors), TF(T_set_ov_table, String(c.total()), String(c.radio), String(c.net), String(c.comp)), "rftable");
    }
    {   // network sensors: one summary row, then only the used slots
        bool used[NET_SLOTS];
        { NetGuard ng; for (int i = 0; i < NET_SLOTS; i++) used[i] = gCfg.net[i].type != NET_OFF; }
        const int n = ovUsedCount(used, NET_SLOTS);
        overviewRow(html, T(T_set_ov_net), n ? TF(T_set_ov_slots_used, String(n), String(NET_SLOTS)) : String(T(T_set_ov_none)), "netsensors");
        for (int i = 0; i < NET_SLOTS; i++) {
            if (!ovSubRow(used[i])) continue;
            NetSlotCfg c;
            { NetGuard ng; c = gCfg.net[i]; }
            LogicalSensor e;
            String name = lsGetBySourceId(netSensorId(i), e) ? String(e.customId) : String("net") + String(i + 1);
            static const char* const FMT[NET_FMT_COUNT] = { "JSON", "Plain", "UWN", "TTN", "ESPHome", "UWN-Link" };
            String d = c.type == NET_LINK ? "LoRa" : c.type == NET_MQTT ? "MQTT" : "REST";
            d += " &middot; "; d += FMT[c.format < NET_FMT_COUNT ? c.format : 0]; d += " &middot; ";
            const NetSlotStatus& st = gNetStatus[i];
            if (st.lastOkMs) d += agoText(st.lastOkMs); else d += T(T_set_ov_nothing_yet);
            overviewRow(html, (String("&nbsp;&nbsp;") + name).c_str(), d, "netsensors");
        }
    }
    {   // bus / board: I2C chips found, DS18B20 probes bound
        int chips = 0, probes = 0;
        uint8_t a;
        for (int c = 0; c < AIR_CHIP_COUNT; c++) if (sensorsAirChip((AirChip)c, a)) chips++;
        for (int p = 0; p < BS_PROBES; p++) probes += gCfg.probeRom[p] != 0;
        overviewRow(html, T(T_set_grp_bus), ovState(chips || probes, String("I&sup2;C ") + chips + " &middot; DS18B20 " + probes), "i2c");
    }
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) overviewRow(html, T(T_set_davis_diagnostics), ovState(true), "davis");
    overviewEnd(html);
}

// The DS18B20 slots (board_sensors.h): each probe keeps its number, bound to its ROM code; "forget" frees the number
// (fields bpr<n> = the ROM as posted back by a restore, bpf<n> = forget; names and IDs are in the sensor list).
void renderBoardProbes(HtmlOut& html)
{
    bool any = false;
    for (int p = 0; p < BS_PROBES; p++) any |= gCfg.probeRom[p] != 0;
    if (!any) return;   // no probe was ever bound: nothing to show (a probe takes a free slot when it is found)
    sectionStart(html, T(T_set_bs_probes), false, hintMore(T_set_bs_probes_note, T_set_bs_probes_note_more).c_str(), true, "ds18b20", true, any);
    html += "<table class='rft'><tr><th>#</th><th>ROM</th><th></th><th></th></tr>";
    for (int p = 0; p < BS_PROBES; p++) {
        char k[8], rom[24] = "";
        float t0;
        html += gCfg.probeRom[p] && oneWireMeasured() && !boardProbeTempC(p, t0) ? "<tr class='gone'><td>" : "<tr><td>";   // bound but not answering: greyed
        html += String(p + 1); html += "</td><td class='num'>";
        if (gCfg.probeRom[p]) {
            bsRomText(gCfg.probeRom[p], rom, sizeof(rom));
            html += rom;
            snprintf(k, sizeof(k), "bpr%d", p);
            capture(k, String(rom));
            html += "<input type='hidden' name='"; html += k; html += "' value='"; html += rom; html += "'>";
            float t;
            html += "</td><td>";
            if (boardProbeTempC(p, t)) { html += String(temperatureForOutput(t, gCfg), 1); html += "&deg;"; html += temperatureUnitLabel(gCfg); }
            else { html += probeEmptyHtml(p); }
            snprintf(k, sizeof(k), "bpf%d", p);
            html += "</td><td><label class='inl'><input type='checkbox' name='"; html += k; html += "' value='1'> "; html += T(T_set_bs_forget); html += "</label>";
        } else {
            html += "<span class='dim'>"; html += T(T_se_free); html += "</span></td><td></td><td>";
        }
        html += "</td></tr>";
    }
    html += "</table></details></section>";
}

// WeeWX output (weewx_out.h): archive records for the WeeWX driver; applied by the upload task within a second - no restart
void renderWeewxSection(HtmlOut& html)
{
    WeewxStatus ws;
    weewxStatus(ws);
    sectionStart(html, T(T_set_weewx), false, nullptr, true, "weewx", true, false,
                 ovState(gCfg.weewxEn, ws.on ? TF(T_st_weewx_records, String(ws.records)) : String()).c_str());
    fieldCheck(html, "weewxen", T(T_set_weewx_en), gCfg.weewxEn, T(T_set_weewx_en_hint));
    DepScope dep("weewxen=1");
    const Option ints[] = { { 1, "1" }, { 5, "5" }, { 10, "10" }, { 15, "15" } };
    fieldSelect(html, "weewxint", T(T_set_weewx_int), gCfg.weewxIntervalMin, ints, 4);
    fieldText(html, "weewxdays", T(T_set_weewx_days), String(gCfg.weewxDays), 1, "1&ndash;7", "number");
    fieldCheck(html, "weewxpers", T(T_set_weewx_persist), gCfg.weewxPersist, T(T_set_weewx_persist_hint));
    { DepScope dep2("weewxen=1&weewxpers=1");
      fieldText(html, "weewxfdays", T(T_set_weewx_fdays), String(gCfg.weewxFlashDays), 2, "1&ndash;14", "number"); }
    {   // what the saved interval / fields / depths need, and what fits (weewx_cfg.h wxPlan)
        std::unique_ptr<char[]> refs(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);
        if (refs) {
            char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(refs.get());
            orefsTargetRefs(OFT_WEEWX, rows, OF_FIELDS_MAX);
            WxSlotSpec spec[WX_SLOTS];
            WxMask mask;
            std::unique_ptr<WxFreeTable> ft(new (std::nothrow) WxFreeTable());
            if (ft) weewxFreeGet(*ft);
            wxBuildSpec(rows, spec, mask, ft.get(), nullptr);
            const WxPlan p = wxPlan(gCfg.weewxIntervalMin, gCfg.weewxDays, gCfg.weewxFlashDays, mask, weewxFlashBudget());
            html += "<p class='dim note'>";
            html += TF(T_set_weewx_need_ram, String((unsigned)((p.ringBytes + 1023) / 1024)), String((unsigned)p.ramDays),
                       String((unsigned)(WX_RING_BYTES / 1024)));
            if (gCfg.weewxPersist)
                html += " " + TF(T_set_weewx_need_flash, String((unsigned)(p.flashBytes / 1024)), String((unsigned)p.flashDays),
                                 String((unsigned)(weewxFlashBudget() / 1024)));
            if (p.ramDays < p.ramDaysSet || (gCfg.weewxPersist && p.flashDays < p.flashDaysSet))
                html += " <b>" + TF(T_set_weewx_cut, String((unsigned)p.ramDays), String((unsigned)p.flashDays)) + "</b>";
            html += "</p>";
        }
    }
    std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
    if (live) phLiveInit(*live, nullptr, false);
    renderFieldMapping(html, OFT_WEEWX, "WeeWX", live.get());
    html += "</details></section>";
}

// ---- The fields the wizard (/setup) and the settings pages both show: one render function per section (F10). The field names are the
// POST parameters of handleSettingsPost; what differs between the two places (hints, "is a password set") comes as a parameter. ----

// Language (uilang)
void renderLanguageField(HtmlOut& html, const char* hint)
{
    const Option langs[] = { { 0, T(T_set_lang_auto) }, { 1, "English" }, { 2, "Deutsch" }, { 3, "Fran&ccedil;ais" }, { UI_LANG_NL, "Nederlands" } };
    fieldSelect(html, "uilang", T(T_set_language), gCfg.uiLang, langs, sizeof(langs) / sizeof(langs[0]), hint);
}

// Admin password (webadminpw): write-only; isSet only decides the placeholder
void renderAdminPasswordField(HtmlOut& html, bool isSet)
{
    fieldSecret(html, "webadminpw", T(T_set_admin_password), isSet, false, sizeof(gCfg.webAdminPass) - 1, T(T_set_user_name_admin));
}

// Wi-Fi network to join (wifissid, wifipass); the caller's DepScope applies
void renderWifiJoinFields(HtmlOut& html, const char* ssidHint, bool passIsSet)
{
    fieldText  (html, "wifissid", T(T_set_wifi_network_ssid), WiFi.SSID(), 32, ssidHint);
    fieldSecret(html, "wifipass", T(T_set_wifi_password), passIsSet, true, 63, T(T_set_leave_empty_to_keep_the));
}

// The Wi-Fi networks in reach as a list to tap (GET /api/wifi/scan; a datalist shows on phones only while typing): a tap fills
// in wifissid and moves to wifipass. In the wizard (its wnet select: "join a network") it starts by itself; on the settings
// page only on the button (a scan takes the access point off its channel for a moment).
void renderWifiScanList(HtmlOut& html, bool wizard)
{
    const char* dep = wizard ? " data-dep='wnet=0'" : "";
    html += "<div id='wnl' class='wnl'"; html += dep; html += "></div><p"; html += dep;
    html += "><button type='button' class='sb sec' id='wscan'>"; html += T(T_wz_net_scan); html += "</button> <span id='wscs' class='dim'></span></p>";
    html += "<style>.wnl button{display:flex;width:100%;justify-content:space-between;margin:0.2rem 0;padding:0.45rem 0.6rem;"
            "background:none;color:inherit;border:1px solid var(--line,#555);border-radius:6px;text-align:left}.wnl button.on{border-color:var(--accent)}</style>"
            "<script>document.addEventListener('DOMContentLoaded',function(){var f=document.querySelector('[name=wifissid]'),p=document.querySelector('[name=wifipass]'),b=document.getElementById('wscan'),"
            "st=document.getElementById('wscs'),dl=document.getElementById('wnl');if(!f||!b)return;"
            "function bars(r){return r>-55?'\u25cf\u25cf\u25cf\u25cf':r>-65?'\u25cf\u25cf\u25cf\u25cb':r>-75?'\u25cf\u25cf\u25cb\u25cb':'\u25cf\u25cb\u25cb\u25cb'}"
            "function ask(n){fetch('/api/wifi/scan'+(n?'':'?fresh=1')).then(function(r){return r.json()}).then(function(j){"
            "if(j.scanning){st.textContent=";
    jsString(html, T(T_wz_net_scanning));
    html += ";if(n<15)setTimeout(function(){ask(n+1)},1500);return;}"
            "dl.textContent='';st.textContent='';j.forEach(function(w){var e=document.createElement('button');e.type='button';"
            "var a=document.createElement('span');a.textContent=w.ssid;var c=document.createElement('span');"
            "c.textContent=(w.open?'':'\U0001F512 ')+bars(w.rssi);e.appendChild(a);e.appendChild(c);if(w.ssid==f.value)e.className='on';"
            "e.onclick=function(){f.value=w.ssid;[].forEach.call(dl.children,function(x){x.className=''});e.className='on';if(p&&!w.open)p.focus();};"
            "dl.appendChild(e)});}).catch(function(){st.textContent='?'})}"
            "b.onclick=function(){ask(0)};var m=document.querySelector('[name=wnet]');if(m&&m.value=='0')ask(0);"
            "if(m)m.addEventListener('change',function(){if(m.value=='0'&&!dl.children.length)ask(0)});});</script>";
}

// The node's own access point: name and password (apssid, appass); the caller's DepScope applies
void renderApNameFields(HtmlOut& html, const char* ssidHint, const char* passHint)
{
    fieldText(html, "apssid", T(T_set_ap_ssid), gCfg.apSsid, sizeof(gCfg.apSsid) - 1, ssidHint);
    fieldText(html, "appass", T(T_set_ap_pass), gCfg.apPass, sizeof(gCfg.apPass) - 1, passHint);
}

// Device name (devname)
void renderDeviceNameField(HtmlOut& html, const char* hint)
{
    fieldText(html, "devname", T(T_set_device_name), gCfg.deviceName, sizeof(gCfg.deviceName) - 1, hint);
}

// Altitude, latitude, longitude (altitude, lat, lon)
void renderLocationFields(HtmlOut& html, const Config& locked, const char* altitudeHint)
{
    fieldText(html, "altitude", T(T_set_altitude_above_sea_level_m), altitudeKnown(gCfg.altitudeM) ? String(gCfg.altitudeM) : String(), 5, altitudeHint, "number");
    fieldText(html, "lat", T(T_set_latitude), locked.latitude, sizeof(locked.latitude) - 1, T(T_set_decimal_degrees_e_g_47));
    fieldText(html, "lon", T(T_set_longitude), locked.longitude, sizeof(locked.longitude) - 1, T(T_set_decimal_degrees_e_g_11));
}

// Time zone (tz)
void renderTimeZoneField(HtmlOut& html, const Config& locked)
{
    fieldTimeZone(html, "tz", locked.timeZone, sizeof(locked.timeZone) - 1, T(T_set_central_europe_cet_1cest_m3));
}

// Unit system, wind unit and cloud base unit (unitsys, windunit, cbunit)
void renderUnitFields(HtmlOut& html)
{
    const Option unitSystems[] = { { 0, T(T_opt_metric_c_mm_hpa) }, { 1, T(T_opt_imperial_f_in_inhg_mph) } };
    const Option windUnits[]   = { { 1, "m/s" }, { 0, "km/h" }, { 2, "mph" } };
    fieldSelect(html, "unitsys",  T(T_set_unit_system), gCfg.unitSystem, unitSystems, 2);
    fieldSelect(html, "windunit", T(T_set_wind_speed_unit_metric_only), gCfg.windUnitMs, windUnits, 3);
    const Option cloudUnits[]  = { { 0, "m" }, { 1, "ft" } };
    fieldSelect(html, "cbunit",   T(T_set_cloud_base_unit_metric_only), gCfg.cloudBaseFt, cloudUnits, 2);
}

void renderSettings(const String& message, bool isError, int httpCode)
{
    std::unique_ptr<Config> lockedBuf = lockedConfigCopy();
    if (!lockedBuf) { server.send(503, "text/plain", "low memory"); return; }
    const Config& locked = *lockedBuf;
    const Option windSamples[] = { { 1, "1 s" }, { 3, T(T_opt_3_s_less_wake_ups) } };
    const Option windAggs[]   = { { WIND_AGG_INTERVAL, T(T_opt_interval_since_the_last_send) },
                                         { WIND_AGG_10MIN, T(T_opt_10_min_wmo_ready_to) } };
    const Option cpuFreqs[]   = { { 80, T(T_opt_80_mhz_low_power) }, { 240, "240 MHz" } };
    const Option dirTypes[]   = { { 0, T(T_opt_potentiometer_davis) }, { 1, T(T_opt_calibrated_table_reed_resistor_vane) } };
    const Option payFmts[]    = { { 1, T(T_opt_compact_binary_fport_3_recommended) }, { 0, T(T_opt_cayennelpp_fport_1_about_twice) } };
    const Option tlsModes[]   = { { MQTT_TLS_NONE, T(T_opt_plain_no_tls) }, { MQTT_TLS_INSECURE, T(T_opt_tls_trust_any_certificate) },
                                         { MQTT_TLS_VERIFY, T(T_opt_tls_verify_against_ca_below) } };
    const Option heatModes[]  = { { 0, T(T_opt_off) }, { 1, T(T_opt_on) }, { 2, T(T_opt_auto_below_the_threshold) } };
    const Option fanModes[]   = { { 0, T(T_opt_off) }, { 1, T(T_opt_on) }, { 2, T(T_opt_auto_above_the_threshold) } };
    const Option wind2Modes[] = { { 0, T(T_opt_off_aux_inputs_free) }, { 1, T(T_opt_speed_anemometer_at_aux_pulse) },
                                         { 2, T(T_opt_speed_direction_vane_at_aux) } };
    #define OPTS(a) a, sizeof(a) / sizeof(a[0])

    // One contiguous ~26 KB block. If the heap can't provide it (or a later
    // grow fails), String silently drops the appends - answer 503 instead of
    // serving a truncated form that would save half the settings.
    HtmlOut html(server, httpCode);
    pageStart(html, T(T_c_settings), "/api/settings");
    html += "<p class='sub'>"; html += T(T_set_intro); html += "</p>";
    if (message.length()) {
        html += "<div class='banner "; html += isError ? "badb" : "okb"; html += "'>"; html += message; html += "</div>";
    }
    if (gRestoreReport.length() && gCapture.isNull()) {   // once, after a restore (handleSettingsRestore)
        html += "<div class='banner okb'>"; html += gRestoreReport; html += "</div>";
        gRestoreReport = "";
    }
    wifiChangeBanner(html);
    // One page per tab (settings_pages.h): only the page asked for is rendered, and its form posts only its fields (POST /api/settings
    // changes only the fields it gets); a backup (captureSettings) renders every page. The tab row: Values, Sensors and Calculations
    // are one entry, "Values", with a second row of their own.
    const bool allPages = !gCapture.isNull();
    const SettingsPage page = spOfArg(server.arg("tab").c_str());
    auto on = [&](SettingsPage p) { return allPages || p == page; };
    static const TextId PAGE_LABEL[SP_COUNT] = { T_set_tab_basics, T_set_tab_reception, T_set_tab_station, T_set_tab_sensors, T_set_tab_calc,
                                                 T_set_tab_values, T_set_tab_outputs, T_set_tab_alarms, T_set_tab_display, T_set_tab_system };
    auto tabLink = [&](SettingsPage p, TextId label, bool current) {
        html += "<a href='/api/settings?tab="; html += SP_IDS[p]; html += current ? "' class='on'>" : "'>"; html += T(label); html += "</a>";
    };
    html += "<div class='tabs'>";
    for (SettingsPage p : SP_ORDER)   // the user's path (settings_pages.h); Values stands for its group
        tabLink(p, PAGE_LABEL[p], p == SP_VALUES ? spInGroup(page) : p == page);
    html += "</div>";
    if (spInGroup(page)) {
        html += "<div class='tabs sub'>";
        for (SettingsPage p : SP_GROUP) tabLink(p, PAGE_LABEL[p], p == page);
        html += "</div>";
    }
    if (page != SP_ALARMS || allPages) {   // the Alarms page has its own form (below)
        html += "<form method='POST' action='/api/settings?tab="; html += SP_IDS[page]; html += "' id='sform'><input type='hidden' name='form' value='1'>"
                // the default button (Enter in a text field): Save, not the first arrow of the sensor table
                "<button type='submit' tabindex='-1' aria-hidden='true' style='position:absolute;left:-9999px'>";
        html += T(T_set_save); html += "</button>";
    }
    renderValsData(html);   // the values for the selects and the value list (every page: alarm rules, outputs, station, dashboard)
    html += "<script src='/api/settings/ui.js?v=" FIRMWARE_VERSION "."; html += (unsigned)settingsUiJsLen(); html += "'></script>";   // the static scripts of the settings, cached

    // ======== Basics ========
    if (on(SP_BASICS)) {
        html += "<div class='tab' id='basics'>";
        sectionStart(html, T(T_set_language), false);
        renderLanguageField(html, T(T_set_language_hint));
        html += "</section>";

        sectionStart(html, T(T_set_device), true);
        renderDeviceNameField(html, T(T_set_wi_fi_mdns_hostname_sanitised));
        html += "</section>";

        sectionStart(html, T(T_set_location), false, hintMore(T_set_altitude_for_the_sea_level, T_set_altitude_for_the_sea_level_more).c_str());
        renderLocationFields(html, locked, T(T_set_0_4000_for_sea_level));
        {
            double la, lo;
            if (!astroLocation(la, lo)) fieldReadonly(html, T(T_set_astro), T(T_set_astro_needs_loc));
        }
        if (gnssActive()) {
            GnssStatus g;
            gnssStatus(g);
            String now;
            if (g.fix && g.posOk) {
                char b[96];
                snprintf(b, sizeof(b), "%.5f, %.5f", g.lat, g.lon);
                now = b;
                if (g.altOk) { snprintf(b, sizeof(b), " &middot; %.0f m", g.altM); now += b; }
                snprintf(b, sizeof(b), " &middot; %u sat &middot; HDOP %.1f", (unsigned)g.sats, g.hdop);
                now += b;
            } else now = T(T_set_gnss_no_fix);
            fieldReadonly(html, T(T_set_gnss_live), now, locked.gnssLoc ? T(T_set_gnss_loc_note) : nullptr);
        }
        html += "</section>";
        sectionStart(html, T(T_set_time), false);
        renderTimeZoneField(html, locked);
        fieldText(html, "ntp", T(T_set_ntp_server), locked.ntpServer, sizeof(locked.ntpServer) - 1);
        html += "</section>";

        if (!boardPcbFull()) {   // GNSS connector: not on the V4 Full (heltec_board.h)
            sectionStart(html, T(T_set_gnss), true, hintMore(T_set_gnss_note, T_set_gnss_note_more).c_str(), true, "gnss");
            fieldCheck(html, "gnssen", T(T_set_gnss_en), gCfg.gnssEn);
            {
                DepScope dep("gnssen=1");
                const Option bauds[] = { { 0, T(T_set_gnss_baud_auto) }, { 9600, "9600" }, { 38400, "38400" }, { 115200, "115200" } };
                fieldSelect(html, "gnssbaud", T(T_set_gnss_baud), gCfg.gnssBaud, OPTS(bauds));
                fieldCheck(html, "gnsstime", T(T_set_gnss_time), gCfg.gnssTime, T(T_set_gnss_time_hint));
                fieldCheck(html, "gnssloc",  T(T_set_gnss_loc),  gCfg.gnssLoc != 0, hintMore(T_set_gnss_loc_hint, T_set_gnss_loc_hint_more).c_str());
            }
            html += "</section>";
        }


        // the device-wide default; a single value can have its own unit (Values tab: unit per value)
        sectionStart(html, T(T_set_units_default), false, (String(T(T_set_device_wide_also_affects_mqtt)) + " " + T(T_set_units_default_hint)).c_str());
        renderUnitFields(html);
        html += "</section>";
        // (the admin password: System -> Web & access)

        html += "</div>";
    }

    // ======== Sources (what the node reads: acquisition only) ========
    if (on(SP_SOURCES)) {
        html += "<div class='tab' id='reception'>";
        renderSourcesOverview(html);
        sectionStart(html, T(T_set_wireless_receiver), false, nullptr, true, "receiver", true, gCfg.rfEn != 0);
        {
            const Option bands[] = { { RF_BAND_EU868, T(T_set_rf_band_eu) }, { RF_BAND_US915, T(T_set_rf_band_us) }, { RF_BAND_AU921, T(T_set_rf_band_au) } };
            fieldSelect(html, "rfband", T(T_set_rf_band), gCfg.rfBand, bands, 3, hintMore(T_set_rf_band_hint, T_set_rf_band_hint_more).c_str());
        }
        fieldCheck (html, "rfen",      T(T_set_wireless_sensors_868_mhz), gCfg.rfEn,
                    hintMore(T_set_bresser_tfa_lacrosse_it_or, T_set_bresser_tfa_lacrosse_it_or_more).c_str());
        {
            // the last entry shows a bit mask set by downlink / MQTT that has no own
            // entry, so saving the form keeps it
            static char customText[48];
            static Option rfProtos[RF_TYPE_COUNT + 1];
            // every type of every band; the script below shows only those of the region chosen in the form
            // (a changed region needs one save, not two), the server keeps the type inside the band (rf_band.h)
            size_t count = 0;
            for (size_t i = 0; i < RF_TYPE_COUNT; i++) rfProtos[count++] = { RF_TYPES[i].value, T(RF_TYPES[i].text) };
            int cur = gCfg.rfProto;
            bool listed = false;
            for (size_t i = 0; i < count; i++) listed |= rfProtos[i].value == cur;
            if (!listed && rfProtoValid(cur)) {
                strlcpy(customText, TF(T_set_other_combination, String(cur)).c_str(), sizeof(customText));
                rfProtos[count] = { cur, customText };
                count++;
            } else if (!listed) {
                cur = RF_PROTO_AUTO;
            }
            fieldSelect(html, "rfproto", T(T_set_wireless_sensor_type), cur, rfProtos, count,
                        (rfBandUs(gCfg.rfBand) ? hintMore(T_set_auto_us_hint, T_set_auto_us_hint_more)
                                                     : hintMore(T_set_auto_listens_to_bresser_it, T_set_auto_listens_to_bresser_it_more)).c_str());
            // per type the bands that offer it (bit = band), and the band's fallback (rfBandProto)
            html += "<script>(function(){var A={";
            for (size_t i = 0; i < count; i++) {
                int m = 0;
                for (int b = 0; b < RF_BAND_COUNT; b++) if (rfBandProtoAllowed(b, rfProtos[i].value)) m |= 1 << b;
                if (i) html += ',';
                html += '"'; html += rfProtos[i].value; html += "\":"; html += m;
            }
            html += "},F=[";
            for (int b = 0; b < RF_BAND_COUNT; b++) { if (b) html += ','; html += rfBandProto(b, RF_PROTO_AUTO); }
            html += "],d=document,b=d.querySelector('select[name=rfband]'),p=d.querySelector('select[name=rfproto]');if(!b||!p)return;"
                    "function f(){var n=+b.value,m=1<<n,ok=false;for(var i=0;i<p.options.length;i++){var o=p.options[i],a=(A[o.value]&m)!=0;"
                    "o.hidden=!a;o.disabled=!a;if(a&&o.selected)ok=true;}if(!ok)p.value=String(F[n]);}"
                    "b.addEventListener('change',f);f();})();</script>";
        }
        fieldCheck (html, "rfonly", T(T_set_only_my_sensors), gCfg.rfOnlyMine,
                    hintMore(T_set_on_only_the_sensors_marked, T_set_on_only_the_sensors_marked_more).c_str());
        fieldCheck (html, "rfboost", T(T_set_rf_rx_boost), gCfg.rfRxBoost,
                    hintMore(T_set_rf_rx_boost_hint, T_set_rf_rx_boost_more).c_str());
        html += "</details></section>";
        // the received radio sensors (intake: state, radio ID, signal, minimum signal), right under the receiver
        addRfSensorTable(html);
        // Live table: every 5 s new sensors are appended and the signal / values
        // of the listed ones refreshed (GET /api/settings/rfsensors). Cells with
        // a field are never replaced, so a name being typed or a changed state
        // stays as it is; sensors that went silent stay until the page is reloaded.
        // Only while the Sources tab is shown and no firmware upload runs (no
        // extra requests while the node writes flash).
        html += "<script>(function(){var T=document.querySelector('#rftable table.rft');if(!T||!window.fetch||!window.DOMParser)return;"
                "function k(tr){var i=tr.querySelector('select[name^=\"rfst_\"]');return i?i.name:null;}"
                "function upd(){if(document.hidden||!T.offsetParent||window.wnBusy)return;fetch('/api/settings/rfsensors',{cache:'no-store'})"
                ".then(function(r){return r.ok?r.text():null;}).then(function(h){if(!h)return;"
                "var N=new DOMParser().parseFromString(h,'text/html').querySelector('table.rft');if(!N)return;"
                "var o={};Array.prototype.forEach.call(T.rows,function(tr){var x=k(tr);if(x)o[x]=tr;});"
                "Array.prototype.forEach.call(N.rows,function(tr){var x=k(tr);if(!x)return;var e=o[x];"
                "if(!e){(T.tBodies[0]||T).appendChild(document.importNode(tr,true));var n=document.getElementById('rfnone');if(n)n.remove();return;}"
                "for(var c=0;c<tr.cells.length&&c<e.cells.length;c++)if(!e.cells[c].querySelector('input,select,button'))e.cells[c].innerHTML=tr.cells[c].innerHTML;"
                "});}).catch(function(){});}"
                "setInterval(upd,5000);})();</script>";
        renderNetworkSensors(html);
        html += "<h3>"; html += T(T_set_grp_bus); html += "</h3>";
        renderI2cSection(html);
        // The board's inputs (V4 Full and V4 Light): the Davis anemometer / vane and rain gauge with their constants and the vane
        // calibration, then the V4 Full's I/O block. Without a PCB (wireless build) none of it is offered; the stored values stay untouched.
        if (boardPcbAllowed()) {
            String note = T(T_set_defaults_match_the_davis_6410);
            if (ioFull()) { note += "<br>"; note += hintMore(T_set_heater_max_3_a_and, T_set_heater_max_3_a_and_more); }
            sectionStart(html, T(ioFull() ? T_set_inputs_outputs_v4_full : T_set_inputs_outputs_v4_light), false, note.c_str(), true, "io", true,
                         gCfg.windEn || gCfg.rainEn || gCfg.auxAinEn || gCfg.auxPulseEn || gCfg.heaterMode || gCfg.fanMode || gCfg.tachoEn || gCfg.veDirectEn || gCfg.uvEn);
            fieldCheck (html, "winden",     T(T_set_wind_sensor_board), gCfg.windEn, T(T_set_davis_anemometer_vane_on_the));
            {
                DepScope dep("winden=1");
                fieldSelect(html, "samplesec",  T(T_set_wind_sample_interval), windSampleSecNormalized(gCfg.sampleSec), OPTS(windSamples),
                            T(T_set_gust_highest_3_s_mean));
                fieldText  (html, "windmspp",   T(T_set_wind_speed_per_pulse_s), String(gCfg.windMsPerPps, 5), 10, fineCorrHint(T(T_set_davis_1_00584)).c_str(), "number");
                fieldText  (html, "windoff",    T(T_set_wind_direction_offset), String(gCfg.windDirOffsetDeg), 4, T(T_set_180_to_180_added_to), "number");
                fieldSelect(html, "winddirtyp", T(T_set_wind_direction_sensor), gCfg.windDirSensorType, OPTS(dirTypes));
                // the guided calibration wizard (portal_pages.h): only with a vane input
                String v = gCfg.windDirCalCount ? TF(T_cal_n_positions, String(gCfg.windDirCalCount)) : String(T(T_set_not_calibrated));
                v = "<span class='dim'>" + v + "</span> <a class='btn' href='/calibrate'>" + T(T_set_cal_wizard_open) + "</a>";
                fieldReadonly(html, T(T_set_calibration_table), v, hintMore(T_set_cal_wizard_hint, T_set_cal_wizard_hint_more).c_str());
            }
            fieldCheck (html, "rainen",     T(T_set_rain_sensor_board), gCfg.rainEn, T(T_set_davis_rain_gauge_on_the));
            {
                DepScope dep("rainen=1");
                fieldText  (html, "rainmmtip",  T(T_set_rain_per_tip_mm), String(gCfg.rainMmPerTip, 4), 10, fineCorrHint(T(T_set_davis_0_2)).c_str(), "number");
            }
        }
        if (ioFull()) {   // inside the section above
            fieldCheck (html, "auxainen",    T(T_set_aux_analog_input_gpio4), gCfg.auxAinEn);
            fieldText  (html, "auxainscale", T(T_set_aux_analog_scale), String(gCfg.auxAinScale, 3), 8,
                        hintMore(T_set_v_at_terminal_per_v, T_set_v_at_terminal_per_v_more).c_str(), "number");
            fieldCheck (html, "auxpulseen",  T(T_set_aux_pulse_counter_gpio48), gCfg.auxPulseEn);
            fieldSelect(html, "wind2",       T(T_set_2nd_wind_sensor_aux), gCfg.wind2Mode, OPTS(wind2Modes),
                        hintMore(T_set_uses_the_aux_pulse_and, T_set_uses_the_aux_pulse_and_more).c_str());
            fieldText  (html, "wind2off",    T(T_set_2nd_wind_vane_offset), String(gCfg.wind2DirOffsetDeg), 4, T(T_set_180_to_180), "number");
            fieldSelect(html, "heatmode",    T(T_set_heater_j12), gCfg.heaterMode, OPTS(heatModes));
            fieldText  (html, "heatduty",    T(T_set_heater_power), String(gCfg.heaterDutyPct), 3, T(T_set_1_100_10_s_heating), "number");
            fieldText  (html, "heatbelow",   T(T_set_heater_auto_on_below_c), String(gCfg.heaterOnBelowDc / 10.0f, 1), 6, T(T_set_off_again_1_k_above), "number");
            fieldText  (html, "heatminduty", T(T_set_heater_power_at), String(gCfg.heaterMinDutyPct), 3, T(T_set_rises_linearly_towards_the_full), "number");
            fieldText  (html, "heatfull",    T(T_set_heater_auto_full_power_at), String(gCfg.heaterFullBelowDc / 10.0f, 1), 6, T(T_set_and_colder), "number");
            fieldSelect(html, "fanmode",     T(T_set_fan_j13), gCfg.fanMode, OPTS(fanModes));
            fieldText  (html, "fanduty",     T(T_set_fan_speed), String(gCfg.fanDutyPct), 3, T(T_set_1_100_pwm_tacho_and), "number");
            fieldText  (html, "fanabove",    T(T_set_fan_auto_on_from_c), String(gCfg.fanOnAboveDc / 10.0f, 1), 6, T(T_set_off_again_1_k_below), "number");
            fieldText  (html, "fanminpv",    T(T_set_fan_auto_minimum_pv_power), String(gCfg.fanMinPvW), 5, T(T_set_0_ignore_otherwise_missing_disabled), "number");
            fieldCheck (html, "tachoen",     T(T_set_fan_tacho_gpio40), gCfg.tachoEn);
            fieldText  (html, "tachoppr",    T(T_set_tacho_pulses_per_revolution), String(gCfg.tachoPpr), 1, T(T_set_pc_fans_2), "number");
            fieldCheck (html, "vedirecten",  T(T_set_victron_ve_direct), gCfg.veDirectEn, T(T_set_j14_j15_isolated));
            fieldText  (html, "outminbatt",  T(T_set_heater_fan_minimum_battery_voltage), String(gCfg.outMinBattDv / 10.0f, 1), 5,
                        T(T_set_0_no_limit_otherwise_missing), "number");
            fieldCheck (html, "uven",        T(T_set_uv_sensor_gpio3), gCfg.uvEn,
                        T(T_set_raw_sensor_voltage_is_reported));
            fieldText  (html, "uvscale",     T(T_set_uv_divider_scale), String(gCfg.uvAinScale, 5), 10,
                        T(T_set_terminal_v_per_adc_v), "number");
            fieldCheck (html, "uvindexen",   T(T_set_publish_calculated_uv_index), gCfg.uvIndexEn);
            fieldText  (html, "uvslope",     T(T_set_uv_index_slope_index_v), String(gCfg.uvIndexSlope, 3), 10,
                        T(T_set_linear_calibration_valid_range_0), "number");
            fieldText  (html, "uvoffset",    T(T_set_uv_index_offset), String(gCfg.uvIndexOffset, 3), 10,
                        fineCorrHint(T(T_set_linear_calibration_valid_range_10)).c_str(), "number");
            fieldCheck (html, "uvcal",       T(T_set_calibration_explicitly_verified), gCfg.uvCalibrated,
                        T(T_set_index_remains_omitted_until_this));
        }
        if (boardPcbAllowed()) html += "</details></section>";
        renderBoardProbes(html);
        if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {
            const Option dvIds[] = { { 0, T(T_opt_0_the_first_transmitter_heard) }, { 1, "1" }, { 2, "2" }, { 3, "3" }, { 4, "4" },
                                            { 5, "5" }, { 6, "6" }, { 7, "7" }, { 8, "8" } };
            const Option dvModels[]  = { { 0, T(T_opt_vantage_pro2_6332_potentiometer_vane) }, { 1, T(T_opt_vantage_vue_hall_vane) } };
            const Option dvBuckets[] = { { 0, T(T_opt_0_2_mm_eu) }, { 1, T(T_opt_0_01_in_0_254) } };
            const Option dvTables[]  = { { 0, T(T_opt_measured_2026_868_0589_2993) },
                                                { 1, T(T_opt_classic_davisrfm69_868_0667_2971) } };
            const Option dvBws[]     = { { 586, "58.6 kHz" }, { 782, "78.2 kHz" }, { 938, T(T_opt_93_8_khz_default) },
                                                { 1173, "117.3 kHz" }, { 1562, "156.2 kHz" }, { 2343, "234.3 kHz" } };
            sectionStart(html, T(T_set_davis_diagnostics), false,
                         hintMore(T_set_experimental_all_fields_apply_at, T_set_experimental_all_fields_apply_at_more).c_str(), true, "davis", true);
            fieldSelect(html, "dvid",     T(T_set_transmitter_id), gCfg.davisTxId, OPTS(dvIds),
                        T(T_set_dip_switch_setting_of_the));
            {
                String more;
                for (int id = 1; id <= 8; id++) if (gCfg.davisTxMore >> id & 1) { if (more.length()) more += ","; more += String(id); }
                const String hint = (!gCfg.davisTxId && gCfg.davisTxMore) ? String(T(T_st_dv_more_ignored)) + ". " + T(T_set_dv_more_hint)
                                                                          : String(T(T_set_dv_more_hint));
                fieldText(html, "dvmore", T(T_set_dv_more), more, 16, hint.c_str());
            }
            fieldSelect(html, "dvmodel",  T(T_set_station), gCfg.davisModel, OPTS(dvModels), T(T_set_wind_direction_formula));
            fieldSelect(html, "dvbucket", T(T_set_rain_collector), gCfg.davisBucket, OPTS(dvBuckets));
            fieldText  (html, "dvoff",    T(T_set_frequency_offset_khz), String(gCfg.davisOffsetHz / 1000.0f, 1), 7,
                        hintMore(T_set_100_to_100_added_to, T_set_100_to_100_added_to_more).c_str(), "number");
            fieldText  (html, "dvscan",   T(T_set_search_offset_scan_khz), String(gCfg.davisScanKhz), 3,
                        T(T_set_0_60_while_searching_try), "number");
            fieldCheck (html, "dvafc",    T(T_set_afc_while_tracking), gCfg.davisAfc,
                        T(T_set_every_4th_packet_is_listened));
            fieldText  (html, "dvwin",    T(T_set_rx_window_late_ms), String(gCfg.davisWindowMs), 4,
                        T(T_set_5_500_a_packet_may), "number");
            fieldText  (html, "dvguard",  T(T_set_rx_window_early_guard_ms), String(gCfg.davisGuardMs), 4,
                        T(T_set_5_500_a_packet_may2), "number");
            fieldCheck (html, "dvrfilt",  T(T_set_dv_rain_filter), gCfg.davisRainFilter, hintMore(T_set_dv_rain_filter_hint, T_set_dv_rain_filter_hint_more).c_str());
            fieldText  (html, "dvrpkt",   T(T_set_dv_rain_pkt), String(gCfg.davisRainMaxPkt), 3, T(T_set_dv_rain_pkt_hint), "number");
            fieldText  (html, "dvrmin",   T(T_set_dv_rain_min), String(gCfg.davisRainMaxMin), 3, T(T_set_dv_rain_min_hint), "number");
            fieldSelect(html, "dvtable",  T(T_set_channel_table), gCfg.davisTable, OPTS(dvTables));
            fieldSelect(html, "dvbw",     T(T_set_receiver_bandwidth), gCfg.davisRxBw, OPTS(dvBws), T(T_set_narrower_more_sensitive_wider_more));
            fieldCheck (html, "dvsniff",  T(T_set_sniffer_every_packet_to_the), gCfg.davisSniffer,
                        T(T_set_raw_bytes_crc_decoded_values));
            fieldCheck (html, "dvraw",    T(T_set_raw_capture_no_hopping), gCfg.davisRaw,
                        T(T_set_parks_on_the_channel_below));
            fieldText  (html, "dvrawch",  T(T_set_raw_capture_channel), String(gCfg.davisRawCh), 2,
                        TF(T_set_dv_raw_ch_hint, String(rfBandDavisChannels(gCfg.rfBand) - 1)).c_str(), "number");
            html += "</details></section>";
        }

        html += "</div>";
    }

    // ======== Sensors (the central list: what the node has and what it is called) ========
    if (on(SP_SENSORS)) {
        html += "<div class='tab' id='sensors'>";
        renderSensorList(html);
        html += "</div>";
    }

    // ======== Calculations (what is computed from the sensors: the user's formulas) ========
    // its own tab, so the value list (Values) is not pushed down by long formula groups
    if (on(SP_CALC)) {
        html += "<div class='tab' id='calc'>";
        renderComputedSensors(html);   // the user's own groups and formulas
        html += "</div>";
    }

    // ======== Station ========
    // the station's values: which input feeds each field and what the derived fields are computed from; between Calculations
    // and Values (the value list then picks which station values are recorded and sent)
    if (on(SP_STATION)) {
        html += "<div class='tab' id='station'>";
        sectionStart(html, T(T_cs_station_title), false, hintMore(T_cs_station_note, T_cs_station_note_more).c_str(), true, "stationder");
        renderStationValues(html);
        html += "</section></div>";
    }

    // ======== Values: the measurement cycle first, then every value of every sensor (incl. the computed ones), then the dashboard's charts ========
    if (on(SP_VALUES)) {
        html += "<div class='tab' id='values'>";
        sectionStart(html, T(T_set_measurement), false, nullptr, true, "measurement");
        fieldText  (html, "measuresec", T(T_set_measure_cycle), String(gCfg.measureSec), 3, hintMore(T_set_measure_cycle_hint, T_set_measure_cycle_hint_more).c_str(), "number");
        // (the board's wind and rain inputs, the wind sample interval and the Davis constants: Sources -> board inputs)
        fieldCheck (html, "rainpersist", T(T_set_keep_rain_statistics_over_a), gCfg.rainPersist,
                    hintMore(T_set_saves_rain_sunshine_today_and, T_set_saves_rain_sunshine_today_and_more).c_str());
        {   // start values of the rain periods (wx_upload.h rainPeriodsSet()), e.g. the console's totals
            WxDailyStats d;
            wxDailyStats(d);
            if (d.valid) {
                const struct { const char* key; TextId label; float mm; } per[] = {
                    { "rainweek", T_set_rain_start_week, d.rainWeekMm }, { "rainmonth", T_set_rain_start_month, d.rainMonthMm },
                    { "rainyear", T_set_rain_start_year, d.rainYearMm } };
                for (const auto& p : per) {
                    const String v = String(rainForOutput(p.mm, gCfg), gCfg.unitSystem == 1 ? 2 : 1);
                    // not fieldText(): no capture - a backup must not carry (and a restore not set back) the rain totals
                    labelStart(html, (String(T(p.label)) + " (" + rainUnitLabel(gCfg) + ")").c_str(),
                               p.key == per[2].key ? hintMore(T_set_rain_start_hint, T_set_rain_start_hint_more).c_str() : nullptr);
                    html += "<input type='number' step='any' name='"; html += p.key; formAttr(html);
                    html += "' value='"; html += v; html += "'></label><input type='hidden' name='"; html += p.key; html += "_o";
                    formAttr(html); html += "' value='"; html += v; html += "'>";
                }
            }
        }
        {   // sunshine duration (astro.h)
            const Option sunOpts[] = { { 0, T(T_set_sun_lux) }, { 1, T(T_set_sun_radiation) }, { 2, T(T_set_sun_mf) } };
            fieldSelect(html, "sunmethod", T(T_set_sun_method), gCfg.sunMethod, OPTS(sunOpts), hintMore(T_set_sun_method_hint, T_set_sun_method_hint_more).c_str());
            // (the lux <-> W/m2 factor the radiation methods use: with the light source on the Station tab)
        }
        html += "</section>";
        renderValueList(html);
        renderDashboardEditor(html);   // the dashboard's charts (a value's chart button below also lands here)

        // (no calibration section: the Davis constants and the vane calibration are with the board inputs (Sources), the pressure
        // reduction with the station's pressure (renderStationValues), everything else is the correction per value in the value list)

        html += "</div>";
    }

    // ======== Outputs ========
    if (on(SP_OUTPUTS)) {
        html += "<div class='tab' id='outputs'>";
        // grouped by use; every section is folded and says in its summary what it does now (on / off, last send)
        html += "<h3>"; html += T(T_set_og_common); html += "</h3>";
        renderWeewxSection(html);
        sectionStart(html, T(T_set_mqtt_home_assistant), true, nullptr, true, "mqtt", true, false,
                     ovState(gCfg.mqttEn != 0, String(T(mqttIsConnected() ? T_st_connected : T_st_disconnected)) + " &middot; " + outLastText(OUT_MQTT)).c_str());
        fieldCheck (html, "mqtten",     T(T_set_mqtt_enabled), gCfg.mqttEn);
        { DepScope dep("mqtten=1");
        liveField = true;   // these three apply live although the section needs a restart for the rest
        fieldText  (html, "mqttsec",    T(T_set_mqtt_interval_s), String(gCfg.mqttIntervalSec), 5, T(T_set_0_like_the_lorawan_interval), "number");
        fieldSelect(html, "mqttwagg",   T(T_set_mqtt_wind_values), gCfg.mqttWindAgg, OPTS(windAggs));
        liveField = false;
        fieldCheck (html, "mqttctrlen", T(T_set_mqtt_command_topic), gCfg.mqttCtrlEn, T(T_set_accept_commands_on_prefix_cmd));
        fieldText  (html, "mqtthost",   T(T_set_broker_host), gCfg.mqttHost, sizeof(gCfg.mqttHost) - 1);
        fieldText  (html, "mqttport",   T(T_set_broker_port), String(gCfg.mqttPort), 5, T(T_set_1883_plain_8883_tls), "number");
        fieldText  (html, "mqttuser",   T(T_set_user_name), gCfg.mqttUser, sizeof(gCfg.mqttUser) - 1, "optional");
        fieldSecret(html, "mqttpass",   T(T_set_password), gCfg.mqttPass[0], true, sizeof(gCfg.mqttPass) - 1, "optional");
        fieldText  (html, "mqtttopic",  T(T_set_topic_prefix), gCfg.mqttTopic, sizeof(gCfg.mqttTopic) - 1, T(T_set_optional_defaults_to_the_device));
        fieldSelect(html, "mqtttls",    T(T_set_security), gCfg.mqttTlsMode, OPTS(tlsModes));
        }
        { DepScope dep("mqtten=1&mqtttls=2");
        labelStart (html, T(T_set_ca_certificate_pem), T(T_set_only_for_verify));
        }
        capture("mqttcacert", gCfg.mqttCaCert);
        html += "<textarea name='mqttcacert' rows='6' maxlength='"; html += (unsigned)(sizeof(gCfg.mqttCaCert) - 1);
        html += "' placeholder='-----BEGIN CERTIFICATE-----'>";
        appendEscaped(html, gCfg.mqttCaCert);
        html += "</textarea></label>";
        renderOutputTree(html, "mqtt", T_set_ob_mqtt, false, false);
        renderOutputTree(html, "ha", T_set_ob_ha, true, true);
        html += "</details></section>";

        sectionStart(html, T(T_set_weather_networks), false,
                     hintMore(T_set_direct_uploads_over_wifi_each, T_set_direct_uploads_over_wifi_each_more).c_str(), true, "wxnets", true, false,
                     ovState(wxEnabledCount(locked) > 0, TF(T_set_ov_n_networks, String(wxEnabledCount(locked)))).c_str());   // the uploader's rule (wx_targets.h)
        {   // one card per network (set-up ones first, open), its fields and - for a set-up network - the field mapping (out_fields.h): which value each field sends
            std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
            if (live) phLiveInit(*live, nullptr, false);
            WxTargetStatus wst[WX_TARGET_COUNT];
            wxUploadStatus(wst);
            const bool capturing = !gCapture.isNull();   // a backup lists every field
            const bool on[WX_TARGET_COUNT] = { locked.awekasUser[0] != 0, locked.wuStationId[0] != 0, locked.wcloudId[0] != 0, locked.wnetproId[0] != 0,
                                               locked.windyId[0] != 0, locked.osemBoxId[0] != 0, locked.wowSiteId[0] != 0, locked.cwopCall[0] != 0,
                                               locked.hwaId[0] != 0 };
            const std::function<void()> fields[WX_TARGET_COUNT] = {
                [&] {   // AWEKAS
                    fieldText  (html, "awkuser", T(T_set_awekas_user_name), locked.awekasUser, sizeof(locked.awekasUser) - 1);
                    { DepScope dep("awkuser!=");
                    fieldSecret(html, "awkpass", T(T_set_awekas_password), locked.awekasPass[0], true, sizeof(locked.awekasPass) - 1);
                    fieldText  (html, "awkint",  T(T_set_awekas_interval_s), String(locked.awekasIntervalSec), 4, "300&ndash;3600", "number");
                    }
                    html += "<p class='dim' data-dep='awkuser!='>"; html += T(T_set_awekas_extra_hint); html += "</p>";
                },
                [&] {   // Weather Underground
                    fieldText  (html, "wuid",    T(T_set_weather_underground_station_id), locked.wuStationId, sizeof(locked.wuStationId) - 1);
                    { DepScope dep("wuid!=");
                    fieldSecret(html, "wukey",   T(T_set_weather_underground_station_key), locked.wuStationKey[0], true, sizeof(locked.wuStationKey) - 1);
                    fieldText  (html, "wuint",   T(T_set_weather_underground_interval_s), String(locked.wuIntervalSec), 4, "60&ndash;3600", "number");
                    }
                },
                [&] {   // Weathercloud
                    fieldText  (html, "wcid",    T(T_set_weathercloud_id), locked.wcloudId, sizeof(locked.wcloudId) - 1);
                    { DepScope dep("wcid!=");
                    fieldSecret(html, "wckey",   T(T_set_weathercloud_key), locked.wcloudKey[0], true, sizeof(locked.wcloudKey) - 1);
                    fieldText  (html, "wcint",   T(T_set_weathercloud_interval_s), String(locked.wcloudIntervalSec), 4, T(T_set_60_3600_free_accounts_600), "number");
                    }
                },
                [&] {   // Wetternetzwerk.pro
                    fieldText  (html, "wnpid",   T(T_set_wetternetzwerk_pro_station_id), locked.wnetproId, sizeof(locked.wnetproId) - 1);
                    { DepScope dep("wnpid!=");
                    fieldSecret(html, "wnpkey",  T(T_set_wetternetzwerk_pro_station_key), locked.wnetproKey[0], true, sizeof(locked.wnetproKey) - 1);
                    fieldText  (html, "wnpint",  T(T_set_wetternetzwerk_pro_interval_s), String(locked.wnetproIntervalSec), 4, "60&ndash;3600", "number");
                    }
                },
                [&] {   // Windy
                    fieldText  (html, "windyid", T(T_set_windy_station_id), locked.windyId, sizeof(locked.windyId) - 1, T(T_set_stations_windy_com_my_stations));
                    { DepScope dep("windyid!=");
                    fieldSecret(html, "windypw", T(T_set_windy_station_password), locked.windyPass[0], true, sizeof(locked.windyPass) - 1);
                    fieldText  (html, "windyint",T(T_set_windy_interval_s), String(locked.windyIntervalSec), 4, "300&ndash;3600", "number");
                    }
                },
                [&] {   // openSenseMap
                    fieldText  (html, "osemid",  T(T_set_opensensemap_sensebox_id), locked.osemBoxId, sizeof(locked.osemBoxId) - 1);
                    { DepScope dep("osemid!=");
                    fieldSecret(html, "osemtok", T(T_set_opensensemap_access_token), locked.osemToken[0], true, sizeof(locked.osemToken) - 1,
                                T(T_set_only_for_boxes_with_authentication));
                    fieldText  (html, "osemmap", T(T_set_opensensemap_sensor_ids), locked.osemSensors, sizeof(locked.osemSensors) - 1,
                                hintMore(T_set_osem_hint, T_set_osem_hint_more).c_str());
                    fieldText  (html, "osemint", T(T_set_opensensemap_interval_s), String(locked.osemIntervalSec), 4, "60&ndash;3600", "number");
                    }
                },
                [&] {   // Met Office WOW
                    fieldText  (html, "wowid",   T(T_set_wow_id), locked.wowSiteId, sizeof(locked.wowSiteId) - 1, T(T_set_wow_hint));
                    { DepScope dep("wowid!=");
                    fieldSecret(html, "wowpin",  T(T_set_wow_pin), locked.wowPin[0], true, sizeof(locked.wowPin) - 1);
                    fieldText  (html, "wowint",  T(T_set_wow_int), String(locked.wowIntervalSec), 4, "300&ndash;3600", "number");
                    }
                },
                [&] {   // CWOP
                    fieldText  (html, "cwopcall", T(T_set_cwop_call), locked.cwopCall, sizeof(locked.cwopCall) - 1, T(T_set_cwop_hint));
                    { DepScope dep("cwopcall!=");
                    fieldText  (html, "cwoppass", T(T_set_cwop_pass), String(locked.cwopPasscode), 6, T(T_set_cwop_pass_hint), "number");
                    fieldText  (html, "cwopsrv",  T(T_set_cwop_server), locked.cwopServer, sizeof(locked.cwopServer) - 1, T(T_set_cwop_server_hint));
                    fieldText  (html, "cwopint",  T(T_set_cwop_int), String(locked.cwopIntervalSec), 4, "300&ndash;3600", "number");
                    }
                },
                [&] {   // HetWeerActueel
                    fieldText  (html, "hwaid",   T(T_set_hwa_id), locked.hwaId, sizeof(locked.hwaId) - 1, T(T_set_hwa_id_hint));
                    { DepScope dep("hwaid!=");
                    fieldSecret(html, "hwapw",   T(T_set_hwa_pass), locked.hwaPass[0], true, sizeof(locked.hwaPass) - 1);
                    fieldText  (html, "hwaint",  T(T_set_hwa_int), String(locked.hwaIntervalSec), 4, "300&ndash;3600", "number");
                    }
                },
            };
            for (int pass = 0; pass < 2; pass++)   // set-up networks (open), then the others (closed)
                for (int t = 0; t < (int)WX_TARGET_COUNT; t++) {
                    if (on[t] != (pass == 0)) continue;
                    html += on[t] ? "<details class='card' open><summary>" : "<details class='card'><summary>";
                    appendEscaped(html, wst[t].name);
                    html += " &middot; "; html += wxCardState(wst[t], on[t]); html += "</summary>";
                    fields[t]();
                    if (on[t] || capturing) renderFieldMapping(html, wxTargetOf(t), wst[t].name, live.get());   // only set-up networks: the page stays small
                    html += "</details>";
                }
            String hint = T(T_set_extra_snow_zero_hint);
            float dist;
            if (ofAutoRead(OA_SNOW, 0, "dist", dist)) { hint += " &middot; "; hint += TF(T_set_extra_snow_now, String((unsigned)dist)); }
            fieldText(html, "xsnz", T(T_set_extra_snow_zero), String(locked.extraSnowZeroMm), 5, hint.c_str(), "number");
        }
        html += "</details></section>";

        renderCustomUploads(html);


        html += "<h3>"; html += T(T_set_og_db); html += "</h3>";
        // InfluxDB / VictoriaMetrics push (influx.cpp, wx_upload.cpp): read at every push - no restart
        sectionStart(html, T(T_set_influx), false, nullptr, true, "influx", true, false, ovState(gCfg.influxEn != 0, outLastText(OUT_INFLUX)).c_str());
        fieldCheck (html, "influxen",   T(T_set_influx_en), gCfg.influxEn);
        { DepScope dep("influxen=1");
        fieldText  (html, "influxurl",  T(T_set_influx_url), gCfg.influxUrl, sizeof(gCfg.influxUrl) - 1, hintMore(T_set_influx_url_hint, T_set_influx_url_hint_more).c_str());
        fieldSecret(html, "influxtok",  T(T_set_influx_token), gCfg.influxToken[0], true, sizeof(gCfg.influxToken) - 1, hintMore(T_set_influx_token_hint, T_set_influx_token_hint_more).c_str());
        fieldText  (html, "influxint",  T(T_set_influx_int), String(gCfg.influxIntervalSec), 4, "10&ndash;3600", "number");
        fieldText  (html, "influxmeas", T(T_set_influx_meas), gCfg.influxMeasurement, sizeof(gCfg.influxMeasurement) - 1);
        }
        renderOutputTree(html, "influx", T_set_ob_title, false, false);
        html += "</details></section>";
        sectionStart(html, T(T_set_og_metrics), false, nullptr, true, "metrics", true, false, ovState(true).c_str());   // GET /metrics is always on
        renderOutputTree(html, "metrics", T_set_ob_title, false, false);
        html += "</details></section>";

        sectionStart(html, T(T_set_loxone_udp), false,
                     hintMore(T_set_sends_every_value_as_its, T_set_sends_every_value_as_its_more).c_str(), true, "loxone", true, false, ovState(gCfg.loxEn != 0, outLastText(OUT_LOXONE)).c_str());
        fieldCheck (html, "loxen",     T(T_set_loxone_udp_output), gCfg.loxEn);
        { DepScope dep("loxen=1");
        fieldText  (html, "loxhost",   T(T_set_miniserver_ip_or_host_name), locked.loxHost, sizeof(locked.loxHost) - 1,
                    T(T_set_a_host_name_is_resolved));
        fieldText  (html, "loxprefix", T(T_set_name_prefix), locked.loxPrefix, sizeof(locked.loxPrefix) - 1,
                    T(T_set_optional_a_z_a_z));
        fieldText  (html, "loxport",   T(T_set_udp_port), String(gCfg.loxPort), 5, T(T_set_1_65535_default_7000), "number");
        fieldText  (html, "loxsec",    T(T_set_loxone_interval_s), String(gCfg.loxSec), 5,
                    T(T_set_0_every_measurement_cycle_else), "number");
        }
        renderOutputTree(html, "loxone", T_set_ob_title, false, false);
        html += "</details></section>";


        html += "<h3>"; html += T(T_set_og_radio); html += "</h3>";
        sectionStart(html, T(T_set_lorawan), true, nullptr, true, "lorawan", true, false, ovState(gCfg.loraEn != 0, outLastText(OUT_LORAWAN)).c_str());
        fieldCheck (html, "loraen", T(T_set_lorawan_enabled), gCfg.loraEn);
        liveField = true;   // live although the section needs a restart for the rest; the interval is also the base of MQTT and the other outputs
        fieldText  (html, "uplinksec", T(T_set_lorawan_measurement_interval_s), String(gCfg.uplinkIntervalSec), 5,
                    T(T_set_interval_hint), "number");
        liveField = false;
        { DepScope dep("loraen=1");
        liveField = true;
        fieldSelect(html, "lorawagg", T(T_set_lorawan_wind_values), gCfg.loraWindAgg, OPTS(windAggs), hintMore(T_set_interval_mean_3_s_gust, T_set_interval_mean_3_s_gust_more).c_str());
        liveField = false;
        fieldCheck (html, "lowpower", T(T_set_low_power_mode), gCfg.lowPowerEn, T(T_set_light_sleep_between_samples_only));
        if (boardPcbAllowed()) fieldCheck (html, "vanesave", T(T_set_low_power_switch_wind_vane), gCfg.vanePowerSave, T(T_set_vane_switch_pcb_hint));
        fieldText  (html, "deveui",  T(T_set_deveui), hexOf(gCfg.devEui), 16, T(T_set_16_hex_characters));
        fieldText  (html, "joineui", T(T_set_joineui), hexOf(gCfg.joinEui), 16, T(T_set_16_hex_characters));
        fieldSecret(html, "appkey",  T(T_set_appkey), true, false, 32, T(T_set_32_hex_characters));
        labelStart (html, T(T_set_region), nullptr);
        capture("region", gCfg.region);
        html += "<select name='region'>";
        for (const char* r : LORA_REGIONS) {
            html += "<option"; if (!strcmp(r, gCfg.region)) html += " selected"; html += ">"; html += r; html += "</option>";
        }
        html += "</select></label>";
        {   // the network's airtime limit: the calculator's column and the stretched uplink interval (lw_interval.h); live
            const Option nets[] = { { LWNET_TTN, T(T_opt_lw_net_ttn) }, { LWNET_OWN, T(T_opt_lw_net_own) } };
            liveField = true;
            fieldSelect(html, "lwnet", T(T_set_lw_net), gCfg.lwNet, OPTS(nets), T(T_set_lw_net_hint));
            liveField = false;
        }
        fieldSelect(html, "payfmt", T(T_set_payload_format), gCfg.payloadFormat, OPTS(payFmts),
                    hintMore(T_set_applies_immediately_slow_data_rates, T_set_applies_immediately_slow_data_rates_more).c_str());
        fieldReadonly(html, T(T_set_decoder), String("<a class='btn' href='/decoder' download>") + T(T_set_decoder_download) + "</a> <button type='button' class='btn' id='lwcopy'>" +
                      T(T_set_lw_names_copy) + "</button>", (String(TF(T_set_decoder_hint, FIRMWARE_VERSION)) + " " + T(T_set_lw_names_hint)).c_str());
        renderLoraPayloadFields(html);
        }
        html += "</details></section>";
        renderUwnLinkSend(html);
        renderVirtualSensors(html);

        html += "</div>";
    }

    // (the Alarms tab follows after this form, see below)

    // ======== Display: the built-in OLED (oled_screens.h); the dashboard's charts are edited under Values ========
    if (on(SP_DISPLAY)) {
        html += "<div class='tab' id='display'>";
        {
            const Option modes[] = { { 0, T(T_set_disp_mode0) }, { 1, T(T_set_disp_mode1) }, { 2, T(T_set_disp_mode2) } };
            sectionStart(html, T(T_set_disp_title), false, hintMore(T_set_disp_note, T_set_disp_note_more).c_str());
            fieldSelect(html, "dispmode", T(T_set_disp_mode), gCfg.dispMode, OPTS(modes));
            { DepScope dep("dispmode=2"); fieldText(html, "dispmin", T(T_set_disp_min), String(gCfg.dispMinutes), 3, "1&ndash;120", "number"); }
            html += "<p><button type='button' class='sb' id='dwbtn'>"; html += T(T_set_disp_wake);
            html += "</button> <span id='dwok' class='note' hidden>&#10003;</span></p>";
            static const TextId scr[OS_CUSTOM1] = { T_set_disp_s0, T_oled_temp, T_oled_wind, T_oled_rain, T_oled_press, T_oled_status };
            for (int k = 0; k < OS_COUNT; k++) {
                char n[8];
                snprintf(n, sizeof(n), "dsp%d", k);
                const String name = k < OS_CUSTOM1 ? String(T(scr[k])) : k == OS_QR ? String(T(T_set_disp_s_qr))
                                  : String(T(T_set_disp_cust)) + " " + (k - OS_CUSTOM1 + 1);
                fieldCheck(html, n, (String(T(T_set_disp_screen)) + ": " + name).c_str(), gCfg.dispScreens & (1 << k));
            }
            fieldText  (html, "disprot",  T(T_set_disp_rot), String(gCfg.dispRotateSec), 3, "2&ndash;60", "number");
            {   // screensaver (screensaver.h): takes over the display now and then, against burn-in
                const Option svm[] = { { 0, T(T_set_disp_sv0) }, { 1, T(T_set_disp_sv1) }, { 2, T(T_set_disp_sv2) }, { 3, T(T_set_disp_sv3) }, { 4, T(T_set_disp_sv4) } };
                fieldSelect(html, "svmode", T(T_set_disp_sv), gCfg.saverMode, OPTS(svm), hintMore(T_set_disp_sv_hint, T_set_disp_sv_hint_more).c_str());
                DepScope dep("svmode=1,svmode=2,svmode=3,svmode=4");
                fieldText  (html, "svmin", T(T_set_disp_svmin), String(gCfg.saverMin), 2, "1&ndash;60", "number");
                fieldText  (html, "svsec", T(T_set_disp_svsec), String(gCfg.saverSec), 2, "3&ndash;30", "number");
                html += "<p class='dim' data-dep='svmode=1,svmode=2,svmode=3,svmode=4'><canvas id='svpv' width='128' height='64' "
                        "style='width:256px;max-width:100%;image-rendering:pixelated;background:#000;border-radius:3px'></canvas>"
                        "<br><button type='button' class='sb' id='svbtn'>"; html += T(T_set_disp_svpv); html += "</button></p>";
            }
            fieldText  (html, "dispcon",  T(T_set_disp_con), String(gCfg.dispContrast), 3, "1&ndash;255", "number");
            {
                const Option flips[] = { { 0, T(T_set_disp_flip0) }, { 1, T(T_set_disp_flip1) } };
                fieldSelect(html, "dispflip", T(T_set_disp_flip), gCfg.dispFlip, OPTS(flips));
            }
            fieldCheck (html, "dispbat",  T(T_set_disp_bat), gCfg.dispBattery, hintMore(T_set_disp_bat_hint, T_set_disp_bat_hint_more).c_str());
            {
                const Option leds[] = { { 0, T(T_set_disp_led0) }, { 1, T(T_set_disp_led1) }, { 2, T(T_set_disp_led2) }, { 3, T(T_set_disp_led3) } };
                fieldSelect(html, "displed", T(T_set_disp_led), gCfg.dispLed, OPTS(leds), hintMore(T_set_disp_led_hint, T_set_disp_led_hint_more).c_str());
            }
            {   // night off: only with "always on"
                DepScope dep("dispmode=1");
                fieldText  (html, "dispnf",   T(T_set_disp_nf), String(gCfg.dispNightFrom), 2, T(T_set_disp_night_hint), "number");
                fieldText  (html, "dispnt",   T(T_set_disp_nt), String(gCfg.dispNightTo), 2, nullptr, "number");
            }
            html += "</section>";
            // custom screens (oled_custom.h): lines with placeholders, live preview (handleDisplayPreview)
            static const char* const bigOnly[] = { "dc0m=0", "dc1m=0", "dc2m=0", "dc3m=0" };   // custom screens
            static_assert(sizeof(bigOnly) / sizeof(bigOnly[0]) >= OLED_CUSTOM_COUNT, "one data-dep per custom screen");
            const Option lays[] = { { OCL_SMALL, T(T_set_disp_cust_lay0) }, { OCL_BIG, T(T_set_disp_cust_lay1) } };
            for (int k = 0; k < OLED_CUSTOM_COUNT; k++) {
                const OledCustom& c = gCfg.dispCustom[k];
                const String head = String(T(T_set_disp_cust)) + " " + (k + 1);
                sectionStart(html, head.c_str(), false, k == 0 ? hintMore(T_set_disp_cust_note, T_set_disp_cust_note_more).c_str() : nullptr);
                if (k == 0) placeholderBox(html, "display", "^dc\\d(t|l\\d)$");   // above the first field, for both screens
                char n[8];
                snprintf(n, sizeof(n), "dc%dm", k);
                fieldSelect(html, n, T(T_set_disp_cust_layout), c.layout, OPTS(lays));
                snprintf(n, sizeof(n), "dc%dt", k);
                fieldText(html, n, T(T_set_disp_cust_title), phShow(c.title), OLED_CUSTOM_TITLE - 1);
                for (int j = 0; j < OLED_CUSTOM_LINES; j++) {
                    DepScope dep(j >= 3 ? bigOnly[k] : nullptr);
                    snprintf(n, sizeof(n), "dc%dl%d", k, j);
                    const String lab = String(T(T_set_disp_cust_line)) + " " + (j + 1);
                    fieldText(html, n, lab.c_str(), phShow(c.line[j]), OLED_CUSTOM_LINE - 1,
                              j == 0 ? (String("<span data-dep='dc") + k + "m=1'>" + T(T_set_disp_cust_big) + "</span>").c_str() : nullptr);
                }
                html += "<p class='dim'>"; html += T(T_set_disp_cust_preview); html += "<br><canvas class='oledpv' data-k='";
                html += (unsigned)k;
                html += "' width='128' height='64' style='width:256px;max-width:100%;image-rendering:pixelated;background:#000;border-radius:3px'></canvas>"
                        "<br><button type='button' class='sb' data-pv='";
                html += (unsigned)k;
                html += "'>"; html += T(T_set_disp_cust_pvbtn); html += "</button></p>";
                html += "</section>";
            }
        }
        html += "</div>";
    }

    // ======== System ========
    if (on(SP_SYSTEM)) {
        html += "<div class='tab' id='system'>";
        html += "<h3>"; html += T(T_set_sg_net); html += "</h3>";
        sectionStart(html, T(T_set_network), true);
        renderSetupApClose(html, true);    // while the setup access point is open (PRG 3 s): close it
        renderWifiScanList(html, false);   // the networks in reach, a tap fills in the name (on the button)
        renderWifiJoinFields(html, hintMore(T_set_a_change_is_tested_for, T_set_a_change_is_tested_for_more).c_str(), true);
        fieldCheck (html, "wifinotest", T(T_set_store_wifi_without_test_pre), false,
                    hintMore(T_set_for_a_network_that_is, T_set_for_a_network_that_is_more).c_str());
        fieldCheck (html, "staticipen", T(T_set_static_ip), gCfg.staticIpEn, T(T_set_off_dhcp));
        { DepScope dep("staticipen=1");
        fieldText  (html, "staticip",   T(T_set_ip_address), gCfg.staticIp, 15);
        fieldText  (html, "staticgw",   T(T_set_gateway), gCfg.staticGateway, 15);
        fieldText  (html, "staticsn",   T(T_set_subnet_mask), gCfg.staticSubnet, 15);
        fieldText  (html, "staticdns",  T(T_set_dns_server), gCfg.staticDns, 15, T(T_set_optional_defaults_to_the_gateway));
        }
        html += "</section>";

        {   // own access point (wifi_ap.h) - live: the AP follows the next main-loop pass
            sectionStart(html, T(T_set_ap), false, hintMore(T_set_ap_note, T_set_ap_note_more).c_str());
            const Option apm[] = { { AP_OFF, T(T_set_ap_mode0) }, { AP_FALLBACK, T(T_set_ap_mode1) }, { AP_ALWAYS, T(T_set_ap_mode2) } };
            fieldSelect(html, "apmode", T(T_set_ap_mode), gCfg.apMode, OPTS(apm), hintMore(T_set_ap_mode_hint, T_set_ap_mode_hint_more).c_str());
            DepScope dep("apmode=1,apmode=2");
            char def[33];
            uint8_t mac[6] = {};
            esp_read_mac(mac, ESP_MAC_WIFI_STA);
            apDefaultSsid(mac, def, sizeof(def));
            renderApNameFields(html, TF(T_set_ap_ssid_hint, def).c_str(), hintMore(T_set_ap_pass_hint, T_set_ap_pass_hint_more).c_str());
            Option ch[14];
            char chText[13][4];
            ch[0] = { 0, T(T_set_ap_chan0) };
            for (int i = 1; i <= 13; i++) { snprintf(chText[i - 1], sizeof(chText[0]), "%d", i); ch[i] = { i, chText[i - 1] }; }
            fieldSelect(html, "apchan", T(T_set_ap_chan), gCfg.apChannel, ch, 14);
            html += "</section>";
        }

        // Web & access: the admin password, the dashboard options, HTTPS and switching Wi-Fi / the web interface off - one place
        sectionStart(html, T(T_set_web_access), true, nullptr, true, "webaccess");
        liveField = true;   // the password and the dashboard options apply live, HTTPS and Wi-Fi off at the restart
        renderAdminPasswordField(html, true);
        html += "<h4>"; html += T(T_set_webui); html += "</h4><div class='dim note'>"; html += T(T_set_webui_note); html += "</div>";
        fieldCheck (html, "uiflash", T(T_set_webui_flash), gCfg.uiFlashEn, T(T_set_webui_flash_hint));
        fieldCheck (html, "uiage",   T(T_set_webui_age),   gCfg.uiAgeEn,   T(T_set_webui_age_hint));
        liveField = false;
        {   // HTTPS with the admin's own certificate (https_cert.h, handleSettingsPost: storeHttps())
            html += "<h4>HTTPS</h4><div class='dim note'>"; html += hintMore(T_set_https_note, T_set_https_note_more); html += "</div>";
            fieldCheck(html, "httpsen", T(T_set_https_en), gCfg.httpsEn, hintMore(T_set_https_en_hint, T_set_https_en_hint_more).c_str());
            DepScope dep("httpsen=1");
            const Option pm[] = { { HTTP_PORT_KEEP, T(T_set_https_port0) }, { HTTP_PORT_REDIRECT_PAGES, T(T_set_https_port1) },
                                  { HTTP_PORT_HTTPS_ONLY, T(T_set_https_port2) } };
            fieldSelect(html, "httpport", T(T_set_https_port), gCfg.httpPortMode, OPTS(pm), hintMore(T_set_https_port_hint, T_set_https_port_hint_more).c_str());
            {   // the running certificate; a generated one: download (public, like in every handshake) and "generate new"
                HttpsStatus hs;
                httpsStatus(hs);
                if (hs.state != HTTPS_OFF) {
                    String d = httpsStatusText(hs);
                    if (hs.source == HTTPS_SOURCE_GENERATED || hs.state == HTTPS_GENERATE_FAILED) {
                        if (hs.source == HTTPS_SOURCE_GENERATED) {
                            d += "<br><button type='submit' form='hcaform'>"; d += T(T_set_https_download); d += "</button> ";
                        } else d += "<br>";
                        d += "<button type='submit' form='hgform'>"; d += T(T_set_https_regenerate); d += "</button>";
                    }
                    fieldReadonly(html, T(T_set_https_active), d, hs.source == HTTPS_SOURCE_GENERATED ? hintMore(T_set_https_generated_hint, T_set_https_generated_hint_more).c_str() : nullptr);
                }
            }
            HttpsPem pem;
            httpsPemLoad(pem);
            HttpsCertInfo info;
            if (pem.certLen && httpsCertInfo(pem.cert, pem.certLen, info)) {
                String d;
                appendEscaped(d, info.subject);
                d += " &middot; "; d += info.keyType;
                d += " &middot; "; d += TF(T_st_https_until, String(info.notAfter));
                if (info.expired) { d += " &middot; <b>"; d += T(T_set_https_expired); d += "</b>"; }
                fieldReadonly(html, T(T_set_https_info), d);
            }
            capture("httpscert", pem.cert);
            labelStart(html, T(T_set_https_cert), hintMore(T_set_https_cert_hint, T_set_https_cert_hint_more).c_str());
            html += "<textarea name='httpscert' rows='6' spellcheck='false' maxlength='"; html += (unsigned)HTTPS_CERT_MAX;
            html += "' placeholder='-----BEGIN CERTIFICATE-----'>";
            appendEscaped(html, pem.cert);
            html += "</textarea></label>";
            // the key is write-only like a password: never sent to the browser,
            // in a backup only with "include passwords and keys" (capture() checks)
            if (pem.keyLen) capture("httpskey", pem.key);
            labelStart(html, T(T_set_https_key), T(T_set_https_key_hint));
            html += "<span><textarea name='httpskey' rows='3' spellcheck='false' autocomplete='off' maxlength='"; html += (unsigned)HTTPS_KEY_MAX;
            html += "' placeholder='"; html += T(pem.keyLen ? T_set_pw_set : T_set_pw_not_set); html += "'></textarea>";
            if (pem.certLen || pem.keyLen) {
                html += "<span class='clear'><input type='checkbox' name='httpskey_clear'>"; html += T(T_set_https_remove); html += "</span>";
            }
            html += "</span></label>";
        }

        // Wi-Fi / web interface off: refused by handleSettingsPost() unless confirmed (radioOffCheck(), net_check.h);
        // folded, its own anchor #radiooff
        html += "<details class='fold' id='radiooff'><summary><h4>"; html += T(T_set_radio_off_title); html += "</h4></summary><div class='dim note'>";
        html += hintMore(T_set_radio_off_note, T_set_radio_off_note_more); html += "</div>";
        fieldCheck (html, "wifien",   T(T_set_wifi_enabled), gCfg.wifiEn, T(T_set_wifi_enabled_hint));
        fieldCheck (html, "webapien", T(T_set_webapi_enabled), gCfg.webApiEn, T(T_set_webapi_enabled_hint));
        labelStart (html, T(T_set_radio_off_confirm), nullptr);   // not a setting: never captured into a backup
        html += "<input type='checkbox' name='radiooffok' value='1'></label>";
        html += "</details></section>";

        html += "<h3>"; html += T(T_set_sg_update); html += "</h3>";
        sectionStart(html, T(T_set_firmware_update_check), false);
        fieldCheck (html, "updchk", T(T_set_check_daily_for_newer_firmware), gCfg.updateCheckEn,
                    T(T_set_shown_on_the_status_page));
        fieldText  (html, "updurl", T(T_set_version_list_url), gCfg.updateUrl, sizeof(gCfg.updateUrl) - 1,
                    T(T_set_tags_gitea_or_releases_github));
        fieldCheck (html, "updbeta", T(T_set_update_beta), gCfg.updateBeta, T(T_set_update_beta_hint));
        html += "</section>";

        {   // firmware upload (handleOtaDone / handleOtaChunk): its form after the settings form
            sectionStart(html, T(T_ota_title), false, nullptr, false);   // action, no settings: no live/restart tag
            html += "<div class='note'><small>"; html += hintMore(T_set_ota_hint, T_set_ota_hint_more); html += "</small></div>";
            { String v; appendEscaped(v, FIRMWARE_VERSION); html += "<p>"; html += TF(T_set_ota_installed, v); html += "</p>"; }
            char up[24] = "";
            bool test;
            wxUpdateAvailable(up, sizeof(up), &test);   // empty until a check ran (daily check or the button)
            if (up[0]) {   // the update check found a newer version: its notes, and "Install now" for a GitHub release (gh_update.h)
                char notes[GH_NOTES_LEN]; wxUpdateNotes(notes, sizeof(notes));
                char gh[24]; const bool offered = ghInstallOffered(gh, sizeof(gh));
                String u; appendEscaped(u, up);
                html += "<p><b>"; html += TF(T_set_ota_available, updateVersionHtml(up, test)); html += "</b>";
                if (notes[0]) { html += " &middot; <a href='"; html += notes; html += "' target='_blank' rel='noopener'>"; html += T(T_upd_notes); html += "</a>"; }
                if (offered && gCfg.webAdminPass[0]) {
                    html += " <button type='button' id='ghbtn' data-v='"; html += u; html += "' data-q='"; html += TF(T_set_ota_install_q, u); html += "'>";
                    html += T(T_set_ota_install); html += "</button></p><p><small>"; html += T(T_set_ota_install_hint); html += "</small>";
                }
                html += "</p>";
            }
            html += "<p><button type='button' id='ckbtn'>"; html += T(T_set_ota_check); html += "</button> <small class='dim'>"; html += T(T_set_ota_check_hint); html += "</small></p>";
            html += "<p><input type='file' name='firmware' form='oform' accept='.bin,application/octet-stream' required> "
                    "<button type='submit' form='oform' id='otabtn'>"; html += T(T_set_ota_upload); html += "</button></p>"
                    "<p><progress id='otaprog' max='100' value='0' hidden></progress> <span id='otamsg'></span></p><p id='otarc'></p>";
            html += "</section>";
        }
        html += "<h3>"; html += T(T_set_sg_backup); html += "</h3>";
        {   // backup / restore (handleSettingsBackup / handleSettingsRestore): own forms after the settings form
            sectionStart(html, T(T_set_bk_title), false);
            html += "<div class='note'><small>"; html += hintMore(T_set_bk_hint, T_set_bk_hint_more); html += "</small></div>";
            html += "<label class='chk'><input type='checkbox' id='bksec'><span>"; html += T(T_set_bk_secrets);
            html += "<small><b>"; html += T(T_set_bk_secrets_warn); html += "</b></small></span></label>"
                    "<p><a class='btn' id='bkdl' href='/api/settings/backup'>";
            html += T(T_set_bk_download); html += "</a></p><label>"; html += T(T_set_bk_restore);
            html += " <input type='file' id='bkfile' accept='.json,application/json'></label>";
            // the restore starts only after this in-page confirmation (no browser dialog), see the script below
            html += "<div id='bkconf' class='banner badb' hidden><p>"; html += T(T_set_bk_confirm); html += "</p><p><button type='button' id='bkgo'>";
            html += T(T_set_hb_restore_run); html += "</button> <button type='button' id='bkno'>"; html += T(T_set_bk_cancel);
            html += "</button></p></div><div id='bkerr' class='banner badb' hidden>"; html += T(T_ota_lost); html += "</div>";
            html += "</section>";
        }
        {   // history backup / restore (handleHistoryBackup / handleHistoryRestoreDone): form 'hbform'
            sectionStart(html, T(T_set_hb_title), false, nullptr, false);   // actions: no live/restart tag
            html += "<div class='note'><small>"; html += hintMore(T_set_hb_hint, T_set_hb_hint_more); html += "</small></div><p><a class='btn' href='/api/history/backup'>";
            html += T(T_set_hb_download); html += "</a></p><p><label>"; html += T(T_set_hb_restore);
            html += " <input type='file' name='history' form='hbform' accept='.uwhb,application/octet-stream' required></label> "
                    "<button type='submit' form='hbform' data-q='";
            html += T(T_set_hb_confirm); html += "'>"; html += T(T_set_hb_restore_run); html += "</button></p></section>";
        }
        html += "<h3>"; html += T(T_set_sg_maint); html += "</h3>";
        sectionStart(html, T(T_set_hardware), true);
        fieldReadonly(html, T(T_set_heltec_board), "Heltec WiFi LoRa 32 V4");
        liveField = true;
        fieldCheck (html, "lipoen", T(T_set_lipo_battery_measurement), gCfg.lipoEn, hintMore(T_set_lipo_battery_hint, T_set_lipo_battery_hint_more).c_str());
        liveField = false;
        fieldText  (html, "lipocut", T(T_set_lipo_cutoff), String(gCfg.lipoCutoffCv / 100.0f, 2), 4, hintMore(T_set_lipo_cutoff_hint, T_set_lipo_cutoff_hint_more).c_str(), "number");
        if (boardPcbAllowed()) fieldReadonly(html, T(T_set_pcb_revision), T(boardPcbFull() ? T_st_v4_full_detected : T_st_v4_light_detected));
        else fieldReadonly(html, T(T_set_pcb_revision), "&ndash;", T(T_set_wireless_build_only_pcb_inputs2));
        fieldSelect(html, "cpufreq",   T(T_set_cpu_frequency), gCfg.cpuFreqMhz, OPTS(cpuFreqs));
        fieldCheck (html, "debugmode", T(T_set_debug_mode), gCfg.debugMode, T(T_set_adds_diagnostic_fields_to_every));
        html += "</section>";
        sectionStart(html, T(T_wz_title), false);
        fieldReadonly(html, T(T_wz_title), String("<a class='btn' href='/setup'>") + T(T_wz_run) + "</a>", T(T_wz_run_hint));
        html += "</section>";
        {   // records (records.h) and chart history (history.h): buttons, each posts the
            // form 'rform' (POST /api/settings/reset) after a confirmation - no Save needed
            sectionStart(html, T(T_set_records), false, nullptr, false);   // actions: no live/restart tag
            html += "<p>";
            const struct { const char* what; TextId text; } acts[] = {
                { "records", T_set_rec_reset_periods }, { "recordsall", T_set_rec_reset_all }, { "history", T_set_hist_reset },
                { "rain", T_set_rain_reset }, { "sunshine", T_set_sun_reset }, { "aux", T_set_aux_reset } };
            for (const auto& a : acts) {
                if (!strcmp(a.what, "aux") && !ioFull()) continue;   // AUX pulse input: V4 Full only
                html += "<button type='submit' form='rform' name='what' value='"; html += a.what;
                html += "' data-q='"; html += T(T_set_reset_confirm); html += "'>";
                html += T(a.text); html += "</button> ";
            }
            html += "</p><p><small>"; html += T(T_set_rec_reset_hint); html += "</small></p></section>";
        }
        {   // the two resets (handleSystemReset, settings_reset.h): own forms after the settings form, typed confirmation
            sectionStart(html, T(T_set_reset_title), false, nullptr, false);   // actions: no live/restart tag
            labelStart(html, T(T_set_reset_settings), hintMore(T_set_reset_settings_hint, T_set_reset_settings_hint_more).c_str());
            html += "<span><input type='hidden' name='what' value='settings' form='xsform'>"
                    "<input name='confirm' form='xsform' size='7' autocomplete='off' placeholder='RESET'> "
                    "<button type='submit' form='xsform'>"; html += T(T_set_reset_settings_run); html += "</button></span></label>";
            labelStart(html, T(T_set_erase_all), hintMore(T_set_erase_all_hint, T_set_erase_all_hint_more).c_str());
            html += "<span><input type='hidden' name='what' value='everything' form='xeform'>"
                    "<input name='confirm' form='xeform' size='7' autocomplete='off' placeholder='ERASE'> "
                    "<button type='submit' form='xeform'>"; html += T(T_set_erase_all_run); html += "</button></span></label>";
            html += "</section>";
        }
        sectionStart(html, T(T_set_diagnostics), false);
        fieldReadonly(html, T(T_set_log), T(T_set_open_the_device_log));
        fieldText  (html, "syslog", T(T_set_syslog), gCfg.syslogHost, sizeof(gCfg.syslogHost) - 1,
                    hintMore(T_set_syslog_hint, T_set_syslog_hint_more).c_str());
        fieldReadonly(html, T(T_set_radio_trace), T(T_set_status_page_wireless_sensors_radio),
                      T(T_set_records_every_packet_the_receiver));
        {   // crash report (reset_history.h): the last crash, its core dump (admin download), a test crash
            const CrashSummary& c = resetHistory().lastCrash;
            size_t dumpAddr, dumpSize;
            String v = c.valid ? crashSummaryText(c) : String(T(T_set_crash_none));
            if (resetHistoryCoreDump(dumpAddr, dumpSize)) {
                v += " &middot; <a class='btn' href='/api/diag/coredump'>"; v += T(T_set_crash_dl); v += "</a> ("; v += (unsigned)(dumpSize / 1024); v += " KB)";
            }
            fieldReadonly(html, T(T_set_crash_report), v, hintMore(T_set_crash_dl_hint, T_set_crash_dl_hint_more).c_str());
            // the test: own form 'cform' after the settings form; typed confirmation, never a setting (not in a backup)
            labelStart(html, T(T_set_crash_test), T(T_set_crash_test_hint));
            html += "<div class='crow'><select name='kind' form='cform'><option value='panic'>"; html += T(T_set_crash_test_panic);
            html += "</option><option value='watchdog'>"; html += T(T_set_crash_test_hang);
            html += "</option></select> <input name='confirm' form='cform' size='7' autocomplete='off' placeholder='CRASH'> "
                    "<button type='submit' form='cform'>"; html += T(T_set_crash_test_run); html += "</button></div></label>";
        }
        html += "</section>";
        html += "</div>";
    }
    #undef OPTS

    // the save bar: sticks to the bottom of the window; "unsaved changes" + Discard once a field was edited (script below)
    if (page != SP_ALARMS || allPages) {
        html += "<div class='sbar' id='sbar' data-f='sform'><span class='unsaved'>"; html += T(T_set_unsaved);
        html += "</span><button type='button' class='discard'>"; html += T(T_set_discard);
        html += "</button><button type='submit' id='ssave'>"; html += T(T_set_save); html += "</button></div></form>";
    }
    // ======== Alarms ========
    // Its own <form id='aform'> (POST /api/alarms/save), not the settings form: from the one-page form of 4.0 (with ~350 fields
    // reassociated by form='aform' every keystroke cost the browsers' autofill 0.2-0.4 s, measured 2026-11-22).
    if (on(SP_ALARMS)) {
        html += "<div class='tab' id='alarms'><form id='aform' method='POST' action='/api/alarms/save?tab=alarms'>"
                "<input type='hidden' name='form' value='1'>";
        gFieldForm = "aform";
        renderAlarmsTab(html);
        gFieldForm = nullptr;
        html += "<div class='sbar' data-f='aform'><span class='unsaved'>"; html += T(T_set_unsaved);
        html += "</span><button type='button' class='discard'>"; html += T(T_set_discard);
        html += "</button><button type='submit'>"; html += T(T_set_save); html += "</button></div></form></div>";
    }
    html += "<form id='oform' method='POST' action='ota' enctype='multipart/form-data'></form>"
            "<form id='hbform' method='POST' action='/api/history/restore' enctype='multipart/form-data'></form>"
            "<form id='rform' method='POST' action='/api/settings/reset'></form>"
            "<form id='cform' method='POST' action='/api/diag/crash'></form>"
            "<form id='xsform' method='POST' action='/api/system/reset'></form>"
            "<form id='xeform' method='POST' action='/api/system/reset'></form>"
            "<form id='hgform' method='POST' action='/api/https/regenerate'></form>"
            "<form id='apcform' method='POST' action='/api/setupap/close'></form>"
            "<form id='hcaform' method='GET' action='/api/https/certificate'></form>"
            "<script>(function(){var d=document,cur='";
    html += SP_IDS[page];
    html += "',P={";   // a hash -> its page (settings_pages.h): the page ids and the anchors of the sections
    for (int p = 0; p < SP_COUNT; p++) { html += p ? "," : ""; html += SP_IDS[p]; html += ":'"; html += SP_IDS[p]; html += "'"; }
    for (const auto& a : SP_ALIASES) { html += ","; html += a.id; html += ":'"; html += SP_IDS[a.page]; html += "'"; }
    for (const SpAnchor& a : SP_ANCHORS) { html += ","; html += a.id; html += ":'"; html += SP_IDS[a.page]; html += "'"; }
    html += "};"
            "d.documentElement.className+=' js';"
            // the long part of a hint (details.more, data-m = its text id) is fetched when it is opened first
            "d.addEventListener('toggle',function(ev){var e=ev.target;if(!e.classList||!e.classList.contains('more')||!e.open||!e.dataset.m||e.dataset.l)return;e.dataset.l=1;"
            "fetch('/api/settings/hint?id='+e.dataset.m,{credentials:'same-origin'}).then(function(r){return r.ok?r.text():'';}).then(function(t){var s=d.createElement('span');s.innerHTML=t;e.appendChild(s);}).catch(function(){e.dataset.l='';});},true);"
            // a hash of another page (an old link /api/settings#values, a link to a section on another page) loads that page;
            // a section of this page is opened (its folds too) and scrolled to
            "function go(first){var h=location.hash.slice(1),p=P[h];if(!h||h==cur)return;"
            "if(p&&p!=cur){var u='/api/settings?tab='+p+(p==h?'':'#'+h);if(first)location.replace(u);else location.href=u;return;}"
            "var e=d.getElementById(h);if(!e)return;for(var x=e;x;x=x.parentElement)if(x.tagName=='DETAILS')x.open=true;"
            "var f=e.querySelector('details.fold');if(f)f.open=true;e.scrollIntoView();}"
            "window.addEventListener('hashchange',function(){go(false);});go(true);"
            // unsaved changes (Settings form and Alarms form): the bar says so and offers Discard, the tab gets a dot,
            // leaving or reloading the page asks first (a field of another form, e.g. the crash test, does not count)
            "var dirty={},leaving=false;"
            "function edited(e){var t=e.target,f=t&&t.form;if(!f||(f.id!='sform'&&f.id!='aform')||t.type=='file')return;"
            "dirty[f.id]=1;var b=d.querySelector('.sbar[data-f=\\''+f.id+'\\']');if(b)b.classList.add('dirty');"
            "d.querySelectorAll('.tabs a.on').forEach(function(a){a.classList.add('dirty');});}"
            "d.addEventListener('input',edited,true);d.addEventListener('change',edited,true);"
            "['sform','aform'].forEach(function(id){var f=d.getElementById(id);if(f)f.addEventListener('submit',function(){leaving=true;});});"
            "window.addEventListener('beforeunload',function(e){if(!leaving&&(dirty.sform||dirty.aform)){e.preventDefault();e.returnValue='';}});"
            // Discard: load the page anew under another URL, so no browser puts the edited values back
            "d.querySelectorAll('.sbar .discard').forEach(function(b){b.addEventListener('click',function(){leaving=true;"
            "location.replace('/api/settings?tab='+cur+'&r='+Date.now());});});"
            // "+ Add ...": reveals the next free slot (class fr, group data-g; rendered and posted all the time) or, for a list whose free slots
            // are only a <template class=frt data-g data-free="free indexes">, makes one from it: 9999 = the index, 10000 = the shown number,
            // 9998 = the button's data-gv; it goes before the template or, with data-into, into that element. wnAdded: hooks for the new element.
            "function tplOf(g){return d.querySelector('template.frt[data-g=\\''+g+'\\']');}"
            "function addState(b){var g=b.getAttribute('data-add'),t=tplOf(g);b.classList.toggle('nomore',!d.querySelector('.fr[data-g=\\''+g+'\\']')&&!(t&&t.getAttribute('data-free')));}"
            "function fromTpl(t,b){var fr=t&&t.getAttribute('data-free');if(!fr)return null;var a=fr.split(','),k=a.shift();t.setAttribute('data-free',a.join(','));"
            "var h=t.innerHTML.split('10000').join(+k+1).split('9999').join(k),gv=b.getAttribute('data-gv');if(gv!==null)h=h.split('9998').join(gv);"
            "var p=d.createElement('template');p.innerHTML=h;var e=p.content.firstElementChild,into=b.getAttribute('data-into');"
            "if(into){var c=d.getElementById(into);if(!c)return null;(c.tBodies&&c.tBodies[0]||c).appendChild(e);}else t.parentNode.insertBefore(e,t);"
            "(window.wnAdded||[]).forEach(function(f){f(e);});d.dispatchEvent(new Event('change'));return e;}"
            "d.querySelectorAll('button.addbtn').forEach(addState);"
            "d.addEventListener('click',function(ev){var b=ev.target.closest&&ev.target.closest('button.addbtn');if(!b)return;"
            "var g=b.getAttribute('data-add'),e=d.querySelector('.fr[data-g=\\''+g+'\\']');if(e)e.classList.remove('fr');else e=fromTpl(tplOf(g),b);if(!e)return;"
            "if(e.tagName=='DETAILS')e.open=true;var f=e.querySelector('input[type=text],input[type=number],input:not([type]),select,textarea');"
            "if(f)f.focus();d.querySelectorAll('button.addbtn').forEach(addState);});"
            // "Default mapping": the selects of an area (name prefix) back to their data-def; the change event marks the page as edited
            "d.querySelectorAll('button[data-defmap]').forEach(function(b){b.addEventListener('click',function(){"
            "var p=b.getAttribute('data-defmap').split(',');d.querySelectorAll('select[data-def]').forEach(function(s){"
            "var n=s.getAttribute('name')||'';if(!p.some(function(x){return n.indexOf(x)==0;}))return;"
            "s.value=s.getAttribute('data-def');s.dispatchEvent(new Event('change',{bubbles:true}));});});});"
            // custom series: the aggregation follows the value chosen (the value's default)
            "d.querySelectorAll('select[data-aggsync]').forEach(function(s){s.addEventListener('change',function(){"
            "var o=s.selectedOptions[0],a=d.querySelector('[name=\\''+s.getAttribute('data-aggsync')+'\\']');"
            "if(a&&o&&o.hasAttribute('data-agg'))a.value=o.getAttribute('data-agg');});});"
            // backup: secrets only when ticked; restore: the file's text, after the in-page confirmation, as the raw request body
            // (not one urlencoded field: no %-expansion, the limit is the body's); the answer page replaces this one
            "var bs=d.getElementById('bksec');if(bs)bs.addEventListener('change',function(){"
            "d.getElementById('bkdl').href='/api/settings/backup'+(bs.checked?'?secrets=1':'');});"
            "var bf=d.getElementById('bkfile');if(bf)bf.addEventListener('change',function(){var f=bf.files[0];if(!f)return;"
            "var r=new FileReader();r.onload=function(){var bx=d.getElementById('bkconf'),er=d.getElementById('bkerr');er.hidden=true;bx.hidden=false;"
            "d.getElementById('bkno').onclick=function(){bx.hidden=true;bf.value='';};"
            "d.getElementById('bkgo').onclick=function(){bx.hidden=true;bf.value='';"
            "fetch('/api/settings/restore?tab=system',{method:'POST',credentials:'same-origin',headers:{'Content-Type':'application/json'},body:r.result})"
            ".then(function(x){if(x.redirected){location.href=x.url;return;}return x.text().then(function(t){d.open();d.write(t);d.close();});})"
            ".catch(function(){er.hidden=false;});};};r.readAsText(f);});"
            // custom OLED screens: preview (handleDisplayPreview), drawn when the Display tab is opened,
            // 600 ms after the last input and with the button - at most one request at a time
            // (pvRun: a change during a request draws once more afterwards)
            "var pv=d.querySelectorAll('canvas.oledpv'),pvOn=false;"
            "function pvPaint(cv,h){if(h.length!=2048)return;var x=cv.getContext('2d'),im=x.createImageData(128,64),a=im.data;"
            "for(var p=0;p<8;p++)for(var c=0;c<128;c++){var v=parseInt(h.substr((p*128+c)*2,2),16);"
            "for(var t=0;t<8;t++){var o=((p*8+t)*128+c)*4,g=v>>t&1?255:0;a[o]=a[o+1]=a[o+2]=g;a[o+3]=255;}}"
            "x.putImageData(im,0,0);}"
            // "switch the display on" (handleDisplayWake): a tick for 3 s when the node took it
            "var dwb=d.getElementById('dwbtn');if(dwb)dwb.addEventListener('click',function(){"
            "fetch('/api/display/wake',{method:'POST',credentials:'same-origin'}).then(function(r){if(!r.ok)return;"
            "var k=d.getElementById('dwok');k.hidden=false;setTimeout(function(){k.hidden=true;},3000);});});"
            // screensaver preview: 24 frames over the takeover, one request at a time, fixed seed
            "var svb=d.getElementById('svbtn'),svc=d.getElementById('svpv'),svRun=false;"
            "if(svb)svb.addEventListener('click',function(){if(svRun)return;svRun=true;var f=d.getElementById('sform').elements,"
            "seed=String(Math.floor(Math.random()*4e9)),dur=parseInt(f['svsec'].value)||8,i=0;"
            "function nx(){if(i>=24){svRun=false;return;}var b=new URLSearchParams();b.append('m',f['svmode'].value);b.append('seed',seed);"
            "b.append('dur',dur);b.append('t',Math.round(i*dur*1000/24));i++;"
            "fetch('/api/display/saver',{method:'POST',body:b,credentials:'same-origin'}).then(function(r){return r.ok?r.text():'';})"
            ".then(function(h){pvPaint(svc,h);setTimeout(nx,Math.max(0,dur*1000/24-120));}).catch(function(){svRun=false;});}nx();});"
            "function pvDraw(cv){var k=cv.getAttribute('data-k'),f=d.getElementById('sform').elements,b=new URLSearchParams();"
            "b.append('m',f['dc'+k+'m'].value);b.append('t',f['dc'+k+'t'].value);"
            "for(var j=0;j<5;j++)b.append('l'+j,f['dc'+k+'l'+j].value);"
            "return fetch('/api/display/preview',{method:'POST',body:b,credentials:'same-origin'}).then(function(r){return r.ok?r.text():'';})"
            ".then(function(h){pvPaint(cv,h);}).catch(function(){});}"
            "var pvBusy=false,pvWant={};"
            "function pvRun(cv){pvWant[cv.getAttribute('data-k')]=cv;if(pvBusy)return;var k=Object.keys(pvWant)[0];if(k===undefined)return;"
            "var c=pvWant[k];delete pvWant[k];pvBusy=true;pvDraw(c).then(function(){pvBusy=false;var n=Object.keys(pvWant)[0];if(n!==undefined)pvRun(pvWant[n]);});}"
            "function pvAll(){if(pvOn||!pv.length||!pv[0].offsetParent)return;pvOn=true;pv.forEach(function(cv){pvRun(cv);});}"
            "pv.forEach(function(cv){var k=cv.getAttribute('data-k'),f=d.getElementById('sform').elements,tm;"
            "['m','t','l0','l1','l2','l3','l4'].forEach(function(s){var e=f['dc'+k+s];if(!e)return;"
            "['input','change'].forEach(function(ev){e.addEventListener(ev,function(){clearTimeout(tm);tm=setTimeout(function(){pvRun(cv);},600);});});});});"
            "d.querySelectorAll('button[data-pv]').forEach(function(b){b.addEventListener('click',function(){"
            "var cv=d.querySelector('canvas.oledpv[data-k=\"'+b.getAttribute('data-pv')+'\"]');if(cv)pvRun(cv);});});"
            // placeholder lists (placeholderBox): last focused matching field per box; loaded when opened
            "d.querySelectorAll('details.phb').forEach(function(bx){var re=new RegExp(bx.getAttribute('data-f')),last=null,L=bx.querySelector('.phl'),raw=bx.getAttribute('data-ctx')=='formula';"
            "d.addEventListener('focusin',function(e){var t=e.target;if(t&&t.name&&re.test(t.name))last=t;});"
            "function ins(n){var t=last;if(!t){d.querySelectorAll('input,textarea').forEach(function(x){if(!t&&x.name&&re.test(x.name)&&x.offsetParent)t=x;});}if(!t)return;"
            "var s=raw?n:'{'+n+'}',a=t.selectionStart==null?t.value.length:t.selectionStart,b=t.selectionEnd==null?a:t.selectionEnd;"
            "t.value=t.value.slice(0,a)+s+t.value.slice(b);t.focus();t.setSelectionRange(a+s.length,a+s.length);"
            "t.dispatchEvent(new Event('input',{bubbles:true}));}"
            "bx.addEventListener('toggle',function(){if(!bx.open)return;L.textContent='\u2026';"
            "fetch('/api/placeholders?for='+bx.getAttribute('data-ctx'),{credentials:'same-origin',cache:'no-store'}).then(function(r){return r.ok?r.json():null;})"
            // in columns (CSS .phl): a group's heading and its first entry form one block, so a heading never ends a column
            ".then(function(j){L.textContent='';if(!j)return;var grp=null,blk=null;"
            "j.items.forEach(function(e){var g=e.s||'';if(g!==grp){grp=g;if(g){blk=d.createElement('div');blk.className='phr';var h=d.createElement('div');h.className='dim phh';h.textContent=g;blk.appendChild(h);L.appendChild(blk);}}"
            "var r=d.createElement('div'),b=d.createElement('button');r.className='phr';b.type='button';b.className='sb';b.textContent=raw?e.n:'{'+e.n+'}';"
            "b.addEventListener('click',function(){ins(e.i||e.n);});r.appendChild(b);if(e.v)r.appendChild(d.createTextNode(' '+e.v+(e.u?' '+e.u:'')));(blk||L).appendChild(r);blk=null;});"
            "if(j.event){var w=d.createElement('div'),h=d.createElement('div');w.className='phe';h.className='dim phh';h.textContent=bx.getAttribute('data-ev')||'';w.appendChild(h);"
            "j.event.forEach(function(n){var b=d.createElement('button');b.type='button';b.className='sb';b.textContent='{'+n+'}';"
            "b.addEventListener('click',function(){ins(n);});w.appendChild(b);});L.appendChild(w);}"
            "}).catch(function(){L.textContent='';});});});"
            "pvAll();";
    // firmware upload with a progress bar (XHR); without XHR / FormData the
    // form is posted normally and the node answers with a page
    html += "var O={up:"; jsString(html, T(T_ota_uploading)); html += ",rs:"; jsString(html, T(T_ota_restart_in));
    html += ",lost:"; jsString(html, T(T_ota_lost));
    html += ",rc:"; jsString(html, T(T_ota_reconnect)); html += ",ok:"; jsString(html, T(T_ota_ok));
    html += ",dl:"; jsString(html, T(T_ota_downloading)); html += ",pr:"; jsString(html, T(T_ota_preparing)); html += "};";
    // "Install now" (gh_update.h): POST starts it, GET is polled for the progress;
    // the node restarts a few seconds after state 3 (done)
    // confirmation in the page instead of confirm() (a browser dialog blocks the page and some browsers suppress it): a button
    // with data-q shows the question and its own label as the yes button under its paragraph; yes clicks the button again
    // (a submit keeps its name / value), the form's checks (a required file) first
    html += "var cqNo="; jsString(html, T(T_set_bk_cancel)); html += ";"
            "function cq(el,go){var b=d.getElementById('cqbox');if(b)b.remove();b=d.createElement('div');b.id='cqbox';b.className='banner badb';"
            "var q=d.createElement('p');q.textContent=el.dataset.q;var r=d.createElement('p'),y=d.createElement('button'),n=d.createElement('button');"
            "y.type=n.type='button';y.textContent=el.textContent;n.textContent=cqNo;r.append(y,' ',n);b.append(q,r);"
            "(el.closest('p')||el).after(b);n.onclick=function(){b.remove();};y.onclick=function(){b.remove();go();};y.focus();}"
            "d.querySelectorAll('button[data-q]').forEach(function(el){if(el.id=='ghbtn')return;el.addEventListener('click',function(e){"
            "if(el.dataset.ok){delete el.dataset.ok;return;}e.preventDefault();if(el.form&&!el.form.reportValidity())return;"
            "cq(el,function(){el.dataset.ok=1;el.click();});});});";
    html += "var gb=d.getElementById('ghbtn');if(gb&&window.fetch)gb.addEventListener('click',function(){cq(gb,function(){"
            "var p=d.getElementById('otaprog'),m=d.getElementById('otamsg'),last=0;gb.disabled=true;window.wnBusy=1;"
            "function fail(t){m.textContent=t;gb.disabled=false;p.hidden=true;window.wnBusy=0;}"
            "function done(){m.textContent=O.ok;d.getElementById('otarc').innerHTML=O.rc;var n=40,t=setInterval(function(){"
            "m.textContent=O.ok+' '+O.rs.replace('{0}',n);if(--n<0){clearInterval(t);location.href='/status';}},1000);}"
            "function poll(){fetch('ota/github',{cache:'no-store'}).then(function(r){return r.json();}).then(function(j){"
            "if(j.state==1){if(j.total){last=Math.round(j.done*100/j.total);p.hidden=false;p.value=last;m.textContent=O.dl.replace('{0}',last);}"
            "else m.textContent=O.pr;setTimeout(poll,1000);}else if(j.state==3)done();else fail(j.msg);"
            "}).catch(function(){if(last>=100)done();else fail(O.lost);});}"
            "m.textContent=O.pr;fetch('ota/github',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},"
            "body:'v='+encodeURIComponent(gb.dataset.v)}).then(function(r){return r.text().then(function(t){if(r.ok)poll();else fail(t);});})"
            ".catch(function(){fail(O.lost);});});});";
    // "Check for updates now": POST asks the upload task once (also with the daily check off), GET /api/ota/check is polled;
    // a newer version reloads the page (it then offers "Install now") unless the form has unsaved changes
    html += "var ck=d.getElementById('ckbtn');if(ck&&window.fetch)ck.addEventListener('click',function(){"
            "var m=d.getElementById('otamsg');ck.disabled=true;m.textContent=";
    jsString(html, T(T_set_ota_checking));
    html += ";function end(t){m.textContent=t;ck.disabled=false;}"
            "function poll(n){fetch('ota/check',{cache:'no-store'}).then(function(r){return r.json();}).then(function(j){"
            "if(j.busy&&n<60){setTimeout(function(){poll(n+1);},1000);return;}"
            "if(j.newer&&!d.querySelector('.sbar.dirty'))location.reload();else end(j.text);"
            "}).catch(function(){end('?');});}"
            "fetch('ota/check',{method:'POST'}).then(function(r){if(r.ok)poll(0);else end('?');}).catch(function(){end('?');});});";
    html += "var of=d.getElementById('oform');if(of&&window.FormData&&window.XMLHttpRequest)of.addEventListener('submit',function(e){"
            "var fi=d.querySelector('input[form=oform]');if(!fi||!fi.files[0])return;e.preventDefault();"
            "var fd=new FormData();fd.append('firmware',fi.files[0]);"
            "var x=new XMLHttpRequest(),p=d.getElementById('otaprog'),m=d.getElementById('otamsg'),b=d.getElementById('otabtn');"
            "b.disabled=true;p.hidden=false;p.value=0;window.wnBusy=1;"
            "x.upload.onprogress=function(ev){if(ev.lengthComputable){var v=Math.round(ev.loaded*100/ev.total);p.value=v;m.textContent=O.up.replace('{0}',v);}};"
            "x.onload=function(){m.textContent=x.responseText;if(x.status==200){d.getElementById('otarc').innerHTML=O.rc;var n=30,t=setInterval(function(){"
            "m.textContent=x.responseText+' '+O.rs.replace('{0}',n);if(--n<0){clearInterval(t);location.href='/status';}},1000);}"
            "else{b.disabled=false;p.hidden=true;window.wnBusy=0;}};"
            "x.onerror=function(){m.textContent=O.lost;b.disabled=false;window.wnBusy=0;};"
            "x.open('POST','ota?js=1');x.send(fd);});"
            "})();</script></body></html>";
    settingsPageSizeLog(html);
    html.finish();
}

// ---------------------------------------------------------------------------
// Setup wizard (/setup, setup_wizard.h): eight short pages, each a form that
// posts its fields to POST /api/settings (wizard=1: back here instead of the
// settings page; restart fields are saved but applied by one restart at
// "Finish"). Step 6 reloads itself every 10 s to show new sensors, step 7
// (what is connected, read-only) every 5 s.
// ---------------------------------------------------------------------------
int  wizardNetChoice = -1;       // the network step's choice saved for the restart at "Finish" (0 Wi-Fi, 1 own AP, 2 none; -1 none made)
bool wizardRestartPending = false;   // a step saved a restart field (device name, MQTT, ...)

void wizardNav(HtmlOut& html, int step)
{
    // Next = submit; Back / Skip = plain links (nothing posted)
    html += "<p class='wzn'>";
    if (step > 1) { html += "<a href='/setup?step="; html += step - 1; html += "'>&larr; "; html += T(T_wz_back); html += "</a> "; }
    if (!wizardStepFields(step)[0]) {   // a read-only step (3, what is connected): nothing to save, just go on
        html += "<a class='btn' href='/setup?step="; html += step + 1; html += "'>"; html += T(T_wz_continue); html += " &rarr;</a></p>";
        return;
    }
    html += "<a href='/setup?step="; html += step + 1; html += "'>"; html += T(T_wz_skip); html += "</a> ";
    html += "<button type='submit'>"; html += T(T_wz_next); html += "</button></p>";
}

// candidates of a running auto search, short (wizard step 6)
void addAutoSearchRowsWizard(HtmlOut& html)
{
    const AutoSearch& as = rfAutoSearchState();
    const float thr = autoRssiThreshold(true);
    for (const AutoCand& c : as.c) {
        if (!c.id) continue;
        html += "<p class='dim'>"; html += TF(T_st_auto_cand_info, rfProtoName(c.proto), String(c.inWindow), String(AUTO_MIN_PACKETS),
                                             String(c.meanRssi(), 0));
        if (c.meanRssi() < thr) { html += " &middot; "; html += T(T_st_auto_weak); }
        html += "</p>";
    }
}

// A sensor's type in words a beginner knows (the brand on the box), not the radio data rate: wizard step 6
String wizardKindText(const RfSensorReading& r)
{
    if (r.model) return r.model;
    switch (r.proto) {
        case RF_PROTO_ITPLUS17:   return T(T_wz_ty_it17);
        case RF_PROTO_ITPLUS9:    return T(T_wz_ty_it9);
        case RF_PROTO_FINEOFFSET: return T(T_wz_ty_fo);
        case RF_PROTO_BRESSER:    return T(T_wz_ty_bresser);
        default:                  return rfKindText(r);
    }
}

// One toggle per row: "Mine" (the sensor gets a fixed number and its values) or "Not mine" (a neighbour's: hidden); the state it is in is
// filled. Each button posts its action to its own form (formId, rendered after the wizard's form: forms do not nest).
String wizardMineToggle(uint32_t id, const char* formId)
{
    const bool mine = rfStateOf(id) == RF_STATE_MINE;
    String f = "<span class='tg'><button class='sb";
    f += mine ? " on" : ""; f += "' form='"; f += formId; f += "' name='action' value='mine'>&#9733; "; f += T(T_wz_mine); f += "</button>";
    f += "<button class='sb' form='"; f += formId; f += "' name='action' value='hide'>&#10005; "; f += T(T_wz_not_mine); f += "</button></span>";
    return f;
}

// ids: the sensors listed (their quick-action forms follow the wizard's form); strongest signal first (most likely yours)
void wizardSensorRows(HtmlOut& html, uint32_t ids[RF_MAX_SENSORS], int& idCount)
{
    idCount = 0;
    struct Slot { int8_t idx; int16_t rssi; };
    Slot order[RF_MAX_SENSORS];
    int n = 0;
    {
        RfBox rBox; RfSensorReading& r = *rBox;
        for (int i = 0; i < RF_MAX_SENSORS; i++) {
            if (!rfRead(i, r)) continue;
            Slot sl{ (int8_t)i, (int16_t)lroundf(r.rssi) };
            int k = n++;
            while (k > 0 && order[k - 1].rssi < sl.rssi) { order[k] = order[k - 1]; k--; }   // insertion sort, strongest first
            order[k] = sl;
        }
    }
    const bool any = n > 0;
    html += "<table class='rft'>";
    RfBox rBox; RfSensorReading& r = *rBox;
    for (int o = 0; o < n; o++) {
        if (!rfRead(order[o].idx, r)) continue;
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)r.id);
        html += "<tr><td><b>"; html += wizardKindText(r); html += "</b> <span class='num dim'>"; html += id;
        uint32_t eco;
        if (r.proto == RF_PROTO_FINEOFFSET && rfEcowittId(r.id, eco)) {
            char e[8]; snprintf(e, sizeof(e), "%lX", (unsigned long)eco);
            html += TF(T_st_ecowitt_id, e);
        }
        html += "</span><br><small>" + String(r.rssi, 0) + " dBm (" + T(wizSignalGood(r.rssi) ? T_wz_sig_good : T_wz_sig_weak) + ") &middot; " +
                agoText(r.lastMs) + " &middot; " + rfValuesShort(r) + "</small>";
        // name (rf_names.h), saved with "Save and next"
        html += "<br><input name='rfname_"; html += id; html += "' maxlength='24' size='14' placeholder='";
        html += T(T_set_th_name); html += "' value='"; appendEscaped(html, rfNameOf(r.id)); html += "'></td><td>";
        char formId[12];
        quickActionFormId(r.id, formId);
        html += wizardMineToggle(r.id, formId);
        ids[idCount++] = r.id;
        html += "</td></tr>";
    }
    html += "</table>";
    if (!any) {
        html += "<p><b>";
        html += T(gCfg.rfProto == RF_PROTO_AUTO ? T_wz_searching : T_wz_waiting);
        html += "</b></p>";
    }
    if (rfSensorsDetectedProto()) {   // found by Auto (search): confirm, or search again (back to Auto)
        html += "<p>"; html += TF(T_wz_found_type, rfSensorTypeText(rfSensorsDetectedProto()));
        if (rfAutoLockedWeak()) { html += " &middot; <b>"; html += T(T_st_auto_weak); html += "</b>"; }
        html += " &mdash; "; html += T(T_wz_found_confirm);
        html += " <button class='sb' formaction='/api/settings?wstay=1' name='rfproto' value='"; html += RF_PROTO_AUTO; html += "'>";
        html += T(T_wz_search_again);
        html += "</button></p>";
    } else if (gCfg.rfProto == RF_PROTO_AUTO) {
        addAutoSearchRowsWizard(html);
    }
    const int hidden = rfHiddenInRange(millis());
    if (hidden) { html += "<p class='dim'>"; html += TF(T_st_hidden_in_range, String(hidden)); html += "</p>"; }
}

// Step 3, what is connected (read-only, posts nothing): the board, the PCB's wind / rain inputs with their live values, the DS18B20
// probes and I2C chips (the status page's board sensors box, with the read-error state), or the hint for a wireless station.
void wizardConnectedStep(HtmlOut& html)
{
    html += "<p>"; html += T(T_wz_connected_intro); html += "</p>";
    const bool pcb = boardPcbAllowed();
    const bool windListed = wizardInputListed(pcb, gCfg.windEn), rainListed = wizardInputListed(pcb, gCfg.rainEn);
    JsonDocument doc(psramJsonAllocator());
    buildJsonPayload(doc);
    if (pcb) {
        html += "<section><table>";
        addRow(html, T(T_st_board), String("Heltec WiFi LoRa 32 V4 &middot; ") + T(boardPcbFull() ? T_st_v4_full_detected : T_st_v4_light_detected));
        if (windListed) {
            addRow(html, T(T_st_wind_speed), String(doc["windSpeed"].as<float>(), 1) + " " + doc["windUnit"].as<const char*>());
            addRow(html, T(T_st_wind_direction), String(doc["windDirDeg"].as<int>()) + "&deg;" +
                   (doc["windDirText"].is<const char*>() ? " (" + trCompass(doc["windDirText"].as<const char*>()) + ")" : String()));
        } else addRow(html, T(T_set_wind_sensor_board), String("<span class='dim'>") + T(T_wz_input_off) + "</span>");
        if (rainListed) {
            bool dailyValid;
            const float dailyMm = wxDailyRainMm(dailyValid);
            addRow(html, T(T_st_rain_this_cycle), String(doc["rain"].as<float>(), 2) + " " + doc["rainUnit"].as<const char*>());
            addRow(html, T(T_st_rain_today), String(rainForOutput(dailyMm, gCfg), 2) + " " + rainUnitLabel(gCfg));
        } else addRow(html, T(T_set_rain_sensor_board), String("<span class='dim'>") + T(T_wz_input_off) + "</span>");
        html += "</table></section>";
    } else {
        int sda, scl;
        bool oldWiring;
        sensorsAirBus(sda, scl, oldWiring);
        html += "<p>"; html += TF(T_wz_no_board, String(boardPins().oneWire), String(sda), String(scl)); html += "</p>";
    }
    const size_t before = html.bytes();
    addBoardSensorsBox(html, doc);   // probes (incl. "found, read error"), I2C chips, the further I2C values; nothing found: no box
    if (wizardNothingConnected(windListed, rainListed, html.bytes() != before)) {
        html += "<p><b>"; html += T(T_wz_nothing_connected); html += "</b></p>";
    }
}

void renderWizard(int step, const String& message, int httpCode)
{
    step = wizardClampStep(step);
    std::unique_ptr<Config> lockedBuf = lockedConfigCopy();
    if (!lockedBuf) { server.send(503, "text/plain", "low memory"); return; }
    const Config& locked = *lockedBuf;
    uint32_t quickActionIds[RF_MAX_SENSORS];
    int quickActionCount = 0;
    // the dashboard sends a browser here only once per session and start (wizardAutoStart())
    char cookie[48];
    wizardCookieValue(wizardBootId(), cookie, sizeof(cookie));
    strlcat(cookie, "; Path=/; SameSite=Lax", sizeof(cookie));
    server.sendHeader("Set-Cookie", cookie);
    HtmlOut html(server, httpCode);
    pageStart(html, T(T_wz_title), "/setup", 0);
    // step 6: the sensor list reloads every 10 s - not while a name is being typed
    if (step == 6 || step == 7)   // step 7 has no input: it just reloads, faster (a probe being plugged in)
        html += step == 6 ? "<script>(function(){var dirty=false;document.addEventListener('input',function(){dirty=true;});"
                            "setInterval(function(){if(!dirty&&!document.querySelector('input:focus'))location.reload();},10000);})();</script>"
                          : "<script>setTimeout(function(){location.reload();},5000);</script>";
    html += "<style>.wzn{display:flex;gap:1rem;align-items:center;flex-wrap:wrap;justify-content:flex-end;}"
            ".wzn a{margin-right:auto;}.wzn a+a{margin-right:0;}details{margin:0.4rem 0;}summary{cursor:pointer;font-weight:600;}"
            "#lng{display:none}"   // the page's own (per-browser) language drop-down: in the wizard only the node's language (step 1)
            ".tg{display:inline-flex;white-space:nowrap}.tg .sb{margin:0;padding:0.3rem 0.6rem;font-size:0.85rem;background:none;color:var(--accent);border:1px solid var(--accent)}"
            ".tg .sb+.sb{border-left:0;border-radius:0 6px 6px 0}.tg .sb:first-child{border-radius:6px 0 0 6px}.tg .sb.on{background:var(--accent);color:#fff;font-weight:600}"
            ".sb.sec{background:none;color:var(--accent);border:1px solid var(--accent)}</style>";
    static const TextId titles[WIZ_STEPS] = { T_set_language, T_set_admin_password, T_wz_t_network, T_set_location, T_set_units, T_wz_t_station,
                                              T_wz_t_connected, T_wz_t_summary };
    html += "<p class='sub'>"; html += TF(T_wz_step, String(step), String(WIZ_STEPS)); html += " &middot; <b>";
    html += T(titles[step - 1]); html += "</b></p>";
    if (message.length()) { html += "<div class='banner badb'>"; html += message; html += "</div>"; }
    if (wizardOpenAccess(gCfg) && step < WIZ_PW_STEP) {
        html += "<div class='banner badb'>"; html += T(T_wz_open_warning); html += "</div>";
    }
    if (step == 3 || step == 4) wifiChangeBanner(html);   // the network step's test: still running or its result
    if (step == 4) { html += "<p class='dim'>"; html += T(T_wz_optional_note); html += "</p>"; }   // after password and network

    if (step < WIZ_STEPS) {
        html += "<form method='POST' action='/api/settings'><input type='hidden' name='form' value='1'>"
                "<input type='hidden' name='wizard' value='1'><input type='hidden' name='wstep' value='";
        html += step; html += "'><section>";
    }
    switch (step) {
        case 1: {
            html += "<p>"; html += T(T_wz_intro); html += "</p>";
            // preselected: the setting (Auto = follows the browser - the page is already in its language)
            renderLanguageField(html, T(T_set_language_hint_wiz));
            break;
        }
        case 2:
            html += "<p>"; html += T(gCfg.webAdminPass[0] ? T_wz_pw_set : T_wz_pw_intro); html += "</p>";
            renderAdminPasswordField(html, gCfg.webAdminPass[0] != 0);
            break;
        case 3: {   // network: an existing Wi-Fi, the own access point or none (LoRaWAN only); handled by handleSettingsPost (wnet)
            html += "<p>"; html += T(T_wz_net_intro); html += "</p>";
            const int cur = !gCfg.wifiEn ? 2 : gCfg.apMode == AP_ALWAYS ? 1 : 0;
            const Option nm[] = { { 0, T(T_wz_net_sta) }, { 1, T(T_wz_net_ap) }, { 2, T(T_wz_net_off) } };
            fieldSelect(html, "wnet", T(T_wz_net_mode), cur, nm, 3);
            {
                DepScope dep("wnet=0");
                // the networks in reach first (a tap fills in the name), then the name (typed by hand for a hidden one) and the password
                renderWifiScanList(html, true);
                renderWifiJoinFields(html, nullptr, wifiCurrentPassword().length() > 0);
                html += "<p class='dim' data-dep='wnet=0'>"; html += T(T_wz_net_join_hint); html += "</p>";
            }
            {
                DepScope dep("wnet=1");
                renderApNameFields(html, T(T_wz_net_ap_hint), T(T_set_ap_pass_hint));
            }
            html += "<p class='dim' data-dep='wnet=2'>"; html += T(T_wz_net_off_note); html += "</p>";

            break;
        }
        case 4:
            html += "<p>"; html += T(T_wz_location_intro); html += "</p>";
            renderDeviceNameField(html, T(T_wz_name_hint));
            renderLocationFields(html, locked, T(T_wz_altitude_hint));
            renderTimeZoneField(html, locked);
            // position: only where the browser allows it (secure context: https or localhost - mostly not on http://<ip>/);
            // time zone: browser zone -> POSIX TZ for the common zones
            html += "<p id='geo' style='display:none'><button type='button' class='sb' onclick='wzGeo()'>"; html += T(T_wz_geo);
            html += "</button> <span id='geom' class='dim'></span></p><p id='tzb' class='dim'></p>"
                    "<script>(function(){var f=document.forms[0];"
                    "if(window.isSecureContext&&navigator.geolocation)document.getElementById('geo').style.display='';"
                    "window.wzGeo=function(){navigator.geolocation.getCurrentPosition(function(p){f.lat.value=p.coords.latitude.toFixed(4);"
                    "f.lon.value=p.coords.longitude.toFixed(4);if(p.coords.altitude!=null&&f.altitude.value=='')f.altitude.value=Math.round(p.coords.altitude);},"
                    "function(){document.getElementById('geom').textContent=";
            jsString(html, T(T_wz_geo_fail));
            html += ";});};"
                    "var z='';try{z=Intl.DateTimeFormat().resolvedOptions().timeZone||'';}catch(e){}"
                    "var C='CET-1CEST,M3.5.0,M10.5.0/3',E='EET-2EEST,M3.5.0/3,M10.5.0/4',G='GMT0BST,M3.5.0/1,M10.5.0',"
                    "m={'Europe/Lisbon':'WET0WEST,M3.5.0/1,M10.5.0','Europe/London':G,'Europe/Dublin':'IST-1GMT0,M10.5.0,M3.5.0/1',"
                    "'Europe/Helsinki':E,'Europe/Athens':E,'Europe/Bucharest':E,'Europe/Sofia':E,'Europe/Kiev':E,'Europe/Kyiv':E,'Europe/Riga':E,"
                    "'Europe/Tallinn':E,'Europe/Vilnius':E,'America/New_York':'EST5EDT,M3.2.0,M11.1.0','America/Chicago':'CST6CDT,M3.2.0,M11.1.0',"
                    "'America/Denver':'MST7MDT,M3.2.0,M11.1.0','America/Phoenix':'MST7','America/Los_Angeles':'PST8PDT,M3.2.0,M11.1.0',"
                    "'America/Sao_Paulo':'<-03>3','Australia/Sydney':'AEST-10AEDT,M10.1.0,M4.1.0/3'};"
                    "var t=m[z]||(/^Europe\\/(Berlin|Vienna|Zurich|Paris|Madrid|Rome|Amsterdam|Brussels|Prague|Warsaw|Stockholm|Oslo|Copenhagen|Budapest|Luxembourg|Ljubljana|Zagreb|Bratislava|Belgrade|Monaco|Vaduz|Malta|Andorra)$/.test(z)?C:'');"
                    "if(z)document.getElementById('tzb').textContent=";
            jsString(html, T(T_wz_tz_browser));
            html += ".replace('{0}',z);if(t&&f.tz.value!=t&&f.tz.value==C&&t!=C){f.tz.value=t;if(window.tzSync)tzSync();}})();</script>";
            break;
        case 5: {
            html += "<p>"; html += T(T_wz_units_intro); html += "</p>";
            renderUnitFields(html);
            break;
        }
        case 6: {
            html += "<p>"; html += T(T_wz_station_intro); html += "</p>";
            // the band first: the sensor search below listens in it (rf_band.h)
            const Option bands[] = { { RF_BAND_EU868, T(T_set_rf_band_eu) }, { RF_BAND_US915, T(T_set_rf_band_us) }, { RF_BAND_AU921, T(T_set_rf_band_au) } };
            fieldSelect(html, "rfband", T(T_set_rf_band), gCfg.rfBand, bands, 3, hintMoreText(T(T_set_rf_band_hint), T(T_set_rf_band_hint_more)).c_str());
            if (!gCfg.rfEn) {
                html += "<p><b>"; html += T(T_wz_rf_off); html += "</b> <button name='rfen' value='1'>";
                html += T(T_wz_rf_on); html += "</button></p>";
            } else {
                wizardSensorRows(html, quickActionIds, quickActionCount);
                html += "<p><button name='rfen' value='0' class='sb sec'>"; html += T(T_wz_no_sensors); html += "</button></p>";
            }
            break;
        }
        case 7: wizardConnectedStep(html); break;
        default: {   // 8: summary
            html += "<section><table>";
            String v;
            addRow(html, T(T_set_language), uiLangToLang(gCfg.uiLang) >= 0 ? String(langCode((uint8_t)uiLangToLang(gCfg.uiLang))) : String(T(T_set_lang_auto)));
            const size_t mine = lsMineIdList().size();
            addRow(html, T(T_st_wireless_box), !gCfg.rfEn ? String(T(T_c_off)) : TF(T_wz_sum_mine, String((unsigned)mine)));
            v = String(); appendEscaped(v, gCfg.deviceName[0] ? gCfg.deviceName : "&ndash;");
            addRow(html, T(T_set_device_name), v);
            v = altitudeKnown(gCfg.altitudeM) ? String(gCfg.altitudeM) + " m" : String("<b>") + T(T_wz_sum_alt_unset) + "</b>";
            if (locked.latitude[0]) { v += " &middot; "; appendEscaped(v, locked.latitude); v += ", "; appendEscaped(v, locked.longitude); }
            addRow(html, T(T_set_location), v);
            v = String(); appendEscaped(v, tzLabelOf(locked.timeZone) ? tzLabelOf(locked.timeZone) : locked.timeZone);   // the zone's name (step 4), the POSIX text only for an own one
            addRow(html, T(T_wz_sum_tz), v);
            addRow(html, T(T_set_units), T(gCfg.unitSystem ? T_opt_imperial_f_in_inhg_mph : T_opt_metric_c_mm_hpa));
            addRow(html, T(T_set_admin_password), gCfg.webAdminPass[0] ? String(T(T_wz_sum_set)) : String("<b>") + T(T_wz_sum_not_set) + "</b>");
            v = String();
            if (wizardNetChoice == 2 || (wizardNetChoice < 0 && !gCfg.wifiEn)) v = T(T_wz_net_off);
            else if (wizardNetChoice == 1 || (wizardNetChoice < 0 && gCfg.apMode == AP_ALWAYS)) { String ss; char def[33]; uint8_t mac[6] = {};
                esp_read_mac(mac, ESP_MAC_WIFI_STA); apDefaultSsid(mac, def, sizeof(def));
                appendEscaped(ss, gCfg.apSsid[0] ? gCfg.apSsid : def); v = TF(T_wz_sum_net_ap, ss); }
            else { String ss; appendEscaped(ss, WiFi.SSID().c_str()); v = ss.length() ? TF(T_wz_sum_net_sta, ss) : String("&ndash;"); }
            addRow(html, T(T_wz_t_network), v);
            if (wifiIsConnected()) {   // where to open the node once the phone is back in the home network
                char host[HOSTNAME_MAX_LEN + 1];
                deviceHostname(host, sizeof(host));
                const String ip = WiFi.localIP().toString();
                v = "<a href='http://" + ip + "/'>http://" + ip + "/</a> &middot; http://" + String(host) + ".local/";
                addRow(html, T(T_wz_sum_addr), v);
            }
            html += "</table></section>";
            // the outputs are set up in Settings -> Outputs (credentials of other services: not in the open wizard)
            html += "<section><h4>"; html += T(T_wz_next_title); html += "</h4><p>"; html += T(T_wz_next_text); html += "</p><p>";
            {
                static const struct { TextId label; const char* anchor; } outs[] = {
                    { T_set_mqtt_home_assistant, "mqtt" }, { T_set_weather_networks, "wxnets" }, { T_set_loxone_udp, "loxone" }, { T_set_weewx, "weewx" } };
                for (size_t k = 0; k < sizeof(outs) / sizeof(outs[0]); k++) {
                    if (k) html += " &middot; ";
                    html += "<a href='/api/settings?tab=outputs#"; html += outs[k].anchor; html += "'>"; html += T(outs[k].label); html += "</a>";
                }
            }
            html += "</p></section>";
            if (wizardRestartPending) { html += "<div class='banner okb'>"; html += T(T_wz_restart_note); html += "</div>"; }
            html += "<form method='POST' action='/setup/done'><input type='hidden' name='action' value='finish'><p class='wzn'>"
                    "<a href='/setup?step=7'>&larr; "; html += T(T_wz_back); html += "</a><button type='submit'>";
            html += T(T_wz_finish); html += "</button></p></form>";
            html += "<p class='dim'>"; html += T(T_wz_links); html += " <a href='/'>"; html += T(T_c_dashboard);
            html += "</a> &middot; <a href='/status'>"; html += T(T_c_status); html += "</a> &middot; <a href='/api/settings'>";
            html += T(T_c_settings); html += "</a></p>";
            break;
        }
    }
    if (step < WIZ_STEPS) {
        html += "</section>";
        wizardNav(html, step);
        html += "</form>";
    }
    for (int i = 0; i < quickActionCount; i++) {   // step 6: the forms the sensor rows' buttons point to
        char formId[12];
        quickActionFormId(quickActionIds[i], formId);
        html += rfQuickActionFormStart(quickActionIds[i], "setup", formId);
        html += "</form>";
    }
    // closes the wizard for good (also "later": it can be started again in Settings -> System)
    html += "<form method='POST' action='/setup/done'><input type='hidden' name='action' value='dismiss'>"
            "<p class='dim'><button class='sb sec' type='submit'>"; html += T(T_wz_later); html += "</button> ";
    html += T(T_wz_later_hint); html += "</p></form></body></html>";
    html.finish();
}

// Policy at registration: POL_LANG | POL_HEAVY. The login stays here: the wizard's step decides which one.
void handleSetupPage()
{
    const int step = server.hasArg("step") ? server.arg("step").toInt() : 1;
    if (!requireWizardAuth(step)) return;
    renderWizard(step, "", 200);
}

// POST /setup/done: action=finish (end of the wizard) or dismiss ("later").
// Both set the setup-done flag; finish restarts once if a step saved a
// restart field.
// GET /api/wifi/scan (the wizard's network step, Settings -> Network): the Wi-Fi networks in reach. The first call starts an
// asynchronous scan and answers {"scanning":true}; the page asks again. The list is kept 30 s (a scan takes the access point
// off its channel for a moment): [{"ssid":..,"rssi":..,"open":bool}], strongest first, one entry per name, hidden ones left out.
// POST /api/setupap/close: closes the setup access point now (the way out besides PRG 3 s again, 10 min without use or a
// restart); back to the page it was sent from (back, a path of the node), else the status page.
void handleSetupApClose()
{
    apSetupClose("web page");
    String back = server.arg("back");
    if (!loginNextSafe(back.c_str())) back = "/status";
    server.sendHeader("Location", back);
    server.send(303);
}

// The setup access point is open: its close button. The status page has it in a form of its own; Settings -> System inside
// the settings form, so it belongs to the separate form apcform (renderSettingsPage).
void renderSetupApClose(HtmlOut& html, bool inSettings)
{
    if (!apSetupActive()) return;
    if (inSettings) { html += "<p><button type='submit' class='sb sec' form='apcform' name='back' value='/api/settings?tab=system'>"; html += T(T_set_setup_ap_close); html += "</button> <small class='dim'>"; html += T(T_set_setup_ap_close_hint); html += "</small></p>"; return; }
    html += "<form method='POST' action='/api/setupap/close' style='display:inline'><input type='hidden' name='back' value='/status'>"
            "<button type='submit' class='sb sec'>"; html += T(T_set_setup_ap_close); html += "</button></form>";
}

void handleWifiScan()
{
    static String cached;
    static uint32_t cachedMs = 0;
    if (cached.length() && millis() - cachedMs < 30000 && !server.hasArg("fresh")) { server.send(200, "application/json", cached); return; }
    const int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) { server.send(200, "application/json", "{\"scanning\":true}"); return; }
    if (n < 0) {   // none yet (or the last one failed): start one
        WiFi.scanNetworks(true, false);
        server.send(200, "application/json", "{\"scanning\":true}");
        return;
    }
    struct Net { String ssid; int rssi; bool open; };
    std::vector<Net> nets;
    for (int i = 0; i < n; i++) {
        const String ss = WiFi.SSID(i);
        if (!ss.length()) continue;
        const int rssi = WiFi.RSSI(i);
        const bool open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
        bool dup = false;
        for (auto& x : nets) if (x.ssid == ss) { if (rssi > x.rssi) { x.rssi = rssi; x.open = open; } dup = true; break; }
        if (!dup) nets.push_back({ ss, rssi, open });
    }
    WiFi.scanDelete();
    std::sort(nets.begin(), nets.end(), [](const Net& a, const Net& b) { return a.rssi > b.rssi; });
    String js = "[";
    for (size_t i = 0; i < nets.size() && i < 30; i++) {
        if (i) js += ',';
        js += "{\"ssid\":"; jsonEscapeInto(js, nets[i].ssid.c_str());
        js += ",\"rssi\":"; js += nets[i].rssi; js += ",\"open\":"; js += nets[i].open ? "true" : "false"; js += '}';
    }
    js += ']';
    cached = js;
    cachedMs = millis();
    server.send(200, "application/json", js);
}

// POST /setup/login: the wizard's password form (wizardLoginPage). Right password while the wizard is not finished: the
// wizard session cookie (wizSession), then on to the page asked for (only /setup... - no open redirect).
void handleSetupLogin()
{
    String next = server.arg("next");
    const bool onAp = gCfg.setupDone && gCfg.webAdminPass[0] && requestOnSetupAp();   // PRG on a set-up node: any page of the node
    if (onAp) {
        if (!loginNextSafe(next.c_str())) next = "/api/settings?tab=system";
        const int r = server.passwordFormLogin(server.arg("pw").c_str(), gCfg.webAdminPass);
        if (r < 0) { server.send(429, "text/plain; charset=utf-8", "429 Too Many Requests - too many wrong passwords, try again in a minute"); return; }
        if (r == 0) { server.send(401, "text/html; charset=utf-8", wizardLoginPage(next, true, true)); return; }
        apSessionWas = true;
        if (!apSession[0]) snprintf(apSession, sizeof(apSession), "wnAp=%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
        server.sendHeader("Set-Cookie", String(apSession) + "; Path=/; HttpOnly; SameSite=Strict");
        server.sendHeader("Location", next);
        server.send(303);
        return;
    }
    if (!next.startsWith("/setup") || next.startsWith("/setup/") || next.indexOf('\r') >= 0 || next.indexOf('\n') >= 0) next = "/setup";
    if (gCfg.setupDone || !gCfg.webAdminPass[0]) { server.sendHeader("Location", next); server.send(303); return; }
    const int r = server.passwordFormLogin(server.arg("pw").c_str(), gCfg.webAdminPass);
    if (r < 0) { server.send(429, "text/plain; charset=utf-8", "429 Too Many Requests - too many wrong passwords, try again in a minute"); return; }
    if (r == 0) { server.send(401, "text/html; charset=utf-8", wizardLoginPage(next, true)); return; }
    if (!wizSession[0]) snprintf(wizSession, sizeof(wizSession), "wnWiz=%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    server.sendHeader("Set-Cookie", String(wizSession) + "; Path=/; HttpOnly; SameSite=Strict");
    server.sendHeader("Location", next);
    server.send(303);
}

void handleSetupDone()
{
    gCfg.setupDone = 1;
    wizSession[0] = '\0';
    if (!saveConfigByUser(gCfg)) { renderWizard(WIZ_STEPS, T(T_set_save_failed), 500); return; }
    if (server.arg("action") == "finish" && wizardRestartPending) {
        HtmlOut html(server, 200);
        pageStart(html, T(T_wz_title), "/setup", 25, "/");
        html += "<div class='banner okb'>"; html += T(T_wz_restarting); html += "</div></body></html>";
        html.finish();
        dbgSerial.println("Setup wizard finished - restarting to apply the network/MQTT settings.");
        restartRequest("setup wizard finished", 1000);
        return;
    }
    server.sendHeader("Location", "/");
    server.send(303);
}

// Placeholders that have a value now, for the settings page's list
// (placeholderBox): for=display - as on a custom screen (device units, plus
// clock, date, ip, unit labels); upload / alarm - as in the custom uploads and
// alarm texts (metric, the cycle's wind); alarm also lists the event names
// (value at the time of the alarm). JSON {"items":[{"n","v","u"[,"s"]}],
// "event":[...]}; "s" = the wireless sensor's name or model + ID. Admin.
namespace {
struct PhOut { JsonArray items; bool display; const char* sensor; const char* name; };

const char* phUnit(uint8_t kind, const char* name, bool display)
{
    static char t[8];
    const char* f = strrchr(name, '_');
    const char* d = strrchr(name, '.');   // "x.hum": the humidity of a sensor
    if (!strcmp(name, "hum") || (f && !strcmp(f, "_hum")) || (d && !strcmp(d, ".hum"))) return "%";
    if (!display) {   // uploads / alarms: metric
        switch (kind) {
            case PK_TEMP:  return "\xC2\xB0" "C";
            case PK_SPEED: return "m/s";
            case PK_RAIN:  return "mm";
            case PK_RATE:  return "mm/h";
            case PK_PRESS: return "hPa";
            default:       return "";
        }
    }
    if (kind == PK_TEMP) { snprintf(t, sizeof(t), "%s", unitLabelOf(PK_TEMP, "", gCfg, true)); return t; }
    if (kind == PK_SPEED || kind == PK_RAIN || kind == PK_RATE || kind == PK_PRESS) return unitLabelOf((PhKind)kind, "", gCfg);
    return "";
}

void phAdd(PhOut& o, const char* name, const char* text, uint8_t kind)
{
    JsonObject e = o.items.add<JsonObject>();
    e["n"] = name;
    e["v"] = text;
    const char* u = phUnit(kind, name, o.display);
    if (*u) e["u"] = u;
    if (o.sensor) e["s"] = o.sensor;
}
} // namespace

void handlePlaceholders()
{
    const String forWhat = server.arg("for");
    const bool display = forWhat == "display";
    const bool formula = forWhat == "formula";   // computed sensors: sensor variables, sunalt, hour, functions
    JsonDocument doc(psramJsonAllocator());
    PhOut o{ doc["items"].to<JsonArray>(), display, nullptr, nullptr };
    std::unique_ptr<PhLive> live(display ? nullptr : new (std::nothrow) PhLive());
    if (!display) { if (!live) { server.send(503, "text/plain; charset=utf-8", "low memory"); return; } phLiveInit(*live, nullptr); }
    auto addAll = [&](const char* const* names, int n) {
        if (display) {
            oledPlaceholderValues(names, n, [](int i, const char* t, uint8_t k, void* a) {
                PhOut& x = *static_cast<PhOut*>(a); phAdd(x, x.name ? x.name : "", t, k); }, &o);
            return;
        }
        for (int i = 0; i < n; i++) {
            PhValue v;
            if (!phLiveLookup(names[i], v, live.get())) continue;
            char t[48];
            phFormat(v, nullptr, t, sizeof(t));
            phAdd(o, names[i], t, v.kind);
        }
    };
    // the display callback has no name: one call per name
    auto addEach = [&](const char* const* names, int n) {
        if (!display) { addAll(names, n); return; }
        for (int i = 0; i < n; i++) { o.name = names[i]; addAll(&names[i], 1); }
        o.name = nullptr;
    };
    if (formula) {
        auto addFormulaName = [&](const char* n) {
            const FormulaResult r = compCheck(n);
            char t[16] = "";
            if (r.err == FE_OK && r.has) snprintf(t, sizeof(t), "%.1f", r.value);
            phAdd(o, n, t, 0);
        };
        addFormulaName("sunalt");
        addFormulaName("hour");
        for (int i = 0; i < COMP_STATION_COUNT; i++) {
            char n[40];
            snprintf(n, sizeof(n), "%s.%s", COMP_STATION_NAME, COMP_STATION[i].key);
            addFormulaName(n);
        }
    } else addEach(PH_LIVE_NAMES, PH_LIVE_NAME_COUNT);
    if (display) addEach(OLED_PH_NAMES, OLED_PH_NAME_COUNT);
    for (int slot = 1; slot <= RF_MAX_SENSORS; slot++) {
        const int idx = rfSensorIndexForSlot(slot - 1);
        RfBox rBox; RfSensorReading& r = *rBox;
        if (!rfRead(idx, r)) continue;
        char label[48];
        const RfNameBuf nm = rfNameOf(r.id);
        if (nm && *nm) snprintf(label, sizeof(label), "%s", nm.s);
        else snprintf(label, sizeof(label), "%s %08lX", r.model ? r.model : "", (unsigned long)r.id);
        o.sensor = label;
        // a ★ sensor by its custom ID (names.h; saved in the stored form {@<internal ID>.<key>}); a received-only one
        // has no name a template can use
        LogicalSensor lsEntry;
        const int ls = lsGetBySourceId(r.id, lsEntry) ? 0 : -1;
        if (ls < 0) continue;
        char names[PH_RF_FIELD_COUNT][LS_CUSTOM_ID_MAX + 8];
        const char* ptrs[PH_RF_FIELD_COUNT];
        for (int f = 0; f < PH_RF_FIELD_COUNT; f++) {
            snprintf(names[f], sizeof(names[f]), "%s.%s", lsEntry.customId, phRfField(f));
            ptrs[f] = names[f];
        }
        addEach(ptrs, PH_RF_FIELD_COUNT);
        if (netSlotOfId(r.id) >= 0) {   // a network sensor: every number of its message, <custom ID>.<key>
            int vs[VP_PER_OWNER];
            const int nv = vpOwnerSlots(r.id, vs, VP_PER_OWNER);
            constexpr size_t NAME_LEN = LS_CUSTOM_ID_MAX + 2 + VP_KEY_LEN;
            std::unique_ptr<char[]> vn(new (std::nothrow) char[(size_t)VP_PER_OWNER * NAME_LEN]);   // 5.5 KB: not on the task stack
            std::unique_ptr<const char*[]> vp(new (std::nothrow) const char*[VP_PER_OWNER]);
            int m = 0;
            for (int k = 0; vn && vp && k < nv; k++) {
                char key[VP_KEY_LEN];
                if (!vpKeyOf(vs[k], key)) continue;
                snprintf(vn.get() + (size_t)m * NAME_LEN, NAME_LEN, "%s.%s", lsEntry.customId, key);
                vp[m] = vn.get() + (size_t)m * NAME_LEN;
                m++;
            }
            if (m) addEach(vp.get(), m);
        }
        o.sensor = nullptr;
    }
    {   // board sensors (board_sensors.h): {<probe id>.temp}, {<chip id>.temp} …
        char bn[BS_PROBES + 4 * AIR_CHIP_COUNT][BS_ID_MAX + 8];
        const char* bp[BS_PROBES + 4 * AIR_CHIP_COUNT];
        const int nb = phBoardNames(bn, BS_PROBES + 4 * AIR_CHIP_COUNT);
        for (int i = 0; i < nb; i++) bp[i] = bn[i];
        o.sensor = T(T_set_bs_title);
        addEach(bp, nb);
        o.sensor = nullptr;
    }
    if (formula) {   // the functions (formula.h): shown with their parameters, inserted up to the "("
        static const char* const fn[][2] = {
            { "min(a, b, …)", "min(" }, { "max(a, b, …)", "max(" }, { "avg(a, b, …)", "avg(" },
            { "abs(x)", "abs(" }, { "sqrt(x)", "sqrt(" }, { "exp(x)", "exp(" }, { "round(x, n)", "round(" }, { "clamp(x, lo, hi)", "clamp(" },
            { "valid(x)", "valid(" }, { "default(a, b, …)", "default(" }, { "isday(min, min)", "isday(" },
            { "dewpoint(t, rh)", "dewpoint(" }, { "rh_at(rh, t, t2)", "rh_at(" },
            { "wetbulb(t, rh)", "wetbulb(" }, { "wbgt(globe, t, rh)", "wbgt(" }, { "qnh(p, alt)", "qnh(" },
            { "convert(x, \"C\", \"F\")", "convert(" },
            { "if … then … elseif … else … endif", "if " } };
        for (const auto& f : fn) {
            JsonObject e = o.items.add<JsonObject>();
            e["n"] = f[0];
            e["i"] = f[1];
            e["s"] = T(T_cs_functions);
        }
    }
    if (forWhat == "alarm") {
        JsonArray ev = doc["event"].to<JsonArray>();
        for (const char* n : { "name", "value", "unit", "threshold", "state", "priority", "rule", "time", "sensor", "message" }) ev.add(n);
    }
    sendJsonDoc(doc, "placeholders");
}

// Preview of a custom OLED screen (settings page, Display tab): the posted,
// possibly unsaved fields (m layout, t title, l0-l4 lines) drawn off-screen
// with the current values - 2048 hex digits, the 1024 bytes of the SSD1306
// buffer (byte x + 128 * page, bit = row in the page). Admin + same origin,
// like the settings themselves. ~5 KB heap for a moment.
void handleDisplayPreview()
{
    std::unique_ptr<OledCustom> c(new (std::nothrow) OledCustom());
    std::unique_ptr<uint8_t[]>  px(new (std::nothrow) uint8_t[1024]);
    if (!c || !px) { server.send(503, "text/plain; charset=utf-8", "low memory"); return; }
    c->layout = server.arg("m").toInt() == OCL_BIG ? OCL_BIG : OCL_SMALL;
    oledCustomClean(server.arg("t").c_str(), c->title, sizeof(c->title));
    for (int j = 0; j < OLED_CUSTOM_LINES; j++) {
        char n[4] = { 'l', (char)('0' + j), '\0' };
        oledCustomClean(server.arg(n).c_str(), c->line[j], sizeof(c->line[j]));
    }
    if (!oledPreviewCustom(*c, px.get())) { server.send(503, "text/plain; charset=utf-8", "low memory"); return; }
    static const char hex[] = "0123456789abcdef";
    String out;
    if (!out.reserve(2048)) { server.send(503, "text/plain; charset=utf-8", "low memory"); return; }
    for (int i = 0; i < 1024; i++) { out += hex[px[i] >> 4]; out += hex[px[i] & 15]; }
    server.send(200, "text/plain", out);
}

// Preview of the screensaver (settings page, Display tab): frame t ms of a takeover of dur ms in mode
// (posted, possibly unsaved), with the current values; the same seed gives the same scene, so the page
// can ask for a series of frames. Same answer format as handleDisplayPreview.
void handleSaverPreview()
{
    std::unique_ptr<uint8_t[]> px(new (std::nothrow) uint8_t[1024]);
    if (!px) { server.send(503, "text/plain; charset=utf-8", "low memory"); return; }
    long mode = server.arg("m").toInt();
    if (mode < 1 || mode > 4) mode = 3;
    SaverInput in;
    if (mode == SV_FIGURE) oledSaverInput(in);
    const SaverScene sc = saverStart((uint8_t)mode, in, (uint32_t)strtoul(server.arg("seed").c_str(), nullptr, 10));
    long dur = server.arg("dur").toInt(); if (dur < 3 || dur > 30) dur = 8;
    long t = server.arg("t").toInt(); if (t < 0) t = 0;
    saverRender(sc, (uint32_t)t, (uint32_t)dur * 1000UL, px.get());
    static const char hex[] = "0123456789abcdef";
    String out;
    if (!out.reserve(2048)) { server.send(503, "text/plain; charset=utf-8", "low memory"); return; }
    for (int i = 0; i < 1024; i++) { out += hex[px[i] >> 4]; out += hex[px[i] & 15]; }
    server.send(200, "text/plain", out);
}

void handleSettingsGet()
{
    StackGuard stackGuard("settings page");
    renderSettings(server.hasArg("test") ? T(T_al_test_queued) : server.hasArg("saved") ? String(T(T_set_saved)) + chartAddedMessage(server.hasArg("chart") ? constrain((int)server.arg("chart").toInt(), 0, DASH_CHARTS_MAX - 1) : -1) : String(), false, 200);
}

// --- POST helpers. `rejected` collects the labels of invalid fields: they
// keep their stored value, everything else is still applied. ---

void addRejected(String& rejected, const char* label)
{
    if (rejected.length()) rejected += ", ";
    rejected += label;
}


// Settings restore (handleSettingsRestore): the uploaded backup's
// "settings" object stands in for the submitted form, so it goes through
// exactly the same checks as a manual save. Null = the HTTP request.
JsonObjectConst gFormOverride;
// A restore in progress (handleSettingsRestore): the backup's ★ sensor table
// (nullptr = keep the current one) is taken over by handleSettingsPost() only
// once its entry checks passed - a refused POST changes nothing at all.
struct PendingRestore {
    const JsonDocument* doc = nullptr;   // the file: its value sections (valueMeta, history, dashboard) are applied by takeBackupValues()
    const LogicalSensorTable* sensors = nullptr;
    bool accepted = false;   // handleSettingsPost() went past its entry checks
};
PendingRestore* gPendingRestore = nullptr;
bool formHas(const char* name) { return gFormOverride.isNull() ? server.hasArg(name) : !gFormOverride[name].isNull(); }
bool formHas(const String& name) { return formHas(name.c_str()); }
String formRaw(const char* name)
{
    if (gFormOverride.isNull()) return server.arg(name);
    JsonVariantConst v = gFormOverride[name];
    if (v.is<const char*>()) return v.as<const char*>();
    char b[32];
    backupValue(v, b, sizeof(b));   // a number or true / false typed into the file by hand
    return b;
}
String formRaw(const String& name) { return formRaw(name.c_str()); }

String formArg(const char* name)
{
    String v = formRaw(name);
    v.trim();
    return v;
}

// A refused dashboard for the "saved, except" list: the chart, the value by its name, why and what to do (dash_issue.cpp).
static void dashValueName(const char* ref, char* out, size_t len)
{
    HistMeta m;
    historyMetaOf(ref, nullptr, m);
    if (!m.ok) return;
    snprintf(out, len, m.sensor[0] ? "%s (%s)" : "%s", m.name, m.sensor);
}
static String dashIssueMsg(const DashIssue& is, const DashCfg& d)
{
    char text[400];
    dashIssueText(is, d, dashValueName, text, sizeof text);
    return text;
}

// A restore of a version-4 file: its "valueMeta", "history" and "dashboard" sections replace the stored lists (a section the file lacks
// leaves its list alone). The sensor table of the file is in place by now (handleSettingsPost()), so the internal IDs match; entries of
// unknown sensors are skipped and reported. In this order: the metadata (kinds decide what a recorded value may be), the recorded values
// (checked as a whole, refused as one), the charts (curves of values not recorded are dropped).
void recordTick(const char* ref, bool on, String& over);   // below, with the Values tab's ticks

void takeBackupValues(String& rejected)
{
    if (!gPendingRestore || !gPendingRestore->doc) return;
    JsonVariantConst in = gPendingRestore->doc->as<JsonVariantConst>();
    int skipped = 0, part = 0;
    String what;
    std::unique_ptr<LogicalSensorTable> sens(new (std::nothrow) LogicalSensorTable());
    if (!sens) return;
    lsSnapshotTable(*sens);
    if (in["valueMeta"].is<JsonArrayConst>()) {
        std::unique_ptr<ValueMetaTable> m(new (std::nothrow) ValueMetaTable());
        if (m && backupReadValueMeta(in["valueMeta"], *sens, *m, &part)) { vmReplace(*m); skipped += part; what += String(what.length() ? ", " : "") + "values: " + m->n; }
    }
    if (in["valueViews"].is<JsonArrayConst>()) {
        std::unique_ptr<ViewMetaTable> vm(new (std::nothrow) ViewMetaTable());
        if (vm && backupReadViewMeta(in["valueViews"], *sens, *vm, &part)) { vwmReplace(*vm); skipped += part; what += String(what.length() ? ", " : "") + "views: " + vm->n; }
    }
    std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
    if (h && in["history"].is<JsonArrayConst>() && backupReadHistory(in["history"], *sens, *h, &part)) {
        skipped += part;
        HcIssue issue;
        bool ok;
        { TablesGuard g; ok = hcCheck(*h, histBudget(), issue); }
        if (!ok) addRejected(rejected, (String(T(T_set_vm_history)) + ": " + issue.why).c_str());
        else {
            histCfgWrite(*h);
            what += String(what.length() ? ", " : "") + "recorded: " + h->n;
        }
    }
    if (in["dashboard"].is<JsonArrayConst>()) {
        std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
        std::unique_ptr<HistCfg> rec(new (std::nothrow) HistCfg());
        if (d && rec && backupReadDashboard(in["dashboard"], *sens, *d, &part)) {
            skipped += part;
            histCfgRead(*rec);
            skipped += dashPrune(*d, *rec);   // curves of values that are not recorded
            if (in["dashboardCards"].is<const char*>() && !dashCardsParse(in["dashboardCards"].as<const char*>(), *d)) skipped++;
            DashIssue is;
            bool ok;
            { TablesGuard g; ok = dashCheck(*d, *rec, is); }
            if (!ok) addRejected(rejected, dashIssueMsg(is, *d).c_str());
            else { dashCfgWrite(*d); what += String(what.length() ? ", " : "") + "charts: " + d->n; }
        }
    }
    if (in["records"].is<JsonArrayConst>()) {   // the values with records: the file's list replaces the ticks (the station's five stay)
        std::unique_ptr<char[][REC_REF_LEN]> refs(new (std::nothrow) char[REC_VALUES_MAX][REC_REF_LEN]);
        auto now = bigNew<RecStore>();   // ~4 KB in the PSRAM
        int nr = 0;
        if (refs && now && backupReadRecords(in["records"], *sens, refs.get(), nr, &part)) {
            skipped += part;
            recordsStoreSnapshot(*now);
            String over;
            for (int i = 0; i < now->n; i++) {
                bool keep = false;
                for (int k = 0; k < nr && !keep; k++) keep = !strcmp(refs[k], now->e[i].ref);
                if (!keep && !recLocked(now->e[i].ref)) recordTick(now->e[i].ref, false, over);
            }
            for (int k = 0; k < nr; k++) recordTick(refs[k], true, over);
            if (over.length()) addRejected(rejected, (TF(T_set_rec_over, String(REC_VALUES_MAX)) + " " + over).c_str());
            what += String(what.length() ? ", " : "") + "records: " + nr;
        }
    }
    if (skipped) what += String(what.length() ? ", " : "") + skipped + " skipped";
    if (what.length()) gRestoreReport += (gRestoreReport.length() ? " " : "") + what;
}

// The free WeeWX columns of the settings POST: the table and the rows' references before it.
struct WxFreeForm { WxFreeTable old, now; char oldRef[WX_FREE_ROWS][VR_TEXT_MAX]; };

// A column of the fixed WeeWX table (case-insensitive, as SQLite): a free row may not take its name.
bool wxIsFixedColumn(const char* name)
{
    for (uint8_t s = 0; s < WX_FIXED_FIELDS; s++) if (wxSlotWire(s) && !strcasecmp(wxSlotWire(s), name)) return true;
    return false;
}

// The free WeeWX columns of the settings POST (wxfn<n>, wxfr<n>; the values came as of11_free<n> with the other fields). A name that
// fails the check keeps the row's old name. A row whose name or value changed gets `since` = now (not before the newest record
// stored): the records before it go out without that column.
void takeWeewxFree(WxFreeForm& f, String& rejected)
{
    f.now = f.old;
    for (int k = 0; k < WX_FREE_ROWS; k++) {
        char n[12];
        snprintf(n, sizeof n, "wxfn%d", k + 1);
        if (formHas(n)) { String v = formArg(n); v.trim(); strlcpy(f.now.r[k].name, v.c_str(), sizeof f.now.r[k].name); }
        snprintf(n, sizeof n, "wxfr%d", k + 1);
        if (formHas(n)) { const int r = wxFreeRuleByKey(formArg(n).c_str()); if (r >= 0) f.now.r[k].rule = (uint8_t)r; }
    }
    bool bad[WX_FREE_ROWS] = {};
    for (int k = 0; k < WX_FREE_ROWS; k++) {
        const WxFreeNameCheck c = wxFreeNameCheck(f.now, k, wxIsFixedColumn);
        if (c == WFN_OK) continue;
        bad[k] = true;
        const String nm(f.now.r[k].name);
        addRejected(rejected, TF(c == WFN_SYNTAX ? T_of_free_bad_syntax : c == WFN_RESERVED ? T_of_free_reserved : c == WFN_FIXED ? T_of_free_fixed
                                 : T_of_free_dup, nm).c_str());
    }
    for (int k = 0; k < WX_FREE_ROWS; k++) if (bad[k]) strlcpy(f.now.r[k].name, f.old.r[k].name, sizeof f.now.r[k].name);
    int64_t now = 0;
    if (!epochNow(now)) now = 0;
    WeewxStatus st;
    weewxStatus(st);
    const uint32_t stamp = (uint32_t)now > st.newestTs ? (uint32_t)now : st.newestTs + 1;
    for (int k = 0; k < WX_FREE_ROWS; k++) {
        WxFreeRow& r = f.now.r[k];
        char ref[VR_TEXT_MAX];
        orefsRefOf(OFT_WEEWX, WX_FIXED_FIELDS + k, ref, sizeof ref);
        if (!r.name[0]) r.since = 0;
        else if (strcmp(r.name, f.old.r[k].name) || strcmp(ref, f.oldRef[k])) r.since = stamp;
    }
    if (memcmp(&f.now, &f.old, sizeof f.now)) weewxFreeSet(f.now);
}

// Saves the vo_ / vq_ fields of the form (the sensors' values that go to the outputs, and their quantity).
void takeValueMeta(String& rejected)
{
    for (int i = 0; i < server.args(); i++) {
        const String n = server.argName(i);
        if (!n.startsWith("vq_") || n.length() < 3 + LS_INTERNAL_ID_LEN + 2 || n[3 + LS_INTERNAL_ID_LEN] != '_') continue;
        const String id = n.substring(3, 3 + LS_INTERNAL_ID_LEN);
        const String key = n.substring(3 + LS_INTERNAL_ID_LEN + 1);
        const int q = vpQuantityByKey(server.arg(i).c_str());   // the quantity's key; an index is refused
        if (q < 0 || q >= VQ_COUNT) continue;
        const String on = String("vo_") + n.substring(3);
        LogicalSensor known;
        if (!lsGetByInternalId(id.c_str(), known)) continue;
        // the old output tick (a settings backup of an earlier build still carries it): the four legacy bits; the list no longer posts
        // it - the selection is made in the outputs (ob_ fields) - so the quantity alone is stored, the output bits stay
        const bool ok = formHas(on) ? vmSetNode(id.c_str(), key.c_str(), (uint8_t)q, formRaw(on) != "0" && formRaw(on).length())
                                    : vmSetQuantityNode(id.c_str(), key.c_str(), (uint8_t)q);
        if (!ok) addRejected(rejected, (String(T(T_set_vm_out)) + " " + key).c_str());
        // a network value's kind and the unit its messages use (vk_ / vu_, only posted for those values)
        const String kf = String("vk_") + n.substring(3), uf = String("vu_") + n.substring(3);
        if (formHas(kf.c_str()) || formHas(uf.c_str())) {
            const long kind = formHas(kf.c_str()) ? formRaw(kf.c_str()).toInt() : -1, unit = formHas(uf.c_str()) ? formRaw(uf.c_str()).toInt() : 0;
            const bool unitOk = unit >= UNIT_METRIC && unit <= UNIT_INHG && unitAllowed(VP_QUANTITIES[q].kind, (UnitId)unit);
            vmEdit([&](ValueMetaTable& t) {
                if (kind >= 0 && kind < VKIND_COUNT) vmSetKind(t, id.c_str(), key.c_str(), (uint8_t)kind);
                vmSetInUnit(t, id.c_str(), key.c_str(), unitOk ? (uint8_t)unit : (uint8_t)0);
            });
        }
    }
}

// Saves the corrections of the values (vf_<owner>_<key> factor, vd_<owner>_<key> offset; empty = 1 / 0): value x factor + offset, where the value enters.
// The offset is posted in the display units and stored metric (corr_units.h); the factor has no unit.
void takeCorrections(String& rejected)
{
    struct C { std::string iid, key; float f, o; };
    std::vector<C> list;
    bool bad = false;
    auto num = [](const String& s, float def, float& out) {
        String t = s; t.trim(); t.replace(',', '.');
        if (!t.length()) { out = def; return true; }
        char* e; out = strtof(t.c_str(), &e);
        return !*e && isfinite(out);
    };
    for (int i = 0; i < server.args(); i++) {
        const String n = server.argName(i);
        if (!n.startsWith("vf_") || n.length() < 3 + LS_INTERNAL_ID_LEN + 2 || n[3 + LS_INTERNAL_ID_LEN] != '_') continue;
        C c;
        c.iid = n.substring(3, 3 + LS_INTERNAL_ID_LEN).c_str(); c.key = n.substring(3 + LS_INTERNAL_ID_LEN + 1).c_str();
        const String of = String("vd_") + n.substring(3);
        if (!num(server.arg(i), 1.0f, c.f) || c.f == 0.0f || !num(of.length() && formHas(of.c_str()) ? formRaw(of.c_str()) : String(), 0.0f, c.o)) { bad = true; continue; }
        if (!corrDirAlign(c.key.c_str(), c.f, c.o)) { bad = true; continue; }   // a direction: alignment only (corr_units.h)
        {   // the offset was typed in the display units: store it metric (corr_units.h); the text the stored value renders as keeps the stored value
            String ot = of.length() && formHas(of.c_str()) ? formRaw(of.c_str()) : String();
            ot.trim(); ot.replace(',', '.');
            float cf0 = 1.0f, co0 = 0.0f;
            vmGetCorr(c.iid.c_str(), c.key.c_str(), cf0, co0);
            c.o = corrOffsetStore(vmQuantity(c.iid.c_str(), c.key.c_str()), c.o, ot.c_str(), co0, gCfg);
        }
        list.push_back(c);
    }
    if (list.empty() && !bad) return;
    vmEdit([&](ValueMetaTable& t) {
        for (const C& c : list) {
            LogicalSensor known;
            if (c.iid == VM_STATION || !lsGetByInternalId(c.iid.c_str(), known)) continue;   // the station has no correction (TODO 87)
            int at = vmFind(t, c.iid.c_str(), c.key.c_str());
            if (at >= 0 && t.e[at].corrF == c.f && t.e[at].corrO == c.o) continue;
            if (!vmSetCorr(t, c.iid.c_str(), c.key.c_str(), c.f, c.o)) bad = true;
        }
    });
    if (bad) addRejected(rejected, T(T_set_vm_corr));
}

// Saves the output selection (value_meta.h, out_names.h): the ob_<output>_<owner>_<key> fields of the trees in Settings -> Outputs (only
// the boxes the user changed are posted: "1" / "0"), and the button "Default mapping" of an output (obreset = the output's key), which
// returns that output to today's output and ignores the boxes posted for it.
void takeOutputBits(String& rejected)
{
    struct Field { int bit; bool on; std::string owner, key; };
    std::vector<Field> fields;
    uint16_t reset = 0;
    if (formHas("obreset")) { const int b = obByKey(formRaw("obreset").c_str()); if (b >= 0) reset = obMask((OutBit)b); }
    for (int i = 0; i < server.args(); i++) {
        Field f;
        if (!obParseField(server.argName(i).c_str(), f.bit, f.owner, f.key) || (reset & obMask((OutBit)f.bit))) continue;
        f.on = server.arg(i) != "0" && server.arg(i).length();
        fields.push_back(f);
    }
    if (!reset && fields.empty()) return;
    int refused = 0;
    if (reset) vwmResetOutNode(reset);
    vmEdit([&](ValueMetaTable& m) {
        if (reset) vmResetOut(m, reset);
        for (const Field& f : fields) {
            LogicalSensor known;
            const bool station = f.owner == VM_STATION;
            // "<key>.<view>" of a table sensor's value or a station base row: a view (view_meta.h); a named station row keeps its dotted key (value_meta.h)
            const size_t dot = f.key.rfind('.');
            // the station: "<base>.<view>" that is not a named row of its own (station.hum.max24h)
            const bool stView = station && dot != std::string::npos && stKeyIndex(f.key.c_str()) < 0;
            const ViewId view = (!station || stView) && dot != std::string::npos ? viewByName(f.key.c_str() + dot + 1) : VW_NONE;
            if (view != VW_NONE) {
                const std::string base = f.key.substr(0, dot);
                if (!vwmValid(f.owner.c_str(), base.c_str(), view) || !vwmSetBit(f.owner.c_str(), base.c_str(), view, (OutBit)f.bit, f.on)) refused++;
                continue;
            }
            if ((!station && !lsGetByInternalId(f.owner.c_str(), known)) || !vmSetOutBit(m, f.owner.c_str(), f.key.c_str(), (OutBit)f.bit, f.on)) refused++;
        }
    });
    if (refused) addRejected(rejected, T(T_set_vm_out));
}

// Saves the vh_ / va_ / vb_ fields of the form (the recorded values, step 4f): a ticked value is added or changed, an unticked
// one removed (the station's locked values stay). The whole list is checked (hcCheck: kinds, band, count, budget, locked set)
// and refused as one when it does not hold; curves of values no longer recorded leave the dashboard (dashPrune).
void takeHistory(String& rejected)
{
    bool any = false;
    for (int i = 0; i < server.args() && !any; i++) any = server.argName(i).startsWith("vh_");
    if (!any) return;
    std::unique_ptr<HistCfg> cfg(new (std::nothrow) HistCfg()), old(new (std::nothrow) HistCfg());
    if (!cfg || !old) return;
    histCfgRead(*old);
    *cfg = *old;
    for (int i = 0; i < server.args(); i++) {
        const String n = server.argName(i);
        if (!n.startsWith("vh_") || n.length() < 3 + LS_INTERNAL_ID_LEN + 2 || n[3 + LS_INTERNAL_ID_LEN] != '_') continue;
        const String id = n.substring(3, 3 + LS_INTERNAL_ID_LEN), key = n.substring(3 + LS_INTERNAL_ID_LEN + 1);
        char ref[HIST_REF_LEN];
        if (id == "station") snprintf(ref, sizeof ref, "station.%s", key.c_str());
        else snprintf(ref, sizeof ref, "@%s.%s", id.c_str(), key.c_str());
        const String tail = n.substring(3);
        const String on = formRaw(n);
        const bool want = on.length() && on != "0";
        const int row = hcFind(*cfg, ref);
        if (!want) {
            if (row < 0 || hcLocked(ref)) continue;
            for (int j = row; j + 1 < cfg->n; j++) cfg->v[j] = cfg->v[j + 1];
            cfg->v[--cfg->n] = HistValue();
            continue;
        }
        int at = row;
        if (at < 0) {
            if (cfg->n >= HIST_VALUES_MAX) { addRejected(rejected, (String(T(T_set_vm_history)) + " " + key).c_str()); continue; }
            at = cfg->n++;
            cfg->v[at] = HistValue();
            strlcpy(cfg->v[at].ref, ref, sizeof cfg->v[at].ref);
        }
        const String a = formArg((String("va_") + tail).c_str());
        const int ai = a.length() ? histAggByKey(a.c_str()) : (int)HAGG_DEFAULT;
        cfg->v[at].agg = ai >= 0 ? (uint8_t)ai : (uint8_t)HAGG_DEFAULT;
        const String b = formRaw((String("vb_") + tail).c_str());
        cfg->v[at].band = b.length() && b != "0" ? 1 : 0;
    }
    HcIssue issue;
    bool ok;
    { TablesGuard g; ok = hcCheck(*cfg, histBudget(), issue); }
    if (!ok) { addRejected(rejected, (String(T(T_set_vm_history)) + ": " + issue.why).c_str()); return; }
    if (!memcmp(cfg.get(), old.get(), sizeof(HistCfg))) return;
    histCfgWrite(*cfg);
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    if (d) {
        dashCfgRead(*d);
        if (dashPrune(*d, *cfg)) dashCfgWrite(*d);
    }
}

// Saves the sliding-window ticks of the Values tab (view_state.h): vw_<owner>_<key> = 1 / 0, posted only for the values whose box changed
// (owner = the internal ID or "station"). A value over the budget (or the count) stays off and is listed; unticked ones are dropped.
void takeViewTicks(String& rejected)
{
    struct Tick { std::string ref, key; bool on; };
    std::vector<Tick> ticks;
    for (int i = 0; i < server.args(); i++) {
        const String n = server.argName(i);
        if (!n.startsWith("vw_") || n.length() < 3 + 7 + 2 || n[3 + 7] != '_') continue;
        const String id = n.substring(3, 3 + 7), key = n.substring(3 + 7 + 1);
        Tick t;
        t.ref = (id == "station" ? std::string("station.") : std::string("@") + id.c_str() + ".") + key.c_str();
        t.key = key.c_str();
        const String v = server.arg(i);
        t.on = v.length() && v != "0";
        ticks.push_back(t);
    }
    if (ticks.empty()) return;
    std::unique_ptr<ViewCfg> cfg(new (std::nothrow) ViewCfg());
    if (!cfg) return;
    vwCfgRead(*cfg);
    String over;
    for (const Tick& t : ticks) {
        const int row = vwCfgFind(*cfg, t.ref.c_str());
        if (!t.on) {
            if (row < 0) continue;
            for (int j = row; j + 1 < cfg->n; j++) memcpy(cfg->ref[j], cfg->ref[j + 1], VW_REF_LEN);
            memset(cfg->ref[--cfg->n], 0, VW_REF_LEN);
            continue;
        }
        if (row >= 0 || t.ref.size() >= VW_REF_LEN) continue;
        uint32_t owner; char key[VP_KEY_LEN];
        if (!vwApiResolve(t.ref.c_str(), owner, key, sizeof key) || t.key != key) continue;   // a named station view is no base value
        if (cfg->n >= VW_MAX || (size_t)(cfg->n + 1) * vwCost() > vwBudget()) { if (over.length()) over += ", "; over += t.ref.c_str(); continue; }
        strlcpy(cfg->ref[cfg->n++], t.ref.c_str(), VW_REF_LEN);
    }
    vwCfgWrite(*cfg);
    if (over.length()) addRejected(rejected, (String(T(T_set_vw_over)) + " " + over).c_str());
}

// Saves the records ticks of the Values tab (records.h): vr_<owner>_<key> = 1 / 0, posted only for the values whose box changed (owner =
// the internal ID or "station"). Only a numeric measurement (kind measurement / wind speed) gets records; the station's five stay
// on; over REC_VALUES_MAX the value stays off and is listed. Unticked: the value's records are dropped.
// One tick: on / off; a value that cannot have records is left alone; over REC_VALUES_MAX its shown name goes to `over`.
void recordTick(const char* ref, bool on, String& over)
{
    if (!on) { recordsSetOn(ref, false); return; }
    HcInfo info;
    bool ok;
    { TablesGuard g; ok = hcResolveText(ref, info) && info.valid; }
    if (!ok || (info.kind != VKIND_MEASUREMENT && info.kind != VKIND_WIND_SPEED)) return;   // a counter / direction / text: no records
    if (recordsSetOn(ref, true)) return;
    char shown[VR_TEXT_MAX];
    if (!vrToShown(ref, shown, sizeof shown)) strlcpy(shown, ref, sizeof shown);   // "garten.temp", not the internal "@L3F9A2C.temp"
    if (over.length()) over += ", ";
    over += shown;
}

void takeRecordTicks(String& rejected)
{
    String over;
    for (int i = 0; i < server.args(); i++) {
        const String n = server.argName(i);
        if (!n.startsWith("vr_") || n.length() < 3 + 7 + 2 || n[3 + 7] != '_') continue;
        const String id = n.substring(3, 3 + 7), key = n.substring(3 + 7 + 1);
        const String ref = (id == "station" ? String("station.") : String("@") + id + ".") + key;
        const String v = server.arg(i);
        recordTick(ref.c_str(), v.length() && v != "0", over);
    }
    if (over.length()) addRejected(rejected, (TF(T_set_rec_over, String(REC_VALUES_MAX)) + " " + over).c_str());
}

bool isHex(const String& s, size_t len)
{
    if (s.length() != len) return false;
    for (size_t i = 0; i < len; i++) if (!isxdigit((unsigned char)s[i])) return false;
    return true;
}

// Plain text field; sets `changed` if the stored value differs.
// Only if the field is part of the request (a partial POST keeps the rest).
template <size_t N>
void storeText(char (&dst)[N], const char* name, bool& changed)
{
    if (!formHas(name)) return;
    String v = formArg(name);
    if (v.length() >= N) v.remove(N - 1);
    if (strcmp(dst, v.c_str()) != 0) { strlcpy(dst, v.c_str(), N); changed = true; }
}

// Write-only secret: empty keeps, "<name>_clear" (optional secrets) wipes.
enum class SecretClear : uint8_t { ALLOWED, NEVER };
template <size_t N>
void storeSecret(char (&dst)[N], const char* name, bool& changed, SecretClear clear = SecretClear::ALLOWED)
{
    String clearName = String(name) + "_clear";
    if (clear == SecretClear::ALLOWED && formHas(clearName)) {
        if (dst[0]) { dst[0] = '\0'; changed = true; }
        return;
    }
    String v = formRaw(name);   // not trimmed: spaces may be part of a password
    if (v.isEmpty()) return;
    if (v.length() >= N) v.remove(N - 1);
    if (strcmp(dst, v.c_str()) != 0) { strlcpy(dst, v.c_str(), N); changed = true; }
}

void storeInt(int& dst, const char* name, long minV, long maxV, const char* label, String& rejected, bool& changed)
{
    if (!formHas(name)) return;
    String v = formArg(name);
    char* end = nullptr;
    const long n = strtol(v.c_str(), &end, 10);   // the whole field a number: "12abc" / "abc" refused
    if (v.isEmpty() || *end != '\0' || n < minV || n > maxV) { addRejected(rejected, label); return; }
    if (dst != n) { dst = (int)n; changed = true; }
}

// Decimal-degree coordinate or empty (= not set).
template <size_t N>
void storeCoord(char (&dst)[N], const char* name, float limit, const char* label, String& rejected)
{
    if (!formHas(name)) return;
    char v[N];
    if (!coordParse(formArg(name).c_str(), limit, v, sizeof(v))) { addRejected(rejected, label); return; }   // also "49,88"
    strlcpy(dst, v, N);
}


// Settings -> Virtual sensors (vsensor.h, live): the switch and the power
// always; a slot only as a whole and only if valid; all slots only if the
// plan stays within the airtime budget.
void applyVirtualSensorForm(String& rejected)
{
    auto checked = [](const char* name) { String v = formRaw(name); return v.length() && v != "0"; };   // as in the POST
    VsSettingsCopy vs = vsSettingsCopy(), formSlots = vsSettingsCopy();   // 2 x 1.2 KB: heap (PSRAM), not this task's stack
    if (!vs || !formSlots) { addRejected(rejected, T(T_set_vs)); return; }
    bool dummy = false;
    vs->enabled = checked("vsen") ? 1 : 0;
    int v = vs->txPowerDbm;
    storeInt(v, "vsdbm", VS_DBM_MIN, VS_DBM_MAX, T(T_set_vs_dbm), rejected, dummy);
    if (v < vsMinDbmOnBoard()) v = vsMinDbmOnBoard();   // the V4's PA cannot go lower: stored as what is really sent
    vs->txPowerDbm = (int8_t)v;
    for (int i = 0; i < VS_SLOTS; i++) {
        char n[24];
        snprintf(n, sizeof(n), "vs%dt", i);
        if (!formHas(n)) continue;
        VsSlotCfg d;
        const long t = formArg(n).toInt();
        d.type = (uint8_t)(t > VS_OFF && t < VS_TYPE_COUNT ? t : VS_OFF);
        snprintf(n, sizeof(n), "vs%de", i);
        d.enabled = checked(n) ? 1 : 0;
        snprintf(n, sizeof(n), "vs%dc", i);
        const long ch = formHas(n) ? formArg(n).toInt() : 1;
        d.channel = (uint8_t)(ch >= 1 && ch <= 8 ? ch : 1);
        bool bad = false;
        for (int f = 0; f < VF_COUNT && d.type != VS_OFF; f++) {
            if (!(VS_TYPES[d.type].fields & (1u << f))) continue;
            snprintf(n, sizeof(n), "vs%d_%s", i, vsFieldKey((uint8_t)f));
            char typed[48];
            if (!vsCleanSrc(formArg(n).c_str(), typed, sizeof(typed))) { bad = true; continue; }
            if (!typed[0]) continue;
            const String use = oldNameUse(typed, true);   // "garten_temp", "rf3_hum", "ds1": refused with the current spelling
            if (use.length()) { noteOldName(typed, use.c_str()); bad = true; continue; }
            bool fit = true;   // a sensor's custom ID -> its internal ID ("garten.temp" -> "@L3F9A2C.temp")
            String st = phStore(String("{") + typed + "}", sizeof(typed) + 2, fit);
            if (st.startsWith("{") && st.endsWith("}")) st = st.substring(1, st.length() - 1);
            if (!fit || !vsCleanSrc(st.c_str(), d.src[f], VS_SRC_LEN)) bad = true;
        }
        if (bad) { addRejected(rejected, TF(T_set_vs_bad_value, String(i + 1)).c_str()); continue; }
        if (vsCheckSlot(d) != VS_CHECK_OK) { addRejected(rejected, TF(T_set_vs_bad_slot, String(i + 1)).c_str()); continue; }
        formSlots->slot[i] = d;
    }
    if (vsPlannedMsPerHour(formSlots->slot) > VS_PLAN_MAX_MS_PER_H) addRejected(rejected, T(T_set_vs_bad_budget));
    else for (int i = 0; i < VS_SLOTS; i++) vs->slot[i] = formSlots->slot[i];
    vsSettingsWrite(*vs);
}

// Slot i's "Network sensors" fields of the form (settings POST, restore, TTN
// "Test connection") into d (a zeroed slot). false = a field is invalid.
// A TTN slot's empty API key keeps the stored one (write-only secret).
bool netSlotFromForm(int i, NetSlotCfg& d)
{
    char n[24];
    auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "ns%d%s", i, x); return (const char*)n; };
    const long t = formArg(nm("t")).toInt();
    d.type = (uint8_t)(t > NET_OFF && t < NET_TYPE_COUNT ? t : NET_OFF);
    const long f = formArg(nm("f")).toInt();
    d.format = (uint8_t)(f >= 0 && f < NET_FMT_COUNT ? f : NET_FMT_JSON);
    bool bad = false;
    const long m = formHas(nm("m")) ? formArg(nm("m")).toInt() : NET_FRESH_MIN_DEFAULT;
    if (m < 1 || m > NET_FRESH_MIN_MAX) bad = true; else d.freshMin = (uint16_t)m;
    if (d.type == NET_LINK) {   // UWN-Link receive: link ID in addr, spreading factor in pollSec, key in ttn.apiKey (net_sensor.h)
        d.format = NET_FMT_LINK;
        const long sf = formHas(nm("ls")) ? formArg(nm("ls")).toInt() : UL_SF_DEFAULT;
        if (sf < UL_SF_MIN || sf > UL_SF_MAX) bad = true; else d.pollSec = (uint16_t)sf;
        String id = formArg(nm("la"));
        id.trim();
        uint32_t idv;
        if (id.length() && !ulParseLinkId(id.c_str(), idv)) bad = true;
        else { id.toUpperCase(); strlcpy(d.addr, id.c_str(), sizeof(d.addr)); }
        String key = formArg(nm("lk"));
        key.trim();
        if (key.isEmpty()) {
            NetGuard ng;
            if (gCfg.net[i].type == NET_LINK) strlcpy(d.ttn.apiKey, gCfg.net[i].ttn.apiKey, sizeof(d.ttn.apiKey));   // write-only: empty keeps the stored one
        } else if (!ulKeyValid(key.c_str())) bad = true;
        else strlcpy(d.ttn.apiKey, key.c_str(), sizeof(d.ttn.apiKey));
        return !bad;
    }
    const long p = formHas(nm("p")) ? formArg(nm("p")).toInt() : NET_POLL_SEC_DEFAULT;
    if (p < NET_POLL_SEC_MIN || p > NET_POLL_SEC_MAX) bad = true; else d.pollSec = (uint16_t)p;
    if (d.format == NET_FMT_TTN) {
        const long cl = formHas(nm("c")) ? formArg(nm("c")).toInt() : NET_TTN_EU1;
        if (cl < 0 || cl >= NET_TTN_CLUSTER_COUNT) bad = true; else d.ttn.cluster = (uint8_t)cl;
        String app = formArg(nm("app")), dev = formArg(nm("dev"));
        app.toLowerCase();
        dev.toLowerCase();
        if (!netTtnIdValid(app.c_str()) || !netTtnIdValid(dev.c_str())) bad = true;
        else { strlcpy(d.ttn.app, app.c_str(), sizeof(d.ttn.app)); strlcpy(d.ttn.dev, dev.c_str(), sizeof(d.ttn.dev)); }
        if (formHas(nm("lv"))) { const String lv = formRaw(nm("lv")); d.ttn.live = lv.length() && lv != "0"; }
        else d.ttn.live = 1;   // not in the form (a backup of before, the API): a new slot's default
        const String key = formArg(nm("k"));
        if (key.isEmpty()) {
            NetGuard ng;
            if (gCfg.net[i].format == NET_FMT_TTN) strlcpy(d.ttn.apiKey, gCfg.net[i].ttn.apiKey, sizeof(d.ttn.apiKey));
        } else if (!netTtnKeyValid(key.c_str())) bad = true;
        else strlcpy(d.ttn.apiKey, key.c_str(), sizeof(d.ttn.apiKey));
        if (d.type == NET_MQTT) bad = true;   // a REST source
        return !bad;
    }
    const String a = formArg(nm("a"));
    if (a.length() >= NET_ADDR_LEN) bad = true;
    else strlcpy(d.addr, a.c_str(), sizeof(d.addr));
    if (d.type == NET_REST && strncmp(d.addr, "http://", 7) && strncmp(d.addr, "https://", 8)) bad = true;
    if (!netSlotTopicsValid(d)) bad = true;   // MQTT: exact topics only
    if (d.type == NET_REST && netFormatMqttOnly(d.format)) bad = true;   // plain: MQTT only
    if (d.type == NET_REST && d.format == NET_FMT_ESPHOME && strncmp(d.addr, "http://", 7)) bad = true;   // ESPHome's web server has no TLS
    return !bad;
}

// /api/history?range=24h|7d|30d|1y[&end=<unix s>][&res=5m|1h|1d][&v=<ref>,<ref>...][&format=1]: history.cpp keeps three tiers
// (5 min / 1 h / days) and picks one, downsampled to at most HISTORY_MAX_POINTS points (history.h). The answer is one object
// per recorded value (`values[]`, history_json.h), streamed value by value so that 64 values over a year do not have to exist
// as one document. v= selects values (default: all). format=1: the flat fields of 4.0.x (while the migration exists).
void handleApiHistory()
{
    HistoryQuery q;
    const String range = server.arg("range"), end = server.arg("end"), res = server.arg("res");
    if (!historyParseQuery(range.c_str(), end.c_str(), res.c_str(), q)) {
        sendPublicApiHeaders();
        server.send(400, "text/plain", "end: unix seconds; res: 5m, 1h or 1d");
        return;
    }
    std::unique_ptr<char[]> sel(new (std::nothrow) char[HIST_VALUES_MAX * HIST_REF_LEN]);
    const char* ptrs[HIST_VALUES_MAX];
    int nSel = 0;
    const String v = server.arg("v");
    if (sel && v.length()) {
        for (int i = 0, from = 0; i <= (int)v.length() && nSel < HIST_VALUES_MAX; i++) {
            if (i < (int)v.length() && v[i] != ',') continue;
            if (i > from && i - from < HIST_REF_LEN) {
                char* dst = sel.get() + nSel * HIST_REF_LEN;
                memcpy(dst, v.c_str() + from, i - from); dst[i - from] = '\0';
                ptrs[nSel] = dst; nSel++;
            }
            from = i + 1;
        }
    }
    std::unique_ptr<HistSnapshot> snap(new (std::nothrow) HistSnapshot());
    std::unique_ptr<HistCfg> cfg(new (std::nothrow) HistCfg());
    if (!snap || !cfg || !historySnapshot(q, nSel ? ptrs : nullptr, nSel, *snap)) {
        sendPublicApiHeaders();
        server.send(500, "text/plain", "out of memory");
        return;
    }
    histCfgRead(*cfg);
    if (server.arg("format") == "1") {
        static JsonDocument doc(psramJsonAllocator());
        doc.clear();
        buildHistoryJsonV1(doc, q, *snap, cfg.get());
        historySnapshotFree(*snap);
        sendJsonDoc(doc, "history");
        return;
    }
    sendPublicApiHeaders();
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    ChunkedPrint out(server);
    {
        JsonDocument head;
        historyHeadJson(head, q, *snap);
        String s;
        serializeJson(head, s);
        s.remove(s.length() - 1);   // the closing brace: values follow
        out.print(s);
        out.print(",\"values\":[");
    }
    bool first = true;
    for (int k = 0; k < snap->n; k++) {
        JsonDocument doc(psramJsonAllocator());
        if (!historyValueJson(doc, *snap, k, cfg.get())) continue;
        if (!first) out.print(",");
        first = false;
        serializeJson(doc, out);
    }
    out.print("]}");
    out.flush();
    historySnapshotFree(*snap);
}

// GET /api/dashboard (history_json.h buildDashboardJson)
void handleApiDashboard()
{
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
    if (!d || !h) { server.send(500, "text/plain", "out of memory"); return; }
    dashCfgRead(*d);
    histCfgRead(*h);
    static JsonDocument doc(psramJsonAllocator());
    doc.clear();
    buildDashboardJson(doc, *d, *h);
    // lx per W/m2 for the Sun & UV card and the light chart's W/m2 axis (Values -> sunshine duration, parameter 70; absent = 126.7)
    if (gCfg.sunLuxFactor10 > 0) doc["luxPerWm2"] = gCfg.sunLuxFactor10 / 10.0f;
    sendJsonDoc(doc, "dashboard");
}

// POST /api/history/remove: value=<ref> (or the names of 4.0.x: temp, hum, press, wind, uv, battery, ds1..ds3), from, to
// (unix s), as form fields or a JSON object. The dashboard's "remove values" (mark a range of a chart): the value becomes "no
// value" in all three history tiers (history.h historyRemove()), the records of that quantity are rebuilt at the next cycle.
// Done right here in the web task: the history has its own mutex and the work is a few thousand ring entries; no local-time
// functions run on this task. station.rain is refused (the rain statistics live in other stores).
void handleHistoryRemove()
{
    String value = server.arg("value"), from = server.arg("from"), to = server.arg("to");
    if (value.isEmpty() && server.hasArg("plain")) {
        JsonDocument body;
        if (!deserializeJson(body, server.arg("plain"))) {
            value = body["value"] | "";
            from = body["from"].as<String>();
            to = body["to"].as<String>();
        }
    }
    auto bad = [](const char* why) { server.send(400, "application/json", String("{\"ok\":false,\"error\":\"") + why + "\"}"); };
    // the names of 4.0.x -> the refs ("wind" was speed, gust and direction together)
    const char* refs[4] = { nullptr, nullptr, nullptr, nullptr };
    char own[HIST_REF_LEN];
    char board[4][HIST_REF_LEN] = {};
    auto boardRef = [&](int bidx, const char* key, char* out) { lsWithTable([&](const LogicalSensorTable& t) { const int e = btFind(t, bidx); if (e >= 0) snprintf(out, HIST_REF_LEN, "@%s.%s", t[e].internalId, key); }); };
    if (value == "temp") refs[0] = "station.temp";
    else if (value == "hum") refs[0] = "station.hum";
    else if (value == "press") refs[0] = "station.qnh";
    else if (value == "wind") { refs[0] = "station.wind"; refs[1] = "station.gust"; refs[2] = "station.dir"; }
    else if (value == "uv") refs[0] = "station.uv";
    else if (value == "battery") { boardRef(btIndexOfPcb(BT_PCB_BATTERY), "volt", board[0]); refs[0] = board[0]; }
    else if (value.length() == 3 && value.startsWith("ds") && value[2] >= '1' && value[2] <= '3') { boardRef(btIndexOfProbe(value[2] - '1'), "temp", board[0]); refs[0] = board[0]; }
    else if (value.length() && value.length() < HIST_REF_LEN) { strlcpy(own, value.c_str(), sizeof own); refs[0] = own; }
    if (!refs[0] || !refs[0][0]) { bad("unknown value"); return; }
    for (int i = 0; i < 4 && refs[i]; i++) if (!strcmp(refs[i], "station.rain")) { bad("rain cannot be removed"); return; }
    char* r1 = nullptr;
    char* r2 = nullptr;
    const long long f = strtoll(from.c_str(), &r1, 10), t = strtoll(to.c_str(), &r2, 10);
    int64_t now;
    if (!epochNow(now)) { bad("no clock"); return; }
    if (from.isEmpty() || to.isEmpty() || *r1 || *r2 || f <= 0 || f >= t || t > now + 300 || t - f > 2LL * 366 * 86400) {
        bad("bad range");
        return;
    }
    int changed = 0;
    bool known = false;
    for (int i = 0; i < 4 && refs[i]; i++) {
        const int n = historyRemove(refs[i], f, t);
        if (n == -1) { bad("no clock"); return; }
        if (n < 0) continue;
        known = true;
        changed += n;
        recordsRebuildRequest(refs[i], f, t);   // the value's records (if it has any) follow at the next cycle
    }
    if (!known) { bad("unknown value"); return; }
    if (changed > 0) historySaveSoon();
    dbgSerial.printf("History: %s removed from %lld to %lld (%d entries changed).\n", value.c_str(), f, t, changed);
    server.send(200, "application/json", String("{\"ok\":true,\"changed\":") + changed + "}");
}

// Settings -> Outputs -> Dashboard (dash_cfg.h, step 4f): the charts of the dashboard, each a title, an optional group heading and up
// to six curves of recorded values with a colour. Everything else (axes, bars, band, zero) follows from the values. The page
// holds only the data: the recorded values once (DASHV) and the charts (DASHC) as JSON; the editor is built by a small script
// (one select element per curve would repeat the value list 144 times). Fields: dhn (marker, number of charts), dh<i>t /
// dh<i>g (title / group), dh<i>c<j> / dh<i>k<j> (curve ref / colour); dhdef = the default dashboard, dhnew = ref of a value to
// make a chart of (Values tab). A chart without a title or curves is dropped by the script.
// The values of the page as data (settings_vals.h): once per page, for the value list and the dashboard editor.
void renderValsData(HtmlOut& html)
{
    struct Sink : SvSink { HtmlOut& h; explicit Sink(HtmlOut& o) : h(o) {} void put(const char* s) override { h += s; } } sink(html);
    std::unique_ptr<HistCfg> hist(new (std::nothrow) HistCfg());
    if (!hist) return;
    histCfgRead(*hist);
    RecStore* rec = (RecStore*)bigAlloc(sizeof(RecStore));   // ~4 KB: PSRAM, not the web task's stack
    if (rec) { new (rec) RecStore(); recordsStoreSnapshot(*rec); }
    svRenderVals(sink, *hist, rec);
    free(rec);
    // the texts of the view selects (views_ui.h viewSelects: "none" and the window hint), on every page that has value selects
    char vwKb[12];
    snprintf(vwKb, sizeof vwKb, "%.1f", (double)vwCost() / 1024.0);
    html += "<script>var VIEWL={n:"; jsString(html, T(T_set_vw_none)); html += ",w:"; jsString(html, TF(T_set_vw_will, String(vwKb)).c_str()); html += "};</script>";
}

// The charts as JSON for the editor script: [[title, group, [[ref, colour], ...]], ...] (a title "@key" is a preset; the script shows its text).
void renderDashboardEditor(HtmlOut& html)
{
    sectionStart(html, T(T_set_dash_title), false, hintMore(T_set_dash_note, T_set_dash_note_more).c_str(), true, "dashboard");
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    if (!d) { html += "</section>"; return; }
    dashCfgRead(*d);
    String js;
    js.reserve(2000);
    js += "var DASHC=[";
    for (int i = 0; i < d->n; i++) {
        const DashChart& c = d->ch[i];
        if (i) js += ',';
        js += "["; jsonEscapeInto(js, c.title); js += ','; jsonEscapeInto(js, c.group); js += ",[";
        for (int j = 0; j < c.n; j++) {
            char col[8];
            dashColorText(c.c[j], col);
            if (j) js += ',';
            js += "["; jsonEscapeInto(js, c.c[j].ref); js += ",\""; js += col; js += "\"]";
        }
        js += "]]";
    }
    js += "];var DASHK=[";
    for (int i = 0; i < DASH_CARDS; i++) {
        const int k = d->cardOrder[i];
        if (i) js += ',';
        js += "['"; js += DASH_CARD_KEYS[k]; js += "',"; js += (d->cardOn >> k & 1) ? '1' : '0'; js += ']';
    }
    js += "];";
    html += "<h4>"; html += T(T_set_dash_cards); html += "</h4><p class='note'>"; html += T(T_set_dash_cards_note);
    html += "</p><div id='dashk'></div><p class='note' id='dashluxh'></p><div id='dashed'></div><p><button type='button' class='addbtn' id='dhaddc'>"; html += T(T_set_dash_add_chart);
    html += "</button> <button type='submit' class='sb' name='dhdef' value='1' data-q='"; html += T(T_set_dash_default_confirm); html += "'>";
    html += T(T_set_dash_default); html += "</button></p>";
    html += "<script>"; html += js;
    html += "document.addEventListener('DOMContentLoaded',function(){dashEditor({V:VALS,S:SENS,QU:QU,QN:QN,D:DASHC,K:DASHK,KL:{";
    static const struct { const char* key; TextId text; } CARDNAMES[] = {
        { "humidityPct", T_set_dash_p_humidity }, { "pressureQnh", T_set_dash_p_pressure_qnh }, { "windSpeed", T_set_dash_p_wind_chart },
        { "rainMm", T_set_dash_p_rain_amount }, { "uvIndex", T_set_dash_card_sunuv }, { "batteryVolt", T_set_dash_p_battery } };
    for (int i = 0; i < DASH_CARDS; i++) {
        if (i) html += ',';
        html += CARDNAMES[i].key; html += ':'; jsString(html, T(CARDNAMES[i].text));
    }
    html += "},P:[";
    bool firstP = true;
    for (const DashPreset* p = DASH_PRESETS; p < DASH_PRESETS + DASH_PRESETS_N; p++) {
        if (!firstP) html += ',';
        firstP = false;
        html += "['"; html += p->key; html += "',"; jsString(html, T(p->text)); html += ']';
    }
    html += "],L:{";
    static const struct { const char* k; TextId text; } LT[] = {
        { "n", T_set_dash_no_value }, { "a", T_set_dash_auto_title }, { "g", T_set_dash_group }, { "ac", T_set_dash_add_curve },
        { "x", T_set_dash_del }, { "u", T_set_up }, { "dn", T_set_down }, { "h", T_set_dash_hist_on }, { "hn", T_set_dash_cost },
        { "u3", T_set_dash_units3 }, { "s", T_set_dash_show }, { "p", T_set_dash_nopreview }, { "l", T_set_dash_left }, { "r", T_set_dash_right }, { "lux", T_set_dash_lux_unrecorded } };
    bool firstL = true;
    for (const auto& l : LT) {
        if (!firstL) html += ',';
        firstL = false;
        html += l.k; html += ':'; jsString(html, T(l.text));
    }
    html += "}});});</script>";
    html += "</section>";
}

// The dashboard fields of the form: the charts as sent (dhn, dh<i>t ...) are checked as a whole (dashCheck) and replace the
// stored ones, or the whole section is refused with the reason; dhdef = the default dashboard (mdDashboard) for the recorded
// values; dhnew = a chart for one value (Values tab: Create chart).
void applyDashForm(String& rejected)
{
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
    if (!d || !h) return;
    histCfgRead(*h);
    if (formHas("dhdef")) {
        lsWithTable([&](const LogicalSensorTable& t) { mdDashboard(*d, *h, t); });
        dashCfgWrite(*d);
        return;
    }
    if (formHas("dhnew")) {
        dashCfgRead(*d);
        const String ref = formArg("dhnew");
        HistMeta m;
        historyMetaOf(ref.c_str(), h.get(), m);
        if (!m.ok || hcFind(*h, ref.c_str()) < 0 || d->n >= DASH_CHARTS_MAX) { addRejected(rejected, T(T_set_dash_title)); return; }
        static const uint8_t PAL[6][3] = { { 0x3b, 0x82, 0xf6 }, { 0x22, 0xc5, 0x5e }, { 0xf5, 0x9e, 0x0b }, { 0xef, 0x44, 0x44 }, { 0xa8, 0x55, 0xf7 }, { 0x14, 0xb8, 0xa6 } };
        DashChart& c = d->ch[d->n];
        c = DashChart();
        strlcpy(c.title, m.name, sizeof c.title);
        c.n = 1;
        strlcpy(c.c[0].ref, ref.c_str(), sizeof c.c[0].ref);
        c.c[0].r = PAL[d->n % 6][0]; c.c[0].g = PAL[d->n % 6][1]; c.c[0].b = PAL[d->n % 6][2];
        d->n++;
        DashIssue is;
        bool ok;
        { TablesGuard g; ok = dashCheck(*d, *h, is); }
        if (ok) { dashCfgWrite(*d); gChartAdded = d->n - 1; } else addRejected(rejected, dashIssueMsg(is, *d).c_str());
        return;
    }
    if (!formHas("dhn")) return;
    const int n = formArg("dhn").toInt();
    if (n < 0 || n > DASH_CHARTS_MAX) { addRejected(rejected, T(T_set_dash_title)); return; }
    dashCfgRead(*d);   // the cards stay as stored unless the form sends them
    d->n = 0;
    if (formHas("dhcards") && !dashCardsParse(formArg("dhcards").c_str(), *d)) { addRejected(rejected, T(T_set_dash_cards)); return; }
    char nm[16];
    for (int i = 0; i < n; i++) {
        DashChart& c = d->ch[d->n];
        c = DashChart();
        snprintf(nm, sizeof nm, "dh%dt", i);
        String title = formArg(nm); title.trim();
        snprintf(nm, sizeof nm, "dh%dg", i);
        String group = formArg(nm); group.trim();
        strlcpy(c.title, title.c_str(), sizeof c.title);
        strlcpy(c.group, group.c_str(), sizeof c.group);
        for (int j = 0; j < DASH_CURVES_MAX; j++) {
            snprintf(nm, sizeof nm, "dh%dc%d", i, j);
            if (!formHas(nm)) break;
            const String ref = formArg(nm);
            snprintf(nm, sizeof nm, "dh%dk%d", i, j);
            if (!ref.length()) continue;   // an empty curve is a curve not chosen
            DashCurve& k = c.c[c.n];
            strlcpy(k.ref, ref.c_str(), sizeof k.ref);
            if (!dashColorParse(formArg(nm).c_str(), k)) { k.r = 0x80; k.g = 0x80; k.b = 0x80; }
            c.n++;
        }
        if (!c.title[0] && !c.n) continue;   // an empty chart is no chart
        d->n++;
    }
    // the editor shares the Values form: a value unticked in the same save (or of a sensor removed, histPrune) leaves its
    // curves here too instead of refusing the whole dashboard
    dashPrune(*d, *h);
    DashIssue is;
    bool ok;
    { TablesGuard g; ok = dashCheck(*d, *h, is); }
    if (!ok) { addRejected(rejected, dashIssueMsg(is, *d).c_str()); return; }
    dashCfgWrite(*d);
}

// The "Computed values" fields present in the form (settings POST, restore): groups cg<j>on / del / id / name and rows
// cv<i>g / k / f / q / t / p. The section is saved as a whole or not at all: any error (key, duplicate, formula, cycle,
// unknown group, limits, a station source that would loop) refuses everything in it and lists every error; the rest of
// the settings form is saved. A group is a sensor table entry: a new one is added with its custom ID, a deleted one
// removes its entry, values and meta.
void applyCompForm(String& rejected)
{
    auto checked = [](const char* name) { String v = formRaw(name); return v.length() && v != "0"; };
    char n[24];
    bool present = false;
    for (int j = 0; j < COMP_GROUPS && !present; j++) { snprintf(n, sizeof(n), "cg%don", j); present = formHas(n); }
    for (int i = 0; i < COMP_VALUES && !present; i++) { snprintf(n, sizeof(n), "cv%dk", i); present = formHas(n); }
    if (!present) return;
    std::unique_ptr<CompSettings> cur(new (std::nothrow) CompSettings()), next(new (std::nothrow) CompSettings());
    std::unique_ptr<LogicalSensorTable> cand(new (std::nothrow) LogicalSensorTable());
    std::unique_ptr<CompPlan> plan(new (std::nothrow) CompPlan());
    if (!cur || !next || !cand || !plan) return;
    compSettingsRead(*cur);
    *next = *cur;
    lsSnapshotTable(*cand);
    String errors;
    auto err = [&](const String& text) { addRejected(errors, text.c_str()); };
    bool groupPosted[COMP_GROUPS] = {}, create[COMP_GROUPS] = {}, remove[COMP_GROUPS] = {};
    char newId[COMP_GROUPS][LS_CUSTOM_ID_MAX + 1] = {};
    char newName[COMP_GROUPS][LS_DISPLAY_NAME_MAX + 1] = {};
    static const TextId WHY[] = { T_set_custom_id_taken, T_set_custom_id_empty, T_set_custom_id_too_long,
        T_set_custom_id_chars, T_set_custom_id_looks_internal, T_set_custom_id_looks_legacy,
        T_set_custom_id_builtin, T_set_custom_id_builtin_start };
    // groups
    for (int j = 0; j < COMP_GROUPS; j++) {
        snprintf(n, sizeof(n), "cg%don", j);
        groupPosted[j] = formHas(n);
        const bool exists = lsFindBySourceId(*cand, compSensorId(j)) >= 0;
        if (groupPosted[j]) next->on[j] = checked(n) ? 1 : 0;
        snprintf(n, sizeof(n), "cg%ddel", j);
        if (exists && formHas(n) && checked(n)) { remove[j] = true; next->on[j] = 0; }
        snprintf(n, sizeof(n), "cg%did", j);
        if (!exists && formHas(n)) {
            String id = formArg(n); id.trim();
            if (!id.length()) continue;   // the block was not used
            const LsIdProblem code = lsCustomIdCheck(id.c_str());
            if (code != LS_ID_OK) { err(String(T(T_set_th_custom_id)) + " " + id + ": " + T(WHY[code])); continue; }
            if (lsFindByCustomId(*cand, id.c_str()) >= 0) { err(String(T(T_set_th_custom_id)) + " " + id + ": " + T(T_set_custom_id_taken)); continue; }
            strlcpy(newId[j], id.c_str(), sizeof(newId[j]));
            snprintf(n, sizeof(n), "cg%dname", j);
            if (formHas(n)) { String nm = formArg(n); nm.trim(); strlcpy(newName[j], nm.c_str(), sizeof(newName[j])); }
            create[j] = true;
        }
    }
    // the candidate table: new groups in, deleted ones out
    for (int j = 0; j < COMP_GROUPS; j++) {
        if (create[j]) {
            const int e = lsAdd(*cand, compSensorId(j), newName[j], lsRandom);
            if (e < 0 || !lsSetCustomId(*cand, e, newId[j])) { err(String(T(T_cs_new)) + ": " + newId[j]); create[j] = false; }
        }
    }
    // rows of the posted groups replace the old ones
    struct PostRow { int pos; int order; CompValue v; char oldKey[VP_KEY_LEN]; };
    std::vector<PostRow> rows;
    for (int i = 0; i < COMP_VALUES; i++) {
        char nk[12], nf[12], nq[12], nt[12], np[12], ng[12];
        snprintf(nk, sizeof(nk), "cv%dk", i); snprintf(nf, sizeof(nf), "cv%df", i); snprintf(nq, sizeof(nq), "cv%dq", i);
        snprintf(nt, sizeof(nt), "cv%dt", i); snprintf(np, sizeof(np), "cv%dp", i); snprintf(ng, sizeof(ng), "cv%dg", i);
        if (!formHas(nk) && !formHas(nf)) continue;
        String k = formArg(nk), f = formArg(nf);
        k.trim(); f.trim();
        if (!k.length() && !f.length()) continue;   // a free or removed row
        const long g = formHas(ng) ? formArg(ng).toInt() : -1;
        if (g < 0 || g >= COMP_GROUPS) { err(TF(T_cs_err_group, k)); continue; }
        if (!groupPosted[g] || remove[g]) continue;   // not part of this save / being deleted
        PostRow r{ formHas(np) ? (int)formArg(np).toInt() : i, i, CompValue(), "" };
        { char no[12]; snprintf(no, sizeof(no), "cv%do", i); if (formHas(no)) { String ok = formArg(no); ok.trim(); strlcpy(r.oldKey, ok.c_str(), sizeof(r.oldKey)); } }
        r.v.group = (uint8_t)g;
        strlcpy(r.v.key, k.c_str(), sizeof(r.v.key));
        strlcpy(r.v.f, f.c_str(), sizeof(r.v.f));
        const int q = formHas(nq) ? vpQuantityByKey(formArg(nq).c_str()) : VQ_NUMBER;
        const int kind = formHas(nt) ? vmKindByKey(formArg(nt).c_str()) : VKIND_MEASUREMENT;
        r.v.quantity = (uint8_t)(q < 0 ? VQ_COUNT : q);   // unknown values are caught by compValidate
        r.v.kind = (uint8_t)(kind < 0 ? VKIND_COUNT : kind);
        rows.push_back(r);
    }
    for (int j = 0; j < COMP_GROUPS; j++) {   // drop the old rows of posted / deleted groups
        if (!groupPosted[j] && !remove[j]) continue;
        int w = 0;
        for (int i = 0; i < COMP_VALUES; i++) {
            if (!next->v[i].used()) continue;
            if (next->v[i].group == j) continue;
            if (w != i) next->v[w] = next->v[i];
            w++;
        }
        for (int i = w; i < COMP_VALUES; i++) next->v[i] = CompValue();
        (void)j;
    }
    std::stable_sort(rows.begin(), rows.end(), [](const PostRow& a, const PostRow& b) { return a.v.group != b.v.group ? a.v.group < b.v.group : a.pos < b.pos; });
    {
        int at = compRowCount(*next);
        for (const PostRow& r : rows) {
            if (at >= COMP_VALUES) { err(String(T(T_cs_err_total))); break; }
            next->v[at++] = r.v;
        }
        // packed by group again (the rows kept from other groups first, then these: sort once more)
        std::stable_sort(next->v, next->v + at, [](const CompValue& a, const CompValue& b) { return a.group < b.group; });
    }
    for (int j = 0; j < COMP_GROUPS; j++) if (remove[j]) { const int e = lsFindBySourceId(*cand, compSensorId(j)); if (e >= 0) lsRemove(*cand, e); }
    // key renames (a row whose saved key changed): the formulas that name it follow, then the other references (below)
    struct KeyRename { int group; char from[VP_KEY_LEN], to[VP_KEY_LEN]; };
    std::vector<KeyRename> renames;
    for (const PostRow& r : rows) {
        if (!r.oldKey[0] || !strcmp(r.oldKey, r.v.key) || compFindRow(*cur, r.v.group, r.oldKey) < 0 || compFindRow(*cur, r.v.group, r.v.key) >= 0) continue;
        bool again = false;
        for (const KeyRename& x : renames) again = again || (x.group == r.v.group && !strcmp(x.from, r.oldKey));
        if (again) continue;
        KeyRename kr; kr.group = r.v.group; strlcpy(kr.from, r.oldKey, sizeof(kr.from)); strlcpy(kr.to, r.v.key, sizeof(kr.to));
        renames.push_back(kr);
        const int e = lsFindBySourceId(*cand, compSensorId(r.v.group));
        if (e < 0) continue;
        char from[LS_CUSTOM_ID_MAX + VP_KEY_LEN + 2], to[LS_CUSTOM_ID_MAX + VP_KEY_LEN + 2];
        snprintf(from, sizeof(from), "%s.%s", (*cand)[e].customId, r.oldKey);
        snprintf(to, sizeof(to), "%s.%s", (*cand)[e].customId, r.v.key);
        int notFit = 0;
        compRenameName(*next, from, to, true, &notFit);
        if (notFit) err(String(from) + ": " + T(T_cs_err_rename_long));
    }
    // check: every formula (names of every candidate row known), keys / groups / order
    String extra;
    for (int i = 0; i < COMP_VALUES; i++) {
        if (!next->v[i].used()) continue;
        const int e = lsFindBySourceId(*cand, compSensorId(next->v[i].group));
        if (e < 0) continue;
        if (extra.length()) extra += ',';
        extra += (*cand)[e].customId; extra += '.'; extra += next->v[i].key;
    }
    CompIssue issue;
    if (!errors.length()) {
        auto label = [&](int i) {
            const int e = lsFindBySourceId(*cand, compSensorId(next->v[i].group));
            return String(e >= 0 ? (*cand)[e].customId : "?") + "." + next->v[i].key;
        };
        for (int i = 0; i < COMP_VALUES; i++) {
            const CompValue& v = next->v[i];
            if (!v.used()) continue;
            if (!compKeyCheck(v.key)) { err(TF(T_cs_err_key, String(v.key))); continue; }
            if (v.quantity >= VQ_COUNT || v.kind >= VKIND_COUNT) { err(label(i)); continue; }
            if (!v.f[0]) continue;   // a value without a formula has no value
            const FormulaResult r = compCheck(v.f, extra.c_str());
            if (r.err != FE_OK) err(label(i) + ": " + compResultText(r));
            else noteNotReceived(v.f, false);
        }
        StationInputs stationIn;   // the station's stored references: a formula that closes a cycle through a station field is refused here
        compStationInputs(*next, *cand, gCfg.stationRef, gCfg.windPartRef, stationIn, &gCfg.derivedRef, gCfg.pressReduction == 1);
        if (!errors.length() && !compValidate(*next, *cand, stationIn, *plan, issue)) {
            switch (issue.err) {
                case CE_DUPLICATE:  err(TF(T_cs_err_dup, label(issue.row))); break;
                case CE_GROUP:      err(TF(T_cs_err_group, String(next->v[issue.row].key))); break;
                case CE_GROUP_FULL: err(TF(T_cs_err_full, label(issue.row))); break;
                case CE_CYCLE:      err(TF(T_cs_err_cycle, String(issue.why))); break;
                default:            err(issue.row >= 0 ? label(issue.row) : String(T(T_cs_title))); break;
            }
        }
    }
    if (errors.length()) {
        addRejected(rejected, T(T_cs_refused));
        addRejected(rejected, errors.c_str());
        return;
    }
    // commit
    std::vector<String> renamedIid(renames.size());   // the sensor of each rename, for the part after the table lock
    {
        TablesGuard g;   // table + metadata change together
        lsEdit([&](LogicalSensorTable& t) {
            for (int j = 0; j < COMP_GROUPS; j++) {
                if (remove[j]) {
                    const int e = lsFindBySourceId(t, compSensorId(j));
                    if (e >= 0) lsRemove(t, e);
                    vpResetOwner(compSensorId(j));
                }
                if (create[j]) {
                    const int e = lsAdd(t, compSensorId(j), newName[j], lsRandom);
                    if (e >= 0) lsSetCustomId(t, e, newId[j]);
                }
            }
            for (size_t ri = 0; ri < renames.size(); ri++) {
                const KeyRename& kr = renames[ri];
                const int e = lsFindBySourceId(t, compSensorId(kr.group));
                if (e >= 0) { valueKeyRenamedTable(t[e].internalId, kr.from, kr.to); renamedIid[ri] = t[e].internalId; }
            }
        });
        vwmPruneNode();   // and the views selected for its values
        vmEdit([&](ValueMetaTable& m) {
            vmPrune(m);   // a deleted group's entries go along
            for (int i = m.n - 1; i >= 0; i--) {   // keys that are no longer defined
                LogicalSensor e;
                const int jg = lsGetByInternalId(m.e[i].internalId, e) ? compSlotOfId(e.sourceId) : -1;
                if (jg >= 0 && compFindRow(*next, jg, m.e[i].key) < 0) vmSet(m, m.e[i].internalId, m.e[i].key, VQ_NUMBER, false);
            }
        });
    }
    for (size_t ri = 0; ri < renames.size(); ri++)   // the table lock is released: recorded values, dashboard, alarm rules
        if (renamedIid[ri].length()) valueKeyRenamedOthers(renamedIid[ri].c_str(), renames[ri].from, renames[ri].to);
    compSettingsWrite(*next);
}

// The "Network sensors" fields present in the form (settings POST, restore).
// A slot is taken only as a whole; one switched on is made a ★ sensor.
void applyNetForm(String& rejected)
{
    // UWN-Link slots (up to NET_SLOTS, one far node each): one spreading factor for the radio, no link ID twice - judged over the
    // result of the whole form (a slot not in the form keeps its stored settings), then every link slot of the form is refused
    TextId linkConflict = (TextId)0;
    {
        uint32_t ids[NET_SLOTS] = {};
        bool idSet[NET_SLOTS] = {};
        int sf = 0;
        for (int i = 0; i < NET_SLOTS; i++) {
            char n[24];
            snprintf(n, sizeof(n), "ns%dt", i);
            int mySf = 0;
            String addr;
            if (formHas(n)) {
                if (formArg(n).toInt() != NET_LINK) continue;
                snprintf(n, sizeof(n), "ns%dls", i);
                mySf = formHas(n) ? (int)formArg(n).toInt() : UL_SF_DEFAULT;
                snprintf(n, sizeof(n), "ns%dla", i);
                addr = formArg(n);
                addr.trim();
            } else {
                NetGuard ng;
                if (gCfg.net[i].type != NET_LINK) continue;
                mySf = netLinkSf(gCfg.net[i]);
                addr = gCfg.net[i].addr;
            }
            if (sf && mySf != sf) linkConflict = T_set_ul_sf_same;
            if (!sf) sf = mySf;
            uint32_t id;
            if (addr.length() && ulParseLinkId(addr.c_str(), id)) {
                if (ulIdTaken(ids, idSet, NET_SLOTS, id, i)) linkConflict = T_set_ul_id_dup;
                ids[i] = id; idSet[i] = true;
            }
        }
    }
    for (int i = 0; i < NET_SLOTS; i++) {
        char n[24];
        snprintf(n, sizeof(n), "ns%dt", i);
        if (!formHas(n)) continue;
        std::unique_ptr<NetSlotCfg> dBuf(new (std::nothrow) NetSlotCfg());
        if (!dBuf) return;
        NetSlotCfg& d = *dBuf;
        const bool ok = netSlotFromForm(i, d);
        if (!ok && d.type != NET_OFF) { addRejected(rejected, TF(T_set_net_bad, String(i + 1)).c_str()); continue; }
        if (d.type == NET_LINK && linkConflict) { addRejected(rejected, T(linkConflict)); continue; }
        netSanitize(d);
        bool wasOn, changed;
        {
            NetGuard ng;
            wasOn = netOn(gCfg.net[i]);
            changed = memcmp(&gCfg.net[i], &d, sizeof(d)) != 0;
            if (changed) gCfg.net[i] = d;
        }
        if (!changed) continue;
        gNetCfgGen = gNetCfgGen + 1;
        // switched on: a ★ sensor right away (value sources, custom ID, Home Assistant, "only my sensors")
        const uint32_t id = netSensorId(i);
        if (!wasOn && netOn(d) && rfStateOf(id) != RF_STATE_MINE) rfSetState(id, RF_STATE_MINE);
    }
}

// Applies the "Alarms" tab fields present in the form (settings POST, restore, test button).
void applyAlarmForm(String& rejected)
{
    bool changed = false;
    alarmsLock();
    AlarmRule* rules = alarmsRules();
    char n[16];
    for (int i = 0; i < ALARM_RULES; i++) {
        auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "a%d_%s", i, x); return (const char*)n; };
        if (!formHas(nm("src"))) continue;
        AlarmRule r = rules[i];
        const long src = formRaw(nm("src")).toInt();
        if (src < 0 || src >= AS_COUNT) { addRejected(rejected, T(T_al_value)); continue; }
        r.src = (uint8_t)src;
        if (formHas(nm("en")))   { String v = formRaw(nm("en")); r.enabled = v.length() && v != "0"; }
        if (formHas(nm("name"))) strlcpy(r.name, formRaw(nm("name")).c_str(), sizeof(r.name));
        if (formHas(nm("ast")))  { long f = formRaw(nm("ast")).toInt(); if (f >= 0 && f < AST_COUNT) r.status = (uint8_t)f; }
        if (formHas(nm("rfsel"))) {   // a ★ sensor; a radio ID of a version-1 backup is ignored (not converted)
            const String sel = formRaw(nm("rfsel"));
            if (sel.isEmpty()) r.statusIid[0] = '\0';
            else if (lsIsInternalId(sel.c_str())) strlcpy(r.statusIid, sel.c_str(), sizeof(r.statusIid));
        }
        if (formHas(nm("vsel"))) {   // a value reference: "station.temp" or "@L3F9A2C.temp"; empty / anything else = none
            ValueRef vr;
            LogicalSensor known;
            const String sel = formRaw(nm("vsel"));
            if (sel.startsWith("station.") && stKeyIndex(sel.c_str() + 8) >= 0 && sel.length() < sizeof(r.ref)) strlcpy(r.ref, sel.c_str(), sizeof(r.ref));
            else if (vrParse(sel.c_str(), vr) && vr.kind == VR_VALUE && !vr.view[0] && lsGetByInternalId(vr.internalId, known)) strlcpy(r.ref, sel.c_str(), sizeof(r.ref));
            else if (sel.isEmpty() && r.src == AS_VALUE) r.ref[0] = '\0';
        }
        if (r.src == AS_VALUE) r.valueQuantity = alarmRefQuantity(r.ref);
        if (formHas(nm("cmp")))  r.above = formRaw(nm("cmp")).toInt() ? 1 : 0;
        const PhKind k = alarmKind(r);
        if (formHas(nm("raise"))) r.raise = alarmFromDisplay(k, formRaw(nm("raise")).toFloat(), gCfg);
        if (formHas(nm("clear"))) r.clear = alarmFromDisplay(k, formRaw(nm("clear")).toFloat(), gCfg);
        if (formHas(nm("dur")))  { long v = formRaw(nm("dur")).toInt(); if (v >= 0 && v <= 1440) r.minDurationMin = (uint16_t)v; else addRejected(rejected, T(T_al_dur)); }
        if (formHas(nm("rep")))  { long v = formRaw(nm("rep")).toInt(); if (v >= 0 && v <= 1440) r.repeatMin = (uint16_t)v; else addRejected(rejected, T(T_al_rep)); }
        if (formHas(nm("prio"))) { long v = formRaw(nm("prio")).toInt(); if (v >= 1 && v <= 5) r.priority = (uint8_t)v; }
        for (int c = 0; c < AC_COUNT; c++) {
            char cn[8];
            snprintf(cn, sizeof(cn), "ch%d", c);
            if (!formHas(nm(cn))) continue;
            String v = formRaw(nm(cn));
            if (v.length() && v != "0") r.channels |= 1 << c; else r.channels &= ~(1 << c);
        }
        if (formHas(nm("clr")))  { String v = formRaw(nm("clr")); r.allClear = v.length() && v != "0"; }
        // placeholders in the stored form (phStore()): a line that does not
        // fit is refused and keeps its old text, never stored cut
        auto storeMessage = [&](const char* field, char* dst, size_t cap, const char* label) {
            if (!formHas(nm(field))) return;
            bool fit = true;
            const String v = phStore(formRaw(nm(field)), cap, fit);
            if (fit) strlcpy(dst, v.c_str(), cap);
            else     addRejected(rejected, label);
        };
        storeMessage("msg",  r.msg,      sizeof(r.msg),      T(T_al_msg));
        storeMessage("cmsg", r.clearMsg, sizeof(r.clearMsg), T(T_al_cmsg));
        if (r.src == AS_STATUS && !r.statusIid[0]) { addRejected(rejected, T(T_al_sensor_id)); r.enabled = 0; }
        if (r.src == AS_VALUE && !r.ref[0]) { addRejected(rejected, T(T_al_value_missing)); r.enabled = 0; }
        if (r.src == AS_STATUS && r.statusIid[0]) {   // a sensor in range: only a state it reports (alarms.h)
            LogicalSensor le;
            const uint32_t rid = lsGetByInternalId(r.statusIid, le) ? le.sourceId : 0;
            RfBox xBox; RfSensorReading& x = *xBox;
            if (rid && rfReadById(rid, x)) {
                if (!alarmStatusAvailable(r.status, alarmStatusMask(!rfNoRadio(x.proto), x.hasLeak))) { addRejected(rejected, T(T_al_sensor_value)); r.status = rules[i].status; }
            }
        }
        if (memcmp(&r, &rules[i], sizeof(r)) != 0) {
            const bool cond = r.src != rules[i].src || strcmp(r.statusIid, rules[i].statusIid) || r.status != rules[i].status || strcmp(r.ref, rules[i].ref);
            rules[i] = r;
            if (cond) alarmsResetState(i);
            changed = true;
        }
    }
    if (formHas("altpl")) {   // a template into the first free slot
        const long t = formRaw("altpl").toInt();
        if (t >= 0 && t < ALARM_TEMPLATES) {
            char iid[sizeof RfLabel::internalId] = "";   // the thunderstorm rule watches the first ★ lightning sensor
            if (t == ALARM_TPL_THUNDER) { const uint32_t id = ofAutoRfId(OA_LIGHTNING, 0); if (id) strlcpy(iid, rfLabelOf(id).internalId, sizeof iid); }
            int i = 0;
            while (i < ALARM_RULES && rules[i].src != AS_OFF) i++;
            if (i < ALARM_RULES && alarmTemplate((int)t, rules[i], iid)) { alarmsResetState(i); changed = true; }
            else if (i == ALARM_RULES) addRejected(rejected, T(T_al_tpl));
            else if (t == ALARM_TPL_THUNDER) addRejected(rejected, T(T_al_tpl_no_lightning));
        }
    }
    AlarmChannels& ch = alarmsChannels();
    auto text = [&changed](char* dst, size_t len, const char* name) {
        if (!formHas(name)) return;
        String v = formRaw(name); v.trim();
        if (strcmp(dst, v.c_str()) != 0) { strlcpy(dst, v.c_str(), len); changed = true; }
    };
    auto secret = [&changed](char* dst, size_t len, const char* name) {
        if (formHas(String(name) + "_clear")) { if (dst[0]) { dst[0] = '\0'; changed = true; } return; }
        String v = formRaw(name);
        if (v.length() && strcmp(dst, v.c_str()) != 0) { strlcpy(dst, v.c_str(), len); changed = true; }
    };
    text(ch.ntfyUrl, sizeof(ch.ntfyUrl), "nturl");
    if (!ch.ntfyUrl[0]) strcpy(ch.ntfyUrl, "https://ntfy.sh");
    text(ch.ntfyTopic, sizeof(ch.ntfyTopic), "nttopic");
    secret(ch.ntfyToken, sizeof(ch.ntfyToken), "nttok");
    text(ch.ntfyTags, sizeof(ch.ntfyTags), "nttags");
    secret(ch.poToken, sizeof(ch.poToken), "potok");
    secret(ch.poUser, sizeof(ch.poUser), "pouser");
    if (formHas("poretry")) { long v = formRaw("poretry").toInt(); if (v >= 30 && v <= 10800) { if (ch.poRetrySec != v) changed = true; ch.poRetrySec = (uint16_t)v; } else addRejected(rejected, T(T_al_po_retry)); }
    if (formHas("poexp"))   { long v = formRaw("poexp").toInt(); if (v >= 60 && v <= 10800) { if (ch.poExpireSec != v) changed = true; ch.poExpireSec = (uint16_t)v; } else addRejected(rejected, T(T_al_po_expire)); }
    secret(ch.tgToken, sizeof(ch.tgToken), "tgtok");
    text(ch.tgChat, sizeof(ch.tgChat), "tgchat");
    if (formHas("almqtt")) { String v = formRaw("almqtt"); const uint8_t on = v.length() && v != "0"; if (on != ch.mqttEn) { ch.mqttEn = on; changed = true; } }
    if (formHas("whurl")) {
        String v = formRaw("whurl"); v.trim();
        bool fit = true;
        if (v.length() && !v.startsWith("http://") && !v.startsWith("https://")) addRejected(rejected, T(T_al_wh_url));
        else if ((v = phStore(v, sizeof(ch.whUrl), fit)), !fit) addRejected(rejected, T(T_al_wh_url));
        else if (strcmp(ch.whUrl, v.c_str())) { strlcpy(ch.whUrl, v.c_str(), sizeof(ch.whUrl)); changed = true; }
    }
    if (formHas("whpost")) { const uint8_t p = formRaw("whpost").toInt() ? 1 : 0; if (p != ch.whPost) { ch.whPost = p; changed = true; } }
    if (formHas("whbody")) {
        bool fit = true;
        const String v = phStore(formRaw("whbody"), sizeof(ch.whBody), fit);
        if (!fit) addRejected(rejected, T(T_al_wh_body));
        else if (strcmp(ch.whBody, v.c_str())) { strlcpy(ch.whBody, v.c_str(), sizeof(ch.whBody)); changed = true; }
    }
    if (changed) alarmsSave();
    alarmsUnlock();
}

void applyCustomUploadForm(String& rejected)
{
    // Lock order (locks.h): phStore() reads the sensor tables (level 2), the custom-upload lock is a leaf (level 3). So the
    // form is applied to a copy taken under the lock, with no lock held, and only the changed slots go back under it.
    std::unique_ptr<CustomUpload[]> work(new (std::nothrow) CustomUpload[CUSTOM_UPLOADS]);
    if (!work) return;
    customUploadLock();
    for (int i = 0; i < CUSTOM_UPLOADS; i++) work[i] = customUploads()[i];
    customUploadUnlock();
    bool changed = false;
    char n[12];
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        CustomUpload& u = work[i];
        auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "cu%d%s", i, x); return (const char*)n; };
        if (formHas(nm("url"))) {
            String v = formRaw(nm("url")); v.trim();
            bool fit = true;
            if (v.length() && !v.startsWith("http://") && !v.startsWith("https://")) addRejected(rejected, TF(T_cu_url, String(i + 1)).c_str());
            else if ((v = phStore(v, sizeof(u.url), fit)), !fit) addRejected(rejected, TF(T_cu_url, String(i + 1)).c_str());
            else if (strcmp(u.url, v.c_str())) { strlcpy(u.url, v.c_str(), sizeof(u.url)); changed = true; }
        }
        if (formHas(nm("post"))) {
            const long m = formRaw(nm("post")).toInt();
            const uint8_t p = m == CU_ECOWITT || m == CU_CMX ? (uint8_t)m : m ? CU_POST : CU_GET;
            if (p != u.post) { u.post = p; changed = true; }
        }
        if (formHas(nm("body"))) {
            bool fit = true;
            const String v = phStore(formRaw(nm("body")), sizeof(u.body), fit);
            if (!fit) addRejected(rejected, T(T_cu_body));
            else if (strcmp(u.body, v.c_str())) { strlcpy(u.body, v.c_str(), sizeof(u.body)); changed = true; }
        }
        if (formHas(nm("int"))) {
            long v = formRaw(nm("int")).toInt();
            if (v < 60 || v > 3600) addRejected(rejected, T(T_cu_int));
            else if (v != u.intervalSec) { u.intervalSec = (uint16_t)v; changed = true; }
        }
    }
    if (!changed) return;
    customUploadLock();
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        CustomUpload& cur = customUploads()[i];
        if (strcmp(cur.url, work[i].url) || strcmp(cur.body, work[i].body) || cur.post != work[i].post || cur.intervalSec != work[i].intervalSec) cur = work[i];
    }
    customUploadSave();
    customUploadUnlock();
}

// HTTPS (https_cert.h): the certificate field holds the stored PEM (the
// form always sends it back), the key field is write-only - empty keeps the
// stored key. A changed pair is checked (PEM text, then mbedTLS: parses, key
// matches) before it is stored; a bad one is listed and the stored pair
// stays. An emptied certificate field or "remove" deletes both. Applied by
// the restart (the listener reads the pair once at its start).
String httpsPemReason(HttpsPemCheck c)
{
    switch (c) {
        case HPEM_EMPTY:         return T(T_set_https_pem_empty);
        case HPEM_TOO_LONG:      return T(T_set_https_pem_too_long);
        case HPEM_NO_CERT:       return T(T_set_https_pem_no_cert);
        case HPEM_NO_KEY:        return T(T_set_https_pem_no_key);
        case HPEM_KEY_IN_CERT:   return T(T_set_https_pem_key_in_cert);
        case HPEM_KEY_ENCRYPTED: return T(T_set_https_pem_encrypted);
        case HPEM_FOREIGN:       return T(T_set_https_pem_foreign);
        default:                 return T(T_set_https_pem_broken);
    }
}

void storeHttpsPair(Config& next, String& rejected, bool& restart)
{
    auto reject = [&rejected](TextId label, const String& why) {
        addRejected(rejected, (String(T(label)) + " (" + why + ")").c_str());
    };
    HttpsPem cur;
    httpsPemLoad(cur);
    const bool clear = formHas("httpskey_clear");
    const String keyIn = formRaw("httpskey");
    if (clear || formHas("httpscert") || keyIn.length()) {
        struct Buf { char cert[HTTPS_CERT_MAX + 2]; char key[HTTPS_KEY_MAX + 2]; };   // ~12 KB: PSRAM
        std::unique_ptr<Buf, void (*)(void*)> b((Buf*)heap_caps_malloc(sizeof(Buf), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
        if (!b) { addRejected(rejected, "HTTPS"); return; }
        size_t certLen = 0, keyLen = 0;
        bool tooLong = false;
        if (!clear) {
            const String certIn = formHas("httpscert") ? formRaw("httpscert") : String(cur.cert);
            certLen = httpsPemClean(certIn.c_str(), certIn.length(), b->cert, sizeof(b->cert));
            tooLong |= !certLen && certIn.length() > HTTPS_CERT_MAX;
            if (keyIn.length()) {
                keyLen = httpsPemClean(keyIn.c_str(), keyIn.length(), b->key, sizeof(b->key));
                if (!keyLen) { reject(T_set_https_key, T(T_set_https_pem_too_long)); return; }
            } else if (certLen) {
                memcpy(b->key, cur.key, cur.keyLen + 1);
                keyLen = cur.keyLen;
            }
        }
        if (tooLong) { reject(T_set_https_cert, T(T_set_https_pem_too_long)); return; }
        const bool same = certLen == cur.certLen && keyLen == cur.keyLen &&
                          !memcmp(b->cert, cur.cert, certLen) && !memcmp(b->key, cur.key, keyLen);
        if (!same) {
            if (!certLen) {   // removed (key alone is useless)
                // HTTPS stays on: the next start uses a generated certificate
                if (httpsPemSave("", 0, "", 0)) { if (next.httpsEn) restart = true; }
                else addRejected(rejected, "HTTPS");
            } else {
                const HttpsPemCheck c = httpsCheckCertPem(b->cert, certLen);
                const HttpsPemCheck k = keyLen ? httpsCheckKeyPem(b->key, keyLen) : HPEM_NO_KEY;
                if (c != HPEM_OK) { reject(T_set_https_cert, httpsPemReason(c)); return; }
                if (k != HPEM_OK) { reject(T_set_https_key, httpsPemReason(k)); return; }
                int code = 0;
                const HttpsVerify v = httpsVerifyPair(b->cert, certLen, b->key, keyLen, nullptr, &code);
                if (v != HV_OK) {
                    char hex[16];
                    snprintf(hex, sizeof(hex), " -0x%04X", (unsigned)(code < 0 ? -code : code));
                    const TextId why = v == HV_CERT ? T_set_https_v_cert : v == HV_KEY ? T_set_https_v_key
                                     : v == HV_MISMATCH ? T_set_https_v_mismatch : T_set_https_v_mem;
                    reject(v == HV_KEY ? T_set_https_key : T_set_https_cert, String(T(why)) + (code ? hex : ""));
                    return;
                }
                if (!httpsPemSave(b->cert, certLen, b->key, keyLen)) { addRejected(rejected, "HTTPS"); return; }
                dbgSerial.println("Web settings: HTTPS certificate / key stored");
                if (next.httpsEn) restart = true;
            }
        }
    }
}

void storeHttps(Config& next, String& rejected, bool& restart)
{
    storeHttpsPair(next, rejected, restart);
    if (formHas("httpsen")) {
        String v = formRaw("httpsen");
        const int en = v.length() && v != "0";
        // without an uploaded pair the start generates a self-signed one
        if (en != (next.httpsEn != 0)) { next.httpsEn = en; restart = true; }
    }
    storeInt(next.httpPortMode, "httpport", HTTP_PORT_KEEP, HTTP_PORT_HTTPS_ONLY, T(T_set_https_port), rejected, restart);
}

// Policy at registration: POL_LANG | POL_HEAVY. The login stays here: the setup wizard's step decides which one.
void handleSettingsPost()
{
    StackGuard stackGuard("settings save");
    gNotReceived[0] = '\0';
    gChartAdded = -1;
    gOldName[0][0] = '\0';
    // the page the form came from (?tab= of its action, settings_pages.h): the way back after the save; the form itself posts only
    // that page's fields, and only fields that are posted are changed (below)
    const String backTo = String("/api/settings?tab=") + SP_IDS[spOfArg(server.arg("tab").c_str())];
    // wizard=1: a step of the setup wizard (open while setup_wizard.h allows it)
    const bool wizard = formHas("wizard");
    const int  wstep  = formRaw("wstep").toInt();
    if (!(wizard ? requireWizardAuth(wstep) : requireAuth()) || !requireSameOrigin()) return;
    const bool wizardOpenPost = wizard && (wizardOpenAccess(gCfg) || (wstep == WIZ_PW_STEP && wizardPasswordWindowNow()));
    if (wizardOpenPost) {   // open (no login): only the fields of its step
        for (int i = 0; i < server.args(); i++) {
            if (wizardFieldAllowed(wstep, server.argName(i).c_str())) continue;
            server.send(403, "text/plain; charset=utf-8", TF(T_st_forbidden_no_admin_password_configure, String(WIZ_PW_STEP)));
            return;
        }
    }
    if (!formHas("form")) {
        renderSettings(T(T_set_incomplete_form_submission_nothing_w), true, 400);
        return;
    }
    if (configHeldForRestart()) {   // config.h: settings for the coming restart are saved - nothing more until then
        if (wizard) renderWizard(wstep, T(T_set_restart_pending), 409);
        else        renderSettings(T(T_set_restart_pending), true, 409);
        return;
    }
    // the settings did not reach the flash: say so (a restart would lose them), nothing is restarted
    auto saveFailed = [&]() {
        gRestoreReport = "";
        if (wizard) renderWizard(wstep, T(T_set_save_failed), 500);
        else        renderSettings(T(T_set_save_failed), true, 500);
    };
    if (gPendingRestore) {   // a restore: its ★ table first - the fields below refer to it by internal ID
        if (gPendingRestore->sensors) lsReplace(*gPendingRestore->sensors);   // a copy under the lock
        gPendingRestore->accepted = true;
    }

    // Only fields present in the request are changed, so a partial POST
    // (a settings page: one tab's fields; curl, scripts, the wizard) leaves
    // everything else alone. Checkboxes: the page sends a hidden "0" after
    // each one (fieldCheck), so "unchecked" is distinguishable from "not part
    // of the request". Where one field decides how others are read (dispmode
    // -> dispbat, dhn -> dh*, vh_ -> va_ ...), they are on one page
    // (test/settings_tabs.test.js).
    String rejected;
    auto present = [](const char* name) { return formHas(name); };
    auto checked = [](const char* name) -> long { String v = formRaw(name); return (v.length() && v != "0") ? 1 : 0; };
    // the wizard's network step (renderWizard case 7): 0 an existing Wi-Fi, 1 the own access point (mode always), 2 no Wi-Fi
    const int wnet = wizard && formHas("wnet") ? (int)constrain(formRaw("wnet").toInt(), 0L, 2L) : -1;
    auto apply = [&rejected](uint8_t id, long value, const char* label) {
        if (!applyParam(id, clampToParamValue(value))) addRejected(rejected, label);
    };
    auto applyNum = [&](uint8_t id, const char* name, const char* label) {
        if (present(name)) apply(id, formArg(name).toInt(), label);
    };
    auto applyCheck = [&](uint8_t id, const char* name, const char* label) {
        if (present(name)) apply(id, checked(name), label);
    };
    auto scaled1000 = [](const char* name) -> long {
        String text = formArg(name);
        char* end = nullptr;
        float value = strtof(text.c_str(), &end);
        if (text.isEmpty() || *end != '\0' || !isfinite(value) ||
            value < -32.768f || value > 32.767f) {
            return -32768;
        }
        return lroundf(value * 1000.0f);
    };

    // ---- live: operational parameters (uplink before sample interval:
    // the sample interval is validated against the uplink interval) ----
    applyNum(PARAM_UPLINK_INTERVAL_SEC,      "uplinksec",   T(T_set_measurement_interval_5_3600_s));
    applyNum(PARAM_SAMPLE_SEC,               "samplesec",   T(T_set_wind_sample_interval_1_or));
    applyNum(PARAM_MQTT_INTERVAL_SEC,        "mqttsec",     T(T_set_mqtt_interval_0_or_2));
    applyNum(PARAM_LORA_WIND_AGG,            "lorawagg",    T(T_set_lorawan_wind_values));
    applyNum(PARAM_MQTT_WIND_AGG,            "mqttwagg",    T(T_set_mqtt_wind_values));
    applyCheck(PARAM_LOX_EN,                 "loxen",       T(T_set_loxone_udp_output));
    applyNum(PARAM_LOX_INTERVAL_SEC,         "loxsec",      T(T_set_loxone_interval_0_or_2));
    applyCheck(PARAM_RF_EN,                  "rfen",        T(T_set_wireless_sensors2));
    applyNum(PARAM_RF_BAND,                  "rfband",      T(T_set_rf_band));   // first: the new band keeps or replaces the stored type (Auto, AU: Davis) ...
    applyNum(PARAM_RF_PROTO,                 "rfproto",     T(T_set_wireless_sensor_type2));   // ... then the form's type is checked against the new band
    if (wizard && present("rfband")) {   // the region question also sets the LoRaWAN region (only while LoRaWAN is off, rf_band.h)
        const char* r = rfBandLoraRegionFor(gCfg.rfBand, gCfg.region, gCfg.loraEn != 0);
        if (*r) strlcpy(gCfg.region, r, sizeof(gCfg.region));
    }
    applyCheck(PARAM_WIND_EN,                "winden",      T(T_set_wind_sensor));
    applyCheck(PARAM_RAIN_EN,                "rainen",      T(T_set_rain_sensor));
    applyCheck(PARAM_RAIN_PERSIST,           "rainpersist", T(T_set_rain_statistics_in_flash));
    applyCheck(PARAM_LIPO_EN,                "lipoen",      T(T_set_lipo_measurement));
    if (present("lipocut")) {   // volts with two decimals, 0 = off (battery_guard.h)
        const long cv = lroundf(formArg("lipocut").toFloat() * 100.0f);
        if (batteryGuardCutoffValid((int)cv)) gCfg.lipoCutoffCv = (int)cv;
        else addRejected(rejected, T(T_set_lipo_cutoff));
    }
    applyCheck(PARAM_DEBUG_MODE,             "debugmode",   T(T_set_debug_mode2));
    // Only when changed: applyParam() reprograms the CPU clock unconditionally.
    if (present("cpufreq") && formArg("cpufreq").toInt() != gCfg.cpuFreqMhz)
        applyNum(PARAM_CPU_FREQ_MHZ,             "cpufreq",     T(T_set_cpu_frequency));
    applyNum(PARAM_UNIT_SYSTEM,              "unitsys",     T(T_set_unit_system2));
    applyNum(PARAM_WIND_UNIT_MS,             "windunit",    T(T_set_wind_speed_unit));
    if (present("cbunit")) gCfg.cloudBaseFt = formArg("cbunit").toInt() == 1 ? 1 : 0;   // m or ft (metric only; no parameter number)
    applyNum(PARAM_WIND_DIR_OFFSET_DEG,      "windoff",     T(T_set_wind_direction_offset_180_to));
    applyNum(PARAM_WIND_DIR_SENSOR_TYPE,     "winddirtyp",  T(T_set_wind_direction_sensor2));
    applyNum(PARAM_PAYLOAD_FORMAT,           "payfmt",      T(T_set_payload_format2));
    if (present("lwnet")) {   // the LoRaWAN network (lw_interval.h): 0 TTN, 1 own
        const long v = formArg("lwnet").toInt();
        if (v == LWNET_TTN || v == LWNET_OWN) gCfg.lwNet = (int)v; else addRejected(rejected, T(T_set_lw_net));
    }
    if (ioFull()) {   // the section is only rendered on the V4 Full
        auto x10 = [](const char* name) -> long { return lroundf(formArg(name).toFloat() * 10.0f); };
        // 2nd wind sensor first: it takes over the AUX inputs it uses, the
        // AUX checkboxes then only apply to the inputs that are still free.
        applyNum(PARAM_WIND2_MODE,               "wind2",       T(T_set_2nd_wind_sensor));
        applyNum(PARAM_WIND2_DIR_OFFSET_DEG,     "wind2off",    T(T_set_2nd_wind_vane_offset_180));
        if (gCfg.wind2Mode != 2)
            applyCheck(PARAM_AUX_AIN_EN,             "auxainen",    T(T_set_aux_analog_input));
        if (present("auxainscale")) apply(PARAM_AUX_AIN_SCALE_X1000, lroundf(formArg("auxainscale").toFloat() * 1000.0f), T(T_set_aux_analog_scale_0_001));
        if (!gCfg.wind2Mode)
            applyCheck(PARAM_AUX_PULSE_EN,           "auxpulseen",  T(T_set_aux_pulse_counter));
        applyNum(PARAM_HEATER_MODE,              "heatmode",    T(T_set_heater_mode));
        applyNum(PARAM_HEATER_DUTY_PCT,          "heatduty",    T(T_set_rej_heater_power));
        if (present("heatbelow")) apply(PARAM_HEATER_ON_BELOW_DC,  x10("heatbelow"),             T(T_set_heater_threshold_40_to_40));
        applyNum(PARAM_HEATER_MIN_DUTY_PCT,      "heatminduty", T(T_set_rej_heater_power_at));
        if (present("heatfull")) apply(PARAM_HEATER_FULL_BELOW_DC, x10("heatfull"),             T(T_set_heater_full_power_temperature_40));
        applyNum(PARAM_FAN_MODE,                 "fanmode",     T(T_set_fan_mode));
        applyNum(PARAM_FAN_DUTY_PCT,             "fanduty",     T(T_set_rej_fan_speed));
        if (present("fanabove")) apply(PARAM_FAN_ON_ABOVE_DC,     x10("fanabove"),              T(T_set_fan_threshold_40_to_60));
        applyNum(PARAM_FAN_MIN_PV_W,             "fanminpv",    T(T_set_fan_minimum_pv_power_0));
        applyCheck(PARAM_TACHO_EN,               "tachoen",     T(T_set_fan_tacho));
        applyNum(PARAM_TACHO_PPR,                "tachoppr",    T(T_set_tacho_pulses_per_revolution_1));
        applyCheck(PARAM_VEDIRECT_EN,            "vedirecten",  T(T_set_ve_direct));
        if (present("outminbatt")) apply(PARAM_OUT_MIN_BATT_DV,     x10("outminbatt"),            T(T_set_minimum_battery_voltage_0_60));
        applyCheck(PARAM_UV_EN,                  "uven",        T(T_set_uv_sensor));
        if (present("uvscale")) apply(PARAM_UV_AIN_SCALE_X1000,  scaled1000("uvscale"),
                                                                        T(T_set_uv_divider_scale_1_5));
        applyCheck(PARAM_UV_INDEX_EN,            "uvindexen",   T(T_set_uv_index_enable));
        if (present("uvslope")) apply(PARAM_UV_INDEX_SLOPE_X1000,scaled1000("uvslope"),
                                                                        T(T_set_uv_index_slope_0_30));
        if (present("uvoffset")) apply(PARAM_UV_INDEX_OFFSET_X1000,scaled1000("uvoffset"),
                                                                        T(T_set_uv_index_offset_10_to));
        applyCheck(PARAM_UV_CALIBRATED,          "uvcal",       T(T_set_uv_calibration_flag));
    }

    // Calibration factors directly as float — applyParam()'s x1000 integer
    // encoding (made for the 2-byte downlink value) would round 1.00584 to 1.006.
    if (present("rainmmtip")) {
        float rainTip = formArg("rainmmtip").toFloat();
        if (rainTip > 0.0f && rainTip <= 5.0f) gCfg.rainMmPerTip = rainTip;
        else addRejected(rejected, T(T_set_rain_per_tip_0_5));
    }
    if (present("windmspp")) {
        float windPps = formArg("windmspp").toFloat();
        if (windPps > 0.0f && windPps <= 10.0f) gCfg.windMsPerPps = windPps;
        else addRejected(rejected, T(T_set_wind_speed_per_pulse_s2));
    }

    // the 4.0.x box (a backup of it): the offsets in tenths, the factors in thousandths become the corrections of the station rows (params.cpp)
    auto tenths = [](const char* name) -> long { return lroundf(formArg(name).toFloat() * 10.0f); };
    if (present("caltemp"))  apply(PARAM_CAL_TEMP_DC,     tenths("caltemp"),     T(T_set_cal_temp));
    if (present("calhum"))   apply(PARAM_CAL_HUM_DPCT,    tenths("calhum"),      T(T_set_cal_hum));
    if (present("calpress")) apply(PARAM_CAL_PRESS_DHPA,  tenths("calpress"),    T(T_set_cal_press));
    if (present("calrain"))  apply(PARAM_CAL_RAIN_PERMIL, scaled1000("calrain"), T(T_set_cal_rain));
    if (present("calwind"))  apply(PARAM_CAL_WIND_PERMIL, scaled1000("calwind"), T(T_set_cal_wind));
    if (present("rfcal")) {
        char list[sizeof(gCfg.rfCal)];
        if (rfCalParseText(formArg("rfcal").c_str(), list, sizeof(list))) {
            strlcpy(gCfg.rfCal, list, sizeof(gCfg.rfCal));
            calMigrateRfList(gCfg.rfCal, sizeof(gCfg.rfCal));   // offsets and gains of a (4.0.x) backup become the corrections of the ★ sensors' values
        } else addRejected(rejected, T(T_set_cal_rf));
    }
    // the sensor table's Correction fields (rfco_<ID> = what the row showed): a row whose values were
    // changed replaces that sensor's entry, after the text above, so the row wins for that sensor;
    // an unchanged row (or a sensor without a row) leaves the entry as it is
    for (int i = 0; i < server.args(); i++) {
        const String n = server.argName(i);
        if (!n.startsWith("rfco_")) continue;
        const String ids = n.substring(strlen("rfco_"));
        const uint32_t cid = (uint32_t)strtoul(ids.c_str(), nullptr, 16);
        if (!cid) continue;
        static const char keys[RFCF_N] = { 't', 'h', 'r', 'w', 'u', 'l', 'a', 'b' };
        String f[RFCF_N], snap;
        for (int k = 0; k < RFCF_N; k++) {
            const String an = String("rfc") + keys[k] + "_" + ids;
            snap += '|';
            if (formHas(an)) { f[k] = formArg(an.c_str()); f[k].trim(); snap += f[k]; }
        }
        const String pn = String("rfcp_") + ids;
        const int preset = formHas(pn) ? (int)formArg(pn.c_str()).toInt() : 0;
        if (formHas(pn)) snap += String(preset);
        if (snap == server.arg(i)) continue;   // unchanged
        const char* fp[RFCF_N];
        for (int k = 0; k < RFCF_N; k++) fp[k] = f[k].c_str();
        char list[sizeof(gCfg.rfCal)];
        if (rfCalSetFields(gCfg.rfCal, cid, fp, preset, list, sizeof(list))) strlcpy(gCfg.rfCal, list, sizeof(gCfg.rfCal));
        else addRejected(rejected, T(T_set_cal_rf));
    }
    applyNum(PARAM_SUN_METHOD, "sunmethod", T(T_set_sun_method));
    if (present("sunluxf")) {   // lx per W/m2, empty = off
        const String t = formArg("sunluxf");
        char* end = nullptr;
        const float v = strtof(t.c_str(), &end);
        if (t.isEmpty()) apply(PARAM_SUN_LUX_FACTOR10, 0, T(T_set_sun_lux_factor));
        else if (*end != '\0' || !isfinite(v) || v < 0.0f || v > 3000.0f) addRejected(rejected, T(T_set_sun_lux_factor));
        else apply(PARAM_SUN_LUX_FACTOR10, lroundf(v * 10.0f), T(T_set_sun_lux_factor));
    }
    applyNum(PARAM_PRESS_REDUCTION, "pressred", T(T_set_press_red));
    if (present("windh")) {   // the anemometer's height, 1.0 .. 30.0 m
        const String t = formArg("windh");
        char* end = nullptr;
        const float v = strtof(t.c_str(), &end);
        const long h10 = isfinite(v) ? lroundf(v * 10.0f) : 0;
        if (t.isEmpty() || *end != '\0' || !LIM_WIND_HEIGHT10.has((int)h10)) addRejected(rejected, T(T_set_wind_height));
        else gCfg.windHeight10 = (int)h10;
    }
    {   // rain start values: only a value typed in (it differs from the one shown)
        static const char* const keys[3] = { "rainweek", "rainmonth", "rainyear" };
        static const TextId labels[3] = { T_set_rain_start_week, T_set_rain_start_month, T_set_rain_start_year };
        float mm[3] = { -1.0f, -1.0f, -1.0f };
        bool any = false;
        for (int k = 0; k < 3; k++) {
            if (!present(keys[k])) continue;
            String v = formArg(keys[k]);
            v.trim();
            if (v == formRaw(String(keys[k]) + "_o")) continue;
            v.replace(',', '.');
            char* end = nullptr;
            const double x = strtod(v.c_str(), &end);
            if (!v.length() || *end || !(x >= 0.0) || x > 1e5) { addRejected(rejected, T(labels[k])); continue; }
            mm[k] = (float)(x / rainForOutput(1.0f, gCfg));
            any = true;
        }
        if (any && !rainPeriodsSet(mm[0], mm[1], mm[2])) addRejected(rejected, T(T_set_rain_start_noclock));
    }
    {   // built-in OLED (live)
        bool dummy = false;
        int v;
        v = gCfg.dispMode;      storeInt(v, "dispmode", LIM_DISP_MODE.lo, LIM_DISP_MODE.hi, T(T_set_disp_mode), rejected, dummy);   gCfg.dispMode = v;
        v = gCfg.dispMinutes;   storeInt(v, "dispmin", LIM_DISP_MINUTES.lo, LIM_DISP_MINUTES.hi, T(T_set_disp_min), rejected, dummy);   gCfg.dispMinutes = v;
        v = gCfg.dispRotateSec; storeInt(v, "disprot", LIM_DISP_ROTATE_SEC.lo, LIM_DISP_ROTATE_SEC.hi, T(T_set_disp_rot), rejected, dummy);    gCfg.dispRotateSec = v;
        v = gCfg.dispContrast;  storeInt(v, "dispcon", LIM_DISP_CONTRAST.lo, LIM_DISP_CONTRAST.hi, T(T_set_disp_con), rejected, dummy);   gCfg.dispContrast = v;
        v = gCfg.dispNightFrom; storeInt(v, "dispnf", LIM_HOUR.lo, LIM_HOUR.hi, T(T_set_disp_nf), rejected, dummy);      gCfg.dispNightFrom = v;
        v = gCfg.dispNightTo;   storeInt(v, "dispnt", LIM_HOUR.lo, LIM_HOUR.hi, T(T_set_disp_nt), rejected, dummy);      gCfg.dispNightTo = v;
        v = gCfg.saverMode;     storeInt(v, "svmode", LIM_SAVER_MODE.lo, LIM_SAVER_MODE.hi, T(T_set_disp_sv), rejected, dummy);       gCfg.saverMode = v;
        v = gCfg.saverMin;      storeInt(v, "svmin", LIM_SAVER_MIN.lo, LIM_SAVER_MIN.hi, T(T_set_disp_svmin), rejected, dummy);    gCfg.saverMin = v;
        v = gCfg.saverSec;      storeInt(v, "svsec", LIM_SAVER_SEC.lo, LIM_SAVER_SEC.hi, T(T_set_disp_svsec), rejected, dummy);    gCfg.saverSec = v;
        v = gCfg.dispFlip;      storeInt(v, "dispflip", 0, 1, T(T_set_disp_flip), rejected, dummy);   gCfg.dispFlip = v;
        v = gCfg.dispLed;       storeInt(v, "displed", LIM_DISP_LED.lo, LIM_DISP_LED.hi, T(T_set_disp_led), rejected, dummy); gCfg.dispLed = v;   // live
        v = gCfg.measureSec;    storeInt(v, "measuresec", LIM_MEASURE_SEC.lo, LIM_MEASURE_SEC.hi, T(T_set_measure_cycle), rejected, dummy); gCfg.measureSec = v;   // live
        if (present("dispmode")) {   // the display tab was in the form: unticked boxes are not sent
            gCfg.dispBattery = checked("dispbat") ? 1 : 0;
        }
        if (present("inashunt")) {   // further I2C sensors (i2c_extra.h); the field is shown only for an INA chip found or a value set
            const long sh = formArg("inashunt").toInt();
            if (sh >= 1 && sh <= 10000) gCfg.inaShuntMohm = (int)sh; else addRejected(rejected, T(T_set_ina_shunt));
        }
        if (present("i2crescan")) sensorsAirRescan();
        {   // the ADS1115 inputs (shown only for a chip found or an input set)
            bool changed = false;
            for (int ch = 0; ch < ADS_CHANNELS; ch++) {
                char n[8];
                snprintf(n, sizeof(n), "ain%dn", ch);
                if (!present(n)) continue;
                AinDef d;
                ainClean(formArg(n).c_str(), d.name, sizeof(d.name));
                snprintf(n, sizeof(n), "ain%du", ch); ainClean(formArg(n).c_str(), d.unit, sizeof(d.unit));
                const char sfx[4] = { 'a', 'b', 'x', 'y' };
                float* v[4] = { &d.v0, &d.v1, &d.x0, &d.x1 };
                bool ok = true;
                for (int k = 0; k < 4; k++) {
                    snprintf(n, sizeof(n), "ain%d%c", ch, sfx[k]);
                    String t = formArg(n); t.trim(); t.replace(',', '.');
                    char* e;
                    *v[k] = strtof(t.c_str(), &e);
                    if (!t.length() || *e || !isfinite(*v[k])) ok = false;
                }
                if (d.on() && (!ok || d.v0 == d.v1)) { addRejected(rejected, TF(T_set_ain_input, String(ch + 1)).c_str()); continue; }
                char s[sizeof(gCfg.ain[0])];
                ainFormat(d, s, sizeof(s));
                if (strcmp(s, gCfg.ain[ch])) { strlcpy(gCfg.ain[ch], s, sizeof(gCfg.ain[ch])); changed = true; }
            }
        }
        applyNetForm(rejected);   // network sensors (net_sensor.h, live)
        applyCompForm(rejected);  // computed sensors (computed.h, live)
        if (present("vsen")) applyVirtualSensorForm(rejected);   // virtual sensors (vsensor.h, live)
        // the station values' references after the network / computed / virtual sensors: a restore brings both, and a reference is
        // checked against the sensor it names as the form leaves it (a network sensor's format decides whether it has natural values)
        {   // the station values' references (station_ref.h): the stored form is the option value
            const TextId labels[SV_COUNT] = { T_set_src_temp, T_set_source_wind, T_set_source_rain, T_set_source_uv, T_set_source_light, T_opt_source_pressure, T_set_src_hum };
            for (int sv = 0; sv < SV_COUNT; sv++) {
                char field[16]; snprintf(field, sizeof(field), "sv_%s", svName((StationValue)sv));
                if (!formHas(field)) continue;
                const String v = formArg(field);
                SvWhy why;
                char path[96];
                if (svRefCheck((StationValue)sv, v.c_str(), why, path, sizeof(path))) { if (strcmp(v.c_str(), gCfg.stationRef[sv])) svSetRef(sv, v.c_str()); continue; }
                const String label = T(labels[sv]);
                const String msg = why == SVW_CYCLE ? TF(T_set_sv_rej_cycle, label, String(path)) :
                                   TF(why == SVW_QUANTITY ? T_set_sv_rej_quantity : why == SVW_CHOOSE_VALUES ? T_set_sv_rej_choose_values : T_set_sv_rej_unknown, label);
                addRejected(rejected, msg.c_str());
                strlcpy(gSvRefusal[sv], msg.c_str(), sizeof(gSvRefusal[sv]));
            }
        }
        for (int df = 0; df < DF_COUNT; df++) {   // the derived fields' own value (-1) and inputs (station_derived.h): checked like the station values
            const DfInfo& f = DF_INFO[df];
            for (int in = -1; in < f.nIn; in++) {
                char field[24];
                if (in < 0) snprintf(field, sizeof field, "dfo_%s", f.key); else snprintf(field, sizeof field, "dfi_%s_%s", f.key, f.inName[in]);
                if (!formHas(field)) continue;
                const String v = formArg(field);
                SvWhy why;
                char path[96];
                if (dfRefCheck(df, in, v.c_str(), why, path, sizeof(path))) { dfSetRef(df, in, v.c_str()); continue; }
                String label = T(DF_LABEL[df]);
                if (in >= 0) { label += " ("; label += f.inName[in]; label += ")"; }
                const String msg = why == SVW_CYCLE ? TF(T_set_sv_rej_cycle, label, String(path)) : TF(why == SVW_QUANTITY ? T_set_sv_rej_quantity : T_set_sv_rej_unknown, label);
                addRejected(rejected, msg.c_str());
                strlcpy(gDfRefusal, msg.c_str(), sizeof(gDfRefusal));
                gDfRefusalOf = (int8_t)df;
            }
        }
        for (int part = 0; part < 2; part++) {   // the wind's gust / direction (a single value as the wind): empty or one value of a sensor
            const char* field = part ? "sv_windd" : "sv_windg";
            if (!formHas(field)) continue;
            const String v = formArg(field);
            SvWhy why;
            char path[96];
            if (windPartCheck(part, v.c_str(), why, path, sizeof(path))) { if (strcmp(v.c_str(), gCfg.windPartRef[part])) svSetWindPart(part, v.c_str()); continue; }
            const String label = T(part ? T_set_wind_part_dir : T_set_wind_part_gust);
            const String msg = why == SVW_CYCLE ? TF(T_set_sv_rej_cycle, label, String(path)) : TF(why == SVW_QUANTITY ? T_set_sv_rej_quantity : T_set_sv_rej_unknown, label);
            addRejected(rejected, msg.c_str());
            strlcpy(gSvRefusal[SV_WIND], msg.c_str(), sizeof(gSvRefusal[SV_WIND]));
        }
        for (int k = 0; k < OLED_CUSTOM_COUNT; k++) {   // custom screens (oled_custom.h)
            char n[8];
            snprintf(n, sizeof(n), "dc%dt", k);
            if (!present(n)) continue;
            OledCustom& c = gCfg.dispCustom[k];
            bool fit = true;   // placeholders in the stored form (phStore()); a cut line is refused, not stored broken
            String v = phStore(formArg(n), sizeof(c.title), fit);
            if (fit) oledCustomClean(v.c_str(), c.title, sizeof(c.title));
            else addRejected(rejected, T(T_set_disp_cust_title));
            snprintf(n, sizeof(n), "dc%dm", k);
            if (present(n)) c.layout = formArg(n).toInt() == OCL_BIG ? OCL_BIG : OCL_SMALL;   // a partial POST keeps it
            for (int j = 0; j < OLED_CUSTOM_LINES; j++) {
                snprintf(n, sizeof(n), "dc%dl%d", k, j);
                if (!present(n)) continue;
                v = phStore(formArg(n), sizeof(c.line[j]), fit);
                if (fit) oledCustomClean(v.c_str(), c.line[j], sizeof(c.line[j]));
                else addRejected(rejected, T(T_set_disp_cust_line));
            }
        }
        if (present("dsp0")) {
            int mask = 0;
            for (int k = 0; k < OS_COUNT; k++) { char n[8]; snprintf(n, sizeof(n), "dsp%d", k); if (checked(n)) mask |= 1 << k; }
            gCfg.dispScreens = mask ? mask : 1;   // none ticked: the classic screen
        }
    }

    {   // own access point (wifi_ap.h, live): no mode without a valid password
        bool dummy = false;
        storeText(gCfg.apSsid, "apssid", dummy);
        int v = gCfg.apChannel; storeInt(v, "apchan", LIM_AP_CHANNEL.lo, LIM_AP_CHANNEL.hi, T(T_set_ap_chan), rejected, dummy); gCfg.apChannel = v;
        int mode = gCfg.apMode; storeInt(mode, "apmode", AP_OFF, AP_ALWAYS, T(T_set_ap_mode), rejected, dummy);
        if (wnet == 1) mode = AP_ALWAYS;
        else if (wnet == 0 && mode == AP_ALWAYS) mode = AP_FALLBACK;   // the Wi-Fi network chosen: the access point only as its fallback
        const String pw = present("appass") ? formRaw("appass") : String(gCfg.apPass);   // not trimmed: spaces may be part of it
        if ((pw.length() || mode != AP_OFF) && !apPassValid(pw.c_str())) {
            addRejected(rejected, T(T_set_ap_pass));   // both keep their stored values
        } else {
            strlcpy(gCfg.apPass, pw.c_str(), sizeof(gCfg.apPass));
            gCfg.apMode = mode;
        }
    }

    bool ignored = false;   // "changed" sink for live fields (no restart needed)
    if (present("gnsstime")) gCfg.gnssTime = (int)checked("gnsstime");
    if (present("gnssloc")) gCfg.gnssLoc = checked("gnssloc") ? (gCfg.gnssLoc ? gCfg.gnssLoc : 1) : 0;   // ticked keeps "once" (2), ticking an off box gives "follow" (1)
    int altitude = gCfg.altitudeM;
    if (!(formHas("altitude") && formArg("altitude").isEmpty()))   // an empty field leaves it as it is (a new node has none: stays none)
        storeInt(altitude, "altitude", LIM_ALTITUDE_M.lo, LIM_ALTITUDE_M.hi, T(T_set_altitude_0_4000_m), rejected, ignored);
    gCfg.altitudeM = altitude;

    // ---- live: weather networks, time, admin password ----
    bool timeChanged = false;
    wxUploadLock();
    storeCoord(gCfg.latitude,  "lat", 90.0f,  "latitude", rejected);
    storeCoord(gCfg.longitude, "lon", 180.0f, "longitude", rejected);
    storeText  (gCfg.awekasUser,   "awkuser", ignored);
    storeSecret(gCfg.awekasPass,   "awkpass", ignored);
    storeInt   (gCfg.awekasIntervalSec, "awkint", LIM_WX_NET_SLOW_SEC.lo, LIM_WX_NET_SLOW_SEC.hi, T(T_set_awekas_interval_300_3600_s), rejected, ignored);
    wxUploadUnlock();
    // Outside wxUploadLock: the sensor tables, value metadata, alarms, custom uploads and output fields have locks of their
    // own, and wxMutex is a leaf (locks.h) - taking them under it deadlocked against the upload task (GitHub #27).
    {   // board sensors (board_sensors.h): name, custom ID, ROM binding (backup / restore), forget
        static const TextId WHY[] = { T_set_custom_id_taken, T_set_custom_id_empty, T_set_custom_id_too_long,
            T_set_custom_id_chars, T_set_custom_id_looks_internal, T_set_custom_id_looks_legacy,
            T_set_custom_id_builtin, T_set_custom_id_builtin_start };
        // a custom ID: "" = the default; else valid and not used by a ★ or another board sensor
        auto takeId = [&](int index, const String& raw) {
            String v = raw; v.trim();
            char cur[BS_ID_MAX + 1], def[BS_ID_MAX + 1];
            btGetId(index, cur, sizeof(cur)); btDefaultId(index, def, sizeof(def));
            if (v == cur || (!v.length() && !strcmp(cur, def))) return;
            if (v.length()) {
                const LsIdProblem code = lsCustomIdCheck(v.c_str());
                const char* why = code != LS_ID_OK ? T(WHY[code]) : nullptr;
                if (!why && btIdTaken(v.c_str(), index)) why = T(T_set_custom_id_taken);
                if (why) { addRejected(rejected, (String(T(T_set_th_custom_id)) + " " + v + ": " + why).c_str()); return; }
            }
            if (!compCustomIdRenameFits(cur, v.length() ? v.c_str() : def)) {   // a formula naming it would not fit: the ID stays
                addRejected(rejected, (String(T(T_set_th_custom_id)) + " " + (v.length() ? v : String(def)) + ": " + T(T_cs_err_rename_long)).c_str());
                return;
            }
            char before[BS_ID_MAX + 1];
            strlcpy(before, cur, sizeof(before));
            if (!btSetId(index, v.c_str())) { addRejected(rejected, (String(T(T_set_th_custom_id)) + " " + v).c_str()); return; }
            char after[BS_ID_MAX + 1];
            btGetId(index, after, sizeof(after));
            compCustomIdRenamed(before, after);   // the computed formulas that name it follow
        };
        char k[8];
        for (int s = 0; s < BS_PROBES; s++) {
            snprintf(k, sizeof(k), "bpr%d", s);
            if (formHas(k)) {   // "28-FF641E0F1B2C3D" (or 16 hex digits); a restore puts the binding back
                String r = formArg(k); r.replace("-", "");
                if (r.length() == 16 && isHex(r, 16)) {
                    const uint64_t rom = strtoull(r.c_str(), nullptr, 16);
                    for (int t = 0; t < BS_PROBES; t++) if (t != s && gCfg.probeRom[t] == rom) gCfg.probeRom[t] = 0;   // one slot per probe
                    gCfg.probeRom[s] = rom;
                }
            }
            snprintf(k, sizeof(k), "bpn%d", s);
            if (formHas(k)) { String v = formArg(k); v.trim(); btSetName(btIndexOfProbe(s), v.c_str()); }
            snprintf(k, sizeof(k), "bpi%d", s);
            if (formHas(k)) takeId(btIndexOfProbe(s), formArg(k));
            snprintf(k, sizeof(k), "bpf%d", s);
            if (checked(k)) { gCfg.probeRom[s] = 0; lsEdit([&](LogicalSensorTable& t) { btReset(t, btIndexOfProbe(s)); }); }   // forget: the slot is free
        }
        for (int i = 0; i < BT_PCB_COUNT; i++) {   // the PCB inputs: name and custom ID only
            snprintf(k, sizeof(k), "bpcn%d", i);
            if (formHas(k)) { String v = formArg(k); v.trim(); btSetName(btIndexOfPcb(i), v.c_str()); }
            snprintf(k, sizeof(k), "bpci%d", i);
            if (formHas(k)) takeId(btIndexOfPcb(i), formArg(k));
        }
        for (int i = 0; i < AIR_CHIP_COUNT; i++) {
            snprintf(k, sizeof(k), "bcn%d", i);
            if (formHas(k)) { String v = formArg(k); v.trim(); btSetName(btIndexOfChip(i), v.c_str()); }
            snprintf(k, sizeof(k), "bci%d", i);
            if (formHas(k)) takeId(btIndexOfChip(i), formArg(k));
        }
    }
    takeBackupValues(rejected);   // a restore: the value settings of the file (version 4), after the sensor table
    takeCorrections(rejected); // the corrections of the values (value_meta.h)
    takeValueMeta(rejected);   // the values' quantity (and the old output tick: the four legacy bits) (value_meta.h)
    takeOutputBits(rejected);  // the output selection of the free outputs (out_names.h)
    takeHistory(rejected);     // the values recorded in the chart history (hist_cfg.h)
    takeViewTicks(rejected);   // the sliding windows of the views (view_state.h)
    takeRecordTicks(rejected); // the values with records (records.h)
    histPrune();               // ... of sensors that are gone leave it
    recordsPrune();            // likewise their records
    applyDashForm(rejected);   // the dashboard's charts (dash_cfg.h)
    {   // the fields of the fixed outputs (out_fields.h): of<target>_<field id>, stored as orefs; the snow-free distance of the snow field
        if (present("lww1")) {   // the 4-byte choice of the LoRaWAN custom fields (payload_fields.h): bit n = custom field n + 1
            int mask = 0;
            for (int k = 0; k < LW_CUSTOM_MAX; k++) { char n[8]; snprintf(n, sizeof n, "lww%d", k + 1); if (checked(n)) mask |= 1 << k; }
            gCfg.lwWide = mask;
        }
        // the free WeeWX columns (weewx_free.h): the names and values before this POST, to stamp a row whose meaning changes
        std::unique_ptr<WxFreeForm> wxf(formHas("wxfn1") ? new (std::nothrow) WxFreeForm() : nullptr);
        if (wxf) {
            weewxFreeGet(wxf->old);
            for (int k = 0; k < WX_FREE_ROWS; k++) orefsRefOf(OFT_WEEWX, WX_FIXED_FIELDS + k, wxf->oldRef[k], VR_TEXT_MAX);
        }
        for (int t = 0; t < OFT_COUNT; t++) {
            const OfTable tab = ofFields(t);
            for (int i = 0; i < tab.n; i++) {
                char n[40];
                snprintf(n, sizeof n, "of%d_%s", t, tab.f[i].id);
                if (!formHas(n)) continue;
                String v = formArg(n);
                v.trim();
                char stored[VR_TEXT_MAX];
                if (!v.length() || v == "auto" || v.startsWith("station.")) strlcpy(stored, v.c_str(), sizeof stored);
                else {   // a sensor's custom ID -> its internal ID ("garten.temp" -> "@L3F9A2C.temp")
                    bool fit = true;
                    String st = phStore(String("{") + v + "}", sizeof(stored) + 2, fit);
                    if (st.startsWith("{") && st.endsWith("}")) st = st.substring(1, st.length() - 1);
                    if (!fit) { addRejected(rejected, TF(T_of_bad, String(OF_TARGET_KEYS[t])).c_str()); continue; }
                    strlcpy(stored, st.c_str(), sizeof stored);
                }
                char cur[VR_TEXT_MAX];
                orefsRefOf(t, i, cur, sizeof cur);
                if (strcmp(cur, stored) && !orefsSet(t, i, stored)) addRejected(rejected, TF(T_of_bad, String(OF_TARGET_KEYS[t])).c_str());
            }
        }
        if (wxf) takeWeewxFree(*wxf, rejected);
        {   // an old backup (4.0.x) carries the extra values as xsrc0..16: converted like the first start
            bool legacy = false;
            for (int i = 0; i < CMX_COUNT; i++) {
                char n[8];
                snprintf(n, sizeof(n), "xsrc%d", i);
                        if (!formHas(n)) continue;
                const String v = formArg(n);
                if (cmExtraValid(i, v.c_str())) { strlcpy(gLegacyExtra[i], v.c_str(), sizeof(gLegacyExtra[i])); legacy = true; }
            }
            if (legacy) configApplyExtraRefs(true);
        }
            int snow0 = gCfg.extraSnowZeroMm;
        storeInt(snow0, "xsnz", LIM_SNOW_ZERO_MM.lo, LIM_SNOW_ZERO_MM.hi, T(T_set_extra_snow_zero_range), rejected, ignored);
        gCfg.extraSnowZeroMm = (uint16_t)snow0;
    }
    applyAlarmForm(rejected);
    applyCustomUploadForm(rejected);
    wxUploadLock();   // again: the weather networks, update check, InfluxDB, WeeWX and time fields the upload task reads
    storeText  (gCfg.wuStationId,  "wuid",    ignored);
    storeSecret(gCfg.wuStationKey, "wukey",   ignored);
    storeInt   (gCfg.wuIntervalSec, "wuint", LIM_WX_NET_FAST_SEC.lo, LIM_WX_NET_FAST_SEC.hi, T(T_set_weather_underground_interval_60_3600), rejected, ignored);
    storeText  (gCfg.wcloudId,     "wcid",    ignored);
    storeSecret(gCfg.wcloudKey,    "wckey",   ignored);
    storeInt   (gCfg.wcloudIntervalSec, "wcint", LIM_WX_NET_FAST_SEC.lo, LIM_WX_NET_FAST_SEC.hi, T(T_set_weathercloud_interval_60_3600_s), rejected, ignored);
    storeText  (gCfg.wnetproId,    "wnpid",   ignored);
    storeSecret(gCfg.wnetproKey,   "wnpkey",  ignored);
    storeInt   (gCfg.wnetproIntervalSec, "wnpint", LIM_WX_NET_FAST_SEC.lo, LIM_WX_NET_FAST_SEC.hi, T(T_set_wetternetzwerk_pro_interval_60_3600), rejected, ignored);
    storeText  (gCfg.hwaId,        "hwaid",   ignored);
    storeSecret(gCfg.hwaPass,      "hwapw",   ignored);
    storeInt   (gCfg.hwaIntervalSec, "hwaint", LIM_WX_NET_SLOW_SEC.lo, LIM_WX_NET_SLOW_SEC.hi, T(T_set_hwa_interval_300_3600), rejected, ignored);
    storeText  (gCfg.windyId,      "windyid", ignored);
    storeSecret(gCfg.windyPass,    "windypw", ignored);
    storeInt   (gCfg.windyIntervalSec, "windyint", LIM_WX_NET_SLOW_SEC.lo, LIM_WX_NET_SLOW_SEC.hi, T(T_set_windy_interval_300_3600_s), rejected, ignored);
    storeText  (gCfg.osemBoxId,    "osemid",  ignored);
    storeSecret(gCfg.osemToken,    "osemtok", ignored);
    storeText  (gCfg.osemSensors,  "osemmap", ignored);
    storeInt   (gCfg.osemIntervalSec, "osemint", LIM_WX_NET_FAST_SEC.lo, LIM_WX_NET_FAST_SEC.hi, T(T_set_opensensemap_interval_60_3600_s), rejected, ignored);
    storeText  (gCfg.wowSiteId,    "wowid",   ignored);
    storeSecret(gCfg.wowPin,       "wowpin",  ignored);
    storeInt   (gCfg.wowIntervalSec, "wowint", LIM_WX_NET_SLOW_SEC.lo, LIM_WX_NET_SLOW_SEC.hi, T(T_set_wow_int), rejected, ignored);
    if (present("cwopcall")) {   // CWOP ID or callsign: A-Z 0-9 and "-", stored upper case
        String v = formArg("cwopcall"); v.toUpperCase();
        bool okCall = v.length() <= 9;
        for (size_t k = 0; k < v.length(); k++) if (!isalnum((unsigned char)v[k]) && v[k] != '-') okCall = false;
        if (okCall) strlcpy(gCfg.cwopCall, v.c_str(), sizeof(gCfg.cwopCall));
        else addRejected(rejected, T(T_set_cwop_call));
    }
    if (present("cwopsrv")) {   // APRS-IS server "host[:port]", empty = the CWOP default
        String v = formArg("cwopsrv"); v.trim();
        char h[sizeof gCfg.cwopServer]; unsigned p;
        if (v.isEmpty() || aprsServerParse(v.c_str(), h, sizeof h, p)) strlcpy(gCfg.cwopServer, v.c_str(), sizeof(gCfg.cwopServer));
        else addRejected(rejected, T(T_set_cwop_server));
    }
    storeInt   (gCfg.cwopPasscode,  "cwoppass", LIM_CWOP_PASSCODE.lo, LIM_CWOP_PASSCODE.hi, T(T_set_cwop_pass), rejected, ignored);
    storeInt   (gCfg.cwopIntervalSec, "cwopint", LIM_WX_NET_SLOW_SEC.lo, LIM_WX_NET_SLOW_SEC.hi, T(T_set_cwop_int), rejected, ignored);
    if (present("updchk")) gCfg.updateCheckEn = checked("updchk");
    if (present("updbeta")) {   // the offer follows the new choice at once (with the daily check on; else on "Check now")
        const bool was = gCfg.updateBeta;
        gCfg.updateBeta = checked("updbeta");
        if (gCfg.updateBeta != was && gCfg.updateCheckEn) wxUpdateCheckNow();   // lock-free: we hold wxUploadLock here
    }
    if (present("updurl")) {   // an http(s) URL, or empty (no check)
        const String u = formArg("updurl");
        if (u.isEmpty() || u.startsWith("http://") || u.startsWith("https://")) storeText(gCfg.updateUrl, "updurl", ignored);
        else if (gCfg.updateCheckEn) addRejected(rejected, T(T_set_version_list_url_http_https));
    }

    if (present("uiflash")) gCfg.uiFlashEn = checked("uiflash");
    if (present("uiage"))   gCfg.uiAgeEn   = checked("uiage");

    if (present("influxen")) gCfg.influxEn = checked("influxen");
    storeText  (gCfg.influxUrl,         "influxurl", ignored);
    storeSecret(gCfg.influxToken,       "influxtok", ignored);
    storeText  (gCfg.influxMeasurement, "influxmeas", ignored);
    { int v = gCfg.influxIntervalSec; storeInt(v, "influxint", LIM_INFLUX_SEC.lo, LIM_INFLUX_SEC.hi, T(T_set_influx_int), rejected, ignored); gCfg.influxIntervalSec = v; }

    if (present("ultxen")) gCfg.linkTxEn = checked("ultxen");
    { int v = gCfg.linkTxSec; storeInt(v, "ultxsec", LIM_UL_INTERVAL_SEC.lo, LIM_UL_INTERVAL_SEC.hi, T(T_set_ul_int), rejected, ignored); gCfg.linkTxSec = v; }
    { int v = gCfg.linkTxSf;  storeInt(v, "ultxsf", LIM_UL_SF.lo, LIM_UL_SF.hi, T(T_set_ul_sf), rejected, ignored); gCfg.linkTxSf = v; }
    { int v = gCfg.linkTxDbm; storeInt(v, "ultxdbm", LIM_UL_POWER_DBM.lo, LIM_UL_POWER_DBM.hi, T(T_set_ul_power), rejected, ignored); gCfg.linkTxDbm = v; }
    {   // the key: 32 hex digits; an invalid one is refused and the stored one stays
        char kept[sizeof(gCfg.linkTxKey)];
        memcpy(kept, gCfg.linkTxKey, sizeof(kept));
        storeSecret(gCfg.linkTxKey, "ultxkey", ignored);
        if (gCfg.linkTxKey[0] && !ulKeyValid(gCfg.linkTxKey)) { memcpy(gCfg.linkTxKey, kept, sizeof(kept)); addRejected(rejected, T(T_set_ul_bad_key)); }
        memset(kept, 0, sizeof(kept));
    }
    if (present("weewxen"))   gCfg.weewxEn      = checked("weewxen");
    if (present("weewxpers")) gCfg.weewxPersist = checked("weewxpers");
    {
        int v = gCfg.weewxIntervalMin;
        storeInt(v, "weewxint", 1, 15, T(T_set_weewx_int), rejected, ignored);
        if (wxIntervalValid((uint8_t)v)) gCfg.weewxIntervalMin = v; else addRejected(rejected, T(T_set_weewx_int));
    }
    { int v = gCfg.weewxDays;      storeInt(v, "weewxdays", LIM_WEEWX_RAM_DAYS.lo, LIM_WEEWX_RAM_DAYS.hi,  T(T_set_weewx_days),  rejected, ignored); gCfg.weewxDays = v; }
    { int v = gCfg.weewxFlashDays; storeInt(v, "weewxfdays", LIM_WEEWX_FLASH_DAYS.lo, LIM_WEEWX_FLASH_DAYS.hi, T(T_set_weewx_fdays), rejected, ignored); gCfg.weewxFlashDays = v; }
    if (present("tz")) {
        if (formArg("tz").isEmpty()) addRejected(rejected, T(T_set_time_zone));
        else                         storeText(gCfg.timeZone, "tz", timeChanged);
    }
    if (present("ntp")) {
        if (formArg("ntp").isEmpty()) addRejected(rejected, T(T_set_ntp_server));
        else                          storeText(gCfg.ntpServer, "ntp", timeChanged);
    }
    wxUploadUnlock();
    if (timeChanged) timeSyncReconfigure();
    if (present("syslog")) {   // remote syslog: empty = off, else host or host:port
        String v = formArg("syslog");
        v.trim();
        char h[65];
        uint16_t p;
        if (v.length() && !syslogParseTarget(v.c_str(), h, sizeof(h), p)) addRejected(rejected, T(T_set_syslog));
        else if (strcmp(gCfg.syslogHost, v.c_str()) != 0) {
            strlcpy(gCfg.syslogHost, v.c_str(), sizeof(gCfg.syslogHost));
            syslogReconfigure();   // after the write: the task reads the new target
        }
    }
    // Not clearable: an empty admin password would lock this page out.
    storeSecret(gCfg.webAdminPass, "webadminpw", ignored, SecretClear::NEVER);
    if (wizardOpenPost && gCfg.webAdminPass[0]) {   // the password was just set in the open wizard: this browser may finish it
        if (!wizSession[0]) snprintf(wizSession, sizeof(wizSession), "wnWiz=%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
        server.sendHeader("Set-Cookie", String(wizSession) + "; Path=/; HttpOnly; SameSite=Strict");
    }
    // Wireless sensor states (rf_sensors.cpp picks up changes on its next loop):
    // the hidden list as text first, then the table's selects - each
    // only if changed against the state the page showed (rfso_*), so an edit of
    // the text field is not undone by the unchanged selects - then a move.
    // ★ = a logical sensor (lsensors.h): its name and minimum signal are
    // in its entry; rfNames / rfMinRssi hold those of received-only sensors.
    // The table is private (lsensors.h): every read and write below goes through its accessors, which hold the lock.
    rfListsEdit([&] { storeText(gCfg.rfIgnore, "rfignore", ignored); });   // the hidden list / minimum signals: only under the lists' lock (rf_sensors.h RfIdLists)
    if (present("rfnames") && formArg("rfnames") != gCfg.rfNames) {   // the names as text (also: settings restore)
        String all = formArg("rfnames");
        char tmp[sizeof(gCfg.rfNames)] = "";
        bool okNames = true;
        for (int p = 0; p < (int)all.length();) {   // "ID:name|ID:name", each entry cleaned
            int bar = all.indexOf('|', p);
            if (bar < 0) bar = all.length();
            String e = all.substring(p, bar);
            p = bar + 1;
            int c = e.indexOf(':');
            if (c <= 0) continue;
            char* end = nullptr;
            const uint32_t nid = (uint32_t)strtoul(e.substring(0, c).c_str(), &end, 16);
            if (!nid || *end) { okNames = false; continue; }
            if (!rfNameSet(tmp, sizeof(tmp), nid, e.substring(c + 1).c_str())) okNames = false;
        }
        if (okNames) strlcpy(gCfg.rfNames, tmp, sizeof(gCfg.rfNames));
        else addRejected(rejected, T(T_set_names_as_text));
    }
    for (int i = 0; i < server.args(); i++) {   // a name typed into the sensor table
        String n = server.argName(i);
        if (!n.startsWith("rfname_")) continue;
        const uint32_t nid = (uint32_t)strtoul(n.c_str() + strlen("rfname_"), nullptr, 16);
        String v = server.arg(i);
        if (!nid || v == rfNameOf(nid)) continue;
        LogicalSensor le;
        int ls;
        if (lsGetBySourceId(nid, le, &ls)) {
            char nmClean[LS_DISPLAY_NAME_MAX + 1];
            snprintf(nmClean, sizeof(nmClean), "%s", v.c_str());
            rfNameClean(nmClean);
            lsSetDisplayName(ls, nmClean);
        } else if (!rfNameSet(gCfg.rfNames, sizeof(gCfg.rfNames), nid, v.c_str())) addRejected(rejected, T(T_set_th_name));
    }
    if (present("rfminrssi") && formArg("rfminrssi") != gCfg.rfMinRssi) {   // minimum signal as text (also: settings restore)
        String all = formArg("rfminrssi");
        char tmp[sizeof(gCfg.rfMinRssi)] = "";
        bool okMr = true;
        for (int p = 0; p < (int)all.length();) {   // "ID:dBm|ID:dBm"
            int bar = all.indexOf('|', p);
            if (bar < 0) bar = all.length();
            String e = all.substring(p, bar);
            p = bar + 1;
            e.trim();
            if (!e.length()) continue;
            int c = e.indexOf(':');
            char* end = nullptr;
            const uint32_t nid = c > 0 ? (uint32_t)strtoul(e.substring(0, c).c_str(), &end, 16) : 0;
            int dbm;
            if (c <= 0 || !nid || *end || !rfMinRssiParse(e.substring(c + 1).c_str(), dbm)) { okMr = false; continue; }
            if (!rfMinRssiSet(tmp, sizeof(tmp), nid, dbm)) okMr = false;
        }
        if (okMr) rfListsEdit([&] { strlcpy(gCfg.rfMinRssi, tmp, sizeof(gCfg.rfMinRssi)); });
        else addRejected(rejected, T(T_set_rf_minrssi_as_text));
    }
    for (int i = 0; i < server.args(); i++) {   // a minimum typed into the sensor table
        String n = server.argName(i);
        if (!n.startsWith("rfminrssi_")) continue;
        const uint32_t nid = (uint32_t)strtoul(n.c_str() + strlen("rfminrssi_"), nullptr, 16);
        String v = server.arg(i);
        int dbm;
        if (!nid) continue;
        if (!rfMinRssiParse(v.c_str(), dbm)) { addRejected(rejected, T(T_set_th_minrssi)); continue; }
        if (dbm == rfMinRssiOf(nid)) continue;
        LogicalSensor le;
        int ls;
        if (lsGetBySourceId(nid, le, &ls)) lsSetMinRssi(ls, (int8_t)dbm);
        else {
            bool set = false;
            rfListsEdit([&] { set = rfMinRssiSet(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), nid, dbm); });
            if (!set) addRejected(rejected, T(T_set_th_minrssi));
        }
    }
    for (int i = 0; i < server.args(); i++) {   // a custom ID typed into the sensor table (rfcustomid_<internal ID>)
        String n = server.argName(i);
        if (!n.startsWith("rfcustomid_")) continue;
        LogicalSensor le;
        int ls;
        const bool known = lsGetByInternalId(n.c_str() + strlen("rfcustomid_"), le, &ls);
        String v = server.arg(i);
        v.trim();
        if (!known || v == le.customId) continue;
        static const TextId WHY[] = { T_set_custom_id_taken, T_set_custom_id_empty, T_set_custom_id_too_long,
            T_set_custom_id_chars, T_set_custom_id_looks_internal, T_set_custom_id_looks_legacy,
            T_set_custom_id_builtin, T_set_custom_id_builtin_start };
        const LsIdProblem code = lsCustomIdCheck(v.c_str());
        const char* why = code == LS_ID_OK ? nullptr : T(WHY[code]);
        if (!why && !compCustomIdRenameFits(le.customId, v.c_str())) why = T(T_cs_err_rename_long);   // a formula naming it would not fit
        if (!why) {
            char before[LS_CUSTOM_ID_MAX + 1];
            lsEdit([&](LogicalSensorTable& t) {
                strlcpy(before, t[ls].customId, sizeof(before));
                if (!lsSetCustomId(t, ls, v.c_str())) why = T(T_set_custom_id_taken);
            });
            if (!why) compCustomIdRenamed(before, v.c_str());   // the computed formulas that name it follow
        }
        if (why) addRejected(rejected, (String(T(T_set_th_custom_id)) + ": " + why).c_str());
    }
    bool totalsSet = false;
    for (int i = 0; i < server.args(); i++) {   // a start value typed into the sensor table (rftotr_ / rftoth_<internal ID>)
        String n = server.argName(i);
        const bool rain = n.startsWith("rftotr_"), heat = n.startsWith("rftoth_");
        if (!rain && !heat) continue;
        const String iid = n.substring(7);
        String v = server.arg(i), shown = formRaw((rain ? "rftotr_o_" : "rftoth_o_") + iid);
        v.trim();
        LogicalSensor known;
        if (v == shown || !lsGetByInternalId(iid.c_str(), known)) continue;
        v.replace(',', '.');
        char* end = nullptr;
        const double x = strtod(v.c_str(), &end);
        if (!v.length() || *end || !(x >= 0.0) || x > (rain ? 1e6 : 4e9)) {
            addRejected(rejected, T(rain ? T_set_total_rain : T_set_total_heat));
            continue;
        }
        if (rain) totalsSet |= ctSetRain(iid.c_str(), (float)(x / rainForOutput(1.0f, gCfg)));
        else      totalsSet |= ctSetHeat(iid.c_str(), (uint32_t)(x + 0.5));
    }
    if (totalsSet) counterStoreSaveSoon();   // a start value: saved by the main loop at once
    applyNum(PARAM_UI_LANG,                  "uilang",      T(T_set_language));
    applyCheck(PARAM_RF_ONLY_MINE,           "rfonly",      T(T_set_only_my_sensors2));
    applyCheck(PARAM_RF_RX_BOOST,            "rfboost",     T(T_set_rf_rx_boost));
    for (int i = 0; i < server.args(); i++) {
        String n = server.argName(i);
        if (!n.startsWith("rfst_")) continue;
        String id = n.substring(5), v = server.arg(i);
        if (v == formRaw("rfso_" + id)) continue;
        RfSensorState st = v == "m" ? RF_STATE_MINE : v == "h" ? RF_STATE_HIDDEN : RF_STATE_RECEIVED;
        if (!rfSetState((uint32_t)strtoul(id.c_str(), nullptr, 16), st)) addRejected(rejected, T(T_set_wireless_sensor_list_max_32));
    }
    if (present("rfmove")) {
        String m = formArg("rfmove");
        int c = m.indexOf(':');
        if (c > 0) rfMoveMine((uint32_t)strtoul(m.substring(0, c).c_str(), nullptr, 16), m.substring(c + 1).toInt());
    }
    if (present("rfmoveto")) {   // the position select (form_ui.h): "<radio ID>:<position from 1>"
        String m = formArg("rfmoveto");
        int c = m.indexOf(':');
        if (c > 0) rfMoveMineTo((uint32_t)strtoul(m.substring(0, c).c_str(), nullptr, 16), m.substring(c + 1).toInt() - 1);
    }
    {   // battery change: bind another radio ID to a logical sensor (select rfrebind_<internalId>, or the "replaces?" button)
        auto rebind = [&](const char* internalId, const String& hex) {
            LogicalSensor le;
            int ls;
            const bool known = lsGetByInternalId(internalId, le, &ls);
            const uint32_t nid = (uint32_t)strtoul(hex.c_str(), nullptr, 16);
            if (!known || !nid || nid == le.sourceId) return;
            bool bound = false;
            if (rfStateOf(nid) == RF_STATE_RECEIVED) lsEdit([&](LogicalSensorTable& t) { bound = lsRebindRadioId(t, ls, nid); });
            if (!bound) { addRejected(rejected, T(T_set_rebind)); return; }
            rfNameSet(gCfg.rfNames, sizeof(gCfg.rfNames), nid, "");   // a received-only name / minimum of the new ID would be stale
            rfListsEdit([&] { rfMinRssiSet(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), nid, 0); });
        };
        for (int i = 0; i < server.args(); i++) {
            String n = server.argName(i);
            if (n.startsWith("rfrebind_") && server.arg(i).length()) rebind(n.c_str() + strlen("rfrebind_"), server.arg(i));
        }
        if (present("rfreplace")) {
            String m = formArg("rfreplace");
            const int c = m.indexOf(':');
            if (c > 0) rebind(m.substring(0, c).c_str(), m.substring(c + 1));
        }
    }
    {   // Davis (diagnostics): live, davis_rx.cpp compares the settings every loop
        auto liveInt = [&](volatile int& field, const char* name, long lo, long hi, const char* label) {
            int v = field;
            storeInt(v, name, lo, hi, label, rejected, ignored);
            field = v;
        };
        liveInt(gCfg.davisTxId,     "dvid",     LIM_DAVIS_TX_ID.lo, LIM_DAVIS_TX_ID.hi,   T(T_set_davis_transmitter_id_0_8));
        if (present("dvmore")) {   // "2" or "2,3": IDs 1-8, separated by commas or spaces
            String t = formArg("dvmore");
            int mask = 0;
            bool bad = false;
            for (unsigned i = 0; i < t.length(); i++) {
                const char ch = t[i];
                if (ch >= '1' && ch <= '8' && (i + 1 >= t.length() || t[i + 1] < '0' || t[i + 1] > '9')) mask |= 1 << (ch - '0');
                else if (ch != ',' && ch != ' ' && ch != ';') bad = true;
            }
            if (bad) addRejected(rejected, T(T_set_dv_more_rejected)); else gCfg.davisTxMore = mask;
        }
        liveInt(gCfg.davisModel,    "dvmodel",  0, 1,   T(T_set_davis_station));
        liveInt(gCfg.davisBucket,   "dvbucket", 0, 1,   T(T_set_davis_rain_collector));
        liveInt(gCfg.davisScanKhz,  "dvscan",   LIM_DAVIS_SCAN_KHZ.lo, LIM_DAVIS_SCAN_KHZ.hi,  T(T_set_davis_offset_scan_0_60));
        liveInt(gCfg.davisWindowMs, "dvwin",    LIM_DAVIS_WINDOW_MS.lo, LIM_DAVIS_WINDOW_MS.hi, T(T_set_davis_rx_window_5_500));
        liveInt(gCfg.davisGuardMs,  "dvguard",  LIM_DAVIS_WINDOW_MS.lo, LIM_DAVIS_WINDOW_MS.hi, T(T_set_davis_guard_5_500_ms));
        liveInt(gCfg.davisRainMaxPkt, "dvrpkt",   LIM_DAVIS_RAIN_MAX.lo, LIM_DAVIS_RAIN_MAX.hi, T(T_set_dv_rain_pkt));
        liveInt(gCfg.davisRainMaxMin, "dvrmin",   LIM_DAVIS_RAIN_MAX.lo, LIM_DAVIS_RAIN_MAX.hi, T(T_set_dv_rain_min));
        if (present("dvrfilt")) gCfg.davisRainFilter = checked("dvrfilt");
        liveInt(gCfg.davisTable,    "dvtable",  0, 1,   T(T_set_davis_channel_table));
        liveInt(gCfg.davisRawCh,    "dvrawch",  0, rfBandDavisChannels(gCfg.rfBand) - 1, T(T_set_davis_raw_capture_channel_0));
        if (present("dvbw")) {
            int bw = formArg("dvbw").toInt();
            if (davisRxBwValid(bw)) gCfg.davisRxBw = bw; else addRejected(rejected, T(T_set_davis_receiver_bandwidth));
        }
        if (present("dvoff")) {
            String t = formArg("dvoff");
            char* end = nullptr;
            float khz = strtof(t.c_str(), &end);
            if (t.length() && *end == '\0' && isfinite(khz) && khz >= -100.0f && khz <= 100.0f) gCfg.davisOffsetHz = (int)lroundf(khz * 1000.0f);
            else addRejected(rejected, T(T_set_davis_frequency_offset_100_to));
        }
        if (present("dvafc"))   gCfg.davisAfc = (int)checked("dvafc");
        if (present("dvsniff")) gCfg.davisSniffer = (int)checked("dvsniff");
        if (present("dvraw"))   gCfg.davisRaw = (int)checked("dvraw");
    }
    {   // Loxone: live, read by the main loop under the same lock
        int loxPort = gCfg.loxPort;
        storeInt(loxPort, "loxport", 1, 65535, T(T_set_loxone_udp_port_1_65535), rejected, ignored);
        gCfg.loxPort = loxPort;
        loxoneLock();
        storeText(gCfg.loxHost, "loxhost", ignored);
        if (present("loxprefix")) {
            String pre = formArg("loxprefix");
            if (loxPrefixValid(pre.c_str())) storeText(gCfg.loxPrefix, "loxprefix", ignored);
            else addRejected(rejected, T(T_set_loxone_name_prefix_max_16));
        }
        loxoneUnlock();
    }

    // ---- restart: only read at boot. Collected into a copy (static: Config
    // is several KB, too big for this task's stack), so the running
    // transports never see a half-applied change before the restart. ----
    applyCheck(PARAM_LOW_POWER_EN,           "lowpower",    T(T_set_low_power_mode2));
    applyCheck(PARAM_VANE_POWER_SAVE,        "vanesave",    T(T_set_wind_vane_power_saving));
    {   // the output switches - live, no restart: the sensors that are only received
        // (not ★), one MQTT topic per value (+ retained), the HA System values. Into
        // gCfg before the copy below: set on `next` they were lost on every save
        // without a restart field (that path saves gCfg).
        int mask = gCfg.outRxMask;
        for (int b = 0; b < OB_COUNT; b++) {
            char nm[16]; snprintf(nm, sizeof nm, "outrx_%s", OUT_BIT_KEYS[b]);
            if (present(nm)) mask = checked(nm) ? (mask | (1 << b)) : (mask & ~(1 << b));
        }
        gCfg.outRxMask = mask;   // one store: the output tasks read it without the lock
        if (present("mqttpv"))  gCfg.mqttPerValue = (int)checked("mqttpv");
        if (present("mqttpvr")) gCfg.mqttPvRetain = (int)checked("mqttpvr");
        if (present("hadisc"))  gCfg.haDiscEn     = (int)checked("hadisc");
        if (present("hasys"))   gCfg.haSystemEn   = (int)checked("hasys");
    }
    // heap while saving (~7 KB each, PSRAM), not static RAM; `before` = gCfg
    // at the same instant: the wizard applies only what the POST changed
    // (config_merge.h)
    std::unique_ptr<Config> nextBuf(new (std::nothrow) Config(gCfg));
    std::unique_ptr<Config> beforeBuf(nextBuf ? new (std::nothrow) Config(*nextBuf) : nullptr);
    if (!nextBuf || !beforeBuf) { renderSettings(T(T_tr_err_alloc), true, 503); return; }
    Config& next = *nextBuf;
    bool restart = false;
    if (present("loraen")) {
        int loraEn = (int)checked("loraen");
        if (next.loraEn != loraEn) { next.loraEn = loraEn; restart = true; }
    }
    String eui = formArg("deveui");
    if (isHex(eui, 16)) { uint64_t v = hexToUint64(eui.c_str()); if (v != next.devEui) { next.devEui = v; restart = true; } }
    else if (present("deveui")) addRejected(rejected, T(T_set_deveui_16_hex));
    eui = formArg("joineui");
    if (isHex(eui, 16)) { uint64_t v = hexToUint64(eui.c_str()); if (v != next.joinEui) { next.joinEui = v; restart = true; } }
    else if (present("joineui")) addRejected(rejected, T(T_set_joineui_16_hex));
    String key = formArg("appkey");
    if (key.length()) {
        uint8_t k[16];
        if (isHex(key, 32)) {
            hexToBytes(key.c_str(), k, sizeof(k));
            if (memcmp(k, next.appKey, sizeof(k)) != 0) { memcpy(next.appKey, k, sizeof(k)); restart = true; }
        } else {
            addRejected(rejected, T(T_set_appkey_32_hex));
        }
    }
    String region = formArg("region");
    if (isSupportedRegion(region)) storeText(next.region, "region", restart);
    else if (present("region")) addRejected(rejected, "region");

    storeText(next.deviceName, "devname", restart);
    if (present("gnssen")) {
        const int v = (int)checked("gnssen");
        if (next.gnssEn != v) { next.gnssEn = v; restart = true; }
    }
    if (present("gnssbaud")) {
        const long v = formArg("gnssbaud").toInt();
        if (!gnssBaudValid(v)) addRejected(rejected, T(T_set_gnss_baud));
        else if (next.gnssBaud != (int)v) { next.gnssBaud = (int)v; restart = true; }
    }
    int staticIpEn = present("staticipen") ? (int)checked("staticipen") : next.staticIpEn;
    auto argOr = [](const char* name, const char* stored) { return formHas(name) ? formArg(name) : String(stored); };
    String ip = argOr("staticip", next.staticIp), gw = argOr("staticgw", next.staticGateway),
           sn = argOr("staticsn", next.staticSubnet), dns = argOr("staticdns", next.staticDns);
    {   // net_check.h: never refused while off or unchanged; an empty address = DHCP
        const bool changed = staticIpEn != next.staticIpEn || ip != next.staticIp || gw != next.staticGateway ||
                             sn != next.staticSubnet || dns != next.staticDns;
        bool en = staticIpEn != 0;
        StaticIpField bad = SIPF_NONE;
        const StaticIpOutcome o = staticIpCheck(en, ip.c_str(), gw.c_str(), sn.c_str(), dns.c_str(), changed, en, &bad);
        if (o == SIP_INVALID) {
            // name the field: "static IP: gateway missing or invalid" (an empty gateway is the usual case)
            const TextId f = bad == SIPF_GATEWAY ? T_set_gateway : bad == SIPF_SUBNET ? T_set_subnet_mask
                           : bad == SIPF_DNS ? T_set_dns_server : T_set_ip_address;
            addRejected(rejected, TF(T_set_static_ip_bad_field, T(f)).c_str());
        } else if (o == SIP_APPLY) {
            if (next.staticIpEn != (int)en) { next.staticIpEn = en; restart = true; }
            storeText(next.staticIp,      "staticip",  restart);
            storeText(next.staticGateway, "staticgw",  restart);
            storeText(next.staticSubnet,  "staticsn",  restart);
            storeText(next.staticDns,     "staticdns", restart);
        }
    }
    int mqttEn     = present("mqtten")     ? (int)checked("mqtten")     : next.mqttEn;
    int mqttCtrlEn = present("mqttctrlen") ? (int)checked("mqttctrlen") : next.mqttCtrlEn;
    if (next.mqttEn != mqttEn)         { next.mqttEn = mqttEn; restart = true; }
    if (next.mqttCtrlEn != mqttCtrlEn) { next.mqttCtrlEn = mqttCtrlEn; restart = true; }
    storeText  (next.mqttHost,  "mqtthost",  restart);
    storeInt   (next.mqttPort,  "mqttport", LIM_PORT.lo, LIM_PORT.hi, T(T_set_mqtt_port), rejected, restart);
    storeText  (next.mqttUser,  "mqttuser",  restart);
    storeSecret(next.mqttPass,  "mqttpass",  restart);
    storeText  (next.mqttTopic, "mqtttopic", restart);
    storeInt   (next.mqttTlsMode, "mqtttls", MQTT_TLS_NONE, MQTT_TLS_VERIFY, T(T_set_mqtt_security), rejected, restart);
    if (formRaw("mqttcacert").length() >= sizeof(next.mqttCaCert)) addRejected(rejected, T(T_set_ca_certificate_too_long));
    else storeText(next.mqttCaCert, "mqttcacert", restart);
    storeHttps(next, rejected, restart);
    {   // Wi-Fi / web interface off: the node then answers only the setup access point (PRG 3 s) and LoRaWAN downlinks - so only
        // with the confirmation (not in a backup).
        const int wifiEn   = wnet >= 0 ? (int)(wnet != 2) : present("wifien") ? (int)checked("wifien") : next.wifiEn;
        const int webApiEn = wnet >= 0 && wnet != 2 ? 1 : present("webapien") ? (int)checked("webapien") : next.webApiEn;
        const bool off = (next.wifiEn && !wifiEn) || (next.webApiEn && !webApiEn);
        if (!off && (wifiEn != next.wifiEn || webApiEn != next.webApiEn)) {   // switched (back) on, e.g. through the setup access point
            next.wifiEn = wifiEn; next.webApiEn = webApiEn; restart = true;
        }
        if (wnet >= 0) wizardNetChoice = wnet;
        switch (radioOffCheck(off, checked("radiooffok") || wnet == 2)) {
            case RADIO_OFF_APPLY:
                next.wifiEn = wifiEn; next.webApiEn = webApiEn; restart = true;
                dbgSerial.printf("Web settings: WiFi %s, web interface %s after the restart\n", wifiEn ? "on" : "off", webApiEn ? "on" : "off");
                break;
            case RADIO_OFF_NOT_CONFIRMED: addRejected(rejected, T(T_set_radio_off_refused_confirm)); break;
            case RADIO_OFF_NONE:          break;
        }
    }

    String rejectedMsg = rejected.length() ? TF(T_set_invalid_kept, rejected) : String();

    // ---- WiFi network: tested with rollback (wifi_mqtt.cpp), not a restart field ----
    // Another network (SSID) only together with DHCP: a static IP belongs to
    // the current network - kept for the new one it would put the node into
    // the wrong subnet. Switching the static IP off in the same submission
    // is fine (the test then runs with DHCP, the restart applies it).
    bool wifiChange = false;
    bool noTest     = checked("wifinotest");
    if (present("wifissid") && wnet <= 0) {
        String ssid    = formRaw("wifissid");   // not trimmed: spaces may be part of an SSID
        String pass    = formRaw("wifipass");
        bool   clear   = formHas("wifipass_clear");
        String curSsid = WiFi.SSID(), curPass = wifiCurrentPassword();
        String newPass = clear ? String() : (pass.length() ? pass : curPass);
        bool otherNetwork = ssid != curSsid;
        if (ssid.length() && !gCfg.wifiEn) {   // Wi-Fi off now (opened through the setup access point): stored, used after the restart
            if (!wifiStoreOnly(ssid.c_str(), newPass.c_str())) addRejected(rejected, T(T_set_wifi_name_1_32_characters));
        } else if (ssid.length() && gCfg.wifiEn && !wifiChangeBusy() && (otherNetwork || newPass != curPass)) {
            if (otherNetwork && next.staticIpEn)
                addRejected(rejected, T(T_set_wifi_network_a_static_ip));
            else if (wifiRequestChange(ssid.c_str(), newPass.c_str(), !noTest, next.staticIpEn == 0)) wifiChange = true;
            else addRejected(rejected, T(T_set_wifi_name_1_32_characters));
        } else if (ssid.isEmpty()) {
            addRejected(rejected, T(T_set_wifi_network_empty));
        }
    }
    if (rejected.length()) rejectedMsg = TF(T_set_invalid_kept, rejected);

    if (wifiChange) {
        if (!saveConfigByUser(restart ? next : gCfg)) { saveFailed(); return; }
        if (restart) {
            configHoldForRestart();   // the restart waits for the Wi-Fi test (~1 min): no older gCfg save meanwhile
            restartRequest("settings saved (Wi-Fi change)", 1000);
        }
        HtmlOut html(server, 200);
        // wizard: back to the network step on this address (the setup access point): it shows how the test ended and,
        // after a switch, the link to go on at the node's address in the new network
        if (wizard && !noTest) {
            // the node moves to that network now; the wizard goes on there (the display shows the QR code / address).
            // Joining fails: the setup access point stays, step 3 again.
            char host[HOSTNAME_MAX_LEN + 1];
            deviceHostname(host, sizeof(host));
            String ssid;
            appendEscaped(ssid, server.arg("wifissid").c_str());
            pageStart(html, T(T_c_settings), "/api/settings");
            html += "<div class='banner okb'>"; html += TF(T_wz_net_moving, ssid, String(host) + ".local");
            html += "</div><p><a href='http://"; html += host; html += ".local/'>http://"; html += host; html += ".local/</a></p>"
                    "<p class='dim'>"; html += T(T_wz_net_moving_fail); html += " <a href='/setup?step=3'>"; html += T(T_wz_t_network); html += "</a></p>";
            html += "</body></html>";
            html.finish();
            return;
        }
        const String after = backTo;
        pageStart(html, T(T_c_settings), "/api/settings", 75, after.c_str());
        html += "<div class='banner okb'>";
        if (noTest) html += T(restart ? T_set_wifi_notest_restart : T_set_wifi_notest);
        else        html += T(restart ? T_set_wifi_test_restart : T_set_wifi_test);
        html += "</div>";
        // rejectedMsg is built from fixed labels only (already HTML, e.g. &deg;)
        if (rejectedMsg.length()) { html += "<div class='banner badb'>"; html += rejectedMsg; html += "</div>"; }
        html += "</body></html>";
        html.finish();
        dbgSerial.println("Web settings: WiFi network change requested");
        return;
    }

    if (restart && wizard) {
        // saved now, applied by one restart at the wizard's "Finish"; the
        // following steps (and every later save) start from these values -
        // only the fields this POST changed, so a downlink / MQTT change
        // made meanwhile stays
        wxUploadLock();   // the locks lockedConfigCopy() takes: no reader of those fields sees a half merge
        loxoneLock();
        configApplyChanges(gCfg, *beforeBuf, next);
        loxoneUnlock();
        wxUploadUnlock();
        if (!saveConfigByUser(gCfg)) { saveFailed(); return; }
        wizardRestartPending = true;
        restart = false;
    }
    if (restart) {
        if (!saveConfigByUser(next)) { saveFailed(); return; }
        configHoldForRestart();   // gCfg keeps the old restart fields until the restart: no save of it may undo this one
        HtmlOut html(server, 200);
        pageStart(html, T(T_c_settings), "/api/settings", 20, backTo.c_str());
        html += "<div class='banner okb'>"; html += T(T_set_saved_restarting); html += "</div>";
        if (gRestoreReport.length()) { html += "<div class='banner okb'>"; html += gRestoreReport; html += "</div>"; gRestoreReport = ""; }
        if (rejectedMsg.length()) { html += "<div class='banner badb'>"; html += rejectedMsg; html += "</div>"; }
        html += "</body></html>";
        html.finish();
        dbgSerial.println("Web settings: restart-requiring change saved, restarting...");
        restartRequest("settings saved", 1000);
        return;
    }

    if (!saveConfigByUser(gCfg)) { saveFailed(); return; }
    if (wizard) {   // back to the same step with the problems, else on to the next
        if (rejectedMsg.length()) { renderWizard(wstep, rejectedMsg, 400); return; }
        // "Search again" (step 6) stays on the step
        server.sendHeader("Location", "/setup?step=" + String(wizardClampStep(wstep + (server.hasArg("wstay") ? 0 : 1))));
        server.send(303);
        return;
    }
    if (rejectedMsg.length()) {
        renderSettings(TF(T_set_saved_except, rejectedMsg) + (gNotReceived[0] ? "<br>" + notReceivedMessage() : String()) + oldNameMessage() + chartAddedMessage(gChartAdded), true, 400);
        return;
    }
    if (gNotReceived[0]) {   // saved, with notes (names of values that have not arrived): shown instead of the redirect
        renderSettings(String(T(T_set_saved)) + "<br>" + notReceivedMessage() + chartAddedMessage(gChartAdded), false, 200);
        return;
    }
    server.sendHeader("Location", backTo + "&saved=1" + (gChartAdded >= 0 ? "&chart=" + String(gChartAdded) : String()));
    server.send(303);
}

// ---- Settings backup / restore (docs/settings.md "Backup and restore",
// settings_backup.h) ----
// The backup holds every field of the settings page; write-only fields only
// on request. Restoring sends it through handleSettingsPost() - same
// validation, same restart rules; LoRaWAN session and DevNonces are not in it.
void captureSettings(JsonObject o, bool secrets)
{
    gCapture = o;
    gCaptureSecrets = secrets;
    renderSettings("", false, 200);   // into nothing: only the field values are recorded
    gCapture = JsonObject();
    gCaptureSecrets = false;
}

// The settings backup document (also the support report's settings, without secrets). nullptr = done, else what failed.
static const char* buildSettingsBackup(JsonDocument& doc, bool secrets, const char* host, const char* date)
{
    backupHeader(doc, FIRMWARE_VERSION, host, date, secrets);
    lsWithTable([&](const LogicalSensorTable& t) { backupSensors(doc["sensors"].to<JsonArray>(), t); });   // the logical sensor table (version 2)
    vmWithTable([&](const ValueMetaTable& t) { backupValueMeta(doc["valueMeta"].to<JsonArray>(), t); });   // the per-value settings (version 4)
    {
        std::unique_ptr<ViewMetaTable> vm(new (std::nothrow) ViewMetaTable());
        if (vm) { vwmSnapshot(*vm); if (vm->n) backupViewMeta(doc["valueViews"].to<JsonArray>(), *vm); }   // the views selected for the outputs (step 4e/5)
    }
    {
        std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
        std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
        if (!h || !d) return "out of memory";
        histCfgRead(*h);
        dashCfgRead(*d);
        backupHistory(doc["history"].to<JsonArray>(), *h);
        backupDashboard(doc["dashboard"].to<JsonArray>(), *d);
        char ct[DASH_CARDS * 16 + 8];
        dashCardsText(*d, ct);
        doc["dashboardCards"] = ct;
    }
    {   // the values with records (the ticks of the Values tab; the records themselves are in the history backup)
        auto rs = bigNew<RecStore>();   // ~4 KB in the PSRAM, not on the web task's stack
        if (!rs) return "out of memory";
        recordsStoreSnapshot(*rs);
        backupRecords(doc["records"].to<JsonArray>(), *rs);
    }
    captureSettings(doc["settings"].to<JsonObject>(), secrets);
    return doc.overflowed() ? "JSON allocation failed" : nullptr;
}

static void dateToday(char (&date)[12])
{
    strcpy(date, "undated");
    struct tm lt;
    if (localTimeNow(lt)) strftime(date, sizeof(date), "%Y-%m-%d", &lt);
}

void handleSettingsBackup()
{
    const bool secrets = server.arg("secrets") == "1";
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char date[12];
    dateToday(date);
    JsonDocument doc(psramJsonAllocator());
    if (const char* err = buildSettingsBackup(doc, secrets, host, date)) { server.send(500, "text/plain", err); return; }
    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-settings-") + host + "-" + date + ".json\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    ChunkedPrint out(server);
    serializeJsonPretty(doc, out);
    out.flush();
}

// GET /api/report: the support report (support_report.h, docs/troubleshooting.md "Report for an issue"), one text file,
// streamed: no secrets (reportRedact() over every JSON part; the Wi-Fi name masked in the log), no addresses of the node.
void handleSupportReport()
{
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char date[12];
    dateToday(date);
    JsonDocument set(psramJsonAllocator());   // first: renders the settings page into nothing, before this answer starts
    const char* setErr = buildSettingsBackup(set, false, host, date);
    if (!setErr) reportRedact(set.as<JsonVariant>());
    const String ssid = WiFi.SSID();

    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-report-") + host + "-" + date + ".txt\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/plain; charset=utf-8", "");
    ChunkedPrint out(server);
    auto section = [&](const char* title) { out.printf("\n== %s ==\n", title); };
    out.print("Universal Weather Node - report for an issue\n"
              "Passwords, keys, tokens, user names, the APRS passcode, the Wi-Fi name, the position and the ntfy topic are replaced by ***.\n"
              "Please read it before you post it.\n\n");
    struct tm lt;
    out.printf("Created:      %s\n", localTimeNow(lt) ? localDateTime((uint32_t)time(nullptr)).c_str() : "clock not set");
    const esp_app_desc_t* app = esp_app_get_description();
    char sha[17] = "";
    esp_app_get_elf_sha256(sha, sizeof(sha));
    out.printf("Firmware:     %s (built %s %s, ELF %s)\n", FIRMWARE_VERSION, app->date, app->time, sha);
    out.printf("Chip:         %s rev %u, flash %lu MB, PSRAM %lu KB\n", ESP.getChipModel(), (unsigned)ESP.getChipRevision(),
               (unsigned long)(ESP.getFlashChipSize() >> 20), (unsigned long)(ESP.getPsramSize() >> 10));
    if (WiFi.status() == WL_CONNECTED)
        out.printf("Wi-Fi:        connected, %d dBm, channel %d, %s\n", (int)WiFi.RSSI(), (int)WiFi.channel(), gCfg.staticIpEn ? "static IP" : "DHCP");
    else out.print("Wi-Fi:        not connected\n");
    out.printf("Last restart: %s\n", gResetReason);
    if (gRollbackFrom[0]) out.printf("Rollback:     the update to %s was dropped by the bootloader\n", gRollbackFrom);
    {   // node, memory, resets, outputs and their status; then the readings with every wireless sensor
        JsonDocument doc(psramJsonAllocator());
        section("Node (/api/info)");
        buildInfoJson(doc, false);
        reportRedact(doc.as<JsonVariant>());
        serializeJsonPretty(doc, out);
        section("Readings and sensors (/api/data)");
        buildJsonPayload(doc);
        addBoardSensorsJson(doc);
        reportRedact(doc.as<JsonVariant>());
        serializeJsonPretty(doc, out);
    }
    section("I2C test");
    const std::string i2c = sensorsI2cDiagReport();
    out.print(i2c.empty() ? "No I2C test since the start (Log page, tab I2C test).\n" : i2c.c_str());
    section("Settings (backup without secrets)");
    out.print("The sensor table has a fixed entry for every known I2C chip and DS18B20 slot (E3...), present or not; the chips found are under 'Node' above.\n");
    if (setErr) out.printf("not available: %s\n", setErr);
    else serializeJsonPretty(set, out);
    set.clear();
    constexpr int LOG_LINES = 300;
    out.printf("\n\n== Device log (last %d lines) ==\n", LOG_LINES);
    const size_t cap = dbgSerial.capacity() + 1;
    std::unique_ptr<char, void (*)(void*)> buf((char*)bigAlloc(cap), free);
    if (!buf) out.print("not available: low memory\n");
    else {
        const size_t n = dbgSerial.snapshot(buf.get(), cap);
        reportMaskWord(buf.get(), n, ssid.c_str());
        const char* tail = reportLogTail(buf.get(), n, LOG_LINES);
        out.write((const uint8_t*)tail, n - (size_t)(tail - buf.get()));
    }
    out.flush();
}

void handleSettingsRestore()
{
    JsonDocument in(psramJsonAllocator());
    // the page sends the file as the raw body (application/json: arg "plain"); "backup" = a form field of an older page / script
    const String& file = server.hasArg("backup") ? server.arg("backup") : server.arg("plain");
    const BackupCheck chk = deserializeJson(in, file) ? BK_INVALID : backupCheck(in);
    if (chk != BK_OK) {
        renderSettings(chk == BK_NEWER ? TF(T_set_bk_newer, String(in["version"] | 0)) : String(T(T_set_bk_invalid)), true, 400);
        return;
    }
    JsonObject set = in["settings"].as<JsonObject>();
    // the logical sensor table: read and checked here, swapped in by
    // handleSettingsPost() together with the fields (they refer to it by
    // internal ID) - or not at all if that refuses. Version 1 has none (its ★
    // list and references by radio ID are not converted).
    PendingRestore pending;
    pending.doc = &in;
    String lsReport;
    std::unique_ptr<LogicalSensorTable> t;
    if ((in["version"] | 0) >= 2) {
        t.reset(new (std::nothrow) LogicalSensorTable());
        int skipped = 0;
        if (t && backupReadSensors(in["sensors"], *t, &skipped)) {
            lsWithTable([&](const LogicalSensorTable& cur) { btCarryOver(*t, cur); });   // a backup without board entries keeps the current ones
            btEnsure(*t, lsRandom);
            bool same = false;
            lsWithTable([&](const LogicalSensorTable& cur) { same = lsEqual(cur, *t); });
            if (!same) {
                pending.sensors = t.get();
                lsReport = String("sensors: ") + t->count();
            }
            if (skipped) lsReport += String(lsReport.length() ? ", " : "sensors: ") + skipped + " skipped";
        }
    } else {
        backupDropV1Refs(set);
    }
    {   // 4.0.x custom series (se<N>* fields) -> recorded values, outputs and dashboard charts (fields vh_ / va_ / vo_ / dh*)
        lsWithTable([&](const LogicalSensorTable& cur) { cmBackupSeries(set, pending.sensors ? *pending.sensors : (t ? *t : cur), srcBoardChips(), hcResolve); });
    }
    cmBackupViews(in);   // the old station row names (rain_day, wind_10m ...) of a file before version 5 -> the views
    cmBackupComputed(set);   // the 4.0.x computed sensors' fields cs<n>... -> groups and value rows (by field presence)
    {   // older name spellings in formulas, sources and texts (cmNamesRewrite): the file's own sensor table decides
        char notes[160] = "";
        lsWithTable([&](const LogicalSensorTable& cur) { cmBackupNames(set, pending.sensors ? *pending.sensors : (t ? *t : cur), notes, sizeof(notes)); });
    }
    if ((in["version"] | 0) < 3) {   // value sources as numbers / bound IDs -> the station values' references
        lsWithTable([&](const LogicalSensorTable& cur) { backupConvertSources(set, pending.sensors ? *pending.sensors : (t ? *t : cur), srcBoardChips()); });
    }
    // what changes, against the settings as they are now
    JsonDocument cur(psramJsonAllocator()), changes(psramJsonAllocator());
    captureSettings(cur.to<JsonObject>(), false);
    // a backup without secrets carries the network sensors' addresses without their credentials: where that is what the node has
    // now, the field is dropped (the stored address with its login stays), not restored in its stripped form
    for (int i = 0; i < NET_SLOTS; i++) {
        char key[8];
        snprintf(key, sizeof(key), "ns%da", i);
        const char* fv = set[key].as<const char*>();
        const char* cv = cur[key].as<const char*>();
        if (fv && cv && !strcmp(fv, cv)) set.remove(key);
    }
    const int n = backupPrepare(set, cur.as<JsonObjectConst>(), changes.to<JsonArray>(),
                                [](const char* key, const char* v) { return secretValue(key) == v; });
    String list;
    for (JsonObjectConst c : changes.as<JsonArrayConst>()) {
        if (list.length()) list += ", ";
        list += c["key"].as<const char*>();
        if (c["secret"]) { list += " (***)"; continue; }
        char o[256], nw[256];
        backupStripCredentials(c["old"] | "", o, sizeof(o));   // never a login or token on the page (net sensor addresses)
        backupStripCredentials(c["new"] | "", nw, sizeof(nw));
        list += ": &ldquo;"; appendEscaped(list, o); list += "&rdquo; &rarr; &ldquo;";
        appendEscaped(list, nw); list += "&rdquo;";
    }
    if (lsReport.length()) list = lsReport + (list.length() ? ", " : "") + list;
    set["form"] = "1";
    gRestoreReport = n || lsReport.length() ? TF(T_set_bk_changed, String(n + (lsReport.length() ? 1 : 0))) + " " + list
                                            : String(T(T_set_bk_nochange));
    gFormOverride = set;
    gPendingRestore = &pending;
    handleSettingsPost();   // validates, saves, restarts if a restart field changed (this route's policy has done language, busy, guard, login)
    gPendingRestore = nullptr;
    gFormOverride = JsonObjectConst();
    if (!pending.accepted) gRestoreReport = "";   // refused: nothing changed, nothing to report
}

// Firmware upload from the settings page (System tab), POST /api/ota:
// multipart field "firmware". Streaming handler
// (ota_upload.h: application image, or the -factory image with this node's
// partition table; anything else is refused before a byte is written).
// Only with an admin password (Digest) and from the node's own pages
// (same-origin). ?js=1 (the page's XHR with a progress bar): plain-text
// answer; without JavaScript the browser posts the form and gets a page.
// Success: restart after the answer (restartRequest(); systemRestart() saves the rain
// statistics and records).
bool otaWebAuthorized()
{
    return gCfg.webAdminPass[0] && server.authenticate("admin", gCfg.webAdminPass) && sameOriginRequest();
}

// ---- history backup (history_backup_esp.h) ----
void handleHistoryBackup()
{
    size_t n = 0;
    uint8_t* file = historyBackupBuild(n, FIRMWARE_VERSION);
    if (!file) { server.send(503, "text/plain; charset=utf-8", T(T_set_hb_no_clock)); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char date[12] = "undated";
    struct tm lt;
    if (localTimeNow(lt)) strftime(date, sizeof(date), "%Y-%m-%d", &lt);
    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-history-") + host + "-" + date + ".uwhb\"");
    server.send_P(200, "application/octet-stream", (const char*)file, n);
    free(file);
}

// The uploaded file, collected in the PSRAM by the chunk handler (auth checked
// at its start, as for a firmware upload); used and freed by the done handler.
uint8_t* hbUpBuf = nullptr;
size_t   hbUpLen = 0;
bool     hbUpOk = false, hbUpTooBig = false;

void hbUpFree() { free(hbUpBuf); hbUpBuf = nullptr; hbUpLen = 0; hbUpOk = false; }

void handleHistoryRestoreChunk()
{
    HTTPUpload& up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
        hbUpFree();
        hbUpTooBig = false;
        hbUpOk = gCfg.webAdminPass[0] && server.authenticate("admin", gCfg.webAdminPass) && sameOriginRequest();
        if (hbUpOk) hbUpBuf = (uint8_t*)bigAlloc(HB_MAX_SIZE);
        hbUpOk = hbUpBuf != nullptr;
    } else if (up.status == UPLOAD_FILE_WRITE && hbUpOk) {
        if (up.currentSize > HB_MAX_SIZE - hbUpLen) { hbUpTooBig = true; hbUpOk = false; return; }
        memcpy(hbUpBuf + hbUpLen, up.buf, up.currentSize);
        hbUpLen += up.currentSize;
    } else if (up.status == UPLOAD_FILE_ABORTED) {
        hbUpFree();   // the request failed: its done handler never runs - the 512 KB PSRAM buffer goes now
    }
}

void handleHistoryRestoreDone()
{
    if (!requireAuth() || !requireSameOrigin()) { hbUpFree(); return; }
    String msg, report;
    uint8_t parts = 0, failed = 0;
    bool ticksReset = false;
    HistoryRestoreResult r = HR_INVALID;
    if (hbUpTooBig) msg = T(T_set_hb_too_big);
    else if (!hbUpOk || !hbUpLen) msg = T(T_set_hb_invalid);
    else {
        r = historyBackupRestore(hbUpBuf, hbUpLen, parts, failed, &ticksReset);
        const struct { uint8_t tag; TextId text; } names[] = {
            { HB_TIER_FINE, T_set_hb_part_fine }, { HB_TIER_HOURLY, T_set_hb_part_hourly }, { HB_TIER_DAILY, T_set_hb_part_daily },
            { HB_RECORDS, T_set_hb_part_records }, { HB_RAIN, T_set_hb_part_rain }, { HB_TOTALS, T_set_hb_part_totals } };
        for (const auto& nm : names) {
            if (!(parts & (1u << nm.tag))) continue;
            if (report.length()) report += ", ";
            report += T(nm.text);
            if (failed & (1u << nm.tag)) { report += " "; report += T(T_set_hb_part_failed); }
        }
        msg = r == HR_OK     ? TF(T_set_hb_ok, report)
            : r == HR_NEWER  ? String(T(T_set_hb_newer))
            : r == HR_EMPTY  ? String(T(T_set_hb_empty))
                             : String(T(T_set_hb_invalid));
    }
    hbUpFree();
    HtmlOut html(server, r == HR_OK ? 200 : 400);
    pageStart(html, T(T_set_hb_title), "/api/settings");
    html += "<section><h4>"; html += T(T_set_hb_title); html += "</h4><p><b>"; appendEscaped(html, msg.c_str()); html += "</b></p>";
    if (r == HR_OK && ticksReset) { html += "<p>"; appendEscaped(html, T(T_set_hb_rec_ticks_reset)); html += "</p>"; }
    if (r == HR_OK) html += "<meta http-equiv='refresh' content='30;url=/status'>";
    else { html += "<p><a href='/api/settings?tab=system'>"; html += T(T_ota_back); html += "</a></p>"; }
    html += "</section></body></html>";
    html.finish();
    if (r == HR_OK) {   // storage is sealed now: the restart's flushes are refused, nothing overwrites the restored data
        restartRequest("history restored", 1000);
    }
}

// One firmware update at a time (fw_update.h). Another one running ("Install now",
// MQTT installUpdate): the upload must not touch the OTA state (its start and abort would
// free the buffers the other one is writing into) - the rest of the body is
// discarded and handleOtaDone() answers 409. Web requests run one at a time.
static bool otaRefused = false;
static bool otaUnauth = false;    // no login at the start: nothing taken, nothing written

void handleOtaChunk()
{
    HTTPUpload& up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
        // the login first: an unauthenticated upload must not take the update lock (it would hold back LoRaWAN, TLS
        // outputs and the radio for up to HTTP_UPLOAD_MAX_MS and refuse a real update) - it is discarded, Done answers
        // nor touch the OTA state (another update may own it)
        otaUnauth = !otaWebAuthorized();
        otaRefused = false;
        if (otaUnauth) return;
        otaRefused = !fwUpdateBegin(FWU_WEB_UPLOAD);
        if (otaRefused) return;
        otaUploadStart(otaEspOps(), true, "Web OTA");
        return;
    }
    if (otaRefused || otaUnauth) return;
    if (up.status == UPLOAD_FILE_WRITE)        otaUploadChunk(up.buf, up.currentSize);
    else if (up.status == UPLOAD_FILE_END)     otaUploadFinish();
    else if (up.status == UPLOAD_FILE_ABORTED) { otaUploadAbort(); fwUpdateEnd(FWU_WEB_UPLOAD); }
}

void handleOtaDone()
{
    if (otaUnauth) {   // see handleOtaChunk(): the body was discarded
        otaUnauth = false;
        if (!gCfg.webAdminPass[0]) { server.send(403, "text/html; charset=utf-8", T(T_ota_need_password)); return; }
        if (!requireAuth() || !requireSameOrigin()) return;
        server.send(400, "text/plain; charset=utf-8", T(T_ota_no_file));   // logged in only after the start: send it again
        return;
    }
    if (otaRefused) {   // see handleOtaChunk(): another update owns the OTA state
        otaRefused = false;
        server.send(409, "text/plain; charset=utf-8", T(T_ota_fwu_busy));
        return;
    }
    // the whole request is in: only now may a checked image become the boot one
    const bool allowed = gCfg.webAdminPass[0] && otaWebAuthorized();
    if (allowed) otaUploadCommit();
    else         otaUploadAbort();
    const OtaOutcome o = otaUploadOutcome();
    const String why = otaUploadError();   // before the reset, which clears it
    otaUploadReset();
    if (o != OTA_OUT_OK) fwUpdateEnd(FWU_WEB_UPLOAD);   // a good image keeps it: the restart follows
    if (!gCfg.webAdminPass[0]) {   // never without a password: the setup access point (button, own AP) is the fallback
        server.send(403, "text/html; charset=utf-8", T(T_ota_need_password));   // the text carries entities
        return;
    }
    if (!requireAuth() || !requireSameOrigin()) return;
    const bool js = server.hasArg("js");
    String msg = o == OTA_OUT_OK      ? String(T(T_ota_ok))
               : o == OTA_OUT_REFUSED ? TF(T_ota_refused, why)
               : o == OTA_OUT_FAILED  ? TF(T_ota_failed, why)
                                      : String(T(T_ota_no_file));
    const int code = o == OTA_OUT_OK ? 200 : 400;
    if (js) {
        server.send(code, "text/plain; charset=utf-8", msg);
    } else {
        HtmlOut html(server, code);
        pageStart(html, T(T_ota_title), "/api/settings");
        html += "<section><h4>"; html += T(T_ota_title); html += "</h4><p><b>"; appendEscaped(html, msg.c_str()); html += "</b></p>";
        if (o == OTA_OUT_OK) {
            // no JavaScript: the meta refresh opens the status page once the node is back
            html += "<meta http-equiv='refresh' content='30;url=/status'><p>"; html += T(T_ota_reconnect); html += "</p>";
        } else {
            html += "<p><a href='/api/settings?tab=system'>"; html += T(T_ota_back); html += "</a></p>";
        }
        html += "</section></body></html>";
        html.finish();
    }
    if (o == OTA_OUT_OK) {
        restartRequest("firmware update (web)", 1000);
    }
}

// "Install now" (Settings -> System, gh_update.h): POST /api/ota/github (v = the
// offered version) starts it in the upload task, GET /api/ota/github is polled:
// {"state":0 idle|1 running|2 failed|3 done,"done":bytes,"total":bytes,"msg":"..."}.
void handleGhInstallStart()
{
    if (!gCfg.webAdminPass[0]) {   // like the upload: never without a password
        server.send(403, "text/plain; charset=utf-8", T(T_ota_need_password));
        return;
    }
    if (!requireAuth() || !requireSameOrigin()) return;
    if (fwUpdateBusy()) {
        server.send(409, "text/plain; charset=utf-8", T(T_ota_fwu_busy));
        return;
    }
    if (!ghInstallRequest(formArg("v").c_str())) {
        server.send(409, "text/plain; charset=utf-8", T(T_ota_install_busy));
        return;
    }
    server.send(202, "text/plain", "started");
}

void handleGhInstallState()
{
    const GhInstallStatus st = ghInstallStatus();
    JsonDocument j;
    j["state"] = (int)st.state;
    j["done"]  = st.done;
    j["total"] = st.total;
    if (st.state == GH_INST_FAILED && st.ce.kind != CE_NONE) {   // a connection / HTTP failure in plain words
        char text[640];
        connErrSentence(st.ce, i18nCurrent(), "github.com", nullptr, text, sizeof(text));
        j["msg"] = TF(T_ota_failed, text);
    } else {
        j["msg"] = st.state == GH_INST_FAILED ? TF(T_ota_failed, st.msg) : String(st.msg);
    }
    String out;
    serializeJson(j, out);
    server.send(200, "application/json", out);
}

// "Check for updates now" (Settings -> System): POST /api/ota/check asks the upload task for one check of the update URL (works with
// the daily check off - it never runs by itself then); GET is polled: {"busy":bool,"newer":"<version>","text":"<result in words>"}.
void handleUpdateCheckStart()
{
    wxUpdateCheckNow();
    server.send(202, "text/plain", "started");
}

void handleUpdateCheckState()
{
    char up[24], st[64];
    bool test;
    wxUpdateAvailable(up, sizeof(up), &test);
    wxUpdateStatus(st, sizeof(st));
    JsonDocument j;
    j["busy"] = wxUpdateChecking();
    j["newer"] = up;
    j["text"] = up[0] ? (test ? TF(T_upd_test_version, String(up)) : String(up)) : updateStatusText(st);
    String out;
    serializeJson(j, out);
    server.send(200, "application/json", out);
}

// "Test connection" of a TTN network sensor (settings, Sensors): POST /api/net/test
// takes the slot's fields of the form (nothing is saved; an empty API key = the
// stored one), the upload task makes one request, GET /api/net/test is polled
// for the result: {"state":0|1|2,"text":"..."} (plain text lines, the page
// shows them with textContent).
void handleNetTestStart()
{
    const int i = formArg("slot").toInt();
    std::unique_ptr<NetSlotCfg> d(new (std::nothrow) NetSlotCfg());
    if (!d) { server.send(503, "text/plain", "low memory"); return; }
    if (i < 0 || i >= NET_SLOTS || !netSlotFromForm(i, *d) || !netTtnCfgValid(*d) || !netTtnTestStart(*d)) {
        server.send(400, "text/plain; charset=utf-8", T(T_set_net_test_failed));
        return;
    }
    server.send(202, "text/plain", "started");
}

// UWN-Link receive, "Accept the next counter" (settings, network sensors): the home node forgets the stored counter once.
void handleLinkRepair()
{
    const int slot = server.arg("slot").toInt() - 1;   // 1-based, like uwnLink.receive[].slot
    bool any = false;
    if (slot >= 0 && slot < NET_SLOTS) { NetGuard ng; any = gCfg.net[slot].type == NET_LINK; }
    if (!any) { server.send(409, "text/plain; charset=utf-8", T(T_set_ul_repair_failed)); return; }
    ulRxRepairRequest(slot);
    server.send(200, "text/plain", "ok");
}

void handleNetTestResult()
{
    const NetTtnTest r = netTtnTestState();
    String text;
    if (r.state == NET_TEST_RUNNING) text = T(T_set_net_test_running);
    else if (r.state == NET_TEST_DONE) {
        auto line = [&text](const String& s) { if (text.length()) text += '\n'; text += s; };
        if (r.err == NET_ERR_NONE || r.err == NET_ERR_NO_VALUES) {
            if (r.empty) {
                line(T(T_set_net_test_empty));
            } else {
                char when[24] = "";
                struct tm lt;
                localTimeOf((time_t)r.up.epoch, lt);
                strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &lt);
                line(TF(T_set_net_test_uplink, when, agoSeconds(r.ageSec)));
                if (r.up.hasSignal) line(TF(T_st_net_ttn_signal, String(r.up.gateways), String((int)lroundf(r.up.rssi)), String(r.up.snr, 1)));
                static const char* const units[VF_COUNT] = { "\xC2\xB0" "C", "%", "hPa", "m/s", "m/s", "\xC2\xB0", "mm", "", "lx" };
                String vals;
                for (int f = 0; f < VF_COUNT; f++) {
                    if (!(r.v.has & (1u << f))) continue;
                    if (vals.length()) vals += "; ";
                    vals += vsFieldKey((uint8_t)f); vals += ' '; vals += String(r.v.v[f], 1); vals += units[f];
                }
                line(r.err == NET_ERR_NO_VALUES ? String(T(T_st_net_err_values)) : TF(T_set_net_test_values, vals));
                if (r.up.hasBattery && !r.up.batteryOk) line(T(T_st_battery_low));
            }
        } else if (r.err == NET_ERR_TLS) {
            line(T(T_st_net_err_tls));
        } else if (r.err == NET_ERR_WAIT) {
            line(T(T_st_net_err_wait));
        } else if (r.err == NET_ERR_HTTP) {
            line(r.http == 401 || r.http == 403 ? String(T(T_set_net_test_auth)) : r.http == 404 ? String(T(T_set_net_test_404))
               : r.http < 0 ? TF(T_set_net_test_conn, String(r.http)) : TF(T_st_net_err_http, String(r.http)));
        } else {
            line(T(r.err == NET_ERR_JSON ? T_st_net_err_json : T_set_net_test_failed));
        }
    }
    JsonDocument doc(psramJsonAllocator());   // not a public endpoint: no CORS header
    doc["state"] = r.state;
    doc["text"] = text;
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// "Send test" buttons of the Alarms tab: the tab's fields are applied (so an
// unsaved channel works), then one test message is queued for the channel.
void handleAlarmTest()
{
    String rejected;
    applyAlarmForm(rejected);
    alarmsTest((uint8_t)server.arg("testch").toInt());
    server.sendHeader("Location", "/api/settings?tab=alarms&test=1");
    server.send(303);
}

// The Alarms tab's own form (form='aform').
void handleAlarmSave()
{
    String rejected;
    applyAlarmForm(rejected);
    if (rejected.length()) { renderSettings(TF(T_set_saved_except, rejected), true, 400); return; }
    server.sendHeader("Location", "/api/settings?tab=alarms&saved=1");
    server.send(303);
}

// GET /api/alarms (docs/api/schemas/alarms.schema.json): rules and state, no secrets.
void handleApiAlarms()
{
    std::unique_ptr<AlarmRule[]> rules(new (std::nothrow) AlarmRule[ALARM_RULES]);
    std::unique_ptr<AlarmState[]> st(new (std::nothrow) AlarmState[ALARM_RULES]);
    std::unique_ptr<AlarmChannels> ch(new (std::nothrow) AlarmChannels());
    if (!rules || !st || !ch) { server.send(500, "text/plain", "JSON allocation failed"); return; }
    alarmsSnapshot(rules.get(), st.get());
    alarmsLock();
    *ch = alarmsChannels();
    alarmsUnlock();
    JsonDocument doc(psramJsonAllocator());
    alarmsJson(doc, rules.get(), st.get(), *ch, gCfg, alarmClockSec(), [](const char* internalId, char* customId) -> uint32_t {
        LogicalSensor e;
        if (!lsGetByInternalId(internalId, e)) return 0;
        snprintf(customId, LS_CUSTOM_ID_MAX + 1, "%s", e.customId);
        return e.sourceId;
    }, [](const char* stored, char* out, size_t len) -> size_t { return vrToShown(stored, out, len); });
    sendJsonDoc(doc, "alarms");
}

// mDNS (docs/api.md#discovery-mdns): <hostname>.local plus _http._tcp and
// _weathernode._tcp on port 80, TXT api=<API_VERSION>, path=/api/info.
// Started together with the web server, i.e. only once Wi-Fi is up; the
// IDF mDNS responder then follows Wi-Fi reconnects by itself. The host
// name is fixed until the next restart (the device name is a restart field).
// A failed start is retried every 30 s by webApiTask.
bool          mdnsStarted = false;
unsigned long mdnsTriedMs = 0;

void mdnsStart()
{
    if (mdnsStarted) return;
    mdnsTriedMs = millis();
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));   // = the DHCP hostname (wifi_mqtt.cpp)
    if (!MDNS.begin(host)) {
        dbgSerial.println("mDNS: start failed.");
        return;
    }
    char ver[8];
    snprintf(ver, sizeof(ver), "%d", API_VERSION);
    const char* name = gCfg.deviceName[0] ? gCfg.deviceName : host;
    MDNS.setInstanceName(name);
    for (const char* svc : { "http", "weathernode" }) {
        MDNS.addService(svc, "tcp", 80);
        MDNS.addServiceTxt(svc, "tcp", "api", ver);
        MDNS.addServiceTxt(svc, "tcp", "path", "/api/info");
    }
    if (server.tlsRunning()) MDNS.addService("https", "tcp", 443);
    mdnsStarted = true;
    dbgSerial.printf("mDNS: http://%s.local/ (_http._tcp, _weathernode._tcp)\n", host);
}

void mdnsStop()
{
    if (!mdnsStarted) return;
    MDNS.end();
    mdnsStarted = false;
}

// Starts the web server (webApiTask, under serverMutex): plain HTTP on port
// 80 always; with HTTPS enabled first the HTTPS listener on 443 (see
// httpsStartListener()). Anything that keeps HTTPS from running leaves plain
// HTTP with all its connections and says why on the status page
// (httpsStatus()) - a broken certificate never locks the admin out.
constexpr int HTTP_SOCKETS          = 7;   // plain alone
constexpr int HTTP_SOCKETS_WITH_TLS = 3;   // plain next to HTTPS (redirects, the own access point)
constexpr int HTTPS_SOCKETS         = 5;   // HTTPS connections = TLS sessions (~33 KB PSRAM each)


void logHttpsCode(const char* what, HttpsState s, int code, size_t internalFree)
{
    dbgSerial.printf("HTTPS not started: %s%s (code %s0x%04X, %u bytes internal RAM free) - plain HTTP only.\n",
                     httpsStateName(s), what, code < 0 ? "-" : "", (unsigned)(code < 0 ? -code : code), (unsigned)internalFree);
}

// The HTTPS listener (https_cert.h httpsPlanPair()): the uploaded pair when
// it is usable; else the generated pair from an earlier start if it still
// names <hostname>.local and the current station address and has not
// expired; else a new generated pair (stored, never over the uploaded one).
// A generated pair needs the station address: without it (only the own
// access point is up) HTTPS waits and webApiTask restarts the server once
// Wi-Fi connects.
// A stored generated pair made for another device name (or before the name
// scheme "Universal Weather Node <name>") is made again.
static bool generatedCommonNameIsCurrent(const char* storedCommonName, const char* host)
{
    char expected[HTTPS_GENERATED_CN_MAX + 1];
    return httpsGeneratedCommonName(gCfg.deviceName, host, expected, sizeof(expected)) && !strcmp(storedCommonName, expected);
}

void httpsStartListener(HttpsStatus& st)
{
    HttpsPem uploaded, generated;
    HttpsCertInfo uploadedInfo, generatedInfo;
    int code = 0;
    httpsPemLoad(uploaded, HTTPS_PAIR_UPLOADED);
    const bool uploadedValid = uploaded.havePair() &&
        httpsVerifyPair(uploaded.cert, uploaded.certLen, uploaded.key, uploaded.keyLen, &uploadedInfo, &code) == HV_OK;
    st.uploadedRejected = (uploaded.certLen || uploaded.keyLen) && !uploadedValid;
    if (st.uploadedRejected)
        dbgSerial.printf("HTTPS: the uploaded certificate / key is not usable (code -0x%04X) - using a generated one.\n", (unsigned)(code < 0 ? -code : code));
    uint8_t ip[4];
    const bool ipKnown = stationIpv4(ip);
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char dnsName[HOSTNAME_MAX_LEN + 8];
    snprintf(dnsName, sizeof(dnsName), "%s.local", host);
    bool generatedFits = false;
    if (!uploadedValid && ipKnown && httpsPemLoad(generated, HTTPS_PAIR_GENERATED) && generated.havePair())
        generatedFits = httpsVerifyPair(generated.cert, generated.certLen, generated.key, generated.keyLen, &generatedInfo) == HV_OK &&
                        httpsCertNamesCover(generatedInfo.names, dnsName, ip) && !generatedInfo.expired &&
                        generatedCommonNameIsCurrent(generatedInfo.subject, host);
    const HttpsPairPlan plan = httpsPlanPair(true, uploadedValid, ipKnown, generatedFits);
    const size_t freeBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (plan == HTTPS_PLAN_WAIT_FOR_STATION_IP) {
        st.state = HTTPS_WAITING_FOR_NETWORK;
        httpsWaitingForStation = true;
        dbgSerial.println("HTTPS: waiting for the Wi-Fi address (the generated certificate names it) - plain HTTP meanwhile.");
        return;
    }
    if (!httpsEnoughMemoryToStart(freeBefore)) {
        st.state = HTTPS_LOW_MEMORY;
        logHttpsCode("", HTTPS_LOW_MEMORY, 0, freeBefore);
        return;
    }
    if (plan == HTTPS_PLAN_GENERATE) {
        char subject[128];
        httpsGeneratedSubject(gCfg.deviceName, host, subject, sizeof(subject));
        const size_t psBefore = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        const size_t minBefore = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
        const unsigned long t0 = millis();
        code = httpsGenerate(subject, dnsName, ip, generated);
        const unsigned long ms = millis() - t0;
        if (!code) {   // read back like a stored pair: its names and dates for the status
            int verifyCode = 0;
            if (httpsVerifyPair(generated.cert, generated.certLen, generated.key, generated.keyLen, &generatedInfo, &verifyCode) != HV_OK)
                code = verifyCode ? verifyCode : -1;
        }
        if (code) {
            st.state = HTTPS_GENERATE_FAILED;
            st.code = code;
            logHttpsCode(" (certificate generation)", HTTPS_GENERATE_FAILED, code, freeBefore);
            return;
        }
        const size_t minAfter = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
        char low[24] = "";
        if (minAfter < minBefore) snprintf(low, sizeof(low), " (low %u)", (unsigned)minAfter);
        dbgSerial.printf("HTTPS: generated a self-signed certificate (%s, %s, %u.%u.%u.%u) in %lu ms; internal RAM %u -> %u%s, "
                         "PSRAM %u -> %u bytes free; web task stack %u bytes unused.\n",
                         subject, dnsName, ip[0], ip[1], ip[2], ip[3], ms, (unsigned)freeBefore,
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), low,
                         (unsigned)psBefore, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                         (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    }
    const bool useUploaded = plan == HTTPS_PLAN_UPLOADED;
    const HttpsPem& pem = useUploaded ? uploaded : generated;
    const HttpsCertInfo& info = useUploaded ? uploadedInfo : generatedInfo;
    const size_t freeStart = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t psStart = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const esp_err_t e = server.beginTls(443, pem.cert, pem.certLen, pem.key, pem.keyLen, HTTPS_SOCKETS);
    if (e != ESP_OK) {
        st.state = HTTPS_START_FAILED;
        st.code = e;
        logHttpsCode("", HTTPS_START_FAILED, e, freeStart);
        return;
    }
    st.state = HTTPS_RUNNING;
    st.source = useUploaded ? HTTPS_SOURCE_UPLOADED : HTTPS_SOURCE_GENERATED;
    st.port = 443;
    strlcpy(st.subject, info.subject, sizeof(st.subject));
    strlcpy(st.notAfter, info.notAfter, sizeof(st.notAfter));
    st.names = info.names;
    char names[160];
    httpsCertNamesText(info.names, names, sizeof(names));
    dbgSerial.printf("HTTPS started on port 443 (%s certificate %s [%s], %s, valid until %s%s); internal RAM %u -> %u, PSRAM %u -> %u bytes free.\n",
                     httpsCertSourceName((HttpsCertSource)st.source), info.subject, names, info.keyType, info.notAfter,
                     info.expired ? ", EXPIRED" : "", (unsigned)freeStart, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)psStart, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void serverStart()
{
    HttpsStatus st;
    httpsWaitingForStation = false;
    if (gCfg.httpsEn) httpsStartListener(st);
    httpsSetStatus(st);
    server.begin(server.tlsRunning() ? HTTP_SOCKETS_WITH_TLS : HTTP_SOCKETS);
    dbgSerial.println("Web API started on port 80 (/, /status, /api/data, /api/info, /api/history, /api/settings, /help).");
}

// Stops and starts the server with mDNS (webApiTask, under serverMutex): HTTPS
// picks its certificate again.
void serverRestart(const char* why)
{
    dbgSerial.printf("Web API: restarting the server (%s).\n", why);
    server.stop();
    mdnsStop();
    serverStart();
    mdnsStart();
}

// Runs on its own FreeRTOS task (core 0) once webApiSetup() spawns it:
// starts / stops the server and mDNS with the Wi-Fi state and carries out
// a deferred restart. The requests themselves are handled on the server's
// own task (http_server.cpp, also core 0), never behind the main loop's
// LoRa airtime; cross-task access to history.cpp's ring buffer / Config's
// volatile int fields is handled by historyMutex in history.cpp and
// `volatile` on the relevant Config fields — see the comments at each.
void webApiTask(void*)
{
    // Task watchdog (120 s, main.cpp): a pass takes milliseconds; a stuck
    // SSE push, captive DNS or server start resets the node with a core dump.
    esp_task_wdt_add(nullptr);
    for (;;) {
        esp_task_wdt_reset();
        xSemaphoreTake(serverMutex, portMAX_DELAY);
        if (!((gCfg.wifiEn && gCfg.webApiEn) || apSetupActive())) {   // the setup access point serves the web interface also with both off
            if (serverStarted) {
                server.stop();
                serverStarted = false;
                mdnsStop();
            }
        } else if (!serverStarted && (wifiIsConnected() || apIsActive())) {
            serverStart();
            serverStarted = true;
            mdnsStart();
        }
        if (serverStarted && httpsRegenerateAtMs && (long)(millis() - httpsRegenerateAtMs) >= 0) {
            httpsRegenerateAtMs = 0;
            if (httpsPemSave("", 0, "", 0, HTTPS_PAIR_GENERATED)) serverRestart("new HTTPS certificate requested");
        } else if (serverStarted && httpsWaitingForStation && wifiIsConnected()) {
            serverRestart("Wi-Fi up: HTTPS with a certificate for its address");
        }
        if (serverStarted && !mdnsStarted && millis() - mdnsTriedMs >= 30000 && (wifiIsConnected() || apIsActive())) mdnsStart();
        if (serverStarted) ssePoll();   // under the mutex: the server is not stopped meanwhile
        // captive DNS of the own access point (under the mutex, like the server start / stop)
        apDnsService(serverStarted);
        xSemaphoreGive(serverMutex);

        // only state changes here: no request waits on this loop - but the
        // captive DNS does (a phone fires a burst of lookups when it joins)
        vTaskDelay((apIsActive() ? 20 : 50) / portTICK_PERIOD_MS);
    }
}

} // namespace

// A value of a sensor got another key (a computed value renamed in the settings): what refers to it by structure follows - its
// metadata (quantity, out flag), the station value references, the pool series, the alarm rules. Formulas are rewritten by the
// caller (compRenameName); free texts (placeholders in messages, uploads) are not. Two parts: the table part runs under the
// table lock (the caller holds it), the rest (recorded values, dashboard, alarm rules) takes its own locks and must run AFTER
// the table lock is released - nothing else is ever locked while TablesGuard is held (lsensors.h).
void valueKeyRenamedTable(const char* iid, const char* from, const char* to)
{
    TablesGuard g;
    vmEdit([&](ValueMetaTable& m) {
        const int vi = vmFind(m, iid, from);
        if (vi >= 0) vmMove(m, iid, from, to);   // quantity, the output bits ... move with the value
    });
    vwmMoveNode(iid, from, to);   // the views selected for it too
    for (int sv = 0; sv < SV_COUNT; sv++) {
        ValueRef r;
        if (!vrParse(gCfg.stationRef[sv], r) || r.kind != VR_VALUE || strcmp(r.internalId, iid) || strcmp(r.key, from)) continue;
        char text[SV_REF_LEN];
        snprintf(text, sizeof(text), "@%s.%s", iid, to);
        svSetRef(sv, text);
    }
}
void valueKeyRenamedOthers(const char* iid, const char* from, const char* to)
{
    {   // the recorded values and the dashboard follow the key (the data stays in its columns)
        char f[HIST_REF_LEN], to2[HIST_REF_LEN];
        snprintf(f, sizeof f, "@%s.%s", iid, from); snprintf(to2, sizeof to2, "@%s.%s", iid, to);
        std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
        std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
        if (h && d) {
            histCfgRead(*h); dashCfgRead(*d);
            const int hn = hcRename(*h, iid, from, to), dn = dashRename(*d, iid, from, to);
            if (hn) { historyRenameRef(f, to2); histCfgWrite(*h); }
            if (dn) dashCfgWrite(*d);
        }
        recordsRename(iid, from, to);   // the records follow the key too
    }
    alarmsLock();
    bool alarmChanged = false;
    AlarmRule* rules = alarmsRules();
    for (int i = 0; i < ALARM_RULES; i++)
    {
        char old[VR_TEXT_MAX];
        snprintf(old, sizeof old, "@%s.%s", iid, from);
        const size_t ol = strlen(old);
        AlarmRule& r = rules[i];
        if (r.src == AS_VALUE && !strncmp(r.ref, old, ol) && (r.ref[ol] == '\0' || r.ref[ol] == '.')) {   // the key, with or without a view
            char nref[VR_TEXT_MAX];
            snprintf(nref, sizeof nref, "@%s.%s%s", iid, to, r.ref + ol);
            strlcpy(r.ref, nref, sizeof r.ref);
            alarmChanged = true;
        }
    }
    if (alarmChanged) alarmsSave();
    alarmsUnlock();
    {   // the fields of the weather networks that read the value
        char f[VR_TEXT_MAX], t[VR_TEXT_MAX];
        snprintf(f, sizeof f, "@%s.%s", iid, from); snprintf(t, sizeof t, "@%s.%s", iid, to);
        orefsRename(f, t);
    }
}


// Unknown path: a short page in the visitor's language with the links.
void handleNotFound()
{
    selectLanguage();
    const String uri = server.uri();
    if (uri.startsWith("/api/")) { server.send(404, "text/plain; charset=utf-8", TF(T_c_not_found, uri)); return; }   // API clients: plain text
    HtmlOut html(server, 404);   // a page: the normal layout with the navigation
    pageStart(html, T(T_c_not_found_title), "");
    String u; appendEscaped(u, uri.c_str());
    html += "<section><p>"; html += TF(T_c_not_found_text, "<code>" + u + "</code>"); html += "</p></section></body></html>";
    html.finish();
}

// The decoder download and wind-direction calibration
// (portal_pages.h). The decoder is public (no secrets);
// the calibration is a setting: admin login, same-origin for the save, and
// only on a board with a vane input.
void handleDecoder()
{
    pageSendDecoder(server);
}

void handleCalibratePage()
{
    pageSendCalibrate(server);
}

void handleCalibrateSample()
{
    pageSendCalibrateSample(server);
}

void handleCalibrateSave()
{
    if (pageCalibrateSave(server)) dbgSerial.printf("Web: wind-direction calibration saved (%d positions)\n", gCfg.windDirCalCount);
}

// ---------------------------------------------------------------------------
// Route policy: what a route checks BEFORE its handler runs is declared where
// it is registered (route() in webApiSetup()), not repeated in each handler.
// Order, always the same: language, no-store header, the heavy-page refusal
// (+ the guard held until the handler returns), the login, the same-origin check.
//   POL_LANG         selectLanguage() (the handler's texts: T() / TF())
//   POL_HEAVY        webBusyRefused() (503 while an HTTPS request runs on little memory) + WebHeavyGuard
//   POL_AUTH         requireAuth() (Digest login; no admin password set = 403)
//   POL_WIZARD       requireWizardAuth(): open while the setup wizard allows it, else the login
//   POL_SAME_ORIGIN  requireSameOrigin() (CSRF guard of state-changing POSTs)
//   POL_NO_STORE     Cache-Control: no-store (also on its error answers)
//   POL_CALIBRATE    only on a board with a vane input (else 404), then the login
// What depends on the request stays in the handler: the wizard's step (handleSettingsPost(), handleSetupPage()),
// the OTA / restore uploads (they free their upload buffer on a refusal), "Install now" (its own 403 text).
// ---------------------------------------------------------------------------
enum : uint8_t {
    POL_NONE = 0, POL_LANG = 1, POL_HEAVY = 2, POL_AUTH = 4, POL_WIZARD = 8,
    POL_SAME_ORIGIN = 16, POL_NO_STORE = 32, POL_CALIBRATE = 64,
};

void runRoute(void (*handler)(), uint8_t pol)
{
    if (pol & POL_LANG) selectLanguage();
    if (pol & POL_NO_STORE) server.sendHeader("Cache-Control", "no-store");
    // the access checks after the heavy refusal, as the handlers did
    auto allowed = [pol]() {
        if ((pol & POL_CALIBRATE) && !boardPcbAllowed()) { handleNotFound(); return false; }
        if ((pol & (POL_AUTH | POL_CALIBRATE)) && !requireAuth()) return false;
        if ((pol & POL_WIZARD) && !requireWizardAuth()) return false;
        if ((pol & POL_SAME_ORIGIN) && !requireSameOrigin()) return false;
        return true;
    };
    if (pol & POL_HEAVY) {
        if (webBusyRefused()) return;
        WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
        if (allowed()) handler();
    } else if (allowed()) {
        handler();
    }
}

// Registers a route with its policy; upload: the chunk handler of an upload route (runs without the policy: it
// only collects the body, the checks run in the handler once the request is complete).
void route(const char* uri, HTTPMethod method, void (*handler)(), uint8_t pol, void (*upload)() = nullptr)
{
    HttpServer::THandler fn = pol ? HttpServer::THandler([handler, pol]() { runRoute(handler, pol); }) : HttpServer::THandler(handler);
    if (upload) server.on(uri, method, fn, upload);
    else        server.on(uri, method, fn);
}

void webApiSetup()
{
    route("/", HTTP_GET, handleChartPage, POL_NONE);
    route("/status", HTTP_GET, handleStatusPage, POL_LANG | POL_HEAVY);
    route("/chart", HTTP_GET, handleChartRedirect, POL_NONE);
    route("/api/data", HTTP_GET, handleApiData, POL_NONE);
    route("/api/info", HTTP_GET, handleApiInfo, POL_NONE);
    route("/api/health", HTTP_GET, handleApiHealth, POL_NONE);
    route("/metrics", HTTP_GET, handleMetrics, POL_NONE);
    route("/api/events", HTTP_GET, handleApiEvents, POL_NONE);
    route("/api/records", HTTP_GET, handleApiRecords, POL_NONE);
    route("/api/views", HTTP_GET, handleApiViews, POL_NONE);
    route("/api/weewx", HTTP_GET, handleApiWeewx, POL_NONE);
    route("/api/weewx/records", HTTP_GET, handleApiWeewxRecords, POL_NONE);
    route("/api/weewx/live", HTTP_GET, handleApiWeewxLive, POL_NONE);
    route("/api/time", HTTP_POST, handleApiTime, POL_NO_STORE);
    route("/manifest.webmanifest", HTTP_GET, handleManifest, POL_NONE);
    route("/sw.js", HTTP_GET, handleServiceWorker, POL_NONE);
    route("/icon-192.png", HTTP_GET, handleIcon192, POL_NONE);
    route("/icon-512.png", HTTP_GET, handleIcon512, POL_NONE);
    route("/icon-maskable-512.png", HTTP_GET, handleIconMaskable, POL_NONE);
    route("/apple-touch-icon.png", HTTP_GET, handleAppleTouch, POL_NONE);
    route("/apple-touch-icon-precomposed.png", HTTP_GET, handleAppleTouch, POL_NONE);
    route("/favicon-32.png", HTTP_GET, handleFavicon, POL_NONE);
    route("/favicon.ico", HTTP_GET, handleFavicon, POL_NONE);
    route("/api/alarms", HTTP_GET, handleApiAlarms, POL_NONE);
    route("/api/alarms/test", HTTP_POST, handleAlarmTest, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/ota/github", HTTP_POST, handleGhInstallStart, POL_LANG);
    route("/api/ota/github", HTTP_GET, handleGhInstallState, POL_LANG | POL_AUTH | POL_NO_STORE);
    route("/api/ota/check", HTTP_POST, handleUpdateCheckStart, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/ota/check", HTTP_GET, handleUpdateCheckState, POL_LANG | POL_AUTH | POL_NO_STORE);
    route("/api/net/test", HTTP_POST, handleNetTestStart, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/net/test", HTTP_GET, handleNetTestResult, POL_LANG | POL_AUTH | POL_NO_STORE);
    route("/api/link/repair", HTTP_POST, handleLinkRepair, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/alarms/save", HTTP_POST, handleAlarmSave, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    for (const char* uri : { "/api/data", "/api/info", "/api/health", "/metrics", "/api/history", "/api/dashboard", "/api/records", "/api/views", "/api/alarms", "/api/events", "/api/weewx", "/api/weewx/records", "/api/weewx/live" })
        route(uri, HTTP_OPTIONS, handlePublicApiOptions, POL_NONE);
    route("/api/settings", HTTP_GET, handleSettingsGet, POL_LANG | POL_HEAVY | POL_AUTH);
    route("/api/settings", HTTP_POST, handleSettingsPost, POL_LANG | POL_HEAVY);
    route("/api/settings/backup", HTTP_GET, handleSettingsBackup, POL_LANG | POL_HEAVY | POL_AUTH | POL_SAME_ORIGIN | POL_NO_STORE);
    route("/api/display/preview", HTTP_POST, handleDisplayPreview, POL_HEAVY | POL_AUTH | POL_SAME_ORIGIN | POL_NO_STORE);
    route("/api/display/saver", HTTP_POST, handleSaverPreview, POL_HEAVY | POL_AUTH | POL_SAME_ORIGIN | POL_NO_STORE);
    route("/api/display/wake", HTTP_POST, handleDisplayWake, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/placeholders", HTTP_GET, handlePlaceholders, POL_HEAVY | POL_AUTH | POL_NO_STORE);
    route("/api/computed/check", HTTP_POST, handleComputedCheck, POL_HEAVY | POL_AUTH | POL_SAME_ORIGIN | POL_NO_STORE);
    route("/api/settings/rfsensors", HTTP_GET, handleRfSensorTable, POL_LANG | POL_AUTH);
    route("/api/settings/hint", HTTP_GET, handleSettingsHint, POL_LANG | POL_AUTH);
    route("/api/settings/ui.js", HTTP_GET, handleSettingsUiJs, POL_NONE);
    route("/api/settings/reset", HTTP_POST, handleSettingsReset, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/diag/crash", HTTP_POST, handleCrashTest, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/system/reset", HTTP_POST, handleSystemReset, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/diag/coredump", HTTP_GET, handleCoreDump, POL_LANG | POL_AUTH | POL_NO_STORE);
    route("/api/https/certificate", HTTP_GET, handleHttpsCertificate, POL_LANG | POL_NO_STORE);
    route("/api/https/regenerate", HTTP_POST, handleHttpsRegenerate, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/settings/restore", HTTP_POST, handleSettingsRestore, POL_LANG | POL_HEAVY | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/ota", HTTP_POST, handleOtaDone, POL_LANG, handleOtaChunk);
    route("/api/log", HTTP_GET, handleLogPage, POL_LANG | POL_AUTH);
    route("/api/log/raw", HTTP_GET, handleLogRaw, POL_LANG | POL_AUTH);
    route("/api/log/clear", HTTP_POST, handleLogClear, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/davis/log", HTTP_GET, handleDavisLog, POL_LANG | POL_AUTH);
    route("/api/i2c/diag", HTTP_GET, handleI2cDiagGet, POL_LANG | POL_AUTH | POL_NO_STORE);
    route("/api/report", HTTP_GET, handleSupportReport, POL_LANG | POL_HEAVY | POL_AUTH | POL_NO_STORE);
    route("/api/i2c/diag", HTTP_POST, handleI2cDiagPost, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/rf/trace", HTTP_GET, handleRfTraceGet, POL_LANG | POL_AUTH);
    route("/api/rf/trace", HTTP_POST, handleRfTracePost, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/rf/probe", HTTP_GET, handleRfProbeGet, POL_LANG | POL_AUTH | POL_NO_STORE);
    route("/api/rf/probe", HTTP_POST, handleRfProbePost, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/rf/spectrum", HTTP_GET, handleRfSpectrumGet, POL_LANG | POL_AUTH);
    route("/api/rf/spectrum", HTTP_POST, handleRfSpectrumPost, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/spectrum", HTTP_GET, handleSpectrumPage, POL_LANG | POL_AUTH);
    route("/api/rf/iq", HTTP_GET, handleRfIqGet, POL_LANG | POL_AUTH);
    route("/api/rf/iq", HTTP_POST, handleRfIqPost, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/rf/iq/file", HTTP_GET, handleRfIqFile, POL_LANG | POL_AUTH);
    route("/api/rf/sensor", HTTP_POST, handleRfSensorPost, POL_LANG | POL_WIZARD | POL_SAME_ORIGIN);
    route("/api/history", HTTP_GET, handleApiHistory, POL_NONE);
    route("/api/history/remove", HTTP_POST, handleHistoryRemove, POL_LANG | POL_AUTH | POL_SAME_ORIGIN);
    route("/api/dashboard", HTTP_GET, handleApiDashboard, POL_NONE);
    route("/api/history/backup", HTTP_GET, handleHistoryBackup, POL_LANG | POL_HEAVY | POL_AUTH | POL_SAME_ORIGIN | POL_NO_STORE);
    route("/api/history/restore", HTTP_POST, handleHistoryRestoreDone, POL_LANG, handleHistoryRestoreChunk);
    route("/help", HTTP_GET, handleHelp, POL_NONE);
    route("/help.md", HTTP_GET, handleHelpMd, POL_NONE);
    route("/setup", HTTP_GET, handleSetupPage, POL_LANG | POL_HEAVY);
    route("/setup/done", HTTP_POST, handleSetupDone, POL_LANG | POL_WIZARD | POL_SAME_ORIGIN);
    route("/setup/login", HTTP_POST, handleSetupLogin, POL_LANG | POL_SAME_ORIGIN);
    route("/api/wifi/scan", HTTP_GET, handleWifiScan, POL_WIZARD);
    route("/api/setupap/close", HTTP_POST, handleSetupApClose, POL_AUTH | POL_SAME_ORIGIN);
    route("/decoder", HTTP_GET, handleDecoder, POL_NONE);
    route("/calibrate", HTTP_GET, handleCalibratePage, POL_LANG | POL_CALIBRATE);
    route("/calibrate/sample", HTTP_GET, handleCalibrateSample, POL_LANG | POL_CALIBRATE);
    route("/calibrate/save", HTTP_POST, handleCalibrateSave, POL_LANG | POL_CALIBRATE | POL_SAME_ORIGIN);
    server.onNotFound(handleNotFound);
    server.onPreRoute(webPreRoute);

    // Priority 1 == the main loop task's own priority (Arduino's default
    // "loopTask"). The handlers run on the server's task (12 KB stack,
    // http_server.cpp); this one starts / stops it and calls
    // systemRestart() (saves rain statistics and records to NVS).
    xTaskCreatePinnedToCore(webApiTask, "webApi", 8192, nullptr, 1, &webApiTaskHandle, 0);
}
