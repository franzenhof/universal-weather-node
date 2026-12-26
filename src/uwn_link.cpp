#include "uwn_link.h"
#include "hash_util.h"
#include "rf_schedule.h"
#include <math.h>
#include <string.h>

uint32_t ulLinkId(const uint8_t mac[6])
{
    uint32_t h = fnv1a(mac, 6);   // FNV-1a over the MAC and a tag (the style of vsDeriveId)
    h = fnv1aStr("uwn-link", h);
    return h ? h : 1;
}

namespace {
int hexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

void nonceOf(uint32_t linkId, uint32_t counter, uint8_t n[UL_NONCE_LEN])
{
    memset(n, 0, UL_NONCE_LEN);
    put32(n, linkId);
    put32(n + 4, counter);
    n[8] = 0x01;   // from the far node to the home node
}
} // namespace

bool ulParseLinkId(const char* s, uint32_t& id)
{
    if (!s) return false;
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        const int d = hexVal(s[i]);
        if (d < 0) return false;
        v = v << 4 | (uint32_t)d;
    }
    if (s[8]) return false;
    id = v;
    return true;
}

bool ulParseKey(const char* hex, uint8_t key[UL_KEY_LEN])
{
    if (!hex) return false;
    uint8_t k[UL_KEY_LEN];
    for (size_t i = 0; i < UL_KEY_LEN; i++) {
        const int a = hexVal(hex[2 * i]);
        if (a < 0) return false;
        const int b = hexVal(hex[2 * i + 1]);
        if (b < 0) return false;
        k[i] = (uint8_t)(a << 4 | b);
    }
    if (hex[2 * UL_KEY_LEN]) return false;
    memcpy(key, k, UL_KEY_LEN);
    return true;
}

uint32_t ulAirtimeMs(int sf, size_t frameLen)
{
    if (sf < UL_SF_MIN) sf = UL_SF_MIN;
    if (sf > UL_SF_MAX) sf = UL_SF_MAX;
    const double tSym = (double)(1u << sf) / (UL_BW_KHZ * 1000.0) * 1000.0;   // ms
    const int de = tSym > 16.0 ? 1 : 0;                                      // low data rate optimisation (SF11 / SF12 at 125 kHz)
    const double tPre = (UL_PREAMBLE + 4.25) * tSym;
    // explicit header, CRC on: 8 * PL - 4 * SF + 28 + 16
    const double num = 8.0 * (double)frameLen - 4.0 * sf + 28.0 + 16.0;
    double n = ceil(num / (4.0 * (sf - 2 * de))) * UL_CODING_RATE;
    if (n < 0) n = 0;
    return (uint32_t)ceil(tPre + (8.0 + n) * tSym);
}

float ulBudgetPercent(uint32_t airMs, uint32_t intervalSec)
{
    if (!intervalSec) return 0.0f;
    return (float)((double)airMs * 3600.0 / (double)intervalSec / (double)UL_BAND_BUDGET_MS * 100.0);
}

size_t ulSeal(UlCcmFn ccm, const uint8_t key[UL_KEY_LEN], uint32_t linkId, uint32_t counter, const uint8_t* payload, size_t payloadLen,
              uint8_t* out, size_t cap)
{
    if (!ccm || !payload || !payloadLen || payloadLen > UL_MAX_PAYLOAD || cap < UL_HEADER_LEN + payloadLen + UL_MIC_LEN) return 0;
    out[0] = 'U'; out[1] = 'L'; out[2] = UL_VERSION;
    put32(out + 3, linkId);
    put32(out + 7, counter);
    uint8_t nonce[UL_NONCE_LEN];
    nonceOf(linkId, counter, nonce);
    if (!ccm(true, key, nonce, out, UL_HEADER_LEN, payload, payloadLen, out + UL_HEADER_LEN, out + UL_HEADER_LEN + payloadLen)) return 0;
    return UL_HEADER_LEN + payloadLen + UL_MIC_LEN;
}

