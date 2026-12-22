#pragma once
// A full-screen text on the OLED outside the normal screen cycle (battery guard, config portal): clear, the lines at their
// row positions, show. wakeUp = switch the display on first (it may be off).
#include <stddef.h>
#include <stdint.h>

void displayTakeover(const char* const* lines, const int16_t* rowY, size_t n, bool wakeUp);
