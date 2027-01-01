#include "weewx_out.h"
#include "strike_watch.h"
#include "conn_error.h"
#include "i18n.h"
#include "fw_update.h"
#include "value_read.h"
#include "davis_rx.h"
#include "davis_diag.h"
#include "derived_now.h"
#include <esp_app_desc.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>
#include "rollback_guard.h"
#include <Arduino.h>

/**
 * Universal Weather Node – Heltec WiFi LoRa V3
 *
 * Sensors:
 *   - Davis rain sensor     (reed switch, PCNT)
 *   - Davis wind sensor     (reed switch wind speed PCNT + potentiometer direction ADC)
 *   - SHT4x / BME280 / BMP390 / BMP280 (temperature, humidity, pressure – I2C, any mix)
 *   - DS18B20 Bus 1         (up to 3 sensors, 1-Wire)
 *   - LiPo battery          (voltage measurement via voltage divider + ADC, optional)
 *   - V4 Full only (board_io.cpp, all off by default): AUX analog + pulse
 *     input, heater/fan outputs (PWM, on/auto), fan tacho, Victron VE.Direct
 *
 * Transmission: LoRaWAN (CayenneLPP or compact binary, region configurable)
 * and/or WiFi + MQTT, see README.md.
 *
 * Configuration: the web interface (settings, setup wizard). Without a Wi-Fi
 * network, hold the user button (GPIO 0) for 3 s: the node opens the setup
 * access point (wifi_ap.h, SSID WeatherNode-XXXX, QR code on the display).
 * On the first start (not provisioned yet) it opens by itself. All
 * parameters are stored in NVS (cfgdata partition).
 *
 * Button operation:
 *   Short press → turn on display for 20 s
 *   Hold 3 s    → setup access point
 *
 * LoRaWAN downlink commands (FPort 1 only - other ports are ignored, 1 byte):
 *   0x01 → reset rain accumulator (since start)
 *   0x02 → restart device
 *   0x03 → open the setup access point
 *   0x04 → enable debug mode (persistent)
 *   0x05 → disable debug mode (persistent)
 *   0x06 → reset AUX pulse total (V4 Full)
 *   0x10 → set parameter(s): [0x10, paramId, valueMSB, valueLSB, ...]
 *           paramId 1..50 (signed 16-bit values, validated — see ParamId in
 *           params.h, also reachable via MQTT and the web settings page)
 *   0xFF → reset settings (settings_reset.h): defaults, network access,
 *           admin password and LoRaWAN keys kept; restart
 *
 * Payload channel/field mapping: see README.md ("Payload") and
 * chirpstack/decoder.js - lora_payload.cpp is the encoder.
 *
 * File layout: this file is orchestration only (setup/loop, sampling,
 * button, LoRaWAN send). See sensors.cpp (sensor reads), lora_payload.cpp
 * + payload_binary.cpp (CayenneLPP/binary encoding), portal.cpp (decoder / calibration page
 * helpers for web_api.cpp), config.cpp (NVS), params.cpp (shared downlink/MQTT parameters),
 * wifi_mqtt.cpp / web_api.cpp (parallel WiFi+MQTT transport).
 */

// ============================================================================
// INCLUDES
// ============================================================================
// The SX1262 instance, the OLED and the board peripherals live in
// heltec_board.cpp (BoardSX1262: Heltec V4 RF front end, radio_board.h).
#include <SSD1306Wire.h>
extern SSD1306Wire display;
#include <RadioLib.h>
#include "heltec_board.h"
#include "radio_board.h"
#include <pins_arduino.h>
#include <esp_task_wdt.h>
#include "reset_history.h"
#include "settings_reset.h"
#include <esp_netif.h>
#include <esp_event.h>
#include <WiFi.h>
#include "config.h"
#include "config_oldkeys.h"
#include "globals.h"
#include "status_led.h"
#include "params.h"
#include "units.h"
#include "wifi_mqtt.h"
#include "wifi_ap.h"
#include "web_api.h"
#include "counter_store.h"
#include "history.h"
#include "series.h"
#include "hist_sample.h"
#include "view_state.h"
#include "rain_stats.h"
#include "sensors.h"
#include "station_table.h"
#include "lora_payload.h"
#include "lw_interval.h"
#include "oled_display.h"
#include "serial_log.h"
#include "syslog_run.h"
#include "partition_check.h"
#include "gnss.h"
#include "time_sync.h"
#include "wx_upload.h"
#include "system_restart.h"
#include "board_io.h"
#include "low_power.h"
#include "battery_guard.h"
#include "lora_transport.h"
#include "wind_window.h"
#include "vs_run.h"
#include "rf_plan.h"
#include "rf_probe.h"
#include "rf_probe_run.h"
#include "net_sensor.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "sources.h"
#include "computed.h"
#include "calibration.h"
#include "records.h"
#include "astro.h"
#include "alarms.h"
#include "oled_screens.h"
#include "button_logic.h"
#include <esp_random.h>
#include "custom_upload.h"
#include "out_status.h"
#include "loxone.h"
#include "psram.h"
#include "value_pool.h"
#include "board_publish.h"
#include "uwn_link_run.h"
#include <new>

// ============================================================================
// DISPLAY MANAGEMENT
// ============================================================================
// Start + duration rather than an absolute end time, so the timeout stays
// correct across the millis() wrap (every 49.7 days).

static bool          displayActive    = false;
static unsigned long displayOnSinceMs = 0;
static unsigned long displayOnForMs   = 0;

static uint8_t       displayScreen    = 0;   // oled_screens.h OledScreen
static unsigned long displayScreenMs  = 0;   // when the current screen was drawn (rotation)
static int           displayContrast  = -1;
constexpr int        QR_CONTRAST      = 100;   // the QR screen's brightness at most (0..255)

static void drawDisplay();

// Screensaver (screensaver.h, Settings -> Display): every saverMin minutes it takes over the display
// for saverSec seconds. Frames are rendered straight into the driver's buffer (no RAM of its own),
// one per SAVER_FRAME_MS from the loop; any PRG press ends it.
static bool          saverRunning = false;
static unsigned long saverStartMs = 0, saverLastMs = 0, saverFrameMs = 0;
static SaverScene    saverScene;
constexpr unsigned long SAVER_FRAME_MS = 120;

static void saverFrame()
{
    unsigned long el = millis() - saverStartMs;
    const unsigned long dur = (unsigned long)gCfg.saverSec * 1000UL;
    if (el > dur) el = dur;
    saverRender(saverScene, (uint32_t)el, (uint32_t)dur, display.buffer);
    display.display();
    saverFrameMs = millis();
}

// Ends a takeover (time up, key press, display off); redraw = bring the normal screen back
static void saverStop(bool redraw)
{
    if (!saverRunning) return;
    saverRunning = false;
    saverLastMs  = millis();
    displayScreenMs = millis();   // the restored screen gets its full rotation time
    if (redraw && displayActive) { drawDisplay(); display.display(); }
}

static void saverPoll()
{
    if (saverRunning) {
        if (!displayActive || gCfg.saverMode == SV_OFF || millis() - saverStartMs >= (unsigned long)gCfg.saverSec * 1000UL) saverStop(true);
        else if (millis() - saverFrameMs >= SAVER_FRAME_MS) saverFrame();
        return;
    }
    if (gCfg.saverMode == SV_OFF || !displayActive) return;
    if (millis() - saverLastMs < (unsigned long)gCfg.saverMin * 60000UL) return;
    SaverInput in;
    if (gCfg.saverMode == SV_FIGURE) oledSaverInput(in);
    saverScene   = saverStart((uint8_t)gCfg.saverMode, in, esp_random());
    saverRunning = true;
    saverStartMs = millis();
    saverFrame();
}

// Switches the display on and redraws the latest values - turning it on
// alone would show whatever was drawn last (possibly hours-old data or the
// "LoRaWAN Join..." screen). A PRG press: 20 s, the configured minutes
// in mode 2, always on in mode 1 outside the night hours (Settings → Display).
static bool displayNight();
static void activateDisplay(unsigned long durationMs = 20000)
{
    if (durationMs == 20000 && gCfg.dispMode == 2) durationMs = (unsigned long)gCfg.dispMinutes * 60000UL;
    if (durationMs == 20000 && gCfg.dispMode == 1 && !displayNight()) durationMs = 0xFFFFFFFFUL;   // "always on" stays on
    const uint16_t mask = oledScreenMask();
    if (!displayActive || !(mask & (1 << displayScreen)))   // the first enabled screen; the Wi-Fi QR code first while the own AP runs
        displayScreen = (mask & (1 << OS_QR)) ? (uint8_t)OS_QR : oledNextScreen(OS_COUNT - 1, mask);
    if (!displayActive) saverLastMs = millis();   // the first takeover a full interval after switching on
    saverRunning     = false;
    displayActive    = true;
    displayOnSinceMs = millis();
    displayOnForMs   = durationMs;
    displayScreenMs  = millis();
    display.displayOn();
    drawDisplay();
    display.display();
}

static bool displayNight()
{
    struct tm lt;
    return gCfg.dispNightFrom != gCfg.dispNightTo && localTimeNow(lt) &&
           oledNightNow(gCfg.dispNightFrom, gCfg.dispNightTo, lt.tm_hour);
}

// Orientation (Settings → Display): 0 = as older firmware drew it (the
// SSD1306 default after display.init()), 1 = rotated by 180°.
static int displayFlip = -1;

