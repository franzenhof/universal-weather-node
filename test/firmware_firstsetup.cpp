// The decisions of the first start (src/first_setup.h): altitude, setup access point, display, signal words.
#include "first_setup.h"
#include <cassert>

int main()
{
    // ---- R-4: altitude ----
    assert(!altitudeKnown(ALTITUDE_UNSET) && altitudeKnown(0) && altitudeKnown(560) && altitudeKnown(4000));
    assert(altitudeAtLoad(true, 123, true) == 123 && altitudeAtLoad(true, 0, false) == 0);          // a stored altitude is always kept (0 = sea level)
    assert(altitudeAtLoad(true, ALTITUDE_UNSET, true) == ALTITUDE_UNSET);                           // stored "none" stays none
    assert(altitudeAtLoad(false, ALTITUDE_UNSET, false) == ALTITUDE_UNSET);                         // a fresh node: none
    assert(altitudeAtLoad(false, ALTITUDE_UNSET, true) == ALTITUDE_OLD_DEFAULT && ALTITUDE_OLD_DEFAULT == 560);   // an update: the old default once

    // ---- R-1 / F8: the setup access point on the first start ----
    assert(setupAccessAutoOpen(false) && !setupAccessAutoOpen(true, true, true));
    assert(setupAccessAutoOpen(true, true, false));                          // a setup left after a step, no Wi-Fi stored: open again
    assert(!setupAccessAutoOpen(true, true, true));                   // a network stored: the node joins it
    assert(!setupAccessAutoOpen(true, false, false));                 // Wi-Fi off (LoRa only): PRG 3 s
    assert(setupAccessAutoOpen(true, true, false));                          // set up, but no network stored (e.g. lost): open, the only way in

    // ---- R-9: display and address line ----
    assert(displayStaysOn(0, false, false) && displayStaysOn(2, false, true) && displayStaysOn(1, false, true));   // setup not done: on, even at night
    assert(!displayStaysOn(0, true, false) && !displayStaysOn(2, true, false));                    // done: the display mode decides
    assert(displayStaysOn(1, true, false) && !displayStaysOn(1, true, true));                      // "always on" outside the night hours
    assert(displayStaysOn(0, true, true, true) && displayStaysOn(2, true, false, true));             // the setup access point: on (its password is only there)
    assert(setupLine(false, true, true, false, true) == SETUP_LINE_OPEN_ADDRESS);
    assert(setupLine(false, true, false, false, false) == SETUP_LINE_NO_WIFI);                     // no Wi-Fi stored, no own AP
    assert(setupLine(false, true, false, false, true) == SETUP_LINE_NORMAL);                       // stored: "connecting..."
    assert(setupLine(false, true, false, true, false) == SETUP_LINE_NORMAL);                       // the own AP is the way in
    assert(setupLine(true, true, true, false, true) == SETUP_LINE_NORMAL && setupLine(false, false, false, false, false) == SETUP_LINE_NORMAL);

    // ---- R-10: signal words ----
    assert(wizSignalGood(-60.0f) && wizSignalGood(-85.0f) && !wizSignalGood(-85.5f) && !wizSignalGood(-110.0f));
    return 0;
}
