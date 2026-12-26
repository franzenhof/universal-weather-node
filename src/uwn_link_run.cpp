#include "uwn_link_run.h"
#include "net_json.h"
#include "net_sensor.h"
#include "config.h"
#include "globals.h"
#include "davis_rx.h"
#include "fw_update.h"
#include "heltec_board.h"
#include "lora_transport.h"
#include "payload_decode.h"
#include "psram_json.h"
#include "rf_sensors.h"
#include "rf_band.h"
#include "rf_schedule.h"
#include "serial_log.h"
#include "storage_write.h"
#include "vs_run.h"
#include "radio_board.h"
#include <Arduino.h>
#include <esp_system.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <mbedtls/ccm.h>
#include <memory>
#include <new>
#include <string.h>

VsBandLedger gUlBand;   // the 869.4-869.65 MHz band's airtime, apart from the 868 MHz band's (vsensor.h)

namespace {
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
const char* NS = "uwnlink";   // cfgdata: txmark (sender's high-water mark), rxid / rxlast / rxhave (the home node's pairing)

bool davis() { return rfDavisMode(gCfg.rfEn, gCfg.rfProto); }

// ---- the cipher check ----
// A frame made by node's crypto (test/uwn_link_vector.test.js): key 000102..0F, link ID 12345678, counter 7, payload "ABCDEFGHIJKLMNOP".
const uint8_t KAT_KEY[UL_KEY_LEN] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
const uint8_t KAT_FRAME[] = { 0x55, 0x4c, 0x01, 0x78, 0x56, 0x34, 0x12, 0x07, 0x00, 0x00, 0x00,
                              0xe0, 0x40, 0xba, 0xc1, 0x06, 0x72, 0x17, 0x7f, 0xaf, 0xe9, 0xac, 0x61, 0x32, 0x5d, 0x1b, 0xd6,
                              0x5f, 0x32, 0x16, 0xf3, 0x62, 0x47, 0x2f, 0x1a };
}

bool ulCcmMbed(bool enc, const uint8_t key[UL_KEY_LEN], const uint8_t nonce[UL_NONCE_LEN], const uint8_t* aad, size_t aadLen,
               const uint8_t* in, size_t len, uint8_t* out, uint8_t tag[UL_MIC_LEN])
{
    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    bool ok = mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0;
    if (ok) ok = enc ? mbedtls_ccm_encrypt_and_tag(&ctx, len, nonce, UL_NONCE_LEN, aad, aadLen, in, out, tag, UL_MIC_LEN) == 0
                     : mbedtls_ccm_auth_decrypt(&ctx, len, nonce, UL_NONCE_LEN, aad, aadLen, in, out, tag, UL_MIC_LEN) == 0;
    mbedtls_ccm_free(&ctx);
    return ok;
}

bool ulSelfTest()
{
    UlHeader h;
    uint8_t pt[32];
    size_t n = 0;
    bool ok = ulOpen(ulCcmMbed, KAT_KEY, KAT_FRAME, sizeof(KAT_FRAME), h, pt, sizeof pt, n) == UL_OPEN_OK && n == 16 && !memcmp(pt, "ABCDEFGHIJKLMNOP", 16) &&
              h.linkId == 0x12345678u && h.counter == 7;
    uint8_t frame[UL_MAX_FRAME];   // and back: the same bytes
    if (ok) ok = ulSeal(ulCcmMbed, KAT_KEY, 0x12345678u, 7, pt, n, frame, sizeof frame) == sizeof(KAT_FRAME) && !memcmp(frame, KAT_FRAME, sizeof(KAT_FRAME));
    if (ok) { frame[12] ^= 1; ok = ulOpen(ulCcmMbed, KAT_KEY, frame, sizeof(KAT_FRAME), h, pt, sizeof pt, n) == UL_OPEN_BAD_MIC; }
    dbgSerial.printf("UWN-Link: AES-CCM check against the reference frame: %s\n", ok ? "ok" : "FAILED - the link will not work");
    return ok;
}

