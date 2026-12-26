#pragma once
// The decisions of the first start of a new node, pure (host-tested in test/firmware_firstsetup.cpp).

// ---- Setup portal (R-1): open by itself, and for how long ----
// "provisioned" = something was actually saved (Wi-Fi or the settings form); a timeout or leaving the portal does not count.
inline bool portalAutoOpen(bool provisioned) { return !provisioned; }
// Seconds without any request until the portal closes by itself; 0 = never (as long as nothing was ever saved: the beginner reads the
// guide, walks to the node ...). A portal opened by hand (PRG 3 s) keeps the safety timeout.
inline int portalTimeoutSec(bool provisioned) { return provisioned ? 180 : 0; }
inline bool portalNowProvisioned(bool wasProvisioned, bool wifiSaved, bool settingsSaved) { return wasProvisioned || wifiSaved || settingsSaved; }

// ---- Display until the setup wizard is finished (R-9) ----
// Stays on like "always on" (also in the night hours: a node that is being set up must show where it is).
inline bool displayStaysOn(int dispMode, bool setupDone, bool night) { return !setupDone || (dispMode == 1 && !night); }
enum SetupLine { SETUP_LINE_NORMAL = 0, SETUP_LINE_OPEN_ADDRESS, SETUP_LINE_NO_WIFI };
// What the two bottom lines of the classic screen say before the setup is done: the address to open, or that no Wi-Fi is set.
// (This line has no access point of its own: the node's AP exists only while the setup portal is open.)
inline SetupLine setupLine(bool setupDone, bool wifiEn, bool connected, bool wifiStored)
{
    if (setupDone || !wifiEn) return SETUP_LINE_NORMAL;
    if (connected) return SETUP_LINE_OPEN_ADDRESS;
    if (!wifiStored) return SETUP_LINE_NO_WIFI;
    return SETUP_LINE_NORMAL;
}
