#include "rf_band.h"
#include "web_api.h"
#include "sensor_totals.h"
#include <WiFi.h>   // no longer pulled in by WebServer.h (Arduino-ESP32 3.x)
#include "system_restart.h"
#include "globals.h"
#include "params.h"
#include "config_merge.h"
#include "board_io.h"
#include "heltec_board.h"
#include "psram.h"
#include "psram_json.h"
#include "sources.h"
#include "computed.h"
#include "extra_values.h"
#include "lora_payload.h"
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
#include "time_sync.h"
#include "wx_upload.h"
#include "lora_transport.h"
#include "wind_window.h"
#include "rf_sensors.h"
#include "davis_rx.h"
#include "status_led.h"
#include "rf_trace.h"
#include "ota_upload.h"
#include "gh_update.h"
#include "i18n.h"
#include "setup_wizard.h"
#include "records.h"
#include "out_status.h"
#include "calibration.h"
#include "tz_list.h"
#include "astro.h"
#include "rf_stats.h"
#include "rf_names.h"
#include "lsensors.h"
#include "rf_minrssi.h"
#include "ph_live.h"
#include "series.h"
#include "i2c_extra.h"
#include "vsensor.h"
#include "vs_run.h"
#include "vs_store.h"
#include "reset_history.h"
#include "settings_reset.h"
#include "net_json.h"   // net_sensor.h + the TTN helpers
#include "history.h"
#include "sensors.h"
#include "net_check.h"
#include <esp_heap_caps.h>
#include "settings_backup.h"
#include "alarms.h"
#include "custom_upload.h"
#include "influx_queue.h"
#include "oled_screens.h"
#include <memory>
#include "davis_diag.h"
#include "derived_now.h"
#include "api_info.h"
#include "gnss.h"
#include "gnss_logic.h"
#include "portal_pages.h"   // /decoder, /calibrate*: the portal's pages and handlers

#include <Arduino.h>
#include <esp_random.h>
#include <new>
#include "http_server.h"   // esp_http_server with the WebServer API
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include "loxone.h"
#include "wifi_ap.h"
#include "https_cert.h"
#include "qr_code.h"
#include "history_backup.h"
#include "history_backup_esp.h"
#include <esp_mac.h>
#include <esp_task_wdt.h>

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

std::atomic<bool> gDisplayWakeRequest{false};   // web_api.h

namespace {

HttpServer server(80);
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
// server with the Wi-Fi state; webApiStop() (main.cpp, called from the main
// loop task right before opening the WiFiManager config portal) can run
// concurrently with it. The request handlers run on the server's own task
// (http_server.cpp) and never take this mutex: server.stop() waits for a
// running handler, so a handler waiting here would deadlock it.
SemaphoreHandle_t serverMutex = xSemaphoreCreateMutex();
TaskHandle_t      webApiTaskHandle = nullptr;
// Set by webApiStop() under serverMutex. webApiTask checks it before every
// begin(): between webApiStop() releasing the mutex and suspending the task,
// a task already waiting on the mutex would otherwise restart the server.
bool              apiStopped = false;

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
    HtmlOut& operator+=(const char* s)   { if (s && !discard_) out_.write((const uint8_t*)s, strlen(s)); return *this; }
    HtmlOut& operator+=(const String& s) { if (!discard_) out_.write((const uint8_t*)s.c_str(), s.length()); return *this; }
    HtmlOut& operator+=(const __FlashStringHelper* s) { return *this += reinterpret_cast<const char*>(s); }
    HtmlOut& operator+=(char c)          { if (!discard_) out_.write((uint8_t)c); return *this; }
    HtmlOut& operator+=(int v)           { return num("%d", v); }
    HtmlOut& operator+=(unsigned v)      { return num("%u", v); }
    HtmlOut& operator+=(long v)          { return num("%ld", v); }
    HtmlOut& operator+=(unsigned long v) { return num("%lu", v); }
    void finish() { if (!discard_) out_.flush(); }

private:
    template <class V> HtmlOut& num(const char* fmt, V v)
    {
        char b[16];
        int n = snprintf(b, sizeof(b), fmt, v);
        if (!discard_) out_.write((const uint8_t*)b, n > 0 ? (size_t)n : 0);
        return *this;
    }
    ChunkedPrint out_;
    bool         discard_;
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
    serializeJson(doc, out);
}

void handleApiEvents()
{
    if (server.sseAccept()) return;
    server.sendHeader("Retry-After", "10");
    sendPublicApiHeaders();
    server.send(503, "text/plain; charset=utf-8", "too many event subscribers");
}

