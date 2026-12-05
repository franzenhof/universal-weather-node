#include "ota_upload.h"
#include "psram_json.h"
#include "wx_upload.h"
#include "globals.h"
#include "time_sync.h"
#include "wifi_mqtt.h"
#include "generated_version.h"
#include "reset_history.h"
#include <esp_task_wdt.h>
#include "serial_log.h"
#include "sources.h"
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
#include "alarms.h"
#include "notify.h"
#include "custom_upload.h"
#include "ph_live.h"
#include "wx_formats.h"
#include "tls_gate.h"
#include "influx.h"
#include "influx_queue.h"
#include "net_json.h"
#include "ttn_ca.h"
#include "github_ca.h"
#include "gh_update.h"
#include "rf_trace.h"
#include <esp_mac.h>
#include <mbedtls/md5.h>
#include <mbedtls/sha256.h>
#include <string>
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
#include <PubSubClient.h>
#include <MD5Builder.h>
#include <esp_attr.h>
#include <stddef.h>
#include <functional>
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
constexpr float MS_TO_KMH   = 3.6f;
constexpr float MPH_TO_KMH  = 1.609344f;
constexpr float IN_TO_MM    = 25.4f;
constexpr float INHG_TO_HPA = 33.8639f;

constexpr uint32_t HTTP_CONNECT_TIMEOUT_MS = 5000;
constexpr uint16_t HTTP_TIMEOUT_MS         = 8000;
constexpr uint32_t TLS_HANDSHAKE_TIMEOUT_S = 8;
constexpr unsigned long CWOP_READ_TIMEOUT_MS = 5000;   // banner / login answer of APRS-IS

// One network's aggregation window — the equivalent of the bridge's
// WindowAggregator: average for wind speed/pressure/humidity/temperature/
// rain rate, max for gust, circular mean for wind direction (a plain
// average is wrong across 0°/360°: 350° and 10° would "average" to 180°).
// Fed once per measurement cycle, which is already an average over that
// cycle's sub-samples (see computeFinalValues() in main.cpp).
struct Agg {
    uint16_t windCount = 0, rainCount = 0, bmeCount = 0, humCount = 0, pressCount = 0;   // bmeCount: temperature
    float    windSum = 0, gustMax = 0, dirSin = 0, dirCos = 0;
    float    rainRateSum = 0;
    float    tempSum = 0, humSum = 0, pressSum = 0;
};

// Aggregated values in the units the networks are built around (metric).
// A field is only valid if its group's count was non-zero.
struct Reading {
    bool  hasWind = false, hasRain = false, hasBme = false, hasHum = false, hasPress = false;   // hasBme: temperature
    float windKmh = 0, gustKmh = 0;
    bool  hasDir = false;     // with hasWind: the direction is known (calm / no vane: left out, never 0 = north)
    int   dirDeg = 0;
    float rainRateMmH = 0, dailyRainMm = 0;
    float tempC = 0, humidity = 0, pressureHpa = 0;
    // filled in the upload task right before sending (outside wxMutex)
    float rain1hMm = 0;
    bool  hasUv = false, hasLux = false;
    float uvIndex = 0, lux = 0;
    bool  hasSolar = false;       // measured solar radiation (Davis solar sensor as the light source)
    float solarWm2 = 0;
    bool  hasSunshine = false;    // sunshine duration today (needs a light source)
    float sunshineHours = 0;
    bool  hasTendency = false;    // 3-h pressure tendency (QNH now minus 3 h ago)
    float pressDelta3hHpa = 0;
    float windMs() const { return windKmh / MS_TO_KMH; }
};

struct Target {
    WxTargetStatus st;
    Agg            agg;
    unsigned long  windowStartMs;   // 0 = window not started yet (static storage: zero-initialized)
};

enum TargetIdx { T_AWEKAS = 0, T_WU = 1, T_WCLOUD = 2, T_WNETPRO = 3, T_WINDY = 4, T_OSEM = 5, T_WOW = 6, T_CWOP = 7 };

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
};

// Guards targets[] (aggregators + status), rtcRain and the upload-related
// Config fields — see wxUploadLock() in the header. pushCycle runs on the
// main loop task, the upload loop on its own task, the status page on the
// web server task.
SemaphoreHandle_t wxMutex = xSemaphoreCreateMutex();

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

struct RainRtc {
    PeriodRain  periods;   // +0
    PendingRain pending;   // +32
    DailyRain   daily;     // +48 (8-aligned)
    ExtraRain   extra;     // +96
};
static_assert(offsetof(RainRtc, pending) == 32 && offsetof(RainRtc, daily) == 48 && offsetof(RainRtc, extra) == 96,
              "RTC layout of 2.0.0-rc.2 (keeps the totals over the update from it)");
RTC_NOINIT_ATTR RainRtc rtcRainState;
DailyRain&   rtcRain    = rtcRainState.daily;
PendingRain& rtcPending = rtcRainState.pending;
PeriodRain&  rtcPeriods = rtcRainState.periods;
ExtraRain&   rtcExtra   = rtcRainState.extra;

// NVS copy: one blob (rain_stats.h, version 2: daily + periods + pending).
// Same key as the version 1 blob (periods only) of older firmware: that one
// is read and migrated, and overwritten in place by the next write.
constexpr const char* RAIN_NVS_NAMESPACE = "rainstat";
constexpr const char* RAIN_NVS_KEY       = "periods";

// Guards rainSave and the NVS writes of the rain record (main loop task's
// pushCycle and rainStatsFlush() from any task). Lock order: rainNvsMutex,
// then wxMutex.
SemaphoreHandle_t rainNvsMutex = xSemaphoreCreateMutex();
RainSaveState rainSave;
bool          rainReady = false;   // wxUploadSetup() has validated/restored the record

// FNV-1a over everything but the trailing check word.
uint32_t fnv1a(const void* data, size_t len)
{
    const uint8_t* p = (const uint8_t*)data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

uint32_t dailyRainCheck(const DailyRain& r)     { return fnv1a(&r, offsetof(DailyRain, check)); }
uint32_t pendingRainCheck(const PendingRain& r) { return fnv1a(&r, offsetof(PendingRain, check)); }
uint32_t periodRainCheck(const PeriodRain& r)   { return fnv1a(&r, offsetof(PeriodRain, check)); }
uint32_t extraRainCheck(const ExtraRain& r)     { return fnv1a(&r, offsetof(ExtraRain, check)); }

void sealDailyRain()   { rtcRain.check = dailyRainCheck(rtcRain); }
void sealPendingRain() { rtcPending.check = pendingRainCheck(rtcPending); }
void sealPeriodRain()  { rtcPeriods.check = periodRainCheck(rtcPeriods); }
void sealExtraRain()   { rtcExtra.check = extraRainCheck(rtcExtra); }

bool dailyRainOk()   { return rtcRain.magic == DAILY_RAIN_MAGIC && rtcRain.check == dailyRainCheck(rtcRain); }
bool pendingRainOk() { return rtcPending.magic == PENDING_RAIN_MAGIC && rtcPending.check == pendingRainCheck(rtcPending); }
bool periodRainOk()  { return rtcPeriods.magic == PERIOD_RAIN_MAGIC && rtcPeriods.check == periodRainCheck(rtcPeriods); }
bool extraRainOk()   { return rtcExtra.magic == EXTRA_RAIN_MAGIC && rtcExtra.check == extraRainCheck(rtcExtra); }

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
}

int64_t uptimeSec() { return esp_timer_get_time() / 1000000LL; }

bool loadRainNvs(RainRecord& out, int& version)
{
    Preferences prefs;
    if (!prefs.begin(RAIN_NVS_NAMESPACE, true, "cfgdata")) return false;   // never written
    uint8_t buf[RAIN_BLOB_SIZE];
    const size_t len = prefs.getBytesLength(RAIN_NVS_KEY);
    version = len > 0 && len <= sizeof(buf) && prefs.getBytes(RAIN_NVS_KEY, buf, len) == len
            ? rainBlobDecode(buf, len, out) : 0;
    prefs.end();
    return version != 0;
}