static void updateDisplayState()
{
    // the QR screen dimmer: at full brightness the white glares in a phone camera and the code is hard to read
    const bool qr = apSetupActive() || displayScreen == OS_QR || (!gCfg.setupDone && apSetupWasJoined());
    const int contrast = qr && gCfg.dispContrast > QR_CONTRAST ? QR_CONTRAST : gCfg.dispContrast;
    if (displayContrast != contrast) { displayContrast = contrast; display.setContrast((uint8_t)displayContrast); }
    if (displayFlip != gCfg.dispFlip) {
        displayFlip = gCfg.dispFlip;
        if (displayFlip) display.flipScreenVertically(); else display.resetOrientation();
    }
    // mode 1: always on (outside the night hours)
    // (until the setup wizard is finished the display stays on, whatever the mode: the node shows where to open it - first_setup.h)
    const bool stayOn = displayStaysOn(gCfg.dispMode, gCfg.setupDone, displayNight(), apSetupActive());
    if (stayOn && !displayActive) activateDisplay(0xFFFFFFFFUL);
    if (!stayOn && gCfg.dispMode == 1 && displayActive && displayOnForMs == 0xFFFFFFFFUL && displayNight()) displayOnForMs = 0;
    if (!stayOn && gCfg.dispMode != 1 && displayActive && displayOnForMs == 0xFFFFFFFFUL) {   // "always" switched off: the usual timeout
        displayOnSinceMs = millis();
        displayOnForMs = 20000;
    }
    if (displayActive && displayOnForMs != 0xFFFFFFFFUL && millis() - displayOnSinceMs >= displayOnForMs) {
        displayActive = false;
        saverRunning = false;
        display.displayOff();
        return;
    }
    // rotation through the enabled screens
    if (displayActive && !saverRunning && millis() - displayScreenMs >= (unsigned long)gCfg.dispRotateSec * 1000UL) {
        displayScreenMs = millis();
        const uint8_t next = oledNextScreen(displayScreen, oledScreenMask());
        if (next != displayScreen || displayScreen != OS_CLASSIC) {   // the classic screen alone: redrawn per cycle as before
            displayScreen = next;
            drawDisplay();
            display.display();
        }
    }
}

// ============================================================================
// BUTTON HANDLER (GPIO 0, active LOW)
//   Short press (< 3 s, on release) → next screen, or turn the display on for 20 s
//   Long press  (≥ 3 s)            → open the setup access point (QR code on the display)
//   (decision in button_logic.h)
//
// Note: GPIO0 must NOT be held during power-on/reset (triggers bootloader).
//       The setup access point is therefore opened via long press during operation,
//       or automatically on the first start (not provisioned).
//
// An ISR on CHANGE captures press and release timestamps so that button
// events are never missed, even while sendLoRa() blocks for several seconds.
// The ISR only writes volatile variables; all actual actions happen in the
// main context via handleButton().
// ============================================================================
// The settings: the defaults in flash until setup() puts a copy in the PSRAM (globals.h).
static const Config kCfgDefaults;
Config* gCfgPtr = const_cast<Config*>(&kCfgDefaults);

static volatile unsigned long isrPressedAtMs  = 0;
static volatile unsigned long isrReleasedAtMs = 0;
static volatile bool          isrPressEvent   = false;
static volatile bool          isrReleaseEvent = false;
// Guards the four variables above: handleButton() takes and clears them in
// one step, so an edge arriving in between is not lost.
static portMUX_TYPE           buttonMux       = portMUX_INITIALIZER_UNLOCKED;

void IRAM_ATTR buttonISR()
{
    // Simple software debounce: ignore edges < 50 ms after the previous one
    static unsigned long lastEdgeMs = 0;
    unsigned long now = millis();
    if (now - lastEdgeMs < 50) return;
    lastEdgeMs = now;

    bool pressed = digitalRead(PIN_BUTTON) == LOW;
    portENTER_CRITICAL_ISR(&buttonMux);
    if (pressed) {
        isrPressedAtMs = now;
        isrPressEvent  = true;
    } else {
        isrReleasedAtMs = now;
        isrReleaseEvent = true;
    }
    portEXIT_CRITICAL_ISR(&buttonMux);
}

// The way in for setting up (F8): the setup access point with the normal web interface (wifi_ap.h) - on the first start, by
// PRG 3 s and by the LoRaWAN downlink. The display shows its QR code, name and password while it runs; a permanent access
// point that already runs is the way in itself: its QR screen is shown.
static void openSetupAccess(uint8_t reason)
{
    apSetupOpen(reason);
    displayScreen = OS_QR;
    displayScreenMs = millis();
    activateDisplay(apSetupActive() ? 0xFFFFFFFFUL : 120000UL);
}

// A short press: the next screen while the display is on with several screens, else switch it on
static void shortPress()
{
    const uint16_t mask = oledScreenMask();
    if (!displayActive || !(mask & (mask - 1))) { activateDisplay(20000); return; }
    displayScreen = oledNextScreen(displayScreen, mask);
    displayScreenMs = millis();
    if (displayOnForMs != 0xFFFFFFFFUL) displayOnSinceMs = millis();   // and stays on a while longer
    drawDisplay();
    display.display();
}

static void handleButton()
{
    static ButtonLogic button;

    // Take the ISR's events atomically (check-then-clear could drop an edge)
    portENTER_CRITICAL(&buttonMux);
    const bool          pressEvent   = isrPressEvent;
    const bool          releaseEvent = isrReleaseEvent;
    const unsigned long pressMs      = isrPressedAtMs;
    const unsigned long releaseMs    = isrReleasedAtMs;
    isrPressEvent = false;
    isrReleaseEvent = false;
    portEXIT_CRITICAL(&buttonMux);

    const uint8_t act = button.step(pressEvent, pressMs, releaseEvent, releaseMs, saverRunning,
                                    digitalRead(PIN_BUTTON) == LOW, millis());
    if ((act & BTN_SAVER_STOP) || ((act & BTN_SHORT) && saverRunning)) saverStop(true);   // a press during a takeover only ends it
    else if (act & BTN_SHORT) shortPress();
    if (act & BTN_LONG) {
        if (apPrgLongCloses(apSetupActive())) {   // held again: closed, the display back to the values
            apSetupClose("PRG held 3 s");
            activateDisplay(20000);
            const uint16_t m = oledScreenMask() & ~(1u << OS_QR);   // the values again, not the QR code of a closing access point
            if (m && displayScreen == OS_QR) displayScreen = oledNextScreen(OS_COUNT - 1, m);
        } else {
            openSetupAccess(APS_BUTTON);
        }
    }
}

// ============================================================================
// MEASUREMENT DATA
// ============================================================================
RTC_DATA_ATTR uint8_t loopCount = 0;
// Holds the place of the LoRaWAN_ESP32 library's RTC variables (4.0.0-4.0.4:
// bootcount 4 + session 302 + nonces 14 bytes in .rtc.data). The RTC_NOINIT
// copies that survive a restart (rain, reset history, AUX pulses) follow
// .rtc.data, so without it they would move by 320 bytes and be dropped after
// the update (wx_upload.cpp). Checked with nm on firmware.elf:
// _rtc_noinit_start = 0x50000348 as in 4.0.4 (the read in setup() keeps it
// from being dropped as unused).
RTC_DATA_ATTR uint8_t rtcLayoutKeep[320];

int  sendFailCount            = 0;
std::atomic<bool> setupAccessRequested{false};

// Uplinks in a row without any downlink. With ADR on (RadioLib default), the
// node sets ADRACKReq after 64 silent uplinks and the network server must
// answer within 32 more, so a working session never stays silent this long.
// After 3 x (64 + 32) silent uplinks the session is assumed broken (ADR has
// long since backed off to SF12) and a fresh join is scheduled - LoRaWAN 1.0.4
// recommends a rejoin once the ADR backoff is exhausted. Observed in the field:
// a session that never received a downlink again, while uplinks kept working.
// If a rejoin does not help (still no downlink at all), the threshold doubles
// each time up to 8x (2304 uplinks, 8 days at 300 s); any downlink resets it.
static constexpr uint32_t NO_DOWNLINK_REJOIN = 3 * (64 + 32);
static constexpr uint8_t  NO_DOWNLINK_MAX_SHIFT = 3;
static uint32_t uplinksWithoutDownlink = 0;
static uint8_t  noDownlinkShift = 0;

// ============================================================================
// SAMPLING AND AGGREGATION
// Wind is sampled every sampleSec (1 or 3 s): raw pulses + one vane reading
// go into the 10-min wind ring (3-s gust, WMO values) and into one WindAcc
// per path. Slow sensors (air sensors) are read every SLOW_SAMPLE_MS, at least
// once per base cycle. The base cycle is the shortest send interval
// (LoRaWAN, or MQTT if faster); at its end the globals (status page,
// history, display, weather-network feed) get the base window's values,
// and each path that is due sends its own window's values:
//   - LoRaWAN / MQTT: "interval" (since this path's last send) or "10 min"
//     (WMO values from the ring), see loraWindAgg / mqttWindAgg;
//   - Loxone UDP: "interval" (since its last send; loxSec 0 = every base cycle);
//   - weather networks: always the WMO 10-min wind (wx_upload.cpp).
// Rain: one running total (rainWindowTotalMm(), unaffected by a reset of
// rainMMSinceStart); every path reports the difference since its own last
// send (RainWindow).
// ============================================================================
enum PathIdx { PATH_BASE = 0, PATH_LORA = 1, PATH_MQTT = 2, PATH_LOX = 3, PATH_LINK = 4, PATH_COUNT = 5 };
static_assert(PATH_COUNT == SRC_PATHS, "wireless wind keeps one window per path (sources.h)");
// 10-min wind window (~5 KB): PSRAM if the board has some (setup(), psram.h)
static WindRing*     windRing = nullptr;
static WindAcc       windAcc[PATH_COUNT];
static RainWindow    rainWin[PATH_COUNT];
static RainRateRing  rainRateRing;   // rate over >= 5 min for short windows
static unsigned long pathLastMs[PATH_COUNT];
static constexpr unsigned long SLOW_SAMPLE_MS = 10000;   // air sensors: slow-changing values

static float         airTempSum       = 0.0f;   // board air sensors (sensors.h readBoardAir)
static float         airPressSum      = 0.0f;
static float         airHumSum        = 0.0f;
static int           airThCount       = 0;
static int           airPressCount    = 0;
static float         airLuxSum        = 0.0f;
static int           airLuxCount      = 0;
static int           windSampleCount  = 0;   // wind samples in the current base cycle (log only)
static unsigned long lastWindSampleMs = 0;
static unsigned long lastSlowSampleMs = 0;
unsigned long        lastSendMs       = 0;   // end of the last base cycle (json_payload: nextCycleInSec)
bool                 gLoraUplinkNextCycle = false;   // see loop()
bool                 gLoraUplinkPending   = false;   // see loop()

// Set while a send cycle is waiting on the non-blocking DS18B20 conversion
// (see loop()) - sampling/next-cycle checks are frozen during this window.
static bool          sendPending      = false;
static bool          vaneOffForMode   = false;   // true while low-power mode keeps the vane supply off
static unsigned long sendElapsedMs    = 0;