// webApiTask: queues a push when something changed (or a keep-alive ping)
void ssePoll()
{
    static uint32_t seenRf = 0, seenCycle = 0, lastMs = 0;
    if (server.sseClients() <= 0) { seenRf = gRfStoreCount; seenCycle = gSrcCycleCount; return; }
    const uint32_t now = millis();
    if (now - lastMs < SSE_MIN_MS) return;
    const bool changed = gRfStoreCount != seenRf || gSrcCycleCount != seenCycle;
    if (!changed && now - lastMs < SSE_PING_MS) return;
    if (server.ssePublish(changed ? sseBuildData : nullptr)) {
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
    sendJsonDoc(doc, "telemetry");
}

// Records (records.h): extremes of today ... all time. No secrets, no auth.
void handleApiRecords()
{
    static JsonDocument doc(psramJsonAllocator());   // static: see handleApiData()
    static Records r;          // ~430 bytes, not on the web task's stack
    recordsSnapshot(r);
    struct tm lt;
    const bool clock = localTimeNow(lt);
    if (clock) recordsRoll(r, lt);   // no cycle since midnight yet: "today" empty, yesterday shifted
    recordsJson(doc, r, gCfg, clock);
    sendJsonDoc(doc, "records");
}

// Heavy pages while an HTTPS request runs with little free memory: "busy, try
// again" instead of risking both (tls_gate.h). Never blocks.
bool webBusyRefused()
{
    if (!webShouldRefuse(tlsRunning(), internalFree())) return false;
    server.sendHeader("Retry-After", "5");
    server.send(503, "text/plain; charset=utf-8", T(T_c_busy_retry));
    return true;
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
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    if (!captiveRedirect(server.header("Host").c_str(), server.uri().c_str(), host)) return false;
    server.sendHeader("Location", String("http://") + AP_IP_TEXT + "/");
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
    server.sendHeader("Cache-Control", "no-store");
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
// include/help_page.h. Same route pair as the WiFiManager portal's /help.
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
[hidden]{display:none!important;}
label{display:grid;grid-template-columns:minmax(150px,38%) 1fr;gap:0.6rem;align-items:center;padding:0.35rem 0;border-top:1px solid var(--border);}
section>label:first-of-type,section>h4+label{border-top:0;}
label small{display:block;}
input,select,textarea{font:inherit;background:var(--bg);color:var(--text);border:1px solid var(--border);border-radius:6px;padding:0.35rem 0.5rem;width:100%;}
input[type=checkbox]{width:1.1rem;height:1.1rem;justify-self:start;accent-color:var(--accent);}
textarea{font-family:ui-monospace,Consolas,monospace;font-size:0.75rem;}
.clear{display:inline-flex;gap:0.3rem;align-items:center;margin-top:0.25rem;font-size:0.8rem;color:var(--dim);border:0;padding:0;}
.ro{font-family:inherit;}
button,a.btn{font:inherit;background:var(--accent);color:#fff;border:0;border-radius:6px;padding:0.4rem 1rem;cursor:pointer;display:inline-block;text-decoration:none;width:auto;line-height:1.3;}
a.btn:hover,button:hover{filter:brightness(1.08);}
#ssave{padding:0.55rem 1.6rem;}
.ro button,.ro a.btn{padding:0.25rem 0.8rem;margin:0.1rem 0.3rem 0.1rem 0;}
label.chk{display:flex;gap:0.6rem;align-items:flex-start;border-top:0;}label.chk input{margin-top:0.2rem;flex:none;}
section details{margin:0.45rem 0;}section summary{cursor:pointer;font-weight:600;}
div.note{margin:0.6rem 0;}
details.more{margin:0.15rem 0 0;}details.more>summary{display:list-item;font-weight:400;font-size:inherit;color:var(--accent);}
details.more[open]>summary{margin-bottom:0.2rem;}
.slot,details.card{border:1px solid var(--border);border-radius:8px;padding:0.3rem 0.8rem 0.5rem;margin:0.7rem 0;background:var(--bg);}
details.card{padding:0.4rem 0.8rem;}details.card[open]{padding-bottom:0.5rem;}
.slot>h4{margin:0.3rem 0 0.4rem;}.slot>h4+label,.slot>label:first-child,details.card>summary+label{border-top:0;}
.js .fr{display:none;}
.addbtn{display:none;margin:0.2rem 0 0.4rem;}.js .addbtn{display:inline-block;}.js .addbtn.nomore{display:none!important;}
.tabs{display:flex;flex-wrap:wrap;gap:0.4rem;margin:0 0 0.9rem;}
.tabs a{color:var(--dim);text-decoration:none;border:1px solid var(--border);border-radius:6px;padding:0.35rem 0.8rem;background:var(--panel);}
.tabs a.on{color:var(--accent);border-color:var(--accent);}
.js .tab{display:none;}.js .tab.on{display:block;}
.advtgl{position:absolute;opacity:0;width:1px;height:1px;}
.advlbl{border:0;grid-template-columns:1fr;cursor:pointer;}.advlbl span::before{content:'\2610  ';}
.advtgl:checked+.advlbl span::before{content:'\2611  ';color:var(--accent);}
.advtgl:not(:checked)~form .adv{display:none;}
.rft td,.rft th{font-size:0.85rem;padding:0.3rem 0.25rem;text-align:left;border-top:1px solid var(--border);}
.rft td:first-child{width:auto;color:var(--text);}.rft th{color:var(--dim);font-weight:normal;}
.rft select{width:auto;padding:0.15rem 0.3rem;}.sb{padding:0.15rem 0.5rem;font-size:0.8rem;margin:0 0.1rem;}
form.inl{display:inline;}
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
            "document.addEventListener('DOMContentLoaded',function(){var d=document,els=d.querySelectorAll('[data-dep]');if(!els.length)return;"
            "function val(n){var f=d.querySelector('[name=\"'+n+'\"]');if(!f)return null;return f.type=='checkbox'?(f.checked?'1':'0'):f.value;}"
            "function ok(c){var m=c.match(/^(\\w+)(!?=)(.*)$/);if(!m)return true;var v=val(m[1]);if(v===null)return true;"
            "var h=m[3].split('|').indexOf(v)>=0;return m[2]=='='?h:!h;}"
            "function upd(){els.forEach(function(e){e.hidden=!e.getAttribute('data-dep').split(',').some(function(a){return a.split('&').every(ok);});});}"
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
    html += "<select id='lng' class='lng' aria-label='Language' onchange=\"var v=this.value;try{if(v)localStorage.setItem('wnLang',v);"
            "else localStorage.removeItem('wnLang');}catch(e){}document.cookie='wnLang='+v+';path=/;max-age='+(v?31536000:0)+';SameSite=Lax';"
            "location.reload();\"><option value=''>";
    html += T(T_c_lang_device);
    html += "</option>";
    static const char* const names[LANG_COUNT] = { "English", "Deutsch", "Fran&ccedil;ais", "Espa&ntilde;ol", "Portugu&ecirc;s" };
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

// "<br><small>last OK … · last error …: code “text” · n failures in a row</small>" (out_status.h)
String outStatusLine(const OutStatus& s)
{
    if (!s.hasOk && !s.hasErr) return String();
    String d = "<br><small>";
    if (s.hasOk) d += TF(T_st_out_last_ok, agoText(s.okMs));
    if (s.hasErr) {
        if (s.hasOk) d += " &middot; ";
        d += TF(T_st_out_last_err, agoText(s.errMs)) + ": ";
        if (s.code) d += String(s.code) + " ";
        d += "&ldquo;"; appendEscaped(d, s.err); d += "&rdquo;";
    }
    if (s.fails) d += " &middot; " + TF(T_st_out_fails_row, String(s.fails));
    return d + "</small>";
}

void addWeatherNetworkRows(HtmlOut& html)
{
    const OutStatus* os = outSnapshotForWebTask();   // send status per output (out_status.h)
    int wxIdx = 0;
    WxTargetStatus st[WX_TARGET_COUNT];
    wxUploadStatus(st);
    for (const WxTargetStatus& s : st) {
        String d;
        const char* cls;
        if (!s.enabled) {
            cls = "off";
            d   = String("<span class='dim'>") + T(T_st_not_configured) + "</span>";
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
            if (s.lastHttpCode > 0) d += "HTTP " + String(s.lastHttpCode) + ", ";
            d += "&ldquo;"; appendEscaped(d, s.lastReply); d += "&rdquo;";
            d += " &middot; " + TF(T_st_wx_last_success, s.lastOkMs ? agoText(s.lastOkMs) : String(T(T_c_never)));
        }
        if (s.enabled && s.lastAttemptMs) {
            d += "<br><small>" + TF(T_st_wx_counts, String(s.okCount), String(s.failCount), String(s.intervalSec));
            const OutStatus& o = os[OUT_WX_FIRST + wxIdx];
            if (o.fails) d += " &middot; " + TF(T_st_out_fails_row, String(o.fails));
            if (o.hasErr && o.hasOk && s.lastOkMs == s.lastAttemptMs)   // OK now, but an error before
                d += " &middot; " + TF(T_st_out_last_err, agoText(o.errMs));
            d += "</small>";
        }
        wxIdx++;
        addStateRow(html, cls, s.name, d);
    }
}

// Status page box "Davis": receiver state and the last value per message type.
// Per-sensor buttons Mine / not Mine and Hide (POST /api/rf/sensor, Digest
// like the settings). Status page: one small form per sensor, back to the
// status page (rfQuickActions). Setup wizard step 2: its rows are inside the
// wizard's own form, and a form inside a form is dropped by the HTML parser
// (the first row's buttons would post the wizard form) - so there the
// buttons point with form='qa<ID>' to a form rendered after the wizard's
// (rfQuickActionButtons + rfQuickActionForm, back = "setup": to step 2).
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
                 TF(gCfg.davisTable ? T_st_dv_table_classic : T_st_dv_table_measured, String(gCfg.davisRxBw / 10.0f, 1)) + ")</span>");
    addRow(html, T(T_st_period), d.periodMs > 0.0f ? String(d.periodMs, 2) + " ms" : String(T(T_st_unknown_until_the_id_is)));
    addRow(html, T(T_st_frequency_offset), TF(T_st_dv_offset, String(d.offsetHz / 1000.0f, 1), String(d.learnedOffsetHz / 1000.0f, 1)) +
                 (gCfg.davisScanKhz ? " <span class='dim'>(" + TF(T_st_dv_scan, String(gCfg.davisScanKhz)) + ")</span>" : String()) +
                 (gCfg.davisAfc ? T(T_st_afc_on) : String()));
    if (d.hasRainRate) addRow(html, T(T_st_rain_rate_iss), String(rainRateForOutput(d.rainRateMmH, gCfg), 2) + " " + rainRateUnitLabel(gCfg));
    if (d.hasGust)     addRow(html, T(T_st_10_min_gust_iss), String(windSpeedForOutput(d.gust10MinMs, gCfg), 1) + " " + windSpeedUnitLabel(gCfg));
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

String boardProbeLabel(int s);   // board sensors, below
AirMask boardAirMask();
String boardChipValues(AirChip c, AirMask mask);

// Status page: the board sensors box (TODO 37) - one row per I2C chip with its
// own readings (also when it is not the selected source), per DS18B20 probe
// slot, and the further I2C values. Nothing detected: no box.
void addBoardSensorsBox(HtmlOut& html, JsonDocument& doc)
{
    const AirMask mask = boardAirMask();
    bool probes = false;
    for (int s = 0; s < BS_PROBES; s++) probes |= gCfg.probeRom[s] != 0;
    if (!mask && !probes && !bus1Count) return;
    html += "<section id='boardsensors'><h4>"; html += T(T_set_bs_title); html += "</h4><table>";
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        uint8_t addr;
        if (!sensorsAirChip((AirChip)i, addr)) continue;
        char tech[24]; snprintf(tech, sizeof(tech), "%s 0x%02X", airChipName((AirChip)i), addr);
        String label;
        if (gCfg.chipName[i][0]) { appendEscaped(label, gCfg.chipName[i]); label += " <span class='dim'>("; label += tech; label += ")</span>"; }
        else label = tech;
        String v = boardChipValues((AirChip)i, mask);
        char id[BS_ID_MAX + 1]; bsChipId(gCfg.chipId[i], airChipName((AirChip)i), id, sizeof(id));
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
        else v = String("<span class='dim'>") + T(T_set_bs_absent) + "</span>";
        char id[BS_ID_MAX + 1]; bsProbeId(gCfg.probeId[s], s, id, sizeof(id));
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
    netLock();
    for (int i = 0; i < NET_SLOTS && !on; i++) on = netOn(gCfg.net[i]);
    netUnlock();
    return on;
}

void handleStatusPage()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
    JsonDocument doc(psramJsonAllocator());
    buildJsonPayload(doc);

    HtmlOut html(server, 200);
    pageStart(html, T(T_c_status), "/status", 30);
    html += "<p class='sub'>"; html += TF(T_st_sub, FIRMWARE_VERSION); html += "</p>";
    if (gCfg.updateCheckEn) {   // a newer firmware (update check): on top, with its notes and the way to install it
        char up[24]; wxUpdateAvailable(up, sizeof(up));
        if (up[0]) {
            char notes[GH_NOTES_LEN]; wxUpdateNotes(notes, sizeof(notes));
            String u; appendEscaped(u, up);
            html += "<div class='banner okb'><b>"; html += TF(T_st_fw_banner, u); html += "</b>";
            if (notes[0]) { html += " &middot; <a href='"; html += notes; html += "' target='_blank' rel='noopener'>"; html += T(T_upd_notes); html += "</a>"; }
            html += " &middot; <a href='/api/settings#system'>"; html += T(T_upd_goto); html += "</a></div>";
        }
    }

    html += "<section><h4>"; html += T(T_st_measurements); html += "</h4><table>";
    bool srcSet = rfTableOn();
    for (int g = 0; g < SG_COUNT; g++) srcSet |= gCfg.srcSel[g] != SRC_AUTO;
    srcSet |= gCfg.humSel != SRC_SAME;
    if (srcSet) {   // which sensor feeds each value (settings "Value sources")
        const TextId names[SG_COUNT] = { T_st_src_temp, T_st_src_wind, T_st_src_rain, T_st_src_uv, T_st_src_light, T_st_src_pressure };
        String v;
        for (int g = 0; g < SG_COUNT; g++) {
            char d[24]; srcDescribe((SrcGroup)g, d, sizeof(d));
            if (g) v += " &middot; ";
            const int probe = g == SG_AIR ? srcSelProbe(gCfg.srcSel[SG_AIR]) : -1;
            v += String(T(names[g])) + ": " + (probe >= 0 ? boardProbeLabel(probe) : srcSensorText(d));
            if (g == SG_AIR) { srcDescribeHum(d, sizeof(d)); v += String(" &middot; ") + T(T_st_src_hum) + ": " + srcSensorText(d); }
        }
        if (gSrc.rfBatteryLow) v += String(" &middot; <b>") + T(T_st_wireless_battery_low) + "</b>";
        addRow(html, T(T_st_sources), "<span class='dim'>" + v + "</span>");
    }
    if (srcActive(SG_WIND)) {
        addRow(html, T(T_st_wind_direction),     String(doc["windDirDeg"].as<int>()) + "&deg;" +
                                           (doc["windDirText"].is<const char*>() ? " (" + trCompass(doc["windDirText"].as<const char*>()) + ")" : String()));
        addRow(html, T(T_st_wind_speed),         String(doc["windSpeed"].as<float>(), 1) + " " + doc["windUnit"].as<const char*>());
        addRow(html, T(T_st_wind_gust),          String(doc["windGust"].as<float>(),  1) + " " + doc["windUnit"].as<const char*>());
    }
    if (srcActive(SG_RAIN)) {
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
    if (gSrc.tempValid)
        addRow(html, T(T_st_temperature),        String(doc["temp"].as<float>(), 1) + "&deg;" + doc["tempUnit"].as<const char*>());
    if (gSrc.tempValid && gSrc.humValid)
        addRow(html, T(T_st_humidity),           String(doc["humidityPct"].as<float>(), 1) + " %");
    if (gSrc.pressValid) {
        addRow(html, T(T_st_pressure_absolute),String(doc["pressureAbs"].as<float>(), 1) + " " + doc["pressureUnit"].as<const char*>());
        addRow(html, TF(T_st_pressure_qnh, srcPressSeaName()), String(doc["pressureQnh"].as<float>(), 1) + " " + doc["pressureUnit"].as<const char*>());
        if (doc["pressureTrend3h"].is<float>()) {
            float d3 = doc["pressureTrend3h"].as<float>();
            addRow(html, T(T_st_pressure_tendency_3_h), String(d3 >= 0 ? "+" : "") + String(d3, gCfg.unitSystem == 1 ? 2 : 1) + " " +
                   doc["pressureUnit"].as<const char*>() + " &middot; " + trDerived(doc["pressureTendency"].as<const char*>()) +
                   " &middot; " + TF(T_st_trend, String("<b>") + trDerived(doc["weatherTrend"].as<const char*>()) + "</b>"));
        } else {
            addRow(html, T(T_st_pressure_tendency_3_h), T(T_st_available_3_h_after_start));
        }
    }
    if (doc["dewPoint"].is<float>())
        addRow(html, T(T_st_dew_point),          String(doc["dewPoint"].as<float>(), 1) + "&deg;" + doc["tempUnit"].as<const char*>());
    if (doc["vpd"].is<float>())
        addRow(html, T(T_st_vapour_pressure_deficit), String(doc["vpd"].as<float>(), 2) + " kPa");
    if (doc["feelsLike"].is<float>()) {
        DerivedNow dn;
        derivedNow(dn, windSpeedMs, windDirection);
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
    if (gSrc.uvRadio) addRow(html, T(T_st_uv_index), String(gSrc.uvIndexRadio, 1));
    if (gSrc.lightValid) addRow(html, T(T_st_illuminance), String((long)lroundf(gSrc.lightLux)) + " lx");
    if (ioFull() && gSrc.uvBoard) {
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
        d += " &middot; " + WiFi.localIP().toString() + " &middot; " + String(host) + ".local &middot; " +
             String(WiFi.RSSI()) + " dBm";
        addStateRow(html, "ok", "WiFi", d);
    } else {
        addStateRow(html, "bad", "WiFi", T(T_st_disconnected));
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
        if (os[OUT_HA].hasOk || os[OUT_HA].hasErr)
            addStateRow(html, os[OUT_HA].fails ? "bad" : "ok", T(T_st_ha_discovery), outStatusLine(os[OUT_HA]).substring(4));
    }

    addLoxoneRow(html);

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
                addRow(html, T(T_st_uplink_interval), TF(T_st_uplink_stretched, String(ld.intervalMs / 1000), String(gCfg.uplinkIntervalSec)));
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
    // computed sensors (computed.h) in a third one
    bool radioSeen = false, netSeen = false, compSeen = false;
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        if (!gRfSensors[i].used) continue;
        const int p = gRfSensors[i].proto;
        (p == RF_PROTO_COMPUTED ? compSeen : rfIsNetProto(p) ? netSeen : radioSeen) = true;
    }
    const bool compBox = rfTableOn() && (compSeen || compOn());
    const bool netBox = rfTableOn() && (netSeen || netAnyOn());
    const bool radioBox = rfTableOn() && (gCfg.rfEn || radioSeen);
    auto sensorRow = [&](int i) {
        const RfSensorReading& r = gRfSensors[i];
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)r.id);
        unsigned long ago = (millis() - r.lastMs) / 1000;
        bool gone = (r.staleMask & RF_VAL_ANY) && ago < rfFreshMs(r) / 1000;   // millis() wrapped
        const String agoV = gone ? "&gt;" + agoSeconds(rfFreshMs(r) / 1000) : agoSeconds(ago);
        String v = rfNoRadio(r.proto) && r.proto != RF_PROTO_TTN ? agoV : TF(T_st_age_rssi, agoV, String(r.rssi, 0));   // a network sensor has no signal, except TTN's (its last uplink at the best gateway)
        if (!r.batteryOk) v += String(" &middot; <b>") + T(T_st_battery_low) + "</b>";
        if (r.batteryMv) v += " &middot; " + String(r.batteryMv / 1000.0f, 2) + " V";
        if (rfStateOf(r.id) == RF_STATE_MINE) {   // reception watchdog (reception_window.h), ★ radio sensors
            const ReceptionVerdict rx = rfReceptionOf(r);
            if (rx.known) v += " &middot; " + TF(T_st_reception, String(rx.percent));
            if (rx.poor)  v += String(" &middot; <b class='warnt'>&#9888; ") + T(T_st_reception_poor) + "</b>";
            if (rx.idCollision)   // two transmitters on this radio ID (reception_window.h)
                v += String(" &middot; <b class='warnt'>&#9888; ") + T(T_st_id_collision) + "</b> " + T(T_st_id_collision_fix);
        }
        auto stale = [i](const char* key) { return srcRfValueFresh(i, key) ? String() : String(T(T_st_stale)); };
        if (r.hasTemp)     v += " &middot; " + String(temperatureForOutput(r.tempC, gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg) + stale("temp");
        if (r.hasHumidity) v += " &middot; " + String(r.humidity) + " %" + stale("humidity");
        if (r.hasWind)     v += " &middot; " + TF(T_st_wind_gust_v, String(windSpeedForOutput(r.windAvgMs, gCfg), 1),
                                String(windSpeedForOutput(r.windGustMs, gCfg), 1)) + " " + windSpeedUnitLabel(gCfg) +
                                " &middot; " + trCompass(windDirText((int)lroundf(r.windDirDeg))) + " " +
                                String((int)lroundf(r.windDirDeg)) + "&deg;" + stale("wind");
        RfStat rstCopy;   // a rolled copy (rf_stats.h)
        uint32_t st_t = 0;
        RfStat* rst = (r.hasRain || r.hasLightning) && rfStatSnapshot(r.id, rstCopy, st_t) ? &rstCopy : nullptr;
        if (r.hasRain) {
            const int dec = gCfg.unitSystem == 1 ? 2 : 1;
            const String ru = String(" ") + rainUnitLabel(gCfg);
            if (rst && rst->ymd) v += " &middot; " + TF(T_st_rf_rain_today, String(rainForOutput(rst->rainTodayMm, gCfg), dec) + ru);
            if (rst) v += " &middot; " + TF(T_st_rain_1h, String(rainForOutput(rfStatRain1h(*rst, st_t), gCfg), dec) + ru);
            v += " &middot; <span class='dim'>" + TF(T_st_rain_total, String(rainForOutput(rfRainTotalOut(r), gCfg), 1) + ru) + "</span>" + stale("rain");
        }
        if (r.hasUv)       v += " &middot; UV " + String(r.uvIndex, 1) + stale("uv");
        if (r.hasLight)    v += " &middot; " + String((long)lroundf(r.lightLux)) + " lx" + stale("light");
        if (r.hasMoisture) v += " &middot; " + TF(T_st_soil_moisture, String(r.moisturePct));
        if (r.hasSolar)    v += " &middot; " + TF(T_st_solar, String((long)lroundf(r.solarWm2)));
        if (r.hasSupercap) v += " &middot; " + TF(T_st_supercap, String(r.supercapV, 1));
        if (r.hasLightning) {   // strikes from the counter's increments (rf_stats.h); the counter itself only as diagnostic
            if (rst && rst->ymd) v += " &middot; " + TF(T_st_strikes_today, String(rst->strikesToday));
            if (rst) v += " &middot; " + TF(T_st_strikes_1h, String(rfStatStrikes1h(*rst, st_t)));
            if (rst && rst->lastStrike) {
                time_t tt = (time_t)rst->lastStrike;
                struct tm lt; localTimeOf(tt, lt);
                char hm[8]; strftime(hm, sizeof(hm), "%H:%M", &lt);
                v += " &middot; " + TF(T_st_last_strike, hm);
            }
            if (r.lightningKm) v += " &middot; " + TF(T_st_storm_km, String(r.lightningKm));
            v += " &middot; <span class='dim'>" + TF(T_st_lightning_count, String(r.lightningCount)) + "</span>";
        }
        if (r.hasPressure) v += " &middot; " + String(pressureForOutput(r.pressureHpa, gCfg), gCfg.unitSystem == 1 ? 2 : 1) +
                                " " + pressureUnitLabel(gCfg);
        if (r.hasPm25)     v += " &middot; PM2.5 " + String(r.pm25, 1) + " &micro;g/m&sup3;";
        if (r.hasPm10)     v += String(" &middot; PM10 ") + (r.pm10Estimated ? String(T(T_st_est)) + " " : String()) + String(r.pm10, 1) + " &micro;g/m&sup3;";
        if (r.hasPm1)      v += " &middot; PM1 " + String(r.pm1, 1) + " &micro;g/m&sup3;";
        if (r.hasPm4)      v += " &middot; PM4 " + String(r.pm4, 1) + " &micro;g/m&sup3;";
        if (r.hasCo2)      v += " &middot; CO&#8322; " + String(r.co2Ppm) + " ppm";
        if (r.extPower)    v += String(" &middot; ") + T(T_st_usb_powered);
        if (r.hasLeak)     v += String(" &middot; ") + (r.leak ? String("<b>") + T(T_st_leak) + "</b>" : String(T(T_st_dry))) + " (" +
                                TF(r.leakHighSensitivity ? T_st_leak_raw_high : T_st_leak_raw_low, String(r.leakRaw)) + ")";
        if (r.hasLeafWetness)  v += " &middot; " + TF(T_st_leaf_wetness, String(r.leafWetnessPct));
        if (r.hasConductivity) v += " &middot; EC " + String((long)lroundf(r.conductivityUsCm)) + " &micro;S/cm";
        if (r.hasDistance)     v += " &middot; " + TF(T_st_distance, String(r.distanceMm));
        if (r.hasHeatCount)    v += " &middot; <span class='dim'>" + TF(T_st_heat_count, String(r.heatCount), String(r.heatRaw)) + "</span>";
        String kind = r.proto == RF_PROTO_BRESSER ? TF(T_st_type_n, String(r.type)) : r.proto == RF_PROTO_COMPUTED ? String(T(T_cs_kind)) : String(rfProtoName(r.proto));
        if (r.model)   kind += String(" ") + r.model;
        if (r.channel) kind += " ch " + String(r.channel);
        const RfLabel lb = rfLabelOf(r.id);   // ★: the name, else the custom ID; received only: its name if set
        const int star = rfStateOf(r.id) == RF_STATE_MINE ? lsFindByRadioId(gLogicalSensors, r.id) : -1;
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
            size_t listed = lsRadioIds(gLogicalSensors).size();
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
        if (!gCfg.rfEn) {
        } else if (gCfg.rfProto == RF_PROTO_DAVIS)
            addRow(html, T(T_st_sensor_type), rfSensorTypeText(gCfg.rfProto));
        else if (gCfg.rfProto == RF_PROTO_AUTO) {
            addStateRow(html, "warn", T(T_st_sensor_type), T(gLogicalSensors.count() ? T_st_auto_searching_mine : T_st_auto_searching));
            addAutoSearchRows(html);   // candidates so far (rf_autosearch.h)
        } else if (rfSensorsDetectedProto())
            addStateRow(html, rfAutoLockedWeak() ? "warn" : "ok", T(T_st_sensor_type),
                        TF(T_st_detected_type, rfSensorTypeText(rfSensorsDetectedProto())) +
                        " <span class='dim'>(" + T(T_st_auto_saved) + ")</span>" +
                        (rfAutoLockedWeak() ? String(" &middot; <b>") + T(T_st_auto_weak) + "</b>" : String()));
        else
            addRow(html, T(T_st_sensor_type), rfSensorTypeText(gCfg.rfProto));
        for (int i = 0; i < RF_MAX_SENSORS; i++)
            if (gRfSensors[i].used && !rfNoRadio(gRfSensors[i].proto)) sensorRow(i);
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
        for (int i = 0; i < RF_MAX_SENSORS; i++)
            if (gRfSensors[i].used && rfIsNetProto(gRfSensors[i].proto)) sensorRow(i);
        addNetStatusRows(html);
        if (!radioBox) haRow();
        html += "</table></section>";
    }
    if (compBox) {   // computed sensors (computed.h)
        html += "<section id='compsensors'><h4>"; html += T(T_cs_title); html += "</h4><table>";
        for (int i = 0; i < RF_MAX_SENSORS; i++)
            if (gRfSensors[i].used && gRfSensors[i].proto == RF_PROTO_COMPUTED) sensorRow(i);
        if (!compSeen) addRow(html, T(T_st_sensors), T(T_cs_no_value));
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
    addRow(html, T(T_st_uptime),             String((float)millis() / 3600000.0f, 2) + " h");
    if (gCfg.updateCheckEn) {
        char st[64]; wxUpdateStatus(st, sizeof(st));
        char up[24]; wxUpdateAvailable(up, sizeof(up));
        String v;
        if (up[0]) {
            String u; appendEscaped(u, up);
            v = "<b>" + TF(T_st_available, u) + "</b> &middot; <a href='/api/settings#system'>" + T(T_ota_title) + "</a>";
        }
        else       appendEscaped(v, st);
        addRow(html, T(T_st_firmware_update), v);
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
// the WiFi portal. Digest rather than Basic: the settings page can change
// LoRaWAN keys and MQTT credentials, and Basic would put the password on
// the (unencrypted) network in plain text with every request. No password
// set at all -> access is refused outright rather than prompting for one
// that can never match.
bool requireAuth()
{
    if (gCfg.webAdminPass[0] == '\0') {
        server.send(403, "text/plain; charset=utf-8", T(T_st_forbidden_no_admin_password_configure));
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
bool requireWizardAuth()
{
    if (wizardOpenAccess(gCfg)) return true;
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


void handleLogPage()
{
    selectLanguage();
    if (!requireAuth()) return;
    HtmlOut html(server, 200);
    pageStart(html, T(T_log_title), "/api/log");
    html += FPSTR(LOG_PAGE_STYLE);
    addRfTraceControls(html);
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

// Settings -> System, buttons "reset records" / "delete chart history" /
// "reset rain / sunshine statistics" / "reset AUX pulse total": what =
// records (today .. this year), recordsall (also all-time), history, rain,
// sunshine or aux.
// Done in the loop (records / history store), back to the System tab.
void handleSettingsReset()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;   // CSRF: like every state-changing POST
    const String w = server.arg("what");
    if (w == "records" || w == "recordsall") recordsResetRequest(w == "recordsall");
    else if (w == "history") historyClearRequest();
    else if (w == "rain") rainStatsReset();
    else if (w == "sunshine") sunshineStatsReset();
    else if (w == "aux") cmdResetAuxPulses();
    else { server.send(400, "text/plain", "what: records, recordsall, history, rain, sunshine or aux"); return; }
    server.sendHeader("Location", "/api/settings#system");
    server.send(303, "text/plain", "");
}

// Deliberate crash to test the crash report (reset_history.h): admin, same
// origin, and the typed word CRASH - never reachable by a stray click.
void handleCrashTest()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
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
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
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
    selectLanguage();
    if (!requireAuth()) return;
    size_t addr, size;
    if (!resetHistoryCoreDump(addr, size)) { server.send(404, "text/plain; charset=utf-8", T(T_set_crash_none)); return; }
    constexpr size_t CHUNK = 4096;
    std::unique_ptr<uint8_t, void (*)(void*)> buf((uint8_t*)bigAlloc(CHUNK), free);
    if (!buf) { server.send(503, "text/plain", "low memory, try again"); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    server.sendHeader("Cache-Control", "no-store");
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
    selectLanguage();
    HttpsStatus hs;
    httpsStatus(hs);
    HttpsPem pem;
    if (hs.source != HTTPS_SOURCE_GENERATED || !httpsPemLoad(pem, HTTPS_PAIR_GENERATED) || !pem.certLen) {
        server.send(404, "text/plain; charset=utf-8", TF(T_c_not_found, server.uri()));
        return;
    }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    server.sendHeader("Cache-Control", "no-store");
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
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
    if (!gCfg.httpsEn) { server.send(409, "text/plain; charset=utf-8", T(T_set_https_regenerate_off)); return; }
    dbgSerial.println("Web: new HTTPS certificate requested.");
    httpsRegenerateAtMs = (millis() + 1000) | 1;
    HtmlOut html(server, 200);
    pageStart(html, T(T_c_settings), "/api/settings");
    html += "<div class='banner okb'>"; html += T(T_set_https_regenerate_started);
    html += " <a href='/api/settings#system'>"; html += T(T_c_settings); html += "</a></div>"
            "<script>setTimeout(function(){location.href='/api/settings#system';},8000);</script></body></html>";
    html.finish();
}

// The settings' wireless sensor table alone (live refresh, see handleSettingsGet()).
void handleRfSensorTable()
{
    selectLanguage();
    if (!requireAuth()) return;
    HtmlOut html(server, 200);
    addRfSensorTable(html);
    html.finish();
}

void handleLogRaw()
{
    selectLanguage();
    if (!requireAuth()) return;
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
    selectLanguage();
    if (!requireAuth()) return;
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
        if (c.format == NET_FMT_PLAIN) a += "&hellip;";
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
        netLock();
        *c = gCfg.net[i];
        netUnlock();
        if (!netOn(*c)) continue;
        const NetSlotStatus st = gNetStatus[i];
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)netSensorId(i));
        const bool ttn = c->format == NET_FMT_TTN;
        String v = String(c->type == NET_MQTT ? "MQTT " : ttn ? "TTN " : "REST ") + netAddrText(*c) + " &middot; ";
        v += st.received ? TF(T_st_net_received, String((unsigned long)st.received), agoText(st.lastOkMs)) : String(T(T_st_net_never));
        if (st.lastErr != NET_ERR_NONE && st.lastErr < sizeof(errText) / sizeof(errText[0])) {
            v += " &middot; <b class='warnt'>";
            v += st.lastErr == NET_ERR_HTTP ? TF(T_st_net_err_http, String(st.lastHttp)) : String(T(errText[st.lastErr]));
            v += "</b>";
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
        addRow(html, TF(T_set_net_slot, String(i + 1)) + " &middot; ID " + id, v);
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
    String r = rfDavisMode(gCfg.rfEn, gCfg.rfProto) ? String("Davis exclusive mode")
             : rfSensorsReceiving() ? String("receiving, now listening to ") + rfSensorsListening()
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
    selectLanguage();
    if (!requireAuth()) return;
    if (server.hasArg("status")) { sendRfTraceStatusJson(true, nullptr); return; }
    sendRfTraceFile(true);
}

void handleRfTracePost()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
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
        server.sendHeader("Location", "/api/log#rftrace");
        server.send(303, "text/plain", "see /api/log");
        return;
    }
    rfTraceMessage[0] = '\0';
    sendRfTraceStatusJson(ok, err);
}

// POST /api/rf/sensor: id=<hex>, action=mine|received|hide|up|down (status
// page buttons, scripts). Saved at once.
void handleRfSensorPost()
{
    selectLanguage();
    if (!requireWizardAuth() || !requireSameOrigin()) return;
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
    if (ok) saveConfig(gCfg);
    if (server.hasArg("redirect")) {
        server.sendHeader("Location", server.arg("back") == "setup" ? "/setup?step=2" : "/status");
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
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
    gDisplayWakeRequest = true;
    server.send(200, "text/plain", "ok");
}

void handleLogClear()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
    dbgSerial.clear();
    server.send(200, "text/plain", "cleared");
}

// /api/history?range=24h|7d|30d|1y[&end=<unix s>][&res=5m|1h|1d] - history.cpp
// keeps three tiers (5 min / 1 h / days) and picks one, downsampled to at
// most HISTORY_MAX_POINTS points (history.h).
//
// The document lives in the PSRAM (psram_json.h): a 1-year range with 32
// custom series is ~21,000 values (~170 KB of ArduinoJson slots).
void handleApiHistory()
{
    HistoryQuery q;
    const String range = server.arg("range"), end = server.arg("end"), res = server.arg("res");
    if (!historyParseQuery(range.c_str(), end.c_str(), res.c_str(), q)) {
        sendPublicApiHeaders();
        server.send(400, "text/plain", "end: unix seconds; res: 5m, 1h or 1d");
        return;
    }
    // static: see handleApiData()'s comment above — buildHistoryJson()
    // clears the content (not the buffer) at its own top (see buildHistoryJson()).
    static JsonDocument doc(psramJsonAllocator());
    buildHistoryJson(doc, q);
    // Streamed straight to the client via ChunkedPrint instead of holding the
    // whole serialized text in RAM at once, in a single serialize pass (see
    // ChunkedPrint's comment above).
    sendJsonDoc(doc, "history");
}

// POST /api/history/remove: value=temp|hum|press|wind|uv|battery|ds1..ds3|series<slot>,
// from, to (unix s), as form fields or a JSON object. The dashboard's "remove
// values" (mark a range of a chart): the group becomes "no value" in all three
// history tiers (history.h historyRemove()), the records of that quantity
// are rebuilt at the next cycle. Done right here in the web task: the history
// has its own mutex (buildHistoryJson() does the same) and the work is a few
// thousand ring entries; no local-time functions run on this task.
void handleHistoryRemove()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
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
    HistoryGroup g;
    int series;
    if (!historyGroupParse(value.c_str(), g, series)) { bad("unknown value"); return; }
    char* r1 = nullptr;
    char* r2 = nullptr;
    const long long f = strtoll(from.c_str(), &r1, 10), t = strtoll(to.c_str(), &r2, 10);
    int64_t now;
    if (!epochNow(now)) { bad("no clock"); return; }
    if (from.isEmpty() || to.isEmpty() || *r1 || *r2 || f <= 0 || f >= t || t > now + 300 || t - f > 2LL * 366 * 86400) {
        bad("bad range");
        return;
    }
    const int changed = historyRemove(g, series, f, t);
    if (changed == -1) { bad("no clock"); return; }
    if (changed < 0) { bad("unknown value"); return; }
    if (changed > 0) historySaveSoon();
    // the records of that quantity whose time lies in the range (temperature, humidity, pressure, gust)
    if (g == HG_TEMP) recordsRebuildRequest(RQ_TEMP, f, t);
    else if (g == HG_HUM) recordsRebuildRequest(RQ_HUM, f, t);
    else if (g == HG_PRESS) recordsRebuildRequest(RQ_PRESS, f, t);
    else if (g == HG_WIND) recordsRebuildRequest(RQ_GUST, f, t);
    dbgSerial.printf("History: %s removed from %lld to %lld (%d entries changed).\n", value.c_str(), f, t, changed);
    server.send(200, "application/json", String("{\"ok\":true,\"changed\":") + changed + "}");
}


// The dashboard (its own five-language texts in chart_page.h) with the
// device's Language setting filled in at the marker @@L@@ ('' = Auto).
void handleChartPage()
{
    // first visits after a new start / factory reset: the setup wizard (once per browser session)
    if (wizardAutoStart(gCfg, wizardCookieShown(server.header("Cookie").c_str(), wizardBootId()), requestOnAp())) {
        server.sendHeader("Location", "/setup");
        server.send(302);
        return;
    }
    // the device language for the page's script (the page itself is a fixed gzip file)
    if (gCfg.uiLang > 0 && gCfg.uiLang <= LANG_COUNT)
        server.sendHeader("Set-Cookie", String("wnDev=") + langCode((uint8_t)(gCfg.uiLang - 1)) + "; Path=/; SameSite=Lax");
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
// password live in ESP-IDF's own storage and are changed via the config
// portal). The guided wind-direction calibration (/calibrate) and the
// decoder download (/decoder) are the portal's own pages (portal_pages.h),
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
// off (System, advanced) with a confirmation and while LoRaWAN is joined
// (radioOffCheck(), net_check.h) - the page locks itself out.
// ---------------------------------------------------------------------------

// Same list as isSupportedRegion() (config.cpp), for the <select>.
const char* const LORA_REGIONS[] = { "EU868", "US915", "AU915", "AS923", "IN865", "KR920", "CN470" };

// Set by handleSettingsPost() after a restart-requiring save; webApiTask
// restarts once the response has gone out.
volatile unsigned long restartAtMs = 0;
const char* volatile restartReason = "settings saved";   // for systemRestart()

// Settings fields rendered while advField is set get class 'adv': hidden
// until "Show advanced options" is ticked (CSS only, see PAGE_CSS).
bool advField = false;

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
String hintMore(TextId shortId, TextId moreId) { return hintMoreText(T(shortId), T(moreId)); }

// tag = false: an action section without settings (e.g. the firmware upload),
// so neither "live" nor "restart" applies.
void sectionStart(HtmlOut& html, const char* title, bool restart, const char* note = nullptr, bool adv = false,
                  bool tag = true, const char* id = nullptr)
{
    html += "<section";
    if (id) { html += " id='"; html += id; html += "'"; }
    if (adv) html += " class='adv'";
    html += "><h4>"; html += title;
    if (tag) {
        html += restart ? "<span class='tag restart'>" : "<span class='tag live'>";
        html += T(restart ? T_c_tag_restart : T_c_tag_live);
        html += "</span>";
    }
    html += "</h4>";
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

void labelStart(HtmlOut& html, const char* label, const char* hint)
{
    html += advField ? "<label class='adv'" : "<label";
    if (gDep) { html += " data-dep='"; html += gDep; html += "'"; }
    html += "><span>"; html += label;
    if (liveField) { html += "<span class='tag live'>"; html += T(T_c_tag_live); html += "</span>"; }
    if (hint) { html += "<small>"; html += hint; html += "</small>"; }
    html += "</span>";
}

// Templates with placeholders (OLED screens, custom uploads, alarm texts,
// webhook): stored with a ★ sensor's internal ID ("{@L3F9A2C_temp}"), shown
// and typed with its key ("{garten_temp}"; lsensors.h). Old forms typed or
// stored ({rf17000008_temp}, {rf3_temp}) are converted on the next save.
String phShow(const char* stored)
{
    const size_t n = strlen(stored) * 2 + 24;   // a key may be longer than "@" + the internal ID
    std::unique_ptr<char[]> b(new (std::nothrow) char[n]);
    if (!b) return String(stored);
    lsPlaceholdersToCustomId(gLogicalSensors, stored, b.get(), n);
    return String(b.get());
}
// typed -> stored form; fit = false: longer than cap - 1 bytes
String phStore(const String& typed, size_t cap, bool& fit)
{
    std::unique_ptr<char[]> b(new (std::nothrow) char[cap]);
    if (!b) { fit = false; return typed; }
    fit = lsPlaceholdersToStored(gLogicalSensors, typed.c_str(), b.get(), cap);
    return String(b.get());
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
        { "wukey", gCfg.wuStationKey }, { "wckey", gCfg.wcloudKey }, { "wnpkey", gCfg.wnetproKey },
        { "windypw", gCfg.windyPass }, { "osemtok", gCfg.osemToken }, { "influxtok", gCfg.influxToken },
        { "appass", gCfg.apPass } };
    for (const auto& e : secrets) if (!strcmp(e.name, name)) return e.value;
    if (!strcmp(name, "appkey")) {
        char hex[33];
        for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02X", gCfg.appKey[i]);
        return hex;
    }
    if (!strcmp(name, "wifipass")) return wifiCurrentPassword();
    if (!strcmp(name, "httpskey")) { HttpsPem pem; httpsPemLoad(pem); return pem.key; }
    if (!strcmp(name, "wowpin")) return gCfg.wowPin;
    if (name[0] == 'n' && name[1] == 's' && name[2] >= '0' && name[2] < '0' + NET_SLOTS && name[3] == 'k') {   // a TTN network sensor's API key
        netLock();
        const String key = gCfg.net[name[2] - '0'].format == NET_FMT_TTN ? String(gCfg.net[name[2] - '0'].ttn.apiKey) : String();
        netUnlock();
        return key;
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
    if (r.proto == RF_PROTO_COMPUTED) return T(T_cs_kind);
    return rfProtoName(r.proto);
}

// Short values for the table: "12.3 &deg;C &middot; 70 % &middot; ..."
String rfValuesShort(const RfSensorReading& r)
{
    String v;
    auto add = [&v](const String& t) { if (v.length()) v += " &middot; "; v += t; };
    if (r.hasTemp)      add(String(temperatureForOutput(r.tempC, gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg));
    if (r.hasHumidity)  add(String(r.humidity) + " %");
    if (r.hasWind)      add(TF(T_set_tv_wind, String(windSpeedForOutput(r.windAvgMs, gCfg), 1) + " " + windSpeedUnitLabel(gCfg)));
    RfStat stCopy;   // today (rf_stats.h): a rolled copy
    uint32_t t = 0;
    const RfStat* st = (r.hasRain || r.hasLightning) && rfStatSnapshot(r.id, stCopy, t) ? &stCopy : nullptr;
    if (r.hasRain && st && st->ymd) add(TF(T_st_rf_rain_today, String(rainForOutput(st->rainTodayMm, gCfg), 1) + " " + rainUnitLabel(gCfg)));
    else if (r.hasRain) add(TF(T_st_rain_total, String(rainForOutput(rfRainTotalOut(r), gCfg), 1) + " " + rainUnitLabel(gCfg)));
    if (r.hasPressure)  add(String(pressureForOutput(r.pressureHpa, gCfg), gCfg.unitSystem == 1 ? 2 : 1) + " " + pressureUnitLabel(gCfg));
    if (r.hasLight)     add(String((long)lroundf(r.lightLux)) + " lx");
    if (r.hasMoisture)  add(TF(T_set_tv_soil, String(r.moisturePct)));
    if (r.hasPm25)      add("PM2.5 " + String(r.pm25, 0) + " &micro;g/m&sup3;");
    if (r.hasCo2)       add("CO2 " + String(r.co2Ppm) + " ppm");
    if (r.hasLeak)      add(r.leak ? String("<b>") + T(T_st_leak) + "</b>" : String(T(T_st_dry)));
    if (r.hasLightning && st && st->ymd) add(TF(T_st_strikes_today, String(st->strikesToday)));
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

void addRfSensorTable(HtmlOut& html)
{
    sectionStart(html, T(T_set_wireless_sensors), false,
                 hintMore(T_set_9733_mine_numbered_first_in, T_set_9733_mine_numbered_first_in_more).c_str(), false, true, "rftable");
    const unsigned long now = millis();
    auto readingOf = [](uint32_t rid) { for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == rid) return i; return -1; };
    // "New sensor ... replaces <name>?" (battery change, rfReplaceCandidate()): one click re-binds
    for (int k = 0; k < gLogicalSensors.count(); k++) {
        const LogicalSensor& e = gLogicalSensors.s[k];
        const int si = readingOf(e.radioId);
        if (si < 0) continue;
        const int ci = rfReplaceCandidate(gRfSensors, RF_MAX_SENSORS, gRfSensors[si], now);
        if (ci < 0) continue;
        char hex[12];
        snprintf(hex, sizeof(hex), "%08lX", (unsigned long)gRfSensors[ci].id);
        String who;
        appendEscaped(who, e.displayName[0] ? e.displayName : e.customId);
        html += "<p class='note'>"; html += TF(T_set_replaces_q, hex, rfKindText(gRfSensors[ci]), "<b>" + who + "</b>");
        html += " <button class='sb' name='rfreplace' value='"; html += e.internalId; html += ":"; html += hex; html += "'>";
        html += T(T_set_replaces_btn); html += "</button></p>";
    }
    html += "<table class='rft'><tr><th>#</th><th>"; html += T(T_set_th_state); html += "</th><th>"; html += T(T_set_th_radio_id); html += "</th><th>";
    html += T(T_set_th_name); html += "</th><th class='adv' title='"; html += T(T_set_th_minrssi_hint); html += "'>";
    html += T(T_set_th_minrssi); html += "</th><th>";
    html += T(T_set_th_sensor); html += "</th><th class='hm'>"; html += T(T_set_th_signal); html += "</th><th class='hm'>";
    html += T(T_set_th_values); html += "</th><th></th></tr>";
    const std::vector<uint32_t> mine = lsRadioIds(gLogicalSensors);
    bool any = false;
    auto row = [&](int slot, uint32_t id, int idx, RfSensorState st, size_t minePos) {
        any = true;
        char ids[12];
        snprintf(ids, sizeof(ids), "%08lX", (unsigned long)id);
        html += "<tr><td>";
        if (slot >= 0) html += String(slot + 1);
        html += "</td><td>";
        rfStateSelect(html, ids, st);
        html += "</td><td class='num'>"; html += ids;
        const int ls = st == RF_STATE_MINE ? lsFindByRadioId(gLogicalSensors, id) : -1;   // logical sensor: internal ID, re-bind (radio ID)
        if (ls >= 0) {
            const LogicalSensor& e = gLogicalSensors.s[ls];
            html += "<br><small class='dim' title='"; html += T(T_set_internal_id); html += "'>"; html += e.internalId; html += "</small>";
            String opts;   // received, not ★, not hidden, of the same kind (as far as the ★ one is known)
            for (int j = 0; j < RF_MAX_SENSORS; j++) {
                const RfSensorReading& c = gRfSensors[j];
                if (!c.used || rfStateOf(c.id) != RF_STATE_RECEIVED || (idx >= 0 && !rfSameKind(gRfSensors[idx], c))) continue;
                char ch[12]; snprintf(ch, sizeof(ch), "%08lX", (unsigned long)c.id);
                opts += "<option value='"; opts += ch; opts += "'>"; opts += ch; opts += " &middot; "; opts += rfKindText(c); opts += "</option>";
            }
            if (opts.length()) {
                html += "<br><select name='rfrebind_"; html += e.internalId; html += "' title='"; html += T(T_set_rebind_hint); html += "'>";
                html += "<option value=''>"; html += T(T_set_rebind); html += " &hellip;</option>"; html += opts; html += "</select>";
            }
        }
        uint32_t eco;
        if (rfEcowittId(id, eco) && (idx < 0 || gRfSensors[idx].proto == RF_PROTO_FINEOFFSET)) {
            char e[8]; snprintf(e, sizeof(e), "%lX", (unsigned long)eco);
            html += "<br><small class='dim'>Ecowitt "; html += e; html += "</small>";
        }
        if (rfTwinIndex(id) >= 0) {   // IT+ ID shared with another received sensor (rfItPlusTwin())
            html += "<br><small style='color:var(--warn)' title='"; html += T(T_set_rf_twin_hint); html += "'>&#9888; ";
            html += T(T_set_rf_twin); html += "</small>";
        }
        // user-defined name (rf_names.h)
        html += "</td><td>";
        if (ls >= 0) { html += "<small class='dim'>"; html += T(T_set_th_name); html += "</small><br>"; }   // two inputs: each labelled
        html += "<input name='rfname_"; html += ids; html += "' maxlength='24' size='10' placeholder='"; html += T(T_set_th_name);
        html += "' value='"; appendEscaped(html, rfNameOf(id)); html += "'>";
        if (ls >= 0) {   // custom ID (lsCustomIdProblem), what other systems see
            html += "<br><small class='dim'>"; html += T(T_set_th_custom_id); html += "</small><br><input name='rfcustomid_"; html += gLogicalSensors.s[ls].internalId; html += "' maxlength='16' size='10' title='"; html += T(T_set_custom_id_hint_more);
            html += "' placeholder='"; html += T(T_set_th_custom_id); html += "' value='"; appendEscaped(html, gLogicalSensors.s[ls].customId); html += "'>";
            // running totals (sensor_totals.h): a start value, e.g. the console's; the shown value goes along so
            // that only a typed change is applied (the total may grow between showing and saving)
            SensorTotal tot;
            const bool hasTot = sensorTotalsGet(gLogicalSensors.s[ls].internalId, tot);
            const RfSensorReading* sr = idx >= 0 ? &gRfSensors[idx] : nullptr;
            auto totalField = [&](const char* key, TextId label, const String& value, const char* unit) {
                html += "<br><small class='dim'>"; html += T(label); html += "</small> <span style='white-space:nowrap'><input name='"; html += key;
                html += gLogicalSensors.s[ls].internalId; html += "' size='7' inputmode='decimal' title='"; html += T(T_set_total_hint);
                html += "' value='"; html += value; html += "'><input type='hidden' name='"; html += key; html += "o_";
                html += gLogicalSensors.s[ls].internalId; html += "' value='"; html += value; html += "'>";
                if (unit) { html += " "; html += unit; }
                html += "</span>";
            };
            if ((sr && sr->hasRain) || (hasTot && tot.hasRain))
                totalField("rftotr_", T_set_total_rain, String(rainForOutput(hasTot && tot.hasRain ? tot.rainMm : rfRainTotalOut(*sr), gCfg), 1), rainUnitLabel(gCfg));
            if ((sr && sr->hasHeatCount) || (hasTot && tot.hasHeat))
                totalField("rftoth_", T_set_total_heat, String(hasTot && tot.hasHeat ? tot.heat : sr->heatCount), nullptr);
        }
        {   // per-sensor correction (calibration.h: rfCal): only the values this sensor delivers (or already has a correction for)
            RfCal cal;
            rfCalGet(gCfg.rfCal, id, cal);
            const RfSensorReading* r = idx >= 0 ? &gRfSensors[idx] : nullptr;
            const bool preset = cal.wn20 || cal.wh40;
            const bool showT = !r || r->hasTemp || cal.t10, showH = !r || r->hasHumidity || cal.h10,
                       showRain = !r || r->hasRain || cal.rain != 1000 || preset, showWind = !r || r->hasWind || cal.wind != 1000,
                       showUv = !r || r->hasUv || cal.uv != 1000, showLux = !r || r->hasLight || cal.lux != 1000,
                       showAd = (r && r->hasMoisture) || cal.ad0 != cal.ad100;
            if (showT || showH || showRain || showWind || showUv || showLux || showAd) {
                auto num = [](double v, int dec) { String t = String(v, dec); if (t.indexOf('.') >= 0) { while (t.endsWith("0")) t.remove(t.length() - 1); if (t.endsWith(".")) t.remove(t.length() - 1); } return t; };
                const String vt = cal.t10 ? num(cal.t10 / 10.0, 1) : String(), vh = cal.h10 ? num(cal.h10 / 10.0, 1) : String(),
                             vr = cal.rain != 1000 ? num(cal.rain / 1000.0, 3) : String(), vw = cal.wind != 1000 ? num(cal.wind / 1000.0, 3) : String(),
                             vu = cal.uv != 1000 ? num(cal.uv / 1000.0, 3) : String(), vl = cal.lux != 1000 ? num(cal.lux / 1000.0, 3) : String(),
                             va = cal.ad0 != cal.ad100 ? String(cal.ad0) : String(), vb = cal.ad0 != cal.ad100 ? String(cal.ad100) : String();
                const int pr = cal.wn20 ? 1 : cal.wh40 ? 2 : 0;
                String sum;   // summary: what is set
                auto part = [&](const String& p) { if (sum.length()) sum += " &middot; "; sum += p; };
                if (cal.t10) part((cal.t10 < 0 ? "&minus;" : "+") + num(abs(cal.t10) / 10.0, 1) + " K");
                if (cal.h10) part((cal.h10 < 0 ? "&minus;" : "+") + num(abs(cal.h10) / 10.0, 1) + " %");
                if (pr) part(pr == 1 ? "WN20" : "WH40");
                else if (cal.rain != 1000) part(String(T(T_set_corr_s_rain)) + " &times;" + vr);
                if (cal.wind != 1000) part(String(T(T_set_corr_s_wind)) + " &times;" + vw);
                if (cal.uv != 1000) part(String(T(T_set_corr_s_uv)) + " &times;" + vu);
                if (cal.lux != 1000) part(String(T(T_set_corr_s_lux)) + " &times;" + vl);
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
                    const TextId pl[3] = { T_set_corr_preset_none, T_set_corr_preset_wn20, T_set_corr_preset_wh40 };
                    for (int k = 0; k < 3; k++) {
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
        // minimum signal (rf_minrssi.h), advanced only
        html += "<td class='adv'><input name='rfminrssi_"; html += ids; html += "' maxlength='4' size='4' placeholder='&ndash;' value='";
        if (const int mr = rfMinRssiOf(id)) html += String(mr);
        html += "'></td><td>";
        if (idx >= 0) {
            const RfSensorReading& r = gRfSensors[idx];
            html += rfKindText(r) + "</td><td class='hm'>" + (rfNoRadio(r.proto) && r.proto != RF_PROTO_TTN ? String() : String(r.rssi, 0) + " dBm &middot; ") + agoText(r.lastMs) +
                    "</td><td class='hm'>" + rfValuesShort(r);
        } else {
            html += "<span class='dim'>"; html += T(T_set_not_received); html += "</span></td><td class='hm'></td><td class='hm'>";
        }
        html += "</td><td>";
        if (st == RF_STATE_MINE) {
            if (minePos > 0)
                { html += "<button class='sb' name='rfmove' value='"; html += ids; html += ":-1' title='"; html += T(T_set_up); html += "'>&uarr;</button>"; }
            if (minePos + 1 < mine.size())
                { html += "<button class='sb' name='rfmove' value='"; html += ids; html += ":1' title='"; html += T(T_set_down); html += "'>&darr;</button>"; }
        }
        html += "</td></tr>";
    };
    for (size_t k = 0; k < mine.size(); k++) {
        int idx = -1;
        for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == mine[k]) idx = i;
        row((int)k, mine[k], idx, RF_STATE_MINE, k);
    }
    for (int slot = (int)mine.size(); slot < RF_MAX_SENSORS; slot++) {
        int idx = rfSensorIndexForSlot(slot);
        if (idx >= 0) row(slot, gRfSensors[idx].id, idx, RF_STATE_RECEIVED, 0);
    }
    for (int i = 0; i < RF_MAX_SENSORS; i++)   // beyond number 32 (no slot): still listed
        if (gRfSensors[i].used && rfSlotOfIndex(i) < 0 && rfStateOf(gRfSensors[i].id) != RF_STATE_MINE)
            row(-1, gRfSensors[i].id, i, RF_STATE_RECEIVED, 0);
    html += "</table>";
    if (!any) { html += "<p class='dim' id='rfnone'>"; html += T(T_set_no_sensor_yet); html += "</p>"; }
    if (gLogicalSensors.count()) { html += "<div class='dim note'>"; html += hintMore(T_set_custom_id_hint, T_set_custom_id_hint_more); html += "</div>"; }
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
    html += "</details></section>";
}

// ---- Outputs -> Virtual sensors (vsensor.h, docs/virtual-sensors.md) ----
// Field names: vsen, vsdbm, per slot vs<i>t (type), vs<i>e (on), vs<i>c
// (WH31 channel), vs<i>_<field> (value name, placeholder form). The ID is
// shown, never asked for: it is derived from the node (vsDeriveId()).
const TextId VS_FIELD_TEXT[VF_COUNT] = { T_se_f_temp, T_se_f_hum, T_se_f_press, T_al_src_wind, T_al_src_gust,
    T_set_vs_f_dir, T_set_vs_f_rain, T_se_f_uv, T_se_f_lux };

// stored value name -> shown ("@L3F9A2C_temp" -> "garten_temp")
String vsShowSrc(const char* stored)
{
    if (!stored[0]) return String();
    String v = phShow((String("{") + stored + "}").c_str());
    if (v.startsWith("{") && v.endsWith("}")) v = v.substring(1, v.length() - 1);
    return v;
}

void placeholderBox(HtmlOut& html, const char* ctx, const char* fieldRe);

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
    sectionStart(html, T(T_set_vs), false, hintMore(T_set_vs_note, T_set_vs_note_more).c_str(), true, true, "vsens");
    if (!rfBandTxAllowed(gCfg.rfBand)) { html += "<p><b>"; html += T(T_set_vs_us_off); html += "</b></p>"; }
    VsSettingsCopy vs = vsSettingsCopy();   // 1.2 KB: on the heap (PSRAM), not on this task's stack
    if (!vs) { html += "</section>"; return; }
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
    placeholderBox(html, "vs", "^vs\\d_");   // above the slots, as in the other forms with placeholders
    char n[24], dep[64];
    for (int i = 0; i < VS_SLOTS; i++) {
        const VsSlotCfg& c = cfg[i];
        html += c.type == VS_OFF ? "<div class='slot fr' data-g='vs' data-dep='vsen=1'>" : "<div class='slot' data-dep='vsen=1'>";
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
            fieldText(html, n, T(VS_FIELD_TEXT[f]), vsShowSrc(c.src[f]), 40, i == 0 && f == VF_TEMP ? T(T_set_vs_src_hint) : nullptr);
        }
        html += "</div>";
    }
    addButton(html, "vs", T_set_add_vs, "vsen=1");
    html += "</section>";
}

// ---- Sensors -> Network sensors (net_sensor.h, docs/network-sensors.md) ----
// Field names per slot: ns<i>t (type), ns<i>f (format), ns<i>a (topic / URL),
// ns<i>m (freshness, min), ns<i>p (REST poll, s), ns<i>_<value> (key).
// ---- board sensors (board_sensors.h): DS18B20 probe slots and I2C chips ----
AirMask boardAirMask()
{
    AirMask m = 0; uint8_t a;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, a)) m |= airBit((AirChip)i);
    return m;
}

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
    if (gCfg.probeName[s][0]) { String n; appendEscaped(n, gCfg.probeName[s]); return n + " <span class='dim'>(DS18B20)</span>"; }
    return TF(T_set_bs_probe, String(s + 1));
}

// Is id the effective custom ID of another board sensor (probe slot / chip
// other than the one being set: selfProbe / selfChip, -1 = none)?
bool boardIdTaken(const char* id, int selfProbe, int selfChip)
{
    char e[BS_ID_MAX + 1];
    for (int s = 0; s < BS_PROBES; s++) {
        if (s == selfProbe) continue;
        bsProbeId(gCfg.probeId[s], s, e, sizeof(e));
        if (!strcasecmp(e, id)) return true;
    }
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        if (i == selfChip) continue;
        bsChipId(gCfg.chipId[i], airChipName((AirChip)i), e, sizeof(e));
        if (!strcasecmp(e, id)) return true;
    }
    return false;
}

void renderBoardSensors(HtmlOut& html)
{
    sectionStart(html, T(T_set_bs_title), false, hintMore(T_set_bs_note, T_set_bs_note_more).c_str(), false, true, "boardsensors");
    const AirMask mask = boardAirMask();
    bool any = false;
    html += "<table class='bst'><tr><th>"; html += T(T_set_bs_sensor); html += "</th><th>"; html += T(T_set_bs_value);
    html += "</th><th>"; html += T(T_set_th_name); html += " / "; html += T(T_set_th_custom_id); html += "</th></tr>";
    char k[8], id[BS_ID_MAX + 1], rom[24];
    for (int s = 0; s < BS_PROBES; s++) {
        if (!gCfg.probeRom[s]) continue;   // free slot
        any = true;
        float t;
        const bool here = boardProbeTempC(s, t);
        bsRomText(gCfg.probeRom[s], rom, sizeof(rom));
        bsProbeId(gCfg.probeId[s], s, id, sizeof(id));
        html += "<tr><td>"; html += TF(T_set_bs_probe, String(s + 1)); html += "<br><small class='dim'>"; html += rom; html += "</small></td><td>";
        if (here) { html += String(temperatureForOutput(t, gCfg), 1); html += "&deg;"; html += temperatureUnitLabel(gCfg); }
        else { html += "<span class='dim'>"; html += T(T_set_bs_absent); html += "</span>"; }
        snprintf(k, sizeof(k), "bpr%d", s);   // the ROM code goes along (backup / restore keeps the binding)
        capture(k, String(rom));
        html += "<input type='hidden' name='"; html += k; html += "' value='"; html += rom; html += "'></td><td>";
        snprintf(k, sizeof(k), "bpn%d", s);
        capture(k, String(gCfg.probeName[s]));
        html += "<input name='"; html += k; html += "' maxlength='24' size='10' placeholder='"; html += T(T_set_th_name); html += "' value='"; appendEscaped(html, gCfg.probeName[s]); html += "'><br>";
        snprintf(k, sizeof(k), "bpi%d", s);
        capture(k, String(gCfg.probeId[s]));
        html += "<input name='"; html += k; html += "' maxlength='16' size='10' title='"; html += T(T_set_bs_id_hint); html += "' placeholder='"; html += id; html += "' value='"; appendEscaped(html, gCfg.probeId[s]); html += "'>";
        html += " <small class='dim'>"; html += id; html += "_temp</small>";
        snprintf(k, sizeof(k), "bpf%d", s);
        html += "<br><label class='inl'><input type='checkbox' name='"; html += k; html += "' value='1'> "; html += T(T_set_bs_forget); html += "</label></td></tr>";
    }
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        uint8_t addr;
        if (!sensorsAirChip((AirChip)i, addr)) continue;
        any = true;
        const AirChip c = (AirChip)i;
        bsChipId(gCfg.chipId[i], airChipName(c), id, sizeof(id));
        char a[24]; snprintf(a, sizeof(a), "%s 0x%02X", airChipName(c), addr);
        const String v = boardChipValues(c, mask);
        html += "<tr><td>"; html += a; html += "</td><td>"; html += v.length() ? v : String("<span class='dim'>") + T(T_st_air_spare) + "</span>"; html += "</td><td>";
        snprintf(k, sizeof(k), "bcn%d", i);
        capture(k, String(gCfg.chipName[i]));
        html += "<input name='"; html += k; html += "' maxlength='24' size='10' placeholder='"; html += T(T_set_th_name); html += "' value='"; appendEscaped(html, gCfg.chipName[i]); html += "'><br>";
        snprintf(k, sizeof(k), "bci%d", i);
        capture(k, String(gCfg.chipId[i]));
        html += "<input name='"; html += k; html += "' maxlength='16' size='10' title='"; html += T(T_set_bs_id_hint); html += "' placeholder='"; html += id; html += "' value='"; appendEscaped(html, gCfg.chipId[i]); html += "'>";
        String f;   // the value names this chip gives (ph_live.cpp boardLookup)
        if (airThChip(mask) == i) f += String(id) + "_temp " + id + "_hum ";
        if (airPressChip(mask) == i) f += String(id) + "_press ";
        if (airLightChip(mask) == i) f += String(id) + "_lux";
        if (f.length()) { html += " <small class='dim'>"; html += f; html += "</small>"; }
        html += "</td></tr>";
    }
    if (!any) { html += "<tr><td colspan='3' class='dim'>"; html += T(T_set_bs_none); html += "</td></tr>"; }
    html += "</table></section>";
}

void renderNetworkSensors(HtmlOut& html)
{
    sectionStart(html, T(T_set_net), false, hintMore(T_set_net_note, T_set_net_note_more).c_str(), true, true, "netsensors");
    const Option types[NET_TYPE_COUNT] = { { NET_OFF, T(T_se_off) }, { NET_MQTT, "MQTT" }, { NET_REST, "REST (HTTP GET)" } };
    const Option formats[NET_FMT_COUNT] = { { NET_FMT_JSON, T(T_set_net_fmt_json) }, { NET_FMT_PLAIN, T(T_set_net_fmt_plain) },
                                            { NET_FMT_UWN, "Universal Weather Node" }, { NET_FMT_TTN, "Universal Weather Node via TTN" } };
    std::unique_ptr<NetSlotCfg> cBuf(new (std::nothrow) NetSlotCfg());
    if (!cBuf) { html += "</section>"; return; }
    NetSlotCfg& c = *cBuf;
    char n[24], dep[48];
    for (int i = 0; i < NET_SLOTS; i++) {
        netLock();
        c = gCfg.net[i];
        netUnlock();
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)netSensorId(i));
        html += c.type == NET_OFF ? "<div class='slot fr' data-g='ns'>" : "<div class='slot'>";   // free: shown by "+ Add network sensor"
        html += "<h4>"; html += TF(T_set_net_slot, String(i + 1)); html += " <small class='dim'>ID "; html += id; html += "</small></h4>";
        snprintf(n, sizeof(n), "ns%dt", i);
        fieldSelect(html, n, T(T_set_net_type), c.type, types, NET_TYPE_COUNT, i == 0 ? T(T_set_net_type_hint) : nullptr);
        snprintf(dep, sizeof(dep), "ns%dt!=0", i);
        DepScope d1(dep);
        snprintf(n, sizeof(n), "ns%df", i);
        fieldSelect(html, n, T(T_set_net_format), c.format, formats, NET_FMT_COUNT, i == 0 ? T(T_set_net_format_hint) : nullptr);
        {
            char depA[48];
            snprintf(depA, sizeof(depA), "ns%dt!=0&ns%df!=%d", i, i, (int)NET_FMT_TTN);
            DepScope dA(depA);
            snprintf(n, sizeof(n), "ns%da", i);
            fieldText(html, n, T(T_set_net_addr), c.addr, NET_ADDR_LEN - 1, i == 0 ? hintMore(T_set_net_addr_hint, T_set_net_addr_hint_more).c_str() : nullptr);
        }
        {   // Universal Weather Node via TTN: the settings share the key bytes (net_sensor.h)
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
            html += "<p data-dep='ns"; html += i; html += "t!=0'><button type='button' class='sb' data-nettest='"; html += i; html += "'>"; html += T(T_set_net_test);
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
        char depK[48];
        snprintf(depK, sizeof(depK), "ns%dt!=0&ns%df=%d|%d", i, i, (int)NET_FMT_JSON, (int)NET_FMT_PLAIN);
        DepScope d3(depK);
        for (int f = 0; f < VF_COUNT; f++) {
            snprintf(n, sizeof(n), "ns%d_%s", i, vsFieldKey((uint8_t)f));
            fieldText(html, n, T(VS_FIELD_TEXT[f]), c.format == NET_FMT_TTN ? "" : c.key[f], NET_KEY_LEN - 1, i == 0 && f == VF_TEMP ? hintMore(T_set_net_key_hint, T_set_net_key_hint_more).c_str() : nullptr);
        }
        html += "</div>";
    }
    addButton(html, "ns", T_set_add_net);
    // the TTN format is offered for REST only (the plain-number format for MQTT only); "Test connection" runs
    // one request with the slot's fields (nothing is saved) and polls for the result
    html += "<script>document.addEventListener('DOMContentLoaded',function(){var d=document;"
            "for(var i=0;i<" + String(NET_SLOTS) + ";i++)(function(i){var t=d.querySelector('[name=ns'+i+'t]'),f=d.querySelector('[name=ns'+i+'f]');if(!t||!f)return;"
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
            "  .catch(function(){b.disabled=false;});});})(i);});</script>";
    html += "</section>";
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
        case FE_UNKNOWN_NAME: return TF(T_cs_err_unknown_name, String(r.arg), String(r.pos));
        case FE_UNKNOWN_FUNC: return TF(T_cs_err_unknown_func, String(r.arg), String(r.pos));
        case FE_ARGS:         return TF(T_cs_err_args, String(r.arg), String(r.pos));
        default:              return TF(T_cs_err_syntax, String(r.pos));
    }
}

