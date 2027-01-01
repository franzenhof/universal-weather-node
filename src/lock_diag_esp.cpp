// Run-time watch over the locks, device part (locks.h order check, lock_diag.h waits and hold times). Reports only:
// the node never stops for it. Logged through dbgSerial (its own mutex is outside the lock order: it never takes another lock).
#include "locks.h"
#include "lock_diag.h"
#include "fw_update.h"
#include "reset_history.h"
#include "serial_log.h"
#include <Arduino.h>
#include <atomic>
#include <esp_cpu_utils.h>
#include <esp_debug_helpers.h>
#include <freertos/task.h>
#include <stdio.h>

namespace {
// The levels a task holds: thread-local storage (ESP-IDF keeps it in each task's stack area), so no lock of its own.
// Per held lock: its level, since when it is held (ms), its name if the take knows one and from when a hold is reported (ms).
struct OrderState { uint8_t depth; uint8_t level[15]; uint32_t since[15]; const char* name[15]; uint16_t limit[15]; };
thread_local OrderState tls;
std::atomic<uint32_t> seenPairs{0};   // one report per (taken, held) pair of levels

// Long holds: one report per place (the backtrace's hash); after LockHoldSites::CAP places no further reports.
// During a firmware update a list of its own (lock_diag.h LockHoldSites).
portMUX_TYPE holdMux = portMUX_INITIALIZER_UNLOCKED;
LockHoldSites holdSeen, holdSeenUpdate;

const char* levelName(uint8_t l)
{
    switch (l) {
        case LOCK_ALARMS:  return "alarms";
        case LOCK_TABLES:  return "tables";
        case LOCK_LEAF:    return "a leaf lock";
        case LOCK_PORTMUX: return "a critical section";
        default:           return "?";
    }
}

// A short backtrace appended to line: the lock's own wrapper (TablesGuard, wxTake ...) is not the interesting place.
// Returns a hash of the addresses (identifies the place).
uint32_t appendBacktrace(char* line, size_t len, int& n)
{
    uint32_t h = 2166136261u;
    esp_backtrace_frame_t f;
    esp_backtrace_get_start(&f.pc, &f.sp, &f.next_pc);
    f.exc_frame = nullptr;
    for (int i = 0; i < 6 && n > 0 && n < (int)len - 12; i++) {
        const uint32_t pc = esp_cpu_process_stack_pc(f.pc);
        h = (h ^ pc) * 16777619u;
        n += snprintf(line + n, len - n, " 0x%08lx", (unsigned long)pc);
        if (!f.next_pc || !esp_backtrace_get_next_frame(&f)) break;
    }
    if (n > 0 && n < (int)len - 40) snprintf(line + n, len - n, " (decode with firmware.elf).");
    return h;
}

// Before the scheduler runs there is no task (and no task-local storage); an ISR is not a task either.
bool checkable() { return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED && !xPortInIsrContext(); }

// The wait noted in the RTC heartbeat: one at a time, cleared by the task that noted it.
portMUX_TYPE noteMux = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t noteOwner = nullptr;

bool take(SemaphoreHandle_t m, bool recursive, TickType_t t)
{
    return (recursive ? xSemaphoreTakeRecursive(m, t) : xSemaphoreTake(m, t)) == pdTRUE;
}

void describeWait(char* out, size_t len, SemaphoreHandle_t m, const char* name)
{
    const TaskHandle_t holder = xSemaphoreGetMutexHolder(m);
    snprintf(out, len, "%s waits for %s, held by %s", pcTaskGetName(nullptr), name, holder ? pcTaskGetName(holder) : "?");
}

void takenAs(const char* name, bool io)
{
    lockOrderTaken(name);
    if (!io || !checkable()) return;
    OrderState& s = tls;
    if (s.depth > 0 && s.depth <= sizeof(s.level)) s.limit[s.depth - 1] = (uint16_t)LOCK_HOLD_IO_REPORT_MS;
}

void takeWatched(SemaphoreHandle_t m, const char* name, bool recursive, bool io = false)
{
    if (take(m, recursive, pdMS_TO_TICKS(LOCK_WAIT_REPORT_MS))) { takenAs(name, io); return; }
    const uint32_t t0 = millis() - LOCK_WAIT_REPORT_MS;
    char text[sizeof(ResetHeartbeat::lockWait)];
    describeWait(text, sizeof(text), m, name);
    dbgSerial.printf("LOCK: %s (%lu s so far; a lock is normally held for milliseconds).\n", text, (unsigned long)(LOCK_WAIT_REPORT_MS / 1000));
    const TaskHandle_t me = xTaskGetCurrentTaskHandle();
    bool noted = false;
    portENTER_CRITICAL(&noteMux);
    if (!noteOwner) { noteOwner = me; noted = true; }
    portEXIT_CRITICAL(&noteMux);
    if (noted) resetHistoryNoteLockWait(text);
    take(m, recursive, portMAX_DELAY);
    takenAs(name, io);
    if (noted) {
        resetHistoryNoteLockWait("");
        portENTER_CRITICAL(&noteMux);
        noteOwner = nullptr;
        portEXIT_CRITICAL(&noteMux);
    }
    dbgSerial.printf("LOCK: %s got %s after %lu s.\n", pcTaskGetName(nullptr), name, (unsigned long)((millis() - t0) / 1000));
}
} // namespace

