#pragma once
// Alarm rules and notifications (docs/alarms.md).
//
// ALARM_RULES fixed slots. A rule watches one value - any value by a value reference (value_ref.h: `station.<key>` or
// `@<internal ID>.<key>`: the station's rows, a radio / network / computed / board value), the state of a sensor (silent for,
// battery low, reception, leak) or one of the built-in warnings - and raises when it is above / below the raise threshold
// for the minimum duration; it clears at the clear threshold (hysteresis).
// While raised, the notification repeats after the repeat interval (0 =
// once). Values that are not available (stale sensor, no source) never raise
// an alarm and never clear one.
//
// Pure part (rules, evaluation, templates, storage format, JSON) host-tested
// in test/firmware_alarms.cpp; alarms_run.cpp does the device side.
#include <stddef.h>
#include <stdint.h>
#include <ArduinoJson.h>
#include "placeholders.h"
#include "value_pool.h"   // VP_KEY_LEN, VpQuantity
#include "value_ref.h"    // VR_TEXT_MAX
#include "config.h"

constexpr int ALARM_RULES = 12;

// What a rule watches. Until step 4c-2 D there was a source per station value (temperature, wind ...) and one for a wireless sensor's
// measurement; all of them are a value reference now (AS_VALUE), the state of a sensor is AS_STATUS.
enum AlarmSrc : uint8_t {
    AS_OFF = 0,   // free slot
    AS_VALUE,     // `ref`: a value reference (station.<key> or @iid.key)
    AS_STATUS,    // `status` of the sensor `statusIid`
    AS_FROST, AS_FOG, AS_SULTRY,   // the built-in warnings (yes / no)
    AS_COUNT
};
// the state of a sensor (AS_STATUS); stored numbers, never reorder
enum AlarmStatus : uint8_t {
    AST_SILENT_MIN = 0,    // minutes since its last packet
    AST_BATTERY_LOW,       // 0 / 1
    AST_RECEPTION_PCT,     // reception watchdog (reception_window.h): % of the expected packets, last hour
    AST_LEAK,              // 0 / 1 (a sensor that reports a leak)
    AST_COUNT
};
// notification channels (bit numbers of AlarmRule::channels)
enum AlarmChannel : uint8_t { AC_NTFY = 0, AC_PUSHOVER, AC_TELEGRAM, AC_MQTT, AC_WEBHOOK, AC_COUNT };

struct AlarmRule {
    uint8_t  src = AS_OFF;
    uint8_t  enabled = 0;
    uint8_t  status = AST_SILENT_MIN;   // AS_STATUS
    uint8_t  above = 1;             // 1: raise when value > raise, 0: when value < raise
    uint8_t  priority = 3;          // 1 (lowest) .. 5 (urgent)
    uint8_t  channels = 0;          // bit AC_*
    uint8_t  allClear = 0;          // 1 = notify when it clears
    uint8_t  valueQuantity = VQ_NUMBER;   // AS_VALUE: what the value measures (VpQuantity) - unit and conversion; refreshed by the device from the value's meaning
    char     statusIid[8] = "";     // AS_STATUS: internal ID of the logical sensor ("L3F9A2C")
    char     ref[VR_TEXT_MAX] = ""; // AS_VALUE: "station.temp", "@L3F9A2C.soil_moisture"
    float    raise = 0.0f, clear = 0.0f;   // metric (°C, %, hPa, m/s, mm, mm/h, ...)
    uint16_t minDurationMin = 0;    // condition must hold this long before raising
    uint16_t repeatMin = 0;         // re-notify while raised (0 = once)
    char     name[24] = "";
    char     msg[72] = "";          // raise message template ("" = default text)
    char     clearMsg[48] = "";     // all-clear message template ("" = default text)
};

struct AlarmState {
    bool     active = false;
    uint32_t pendingSince = 0;      // condition true since (s), 0 = not pending
    uint32_t since = 0;             // raised at (s)
    uint32_t lastNotify = 0;        // last raise / repeat notification (s)
    uint32_t noValueSince = 0;      // AS_VALUE, raised: no value since (s), 0 = there is one
    bool     valid = false;         // value available at the last step
    float    value = 0.0f;          // last value (metric)
};