// Settings -> Sensors -> Computed sensors (computed.h): per slot on / off and a
// formula per value, its current result below the field (updated while typing,
// POST /api/computed/check); name and custom ID come from the ★ sensor table.
void renderComputedSensors(HtmlOut& html)
{
    sectionStart(html, T(T_cs_title), false, hintMore(T_cs_note, T_cs_note_more).c_str(), true, true, "compsens");
    std::unique_ptr<CompSlotCfg> cBuf(new (std::nothrow) CompSlotCfg());
    if (!cBuf) { html += "</section>"; return; }
    CompSlotCfg& c = *cBuf;
    placeholderBox(html, "formula", "^cs\\d_");   // above the slots, as in the other forms with placeholders
    char n[24], dep[24];
    for (int i = 0; i < COMP_SLOTS; i++) {
        compSlotRead(i, c);
        bool any = c.on;
        for (int f = 0; f < VF_COUNT; f++) any |= c.f[f][0] != '\0';
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)compSensorId(i));
        html += any ? "<div class='slot'>" : "<div class='slot fr' data-g='cs'>";   // free: shown by "+ Add computed sensor"
        html += "<h4>"; html += TF(T_cs_slot, String(i + 1)); html += " <small class='dim'>ID "; html += id; html += "</small></h4>";
        snprintf(n, sizeof(n), "cs%don", i);
        fieldCheck(html, n, T(T_cs_on), c.on, i == 0 ? T(T_cs_on_hint) : nullptr);
        snprintf(dep, sizeof(dep), "cs%don=1", i);
        DepScope d(dep);
        for (int f = 0; f < VF_COUNT; f++) {
            snprintf(n, sizeof(n), "cs%d_%s", i, vsFieldKey((uint8_t)f));
            const String res = c.f[f][0] ? compResultText(compCheck(i, c.f[f])) : String();
            String hint = "<span class='csr' data-r='"; hint += n; hint += "'>"; appendEscaped(hint, res.c_str()); hint += "</span>";
            fieldText(html, n, T(VS_FIELD_TEXT[f]), c.f[f], FORMULA_MAX_LEN, hint.c_str());
        }
        html += "</div>";
    }
    addButton(html, "cs", T_cs_add);
    // the result while typing (600 ms after the last key)
    html += "<script>document.addEventListener('DOMContentLoaded',function(){var d=document,tm={};"
            "d.querySelectorAll('input[name^=cs]').forEach(function(e){var m=/^cs(\\d)_(\\w+)$/.exec(e.name);if(!m)return;"
            "var o=d.querySelector('.csr[data-r=\"'+e.name+'\"]');if(!o)return;"
            "e.addEventListener('input',function(){clearTimeout(tm[e.name]);tm[e.name]=setTimeout(function(){"
            "var p=new URLSearchParams();p.append('slot',m[1]);p.append('f',e.value);"
            "fetch('/api/computed/check',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:p.toString(),credentials:'same-origin'})"
            ".then(function(x){return x.ok?x.text():'';}).then(function(t){o.textContent=t;}).catch(function(){});},600);});});});</script>";
    html += "</section>";
}

// POST /api/computed/check (slot, f): the result text of a formula as the slot would compute it now.
void handleComputedCheck()
{
    if (webBusyRefused()) return;
    if (!requireAuth()) return;
    if (!sameOriginRequest()) { server.send(403, "text/plain; charset=utf-8", "cross-site request refused"); return; }
    const int slot = server.arg("slot").toInt();
    if (slot < 0 || slot >= COMP_SLOTS) { server.send(400, "text/plain; charset=utf-8", "slot"); return; }
    const String f = server.arg("f");
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/plain; charset=utf-8", compResultText(compCheck(slot, f.c_str())));
}

// ---- Settings tab "Alarms" (alarms.h, docs/alarms.md) ----
// Field names: a<i>_<x> per rule slot, nt* / po* / tg* / wh* for the channels.
// Custom series (series.h): per slot a name, a source (none / the board's
// probes / a known wireless sensor) and its value; the value now as hint.
const TextId SERIES_FIELD_TEXT[SF_COUNT] = {
    T_se_f_temp, T_se_f_hum, T_se_f_moist, T_se_f_leaf, T_se_f_strikes, T_se_f_dist, T_se_f_pm25, T_se_f_pm10,
    T_se_f_co2, T_se_f_ec, T_se_f_press, T_se_f_lux, T_se_f_uv, T_se_f_batt, T_se_f_supercap,
    T_se_f_ds1, T_se_f_ds2, T_se_f_ds3, T_se_f_ldist,
    T_se_f_sky, T_se_f_cloud, T_se_f_bco2, T_se_f_vbus, T_se_f_amps, T_se_f_watts,
    T_se_f_ain1, T_se_f_ain2, T_se_f_ain3, T_se_f_ain4 };

// Which board values this node has now (the probes found, the I2C chips answering, the analog inputs set up)
bool seriesBoardHas(int f)
{
    switch (f) {
        case SF_DS1: case SF_DS2: case SF_DS3: return f - SF_DS1 < bus1Count;
        case SF_SKY: case SF_CLOUD:            return gI2c.skyOk;
        case SF_BCO2:                          return gI2c.co2Ok;
        case SF_VBUS: case SF_AMPS: case SF_WATTS: return gI2c.powerOk;
        case SF_AIN1: case SF_AIN2: case SF_AIN3: case SF_AIN4: {
            AinDef a;
            ainParse(gCfg.ain[f - SF_AIN1], a);
            return a.on() || gI2c.ainOk[f - SF_AIN1];
        }
        default: return false;
    }
}

// Which values a received wireless sensor delivers (series.cpp rawValue() reads the same flags)
bool seriesSensorHas(int f, const RfSensorReading& r)
{
    switch (f) {
        case SF_TEMP:     return r.hasTemp;
        case SF_HUM:      return r.hasHumidity;
        case SF_MOIST:    return r.hasMoisture;
        case SF_LEAF:     return r.hasLeafWetness;
        case SF_STRIKES: case SF_DIST: return r.hasLightning;
        case SF_PM25:     return r.hasPm25;
        case SF_PM10:     return r.hasPm10;
        case SF_CO2:      return r.hasCo2;
        case SF_EC:       return r.hasConductivity;
        case SF_PRESS:    return r.hasPressure;
        case SF_LUX:      return r.hasLight;
        case SF_UV:       return r.hasUv;
        case SF_BATT:     return r.batteryMv != 0;
        case SF_SUPERCAP: return r.hasSupercap;
        case SF_LDIST:    return r.hasDistance;
        default:          return false;
    }
}

void renderSeriesSection(HtmlOut& html)
{
    sectionStart(html, T(T_se_title), false, hintMore(T_se_note, T_se_note_more).c_str(), false, true, "series");
    const int lim = seriesLimit();
    char n[8];
    const SeriesDef* defs = seriesDefs();   // the web task is the only writer: read directly
    for (int i = 0; i < lim; i++) {
        const SeriesDef& d = defs[i];
        // one collapsible block per slot; only the defined ones are shown, "+ Add series" reveals the next free one
        html += d.used() ? "<details class='card' open><summary>" : "<details class='card fr' data-g='se'><summary>";
        html += T(T_se_series); html += ' '; html += (unsigned)(i + 1); html += " &middot; ";
        if (d.used()) { appendEscaped(html, d.name); html += " &middot; {series_"; html += (unsigned)(i + 1); html += '}'; }
        else html += T(T_se_free);
        html += "</summary>";
        snprintf(n, sizeof(n), "se%dn", i);
        fieldText(html, n, T(T_se_name), String(d.used() ? d.name : ""), SERIES_NAME_LEN - 1, T(T_se_name_hint));
        // source and value in one select (optgroup per source): off, the board's values that exist on this node, each ★ sensor
        // (logical sensors by internal ID, lsensors.h) with the values it delivers - and always the stored choice. The backup
        // keeps the pair of fields se<i>s (source) / se<i>f (value): recorded here, read back by the save handler.
        char cur[24], curSrc[12] = "";
        seriesChoiceFormat(d, cur, sizeof(cur));
        if (d.used()) snprintf(curSrc, sizeof(curSrc), "%s", SERIES_FIELDS[d.field].board ? "B" : d.sensorInternalId);
        snprintf(n, sizeof(n), "se%ds", i);
        capture(n, curSrc);
        snprintf(n, sizeof(n), "se%df", i);
        capture(n, String(d.used() ? d.field : SF_MOIST));
        String hint;
        float v;
        if (d.used()) {
            if (seriesValueNow(d, v)) {
                const SeriesFieldInfo& fi = SERIES_FIELDS[d.field];
                char b[24];
                if (fi.isTemp) snprintf(b, sizeof(b), "%.1f \xC2\xB0%s", temperatureForOutput(v, gCfg), temperatureUnitLabel(gCfg));
                else snprintf(b, sizeof(b), "%.*f %s", fi.decimals, v, seriesFieldUnit(d.field));
                hint = TF(T_se_now, String(b));
            } else hint = T(T_se_none_now);
        }
        snprintf(n, sizeof(n), "se%dv", i);
        labelStart(html, T(T_se_value), hint.length() ? hint.c_str() : nullptr);
        html += "<select name='"; html += n; formAttr(html); html += "' data-aggsync='se"; html += (unsigned)i; html += "a'>";
        html += "<option value=''"; if (!cur[0]) html += " selected"; html += ">"; html += T(T_se_off); html += "</option>";
        auto opt = [&](const char* src, int f) {
            char val[24];
            snprintf(val, sizeof(val), "%s:%d", src, f);
            html += "<option value='"; html += val; html += "' data-agg='"; html += (unsigned)SERIES_FIELDS[f].agg; html += "'";
            if (!strcmp(val, cur)) html += " selected";
            html += ">"; html += T(SERIES_FIELD_TEXT[f]); html += "</option>";
        };
        {   // board
            bool any = false;
            for (int f = 0; f < SF_COUNT; f++) {
                if (!SERIES_FIELDS[f].board || !(seriesBoardHas(f) || (d.used() && SERIES_FIELDS[d.field].board && d.field == f))) continue;
                if (!any) { html += "<optgroup label='"; html += T(T_se_board); html += "'>"; any = true; }
                opt("B", f);
            }
            if (any) html += "</optgroup>";
        }
        bool listed = !d.used() || SERIES_FIELDS[d.field].board;
        for (int k = 0; k < gLogicalSensors.count(); k++) {
            const LogicalSensor& e = gLogicalSensors.s[k];
            const int ri = rfSensorIndexForSlot(k);
            const bool mine = d.used() && !SERIES_FIELDS[d.field].board && !strcmp(e.internalId, d.sensorInternalId);
            if (mine) listed = true;
            char hex[12];
            snprintf(hex, sizeof(hex), "%08lX", (unsigned long)e.radioId);
            html += "<optgroup label='&#9733;"; html += (unsigned)(k + 1); html += " ";
            if (e.displayName[0]) appendEscaped(html, e.displayName); else if (ri >= 0) html += rfKindText(gRfSensors[ri]); else appendEscaped(html, e.customId);
            html += " &middot; "; html += hex; html += " ("; html += sensorKind(e, ri); html += ")'>";
            for (int f = 0; f < SF_COUNT; f++) {
                if (SERIES_FIELDS[f].board) continue;
                // received: what it delivers; not received now: every wireless value
                if (ri >= 0 && !seriesSensorHas(f, gRfSensors[ri]) && !(mine && d.field == f)) continue;
                opt(e.internalId, f);
            }
            html += "</optgroup>";
        }
        if (!listed) {   // no longer a ★ sensor: the stored choice stays
            html += "<optgroup label='"; appendEscaped(html, d.sensorInternalId); html += "'>";
            opt(d.sensorInternalId, d.field);
            html += "</optgroup>";
        }
        html += "</select></label>";
        // aggregation: the one in effect preselected (the value's default unless overridden; follows the value chosen above)
        snprintf(n, sizeof(n), "se%da", i);
        const Option aopts[SA_COUNT] = { { SA_MEAN, T(T_se_agg_mean) }, { SA_SUM, T(T_se_agg_sum) },
                                         { SA_MIN, T(T_se_agg_min) }, { SA_MAX, T(T_se_agg_max) } };
        fieldSelect(html, n, T(T_se_agg), d.used() ? seriesAgg(d) : SA_MEAN, aopts, SA_COUNT, T(T_se_agg_hint));
        html += "</details>";
    }
    addButton(html, "se", T_set_add_series);
    if (lim < SERIES_MAX) { html += "<p class='dim'>"; html += TF(T_se_limit_v3, String(lim), String(SERIES_MAX)); html += "</p>"; }
    html += "</section>";
}

// "Garten &middot; 900181A2" with a name, else the radio ID
String sensorWho(const LogicalSensor& e)
{
    char h[12]; snprintf(h, sizeof(h), "%08lX", (unsigned long)e.radioId);
    String w;
    if (e.displayName[0]) { appendEscaped(w, e.displayName); w += " &middot; "; }
    w += h;
    return w;
}

