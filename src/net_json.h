#pragma once
// Network sensors (net_sensor.h): the JSON part - field mapping, the
// "Universal Weather Node" preset, a REST reply. Host-tested
// (test/firmware_netsensor.cpp).
#include <ArduinoJson.h>
#include "net_sensor.h"

// A number at a dotted path ("temp", "main.temp", "list.0.main.temp": a
// number segment indexes an array). Numbers given as text ("21.5") count too.
bool netPath(JsonVariantConst root, const char* path, float& out);

// Flattens every number of a message into out (out cleared first): the JSON path with '_' between the segments (vpMakeKey form).
void netCollect(JsonVariantConst root, NetExtra& out);

// What is kept while parsing: a slot takes the whole message (format JSON, UWN), a filter of `true`.
void netFilter(const NetSlotCfg& c, JsonDocument& filter);

// The slot's values from a parsed message / reply: format JSON every number, format UWN every number of another node's message with
// its own names and the units converted to metric (net_uwn.h).
void netExtract(const NetSlotCfg& c, JsonVariantConst root, NetExtra& out);

// A whole JSON payload (MQTT): parsed and extracted. NET_ERR_NONE (values in out), NET_ERR_JSON or NET_ERR_NO_VALUES.
uint8_t netParseJson(const NetSlotCfg& c, const uint8_t* json, size_t len, NetExtra& out);

// A REST reply: HTTP code, the result of parsing the body (only looked at for 200) and the parsed document. NET_ERR_NONE
// (values in out), NET_ERR_HTTP, NET_ERR_JSON or NET_ERR_NO_VALUES.
uint8_t netRestResult(const NetSlotCfg& c, int httpCode, DeserializationError err, JsonVariantConst root, NetExtra& out);

// ---- ESPHome over REST (format NET_FMT_ESPHOME, type REST): the web_server's event stream <device>/events ----
// Server-sent events: "event: state", "data: {json}", a blank line ends an event. On connect the device sends the state of every
// entity, then changes, pings and log lines; the slot reads that first burst and closes (wx_upload.cpp). Taken: sensor ("value" a
// number) and binary_sensor ("value" true / false = 1 / 0); text sensors and the other entities are not values.
// The value's key, vpMakeKey form: the entity part of the id - "sensor/PM 2.5" (ESPHome 2026.8 and newer; 2026.1.3 to 2026.8 in
// "name_id", which is preferred) gives pm_2_5, a sub-device's "sensor/Garage/Temp" garage_temp, the older "sensor-pm_2_5" pm_2_5
// (the object_id: the same names as over MQTT).
// false = not a sensor / binary sensor, or no key.
bool netEspEntityKey(const char* id, char key[VP_KEY_LEN], bool& binary);
// One state event's JSON into out. false = no value in it (another entity, no number, "NaN", not JSON).
bool netEspState(const char* json, size_t len, NetExtra& out);
// The stream as it arrives (the decoded body: chunked framing removed): lines split at CR / LF / CRLF, events assembled.
class NetEspEvents {
public:
    explicit NetEspEvents(NetExtra& out) : out_(out) {}
    void feed(const char* s, size_t n);
    uint16_t states() const { return states_; }   // state events with a value taken
    uint16_t events() const { return events_; }   // every event seen (ping, log, state)
private:
    void line();
    void dispatch();
    NetExtra& out_;
    char     line_[512];
    size_t   lineLen_ = 0;
    bool     lineOver_ = false, lastCr_ = false;
    char     event_[16] = "";
    char     data_[512];
    size_t   dataLen_ = 0;
    bool     dataOver_ = false, hasData_ = false;
    uint16_t states_ = 0, events_ = 0;
};

// ---- The Things Network, Storage Integration (format NET_FMT_TTN, REST only) ----
// IDs: lowercase a-z, 0-9, '-' (not at the ends), 1..36 characters; the API key
// printable ASCII without blanks, up to 127.
bool netTtnIdValid(const char* s);
bool netTtnKeyValid(const char* s);
// A TTN slot's settings complete and valid (type REST, format TTN).
bool netTtnCfgValid(const NetSlotCfg& c);
const char* netTtnHost(uint8_t cluster);        // "eu1.cloud.thethings.network"
const char* netTtnClusterKey(uint8_t cluster);  // "eu1" (settings page)
// The request: the newest uplink of the device, only newer than `after` (the
// last received_at, "" / nullptr = any). false = settings invalid or `after`
// no timestamp, or `out` too short.
bool netTtnUrl(const NetSlotCfg& c, const char* after, char* out, size_t len);
// RFC 3339 UTC with 'Z' and optional fraction ("2026-11-30T18:05:49.868680817Z") -> seconds since 1970.
bool netRfc3339Epoch(const char* s, int64_t& out);
// Age of an uplink in seconds, never negative (clock a little off).
uint32_t netTtnAgeSec(int64_t nowEpoch, int64_t receivedEpoch);
// The parts of an uplink the slot reads, as an ArduinoJson filter: wrapped = a storage reply
// line ({"result":{...}}), else the MQTT message itself.
void netTtnFilter(JsonDocument& filter, bool wrapped);
struct NetExtra;
// One parsed uplink (`up`: the message object, the storage line's "result"): values in metric (the decoder's units from status.*_unit
// converted), the uplink's time, signal and battery. NET_ERR_NONE,
// NET_ERR_JSON (no usable received_at) or NET_ERR_NO_VALUES (up is filled).
// `extra` (optional): every other number of the decoded payload as a value with its quantity - the decoder's fields (converted to
// metric by the units of status.*_unit, quantity from the key table netTtnKeyMeta) and the custom fields custom1 .. custom8 (the
// decoder's {quantity, value}, key = its name when the decoder's name table gave one, else custom<n>; always metric).
// NET_ERR_NO_VALUES only when neither the fixed keys nor anything in `extra` arrived.
uint8_t netTtnExtract(JsonVariantConst msgRoot, VsValues& out, NetTtnUplink& up, NetExtra* extra = nullptr);
