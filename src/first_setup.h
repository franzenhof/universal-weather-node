#pragma once
// The decisions of the first start of a new node, pure (host-tested in test/firmware_firstsetup.cpp).

// ---- Altitude (R-4): a new node has none, the sea-level pressure is not computed until one is entered ----
constexpr int ALTITUDE_UNSET = -1;       // Config::altitudeM of a node that never stored an altitude (valid altitudes are 0..4000)
constexpr int ALTITUDE_OLD_DEFAULT = 560; // what the firmware up to 4.1.17 assumed for a node without one
inline bool altitudeKnown(int altitudeM) { return altitudeM >= 0; }
// The altitude as loaded: the stored one; a node that never stored one but has other settings (= an update from before this rule,
// not a fresh node) keeps the old default once, so its sea-level pressure does not change by the update.
inline int altitudeAtLoad(bool keyStored, int stored, bool otherSettingsStored)
{
    if (keyStored) return stored;
    return otherSettingsStored ? ALTITUDE_OLD_DEFAULT : ALTITUDE_UNSET;
}

// ---- Setup access point on the first start (R-1, F8) ----
// "provisioned" = something was saved from the web interface (settings, wizard step, Wi-Fi); until then the setup access point
// (wifi_ap.h) opens by itself at every start and does not close by itself. It also opens at every start with Wi-Fi on and no
// Wi-Fi network stored (wizard finished or not): a setup left after a first step, or a network lost, would otherwise leave a
// node nobody can reach. Later it opens by PRG 3 s, the LoRaWAN downlink or MQTT.
inline bool setupAccessAutoOpen(bool provisioned, bool wifiOn = true, bool networkStored = false)
{
    return !provisioned || (wifiOn && !networkStored);   // no network to join: the setup access point is the only way in (also once set up)
}

// ---- Display until the setup wizard is finished (R-9) ----
// Stays on like "always on" (also in the night hours: a node that is being set up must show where it is) - and while the setup
// access point runs (its QR code and name are on the display).
inline bool displayStaysOn(int dispMode, bool setupDone, bool night, bool setupAp = false) { return setupAp || !setupDone || (dispMode == 1 && !night); }
enum SetupLine { SETUP_LINE_NORMAL = 0, SETUP_LINE_OPEN_ADDRESS, SETUP_LINE_NO_WIFI };
// What the two bottom lines of the classic screen say before the setup is done: the address to open, or that no Wi-Fi is set.
inline SetupLine setupLine(bool setupDone, bool wifiEn, bool connected, bool apActive, bool wifiStored)
{
    if (setupDone || !wifiEn) return SETUP_LINE_NORMAL;
    if (connected) return SETUP_LINE_OPEN_ADDRESS;
    if (!wifiStored && !apActive) return SETUP_LINE_NO_WIFI;
    return SETUP_LINE_NORMAL;
}

// ---- Wizard (R-10 a): the signal of a wireless sensor in words ----
constexpr int WIZ_SIGNAL_GOOD_DBM = -85;   // at or above: the sensor is received well (the SX1262 hears down to about -120 dBm, but below -85 gaps begin)
inline bool wizSignalGood(float dbm) { return dbm >= (float)WIZ_SIGNAL_GOOD_DBM; }
