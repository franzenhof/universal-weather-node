#pragma once
// Network sensors (C2, TODO item 14, docs/network-sensors.md): values that
// arrive over the network - an MQTT topic on the node's broker or a polled
// JSON URL - enter the sensor table like a wireless sensor. Everything that
// reads the table (value sources, ★ / custom ID / name, placeholders, history,
// dashboard, /api/data, MQTT-out, Home Assistant, weather networks, LoRaWAN,
// virtual sensors) takes them as it is.
//
// A normal, opt-in source, labelled everywhere (protocol "MQTT" / "REST"
// instead of a radio protocol), with the normal staleness rule: a value not
// refreshed within the slot's freshness window (default 10 min) is stale like
// a silent radio sensor's, so a dropped VPN / broker never keeps an old value
// as current. Nothing else is policed: what a network sensor feeds is the
// user's choice (value sources), as with any other sensor.
//
// IDs: slot n (0-based) is the table ID NET_ID_BASE + n + 1 (E1000001 ..
// E1000004). No radio family uses that range (Fine Offset family bytes 0x20 -
// 0xA2, Davis DA0000ii, IT+ 17 / 09, virtual sensors = Fine Offset IDs;
// Bresser 5/7-in-1 and lightning IDs are 8 / 16 bit); a Bresser 6-in-1 or
// leakage sensor with exactly such a 32-bit ID would be dropped by the
// receiver (rf_sensors.cpp idAccepted()).
//
// What a network sensor delivers: every number of its messages is a VALUE of the sensor (value pool, value_pool.h), with its own
// quantity, kind and input unit in the value metadata (value_meta.h) - there are no key fields. The formats JSON, plain and
// "Universal Weather Node" put values into the pool only (no entry in the radio table); TTN (a remote station's LoRaWAN uplink)
// keeps its fixed decoding into the radio table (the sensor list shows its signal and battery).
//
// This header has no JSON / network dependencies (config.h includes it);
// the JSON part is net_json.h, the device side net_run.cpp.
#include "conn_error.h"
#include <stddef.h>
#include <stdint.h>
#include "uwn_link.h"   // the UWN-Link receive slot (radio constants)
#include "vsensor.h"   // the value set VF_* (the same as the virtual sensors' - mapping in vs. mapping out)
#include "value_pool.h"

constexpr int NET_SLOTS = 4;
// LINK: the values of a far node's UWN-Link packets (LoRa point to point, uwn_link.h): the slot holds the link's settings in
// fields of the stored struct that the other types leave unused (the blob keeps its size): addr = the far node's link ID
// (8 hex digits, "" = the first one heard), pollSec = the spreading factor, ttn.apiKey = the AES key (32 hex digits, a secret).
enum NetType : uint8_t { NET_OFF = 0, NET_MQTT, NET_REST, NET_LINK, NET_TYPE_COUNT };
// JSON: one message / reply; every number of it is a value (a nested path flattened with '_', "weather.temp" -> weather_temp);
// PLAIN (MQTT only): one topic per value below a prefix (the node subscribes <prefix>/+), the payload a number, the last topic
// level is the value's key;
// UWN: the <prefix>/data JSON (MQTT) or /api/data (REST) of another node of this firmware - all its values (net_uwn.h), the units
// taken from the message.
// TTN (REST only; also kept while the slot is off): the newest LoRaWAN uplink of a device of another node of this
// firmware, polled from The Things Stack Storage Integration (docs/network-sensors.md).
// ESPHOME: an ESPHome device. MQTT: its MQTT component - the address is its topic_prefix; the node subscribes
// <prefix>/sensor/+/state (a number, "nan" = no value), <prefix>/binary_sensor/+/state (ON = 1, OFF = 0) and <prefix>/status
// (online / offline, the device's last will); the object_id is the value's key. REST: its web_server - the address is the device's
// http:// URL (user:password@ for its login, Basic or Digest); every poll reads the first burst of <url>/events, the state of every
// entity (net_json.h NetEspEvents). Text sensors are not taken (no text values).
// The stored numbers stay: a new format is appended.
// LINK: the decoded payload of a UWN-Link packet - the same fields as a TTN uplink's decoder output (type NET_LINK only).
enum NetFormat : uint8_t { NET_FMT_JSON = 0, NET_FMT_PLAIN, NET_FMT_UWN, NET_FMT_TTN, NET_FMT_ESPHOME, NET_FMT_LINK, NET_FMT_COUNT };

