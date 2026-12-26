// UWN-Link (src/uwn_link.cpp): frame, replay rules, airtime, receive windows. The AES-128-CCM itself is mbedtls on the device
// (uwn_link_run.cpp); the host has no mbedtls, so the frame code is tested with a stand-in that has the same interface: a
// keystream XOR and a keyed 8-byte tag over the nonce, the authenticated data and the ciphertext. What is tested here is the
// framing, the nonce / counter handling and that a changed byte of the header or the payload is refused - not the cipher.
#include "uwn_link.h"
#include "rf_schedule.h"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
uint64_t mix(uint64_t h, uint8_t b) { h ^= b; h *= 1099511628211ULL; return h; }

bool fakeCcm(bool enc, const uint8_t key[UL_KEY_LEN], const uint8_t nonce[UL_NONCE_LEN], const uint8_t* aad, size_t aadLen,
             const uint8_t* in, size_t len, uint8_t* out, uint8_t tag[UL_MIC_LEN])
{
    uint64_t ks = 14695981039346656037ULL;
    for (size_t i = 0; i < UL_KEY_LEN; i++) ks = mix(ks, key[i]);
    for (size_t i = 0; i < UL_NONCE_LEN; i++) ks = mix(ks, nonce[i]);
    uint8_t c[256];
    for (size_t i = 0; i < len; i++) { ks = mix(ks, (uint8_t)i); c[i] = (uint8_t)(ks >> 24); }
    uint8_t tmp[256];
    for (size_t i = 0; i < len; i++) tmp[i] = in[i] ^ c[i];
    const uint8_t* ct = enc ? tmp : in;   // the tag covers the ciphertext
    uint64_t t = 1469598103934665603ULL;
    for (size_t i = 0; i < UL_KEY_LEN; i++) t = mix(t, key[i] ^ 0x5A);
    for (size_t i = 0; i < UL_NONCE_LEN; i++) t = mix(t, nonce[i]);
    for (size_t i = 0; i < aadLen; i++) t = mix(t, aad[i]);
    for (size_t i = 0; i < len; i++) t = mix(t, ct[i]);
    uint8_t calc[UL_MIC_LEN];
    for (int i = 0; i < 8; i++) calc[i] = (uint8_t)(t >> (8 * i));
    if (enc) { memcpy(out, tmp, len); memcpy(tag, calc, UL_MIC_LEN); return true; }
    if (memcmp(calc, tag, UL_MIC_LEN)) return false;
    memcpy(out, tmp, len);
    return true;
}

// what the frame code hands to the cipher: the nonce layout and the authenticated data are part of the format (docs/uwn-link.md)
uint8_t seenNonce[UL_NONCE_LEN], seenAad[UL_HEADER_LEN], seenTag[UL_MIC_LEN];
size_t  seenAadLen = 0, seenLen = 0;
bool recordingCcm(bool enc, const uint8_t key[UL_KEY_LEN], const uint8_t nonce[UL_NONCE_LEN], const uint8_t* aad, size_t aadLen,
                  const uint8_t* in, size_t len, uint8_t* out, uint8_t tag[UL_MIC_LEN])
{
    memcpy(seenNonce, nonce, sizeof seenNonce);
    memcpy(seenAad, aad, aadLen < sizeof seenAad ? aadLen : sizeof seenAad);
    seenAadLen = aadLen; seenLen = len;
    if (!enc) memcpy(seenTag, tag, UL_MIC_LEN);
    return fakeCcm(enc, key, nonce, aad, aadLen, in, len, out, tag);
}

const uint8_t KEY[UL_KEY_LEN] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
}

