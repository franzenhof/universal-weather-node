#pragma once
// Names "<custom ID>.<key>" of a network sensor's pool value (value_pool.h) that has not been received yet:
// the settings save is not refused for them (what arrives is only known after the first message), but the
// user gets a note. Pure code, host-tested (test/firmware_poolnames.cpp).
#include <stddef.h>

// Scans text for names of values of a ★ network sensor that are not in the pool (and are no fixed field of a
// wireless sensor, PH_RF_FIELDS). inBraces: only inside {...} (placeholder templates); else every identifier
// (formulas). Names with a view (".age") count as their value. Adds each name once to out as "a, b" (cut
// when full); returns how many names were added now.
int notReceivedNames(const char* text, bool inBraces, char* out, size_t outLen);