constexpr size_t   NET_ADDR_LEN = 160;   // topic (JSON / UWN), topic prefix (plain) or URL
// TTN settings: the cluster hosts <cluster>.cloud.thethings.network, TTN IDs
// (lowercase a-z, 0-9, '-') up to 36 characters, API keys ("NNSXS.<39>.<52>", ~98 characters).
enum NetTtnCluster : uint8_t { NET_TTN_EU1 = 0, NET_TTN_NAM1, NET_TTN_AU1, NET_TTN_CLUSTER_COUNT };
constexpr size_t NET_TTN_ID_LEN = 36, NET_TTN_KEY_LEN = 127;
struct NetTtnCfg {
    char    apiKey[NET_TTN_KEY_LEN + 1];   // a secret: masked, never logged, "" = keep (settings)
    char    app[NET_TTN_ID_LEN + 1];
    char    dev[NET_TTN_ID_LEN + 1];
    uint8_t cluster;                       // NetTtnCluster
    uint8_t live;                          // 1 = live delivery over TTN's MQTT server (the storage fills in); the byte
                                           // after the old struct: 0 in every blob stored before (= off, only a new slot starts with 1)
};
constexpr uint16_t NET_FRESH_MIN_DEFAULT = 10, NET_FRESH_MIN_MAX = 1440;    // minutes
constexpr uint16_t NET_POLL_SEC_MIN = 30, NET_POLL_SEC_DEFAULT = 60, NET_POLL_SEC_MAX = 3600;
// PubSubClient buffer while an MQTT network sensor is on: holds another node's
// <prefix>/data (about 5 KB with 32 wireless sensors). Blocks of 4 KB and more
// come from the PSRAM (psram.h).
constexpr uint16_t NET_MQTT_BUFFER = 8192;

struct NetSlotCfg {
    uint8_t  type     = NET_OFF;
    uint8_t  format   = NET_FMT_JSON;
    uint16_t freshMin = NET_FRESH_MIN_DEFAULT;   // values older than this are stale
    uint16_t pollSec  = NET_POLL_SEC_DEFAULT;    // REST only
    char     addr[NET_ADDR_LEN] = "";
    NetTtnCfg ttn = {};                          // format TTN only (kept while the slot is off)
};

constexpr uint32_t NET_ID_BASE = 0xE1000000UL;
inline uint32_t netSensorId(int slot) { return NET_ID_BASE | (uint32_t)(slot + 1); }
// slot of a table ID, -1 = not a network sensor's ID
inline int netSlotOfId(uint32_t id)
{
    const uint32_t n = id ^ NET_ID_BASE;
    return n >= 1 && n <= (uint32_t)NET_SLOTS ? (int)n - 1 : -1;
}
inline bool netOn(const NetSlotCfg& c) { return c.type == NET_MQTT || c.type == NET_REST || c.type == NET_LINK; }
// A format that tells what its values mean (net_uwn.h, the decoder's field names): they are offered as a sensor's natural values and
// need no unit / quantity set by the user. JSON / plain / ESPHome values are named by the user.
inline bool netFormatSelfDescribing(uint8_t f) { return f == NET_FMT_UWN || f == NET_FMT_TTN || f == NET_FMT_LINK; }
// "UWN-Link" / "TTN" / "REST" / "MQTT": what the sensor lists show as the source ("" = off).
inline const char* netKindName(uint8_t type, uint8_t format)
{
    return type == NET_LINK ? "UWN-Link" : format == NET_FMT_TTN ? "TTN" : type == NET_MQTT ? "MQTT" : type == NET_REST ? "REST" : "";
}
// The settings of a NET_LINK slot (fields reused, see NetType).
inline int netLinkSf(const NetSlotCfg& c) { return c.pollSec >= UL_SF_MIN && c.pollSec <= UL_SF_MAX ? (int)c.pollSec : UL_SF_DEFAULT; }
inline bool netAnyOn(const NetSlotCfg cfg[NET_SLOTS])
{
    for (int i = 0; i < NET_SLOTS; i++) if (netOn(cfg[i])) return true;
    return false;
}
inline unsigned long netFreshMs(const NetSlotCfg& c)
{
    const uint16_t m = c.freshMin >= 1 && c.freshMin <= NET_FRESH_MIN_MAX ? c.freshMin : NET_FRESH_MIN_DEFAULT;
    return (unsigned long)m * 60000UL;
}
// Brings a loaded / restored slot into range (unknown type = off, strings terminated).
void netSanitize(NetSlotCfg& c);