// ============================================================================
// SAMPLING FUNCTIONS
// ============================================================================

static void resetPath(int idx, unsigned long now)
{
    windAcc[idx].reset();
    srcRfWindReset(idx);
    rainWin[idx].reset(rainWindowTotalMm(), now);
    pathLastMs[idx] = now;
}

// One wind sample (every sampleSec). Also collects the rain pulses and
// runs the V4 Full I/O sampling (AUX analog, 2nd anemometer, outputs).
static void takeWindSample()
{
    PulseSample ps = readPulseCounters();   // also adds rain to rainMMSinceStart

    if (gCfg.windEn) {
        // Low-power mode: the vane supply is only on around the reading; the
        // filter (330R + 10k + up to 5k wiper, 1 uF: tau ~15 ms) starts fully
        // discharged and needs ~6 tau for < 0.3 % error (spent in light sleep).
        // Otherwise the supply stays on (also after leaving low-power mode).
        bool vaneSwitched = lowPowerActive() && boardPcbAllowed() && gCfg.vanePowerSave;
        if (vaneSwitched) { windVaneSupply(true); lowPowerSleep(100); }
        else windVaneSupply(true);
        uint16_t dir = readWindDirection();
        if (vaneSwitched) windVaneSupply(false);
        if (ps.windValid) {
            float gust = windRing->push(ps.windPulses, ps.elapsedMs, dir, true, gCfg.windMsPerPps);
            for (int i = 0; i < PATH_COUNT; i++) windAcc[i].add(ps.windPulses, ps.elapsedMs, dir, true, gust);
        }
    }
    ioSample();   // V4 Full: AUX analog input, 2nd anemometer, fan state for the stall check
    windSampleCount++;
}

// Slow sensors (every SLOW_SAMPLE_MS, at least once per base cycle).
static void takeSlowSample()
{
    const AirRead a = readBoardAir();
    if (a.th)    { airTempSum += boardTempC; airHumSum += boardHumidity; airThCount++; }
    if (a.press) { airPressSum += boardPressAbs; airPressCount++; }
    if (a.light) { airLuxSum += boardLux; airLuxCount++; srcBoardLight(boardLux); }   // sunshine per sample
}

// Rain rate of a path: its own window when that is >= 5 min, otherwise the
// rolling 5-min rate (a short MQTT / Loxone cycle would turn one tip into a
// cloudburst: 0.2 mm in 10 s = 72 mm/h).
static float rainRateFor(int idx, float total, unsigned long now)
{
    rainRateRing.push(total, now);
    if ((uint32_t)(now - rainWin[idx].startMs) >= RAIN_RATE_MIN_MS) return rainWin[idx].rateMmH(total, now);
    return rainRateRing.rateMmH(total, now);
}

// Wind/rain values of one path at the moment it sends.
static PathValues pathValues(int idx, int aggMode, unsigned long now)
{
    PathValues v;
    // wind from the selected source (board anemometer or a wireless sensor)
    WindStats w = srcIsRadio(SV_WIND) ? srcRfWind(idx, aggMode == WIND_AGG_10MIN)
                : (aggMode == WIND_AGG_10MIN) ? windRing->stats(WIND_SPAN_10MIN_MS, gCfg.windMsPerPps)
                                              : windAcc[idx].result(gCfg.windMsPerPps);
    // No valid sample in the window (all rejected, wireless sensor silent):
    // windValid stays false and the payloads leave wind out - not the
    // previous cycle's values as if they were current. Speed/gust 0 for the
    // globals; the vane keeps its last direction.
    w = srcBoardWind(w);   // the board anemometer entry's correction; a sensor's wind comes corrected (TODO 87)
    v.windValid  = w.valid;
    v.windDirDeg = (w.valid && w.dirValid) ? w.dirDeg : stSnap().base.windDirDeg;
    if (w.valid) {
        v.windSpeedMs = w.meanMs;
        v.windGustMs  = w.gustMs;
    }
    if (srcActive(SV_RAIN)) {
        const float total = rainWindowTotalMm();
        v.rainMm      = rainWin[idx].amount(total);
        v.rainRateMmH = rainRateFor(idx, total, now);
    }
    return v;
}

// End of a base cycle: the base window's values become the globals
// (status page, REST, history, display, weather-network feed).
static constexpr unsigned long CYCLE_LOG_EVERY_MS = 60000;   // cycle summary line in the log

static void computeFinalValues(unsigned long elapsedMs, unsigned long now)
{
    srcPoolSample();   // a wind / rain that is a pool value: its new sample, before the cycle's wind and rain are read (sources.h)
    if (srcActive(SV_WIND)) {
        PathValues b = pathValues(PATH_BASE, WIND_AGG_INTERVAL, now);
        stUpdate([&b](StationSnap& s) { s.base.windValid = b.windValid; s.base.windSpeedMs = b.windSpeedMs; s.base.windGustMs = b.windGustMs; s.base.windDirDeg = b.windDirDeg; });
        // logged when it starts (not every cycle: a short cycle would fill the 4-KB log)
        static bool windWasValid = true;
        if (!b.windValid && windWasValid) dbgSerial.println("Wind: no valid sample this cycle - left out (logged once until valid again).");
        windWasValid = b.windValid;
    } else {
        stUpdate([](StationSnap& s) { s.base.windValid = false; });
    }
    if (srcActive(SV_RAIN)) {
        const float total = rainWindowTotalMm();
        const float mm   = rainWin[PATH_BASE].amount(total);
        const float rate = rainRateFor(PATH_BASE, total, now);
        stUpdate([mm, rate](StationSnap& s) { s.base.rainMm = mm; s.base.rainRateMmH = rate; });
    }
    if (boardThPresent && airThCount > 0) {
        boardTempC    = airTempSum / airThCount;
        boardHumidity = airHumSum  / airThCount;
    }
    if (boardPressPresent && airPressCount > 0) boardPressAbs = airPressSum / airPressCount;
    if (boardLightPresent && airLuxCount > 0) boardLux = airLuxSum / airLuxCount;
    boardPublish(millis());   // the board sensors' values into the value pool (board_publish.h), before the formulas read them
    {   // once a minute: pool values older than their window go (value_read.h vrdExpire), also across the millis() wrap
        static uint32_t lastExpireMs = 0;
        const uint32_t nowMs = millis();
        if (nowMs - lastExpireMs >= 60000UL) { lastExpireMs = nowMs; vrdExpire(nowMs); }
    }
    {   // the views of the sensors' values (view_state.h): today's extremes, the sliding windows
        struct tm vlt;
        viewsCycle(VC_SENSORS, vwClockSec(), localTimeNow(vlt) ? rainYmd(vlt) : 0);
    }
    // computed values (computed.h) level by level around the station's publishes: level 0 (no station.*) into the value
    // pool before the sources read it, then the station values from the selected sources, then every higher level
    compStationCycle();
    {   // the views of the computed values (and the extremes of today): they are in the pool now
        struct tm vlt;
        viewsCycle(VC_DERIVED, vwClockSec(), localTimeNow(vlt) ? rainYmd(vlt) : 0);
    }
    configViewsCommitTick();   // after the first save: the stores of the station names (config.h)
    {   // today's ET0 sum (derived_now.h): the rate of the station values just published, times the cycle
        struct tm vlt;
        derivedEt0Cycle(localTimeNow(vlt) ? rainYmd(vlt) : 0, (uint32_t)elapsedMs);
    }
    airTempSum = airPressSum = airHumSum = airLuxSum = 0.0f;
    airThCount = airPressCount = airLuxCount = 0;

    const float cpuT = boardCpuTemperature();
    if (!isnan(cpuT)) cpuTemperature = cpuT;   // a driver error keeps the last reading
    // also for the display corner; the outputs still send it only with lipoEn
    batteryVolt    = (gCfg.lipoEn || gCfg.dispBattery) && !boardIsR8() ? readBatteryVoltage() : 0.0f;
    if (gCfg.lipoEn && !boardIsR8()) batteryGuardCycle(batteryVolt);   // deep-discharge protection (battery_guard.h)
    ioFinishCycle(elapsedMs);

    // Cycle summary at most once a minute: with a 10-30 s measurement cycle
    // it would otherwise push everything else out of the 4-KB log (serial_log.cpp).
    static unsigned long lastCycleLogMs = 0;
    static bool          cycleLogged    = false;
    if (!cycleLogged || now - lastCycleLogMs >= CYCLE_LOG_EVERY_MS) {
        cycleLogged = true;
        lastCycleLogMs = now;
        const StationSnap stn = stSnap();
        // the LiPo measurement off (the default): "off", not "0.00V" (read as an empty battery); like the OLED, below 2.5 V = USB
        char batt[12];
        if (!gCfg.lipoEn) snprintf(batt, sizeof(batt), "off");
        else if (batteryVolt < BATTERY_PRESENT_V) snprintf(batt, sizeof(batt), "USB");
        else snprintf(batt, sizeof(batt), "%.2fV", batteryVolt);
        dbgSerial.printf("[Cycle %d wind samples] Wind: %d°, %.1f m/s (gust %.1f) | "
                      "Rain: %.1f mm @ %.1f mm/h | Batt: %s | CPU: %.1f°C\n",
                      windSampleCount, stn.base.windDirDeg, stn.base.windSpeedMs, stn.base.windGustMs,
                      stn.base.rainMm, stn.base.rainRateMmH, batt, cpuTemperature);
    }
    windSampleCount = 0;
}

// A path is due once its interval has passed. A little slack (at most 2 s,
// at most half a base cycle) so a base cycle ending a few ms early does not
// push the send a whole cycle - but not more: half a base cycle let a path
// with a multiple of the base interval send up to 25 % too often.
static constexpr unsigned long PATH_JITTER_MS = 2000;
// UWN-Link TX (uwn_link_run.h): a packet that found the radio busy (a LoRaWAN uplink, a sensor packet) is held and tried again every
// LINK_RETRY_MS within its slot's tolerance, like the virtual sensors' frames; then the slot is given up and the next one follows
static UlTxRaster linkRaster;                    // send slots on a fixed raster (uwn_link.h): a deferred packet does not shift the next one
static bool          linkHeld = false;
static unsigned long linkHeldCycle = 0, linkHeldTolMs = 0, linkHeldTriedMs = 0;
static constexpr unsigned long LINK_RETRY_MS = 200;
static constexpr unsigned long FIRST_CYCLE_MS   = 30000;   // first base cycle after the start
static constexpr unsigned long MIN_GCD_CYCLE_MS = 10000;   // base cycle from the common divisor: not below

