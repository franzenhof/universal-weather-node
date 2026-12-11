// The LoRaWAN payload configuration against the node's real values (lw_apply.h): the value reader of the outputs, the quantity of a
// reference, the output units of the settings. Firmware only (the host test of the payload uses the weak default in lora_payload.cpp).
#include "lw_apply.h"
#include "lora_transport.h"
#include "lw_names.h"
#include "settings_vals.h"
#include "alarms.h"
#include "globals.h"
#include "out_fields_run.h"
#include "out_refs_store.h"
#include "ph_live.h"
#include "units.h"
#include <memory>
#include <new>
#include <string.h>

namespace {

bool read(const char* ref, float& v, void* ctx) { return ofReadValueRef(ref, static_cast<const PhLive*>(ctx), v); }
uint8_t quantity(const char* ref, void*) { return alarmRefQuantity(ref); }
float toOutput(uint8_t unit, float metric, void*)
{
    switch (unit) {
        case BU_TEMP:      return unitOut(PK_TEMP, metric, gCfg);
        case BU_PRESS:     return unitOut(PK_PRESS, metric, gCfg);
        case BU_WIND:      return unitOut(PK_SPEED, metric, gCfg);
        case BU_RAIN:      return unitOut(PK_RAIN, metric, gCfg);
        case BU_RAIN_RATE: return unitOut(PK_RATE, metric, gCfg);
        default:           return metric;
    }
}

} // namespace

void lwApplyConfig(BinValues& bv)
{
    std::unique_ptr<char[]> buf(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);   // heap: the loop task's stack is 11 KB
    if (!buf) return;
    char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(buf.get());
    orefsTargetRefs(OFT_LORAWAN, rows, OF_FIELDS_MAX);
    const OfTable t = ofFields(OFT_LORAWAN);
    bool custom = false;   // anything but the default: nothing to read otherwise, the payload stays exactly version 4
    for (int i = 0; i < t.n; i++) if (strcmp(rows[i], t.f[i].def)) { custom = true; break; }
    if (!custom) return;
    std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
    if (live) phLiveInit(*live, nullptr, false);   // no live: station rows have no value, the references to sensors still read
    const LwSource src = { read, quantity, toOutput, live.get() };
    lwApply(bv, rows, gCfg.lwWide, src);
}

size_t lwNamesBlockNow(char* out, size_t len)
{
    std::unique_ptr<char[]> buf(new (std::nothrow) char[OF_FIELDS_MAX * VR_TEXT_MAX]);
    if (!buf) return 0;
    char (*rows)[VR_TEXT_MAX] = reinterpret_cast<char (*)[VR_TEXT_MAX]>(buf.get());
    orefsTargetRefs(OFT_LORAWAN, rows, OF_FIELDS_MAX);
    const LwNameResolver r = { [](const char* iid, char* o, size_t n, void*) {
        LogicalSensor e;
        if (!lsGetByInternalId(iid, e)) return false;
        char cid[BS_ID_MAX + 1];
        entryCustomId(e, cid);
        strlcpy(o, cid, n);
        return true;
    }, nullptr };
    return lwNamesBlock(rows, r, out, len);
}

int lwRegionRates(const char* region, LwRate* out, int max)
{
    const LoRaWANBand_t* band = loraBandFor(region);
    int n = 0;
    if (!band) return 0;
    for (int dr = 0; dr < RADIOLIB_LORAWAN_CHANNEL_NUM_DATARATES && n < max; dr++) {
        const LoRaWANDataRate_t& d = band->dataRates[dr];
        if (d.modem != RADIOLIB_MODEM_LORA || band->payloadLenMax[dr] == 0) continue;
        out[n++] = { (uint8_t)dr, d.dr.lora.spreadingFactor, (uint16_t)(d.dr.lora.bandwidth + 0.5f), band->payloadLenMax[dr] };
    }
    return n;
}
