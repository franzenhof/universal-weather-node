#pragma once
// WeeWX output (plan C9, step 3): the flash tier for the archive records and the
// read over both tiers.
//
// With the checkbox "keep across restarts" every record goes to the PSRAM ring
// (weewx_rec.h) and to a day file on the `files` partition, so WeeWX can backfill
// up to 14 days even after the node restarted. Reading `since` is one stream over
// both tiers (wxReadSince below). The file system sits behind WxFs, so this file is
// pure and host-tested (test/firmware_weewxstore.cpp, in-memory fake); the device
// side is weewx_store_lfs.cpp (Arduino LittleFS).
//
// Files: /weewx/YYYYMMDD.bin, one per UTC day. A record belongs to the day of
// (ts - 1): the record that ends at 00:00:00 summarises the last minutes of the
// previous day and goes to that day's file.
//
// Frame per record (all little endian):
//   u8  WX_FRAME_MAGIC
//   ..  the wxRecEncode bytes (9 + 2n, or 13 + 2n with slots 32-63; the size follows from the header, wxRecSizeAt)
//   u16 CRC-16/CCITT-FALSE over magic + record
// LittleFS commits a write at close and keeps the old state after a power cut, so a
// torn frame is unlikely; the frame still makes every stored record checkable. A
// frame that fails (CRC, interval, ts outside the file's day, ts not rising) is
// skipped byte by byte until the next magic with a valid frame: a torn tail or a
// flipped byte costs only the records it hits, the rest of the file stays readable,
// and records appended after a torn tail are found again. A false resync needs the
// magic, a matching CRC (1 : 65536) and a plausible ts in the file's day.
#include "weewx_rec.h"
#include <cstddef>
#include <cstdint>

constexpr uint8_t WX_FRAME_MAGIC      = 0xA5;   // a new frame format gets a new magic
constexpr size_t  WX_FRAME_OVERHEAD   = 1 + 2;  // magic + CRC
constexpr size_t  WX_FRAME_MAX        = WX_FRAME_OVERHEAD + WX_REC_MAX;
constexpr uint8_t WX_FLASH_DAYS_MAX   = 14;
constexpr char    WX_DIR[]            = "/weewx";
constexpr size_t  WX_PATH_LEN         = sizeof("/weewx/YYYYMMDD.bin");   // incl. NUL
constexpr size_t  WX_READ_BUF         = 576;    // stack buffer of a reader (two frames of the largest record, free slots included)
static_assert(WX_READ_BUF >= 2 * WX_FRAME_MAX, "a reader refills while one whole frame still fits behind the cursor");

// The file operations the store needs. Paths are absolute inside the file system
// ("/weewx/20261212.bin"); the device adapter puts its mount point in front.
// At most one file is open at a time: append() opens and closes within the call,
// reading goes through openRead / read / closeRead.
struct WxFs {
    virtual ~WxFs() {}
    using DirVisit = void (*)(const char* name, size_t size, void* ctx);   // name without the dir
    virtual bool   makeDir(const char* dir) = 0;                     // true when it exists afterwards
    virtual bool   listDir(const char* dir, DirVisit fn, void* ctx) = 0;   // regular files only
    virtual bool   append(const char* path, const uint8_t* data, size_t n) = 0;   // creates; true = all written
    virtual bool   remove(const char* path) = 0;
    virtual bool   openRead(const char* path) = 0;
    virtual size_t read(uint8_t* buf, size_t n) = 0;                 // < n only at the end of the file
    virtual void   closeRead() = 0;
    virtual size_t totalBytes() = 0;
    virtual size_t usedBytes() = 0;
};

// Day number (days since 1970-01-01 UTC) <-> file name.
uint32_t wxDayOf(uint32_t ts);                                    // day of the file a record goes to
bool     wxDayPath(uint32_t day, char* out, size_t cap);          // "/weewx/YYYYMMDD.bin"
bool     wxParseDayName(const char* name, uint32_t& day);         // "YYYYMMDD.bin" -> day; false for other names
uint16_t wxCrc16(const uint8_t* p, size_t n);                     // CRC-16/CCITT-FALSE
size_t   wxFrameEncode(const WxRecord& r, uint8_t* out, size_t cap);   // bytes written, 0 when cap too small

struct WxStoreStatus {
    size_t   bytes = 0;        // sum of the /weewx day file sizes (LittleFS rounds up to blocks)
    uint16_t files = 0;        // = days held
    uint32_t oldestTs = 0;     // first valid record of the oldest file; 0 = none
    uint32_t newestTs = 0;
    size_t   fsTotal = 0, fsUsed = 0;
    uint32_t writeErrors = 0;  // appends the file system refused (full, I/O)
};
// No record count: it would need a scan of every file (up to ~1 MB); estimate it
// from bytes / frame size if a status line needs one.

