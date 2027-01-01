#pragma once
// Setup wizard (/setup, web_api.cpp): the first-run guide after the node
// joined the Wi-Fi. Steps and the settings fields each one posts to
// POST /api/settings (the normal settings handler validates them - there is
// no second validation path); host-tested (test/firmware_wizard.cpp,
// test/wizard.test.js checks every field against the settings handler).
#include "config.h"
#include <stddef.h>
#include <stdint.h>

// 1 language, 2 admin password, 3 network - a setup stopped after these leaves a protected, reachable node; 4 location, 5 units,
// 6 wireless station (late: its sensors were heard meanwhile), 7 what is connected, 8 summary
constexpr int WIZ_STEPS = 8;
constexpr int WIZ_PW_STEP = 2; // the password step: the open-access warning shows on the steps before it

// Comma-separated field names step n (1..WIZ_STEPS) posts ("" = none);
// "name*" = every field starting with "name".
const char* wizardStepFields(int step);
// A field an open wizard POST of step n may carry: one of the step's fields,
// a secret field's "<name>_clear" box, or the form's own (form, wizard,
// wstep, wstay). An open POST with any other field is refused.
bool wizardFieldAllowed(int step, const char* name);
int wizardClampStep(int step);

// The dashboard sends the visitor to the wizard: not done yet, not already
// shown in this browser session (cookie wnSetup), and not a visitor on the
// own access point (a pilot's phone: the dashboard, never the admin login); onOwnAp = the permanent one (the setup access point counts as not).
bool wizardAutoStart(const Config& c, bool shownThisSession, bool onOwnAp = false);
// The cookie wnSetup holds an ID of this start (random per boot): after any
// restart (a reset, "Erase everything") the wizard is offered again, also to
// a browser that saw it before. wizardCookieShown(): the Cookie header holds
// exactly this start's value. wizardCookieValue(): "wnSetup=<8 hex digits>".
bool wizardCookieShown(const char* cookieHeader, uint32_t bootId);
void wizardCookieValue(uint32_t bootId, char* out, size_t len);
// The Cookie header holds exactly the cookie `want` ("name=value"); false for an empty want.
bool cookieHas(const char* cookieHeader, const char* want);
// Where the login form may send the browser on (its "next"): a path of the node itself ("/..."), never another site
// ("//host", "/\\host", a scheme), no header injection (CR / LF), not the login itself.
bool loginNextSafe(const char* next);
// The wizard (and the fields of the step it posts, wizardFieldAllowed())
// may be used without the admin password: only while none is set and the
// setup is not done - the first setup of a new node, like the open
// settings of a new node. Otherwise the normal Digest login applies.
bool wizardOpenAccess(const Config& c);
// Host header of a request that may use the open wizard / password step (no admin password yet): an IP address (v4, or [v6]) or a
// name whose FIRST label is this node's host name (uwn-node1, uwn-node1.local, uwn-node1.fritz.box), each with an optional :port.
// Against DNS rebinding: a page on another origin cannot reach the open wizard through a name of its own that it points at the
// node's address. A name like uwn-node1.evil.example passes - its first label is ours - but the attacker would have to know the
// user's host name AND own a domain with that first label (and the node answers the real address only); the login that follows
// the password step is what protects the node after that. Host-tested (test/firmware_wizard.cpp).
bool wizardHostAllowed(const char* hostHeader, const char* hostname);

// TODO 70: setup finished without an admin password = the settings are locked. During the first
// WIZ_PW_WINDOW_MS after a power-on (unplugging = someone at the node; a restart by software, a
// crash or a watchdog does not count) the password step - only that step - is open without a login.
constexpr uint32_t WIZ_PW_WINDOW_MS = 15UL * 60UL * 1000UL;
bool wizardPasswordWindow(const Config& c, bool powerOnBoot, uint32_t uptimeMs);

// Step 3 "What is connected?" (read-only, posts nothing): the PCB's wind and
// rain inputs are listed while the board has them and they are switched on;
// "nothing connected" (a hint instead of an empty list) = no PCB input listed
// and no DS18B20 probe / I2C chip found.
inline bool wizardInputListed(bool pcb, int inputEn) { return pcb && inputEn != 0; }
inline bool wizardNothingConnected(bool windListed, bool rainListed, bool anyBoardSensor)
{
    return !windListed && !rainListed && !anyBoardSensor;
}