const char* netFormatKey(uint8_t f);   // "json", "plain", "uwn", "ttn", "esphome", "link" (API)
// Formats only an MQTT slot can have (one topic per value).
inline bool netFormatMqttOnly(uint8_t f) { return f == NET_FMT_PLAIN; }
// A topic prefix rather than a whole topic (MQTT: plain, ESPHome).
inline bool netFormatPrefix(uint8_t f) { return f == NET_FMT_PLAIN || f == NET_FMT_ESPHOME; }

// A plain MQTT payload: a number, surrounded by blanks at most. false = not a finite number.
bool netParseNumber(const char* s, size_t len, float& out);

// MQTT: no '+' / '#' in the address (the node adds the wildcards of a plain / ESPHome slot itself); JSON / UWN need a topic,
// plain / ESPHome a prefix. false = refused.
bool netSlotTopicsValid(const NetSlotCfg& c);
// The n-th topic (0, 1, ...) a slot subscribes to: the address (JSON / UWN), or the prefix with `+` (plain: "esphome/garden/" and
// "esphome/garden" both give "esphome/garden/+"); ESPHome: <prefix>/sensor/+/state, <prefix>/binary_sensor/+/state,
// <prefix>/status. false = none (not MQTT, empty, a wildcard in the address, no n-th topic).
bool netTopicOf(const NetSlotCfg& c, int n, char* out, size_t len);
inline bool netTopicOf(const NetSlotCfg& c, char* out, size_t len) { return netTopicOf(c, 0, out, len); }
// What a matched topic carries: the whole message (JSON / UWN), a plain number, or one of ESPHome's topics.
enum NetTopicKind : uint8_t { NET_TK_MESSAGE = 0, NET_TK_NUMBER, NET_TK_ESP_SENSOR, NET_TK_ESP_BINARY, NET_TK_ESP_STATUS };
// The slot an incoming topic belongs to, -1 = none. For a plain slot *key (VP_KEY_LEN) = the value's key: the last topic level in the
// form of vpMakeKey(); for an ESPHome sensor / binary sensor the object_id in that form; empty otherwise. *kind (optional) = NetTopicKind.
int  netMatchTopic(const NetSlotCfg cfg[NET_SLOTS], const char* topic, char* key, uint8_t* kind = nullptr);
// The payload of a NET_TK_NUMBER / ESPHome topic. NET_PL_VALUE: *out set; NONE: ESPHome sent no value ("nan", empty - not an error);
// BAD: not what the topic carries; ONLINE / OFFLINE: the ESPHome status topic.
enum NetPayload : uint8_t { NET_PL_VALUE = 0, NET_PL_NONE, NET_PL_BAD, NET_PL_ONLINE, NET_PL_OFFLINE };
uint8_t netTopicPayload(uint8_t kind, const char* s, size_t len, float& out);

// TTN: the decoded uplink (metric: °C, %, hPa, m/s, °, mm running total, UV index, lux) into the radio table's form; wind needs the
// mean speed (without a gust: gust = mean; without a direction: 0). false = nothing to store.
struct RfValues;
bool netToRfValues(const VsValues& in, RfValues& out);

