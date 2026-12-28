#include "rf_sensors.h"
#include "rf_autosearch.h"
#include "rf_schedule.h"
#include "calibration.h"
#include "heltec_board.h"
#include "globals.h"
#include "lora_transport.h"
#include "serial_log.h"
#include "sources.h"
#include "rf_fsk17.h"
#include "rf_bresser_map.h"
#include "davis_rx.h"
#include "rf_minrssi.h"
#include "rf_confirm.h"
#include "rf_trace.h"
#include "status_led.h"
#include <TfaWeatherSensor.h>
#include <FineOffsetSensor.h>

#include <RadioLib.h>
#include <WeatherSensorCfg.h>
#include <WeatherSensor.h>
#include <vector>
#include <algorithm>
#include <new>

// The Heltec's transceiver (heltec_board.cpp; Heltec V4 front end handled there).
#include "radio_board.h"

namespace {
WeatherSensor ws;
int           activeMode  = RF_RADIO_OFF;   // receiver set up (RF_RADIO_SX1262) or off
bool          initialized = false;
bool          receiving   = false;   // FSK reception running (cleared by LoRaWAN)
int16_t       lastError   = 0;
unsigned long lastStartMs = 0;
uint32_t      packetsTotal = 0;
// receive watchdog (rf_schedule.h): the last frame of any kind or successful
// (re)start, and how often the watchdog restarted the receiver
unsigned long lastLifeSignMs = 0;
uint32_t      watchdogRestarts = 0;
// Sensor states (rf_sensors.h): the lists as applied (checked every loop,
// parsed once per change) - "Mine" (gCfg.rfIds), hidden (gCfg.rfIgnore) with
// the minimum signals (gCfg.rfMinRssi): the parsed copy of rfListsCopy(), so no
// packet reads a text the web task may be writing - and "Only my sensors".
char          appliedIds[sizeof(gCfg.rfIds)] = "";
uint32_t      appliedListsGen = 0;
int           appliedOnly = -1;
std::vector<uint32_t> mineIds;
RfIdLists     idLists;
bool          onlyMine = false;      // rfOnlyMineActive() as applied
constexpr unsigned long RESTART_RETRY_MS = 10000;   // after a failed start
constexpr unsigned long NEW_BATTERY_TAKEOVER_MS = 60000;   // IT+ new-battery frame, see storeItPlus()

// Protocol time sharing: the phase listened to now (RF_PROTO_BRESSER,
// _ITPLUS17 = the 17.241 kbit/s phase, also for Fine Offset, or _ITPLUS9),
// since when, and the protocol set it was chosen from. One phase = listen
// continuously.
int           phase        = RF_PROTO_BRESSER;
unsigned long phaseStartMs = 0;
uint32_t      phaseLeftMs[3] = {0, 0, 0};   // when each phase (RF_PROTO_BRESSER << i) was last left: the rotation picks the least recent (rfNextPhaseLru)
int           protoSet     = 0;      // protocol set applied (RF_PROTO_*, rfProtoSetFor(gCfg.rfProto))
int           appliedCfg   = 0;      // gCfg.rfProto it was derived from (RF_PROTO_AUTO: searching)
int           detectedProto = 0;     // auto search: type stored since the start (0 = none)
// Dwell times: rfPhaseDwellMs() (rf_sensors_data.cpp). WH31 / WH40 / WH51 /
// WH57 send every 49-79 s and are then heard only every few transmissions
// while alternating - alternating is not recommended for them.

// IT+ and Fine Offset in one phase: IT+ sensors were measured at 868.22-868.30
// MHz (often 50-75 kHz low, hence 868.26 MHz for IT+ alone); Fine Offset EU
// sensors were measured at 868.344-868.346 MHz +-35 kHz (forum tester's probe
// with 4.2.1, 27 Dec 2026; the frequency probe is 4.x only). 868.28 MHz with
// the next wider SX1262 filter (312 kHz, 868.12-868.44 MHz) is the middle of
// the outer edges of both incl. deviation, for about 1.2 dB less sensitivity
// than 234 kHz. Fine Offset alone: 868.35 MHz, 234 kHz (868.23-868.47 MHz).
constexpr float SHARED_FREQ_MHZ = 868.28f, SHARED_BW_KHZ = 312.0f;

TfaWeatherSensor tfa;
FineOffsetSensor fo;

void onLoraRadioTaken() { receiving = false; }

// Fine Offset phase: fixed read length - longer while a capture runs (rf_trace.h)
uint8_t foFrameLen = FO_MAX_FRAME_LEN;
uint8_t wantedFoFrameLen() { return rfTraceRunning() ? RF_TRACE_FRAME_LEN : FO_MAX_FRAME_LEN; }

bool fineOffsetPhase() { return phase == RF_PROTO_ITPLUS17 && (protoSet & RF_PROTO_FINEOFFSET); }

// Auto search (rf_autosearch.h): valid packets (CRC-checked by the decoders,
// from accepted IDs - the callers check the lists first) are counted per
// sensor; the type is fixed only once one sensor sent enough packets with a
// usable signal (or, after 30 min with only weak ones, the best of them).
// Stored at once (only the "rfproto" key: one NVS write); rfSensorsLoop()
// then switches from the search rotation to that type's phase.
AutoSearch autoSearch;
bool       autoWeak = false;     // locked by the weak-signal fallback (status page, wizard)

void lockType(const AutoCand& c, bool weak)
{
    const int type = rfAutoDetectedProto(c.proto);
    if (!type) return;
    gCfg.rfProto  = type;
    detectedProto = type;
    autoWeak      = weak;
    autoSearch.running = false;
    saveRfProto(type);
    dbgSerial.printf("RF sensors: auto search found %s (ID %08lX, %u packets, RSSI %.0f dBm%s) - sensor type %d saved.\n",
                     rfProtoName(c.proto), (unsigned long)c.id, c.total, c.meanRssi(), weak ? ", weak signal" : "", type);
}

void autoLock(int receivedProto, uint32_t id, float rssi)
{
    if (!rfAutoShouldLock(gCfg.rfProto, true) || !rfAutoDetectedProto(receivedProto)) return;
    const AutoCand* c = nullptr;
    const AutoResult res = autoSearchPacket(autoSearch, id, (uint8_t)receivedProto, rssi, boardIsV4(), millis(), &c);
    if (res != AUTO_NONE && c) lockType(*c, res == AUTO_LOCK_WEAK);
}

int16_t startPhase()
{
    if (phase == RF_PROTO_BRESSER) return ws.startReceive();   // re-registers the library's IRQ handler
    if (fineOffsetPhase()) {
        FineOffsetSensor::RxConfig c;            // fixed length (32 bytes, 64 during a capture): also holds an IT+ frame
        c.frameLen = foFrameLen = wantedFoFrameLen();
        if (protoSet & RF_PROTO_ITPLUS17) { c.frequencyMhz = SHARED_FREQ_MHZ; c.bandwidthKhz = SHARED_BW_KHZ; }
        return fo.startReceive(c);
    }
    return tfa.startReceive(phase == RF_PROTO_ITPLUS17 ? TfaWeatherSensor::IT_PLUS_17241 : TfaWeatherSensor::IT_PLUS_9579);
}

bool isMine(uint32_t id) { return std::find(mineIds.begin(), mineIds.end(), id) != mineIds.end(); }
// as rfStateOf() == RF_STATE_HIDDEN, on the applied copies: an exact entry, or a short Ecowitt entry for a sensor that is not Mine
bool isHidden(uint32_t id)
{
    const RfHiddenMatch m = idLists.hiddenMatch(id);
    return m == RF_HID_EXACT || (m == RF_HID_SHORT && !isMine(id));
}

// May enter the table: not hidden, and "Mine" while only those are accepted.
// A hidden ID is noted for "hidden sensors in range".
bool lastBelowMin = false;   // the last refusal was "below the minimum signal" (radio trace text)
bool lastHeld = false;       // the last refusal was the plausibility guard (rf_confirm.h, radio trace text)
bool idAccepted(uint32_t id, const char* model, float rssi)
{
    lastBelowMin = false;
    lastHeld = false;
    if (isHidden(id)) { rfNoteHidden(id, model, rssi, millis()); return false; }
    const int minDbm = idLists.minRssiOf(id);   // expert setting: a weaker packet is not this sensor's (a neighbour's twin)
    if (minDbm && rssi < (float)minDbm) { lastBelowMin = true; return false; }
    return !onlyMine || isMine(id);
}

// Receive scheduling (rf_schedule.h): the phase of a known sensor whose packet
// is due now, 0 = none. With sensors marked "mine" only those are followed -
// a neighbour's sensor must not take the receiver away from one's own.
int schedTracked = 0;   // sensors with a learned interval in the phase set (status page)
int scheduledPhase(int set, unsigned long now)
{
    RfSchedEntry e[RF_MAX_SENSORS];
    int n = 0;
    for (const RfSensorReading& r : gRfSensors) {
        if (!r.used || !r.periodMs || r.proto == RF_PROTO_DAVIS) continue;
        const int ph = rfPhaseSet(r.proto);
        if (!(set & ph) || (!mineIds.empty() && !isMine(r.id))) continue;
        e[n++] = { (uint8_t)ph, (uint32_t)r.schedMs, r.periodMs };
    }
    schedTracked = n;
    return rfSchedDuePhase(e, n, (uint32_t)now);
}

// The frames with a weak check (IT+, WH25 / WN32): taken only when they agree with the previous frame of the ID (rf_confirm.h).
// The guard's memory (~0.8 KB) is allocated at the first such frame; without it (no memory at all) frames are taken as before.
bool confirmed(uint32_t id, const RfConfirmValues& v)
{
    static RfConfirm* const guard = new (std::nothrow) RfConfirm();
    if (!guard || guard->check(id, v, (uint32_t)millis())) return true;
    lastHeld = true;
    return false;
}

// Returns how the frame was taken (radio trace): OK, or IGNORED (ID list, table full, not confirmed yet).
RfTraceResult storeItPlus(const ItPlusFrame& f, float rssi)
{
    uint32_t id = rfItPlusId(phase == RF_PROTO_ITPLUS17, f.sensorId, f.hasHumidity);
    if (!idAccepted(id, nullptr, rssi)) {
        if (f.newBattery)
            dbgSerial.printf("RF sensor 0x%08lX (IT+, new battery) not in the sensor ID list - ignored.\n", (unsigned long)id);
        return RF_TR_IGNORED;
    }
    {
        RfConfirmValues cv;
        cv.hasT = true; cv.t = f.tempC;
        cv.hasH = f.hasHumidity; cv.h = f.humidity;
        if (!confirmed(id, cv)) return RF_TR_IGNORED;
    }
    // A sensor with a new battery sends a new random ID: it may take over
    // the slot of an IT+ sensor of the same rate not heard for a minute
    // (normally the one whose battery was changed) instead of waiting for
    // the freshness window. With an ID list it must be entered there.
    unsigned long now = millis();
    int idx = rfSlotFor(id, now, f.newBattery ? NEW_BATTERY_TAKEOVER_MS : SRC_RF_FRESH_MS,
                        f.newBattery ? phase : 0, isMine(id));
    if (idx < 0) return RF_TR_IGNORED;
    RfSensorReading& r = gRfSensors[idx];
    r.used      = true;
    r.id        = id;
    r.type      = SENSOR_TYPE_THERMO_HYGRO;
    r.decoder   = 0;
    r.proto     = phase;
    r.rssi      = rssi;
    r.batteryOk = !f.weakBattery;
    r.packets++;
    packetsTotal++;
    statusLedPacket(isMine(id));
    RfValues v;
    v.ok = RF_VAL_TEMP | (f.hasHumidity ? RF_VAL_HUM : 0);
    v.tempC = f.tempC;  v.humidity = f.humidity;
    unsigned long rainGapMs;
    rfStoreValues(r, v, now, rainGapMs);
    srcRfPacket(idx, false, 0.0f, false);
    dbgSerial.printf("RF sensor 0x%08lX (IT+): %.1f C%s, RSSI %.0f dBm%s%s\n", (unsigned long)id, f.tempC,
                     f.hasHumidity ? (String(", ") + f.humidity + " %").c_str() : "", rssi,
                     f.weakBattery ? ", battery low" : "", f.newBattery ? ", new battery" : "");
    autoLock(r.proto, id, rssi);
    return RF_TR_OK;
}

// Bresser sensor type numbers (r.type) for the Fine Offset families
uint8_t fineOffsetType(uint8_t family)
{
    switch (family) {
        case FO_FAMILY_WH31: case FO_FAMILY_WH31B: return SENSOR_TYPE_THERMO_HYGRO;
        case FO_FAMILY_WN34: case FO_FAMILY_WN38:  return SENSOR_TYPE_POOL_THERMO;
        case FO_FAMILY_WH51:                       return SENSOR_TYPE_SOIL;
        case FO_FAMILY_WH57:                       return SENSOR_TYPE_LIGHTNING;
        case FO_FAMILY_WH40: case FO_FAMILY_WN20:  return SENSOR_TYPE_RAIN;
        case FO_FAMILY_WH25: case FO_FAMILY_WH32:  return SENSOR_TYPE_THERMO_HYGRO;
        case FO_FAMILY_WH52: case FO_FAMILY_WN35:  return SENSOR_TYPE_SOIL;   // WN35 leaf wetness: told apart by model
        case FO_FAMILY_WH55:                       return SENSOR_TYPE_LEAKAGE;
        case FO_FAMILY_WH41: case FO_FAMILY_WH0290: case FO_FAMILY_WH43:
        case FO_FAMILY_WH45: case FO_FAMILY_WH46:  return SENSOR_TYPE_AIR_PM;
        default:                                   return SENSOR_TYPE_WEATHER1;
    }
}

// the last radio-clock time (rfRadioClock())
static RfRadioClock lastClock;
static bool haveClock = false;

RfTraceResult storeFineOffset(const FoFrame& f, float rssi)
{
    uint32_t id = rfFineOffsetId(f);
    uint32_t shortId;   // "181A2" in the Mine list (the applied copy: no lock, no parsing per packet): now the full ID
    if (rfEcowittId(id, shortId) && isMine(shortId) && rfNormalizeShortId(id)) {
        mineIds   = rfParseIds(gCfg.rfIds);
        onlyMine  = gCfg.rfOnlyMine && !mineIds.empty();
        dbgSerial.printf("RF sensors: short ID of 0x%08lX replaced by the full ID in the Mine list\n", (unsigned long)id);
    }
    if (!idAccepted(id, f.model, rssi)) return RF_TR_IGNORED;
    if (f.family == FO_FAMILY_WH25 || f.family == FO_FAMILY_WH32) {   // 8-bit sum only (rf_confirm.h)
        RfConfirmValues cv;
        cv.hasT = f.hasTemp;     cv.t = f.tempC;
        cv.hasH = f.hasHumidity; cv.h = f.humidity;
        cv.hasP = f.hasPressure; cv.p = f.pressureHpa;
        if (!confirmed(id, cv)) return RF_TR_IGNORED;
    }
    // The ID changes with a battery change (WH65, WH31, ...): the new one
    // takes a free slot or that of a sensor not heard for SRC_RF_FRESH_MS.
    unsigned long now = millis();
    int idx = rfSlotFor(id, now, SRC_RF_FRESH_MS, 0, isMine(id));
    if (idx < 0) return RF_TR_IGNORED;
    RfSensorReading& r = gRfSensors[idx];
    // WH31, WH51, WN32, ... send each packet twice: mark the second in the log
    const bool repeat = r.used && r.id == id && r.lastMs && now - r.lastMs < RF_TRACE_REPEAT_MS;
    r.used      = true;
    r.id        = id;
    r.type      = fineOffsetType(f.family);
    r.decoder   = 0;
    r.proto     = RF_PROTO_FINEOFFSET;
    r.model     = f.model;
    r.channel   = f.channel;
    r.rssi      = rssi;
    r.batteryOk = f.batteryOk;
    r.batteryMv = f.batteryMv;
    r.batteryLevel = f.batteryLevel;
    if (f.hasMoisture)  {
        r.hasMoisture = true;
        r.moisturePct = f.moisture;
        r.moistureAd  = f.moistureAd;
        RfCal cal;   // optional two-point calibration of the raw AD (calibration.h)
        uint8_t pct;
        if (f.moistureAd != 0xFFFF && rfCalGet(gCfg.rfCal, id, cal) && rfCalMoisture(cal, f.moistureAd, pct)) r.moisturePct = pct;
    }
    if (f.hasSupercap)  { r.hasSupercap = true;  r.supercapV = f.supercapV; }
    if (f.hasLightning) {
        r.hasLightning   = true;
        r.lightningCount = f.lightningCount;
        rfLightningCountStep(r, f.lightningCount);
        r.lightningKm    = f.stormDistanceKm == FO_LIGHTNING_NO_DISTANCE ? 0 : f.stormDistanceKm;
    }
    rfFineOffsetExtras(r, f);
    r.packets++;
    packetsTotal++;
    statusLedPacket(isMine(id));
    RfValues v = rfFineOffsetValues(f);
    unsigned long rainGapMs;
    float rainDelta = rfStoreValues(r, v, now, rainGapMs);
    srcRfPacket(idx, v.ok & RF_VAL_WIND, rainDelta, v.ok & RF_VAL_LIGHT, rainGapMs);
    dbgSerial.printf("RF sensor 0x%08lX (Fine Offset %s): RSSI %.0f dBm%s%s\n", (unsigned long)id, f.model, rssi,
                     f.batteryOk ? "" : ", battery low", repeat ? " (repeat)" : "");
    if (rfNominalIntervalMs(r) < 600000UL) autoLock(RF_PROTO_FINEOFFSET, id, rssi);   // 10-min sensors are never "the station"
    return RF_TR_OK;
}

uint8_t tracePhase()
{
    if (phase == RF_PROTO_BRESSER) return RF_TP_BRESSER;
    if (fineOffsetPhase())         return RF_TP_FSK17;
    return phase == RF_PROTO_ITPLUS9 ? RF_TP_ITPLUS9 : RF_TP_ITPLUS17;
}

const char* ignoredText(RfTraceResult r)
{
    if (r != RF_TR_IGNORED) return "ok";
    if (lastHeld) return "held: first frame of this ID or a jump - taken when the next frame agrees";
    return lastBelowMin ? "below the minimum signal of this ID" : "hidden, not Mine (only my sensors) or table full";
}

// The 17.241 / 9.579 kbit/s phases. Every frame goes to the radio trace
// (while one runs) - also those no decoder accepts.
void readFsk()
{
    float rssi;
    char check[96] = "", vals[160] = "";
    RfTracePacket tp;
    tp.phase = tracePhase();
    if (!fineOffsetPhase()) {
        uint8_t b[ITPLUS_FRAME_LEN];
        if (!tfa.getRaw(b, rssi)) return;
        lastLifeSignMs = millis();
        ItPlusFrame f;
        tp.rssi = rssi; tp.raw = b; tp.rawLen = sizeof(b);
        if (itPlusDecode(b, f)) {
            tp.result = storeItPlus(f, rssi);
            if (!rfTraceRunning()) return;
            tp.protocol = "IT+"; tp.check = tp.result == RF_TR_OK ? "CRC ok" : ignoredText(tp.result);
            tp.hasId = true; tp.id = rfItPlusId(phase == RF_PROTO_ITPLUS17, f.sensorId, f.hasHumidity);
            rfTraceItPlusValues(f, vals, sizeof(vals)); tp.values = vals;
        } else {
            if (!rfTraceRunning()) return;
            rfTraceClassifyItPlus(b, tp, check, sizeof(check));
        }
        rfTracePacket(tp);
        return;
    }
    uint8_t b[RF_TRACE_FRAME_LEN];
    size_t len;
    if (!fo.getRaw(b, sizeof(b), len, rssi)) return;
    lastLifeSignMs = millis();
    tp.hasReadDelay = true; tp.readDelayMs = FineOffsetSensor::lastReadDelayMs();
    FoFrame f;
    ItPlusFrame it;
    tp.rssi = rssi; tp.raw = b; tp.rawLen = len;
    switch (rfFsk17Decode(b, len, true, protoSet & RF_PROTO_ITPLUS17, f, it)) {
        case RF_FSK_FINEOFFSET: {
            if (f.hasClock) {   // radio-clock time (family 0x52): remembered, no sensor entry
                lastClock.stationId = (uint8_t)f.id;
                lastClock.year = f.clockYear; lastClock.month = f.clockMonth; lastClock.day = f.clockDay;
                lastClock.hour = f.clockHour; lastClock.minute = f.clockMinute; lastClock.second = f.clockSecond;
                lastClock.rxMs = millis();
                if (!haveClock) dbgSerial.printf("RF: radio-clock time from sensor ID 0x%02X: %04u-%02u-%02u %02u:%02u:%02u\n",
                                                 lastClock.stationId, lastClock.year, lastClock.month, lastClock.day,
                                                 lastClock.hour, lastClock.minute, lastClock.second);
                haveClock = true;
                tp.result = RF_TR_OK;
            } else {
                tp.result = storeFineOffset(f, rssi);
            }
            if (!rfTraceRunning()) return;
            size_t fl = f.family == FO_FAMILY_WH25 || f.family == FO_FAMILY_WH32 ? FO_WH25_FRAME_LEN : foFrameLength(f.family);
            if (fl && fl < len) tp.rawLen = fl;   // the frame; the rest of the fixed-length read is noise
            tp.protocol = "Fine Offset"; tp.model = f.model;
            tp.check = tp.result == RF_TR_OK ? "CRC ok, sum ok" : ignoredText(tp.result);
            tp.hasId = true; tp.id = rfFineOffsetId(f);
            {
                RfSensorReading nr;
                nr.proto = RF_PROTO_FINEOFFSET; nr.id = tp.id;
                tp.nominalMs = rfNominalIntervalMs(nr);
            }
            rfTraceFoValues(f, vals, sizeof(vals)); tp.values = vals;
            break;
        }
        case RF_FSK_ITPLUS:
            tp.result = storeItPlus(it, rssi);
            if (!rfTraceRunning()) return;
            tp.rawLen = ITPLUS_FRAME_LEN;
            tp.protocol = "IT+"; tp.check = tp.result == RF_TR_OK ? "CRC ok" : ignoredText(tp.result);
            tp.hasId = true; tp.id = rfItPlusId(true, it.sensorId, it.hasHumidity);
            rfTraceItPlusValues(it, vals, sizeof(vals)); tp.values = vals;
            break;
        default:
            if (!rfTraceRunning()) return;
            rfTraceClassifyFsk17(b, len, true, protoSet & RF_PROTO_ITPLUS17, tp, check, sizeof(check));
            break;
    }
    rfTracePacket(tp);
}

// Setting switched on or off at run time.
void selectRadio(int mode)
{
    if (mode == RF_RADIO_SX1262) {
        WeatherSensor::setRadio(&radio);
        TfaWeatherSensor::setRadio(&radio);
        FineOffsetSensor::setRadio(&radio);
    }
    // switched off: the chip stops listening (it stayed in receive mode); LoRaWAN sets it up anew when it needs it
    if (mode == RF_RADIO_OFF && initialized && !davisRadioOwned()) radio.standby();
    activeMode  = mode;
    receiving   = false;
    lastError   = 0;
    lastStartMs = 0;
    dbgSerial.printf("RF sensors: %s\n", mode == RF_RADIO_SX1262 ? "shared LoRa chip" : "off");
}

static_assert(RF_BR_POOL == SENSOR_TYPE_POOL_THERMO && RF_BR_SOIL == SENSOR_TYPE_SOIL && RF_BR_LEAK == SENSOR_TYPE_LEAKAGE &&
              RF_BR_PM == SENSOR_TYPE_AIR_PM && RF_BR_LIGHTNING == SENSOR_TYPE_LIGHTNING && RF_BR_CO2 == SENSOR_TYPE_CO2 &&
              RF_BR_DECODER_LIGHTNING == DECODER_LIGHTNING, "rf_bresser_map.h constants must match the library's");
static_assert(RF_VAL_TEMP == MSG_OK_TEMP && RF_VAL_HUM == MSG_OK_HUMIDITY && RF_VAL_WIND == MSG_OK_WIND &&
              RF_VAL_RAIN == MSG_OK_RAIN && RF_VAL_UV == MSG_OK_UV && RF_VAL_LIGHT == MSG_OK_LIGHT,
              "RF_VAL_* must match the library's MSG_OK_*");

// false = not taken (hidden or node table full).
bool copySlot(int slot)
{
    const WeatherSensor::sensor_t& s = ws.sensor[slot];
    // Keep our table keyed by sensor ID (the library slots are reused the same way).
    unsigned long now = millis();
    // the library applies "Only my sensors" (include list); hidden IDs here,
    // so they can be listed as "hidden sensors in range"
    if (!idAccepted(s.sensor_id, nullptr, s.rssi)) return false;
    int idx = rfSlotFor(s.sensor_id, now, SRC_RF_FRESH_MS, 0, isMine(s.sensor_id));
    if (idx < 0) return false;

    RfSensorReading& r = gRfSensors[idx];
    r.used      = true;
    r.id        = s.sensor_id;
    r.type      = s.s_type;
    r.decoder   = s.decoder;
    r.proto     = RF_PROTO_BRESSER;
    r.rssi      = s.rssi;
    r.batteryOk = s.battery_ok;
    r.lastMs    = now;
    r.staleMask &= (uint8_t)~RF_VAL_ANY;
    r.packets++;
    packetsTotal++;
    statusLedPacket(isMine(s.sensor_id));

    // Any decoded Bresser packet (digest-checked; the library applies the ID
    // list) ends an auto search - also non-weather types (lightning, ...).
    autoLock(RF_PROTO_BRESSER, s.sensor_id, s.rssi);

    bool weather = s.s_type == SENSOR_TYPE_WEATHER0 || s.s_type == SENSOR_TYPE_WEATHER1 ||
                   s.s_type == SENSOR_TYPE_WEATHER3 || s.s_type == SENSOR_TYPE_WEATHER8 ||
                   s.s_type == SENSOR_TYPE_THERMO_HYGRO;
    RfValues v;
    if (weather) {
        const auto& w = s.w;
        // Only the values of *this* message (msg_ok, fork): a 6-in-1 sends two
        // alternating messages and its w.*_ok flags accumulate, which would
        // refresh e.g. rain with every temperature/wind message.
        v.ok          = s.msg_ok & (RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT);
        v.tempC       = w.temp_c;
        v.humidity    = w.humidity;
        v.windAvgMs   = w.wind_avg_meter_sec;
        v.windGustMs  = w.wind_gust_meter_sec;
        v.windDirDeg  = w.wind_direction_deg;
        v.rainTotalMm = w.rain_mm;
        v.uvIndex     = w.uv;
        v.lightLux    = w.light_lux;
    } else if (!rfBresserMap(s, r, v)) {
        return true;   // HCHO / VOC and unknown types: table row only
    }
    unsigned long rainGapMs;
    float rainDelta = rfStoreValues(r, v, now, rainGapMs);

    srcRfPacket(idx, v.ok & RF_VAL_WIND, rainDelta, v.ok & RF_VAL_LIGHT, rainGapMs);

    dbgSerial.printf("RF sensor 0x%08lX type %u: RSSI %.0f dBm%s%s\n", (unsigned long)r.id, (unsigned)r.type, r.rssi,
                     r.batteryOk ? "" : ", battery low", s.startup ? ", startup" : "");
    return true;
}

// Radio trace of the Bresser phase: the library hands every frame it read
// to bresserRaw() (during ws.getMessage()), traceBresser() writes it after
// the frame was decoded and taken.
uint8_t      bRaw[MSG_BUF_SIZE];
float        bRssi = 0.0f;
DecodeStatus bRes = DECODE_INVALID;
bool         bHave = false;

void bresserRaw(const uint8_t* data, size_t len, float rssi, DecodeStatus res)
{
    lastLifeSignMs = millis();   // any frame read (receive watchdog)
    if (!rfTraceRunning()) return;
    size_t n = len < sizeof(bRaw) ? len : sizeof(bRaw);
    memcpy(bRaw, data, n);
    bRssi = rssi; bRes = res; bHave = true;
}

const char* bresserDecoderName(uint8_t d)
{
    switch (d) {
        case DECODER_5IN1:      return "Bresser 5-in-1";
        case DECODER_6IN1:      return "Bresser 6-in-1";
        case DECODER_7IN1:      return "Bresser 7-in-1";
        case DECODER_LIGHTNING: return "Bresser lightning";
        case DECODER_LEAKAGE:   return "Bresser leakage";
        default:                return "Bresser";
    }
}

const char* bresserResText(DecodeStatus r)
{
    switch (r) {
        case DECODE_PAR_ERR: return "parity fail";
        case DECODE_CHK_ERR: return "checksum fail";
        case DECODE_DIG_ERR: return "digest fail";
        case DECODE_SKIP:    return "ID not in the list";
        case DECODE_FULL:    return "library slots full";
        default:             return "no decoder matched";
    }
}

void traceBresser(DecodeStatus res, int slot, bool taken)
{
    char check[96], vals[160] = "";
    RfTracePacket tp;
    tp.phase = RF_TP_BRESSER;
    tp.rssi = bRssi;
    const bool sync = bRaw[0] == 0xD4;
    tp.raw = sync ? bRaw + 1 : bRaw;          // the bytes after the sync word
    tp.rawLen = sync ? sizeof(bRaw) - 1 : sizeof(bRaw);
    tp.protocol = "Bresser";
    tp.check = check;
    if (!sync) {
        tp.result = RF_TR_UNKNOWN;
        snprintf(check, sizeof(check), "last sync byte 0x%02X instead of D4", bRaw[0]);
    } else if (res == DECODE_OK && slot >= 0 && slot < (int)ws.sensor.size()) {
        const WeatherSensor::sensor_t& s = ws.sensor[slot];
        tp.result = taken ? RF_TR_OK : RF_TR_IGNORED;
        tp.protocol = bresserDecoderName(s.decoder);
        tp.hasId = true; tp.id = s.sensor_id;
        snprintf(check, sizeof(check), taken ? "digest ok" : "digest ok, hidden or node table full");
        const auto& w = s.w;
        size_t n = (size_t)snprintf(vals, sizeof(vals), "type %u ch%u", (unsigned)s.s_type, (unsigned)s.chan);
        if ((s.msg_ok & MSG_OK_TEMP) && n < sizeof(vals))     n += snprintf(vals + n, sizeof(vals) - n, " T %.1fC", w.temp_c);
        if ((s.msg_ok & MSG_OK_HUMIDITY) && n < sizeof(vals)) n += snprintf(vals + n, sizeof(vals) - n, " H %u%%", (unsigned)w.humidity);
        if ((s.msg_ok & MSG_OK_WIND) && n < sizeof(vals))
            n += snprintf(vals + n, sizeof(vals) - n, " W %.1f/%.1f m/s %.0f deg", w.wind_avg_meter_sec, w.wind_gust_meter_sec, w.wind_direction_deg);
        if ((s.msg_ok & MSG_OK_RAIN) && n < sizeof(vals))     n += snprintf(vals + n, sizeof(vals) - n, " R %.1fmm", w.rain_mm);
        if ((s.msg_ok & MSG_OK_UV) && n < sizeof(vals))       n += snprintf(vals + n, sizeof(vals) - n, " UV %.1f", w.uv);
        if ((s.msg_ok & MSG_OK_LIGHT) && n < sizeof(vals))    n += snprintf(vals + n, sizeof(vals) - n, " L %.0flx", w.light_lux);
        if (n < sizeof(vals)) snprintf(vals + n, sizeof(vals) - n, "%s%s", s.battery_ok ? " bat ok" : " BAT LOW", s.startup ? " startup" : "");
        tp.values = vals;
    } else if (res == DECODE_SKIP || res == DECODE_FULL) {
        tp.result = RF_TR_IGNORED;
        snprintf(check, sizeof(check), "%s", bresserResText(res));
    } else {
        tp.result = RF_TR_FAILED;
        snprintf(check, sizeof(check), "sync ok, no decoder accepted it (last: %s)", bresserResText(res));
    }
    rfTracePacket(tp);
}

// Frees library slots whose sensor is gone from our table or not heard for
// SRC_RF_FRESH_MS (the library itself never frees a slot: with all slots
// taken, a new sensor - e.g. after a battery change - would never decode).
void freeStaleLibrarySlots()
{
    for (size_t i = 0; i < ws.sensor.size(); i++) {
        WeatherSensor::sensor_t& s = ws.sensor[i];
        if (!s.valid) continue;
        int idx = -1;
        for (int k = 0; k < RF_MAX_SENSORS; k++)
            if (gRfSensors[k].used && gRfSensors[k].proto == RF_PROTO_BRESSER && gRfSensors[k].id == s.sensor_id) idx = k;
        if (idx < 0 || (gRfSensors[idx].staleMask & RF_VAL_ANY)) s.valid = s.complete = false;
    }
}
} // namespace

