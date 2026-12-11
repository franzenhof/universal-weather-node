#include "views.h"
#include <strings.h>
#include <string.h>

namespace {
constexpr uint8_t ANALOG = VWK_MEASUREMENT | VWK_WIND;
const ViewDef NONE_DEF = { "", 0, VWB_CHEAP, VWR_SAME, VWH_NONE };
// order = enum order
const ViewDef VIEWS[VW_COUNT] = {
    NONE_DEF,
    { "avg10m",    (uint8_t)(ANALOG | VWK_DIRECTION), VWB_WINDOW,            VWR_SAME,    VWH_MEASUREMENT },
    { "avg1h",     ANALOG,        VWB_WINDOW_OR_HISTORY, VWR_SAME,    VWH_MEASUREMENT },
    { "min_today", ANALOG,        VWB_CHEAP,             VWR_SAME,    VWH_MEASUREMENT },
    { "max_today", ANALOG,        VWB_CHEAP,             VWR_SAME,    VWH_MEASUREMENT },
    { "min24h",    ANALOG,        VWB_WINDOW_OR_HISTORY, VWR_SAME,    VWH_MEASUREMENT },
    { "max24h",    ANALOG,        VWB_WINDOW_OR_HISTORY, VWR_SAME,    VWH_MEASUREMENT },
    { "trend1h",   ANALOG,        VWB_WINDOW_OR_HISTORY, VWR_DIFF,    VWH_MEASUREMENT },
    { "trend3h",   ANALOG,        VWB_WINDOW_OR_HISTORY, VWR_DIFF,    VWH_MEASUREMENT },
    { "gust10m",   VWK_WIND,      VWB_WINDOW,            VWR_SAME,    VWH_MEASUREMENT },
    { "total",     VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_TOTAL_INCREASING },
    { "delta",     VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_MEASUREMENT },
    { "rate",      VWK_COUNTER,   VWB_CHEAP,             VWR_RATE,    VWH_MEASUREMENT },
    { "10m",       VWK_COUNTER,   VWB_WINDOW,            VWR_SAME,    VWH_MEASUREMENT },
    { "1h",        VWK_COUNTER,   VWB_WINDOW_OR_HISTORY, VWR_SAME,    VWH_MEASUREMENT },
    { "24h",       VWK_COUNTER,   VWB_WINDOW_OR_HISTORY, VWR_SAME,    VWH_MEASUREMENT },
    { "today",     VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_TOTAL_INCREASING },
    { "yesterday", VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_NONE },
    { "week",      VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_TOTAL_INCREASING },
    { "month",     VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_TOTAL_INCREASING },
    { "year",      VWK_COUNTER,   VWB_CHEAP,             VWR_SAME,    VWH_TOTAL_INCREASING },
    { "last",      VWK_COUNTER,   VWB_CHEAP,             VWR_TIME,    VWH_TIMESTAMP },
    { "age",       (uint8_t)(ANALOG | VWK_COUNTER | VWK_DIRECTION), VWB_CHEAP, VWR_SECONDS, VWH_DURATION },
};
}

const ViewDef& viewDef(ViewId v) { return v > VW_NONE && v < VW_COUNT ? VIEWS[v] : NONE_DEF; }
const char* viewName(ViewId v) { return viewDef(v).name; }

ViewId viewByName(const char* name)
{
    if (!name || !name[0]) return VW_NONE;
    for (int i = 1; i < VW_COUNT; i++) if (!strcasecmp(VIEWS[i].name, name)) return (ViewId)i;
    return VW_NONE;
}

bool viewOffered(uint8_t kind, ViewId v)
{
    return v > VW_NONE && v < VW_COUNT && kind < VKIND_COUNT && (VIEWS[v].kinds & (1 << kind));
}

int viewsOfKind(uint8_t kind, ViewId* out, int n)
{
    int c = 0;
    for (int i = 1; i < VW_COUNT && c < n; i++) if (viewOffered(kind, (ViewId)i)) out[c++] = (ViewId)i;
    return c;
}

PhKind viewResultKind(ViewId v, PhKind source)
{
    switch (viewDef(v).result) {
        case VWR_SAME: return source;
        case VWR_RATE: return source == PK_RAIN ? PK_RATE : PK_PLAIN;
        case VWR_DIFF: return source == PK_TEMP ? PK_TEMP_DELTA : source;
        default:       return PK_PLAIN;
    }
}
