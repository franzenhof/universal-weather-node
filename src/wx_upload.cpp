#include "lock_diag.h"
#include "ota_upload.h"
#include "hash_util.h"
#include "fw_update.h"
#include "locks.h"
#include "storage_blob.h"
#include "psram_json.h"
#include "wx_upload.h"
#include "wx_targets.h"
#include "uwn_link_run.h"
#include "counter.h"
#include "counter_store.h"
#include "globals.h"
#include "time_sync.h"
#include "wifi_mqtt.h"
#include "generated_version.h"
#include "reset_history.h"
#include <esp_task_wdt.h>
#include "serial_log.h"
#include "sources.h"
#include "station_table.h"
#include "derived.h"
#include "history.h"
#include "board_io.h"
#include "sensors.h"
#include "rain_stats.h"
#include "system_restart.h"
#include "lora_transport.h"
#include "awekas.h"
#include "extra_values.h"
#include "records.h"
#include "out_status.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "alarms.h"
#include "notify.h"
#include "custom_upload.h"
#include "cmx_json.h"
#include "ph_live.h"
#include "wx_formats.h"
#include "wx_requests.h"
#include "out_fields_run.h"
#include "out_refs_store.h"
#include "psram.h"
#include "tls_gate.h"
#include "http_ok.h"
#include "backoff.h"
#include "influx.h"
#include "influx_queue.h"
#include "weewx_out.h"
#include "net_json.h"
#include "http_util.h"
#include "gh_update.h"
#include "rf_trace.h"
#include <esp_mac.h>
#include <mbedtls/md5.h>
#include <mbedtls/sha256.h>
#include <string>
#include <optional>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "storage_write.h"
#include <esp_timer.h>
#include <esp_heap_caps.h>

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include "conn_error.h"
#include "i18n.h"
#include <PubSubClient.h>
#include <MD5Builder.h>
#include <esp_attr.h>
#include <stddef.h>
#include <functional>
#include "http_chunked.h"
#include "http_deadline.h"
#include "dns_resolve.h"
#include <lwip/sockets.h>
#include <atomic>
#include <memory>
#include <new>

// The status slots (out_status.h) are laid out by hand: one per weather
// network, per alarm channel without MQTT, per custom upload.
static_assert((size_t)(OUT_NOTIFY_FIRST - OUT_WX_FIRST) == WX_TARGET_COUNT, "out_status.h: one slot per weather network");
static_assert(OUT_CUSTOM_FIRST - OUT_NOTIFY_FIRST == AC_COUNT - 1, "out_status.h: one slot per alarm channel (not MQTT)");
static_assert(OUT_INFLUX - OUT_CUSTOM_FIRST == CUSTOM_UPLOADS, "out_status.h: one slot per custom upload");

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

namespace {

// Unit conversions, same constants as weather-data-bridge's common.py.
constexpr float MS_TO_KMH = WX_MS_TO_KMH;

constexpr uint32_t HTTP_CONNECT_TIMEOUT_MS = 5000;
constexpr uint16_t HTTP_TIMEOUT_MS         = 8000;
constexpr uint32_t TLS_HANDSHAKE_TIMEOUT_S = 8;
constexpr unsigned long CWOP_READ_TIMEOUT_MS = 5000;   // banner / login answer of APRS-IS

// A network's upload window: one FieldWindowFb per field of its table (out_window.h), PSRAM, under wxMutex. Fed once per
// measurement cycle from the fields' references (out_fields_run.h), taken and cleared at the upload.
using Reading = WxReading;

struct Target {
    WxTargetStatus st;
    FieldWindowFb* win;             // OF_FIELDS_MAX entries (wxUploadSetup)
    unsigned long  windowStartMs;   // 0 = window not started yet (static storage: zero-initialized)
};

enum TargetIdx { T_AWEKAS = WXT_AWEKAS, T_WU = WXT_WU, T_WCLOUD = WXT_WCLOUD, T_WNETPRO = WXT_WNETPRO, T_WINDY = WXT_WINDY, T_OSEM = WXT_OSEM,
                 T_WOW = WXT_WOW, T_CWOP = WXT_CWOP, T_HWA = WXT_HWA };
static_assert((size_t)WXT_COUNT == WX_TARGET_COUNT, "wx_targets.h: one entry per weather network");

// Wind for every network: WMO-style 10-min values from the wind ring
// (main.cpp) - 10-min mean, highest 3-s gust and vector-mean direction of the
// last 10 minutes - independent of each network's upload interval, so the
// station is comparable with others. Updated every base cycle (wxMutex).
WindStats wind10;

Target targets[WX_TARGET_COUNT] = {
    { { "AWEKAS" } },
    { { "Weather Underground" } },
    { { "Weathercloud" } },
    { { "Wetternetzwerk.pro" } },
    { { "Windy" } },
    { { "openSenseMap" } },
    { { "Met Office WOW" } },
    { { "CWOP" } },
    { { "HetWeerActueel" } },
};

// Guards targets[] (aggregators + status), rtcRain and the upload-related
// Config fields — see wxUploadLock() in the header. pushCycle runs on the
// main loop task, the upload loop on its own task, the status page on the
// web server task.
SemaphoreHandle_t wxMutex = xSemaphoreCreateMutex();
// the order check of locks.h (a leaf) around every take / give
inline void wxTake() { lockOrderEnter(LOCK_LEAF); lockTake(wxMutex, "wx data"); }
inline void wxGive() { xSemaphoreGive(wxMutex); lockOrderLeave(LOCK_LEAF); }

// Rain/sunshine bookkeeping (rain_stats.h): today and yesterday in local
// days, the last rain, rain this week/month/year and what was collected
// while the clock was unknown. RTC_NOINIT_ATTR: lives in RTC RAM, which
// survives a software restart/watchdog reset (unlike normal RAM), but not a
// power cycle - so a reboot mid-day doesn't drop the totals, without writing
// anything to flash. The bridge solves the same problem by re-reading its
// database on start.
//
// RTC_NOINIT variables have no fixed address: the linker places .rtc_noinit
// right after .rtc.data (LoRaWAN session etc.) in link order, so a firmware
// that adds/changes an RTC variable placed before these (or within this
// file) moves them - after such an OTA update the magic/check no longer
// matches and the RTC copy is dropped (seen on the update to 2.0.0-rc.2,
// whose new week/month/year part moved the daily part by 32 bytes: "rain
// since start" in sensors.cpp kept its address and survived, yesterday/last
// rain were lost). Hence (a) all of it in ONE RTC_NOINIT object, so adding
// variables in this file can't reorder its parts - in the same order and
// layout as the separate variables of 2.0.0-rc.2 (periods, pending, daily at
// +0/+32/+48), so the update from rc.2 keeps them - and (b) with
// gCfg.rainPersist a flash copy (cfgdata NVS, namespace "rainstat",
// RAIN_BLOB_* in rain_stats.h) written at most hourly when changed, at the
// day roll-over / a new period and right before every planned restart
// (systemRestart() -> rainStatsFlush()); used at boot when the RTC copy is
// not valid (power loss, moved layout). Each part keeps its magic and check.
struct DailyRain {
    uint32_t magic;
    int32_t  ymd;          // RainDaily (rain_stats.h), flat: layout of 2.0.0-rc.2
    float    mm;
    int32_t  prevYmd;
    float    prevMm;
    float    sunSec;
    float    prevSunSec;
    int64_t  lastRainEpoch;
    uint32_t check;
};
constexpr uint32_t DAILY_RAIN_MAGIC = 0x52414E32;  // "RAN2"

// Rain/sunshine collected while the clock is unknown (after a restart,
// before the first NTP sync): the date in DailyRain is the one from before
// the restart, so these can't be added to it yet - the roll-over adds them
// to "today" once the date is known. Without this, a sync on a new day moved
// everything since the restart into "yesterday".
struct PendingRain {
    uint32_t magic;
    float    mm;
    float    sunSec;
    uint32_t check;
};
constexpr uint32_t PENDING_RAIN_MAGIC = 0x524E5031;  // "RNP1"

// Rain this week / month / year.
struct PeriodRain {
    uint32_t    magic;
    RainPeriods p;
    uint32_t    check;
};
constexpr uint32_t PERIOD_RAIN_MAGIC = 0x52505731;  // "RPW1"

// Wind run today and the current rain event (rain_stats.h RainExtra), appended
// after the 2.0.0-rc.2 parts: an older RTC content has no valid one (starts empty).
struct ExtraRain {
    uint32_t  magic;
    RainExtra x;
    uint32_t  check;
};
constexpr uint32_t EXTRA_RAIN_MAGIC = 0x52584531;  // "RXE1"

// The week / month / year of the sunshine and the wind run, and the wind run of yesterday (rain_stats.h RainExt, step 4e V8), appended
// after the older parts: the RTC content of an older firmware has no valid one (derived from the record then).
struct ExtRain {
    uint32_t magic;
    RainExt  e;
    uint32_t check;
};
constexpr uint32_t EXT_RAIN_MAGIC = 0x52584534;  // "RXE4"

struct RainRtc {
    PeriodRain  periods;   // +0
    PendingRain pending;   // +32
    DailyRain   daily;     // +48 (8-aligned)
    ExtraRain   extra;     // +96
    ExtRain     ext;       // +128
};
static_assert(offsetof(RainRtc, pending) == 32 && offsetof(RainRtc, daily) == 48 && offsetof(RainRtc, extra) == 96,
              "RTC layout of 2.0.0-rc.2 (keeps the totals over the update from it)");
RTC_NOINIT_ATTR RainRtc rtcRainState;
DailyRain&   rtcRain    = rtcRainState.daily;
PendingRain& rtcPending = rtcRainState.pending;
PeriodRain&  rtcPeriods = rtcRainState.periods;
ExtraRain&   rtcExtra   = rtcRainState.extra;
ExtRain&     rtcExt     = rtcRainState.ext;

// NVS copy: one blob (rain_stats.h, version 2: daily + periods + pending).
// Same key as the version 1 blob (periods only) of older firmware: that one
// is read and migrated, and overwritten in place by the next write.
constexpr const char* RAIN_NVS_NAMESPACE = "rainstat";
constexpr const char* RAIN_NVS_KEY       = "periods";   // the version 3 blob (the previous firmware's), written alongside
constexpr const char* RAIN_NVS_KEY4      = "rainrec4";  // the version 4 blob (rain_stats.h)

// Guards rainSave and the NVS writes of the rain record (main loop task's
// pushCycle and rainStatsFlush() from any task). Lock order: rainNvsMutex,
// then wxMutex.
SemaphoreHandle_t rainNvsMutex = xSemaphoreCreateMutex();
RainSaveState rainSave;
bool          rainReady = false;   // wxUploadSetup() has validated/restored the record

// FNV-1a over everything but the trailing check word (hash_util.h).

uint32_t dailyRainCheck(const DailyRain& r)     { return fnv1a(&r, offsetof(DailyRain, check)); }
uint32_t pendingRainCheck(const PendingRain& r) { return fnv1a(&r, offsetof(PendingRain, check)); }
uint32_t periodRainCheck(const PeriodRain& r)   { return fnv1a(&r, offsetof(PeriodRain, check)); }
uint32_t extraRainCheck(const ExtraRain& r)     { return fnv1a(&r, offsetof(ExtraRain, check)); }
uint32_t extRainCheck(const ExtRain& r)         { return fnv1a(&r, offsetof(ExtRain, check)); }

void sealDailyRain()   { rtcRain.check = dailyRainCheck(rtcRain); }
void sealPendingRain() { rtcPending.check = pendingRainCheck(rtcPending); }
void sealPeriodRain()  { rtcPeriods.check = periodRainCheck(rtcPeriods); }
void sealExtraRain()   { rtcExtra.check = extraRainCheck(rtcExtra); }
void sealExtRain()     { rtcExt.check = extRainCheck(rtcExt); }

bool dailyRainOk()   { return rtcRain.magic == DAILY_RAIN_MAGIC && rtcRain.check == dailyRainCheck(rtcRain); }
bool pendingRainOk() { return rtcPending.magic == PENDING_RAIN_MAGIC && rtcPending.check == pendingRainCheck(rtcPending); }
bool periodRainOk()  { return rtcPeriods.magic == PERIOD_RAIN_MAGIC && rtcPeriods.check == periodRainCheck(rtcPeriods); }
bool extraRainOk()   { return rtcExtra.magic == EXTRA_RAIN_MAGIC && rtcExtra.check == extraRainCheck(rtcExtra); }
bool extRainOk()     { return rtcExt.magic == EXT_RAIN_MAGIC && rtcExt.check == extRainCheck(rtcExt); }

// Caller holds wxMutex.
RainRecord rainRecordNow()
{
    RainRecord r;
    r.d.ymd = rtcRain.ymd;           r.d.mm = rtcRain.mm;
    r.d.prevYmd = rtcRain.prevYmd;   r.d.prevMm = rtcRain.prevMm;
    r.d.sunSec = rtcRain.sunSec;     r.d.prevSunSec = rtcRain.prevSunSec;
    r.d.lastRainEpoch = rtcRain.lastRainEpoch;
    r.p = rtcPeriods.p;
    r.pendingMm = rtcPending.mm;
    r.pendingSunSec = rtcPending.sunSec;
    r.x = rtcExtra.x;
    r.e = rtcExt.e;
    return r;
}

// Caller holds wxMutex: stores r into RTC RAM (all parts, valid and sealed).
void rainRecordStore(const RainRecord& r)
{
    rtcRain.magic = DAILY_RAIN_MAGIC;
    rtcRain.ymd = r.d.ymd;           rtcRain.mm = r.d.mm;
    rtcRain.prevYmd = r.d.prevYmd;   rtcRain.prevMm = r.d.prevMm;
    rtcRain.sunSec = r.d.sunSec;     rtcRain.prevSunSec = r.d.prevSunSec;
    rtcRain.lastRainEpoch = r.d.lastRainEpoch;
    sealDailyRain();
    rtcPeriods.magic = PERIOD_RAIN_MAGIC;
    rtcPeriods.p = r.p;
    sealPeriodRain();
    rtcPending.magic = PENDING_RAIN_MAGIC;
    rtcPending.mm = r.pendingMm;
    rtcPending.sunSec = r.pendingSunSec;
    sealPendingRain();
    rtcExtra.magic = EXTRA_RAIN_MAGIC;
    rtcExtra.x = r.x;
    sealExtraRain();
    rtcExt.magic = EXT_RAIN_MAGIC;
    rtcExt.e = r.e;
    sealExtRain();
}

int64_t uptimeSec() { return esp_timer_get_time() / 1000000LL; }

// The flash copy: the version 4 blob and the version 3 blob under the old key (rain_stats.h rainBlobsChoose() picks the newer one)
bool loadRainNvs(RainRecord& out, int& version)
{
    Preferences prefs;
    if (!prefs.begin(RAIN_NVS_NAMESPACE, true, "cfgdata")) return false;   // never written
    BlobRaw b4(prefs, RAIN_NVS_KEY4, RAIN_BLOB4_SIZE);
    BlobRaw b3(prefs, RAIN_NVS_KEY, RAIN_BLOB_SIZE);
    version = rainBlobsChoose(b4.ok() ? b4.data() : nullptr, b4.size(), b3.ok() ? b3.data() : nullptr, b3.size(), out);
    prefs.end();
    return version != 0;
}

bool writeRainNvs(const RainRecord& r)
{
    StorageWrite w(RAIN_NVS_NAMESPACE);   // storage_write.h: refused once a reset sealed the storage
    if (!w.ok()) return false;
    uint8_t buf3[RAIN_BLOB_SIZE], buf4[RAIN_BLOB4_SIZE];
    rainBlobEncode(r, buf3);
    rainBlobEncode4(r, buf4);
    // the old blob first: a failed second write leaves a version 4 copy that differs from it, and the next start takes the old one
    return blobSave(w.prefs(), RAIN_NVS_KEY, buf3, sizeof(buf3)) && blobSave(w.prefs(), RAIN_NVS_KEY4, buf4, sizeof(buf4));
}

// Caller holds wxMutex. Rolls the record over onto the current local date
// (rain_stats.h: today -> yesterday, new week/month/year, the rain collected
// while the clock was unknown into today) - at worst off by whatever fell
// between midnight and the first sync after a reboot.
// Returns false (nothing changed) while the clock is unknown.
bool rollDailyRain()
{
    struct tm lt;
    if (!localTimeNow(lt)) return false;
    RainRecord r = rainRecordNow();
    if (rainRecordRoll(r, lt)) rainRecordStore(r);
    return true;
}

// Caller holds wxMutex: true if the stored "yesterday" date is the day before today.
bool prevIsYesterday()
{
    struct tm lt;
    if (!localTimeNow(lt) || rtcRain.prevYmd == 0) return false;
    return rainYmdDayNumber(rainYmd(lt)) - rainYmdDayNumber(rtcRain.prevYmd) == 1;
}

// Caller holds wxMutex.
void targetConfig(int idx, bool& enabled, int& intervalSec)
{
    enabled = wxTargetEnabled(gCfg, idx);   // wx_targets.h
    switch (idx) {
        case T_AWEKAS:  intervalSec = gCfg.awekasIntervalSec;  break;
        case T_WU:      intervalSec = gCfg.wuIntervalSec;      break;
        case T_WCLOUD:  intervalSec = gCfg.wcloudIntervalSec;  break;
        case T_WNETPRO: intervalSec = gCfg.wnetproIntervalSec; break;
        case T_WINDY:   intervalSec = gCfg.windyIntervalSec;   break;
        case T_WOW:     intervalSec = gCfg.wowIntervalSec;     break;
        case T_CWOP:    intervalSec = gCfg.cwopIntervalSec;    break;
        case T_HWA:     intervalSec = gCfg.hwaIntervalSec;     break;
        default:        intervalSec = gCfg.osemIntervalSec;    break;
    }
}

String formatTime(const char* fmt, bool utc)
{
    time_t now = time(nullptr);
    struct tm t;
    if (utc) gmtime_r(&now, &t);
    else localTimeOf(now, t);
    char buf[24];
    strftime(buf, sizeof(buf), fmt, &t);
    return String(buf);
}

// Credentials/settings copied out under wxMutex, so the actual (slow) HTTP
// request runs without holding it.
using Creds = WxCreds;

// --- Per-network request builders: wx_requests.cpp (pure, golden fixtures). Here only what needs the device: the clock, the MD5
// of the AWEKAS password and the extra values. ---

void clockNow(WxClock& t)
{
    strlcpy(t.awekasDate, formatTime("%d.%m.%Y", false).c_str(), sizeof t.awekasDate);
    strlcpy(t.awekasTime, formatTime("%H:%M", false).c_str(), sizeof t.awekasTime);
    strlcpy(t.utc, formatTime("%Y-%m-%d %H:%M:%S", true).c_str(), sizeof t.utc);
}

// The base URLs of the networks: "needs TLS" comes from them (urlIsHttps), the requests are built on the same strings.
constexpr const char* WX_WU_URL    = "https://weatherstation.wunderground.com/weatherstation/updateweatherstation.php";
constexpr const char* WX_WNPRO_URL = "http://api.wetternetzwerk.pro/weatherstation/updateweatherstation.php";
constexpr const char* WX_OSEM_URL  = "https://api.opensensemap.org/boxes/";
const char* targetBaseUrl(int idx)
{
    switch (idx) {
        case T_AWEKAS: return WX_AWEKAS_URL;
        case T_WU:     return WX_WU_URL;
        case T_WCLOUD: return WX_WCLOUD_URL;
        case T_WINDY:  return WX_WINDY_URL;
        case T_OSEM:   return WX_OSEM_URL;
        case T_WOW:    return WX_WOW_URL;
        case T_CWOP:   return "";   // APRS-IS over plain TCP
        case T_HWA:    return WX_HWA_URL;
        default:       return WX_WNPRO_URL;
    }
}

String awekasUrl(const Reading& r, const Creds& c, const ExtraValues& x)
{
    MD5Builder md5;
    md5.begin();
    md5.add(c.key);
    md5.calculate();
    String pass = md5.toString();
    WxClock t;
    clockNow(t);
    char flag[16];
    awekasSoftwareFlag(FIRMWARE_VERSION, flag, sizeof(flag));
    return String(wxAwekasUrl(r, c, x, t, pass.c_str(), flag).c_str());
}

String wuStyleUrl(const char* base, const Reading& r, const Creds& c, const ExtraValues& x)
{
    WxClock t;
    clockNow(t);
    return String(wxWuStyleUrl(base, r, c, x, t).c_str());
}

String wcloudUrl(const Reading& r, const Creds& c, const ExtraValues& x)
{
    WxClock t;
    clockNow(t);
    return String(wxWcloudUrl(r, c, x, t).c_str());
}

String windyUrl(const Reading& r, const Creds& c) { return String(wxWindyUrl(r, c, FIRMWARE_VERSION).c_str()); }
String osemBody(const Reading& r, const Creds& c) { return String(wxOsemBody(r, c).c_str()); }
String urlEncode(const char* s) { return String(wxUrlEncode(s).c_str()); }

// The start of a reply body, for a status text or an "OK" check: at most
// maxBytes, never the whole body - getString() reserves a server-chosen
// Content-Length up front and reads a chunked / unbounded body to the end,
// which a large error page or a hostile endpoint would turn into memory
// pressure and a long block of the upload task. The rest is discarded by
// http.end() (no connection reuse). A chunked reply's first chunk-size line is
// dropped (the start of its data is what matters here).
// The last request of the helpers below in plain words (conn_error.h; the
// upload task alone makes them): the HTTP status, or for a connection that
// did not open a test connection's reason (refused, no answer, DNS ...) and,
// when that one works, the TLS error.
ConnErr httpErr;

void noteHttp(int code, const char* url, int tlsErr)
{
    httpErr = ConnErr();
    httpErr.codeKind = CC_HTTP;
    httpErr.code = code;
    httpErr.kind = connErrFromHttpClient(code);
    char host[96];
    uint16_t port = 0;
    bool tls = false;
    if (!connUrlHostPort(url, host, sizeof(host), port, tls)) return;
    httpErr.port = port;
    if (code != HTTPC_ERROR_CONNECTION_REFUSED) return;   // any failed connect: find out why
    const ConnErr p = connProbe(host, port, HTTP_CONNECT_TIMEOUT_MS);
    httpErr.ip = p.ip;
    httpErr.sysKind = p.sysKind;
    httpErr.sys = p.sys;
    if (p.kind != CE_NONE) httpErr.kind = p.kind;
    else if (tls && tlsErr) { httpErr.kind = connErrFromTls(tlsErr); httpErr.sysKind = CS_TLS; httpErr.sys = tlsErr; }
    else httpErr.kind = CE_RETRY_OK;
}

// "<what> <host>: <sentence>: “reply” (HTTP 503)" in English for the log
void logHttpErr(const char* what, const char* url, const ConnErr& e, const char* reply)
{
    char host[96] = "", target[160], text[700];
    uint16_t port = 0;
    bool tls = false;
    connUrlHostPort(url, host, sizeof(host), port, tls);
    char hp[128];
    connErrTarget(host, 0, e.ip, hp, sizeof(hp));
    snprintf(target, sizeof(target), "%s %s", what, hp);
    connErrSentence(e, LANG_EN, target, connErrIsHttp(e.kind) ? reply : nullptr, text, sizeof(text));
    dbgSerial.printf("%s\n", text);
}

constexpr size_t REPLY_START_MAX = 256;
constexpr unsigned long REPLY_READ_MS = 3000;
String readReplyStart(HTTPClient& http, size_t maxBytes = REPLY_START_MAX)
{
    String out;
    NetworkClient* s = http.getStreamPtr();
    if (!s) return out;
    const int size = http.getSize();   // -1 = not announced (chunked / until close)
    const size_t want = size >= 0 && (size_t)size < maxBytes ? (size_t)size : maxBytes;
    out.reserve(want);
    for (const unsigned long start = millis(); out.length() < want && millis() - start < REPLY_READ_MS;) {
        const int c = s->read();
        if (c >= 0) { out += (char)c; continue; }
        if (!s->connected()) break;
        delay(2);
    }
    if (size < 0) {   // chunked: "1a\r\n<data>" - drop the size line
        const int eol = out.indexOf("\r\n");
        bool hex = eol > 0 && eol <= 8;
        for (int i = 0; hex && i < eol; i++) hex = isxdigit((unsigned char)out[i]);
        if (hex) out.remove(0, eol + 2);
    }
    return out;
}

// One HTTP(S) request: every output goes through here (the weather networks,
// InfluxDB, the notifications / custom uploads, the update check, the TTN
// REST sensors). Plain or TLS by the URL; TLS is unverified (setInsecure) -
// encrypted, not authenticated, no CA bundle to keep up to date for a handful
// of upload hosts - unless `verified` is set (checked against ESP-IDF's root bundle, the common public CAs; needs the clock).
// The memory decision (tlsMayStart) is the caller's, made before the request
// is built; here the "TLS running" mark is held for the request (TlsSession).
struct HttpReq {
    const char*    url = nullptr;
    bool           post = false;
    const uint8_t* body = nullptr;          // POST body
    size_t         bodyLen = 0;
    const char*    contentType = nullptr;
    const char*    auth = nullptr;          // Authorization header, verbatim ("Token ...", "Basic ...")
    const char*    bearer = nullptr;        // Authorization: Bearer <bearer>
    const char*    accept = nullptr;
    bool           verified = false;        // TLS checked against ESP-IDF's root bundle (needs the clock)
    int*           tlsError = nullptr;      // if the request failed: the TLS stack's error code (0 = none)
    bool           wholeBody = false;       // HTTP/1.1 (TTN refuses 1.0, 426), the whole 200 reply (chunked is decoded) into `body`
    std::function<void(Stream&)> onBody;    // reads a 200 reply straight from the stream; any other reply is not read then
    size_t         replyMax = REPLY_START_MAX;   // without onBody / wholeBody: the start of the reply, this many bytes
    const char*    what = "request";        // TLS heap log label
    bool*          beginFailed = nullptr;   // set: a URL the client refuses is reported here, not noted in httpErr
};

// The overall deadline of one request (http_deadline.h): a few esp_timer slots created once and never deleted, so a callback that
// is already on its way can never meet a freed timer. The callback cuts the client's socket with shutdown(), which makes the
// blocking read of the upload task return; the task notices the cut when it is back, logs it and goes on. The client object is
// only touched under the slot's mutex and only while `armed`; cancel() clears `armed` under the same mutex and runs before the
// client is destroyed. The fd is read live (fd() of both the plain and the TLS client), because the socket only exists once the
// connect is done: the one race left is the instant of an internal HTTPClient stop() at the very second the deadline runs out.
class RequestDeadline {
public:
    RequestDeadline(const NetworkClient* client, bool streamed)
    {
        slot_ = acquire();
        if (!slot_) return;                                  // all slots busy: no deadline (the socket timeouts still apply)
        xSemaphoreTake(slot_->mtx, portMAX_DELAY);
        slot_->client = client;
        slot_->streamed = streamed;
        slot_->started = false;
        slot_->fired = false;
        slot_->t0Us = esp_timer_get_time();
        slot_->armed = true;
        const HttpDeadlineStep st = httpDeadlineStep(streamed, false, 0);
        esp_timer_stop(slot_->timer);
        esp_timer_start_once(slot_->timer, (uint64_t)st.checkInMs * 1000ULL);
        xSemaphoreGive(slot_->mtx);
    }
    ~RequestDeadline() { cancel(); }
    RequestDeadline(const RequestDeadline&) = delete;
    RequestDeadline& operator=(const RequestDeadline&) = delete;

