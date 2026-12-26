#pragma once
// Host fake of the RadioLib parts the firmware's LoRaWAN code uses.
#include <Arduino.h>
#include <string.h>
constexpr int RADIOLIB_ERR_NONE=0;
constexpr int RADIOLIB_ERR_NONCES_DISCARDED=-1120;
// the real layout (LoRaWAN.h): [4] band plan, [7..8] DevNonce big endian, [12..13] signature
constexpr int RADIOLIB_LORAWAN_NONCES_BUF_SIZE=14, RADIOLIB_LORAWAN_NONCES_DEV_NONCE=7;
constexpr int RADIOLIB_LORAWAN_SESSION_BUF_SIZE=6;
constexpr int RADIOLIB_ERR_SESSION_DISCARDED=-1121;
constexpr int RADIOLIB_LORAWAN_SESSION_RESTORED=-1117, RADIOLIB_LORAWAN_NEW_SESSION=-1118;   // RadioLib TypeDef.h
extern int hostRadioResult,hostRadioBegins,hostJoinCalls,hostNodes,hostSleeps;
extern bool hostJoinOk;
extern void (*hostJoinHook)();   // called when activateOTAA() starts (a test looks at the NVS then)
extern uint16_t hostDevNonce;   // the fake network's view: the DevNonce the next join must exceed
struct SX1262 {
    int begin() { ++hostRadioBegins; return hostRadioResult; }
    void sleep() { ++hostSleeps; }
};
extern SX1262 radio;
// radio_board.h: the firmware's BoardSX1262 is this fake on the host
#define HOST_FAKE_RADIO
using BoardSX1262 = SX1262;
struct LoRaWANBand_t { int num; uint32_t dutyCycle; };
extern const LoRaWANBand_t EU868,US915,AU915,AS923,IN865,KR920,CN470;
// Nonces buffer: [4] band, [7..8] DevNonce of the last join and [12..13] the signature, low byte first (RadioLib's hton).
struct LoRaWANNode {
    bool active=false;
    const LoRaWANBand_t* band;
    uint8_t buf[RADIOLIB_LORAWAN_NONCES_BUF_SIZE]={};
    LoRaWANNode(SX1262*, const LoRaWANBand_t* b, uint8_t=0):band(b) { ++hostNodes; buf[4]=(uint8_t)b->num; }
    ~LoRaWANNode() { --hostNodes; }
    int beginOTAA(uint64_t,uint64_t,const uint8_t*,const uint8_t*) { return RADIOLIB_ERR_NONE; }
    int setBufferNonces(const uint8_t* p) {
        if (p[4]!=buf[4]) return RADIOLIB_ERR_NONCES_DISCARDED;
        memcpy(buf,p,sizeof(buf)); return RADIOLIB_ERR_NONE;
    }
    // like the real one: the signature (XOR of the 16-bit words) is made when the buffer is handed out
    uint8_t* getBufferNonces() {
        uint16_t c=0; for (int i=0;i<RADIOLIB_LORAWAN_NONCES_BUF_SIZE-2;i+=2) c^=(uint16_t)(buf[i]<<8|buf[i+1]);
        buf[RADIOLIB_LORAWAN_NONCES_BUF_SIZE-2]=(uint8_t)c; buf[RADIOLIB_LORAWAN_NONCES_BUF_SIZE-1]=(uint8_t)(c>>8);
        return buf;
    }
    // Session buffer: [0..1] DevNonce of its join (= the nonces' signature), [2..3] FCntUp.
    uint8_t sess[RADIOLIB_LORAWAN_SESSION_BUF_SIZE]={};
    bool restored=false;
    uint8_t* getBufferSession() { return sess; }
    int setBufferSession(const uint8_t* p) {
        if (p[0]!=buf[7] || p[1]!=buf[8]) return RADIOLIB_ERR_SESSION_DISCARDED;
        memcpy(sess,p,sizeof(sess)); restored=true; return RADIOLIB_ERR_NONE;
    }
    void uplink() { uint16_t f=(uint16_t)(sess[2]|sess[3]<<8); ++f; sess[2]=(uint8_t)f; sess[3]=(uint8_t)(f>>8); }
    int activateOTAA() {
        if (hostJoinHook) hostJoinHook();
        if (restored) { active=true; return RADIOLIB_LORAWAN_SESSION_RESTORED; }   // no join
        ++hostJoinCalls;
        uint16_t n=(uint16_t)(buf[7]|buf[8]<<8); ++n; buf[7]=(uint8_t)n; buf[8]=(uint8_t)(n>>8);
        if (n<=hostDevNonce) return -1116;   // reused DevNonce: the network ignores the join
        hostDevNonce=n;
        sess[0]=buf[7]; sess[1]=buf[8]; sess[2]=sess[3]=0;
        active=hostJoinOk; return active ? RADIOLIB_LORAWAN_NEW_SESSION : -1116;
    }
    bool isActivated() { return active; }
    void clearSession() { active=false; memset(sess,0,sizeof(sess)); }
    bool dutyCycle=false;
    void setDutyCycle(bool enable=true, unsigned long=0) { dutyCycle=enable; }
};