// Writes one message's values (loop task only): the numbers into the value pool, keyed by the slot's table ID (their units are
// metric already: the receiver converted them, net_run.cpp); a TTN uplink (`meta` non-null, protocol TTN) also into the radio table
// - `v` - with the remote node's RSSI (the sensor list shows it) and its battery flag; atMs = millis() of the reception when it was
// earlier than now (the uplink's own time, so a value goes stale at the right moment and the age shown is true). false = not taken
// (hidden, "only my sensors" and not ★, table full, nothing to store).
struct NetPostMeta { unsigned long atMs = 0; bool hasAt = false, hasRssi = false, hasBattery = false, batteryOk = true; float rssi = 0.0f; };
// The values of a message: every number (booleans and text are no values) with its key; more than NET_VALUES_MAX are counted in
// `dropped`. The entries live in the PSRAM (3.5 KB at the full size: never on a task stack).
constexpr int NET_VALUES_MAX = 128;   // = VP_PER_OWNER
static_assert(NET_VALUES_MAX <= VP_PER_OWNER, "a slot's values fit the pool");
struct NetValue { char key[VP_KEY_LEN]; float v; uint8_t quantity; };   // quantity: VpQuantity the sender / decoder gave (TTN); VQ_COUNT = not given
struct NetExtra {
    explicit NetExtra(int capacity = NET_VALUES_MAX);
    ~NetExtra();
    NetExtra(const NetExtra&) = delete;
    NetExtra& operator=(const NetExtra&) = delete;
    uint16_t n = 0;
    uint16_t dropped = 0;
    uint16_t cap = 0;           // entries e[] has (0 when there was no memory)
    NetValue* e = nullptr;
    void clear() { n = 0; dropped = 0; }
    bool add(const char* key, float v, uint8_t quantity = VQ_COUNT);   // replaces the value of an existing key; false = full (counted in dropped) / no key
};
bool netApply(int slot, uint8_t type, const RfValues& v, unsigned long now, const NetPostMeta* meta = nullptr,
              const NetExtra* extra = nullptr);

// Status per slot (status page, /api/info). Written by the loop / upload task.
enum NetErr : uint8_t { NET_ERR_NONE = 0, NET_ERR_HTTP, NET_ERR_JSON, NET_ERR_NO_VALUES, NET_ERR_REFUSED, NET_ERR_WAIT,
                        NET_ERR_TLS, NET_ERR_OLD };   // TTN: certificate check failed, the newest uplink is older than the freshness window
enum NetAvail : uint8_t { NET_AVAIL_UNKNOWN = 0, NET_AVAIL_ONLINE, NET_AVAIL_OFFLINE };
struct NetSlotStatus {
    uint16_t      valuesDropped = 0; // numbers of the last message that did not fit NET_VALUES_MAX
    uint32_t      received = 0;     // messages / replies with at least one value
    uint32_t      failed = 0;       // replies / messages without a usable value
    unsigned long lastOkMs = 0;     // millis() of the last one with values
    int16_t       lastHttp = 0;     // REST: last HTTP code (negative = connection error)
    uint8_t       lastErr = NET_ERR_NONE;
    ConnErr       http;             // REST, NET_ERR_HTTP: the failure in plain words (conn_error.h)
    // TTN: gateways / best RSSI / its SNR of the last uplink taken (gateways 0 = unknown)
    uint8_t       gateways = 0;
    int16_t       rssi = 0;
    float         snr = 0.0f;
    // ESPHome (MQTT): what the device's <prefix>/status said last (its last will on a lost connection), and when
    uint8_t       avail = NET_AVAIL_UNKNOWN;
    unsigned long availMs = 0;
};
extern NetSlotStatus gNetStatus[NET_SLOTS];
const char* netErrKey(uint8_t e);   // "http", "json", "noValues", ... (API)

// What one TTN uplink tells besides its values.
struct NetTtnUplink {
    char    receivedAt[40] = "";   // as TTN sent it: the next request's after=
    int64_t epoch = 0;             // the same, seconds since 1970
    bool    hasSignal = false;     // best gateway (highest RSSI): its RSSI (dBm) and SNR (dB)
    float   rssi = 0.0f, snr = 0.0f;
    uint8_t gateways = 0;          // rx_metadata entries
    bool    hasBattery = false;    // the decoder's wireless_battery_low
    bool    batteryOk = true;
};

