#pragma once
// Heltec WiFi LoRa 32 V4: board check and the RF front end.
//
// This firmware line runs on the V4 only (ESP32-S3R2: 16 MB flash, 2 MB quad
// PSRAM in the package); the V3 is served by the 2.x line (branch 2.x). The
// V4 puts an RF front-end module (FEM: PA + LNA) between the SX1262 and the
// antenna, controlled by these GPIOs:
//
//   GPIO7   VFEM_Ctrl  FEM supply LDO enable (HIGH = on)             V4.2 + V4.3
//   GPIO2   CSD        FEM chip enable (HIGH = on, LOW = shutdown)    V4.2 + V4.3
//   GPIO46  CPS        GC1109 PA mode (HIGH = full PA, LOW = bypass)  V4.2 only
//   GPIO5   CTX        KCT8103L RX path (LOW = LNA, HIGH = bypass/TX) V4.3 only
//   DIO2    (SX1262)   TX/RX select: GC1109 CTX / KCT8103L CPS (RadioLib DIO2 RF switch)
//
// Levels follow Meshtastic's LoRaFEMInterface (variants/esp32s3/heltec_v4):
//   GC1109   RX: CSD=1 CPS=0 (CTX=DIO2=0 -> LNA)   TX: CSD=1 CPS=1 (CTX=DIO2=1 -> PA)
//   KCT8103L RX: CSD=1 CTX=0 (-> LNA)             TX: CSD=1 CTX=1 (CPS=DIO2=1 -> PA)
//   sleep: CSD=0, CPS/CTX=0; KCT8103L also VFEM=0 (GC1109 keeps VFEM on)
// The FEM type is read from GPIO2 as input with VFEM on: HIGH = KCT8103L.
//
// PCB: two boards carry a V4 (boardPins()), recognised by the revision ID
// divider on GPIO15: V4 Full (1M/1M, ~1.65 V: wind, rain, 1-Wire, I2C on
// 41/42 plus the I/O block - heater, fan, tacho, AUX, UV, VE.Direct) and V4
// Light (1M/470k, ~1.06 V: wind, rain, 1-Wire, I2C on 47/48 only). The V4
// Light keeps the GNSS connector's pins (34, 38-42) free, so a GNSS module
// works on it as on a bare V4. A V4 without an ID runs as a wireless station
// (wireless sensors, optional BME280 on GPIO47/48, optional GNSS module) and
// leaves every PCB input / output unconfigured (boardPcbAllowed()).
//
// This header is host-compiled (test/firmware_board.cpp): no RadioLib here.
#include <stdint.h>

enum FemType : uint8_t { FEM_NONE = 0, FEM_GC1109 = 1, FEM_KCT8103L = 2 };

// eFuse PSRAM_CAP (BLK1 bits 131-132): 0 = none, 1 = 8 MB (S3R8, V4-R8), 2 = 2 MB (S3R2, V4)
constexpr int PSRAM_CAP_8MB = 1;
constexpr int PSRAM_CAP_2MB = 2;

struct BoardInfo {
    uint32_t  flashBytes = 0;          // physical flash size (JEDEC ID), 0 = unknown
    int       psramCap   = -1;         // eFuse PSRAM_CAP, -1 = not read
    FemType   fem        = FEM_NONE;   // detected front-end module
    bool      pcb        = false;      // a PCB revision ID (V4 Full or V4 Light) found on GPIO15
    bool      pcbLight   = false;      // ... and it is the V4 Light (no I/O block)
};
extern BoardInfo gBoard;

