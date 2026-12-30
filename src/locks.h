#pragma once
// Lock order of the firmware (one table, checked by the host tests).
//
//   level 1  alarmsLock()                  rules / channels of the alarms
//   level 2  TablesGuard (tables_lock.h)   sensor table, value metadata, computed store (recursive)
//   level 3  leaves: NetGuard (gCfg.net), the value pool's writer mutex, historyMutex, the virtual sensor store,
//            custom upload, wxMutex, loxMutex, gnss, time sync, the storage gate - a leaf never takes another lock
//   level 4  portMUX critical sections     nothing that can block inside (no mutex, no NVS, no heap-heavy work)
//
// A lock may only take locks of a HIGHER level than every lock the thread holds already; the one exception is the
// recursive TablesGuard taken again. The host tests define UWN_LOCK_CHECK: every acquisition goes through LockOrder,
// a violation prints the two levels and abort()s, so the whole suite proves the order on every tested path
// (test/firmware_lockorder.cpp provokes a violation on purpose). The device checks the same at run time and only
// reports (lock_diag_esp.cpp): a violation is logged once per pair of levels with the task and the code address, the
// node runs on - so a path the tests do not reach shows up in the log before it ever deadlocks (GitHub #27). It also
// logs a lock held unusually long (lock_diag.h).
#include <stdint.h>
#include <mutex>

enum LockLevel : uint8_t { LOCK_ALARMS = 1, LOCK_TABLES = 2, LOCK_LEAF = 3, LOCK_PORTMUX = 4 };

#ifdef UWN_LOCK_CHECK
#include <stdio.h>
#include <stdlib.h>
struct LockOrderState { int depth = 0; uint8_t level[16]; };
inline LockOrderState& lockOrderState() { static thread_local LockOrderState s; return s; }
inline void lockOrderEnter(LockLevel l)
{
    LockOrderState& s = lockOrderState();
    if (s.depth > 0) {
        const uint8_t top = s.level[s.depth - 1];
        if (l < top || (l == top && l != LOCK_TABLES)) {
            fprintf(stderr, "lock order violation: level %d taken while holding level %d\n", (int)l, (int)top);
            abort();
        }
    }
    if (s.depth >= 16) abort();
    s.level[s.depth++] = (uint8_t)l;
}
inline void lockOrderLeave(LockLevel l)
{
    LockOrderState& s = lockOrderState();
    if (s.depth <= 0 || s.level[s.depth - 1] != (uint8_t)l) { fprintf(stderr, "lock order: unbalanced release of level %d\n", (int)l); abort(); }
    s.depth--;
}
inline int lockOrderDepth() { return lockOrderState().depth; }
inline void lockOrderTaken(const char* = nullptr) {}
#elif defined(ESP_PLATFORM)
void lockOrderEnter(LockLevel l);   // lock_diag_esp.cpp: report, never stop
void lockOrderTaken(const char* name = nullptr);   // the lock is got: its hold time starts (lock_diag.h)
void lockOrderLeave(LockLevel l);   // also reports a long hold
#else
inline void lockOrderEnter(LockLevel) {}
inline void lockOrderTaken(const char* = nullptr) {}
inline void lockOrderLeave(LockLevel) {}
#endif

// RAII bracket for a lock that has no guard class of its own (std::mutex, a FreeRTOS semaphore): declare it
// BEFORE the lock guard, so the order is checked before the lock is taken and released after it is given back.
class LockOrderScope {
public:
    explicit LockOrderScope(LockLevel l) : l_(l) { lockOrderEnter(l_); }
    ~LockOrderScope() { lockOrderLeave(l_); }
    LockOrderScope(const LockOrderScope&) = delete;
    LockOrderScope& operator=(const LockOrderScope&) = delete;
private:
    LockLevel l_;
};

// A leaf lock on a std::mutex: the order check and the lock in one guard (the check first, released last).
class LeafLock {
public:
    explicit LeafLock(std::mutex& m) : lo_(LOCK_LEAF), g_(m) { lockOrderTaken(); }
private:
    LockOrderScope lo_;
    std::lock_guard<std::mutex> g_;
};
