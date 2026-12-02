#pragma once
#include <stdint.h>
struct OneWire { explicit OneWire(int) {} uint8_t reset() { return 0; } };   // reset(): 1 = presence pulse
