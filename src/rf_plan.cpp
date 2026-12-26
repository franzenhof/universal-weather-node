#include "rf_plan.h"

namespace {
RpWaits waits[RP_USER_COUNT];
bool    waiting[RP_USER_COUNT];

bool overlaps(const RpUse& u, uint32_t from, uint32_t to)
{
    return (int32_t)(u.fromMs - to) < 0 && (int32_t)(from - u.toMs) < 0;
}
bool blocks(const RpUse& u, uint8_t user, uint32_t ownSensorId, bool overRx)
{
    if (u.user >= user) return false;                                   // the same or a lower rank
    if (u.user == RP_RX && overRx) return false;                        // the single-sensor probe goes before received packets
    return !(u.user == RP_RX && ownSensorId && u.sensorId == ownSensorId);
}
} // namespace

bool rpMayStartExclusive(uint8_t want, uint8_t running, bool otherRequested)
{
    if (running != RP_USER_COUNT) return false;
    return !(want == RP_PROBE && otherRequested);
}

RpVerdict rpCheck(const RpUse* uses, int n, uint8_t user, uint32_t from, uint32_t to, uint32_t ownSensorId, bool overRx)
{
    for (int i = 0; i < n; i++)
        if (blocks(uses[i], user, ownSensorId, overRx) && overlaps(uses[i], from, to)) return { false, uses[i].user, uses[i].sensorId };
    return { true, 0, 0 };
}

void rpAddNearest(RpUse* uses, int& n, int cap, const RpUse& u, uint32_t nowMs)
{
    if (cap <= 0) return;
    const int32_t in = (int32_t)(u.fromMs - nowMs);
    int at = n;
    if (n == cap) {
        if ((int32_t)(uses[n - 1].fromMs - nowMs) <= in) return;        // later than everything kept
        at = n - 1;                                                     // replaces the latest
    } else {
        n++;
    }
    while (at > 0 && (int32_t)(uses[at - 1].fromMs - nowMs) > in) { uses[at] = uses[at - 1]; at--; }
    uses[at] = u;
}

void rpSortByStart(RpUse* uses, int n, uint32_t nowMs)
{
    for (int i = 1; i < n; i++) {
        const RpUse u = uses[i];
        int k = i;
        while (k > 0 && (int32_t)(uses[k - 1].fromMs - nowMs) > (int32_t)(u.fromMs - nowMs)) { uses[k] = uses[k - 1]; k--; }
        uses[k] = u;
    }
}

void rpNote(uint8_t user, const RpVerdict& v)
{
    if (user >= RP_USER_COUNT) return;
    if (v.free) { waiting[user] = false; return; }
    if (waiting[user]) return;
    waiting[user] = true;
    waits[user].waits++;
    if (v.byUser < RP_USER_COUNT) waits[user].by[v.byUser]++;
}

RpWaits rpWaitsOf(uint8_t user)
{
    return user < RP_USER_COUNT ? waits[user] : RpWaits{};
}

void rpWaitsReset()
{
    for (int i = 0; i < RP_USER_COUNT; i++) { waits[i] = RpWaits{}; waiting[i] = false; }
}
