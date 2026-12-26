#pragma once
// UWN-Link (TODO 83): LoRa point to point from a far node to a home node, no LoRaWAN, no server. One far node sends its
// measurements (the binary payload of LoRaWAN FPort 3, payload.h) in a small encrypted frame; the home node receives
// it like any other network sensor (net_sensor.h, format UWN-Link). Docs: docs/uwn-link.md.
//
// This header is the pure part (host-tested: test/firmware_uwnlink.cpp): the fixed radio parameters, the frame with its
// encryption behind a tiny interface, the replay rules, the airtime and the receive-window schedule. The radio and the
// storage are in uwn_link_run.cpp.
//
// Frame: 'U' 'L' | version 1 | link ID (4, little endian) | counter (4, little endian) | payload (encrypted) | MIC (8).
// AES-128-CCM over the payload with the 11 header bytes as the authenticated data; nonce = link ID, counter, 0x01, 4 x 0.
#include <stddef.h>
#include <stdint.h>
#include "vsensor.h"   // VsBandLedger, the 868 band's airtime ledger type

// ---- radio (one place, the same on both nodes except the spreading factor, which is a setting) ----
constexpr float    UL_FREQ_MHZ    = 869.525f;   // ETSI band 869.4-869.65 MHz: 10 % duty cycle, up to 500 mW ERP
constexpr float    UL_BW_KHZ      = 125.0f;
constexpr uint8_t  UL_CODING_RATE = 5;          // 4/5
constexpr uint8_t  UL_SYNC_WORD   = 0x12;       // private network (LoRaWAN uses 0x34)
constexpr uint16_t UL_PREAMBLE    = 8;
constexpr int      UL_SF_MIN = 7, UL_SF_MAX = 12, UL_SF_DEFAULT = 10;
constexpr int      UL_POWER_MIN_DBM = 2, UL_POWER_MAX_DBM = 30, UL_POWER_DEFAULT_DBM = 14;   // radiated; the board clamps (uwn_link_run.cpp)
constexpr int      UL_INTERVAL_MIN_S = 30, UL_INTERVAL_MAX_S = 1200, UL_INTERVAL_DEFAULT_S = 300;   // max 20 min: the receiver learns it (rfLearnPeriod)
constexpr uint32_t UL_BAND_BUDGET_MS = 360000;  // 10 % of an hour
constexpr uint32_t UL_TX_OVERHEAD_MS = 5;       // mode switch, PA ramp: counted as airtime (conservative)

// ---- frame ----
constexpr size_t UL_HEADER_LEN = 11, UL_MIC_LEN = 8, UL_MAX_FRAME = 255;
constexpr size_t UL_MAX_PAYLOAD = UL_MAX_FRAME - UL_HEADER_LEN - UL_MIC_LEN;
constexpr uint8_t UL_VERSION = 1;
constexpr size_t UL_KEY_LEN = 16, UL_NONCE_LEN = 13;

// AES-128-CCM with an 8-byte tag. Encrypt: in -> out (len bytes), the tag is written. Decrypt: in -> out, the tag is read and
// checked. false = failed / tag wrong. The device passes mbedtls (uwn_link_run.cpp); the host tests a stand-in.
typedef bool (*UlCcmFn)(bool encrypt, const uint8_t key[UL_KEY_LEN], const uint8_t nonce[UL_NONCE_LEN], const uint8_t* aad, size_t aadLen,
                        const uint8_t* in, size_t len, uint8_t* out, uint8_t tag[UL_MIC_LEN]);

// The link ID of a sender: 4 bytes derived from its MAC (like vsDeriveId), never 0. Shown on both nodes as 8 hex digits.
uint32_t ulLinkId(const uint8_t mac[6]);
// "AABBCCDD" (8 hex digits, either case) -> id. false = not that.
bool ulParseLinkId(const char* s, uint32_t& id);
// A key as 32 hex digits (either case) -> 16 bytes. false = not exactly that.
bool ulParseKey(const char* hex, uint8_t key[UL_KEY_LEN]);
// A key text complete and valid (the settings' check).
inline bool ulKeyValid(const char* hex) { uint8_t k[UL_KEY_LEN]; return ulParseKey(hex, k); }

