#pragma once
// Board sensors (Settings -> Sensors -> Board sensors, docs/settings.md#board-sensors):
// the DS18B20 probes on the 1-Wire bus and the I2C chips, each with a name and
// a custom ID - like the ★ wireless / network sensors, but in Config.
//
// DS18B20 probes keep a fixed **probe slot** 1..BS_PROBES, bound to the
// probe's ROM code (Config::probeRom): a probe found again gets its slot back,
// a new one takes the first free slot - so adding or pulling a probe never
// renumbers the others, and everything that refers to "probe n" (extra values
// ds1..ds3, custom series, virtual sensors, JSON ds18b20[], LoRaWAN, heater)
// keeps its probe. A slot stays bound while its probe is away (it delivers no
// value) until it is cleared in the settings ("forget").
//
// The custom ID is also the value name in placeholders and formulas:
// "<id>_temp" (probe), "<id>_temp / _hum / _press / _lux" (a chip, the values
// it delivers as the board's air sensor). Empty stored ID = the default:
// "ds1".."ds3" for the probes, the chip name in lower case ("bme280").
// Pure code, host-tested (test/firmware_boardsensors.cpp).
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

constexpr int BS_PROBES    = 3;    // probe slots = MAX_SENSORS_PER_BUS (sensors.h)
constexpr int BS_FOUND_MAX = 8;    // probes looked at per bus search
constexpr size_t BS_NAME_MAX = 24; // like the ★ display name
constexpr size_t BS_ID_MAX   = 16; // like the ★ custom ID

// ROM code bytes (family code first) <-> one number (family code in the top byte).
inline uint64_t bsRomPack(const uint8_t rom[8])
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | rom[i];
    return v;
}
inline void bsRomUnpack(uint64_t v, uint8_t rom[8])
{
    for (int i = 7; i >= 0; i--) { rom[i] = (uint8_t)v; v >>= 8; }
}
// "28-FF641E0F1B2C3D" style text (family - the rest), for the settings page.
inline void bsRomText(uint64_t v, char* out, size_t len)
{
    snprintf(out, len, "%02X-%014llX", (unsigned)(v >> 56), (unsigned long long)(v & 0x00FFFFFFFFFFFFFFULL));
}

// Binds the probes found on the bus to slots. slots[i]: ROM bound to slot i
// (0 = free). found[0..n): ROM codes of this search. slotOf[k] = slot of
// found[k], -1 = no free slot (more probes than slots). Returns true when a
// new probe took a slot (the caller saves Config::probeRom).
inline bool bsAssignProbes(uint64_t slots[BS_PROBES], const uint64_t* found, int n, int* slotOf)
{
    bool changed = false;
    for (int k = 0; k < n; k++) {
        slotOf[k] = -1;
        for (int s = 0; s < BS_PROBES && slotOf[k] < 0; s++) if (found[k] && slots[s] == found[k]) slotOf[k] = s;   // the first, should a ROM be bound twice
    }
    for (int k = 0; k < n; k++) {   // new probes, in bus order, into the first free slots
        if (slotOf[k] >= 0 || !found[k]) continue;
        for (int s = 0; s < BS_PROBES; s++) {
            if (slots[s]) continue;
            slots[s] = found[k];
            slotOf[k] = s;
            changed = true;
            break;
        }
    }
    return changed;
}

// Consecutive measuring cycles in which a probe that was found on the bus still failed to read (bad CRC);
// a good read starts again at 0. Saturates, so a long-dead probe cannot wrap.
inline uint16_t bsFailCycles(uint16_t prev, bool readOk)
{
    if (readOk) return 0;
    return prev < 65535 ? prev + 1 : prev;
}

// DS18B20: the probes are read only after the datasheet's conversion time (12 bits: at most 750 ms, + a margin), never on the
// bus's "conversion done": some probes (copies) report done at once and then hand out a scratchpad with a bad CRC
// (.107 2026-12-24: done after 0-1 ms in 126 of 128 cycles; read after 800 ms: no bad CRC in 127 reads).
constexpr uint32_t BS_DS_CONVERSION_MS = 760;
inline bool bsDsReadable(uint32_t elapsedMs) { return elapsedMs >= BS_DS_CONVERSION_MS; }
// A "done" this early cannot be a real 12-bit conversion (the fastest, 9 bits, takes ~94 ms): the log says once that a probe
// on the bus reports done too early and that it is read after the conversion time anyway.
constexpr uint32_t BS_DS_EARLY_MS = 50;
inline bool bsDsEarlyDone(uint32_t elapsedMs, bool busDone) { return busDone && elapsedMs < BS_DS_EARLY_MS; }

// Samples in a row an I2C chip that was found before (since boot / the last bus search) has not answered; 0 while it is
// there or was never found.
inline uint16_t bsMissCycles(uint16_t prev, bool present, bool seen)
{
    if (present || !seen) return 0;
    return bsFailCycles(prev, false);
}

// The effective custom ID of probe slot s (0-based) / of a chip.
inline void bsProbeId(const char* stored, int s, char* out, size_t len)
{
    if (stored && stored[0]) snprintf(out, len, "%s", stored);
    else snprintf(out, len, "ds%d", s + 1);
}
inline void bsChipId(const char* stored, const char* chipName, char* out, size_t len)
{
    if (stored && stored[0]) { snprintf(out, len, "%s", stored); return; }
    size_t i = 0;
    for (; chipName && chipName[i] && i + 1 < len; i++) out[i] = (char)tolower((unsigned char)chipName[i]);
    if (len) out[i < len ? i : len - 1] = '\0';
}
