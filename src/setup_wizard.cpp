#include "setup_wizard.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

namespace {
const char* const FIELDS[WIZ_STEPS] = {
    "uilang",                                                   // 1 language
    "webadminpw",                                               // 2 admin password (the setup access point is open: first)
    "wnet,wifissid,wifipass,apssid,appass",                     // 3 network (Wi-Fi, own access point or none)
    "devname,lat,lon,altitude,tz",                              // 4 location (from here on optional: Settings has it all)
    "unitsys,windunit,cbunit",                                         // 5 units
    "rfband,rfen,rfproto,rfname_*",                             // 6 wireless station: band, then the sensors (late: heard meanwhile)
    "",                                                         // 7 what is connected (read-only)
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
    char want[20];
    wizardCookieValue(bootId, want, sizeof(want));
    return cookieHas(h, want);
}

bool loginNextSafe(const char* n)
{
    if (!n || n[0] != '/' || n[1] == '/' || n[1] == '\\') return false;
    if (strstr(n, "://") || strchr(n, '\r') || strchr(n, '\n') || strchr(n, '\\')) return false;
    return strncmp(n, "/setup/login", 12) != 0;
}

bool cookieHas(const char* h, const char* want)
{
    if (!h || !want || !*want) return false;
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

namespace {
bool allDigits(const char* p, size_t n)
{
    if (!n) return false;
    for (size_t i = 0; i < n; i++) if (!isdigit((unsigned char)p[i])) return false;
    return true;
}
bool ipv4(const char* p, size_t n)   // four decimal parts 0..255
{
    int parts = 0;
    size_t i = 0;
    while (i <= n) {
        size_t j = i;
        while (j < n && p[j] != '.') j++;
        if (!allDigits(p + i, j - i) || j - i > 3) return false;
        int v = 0;
        for (size_t k = i; k < j; k++) v = v * 10 + (p[k] - '0');
        if (v > 255) return false;
        parts++;
        if (j == n) break;
        i = j + 1;
    }
    return parts == 4;
}
}

bool wizardHostAllowed(const char* h, const char* hostname)
{
    if (!h || !h[0]) return false;
    const size_t len = strlen(h);
    if (h[0] == '[') {   // [v6] with an optional :port
        const char* close = strchr(h, ']');
        if (!close || close == h + 1) return false;
        for (const char* c = h + 1; c < close; c++) if (!isxdigit((unsigned char)*c) && *c != ':' && *c != '.') return false;
        const char* rest = close + 1;
        return !*rest || (*rest == ':' && allDigits(rest + 1, strlen(rest + 1)));
    }
    size_t n = len;
    const char* colon = strrchr(h, ':');
    if (colon) {
        if (!allDigits(colon + 1, strlen(colon + 1))) return false;
        n = (size_t)(colon - h);
    }
    if (!n) return false;
    if (ipv4(h, n)) return true;
    if (!hostname || !hostname[0]) return false;
    size_t label = 0;
    while (label < n && h[label] != '.') label++;
    return label == strlen(hostname) && !strncasecmp(h, hostname, label);
}
