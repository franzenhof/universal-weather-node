#pragma once
// Taking a FreeRTOS mutex with a report (device: lock_diag_esp.cpp). A task that has waited LOCK_WAIT_REPORT_MS
// logs which lock it waits for and which task holds it, notes that in the RTC heartbeat (a watchdog reset then names
// the wait in the reset history, reset_history.h) and waits on: giving up would leave the data the lock guards half
// written. When it gets the lock after all, it logs how long it waited and clears the note. Read paths that may skip a
// cycle take the lock with lockTakeFor() and give up instead (wxDailyStats: "no value" for that cycle).
//
// The order check (locks.h) is separate: it runs before the take, so it reports a wrong order even when nothing
// waits. The host build has no other task: plain takes.
#include <stdint.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

constexpr uint32_t LOCK_WAIT_REPORT_MS = 20000;   // well below the task watchdog's 120 s

#ifdef ESP_PLATFORM
void lockTake(SemaphoreHandle_t m, const char* name);
void lockTakeRecursive(SemaphoreHandle_t m, const char* name);
bool lockTakeFor(SemaphoreHandle_t m, const char* name, uint32_t ms);   // false: not got within ms (logged)
#else
inline void lockTake(SemaphoreHandle_t, const char*) {}
inline void lockTakeRecursive(SemaphoreHandle_t, const char*) {}
inline bool lockTakeFor(SemaphoreHandle_t, const char*, uint32_t) { return true; }
#endif
