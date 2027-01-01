// Setup wizard (src/setup_wizard.cpp): steps, auto start, open access while
// no password is set, parameter 58, the stored-flag default for existing nodes.
#include "setup_wizard.h"
#include "params.h"
#include "globals.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main()
{
    // steps 1..8, clamped
    assert(wizardClampStep(0) == 1 && wizardClampStep(-5) == 1 && wizardClampStep(3) == 3 && wizardClampStep(9) == WIZ_STEPS && WIZ_STEPS == 8);
    assert(!strcmp(wizardStepFields(1), "uilang") && !strcmp(wizardStepFields(WIZ_PW_STEP), "webadminpw") && WIZ_PW_STEP == 2);
    assert(wizardFieldAllowed(6, "rfband") && !wizardFieldAllowed(1, "rfband"));   // the band with the sensor search
    assert(!strcmp(wizardStepFields(WIZ_STEPS), "") && !strcmp(wizardStepFields(0), "") && !strcmp(wizardStepFields(99), ""));
    assert(strstr(wizardStepFields(4), "altitude") && strstr(wizardStepFields(3), "wnet") && strstr(wizardStepFields(3), "wifissid") && strstr(wizardStepFields(3), "appass"));
    assert(!strstr(wizardStepFields(3), "mqtt") && !strstr(wizardStepFields(3), "awk"));   // the outputs: Settings -> Outputs, not the open wizard
    // step 3 (what is connected) is read-only: no field, an open POST carries nothing but the form's own
    assert(!strcmp(wizardStepFields(7), "") && !wizardFieldAllowed(7, "devname") && !wizardFieldAllowed(7, "winden") && wizardFieldAllowed(7, "form"));

    // an open wizard POST: only its step's fields (secret "_clear" boxes, prefixes) and the form's own
    assert(wizardFieldAllowed(1, "uilang") && wizardFieldAllowed(1, "form") && wizardFieldAllowed(1, "wizard"));
    assert(wizardFieldAllowed(1, "wstep") && wizardFieldAllowed(6, "wstay"));
    assert(!wizardFieldAllowed(1, "devname") && !wizardFieldAllowed(1, "updateurl") && !wizardFieldAllowed(1, "uilan"));
    assert(!wizardFieldAllowed(1, "uilangx") && !wizardFieldAllowed(1, ""));
    assert(wizardFieldAllowed(6, "rfname_0A1B2C3D") && wizardFieldAllowed(6, "rfproto") && !wizardFieldAllowed(6, "rfnames"));
    assert(wizardFieldAllowed(3, "wifipass") && wizardFieldAllowed(3, "wifipass_clear") && wizardFieldAllowed(3, "apssid"));
    assert(!wizardFieldAllowed(3, "mqttpass") && !wizardFieldAllowed(3, "webadminpw") && !wizardFieldAllowed(3, "wifipass_x") && !wizardFieldAllowed(3, "wifinotest"));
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
        // the wizard session (set with the admin password in the open wizard): the exact cookie, never an empty one
        assert(cookieHas("wnLang=de; wnWiz=00ff00ff12345678", "wnWiz=00ff00ff12345678"));
        assert(!cookieHas("wnWiz=00ff00ff1234567", "wnWiz=00ff00ff12345678") && !cookieHas("xwnWiz=00ff00ff12345678", "wnWiz=00ff00ff12345678"));
        assert(!cookieHas("wnWiz=", "") && !cookieHas(nullptr, "wnWiz=1") && !cookieHas("a=1", nullptr));
        // the login form's "next" (setup access point of a set-up node): only a path of the node itself
        assert(loginNextSafe("/api/settings?tab=system") && loginNextSafe("/") && loginNextSafe("/setup?step=3"));
        assert(!loginNextSafe("//evil.example/") && !loginNextSafe("/\\evil.example") && !loginNextSafe("http://evil.example/"));
        assert(!loginNextSafe("/x?u=http://a") && !loginNextSafe("/a\r\nSet-Cookie: x=1") && !loginNextSafe("") && !loginNextSafe(nullptr));
        assert(!loginNextSafe("settings") && !loginNextSafe("/setup/login"));
        assert(wizardCookieShown("wnLang=de;wnSetup=1a2b3c4d", 0x1a2b3c4dU));
        assert(!wizardCookieShown("wnSetup=1a2b3c4d", 0x1a2b3c4eU));   // a restart since
        assert(!wizardCookieShown("wnSetup=1", 1));                     // the old fixed value
        assert(!wizardCookieShown("wnSetup=1a2b3c4dx", 0x1a2b3c4dU));
        assert(!wizardCookieShown("xwnSetup=1a2b3c4d", 0x1a2b3c4dU));
        assert(!wizardCookieShown("", 0x1a2b3c4dU) && !wizardCookieShown(nullptr, 0x1a2b3c4dU));
        assert(wizardCookieShown("wnSetup=00000001", 1));
    }

    // open wizard: only by an IP address or by the node's own name (DNS rebinding, wizardHostAllowed)
    {
        const char* hn = "uwn-node1";
        for (const char* ok : { "192.168.1.50", "192.168.1.50:80", "10.0.0.1:8080", "255.255.255.255", "[fe80::1]", "[::1]:80", "[2001:db8::1234]:8080", "[::ffff:10.0.0.1]",
                                "uwn-node1", "uwn-node1:80", "UWN-Node1", "uwn-node1.local", "uwn-node1.local:80", "uwn-node1.fritz.box", "uwn-node1.fritz.box:8080",
                                "uwn-node1.evil.example" })   // the last: first label is ours (documented in setup_wizard.h)
            if (!wizardHostAllowed(ok, hn)) { printf("should be allowed: %s\n", ok); return 1; }
        for (const char* bad : { "", "evil.example", "evil.example:80", "uwn-node2", "uwn-node10.local", "uwn-node", "x.uwn-node1.local", "evil.uwn-node1",
                                 "256.1.1.1", "1.2.3", "1.2.3.4.5", "1.2.3.", "192.168.1.50:", "192.168.1.50:80x", "[]", "[fe80::1", "[fe80::1]x", "[fe80::1]:", "[xyz]",
                                 "fe80::1", ":80", "localhost", "uwn-node1:abc", " uwn-node1" })
            if (wizardHostAllowed(bad, hn)) { printf("should be refused: '%s'\n", bad); return 1; }
        assert(!wizardHostAllowed(nullptr, hn));
        assert(wizardHostAllowed("192.168.1.50", nullptr) && !wizardHostAllowed("uwn-node1", nullptr) && !wizardHostAllowed("uwn-node1", ""));
    }

    // parameter 58: offer the wizard again / mark it done
    gCfg.setupDone = 1;
    assert(applyParam(PARAM_SETUP_DONE, 0) && gCfg.setupDone == 0);
    assert(!applyParam(PARAM_SETUP_DONE, 2) && gCfg.setupDone == 0);
    assert(applyParam(PARAM_SETUP_DONE, 1) && gCfg.setupDone == 1);
    return 0;
}
