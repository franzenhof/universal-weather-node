#include "wifi_mqtt.h"
#include <nvs.h>
#include "psram_json.h"
#include "out_status.h"
#include "astro.h"
#include "alarms.h"
#include "mqtt_session.h"
#include "globals.h"
#include "params.h"
#include "board_io.h"
#include "sources.h"
#include "station_table.h"
#include "json_payload.h"
#include "uv_calibration.h"
#include "units.h"
#include "generated_version.h"
#include "serial_log.h"
#include "api_info.h"
#include "ha_rf.h"
#include "ha_discovery.h"
#include "value_ha.h"
#include "pv_topics.h"
#include "value_out.h"
#include "out_filter.h"
#include "value_meta.h"
#include "station_table.h"
#include "ha_groups.h"
#include "wifi_ap.h"
#include "net_sensor.h"
#include "rf_sensors.h"
#include "sensors.h"
#include "i2c_extra.h"
#include "gh_update.h"
#include "ota_upload.h"
#include "fw_update.h"
#include "tls_gate.h"
#include <optional>

#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <ping/ping_sock.h>
#include <lwip/dns.h>
#include <lwip/tcpip.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include "conn_error.h"
#include "dns_resolve.h"
#include "i18n.h"
#include <ArduinoJson.h>
#include <atomic>
#include <memory>
#include <new>

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

