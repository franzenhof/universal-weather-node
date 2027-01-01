#pragma once
// Third-party API contract (docs/api.md, docs/api/openapi.yaml): the
// apiVersion carried by /api/data (= MQTT data topic), /api/history and
// /api/info, and the /api/info document itself. Host-compiled
// (test/firmware_api.cpp): no WebServer/WiFi dependency here.
//
// Stability rule: fields are only ever ADDED under the same apiVersion.
// Renaming or removing a field, changing its type, unit or meaning needs
// API_VERSION 2 - and an update of docs/api/schemas/ (the contract test
// fails on any emitted key the schemas don't describe).
#include <ArduinoJson.h>
#include <stddef.h>

constexpr int API_VERSION = 1;

// /api/info: device, firmware, board, units, enabled outputs, active value
// groups and sources, cycle length, history ranges. Never secrets
// (passwords, keys, station IDs, broker address). The station's position
// (hardware.gnss.lat / lon of a GNSS module, ~1 m) only with
// withPosition - the web server sets it for a request with a valid admin
// login; without one the two fields are left out entirely.
void buildInfoJson(JsonDocument& doc, bool withPosition = false);

// boardSensors[]: every board probe / chip / PCB input that published a value, with its values (metric, with quantity and
// unit). Part of /api/info, and added to /api/data and /api/events for the dashboard's board cards (not to the MQTT document,
// whose values follow the output selection).
void addBoardSensorsJson(JsonDocument& doc);

// Which outputs of out_status.h are switched on: on[OUT_COUNT], indexed by OutId (/api/info outputs.status, /api/health).
void outputsEnabled(bool* on);

// Stack of a FreeRTOS task never used so far (bytes), -1 = no such task
// ("loopTask", "httpd" = the web server's handlers, "wxUpload"); /api/info system.stackFree, status page.
int hostOrDeviceStackFree(const char* task);

// The node's host name (without ".local"), the same for DHCP/Wi-Fi
// (WiFi.setHostname before every WiFi.begin, also on the setup access point) and
// mDNS: the device name in lower case, every run of characters outside
// [a-z0-9] replaced by one '-', no leading/trailing '-', at most
// HOSTNAME_MAX_LEN characters; without a (usable) name
// "weathernode-<last 6 hex digits of the MAC>".
// 31: the Arduino core keeps the DHCP hostname in a char[32].
constexpr size_t HOSTNAME_MAX_LEN = 31;
void deviceHostname(char* out, size_t len);
// The node's Wi-Fi MAC address ("AA:BB:CC:DD:EE:FF", the base MAC of the chip; the station interface uses it), for a router's
// list or a MAC filter. len >= 18.
void deviceMac(char* out, size_t len);
// The sanitising part alone ("" if nothing usable is left).
void hostnameFromName(const char* name, char* out, size_t len);
