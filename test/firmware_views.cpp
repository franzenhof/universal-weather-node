// The view table (src/views.cpp) and the station ref parser (station_table.cpp stRefParse), step 4e.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include "station_table.h"
#include "units.h"
#include "views.h"

int main()
{
    // names unique, non-empty, fit a view field (VR_VIEW_LEN 16), found again by name (any case)
    std::set<std::string> seen;
    for (int i = 1; i < VW_COUNT; i++) {
        const ViewDef& d = viewDef((ViewId)i);
        assert(d.name[0] && strlen(d.name) <= VIEW_NAME_MAX && strlen(d.name) < 16);
        assert(seen.insert(d.name).second);
        assert(viewByName(d.name) == (ViewId)i && viewByName(viewName((ViewId)i)) == (ViewId)i);
        assert(d.kinds != 0);
    }
    assert(viewByName("TODAY") == VW_TODAY && viewByName("") == VW_NONE && viewByName("nope") == VW_NONE && viewByName(nullptr) == VW_NONE);
    assert(!viewName(VW_NONE)[0] && !viewDef(VW_COUNT).name[0]);

    // the kinds offer exactly the concept lists
    ViewId v[VW_COUNT];
    assert(viewsOfKind(VKIND_COUNTER, v, VW_COUNT) == 13);
    assert(viewOffered(VKIND_COUNTER, VW_TODAY) && viewOffered(VKIND_COUNTER, VW_RATE) && viewOffered(VKIND_COUNTER, VW_LAST));
    assert(!viewOffered(VKIND_COUNTER, VW_AVG10M) && !viewOffered(VKIND_MEASUREMENT, VW_TODAY));
    assert(viewsOfKind(VKIND_MEASUREMENT, v, VW_COUNT) == 9 && viewsOfKind(VKIND_WIND_SPEED, v, VW_COUNT) == 10);
    assert(viewOffered(VKIND_WIND_SPEED, VW_GUST10M) && !viewOffered(VKIND_MEASUREMENT, VW_GUST10M) && viewOffered(VKIND_WIND_SPEED, VW_MAX_TODAY));
    assert(viewsOfKind(VKIND_DIRECTION, v, VW_COUNT) == 2 && v[0] == VW_AVG10M && v[1] == VW_AGE);
    assert(viewsOfKind(VKIND_COUNTER, v, 3) == 3);
    assert(!viewOffered(VKIND_COUNT, VW_AGE) && !viewOffered(VKIND_COUNTER, VW_NONE));

    // result rules
    assert(viewResultKind(VW_TODAY, PK_RAIN) == PK_RAIN && viewResultKind(VW_RATE, PK_RAIN) == PK_RATE && viewResultKind(VW_RATE, PK_PLAIN) == PK_PLAIN);
    assert(viewResultKind(VW_TREND1H, PK_TEMP) == PK_TEMP_DELTA && viewResultKind(VW_TREND3H, PK_PRESS) == PK_PRESS);
    assert(viewResultKind(VW_LAST, PK_RAIN) == PK_PLAIN && viewResultKind(VW_AGE, PK_TEMP) == PK_PLAIN && viewResultKind(VW_AVG10M, PK_SPEED) == PK_SPEED);
    // Home Assistant classes
    assert(viewDef(VW_TOTAL).ha == VWH_TOTAL_INCREASING && viewDef(VW_YEAR).ha == VWH_TOTAL_INCREASING && viewDef(VW_1H).ha == VWH_MEASUREMENT);
    assert(viewDef(VW_YESTERDAY).ha == VWH_NONE && viewDef(VW_LAST).ha == VWH_TIMESTAMP && viewDef(VW_AGE).ha == VWH_DURATION);
    // backing
    assert(viewDef(VW_AGE).backing == VWB_CHEAP && viewDef(VW_AVG10M).backing == VWB_WINDOW && viewDef(VW_1H).backing == VWB_WINDOW_OR_HISTORY);

    // temperature difference: x 1.8 for F, no offset
    Config c;
    c.unitSystem = 1;
    assert(unitOut(PK_TEMP_DELTA, 10.0f, c) == 18.0f && unitOut(PK_TEMP, 10.0f, c) == 50.0f);
    assert(unitIn(PK_TEMP_DELTA, 18.0f, c) == 10.0f && unitToMetric(PK_TEMP_DELTA, 18.0f, UNIT_F) == 10.0f);
    c.unitSystem = 0;
    assert(unitOut(PK_TEMP_DELTA, 10.0f, c) == 10.0f && unitAllowed(PK_TEMP_DELTA, UNIT_F) && !unitAllowed(PK_TEMP_DELTA, UNIT_KMH));
    assert(!strcmp(unitToken(UNIT_F), "f") && unitByToken(PK_TEMP_DELTA, "f") == UNIT_F);

    // station ref parser: a whole row key, base + view, unknown keys, refused forms
    StRef r = stRefParse("rain.today");           // a named row (the whole key)
    assert(r.ok && r.row == SK_RAIN_DAY && r.view == VW_NONE && !strcmp(r.key, "rain.today"));
    r = stRefParse("rain_day");                   // the old spelling is no row: the reader decides (the loaders rewrite it)
    assert(r.ok && r.row == -1 && r.view == VW_NONE);
    r = stRefParse("rain.total");                 // a view of the base row `rain` (the reading) that no row names
    assert(r.ok && r.row == -1 && r.base == SK_RAIN_TOTAL && r.view == VW_TOTAL && !strcmp(r.key, "rain"));
    r = stRefParse("wind.max_today");
    assert(r.ok && r.base == SK_WIND && r.view == VW_MAX_TODAY);
    r = stRefParse("temp.today");                 // a counter view of a measurement row
    assert(!r.ok);
    r = stRefParse("temp.nope");
    assert(!r.ok);
    r = stRefParse("garden.today");               // unknown base: the reader decides
    assert(r.ok && r.base == -1 && r.view == VW_TODAY);
    r = stRefParse("whatever");
    assert(r.ok && r.row == -1 && r.view == VW_NONE);
    assert(!stRefParse("").ok && !stRefParse(nullptr).ok && !stRefParse(".today").ok);
    assert(!stRefParse("a_very_long_key_that_does_not_fit_at_all").ok);
    printf("views ok\n");
    return 0;
}