uint32_t ulOwnLinkId()
{
    uint8_t mac[6];
    vsNodeMac(mac);
    return ulLinkId(mac);
}

int ulMaxPowerDbm() { return femOutputDbm(gBoard.fem == FEM_GC1109 ? 21 : SX1262_MAX_DBM, gBoard.fem); }
int ulPowerOutDbm(int wantedDbm) { return femOutputDbm(femChipPowerDbm((int8_t)wantedDbm, gBoard.fem), gBoard.fem); }

namespace {
bool selfTested = false, selfTestOk = false;
bool cipherOk() { if (!selfTested) { selfTested = true; selfTestOk = ulSelfTest(); } return selfTestOk; }

// ---- flash ----
bool readU32(const char* key, uint32_t& v)
{
    Preferences p;
    if (!p.begin(NS, true, "cfgdata")) return false;
    const bool have = p.isKey(key);
    v = have ? p.getUInt(key, 0) : 0;
    p.end();
    return have;
}
bool writeU32(const char* key, uint32_t v)
{
    StorageWrite w(NS);
    return w.ok() && w.prefs().putUInt(key, v) == sizeof(uint32_t);
}

// ---- far node ----
UlTx        tx;
bool        txStarted = false;
uint32_t    txTag = 0;      // the tag of the key the counters in use belong to
UlTxStatus  txSt;
uint32_t    skipSlots = 0;  // raster slots given up since the last packet: the counter advances for them (the counter is the slot index)

// The counters of this key: from the stored mark when the key is the one it was made with, else from the start (a new key is a new counter space).
bool txStart(uint32_t tag)
{
    if (txStarted && tag == txTag) return true;
    uint32_t stored = 0, storedTag = 0;
    readU32("txmark", stored);
    readU32("txkey", storedTag);
    ulTxStartKeyed(tx, stored, storedTag, tag);
    if (!writeU32("txmark", tx.mark) || !writeU32("txkey", tag)) { dbgSerial.println("UWN-Link: the counter mark could not be saved to flash - nothing is sent (it would not be safe after a restart)."); return false; }
    txStarted = true;
    txTag = tag;
    dbgSerial.printf("UWN-Link send: link ID %08lX, counters from %lu\n", (unsigned long)ulOwnLinkId(), (unsigned long)tx.counter);
    return true;
}
} // namespace

bool ulTxActive()
{
    // 869.525 MHz is an EU 868 frequency: never sent with the US / AU band set (rf_band.h)
    return gCfg.linkTxEn && rfBandTxAllowed(gCfg.rfBand) && ulKeyValid(gCfg.linkTxKey) && !davis() && !davisRadioOwned();
}

