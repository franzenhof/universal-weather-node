// The weather networks' enable rule (src/wx_targets.h): one rule for the uploader, the settings overview and /api/info.
#include "wx_targets.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main()
{
    Config c;
    c.wifiEn = 1;
    assert(wxEnabledCount(c) == 0);
    strcpy(c.awekasUser, "u");
    assert(wxTargetEnabled(c, WXT_AWEKAS) && wxEnabledCount(c) == 1);
    // the networks that need more than their first field
    strcpy(c.wowSiteId, "s");
    assert(!wxTargetEnabled(c, WXT_WOW));                       // no PIN yet: not counted (the overview did)
    strcpy(c.wowPin, "123456");
    assert(wxTargetEnabled(c, WXT_WOW));
    strcpy(c.cwopCall, "CW0001");
    c.latitude[0] = c.longitude[0] = '\0';
    assert(!wxTargetEnabled(c, WXT_CWOP));                      // no position
    strcpy(c.latitude, "50.1"); strcpy(c.longitude, "10.2");
    assert(wxTargetEnabled(c, WXT_CWOP));
    strcpy(c.osemBoxId, "box");
    assert(!wxTargetEnabled(c, WXT_OSEM));                      // no sensor IDs
    strcpy(c.osemSensors, "a,b");
    assert(wxTargetEnabled(c, WXT_OSEM) && wxEnabledCount(c) == 4);
    c.wifiEn = 0;
    assert(wxEnabledCount(c) == 0 && !wxTargetEnabled(c, WXT_AWEKAS));   // nothing uploads without Wi-Fi
    assert(!wxTargetEnabled(c, WXT_COUNT) && !wxTargetEnabled(c, -1));
    puts("wxtargets ok");
    return 0;
}
