#pragma once
// Host fake of the RadioLib parts the firmware's LoRaWAN code uses.
#include <Arduino.h>
#include <string.h>
constexpr int RADIOLIB_ERR_NONE=0;
constexpr int RADIOLIB_ERR_NONCES_DISCARDED=-1120;
constexpr int RADIOLIB_LORAWAN_NONCES_BUF_SIZE=8;
constexpr int RADIOLIB_LORAWAN_SESSION_BUF_SIZE=6;
constexpr int RADIOLIB_ERR_SESSION_DISCARDED=-1121;
constexpr int RADIOLIB_LORAWAN_SESSION_RESTORED=-1117, RADIOLIB_LORAWAN_NEW_SESSION=-1118;   // RadioLib TypeDef.h
extern int hostRadioResult,hostRadioBegins,hostJoinCalls,hostNodes,hostSleeps;
extern bool hostJoinOk;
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
// Nonces buffer: [0] band, [1..2] DevNonce of the last join (little endian).
struct LoRaWANNode {
    bool active=false;
    const LoRaWANBand_t* band;
    uint8_t buf[RADIOLIB_LORAWAN_NONCES_BUF_SIZE]={};
    LoRaWANNode(SX1262*, const LoRaWANBand_t* b, uint8_t=0):band(b) { ++hostNodes; buf[0]=(uint8_t)b->num; }
    ~LoRaWANNode() { --hostNodes; }
    int beginOTAA(uint64_t,uint64_t,const uint8_t*,const uint8_t*) { return RADIOLIB_ERR_NONE; }
    int setBufferNonces(const uint8_t* p) {
        if (p[0]!=buf[0]) return RADIOLIB_ERR_NONCES_DISCARDED;
        memcpy(buf,p,sizeof(buf)); return RADIOLIB_ERR_NONE;
    }
    uint8_t* getBufferNonces() { return buf; }
    // Session buffer: [0..1] DevNonce of its join (= the nonces' signature), [2..3] FCntUp.
    uint8_t sess[RADIOLIB_LORAWAN_SESSION_BUF_SIZE]={};
    bool restored=false;
    uint8_t* getBufferSession() { return sess; }
    int setBufferSession(const uint8_t* p) {
        if (p[0]!=buf[1] || p[1]!=buf[2]) return RADIOLIB_ERR_SESSION_DISCARDED;
        memcpy(sess,p,sizeof(sess)); restored=true; return RADIOLIB_ERR_NONE;
    }
    void uplink() { uint16_t f=(uint16_t)(sess[2]|sess[3]<<8); ++f; sess[2]=(uint8_t)f; sess[3]=(uint8_t)(f>>8); }
    int activateOTAA() {
        if (restored) { active=true; return RADIOLIB_LORAWAN_SESSION_RESTORED; }   // no join
        ++hostJoinCalls;
        uint16_t n=(uint16_t)(buf[1]|buf[2]<<8); ++n; buf[1]=(uint8_t)n; buf[2]=(uint8_t)(n>>8);
        if (n<=hostDevNonce) return -1116;   // reused DevNonce: the network ignores the join
        hostDevNonce=n;
        sess[0]=buf[1]; sess[1]=buf[2]; sess[2]=sess[3]=0;
        active=hostJoinOk; return active ? RADIOLIB_LORAWAN_NEW_SESSION : -1116;
    }
    bool isActivated() { return active; }
    void clearSession() { active=false; memset(sess,0,sizeof(sess)); }
    bool dutyCycle=false;
    void setDutyCycle(bool enable=true, unsigned long=0) { dutyCycle=enable; }
};
