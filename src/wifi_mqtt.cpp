#include "wifi_mqtt.h"
#include "psram_json.h"
#include "out_status.h"
#include "astro.h"
#include "alarms.h"
#include "series.h"
#include "mqtt_session.h"
#include "globals.h"
#include "params.h"
#include "board_io.h"
#include "sources.h"
#include "json_payload.h"
#include "uv_calibration.h"
#include "units.h"
#include "generated_version.h"
#include "serial_log.h"
#include "api_info.h"
#include "ha_rf.h"
#include "ha_groups.h"
#include "wifi_ap.h"
#include "net_sensor.h"
#include "rf_sensors.h"
#include "sensors.h"
#include "i2c_extra.h"
#include "gh_update.h"
#include "ota_upload.h"

#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <ping/ping_sock.h>
#include <lwip/dns.h>
#include <lwip/tcpip.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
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

bool haDiscoveryFailed = false;   // one config of the current discovery run failed (out_status.h)
bool alarmsMqttAll = true;       // publish all alarm states (again) on the next service call

// Entities of a function that is switched off are removed (an empty retained
// config), not just left without values: while a DiscoveryCondition that is
// false is in scope, publishDiscoveryEntity() clears the entity's config.
// Conditions nest (an inner one only counts while the outer one holds).
bool discoveryWanted = true;
struct DiscoveryCondition {
    explicit DiscoveryCondition(bool wanted) : outer_(discoveryWanted) { discoveryWanted = outer_ && wanted; }
    ~DiscoveryCondition() { discoveryWanted = outer_; }
    DiscoveryCondition(const DiscoveryCondition&) = delete;
    DiscoveryCondition& operator=(const DiscoveryCondition&) = delete;
private:
    bool outer_;
};

const char* discoveryStateTopic = nullptr;   // != nullptr: the entity's own state topic, no value template

// An empty retained config: HA removes the entity.
void publishDiscoveryRemove(const char* configTopic)
{
    if (!mqttClient.publish(configTopic, (const uint8_t*)"", 0, /*retain=*/true)) {
        outReport(OUT_HA, false, mqttClient.state(), "publish failed");
        haDiscoveryFailed = true;
    }
}

// Adds availability and the shared HA "device" (all entities group together)
// to `doc` and publishes it retained on `configTopic`.
void publishDiscoveryDoc(const char* configTopic, const char* key, JsonDocument& doc)
{
    doc["availability_topic"]    = topicAvail;
    doc["payload_available"]     = AVAIL_ONLINE;
    doc["payload_not_available"] = AVAIL_OFFLINE;
    JsonObject device = doc["device"].to<JsonObject>();
    JsonArray  ids     = device["identifiers"].to<JsonArray>();
    ids.add(mqttClientId());
    device["name"]         = gCfg.deviceName[0] != '\0' ? gCfg.deviceName : mqttClientId();
    device["manufacturer"] = "DIY";
    device["model"]        = "Universal Weather Node";
    device["sw_version"]   = FIRMWARE_VERSION;

    // measured first: serializeJson() into a too small buffer silently cuts
    // the JSON off, and HA would reject the truncated config.
    char payload[1024];
    size_t len = measureJson(doc);
    size_t packetSize = MQTT_MAX_HEADER_SIZE + 2 + strlen(configTopic) + len;
    if (doc.overflowed() || len >= sizeof(payload) ||
        (packetSize > mqttClient.getBufferSize() && !mqttClient.setBufferSize((uint16_t)packetSize))) {
        dbgSerial.printf("MQTT discovery '%s': config too large (%u bytes), skipped\n", key, (unsigned)len);
        outReport(OUT_HA, false, 0, "config too large");
        haDiscoveryFailed = true;
        return;
    }
    size_t n = serializeJson(doc, payload, sizeof(payload));
    if (!mqttClient.publish(configTopic, (const uint8_t*)payload, n, /*retain=*/true)) {
        outReport(OUT_HA, false, mqttClient.state(), "publish failed");
        haDiscoveryFailed = true;
    }
}

