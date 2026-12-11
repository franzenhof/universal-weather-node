#include "board_table.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

void btDefaultId(int index, char* out, size_t len)
{
    static const char* const PCB[BT_PCB_COUNT] = { "anemometer", "raingauge", "uvinput", "battery", "aux", "wind2", "heater", "fan", "victron" };
    if (btIsPcb(index)) snprintf(out, len, "%s", PCB[index - BS_PROBES - AIR_CHIP_COUNT]);
    else if (index < BS_PROBES) bsProbeId(nullptr, index, out, len);
    else bsChipId(nullptr, airChipName((AirChip)(index - BS_PROBES)), out, len);
}

int btFind(const LogicalSensorTable& t, int index) { return lsFindBySourceId(t, btTableId(index)); }

void btEnsure(LogicalSensorTable& t, uint32_t (*rnd)())
{
    for (int i = 0; i < BT_COUNT; i++) {
        if (btFind(t, i) >= 0) continue;
        const int e = lsAdd(t, btTableId(i), "", rnd);
        if (e < 0) continue;
        char id[BS_ID_MAX + 1];
        btDefaultId(i, id, sizeof(id));
        lsSetCustomId(t, e, id);   // refused (taken / reserved): the entry keeps its table ID as custom ID
    }
}

void btCarryOver(LogicalSensorTable& dst, const LogicalSensorTable& from)
{
    for (int i = 0; i < BT_COUNT; i++) {
        const int e = btFind(from, i);
        if (btFind(dst, i) < 0 && e >= 0) lsAppend(dst, from[e]);
    }
}

void btReset(LogicalSensorTable& t, int index)
{
    const int e = btFind(t, index);
    if (e < 0) return;
    lsSetDisplayName(t, e, "");
    char id[BS_ID_MAX + 1];
    btDefaultId(index, id, sizeof(id));
    lsSetCustomId(t, e, id);
}

bool btGet(int index, LogicalSensor& out)
{
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { const int e = btFind(t, index); ok = e >= 0; out = ok ? t[e] : LogicalSensor(); });
    return ok;
}

bool btIdTaken(const char* customId, int selfIndex)
{
    LogicalSensor e;
    return lsGetByCustomId(customId, e) && (selfIndex < 0 || btIndexOfTableId(e.sourceId) != selfIndex);
}

bool btFieldValid(int index, const char* key)
{
    if (!key || index < 0 || index >= BT_COUNT) return false;
    if (index < BS_PROBES) return !strcmp(key, "temp");
    if (btIsPcb(index)) {
        const int k = btPcbOfIndex(index);
        static const char* const AUX[] = { "volt", "pulses", "pulses_total" };
        static const char* const W2[] = { "wind", "gust", "dir" };
        static const char* const HEAT[] = { "duty" };
        static const char* const FAN[] = { "duty", "rpm" };
        static const char* const VE[] = { "batt_v", "batt_a", "pv_w", "yield_kwh", "soc", "load_a" };
        static const char* const UVI[] = { "volt", "uv" };
        static const char* const BAT[] = { "volt" };
        const char* const* l = nullptr; int n = 0;
        switch (k) {
            case BT_PCB_UVINPUT: l = UVI;  n = 2; break;
            case BT_PCB_BATTERY: l = BAT;  n = 1; break;
            case BT_PCB_AUX:     l = AUX;  n = 3; break;
            case BT_PCB_WIND2:   l = W2;   n = 3; break;
            case BT_PCB_HEATER:  l = HEAT; n = 1; break;
            case BT_PCB_FAN:     l = FAN;  n = 2; break;
            case BT_PCB_VICTRON: l = VE;   n = 6; break;
            default: break;   // the anemometer and the rain gauge publish no pool value
        }
        for (int i = 0; i < n; i++) if (!strcmp(key, l[i])) return true;
        return false;
    }
    static const char* const AIR[] = { "temp", "hum", "press", "lux" };
    static const char* const SKY[] = { "sky", "cloud" };
    static const char* const CO2[] = { "co2" };
    static const char* const INA[] = { "volt", "amps", "watts" };
    static const char* const ADS[] = { "ain1", "ain2", "ain3", "ain4" };
    const char* const* list = AIR;
    int n = 4;
    switch ((AirChip)(index - BS_PROBES)) {
        case AIR_MLX90614: list = SKY; n = 2; break;
        case AIR_SCD41:    list = CO2; n = 1; break;
        case AIR_INA219:
        case AIR_INA226:   list = INA; n = 3; break;
        case AIR_ADS1115:  list = ADS; n = 4; break;
        default: break;
    }
    for (int i = 0; i < n; i++) if (!strcmp(key, list[i])) return true;
    return false;
}

void btGetId(int index, char* out, size_t len)
{
    if (!len) return;
    LogicalSensor e;
    if (btGet(index, e)) snprintf(out, len, "%s", e.customId);
    else btDefaultId(index, out, len);
}

void btGetName(int index, char* out, size_t len)
{
    if (!len) return;
    LogicalSensor e;
    snprintf(out, len, "%s", btGet(index, e) ? e.displayName : "");
}

void btSetName(int index, const char* name)
{
    lsEdit([&](LogicalSensorTable& t) { lsSetDisplayName(t, btFind(t, index), name); });
}

bool btSetId(int index, const char* customId)
{
    char def[BS_ID_MAX + 1];
    if (!customId || !customId[0]) { btDefaultId(index, def, sizeof(def)); customId = def; }
    bool ok = false;
    lsEdit([&](LogicalSensorTable& t) { const int e = btFind(t, index); ok = e >= 0 && lsSetCustomId(t, e, customId); });
    return ok;
}

void btAdoptOld(int index, const char* name, const char* customId)
{
    char curId[BS_ID_MAX + 1], curName[LS_DISPLAY_NAME_MAX + 1], def[BS_ID_MAX + 1];
    btGetId(index, curId, sizeof(curId)); btGetName(index, curName, sizeof(curName)); btDefaultId(index, def, sizeof(def));
    if (name && name[0] && !curName[0]) btSetName(index, name);
    if (customId && customId[0] && !strcmp(curId, def) && !btIdTaken(customId, index)) btSetId(index, customId);
}
