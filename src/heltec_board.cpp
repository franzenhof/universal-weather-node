#include "heltec_board.h"
#include "radio_board.h"
#include "serial_log.h"
#include "globals.h"
#include <Arduino.h>
#include <SPI.h>
#include <esp_flash.h>
#include <driver/gpio.h>
#include <soc/efuse_reg.h>
#include <driver/temperature_sensor.h>
#include <SSD1306Wire.h>
#include <math.h>

BoardInfo gBoard;

namespace {
constexpr int PIN_VFEM = 7, PIN_FEM_CSD = 2, PIN_GC1109_CPS = 46, PIN_KCT8103L_CTX = 5;
constexpr unsigned VFEM_SETTLE_MS = 5;   // Meshtastic: "arbitrary 5 ms for FEM rail power-up"

int  femCtrlPin = -1;      // GPIO46 (GC1109) or GPIO5 (KCT8103L)
bool femAsleep  = false;   // shut down by BoardSX1262::sleep(), pads held
bool vfemOn     = false;

void femHold(bool on)
{
    for (int p : { PIN_VFEM, PIN_FEM_CSD, femCtrlPin }) {
        if (p < 0) continue;
        if (on) gpio_hold_en((gpio_num_t)p);
        else    gpio_hold_dis((gpio_num_t)p);
    }
}

// Before the first RF switch write after sleep: release the pad holds and
// power the FEM rail again (KCT8103L; the GC1109 keeps it on).
void femWake()
{
    femAsleep = false;
    femHold(false);
    if (!vfemOn) {
        digitalWrite(PIN_VFEM, HIGH);
        vfemOn = true;
        delay(VFEM_SETTLE_MS);
    }
}

void femSleep()
{
    if (gBoard.fem == FEM_NONE) return;
    digitalWrite(PIN_FEM_CSD, LOW);
    digitalWrite(femCtrlPin, LOW);
    if (gBoard.fem == FEM_KCT8103L) { digitalWrite(PIN_VFEM, LOW); vfemOn = false; }
    // keep the levels through light sleep (low_power.cpp)
    femHold(true);
    femAsleep = true;
}

// RadioLib writes the RF switch pins through the HAL: CSD (first column of
// the table) going HIGH while the FEM sleeps wakes it first.
class BoardHal : public ArduinoHal {
public:
    explicit BoardHal(SPIClass& spi) : ArduinoHal(spi) {}
    void digitalWrite(uint32_t pin, uint32_t value) override {
        if (pin == RADIOLIB_NC) return;
        if (femAsleep && pin == (uint32_t)PIN_FEM_CSD && value == HIGH) femWake();
        ::digitalWrite(pin, value);
    }
};

// RF switch table: columns CSD, CPS (GC1109) / CTX (KCT8103L). DIO2 does the
// TX/RX select inside the FEM by itself (RadioLib enables DIO2 as RF switch
// in begin()/beginFSK()).
uint32_t femPins[Module::RFSWITCH_MAX_PINS] = { RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC };
const Module::RfSwitchMode_t femTable[] = {
    { Module::MODE_IDLE, { HIGH, LOW } },
    { Module::MODE_RX,   { HIGH, LOW } },    // LNA
    { Module::MODE_TX,   { HIGH, HIGH } },   // PA
    END_OF_MODE_TABLE,
};
}

// The radio instance on the HSPI bus (boardBusesBegin()).
constexpr int PIN_LORA_SCK = 9, PIN_LORA_MISO = 11, PIN_LORA_MOSI = 10, PIN_LORA_NSS = 8;
SPIClass* hspi = new SPIClass(HSPI);
static BoardHal boardHal(*hspi);
BoardSX1262 radio(new Module(&boardHal, 8 /*NSS*/, 14 /*DIO1*/, 12 /*RST*/, 13 /*BUSY*/));

int16_t BoardSX1262::setOutputPower(int8_t power)
{
    return SX1262::setOutputPower(femChipPowerDbm(power, gBoard.fem), true);
}

int16_t BoardSX1262::startReceive()
{
    // register 0x08AC: 0x96 boosted / 0x94 power saving (reset value); one SPI write,
    // not kept over a reset, so no retention entry (persist = false). TODO 75.
    setRxBoostedGainMode(gCfg.rfRxBoost != 0, false);
    return SX1262::startReceive();
}

int16_t BoardSX1262::retuneInReceive(uint32_t w)
{
    const uint8_t b[4] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w };
    return writeRegister(0x088B, b, 4);
}

void BoardSX1262::writeIqMuxBlind(uint8_t value)
{
    const uint8_t b[4] = { 0x0D, 0x05, 0x87, value };   // WriteRegister, address 0x0587
    hspi->beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    ::digitalWrite(PIN_LORA_NSS, LOW);
    for (uint8_t x : b) hspi->transfer(x);
    ::digitalWrite(PIN_LORA_NSS, HIGH);
    hspi->endTransaction();
    delayMicroseconds(60);
}

int16_t BoardSX1262::sleep()
{
    int16_t state = SX1262::sleep();
    femSleep();
    return state;
}

