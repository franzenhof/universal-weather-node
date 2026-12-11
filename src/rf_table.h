#pragma once
// The table of received radio sensors (RF_MAX_SENSORS entries, one RfSensorReading each) - the only way to it.
// Storage, lookup and copy are here; nobody touches an entry directly.
//
// Concurrency: ONE writer task (the loop task: the radio decoders, the Davis hand-over, netApply(), the expiry, the
// reset of the table). Every writer changes an entry on its own copy and writes it back (rfWrite()) or through an
// RfWriter bracket - the entry is a SeqBox (seqlock.h), so a reader on any other task (web, upload, MQTT) gets a
// consistent copy and never blocks. A reader on the loop task could read in place, but copies as well: one way.
// An entry index is valid only for the moment: a slot can be taken over for another sensor between two calls, so a
// reader copies the entry once (rfRead / rfReadById / rfForEach) and works on the copy.
// Pure code, host-tested (the radio / value / output tests).
#include <stdint.h>
#include <type_traits>
#include "rf_sensors.h"
#include "seqlock.h"

int  rfIndexOf(uint32_t id);                               // table index of the used entry with this ID, -1 = not in the table
bool rfRead(int idx, RfSensorReading& out);                // copy of the entry; false = unused / out of range
bool rfReadById(uint32_t id, RfSensorReading& out, int* idx = nullptr);
bool rfUsed(int idx);                                      // cheap, no copy
uint32_t rfIdAt(int idx);                                  // the ID of a used entry, 0 = unused
int  rfUsedCount();

// The hot read path (value reads on every poll): the entry is read in place under its seqlock, nothing is copied or allocated.
// f(const RfSensorReading&) may run more than once (a retry after a write): it only copies trivial members out and has no side effects.
// false = no entry with this ID, taken over meanwhile, or a writer stayed inside.
const SeqBox<RfSensorReading>* rfEntryOf(uint32_t id);   // null = not in the table (an index is valid only for the moment: rfWith() re-checks the ID)
template <class F>
bool rfWith(uint32_t id, F&& f)
{
    const SeqBox<RfSensorReading>* e = rfEntryOf(id);
    if (!e) return false;
    bool match = false;
    if (!e->readWith([&](const RfSensorReading& r) { match = r.used && r.id == id; if (match) f(r); })) return false;
    return match;
}

// An entry copy that does NOT live on the stack (296 bytes each; the web task has an 8 KB stack and a settings / status
// page holds several in nested lambdas): the box is allocated from the PSRAM (internal heap as fallback) and freed with
// the object. Use it wherever a copy is taken on the web / upload task; `RfBox b; RfSensorReading& r = *b;`.
class RfBox {
public:
    RfBox();
    ~RfBox();
    RfSensorReading& operator*()  { return *p_; }
    RfSensorReading* operator->() { return p_; }
    RfBox(const RfBox&) = delete;
    RfBox& operator=(const RfBox&) = delete;
private:
    RfSensorReading* p_;
};
static_assert(sizeof(RfSensorReading) <= 320, "RfSensorReading grew: copies of it are taken all over the firmware (rf_table.h RfBox); check the stack users");

// Calls f(idx, copy) for every used entry in table order; f returns void or bool (false = stop). One copy at a time.
template <class F>
void rfForEach(F&& f)
{
    RfBox box;   // one copy at a time, off the stack
    for (int i = 0; i < RF_MAX_SENSORS; i++) {
        if (!rfRead(i, *box)) continue;
        if (!rfForEachCall(f, i, *box)) return;
    }
}

// ---- writers (loop task only) ----
// Replaces the entry with a copy changed by the caller (the copy-modify-commit pattern; also a fresh entry).
void rfWrite(int idx, const RfSensorReading& r);
// The same as an object: the working copy of entry idx (a free entry is a blank one, with the time it was taken in
// firstMs), written back by commit() or at the end of the scope. The write itself is one short seqlock section, so
// the decoder code in between may take locks and call anything. Commit BEFORE the calls that read the entry again
// (srcRfPacket(), the outputs).
class RfWriter {
public:
    explicit RfWriter(int idx);
    ~RfWriter() { if (!done_) commit(); }
    RfSensorReading* operator->() { return &r_; }
    RfSensorReading& operator*()  { return r_; }
    void commit();
    int  index() const { return idx_; }
    RfWriter(const RfWriter&) = delete;
    RfWriter& operator=(const RfWriter&) = delete;
private:
    int             idx_;
    bool            done_ = false;
    RfSensorReading r_;
};
void rfClearAll();                                         // every entry empty (reset of the table)
#ifdef UWN_HOST_TEST_ACCESS
// Host tests only: the raw entry, to set a table up by hand (no seqlock, single-threaded). Not compiled for the device.
RfSensorReading& rfTestEntry(int idx);
// Host tests only: the decoded fields of an entry set up by hand into the value pool (what rfStoreValues() publishes), each with the
// time stamp of its field (tempMs ...; the extras lastMs). The pool is the only place values are read from.
void rfTestPublish(int idx);
#endif

// ---- age of an entry copy ----
// Seconds since the last packet, the way the outputs (JSON, metrics, pages) show it: once the entry expired
// (staleMask & RF_VAL_ANY: older than its window across a millis() wrap) at least the window, so a value from
// 49.7 days ago never looks young.
uint32_t rfAgeSec(const RfSensorReading& r, unsigned long nowMs);

// ---- internal: f returns void or bool ----
template <class F> inline auto rfForEachCall(F& f, int i, const RfSensorReading& c) -> typename std::enable_if<std::is_void<decltype(f(i, c))>::value, bool>::type { f(i, c); return true; }
template <class F> inline auto rfForEachCall(F& f, int i, const RfSensorReading& c) -> typename std::enable_if<!std::is_void<decltype(f(i, c))>::value, bool>::type { return f(i, c); }