// A Heltec V4: 16 MB flash and the 2-MB quad PSRAM of the ESP32-S3R2. A V3
// (8 MB, no PSRAM) belongs to firmware 2.x; the V4-R8 (ESP32-S3R8, 8 MB
// octal PSRAM on GPIO33-37) has another pin map and is not supported.
inline bool boardSupportedBy(uint32_t flashBytes, int psramCap)
{
    return flashBytes >= 16UL * 1024 * 1024 && psramCap == PSRAM_CAP_2MB;
}
inline bool boardSupported() { return boardSupportedBy(gBoard.flashBytes, gBoard.psramCap); }
inline bool boardIsR8() { return gBoard.psramCap == PSRAM_CAP_8MB; }
// PCB functions (wind, rain, vane switch, 1-Wire supply switch) only on a PCB
// (V4 Full or V4 Light, revision ID read) - otherwise its pins would collide
// with the FEM. The 1-Wire bus itself (GPIO43) also runs without PCB.
inline bool boardPcbAllowed() { return gBoard.pcb; }
// The I/O block (heater, fan, tacho, AUX analog/pulse, UV, VE.Direct): V4 Full only.
inline bool boardPcbFull() { return gBoard.pcb && !gBoard.pcbLight; }
inline const char* boardPcbName() { return !gBoard.pcb ? "none" : gBoard.pcbLight ? "V4 Light" : "V4 Full"; }

// GPIOs of the PCB functions; -1 = not present (no PCB). Without PCB only the
// 1-Wire bus: DS18B20 on GPIO43 as on both PCBs, powered from 3V3 (no switch);
// the user fits the 4.7 k pull-up, and nothing answers when nothing is wired.
struct BoardPins {
    int8_t windSpeed, rain, oneWire;   // pulse counters (falling edge via the Schmitt trigger), 1-Wire DQ
    int8_t windDir;                    // wind direction ADC (ADC1)
    int8_t vaneEn;                     // vane supply, LOW = on
    int8_t veRx, veTx;                 // VE.Direct
    int8_t oneWireSw;                  // 1-Wire supply switch, HIGH = on
};
inline BoardPins boardPins(bool pcb, bool light = false)
{
    if (!pcb) return { -1, -1, 43, -1, -1, -1, -1, -1 };
    // V4 Light: no VE.Direct; vane supply on 4 and 1-Wire switch on 33, so that 34
    // (GNSS supply) and 47/48 (I2C, as without PCB) stay free for the GNSS module
    if (light) return { 44, 16, 43, 6, 4, -1, -1, 33 };
    return { 44, 16, 43, 6, 34, 33, 45, 47 };              // V4 Full
}
inline BoardPins boardPins() { return boardPins(gBoard.pcb, gBoard.pcbLight); }
// Revision ID divider of the V4 Full / V4 Light on the V4's GPIO15 (header P4)
constexpr int BOARD_HW_ID_PIN = 15;

// ---------------------------------------------------------------------------
// GNSS connector of the V4 (B9), on a V4 without PCB or on the V4 Light: the
// V4 Full uses GPIO34 and 38-42 itself (vane supply, heater, fan, tacho, I2C).
// Pins and levels from Meshtastic's heltec_v4 variant (variants/esp32s3/
// heltec_v4/variant.h, read 2026-11-26; hardware facts only, no code):
//   GPIO34  VGNSS_Ctrl  module supply, active LOW (GPS_EN_ACTIVE LOW)  - to verify on the device
//   GPIO39  module TX -> ESP RX   (verified on the device; GNSS_UART_SWAPPED)
//   GPIO38  ESP TX -> module RX
//   GPIO40  wake / standby: HIGH = forced awake, LOW = may sleep
//   GPIO41  PPS (1 pulse per second, rising edge = start of the UTC second)
//   GPIO42  reset, active LOW (L76K: LOW > 100 ms resets)
// UART1 (UART0 belongs to the boot ROM / USB log).
// ---------------------------------------------------------------------------
constexpr int  GNSS_PIN_VCTRL     = 34;
constexpr int  GNSS_VCTRL_ON      = 0;      // LOW = module powered (verified on a V4.3 with the Heltec module, 2026-11-26)
// Verified on a V4.3 (2026-11-26): the ESP receives the module's NMEA on GPIO39 and sends on GPIO38
// (the reverse of the reading of the third-party pin list) - hence "swapped".
constexpr bool GNSS_UART_SWAPPED  = true;
constexpr int  GNSS_PIN_ESP_RX    = GNSS_UART_SWAPPED ? 39 : 38;
constexpr int  GNSS_PIN_ESP_TX    = GNSS_UART_SWAPPED ? 38 : 39;
constexpr int  GNSS_PIN_WAKE      = 40;
constexpr int  GNSS_PIN_PPS       = 41;
constexpr int  GNSS_PIN_RESET     = 42;
constexpr int  GNSS_UART_NUM      = 1;

