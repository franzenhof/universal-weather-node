#include "Arduino.h"
#include <freertos/FreeRTOS.h>   // hostCriticalDepth()
#include "globals.h"
#include "serial_log.h"
#include "RadioLib.h"
#include "heltec_board.h"
BoardInfo gBoard;   // no PCB unless a test sets gBoard.pcb

unsigned long hostNow=100;
int hostPins[64]={},hostModes[64]={},hostAdc[64]={},hostPwm[8]={},hostAttached[64]={};
// Pulse counters (src/pulse_counter.h): the test sets the accumulated count.
#include "pulse_counter.h"
uint32_t hostCounts[PULSE_COUNTER_COUNT]={};
bool     pulseCounterStart(PulseCounterId id, int, bool) { hostCounts[id]=0; return true; }
void     pulseCounterStop(PulseCounterId id) { hostCounts[id]=0; }
uint32_t pulseCounterRead(PulseCounterId id) { return hostCounts[id]; }
// Air-sensor chips on the host I2C bus (host_air.h, src/air_chips.h)
#include "host_air.h"
#include "air_chips.h"
#include "i2c_extra.h"
bool  hostAirOn[AIR_CHIP_COUNT]={}, hostAirFail[AIR_CHIP_COUNT]={};
int   hostAirAddr[AIR_CHIP_COUNT]={0x44,0x76,0x77,0x77,0x10,0x23,0x45,0x38,0x5A,0x62,0x48,0x40,0x41,0x40}, hostAirSda=-1;
float hostAirT[AIR_CHIP_COUNT]={20.0f,20.0f,20.0f,20.0f,0,0,20.0f,20.0f,20.0f,20.0f}, hostAirP[AIR_CHIP_COUNT]={101325.0f,101325.0f,101325.0f,101325.0f}, hostAirH[AIR_CHIP_COUNT]={50.0f,50.0f,50.0f,50.0f,0,0,50.0f,50.0f,0,50.0f};
float hostAirLux[AIR_CHIP_COUNT]={};
float hostAirX[AIR_CHIP_COUNT]={};   // MLX90614 sky, SCD41 CO2, INA bus volts
float hostAirAmps[AIR_CHIP_COUNT]={};
float hostAinV[4]={};
uint16_t hostVemlConf=1;          // VEML7700 ALS_CONF (power-on default: shut down)
uint8_t  hostBh1750Mt=69;         // BH1750 MTreg (power-on default 69)
uint16_t hostAdsConf=0x8583;      // ADS1115 config (reset value)
bool     hostAhtTriggered=false;
int      hostHtuPending=0;      // HTU21D: 0 none, 1 temperature, 2 humidity running
static uint8_t  hostI2cReg[128];   // last register / command written per address
static uint16_t hostI2cCmd16[128]; // last 16-bit command (Sensirion SHT3x / SCD41)
static int hostAirChipAt(int sda, int addr)
{
    for (int c = 0; c < AIR_CHIP_COUNT; c++) if (hostAirOn[c] && hostAirAddr[c] == addr && (hostAirSda < 0 || sda == hostAirSda)) return c;
    return -1;
}
bool hostI2cWrite(int sda, uint8_t addr, const uint8_t* d, int n)
{
    const int c = hostAirChipAt(sda, addr);
    if (c < 0) return false;
    if (n > 0) hostI2cReg[addr & 127] = d[0];
    if (n >= 2) hostI2cCmd16[addr & 127] = (uint16_t)(d[0] << 8 | d[1]);
    if (c == AIR_VEML7700 && n == 3 && d[0] == 0x00) hostVemlConf = (uint16_t)(d[1] | d[2] << 8);
    if (c == AIR_ADS1115 && n == 3 && d[0] == 0x01) hostAdsConf = (uint16_t)(d[1] << 8 | d[2]);
    if (c == AIR_AHT20 && n == 3 && d[0] == 0xAC) hostAhtTriggered = true;
    if (c == AIR_HTU21 && n == 1) hostHtuPending = d[0] == 0xF3 ? 1 : d[0] == 0xF5 ? 2 : 0;   // 0xFE etc.: no measurement
    if (c == AIR_BH1750 && n == 1) {
        if ((d[0] & 0xF8) == 0x40) hostBh1750Mt = (uint8_t)((hostBh1750Mt & 0x1F) | (d[0] & 7) << 5);
        if ((d[0] & 0xE0) == 0x60) hostBh1750Mt = (uint8_t)((hostBh1750Mt & 0xE0) | (d[0] & 0x1F));
    }
    return true;
}
static void hostSht(uint8_t* b, uint16_t a, uint16_t c)
{
    b[0]=(uint8_t)(a>>8); b[1]=(uint8_t)a; b[2]=sht4xCrc(b);
    b[3]=(uint8_t)(c>>8); b[4]=(uint8_t)c; b[5]=sht4xCrc(b+3);
}
static void hostWord(uint8_t* b, uint16_t w) { b[0]=(uint8_t)(w>>8); b[1]=(uint8_t)w; b[2]=sht4xCrc(b); }
static uint16_t hostCount(double v) { return (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : lround(v)); }
static int hostBe(uint8_t* d, int n, int v) { if (n < 2) return 0; d[0] = (uint8_t)(v >> 8); d[1] = (uint8_t)v; for (int i = 2; i < n; i++) d[i] = 0xFF; return n; }
int hostI2cRead(int sda, uint8_t addr, uint8_t* d, int n)
{
    const int c = hostAirChipAt(sda, addr);
    if (c < 0) return 0;
    const uint8_t r = hostI2cReg[addr & 127];
    const uint16_t cmd = hostI2cCmd16[addr & 127];
    if (c == AIR_SHT4X) {
        if (n < 6) return 0;
        if (r == 0x89) { hostSht(d, 0x1234, 0x5678); return 6; }
        if (r != 0xFD || hostAirFail[c]) return 0;
        hostSht(d, (uint16_t)lroundf((hostAirT[c] + 45.0f) * 65535.0f / 175.0f),
                   (uint16_t)lroundf((hostAirH[c] + 6.0f) * 65535.0f / 125.0f));
        return 6;
    }
    if (c == AIR_SHT3X) {
        if (cmd == 0xF32D && n == 3) { hostWord(d, 0x8010); return 3; }
        if (cmd != 0x2400 || n != 6 || hostAirFail[c]) return 0;
        hostSht(d, (uint16_t)lroundf((hostAirT[c] + 45.0f) * 65535.0f / 175.0f), (uint16_t)lroundf(hostAirH[c] * 65535.0f / 100.0f));
        return 6;
    }
    if (c == AIR_AHT20) {
        d[0] = 0x18;   // calibrated, idle
        if (n == 1) return 1;
        if (n != 7 || !hostAhtTriggered || hostAirFail[c]) return 0;
        const uint32_t h = (uint32_t)lround(hostAirH[c] / 100.0 * 1048576.0), t = (uint32_t)lround((hostAirT[c] + 50.0) / 200.0 * 1048576.0);
        d[1] = (uint8_t)(h >> 12); d[2] = (uint8_t)(h >> 4); d[3] = (uint8_t)((h & 0x0F) << 4 | (t >> 16 & 0x0F));
        d[4] = (uint8_t)(t >> 8); d[5] = (uint8_t)t; d[6] = aht20Crc(d, 6);
        return 7;
    }
    if (c == AIR_HTU21) {
        if (n != 3 || !hostHtuPending || hostAirFail[c]) return 0;
        const bool hum = hostHtuPending == 2;
        const uint16_t s = (uint16_t)((hum ? lround((hostAirH[c] + 6.0) * 65536.0 / 125.0) : lround((hostAirT[c] + 46.85) * 65536.0 / 175.72)) & 0xFFFC) | (hum ? 2 : 0);
        d[0] = (uint8_t)(s >> 8); d[1] = (uint8_t)s; d[2] = htuCrc(d, 2);
        hostHtuPending = 0;
        return 3;
    }
    if (c == AIR_BMP581) {   // ID, status, power mode (a forced reading is done at once), data
        if (r == BMP581_REG_ID) { d[0] = 0x50; return 1; }
        if (r == BMP581_REG_STATUS) { d[0] = 0x02; return 1; }
        if (r == BMP581_REG_INT_STATUS) { d[0] = 0x10; return 1; }
        if (r == BMP581_REG_ODR) { d[0] = BMP581_ODR_STANDBY; return 1; }
        if (r != BMP581_REG_DATA || n != 6 || hostAirFail[c]) return 0;
        const int32_t t = (int32_t)lround(hostAirT[c] * 65536.0);
        const uint32_t p = (uint32_t)lround(hostAirP[c] * 64.0);   // hostAirP in Pa
        d[0] = (uint8_t)t; d[1] = (uint8_t)(t >> 8); d[2] = (uint8_t)(t >> 16);
        d[3] = (uint8_t)p; d[4] = (uint8_t)(p >> 8); d[5] = (uint8_t)(p >> 16);
        return 6;
    }
    if (c == AIR_MLX90614) {
        if (n != 3 || hostAirFail[c] || (r != 0x06 && r != 0x07)) return 0;
        const uint16_t raw = (uint16_t)lround(((r == 0x06 ? hostAirT[c] : hostAirX[c]) + 273.15) / 0.02);
        d[0] = (uint8_t)raw; d[1] = (uint8_t)(raw >> 8); d[2] = mlxPec((uint8_t)addr, r, d[0], d[1]);
        return 3;
    }
    if (c == AIR_SCD41) {
        if (cmd == 0x3682 && n == 9) { hostWord(d, 0x1111); hostWord(d + 3, 0x2222); hostWord(d + 6, 0x3333); return 9; }
        if (cmd == 0xE4B8 && n == 3) { hostWord(d, hostAirFail[c] ? 0x8000 : 0x8006); return 3; }
        if (cmd != 0xEC05 || n != 9) return 0;
        hostWord(d, (uint16_t)lround(hostAirX[c]));
        hostWord(d + 3, (uint16_t)lround((hostAirT[c] + 45.0) * 65535.0 / 175.0));
        hostWord(d + 6, (uint16_t)lround(hostAirH[c] * 65535.0 / 100.0));
        return 9;
    }
    if (c == AIR_ADS1115) {
        if (hostAirFail[c]) return 0;
        if (r == 0x01) return hostBe(d, n, hostAdsConf);
        const int ch = (hostAdsConf >> 12 & 7) - 4;
        return hostBe(d, n, ch < 0 ? 0 : (int)lround(hostAinV[ch] / (4.096 / 32768.0)) & 0xFFFF);
    }
    if (c == AIR_INA219 || c == AIR_INA226) {   // a 0.1 ohm shunt
        if (hostAirFail[c]) return 0;
        const bool i226 = c == AIR_INA226;
        switch (r) {
            case 0x00: return hostBe(d, n, i226 ? 0x4527 : 0x399F);
            case 0x01: return hostBe(d, n, (int)lround(hostAirAmps[c] * 0.1 / (i226 ? 2.5e-6 : 10e-6)) & 0xFFFF);
            case 0x02: return hostBe(d, n, i226 ? (int)lround(hostAirX[c] / 0.00125) : (int)lround(hostAirX[c] / 0.004) << 3);
            case 0xFE: return hostBe(d, n, i226 ? 0x5449 : 0);
            case 0xFF: return hostBe(d, n, i226 ? 0x2260 : 0);
            default:   return hostBe(d, n, 0);
        }
    }
    if (c == AIR_VEML7700) {   // the raw count of the light at the current setting; x1/8 reads low like the chip (inverse of vemlLux)
        if (n != 2) return 0;
        uint16_t v = 0;
        if (r == 0x07) v = 0xC481;
        else if (r == 0x04) {
            if (hostAirFail[c] || (hostVemlConf & 1)) return 0;
            const int step = hostVemlConf == vemlConf(0) ? 0 : hostVemlConf == vemlConf(1) ? 1 : 2;
            const double res = step == 0 ? 2.1504 : step == 1 ? 0.5376 : 0.0336;
            double lo = 0, hi = 70000.0 * res;   // uncorrected lux whose correction gives the light
            for (int i = 0; i < 60 && step != 2; i++) { const double m = (lo + hi) / 2; ((((6.0135e-13 * m - 9.3924e-9) * m + 8.1488e-5) * m * m + 1.0023 * m) < hostAirLux[c] ? lo : hi) = m; }
            v = hostCount((step == 2 ? hostAirLux[c] : lo) / res);
        }
        d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8);
        return 2;
    }
    if (c == AIR_BH1750) {
        if (n != 2 || hostAirFail[c]) return 0;
        const uint16_t v = hostCount(hostAirLux[c] * 1.2 * hostBh1750Mt / 69.0);
        d[0] = (uint8_t)(v >> 8); d[1] = (uint8_t)v;
        return 2;
    }
    // Bosch ID registers: BME280 / BMP280 in 0xD0, BMP390 in 0x00
    d[0] = r == 0xD0 ? (c == AIR_BME280 ? 0x60 : c == AIR_BMP280 ? 0x58 : 0x00)
         : r == 0x00 ? (c == AIR_BMP390 ? 0x60 : 0x00) : 0x00;
    return 1;
}
int hostProbeCount=0;
bool hostConversionComplete=false;
int hostProbeFailReads=0;   // the next getTempC() calls fail (a bad scratchpad CRC)
float hostProbeTemps[3]={10.5f,12.5f,14.5f};
uint64_t hostProbeRoms[3]={0x2800000000000001ULL,0x2800000000000002ULL,0x2800000000000003ULL};
HostESP ESP;
#include "psram_host.cpp"   // PSRAM / internal RAM figures (src/psram.h)
#include "system_restart.h"   // the real one (rain flush) is in wx_upload.cpp, not built here
#include "settings_reset.h"
bool storageResetRequest(StorageResetKind) { return true; }   // the device part (settings_reset_esp.cpp) is not built here
void systemRestart(const char*) { ESP.restart(); }
void systemRestartRejoin(const char*) { ESP.restart(); }
void restartRequest(const char*, uint32_t, bool) { ESP.restart(); }
void restartPoll() {}
HostSerial Serial1;
SerialLog dbgSerial;
size_t SerialLog::write(uint8_t) { return 1; }
size_t SerialLog::write(const uint8_t*,size_t n) { return n; }
size_t SerialLog::println(const char* s) { return strlen(s) + 2; }
size_t SerialLog::println(const String&) { return 0; }
// The regression tests were written for a node with the PCB (Davis wind and
// rain on, LoRaWAN on, no wireless sensors) - the defaults of a config stored
// by an older firmware (ConfigLegacyDefaults). New-node defaults are checked
// in firmware_rfauto.cpp.
static Config hostLegacyConfig()
{
    Config c;
    const ConfigLegacyDefaults l;
    c.loraEn = l.loraEn; c.wifiEn = l.wifiEn; c.webApiEn = l.webApiEn;
    c.rfEn = l.rfEn; c.rfProto = l.rfProto; c.windEn = l.windEn; c.rainEn = l.rainEn;
    return c;
}
Config gCfg = hostLegacyConfig();
Config hostSavedConfig;
bool saveConfig(const Config& c) { hostSavedConfig=c; return true; }
// Random source of new logical sensor IDs (tables_lock.h): a deterministic sequence
#include "lsensors.h"
uint32_t hostLsRandom=0x3F9A2C;
uint32_t lsRandom() { return hostLsRandom += 0x10101; }
// The table's lock (tables_lock.h): single-threaded here - a depth counter, so a
// test can check that every section was left (hostLsLockDepth == 0).
int hostLsLockDepth = 0;
void tablesLock()   { if (hostCriticalDepth() != 0) abort(); hostLsLockDepth++; }   // never inside portENTER_CRITICAL
void tablesUnlock() { if (--hostLsLockDepth < 0) abort(); }
std::atomic<bool> setupAccessRequested{false};
uint8_t loopCount=42;
int sendFailCount=1;
unsigned long lastSendMs=0;
SX1262 radio;
const LoRaWANBand_t EU868={0,36000},US915={1,0},AU915={2,0},AS923={3,36000},IN865={4,0},KR920={5,0},CN470={6,0};   // dutyCycle as RadioLib (EU868 1 %)
int hostRadioResult=0,hostRadioBegins=0,hostJoinCalls=0,hostNodes=0,hostSleeps=0;
bool hostJoinOk=false;
uint16_t hostDevNonce=0;
void (*hostJoinHook)()=nullptr;

// ---- Stubs for the derived values (history.cpp / wx_upload.cpp are not
// part of the host build): no history and no daily data yet. ----
#include "../../src/wx_upload.h"
bool  historyAgo(const char*, uint32_t, float&) { return false; }
float historySum(const char*, uint32_t) { return 0.0f; }
WxDailyStats hostDailyStats;   // default: clock not synced yet (no daily values)
void  wxDailyStats(WxDailyStats& out) { out = hostDailyStats; }
void  wxUpdateAvailable(char* out, size_t len, bool* test) { if (len) out[0] = '\0'; if (test) *test = false; }
