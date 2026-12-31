#pragma once
// Radio band of the wireless sensors (gCfg.rfBand, NVS "rfband", parameter 68).
//
// EU 868 MHz: every receiver (Bresser, TFA / LaCrosse IT+, Fine Offset, Davis)
// and the virtual sensors, as before; the default, so every existing node
// stays on it.
// US 915 MHz, receive only:
//  - Fine Offset (Ecowitt / Ambient Weather / Froggit): frequency from the FCC
//    test report of the WH31B (FCC ID WA5WH31B, report ATE20180870): one
//    channel, FSK, fundamental measured at 915.000 MHz; frame format and bit
//    rate as in the EU (rtl_433, read for the protocol only: sync 2D D4,
//    56-58 us per bit). The 312 kHz filter (914.84-915.16 MHz) leaves room
//    for the sensors' tolerance.
//  - La Crosse IT+ US (TX29U-IT, TX37U-IT ...): the same IT+ frames and bit
//    times as the EU TX29-IT / TX35 (rtl_433 decodes them with its TX29-IT
//    decoder at 915 MHz; maintainer: "the same protocol"). Nominal 915 MHz;
//    the EU sensors were measured 0-80 kHz below their nominal 868.3 MHz, so
//    the same offset is assumed: IT+ alone 914.96 MHz, shared with Fine
//    Offset 914.98 MHz / 312 kHz (as 868.26 / 868.28 in the EU). Not
//    confirmed with a US sensor yet.
//  - Davis Vantage Pro2 / Vue US: 51 hop channels 902.4-927.5 MHz
//    (DavisHopper.cpp, DAVIS_BAND_US), same packets as in the EU.
// Not offered in the US band: Bresser (other protocol in the US).
// AU 921 MHz (Australia, "Davis band 2" 918-926 MHz), receive only (confirmed with an Australian Vantage Pro2, December 2026):
//  - Davis Vantage Pro2 / Vue AU only: 51 hop channels (DavisHopper.cpp, DAVIS_BAND_AU,
//    kobuki/VPTools table). Not yet confirmed with an AU station by this firmware.
//  - No other receiver: Ecowitt / Bresser / TFA sold in Australia use 433 MHz, which the
//    V4's front end (863-928 MHz) cannot receive; so the band offers Davis only, no Auto.
// No transmitting in the US band: the Fine Offset sensors are certified under
// FCC Part 15.249 (50 mV/m at 3 m, about -1 dBm EIRP); the V4's front end adds
// 11-13 dB, so even the SX1262's minimum (-9 dBm) radiates about +4..6 dBm EIRP.
//
// Header only: host tests (test/firmware_rf_band.cpp).
#include <string.h>
#include "config.h"

constexpr int RF_BAND_EU868 = 0;
constexpr int RF_BAND_US915 = 1;
constexpr int RF_BAND_AU921 = 2;   // Davis only
constexpr int RF_BAND_COUNT = 3;   // bands 0 .. RF_BAND_COUNT - 1 (the settings page's type filter)

inline bool rfBandValid(int band) { return band >= 0 && band < RF_BAND_COUNT; }
inline bool rfBandUs(int band) { return band == RF_BAND_US915; }
inline bool rfBandAu(int band) { return band == RF_BAND_AU921; }

// Protocols the band can receive (RF_PROTO_* bit mask).
inline int rfBandProtos(int band) { return rfBandAu(band) ? 0 : rfBandUs(band) ? RF_PROTO_RADIO & ~RF_PROTO_BRESSER : RF_PROTO_RADIO; }   // AU: Davis only (its own receiver)

// A wireless sensor type (gCfg.rfProto / parameter 50) the band offers: in the
// US band everything without Bresser (Auto searches Fine Offset and IT+).
inline bool rfBandProtoAllowed(int band, int proto)
{
    if (!rfProtoValid(proto)) return false;
    if (rfBandAu(band)) return proto == RF_PROTO_DAVIS;   // AU: Davis only (no Auto: nothing else to search for)
    if (!rfBandUs(band) || proto == RF_PROTO_AUTO || proto == RF_PROTO_DAVIS) return true;
    return !(proto & RF_PROTO_BRESSER);
}