void rfSensorsLoop()
{
    rfExpireValues(millis());
    rfTracePoll();
    int mode = gCfg.rfEn;
    if (mode != activeMode) selectRadio(mode);
    // Davis (exclusive): its own receive task owns the radio (davis_rx.cpp).
    if (rfDavisMode(mode, gCfg.rfProto)) { davisRxLoop(); return; }
    if (davisRadioOwned()) {   // Davis mode just left: the radio needs a full set-up again
        davisRxStop();
        receiving = false;
        lastStartMs = 0;
        lastError = 0;
        protoSet = 0;
        appliedIds[0] = '\x01';
    }
    if (mode == RF_RADIO_OFF) return;
    if (!initialized) {
        gLoraRadioTakenHook = onLoraRadioTaken;
        WeatherSensor::setRawHook(bresserRaw);
        lastError = ws.begin(RF_MAX_SENSORS, false);   // slots + first start; filters below
        receiving = lastError == RADIOLIB_ERR_NONE;
        lastStartMs = millis() | 1;
        lastLifeSignMs = millis();
        initialized = true;
        appliedIds[0] = '\x01';           // force the filter update below
    }
    // Sensor states from the settings (live; compared every loop, cheap)
    if (strncmp(appliedIds, gCfg.rfIds, sizeof(appliedIds)) != 0 ||
        rfListsGeneration() != appliedListsGen || appliedOnly != gCfg.rfOnlyMine) {
        strlcpy(appliedIds, gCfg.rfIds, sizeof(appliedIds));
        appliedListsGen = rfListsCopy(idLists);
        appliedOnly = gCfg.rfOnlyMine;
        mineIds   = rfParseIds(appliedIds);
        onlyMine  = appliedOnly && !mineIds.empty();
        // Bresser: the library filters "Only my sensors"; hidden IDs are
        // dropped in copySlot(). Library slots of sensors leaving our table
        // are freed by freeStaleLibrarySlots().
        ws.setSensorIds(onlyMine ? mineIds : std::vector<uint32_t>(), std::vector<uint32_t>());
        // Only entries no longer accepted are dropped; the others keep their
        // values (a change of the "Mine" order just renumbers them).
        rfRemoveRejected();
        dbgSerial.printf("RF sensors: accepting %s%s%s\n", onlyMine ? "only " : "any sensor ID",
                         onlyMine ? appliedIds : "", idLists.hidden.empty() ? "" : " (some hidden)");
    }
    // Protocol set changed (settings, auto search locked) or time to switch
    // to the next phase. Auto (search) = all families in rotation.
    const int cfg = gCfg.rfProto;
    int protos = rfProtoSetFor(cfg);
    int set = rfPhaseSet(protos);
    if (cfg == RF_PROTO_AUTO && appliedCfg != RF_PROTO_AUTO) {
        detectedProto = 0;
        autoWeak = false;
        autoSearchStart(autoSearch, millis());
        dbgSerial.println("RF sensors: auto search - Bresser, IT+ 17.241 kbit/s + Fine Offset and IT+ 9.579 kbit/s in turn");
    }
    appliedCfg = cfg;
    if (cfg == RF_PROTO_AUTO) {   // only weak sensors so far: after 30 min the best of them (rf_autosearch.h)
        const AutoCand* c = nullptr;
        if (autoSearchTick(autoSearch, millis(), &c) == AUTO_LOCK_WEAK && c) lockType(*c, true);
    }
    if (protos != protoSet) {
        protoSet = protos;
        phase = rfNextPhase(set, RF_PROTO_ITPLUS9);    // first enabled, starting with Bresser
        phaseStartMs = millis();
        receiving = false;
    } else if (set & (set - 1)) {                   // more than one phase
        // a known sensor's packet is due: its phase (rf_schedule.h); otherwise rotate
        const int due = scheduledPhase(set, millis());
        if (due ? due != phase : millis() - phaseStartMs >= rfPhaseDwellMs(phase, fineOffsetPhase())) {
            const int left = phase;
            for (int i = 0; i < 3; i++) if (left == (RF_PROTO_BRESSER << i)) phaseLeftMs[i] = (uint32_t)millis();
            phase = due ? due : rfNextPhaseLru(set, phaseLeftMs, (uint32_t)millis());
            phaseStartMs = millis();
            receiving = false;
        }
    }
    // A capture started / ended: the Fine Offset phase reads a different frame length.
    if (receiving && fineOffsetPhase() && foFrameLen != wantedFoFrameLen()) receiving = false;
    // Receive watchdog (rf_schedule.h): no frame and no restart for 10 min.
    if (receiving && rfReceiverSilentTooLong((uint32_t)millis(), (uint32_t)lastLifeSignMs)) {
        receiving = false;
        watchdogRestarts++;
        dbgSerial.printf("RF sensors: nothing received for %lu min - restarting the receiver (restart %lu since start).\n",
                         (unsigned long)(RF_RECEIVE_WATCHDOG_MS / 60000), (unsigned long)watchdogRestarts);
    }
    // (Re)start after LoRaWAN used the transceiver, or retry after a failure.
    if (!receiving && (lastStartMs == 0 || lastError == 0 || millis() - lastStartMs >= RESTART_RETRY_MS)) {
        lastStartMs = millis();
        if (!lastStartMs) lastStartMs = 1;
        lastError = startPhase();
        receiving = lastError == RADIOLIB_ERR_NONE;
        if (receiving) lastLifeSignMs = millis();
        if (!receiving)
            dbgSerial.printf("RF sensors: FSK receive start failed (%d), retry in %lu s.\n",
                             lastError, RESTART_RETRY_MS / 1000);
    }
    if (!receiving) return;

    if (phase != RF_PROTO_BRESSER) { readFsk(); return; }
    freeStaleLibrarySlots();
    ws.lastSlot = -1;
    bHave = false;
    DecodeStatus res = ws.getMessage();
    bool taken = false;
    if (res == DECODE_OK && ws.lastSlot >= 0) taken = copySlot(ws.lastSlot);
    if (bHave) { bHave = false; traceBresser(res, ws.lastSlot, taken); }
}

const AutoSearch& rfAutoSearchState() { return autoSearch; }
bool rfAutoLockedWeak() { return autoWeak && detectedProto && gCfg.rfProto == detectedProto; }

int rfSensorsDetectedProto() { return detectedProto && gCfg.rfProto == detectedProto ? detectedProto : 0; }

const char* rfSensorsListening()
{
    if (fineOffsetPhase())
        return (protoSet & RF_PROTO_ITPLUS17) ? "IT+ 17.241 kbit/s + Fine Offset" : "Fine Offset";
    return rfProtoName(phase);
}

bool     rfSensorsReceiving()   { return gCfg.rfEn && gCfg.rfEn == activeMode && receiving; }
int16_t  rfSensorsLastError()   { return lastError; }
int      rfSensorsScheduled()   { return (rfPhaseSet(protoSet) & (rfPhaseSet(protoSet) - 1)) ? schedTracked : 0; }
uint32_t rfSensorsPacketsTotal() { return packetsTotal; }
uint32_t rfSensorsWatchdogRestarts() { return watchdogRestarts; }

bool rfRadioClock(RfRadioClock& out) { if (haveClock) out = lastClock; return haveClock; }