void lockOrderEnter(LockLevel l)
{
    if (!checkable()) return;
    OrderState& s = tls;
    if (s.depth > 0) {
        const uint8_t top = s.level[s.depth - 1];
        if (l < top || (l == top && l != LOCK_TABLES)) {
            const uint32_t bit = 1u << ((uint32_t)l * 5u + top);
            if (!(seenPairs.fetch_or(bit) & bit)) {
                char line[256];
                int n = snprintf(line, sizeof(line), "LOCK: wrong order in task %s: %s taken while holding %s "
                                 "(possible deadlock; reported once), backtrace", pcTaskGetName(nullptr), levelName(l), levelName(top));
                appendBacktrace(line, sizeof(line), n);
                dbgSerial.println(line);
            }
        }
    }
    if (s.depth < sizeof(s.level)) { s.level[s.depth] = (uint8_t)l; s.since[s.depth] = millis(); s.name[s.depth] = nullptr; s.limit[s.depth] = (uint16_t)LOCK_HOLD_REPORT_MS; }
    s.depth++;   // counted beyond the array, so the leaves stay balanced
}

void lockOrderTaken(const char* name)
{
    if (!checkable()) return;
    OrderState& s = tls;
    if (s.depth == 0 || s.depth > sizeof(s.level)) return;
    s.since[s.depth - 1] = millis();   // the hold starts now, not with the order check before the wait
    s.name[s.depth - 1] = name;
}

void lockOrderLeave(LockLevel l)
{
    if (!checkable()) return;
    OrderState& s = tls;
    if (s.depth == 0) return;   // taken before the scheduler ran
    s.depth--;
    if (s.depth >= sizeof(s.level)) return;
    const uint32_t held = millis() - s.since[s.depth];
    if (held < s.limit[s.depth] || l == LOCK_PORTMUX) return;
    const bool updating = fwUpdateBusy();   // an atomic read, no lock
    char line[288];
    int n = snprintf(line, sizeof(line), updating
                     ? "LOCK: task %s held %s for %lu ms (during a firmware update: the flash write pauses all tasks, "
                       "no fault by itself; reported once per place), backtrace"
                     : "LOCK: task %s held %s for %lu ms (normally under 1 ms; other tasks needing it "
                       "wait that long; reported once per place), backtrace", pcTaskGetName(nullptr),
                     s.name[s.depth] ? s.name[s.depth] : levelName(l), (unsigned long)held);
    const uint32_t h = appendBacktrace(line, sizeof(line), n);
    portENTER_CRITICAL(&holdMux);
    const bool fresh = (updating ? holdSeenUpdate : holdSeen).first(h);
    portEXIT_CRITICAL(&holdMux);
    if (fresh) dbgSerial.println(line);
}

void lockTake(SemaphoreHandle_t m, const char* name)          { takeWatched(m, name, false); }
void lockTakeRecursive(SemaphoreHandle_t m, const char* name) { takeWatched(m, name, true); }
void lockTakeIo(SemaphoreHandle_t m, const char* name)        { takeWatched(m, name, false, true); }

bool lockTakeFor(SemaphoreHandle_t m, const char* name, uint32_t ms)
{
    if (take(m, false, pdMS_TO_TICKS(ms))) { lockOrderTaken(name); return true; }
    char text[sizeof(ResetHeartbeat::lockWait)];
    describeWait(text, sizeof(text), m, name);
    dbgSerial.printf("LOCK: %s - gave up after %lu ms, the value is missing this cycle.\n", text, (unsigned long)ms);
    return false;
}