static unsigned long gcdMs(unsigned long a, unsigned long b)
{
    while (b) { const unsigned long t = a % b; a = b; b = t; }
    return a;
}

static bool pathDue(int idx, unsigned long now, unsigned long intervalMs, unsigned long baseMs)
{
    return now - pathLastMs[idx] + min(baseMs / 2, PATH_JITTER_MS) >= intervalMs;
}

// Thin LoRaWAN-specific parser: byte-frame commands map onto the shared,
// transport-agnostic actions in params.cpp/h, which are also reachable via
// the MQTT command topic (see wifi_mqtt.cpp). Commands are only accepted on
// DOWNLINK_PORT (README: FPort 1); other application ports are ignored.
static constexpr uint8_t DOWNLINK_PORT = 1;
static void processDownlink(uint8_t fPort, const uint8_t* data, size_t len)
{
    if (len < 1) return;
    if (fPort != DOWNLINK_PORT) {
        dbgSerial.printf("Downlink on FPort %u ignored (commands: FPort %u).\n", fPort, DOWNLINK_PORT);
        return;
    }

    switch (data[0]) {
        case 0x01:
            cmdResetRainAccumulator();
            break;
        case 0x02:
            cmdRestart();
            break;
        case 0x03:
            cmdRequestSetupAccess();
            break;
        case 0x04:
            cmdSetDebugMode(true);
            break;
        case 0x05:
            cmdSetDebugMode(false);
            break;
        case 0x06:
            cmdResetAuxPulses();
            break;
        case 0xFF:
            cmdFactoryReset();
            break;
        case 0x10: {
            // Format: [0x10, paramId, valueMSB, valueLSB, ...] (1..9)
            if (len < 4 || ((len - 1) % 3) != 0) {
                dbgSerial.println("Downlink: invalid parameter payload length.");
                break;
            }
            bool anyApplied = false;
            for (size_t i = 1; i + 2 < len; i += 3) {
                uint8_t paramId = data[i];
                int16_t value = (int16_t)(((uint16_t)data[i + 1] << 8) | data[i + 2]);
                bool ok = applyParam(paramId, value);
                dbgSerial.printf("Downlink: set param %u = %d -> %s\n",
                              paramId, value, ok ? "OK" : "INVALID");
                anyApplied = anyApplied || ok;
            }
            if (anyApplied) {
                saveConfig(gCfg);
            }
            break;
        }
        default:
            dbgSerial.printf("Downlink: unknown command 0x%02X\n", data[0]);
            break;
    }
}

// Returns false if the uplink was not sent because the regional duty-cycle
// limit does not allow it yet (retry at the next cycle, path window kept).
static bool sendLoRa()
{
    uint8_t downlinkData[256] = {};
    size_t  lenDown = sizeof(downlinkData) - 1;

    // payloadFormat selects the uplink encoding + FPort; downlink handling
    // (processDownlink()) is unaffected either way.
    const uint8_t* txBuf;
    size_t         txLen;
    uint8_t        txPort;
    if (gCfg.payloadFormat == 1) {
        txBuf = binBuf; txLen = binLen; txPort = 3;
    } else {
        txBuf = (const uint8_t*)lpp.getBuffer(); txLen = lpp.getSize(); txPort = 1;
    }

    LoRaWANEvent_t evUp = {}, evDown = {};
    loraRadioTaken();   // wireless-sensor reception pauses for the uplink + RX windows
    // RadioLib compares absolute millis() values: after the 49.7-day wrap its
    // scheduled-uplink time would lie ~49 days "in the future" (blocking
    // sleep) and the duty-cycle check would refuse every uplink. Schedule
    // "now" (it is only ever moved forward), and skip the duty-cycle check
    // once if its last-uplink time is from before the wrap.
    loRaNode->scheduleTransmission(0);
    const bool clockWrapped = loRaNode->timeUntilUplink() > 0x80000000UL;
    if (clockWrapped) loRaNode->setDutyCycle(false);
    int16_t state = loRaNode->sendReceive(txBuf, txLen, txPort, downlinkData, &lenDown, false, &evUp, &evDown);
    if (clockWrapped) loRaNode->setDutyCycle(true);
    // the same 1 % band as the virtual sensors (vsensor.h): they only use what is left
    if (state != RADIOLIB_ERR_UPLINK_UNAVAILABLE) vsNoteLoraAirtime((uint32_t)loRaNode->getLastToA());

    if (state == RADIOLIB_ERR_UPLINK_UNAVAILABLE) {
        unsigned long waitS = (unsigned long)(loRaNode->timeUntilUplink() / 1000);
        dbgSerial.printf("Uplink skipped: duty-cycle limit (next possible in %lu s), retry next cycle.\n", waitS);
        display.drawString(0, OLED_ROW[4], "Uplink deferred");
        display.drawString(0, OLED_ROW[5], "duty cycle");
        return false;
    }
    // Nonces to NVS if anything in them changed (written only then).
    if (!loraSaveNonces())
        dbgSerial.println("LoRaWAN: failed to store the nonces.");

    // status-page diagnostics (read by the web task)
    if (state >= RADIOLIB_ERR_NONE) outReport(OUT_LORAWAN, true);
    else {
        ConnErr e;
        e.kind = connErrFromLora(state);
        e.codeKind = CC_RADIOLIB;
        e.code = state;
        outReport(OUT_LORAWAN, false, state, connErrShort(e.kind), &e);
        char text[400];
        connErrSentence(e, LANG_EN, "LoRaWAN uplink", nullptr, text, sizeof(text));
        dbgSerial.printf("%s\n", text);
    }
    if (state >= RADIOLIB_ERR_NONE) {
        gLoraDiag.haveUplink = true;
        gLoraDiag.dataRate   = evUp.datarate;
        gLoraDiag.freqMHz    = evUp.freq;
        gLoraDiag.txPowerDbm = evUp.power;
        gLoraDiag.fCntUp     = loRaNode->getFCntUp();
        gLoraDiag.devAddr    = loRaNode->getDevAddr();
    }
    if (state > 0) {
        // DeviceTimeAns, if this downlink has one (the request may have
        // waited several uplinks for a downlink). RadioLib: Unix seconds
        // (GPS epoch + 315964800 - 18 leap seconds) + ms, already advanced
        // from the end of the uplink to now; it clears the buffer per uplink.
        uint32_t unixSec = 0;
        uint16_t ms = 0;
        if (loRaNode->getMacDeviceTimeAns(&unixSec, &ms, true) == RADIOLIB_ERR_NONE) loraTimeAnswer(unixSec, ms);
    }
    if (state > 0) {
        gLoraDiag.haveDownlink   = true;
        gLoraDiag.lastDownlinkMs = millis();
        gLoraDiag.lastDlRssi     = radio.getRSSI();
        gLoraDiag.lastDlSnr      = radio.getSNR();
    }

    char buf[64];
    if (state == RADIOLIB_ERR_NONE) {
        dbgSerial.println("Uplink sent, no downlink.");
        sendFailCount = 0;
        display.drawString(0, OLED_ROW[4], "Uplink sent");
        display.drawString(0, OLED_ROW[5], "no downlink");
        if (++uplinksWithoutDownlink >= (NO_DOWNLINK_REJOIN << noDownlinkShift)) {
            dbgSerial.printf("No downlink for %lu uplinks - session assumed broken, rejoining.\n",
                             (unsigned long)uplinksWithoutDownlink);
            uplinksWithoutDownlink = 0;
            if (noDownlinkShift < NO_DOWNLINK_MAX_SHIFT) noDownlinkShift++;
            loraReconnect();
        }
        gLoraDiag.uplinksWithoutDownlink = uplinksWithoutDownlink;
        gLoraDiag.rejoinThreshold = NO_DOWNLINK_REJOIN << noDownlinkShift;
    } else if (state > 0) {
        dbgSerial.printf("Uplink + Downlink (%d bytes), SNR: %.1f dB, RSSI: %.1f dBm\n",
                      lenDown, radio.getSNR(), radio.getRSSI());
        sendFailCount = 0;
        uplinksWithoutDownlink = 0;
        noDownlinkShift = 0;
        gLoraDiag.uplinksWithoutDownlink = 0;
        gLoraDiag.rejoinThreshold = NO_DOWNLINK_REJOIN;
        processDownlink(evDown.fPort, downlinkData, lenDown);
        display.drawString(0, OLED_ROW[4], "Uplink + Downlink");
        snprintf(buf, sizeof(buf), "SNR %.1f  RSSI %.1f", radio.getSNR(), radio.getRSSI());
        display.drawString(0, OLED_ROW[5], buf);
    } else {
        dbgSerial.printf("Send failed (code %d), attempt %d/10\n", state, ++sendFailCount);
        display.drawString(0, OLED_ROW[4], "Send error");
        snprintf(buf, sizeof(buf), "Code %d  Attempt %d/10", state, sendFailCount);
        display.drawString(0, OLED_ROW[5], buf);
        if (sendFailCount >= 10) {
            loraReconnect();
            sendFailCount = 0;
        }
    }
    return true;
}

