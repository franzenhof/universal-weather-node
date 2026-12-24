// Network sensors (src/net_sensor.cpp, net_json.h): ID namespace, plain and
// JSON payloads, the dotted key paths, the "Universal Weather Node" preset
// against the real /api/data examples, REST replies, the table write and the
// staleness guard.
#include "globals.h"
#include "net_json.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "value_read.h"
#include "sources.h"
#include "lsensors.h"
#include "names.h"
#include "net_uwn.h"
#include "value_meta.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) < eps; }
static bool has(const VsValues& v, int f) { return v.has & (1u << f); }

static std::string readFile(const char* path)
{
    FILE* f = fopen(path, "rb");
    assert(f && "run from the repository root");
    std::string s;
    char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}

static uint8_t parse(const NetSlotCfg& c, const std::string& json, NetExtra& v)
{
    return netParseJson(c, (const uint8_t*)json.data(), json.size(), v);
}

// The temperature of table entry idx is fresh: its value in the pool (value_read.h vrdRead(), the owner's window).
static bool tempFresh(int idx) { float v; uint32_t age; return vrdRead(rfTestEntry(idx).id, "temp", v, age); }

// ESPHome over REST: a recorded-style event stream of the web server (/events) - a ping with the device's config first, then the
// state of every entity, a log line; ids in the new form (2026.8+), with name_id (2026.1.3 .. 2026.8) and the old object_id form.
static void testEspEvents()
{
    char k[VP_KEY_LEN];
    bool bin = true;
    assert(netEspEntityKey("sensor/PM 2.5", k, bin) && !strcmp(k, "pm_2_5") && !bin);
    assert(netEspEntityKey("sensor-pm_2_5", k, bin) && !strcmp(k, "pm_2_5"));               // the same name as before 2026.8 / over MQTT
    assert(netEspEntityKey("binary_sensor/Fan running", k, bin) && !strcmp(k, "fan_running") && bin);
    assert(netEspEntityKey("binary_sensor-fan_running", k, bin) && bin);
    assert(netEspEntityKey("sensor/Garage/Temperature", k, bin) && !strcmp(k, "garage_temperature"));   // a sub-device
    assert(!netEspEntityKey("text_sensor/Version", k, bin) && !netEspEntityKey("switch/Relay", k, bin) && !netEspEntityKey("sensor/", k, bin));
    assert(!netEspEntityKey(nullptr, k, bin));

    const std::string stream =
        "retry: 30000\r\n"
        "id: 1\r\nevent: ping\r\ndata: {\"title\":\"esp-feinstaub\",\"comment\":\"\",\"ota\":true,\"log\":true,\"lang\":\"en\"}\r\n\r\n"
        "event: state\r\ndata: {\"id\":\"sensor/PM 2.5\",\"value\":12.3,\"state\":\"12.3 \xC2\xB5g/m\xC2\xB3\"}\r\n\r\n"
        "event: state\ndata: {\"id\":\"sensor-pm_10\",\"name_id\":\"sensor/PM 10\",\"value\":20,\"state\":\"20 \xC2\xB5g/m\xC2\xB3\"}\n\n"
        "event: state\rdata: {\"id\":\"sensor-temperature\",\"value\":-4.25,\"state\":\"-4.2 \xC2\xB0" "C\"}\r\r"
        ": a comment line\r\n"
        "event: state\r\ndata: {\"id\":\"binary_sensor/Fan running\",\"value\":true,\"state\":\"ON\"}\r\n\r\n"
        "event: state\r\ndata: {\"id\":\"binary_sensor/Door\",\"value\":false,\"state\":\"OFF\"}\r\n\r\n"
        "event: state\r\ndata: {\"id\":\"sensor/Humidity\",\"value\":NaN,\"state\":\"NA\"}\r\n\r\n"            // no reading
        "event: state\r\ndata: {\"id\":\"sensor/Pressure\",\"state\":\"NA\"}\r\n\r\n"                          // no value field
        "event: state\r\ndata: {\"id\":\"text_sensor/Version\",\"value\":\"2026.12.2\",\"state\":\"2026.12.2\"}\r\n\r\n"
        "event: state\r\ndata: {\"id\":\"switch/Relay\",\"value\":true,\"state\":\"ON\"}\r\n\r\n"
        "event: log\r\ndata: [D][sensor:094]: 'PM 2.5': Sending state 12.30000\r\n\r\n"
        "event: state\r\ndata: {\"id\":\"sensor/CO2\",\r\ndata: \"value\":415}\r\n\r\n";                       // data over two lines
    for (size_t step : { stream.size(), (size_t)1, (size_t)7, (size_t)64 }) {
        NetExtra x;
        NetEspEvents ev(x);
        for (size_t off = 0; off < stream.size(); off += step) ev.feed(stream.data() + off, std::min(step, stream.size() - off));
        assert(ev.states() == 6 && ev.events() == 12);
        auto val = [&](const char* key, float want) {
            for (int i = 0; i < x.n; i++) if (!strcmp(x.e[i].key, key)) return std::fabs(x.e[i].v - want) < 1e-4f;
            return false;
        };
        assert(x.n == 6 && val("pm_2_5", 12.3f) && val("pm_10", 20.0f) && val("temperature", -4.25f) && val("fan_running", 1.0f) &&
               val("door", 0.0f) && val("co2", 415.0f));
    }
    // a data line longer than the buffer is dropped with its event, the next one is taken
    {
        NetExtra x;
        NetEspEvents ev(x);
        std::string big = "event: state\ndata: {\"id\":\"sensor/A\",\"value\":1,\"state\":\"" + std::string(700, 'x') + "\"}\n\n" +
                          "event: state\ndata: {\"id\":\"sensor/B\",\"value\":2}\n\n";
        ev.feed(big.data(), big.size());
        assert(ev.states() == 1 && x.n == 1 && !strcmp(x.e[0].key, "b"));
    }
    // an unfinished event (the connection closed mid-way) is not taken
    {
        NetExtra x;
        NetEspEvents ev(x);
        const char* part = "event: state\ndata: {\"id\":\"sensor/A\",\"value\":1}\n";
        ev.feed(part, strlen(part));
        assert(ev.states() == 0 && x.n == 0);
    }
}

