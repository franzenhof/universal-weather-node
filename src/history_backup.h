#pragma once
// History backup file (Settings -> System -> History backup): one binary file
// with the measurement data that is not part of the settings backup - the
// three history tiers (5 min / 1 h / days, with the recorded values' columns),
// the records, the rain statistics (today, yesterday, week / month / year
// incl. their start values) and the counters (★ rain / heater, lightning,
// meters: totals and periods).
// Each section is the blob its store keeps in flash (same bytes, same
// version rules), so a restore only writes them back and restarts; the
// stores load them as after any start.
//
//   header  32 bytes: "UWHB", u8 version (1), u8 0, u16 section count,
//           u32 created (epoch s), char firmware[20] (0-padded)
//   section 8 bytes: u8 tag, u8 0, u16 0, u32 length; then the blob
//   trailer u32 CRC-32 (IEEE) over everything before it
// Little endian. Unknown tags are skipped (a later version 1 file may add
// sections); a higher version is refused.
//
// Host-tested (test/firmware_historybackup.cpp).
#include <stddef.h>
#include <stdint.h>

constexpr uint8_t  HB_VERSION        = 1;
constexpr size_t   HB_HEADER         = 32;
constexpr size_t   HB_SECTION_HEADER = 8;
constexpr size_t   HB_TRAILER        = 4;
constexpr size_t   HB_FW_LEN         = 20;
constexpr size_t   HB_MAX_SIZE       = 512 * 1024;   // the history alone is at most ~201 kB
constexpr int      HB_MAX_SECTIONS   = 16;

enum HbTag : uint8_t {
    HB_TIER_FINE = 1, HB_TIER_HOURLY = 2, HB_TIER_DAILY = 3,   // HistoryTier + 1
    HB_RECORDS = 4, HB_RAIN = 5, HB_TOTALS = 6,
    HB_VRECORDS = 7,   // the per-value records (records.h "v2"); HB_RECORDS keeps the station's part in the old layout
    // the counter store (counter_store.h "ctotals"/"v1", with its version byte): every counter with its periods. HB_TOTALS keeps
    // the ★ rain / heater totals in the 4.0.x layout; a restore takes it only from a file without HB_CTOTALS.
    HB_CTOTALS = 8,
};

struct HbSection { uint8_t tag; const uint8_t* data; uint32_t len; };

uint32_t hbCrc32(const uint8_t* p, size_t n, uint32_t crc = 0);

// Building into out (cap bytes): begin, add each section, finish. Every call
// returns the new length, 0 = does not fit (out stays unusable).
size_t hbBegin(uint8_t* out, size_t cap, uint32_t createdEpoch, const char* firmware);
size_t hbAdd(uint8_t* out, size_t cap, size_t pos, uint8_t tag, const uint8_t* data, uint32_t len);
size_t hbFinish(uint8_t* out, size_t cap, size_t pos);

enum HbParse : uint8_t { HB_OK = 0, HB_INVALID, HB_NEWER };
// Checks magic, version, CRC and the section bounds; sections[] point into in.
// A tag twice = invalid.
HbParse hbParse(const uint8_t* in, size_t n, HbSection sections[HB_MAX_SECTIONS], int& count,
                uint32_t& createdEpoch, char firmware[HB_FW_LEN + 1]);