namespace {

enum class WifiState { Idle, Connecting, Up, Backoff, Testing };

constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS = 8000;
constexpr unsigned long WIFI_BACKOFF_MS         = 30000;
constexpr unsigned long WIFI_DROP_BACKOFF_MS    = 5000;
// MQTT reconnect backoff: mqtt_session.h (each attempt can block loop() for a few seconds).

// WiFiClientSecure/PubSubClient default to a 30 s TCP connect timeout, a
// 120 s TLS handshake timeout, and a 15 s MQTT CONNACK wait respectively —
// fine individually, but stacked together a truly unreachable/blackholed
// broker (as opposed to one that actively refuses the connection, which
// fails fast) could block this whole function — and therefore loop() —
// for minutes, closer to the 120 s watchdog timeout than is comfortable.
// Tightened here so a hanging broker can't stall sampling/display/LoRaWAN
// for anywhere near that long. Applied to both clients (plain WiFiClient's
// own default connect timeout is already a short 3 s, but set explicitly
// here too so it doesn't silently drift if that default ever changes).
constexpr uint32_t MQTT_CONNECT_TIMEOUT_MS  = 3000;
constexpr uint32_t MQTT_HANDSHAKE_TIMEOUT_S = 5;
constexpr uint16_t MQTT_SOCKET_TIMEOUT_S    = 4;
// The test connection after a failed connect (mqttConnectError()): it runs on the loop task, so it stays short.
constexpr uint32_t MQTT_PROBE_TIMEOUT_MS    = 2000;

constexpr const char* AVAIL_ONLINE        = "online";
constexpr const char* AVAIL_OFFLINE       = "offline";

WiFiClient       plainClient;   // MQTT_TLS_NONE
WiFiClientSecure secureClient;  // MQTT_TLS_INSECURE / MQTT_TLS_VERIFY
PubSubClient     mqttClient(secureClient);

WifiState     wifiState          = WifiState::Idle;
unsigned long wifiStateAtMs      = 0;
unsigned long wifiBackoffUntilMs = 0;
MqttReconnectBackoff mqttBackoff;
// mqttClient and its TCP / TLS client belong to the loop task alone (an mbedTLS
// context is not thread-safe; PubSubClient::connected() reads from the socket
// and may stop the client). Other tasks read this flag, refreshed by the loop task.
std::atomic<bool> mqttConnectedForOtherTasks{false};

// WiFi change request (web task -> pollWifi). changeMux guards the strings.
portMUX_TYPE  changeMux          = portMUX_INITIALIZER_UNLOCKED;
volatile bool changePending      = false;
volatile bool changeTesting      = false;
bool          changeNoTest       = false;   // pre-provisioning: store directly
bool          changeDhcp         = false;   // test/store the new network with DHCP
unsigned long changeRequestedMs  = 0;
char          changeSsid[33]     = {};
char          changePass[65]     = {};
wifi_config_t prevConf           = {};      // driver config of the previous network (rollback)
ConnErr wifiLastError;   // the last failed connect attempt in plain words (loop task writes, web task reads; torn = one attempt old)
volatile uint8_t lastDisconnectReason = 0;  // wifi_err_reason_t of the last STA disconnect (event task)
WifiChangeOutcome changeResult;           // guarded by changeMux
constexpr unsigned long WIFI_CHANGE_DELAY_MS = 1500;   // let the settings response go out first
// After the test network connected: time for the reachability probe
// (gateway ping / DNS lookup) before the change counts as failed.
constexpr unsigned long WIFI_PROBE_TIMEOUT_MS = 10000;
bool          probeStarted       = false;
unsigned long probeStartedMs     = 0;
// Probe results, set from the ping task / lwIP thread. probeGen tags each
// test so a late callback of an earlier test is ignored.
volatile uint32_t probeGen       = 0;
volatile bool     probeOk        = false;
char              probeHost[64]  = {};

char topicData[96]  = {};
char topicCmd[96]   = {};
char topicAvail[96] = {};

// '+' and '#' are MQTT wildcards and not allowed in a publish topic (the
// broker drops the connection) - replaced by '_'. Everything else (also
// spaces and '/') is valid in topics and kept, so existing topics stay.
const char* topicPrefix()
{
    static char prefix[sizeof(gCfg.mqttTopic)];
    const char* src = gCfg.mqttTopic[0]  != '\0' ? gCfg.mqttTopic
                    : gCfg.deviceName[0] != '\0' ? gCfg.deviceName
                    : "weathernode";
    strlcpy(prefix, src, sizeof(prefix));
    for (char* c = prefix; *c; c++) if (*c == '+' || *c == '#') *c = '_';
    return prefix;
}

void buildTopics()
{
    snprintf(topicData,  sizeof(topicData),  "%s/data",   topicPrefix());
    snprintf(topicCmd,   sizeof(topicCmd),   "%s/cmd",    topicPrefix());
    snprintf(topicAvail, sizeof(topicAvail), "%s/status", topicPrefix());
}

// MQTT client id and Home Assistant node_id/unique_id prefix: the device
// name restricted to [A-Za-z0-9_-] (mqttSafeId), else "weathernode-" plus
// the full 48-bit MAC (unique per board; the lower 32 bits alone are the
// shared Espressif OUI + one byte).
const char* mqttClientId()
{
    static char id[40];
    if (gCfg.deviceName[0] != '\0') {
        mqttSafeId(gCfg.deviceName, id, sizeof(id));
    } else {
        uint64_t mac = ESP.getEfuseMac();   // byte 0 of the MAC in the lowest bits
        snprintf(id, sizeof(id), "weathernode-%02X%02X%02X%02X%02X%02X",
                 (unsigned)(mac & 0xFF), (unsigned)((mac >> 8) & 0xFF), (unsigned)((mac >> 16) & 0xFF),
                 (unsigned)((mac >> 24) & 0xFF), (unsigned)((mac >> 32) & 0xFF), (unsigned)((mac >> 40) & 0xFF));
    }
    return id;
}

bool alarmsMqttAll = true;       // publish all alarm states (again) on the next service call

// Home Assistant discovery of the node's own device (ha_discovery.h), published through haRfPublish() below
bool haRfPublish(const char* topic, const char* payload, size_t len, bool retain, void*);
HaDiscOut haDiscOut() { return HaDiscOut{ mqttClientId(), topicPrefix(), topicData, topicAvail, topicCmd, haRfPublish, nullptr }; }
void publishHomeAssistantDiscovery() { haDiscoveryStart(); }   // the passes follow in pollMqtt() (HA_DISC_PER_PASS configs each)
constexpr int HA_DISC_PER_PASS = 10;
HaUnitWatch haUnits;   // the units of the last announcement (ha_groups.h)
void haGroupsCheck() { const HaDiscOut o = haDiscOut(); haDiscoveryCheck(o); }

// Payload writer for beginPublish(): collects ArduinoJson's many small
// writes into 512-byte chunks before they go to the TCP/TLS client.
class MqttChunkedPrint : public Print
{
public:
    explicit MqttChunkedPrint(PubSubClient& c) : client_(c) {}
    size_t write(uint8_t b) override { return write(&b, 1); }
    size_t write(const uint8_t* data, size_t len) override
    {
        for (size_t left = len; left;) {
            size_t n = left < sizeof(buf_) - fill_ ? left : sizeof(buf_) - fill_;
            memcpy(buf_ + fill_, data, n);
            fill_ += n; data += n; left -= n;
            if (fill_ == sizeof(buf_)) flush();
        }
        return len;
    }
    void flush() override
    {
        if (fill_) { written_ += client_.write((const uint8_t*)buf_, fill_); fill_ = 0; }
    }
    size_t written() const { return written_; }

private:
    PubSubClient& client_;
    char          buf_[512];
    size_t        fill_ = 0, written_ = 0;
};

// ---- Home Assistant devices per wireless sensor (ha_rf.h) ----
bool haRfPublish(const char* topic, const char* payload, size_t len, bool retain, void*)
{
    size_t packetSize = MQTT_MAX_HEADER_SIZE + 2 + strlen(topic) + len;
    if (packetSize > UINT16_MAX ||
        (packetSize > mqttClient.getBufferSize() && !mqttClient.setBufferSize((uint16_t)packetSize))) {
        dbgSerial.printf("MQTT '%s': packet too large (%u bytes), skipped\n", topic, (unsigned)packetSize);
        return false;
    }
    return mqttClient.publish(topic, (const uint8_t*)payload, len, retain);
}

HaRfOut haRfOut()
{
    return HaRfOut{ mqttClientId(), topicPrefix(), topicAvail, haRfPublish, nullptr };
}

// Configs of the listed wireless sensors (and removals) a few at a time, so
// 32 sensors x up to 16 entities (512 configs, about 2 min at 4/s) never
// block loop() in one go; typical sensors have 4-12 entities.
constexpr unsigned long HA_RF_POLL_MS = 1000;
constexpr int           HA_RF_CONFIGS_PER_POLL = 4;
unsigned long           lastHaRfPollMs = 0;

// Is a value that has no number now still selected for MQTT (pv_topics.h)? Its topics stay while it is.
bool pvSelected(const OutValue& v, void*)
{
    if (!gCfg.mqttPerValue) return false;
    if (v.view != VW_NONE) return vwmOutOn(v.internalId, v.key, (ViewId)v.view, OB_MQTT);
    if (v.station) {
        int row = stKeyIndexLegacy(v.key);
        if (row < 0) row = stKeyIndex(v.key);
        return row >= 0 && vmOutOn(VM_STATION, COMP_STATION[row].key, OB_MQTT);
    }
    if (!v.internalId[0]) return true;   // a sensor that is only received (rf<ID>): stays until the option is switched off
    LogicalSensor ls;
    return lsGetByInternalId(v.internalId, ls) && !strcmp(ls.customId, v.sensor) && vmOutOn(v.internalId, v.key, OB_MQTT);
}

// Home Assistant entities of the selected values (value_ha.h)
void haValuesPoll()
{
    OutList list(obMask(OB_HA));   // PSRAM, not on the stack
    if (!list.v) return;
    const int n = gCfg.haDiscEn ? list.n : 0;   // discovery off (Config::haDiscEn): no value wanted, the announced ones are removed
    const VhOut o{ mqttClientId(), gCfg.deviceName[0] != '\0' ? gCfg.deviceName : mqttClientId(), FIRMWARE_VERSION,
                   topicData, topicAvail, haRfPublish, nullptr };
    vhPoll(o, list.v, n, HA_RF_CONFIGS_PER_POLL);
}

// Parses a command received on the MQTT command topic and dispatches it
// into the same transport-agnostic actions the LoRaWAN downlink uses
// (see params.h). Two accepted shapes:
//   {"cmd":"resetRain"|"resetAuxPulses"|"restart"|"debugOn"|"debugOff"|"setupAp" (old name "portal")|"factoryReset"}
//   {"params":[{"id":1,"value":300}, ...]}   (same paramId scheme as FPort1 0x10)
//
// Only live messages are executed: a retained message on the command topic
// (left on the broker, delivered again on every reconnect) is ignored, so a
// retained "restart" can never cause a restart loop. Nothing is executed
// while "MQTT commands" is off, whatever topic a message came in on.
void handleCommandMessage(char* topic, byte* payload, unsigned int length)
{
    // network sensors (net_sensor.h) subscribe to their own topics
    if (strcmp(topic, topicCmd) != 0) { netMqttMessage(topic, payload, length); return; }
    if (!gCfg.mqttCtrlEn) return;
    if (mqttReceivedRetained(topic)) {
        if (length) dbgSerial.println("MQTT cmd: retained message ignored (commands must be sent without retain)");
        return;
    }
    JsonDocument doc(psramJsonAllocator());
    DeserializationError err = deserializeJson(doc, payload, length);
    if (err) {
        dbgSerial.printf("MQTT cmd: JSON parse error: %s\n", err.c_str());
        return;
    }

    if (doc["cmd"].is<const char*>()) {
        const char* cmd = doc["cmd"];
        if      (!strcmp(cmd, "resetRain"))    cmdResetRainAccumulator();
        else if (!strcmp(cmd, "resetAuxPulses")) cmdResetAuxPulses();
        else if (!strcmp(cmd, "restart"))      cmdRestart();
        else if (!strcmp(cmd, "debugOn"))      cmdSetDebugMode(true);
        else if (!strcmp(cmd, "debugOff"))     cmdSetDebugMode(false);
        else if (!strcmp(cmd, "setupAp") || !strcmp(cmd, "portal")) cmdRequestSetupAccess();
        else if (!strcmp(cmd, "factoryReset")) cmdFactoryReset();
        else if (!strcmp(cmd, "installUpdate")) {
            char tag[24];
            const bool offered = ghInstallOffered(tag, sizeof(tag));
            const bool busy = fwUpdateBusy();
            const bool ok = offered && !busy && ghInstallRequest(tag);
            dbgSerial.printf("MQTT cmd: install update -> %s\n", ok ? tag : busy ? "not started: another firmware update is already running"
                             : !gCfg.webAdminPass[0] ? "refused: set an admin password first (Settings -> System)" : "none offered");
        }
        else dbgSerial.printf("MQTT cmd: unknown cmd '%s'\n", cmd);
        return;
    }

    bool anyApplied = false;
    for (JsonObject p : doc["params"].as<JsonArray>()) {
        uint8_t paramId = p["id"].as<uint8_t>();
        if (p["value"].isNull()) {   // a missing value is refused, never applied as 0
            dbgSerial.printf("MQTT cmd: param %u without a value -> INVALID\n", paramId);
            continue;
        }
        // as<long>() + clamp: as<int16_t>() returns 0 for out-of-range input,
        // which would be applied as a valid value for some parameters.
        int16_t value   = clampToParamValue(p["value"].as<long>());
        bool ok = applyParam(paramId, value);
        dbgSerial.printf("MQTT cmd: set param %u = %d -> %s\n", paramId, value, ok ? "OK" : "INVALID");
        anyApplied = anyApplied || ok;
    }
    if (anyApplied) saveConfig(gCfg);
}

// Guard against a stored "SAE with hash-to-element only" (sae_pwe_h2e = 2):
// a WPA2/WPA3 access point without H2E then rejects every attempt with
// reason 210 (no AP with compatible security), and WiFi.begin() without
// arguments keeps reusing that config. Seen once on the test node during
// the first starts after the update from ESP-IDF 4.4 (firmware up to
// 2.0.0-rc.9) to ESP-IDF 5 - not reproducible since; the decision is made
// inside the closed Wi-Fi driver. This firmware never asks for H2E only
// (a new config from WiFi.begin(ssid, pass) leaves the method unset), so
// allow both methods again (stored in flash unless a Wi-Fi change test
// runs). Runs before every connect attempt.
void fixLegacySaePwe()
{
    wifi_config_t c;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK || c.sta.sae_pwe_h2e != WPA3_SAE_PWE_HASH_TO_ELEMENT) return;
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    if (esp_wifi_set_config(WIFI_IF_STA, &c) == ESP_OK)
        dbgSerial.println("WiFi: stored config allowed WPA3 SAE with H2E only - hunt-and-peck allowed again");
}

