#pragma once
// Logical sensors (A5c, docs/design/a5c-logical-sensors.md). Naming: "ls" in a
// function name = logical sensor; spelled-out suffixes (ByInternalId, ByCustomId,
// ByRadioId). Every ★ wireless sensor gets three identities -
//   internal ID  "L3F9A2C" - random, never changes, used for everything stored
//                inside the node; shaped unlike any custom ID, so a mix-up shows
//   custom ID    "17000008" / "garten" - proposed: the radio ID at take-over;
//                the user may change it; what other systems and placeholders see
//   display name "Garten Süd" - free text, display only
// plus the current radio ID (re-bound after a battery change) and an optional
// minimum signal (dBm). The ★ order is the order of the ★ entries in the table. No
// migration from the old ★ list (until 4.x is released, configs of dev builds are
// not carried over).
//
// One table holds every entry that owns values in the value pool: the ★ entries
// (radio sensors and network sensors) and the board entries (DS18B20 probe slots
// and I2C chips, board_table.h: sourceId = E300000x). ORDER INVARIANT: the board
// entries form a block at the FRONT, in board-index order; the ★ entries follow in
// ★ order (= Auto order / wireless numbers). A table index is therefore NOT a ★
// position: go through lsMineCount / lsMineAt / lsMinePos. lsAdd / lsAppend keep
// the invariant, lsMove moves a ★ entry only inside the ★ block, board entries are
// not movable.
// Host-tested (test/firmware_lsensors.cpp); no Arduino / NVS here.
#include <stddef.h>
#include <stdint.h>
#include <vector>
#include <type_traits>
#include <utility>
#include "storage_layout.h"
#include "tables_lock.h"

constexpr int    LS_MINE_MAX  = 32;                       // ★ entries (every non-board entry)
constexpr int    LS_BOARD_MAX = 32;                       // board entries (board_table.h: BT_COUNT <= this); the stored blob is variable-length (count byte), so raising this needs no format change
constexpr int    LS_MAX       = LS_MINE_MAX + LS_BOARD_MAX;
constexpr uint32_t LS_BOARD_ID_BASE = 0xE3000000UL;       // sourceId range of the board entries (no radio family, network (E1) or computed (E2) sensor there)
constexpr size_t LS_INTERNAL_ID_LEN  = 7;    // "L" + 6 hex
constexpr size_t LS_CUSTOM_ID_MAX  = 16;
constexpr size_t LS_DISPLAY_NAME_MAX = 24;   // = RF_NAME_MAX

struct LogicalSensor {
    char     internalId[LS_INTERNAL_ID_LEN + 1] = "";   // "" = free entry
    char     customId[LS_CUSTOM_ID_MAX + 1] = "";
    char     displayName[LS_DISPLAY_NAME_MAX + 1] = "";
    uint32_t sourceId            = 0;    // the value-pool owner: radio ID (re-bound after a battery change), network slot ID (E100000x) or board entry ID (E300000x); 0 = none
    int8_t   minRssiDbm             = 0;    // dBm, 0 = none
    uint8_t  flags               = 0;    // reserved (stored, unused: the blob layout stays)
};
inline bool lsIsBoard(const LogicalSensor& e) { return (e.sourceId & 0xFF000000UL) == LS_BOARD_ID_BASE; }