// The kind of a ★ sensor for the selects: "wireless, IT+" / "network, REST" (net_sensor.h).
// ri = its index in gRfSensors (-1 = not received: a radio sensor's family is then unknown).
String sensorKind(const LogicalSensor& e, int ri)
{
    const int ns = netSlotOfId(e.radioId);
    if (ns >= 0) return TF(T_set_kind_network, gCfg.net[ns].format == NET_FMT_TTN ? "TTN" : gCfg.net[ns].type == NET_REST ? "REST" : "MQTT");
    if (compSlotOfId(e.radioId) >= 0) return T(T_cs_kind);
    if (ri < 0) return T(T_set_kind_wireless);
    switch (gRfSensors[ri].proto) {
        case RF_PROTO_ITPLUS17: case RF_PROTO_ITPLUS9: return TF(T_set_kind_wireless_fam, "IT+");
        case RF_PROTO_FINEOFFSET: return TF(T_set_kind_wireless_fam, "Ecowitt");
        case RF_PROTO_DAVIS:      return TF(T_set_kind_wireless_fam, "Davis");
        case RF_PROTO_MQTT: case RF_PROTO_REST: case RF_PROTO_TTN: return TF(T_set_kind_network, rfProtoName(gRfSensors[ri].proto));
        default:                  return TF(T_set_kind_wireless_fam, "Bresser");
    }
}

// "&#9733;2 Garten &middot; 900181A2 (wireless, IT+)", not received: "(wireless, not received)"
String sensorOption(int k, const LogicalSensor& e)
{
    const int ri = rfSensorIndexForSlot(k);
    return TF(ri >= 0 ? T_set_wireless_slot : T_set_wireless_slot_not_received, String(k + 1), sensorWho(e), sensorKind(e, ri));
}

// The status page's text for srcDescribe(): "radio:17000008" -> "&#9733;1 Garten" (the ★ number and
// its name, else its ID); "board" / "none" as they are.
String srcSensorText(const char* d)
{
    if (strncmp(d, "radio:", 6)) return d;
    const uint32_t id = (uint32_t)strtoul(d + 6, nullptr, 16);
    const int k = lsFindByRadioId(gLogicalSensors, id);
    if (k < 0) return d + 6;
    String t = "&#9733;" + String(k + 1) + " ";
    if (gLogicalSensors.s[k].displayName[0]) appendEscaped(t, gLogicalSensors.s[k].displayName); else t += d + 6;
    return t;
}

// Settings -> Sensors -> Value sources -> Extra values (extra_values.h): one
// select per slot: Auto (shows what it picks now; not for indoor / humidity),
// the ★ sensors, indoor also the board, Off. A received sensor is offered only
// for the slots whose quantity it delivers; one not received now for every
// slot; the stored choice always (also when it is gone or no longer fits).
// DS18B20 probes as a temperature source: "ds1".."ds3" for the probes found
// now, and the stored one also when it is gone. option(value, text).
template <typename Opt>
void probeOptions(Opt&& option, const char* cur)
{
    static const TextId names[MAX_SENSORS_PER_BUS] = { T_se_f_ds1, T_se_f_ds2, T_se_f_ds3 };
    for (int p = 0; p < MAX_SENSORS_PER_BUS; p++) {
        char v[4] = { 'd', 's', (char)('1' + p), 0 };
        float t;
        const bool now = boardProbeTempC(p, t);
        if (!now && p >= bus1Count && strcmp(v, cur)) continue;
        String text;
        if (gCfg.probeName[p][0]) { appendEscaped(text, gCfg.probeName[p]); text += " &middot; DS18B20"; }
        else text = T(names[p]);
        if (now) text += " (" + String(temperatureForOutput(t, gCfg), 1) + "&deg;" + temperatureUnitLabel(gCfg) + ")";
        option(v, text);
    }
}

void renderExtraValues(HtmlOut& html, const Config& cfg)
{
    html += "<details id='extra'><summary>"; html += T(T_set_extra); html += "</summary>";
    html += "<div class='dim note'>"; html += hintMore(T_set_extra_note, T_set_extra_note_more); html += "</div>";
    static const char* const names[EV_COUNT] = { "xsrc0", "xsrc1", "xsrc2", "xsrc3", "xsrc4", "xsrc5", "xsrc6", "xsrc7", "xsrc8",
                                                 "xsrc9", "xsrc10", "xsrc11", "xsrc12" };
    for (int slot = 0; slot < EV_COUNT; slot++) {
        const int n = slot >= EV_SOIL1 && slot <= EV_SOIL4 ? slot - EV_SOIL1 + 1 :
                      slot >= EV_HUM1 && slot <= EV_HUM4   ? slot - EV_HUM1 + 1 :
                      slot >= EV_LEAF1 && slot <= EV_LEAF2 ? slot - EV_LEAF1 + 1 : 0;
        const String label = slot == EV_INDOOR ? String(T(T_set_extra_indoor)) :
                             slot <= EV_SOIL4  ? TF(T_set_extra_soil, String(n)) :
                             slot <= EV_HUM4   ? TF(T_set_extra_hum, String(n)) :
                             slot <= EV_LEAF2  ? TF(T_set_extra_leaf, String(n)) :
                             slot == EV_AIR    ? String(T(T_set_extra_air)) : String(T(T_set_extra_snow));
        const char* cur = cfg.extraSrc[slot];
        capture(names[slot], String(cur));
        labelStart(html, label.c_str(), nullptr);
        html += "<select name='"; html += names[slot]; formAttr(html); html += "'>";
        bool found = false;
        auto option = [&](const char* value, const String& text) {
            html += "<option value='"; html += value; html += "'";
            if (!strcmp(value, cur)) { html += " selected"; found = true; }
            html += ">"; html += text; html += "</option>";
        };
        bool inMine = false;
        if (extraHasAuto(slot)) {
            String now = T(T_set_extra_none);
            const int ri = extraResolve(slot);
            for (int k = 0; ri >= 0 && k < gLogicalSensors.count(); k++)
                if (rfSensorIndexForSlot(k) == ri) { now = TF(T_set_extra_star, String(k + 1), sensorWho(gLogicalSensors.s[k])); break; }
            option(EXTRA_AUTO, TF(T_set_extra_auto, now));
        }
        if (extraIsTempSlot(slot)) {   // the board: its air sensor (indoor), its DS18B20 probes (temperature)
            html += "<optgroup label='"; html += T(T_set_grp_board); html += "'>";
            if (slot == EV_INDOOR) option(EXTRA_BOARD, String(T(T_set_extra_board)));
            probeOptions(option, cur);
            html += "</optgroup>";
        }
        for (int k = 0; k < gLogicalSensors.count(); k++) {
            const LogicalSensor& e = gLogicalSensors.s[k];
            const int ri = rfSensorIndexForSlot(k);
            const bool chosen = !strcmp(e.internalId, cur);
            if (ri >= 0 && !chosen) {   // received: only when it delivers this quantity
                const RfSensorReading& r = gRfSensors[ri];
                const bool fits = slot == EV_INDOOR ? (r.hasTemp || r.hasHumidity) :
                                  slot <= EV_SOIL4  ? r.hasTemp :
                                  slot <= EV_HUM4   ? r.hasHumidity :
                                  slot <= EV_LEAF2  ? r.hasLeafWetness :
                                  slot == EV_AIR    ? (r.hasPm1 || r.hasPm25 || r.hasPm10) : r.hasDistance;
                if (!fits) continue;
            }
            if (!inMine) { html += "<optgroup label='"; html += T(T_set_grp_mine); html += "'>"; inMine = true; }
            option(e.internalId, sensorOption(k, e));
        }
        if (!cur[0]) found = true;   // Off
        if (!found) {   // a sensor no longer in the table
            if (!inMine) { html += "<optgroup label='"; html += T(T_set_grp_mine); html += "'>"; inMine = true; }
            option(cur, TF(T_set_wireless_slot_not_received, String("&ndash;"), String(cur), String(T(T_set_kind_wireless))));
        }
        if (inMine) html += "</optgroup>";
        option("", String(T(T_opt_off_not_reported)));
        html += "</select></label>";
    }
    String hint = T(T_set_extra_snow_zero_hint);
    unsigned mm;
    if (extraSnowDistanceNow(mm)) { hint += " &middot; "; hint += TF(T_set_extra_snow_now, String(mm)); }
    fieldText(html, "xsnz", T(T_set_extra_snow_zero), String(cfg.extraSnowZeroMm), 5, hint.c_str(), "number");
    html += "</details>";
}

// Further I2C sensors (i2c_extra.h): the ADS1115 inputs (name, unit, two
// points volts -> value) and the INA shunt. Expert option.
void renderI2cSection(HtmlOut& html)
{
    sectionStart(html, T(T_set_i2c), false, hintMore(T_set_i2c_note, T_set_i2c_note_more).c_str(), true, true, "i2c");
    fieldText(html, "inashunt", T(T_set_ina_shunt), String((int)gCfg.inaShuntMohm), 5, T(T_set_ina_shunt_hint), "number");
    char n[8];
    for (int ch = 0; ch < ADS_CHANNELS; ch++) {
        AinDef d;
        ainParse(gCfg.ain[ch], d);
        html += d.on() ? "<details class='card' open><summary>" : "<details class='card fr' data-g='ain'><summary>";
        html += TF(T_set_ain_input, String(ch + 1)); html += " &middot; ";
        if (d.on()) { appendEscaped(html, d.name); html += " &middot; {ain"; html += (unsigned)(ch + 1); html += '}'; }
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
    addButton(html, "ain", T_set_add_ain);
    html += "</section>";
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
    static const TextId srcText[AS_COUNT] = { T_al_src_off, T_al_src_temp, T_al_src_feels, T_al_src_hum, T_al_src_dew,
        T_al_src_qnh, T_al_src_ptend, T_al_src_wind, T_al_src_gust, T_al_src_rainrate, T_al_src_rainday, T_al_src_rain1h,
        T_al_src_uv, T_al_src_frost, T_al_src_fog, T_al_src_sultry, T_al_src_rf };
    static const TextId rfText[AF_COUNT] = { T_al_rf_temp, T_al_rf_hum, T_al_rf_wind, T_al_rf_gust, T_al_rf_uv, T_al_rf_lux,
        T_al_rf_leak, T_al_rf_lightning, T_al_rf_moisture, T_al_rf_co2, T_al_rf_pm25, T_al_rf_silent, T_al_rf_battery,
        T_al_rf_reception };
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

    sectionStart(html, T(T_al_rules), false, hintMore(T_al_rules_note, T_al_rules_note_more).c_str(), false, true, "rules");
    Option srcOpts[AS_COUNT];
    for (int k = 0; k < AS_COUNT; k++) srcOpts[k] = { k, T(srcText[k]) };
    Option rfOpts[AF_COUNT];
    for (int k = 0; k < AF_COUNT; k++) rfOpts[k] = { k, T(rfText[k]) };
    const Option cmpOpts[] = { { 1, T(T_al_above) }, { 0, T(T_al_below) } };
    const Option prioOpts[] = { { 1, "1" }, { 2, "2" }, { 3, "3" }, { 4, "4" }, { 5, T(T_al_prio5) } };
    char n[16];
    for (int i = 0; i < ALARM_RULES; i++) {
        const AlarmRule& r = rules[i];
        const PhKind k = alarmKind(r);
        const char* unit = alarmUnitLabel(k, r.src, r.rfField, gCfg);
        html += r.src == AS_OFF ? "<details class='al card fr' data-g='al'><summary>" : "<details class='al card'><summary>";
        html += String(i + 1); html += " &middot; ";
        if (r.src == AS_OFF) { html += "<span class='dim'>"; html += T(T_al_free); html += "</span>"; }
        else {
            appendEscaped(html, r.name[0] ? r.name : T(srcText[r.src]));
            html += st[i].active ? " &middot; <b class='warnt'>&#9888; " : " &middot; <span class='dim'>";
            html += T(st[i].active ? T_al_state_active : (r.enabled ? T_al_state_ok : T_al_state_off));
            html += st[i].active ? "</b>" : "</span>";
        }
        html += "</summary>";
        auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "a%d_%s", i, x); return (const char*)n; };
        // dependent fields (DepScope): a free slot shows only "Monitor"; sensor fields only for
        // "Wireless sensor …"; thresholds not for yes/no values (warnings, leak, battery low)
        char dUsed[24], dRf[24], dNum[96];
        snprintf(dUsed, sizeof(dUsed), "a%d_src!=0", i);
        snprintf(dRf, sizeof(dRf), "a%d_src=%d", i, AS_RF);
        snprintf(dNum, sizeof(dNum), "a%d_src!=0|%d|%d|%d|%d,a%d_src=%d&a%d_rff!=%d|%d", i, AS_FROST, AS_FOG, AS_SULTRY, AS_RF,
                 i, AS_RF, i, AF_LEAK, AF_BATTERY_LOW);
        fieldCheck (html, nm("en"),   T(T_al_enabled), r.enabled);
        fieldSelect(html, nm("src"),  T(T_al_value), r.src, srcOpts, AS_COUNT);
        DepScope usedDep(dUsed);
        fieldText  (html, nm("name"), T(T_al_name), r.name, sizeof(r.name) - 1);
        {   // the ★ sensors (logical sensors by internal ID, lsensors.h - only those
            // can be watched), plus the rule's own if no longer in the table
            DepScope rfDep(dRf);
            capture(nm("rfsel"), String(r.sensorInternalId));
            labelStart(html, T(T_al_sensor_id), nullptr);
            html += "<select name='"; html += nm("rfsel"); formAttr(html); html += "' class='alsel' data-rule='"; html += i; html += "'>";
            html += "<option value=''>&ndash;</option>";
            bool listed = !r.sensorInternalId[0];
            for (int k = 0; k < gLogicalSensors.count(); k++) {
                const LogicalSensor& e = gLogicalSensors.s[k];
                const int ri = rfSensorIndexForSlot(k);
                const RfSensorReading* sr = ri >= 0 ? &gRfSensors[ri] : nullptr;
                char hex[12];
                snprintf(hex, sizeof(hex), "%08lX", (unsigned long)e.radioId);
                html += "<option value='"; html += e.internalId; html += "'";
                if (!strcmp(e.internalId, r.sensorInternalId)) { html += " selected"; listed = true; }
                html += ">";
                if (e.displayName[0]) appendEscaped(html, e.displayName); else html += sr ? rfKindText(*sr) : String(e.customId);
                uint32_t eco;
                html += " &middot; ";
                if (sr && sr->proto == RF_PROTO_FINEOFFSET && rfEcowittId(e.radioId, eco)) { char ec[8]; snprintf(ec, sizeof(ec), "%lX", (unsigned long)eco); html += ec; }
                else html += hex;
                html += "</option>";
            }
            if (!listed) { html += "<option value='"; html += r.sensorInternalId; html += "' selected>"; html += r.sensorInternalId; html += "</option>"; }
            html += "</select></label>";
        }
        {
            DepScope rfDep(dRf);
            fieldSelect(html, nm("rff"),  T(T_al_sensor_value), r.rfField, rfOpts, AF_COUNT);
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
    }
    addButton(html, "al", T_set_add_rule);
    {   // which measurements each known sensor provides (filters the "Measurement" list; silent / battery: always)
        html += "<script>var ALCAP={";
        bool first = true;
        for (int k = 0; k < gLogicalSensors.count(); k++) {   // by internal ID (the select's values); received ★ sensors only
            const int ri = rfSensorIndexForSlot(k);
            if (ri < 0) continue;
            const RfSensorReading& x = gRfSensors[ri];
            html += first ? "'" : ",'"; first = false;
            html += gLogicalSensors.s[k].internalId; html += "':[";
            const bool has[AF_COUNT] = { x.hasTemp, x.hasHumidity, x.hasWind, x.hasWind, x.hasUv, x.hasLight, x.hasLeak, x.hasLightning,
                                         x.hasMoisture, x.hasCo2, x.hasPm25, true, true, !rfNoRadio(x.proto) };
            bool f2 = true;
            for (int k = 0; k < AF_COUNT; k++) if (has[k]) { if (!f2) html += ","; html += k; f2 = false; }
            html += "]";
        }
        html += "};document.addEventListener('DOMContentLoaded',function(){document.querySelectorAll('select.alsel').forEach(function(s){"
                "var f=document.querySelector('[name=\"a'+s.getAttribute('data-rule')+'_rff\"]');"
                "function upd(){var c=ALCAP[s.value];if(!f)return;for(var o of f.options)o.hidden=!!c&&c.indexOf(+o.value)<0;}"
                "s.addEventListener('change',upd);upd();});});</script>";
    }
    const Option tplOpts[] = { { -1, "&ndash;" }, { 0, T(T_al_src_frost) }, { 1, T(T_al_src_fog) }, { 2, T(T_al_src_sultry) },
                               { 3, T(T_al_tpl_storm) }, { 4, T(T_al_tpl_rain) } };
    fieldSelect(html, "altpl", T(T_al_tpl), -1, tplOpts, 6, T(T_al_tpl_hint));
    html += "</section>";

    sectionStart(html, T(T_al_channels), false, T(T_al_channels_note), false, true, "channels");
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
    sectionStart(html, T(T_cu_title), false, hintMore(T_cu_note, T_cu_note_more).c_str(), false, true, "uploads");
    placeholderBox(html, "upload", "^cu\\d(url|body)$");   // above the first upload
    const Option methods[] = { { CU_GET, "GET" }, { CU_POST, "POST" }, { CU_ECOWITT, T(T_cu_ecowitt) } };
    char n[12];
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        auto nm = [&n, i](const char* x) { snprintf(n, sizeof(n), "cu%d%s", i, x); return (const char*)n; };
        html += u[i].url[0] ? "<div class='slot'>" : "<div class='slot fr' data-g='cu'>";
        fieldText  (html, nm("url"),  TF(T_cu_url, String(i + 1)).c_str(), phShow(u[i].url), sizeof(u[i].url) - 1, T(T_cu_url_hint));
        fieldSelect(html, nm("post"), T(T_al_wh_method), u[i].post, methods, 3, i == 0 ? T(T_cu_ecowitt_hint) : nullptr);
        char dPost[16];
        snprintf(dPost, sizeof(dPost), "cu%dpost=1", i);
        { DepScope dep(dPost); fieldText(html, nm("body"), T(T_cu_body), phShow(u[i].body), sizeof(u[i].body) - 1, T(T_al_wh_body_hint)); }
        fieldText  (html, nm("int"),  T(T_cu_int), String(u[i].intervalSec), 4, "60&ndash;3600", "number");
        html += "</div>";
    }
    addButton(html, "cu", T_set_add_upload);
    html += "</section>";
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

