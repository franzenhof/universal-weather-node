#pragma once
#include <Arduino.h>
#include "wind_window.h"

// Call once from setup(), regardless of wifiEn (checks the flag itself).
void wifiMqttSetup();

// Call on every loop() iteration. Non-blocking except for the (rate-limited,
// bounded-timeout) MQTT connect attempt itself; never blocks when WiFi/MQTT
// are disabled or unreachable — a cycle with no connection just does nothing.
void wifiMqttPoll();

bool wifiIsConnected();
#include "conn_error.h"
// The last failed connect attempt to the configured network in plain words
// (kind CE_NONE after a connect / before the first failure)
ConnErr wifiLastConnectError();
bool mqttIsConnected();

// WiFi network change from the web settings page, with rollback: the new
// network is tried for WIFI_CHANGE_TEST_MS without touching the stored
// credentials (RAM-only driver config). Connected in time -> the new
// credentials are stored; otherwise the node goes back to the previous
// network. Called from the web task; pollWifi() (main loop) does the work.
constexpr unsigned long WIFI_CHANGE_TEST_MS = 60000;
// ssid 1-32 chars, pass empty (open network) or 8-63 chars. false = invalid.
// test = false: pre-provisioning - store right away and switch, no rollback
// (for a network that is not in range yet).
// dhcp = true: use DHCP for the new network even if a static IP is set (the
// static address belongs to the current network; the settings page only
// allows a network change together with DHCP). A test only succeeds once
// the new network is actually usable: gateway answers a ping or a DNS
// lookup through it succeeds (connected but isolated = rollback).
bool wifiRequestChange(const char* ssid, const char* pass, bool test = true, bool dhcp = false);
bool wifiChangeBusy();             // requested or being tested
// Last outcome of a change (texts: web_api.cpp, in the page language).
enum WifiChangeKind : uint8_t {
    WIFI_CHG_NONE = 0,
    WIFI_CHG_STORED_NO_TEST,   // ssid
    WIFI_CHG_ABORTED,          // ssid: the current network's config could not be read, nothing changed
    WIFI_CHG_SWITCHED,         // ssid, extra = IP
    WIFI_CHG_FAIL_UNREACHABLE, // ssid, extra = previous ssid: not reachable within 60 s
    WIFI_CHG_FAIL_NO_NET,      // ssid, extra = previous ssid: connected, but neither gateway nor DNS answered
};
struct WifiChangeOutcome { WifiChangeKind kind = WIFI_CHG_NONE; char ssid[33] = ""; char extra[33] = ""; };
WifiChangeOutcome wifiChangeResult();
String wifiCurrentPassword();      // stored password (to keep it when only the SSID changes)

// Home Assistant node_id/unique_id and MQTT client id: copies `in` with
// every character outside [A-Za-z0-9_-] replaced by '_' (spaces, '/', '+'
// and '#' would otherwise break discovery topics). A name that is already
// valid comes out unchanged, so existing HA entities keep their ids.
inline void mqttSafeId(const char* in, char* out, size_t outLen)
{
    if (!outLen) return;
    size_t n = 0;
    for (; *in && n + 1 < outLen; in++) {
        char c = *in;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        out[n++] = ok ? c : '_';
    }
    out[n] = '\0';
}

// Publishes the current JSON telemetry snapshot to the data topic. No-op if
// wifiEn/mqttEn are disabled or MQTT isn't currently connected — the caller
// (main loop, once per uplink cycle) does not need to check state itself.
void mqttPublishTelemetry(const PathValues* pv = nullptr);   // pv: MQTT window values
// Main loop: <prefix>/rf/<ID> of one wireless sensor at once (a new lightning strike, strike_watch.h); no-op unless connected.
void mqttRfSensorNow(uint32_t rfId);