bool writeRainNvs(const RainRecord& r)
{
    StorageWrite w(RAIN_NVS_NAMESPACE);   // storage_write.h: refused once a reset sealed the storage
    if (!w.ok()) return false;
    uint8_t buf[RAIN_BLOB_SIZE];
    rainBlobEncode(r, buf);
    return w.prefs().putBytes(RAIN_NVS_KEY, buf, sizeof(buf)) == sizeof(buf);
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
    switch (idx) {
        case T_AWEKAS:  enabled = gCfg.awekasUser[0];  intervalSec = gCfg.awekasIntervalSec;  break;
        case T_WU:      enabled = gCfg.wuStationId[0]; intervalSec = gCfg.wuIntervalSec;      break;
        case T_WCLOUD:  enabled = gCfg.wcloudId[0];    intervalSec = gCfg.wcloudIntervalSec;  break;
        case T_WNETPRO: enabled = gCfg.wnetproId[0];   intervalSec = gCfg.wnetproIntervalSec; break;
        case T_WINDY:   enabled = gCfg.windyId[0];     intervalSec = gCfg.windyIntervalSec;   break;
        case T_WOW:     enabled = gCfg.wowSiteId[0] && gCfg.wowPin[0]; intervalSec = gCfg.wowIntervalSec; break;
        case T_CWOP:    enabled = gCfg.cwopCall[0] && gCfg.latitude[0] && gCfg.longitude[0]; intervalSec = gCfg.cwopIntervalSec; break;
        default:        enabled = gCfg.osemBoxId[0] && gCfg.osemSensors[0]; intervalSec = gCfg.osemIntervalSec; break;
    }
    if (!gCfg.wifiEn) enabled = false;
}

bool aggEmpty(const Agg& a) { return !(a.windCount || a.rainCount || a.bmeCount || a.pressCount); }

Reading readingFrom(const Agg& a, float dailyRainMm, bool rainEn)
{
    Reading r;
    if (a.windCount && wind10.valid) {
        r.hasWind = true;
        r.windKmh = wind10.meanMs * MS_TO_KMH;
        r.gustKmh = wind10.gustMs * MS_TO_KMH;
        r.hasDir  = wind10.dirValid;
        r.dirDeg  = wind10.dirValid ? wind10.dirDeg : 0;
    } else if (a.windCount) {
        r.hasWind = true;
        r.windKmh = a.windSum / a.windCount * MS_TO_KMH;
        r.gustKmh = a.gustMax * MS_TO_KMH;
        int deg   = (int)roundf(atan2f(a.dirSin / a.windCount, a.dirCos / a.windCount) * RAD_TO_DEG);
        r.hasDir  = a.dirSin != 0.0f || a.dirCos != 0.0f;   // no direction vectors summed: unknown
        r.dirDeg  = (deg % 360 + 360) % 360;
    }
    if (rainEn) {
        r.hasRain     = true;
        r.dailyRainMm = dailyRainMm;
        r.rainRateMmH = a.rainCount ? a.rainRateSum / a.rainCount : 0.0f;
    }
    if (a.bmeCount)   { r.hasBme = true;   r.tempC = a.tempSum / a.bmeCount; }
    if (a.humCount)   { r.hasHum = true;   r.humidity = a.humSum / a.humCount; }
    if (a.pressCount) { r.hasPress = true; r.pressureHpa = a.pressSum / a.pressCount; }
    return r;
}