// A raised AS_VALUE rule whose value stays away this long (3 evaluation intervals of 30 s) clears: a value that is gone for good (lightning
// distance after the last strike) must not hold an alarm forever. A rule that is not raised and has no value stays quiet; a state rule
// (AS_STATUS) keeps its meaning - a silent sensor is its job.
constexpr uint32_t ALARM_NO_VALUE_CLEAR_SEC = 90;

enum AlarmEvent : uint8_t { AE_NONE = 0, AE_RAISE, AE_REPEAT, AE_CLEAR };

// The alarm clock: seconds since boot from the 64-bit microsecond timer
// (esp_timer_get_time()). Never millis() / 1000: that wraps at 4294967 s
// (49.7 days), not at 2^32, so the unsigned deltas below would break there.
inline uint32_t alarmClockSecFrom(int64_t uptimeUs) { return (uint32_t)(uptimeUs / 1000000LL); }
uint32_t alarmClockSec();   // device: alarmClockSecFrom(esp_timer_get_time())

// One evaluation at time now (s, monotonic: alarmClockSec()). valid = value available.
AlarmEvent alarmStep(const AlarmRule& r, AlarmState& s, bool valid, float v, uint32_t now);

// Unit kind of a rule's value (placeholders.h): temperature, speed, ...
PhKind alarmKind(const AlarmRule& r);
// Key of the source for JSON ("value", "status", "frost" ...), of a status ("silentMin", "batteryLow", "receptionPct", "leak")
const char* alarmSrcKey(uint8_t src);
const char* alarmStatusKey(uint8_t status);
const char* alarmChannelKey(uint8_t c);   // "ntfy", "pushover", "telegram", "mqtt", "webhook"

// Which states a sensor can report (bit AlarmStatus set = available): "silent for" and "battery low" always, "reception" for radio
// sensors (a network sensor has none), "leak" when the sensor reports one.
uint8_t alarmStatusMask(bool radio, bool leak);
inline bool alarmStatusAvailable(uint8_t status, uint8_t mask) { return status < AST_COUNT && (mask >> status) & 1; }

// What a value reference measures now (alarms_run.cpp): a station row's quantity, a sensor value's meaning (Settings -> Values).
uint8_t alarmRefQuantity(const char* ref);
// The quantity of a station row an alarm watches (the rows the old per-value sources stood for; VQ_NUMBER for any other key).
uint8_t alarmStationQuantity(const char* key);

// Ready-made rules: 0 frost, 1 fog / dew, 2 sultry, 3 storm (pressure
// falling >= 6 hPa / 3 h), 4 rain starts, 5 thunderstorm nearby (a strike
// within 10 km; lightningIid = the internal ID of the ★ lightning sensor,
// without one the template is refused). false = no such template.
constexpr int ALARM_TEMPLATES = 6;
constexpr int ALARM_TPL_THUNDER = 5;
bool alarmTemplate(int tpl, AlarmRule& r, const char* lightningIid = nullptr);

// Display units (the unit setting) <-> metric, for the settings form / JSON
float alarmToDisplay(PhKind k, float metric, const Config& c);
float alarmFromDisplay(PhKind k, float display, const Config& c);
// The unit of a rule's value: an AS_VALUE rule's from its quantity (converted ones in the device units), a status': % / min.
const char* alarmUnit(const AlarmRule& r, const Config& c);

// NVS blob "alarms4" of all rules (magic "ALR4" + rules + check). alarmsDecode() also takes the layouts of 4.0.x (key "rules": "ALR3", "ALR2",
// "ALR1") and converts them: a per-value source becomes `station.<key>`, a wireless sensor's measurement `@iid.<key>`, its state AS_STATUS
// (the layouts before A5c keep a radio ID instead of the internal ID: such a rule loses its sensor). *converted (optional): the blob was an old layout.
constexpr size_t ALARM_BLOB_SIZE = 4 + sizeof(AlarmRule) * ALARM_RULES + 4;
void alarmsEncode(const AlarmRule* rules, uint8_t* out);
bool alarmsDecode(const uint8_t* in, size_t len, AlarmRule* rules, bool* converted = nullptr);
constexpr size_t ALARM_BLOB_READ_MAX = 4 + 256 * ALARM_RULES + 4;   // the loader's read ceiling: above every layout, old or new (checked in alarms.cpp)

