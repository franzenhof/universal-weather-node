// Keeps loaded settings inside what the settings form / applyParam() accept
// (sanitizeConfig(), config.h). Without NVS: host-tested
// (test/firmware_configsanitize.cpp).
#include "rf_band.h"
#include "config.h"
#include "config_limits.h"
#include "battery_guard.h"
#include "oled_screens.h"
#include "loxone.h"
#include "gnss_logic.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <memory>

namespace {

// Loaded values outside what applyParam() (params.cpp) and the web settings accept
// - a corrupted NVS entry, or one written by an older firmware - must not
// reach the code that relies on those limits (e.g. windDirCalCount indexes
// a 16-entry table). Choices fall back to the default, ranges are clamped.
// v must be one of the listed options, else it becomes def (two or three options: no sentinel value that would pass by itself)
void choice(volatile int& v, int def, int a, int b)        { if (v != a && v != b) v = def; }
void choice(int& v, int def, int a, int b)                 { if (v != a && v != b) v = def; }
void choice(int& v, int def, int a, int b, int c)          { if (v != a && v != b && v != c) v = def; }
void range(volatile int& v, int lo, int hi) { v = v < lo ? lo : (v > hi ? hi : v); }
void range(int& v, int lo, int hi)          { v = v < lo ? lo : (v > hi ? hi : v); }
// v must lie inside l, else it becomes def
void choiceIn(volatile int& v, int def, Lim l) { if (!l.has(v)) v = def; }
void range(volatile int& v, Lim l) { range(v, l.lo, l.hi); }
void range(int& v, Lim l)          { range(v, l.lo, l.hi); }
void rangeF(volatile float& v, float def, float lo, float hi)
{
    if (!isfinite(v)) v = def;
    else v = v < lo ? lo : (v > hi ? hi : v);
}
// a float setting whose limits are the scaled integers of applyParam() (x1000)
void rangeX1000(volatile float& v, float def, Lim l) { rangeF(v, def, l.lo / 1000.0f, l.hi / 1000.0f); }

} // namespace

