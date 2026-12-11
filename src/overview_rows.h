#pragma once
// The overviews of the Sources / Outputs tabs list used slots only (network sensors, virtual sensors): one summary row with the
// count ("n of N used" / "none"), and a sub-row per used slot. Free slots never get a row. Host-tested (test/firmware_overviewrows.cpp).
inline int ovUsedCount(const bool* used, int n)
{
    int c = 0;
    for (int i = 0; i < n; i++) c += used[i] ? 1 : 0;
    return c;
}
// A slot gets a sub-row only when it is used.
inline bool ovSubRow(bool used) { return used; }