// GNSS runs when it is switched on in the settings, except on the V4 Full
// (pcbFull = boardPcbFull()).
inline bool gnssActiveFor(bool pcbFull, int gnssEn) { return gnssEn && !pcbFull; }

// ---------------------------------------------------------------------------
// BME280 pins. On the V4 Full: GPIO41/42, where the PCB has it (pcbFull =
// boardPcbFull()). V4 Light and wireless build: GPIO47/48 on the S3's second I2C
// controller (the OLED keeps its own bus on 17/18), because 41/42 belong to
// the GNSS connector. Old wiring (2.x / 3.x documented 41/42 for every board)
// is still found: when nothing answers on 47/48 and GNSS is off, 41/42 are
// probed and used, with a hint to move the sensor. With GNSS on, 41/42 are
// never driven as I2C (41 = PPS input, 42 = the module's reset).
// ---------------------------------------------------------------------------
constexpr int BME_PCB_SDA = 41, BME_PCB_SCL = 42;     // V4 Full, and the old wireless wiring
constexpr int BME_WIRELESS_SDA = 47, BME_WIRELESS_SCL = 48;

struct BmePins {
    int8_t sda, scl;
    bool   oldWiring;   // a wireless build with the BME280 on the old pins 41/42
};
// Probe 41/42 after 47/48 found nothing?
inline bool bmeProbeOldPins(bool pcbFull, bool gnssOn, bool found4748) { return !pcbFull && !gnssOn && !found4748; }
// The pins to keep (also for the hot-plug re-probe) after probing.
inline BmePins bmePinSelect(bool pcbFull, bool gnssOn, bool found4748, bool found4142)
{
    if (pcbFull) return { BME_PCB_SDA, BME_PCB_SCL, false };
    if (found4748) return { BME_WIRELESS_SDA, BME_WIRELESS_SCL, false };
    if (!gnssOn && found4142) return { BME_PCB_SDA, BME_PCB_SCL, true };
    return { BME_WIRELESS_SDA, BME_WIRELESS_SCL, false };
}

inline const char* femName(FemType f)
{
    return f == FEM_GC1109 ? "GC1109" : f == FEM_KCT8103L ? "KCT8103L" : "none";
}

// ---------------------------------------------------------------------------
// TX power with the FEM. LoRaWAN (RadioLib) asks for a radiated power (the
// regional max EIRP minus the ADR steps, EU868: 16 dBm) and sets it at the
// SX1262 - correct for the V3, ~+11..13 dB too much behind the V4's PA.
// femChipPowerDbm() returns the SX1262 setting for a wanted FEM output: the
// highest setting (-9..22 dBm) whose output stays at or below the wanted
// power, else the SX1262 minimum -9 dBm. Gains in 0.1 dB per SX1262 setting:
//   KCT8103L (V4.3): Heltec's measurement of two V4.3.1 boards at 868 and 915
//     MHz, SX1262 -9..22 dBm (table "HTIT-WB32LAF_V4.3.1", Heltec R&D 2026-12-01),
//     the highest of the four gains per setting - the output never exceeds the
//     request on any of the measured boards. The PA cannot be bypassed (Heltec):
//     the lowest output is about 5 dBm.
//   GC1109 (V4.2): Meshtastic's net gain curve (LoRaFEMInterface::powerConversion(),
//     SX1262 0..21 dBm, small-signal gain below 0); no Heltec measurement yet.
// Without a FEM: the request, clamped to -9..22 dBm.
// ---------------------------------------------------------------------------
constexpr int SX1262_MIN_DBM = -9, SX1262_MAX_DBM = 22;
constexpr int FEM_GAIN_POINTS = SX1262_MAX_DBM - SX1262_MIN_DBM + 1;   // one per SX1262 dBm, -9..22

