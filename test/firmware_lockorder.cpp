// Lock order (src/locks.h): the host shims check the level of every lock; the allowed order passes, a wrong order aborts.
#include "locks.h"
#include "lock_diag.h"
#include "lsensors.h"
#include "value_pool.h"
#include <cassert>
#include <cstdio>
#include <sys/wait.h>
#include <unistd.h>

// runs f in a child process: true = it ended normally, false = it aborted
template <class F> static bool survives(F f)
{
    fflush(stdout);
    const pid_t p = fork();
    if (p == 0) { freopen("/dev/null", "w", stderr); f(); _exit(0); }
    int st = 0;
    waitpid(p, &st, 0);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

int main()
{
    // hold reports: once per place; the list during a firmware update is separate, so a place first seen there is
    // reported again outside it; a full list reports nothing new
    {
        LockHoldSites normal, update;
        assert(update.first(0x1234) && !update.first(0x1234));
        assert(normal.first(0x1234) && !normal.first(0x1234));
        for (uint32_t i = 1; i < (uint32_t)LockHoldSites::CAP; i++) assert(normal.first(i));
        assert(!normal.first(0xBEEF) && normal.n == LockHoldSites::CAP);
    }
    // allowed: alarms -> tables -> leaf (the pool writer) -> portMUX; the tables lock is recursive
    assert(survives([] {
        lockOrderEnter(LOCK_ALARMS);
        {
            TablesGuard a;
            TablesGuard b;
            vpPut(0x300000AA, "temp", 1.0f, 1);   // pool writer = a leaf inside the tables
            lockOrderEnter(LOCK_PORTMUX); lockOrderLeave(LOCK_PORTMUX);
        }
        lockOrderLeave(LOCK_ALARMS);
        if (lockOrderDepth() != 0) abort();
    }));
    // wrong: alarms inside the tables
    assert(!survives([] { TablesGuard g; lockOrderEnter(LOCK_ALARMS); }));
    // wrong: a leaf inside a leaf
    assert(!survives([] { LockOrderScope a(LOCK_LEAF); LockOrderScope b(LOCK_LEAF); }));
    // wrong: the tables inside a leaf
    assert(!survives([] { LockOrderScope a(LOCK_LEAF); TablesGuard g; }));
    // wrong: a blocking lock inside a portMUX section
    assert(!survives([] { LockOrderScope a(LOCK_PORTMUX); TablesGuard g; }));
    // wrong: a release that does not match
    assert(!survives([] { lockOrderEnter(LOCK_TABLES); lockOrderLeave(LOCK_LEAF); }));
    printf("Firmware lockorder regressions passed.\n");
    return 0;
}
