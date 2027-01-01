#include "rf_band.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "counter_store.h"
#include "computed.h"
#include "lsensors.h"
#include "rf_autosearch.h"
#include "rf_schedule.h"
#include "rf_plan.h"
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
#include "psram.h"
#include "rf_trace.h"
#include "rf_probe.h"
#include "rf_probe_run.h"
#include "rf_spectrum.h"
#include "rf_iq_run.h"
#include "status_led.h"
#include "uwn_link_run.h"
#include <TfaWeatherSensor.h>
#include <FineOffsetSensor.h>
#include <VevorSensor.h>

#include <RadioLib.h>
#include <WeatherSensorCfg.h>
#include <WeatherSensor.h>
#include <vector>
#include <algorithm>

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
// copied once per change) - "Mine" (the logical sensor table), hidden
// (gCfg.rfIgnore) with the minimum signals (gCfg.rfMinRssi): the parsed copy
// of rfListsCopy(), so no packet reads a text the web task may be writing -
// and "Only my sensors".
bool          appliedForce = true;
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
uint32_t      phaseLeftMs[RF_PHASE_COUNT] = {};   // when each phase (RF_PHASES[i]) was last left: the rotation picks the least recent (rfNextPhaseLru)
int           appliedBand  = RF_BAND_EU868;   // radio band in use (rf_band.h)
int           protoSet     = 0;      // protocol set applied (RF_PROTO_*, rfProtoSetFor(gCfg.rfProto))
int           appliedCfg   = 0;      // gCfg.rfProto it was derived from (RF_PROTO_AUTO: searching)
int           detectedProto = 0;     // auto search: type stored since the start (0 = none)
// Dwell times: rfPhaseDwellMs() (rf_sensors_data.cpp). WH31 / WH40 / WH51 /
// WH57 send every 49-79 s and are then heard only every few transmissions
// while alternating - alternating is not recommended for them.

// IT+ and Fine Offset in one phase: IT+ sensors were measured at 868.22-868.30
// MHz (often 50-75 kHz low, hence 868.26 MHz for IT+ alone); Fine Offset EU
// sensors were measured at 868.344-868.346 MHz +-35 kHz (rf_band.h). 868.28 MHz
// with the next wider SX1262 filter (312 kHz, 868.12-868.44 MHz) is the middle
// of the outer edges of both (lowest IT+ about 868.17, highest Fine Offset about
// 868.385 MHz incl. deviation), for about 1.2 dB less sensitivity than 234 kHz.
// Fine Offset alone: 868.35 MHz, 234 kHz (868.23-868.47 MHz).
constexpr float SHARED_BW_KHZ = 312.0f;   // frequency per band: rfBandSharedFreqMhz() (rf_band.h)

TfaWeatherSensor tfa;
FineOffsetSensor fo;
VevorSensor vev;

void onLoraRadioTaken() { receiving = false; ulRxAbandon(); }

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
    const AutoResult res = autoSearchPacket(autoSearch, id, (uint8_t)receivedProto, rssi, true, millis(), &c);   // V4: RSSI threshold for its LNA
    if (res != AUTO_NONE && c) lockType(*c, res == AUTO_LOCK_WEAK);
}

int16_t startPhase()
{
    if (phase == RF_PROTO_BRESSER) return ws.startReceive();   // re-registers the library's IRQ handler
    if (phase == RF_PROTO_VEVOR) {
        VevorSensor::RxConfig c;
        c.frequencyMhz = rfBandVevorFreqMhz(appliedBand); c.bandwidthKhz = rfBandVevorBwKhz(appliedBand);   // rf_band.h
        return vev.startReceive(c);
    }
    if (fineOffsetPhase()) {
        FineOffsetSensor::RxConfig c;            // fixed length (32 bytes, 64 during a capture): also holds an IT+ frame
        c.frameLen = foFrameLen = wantedFoFrameLen();
        c.frequencyMhz = rfBandFoFreqMhz(appliedBand); c.bandwidthKhz = rfBandFoBwKhz(appliedBand);   // US 915 MHz: rf_band.h
        if (protoSet & RF_PROTO_ITPLUS17) { c.frequencyMhz = rfBandSharedFreqMhz(appliedBand); c.bandwidthKhz = SHARED_BW_KHZ; }
        return fo.startReceive(c);
    }
    TfaWeatherSensor::setFrequency(rfBandItFreqMhz(appliedBand));   // rf_band.h
    return tfa.startReceive(phase == RF_PROTO_ITPLUS17 ? TfaWeatherSensor::IT_PLUS_17241 : TfaWeatherSensor::IT_PLUS_9579);
}