// The entries are private: a reader goes through the node's accessors (lsGet*, lsForEach, lsWithTable below), which hold
// TablesGuard; the pure helpers take a table by reference (host-tested, a local table needs no lock). Writes only through the
// mutators (lsAdd, lsRemove, lsSetCustomId, lsSetDisplayName ...), which keep the order invariant and count `gen`.
class LogicalSensorTable {
public:
    LogicalSensorTable() {}
    LogicalSensorTable(const LogicalSensorTable& o) { for (int i = 0; i < LS_MAX; i++) s_[i] = o.s_[i]; }
    LogicalSensorTable& operator=(const LogicalSensorTable& o) { if (this != &o) { for (int i = 0; i < LS_MAX; i++) s_[i] = o.s_[i]; gen_++; } return *this; }
    const LogicalSensor& operator[](int i) const { return s_[i]; }
    int count() const;                   // used entries (they are kept packed at the front)
    // Counts up whenever an entry is added or removed or its source ID changes (lsAdd, lsRemove, lsRebindRadioId, lsAppend,
    // lsUnpack, assigning a whole table): a cache of "internal ID -> source ID" (sources.cpp station bind table) is valid
    // while it matches. Not packed, not copied by the assignment (the destination counts up), ignored by lsEqual.
    uint32_t gen() const { return gen_; }
private:
    LogicalSensor s_[LS_MAX];
    uint32_t      gen_ = 0;
    friend struct LsAccess;              // lsensors.cpp: the mutators
#ifdef UWN_HOST_TEST_ACCESS
public:
    LogicalSensor (&s)[LS_MAX] = s_;     // host tests only: set a table up by hand (not compiled for the device)
#endif
};
// ★ helpers: the table index is not a ★ position (board block in front).
int lsMineCount(const LogicalSensorTable& t);           // ★ entries
int lsMineAt(const LogicalSensorTable& t, int k);       // table index of the k-th ★ entry, -1 = none
int lsMinePos(const LogicalSensorTable& t, int idx);    // ★ position of a table index, -1 = a board entry / none

// Why a custom ID is refused (nullptr = valid). Rules: 1-16 characters of
// a-z A-Z 0-9 _ -; not the shape of an internal ID ("L" + 6 hex); not a
// built-in placeholder name or the start of one ("rain" would hide
// {rain_day}); not a legacy wireless placeholder ("rf3", "rf17000008").
enum LsIdProblem : uint8_t { LS_ID_OK = 0, LS_ID_EMPTY, LS_ID_TOO_LONG, LS_ID_CHARS, LS_ID_LOOKS_INTERNAL,
                             LS_ID_LOOKS_LEGACY, LS_ID_BUILTIN, LS_ID_BUILTIN_START };
LsIdProblem lsCustomIdCheck(const char* customId);   // the reason as a code (the web page translates it)
const char* lsCustomIdProblem(const char* customId);

// Index of the entry, -1 = none. Custom IDs compare case-insensitively.
int lsFindByInternalId(const LogicalSensorTable& t, const char* internalId);
int lsFindByCustomId(const LogicalSensorTable& t, const char* customId);
// Does this custom ID still look like the default the node gave a wireless sensor: its radio ID (8 hex digits), maybe with
// a uniqueness suffix (_2, or -2 from before 4.1.6)? Also after a re-bind, when it no longer matches the radio ID.
bool lsCustomIdIsRadioDefault(const char* customId);
int lsFindBySourceId(const LogicalSensorTable& t, uint32_t sourceId);

// A new internal ID: "L" + 6 hex from rnd(), redrawn until unused.
void lsNewInternalId(const LogicalSensorTable& t, uint32_t (*rnd)(), char out[LS_INTERNAL_ID_LEN + 1]);

// Adds an entry for sourceId (custom ID = its 8-digit hex ID, made unique with
// "-2", "-3" ... if taken). A ★ entry is appended at the end, a board entry goes
// into the board block (sorted by sourceId). Returns the index, -1 = full
// (LS_MINE_MAX ★ entries / LS_BOARD_MAX board entries) or sourceId already there.
int lsAdd(LogicalSensorTable& t, uint32_t sourceId, const char* displayName, uint32_t (*rnd)());

// Changes a custom ID; false = invalid (lsCustomIdProblem) or used by another entry.
bool lsSetCustomId(LogicalSensorTable& t, int idx, const char* customId);
// Re-binds the radio ID (battery change); false = bound to another entry.
bool lsRebindRadioId(LogicalSensorTable& t, int idx, uint32_t radioId);
// Plain field setters (false = no such entry). The name is stored as given (callers clean it, rfNameClean()).
bool lsSetDisplayName(LogicalSensorTable& t, int idx, const char* name);
bool lsSetMinRssi(LogicalSensorTable& t, int idx, int8_t dbm);
// Removes an entry and closes the gap (order kept).
void lsRemove(LogicalSensorTable& t, int idx);
// Moves a ★ entry by delta (-1 up, +1 down) in the ★ order (never across a board entry; board entries stay).
void lsMove(LogicalSensorTable& t, int idx, int delta);