bool femRxBypass(bool on)
{
    if (gBoard.fem != FEM_KCT8103L || femAsleep) return false;
    digitalWrite(PIN_KCT8103L_CTX, on ? HIGH : LOW);
    return true;
}

void boardDetectHardware()
{
    uint32_t size = 0;
    if (esp_flash_get_physical_size(esp_flash_default_chip, &size) != ESP_OK) size = 0;
    if (!size) size = ESP.getFlashChipSize();   // JEDEC ID read by the ROM
    gBoard.flashBytes = size;
    gBoard.psramCap   = (int)((REG_READ(EFUSE_RD_MAC_SPI_SYS_4_REG) >> 3) & 3);   // BLK1 bit 131
}

void boardLog()
{
    dbgSerial.printf("Board: flash %lu MB, PSRAM cap %d -> %s\n", (unsigned long)(gBoard.flashBytes >> 20), gBoard.psramCap,
                     boardSupported() ? "Heltec V4" : boardIsR8() ? "Heltec V4-R8 (ESP32-S3R8) - NOT supported"
                                                                 : "no Heltec V4 (a V3 needs firmware 3.x) - NOT supported");
}

void femInit()
{
    gpio_hold_dis((gpio_num_t)PIN_VFEM);
    gpio_hold_dis((gpio_num_t)PIN_FEM_CSD);
    pinMode(PIN_VFEM, OUTPUT);
    digitalWrite(PIN_VFEM, HIGH);
    vfemOn = true;
    delay(1);
    pinMode(PIN_FEM_CSD, INPUT);
    delay(1);
    gBoard.fem = digitalRead(PIN_FEM_CSD) == HIGH ? FEM_KCT8103L : FEM_GC1109;
    femCtrlPin = gBoard.fem == FEM_KCT8103L ? PIN_KCT8103L_CTX : PIN_GC1109_CPS;
    gpio_hold_dis((gpio_num_t)femCtrlPin);
    pinMode(PIN_FEM_CSD, OUTPUT);
    digitalWrite(PIN_FEM_CSD, HIGH);
    pinMode(femCtrlPin, OUTPUT);
    digitalWrite(femCtrlPin, LOW);
    if (gBoard.fem == FEM_KCT8103L) delay(VFEM_SETTLE_MS);
    femPins[0] = PIN_FEM_CSD;
    femPins[1] = (uint32_t)femCtrlPin;
    radio.setRfSwitchTable(femPins, femTable);
    dbgSerial.printf("Heltec V4 RF front end: %s (V4.%d), VFEM GPIO7, CSD GPIO2, %s GPIO%d\n", femName(gBoard.fem),
                     gBoard.fem == FEM_KCT8103L ? 3 : 2, gBoard.fem == FEM_KCT8103L ? "CTX" : "CPS", femCtrlPin);
}

// ---- board peripherals (formerly ropg/Heltec_ESP32_LoRa_v3) ----
namespace {
constexpr int PIN_VEXT = 36, PIN_OLED_SDA = 17, PIN_OLED_SCL = 18, PIN_OLED_RST = 21;
}

SSD1306Wire display(0x3c, PIN_OLED_SDA, PIN_OLED_SCL, GEOMETRY_128_64);

void boardVext(bool on)
{
    if (on) {
        pinMode(PIN_VEXT, OUTPUT);
        digitalWrite(PIN_VEXT, LOW);
    } else {
        pinMode(PIN_VEXT, INPUT);   // pulled up on the board: rail off
    }
}

void boardBusesBegin()
{
    hspi->begin(PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI, PIN_LORA_NSS);
    // OLED reset pulse (Vext must already be on)
    pinMode(PIN_OLED_RST, OUTPUT);
    digitalWrite(PIN_OLED_RST, HIGH);
    delay(1);
    digitalWrite(PIN_OLED_RST, LOW);
    delay(20);
    digitalWrite(PIN_OLED_RST, HIGH);
    display.init();
    display.setContrast(255);   // the orientation (Settings -> Display) is applied by main.cpp after display.init() there
}

// The S3's sensor is most accurate in the middle of a measuring range: start
// with the coldest range (the die warms up while awake) and move up while the
// reading is above the range's accurate part.
float boardCpuTemperature()
{
    static const struct { int lo, hi, cutoff; } RANGES[] = {
        { -40, 20, -30 }, { -30, 50, -10 }, { -10, 80, 80 }, { 20, 100, 100 }, { 50, 125, 1000 },
    };
    float c = NAN;
    for (const auto& r : RANGES) {
        temperature_sensor_handle_t h = nullptr;
        temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(r.lo, r.hi);
        if (temperature_sensor_install(&cfg, &h) != ESP_OK) return NAN;
        float v = NAN;
        const bool ok = temperature_sensor_enable(h) == ESP_OK
                     && temperature_sensor_get_celsius(h, &v) == ESP_OK;
        temperature_sensor_disable(h);
        temperature_sensor_uninstall(h);
        if (!ok) return NAN;
        c = v;
        if (c <= r.cutoff) break;
    }
    return c;
}
