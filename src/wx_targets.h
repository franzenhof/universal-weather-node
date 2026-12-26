#pragma once
// The weather networks' "configured enough to upload" rule, one place for every user of it: the uploader
// (wx_upload.cpp targetConfig), the settings overview (web_api.cpp) and /api/info. Host-tested (test/firmware_wxtargets.cpp).
#include "config.h"

// The networks in upload order (= wx_upload.cpp's targets[], out_status.h's OUT_WX_FIRST.. slots).
enum WxTarget : uint8_t { WXT_AWEKAS = 0, WXT_WU, WXT_WCLOUD, WXT_WNETPRO, WXT_WINDY, WXT_OSEM, WXT_WOW, WXT_CWOP, WXT_HWA, WXT_COUNT };

// Everything the network needs is entered (WOW: site and PIN; CWOP: call sign and the position; openSenseMap: box and
// sensor IDs) and Wi-Fi is on.
inline bool wxTargetEnabled(const Config& c, int t)
{
    if (!c.wifiEn) return false;
    switch (t) {
        case WXT_AWEKAS:  return c.awekasUser[0];
        case WXT_WU:      return c.wuStationId[0];
        case WXT_WCLOUD:  return c.wcloudId[0];
        case WXT_WNETPRO: return c.wnetproId[0];
        case WXT_WINDY:   return c.windyId[0];
        case WXT_OSEM:    return c.osemBoxId[0] && c.osemSensors[0];
        case WXT_WOW:     return c.wowSiteId[0] && c.wowPin[0];
        case WXT_CWOP:    return c.cwopCall[0] && c.latitude[0] && c.longitude[0];
        case WXT_HWA:     return c.hwaId[0];
        default:          return false;
    }
}

inline int wxEnabledCount(const Config& c)
{
    int n = 0;
    for (int t = 0; t < WXT_COUNT; t++) n += wxTargetEnabled(c, t);
    return n;
}