String urlEncode(const char* s)
{
    static const char hex[] = "0123456789ABCDEF";
    String out;
    out.reserve(strlen(s) * 3);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

String num(float v, int decimals) { return String(v, decimals); }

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
struct Creds {
    char id[33];
    char key[81];
    char lat[12];
    char lon[12];
    char map[321];   // openSenseMap sensor IDs
    unsigned    intervalSec;     // the network's configured interval (AWEKAS: its reply's minimum interval note)
};

// --- Per-network request builders. Field sets and formats mirror the
// bridge's targets/*.py one-to-one (see there for protocol references). ---

// AWEKAS: one semicolon-separated "val" parameter in a fixed field order;
// unused positions stay empty. Local date/time, metric units, password as
// MD5 hex. The "more values" the settings assign to sensors follow as further
// parameters, and output=json asks for the JSON reply (awekasReply()).
String awekasUrl(const Reading& r, const Creds& c)
{
    MD5Builder md5;
    md5.begin();
    md5.add(c.key);
    md5.calculate();
    String pass = md5.toString(), date = formatTime("%d.%m.%Y", false), time = formatTime("%H:%M", false);

    AwekasData d;
    d.user = c.id;  d.md5Pass = pass.c_str();  d.date = date.c_str();  d.time = time.c_str();
    d.hasTemp = r.hasBme;      d.tempC = r.tempC;
    d.hasHum = r.hasHum;       d.humidity = r.humidity;
    d.hasPress = r.hasPress;   d.pressureHpa = r.pressureHpa;
    d.hasRain = r.hasRain;     d.dailyRainMm = r.dailyRainMm;  d.rainRateMmH = r.rainRateMmH;
    d.hasWind = r.hasWind;     d.windKmh = r.windKmh;  d.gustKmh = r.gustKmh;  d.dirDeg = r.dirDeg;  d.hasDir = r.hasDir;
    d.hasTendency = r.hasTendency;  d.tendency = awekasTendency(r.pressDelta3hHpa);
    d.hasSolar = r.hasSolar;   d.solarWm2 = r.solarWm2;
    d.hasUv = r.hasUv;         d.uvIndex = r.uvIndex;
    // brightness only from a lux sensor; a Davis "lux" is converted from W/m2 - that one goes to solar instead
    d.hasLux = r.hasLux && !r.hasSolar;  d.lux = r.lux;
    d.hasSunshine = r.hasSunshine;  d.sunshineHours = r.sunshineHours;
    char flag[16];
    awekasSoftwareFlag(FIRMWARE_VERSION, flag, sizeof(flag));
    d.software = flag;
    d.lon = c.lon;  d.lat = c.lat;
    // the sensors assigned in the settings (read right here, in the upload task, outside wxMutex)
    AwekasExtra x;
    extraCollect(x);
    d.hasSnow = x.hasSnow;  d.snowCm = x.snowCm;
    d.hasSoil = x.hasSoil[0];  d.soilTempC = x.soilTempC[0];   // field 21 = soiltemp1
    char v[320], q[384];   // the extra query's worst case: test/firmware_awekas.cpp
    awekasVal(d, v, sizeof(v));
    awekasExtraQuery(x, q, sizeof(q));
    return "http://data.awekas.at/eingabe_pruefung.php?val=" + urlEncode(v) + q;
}

// Weather Underground's PWS Upload Protocol — also spoken by
// Wetternetzwerk.pro ("CustomServer" option), just with another host.
// Imperial units, UTC timestamp. Expected reply: "success".
String wuStyleUrl(const char* base, const Reading& r, const Creds& c)
{
    String u = base;
    u += "?action=updateraw&ID=";  u += urlEncode(c.id);
    u += "&PASSWORD=";             u += urlEncode(c.key);
    u += "&dateutc=";              u += urlEncode(formatTime("%Y-%m-%d %H:%M:%S", true).c_str());
    if (r.hasRain) { u += "&dailyrainin=";  u += num(r.dailyRainMm / IN_TO_MM, 2); }
    if (r.hasRain) { u += "&rainin=";       u += num(r.rain1hMm / IN_TO_MM, 2); }
    if (r.hasBme)   { u += "&tempf=";    u += num(r.tempC * 1.8f + 32.0f, 1); }
    if (r.hasHum)   { u += "&humidity="; u += num(r.humidity, 0); }
    if (r.hasBme && r.hasHum) { u += "&dewptf="; u += num(dewPointC(r.tempC, r.humidity) * 1.8f + 32.0f, 1); }
    if (r.hasUv)    { u += "&UV=";       u += num(r.uvIndex, 1); }
    if (r.hasPress) { u += "&baromin=";  u += num(r.pressureHpa / INHG_TO_HPA, 2); }
    if (r.hasWind) {
        u += "&windspeedmph="; u += num(r.windKmh / MPH_TO_KMH, 1);
        u += "&windgustmph=";  u += num(r.gustKmh / MPH_TO_KMH, 1);
        if (r.hasDir) { u += "&winddir="; u += String(r.dirDeg); }
    }
    ExtraValues x;      // the sensors assigned in the settings (upload task, outside wxMutex)
    extraCollect(x);
    char q[384];   // the worst case: test/firmware_wxformats.cpp
    wuExtraQuery(x, q, sizeof(q));
    u += q;
    return u;
}

// Weathercloud: values x10 as integers, wind in m/s, local timestamp.
// Expected reply: "200".
String wcloudUrl(const Reading& r, const Creds& c)
{
    auto x10 = [](float v) { return String((long)lroundf(v * 10.0f)); };
    String u = "http://api.weathercloud.net/v01/set?wid=";
    u += urlEncode(c.id);
    u += "&key=";  u += urlEncode(c.key);
    u += "&time="; u += urlEncode(formatTime("%Y%m%d %H%M%S", false).c_str());
    if (r.hasRain) {
        u += "&rain=";     u += x10(r.dailyRainMm);
        u += "&rainrate="; u += x10(r.rainRateMmH);
    }
    if (r.hasBme)   { u += "&temp="; u += x10(r.tempC); }
    if (r.hasHum)   { u += "&hum=";  u += num(r.humidity, 0); }
    if (r.hasBme && r.hasHum) {
        u += "&dew=";  u += x10(dewPointC(r.tempC, r.humidity));
        u += "&heat="; u += x10(heatIndexC(r.tempC, r.humidity));
    }
    if (r.hasBme && r.hasWind) { u += "&chill="; u += x10(windChillC(r.tempC, r.windMs())); }
    if (r.hasUv)    { u += "&uvi=";  u += x10(r.uvIndex); }
    if (r.hasPress) { u += "&bar=";  u += x10(r.pressureHpa); }
    if (r.hasWind) {
        u += "&wspd=";   u += x10(r.windKmh / MS_TO_KMH);
        u += "&wspdhi="; u += x10(r.gustKmh / MS_TO_KMH);
        if (r.hasDir) { u += "&wdir="; u += String(r.dirDeg); }
    }
    ExtraValues x;
    extraCollect(x);
    char q[128];
    wcloudExtraQuery(x, q, sizeof(q));
    u += q;
    return u;
}

// Windy (stations.windy.com, PWS API v2): station ID + station password,
// metric (°C, m/s, Pa), precip = rain of the last 60 min. Expected: HTTP 200.
String windyUrl(const Reading& r, const Creds& c)
{
    String u = "https://stations.windy.com/api/v2/observation/update?id=";
    u += urlEncode(c.id);
    u += "&PASSWORD="; u += urlEncode(c.key);
    u += "&time=now";
    if (r.hasBme)   { u += "&temp=";     u += num(r.tempC, 1); }
    if (r.hasHum)   { u += "&humidity="; u += num(r.humidity, 0); }
    if (r.hasBme && r.hasHum) { u += "&dewpoint="; u += num(dewPointC(r.tempC, r.humidity), 1); }
    if (r.hasPress) { u += "&pressure="; u += String((long)lroundf(r.pressureHpa * 100.0f)); }
    if (r.hasWind) {
        u += "&wind=";    u += num(r.windMs(), 1);
        u += "&gust=";    u += num(r.gustKmh / MS_TO_KMH, 1);
        if (r.hasDir) { u += "&winddir="; u += String(r.dirDeg); }
    }
    if (r.hasRain)  { u += "&precip=";   u += num(r.rain1hMm, 1); }
    if (r.hasUv)    { u += "&uv=";       u += num(r.uvIndex, 1); }
    u += "&softwaretype=universal-weather-node-" FIRMWARE_VERSION;
    return u;
}

// openSenseMap: one JSON object {sensorId: value} per box. The sensor IDs
// come from the "key=sensorId" list (Creds::map); keys: temp (°C), hum (%),
// press (hPa, QNH), wind/gust (m/s), dir (°), rain (mm, last hour),
// rainday (mm today), dew (°C), uv (index), lux (lx).
String osemBody(const Reading& r, const Creds& c)
{
    JsonDocument doc(psramJsonAllocator());
    String list = c.map;
    int pos = 0;
    while (pos < (int)list.length()) {
        int comma = list.indexOf(',', pos);
        if (comma < 0) comma = list.length();
        String item = list.substring(pos, comma);
        pos = comma + 1;
        int eq = item.indexOf('=');
        if (eq <= 0) continue;
        String k = item.substring(0, eq), id = item.substring(eq + 1);
        k.trim(); id.trim(); k.toLowerCase();
        if (id.isEmpty()) continue;
        String v;
        if      (k == "temp"    && r.hasBme)   v = num(r.tempC, 1);
        else if (k == "hum"     && r.hasHum)   v = num(r.humidity, 0);
        else if (k == "press"   && r.hasPress) v = num(r.pressureHpa, 1);
        else if (k == "wind"    && r.hasWind)  v = num(r.windMs(), 1);
        else if (k == "gust"    && r.hasWind)  v = num(r.gustKmh / MS_TO_KMH, 1);
        else if (k == "dir"     && r.hasWind && r.hasDir) v = String(r.dirDeg);
        else if (k == "rain"    && r.hasRain)  v = num(r.rain1hMm, 1);
        else if (k == "rainday" && r.hasRain)  v = num(r.dailyRainMm, 1);
        else if (k == "dew"     && r.hasBme && r.hasHum) v = num(dewPointC(r.tempC, r.humidity), 1);
        else if (k == "uv"      && r.hasUv)    v = num(r.uvIndex, 1);
        else if (k == "lux"     && r.hasLux)   v = String((long)lroundf(r.lux));
        if (v.length()) doc[id] = v;
    }
    String body;
    serializeJson(doc, body);
    return body;
}

// The start of a reply body, for a status text or an "OK" check: at most
// maxBytes, never the whole body - getString() reserves a server-chosen
// Content-Length up front and reads a chunked / unbounded body to the end,
// which a large error page or a hostile endpoint would turn into memory
// pressure and a long block of the upload task. The rest is discarded by
// http.end() (no connection reuse). A chunked reply's first chunk-size line is
// dropped (the start of its data is what matters here).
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

// The WiFi clients are declared before the HTTPClient using them: locals are
// destroyed in reverse order, so ~HTTPClient (which may still touch its
// client, e.g. after a failed begin()) runs while the client still exists.
int httpPostJson(const String& url, const String& auth, const String& json, String& body)
{
    WiFiClientSecure tls;
    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    tls.setInsecure();
    tls.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
    if (!http.begin(tls, url)) return HTTPC_ERROR_CONNECTION_REFUSED;
    http.addHeader("Content-Type", "application/json");
    if (auth.length()) http.addHeader("Authorization", auth);
    tlsBegin(); tlsLogHeap("POST", "before");
    int code = http.POST(json);
    if (code > 0) body = readReplyStart(http);
    http.end();
    tlsLogHeap("POST", "after"); tlsEnd();
    return code;
}

// POST a text/plain body (InfluxDB line protocol); plain HTTP or unverified TLS
// by the URL scheme. The auth string, if any, is sent as the Authorization
// header verbatim (InfluxDB v2: "Token <token>"; empty for VictoriaMetrics).
int httpPostText(const String& url, const String& auth, const char* body, size_t len, String& reply)
{
    WiFiClient       plain;   // before `http`, see httpPostJson()
    WiFiClientSecure tls;
    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    const bool https = url.startsWith("https://");
    if (https) { tls.setInsecure(); tls.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S); }
    if (!(https ? http.begin(tls, url) : http.begin(plain, url))) return HTTPC_ERROR_CONNECTION_REFUSED;
    http.addHeader("Content-Type", "text/plain; charset=utf-8");
    if (auth.length()) http.addHeader("Authorization", auth);
    if (https) { tlsBegin(); tlsLogHeap("influx", "before"); }
    int code = http.POST((uint8_t*)body, len);
    if (code > 0) reply = readReplyStart(http);
    http.end();
    if (https) { tlsLogHeap("influx", "after"); tlsEnd(); }
    return code;
}

