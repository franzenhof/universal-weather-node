#include "station_ref.h"
#include "board_table.h"
#include "value_meta.h"
#include "value_ref.h"
#include "computed.h"
#include "value_read.h"
#include "globals.h"
#include "net_sensor.h"
#include <memory>
#include <new>
#include <stdio.h>
#include <string.h>

// computed_run.cpp; weak default for the host tests without it
__attribute__((weak)) bool compStationCycleOk(int, int, const char*, char*, size_t) { return true; }
__attribute__((weak)) bool compDefinesKey(uint32_t, const char*) { return false; }

bool svWholeOffered(StationValue sv, uint32_t sourceId)
{
    const int ns = netSlotOfId(sourceId);
    if (ns >= 0) return gCfg.net[ns].format == NET_FMT_UWN || gCfg.net[ns].format == NET_FMT_TTN;
    if (compSlotOfId(sourceId) >= 0) {
        const char* key = svNaturalKey(sv);
        return key && compDefinesKey(sourceId, key);
    }
    return true;
}

const char* svName(StationValue sv)
{
    static const char* const n[SV_COUNT] = { "temp", "wind", "rain", "uv", "light", "press", "hum" };
    return sv < SV_COUNT ? n[sv] : "";
}

const char* svNaturalKey(StationValue sv)
{
    switch (sv) {
        case SV_TEMP:  return "temp";
        case SV_HUM:   return "hum";
        case SV_PRESS: return "press";
        case SV_LIGHT: return "lux";
        case SV_WIND:  return "wind";   // a radio sensor's own fields (rf_keys.cpp): its mean wind, gust and direction belong together
        case SV_RAIN:  return "rain";
        case SV_UV:    return "uv";
        default:       return nullptr;
    }
}

uint8_t svQuantity(StationValue sv)
{
    switch (sv) {
        case SV_TEMP:  return VQ_TEMPERATURE;
        case SV_HUM:   return VQ_HUMIDITY;
        case SV_PRESS: return VQ_PRESSURE;
        case SV_LIGHT: return VQ_ILLUMINANCE;
        case SV_WIND:  return VQ_WIND_SPEED;     // the speed; the gust and direction parts are Config::windPartRef
        case SV_RAIN:  return VQ_PRECIPITATION;  // a running counter (the station counts the increase)
        case SV_UV:    return VQ_UV_INDEX;
        default:       return VQ_NUMBER;
    }
}

namespace {
// Can this table entry feed the station value at all? A probe only the temperature, a PCB input only its own group,
// a chip anything it can deliver (a chip that does not simply has no value), a ★ / network / computed sensor anything.
bool entryServes(StationValue sv, const LogicalSensor& e)
{
    if (!lsIsBoard(e)) return true;
    const int bi = btIndexOfTableId(e.sourceId);
    if (bi < 0) return false;
    if (btIsProbe(bi)) return sv == SV_TEMP;
    if (btIsPcb(bi)) {
        const int k = btPcbOfIndex(bi);
        return (k == BT_PCB_ANEMOMETER && sv == SV_WIND) || (k == BT_PCB_RAINGAUGE && sv == SV_RAIN) || (k == BT_PCB_UVINPUT && sv == SV_UV);
    }
    return sv != SV_WIND && sv != SV_RAIN && sv != SV_UV;
}
}

bool svRefCheckForm(StationValue sv, const char* text)
{
    ValueRef r;
    if (sv >= SV_COUNT || !vrParse(text, r) || r.kind == VR_STATION || r.view[0]) return false;
    return true;
}

bool svRefCheck(StationValue sv, const char* text, SvWhy& why, char* path, size_t pathLen)
{
    why = SVW_OK;
    if (path && pathLen) path[0] = '\0';
    ValueRef r;
    if (sv >= SV_COUNT || !vrParse(text, r)) { why = SVW_FORM; return false; }
    if (r.kind == VR_OFF || r.kind == VR_AUTO) return true;
    if (r.kind == VR_STATION || r.view[0]) { why = SVW_FORBIDDEN; return false; }
    LogicalSensor s;
    if (!lsGetByInternalId(r.internalId, s)) { why = SVW_UNKNOWN; return false; }
    if (!entryServes(sv, s)) { why = SVW_WRONG_KIND; return false; }
    if (r.kind == VR_SENSOR) {   // a network sensor that delivers whatever its messages carry (JSON, plain): no natural values - the user names the value
        const int ns = netSlotOfId(s.sourceId);
        if (ns >= 0 && gCfg.net[ns].format != NET_FMT_UWN && gCfg.net[ns].format != NET_FMT_TTN) { why = SVW_CHOOSE_VALUES; return false; }
    }
    if (r.kind == VR_VALUE) {
        if (lsIsBoard(s) && !btFieldValid(btIndexOfTableId(s.sourceId), r.key)) { why = SVW_UNKNOWN; return false; }
        if (vmQuantity(r.internalId, r.key) != svQuantity(sv)) { why = SVW_QUANTITY; return false; }
    }
    // a computed value that reads station.* may feed the station unless that closes a cycle (computed.h compStationCycleOk)
    if (compSlotOfId(s.sourceId) >= 0 && !compStationCycleOk(sv, -1, text, path, pathLen)) { why = SVW_CYCLE; return false; }
    return true;
}

bool windPartFormOk(const char* text)
{
    if (!text[0]) return true;
    ValueRef r;
    return vrParse(text, r) && r.kind == VR_VALUE && !r.view[0];
}