// Time on air of a frame of `frameLen` bytes (LoRa, 125 kHz, 4/5, explicit header, CRC on, 8 preamble symbols), ms rounded up.
uint32_t ulAirtimeMs(int sf, size_t frameLen);
inline uint32_t ulFrameLen(size_t payloadLen) { return (uint32_t)(UL_HEADER_LEN + payloadLen + UL_MIC_LEN); }
// Share of the 10 % budget (percent of 360 s an hour) of a packet every intervalSec.
float ulBudgetPercent(uint32_t airMs, uint32_t intervalSec);
inline bool ulBudgetAllows(VsBandLedger& l, uint64_t nowMs, uint32_t airMs) { return l.lastHourMs(nowMs) + airMs <= UL_BAND_BUDGET_MS; }

// Builds the frame: header + encrypted payload + MIC. Returns its length, 0 = payload too long / no room / cipher failed.
size_t ulSeal(UlCcmFn ccm, const uint8_t key[UL_KEY_LEN], uint32_t linkId, uint32_t counter, const uint8_t* payload, size_t payloadLen,
              uint8_t* out, size_t cap);

enum UlOpenResult : uint8_t { UL_OPEN_OK = 0, UL_OPEN_SHORT, UL_OPEN_NOT_LINK, UL_OPEN_VERSION, UL_OPEN_BAD_MIC };
struct UlHeader { uint32_t linkId; uint32_t counter; };
// Checks and decrypts a received frame. The link ID is in `h` also when the MIC is wrong (not trusted then).
UlOpenResult ulOpen(UlCcmFn ccm, const uint8_t key[UL_KEY_LEN], const uint8_t* frame, size_t len, UlHeader& h, uint8_t* payload, size_t cap,
                    size_t& payloadLen);

// ---- replay protection ----
// Receiver: any counter higher than the last accepted one is taken (lost packets leave gaps, that is normal); the last counter
// is kept in flash now and then (ulRxShouldSave), not on every packet.
constexpr uint32_t UL_RX_SAVE_EVERY_MS = 600000UL;   // 10 min
constexpr uint32_t UL_RX_SAVE_EVERY_PACKETS = 100;
struct UlRx {
    bool     paired = false;      // a link ID is known (set, or learned from the first valid frame)
    uint32_t linkId = 0;
    bool     haveLast = false;    // a counter was accepted (or restored from flash)
    uint32_t last = 0;            // the last accepted counter
    uint32_t accepted = 0;        // since the start
    uint32_t lost = 0;            // counters skipped by the accepted ones (gaps)
    uint32_t restarts = 0;        // counter jumps of UL_TX_MARK_STEP or more: a restart of the sender (its counter jumps ahead), not lost packets
    uint32_t replays = 0;         // refused: counter not higher than the last
    uint32_t badMic = 0;          // refused: frame of the link ID but not authentic
    uint32_t savedLast = 0;       // what flash holds
    bool     savedHave = false;
    uint32_t sincePackets = 0;    // accepted since the last save
    uint32_t savedAtMs = 0;
};
enum UlAccept : uint8_t { UL_ACCEPT = 0, UL_REPLAY };
// An authentic frame with this counter: taken or refused as a replay. Counts lost packets (not for the first one); a step of
// UL_TX_MARK_STEP or more is a sender restart (counted apart, not as lost).
UlAccept ulRxAccept(UlRx& s, uint32_t counter);
// Time to write the last counter to flash? (changed, and 10 min or 100 packets since the last write.)
bool ulRxShouldSave(const UlRx& s, uint32_t nowMs);
void ulRxSaved(UlRx& s, uint32_t nowMs);
// After an unclean restart (panic, watchdog, brownout) the stored counter may be up to UL_RX_SAVE_EVERY_PACKETS behind the last one
// accepted before the crash, so a repeat of the last minutes would pass. The restored counter therefore jumps ahead by that many:
// those repeats are refused (the sender's own packets pass again once its counter is above the new one - the gap is lost on
// purpose). Returns the jump applied (0: nothing stored, clean restart, or the counter is at its end). Flash keeps the old value.
uint32_t ulRxAfterUncleanRestart(UlRx& s, bool unclean);
// "Accept the sender's next counter": forget the stored counter once (the sender was re-flashed or reset). The link ID stays.
void ulRxRepair(UlRx& s);