bool isMine(uint32_t id) { return std::find(mineIds.begin(), mineIds.end(), id) != mineIds.end(); }
// as rfStateOf() == RF_STATE_HIDDEN, on the applied copies: an exact entry, or a short Ecowitt entry for a sensor that is not ★
bool isHidden(uint32_t id)
{
    const RfHiddenMatch m = idLists.hiddenMatch(id);
    return m == RF_HID_EXACT || (m == RF_HID_SHORT && !isMine(id));
}
// as rfMinRssiOf(): a ★ sensor's own minimum (its logical sensor), else the received-only list's
int minRssiOf(uint32_t id)
{
    LogicalSensor e;
    if (isMine(id) && lsGetBySourceId(id, e)) return e.minRssiDbm;
    return idLists.minRssiOf(id);
}

// May enter the table: not hidden, and "Mine" while only those are accepted.
// A hidden ID is noted for "hidden sensors in range".
bool lastBelowMin = false;   // the last refusal was "below the minimum signal" (radio trace text)
bool lastHeld = false;       // the last refusal was the plausibility guard (rf_confirm.h, radio trace text)
bool idAccepted(uint32_t id, const char* model, float rssi)
{
    lastBelowMin = false;
    lastHeld = false;
    if (netSlotOfId(id) >= 0 || compSlotOfId(id) >= 0) return false;   // network / computed sensors' IDs (net_sensor.h, computed.h): never a radio frame
    if (isHidden(id)) { rfNoteHidden(id, model, rssi, millis()); return false; }
    const int minDbm = minRssiOf(id);   // expert setting: a weaker packet is not this sensor's (a neighbour's twin)
    if (minDbm && rssi < (float)minDbm) { lastBelowMin = true; return false; }
    return !onlyMine || isMine(id);
}

// Receive scheduling (rf_schedule.h): the phase of a known sensor whose packet
// is due now, 0 = none. With sensors marked "mine" only those are followed -
// a neighbour's sensor must not take the receiver away from one's own.
int schedTracked = 0;   // sensors with a learned interval in the phase set (status page)
int curSet = 0;         // the phase set of this pass (the UWN-Link windows ask whether a sensor's packet is due)

// Step U3 / U4 measurement (docs/design/inputs-values-outputs.md "RAM / stack"): the scheduler loops copy every used
// entry of the radio table per call. With debug mode on, the average / maximum time of one call and the loop task's
// stack low are logged once a minute. Above ~200 us the writer should keep a small schedule mirror instead.
struct SchedTiming {
    uint32_t calls = 0, sumUs = 0, maxUs = 0;
    unsigned long lastLogMs = 0;
    void note(uint32_t us, unsigned long now)
    {
        calls++; sumUs += us; if (us > maxUs) maxUs = us;
        if (!gCfg.debugMode || now - lastLogMs < 60000UL) return;
        dbgSerial.printf("RF table: scheduler loops %u calls, avg %u us, max %u us, used entries %d, loop task stack low %u bytes\n",
                         (unsigned)calls, (unsigned)(sumUs / calls), (unsigned)maxUs, rfUsedCount(),
                         (unsigned)uxTaskGetStackHighWaterMark(nullptr));
        calls = sumUs = maxUs = 0;
        lastLogMs = now;
    }
} schedTiming;

int scheduledPhase(int set, unsigned long now)
{
    RfSchedEntry e[RF_MAX_SENSORS];
    int n = 0;
    const uint32_t t0 = (uint32_t)micros();
    rfForEach([&](int, const RfSensorReading& r) {
        if (!r.periodMs || r.proto == RF_PROTO_DAVIS || rfNoRadio(r.proto)) return;
        const int ph = rfPhaseSet(r.proto);
        if (!(set & ph) || (!mineIds.empty() && !isMine(r.id))) return;
        e[n++] = { (uint8_t)ph, (uint32_t)r.schedMs, r.periodMs };
    });
    schedTracked = n;
    schedTiming.note((uint32_t)micros() - t0, now);
    return rfSchedDuePhase(e, n, (uint32_t)now);
}

