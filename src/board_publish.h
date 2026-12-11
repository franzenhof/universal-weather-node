#pragma once
#include <stdint.h>
// Writes the board sensors' current values into the value pool (board_publish.cpp); once per measurement cycle.
void boardPublish(uint32_t nowMs);
