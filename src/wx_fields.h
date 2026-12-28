#pragma once
// From the values of a target's fields (out_fields.h) to what the request builders take (wx_requests.h WxReading, ExtraValues,
// wx_formats.h EcowittObs). Pure and host-tested (test/firmware_wxfields.cpp): with the default mapping the requests are
// byte for byte the ones of test/fixtures/wx_requests.
#include "cmx_json.h"
#include "extra_values.h"
#include "out_fields.h"
#include "wx_formats.h"
#include "wx_requests.h"

// One value per field of a table, by field index; all metric as the sensors and the station deliver them.
struct WxFieldVals {
    bool  has[OF_FIELDS_MAX] = {};
    float v[OF_FIELDS_MAX] = {};
};

// The weather networks (all but Ecowitt): the reading and the extra values. rain24h: the 24 h rain of the CWOP packet (0 without).
// Wind: a missing gust or direction stays missing (left out of the request); every rain field has its own flag.
void wxFillReading(int target, const WxFieldVals& f, WxReading& r, ExtraValues& x, float& rain24hMm);
// The Ecowitt protocol body of a custom-upload slot (passkey, type, date and the like are set by the caller).
void wxFillEcowitt(int target, const WxFieldVals& f, EcowittObs& o);
// The CumulusMX JSON document of a custom-upload slot (the time is set by the caller).
void wxFillCmx(int target, const WxFieldVals& f, CmxObs& o);
