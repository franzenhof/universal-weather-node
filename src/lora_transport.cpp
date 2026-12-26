#include "backoff.h"
#include "conn_error.h"
#include "i18n.h"
#include "lora_transport.h"
#include "lora_nonces.h"
#include "out_status.h"
#include "globals.h"
#include "serial_log.h"
#include "time_sync.h"
#include <atomic>
#include <string.h>
#include <Preferences.h>

// The Heltec's transceiver (heltec_board.cpp; Heltec V4 front end handled there).
#include "radio_board.h"
LoRaWANNode* loRaNode = nullptr;
void (*gLoraRadioTakenHook)() = nullptr;

void loraRadioTaken()
{
    if (gLoraRadioTakenHook) gLoraRadioTakenHook();
}
LoraDiag gLoraDiag;

namespace {
// DevNonces (and JoinNonce) of the OTAA joins in NVS namespace "lorawan", key
// "nonces" - where the LoRaWAN_ESP32 library kept them up to 4.0.4, so an
// updated node continues its DevNonce sequence (LoRaWAN 1.0.4 / 1.1: the
// network server rejects a join with a DevNonce it has seen).
//
// The session (keys, counters) survives a planned restart only (settings
// saved, OTA, restart command: systemRestart() -> loraKeepSessionForRestart()):
// written to NVS right before it, read once at the next start and erased at
// once, so it is never used twice. A crash, watchdog reset or power loss
// leaves none: the node joins anew, as before. The copy is the one taken
// after the last uplink, so the frame counter it holds is current; RadioLib
// refuses it if it does not belong to the stored nonces (other keys / region).
constexpr const char* NONCE_NS    = "lorawan";
constexpr const char* NONCE_KEY   = "nonces";
constexpr const char* SESSION_KEY = "session";
uint8_t nonces[RADIOLIB_LORAWAN_NONCES_BUF_SIZE];
bool    noncesLoaded = false;   // NVS read once per boot
bool    noncesValid  = false;   // nonces[] holds a full buffer (from NVS or the last join)

// Session copy after the last uplink (loop task), written to NVS by
// systemRestart() from whichever task restarts.
uint8_t      session[RADIOLIB_LORAWAN_SESSION_BUF_SIZE];
bool         sessionValid = false;
portMUX_TYPE sessionMux   = portMUX_INITIALIZER_UNLOCKED;
bool         sessionTaken = false;   // NVS copy read (and erased) once per boot

// The session kept over the last planned restart, if any; erased from NVS.
bool sessionTake(uint8_t* out)
{
    if (sessionTaken) return false;
    sessionTaken = true;
    Preferences nvs;
    if (!nvs.begin(NONCE_NS, false)) return false;
    const bool ok = nvs.isKey(SESSION_KEY)
                 && nvs.getBytes(SESSION_KEY, out, RADIOLIB_LORAWAN_SESSION_BUF_SIZE) == RADIOLIB_LORAWAN_SESSION_BUF_SIZE;
    if (nvs.isKey(SESSION_KEY)) nvs.remove(SESSION_KEY);
    nvs.end();
    return ok;
}

void sessionCopy(bool valid)
{
    portENTER_CRITICAL(&sessionMux);
    if (valid && loRaNode) memcpy(session, loRaNode->getBufferSession(), sizeof(session));
    sessionValid = valid && loRaNode;
    portEXIT_CRITICAL(&sessionMux);
}

void noncesLoad()
{
    if (noncesLoaded) return;
    noncesLoaded = true;
    Preferences nvs;
    if (!nvs.begin(NONCE_NS, false)) return;
    noncesValid = nvs.getBytes(NONCE_KEY, nonces, sizeof(nonces)) == sizeof(nonces);
    // LoRaWAN_ESP32 also kept a copy of the region and keys here; they live in
    // the node's settings, so the copy goes.
    for (const char* k : { "band", "subBand", "joinEUI", "devEUI", "appKey", "nwkKey" })
        if (nvs.isKey(k)) nvs.remove(k);
    nvs.end();
}

static_assert(LORA_NONCES_DEV_NONCE == RADIOLIB_LORAWAN_NONCES_DEV_NONCE && LORA_NONCES_SIZE == RADIOLIB_LORAWAN_NONCES_BUF_SIZE,
              "lora_nonces.h: layout of RadioLib's nonces buffer");

// Before a join: the DevNonce one higher than the one the join will use, stored now (lora_nonces.h). A brownout between the
// request going out and the end of activateOTAA() then finds the next number in NVS instead of reusing the sent one.
void noncesStoreNext()
{
    uint8_t next[RADIOLIB_LORAWAN_NONCES_BUF_SIZE];
    if (!loRaNode || !loraNoncesBump(loRaNode->getBufferNonces(), next, sizeof(next))) return;
    Preferences nvs;
    const bool ok = nvs.begin(NONCE_NS, false) && nvs.putBytes(NONCE_KEY, next, sizeof(next)) == sizeof(next);
    nvs.end();
    if (!ok) { dbgSerial.println("LoRaWAN: failed to store the next DevNonce before the join."); return; }
    memcpy(nonces, next, sizeof(nonces));
    noncesValid = true;
}

// The LoRaWAN region (gCfg.region) as RadioLib's band; nullptr = not supported.
const LoRaWANBand_t* bandFor(const char* region)
{
    static const struct { const char* name; const LoRaWANBand_t* band; } BANDS[] = {
        { "EU868", &EU868 }, { "US915", &US915 }, { "AU915", &AU915 }, { "AS923", &AS923 },
        { "IN865", &IN865 }, { "KR920", &KR920 }, { "CN470", &CN470 },
    };
    for (const auto& b : BANDS)
        if (!strcmp(region, b.name)) return b.band;
    return nullptr;
}

bool radioInitialized = false;
bool attempted = false;
std::atomic<bool> joined{false};
// Join retry backoff: 1, 2, 4, ... 64 min (capped at 60 min) between failed
// attempts, back to 1 min after a successful join. Every attempt costs ~1.5 s
// airtime at SF12 and one DevNonce (65536 per device): a fixed 1-min retry
// during a network outage would exceed the join duty cycle LoRaWAN asks for
// and use up the nonces within about 45 days.
constexpr unsigned long RETRY_MIN_MS = 60000;
constexpr unsigned long RETRY_MAX_MS = 3600000;
Backoff joinRetry{RETRY_MIN_MS, RETRY_MAX_MS};
void joinFailed(int16_t code)
{
    joinRetry.fail(millis(), 2 * RETRY_MIN_MS);   // 2, 4, ... 60 min: the first wait after a failed join is 2 min
    ConnErr e;
    e.kind = connErrFromLora(code);
    if (e.kind == CE_NONE || e.kind == CE_OTHER) e.kind = CE_LORA_NO_JOIN;   // not activated: the join did not complete
    e.codeKind = CC_RADIOLIB;
    e.code = code;
    outReport(OUT_LORAWAN, false, code, connErrShort(e.kind), &e);
    char text[400];
    connErrSentence(e, LANG_EN, "LoRaWAN join", nullptr, text, sizeof(text));
    dbgSerial.printf("%s\n", text);
    dbgSerial.printf("LoRaWAN: measurements/WiFi continue, join retry in %lu min.\n", (unsigned long)(joinRetry.delayMs / 60000));
}
}

