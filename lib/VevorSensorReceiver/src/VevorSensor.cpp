#include "VevorSensor.h"

SX1262* VevorSensor::radio = nullptr;
volatile bool VevorSensor::received = false;
volatile uint32_t VevorSensor::irqMs = 0;
uint32_t VevorSensor::readDelayMs = 0;

#if defined(ESP32)
void IRAM_ATTR VevorSensor::onPacket() { irqMs = millis(); received = true; }
#else
void VevorSensor::onPacket() { irqMs = millis(); received = true; }
#endif

int16_t VevorSensor::startReceive(const RxConfig& cfg)
{
    if (!radio) return RADIOLIB_ERR_NULL_POINTER;
    ConfigFSK_t c;
    c.frequency          = cfg.frequencyMhz;
    c.bitRate            = VEVOR_BITRATE_KBPS;
    c.frequencyDeviation = VEVOR_DEVIATION_KHZ;   // TX only (virtual sensor)
    c.receiverBandwidth  = cfg.bandwidthKhz;
    c.power              = 10;
    c.preambleLength     = 16;                    // detector length; the sensor sends AA AA AA
    int16_t st = radio->beginFSK(c);
    if (st == RADIOLIB_ERR_NONE) st = radio->fixedPacketLengthMode(VEVOR_FRAME_LEN);
    if (st == RADIOLIB_ERR_NONE) st = radio->setCRC(0);   // 8-bit sum + counter checked in software
    uint8_t sync[sizeof(VEVOR_SYNC)];
    for (size_t i = 0; i < sizeof(sync); i++) sync[i] = VEVOR_SYNC[i];
    if (st == RADIOLIB_ERR_NONE) st = radio->setSyncWord(sync, sizeof(sync));
    if (st != RADIOLIB_ERR_NONE) return st;
    received = false;
    radio->setPacketReceivedAction(onPacket);
    return radio->startReceive();
}

bool VevorSensor::getRaw(uint8_t* buf, float& rssi)
{
    if (!radio || !received) return false;
    received = false;
    readDelayMs = millis() - irqMs;
    int16_t st = radio->readData(buf, VEVOR_FRAME_LEN);
    rssi = radio->getRSSI();
    radio->startReceive();
    return st == RADIOLIB_ERR_NONE;
}