UlOpenResult ulOpen(UlCcmFn ccm, const uint8_t key[UL_KEY_LEN], const uint8_t* frame, size_t len, UlHeader& h, uint8_t* payload, size_t cap,
                    size_t& payloadLen)
{
    payloadLen = 0;
    h = UlHeader{ 0, 0 };
    if (!ccm || !frame || len < UL_HEADER_LEN + 1 + UL_MIC_LEN) return UL_OPEN_SHORT;
    if (frame[0] != 'U' || frame[1] != 'L') return UL_OPEN_NOT_LINK;
    if (frame[2] != UL_VERSION) return UL_OPEN_VERSION;
    h.linkId = get32(frame + 3);
    h.counter = get32(frame + 7);
    const size_t n = len - UL_HEADER_LEN - UL_MIC_LEN;
    if (n > cap) return UL_OPEN_SHORT;
    uint8_t nonce[UL_NONCE_LEN], tag[UL_MIC_LEN];
    nonceOf(h.linkId, h.counter, nonce);
    memcpy(tag, frame + UL_HEADER_LEN + n, UL_MIC_LEN);
    if (!ccm(false, key, nonce, frame, UL_HEADER_LEN, frame + UL_HEADER_LEN, n, payload, tag)) return UL_OPEN_BAD_MIC;
    payloadLen = n;
    return UL_OPEN_OK;
}

UlAccept ulRxAccept(UlRx& s, uint32_t counter)
{
    if (s.haveLast && counter <= s.last) { s.replays++; return UL_REPLAY; }
    if (s.haveLast) {
        if (counter - s.last >= UL_TX_MARK_STEP) s.restarts++;   // the sender's restart jump (uwn_link.h), not packets lost on the way
        else s.lost += counter - s.last - 1;
    }
    s.haveLast = true;
    s.last = counter;
    s.accepted++;
    s.sincePackets++;
    return UL_ACCEPT;
}

bool ulRxShouldSave(const UlRx& s, uint32_t nowMs)
{
    if (!s.haveLast || (s.savedHave && s.savedLast == s.last)) return false;
    return !s.savedHave || s.sincePackets >= UL_RX_SAVE_EVERY_PACKETS || nowMs - s.savedAtMs >= UL_RX_SAVE_EVERY_MS;
}

void ulRxSaved(UlRx& s, uint32_t nowMs)
{
    s.savedHave = s.haveLast;
    s.savedLast = s.last;
    s.sincePackets = 0;
    s.savedAtMs = nowMs;
}

uint32_t ulRxAfterUncleanRestart(UlRx& s, bool unclean)
{
    if (!unclean || !s.haveLast) return 0;
    const uint32_t room = 0xFFFFFFFFu - s.last;
    const uint32_t jump = room < UL_RX_SAVE_EVERY_PACKETS ? room : UL_RX_SAVE_EVERY_PACKETS;
    s.last += jump;
    return jump;
}

void ulRxRepair(UlRx& s)
{
    s.haveLast = false;
    s.last = 0;
    s.lost = 0;
    s.restarts = 0;
    s.sincePackets = 0;
    s.savedHave = false;   // flash holds a counter that no longer applies: the next save overwrites it
}

void ulTxStart(UlTx& s, uint32_t stored)
{
    // the packets of the run before were all below this; never past the limit (then nothing is sent)
    s.counter = stored > UL_TX_COUNTER_MAX - UL_TX_MARK_STEP ? UL_TX_COUNTER_MAX : stored + UL_TX_MARK_STEP;
    s.mark = s.counter;                     // saved at once (the caller)
}

uint32_t ulTxNext(UlTx& s, bool& saveMark, uint32_t skipSlots)
{
    saveMark = false;
    if (s.counter >= UL_TX_COUNTER_MAX || skipSlots >= UL_TX_COUNTER_MAX - s.counter) return 0;
    s.counter += skipSlots + 1;
    if (s.counter >= s.mark + UL_TX_MARK_STEP) { s.mark = s.counter; saveMark = true; }
    return s.counter;
}

// ---- send raster ----
uint32_t ulTxOffsetMs(uint32_t linkId, uint32_t intervalMs)
{
    return (uint32_t)((uint64_t)intervalMs * (linkId % 16) / 16);
}

