#include "lora_transport.h"
#include "globals.h"
#include <cassert>
#include <climits>
#include <cstring>
#include "Preferences.h"

// time_sync.cpp is not built here
static int joinedCalls = 0;
void loraTimeJoined() { joinedCalls++; }

int main()
{
    // nonces stored by 4.0.0-4.0.4 (LoRaWAN_ESP32, same NVS place) with the
    // library's copy of the keys: the DevNonce sequence goes on from 5
    HostNvs& nvs=hostNvs();
    const uint8_t old[RADIOLIB_LORAWAN_NONCES_BUF_SIZE]={0,0,0,0,0,0,0,5,0};   // DevNonce 5 at [7..8], low byte first
    Preferences p;p.putBytes("nonces",old,sizeof(old));p.putBytes("appKey",old,1);p.putBytes("devEUI",old,1);
    nvs.writes=0;
    hostDevNonce=5;
    gCfg.loraEn=0;loraPoll();
    assert(hostRadioBegins==0);
    static int noncesInNvsAtJoin=-1;
    hostJoinHook=[]{ noncesInNvsAtJoin=hostNvs().blobs["nonces"][7]; };   // what NVS holds when activateOTAA() starts
    gCfg.loraEn=1;hostRadioResult=-1;loraPoll();
    assert(hostRadioBegins==1 && !loraReady() && hostJoinCalls==0);
    loraPoll();assert(hostRadioBegins==1);
    hostNow+=60000;hostRadioResult=0;strcpy(gCfg.region,"RU864");loraPoll();   // not a RadioLib band (stored by hand)
    assert(hostRadioBegins==2 && hostJoinCalls==0);
    hostNow+=60000;strcpy(gCfg.region,"EU868");loraPoll();
    assert(hostJoinCalls==1 && !loraReady() && hostNodes==0);
    assert(noncesInNvsAtJoin==6);   // the library held 5 (the join's DevNonce): the successor 6 was already in NVS when activateOTAA() started
    // the failed attempt used DevNonce 6 and stored it; the keys' copy is gone
    assert(hostDevNonce==6 && nvs.writes==1 && nvs.blobs["nonces"][7]==6 && !nvs.blobs.count("appKey") && !nvs.blobs.count("devEUI"));
    // failed joins back off: next attempt after 2, then 4 min
    hostNow+=60000;loraPoll();assert(hostJoinCalls==1);
    hostNow+=60000;loraPoll();assert(hostJoinCalls==2 && hostNodes==0);
    hostNow+=4*60000-1;loraPoll();assert(hostJoinCalls==2);
    hostNow++;loraPoll();assert(hostJoinCalls==3 && hostNodes==0);
    assert(nvs.writes==3 && nvs.blobs["nonces"][7]==8);   // every attempt's DevNonce is stored
    hostJoinOk=true;hostNow+=8*60000;loraPoll();
    assert(loraReady() && hostNodes==1);
    assert(loRaNode->dutyCycle);   // regional duty-cycle limit enforced after the join
    int calls=hostJoinCalls;hostNow+=60000;loraPoll();
    assert(hostJoinCalls==calls);
    hostNow=ULONG_MAX-30000;loraReconnect();
    int writes=nvs.writes;
    assert(!loraReady() && hostNodes==0);
    assert(nvs.writes==writes);   // dropping the session leaves the nonces unchanged: no flash write
    hostNow+=59999;loraPoll();assert(hostNodes==0);
    hostNow++;loraPoll();assert(loraReady());
    loraReconnect();assert(hostNodes==0);
    // a long outage: the retry interval doubles and is capped at 60 min
    hostJoinOk=false;
    unsigned long wait=60000;
    for(int i=0;i<8;i++) {
        int before=hostJoinCalls;
        hostNow+=wait-1;loraPoll();assert(hostJoinCalls==before);
        hostNow++;loraPoll();assert(hostJoinCalls==before+1 && !loraReady());
        wait = wait*2 > 3600000UL ? 3600000UL : wait*2;
    }
    assert(wait==3600000UL);
    // success resets the interval: after the next reconnect a retry follows in 60 s
    hostJoinOk=true;hostNow+=wait;loraPoll();assert(loraReady());
    loraReconnect();hostJoinOk=false;
    hostNow+=60000;loraPoll();assert(!loraReady());
    int c=hostJoinCalls;hostNow+=120000;loraPoll();assert(hostJoinCalls==c+1);

    // ---- session over a planned restart (TODO 21) ----
    hostJoinOk=true;hostNow+=wait;loraPoll();assert(loraReady());
    loRaNode->uplink();loRaNode->uplink();loraSaveNonces();   // FCntUp 2 after two uplinks
    assert(!nvs.blobs.count("session"));
    loraKeepSessionForRestart();
    assert(nvs.blobs.count("session") && nvs.blobs["session"][2]==2);
}
