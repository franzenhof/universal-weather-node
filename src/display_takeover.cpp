#include "display_takeover.h"
#include "oled_display.h"   // display

void displayTakeover(const char* const* lines, const int16_t* rowY, size_t n, bool wakeUp)
{
    if (wakeUp) display.displayOn();
    display.clear();
    for (size_t i = 0; i < n; i++) display.drawString(0, rowY[i], lines[i]);
    display.display();
}