UlSlot ulTxSlot(UlTxRaster& r, uint32_t nowMs, uint32_t intervalMs, uint32_t tolMs, uint32_t& skipped, uint32_t offsetMs)
{
    skipped = 0;
    if (!r.have || r.intervalMs != intervalMs) { r.have = true; r.intervalMs = intervalMs; r.nextMs = nowMs + offsetMs; }
    const int32_t late = (int32_t)(nowMs - r.nextMs), half = (int32_t)(intervalMs / 2);
    if (late > half) {   // later than half an interval: this slot is given up, the packet would be near the next one
        skipped = ((uint32_t)(late - half) + intervalMs - 1) / intervalMs;
        r.nextMs += skipped * intervalMs;
    }
    return (int32_t)(nowMs + tolMs - r.nextMs) >= 0 ? UL_SLOT_SEND : UL_SLOT_WAIT;
}

void ulTxSlotSent(UlTxRaster& r, uint32_t nowMs, uint32_t tolMs)
{
    const int32_t late = (int32_t)(nowMs - r.nextMs);
    r.nextMs = late <= (int32_t)tolMs ? nowMs + r.intervalMs : r.nextMs + r.intervalMs;   // a deferred packet keeps the raster, normal jitter re-anchors it
}

// ---- windows ----
namespace {
uint32_t windowAir(const UlRxLink& l, int sf) { return l.airMs ? l.airMs : ulAirtimeMs(sf, ulFrameLen(60)); }
uint32_t maxWiden(const UlRxLink& l)
{
    const uint32_t half = l.periodMs / 100 * 15 > UL_WIDEN_MIN_HALF_MS ? l.periodMs / 100 * 15 : UL_WIDEN_MIN_HALF_MS;
    return half - RF_SCHED_EARLY_MS;
}
void widen(UlRxLink& l, uint32_t ms)
{
    l.widenMs += ms;
    if (l.widenMs > maxWiden(l)) l.widenMs = maxWiden(l);
    l.tight = 0;
}
bool near10(uint32_t a, uint32_t b) { return a * 10 >= b * 9 && a * 10 <= b * 11; }

// The first predicted packet time cen + k * period that is not over yet (k >= 1); false when the link counts as lost.
bool nextDue(const UlRxLink& l, uint32_t nowMs, uint32_t airMs, int ahead, uint32_t& due, uint32_t& k)
{
    if (!l.haveLast || !l.periodMs) return false;
    const uint32_t cen = ulRxCentreMs(l);
    const int32_t age = (int32_t)(nowMs - cen);
    const uint32_t over = RF_SCHED_LATE_MS + l.widenMs + airMs;
    k = age <= (int32_t)(l.periodMs + over) ? 1 : ((uint32_t)age - over + l.periodMs - 1) / l.periodMs;
    if (k > RF_SCHED_MAX_MISSED) return false;
    k += (uint32_t)ahead;
    due = cen + k * l.periodMs;
    return true;
}
} // namespace

void ulRxNoteSearch(UlRxLink& l, uint32_t) { l = UlRxLink(); }

