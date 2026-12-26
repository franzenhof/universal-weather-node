// Rollback confirmation rule (rollback_guard.h): 60 s up and the first measurement cycle done.
#include "rollback_guard.h"
#include <cassert>
#include <cstdio>

int main()
{
    assert(!rollbackMayMarkValid(0, false));
    assert(!rollbackMayMarkValid(59999, true));    // the cycle is done but it ran less than 60 s
    assert(!rollbackMayMarkValid(120000, false));  // 60 s up but no cycle yet (e.g. a loop that hangs before the first cycle)
    assert(rollbackMayMarkValid(60000, true));
    assert(rollbackMayMarkValid(3600000, true));
    // a planned restart (settings saved, restart command) confirms after 15 s up; earlier = still in setup()
    assert(!rollbackPlannedRestartConfirms(0));
    assert(!rollbackPlannedRestartConfirms(14999));
    assert(rollbackPlannedRestartConfirms(15000));
    puts("rollbackguard ok");
    return 0;
}
