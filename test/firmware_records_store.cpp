// records_store.cpp's recordsCycle() with the wind and rain sources bound to a
// ★ sensor: resolving them takes the sensor table's lock (lsensors.h), which
// may block - never inside the records' critical section (the host lock aborts
// there, test/host/runtime.cpp). On the device that corrupted the scheduler's
// wait list: a LoadProhibited crash in lsUnlock() (V4, 2026-12-05).
#include "globals.h"
#include "ls_host.h"
#include "sources.h"
#include "params.h"
#include "rf_sensors.h"
#include "records.h"
#include "time_sync.h"
#include "history.h"
#include <ctime>
#include <cassert>
#include <cstdio>

void recordsCycle();
extern int hostLsLockDepth;   // test/host/runtime.cpp

// the clock (time_sync.cpp) and the history (history.cpp) are not part of this build
bool epochNow(int64_t& out) { out = 1765000000; return true; }
bool localTimeNow(struct tm& out) { const time_t t = 1765000000; gmtime_r(&t, &out); return true; }
bool historyExtreme(HistoryGroup, bool, int64_t, int64_t, float&, int64_t&) { return false; }

int main()
{
    hostSetMine("300000AA");
    assert(applyParam((uint8_t)srcParamId(SG_WIND), (int16_t)srcSelForSlot(0)) && gCfg.sourceInternalId[SG_WIND][0]);
    assert(applyParam((uint8_t)srcParamId(SG_RAIN), (int16_t)srcSelForSlot(0)) && gCfg.sourceInternalId[SG_RAIN][0]);
    recordsCycle();
    assert(hostLsLockDepth == 0);
    std::puts("records cycle outside the table lock: ok");
    return 0;
}
