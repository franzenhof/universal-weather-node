#pragma once
// TablesGuard: the one lock of the three configuration tables - the logical sensor table (lsensors.h), the value
// metadata (value_meta.h) and the computed store (computed.h). Readers need them together (vmQuantity() = table +
// computed + metadata, compOrder() = table + computed), so there is one lock, not three with an order between them.
//
// Writers: the web task (settings POST, /api/rf/sensor, restore) and boot. Readers: any task, for a short in-memory
// section (find + copy of the few fields they need); never across network, NVS or display I/O. Recursive.
// Lock order (locks.h): alarmsLock -> TablesGuard -> one leaf (pool writer, NetGuard, historyMutex ...) -> portMUX.
// Never alarmsLock inside a TablesGuard; never a portMUX section around a TablesGuard (the lock can block).
// The device lock is a FreeRTOS recursive mutex (config.cpp); the host tests use a depth counter
// (test/host/runtime.cpp).
#include "locks.h"

void tablesLock();
void tablesUnlock();
class TablesGuard {
public:
    TablesGuard()  { lockOrderEnter(LOCK_TABLES); tablesLock(); }
    ~TablesGuard() { tablesUnlock(); lockOrderLeave(LOCK_TABLES); }
    TablesGuard(const TablesGuard&) = delete;
    TablesGuard& operator=(const TablesGuard&) = delete;
};
