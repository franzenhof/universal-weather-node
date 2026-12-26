// The start after a planned restart: the session kept by
// loraKeepSessionForRestart() is used once instead of a join (TODO 21).
#include "lora_transport.h"
#include "globals.h"
#include "Preferences.h"
#include <cassert>
#include <cstring>

void loraTimeJoined() {}

int main()
{
    HostNvs& nvs=hostNvs();
    Preferences p;
    const uint8_t nonces[RADIOLIB_LORAWAN_NONCES_BUF_SIZE]={0,0,0,0,0,0,0,7,0};   // DevNonce 7 at [7..8], low byte first
    const uint8_t sess[RADIOLIB_LORAWAN_SESSION_BUF_SIZE]={7,0,2,0};   // DevNonce 7 (as the nonces, low byte first), FCntUp 2
    p.putBytes("nonces",nonces,sizeof(nonces));
    p.putBytes("session",sess,sizeof(sess));
    hostDevNonce=7;
    gCfg.loraEn=1;
    loraPoll();
    assert(loraReady() && hostJoinCalls==0);       // restored, no join
    assert(!nvs.blobs.count("session"));           // used once: erased at once
    assert(loRaNode->getBufferSession()[2]==2);    // the frame counter goes on
    // the session drops: the next attempt joins (nothing kept any more)
    loraReconnect();
    loraKeepSessionForRestart();
    assert(!nvs.blobs.count("session"));           // nothing valid to keep
}
