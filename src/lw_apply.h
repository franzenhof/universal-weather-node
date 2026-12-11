#pragma once
// The configuration of the LoRaWAN payload (target OFT_LORAWAN of out_fields.h) applied to the values of one uplink: a slot holding
// another value of its quantity takes that value (in the output unit of the slot), a slot set to off is left out (the payload stays
// version 4), a custom field gets its quantity code and its value. Pure code, host-tested (test/firmware_lwapply.cpp); the firmware
// supplies the value reader (lora_payload.cpp).
#include "payload_fields.h"
#include "value_ref.h"

struct LwSource {
    bool    (*read)(const char* ref, float& v, void* ctx);       // the value now, metric; false = none (stale, unknown)
    uint8_t (*quantity)(const char* ref, void* ctx);             // VpQuantity of the value
    float   (*toOutput)(uint8_t unit /* BinUnit */, float metric, void* ctx);   // the slot's output unit (imperial, wind unit)
    void*   ctx;
};
// refs = the LW_ROWS effective references (orefsTargetRefs(OFT_LORAWAN)); wide = Config::lwWide. Sets bv.version (5 when lwIsV5).
void lwApply(BinValues& bv, const char (*refs)[VR_TEXT_MAX], int wide, const LwSource& src);
// The same against the node's real values and settings (lw_glue.cpp; lora_payload.cpp has a weak do-nothing default for the host tests).
void lwApplyConfig(BinValues& bv);
// The names block of the decoder (lw_names.h lwNamesBlock) for the stored references and the sensors' custom IDs; 0 = out too small.
size_t lwNamesBlockNow(char* out, size_t len);
// The LoRa uplink data rates of the configured region from RadioLib's band table (the settings page's calculator): DR, SF, bandwidth
// (kHz), largest application payload; data rates the region does not use or that are not LoRa are left out. Returns the count.
struct LwRate { uint8_t dr, sf; uint16_t bwKhz, maxLen; };
int lwRegionRates(const char* region, LwRate* out, int max);