// Sender: a high-water mark in flash, saved every UL_TX_MARK_STEP packets; after a restart the counter jumps ahead by that
// step, so a counter is never used twice. The mark is saved BEFORE the first packet that could pass it.
constexpr uint32_t UL_TX_MARK_STEP = 100;
// The counter never wraps: a repeated counter would repeat the CCM nonce and the receiver would refuse the sender for ever. Past this value
// nothing is sent until a new key starts a new counter space (ulKeyTag). The room above it holds the restart jump.
constexpr uint32_t UL_TX_COUNTER_MAX = 0xFFFFFF00u;
struct UlTx {
    uint32_t counter = 0;   // the last one used
    uint32_t mark = 0;      // what flash holds (or has to hold)
};
// At the start: `stored` = the mark in flash (0 = none). The new mark (to save now) is in s.mark.
void ulTxStart(UlTx& s, uint32_t stored);
// The next counter, 0 = used up (UL_TX_COUNTER_MAX reached: nothing may be sent). saveMark: s.mark changed and has to go to flash
// before this packet is sent.
// skipSlots: raster slots given up since the last packet (skipped too late, budget, update running): the counter advances for them too,
// so the counter is the slot index and the receiver sees exactly how many packets it missed.
uint32_t ulTxNext(UlTx& s, bool& saveMark, uint32_t skipSlots = 0);
inline bool ulTxUsedUp(const UlTx& s) { return s.counter >= UL_TX_COUNTER_MAX; }

// A key starts its own counter space: a 32-bit tag of the key (never the key itself) is kept next to the counters; another tag = another key.
uint32_t ulKeyTag(const uint8_t key[UL_KEY_LEN]);
// Sender at the start: the stored mark counts only for the key it was made with (else counting starts anew). The mark to save is in s.mark.
void ulTxStartKeyed(UlTx& s, uint32_t storedMark, uint32_t storedTag, uint32_t tag);
// Receiver: the key changed against the tag of the stored counter - the counter is forgotten like by "accept the next counter". true = changed.
bool ulRxKeyChanged(UlRx& s, uint32_t storedTag, uint32_t tag);

// ---- send raster of the far node ----
// Send slots are anchor + n x interval. A packet that finds the radio busy (a LoRaWAN uplink, a sensor packet) is sent as soon
// as possible, but the next slot stays on the raster (no drift); one that would be later than half an interval is skipped
// (counted) instead of going out close to the next one. A packet within `tolMs` of its slot (cycle jitter) re-anchors the raster.
struct UlTxRaster {
    bool     have = false;
    uint32_t nextMs = 0;       // the next slot
    uint32_t intervalMs = 0;
};
enum UlSlot : uint8_t { UL_SLOT_WAIT = 0, UL_SLOT_SEND };
// Called once per cycle. SEND = a packet is due (retry next cycle if the radio was busy). skipped = slots given up since the
// last call (too late). A new or changed interval starts the raster anew (send at once).
// offsetMs (ulTxOffsetMs): the raster starts that much later, so senders with the same interval do not meet.
UlSlot ulTxSlot(UlTxRaster& r, uint32_t nowMs, uint32_t intervalMs, uint32_t tolMs, uint32_t& skipped, uint32_t offsetMs = 0);
// The raster offset of a sender: (link ID mod 16) / 16 of the interval, fixed per sender (several far nodes with the same interval spread over the interval).
uint32_t ulTxOffsetMs(uint32_t linkId, uint32_t intervalMs);
// The packet of the current slot went out at nowMs.
void ulTxSlotSent(UlTxRaster& r, uint32_t nowMs, uint32_t tolMs);

