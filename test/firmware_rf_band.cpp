// Radio band of the wireless sensors (src/rf_band.h): EU 868 MHz unchanged,
// US 915 MHz = Fine Offset, IT+ and Davis (no Bresser), receive only; AU 921 MHz = Davis only,
// receive only (experimental); parameter 68 and the stored
// settings keep the type inside what the band offers.
#include "rf_band.h"
#include "params.h"
#include "globals.h"
#include "rf_sensors.h"
#include <cassert>
#include <cstring>

int main()
{
    // ---- the table ----
    assert(rfBandValid(RF_BAND_EU868) && rfBandValid(RF_BAND_US915) && rfBandValid(RF_BAND_AU921) && !rfBandValid(3) && !rfBandValid(-1));
    assert(rfBandFoFreqMhz(RF_BAND_EU868) == 868.35f && rfBandFoBwKhz(RF_BAND_EU868) == 234.3f);   // EU unchanged
    assert(rfBandFoFreqMhz(RF_BAND_US915) == 915.0f && rfBandFoBwKhz(RF_BAND_US915) == 312.0f);   // FCC WA5WH31B
    assert(rfBandMhz(RF_BAND_EU868) == 868 && rfBandMhz(RF_BAND_US915) == 915 && rfBandMhz(RF_BAND_AU921) == 921);
    assert(!strcmp(rfBandName(RF_BAND_AU921), "AU 921 MHz") && rfBandDavisChannels(RF_BAND_AU921) == 51 && rfBandDavisChannels(RF_BAND_EU868) == 5);
    assert(rfBandTxAllowed(RF_BAND_EU868) && !rfBandTxAllowed(RF_BAND_US915) && !rfBandTxAllowed(RF_BAND_AU921));
    assert(rfBandProtos(RF_BAND_AU921) == 0 && rfBandAu(RF_BAND_AU921) && !rfBandUs(RF_BAND_AU921));
    assert(rfBandProtos(RF_BAND_EU868) == RF_PROTO_RADIO && rfBandProtos(RF_BAND_US915) == (RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9 | RF_PROTO_FINEOFFSET | RF_PROTO_VEVOR));
    // VEVOR: EU 868.15 MHz / 467 kHz (867.92-868.38: both public reports and the emulation's 868.35 MHz), US 915.0 MHz / 312 kHz
    assert(rfBandVevorFreqMhz(RF_BAND_EU868) == 868.15f && rfBandVevorBwKhz(RF_BAND_EU868) == 467.0f);
    assert(rfBandVevorFreqMhz(RF_BAND_EU868) - rfBandVevorBwKhz(RF_BAND_EU868) / 2000 < 867.98f - 0.05f);
    assert(rfBandVevorFreqMhz(RF_BAND_EU868) + rfBandVevorBwKhz(RF_BAND_EU868) / 2000 > 868.35f + 0.02f);
    assert(rfBandVevorFreqMhz(RF_BAND_US915) == 915.0f && rfBandVevorBwKhz(RF_BAND_US915) == 312.0f);
    assert(rfBandProtoAllowed(RF_BAND_EU868, RF_PROTO_VEVOR) && rfBandProtoAllowed(RF_BAND_US915, RF_PROTO_VEVOR | RF_PROTO_FINEOFFSET));
    assert(!rfBandProtoAllowed(RF_BAND_AU921, RF_PROTO_VEVOR) && !rfBandProtoAllowed(RF_BAND_US915, RF_PROTO_VEVOR | RF_PROTO_BRESSER));
    assert(rfBandItFreqMhz(RF_BAND_EU868) == 868.26f && rfBandSharedFreqMhz(RF_BAND_EU868) == 868.28f);   // EU unchanged
    assert(rfBandItFreqMhz(RF_BAND_US915) == 914.96f && rfBandSharedFreqMhz(RF_BAND_US915) == 914.98f);
    // the shared phase's 312 kHz filter holds Fine Offset's 915.0 MHz in both bands
    for (int b : { RF_BAND_EU868, RF_BAND_US915 }) {
        const float lo = rfBandSharedFreqMhz(b) - 0.156f, hi = rfBandSharedFreqMhz(b) + 0.156f;
        assert(lo < rfBandFoFreqMhz(b) - 0.05f && rfBandFoFreqMhz(b) + 0.05f < hi);           // +-50 kHz deviation inside
        assert(lo < rfBandItFreqMhz(b) - 0.05f && rfBandItFreqMhz(b) + 0.05f < hi);
    }

    // ---- types per band ----
    for (int p : { RF_PROTO_AUTO, RF_PROTO_DAVIS, RF_PROTO_BRESSER, RF_PROTO_ALL, RF_PROTO_FINEOFFSET, RF_PROTO_ITPLUS9 })
        assert(rfBandProtoAllowed(RF_BAND_EU868, p) && rfBandProto(RF_BAND_EU868, p) == p);
    for (int p : { RF_PROTO_AUTO, RF_PROTO_FINEOFFSET, RF_PROTO_DAVIS, RF_PROTO_ITPLUS17, RF_PROTO_ITPLUS9,
                   RF_PROTO_ITPLUS17 | RF_PROTO_FINEOFFSET, RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9 | RF_PROTO_FINEOFFSET })
        assert(rfBandProtoAllowed(RF_BAND_US915, p) && rfBandProto(RF_BAND_US915, p) == p);
    for (int p : { RF_PROTO_BRESSER, RF_PROTO_ALL, RF_PROTO_BRESSER | RF_PROTO_FINEOFFSET, RF_PROTO_BRESSER | RF_PROTO_ITPLUS17 })
        assert(!rfBandProtoAllowed(RF_BAND_US915, p) && rfBandProto(RF_BAND_US915, p) == RF_PROTO_AUTO);
    assert(!rfBandProtoAllowed(RF_BAND_EU868, 0) && !rfBandProtoAllowed(RF_BAND_US915, 99));
    // AU: Davis only, everything else (Auto included) becomes Davis
    assert(rfBandProtoAllowed(RF_BAND_AU921, RF_PROTO_DAVIS) && rfBandProto(RF_BAND_AU921, RF_PROTO_DAVIS) == RF_PROTO_DAVIS);
    for (int p : { RF_PROTO_AUTO, RF_PROTO_FINEOFFSET, RF_PROTO_BRESSER, RF_PROTO_ALL, RF_PROTO_ITPLUS17 })
        assert(!rfBandProtoAllowed(RF_BAND_AU921, p) && rfBandProto(RF_BAND_AU921, p) == RF_PROTO_DAVIS);

    // ---- LoRaWAN region set by the wizard's region question ----
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_US915, "EU868", false), "US915"));
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_EU868, "US915", false), "EU868"));
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_US915, "EU868", true), ""));    // LoRaWAN on: never
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_US915, "AU915", false), "US915"));   // AU915 is the AU band's default now
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_AU921, "EU868", false), "AU915"));
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_AU921, "US915", false), "AU915"));
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_AU921, "AU915", false), ""));
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_EU868, "AS923", false), ""));   // a region of no band, chosen by hand: kept
    assert(!strcmp(rfBandLoraRegionFor(RF_BAND_EU868, "EU868", false), ""));

    // ---- parameter 68 / 50 ----
    gCfg = Config{};
    assert(gCfg.rfBand == RF_BAND_EU868);                     // default: every existing node stays EU
    assert(applyParam(PARAM_RF_PROTO, RF_PROTO_BRESSER) && gCfg.rfProto == RF_PROTO_BRESSER);
    assert(applyParam(PARAM_RF_BAND, RF_BAND_US915) && gCfg.rfBand == RF_BAND_US915);
    assert(gCfg.rfProto == RF_PROTO_AUTO);                    // Bresser is not in the US band: Auto
    assert(!applyParam(PARAM_RF_PROTO, RF_PROTO_BRESSER) && gCfg.rfProto == RF_PROTO_AUTO);
    assert(applyParam(PARAM_RF_PROTO, RF_PROTO_DAVIS) && gCfg.rfProto == RF_PROTO_DAVIS);   // Davis US: 51 channels
    assert(applyParam(PARAM_RF_PROTO, RF_PROTO_ITPLUS9) && gCfg.rfProto == RF_PROTO_ITPLUS9);
    assert(applyParam(PARAM_RF_PROTO, RF_PROTO_FINEOFFSET) && gCfg.rfProto == RF_PROTO_FINEOFFSET);
    assert(!applyParam(PARAM_RF_BAND, 3) && gCfg.rfBand == RF_BAND_US915);
    assert(applyParam(PARAM_RF_BAND, RF_BAND_AU921) && gCfg.rfBand == RF_BAND_AU921 && gCfg.rfProto == RF_PROTO_DAVIS);   // AU: Davis
    assert(!applyParam(PARAM_RF_PROTO, RF_PROTO_AUTO) && !applyParam(PARAM_RF_PROTO, RF_PROTO_FINEOFFSET) && gCfg.rfProto == RF_PROTO_DAVIS);
    assert(applyParam(PARAM_RF_BAND, RF_BAND_US915) && applyParam(PARAM_RF_PROTO, RF_PROTO_FINEOFFSET));
    assert(applyParam(PARAM_RF_BAND, RF_BAND_EU868) && gCfg.rfProto == RF_PROTO_FINEOFFSET);   // kept back in the EU
    // RX boost (TODO 75): 0 / 1 only, default off
    assert(gCfg.rfRxBoost == 0 && applyParam(PARAM_RF_RX_BOOST, 1) && gCfg.rfRxBoost == 1);
    assert(!applyParam(PARAM_RF_RX_BOOST, 2) && gCfg.rfRxBoost == 1 && applyParam(PARAM_RF_RX_BOOST, 0) && gCfg.rfRxBoost == 0);
    assert(applyParam(PARAM_RF_PROTO, RF_PROTO_DAVIS));

    // ---- stored settings (sanitizeConfig) ----
    Config c;
    c.rfBand = RF_BAND_US915; c.rfProto = RF_PROTO_BRESSER;
    sanitizeConfig(c);
    assert(c.rfBand == RF_BAND_US915 && c.rfProto == RF_PROTO_AUTO);
    c.rfProto = RF_PROTO_DAVIS;
    sanitizeConfig(c);
    assert(c.rfProto == RF_PROTO_DAVIS);
    c.rfBand = RF_BAND_AU921; c.rfProto = RF_PROTO_AUTO;
    sanitizeConfig(c);
    assert(c.rfBand == RF_BAND_AU921 && c.rfProto == RF_PROTO_DAVIS);
    c.rfBand = 7; c.rfProto = RF_PROTO_DAVIS;
    sanitizeConfig(c);
    assert(c.rfBand == RF_BAND_EU868 && c.rfProto == RF_PROTO_DAVIS);
    return 0;
}
