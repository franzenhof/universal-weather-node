#pragma once
// The pages of the settings (GET /api/settings?tab=<id>, web_api.cpp renderSettings): one page per request, and its form posts only
// that page's fields - POST /api/settings changes only the fields it gets (docs/settings.md). The ids are the anchors of the old
// one-page form (/api/settings#values), so an old link still names its page. In the order of the tab row; Sensors, Calculations and
// Values form the group "Advanced" (a second row).
#include <cstring>

enum SettingsPage : unsigned char {
    SP_BASICS, SP_SOURCES, SP_STATION, SP_SENSORS, SP_CALC, SP_VALUES, SP_OUTPUTS, SP_ALARMS, SP_DISPLAY, SP_SYSTEM, SP_COUNT
};
static const char* const SP_IDS[SP_COUNT] = {
    "basics", "sources", "station", "sensors", "calc", "values", "outputs", "alarms", "display", "system"
};
inline bool spAdvanced(SettingsPage p) { return p == SP_SENSORS || p == SP_CALC || p == SP_VALUES; }

// A page by its id; -1 = none.
inline int spById(const char* id)
{
    for (int p = 0; p < SP_COUNT; p++) if (id && !strcmp(id, SP_IDS[p])) return p;
    return -1;
}
// The page shown for a request's ?tab= (unknown or missing: Basics).
inline SettingsPage spOfArg(const char* id) { const int p = spById(id); return p < 0 ? SP_BASICS : (SettingsPage)p; }

// The sections with an anchor of their own (sectionStart id, or an element a link points to) and their page: a link
// /api/settings#rftable opens the page that has it (the page script, from this table). test/settings_tabs.test.js checks that each
// anchor is rendered on its page and that every settings link in the firmware and the docs is found here.
struct SpAnchor { const char* id; SettingsPage page; };
static const SpAnchor SP_ANCHORS[] = {
    { "gnss", SP_BASICS },
    { "receiver", SP_SOURCES }, { "rftable", SP_SOURCES }, { "netsensors", SP_SOURCES }, { "io", SP_SOURCES }, { "davis", SP_SOURCES },
    { "ds18b20", SP_SOURCES }, { "i2c", SP_SOURCES },
    { "stationder", SP_STATION },
    { "sensorlist", SP_SENSORS },
    { "compsens", SP_CALC },
    { "valuelist", SP_VALUES }, { "measurement", SP_VALUES },
    { "mqtt", SP_OUTPUTS }, { "loxone", SP_OUTPUTS }, { "influx", SP_OUTPUTS }, { "metrics", SP_OUTPUTS }, { "wxnets", SP_OUTPUTS },
    { "uploads", SP_OUTPUTS }, { "lorawan", SP_OUTPUTS }, { "vsens", SP_OUTPUTS }, { "weewx", SP_OUTPUTS },
    { "rules", SP_ALARMS }, { "channels", SP_ALARMS },
    { "dashboard", SP_DISPLAY }, { "dashed", SP_DISPLAY },
    { "webaccess", SP_SYSTEM }, { "radiooff", SP_SYSTEM },
};

// The page of a hash (without '#'): a page id or an anchor of the table; -1 = unknown.
inline int spOfHash(const char* h)
{
    const int p = spById(h);
    if (p >= 0 || !h) return p;
    for (const SpAnchor& a : SP_ANCHORS) if (!strcmp(h, a.id)) return a.page;
    return -1;
}