// ---- notification channels (settings; own NVS blob, alarms_run.cpp) ----
struct AlarmChannels {
    char    ntfyUrl[64] = "https://ntfy.sh";
    char    ntfyTopic[64] = "";
    char    ntfyToken[64] = "";       // secret
    char    ntfyTags[32] = "warning";
    char    poToken[36] = "";         // secret (app token)
    char    poUser[36] = "";          // secret (user key)
    uint16_t poRetrySec = 60, poExpireSec = 3600;   // emergency priority (5)
    char    tgToken[64] = "";         // secret (bot token)
    char    tgChat[24] = "";
    uint8_t mqttEn = 0;               // events to <prefix>/alarm (the retained states are always published)
    uint8_t whPost = 0;
    char    whUrl[192] = "";          // secret (may carry a key)
    char    whBody[256] = "";
};

// GET /api/alarms (docs/api/schemas/alarms.schema.json): no secrets.
// sensorOf(internalId, customId): the current radio ID of a logical sensor (0 = none) for
// "sensorId", and its custom ID (lsensors.h) into customId[17] for "customId"; nullptr = none known.
// shownOf(stored, out, len): the reference with the custom ID in place of the internal ID ("refName"); nullptr = none known.
void alarmsJson(JsonDocument& doc, const AlarmRule* rules, const AlarmState* states, const AlarmChannels& ch,
                const Config& c, uint32_t nowSec, uint32_t (*sensorOf)(const char* internalId, char* customId) = nullptr,
                size_t (*shownOf)(const char* stored, char* out, size_t len) = nullptr);

// ---- device part (alarms_run.cpp) ----
struct NotifyReq;
void alarmsSetup();                       // load rules / channels from NVS
void alarmsLock();                        // around reading / editing alarmsRules() / alarmsChannels(). Lock order (locks.h): level 1, before TablesGuard, never the other way (alarmsPoll holds this and reads sensors); no TablesGuard may be held when calling this
void alarmsUnlock();
AlarmRule* alarmsRules();                 // ALARM_RULES entries
AlarmChannels& alarmsChannels();
void alarmsSave();                        // after an edit (under the lock)
void alarmsResetState(int rule);          // an edited rule starts over
void alarmsSnapshot(AlarmRule* rules, AlarmState* states);   // consistent copies
bool alarmsSetEnabledMask(uint16_t mask);        // parameter 66: bit n = rule n+1 enabled
void alarmsPoll();                        // main loop: evaluates every 30 s
void alarmsPollSoon();                    // the next alarmsPoll() evaluates at once (a new lightning strike, strike_watch.h)
bool alarmsTest(uint8_t channel);         // queues a test message for one channel (AC_*)
int  alarmsActiveCount();
// active rules for /api/data "alarms": [{n, name, priority}]
void alarmsActiveJson(JsonArray a);
// upload task (wx_upload.cpp): sends the queued notifications one request at
// a time. http(req, reply, len) returns the HTTP status (< 0: client error).
typedef int (*AlarmHttpFn)(const NotifyReq& req, char* reply, size_t len);
void alarmsNotifyService(AlarmHttpFn http);
// MQTT task (wifi_mqtt.cpp): retained <prefix>/alarm/<n> ON / OFF per rule,
// events to <prefix>/alarm. all = publish every state (after a reconnect).
typedef bool (*AlarmPublishFn)(const char* topic, const char* payload, bool retain);
void alarmsMqttService(AlarmPublishFn pub, const char* prefix, bool all);
// true once after the rules were saved (Home Assistant discovery again)
bool alarmsConfigChanged();
// configured: ntfy, Pushover, Telegram, webhook (4 entries)
void alarmChannelsConfigured(bool* ch);