const LoRaWANBand_t* loraBandFor(const char* region) { return bandFor(region); }
uint32_t lwRegionDutyMsPerHour(const char* region) { const LoRaWANBand_t* b = bandFor(region); return b ? b->dutyCycle : 0; }

bool loraReady()
{
    return gCfg.loraEn && joined.load();
}

void loraPoll()
{
    if (!gCfg.loraEn || loraReady()) return;
    if (attempted && !joinRetry.due(millis())) return;
    if (!attempted && !joinRetry.armed) joinRetry.retryIn(0, RETRY_MIN_MS);   // from the second poll on: wait a minute after boot (as before)
    attempted = true;
    loraRadioTaken();   // join exchange: the transceiver leaves any other mode

    if (!radioInitialized) {
        int16_t state = radio.begin();
        radioInitialized = state == RADIOLIB_ERR_NONE;
        if (!radioInitialized) {
            dbgSerial.printf("Radio init failed (%d); measurements/WiFi continue, retry in 60 s.\n", state);
            joinRetry.retryIn(millis(), joinRetry.delayMs ? joinRetry.delayMs : RETRY_MIN_MS);
            return;
        }
    }
    const LoRaWANBand_t* band = bandFor(gCfg.region);
    if (!band) {
        dbgSerial.printf("LoRaWAN region %s not supported; measurements/WiFi continue, retry in 60 s.\n", gCfg.region);
        joinRetry.retryIn(millis(), joinRetry.delayMs ? joinRetry.delayMs : RETRY_MIN_MS);
        loraSleep();
        return;
    }
    noncesLoad();
    loRaNode = new LoRaWANNode(&radio, band);
    loRaNode->beginOTAA(gCfg.joinEui, gCfg.devEui, gCfg.appKey, gCfg.appKey);
    if (noncesValid && loRaNode->setBufferNonces(nonces) != RADIOLIB_ERR_NONE)
        dbgSerial.println("LoRaWAN: stored nonces belong to other keys / region, starting a new DevNonce sequence.");
    bool sessionRestored = false;
    {
        static uint8_t kept[RADIOLIB_LORAWAN_SESSION_BUF_SIZE];
        if (sessionTake(kept)) {
            if (loRaNode->setBufferSession(kept) == RADIOLIB_ERR_NONE) {
                sessionRestored = true;
                dbgSerial.println("LoRaWAN: session from before the restart restored, no join needed.");
            } else
                dbgSerial.println("LoRaWAN: session from before the restart not usable, joining.");
        }
    }
    if (!sessionRestored) noncesStoreNext();   // the join below uses a DevNonce: its successor goes to NVS first
    const int16_t act = loRaNode->activateOTAA();   // a restored session: no join, else an OTAA join
    // Joined or not, this attempt used a DevNonce: store what the library holds now (normally what is stored already).
    if (!loraSaveNonces())
        dbgSerial.println("LoRaWAN: failed to store the nonces.");
    joined.store(loRaNode && loRaNode->isActivated());
    if (!loraReady()) {
        delete loRaNode;
        loRaNode = nullptr;
        joinFailed(act);
    } else {
        // RadioLib leaves the regional duty-cycle limit off by default (EU868:
        // 1 %); with it on, sendReceive() refuses an uplink that would exceed
        // it (RADIOLIB_ERR_UPLINK_UNAVAILABLE, see sendLoRa() in main.cpp).
        loRaNode->setDutyCycle(true);
        sessionCopy(true);
        joinRetry.ok();
        joinRetry.retryIn(millis(), RETRY_MIN_MS);
        loraTimeJoined();   // DeviceTimeReq with the first uplink (unless NTP ... is fresh)
        dbgSerial.println(act == RADIOLIB_LORAWAN_SESSION_RESTORED
                          ? "LoRaWAN: session active again; uplinks resume at the next measurement cycle."
                          : "LoRaWAN joined; uplinks resume at the next measurement cycle.");
    }
    loraSleep();
}

