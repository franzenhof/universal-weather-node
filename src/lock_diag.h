#pragma once
// Taking a FreeRTOS mutex with a report (device: lock_diag_esp.cpp). A task that has waited LOCK_WAIT_REPORT_MS
// logs which lock it waits for and which task holds it, notes that in the RTC heartbeat (a watchdog reset then names
// the wait in the reset history, reset_history.h) and waits on: giving up would leave the data the lock guards half
// written. When it gets the lock after all, it logs how long it waited and clears the note. Read paths that may skip a
// cycle take the lock with lockTakeFor() and give up instead (wxDailyStats: "no value" for that cycle).
//
// Hold times: a lock held LOCK_HOLD_REPORT_MS or longer is logged when it is given back, with the task, the lock and
// a short backtrace, once per place (lockOrderLeave, lock_diag_esp.cpp). The time counts from the take (lockTake*,
// LeafLock, NetGuard; for the few other raw std::mutex leaves from the order check, so a wait there counts too) and
// includes time the task lost to tasks of higher priority (Wi-Fi): a fact to look at, not a fault by itself.
//
// The order check (locks.h) is separate: it runs before the take, so it reports a wrong order even when nothing
// waits. The host build has no other task: plain takes.
#include <stdint.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

constexpr uint32_t LOCK_WAIT_REPORT_MS = 20000;   // well below the task watchdog's 120 s
constexpr uint32_t LOCK_HOLD_REPORT_MS = 50;      // a flash write takes about this long; copying fields microseconds
// A lock whose job is to serialise file I/O (the WeeWX flash lock): held across flash reads and writes by design, so
// only a hold far beyond a few file operations is reported (taken with lockTakeIo).
constexpr uint32_t LOCK_HOLD_IO_REPORT_MS = 3000;
static_assert(LOCK_HOLD_IO_REPORT_MS <= 65535 && LOCK_HOLD_REPORT_MS <= 65535, "the limit is kept in 16 bits per held lock");

// One hold report per place: first() is true the first time a backtrace hash comes (false when it is known, or the list
// is full). While a firmware update runs the flash writes pause every task, so a lock held at that moment looks long
// without a fault: such holds are reported with that note, in a list of their own - a place reported during an update
// is reported again if it holds a lock that long later (lock_diag_esp.cpp).
struct LockHoldSites {
    static constexpr int CAP = 16;
    uint32_t h[CAP];
    int n = 0;
    bool first(uint32_t hash)
    {
        for (int i = 0; i < n; i++) if (h[i] == hash) return false;
        if (n >= CAP) return false;
        h[n++] = hash;
        return true;
    }
};

#ifdef ESP_PLATFORM
void lockTake(SemaphoreHandle_t m, const char* name);
void lockTakeRecursive(SemaphoreHandle_t m, const char* name);
void lockTakeIo(SemaphoreHandle_t m, const char* name);   // as lockTake, hold reported from LOCK_HOLD_IO_REPORT_MS
bool lockTakeFor(SemaphoreHandle_t m, const char* name, uint32_t ms);   // false: not got within ms (logged)
#else
inline void lockTake(SemaphoreHandle_t, const char*) {}
inline void lockTakeRecursive(SemaphoreHandle_t, const char*) {}
inline void lockTakeIo(SemaphoreHandle_t, const char*) {}
inline bool lockTakeFor(SemaphoreHandle_t, const char*, uint32_t) { return true; }
#endif