const char* disconnectReasonText(uint8_t reason)
{
    switch (reason) {   // ESP-IDF 5 reasons the core's table does not name yet
        case 0:   return "no answer";
        case 210: return "NO_AP_FOUND_W_COMPATIBLE_SECURITY";
        case 211: return "NO_AP_FOUND_IN_AUTHMODE_THRESHOLD";
        case 212: return "NO_AP_FOUND_IN_RSSI_THRESHOLD";
    }
    const char* n = WiFi.disconnectReasonName((wifi_err_reason_t)reason);
    return (n && *n) ? n : "unknown";
}

// Hostname, station mode and (optional) static IP before every WiFi.begin().
// The hostname is the same sanitised one mDNS announces (deviceHostname(),
// also without a device name). The Arduino core applies WiFi.setHostname()
// to the interface only when WiFi.mode() switches STA on, so it is set
// before mode(); with STA already on (Wi-Fi change test, rollback) it goes
// to the interface directly - DHCP sends it with the next WiFi.begin().
// forceDhcp: ignore the configured static IP (a WiFi change to another
// network - the static address belongs to the current one) and switch the
// DHCP client back on if a static address was set before.
bool prepareSta(bool forceDhcp = false)
{
    char host[HOSTNAME_MAX_LEN + 1];
    deviceHostname(host, sizeof(host));
    WiFi.setHostname(host);
    bool staWasOn = WiFi.getMode() & WIFI_MODE_STA;
    WiFi.mode(apIsActive() ? WIFI_AP_STA : WIFI_STA);   // the own access point (wifi_ap.h) stays up
    fixLegacySaePwe();
    if (staWasOn) {
        esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (sta) esp_netif_set_hostname(sta, host);
    }
    bool useStaticIp = gCfg.staticIpEn && gCfg.staticIp[0] != '\0';
    if (useStaticIp && forceDhcp) {
        const IPAddress none(0, 0, 0, 0);   // not INADDR_NONE: lwIP defines that as 255.255.255.255
        WiFi.config(none, none, none);      // 0.0.0.0 = DHCP client on
        return false;
    }
    if (useStaticIp) {
        IPAddress ip, gw, sn, dns;
        ip.fromString(gCfg.staticIp);
        gw.fromString(gCfg.staticGateway);
        sn.fromString(gCfg.staticSubnet);
        if (gCfg.staticDns[0] != '\0') dns.fromString(gCfg.staticDns);
        else                           dns = gw;
        WiFi.config(ip, gw, sn, dns);
    }
    return useStaticIp;
}