void sanitizeConfig(Config& c)
{
    // The defaults from config.h; on the heap, Config is ~7 KB.
    std::unique_ptr<const Config> defaults(new Config());
    const Config& d = *defaults;
    range (c.uplinkIntervalSec, LIM_UPLINK_SEC);
    if (c.mqttIntervalSec != 0) range(c.mqttIntervalSec, LIM_MQTT_SEC);
    choice(c.loraWindAgg, d.loraWindAgg, 0, 1);
    choice(c.mqttWindAgg, d.mqttWindAgg, 0, 1);
    choice(c.rfEn, d.rfEn, RF_RADIO_OFF, RF_RADIO_SX1262);
    if (!rfProtoValid(c.rfProto)) c.rfProto = d.rfProto;   // bit mask RF_PROTO_*, RF_PROTO_AUTO or RF_PROTO_DAVIS
    if (!rfBandValid(c.rfBand)) c.rfBand = d.rfBand;
    c.rfProto = rfBandProto(c.rfBand, c.rfProto);            // US 915 MHz: Fine Offset or Auto only
    range (c.davisTxId, LIM_DAVIS_TX_ID);
    c.davisTxMore &= 0x1FE;   // IDs 1-8
    range (c.davisOffsetHz, -100000, 100000);
    range (c.davisWindowMs, LIM_DAVIS_WINDOW_MS);
    range (c.davisGuardMs, LIM_DAVIS_WINDOW_MS);
    choice(c.davisRainFilter, d.davisRainFilter, 0, 1);
    range (c.davisRainMaxPkt, LIM_DAVIS_RAIN_MAX);
    range (c.davisRainMaxMin, LIM_DAVIS_RAIN_MAX);
    choice(c.davisBucket, d.davisBucket, 0, 1);
    choice(c.davisModel, d.davisModel, 0, 1);
    choice(c.davisSniffer, d.davisSniffer, 0, 1);
    choice(c.davisRaw, d.davisRaw, 0, 1);
    range (c.davisRawCh, 0, rfBandDavisChannels(c.rfBand) - 1);
    range (c.davisScanKhz, LIM_DAVIS_SCAN_KHZ);
    choice(c.davisAfc, d.davisAfc, 0, 1);
    choice(c.davisTable, d.davisTable, 0, 1);
    if (!davisRxBwValid(c.davisRxBw)) c.davisRxBw = d.davisRxBw;
    range (c.windDirOffsetDeg, LIM_DIR_OFFSET_DEG);
    choiceIn(c.windUnitMs, d.windUnitMs, LIM_WIND_UNIT);
    choice(c.cloudBaseFt, d.cloudBaseFt, 0, 1);
    choice(c.windEn, d.windEn, 0, 1);
    choice(c.rainEn, d.rainEn, 0, 1);
    choice(c.rainPersist, d.rainPersist, 0, 1);
    choice(c.lipoEn, d.lipoEn, 0, 1);
    if (!batteryGuardCutoffValid(c.lipoCutoffCv)) c.lipoCutoffCv = d.lipoCutoffCv;
    choice(c.debugMode, d.debugMode, 0, 1);
    choice(c.cpuFreqMhz, d.cpuFreqMhz, 80, 240);
    choice(c.payloadFormat, d.payloadFormat, 0, 1);
    range (c.lwWide, 0, 255);
    choice(c.lwNet, d.lwNet, 0, 1);
    choice(c.unitSystem, d.unitSystem, 0, 1);
    rangeX1000(c.rainMmPerTip, d.rainMmPerTip, LIM_RAIN_TIP_X1000);
    rangeX1000(c.windMsPerPps, d.windMsPerPps, LIM_WIND_PPS_X1000);
    if (c.altitudeM != ALTITUDE_UNSET) range (c.altitudeM, LIM_ALTITUDE_M);   // the form and GNSS store 0..4000 (or none yet)
    range (c.awekasIntervalSec, LIM_WX_NET_SLOW_SEC);    // the weather-network intervals: as the form accepts them
    if (c.extraSnowZeroMm > LIM_SNOW_ZERO_MM.hi) c.extraSnowZeroMm = LIM_SNOW_ZERO_MM.hi;
    range (c.wuIntervalSec, LIM_WX_NET_FAST_SEC);
    range (c.wcloudIntervalSec, LIM_WX_NET_FAST_SEC);
    range (c.wnetproIntervalSec, LIM_WX_NET_FAST_SEC);
    range (c.hwaIntervalSec, LIM_WX_NET_SLOW_SEC);
    range (c.windyIntervalSec, LIM_WX_NET_SLOW_SEC);
    range (c.osemIntervalSec, LIM_WX_NET_FAST_SEC);
    range (c.wowIntervalSec, LIM_WX_NET_SLOW_SEC);
    range (c.cwopIntervalSec, LIM_WX_NET_SLOW_SEC);
    range (c.cwopPasscode, LIM_CWOP_PASSCODE);
    if (c.influxEn) c.influxEn = 1;
    range (c.influxIntervalSec, LIM_INFLUX_SEC);
    choice(c.linkTxEn, d.linkTxEn, 0, 1);
    range (c.linkTxSec, LIM_UL_INTERVAL_SEC);
    range (c.linkTxSf, LIM_UL_SF);
    range (c.linkTxDbm, LIM_UL_POWER_DBM);
    c.linkTxKey[sizeof(c.linkTxKey) - 1] = '\0';
    {   // 32 hex digits or nothing (the output stays off until a key is entered)
        bool hex = strlen(c.linkTxKey) == 32;
        for (const char* p = c.linkTxKey; hex && *p; p++) hex = isxdigit((unsigned char)*p) != 0;
        if (!hex) c.linkTxKey[0] = '\0';
    }
    if (c.weewxIntervalMin != 1 && c.weewxIntervalMin != 5 && c.weewxIntervalMin != 10 && c.weewxIntervalMin != 15)
        c.weewxIntervalMin = d.weewxIntervalMin;
    range (c.weewxDays, LIM_WEEWX_RAM_DAYS);
    range (c.weewxFlashDays, LIM_WEEWX_FLASH_DAYS);
    range (c.calTempDc, LIM_CAL_TEMP_DC);
    range (c.calHumDpct, LIM_CAL_HUM_DPCT);
    range (c.calPressDhpa, LIM_CAL_PRESS_DHPA);
    range (c.inaShuntMohm, 1, 10000);   // 1 milliohm .. 10 ohm
    range (c.calRainPermil, LIM_CAL_FACTOR_PERMIL);
    range (c.calWindPermil, LIM_CAL_FACTOR_PERMIL);
    choiceIn(c.sunMethod, d.sunMethod, LIM_SUN_METHOD);
    range (c.sunLuxFactor10, LIM_SUN_LUX_FACTOR10);
    range (c.windHeight10, LIM_WIND_HEIGHT10);
    range (c.rfRxBoost, 0, 1);
    choice(c.pressReduction, d.pressReduction, 0, 1);
    range (c.dispMode, LIM_DISP_MODE);
    range (c.dispMinutes, LIM_DISP_MINUTES);
    range (c.dispScreens, 0, (1 << OS_COUNT) - 1);
    if (!c.dispScreens) c.dispScreens = 1;
    range (c.dispRotateSec, LIM_DISP_ROTATE_SEC);
    range (c.dispContrast, LIM_DISP_CONTRAST);
    range (c.dispNightFrom, LIM_HOUR);
    range (c.dispFlip, 0, 1);
    range (c.measureSec, LIM_MEASURE_SEC);
    range (c.dispBattery, 0, 1);
    range (c.dispLed, LIM_DISP_LED);
    range (c.saverMode, LIM_SAVER_MODE);
    range (c.saverMin, LIM_SAVER_MIN);
    range (c.saverSec, LIM_SAVER_SEC);
    range (c.dispNightTo, LIM_HOUR);
    choice(c.windDirSensorType, d.windDirSensorType, 0, 1);
    range (c.windDirCalCount, 0, 16);
    choice(c.loraEn, d.loraEn, 0, 1);
    choice(c.lowPowerEn, d.lowPowerEn, 0, 1);
    choice(c.vanePowerSave, d.vanePowerSave, 0, 1);
    choice(c.wifiEn, d.wifiEn, 0, 1);
    choice(c.mqttEn, d.mqttEn, 0, 1);
    choice(c.webApiEn, d.webApiEn, 0, 1);
    choice(c.mqttCtrlEn, d.mqttCtrlEn, 0, 1);
    range (c.outRxMask, 0, OB_ALL);
    choice(c.mqttPerValue, d.mqttPerValue, 0, 1);
    choice(c.mqttPvRetain, d.mqttPvRetain, 0, 1);
    choice(c.haDiscEn, d.haDiscEn, 0, 1);
    choice(c.haSystemEn, d.haSystemEn, 0, 1);
    choice(c.httpsEn, d.httpsEn, 0, 1);
    choice(c.httpPortMode, d.httpPortMode, 0, 1, 2);   // https_cert.h HTTP_PORT_*: keep, redirect pages, https only
    choice(c.staticIpEn, d.staticIpEn, 0, 1);
    choice(c.apMode, d.apMode, 0, 1, 2);
    choice(c.gnssEn, d.gnssEn, 0, 1);
    if (!gnssBaudValid(c.gnssBaud)) c.gnssBaud = d.gnssBaud;
    choice(c.gnssTime, d.gnssTime, 0, 1);
    choice(c.gnssLoc, d.gnssLoc, 0, 1, 2);
    range (c.apChannel, LIM_AP_CHANNEL);
    if (!LIM_PORT.has(c.mqttPort)) c.mqttPort = d.mqttPort;
    choice(c.mqttTlsMode, d.mqttTlsMode, MQTT_TLS_NONE, MQTT_TLS_INSECURE, MQTT_TLS_VERIFY);
    choice(c.loxEn, d.loxEn, 0, 1);
    if (!loxPortValid(c.loxPort)) c.loxPort = d.loxPort;
    if (!loxIntervalValid(c.loxSec)) c.loxSec = d.loxSec;
    loxSanitizePrefix(c.loxPrefix);

    choice(c.auxAinEn, d.auxAinEn, 0, 1);
    rangeX1000(c.auxAinScale, d.auxAinScale, LIM_AUX_AIN_SCALE_X1000);
    choice(c.auxPulseEn, d.auxPulseEn, 0, 1);
    choiceIn(c.wind2Mode, d.wind2Mode, LIM_OUT_MODE);
    if (c.wind2Mode >= 1) c.auxPulseEn = 0;   // the 2nd wind sensor owns the AUX inputs it uses
    if (c.wind2Mode == 2) c.auxAinEn = 0;
    range (c.wind2DirOffsetDeg, LIM_DIR_OFFSET_DEG);
    choiceIn(c.heaterMode, d.heaterMode, LIM_OUT_MODE);
    range (c.heaterDutyPct, LIM_DUTY_PCT);
    range (c.heaterOnBelowDc, LIM_HEATER_DC);
    range (c.heaterMinDutyPct, LIM_DUTY_PCT);
    range (c.heaterFullBelowDc, LIM_HEATER_DC);
    if (c.heaterFullBelowDc > c.heaterOnBelowDc) c.heaterFullBelowDc = c.heaterOnBelowDc;
    choiceIn(c.fanMode, d.fanMode, LIM_OUT_MODE);
    range (c.fanDutyPct, LIM_DUTY_PCT);
    range (c.fanOnAboveDc, LIM_FAN_ON_ABOVE_DC);
    range (c.fanMinPvW, LIM_FAN_MIN_PV_W);
    choice(c.tachoEn, d.tachoEn, 0, 1);
    range (c.tachoPpr, LIM_TACHO_PPR);
    choice(c.veDirectEn, d.veDirectEn, 0, 1);
    range (c.outMinBattDv, LIM_OUT_MIN_BATT_DV);
    choice(c.uvEn, d.uvEn, 0, 1);
    rangeX1000(c.uvAinScale, d.uvAinScale, LIM_UV_AIN_SCALE_X1000);
    choice(c.uvIndexEn, d.uvIndexEn, 0, 1);
    choice(c.uvCalibrated, d.uvCalibrated, 0, 1);
    rangeX1000(c.uvIndexSlope, d.uvIndexSlope, LIM_UV_SLOPE_X1000);
    rangeX1000(c.uvIndexOffset, d.uvIndexOffset, LIM_UV_OFFSET_X1000);
}

bool coordParse(const char* in, float limit, char* out, size_t outLen)
{
    char v[24];
    const size_t n = strlen(in);
    if (n >= sizeof(v) || n >= outLen) return false;
    memcpy(v, in, n + 1);
    char* comma = strchr(v, ',');
    if (comma) {   // the decimal comma: one, and not together with a point
        if (strchr(comma + 1, ',') || strchr(v, '.')) return false;
        *comma = '.';
    }
    if (v[0]) {
        char* end = nullptr;
        const float f = strtof(v, &end);
        if (*end != '\0' || !isfinite(f) || f < -limit || f > limit) return false;
    }
    memcpy(out, v, n + 1);
    return true;
}