bool ulTxSend(const uint8_t* payload, size_t len)
{
    uint8_t key[UL_KEY_LEN];
    if (!ulTxActive() || !ulParseKey(gCfg.linkTxKey, key) || !cipherOk()) return true;
    const uint64_t now = vsNowMs();
    const int sf = gCfg.linkTxSf < UL_SF_MIN ? UL_SF_MIN : gCfg.linkTxSf > UL_SF_MAX ? UL_SF_MAX : gCfg.linkTxSf;
    const uint32_t air = ulAirtimeMs(sf, ulFrameLen(len)) + UL_TX_OVERHEAD_MS;
    if (fwUpdateBusy()) { portENTER_CRITICAL(&mux); txSt.skippedBusy++; portEXIT_CRITICAL(&mux); skipSlots++; return true; }   // not worth waiting for: the next packet follows
    if (!ulBudgetAllows(gUlBand, now, air)) {
        portENTER_CRITICAL(&mux); txSt.skippedBudget++; portEXIT_CRITICAL(&mux);
        skipSlots++;
        dbgSerial.println("UWN-Link send: skipped - the 10 % airtime of 869.4-869.65 MHz is used up for now.");
        return true;
    }
    const uint32_t t = (uint32_t)millis();
    if (!rpFree(RP_LINK_TX, t, t + air + RP_LINK_TX_MARGIN_MS).free) return false;   // a LoRaWAN uplink or a sensor packet: the next cycle
    if (!txStart(ulKeyTag(key))) return false;
    bool save = false;
    UlTx next = tx;
    const uint32_t counter = ulTxNext(next, save, skipSlots);
    if (!counter) {   // the counter must never wrap (a repeated one would repeat the nonce): nothing is sent until a new key starts a new space
        static bool logged = false;
        portENTER_CRITICAL(&mux); txSt.usedUp = true; portEXIT_CRITICAL(&mux);
        if (!logged) { logged = true; dbgSerial.println("UWN-Link send: the frame counter is used up - set a new key on both nodes. Nothing is sent."); }
        return true;
    }
    txSt.usedUp = false;
    if (save && !writeU32("txmark", next.mark)) { dbgSerial.println("UWN-Link: the counter mark could not be saved to flash - nothing is sent."); return false; }
    tx = next;
    skipSlots = 0;
    uint8_t frame[UL_MAX_FRAME];
    const uint32_t id = ulOwnLinkId();
    const size_t fl = ulSeal(ulCcmMbed, key, id, counter, payload, len, frame, sizeof frame);
    if (!fl) { portENTER_CRITICAL(&mux); txSt.failed++; portEXIT_CRITICAL(&mux); return true; }
    loraRadioTaken();   // the FSK reception (and a LoRaWAN node's idea of the chip) stops; rfSensorsLoop() restarts it
    int16_t st = radio.begin(UL_FREQ_MHZ, UL_BW_KHZ, (uint8_t)sf, UL_CODING_RATE, UL_SYNC_WORD, (int8_t)gCfg.linkTxDbm, UL_PREAMBLE);
    if (st == RADIOLIB_ERR_NONE) st = radio.setOutputPower((int8_t)gCfg.linkTxDbm);   // radiated power: the board subtracts the front end's gain
    if (st == RADIOLIB_ERR_NONE) st = radio.transmit(frame, fl);
    radio.standby();
    if (!gCfg.rfEn && !gCfg.loraEn) radio.sleep();   // nobody else listens: chip and front end off
    gUlBand.add(now, air);   // counted even when it failed half-way
    portENTER_CRITICAL(&mux);
    txSt.counter = counter;
    txSt.lastLen = (uint32_t)len;
    txSt.lastAirMs = air;
    if (st == RADIOLIB_ERR_NONE) { txSt.sent++; txSt.lastSentMs = millis() | 1; txSt.lastError = 0; }
    else { txSt.failed++; txSt.lastError = st; }
    portEXIT_CRITICAL(&mux);
    if (st != RADIOLIB_ERR_NONE) dbgSerial.printf("UWN-Link send: transmit failed (%d)\n", st);
    else if (txSt.sent == 1) dbgSerial.printf("UWN-Link send: first packet sent - %u bytes, SF%d, %u ms on air, counter %lu\n", (unsigned)len, sf, (unsigned)air, (unsigned long)counter);
    return true;
}

void ulTxNoteSkippedLate(uint32_t n)
{
    if (!n) return;
    portENTER_CRITICAL(&mux); txSt.skippedLate += n; portEXIT_CRITICAL(&mux);
    skipSlots += n;
    dbgSerial.printf("UWN-Link send: %lu packet(s) skipped - the radio was busy for more than half an interval.\n", (unsigned long)n);
}

UlTxStatus ulTxStatus()
{
    UlTxStatus s;
    portENTER_CRITICAL(&mux);
    s = txSt;
    portEXIT_CRITICAL(&mux);
    s.active = ulTxActive();
    s.linkId = ulOwnLinkId();
    s.airLastHourMs = gUlBand.lastHourMs(vsNowMs());
    return s;
}