void setChangeResult(WifiChangeKind kind, const char* ssid, const char* extra = "")
{
    WifiChangeOutcome r;
    r.kind = kind;
    strlcpy(r.ssid, ssid, sizeof(r.ssid));
    strlcpy(r.extra, extra, sizeof(r.extra));
    portENTER_CRITICAL(&changeMux);
    changeResult = r;
    portEXIT_CRITICAL(&changeMux);
}

// The station SSID in the driver's flash copy (also before the driver is started): IDF 5 keeps it as blob "sta.ssid"
// (a uint32 length, then 32 bytes) in the NVS namespace "nvs.net80211". false = none / not readable.
static bool nvsStaSsid(char (&out)[33])
{
    out[0] = '\0';
    nvs_handle_t h;
    if (nvs_open("nvs.net80211", NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t blob[36] = {};
    size_t len = sizeof(blob);
    const bool ok = nvs_get_blob(h, "sta.ssid", blob, &len) == ESP_OK && len == sizeof(blob);
    nvs_close(h);
    if (!ok) return false;
    uint32_t n;
    memcpy(&n, blob, 4);
    if (n > 32) return false;
    memcpy(out, blob + 4, n);
    out[n] = '\0';
    return true;
}

// prevConf's SSID as a C string (the driver field has no terminator at 32 chars).
void prevSsidText(char (&out)[33])
{
    memcpy(out, prevConf.sta.ssid, 32);
    out[32] = '\0';
}

// Puts the previous network's driver config back - in RAM and flash. Needed
// on every rollback: WiFi.begin() without arguments re-applies whatever
// config is active, which would otherwise persist the tested network.
void restorePrevWifiConfig()
{
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    esp_wifi_set_config(WIFI_IF_STA, &prevConf);
}

// --- Reachability probe of the tested network: ping the gateway (3 echo
// requests) and look up the NTP server name in parallel; either answer
// counts. Both run asynchronously (ping task / lwIP thread), pollWifi()
// only checks probeOk, so loop() never blocks on it. ---
void onProbePingOk(esp_ping_handle_t, void* gen)
{
    if ((uint32_t)(uintptr_t)gen == probeGen) probeOk = true;
}

void onProbePingEnd(esp_ping_handle_t hdl, void*)
{
    esp_ping_delete_session(hdl);
}

void onProbeDnsFound(const char*, const ip_addr_t* addr, void* gen)
{
    if (addr && (uint32_t)(uintptr_t)gen == probeGen) probeOk = true;
}

void probeDnsLookup(void* gen)   // runs in the lwIP thread (tcpip_callback)
{
    ip_addr_t addr;
    // ERR_OK = answered from the cache (possibly from the previous network),
    // proves nothing - only an answer from the network (callback) counts.
    dns_gethostbyname(probeHost, &addr, onProbeDnsFound, gen);
}

void startProbe()
{
    uint32_t gen = probeGen;
    probeOk = false;

    IPAddress gw = WiFi.gatewayIP();
    if ((uint32_t)gw != 0) {
        esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
        cfg.count       = 3;
        cfg.interval_ms = 500;
        cfg.timeout_ms  = 1000;
        IP_ADDR4(&cfg.target_addr, gw[0], gw[1], gw[2], gw[3]);
        esp_ping_callbacks_t cbs = {};
        cbs.cb_args         = (void*)(uintptr_t)gen;
        cbs.on_ping_success = onProbePingOk;
        cbs.on_ping_end     = onProbePingEnd;
        esp_ping_handle_t hdl;
        if (esp_ping_new_session(&cfg, &cbs, &hdl) == ESP_OK && esp_ping_start(hdl) != ESP_OK)
            esp_ping_delete_session(hdl);
    }
    strlcpy(probeHost, gCfg.ntpServer[0] ? gCfg.ntpServer : "pool.ntp.org", sizeof(probeHost));
    tcpip_callback(probeDnsLookup, (void*)(uintptr_t)gen);
}

// Starts testing the requested network: stored right away (flash); the previous network is kept in prevConf and
// written back if the test fails.
void startWifiTest(unsigned long now)
{
    char ssid[33], pass[65];
    portENTER_CRITICAL(&changeMux);
    memcpy(ssid, changeSsid, sizeof(ssid));
    memcpy(pass, changePass, sizeof(pass));
    bool noTest   = changeNoTest;
    bool dhcp     = changeDhcp;
    changePending = false;
    changeTesting = !noTest;
    portEXIT_CRITICAL(&changeMux);

    if (noTest) {
        // Pre-provisioning: store right away (flash) and switch; the normal
        // connect/backoff loop keeps trying until the network is in range.
        if (mqttClient.connected()) mqttClient.disconnect();
        WiFi.disconnect();
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        prepareSta(dhcp);
        WiFi.begin(ssid, pass[0] ? pass : nullptr);
        dbgSerial.printf("WiFi: stored '%s' without a test (pre-provisioning), connecting...\n", ssid);
        setChangeResult(WIFI_CHG_STORED_NO_TEST, ssid);
        wifiState     = WifiState::Connecting;
        wifiStateAtMs = now;
        return;
    }

    // The previous network straight from the driver: WiFi.SSID() is empty while not associated.
    // None stored (a new node on its setup access point; the station part may not be started at all): test anyway,
    // a failed test goes back to "no network" (prevConf empty).
    if (esp_wifi_get_config(WIFI_IF_STA, &prevConf) != ESP_OK) prevConf = {};

    if (mqttClient.connected()) mqttClient.disconnect();
    WiFi.disconnect();
    // Straight to flash (a test config kept in RAM never reached flash afterwards: NVS dump on .101, 2026-12-26); a failed
    // test writes the previous network back (restorePrevWifiConfig). A power cut during the 60 s leaves the tested one stored.
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    prepareSta(dhcp);
    WiFi.begin(ssid, pass[0] ? pass : nullptr);
    char prevSsid[33];
    prevSsidText(prevSsid);
    dbgSerial.printf("WiFi: testing new network '%s' for %lus (previous: '%s')\n",
                     ssid, WIFI_CHANGE_TEST_MS / 1000, prevSsid);
    probeGen      = probeGen + 1;
    probeStarted  = false;
    probeOk       = false;
    wifiState     = WifiState::Testing;
    wifiStateAtMs = now;
}

// ok: connected and reachable. reason: why not (log/result text).
void finishWifiTest(bool ok, unsigned long now, const char* reason = nullptr)
{
    // "connected, but ..." = the network was joined, gateway/DNS silent (else: not reachable)
    const bool reachable = reason && !strncmp(reason, "connected", 9);
    char ssid[33];
    portENTER_CRITICAL(&changeMux);
    memcpy(ssid, changeSsid, sizeof(ssid));
    portEXIT_CRITICAL(&changeMux);
    probeGen = probeGen + 1;   // ignore late probe answers

    if (ok) {
        // Already in flash since the test started; checked against the flash copy (a write the driver skipped is written
        // again with the channel hint changed - only a scan start)
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        wifi_config_t conf;
        bool stored = false;
        char inFlash[33] = "";
        bool readable = false;
        esp_err_t e1 = ESP_FAIL, e2 = ESP_OK;
        if (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK) {
            e1 = esp_wifi_set_config(WIFI_IF_STA, &conf);
            readable = nvsStaSsid(inFlash);
            stored = readable && !strcmp(inFlash, ssid);
            if (!stored) {
                conf.sta.channel = conf.sta.channel ? 0 : (uint8_t)WiFi.channel();
                e2 = esp_wifi_set_config(WIFI_IF_STA, &conf);
                readable = nvsStaSsid(inFlash);
                stored = readable && !strcmp(inFlash, ssid);
            }
        }
        if (stored) dbgSerial.printf("WiFi: connected to '%s', IP %s - stored\n", ssid, WiFi.localIP().toString().c_str());
        else dbgSerial.printf("WiFi: connected to '%s', IP %s - NOT stored in flash (set_config %s / %s, flash copy %s '%s')\n", ssid,
                              WiFi.localIP().toString().c_str(), esp_err_to_name(e1), esp_err_to_name(e2), readable ? "reads" : "unreadable", inFlash);
        setChangeResult(WIFI_CHG_SWITCHED, ssid, WiFi.localIP().toString().c_str());
        wifiState = WifiState::Up;
        apSetupJoined();   // set up from the setup access point: it closes, the wizard goes on in this network
    } else {
        char prevSsid[33];
        prevSsidText(prevSsid);
        WiFi.disconnect();
        restorePrevWifiConfig();
        setChangeResult(reachable ? WIFI_CHG_FAIL_NO_NET : WIFI_CHG_FAIL_UNREACHABLE, ssid, prevSsid);
        if (prevSsid[0]) {
            prepareSta();
            WiFi.begin();
            dbgSerial.printf("WiFi: '%s' %s - back to '%s'\n", ssid, reason, prevSsid);
            wifiState     = WifiState::Connecting;
        } else {   // there was none: station off again, the setup / own access point alone
            WiFi.mode(apIsActive() ? WIFI_AP : WIFI_OFF);
            dbgSerial.printf("WiFi: '%s' %s - no network stored, as before\n", ssid, reason);
            wifiState     = WifiState::Idle;
        }
        wifiStateAtMs = now;
    }
    changeTesting = false;
}

void pollWifi(unsigned long now)
{
    if (!gCfg.wifiEn) {
        changePending = false;
        if (changeTesting) {
            // test cut short: the tested network must not end up in flash
            probeGen = probeGen + 1;
            restorePrevWifiConfig();
            changeTesting = false;
        }
        if (wifiState != WifiState::Idle) {
            if (mqttClient.connected()) mqttClient.disconnect();
            WiFi.disconnect(true);
            wifiState = WifiState::Idle;
        }
        apPoll(false);   // closes the own access point
        return;
    }

    // Own access point (wifi_ap.h) first: in mode "always" it brings the
    // radio up, and only then is it known whether a station network is stored.
    apPoll(wifiState == WifiState::Up);

    if (changePending && wifiState != WifiState::Testing && now - changeRequestedMs >= WIFI_CHANGE_DELAY_MS)
        startWifiTest(now);

    switch (wifiState) {
        case WifiState::Idle: {
            if (!apStaConnectAllowed(apStationUsed(), apSetupActive())) break;   // AP only, or the setup AP is open (wifi_ap_logic.h)
            bool useStaticIp = prepareSta();
            lastDisconnectReason = 0;
            WiFi.begin();
            dbgSerial.printf("WiFi: connecting (%s)...\n",
                              useStaticIp ? ("static IP " + String(gCfg.staticIp)).c_str() : "DHCP");
            wifiState     = WifiState::Connecting;
            wifiStateAtMs = now;
            break;
        }

        case WifiState::Connecting:
            if (WiFi.status() == WL_CONNECTED) {
                dbgSerial.printf("WiFi connected, IP %s\n", WiFi.localIP().toString().c_str());
                wifiLastError = ConnErr();
                wifiState = WifiState::Up;
            } else if (now - wifiStateAtMs > WIFI_CONNECT_TIMEOUT_MS) {
                const uint8_t reason = lastDisconnectReason;
                ConnErr e;
                e.kind = connErrFromWifiReason(reason);
                e.codeKind = CC_WIFI;
                e.code = reason;
                wifiLastError = e;
                char text[400];
                connErrSentence(e, LANG_EN, WiFi.SSID().c_str(), nullptr, text, sizeof(text));
                dbgSerial.printf("WiFi %s\n", text);
                dbgSerial.printf("WiFi: %s, backing off %lus\n", disconnectReasonText(reason),
                                 (apIsActive() ? AP_STA_RETRY_MS : WIFI_BACKOFF_MS) / 1000);
                // while the own AP runs: less often (a connect attempt scans and takes the AP off its channel)
                wifiBackoffUntilMs = now + (apIsActive() ? AP_STA_RETRY_MS : WIFI_BACKOFF_MS);
                wifiState = WifiState::Backoff;
            }
            break;

        case WifiState::Up:
            if (WiFi.status() != WL_CONNECTED) {
                dbgSerial.printf("WiFi connection lost, backing off %lus\n", WIFI_DROP_BACKOFF_MS / 1000);
                if (mqttClient.connected()) mqttClient.disconnect();
                wifiBackoffUntilMs = now + WIFI_DROP_BACKOFF_MS;
                wifiState = WifiState::Backoff;
            }
            break;

        case WifiState::Backoff:
            if ((long)(now - wifiBackoffUntilMs) >= 0) wifiState = WifiState::Idle;   // wrap-safe
            break;

        case WifiState::Testing:
            if (probeOk) {
                finishWifiTest(true, now);
            } else if (now - wifiStateAtMs > WIFI_CHANGE_TEST_MS) {
                finishWifiTest(false, now, probeStarted
                    ? "connected, but neither the gateway nor DNS answered (wrong network settings or no internet?)"
                    : "not reachable within 60 s (check the network name and password)");
            } else if (WiFi.status() == WL_CONNECTED) {
                if (!probeStarted) {
                    dbgSerial.printf("WiFi: test network connected, IP %s - checking gateway/DNS\n",
                                     WiFi.localIP().toString().c_str());
                    probeStarted   = true;
                    probeStartedMs = now;
                    startProbe();
                } else if (now - probeStartedMs > WIFI_PROBE_TIMEOUT_MS) {
                    finishWifiTest(false, now,
                        "connected, but neither the gateway nor DNS answered (wrong network settings or no internet?)");
                }
            }
            break;
    }
}

// Network sensors (net_sensor.h): their topics, and a buffer that holds
// another node's <prefix>/data (PubSubClient drops a larger message).
void netSubscriptions(bool connected)
{
    if (!mqttClient.connected()) return;
    if (netMqttWanted() && mqttClient.getBufferSize() < NET_MQTT_BUFFER) mqttClient.setBufferSize(NET_MQTT_BUFFER);
    netMqttService(connected, [](const char* t) { return mqttClient.subscribe(t); },
                   [](const char* t) { return mqttClient.unsubscribe(t); });
}


// Why the MQTT connect failed, in plain words (conn_error.h). rc -2 means the
// TCP or TLS connection did not open - PubSubClient / WiFiClient give no
// reason, so a test connection to the broker finds it (refused, no answer,
// unreachable, DNS, out of sockets) and the address actually used; when that
// one works, a TLS client's error tells handshake from certificate.
// brokerIp: the address the connect used (resolved once by pollMqtt()): the probe needs no second DNS lookup.
ConnErr mqttConnectError(int rc, const IPAddress& brokerIp)
{
    ConnErr e;
    e.codeKind = CC_MQTT;
    e.code = rc;
    e.port = (uint16_t)gCfg.mqttPort;
    e.kind = connErrFromMqttRc(rc);
    e.ip = (uint32_t)brokerIp;
    if (rc != MQTT_CONNECT_FAILED) return e;
    const ConnErr p = connProbe(brokerIp.toString().c_str(), (uint16_t)gCfg.mqttPort, MQTT_PROBE_TIMEOUT_MS);
    e.ip = p.ip;
    e.sysKind = p.sysKind;
    e.sys = p.sys;
    if (p.kind != CE_NONE) {
        e.kind = p.kind == CE_REFUSED ? CE_REFUSED_MQTT : p.kind;
        return e;
    }
    if (gCfg.mqttTlsMode != MQTT_TLS_NONE) {
        char msg[80];
        const int t = secureClient.lastError(msg, sizeof(msg));
        if (t) { e.kind = connErrFromTls(t); e.sysKind = CS_TLS; e.sys = t; return e; }
    }
    e.kind = CE_RETRY_OK;
    return e;
}

// A failed connect: the outputs' status and the log in plain words (conn_error.h).
void reportMqttFail(const ConnErr& e)
{
    outReport(OUT_MQTT, false, e.code, connErrShort(e.kind), &e);
    char target[96], text[640];
    connErrTarget(gCfg.mqttHost, (uint16_t)gCfg.mqttPort, e.ip, target, sizeof(target));
    connErrSentence(e, LANG_EN, target, nullptr, text, sizeof(text));
    const bool netSide = e.kind == CE_TIMEOUT || e.kind == CE_UNREACHABLE;   // with a fixed IP: the node's own settings
    dbgSerial.printf("MQTT broker %s\n", text);
    dbgSerial.printf("MQTT: retry in %lus%s%s%s%s%s%s\n", mqttBackoff.retryMs() / 1000,
                     netSide ? " (this node: " : "", netSide ? WiFi.localIP().toString().c_str() : "",
                     netSide ? ", mask " : "", netSide ? WiFi.subnetMask().toString().c_str() : "",
                     netSide ? ", gateway " : "", netSide ? (WiFi.gatewayIP().toString() + ")").c_str() : "");
}

void pollMqtt(unsigned long now)
{
    if (!gCfg.wifiEn || !gCfg.mqttEn || wifiState != WifiState::Up) return;

    if (mqttClient.connected()) {
        mqttBackoff.stillConnected(now);
        mqttClient.loop();
        netSubscriptions(false);   // network sensors: topics changed in the settings
        // alarm states (retained) and events (alarms.h)
        alarmsMqttService([](const char* t, const char* p, bool retain) {
            return mqttClient.publish(t, (const uint8_t*)p, strlen(p), retain); }, topicPrefix(), alarmsMqttAll);
        alarmsMqttAll = false;
        static uint32_t vmGenSeen = 0;
        const uint32_t vmNow = vmGen();
        static int haSysSeen = -1;
        const bool selectionChanged = vmNow != vmGenSeen || (haSysSeen >= 0 && haSysSeen != gCfg.haSystemEn);   // a value selected / deselected for an output, the System values switch: the entities follow
        vmGenSeen = vmNow;
        haSysSeen = gCfg.haSystemEn;
        static int haDiscSeen = -1;
        const bool discChanged = haDiscSeen >= 0 && haDiscSeen != gCfg.haDiscEn;   // discovery switched on / off: everything announced again / removed, as after a reconnect
        haDiscSeen = gCfg.haDiscEn;
        if (discChanged) { haRfConnected(); vhConnected(); }
        if (alarmsConfigChanged() || selectionChanged || discChanged) publishHomeAssistantDiscovery();   // rules renamed, added, deleted
        else haGroupsCheck();   // a value group seen for the first time, a source set to / from Off
        if (haUnits.changed(gCfg.unitSystem, gCfg.windUnitMs, gCfg.cloudBaseFt)) {   // the units of the entities changed: announce all again, as after a reconnect
            publishHomeAssistantDiscovery();
            haRfConnected();
            vhConnected();
        }
        { const HaDiscOut o = haDiscOut(); haDiscoveryStep(o, HA_DISC_PER_PASS); }   // the node's own configs, a few per pass
        if (now - lastHaRfPollMs >= HA_RF_POLL_MS) {
            lastHaRfPollMs = now;
            haRfPoll(haRfOut(), HA_RF_CONFIGS_PER_POLL);
            haValuesPoll();
        }
        return;
    }

    mqttBackoff.sessionLost(now);
    if (!mqttBackoff.attemptAllowed(now)) return;
    mqttBackoff.attemptStarted(now);

    switch (gCfg.mqttTlsMode) {
        case MQTT_TLS_VERIFY:
            // "verified" without a CA certificate: no connection (never a silent fall-back to unverified TLS)
            if (gCfg.mqttCaCert[0] == '\0') {
                mqttBackoff.attemptFailed();
                outReport(OUT_MQTT, false, 0, "verified TLS: no CA certificate");   // shown with its own hint (settings)
                dbgSerial.println("MQTT: security 'verified' but no CA certificate configured - not connecting.");
                return;
            }
            secureClient.setCACert(gCfg.mqttCaCert);
            mqttClient.setClient(secureClient);
            break;
        case MQTT_TLS_INSECURE:
            secureClient.setInsecure();
            mqttClient.setClient(secureClient);
            break;
        case MQTT_TLS_NONE:
        default:
            mqttClient.setClient(plainClient);
            break;
    }
    // TLS: the handshake needs ~50 KB for a moment - only with enough memory and no heavy web page (tls_gate.h);
    // held until connect() returns. Waiting is no failure: tried again in 10 s, the backoff steps stay.
    std::optional<TlsSession> tls;
    if (gCfg.mqttTlsMode != MQTT_TLS_NONE) {
        tls.emplace("MQTT");
        if (!tls->ok()) { mqttBackoff.attemptDeferred(now, 10000UL); return; }
    }
    buildTopics();
    // The broker's address, looked up once: a name that does not resolve is reported as such (no connect, no test connection);
    // the plain client connects to the address, TLS by the name (certificate check, SNI; the lookup is cached by then).
    IPAddress brokerIp;
    if (!dnsResolve(gCfg.mqttHost, brokerIp)) {   // with a time limit (dns_resolve.h): this runs in loop()
        mqttBackoff.attemptFailed();
        ConnErr e;
        e.codeKind = CC_MQTT;
        e.code = MQTT_CONNECT_FAILED;
        e.port = (uint16_t)gCfg.mqttPort;
        e.kind = CE_DNS;
        reportMqttFail(e);
        return;
    }
    if (gCfg.mqttTlsMode == MQTT_TLS_NONE) mqttClient.setServer(brokerIp, (uint16_t)gCfg.mqttPort);
    else                                   mqttClient.setServer(gCfg.mqttHost, (uint16_t)gCfg.mqttPort);

    // LWT: broker publishes "offline" (retained) on topicAvail if the
    // connection drops uncleanly, so HA shows entities unavailable instantly
    // instead of freezing on the last known value.
    const bool connected = (gCfg.mqttUser[0] != '\0')
        ? mqttClient.connect(mqttClientId(), gCfg.mqttUser, gCfg.mqttPass,
                              topicAvail, 0, true, AVAIL_OFFLINE)
        : mqttClient.connect(mqttClientId(),
                              topicAvail, 0, true, AVAIL_OFFLINE);

    tls.reset();   // the handshake is over: the session's buffers stay, the "TLS request running" mark goes
    if (connected) {
        mqttBackoff.connected(millis());   // after connect(): its (TLS) handshake time is not session time
        dbgSerial.printf("MQTT connected as '%s', topic prefix '%s'\n", mqttClientId(), topicPrefix());
        mqttClient.publish(topicAvail, AVAIL_ONLINE, /*retain=*/true);
        if (gCfg.mqttCtrlEn) mqttClient.subscribe(topicCmd);
        netSubscriptions(true);
        publishHomeAssistantDiscovery();
        haUnits.announced(gCfg.unitSystem, gCfg.windUnitMs, gCfg.cloudBaseFt);
        haRfConnected();          // per-sensor devices: announced again by haRfPoll()
        vhConnected();            // selected values: announced again by haValuesPoll()
        pvConnected();            // per-value meta topics: published again
        alarmsMqttAll = true;     // all alarm states again (retained)
        lastHaRfPollMs = now;
    } else {
        mqttBackoff.attemptFailed();
        reportMqttFail(mqttConnectError(mqttClient.state(), brokerIp));
    }
}

} // namespace

void wifiMqttSetup()
{
    // Reason of the last failed attempt for the connect-timeout log line
    WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
        lastDisconnectReason = info.wifi_sta_disconnected.reason;
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    mqttClient.setCallback(handleCommandMessage);
    // milliseconds: on Arduino-ESP32 3.x setTimeout() is Stream's read timeout
    // (ms) and no longer the client's connect timeout in seconds
    plainClient.setConnectionTimeout(MQTT_CONNECT_TIMEOUT_MS);
    secureClient.setConnectionTimeout(MQTT_CONNECT_TIMEOUT_MS);
    secureClient.setHandshakeTimeout(MQTT_HANDSHAKE_TIMEOUT_S);
    mqttClient.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
}

bool wifiIsConnected() { return wifiState == WifiState::Up; }
bool wifiHasStoredNetwork()
{
    wifi_config_t c;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK) return c.sta.ssid[0] != 0;   // the driver's stored config (the settings / wizard stored it there)
    char s[33];
    return nvsStaSsid(s) && s[0];
}
ConnErr wifiLastConnectError() { return wifiLastError; }

