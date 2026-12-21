// The restart request (src/restart_logic.h): reason, due time, what a due restart waits for - fake clock.
#include "restart_logic.h"
#include <cassert>
#include <cstdint>
#include <cstring>

int main()
{
    {   // deadlines: never 0, wrap-safe
        assert(uwnDeadline(100, 1000) == 1100);
        assert(uwnDeadline(0xFFFFFFFFu, 1) == 1);                // would be 0 -> 1
        assert(uwnDue(1100, 1100) && !uwnDue(1099, 1100));
        const uint32_t at = uwnDeadline(0xFFFFFF00u, 1000);       // wraps
        assert(!uwnDue(0xFFFFFF00u, at) && uwnDue(at + 1, at));
    }
    {   // nothing pending / not due
        RestartRequestState s;
        assert(restartStateStep(s, 5000, false, false) == RESTART_IDLE);
        restartStateSet(s, "settings saved", 1000, 1000, true);
        assert(restartStateStep(s, 1999, false, false) == RESTART_IDLE);
        assert(restartStateStep(s, 2000, false, false) == RESTART_GO);
        assert(!strcmp(s.reason, "settings saved") && s.keepLoraSession);
    }
    {   // the latest request wins its reason, due time and LoRa choice - nothing stale
        RestartRequestState s;
        restartStateSet(s, "history restored", 0, 1000, true);
        restartStateSet(s, "restart command", 500, 500, false);
        assert(!strcmp(s.reason, "restart command") && !s.keepLoraSession && s.dueMs == 1000);
        restartStateSet(s, "x", 600, 0, true);
        assert(!strcmp(s.reason, "x") && s.keepLoraSession);
        restartStateSet(s, nullptr, 0, 0, true);
        assert(s.reason[0] == '\0');
        char longReason[200]; memset(longReason, 'a', sizeof(longReason)); longReason[199] = 0;
        restartStateSet(s, longReason, 0, 0, true);
        assert(strlen(s.reason) == sizeof(s.reason) - 1);
    }
    {   // an open write holds the restart; it goes when the write closes
        RestartRequestState s;
        restartStateSet(s, "settings saved", 0, 1000, true);
        assert(restartStateStep(s, 1000, true, false) == RESTART_HOLD);
        assert(restartStateStep(s, 3000, true, false) == RESTART_HOLD);
        assert(restartStateStep(s, 3500, false, false) == RESTART_GO);
    }
    {   // a write that never closes: gives up after RESTART_WRITE_WAIT_MS, says so
        RestartRequestState s;
        restartStateSet(s, "r", 0, 0, true);
        assert(restartStateStep(s, 100, true, false) == RESTART_HOLD);
        assert(restartStateStep(s, 100 + RESTART_WRITE_WAIT_MS - 1, true, false) == RESTART_HOLD);
        assert(restartStateStep(s, 100 + RESTART_WRITE_WAIT_MS, true, false) == RESTART_GO_GAVE_UP);
    }
    {   // the Wi-Fi test is waited for as long as it runs; the write wait starts after it
        RestartRequestState s;
        restartStateSet(s, "r", 0, 0, true);
        assert(restartStateStep(s, 10, true, true) == RESTART_HOLD);
        assert(restartStateStep(s, 120000, true, true) == RESTART_HOLD);
        assert(restartStateStep(s, 120001, true, false) == RESTART_HOLD);   // write wait starts here
        assert(restartStateStep(s, 120001 + RESTART_WRITE_WAIT_MS, true, false) == RESTART_GO_GAVE_UP);
        RestartRequestState t;
        restartStateSet(t, "r", 0, 0, true);
        assert(restartStateStep(t, 120000, false, true) == RESTART_HOLD);
        assert(restartStateStep(t, 120001, false, false) == RESTART_GO);
    }
    {   // a new request while waiting starts the wait over
        RestartRequestState s;
        restartStateSet(s, "a", 0, 0, true);
        assert(restartStateStep(s, 10, true, false) == RESTART_HOLD);
        restartStateSet(s, "b", 4000, 0, true);
        assert(restartStateStep(s, 4001, true, false) == RESTART_HOLD);
        assert(restartStateStep(s, 4001 + RESTART_WRITE_WAIT_MS, true, false) == RESTART_GO_GAVE_UP);
        assert(!strcmp(s.reason, "b"));
    }
    return 0;
}