// ============================================================================
// DRAW DISPLAY CONTENT (only call when display is active)
// ============================================================================
static void drawDisplay()
{
    if (saverRunning) return;   // the screensaver owns the buffer
    char buf[64];
    display.clear();
    if (apSetupActive()) { oledDrawScreen(display, OS_QR); return; }   // setting up: only the way in (QR code, name, password), never cycling
    if (!gCfg.setupDone && apSetupWasJoined() && wifiIsConnected()) { oledDrawWizardLink(display); return; }   // joined in the wizard: the way on
    if (displayScreen != OS_CLASSIC) {
        oledDrawScreen(display, displayScreen);
        if (gCfg.dispBattery && displayScreen != OS_QR) {   // top right, over the end of the title line (the QR screen has none: the SSID)
            if (batteryVolt < BATTERY_PRESENT_V) snprintf(buf, sizeof(buf), "USB");
            else                                 snprintf(buf, sizeof(buf), "%.2fV", batteryVolt);
            display.setFont(ArialMT_Plain_10);
            const int w = display.getStringWidth(buf);
            display.setColor(BLACK);
            display.fillRect(128 - w - 4, 0, w + 4, 12);
            display.setColor(WHITE);
            display.setTextAlignment(TEXT_ALIGN_RIGHT);
            display.drawString(128, 0, buf);
            display.setTextAlignment(TEXT_ALIGN_LEFT);
        }
        return;
    }

    const StationSnap stn = stSnap();
    if (srcActive(SV_WIND)) {
        snprintf(buf, sizeof(buf), "D%03d S%.1f G%.1f %s",
                 stn.base.windDirDeg,
                 windSpeedForOutput(stn.base.windSpeedMs, gCfg),
                 windSpeedForOutput(stn.base.windGustMs,  gCfg),
                 windSpeedUnitLabel(gCfg));
        display.drawString(0,  0, buf);
    }

    if (srcActive(SV_RAIN))
        snprintf(buf, sizeof(buf), "#%d  Rain: %.1f%s", loopCount,
                 rainForOutput(stn.rainTotalMm, gCfg), rainUnitLabel(gCfg));
    else
        snprintf(buf, sizeof(buf), "#%d", loopCount);
    display.drawString(0, OLED_ROW[1], buf);

    if (stn.tempValid) {   // humidity only when its source has a fresh value (temperature-only sensors)
        int n = snprintf(buf, sizeof(buf), "%.1f%s", temperatureForOutput(stn.tempC, gCfg), temperatureUnitLabel(gCfg));
        if (stn.humValid) n += snprintf(buf + n, sizeof(buf) - n, "  %.1f%%rH", stn.humidity);
        if (stn.pressValid) snprintf(buf + n, sizeof(buf) - n, "  %.0f%s", pressureForOutput(stn.pressAbsHpa, gCfg), pressureUnitLabel(gCfg));
        else                 snprintf(buf + n, sizeof(buf) - n, " (radio)");
    } else if (stn.pressValid) {   // a barometer alone (BMP280 / BMP390)
        snprintf(buf, sizeof(buf), "%.0f%s", pressureForOutput(stn.pressAbsHpa, gCfg), pressureUnitLabel(gCfg));
    } else {
        snprintf(buf, sizeof(buf), "no air sensor");
    }
    display.drawString(0, OLED_ROW[2], buf);

    if (gIo.veValid && !isnan(gIo.ve.battV)) {
        // Victron: battery + PV power, plus which outputs are on
        int n = snprintf(buf, sizeof(buf), "Bat %.2fV", gIo.ve.battV);
        if (!isnan(gIo.ve.pvW)) n += snprintf(buf + n, sizeof(buf) - n, " PV %.0fW", gIo.ve.pvW);
        snprintf(buf + n, sizeof(buf) - n, "%s%s", gIo.heaterOn ? " H" : "", gIo.fanOn ? " F" : "");
    } else {
        // LiPo measurement off: nothing to show (no more "Batt: 0.000V"); below 2.5 V: no battery, USB powered
        int n = 0;
        if (gCfg.lipoEn || gCfg.dispBattery) n = batteryVolt < BATTERY_PRESENT_V ? snprintf(buf, sizeof(buf), "USB")
                                                             : snprintf(buf, sizeof(buf), "Batt: %.2fV", batteryVolt);
        else buf[0] = '\0';
        snprintf(buf + n, sizeof(buf) - n, "%s%s", gIo.heaterOn ? " H" : "", gIo.fanOn ? " F" : "");
    }
    display.drawString(0, OLED_ROW[3], buf);

    // Without LoRaWAN the two bottom lines (uplink result) are free: show
    // where to reach the node and what the wireless receiver does.
    if (!gCfg.loraEn) {
        // until the setup wizard is finished: where to open the node, or that no Wi-Fi is set (first_setup.h)
        const SetupLine sl = setupLine(gCfg.setupDone, gCfg.wifiEn, wifiIsConnected(), apIsActive(), wifiHasStoredNetwork());
        if (sl == SETUP_LINE_OPEN_ADDRESS) {
            display.drawString(0, OLED_ROW[4], "Open in browser:");
            snprintf(buf, sizeof(buf), "http://%s", WiFi.localIP().toString().c_str());
            display.drawString(0, OLED_ROW[5], buf);
            return;
        }
        if (sl == SETUP_LINE_NO_WIFI) {
            display.drawString(0, OLED_ROW[4], "No Wi-Fi set");
            display.drawString(0, OLED_ROW[5], "Hold PRG 3 s");
            return;
        }
        if (!gCfg.wifiEn)               snprintf(buf, sizeof(buf), "WiFi off: hold PRG 3s");
        else if (wifiIsConnected())     snprintf(buf, sizeof(buf), "http://%s", WiFi.localIP().toString().c_str());
        else if (apIsActive())          snprintf(buf, sizeof(buf), "AP http://%s", AP_IP_TEXT);
        else                            snprintf(buf, sizeof(buf), "WiFi: connecting...");
        display.drawString(0, OLED_ROW[4], buf);
        if (gCfg.rfEn) {
            int n = 0;
            n = rfUsedCount();
            if (gCfg.rfProto == RF_PROTO_DAVIS) snprintf(buf, sizeof(buf), "Davis: %s id%u", davisDiagStateName(gDavisDiag.state), gDavisDiag.txId);
            else if (gCfg.rfProto == RF_PROTO_AUTO) snprintf(buf, sizeof(buf), "RF: searching sensor...");
            else                               snprintf(buf, sizeof(buf), "RF: %d sensor(s)", n);
            display.drawString(0, OLED_ROW[5], buf);
        }
    }
}

// ============================================================================
// LOOP TASK STACK SIZE
// ============================================================================
// The Arduino-ESP32 default 8 KB loopTask stack is too small for the main
// loop's call depth (sensor reads, uploads, display; large locals such as a
// QR code). Override the core's weak getArduinoLoopTaskStackSize() to grow it.
size_t getArduinoLoopTaskStackSize(void)
{
    return 24576; // 24 KB
}

// ============================================================================
// SETUP
// ============================================================================
static const char* resetReasonText(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "power-on";
        case ESP_RST_EXT:       return "external reset";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "crash (panic)";
        case ESP_RST_INT_WDT:   return "watchdog (interrupt)";
        case ESP_RST_TASK_WDT:  return "watchdog (task)";
        case ESP_RST_WDT:       return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep-sleep wake";
        case ESP_RST_BROWNOUT:  return "brownout (supply voltage dip)";
        case ESP_RST_SDIO:      return "SDIO reset";
        case ESP_RST_USB:       return "USB reset (e.g. after flashing)";
        case ESP_RST_JTAG:      return "JTAG reset";
        case ESP_RST_PWR_GLITCH: return "power glitch";
        case ESP_RST_CPU_LOCKUP: return "CPU lockup";
        default:                return "unknown";
    }
}

// Makes the firmware in the other OTA slot the one to boot: only if it is a
// valid image of the 2.x line (its app descriptor carries the Arduino core's
// project name, ours our own - so two copies of this firmware never alternate).
// Update rollback (rollback_guard.h). Arduino-ESP32 would confirm a freshly installed image before setup(); returning true
// here leaves it "pending verify" until loop() confirms it (60 s up + the first measurement cycle). A firmware that crashes
// before that is replaced by the previous one by the bootloader at the next reset. (C linkage: the core's hook is a C function.)
extern "C" bool verifyRollbackLater() { return true; }

char gRollbackFrom[33] = "";                // version of the image the bootloader rolled back from ("" = no rollback seen), status page
static bool gRollbackPending = false;       // the running image is still "pending verify"
static bool gFirstCycleDone  = false;       // the first measurement cycle has completed (loop())

// A planned restart (settings saved, restart command, the next update) proves that this firmware runs: confirm it first, else
// saving the settings within the first minute after an update would bring back the previous firmware (system_restart.h).
void rollbackConfirmBeforeRestart()
{
    if (!gRollbackPending || !rollbackPlannedRestartConfirms((uint32_t)millis())) return;
    gRollbackPending = false;
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) dbgSerial.println("Update: planned restart - the update is confirmed first.");
}

// At boot: is the running image waiting for its confirmation, and did the bootloader just drop another image (ABORTED / INVALID)?
static void rollbackBoot()
{
    esp_ota_img_states_t st;
    gRollbackPending = esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
    const esp_partition_t* bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    if (bad && bad != esp_ota_get_running_partition() && esp_ota_get_partition_description(bad, &desc) == ESP_OK) {
        strlcpy(gRollbackFrom, desc.version, sizeof(gRollbackFrom));
        // The bootloader drops an image restarted before its confirmation for any reason: this start's reset cause is what ended it
        // (a USB reset from a serial monitor counts too - TODO 98: such a rollback of 4.2.2 looked like a crash).
        dbgSerial.printf("Rollback: the update to %s was restarted before it was confirmed (cause: %s) - the previous firmware (%s) is "
                         "active again.\n", gRollbackFrom, gResetReason, esp_app_get_description()->version);
    }
    if (gRollbackPending) dbgSerial.println("Update: this firmware is new and not confirmed yet (confirmed after 60 s and the first measurement cycle).");
}

static bool selectPreviousFirmware()
{
    const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
    esp_app_desc_t desc;
    if (!other || other == esp_ota_get_running_partition() || esp_ota_get_partition_description(other, &desc) != ESP_OK) return false;
    if (!strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name))) return false;
    return esp_ota_set_boot_partition(other) == ESP_OK;   // verifies the image
}

