#include "fw_update.h"
#include <atomic>
#ifdef ARDUINO
#include <Arduino.h>
#include "rf_trace.h"
static uint32_t nowMs() { return millis(); }
#else
static uint32_t nowMs() { return 0; }
#endif

namespace {
std::atomic<uint8_t>  kind{FWU_NONE};
std::atomic<uint32_t> since{0};
}

bool fwUpdateBegin(FwUpdateKind k)
{
    if (k == FWU_NONE) return false;
    uint8_t expected = FWU_NONE;
    if (!kind.compare_exchange_strong(expected, (uint8_t)k)) return false;
    since.store(nowMs());
#ifdef ARDUINO
    if (rfTraceRunning()) rfTraceStop("firmware update");   // its buffer and the radio log back off
#endif
    return true;
}

void fwUpdateEnd(FwUpdateKind k)
{
    uint8_t expected = (uint8_t)k;
    kind.compare_exchange_strong(expected, (uint8_t)FWU_NONE);
}

bool         fwUpdateBusy()     { return kind.load() != FWU_NONE; }
FwUpdateKind fwUpdateKind()     { return (FwUpdateKind)kind.load(); }
uint32_t     fwUpdateSinceMs()  { return since.load(); }
