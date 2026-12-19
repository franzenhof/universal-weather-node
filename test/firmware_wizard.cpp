// Setup wizard (src/setup_wizard.cpp): steps, auto start, open access while
// no password is set, parameter 58, the stored-flag default for existing nodes.
#include "setup_wizard.h"
#include "params.h"
#include "globals.h"
#include <cassert>
#include <cstring>

int main()
{
    // steps 1..8, clamped
    assert(wizardClampStep(0) == 1 && wizardClampStep(-5) == 1 && wizardClampStep(3) == 3 && wizardClampStep(9) == WIZ_STEPS && WIZ_STEPS == 8);
    assert(!strcmp(wizardStepFields(1), "uilang,rfband") && !strcmp(wizardStepFields(WIZ_PW_STEP), "webadminpw"));
    assert(wizardFieldAllowed(1, "rfband") && !wizardFieldAllowed(2, "rfband"));   // region before the sensor search
    assert(!strcmp(wizardStepFields(WIZ_STEPS), "") && !strcmp(wizardStepFields(0), "") && !strcmp(wizardStepFields(99), ""));
    assert(strstr(wizardStepFields(4), "altitude") && strstr(wizardStepFields(7), "mqtthost") && strstr(wizardStepFields(7), "loxport"));
    // step 3 (what is connected) is read-only: no field, an open POST carries nothing but the form's own
    assert(!strcmp(wizardStepFields(3), "") && !wizardFieldAllowed(3, "devname") && !wizardFieldAllowed(3, "winden") && wizardFieldAllowed(3, "form"));

    // an open wizard POST: only its step's fields (secret "_clear" boxes, prefixes) and the form's own
    assert(wizardFieldAllowed(1, "uilang") && wizardFieldAllowed(1, "form") && wizardFieldAllowed(1, "wizard"));
    assert(wizardFieldAllowed(1, "wstep") && wizardFieldAllowed(2, "wstay"));
    assert(!wizardFieldAllowed(1, "devname") && !wizardFieldAllowed(1, "updateurl") && !wizardFieldAllowed(1, "uilan"));
    assert(!wizardFieldAllowed(1, "uilangx") && !wizardFieldAllowed(1, ""));
    assert(wizardFieldAllowed(2, "rfname_0A1B2C3D") && wizardFieldAllowed(2, "rfproto") && !wizardFieldAllowed(2, "rfnames"));
    assert(wizardFieldAllowed(7, "mqttpass") && wizardFieldAllowed(7, "mqttpass_clear") && wizardFieldAllowed(7, "loxport"));
    assert(!wizardFieldAllowed(7, "mqttcacert") && !wizardFieldAllowed(7, "webadminpw") && !wizardFieldAllowed(7, "mqttpass_x"));
    assert(!wizardFieldAllowed(WIZ_STEPS, "uilang") && !wizardFieldAllowed(0, "uilang") && wizardFieldAllowed(0, "form"));

    // step 3: the PCB's inputs are listed with a PCB and the input on; "nothing connected" = no input listed, no probe / chip
    assert(wizardInputListed(true, 1) && !wizardInputListed(true, 0) && !wizardInputListed(false, 1));
    assert(wizardNothingConnected(false, false, false) && !wizardNothingConnected(true, false, false));
    assert(!wizardNothingConnected(false, true, false) && !wizardNothingConnected(false, false, true));

    // a new node: wizard once per browser session, open while no password
    Config c;
    assert(c.setupDone == 0 && !c.webAdminPass[0]);
    assert(wizardAutoStart(c, false) && !wizardAutoStart(c, true));
    assert(!wizardAutoStart(c, false, true));   // a phone on the own access point: the dashboard
    assert(wizardOpenAccess(c));
    // a password closes the open access (Digest from then on), the wizard is still offered
    strcpy(c.webAdminPass, "secret");
    assert(!wizardOpenAccess(c) && wizardAutoStart(c, false));
    // done (finished or dismissed): never again by itself, settings locked as before without a password
    c.webAdminPass[0] = '\0';
    c.setupDone = 1;
    assert(!wizardAutoStart(c, false) && !wizardOpenAccess(c));
    // TODO 70: then the password step opens for 15 min after a power-on only (not after a software restart / crash)
    assert(wizardPasswordWindow(c, true, 0) && wizardPasswordWindow(c, true, WIZ_PW_WINDOW_MS - 1));
    assert(!wizardPasswordWindow(c, true, WIZ_PW_WINDOW_MS) && !wizardPasswordWindow(c, false, 1000));
    strcpy(c.webAdminPass, "secret");
    assert(!wizardPasswordWindow(c, true, 1000));   // a password set: Digest as always
    c.webAdminPass[0] = '\0';
    c.setupDone = 0;
    assert(!wizardPasswordWindow(c, true, 1000));   // setup not done: the whole wizard is open anyway
    c.setupDone = 1;

    // the wizard cookie belongs to one start: another start's value (also the
    // old fixed "wnSetup=1") does not count, the exact cookie among others does
    {
        char v[20];
        wizardCookieValue(0x1a2b3c4dU, v, sizeof(v));
        assert(!strcmp(v, "wnSetup=1a2b3c4d"));
        assert(wizardCookieShown("wnSetup=1a2b3c4d", 0x1a2b3c4dU));
        assert(wizardCookieShown("wnLang=de; wnSetup=1a2b3c4d; wnDev=fr", 0x1a2b3c4dU));
        assert(wizardCookieShown("wnLang=de;wnSetup=1a2b3c4d", 0x1a2b3c4dU));
        assert(!wizardCookieShown("wnSetup=1a2b3c4d", 0x1a2b3c4eU));   // a restart since
        assert(!wizardCookieShown("wnSetup=1", 1));                     // the old fixed value
        assert(!wizardCookieShown("wnSetup=1a2b3c4dx", 0x1a2b3c4dU));
        assert(!wizardCookieShown("xwnSetup=1a2b3c4d", 0x1a2b3c4dU));
        assert(!wizardCookieShown("", 0x1a2b3c4dU) && !wizardCookieShown(nullptr, 0x1a2b3c4dU));
        assert(wizardCookieShown("wnSetup=00000001", 1));
    }

    // parameter 58: offer the wizard again / mark it done
    gCfg.setupDone = 1;
    assert(applyParam(PARAM_SETUP_DONE, 0) && gCfg.setupDone == 0);
    assert(!applyParam(PARAM_SETUP_DONE, 2) && gCfg.setupDone == 0);
    assert(applyParam(PARAM_SETUP_DONE, 1) && gCfg.setupDone == 1);
    return 0;
}
