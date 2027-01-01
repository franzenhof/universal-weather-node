// WeeWX flash tier (src/weewx_store.cpp) on an in-memory file system: day file names
// (the 00:00 record belongs to the previous day), frames with CRC, append order also
// across a restart, a torn tail and a flipped byte (resync), retention by days and by
// bytes, foreign files left alone, readSince over several files, and the read over
// both tiers (flash below the ring's oldest, then the ring).
#include "weewx_store.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static const uint32_t D0 = 1797033600;   // 2026-12-12 00:00:00 UTC
static const uint32_t DAY = 86400;

// In-memory WxFs. Asserts that at most one file is open at a time.
struct FakeFs : WxFs {
    std::map<std::string, std::vector<uint8_t>> files;
    std::map<std::string, bool> dirs;
    size_t total = 2 * 1024 * 1024;
    std::string cur;
    size_t curPos = 0;
    bool reading = false, failAppend = false;
    int opens = 0, maxOpen = 0;
    std::vector<std::string> opened;

    bool makeDir(const char* dir) override { dirs[dir] = true; return true; }
    bool listDir(const char* dir, DirVisit fn, void* ctx) override
    {
        const std::string pre = std::string(dir) + "/";
        for (auto& f : files) {
            if (f.first.compare(0, pre.size(), pre) != 0) continue;
            const std::string name = f.first.substr(pre.size());
            if (name.find('/') == std::string::npos) fn(name.c_str(), f.second.size(), ctx);
        }
        return true;
    }
    bool append(const char* path, const uint8_t* data, size_t n) override
    {
        assert(!reading);   // one file at a time
        if (failAppend) return false;
        auto& v = files[path];
        v.insert(v.end(), data, data + n);
        return true;
    }
    bool remove(const char* path) override { return files.erase(path) == 1; }
    bool openRead(const char* path) override
    {
        assert(!reading);
        if (!files.count(path)) return false;
        cur = path;
        opened.push_back(path);
        curPos = 0;
        reading = true;
        opens++;
        if (opens > maxOpen) maxOpen = opens;
        return true;
    }
    size_t read(uint8_t* buf, size_t n) override
    {
        assert(reading);
        const auto& v = files[cur];
        const size_t k = curPos >= v.size() ? 0 : (v.size() - curPos < n ? v.size() - curPos : n);
        memcpy(buf, v.data() + curPos, k);
        curPos += k;
        return k;
    }
    void closeRead() override { assert(reading); reading = false; opens--; }
    size_t totalBytes() override { return total; }
    size_t usedBytes() override
    {
        size_t u = 0;
        for (auto& f : files) u += f.second.size();
        return u;
    }
};

static WxRecord rec(uint32_t ts, WxMask mask = 0x0000003F)
{
    WxRecord r;
    r.ts = ts;
    r.intervalMin = 5;
    r.mask = mask;
    for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) if (mask.test(i)) r.raw[i] = (int16_t)(i * 100 + (ts % 997));
    for (uint8_t i = 0; i < WX_FREE_SLOTS; i++) if (mask.test((uint8_t)(WX_FIXED_SLOTS + i))) r.fx[i] = 0.5f * i + (float)(ts % 997);
    return r;
}

struct Seen { std::vector<uint32_t> ts; size_t stopAfter = 0; bool ok = true; };
static bool collectFn(const WxRecord& r, void* c)
{
    Seen& s = *static_cast<Seen*>(c);
    const WxRecord want = rec(r.ts, r.mask);   // values are a function of ts
    if (r.intervalMin != 5 || memcmp(r.raw, want.raw, sizeof r.raw) != 0) s.ok = false;
    s.ts.push_back(r.ts);
    return !s.stopAfter || s.ts.size() < s.stopAfter;
}

static std::vector<uint32_t> flashSince(const WxStore& st, uint32_t since, size_t max = 100000, uint32_t until = 0)
{
    Seen s;
    const size_t n = st.readRange(since, until, max, collectFn, &s);
    assert(n == s.ts.size() && s.ok);
    return s.ts;
}

