// The corrections of the value table that come from the old calibration (calibration.h): the 4.0.x lists and box, and the station rows' parts set
// by the parameters 59 - 63. Needs the value table (value_meta.cpp) and the sensor table; calibration.cpp itself only reads the corrections.
#include "calibration.h"
#include "globals.h"
#include "value_meta.h"
#include "lsensors.h"
#include "sources.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- 4.0.x -> corrections of the value table (value_meta.h) ----
namespace {
void setIfFree(ValueMetaTable& t, const char* iid, const char* key, float f, float o)
{
    if (f == 1.0f && o == 0.0f) return;
    const int i = vmFind(t, iid, key);
    if (i >= 0 && (t.e[i].corrF != 1.0f || t.e[i].corrO != 0.0f)) return;   // already decided: not overwritten
    vmSetCorr(t, iid, key, f, o);
}
}

int calMigrateRfList(char* list, size_t len)
{
    char out[RF_CAL_LIST_LEN] = "";
    size_t n = 0;
    int set = 0;
    for (const char* p = list; p && *p;) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        char* end = nullptr;
        const unsigned long id = strtoul(p, &end, 16);
        if (end == p) break;
        RfCal c;
        rfCalGet(p, (uint32_t)id, c);
        while (*p && *p != ',') p++;
        const bool gains = c.t10 || c.h10 || c.rain != 1000 || c.wind != 1000 || c.uv != 1000 || c.lux != 1000 || c.wh40;
        if (gains) {
            LogicalSensor e;
            if (lsGetBySourceId((uint32_t)id, e)) {   // a ★ sensor has values to correct; a received-only one has none
                const float rain = c.rain / 1000.0f * (c.wh40 ? 1.016f : 1.0f), wind = c.wind / 1000.0f;
                vmEdit([&](ValueMetaTable& t) {
                    setIfFree(t, e.internalId, "temp", 1.0f, c.t10 / 10.0f);
                    setIfFree(t, e.internalId, "hum", 1.0f, c.h10 / 10.0f);
                    setIfFree(t, e.internalId, "rain", rain, 0.0f);
                    setIfFree(t, e.internalId, "wind", wind, 0.0f);
                    setIfFree(t, e.internalId, "gust", wind, 0.0f);
                    setIfFree(t, e.internalId, "uv", c.uv / 1000.0f, 0.0f);
                    setIfFree(t, e.internalId, "lux", c.lux / 1000.0f, 0.0f);
                });
                set++;
            }
        }
        if (!c.wn20 && c.ad0 == c.ad100) continue;   // nothing left of this entry
        const int k = c.ad0 != c.ad100
                      ? snprintf(out + n, sizeof(out) - n, "%s%lX:0:0:1000:1000:1000:1000:%d:%u:%u", n ? "," : "", id, c.wn20 ? 1 : 0, c.ad0, c.ad100)
                      : snprintf(out + n, sizeof(out) - n, "%s%lX:0:0:1000:1000:1000:1000:%d", n ? "," : "", id, c.wn20 ? 1 : 0);
        if (k < 0 || (size_t)k >= sizeof(out) - n) break;
        n += (size_t)k;
    }
    if (n >= len) return set;
    memcpy(list, out, n + 1);
    return set;
}

void calMigrateStationBox()
{
    const float dT = gCfg.calTempDc / 10.0f, dH = gCfg.calHumDpct / 10.0f, dP = gCfg.calPressDhpa / 10.0f,
                rain = gCfg.calRainPermil / 1000.0f, wind = gCfg.calWindPermil / 1000.0f;
    vmEdit([&](ValueMetaTable& t) {
        setIfFree(t, VM_STATION, "temp", 1.0f, dT);
        setIfFree(t, VM_STATION, "hum", 1.0f, dH);
        setIfFree(t, VM_STATION, "press", 1.0f, dP);
        setIfFree(t, VM_STATION, "rain.delta", rain, 0.0f);
        setIfFree(t, VM_STATION, "wind", wind, 0.0f);
        setIfFree(t, VM_STATION, "gust", wind, 0.0f);
    });
    gCfg.calTempDc = 0; gCfg.calHumDpct = 0; gCfg.calPressDhpa = 0; gCfg.calRainPermil = 1000; gCfg.calWindPermil = 1000;
}

namespace {
const char* const STATION_CORR_KEYS[] = { "temp", "hum", "press", "wind", "gust", "rain.delta" };
}

int calMoveStationCorr()
{
    int moved = 0;
    bool any = false;   // the usual case: nothing to move, no source lookup
    for (const char* key : STATION_CORR_KEYS) { float f, o; vmGetCorr(VM_STATION, key, f, o); if (f != 1.0f || o != 0.0f) any = true; }
    if (!any) return 0;
    char windIid[LS_INTERNAL_ID_LEN + 1] = "", windKey[VP_KEY_LEN] = "";
    srcStationValueRef("wind", windIid, windKey);
    for (const char* key : STATION_CORR_KEYS) {
        float fs, os;
        vmGetCorr(VM_STATION, key, fs, os);
        if (fs == 1.0f && os == 0.0f) continue;
        char iid[LS_INTERNAL_ID_LEN + 1], vk[VP_KEY_LEN];
        if (!srcStationValueRef(key, iid, vk)) continue;   // the source is not known yet: next time
        // the gust without a value of its own is the wind speed: that one carries the wind's correction already
        const bool sameAsWind = !strcmp(key, "gust") && !strcmp(iid, windIid) && !strcmp(vk, windKey);
        const bool counter = !strcmp(key, "rain.delta");
        vmEdit([&](ValueMetaTable& t) {
            if (!sameAsWind) {
                const int i = vmFind(t, iid, vk);
                float f = i >= 0 ? t.e[i].corrF : 1.0f, o = i >= 0 ? t.e[i].corrO : 0.0f;
                calCompose(fs, os, f, o, counter);
                vmSetCorr(t, iid, vk, f, o);
            }
            vmSetCorr(t, VM_STATION, key, 1.0f, 0.0f);
        });
        moved++;
    }
    return moved;
}

bool calSetStation(const char* key, bool factor, float v)
{
    if (!strcmp(key, "rain")) key = "rain.delta";
    char iid[LS_INTERNAL_ID_LEN + 1], vk[VP_KEY_LEN];
    if (!srcStationValueRef(key, iid, vk)) return false;
    bool ok = false;
    vmEdit([&](ValueMetaTable& t) {
        const int i = vmFind(t, iid, vk);
        const float f = i >= 0 ? t.e[i].corrF : 1.0f, o = i >= 0 ? t.e[i].corrO : 0.0f;
        ok = vmSetCorr(t, iid, vk, factor ? v : f, factor ? o : v);
    });
    return ok;
}
