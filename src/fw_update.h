// "A firmware update is running" - one state for all update paths (browser upload,
// "Install now" / MQTT installUpdate). Every guard in
// the firmware (radio plan, TLS gate, LoRaWAN uplink, virtual sensors, probe,
// spectrum, uploads to networks) asks fwUpdateBusy() and nothing else.
// Begin is atomic: of two paths that start at the same moment only one gets true.
#pragma once
#include <stdint.h>

enum FwUpdateKind : uint8_t { FWU_NONE = 0, FWU_WEB_UPLOAD, FWU_GITHUB };

bool         fwUpdateBegin(FwUpdateKind k);   // true only if no update was running; the caller then owns the state
void         fwUpdateEnd(FwUpdateKind k);     // clears the state only if k is the running kind
bool         fwUpdateBusy();
FwUpdateKind fwUpdateKind();
uint32_t     fwUpdateSinceMs();               // millis() at the begin (0 on the host)