// Plain or TLS GET depending on the scheme. TLS is unverified (setInsecure)
// — same tradeoff as MQTT_TLS_INSECURE: encrypted, not authenticated; no CA
// bundle to keep up to date on the device for a handful of upload hosts.
// `onBody` (optional) reads a 200 reply straight from the stream instead of
// into `body` - for replies too large to hold as a String; any other reply
// is not read at all then. Without onBody, `body` = the start of the reply.
// `opt` (optional): an Authorization: Bearer / Accept header, a CA certificate
// (TLS verified against it, needs the clock) and, if the request failed, the
// TLS stack's error code (0 = none) - the TTN network sensors.
struct HttpGetOpt {
    const char* bearer = nullptr;
    const char* accept = nullptr;
    const char* caCert = nullptr;
    int*        tlsError = nullptr;
    bool        wholeBody = false;   // HTTP/1.1 (TTN refuses 1.0, 426), the whole reply (chunked is decoded) into `body`
};
int httpGet(const String& url, String& body, std::function<void(WiFiClient&)> onBody = nullptr, const HttpGetOpt* opt = nullptr)
{
    WiFiClient       plain;   // before `http`, see httpPostJson()
    WiFiClientSecure tls;
    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    if (onBody && !(opt && opt->wholeBody)) http.useHTTP10(true);   // no chunked encoding: getStream() is the raw body

    bool begun;
    if (url.startsWith("https://")) {
        if (opt && opt->caCert) tls.setCACert(opt->caCert);
        else tls.setInsecure();
        tls.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
        begun = http.begin(tls, url);
    } else {
        begun = http.begin(plain, url);
    }
    if (!begun) return HTTPC_ERROR_CONNECTION_REFUSED;
    if (opt && opt->bearer) http.addHeader("Authorization", String("Bearer ") + opt->bearer);
    if (opt && opt->accept) http.addHeader("Accept", opt->accept);

    const bool isTls = url.startsWith("https://");
    if (isTls) { tlsBegin(); tlsLogHeap("GET", "before"); }
    int code = http.GET();
    if (code < 0 && opt && opt->tlsError) { char msg[64]; *opt->tlsError = isTls ? tls.lastError(msg, sizeof(msg)) : 0; }
    if (onBody) { if (code == HTTP_CODE_OK) onBody(http.getStream()); }
    else if (opt && opt->wholeBody && code == HTTP_CODE_OK) body = http.getString();   // chunked: HTTPClient joins the chunks
    else if (code > 0) body = readReplyStart(http);
    http.end();
    if (isTls) { tlsLogHeap("GET", "after"); tlsEnd(); }
    return code;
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

WxObs obsFrom(const Reading& r)
{
    WxObs o;
    o.hasTemp = r.hasBme; o.tempC = r.tempC;
    o.hasHum = r.hasHum;  o.humidity = r.humidity;
    o.hasPress = r.hasPress; o.qnhHpa = r.pressureHpa;
    o.hasWind = r.hasWind; o.windMs = r.windMs(); o.gustMs = r.gustKmh / MS_TO_KMH; o.dirDeg = r.dirDeg; o.hasDir = r.hasDir;
    o.hasRain = r.hasRain; o.rain1hMm = r.rain1hMm; o.rainDayMm = r.dailyRainMm; o.rain24hMm = historyRainSum(24 * 3600);
    return o;
}

// CWOP: one APRS packet over a short APRS-IS TCP session (login, packet, close).
int cwopSend(const Reading& r, const Creds& c, String& reply)
{
    int64_t e;
    if (!epochNow(e)) { reply = "no time"; return -1; }
    time_t t = (time_t)e;
    struct tm u;
    gmtime_r(&t, &u);
    char login[96], pkt[200];
    cwopLogin(c.id, gCfg.cwopPasscode, "UWN", FIRMWARE_VERSION, login, sizeof(login));
    if (!cwopPacket(obsFrom(r), c.id, atof(c.lat), atof(c.lon), u.tm_mday, u.tm_hour, u.tm_min, "UWN", pkt, sizeof(pkt))) {
        reply = "packet too long";
        return -1;
    }
    WiFiClient tcp;
    // Stream::setTimeout() takes milliseconds on Arduino-ESP32 3.x (NetworkClient
    // has no setTimeout(seconds) of its own any more, unlike 2.x's WiFiClient).
    tcp.setTimeout(CWOP_READ_TIMEOUT_MS);
    if (!tcp.connect("cwop.aprs.net", 14580, HTTP_CONNECT_TIMEOUT_MS)) { reply = "connect failed"; return -1; }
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
    tcp.stop();
    ack.trim();
    reply = ack.length() ? ack : banner;
    return ack.indexOf("logresp") >= 0 ? 200 : -1;
}

void sendOne(int idx, const Reading& r, const Creds& c)
{
    String url, expect;
    switch (idx) {
        case T_AWEKAS: url = awekasUrl(r, c); expect = ""; break;   // judged by awekasReply()
        case T_WU:
            url = wuStyleUrl("https://weatherstation.wunderground.com/weatherstation/updateweatherstation.php", r, c);
            expect = "success";
            break;
        case T_WCLOUD: url = wcloudUrl(r, c); expect = "200"; break;
        case T_WINDY:  url = windyUrl(r, c);  expect = ""; break;
        case T_OSEM:   break;
        case T_CWOP:   break;
        case T_WOW: {
            static char u[512];
            wowUrl(obsFrom(r), c.id, c.key, formatTime("%Y-%m-%d %H:%M:%S", true).c_str(),
                   "universal-weather-node-" FIRMWARE_VERSION, u, sizeof(u));
            url = u;
            expect = "";
            break;
        }
        default:
            url = wuStyleUrl("http://api.wetternetzwerk.pro/weatherstation/updateweatherstation.php", r, c);
            expect = "success";
            break;
    }

    String body;
    int code;
    bool ok;
    if (idx == T_CWOP) {
        code = cwopSend(r, c, body);
        ok = code == 200;
    } else if (idx == T_OSEM) {
        String json = osemBody(r, c);
        code = httpPostJson(String("https://api.opensensemap.org/boxes/") + urlEncode(c.id) + "/data", c.key, json, body);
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
        }
    }

    String reply = code > 0 ? body : HTTPClient::errorToString(code);
    if (reply.isEmpty()) reply = "(empty reply)";

    // Never log the URL itself — it carries the station key/password.
    dbgSerial.printf("WX %s: HTTP %d, '%s' -> %s\n",
                     targets[idx].st.name, code, reply.c_str(), ok ? "OK" : "FAILED");

    xSemaphoreTake(wxMutex, portMAX_DELAY);
    WxTargetStatus& st = targets[idx].st;
    st.lastAttemptMs = millis();
    st.lastHttpCode  = code;
    setReply(st, reply.c_str());
    if (ok) { st.okCount++; st.lastOkMs = st.lastAttemptMs; }
    else    { st.failCount++; }
    xSemaphoreGive(wxMutex);
    outReport(OUT_WX_FIRST + idx, ok, code, reply.c_str());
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
char          updateStatus[64] = "not checked yet";
char          updateNotes[GH_NOTES_LEN] = "";   // release notes link of updateLatest, "" = none (wxMutex)
char          updateRepo[GH_REPO_LEN]   = "";   // "<owner>/<repo>" when updateLatest came from a GitHub releases URL (wxMutex)
unsigned long updateNextMs     = 0;         // 0 = schedule after WiFi is up

void updateCheckPoll()
{
    if (!gCfg.updateCheckEn || !gCfg.updateUrl[0] || !timeIsValid()) return;
    unsigned long now = millis();
    if (updateNextMs == 0) { updateNextMs = now + 120000UL; return; }   // 2 min after start
    if ((long)(now - updateNextMs) < 0) return;
    if (!strncmp(gCfg.updateUrl, "https://", 8) && tlsMayStart("update check") != TLS_GO) {   // tls_gate.h
        updateNextMs = now + 30000UL;
        return;
    }

    char url[sizeof(gCfg.updateUrl)];
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    strlcpy(url, gCfg.updateUrl, sizeof(url));
    xSemaphoreGive(wxMutex);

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
    JsonDocument doc(psramJsonAllocator());
    DeserializationError jsonErr = DeserializationError::EmptyInput;
    String body;
    size_t got = 0;   // bytes the parser read (diagnosis of a cut-off reply)
    unsigned long t0 = 0, tEnd = 0;
    int code = httpGet(u, body, [&](WiFiClient& s) {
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
    if (code == HTTP_CODE_OK) {
        // the releases list is an array; an object (e.g. an error document) is no answer
        if (jsonErr == DeserializationError::Ok && doc.is<JsonArray>()) {
            for (JsonObject o : doc.as<JsonArray>()) {
                const char* n = o["tag_name"].is<const char*>() ? o["tag_name"].as<const char*>() : o["name"].as<const char*>();
                // the name is shown on the status page and sent via MQTT: only
                // plain version characters are accepted (wxValidVersionTag)
                if (!n || strlen(n) >= sizeof(best) || !wxValidVersionTag(n)) continue;
                if (compareVersions(n, FIRMWARE_VERSION) > 0 && (!best[0] || compareVersions(n, best) > 0)) {
                    strlcpy(best, n, sizeof(best));
                    const char* h = o["html_url"] | "";
                    strlcpy(notes, ghNotesUrlOk(h) ? h : "", sizeof(notes));
                }
            }
            snprintf(status, sizeof(status), best[0] ? "newer firmware: %s" : "up to date", best);
        } else {   // the parser's reason (IncompleteInput = the stream ended early / timed out), for the status page
            snprintf(status, sizeof(status), "unexpected reply (%s, %u B, %lu ms)",
                     jsonErr == DeserializationError::Ok ? "no list" : jsonErr.c_str(), (unsigned)got, tEnd - t0);
        }
        updateNextMs = now + 24UL * 3600000UL;
    } else {
        snprintf(status, sizeof(status), "check failed (HTTP %d)", code);
        updateNextMs = now + 3600000UL;
    }
    dbgSerial.printf("Update check: %s\n", status);
    char repo[GH_REPO_LEN] = "";
    if (best[0] && !ghRepoFromUpdateUrl(url, repo, sizeof(repo))) repo[0] = '\0';
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    strlcpy(updateLatest, best, sizeof(updateLatest));
    strlcpy(updateStatus, status, sizeof(updateStatus));
    strlcpy(updateNotes, notes, sizeof(updateNotes));
    strlcpy(updateRepo, repo, sizeof(updateRepo));
    xSemaphoreGive(wxMutex);
}

// ---- "Install now" from a GitHub release (gh_update.h) ----
// Requested by the web handler, run here in the upload task (the web task
// stays free to answer the progress polls). State guarded by wxMutex.
GhInstallStatus ghInst = { GH_INST_IDLE, 0, 0, "" };
char            ghInstTag[24] = "";
bool            ghInstPending = false;

void ghInstSet(GhInstallState st, const char* msg)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    ghInst.state = st;
    strlcpy(ghInst.msg, msg, sizeof(ghInst.msg));
    xSemaphoreGive(wxMutex);
    dbgSerial.printf("GitHub install: %s\n", msg);
}

// The release record over verified TLS: size and SHA-256 of the firmware file.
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
    String body;
    HttpGetOpt opt;
    opt.caCert = GITHUB_ROOT_CA_PEM;
    opt.accept = "application/vnd.github+json";
    int tlsErr = 0;
    opt.tlsError = &tlsErr;
    const int code = httpGet(url, body, [&](WiFiClient& s) {
        s.setTimeout(HTTP_TIMEOUT_MS);
        jsonErr = deserializeJson(doc, s, DeserializationOption::Filter(filter));
    }, &opt);
    char msg[96];
    if (code != HTTP_CODE_OK) {
        if (code < 0 && tlsErr) snprintf(msg, sizeof(msg), "release record: TLS error %d (certificate not trusted?)", tlsErr);
        else snprintf(msg, sizeof(msg), "release record: HTTP %d", code);
        ghInstSet(GH_INST_FAILED, msg);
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
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const bool go = ghInstPending;
    strlcpy(tag, ghInstTag, sizeof(tag));
    strlcpy(repo, updateRepo, sizeof(repo));
    xSemaphoreGive(wxMutex);
    if (!go) return;
    if (tlsMayStart("firmware install") != TLS_GO) return;   // retried next second
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    ghInstPending = false;
    xSemaphoreGive(wxMutex);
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
    if (!http.begin(tls, url)) { ghInstSet(GH_INST_FAILED, "download: no connection"); return; }
    tlsBegin();
    const int code = http.GET();
    char msg[96];
    if (code != HTTP_CODE_OK || http.getSize() != (int)size) {
        if (code == HTTP_CODE_OK) snprintf(msg, sizeof(msg), "download: size %d, expected %u", http.getSize(), (unsigned)size);
        else snprintf(msg, sizeof(msg), "download: HTTP %d", code);
        http.end(); tlsEnd();
        ghInstSet(GH_INST_FAILED, msg);
        return;
    }
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    ghInst.total = size; ghInst.done = 0;
    xSemaphoreGive(wxMutex);

    constexpr size_t BUF = 4096;
    std::unique_ptr<uint8_t, void (*)(void*)> buf((uint8_t*)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
    if (!buf) { http.end(); tlsEnd(); ghInstSet(GH_INST_FAILED, "out of memory"); return; }
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    if (rfTraceRunning()) rfTraceStop("firmware install");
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
        xSemaphoreTake(wxMutex, portMAX_DELAY);
        ghInst.done = done;
        xSemaphoreGive(wxMutex);
    }
    http.end();
    tlsEnd();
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
    if (fail) { ghInstSet(GH_INST_FAILED, fail); return; }
    ghInstSet(GH_INST_DONE, "installed - restarting");
    vTaskDelay(3000 / portTICK_PERIOD_MS);   // the page's next poll sees DONE
    systemRestart("firmware update (GitHub)");
}


// One notification / custom-upload request (notify.h), plain or TLS. The
// URL may carry a token: never logged.
int notifyHttp(const NotifyReq& req, char* reply, size_t len)
{
    WiFiClient       plain;   // before `http`, see httpPostJson()
    WiFiClientSecure tls;
    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    bool begun;
    if (!strncmp(req.url, "https://", 8)) {
        tls.setInsecure();
        tls.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
        begun = http.begin(tls, req.url);
    } else {
        begun = http.begin(plain, req.url);
    }
    if (!begun) { strlcpy(reply, "invalid URL", len); return HTTPC_ERROR_CONNECTION_REFUSED; }
    if (req.contentType[0]) http.addHeader("Content-Type", req.contentType);
    if (req.auth[0]) http.addHeader("Authorization", req.auth);
    const bool isTls = !strncmp(req.url, "https://", 8);
    if (isTls) { tlsBegin(); tlsLogHeap("request", "before"); }
    const int code = req.post ? http.POST((uint8_t*)req.body, strlen(req.body)) : http.GET();
    String b = code > 0 ? readReplyStart(http, len + 16) : HTTPClient::errorToString(code);
    http.end();
    if (isTls) { tlsLogHeap("request", "after"); tlsEnd(); }
    b.trim();
    size_t n = 0;
    for (size_t i = 0; i < b.length() && n + 1 < len; i++) reply[n++] = (b[i] >= 0x20 && b[i] < 0x7F) ? b[i] : ' ';
    reply[n] = '\0';
    return code;
}

// TTN network sensor (NET_FMT_TTN): one request for the newest stored uplink
// newer than `after`, parsed as it streams in. TLS verified against the ISRG
// root (the request carries the API key), so the clock must be valid.
struct TtnFetch {
    int         http = 0;
    int         tlsError = 0;
    uint8_t     err = NET_ERR_NONE;   // NET_ERR_NONE (also for `empty`), _HTTP, _TLS, _JSON, _NO_VALUES
    bool        empty = false;        // HTTP 200, no uplink (newer than `after`) stored
    VsValues    v;
    NetTtnUplink up;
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
    opt.caCert = TTN_ROOT_CA_PEM;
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
    else                        f.err = netTtnExtract(doc["result"].as<JsonVariantConst>(), f.v, f.up);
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
        if (viaMqtt) dbgSerial.printf("Network sensor %d (TTN MQTT): %s\n", i + 1, netErrKey(f.err));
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
    netPost(i, f.v, &meta);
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

unsigned long netRestLastMs[NET_SLOTS] = {};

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
    unsigned long    nextAttemptMs = 0;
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
    f.err = err ? NET_ERR_JSON : netTtnExtract(doc.as<JsonVariantConst>(), f.v, f.up);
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
    L.nextAttemptMs = now + netTtnMqttBackoffMs(L.fails);
    dbgSerial.printf("Network sensor %d (TTN MQTT): down, %s (state %d), retry in %lu s\n", i + 1, netTtnMqttErrKey(err), state,
                     (L.nextAttemptMs - now) / 1000UL);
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
    if (!timeIsValid()) { ls.err = NLE_WAIT; L.nextAttemptMs = now + 5000UL; return; }   // the certificate check needs the date
    if (tlsMayStart("TTN MQTT") != TLS_GO) { ls.err = NLE_WAIT; L.nextAttemptMs = now + 10000UL; return; }   // tls_gate.h
    char user[NET_TTN_ID_LEN + 8];
    if (!netTtnMqttUser(L.cfg, user, sizeof(user)) || !netTtnMqttTopic(L.cfg, L.topic, sizeof(L.topic))) {
        ls.err = NLE_CONNECT;
        L.nextAttemptMs = now + 60000UL;
        return;
    }
    char clientId[32];
    snprintf(clientId, sizeof(clientId), "uwn-%08lx-%d", (unsigned long)(ESP.getEfuseMac() >> 16), i);
    L.tls.setCACert(TTN_ROOT_CA_PEM);   // verified: the API key is the password
    L.mqtt.setServer(netTtnHost(L.cfg.ttn.cluster), NET_TTN_MQTT_PORT);
    tlsBegin();
    tlsLogHeap("TTN MQTT", "before");
    int tlsErr = 0, state = 0;
    bool ok = L.tls.connect(netTtnHost(L.cfg.ttn.cluster), NET_TTN_MQTT_PORT);   // first, so a TLS error code is still there
    if (!ok) {
        char msg[64];
        tlsErr = L.tls.lastError(msg, sizeof(msg));
        state = -2;
    } else {
        ok = L.mqtt.connect(clientId, user, L.cfg.ttn.apiKey);   // finds the client connected: only the MQTT handshake
        state = L.mqtt.state();
        if (ok && !L.mqtt.subscribe(L.topic)) { ok = false; state = -3; L.mqtt.disconnect(); }
    }
    tlsLogHeap("TTN MQTT", "after");
    tlsEnd();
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
    netRestLastMs[i] = 0;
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
            netLock();
            *c = gCfg.net[i];
            netUnlock();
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
                    if ((long)(now - L->nextAttemptMs) >= 0) ttnLiveConnect(i, *L, now);
                }
                esp_task_wdt_reset();
            }
        }
        if (!want) ttnLiveFree(i);
    }
}