// ---- several far nodes (the network-sensor slots) ----
// The link ID in the header (before the MIC is checked) picks the slot; only that slot's key is tried.
bool ulPeekLinkId(const uint8_t* frame, size_t len, uint32_t& id);   // false = not a link frame (too short, no 'UL', other version)
struct UlDispatchSlot { bool on; bool keyOk; bool paired; uint32_t linkId; };   // paired = a link ID is set or learned
// The slot for a link ID: the one that knows it (learn = false); else, when exactly one slot is waiting for its first sender (on, key ok,
// not paired), that one (learn = true; it takes the ID after a valid MIC); else -1 (counted as "other link ID").
int ulRxPick(const UlDispatchSlot* s, int n, uint32_t linkId, bool& learn);
// Two slots with the same link ID are refused on save: true = `id` is already used by a slot other than `except` (ids[i] valid when set[i]).
bool ulIdTaken(const uint32_t* ids, const bool* set, int n, uint32_t id, int except);

// ---- receive windows of the home node ----
// The home node's radio is shared with the FSK sensors. Predicted packets of known FSK sensors come first; the UWN-Link is
// predicted too (below) and its window is taken even if a sensor's packet is due. In all the rest of the time the radio
// listens to the link (also before the first packet: the search is fast) - except an FSK slot, one tenth of the time, long
// enough for one rotation of the FSK phases, so new or lost FSK sensors are still found.
//
// Once packets arrive the interval is learned (time / counter difference) and the window opens around the predicted time
// (RF_SCHED_EARLY / LATE before / after, plus the airtime) and adapts: it widens a second per missed or nearly-missed packet
// (up to max(5 s, 15 % of the interval)), shrinks slowly when packets come well centred, and its centre follows the mean
// lateness (a sender whose packets are delayed by its own LoRaWAN uplinks). After RF_SCHED_MAX_MISSED silent intervals the
// prediction ends (the free listening goes on).
struct UlRxLink {
    bool     haveLast = false;
    uint32_t lastMs = 0;        // millis() of the last accepted packet
    uint32_t periodMs = 0;      // learned interval (0 = none)
    uint32_t airMs = 0;         // airtime of the last packet
    uint32_t lastCounter = 0;   // frame counter of the last accepted packet (gaps tell exactly how many packets were lost)
    uint32_t anchorMs = 0;      // the anchor: a received packet (time, counter); the expected time of counter c is
    uint32_t anchorCounter = 0; //   anchorMs + (c - anchorCounter) x period
    int32_t  offsetMs = 0;      // the window centre's offset from the expected time: the mean lateness of the packets
    uint32_t widenMs = 0;       // the window's half-width beyond RF_SCHED_EARLY / LATE
    uint32_t tight = 0;         // packets in a row well within the window
    uint32_t missNoted = 0;     // windows without a packet since the last packet already counted into widenMs
    uint32_t pendingMs = 0;     // a deviating interval seen once (taken when the next one agrees)
};
// The window centre of the packet with the last counter (the next ones follow at one interval each).
inline uint32_t ulRxCentreMs(const UlRxLink& l) { return l.anchorMs + (l.lastCounter - l.anchorCounter) * l.periodMs + (uint32_t)l.offsetMs; }
constexpr uint32_t UL_WIDEN_STEP_MS = 250, UL_SHRINK_STEP_MS = 250, UL_SHRINK_AFTER = 4, UL_WIDEN_MIN_HALF_MS = 5000;
constexpr uint32_t UL_MISS_WIDEN_MS = 1000;   // a predicted window that passed without a packet
constexpr uint32_t UL_TICK_GRACE_MS = 500;    // a packet processed this late after its window's end is no miss (the loop's pass time)
void ulRxNoteSearch(UlRxLink& l, uint32_t nowMs);                      // (re)start the search
// An accepted packet. The counter is the sender's slot index, so the expected time of every counter is known exactly: the lateness
// of a packet is its arrival minus the expected time (exact after gaps), the interval is the time / counter difference between the
// anchor and this packet (the longer apart, the more precise). A deviating interval (> 10 % against the last packet) is taken when
// the next packet agrees with it (a delayed packet must not look like a new interval); then, and after a sender restart jump
// (counter step >= UL_TX_MARK_STEP) or a counter that went back, this packet becomes the new anchor. Adapts the window: the centre
// follows the mean lateness (half of the deviation per packet, so a constant delay of the sender is absorbed by the centre), the width
// widens only when a packet came in the outer 20 % of the window or outside it, and then by what is needed (|deviation| - 0.8 x half
// width, in steps of UL_WIDEN_STEP_MS), and shrinks by UL_SHRINK_STEP_MS after UL_SHRINK_AFTER well-centred packets. `why` (optional)
// gets a short reason ("widen", "shrink", "centred", "reanchor") for the debug log.
void ulRxNotePacket(UlRxLink& l, uint32_t nowMs, uint32_t airMs, uint32_t counter, int32_t* devMs = nullptr, const char** why = nullptr);
// Called every pass: a predicted window that ended without a packet (by more than UL_TICK_GRACE_MS) widens the next ones by UL_MISS_WIDEN_MS.
void ulRxTick(UlRxLink& l, int sf, uint32_t nowMs);
// A window of the schedule: around a predicted packet (locked; taken even if a sensor's packet is due). Outside it open = false.
struct UlWindow { bool open; bool locked; uint32_t untilMs; };
UlWindow ulRxWindowNow(const UlRxLink& l, int sf, uint32_t nowMs);
// The predicted window [fromMs, toMs) that has not ended at nowMs, `ahead` windows further on (0 = the next one) - for the radio
// plan. false = none (no interval learned yet, or the link is lost).
bool ulRxPredicted(const UlRxLink& l, uint32_t nowMs, int ahead, uint32_t& fromMs, uint32_t& toMs);

