#pragma once
using portMUX_TYPE = int;
#define portMUX_INITIALIZER_UNLOCKED 0
// Single-threaded here, but the depth is counted: a lock that can block (the
// sensor table's, test/host/runtime.cpp) aborts when taken inside a critical
// section - on the device that corrupts the scheduler's wait lists.
inline int& hostCriticalDepth() { static int d = 0; return d; }
inline void portENTER_CRITICAL(portMUX_TYPE*) { hostCriticalDepth()++; }
inline void portEXIT_CRITICAL(portMUX_TYPE*) { hostCriticalDepth()--; }
