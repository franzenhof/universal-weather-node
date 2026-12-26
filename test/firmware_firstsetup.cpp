// The decisions of the first start (src/first_setup.h): setup portal and display.
#include "first_setup.h"
#include <cassert>

int main()
{
    // ---- R-1: the portal ----
    assert(portalAutoOpen(false) && !portalAutoOpen(true));
    assert(portalTimeoutSec(false) == 0);          // nothing ever saved: no timeout
    assert(portalTimeoutSec(true) == 180);         // by hand later: the safety timeout
    assert(!portalNowProvisioned(false, false, false));   // timeout / left without saving: portal again at the next start
    assert(portalNowProvisioned(false, true, false) && portalNowProvisioned(false, false, true) && portalNowProvisioned(false, true, true));
    assert(portalNowProvisioned(true, false, false));     // once saved, always saved (a later timeout does not undo it)

    // ---- R-9: display and address line ----
    assert(displayStaysOn(0, false, false) && displayStaysOn(2, false, true) && displayStaysOn(1, false, true));   // setup not done: on, even at night
    assert(!displayStaysOn(0, true, false) && !displayStaysOn(2, true, false));                    // done: the display mode decides
    assert(displayStaysOn(1, true, false) && !displayStaysOn(1, true, true));                      // "always on" outside the night hours
    assert(setupLine(false, true, true, true) == SETUP_LINE_OPEN_ADDRESS);
    assert(setupLine(false, true, false, false) == SETUP_LINE_NO_WIFI);                            // no Wi-Fi stored
    assert(setupLine(false, true, false, true) == SETUP_LINE_NORMAL);                              // stored: "connecting..."
    assert(setupLine(true, true, true, true) == SETUP_LINE_NORMAL && setupLine(false, false, false, false) == SETUP_LINE_NORMAL);
    return 0;
}