void ulRxNotePacket(UlRxLink& l, uint32_t nowMs, uint32_t airMs, uint32_t counter, int32_t* devMs, const char** whyOut)
{
    const char* why = "reanchor";
    bool reanchor = !l.haveLast || counter <= l.lastCounter || counter - l.lastCounter >= UL_TX_MARK_STEP;   // first packet, counter went back, restart jump
    // the lateness against the expected time of this counter (exact, also after gaps), measured with the interval known so far
    int32_t dev = 0;
    uint32_t ad = 0, half = RF_SCHED_EARLY_MS + l.widenMs;
    if (!reanchor && l.periodMs) {
        dev = (int32_t)(nowMs - (l.anchorMs + (counter - l.anchorCounter) * l.periodMs)) - l.offsetMs;
        ad = dev < 0 ? (uint32_t)-dev : (uint32_t)dev;
    }
    const bool tight = ad <= half / 2;
    if (!reanchor) {
        const uint32_t diff = counter - l.lastCounter;
        const uint32_t c = (nowMs - l.lastMs) / diff;   // the interval from the last packet
        if (c >= (uint32_t)UL_INTERVAL_MIN_S * 900u && c <= (uint32_t)UL_INTERVAL_MAX_S * 1100u) {   // plausible (±10 % of the setting range)
            if (!l.periodMs) { l.periodMs = c; l.anchorMs = l.lastMs; l.anchorCounter = l.lastCounter; l.offsetMs = 0; }   // (the anchor is the first packet)
            else if (near10(c, l.periodMs)) {
                l.pendingMs = 0;
                const uint32_t dc = counter - l.anchorCounter;   // a well centred packet over the anchor: the longer the baseline the more precise
                const uint32_t cb = (nowMs - l.anchorMs) / dc;
                if (near10(cb, l.periodMs) && (dc < 8 || tight)) {   // a short baseline always (the anchor defines the interval then); a long one when centred
                    // a long baseline refines the interval only: the expected time of this packet stays (else the next prediction would follow this packet's jitter)
                    if (dc >= 8) l.offsetMs += (int32_t)((int64_t)((int32_t)l.periodMs - (int32_t)cb) * (int64_t)dc);
                    l.periodMs = cb;
                }
            } else if (l.pendingMs && near10(c, l.pendingMs)) { l.periodMs = c; l.pendingMs = 0; l.widenMs = 0; reanchor = true; }   // a changed interval
            else l.pendingMs = c;
        }
    }
    if (reanchor || !l.periodMs) {
        l.anchorMs = nowMs; l.anchorCounter = counter; l.offsetMs = 0;
    } else {
        if (ad > l.periodMs / 2) { l.anchorMs = nowMs; l.anchorCounter = counter; l.offsetMs = 0; ad = 0; }   // far off the raster: start over from this packet (no widening for it)
        else {
            // the centre follows the mean lateness: fast (half of the deviation) for a deviation outside the window (a delayed sender), slowly (1/8) for jitter inside the
            // window - jitter must not drag the centre around and widen the window
            const int32_t d2 = (int32_t)(ad > half ? half : ad) / (ad > half ? 2 : 8);
            l.offsetMs += dev < 0 ? -d2 : d2;
            why = "centred";
        }
        if (ad * 5 > half * 4) {   // in the outer 20 % of the window or outside it: widen by what is needed (the rest is the centre's job)
            const uint32_t need = ad - half * 4 / 5, step = (need + UL_WIDEN_STEP_MS - 1) / UL_WIDEN_STEP_MS * UL_WIDEN_STEP_MS;
            widen(l, step ? step : UL_WIDEN_STEP_MS);
            why = "widen";
        } else if (l.widenMs) {                                 // inside the inner 80 %: shrink slowly
            if (++l.tight >= UL_SHRINK_AFTER) { l.widenMs = l.widenMs > UL_SHRINK_STEP_MS ? l.widenMs - UL_SHRINK_STEP_MS : 0; l.tight = 0; why = "shrink"; }
        } else l.tight = 0;
    }
    if (!reanchor && l.periodMs && counter - l.anchorCounter > 500) { l.anchorMs += (counter - l.anchorCounter) * l.periodMs; l.anchorCounter = counter; }   // (keeps the products small)
    if (devMs) *devMs = dev;
    if (whyOut) *whyOut = why;
    l.missNoted = 0;
    l.lastCounter = counter;
    l.haveLast = true;
    l.lastMs = nowMs;
    l.airMs = airMs;
}

void ulRxTick(UlRxLink& l, int sf, uint32_t nowMs)
{
    uint32_t due, k;
    if (!nextDue(l, nowMs - UL_TICK_GRACE_MS, windowAir(l, sf), 0, due, k) || k - 1 <= l.missNoted) return;
    widen(l, (k - 1 - l.missNoted) * UL_MISS_WIDEN_MS);   // a window passed without a packet
    l.missNoted = k - 1;
}

UlWindow ulRxWindowNow(const UlRxLink& l, int sf, uint32_t nowMs)
{
    const uint32_t a = windowAir(l, sf);
    uint32_t due, k;
    UlWindow w = { false, false, nowMs };
    if (!nextDue(l, nowMs, a, 0, due, k)) return w;
    const uint32_t from = due - RF_SCHED_EARLY_MS - l.widenMs, to = due + RF_SCHED_LATE_MS + l.widenMs + a;
    w.open = (int32_t)(nowMs - from) >= 0 && (int32_t)(to - nowMs) > 0;
    w.locked = true;
    w.untilMs = to;
    return w;
}