static std::vector<uint32_t> both(const WxStore* st, const WxRing& ring, uint32_t since, size_t max = 100000, size_t stopAfter = 0)
{
    Seen s;
    s.stopAfter = stopAfter;
    const size_t n = wxReadSince(st, ring, since, max, collectFn, &s);
    assert(n == s.ts.size() && s.ok);
    for (size_t i = 1; i < s.ts.size(); i++) assert(s.ts[i] > s.ts[i - 1]);   // oldest first, no duplicates
    return s.ts;
}

static std::vector<uint32_t> range(uint32_t from, uint32_t to, uint32_t step)
{
    std::vector<uint32_t> v;
    for (uint32_t t = from; t <= to; t += step) v.push_back(t);
    return v;
}

static std::string path(uint32_t ts)
{
    char p[WX_PATH_LEN];
    assert(wxDayPath(wxDayOf(ts), p, sizeof p));
    return p;
}

int main()
{
    // ---- names and frame ----
    assert(path(D0) == "/weewx/20261211.bin");        // 00:00:00 closes the previous day
    assert(path(D0 + 1) == "/weewx/20261212.bin");
    assert(path(D0 + 300) == "/weewx/20261212.bin");
    assert(path(D0 + DAY) == "/weewx/20261212.bin");
    assert(path(D0 + DAY + 300) == "/weewx/20261213.bin");
    assert(path(1709164800 + 300) == "/weewx/20240229.bin");   // leap day
    assert(path(1709164800) == "/weewx/20240228.bin");
    {
        uint32_t d;
        assert(wxParseDayName("20261212.bin", d) && d == wxDayOf(D0 + 1));
        assert(wxParseDayName("20240229.bin", d));
        assert(!wxParseDayName("20230229.bin", d) && !wxParseDayName("20261231.txt", d));
        assert(!wxParseDayName("2026121.bin", d) && !wxParseDayName("notes.bin", d) && !wxParseDayName("20261301.bin", d));
        char p[WX_PATH_LEN];
        for (uint32_t day = 0; day < 30000; day += 7) {   // 1970 .. 2052, round trip
            assert(wxDayPath(day, p, sizeof p) && strlen(p) == WX_PATH_LEN - 1);
            assert(wxParseDayName(p + sizeof WX_DIR, d) && d == day);
        }
        assert(!wxDayPath(0, p, WX_PATH_LEN - 1));
    }
    assert(wxCrc16((const uint8_t*)"123456789", 9) == 0x29B1);   // CRC-16/CCITT-FALSE check value
    {
        uint8_t f[WX_FRAME_MAX];
        const WxRecord r = rec(D0 + 300);
        assert(wxFrameEncode(r, f, sizeof f) == wxRecSize(r.mask) + 3 && f[0] == WX_FRAME_MAGIC);
        assert(wxFrameEncode(r, f, wxRecSize(r.mask) + 2) == 0);
        WxRecord all = rec(D0, WxMask(~0ull, ~0u));
        assert(wxFrameEncode(all, f, sizeof f) == WX_FRAME_MAX);
    }

    // ---- a clock that was far ahead once: records dated ahead are refused / dropped (wxAheadOfClock, dropAhead) ----
    {
        const uint32_t now = D0 + 6 * 3600;
        assert(!wxAheadOfClock(now + 3600, now, WX_FUTURE_REFUSE_S));      // exactly 1 h ahead: fine
        assert(wxAheadOfClock(now + 3601, now, WX_FUTURE_REFUSE_S));
        assert(!wxAheadOfClock(now - 100000, now, WX_FUTURE_REFUSE_S));    // the past is never refused
        assert(!wxAheadOfClock(now + 999999, 0, WX_FUTURE_REFUSE_S));      // clock not set: no judgement
        assert(!wxAheadOfClock(0xFFFFFFFFu, 0xFFFFFFFFu, WX_FUTURE_REFUSE_S));   // no overflow at the top of the range
        FakeFs fs;
        WxStore st;
        assert(st.begin(&fs));
        assert(st.append(rec(D0 + 300)) && st.append(rec(D0 + 600)));
        assert(st.append(rec(D0 + 2 * DAY + 300)) && st.append(rec(D0 + 2 * DAY + 600)) && st.append(rec(D0 + 5 * DAY)));
        assert(st.newestTs() == D0 + 5 * DAY && !st.append(rec(D0 + 3600)));   // blocked by the future record
        assert(st.dropAhead(now, WX_FUTURE_DROP_S) == 2);                      // the two future day files
        assert(st.newestTs() == D0 + 600);
        assert(flashSince(st, 0) == (std::vector<uint32_t>{ D0 + 300, D0 + 600 }));
        assert(st.append(rec(D0 + 3600)));                                     // the store takes records again
        assert(st.dropAhead(now, WX_FUTURE_DROP_S) == 0 && st.dropAhead(0, WX_FUTURE_DROP_S) == 0);
        // a record less than a day ahead stays (within the limit)
        WxStore st2;
        FakeFs fs2;
        assert(st2.begin(&fs2) && st2.append(rec(now + 3 * 3600)));
        assert(st2.dropAhead(now, WX_FUTURE_DROP_S) == 0 && st2.newestTs() == now + 3 * 3600);
    }

    // ---- append, order, restart ----
    {
        FakeFs fs;
        WxStore st;
        assert(!st.append(rec(D0)));                  // closed
        assert(st.begin(&fs) && fs.dirs.count("/weewx") && st.newestTs() == 0);
        assert(st.append(rec(D0 - 300)) && st.append(rec(D0)) && st.append(rec(D0 + 300)));
        assert(!st.append(rec(D0 + 300)) && !st.append(rec(D0 + 1)) && !st.append(rec(0)));
        assert(fs.files.size() == 2 && fs.files["/weewx/20261211.bin"].size() == 2 * (wxRecSize(0x3F) + 3));
        assert(st.newestTs() == D0 + 300);
        assert(flashSince(st, 0) == (std::vector<uint32_t>{ D0 - 300, D0, D0 + 300 }));

        WxStore again;                                // "restart" on the same file system
        assert(again.begin(&fs) && again.newestTs() == D0 + 300);
        assert(!again.append(rec(D0 + 300)) && again.append(rec(D0 + 600)));
        assert(flashSince(again, 0).size() == 4);

        fs.failAppend = true;
        assert(!again.append(rec(D0 + 900)) && again.status().writeErrors == 1 && again.newestTs() == D0 + 600);
        fs.failAppend = false;
        assert(again.append(rec(D0 + 900)));
        assert(fs.maxOpen == 1 && fs.opens == 0);
    }

    // ---- short (before 64 slots) and wide frames in one day file: both read back; torn and fake wide headers skipped ----
    {
        const WxMask W = WxMask(0x3F) | wxBit(32) | wxBit(53);
        FakeFs fs;
        WxStore st;
        st.begin(&fs);
        // a day file as an older firmware left it: short frames
        for (uint32_t t = D0 + 300; t <= D0 + 1200; t += 300) assert(st.append(rec(t)));
        // the new firmware appends wide and short frames to the same file
        assert(st.append(rec(D0 + 1500, W)) && st.append(rec(D0 + 1800)) && st.append(rec(D0 + 2100, W)));
        assert(fs.files[path(D0 + 300)].size() == 5 * (wxRecSize(0x3F) + 3) + 2 * (wxRecSize(W) + 3));
        Seen sn;
        st.readSince(0, 100, collectFn, &sn);
        assert(sn.ok && sn.ts == range(D0 + 300, D0 + 2100, 300));
        // the wide records keep their high slots
        struct M { WxMask m[16]; int n = 0; } ms;
        st.readSince(D0 + 1200, 100, [](const WxRecord& r, void* c) { M& x = *static_cast<M*>(c); x.m[x.n++] = r.mask; return true; }, &ms);
        assert(ms.n == 3 && ms.m[0] == W && ms.m[1] == 0x3F && ms.m[2] == W);
        // a restart finds the newest wide record
        WxStore re;
        assert(re.begin(&fs) && re.newestTs() == D0 + 2100);

        // torn inside the wide header (power cut after the flag, before the high mask): skipped, appending goes on
        auto& f = fs.files[path(D0 + 300)];
        f.resize(f.size() - (wxRecSize(W) + 3) + 1 + WX_REC_HDR + 2);
        WxStore re2;
        assert(re2.begin(&fs) && re2.newestTs() == D0 + 1800);
        assert(re2.append(rec(D0 + 2400, W)));
        Seen sn2;
        re2.readSince(0, 100, collectFn, &sn2);
        auto want = range(D0 + 300, D0 + 1800, 300);
        want.push_back(D0 + 2400);
        assert(sn2.ok && sn2.ts == want);

        // garbage with the magic and the wide flag (a huge size) before valid frames
        FakeFs g;
        WxStore s3;
        s3.begin(&g);
        const uint8_t junk[] = { WX_FRAME_MAGIC, 1, 2, 3, 4, 0x85, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, WX_FRAME_MAGIC, 7 };
        g.append(path(D0 + 300).c_str(), junk, sizeof junk);
        assert(s3.append(rec(D0 + 300, W)) && s3.append(rec(D0 + 600)));
        assert(flashSince(s3, 0) == (std::vector<uint32_t>{ D0 + 300, D0 + 600 }));
    }

    // ---- torn tail: skipped, appending continues after it ----
    {
        FakeFs fs;
        WxStore st;
        st.begin(&fs);
        for (uint32_t t = D0 + 300; t <= D0 + 3000; t += 300) assert(st.append(rec(t)));
        auto& f = fs.files[path(D0 + 300)];
        f.resize(f.size() - 7);                       // power cut in the last record (D0 + 3000)
        WxStore re;
        assert(re.begin(&fs) && re.newestTs() == D0 + 2700);
        assert(flashSince(re, 0) == range(D0 + 300, D0 + 2700, 300));
        assert(re.append(rec(D0 + 3300)) && re.append(rec(D0 + 3600)));
        auto want = range(D0 + 300, D0 + 2700, 300);
        want.push_back(D0 + 3300);
        want.push_back(D0 + 3600);
        assert(flashSince(re, 0) == want);
        WxStore re2;                                  // and the next restart finds the new newest
        assert(re2.begin(&fs) && re2.newestTs() == D0 + 3600);

        // A file holding only a torn record: the newest ts comes from the file before.
        FakeFs fs2;
        WxStore a;
        a.begin(&fs2);
        assert(a.append(rec(D0 - 300)) && a.append(rec(D0 + 300)));
        fs2.files[path(D0 + 300)].resize(5);
        WxStore b;
        assert(b.begin(&fs2) && b.newestTs() == D0 - 300);
    }

    // ---- corrupt record in the middle: only that one is lost ----
    {
        FakeFs fs;
        WxStore st;
        st.begin(&fs);
        for (uint32_t t = D0 + 300; t <= D0 + 3000; t += 300) assert(st.append(rec(t)));
        const size_t fsz = wxRecSize(0x3F) + 3;
        auto want = range(D0 + 300, D0 + 3000, 300);
        // a value byte of record 3, then the magic of record 6, then a mask byte of record 8
        // (the size read from it is wrong: the resync still finds record 9)
        fs.files[path(D0 + 300)][3 * fsz + 12] ^= 0x01;
        fs.files[path(D0 + 300)][6 * fsz] ^= 0xFF;
        fs.files[path(D0 + 300)][8 * fsz + 1 + 5] ^= 0x80;
        want.erase(want.begin() + 8);
        want.erase(want.begin() + 6);
        want.erase(want.begin() + 3);
        assert(flashSince(st, 0) == want);
        WxStore re;
        assert(re.begin(&fs) && re.newestTs() == D0 + 3000);

        // Garbage that looks like a frame start (magic + a huge mask) before valid records.
        FakeFs g;
        WxStore s2;
        s2.begin(&g);
        const uint8_t junk[] = { WX_FRAME_MAGIC, 1, 2, 3, 4, 5, 0xFF, 0xFF, 0xFF, 0xFF, WX_FRAME_MAGIC };
        g.append(path(D0 + 300).c_str(), junk, sizeof junk);
        assert(s2.append(rec(D0 + 300)) && s2.append(rec(D0 + 600)));
        assert(flashSince(s2, 0) == (std::vector<uint32_t>{ D0 + 300, D0 + 600 }));

        // A valid frame whose ts does not belong to the file is not taken.
        uint8_t fr[WX_FRAME_MAX];
        const size_t n = wxFrameEncode(rec(D0 + 2 * DAY + 300), fr, sizeof fr);
        g.append(path(D0 + 300).c_str(), fr, n);
        assert(flashSince(s2, 0).size() == 2);
    }

    // ---- retention: days ----
    {
        FakeFs fs;
        fs.files["/weewx/notes.txt"] = { 1, 2, 3 };    // foreign files: never touched
        fs.files["/other/20200101.bin"] = { 4 };
        fs.files["/20200101.bin"] = { 5 };
        fs.files["/weewx/20200101.bin.bak"] = { 6 };
        WxStore st;
        st.begin(&fs);
        st.configure(3, 0);
        assert(st.days() == 3 && st.budget() == fs.total / 2);
        for (uint32_t d = 0; d < 8; d++)                       // one record at 12:00 each day
            assert(st.append(rec(D0 + d * DAY + DAY / 2)));
        // newest = D0 + 7.5 d; kept: files whose end > newest - 3 d = D0 + 4.5 d -> days 4..7
        WxStoreStatus s = st.status();
        assert(s.files == 4 && s.oldestTs == D0 + 4 * DAY + DAY / 2 && s.newestTs == D0 + 7 * DAY + DAY / 2);
        assert(s.bytes == 4 * (wxRecSize(0x3F) + 3) && s.fsTotal == fs.total && s.fsUsed == fs.usedBytes());
        assert(fs.files.count("/weewx/notes.txt") && fs.files.count("/other/20200101.bin") &&
               fs.files.count("/20200101.bin") && fs.files.count("/weewx/20200101.bin.bak"));
        // exactly at the edge: the file of day 4 ends at D0 + 5 d; newest D0 + 8 d deletes it
        assert(st.append(rec(D0 + 8 * DAY)));                  // 00:00 -> file of day 7
        assert(st.status().files == 3 && st.status().oldestTs == D0 + 5 * DAY + DAY / 2);
        // depth cut to 1..14; a deeper setting keeps what is there, a shallower one deletes at once
        st.configure(0, 0);
        assert(st.days() == 1 && st.status().files == 1);       // day 6 ends at D0 + 7 d = newest - 1 d: gone
        st.configure(200, 0);
        assert(st.days() == WX_FLASH_DAYS_MAX && st.status().files == 1);
    }

    // ---- retention: byte budget ----
    {
        FakeFs fs;
        WxStore st;
        st.begin(&fs);
        const size_t fsz = wxRecSize(0x3F) + 3;
        st.configure(14, 10 * fsz);
        for (uint32_t d = 0; d < 5; d++)                       // 4 records a day
            for (uint32_t k = 1; k <= 4; k++) assert(st.append(rec(D0 + d * DAY + k * 3600)));
        // 20 records, budget 10: whole oldest days go until <= 10 records' bytes
        WxStoreStatus s = st.status();
        assert(s.files == 2 && s.bytes == 8 * fsz && s.oldestTs == D0 + 3 * DAY + 3600);
        // a budget below one day keeps the newest file
        st.configure(14, fsz);
        assert(st.status().files == 1 && st.status().bytes == 4 * fsz);
        for (uint32_t k = 5; k <= 8; k++) assert(st.append(rec(D0 + 4 * DAY + k * 3600)));
        assert(st.status().files == 1 && flashSince(st, 0).size() == 8);
        // default budget: half of the file system
        st.configure(14, 0);
        assert(st.budget() == fs.total / 2);
    }

    // ---- readSince over several day files ----
    {
        FakeFs fs;
        WxStore st;
        st.begin(&fs);
        const auto all = range(D0 - DAY + 3600, D0 + 2 * DAY, 3600);   // 72 hourly records, 3 files
        for (uint32_t t : all) assert(st.append(rec(t)));
        assert(fs.files.size() == 3);
        assert(flashSince(st, 0) == all);
        assert(flashSince(st, D0 - DAY) == all);
        assert(flashSince(st, all.back()).empty());
        assert(flashSince(st, all.back() - 1) == std::vector<uint32_t>{ all.back() });
        assert(flashSince(st, D0) == range(D0 + 3600, D0 + 2 * DAY, 3600));   // since = 00:00, the last of its day
        assert(flashSince(st, D0 - 1) == range(D0, D0 + 2 * DAY, 3600));
        assert(flashSince(st, D0 + 1800, 3) == (std::vector<uint32_t>{ D0 + 3600, D0 + 7200, D0 + 10800 }));
        assert(flashSince(st, 0, 30).size() == 30 && flashSince(st, 0, 30).back() == all[29]);
        assert(flashSince(st, 0, 0).empty());
        assert(flashSince(st, 0, 1000, D0 + 1) == range(D0 - DAY + 3600, D0, 3600));   // until is exclusive
        assert(flashSince(st, D0 - 3600, 1000, D0) == std::vector<uint32_t>{});
        assert(flashSince(st, D0 - 3601, 1000, D0) == std::vector<uint32_t>{ D0 - 3600 });
        Seen s;
        s.stopAfter = 2;
        assert(st.readSince(0, 100, collectFn, &s) == 2 && s.ts.size() == 2);
        // only files from the day of `since` on are opened, and only up to the day of `until`
        fs.opened.clear();
        flashSince(st, D0 + 1800);
        assert(fs.opened == (std::vector<std::string>{ path(D0 + 3600), path(D0 + DAY + 3600) }));
        fs.opened.clear();
        flashSince(st, D0 - 7200, 1000, D0 + 1);
        assert(fs.opened == std::vector<std::string>{ path(D0) });
        assert(fs.opens == 0);
    }

    // ---- both tiers ----
    {
        FakeFs fs;
        WxStore st;
        st.begin(&fs);
        static uint8_t buf[4096];
        WxRing ring;
        ring.attach(buf, sizeof buf);
        // flash: 40 records; ring: the newest 15 of them (a restart lost the rest, or the ring is smaller)
        const auto all = range(D0 + 300, D0 + 40 * 300, 300);
        for (uint32_t t : all) assert(st.append(rec(t)));
        for (size_t i = 25; i < all.size(); i++) assert(ring.append(rec(all[i])));
        const uint32_t oldest = ring.oldestTs();
        assert(oldest == all[25]);

        assert(both(&st, ring, 0) == all);                               // flash then RAM
        assert(both(&st, ring, oldest - 1) == std::vector<uint32_t>(all.begin() + 25, all.end()));   // RAM only
        assert(both(&st, ring, oldest) == std::vector<uint32_t>(all.begin() + 26, all.end()));
        assert(both(&st, ring, oldest - 2) == std::vector<uint32_t>(all.begin() + 25, all.end()));   // flash has none in (oldest-2, oldest)
        assert(both(&st, ring, all[24] - 1) == std::vector<uint32_t>(all.begin() + 24, all.end()));
        assert(both(&st, ring, all.back()).empty());
        // maxRecords across both tiers
        assert(both(&st, ring, all[19], 10) == std::vector<uint32_t>(all.begin() + 20, all.begin() + 30));
        assert(both(&st, ring, all[19], 5) == std::vector<uint32_t>(all.begin() + 20, all.begin() + 25));
        assert(both(&st, ring, 0, 0).empty());
        // the visitor stops in the flash part: the ring is not read
        assert(both(&st, ring, 0, 1000, 3).size() == 3);
        assert(both(&st, ring, all[22], 1000, 4) == std::vector<uint32_t>(all.begin() + 23, all.begin() + 27));

        // a ring that holds records flash does not have (written while flash was off): no gap, no duplicate
        WxRing r2;
        static uint8_t buf2[4096];
        r2.attach(buf2, sizeof buf2);
        for (uint32_t t = all.back() + 300; t <= all.back() + 1500; t += 300) assert(r2.append(rec(t)));
        auto want = all;
        for (uint32_t t = all.back() + 300; t <= all.back() + 1500; t += 300) want.push_back(t);
        assert(both(&st, r2, 0) == want);

        // empty ring (after a restart): all from flash
        WxRing empty;
        empty.attach(buf2, sizeof buf2);
        assert(both(&st, empty, 0) == all && both(&st, empty, all[9], 3).size() == 3);
        WxRing detached;
        assert(both(&st, detached, all[37]) == std::vector<uint32_t>(all.begin() + 38, all.end()));

        // no flash tier (checkbox off, or the store closed): the ring alone
        assert(both(nullptr, ring, 0) == std::vector<uint32_t>(all.begin() + 25, all.end()));
        WxStore closed;
        assert(both(&closed, ring, 0, 5) == std::vector<uint32_t>(all.begin() + 25, all.begin() + 30));
        assert(both(nullptr, empty, 0).empty());

        // the read in steps (each tier under its own lock on the device): the ring changes between the steps
        {
            // a new record reaches the ring after the flash step: it follows, after the flash records
            Seen s;
            WxTwoTier t(0, 1000, collectFn, &s);
            t.start(r2, true);
            assert(!t.done && t.until == r2.oldestTs());
            t.readFlash(st);
            assert(!t.done && s.ts == all);
            const uint32_t late = want.back() + 300;
            assert(r2.append(rec(late)));
            t.finishRing(r2);
            auto w2 = want;
            w2.push_back(late);
            assert(t.done && t.sent == w2.size() && s.ts == w2);

            // the ring dropped its oldest past the boundary meanwhile: the read ends after the flash part (no gap),
            // and the next read from the last record delivered takes the rest from flash
            Seen a;
            WxTwoTier u(all[19], 1000, collectFn, &a);
            u.start(ring, true);
            assert(u.until == oldest);
            u.readFlash(st);
            WxRing later;
            static uint8_t buf3[4096];
            later.attach(buf3, sizeof buf3);
            for (size_t i = 30; i < all.size(); i++) assert(later.append(rec(all[i])));   // the ring now starts at all[30]
            u.finishRing(later);
            assert(u.done && a.ts == std::vector<uint32_t>(all.begin() + 20, all.begin() + 25));
            assert(both(&st, later, a.ts.back()) == std::vector<uint32_t>(all.begin() + 25, all.end()));

            // the store closed between the steps: the ring alone
            Seen c;
            WxTwoTier v(0, 1000, collectFn, &c);
            v.start(ring, true);
            v.readFlash(closed);
            v.finishRing(ring);
            assert(c.ts == std::vector<uint32_t>(all.begin() + 25, all.end()));

            // the ring covers since: done in the first step, flash never read
            Seen d;
            const size_t opened = fs.opened.size();
            WxTwoTier w(oldest - 1, 1000, collectFn, &d);
            w.start(ring, true);
            assert(w.done && d.ts.size() == all.size() - 25);
            w.readFlash(st);
            w.finishRing(ring);
            assert(fs.opened.size() == opened && d.ts.size() == all.size() - 25);
        }
        assert(fs.opens == 0 && fs.maxOpen == 1);
    }

    printf("weewx store: names, frames, restart, torn tail, resync, retention, readSince, two tiers ok\n");
    return 0;
}