class WxStore {
public:
    // Takes the mounted file system, creates /weewx, finds the newest stored ts (from
    // the newest file with a valid record) and applies the retention. False when the
    // directory cannot be created; the store then stays closed.
    bool begin(WxFs* fs);
    void end() { fs_ = nullptr; }
    bool open() const { return fs_ != nullptr; }

    // Depth in days (cut to 1..WX_FLASH_DAYS_MAX) and the byte budget of the /weewx
    // files (0 = half of the file system). Applies the retention at once when open.
    void configure(uint8_t days, size_t budgetBytes);

    // Appends one record to its day file. False when closed, when ts <= the newest
    // stored ts (also across restarts), or when the write fails (counted). A new day
    // or a full budget deletes the oldest day files first / afterwards.
    bool append(const WxRecord& r);

    // Records with sinceTs < ts < untilTs (untilTs 0 = no upper bound), oldest first,
    // at most maxRecords; fn returns false to stop. Files before the day of sinceTs
    // are skipped by name. Returns how many were passed to fn.
    size_t readRange(uint32_t sinceTs, uint32_t untilTs, size_t maxRecords, WxRing::Visit fn, void* ctx) const;
    size_t readSince(uint32_t sinceTs, size_t maxRecords, WxRing::Visit fn, void* ctx) const
    {
        return readRange(sinceTs, 0, maxRecords, fn, ctx);
    }

    // Deletes the day files whose newest record is more than limitS ahead of nowSec (a clock that was far ahead once; all their records
    // are dated ahead, as a record's file is its own UTC day) and takes the newest ts from what is left. Returns the files deleted.
    uint32_t dropAhead(uint32_t nowSec, uint32_t limitS);

    uint32_t newestTs() const { return newest_; }
    uint32_t writeErrors() const { return writeErrors_; }
    uint8_t  days() const { return days_; }
    size_t   budget() const { return budget_; }
    WxStoreStatus status() const;   // lists the dir and reads the start of the oldest file

private:
    struct Scan { uint16_t files = 0; size_t bytes = 0; uint32_t oldestDay = 0, newestDay = 0; };
    Scan scan() const;
    bool dayFrom(uint32_t from, uint32_t& day) const;     // smallest day file >= from
    bool dayBelow(uint32_t below, uint32_t& day) const;   // largest day file < below
    void retain();
    void findNewest();
    uint32_t lastTsIn(uint32_t day) const;

    WxFs*    fs_ = nullptr;
    uint8_t  days_ = 7;
    size_t   budgetSet_ = 0, budget_ = 0;
    size_t   bytes_ = 0;          // /weewx bytes, kept current by append / retain
    uint16_t files_ = 0;          // day files and the oldest day at the last retain
    uint32_t oldestDay_ = 0;
    uint32_t newest_ = 0;
    uint32_t writeErrors_ = 0;
};

// One stream over both tiers for the API: when the ring holds records and sinceTs
// lies in its range (sinceTs >= oldest - 1), the ring alone; otherwise the flash
// records below the ring's oldest (all of flash when the ring is empty), then the
// ring. Oldest first, no duplicates, at most maxRecords in all. flash = nullptr or
// a closed store (checkbox off): the ring alone.
size_t wxReadSince(const WxStore* flash, const WxRing& ring, uint32_t sinceTs, size_t maxRecords,
                   WxRing::Visit fn, void* ctx);

// The same read in three steps, so that each tier is read under its own lock and a
// flash read never holds the ring's lock (weewx_out.cpp): start() and finishRing()
// under the ring's lock, readFlash() under the flash lock, never both at once.
// Between the steps the ring may take new records (they follow) or drop its oldest
// past the boundary start() saw: then the read ends after the flash part, and the
// caller's next read (from its last record) takes the rest from flash - no gap.
struct WxTwoTier {
    uint32_t     since;
    size_t       max;
    WxRing::Visit fn;
    void*        ctx;
    size_t       sent = 0;
    bool         done = false;
    uint32_t     until = 0;   // the ring's oldest ts at start (0 = the ring was empty): flash reads below it

    WxTwoTier(uint32_t sinceTs, size_t maxRecords, WxRing::Visit f, void* c) : since(sinceTs), max(maxRecords), fn(f), ctx(c) {}
    void start(const WxRing& ring, bool flashOpen);   // the ring covers since (or no flash): reads it and is done
    void readFlash(const WxStore& flash);             // the records below the ring's oldest
    void finishRing(const WxRing& ring);              // the ring after the flash part
};
