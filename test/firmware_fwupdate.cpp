// One "firmware update running" state (src/fw_update.h).
#include "fw_update.h"
#include <cassert>
#include <cstdio>

int main()
{
    assert(!fwUpdateBusy() && fwUpdateKind() == FWU_NONE);
    assert(!fwUpdateBegin(FWU_NONE));                         // no kind, no begin
    assert(fwUpdateBegin(FWU_WEB_UPLOAD));
    assert(fwUpdateBusy() && fwUpdateKind() == FWU_WEB_UPLOAD);
    // a second path cannot start while one runs (also not the same kind)
    assert(!fwUpdateBegin(FWU_GITHUB));
    assert(!fwUpdateBegin(FWU_ARDUINO_OTA));
    assert(!fwUpdateBegin(FWU_WEB_UPLOAD));
    // only the owner ends it
    fwUpdateEnd(FWU_GITHUB);
    assert(fwUpdateBusy() && fwUpdateKind() == FWU_WEB_UPLOAD);
    fwUpdateEnd(FWU_WEB_UPLOAD);
    assert(!fwUpdateBusy());
    fwUpdateEnd(FWU_WEB_UPLOAD);                              // ending twice is harmless
    assert(!fwUpdateBusy());
    // free again for anyone
    assert(fwUpdateBegin(FWU_GITHUB) && fwUpdateKind() == FWU_GITHUB);
    fwUpdateEnd(FWU_GITHUB);
    assert(fwUpdateBegin(FWU_ARDUINO_OTA));
    fwUpdateEnd(FWU_ARDUINO_OTA);
    assert(!fwUpdateBusy());
    std::puts("fw update ok");
    return 0;
}
