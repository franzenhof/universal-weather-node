// Davis ISS decoder and hop tracker (lib/DavisSensorReceiver), host tests.
// Sample packets: published captures (kobuki/VPTools docs/packet-samples,
// weewx-meteostick comments, DavisRFM69 wiki "Message Protocol"), all in
// firmware byte order; their CRCs were checked independently.
#include <algorithm>
#include <vector>
#include "DavisDecoder.h"
#include "DavisHopper.h"
#include "DavisMulti.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

namespace {

bool near(float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; }

void hex(const char* s, uint8_t* out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)strtoul(s, nullptr, 16);
        s += 3;
    }
}

// Decodes a firmware-order sample given as hex (8 bytes = FF FF appended).
DavisPacket sample(const char* s, DavisModel m = DAVIS_VP2)
{
    uint8_t b[DAVIS_PACKET_LEN] = { 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    size_t n = (strlen(s) + 1) / 3;
    hex(s, b, n);
    DavisPacket p;
    bool ok = davisDecodeOrdered(b, p, m);
    if (!ok) { fprintf(stderr, "sample %s: CRC failed\n", s); assert(false); }
    assert(p.crc == DAVIS_CRC_OK);
    return p;
}

void toAir(const uint8_t* fw, uint8_t* air)
{
    for (size_t i = 0; i < DAVIS_PACKET_LEN; i++) air[i] = davisReverseBits(fw[i]);
}

void testBasics()
{
    assert(davisReverseBits(0x01) == 0x80 && davisReverseBits(0xCB) == 0xD3 && davisReverseBits(0xFF) == 0xFF);
    for (int i = 0; i < 256; i++) assert(davisReverseBits(davisReverseBits((uint8_t)i)) == i);
    const uint8_t check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    assert(davisCrc16(check, 9) == 0x31C3);   // CRC-16/XMODEM check value
    assert(davisIntervalUs(1) == 2562500 && davisIntervalUs(8) == 3000000 && davisIntervalUs(0) == 0 && davisIntervalUs(9) == 0);
    assert(near(davisRainRateMmH(18.0f, 0.2f), 40.0f) && davisRainRateMmH(0.0f, 0.2f) == 0.0f);
    assert(!strcmp(davisTypeName(DAVIS_MSG_TEMP), "temp") && !strcmp(davisTypeName(0xE), "rain"));
}

void testSamples()
{
    // EU captures (868.42 / 868.30 MHz, station 2): rain counter 0, no sensor
    DavisPacket p = sample("E1 00 72 80 03 00 0F 8C FF FF");
    assert(p.type == DAVIS_MSG_RAIN && p.txId == 2 && !p.batteryLow && !p.hasRainCount);
    assert(p.windMph == 0 && p.windDirRaw == 0x72 && p.hasWindDir && near(p.windDirDeg, 9.0f + 113 * 342.0f / 253.0f));
    p = sample("C1 01 72 00 03 00 AB 8F FF FF");
    assert(p.type == DAVIS_MSG_UNKNOWNC && p.windMph == 1);
    p = sample("E0 00 00 80 05 00 4F 97 FF FF");           // US, station 1, no wind data
    assert(p.txId == 1 && !p.hasWindDir);
    // supercap (Vue)
    p = sample("20 04 C3 D4 C1 81 89 EE", DAVIS_VUE);
    assert(p.type == DAVIS_MSG_SUPERCAP && p.hasSupercap && p.raw10 == 851 && near(p.supercapV, 851 / 300.0f));
    assert(near(p.windDirDeg, 0xC3 * 1.40625f + 0.3f) && p.windMph == 4);
    // UV
    p = sample("40 00 00 12 45 00 B5 2A");
    assert(p.hasUv && p.raw10 == 73 && near(p.uvIndex, 1.46f));
    assert(!sample("41 00 DE FF C3 00 A9 8D").hasUv);
    // rain rate: no rain, light (seconds), heavy (1/16 s)
    p = sample("50 00 00 FF 75 00 48 5B");
    assert(p.hasRainRate && p.rainTipSec == 0.0f);
    p = sample("50 00 00 FE 75 00 7F 6B");
    assert(p.hasRainRate && near(p.rainTipSec, 1022.0f));
    p = sample("50 00 00 1B 15 00 3F 80");
    assert(p.hasRainRate && near(p.rainTipSec, 283 / 16.0f) && near(davisRainRateMmH(p.rainTipSec, 0.2f), 40.7f, 0.1f));
    // solar radiation
    p = sample("61 00 DB 00 43 00 F4 3B");
    assert(p.hasSolar && p.raw10 == 1 && near(p.solarWm2, 1.757936f));
    assert(!sample("60 00 00 FF C5 00 79 DA").hasSolar);
    // solar cell (Vue)
    p = sample("70 01 F5 CE 43 86 58 E2", DAVIS_VUE);
    assert(p.hasSolarCell && p.raw10 == (0xCE << 2 | 1) && near(p.solarCellV, (0xCE << 2 | 1) / 300.0f));
    // temperature: digital
    p = sample("80 00 00 33 8D 00 25 11");
    assert(p.hasTemp && near(p.tempF, 82.4f) && near(p.tempC, 28.0f, 0.02f));
    p = sample("80 04 70 0F 99 00 91 11");
    assert(p.hasTemp && near(p.tempF, 24.9f) && near(p.tempC, -3.94f, 0.01f));
    // analog thermistor: not decoded; no sensor
    p = sample("81 00 00 59 45 00 A3 E6");
    assert(!p.hasTemp && p.tempAnalog);
    p = sample("81 00 DB FF C3 00 AB F8");
    assert(!p.hasTemp && !p.tempAnalog);
    // gust (10-min high) with index
    p = sample("91 00 DB 00 03 0E 89 85");
    assert(p.hasGust && p.gustMph == 0 && p.gustIndex == 0);
    // humidity: digital variants, analog, no sensor
    p = sample("A0 00 00 C9 3D 00 2A 87");
    assert(p.hasHumidity && near(p.humidity, 96.9f));
    p = sample("A0 06 52 83 38 00 5A C8");
    assert(p.hasHumidity && near(p.humidity, 89.9f) && p.windMph == 6);
    p = sample("A0 01 3A 80 3B 00 ED 0E");
    assert(p.hasHumidity && near(p.humidity, 89.6f));
    p = sample("A0 00 00 22 85 00 ED E3");
    assert(p.hasHumidity && near(p.humidity, 2082 * -0.301f + 710.23f, 0.05f));
    assert(!sample("A1 00 DB 00 03 00 47 C7").hasHumidity);
    // rain counter
    p = sample("E0 00 00 05 05 00 9F 3D");
    assert(p.hasRainCount && p.rainCount == 5);
    p = sample("E0 00 00 4E 05 00 72 61");
    assert(p.rainCount == 0x4E);
    assert(!sample("E1 00 DB 80 03 00 16 8D").hasRainCount);
    // solar "FF" = no sensor (wiki example), battery bit
    p = sample("60 06 D3 FF C0 00 78 75");
    assert(!p.hasSolar && p.txId == 1);
}

void testErrorsAndAir()
{
    uint8_t fw[DAVIS_PACKET_LEN], air[DAVIS_PACKET_LEN];
    hex("80 04 70 0F 99 00 91 11 FF FF", fw, 10);
    toAir(fw, air);
    DavisPacket p;
    assert(davisDecode(air, p) && p.crc == DAVIS_CRC_OK && p.hasTemp && p.bytes[0] == 0x80);
    // one flipped bit -> CRC fail, fields not decoded
    air[3] ^= 0x10;
    assert(!davisDecode(air, p) && p.crc == DAVIS_CRC_FAIL && !p.hasTemp && p.bytes[0] == 0x80);
    // all zero passes the CRC arithmetically, but is rejected
    uint8_t zero[DAVIS_PACKET_LEN] = {};
    assert(!davisDecodeOrdered(zero, p) && p.crc == DAVIS_CRC_FAIL);
    // repeater: CRC over bytes 0-5 + 8-9
    hex("A0 06 52 83 38 00 00 00 12 34", fw, 10);
    uint16_t c = davisCrc16(fw, 6);
    c = davisCrc16(fw + 8, 2, c);
    fw[6] = (uint8_t)(c >> 8); fw[7] = (uint8_t)c;
    assert(davisDecodeOrdered(fw, p) && p.crc == DAVIS_CRC_REPEATER && p.hasHumidity);
    assert(davisTrailerZeroBits(fw) > 2);
    // battery low flag, ID 8
    hex("8F 00 00 00 08 00 00 00 FF FF", fw, 10);
    c = davisCrc16(fw, 6); fw[6] = (uint8_t)(c >> 8); fw[7] = (uint8_t)c;
    assert(davisDecodeOrdered(fw, p) && p.batteryLow && p.txId == 8 && p.hasTemp && p.tempF == 0.0f);
    // negative temperature: -12.3 F = 0xF85 (12 bit), digital flag
    hex("80 00 00 F8 58 00 00 00 FF FF", fw, 10);
    c = davisCrc16(fw, 6); fw[6] = (uint8_t)(c >> 8); fw[7] = (uint8_t)c;
    assert(davisDecodeOrdered(fw, p) && near(p.tempF, -12.3f));
    // wind direction formulas
    assert(davisWindDirDeg(0, DAVIS_VP2) == 0.0f && davisWindDirDeg(1, DAVIS_VP2) == 9.0f &&
           near(davisWindDirDeg(254, DAVIS_VP2), 351.0f) && davisWindDirDeg(255, DAVIS_VP2) == 355.0f);
    assert(near(davisWindDirDeg(128, DAVIS_VUE), 180.3f) && davisWindDirDeg(255, DAVIS_VUE) < 360.0f);
    {   // a packet without a direction keeps the last raw one, per transmitter (never the corrected stored value)
        DavisWindDirHold h;
        assert(h.hold(1, false, 0.0f) == 0.0f);          // nothing heard yet
        assert(h.hold(1, true, 90.0f) == 90.0f);
        assert(h.hold(1, false, 0.0f) == 90.0f);
        assert(h.hold(1, false, 0.0f) == 90.0f);         // repeated: unchanged, nothing adds up
        assert(h.hold(2, false, 0.0f) == 0.0f);          // another transmitter: its own
        assert(h.hold(8, true, 270.0f) == 270.0f && h.hold(1, false, 0.0f) == 90.0f);
        assert(h.hold(9, true, 45.0f) == 45.0f && h.hold(0, false, 0.0f) == 45.0f);   // invalid IDs share slot 0
    }
    {   // wind counts only once a non-zero speed or direction was seen from that ID
        DavisWindSeen w;
        DavisPacket q;
        uint8_t fw[DAVIS_PACKET_LEN];
        auto pkt = [&](uint8_t id, uint8_t speed, uint8_t dir) {   // a temperature packet of transmitter id
            hex("80 00 00 02 58 00 00 00 FF FF", fw, 10);
            fw[0] = (uint8_t)(0x80 | (id - 1)); fw[1] = speed; fw[2] = dir;
            uint16_t c = davisCrc16(fw, 6); fw[6] = (uint8_t)(c >> 8); fw[7] = (uint8_t)c;
            assert(davisDecodeOrdered(fw, q));
            return w.note(q.txId, q.hasWindDir);
        };
        for (int i = 0; i < 20; i++) assert(!pkt(1, 0, 0));   // an ISS without anemometer: never wind
        assert(pkt(2, 0, 64));                                // a real one in calm: the direction shows at once
        assert(pkt(2, 0, 0));                                 // ... and stays valid (north dead band / calm)
        assert(!pkt(1, 0, 0) && !pkt(3, 0, 0));               // mixed: the others are unaffected
        assert(pkt(3, 5, 0));                                 // speed alone is enough
        assert(!pkt(4, 0, 0));
        assert(!w.note(0, false) && !w.note(9, false) && w.note(9, true) && w.note(0, false));   // invalid IDs share slot 0
        DavisWindSeen fresh;                                  // a restart forgets
        assert(!fresh.note(2, false));
    }
    assert(!davisStale(1000, 1000 + 600000, 600000) && davisStale(1000, 1000 + 600001, 600000));
    assert(!davisStale(0xFFFFFF00u, 100, 600000));           // millis() wrap
}

void testRainCounter()
{
    DavisRainCounter rc;
    assert(rc.update(120) == 0 && rc.valid());          // first count: reference only
    assert(rc.update(120) == 0);
    assert(rc.update(125) == 5);
    assert(rc.update(2) == 5);                          // 125 -> 127 -> 0 -> 2: wrap
    assert(rc.update(0x80 | 3) == 1);                   // high bit ignored
    assert(rc.totalTips() == 11);
    assert(rc.update(100) == 0);                        // jump of 97: counter reset, no rain
    assert(rc.update(101) == 1 && rc.totalTips() == 12);
    rc.reset();
    assert(!rc.valid() && rc.update(7) == 0);
}

// Phantom-rain filter: synthetic counter sequences, one counter packet every 10 s
void testRainFilter()
{
    uint32_t t = 0;
    auto feed = [&t](DavisRainFilter& f, uint8_t c) { t += 10000; return f.update(c, t); };
    DavisRainFilter f;   // defaults: 8 tips per packet, 50 per minute
    // normal rain incl. the 7-bit wrap 127 -> 0
    assert(feed(f, 120).event == DRE_FIRST);
    assert(feed(f, 121).tips == 1 && feed(f, 124).tips == 3 && feed(f, 127).tips == 3);
    DavisRainStep s = feed(f, 2);
    assert(s.event == DRE_OK && s.tips == 3);              // 127 -> 0 -> 2
    assert(f.totalTips() == 10);
    // single corrupted packet (CRC ok, wrong counter): held, then dropped
    s = feed(f, 90);
    assert(s.event == DRE_HELD && s.tips == 0 && s.jump == 88);
    s = feed(f, 3);
    assert(s.event == DRE_DROPPED && s.tips == 1 && s.jump == 88 && f.totalTips() == 11);
    // a decrement that is not a wrap (3 -> 1): held, the next packet goes on from 3
    assert(feed(f, 1).event == DRE_HELD);
    s = feed(f, 3);
    assert(s.event == DRE_DROPPED && s.tips == 0 && f.totalTips() == 11);
    // heavy rain bursts are NOT filtered: 8 tips per packet directly, a 15-tip burst after confirmation
    for (int i = 1; i <= 6; i++) assert(feed(f, (uint8_t)(3 + 8 * i)).tips == 8);   // 48 tips in one minute (~576 mm/h)
    assert(f.totalTips() == 59);
    s = feed(f, 66);                                       // 51 -> 66: 15 tips in one packet
    assert(s.event == DRE_HELD);
    s = feed(f, 70);                                       // continues: 19 tips in 20 s, within 50 per minute
    assert(s.event == DRE_CONFIRMED && s.tips == 19 && f.totalTips() == 78);
    // counter reset (ISS power cycle): jump confirmed by the next packet but impossible as rain: re-based
    s = feed(f, 5);                                        // 70 -> 5 = +63
    assert(s.event == DRE_HELD);
    s = feed(f, 6);
    assert(s.event == DRE_REBASED && s.tips == 1 && s.jump == 63 && f.totalTips() == 79);
    assert(feed(f, 7).tips == 1);
    // two different corrupt values in a row: the second is held instead
    assert(feed(f, 60).event == DRE_HELD && feed(f, 100).event == DRE_HELD);
    assert(feed(f, 8).event == DRE_DROPPED && f.totalTips() == 81);
    // long reception gap during rain: a big step is confirmed and counted (minutes since the last count)
    t += 5 * 60000;
    assert(feed(f, 80).event == DRE_HELD);                 // 72 tips after > 5 min
    s = feed(f, 81);
    assert(s.event == DRE_CONFIRMED && s.tips == 73);
    // disabled: the old behaviour (steps > 64 = reset, no confirmation)
    DavisRainFilter o;
    o.configure(false, 8, 50);
    feed(o, 10);
    assert(feed(o, 40).tips == 30);                        // 30 tips at once, unfiltered
    assert(feed(o, 0).event == DRE_REBASED && feed(o, 1).tips == 1);
    f.reset();
    assert(!f.valid() && feed(f, 5).event == DRE_FIRST);
}

// ---- hop tracker against a simulated transmitter ----

struct Tx {
    uint8_t id = 1;
    int64_t t0 = 1000000;        // first packet (RX done)
    double  periodUs = 2562500;
    uint8_t startCh = 2;
    uint8_t channels = 5;        // EU 5, US 51
    int32_t offsetHz = 0;        // transmitter's frequency error
    int     n = 0;               // next slot
    int64_t at(int k) const { return t0 + (int64_t)llround(k * periodUs); }
    uint8_t ch(int k) const { return (uint8_t)((startCh + k) % channels); }
    void packet(int k, uint8_t* air, uint8_t idOverride = 0) const
    {
        static const uint8_t types[] = { 0x8, 0xE, 0x5, 0x4, 0x8, 0xE, 0x5, 0x9, 0x8, 0xE, 0x5, 0xA };
        uint8_t id2 = idOverride ? idOverride : id;
        uint8_t fw[DAVIS_PACKET_LEN] = { (uint8_t)(types[k % 12] << 4 | (id2 - 1)), 3, 100, 0x02, 0x58, 0, 0, 0, 0xFF, 0xFF };
        if ((types[k % 12]) == 0xE) fw[3] = (uint8_t)(k / 12);
        uint16_t c = davisCrc16(fw, 6);
        fw[6] = (uint8_t)(c >> 8); fw[7] = (uint8_t)c;
        toAir(fw, air);
    }
};

struct Sim {
    DavisHopper h;
    Tx tx;
    int64_t now = 0;
    int heard = 0, deliveredOk = 0, missEv = 0, lostEv = 0, scanEv = 0, afcEv = 0;
    int32_t plateauHz = 4000;   // receiver decodes within +-4 kHz of the transmitter
    std::function<bool(int)> silent = [](int) { return false; };

    void drain()
    {
        for (;;) {
            DavisEvent e = h.poll(now);
            if (!e.kind) return;
            if (e.kind == DAVIS_EV_MISS) missEv++;
            if (e.kind == DAVIS_EV_LOST) lostEv++;
            if (e.kind == DAVIS_EV_SCAN_STEP) scanEv++;
            if (e.kind == DAVIS_EV_AFC_STEP) afcEv++;
        }
    }
    void runUntil(int64_t end)
    {
        for (;;) {
            int64_t t = tx.at(tx.n);
            // the caller wakes at every deadline before the next packet
            for (;;) {
                int64_t d = h.nextDeadlineUs();
                if (d > t || d > end) break;
                if (d > now) now = d;
                drain();
            }
            if (t > end) { now = end; drain(); return; }
            now = t;
            if (!silent(tx.n) && h.channel() == tx.ch(tx.n) && std::llabs((long long)h.tuneOffsetHz() - tx.offsetHz) <= plateauHz) {
                uint8_t air[DAVIS_PACKET_LEN];
                tx.packet(tx.n, air);
                DavisRxResult r = h.onPacket(air, t);
                heard++;
                if (r.cls == DAVIS_PKT_ACCEPTED) deliveredOk++;
            }
            drain();
            tx.n++;
        }
    }
};

void testAcquireAndTrack()
{
    Sim s;
    DavisHopperConfig c;   // first heard, offset 0
    s.h.configure(c, 0);
    assert(s.h.state() == DAVIS_ST_ACQUIRE && s.h.channel() == 0 && s.h.lockedId() == 0);
    // parked on channel 0: the transmitter (starting on channel 2) comes by in slot 3
    s.runUntil(s.tx.at(3));
    assert(s.h.state() == DAVIS_ST_TRACK && s.h.lockedId() == 1 && s.deliveredOk == 1);
    assert(s.h.channel() == 1 && std::fabs(s.h.periodUs() - 2562500.0) < 1);
    // then every packet
    s.runUntil(s.tx.at(203));
    assert(s.deliveredOk == 201 && s.h.misses == 0 && s.h.accepted == 201 && s.h.trackSlots == 200);
    assert(s.h.state() == DAVIS_ST_TRACK);
    // three silent slots: misses, but the timing coasts and picks up again
    s.silent = [](int k) { return k >= 210 && k < 213; };
    s.runUntil(s.tx.at(230));
    assert(s.h.misses == 3 && s.missEv == 3 && s.lostEv == 0 && s.h.state() == DAVIS_ST_TRACK);
    assert(s.deliveredOk == 201 + 27 - 3 && s.h.missStreak() == 0);
}

void testDriftPll()
{
    Sim s;
    s.tx.periodUs = 2562500.0 * (1.0 + 150e-6);   // transmitter crystal 150 ppm slow
    s.tx.id = 3;
    s.tx.periodUs = davisIntervalUs(3) * (1.0 + 150e-6);
    DavisHopperConfig c;
    c.txId = 3;
    c.windowMs = 5; c.guardMs = 5;                 // tight window: the PLL has to follow
    s.h.configure(c, 0);
    // long silent stretches would accumulate 0.4 ms per period without the PLL
    s.silent = [](int k) { return k % 40 >= 30; };
    s.runUntil(s.tx.at(800));
    assert(s.h.state() == DAVIS_ST_TRACK && s.lostEv == 0);
    double ppm = (s.h.periodUs() / davisIntervalUs(3) - 1.0) * 1e6;
    assert(ppm > 120 && ppm < 180);
    assert(s.h.accepted > 590);
}

void testOtherIdAndWindow()
{
    DavisHopper h;
    DavisHopperConfig c;
    c.txId = 2;
    h.configure(c, 0);
    Tx tx; tx.id = 2; tx.startCh = 0; tx.periodUs = davisIntervalUs(2);
    uint8_t air[DAVIS_PACKET_LEN];
    tx.packet(0, air, 5);                         // ID 5: ignored
    DavisRxResult r = h.onPacket(air, tx.at(0));
    assert(r.cls == DAVIS_PKT_OTHER_ID && h.state() == DAVIS_ST_ACQUIRE && h.otherPackets == 1);
    tx.packet(0, air);
    r = h.onPacket(air, tx.at(0));
    assert(r.cls == DAVIS_PKT_ACCEPTED && r.locked && h.state() == DAVIS_ST_TRACK && h.channel() == 1);
    // a valid packet of the tracked ID 300 ms early: another station with the same ID
    tx.packet(1, air);
    r = h.onPacket(air, tx.at(1) - 300000);
    assert(r.cls == DAVIS_PKT_OUT_OF_WINDOW && r.hasTiming && r.timingErrUs == -300000);
    assert(h.outOfWindow == 1 && h.otherPackets == 2);   // counted on its own (a late time stamp shows here)
    // on time (+3 ms)
    r = h.onPacket(air, tx.at(1) + 3000);
    assert(r.cls == DAVIS_PKT_ACCEPTED && r.timingErrUs == 3000 && h.channel() == 2);
    // CRC failure counts, does not move anything
    air[2] ^= 1;
    r = h.onPacket(air, tx.at(2));
    assert(r.cls == DAVIS_PKT_CRC_FAIL && h.crcErrors == 1 && h.channel() == 2);
    // bad trailer
    uint8_t fw[DAVIS_PACKET_LEN] = { 0x81, 0, 0, 0, 8, 0, 0, 0, 0x00, 0x00 };
    uint16_t cc = davisCrc16(fw, 6); fw[6] = (uint8_t)(cc >> 8); fw[7] = (uint8_t)cc;
    toAir(fw, air);
    assert(h.onPacket(air, tx.at(2)).cls == DAVIS_PKT_BAD_TRAILER);
}

void testLostAndResync()
{
    Sim s;
    DavisHopperConfig c;
    c.lostAfter = 6;
    s.h.configure(c, 0);
    s.runUntil(s.tx.at(50));
    assert(s.h.state() == DAVIS_ST_TRACK);
    s.silent = [](int k) { return k >= 60 && k < 120; };   // transmitter off for 2.5 min
    s.runUntil(s.tx.at(80));
    assert(s.lostEv == 1 && s.h.state() == DAVIS_ST_LOST && s.h.misses == 6);
    s.runUntil(s.tx.at(140));
    assert(s.h.state() == DAVIS_ST_TRACK && s.h.resyncs == 1);
    assert(s.h.lastPacketUs() == s.tx.at(140));
}

void testOffsetScan()
{
    Sim s;
    s.tx.offsetHz = -17000;                       // transmitter 17 kHz low
    DavisHopperConfig c;
    c.scanSpanKhz = 30;
    s.h.configure(c, 0);
    // scan 0, +6, -6, +12, -12, +18, -18: -18 kHz is within 4 kHz -> found in the 7th dwell
    s.runUntil(s.tx.at(60));
    assert(s.h.state() == DAVIS_ST_TRACK && s.h.learnedOffsetHz() == -18000 && s.scanEv == 6);
    // without the scan it never locks
    Sim f;
    f.tx.offsetHz = -17000;
    c.scanSpanKhz = 0;
    f.h.configure(c, 0);
    f.runUntil(f.tx.at(200));
    assert(f.h.state() == DAVIS_ST_ACQUIRE && f.h.accepted == 0 && f.scanEv > 10);
    // the base offset alone also works
    Sim g;
    g.tx.offsetHz = -17000;
    c.offsetHz = -16000;
    g.h.configure(c, 0);
    g.runUntil(g.tx.at(30));
    assert(g.h.state() == DAVIS_ST_TRACK && g.h.learnedOffsetHz() == -16000);
}

void testAfc()
{
    Sim s;
    s.tx.offsetHz = 0;
    s.plateauHz = 7000;                           // shoulders at +-6 kHz decode when centred
    DavisHopperConfig c;
    c.afc = true;
    s.h.configure(c, 0);
    s.runUntil(s.tx.at(100));
    assert(s.h.state() == DAVIS_ST_TRACK && s.h.learnedOffsetHz() == 0 && s.h.misses == 0);
    // the transmitter drifts 5 kHz up (cold night): the +6 probe still hears
    // it, the -6 probe no longer; AFC walks the offset up
    s.tx.offsetHz = 5000;
    s.plateauHz = 4000;
    s.runUntil(s.tx.at(400));
    assert(s.afcEv >= 2 && s.h.learnedOffsetHz() >= 3000 && s.h.learnedOffsetHz() <= 6000);
    assert(s.h.state() == DAVIS_ST_TRACK && s.lostEv == 0);
}

void testRawAndUpdate()
{
    DavisHopper h;
    DavisHopperConfig c;
    c.raw = true; c.rawChannel = 3; c.offsetHz = 2000;
    h.configure(c, 0);
    assert(h.state() == DAVIS_ST_RAW && h.channel() == 3 && std::fabs(h.tuneMHz() - (868.1792f + 0.002f)) < 1e-4);
    Tx tx; tx.id = 4;
    uint8_t air[DAVIS_PACKET_LEN];
    tx.packet(0, air);
    assert(h.onPacket(air, 1000).cls == DAVIS_PKT_RAW_OK && h.channel() == 3);
    air[1] ^= 4;
    assert(h.onPacket(air, 2000).cls == DAVIS_PKT_CRC_FAIL && h.crcErrors == 1);
    assert(h.poll(5000000000LL).kind == DAVIS_EV_NONE && h.channel() == 3);
    // live update: window changes in place, raw off restarts acquisition
    c.windowMs = 50;
    h.update(c, 10);
    assert(h.state() == DAVIS_ST_RAW && h.config().windowMs == 50 && h.crcErrors == 1);
    c.raw = false;
    h.update(c, 20);
    assert(h.state() == DAVIS_ST_ACQUIRE && h.crcErrors == 0 && h.tuneOffsetHz() == 2000);
    c.offsetHz = -3000;
    h.update(c, 30);
    assert(h.state() == DAVIS_ST_ACQUIRE && h.tuneOffsetHz() == -3000);
    c.band = &DAVIS_BAND_EU_CLASSIC;
    h.update(c, 40);
    assert(std::fabs(h.channelMHz(2) - 868.5275f) < 1e-4);
    assert(!strcmp(davisStateName(DAVIS_ST_LOST), "LOST") && !strcmp(davisPktClassName(DAVIS_PKT_CRC_FAIL), "CRC-FAIL"));
}

void testAuBand()
{
    // AU 918-926 MHz (kobuki/VPTools): 51 distinct channels 156.6 kHz apart when sorted, hop order kept
    const DavisBand& b = DAVIS_BAND_AU;
    assert(b.count == 51 && b.typicalOffsetHz == 0 && !strcmp(b.name, "AU"));
    std::vector<float> f(b.mhz, b.mhz + b.count);
    std::sort(f.begin(), f.end());
    assert(f.front() > 918.0f && f.back() < 926.0f);
    for (size_t i = 1; i < f.size(); i++) assert(f[i] - f[i - 1] > 0.1560f && f[i] - f[i - 1] < 0.1572f);
    assert(std::fabs(b.mhz[0] - 918.0783f) < 1e-4 && std::fabs(b.mhz[1] - 921.0537f) < 1e-4 && std::fabs(b.mhz[50] - 920.8971f) < 1e-4);
    // a transmitter on the table is found in the first dwell and tracked through the 51 channels
    Sim s;
    s.tx.channels = 51; s.tx.startCh = 7;
    DavisHopperConfig c;
    c.band = &DAVIS_BAND_AU;
    s.h.configure(c, 0);
    assert(s.h.tuneOffsetHz() == 0);
    s.runUntil(s.tx.at(44));
    assert(s.h.state() == DAVIS_ST_TRACK && s.deliveredOk == 1 && s.scanEv == 0);
    s.runUntil(s.tx.at(44 + 2 * 51));
    assert(s.deliveredOk == 1 + 2 * 51 && s.h.misses == 0);
    assert(std::fabs(s.h.channelMHz(36) - 923.8725f) < 1e-4);   // index 36 of the hop order
}

void testUsBand()
{
    // the table: 51 distinct channels in 902-928 MHz, about 502 kHz apart when sorted
    const DavisBand& b = DAVIS_BAND_US;
    assert(b.count == 51);
    std::vector<float> f(b.mhz, b.mhz + b.count);
    std::sort(f.begin(), f.end());
    assert(f.front() > 902.0f && f.back() < 928.0f);
    for (size_t i = 1; i < f.size(); i++) assert(f[i] - f[i - 1] > 0.495f && f[i] - f[i - 1] < 0.510f);
    assert(std::fabs(b.mhz[0] - 911.4138f) < 1e-4 && std::fabs(b.mhz[24] - 909.4069f) < 1e-4);   // hop order kept
    // acquisition: parked on channel 0 until the transmitter comes by (here
    // after 44 hops), then tracked through the 51 channels; the transmitter
    // at the band's typical offset (-27 kHz) is found in the first dwell
    Sim s;
    s.tx.channels = 51; s.tx.startCh = 7; s.tx.offsetHz = -27000;
    DavisHopperConfig c;
    c.band = &DAVIS_BAND_US;
    s.h.configure(c, 0);
    assert(s.h.tuneOffsetHz() == -27000 && s.h.baseOffsetHz() == -27000);
    s.runUntil(s.tx.at(44));
    assert(s.h.state() == DAVIS_ST_TRACK && s.deliveredOk == 1 && s.scanEv == 0);
    s.runUntil(s.tx.at(44 + 3 * 51));
    assert(s.deliveredOk == 1 + 3 * 51 && s.h.misses == 0);
    // US ISS measured 24 kHz (VP2 trace, 4.0.12) and 28 kHz low: locked in
    // the first dwell (one hop cycle), no scan step
    for (int32_t off : { -24000, -28000 }) {
        Sim o;
        o.tx.channels = 51; o.tx.startCh = 7; o.tx.offsetHz = off;
        c.scanSpanKhz = 30;
        o.h.configure(c, 0);
        o.runUntil(o.tx.at(52));
        assert(o.h.state() == DAVIS_ST_TRACK && o.scanEv == 0 && o.h.learnedOffsetHz() == -27000);
    }
    // the full +-30 kHz around the typical offset: a transmitter right on the
    // table is found in the 8th dwell (-27, -21, -33, -15, -39, -9, -45, -3)
    {
        Sim o;
        o.tx.channels = 51; o.tx.startCh = 7;
        o.h.configure(c, 0);
        o.runUntil(o.tx.at(8 * 60 + 51));
        assert(o.h.state() == DAVIS_ST_TRACK && o.scanEv == 7 && o.h.learnedOffsetHz() == -3000);
    }
    // the user's offset is added to the typical one
    {
        DavisHopperConfig u = c;
        u.offsetHz = 5000;
        DavisHopper h;
        h.configure(u, 0);
        assert(h.baseOffsetHz() == -22000 && h.tuneOffsetHz() == -22000);
    }
    // remembered offset: the first search starts there (here -45 kHz, the 7th
    // dwell of the default order) ...
    {
        Sim o;
        o.tx.channels = 51; o.tx.startCh = 7; o.tx.offsetHz = -45000;
        DavisHopperConfig r = c;
        r.hasHint = true; r.hintHz = -45000;
        o.h.configure(r, 0);
        o.runUntil(o.tx.at(52));
        assert(o.h.state() == DAVIS_ST_TRACK && o.scanEv == 0 && o.h.learnedOffsetHz() == -45000);
    }
    // ... and a stale one costs one full scan (11 dwells around +40 kHz), then
    // the search falls back to the default order on the next channel
    {
        Sim o;
        o.tx.channels = 51; o.tx.startCh = 7; o.tx.offsetHz = -27000;
        DavisHopperConfig r = c;
        r.hasHint = true; r.hintHz = 40000;
        o.h.configure(r, 0);
        assert(o.h.tuneOffsetHz() == 40000);
        o.runUntil(o.tx.at(12 * 60 + 51));
        assert(o.h.state() == DAVIS_ST_TRACK && o.scanEv == 11 && o.h.learnedOffsetHz() == -27000);
    }
    // raw capture: every US channel, tuned with the typical offset
    {
        DavisHopper h;
        DavisHopperConfig r = c;
        r.raw = true; r.rawChannel = 50;
        h.configure(r, 0);
        assert(h.state() == DAVIS_ST_RAW && h.channel() == 50 && std::fabs(h.tuneMHz() - (925.4624f - 0.027f)) < 1e-4);
    }
}

// EU: the remembered offset as well; LOST re-centres on the last offset first
void testOffsetHintEu()
{
    Sim s;
    s.tx.offsetHz = 22000;
    DavisHopperConfig c;
    c.hasHint = true; c.hintHz = 22000;
    s.h.configure(c, 0);
    s.runUntil(s.tx.at(5));
    assert(s.h.state() == DAVIS_ST_TRACK && s.scanEv == 0 && s.h.learnedOffsetHz() == 22000);
    // a new base offset replaces the remembered one
    c.offsetHz = 1000;
    s.h.update(c, s.now);
    assert(s.h.learnedOffsetHz() == 1000);
    // after a restart: a hint learned with another user offset is not used, the changed offset wins ...
    {
        DavisHopper h;
        DavisHopperConfig r;
        r.offsetHz = 4000; r.hasHint = true; r.hintHz = 22000; r.hintBaseHz = 0;
        h.configure(r, 0);
        assert(h.tuneOffsetHz() == h.baseOffsetHz() && h.tuneOffsetHz() != 22000);
        // ... one learned with the same offset is
        r.hintBaseHz = 4000;
        h.configure(r, 0);
        assert(h.tuneOffsetHz() == 22000);
    }
}


// ---- several transmitters with one radio (DavisMulti) ----

struct MultiSim {
    static constexpr int64_t AIRTIME_US = 8300;   // 10 bytes + preamble / sync at 19.2 kbit/s
    DavisMulti m;
    std::vector<Tx> tx;
    int64_t now = 0;
    int32_t plateauHz = 4000;
    std::vector<int> ok, sent;           // per transmitter: accepted / sent since lock
    int lostEv = 0, locks = 0;
    std::function<bool(int, int)> silent = [](int, int) { return false; };   // (transmitter, slot)

    int64_t lastSwitchUs = 0;            // the radio last moved (on-air hopper, channel or offset)
    int lastAir = -1; uint8_t lastCh = 0; int32_t lastOff = 0;
    void drain()
    {
        for (;;) {
            DavisEvent e = m.poll(now);
            if (!e.kind) break;
            if (e.kind == DAVIS_EV_LOST) lostEv++;
        }
        const DavisHopper& on = m.hopper(m.onAir());
        if (m.onAir() != lastAir || on.channel() != lastCh || on.tuneOffsetHz() != lastOff) {
            lastAir = m.onAir(); lastCh = on.channel(); lastOff = on.tuneOffsetHz(); lastSwitchUs = now;
        }
    }
    void runUntil(int64_t end)
    {
        if (ok.size() != tx.size()) { ok.assign(tx.size(), 0); sent.assign(tx.size(), 0); }
        for (;;) {
            int k = 0;   // the next packet of any transmitter
            for (size_t i = 1; i < tx.size(); i++) if (tx[i].at(tx[i].n) < tx[k].at(tx[k].n)) k = (int)i;
            const int64_t t = tx[k].at(tx[k].n);
            for (;;) {
                const int64_t d = m.nextDeadlineUs(now);
                if (d > t || d > end) break;
                if (d > now) now = d;
                drain();
            }
            if (t > end) { now = end; drain(); return; }
            // the radio has to sit on the channel for the whole packet (~8 ms airtime before RX done)
            const int64_t start = t - AIRTIME_US;
            if (start > now) { now = start; drain(); }
            now = t;
            drain();
            const DavisHopper& on = m.hopper(m.onAir());
            Tx& x = tx[k];
            const bool stayed = lastSwitchUs <= start;
            const bool tracked = [&] { for (int i = 0; i < m.count(); i++) if (m.hopper(i).lockedId() == x.id && m.hopper(i).state() == DAVIS_ST_TRACK) return true; return false; }();
            if (tracked) sent[k]++;
            if (stayed && !silent(k, x.n) && on.channel() == x.ch(x.n) && std::llabs((long long)on.tuneOffsetHz() - x.offsetHz) <= plateauHz) {
                uint8_t air[DAVIS_PACKET_LEN];
                x.packet(x.n, air);
                int idx = -1;
                DavisRxResult r = m.onPacket(air, t, DAVIS_VP2, idx);
                if (r.cls == DAVIS_PKT_ACCEPTED) {
                    assert(m.hopper(idx).lockedId() == x.id);
                    if (r.locked) locks++;
                    else ok[k]++;
                }
            }
            drain();
            x.n++;
        }
    }
};

void testMultiEu()
{
    // ISS on ID 1 (T/H/rain) and a second one on ID 2 (wind), as in the AU user's setup
    MultiSim s;
    Tx a; a.id = 1; a.t0 = 700000;  a.startCh = 3; a.periodUs = davisIntervalUs(1); a.offsetHz = 2000;
    Tx b; b.id = 2; b.t0 = 1900000; b.startCh = 0; b.periodUs = davisIntervalUs(2); b.offsetHz = -3000;
    s.tx = { a, b };
    const uint8_t ids[] = { 1, 2 };
    DavisHopperConfig c;
    s.m.configure(c, ids, 2, 0);
    assert(s.m.count() == 2 && s.m.hopper(0).lockedId() == 1 && s.m.hopper(1).lockedId() == 2);
    s.runUntil(60000000);   // one minute: both found
    assert(s.m.hopper(0).state() == DAVIS_ST_TRACK && s.m.hopper(1).state() == DAVIS_ST_TRACK && s.locks == 2);
    // an hour: both tracked all the time; only where the two windows overlap a packet is lost
    s.ok.assign(2, 0); s.sent.assign(2, 0);
    s.runUntil(3660000000LL);
    assert(s.lostEv == 0);
    for (int i = 0; i < 2; i++) {
        const double rate = (double)s.ok[i] / s.sent[i];
        assert(s.sent[i] > 1300 && rate > 0.97);
        assert(s.m.hopper(i).state() == DAVIS_ST_TRACK);
    }
    assert(s.m.nextExpectedUs() > s.now && s.m.nextExpectedUs() < s.now + 3000000);
    // the wind ISS goes silent for 2 min: lost and found again, the main one keeps going
    s.silent = [](int k, int n) { return k == 1 && n >= 1430 && n < 1480; };
    s.ok.assign(2, 0); s.sent.assign(2, 0);
    s.runUntil(4200000000LL);
    assert(s.lostEv == 1 && s.m.hopper(1).state() == DAVIS_ST_TRACK && s.m.hopper(1).resyncs == 1);
    assert((double)s.ok[0] / s.sent[0] > 0.97);

    // the unlucky start: the two clocks drift through each other in 62.5 ms steps (1/16 s per
    // period), so whether packets ever come closer than one airtime depends on the start - here
    // 3 ms apart at every meeting (~ every 107 s): one packet of the pair is lost each time
    MultiSim u;
    Tx a2 = a, b2 = b;
    b2.t0 = a2.t0 + 19 * 62500 + 3000;
    u.tx = { a2, b2 };
    u.m.configure(c, ids, 2, 0);
    u.runUntil(60000000);
    u.ok.assign(2, 0); u.sent.assign(2, 0);
    u.runUntil(3660000000LL);
    assert(u.lostEv == 0);
    int lostPkts = 0;
    for (int i = 0; i < 2; i++) {
        assert((double)u.ok[i] / u.sent[i] > 0.95);
        lostPkts += u.sent[i] - u.ok[i];
    }
    assert(lostPkts >= 20 && lostPkts <= 50);   // ~34 meetings in the hour
}

void testMultiUsAndSingle()
{
    // US band, 51 channels, three transmitters: the search parks on one channel and every ID
    // passing there locks; all three tracked within a few hop cycles
    MultiSim s;
    Tx a; a.id = 1; a.t0 = 500000;  a.startCh = 10; a.channels = 51; a.periodUs = davisIntervalUs(1); a.offsetHz = -27000;
    Tx b; b.id = 2; b.t0 = 1300000; b.startCh = 40; b.channels = 51; b.periodUs = davisIntervalUs(2); b.offsetHz = -25000;
    Tx d; d.id = 5; d.t0 = 2100000; d.startCh = 22; d.channels = 51; d.periodUs = davisIntervalUs(5); d.offsetHz = -29000;
    s.tx = { a, b, d };
    const uint8_t ids[] = { 1, 2, 5 };
    DavisHopperConfig c;
    c.band = &DAVIS_BAND_US;
    s.m.configure(c, ids, 3, 0);
    s.runUntil(600000000LL);   // 10 min
    for (int i = 0; i < 3; i++) assert(s.m.hopper(i).state() == DAVIS_ST_TRACK);
    s.ok.assign(3, 0); s.sent.assign(3, 0);
    s.runUntil(2400000000LL);
    assert(s.lostEv == 0);
    for (int i = 0; i < 3; i++) assert((double)s.ok[i] / s.sent[i] > 0.95);

    // one ID or "first heard": a single hopper, as before
    DavisMulti one;
    const uint8_t id1[] = { 3 };
    one.configure(c, id1, 1, 0);
    assert(one.count() == 1 && one.hopper(0).lockedId() == 0);   // base.txId = 0: first heard
    DavisHopperConfig c3 = c; c3.txId = 3;
    one.update(c3, id1, 1, 0);
    assert(one.count() == 1 && one.hopper(0).lockedId() == 3);
    // raw capture: one hopper even with several IDs
    DavisHopperConfig r = c; r.raw = true;
    one.update(r, ids, 3, 0);
    assert(one.count() == 1 && one.hopper(0).state() == DAVIS_ST_RAW);
    // back to two IDs: restart with two hoppers, events carry the ID
    one.update(c, ids, 2, 0);
    assert(one.count() == 2 && one.hopper(1).lockedId() == 2);
    DavisEvent e = one.poll(1000000000LL);   // long past the first dwell: a scan step
    assert(e.kind == DAVIS_EV_SCAN_STEP && (e.id == 1 || e.id == 2));
}

void testMultiLists()
{
    // IDs without 8, and five transmitters 4-8: every one found and tracked
    for (int variant = 0; variant < 2; variant++) {
        MultiSim s;
        std::vector<uint8_t> ids;
        if (variant == 0) ids = { 1, 2, 3 }; else ids = { 4, 5, 6, 7, 8 };
        for (size_t i = 0; i < ids.size(); i++) {
            Tx t; t.id = ids[i]; t.t0 = 500000 + (int64_t)i * 531000; t.startCh = (uint8_t)(i % 5);
            t.periodUs = davisIntervalUs(ids[i]); t.offsetHz = (int32_t)i * 900 - 1500;
            s.tx.push_back(t);
        }
        DavisHopperConfig c;
        s.m.configure(c, ids.data(), (int)ids.size(), 0);
        assert(s.m.count() == (int)ids.size());
        s.runUntil(300000000LL);
        for (size_t i = 0; i < ids.size(); i++)
            assert(s.m.hopper((int)i).lockedId() == ids[i] && s.m.hopper((int)i).state() == DAVIS_ST_TRACK);
        if (variant == 0) {
            // list change while tracking: a shorter list restarts every hopper (counters and state)
            const uint8_t two[] = { 1, 2 };
            s.m.update(c, two, 2, s.now);
            assert(s.m.count() == 2 && s.m.hopper(0).lockedId() == 1 && s.m.hopper(1).lockedId() == 2);
            assert(s.m.hopper(0).state() != DAVIS_ST_TRACK && s.m.hopper(0).accepted == 0 && s.m.hopper(1).accepted == 0);
            s.ok.assign(3, 0); s.sent.assign(3, 0);
            s.runUntil(s.now + 120000000LL);   // found again, ID 3 only heard as another ID
            assert(s.m.hopper(0).state() == DAVIS_ST_TRACK && s.m.hopper(1).state() == DAVIS_ST_TRACK);
            // the same list again: no restart
            const uint64_t before = s.m.hopper(0).accepted;
            s.m.update(c, two, 2, s.now);
            assert(s.m.hopper(0).state() == DAVIS_ST_TRACK && s.m.hopper(0).accepted == before);
        }
    }
}

} // namespace

int main()
{
    testBasics();
    testSamples();
    testErrorsAndAir();
    testRainCounter();
    testRainFilter();
    testAcquireAndTrack();
    testDriftPll();
    testOtherIdAndWindow();
    testLostAndResync();
    testOffsetScan();
    testAfc();
    testRawAndUpdate();
    testUsBand();
    testAuBand();
    testOffsetHintEu();
    testMultiEu();
    testMultiUsAndSingle();
    testMultiLists();
    return 0;
}
