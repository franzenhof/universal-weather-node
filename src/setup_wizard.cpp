#include "setup_wizard.h"
#include <stdio.h>
#include <string.h>

namespace {
const char* const FIELDS[WIZ_STEPS] = {
    "uilang,rfband",                                            // 1 language and region (radio band, rf_band.h)
    "rfen,rfproto,rfname_*",                                    // 2 wireless station (states: /api/rf/sensor)
    "",                                                         // 3 what is connected (read-only)
    "devname,lat,lon,altitude,tz",                              // 4 location
    "unitsys,windunit",                                         // 5 units
    "webadminpw",                                               // 6 admin password
    "mqtten,mqtthost,mqttport,mqttuser,mqttpass,mqtttls,"       // 7 outputs
    "awkuser,awkpass,wuid,wukey,wcid,wckey,wnpid,wnpkey,hwaid,hwapw,windyid,windypw,osemid,osemtok,osemmap,"
    "loxen,loxhost,loxport",
    "",                                                         // 8 summary
};
}

int wizardClampStep(int step) { return step < 1 ? 1 : step > WIZ_STEPS ? WIZ_STEPS : step; }

const char* wizardStepFields(int step)
{
    return step >= 1 && step <= WIZ_STEPS ? FIELDS[step - 1] : "";
}

bool wizardFieldAllowed(int step, const char* name)
{
    static const char* const META[] = { "form", "wizard", "wstep", "wstay" };
    for (const char* m : META) if (!strcmp(name, m)) return true;
    const size_t nameLen = strlen(name);
    for (const char* f = wizardStepFields(step); *f;) {
        const char* end = strchr(f, ',');
        const size_t len = end ? (size_t)(end - f) : strlen(f);
        if (len && f[len - 1] == '*') {   // a prefix
            if (nameLen >= len - 1 && !strncmp(name, f, len - 1)) return true;
        } else if (!strncmp(name, f, len) && (!name[len] || !strcmp(name + len, "_clear"))) {
            return true;
        }
        if (!end) break;
        f = end + 1;
    }
    return false;
}

bool wizardAutoStart(const Config& c, bool shownThisSession, bool onOwnAp) { return !c.setupDone && !shownThisSession && !onOwnAp; }

void wizardCookieValue(uint32_t bootId, char* out, size_t len)
{
    snprintf(out, len, "wnSetup=%08lx", (unsigned long)bootId);
}

bool wizardCookieShown(const char* h, uint32_t bootId)
{
    if (!h) return false;
    char want[20];
    wizardCookieValue(bootId, want, sizeof(want));
    const size_t n = strlen(want);
    for (const char* p = h; *p;) {
        while (*p == ' ' || *p == ';') p++;   // "a=1; b=2"
        const char* end = strchr(p, ';');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == n && !strncmp(p, want, n)) return true;
        if (!end) break;
        p = end;
    }
    return false;
}

bool wizardOpenAccess(const Config& c) { return !c.webAdminPass[0] && !c.setupDone; }

bool wizardPasswordWindow(const Config& c, bool powerOnBoot, uint32_t uptimeMs)
{
    return !c.webAdminPass[0] && c.setupDone && powerOnBoot && uptimeMs < WIZ_PW_WINDOW_MS;
}
