// The settings pages (include/settings_pages.h): one page per tab; an old link of the one-page form (/api/settings#values,
// #rftable ...) still finds its page, a request without or with an unknown ?tab= gets Basics.
#include "settings_pages.h"
#include <cassert>
#include <cstring>

int main()
{
    // the ten tab ids of 4.1.8 are the page ids: every old #<tab> link opens that page
    const struct { const char* hash; SettingsPage page; } OLD_TABS[] = {
        { "basics", SP_BASICS }, { "sources", SP_SOURCES }, { "reception", SP_SOURCES }, { "sensors", SP_SENSORS }, { "calc", SP_CALC }, { "station", SP_STATION },
        { "values", SP_VALUES }, { "outputs", SP_OUTPUTS }, { "alarms", SP_ALARMS }, { "display", SP_DISPLAY }, { "system", SP_SYSTEM } };
    for (const auto& t : OLD_TABS) {
        assert(spById(t.hash) == t.page && spOfHash(t.hash) == t.page);
        assert(spOfArg(t.hash) == t.page);
    }
    // the sections linked from the firmware, the dashboard and the docs: on their page
    assert(spOfHash("rftable") == SP_SOURCES && spOfHash("receiver") == SP_SOURCES && spOfHash("netsensors") == SP_SOURCES);
    assert(spOfHash("compsens") == SP_CALC && spOfHash("valuelist") == SP_VALUES && spOfHash("stationder") == SP_STATION);
    assert(spOfHash("lorawan") == SP_OUTPUTS && spOfHash("radiooff") == SP_SYSTEM);
    // unknown, empty or missing: no page for a hash, Basics for a request
    assert(spOfHash("nosuch") == -1 && spOfHash("") == -1 && spOfHash(nullptr) == -1 && spById(nullptr) == -1);
    assert(spOfArg("") == SP_BASICS && spOfArg("nosuch") == SP_BASICS && spOfArg(nullptr) == SP_BASICS);
    // each anchor once, none a page id (a hash names one page)
    const int n = (int)(sizeof SP_ANCHORS / sizeof SP_ANCHORS[0]);
    for (int i = 0; i < n; i++) {
        assert(spById(SP_ANCHORS[i].id) < 0 && SP_ANCHORS[i].page < SP_COUNT);
        for (int j = i + 1; j < n; j++) assert(strcmp(SP_ANCHORS[i].id, SP_ANCHORS[j].id));
    }
    // the group "Values": Values first (the page the main tab opens), then Sensors and Calculations
    int grp = 0;
    for (int p = 0; p < SP_COUNT; p++) grp += spInGroup((SettingsPage)p);
    assert(grp == 3 && SP_GROUP[0] == SP_VALUES && spInGroup(SP_SENSORS) && spInGroup(SP_CALC) && !spInGroup(SP_STATION) && !spInGroup(SP_SOURCES));
    // the tab row and the group: every page once (Values in both), Reception second, Values before Outputs
    int seen[SP_COUNT] = {};
    for (SettingsPage p : SP_ORDER) seen[p]++;
    for (SettingsPage p : SP_GROUP) if (p != SP_VALUES) seen[p]++;
    for (int p = 0; p < SP_COUNT; p++) assert(seen[p] == 1);
    assert(SP_ORDER[0] == SP_BASICS && SP_ORDER[1] == SP_SOURCES && SP_ORDER[3] == SP_VALUES && SP_ORDER[4] == SP_OUTPUTS);
    assert(!strcmp(SP_IDS[SP_SOURCES], "reception") && spOfArg("sources") == SP_SOURCES && spOfArg("reception") == SP_SOURCES);
    assert(spOfHash("dashed") == SP_VALUES && spOfHash("dashboard") == SP_VALUES);
    return 0;
}