// ---- TTN live delivery (MQTT, upload task: wx_upload.cpp netTtnMqttService) ----
// TLS 8883 to the cluster host, verified (ESP-IDF's root bundle), user <app>@ttn, password = the API key,
// topic v3/<app>@ttn/devices/<dev>/up; the payload is the uplink message without the storage's {"result":...}.
constexpr uint16_t NET_TTN_MQTT_PORT = 8883;
constexpr uint16_t NET_TTN_MQTT_BUFFER = 8192;       // PubSubClient buffer (PSRAM, >= 4 KB blocks): one uplink, many gateways
constexpr uint16_t NET_TTN_MQTT_KEEPALIVE_S = 60;
constexpr unsigned long NET_TTN_MQTT_STABLE_MS = 60000;   // a session shorter than this counts as a failure
bool netTtnMqttUser(const NetSlotCfg& c, char* out, size_t len);    // "<app>@ttn"
bool netTtnMqttTopic(const NetSlotCfg& c, char* out, size_t len);   // "v3/<app>@ttn/devices/<dev>/up"
// Wait before the next connect attempt after `fails` failures in a row (a failed connect, or a session
// shorter than NET_TTN_MQTT_STABLE_MS): 0 / 10 s / 30 s / 60 s / 5 min.
unsigned long netTtnMqttBackoffMs(unsigned fails);
// Why the connection is down, from PubSubClient's state() and the TLS stack's error (0 = none).
enum NetLiveErr : uint8_t { NLE_NONE = 0, NLE_TLS, NLE_CONNECT, NLE_TIMEOUT, NLE_CREDENTIALS, NLE_UNAUTHORIZED, NLE_SERVER, NLE_LOST, NLE_WAIT };
uint8_t netTtnMqttErr(int pubsubState, int tlsError);
const char* netTtnMqttErrKey(uint8_t e);   // "tls", "credentials", ... (API)
// Order of two RFC 3339 timestamps (seconds, then the fraction): -1 a older, 0 same, 1 a newer; 2 = not a timestamp.
int netRfc3339Cmp(const char* a, const char* b);
// Live connection state per slot (status page); written by the upload task.
struct NetLiveStatus {
    bool          on = false;        // the slot wants live delivery (settings)
    bool          up = false;        // connected and subscribed
    uint8_t       err = NLE_NONE;    // NetLiveErr of the last failure
    int8_t        state = 0;         // PubSubClient state() of it
    uint32_t      reconnects = 0;    // connections after the first
    unsigned long sinceMs = 0;       // millis() of the connection
    unsigned long lastMsgMs = 0;     // millis() of the last uplink message (0 = none)
    uint32_t      messages = 0;
};
extern NetLiveStatus gNetLive[NET_SLOTS];

// "Test connection" of a TTN slot (settings page): the web task hands the form's
// settings over, the upload task makes one request (wx_upload.cpp) and leaves the
// result here; the web task never waits for TLS.
enum NetTestState : uint8_t { NET_TEST_IDLE = 0, NET_TEST_RUNNING, NET_TEST_DONE };
struct NetTtnTest {
    uint8_t     state = NET_TEST_IDLE;
    int16_t     http = 0;          // last HTTP code (negative = connection error)
    uint8_t     err = NET_ERR_NONE;   // NetErr; NET_ERR_NONE with `empty` = no uplink stored
    bool        empty = false;
    uint32_t    ageSec = 0;        // of the uplink
    NetTtnUplink up;
    VsValues    v;                 // what a slot would take, metric
};
bool netTtnTestStart(const NetSlotCfg& c);   // false = a test is running already
bool netTtnTestTake(NetSlotCfg& c);          // upload task: the pending request, if any
void netTtnTestDone(const NetTtnTest& r);    // upload task: its result
NetTtnTest netTtnTestState();                // web task

// ---- device side (net_run.cpp) ----
// gCfg.net is written by the web task (settings POST) and read by the MQTT
// callback (loop task) and the REST poll (upload task).
// RAII over the settings lock (a leaf of the lock order, locks.h): no unlock is missed on an early return.
class NetGuard {
public:
    NetGuard();
    ~NetGuard();
    NetGuard(const NetGuard&) = delete;
    NetGuard& operator=(const NetGuard&) = delete;
};
extern volatile uint32_t gNetCfgGen;   // bumped by every settings change of gCfg.net
// MQTT (wifi_mqtt.cpp, loop task): a message on a topic that is not the
// command topic; false = no network sensor's topic.
bool netMqttMessage(const char* topic, const uint8_t* payload, unsigned int len);
// MQTT, while connected: keeps the subscriptions in step with the settings.
// connected = the connection is new (nothing subscribed yet).
void netMqttService(bool connected, bool (*sub)(const char*), bool (*unsub)(const char*));
bool netMqttWanted();                  // an MQTT network sensor is on (buffer size)
// The values of a REST reply / a TTN uplink (upload task) for slot i: handed to the loop task. `v`: TTN's fixed decoding (else empty).
void netPost(int slot, const VsValues& v, const NetPostMeta* meta = nullptr, const NetExtra* extra = nullptr);
// Loop task, every iteration: stores the values handed over since the last call.
void netLoop();