// A wireless sensor's predicted packet in [fromMs, fromMs + lenMs): a UWN-Link search window stays closed then (uwn_link_run.h).
bool sensorDueWithin(uint32_t fromMs, uint32_t lenMs)
{
    const unsigned long t[3] = { fromMs, fromMs + lenMs / 2, fromMs + lenMs };
    for (unsigned long x : t) if (scheduledPhase(curSet, x)) return true;
    return false;
}

// The frames with a weak check (IT+, WH25 / WN32): taken only when they agree with the previous frame of the ID (rf_confirm.h).
// The guard's memory is in the PSRAM, allocated at the first such frame; without it (no memory at all) frames are taken as before.
bool confirmed(uint32_t id, const RfConfirmValues& v)
{
    static const std::unique_ptr<RfConfirm, BigFree> guard = bigNew<RfConfirm>();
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
    RfWriter w(idx);   // the working copy; committed before srcRfPacket() reads the entry
    RfSensorReading& r = *w;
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
    w.commit();
    srcRfPacket(idx, false, 0.0f, false);
    dbgSerial.printf("RF sensor 0x%08lX (IT+): %.1f C%s, RSSI %.0f dBm%s%s\n", (unsigned long)id, f.tempC,
                     f.hasHumidity ? (String(", ") + f.humidity + " %").c_str() : "", rssi,
                     f.weakBattery ? ", battery low" : "", f.newBattery ? ", new battery" : "");
    autoLock(r.proto, id, rssi);
    return RF_TR_OK;
}

static_assert(SENSOR_TYPE_SOIL == 4, "rfIsSoilTempSensor() (rf_sensors_data.cpp) uses 4");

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

// the ★ radio IDs (the sensor table) differ from the applied ones (no allocation: runs every loop)
static bool mineChanged()
{
    uint32_t ids[LS_MINE_MAX];   // a compare, no allocation: microseconds
    const size_t n = (size_t)lsMineIds(ids);
    if (n != mineIds.size()) return true;
    for (size_t k = 0; k < n; k++) if (mineIds[k] != ids[k]) return true;
    return false;
}

// the last radio-clock time (rfRadioClock())
static RfRadioClock lastClock;
static bool haveClock = false;

RfTraceResult storeFineOffset(const FoFrame& f, float rssi)
{
    uint32_t id = rfFineOffsetId(f);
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
    RfWriter w(idx);
    RfSensorReading& r = *w;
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
    ctRadioHeat(r);   // LDS01: a ★ sensor's running heater-on count (counter_store.h)
    r.packets++;
    packetsTotal++;
    statusLedPacket(isMine(id));
    RfValues v = rfFineOffsetValues(f);
    unsigned long rainGapMs;
    float rainDelta = rfStoreValues(r, v, now, rainGapMs);
    w.commit();
    srcRfPacket(idx, v.ok & RF_VAL_WIND, rainDelta, v.ok & RF_VAL_LIGHT, rainGapMs);
    dbgSerial.printf("RF sensor 0x%08lX (Fine Offset %s): RSSI %.0f dBm%s%s\n", (unsigned long)id, f.model, rssi,
                     f.batteryOk ? "" : ", battery low", repeat ? " (repeat)" : "");
    if (rfNominalIntervalMs(r) < 600000UL) autoLock(RF_PROTO_FINEOFFSET, id, rssi);   // 10-min sensors are never "the station"
    return RF_TR_OK;
}

uint8_t tracePhase()
{
    if (phase == RF_PROTO_BRESSER) return RF_TP_BRESSER;
    if (phase == RF_PROTO_VEVOR)   return RF_TP_VEVOR;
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
            if (fl && fl < len) {   // the frame; the rest of the fixed-length read is mostly noise,
                tp.rawLen = fl;     // but its first bytes are shown: what real sensors send after the sum (TODO 74)
                tp.tail = b + fl; tp.tailLen = len - fl;
            }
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
        VevorSensor::setRadio(&radio);
    }
    // switched off: the chip stops listening (it stayed in receive mode); a UWN-Link or LoRaWAN set it up anew when it needs it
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

    RfWriter wr(idx);
    RfSensorReading& r = *wr;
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
    wr.commit();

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

