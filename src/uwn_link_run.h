#pragma once
// UWN-Link on the device (uwn_link.h for the frame and the rules; docs/uwn-link.md): the far node's transmit, the home node's
// receive windows and packet handling, the two counters in flash. Everything here runs in the loop task, except the status
// snapshots (web task) and the re-pair request (web task).
#include "uwn_link.h"
#include "rf_plan.h"
#include <stddef.h>
#include <stdint.h>

// AES-128-CCM by mbedtls (the interface of uwn_link.h).
bool ulCcmMbed(bool encrypt, const uint8_t key[UL_KEY_LEN], const uint8_t nonce[UL_NONCE_LEN], const uint8_t* aad, size_t aadLen,
               const uint8_t* in, size_t len, uint8_t* out, uint8_t tag[UL_MIC_LEN]);
// The check of the cipher against a frame made by another implementation (node's crypto, test/uwn_link_vector.test.js): one line in the log.
bool ulSelfTest();

uint32_t ulOwnLinkId();    // this node's link ID (from the MAC), what the far node puts in its frames
int      ulMaxPowerDbm();  // the most this board radiates (SX1262 at its maximum plus the front end's gain)
int      ulPowerOutDbm(int wantedDbm);   // what the board really radiates for a wanted power

extern VsBandLedger gUlBand;   // the airtime of 869.4-869.65 MHz in the last hour (360 s allowed); apart from the 868 MHz band's ledger

// ---- far node ----
// Switched on, a valid key, not in Davis mode.
bool ulTxActive();
// Sends one packet of this payload (the binary payload, payload.h). true = handled (sent, or skipped for good: airtime budget,
// an update running); false = try again at the next cycle (the radio was busy, flash refused the counter). Loop task.
bool ulTxSend(const uint8_t* payload, size_t len);
void ulTxNoteSkippedLate(uint32_t n);   // slots given up (uwn_link.h: ulTxSlot), counted for the status
struct UlTxStatus {
    bool     active = false;         // ulTxActive()
    bool     usedUp = false;         // the frame counter reached its limit: nothing is sent until a new key is set
    uint32_t linkId = 0;
    uint32_t counter = 0;            // the last one used
    uint32_t sent = 0, skippedBudget = 0, skippedBusy = 0, skippedLate = 0, failed = 0;
    uint32_t lastSentMs = 0;         // millis(), 0 = none yet
    int16_t  lastError = 0;          // RadioLib code of the last failure
    uint32_t lastLen = 0, lastAirMs = 0;   // the last packet: payload bytes, airtime
    uint32_t airLastHourMs = 0;      // of the 360 s an hour
};
UlTxStatus ulTxStatus();

// ---- home node ----
// Every network-sensor slot of type UWN-Link (up to NET_SLOTS) is one far node: its own link ID (or the first unknown one), key, counter and
// window state; the spreading factor is shared (one radio setting: the first link slot's).
enum UlRxStep : uint8_t { UL_RX_IDLE = 0, UL_RX_BUSY, UL_RX_CLOSED };
// Every pass of rfSensorsLoop(): IDLE = the FSK receiver goes on; BUSY = a window is open, the link owns the radio; CLOSED = a
// window just ended, the FSK receiver has to be set up again. The link listens in a predicted window and else whenever no wireless
// sensor's packet is due (sensorDue(fromMs, lenMs)) and no FSK slot runs (uwn_link.h: ulFreeListenMs; fskSlotMs = one rotation of
// the FSK phases). fskActive false: no FSK reception at all, the link listens all the time.
// sensors: what the FSK receiver expects (UlFskInput: expected / locked / recentUnlocked; the rest is filled here) - decides the FSK search's share.
UlRxStep ulRxStep(uint32_t nowMs, bool (*sensorDue)(uint32_t fromMs, uint32_t lenMs), bool fskActive, uint32_t fskSlotMs, int expected = 0, int locked = 0, int recentUnlocked = 0);
void     ulRxAbandon();                 // the radio was taken by another user: no window is open any more
void     ulRxPlanUses(RpUse* out, int& n, int cap, uint32_t nowMs, uint32_t horizonMs);   // the predicted windows as RP_RX uses
void     ulRxRepairRequest(int slot);   // "accept the sender's next counter" of this network-sensor slot (web task)
void     ulFlush();                     // the counters to flash if changed (storesFlushAll())
struct UlRxStatus {
    bool     configured = false;        // a UWN-Link network sensor is on
    int      slot = -1;
    bool     keyOk = false, radioOk = false, davis = false;
    int      sf = 0;
    bool     paired = false, learning = false;   // an ID is known / the first sender heard will be taken
    uint32_t linkId = 0;
    bool     locked = false;            // the interval is learned: windows follow the prediction
    uint32_t periodMs = 0;
    uint32_t widenMs = 0;               // the predicted window is this much wider than the base on each side
    int      fskSharePercent = 10;      // the FSK search's share of the free time now (uwn_link.h: ulFskPlan)
    uint8_t  fskMode = 0;               // UlFskMode
    int      sharePercent = -1;         // share of the radio's time on the link in the last 10 min (-1 = not shared / no data)
    uint32_t last = 0;                  // the last accepted counter
    uint32_t accepted = 0, lost = 0, restarts = 0, replays = 0, badMic = 0, otherId = 0;   // otherId: frames of a link ID no slot knows (all slots)
    uint32_t lastPacketMs = 0;          // millis(), 0 = none since the start
    int      rssi = 0;
    float    snr = 0;
    uint32_t windows = 0;               // opened since the start
};
UlRxStatus ulRxStatus(int slot);   // a network-sensor slot (configured = false when it is no UWN-Link)
