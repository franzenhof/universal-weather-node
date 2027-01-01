#include "weewx_store.h"
#include <cstdio>
#include <cstring>

static constexpr uint32_t DAY_S = 86400;


// ---- days and names ----

uint32_t wxDayOf(uint32_t ts) { return ts ? (ts - 1) / DAY_S : 0; }

// Civil date <-> days since 1970-01-01 (H. Hinnant's algorithms, proleptic Gregorian).
static void civilFromDays(uint32_t z, unsigned& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const uint32_t era = z / 146097;
    const uint32_t doe = z - era * 146097;
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = yoe + era * 400 + (m <= 2);
}

static uint32_t daysFromCivil(unsigned y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const uint32_t era = y / 400;
    const uint32_t yoe = y - era * 400;
    const uint32_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool wxDayPath(uint32_t day, char* out, size_t cap)
{
    unsigned y, m, d;
    civilFromDays(day, y, m, d);
    if (!out || cap < WX_PATH_LEN || y > 9999) return false;
    snprintf(out, cap, "%s/%04u%02u%02u.bin", WX_DIR, y, m, d);
    return true;
}

bool wxParseDayName(const char* name, uint32_t& day)
{
    if (!name || strlen(name) != 12 || strcmp(name + 8, ".bin") != 0) return false;
    unsigned v[3] = {}, w[3] = { 4, 2, 2 };
    const char* p = name;
    for (int k = 0; k < 3; k++)
        for (unsigned i = 0; i < w[k]; i++, p++) {
            if (*p < '0' || *p > '9') return false;
            v[k] = v[k] * 10 + (unsigned)(*p - '0');
        }
    if (v[0] < 1970 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31) return false;
    const uint32_t dd = daysFromCivil(v[0], v[1], v[2]);
    unsigned y, m, d;
    civilFromDays(dd, y, m, d);
    if (y != v[0] || m != v[1] || d != v[2]) return false;   // 20260231 and the like
    day = dd;
    return true;
}

// ---- frame ----

uint16_t wxCrc16(const uint8_t* p, size_t n)
{
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= (uint16_t)(*p++) << 8;
        for (int b = 0; b < 8; b++) crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

size_t wxFrameEncode(const WxRecord& r, uint8_t* out, size_t cap)
{
    const size_t n = wxRecSize(r.mask) + WX_FRAME_OVERHEAD;
    if (!out || cap < n) return 0;
    out[0] = WX_FRAME_MAGIC;
    wxRecEncode(r, out + 1, cap - 1);
    const uint16_t crc = wxCrc16(out, n - 2);
    out[n - 2] = (uint8_t)crc;
    out[n - 1] = (uint8_t)(crc >> 8);
    return n;
}

namespace {

// Reads the valid frames of one day file in order, through a small stack buffer.
// Invalid bytes are skipped one by one until the next valid frame (see the header).
class Reader {
public:
    Reader(WxFs& fs, uint32_t day) : fs_(fs), day_(day) {}
    bool next(WxRecord& r);

private:
    void fill()
    {
        memmove(buf_, buf_ + pos_, len_ - pos_);
        len_ -= pos_;
        pos_ = 0;
        const size_t want = sizeof buf_ - len_;
        const size_t n = fs_.read(buf_ + len_, want);
        if (n < want) eof_ = true;
        len_ += n;
    }

    WxFs&    fs_;
    uint32_t day_, lastTs_ = 0;
    uint8_t  buf_[WX_READ_BUF];
    size_t   len_ = 0, pos_ = 0;
    bool     eof_ = false;
};

bool Reader::next(WxRecord& r)
{
    for (;;) {
        if (!eof_ && len_ - pos_ < WX_FRAME_MAX) fill();
        if (pos_ >= len_) return false;
        const uint8_t* p = buf_ + pos_;
        const size_t avail = len_ - pos_;
        if (p[0] == WX_FRAME_MAGIC && avail >= 1 + WX_REC_HDR) {
            const size_t rs = wxRecSizeAt(p + 1, avail - 1);   // 0: a wide header cut off at the end of the file
            const size_t fsz = rs + WX_FRAME_OVERHEAD;
            if (rs && avail >= fsz && wxCrc16(p, 1 + rs) == (uint16_t)(p[1 + rs] | p[2 + rs] << 8)) {
                WxRecord t;
                wxRecDecode(p + 1, rs, t);
                if (wxIntervalValid(t.intervalMin) && t.ts > lastTs_ && wxDayOf(t.ts) == day_) {
                    r = t;
                    lastTs_ = t.ts;
                    pos_ += fsz;
                    return true;
                }
            }
        }
        pos_++;   // not a valid frame here: resync on the next byte
    }
}

// Opens a day file for one Reader and closes it on scope exit (one file open at a time).
struct OpenDay {
    OpenDay(WxFs& fs, uint32_t day) : fs_(fs)
    {
        char path[WX_PATH_LEN];
        ok = wxDayPath(day, path, sizeof path) && fs.openRead(path);
    }
    ~OpenDay() { if (ok) fs_.closeRead(); }
    WxFs& fs_;
    bool  ok = false;
};

}   // namespace

// ---- store ----

WxStore::Scan WxStore::scan() const
{
    Scan s;
    fs_->listDir(WX_DIR, [](const char* name, size_t size, void* ctx) {
        uint32_t d;
        if (!wxParseDayName(name, d)) return;   // not ours: neither counted nor touched
        Scan& s = *static_cast<Scan*>(ctx);
        if (!s.files || d < s.oldestDay) s.oldestDay = d;
        if (!s.files || d > s.newestDay) s.newestDay = d;
        s.files++;
        s.bytes += size;
    }, &s);
    return s;
}

bool WxStore::dayFrom(uint32_t from, uint32_t& day) const
{
    struct Ctx { uint32_t from, best; bool found; } c = { from, 0, false };
    fs_->listDir(WX_DIR, [](const char* name, size_t, void* ctx) {
        Ctx& c = *static_cast<Ctx*>(ctx);
        uint32_t d;
        if (wxParseDayName(name, d) && d >= c.from && (!c.found || d < c.best)) { c.best = d; c.found = true; }
    }, &c);
    day = c.best;
    return c.found;
}

bool WxStore::dayBelow(uint32_t below, uint32_t& day) const
{
    struct Ctx { uint32_t below, best; bool found; } c = { below, 0, false };
    fs_->listDir(WX_DIR, [](const char* name, size_t, void* ctx) {
        Ctx& c = *static_cast<Ctx*>(ctx);
        uint32_t d;
        if (wxParseDayName(name, d) && d < c.below && (!c.found || d > c.best)) { c.best = d; c.found = true; }
    }, &c);
    day = c.best;
    return c.found;
}

uint32_t WxStore::lastTsIn(uint32_t day) const
{
    OpenDay f(*fs_, day);
    if (!f.ok) return 0;
    Reader rd(*fs_, day);
    WxRecord r;
    uint32_t last = 0;
    while (rd.next(r)) last = r.ts;
    return last;
}

bool WxStore::begin(WxFs* fs)
{
    fs_ = nullptr;
    newest_ = 0;
    bytes_ = 0;
    if (!fs || !fs->makeDir(WX_DIR)) return false;
    fs_ = fs;
    findNewest();
    configure(days_, budgetSet_);
    return true;
}

// The newest ts from the newest file that holds a valid record (a file with only a torn record falls back to the one before).
void WxStore::findNewest()
{
    newest_ = 0;
    uint32_t below = UINT32_MAX, d;
    while (!newest_ && dayBelow(below, d)) {
        newest_ = lastTsIn(d);
        below = d;
    }
}

uint32_t WxStore::dropAhead(uint32_t nowSec, uint32_t limitS)
{
    if (!fs_ || !nowSec) return 0;
    uint32_t removed = 0, below = UINT32_MAX, d;
    while (dayBelow(below, d)) {
        below = d;
        const uint32_t last = lastTsIn(d);
        if (!wxAheadOfClock(last, nowSec, limitS)) break;   // older files are older still
        char path[WX_PATH_LEN];
        if (!wxDayPath(d, path, sizeof path) || !fs_->remove(path)) break;
        removed++;
    }
    if (removed) { findNewest(); retain(); }
    return removed;
}

void WxStore::configure(uint8_t days, size_t budgetBytes)
{
    days_ = days < 1 ? 1 : days > WX_FLASH_DAYS_MAX ? WX_FLASH_DAYS_MAX : days;
    budgetSet_ = budgetBytes;
    if (!fs_) return;
    budget_ = budgetSet_ ? budgetSet_ : fs_->totalBytes() / 2;
    retain();
}

// Deletes the oldest day files while they lie wholly before newest - depth, or while
// the /weewx files exceed the budget. The newest file always stays (the one being
// written; a budget smaller than one day keeps that day).
void WxStore::retain()
{
    for (;;) {
        const Scan s = scan();
        bytes_ = s.bytes;
        files_ = s.files;
        oldestDay_ = s.oldestDay;
        if (s.files < 2) return;
        const uint32_t d = s.oldestDay;
        const bool old  = newest_ && (uint64_t)(d + 1) * DAY_S + (uint64_t)days_ * DAY_S <= newest_;   // same test as `expired` in append
        const bool over = s.bytes > budget_;
        if (!old && !over) return;
        char path[WX_PATH_LEN];
        if (!wxDayPath(d, path, sizeof path) || !fs_->remove(path)) return;
    }
}

bool WxStore::append(const WxRecord& r)
{
    if (!fs_ || !r.ts || r.ts <= newest_) return false;
    uint8_t frame[WX_FRAME_MAX];
    const size_t n = wxFrameEncode(r, frame, sizeof frame);
    char path[WX_PATH_LEN];
    if (!n || !wxDayPath(wxDayOf(r.ts), path, sizeof path)) return false;
    const bool newDay = !newest_ || wxDayOf(r.ts) != wxDayOf(newest_);
    const bool expired = files_ > 1 && (uint64_t)(oldestDay_ + 1) * DAY_S + (uint64_t)days_ * DAY_S <= r.ts;
    if (!fs_->append(path, frame, n)) {
        writeErrors_++;
        retain();   // re-reads the sizes (a partial write may have grown the file)
        return false;
    }
    newest_ = r.ts;
    bytes_ += n;
    if (newDay || expired || bytes_ > budget_) retain();   // else no directory listing per record
    return true;
}

size_t WxStore::readRange(uint32_t sinceTs, uint32_t untilTs, size_t maxRecords, WxRing::Visit fn, void* ctx) const
{
    if (!fs_ || !fn || !maxRecords) return 0;
    if (untilTs && untilTs <= sinceTs + 1) return 0;
    const uint32_t lastDay = untilTs ? wxDayOf(untilTs - 1) : UINT32_MAX;
    size_t sent = 0;
    uint32_t from = sinceTs / DAY_S, d;   // = wxDayOf(sinceTs + 1): the first day that can hold ts > sinceTs
    while (sent < maxRecords && dayFrom(from, d) && d <= lastDay) {
        OpenDay f(*fs_, d);
        if (f.ok) {
            Reader rd(*fs_, d);
            WxRecord r;
            while (sent < maxRecords && rd.next(r)) {
                if (r.ts <= sinceTs) continue;
                if (untilTs && r.ts >= untilTs) return sent;
                sent++;
                if (!fn(r, ctx)) return sent;
            }
        }
        if (d == UINT32_MAX) break;
        from = d + 1;
    }
    return sent;
}

WxStoreStatus WxStore::status() const
{
    WxStoreStatus st;
    st.writeErrors = writeErrors_;
    if (!fs_) return st;
    const Scan s = scan();
    st.bytes = s.bytes;
    st.files = s.files;
    st.newestTs = newest_;
    readRange(0, 0, 1, [](const WxRecord& r, void* ctx) {
        *static_cast<uint32_t*>(ctx) = r.ts;
        return false;
    }, &st.oldestTs);
    st.fsTotal = fs_->totalBytes();
    st.fsUsed = fs_->usedBytes();
    return st;
}

// ---- both tiers ----

void WxTwoTier::start(const WxRing& ring, bool flashOpen)
{
    if (!fn || !max) { done = true; return; }
    const bool ringHas = ring.count() > 0;
    const uint32_t oldest = ring.oldestTs();
    if (!flashOpen || (ringHas && since >= oldest - 1)) {
        sent = ring.readSince(since, max, fn, ctx);
        done = true;
        return;
    }
    until = ringHas ? oldest : 0;
}

void WxTwoTier::readFlash(const WxStore& flash)
{
    if (done || !flash.open()) return;   // closed meanwhile: the ring alone
    struct Tap { WxTwoTier* t; bool stopped; uint32_t last; } tap = { this, false, 0 };
    sent = flash.readRange(since, until, max, [](const WxRecord& r, void* c) {
        Tap& k = *static_cast<Tap*>(c);
        k.last = r.ts;
        k.stopped = !k.t->fn(r, k.t->ctx);
        return !k.stopped;
    }, &tap);
    if (tap.last) since = tap.last;
    if (tap.stopped || sent >= max) done = true;
}

void WxTwoTier::finishRing(const WxRing& ring)
{
    if (done) return;
    done = true;
    if (until && ring.count() > 0 && ring.oldestTs() > until) return;   // dropped past the boundary: the rest next time, from flash
    sent += ring.readSince(since, max - sent, fn, ctx);
}

size_t wxReadSince(const WxStore* flash, const WxRing& ring, uint32_t sinceTs, size_t maxRecords,
                   WxRing::Visit fn, void* ctx)
{
    WxTwoTier t(sinceTs, maxRecords, fn, ctx);
    t.start(ring, flash && flash->open());
    if (flash) t.readFlash(*flash);
    t.finishRing(ring);
    return t.sent;
}