void renderSettings(const String& message, bool isError, int httpCode)
{
    std::unique_ptr<Config> lockedBuf = lockedConfigCopy();
    if (!lockedBuf) { server.send(503, "text/plain", "low memory"); return; }
    const Config& locked = *lockedBuf;
    const Option unitSystems[] = { { 0, T(T_opt_metric_c_mm_hpa) }, { 1, T(T_opt_imperial_f_in_inhg_mph) } };
    const Option windUnits[]  = { { 1, "m/s" }, { 0, "km/h" } };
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
    if (wifiChangeBusy()) {
        html += "<div class='banner okb'>"; html += T(T_set_testing_wifi); html += "</div>";
    } else {
        const WifiChangeOutcome wr = wifiChangeResult();
        if (wr.kind != WIFI_CHG_NONE) {
            String ssid, extra;
            appendEscaped(ssid, wr.ssid);
            appendEscaped(extra, wr.extra);
            static const TextId texts[] = { T_set_wifi_chg_stored, T_set_wifi_chg_aborted, T_set_wifi_chg_switched,
                                            T_set_wifi_chg_unreachable, T_set_wifi_chg_no_net };
            const bool bad = wr.kind == WIFI_CHG_ABORTED || wr.kind >= WIFI_CHG_FAIL_UNREACHABLE;
            html += "<div class='banner "; html += bad ? "badb" : "okb"; html += "'>";
            html += TF(texts[wr.kind - 1], ssid, extra); html += "</div>";
        }
    }
    // Tabs: one form (POST /api/settings only changes the fields it gets, all
    // tabs are posted together by Save); without JavaScript every tab is shown.
    // "Show advanced options": a CSS checkbox (works without JS), remembered in
    // localStorage by the script at the end.
    html += "<input type='checkbox' id='advtgl' class='advtgl'><label class='advlbl' for='advtgl'><span>";
    html += T(T_set_show_advanced); html += "<small>"; html += T(T_set_advanced_hint); html += "</small></span></label>";
    html += "<div class='tabs'>";
    const struct { const char* id; TextId t; } tabs[] = {   // hook: a new tab = one entry here and in the script ids
        { "basics", T_set_tab_basics }, { "sensors", T_set_tab_sensors }, { "values", T_set_tab_values }, { "outputs", T_set_tab_outputs }, { "alarms", T_set_tab_alarms },
        { "display", T_set_tab_display }, { "system", T_set_tab_system } };
    for (auto& t : tabs) { html += "<a href='#"; html += t.id; html += "'>"; html += T(t.t); html += "</a>"; }
    html += "</div>";
    html += "<form method='POST' action='/api/settings' id='sform'><input type='hidden' name='form' value='1'>"
            // the default button (Enter in a text field): Save, not the first arrow of the sensor table
            "<button type='submit' tabindex='-1' aria-hidden='true' style='position:absolute;left:-9999px'>";
    html += T(T_set_save); html += "</button>";

    // ======== Basics ========
    html += "<div class='tab' id='basics'>";
    sectionStart(html, T(T_set_language), false);
    {
        const Option langs[] = { { 0, T(T_set_lang_auto) }, { 1, "English" }, { 2, "Deutsch" }, { 3, "Fran&ccedil;ais" },
                                 { 4, "Espa&ntilde;ol" }, { 5, "Portugu&ecirc;s" } };
        fieldSelect(html, "uilang", T(T_set_language), gCfg.uiLang, langs, sizeof(langs) / sizeof(langs[0]), T(T_set_language_hint));
    }
    html += "</section>";

    sectionStart(html, T(T_set_device), true);
    fieldText  (html, "devname",    T(T_set_device_name), gCfg.deviceName, sizeof(gCfg.deviceName) - 1, T(T_set_wi_fi_mdns_hostname_sanitised));
    html += "</section>";

    sectionStart(html, T(T_set_location), false, hintMore(T_set_altitude_for_the_sea_level, T_set_altitude_for_the_sea_level_more).c_str());
    fieldText  (html, "altitude",  T(T_set_altitude_above_sea_level_m), String(gCfg.altitudeM), 5, T(T_set_0_4000_for_sea_level), "number");
    fieldText  (html, "lat", T(T_set_latitude), locked.latitude, sizeof(locked.latitude) - 1, T(T_set_decimal_degrees_e_g_47));
    fieldText  (html, "lon", T(T_set_longitude), locked.longitude, sizeof(locked.longitude) - 1, T(T_set_decimal_degrees_e_g_11));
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
    fieldTimeZone(html, "tz", locked.timeZone, sizeof(locked.timeZone) - 1, T(T_set_central_europe_cet_1cest_m3));
    fieldText(html, "ntp", T(T_set_ntp_server), locked.ntpServer, sizeof(locked.ntpServer) - 1);
    html += "</section>";

    sectionStart(html, T(T_set_units), false, T(T_set_device_wide_also_affects_mqtt));
    fieldSelect(html, "unitsys",  T(T_set_unit_system), gCfg.unitSystem, OPTS(unitSystems));
    fieldSelect(html, "windunit", T(T_set_wind_speed_unit_metric_only), gCfg.windUnitMs, OPTS(windUnits));
    html += "</section>";


    sectionStart(html, T(T_set_web_access), false);
    fieldSecret  (html, "webadminpw", T(T_set_admin_password), true, false, sizeof(gCfg.webAdminPass) - 1, T(T_set_user_name_admin));
    html += "</section>";

    html += "</div>";

    // ======== Sensors ========
    html += "<div class='tab' id='sensors'>";
    sectionStart(html, T(T_set_wireless_receiver), false, nullptr, false, true, "receiver");
    {
        const Option bands[] = { { RF_BAND_EU868, T(T_set_rf_band_eu) }, { RF_BAND_US915, T(T_set_rf_band_us) } };
        fieldSelect(html, "rfband", T(T_set_rf_band), gCfg.rfBand, bands, 2, hintMore(T_set_rf_band_hint, T_set_rf_band_hint_more).c_str());
    }
    fieldCheck (html, "rfen",      T(T_set_wireless_sensors_868_mhz), gCfg.rfEn,
                hintMore(T_set_bresser_tfa_lacrosse_it_or, T_set_bresser_tfa_lacrosse_it_or_more).c_str());
    {
        // the last entry shows a bit mask set by downlink / MQTT that has no own
        // entry, so saving the form keeps it
        static char customText[48];
        static Option rfProtos[RF_TYPE_COUNT + 1];
        size_t count = 0;   // only the types the band offers (rf_band.h: US 915 MHz = Auto, Fine Offset)
        for (size_t i = 0; i < RF_TYPE_COUNT; i++)
            if (rfBandProtoAllowed(gCfg.rfBand, RF_TYPES[i].value)) rfProtos[count++] = { RF_TYPES[i].value, T(RF_TYPES[i].text) };
        int cur = gCfg.rfProto;
        bool listed = false;
        for (size_t i = 0; i < count; i++) listed |= rfProtos[i].value == cur;
        if (!listed && rfBandProtoAllowed(gCfg.rfBand, cur)) {
            strlcpy(customText, TF(T_set_other_combination, String(cur)).c_str(), sizeof(customText));
            rfProtos[count] = { cur, customText };
            count++;
        } else if (!listed) {
            cur = RF_PROTO_AUTO;
        }
        fieldSelect(html, "rfproto", T(T_set_wireless_sensor_type), cur, rfProtos, count,
                    (rfBandUs(gCfg.rfBand) ? hintMore(T_set_auto_us_hint, T_set_auto_us_hint_more)
                                                 : hintMore(T_set_auto_listens_to_bresser_it, T_set_auto_listens_to_bresser_it_more)).c_str());
    }
    fieldCheck (html, "rfonly", T(T_set_only_my_sensors), gCfg.rfOnlyMine,
                hintMore(T_set_on_only_the_sensors_marked, T_set_on_only_the_sensors_marked_more).c_str());
    advField = true;
    fieldText  (html, "rfignore", T(T_set_hidden_ids_as_text), gCfg.rfIgnore, sizeof(gCfg.rfIgnore) - 1,
                T(T_set_hex_comma_separated_max_322));
    fieldText  (html, "rfnames",  T(T_set_names_as_text), gCfg.rfNames, sizeof(gCfg.rfNames) - 1, T(T_set_names_as_text_hint));
    fieldText  (html, "rfminrssi", T(T_set_rf_minrssi_as_text), gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi) - 1, hintMore(T_set_rf_minrssi_as_text_hint, T_set_rf_minrssi_as_text_hint_more).c_str());
    advField = false;
    html += "</section>";
    addRfSensorTable(html);
    // Live table: every 5 s new sensors are appended and the signal / values
    // of the listed ones refreshed (GET /api/settings/rfsensors). Cells with
    // a field are never replaced, so a name being typed or a changed state
    // stays as it is; sensors that went silent stay until the page is reloaded.
    // Only while the Sensors tab is shown and no firmware upload runs (no
    // extra requests while the node writes flash).
    html += "<script>(function(){var T=document.querySelector('table.rft');if(!T||!window.fetch||!window.DOMParser)return;"
            "function k(tr){var i=tr.querySelector('input[name^=\"rfname_\"]');return i?i.name:null;}"
            "function upd(){if(document.hidden||!T.offsetParent||window.wnBusy)return;fetch('/api/settings/rfsensors',{cache:'no-store'})"
            ".then(function(r){return r.ok?r.text():null;}).then(function(h){if(!h)return;"
            "var N=new DOMParser().parseFromString(h,'text/html').querySelector('table.rft');if(!N)return;"
            "var o={};Array.prototype.forEach.call(T.rows,function(tr){var x=k(tr);if(x)o[x]=tr;});"
            "Array.prototype.forEach.call(N.rows,function(tr){var x=k(tr);if(!x)return;var e=o[x];"
            "if(!e){(T.tBodies[0]||T).appendChild(document.importNode(tr,true));var n=document.getElementById('rfnone');if(n)n.remove();return;}"
            "for(var c=0;c<tr.cells.length&&c<e.cells.length;c++)if(!e.cells[c].querySelector('input,select,button'))e.cells[c].innerHTML=tr.cells[c].innerHTML;"
            "});}).catch(function(){});}"
            "setInterval(upd,5000);})();</script>";
    renderBoardSensors(html);
    renderNetworkSensors(html);
    renderComputedSensors(html);
    renderI2cSection(html);

    if (!boardPcbFull()) {   // GNSS connector: not on the V4 Full (heltec_board.h)
        sectionStart(html, T(T_set_gnss), true, hintMore(T_set_gnss_note, T_set_gnss_note_more).c_str(), false, true, "gnss");
        fieldCheck(html, "gnssen", T(T_set_gnss_en), gCfg.gnssEn);
        {
            DepScope dep("gnssen=1");
            const Option bauds[] = { { 0, T(T_set_gnss_baud_auto) }, { 9600, "9600" }, { 38400, "38400" }, { 115200, "115200" } };
            fieldSelect(html, "gnssbaud", T(T_set_gnss_baud), gCfg.gnssBaud, OPTS(bauds));
            fieldCheck(html, "gnsstime", T(T_set_gnss_time), gCfg.gnssTime, T(T_set_gnss_time_hint));
            fieldCheck(html, "gnssloc",  T(T_set_gnss_loc),  gCfg.gnssLoc != 0, T(T_set_gnss_loc_hint));
        }
        html += "</section>";
    }

    if (ioFull()) {
        sectionStart(html, T(T_set_inputs_outputs_v4_full), false,
                     hintMore(T_set_heater_max_3_a_and, T_set_heater_max_3_a_and_more).c_str(), false, true, "io");
        fieldCheck (html, "auxainen",    T(T_set_aux_analog_input_gpio4), gCfg.auxAinEn);
        advField = true;
        fieldText  (html, "auxainscale", T(T_set_aux_analog_scale), String(gCfg.auxAinScale, 3), 8,
                    hintMore(T_set_v_at_terminal_per_v, T_set_v_at_terminal_per_v_more).c_str(), "number");
        advField = false;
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
        advField = true;
        fieldText  (html, "tachoppr",    T(T_set_tacho_pulses_per_revolution), String(gCfg.tachoPpr), 1, T(T_set_pc_fans_2), "number");
        advField = false;
        fieldCheck (html, "vedirecten",  T(T_set_victron_ve_direct), gCfg.veDirectEn, T(T_set_j14_j15_isolated));
        fieldText  (html, "outminbatt",  T(T_set_heater_fan_minimum_battery_voltage), String(gCfg.outMinBattDv / 10.0f, 1), 5,
                    T(T_set_0_no_limit_otherwise_missing), "number");
        fieldCheck (html, "uven",        T(T_set_uv_sensor_gpio3), gCfg.uvEn,
                    T(T_set_raw_sensor_voltage_is_reported));
        advField = true;
        fieldText  (html, "uvscale",     T(T_set_uv_divider_scale), String(gCfg.uvAinScale, 5), 10,
                    T(T_set_terminal_v_per_adc_v), "number");
        advField = false;
        fieldCheck (html, "uvindexen",   T(T_set_publish_calculated_uv_index), gCfg.uvIndexEn);
        fieldText  (html, "uvslope",     T(T_set_uv_index_slope_index_v), String(gCfg.uvIndexSlope, 3), 10,
                    T(T_set_linear_calibration_valid_range_0), "number");
        fieldText  (html, "uvoffset",    T(T_set_uv_index_offset), String(gCfg.uvIndexOffset, 3), 10,
                    T(T_set_linear_calibration_valid_range_10), "number");
        fieldCheck (html, "uvcal",       T(T_set_calibration_explicitly_verified), gCfg.uvCalibrated,
                    T(T_set_index_remains_omitted_until_this));
        html += "</section>";
    }

    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) {
        const Option dvIds[] = { { 0, T(T_opt_0_the_first_transmitter_heard) }, { 1, "1" }, { 2, "2" }, { 3, "3" }, { 4, "4" },
                                        { 5, "5" }, { 6, "6" }, { 7, "7" }, { 8, "8" } };
        const Option dvModels[]  = { { 0, T(T_opt_vantage_pro2_6332_potentiometer_vane) }, { 1, T(T_opt_vantage_vue_hall_vane) } };
        const Option dvBuckets[] = { { 0, T(T_opt_0_2_mm_eu) }, { 1, T(T_opt_0_01_in_0_254) } };
        const Option dvTables[]  = { { 0, T(T_opt_measured_2026_868_0589_2993) },
                                            { 1, T(T_opt_classic_davisrfm69_868_0667_2971) } };
        const Option dvBws[]     = { { 586, "58.6 kHz" }, { 782, "78.2 kHz" }, { 938, T(T_opt_93_8_khz_default) },
                                            { 1173, "117.3 kHz" }, { 1562, "156.2 kHz" }, { 2343, "234.3 kHz" } };
        const Option dvChs[]     = { { 0, "ch0" }, { 1, "ch1" }, { 2, "ch2" }, { 3, "ch3" }, { 4, "ch4" } };
        sectionStart(html, T(T_set_davis_diagnostics), false,
                     hintMore(T_set_experimental_all_fields_apply_at, T_set_experimental_all_fields_apply_at_more).c_str(), true, true, "davis");
        fieldSelect(html, "dvid",     T(T_set_transmitter_id), gCfg.davisTxId, OPTS(dvIds),
                    T(T_set_dip_switch_setting_of_the));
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
        fieldSelect(html, "dvrawch",  T(T_set_raw_capture_channel), gCfg.davisRawCh, OPTS(dvChs));
        html += "</section>";
    }

    html += "</div>";

    // ======== Values (what is made of the sensors) ========
    html += "<div class='tab' id='values'>";
    sectionStart(html, T(T_set_value_sources), false, hintMore(T_set_value_sources_note, T_set_value_sources_note_more).c_str(), false, true, "valuesrc");
    {
        // value sources (sources.h): one select per group; the ★ sensors (logical
        // sensors, lsensors.h - only those can be a source) with their name and
        // radio ID. The option value is the internal ID, so a save never moves a
        // source to the sensor that happens to have the same number now.
        struct SrcOpt { String value, text; int group; };   // group: 0 none (Auto, Off), 1 Board, 2 My sensors
        std::vector<SrcOpt> srcOpts;
        srcOpts.reserve(LS_MAX + 3 + SG_COUNT);
        // "Garten - 900181A2" with a name, else the radio ID
        auto offered = [&](const String& v) { for (const auto& o : srcOpts) if (o.value == v) return true; return false; };
        srcOpts.push_back({ String((int)SRC_AUTO),  String(T(T_opt_auto_board_first_then_wireless)), 0 });
        srcOpts.push_back({ String((int)SRC_BOARD), String(T(T_opt_board_sensor)), 1 });
        for (int k = 0; k < gLogicalSensors.count() && k < SRC_RF_SLOTS_MAX; k++) {
            const LogicalSensor& e = gLogicalSensors.s[k];
            srcOpts.push_back({ String(e.internalId), sensorOption(k, e), 2 });
        }
        for (int g = 0; g <= SG_COUNT; g++) {   // chosen, but no ★ sensor now (removed, or a number set by parameter); SG_COUNT: humidity
            char v[12];
            if (g < SG_COUNT) srcFormValue((SrcGroup)g, v, sizeof(v)); else srcHumFormValue(v, sizeof(v));
            const uint8_t sel = g < SG_COUNT ? gCfg.srcSel[g] : gCfg.humSel;
            if (srcSelSlot(sel) < 0 || offered(v)) continue;
            srcOpts.push_back({ String(v), lsIsInternalId(v) ? TF(T_set_wireless_slot_not_received, String("&ndash;"), String(v), String(T(T_set_kind_wireless)))
                                                             : TF(T_set_wireless_slot_empty, String(srcSelSlot(sel) + 1)), 2 });
        }
        srcOpts.push_back({ String((int)SRC_OFF), String(T(T_opt_off_not_reported)), 0 });
        static const char* const names[SG_COUNT]  = { "srcair", "srcwind", "srcrain", "srcuv", "srclight", "srcpress" };
        const char* const labels[SG_COUNT] = { T(T_set_src_temp), T(T_set_source_wind),
                                                      T(T_set_source_rain), T(T_set_source_uv), T(T_set_source_light), T(T_opt_source_pressure) };
        // the temperature may also come from a DS18B20 probe (board group, after
        // the board's air sensor; value SRC_DS1 + slot)
        std::vector<SrcOpt> probeOpts;
        {
            char cur[12]; srcFormValue(SG_AIR, cur, sizeof(cur));
            const int curProbe = srcSelProbe(atoi(cur));
            char curDs[4] = "";
            if (curProbe >= 0) snprintf(curDs, sizeof(curDs), "ds%d", curProbe + 1);
            probeOptions([&](const char* v, const String& text) { probeOpts.push_back({ String(SRC_DS1 + (v[2] - '1')), text, 1 }); }, curDs);
        }
        // one select: the options of srcOpts (plus the probes for the temperature,
        // "same as the temperature" first for the humidity)
        auto sourceSelect = [&](const char* name, const char* label, const String& hint, const char* cur, bool probes, bool same) {
            capture(name, String(cur));
            labelStart(html, label, hint.length() ? hint.c_str() : nullptr);
            html += "<select name='"; html += name; formAttr(html); html += "'>";
            auto option = [&](const SrcOpt& o) {
                html += "<option value='"; html += o.value; html += "'";
                if (o.value == cur) html += " selected";
                html += ">"; html += o.text; html += "</option>";
            };
            if (same) option({ String((int)SRC_SAME), String(T(T_set_src_hum_same)), 0 });
            int grp = 0;
            for (size_t i = 0; i < srcOpts.size(); i++) {
                const SrcOpt& o = srcOpts[i];
                if (o.group != grp) {   // Auto, then Board, My sensors (★), then Off
                    if (grp == 1 && probes) for (const auto& p : probeOpts) option(p);
                    if (grp) html += "</optgroup>";
                    if (o.group) { html += "<optgroup label='"; html += T(o.group == 1 ? T_set_grp_board : T_set_grp_mine); html += "'>"; }
                    grp = o.group;
                }
                option(o);
            }
            if (grp) html += "</optgroup>";
            html += "</select></label>";
        };
        for (int g = 0; g < SG_COUNT; g++) {
            const String hint = g == SG_AIR   ? hintMore(T_set_used_for_lorawan_mqtt_weather, T_set_used_for_lorawan_mqtt_weather_more) :
                                g == SG_PRESS ? hintMore(T_set_station_pressure_bme280_or_a, T_set_station_pressure_bme280_or_a_more) :
                                g == SG_LIGHT ? String(T(T_set_light_source_hint)) :
                                g == SG_RAIN  ? String(T(T_set_switching_keeps_the_rain_totals)) : String();
            char cur[12]; srcFormValue((SrcGroup)g, cur, sizeof(cur));
            sourceSelect(names[g], labels[g], hint, cur, g == SG_AIR, false);
            if (g == SG_AIR) {   // the humidity right below the temperature
                char hcur[12]; srcHumFormValue(hcur, sizeof(hcur));
                sourceSelect("srchum", T(T_set_src_hum), String(T(T_set_src_hum_hint)), hcur, false, true);
            }
        }
    }
    renderExtraValues(html, gCfg);
    html += "</section>";
    renderSeriesSection(html);
    sectionStart(html, T(T_set_measurement), false, nullptr, false, true, "measurement");
    fieldText  (html, "measuresec", T(T_set_measure_cycle), String(gCfg.measureSec), 3, hintMore(T_set_measure_cycle_hint, T_set_measure_cycle_hint_more).c_str(), "number");
    fieldSelect(html, "samplesec", T(T_set_wind_sample_interval), windSampleSecNormalized(gCfg.sampleSec), OPTS(windSamples),
                T(T_set_gust_highest_3_s_mean));
    if (boardPcbAllowed()) {
        fieldCheck (html, "winden",    T(T_set_wind_sensor_board), gCfg.windEn, T(T_set_davis_anemometer_vane_on_the));
        fieldCheck (html, "rainen",    T(T_set_rain_sensor_board), gCfg.rainEn, T(T_set_davis_rain_gauge_on_the));
    }   // without a PCB (wireless build) the board inputs are not offered at all; the stored values stay untouched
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
        const Option sunOpts[] = { { 0, T(T_set_sun_lux) }, { 1, T(T_set_sun_radiation) } };
        fieldSelect(html, "sunmethod", T(T_set_sun_method), gCfg.sunMethod, OPTS(sunOpts), hintMore(T_set_sun_method_hint, T_set_sun_method_hint_more).c_str());
    }
    html += "</section>";

    sectionStart(html, T(T_set_sensor_calibration), false, boardPcbAllowed() ? T(T_set_defaults_match_the_davis_6410) : nullptr, false, true, "calibration");
    if (boardPcbAllowed()) {   // the board's Davis inputs only (a field that is not rendered is not posted: the save keeps the stored value)
        fieldText  (html, "rainmmtip",  T(T_set_rain_per_tip_mm), String(gCfg.rainMmPerTip, 4), 10, T(T_set_davis_0_2), "number");
        fieldText  (html, "windmspp",   T(T_set_wind_speed_per_pulse_s), String(gCfg.windMsPerPps, 5), 10, T(T_set_davis_1_00584), "number");
        fieldText  (html, "windoff",    T(T_set_wind_direction_offset), String(gCfg.windDirOffsetDeg), 4, T(T_set_180_to_180_added_to), "number");
    }
    // main values (calibration.h): after the value source, board and wireless alike
    fieldText  (html, "caltemp",    T(T_set_cal_temp), String(gCfg.calTempDc / 10.0f, 1), 6, T(T_set_cal_temp_hint), "number");
    fieldText  (html, "calhum",     T(T_set_cal_hum), String(gCfg.calHumDpct / 10.0f, 1), 6, T(T_set_cal_hum_hint), "number");
    fieldText  (html, "calpress",   T(T_set_cal_press), String(gCfg.calPressDhpa / 10.0f, 1), 6, T(T_set_cal_press_hint), "number");
    {   // sea-level pressure: QNH or QFF (sources.cpp)
        const Option redOpts[] = { { 0, T(T_set_press_red_qnh) }, { 1, T(T_set_press_red_qff) } };
        fieldSelect(html, "pressred", T(T_set_press_red), gCfg.pressReduction, OPTS(redOpts), hintMore(T_set_press_red_hint, T_set_press_red_hint_more).c_str());
    }
    fieldText  (html, "calrain",    T(T_set_cal_rain), String(gCfg.calRainPermil / 1000.0f, 3), 6, T(T_set_cal_factor_hint), "number");
    fieldText  (html, "calwind",    T(T_set_cal_wind), String(gCfg.calWindPermil / 1000.0f, 3), 6, T(T_set_cal_factor_hint), "number");
    {
        constexpr size_t RFC_LEN = 2400;   // the text form with gains is longer than the stored one; heap while rendering
        std::unique_ptr<char[]> rfc(new (std::nothrow) char[RFC_LEN]);
        if (rfc) {
            rfCalFormatText(gCfg.rfCal, rfc.get(), RFC_LEN);
            advField = true;   // the sensor table's Correction fields are the everyday way; this text is the expert / bulk form
            fieldText(html, "rfcal", T(T_set_cal_rf), rfc.get(), RFC_LEN - 1, hintMoreText(String(T(T_set_cal_rf_hint)) + " " + T(T_set_cal_rf_note),
                                                   String(T(T_set_cal_rf_hint_more)) + " " + T(T_set_cal_rf_note_more)).c_str());
            advField = false;
        }
    }
    if (boardPcbAllowed()) {
        fieldSelect(html, "winddirtyp", T(T_set_wind_direction_sensor), gCfg.windDirSensorType, OPTS(dirTypes));
        // the portal's guided wizard (portal_pages.h): only with a vane input
        String v = gCfg.windDirCalCount ? TF(T_cal_n_positions, String(gCfg.windDirCalCount)) : String(T(T_set_not_calibrated));
        v = "<span class='dim'>" + v + "</span> <a class='btn' href='/calibrate'>" + T(T_set_cal_wizard_open) + "</a>";
        fieldReadonly(html, T(T_set_calibration_table), v, hintMore(T_set_cal_wizard_hint, T_set_cal_wizard_hint_more).c_str());
    }
    html += "</section>";

    html += "</div>";

    // ======== Outputs ========
    html += "<div class='tab' id='outputs'>";
    sectionStart(html, T(T_set_mqtt_home_assistant), true);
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
    html += "</textarea></label></section>";


    sectionStart(html, T(T_set_weather_networks), false,
                 hintMore(T_set_direct_uploads_over_wifi_each, T_set_direct_uploads_over_wifi_each_more).c_str());
    fieldText  (html, "awkuser", T(T_set_awekas_user_name), locked.awekasUser, sizeof(locked.awekasUser) - 1);
    { DepScope dep("awkuser!=");
    fieldSecret(html, "awkpass", T(T_set_awekas_password), locked.awekasPass[0], true, sizeof(locked.awekasPass) - 1);
    fieldText  (html, "awkint",  T(T_set_awekas_interval_s), String(locked.awekasIntervalSec), 4, "300&ndash;3600", "number");
    }
    html += "<p class='dim' data-dep='awkuser!='>"; html += T(T_set_awekas_extra_hint); html += "</p>";
    fieldText  (html, "wuid",    T(T_set_weather_underground_station_id), locked.wuStationId, sizeof(locked.wuStationId) - 1);
    { DepScope dep("wuid!=");
    fieldSecret(html, "wukey",   T(T_set_weather_underground_station_key), locked.wuStationKey[0], true, sizeof(locked.wuStationKey) - 1);
    fieldText  (html, "wuint",   T(T_set_weather_underground_interval_s), String(locked.wuIntervalSec), 4, "60&ndash;3600", "number");
    }
    fieldText  (html, "wcid",    T(T_set_weathercloud_id), locked.wcloudId, sizeof(locked.wcloudId) - 1);
    { DepScope dep("wcid!=");
    fieldSecret(html, "wckey",   T(T_set_weathercloud_key), locked.wcloudKey[0], true, sizeof(locked.wcloudKey) - 1);
    fieldText  (html, "wcint",   T(T_set_weathercloud_interval_s), String(locked.wcloudIntervalSec), 4, T(T_set_60_3600_free_accounts_600), "number");
    }
    fieldText  (html, "wnpid",   T(T_set_wetternetzwerk_pro_station_id), locked.wnetproId, sizeof(locked.wnetproId) - 1);
    { DepScope dep("wnpid!=");
    fieldSecret(html, "wnpkey",  T(T_set_wetternetzwerk_pro_station_key), locked.wnetproKey[0], true, sizeof(locked.wnetproKey) - 1);
    fieldText  (html, "wnpint",  T(T_set_wetternetzwerk_pro_interval_s), String(locked.wnetproIntervalSec), 4, "60&ndash;3600", "number");
    }
    fieldText  (html, "windyid", T(T_set_windy_station_id), locked.windyId, sizeof(locked.windyId) - 1, T(T_set_stations_windy_com_my_stations));
    { DepScope dep("windyid!=");
    fieldSecret(html, "windypw", T(T_set_windy_station_password), locked.windyPass[0], true, sizeof(locked.windyPass) - 1);
    fieldText  (html, "windyint",T(T_set_windy_interval_s), String(locked.windyIntervalSec), 4, "300&ndash;3600", "number");
    }
    fieldText  (html, "osemid",  T(T_set_opensensemap_sensebox_id), locked.osemBoxId, sizeof(locked.osemBoxId) - 1);
    { DepScope dep("osemid!=");
    fieldSecret(html, "osemtok", T(T_set_opensensemap_access_token), locked.osemToken[0], true, sizeof(locked.osemToken) - 1,
                T(T_set_only_for_boxes_with_authentication));
    fieldText  (html, "osemmap", T(T_set_opensensemap_sensor_ids), locked.osemSensors, sizeof(locked.osemSensors) - 1,
                hintMore(T_set_osem_hint, T_set_osem_hint_more).c_str());
    fieldText  (html, "osemint", T(T_set_opensensemap_interval_s), String(locked.osemIntervalSec), 4, "60&ndash;3600", "number");
    }
    fieldText  (html, "wowid",   T(T_set_wow_id), locked.wowSiteId, sizeof(locked.wowSiteId) - 1, T(T_set_wow_hint));
    { DepScope dep("wowid!=");
    fieldSecret(html, "wowpin",  T(T_set_wow_pin), locked.wowPin[0], true, sizeof(locked.wowPin) - 1);
    fieldText  (html, "wowint",  T(T_set_wow_int), String(locked.wowIntervalSec), 4, "300&ndash;3600", "number");
    }
    fieldText  (html, "cwopcall", T(T_set_cwop_call), locked.cwopCall, sizeof(locked.cwopCall) - 1, T(T_set_cwop_hint));
    { DepScope dep("cwopcall!=");
    fieldText  (html, "cwoppass", T(T_set_cwop_pass), String(locked.cwopPasscode), 6, T(T_set_cwop_pass_hint), "number");
    fieldText  (html, "cwopint",  T(T_set_cwop_int), String(locked.cwopIntervalSec), 4, "300&ndash;3600", "number");
    }
    html += "</section>";

    renderCustomUploads(html);

    sectionStart(html, T(T_set_loxone_udp), false,
                 hintMore(T_set_sends_every_value_as_its, T_set_sends_every_value_as_its_more).c_str());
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
    html += "</section>";

    // InfluxDB / VictoriaMetrics push (influx.cpp, wx_upload.cpp): read at every push - no restart
    sectionStart(html, T(T_set_influx), false);
    fieldCheck (html, "influxen",   T(T_set_influx_en), gCfg.influxEn);
    { DepScope dep("influxen=1");
    fieldText  (html, "influxurl",  T(T_set_influx_url), gCfg.influxUrl, sizeof(gCfg.influxUrl) - 1, hintMore(T_set_influx_url_hint, T_set_influx_url_hint_more).c_str());
    fieldSecret(html, "influxtok",  T(T_set_influx_token), gCfg.influxToken[0], true, sizeof(gCfg.influxToken) - 1, hintMore(T_set_influx_token_hint, T_set_influx_token_hint_more).c_str());
    fieldText  (html, "influxint",  T(T_set_influx_int), String(gCfg.influxIntervalSec), 4, "10&ndash;3600", "number");
    advField = true;
    fieldText  (html, "influxmeas", T(T_set_influx_meas), gCfg.influxMeasurement, sizeof(gCfg.influxMeasurement) - 1);
    advField = false;
    }
    html += "</section>";

    sectionStart(html, T(T_set_lorawan), true);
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
    fieldSelect(html, "payfmt", T(T_set_payload_format), gCfg.payloadFormat, OPTS(payFmts),
                hintMore(T_set_applies_immediately_slow_data_rates, T_set_applies_immediately_slow_data_rates_more).c_str());
    fieldReadonly(html, T(T_set_decoder), String("<a class='btn' href='/decoder' download>") + T(T_set_decoder_download) + "</a>",
                  TF(T_set_decoder_hint, FIRMWARE_VERSION).c_str());
    }
    html += "</section>";
    renderVirtualSensors(html);

    html += "</div>";

    // (the Alarms tab follows after this form, see below)

    // ======== Display (built-in OLED, oled_screens.h) ========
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

    // ======== System ========
    html += "<div class='tab' id='system'>";
    sectionStart(html, T(T_set_network), true);
    fieldText  (html, "wifissid",   T(T_set_wifi_network_ssid), WiFi.SSID(), 32,
                hintMore(T_set_a_change_is_tested_for, T_set_a_change_is_tested_for_more).c_str());
    fieldSecret(html, "wifipass",   T(T_set_wifi_password), true, true, 63,
                T(T_set_leave_empty_to_keep_the));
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
        fieldText  (html, "apssid", T(T_set_ap_ssid), gCfg.apSsid, sizeof(gCfg.apSsid) - 1, TF(T_set_ap_ssid_hint, def).c_str());
        fieldText  (html, "appass", T(T_set_ap_pass), gCfg.apPass, sizeof(gCfg.apPass) - 1, hintMore(T_set_ap_pass_hint, T_set_ap_pass_hint_more).c_str());
        Option ch[14];
        char chText[13][4];
        ch[0] = { 0, T(T_set_ap_chan0) };
        for (int i = 1; i <= 13; i++) { snprintf(chText[i - 1], sizeof(chText[0]), "%d", i); ch[i] = { i, chText[i - 1] }; }
        fieldSelect(html, "apchan", T(T_set_ap_chan), gCfg.apChannel, ch, 14);
        html += "</section>";
    }

    sectionStart(html, T(T_set_firmware_update_check), false);
    fieldCheck (html, "updchk", T(T_set_check_daily_for_newer_firmware), gCfg.updateCheckEn,
                T(T_set_shown_on_the_status_page));
    advField = true;
    fieldText  (html, "updurl", T(T_set_version_list_url), gCfg.updateUrl, sizeof(gCfg.updateUrl) - 1,
                T(T_set_tags_gitea_or_releases_github));
    advField = false;
    html += "</section>";

    sectionStart(html, T(T_set_webui), false, T(T_set_webui_note));
    fieldCheck (html, "uiflash", T(T_set_webui_flash), gCfg.uiFlashEn, T(T_set_webui_flash_hint));
    fieldCheck (html, "uiage",   T(T_set_webui_age),   gCfg.uiAgeEn,   T(T_set_webui_age_hint));
    html += "</section>";

    {   // HTTPS with the admin's own certificate (https_cert.h, handleSettingsPost: storeHttps())
        sectionStart(html, "HTTPS", true, hintMore(T_set_https_note, T_set_https_note_more).c_str());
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
        html += "</span></label></section>";
    }

    sectionStart(html, T(T_set_hardware), true);
    fieldReadonly(html, T(T_set_heltec_board), "Heltec WiFi LoRa 32 V4");
    liveField = true;
    fieldCheck (html, "lipoen", T(T_set_lipo_battery_measurement), gCfg.lipoEn);
    liveField = false;
    if (boardPcbAllowed()) fieldReadonly(html, T(T_set_pcb_revision), T(boardPcbFull() ? T_st_v4_full_detected : T_st_v4_light_detected));
    else fieldReadonly(html, T(T_set_pcb_revision), "&ndash;", T(T_set_wireless_build_only_pcb_inputs2));
    advField = true;
    fieldSelect(html, "cpufreq",   T(T_set_cpu_frequency), gCfg.cpuFreqMhz, OPTS(cpuFreqs));
    fieldCheck (html, "debugmode", T(T_set_debug_mode), gCfg.debugMode, T(T_set_adds_diagnostic_fields_to_every));
    advField = false;
    html += "</section>";
    // Wi-Fi / web interface off (advanced): refused by handleSettingsPost()
    // unless confirmed and LoRaWAN is joined (radioOffCheck(), net_check.h)
    sectionStart(html, T(T_set_radio_off_title), true, hintMore(T_set_radio_off_note, T_set_radio_off_note_more).c_str(), true);
    if (!loraReady()) fieldReadonly(html, T(T_set_lorawan), T(T_set_radio_off_not_joined));
    fieldCheck (html, "wifien",   T(T_set_wifi_enabled), gCfg.wifiEn, T(T_set_wifi_enabled_hint));
    fieldCheck (html, "webapien", T(T_set_webapi_enabled), gCfg.webApiEn, T(T_set_webapi_enabled_hint));
    labelStart (html, T(T_set_radio_off_confirm), nullptr);   // not a setting: never captured into a backup
    html += "<input type='checkbox' name='radiooffok' value='1'></label>";
    html += "</section>";
    sectionStart(html, T(T_wz_title), false);
    fieldReadonly(html, T(T_wz_title), String("<a class='btn' href='/setup'>") + T(T_wz_run) + "</a>", T(T_wz_run_hint));
    html += "</section>";
    {   // backup / restore (handleSettingsBackup / handleSettingsRestore): own forms after the settings form
        sectionStart(html, T(T_set_bk_title), false);
        html += "<div class='note'><small>"; html += hintMore(T_set_bk_hint, T_set_bk_hint_more); html += "</small></div>";
        html += "<label class='chk'><input type='checkbox' id='bksec'><span>"; html += T(T_set_bk_secrets);
        html += "<small><b>"; html += T(T_set_bk_secrets_warn); html += "</b></small></span></label>"
                "<p><a class='btn' id='bkdl' href='/api/settings/backup'>";
        html += T(T_set_bk_download); html += "</a></p><label>"; html += T(T_set_bk_restore);
        html += " <input type='file' id='bkfile' accept='.json,application/json'></label>";
        html += "</section>";
    }
    {   // history backup / restore (handleHistoryBackup / handleHistoryRestoreDone): form 'hbform'
        sectionStart(html, T(T_set_hb_title), false, nullptr, false, false);   // actions: no live/restart tag
        html += "<div class='note'><small>"; html += hintMore(T_set_hb_hint, T_set_hb_hint_more); html += "</small></div><p><a class='btn' href='/api/history/backup'>";
        html += T(T_set_hb_download); html += "</a></p><p><label>"; html += T(T_set_hb_restore);
        html += " <input type='file' name='history' form='hbform' accept='.uwhb,application/octet-stream' required></label> "
                "<button type='submit' form='hbform' onclick='return confirm(this.dataset.q)' data-q='";
        html += T(T_set_hb_confirm); html += "'>"; html += T(T_set_hb_restore_run); html += "</button></p></section>";
    }
    {   // firmware upload (handleOtaDone / handleOtaChunk): its form after the settings form
        sectionStart(html, T(T_ota_title), false, nullptr, false, false);   // action, no settings: no live/restart tag
        html += "<div class='note'><small>"; html += hintMore(T_set_ota_hint, T_set_ota_hint_more); html += "</small></div>";
        char up[24] = "";
        if (gCfg.updateCheckEn) wxUpdateAvailable(up, sizeof(up));
        if (up[0]) {   // the update check found a newer version: its notes, and "Install now" for a GitHub release (gh_update.h)
            char notes[GH_NOTES_LEN]; wxUpdateNotes(notes, sizeof(notes));
            char gh[24]; const bool offered = ghInstallOffered(gh, sizeof(gh));
            String u; appendEscaped(u, up);
            html += "<p><b>"; html += TF(T_set_ota_available, u); html += "</b>";
            if (notes[0]) { html += " &middot; <a href='"; html += notes; html += "' target='_blank' rel='noopener'>"; html += T(T_upd_notes); html += "</a>"; }
            if (offered && gCfg.webAdminPass[0]) {
                html += " <button type='button' id='ghbtn' data-v='"; html += u; html += "' data-q='"; html += TF(T_set_ota_install_q, u); html += "'>";
                html += T(T_set_ota_install); html += "</button></p><p><small>"; html += T(T_set_ota_install_hint); html += "</small>";
            }
            html += "</p>";
        }
        html += "<p><input type='file' name='firmware' form='oform' accept='.bin,application/octet-stream' required> "
                "<button type='submit' form='oform' id='otabtn'>"; html += T(T_set_ota_upload); html += "</button></p>"
                "<p><progress id='otaprog' max='100' value='0' hidden></progress> <span id='otamsg'></span></p><p id='otarc'></p>";
        html += "</section>";
    }
    {   // records (records.h) and chart history (history.h): buttons, each posts the
        // form 'rform' (POST /api/settings/reset) after a confirmation - no Save needed
        sectionStart(html, T(T_set_records), false, nullptr, false, false);   // actions: no live/restart tag
        html += "<p>";
        const struct { const char* what; TextId text; } acts[] = {
            { "records", T_set_rec_reset_periods }, { "recordsall", T_set_rec_reset_all }, { "history", T_set_hist_reset },
            { "rain", T_set_rain_reset }, { "sunshine", T_set_sun_reset }, { "aux", T_set_aux_reset } };
        for (const auto& a : acts) {
            if (!strcmp(a.what, "aux") && !ioFull()) continue;   // AUX pulse input: V4 Full only
            html += "<button type='submit' form='rform' name='what' value='"; html += a.what;
            html += "' onclick='return confirm(this.dataset.q)' data-q='"; html += T(T_set_reset_confirm); html += "'>";
            html += T(a.text); html += "</button> ";
        }
        html += "</p><p><small>"; html += T(T_set_rec_reset_hint); html += "</small></p></section>";
    }
    {   // the two resets (handleSystemReset, settings_reset.h): own forms after the settings form, typed confirmation
        sectionStart(html, T(T_set_reset_title), false, nullptr, false, false);   // actions: no live/restart tag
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
        html += "<select name='kind' form='cform'><option value='panic'>"; html += T(T_set_crash_test_panic);
        html += "</option><option value='watchdog'>"; html += T(T_set_crash_test_hang);
        html += "</option></select> <input name='confirm' form='cform' size='7' autocomplete='off' placeholder='CRASH'> "
                "<button type='submit' form='cform'>"; html += T(T_set_crash_test_run); html += "</button></label>";
    }
    html += "</section>";
    html += "</div>";
    #undef OPTS

    html += "<button type='submit' id='ssave'>"; html += T(T_set_save); html += "</button></form>";
    // ======== Alarms ========
    // Its own <form id='aform'> after the settings form, not ~350 fields
    // inside it reassociated with form='aform': with them in front, every
    // keystroke in a later field (Display, System tabs) cost the browsers'
    // autofill / password logic 0.2-0.4 s (Chrome, Safari, Windows; measured
    // 2026-11-22). The order of the tab links is unchanged.
    html += "<div class='tab' id='alarms'><form id='aform' method='POST' action='/api/alarms/save'>"
            "<input type='hidden' name='form' value='1'>";
    gFieldForm = "aform";
    renderAlarmsTab(html);
    gFieldForm = nullptr;
    html += "<p><button type='submit'>"; html += T(T_set_save); html += "</button></p></form></div>";
    html += "<form id='oform' method='POST' action='ota' enctype='multipart/form-data'></form>"
            "<form id='hbform' method='POST' action='/api/history/restore' enctype='multipart/form-data'></form>"
            "<form id='rform' method='POST' action='/api/settings/reset'></form>"
            "<form id='cform' method='POST' action='/api/diag/crash'></form>"
            "<form id='xsform' method='POST' action='/api/system/reset'></form>"
            "<form id='xeform' method='POST' action='/api/system/reset'></form>"
            "<form id='hgform' method='POST' action='/api/https/regenerate'></form>"
            "<form id='hcaform' method='GET' action='/api/https/certificate'></form>"
            "<script>(function(){var d=document,ids=['basics','sensors','values','outputs','alarms','display','system'],cur='basics';"
            "d.documentElement.className+=' js';"
            // the tab of a hash: a tab id, or the tab that contains the element with that id (a section that moved)
            "function tabOf(h){if(ids.indexOf(h)>=0)return h;var e=h&&d.getElementById(h),t=e&&e.closest?e.closest('.tab'):null;return t?t.id:'basics';}"
            "function show(){var h=location.hash.slice(1),t=tabOf(h);cur=t;"
            "ids.forEach(function(x){d.getElementById(x).classList.toggle('on',x==t);});"
            "d.querySelectorAll('.tabs a').forEach(function(a){a.classList.toggle('on',a.getAttribute('href')=='#'+t);});"
            "d.getElementById('ssave').style.display=t=='alarms'?'none':'';"
            "if(t!=h){var e=d.getElementById(h);if(e){if(e.tagName=='DETAILS')e.open=true;e.scrollIntoView();}}}"
            "window.addEventListener('hashchange',show);show();"
            "d.getElementById('sform').addEventListener('submit',function(){this.action='/api/settings#'+cur;});"
            // "+ Add ...": reveals the next free slot (class fr, group data-g; rendered and posted all the time) and focuses it
            "function addState(b){b.classList.toggle('nomore',!d.querySelector('.fr[data-g=\\''+b.getAttribute('data-add')+'\\']'));}"
            "d.querySelectorAll('button.addbtn').forEach(function(b){addState(b);b.addEventListener('click',function(){"
            "var e=d.querySelector('.fr[data-g=\\''+b.getAttribute('data-add')+'\\']');if(!e)return;e.classList.remove('fr');"
            "if(e.tagName=='DETAILS')e.open=true;var f=e.querySelector('input[type=text],input[type=number],input:not([type]),select,textarea');"
            "if(f)f.focus();addState(b);});});"
            // custom series: the aggregation follows the value chosen (the value's default)
            "d.querySelectorAll('select[data-aggsync]').forEach(function(s){s.addEventListener('change',function(){"
            "var o=s.selectedOptions[0],a=d.querySelector('[name=\\''+s.getAttribute('data-aggsync')+'\\']');"
            "if(a&&o&&o.hasAttribute('data-agg'))a.value=o.getAttribute('data-agg');});});"
            "var t=d.getElementById('advtgl');try{t.checked=localStorage.getItem('wnAdv')=='1';}catch(e){}"
            "t.addEventListener('change',function(){try{localStorage.setItem('wnAdv',t.checked?'1':'0');}catch(e){}});"
            // backup: secrets only when ticked; restore: the file's text posted as one field
            "var bs=d.getElementById('bksec');if(bs)bs.addEventListener('change',function(){"
            "d.getElementById('bkdl').href='/api/settings/backup'+(bs.checked?'?secrets=1':'');});"
            "var bf=d.getElementById('bkfile');if(bf)bf.addEventListener('change',function(){var f=bf.files[0];if(!f)return;"
            "var r=new FileReader();r.onload=function(){var fm=d.createElement('form');fm.method='POST';"
            "fm.action='/api/settings/restore#system';var i=d.createElement('input');i.type='hidden';i.name='backup';"
            "i.value=r.result;fm.appendChild(i);d.body.appendChild(fm);fm.submit();};r.readAsText(f);});"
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
            ".then(function(j){L.textContent='';if(!j)return;var grp=null;"
            "j.items.forEach(function(e){var g=e.s||'';if(g!==grp){grp=g;if(g){var h=d.createElement('div');h.className='dim';h.style.marginTop='0.4rem';h.textContent=g;L.appendChild(h);}}"
            "var r=d.createElement('div'),b=d.createElement('button');b.type='button';b.className='sb';b.textContent=raw?e.n:'{'+e.n+'}';"
            "b.addEventListener('click',function(){ins(e.i||e.n);});r.appendChild(b);if(e.v)r.appendChild(d.createTextNode(' '+e.v+(e.u?' '+e.u:'')));L.appendChild(r);});"
            "if(j.event){var h=d.createElement('div');h.className='dim';h.style.marginTop='0.4rem';h.textContent=bx.getAttribute('data-ev')||'';L.appendChild(h);"
            "j.event.forEach(function(n){var b=d.createElement('button');b.type='button';b.className='sb';b.textContent='{'+n+'}';"
            "b.addEventListener('click',function(){ins(n);});L.appendChild(b);});}"
            "}).catch(function(){L.textContent='';});});});"
            "window.addEventListener('hashchange',pvAll);pvAll();";
    // firmware upload with a progress bar (XHR); without XHR / FormData the
    // form is posted normally and the node answers with a page
    html += "var O={up:"; jsString(html, T(T_ota_uploading)); html += ",rs:"; jsString(html, T(T_ota_restart_in));
    html += ",lost:"; jsString(html, T(T_ota_lost));
    html += ",rc:"; jsString(html, T(T_ota_reconnect)); html += ",ok:"; jsString(html, T(T_ota_ok));
    html += ",dl:"; jsString(html, T(T_ota_downloading)); html += ",pr:"; jsString(html, T(T_ota_preparing)); html += "};";
    // "Install now" (gh_update.h): POST starts it, GET is polled for the progress;
    // the node restarts a few seconds after state 3 (done)
    html += "var gb=d.getElementById('ghbtn');if(gb&&window.fetch)gb.addEventListener('click',function(){if(!confirm(gb.dataset.q))return;"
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
            ".catch(function(){fail(O.lost);});});";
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
    html.finish();
}