// VEVOR 7-in-1 (lib/VevorSensorReceiver). Returns how the frame was taken (radio trace); repeat = the burst's second
// copy of a frame already stored (about 30 ms later): only marked, so the reception counts one packet per 20 s.
RfTraceResult storeVevor(const VevorFrame& f, float rssi, bool& repeat)
{
    repeat = false;
    const uint32_t id = rfVevorId(f.channel, f.id);
    if (!idAccepted(id, RF_VEVOR_MODEL, rssi)) return RF_TR_IGNORED;
    const unsigned long now = millis();
    {
        RfSensorReading prev;
        if (rfReadById(id, prev) && prev.lastMs && now - prev.lastMs < RF_VEVOR_REPEAT_MS) { repeat = true; return RF_TR_OK; }
    }
    RfConfirmValues cv;   // an 8-bit sum only (rf_confirm.h): taken when the next frame agrees - normally the burst's second copy
    cv.hasT = true; cv.t = f.tempC;
    cv.hasH = true; cv.h = f.humidity;
    if (!confirmed(id, cv)) return RF_TR_IGNORED;
    const int idx = rfSlotFor(id, now, SRC_RF_FRESH_MS, 0, isMine(id));
    if (idx < 0) return RF_TR_IGNORED;
    RfWriter w(idx);
    RfSensorReading& r = *w;
    r.used      = true;
    r.id        = id;
    r.type      = SENSOR_TYPE_WEATHER1;
    r.decoder   = 0;
    r.proto     = RF_PROTO_VEVOR;
    r.model     = RF_VEVOR_MODEL;
    r.channel   = f.channel;
    r.rssi      = rssi;
    r.batteryOk = !f.batteryLow;
    r.packets++;
    packetsTotal++;
    statusLedPacket(isMine(id));
    RfValues v;
    v.ok          = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT;
    v.tempC       = f.tempC;
    v.humidity    = f.humidity;
    v.windAvgMs   = f.windKmh / 3.6f;
    v.windGustMs  = f.gustKmh / 3.6f;
    v.windDirDeg  = f.dirDeg;
    v.rainTotalMm = f.rainMm;
    v.uvIndex     = f.uvIndex;
    v.lightLux    = (float)f.lux;
    unsigned long rainGapMs;
    const float rainDelta = rfStoreValues(r, v, now, rainGapMs);
    w.commit();
    srcRfPacket(idx, true, rainDelta, true, rainGapMs);
    dbgSerial.printf("RF sensor 0x%08lX (VEVOR 7-in-1): RSSI %.0f dBm%s\n", (unsigned long)id, rssi, f.batteryLow ? ", battery bit set" : "");
    autoLock(RF_PROTO_VEVOR, id, rssi);
    return RF_TR_OK;
}

// The VEVOR phase: every frame goes to the radio trace (while one runs), also those that fail the checks.
void readVevor()
{
    uint8_t b[VEVOR_FRAME_LEN];
    float rssi;
    if (!vev.getRaw(b, rssi)) return;
    lastLifeSignMs = millis();
    RfTracePacket tp;
    tp.phase = RF_TP_VEVOR;
    tp.rssi = rssi; tp.raw = b; tp.rawLen = sizeof(b);
    tp.hasReadDelay = true; tp.readDelayMs = VevorSensor::lastReadDelayMs();
    VevorFrame f;
    const VevorCheck c = vevorDecode(b, sizeof(b), f);
    char vals[160];
    if (c == VEVOR_OK) {
        bool repeat = false;
        tp.result = storeVevor(f, rssi, repeat);
        if (!rfTraceRunning()) return;
        tp.protocol = "VEVOR"; tp.model = RF_VEVOR_MODEL;
        tp.check = tp.result != RF_TR_OK ? ignoredText(tp.result) : repeat ? "sum ok, counter ok (repeat in the burst)" : vevorCheckName(c);
        tp.hasId = true; tp.id = rfVevorId(f.channel, f.id);
        tp.nominalMs = VEVOR_INTERVAL_MS;
        snprintf(vals, sizeof(vals), "%.1f C %u %% wind %.1f gust %.1f km/h %u deg rain %.1f mm (%u) UV %u %lu lx%s cnt %u",
                 f.tempC, f.humidity, f.windKmh, f.gustKmh, f.dirDeg, f.rainMm, f.rainSteps, f.uvIndex, (unsigned long)f.lux,
                 f.batteryLow ? " batt-bit" : "", f.counter);
        tp.values = vals;
    } else {
        if (!rfTraceRunning()) return;
        tp.result = c == VEVOR_E_HEADER ? RF_TR_UNKNOWN : RF_TR_FAILED;
        if (c != VEVOR_E_HEADER) tp.protocol = "VEVOR";
        tp.check = vevorCheckName(c);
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
        RfSensorReading r;
        if (!rfReadById(s.sensor_id, r) || r.proto != RF_PROTO_BRESSER || (r.staleMask & RF_VAL_ANY)) s.valid = s.complete = false;
    }
}
} // namespace