bool wifiRequestChange(const char* ssid, const char* pass, bool test, bool dhcp)
{
    size_t sl = strlen(ssid), pl = strlen(pass);
    if (sl < 1 || sl > 32 || (pl != 0 && (pl < 8 || pl > 63))) return false;
    portENTER_CRITICAL(&changeMux);
    strlcpy(changeSsid, ssid, sizeof(changeSsid));
    strlcpy(changePass, pass, sizeof(changePass));
    changeNoTest      = !test;
    changeDhcp        = dhcp;
    changeResult      = WifiChangeOutcome();
    changeRequestedMs = millis();
    changePending     = true;
    portEXIT_CRITICAL(&changeMux);
    return true;
}

bool wifiChangeBusy() { return changePending || changeTesting; }

bool wifiStoreOnly(const char* ssid, const char* pass)
{
    const size_t sl = strlen(ssid), pl = strlen(pass);
    if (sl < 1 || sl > 32 || (pl != 0 && (pl < 8 || pl > 63))) return false;
    wifi_config_t c = {};
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return false;   // the driver runs (the setup access point is up)
    memset(c.sta.ssid, 0, sizeof(c.sta.ssid));
    memset(c.sta.password, 0, sizeof(c.sta.password));
    memcpy(c.sta.ssid, ssid, sl);
    memcpy(c.sta.password, pass, pl);
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK) return false;
    dbgSerial.printf("WiFi: '%s' stored for the next start (Wi-Fi is off now)\n", ssid);
    return true;
}