int main()
{
    // ---- ids, keys ----
    {
        const uint8_t mac[6] = { 0x34, 0x85, 0x18, 0xAA, 0xBB, 0xCC }, mac2[6] = { 0x34, 0x85, 0x18, 0xAA, 0xBB, 0xCD };
        assert(ulLinkId(mac) == ulLinkId(mac) && ulLinkId(mac) != ulLinkId(mac2) && ulLinkId(mac) != 0);
        uint32_t id = 0;
        assert(ulParseLinkId("0aBc1234", id) && id == 0x0ABC1234u);
        assert(!ulParseLinkId("0ABC123", id) && !ulParseLinkId("0ABC12345", id) && !ulParseLinkId("0ABC123G", id) && !ulParseLinkId(nullptr, id));
        uint8_t k[UL_KEY_LEN];
        assert(ulParseKey("000102030405060708090a0B0c0D0e0F", k) && k[0] == 0 && k[15] == 15 && k[10] == 10);
        assert(!ulParseKey("000102030405060708090a0B0c0D0e0", k) && !ulParseKey("000102030405060708090a0B0c0D0e0F0", k) &&
               !ulParseKey("000102030405060708090a0B0c0D0e0X", k) && !ulParseKey("", k));
        assert(ulKeyValid("00112233445566778899AABBCCDDEEFF") && !ulKeyValid("hello"));
    }
    // ---- airtime: the Semtech calculator's values (SF7 / SF12, 10 bytes, 125 kHz, 4/5, 8 preamble symbols, explicit header, CRC) ----
    {
        assert(ulAirtimeMs(7, 10) == 42);      // 41.2 ms
        assert(ulAirtimeMs(12, 10) == 992);    // 991.2 ms
        assert(ulAirtimeMs(10, ulFrameLen(40)) > ulAirtimeMs(10, ulFrameLen(20)));
        assert(ulAirtimeMs(11, 30) > ulAirtimeMs(10, 30) && ulAirtimeMs(8, 30) > ulAirtimeMs(7, 30));
        // a 40-byte payload at SF10: 59 bytes on air, about 0.37 s... check the order of magnitude
        const uint32_t a = ulAirtimeMs(10, ulFrameLen(40));
        assert(a > 300 && a < 700);
        assert(ulBudgetPercent(360, 360) > 0.99f && ulBudgetPercent(360, 360) < 1.01f);   // 360 ms every 6 min = 3.6 s an hour = 1 % of 360 s
        assert(ulBudgetPercent(360, 360) == ulBudgetPercent(3600, 3600));
    }
    // ---- frame ----
    {
        uint8_t payload[40];
        for (int i = 0; i < 40; i++) payload[i] = (uint8_t)(i * 7 + 3);
        uint8_t frame[UL_MAX_FRAME];
        const size_t n = ulSeal(fakeCcm, KEY, 0xA1B2C3D4u, 0x01020304u, payload, sizeof(payload), frame, sizeof(frame));
        assert(n == UL_HEADER_LEN + 40 + UL_MIC_LEN && n == ulFrameLen(40));
        assert(frame[0] == 'U' && frame[1] == 'L' && frame[2] == 1);
        assert(frame[3] == 0xD4 && frame[6] == 0xA1 && frame[7] == 0x04 && frame[10] == 0x01);   // little endian
        assert(memcmp(frame + UL_HEADER_LEN, payload, 40) != 0);                                  // encrypted
        UlHeader h;
        uint8_t back[UL_MAX_PAYLOAD];
        size_t bl = 0;
        assert(ulOpen(fakeCcm, KEY, frame, n, h, back, sizeof(back), bl) == UL_OPEN_OK);
        assert(bl == 40 && !memcmp(back, payload, 40) && h.linkId == 0xA1B2C3D4u && h.counter == 0x01020304u);
        // any changed byte is refused: header, payload, MIC
        for (size_t i = 0; i < n; i++) {
            uint8_t bad[UL_MAX_FRAME];
            memcpy(bad, frame, n);
            bad[i] ^= 0x01;
            const UlOpenResult r = ulOpen(fakeCcm, KEY, bad, n, h, back, sizeof(back), bl);
            assert(r != UL_OPEN_OK);
            assert(i < 2 ? r == UL_OPEN_NOT_LINK : i == 2 ? r == UL_OPEN_VERSION : r == UL_OPEN_BAD_MIC);
            assert(bl == 0);
        }
        uint8_t other[UL_KEY_LEN];
        memcpy(other, KEY, sizeof(other));
        other[15] ^= 0x80;
        assert(ulOpen(fakeCcm, other, frame, n, h, back, sizeof(back), bl) == UL_OPEN_BAD_MIC);   // another key
        assert(ulOpen(fakeCcm, KEY, frame, UL_HEADER_LEN + UL_MIC_LEN, h, back, sizeof(back), bl) == UL_OPEN_SHORT);
        assert(ulOpen(fakeCcm, KEY, frame, n - 1, h, back, sizeof(back), bl) == UL_OPEN_BAD_MIC);   // a cut frame
        assert(ulOpen(fakeCcm, KEY, frame, n, h, back, 10, bl) == UL_OPEN_SHORT);                     // no room for the payload
        // the counter is part of the nonce: the same payload under another counter looks different
        uint8_t frame2[UL_MAX_FRAME];
        assert(ulSeal(fakeCcm, KEY, 0xA1B2C3D4u, 0x01020305u, payload, sizeof(payload), frame2, sizeof(frame2)) == n);
        assert(memcmp(frame + UL_HEADER_LEN, frame2 + UL_HEADER_LEN, 40) != 0);
        // limits
        assert(ulSeal(fakeCcm, KEY, 1, 1, payload, 0, frame, sizeof(frame)) == 0);
        assert(ulSeal(fakeCcm, KEY, 1, 1, payload, 40, frame, 20) == 0);
        uint8_t big[UL_MAX_PAYLOAD + 1] = {};
        assert(ulSeal(fakeCcm, KEY, 1, 1, big, UL_MAX_PAYLOAD + 1, frame, sizeof(frame)) == 0);
        assert(ulSeal(fakeCcm, KEY, 1, 1, big, UL_MAX_PAYLOAD, frame, sizeof(frame)) == UL_MAX_FRAME);
    }
    // ---- the format a third implementation has to follow: nonce, authenticated data, tag position ----
    {
        // the reference frame (node's crypto made it: test/uwn_link_vector.test.js); the real cipher is not on the host, the frame code's hand-over is
        static const uint8_t REF[] = { 0x55, 0x4c, 0x01, 0x78, 0x56, 0x34, 0x12, 0x07, 0x00, 0x00, 0x00,
            0xe0, 0x40, 0xba, 0xc1, 0x06, 0x72, 0x17, 0x7f, 0xaf, 0xe9, 0xac, 0x61, 0x32, 0x5d, 0x1b, 0xd6,
            0x5f, 0x32, 0x16, 0xf3, 0x62, 0x47, 0x2f, 0x1a };
        UlHeader h;
        uint8_t pt[UL_MAX_PAYLOAD];
        size_t pl = 0;
        ulOpen(recordingCcm, KEY, REF, sizeof(REF), h, pt, sizeof(pt), pl);   // the stand-in refuses it (another tag); what it was handed is what matters
        assert(h.linkId == 0x12345678u && h.counter == 7);
        static const uint8_t NONCE[UL_NONCE_LEN] = { 0x78, 0x56, 0x34, 0x12, 0x07, 0x00, 0x00, 0x00, 0x01, 0, 0, 0, 0 };
        assert(!memcmp(seenNonce, NONCE, sizeof NONCE));
        assert(seenAadLen == UL_HEADER_LEN && !memcmp(seenAad, REF, UL_HEADER_LEN));
        assert(seenLen == 16);                                                       // 35 bytes - 11 header - 8 MIC
        assert(!memcmp(seenTag, REF + sizeof(REF) - UL_MIC_LEN, UL_MIC_LEN));
        uint8_t out[UL_MAX_FRAME];
        const uint8_t payload[16] = { 'A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P' };
        assert(ulSeal(recordingCcm, KEY, 0x12345678u, 7, payload, 16, out, sizeof out) == sizeof(REF));
        assert(!memcmp(seenNonce, NONCE, sizeof NONCE) && !memcmp(out, REF, UL_HEADER_LEN));   // the header bytes
    }
    // ---- receiver: gaps are fine, old and repeated counters are refused ----
    {
        UlRx r;
        assert(ulRxAccept(r, 5) == UL_ACCEPT && r.last == 5 && r.lost == 0);   // the first one: whatever it is
        assert(ulRxAccept(r, 6) == UL_ACCEPT && r.lost == 0);
        assert(ulRxAccept(r, 10) == UL_ACCEPT && r.lost == 3 && r.last == 10);  // 7, 8, 9 lost: a gap, not an error
        assert(ulRxAccept(r, 10) == UL_REPLAY);                                  // the same packet again
        assert(ulRxAccept(r, 9) == UL_REPLAY && ulRxAccept(r, 1) == UL_REPLAY && ulRxAccept(r, 0) == UL_REPLAY);
        assert(r.replays == 4 && r.last == 10 && r.accepted == 3);
        assert(ulRxAccept(r, 11) == UL_ACCEPT && r.lost == 3);
        assert(ulRxAccept(r, 0xFFFFFFFFu) == UL_ACCEPT);
        assert(ulRxAccept(r, 0xFFFFFFFFu) == UL_REPLAY);
        // after a restart of the home node: the stored counter comes back, an old packet is still refused
        UlRx s;
        s.haveLast = true; s.last = 500; s.savedHave = true; s.savedLast = 500;
        assert(ulRxAccept(s, 400) == UL_REPLAY && ulRxAccept(s, 501) == UL_ACCEPT);
        // re-pair (the sender was re-flashed and counts from 1 again): refused until the user accepts the next counter
        assert(ulRxAccept(s, 3) == UL_REPLAY);
        ulRxRepair(s);
        assert(!s.haveLast && ulRxAccept(s, 3) == UL_ACCEPT && s.last == 3 && s.lost == 0);
        assert(ulRxAccept(s, 4) == UL_ACCEPT && ulRxAccept(s, 3) == UL_REPLAY);
    }
    // ---- after an unclean restart the stored counter jumps ahead by the save interval ----
    {
        UlRx s;
        s.haveLast = true; s.last = 500; s.savedHave = true; s.savedLast = 500;
        // a restart that was planned: nothing changes (the counter was saved at the restart)
        assert(ulRxAfterUncleanRestart(s, false) == 0 && s.last == 500);
        // crash: the last minutes (up to 100 packets after the save) are refused as repeats ...
        assert(ulRxAfterUncleanRestart(s, true) == UL_RX_SAVE_EVERY_PACKETS && s.last == 600 && s.savedLast == 500);
        assert(ulRxAccept(s, 550) == UL_REPLAY && ulRxAccept(s, 600) == UL_REPLAY);
        // ... and the sender's packets pass once its counter is above (the skipped gap is not counted as lost before the first)
        assert(ulRxAccept(s, 601) == UL_ACCEPT);
        // nothing stored: no jump; the end of the counter space: no wrap
        UlRx none;
        assert(ulRxAfterUncleanRestart(none, true) == 0 && !none.haveLast && none.last == 0);
        UlRx top;
        top.haveLast = true; top.last = 0xFFFFFFF0u;
        assert(ulRxAfterUncleanRestart(top, true) == 15 && top.last == 0xFFFFFFFFu);
    }
    // ---- receiver: the last counter goes to flash at most every 10 min or 100 packets ----
    {
        UlRx r;
        uint32_t now = 1000;
        assert(!ulRxShouldSave(r, now));                       // nothing accepted
        ulRxAccept(r, 1);
        assert(ulRxShouldSave(r, now));                        // the first one is kept at once
        ulRxSaved(r, now);
        assert(!ulRxShouldSave(r, now + 1));
        for (uint32_t c = 2; c <= 50; c++) ulRxAccept(r, c);
        assert(!ulRxShouldSave(r, now + 599999));
        assert(ulRxShouldSave(r, now + 600000));               // 10 min
        ulRxSaved(r, now + 600000);
        assert(!ulRxShouldSave(r, now + 600000 + 700000));     // unchanged: nothing to write
        for (uint32_t c = 51; c <= 150; c++) ulRxAccept(r, c);
        assert(ulRxShouldSave(r, now + 600001));               // 100 packets
        ulRxSaved(r, now + 600001);
        assert(r.savedLast == 150 && r.sincePackets == 0);
        ulRxRepair(r);
        ulRxAccept(r, 7);
        assert(ulRxShouldSave(r, now + 600002));               // after a re-pair the old stored counter is replaced at once
    }
    // ---- sender: a restart never repeats a counter ----
    {
        uint32_t flash = 0;           // the stored mark
        uint32_t maxUsed = 0;
        for (int run = 0; run < 7; run++) {
            UlTx t;
            ulTxStart(t, flash);
            flash = t.mark;           // saved at once
            assert(t.counter > maxUsed);
            const int sends = run == 3 ? 0 : run * 60 + 17;   // a run that ends before it sent anything, and short / long ones
            for (int i = 0; i < sends; i++) {
                bool save = false;
                const uint32_t c = ulTxNext(t, save);
                if (save) flash = t.mark;
                assert(c > maxUsed);
                maxUsed = c;
            }
            // power loss: nothing else saved
        }
        assert(maxUsed > 700);
        // the mark in flash is written once per UL_TX_MARK_STEP packets, not per packet
        UlTx t;
        ulTxStart(t, 0);
        int saves = 0;
        for (int i = 0; i < 1000; i++) { bool s = false; ulTxNext(t, s); saves += s; }
        assert(saves == 10);
        // the first start: no stored mark
        UlTx f;
        ulTxStart(f, 0);
        assert(f.counter == UL_TX_MARK_STEP);
    }
    // ---- the counter never wraps; a key is a counter space of its own ----
    {
        UlTx t;
        t.counter = UL_TX_COUNTER_MAX - 2; t.mark = UL_TX_COUNTER_MAX - 50;
        bool save = false;
        assert(ulTxNext(t, save) == UL_TX_COUNTER_MAX - 1 && !ulTxUsedUp(t));
        assert(ulTxNext(t, save) == UL_TX_COUNTER_MAX && ulTxUsedUp(t));
        for (int i = 0; i < 5; i++) assert(ulTxNext(t, save) == 0 && t.counter == UL_TX_COUNTER_MAX && !save);   // refused, nothing moves (no wrap to 0)
        // the restart jump near the limit is clamped, never wrapped
        UlTx r;
        ulTxStart(r, UL_TX_COUNTER_MAX - UL_TX_MARK_STEP);
        assert(r.counter == UL_TX_COUNTER_MAX && ulTxUsedUp(r));
        ulTxStart(r, UL_TX_COUNTER_MAX - UL_TX_MARK_STEP - 1);
        assert(r.counter == UL_TX_COUNTER_MAX - 1 && !ulTxUsedUp(r));
        ulTxStart(r, 0xFFFFFFFFu);                                                   // a stored mark beyond the limit (damaged flash)
        assert(r.counter == UL_TX_COUNTER_MAX && ulTxNext(r, save) == 0);
        // a new key: the sender counts anew, the receiver forgets the counter; the same key keeps both
        uint8_t k1[UL_KEY_LEN], k2[UL_KEY_LEN];
        memcpy(k1, KEY, sizeof k1); memcpy(k2, KEY, sizeof k2);
        k2[7] ^= 1;
        const uint32_t t1 = ulKeyTag(k1), t2 = ulKeyTag(k2);
        assert(t1 != t2 && t1 == ulKeyTag(k1));
        UlTx s;
        ulTxStartKeyed(s, 5000, t1, t1);
        assert(s.counter == 5000 + UL_TX_MARK_STEP);
        ulTxStartKeyed(s, 5000, t1, t2);
        assert(s.counter == UL_TX_MARK_STEP && s.mark == UL_TX_MARK_STEP);
        ulTxStartKeyed(s, UL_TX_COUNTER_MAX, t1, t2);                                // a used-up counter is no obstacle for a new key
        assert(!ulTxUsedUp(s));
        UlRx rcv;
        ulRxAccept(rcv, 900);
        assert(!ulRxKeyChanged(rcv, t1, t1) && rcv.haveLast && rcv.last == 900);
        assert(ulRxKeyChanged(rcv, t1, t2) && !rcv.haveLast);
        assert(ulRxAccept(rcv, 100) == UL_ACCEPT);                                   // the new sender counts from the start again
    }
    // ---- receive windows ----
    {
        UlRxLink l;
        ulRxNoteSearch(l, 1000);
        const int SF = 10;
        const uint32_t air = ulAirtimeMs(SF, ulFrameLen(40));
        // searching (nothing learned): no predicted window; the free listening of the firmware covers it
        assert(!ulRxWindowNow(l, SF, 1000).open && !ulRxWindowNow(l, SF, 1000).locked);
        uint32_t f, e;
        assert(!ulRxPredicted(l, 5000, 0, f, e));
        // packets: 300 s apart (a second packet teaches the interval)
        ulRxNotePacket(l, 100000, air, 10);
        assert(!ulRxPredicted(l, 100100, 0, f, e));          // one packet is no interval yet
        ulRxNotePacket(l, 400020, air, 11);
        assert(l.periodMs == 300020);
        assert(ulRxPredicted(l, 400100, 0, f, e));
        const uint32_t due = 400020 + 300020;
        assert(f == due - RF_SCHED_EARLY_MS && e == due + RF_SCHED_LATE_MS + air);
        // locked: closed between the windows (no search then), open around the predicted time, until the end of it
        assert(ulRxWindowNow(l, SF, 400100).locked && !ulRxWindowNow(l, SF, 400100).open);
        assert(!ulRxWindowNow(l, SF, due - RF_SCHED_EARLY_MS - 1).open);
        const UlWindow w = ulRxWindowNow(l, SF, due - 500);
        assert(w.open && w.locked && w.untilMs == e);
        assert(ulRxWindowNow(l, SF, e - 1).open && !ulRxWindowNow(l, SF, e).open);
        // the packet came late by 600 ms: the next window follows from it
        ulRxNotePacket(l, due + 600, air, 12);
        assert(l.periodMs > 300020 && l.periodMs < 300700);
        // missed packets: the window opens at the next predicted times, up to RF_SCHED_MAX_MISSED, then the search starts again
        const uint32_t last = ulRxCentreMs(l), p = l.periodMs;
        assert(ulRxPredicted(l, last + 3 * p + 10000, 0, f, e) && f == last + 4 * p - RF_SCHED_EARLY_MS);
        assert(ulRxPredicted(l, last + 3 * p + 10000, 1, f, e) && f == last + 5 * p - RF_SCHED_EARLY_MS);
        assert(ulRxWindowNow(l, SF, last + 8 * p).open);                                          // the eighth: the last predicted one
        assert(!ulRxPredicted(l, last + 8 * p + RF_SCHED_LATE_MS + air + 1, 0, f, e));            // lost
        assert(!ulRxWindowNow(l, SF, last + 8 * p + RF_SCHED_LATE_MS + air + 1).locked);          // lost: nothing predicted
        // across the millis() wrap
        UlRxLink wl;
        ulRxNotePacket(wl, 0xFFFFFF00u, air, 5);
        ulRxNotePacket(wl, 0xFFFFFF00u + 60000u, air, 6);
        assert(wl.periodMs == 60000);
        // lost packets: 3 counters in 180 s = 60 s, not 180 s (seen on the first hardware test: every third packet caught)
        UlRxLink g;
        ulRxNotePacket(g, 1000, air, 107);
        ulRxNotePacket(g, 181000, air, 110);
        assert(g.periodMs == 60000);
        // a sender restart (counter jump >= UL_TX_MARK_STEP) teaches nothing
        ulRxNotePacket(g, 241000, air, 210);
        assert(g.periodMs == 60000 && g.lastCounter == 210);
        assert(ulRxWindowNow(wl, SF, 0xFFFFFF00u + 120000u).open && ulRxWindowNow(wl, SF, 0xFFFFFF00u + 120000u).locked);
    }
    // ---- adaptive window: simulated senders (a window catches a packet that arrives while it is open) ----
    {
        const int SF = 10;
        const uint32_t air = ulAirtimeMs(SF, ulFrameLen(40));
        struct Res { uint32_t heard = 0, total = 0, widenMax = 0; UlRxLink l; };
        // arrival(n): time of packet n (counter n); lost(n); the first 2 packets seed the interval; from `from` on they count
        auto sim = [&](int n, uint32_t (*arrival)(int), bool (*lost)(int), int from) -> Res {
            Res r;
            uint32_t t = arrival(0);
            ulRxNotePacket(r.l, arrival(0), air, 100);
            ulRxNotePacket(r.l, arrival(1), air, 101);
            t = arrival(1);
            for (int i = 2; i < n; i++) {
                const uint32_t A = arrival(i);
                for (; t + 100 < A; t += 100) { ulRxTick(r.l, SF, t); if (r.l.widenMs > r.widenMax) r.widenMax = r.l.widenMs; }
                ulRxTick(r.l, SF, A);
                if (lost && lost(i)) continue;
                const bool open = ulRxWindowNow(r.l, SF, A).open;
                if (i >= from) { r.total++; if (open) r.heard++; }
                if (open) ulRxNotePacket(r.l, A, air, 100 + i);   // only a heard packet is noted
                t = A;
            }
            return r;
        };
        // every packet 2 s late (from the third on): the window centre follows
        {
            Res r = sim(60, [](int n) { return (uint32_t)(1000000 + n * 30000 + (n >= 2 ? 2000 : 0)); }, nullptr, 12);
            assert(r.heard * 100 >= r.total * 95);
            assert(r.l.periodMs > 29500 && r.l.periodMs < 30500);
        }
        // every third packet 4 s late: the window widens, the interval stays
        {
            Res r = sim(90, [](int n) { return (uint32_t)(1000000 + n * 30000 + (n % 3 == 0 && n >= 2 ? 4000 : 0)); }, nullptr, 30);
            assert(r.heard * 100 >= r.total * 90);
            assert(r.l.periodMs > 29000 && r.l.periodMs < 31000);
            assert(r.widenMax <= 5000 - RF_SCHED_EARLY_MS);                                 // the cap: max(5 s, 15 %) of 30 s
        }
        // the interval changes 60 -> 30 s after 10 packets: the window follows
        {
            Res r = sim(60, [](int n) { return (uint32_t)(1000000 + (n <= 10 ? n * 60000 : 600000 + (n - 10) * 30000)); }, nullptr, 20);
            assert(r.heard * 100 >= r.total * 90);
            assert(r.l.periodMs > 29000 && r.l.periodMs < 31000);
        }
        // 30 % of the packets lost (every packet, whatever): the rest is heard, the interval is right
        {
            Res r = sim(200, [](int n) { return (uint32_t)(1000000 + n * 30000); },
                        [](int n) { return (uint32_t)((uint32_t)n * 2654435761u >> 16) % 10 < 3; }, 10);
            assert(r.heard * 100 >= r.total * 95);
            assert(r.l.periodMs > 29500 && r.l.periodMs < 30500);
        }
        // widening: a miss widens one step, up to the cap (15 % of 120 s = 18 s), and on-time packets shrink it again
        {
            UlRxLink l;
            ulRxNotePacket(l, 100000, air, 1);
            ulRxNotePacket(l, 220000, air, 2);
            assert(l.periodMs == 120000 && l.widenMs == 0);
            uint32_t cen = ulRxCentreMs(l);
            ulRxTick(l, SF, cen + 120000 + 20000);                              // the first predicted window passed without a packet
            assert(l.widenMs == UL_MISS_WIDEN_MS);
            ulRxTick(l, SF, cen + 120000 + 20005);
            assert(l.widenMs == UL_MISS_WIDEN_MS);                              // the same miss is counted once
            for (uint32_t j = 2; j <= 7; j++) {
                ulRxTick(l, SF, cen + j * 120000 + 20000);
                const uint32_t want = j * UL_MISS_WIDEN_MS < 18000 - RF_SCHED_EARLY_MS ? j * UL_MISS_WIDEN_MS : 18000 - RF_SCHED_EARLY_MS;
                assert(l.widenMs == want);
            }
            assert(l.widenMs == 7 * UL_MISS_WIDEN_MS);
            ulRxTick(l, SF, cen + 7 * 120000 + 20000);
            assert(l.widenMs <= 18000 - RF_SCHED_EARLY_MS);                     // never beyond 15 % of 120 s
            uint32_t tt = cen + 8 * 120000;
            for (int i = 0; i < 200; i++) { tt += 120000; ulRxNotePacket(l, tt, air, 10 + (uint32_t)i); }   // on time (a long loss re-centres first)
            assert(l.widenMs == 0);
        }
        // one delayed packet is no new interval: 30 s, then 40 s, then 20 s (the sender's LoRaWAN uplink delayed one packet)
        {
            UlRxLink l;
            ulRxNotePacket(l, 100000, air, 1);
            ulRxNotePacket(l, 130000, air, 2);
            ulRxNotePacket(l, 170000, air, 3);
            ulRxNotePacket(l, 190000, air, 4);
            ulRxNotePacket(l, 220000, air, 5);
            assert(l.periodMs > 29000 && l.periodMs < 31000);
            ulRxNotePacket(l, 250000, air, 6);
            ulRxNotePacket(l, 310000, air, 8);                                   // a lost one in between: 30 s again
            assert(l.periodMs > 29000 && l.periodMs < 31000);
        }
    }
    // ---- window width: jitter is absorbed by the centre and a quiet width, not by a growing window ----
    {
        const int SF = 10;
        const uint32_t air = ulAirtimeMs(SF, ulFrameLen(40));
        // sender jitter +/-1 s uniform for 200 packets (30 s interval), several seeds: after the first 40 packets (learning) the window stays within +/-2 s
        for (uint32_t seed = 1; seed <= 8; seed++) {
            UlRxLink l;
            uint32_t rnd = seed * 7919u, maxHalf = 0;
            for (uint32_t n = 0; n < 200; n++) {
                rnd = rnd * 1664525u + 1013904223u;
                const int32_t j = (int32_t)((rnd >> 8) % 2001) - 1000;
                ulRxNotePacket(l, (uint32_t)(1000000 + (int32_t)(n * 30000) + j), air, 100 + n);
                const uint32_t half = RF_SCHED_EARLY_MS + l.widenMs;
                if (n >= 40 && half > maxHalf) maxHalf = half;
            }
            assert(maxHalf <= 2000);
        }
        // a constant lateness of 2.5 s (from the third packet on): the centre absorbs it, the width goes back to the base
        {
            UlRxLink l;
            for (uint32_t n = 0; n < 20; n++) ulRxNotePacket(l, 1000000 + n * 30000, air, 100 + n);   // settled
            int32_t dev = 0;
            for (uint32_t n = 20; n < 100; n++) ulRxNotePacket(l, 1000000 + n * 30000 + 2500, air, 100 + n, &dev);   // the sender is 2.5 s late from now on
            assert(l.widenMs == 0);                                      // the centre / the interval took the delay, not the width
            assert(dev > -500 && dev < 500);
        }
        // one packet 4 s late: one widening (by what is needed), then it shrinks back
        {
            UlRxLink l;
            for (uint32_t n = 0; n < 10; n++) ulRxNotePacket(l, 1000000 + n * 30000, air, 100 + n);
            assert(l.widenMs == 0);
            const char* why = "";
            int32_t dev = 0;
            ulRxNotePacket(l, 1000000 + 10 * 30000 + 4000, air, 110, &dev, &why);
            assert(dev == 4000 && l.widenMs > 0 && l.widenMs <= 3500 && !strcmp(why, "widen"));
            const uint32_t after = l.widenMs;
            for (uint32_t n = 11; n < 90; n++) ulRxNotePacket(l, 1000000 + n * 30000, air, 100 + n);   // on time again
            assert(l.widenMs < after);
            assert(l.widenMs == 0);
        }
        // a packet in the window's middle part widens nothing
        {
            UlRxLink l;
            for (uint32_t n = 0; n < 10; n++) ulRxNotePacket(l, 1000000 + n * 30000, air, 100 + n);
            ulRxNotePacket(l, 1000000 + 10 * 30000 + 900, air, 110);   // 0.75 of the 1.2 s half width
            assert(l.widenMs == 0);
        }
        // a packet processed just after its window's end is no miss (and is accepted): the tick has a grace
        {
            UlRxLink l;
            ulRxNotePacket(l, 1000000, air, 100);
            ulRxNotePacket(l, 1030000, air, 101);
            const uint32_t end = 1060000 + RF_SCHED_LATE_MS + air;     // the window of packet 102 ends here
            ulRxTick(l, SF, end + 300);
            assert(l.widenMs == 0);
            ulRxNotePacket(l, end + 300, air, 102);
            assert(l.missNoted == 0);
        }
    }
    // ---- sharing the radio with the FSK search ----
    {
        // normal: 10 %; the slot comes at the start of every cycle (share 30 %: every 33.3 slot lengths)
        assert(ulFreeListenMs(0, 10000, 30) == 0 && ulFreeListenMs(9999, 10000, 30) == 0 && ulFreeListenMs(10000, 10000, 30) == UL_FREE_CHUNK_MS);
        assert(ulFreeListenMs(333330, 10000, 30) == 0 && ulFreeListenMs(0, 10000, 100) == 0 && ulFreeListenMs(123456, 10000, 100) == 0);
        assert(ulFreeListenMs(5, 0, 100) == UL_FREE_CHUNK_MS);                       // no FSK: the link has it all
        // the plan: start priority until everything expected is locked again, at most 5 min
        UlFskPlan p = ulFskPlan({ 10000, 3, 1, 0, true });
        assert(p.mode == UL_FSK_START && p.sharePercent == 100);                      // the link only has its predicted windows
        p = ulFskPlan({ 10000, 3, 1, 0, false });
        assert(p.mode == UL_FSK_START && p.sharePercent == 50);                       // never locked: it still searches
        p = ulFskPlan({ 10000, 3, 3, 0, true });
        assert(p.mode == UL_FSK_NORMAL && p.sharePercent == 10);                      // all locked: back to normal
        p = ulFskPlan({ UL_FSK_START_MS, 3, 1, 1, true });
        assert(p.mode == UL_FSK_RECOVER && p.sharePercent == 30);                     // 5 min over: a recent sensor without interval -> 30 %
        p = ulFskPlan({ UL_FSK_START_MS + 1, 3, 2, 0, true });
        assert(p.mode == UL_FSK_NORMAL && p.sharePercent == 10);                      // nothing recently seen is unlocked
        p = ulFskPlan({ 5000, 0, 0, 0, true });
        assert(p.mode == UL_FSK_NORMAL);                                              // no sensor expected: no priority
        p = ulFskPlan({ 400000, 2, 0, 2, false });
        assert(p.mode == UL_FSK_RECOVER);
    }
    // ---- several far nodes: dispatch by link ID, restarts, send offsets ----
    {
        UlDispatchSlot s[4] = { { true, true, true, 0xAAAA0001u }, { true, true, true, 0xBBBB0002u }, { false, false, false, 0 }, { true, true, false, 0 } };
        bool learn = true;
        assert(ulRxPick(s, 4, 0xBBBB0002u, learn) == 1 && !learn);               // the ID selects the slot
        assert(ulRxPick(s, 4, 0xAAAA0001u, learn) == 0 && !learn);
        assert(ulRxPick(s, 4, 0x12345678u, learn) == 3 && learn);                // unknown: the one learning slot
        s[2] = { true, true, false, 0 };                                         // two learning slots: nobody takes an unknown one
        assert(ulRxPick(s, 4, 0x12345678u, learn) == -1 && !learn);
        assert(ulRxPick(s, 4, 0xAAAA0001u, learn) == 0);                         // known ones still go to their slot
        s[2] = { true, false, false, 0 };                                        // a learning slot without a valid key does not count
        assert(ulRxPick(s, 4, 0x12345678u, learn) == 3 && learn);
        s[3].paired = true; s[3].linkId = 0xCCCC0003u;
        assert(ulRxPick(s, 4, 0x12345678u, learn) == -1);                        // none learning: counted as another link ID
        uint8_t frame[32] = { 'U', 'L', UL_VERSION, 0x78, 0x56, 0x34, 0x12, 1, 0, 0, 0 };
        uint32_t id = 0;
        assert(ulPeekLinkId(frame, sizeof frame, id) && id == 0x12345678u);
        assert(!ulPeekLinkId(frame, 10, id));
        frame[1] = 'X';
        assert(!ulPeekLinkId(frame, sizeof frame, id));
        const uint32_t ids[3] = { 0x11, 0x22, 0x11 };
        const bool set[3] = { true, true, false };
        assert(ulIdTaken(ids, set, 3, 0x22, 0) && !ulIdTaken(ids, set, 3, 0x22, 1));   // (a slot is not its own duplicate)
        assert(ulIdTaken(ids, set, 3, 0x11, 1) && !ulIdTaken(ids, set, 3, 0x11, 0));
        // a sender restart jump is counted apart, not as lost packets
        UlRx r;
        ulRxAccept(r, 10);
        ulRxAccept(r, 13);
        assert(r.lost == 2 && r.restarts == 0);
        ulRxAccept(r, 13 + UL_TX_MARK_STEP + 5);
        assert(r.lost == 2 && r.restarts == 1);
        ulRxAccept(r, 13 + UL_TX_MARK_STEP + 6);
        assert(r.lost == 2 && r.restarts == 1);
        ulRxRepair(r);
        assert(r.restarts == 0);
        // the offset of a sender: fixed by its link ID, spread over the interval
        assert(ulTxOffsetMs(0x10, 300000) == 0 && ulTxOffsetMs(0x11, 320000) == 20000 && ulTxOffsetMs(0x1F, 320000) == 300000);
        for (uint32_t i = 0; i < 64; i++) assert(ulTxOffsetMs(0xA5A50000u + i, 60000) < 60000);
        UlTxRaster tr;
        uint32_t sk = 0;
        assert(ulTxSlot(tr, 1000, 60000, 500, sk, 15000) == UL_SLOT_WAIT && tr.nextMs == 16000);   // the raster starts later by the offset
        assert(ulTxSlot(tr, 16000, 60000, 500, sk, 15000) == UL_SLOT_SEND);
        ulTxSlotSent(tr, 16000, 500);
        assert(tr.nextMs == 76000);
    }
    // ---- the counter is the slot index: exact gaps, exact lateness ----
    {
        const int SF = 10;
        const uint32_t air = ulAirtimeMs(SF, ulFrameLen(40));
        UlRxLink l;
        ulRxNotePacket(l, 100000, air, 10);
        ulRxNotePacket(l, 130000, air, 11);
        assert(l.periodMs == 30000 && l.anchorCounter == 10 && l.anchorMs == 100000);
        // packets 12..14 missed (or skipped slots of the sender): 15 comes on time - the interval is exact, nothing is widened
        ulRxNotePacket(l, 250000, air, 15);
        assert(l.periodMs == 30000 && l.widenMs == 0 && l.offsetMs == 0);
        assert(ulRxCentreMs(l) == 250000);
        // a packet 3 s late after another gap (counter 20 is due at 400000): the lateness is measured against the counter, not the last packet
        ulRxNotePacket(l, 403000, air, 20);
        assert(l.offsetMs == 600 && l.periodMs == 30000 && l.periodMs > 29900 && l.periodMs < 30700);
        assert(l.widenMs >= UL_WIDEN_STEP_MS);                                    // 3 s is outside +/-1.2 s: widened
        uint32_t f, e;
        assert(ulRxPredicted(l, 404000, 0, f, e) && f + RF_SCHED_EARLY_MS + l.widenMs > 430000 + 700 - 2000);
        // the interval over the anchor is precise: 100 packets of exactly 30.002 s, a packet 1 s late now and then
        UlRxLink p;
        uint32_t t = 1000000;
        for (uint32_t c = 0; c < 100; c++) { ulRxNotePacket(p, t + (c % 7 == 3 ? 1000 : 0), air, c); t += 30002; }
        assert(p.periodMs >= 30000 && p.periodMs <= 30004);
        // a changed interval (30 -> 60 s) is taken when the next packet agrees, and re-anchors
        ulRxNotePacket(p, t + 60000 - 30002, air, 100);
        const uint32_t before = p.periodMs;
        assert(before >= 30000 && before <= 30004);                              // one deviating interval: not yet
        ulRxNotePacket(p, t + 120000 - 30002, air, 101);
        assert(p.periodMs == 60000 && p.anchorCounter == 101 && p.offsetMs == 0 && p.widenMs == 0);
        // a sender restart (counter jump of 100 or more) re-anchors and keeps the interval
        ulRxNotePacket(p, t + 190000, air, 201);
        assert(p.periodMs == 60000 && p.anchorCounter == 201 && ulRxCentreMs(p) == t + 190000);
        // a counter that went back (re-paired sender): re-anchored too
        ulRxNotePacket(p, t + 250000, air, 5);
        assert(p.anchorCounter == 5 && p.periodMs == 60000);
        // the sender's counter: skipped slots advance it
        UlTx tx;
        ulTxStart(tx, 0);                                                         // counter 100, mark 100
        bool save = false;
        assert(ulTxNext(tx, save, 0) == 101 && !save);
        assert(ulTxNext(tx, save, 3) == 105 && !save);                            // 3 slots given up: 102..104
        assert(ulTxNext(tx, save, 200) == 306 && save && tx.mark == 306);         // the mark follows the jump
        tx.counter = UL_TX_COUNTER_MAX - 3;
        assert(ulTxNext(tx, save, 5) == 0);                                       // would pass the end: nothing is sent
    }
    // ---- sender raster ----
    {
        UlTxRaster r;
        uint32_t sk;
        const uint32_t I = 30000, tol = 2000;
        assert(ulTxSlot(r, 1000, I, tol, sk) == UL_SLOT_SEND && sk == 0);        // the first one at once
        ulTxSlotSent(r, 1000, tol);
        assert(r.nextMs == 31000);
        assert(ulTxSlot(r, 20000, I, tol, sk) == UL_SLOT_WAIT);
        assert(ulTxSlot(r, 29500, I, tol, sk) == UL_SLOT_SEND);                  // within the cycle jitter
        ulTxSlotSent(r, 29500, tol);
        assert(r.nextMs == 29500 + I);                                           // normal jitter re-anchors (no drift of the cycle clock against the raster)
        // deferred by 10 s (LoRaWAN): sent, but the next slot stays on the raster
        r = UlTxRaster();
        ulTxSlot(r, 0, I, tol, sk);
        ulTxSlotSent(r, 0, tol);
        assert(ulTxSlot(r, 30000, I, tol, sk) == UL_SLOT_SEND);
        assert(ulTxSlot(r, 40000, I, tol, sk) == UL_SLOT_SEND && sk == 0);       // 10 s late: less than half an interval
        ulTxSlotSent(r, 40000, tol);
        assert(r.nextMs == 60000);
        assert(ulTxSlot(r, 50000, I, tol, sk) == UL_SLOT_WAIT);
        // deferred by 20 s (more than half an interval): skipped and counted, the next slot is the following one
        assert(ulTxSlot(r, 80000, I, tol, sk) == UL_SLOT_WAIT && sk == 1 && r.nextMs == 90000);
        assert(ulTxSlot(r, 89000, I, tol, sk) == UL_SLOT_SEND && sk == 0);
        // a long stop: whole slots are given up, the packet goes out at the first slot that is not too late
        r = UlTxRaster();
        ulTxSlot(r, 0, I, tol, sk);
        ulTxSlotSent(r, 0, tol);                                                  // next 30000
        assert(ulTxSlot(r, 130000, I, tol, sk) == UL_SLOT_SEND && sk == 3 && r.nextMs == 120000);
        // another interval starts a new raster
        assert(ulTxSlot(r, 131000, 60000, tol, sk) == UL_SLOT_SEND && r.nextMs == 131000);
        // across the millis() wrap
        r = UlTxRaster();
        ulTxSlot(r, 0xFFFFFF00u, I, tol, sk);
        ulTxSlotSent(r, 0xFFFFFF00u, tol);
        assert(ulTxSlot(r, 0xFFFFFF00u + I - 100, I, tol, sk) == UL_SLOT_SEND);
        assert(ulTxSlot(r, 0xFFFFFF00u + 1000, I, tol, sk) == UL_SLOT_WAIT);
    }
    // ---- free listening and the radio share ----
    {
        assert(ulFreeListenMs(12345, 0) == UL_FREE_CHUNK_MS);                      // no FSK phases: the link listens
        const uint32_t slot = 10000, cycle = slot * 100 / UL_FSK_SHARE;
        assert(ulFreeListenMs(5 * cycle, slot) == 0 && ulFreeListenMs(5 * cycle + slot - 1, slot) == 0);   // the FSK slot
        assert(ulFreeListenMs(5 * cycle + slot, slot) == UL_FREE_CHUNK_MS);
        assert(ulFreeListenMs(6 * cycle - 700, slot) == 700);                      // ends where the next slot starts
        uint32_t fsk = 0;
        for (uint32_t t = 0; t < cycle * 3; t += 50) if (!ulFreeListenMs(t, slot)) fsk += 50;
        assert(fsk == slot * 3);                                                   // one tenth
        UlShare sh;
        assert(ulShareLinkPercent(sh) == -1);
        uint32_t t = 1000;
        ulShareAdd(sh, t, false);
        for (int i = 0; i < 4000; i++) { t += 100; ulShareAdd(sh, t, (i % 10) < 6); }   // 60 % link, over 400 s
        assert(ulShareLinkPercent(sh) >= 59 && ulShareLinkPercent(sh) <= 61);
        for (int i = 0; i < 7000; i++) { t += 100; ulShareAdd(sh, t, false); }          // 700 s of the rest: the link's share is out of the 10 min
        assert(ulShareLinkPercent(sh) <= 1);
        t += 4000000; ulShareAdd(sh, t, true);                                          // a long pause: nothing is counted for it
        assert(ulShareLinkPercent(sh) <= 1);
    }
    // ---- the ledger of the 869.4-869.65 MHz band: 360 s an hour, apart from the 868 band's ----
    {
        VsBandLedger l;
        uint64_t now = 3600000ULL;
        assert(ulBudgetAllows(l, now, 360000));
        for (int m = 0; m < 6; m++) l.add(now + (uint64_t)m * 60000, 59000);   // 354 s in six minutes
        now += 5 * 60000;
        assert(ulBudgetAllows(l, now, 6000) && !ulBudgetAllows(l, now, 6001));
        assert(!vsBudgetAllows(l, now, 6000));                       // (the firmware keeps a ledger of its own for it: gUlBand)
        assert(ulBudgetAllows(l, now + 3600000ULL, 360000));         // an hour later
    }
    std::printf("uwnlink ok\n");
    return 0;
}