void setup()
{
    // First: the settings into the PSRAM (the core found it before setup(); else internal RAM).
    // Nothing has written them yet - a write before this line would fault on the flash defaults.
    gCfgPtr = new (bigAlloc(sizeof(Config))) Config();
    (void)*(volatile uint8_t*)rtcLayoutKeep;   // referenced, so the linker keeps the place holder
    batteryGuardBoot();   // woken by the deep-discharge protection and still low: back to sleep at once
    gResetReason = resetReasonText(esp_reset_reason());
    // Heltec V3 / V4 by flash size (heltec_board.h); applied after loadConfig()
    boardDetectHardware();
    // Watchdog: 120 s timeout – catches hanging joins and blocked sends
    // (ESP-IDF 5: the core already started it with 5 s - reconfigure; the
    // idle tasks stay watched as configured in the core's sdkconfig)
    {
        esp_task_wdt_config_t wdt = {};
        wdt.timeout_ms = 120000;
        wdt.trigger_panic = true;
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
        wdt.idle_core_mask |= 1u << 0;
#endif
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
        wdt.idle_core_mask |= 1u << 1;
#endif
        if (esp_task_wdt_reconfigure(&wdt) == ESP_ERR_INVALID_STATE) esp_task_wdt_init(&wdt);
    }

    // Vext (GPIO36, active LOW) first, so the OLED has power at its reset pulse.
    boardVext(true);

    // The log goes over the V4's native USB, not UART0 (GPIO43/44 are 1-Wire /
    // wind speed on the V4 Full / V4 Light).
    serialLogUseUsb();
    boardBusesBegin();

    // Heltec V4 with this line's partition table only (heltec_board.h): on a V3,
    // a V4-R8 or a node with the 2.x table (the .bin uploaded over the air in
    // 2.x) a clear message - no radio, no Wi-Fi, no settings written - and back
    // to the 2.x firmware in the other slot.
    boardLog();
    rollbackBoot();   // after the log is up
    const bool tableOk = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "history") != nullptr;
    if (!boardSupported() || !tableOk) {
        const bool back = selectPreviousFirmware();
        display.clear();
        display.setFont(ArialMT_Plain_10);
        display.drawString(0, 0, boardSupported() ? "USB installation needed" : "Heltec V4 needed");
        display.drawString(0, 12, boardSupported() ? "use the -factory.bin" : boardIsR8() ? "V4-R8: not supported" : "V3: use firmware 3.x");
        display.drawString(0, 24, "github.com/franzenhof/");
        display.drawString(0, 36, "universal-weather-node");
        if (back) display.drawString(0, 48, "-> previous firmware");
        display.display();
        for (;;) {
            dbgSerial.println(boardSupported() ? "This node has the partition table of the old line (2.x / 3.x): install this firmware over USB with the -factory.bin."
                                               : "This firmware needs a Heltec WiFi LoRa 32 V4 (ESP32-S3R2). A V3 runs firmware 3.x.");
            if (back) dbgSerial.println("Restarting with the previous firmware.");
            delay(10000);
            if (back) ESP.restart();
        }
    }

    // PSRAM: the log line, the log ring moves there (64 KB), the large buffers follow
    psramLogStatus(gBoard.psramCap);
    vpSetAllocator(bigAlloc);   // the value pool (value_pool.h): PSRAM when there is one
    if (!serialLogUsePsram()) dbgSerial.println("Log: no PSRAM for the 64-KB log - 4 KB in internal RAM");
    {
        void* w = bigAlloc(sizeof(WindRing));
        if (!w) abort();   // ~5 KB right after the start: cannot fail on a working board
        windRing = new (w) WindRing();
    }
    historyAllocate();

    // Button interrupt – must be registered early so no press is missed
    pinMode(PIN_BUTTON, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_BUTTON), buttonISR, CHANGE);

    display.init();
    display.setContrast((uint8_t)gCfg.dispContrast);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    display.setFont(ArialMT_Plain_10);
    display.clear();
    display.displayOff();

    // Detects a device whose flash still has the old/stock partition table,
    // missing the dedicated "cfgdata" NVS partition — see partition_check.h
    // for why this can happen after OTA, and why it can only be detected,
    // not fixed, from here. Normal operation would not work correctly on such
    // a device (no config can be saved, so whatever is entered is silently
    // lost on every restart) — show the problem on the display instead and halt,
    // rather than let the device look like it's working normally.
    if (cfgdataPartitionMissing()) {
        display.displayOn();
        display.clear();
        display.drawString(0,  0, "cfgdata missing!");
        display.drawString(0, OLED_ROW[1], "USB reflash needed");
        display.drawString(0, OLED_ROW[2], "(OTA can't fix this)");
        display.drawString(0, OLED_ROW[3], "See README.md");
        display.display();
        while (true) {
            delay(1000);
        }
    }

    // Foreign data in cfgdata (another firmware flashed before, factory image
    // without erasing the chip): erase that partition, start like a new node.
    cfgdataPrepare();
    // Reset history (reset_history.h): this start's cause, the uptime before
    // it, and for a crash the core dump's summary - one NVS write
    resetHistoryBoot();

    // Load config and set CPU frequency
    loadConfigInto(gCfg);   // straight into gCfg (still the defaults here): no 7-KB temporary on the stack
    syslogReconfigure(true);   // remote syslog (Settings -> System -> Diagnostics): queues from here on, sends once the Wi-Fi is up
    configViewsMarkerLoad();   // the station names' marker as stored (config_migrate_views.h): before any save of this start
    lsLoad();               // the logical sensor table (lsensors.h): board block + ★ sensors, board entries ensured
    vmLoad();               // what the values mean / which go to the free outputs (value_meta.h)
    vwmLoad();              // which views go to the free outputs (view_meta.h)
    orefsLoad();            // the references of the fixed outputs' fields (out_fields.h)
    counterStoreLoad();     // the counters' totals and periods: ★ rain / heater counts, strikes, meters (counter_store.h)
    seriesLoad();           // the custom series of 4.0.x (series.h): only until configMigrateHistory() has converted them
    histCfgLoad();          // the recorded values and the dashboard (hist_sample.h; PSRAM known by now)
    vwCfgLoad();            // the sliding windows of the views (view_state.h)
    vsSettingsLoad();       // the virtual sensors (vs_store.h, PSRAM)
    compSettingsLoad();     // the computed sensors (computed.h, PSRAM)
    setCpuFrequencyMhz(gCfg.cpuFreqMhz);

    // The RF front end - before anything uses the radio.
    femInit();

    // PCB revision ID on GPIO15 (ADC2: before WiFi): V4 Full or
    // V4 Light. Without it the node runs as a wireless station: the PCB
    // inputs would collide with the FEM pins, they stay off in RAM (the
    // stored settings are not changed here). The V4 Light has no I/O block:
    // board_io ignores those settings (ioFull()).
    gCfg.pcbVersion = detectPcb();
    if (!boardPcbAllowed()) { gCfg.windEn = 0; gCfg.rainEn = 0; }
    // V4 Full / Light: the gate pull-up holds the vane supply off until the firmware switches it on -
    // early, so the calibration wizard (web interface) can read the vane right after the start.
    windVaneSupply(true);

    // Orientation (Settings -> Display) from here on, also for the boot screen: display.init() above reset it to the
    // default. The "cfgdata missing" screen comes before the settings can be read and stays unflipped.
    displayFlip = gCfg.dispFlip;
    if (displayFlip) display.flipScreenVertically();

    // Boot-Anzeige: kurzer Hinweis, dann direkt weiter
    display.displayOn();
    display.clear();
    display.drawString(0,  0, "WeatherNode");
    display.drawString(0, 16, "Hold PRG 3s: Setup");
    display.display();
    delay(1500);

    // Ensure the TCP/IP stack and default event loop are initialized before
    // the Wi-Fi starts.  These calls are safe to make even if the Arduino
    // framework already called them – they return ESP_ERR_INVALID_STATE in
    // that case, which we intentionally ignore.
    esp_netif_init();
    esp_event_loop_create_default();

    // Configure ADC early: the wind-direction ADC is then usable for the
    // calibration page even on a brand-new, never-configured device.
    sensorsEarlyInit();


    // Revision-dependent pins
    PinSet pins = getPins();
    if (boardPcbAllowed())
        dbgSerial.printf("Heltec V4 on PCB %s: Wind=GPIO%d, Rain=GPIO%d, 1-Wire=GPIO%d, wind direction=GPIO%d%s\n",
                      boardPcbName(), pins.windSpeed, pins.rain, pins.oneWire, windDirPin(),
                      boardPcbFull() ? "" : " - no I/O block (heater, fan, AUX, UV, VE.Direct)");
    else
        dbgSerial.println("Heltec V4 without PCB (no revision ID on GPIO15): wireless station - PCB inputs (wind, rain, I/O block) disabled; 1-Wire on GPIO43 (DS18B20, own 4.7k pull-up).");

    // air sensors, 1-Wire, PCNT counters, bus1Temps[] init
    sensorsInit(pins);
    configMigrateStationRefs();   // 4.0.x value sources -> station value references (once; needs the air chips found)
    configMigrateExtraRefs();     // 4.0.x extra values -> the references of the fixed outputs' fields (once; same)
    gnssSetup();   // not on the V4 Full, GNSS on: module supply, UART1, PPS (after the air sensor probe: 41/42)
    ioInit();   // V4 Full I/O block (outputs off, enabled inputs started)

    {
        unsigned long t = millis();
        lastWindSampleMs = lastSlowSampleMs = lastSendMs = t;
        for (int i = 0; i < PATH_COUNT; i++) resetPath(i, t);
        rainRateRing.push(rainWindowTotalMm(), t);
    }

    // Parallel WiFi + MQTT transport (fully optional, see wifiMqttPoll() in
    // loop() for the non-blocking connect state machine).
    wifiMqttSetup();
    // First start (nothing ever saved from the web interface): the setup access point opens by itself and stays until
    // something is saved (first_setup.h); pollWifi() brings it up.
    {
        const bool stored = wifiHasStoredNetwork();
        dbgSerial.printf("Setup: wizard %s, Wi-Fi network stored: %s\n", gCfg.setupDone ? "finished" : "not finished", stored ? "yes" : "no");
        if (setupAccessAutoOpen(gCfg.provisioned, gCfg.wifiEn, stored)) openSetupAccess(APS_FIRST_START);
    }
    loxoneSetup();   // before the web task: it takes the Loxone lock
    webApiSetup();
    wxUploadSetup();
    recordsSetup();
    alarmsSetup();
    configMigrateComputed();   // 4.0.x computed sensors -> computed values (once; after the alarms and series are loaded)
    customUploadSetup();
    vwCfgDefaults();           // the default windows when none is stored (the sensor table is loaded)
    configMigrateHistory();    // 4.0.x series -> recorded values + charts, the defaults (once; the alarms, custom uploads and the sensor table are there)
    configMigrateNetValues();  // 4.0.x network sensors' key fields -> values (once; everything that points at the old keys is loaded)
    configMigrateViews();      // the old station row names (rain_day, wind_10m ...) in stored texts -> the views, in memory (written with the first save)
    configMigrateNames();      // older name spellings (rf3_temp, garten_temp, ds1 ...) in formulas, sources and texts -> garten.temp (names.h)
    histSync();                // the recorded values to the history engine

    // Setup done - normal operation. Take a first sub-sample right away so
    // the 20 s boot display shows real readings instead of zeros (the first
    // cycle completes after FIRST_CYCLE_MS).
    takeWindSample();
    takeSlowSample();
    // after a start 10 min on (the address on the status screen: e.g. just after the wizard's restart)
    activateDisplay(gCfg.setupDone && !apSetupActive() ? 600000UL : 0xFFFFFFFFUL);

    // pulse inputs count from PULSE_SETTLE_MS after here (sensors.h)
    pulseSettleStart();

    // every boot migration has run and stored its new keys: from here the converted 4.0.x keys go (config_oldkeys.h; nothing is
    // removed before, so a power failure in between never loses a conversion; no flash back to 4.0.x)
    cmOldKeysArm();

    // Enable WDT for the loop task from here
    esp_task_wdt_add(nullptr);
}