    // the reply has started (a streamed one may now run to the total limit)
    void markStarted() { if (slot_) { xSemaphoreTake(slot_->mtx, portMAX_DELAY); slot_->started = true; xSemaphoreGive(slot_->mtx); } }
    // Disarm: after this the callback never touches the client again. Returns whether the deadline had cut the connection.
    bool cancel()
    {
        if (!slot_) return cutByDeadline_;
        xSemaphoreTake(slot_->mtx, portMAX_DELAY);
        slot_->armed = false;
        cutByDeadline_ = slot_->fired;
        slot_->client = nullptr;
        xSemaphoreGive(slot_->mtx);
        esp_timer_stop(slot_->timer);
        slot_->busy.store(false);
        slot_ = nullptr;
        return cutByDeadline_;
    }

private:
    struct Slot {
        esp_timer_handle_t timer = nullptr;
        SemaphoreHandle_t  mtx = nullptr;
        std::atomic<bool>  busy{ false };
        const NetworkClient* client = nullptr;
        bool     armed = false, streamed = false, started = false, fired = false;
        int64_t  t0Us = 0;
    };
    static constexpr int SLOTS = 4;

    static void onTimer(void* arg)
    {
        Slot* s = (Slot*)arg;
        xSemaphoreTake(s->mtx, portMAX_DELAY);
        if (s->armed && s->client) {
            const uint32_t elapsed = (uint32_t)((esp_timer_get_time() - s->t0Us) / 1000);
            const HttpDeadlineStep st = httpDeadlineStep(s->streamed, s->started, elapsed);
            if (st.abort) {
                s->fired = true;
                s->armed = false;
                const int fd = s->client->fd();
                if (fd >= 0) shutdown(fd, SHUT_RDWR);
            } else {
                esp_timer_start_once(s->timer, (uint64_t)(st.checkInMs ? st.checkInMs : 1) * 1000ULL);
            }
        }
        xSemaphoreGive(s->mtx);
    }

    static Slot* acquire()
    {
        static Slot slots[SLOTS];
        static bool made = false;
        static SemaphoreHandle_t makeLock = xSemaphoreCreateMutex();
        xSemaphoreTake(makeLock, portMAX_DELAY);
        if (!made) {
            made = true;
            for (Slot& s : slots) {
                s.mtx = xSemaphoreCreateMutex();
                esp_timer_create_args_t a = {};
                a.callback = &RequestDeadline::onTimer;
                a.arg = &s;
                a.dispatch_method = ESP_TIMER_TASK;
                a.name = "httpdl";
                if (!s.mtx || esp_timer_create(&a, &s.timer) != ESP_OK) s.timer = nullptr;
            }
        }
        Slot* got = nullptr;
        for (Slot& s : slots) {
            if (!s.timer) continue;
            bool exp = false;
            if (s.busy.compare_exchange_strong(exp, true)) { got = &s; break; }
        }
        xSemaphoreGive(makeLock);
        return got;
    }

