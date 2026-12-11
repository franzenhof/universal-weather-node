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
// No transmitting in the US band: the Fine Offset sensors are certified under
// FCC Part 15.249 (50 mV/m at 3 m, about -1 dBm EIRP); the V4's front end adds
// 11-13 dB, so even the SX1262's minimum (-9 dBm) radiates about +4..6 dBm EIRP.
//
// Header only: host tests (test/firmware_rf_band.cpp).
#include <string.h>
#include "config.h"

constexpr int RF_BAND_EU868 = 0;
constexpr int RF_BAND_US915 = 1;

inline bool rfBandValid(int band) { return band == RF_BAND_EU868 || band == RF_BAND_US915; }
inline bool rfBandUs(int band) { return band == RF_BAND_US915; }

// Protocols the band can receive (RF_PROTO_* bit mask).
inline int rfBandProtos(int band) { return rfBandUs(band) ? RF_PROTO_ALL & ~RF_PROTO_BRESSER : RF_PROTO_ALL; }

// A wireless sensor type (gCfg.rfProto / parameter 50) the band offers: in the
// US band everything without Bresser (Auto searches Fine Offset and IT+).
inline bool rfBandProtoAllowed(int band, int proto)
{
    if (!rfProtoValid(proto)) return false;
    if (!rfBandUs(band) || proto == RF_PROTO_AUTO || proto == RF_PROTO_DAVIS) return true;
    return !(proto & RF_PROTO_BRESSER);
}

// The stored type if the band offers it, else Auto (searches in the band).
inline int rfBandProto(int band, int proto) { return rfBandProtoAllowed(band, proto) ? proto : RF_PROTO_AUTO; }

// Fine Offset receive frequency (MHz) and filter (kHz) of the band; in the EU
// band the IT+ shared phase keeps its own values (rf_sensors.cpp).
inline float rfBandFoFreqMhz(int band) { return rfBandUs(band) ? 915.0f : 868.3f; }
inline float rfBandFoBwKhz(int band) { return rfBandUs(band) ? 312.0f : 234.3f; }
// IT+ alone, and IT+ 17.241 kbit/s shared with Fine Offset (312 kHz filter).
inline float rfBandItFreqMhz(int band)     { return rfBandUs(band) ? 914.96f : 868.26f; }
inline float rfBandSharedFreqMhz(int band) { return rfBandUs(band) ? 914.98f : 868.28f; }

// Virtual sensors may transmit (EU 868 MHz only, see above).
inline bool rfBandTxAllowed(int band) { return !rfBandUs(band); }

// Davis channels in the hop sequence (DavisHopper's band tables): raw capture channel 0..n-1
inline int rfBandDavisChannels(int band) { return rfBandUs(band) ? 51 : 5; }
inline const char* rfBandName(int band) { return rfBandUs(band) ? "US 915 MHz" : "EU 868 MHz"; }
inline int rfBandMhz(int band) { return rfBandUs(band) ? 915 : 868; }

// LoRaWAN region the region question of the setup wizard sets as well, while
// LoRaWAN is off and still on the other band's default ("" = leave it).
inline const char* rfBandLoraRegionFor(int band, const char* current, bool loraOn)
{
    if (loraOn || !current) return "";
    if (rfBandUs(band) && !strcmp(current, "EU868")) return "US915";
    if (!rfBandUs(band) && !strcmp(current, "US915")) return "EU868";
    return "";
}