// Publishes one Home Assistant MQTT-discovery config (retained) for a sensor
// entity that reads `valueTemplate` out of the shared telemetry JSON on topicData.
void publishDiscoveryEntity(const char* key, const char* name, const char* unit,
                             const char* deviceClass, const char* valueTemplate, bool binary = false,
                             const char* stateClass = nullptr)
{
    char configTopic[160];
    snprintf(configTopic, sizeof(configTopic), "%s/%s/%s/%s/config",
             HA_DISCOVERY_PREFIX, binary ? "binary_sensor" : "sensor", mqttClientId(), key);
    if (!discoveryWanted) { publishDiscoveryRemove(configTopic); return; }   // switched off: the entity is removed

    char uniqueId[80];
    snprintf(uniqueId, sizeof(uniqueId), "%s_%s", mqttClientId(), key);

    JsonDocument doc(psramJsonAllocator());
    doc["name"]                 = name;
    doc["unique_id"]            = uniqueId;
    doc["state_topic"]          = discoveryStateTopic ? discoveryStateTopic : topicData;
    if (valueTemplate) doc["value_template"] = valueTemplate;
    if (unit && unit[0])        doc["unit_of_measurement"] = unit;
    if (binary) { doc["payload_on"] = "ON"; doc["payload_off"] = "OFF"; }
    if (deviceClass && deviceClass[0]) doc["device_class"] = deviceClass;
    if (stateClass && stateClass[0])   doc["state_class"]  = stateClass;
    publishDiscoveryDoc(configTopic, key, doc);
}

// The HA `update` entity "Firmware" (GitHub issue #4): installed / latest
// version out of the telemetry JSON's firmwareUpdate. With MQTT commands on,
// HA's Install sends {"cmd":"installUpdate"}: the node installs the offered
// GitHub release (SHA-256 checked) like the web page's button.
void publishUpdateEntity()
{
    char configTopic[160];
    snprintf(configTopic, sizeof(configTopic), "%s/update/%s/firmware/config", HA_DISCOVERY_PREFIX, mqttClientId());
    if (!discoveryWanted) { publishDiscoveryRemove(configTopic); return; }

    char uniqueId[80];
    snprintf(uniqueId, sizeof(uniqueId), "%s_firmware", mqttClientId());
    char repo[GH_REPO_LEN] = "";
    ghRepoFromUpdateUrl(gCfg.updateUrl, repo, sizeof(repo));
    char tpl[384];
    snprintf(tpl, sizeof(tpl),
             "{%% set l = value_json.firmwareUpdate | default('') %%}"
             "{\"installed_version\":\"%s\",\"latest_version\":\"{{ l if l else '%s' }}\""
             "%s%s%s}",
             FIRMWARE_VERSION, FIRMWARE_VERSION,
             repo[0] ? "{% if l %},\"release_url\":\"https://github.com/" : "",
             repo,
             repo[0] ? "/releases/tag/{{ l }}\"{% endif %}" : "");

    JsonDocument doc(psramJsonAllocator());
    doc["name"]           = "Firmware";
    doc["unique_id"]      = uniqueId;
    doc["device_class"]   = "firmware";
    doc["state_topic"]    = topicData;
    doc["value_template"] = tpl;
    if (gCfg.mqttCtrlEn) {
        doc["command_topic"]   = topicCmd;
        doc["payload_install"] = "{\"cmd\":\"installUpdate\"}";
    }
    publishDiscoveryDoc(configTopic, "firmware", doc);
}

// HA state classes: "measurement" gives a numeric entity long-term
// statistics; "total_increasing" is a counter / sum whose decrease starts a
// new cycle (daily / weekly sums, totals since start). ("total" would need last_reset.)
constexpr const char* SC_MEASUREMENT = "measurement";
constexpr const char* SC_TOTAL_INCREASING = "total_increasing";

// "{{ (value_json.<parent> | default({})).<child> | default(None) }}": a value
// inside an object of the telemetry JSON that may be missing as a whole (an
// attribute of an undefined parent would be a template error in HA).
const char* nestedTemplate(char* out, size_t len, const char* parent, const char* child)
{
    snprintf(out, len, "{{ (value_json.%s | default({})).%s | default(None) }}", parent, child);
    return out;
}

// Publishes discovery configs for every entity whose function is currently
// enabled (and removes those of disabled functions), so HA doesn't show
// entities for hardware that isn't in use. Safe/idempotent to call again on
// every reconnect (retained). Entities that depend only on a detected sensor
// (BME280) are not removed when it is missing at a reconnect - they show as
// unavailable until it is back.
// Value groups for the discovery (ha_groups.h): seen (NVS, loaded once) and
// the wanted set the last discovery run announced.
int16_t  haSeen = -1;            // -1 = not loaded yet
uint8_t  haWantedAnnounced = 0;
uint32_t haGroupsCycle = 0;      // gSrcCycleCount of the last check

uint8_t haGroupsWantedNow()
{
    if (haSeen < 0) haSeen = loadHaGroupsSeen();
    bool off[SG_COUNT];
    for (int g = 0; g < SG_COUNT; g++) off[g] = gCfg.srcSel[g] == SRC_OFF;
    return haGroupsWanted((uint8_t)haSeen, off);
}

void publishHomeAssistantDiscovery();

