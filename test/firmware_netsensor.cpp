// Network sensors (src/net_sensor.cpp, net_json.h): ID namespace, plain and
// JSON payloads, the dotted key paths, the "Universal Weather Node" preset
// against the real /api/data examples, REST replies, the table write and the
// staleness guard.
#include "globals.h"
#include "net_json.h"
#include "rf_sensors.h"
#include "sources.h"
#include "lsensors.h"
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

static uint8_t parse(const NetSlotCfg& c, const std::string& json, VsValues& v)
{
    return netParseJson(c, (const uint8_t*)json.data(), json.size(), v);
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

    // ---- topics ----
    NetSlotCfg cfg[NET_SLOTS];
    cfg[0].type = NET_MQTT; cfg[0].format = NET_FMT_UWN;   strcpy(cfg[0].addr, "rannungen/data");
    cfg[1].type = NET_MQTT; cfg[1].format = NET_FMT_PLAIN; strcpy(cfg[1].addr, "esphome/garden/");
    strcpy(cfg[1].key[VF_TEMP], "temperature/state"); strcpy(cfg[1].key[VF_HUM], "humidity/state");
    cfg[2].type = NET_REST; strcpy(cfg[2].addr, "http://192.168.1.5/api/data");
    char t[200];
    assert(netTopicOf(cfg[0], -1, t, sizeof(t)) && !strcmp(t, "rannungen/data"));
    assert(!netTopicOf(cfg[0], VF_TEMP, t, sizeof(t)));
    assert(netTopicOf(cfg[1], VF_HUM, t, sizeof(t)) && !strcmp(t, "esphome/garden/humidity/state"));
    assert(!netTopicOf(cfg[1], -1, t, sizeof(t)) && !netTopicOf(cfg[1], VF_PRESS, t, sizeof(t)));
    assert(!netTopicOf(cfg[2], -1, t, sizeof(t)));                       // REST: no topic
    int field = 99;
    assert(netMatchTopic(cfg, "rannungen/data", &field) == 0 && field == -1);
    assert(netMatchTopic(cfg, "esphome/garden/temperature/state", &field) == 1 && field == VF_TEMP);
    assert(netMatchTopic(cfg, "esphome/garden/pressure/state", &field) == -1);
    assert(netMatchTopic(cfg, "rannungen/data/x", &field) == -1 && netMatchTopic(cfg, "http://192.168.1.5/api/data", &field) == -1);
    // exact topics only: an MQTT wildcard in the address or a plain key is refused (and never subscribed)
    assert(netSlotTopicsValid(cfg[0]) && netSlotTopicsValid(cfg[1]) && netSlotTopicsValid(cfg[2]));
    NetSlotCfg wild = cfg[1];
    strcpy(wild.key[VF_PRESS], "#");
    assert(!netSlotTopicsValid(wild) && !netTopicOf(wild, VF_PRESS, t, sizeof(t)));
    assert(netTopicOf(wild, VF_TEMP, t, sizeof(t)));                       // the other values stay subscribed
    strcpy(wild.key[VF_PRESS], "pressure/+");
    assert(!netSlotTopicsValid(wild));
    wild = cfg[0]; strcpy(wild.addr, "rannungen/#");
    assert(!netSlotTopicsValid(wild) && !netTopicOf(wild, -1, t, sizeof(t)));
    wild = cfg[0]; wild.addr[0] = '\0';
    assert(!netSlotTopicsValid(wild));                                     // JSON / preset: the topic is needed
    NetSlotCfg jsonKeys = cfg[0]; jsonKeys.format = NET_FMT_JSON; strcpy(jsonKeys.key[VF_TEMP], "a+b");
    assert(netSlotTopicsValid(jsonKeys));                                  // a JSON key is no topic

    // ---- JSON keys: dotted paths, arrays, numbers as text ----
    NetSlotCfg j;
    j.type = NET_MQTT;
    strcpy(j.key[VF_TEMP], "main.temp");
    strcpy(j.key[VF_HUM], "main.humidity");          // a second key under "main": the filter keeps both
    strcpy(j.key[VF_WIND], "wind.speed");
    strcpy(j.key[VF_DIR], "wind.deg");
    strcpy(j.key[VF_PRESS], "list.1.p");
    strcpy(j.key[VF_UV], "uv");
    VsValues v;
    assert(parse(j, "{\"main\":{\"temp\":12.5,\"humidity\":\"80\"},\"wind\":{\"speed\":3.2,\"deg\":270},"
                    "\"list\":[{\"p\":1},{\"p\":1001.5}],\"uv\":true,\"other\":[1,2,3]}", v) == NET_ERR_NONE);
    assert(has(v, VF_TEMP) && near(v.v[VF_TEMP], 12.5f));
    assert(has(v, VF_HUM) && near(v.v[VF_HUM], 80.0f));
    assert(has(v, VF_WIND) && near(v.v[VF_WIND], 3.2f) && has(v, VF_DIR) && near(v.v[VF_DIR], 270.0f));
    assert(has(v, VF_PRESS) && near(v.v[VF_PRESS], 1001.5f));
    assert(!has(v, VF_UV));                           // true is no number
    assert(!has(v, VF_GUST) && !has(v, VF_RAIN));     // not mapped
    assert(parse(j, "{\"main\":{\"temp\":", v) == NET_ERR_JSON);
    assert(parse(j, "not json", v) == NET_ERR_JSON);
    assert(parse(j, "{\"foo\":1}", v) == NET_ERR_NO_VALUES && !v.has);
    assert(parse(j, "{\"main\":{\"temp\":{\"x\":1}}}", v) == NET_ERR_NO_VALUES);
    {
        JsonDocument d;
        deserializeJson(d, "{\"a\":{\"b\":[0,{\"c\":\"-4.5\"}]}}");
        assert(netPath(d.as<JsonVariantConst>(), "a.b.1.c", x) && near(x, -4.5f));
        assert(!netPath(d.as<JsonVariantConst>(), "a.b.2.c", x) && !netPath(d.as<JsonVariantConst>(), "a.", x) &&
               !netPath(d.as<JsonVariantConst>(), "", x) && !netPath(d.as<JsonVariantConst>(), "a.b", x));
    }

    // ---- the preset against real <prefix>/data examples (km/h; imperial) ----
    NetSlotCfg u;
    u.type = NET_MQTT; u.format = NET_FMT_UWN; strcpy(u.addr, "x/data");
    assert(parse(u, readFile("docs/api/examples/heltec-v4-wireless/data.json"), v) == NET_ERR_NONE);
    assert(near(v.v[VF_TEMP], 18.34162f) && near(v.v[VF_HUM], 49.64927f) && near(v.v[VF_PRESS], 946.8036f));
    assert(near(v.v[VF_WIND], 14.19032f / 3.6f) && near(v.v[VF_GUST], 25.75831f / 3.6f) && near(v.v[VF_DIR], 289.0f));
    assert(has(v, VF_RAIN) && near(v.v[VF_RAIN], 0.0f) && !has(v, VF_UV) && !has(v, VF_LUX));
    assert(parse(u, readFile("docs/api/examples/pcb-v2-imperial/data.json"), v) == NET_ERR_NONE);
    assert(near(v.v[VF_TEMP], (65.00186f - 32.0f) / 1.8f) && near(v.v[VF_PRESS], 27.95938f * 33.8639f, 0.05f));
    assert(near(v.v[VF_WIND], 9.20782f / 2.23694f) && near(v.v[VF_RAIN], 0.527559f * 25.4f));
    assert(parse(u, readFile("docs/api/examples/bresser-7in1-bme280/data.json"), v) == NET_ERR_NONE);
    assert(near(v.v[VF_UV], 4.1f) && near(v.v[VF_LUX], 49902.0f, 1.0f) && near(v.v[VF_RAIN], 16.99999f));   // m/s: as it is
    assert(parse(u, "{\"apiVersion\":1,\"status\":{}}", v) == NET_ERR_NO_VALUES);

    // ---- REST replies ----
    {
        JsonDocument d;
        DeserializationError ok = deserializeJson(d, "{\"temp\":5,\"tempUnit\":\"C\"}");
        NetSlotCfg r = u;
        r.type = NET_REST;
        assert(netRestResult(r, 200, ok, d.as<JsonVariantConst>(), v) == NET_ERR_NONE && near(v.v[VF_TEMP], 5.0f));
        assert(netRestResult(r, 404, ok, d.as<JsonVariantConst>(), v) == NET_ERR_HTTP && !v.has);
        assert(netRestResult(r, -1, ok, d.as<JsonVariantConst>(), v) == NET_ERR_HTTP);   // connection refused / timeout
        assert(netRestResult(r, 200, DeserializationError::InvalidInput, d.as<JsonVariantConst>(), v) == NET_ERR_JSON);
        JsonDocument e;
        deserializeJson(e, "[1,2]");
        assert(netRestResult(r, 200, DeserializationError::Ok, e.as<JsonVariantConst>(), v) == NET_ERR_NO_VALUES);
        JsonDocument filter;
        netFilter(j, filter);                         // only the mapped keys are kept
        assert(filter["main"]["temp"] == true && filter["main"]["humidity"] == true && filter["list"][0]["p"] == true);
        assert(filter["other"].isNull());
    }

    // ---- into the table's form; wind needs the mean speed ----
    NetWindMemo memo;
    RfValues rv;
    VsValues in;
    in.has = 1u << VF_GUST; in.v[VF_GUST] = 9.0f;          // plain topics: the gust alone
    assert(!netToRfValues(NET_FMT_PLAIN, in, memo, rv));
    in.has = 1u << VF_DIR; in.v[VF_DIR] = -90.0f;
    assert(!netToRfValues(NET_FMT_PLAIN, in, memo, rv));
    in.has = (1u << VF_WIND) | (1u << VF_HUM); in.v[VF_WIND] = 4.0f; in.v[VF_HUM] = 104.6f;
    assert(netToRfValues(NET_FMT_PLAIN, in, memo, rv) && (rv.ok & RF_VAL_WIND) && (rv.ok & RF_VAL_HUM));
    assert(near(rv.windAvgMs, 4.0f) && near(rv.windGustMs, 9.0f) && near(rv.windDirDeg, 270.0f) && rv.humidity == 100);
    NetWindMemo fresh;
    in.has = 1u << VF_WIND;
    assert(netToRfValues(NET_FMT_PLAIN, in, fresh, rv) && near(rv.windGustMs, 4.0f) && near(rv.windDirDeg, 0.0f));   // nothing known: gust = mean
    in.has = 1u << VF_TEMP; in.v[VF_TEMP] = NAN;
    assert(!netToRfValues(NET_FMT_PLAIN, in, fresh, rv));
    // JSON / REST / preset: one message is complete - a gust or direction of an
    // earlier message is never carried into a later one that has none
    for (uint8_t fmt : { (uint8_t)NET_FMT_JSON, (uint8_t)NET_FMT_UWN }) {
        NetWindMemo perSlot;
        in.has = (1u << VF_WIND) | (1u << VF_GUST) | (1u << VF_DIR); in.v[VF_WIND] = 8.0f; in.v[VF_GUST] = 15.0f; in.v[VF_DIR] = 90.0f;
        assert(netToRfValues(fmt, in, perSlot, rv) && near(rv.windGustMs, 15.0f) && near(rv.windDirDeg, 90.0f));
        in.has = 1u << VF_WIND; in.v[VF_WIND] = 2.0f;        // calm: the source leaves gust / direction out
        assert(netToRfValues(fmt, in, perSlot, rv) && near(rv.windGustMs, 2.0f) && near(rv.windDirDeg, 0.0f));
    }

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
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == netSensorId(0)) idx = i;
    assert(idx >= 0 && gRfSensors[idx].proto == RF_PROTO_MQTT && gRfSensors[idx].rssi == 0.0f && gRfSensors[idx].hasTemp);
    assert(rfFreshMs(gRfSensors[idx]) == 600000UL);       // the slot's window, not the radio's 5 min
    assert(srcRfValueFresh(idx, "temp"));
    hostNow += 400000;                                     // 6.7 min: a radio sensor would be stale, this one not
    rfExpireValues(hostNow);
    assert(srcRfValueFresh(idx, "temp") && !(gRfSensors[idx].staleMask & RF_VAL_TEMP));
    hostNow += 201000;                                     // > 10 min without a message (VPN down)
    rfExpireValues(hostNow);
    assert(!srcRfValueFresh(idx, "temp") && (gRfSensors[idx].staleMask & RF_VAL_TEMP) && (gRfSensors[idx].staleMask & RF_VAL_ANY));
    assert(!rfSensorFresh(gRfSensors[idx]));
    a.rainTotalMm = 3.5f;
    assert(netApply(0, NET_MQTT, a, hostNow));             // back: fresh again
    assert(srcRfValueFresh(idx, "temp") && !(gRfSensors[idx].staleMask & RF_VAL_ANY));
    assert(netApply(1, NET_REST, a, hostNow));
    int ridx = -1;
    for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == netSensorId(1)) ridx = i;
    assert(ridx >= 0 && gRfSensors[ridx].proto == RF_PROTO_REST && rfFreshMs(gRfSensors[ridx]) == 120000UL);
    assert(!rfSameKind(gRfSensors[idx], gRfSensors[ridx]) && !rfSameKind(gRfSensors[idx], gRfSensors[idx]));   // no battery change offers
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
        // the TTN settings live in the key area: no growth of the slot, the old fields unchanged
        static_assert(sizeof(NetTtnCfg) <= sizeof(NetSlotCfg::key), "TTN settings fit the key area");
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
        assert(bad.format == NET_FMT_JSON && !bad.key[0][0] && !netTtnCfgValid(bad));   // the TTN settings are gone, not read as keys
        bad = t1; bad.type = NET_OFF;
        netSanitize(bad);
        assert(bad.format == NET_FMT_TTN && !strcmp(bad.ttn.app, "garten-wetter"));    // switched off: kept
        // a stored JSON slot (format 0 / 2) is read exactly as before
        NetSlotCfg old;
        old.type = NET_REST; old.format = NET_FMT_JSON; strcpy(old.addr, "http://x/y"); strcpy(old.key[VF_TEMP], "main.temp"); strcpy(old.key[VF_LUX], "lux");
        NetSlotCfg old2 = old;
        netSanitize(old2);
        assert(!memcmp(&old, &old2, sizeof(old)) && !strcmp(old2.key[VF_LUX], "lux"));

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
        NetWindMemo wm;
        RfValues rvt;
        assert(netToRfValues(NET_FMT_TTN, v1, wm, rvt) && (rvt.ok & RF_VAL_RAIN) && near(rvt.windGustMs, 9.72f / 3.6f) && near(rvt.windDirDeg, 225.0f));
        NetPostMeta meta;
        meta.hasRssi = true; meta.rssi = u1.rssi; meta.hasBattery = true; meta.batteryOk = false;
        const unsigned long ageMs = 130000;                  // the uplink is 2 min 10 s old when polled
        meta.hasAt = true; meta.atMs = hostNow - ageMs;
        assert(netApply(2, NET_REST, rvt, meta.atMs, &meta));
        int ti = -1;
        for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == netSensorId(2)) ti = i;
        assert(ti >= 0 && gRfSensors[ti].proto == RF_PROTO_TTN && near(gRfSensors[ti].rssi, -84.0f) && !gRfSensors[ti].batteryOk);
        assert(gRfSensors[ti].lastMs == hostNow - ageMs && gRfSensors[ti].tempMs == hostNow - ageMs);   // the age is the true one
        assert(rfFreshMs(gRfSensors[ti]) == 600000UL && srcRfValueFresh(ti, "temp"));
        hostNow += 600000UL - ageMs - 1000;                  // 1 s before the window ends, counted from the uplink
        rfExpireValues(hostNow);
        assert(srcRfValueFresh(ti, "temp"));
        hostNow += 2000;                                     // stale at the right moment, not 130 s later
        rfExpireValues(hostNow);
        assert(!srcRfValueFresh(ti, "temp") && (gRfSensors[ti].staleMask & RF_VAL_ANY));
        // the next uplink 5 min after the first: refreshed, the rain total continues (a step, no gap logic)
        rvt.rainTotalMm = 12.9f;
        meta.atMs = hostNow - 20000; meta.batteryOk = true;
        assert(netApply(2, NET_REST, rvt, meta.atMs, &meta));
        assert(srcRfValueFresh(ti, "temp") && gRfSensors[ti].batteryOk && near(gRfSensors[ti].rainTotalMm, 12.9f));
        // an earlier time than "now" with a flag the uplink left out: the last battery flag stays
        NetPostMeta noBatt;
        noBatt.hasRssi = true; noBatt.rssi = -90.0f;
        meta.batteryOk = false; meta.hasBattery = true;
        assert(netApply(2, NET_REST, rvt, hostNow - 1000, &meta) && !gRfSensors[ti].batteryOk);
        assert(netApply(2, NET_REST, rvt, hostNow, &noBatt) && !gRfSensors[ti].batteryOk && near(gRfSensors[ti].rssi, -90.0f));
        // a REST / MQTT slot is unchanged: no signal, battery ok
        assert(netApply(0, NET_REST, rvt, hostNow) && true);
        int ri = -1;
        for (int i = 0; i < RF_MAX_SENSORS; i++) if (gRfSensors[i].used && gRfSensors[i].id == netSensorId(0)) ri = i;
        assert(ri >= 0 && gRfSensors[ri].proto == RF_PROTO_REST && gRfSensors[ri].rssi == 0.0f && gRfSensors[ri].batteryOk);
    }

    printf("Firmware netsensor regressions passed.\n");
    return 0;
}