void rfSensorsLoop()
{
    rfExpireValues(millis());
    rfTracePoll();
    gLoraRadioTakenHook = onLoraRadioTaken;   // also without wireless reception: the UWN-Link windows give way to LoRaWAN, virtual sensors ...
    if (rfIqLoop()) return;   // a raw I/Q capture waits for its trigger: it owns the radio, normal reception pauses (rf_iq_run.h)
    int mode = gCfg.rfEn;
    if (mode != activeMode) selectRadio(mode);
    // Davis (exclusive): its own receive task owns the radio (davis_rx.cpp).
    if (rfDavisMode(mode, gCfg.rfProto)) { rfProbeLoop(); rfSpectrumLoop(); davisRxLoop(); return; }   // (a probe / the spectrum end a running session here)
    if (davisRadioOwned()) {   // Davis mode just left: the radio needs a full set-up again
        davisRxStop();
        receiving = false;
        lastStartMs = 0;
        lastError = 0;
        protoSet = 0;
        appliedForce = true;
    }
    if (mode == RF_RADIO_OFF) {   // no FSK reception: a UWN-Link listens all the time
        if (ulRxStep((uint32_t)millis(), nullptr, false, 0) == UL_RX_BUSY) return;
        rfProbeLoop();   // a running probe ends ("reception settings changed") and frees the spectrum
        rfSpectrumLoop();
        return;
    }
    if (!initialized) {
        gLoraRadioTakenHook = onLoraRadioTaken;
        WeatherSensor::setRawHook(bresserRaw);
        lastError = ws.begin(RF_MAX_SENSORS, false);   // slots + first start; filters below
        receiving = lastError == RADIOLIB_ERR_NONE;
        lastStartMs = millis() | 1;
        lastLifeSignMs = millis();
        initialized = true;
        appliedForce = true;              // force the filter update below
    }
    // Sensor states from the settings (live; compared every loop, cheap)
    if (appliedForce || mineChanged() || rfListsGeneration() != appliedListsGen || appliedOnly != gCfg.rfOnlyMine) {
        appliedForce = false;
        appliedListsGen = rfListsCopy(idLists);
        appliedOnly = gCfg.rfOnlyMine;
        mineIds   = lsMineIdList();
        onlyMine  = appliedOnly && !mineIds.empty();
        // Bresser: the library filters "Only my sensors"; hidden IDs are
        // dropped in copySlot(). Library slots of sensors leaving our table
        // are freed by freeStaleLibrarySlots().
        ws.setSensorIds(onlyMine ? mineIds : std::vector<uint32_t>(), std::vector<uint32_t>());
        // Only entries no longer accepted are dropped; the others keep their
        // values (a change of the "Mine" order just renumbers them).
        rfRemoveRejected();
        dbgSerial.printf("RF sensors: accepting %s%s\n", onlyMine ? "only the star sensors" : "any sensor ID",
                         idLists.hidden.empty() ? "" : " (some hidden)");
    }
    // Protocol set changed (settings, auto search locked) or time to switch
    // to the next phase. Auto (search) = all families in rotation.
    const int cfg = rfBandProto(gCfg.rfBand, gCfg.rfProto);
    if (gCfg.rfBand != appliedBand) {               // band switched (settings, wizard): restart in the new band
        appliedBand = gCfg.rfBand;
        protoSet = 0;
        receiving = false;
        dbgSerial.printf("RF sensors: band %s\n", rfBandName(appliedBand));
    }
    int protos = rfProtoSetFor(cfg) & rfBandProtos(appliedBand);
    if (!protos) protos = RF_PROTO_FINEOFFSET;      // only in the US band (Bresser alone; EU: every type is in the band)
    int set = rfPhaseSet(protos);
    curSet = set;
    if (cfg == RF_PROTO_AUTO && appliedCfg != RF_PROTO_AUTO) {
        detectedProto = 0;
        autoWeak = false;
        autoSearchStart(autoSearch, millis());
        dbgSerial.println(rfBandUs(appliedBand) ? "RF sensors: auto search - IT+ 17.241 kbit/s + Fine Offset, IT+ 9.579 kbit/s and VEVOR in turn, US 915 MHz"
                                                 : "RF sensors: auto search - Bresser, IT+ 17.241 kbit/s + Fine Offset, IT+ 9.579 kbit/s and VEVOR in turn");
    }
    appliedCfg = cfg;
    if (cfg == RF_PROTO_AUTO) {   // the falling threshold may reach a candidate without a new packet; after 30 min the best weak one (rf_autosearch.h)
        const AutoCand* c = nullptr;
        const AutoResult res = autoSearchTick(autoSearch, millis(), &c, true);   // V4 base threshold
        if (res != AUTO_NONE && c) lockType(*c, res == AUTO_LOCK_WEAK);
    }
    if (protos != protoSet) {
        protoSet = protos;
        phase = rfFirstPhase(set);                     // first enabled, starting with Bresser
        phaseStartMs = millis();
        receiving = false;
    } else if (set & (set - 1)) {                   // more than one phase
        // a known sensor's packet is due: its phase (rf_schedule.h); otherwise rotate
        const int due = scheduledPhase(set, millis());
        if (due ? due != phase : millis() - phaseStartMs >= rfPhaseDwellMs(phase, fineOffsetPhase())) {
            const int left = phase;
            const int li = rfPhaseIndex(left);
            if (li >= 0) phaseLeftMs[li] = (uint32_t)millis();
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
    // UWN-Link (uwn_link_run.h): its receive windows take the radio from the FSK phases for a moment; between them the sensors go on
    {
        uint32_t slotMs = 0;   // one rotation of the phases: the FSK slot of the free link listening
        for (int ph : RF_PHASES)
            if (set & ph) slotMs += rfPhaseDwellMs(ph, ph == RF_PROTO_ITPLUS17 && (protoSet & RF_PROTO_FINEOFFSET));
        // what the FSK search still has to find (uwn_link.h: ulFskPlan): the ★ sensors (or, without any, the table's entries) seen in the last 24 h
        // that have no learned interval yet; sensors seen in the last hour without one raise the search's share (counted once a second)
        static int expected = 0, locked = 0, recentUnlocked = 0;
        static unsigned long countedMs = 0;
        if (!countedMs || millis() - countedMs >= 1000UL) {
            countedMs = millis() | 1;
            expected = locked = recentUnlocked = 0;
            const unsigned long nowC = millis();
            rfForEach([&](int, const RfSensorReading& r) {
                if (r.proto == RF_PROTO_DAVIS || rfNoRadio(r.proto) || (!mineIds.empty() && !isMine(r.id))) return;
                const unsigned long age = nowC - r.lastMs;
                if (age <= UL_FSK_EXPECT_MS) { expected++; if (r.periodMs) locked++; }
                if (age <= UL_FSK_RECENT_MS && !r.periodMs) recentUnlocked++;
            });
            if (!mineIds.empty() && expected < (int)mineIds.size()) expected = (int)mineIds.size();   // ★ sensors not heard since the start are expected too
        }
        const UlRxStep link = ulRxStep((uint32_t)millis(), sensorDueWithin, true, slotMs, expected, locked, recentUnlocked);
        if (link == UL_RX_BUSY) return;           // a window is open: no FSK reception, probe or spectrum now
        if (link == UL_RX_CLOSED) { receiving = false; phaseStartMs = millis(); }   // the chip is set up for FSK again below; the phase's dwell starts anew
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
    if (!receiving) { rfSpectrumLoop(); return; }

    if (phase == RF_PROTO_VEVOR) { readVevor(); rfProbeLoop(); rfSpectrumLoop(); return; }
    if (phase != RF_PROTO_BRESSER) { readFsk(); rfProbeLoop(); rfSpectrumLoop(); return; }
    freeStaleLibrarySlots();
    ws.lastSlot = -1;
    bHave = false;
    DecodeStatus res = ws.getMessage();
    bool taken = false;
    if (res == DECODE_OK && ws.lastSlot >= 0) taken = copySlot(ws.lastSlot);
    if (bHave) { bHave = false; traceBresser(res, ws.lastSlot, taken); }
    rfProbeLoop();
    rfSpectrumLoop();
}

void rfSensorsRadioUsedElsewhere() { receiving = false; ulRxAbandon(); }

bool rfSensorsProbeIdAllowed(uint32_t id) { return !isHidden(id) && (!onlyMine || isMine(id)); }

bool rfSensorsProbePossible()
{
    return gCfg.rfEn && initialized && receiving && !rfDavisMode(gCfg.rfEn, gCfg.rfProto) && !davisRadioOwned() &&
           (appliedBand == RF_BAND_EU868 || appliedBand == RF_BAND_US915) &&
           (protoSet & (RF_PROTO_FINEOFFSET | RF_PROTO_VEVOR | (appliedBand == RF_BAND_EU868 ? RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9 | RF_PROTO_BRESSER : 0)));
}

void rfSensorsProbeWindow(float freqMhz, unsigned long untilMs, RfBurstDetector& det, bool lnaBypass)
{
    radio.standby();
    radio.clearPacketReceivedAction();   // the normal receivers' handlers see nothing
    ConfigFSK_t c;
    c.frequency          = freqMhz;
    c.bitRate            = 17.241f;
    c.frequencyDeviation = 50.0f;
    c.receiverBandwidth  = 9.7f;         // narrower than the signal: no decoding, the RSSI of one tone
    c.power              = 10;
    c.preambleLength     = 8;
    int16_t st = radio.beginFSK(c);
    if (st == RADIOLIB_ERR_NONE) st = radio.startReceive();
    if (st == RADIOLIB_ERR_NONE) {
        if (lnaBypass && femRxBypass(true)) delayMicroseconds(1000);   // settle time as Meshtastic allows it
        while ((long)(millis() - untilMs) < 0) {
            const uint32_t t = (uint32_t)micros();
            det.feed(t, radio.getRSSI(false));   // instantaneous RSSI
        }
    } else {
        dbgSerial.printf("RF probe: radio set-up failed (%d)\n", st);
    }
    if (lnaBypass) femRxBypass(false);
    radio.standby();
    receiving = false;   // the next loop sets the phase up again (frequency, bandwidth, interrupt handler)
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

void rfSensorsPlanUses(RpUse* out, int& n, int cap, uint32_t nowMs, uint32_t horizonMs)
{
    // a UWN-Link's predicted windows - also with the wireless sensors off (a home node with link and virtual sensors)
    const bool davisMode = rfDavisMode(gCfg.rfEn, gCfg.rfProto);   // no link reception in Davis mode
    if (!davisMode) ulRxPlanUses(out, n, cap, nowMs, horizonMs);
    if (!gCfg.rfEn || !initialized || davisMode) return;
    rfForEach([&](int, const RfSensorReading& r) {   // every phase: the TX interrupts whichever is listening
        if (!r.periodMs || r.proto == RF_PROTO_DAVIS || rfNoRadio(r.proto) || (!mineIds.empty() && !isMine(r.id))) return;
        uint32_t due[RF_SCHED_MAX_MISSED];
        const int nd = rfSchedWindows((uint32_t)r.schedMs, r.periodMs, nowMs, horizonMs, RP_RX_CORE_MS, due, RF_SCHED_MAX_MISSED);
        for (int i = 0; i < nd; i++) rpAddNearest(out, n, cap, { due[i] - RP_RX_CORE_MS, due[i] + RP_RX_CORE_MS, RP_RX, r.id }, nowMs);
    });
}

bool rfRadioClock(RfRadioClock& out) { if (haveClock) out = lastClock; return haveClock; }

// The radio table has ONE writer, the loop task (rf_table.h). The seqlock of its entries is only valid for that;
// a write from another task is logged (once), the cure is to move the writer into the loop task.
extern TaskHandle_t loopTaskHandle;   // Arduino core (cores/esp32/main.cpp)
void rfWriterTaskCheck()
{
    static bool warned = false;
    if (!warned && loopTaskHandle && xTaskGetCurrentTaskHandle() != loopTaskHandle) {
        warned = true;
        dbgSerial.printf("RF table: written from task '%s', not the loop task - the seqlock needs one writer\n", pcTaskGetName(nullptr));
    }
}
