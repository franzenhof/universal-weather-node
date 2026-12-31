#pragma once
// The current value of a field of the fixed outputs (out_fields.h): its reference resolved against the station snapshot, the
// sensors and the value pool. Host-tested (test/firmware_outfieldsrun.cpp). Replaces extra_values.cpp's extraResolve / extraCollect.
#include "ph_live.h"
#include "out_window.h"
#include "wx_fields.h"

// Auto: the n-th ★ radio sensor (★ order, never a neighbour's) that delivers the kind of value, and its `key` (value_read.h).
bool ofAutoRead(uint8_t rule /* OfAuto */, int n, const char* key, float& v);
// The radio ID of the n-th ★ sensor that fits the Auto rule (★ order); 0 = none.
uint32_t ofAutoRfId(uint8_t rule /* OfAuto */, int n);
// A value reference as an alarm, a formula or a field names it (no Auto, no bare sensor): `station.<key>` through live, `@iid.key[.view]` through
// the value reader. false = not there / not fresh.
bool ofReadValueRef(const char* ref, const PhLive* live, float& v);
// The value of a reference text now, metric as the sensor / station delivers it; false = off, not there, not fresh. live: the
// station snapshot (phLiveInit) for `station.<key>`; nullptr = station rows have no value. A bare `@iid` takes the field's natural
// key (ofSensorKey). A snow field converts the distance to a depth (Config::extraSnowZeroMm; no depth without it).
bool ofReadRef(int target, int field, const char* ref, const PhLive* live, float& v);
// The state of a logical sensor's radio entry (the alarms' battery / reception states, the WeeWX status fields): battery 1 = low,
// 0 = OK, while the sensor is not silent; reception = the rate of received packets in % (rfReceptionOf), once it is known. false =
// unknown, silent, or not a radio sensor (a board chip, a network sensor).
// reportedOnly: the battery only where the sensor reports one - not from a REST / MQTT network sensor, whose messages carry no battery
// state (it stays "OK" there; TTN and UWN-Link forward the far sensor's flag). The alarms take every sensor as before.
enum OfSensorState : uint8_t { OSS_BATTERY_LOW, OSS_RECEPTION_PCT };
bool ofSensorState(const char* internalId, OfSensorState s, float& v, bool reportedOnly = false);
// The logical sensor behind a reference text: `@iid` / `@iid.key[.view]` = that sensor, `station.<key>` = the sensor that delivers
// the station value now (temperature, wind, rain, UV ... - sources.h), `auto` and the rest: none. iid gets the internal ID.
bool ofRefSensor(const char* ref, char iid[LS_INTERNAL_ID_LEN + 1]);
// Every field of the target: the reference of the store (or the default) read into vals.
void ofReadTarget(int target, const OutRefs& refs, const PhLive* live, WxFieldVals& vals);

// ---- the windows of one target (out_window.h): refs = ofTargetRefs rows (orefsTargetRefs), wins = OF_FIELDS_MAX entries ----
// Once per measurement cycle: every field's reference is read and added to its window by ofWindowOf(); a field that reads the default
// 10-min wind row also keeps the cycle's own wind for the raw-wind fallback (ofFallbackRef).
struct OfFeed {   // what one cycle delivered for one field (read outside the window's lock, applied under it)
    bool use = false, fb = false, has = false, hasFb = false;
    float v = 0, fv = 0;
    uint8_t mode = OWN_LAST, fbMode = OWN_LAST;
};
void ofReadFeed(int target, const char (*refs)[VR_TEXT_MAX], const PhLive* live, OfFeed* feed);   // OF_FIELDS_MAX entries
void ofApplyFeed(int target, const OfFeed* feed, FieldWindowFb* wins);                           // pure: under the window's lock
// At the upload: each window's value into vals (the windows are cleared). Returns false when no window had a sample (nothing to send).
bool ofTakeWindows(int target, FieldWindowFb* wins, WxFieldVals& vals);
bool ofWindowsEmpty(int target, const FieldWindowFb* wins);
void ofClearWindows(int target, FieldWindowFb* wins);