// Network sensors (net_sensor.h): a REST slot that is due, one request per
// call. The reply is parsed as it streams in, filtered to the mapped keys;
// the URL may carry a token - never logged.
void netRestService()
{
    ttnTestService();
    for (int i = 0; i < NET_SLOTS; i++) {
        if (gCfg.net[i].type != NET_REST) { netRestLastMs[i] = 0; continue; }
        // TTN with the live connection up: the storage is not polled, except once after the (re)connect
        if (gCfg.net[i].format == NET_FMT_TTN && gNetLive[i].up && !ttnCatchUp[i]) continue;
        const unsigned long now = millis();
        const unsigned long pollMs = (unsigned long)gCfg.net[i].pollSec * 1000UL;
        if (netRestLastMs[i] && now - netRestLastMs[i] < pollMs) continue;
        std::unique_ptr<NetSlotCfg> cBuf(new (std::nothrow) NetSlotCfg());   // ~0.5 KB while polling
        if (!cBuf) return;
        NetSlotCfg& c = *cBuf;
        netLock();
        c = gCfg.net[i];
        netUnlock();
        if (c.type != NET_REST) continue;
        NetSlotStatus& st = gNetStatus[i];
        if (c.format == NET_FMT_TTN) {
            if (!netTtnCfgValid(c)) continue;
            if (!timeIsValid()) {   // the certificate check needs the date
                netRestLastMs[i] = (now - pollMs + 5000UL) | 1;
                st.lastErr = NET_ERR_WAIT;
                continue;
            }
            if (tlsMayStart("network sensor") != TLS_GO) {
                netRestLastMs[i] = (now - pollMs + 10000UL) | 1;   // retry in 10 s (tls_gate.h)
                st.lastErr = NET_ERR_WAIT;
                continue;
            }
            netRestLastMs[i] = now | 1;
            const TtnFetch f = ttnFetch(c, ttnLastAt[i]);
            ttnApply(i, c, f);
            ttnCatchUp[i] = false;
            return;
        }
        if (!c.addr[0]) continue;
        if (!strncmp(c.addr, "https://", 8) && tlsMayStart("network sensor") != TLS_GO) {
            netRestLastMs[i] = (now - pollMs + 10000UL) | 1;   // retry in 10 s (tls_gate.h)
            st.lastErr = NET_ERR_WAIT;
            continue;
        }
        netRestLastMs[i] = now | 1;
        JsonDocument filter(psramJsonAllocator()), doc(psramJsonAllocator());
        netFilter(c, filter);
        DeserializationError err = DeserializationError::EmptyInput;
        String body;
        const int code = httpGet(String(c.addr), body, [&](Stream& s) {
            err = deserializeJson(doc, s, DeserializationOption::Filter(filter));
        });
        VsValues v;
        const uint8_t res = netRestResult(c, code, err, doc.as<JsonVariantConst>(), v);
        st.lastHttp = (int16_t)code;
        st.lastErr  = res;
        if (res == NET_ERR_NONE) { st.received++; st.lastOkMs = millis(); netPost(i, v); }
        else { st.failed++; dbgSerial.printf("Network sensor %d (REST): HTTP %d, %s\n", i + 1, code, netErrKey(res)); }
        return;
    }
}