WifiChangeOutcome wifiChangeResult()
{
    portENTER_CRITICAL(&changeMux);
    WifiChangeOutcome r = changeResult;
    portEXIT_CRITICAL(&changeMux);
    return r;
}

String wifiCurrentPassword()
{
    wifi_config_t conf;
    if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) return String();
    char pass[sizeof(conf.sta.password) + 1];
    memcpy(pass, conf.sta.password, sizeof(conf.sta.password));
    pass[sizeof(conf.sta.password)] = '\0';   // a 64-char PSK has no terminator
    return String(pass);
}
bool mqttIsConnected() { return gCfg.mqttEn && mqttConnectedForOtherTasks.load(); }

namespace {
// loop task only
bool mqttSessionLive() { return gCfg.wifiEn && gCfg.mqttEn && wifiState == WifiState::Up && mqttClient.connected(); }
void refreshMqttConnectedFlag() { mqttConnectedForOtherTasks.store(mqttSessionLive()); }
}

void wifiMqttPoll()
{
    const unsigned long now = millis();
    pollWifi(now);
    pollMqtt(now);
    refreshMqttConnectedFlag();
}

void mqttRfSensorNow(uint32_t rfId)
{
    if (!gCfg.wifiEn || !gCfg.mqttEn || !rfTableOn() || !mqttClient.connected()) return;
    const int n = haRfPublishStates(haRfOut(), rfId);
    dbgSerial.printf("MQTT: sensor %08lX published at once (%d)\n", (unsigned long)rfId, n);
}

