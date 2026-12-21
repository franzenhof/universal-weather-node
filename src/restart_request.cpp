// The one owner of "restart soon" (system_restart.h): any task asks, the loop task restarts.
#include "system_restart.h"
#include "restart_logic.h"
#include "storage_write.h"
#include "wifi_mqtt.h"
#include "serial_log.h"
#include <Arduino.h>
#include <mutex>

namespace {
std::mutex           reqMutex;   // reason, due time and LoRa choice change together
RestartRequestState  state;
}

void restartRequest(const char* reason, uint32_t delayMs, bool keepLoraSession)
{
    std::lock_guard<std::mutex> g(reqMutex);
    restartStateSet(state, reason, millis(), delayMs, keepLoraSession);
}

void restartPoll()
{
    char reason[sizeof(state.reason)];
    bool keep;
    RestartStep step;
    {
        std::lock_guard<std::mutex> g(reqMutex);
        step = restartStateStep(state, millis(), storageWritesOpen() > 0, wifiChangeBusy());
        if (step != RESTART_GO && step != RESTART_GO_GAVE_UP) return;
        strcpy(reason, state.reason);
        keep = state.keepLoraSession;
        state.pending = false;
    }
    if (step == RESTART_GO_GAVE_UP)
        dbgSerial.printf("Restart (%s): a settings or data write was still open after %u s - restarting anyway.\n", reason, (unsigned)(RESTART_WRITE_WAIT_MS / 1000));
    if (keep) systemRestart(reason);
    else      systemRestartRejoin(reason);
}