// The Ecowitt protocol body (custom upload with CU_ECOWITT) from the values the
// placeholders give (10-min wind as for the weather networks), the rain periods,
// today's highest gust and the extra values. PASSKEY: MD5 of the station MAC
// in upper-case hex, like an Ecowitt gateway (stable, identifies the node).
bool customEcowittBody(PhLive& live, char* out, size_t len)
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
    if (!oBuf) return false;
    EcowittObs& o = *oBuf;
    auto get = [&live](const char* n, float& v) {
        PhValue pv;
        if (!phLiveLookup(n, pv, &live) || pv.kind == PK_TEXT || !isfinite(pv.v)) return false;
        v = pv.v;
        return true;
    };
    char date[24] = "";
    {
        int64_t e;
        if (epochNow(e)) { time_t t = (time_t)e; struct tm u; gmtime_r(&t, &u); strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &u); }
    }
    o.passkey = passkey;
    o.stationType = "UWN_" FIRMWARE_VERSION;
    o.model = "UWN";
    o.freq = gCfg.rfBand == 1 ? "915M" : "868M";
    o.dateUtc = date;
    o.runtimeSec = (long)uptimeSec();
    o.hasTemp = get("temp", o.tempC);
    o.hasHum  = get("hum", o.humidity);
    o.hasRel  = get("qnh", o.qnhHpa);
    o.hasAbs  = get("press", o.pressAbsHpa);
    o.hasWind = get("wind", o.windMs) && get("gust", o.gustMs);
    float dir;
    if (o.hasWind && get("dir", dir)) { o.hasDir = true; o.dirDeg = (int)lroundf(dir) % 360; }
    o.hasRain = get("rain_rate", o.rainRateMmH) && get("rain_1h", o.rain1hMm) && get("rain_event", o.rainEventMm) &&
                get("rain_day", o.rainDayMm);
    if (o.hasRain && live.d.daily.valid) {
        o.hasPeriods = true;
        o.rainWeekMm = live.d.daily.rainWeekMm; o.rainMonthMm = live.d.daily.rainMonthMm; o.rainYearMm = live.d.daily.rainYearMm;
    }
    o.hasUv    = get("uv", o.uv);
    o.hasSolar = get("solar", o.solarWm2);
    if (o.hasWind) {
        std::unique_ptr<Records> rec(new (std::nothrow) Records());
        if (rec && recordsToday(*rec) && rec->mx[RQ_GUST][RP_TODAY].t) { o.hasGustMax = true; o.gustMaxMs = rec->mx[RQ_GUST][RP_TODAY].v; }
    }
    extraCollect(o.x);
    return ecowittBody(o, out, len);
}