// Further I2C sensors (sensors.h I2cExtra) seen since the start: their
// entities are announced when one answers for the first time and stay (an
// unplugged one shows as unavailable). Bits: sky, CO2, power, inputs 1-4.
uint8_t i2cSeen = 0;
uint8_t i2cNowBits()
{
    uint8_t b = (gI2c.skyOk ? 1 : 0) | (gI2c.co2Ok ? 2 : 0) | (gI2c.powerOk ? 4 : 0);
    for (int ch = 0; ch < ADS_CHANNELS; ch++) if (gI2c.ainOk[ch]) b |= (uint8_t)(8 << ch);
    return b;
}

// Once per source cycle: a group delivering for the first time is stored and
// announced at once (a new wireless sensor with more values, a source set back
// from Off); a source set to Off removes its group.
void haGroupsCheck()
{
    if (gSrcCycleCount == haGroupsCycle) return;
    haGroupsCycle = gSrcCycleCount;
    if (haSeen < 0) haSeen = loadHaGroupsSeen();
    HaGroupsNow n;
    n.temp = gSrc.tempValid;  n.hum = gSrc.humValid;
    n.wind = srcActive(SG_WIND);  n.rain = srcActive(SG_RAIN);
    n.uv = gSrc.uvBoard || gSrc.uvRadio;  n.light = gSrc.lightValid;  n.press = gSrc.pressValid;
    const uint8_t seen = (uint8_t)haSeen | haGroupsDelivering(n);
    if (seen != (uint8_t)haSeen) {
        haSeen = seen;
        saveHaGroupsSeen(seen);
    }
    const uint8_t i2c = i2cSeen | i2cNowBits();
    if (haGroupsWantedNow() != haWantedAnnounced || i2c != i2cSeen) publishHomeAssistantDiscovery();
}