void mqttPublishTelemetry(const PathValues* pv)
{
    if (!mqttSessionLive()) return;

    JsonDocument doc(psramJsonAllocator());
    buildJsonPayload(doc, pv);
    // the selection of MQTT (and of Home Assistant, whose entities read this document): the named fields, then the generic values
    // (value_out.h): "values": {"<sensor>": {"<key>": number}}; nothing selected = no member
    outFilterTelemetry(doc, obMask(OB_MQTT) | obMask(OB_HA));
    outAddValues(doc, obMask(OB_MQTT) | obMask(OB_HA));
    if (doc.overflowed()) {
        dbgSerial.println("MQTT telemetry: JSON allocation failed; not published.");
        return;
    }
    // Streamed straight into the connection (beginPublish + 512-byte
    // chunks): with 32 wireless sensors the document is ~5 KB, and neither a
    // serialized copy nor a PubSubClient buffer of that size is needed.
    size_t n = measureJson(doc);
    bool ok = n + strlen(topicData) + 2 <= UINT16_MAX && mqttClient.beginPublish(topicData, (unsigned)n, false);
    if (ok) {
        MqttChunkedPrint out(mqttClient);
        serializeJson(doc, out);
        out.flush();
        ok = out.written() == n && mqttClient.endPublish();
        if (!ok) mqttClient.disconnect();   // a cut-off packet: the stream is out of step, reconnect
    }
    refreshMqttConnectedFlag();
    dbgSerial.printf("MQTT publish to '%s' (%u bytes): %s\n", topicData, (unsigned)n, ok ? "OK" : "FAILED");
    outReport(OUT_MQTT, ok, ok ? 0 : mqttClient.state(), "publish failed");
    doc.clear();   // free before the per-sensor documents
    if (!ok) return;
    // one topic per received wireless sensor: <prefix>/rf/<ID> (Home Assistant
    // devices of the listed sensors read from it, ha_rf.h)
    if (rfTableOn()) haRfPublishStates(haRfOut());
    // the option "one topic per value" (pv_topics.h): <prefix>/station/<key>, <prefix>/sensors/<custom ID>/<key> (a plain number, retained
    // with "keep the last value") and the description of each under <prefix>/meta/...; the values MQTT has selected, in the device units
    // (the same selection and numbers as the data document). What the options no longer want is cleared at the end.
    const PvOut pvo{ topicPrefix(), haRfPublish, nullptr, pvSelected };
    pvBegin();
    if (gCfg.mqttPerValue) outForEach(OB_MQTT, [&](const OutItem& it) { pvValue(pvo, it, true, gCfg.mqttPvRetain != 0); });
    pvEnd(pvo, gCfg.mqttPerValue != 0, gCfg.mqttPerValue && gCfg.mqttPvRetain);
}