// ---- home node ----
namespace {
struct RxSlot {
    bool     on = false;
    int      sf = UL_SF_DEFAULT;
    bool     idSet = false;
    uint32_t id = 0;
    bool     keyOk = false;
    uint8_t  key[UL_KEY_LEN] = {};
    uint32_t tag = 0;                // the tag of the key the stored counter belongs to (0 = none yet)
    bool     loaded = false;
    bool     dirty = false;          // flash has to be written at the next chance (a re-pair, a new ID)
    UlRx     rx;
    UlRxLink link;
    UlRxStatus st;
};
RxSlot    rs[NET_SLOTS];             // by network-sensor slot
int       sfAll = UL_SF_DEFAULT;     // the radio's one spreading factor: the first link slot's
bool      anyOn = false, anyKey = false;
uint32_t  cfgGen = 0xFFFFFFFFu;
uint32_t  otherIdAll = 0;            // frames of a link ID no slot knows
uint32_t  windowsAll = 0;
volatile bool repairReq[NET_SLOTS] = {};
UlFskPlan fskPlan = { UL_FSK_SHARE, UL_FSK_NORMAL };
uint32_t bootMs = 0;   // the start of the FSK search's priority (the start, a change of the receive settings)

struct Window { bool open = false; bool locked = false; uint32_t untilMs = 0; } win;
UlShare   share;                     // link / FSK time of the last 10 min (status page)
bool      shareFsk = false;          // the FSK receiver shares the radio (else the link has it all)

void putStatus(int i)
{
    RxSlot& r = rs[i];
    portENTER_CRITICAL(&mux);
    r.st.configured = r.on;
    r.st.slot = i;
    r.st.keyOk = r.keyOk;
    r.st.sf = sfAll;
    r.st.paired = r.rx.paired;
    r.st.learning = r.on && !r.idSet;
    r.st.linkId = r.rx.linkId;
    r.st.last = r.rx.last;
    r.st.accepted = r.rx.accepted; r.st.lost = r.rx.lost; r.st.restarts = r.rx.restarts; r.st.replays = r.rx.replays; r.st.badMic = r.rx.badMic;
    r.st.otherId = otherIdAll;
    r.st.windows = windowsAll;
    r.st.locked = r.link.haveLast && r.link.periodMs != 0;
    r.st.periodMs = r.link.periodMs;
    r.st.widenMs = r.link.widenMs;
    r.st.fskSharePercent = (int)fskPlan.sharePercent;
    r.st.fskMode = fskPlan.mode;
    r.st.sharePercent = shareFsk ? ulShareLinkPercent(share) : -1;
    portEXIT_CRITICAL(&mux);
}
void putStatusAll() { for (int i = 0; i < NET_SLOTS; i++) if (rs[i].on) putStatus(i); }

// Flash keys of slot n: rxid<n> (link ID), rxkey<n> (key tag), rxhave<n> / rxlast<n> (the last counter). The keys of the single-slot
// version (rxid, rxkey ...) are not read: the counter is forgotten once, the next packet is taken.
void keyName(char* out, size_t len, const char* base, int i) { snprintf(out, len, "%s%d", base, i); }
bool readSlotU32(const char* base, int i, uint32_t& v) { char k[16]; keyName(k, sizeof k, base, i); return readU32(k, v); }
bool writeSlotU32(const char* base, int i, uint32_t v) { char k[16]; keyName(k, sizeof k, base, i); return writeU32(k, v); }

void load(int i)
{
    RxSlot& r = rs[i];
    if (r.loaded) return;
    r.loaded = true;
    uint32_t v = 0, have = 0;
    if (readSlotU32("rxid", i, v) && v) { r.rx.linkId = v; r.rx.paired = true; }
    if (readSlotU32("rxkey", i, v)) r.tag = v;
    if (readSlotU32("rxhave", i, have) && have && readSlotU32("rxlast", i, v)) { r.rx.haveLast = true; r.rx.last = v; r.rx.savedHave = true; r.rx.savedLast = v; }
    // a crash / watchdog / brownout: the stored counter can be behind the last accepted one - jump ahead so repeats are refused
    const esp_reset_reason_t why = esp_reset_reason();
    const bool unclean = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT || why == ESP_RST_BROWNOUT;
    const uint32_t jump = ulRxAfterUncleanRestart(r.rx, unclean);
    if (jump) dbgSerial.printf("UWN-Link receive (slot %d): restart after a crash - counter %lu stored, the next accepted one must be above %lu (gap of %lu skipped on purpose).\n",
                               i + 1, (unsigned long)r.rx.savedLast, (unsigned long)r.rx.last, (unsigned long)jump);
}

void saveNow(int i, uint32_t nowMs)
{
    RxSlot& r = rs[i];
    bool ok = writeSlotU32("rxid", i, r.rx.paired ? r.rx.linkId : 0);
    ok &= writeSlotU32("rxhave", i, r.rx.haveLast ? 1 : 0);
    ok &= writeSlotU32("rxkey", i, r.tag);
    if (r.rx.haveLast) ok &= writeSlotU32("rxlast", i, r.rx.last);
    if (ok) { ulRxSaved(r.rx, nowMs); r.rx.savedHave = r.rx.haveLast; r.dirty = false; }
    else dbgSerial.printf("UWN-Link receive (slot %d): the last counter could not be saved to flash.\n", i + 1);
}

void refreshCfg()
{
    if (cfgGen == gNetCfgGen) return;
    cfgGen = gNetCfgGen;
    bootMs = (uint32_t)millis() | 1;   // the FSK search gets priority again until the sensors are found
    RxSlot fresh[NET_SLOTS];   // (only on, sf, idSet, id, keyOk, key are used)
    {
        NetGuard ng;
        for (int i = 0; i < NET_SLOTS; i++) {
            const NetSlotCfg& s = gCfg.net[i];
            if (s.type != NET_LINK) continue;
            RxSlot& c = fresh[i];
            c.on = true;
            c.sf = netLinkSf(s);
            c.idSet = s.addr[0] != '\0';
            if (c.idSet && !ulParseLinkId(s.addr, c.id)) { c.idSet = false; c.on = false; }   // an ID that is no ID: not listened to
            c.keyOk = ulParseKey(s.ttn.apiKey, c.key);
        }
    }
    anyOn = anyKey = false;
    int first = -1;
    for (int i = 0; i < NET_SLOTS; i++) {
        RxSlot& r = rs[i];
        const RxSlot& c = fresh[i];
        const bool wasOn = r.on;
        r.on = c.on; r.sf = c.sf; r.idSet = c.idSet; r.id = c.id; r.keyOk = c.keyOk;
        memcpy(r.key, c.key, sizeof r.key);
        if (!r.on) { if (wasOn) r.link = UlRxLink(); continue; }
        anyOn = true;
        anyKey |= r.keyOk;
        if (first < 0) first = i;
        load(i);
        if (!wasOn) ulRxNoteSearch(r.link, (uint32_t)millis());
        if (r.keyOk) {   // another key = another counter space: the stored counter is forgotten (as by "accept the next counter")
            const uint32_t tag = ulKeyTag(r.key);
            if (tag != r.tag) {
                if (ulRxKeyChanged(r.rx, r.tag, tag) && r.rx.savedHave) dbgSerial.printf("UWN-Link receive (slot %d): a new key - the stored counter is forgotten.\n", i + 1);
                r.tag = tag;
                r.dirty = true;
            }
        }
        if (r.idSet && (!r.rx.paired || r.rx.linkId != r.id)) {   // another sender than the one the counter belongs to
            r.rx.linkId = r.id;
            r.rx.paired = true;
            ulRxRepair(r.rx);
            r.dirty = true;
        }
    }
    if (first >= 0) sfAll = rs[first].sf;   // the form keeps all link slots on one SF; the first one decides if an old setting differs
}

void closeWindow()
{
    radio.standby();
    win.open = false;
}

bool openWindow(uint32_t untilMs, bool locked)
{
    radio.clearPacketReceivedAction();   // the FSK receivers' interrupt handlers must not see this
    int16_t s = radio.begin(UL_FREQ_MHZ, UL_BW_KHZ, (uint8_t)sfAll, UL_CODING_RATE, UL_SYNC_WORD, 10, UL_PREAMBLE);
    if (s == RADIOLIB_ERR_NONE) s = radio.startReceive();
    if (s != RADIOLIB_ERR_NONE) {
        static uint32_t lastLogMs = 0;
        if (millis() - lastLogMs > 30000 || !lastLogMs) { lastLogMs = millis() | 1; dbgSerial.printf("UWN-Link receive: the radio could not be set up (%d).\n", s); }
        radio.standby();
        return false;
    }
    win.open = true; win.locked = locked; win.untilMs = untilMs;
    portENTER_CRITICAL(&mux); windowsAll++; portEXIT_CRITICAL(&mux);
    return true;
}

// How long the link may listen freely from now: 0 while an FSK slot runs, a sensor's packet is due soon, or a probe / spectrum session owns the radio.
uint32_t freeListenMs(uint32_t nowMs, bool (*sensorDue)(uint32_t, uint32_t), uint32_t fskSlotMs)
{
    const uint32_t len = ulFreeListenMs(nowMs, fskSlotMs, fskPlan.sharePercent);
    if (!len || rpExclusiveUser() != RP_USER_COUNT) return 0;
    if (sensorDue && sensorDue(nowMs, len + RP_RX_CORE_MS)) return 0;
    return len;
}

// One received frame. true = accepted (the window can close).
bool handleFrame(const uint8_t* frame, size_t len, float rssi, float snr, uint32_t nowMs)
{
    uint32_t id;
    if (!ulPeekLinkId(frame, len, id)) return false;   // noise, or something else on this frequency
    UlDispatchSlot ds[NET_SLOTS];
    for (int i = 0; i < NET_SLOTS; i++) ds[i] = { rs[i].on, rs[i].keyOk, rs[i].rx.paired, rs[i].rx.linkId };
    bool learn = false;
    const int slot = ulRxPick(ds, NET_SLOTS, id, learn);
    if (slot < 0) { portENTER_CRITICAL(&mux); otherIdAll++; portEXIT_CRITICAL(&mux); return false; }   // no slot knows this sender
    RxSlot& r = rs[slot];
    uint8_t payload[UL_MAX_PAYLOAD];
    UlHeader h;
    size_t pl = 0;
    const UlOpenResult o = ulOpen(ulCcmMbed, r.key, frame, len, h, payload, sizeof payload, pl);
    if (o == UL_OPEN_SHORT || o == UL_OPEN_NOT_LINK || o == UL_OPEN_VERSION) return false;
    if (o == UL_OPEN_BAD_MIC) {
        portENTER_CRITICAL(&mux);
        if (learn) otherIdAll++; else r.rx.badMic++;   // an unknown ID with the wrong key may be anyone's
        portEXIT_CRITICAL(&mux);
        return false;
    }
    if (learn) {   // the first authentic sender is kept
        r.rx.linkId = h.linkId;
        r.rx.paired = true;
        r.dirty = true;
        dbgSerial.printf("UWN-Link receive (slot %d): first sender heard, link ID %08lX - kept as this slot's sender.\n", slot + 1, (unsigned long)h.linkId);
    }
    if (ulRxAccept(r.rx, h.counter) == UL_REPLAY) {
        dbgSerial.printf("UWN-Link receive (slot %d): counter %lu is not above the last one (%lu) - refused as a repeat; after a reset of the far node use 'accept the next counter'.\n",
                         slot + 1, (unsigned long)h.counter, (unsigned long)r.rx.last);
        return false;
    }
    // the decoded payload as a TTN uplink would carry it, taken by the same extraction
    JsonDocument doc(psramJsonAllocator());
    JsonObject root = doc.to<JsonObject>();
    root["received_at"] = "2000-01-01T00:00:00Z";   // the time stamp of a TTN message; the node's own clock decides here (the value's age is its reception)
    JsonObject msg = root["uplink_message"].to<JsonObject>();
    JsonObject dp = msg["decoded_payload"].to<JsonObject>();
    JsonObject m0 = msg["rx_metadata"].add<JsonObject>();
    m0["rssi"] = rssi;
    m0["snr"] = snr;
    const char* err = nullptr;
    NetExtra extra;
    VsValues v;
    NetTtnUplink up;
    uint8_t e = plDecodeBinary(payload, pl, dp, &err) ? netTtnExtract(root, v, up, &extra) : NET_ERR_JSON;
    if (e == NET_ERR_NONE) {
        NetPostMeta meta;
        meta.hasRssi = true; meta.rssi = rssi;
        meta.hasBattery = up.hasBattery; meta.batteryOk = up.batteryOk;
        netPost(slot, v, &meta, &extra);
        gNetStatus[slot].received++;
        gNetStatus[slot].lastOkMs = millis();
        gNetStatus[slot].lastErr = NET_ERR_NONE;
        gNetStatus[slot].rssi = (int16_t)rssi;
        gNetStatus[slot].snr = snr;
        gNetStatus[slot].valuesDropped = extra.dropped;
    } else {
        gNetStatus[slot].failed++;
        gNetStatus[slot].lastErr = e;
        dbgSerial.printf("UWN-Link receive (slot %d): a packet with a valid MIC could not be read (%s).\n", slot + 1, err ? err : "no values");
    }
    int32_t dev = 0;
    const char* why = "";
    ulRxNotePacket(r.link, nowMs, ulAirtimeMs(sfAll, len), h.counter, &dev, &why);
    if (gCfg.debugMode)
        dbgSerial.printf("UWN-Link receive (slot %d): counter %lu, lateness %ld ms, centre offset %ld ms, half window %lu ms (%s)\n", slot + 1, (unsigned long)h.counter,
                         (long)dev, (long)r.link.offsetMs, (unsigned long)(RF_SCHED_EARLY_MS + r.link.widenMs), why);
    portENTER_CRITICAL(&mux);
    r.st.lastPacketMs = millis() | 1;
    r.st.rssi = (int)rssi;
    r.st.snr = snr;
    portEXIT_CRITICAL(&mux);
    return true;
}
} // namespace