bool windPartCheck(int part, const char* text, SvWhy& why, char* path, size_t pathLen)
{
    why = SVW_OK;
    if (path && pathLen) path[0] = '\0';
    if (part < 0 || part > 1 || !windPartFormOk(text)) { why = SVW_FORM; return false; }
    if (!text[0]) return true;
    ValueRef r;
    vrParse(text, r);
    LogicalSensor s;
    if (!lsGetByInternalId(r.internalId, s)) { why = SVW_UNKNOWN; return false; }
    if (lsIsBoard(s) && !btFieldValid(btIndexOfTableId(s.sourceId), r.key)) { why = SVW_UNKNOWN; return false; }
    if (vmQuantity(r.internalId, r.key) != (part == 0 ? (uint8_t)VQ_WIND_SPEED : (uint8_t)VQ_NUMBER)) { why = SVW_QUANTITY; return false; }
    if (compSlotOfId(s.sourceId) >= 0 && !compStationCycleOk((int)SV_WIND, part, text, path, pathLen)) { why = SVW_CYCLE; return false; }
    return true;
}

bool svBoardEntry(StationValue sv, const LogicalSensorTable& t, AirMask chips, char iid[LS_INTERNAL_ID_LEN + 1])
{
    int index = -1;
    switch (sv) {
        case SV_TEMP: case SV_HUM: { const int c = airThChip(chips);    if (c >= 0) index = btIndexOfChip(c); break; }
        case SV_PRESS:             { const int c = airPressChip(chips); if (c >= 0) index = btIndexOfChip(c); break; }
        case SV_LIGHT:             { const int c = airLightChip(chips); if (c >= 0) index = btIndexOfChip(c); break; }
        case SV_WIND: index = btIndexOfPcb(BT_PCB_ANEMOMETER); break;
        case SV_RAIN: index = btIndexOfPcb(BT_PCB_RAINGAUGE); break;
        case SV_UV:   index = btIndexOfPcb(BT_PCB_UVINPUT); break;
        default: break;
    }
    const int e = index >= 0 ? btFind(t, index) : -1;
    if (e < 0) return false;
    memcpy(iid, t[e].internalId, LS_INTERNAL_ID_LEN + 1);
    return true;
}

bool svRefFromOldSel(StationValue sv, int sel, const char* iid, const LogicalSensorTable& t, AirMask chips,
                     const char* tempRef, char out[SV_REF_LEN])
{
    out[0] = '\0';
    char id[LS_INTERNAL_ID_LEN + 1];
    if (sv >= SV_COUNT) return false;
    if (sel == 0) { strcpy(out, "auto"); return true; }
    if (sel == 34) return true;   // off
    if (sel == 1) {   // the board
        if (!svBoardEntry(sv, t, chips, id)) return false;
        snprintf(out, SV_REF_LEN, "@%s", id);
        return true;
    }
    if (sel >= 2 && sel <= 33) {   // wireless n: the bound sensor, else the n-th ★ entry
        // a bound sensor that is gone gives nothing (never another sensor's value); without a binding the n-th ★ entry
        const bool bound = iid && iid[0];
        const int e = bound ? lsFindByInternalId(t, iid) : lsMineAt(t, sel - 2);
        if (e < 0) return false;
        snprintf(out, SV_REF_LEN, "@%s", t[e].internalId);
        return true;
    }
    if (sel >= 35 && sel <= 37) {   // DS18B20 probe 1-3: temperature only
        const int e = sv == SV_TEMP ? btFind(t, btIndexOfProbe(sel - 35)) : -1;
        if (e < 0) return false;
        snprintf(out, SV_REF_LEN, "@%s.temp", t[e].internalId);
        return true;
    }
    if (sel == 38 && sv == SV_HUM) {   // "same as the temperature"
        ValueRef r;
        if (!tempRef || !vrParse(tempRef, r)) return false;
        if (r.kind == VR_AUTO || r.kind == VR_SENSOR) snprintf(out, SV_REF_LEN, "%s", tempRef);   // a probe's reference is a value form: no humidity, off
        return true;
    }
    return false;
}

SvHumHint svHumMismatch(const char* tempIid, const char* humIid, const LogicalSensorTable& t)
{
    SvHumHint h;
    if (!tempIid || !humIid || !tempIid[0] || !humIid[0] || !strcmp(tempIid, humIid)) return h;
    const int he = lsFindByInternalId(t, humIid), te = lsFindByInternalId(t, tempIid);
    if (he < 0 || te < 0 || compSlotOfId(t[he].sourceId) >= 0) return h;
    h.mismatch = true;
    if (lsIsBoard(t[he])) { strlcpy(h.humTempKey, "temp", sizeof(h.humTempKey)); return h; }   // a humidity chip also measures the temperature
    std::unique_ptr<char[][VP_KEY_LEN]> keys(new (std::nothrow) char[VP_PER_OWNER][VP_KEY_LEN]);   // 3 KB: not on the task stack
    const int n = keys ? vrdKeys(t[he].sourceId, keys.get(), VP_PER_OWNER) : 0;
    for (int i = 0; i < n; i++)
        if (vmQuantity(humIid, keys[i]) == VQ_TEMPERATURE) { strlcpy(h.humTempKey, keys[i], sizeof(h.humTempKey)); break; }
    return h;
}