// true = shaped like an internal ID ("L" + 6 hex digits, upper case as drawn).
// Inline: also used by modules that do not link the table (series_def.cpp).
inline bool lsIsInternalId(const char* s)
{
    if (!s || s[0] != 'L') return false;
    for (size_t i = 1; i <= LS_INTERNAL_ID_LEN; i++) {
        const char c = s[i];
        if (i == LS_INTERNAL_ID_LEN) return c == '\0';
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    }
    return false;
}
// The bound radio IDs of the ★ entries in ★ order (board entries and entries without an ID are skipped).
std::vector<uint32_t> lsRadioIds(const LogicalSensorTable& t);

// ---- the node's table (A5c step 1) ----
// Persisted as the NVS blob "lsens" next to the Config custom IDs (config.cpp: lsLoad() at start - board entries ensured,
// saveConfig() writes it too). Not part of Config: Config is copied whole (settings POST `next`, portal, loadConfig()) and
// none of those copies touch the ★ list.
//
// The instance is private to lsensors.cpp (allocated in the PSRAM at first use, internal RAM as the fallback): nobody
// can touch an entry without the lock, because there is no other way to it than the functions below. All of them hold
// TablesGuard (tables_lock.h), the one recursive lock of the sensor table, the value metadata and the computed store;
// inside it only in-memory work and leaf locks (the value pool's writer mutex, NetGuard ...), the order is in locks.h.
// Writers: the web task (settings POST, /api/rf/sensor, restore) and boot; readers: any task. The host tests are
// single-threaded: the lock is a depth counter there (test/host/runtime.cpp).
//
// Readers get COPIES (lsGet*) or a per-entry copy-out iteration (lsForEach: the lock is released between entries, an
// iteration on another task may see a table changed half-way - compare lsGen() before / after when that matters).
// Code that needs the whole table for one of the pure helpers (lsFindBy*, compOrder, mdHistory ...) runs inside
// lsWithTable() (read) / lsEdit() (write); the lambda runs under the lock, so no I/O in it. Never put a whole
// LogicalSensorTable (3 KB) on a task stack: lsSnapshotTable() copies into the caller's box (PSRAM / heap).
enum LsKinds : uint8_t { LSK_BOARD = 1, LSK_RADIO = 2, LSK_NETWORK = 4, LSK_COMPUTED = 8, LSK_ALL = 15 };
uint8_t lsKindOf(const LogicalSensor& e);      // the family of the source ID: board E3, network E1, computed E2, else radio

bool     lsGet(int idx, LogicalSensor& out);   // false = no such entry (out cleared)
bool     lsGetByInternalId(const char* internalId, LogicalSensor& out, int* idx = nullptr);
bool     lsGetByCustomId(const char* customId, LogicalSensor& out, int* idx = nullptr);   // case-insensitive
bool     lsGetBySourceId(uint32_t sourceId, LogicalSensor& out, int* idx = nullptr);
bool     lsMineEntry(int k, LogicalSensor& out, int* idx = nullptr);   // the k-th ★ entry (★ order)
int      lsMinePosBySourceId(uint32_t sourceId);                       // ★ position, -1 = not a ★ entry
uint32_t lsGen();
int      lsCount();                            // used entries
int      lsMineCount();                        // the ★ entries
int      lsMineIds(uint32_t (&out)[LS_MINE_MAX]);   // the bound radio / network IDs in ★ order; returns the count
inline std::vector<uint32_t> lsMineIdList() { uint32_t ids[LS_MINE_MAX]; const int n = lsMineIds(ids); return std::vector<uint32_t>(ids, ids + n); }   // loop / trace code only (allocates)

typedef bool (*LsEachFn)(int idx, const LogicalSensor& copy, void* ctx);
typedef void (*LsViewFn)(const LogicalSensorTable& t, void* ctx);
typedef void (*LsEditFn)(LogicalSensorTable& t, void* ctx);
void lsForEachImpl(uint8_t kinds, LsEachFn fn, void* ctx);
void lsWithTableImpl(LsViewFn fn, void* ctx);
void lsEditImpl(LsEditFn fn, void* ctx);
template <class F> inline typename std::enable_if<std::is_void<decltype(std::declval<F&>()(0, std::declval<const LogicalSensor&>()))>::value, bool>::type
lsEachCall(F& f, int i, const LogicalSensor& e) { f(i, e); return true; }
template <class F> inline typename std::enable_if<!std::is_void<decltype(std::declval<F&>()(0, std::declval<const LogicalSensor&>()))>::value, bool>::type
lsEachCall(F& f, int i, const LogicalSensor& e) { return f(i, e); }