void ulRxAbandon() { win.open = false; }

void ulRxRepairRequest(int slot) { if (slot >= 0 && slot < NET_SLOTS) repairReq[slot] = true; }

UlRxStatus ulRxStatus(int slot)
{
    UlRxStatus s;
    if (slot < 0 || slot >= NET_SLOTS) return s;
    portENTER_CRITICAL(&mux);
    s = rs[slot].st;
    portEXIT_CRITICAL(&mux);
    s.davis = davis();
    s.radioOk = !s.davis;
    return s;
}

UlRxStep ulRxStep(uint32_t nowMs, bool (*sensorDue)(uint32_t, uint32_t), bool fskActive, uint32_t fskSlotMs, int expected, int locked, int recentUnlocked)
{
    refreshCfg();
    if (!anyOn || !anyKey || davis() || !cipherOk()) {
        const bool was = win.open;
        if (was) closeWindow();
        putStatusAll();
        return was ? UL_RX_CLOSED : UL_RX_IDLE;
    }
    for (int i = 0; i < NET_SLOTS; i++) {
        if (!rs[i].on) continue;
        if (repairReq[i]) {
            repairReq[i] = false;
            ulRxRepair(rs[i].rx);
            if (!rs[i].idSet) { rs[i].rx.paired = false; rs[i].rx.linkId = 0; }   // learning: the next sender heard is the new one
            rs[i].dirty = true;
            dbgSerial.printf("UWN-Link receive (slot %d): the next counter of the far node will be accepted.\n", i + 1);
        }
        if (rs[i].dirty || ulRxShouldSave(rs[i].rx, nowMs)) saveNow(i, nowMs);
    }
    shareFsk = fskActive;
    ulShareAdd(share, nowMs, win.open || !fskActive);   // the time since the last pass: the link's when a window was open
    for (int i = 0; i < NET_SLOTS; i++) if (rs[i].on) ulRxTick(rs[i].link, sfAll, nowMs);
    {
        bool linkLocked = false;
        for (int i = 0; i < NET_SLOTS; i++) if (rs[i].on && rs[i].link.haveLast && rs[i].link.periodMs) linkLocked = true;
        fskPlan = ulFskPlan({ nowMs - bootMs, expected, locked, recentUnlocked, linkLocked });
    }
    putStatusAll();
    if (win.open) {
        const uint32_t irq = radio.getIrqFlags();
        bool accepted = false;
        if (irq & RADIOLIB_SX126X_IRQ_RX_DONE) {
            uint8_t buf[UL_MAX_FRAME];
            const size_t len = radio.getPacketLength();
            if (len && len <= sizeof buf && radio.readData(buf, len) == RADIOLIB_ERR_NONE)
                accepted = handleFrame(buf, len, radio.getRSSI(), radio.getSNR(), nowMs);
            else radio.clearIrqFlags(RADIOLIB_SX126X_IRQ_ALL);
            if (!accepted && (int32_t)(win.untilMs - nowMs) > 0) radio.startReceive();   // keep listening for the rest of the window
        }
        if (accepted) { closeWindow(); putStatusAll(); return UL_RX_CLOSED; }
        if ((int32_t)(nowMs - win.untilMs) >= 0) {
            if (!win.locked && fskActive) {   // free listening goes on while nothing else wants the radio (the chip keeps receiving)
                const uint32_t len = freeListenMs(nowMs, sensorDue, fskSlotMs);
                if (len) { win.untilMs = nowMs + len; return UL_RX_BUSY; }
            }
            closeWindow(); putStatusAll(); return UL_RX_CLOSED;
        }
        return UL_RX_BUSY;
    }
    UlWindow w = { false, false, nowMs };
    for (int i = 0; i < NET_SLOTS; i++) {   // the predicted windows of all locked slots: open if any is; it ends with the last of the overlapping ones
        if (!rs[i].on || !rs[i].keyOk) continue;
        const UlWindow x = ulRxWindowNow(rs[i].link, sfAll, nowMs);
        if (!x.open) continue;
        if (!w.open || (int32_t)(x.untilMs - w.untilMs) > 0) w.untilMs = x.untilMs;
        w.open = w.locked = true;
    }
    if (!fskActive) { w.open = true; w.locked = true; w.untilMs = nowMs + 20000; }   // nothing else to listen to: all the time (re-armed every 20 s)
    if (w.open) return openWindow(w.untilMs, w.locked) ? UL_RX_BUSY : UL_RX_IDLE;
    const uint32_t len = freeListenMs(nowMs, sensorDue, fskSlotMs);   // nothing predicted: the link listens, except in a sensor's time / the FSK slot
    return len && openWindow(nowMs + len, false) ? UL_RX_BUSY : UL_RX_IDLE;
}

void ulRxPlanUses(RpUse* out, int& n, int cap, uint32_t nowMs, uint32_t horizonMs)
{
    for (int i = 0; i < NET_SLOTS; i++) {
        if (!rs[i].on || !rs[i].keyOk) continue;
        for (int ahead = 0; ahead < 4; ahead++) {
            uint32_t from, to;
            if (!ulRxPredicted(rs[i].link, nowMs, ahead, from, to)) break;
            if ((int32_t)(from - nowMs) >= (int32_t)horizonMs) break;
            rpAddNearest(out, n, cap, { from, to, RP_RX, netSensorId(i) }, nowMs);
        }
    }
}

void ulFlush()
{
    for (int i = 0; i < NET_SLOTS; i++)
        if (rs[i].on && rs[i].rx.haveLast && (!rs[i].rx.savedHave || rs[i].rx.savedLast != rs[i].rx.last)) saveNow(i, (uint32_t)millis());
}