// ---------------------------------------------------------------------------
// Setup wizard (/setup, setup_wizard.h): seven short pages, each a form that
// posts its fields to POST /api/settings (wizard=1: back here instead of the
// settings page; restart fields are saved but applied by one restart at
// "Finish"). Step 2 reloads itself every 10 s to show new sensors.
// ---------------------------------------------------------------------------
bool wizardRestartPending = false;   // a step saved a restart field (device name, MQTT, ...)

void wizardNav(HtmlOut& html, int step)
{
    // Next = submit; Back / Skip = plain links (nothing posted)
    html += "<p class='wzn'>";
    if (step > 1) { html += "<a href='/setup?step="; html += step - 1; html += "'>&larr; "; html += T(T_wz_back); html += "</a> "; }
    html += "<a href='/setup?step="; html += step + 1; html += "'>"; html += T(T_wz_skip); html += "</a> ";
    html += "<button type='submit'>"; html += T(T_wz_next); html += "</button></p>";
}

// candidates of a running auto search, short (wizard step 2)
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

// ids: the sensors listed (their quick-action forms follow the wizard's form)
void wizardSensorRows(HtmlOut& html, uint32_t ids[RF_MAX_SENSORS], int& idCount)
{
    bool any = false;
    idCount = 0;
    html += "<table class='rft'>";
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        const RfSensorReading& r = gRfSensors[i];
        if (!r.used) continue;
        any = true;
        char id[12];
        snprintf(id, sizeof(id), "%08lX", (unsigned long)r.id);
        html += "<tr><td>";
        html += rfStateOf(r.id) == RF_STATE_MINE ? "&#9733;" : "&#9675;";
        html += "</td><td><b>"; html += rfKindText(r); html += "</b> <span class='num dim'>"; html += id;
        uint32_t eco;
        if (r.proto == RF_PROTO_FINEOFFSET && rfEcowittId(r.id, eco)) {
            char e[8]; snprintf(e, sizeof(e), "%lX", (unsigned long)eco);
            html += TF(T_st_ecowitt_id, e);
        }
        html += "</span><br><small>" + String(r.rssi, 0) + " dBm &middot; " + agoText(r.lastMs) + " &middot; " + rfValuesShort(r) + "</small>";
        // name (rf_names.h), saved with "Save and next"
        html += "<br><input name='rfname_"; html += id; html += "' maxlength='24' size='14' placeholder='";
        html += T(T_set_th_name); html += "' value='"; appendEscaped(html, rfNameOf(r.id)); html += "'></td><td>";
        char formId[12];
        quickActionFormId(r.id, formId);
        html += rfQuickActionButtons(r.id, formId);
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
    // step 2: the sensor list reloads every 10 s - not while a name is being typed
    if (step == 2)
        html += "<script>(function(){var dirty=false;document.addEventListener('input',function(){dirty=true;});"
                "setInterval(function(){if(!dirty&&!document.querySelector('input:focus'))location.reload();},10000);})();</script>";
    html += "<style>.wzn{display:flex;gap:1rem;align-items:center;flex-wrap:wrap;justify-content:flex-end;}"
            ".wzn a{margin-right:auto;}.wzn a+a{margin-right:0;}details{margin:0.4rem 0;}summary{cursor:pointer;font-weight:600;}</style>";
    static const TextId titles[WIZ_STEPS] = { T_wz_t_lang_region, T_wz_t_station, T_set_location, T_set_units, T_set_admin_password,
                                              T_wz_t_outputs, T_wz_t_summary };
    html += "<p class='sub'>"; html += TF(T_wz_step, String(step), String(WIZ_STEPS)); html += " &middot; <b>";
    html += T(titles[step - 1]); html += "</b></p>";
    if (message.length()) { html += "<div class='banner badb'>"; html += message; html += "</div>"; }
    if (wizardOpenAccess(gCfg) && step < 5) {
        html += "<div class='banner badb'>"; html += T(T_wz_open_warning); html += "</div>";
    }

    if (step < WIZ_STEPS) {
        html += "<form method='POST' action='/api/settings'><input type='hidden' name='form' value='1'>"
                "<input type='hidden' name='wizard' value='1'><input type='hidden' name='wstep' value='";
        html += step; html += "'><section>";
    }
    switch (step) {
        case 1: {
            html += "<p>"; html += T(T_wz_intro); html += "</p>";
            const Option langs[] = { { 0, T(T_set_lang_auto) }, { 1, "English" }, { 2, "Deutsch" }, { 3, "Fran&ccedil;ais" },
                                     { 4, "Espa&ntilde;ol" }, { 5, "Portugu&ecirc;s" } };
            // preselected: the setting (Auto = follows the browser - the page is already in its language)
            fieldSelect(html, "uilang", T(T_set_language), gCfg.uiLang, langs,
                        sizeof(langs) / sizeof(langs[0]), T(T_set_language_hint));
            // before the sensor search (step 2): it searches in this band (rf_band.h)
            const Option bands[] = { { RF_BAND_EU868, T(T_set_rf_band_eu) }, { RF_BAND_US915, T(T_set_rf_band_us) } };
            fieldSelect(html, "rfband", T(T_set_rf_band), gCfg.rfBand, bands, 2, hintMore(T_set_rf_band_hint, T_set_rf_band_hint_more).c_str());
            break;
        }
        case 2:
            html += "<p>"; html += T(T_wz_station_intro); html += "</p>";
            if (!gCfg.rfEn) {
                html += "<p><b>"; html += T(T_wz_rf_off); html += "</b> <button name='rfen' value='1'>";
                html += T(T_wz_rf_on); html += "</button></p>";
            } else {
                wizardSensorRows(html, quickActionIds, quickActionCount);
                html += "<p><button name='rfen' value='0' class='sb'>"; html += T(T_wz_no_sensors); html += "</button></p>";
            }
            break;
        case 3:
            html += "<p>"; html += T(T_wz_location_intro); html += "</p>";
            fieldText(html, "devname", T(T_set_device_name), gCfg.deviceName, sizeof(gCfg.deviceName) - 1, T(T_wz_name_hint));
            fieldText(html, "altitude", T(T_set_altitude_above_sea_level_m), String(gCfg.altitudeM), 5, T(T_wz_altitude_hint), "number");
            fieldText(html, "lat", T(T_set_latitude), locked.latitude, sizeof(locked.latitude) - 1, T(T_set_decimal_degrees_e_g_47));
            fieldText(html, "lon", T(T_set_longitude), locked.longitude, sizeof(locked.longitude) - 1, T(T_set_decimal_degrees_e_g_11));
            fieldTimeZone(html, "tz", locked.timeZone, sizeof(locked.timeZone) - 1, T(T_set_central_europe_cet_1cest_m3));
            // position: only where the browser allows it (secure context: https or localhost - mostly not on http://<ip>/);
            // time zone: browser zone -> POSIX TZ for the common zones
            html += "<p id='geo' style='display:none'><button type='button' class='sb' onclick='wzGeo()'>"; html += T(T_wz_geo);
            html += "</button> <span id='geom' class='dim'></span></p><p id='tzb' class='dim'></p>"
                    "<script>(function(){var f=document.forms[0];"
                    "if(window.isSecureContext&&navigator.geolocation)document.getElementById('geo').style.display='';"
                    "window.wzGeo=function(){navigator.geolocation.getCurrentPosition(function(p){f.lat.value=p.coords.latitude.toFixed(4);"
                    "f.lon.value=p.coords.longitude.toFixed(4);if(p.coords.altitude!=null&&f.altitude.value=='560')f.altitude.value=Math.round(p.coords.altitude);},"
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
        case 4: {
            html += "<p>"; html += T(T_wz_units_intro); html += "</p>";
            const Option unitSystems[] = { { 0, T(T_opt_metric_c_mm_hpa) }, { 1, T(T_opt_imperial_f_in_inhg_mph) } };
            const Option windUnits[]   = { { 1, "m/s" }, { 0, "km/h" } };
            fieldSelect(html, "unitsys",  T(T_set_unit_system), gCfg.unitSystem, unitSystems, 2);
            fieldSelect(html, "windunit", T(T_set_wind_speed_unit_metric_only), gCfg.windUnitMs, windUnits, 2);
            break;
        }
        case 5:
            html += "<p>"; html += T(gCfg.webAdminPass[0] ? T_wz_pw_set : T_wz_pw_intro); html += "</p>";
            fieldSecret(html, "webadminpw", T(T_set_admin_password), gCfg.webAdminPass[0], false, sizeof(gCfg.webAdminPass) - 1,
                        T(T_set_user_name_admin));
            break;
        case 6: {
            html += "<p>"; html += T(T_wz_outputs_intro); html += "</p>";
            const Option tlsModes[] = { { MQTT_TLS_NONE, T(T_opt_plain_no_tls) }, { MQTT_TLS_INSECURE, T(T_opt_tls_trust_any_certificate) },
                                        { MQTT_TLS_VERIFY, T(T_opt_tls_verify_against_ca_below) } };
            html += gCfg.mqttEn ? "<details open><summary>" : "<details><summary>"; html += T(T_set_mqtt_home_assistant); html += "</summary>";
            fieldCheck (html, "mqtten",   T(T_set_mqtt_enabled), gCfg.mqttEn);
            {   // wizard step 6: the broker fields only with MQTT on
                DepScope dep("mqtten=1");
                fieldText  (html, "mqtthost", T(T_set_broker_host), gCfg.mqttHost, sizeof(gCfg.mqttHost) - 1);
                fieldText  (html, "mqttport", T(T_set_broker_port), String(gCfg.mqttPort), 5, T(T_set_1883_plain_8883_tls), "number");
                fieldText  (html, "mqttuser", T(T_set_user_name), gCfg.mqttUser, sizeof(gCfg.mqttUser) - 1);
                fieldSecret(html, "mqttpass", T(T_set_password), gCfg.mqttPass[0], true, sizeof(gCfg.mqttPass) - 1);
                fieldSelect(html, "mqtttls",  T(T_set_security), gCfg.mqttTlsMode, tlsModes, 3);
            }
            html += "</details>";
            const bool wx = locked.awekasUser[0] || locked.wuStationId[0] || locked.wcloudId[0] || locked.wnetproId[0] || locked.windyId[0] || locked.osemBoxId[0];
            html += wx ? "<details open><summary>" : "<details><summary>"; html += T(T_set_weather_networks); html += "</summary>";
            fieldText  (html, "awkuser", T(T_set_awekas_user_name), locked.awekasUser, sizeof(locked.awekasUser) - 1);
            fieldSecret(html, "awkpass", T(T_set_awekas_password), locked.awekasPass[0], true, sizeof(locked.awekasPass) - 1);
            fieldText  (html, "wuid",    T(T_set_weather_underground_station_id), locked.wuStationId, sizeof(locked.wuStationId) - 1);
            fieldSecret(html, "wukey",   T(T_set_weather_underground_station_key), locked.wuStationKey[0], true, sizeof(locked.wuStationKey) - 1);
            fieldText  (html, "wcid",    T(T_set_weathercloud_id), locked.wcloudId, sizeof(locked.wcloudId) - 1);
            fieldSecret(html, "wckey",   T(T_set_weathercloud_key), locked.wcloudKey[0], true, sizeof(locked.wcloudKey) - 1);
            fieldText  (html, "wnpid",   T(T_set_wetternetzwerk_pro_station_id), locked.wnetproId, sizeof(locked.wnetproId) - 1);
            fieldSecret(html, "wnpkey",  T(T_set_wetternetzwerk_pro_station_key), locked.wnetproKey[0], true, sizeof(locked.wnetproKey) - 1);
            fieldText  (html, "windyid", T(T_set_windy_station_id), locked.windyId, sizeof(locked.windyId) - 1);
            fieldSecret(html, "windypw", T(T_set_windy_station_password), locked.windyPass[0], true, sizeof(locked.windyPass) - 1);
            fieldText  (html, "osemid",  T(T_set_opensensemap_sensebox_id), locked.osemBoxId, sizeof(locked.osemBoxId) - 1);
            fieldSecret(html, "osemtok", T(T_set_opensensemap_access_token), locked.osemToken[0], true, sizeof(locked.osemToken) - 1);
            fieldText  (html, "osemmap", T(T_set_opensensemap_sensor_ids), locked.osemSensors, sizeof(locked.osemSensors) - 1, hintMore(T_set_osem_hint, T_set_osem_hint_more).c_str());
            html += "</details>";
            html += gCfg.loxEn ? "<details open><summary>" : "<details><summary>"; html += T(T_set_loxone_udp); html += "</summary>";
            fieldCheck(html, "loxen",   T(T_set_loxone_udp_output), gCfg.loxEn);
            fieldText (html, "loxhost", T(T_set_miniserver_ip_or_host_name), locked.loxHost, sizeof(locked.loxHost) - 1);
            fieldText (html, "loxport", T(T_set_udp_port), String(gCfg.loxPort), 5, T(T_set_1_65535_default_7000), "number");
            html += "</details>";
            break;
        }
        default: {   // 7: summary
            html += "<section><table>";
            String v;
            addRow(html, T(T_set_language), gCfg.uiLang ? String(langCode((uint8_t)(gCfg.uiLang - 1))) : String(T(T_set_lang_auto)));
            const size_t mine = lsRadioIds(gLogicalSensors).size();
            addRow(html, T(T_st_wireless_box), !gCfg.rfEn ? String(T(T_c_off)) : TF(T_wz_sum_mine, String((unsigned)mine)));
            v = String(); appendEscaped(v, gCfg.deviceName[0] ? gCfg.deviceName : "&ndash;");
            addRow(html, T(T_set_device_name), v);
            v = String(gCfg.altitudeM) + " m";
            if (locked.latitude[0]) { v += " &middot; "; appendEscaped(v, locked.latitude); v += ", "; appendEscaped(v, locked.longitude); }
            addRow(html, T(T_set_location), v);
            v = String(); appendEscaped(v, locked.timeZone);
            addRow(html, T(T_set_time_zone_posix_tz), v);
            addRow(html, T(T_set_units), T(gCfg.unitSystem ? T_opt_imperial_f_in_inhg_mph : T_opt_metric_c_mm_hpa));
            addRow(html, T(T_set_admin_password), gCfg.webAdminPass[0] ? String(T(T_wz_sum_set)) : String("<b>") + T(T_wz_sum_not_set) + "</b>");
            String out;
            if (gCfg.mqttEn) out += "MQTT";
            if (locked.awekasUser[0] || locked.wuStationId[0] || locked.wcloudId[0] || locked.wnetproId[0] || locked.windyId[0] || locked.osemBoxId[0])
                { if (out.length()) out += ", "; out += T(T_set_weather_networks); }
            if (gCfg.loxEn) { if (out.length()) out += ", "; out += "Loxone"; }
            addRow(html, T(T_wz_t_outputs), out.length() ? out : String("&ndash;"));
            html += "</table></section>";
            if (wizardRestartPending) { html += "<div class='banner okb'>"; html += T(T_wz_restart_note); html += "</div>"; }
            html += "<form method='POST' action='/setup/done'><input type='hidden' name='action' value='finish'><p class='wzn'>"
                    "<a href='/setup?step=6'>&larr; "; html += T(T_wz_back); html += "</a><button type='submit'>";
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
    for (int i = 0; i < quickActionCount; i++) {   // step 2: the forms the sensor rows' buttons point to
        char formId[12];
        quickActionFormId(quickActionIds[i], formId);
        html += rfQuickActionFormStart(quickActionIds[i], "setup", formId);
        html += "</form>";
    }
    // closes the wizard for good (also "later": it can be started again in Settings -> System)
    html += "<form method='POST' action='/setup/done'><input type='hidden' name='action' value='dismiss'>"
            "<p class='dim'><button class='sb' type='submit'>"; html += T(T_wz_later); html += "</button> ";
    html += T(T_wz_later_hint); html += "</p></form></body></html>";
    html.finish();
}

void handleSetupPage()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
    if (!requireWizardAuth()) return;
    renderWizard(server.hasArg("step") ? server.arg("step").toInt() : 1, "", 200);
}

// POST /setup/done: action=finish (end of the wizard) or dismiss ("later").
// Both set the setup-done flag; finish restarts once if a step saved a
// restart field.
void handleSetupDone()
{
    selectLanguage();
    if (!requireWizardAuth() || !requireSameOrigin()) return;
    gCfg.setupDone = 1;
    saveConfig(gCfg);
    if (server.arg("action") == "finish" && wizardRestartPending) {
        HtmlOut html(server, 200);
        pageStart(html, T(T_wz_title), "/setup", 25, "/");
        html += "<div class='banner okb'>"; html += T(T_wz_restarting); html += "</div></body></html>";
        html.finish();
        dbgSerial.println("Setup wizard finished - restarting to apply the network/MQTT settings.");
        restartAtMs = millis() + 1000;
        if (restartAtMs == 0) restartAtMs = 1;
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
    if (!strcmp(name, "hum") || (f && !strcmp(f, "_hum"))) return "%";
    const int slot = seriesPlaceholderSlot(name);
    if (slot >= 0 && kind == PK_PLAIN) { const SeriesDef d = seriesDefAt(slot); return seriesFieldUnit(d.field); }
    switch (kind) {
        case PK_TEMP:  if (!display) return "\xC2\xB0" "C"; snprintf(t, sizeof(t), "\xC2\xB0%s", temperatureUnitLabel(gCfg)); return t;
        case PK_SPEED: return display ? windSpeedUnitLabel(gCfg) : "m/s";
        case PK_RAIN:  return display ? rainUnitLabel(gCfg) : "mm";
        case PK_RATE:  return display ? rainRateUnitLabel(gCfg) : "mm/h";
        case PK_PRESS: return display ? pressureUnitLabel(gCfg) : "hPa";
        default:       return "";
    }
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
    if (webBusyRefused()) return;
    if (!requireAuth()) return;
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
        static const char* const extra[] = { "sunalt", "hour" };
        for (const char* n : extra) {
            const FormulaResult r = compCheck(COMP_SLOTS - 1, n);
            char t[16] = "";
            if (r.err == FE_OK && r.has) snprintf(t, sizeof(t), "%.1f", r.value);
            phAdd(o, n, t, 0);
        }
    } else addEach(PH_LIVE_NAMES, PH_LIVE_NAME_COUNT);
    if (display) addEach(OLED_PH_NAMES, OLED_PH_NAME_COUNT);
    for (int slot = 1; slot <= RF_MAX_SENSORS; slot++) {
        const int idx = rfSensorIndexForSlot(slot - 1);
        if (idx < 0 || !gRfSensors[idx].used) continue;
        const RfSensorReading& r = gRfSensors[idx];
        char label[48];
        const RfNameBuf nm = rfNameOf(r.id);
        if (nm && *nm) snprintf(label, sizeof(label), "%s", nm.s);
        else snprintf(label, sizeof(label), "%s %08lX", r.model ? r.model : "", (unsigned long)r.id);
        o.sensor = label;
        // a ★ sensor by its custom ID (lsensors.h; saved in the stored form {@<internal ID>_...}),
        // a received-only one by its radio ID
        const int ls = lsFindByRadioId(gLogicalSensors, r.id);
        char names[PH_RF_FIELD_COUNT][LS_CUSTOM_ID_MAX + 8];
        const char* ptrs[PH_RF_FIELD_COUNT];
        for (int f = 0; f < PH_RF_FIELD_COUNT; f++) {
            if (ls >= 0) snprintf(names[f], sizeof(names[f]), "%s_%s", gLogicalSensors.s[ls].customId, PH_RF_FIELDS[f]);
            else         snprintf(names[f], sizeof(names[f]), "rf%08lX_%s", (unsigned long)r.id, PH_RF_FIELDS[f]);
            ptrs[f] = names[f];
        }
        addEach(ptrs, PH_RF_FIELD_COUNT);
        o.sensor = nullptr;
    }
    {   // board sensors (board_sensors.h): {<probe id>_temp}, {<chip id>_temp} …
        char bn[BS_PROBES + 4 * AIR_CHIP_COUNT][BS_ID_MAX + 8];
        const char* bp[BS_PROBES + 4 * AIR_CHIP_COUNT];
        const int nb = phBoardNames(bn, BS_PROBES + 4 * AIR_CHIP_COUNT);
        for (int i = 0; i < nb; i++) bp[i] = bn[i];
        o.sensor = T(T_set_bs_title);
        addEach(bp, nb);
        o.sensor = nullptr;
    }
    for (int i = 0; !formula && i < seriesLimit(); i++) {   // custom series (series.h): {series_<slot>}, labelled with the series' name
        const SeriesDef& d = seriesDefs()[i];
        if (!d.used()) continue;
        char name[12];
        snprintf(name, sizeof(name), "series_%d", i + 1);
        const char* ptr = name;
        o.sensor = d.name;
        addEach(&ptr, 1);
        o.sensor = nullptr;
    }
    if (formula) {   // the functions (formula.h): shown with their parameters, inserted up to the "("
        static const char* const fn[][2] = {
            { "min(a, b, …)", "min(" }, { "max(a, b, …)", "max(" }, { "avg(a, b, …)", "avg(" },
            { "abs(x)", "abs(" }, { "round(x, n)", "round(" }, { "clamp(x, lo, hi)", "clamp(" },
            { "valid(x)", "valid(" }, { "default(a, b, …)", "default(" }, { "isday(min, min)", "isday(" },
            { "dewpoint(t, rh)", "dewpoint(" }, { "rh_at(rh, t, t2)", "rh_at(" },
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
    server.sendHeader("Cache-Control", "no-store");
    sendJsonDoc(doc, "placeholders");
}

// Preview of a custom OLED screen (settings page, Display tab): the posted,
// possibly unsaved fields (m layout, t title, l0-l4 lines) drawn off-screen
// with the current values - 2048 hex digits, the 1024 bytes of the SSD1306
// buffer (byte x + 128 * page, bit = row in the page). Admin + same origin,
// like the settings themselves. ~5 KB heap for a moment.
void handleDisplayPreview()
{
    if (webBusyRefused()) return;
    if (!requireAuth()) return;
    if (!sameOriginRequest()) { server.send(403, "text/plain; charset=utf-8", "cross-site request refused"); return; }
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
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/plain", out);
}

// Preview of the screensaver (settings page, Display tab): frame t ms of a takeover of dur ms in mode
// (posted, possibly unsaved), with the current values; the same seed gives the same scene, so the page
// can ask for a series of frames. Same answer format as handleDisplayPreview.
void handleSaverPreview()
{
    if (webBusyRefused()) return;
    if (!requireAuth()) return;
    if (!sameOriginRequest()) { server.send(403, "text/plain; charset=utf-8", "cross-site request refused"); return; }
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
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/plain", out);
}

void handleSettingsGet()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
    if (!requireAuth()) return;
    renderSettings(server.hasArg("test") ? T(T_al_test_queued) : server.hasArg("saved") ? T(T_set_saved) : "", false, 200);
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
            bool fit = true;   // a ★ sensor's key -> its internal ID ("garten_temp" -> "@L3F9A2C_temp")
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
    const long p = formHas(nm("p")) ? formArg(nm("p")).toInt() : NET_POLL_SEC_DEFAULT;
    if (p < NET_POLL_SEC_MIN || p > NET_POLL_SEC_MAX) bad = true; else d.pollSec = (uint16_t)p;
    if (d.format == NET_FMT_TTN) {   // the key area holds the TTN settings (net_sensor.h)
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
            netLock();
            if (gCfg.net[i].format == NET_FMT_TTN) strlcpy(d.ttn.apiKey, gCfg.net[i].ttn.apiKey, sizeof(d.ttn.apiKey));
            netUnlock();
        } else if (!netTtnKeyValid(key.c_str())) bad = true;
        else strlcpy(d.ttn.apiKey, key.c_str(), sizeof(d.ttn.apiKey));
        if (d.type == NET_MQTT) bad = true;   // a REST source
        return !bad;
    }
    const String a = formArg(nm("a"));
    if (a.length() >= NET_ADDR_LEN) bad = true;
    else strlcpy(d.addr, a.c_str(), sizeof(d.addr));
    for (int k = 0; k < VF_COUNT; k++) {
        snprintf(n, sizeof(n), "ns%d_%s", i, vsFieldKey((uint8_t)k));
        const String key = formArg(n);
        if (key.length() >= NET_KEY_LEN || key.indexOf(' ') >= 0) bad = true;
        else strlcpy(d.key[k], key.c_str(), NET_KEY_LEN);
    }
    if (d.type == NET_REST && strncmp(d.addr, "http://", 7) && strncmp(d.addr, "https://", 8)) bad = true;
    if (!netSlotTopicsValid(d)) bad = true;   // MQTT: exact topics only
    if (d.type == NET_REST && d.format == NET_FMT_PLAIN) bad = true;
    return !bad;
}

// The "Computed sensors" fields present in the form (settings POST, restore).
// A formula with an error is refused (the field keeps its formula); a slot
// switched on is made a ★ sensor.
void applyCompForm(String& rejected)
{
    auto checked = [](const char* name) { String v = formRaw(name); return v.length() && v != "0"; };
    std::unique_ptr<CompSettings> s(new (std::nothrow) CompSettings());
    if (!s) return;
    compSettingsRead(*s);
    bool changed = false;
    for (int i = 0; i < COMP_SLOTS; i++) {
        char n[24];
        snprintf(n, sizeof(n), "cs%don", i);
        if (!formHas(n)) continue;
        CompSlotCfg& c = s->slot[i];
        const bool wasOn = c.on;
        const uint8_t on = checked(n) ? 1 : 0;
        changed |= c.on != on;
        c.on = on;
        for (int f = 0; f < VF_COUNT; f++) {
            snprintf(n, sizeof(n), "cs%d_%s", i, vsFieldKey((uint8_t)f));
            if (!formHas(n)) continue;
            String v = formRaw(n);
            v.trim();
            if (v == c.f[f]) continue;
            if (v.length()) {
                const FormulaResult r = compCheck(i, v.c_str());
                if (r.err != FE_OK) {
                    addRejected(rejected, (TF(T_cs_slot, String(i + 1)) + " &middot; " + T(VS_FIELD_TEXT[f]) + ": " + compResultText(r)).c_str());
                    continue;
                }
            }
            strlcpy(c.f[f], v.c_str(), sizeof(c.f[f]));
            changed = true;
        }
        const uint32_t id = compSensorId(i);
        if (!wasOn && c.on && rfStateOf(id) != RF_STATE_MINE) rfSetState(id, RF_STATE_MINE);
    }
    if (changed) compSettingsWrite(*s);
}

// The "Network sensors" fields present in the form (settings POST, restore).
// A slot is taken only as a whole; one switched on is made a ★ sensor.
void applyNetForm(String& rejected)
{
    for (int i = 0; i < NET_SLOTS; i++) {
        char n[24];
        snprintf(n, sizeof(n), "ns%dt", i);
        if (!formHas(n)) continue;
        std::unique_ptr<NetSlotCfg> dBuf(new (std::nothrow) NetSlotCfg());
        if (!dBuf) return;
        NetSlotCfg& d = *dBuf;
        const bool ok = netSlotFromForm(i, d);
        if (!ok && d.type != NET_OFF) { addRejected(rejected, TF(T_set_net_bad, String(i + 1)).c_str()); continue; }
        netSanitize(d);
        netLock();
        const bool wasOn = netOn(gCfg.net[i]);
        const bool changed = memcmp(&gCfg.net[i], &d, sizeof(d)) != 0;
        if (changed) gCfg.net[i] = d;
        netUnlock();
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
        if (formHas(nm("rff")))  { long f = formRaw(nm("rff")).toInt(); if (f >= 0 && f < AF_COUNT) r.rfField = (uint8_t)f; }
        if (formHas(nm("rfsel"))) {   // a ★ sensor; a radio ID of a version-1 backup is ignored (not converted)
            const String sel = formRaw(nm("rfsel"));
            if (sel.isEmpty()) r.sensorInternalId[0] = '\0';
            else if (lsIsInternalId(sel.c_str())) strlcpy(r.sensorInternalId, sel.c_str(), sizeof(r.sensorInternalId));
        }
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
        if (r.src == AS_RF && !r.sensorInternalId[0]) { addRejected(rejected, T(T_al_sensor_id)); r.enabled = 0; }
        if (r.src == AS_RF && r.sensorInternalId[0]) {   // a sensor in range: only a measurement it provides (alarms.h)
            const int e = lsFindByInternalId(gLogicalSensors, r.sensorInternalId);
            const uint32_t rid = e >= 0 ? gLogicalSensors.s[e].radioId : 0;
            for (const RfSensorReading& x : gRfSensors) {
                if (!rid || !x.used || x.id != rid) continue;
                const uint16_t cap = alarmCapMask(x.hasTemp, x.hasHumidity, x.hasWind, x.hasUv, x.hasLight, x.hasLeak, x.hasLightning,
                                                  x.hasMoisture, x.hasCo2, x.hasPm25, !rfNoRadio(x.proto));
                if (!alarmFieldAvailable(r.rfField, cap)) { addRejected(rejected, T(T_al_sensor_value)); r.rfField = rules[i].rfField; }
            }
        }
        if (memcmp(&r, &rules[i], sizeof(r)) != 0) {
            const bool cond = r.src != rules[i].src || strcmp(r.sensorInternalId, rules[i].sensorInternalId) || r.rfField != rules[i].rfField;
            rules[i] = r;
            if (cond) alarmsResetState(i);
            changed = true;
        }
    }
    if (formHas("altpl")) {   // a template into the first free slot
        const long t = formRaw("altpl").toInt();
        if (t >= 0 && t < ALARM_TEMPLATES) {
            int i = 0;
            while (i < ALARM_RULES && rules[i].src != AS_OFF) i++;
            if (i < ALARM_RULES && alarmTemplate((int)t, rules[i])) { alarmsResetState(i); changed = true; }
            else if (i == ALARM_RULES) addRejected(rejected, T(T_al_tpl));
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
    bool changed = false;
    customUploadLock();
    char n[12];
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        CustomUpload& u = customUploads()[i];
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
            const uint8_t p = m == CU_ECOWITT ? CU_ECOWITT : m ? CU_POST : CU_GET;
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
    if (changed) customUploadSave();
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

void handleSettingsPost()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
    // wizard=1: a step of the setup wizard (open while setup_wizard.h allows it)
    const bool wizard = formHas("wizard");
    const int  wstep  = formRaw("wstep").toInt();
    if (!(wizard ? requireWizardAuth() : requireAuth()) || !requireSameOrigin()) return;
    if (wizard && wizardOpenAccess(gCfg)) {   // open (no login): only the fields of its step
        for (int i = 0; i < server.args(); i++) {
            if (wizardFieldAllowed(wstep, server.argName(i).c_str())) continue;
            server.send(403, "text/plain; charset=utf-8", T(T_st_forbidden_no_admin_password_configure));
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
    if (gPendingRestore) {   // a restore: its ★ table first - the fields below refer to it by internal ID
        if (gPendingRestore->sensors) { LsGuard g; gLogicalSensors = *gPendingRestore->sensors; }   // 1.8 KB copy under the lock
        gPendingRestore->accepted = true;
    }

    // Only fields present in the request are changed, so a partial POST
    // (curl, scripts) leaves everything else alone. Checkboxes: the page
    // sends a hidden "0" after each one (fieldCheck), so "unchecked" is
    // distinguishable from "not part of the request".
    String rejected;
    auto present = [](const char* name) { return formHas(name); };
    auto checked = [](const char* name) -> long { String v = formRaw(name); return (v.length() && v != "0") ? 1 : 0; };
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
    applyNum(PARAM_RF_PROTO,                 "rfproto",     T(T_set_wireless_sensor_type2));
    applyNum(PARAM_RF_BAND,                  "rfband",      T(T_set_rf_band));   // after the type: a type the band does not offer becomes Auto
    if (wizard && present("rfband")) {   // the region question also sets the LoRaWAN region (only while LoRaWAN is off, rf_band.h)
        const char* r = rfBandLoraRegionFor(gCfg.rfBand, gCfg.region, gCfg.loraEn != 0);
        if (*r) strlcpy(gCfg.region, r, sizeof(gCfg.region));
    }
    {
        static const char* const names[SG_COUNT] = { "srcair", "srcwind", "srcrain", "srcuv", "srclight", "srcpress" };
        // parameter 45 below resets the humidity to "same"; with "srchum" in the form its own value counts
        // (else a humidity bound to a ★ sensor removed since would quietly become "same" on every save)
        const uint8_t humSel0 = gCfg.humSel;
        char humIid0[sizeof(gCfg.humInternalId)];
        memcpy(humIid0, gCfg.humInternalId, sizeof(humIid0));
        for (int g = 0; g < SG_COUNT; g++)
            if (formArg(names[g]).length() && !srcSetFormId((SrcGroup)g, formArg(names[g]).c_str()))
                applyNum((uint8_t)srcParamId((SrcGroup)g), names[g], T(T_set_value_source));
        // after the temperature (parameter 45 sets the humidity to "same")
        if (formArg("srchum").length()) {
            gCfg.humSel = humSel0;
            memcpy(gCfg.humInternalId, humIid0, sizeof(humIid0));
            if (!srcHumSetFormId(formArg("srchum").c_str())) applyNum(PARAM_SRC_HUM, "srchum", T(T_set_src_hum));
        }
    }
    applyCheck(PARAM_WIND_EN,                "winden",      T(T_set_wind_sensor));
    applyCheck(PARAM_RAIN_EN,                "rainen",      T(T_set_rain_sensor));
    applyCheck(PARAM_RAIN_PERSIST,           "rainpersist", T(T_set_rain_statistics_in_flash));
    applyCheck(PARAM_LIPO_EN,                "lipoen",      T(T_set_lipo_measurement));
    applyCheck(PARAM_DEBUG_MODE,             "debugmode",   T(T_set_debug_mode2));
    // Only when changed: applyParam() reprograms the CPU clock unconditionally.
    if (present("cpufreq") && formArg("cpufreq").toInt() != gCfg.cpuFreqMhz)
        applyNum(PARAM_CPU_FREQ_MHZ,             "cpufreq",     T(T_set_cpu_frequency));
    applyNum(PARAM_UNIT_SYSTEM,              "unitsys",     T(T_set_unit_system2));
    applyNum(PARAM_WIND_UNIT_MS,             "windunit",    T(T_set_wind_speed_unit));
    applyNum(PARAM_WIND_DIR_OFFSET_DEG,      "windoff",     T(T_set_wind_direction_offset_180_to));
    applyNum(PARAM_WIND_DIR_SENSOR_TYPE,     "winddirtyp",  T(T_set_wind_direction_sensor2));
    applyNum(PARAM_PAYLOAD_FORMAT,           "payfmt",      T(T_set_payload_format2));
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

    // main-value calibration (calibration.h): offsets in tenths, factors in thousandths
    auto tenths = [](const char* name) -> long { return lroundf(formArg(name).toFloat() * 10.0f); };
    if (present("caltemp"))  apply(PARAM_CAL_TEMP_DC,     tenths("caltemp"),     T(T_set_cal_temp));
    if (present("calhum"))   apply(PARAM_CAL_HUM_DPCT,    tenths("calhum"),      T(T_set_cal_hum));
    if (present("calpress")) apply(PARAM_CAL_PRESS_DHPA,  tenths("calpress"),    T(T_set_cal_press));
    if (present("calrain"))  apply(PARAM_CAL_RAIN_PERMIL, scaled1000("calrain"), T(T_set_cal_rain));
    if (present("calwind"))  apply(PARAM_CAL_WIND_PERMIL, scaled1000("calwind"), T(T_set_cal_wind));
    if (present("rfcal")) {
        char list[sizeof(gCfg.rfCal)];
        if (rfCalParseText(formArg("rfcal").c_str(), list, sizeof(list))) strlcpy(gCfg.rfCal, list, sizeof(gCfg.rfCal));
        else addRejected(rejected, T(T_set_cal_rf));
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
    applyNum(PARAM_PRESS_REDUCTION, "pressred", T(T_set_press_red));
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
        v = gCfg.dispMode;      storeInt(v, "dispmode", 0, 2, T(T_set_disp_mode), rejected, dummy);   gCfg.dispMode = v;
        v = gCfg.dispMinutes;   storeInt(v, "dispmin", 1, 120, T(T_set_disp_min), rejected, dummy);   gCfg.dispMinutes = v;
        v = gCfg.dispRotateSec; storeInt(v, "disprot", 2, 60, T(T_set_disp_rot), rejected, dummy);    gCfg.dispRotateSec = v;
        v = gCfg.dispContrast;  storeInt(v, "dispcon", 1, 255, T(T_set_disp_con), rejected, dummy);   gCfg.dispContrast = v;
        v = gCfg.dispNightFrom; storeInt(v, "dispnf", 0, 23, T(T_set_disp_nf), rejected, dummy);      gCfg.dispNightFrom = v;
        v = gCfg.dispNightTo;   storeInt(v, "dispnt", 0, 23, T(T_set_disp_nt), rejected, dummy);      gCfg.dispNightTo = v;
        v = gCfg.saverMode;     storeInt(v, "svmode", 0, 4, T(T_set_disp_sv), rejected, dummy);       gCfg.saverMode = v;
        v = gCfg.saverMin;      storeInt(v, "svmin", 1, 60, T(T_set_disp_svmin), rejected, dummy);    gCfg.saverMin = v;
        v = gCfg.saverSec;      storeInt(v, "svsec", 3, 30, T(T_set_disp_svsec), rejected, dummy);    gCfg.saverSec = v;
        v = gCfg.dispFlip;      storeInt(v, "dispflip", 0, 1, T(T_set_disp_flip), rejected, dummy);   gCfg.dispFlip = v;
        v = gCfg.dispLed;       storeInt(v, "displed", 0, LED_MODE_MAX, T(T_set_disp_led), rejected, dummy); gCfg.dispLed = v;   // live
        v = gCfg.measureSec;    storeInt(v, "measuresec", 10, 600, T(T_set_measure_cycle), rejected, dummy); gCfg.measureSec = v;   // live
        if (present("dispmode")) {   // the display tab was in the form: unticked boxes are not sent
            gCfg.dispBattery = checked("dispbat") ? 1 : 0;
        }
        if (present("inashunt")) {   // further I2C sensors (i2c_extra.h)
            const long sh = formArg("inashunt").toInt();
            if (sh >= 1 && sh <= 10000) gCfg.inaShuntMohm = (int)sh; else addRejected(rejected, T(T_set_ina_shunt));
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
            if (changed) seriesDefsChanged();   // Home Assistant: the inputs' names and units again
        }
        if (present("se0n")) {   // custom series (series.h): a slot needs a name, a source and a value that fit
            SeriesDef* const cur = seriesDefs();   // changed slot by slot under the lock (other tasks copy one slot at a time)
            bool changed = false;
            for (int i = 0; i < seriesLimit(); i++) {
                char n[8];
                SeriesDef d;
                // the page sends one combined choice se<i>v ("B:15" / "L3F9A2C:2" / ""); a backup restore and scripts the
                // older pair se<i>s (source) + se<i>f (value)
                char vn[8], sn[8];
                snprintf(vn, sizeof(vn), "se%dv", i);
                snprintf(sn, sizeof(sn), "se%ds", i);
                const bool combined = formHas(vn);
                if (!combined && !formHas(sn)) continue;   // not in the form (a slot left out of a version-1 restore): kept
                snprintf(n, sizeof(n), "se%dn", i);
                seriesCleanName(formArg(n).c_str(), d.name, sizeof(d.name));
                String src;
                long f;
                if (combined) {
                    char sid[8];
                    int fi;
                    if (seriesChoiceParse(formArg(vn).c_str(), sid, fi)) { src = sid; f = fi; }
                    else { src = ""; f = -1; }   // off
                } else {
                    src = formArg(sn);
                    snprintf(n, sizeof(n), "se%df", i);
                    f = formArg(n).toInt();
                }
                d.field = (f >= 0 && f < SF_COUNT) ? (uint8_t)f : SF_COUNT;
                if (src == "B") d.sensorInternalId[0] = '\0';
                else if (lsIsInternalId(src.c_str())) strlcpy(d.sensorInternalId, src.c_str(), sizeof(d.sensorInternalId));
                else d.field = SF_COUNT;   // off
                if (d.field < SF_COUNT && (SERIES_FIELDS[d.field].board != (src == "B"))) {
                    addRejected(rejected, (String(T(T_se_series)) + " " + (i + 1)).c_str());   // board value with a wireless sensor or the other way round
                    continue;
                }
                if (d.field < SF_COUNT && !d.name[0]) {   // a source without a name: named after the value
                    strncpy(d.name, T(SERIES_FIELD_TEXT[d.field]), sizeof(d.name) - 1);
                    d.name[sizeof(d.name) - 1] = '\0';
                    seriesCleanName(d.name, d.name, sizeof(d.name));
                }
                snprintf(n, sizeof(n), "se%da", i);
                const long a = formHas(n) ? formArg(n).toInt() : -1;   // absent: the value's default
                seriesSetAgg(d, (a >= 0 && a < SA_COUNT) ? (uint8_t)a : (uint8_t)SA_DEFAULT);
                if (!d.used()) d = SeriesDef();
                changed |= seriesKey(cur[i]) != seriesKey(d) || cur[i].used() != d.used();
                { SeriesGuard g; cur[i] = d; }
            }
            historySeriesConfigure(cur, seriesLimit());
            if (changed) seriesDefsChanged();   // Home Assistant entities again
        }
        applyNetForm(rejected);   // network sensors (net_sensor.h, live)
        applyCompForm(rejected);  // computed sensors (computed.h, live)
        if (present("vsen")) applyVirtualSensorForm(rejected);   // virtual sensors (vsensor.h, live)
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
        int v = gCfg.apChannel; storeInt(v, "apchan", 0, 13, T(T_set_ap_chan), rejected, dummy); gCfg.apChannel = v;
        int mode = gCfg.apMode; storeInt(mode, "apmode", AP_OFF, AP_ALWAYS, T(T_set_ap_mode), rejected, dummy);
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
    storeInt(altitude, "altitude", 0, 4000, T(T_set_altitude_0_4000_m), rejected, ignored);
    gCfg.altitudeM = altitude;

    // ---- live: weather networks, time, admin password ----
    bool timeChanged = false;
    wxUploadLock();
    storeCoord(gCfg.latitude,  "lat", 90.0f,  "latitude", rejected);
    storeCoord(gCfg.longitude, "lon", 180.0f, "longitude", rejected);
    storeText  (gCfg.awekasUser,   "awkuser", ignored);
    storeSecret(gCfg.awekasPass,   "awkpass", ignored);
    storeInt   (gCfg.awekasIntervalSec, "awkint", 300, 3600, T(T_set_awekas_interval_300_3600_s), rejected, ignored);
    {   // board sensors (board_sensors.h): name, custom ID, ROM binding (backup / restore), forget
        static const TextId WHY[] = { T_set_custom_id_taken, T_set_custom_id_empty, T_set_custom_id_too_long,
            T_set_custom_id_chars, T_set_custom_id_looks_internal, T_set_custom_id_looks_legacy,
            T_set_custom_id_builtin, T_set_custom_id_builtin_start };
        // a custom ID: "" = the default; else valid and not used by a ★ or another board sensor
        auto takeId = [&](char* dst, const String& raw, int selfProbe, int selfChip) {
            String v = raw; v.trim();
            if (v == dst) return;
            if (v.length()) {
                const LsIdProblem code = lsCustomIdCheck(v.c_str());
                const char* why = code != LS_ID_OK ? T(WHY[code]) : nullptr;
                if (!why) { LsGuard g; if (lsFindByCustomId(gLogicalSensors, v.c_str()) >= 0) why = T(T_set_custom_id_taken); }
                if (!why && boardIdTaken(v.c_str(), selfProbe, selfChip)) why = T(T_set_custom_id_taken);
                if (why) { addRejected(rejected, (String(T(T_set_th_custom_id)) + " " + v + ": " + why).c_str()); return; }
            }
            snprintf(dst, BS_ID_MAX + 1, "%s", v.c_str());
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
            if (formHas(k)) { String v = formArg(k); v.trim(); snprintf(gCfg.probeName[s], sizeof(gCfg.probeName[s]), "%s", v.c_str()); }
            snprintf(k, sizeof(k), "bpi%d", s);
            if (formHas(k)) takeId(gCfg.probeId[s], formArg(k), s, -1);
            snprintf(k, sizeof(k), "bpf%d", s);
            if (checked(k)) { gCfg.probeRom[s] = 0; gCfg.probeName[s][0] = gCfg.probeId[s][0] = '\0'; }   // forget: the slot is free
        }
        for (int i = 0; i < AIR_CHIP_COUNT; i++) {
            snprintf(k, sizeof(k), "bcn%d", i);
            if (formHas(k)) { String v = formArg(k); v.trim(); snprintf(gCfg.chipName[i], sizeof(gCfg.chipName[i]), "%s", v.c_str()); }
            snprintf(k, sizeof(k), "bci%d", i);
            if (formHas(k)) takeId(gCfg.chipId[i], formArg(k), -1, i);
        }
    }
    {   // extra values (extra_values.h): "auto", a ★ sensor's internal ID, "board" (indoor only), "ds1".."ds3" (temperature slots), "" = off
        for (int i = 0; i < EV_COUNT; i++) {
            char n[8];
            snprintf(n, sizeof(n), "xsrc%d", i);
            if (!formHas(n)) continue;
            const String v = formArg(n);
            if (!extraSrcValid(i, v.c_str())) { addRejected(rejected, T(T_set_extra_rejected)); continue; }
            if (strcmp(gCfg.extraSrc[i], v.c_str())) strlcpy(gCfg.extraSrc[i], v.c_str(), sizeof(gCfg.extraSrc[i]));
        }
            int snow0 = gCfg.extraSnowZeroMm;
        storeInt(snow0, "xsnz", 0, 10000, T(T_set_extra_snow_zero_range), rejected, ignored);
        gCfg.extraSnowZeroMm = (uint16_t)snow0;
    }
    storeText  (gCfg.wuStationId,  "wuid",    ignored);
    storeSecret(gCfg.wuStationKey, "wukey",   ignored);
    storeInt   (gCfg.wuIntervalSec, "wuint", 60, 3600, T(T_set_weather_underground_interval_60_3600), rejected, ignored);
    storeText  (gCfg.wcloudId,     "wcid",    ignored);
    storeSecret(gCfg.wcloudKey,    "wckey",   ignored);
    storeInt   (gCfg.wcloudIntervalSec, "wcint", 60, 3600, T(T_set_weathercloud_interval_60_3600_s), rejected, ignored);
    storeText  (gCfg.wnetproId,    "wnpid",   ignored);
    storeSecret(gCfg.wnetproKey,   "wnpkey",  ignored);
    storeInt   (gCfg.wnetproIntervalSec, "wnpint", 60, 3600, T(T_set_wetternetzwerk_pro_interval_60_3600), rejected, ignored);
    storeText  (gCfg.windyId,      "windyid", ignored);
    storeSecret(gCfg.windyPass,    "windypw", ignored);
    storeInt   (gCfg.windyIntervalSec, "windyint", 300, 3600, T(T_set_windy_interval_300_3600_s), rejected, ignored);
    storeText  (gCfg.osemBoxId,    "osemid",  ignored);
    storeSecret(gCfg.osemToken,    "osemtok", ignored);
    storeText  (gCfg.osemSensors,  "osemmap", ignored);
    storeInt   (gCfg.osemIntervalSec, "osemint", 60, 3600, T(T_set_opensensemap_interval_60_3600_s), rejected, ignored);
    storeText  (gCfg.wowSiteId,    "wowid",   ignored);
    storeSecret(gCfg.wowPin,       "wowpin",  ignored);
    storeInt   (gCfg.wowIntervalSec, "wowint", 300, 3600, T(T_set_wow_int), rejected, ignored);
    if (present("cwopcall")) {   // CWOP ID or callsign: A-Z 0-9 and "-", stored upper case
        String v = formArg("cwopcall"); v.toUpperCase();
        bool okCall = v.length() <= 9;
        for (size_t k = 0; k < v.length(); k++) if (!isalnum((unsigned char)v[k]) && v[k] != '-') okCall = false;
        if (okCall) strlcpy(gCfg.cwopCall, v.c_str(), sizeof(gCfg.cwopCall));
        else addRejected(rejected, T(T_set_cwop_call));
    }
    storeInt   (gCfg.cwopPasscode,  "cwoppass", -1, 32767, T(T_set_cwop_pass), rejected, ignored);
    storeInt   (gCfg.cwopIntervalSec, "cwopint", 300, 3600, T(T_set_cwop_int), rejected, ignored);
    applyAlarmForm(rejected);
    applyCustomUploadForm(rejected);
    if (present("updchk")) gCfg.updateCheckEn = checked("updchk");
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
    { int v = gCfg.influxIntervalSec; storeInt(v, "influxint", 10, 3600, T(T_set_influx_int), rejected, ignored); gCfg.influxIntervalSec = v; }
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
    // Not clearable: an empty admin password would lock this page out.
    storeSecret(gCfg.webAdminPass, "webadminpw", ignored, SecretClear::NEVER);
    // Wireless sensor states (rf_sensors.cpp picks up changes on its next loop):
    // the hidden list as text (advanced) first, then the table's selects - each
    // only if changed against the state the page showed (rfso_*), so an edit of
    // the text field is not undone by the unchanged selects - then a move.
    // ★ = a logical sensor (lsensors.h, gLogicalSensors): its name and minimum signal are
    // in its entry; rfNames / rfMinRssi hold those of received-only sensors.
    // This task is gLogicalSensors's only writer: every change below holds the table's
    // lock (LsGuard) for just the write, so readers on the main loop / upload
    // tasks never see a half-written entry; reads here need no lock.
    storeText(gCfg.rfIgnore, "rfignore", ignored);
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
        const int ls = lsFindByRadioId(gLogicalSensors, nid);
        if (ls >= 0) {
            char nmClean[LS_DISPLAY_NAME_MAX + 1];
            snprintf(nmClean, sizeof(nmClean), "%s", v.c_str());
            rfNameClean(nmClean);
            LsGuard g;
            memcpy(gLogicalSensors.s[ls].displayName, nmClean, sizeof(nmClean));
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
        if (okMr) strlcpy(gCfg.rfMinRssi, tmp, sizeof(gCfg.rfMinRssi));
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
        const int ls = lsFindByRadioId(gLogicalSensors, nid);
        if (ls >= 0) { LsGuard g; gLogicalSensors.s[ls].minRssiDbm = (int8_t)dbm; }
        else if (!rfMinRssiSet(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), nid, dbm)) addRejected(rejected, T(T_set_th_minrssi));
    }
    for (int i = 0; i < server.args(); i++) {   // a custom ID typed into the sensor table (rfcustomid_<internal ID>)
        String n = server.argName(i);
        if (!n.startsWith("rfcustomid_")) continue;
        const int ls = lsFindByInternalId(gLogicalSensors, n.c_str() + strlen("rfcustomid_"));
        String v = server.arg(i);
        v.trim();
        if (ls < 0 || v == gLogicalSensors.s[ls].customId) continue;
        static const TextId WHY[] = { T_set_custom_id_taken, T_set_custom_id_empty, T_set_custom_id_too_long,
            T_set_custom_id_chars, T_set_custom_id_looks_internal, T_set_custom_id_looks_legacy,
            T_set_custom_id_builtin, T_set_custom_id_builtin_start };
        const LsIdProblem code = lsCustomIdCheck(v.c_str());
        const char* why = code == LS_ID_OK ? nullptr : T(WHY[code]);
        if (!why && boardIdTaken(v.c_str(), -1, -1)) why = T(T_set_custom_id_taken);   // a board sensor's (board_sensors.h)
        if (!why) {
            LsGuard g;
            if (!lsSetCustomId(gLogicalSensors, ls, v.c_str())) why = T(T_set_custom_id_taken);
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
        if (v == shown || lsFindByInternalId(gLogicalSensors, iid.c_str()) < 0) continue;
        v.replace(',', '.');
        char* end = nullptr;
        const double x = strtod(v.c_str(), &end);
        if (!v.length() || *end || !(x >= 0.0) || x > (rain ? 1e6 : 4e9)) {
            addRejected(rejected, T(rain ? T_set_total_rain : T_set_total_heat));
            continue;
        }
        if (rain) totalsSet |= sensorTotalsSetRain(iid.c_str(), (float)(x / rainForOutput(1.0f, gCfg)));
        else      totalsSet |= sensorTotalsSetHeat(iid.c_str(), (uint32_t)(x + 0.5));
    }
    if (totalsSet) sensorTotalsSaveSoon();   // a start value: saved by the main loop at once
    applyNum(PARAM_UI_LANG,                  "uilang",      T(T_set_language));
    applyCheck(PARAM_RF_ONLY_MINE,           "rfonly",      T(T_set_only_my_sensors2));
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
    {   // battery change: bind another radio ID to a logical sensor (select rfrebind_<internalId>, or the "replaces?" button)
        auto rebind = [&](const char* internalId, const String& hex) {
            const int ls = lsFindByInternalId(gLogicalSensors, internalId);
            const uint32_t nid = (uint32_t)strtoul(hex.c_str(), nullptr, 16);
            if (ls < 0 || !nid || nid == gLogicalSensors.s[ls].radioId) return;
            bool bound = false;
            if (rfStateOf(nid) == RF_STATE_RECEIVED) { LsGuard g; bound = lsRebindRadioId(gLogicalSensors, ls, nid); }
            if (!bound) { addRejected(rejected, T(T_set_rebind)); return; }
            rfNameSet(gCfg.rfNames, sizeof(gCfg.rfNames), nid, "");   // a received-only name / minimum of the new ID would be stale
            rfMinRssiSet(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), nid, 0);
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
        liveInt(gCfg.davisTxId,     "dvid",     0, 8,   T(T_set_davis_transmitter_id_0_8));
        liveInt(gCfg.davisModel,    "dvmodel",  0, 1,   T(T_set_davis_station));
        liveInt(gCfg.davisBucket,   "dvbucket", 0, 1,   T(T_set_davis_rain_collector));
        liveInt(gCfg.davisScanKhz,  "dvscan",   0, 60,  T(T_set_davis_offset_scan_0_60));
        liveInt(gCfg.davisWindowMs, "dvwin",    5, 500, T(T_set_davis_rx_window_5_500));
        liveInt(gCfg.davisGuardMs,  "dvguard",  5, 500, T(T_set_davis_guard_5_500_ms));
        liveInt(gCfg.davisRainMaxPkt, "dvrpkt", 1, 127, T(T_set_dv_rain_pkt));
        liveInt(gCfg.davisRainMaxMin, "dvrmin", 1, 127, T(T_set_dv_rain_min));
        if (present("dvrfilt")) gCfg.davisRainFilter = checked("dvrfilt");
        liveInt(gCfg.davisTable,    "dvtable",  0, 1,   T(T_set_davis_channel_table));
        liveInt(gCfg.davisRawCh,    "dvrawch",  0, 4,   T(T_set_davis_raw_capture_channel_0));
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
    storeInt   (next.mqttPort,  "mqttport", 1, 65535, T(T_set_mqtt_port), rejected, restart);
    storeText  (next.mqttUser,  "mqttuser",  restart);
    storeSecret(next.mqttPass,  "mqttpass",  restart);
    storeText  (next.mqttTopic, "mqtttopic", restart);
    storeInt   (next.mqttTlsMode, "mqtttls", MQTT_TLS_NONE, MQTT_TLS_VERIFY, T(T_set_mqtt_security), rejected, restart);
    if (formRaw("mqttcacert").length() >= sizeof(next.mqttCaCert)) addRejected(rejected, T(T_set_ca_certificate_too_long));
    else storeText(next.mqttCaCert, "mqttcacert", restart);
    storeHttps(next, rejected, restart);
    {   // Wi-Fi / web interface off: the node then answers only the config
        // portal and LoRaWAN downlinks - so only while LoRaWAN is (and stays)
        // on and joined, and with the confirmation (not in a backup).
        const int wifiEn   = present("wifien")   ? (int)checked("wifien")   : next.wifiEn;
        const int webApiEn = present("webapien") ? (int)checked("webapien") : next.webApiEn;
        const bool off = (next.wifiEn && !wifiEn) || (next.webApiEn && !webApiEn);
        switch (radioOffCheck(off, checked("radiooffok"), next.loraEn, loraReady())) {
            case RADIO_OFF_APPLY:
                next.wifiEn = wifiEn; next.webApiEn = webApiEn; restart = true;
                dbgSerial.printf("Web settings: WiFi %s, web interface %s after the restart\n", wifiEn ? "on" : "off", webApiEn ? "on" : "off");
                break;
            case RADIO_OFF_NOT_CONFIRMED: addRejected(rejected, T(T_set_radio_off_refused_confirm)); break;
            case RADIO_OFF_NO_LORAWAN:    addRejected(rejected, T(T_set_radio_off_refused_lora)); break;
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
    if (present("wifissid")) {
        String ssid    = formRaw("wifissid");   // not trimmed: spaces may be part of an SSID
        String pass    = formRaw("wifipass");
        bool   clear   = formHas("wifipass_clear");
        String curSsid = WiFi.SSID(), curPass = wifiCurrentPassword();
        String newPass = clear ? String() : (pass.length() ? pass : curPass);
        bool otherNetwork = ssid != curSsid;
        if (ssid.length() && gCfg.wifiEn && !wifiChangeBusy() && (otherNetwork || newPass != curPass)) {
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
        if (restart) {
            saveConfig(next);
            configHoldForRestart();   // the restart waits for the Wi-Fi test (~1 min): no older gCfg save meanwhile
            restartAtMs = millis() + 1000; if (restartAtMs == 0) restartAtMs = 1;
        }
        else saveConfig(gCfg);
        HtmlOut html(server, 200);
        pageStart(html, T(T_c_settings), "/api/settings", 75, "/api/settings");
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
        saveConfig(gCfg);
        wizardRestartPending = true;
        restart = false;
    }
    if (restart) {
        saveConfig(next);
        configHoldForRestart();   // gCfg keeps the old restart fields until the restart: no save of it may undo this one
        HtmlOut html(server, 200);
        pageStart(html, T(T_c_settings), "/api/settings", 20, "/api/settings");
        html += "<div class='banner okb'>"; html += T(T_set_saved_restarting); html += "</div>";
        if (gRestoreReport.length()) { html += "<div class='banner okb'>"; html += gRestoreReport; html += "</div>"; gRestoreReport = ""; }
        if (rejectedMsg.length()) { html += "<div class='banner badb'>"; html += rejectedMsg; html += "</div>"; }
        html += "</body></html>";
        html.finish();
        dbgSerial.println("Web settings: restart-requiring change saved, restarting...");
        restartAtMs = millis() + 1000;
        if (restartAtMs == 0) restartAtMs = 1;
        return;
    }

    saveConfig(gCfg);
    if (wizard) {   // back to the same step with the problems, else on to the next
        if (rejectedMsg.length()) { renderWizard(wstep, rejectedMsg, 400); return; }
        // "Search again" (step 2) stays on the step
        server.sendHeader("Location", "/setup?step=" + String(wizardClampStep(wstep + (server.hasArg("wstay") ? 0 : 1))));
        server.send(303);
        return;
    }
    if (rejectedMsg.length()) {
        renderSettings(TF(T_set_saved_except, rejectedMsg), true, 400);
        return;
    }
    server.sendHeader("Location", "/api/settings?saved=1");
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

void handleSettingsBackup()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
    if (!requireAuth() || !requireSameOrigin()) return;
    const bool secrets = server.arg("secrets") == "1";
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char date[12] = "undated";
    struct tm lt;
    if (localTimeNow(lt)) strftime(date, sizeof(date), "%Y-%m-%d", &lt);
    JsonDocument doc(psramJsonAllocator());
    backupHeader(doc, FIRMWARE_VERSION, host, date, secrets);
    backupSensors(doc["sensors"].to<JsonArray>(), gLogicalSensors);   // the logical sensor table (version 2)
    captureSettings(doc["settings"].to<JsonObject>(), secrets);
    if (doc.overflowed()) { server.send(500, "text/plain", "JSON allocation failed"); return; }
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Disposition", String("attachment; filename=\"uwn-settings-") + host + "-" + date + ".json\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    ChunkedPrint out(server);
    serializeJsonPretty(doc, out);
    out.flush();
}

void handleSettingsRestore()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());   // meanwhile no new HTTPS request starts
    if (!requireAuth() || !requireSameOrigin()) return;
    JsonDocument in(psramJsonAllocator());
    const BackupCheck chk = deserializeJson(in, server.arg("backup")) ? BK_INVALID : backupCheck(in);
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
    String lsReport;
    std::unique_ptr<LogicalSensorTable> t;
    if ((in["version"] | 0) >= 2) {
        t.reset(new (std::nothrow) LogicalSensorTable());
        int skipped = 0;
        if (t && backupReadSensors(in["sensors"], *t, &skipped)) {
            if (!lsEqual(gLogicalSensors, *t)) {
                pending.sensors = t.get();
                lsReport = String("sensors: ") + t->count();
            }
            if (skipped) lsReport += String(lsReport.length() ? ", " : "sensors: ") + skipped + " skipped";
        }
    } else {
        backupDropV1Refs(set);
    }
    // what changes, against the settings as they are now
    JsonDocument cur(psramJsonAllocator()), changes(psramJsonAllocator());
    captureSettings(cur.to<JsonObject>(), false);
    const int n = backupPrepare(set, cur.as<JsonObjectConst>(), changes.to<JsonArray>(),
                                [](const char* key, const char* v) { return secretValue(key) == v; });
    String list;
    for (JsonObjectConst c : changes.as<JsonArrayConst>()) {
        if (list.length()) list += ", ";
        list += c["key"].as<const char*>();
        if (c["secret"]) { list += " (***)"; continue; }
        list += ": &ldquo;"; appendEscaped(list, c["old"] | ""); list += "&rdquo; &rarr; &ldquo;";
        appendEscaped(list, c["new"] | ""); list += "&rdquo;";
    }
    if (lsReport.length()) list = lsReport + (list.length() ? ", " : "") + list;
    set["form"] = "1";
    gRestoreReport = n || lsReport.length() ? TF(T_set_bk_changed, String(n + (lsReport.length() ? 1 : 0))) + " " + list
                                            : String(T(T_set_bk_nochange));
    gFormOverride = set;
    gPendingRestore = &pending;
    handleSettingsPost();   // validates, saves, restarts if a restart field changed
    gPendingRestore = nullptr;
    gFormOverride = JsonObjectConst();
    if (!pending.accepted) gRestoreReport = "";   // refused (busy): nothing changed, nothing to report
}

// Firmware upload from the settings page (System tab), POST /api/ota:
// multipart field "firmware". Same streaming handler as the config portal
// (ota_upload.h: application image, or the -factory image with this node's
// partition table; anything else is refused before a byte is written).
// Only with an admin password (Digest) and from the node's own pages
// (same-origin). ?js=1 (the page's XHR with a progress bar): plain-text
// answer; without JavaScript the browser posts the form and gets a page.
// Success: restart after the answer (systemRestart() saves the rain
// statistics and records).
bool otaWebAuthorized()
{
    return gCfg.webAdminPass[0] && server.authenticate("admin", gCfg.webAdminPass) && sameOriginRequest();
}

// ---- history backup (history_backup_esp.h) ----
void handleHistoryBackup()
{
    selectLanguage();
    if (webBusyRefused()) return;   // tls_gate.h: an HTTPS request runs and the heap is low
    WebHeavyGuard heavy(millis());
    if (!requireAuth() || !requireSameOrigin()) return;
    size_t n = 0;
    uint8_t* file = historyBackupBuild(n, FIRMWARE_VERSION);
    if (!file) { server.send(503, "text/plain; charset=utf-8", T(T_set_hb_no_clock)); return; }
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    char date[12] = "undated";
    struct tm lt;
    if (localTimeNow(lt)) strftime(date, sizeof(date), "%Y-%m-%d", &lt);
    server.sendHeader("Cache-Control", "no-store");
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
        hbUpOk = false;
    }
}

void handleHistoryRestoreDone()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) { hbUpFree(); return; }
    String msg, report;
    uint8_t parts = 0, failed = 0;
    HistoryRestoreResult r = HR_INVALID;
    if (hbUpTooBig) msg = T(T_set_hb_too_big);
    else if (!hbUpOk || !hbUpLen) msg = T(T_set_hb_invalid);
    else {
        r = historyBackupRestore(hbUpBuf, hbUpLen, parts, failed);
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
    if (r == HR_OK) html += "<meta http-equiv='refresh' content='30;url=/status'>";
    else { html += "<p><a href='/api/settings#system'>"; html += T(T_ota_back); html += "</a></p>"; }
    html += "</section></body></html>";
    html.finish();
    if (r == HR_OK) {   // storage is sealed now: the restart's flushes are refused, nothing overwrites the restored data
        restartReason = "history restored";
        restartAtMs = millis() + 1000;
        if (restartAtMs == 0) restartAtMs = 1;
    }
}

void handleOtaChunk()
{
    // "Install now" writes through the same OTA state in the upload task: a web
    // upload (even an unauthenticated one) must not touch it then - its start
    // and abort would free the buffers the install is writing into
    if (ghInstallRunning()) return;
    HTTPUpload& up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
        const bool ok = otaWebAuthorized();
        if (ok && rfTraceRunning()) rfTraceStop("firmware upload");   // its buffer and the radio log back off
        otaUploadStart(otaEspOps(), ok, "Web OTA");
    }
    else if (up.status == UPLOAD_FILE_WRITE)   otaUploadChunk(up.buf, up.currentSize);
    else if (up.status == UPLOAD_FILE_END)     otaUploadFinish();
    else if (up.status == UPLOAD_FILE_ABORTED) otaUploadAbort();
}

void handleOtaDone()
{
    selectLanguage();
    if (ghInstallRunning()) {   // see handleOtaChunk(): the OTA state belongs to "Install now"
        server.send(409, "text/plain; charset=utf-8", T(T_ota_install_busy));
        return;
    }
    // the whole request is in: only now may a checked image become the boot one
    const bool allowed = gCfg.webAdminPass[0] && otaWebAuthorized();
    if (allowed) otaUploadCommit();
    else         otaUploadAbort();
    const OtaOutcome o = otaUploadOutcome();
    const String why = otaUploadError();   // before the reset, which clears it
    otaUploadReset();
    if (!gCfg.webAdminPass[0]) {   // never without a password: the portal (own AP, button) is the fallback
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
            html += "<p><a href='/api/settings#system'>"; html += T(T_ota_back); html += "</a></p>";
        }
        html += "</section></body></html>";
        html.finish();
    }
    if (o == OTA_OUT_OK) {
        restartReason = "firmware update (web)";
        restartAtMs = millis() + 1000;
        if (restartAtMs == 0) restartAtMs = 1;
    }
}

// "Install now" (Settings -> System, gh_update.h): POST /api/ota/github (v = the
// offered version) starts it in the upload task, GET /api/ota/github is polled:
// {"state":0 idle|1 running|2 failed|3 done,"done":bytes,"total":bytes,"msg":"..."}.
void handleGhInstallStart()
{
    selectLanguage();
    if (!gCfg.webAdminPass[0]) {   // like the upload: never without a password
        server.send(403, "text/plain; charset=utf-8", T(T_ota_need_password));
        return;
    }
    if (!requireAuth() || !requireSameOrigin()) return;
    if (otaUploadActive() || !ghInstallRequest(formArg("v").c_str())) {
        server.send(409, "text/plain; charset=utf-8", T(T_ota_install_busy));
        return;
    }
    server.send(202, "text/plain", "started");
}

void handleGhInstallState()
{
    selectLanguage();
    if (!requireAuth()) return;
    const GhInstallStatus st = ghInstallStatus();
    JsonDocument j;
    j["state"] = (int)st.state;
    j["done"]  = st.done;
    j["total"] = st.total;
    j["msg"]   = st.state == GH_INST_FAILED ? TF(T_ota_failed, st.msg) : String(st.msg);
    String out;
    serializeJson(j, out);
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", out);
}

// "Test connection" of a TTN network sensor (settings, Sensors): POST /api/net/test
// takes the slot's fields of the form (nothing is saved; an empty API key = the
// stored one), the upload task makes one request, GET /api/net/test is polled
// for the result: {"state":0|1|2,"text":"..."} (plain text lines, the page
// shows them with textContent).
void handleNetTestStart()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
    const int i = formArg("slot").toInt();
    std::unique_ptr<NetSlotCfg> d(new (std::nothrow) NetSlotCfg());
    if (!d) { server.send(503, "text/plain", "low memory"); return; }
    if (i < 0 || i >= NET_SLOTS || !netSlotFromForm(i, *d) || !netTtnCfgValid(*d) || !netTtnTestStart(*d)) {
        server.send(400, "text/plain; charset=utf-8", T(T_set_net_test_failed));
        return;
    }
    server.send(202, "text/plain", "started");
}

void handleNetTestResult()
{
    selectLanguage();
    if (!requireAuth()) return;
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
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", out);
}

// "Send test" buttons of the Alarms tab: the tab's fields are applied (so an
// unsaved channel works), then one test message is queued for the channel.
void handleAlarmTest()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
    String rejected;
    applyAlarmForm(rejected);
    alarmsTest((uint8_t)server.arg("testch").toInt());
    server.sendHeader("Location", "/api/settings?test=1#alarms");
    server.send(303);
}

// The Alarms tab's own form (form='aform').
void handleAlarmSave()
{
    selectLanguage();
    if (!requireAuth() || !requireSameOrigin()) return;
    String rejected;
    applyAlarmForm(rejected);
    if (rejected.length()) { renderSettings(TF(T_set_saved_except, rejected), true, 400); return; }
    server.sendHeader("Location", "/api/settings?saved=1#alarms");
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
        const int e = lsFindByInternalId(gLogicalSensors, internalId);   // web task: the table's only writer, no lock needed
        if (e < 0) return 0;
        snprintf(customId, LS_CUSTOM_ID_MAX + 1, "%s", gLogicalSensors.s[e].customId);
        return gLogicalSensors.s[e].radioId;
    });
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
        if (!gCfg.wifiEn || !gCfg.webApiEn) {
            if (serverStarted) {
                server.stop();
                serverStarted = false;
                mdnsStop();
            }
        } else if (!serverStarted && !apiStopped && (wifiIsConnected() || apIsActive())) {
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
        // captive DNS of the own access point: under the mutex too, so webApiStop() closes it safely
        apDnsService(serverStarted && !apiStopped);
        xSemaphoreGive(serverMutex);

        // Deferred restart after a restart-requiring settings save (see
        // handleSettingsPost()) — the response has been sent by now.
        // A WiFi change test runs first (it would be cut short otherwise).
        if (restartAtMs && (long)(millis() - restartAtMs) >= 0 && !wifiChangeBusy()) systemRestart(restartReason);

        // only state changes here: no request waits on this loop - but the
        // captive DNS does (a phone fires a burst of lookups when it joins)
        vTaskDelay((apIsActive() ? 20 : 50) / portTICK_PERIOD_MS);
    }
}

} // namespace