// f(int idx, const LogicalSensor& copy) -> void or bool (false = stop), for every entry of the kinds, in table order.
template <class F> void lsForEach(uint8_t kinds, F&& f)
{
    typedef typename std::remove_reference<F>::type Fn;
    struct T { static bool call(int i, const LogicalSensor& e, void* c) { return lsEachCall(*static_cast<Fn*>(c), i, e); } };
    lsForEachImpl(kinds, &T::call, &f);
}
// f(const LogicalSensorTable&) under TablesGuard; results go out through captured variables.
template <class F> void lsWithTable(F&& f)
{
    typedef typename std::remove_reference<F>::type Fn;
    struct T { static void call(const LogicalSensorTable& t, void* c) { (*static_cast<Fn*>(c))(t); } };
    lsWithTableImpl(&T::call, &f);
}
// f(LogicalSensorTable&) under TablesGuard (web task / boot): the pure mutators (lsAdd, lsRemove, lsSetCustomId ...).
template <class F> void lsEdit(F&& f)
{
    typedef typename std::remove_reference<F>::type Fn;
    struct T { static void call(LogicalSensorTable& t, void* c) { (*static_cast<Fn*>(c))(t); } };
    lsEditImpl(&T::call, &f);
}
// The whole table as a copy into `out` (NVS save, backup, settings candidate); `out` must not be on a task stack.
void lsSnapshotTable(LogicalSensorTable& out);
// Replaces the whole table (load, restore, reset); counts `gen` up.
void lsReplace(const LogicalSensorTable& t);
// Named setters under the lock (false = no such entry).
bool lsSetDisplayName(int idx, const char* name);
bool lsSetMinRssi(int idx, int8_t dbm);
#ifdef UWN_HOST_TEST_ACCESS
LogicalSensorTable& lsTestTable();     // host tests only: the node's table itself, to set it up by hand (single-threaded)
#endif
// Random source for new internal IDs: esp_random() on the device (config.cpp),
// a counter on the host (test/host/runtime.cpp).
uint32_t lsRandom();

// NVS blob: byte 0 = layout version (LS_BLOB_VERSION), byte 1 = entries,
// then per entry internalId[8] customId[17] displayName[25] sourceId (4, little endian) minRssiDbm (1) flags (1).
// Version 1 (released 4.0.x) has no flags byte and no board entries.
constexpr uint8_t LS_BLOB_VERSION = STORED_LOGICAL_SENSORS_VERSION;   // storage_layout.h
constexpr size_t  LS_REC_SIZE  = (LS_INTERNAL_ID_LEN + 1) + (LS_CUSTOM_ID_MAX + 1) + (LS_DISPLAY_NAME_MAX + 1) + 4 + 1 + 1;
constexpr size_t  LS_REC_SIZE_V1 = LS_REC_SIZE - 1;
constexpr size_t  LS_BLOB_MAX  = 2 + LS_REC_SIZE * LS_MAX;
static_assert(LS_BLOB_MAX <= STORED_BLOB_READ_MAX, "lsens beyond the loaders' read ceiling");
size_t lsPack(const LogicalSensorTable& t, uint8_t* out, size_t len);            // bytes written, 0 = buffer too small
// Reads version 2 and the 4.0.x version 1. false = not a table of this layout (t then empty). Entries with a damaged
// internal ID, an invalid custom ID or a duplicate are dropped.
bool   lsUnpack(LogicalSensorTable& t, const uint8_t* in, size_t len);
// Same entries in the same order.
bool   lsEqual(const LogicalSensorTable& a, const LogicalSensorTable& b);
// Appends an entry as it is (backup restore); false = refused: table full,
// internalId not an internal ID, custom ID invalid, or internalId / custom ID / source ID taken.
// A board entry goes into the board block (sorted by sourceId), a ★ entry to the end.
bool   lsAppend(LogicalSensorTable& t, const LogicalSensor& e);