// Custom uploads (custom_upload.h): due ones, one per call.
unsigned long customLastMs[CUSTOM_UPLOADS] = {};
void customUploadService()
{
    if (!timeIsValid()) return;
    static PhLive live;
    for (int i = 0; i < CUSTOM_UPLOADS; i++) {
        customUploadLock();
        const bool on = customUploads()[i].url[0] != '\0';
        customUploadUnlock();
        if (!on) { customLastMs[i] = 0; continue; }
        std::unique_ptr<CustomUpload> uBuf(new (std::nothrow) CustomUpload());   // ~0.5 KB while sending
        if (!uBuf) return;
        CustomUpload& u = *uBuf;
        customUploadLock();
        u = customUploads()[i];
        customUploadUnlock();
        if (!u.url[0]) { customLastMs[i] = 0; continue; }
        const unsigned long now = millis();
        if (!customLastMs[i]) { customLastMs[i] = now; continue; }   // first send one interval after enabling / start
        if (now - customLastMs[i] < (unsigned long)u.intervalSec * 1000UL) continue;
        if (!strncmp(u.url, "https://", 8) && tlsMayStart("custom upload") != TLS_GO) {
            customLastMs[i] = now - (unsigned long)u.intervalSec * 1000UL + 10000UL;   // retry in 10 s (tls_gate.h)
            continue;
        }
        customLastMs[i] = now;
        xSemaphoreTake(wxMutex, portMAX_DELAY);
        const WindStats w = wind10;
        xSemaphoreGive(wxMutex);
        phLiveInit(live, &w);
        std::unique_ptr<NotifyReq> reqBuf(new (std::nothrow) NotifyReq());   // ~1 KB while sending
        if (!reqBuf) return;
        NotifyReq& req = *reqBuf;
        bool urlCut = false, bodyCut = false;
        phRender(u.url, req.url, sizeof(req.url), PE_URL, phLiveLookup, &live, &urlCut);
        if (u.post == CU_ECOWITT) {
            req.post = true;
            strcpy(req.contentType, "application/x-www-form-urlencoded");
            bodyCut = !customEcowittBody(live, req.body, sizeof(req.body));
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
        const bool ok = code >= 200 && code < 300;
        dbgSerial.printf("Custom upload %d: HTTP %d -> %s\n", i + 1, code, ok ? "OK" : "FAILED");
        outReport(OUT_CUSTOM_FIRST + i, ok, code, reply);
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
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    memcpy(s->url, gCfg.influxUrl, sizeof(s->url));
    memcpy(s->token, gCfg.influxToken, sizeof(s->token));
    memcpy(s->measurement, gCfg.influxMeasurement, sizeof(s->measurement));
    xSemaphoreGive(wxMutex);
    s->url[sizeof(s->url) - 1] = s->token[sizeof(s->token) - 1] = s->measurement[sizeof(s->measurement) - 1] = '\0';
    return s;
}

int influxPost(const InfluxSettings& cfg, const char* body, size_t len)
{
    String reply;
    const int code = httpPostText(cfg.url, influxAuthHeader(cfg.token).c_str(), body, len, reply);
    if (code >= 200 && code < 300) {
        outReport(OUT_INFLUX, true);
    } else {
        const String why = code > 0 ? reply : HTTPClient::errorToString(code);
        outReport(OUT_INFLUX, false, code, why.c_str());
        dbgSerial.printf("InfluxDB push failed: HTTP %d %s\n", code, why.c_str());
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
    const unsigned long now = millis();
    const unsigned long intervalMs = (unsigned long)gCfg.influxIntervalSec * 1000UL;
    if (lastMs == 0) { lastMs = now; return; }           // first pass: let values + clock settle
    if (now - lastMs < intervalMs) return;
    if (!timeIsValid()) return;                           // the timestamp travels in the packet
    int64_t epoch;
    if (!epochNow(epoch)) return;
    lastMs = now;
    const std::unique_ptr<InfluxSettings> cfg = copyInfluxSettings();
    if (!cfg) return;
    std::string body;
    const bool up = wifiIsConnected();
    buildInfluxLineProtocol(body, epoch, up ? (int)WiFi.RSSI() : 0, up, cfg->measurement);
    if (body.empty()) return;
    if (!influxQ.attached()) {                            // no ring: send now or never (old behaviour)
        if (!up || otaUploadActive()) return;
        const bool https = !strncmp(cfg->url, "https://", 8);
        if (https && tlsMayStart("InfluxDB") != TLS_GO) return;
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
    const bool https = !strncmp(cfg->url, "https://", 8);
    if (https && tlsMayStart("InfluxDB") != TLS_GO) return;   // not enough memory / a web page is busy
    std::string chunk;
    chunk.reserve(INFLUX_CHUNK_BYTES);                        // >= 4 KB: malloc takes it from the PSRAM
    const size_t n = influxQ.peek(chunk, INFLUX_CHUNK_BYTES);
    if (!n) return;
    const int code = influxPost(*cfg, chunk.data(), chunk.size());
    const size_t queued = influxQ.count();
    const InfluxEvent ev = influxQ.result(code, n, millis());
    if (ev.outageStarted)
        dbgSerial.printf("InfluxDB unreachable - buffering pushes (%u queued, retry in %u s)\n",
                         (unsigned)influxQ.count(), (unsigned)(influxRetryDelayMs(influxQ.failsInRow()) / 1000));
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
        if (!gCfg.wifiEn || !wifiIsConnected()) { netTtnMqttService(false); continue; }
        // Firmware upload in progress (ota_upload.h): no update check,
        // notifications, custom uploads or weather networks meanwhile - the
        // windows keep aggregating and are sent afterwards.
        if (otaUploadActive()) continue;
        ghInstallService();                // "Install now" (gh_update.h)
        esp_task_wdt_reset();
        updateCheckPoll();
        esp_task_wdt_reset();
        alarmsNotifyService(notifyHttp);   // one request at a time, never in parallel with the uploads
        esp_task_wdt_reset();
        customUploadService();
        esp_task_wdt_reset();
        netTtnMqttService(true);           // network sensors, TTN live connections (their messages arrive here)
        esp_task_wdt_reset();
        netRestService();                  // network sensors (net_sensor.h), REST slots

        for (int i = 0; i < (int)WX_TARGET_COUNT; i++) {
            esp_task_wdt_reset();
            Target& t = targets[i];
            const unsigned long now = millis();

            xSemaphoreTake(wxMutex, portMAX_DELAY);
            bool enabled;
            int  intervalSec;
            targetConfig(i, enabled, intervalSec);
            if (!enabled) {
                t.windowStartMs = 0;
                t.agg = Agg{};
                xSemaphoreGive(wxMutex);
                continue;
            }
            if (t.windowStartMs == 0) t.windowStartMs = now;
            const unsigned long intervalMs = (unsigned long)intervalSec * 1000UL;
            if (now - t.windowStartMs < intervalMs) {
                xSemaphoreGive(wxMutex);
                continue;
            }
            // Normally sent within seconds of the interval ending. Much older
            // means WiFi or the clock was gone for a while (this loop skips
            // everything without WiFi, pushCycle keeps aggregating): start a
            // fresh window rather than upload an hours-long average as current.
            if (now - t.windowStartMs >= 2 * intervalMs) {
                t.agg = Agg{};
                t.windowStartMs = now;
                setReply(t.st, "window restarted after an outage");
                xSemaphoreGive(wxMutex);
                continue;
            }
            // Local date/time is part of every request and the daily rain
            // total resets at local midnight — keep aggregating until the
            // clock is known instead of sending wrong timestamps.
            if (!timeIsValid()) {
                setReply(t.st, "waiting for NTP time sync");
                xSemaphoreGive(wxMutex);
                continue;
            }
            if (aggEmpty(t.agg)) {
                t.windowStartMs = now;
                setReply(t.st, "no sensor data in this window");
                xSemaphoreGive(wxMutex);
                continue;
            }
            // HTTPS networks (WU, Windy, openSenseMap): only with enough memory and no heavy
            // web page in progress (tls_gate.h) - the window keeps aggregating meanwhile
            if ((i == T_WU || i == T_WINDY || i == T_OSEM) && tlsMayStart(t.st.name) != TLS_GO) {
                setReply(t.st, "waiting for free memory / web page");
                xSemaphoreGive(wxMutex);
                continue;
            }
            rollDailyRain();
            Reading r = readingFrom(t.agg, rtcRain.mm, srcActive(SG_RAIN));
            t.agg = Agg{};
            t.windowStartMs = now;
            Creds c;
            copyCreds(i, c);
            xSemaphoreGive(wxMutex);

            // values outside the aggregation (own locks): rolling rain, UV, light
            if (r.hasRain) r.rain1hMm = historyRainSum(3600);
            if (gSrc.uvRadio) { r.hasUv = true; r.uvIndex = gSrc.uvIndexRadio; }
            else if (gSrc.uvBoard && gIo.uvIndexCalibrated && isfinite(gIo.uvIndex)) { r.hasUv = true; r.uvIndex = gIo.uvIndex; }
            if (gSrc.lightValid) { r.hasLux = true; r.lux = gSrc.lightLux; }
            {
                int li = srcResolve(SG_LIGHT);   // Davis solar radiation sensor: the measured W/m2
                if (li >= 0 && gRfSensors[li].hasSolar) { r.hasSolar = true; r.solarWm2 = gRfSensors[li].solarWm2; }
            }
            if (gSrc.lightValid) {               // sunshine is only counted with a light source
                WxDailyStats ds;
                wxDailyStats(ds);
                if (ds.valid) { r.hasSunshine = true; r.sunshineHours = ds.sunTodaySec / 3600.0f; }
            }
            float p3h;
            if (gSrc.pressValid && historyPressureAgo(3 * 3600, p3h)) {
                r.hasTendency = true;
                r.pressDelta3hHpa = gSrc.pressSeaHpa - p3h;
            }

            sendOne(i, r, c);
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
    // RTC RAM if valid (restart, watchdog, OTA keeping the layout), else -
    // after a power loss or a moved RTC layout - the NVS copy (only with
    // rainPersist on; off = start at 0, the copy is not read). Daily values,
    // pending rain and week/month/year are taken together from one source,
    // so nothing is counted twice. The roll-over to the current date happens
    // once the clock is known (rollDailyRain()).
    RainRecord nvs = {};
    int nvsVersion = 0;
    const bool nvsOk = gCfg.rainPersist && loadRainNvs(nvs, nvsVersion);
    const bool dailyOk = dailyRainOk(), pendingOk = pendingRainOk(), periodsOk = periodRainOk(), extraOk = extraRainOk();
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    if (dailyOk && pendingOk && periodsOk) {
        if (!extraOk) {   // RTC RAM of an older firmware: wind run / rain event from the flash copy, else empty
            RainRecord r = rainRecordNow();
            r.x = nvsOk && nvs.d.ymd == r.d.ymd ? nvs.x : RainExtra{};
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
        rainRecordStore(r);
    }
    xSemaphoreGive(wxMutex);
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
    static unsigned long lastPushMs = 0;
    const unsigned long nowMs = millis();
    // the cycle's length for the wind run: the time since the previous call,
    // at most 30 min (a longer gap is a pause, not wind)
    const float cycleSec = lastPushMs && nowMs - lastPushMs <= 30UL * 60UL * 1000UL ? (nowMs - lastPushMs) / 1000.0f : 0.0f;
    lastPushMs = nowMs;
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    wind10 = w10;

    for (size_t i = 0; i < WX_TARGET_COUNT; i++) {
        Target& t = targets[i];
        // Only aggregate while a window is actually running, so a network
        // enabled later doesn't send hours of stale data in its first upload.
        if (t.windowStartMs == 0) continue;
        Agg& a = t.agg;
        if (srcActive(SG_WIND)) {
            a.gustMax  = a.windCount ? max(a.gustMax, windGustMs) : windGustMs;
            a.windSum += windSpeedMs;
            float rad  = windDirection * DEG_TO_RAD;
            a.dirSin  += sinf(rad);
            a.dirCos  += cosf(rad);
            a.windCount++;
        }
        if (srcActive(SG_RAIN)) {
            a.rainRateSum += rainRateMmH;
            a.rainCount++;
        }
        // temperature/humidity and pressure (QNH, like the bridge) from the
        // selected sources
        if (gSrc.tempValid) {
            a.tempSum += gSrc.tempC;
            a.bmeCount++;
            if (gSrc.humValid) { a.humSum += gSrc.humidity; a.humCount++; }
        }
        if (gSrc.pressValid) { a.pressSum += gSrc.pressSeaHpa; a.pressCount++; }
    }

    const bool clock = rollDailyRain();
    if (srcActive(SG_RAIN) && rainMM > 0.0f) {
        RainRecord r = rainRecordNow();
        rainRecordAddRain(r, rainMM, clock, (int64_t)time(nullptr));   // clock unknown: pending
        rainRecordStore(r);
    }
    if (srcActive(SG_WIND) && clock && cycleSec > 0.0f && windSpeedMs > 0.0f) {   // wind run: the cycle's mean wind x its length
        RainRecord r = rainRecordNow();
        rainRecordAddWindRun(r, windSpeedMs * cycleSec, clock);
        rainRecordStore(r);
    }
    xSemaphoreGive(wxMutex);

    // Flash copy: at most hourly and only when changed, plus at the day
    // roll-over (rain_stats.h). Written outside wxMutex.
    if (!clock) return;
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    if (!rainReady) { xSemaphoreGive(rainNvsMutex); return; }
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const RainRecord toSave = rainRecordNow();
    const int32_t ymd = rtcRain.ymd;
    xSemaphoreGive(wxMutex);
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
    xSemaphoreTake(wxMutex, portMAX_DELAY);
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
    }
    rainRecordStore(r);
    rollDailyRain();
    const RainRecord cur = rainRecordNow();
    xSemaphoreGive(wxMutex);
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
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const bool clock = rollDailyRain();   // the periods of today first
    RainRecord cur;
    if (clock) {
        RainRecord r = rainRecordNow();
        rainPeriodsApplyStart(r.p, weekMm, monthMm, yearMm);
        rainRecordStore(r);
        cur = rainRecordNow();
    }
    xSemaphoreGive(wxMutex);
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
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const RainRecord r = rainRecordNow();
    xSemaphoreGive(wxMutex);
    rainBlobEncode(r, out);
    return true;
}

bool rainStatsRestoreBlob(const uint8_t* in, size_t n)
{
    RainRecord r;
    if (!in || !rainBlobDecode(in, n, r)) return false;
    xSemaphoreTake(rainNvsMutex, portMAX_DELAY);
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    rainRecordStore(r);   // RTC RAM: the next start takes it (it survives ESP.restart())
    xSemaphoreGive(wxMutex);
    uint8_t buf[RAIN_BLOB_SIZE];
    rainBlobEncode(r, buf);
    Preferences prefs;   // past the seal: the restore's own write (storage_write.h)
    if (prefs.begin(RAIN_NVS_NAMESPACE, false, "cfgdata")) {
        prefs.putBytes(RAIN_NVS_KEY, buf, sizeof(buf));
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
        xSemaphoreTake(wxMutex, portMAX_DELAY);
        rollDailyRain();   // clock known: pending rain into today first
        const RainRecord cur = rainRecordNow();
        xSemaphoreGive(wxMutex);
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

void systemRestart(const char* reason)
{
    dbgSerial.printf("Restart: %s\n", reason ? reason : "");
    resetHistoryNoteRestart(reason);   // the reason and the uptime for the reset history
    rainStatsFlush();
    recordsFlush();
    historyStoreFlush();
    if (restartKeepsLoraSession) loraKeepSessionForRestart();   // settings, OTA: no new join
    delay(100);   // let the log line out
    ESP.restart();
}

void rainStatsForgetRtc()
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    memset(&rtcRainState, 0, sizeof(rtcRainState));   // every part's magic gone: read as invalid at the next start
    xSemaphoreGive(wxMutex);
}

void wxUploadLock()   { xSemaphoreTake(wxMutex, portMAX_DELAY); }
void wxUploadUnlock() { xSemaphoreGive(wxMutex); }

void wxUploadStatus(WxTargetStatus out[WX_TARGET_COUNT])
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    for (size_t i = 0; i < WX_TARGET_COUNT; i++) {
        out[i] = targets[i].st;
        targetConfig((int)i, out[i].enabled, out[i].intervalSec);
    }
    xSemaphoreGive(wxMutex);
}

float wxDailyRainMm(bool& valid)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    valid = rollDailyRain() && rtcRain.ymd != 0;
    float mm = valid ? rtcRain.mm : rtcRain.mm + rtcPending.mm;
    xSemaphoreGive(wxMutex);
    return mm;
}

void wxDailyStats(WxDailyStats& out)
{
    out = WxDailyStats{};
    xSemaphoreTake(wxMutex, portMAX_DELAY);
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
    xSemaphoreGive(wxMutex);
}

void wxAddSunshine(float sec)
{
    if (sec <= 0.0f) return;
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const bool clock = rollDailyRain();
    RainRecord r = rainRecordNow();
    rainRecordAddSun(r, sec, clock);
    rainRecordStore(r);
    xSemaphoreGive(wxMutex);
}

void wxUpdateAvailable(char* out, size_t len)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    strlcpy(out, updateLatest, len);
    xSemaphoreGive(wxMutex);
}

bool ghInstallOffered(char* tag, size_t len)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const bool ok = updateLatest[0] && updateRepo[0];
    strlcpy(tag, ok ? updateLatest : "", len);
    xSemaphoreGive(wxMutex);
    return ok;
}

bool ghInstallRequest(const char* tag)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const bool ok = updateLatest[0] && updateRepo[0] && !strcmp(tag, updateLatest) &&
                    !ghInstPending && ghInst.state != GH_INST_RUNNING && ghInst.state != GH_INST_DONE;
    if (ok) {
        strlcpy(ghInstTag, tag, sizeof(ghInstTag));
        ghInstPending = true;
        ghInst = { GH_INST_RUNNING, 0, 0, "waiting" };
    }
    xSemaphoreGive(wxMutex);
    return ok;
}

GhInstallStatus ghInstallStatus()
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    const GhInstallStatus r = ghInst;
    xSemaphoreGive(wxMutex);
    return r;
}

bool ghInstallRunning() { return ghInstallStatus().state == GH_INST_RUNNING; }

void wxUpdateNotes(char* out, size_t len)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    strlcpy(out, updateNotes, len);
    xSemaphoreGive(wxMutex);
}

void wxUpdateStatus(char* out, size_t len)
{
    xSemaphoreTake(wxMutex, portMAX_DELAY);
    strlcpy(out, updateStatus, len);
    xSemaphoreGive(wxMutex);
}