int main()
{
    // ---- ID namespace: E1000001 .. E1000004, no radio family there ----
    static_assert((NET_ID_BASE >> 24) == 0xE1, "network sensor IDs: family byte E1");
    assert(netSensorId(0) == 0xE1000001UL && netSensorId(3) == 0xE1000004UL);
    for (int i = 0; i < NET_SLOTS; i++) assert(netSlotOfId(netSensorId(i)) == i);
    assert(netSlotOfId(0xE1000000UL) == -1 && netSlotOfId(0xE1000005UL) == -1 && netSlotOfId(0xE1010001UL) == -1);
    uint32_t eco;
    assert(!rfEcowittId(netSensorId(0), eco));                           // not a Fine Offset family
    const uint32_t radio[] = { 0x900181A2UL, 0x3000020FUL, 0x25000042UL, RF_ID_DAVIS | 1, rfItPlusId(true, 5, true),
                               rfItPlusId(false, 0x45, false), 0x0000A1F3UL, 0x000000FFUL };
    for (uint32_t id : radio) assert(netSlotOfId(id) == -1);
    assert(rfIsNetProto(RF_PROTO_MQTT) && rfIsNetProto(RF_PROTO_REST) && !rfIsNetProto(RF_PROTO_FINEOFFSET) && !rfIsNetProto(RF_PROTO_DAVIS));
    assert(!rfProtoValid(RF_PROTO_MQTT) && !rfProtoValid(RF_PROTO_REST));   // never a receiver setting
    assert(!strcmp(rfProtoName(RF_PROTO_MQTT), "MQTT") && !strcmp(rfProtoName(RF_PROTO_REST), "REST"));
    assert(rfIsNetProto(RF_PROTO_TTN) && !rfProtoValid(RF_PROTO_TTN) && !strcmp(rfProtoName(RF_PROTO_TTN), "TTN"));

    // ---- plain payloads ----
    float x = 0;
    assert(netParseNumber(" 21.5\r\n", 7, x) && near(x, 21.5f));
    assert(netParseNumber("-3", 2, x) && near(x, -3.0f));
    assert(netParseNumber("1e3", 3, x) && near(x, 1000.0f));
    assert(!netParseNumber("", 0, x) && !netParseNumber("  ", 2, x));
    assert(!netParseNumber("21.5 C", 6, x) && !netParseNumber("abc", 3, x) && !netParseNumber("nan", 3, x) && !netParseNumber("inf", 3, x));
    assert(!netParseNumber("{\"t\":1}", 7, x));

    // ---- topics: JSON / UWN subscribe to their topic, plain to <prefix>/+ ----
    NetSlotCfg cfg[NET_SLOTS];
    cfg[0].type = NET_MQTT; cfg[0].format = NET_FMT_UWN;   strcpy(cfg[0].addr, "rannungen/data");
    cfg[1].type = NET_MQTT; cfg[1].format = NET_FMT_PLAIN; strcpy(cfg[1].addr, "esphome/garden/");
    cfg[2].type = NET_REST; strcpy(cfg[2].addr, "http://192.168.1.5/api/data");
    cfg[3].type = NET_MQTT; cfg[3].format = NET_FMT_PLAIN; strcpy(cfg[3].addr, "esphome/bed");
    char t[200], key[VP_KEY_LEN];
    assert(netTopicOf(cfg[0], t, sizeof(t)) && !strcmp(t, "rannungen/data"));
    assert(netTopicOf(cfg[1], t, sizeof(t)) && !strcmp(t, "esphome/garden/+"));
    assert(netTopicOf(cfg[3], t, sizeof(t)) && !strcmp(t, "esphome/bed/+"));          // the slash is added
    assert(!netTopicOf(cfg[2], t, sizeof(t)));                                       // REST: no topic
    assert(!netTopicOf(cfg[1], t, 10) && !t[0]);                                      // too short
    assert(netMatchTopic(cfg, "rannungen/data", key) == 0 && !key[0]);
    assert(netMatchTopic(cfg, "esphome/garden/Temperature", key) == 1 && !strcmp(key, "temperature"));
    assert(netMatchTopic(cfg, "esphome/garden/soil-moisture", key) == 1 && !strcmp(key, "soil_moisture"));   // the key of vpMakeKey
    assert(netMatchTopic(cfg, "esphome/bed/humidity", key) == 3 && !strcmp(key, "humidity"));
    assert(netMatchTopic(cfg, "esphome/garden/a/b", key) == -1);                       // one level only
    assert(netMatchTopic(cfg, "esphome/garden/", key) == -1 && netMatchTopic(cfg, "esphome/gardenx/t", key) == -1);
    assert(netMatchTopic(cfg, "rannungen/data/x", key) == -1 && netMatchTopic(cfg, "http://192.168.1.5/api/data", key) == -1);
    // the address has no wildcard (the node adds the one of a plain slot): refused, never subscribed
    assert(netSlotTopicsValid(cfg[0]) && netSlotTopicsValid(cfg[1]) && netSlotTopicsValid(cfg[2]));
    NetSlotCfg wild = cfg[0]; strcpy(wild.addr, "rannungen/#");
    assert(!netSlotTopicsValid(wild) && !netTopicOf(wild, t, sizeof(t)));
    wild = cfg[1]; strcpy(wild.addr, "esphome/+/");
    assert(!netSlotTopicsValid(wild) && !netTopicOf(wild, t, sizeof(t)));
    wild = cfg[0]; wild.addr[0] = '\0';
    assert(!netSlotTopicsValid(wild));                                                 // a topic / prefix is needed
    cfg[0].type = NET_OFF;
    assert(netMatchTopic(cfg, "rannungen/data", key) == -1);                           // off: not matched

    // ---- ESPHome (MQTT component): <prefix>/sensor/<object_id>/state, binary_sensor, status ----
    {
        NetSlotCfg e[NET_SLOTS];
        e[0].type = NET_MQTT; e[0].format = NET_FMT_ESPHOME; strcpy(e[0].addr, "esp-ozon");
        e[1].type = NET_MQTT; e[1].format = NET_FMT_ESPHOME; strcpy(e[1].addr, "home/esp-garden/");   // a trailing slash is dropped
        e[2].type = NET_MQTT; e[2].format = NET_FMT_PLAIN;   strcpy(e[2].addr, "esp-ozonx");
        uint8_t kind = 0xFF;
        assert(netTopicOf(e[0], 0, t, sizeof(t)) && !strcmp(t, "esp-ozon/sensor/+/state"));
        assert(netTopicOf(e[0], 1, t, sizeof(t)) && !strcmp(t, "esp-ozon/binary_sensor/+/state"));
        assert(netTopicOf(e[0], 2, t, sizeof(t)) && !strcmp(t, "esp-ozon/status"));
        assert(!netTopicOf(e[0], 3, t, sizeof(t)) && !netTopicOf(e[0], -1, t, sizeof(t)));   // three topics
        assert(netTopicOf(e[1], 0, t, sizeof(t)) && !strcmp(t, "home/esp-garden/sensor/+/state"));
        assert(netTopicOf(e[0], t, sizeof(t)) && !strcmp(t, "esp-ozon/sensor/+/state"));      // the first one
        assert(!netTopicOf(e[0], 1, t, 20) && !t[0]);                                         // too short
        assert(!netTopicOf(cfg[0], 1, t, sizeof(t)) && !netTopicOf(cfg[1], 1, t, sizeof(t))); // JSON / plain: one topic
        assert(netMatchTopic(e, "esp-ozon/sensor/ozone_ppb/state", key, &kind) == 0 && !strcmp(key, "ozone_ppb") && kind == NET_TK_ESP_SENSOR);
        assert(netMatchTopic(e, "esp-ozon/sensor/MPU6050 Accel-X/state", key, &kind) == 0 && !strcmp(key, "mpu6050_accel_x"));   // vpMakeKey
        assert(netMatchTopic(e, "esp-ozon/binary_sensor/motion/state", key, &kind) == 0 && !strcmp(key, "motion") && kind == NET_TK_ESP_BINARY);
        assert(netMatchTopic(e, "esp-ozon/status", key, &kind) == 0 && !key[0] && kind == NET_TK_ESP_STATUS);
        assert(netMatchTopic(e, "home/esp-garden/sensor/soil/state", key, &kind) == 1 && !strcmp(key, "soil") && kind == NET_TK_ESP_SENSOR);
        assert(netMatchTopic(e, "esp-ozon/text_sensor/version/state", key) == -1);         // text: no values
        assert(netMatchTopic(e, "esp-ozon/switch/relay/state", key) == -1);
        assert(netMatchTopic(e, "esp-ozon/sensor/ozone/command", key) == -1);
        assert(netMatchTopic(e, "esp-ozon/sensor/a/b/state", key) == -1);                  // deeper levels
        assert(netMatchTopic(e, "esp-ozon/sensor//state", key) == -1 && netMatchTopic(e, "esp-ozon/sensor/x", key) == -1);
        assert(netMatchTopic(e, "esp-ozon/status/x", key) == -1 && netMatchTopic(e, "esp-ozon", key) == -1);
        assert(netMatchTopic(e, "other/sensor/ozone/state", key) == -1);                   // wrong prefix
        assert(netMatchTopic(e, "esp-ozonx/sensor/ozone/state", key) == -1);               // not a longer prefix (plain slot 3 wants one level)
        assert(netMatchTopic(e, "esp-ozonx/t", key, &kind) == 2 && kind == NET_TK_NUMBER); // plain
        assert(netMatchTopic(cfg, "rannungen/data", key, &kind) == -1);
        cfg[0].type = NET_MQTT;
        assert(netMatchTopic(cfg, "rannungen/data", key, &kind) == 0 && kind == NET_TK_MESSAGE);
        cfg[0].type = NET_OFF;
        // the address: a prefix without wildcards; MQTT only
        NetSlotCfg w = e[0];
        assert(netSlotTopicsValid(w));
        strcpy(w.addr, "esp/+"); assert(!netSlotTopicsValid(w) && !netTopicOf(w, 0, t, sizeof(t)));
        strcpy(w.addr, "/");     assert(!netSlotTopicsValid(w) && !netTopicOf(w, 0, t, sizeof(t)));
        w = e[0]; w.type = NET_REST; netSanitize(w);
        assert(w.format == NET_FMT_ESPHOME && netSlotTopicsValid(w));                       // ESPHome over REST too (its web server)
        w = e[0]; w.type = NET_REST; w.format = NET_FMT_PLAIN; netSanitize(w);
        assert(w.format == NET_FMT_JSON);                                                   // plain numbers only over MQTT
        w = e[0]; netSanitize(w);
        assert(w.format == NET_FMT_ESPHOME && !netFormatMqttOnly(NET_FMT_ESPHOME) && netFormatMqttOnly(NET_FMT_PLAIN) && !netFormatMqttOnly(NET_FMT_JSON));
        assert(netFormatPrefix(NET_FMT_ESPHOME) && netFormatPrefix(NET_FMT_PLAIN) && !netFormatPrefix(NET_FMT_UWN));
        assert(!strcmp(netFormatKey(NET_FMT_ESPHOME), "esphome"));
        static_assert(NET_FMT_JSON == 0 && NET_FMT_PLAIN == 1 && NET_FMT_UWN == 2 && NET_FMT_TTN == 3 && NET_FMT_ESPHOME == 4,
                      "stored format numbers stay");
        // payloads
        float y = -1;
        assert(netTopicPayload(NET_TK_ESP_SENSOR, "42.5", 4, y) == NET_PL_VALUE && near(y, 42.5f));
        assert(netTopicPayload(NET_TK_ESP_SENSOR, "-0.12\n", 6, y) == NET_PL_VALUE && near(y, -0.12f));
        assert(netTopicPayload(NET_TK_ESP_SENSOR, "nan", 3, y) == NET_PL_NONE);            // a sensor without a state: no value, no error
        assert(netTopicPayload(NET_TK_ESP_SENSOR, "NaN", 3, y) == NET_PL_NONE && netTopicPayload(NET_TK_ESP_SENSOR, "", 0, y) == NET_PL_NONE);
        assert(netTopicPayload(NET_TK_ESP_SENSOR, "abc", 3, y) == NET_PL_BAD && netTopicPayload(NET_TK_ESP_SENSOR, "ON", 2, y) == NET_PL_BAD);
        assert(netTopicPayload(NET_TK_ESP_BINARY, "ON", 2, y) == NET_PL_VALUE && y == 1.0f);
        assert(netTopicPayload(NET_TK_ESP_BINARY, "OFF", 3, y) == NET_PL_VALUE && y == 0.0f);
        assert(netTopicPayload(NET_TK_ESP_BINARY, "on", 2, y) == NET_PL_VALUE && y == 1.0f);
        assert(netTopicPayload(NET_TK_ESP_BINARY, "1", 1, y) == NET_PL_BAD && netTopicPayload(NET_TK_ESP_BINARY, "", 0, y) == NET_PL_NONE);
        assert(netTopicPayload(NET_TK_ESP_STATUS, "online", 6, y) == NET_PL_ONLINE);
        assert(netTopicPayload(NET_TK_ESP_STATUS, "offline", 7, y) == NET_PL_OFFLINE);
        assert(netTopicPayload(NET_TK_ESP_STATUS, "21.5", 4, y) == NET_PL_BAD);
        assert(netTopicPayload(NET_TK_NUMBER, "21.5", 4, y) == NET_PL_VALUE && near(y, 21.5f));
        assert(netTopicPayload(NET_TK_NUMBER, "nan", 3, y) == NET_PL_BAD);                 // plain: as before, an error
        assert(netTopicPayload(NET_TK_MESSAGE, "1", 1, y) == NET_PL_BAD);
    }

    // ---- JSON: every number is a value ----
    NetSlotCfg j;
    j.type = NET_MQTT;
    NetExtra v;
    assert(parse(j, "{\"main\":{\"temp\":12.5,\"humidity\":\"80\"},\"wind\":{\"speed\":3.2,\"deg\":270},"
                    "\"list\":[{\"p\":1},{\"p\":1001.5}],\"uv\":true,\"other\":[1,2,3],\"state\":\"ON\"}", v) == NET_ERR_NONE);
    assert(v.n == 8 && v.dropped == 0);                                                // text ("80", "ON") and true are no numbers
    const char* want[] = { "main_temp", "wind_speed", "wind_deg", "list_0_p", "list_1_p", "other_0", "other_1", "other_2" };
    for (int i = 0; i < 8; i++) assert(!strcmp(v.e[i].key, want[i]));
    assert(near(v.e[0].v, 12.5f) && near(v.e[4].v, 1001.5f));
    assert(parse(j, "{\"main\":{\"temp\":", v) == NET_ERR_JSON);
    assert(parse(j, "not json", v) == NET_ERR_JSON);
    assert(parse(j, "{\"foo\":\"x\"}", v) == NET_ERR_NO_VALUES && !v.n);
    assert(parse(j, "{\"main\":{\"temp\":{\"x\":1}}}", v) == NET_ERR_NONE && v.n == 1 && !strcmp(v.e[0].key, "main_temp_x"));
    {
        JsonDocument d;
        deserializeJson(d, "{\"a\":{\"b\":[0,{\"c\":\"-4.5\"}]}}");
        assert(netPath(d.as<JsonVariantConst>(), "a.b.1.c", x) && near(x, -4.5f));
        assert(!netPath(d.as<JsonVariantConst>(), "a.b.2.c", x) && !netPath(d.as<JsonVariantConst>(), "a.", x) &&
               !netPath(d.as<JsonVariantConst>(), "", x) && !netPath(d.as<JsonVariantConst>(), "a.b", x));
    }

    // ---- "Universal Weather Node": all values of the other node, in metric, with our own names (net_uwn.h) ----
    NetSlotCfg u;
    u.type = NET_MQTT; u.format = NET_FMT_UWN; strcpy(u.addr, "x/data");
    auto val = [](const NetExtra& e, const char* k, float& out) { for (int i = 0; i < e.n; i++) if (!strcmp(e.e[i].key, k)) { out = e.e[i].v; return true; } return false; };
    assert(parse(u, readFile("docs/api/examples/heltec-v4-wireless/data.json"), v) == NET_ERR_NONE);
    assert(v.dropped == 0 && v.n > 30);
    assert(val(v, "temp", x) && near(x, 18.34162f) && val(v, "hum", x) && near(x, 49.64927f) && val(v, "press", x) && near(x, 946.8036f));
    assert(val(v, "wind", x) && near(x, 14.19032f / 3.6f) && val(v, "gust", x) && near(x, 25.75831f / 3.6f) && val(v, "dir", x) && near(x, 289.0f));
    assert(val(v, "rain", x) && near(x, 0.0f));                                         // rainSinceStart: the key of 4.0.x
    assert(val(v, "rain_cycle", x));                                                    // the cycle's rain
    assert(val(v, "qnh", x) && near(x, 1011.9f, 20.0f) && val(v, "dew", x) && val(v, "feels", x) && val(v, "vpd", x) && val(v, "cloudbase", x) && val(v, "rain_1h", x) && val(v, "rain_24h", x) && val(v, "rain_event", x));
    assert(val(v, "rain_rate", x) && val(v, "cpu_temp", x));                            // a number without a station name: snake case
    assert(!val(v, "api_version", x) && !val(v, "apiversion", x) && !val(v, "next_cycle_in_sec", x));
    assert(val(v, "status_send_fail_count", x));                                        // nested: the path in snake case
    assert(val(v, "0000a1f3_temp", x) && val(v, "0000a1f3_hum", x) && val(v, "0000a1f3_wind", x) && val(v, "0000a1f3_rain", x) && val(v, "0000a1f3_rain1h", x));   // rfSensors[]: <ID>_<key>
    assert(val(v, "0000a1f3_rssi", x) && !val(v, "0000a1f3_slot", x) && !val(v, "0000a1f3_age_sec", x) && !val(v, "0000a1f3_type", x));
    assert(val(v, "0000002c_temp", x) && !val(v, "0000002c_wind", x));
    assert(!val(v, "warnings_frost", x));                                               // a boolean is no value
    for (int i = 0; i < v.n; i++) for (int k = i + 1; k < v.n; k++) assert(strcmp(v.e[i].key, v.e[k].key));   // unique
    assert(parse(u, readFile("docs/api/examples/pcb-v2-imperial/data.json"), v) == NET_ERR_NONE);   // F, mph, in, inHg
    assert(val(v, "temp", x) && near(x, (65.00186f - 32.0f) / 1.8f) && val(v, "press", x) && near(x, 27.95938f * 33.8639f, 0.05f));
    assert(val(v, "wind", x) && near(x, 9.20782f / 2.23694f) && val(v, "rain", x) && near(x, 0.527559f * 25.4f));
    assert(val(v, "temp_trend", x) && near(x, 0.0f, 50.0f) && val(v, "ptend3h", x) && val(v, "wind_run_today", x));
    assert(parse(u, readFile("docs/api/examples/bresser-7in1-bme280/data.json"), v) == NET_ERR_NONE);   // m/s: as it is
    assert(val(v, "uv", x) && near(x, 4.1f) && val(v, "lux", x) && near(x, 49902.0f, 1.0f) && val(v, "rain", x) && near(x, 16.99999f));
    assert(val(v, "39582376_uv", x) && val(v, "39582376_lux", x) && val(v, "39582376_rain_today", x));
    assert(parse(u, "{\"apiVersion\":1,\"status\":{}}", v) == NET_ERR_NO_VALUES);
    assert(parse(u, "{\"temp\":1,\"tempUnit\":\"F\",\"junk\":2,\"davis\":{\"packets\":5},\"alarms\":[1]}", v) == NET_ERR_NONE && v.n == 2 && val(v, "temp", x) && near(x, (1.0f - 32.0f) / 1.8f) && val(v, "junk", x));
    {   // the meaning of the keys: the fixed keys, the station rows, a sensor's keys
        uint8_t q, k;
        assert(netUwnMeta("temp", q, k) && q == VQ_TEMPERATURE && netUwnMeta("rain", q, k) && q == VQ_PRECIPITATION && k == VKIND_COUNTER);
        assert(netUwnMeta("rain_cycle", q, k) && q == VQ_PRECIPITATION && netUwnMeta("rain_1h", q, k) && q == VQ_PRECIPITATION && netUwnMeta("dew", q, k) && q == VQ_TEMPERATURE);
        assert(netUwnMeta("cloudbase", q, k) && q == VQ_DISTANCE && netUwnMeta("vpd", q, k) && q == VQ_VPD);
        assert(netUwnMeta("garten_hum", q, k) && q == VQ_HUMIDITY && netUwnMeta("garten_wind", q, k) && q == VQ_WIND_SPEED && k == VKIND_WIND_SPEED);
        assert(netUwnMeta("garten_rain_today", q, k) && q == VQ_PRECIPITATION && netUwnMeta("garten_rain1h", q, k) && q == VQ_PRECIPITATION);
        assert(netUwnMeta("cpu_temp", q, k) && q == VQ_TEMPERATURE && !netUwnMeta("status_send_fail_count", q, k));   // the CPU's temperature ends in _temp
        char kk[VP_KEY_LEN];
        assert(netUwnTopKey("humidityPct", kk) && !strcmp(kk, "hum") && netUwnTopKey("windSpeed10min", kk) && !strcmp(kk, "wind_10m") && netUwnTopKey("rainSinceStart", kk) && !strcmp(kk, "rain"));
        assert(netUwnTopKey("cpuTemp", kk) && !strcmp(kk, "cpu_temp") && !netUwnTopKey("apiVersion", kk) && !netUwnTopKey("", kk));
        assert(netUwnSensorKey("garten", "windSpeed", kk) && !strcmp(kk, "garten_wind") && netUwnSensorKey("garten", "soilMoisturePct", kk) && !strcmp(kk, "garten_moist"));
        assert(netUwnPathKey("status.sendFailCount", kk) && !strcmp(kk, "status_send_fail_count") && netUwnPathKey("ds18b20.0", kk) && !strcmp(kk, "ds18b20_0"));
    }

    // ---- REST replies ----
    {
        JsonDocument d;
        DeserializationError ok = deserializeJson(d, "{\"temp\":5,\"tempUnit\":\"C\"}");
        NetSlotCfg r = u;
        r.type = NET_REST;
        assert(netRestResult(r, 200, ok, d.as<JsonVariantConst>(), v) == NET_ERR_NONE && val(v, "temp", x) && near(x, 5.0f));
        assert(netRestResult(r, 404, ok, d.as<JsonVariantConst>(), v) == NET_ERR_HTTP && !v.n);
        assert(netRestResult(r, -1, ok, d.as<JsonVariantConst>(), v) == NET_ERR_HTTP);   // connection refused / timeout
        assert(netRestResult(r, 200, DeserializationError::InvalidInput, d.as<JsonVariantConst>(), v) == NET_ERR_JSON);
        JsonDocument e;
        deserializeJson(e, "[1,2]");
        assert(netRestResult(r, 200, DeserializationError::Ok, e.as<JsonVariantConst>(), v) == NET_ERR_NO_VALUES);
        JsonDocument filter;
        netFilter(j, filter);                         // every number is a value, nothing is filtered out
        assert(filter.as<bool>() == true);
        netFilter(u, filter);
        assert(filter.as<bool>() == true);
    }

    // ---- every number of a JSON message is a value (value pool) ----
    {
        JsonDocument d;
        deserializeJson(d, "{\"temperature\":7,\"Soil.Moisture\":4.5,\"battery\":100,\"occupancy\":true,\"state\":\"ON\","
                           "\"weather\":{\"temp\":12.5,\"pm2.5\":9,\"pm2_5\":8},\"list\":[{\"p\":1000.5},{\"p\":2}]}");
        NetExtra x2;
        netCollect(d.as<JsonVariantConst>(), x2);
        // document order; bool and text are no values; a nested path flattened; a clash after flattening gets a suffix
        const char* want2[] = { "temperature", "soil_moisture", "battery", "weather_temp", "weather_pm2_5", "weather_pm2_5_2", "list_0_p", "list_1_p" };
        assert(x2.n == 8 && x2.dropped == 0);
        for (int i = 0; i < 8; i++) assert(!strcmp(x2.e[i].key, want2[i]));
        assert(near(x2.e[1].v, 4.5f) && near(x2.e[6].v, 1000.5f));
        // too many: the first NET_VALUES_MAX, the rest counted
        std::string big = "{";
        for (int i = 0; i < NET_VALUES_MAX + 4; i++) big += std::string(i ? "," : "") + "\"k" + std::to_string(i) + "\":" + std::to_string(i);
        big += "}";
        JsonDocument bd;
        deserializeJson(bd, big);
        netCollect(bd.as<JsonVariantConst>(), x2);
        assert(x2.n == NET_VALUES_MAX && x2.dropped == 4 && !strcmp(x2.e[NET_VALUES_MAX - 1].key, "k127"));
        // a bare number / array of text: nothing
        JsonDocument e;
        deserializeJson(e, "[\"a\",\"b\"]");
        netCollect(e.as<JsonVariantConst>(), x2);
        assert(x2.n == 0);
        // the container: add replaces a value of the same key; a capacity of 1
        NetExtra one(1);
        assert(one.add("a", 1.0f) && one.add("a", 2.0f) && one.n == 1 && near(one.e[0].v, 2.0f) && !one.add("b", 3.0f) && one.dropped == 1 && !one.add("", 1.0f));
    }

    // ---- TTN: the decoded uplink into the table's form; wind needs the mean speed ----
    RfValues rv;
    VsValues in;
    in.has = 1u << VF_GUST; in.v[VF_GUST] = 9.0f;
    assert(!netToRfValues(in, rv));                         // a gust alone is not a wind
    in.has = (1u << VF_WIND) | (1u << VF_HUM); in.v[VF_WIND] = 4.0f; in.v[VF_HUM] = 104.6f;
    assert(netToRfValues(in, rv) && (rv.ok & RF_VAL_WIND) && (rv.ok & RF_VAL_HUM));
    assert(near(rv.windAvgMs, 4.0f) && near(rv.windGustMs, 4.0f) && near(rv.windDirDeg, 0.0f) && rv.humidity == 100);   // nothing else known: gust = mean
    in.has = (1u << VF_WIND) | (1u << VF_GUST) | (1u << VF_DIR); in.v[VF_WIND] = 8.0f; in.v[VF_GUST] = 15.0f; in.v[VF_DIR] = -90.0f;
    assert(netToRfValues(in, rv) && near(rv.windGustMs, 15.0f) && near(rv.windDirDeg, 270.0f));
    in.has = 1u << VF_TEMP; in.v[VF_TEMP] = NAN;
    assert(!netToRfValues(in, rv));

    // ---- the table: protocol label, ★ binding, staleness ----
    gCfg.rfEn = RF_RADIO_OFF;
    for (int i = 0; i < NET_SLOTS; i++) gCfg.net[i] = NetSlotCfg();
    assert(!rfTableOn());
    gCfg.net[0].type = NET_MQTT; gCfg.net[0].format = NET_FMT_UWN; strcpy(gCfg.net[0].addr, "rannungen/data");
    gCfg.net[0].freshMin = 10;
    gCfg.net[1].type = NET_REST; gCfg.net[1].freshMin = 2;
    assert(rfTableOn());                                   // network sensors alone: the table is in use
    hostNow = 1000000;
    RfValues a;
    a.ok = RF_VAL_TEMP | RF_VAL_RAIN; a.tempC = 21.0f; a.rainTotalMm = 3.0f;
    assert(netApply(0, NET_MQTT, a, hostNow));
    int idx = -1;
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (rfTestEntry(i).used && rfTestEntry(i).id == netSensorId(0)) idx = i;
    assert(idx >= 0 && rfTestEntry(idx).proto == RF_PROTO_MQTT && rfTestEntry(idx).rssi == 0.0f && rfTestEntry(idx).hasTemp);
    assert(rfFreshMs(rfTestEntry(idx)) == 600000UL);       // the slot's window, not the radio's 5 min
    assert(tempFresh(idx));
    hostNow += 400000;                                     // 6.7 min: a radio sensor would be stale, this one not
    rfExpireValues(hostNow);
    assert(tempFresh(idx) && !(rfTestEntry(idx).staleMask & RF_VAL_TEMP));
    hostNow += 201000;                                     // > 10 min without a message (VPN down)
    rfExpireValues(hostNow);
    assert(!tempFresh(idx) && (rfTestEntry(idx).staleMask & RF_VAL_TEMP) && (rfTestEntry(idx).staleMask & RF_VAL_ANY));
    assert(!rfSensorFresh(rfTestEntry(idx)));
    a.rainTotalMm = 3.5f;
    assert(netApply(0, NET_MQTT, a, hostNow));             // back: fresh again
    assert(tempFresh(idx) && !(rfTestEntry(idx).staleMask & RF_VAL_ANY));
    {   // pool values: JSON / plain / UWN slots write the pool only (no radio table entry); keys update; the dropped count is kept
        vpClearAll();
        NetExtra x;
        strcpy(x.e[0].key, "soil_moisture"); x.e[0].v = 4.0f;
        strcpy(x.e[1].key, "battery"); x.e[1].v = 100.0f;
        x.n = 2; x.dropped = 3;
        RfValues none;
        assert(netApply(1, NET_REST, none, hostNow, nullptr, &x));
        int ri = -1;
        for (int i = 0; i < RF_MAX_SENSORS; i++) if (rfTestEntry(i).used && rfTestEntry(i).id == netSensorId(1)) ri = i;
        assert(ri < 0 && gNetStatus[1].valuesDropped == 3);   // values only: no entry in the radio table
        VpSample ps;
        const int sl = vpFind(netSensorId(1), "soil_moisture");
        assert(sl >= 0 && vpRead(sl, ps) && ps.v == 4.0f && ps.atMs == (uint32_t)hostNow);
        assert(vpFind(netSensorId(0), "soil_moisture") == -1);          // keyed by the sensor
        x.e[0].v = 5.0f; x.dropped = 0;
        assert(netApply(1, NET_REST, none, hostNow + 1, nullptr, &x) && vpRead(sl, ps) && ps.v == 5.0f && gNetStatus[1].valuesDropped == 0);
        assert(!netApply(1, NET_REST, none, hostNow, nullptr, nullptr));   // nothing at all: not a packet
        {   // ESPHome "nan" (NAN in the message): that value has no number now - not the last one, the slot stays listed
            NetExtra nn(1);
            assert(nn.add("soil_moisture", NAN));
            assert(netApply(1, NET_REST, none, hostNow + 2, nullptr, &nn) && vpRead(sl, ps) && !ps.has && ps.atMs == (uint32_t)hostNow + 2);
            assert(vpFind(netSensorId(1), "battery") >= 0 && vpRead(vpFind(netSensorId(1), "battery"), ps) && ps.has);   // the others stay
        }
        // names: "<custom ID>.<key>" (custom ID or stored internal ID) resolves to the sensor's table ID, the pool is keyed by it
        const int li = lsAdd(lsTestTable(), netSensorId(1), "Pflanze", [] () -> uint32_t { return 0x5A5A5Au; });
        assert(li >= 0 && lsSetCustomId(lsTestTable(), li, "pflanze1"));
        auto ownerOf = [](const char* name, const char* key, const char* view) {   // names.h: the owner and the key of a name
            NameRef r;
            bool ok = false;
            lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(name, t, r); });
            return ok && r.kind == NK_VALUE && !strcmp(r.key, key) && !strcmp(r.view, view) ? r.owner : 0u;
        };
        assert(ownerOf("pflanze1.soil_moisture", "soil_moisture", "") == netSensorId(1));
        char stored[48];
        snprintf(stored, sizeof stored, "@%s.soil_moisture", lsTestTable().s[li].internalId);
        assert(ownerOf(stored, "soil_moisture", "") == netSensorId(1));
        assert(ownerOf("pflanze1.rain.today", "rain", "today") == netSensorId(1));   // a view
        assert(ownerOf("pflanze1_temp", "temp", "") == 0);                           // the older form is no name (names.h: only the rewrite reads it)
        assert(ownerOf("nobody.soil_moisture", "soil_moisture", "") == 0);
        lsRemove(lsTestTable(), li);
    }
    assert(netApply(1, NET_REST, a, hostNow));
    int ridx = -1;
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (rfTestEntry(i).used && rfTestEntry(i).id == netSensorId(1)) ridx = i;
    assert(ridx >= 0 && rfTestEntry(ridx).proto == RF_PROTO_REST && rfFreshMs(rfTestEntry(ridx)) == 120000UL);
    assert(!rfSameKind(rfTestEntry(idx), rfTestEntry(ridx)) && !rfSameKind(rfTestEntry(idx), rfTestEntry(idx)));   // no battery change offers
    // a ★ network sensor, then "only my sensors": still taken; hidden: not
    assert(rfSetState(netSensorId(0), RF_STATE_MINE) && rfStateOf(netSensorId(0)) == RF_STATE_MINE);
    gCfg.rfOnlyMine = 1;
    assert(netApply(0, NET_MQTT, a, hostNow));
    assert(!netApply(2, NET_MQTT, a, hostNow));            // not ★ while only the ★ ones are accepted
    gCfg.rfOnlyMine = 0;
    assert(rfSetState(netSensorId(3), RF_STATE_HIDDEN));
    assert(!netApply(3, NET_MQTT, a, hostNow));
    RfValues none;
    assert(!netApply(0, NET_MQTT, none, hostNow) && !netApply(-1, NET_MQTT, a, hostNow) && !netApply(NET_SLOTS, NET_MQTT, a, hostNow));

    // ---- sanitizing a loaded / restored slot ----
    NetSlotCfg s;
    s.type = 9; s.format = 7; s.freshMin = 0; s.pollSec = 5;
    memset(s.addr, 'x', sizeof(s.addr));
    netSanitize(s);
    assert(s.type == NET_OFF && s.format == NET_FMT_JSON && s.freshMin == NET_FRESH_MIN_DEFAULT && s.pollSec == NET_POLL_SEC_DEFAULT);
    assert(strlen(s.addr) == NET_ADDR_LEN - 1);
    s.type = NET_REST; s.format = NET_FMT_PLAIN;
    netSanitize(s);
    assert(s.format == NET_FMT_JSON);                      // plain numbers only over MQTT
    assert(netFreshMs(s) == 600000UL);


    // ---- The Things Network (Storage Integration) ----
    {
        NetSlotCfg t1;
        t1.type = NET_REST; t1.format = NET_FMT_TTN; t1.ttn.cluster = NET_TTN_NAM1;
        strcpy(t1.ttn.app, "garten-wetter"); strcpy(t1.ttn.dev, "uwn-1");
        strcpy(t1.ttn.apiKey, "NNSXS.ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ABC.0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ABCDEF");
        assert(strlen(t1.ttn.apiKey) == 98);
        netSanitize(t1);
        assert(netTtnCfgValid(t1) && t1.ttn.cluster == NET_TTN_NAM1 && !strcmp(t1.ttn.dev, "uwn-1"));
        assert(!strcmp(netFormatKey(NET_FMT_TTN), "ttn") && !strcmp(netTtnHost(NET_TTN_AU1), "au1.cloud.thethings.network"));
        // sanitizing: an over-long / unterminated string and a bad cluster; TTN needs REST
        NetSlotCfg bad = t1;
        memset(bad.ttn.apiKey, 'k', sizeof(bad.ttn.apiKey)); memset(bad.ttn.app, 'a', sizeof(bad.ttn.app)); bad.ttn.cluster = 9;
        netSanitize(bad);
        assert(strlen(bad.ttn.apiKey) == NET_TTN_KEY_LEN && strlen(bad.ttn.app) == NET_TTN_ID_LEN && bad.ttn.cluster == NET_TTN_EU1);
        bad = t1; bad.type = NET_MQTT;
        netSanitize(bad);
        assert(bad.format == NET_FMT_JSON && !bad.ttn.app[0] && !bad.ttn.apiKey[0] && !netTtnCfgValid(bad));   // TTN is a REST source: its settings are gone
        bad = t1; bad.type = NET_OFF;
        netSanitize(bad);
        assert(bad.format == NET_FMT_TTN && !strcmp(bad.ttn.app, "garten-wetter"));    // switched off: kept
        // validation
        assert(netTtnIdValid("a") && netTtnIdValid("my-app-01") && netTtnIdValid(std::string(36, 'a').c_str()));
        assert(!netTtnIdValid("") && !netTtnIdValid("My-App") && !netTtnIdValid("-a") && !netTtnIdValid("a-") && !netTtnIdValid("a_b") &&
               !netTtnIdValid("a b") && !netTtnIdValid("a/b") && !netTtnIdValid(std::string(37, 'a').c_str()));
        assert(netTtnKeyValid("NNSXS.AAAA.BBBB") && !netTtnKeyValid("") && !netTtnKeyValid("a b") && !netTtnKeyValid("a\r\nb") && !netTtnKeyValid("k\xC3\xA4"));
        assert(!netTtnKeyValid(std::string(NET_TTN_KEY_LEN + 1, 'k').c_str()) && netTtnKeyValid(std::string(NET_TTN_KEY_LEN, 'k').c_str()));

        // the request
        char url[420];
        assert(netTtnUrl(t1, "", url, sizeof(url)));
        assert(!strcmp(url, "https://nam1.cloud.thethings.network/api/v3/as/applications/garten-wetter/devices/uwn-1/packages/storage/uplink_message"
                            "?limit=1&order=-received_at&field_mask=up.uplink_message.decoded_payload,up.uplink_message.rx_metadata"));
        assert(netTtnUrl(t1, "2026-11-30T18:05:49.868680817Z", url, sizeof(url)));
        assert(strstr(url, "?limit=1&order=-received_at&after=2026-11-30T18:05:49.868680817Z&field_mask=up.uplink_message.decoded_payload"));
        assert(!strstr(url, "NNSXS"));                                              // the key never goes into the URL
        assert(!netTtnUrl(t1, "x&y=1", url, sizeof(url)) && !url[0]);              // after is a timestamp, nothing else
        char tiny[40];
        assert(!netTtnUrl(t1, "", tiny, sizeof(tiny)));
        NetSlotCfg badIds = t1; strcpy(badIds.ttn.app, "A/../B");
        assert(!netTtnUrl(badIds, "", url, sizeof(url)));
        badIds = t1; badIds.format = NET_FMT_UWN;
        assert(!netTtnUrl(badIds, "", url, sizeof(url)));

        // RFC 3339 -> epoch, age
        int64_t e = -1;
        assert(netRfc3339Epoch("2026-11-30T18:05:49.868680817Z", e) && e == 1796061949);
        assert(netRfc3339Epoch("1970-01-01T00:00:00Z", e) && e == 0);
        assert(netRfc3339Epoch("2024-02-29T23:59:59.5Z", e) && e == 1709251199);   // leap day
        assert(netRfc3339Epoch("2026-03-01T00:00:00Z", e) && e == 1772323200);
        assert(!netRfc3339Epoch("2026-11-30T18:05:49", e) && !netRfc3339Epoch("2026-11-30 18:05:49Z", e) && !netRfc3339Epoch("2026-11-30T18:05:49.Z", e) &&
               !netRfc3339Epoch("2026-13-30T18:05:49Z", e) && !netRfc3339Epoch("2026-11-30T25:05:49Z", e) && !netRfc3339Epoch("2026-11-30T18:05:49+01:00", e) &&
               !netRfc3339Epoch("", e) && !netRfc3339Epoch(nullptr, e) && !netRfc3339Epoch("2026-11-30T18:05:49ZZ", e));
        assert(netTtnAgeSec(1000, 940) == 60 && netTtnAgeSec(1000, 1000) == 0 && netTtnAgeSec(1000, 1030) == 0);   // a clock a little behind: 0, never negative

        // a realistic reply line (field_mask: decoded_payload + rx_metadata; received_at always there)
        const std::string line =
            "{\"result\":{\"end_device_ids\":{\"device_id\":\"uwn-1\",\"application_ids\":{\"application_id\":\"garten-wetter\"}},"
            "\"received_at\":\"2026-11-30T18:05:49.868680817Z\",\"uplink_message\":{\"f_cnt\":812,"
            "\"decoded_payload\":{\"bme280_temperature_c\":4.2,\"bme280_humidity_pct\":81.5,\"bme280_pressure_abs_hpa\":912.34,"
            "\"wind_speed_avg\":5.4,\"wind_gust\":9.72,\"wind_direction_deg\":225,\"rain_since_start_mm\":12.345,\"uv_index\":0.3,\"light_lux\":1500,"
            "\"battery_v\":4.01,\"wireless_battery_low\":true,\"sources\":{\"wind\":\"board\"},"
            "\"status\":{\"bme280_present\":true,\"temperature_unit\":\"C\",\"wind_speed_unit\":\"km/h\",\"rain_unit\":\"mm\",\"pressure_unit\":\"hPa\"}},"
            "\"rx_metadata\":[{\"gateway_ids\":{\"gateway_id\":\"gw-a\"},\"rssi\":-97,\"channel_rssi\":-97,\"snr\":6.5},"
            "{\"gateway_ids\":{\"gateway_id\":\"gw-b\"},\"rssi\":-84,\"channel_rssi\":-84,\"snr\":9.25},{\"gateway_ids\":{\"gateway_id\":\"gw-c\"}}],"
            "\"settings\":{\"data_rate\":{\"lora\":{\"bandwidth\":125000,\"spreading_factor\":7}}}}}}\n";
        JsonDocument filter, doc;
        netTtnFilter(filter, true);
        assert(!deserializeJson(doc, line, DeserializationOption::Filter(filter)));
        assert(doc["result"]["uplink_message"]["f_cnt"].isNull() && doc["result"]["end_device_ids"].isNull());   // only what is read stays
        assert(doc["result"]["uplink_message"]["rx_metadata"][0]["gateway_ids"].isNull());
        VsValues tv;
        NetTtnUplink up;
        assert(netTtnExtract(doc["result"].as<JsonVariantConst>(), tv, up) == NET_ERR_NONE);
        assert(!strcmp(up.receivedAt, "2026-11-30T18:05:49.868680817Z") && up.epoch == 1796061949);
        assert(near(tv.v[VF_TEMP], 4.2f) && near(tv.v[VF_HUM], 81.5f) && near(tv.v[VF_PRESS], 912.34f) && near(tv.v[VF_DIR], 225.0f));
        assert(near(tv.v[VF_WIND], 5.4f / 3.6f) && near(tv.v[VF_GUST], 9.72f / 3.6f));                  // km/h -> m/s
        assert(near(tv.v[VF_RAIN], 12.345f) && near(tv.v[VF_UV], 0.3f) && near(tv.v[VF_LUX], 1500.0f));
        assert(tv.has == ((1u << VF_COUNT) - 1));
        assert(up.hasSignal && near(up.rssi, -84.0f) && near(up.snr, 9.25f) && up.gateways == 3);       // best gateway, its SNR; one without metadata
        assert(up.hasBattery && !up.batteryOk);

        // MQTT: the same uplink without the storage wrapper, through the shared extraction; the filter has no "result"
        {
            const std::string msg =
                "{\"end_device_ids\":{\"device_id\":\"uwn-1\"},\"received_at\":\"2026-11-30T18:05:49.868680817Z\",\"uplink_message\":{\"f_cnt\":812,"
                "\"decoded_payload\":{\"bme280_temperature_c\":4.2,\"wind_speed_avg\":5.4,\"wireless_battery_low\":true,"
                "\"status\":{\"temperature_unit\":\"C\",\"wind_speed_unit\":\"km/h\"}},"
                "\"rx_metadata\":[{\"gateway_ids\":{},\"rssi\":-97,\"snr\":6.5},{\"rssi\":-84,\"snr\":9.25}],\"settings\":{}}}";
            JsonDocument mf, md;
            netTtnFilter(mf, false);
            assert(!deserializeJson(md, msg.data(), msg.size(), DeserializationOption::Filter(mf)));
            assert(md["end_device_ids"].isNull() && md["uplink_message"]["f_cnt"].isNull());
            VsValues mv;
            NetTtnUplink mu;
            assert(netTtnExtract(md.as<JsonVariantConst>(), mv, mu) == NET_ERR_NONE);
            assert(!strcmp(mu.receivedAt, "2026-11-30T18:05:49.868680817Z") && near(mv.v[VF_TEMP], 4.2f) && near(mv.v[VF_WIND], 5.4f / 3.6f));
            assert(mu.hasSignal && near(mu.rssi, -84.0f) && near(mu.snr, 9.25f) && mu.gateways == 2 && mu.hasBattery && !mu.batteryOk);
            // the REST line and the MQTT message give the same result
            assert(near(mv.v[VF_TEMP], tv.v[VF_TEMP]) && !strcmp(mu.receivedAt, up.receivedAt));
            // the wrapped line is not an uplink for the MQTT path
            assert(netTtnExtract(doc.as<JsonVariantConst>(), mv, mu) == NET_ERR_JSON);
        }
        // received_at order: newer accepted, the same or older ignored (fraction digits count)
        assert(netRfc3339Cmp("2026-11-30T18:05:50Z", "2026-11-30T18:05:49.868680817Z") == 1);
        assert(netRfc3339Cmp("2026-11-30T18:05:49.868680817Z", "2026-11-30T18:05:49.868680817Z") == 0);
        assert(netRfc3339Cmp("2026-11-30T18:05:49.868680816Z", "2026-11-30T18:05:49.868680817Z") == -1);
        assert(netRfc3339Cmp("2026-11-30T18:05:49Z", "2026-11-30T18:05:49.000Z") == 0);
        assert(netRfc3339Cmp("2026-11-30T18:05:49.5Z", "2026-11-30T18:05:49Z") == 1);
        assert(netRfc3339Cmp("2026-11-30T18:05:48.999Z", "2026-11-30T18:05:49Z") == -1);
        assert(netRfc3339Cmp("2026-12-01T00:00:00Z", "2026-11-30T23:59:59.9Z") == 1 && netRfc3339Cmp("", "2026-11-30T18:05:49Z") == 2);
        // topic, user name, backoff, error mapping
        {
            char b[96];
            assert(netTtnMqttUser(t1, b, sizeof(b)) && !strcmp(b, "garten-wetter@ttn"));
            assert(netTtnMqttTopic(t1, b, sizeof(b)) && !strcmp(b, "v3/garten-wetter@ttn/devices/uwn-1/up"));
            assert(!netTtnMqttTopic(t1, b, 20) && !b[0]);
            NetSlotCfg badT = t1; strcpy(badT.ttn.dev, "a/#");
            assert(!netTtnMqttTopic(badT, b, sizeof(b)) && !netTtnMqttUser(badT, b, sizeof(b)));   // no wildcards from a bad ID
            assert(netTtnMqttBackoffMs(0) == 0 && netTtnMqttBackoffMs(1) == 10000 && netTtnMqttBackoffMs(2) == 30000 &&
                   netTtnMqttBackoffMs(3) == 60000 && netTtnMqttBackoffMs(4) == 300000 && netTtnMqttBackoffMs(99) == 300000);
            assert(netTtnMqttErr(4, 0) == NLE_CREDENTIALS && netTtnMqttErr(5, 0) == NLE_UNAUTHORIZED && netTtnMqttErr(-2, 0) == NLE_CONNECT);
            assert(netTtnMqttErr(-2, -9984) == NLE_TLS && netTtnMqttErr(-4, 0) == NLE_TIMEOUT && netTtnMqttErr(-3, 0) == NLE_LOST && netTtnMqttErr(3, 0) == NLE_SERVER);
            assert(!strcmp(netTtnMqttErrKey(NLE_CREDENTIALS), "credentials") && !strcmp(netTtnMqttErrKey(NLE_NONE), ""));
            // the live flag survives sanitizing (any non-zero value is 1); a slot stored before has 0 = off
            NetSlotCfg lv = t1; lv.ttn.live = 7; netSanitize(lv); assert(lv.ttn.live == 1);
            assert(NetSlotCfg().ttn.live == 0);
        }
        // imperial node, groups dropped (no wind, no battery flag), a gateway without RSSI only
        const std::string line2 =
            "{\"result\":{\"received_at\":\"2026-11-30T18:10:00Z\",\"uplink_message\":{\"decoded_payload\":{"
            "\"bme280_temperature_c\":41.0,\"bme280_pressure_abs_hpa\":26.95,\"rain_since_start_mm\":0.5,\"wind_speed_avg\":10.0,"
            "\"status\":{\"temperature_unit\":\"F\",\"wind_speed_unit\":\"mph\",\"rain_unit\":\"in\",\"pressure_unit\":\"inHg\"}},"
            "\"rx_metadata\":[{\"gateway_ids\":{}}]}}}";
        JsonDocument d2;
        assert(!deserializeJson(d2, line2, DeserializationOption::Filter(filter)));
        assert(netTtnExtract(d2["result"].as<JsonVariantConst>(), tv, up) == NET_ERR_NONE);
        assert(near(tv.v[VF_TEMP], 5.0f) && near(tv.v[VF_PRESS], 26.95f * 33.8639f, 0.05f) && near(tv.v[VF_RAIN], 12.7f) && near(tv.v[VF_WIND], 10.0f / 2.23694f));
        assert(!has(tv, VF_HUM) && !has(tv, VF_GUST) && !has(tv, VF_DIR) && !has(tv, VF_UV));
        assert(!up.hasSignal && up.gateways == 1 && !up.hasBattery && up.batteryOk);
        // m/s node
        JsonDocument d3;
        assert(!deserializeJson(d3, "{\"result\":{\"received_at\":\"2026-11-30T18:10:00Z\",\"uplink_message\":{\"decoded_payload\":{\"wind_speed_avg\":3.0,\"status\":{\"wind_speed_unit\":\"m/s\"}}}}}",
                                DeserializationOption::Filter(filter)));
        assert(netTtnExtract(d3["result"].as<JsonVariantConst>(), tv, up) == NET_ERR_NONE && near(tv.v[VF_WIND], 3.0f) && up.gateways == 0);
        // an uplink without a mapped value still carries its time; no / bad time = JSON error
        JsonDocument d4, d5, d6;
        deserializeJson(d4, "{\"result\":{\"received_at\":\"2026-11-30T18:10:00Z\",\"uplink_message\":{\"decoded_payload\":{\"battery_v\":4.0,\"wireless_battery_low\":false}}}}");
        assert(netTtnExtract(d4["result"].as<JsonVariantConst>(), tv, up) == NET_ERR_NO_VALUES && up.epoch == 1796062200 && up.hasBattery && up.batteryOk);
        deserializeJson(d5, "{\"result\":{\"uplink_message\":{\"decoded_payload\":{\"light_lux\":5}}}}");
        assert(netTtnExtract(d5["result"].as<JsonVariantConst>(), tv, up) == NET_ERR_JSON && !tv.has);
        deserializeJson(d6, "{\"error\":{\"code\":5}}");
        assert(netTtnExtract(d6["result"].as<JsonVariantConst>(), tv, up) == NET_ERR_JSON);

        // into the table: protocol TTN, the remote RSSI, the uplink's own time, battery flag
        gCfg.rfEn = RF_RADIO_OFF;
        for (int i = 0; i < NET_SLOTS; i++) gCfg.net[i] = NetSlotCfg();
        gCfg.net[2] = t1; gCfg.net[2].freshMin = 10;
        hostNow = 5000000;
        VsValues v1;
        NetTtnUplink u1;
        assert(netTtnExtract(doc["result"].as<JsonVariantConst>(), v1, u1) == NET_ERR_NONE);
        RfValues rvt;
        assert(netToRfValues(v1, rvt) && (rvt.ok & RF_VAL_RAIN) && near(rvt.windGustMs, 9.72f / 3.6f) && near(rvt.windDirDeg, 225.0f));
        NetPostMeta meta;
        meta.hasRssi = true; meta.rssi = u1.rssi; meta.hasBattery = true; meta.batteryOk = false;
        const unsigned long ageMs = 130000;                  // the uplink is 2 min 10 s old when polled
        meta.hasAt = true; meta.atMs = hostNow - ageMs;
        assert(netApply(2, NET_REST, rvt, meta.atMs, &meta));
        int ti = -1;
        for (int i = 0; i < RF_MAX_SENSORS; i++) if (rfTestEntry(i).used && rfTestEntry(i).id == netSensorId(2)) ti = i;
        assert(ti >= 0 && rfTestEntry(ti).proto == RF_PROTO_TTN && near(rfTestEntry(ti).rssi, -84.0f) && !rfTestEntry(ti).batteryOk);
        assert(rfTestEntry(ti).lastMs == hostNow - ageMs && rfTestEntry(ti).tempMs == hostNow - ageMs);   // the age is the true one
        assert(rfFreshMs(rfTestEntry(ti)) == 600000UL && tempFresh(ti));
        hostNow += 600000UL - ageMs - 1000;                  // 1 s before the window ends, counted from the uplink
        rfExpireValues(hostNow);
        assert(tempFresh(ti));
        hostNow += 2000;                                     // stale at the right moment, not 130 s later
        rfExpireValues(hostNow);
        assert(!tempFresh(ti) && (rfTestEntry(ti).staleMask & RF_VAL_ANY));
        // the next uplink 5 min after the first: refreshed, the rain total continues (a step, no gap logic)
        rvt.rainTotalMm = 12.9f;
        meta.atMs = hostNow - 20000; meta.batteryOk = true;
        assert(netApply(2, NET_REST, rvt, meta.atMs, &meta));
        assert(tempFresh(ti) && rfTestEntry(ti).batteryOk && near(rfTestEntry(ti).rainTotalMm, 12.9f));
        // an earlier time than "now" with a flag the uplink left out: the last battery flag stays
        NetPostMeta noBatt;
        noBatt.hasRssi = true; noBatt.rssi = -90.0f;
        meta.batteryOk = false; meta.hasBattery = true;
        assert(netApply(2, NET_REST, rvt, hostNow - 1000, &meta) && !rfTestEntry(ti).batteryOk);
        assert(netApply(2, NET_REST, rvt, hostNow, &noBatt) && !rfTestEntry(ti).batteryOk && near(rfTestEntry(ti).rssi, -90.0f));
        // every other field of the decoded payload as a value, with its quantity; the custom fields with the decoder's quantity (step 5)
        {
            const std::string l2 =
                "{\"result\":{\"received_at\":\"2026-11-30T18:05:49Z\",\"uplink_message\":{\"decoded_payload\":{\"proto_version\":5,"
                "\"bme280_temperature_c\":39.2,\"ds18b20_2_c\":77.0,\"battery_v\":4.01,\"debug_uptime_h\":12.5,\"victron_yield_today_kwh\":3.2,"
                "\"rain_cycle_mm\":0.04,\"wind2_speed_avg\":36,\"roof_temp\":77.0,\"uwn_names\":{\"roof_temp\":\"ds18b20_2_c\"},\"status\":{\"bme280_present\":true,\"temperature_unit\":\"F\",\"rain_unit\":\"in\","
                "\"wind_speed_unit\":\"km/h\"},\"io_status\":{\"heater_on\":true},"
                "\"custom2\":{\"quantity\":\"voltage\",\"unit\":\"V\",\"value\":12.34,\"name\":\"Batt_V\"},"
                "\"custom5\":{\"quantity\":\"energy\",\"unit\":\"kWh\",\"value\":1234.5},"
                "\"custom7\":{\"quantity\":\"code_99\",\"unit\":\"\",\"value\":65534},"
                "\"custom8\":{\"quantity\":\"voltage\",\"value\":\"x\"}}}}}\n";
            JsonDocument f2, d2;
            netTtnFilter(f2, true);
            assert(!deserializeJson(d2, l2, DeserializationOption::Filter(f2)));
            VsValues xv;
            NetTtnUplink xu;
            NetExtra x;
            assert(netTtnExtract(d2["result"].as<JsonVariantConst>(), xv, xu, &x) == NET_ERR_NONE);
            auto get = [&x](const char* k, float& v, uint8_t& q) { for (int i = 0; i < x.n; i++) if (!strcmp(x.e[i].key, k)) { v = x.e[i].v; q = x.e[i].quantity; return true; } return false; };
            float v; uint8_t q;
            assert(near(xv.v[VF_TEMP], 4.0f) && (xv.has & (1u << VF_TEMP)));                                   // a fixed key stays a station value ...
            assert(!get("bme280_temperature_c", v, q) && !get("proto_version", v, q));                          // ... and is not repeated; the version is no value
            assert(get("ds18b20_2_c", v, q) && near(v, 25.0f) && q == VQ_TEMPERATURE);                           // F -> C by the uplink's unit
            assert(get("battery_v", v, q) && near(v, 4.01f) && q == VQ_VOLTAGE);
            assert(get("debug_uptime_h", v, q) && near(v, 12.5f) && q == VQ_COUNT);                              // not in the key table: a plain number, no quantity given
            assert(get("victron_yield_today_kwh", v, q) && near(v, 3.2f) && q == VQ_ENERGY);
            assert(get("rain_cycle_mm", v, q) && near(v, 1.016f) && q == VQ_PRECIPITATION);                      // in -> mm
            assert(get("wind2_speed_avg", v, q) && near(v, 10.0f) && q == VQ_WIND_SPEED);                        // km/h -> m/s
            assert(get("roof_temp", v, q) && near(v, 25.0f) && q == VQ_TEMPERATURE);                             // a decoder name of a fixed slot: the generic key's unit and quantity
            assert(!get("uwn_names", v, q));
            assert(get("batt_v", v, q) && near(v, 12.34f) && q == VQ_VOLTAGE && !get("custom2", v, q));          // the decoder's name (vpMakeKey form) is the key
            assert(get("custom5", v, q) && near(v, 1234.5f) && q == VQ_ENERGY);                                  // no name: custom<n>
            assert(get("custom7", v, q) && near(v, 65534.0f) && q == VQ_NUMBER);                                 // an unknown quantity is a number
            assert(!get("custom8", v, q) && !get("status", v, q) && !get("io_status", v, q));                    // text value, blocks: no values
            // only custom fields: values, no fixed key
            const std::string l3 = "{\"result\":{\"received_at\":\"2026-11-30T18:05:50Z\",\"uplink_message\":{\"decoded_payload\":{\"custom1\":{\"quantity\":\"power\",\"value\":250}}}}}";
            JsonDocument d3;
            VsValues v3; NetTtnUplink u3; NetExtra x3;
            assert(!deserializeJson(d3, l3, DeserializationOption::Filter(f2)));
            assert(netTtnExtract(d3["result"].as<JsonVariantConst>(), v3, u3, &x3) == NET_ERR_NONE && !v3.has && x3.n == 1);
            // nothing numeric at all: no values
            const std::string l4 = "{\"result\":{\"received_at\":\"2026-11-30T18:05:51Z\",\"uplink_message\":{\"decoded_payload\":{\"status\":{\"bme280_present\":true}}}}}";
            JsonDocument d4;
            VsValues v4; NetTtnUplink u4; NetExtra x4;
            assert(!deserializeJson(d4, l4, DeserializationOption::Filter(f2)));
            assert(netTtnExtract(d4["result"].as<JsonVariantConst>(), v4, u4, &x4) == NET_ERR_NO_VALUES);
            // into the pool, and the meaning of the values of the slot
            for (int i = 0; i < NET_SLOTS; i++) gCfg.net[i] = NetSlotCfg();
            gCfg.net[2] = t1; gCfg.net[2].freshMin = 10;
            NetPostMeta m2; m2.hasAt = true; m2.atMs = hostNow;
            RfValues none2;
            assert(netApply(2, NET_REST, none2, hostNow, &m2, &x));
            VpSample ps;
            const int sl = vpFind(netSensorId(2), "batt_v");
            assert(sl >= 0 && vpRead(sl, ps) && near(ps.v, 12.34f));
            uint8_t mq, mk;
            assert(netTtnMeta(2, "batt_v", mq, mk) && mq == VQ_VOLTAGE && mk == VKIND_MEASUREMENT);             // a custom field: the decoder's quantity
            assert(netTtnMeta(2, "custom5", mq, mk) && mq == VQ_ENERGY);
            assert(netTtnMeta(2, "ds18b20_2_c", mq, mk) && mq == VQ_TEMPERATURE);                               // a decoder field: the key table
            assert(netTtnMeta(2, "aux_pulses_total", mq, mk) && mk == VKIND_COUNTER);
            assert(!netTtnMeta(2, "debug_uptime_h", mq, mk) && !netTtnMeta(1, "batt_v", mq, mk));               // a plain number; the custom keys belong to the slot
            assert(netValueMeta(netSensorId(2), "batt_v", mq, mk) && mq == VQ_VOLTAGE);                         // as the sensor list asks
            // the next uplink without custom fields: the slot forgets them
            NetExtra x5;
            x5.add("debug_uptime_h", 1.0f);
            assert(netApply(2, NET_REST, none2, hostNow + 1, &m2, &x5) && !netTtnMeta(2, "batt_v", mq, mk));
        }
        // a REST / MQTT slot is unchanged: no signal, battery ok
        assert(netApply(0, NET_REST, rvt, hostNow) && true);
        int ri = -1;
        for (int i = 0; i < RF_MAX_SENSORS; i++) if (rfTestEntry(i).used && rfTestEntry(i).id == netSensorId(0)) ri = i;
        assert(ri >= 0 && rfTestEntry(ri).proto == RF_PROTO_REST && rfTestEntry(ri).rssi == 0.0f && rfTestEntry(ri).batteryOk);
    }

    printf("Firmware netsensor regressions passed.\n");
    testEspEvents();
    return 0;
}