// Unknown path: a short page in the visitor's language with the links.
void handleNotFound()
{
    selectLanguage();
    server.send(404, "text/plain; charset=utf-8", TF(T_c_not_found, server.uri()));
}

// The portal's decoder download and wind-direction calibration
// (portal_pages.h). The decoder is public, as in the portal (no secrets);
// the calibration is a setting: admin login, same-origin for the save, and
// only on a board with a vane input.
void handleDecoder()
{
    portalSendDecoder(server);
}

bool calibrateAllowed()
{
    selectLanguage();
    if (!boardPcbAllowed()) { handleNotFound(); return false; }
    return requireAuth();
}

void handleCalibratePage()
{
    if (calibrateAllowed()) portalSendCalibratePage(server);
}

void handleCalibrateSample()
{
    if (calibrateAllowed()) portalSendCalibrateSample(server);
}

void handleCalibrateSave()
{
    if (!calibrateAllowed() || !requireSameOrigin()) return;
    if (portalHandleCalibrateSave(server)) dbgSerial.printf("Web: wind-direction calibration saved (%d positions)\n", gCfg.windDirCalCount);
}

void webApiSetup()
{
    server.on("/",             HTTP_GET,  handleChartPage);
    server.on("/status",       HTTP_GET,  handleStatusPage);
    server.on("/chart",        HTTP_GET,  handleChartRedirect);
    server.on("/api/data",     HTTP_GET,  handleApiData);
    server.on("/api/info",     HTTP_GET,  handleApiInfo);
    server.on("/metrics",      HTTP_GET,  handleMetrics);
    server.on("/api/events",   HTTP_GET,  handleApiEvents);
    server.on("/api/records",  HTTP_GET,  handleApiRecords);
    server.on("/api/time",     HTTP_POST, handleApiTime);
    server.on("/manifest.webmanifest", HTTP_GET, handleManifest);
    server.on("/sw.js",                HTTP_GET, handleServiceWorker);
    server.on("/icon-192.png",         HTTP_GET, handleIcon192);
    server.on("/icon-512.png",         HTTP_GET, handleIcon512);
    server.on("/icon-maskable-512.png", HTTP_GET, handleIconMaskable);
    server.on("/apple-touch-icon.png", HTTP_GET, handleAppleTouch);
    server.on("/apple-touch-icon-precomposed.png", HTTP_GET, handleAppleTouch);
    server.on("/favicon-32.png",       HTTP_GET, handleFavicon);
    server.on("/favicon.ico",          HTTP_GET, handleFavicon);
    server.on("/api/alarms",   HTTP_GET,  handleApiAlarms);
    server.on("/api/alarms/test", HTTP_POST, handleAlarmTest);
    server.on("/api/ota/github", HTTP_POST, handleGhInstallStart);
    server.on("/api/ota/github", HTTP_GET,  handleGhInstallState);
    server.on("/api/net/test", HTTP_POST, handleNetTestStart);
    server.on("/api/net/test", HTTP_GET,  handleNetTestResult);
    server.on("/api/alarms/save", HTTP_POST, handleAlarmSave);
    for (const char* uri : { "/api/data", "/api/info", "/metrics", "/api/history", "/api/records", "/api/alarms", "/api/events" })
        server.on(uri, HTTP_OPTIONS, handlePublicApiOptions);
    server.on("/api/settings", HTTP_GET,  handleSettingsGet);
    server.on("/api/settings", HTTP_POST, handleSettingsPost);
    server.on("/api/settings/backup",  HTTP_GET,  handleSettingsBackup);
    server.on("/api/display/preview",  HTTP_POST, handleDisplayPreview);
    server.on("/api/display/saver",    HTTP_POST, handleSaverPreview);
    server.on("/api/display/wake",     HTTP_POST, handleDisplayWake);
    server.on("/api/placeholders",     HTTP_GET,  handlePlaceholders);
    server.on("/api/computed/check",   HTTP_POST, handleComputedCheck);
    server.on("/api/settings/rfsensors", HTTP_GET, handleRfSensorTable);
    server.on("/api/settings/reset", HTTP_POST, handleSettingsReset);
    server.on("/api/diag/crash",     HTTP_POST, handleCrashTest);
    server.on("/api/system/reset",   HTTP_POST, handleSystemReset);
    server.on("/api/diag/coredump",  HTTP_GET,  handleCoreDump);
    server.on("/api/https/certificate", HTTP_GET,  handleHttpsCertificate);
    server.on("/api/https/regenerate",  HTTP_POST, handleHttpsRegenerate);
    server.on("/api/settings/restore", HTTP_POST, handleSettingsRestore);
    server.on("/api/ota",      HTTP_POST, handleOtaDone, handleOtaChunk);
    server.on("/api/log",       HTTP_GET,  handleLogPage);
    server.on("/api/log/raw",   HTTP_GET,  handleLogRaw);
    server.on("/api/log/clear", HTTP_POST, handleLogClear);
    server.on("/api/davis/log", HTTP_GET,  handleDavisLog);
    server.on("/api/rf/trace",  HTTP_GET,  handleRfTraceGet);
    server.on("/api/rf/trace",  HTTP_POST, handleRfTracePost);
    server.on("/api/rf/sensor", HTTP_POST, handleRfSensorPost);
    server.on("/api/history",        HTTP_GET,  handleApiHistory);
    server.on("/api/history/remove", HTTP_POST, handleHistoryRemove);
    server.on("/api/history/backup", HTTP_GET,  handleHistoryBackup);
    server.on("/api/history/restore", HTTP_POST, handleHistoryRestoreDone, handleHistoryRestoreChunk);
    server.on("/help",         HTTP_GET,  handleHelp);
    server.on("/help.md",      HTTP_GET,  handleHelpMd);
    server.on("/setup",        HTTP_GET,  handleSetupPage);
    server.on("/setup/done",   HTTP_POST, handleSetupDone);
    server.on("/decoder",      HTTP_GET,  handleDecoder);
    server.on("/calibrate",        HTTP_GET,  handleCalibratePage);
    server.on("/calibrate/sample", HTTP_GET,  handleCalibrateSample);
    server.on("/calibrate/save",   HTTP_POST, handleCalibrateSave);
    server.onNotFound(handleNotFound);
    server.onPreRoute(webPreRoute);

    // Priority 1 == the main loop task's own priority (Arduino's default
    // "loopTask"). The handlers run on the server's task (12 KB stack,
    // http_server.cpp); this one starts / stops it and calls
    // systemRestart() (saves rain statistics and records to NVS).
    xTaskCreatePinnedToCore(webApiTask, "webApi", 8192, nullptr, 1, &webApiTaskHandle, 0);
}

