#pragma once
// The shared SX1262 (LoRaWAN + wireless sensors), defined in heltec_board.cpp
// so the Heltec V4's front-end module (heltec_board.h) can be handled for every
// user of the radio:
//  - RX/TX switching of the FEM: RadioLib's RF switch table (set by femInit()),
//    applied by RadioLib itself on every standby/RX/TX - LoRaWAN, Bresser,
//    IT+ and Fine Offset alike;
//  - TX power: setOutputPower() takes the wanted radiated power and sets the
//    SX1262 lower by the PA gain (femChipPowerDbm());
//  - sleep(): FEM shut down, re-enabled by the first RF switch write after
//    it (BoardHal).
// On a V3 all of this is a pass-through.
#include <RadioLib.h>   // the host fake (test/host/RadioLib.h) defines HOST_FAKE_RADIO

#ifndef HOST_FAKE_RADIO
class BoardSX1262 : public SX1262 {
public:
    explicit BoardSX1262(Module* mod) : SX1262(mod) {}
    using SX1262::setOutputPower;
    using SX1262::sleep;
    using SX1262::startReceive;
    int16_t setOutputPower(int8_t power) override;
    int16_t sleep() override;
    // RX boosted gain on / off (Config::rfRxBoost) before every receive start:
    // beginFSK() / begin() reset the chip and with it the gain register
    int16_t startReceive() override;
    // Retune while receiving, without leaving receive (the spectrum): the frequency word (rfSpecFrfWord()) straight into the
    // registers 0x088B-0x088E. Undocumented; sx1262-re (Jefferson Pimenta, MIT): level within 1 dB of a proper SetRx up to
    // 11 MHz from where receive was entered. Only within a few MHz of that (no image calibration, no band divider change).
    int16_t retuneInReceive(uint32_t frfWord);
    // Raw I/Q capture (rf_iq.h): register 0x0587 read the normal way, and written blindly - without waiting for BUSY and
    // without reading anything back, since BUSY carries a clock and MISO the signs while the I/Q output is on (2 MHz,
    // like SX1262-LS; the chip select by hand, no RadioLib transaction may run meanwhile).
    int16_t readIqMux(uint8_t& value) { return readRegister(0x0587, &value, 1); }
    void writeIqMuxBlind(uint8_t value);
};
#endif

extern BoardSX1262 radio;