bool ulRxPredicted(const UlRxLink& l, uint32_t nowMs, int ahead, uint32_t& fromMs, uint32_t& toMs)
{
    uint32_t due, k;
    if (!nextDue(l, nowMs, l.airMs, ahead < 0 ? 0 : ahead, due, k)) return false;
    fromMs = due - RF_SCHED_EARLY_MS - l.widenMs;
    toMs = due + RF_SCHED_LATE_MS + l.widenMs + l.airMs;
    return true;
}

uint32_t ulFreeListenMs(uint32_t nowMs, uint32_t fskSlotMs, uint32_t sharePercent)
{
    if (!fskSlotMs) return UL_FREE_CHUNK_MS;
    if (sharePercent >= 100) return 0;
    if (sharePercent < 1) sharePercent = 1;
    const uint32_t cycle = fskSlotMs * 100 / sharePercent, pos = nowMs % cycle;
    if (pos < fskSlotMs) return 0;
    return cycle - pos < UL_FREE_CHUNK_MS ? cycle - pos : UL_FREE_CHUNK_MS;
}

void ulShareAdd(UlShare& s, uint32_t nowMs, bool linkNow)
{
    if (!s.have) { s.have = true; s.bucketMs = s.lastMs = nowMs; return; }
    uint32_t dt = nowMs - s.lastMs;
    s.lastMs = nowMs;
    if (dt > 5000) dt = 5000;   // a pause in the calls is no listening
    while (nowMs - s.bucketMs >= UlShare::BUCKET_MS) {   // the next bucket (cleared); a long gap clears at most all of them
        s.cur = (s.cur + 1) % UlShare::N;
        s.link[s.cur] = s.other[s.cur] = 0;
        s.bucketMs += UlShare::BUCKET_MS;
        if (nowMs - s.bucketMs >= UlShare::N * UlShare::BUCKET_MS) { s.bucketMs = nowMs; break; }
    }
    (linkNow ? s.link : s.other)[s.cur] += dt;
}

int ulShareLinkPercent(const UlShare& s)
{
    uint64_t l = 0, o = 0;
    for (int i = 0; i < UlShare::N; i++) { l += s.link[i]; o += s.other[i]; }
    return l + o ? (int)((l * 100 + (l + o) / 2) / (l + o)) : -1;
}

uint32_t ulKeyTag(const uint8_t key[UL_KEY_LEN])
{
    // FNV-1a over a tag and the key; 32 bits of 128: no way back to the key
    return fnv1a(key, UL_KEY_LEN, fnv1aStr("uwn-link-key"));
}

void ulTxStartKeyed(UlTx& s, uint32_t storedMark, uint32_t storedTag, uint32_t tag)
{
    ulTxStart(s, storedTag == tag ? storedMark : 0);
}

bool ulRxKeyChanged(UlRx& s, uint32_t storedTag, uint32_t tag)
{
    if (storedTag == tag) return false;
    ulRxRepair(s);
    return true;
}

bool ulPeekLinkId(const uint8_t* frame, size_t len, uint32_t& id)
{
    if (!frame || len < UL_HEADER_LEN + 1 + UL_MIC_LEN || frame[0] != 'U' || frame[1] != 'L' || frame[2] != UL_VERSION) return false;
    id = get32(frame + 3);
    return true;
}

int ulRxPick(const UlDispatchSlot* s, int n, uint32_t linkId, bool& learn)
{
    learn = false;
    int waiting = -1, waitingN = 0;
    for (int i = 0; i < n; i++) {
        if (!s[i].on || !s[i].keyOk) continue;
        if (s[i].paired) { if (s[i].linkId == linkId) return i; }
        else { waiting = i; waitingN++; }
    }
    if (waitingN != 1) return -1;
    learn = true;
    return waiting;
}

bool ulIdTaken(const uint32_t* ids, const bool* set, int n, uint32_t id, int except)
{
    for (int i = 0; i < n; i++) if (i != except && set[i] && ids[i] == id) return true;
    return false;
}

UlFskPlan ulFskPlan(const UlFskInput& in)
{
    if (in.sinceMs < UL_FSK_START_MS && in.locked < in.expected) return { in.linkLocked ? 100u : UL_FSK_SHARE_START_SEARCH, UL_FSK_START };
    if (in.recentUnlocked > 0) return { UL_FSK_SHARE_RECOVER, UL_FSK_RECOVER };
    return { UL_FSK_SHARE, UL_FSK_NORMAL };
}