// ============================================================================
// LOOP
// ============================================================================
void loop()
{
    esp_task_wdt_reset();
    resetHistoryLoop();   // heartbeat in RTC RAM: uptime / time before a reset
    crashTestPoll();      // deliberate crash (admin, Settings -> System -> Diagnostics)
    restartPoll();        // planned restart asked by any task (system_restart.h)
    storageResetPoll();   // reset settings / erase everything (Settings -> System, downlink 0xFF, MQTT), ends in a restart
    handleButton();
    if (gDisplayWakeRequest.exchange(false)) {   // Settings → Display: "Switch the display on" (web_api.h)
        if (!displayActive) activateDisplay(20000);
        else if (displayOnForMs != 0xFFFFFFFFUL) displayOnSinceMs = millis();   // already on: a while longer
    }
    updateDisplayState();
    saverPoll();
    strikeWatchTick();   // a new lightning strike: MQTT, WeeWX and the alarms at once, not with the next cycle (strike_watch.h)
    statusLedPoll();
    wifiMqttPoll();   // non-blocking; no-op unless wifiEn is set
    ioPoll();         // V4 Full: VE.Direct, pulse counters, outputs
    gnssPoll();       // GNSS module: NMEA from UART1 (no-op unless on)
    timeSyncPoll();   // starts SNTP once WiFi is first up
    loxonePoll();     // Loxone host name: asynchronous DNS, no waiting
    alarmsPoll();     // alarm rules, every 30 s (alarms.h)
    counterStorePoll();   // the counter store to NVS when changed (counter_store.h)
    // Web server (handleClient()) now runs on its own FreeRTOS task on core
    // 0 (spawned by webApiSetup() in setup()) instead of being polled here —
    // see web_api.cpp's webApiTask for why (mainly: so an HTTP request isn't
    // stuck waiting behind sendLoRa()'s blocking airtime).

    const unsigned long now = millis();
    // Intervals: wind sample (1 or 3 s), the measurement cycle (Settings ->
    // Measurement, measureSec) and the send intervals of LoRaWAN, MQTT (0 =
    // like LoRaWAN) and Loxone. The base cycle - values computed, display,
    // history, records, sends due - is the measurement cycle, made shorter
    // where a send interval needs it: the greatest common divisor of the
    // measurement cycle and the active send intervals (60 s + LoRaWAN 300 s
    // -> 60 s; 60 s + 90 s -> 30 s), or their shortest one if that divisor
    // would be below 10 s. Each output keeps its own window (pathDue), so a
    // send interval is independent of the cycle. LoRa-only low-power mode:
    // the LoRaWAN interval as before (the node sleeps in between).
    const unsigned long windSampleMs = (unsigned long)windSampleSecNormalized(gCfg.sampleSec) * 1000UL;
    const unsigned long loraMs       = (unsigned long)gCfg.uplinkIntervalSec * 1000UL;
    const bool          mqttOn       = gCfg.wifiEn && gCfg.mqttEn;
    unsigned long       mqttMs       = gCfg.mqttIntervalSec > 0 ? (unsigned long)gCfg.mqttIntervalSec * 1000UL : loraMs;
    mqttMs = max(mqttMs, windSampleMs);
    // Loxone UDP: 0 = every base cycle (does not shorten it), else its own interval
    const bool          loxOn        = gCfg.wifiEn && gCfg.loxEn;
    const unsigned long loxMs        = gCfg.loxSec > 0 ? max((unsigned long)gCfg.loxSec * 1000UL, windSampleMs) : 0;
    const bool          loraOn       = gCfg.loraEn && !davisLoraPaused();
    // UWN-Link send (uwn_link.h): its own interval, independent of LoRaWAN; both may be on
    const bool          linkOn       = ulTxActive();
    const unsigned long linkMs       = max((unsigned long)gCfg.linkTxSec * 1000UL, windSampleMs);
    unsigned long baseMs = lowPowerActive() ? loraMs : (unsigned long)gCfg.measureSec * 1000UL;
    {
        unsigned long g = baseMs, shortest = baseMs;
        auto add = [&](unsigned long x) { g = gcdMs(g, x); shortest = min(shortest, x); };
        if (loraOn)         add(loraMs);
        if (mqttOn)         add(mqttMs);
        if (loxOn && loxMs) add(loxMs);
        if (linkOn)         add(linkMs);
        baseMs = (g >= MIN_GCD_CYCLE_MS || g == shortest) ? g : shortest;
    }
    baseMs = max(baseMs, windSampleMs);
    const unsigned long slowMs = min(SLOW_SAMPLE_MS, baseMs);
    gBaseCycleMs = baseMs;
    // LoRaWAN airtime (lw_interval.h): the configured interval is a wish, it
    // is stretched to what the chosen network allows at the airtime of the
    // last uplink - TTN fair use 30 s a day (SF12, ~1.5 s per uplink: ~72 min),
    // own network the region's duty cycle (EU868 1 %: ~150 s; US915 none). The
    // jitter allowance of pathDue() is added, so a stretched interval is never undercut.
    unsigned long loraEffMs = loraMs;
    if (loRaNode) loraEffMs = lwEffectiveIntervalMs(loraMs, (uint32_t)loRaNode->getLastToA(), gCfg.lwNet, lwRegionDutyMsPerHour(gCfg.region), PATH_JITTER_MS);
    gLoraDiag.intervalMs = loraEffMs;
    // the LoRaWAN uplink is due at the end of this base cycle (radio plan, rf_plan_run.cpp: the others keep the radio free)
    gLoraUplinkNextCycle = gCfg.loraEn && pathDue(PATH_LORA, lastSendMs + baseMs, loraEffMs, baseMs);

    // ── Samples ────────────────────────────────────────────────────────────
    if (!sendPending && now - lastWindSampleMs >= windSampleMs) {
        lastWindSampleMs = now;
        takeWindSample();
    }
    if (!sendPending && now - lastSlowSampleMs >= slowMs) {
        lastSlowSampleMs = now;
        takeSlowSample();
    }

    // ── Confirm a freshly installed update (rollback_guard.h) ───────────────
    if (gRollbackPending && rollbackMayMarkValid((uint32_t)millis(), gFirstCycleDone)) {
        gRollbackPending = false;
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) dbgSerial.println("Update: this firmware runs - the update is confirmed, no rollback any more.");
        else dbgSerial.println("Update: confirming the new firmware FAILED - a restart may start the previous one.");
    }

    // ── End of a base cycle ────────────────────────────────────────────────
    // The first one FIRST_CYCLE_MS after the start (not a whole cycle): the
    // values, the display and the chart's first point are there at once.
    // The send paths keep their own windows - no early uplink.
    static bool firstCycle = true;
    const bool cycleDue = now - lastSendMs >= baseMs || (firstCycle && now - lastSendMs >= min(FIRST_CYCLE_MS, baseMs));
    // one sensor probed (rf_probe_run.h): the cycle waits for a probe window about to open, at most
    // RF_PROBE_CYCLE_WAIT_MS - its sensors, outputs and LoRaWAN uplink would keep the loop past the window's start
    static unsigned long cycleHeldSince = 0;
    bool cycleHeld = false;
    if (!sendPending && cycleDue && rfProbeHoldsCycle((uint32_t)now, RP_LORA_HOLD_MS)) {
        if (!cycleHeldSince) cycleHeldSince = now ? now : 1;
        cycleHeld = now - cycleHeldSince < RF_PROBE_CYCLE_WAIT_MS;
    }
    if (!sendPending && cycleDue && !cycleHeld) {
        cycleHeldSince = 0;
        firstCycle = false;
        sendElapsedMs = now - lastSendMs;
        lastSendMs    = now;

        computeFinalValues(sendElapsedMs, now);
        startOneWireConversion();   // non-blocking; finished off below once ready
        sendPending = true;
        gLoraUplinkPending = gLoraUplinkNextCycle;   // computed above for exactly this cycle end (radio plan: the uplink follows the conversion)
    }

    // ── Finish the pending cycle once the DS18B20 conversion is ready ──────
    // pollOneWireConversion() returns false immediately if the ~750 ms
    // conversion isn't done yet, so loop() (button, WiFi/MQTT poll, watchdog)
    // keeps running normally in the meantime.
    if (sendPending && pollOneWireConversion()) {
        sendPending = false;
        gLoraUplinkPending = false;
        gFirstCycleDone = true;
        const unsigned long cycleEnd = lastSendMs;
        oledSaverNoteCycle();
        if (displayActive) drawDisplay();

        // UWN-Link first (short; a LoRaWAN uplink due at the same cycle end would delay it by its airtime and receive windows and shift the packet
        // against the receiver's prediction; the uplink keeps its own timing): the binary payload of FPort 3 (as a LoRaWAN uplink would carry it), its own window and fixed send raster; a packet
        // that finds the radio busy (a LoRaWAN uplink, a sensor packet) keeps the window and goes at the next cycle, the next slot stays on the raster
        const unsigned long linkTolMs = min(baseMs / 2, PATH_JITTER_MS);
        uint32_t linkSkipped = 0;
        const bool linkSlot = linkOn && ulTxSlot(linkRaster, (uint32_t)cycleEnd, (uint32_t)linkMs, (uint32_t)linkTolMs, linkSkipped, ulTxOffsetMs(ulOwnLinkId(), (uint32_t)linkMs)) == UL_SLOT_SEND;
        ulTxNoteSkippedLate(linkSkipped);   // (its wind / rain window goes on into the next packet)
        if (linkSlot) {
            static char keptDropped[sizeof(lastPayloadDropped)];
            memcpy(keptDropped, lastPayloadDropped, sizeof(keptDropped));   // the "left out" text on the status page belongs to the LoRaWAN uplink
            PathValues kv = pathValues(PATH_LINK, gCfg.loraWindAgg, cycleEnd);
            buildBinaryPacket(UL_MAX_PAYLOAD < BIN_MAX_SIZE ? UL_MAX_PAYLOAD : BIN_MAX_SIZE, &kv);
            memcpy(lastPayloadDropped, keptDropped, sizeof(keptDropped));
            if (ulTxSend(binBuf, binLen)) { ulTxSlotSent(linkRaster, (uint32_t)cycleEnd, (uint32_t)linkTolMs); resetPath(PATH_LINK, cycleEnd); linkHeld = false; }
            else { linkHeld = linkTolMs > LINK_RETRY_MS; linkHeldCycle = cycleEnd; linkHeldTolMs = linkTolMs; linkHeldTriedMs = millis(); }
        }

        // LoRaWAN: its own window, values as configured (interval / 10 min)
        // Davis (exclusive) owns the radio: LoRaWAN paused (davis_rx.h)
        // Firmware update (fw_update.h): no uplink starts meanwhile; the
        // window is kept, so the next uplink covers this cycle too.
        // RadioLib's 1 % check would refuse the uplink (a slower data rate since
        // the last one): wait, the window is kept.
        const bool dutyWait = loRaNode && loraReady() && lwDutyWaiting((uint32_t)loRaNode->timeUntilUplink());
        // EU868 shares the 868.0-868.6 MHz hour with the virtual sensors (vsensor.h): the uplink waits too if the band's
        // last hour plus this uplink would exceed the budget (window kept; logged once per wait, counted once per due uplink)
        static bool budgetWaiting = false;
        const bool budgetWait = loRaNode && loraReady() && gCfg.loraEn && !davisLoraPaused() && !fwUpdateBusy() && !dutyWait && pathDue(PATH_LORA, cycleEnd, loraEffMs, baseMs) &&
                                !vsLoraUplinkAllows(gVsBand, vsNowMs(), (uint32_t)loRaNode->getLastToA(), !strcmp(gCfg.region, "EU868"));
        if (budgetWait) {
            gLoraDiag.budgetDeferrals++;
            if (!budgetWaiting) dbgSerial.println("LoRa uplink deferred: the shared 868 MHz airtime (virtual sensors + LoRaWAN) is used up for now; the window is kept.");
        }
        budgetWaiting = budgetWait;
        if (gCfg.loraEn && !davisLoraPaused() && !fwUpdateBusy() && !dutyWait && !budgetWait && pathDue(PATH_LORA, cycleEnd, loraEffMs, baseMs)) {
            if (loraReady()) {
                PathValues lv = pathValues(PATH_LORA, gCfg.loraWindAgg, cycleEnd);
                // Network time (LoRaWAN 1.0.3 DeviceTimeReq, 1 byte in FOpts)
                // when due (time_sync.h); before the size limit, which counts
                // the FOpts. RadioLib keeps it queued until a downlink comes.
                if (loraTimeRequestDue()) loRaNode->sendMacCommandReq(RADIOLIB_LORAWAN_MAC_DEVICE_TIME);
                // Largest payload the current data rate allows (ADR can switch to
                // SF12 = 51 bytes on EU868); the builders leave out the least
                // important fields until the packet fits.
                size_t limit = loRaNode->getMaxPayloadLen();
                if (gCfg.payloadFormat == 1) buildBinaryPacket(limit, &lv);
                else                          buildLppPacket(limit, &lv);
                // Deferred by the duty-cycle limit: keep the window, so the
                // next uplink covers this cycle's wind/rain as well.
                if (sendLoRa()) resetPath(PATH_LORA, cycleEnd);
            } else {
                dbgSerial.println("LoRa uplink skipped: not joined (measurements/WiFi continue).");
                resetPath(PATH_LORA, cycleEnd);
            }
            // Low-power mode: SX1262 into sleep (warm start, config kept) until
            // the next uplink - RadioLib wakes it again on the next command.
            if (lowPowerActive()) loraSleep();
        }
        if (displayActive && !saverRunning) {   // during a takeover the uplink lines stay out of its frame (the next frame overwrites them)
            if (displayScreen != OS_CLASSIC) drawDisplay();   // the uplink lines belong to the classic screen only
            display.display();
        }

        // MQTT: its own window and interval
        if (mqttOn && pathDue(PATH_MQTT, cycleEnd, mqttMs, baseMs)) {
            PathValues mv = pathValues(PATH_MQTT, gCfg.mqttWindAgg, cycleEnd);
            mqttPublishTelemetry(&mv);   // no-op unless currently connected
            resetPath(PATH_MQTT, cycleEnd);
        }

        // Loxone UDP: its own window (wind "interval", rain since its last send)
        if (loxOn && (loxMs == 0 || pathDue(PATH_LOX, cycleEnd, loxMs, baseMs))) {
            PathValues xv = pathValues(PATH_LOX, WIND_AGG_INTERVAL, cycleEnd);
            loxoneSendTelemetry(&xv);   // skipped (status page) while WiFi is down
            resetPath(PATH_LOX, cycleEnd);
        }

        // A disabled path keeps no window (it would only grow until re-enabled).
        if (!gCfg.loraEn || davisLoraPaused()) resetPath(PATH_LORA, cycleEnd);
        if (!linkOn)    { resetPath(PATH_LINK, cycleEnd); linkRaster = UlTxRaster(); }
        if (!mqttOn)      resetPath(PATH_MQTT, cycleEnd);
        if (!loxOn)       resetPath(PATH_LOX, cycleEnd);

        historyStoreCycle();   // restore after the clock sync / save every 24 h (history.h)
        histCycle();           // every recorded value of this cycle into the history (hist_sample.h)
        astroCycle();          // sun / moon times of the day (astro.h)
        wxUploadPushCycle(srcBoardWind(srcIsRadio(SV_WIND) ? srcRfWind(PATH_BASE, true)
                                                      : windRing->stats(WIND_SPAN_10MIN_MS, gCfg.windMsPerPps)));
        recordsCycle();        // extremes (records.h); after the cycle's rain is in "rain today"
        resetPath(PATH_BASE, cycleEnd);
        loopCount++;

        if (setupAccessRequested.exchange(false)) openSetupAccess(APS_DOWNLINK);
    }

    // UWN-Link TX held back by a busy radio: try again within the slot's tolerance (the window and the raster slot are kept)
    if (linkHeld) {
        const unsigned long nowH = millis();
        if (!ulTxActive() || nowH - linkHeldCycle >= linkHeldTolMs) linkHeld = false;   // given up: the next cycle's slot follows
        else if (!sendPending && nowH - linkHeldTriedMs >= LINK_RETRY_MS) {
            linkHeldTriedMs = nowH;
            static char keptDroppedH[sizeof(lastPayloadDropped)];
            memcpy(keptDroppedH, lastPayloadDropped, sizeof(keptDroppedH));
            PathValues kv = pathValues(PATH_LINK, gCfg.loraWindAgg, linkHeldCycle);
            buildBinaryPacket(UL_MAX_PAYLOAD < BIN_MAX_SIZE ? UL_MAX_PAYLOAD : BIN_MAX_SIZE, &kv);
            memcpy(lastPayloadDropped, keptDroppedH, sizeof(keptDroppedH));
            if (ulTxSend(binBuf, binLen)) {
                ulTxSlotSent(linkRaster, (uint32_t)linkHeldCycle, (uint32_t)linkHeldTolMs);
                resetPath(PATH_LINK, linkHeldCycle);
                linkHeld = false;
            }
        }
    }

    // RadioLib's individual join exchange is synchronous (several seconds),
    // but no retry loop can hold setup/measurement service indefinitely.
    if (!sendPending && !davisLoraPaused() && !fwUpdateBusy()) loraPoll();   // no join (seconds of radio time) during a firmware update
    // Wireless sensors: restart FSK reception after LoRaWAN used the SX1262,
    // decode received packets (non-blocking; no-op unless rfEn).
    rfSensorsLoop();
    // Network sensors (net_sensor.h): values received over MQTT / REST into the sensor table
    netLoop();
    // Virtual sensors (vs_run.h): own values as Fine Offset frames, between
    // the receive phases, never during an uplink (same task).
    vsLoop();
    rpLoop();   // the radio plan's snapshot for the status page

    // Low-power mode: light sleep until the next sub-sample / uplink (VE.Direct
    // needs ~2.5 s awake before an uplink to catch a frame); otherwise a short yield.
    if (lowPowerActive() && !sendPending) {
        if (gCfg.vanePowerSave && !vaneOffForMode) { windVaneSupply(false); vaneOffForMode = true; }
        if (!gCfg.vanePowerSave && vaneOffForMode)  { windVaneSupply(true);  vaneOffForMode = false; }
        unsigned long t = millis();
        unsigned long toSample = windSampleMs - min(windSampleMs, t - lastWindSampleMs);
        unsigned long toSlow   = slowMs - min(slowMs, t - lastSlowSampleMs);
        unsigned long toSend   = baseMs - min(baseMs, t - lastSendMs);
        toSample = min(toSample, toSlow);
        if (gCfg.veDirectEn) toSend = (toSend > 2500) ? toSend - 2500 : 0;
        lowPowerSleep(min(toSample, toSend));
    } else {
        if (vaneOffForMode) { windVaneSupply(true); vaneOffForMode = false; }
        vTaskDelay(50 / portTICK_PERIOD_MS);   // short yield, no busy-wait
    }
}
