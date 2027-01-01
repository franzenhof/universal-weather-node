// WeeWX output on the device (see weewx_out.h). Device only; the logic it applies is
// host-tested in weewx_rec / weewx_store / weewx_cfg.
#ifdef ARDUINO
#include "lock_diag.h"
#include "weewx_out.h"
#include "hash_util.h"
#include "backoff.h"
#include "weewx_store_lfs.h"
#include "out_fields.h"
#include "out_fields_run.h"
#include "out_refs_store.h"
#include "globals.h"
#include "time_sync.h"
#include "psram.h"
#include "locks.h"
#include "serial_log.h"
#include "alarms.h"
#include "computed.h"
#include "station_table.h"
#include "value_meta.h"
#include "views.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <atomic>
#include <cstring>

namespace {

constexpr uint8_t PENDING_MAX = 16;   // closed records waiting for the upload task (16 min at 1 min)

// Builder lock: the measurement loop feeds, the upload task drains and reconfigures.
struct Feed {
    WxBuilder builder;
    WxLoop    loop;      // /api/weewx/live loop packets (fed only while a client listens)
    WxMask    enabled;   // the slots the builder takes (a free row without a name has none)
    WxRecord  pending[PENDING_MAX];
    uint8_t   head, count;
    uint32_t  lost;
};
// Ring lock (sLock): the upload task appends, the readers read - RAM only, held for microseconds.
struct Tiers {
    WxRing   ring;
    uint8_t* ringBuf;
};

// Three leaf locks, never two at once: bLock (builder), sLock (ring), fLock (the day files on flash). The flash lock
// is held across file reads and writes, so the ring and the status never wait for the flash (GitHub #27, #31); a read
// over both tiers goes in steps, each under its own lock (WxTwoTier, weewx_store.h).
SemaphoreHandle_t bLock = nullptr, sLock = nullptr, fLock = nullptr;   // created at the first switch-on, kept
Feed*  gFeed  = nullptr;    // set / cleared by the upload task under bLock
Tiers* gTiers = nullptr;    // set / cleared by the upload task under sLock
WxStore gStore;             // the flash tier, under fLock (a static object: no pointer to clear at switch-off)
std::atomic<bool> gStoreOpen{false};   // gStore.open(), mirrored for a reader that holds only sLock
std::atomic<bool> gFeedOn{false};   // cheap "off" test for the measurement loop
std::atomic<bool> gClockOk{false};
// /api/weewx/live (web server task + measurement loop + upload task)
std::atomic<bool>     gLive{false};        // a live client listens: the measurement loop feeds the loop packets
std::atomic<uint32_t> gLoopSeq{0};         // loop packets fed (measurement loop)
std::atomic<uint32_t> gNewest{0};          // newest record appended (upload task)
std::atomic<uint32_t> gLoopSent{0};        // loop packets sent (written by the web server task)
std::atomic<uint32_t> gCursor{0};          // newest record sent as an archive event (written by the web server task)

class Lock {
public:
    explicit Lock(SemaphoreHandle_t m) : m_(m) { lockOrderEnter(LOCK_LEAF); lockTake(m_, "weewx"); }
    ~Lock() { xSemaphoreGive(m_); lockOrderLeave(LOCK_LEAF); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
private:
    SemaphoreHandle_t m_;
};

// The flash lock: file I/O under it by design (lock_diag.h LOCK_HOLD_IO_REPORT_MS).
class FlashLock {
public:
    FlashLock() { lockOrderEnter(LOCK_LEAF); lockTakeIo(fLock, "weewx flash"); }
    ~FlashLock() { xSemaphoreGive(fLock); lockOrderLeave(LOCK_LEAF); }
    FlashLock(const FlashLock&) = delete;
    FlashLock& operator=(const FlashLock&) = delete;
};

// What the upload task applied last (upload task only).
struct Applied {
    bool        on = false;
    Backoff     retry{60000, 60000};       // a failed switch-on is retried after a minute
    Backoff     ringRetry{60000, 60000};   // a failed ring allocation too
    uint32_t    flashFails = 0;        // failed flash writes (log the first, then every 100th)
    bool        refsRead = false;
    uint32_t    gen = 0, freeGen = 0, vmGen = 0, hash = 0;
    WxMask      mask = 0;
    WxSlotSpec  spec[WX_SLOTS] = {};
    uint8_t     nSlots = 0, interval = 0;
    WxPlan      plan;
    bool        persist = false, flashFailed = false;
    bool        aheadChecked = false;  // stored records ahead of the clock dropped (once per mount)
    bool        dirty = true;          // the status snapshot needs a refresh
};
Applied ap;

portMUX_TYPE snapMux = portMUX_INITIALIZER_UNLOCKED;
WeewxStatus  snap;

uint32_t fnv(const char (*rows)[VR_TEXT_MAX], int n)
{
    uint32_t h = FNV1A_INIT;
    for (int i = 0; i < n; i++) h = fnv1a(rows[i], strlen(rows[i]) + 1, h);   // with the terminator
    return h;
}

void publish()
{
    WeewxStatus s;
    s.on = ap.on;
    s.clockOk = gClockOk.load();
    s.persist = ap.persist;
    s.flashFailed = ap.flashFailed;
    s.plan = ap.plan;
    s.fields = ap.mask;
    for (uint8_t i = 0; i < WX_SLOTS; i++) s.rule[i] = i < ap.nSlots ? ap.spec[i].rule : 0;
    if (ap.on) {
        {
            Lock l(sLock);
            const WxRing& r = gTiers->ring;
            s.ring = r.attached();
            s.records = r.count(); s.ringUsed = r.used(); s.ringCap = r.capacity(); s.dropped = r.dropped();
            s.oldestTs = r.oldestTs(); s.newestTs = r.newestTs();
        }
        {
            FlashLock l;
            s.flash = gStore.open();
            if (s.flash) s.store = gStore.status();   // lists /weewx (a few files)
        }
        if (s.flash) {
            if (s.store.oldestTs && (!s.oldestTs || s.store.oldestTs < s.oldestTs)) s.oldestTs = s.store.oldestTs;
            if (s.store.newestTs > s.newestTs) s.newestTs = s.store.newestTs;
        }
        Lock l(bLock);
        s.lost = gFeed->lost;
    }
    portENTER_CRITICAL(&snapMux);
    snap = s;
    portEXIT_CRITICAL(&snapMux);
    ap.dirty = false;
}

// ---- flash tier (flash lock held by the caller) ----

bool flashOpen()
{
    if (!wxLfsMount()) { dbgSerial.println("WeeWX: could not mount the 'files' partition - records are kept in RAM only (lost at a restart)"); return false; }
    // No /weewx folder after the mount: the library has just formatted the partition (first
    // use, or a damaged file system). Its error lines before that are part of formatting.
    if (!wxLfsFs()->listDir(WX_DIR, [](const char*, size_t, void*) {}, nullptr))
        dbgSerial.println("WeeWX: 'files' partition formatted for first use - the esp_littlefs errors just above "
                          "(mount failed / corrupted dir pair) are part of formatting and harmless");
    if (!gStore.begin(wxLfsFs())) {
        wxLfsUnmount();
        dbgSerial.println("WeeWX: could not create the folder /weewx on the 'files' partition - records are kept in RAM only");
        return false;
    }
    gStore.configure(ap.plan.flashDays, weewxFlashBudget());
    gStoreOpen = true;
    dbgSerial.printf("WeeWX: day files on flash, %u days (newest record %lu)\n", (unsigned)ap.plan.flashDays,
                     (unsigned long)gStore.newestTs());
    return true;
}

void flashClose()
{
    if (!gStore.open()) return;
    gStore.end();
    gStoreOpen = false;
    wxLfsUnmount();
}

// ---- PSRAM ring (store lock taken here) ----

void ringResize(size_t bytes)
{
    uint8_t* nb = psramActive() ? (uint8_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
    if (!nb) {
        if (!ap.ringRetry.delayMs) dbgSerial.printf("WeeWX: no PSRAM for a %u KB record ring - %s\n", (unsigned)(bytes / 1024),
                         gTiers->ringBuf ? "keeping the old ring" : "records are kept only on flash (with \"keep across restarts\")");
        return;
    }
    WxRing nr;
    nr.attach(nb, bytes);
    uint8_t* old;
    {
        Lock l(sLock);
        gTiers->ring.readSince(0, SIZE_MAX, [](const WxRecord& r, void* c) { static_cast<WxRing*>(c)->append(r); return true; }, &nr);
        gTiers->ring = nr;
        old = gTiers->ringBuf;
        gTiers->ringBuf = nb;
    }
    if (old) heap_caps_free(old);
    dbgSerial.printf("WeeWX: record ring %u KB in PSRAM (%u days at %u min)\n", (unsigned)(bytes / 1024),
                     (unsigned)ap.plan.ramDays, (unsigned)ap.plan.intervalMin);
}

// ---- switch on / off (upload task) ----

bool switchOn()
{
    if (!bLock) bLock = xSemaphoreCreateMutex();
    if (!sLock) sLock = xSemaphoreCreateMutex();
    if (!fLock) fLock = xSemaphoreCreateMutex();
    if (!bLock || !sLock || !fLock) return false;
    auto feed = bigNew<Feed>();
    auto tiers = bigNew<Tiers>();
    if (!feed || !tiers) { dbgSerial.println("WeeWX: not enough memory to start the output - retry in 1 min"); return false; }
    { Lock l(sLock); gTiers = tiers.release(); }
    { Lock l(bLock); gFeed = feed.release(); }
    ap = Applied();
    ap.on = true;
    gFeedOn = true;
    return true;
}

void switchOff()
{
    gFeedOn = false;
    { FlashLock l; flashClose(); }
    Tiers* t;
    {
        Lock l(sLock);
        t = gTiers;
        gTiers = nullptr;
    }
    Feed* f;
    { Lock l(bLock); f = gFeed; gFeed = nullptr; }
    if (t && t->ringBuf) heap_caps_free(t->ringBuf);
    free(t);
    free(f);
    ap = Applied();
    gClockOk = false;
    dbgSerial.println("WeeWX: output off - records discarded from RAM (day files stay on flash)");
    publish();
}

// The free rows' table (weewx_free.h): PSRAM, its own leaf lock (copies only).
std::atomic<uint32_t> gFreeGen{0};
struct FreeStore { SemaphoreHandle_t m; WxFreeTable* t; };
FreeStore& freeStore()
{
    static FreeStore s = [] {
        FreeStore f;
        f.m = xSemaphoreCreateMutex();
        f.t = bigNew<WxFreeTable>().release();
        if (f.t) *f.t = WxFreeTable();
        return f;
    }();
    return s;
}

// The field table: rebuilt when the stored references, the free rows or the values' kinds changed; true = the slots changed
// (a new reference of a field, a rule, a slot switched on or off: the builder starts afresh; a new name alone does not).
bool readRefs()
{
    const uint32_t gen = orefsGen(), fgen = gFreeGen.load(), vgen = vmGen();
    if (ap.refsRead && gen == ap.gen && fgen == ap.freeGen && vgen == ap.vmGen) return false;
    struct Scratch { char rows[OF_FIELDS_MAX][VR_TEXT_MAX]; WxFreeTable ft; WxSlotSpec spec[WX_SLOTS]; };
    auto sc = bigNew<Scratch>();
    if (!sc) return false;
    ap.gen = gen; ap.freeGen = fgen; ap.vmGen = vgen;
    char (*rows)[VR_TEXT_MAX] = sc->rows;
    orefsTargetRefs(OFT_WEEWX, rows, OF_FIELDS_MAX);
    weewxFreeGet(sc->ft);
    uint8_t kinds[WX_FREE_ROWS] = {};
    for (int k = 0; k < WX_FREE_ROWS; k++) {
        const char* ref = rows[WX_FIXED_FIELDS + k];
        if (sc->ft.r[k].name[0] && ref[0]) kinds[k] = weewxRefKind(ref);
    }
    WxMask mask;
    const uint8_t n = wxBuildSpec(rows, sc->spec, mask, &sc->ft, kinds);
    const uint32_t h = fnv(rows, ofFields(OFT_WEEWX).n);
    if (ap.refsRead && h == ap.hash && mask == ap.mask && !memcmp(sc->spec, ap.spec, sizeof ap.spec)) return false;
    ap.refsRead = true;
    ap.hash = h;
    ap.mask = mask;
    memcpy(ap.spec, sc->spec, sizeof ap.spec);
    ap.nSlots = n;
    return true;
}

// Pending records -> ring (+ day file). One record per lock round: neither side waits long.
void drain()
{
    for (;;) {
        WxRecord r;
        {
            Lock l(bLock);
            if (!gFeed->count) return;
            r = gFeed->pending[gFeed->head];
            gFeed->head = (gFeed->head + 1) % PENDING_MAX;
            gFeed->count--;
        }
        esp_task_wdt_reset();
        int64_t nowT;
        if (epochNow(nowT) && wxAheadOfClock(r.ts, (uint32_t)nowT, WX_FUTURE_REFUSE_S)) {
            static uint32_t refused = 0;
            if (refused++ % 100 == 0)
                dbgSerial.printf("WeeWX: a record dated %u is more than 1 hour ahead of the clock (%u) - not stored (%u so far)\n",
                                 (unsigned)r.ts, (unsigned)nowT, (unsigned)refused);
            continue;
        }
        bool inRing, onFlash;
        { Lock l(sLock); inRing = gTiers->ring.append(r); }
        {
            FlashLock l;
            onFlash = gStore.open();
            const uint32_t errs = gStore.writeErrors();
            if (onFlash && !gStore.append(r) && gStore.writeErrors() != errs && ++ap.flashFails % 100 == 1)
                dbgSerial.println("WeeWX: writing a record to flash failed (partition full or damaged?) - it is kept in RAM");
        }
        if (inRing || onFlash) gNewest = r.ts;   // after both tiers have it: a live reader finds it in either
        ap.dirty = true;
    }
}

// A closed record into the pending queue (bLock held); drain() moves it to the tiers.
void queueRecord(const WxRecord& rec)
{
    Feed& f = *gFeed;
    if (f.count == PENDING_MAX) { f.head = (f.head + 1) % PENDING_MAX; f.count--; f.lost++; }
    f.pending[(f.head + f.count) % PENDING_MAX] = rec;
    f.count++;
}

// Between the cycles, WX_CLOSE_LATE_S after each period's end: the open record is closed by the
// clock, and a listening WeeWX gets a bare loop packet unless one later than its archive_delay
// went out already - WeeWX asks for the record on such a packet, not on the record itself.
// Without this a record waited for the next measurement cycle (GitHub #13: 300 s cycle,
// records about 3 min late). true = a bare packet is ready: announce it after drain(), so the
// archive event goes out before it.
bool closeByClock()
{
    if (!gClockOk.load() || !ap.interval) return false;
    int64_t now;
    if (!epochNow(now)) return false;
    const uint32_t t = (uint32_t)now, len = (uint32_t)ap.interval * 60u;
    const uint32_t boundary = t / len * len;
    static uint32_t doneFor = 0;
    if (t < boundary + WX_CLOSE_LATE_S || boundary == doneFor) return false;
    doneFor = boundary;
    WxRecord rec;
    Lock l(bLock);
    if (!gFeed) return false;
    if (gFeed->builder.closeDue(t, rec)) queueRecord(rec);
    if (!gLive.load() || gFeed->loop.lastTs() >= boundary + WX_CLOSE_LATE_S - 4) return false;   // WeeWX had a late enough packet
    gFeed->loop.tick(t);
    return true;
}

}   // namespace

void weewxCycle(const PhLive* live, char (*rows)[VR_TEXT_MAX])
{
    if (!gFeedOn.load()) return;
    int64_t now;
    const bool clock = epochNow(now);
    gClockOk = clock;
    if (!clock) return;   // records only with a valid clock (NTP / GNSS / kept by the RTC)
    WxMask en;
    {
        Lock l(bLock);
        if (!gFeed) return;
        en = gFeed->enabled;
    }
    orefsTargetRefs(OFT_WEEWX, rows, OF_FIELDS_MAX);
    const OfTable t = ofFields(OFT_WEEWX);
    float vals[WX_SLOTS] = {};
    WxMask present;
    for (int i = 0; i < t.n; i++) {
        const int slot = wxFieldSlot(i);
        if (slot < 0 || !en.test((uint8_t)slot) || !rows[i][0]) continue;
        if (ofReadRef(OFT_WEEWX, i, ofStatusRef(OFT_WEEWX, i, rows), live, vals[slot])) present.set((uint8_t)slot);
    }
    WxRecord rec;
    Lock l(bLock);
    if (!gFeed) return;
    present = present & gFeed->enabled;   // the table may have changed meanwhile
    if (gLive.load()) { gFeed->loop.feed((uint32_t)now, present, vals); gLoopSeq++; }
    if (gFeed->builder.feed((uint32_t)now, present, vals, rec)) queueRecord(rec);
}

void weewxService()
{
    const bool want = gCfg.wifiEn && gCfg.weewxEn;   // single words: no lock needed (as InfluxDB)
    if (!want) { if (ap.on) switchOff(); return; }
    if (!ap.on) {
        if (!ap.retry.due(millis())) return;
        if (!switchOn()) { ap.retry.fail(millis()); return; }
        ap.retry.ok();
    }

    // the builder: a new interval or field table starts a fresh interval (records carry their own interval and mask)
    const uint8_t interval = (uint8_t)wxClampInterval(gCfg.weewxIntervalMin);
    const bool slots = readRefs();
    if (slots || interval != ap.interval) {
        ap.interval = interval;
        static const int strikes = ofFieldIndex(OFT_WEEWX, "strikes"), strikeKm = ofFieldIndex(OFT_WEEWX, "strike_km");
        Lock l(bLock);
        gFeed->builder.configure(ap.spec, ap.nSlots, interval, (int8_t)strikes, strikeKm >= 0 ? wxBit((uint8_t)strikeKm) : WxMask());
        gFeed->loop.configure(ap.spec, ap.nSlots, (int8_t)strikes, strikeKm >= 0 ? wxBit((uint8_t)strikeKm) : WxMask());
        gFeed->enabled = ap.mask;
        ap.dirty = true;
    }

    // the depths within their budgets: the ring follows (records kept), the flash retention too
    const WxPlan plan = wxPlan(interval, gCfg.weewxDays, gCfg.weewxFlashDays, ap.mask, weewxFlashBudget());
    const bool ringChange = plan.ringBytes != ap.plan.ringBytes;
    const bool flashDaysChange = plan.flashDays != ap.plan.flashDays;
    if (ringChange || flashDaysChange || plan.ramDaysSet != ap.plan.ramDaysSet || plan.flashDaysSet != ap.plan.flashDaysSet ||
        plan.intervalMin != ap.plan.intervalMin || plan.recBytes != ap.plan.recBytes) {
        if (plan.ramDays < plan.ramDaysSet || plan.flashDays < plan.flashDaysSet)
            dbgSerial.printf("WeeWX: depth cut to what fits - RAM %u of %u days, flash %u of %u days\n", (unsigned)plan.ramDays,
                             (unsigned)plan.ramDaysSet, (unsigned)plan.flashDays, (unsigned)plan.flashDaysSet);
        ap.plan = plan;
        ap.dirty = true;
    }
    if ((ringChange || gTiers->ring.capacity() != plan.ringBytes) && ap.ringRetry.due(millis())) {
        ringResize(plan.ringBytes);
        if (gTiers->ring.capacity() == plan.ringBytes) ap.ringRetry.ok(); else ap.ringRetry.fail(millis());
        ap.dirty = true;
    }

    // the flash tier: only with the checkbox; a failed mount is retried after the checkbox was switched off and on
    const bool persist = gCfg.weewxPersist;
    if (persist != ap.persist) { ap.persist = persist; ap.flashFailed = false; ap.dirty = true; }
    {
        FlashLock l;
        WxStore& st = gStore;
        if (persist && !st.open() && !ap.flashFailed) {
            esp_task_wdt_reset();
            ap.flashFailed = !flashOpen();   // the first mount formats the partition (a few seconds, once)
            esp_task_wdt_reset();
            ap.aheadChecked = false;
            ap.dirty = true;
        } else if (!persist && st.open()) {
            flashClose();
            ap.dirty = true;
        } else if (st.open() && flashDaysChange) {
            st.configure(plan.flashDays, weewxFlashBudget());
        }
        int64_t nowT;
        if (st.open() && !ap.aheadChecked && gClockOk.load() && epochNow(nowT)) {   // once per mount, as soon as the clock is set
            ap.aheadChecked = true;
            const uint32_t n = st.dropAhead((uint32_t)nowT, WX_FUTURE_DROP_S);
            if (n) {
                dbgSerial.printf("WeeWX: %u stored day file%s with records more than 1 day ahead of the clock deleted\n", (unsigned)n, n == 1 ? "" : "s");
                ap.dirty = true;
            }
        }
    }

    const bool bare = closeByClock();
    drain();
    if (bare) gLoopSeq++;
    static bool lastClock = false;
    if (gClockOk.load() != lastClock) { lastClock = !lastClock; ap.dirty = true; }
    if (ap.dirty) publish();
}

void weewxServiceBetween()
{
    static uint32_t lastMs = 0;
    const uint32_t now = millis();
    if (lastMs && now - lastMs < 1000) return;
    lastMs = now;
    weewxService();
}

size_t weewxFlashBudget()
{
    static const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, WX_LFS_LABEL);
    return p ? p->size / 2 : 0;
}

void weewxStatus(WeewxStatus& out)
{
    portENTER_CRITICAL(&snapMux);
    out = snap;
    portEXIT_CRITICAL(&snapMux);
}

size_t weewxReadSince(uint32_t sinceTs, size_t maxRecords, WxRing::Visit fn, void* ctx)
{
    if (!sLock || !fLock) return 0;
    WxTwoTier t(sinceTs, maxRecords, fn, ctx);   // each tier under its own lock, never both (weewx_store.h)
    {
        Lock l(sLock);
        if (!gTiers) return 0;
        t.start(gTiers->ring, gStoreOpen.load());
    }
    if (t.done) return t.sent;
    { FlashLock l; t.readFlash(gStore); }
    Lock l(sLock);
    if (gTiers) t.finishRing(gTiers->ring);
    return t.sent;
}

// ---- lightning between the cycles (strike_watch.h) ----

void weewxOnStrike()
{
    if (!gLive.load() || !gFeedOn.load() || !bLock) return;
    static const int fStr = ofFieldIndex(OFT_WEEWX, "strikes"), fKm = ofFieldIndex(OFT_WEEWX, "strike_km");
    if (fStr < 0 || fStr >= WX_SLOTS) return;
    char ref[VR_TEXT_MAX];
    orefsRefOf(OFT_WEEWX, fStr, ref, sizeof ref);
    float vals[WX_SLOTS] = {};
    if (!ref[0] || !ofReadRef(OFT_WEEWX, fStr, ref, nullptr, vals[fStr])) return;   // a sensor's count (not a station row)
    int64_t now;
    if (!epochNow(now)) return;
    WxMask present = wxBit((uint8_t)fStr);   // the strike fields are fixed columns: field = slot
    if (fKm >= 0 && fKm < WX_SLOTS) {
        orefsRefOf(OFT_WEEWX, fKm, ref, sizeof ref);
        if (ref[0] && ofReadRef(OFT_WEEWX, fKm, ref, nullptr, vals[fKm])) present |= wxBit((uint8_t)fKm);
    }
    Lock l(bLock);
    if (!gFeed || !gFeed->loop.counterChanged((uint8_t)fStr, vals[fStr])) return;   // the field reads another sensor's count
    gFeed->loop.feed((uint32_t)now, present, vals, true);
    gLoopSeq++;
}

// ---- /api/weewx/live ----

bool weewxLiveBegin()
{
    if (!sLock || !bLock) return false;
    uint32_t newest = 0;
    {
        Lock l(sLock);
        if (!gTiers) return false;
        newest = gTiers->ring.newestTs();
    }
    {
        FlashLock l;
        if (gStore.open() && gStore.newestTs() > newest) newest = gStore.newestTs();
    }
    {
        Lock l(bLock);
        if (!gFeed) return false;
        gFeed->loop.reset();   // no counter reference yet: the first loop packet carries no rain / strikes
    }
    gCursor = newest;          // archive events from the next record on (older ones: /api/weewx/records)
    gLoopSent = gLoopSeq.load();
    gLive = true;
    return true;
}

void weewxLiveEnd() { gLive = false; }

bool weewxLivePending()
{
    return gLive.load() && gFeedOn.load() && (gLoopSeq.load() != gLoopSent.load() || gNewest.load() > gCursor.load());
}

void weewxLiveEvents(WxSink& o)
{
    if (!gLive.load()) return;
    // new records first (a record closes with the cycle that starts the next interval), at most 2 per push
    struct Copy { WxRecord r[2]; size_t n; } c;
    c.n = 0;
    if (gNewest.load() > gCursor.load())
        weewxReadSince(gCursor.load(), 2, [](const WxRecord& r, void* x) { Copy& k = *static_cast<Copy*>(x); k.r[k.n++] = r; return true; }, &c);
    static WxCols cols;   // the web server task only (one live client)
    if (c.n || gLoopSeq.load() != gLoopSent.load()) weewxCols(cols);
    for (size_t i = 0; i < c.n; i++) { wxEventJson("archive", c.r[i], o, &cols); gCursor = c.r[i].ts; }
    if (!c.n && gNewest.load() > gCursor.load()) gCursor = gNewest.load();   // the record left the tiers meanwhile (output switched off and on)

    const uint32_t seq = gLoopSeq.load();
    if (seq == gLoopSent.load() || !bLock) return;
    gLoopSent = seq;
    WxRecord p;
    bool got;
    {
        Lock l(bLock);
        got = gFeed && gFeed->loop.take(p);
    }
    if (got) wxEventJson("loop", p, o, &cols);
}

// ---- the free columns (weewx_free.h) ----

void weewxFreeGet(WxFreeTable& out)
{
    FreeStore& f = freeStore();
    if (!f.m || !f.t) { out = WxFreeTable(); return; }
    Lock l(f.m);
    out = *f.t;
}

void weewxFreeSet(const WxFreeTable& in)
{
    FreeStore& f = freeStore();
    if (!f.m || !f.t) return;
    {
        Lock l(f.m);
        *f.t = in;
    }
    gFreeGen++;
}

size_t weewxFreePackNode(uint8_t* out, size_t len)
{
    std::unique_ptr<WxFreeTable> t(new (std::nothrow) WxFreeTable());
    if (!t) return 0;
    weewxFreeGet(*t);
    return wxFreeEmpty(*t) ? 0 : wxFreePack(*t, out, len);
}

bool weewxFreeUnpackNode(const uint8_t* in, size_t len)
{
    std::unique_ptr<WxFreeTable> t(new (std::nothrow) WxFreeTable());
    if (!t) return false;
    const bool ok = wxFreeUnpack(*t, in, len);
    weewxFreeSet(*t);
    return ok;
}

uint8_t weewxRefKind(const char* ref)
{
    if (!ref || !ref[0]) return VKIND_MEASUREMENT;
    if (!strncmp(ref, "station.", 8)) {
        if (const CompStationValue* sv = compStationFind(ref + 8)) return sv->kind;
        const StRef sr = stRefParse(ref + 8);   // a view of a base row
        if (!sr.ok || sr.base < 0) return VKIND_MEASUREMENT;
        return viewDef(sr.view).result == VWR_SAME ? COMP_STATION[sr.base].kind : (uint8_t)VKIND_MEASUREMENT;
    }
    ValueRef r;
    if (!vrParse(ref, r) || r.kind != VR_VALUE) return VKIND_MEASUREMENT;
    if (r.view[0] && viewDef(viewByName(r.view)).result != VWR_SAME) return VKIND_MEASUREMENT;
    return vmKind(r.internalId, r.key);
}

void weewxCols(WxCols& out)
{
    weewxFreeGet(out.t);
    for (int k = 0; k < WX_FREE_ROWS; k++) {
        out.quantity[k] = VQ_NUMBER;
        out.kind[k] = VKIND_MEASUREMENT;
        if (!out.t.r[k].name[0]) continue;
        char ref[VR_TEXT_MAX];
        orefsRefOf(OFT_WEEWX, WX_FIXED_FIELDS + k, ref, sizeof ref);
        if (!ref[0]) continue;
        out.quantity[k] = alarmRefQuantity(ref);
        out.kind[k] = weewxRefKind(ref);
    }
}

#endif   // ARDUINO