void webApiStop()
{
    // serverMutex's initializer runs as part of this file's static
    // construction, before any function in it — including this one — can be
    // called from elsewhere, so it's always valid here even though
    // webApiSetup() (which spawns webApiTask) may not have run yet. That
    // matters because main.cpp documents this exact function as being
    // called on the first-boot portal path before webApiSetup() is reached.
    xSemaphoreTake(serverMutex, portMAX_DELAY);
    apiStopped = true;
    apDnsService(false);   // port 53 free for the portal's DNS server
    if (serverStarted) {
        server.stop();
        serverStarted = false;
        mdnsStop();
        dbgSerial.println("Web API stopped (port 80 freed for the config portal).");
    }
    xSemaphoreGive(serverMutex);

    // Stopping the server once isn't enough on its own anymore: webApiTask
    // keeps polling every ~5 ms on its own core and would just call
    // server.begin() again the next time it sees wifiEn/webApiEn still set
    // and WiFi still connected (plausible during the portal in AP+STA mode)
    // — reopening exactly the port-80 conflict with WiFiManager's own
    // captive-portal server that this function exists to prevent. Every
    // caller of webApiStop() (button long-press, first boot, downlink 0x03
    // — all via main.cpp's openPortalSaveAndRestart()) heads into
    // ESP.restart() regardless of outcome, so a one-way suspend (never
    // resumed) is correct here, not just a "pause". Guard against a null
    // handle: on the first-boot path this can run before webApiSetup() has
    // created the task at all, and vTaskSuspend(NULL) means "suspend the
    // *calling* task", not "no-op" — passing it unguarded here would freeze
    // the main task instead of the (nonexistent) web task.
    if (webApiTaskHandle) vTaskSuspend(webApiTaskHandle);
}