    Slot* slot_ = nullptr;
    bool  cutByDeadline_ = false;
};

// "<host>: server did not answer within 20 s, aborted" (the host only, never the URL with its token)
void logDeadline(const char* url, bool streamed, bool started)
{
    char host[96] = "";
    uint16_t port = 0;
    bool tls = false;
    if (!url || !connUrlHostPort(url, host, sizeof(host), port, tls)) snprintf(host, sizeof(host), "server");
    if (streamed && started) dbgSerial.printf("%s: transfer not finished within %u s, aborted\n", host, (unsigned)(HTTP_STREAM_TOTAL_MS / 1000));
    else dbgSerial.printf("%s: server did not answer within %u s, aborted\n", host, (unsigned)(HTTP_DEADLINE_MS / 1000));
}

// The host of a URL looked up with a time limit (dns_resolve.h), before a client resolves it again without one (it finds
// the answer in lwIP's cache then). A failure is noted like a failed connect, as "host name not found".
bool resolveHost(const char* host, uint16_t port, IPAddress& ip)
{
    if (dnsResolve(host, ip)) return true;
    httpErr = ConnErr();
    httpErr.codeKind = CC_HTTP;
    httpErr.code = HTTPC_ERROR_CONNECTION_REFUSED;
    httpErr.kind = CE_DNS;
    httpErr.port = port;
    return false;
}

bool resolveUrlHost(const char* url)
{
    char host[96];
    uint16_t port = 0;
    bool tls = false;
    if (!url || !connUrlHostPort(url, host, sizeof(host), port, tls)) return true;   // the client reports a bad URL itself
    IPAddress ip;
    return resolveHost(host, port, ip);
}

int httpRequest(const HttpReq& q, String& body)
{
    // The WiFi clients are declared before the HTTPClient using them: locals are
    // destroyed in reverse order, so ~HTTPClient (which may still touch its
    // client, e.g. after a failed begin()) runs while the client still exists.
    WiFiClient       plain;
    WiFiClientSecure tls;
    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    const bool isTls = urlIsHttps(q.url);
    const bool rawStream = q.onBody && !q.wholeBody;
    // HTTP/1.1, not 1.0: with 1.0 GitHub's API answers a reply it builds fresh (not from its cache) without a length and
    // often stops it after 8 to 33 KB, so the update check got "IncompleteInput" (GitHub #20). 1.1 replies carry a length
    // or come chunked, so the end is known; a chunked body is decoded on the fly (http_chunked.h).
    static const char* teHeader[] = { "Transfer-Encoding" };
    if (rawStream) http.collectHeaders(teHeader, 1);

    if (!resolveUrlHost(q.url)) return HTTPC_ERROR_CONNECTION_REFUSED;
    // armed from here: connect, handshake, request and reply all count (cancelled before the clients go away)
    RequestDeadline deadline(isTls ? (const NetworkClient*)&tls : (const NetworkClient*)&plain, rawStream);
    bool begun;
    if (isTls) {
        if (q.verified) tls.useBuiltinCACertBundle();   // any public CA: a host may change its CA (GitHub #22)
        else tls.setInsecure();
        tls.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
        begun = http.begin(tls, q.url);
    } else {
        begun = http.begin(plain, q.url);
    }
    if (!begun) {
        if (q.beginFailed) *q.beginFailed = true;
        else noteHttp(HTTPC_ERROR_CONNECTION_REFUSED, q.url, 0);
        return HTTPC_ERROR_CONNECTION_REFUSED;
    }
    if (q.contentType && q.contentType[0]) http.addHeader("Content-Type", q.contentType);
    if (q.auth && q.auth[0]) http.addHeader("Authorization", q.auth);
    if (q.bearer) http.addHeader("Authorization", String("Bearer ") + q.bearer);
    if (q.accept) http.addHeader("Accept", q.accept);

    std::optional<TlsSession> mark;
    if (isTls) { mark.emplace(q.what, TlsSession::Held()); tlsLogHeap(q.what, "before"); }
    const int code = q.post ? http.POST(const_cast<uint8_t*>(q.body), q.bodyLen) : http.GET();
    char msg[64];
    const int tlsErr = code < 0 && isTls ? tls.lastError(msg, sizeof(msg)) : 0;
    if (code < 0 && q.tlsError) *q.tlsError = tlsErr;
    noteHttp(code, q.url, tlsErr);
    if (q.onBody) {
        if (code == HTTP_CODE_OK) {
            deadline.markStarted();
            PatientStream ps(http.getStream());   // waits for each byte up to its timeout (GitHub #25, http_chunked.h)
            if (rawStream && http.header("Transfer-Encoding").equalsIgnoreCase("chunked")) { ChunkedStream cs(ps); q.onBody(cs); }
            else q.onBody(ps);
        }
    }
    else if (q.wholeBody && code == HTTP_CODE_OK) body = http.getString();   // chunked: HTTPClient joins the chunks
    else if (code > 0) body = readReplyStart(http, q.replyMax);
    const bool cut = deadline.cancel();   // before the clients go away
    if (cut) logDeadline(q.url, rawStream, rawStream && code == HTTP_CODE_OK);
    http.end();
    if (isTls) { tlsLogHeap(q.what, "after"); mark.reset(); }
    return code;
}

int httpPostJson(const String& url, const String& auth, const String& json, String& body)
{
    HttpReq q;
    q.url = url.c_str();
    q.post = true;
    q.body = (const uint8_t*)json.c_str();
    q.bodyLen = json.length();
    q.contentType = "application/json";
    q.auth = auth.c_str();
    q.what = "POST";
    return httpRequest(q, body);
}

// POST a text/plain body (InfluxDB line protocol); plain HTTP or unverified TLS
// by the URL scheme. The auth string, if any, is sent as the Authorization
// header verbatim (InfluxDB v2: "Token <token>"; empty for VictoriaMetrics).
int httpPostText(const String& url, const String& auth, const char* body, size_t len, String& reply)
{
    HttpReq q;
    q.url = url.c_str();
    q.post = true;
    q.body = (const uint8_t*)body;
    q.bodyLen = len;
    q.contentType = "text/plain; charset=utf-8";
    q.auth = auth.c_str();
    q.what = "influx";
    return httpRequest(q, reply);
}

// Plain or TLS GET depending on the scheme. `onBody` (optional) reads a 200
// reply straight from the stream instead of into `body` - for replies too
// large to hold as a String; any other reply is not read at all then. Without
// onBody, `body` = the start of the reply. `opt` (optional): an Authorization:
// Bearer / Accept header, a CA certificate, the TLS error code, wholeBody
// (see HttpReq) - the TTN network sensors, AWEKAS, the update check.
struct HttpGetOpt {
    const char* bearer = nullptr;
    const char* accept = nullptr;
    bool        verified = false;
    int*        tlsError = nullptr;
    bool        wholeBody = false;
};
int httpGet(const String& url, String& body, std::function<void(Stream&)> onBody = nullptr, const HttpGetOpt* opt = nullptr)
{
    HttpReq q;
    q.url = url.c_str();
    q.onBody = std::move(onBody);
    q.what = "GET";
    if (opt) { q.bearer = opt->bearer; q.accept = opt->accept; q.verified = opt->verified; q.tlsError = opt->tlsError; q.wholeBody = opt->wholeBody; }
    return httpRequest(q, body);
}

void setReply(WxTargetStatus& st, const char* text)
{
    size_t n = 0;
    for (; *text && n < sizeof(st.lastReply) - 1; text++) {
        char c = *text;
        st.lastReply[n++] = (c >= 0x20 && c < 0x7F) ? c : ' ';
    }
    st.lastReply[n] = '\0';
}

// CWOP: one APRS packet over a short APRS-IS TCP session (login, packet, close).
int cwopSend(const Reading& r, float rain24h, const Creds& c, String& reply)
{
    int64_t e;
    if (!epochNow(e)) { reply = "no time"; return -1; }
    time_t t = (time_t)e;
    struct tm u;
    gmtime_r(&t, &u);
    char login[96], pkt[200];
    cwopLogin(c.id, gCfg.cwopPasscode, "UWN", FIRMWARE_VERSION, login, sizeof(login));
    if (!cwopPacket(wxObsFrom(r, rain24h), c.id, atof(c.lat), atof(c.lon), u.tm_mday, u.tm_hour, u.tm_min, "UWN", pkt, sizeof(pkt))) {
        reply = "packet too long";
        return -1;
    }
    char host[sizeof gCfg.cwopServer]; unsigned port;
    if (!aprsServerParse(gCfg.cwopServer, host, sizeof host, port)) { reply = "invalid APRS-IS server"; return -1; }
    char where[sizeof host + 16];
    snprintf(where, sizeof where, "cwop://%s:%u", host, port);
    WiFiClient tcp;
    // Stream::setTimeout() takes milliseconds on Arduino-ESP32 3.x (NetworkClient
    // has no setTimeout(seconds) of its own any more, unlike 2.x's WiFiClient).
    tcp.setTimeout(CWOP_READ_TIMEOUT_MS);
    IPAddress ip;
    if (!resolveHost(host, (uint16_t)port, ip)) { reply = "host name not found"; return -1; }
    RequestDeadline deadline(&tcp, false);   // connect, login and packet: 20 s in all
    if (!tcp.connect(ip, (uint16_t)port, HTTP_CONNECT_TIMEOUT_MS)) {
        reply = "connect failed";
        noteHttp(HTTPC_ERROR_CONNECTION_REFUSED, where, 0);
        return -1;
    }
    String banner = tcp.readStringUntil('\n');   // "# aprsc ..."
    tcp.print(login); tcp.print("\r\n");
    // "# logresp CW1234 unverified, server ...": the first line that has it (a
    // server comment line may come first), within CWOP_READ_TIMEOUT_MS in all
    String ack;
    for (const unsigned long start = millis(); millis() - start < CWOP_READ_TIMEOUT_MS;) {
        String line = tcp.readStringUntil('\n');
        if (line.indexOf("logresp") >= 0) { ack = line; break; }
        if (!line.length() && !tcp.connected()) break;
    }
    tcp.print(pkt); tcp.print("\r\n");
    tcp.flush();
    delay(200);
    if (deadline.cancel()) logDeadline(where, false, false);
    tcp.stop();
    ack.trim();
    reply = ack.length() ? ack : banner;
    return ack.indexOf("logresp") >= 0 ? 200 : -1;
}

void sendOne(int idx, const Reading& r, const ExtraValues& x, float rain24h, const Creds& c)
{
    String url, expect;
    switch (idx) {
        case T_AWEKAS: url = awekasUrl(r, c, x); expect = ""; break;   // judged by awekasReply()
        case T_WU:
            url = wuStyleUrl(WX_WU_URL, r, c, x);
            expect = "success";
            break;
        case T_WCLOUD: url = wcloudUrl(r, c, x); expect = "200"; break;
        case T_WINDY:  url = windyUrl(r, c);  expect = ""; break;
        case T_OSEM:   break;
        case T_CWOP:   break;
        case T_HWA: {
            WxClock t;
            clockNow(t);
            url = String(wxHwaUrl(r, c, x, t, "UWN_" FIRMWARE_VERSION).c_str());
            expect = "";   // HTTP 2xx; the portal may answer "success" or nothing; "INVALIDPASSWORDID" is checked below
            break;
        }
        case T_WOW: {
            static char u[512];
            wowUrl(wxObsFrom(r, rain24h), c.id, c.key, formatTime("%Y-%m-%d %H:%M:%S", true).c_str(),
                   "universal-weather-node-" FIRMWARE_VERSION, u, sizeof(u));
            url = u;
            expect = "";
            break;
        }
        default:
            url = wuStyleUrl(WX_WNPRO_URL, r, c, x);
            expect = "success";
            break;
    }

    String body;
    int code;
    bool ok;
    if (idx == T_CWOP) {
        code = cwopSend(r, rain24h, c, body);
        ok = code == 200;
    } else if (idx == T_OSEM) {
        String json = osemBody(r, c);
        code = httpPostJson(String(WX_OSEM_URL) + urlEncode(c.id) + "/data", c.key, json, body);
        body.trim();
        ok = code == 201;
    } else {
        // AWEKAS: the whole JSON reply - with many extra values its error / disabled lists
        // run far past the 256 bytes the other networks need, and a cut-off JSON would read as "failed".
        HttpGetOpt whole;
        whole.wholeBody = true;
        code = httpGet(url, body, nullptr, idx == T_AWEKAS ? &whole : nullptr);
        body.trim();
        if (idx == T_AWEKAS) {
            char summary[160];
            const bool stored = awekasReply(body.c_str(), c.intervalSec, summary, sizeof(summary));
            ok = code == HTTP_CODE_OK && stored;
            if (code == HTTP_CODE_OK) body = summary;   // the status shows the short text, not the JSON
        } else {
            ok = code == HTTP_CODE_OK && body.indexOf(expect) >= 0;
            if (idx == T_HWA) {   // any 2xx counts; the portal's own refusal is in the reply
                ok = code >= 200 && code < 300;
                if (body.indexOf("INVALIDPASSWORDID") >= 0) { ok = false; body = "ID or password wrong"; }
            }
        }
    }

    String reply = code > 0 ? body : HTTPClient::errorToString(code);
    if (reply.isEmpty()) reply = "(empty reply)";
    ConnErr ce;
    if (!ok) {
        if (idx == T_CWOP && code == -1 && reply != "connect failed") {   // connected, no login answer
            ce.kind = CE_NO_REPLY;
        } else {
            ce = httpErr;
            if (code > 0 && code < 400) ce.kind = CE_REJECTED;   // 2xx / 3xx, but the reply says no
        }
    }

    // Never log the URL itself — it carries the station key/password.
    String cwopWhere;
    if (idx == T_CWOP) cwopWhere = String("cwop://") + (gCfg.cwopServer[0] ? gCfg.cwopServer : CWOP_DEFAULT_HOST);
    if (ok) dbgSerial.printf("WX %s: HTTP %d, '%s' -> OK\n", targets[idx].st.name, code, reply.c_str());
    else    logHttpErr((String("WX ") + targets[idx].st.name).c_str(), idx == T_CWOP ? cwopWhere.c_str() : idx == T_OSEM ? "https://api.opensensemap.org" : url.c_str(), ce, reply.c_str());

    wxTake();
    WxTargetStatus& st = targets[idx].st;
    st.lastAttemptMs = millis();
    st.lastHttpCode  = code;
    setReply(st, reply.c_str());
    st.lastErr = ce;
    if (ok) { st.okCount++; st.lastOkMs = st.lastAttemptMs; }
    else    { st.failCount++; }
    wxGive();
    outReport(OUT_WX_FIRST + idx, ok, code, reply.c_str(), ok ? nullptr : &ce);
}

void copyCreds(int idx, Creds& c)
{
    const char* id;
    const char* key;
    switch (idx) {
        case T_AWEKAS: id = gCfg.awekasUser;  key = gCfg.awekasPass;   break;
        case T_WU:     id = gCfg.wuStationId; key = gCfg.wuStationKey; break;
        case T_WCLOUD: id = gCfg.wcloudId;    key = gCfg.wcloudKey;    break;
        case T_WNETPRO: id = gCfg.wnetproId;  key = gCfg.wnetproKey;   break;
        case T_WINDY:  id = gCfg.windyId;     key = gCfg.windyPass;    break;
        case T_WOW:    id = gCfg.wowSiteId;   key = gCfg.wowPin;       break;
        case T_CWOP:   id = gCfg.cwopCall;    key = "";                break;
        case T_HWA:    id = gCfg.hwaId;       key = gCfg.hwaPass;      break;
        default:       id = gCfg.osemBoxId;   key = gCfg.osemToken;    break;
    }
    strlcpy(c.map, idx == T_OSEM ? gCfg.osemSensors : "", sizeof(c.map));
    c.intervalSec = 0;
    if (idx == T_AWEKAS) {
        c.intervalSec = (unsigned)gCfg.awekasIntervalSec;
    }
    strlcpy(c.id,  id,  sizeof(c.id));
    strlcpy(c.key, key, sizeof(c.key));
    strlcpy(c.lat, gCfg.latitude,  sizeof(c.lat));
    strlcpy(c.lon, gCfg.longitude, sizeof(c.lon));
}

// ---- Firmware update check: a tags (Gitea) or releases (GitHub) list,
// highest version name compared with the running firmware. ----
char          updateLatest[24] = "";        // newer version found, "" = none (guarded by wxMutex)
bool          updateLatestTest = false;     // updateLatest is a test version (pre-release) (wxMutex)
char          updateStatus[64] = "not checked yet";
char          updateNotes[GH_NOTES_LEN] = "";   // release notes link of updateLatest, "" = none (wxMutex)
char          updateRepo[GH_REPO_LEN]   = "";   // "<owner>/<repo>" when updateLatest came from a GitHub releases URL (wxMutex)
unsigned long updateNextMs     = 0;         // 0 = schedule after WiFi is up
volatile bool updateForce      = false;     // "Check now" was clicked (works with the daily check off)

void updateCheckPoll()
{
    const bool forced = updateForce;
    if (!updateCheckWanted(gCfg.updateCheckEn, forced, gCfg.updateUrl[0] != 0, timeIsValid())) {
        if (forced && timeIsValid()) {   // nothing to ask: no URL
            wxTake();
            strlcpy(updateStatus, "no update URL set", sizeof(updateStatus));
            wxGive();
            updateForce = false;
        }
        return;
    }
    unsigned long now = millis();
    if (!forced) {
        if (updateNextMs == 0) { updateNextMs = now + 120000UL; return; }   // 2 min after start
        if ((long)(now - updateNextMs) < 0) return;
    }
    if (urlIsHttps(gCfg.updateUrl) && tlsMayStart("update check") != TLS_GO) {   // tls_gate.h
        if (!forced) updateNextMs = now + 30000UL;   // forced: tried again next round
        return;
    }

    char url[sizeof(gCfg.updateUrl)];
    wxTake();
    strlcpy(url, gCfg.updateUrl, sizeof(url));
    const bool beta = gCfg.updateBeta;
    if (forced) strlcpy(updateStatus, "checking ...", sizeof(updateStatus));
    wxGive();

    // GitHub's releases list carries every release's notes and assets (easily
    // >100 KB): ask for the newest few only, and parse the reply as it streams
    // in (filtered to the names) instead of buffering it in the heap.
    String u = url;
    if (u.indexOf("api.github.com/") >= 0 && u.indexOf("/releases") >= 0 && u.indexOf("per_page=") < 0)
        u += (u.indexOf('?') >= 0 ? "&per_page=5" : "?per_page=5");

    JsonDocument filter(psramJsonAllocator());
    filter[0]["name"] = true;
    filter[0]["tag_name"] = true;
    filter[0]["html_url"] = true;   // releases (GitHub, Gitea): the release notes page
    filter[0]["prerelease"] = true; // releases (GitHub, Gitea): a test version
    JsonDocument doc(psramJsonAllocator());
    DeserializationError jsonErr = DeserializationError::EmptyInput;
    String body;
    size_t got = 0;   // bytes the parser read (diagnosis of a cut-off reply)
    unsigned long t0 = 0, tEnd = 0;
    int code = httpGet(u, body, [&](Stream& s) {
        struct Counting : Stream {
            Stream& in; size_t& n;
            Counting(Stream& i, size_t& c) : in(i), n(c) {}
            int available() override { return in.available(); }
            int read() override { int c = in.read(); if (c >= 0) n++; return c; }
            int peek() override { return in.peek(); }
            size_t write(uint8_t) override { return 0; }
        } cs(s, got);
        cs.setTimeout(HTTP_TIMEOUT_MS);
        t0 = millis();
        jsonErr = deserializeJson(doc, cs, DeserializationOption::Filter(filter));
        tEnd = millis();
    });
    char best[24] = "", status[64], notes[GH_NOTES_LEN] = "";
    bool answered = false, bestTest = false;
    if (code == HTTP_CODE_OK) {
        // the releases list is an array; an object (e.g. an error document) is no answer
        if (jsonErr == DeserializationError::Ok && doc.is<JsonArray>()) {
            answered = true;
            for (JsonObject o : doc.as<JsonArray>()) {
                const char* n = o["tag_name"].is<const char*>() ? o["tag_name"].as<const char*>() : o["name"].as<const char*>();
                // the name is shown on the status page and sent via MQTT: only
                // plain version characters are accepted (wxValidVersionTag)
                if (!n || strlen(n) >= sizeof(best) || !wxValidVersionTag(n)) continue;
                const bool pre = o["prerelease"] | false;
                if (updatePickBetter(n, pre, FIRMWARE_VERSION, best, beta)) {
                    strlcpy(best, n, sizeof(best));
                    bestTest = pre || versionIsPreRelease(n);
                    const char* h = o["html_url"] | "";
                    strlcpy(notes, ghNotesUrlOk(h) ? h : "", sizeof(notes));
                }
            }
            snprintf(status, sizeof(status), !best[0] ? "up to date" : bestTest ? "newer test version: %s" : "newer firmware: %s", best);
        } else {   // the parser's reason (IncompleteInput = the stream ended early / timed out), for the status page
            snprintf(status, sizeof(status), "unexpected reply (%s, %u B, %lu ms)",
                     jsonErr == DeserializationError::Ok ? "no list" : jsonErr.c_str(), (unsigned)got, tEnd - t0);
        }
    } else {
        snprintf(status, sizeof(status), "check failed (HTTP %d)", code);
    }
    updateNextMs = now + updateNextCheckMs(answered);
    dbgSerial.printf("Update check: %s\n", status);
    char repo[GH_REPO_LEN] = "";
    if (best[0] && !ghRepoFromUpdateUrl(url, repo, sizeof(repo))) repo[0] = '\0';
    wxTake();
    strlcpy(updateLatest, best, sizeof(updateLatest));
    updateLatestTest = bestTest;
    strlcpy(updateStatus, status, sizeof(updateStatus));
    strlcpy(updateNotes, notes, sizeof(updateNotes));
    strlcpy(updateRepo, repo, sizeof(updateRepo));
    wxGive();
    updateForce = false;
}

// ---- "Install now" from a GitHub release (gh_update.h) ----
// Requested by the web handler, run here in the upload task (the web task
// stays free to answer the progress polls). State guarded by wxMutex.
GhInstallStatus ghInst = { GH_INST_IDLE, 0, 0, "", ConnErr() };
char            ghInstTag[24] = "";
bool            ghInstPending = false;

void ghInstSet(GhInstallState st, const char* msg, const ConnErr* ce = nullptr)
{
    wxTake();
    ghInst.state = st;
    strlcpy(ghInst.msg, msg, sizeof(ghInst.msg));
    ghInst.ce = ce ? *ce : ConnErr();
    wxGive();
    if (st == GH_INST_FAILED) fwUpdateEnd(FWU_GITHUB);   // (DONE keeps it: the restart follows)
    if (!ce) { dbgSerial.printf("GitHub install: %s\n", msg); return; }
    char what[64];
    snprintf(what, sizeof(what), "GitHub install, %s", msg);
    logHttpErr(what, "https://github.com", *ce, "");
}

// The release record over verified TLS: size and SHA-256 of the firmware file.
constexpr uint16_t GH_RECORD_TIMEOUT_MS = 20000;   // the release record (~9 KB over TLS): generous on a weak Wi-Fi
bool ghInstFetchRecord(const char* repo, const char* tag, uint32_t& size, uint8_t sha[32])
{
    char name[64];
    if (!ghAssetName(tag, name, sizeof(name))) { ghInstSet(GH_INST_FAILED, "version name too long"); return false; }
    String url = String("https://api.github.com/repos/") + repo + "/releases/tags/" + tag;
    JsonDocument filter(psramJsonAllocator());
    filter["assets"][0]["name"] = true;
    filter["assets"][0]["size"] = true;
    filter["assets"][0]["digest"] = true;
    JsonDocument doc(psramJsonAllocator());
    DeserializationError jsonErr = DeserializationError::EmptyInput;
    int code = 0;
    // a cut reply (weak Wi-Fi; before 4.2.1 also GitHub cutting HTTP/1.0 replies, GitHub #20): a longer read timeout and one more try
    for (int attempt = 0; attempt < 2; attempt++) {
        String body;
        HttpGetOpt opt;
        opt.verified = true;
        opt.accept = "application/vnd.github+json";
        int tlsErr = 0;
        opt.tlsError = &tlsErr;
        doc.clear();
        jsonErr = DeserializationError::EmptyInput;
        code = httpGet(url, body, [&](Stream& s) {
            s.setTimeout(GH_RECORD_TIMEOUT_MS);
            jsonErr = deserializeJson(doc, s, DeserializationOption::Filter(filter));
        }, &opt);
        if (code == HTTP_CODE_OK && !jsonErr) break;
        dbgSerial.printf("GitHub install: release record attempt %d failed (HTTP %d, %s)\n", attempt + 1, code, jsonErr.c_str());
    }
    char msg[96];
    if (code != HTTP_CODE_OK) {
        ghInstSet(GH_INST_FAILED, "release record", &httpErr);
        return false;
    }
    if (jsonErr) { snprintf(msg, sizeof(msg), "release record: %s", jsonErr.c_str()); ghInstSet(GH_INST_FAILED, msg); return false; }
    for (JsonObject a : doc["assets"].as<JsonArray>()) {
        if (strcmp(a["name"] | "", name)) continue;
        size = a["size"] | 0u;
        if (!ghParseSha256(a["digest"] | "", sha)) { ghInstSet(GH_INST_FAILED, "the release file has no SHA-256 - install it manually"); return false; }
        if (size < 65536 || size > 8u * 1024 * 1024) { ghInstSet(GH_INST_FAILED, "release file: implausible size"); return false; }
        return true;
    }
    snprintf(msg, sizeof(msg), "release has no file %s", name);
    ghInstSet(GH_INST_FAILED, msg);
    return false;
}

// Download into the OTA partition; the image becomes the boot one only if
// size and SHA-256 match the release record.
void ghInstallService()
{
    char tag[24], repo[GH_REPO_LEN];
    wxTake();
    const bool go = ghInstPending;
    strlcpy(tag, ghInstTag, sizeof(tag));
    strlcpy(repo, updateRepo, sizeof(repo));
    wxGive();
    if (!go) return;
    TlsSession tlsMark("firmware install");   // decision + the "TLS running" mark until the download ends
    if (!tlsMark.ok()) return;                // retried next second
    wxTake();
    ghInstPending = false;
    wxGive();
    if (!fwUpdateBegin(FWU_GITHUB)) { ghInstSet(GH_INST_FAILED, "another firmware update is already running"); return; }   // from here every radio / network user stands back (fw_update.h)
    if (!repo[0]) { ghInstSet(GH_INST_FAILED, "no GitHub release offered"); return; }

    uint32_t size = 0;
    uint8_t  want[32];
    ghInstSet(GH_INST_RUNNING, "reading the release record");
    if (!ghInstFetchRecord(repo, tag, size, want)) return;
    esp_task_wdt_reset();

    char url[200];
    if (!ghAssetUrl(repo, tag, url, sizeof(url))) { ghInstSet(GH_INST_FAILED, "URL too long"); return; }
    ghInstSet(GH_INST_RUNNING, "downloading");
    // The file's integrity comes from the SHA-256 of the verified release
    // record, not from this connection (GitHub redirects to its asset host).
    WiFiClientSecure tls;
    tls.setInsecure();
    tls.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    http.useHTTP10(true);
    http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
    http.setRedirectLimit(5);
    if (!resolveUrlHost(url)) { ghInstSet(GH_INST_FAILED, "download: host name not found"); return; }
    if (!http.begin(tls, url)) { ghInstSet(GH_INST_FAILED, "download: no connection"); return; }
    const int code = http.GET();
    char msg[96];
    if (code != HTTP_CODE_OK || http.getSize() != (int)size) {
        if (code == HTTP_CODE_OK) {
            snprintf(msg, sizeof(msg), "download: size %d, expected %u", http.getSize(), (unsigned)size);
            http.end();
            ghInstSet(GH_INST_FAILED, msg);
            return;
        }
        char tmsg[64];
        const int tlsErr = code < 0 ? tls.lastError(tmsg, sizeof(tmsg)) : 0;
        http.end();
        noteHttp(code, url, tlsErr);
        ghInstSet(GH_INST_FAILED, "download", &httpErr);
        return;
    }
    wxTake();
    ghInst.total = size; ghInst.done = 0;
    wxGive();

    constexpr size_t BUF = 4096;
    std::unique_ptr<uint8_t, void (*)(void*)> buf((uint8_t*)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
    if (!buf) { http.end(); ghInstSet(GH_INST_FAILED, "out of memory"); return; }
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    otaUploadStart(otaEspOps(), true, "GitHub OTA");
    WiFiClient* s = http.getStreamPtr();
    uint32_t done = 0;
    unsigned long lastData = millis();
    const char* fail = nullptr;
    while (done < size && otaUploadOutcome() == OTA_OUT_NONE) {
        esp_task_wdt_reset();
        const size_t avail = s->available();
        if (!avail) {
            if (!s->connected() || millis() - lastData > HTTP_TIMEOUT_MS) { fail = "download: connection lost"; break; }
            vTaskDelay(5 / portTICK_PERIOD_MS);
            continue;
        }
        const size_t want_n = std::min(std::min(avail, BUF), (size_t)(size - done));
        const int n = s->read(buf.get(), want_n);
        if (n <= 0) continue;
        lastData = millis();
        mbedtls_sha256_update(&sha, buf.get(), n);
        otaUploadChunk(buf.get(), n);
        done += n;
        wxTake();
        ghInst.done = done;
        wxGive();
    }
    http.end();
    tlsMark.end();   // the download is over: SHA check and flash commit need no TLS memory
    uint8_t got[32];
    mbedtls_sha256_finish(&sha, got);
    mbedtls_sha256_free(&sha);
    if (!fail && otaUploadOutcome() == OTA_OUT_NONE) {
        otaUploadFinish();
        if (memcmp(got, want, 32)) fail = "SHA-256 does not match the release - not installed";
    }
    if (fail) otaUploadAbort();
    else      otaUploadCommit();   // no-op unless the image checks passed
    const OtaOutcome o = otaUploadOutcome();
    if (!fail && o != OTA_OUT_OK) { snprintf(msg, sizeof(msg), "image refused: %s", otaUploadError()); fail = msg; }
    otaUploadReset();
    if (fail && !strcmp(fail, "download: connection lost")) {
        ConnErr e;
        e.kind = CE_RESET;
        ghInstSet(GH_INST_FAILED, "download", &e);
        return;
    }
    if (fail) { ghInstSet(GH_INST_FAILED, fail); return; }
    ghInstSet(GH_INST_DONE, "installed - restarting");
    vTaskDelay(3000 / portTICK_PERIOD_MS);   // the page's next poll sees DONE
    restartRequest("firmware update (GitHub)", 0);
}


// One notification / custom-upload request (notify.h), plain or TLS. The
// URL may carry a token: never logged.
int notifyHttp(const NotifyReq& req, char* reply, size_t len)
{
    bool beginFailed = false;
    HttpReq q;
    q.url = req.url;
    q.post = req.post;
    q.body = (const uint8_t*)req.body;
    q.bodyLen = req.post ? strlen(req.body) : 0;
    q.contentType = req.contentType;
    q.auth = req.auth;
    q.replyMax = len + 16;
    q.beginFailed = &beginFailed;
    String b;
    const int code = httpRequest(q, b);
    if (beginFailed) {
        strlcpy(reply, "invalid URL", len);
        httpErr = ConnErr();
        httpErr.kind = CE_HTTP_NOT_FOUND;   // the URL itself: check it
        httpErr.codeKind = CC_HTTP;
        httpErr.code = HTTPC_ERROR_CONNECTION_REFUSED;
        return HTTPC_ERROR_CONNECTION_REFUSED;
    }
    if (code <= 0) b = HTTPClient::errorToString(code);
    b.trim();
    size_t n = 0;
    for (size_t i = 0; i < b.length() && n + 1 < len; i++) reply[n++] = (b[i] >= 0x20 && b[i] < 0x7F) ? b[i] : ' ';
    reply[n] = '\0';
    return code;
}

// TTN network sensor (NET_FMT_TTN): one request for the newest stored uplink
// newer than `after`, parsed as it streams in. TLS verified against ESP-IDF's
// root bundle (the request carries the API key), so the clock must be valid.
struct TtnFetch {
    int         http = 0;
    int         tlsError = 0;
    uint8_t     err = NET_ERR_NONE;   // NET_ERR_NONE (also for `empty`), _HTTP, _TLS, _JSON, _NO_VALUES
    bool        empty = false;        // HTTP 200, no uplink (newer than `after`) stored
    VsValues    v;
    NetTtnUplink up;
    std::unique_ptr<NetExtra> extra;   // every other number of the decoded payload and the custom fields (PSRAM)
};
TtnFetch ttnFetch(const NetSlotCfg& c, const char* after)
{
    TtnFetch f;
    char url[420];
    if (!netTtnUrl(c, after, url, sizeof(url))) { f.err = NET_ERR_REFUSED; return f; }
    JsonDocument filter(psramJsonAllocator()), doc(psramJsonAllocator());
    netTtnFilter(filter, true);
    DeserializationError err = DeserializationError::EmptyInput;
    String body;
    HttpGetOpt opt;
    opt.bearer = c.ttn.apiKey;
    opt.accept = "text/event-stream";
    opt.verified = true;
    opt.tlsError = &f.tlsError;
    opt.wholeBody = true;   // one uplink with the field mask: a few KB (>= 4 KB String buffers: PSRAM)
    f.http = httpGet(String(url), body, nullptr, &opt);
    // the reply: one JSON line {"result":{...}}, or nothing; skip what an event stream may put in front ("data: ")
    const int start = body.indexOf('{');
    const bool gotJson = f.http == HTTP_CODE_OK && start >= 0;
    if (gotJson) err = deserializeJson(doc, body.c_str() + start, body.length() - start, DeserializationOption::Filter(filter));
    if (f.http < 0)             f.err = f.tlsError ? NET_ERR_TLS : NET_ERR_HTTP;
    else if (f.http != HTTP_CODE_OK) f.err = NET_ERR_HTTP;
    else if (!gotJson)          f.empty = true;
    else if (err)               f.err = NET_ERR_JSON;
    else {
        f.extra.reset(new (std::nothrow) NetExtra());
        f.err = netTtnExtract(doc["result"].as<JsonVariantConst>(), f.v, f.up, f.extra.get());
    }
    return f;
}

// The last received_at per TTN slot (RAM only): the next request's after=, and
// "the same uplink again" is nothing new.
char ttnLastAt[NET_SLOTS][sizeof(NetTtnUplink::receivedAt)] = {};

// A TTN slot's poll result into the status and the sensor table.
void ttnApply(int i, const NetSlotCfg& c, const TtnFetch& f, bool viaMqtt = false)
{
    NetSlotStatus& st = gNetStatus[i];
    if (!viaMqtt) st.lastHttp = (int16_t)f.http;
    const bool parsed = f.err == NET_ERR_NONE || f.err == NET_ERR_NO_VALUES;
    // the same uplink again, or an older one (the storage catching up after MQTT delivered a newer one): nothing new
    if (f.empty || (parsed && ttnLastAt[i][0] && netRfc3339Cmp(f.up.receivedAt, ttnLastAt[i]) <= 0)) {
        if (st.lastErr != NET_ERR_OLD) st.lastErr = NET_ERR_NONE;
        return;
    }
    if (!parsed) {
        st.failed++;
        st.lastErr = f.err;
        st.http = !viaMqtt && f.err == NET_ERR_HTTP ? httpErr : ConnErr();
        if (viaMqtt) dbgSerial.printf("Network sensor %d (TTN MQTT): %s\n", i + 1, netErrKey(f.err));
        else if (f.err == NET_ERR_HTTP) {
            char what[32];
            snprintf(what, sizeof(what), "Network sensor %d (TTN)", i + 1);
            char url[80];
            snprintf(url, sizeof(url), "https://%s", netTtnHost(c.ttn.cluster));
            logHttpErr(what, url, httpErr, "");
        }
        else dbgSerial.printf("Network sensor %d (TTN): HTTP %d, %s\n", i + 1, f.http, netErrKey(f.err));
        return;
    }
    strlcpy(ttnLastAt[i], f.up.receivedAt, sizeof(ttnLastAt[i]));
    st.gateways = f.up.hasSignal ? f.up.gateways : 0;
    st.rssi = (int16_t)lroundf(f.up.rssi);
    st.snr = f.up.snr;
    int64_t nowE;
    if (f.err == NET_ERR_NO_VALUES || !epochNow(nowE)) { st.failed++; st.lastErr = NET_ERR_NO_VALUES; return; }
    const uint32_t ageSec = netTtnAgeSec(nowE, f.up.epoch);
    if (ageSec > netFreshMs(c) / 1000UL) { st.lastErr = NET_ERR_OLD; return; }   // as stale as a silent radio sensor
    NetPostMeta meta;   // the uplink's own time: the value goes stale at the right moment, the age shown is the true one
    meta.hasAt = true;
    meta.atMs = millis() - ageSec * 1000UL;
    meta.hasRssi = f.up.hasSignal;
    meta.rssi = f.up.rssi;
    meta.hasBattery = f.up.hasBattery;
    meta.batteryOk = f.up.batteryOk;
    st.received++;
    st.lastOkMs = meta.atMs;
    st.lastErr = NET_ERR_NONE;
    netPost(i, f.v, &meta, f.extra.get());
}

// "Test connection" of a TTN slot (settings page): one request now, the result for the web task.
void ttnTestService()
{
    static unsigned long waitSince = 0;
    static std::unique_ptr<NetSlotCfg> pending;
    if (!pending) {
        std::unique_ptr<NetSlotCfg> c(new (std::nothrow) NetSlotCfg());
        if (!c || !netTtnTestTake(*c)) return;
        pending = std::move(c);
        waitSince = millis();
    }
    NetTtnTest r;
    if (tlsMayStart("network sensor test") != TLS_GO) {   // tls_gate.h: wait a few seconds, then give up
        if (millis() - waitSince < 20000UL) return;
        r.err = NET_ERR_WAIT;
    } else if (!timeIsValid()) {
        r.err = NET_ERR_WAIT;
    } else {
        const TtnFetch f = ttnFetch(*pending, nullptr);
        r.http = (int16_t)f.http;
        r.err = f.err;
        r.empty = f.empty;
        r.up = f.up;
        r.v = f.v;
        int64_t nowE;
        if (f.err != NET_ERR_REFUSED && epochNow(nowE)) r.ageSec = netTtnAgeSec(nowE, f.up.epoch);
    }
    pending.reset();
    netTtnTestDone(r);
}

unsigned long netRestLast[NET_SLOTS] = {};   // millis() of the last poll, 0 = none (the poll interval counts from it)
Backoff       netRestHold[NET_SLOTS];        // an explicit short wait (TLS memory, clock) before the next try

// ---- TTN live delivery: one MQTT connection per slot with "Live" on (net_sensor.h) ----
// Runs in the upload task (never the loop task: a TLS connect blocks for seconds): netTtnMqttService() once per
// iteration - connect (gated, clock valid), subscribe, loop() (keepalive 60 s; an iteration is ~1 s plus the
// uploads, a few seconds), reconnect with backoff. Its own PubSubClient / WiFiClientSecure (not the node's MQTT
// client). While it is up the storage is not polled; one poll after each (re)connect catches up.
constexpr uint32_t TTN_MQTT_CONNECT_TIMEOUT_MS  = 3000;   // as wifi_mqtt.cpp: the 30 s defaults would stall the task
constexpr uint32_t TTN_MQTT_HANDSHAKE_TIMEOUT_S = 5;
constexpr uint16_t TTN_MQTT_SOCKET_TIMEOUT_S    = 4;
struct TtnLive {
    WiFiClientSecure tls;
    PubSubClient     mqtt;
    NetSlotCfg       cfg;                  // as connected (the identity; freshMin for the age check)
    char             topic[NET_TTN_ID_LEN * 2 + 32];
    unsigned         fails = 0;
    Backoff          next;               // the next connect attempt (explicit waits; the failure steps: netTtnMqttBackoffMs)
    unsigned long    upSinceMs = 0;
    bool             wasUp = false;
    bool             everUp = false;
    int              slot = 0;
    TtnLive() : mqtt(tls) {}
};
TtnLive* ttnLive[NET_SLOTS] = {};
bool     ttnCatchUp[NET_SLOTS] = {};       // one storage poll after a (re)connect

void ttnLiveMessage(TtnLive& L, const char* topic, const uint8_t* payload, unsigned len)
{
    if (strcmp(topic, L.topic)) return;
    const int i = L.slot;
    JsonDocument filter(psramJsonAllocator()), doc(psramJsonAllocator());
    netTtnFilter(filter, false);
    TtnFetch f;
    f.http = 200;
    const DeserializationError err = deserializeJson(doc, payload, len, DeserializationOption::Filter(filter));
    if (!err) f.extra.reset(new (std::nothrow) NetExtra());
    f.err = err ? NET_ERR_JSON : netTtnExtract(doc.as<JsonVariantConst>(), f.v, f.up, f.extra.get());
    gNetLive[i].lastMsgMs = millis() | 1;
    gNetLive[i].messages++;
    ttnApply(i, L.cfg, f, true);
}

void ttnLiveDown(int i, TtnLive& L, unsigned long now, uint8_t err, int state)
{
    NetLiveStatus& ls = gNetLive[i];
    if (L.wasUp) {   // a session that ended: a short one counts as a failure (a broker that accepts and drops)
        L.wasUp = false;
        if (now - L.upSinceMs < NET_TTN_MQTT_STABLE_MS) L.fails++; else L.fails = 0;
    } else {
        L.fails++;
    }
    ls.up = false;
    ls.err = err;
    ls.state = (int8_t)state;
    L.next.retryIn(now, netTtnMqttBackoffMs(L.fails));
    dbgSerial.printf("Network sensor %d (TTN MQTT): down, %s (state %d), retry in %lu s\n", i + 1, netTtnMqttErrKey(err), state,
                     (unsigned long)(L.next.nextMs - now) / 1000UL);
}

void ttnLiveFree(int i)
{
    if (ttnLive[i]) {
        ttnLive[i]->mqtt.disconnect();
        ttnLive[i]->tls.stop();
        delete ttnLive[i];
        ttnLive[i] = nullptr;
    }
    gNetLive[i] = NetLiveStatus();
    ttnCatchUp[i] = false;
}

void ttnLiveConnect(int i, TtnLive& L, unsigned long now)
{
    NetLiveStatus& ls = gNetLive[i];
    if (!timeIsValid()) { ls.err = NLE_WAIT; L.next.retryIn(now, 5000UL); return; }   // the certificate check needs the date
    TlsSession tlsMark("TTN MQTT");   // decision (tls_gate.h) + the "TLS running" mark until the connect is over
    if (!tlsMark.ok()) { ls.err = NLE_WAIT; L.next.retryIn(now, 10000UL); return; }
    char user[NET_TTN_ID_LEN + 8];
    if (!netTtnMqttUser(L.cfg, user, sizeof(user)) || !netTtnMqttTopic(L.cfg, L.topic, sizeof(L.topic))) {
        ls.err = NLE_CONNECT;
        L.next.retryIn(now, 60000UL);
        return;
    }
    char clientId[32];
    snprintf(clientId, sizeof(clientId), "uwn-%08lx-%d", (unsigned long)(ESP.getEfuseMac() >> 16), i);
    L.tls.useBuiltinCACertBundle();   // verified (ESP-IDF's root bundle): the API key is the password
    L.mqtt.setServer(netTtnHost(L.cfg.ttn.cluster), NET_TTN_MQTT_PORT);
    tlsLogHeap("TTN MQTT", "before");
    int tlsErr = 0, state = 0;
    IPAddress ttnIp;
    const bool resolved = dnsResolve(netTtnHost(L.cfg.ttn.cluster), ttnIp);   // with a time limit; the connect by name finds it cached
    bool ok = resolved && L.tls.connect(netTtnHost(L.cfg.ttn.cluster), NET_TTN_MQTT_PORT);   // first, so a TLS error code is still there
    if (!ok) {
        char msg[64];
        if (resolved) tlsErr = L.tls.lastError(msg, sizeof(msg));
        state = -2;
    } else {
        ok = L.mqtt.connect(clientId, user, L.cfg.ttn.apiKey);   // finds the client connected: only the MQTT handshake
        state = L.mqtt.state();
        if (ok && !L.mqtt.subscribe(L.topic)) { ok = false; state = -3; L.mqtt.disconnect(); }
    }
    tlsLogHeap("TTN MQTT", "after");
    tlsMark.end();
    if (!ok) {
        L.tls.stop();
        L.wasUp = false;
        ttnLiveDown(i, L, millis(), netTtnMqttErr(state, tlsErr), state);
        return;
    }
    now = millis();
    L.wasUp = true;
    L.upSinceMs = now;
    if (L.everUp) ls.reconnects++;
    L.everUp = true;
    ls.up = true;
    ls.err = NLE_NONE;
    ls.state = 0;
    ls.sinceMs = now | 1;
    ttnCatchUp[i] = true;       // the newest uplink missed while down: one storage poll now
    netRestLast[i] = 0; netRestHold[i].release();
    dbgSerial.printf("Network sensor %d (TTN MQTT): connected, %s\n", i + 1, L.topic);
}

// wifiUp false: all connections are closed (they would only time out).
void netTtnMqttService(bool wifiUp)
{
    for (int i = 0; i < NET_SLOTS; i++) {
        bool want = false;
        if (wifiUp && gCfg.net[i].type == NET_REST && gCfg.net[i].format == NET_FMT_TTN && gCfg.net[i].ttn.live) {
            std::unique_ptr<NetSlotCfg> c(new (std::nothrow) NetSlotCfg());   // ~0.5 KB
            if (!c) return;
            { NetGuard ng; *c = gCfg.net[i]; }
            want = c->type == NET_REST && c->format == NET_FMT_TTN && c->ttn.live && netTtnCfgValid(*c);
            if (want) {
                TtnLive* L = ttnLive[i];
                if (L && (strcmp(L->cfg.ttn.apiKey, c->ttn.apiKey) || strcmp(L->cfg.ttn.app, c->ttn.app) ||
                          strcmp(L->cfg.ttn.dev, c->ttn.dev) || L->cfg.ttn.cluster != c->ttn.cluster)) {
                    ttnLiveFree(i);   // another application / device / key: a new connection
                    L = nullptr;
                }
                gNetLive[i].on = true;
                if (!L) {
                    L = new (std::nothrow) TtnLive();
                    if (!L) continue;
                    L->slot = i;
                    L->tls.setConnectionTimeout(TTN_MQTT_CONNECT_TIMEOUT_MS);
                    L->tls.setHandshakeTimeout(TTN_MQTT_HANDSHAKE_TIMEOUT_S);
                    L->mqtt.setSocketTimeout(TTN_MQTT_SOCKET_TIMEOUT_S);
                    L->mqtt.setKeepAlive(NET_TTN_MQTT_KEEPALIVE_S);
                    if (!L->mqtt.setBufferSize(NET_TTN_MQTT_BUFFER)) { delete L; continue; }   // >= 4 KB: PSRAM (psram.h)
                    L->mqtt.setCallback([L](char* t, uint8_t* p, unsigned n) { ttnLiveMessage(*L, t, p, n); });
                    ttnLive[i] = L;
                    L->cfg = *c;
                }
                L->cfg = *c;   // freshMin may change without a new connection
                const unsigned long now = millis();
                if (L->mqtt.connected()) {
                    L->mqtt.loop();
                    if (!L->mqtt.connected()) ttnLiveDown(i, *L, millis(), netTtnMqttErr(L->mqtt.state(), 0), L->mqtt.state());
                } else {
                    if (gNetLive[i].up) ttnLiveDown(i, *L, now, netTtnMqttErr(L->mqtt.state(), 0), L->mqtt.state());
                    if (L->next.due(now)) ttnLiveConnect(i, *L, now);
                }
                esp_task_wdt_reset();
            }
        }
        if (!want) ttnLiveFree(i);
    }
}

// ESPHome over REST (net_sensor.h NET_FMT_ESPHOME): GET <url>/events from the device's web_server - plain HTTP, its login from
// user:password@ in the URL (Basic, or Digest when the device asks for it: the first request goes without, the 401 says which).
// The state of every entity comes right after connecting; reading ends ESP_EVENTS_QUIET_MS after the last line (once a state
// arrived) or after ESP_EVENTS_MAX_MS. Returns the HTTP code (200, 401 ...), a negative HTTPClient error for a failed connect /
// no reply (httpErr set as for httpGet()).
constexpr uint32_t ESP_EVENTS_MAX_MS = 4000, ESP_EVENTS_QUIET_MS = 600, ESP_HEAD_MS = 3000;
int espEventsFetch(const char* url, NetExtra& extra, uint16_t& states)
{
    states = 0;
    char host[96];
    uint16_t port = 80;
    bool tls = false;
    if (!connUrlHostPort(url, host, sizeof(host), port, tls)) { noteHttp(HTTPC_ERROR_CONNECTION_REFUSED, url, 0); return HTTPC_ERROR_CONNECTION_REFUSED; }
    if (tls) {   // the event stream is read over a plain socket: say so instead of "connection refused"
        httpErr = ConnErr();
        httpErr.kind = CE_NO_HTTPS;
        httpErr.port = port;
        return HTTPC_ERROR_CONNECTION_REFUSED;
    }
    // user:password@ and the path in front of /events
    const char* p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char* hostEnd = p + strcspn(p, "/?#");
    char user[33] = "", pass[65] = "";
    for (const char* q = hostEnd; q > p; q--) {
        if (q[-1] != '@') continue;
        const char* colon = (const char*)memchr(p, ':', (size_t)(q - 1 - p));
        const size_t ul = colon ? (size_t)(colon - p) : (size_t)(q - 1 - p);
        const size_t pl = colon ? (size_t)(q - 1 - colon - 1) : 0;
        if (ul < sizeof(user)) { memcpy(user, p, ul); user[ul] = '\0'; }
        if (colon && pl < sizeof(pass)) { memcpy(pass, colon + 1, pl); pass[pl] = '\0'; }
        break;
    }
    char path[128];
    {
        size_t n = strcspn(hostEnd, "?#");
        while (n && hostEnd[n - 1] == '/') n--;
        const bool hasEvents = n >= 7 && !strncmp(hostEnd + n - 7, "/events", 7);
        snprintf(path, sizeof(path), "%.*s%s", (int)n, hostEnd, hasEvents ? "" : "/events");
    }
    IPAddress ip;
    if (!resolveHost(host, port, ip)) return HTTPC_ERROR_CONNECTION_REFUSED;
    String auth;   // the Authorization header of the next request
    for (int attempt = 0; attempt < 2; attempt++) {
        WiFiClient tcp;
        tcp.setTimeout(ESP_HEAD_MS);
        RequestDeadline deadline(&tcp, false);   // connect, headers and events: 20 s in all (a server could send headers forever)
        if (!tcp.connect(ip, port, HTTP_CONNECT_TIMEOUT_MS)) { noteHttp(HTTPC_ERROR_CONNECTION_REFUSED, url, 0); return HTTPC_ERROR_CONNECTION_REFUSED; }
        String req = String("GET ") + path + " HTTP/1.1\r\nHost: " + host + (port != 80 ? String(":") + port : String("")) +
                     "\r\nAccept: text/event-stream\r\nConnection: close\r\nUser-Agent: UWN/" FIRMWARE_VERSION "\r\n";
        if (auth.length()) req += "Authorization: " + auth + "\r\n";
        req += "\r\n";
        tcp.print(req);
        httpWipe((void*)req.c_str(), req.length());
        String status = tcp.readStringUntil('\n');
        if (!status.length()) { noteHttp(HTTPC_ERROR_READ_TIMEOUT, url, 0); return HTTPC_ERROR_READ_TIMEOUT; }
        const int sp = status.indexOf(' ');
        const int code = sp > 0 ? status.substring(sp + 1).toInt() : 0;
        bool chunked = false;
        String challenge;
        for (;;) {   // headers
            String h = tcp.readStringUntil('\n');
            h.trim();
            if (!h.length()) break;
            const int c = h.indexOf(':');
            if (c <= 0) continue;
            String name = h.substring(0, c);
            String val = h.substring(c + 1);
            val.trim();
            if (name.equalsIgnoreCase("Transfer-Encoding") && val.equalsIgnoreCase("chunked")) chunked = true;
            else if (name.equalsIgnoreCase("WWW-Authenticate") && (!challenge.length() || val.startsWith("Digest"))) challenge = val;
        }
        if (code == 401 && attempt == 0 && user[0]) {   // the device wants its login: answer the scheme it asked for
            tcp.stop();
            HttpDigest d;
            if (httpParseDigestChallenge(challenge.c_str(), d)) {
                char cn[17];
                snprintf(cn, sizeof(cn), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
                char hdr[512];
                if (!httpDigestAuthorization(d, user, pass, "GET", path, cn, hdr, sizeof(hdr))) break;
                auth = hdr;
                httpWipe(hdr, sizeof(hdr));
            } else {
                char up[100], b64[140];
                snprintf(up, sizeof(up), "%s:%s", user, pass);
                if (!httpBase64(up, strlen(up), b64, sizeof(b64))) break;
                auth = String("Basic ") + b64;
                httpWipe(up, sizeof(up));
                httpWipe(b64, sizeof(b64));
            }
            continue;
        }
        httpWipe(pass, sizeof(pass));
        if (code != 200) { noteHttp(code, url, 0); tcp.stop(); return code; }
        NetEspEvents ev(extra);
        HttpChunkDecoder ch;
        char buf[256], dec[256];
        const unsigned long start = millis();
        unsigned long lastData = start;
        while (millis() - start < ESP_EVENTS_MAX_MS && (!ev.states() || millis() - lastData < ESP_EVENTS_QUIET_MS)) {
            const int avail = tcp.available();
            if (avail <= 0) {
                if (!tcp.connected()) break;
                delay(10);
                continue;
            }
            const int n = tcp.read((uint8_t*)buf, avail < (int)sizeof(buf) ? avail : (int)sizeof(buf));
            if (n <= 0) continue;
            lastData = millis();
            if (!chunked) { ev.feed(buf, (size_t)n); continue; }
            for (size_t off = 0; off < (size_t)n && !ch.error() && !ch.done();) {
                size_t outLen = 0;
                off += ch.feed(buf + off, (size_t)n - off, dec, sizeof(dec), outLen);
                ev.feed(dec, outLen);
            }
            if (ch.error() || ch.done()) break;
        }
        tcp.stop();
        states = ev.states();
        httpErr = ConnErr();
        return 200;
    }
    httpWipe(pass, sizeof(pass));
    noteHttp(401, url, 0);
    return 401;
}

// Network sensors (net_sensor.h): a REST slot that is due, one request per
// call. The reply is parsed as it streams in, filtered to the mapped keys;
// the URL may carry a token - never logged.
void netRestService()
{
    ttnTestService();
    for (int i = 0; i < NET_SLOTS; i++) {
        if (gCfg.net[i].type != NET_REST) { netRestLast[i] = 0; netRestHold[i].release(); continue; }
        // TTN with the live connection up: the storage is not polled, except once after the (re)connect
        if (gCfg.net[i].format == NET_FMT_TTN && gNetLive[i].up && !ttnCatchUp[i]) continue;
        const unsigned long now = millis();
        const unsigned long pollMs = (unsigned long)gCfg.net[i].pollSec * 1000UL;
        if (!netRestHold[i].due(now) || (netRestLast[i] && now - netRestLast[i] < pollMs)) continue;
        std::unique_ptr<NetSlotCfg> cBuf(new (std::nothrow) NetSlotCfg());   // ~0.5 KB while polling
        if (!cBuf) return;
        NetSlotCfg& c = *cBuf;
        { NetGuard ng; c = gCfg.net[i]; }
        if (c.type != NET_REST) continue;
        NetSlotStatus& st = gNetStatus[i];
        if (c.format == NET_FMT_TTN) {
            if (!netTtnCfgValid(c)) continue;
            if (!timeIsValid()) {   // the certificate check needs the date
                netRestHold[i].retryIn(now, 5000UL);
                st.lastErr = NET_ERR_WAIT;
                continue;
            }
            if (tlsMayStart("network sensor") != TLS_GO) {
                netRestHold[i].retryIn(now, 10000UL);   // retry in 10 s (tls_gate.h)
                st.lastErr = NET_ERR_WAIT;
                continue;
            }
            netRestLast[i] = now | 1;
            const TtnFetch f = ttnFetch(c, ttnLastAt[i]);
            ttnApply(i, c, f);
            ttnCatchUp[i] = false;
            return;
        }
        if (!c.addr[0]) continue;
        if (urlIsHttps(c.addr) && tlsMayStart("network sensor") != TLS_GO) {
            netRestHold[i].retryIn(now, 10000UL);   // retry in 10 s (tls_gate.h)
            st.lastErr = NET_ERR_WAIT;
            continue;
        }
        netRestLast[i] = now | 1;
        if (c.format == NET_FMT_ESPHOME) {   // the device's event stream: the state of every entity
            NetExtra extra;
            uint16_t states = 0;
            const int code = espEventsFetch(c.addr, extra, states);
            const uint8_t res = code != 200 ? NET_ERR_HTTP : extra.n ? NET_ERR_NONE : NET_ERR_NO_VALUES;
            st.lastHttp = (int16_t)code;
            st.lastErr  = res;
            st.http     = res == NET_ERR_HTTP ? httpErr : ConnErr();
            if (res == NET_ERR_NONE) { st.received++; st.lastOkMs = millis(); netPost(i, VsValues(), nullptr, &extra); }
            else if (res == NET_ERR_HTTP) {
                st.failed++;
                char what[40];
                snprintf(what, sizeof(what), "Network sensor %d (ESPHome)", i + 1);
                logHttpErr(what, c.addr, httpErr, "");
            } else { st.failed++; dbgSerial.printf("Network sensor %d (ESPHome): no sensor values in the event stream\n", i + 1); }
            return;
        }
        JsonDocument filter(psramJsonAllocator()), doc(psramJsonAllocator());
        netFilter(c, filter);
        DeserializationError err = DeserializationError::EmptyInput;
        String body;
        const int code = httpGet(String(c.addr), body, [&](Stream& s) {
            err = deserializeJson(doc, s, DeserializationOption::Filter(filter));
        });
        NetExtra extra;   // the values live in the PSRAM
        const uint8_t res = netRestResult(c, code, err, doc.as<JsonVariantConst>(), extra);
        st.lastHttp = (int16_t)code;
        st.lastErr  = res;
        st.http     = res == NET_ERR_HTTP ? httpErr : ConnErr();
        if (res == NET_ERR_NONE) { st.received++; st.lastOkMs = millis(); netPost(i, VsValues(), nullptr, &extra); }
        else if (res == NET_ERR_HTTP) {
            st.failed++;
            char what[32];
            snprintf(what, sizeof(what), "Network sensor %d (REST)", i + 1);
            logHttpErr(what, c.addr, httpErr, body.c_str());
        }
        else { st.failed++; dbgSerial.printf("Network sensor %d (REST): HTTP %d, %s\n", i + 1, code, netErrKey(res)); }
        return;
    }
}

// The values of a slot's fields (out_fields.h) now, as the field mapping says; false = no memory.
bool customSlotValues(int target, PhLive& live, WxFieldVals& fv)
{
    std::unique_ptr<char[]> refs(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);
    if (!refs) return false;
    char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(refs.get());
    orefsTargetRefs(target, rows, OF_FIELDS_MAX);
    const OfTable t = ofFields(target);
    for (int i = 0; i < t.n && i < OF_FIELDS_MAX; i++) fv.has[i] = ofReadRef(target, i, rows[i], &live, fv.v[i]);
    return true;
}

// The Ecowitt protocol body (custom upload with CU_ECOWITT) from the values the
// placeholders give (wind, gust and direction now by default, like a gateway), the rain periods,
// today's highest gust and the extra values. PASSKEY: MD5 of the station MAC
// in upper-case hex, like an Ecowitt gateway (stable, identifies the node).
bool customEcowittBody(int slot, PhLive& live, char* out, size_t len)
{
    static char passkey[33] = "";
    if (!passkey[0]) {
        uint8_t mac[6], md[16];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        char m[18];
        snprintf(m, sizeof(m), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        mbedtls_md5((const unsigned char*)m, strlen(m), md);
        for (int i = 0; i < 16; i++) snprintf(passkey + 2 * i, 3, "%02X", md[i]);
    }
    std::unique_ptr<EcowittObs> oBuf(new (std::nothrow) EcowittObs());
    std::unique_ptr<WxFieldVals> fv(new (std::nothrow) WxFieldVals());
    if (!oBuf || !fv || !customSlotValues(OFT_ECOWITT1 + slot, live, *fv)) return false;
    EcowittObs& o = *oBuf;
    char date[24] = "";
    {
        int64_t e;
        if (epochNow(e)) { time_t t = (time_t)e; struct tm u; gmtime_r(&t, &u); strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &u); }
    }
    o.passkey = passkey;
    o.stationType = "UWN_" FIRMWARE_VERSION;
    o.model = "UWN";
    o.freq = gCfg.rfBand == 0 ? "868M" : "915M";   // EU, else US / AU (rf_band.h)
    o.dateUtc = date;
    o.runtimeSec = (long)uptimeSec();
    wxFillEcowitt(OFT_ECOWITT1 + slot, *fv, o);   // the values of the slot's fields now (by default wind, gust and direction now, like a gateway), no window
    return ecowittBody(o, out, len);
}

// The CumulusMX JSON body (custom upload with CU_CMX): the slot's fields as they are mapped, metric.
bool customCmxBody(int slot, PhLive& live, char* out, size_t len)
{
    std::unique_ptr<CmxObs> oBuf(new (std::nothrow) CmxObs());
    std::unique_ptr<WxFieldVals> fv(new (std::nothrow) WxFieldVals());
    const int target = OFT_CMX1 + slot;
    if (!oBuf || !fv || !customSlotValues(target, live, *fv)) return false;
    int64_t e;
    if (!epochNow(e)) return false;
    oBuf->epoch = e;
    wxFillCmx(target, *fv, *oBuf);
    return cmxJsonBody(*oBuf, out, len);
}

// Custom uploads (custom_upload.h): due ones, one per call.
unsigned long customLast[CUSTOM_UPLOADS] = {};   // millis() of the last send (or of the start), 0 = off
Backoff       customHold[CUSTOM_UPLOADS];        // an explicit short wait (TLS memory) before the next try
void customUploadService()
{
    if (!timeIsValid()) return;
    static PhLive live;
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        customUploadLock();
        const bool on = customUploads()[i].url[0] != '\0';
        customUploadUnlock();
        if (!on) { customLast[i] = 0; customHold[i].release(); continue; }
        std::unique_ptr<CustomUpload> uBuf(new (std::nothrow) CustomUpload());   // ~0.5 KB while sending
        if (!uBuf) return;
        CustomUpload& u = *uBuf;
        customUploadLock();
        u = customUploads()[i];
        customUploadUnlock();
        if (!u.url[0]) { customLast[i] = 0; customHold[i].release(); continue; }
        const unsigned long now = millis();
        if (!customLast[i]) { customLast[i] = now; continue; }   // first send one interval after enabling / start
        if (now - customLast[i] < (unsigned long)u.intervalSec * 1000UL || !customHold[i].due(now)) continue;
        if (urlIsHttps(u.url) && tlsMayStart("custom upload") != TLS_GO) {
            customHold[i].retryIn(now, 10000UL);   // retry in 10 s (tls_gate.h)
            continue;
        }
        customLast[i] = now;
        wxTake();
        const WindStats w = wind10;
        wxGive();
        phLiveInit(live, &w);
        std::unique_ptr<NotifyReq> reqBuf(new (std::nothrow) NotifyReq());   // ~1 KB while sending
        if (!reqBuf) return;
        NotifyReq& req = *reqBuf;
        bool urlCut = false, bodyCut = false;
        phRender(u.url, req.url, sizeof(req.url), PE_URL, phLiveLookup, &live, &urlCut);
        if (u.post == CU_ECOWITT) {
            req.post = true;
            strcpy(req.contentType, "application/x-www-form-urlencoded");
            bodyCut = !customEcowittBody(i, live, req.body, sizeof(req.body));
        } else if (u.post == CU_CMX) {
            req.post = true;
            strcpy(req.contentType, "application/json");
            bodyCut = !customCmxBody(i, live, req.body, sizeof(req.body));
        } else if (u.post) {
            req.post = true;
            const bool json = u.body[0] == '{' || u.body[0] == '[';
            strcpy(req.contentType, json ? "application/json" : "text/plain");
            phRender(u.body, req.body, sizeof(req.body), json ? PE_JSON : PE_NONE, phLiveLookup, &live, &bodyCut);
        }
        if (urlCut || bodyCut) {   // never send a cut URL / body (e.g. invalid JSON)
            dbgSerial.printf("Custom upload %d: %s too long with the values filled in - not sent\n", i + 1, urlCut ? "URL" : "body");
            outReport(OUT_CUSTOM_FIRST + i, false, 0, urlCut ? "URL too long, not sent" : "body too long, not sent");
            return;
        }
        char reply[48];
        const int code = notifyHttp(req, reply, sizeof(reply));
        const bool ok = httpOk(code);
        if (ok) dbgSerial.printf("Custom upload %d: HTTP %d -> OK\n", i + 1, code);
        else {
            char what[24];
            snprintf(what, sizeof(what), "Custom upload %d", i + 1);
            logHttpErr(what, req.url, httpErr, reply);
        }
        outReport(OUT_CUSTOM_FIRST + i, ok, code, reply, ok ? nullptr : &httpErr);
        return;   // one request per loop pass
    }
}

// InfluxDB / VictoriaMetrics push with backfill (influx_queue.h, B4). Every
// interval the current values become one line-protocol body with its own
// timestamp, which goes into a PSRAM ring; the ring is sent oldest first in
// chunks of <= 8 KB, one request per loop pass. On an outage (no Wi-Fi, no
// reply, 5xx, 401/403/404/408/429) the bodies stay and are retried with
// backoff (30 s doubling to 10 min); a refused chunk (other 4xx) is dropped
// with a log line. A full ring drops the oldest push. RAM only: lost on a
// restart. Without PSRAM (ring not allocated) it is best-effort as before.
InfluxQueue  influxQ;
uint8_t*     influxBuf = nullptr;
portMUX_TYPE influxMux = portMUX_INITIALIZER_UNLOCKED;
InfluxBacklogStatus influxSnap;

void influxPublish()
{
    InfluxBacklogStatus s;
    s.active          = influxQ.attached();
    s.pushes          = influxQ.count();
    s.bytes           = influxQ.used();
    s.capacity        = influxQ.capacity();
    s.oldestEpoch     = influxQ.oldestEpoch();
    s.droppedFull     = influxQ.droppedFull();
    s.droppedRejected = influxQ.droppedRejected();
    portENTER_CRITICAL(&influxMux);
    influxSnap = s;
    portEXIT_CRITICAL(&influxMux);
}

// Allocate the ring (PSRAM only - internal RAM is too scarce for it) when the
// push is on; free it when it is switched off.
void influxRing(bool on)
{
    if (on && !influxBuf) {
        static bool warned = false;
        influxBuf = (uint8_t*)heap_caps_malloc(INFLUX_BACKLOG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (influxBuf) {
            influxQ.attach(influxBuf, INFLUX_BACKLOG_BYTES);
            dbgSerial.printf("InfluxDB: backlog ring %u KB in PSRAM\n", (unsigned)(INFLUX_BACKLOG_BYTES / 1024));
        } else if (!warned) {
            warned = true;
            dbgSerial.println("InfluxDB: no PSRAM for the backlog - pushes are best-effort (not queued)");
        }
        influxPublish();
    } else if (!on && influxBuf) {
        if (influxQ.count()) dbgSerial.printf("InfluxDB: push off - %u queued pushes discarded\n", (unsigned)influxQ.count());
        influxQ.detach();
        heap_caps_free(influxBuf);
        influxBuf = nullptr;
        influxPublish();
    }
}

// URL, token and measurement: written by the web task under wxUploadLock(),
// so the upload task works on a copy taken under it (a save during a push
// must never pair the new URL with the old token). ~550 bytes: on the heap
// only while a push is built or sent, not in the scarce static RAM.
struct InfluxSettings {
    char url[sizeof(Config::influxUrl)];
    char token[sizeof(Config::influxToken)];
    char measurement[sizeof(Config::influxMeasurement)];
};

std::unique_ptr<InfluxSettings> copyInfluxSettings()
{
    std::unique_ptr<InfluxSettings> s(new (std::nothrow) InfluxSettings());
    if (!s) return s;
    wxTake();
    memcpy(s->url, gCfg.influxUrl, sizeof(s->url));
    memcpy(s->token, gCfg.influxToken, sizeof(s->token));
    memcpy(s->measurement, gCfg.influxMeasurement, sizeof(s->measurement));
    wxGive();
    s->url[sizeof(s->url) - 1] = s->token[sizeof(s->token) - 1] = s->measurement[sizeof(s->measurement) - 1] = '\0';
    return s;
}

int influxPost(const InfluxSettings& cfg, const char* body, size_t len)
{
    String reply;
    const int code = httpPostText(cfg.url, influxAuthHeader(cfg.token).c_str(), body, len, reply);
    if (httpOk(code)) {
        outReport(OUT_INFLUX, true);
    } else {
        const String why = code > 0 ? reply : HTTPClient::errorToString(code);
        outReport(OUT_INFLUX, false, code, why.c_str(), &httpErr);
        logHttpErr("InfluxDB", cfg.url, httpErr, why.c_str());
    }
    return code;
}

// Capture: once per interval, also while Wi-Fi is down (called before the
// task's Wi-Fi check).
void influxCaptureService()
{
    const bool on = gCfg.wifiEn && gCfg.influxEn && gCfg.influxUrl[0];   // single bytes: no lock needed
    influxRing(on);
    if (!on) return;
    static unsigned long lastMs = 0;
    static Backoff tlsWait;                              // no ring: an HTTPS push waits for TLS memory (the interval is not used up)
    const unsigned long now = millis();
    const unsigned long intervalMs = (unsigned long)gCfg.influxIntervalSec * 1000UL;
    if (lastMs == 0) { lastMs = now; return; }           // first pass: let values + clock settle
    if (now - lastMs < intervalMs || !tlsWait.due(now)) return;
    if (!timeIsValid()) return;                           // the timestamp travels in the packet
    int64_t epoch;
    if (!epochNow(epoch)) return;
    const unsigned long prevMs = lastMs;
    lastMs = now;
    const std::unique_ptr<InfluxSettings> cfg = copyInfluxSettings();
    if (!cfg) return;
    std::string body;
    const bool up = wifiIsConnected();
    buildInfluxLineProtocol(body, epoch, up ? (int)WiFi.RSSI() : 0, up, cfg->measurement);
    if (body.empty()) return;
    if (!influxQ.attached()) {                            // no ring: send now or never (old behaviour)
        if (!up || fwUpdateBusy()) return;
        if (urlIsHttps(cfg->url) && tlsMayStart("InfluxDB") != TLS_GO) {
            lastMs = prevMs;                              // keep the sample for the retry (a new body with the then current values) ...
            tlsWait.retryIn(now, 10000UL);                // ... in 10 s, as the weather networks keep their window
            return;
        }
        influxPost(*cfg, body.data(), body.size());
        return;
    }
    const size_t before = influxQ.droppedFull();
    influxQ.push((uint32_t)epoch, body.data(), body.size());
    if (influxQ.droppedFull() != before && influxQ.droppedFull() % 100 == 1)   // first drop, then every 100th
        dbgSerial.printf("InfluxDB backlog full: oldest push dropped (%u so far)\n", (unsigned)influxQ.droppedFull());
    if (!up && influxQ.noteOffline())
        dbgSerial.println("InfluxDB: Wi-Fi down - buffering pushes");
    influxPublish();
}

// Send: one chunk of the oldest queued bodies per call (Wi-Fi up checked).
void influxPushService()
{
    if (!influxQ.attached() || !influxQ.due(millis())) return;
    const std::unique_ptr<InfluxSettings> cfg = copyInfluxSettings();
    if (!cfg || !cfg->url[0]) return;
    const bool https = urlIsHttps(cfg->url);
    if (https && tlsMayStart("InfluxDB") != TLS_GO) return;   // not enough memory / a web page is busy
    std::string chunk;
    chunk.reserve(INFLUX_CHUNK_BYTES);                        // >= 4 KB: malloc takes it from the PSRAM
    const size_t n = influxQ.peek(chunk, INFLUX_CHUNK_BYTES);
    if (!n) return;
    const int code = influxPost(*cfg, chunk.data(), chunk.size());
    const size_t queued = influxQ.count();
    const InfluxEvent ev = influxQ.result(code, n, millis());
    if (ev.outageStarted)
        dbgSerial.printf("InfluxDB %s - buffering pushes (%u queued, retry in %u s)\n", influxFailWhy(code),
                         (unsigned)influxQ.count(), (unsigned)(influxQ.retryDelayMs() / 1000));
    if (ev.action == IR_DROP)
        dbgSerial.printf("InfluxDB refused %u push(es) (HTTP %d) - dropped, not retried\n", (unsigned)n, code);
    if (ev.cleared)
        dbgSerial.printf("InfluxDB backlog cleared: %u pushes sent late, %u lost\n", (unsigned)ev.resent, (unsigned)ev.dropped);
    else if (ev.action == IR_OK && queued > n)
        dbgSerial.printf("InfluxDB push: HTTP %d, %u pushes / %u bytes, %u still queued\n",
                         code, (unsigned)n, (unsigned)chunk.size(), (unsigned)influxQ.count());
    else if (ev.action == IR_OK)
        dbgSerial.printf("InfluxDB push: HTTP %d, %u bytes\n", code, (unsigned)chunk.size());
    influxPublish();
}

void wxUploadTask(void*)
{
    // Task watchdog (120 s, main.cpp), fed before every network step: each
    // request is bounded by its timeouts (connect 5 s, TLS 8 s, read 8 s per
    // chunk), so only a hang - not a slow server - reaches the 120 s.
    esp_task_wdt_add(nullptr);
    for (;;) {
        esp_task_wdt_reset();
        vTaskDelay(1000 / portTICK_PERIOD_MS);
        influxCaptureService();   // InfluxDB values are queued also while Wi-Fi is down (backfill)
        weewxService();           // WeeWX archive records: into the ring / day files also while Wi-Fi is down
        if (!gCfg.wifiEn || !wifiIsConnected()) { netTtnMqttService(false); continue; }
        // Firmware upload in progress (ota_upload.h): no update check,
        // notifications, custom uploads or weather networks meanwhile - the
        // windows keep aggregating and are sent afterwards.
        if (fwUpdateBusy()) continue;
        ghInstallService();                // "Install now" (gh_update.h)
        esp_task_wdt_reset();
        updateCheckPoll();
        esp_task_wdt_reset();
        weewxServiceBetween();             // a long request above must not delay a WeeWX record by more than a few seconds (same task)
        alarmsNotifyService(notifyHttp);   // one request at a time, never in parallel with the uploads
        esp_task_wdt_reset();
        weewxServiceBetween();
        customUploadService();
        esp_task_wdt_reset();
        weewxServiceBetween();
        netTtnMqttService(true);           // network sensors, TTN live connections (their messages arrive here)
        esp_task_wdt_reset();
        netRestService();                  // network sensors (net_sensor.h), REST slots
        weewxServiceBetween();

        for (int i = 0; i < (int)WX_TARGET_COUNT; i++) {
            esp_task_wdt_reset();
            weewxServiceBetween();   // the previous network's request may have taken seconds
            Target& t = targets[i];
            const unsigned long now = millis();

            wxTake();
            bool enabled;
            int  intervalSec;
            targetConfig(i, enabled, intervalSec);
            if (!enabled) {
                t.windowStartMs = 0;
                ofClearWindows(wxTargetOf(i), t.win);
                wxGive();
                continue;
            }
            if (t.windowStartMs == 0) t.windowStartMs = now;
            const unsigned long intervalMs = (unsigned long)intervalSec * 1000UL;
            if (now - t.windowStartMs < intervalMs) {
                wxGive();
                continue;
            }
            // Normally sent within seconds of the interval ending. Much older
            // means WiFi or the clock was gone for a while (this loop skips
            // everything without WiFi, pushCycle keeps aggregating): start a
            // fresh window rather than upload an hours-long average as current.
            if (now - t.windowStartMs >= 2 * intervalMs) {
                ofClearWindows(wxTargetOf(i), t.win);
                t.windowStartMs = now;
                setReply(t.st, "window restarted after an outage");
                wxGive();
                continue;
            }
            // Local date/time is part of every request and the daily rain
            // total resets at local midnight — keep aggregating until the
            // clock is known instead of sending wrong timestamps.
            if (!timeIsValid()) {
                setReply(t.st, "waiting for NTP time sync");
                wxGive();
                continue;
            }
            if (ofWindowsEmpty(wxTargetOf(i), t.win)) {
                t.windowStartMs = now;
                setReply(t.st, "no sensor data in this window");
                wxGive();
                continue;
            }
            // HTTPS networks (by their URL: WU, Windy, openSenseMap): only with enough memory and no heavy
            // web page in progress (tls_gate.h) - the window keeps aggregating meanwhile
            if (urlIsHttps(targetBaseUrl(i)) && tlsMayStart(t.st.name) != TLS_GO) {
                setReply(t.st, "waiting for free memory / web page");
                wxGive();
                continue;
            }
            WxFieldVals fv;
            ofTakeWindows(wxTargetOf(i), t.win, fv);   // the values of the window (the windows are cleared)
            t.windowStartMs = now;
            Creds c;
            copyCreds(i, c);
            wxGive();

            // from the fields to the request (out_fields.h): the values of every field of this network's table
            Reading r;
            ExtraValues x;
            float rain24h;
            wxFillReading(wxTargetOf(i), fv, r, x, rain24h);
            r.luxFromSolar = r.hasLux && srcLightLuxFromSolar();
            sendOne(i, r, x, rain24h, c);
        }

        esp_task_wdt_reset();
        influxPushService();   // InfluxDB / VictoriaMetrics: one chunk of the queue per pass
    }
}

} // namespace

void influxBacklogStatus(InfluxBacklogStatus& out)
{
    portENTER_CRITICAL(&influxMux);
    out = influxSnap;
    portEXIT_CRITICAL(&influxMux);
}

void wxUploadSetup()
{
    for (size_t i = 0; i < WX_TARGET_COUNT; i++) {   // the upload windows (out_window.h): PSRAM, one per field of the network's table
        void* p = bigAlloc(sizeof(FieldWindowFb) * OF_FIELDS_MAX);
        if (!p) abort();
        targets[i].win = new (p) FieldWindowFb[OF_FIELDS_MAX];
    }
    // RTC RAM if valid (restart, watchdog, OTA keeping the layout), else -
    // after a power loss or a moved RTC layout - the NVS copy (only with
    // rainPersist on; off = start at 0, the copy is not read). Daily values,
    // pending rain and week/month/year are taken together from one source,
    // so nothing is counted twice. The roll-over to the current date happens
    // once the clock is known (rollDailyRain()).
    RainRecord nvs = {};
    int nvsVersion = 0;
    const bool nvsOk = gCfg.rainPersist && loadRainNvs(nvs, nvsVersion);
    const bool dailyOk = dailyRainOk(), pendingOk = pendingRainOk(), periodsOk = periodRainOk(), extraOk = extraRainOk(), extOk = extRainOk();
    wxTake();
    if (dailyOk && pendingOk && periodsOk) {
        if (!extraOk) {   // RTC RAM of an older firmware: wind run / rain event from the flash copy, else empty
            RainRecord r = rainRecordNow();
            r.x = nvsOk && nvs.d.ymd == r.d.ymd ? nvs.x : RainExtra{};
            rainRecordStore(r);
        }
        if (!extOk) {     // no sunshine / wind run periods in the RTC RAM (the update from a version 3 firmware): from the flash copy of the same day, else derived
            RainRecord r = rainRecordNow();
            if (nvsOk && nvs.d.ymd == r.d.ymd) r.e = nvs.e;
            else rainRecordDeriveExt(r);
            rainRecordStore(r);
        }
        dbgSerial.printf("WX: daily rain total restored from RTC RAM: %.2f mm (date %ld)\n",
                         rtcRain.mm, (long)rtcRain.ymd);
    } else if (nvsOk) {
        rainRecordStore(nvs);
        dbgSerial.printf("WX: rain restored from flash%s: today %.2f mm (date %ld), yesterday %.2f mm, "
                         "week/month/year %.1f / %.1f / %.1f mm\n",
                         nvsVersion == 1 ? " (old format: week/month/year only)" : "",
                         nvs.d.mm, (long)nvs.d.ymd, nvs.d.prevMm, nvs.p.weekMm, nvs.p.monthMm, nvs.p.yearMm);
    } else {
        // reset only the invalid parts
        RainRecord r = rainRecordNow();
        if (!dailyOk)   r.d = RainDaily{};
        if (!periodsOk) r.p = RainPeriods{};
        if (!pendingOk) r.pendingMm = r.pendingSunSec = 0.0f;
        if (!extraOk)   r.x = RainExtra{};
        rainRecordDeriveExt(r);
        rainRecordStore(r);
    }
    wxGive();
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    rainSave = RainSaveState{};
    rainSave.saved = nvsOk;         // no copy yet: the first change is written right away
    if (nvsOk) rainSave.last = nvs;
    rainSave.lastSaveSec = uptimeSec();
    rainReady = true;
    xSemaphoreGive(rainNvsMutex);

    // 12 KB: mbedTLS's handshake (Weather Underground is HTTPS-only) needs
    // noticeably more stack than plain HTTP. Core 0, same as the web server
    // task — keeps network work off the core running the sampling loop.
    xTaskCreatePinnedToCore(wxUploadTask, "wxUpload", 12288, nullptr, 1, nullptr, 0);
}

void wxUploadPushCycle(const WindStats& w10)
{
    const StationSnap stn = stSnap();
    static unsigned long lastPushMs = 0;
    const unsigned long nowMs = millis();
    // the cycle's length for the wind run: the time since the previous call,
    // at most 30 min (a longer gap is a pause, not wind)
    const float cycleSec = lastPushMs && nowMs - lastPushMs <= 30UL * 60UL * 1000UL ? (nowMs - lastPushMs) / 1000.0f : 0.0f;
    lastPushMs = nowMs;
    // the sources first: srcActive() takes the tables' lock, which must never be taken under wxMutex (locks.h: a leaf takes
    // nothing). Under it, it deadlocked against the upload task, which holds the tables' lock and then reads the daily
    // statistics (InfluxDB line -> derivedNow -> wxDailyStats; GitHub #27, core dump of 4.2.4).
    const bool rainSrc = srcActive(SV_RAIN), windSrc = srcActive(SV_WIND);
    wxTake();
    wind10 = w10;
    bool running[WX_TARGET_COUNT];
    for (size_t i = 0; i < WX_TARGET_COUNT; i++) running[i] = targets[i].windowStartMs != 0;   // only while a window is actually running, so a network enabled later doesn't send hours of stale data
    const bool clock = rollDailyRain();
    if (rainSrc && stn.base.rainMm > 0.0f) {
        RainRecord r = rainRecordNow();
        rainRecordAddRain(r, stn.base.rainMm, clock, (int64_t)time(nullptr));   // clock unknown: pending
        rainRecordStore(r);
    }
    if (windSrc && clock && cycleSec > 0.0f && stn.base.windSpeedMs > 0.0f) {   // wind run: the cycle's mean wind x its length
        RainRecord r = rainRecordNow();
        rainRecordAddWindRun(r, stn.base.windSpeedMs * cycleSec, clock);
        rainRecordStore(r);
    }
    wxGive();

    // Every running window takes the cycle's values of its fields: the references are resolved here (the tables' locks), outside
    // wxMutex; the windows themselves are a leaf under it. After the cycle's rain is booked, the snapshot is the cycle's (wind: the cycle's own wind for the raw
    // fallback, the 10-min wind from the daily statistics).
    {
        std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
        std::unique_ptr<char[]> refs(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);
        std::unique_ptr<OfFeed[]> feed(new (std::nothrow) OfFeed[OF_FIELDS_MAX]);
        if (live && refs && feed) {
            phLiveInit(*live, nullptr, false);
            char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(refs.get());
            for (size_t i = 0; i < WX_TARGET_COUNT; i++) {
                if (!running[i]) continue;
                orefsTargetRefs(wxTargetOf((int)i), rows, OF_FIELDS_MAX);
                ofReadFeed(wxTargetOf((int)i), rows, live.get(), feed.get());
                wxTake();
                if (targets[i].windowStartMs != 0) ofApplyFeed(wxTargetOf((int)i), feed.get(), targets[i].win);
                wxGive();
            }
            weewxCycle(live.get(), rows);   // WeeWX archive records (weewx_out.h): returns at once while the output is off
        }
    }

    // Flash copy: at most hourly and only when changed, plus at the day
    // roll-over (rain_stats.h). Written outside wxMutex.
    if (!clock) return;
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    if (!rainReady) { xSemaphoreGive(rainNvsMutex); return; }
    wxTake();
    const RainRecord toSave = rainRecordNow();
    const int32_t ymd = rtcRain.ymd;
    wxGive();
    if (rainSaveDue(rainSave, toSave, uptimeSec(), ymd, gCfg.rainPersist) && !writeRainNvs(toSave)) {
        rainSaveFailed(rainSave);
        dbgSerial.println("WX: FAILED to save rain statistics to flash (NVS full?), retry in 1 h.");
    }
    xSemaphoreGive(rainNvsMutex);
}

// Settings -> System: one part of the rain / sunshine record back to 0, the
// flash copy updated right away (rain_stats.h). The rain reset also sets
// "rain since start" to 0; each keeps the other's values.
static void rainRecordReset(bool rain)
{
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    wxTake();
    RainRecord r = rainRecordNow();
    if (rain) {
        r.d.mm = r.d.prevMm = 0.0f;
        r.d.lastRainEpoch = 0;
        r.p.weekMm = r.p.monthMm = r.p.yearMm = 0.0f;
        r.pendingMm = 0.0f;
        r.x.eventMm = 0.0f;
        r.x.eventStartEpoch = 0;
    } else {
        r.d.sunSec = r.d.prevSunSec = 0.0f;
        r.pendingSunSec = 0.0f;
        r.e.sunP.weekMm = r.e.sunP.monthMm = r.e.sunP.yearMm = 0.0f;
    }
    rainRecordStore(r);
    rollDailyRain();
    const RainRecord cur = rainRecordNow();
    wxGive();
    if (rainReady && gCfg.rainPersist && writeRainNvs(cur)) {
        rainSave.saved = true;
        rainSave.last = cur;
        rainSave.lastSaveSec = uptimeSec();
    }
    xSemaphoreGive(rainNvsMutex);
    if (rain) resetRainAccumulator();   // "rain since start"; the per-path windows keep counting
    dbgSerial.printf("WX: %s statistics reset (settings).\n", rain ? "rain" : "sunshine");
}

bool rainPeriodsSet(float weekMm, float monthMm, float yearMm)
{
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    wxTake();
    const bool clock = rollDailyRain();   // the periods of today first
    RainRecord cur;
    if (clock) {
        RainRecord r = rainRecordNow();
        rainPeriodsApplyStart(r.p, weekMm, monthMm, yearMm);
        rainRecordStore(r);
        cur = rainRecordNow();
    }
    wxGive();
    if (clock && rainReady && gCfg.rainPersist && writeRainNvs(cur)) {
        rainSave.saved = true;
        rainSave.last = cur;
        rainSave.lastSaveSec = uptimeSec();
    }
    xSemaphoreGive(rainNvsMutex);
    if (clock) dbgSerial.printf("WX: rain start values set (week %.1f, month %.1f, year %.1f mm).\n",
                                cur.p.weekMm, cur.p.monthMm, cur.p.yearMm);
    return clock;
}

bool rainStatsBlob(uint8_t out[])
{
    if (!rainReady) return false;
    wxTake();
    const RainRecord r = rainRecordNow();
    wxGive();
    rainBlobEncode4(r, out);
    return true;
}

bool rainStatsRestoreBlob(const uint8_t* in, size_t n)
{
    RainRecord r;
    if (!in || !rainBlobDecode(in, n, r)) return false;
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    wxTake();
    rainRecordStore(r);   // RTC RAM: the next start takes it (it survives ESP.restart())
    wxGive();
    uint8_t buf3[RAIN_BLOB_SIZE], buf4[RAIN_BLOB4_SIZE];
    rainBlobEncode(r, buf3);
    rainBlobEncode4(r, buf4);
    Preferences prefs;   // past the seal: the restore's own write (storage_write.h)
    if (prefs.begin(RAIN_NVS_NAMESPACE, false, "cfgdata")) {
        blobSave(prefs, RAIN_NVS_KEY, buf3, sizeof(buf3));
        blobSave(prefs, RAIN_NVS_KEY4, buf4, sizeof(buf4));
        prefs.end();
    }
    xSemaphoreGive(rainNvsMutex);
    return true;
}

void rainStatsReset()     { rainRecordReset(true); }
void sunshineStatsReset() { rainRecordReset(false); }

void rainStatsFlush()
{
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    if (rainReady) {
        wxTake();
        rollDailyRain();   // clock known: pending rain into today first
        const RainRecord cur = rainRecordNow();
        wxGive();
        if (rainFlushDue(rainSave, cur, uptimeSec(), gCfg.rainPersist)) {
            if (writeRainNvs(cur)) {
                dbgSerial.printf("WX: rain statistics saved to flash before restart (today %.2f mm).\n", cur.d.mm);
            } else {
                rainSaveFailed(rainSave);
                dbgSerial.println("WX: FAILED to save rain statistics to flash before restart.");
            }
        }
    }
    xSemaphoreGive(rainNvsMutex);
}

static bool restartKeepsLoraSession = true;

void systemRestartRejoin(const char* reason)
{
    restartKeepsLoraSession = false;
    systemRestart(reason);
}

void storesFlushAll()
{
    rainStatsFlush();
    counterStoreFlush();   // the counters' totals and periods (counter_store.h)
    ulFlush();             // the UWN-Link receiver's last counter (uwn_link_run.h)
    recordsFlush();
    historyStoreFlush();
}

void systemRestart(const char* reason)
{
    dbgSerial.printf("Restart: %s\n", reason ? reason : "");
    resetHistoryNoteRestart(reason);   // the reason and the uptime for the reset history
    rollbackConfirmBeforeRestart();    // a planned restart: a pending update is confirmed first (rollback_guard.h)
    storesFlushAll();
    if (restartKeepsLoraSession) loraKeepSessionForRestart();   // settings, OTA: no new join
    delay(100);   // let the log line out
    ESP.restart();
}

void rainStatsForgetRtc()
{
    wxTake();
    memset(&rtcRainState, 0, sizeof(rtcRainState));   // every part's magic gone: read as invalid at the next start
    wxGive();
}

void wxUploadLock()   { wxTake(); }
void wxUploadUnlock() { wxGive(); }

void wxUploadStatus(WxTargetStatus out[WX_TARGET_COUNT])
{
    wxTake();
    for (size_t i = 0; i < WX_TARGET_COUNT; i++) {
        out[i] = targets[i].st;
        targetConfig((int)i, out[i].enabled, out[i].intervalSec);
    }
    wxGive();
}

float wxDailyRainMm(bool& valid)
{
    wxTake();
    valid = rollDailyRain() && rtcRain.ymd != 0;
    float mm = valid ? rtcRain.mm : rtcRain.mm + rtcPending.mm;
    wxGive();
    return mm;
}

void wxDailyStats(WxDailyStats& out)
{
    out = WxDailyStats{};
    // a reader that may skip a cycle (InfluxDB line, status page, records): after 5 s "no value" rather than a hang
    // (lock_diag.h; GitHub #27 was a deadlock right here)
    lockOrderEnter(LOCK_LEAF);
    if (!lockTakeFor(wxMutex, "wx data", 5000)) { lockOrderLeave(LOCK_LEAF); return; }
    out.valid      = rollDailyRain() && rtcRain.ymd != 0;
    out.rainTodayMm = rtcRain.mm;
    out.sunTodaySec = rtcRain.sunSec;
    out.yesterdayValid   = prevIsYesterday();
    out.rainYesterdayMm  = rtcRain.prevMm;
    out.sunYesterdaySec  = rtcRain.prevSunSec;
    out.lastRainEpoch    = rtcRain.lastRainEpoch;
    out.rainWeekMm       = rtcPeriods.p.weekMm;
    out.rainMonthMm      = rtcPeriods.p.monthMm;
    out.rainYearMm       = rtcPeriods.p.yearMm;
    out.windRunTodayM    = rtcExtra.x.windRunM;
    {
        const RainRecord r = rainRecordNow();
        out.rainEventValid = rainEventNow(r, (int64_t)time(nullptr), out.rainEventMm, out.rainEventStartEpoch);
    }
    out.wind10 = wind10;
    wxGive();
}

bool wxStationCounter(uint8_t which, uint8_t view, float& v)
{
    if (which >= RCT_COUNT) return false;
    wxTake();
    const bool clock = rollDailyRain();
    const RainRecord r = rainRecordNow();
    wxGive();
    if (!clock && view != VW_LAST) return false;
    CounterPeriods c[RCT_COUNT];
    rainRecordCounters(r, c);
    return cpView(c[which], (ViewId)view, v);
}

void wxAddSunshine(float sec)
{
    if (sec <= 0.0f) return;
    wxTake();
    const bool clock = rollDailyRain();
    RainRecord r = rainRecordNow();
    rainRecordAddSun(r, sec, clock);
    rainRecordStore(r);
    wxGive();
}

// Lock-free on purpose: the settings save calls it while it holds wxUploadLock (= wxMutex), and a second take of that
// mutex blocked the web task for good (watchdog restart after 120 s, the setting not saved; 4.2.4). The upload task
// writes "checking ..." itself when it starts the check; until then wxUpdateChecking() already says busy.
void wxUpdateCheckNow()
{
    updateForce = true;
}

bool wxUpdateChecking() { return updateForce; }

void wxUpdateAvailable(char* out, size_t len, bool* test)
{
    wxTake();
    strlcpy(out, updateLatest, len);
    if (test) *test = updateLatest[0] && updateLatestTest;
    wxGive();
}

bool ghInstallOffered(char* tag, size_t len)
{
    wxTake();
    const bool ok = updateLatest[0] && updateRepo[0];
    strlcpy(tag, ok ? updateLatest : "", len);
    wxGive();
    return ok;
}

bool ghInstallRequest(const char* tag)
{
    wxTake();
    // never on a node without an admin password (an open node: whoever reaches it would choose its firmware) - web and MQTT alike
    const bool ok = gCfg.webAdminPass[0] && updateLatest[0] && updateRepo[0] && !strcmp(tag, updateLatest) &&
                    !ghInstPending && ghInst.state != GH_INST_RUNNING && ghInst.state != GH_INST_DONE && !fwUpdateBusy();
    if (ok) {
        strlcpy(ghInstTag, tag, sizeof(ghInstTag));
        ghInstPending = true;
        ghInst = { GH_INST_RUNNING, 0, 0, "waiting", ConnErr() };
    }
    wxGive();
    return ok;
}

GhInstallStatus ghInstallStatus()
{
    wxTake();
    const GhInstallStatus r = ghInst;
    wxGive();
    return r;
}


void wxUpdateNotes(char* out, size_t len)
{
    wxTake();
    strlcpy(out, updateNotes, len);
    wxGive();
}

void wxUpdateStatus(char* out, size_t len)
{
    wxTake();
    strlcpy(out, updateStatus, len);
    wxGive();
}