// The stored type if the band offers it, else Auto (searches in the band); AU: Davis.
inline int rfBandProto(int band, int proto) { return rfBandProtoAllowed(band, proto) ? proto : rfBandAu(band) ? RF_PROTO_DAVIS : RF_PROTO_AUTO; }

// Fine Offset receive frequency (MHz) and filter (kHz) of the band; in the EU
// band the IT+ shared phase keeps its own values (rf_sensors.cpp).
// (AU: no Fine Offset / IT+ receiver runs; the US values keep the radio inside the V4's range.)
// EU 868.35 MHz: the Ecowitt sensors' nominal carrier, measured 868.344-868.346 MHz (WH31, WH57, WH65, forum
// tester's frequency probe, 2026-12-27), so a sensor sits in the middle of the 234 kHz filter (868.233-868.467 MHz)
// with room for both crystals; up to 4.2.3 868.3 MHz, which left a sensor at 868.345 MHz +-35 kHz 37 kHz from the edge.
inline float rfBandFoFreqMhz(int band) { return band != RF_BAND_EU868 ? 915.0f : 868.35f; }
inline float rfBandFoBwKhz(int band) { return band != RF_BAND_EU868 ? 312.0f : 234.3f; }
// IT+ alone, and IT+ 17.241 kbit/s shared with Fine Offset (312 kHz filter).
inline float rfBandItFreqMhz(int band)     { return band != RF_BAND_EU868 ? 914.96f : 868.26f; }
inline float rfBandSharedFreqMhz(int band) { return band != RF_BAND_EU868 ? 914.98f : 868.28f; }

// VEVOR 7-in-1, not measured with a real unit yet. US YT60234: 915.0 MHz (one unit measured at 915.031 MHz), 312 kHz.
// EU: the public reports disagree - the ESPHome component sets 868.35 MHz, while an EU unit in rtl_433 issue #3588 decoded
// only with the receiver tuned to 867.98 MHz (+-125 kHz around it); units were also seen up to 70 kHz off their nominal
// frequency. So the EU window is wide: 868.15 MHz with 467 kHz (867.92-868.38 MHz), about 3 dB less sensitive than 234 kHz.
// To be narrowed once real units were measured.
inline float rfBandVevorFreqMhz(int band) { return band != RF_BAND_EU868 ? 915.0f : 868.15f; }
inline float rfBandVevorBwKhz(int band)   { return band != RF_BAND_EU868 ? 312.0f : 467.0f; }

// Virtual sensors may transmit (EU 868 MHz only, see above).
inline bool rfBandTxAllowed(int band) { return band == RF_BAND_EU868; }

// Davis channels in the hop sequence (DavisHopper's band tables): raw capture channel 0..n-1
inline int rfBandDavisChannels(int band) { return band != RF_BAND_EU868 ? 51 : 5; }
inline const char* rfBandName(int band) { return rfBandAu(band) ? "AU 921 MHz" : rfBandUs(band) ? "US 915 MHz" : "EU 868 MHz"; }
inline int rfBandMhz(int band) { return rfBandAu(band) ? 921 : rfBandUs(band) ? 915 : 868; }

// LoRaWAN region the region question of the setup wizard sets as well, while
// LoRaWAN is off and still on the other band's default ("" = leave it).
inline const char* rfBandLoraRegionFor(int band, const char* current, bool loraOn)
{
    if (loraOn || !current) return "";
    const char* def = rfBandAu(band) ? "AU915" : rfBandUs(band) ? "US915" : "EU868";   // the band's own default
    const bool other = !strcmp(current, "EU868") || !strcmp(current, "US915") || !strcmp(current, "AU915");
    return other && strcmp(current, def) ? def : "";
}