// Gain of the FEM at an SX1262 setting, 0.1 dB.
inline int femGainTenthDb(FemType f, int chipDbm)
{
    static const uint8_t kct8103l[FEM_GAIN_POINTS] = {                 // -9 .. 22 dBm
        138, 139, 139, 139, 143, 140, 137, 138, 138, 137, 134, 135, 131, 133, 131, 131,
        133, 132, 133, 132, 131, 130, 131, 127, 123, 119, 115, 108, 100,  90,  81,  71 };
    static const uint8_t gc1109[22] = { 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11,      // 0 .. 21 dBm, whole dB
                                        11, 11, 11, 11, 11, 10, 10, 9, 9, 8, 7 };
    if (f == FEM_NONE) return 0;
    if (chipDbm < SX1262_MIN_DBM) chipDbm = SX1262_MIN_DBM;
    if (chipDbm > SX1262_MAX_DBM) chipDbm = SX1262_MAX_DBM;
    if (f == FEM_KCT8103L) return kct8103l[chipDbm - SX1262_MIN_DBM];
    const int i = chipDbm < 0 ? 0 : chipDbm > 21 ? 21 : chipDbm;    // below the curve: small-signal gain
    return gc1109[i] * 10;
}
inline int femGainDb(FemType f, int chipDbm) { return (femGainTenthDb(f, chipDbm) + 5) / 10; }

inline int8_t femChipPowerDbm(int8_t targetDbm, FemType f)
{
    if (f == FEM_NONE)
        return (int8_t)(targetDbm < SX1262_MIN_DBM ? SX1262_MIN_DBM : targetDbm > SX1262_MAX_DBM ? SX1262_MAX_DBM : targetDbm);
    const int top = f == FEM_GC1109 ? 21 : SX1262_MAX_DBM;   // the GC1109 curve ends at 21 dBm
    for (int c = top; c > SX1262_MIN_DBM; c--)
        if (c * 10 + femGainTenthDb(f, c) <= targetDbm * 10) return (int8_t)c;
    return (int8_t)SX1262_MIN_DBM;
}

// Expected FEM output (dBm, rounded) for an SX1262 setting (status page).
inline int femOutputDbm(int chipDbm, FemType f)
{
    const int t = chipDbm * 10 + femGainTenthDb(f, chipDbm);
    return t >= 0 ? (t + 5) / 10 : -((-t + 5) / 10);
}
// Lowest output the board can send (dBm, rounded up): the SX1262 minimum plus the PA gain.
inline int femMinOutputDbm(FemType f)
{
    const int t = SX1262_MIN_DBM * 10 + femGainTenthDb(f, SX1262_MIN_DBM);
    return t >= 0 ? (t + 9) / 10 : -((-t) / 10);
}

// PRG button (GPIO0, active LOW, own pull-up).
constexpr int PIN_BUTTON = 0;

// ---- target only (heltec_board.cpp) ----
// Board peripherals, formerly from ropg/Heltec_ESP32_LoRa_v3 (heltec_unofficial.h):
void  boardVext(bool on);        // Vext rail (GPIO36, active LOW): OLED and 3V3 sensors
void  boardBusesBegin();         // radio SPI bus and the OLED (reset pulse, init)
float boardCpuTemperature();     // ESP32-S3 die temperature (°C), NAN on a driver error
void boardDetectHardware();     // flash size + eFuse: first thing in setup()
void boardLog();                // the board line in the log (after the serial log started)
void femInit();                 // V4: power the FEM, detect its type, RF switch table on the radio
// V4.3 (KCT8103L) only: receive through the bypass instead of the LNA (CSD=1, CTX=1, CPS=DIO2=0; Heltec wiki "How to
// Properly Use LNA?"; ~23 dB less gain, Meshtastic's measurement). For the frequency probe of very strong sensors; the
// RF switch table puts CTX back to LOW on the next mode change. Returns false on a V4.2 (GC1109: no RX bypass).
bool femRxBypass(bool on);