void loraReconnect()
{
    joined.store(false);
    gLoraDiag.rejoins++;
    sessionCopy(false);
    if (loRaNode) {
        loRaNode->clearSession();
        if (!loraSaveNonces())
            dbgSerial.println("LoRaWAN: failed to store the nonces.");
    }
    delete loRaNode;
    loRaNode = nullptr;
    attempted = true;
    joinRetry.retryIn(millis(), joinRetry.delayMs ? joinRetry.delayMs : RETRY_MIN_MS);
    dbgSerial.println("LoRaWAN reconnect scheduled in 60 s; measurements/WiFi continue.");
}

void loraKeepSessionForRestart()
{
    static uint8_t buf[RADIOLIB_LORAWAN_SESSION_BUF_SIZE];
    portENTER_CRITICAL(&sessionMux);
    const bool valid = sessionValid;
    if (valid) memcpy(buf, session, sizeof(buf));
    portEXIT_CRITICAL(&sessionMux);
    if (!valid) return;
    Preferences nvs;
    if (!nvs.begin(NONCE_NS, false)) return;
    if (nvs.putBytes(SESSION_KEY, buf, sizeof(buf)) == sizeof(buf))
        dbgSerial.println("LoRaWAN: session kept for the restart.");
    nvs.end();
}

bool loraSaveNonces()
{
    if (!loRaNode) return false;
    if (loRaNode->isActivated()) sessionCopy(true);   // counters after this uplink
    const uint8_t* cur = loRaNode->getBufferNonces();
    if (noncesValid && !memcmp(cur, nonces, sizeof(nonces))) return true;   // unchanged: no flash write
    memcpy(nonces, cur, sizeof(nonces));
    noncesValid = true;
    Preferences nvs;
    if (!nvs.begin(NONCE_NS, false)) return false;
    const bool ok = nvs.putBytes(NONCE_KEY, nonces, sizeof(nonces)) == sizeof(nonces);
    nvs.end();
    return ok;
}

void loraSleep()
{
    loraRadioTaken();
    if (radioInitialized) radio.sleep();
}