void publishHomeAssistantDiscovery()
{
    haDiscoveryFailed = false;
    discoveryWanted = true;
    // HA's unit_of_measurement wants the degree sign for temperature; the
    // JSON payload's own unit fields (tempUnit etc., see json_payload.cpp)
    // stay plain ASCII ("C"/"F") since they're just machine-readable labels.
    const char* tempUnit = (gCfg.unitSystem == 1) ? "\xC2\xB0" "F" : "\xC2\xB0" "C";
    const char* windUnit = windSpeedUnitLabel(gCfg);
    const char* rainUnit = rainUnitLabel(gCfg);
    const char* rainRateUnit = rainRateUnitLabel(gCfg);
    const char* pressureUnit = pressureUnitLabel(gCfg);
    char tmpl[96];

    // Wireless sensors: a group is announced once a source delivered it
    // (ha_groups.h, sticky in NVS - not removed while a sensor is silent or
    // before the first packet after a start), not while its source is Off.
    const bool rf = rfTableOn();
    const uint8_t wanted = haGroupsWantedNow();
    haWantedAnnounced = wanted;
    auto rfHas = [&](uint8_t bit) { return rf && (wanted & bit); };
    {
        const DiscoveryCondition wind(gCfg.windEn || rfHas(HG_WIND));
        publishDiscoveryEntity("wind_dir", "Wind Direction", "\xC2\xB0", nullptr,
                                "{{ value_json.windDirDeg | default(None) }}");
        publishDiscoveryEntity("wind_speed", "Wind Speed", windUnit, "wind_speed",
                                "{{ value_json.windSpeed | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("wind_gust", "Wind Gust", windUnit, "wind_speed",
                                "{{ value_json.windGust | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("gust_max_today", "Gust Max Today", windUnit, "wind_speed",
                                "{{ value_json.gustMaxToday | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("wind_dir_text", "Wind Direction (compass)", nullptr, nullptr,
                                "{{ value_json.windDirText | default(None) }}");
        publishDiscoveryEntity("wind_speed_10min", "Wind Speed (10 min)", windUnit, "wind_speed",
                                "{{ value_json.windSpeed10min | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("wind_gust_10min", "Wind Gust (10 min)", windUnit, "wind_speed",
                                "{{ value_json.windGust10min | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("wind_dir_10min", "Wind Direction (10 min)", "\xC2\xB0", nullptr,
                                "{{ value_json.windDir10min | default(None) }}");
        publishDiscoveryEntity("beaufort", "Beaufort", "Bft", nullptr,
                                "{{ value_json.beaufort | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("wind_run_today", "Wind Run Today", gCfg.unitSystem == 1 ? "mi" : "km", "distance",
                                "{{ value_json.windRunToday | default(None) }}", false, SC_TOTAL_INCREASING);
    }
    {
        const DiscoveryCondition rain(gCfg.rainEn || rfHas(HG_RAIN));
        publishDiscoveryEntity("rain_rate", "Rain Rate", rainRateUnit, "precipitation_intensity",
                                "{{ value_json.rainRate | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("rain_mm", "Rain (cycle)", rainUnit, "precipitation",
                                "{{ value_json.rain | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("rain_since_start", "Rain Since Start", rainUnit, "precipitation",
                                "{{ value_json.rainSinceStart | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("rain_1h", "Rain Last Hour", rainUnit, "precipitation",
                                "{{ value_json.rain1h | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("rain_24h", "Rain Last 24 h", rainUnit, "precipitation",
                                "{{ value_json.rain24h | default(None) }}", false, SC_MEASUREMENT);
        // Sums that restart at 0 each day / week / month / year: exactly HA's
        // "total_increasing" (a decrease = new meter cycle).
        publishDiscoveryEntity("rain_today", "Rain Today", rainUnit, "precipitation",
                                "{{ value_json.rainToday | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("rain_yesterday", "Rain Yesterday", rainUnit, "precipitation",
                                "{{ value_json.rainYesterday | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("rain_week", "Rain This Week", rainUnit, "precipitation",
                                "{{ value_json.rainWeek | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("rain_month", "Rain This Month", rainUnit, "precipitation",
                                "{{ value_json.rainMonth | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("rain_year", "Rain This Year", rainUnit, "precipitation",
                                "{{ value_json.rainYear | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("last_rain", "Last Rain", nullptr, "timestamp",
                                "{{ value_json.lastRain | default(None) }}");
        publishDiscoveryEntity("rain_event", "Rain Event", rainUnit, "precipitation",
                                "{{ value_json.rainEvent | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("rain_event_start", "Rain Event Start", nullptr, "timestamp",
                                "{{ value_json.rainEventStart | default(None) }}");
    }
    // The board air sensors (detected sensors, not a setting - never removed, see above)
    // or the wireless groups seen (ha_groups.h).
    if (boardThPresent || boardPressPresent || rf) {
        {
            const DiscoveryCondition temp(boardThPresent || rfHas(HG_TEMP));
            publishDiscoveryEntity("temp", "Temperature", tempUnit, "temperature",
                                    "{{ value_json.temp | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("temp_min_today", "Temperature Min Today", tempUnit, "temperature",
                                    "{{ value_json.tempMinToday | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("temp_max_today", "Temperature Max Today", tempUnit, "temperature",
                                    "{{ value_json.tempMaxToday | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("feels_like", "Feels Like", tempUnit, "temperature",
                                    "{{ value_json.feelsLike | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("temp_trend", "Temperature Change (1 h)", gCfg.unitSystem == 1 ? "\xC2\xB0" "F" : "K", nullptr,
                                    "{{ value_json.tempTrend1h | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("warn_frost", "Frost", nullptr, "cold",
                                    "{{ 'ON' if value_json.warnings is defined and value_json.warnings.frost else 'OFF' }}", true);
            {   // humidity and the values derived from it
                const DiscoveryCondition hum(boardThPresent || rfHas(HG_HUM));
                publishDiscoveryEntity("humidity", "Humidity", "%", "humidity",
                                        "{{ value_json.humidityPct | default(None) }}", false, SC_MEASUREMENT);
                publishDiscoveryEntity("dew_point", "Dew Point", tempUnit, "temperature",
                                        "{{ value_json.dewPoint | default(None) }}", false, SC_MEASUREMENT);
                publishDiscoveryEntity("vpd", "Vapour Pressure Deficit", "kPa", "pressure",
                                        "{{ value_json.vpd | default(None) }}", false, SC_MEASUREMENT);
                publishDiscoveryEntity("cloud_base", "Cloud Base", gCfg.unitSystem == 1 ? "ft" : "m", "distance",
                                        "{{ value_json.cloudBase | default(None) }}", false, SC_MEASUREMENT);
                publishDiscoveryEntity("warn_fog", "Fog / Dew", nullptr, "moisture",
                                        "{{ 'ON' if value_json.warnings is defined and value_json.warnings.fog else 'OFF' }}", true);
                publishDiscoveryEntity("warn_sultry", "Sultry", nullptr, "heat",
                                        "{{ 'ON' if value_json.warnings is defined and value_json.warnings.sultry else 'OFF' }}", true);
            }
        }
        {
            const DiscoveryCondition press(boardPressPresent || rfHas(HG_PRESS));
            publishDiscoveryEntity("pressure_abs", "Pressure (absolute)", pressureUnit, "pressure",
                                    "{{ value_json.pressureAbs | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("pressure_qnh", gCfg.pressReduction == 1 ? "Pressure (QFF)" : "Pressure (QNH)", pressureUnit, "pressure",
                                    "{{ value_json.pressureQnh | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("pressure_trend", "Pressure Change (3 h)", pressureUnit, nullptr,
                                    "{{ value_json.pressureTrend3h | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("pressure_tendency", "Pressure Tendency", nullptr, nullptr,
                                    "{{ value_json.pressureTendency | default(None) }}");
            publishDiscoveryEntity("weather_trend", "Weather Trend", nullptr, nullptr,
                                    "{{ value_json.weatherTrend | default(None) }}");
        }
    }
    {
        const DiscoveryCondition wireless(boardLightPresent || rfHas(HG_LIGHT));
        publishDiscoveryEntity("light", "Illuminance", "lx", "illuminance",
                                "{{ value_json.lightLux | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("sunshine_today", "Sunshine Today", "min", "duration",
                                "{{ value_json.sunshineTodayMin | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("sunshine_yesterday", "Sunshine Yesterday", "min", "duration",
                                "{{ value_json.sunshineYesterdayMin | default(None) }}", false, SC_MEASUREMENT);
    }
    {   // further I2C sensors (sensors.h I2cExtra)
        i2cSeen |= i2cNowBits();
        {
            const DiscoveryCondition sky(i2cSeen & 1);
            publishDiscoveryEntity("sky_temperature", "Sky Temperature", tempUnit, "temperature",
                                   "{{ value_json.i2c.skyTemp | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("cloud_cover", "Cloud Cover", "%", nullptr,
                                   "{{ value_json.i2c.cloudCoverPct | default(None) }}", false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition co2(i2cSeen & 2);
            publishDiscoveryEntity("co2", "CO2", "ppm", "carbon_dioxide",
                                   "{{ value_json.i2c.co2Ppm | default(None) }}", false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition power(i2cSeen & 4);
            publishDiscoveryEntity("dc_voltage", "Voltage", "V", "voltage",
                                   "{{ value_json.i2c.voltageV | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("dc_current", "Current", "A", "current",
                                   "{{ value_json.i2c.currentA | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("dc_power", "Power", "W", "power",
                                   "{{ value_json.i2c.powerW | default(None) }}", false, SC_MEASUREMENT);
        }
        for (int ch = 0; ch < ADS_CHANNELS; ch++) {
            AinDef d;
            ainParse(gCfg.ain[ch], d);
            const DiscoveryCondition ain((i2cSeen & (8 << ch)) && d.on());
            char key[12], name[40], tmpl[128];
            snprintf(key, sizeof(key), "analog_%d", ch + 1);
            snprintf(name, sizeof(name), "%s", d.on() ? d.name : key);
            snprintf(tmpl, sizeof(tmpl), "{{ (value_json.i2c.analog | default([]) | selectattr('input', 'eq', %d) | map(attribute='value') | first) | default(None) }}", ch + 1);
            publishDiscoveryEntity(key, name, d.unit[0] ? d.unit : nullptr, nullptr, tmpl, false, SC_MEASUREMENT);
        }
    }
    // UV index: from a wireless sensor, or from the V4 Full UV input when calibrated
    const bool uvFromInput = !rf && ioFull() && ioUvActive() && gCfg.uvIndexEn == 1 &&
                             uvCalibrationValid(gCfg.uvCalibrated == 1, gCfg.uvIndexSlope, gCfg.uvIndexOffset);
    {
        const DiscoveryCondition uv(rfHas(HG_UV) || uvFromInput);
        publishDiscoveryEntity("uv_index", "UV Index", "index", nullptr,
                                "{{ value_json.uvIndex | default(None) }}", false, SC_MEASUREMENT);
    }
    {
        const DiscoveryCondition updateCheck(gCfg.updateCheckEn);
        publishUpdateEntity();
    }
    {   // up to 4.0.11 a sensor; now the update entity above
        const DiscoveryCondition gone(false);
        publishDiscoveryEntity("firmware_update", "Firmware Update", nullptr, nullptr, nullptr);
    }
    // DS18B20 probes are hot-pluggable and only auto-detected once per uplink
    // cycle, so all 3 slots are always published; an unconnected probe just
    // shows as unavailable in HA instead of flapping the entity list (the
    // array itself is left out of the JSON while no probe is found).
    // (3 matches MAX_SENSORS_PER_BUS in main.cpp.)
    constexpr int kMaxDs18b20 = 3;
    for (int i = 0; i < kMaxDs18b20; i++) {
        char key[16], name[24];
        snprintf(key,  sizeof(key),  "ds18b20_%d", i);
        snprintf(name, sizeof(name), "Temperature Probe %d", i);
        snprintf(tmpl, sizeof(tmpl), "{{ (value_json.ds18b20 | default([]))[%d] | default(None) }}", i);
        publishDiscoveryEntity(key, name, tempUnit, "temperature", tmpl, false, SC_MEASUREMENT);
    }
    {
        const DiscoveryCondition lipo(gCfg.lipoEn);
        publishDiscoveryEntity("battery", "Battery Voltage", "V", "voltage",
                                "{{ value_json.batteryVolt | default(None) }}", false, SC_MEASUREMENT);
    }
    {   // V4 Full I/O block
        const DiscoveryCondition full(ioFull());
        {
            const DiscoveryCondition uvInput(ioUvActive());
            publishDiscoveryEntity("uv_sensor_volts", "UV Sensor Voltage", "V", "voltage",
                                    "{{ value_json.uvSensorVolts | default(None) }}", false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition wind2(gCfg.wind2Mode != 0);
            publishDiscoveryEntity("wind2_speed", "Wind 2 Speed", windUnit, "wind_speed",
                                    nestedTemplate(tmpl, sizeof(tmpl), "wind2", "speed"), false, SC_MEASUREMENT);
            publishDiscoveryEntity("wind2_gust", "Wind 2 Gust", windUnit, "wind_speed",
                                    nestedTemplate(tmpl, sizeof(tmpl), "wind2", "gust"), false, SC_MEASUREMENT);
            const DiscoveryCondition wind2Dir(ioWind2DirActive());
            publishDiscoveryEntity("wind2_dir", "Wind 2 Direction", "\xC2\xB0", nullptr,
                                    nestedTemplate(tmpl, sizeof(tmpl), "wind2", "dirDeg"));
        }
        {
            const DiscoveryCondition auxAnalog(ioAuxAinActive());
            publishDiscoveryEntity("aux_analog", "AUX Analog Input", "V", "voltage",
                                    "{{ value_json.auxAnalogV | default(None) }}", false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition auxPulses(gCfg.auxPulseEn && !gCfg.wind2Mode);
            publishDiscoveryEntity("aux_pulses", "AUX Pulses (cycle)", nullptr, nullptr,
                                    "{{ value_json.auxPulses | default(None) }}", false, SC_MEASUREMENT);
            publishDiscoveryEntity("aux_pulses_total", "AUX Pulses Total", nullptr, nullptr,
                                    "{{ value_json.auxPulsesTotal | default(None) }}", false, SC_TOTAL_INCREASING);
        }
        {
            const DiscoveryCondition heater(gCfg.heaterMode != 0);
            publishDiscoveryEntity("heater_duty", "Heater", "%", nullptr,
                                    nestedTemplate(tmpl, sizeof(tmpl), "heater", "dutyPct"), false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition fan(gCfg.fanMode != 0);
            publishDiscoveryEntity("fan_duty", "Fan", "%", nullptr,
                                    nestedTemplate(tmpl, sizeof(tmpl), "fan", "dutyPct"), false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition tacho(gCfg.tachoEn != 0);
            publishDiscoveryEntity("fan_rpm", "Fan Speed", "rpm", nullptr,
                                    nestedTemplate(tmpl, sizeof(tmpl), "fan", "rpm"), false, SC_MEASUREMENT);
        }
        {
            const DiscoveryCondition victron(gCfg.veDirectEn != 0);
            publishDiscoveryEntity("victron_battery_v", "Victron Battery Voltage", "V", "voltage",
                                    nestedTemplate(tmpl, sizeof(tmpl), "victron", "batteryV"), false, SC_MEASUREMENT);
            publishDiscoveryEntity("victron_battery_a", "Victron Battery Current", "A", "current",
                                    nestedTemplate(tmpl, sizeof(tmpl), "victron", "batteryA"), false, SC_MEASUREMENT);
            publishDiscoveryEntity("victron_pv_w", "Victron PV Power", "W", "power",
                                    nestedTemplate(tmpl, sizeof(tmpl), "victron", "pvW"), false, SC_MEASUREMENT);
            publishDiscoveryEntity("victron_yield_today", "Victron Yield Today", "kWh", "energy",
                                    nestedTemplate(tmpl, sizeof(tmpl), "victron", "yieldTodayKWh"), false, SC_TOTAL_INCREASING);
            publishDiscoveryEntity("victron_soc", "Victron State of Charge", "%", "battery",
                                    nestedTemplate(tmpl, sizeof(tmpl), "victron", "socPct"), false, SC_MEASUREMENT);
            publishDiscoveryEntity("victron_load_a", "Victron Load Current", "A", "current",
                                    nestedTemplate(tmpl, sizeof(tmpl), "victron", "loadA"), false, SC_MEASUREMENT);
        }
    }
    publishDiscoveryEntity("cpu_temp", "CPU Temperature", tempUnit, "temperature",
                            "{{ value_json.cpuTemp | default(None) }}", false, SC_MEASUREMENT);
    publishDiscoveryEntity("reset_reason", "Last Restart", nullptr, nullptr,
                            "{{ value_json.resetReason | default(None) }}");
    {
        const DiscoveryCondition debug(gCfg.debugMode != 0);
        publishDiscoveryEntity("free_heap", "Free Heap", "KiB", nullptr,
                                "{{ value_json.freeHeapKiB | default(None) }}", false, SC_MEASUREMENT);
        publishDiscoveryEntity("uptime", "Uptime", "h", nullptr,
                                "{{ value_json.uptimeH | default(None) }}", false, SC_TOTAL_INCREASING);
        publishDiscoveryEntity("cycle", "Cycle Counter", nullptr, nullptr,
                                "{{ value_json.cycle | default(None) }}", false, SC_TOTAL_INCREASING);
    }
    {   // sun / moon (astro.h): /api/data "astro", left out until the clock is set
        double lat, lon;
        const DiscoveryCondition astro(astroLocation(lat, lon));
        static const char* const ev[][2] = { { "sunrise", "Sunrise" }, { "sunset", "Sunset" },
                                             { "moonrise", "Moonrise" }, { "moonset", "Moonset" } };
        for (const auto& e : ev)
            publishDiscoveryEntity(e[0], e[1], nullptr, "timestamp", nestedTemplate(tmpl, sizeof(tmpl), "astro", e[0]));
        publishDiscoveryEntity("moon_phase", "Moon Phase", nullptr, nullptr,
                                nestedTemplate(tmpl, sizeof(tmpl), "astro", "moonPhase"));
        publishDiscoveryEntity("moon_illumination", "Moon Illumination", "%", nullptr,
                                nestedTemplate(tmpl, sizeof(tmpl), "astro", "moonIlluminationPct"), false, SC_MEASUREMENT);
    }
    {   // one sensor per custom series (series.h), object id series_<slot>; a free slot: its config removed
        char topic[160];
        for (int i = 0; i < SERIES_MAX; i++) {
            const SeriesDef d = seriesDefAt(i);
            SeriesHaEntity e;
            seriesHaEntity(i, d, gCfg.unitSystem == 1, e);
            if (i >= seriesLimit() || !d.used()) {
                snprintf(topic, sizeof(topic), "%s/sensor/%s/%s/config", HA_DISCOVERY_PREFIX, mqttClientId(), e.key);
                mqttClient.publish(topic, (const uint8_t*)"", 0, true);
                continue;
            }
            publishDiscoveryEntity(e.key, d.name, e.unit, e.deviceClass, e.tmpl, false, "measurement");
        }
    }
    {   // one binary sensor per alarm rule (alarms.h): state <prefix>/alarm/<n> ON / OFF
        std::unique_ptr<AlarmRule[]> rules(new (std::nothrow) AlarmRule[ALARM_RULES]);   // ~2 KB while announcing
        if (rules) alarmsSnapshot(rules.get(), nullptr);
        char key[16], name[40], topic[96];
        for (int i = 0; rules && i < ALARM_RULES; i++) {
            snprintf(key, sizeof(key), "alarm_%d", i + 1);
            if (rules[i].src == AS_OFF) {   // a deleted rule: entity removed
                snprintf(topic, sizeof(topic), "%s/binary_sensor/%s/%s/config", HA_DISCOVERY_PREFIX, mqttClientId(), key);
                mqttClient.publish(topic, (const uint8_t*)"", 0, true);
                continue;
            }
            snprintf(name, sizeof(name), "Alarm %s", rules[i].name[0] ? rules[i].name : alarmSrcKey(rules[i].src));
            snprintf(topic, sizeof(topic), "%s/alarm/%d", topicPrefix(), i + 1);
            discoveryStateTopic = topic;
            publishDiscoveryEntity(key, name, nullptr, "problem", nullptr, true);
            discoveryStateTopic = nullptr;
        }
    }
    publishDiscoveryEntity("send_fail_count", "Send Fail Count", nullptr, nullptr,
                            nestedTemplate(tmpl, sizeof(tmpl), "status", "sendFailCount"), false, SC_MEASUREMENT);
    if (!haDiscoveryFailed) outReport(OUT_HA, true);
}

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

// Parses a command received on the MQTT command topic and dispatches it
// into the same transport-agnostic actions the LoRaWAN downlink uses
// (see params.h). Two accepted shapes:
//   {"cmd":"resetRain"|"resetAuxPulses"|"restart"|"debugOn"|"debugOff"|"portal"|"factoryReset"}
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
        else if (!strcmp(cmd, "portal"))       cmdRequestConfigPortal();
        else if (!strcmp(cmd, "factoryReset")) cmdFactoryReset();
        else if (!strcmp(cmd, "installUpdate")) {
            char tag[24];
            const bool ok = ghInstallOffered(tag, sizeof(tag)) && !otaUploadActive() && ghInstallRequest(tag);
            dbgSerial.printf("MQTT cmd: install update -> %s\n", ok ? tag : "none offered / busy");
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

// Starts testing the requested network: the driver config goes to RAM only,
// so the stored (flash) credentials stay those of the previous network.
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

    // The previous network straight from the driver (= flash, nothing is
    // in RAM-only mode here): WiFi.SSID() is empty while not associated,
    // and a rollback to an empty config could never connect again.
    if (esp_wifi_get_config(WIFI_IF_STA, &prevConf) != ESP_OK || prevConf.sta.ssid[0] == 0) {
        dbgSerial.println("WiFi: change aborted - could not read the current network's config");
        setChangeResult(WIFI_CHG_ABORTED, ssid);
        changeTesting = false;
        return;
    }

    if (mqttClient.connected()) mqttClient.disconnect();
    WiFi.disconnect();
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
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
        // Store the working config (flash) - it is the one in use right now.
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        wifi_config_t conf;
        if (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK) esp_wifi_set_config(WIFI_IF_STA, &conf);
        dbgSerial.printf("WiFi: connected to '%s', IP %s - stored\n", ssid, WiFi.localIP().toString().c_str());
        setChangeResult(WIFI_CHG_SWITCHED, ssid, WiFi.localIP().toString().c_str());
        wifiState = WifiState::Up;
    } else {
        char prevSsid[33];
        prevSsidText(prevSsid);
        WiFi.disconnect();
        restorePrevWifiConfig();
        prepareSta();
        WiFi.begin();
        dbgSerial.printf("WiFi: '%s' %s - back to '%s'\n", ssid, reason, prevSsid);
        setChangeResult(reachable ? WIFI_CHG_FAIL_NO_NET : WIFI_CHG_FAIL_UNREACHABLE, ssid, prevSsid);
        wifiState     = WifiState::Connecting;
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
            if (!apStationUsed()) break;   // mode "always" without a station network: AP only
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
                wifiState = WifiState::Up;
            } else if (now - wifiStateAtMs > WIFI_CONNECT_TIMEOUT_MS) {
                const uint8_t reason = lastDisconnectReason;
                dbgSerial.printf("WiFi: connect attempt timed out (%s, reason %u), backing off %lus\n",
                                 disconnectReasonText(reason),
                                 (unsigned)reason, (apIsActive() ? AP_STA_RETRY_MS : WIFI_BACKOFF_MS) / 1000);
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
        const bool series = seriesDefsChangedTake();   // both taken: one discovery run for both
        if (alarmsConfigChanged() || series) publishHomeAssistantDiscovery();   // rules / series renamed, added, deleted
        else haGroupsCheck();   // a value group seen for the first time, a source set to / from Off
        if (now - lastHaRfPollMs >= HA_RF_POLL_MS) {
            lastHaRfPollMs = now;
            haRfPoll(haRfOut(), HA_RF_CONFIGS_PER_POLL);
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
                outReport(OUT_MQTT, false, 0, "verified TLS: no CA certificate");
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
    buildTopics();
    mqttClient.setServer(gCfg.mqttHost, (uint16_t)gCfg.mqttPort);

    // LWT: broker publishes "offline" (retained) on topicAvail if the
    // connection drops uncleanly, so HA shows entities unavailable instantly
    // instead of freezing on the last known value.
    const bool connected = (gCfg.mqttUser[0] != '\0')
        ? mqttClient.connect(mqttClientId(), gCfg.mqttUser, gCfg.mqttPass,
                              topicAvail, 0, true, AVAIL_OFFLINE)
        : mqttClient.connect(mqttClientId(),
                              topicAvail, 0, true, AVAIL_OFFLINE);

    if (connected) {
        mqttBackoff.connected(millis());   // after connect(): its (TLS) handshake time is not session time
        dbgSerial.printf("MQTT connected as '%s', topic prefix '%s'\n", mqttClientId(), topicPrefix());
        mqttClient.publish(topicAvail, AVAIL_ONLINE, /*retain=*/true);
        if (gCfg.mqttCtrlEn) mqttClient.subscribe(topicCmd);
        netSubscriptions(true);
        publishHomeAssistantDiscovery();
        haRfConnected();          // per-sensor devices: announced again by haRfPoll()
        alarmsMqttAll = true;     // all alarm states again (retained)
        lastHaRfPollMs = now;
    } else {
        mqttBackoff.attemptFailed();
        outReport(OUT_MQTT, false, mqttClient.state(), "connect failed");
        dbgSerial.printf("MQTT connect failed, rc=%d (retry in %lus)\n",
                      mqttClient.state(), mqttBackoff.retryMs / 1000);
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

void mqttPublishTelemetry(const PathValues* pv)
{
    if (!mqttSessionLive()) return;

    JsonDocument doc(psramJsonAllocator());
    buildJsonPayload(doc, pv);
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
}