// Free listening (nothing predicted): how long the link may listen from nowMs, 0 = FSK slot now. The slot is 1 / 10 of the time
// (fskSlotMs at the start of every 10 x fskSlotMs on the millis() clock; fskSlotMs = one rotation of the FSK phases, 0 = none).
constexpr uint32_t UL_FREE_CHUNK_MS = 2000;   // a free window is renewed this often (the FSK sensors' predicted packets are checked then)
constexpr uint32_t UL_FSK_SHARE = 10;
// sharePercent: the FSK search's share of the time (ulFskPlan; 100 = the link does not listen freely at all).
uint32_t ulFreeListenMs(uint32_t nowMs, uint32_t fskSlotMs, uint32_t sharePercent = UL_FSK_SHARE);

// How much of the free time the FSK search gets. The link's predicted windows are always kept; this is about the rest.
//  START   after the start (and after the receive settings changed), for at most UL_FSK_START_MS and while a sensor expected (the sensors
//          seen in the last 24 h / the ★ sensors) is not locked (no learned interval) again: the FSK search has the free time; the link
//          listens freely only if it has never been locked (then half of the time).
//  RECOVER afterwards, while a recently seen sensor (seen in the last hour) has no learned interval: 30 % FSK.
//  NORMAL  otherwise 10 %.
constexpr uint32_t UL_FSK_START_MS = 300000, UL_FSK_RECENT_MS = 3600000UL, UL_FSK_EXPECT_MS = 86400000UL;
constexpr uint32_t UL_FSK_SHARE_START_SEARCH = 50, UL_FSK_SHARE_RECOVER = 30;
enum UlFskMode : uint8_t { UL_FSK_NORMAL = 0, UL_FSK_RECOVER, UL_FSK_START };
struct UlFskInput { uint32_t sinceMs; int expected; int locked; int recentUnlocked; bool linkLocked; };
struct UlFskPlan { uint32_t sharePercent; UlFskMode mode; };
UlFskPlan ulFskPlan(const UlFskInput& in);

// The share of the radio's time spent on the link, over the last 10 minutes (status page): 20 buckets of 30 s.
struct UlShare {
    static constexpr int N = 20;
    static constexpr uint32_t BUCKET_MS = 30000;
    uint32_t link[N] = {}, other[N] = {};
    uint32_t bucketMs = 0, lastMs = 0;
    int      cur = 0;
    bool     have = false;
};
// Time since the last call goes to the link (linkNow = the link had the radio in that time) or to the rest.
void ulShareAdd(UlShare& s, uint32_t nowMs, bool linkNow);
// Percent of the link; -1 = nothing counted yet.
int  ulShareLinkPercent(const UlShare& s);
