// Network sensors, device side (net_sensor.h): the hand-over of received
// values to the loop task, the MQTT topics and subscriptions. The REST poll
// runs in the upload task (wx_upload.cpp netRestService()).
//
// All writes to the sensor table happen in the loop task (like the radio's):
// the MQTT callback (loop task too) and the REST poll (upload task) hand their
// values over through a small box per slot; netLoop() stores them.
#include "net_json.h"
#include "board_table.h"
#include "config.h"
#include "units.h"
#include "value_meta.h"
#include "lsensors.h"
#include "globals.h"
#include "rf_sensors.h"
#include "value_read.h"
#include "serial_log.h"
#include "wifi_mqtt.h"
#include <Arduino.h>
#include <atomic>
#include <math.h>
#include <memory>
#include <mutex>
#include <vector>

volatile uint32_t gNetCfgGen = 0;

namespace {
std::mutex   cfgMutex;
std::mutex   boxMutex;                     // a leaf: a few memory copies (the values live in the PSRAM)
struct Box { VsValues v; bool has = false; bool hasMeta = false; NetPostMeta meta; std::unique_ptr<NetExtra> extra; };
Box         box[NET_SLOTS];                // guarded by boxMutex
std::vector<String> subscribed;            // loop task only (MQTT)
std::atomic<bool> offlineReq[NET_SLOTS];   // ESPHome <prefix>/status "offline": netLoop() clears the slot's values
unsigned long lastRestampMs = 0;           // ESPHome online: the last re-stamp of the slots' values (netLoop())
uint32_t    subscribedGen = 0;
bool        subscribedValid = false;
}

NetGuard::NetGuard()  { lockOrderEnter(LOCK_LEAF); cfgMutex.lock(); lockOrderTaken("network settings"); }
NetGuard::~NetGuard() { cfgMutex.unlock(); lockOrderLeave(LOCK_LEAF); }

void netPost(int slot, const VsValues& v, const NetPostMeta* meta, const NetExtra* extra)
{
    const bool extras = extra && extra->n;
    if (slot < 0 || slot >= NET_SLOTS || (!v.has && !extras)) return;
    lockOrderEnter(LOCK_LEAF);
    boxMutex.lock();
    Box& b = box[slot];   // a value not yet stored is overwritten by a newer one
    for (int f = 0; f < VF_COUNT; f++)
        if (v.has & (1u << f)) { b.v.v[f] = v.v[f]; b.v.has |= (uint16_t)(1u << f); }
    if (extras) {   // a newer value of a key replaces the older one, new keys are added (as far as they fit)
        if (!b.extra) b.extra.reset(new (std::nothrow) NetExtra());
        if (b.extra) {
            b.extra->dropped = extra->dropped;
            for (int i = 0; i < extra->n; i++) b.extra->add(extra->e[i].key, extra->e[i].v, extra->e[i].quantity);
        }
    }
    b.has = true;
    if (meta) { b.meta = *meta; b.hasMeta = true; }   // the newer uplink's time and signal
    boxMutex.unlock();
    lockOrderLeave(LOCK_LEAF);
}

namespace {
// The values of a JSON / plain slot arrive in the unit of their sender: the value's input unit (value metadata, the "Values" tab)
// takes it to metric once, here. The "Universal Weather Node" format is converted by its own unit fields (net_uwn.h).
void convertInputs(int slot, NetExtra& x)
{
    LogicalSensor e;
    if (!x.n || netFormatSelfDescribing(gCfg.net[slot].format) || !lsGetBySourceId(netSensorId(slot), e)) return;
    vmWithTable([&](const ValueMetaTable& t) {
        for (int i = 0; i < x.n; i++) {
            const int vi = vmFind(t, e.internalId, x.e[i].key);
            if (vi < 0 || !t.e[vi].inUnit || t.e[vi].quantity >= VQ_COUNT) continue;
            x.e[i].v = unitToMetric(VP_QUANTITIES[t.e[vi].quantity].kind, x.e[i].v, (UnitId)t.e[vi].inUnit);
        }
    });
}
}

void netLoop()
{
    for (int i = 0; i < NET_SLOTS; i++) {
        Box b;
        lockOrderEnter(LOCK_LEAF);
        boxMutex.lock();
        if (box[i].has) { b.v = box[i].v; b.has = true; b.hasMeta = box[i].hasMeta; b.meta = box[i].meta; b.extra = std::move(box[i].extra); box[i].v = VsValues(); box[i].has = false; box[i].hasMeta = false; }
        boxMutex.unlock();
        lockOrderLeave(LOCK_LEAF);
        if (!b.has) continue;
        const uint8_t type = gCfg.net[i].type;     // one byte each, no lock needed
        if (!netOn(gCfg.net[i])) continue;
        RfValues rv;
        const bool fixed = netToRfValues(b.v, rv);   // TTN's decoded uplink
        if (!fixed) rv = RfValues();
        if (b.extra) convertInputs(i, *b.extra);
        if (!fixed && !(b.extra && b.extra->n)) continue;
        if (!netApply(i, type, rv, b.hasMeta && b.meta.hasAt ? b.meta.atMs : millis(), b.hasMeta ? &b.meta : nullptr, b.extra.get()))
            gNetStatus[i].lastErr = NET_ERR_REFUSED;
    }
    // ESPHome (docs/network-sensors.md#esphome): the device's status topic says whether its values are current. Offline (its last
    // will): every value of the slot is no value from now on. Online with MQTT connected: the last value of each topic stays
    // current - ESPHome publishes a binary sensor (and a sensor whose value does not change) only on a change, retained - so
    // the slot's values are re-stamped; MQTT down or the device offline / unknown: they age as any other value.
    const unsigned long now = millis();
    const bool restamp = now - lastRestampMs >= 30000UL;
    if (restamp) lastRestampMs = now;
    const bool mqttUp = mqttIsConnected();
    for (int i = 0; i < NET_SLOTS; i++) {
        const bool off = offlineReq[i].exchange(false);
        const NetSlotCfg& c = gCfg.net[i];
        if (c.format != NET_FMT_ESPHOME || c.type != NET_MQTT || !netOn(c)) continue;
        const bool online = gNetStatus[i].avail == NET_AVAIL_ONLINE && mqttUp;
        if (!off && !(restamp && online)) continue;
        const uint32_t id = netSensorId(i);
        int slots[VP_PER_OWNER];
        const int n = vpOwnerSlots(id, slots, VP_PER_OWNER);
        for (int k = 0; k < n; k++) {
            VpSample sm;
            char key[VP_KEY_LEN];
            if (!vpRead(slots[k], sm) || !vpKeyOf(slots[k], key)) continue;
            if (off) { if (sm.has) vpPutNone(id, key, (uint32_t)now); }
            else if (sm.has) vpPut(id, key, sm.v, (uint32_t)now);   // the stored (corrected) number again, a new time stamp
        }
    }
}

// ---- "Test connection" (TTN) ----
namespace {
std::mutex                  testMutex;
std::unique_ptr<NetSlotCfg> testCfg;     // the request waiting for the upload task
NetTtnTest                  testResult;
}

bool netTtnTestStart(const NetSlotCfg& c)
{
    std::unique_ptr<NetSlotCfg> copy(new (std::nothrow) NetSlotCfg(c));
    std::lock_guard<std::mutex> g(testMutex);
    if (!copy || testResult.state == NET_TEST_RUNNING) return false;
    testCfg = std::move(copy);
    testResult = NetTtnTest();
    testResult.state = NET_TEST_RUNNING;
    return true;
}

bool netTtnTestTake(NetSlotCfg& c)
{
    std::lock_guard<std::mutex> g(testMutex);
    if (!testCfg) return false;
    c = *testCfg;
    testCfg.reset();
    return true;
}

void netTtnTestDone(const NetTtnTest& r)
{
    std::lock_guard<std::mutex> g(testMutex);
    testResult = r;
    testResult.state = NET_TEST_DONE;
}

NetTtnTest netTtnTestState()
{
    std::lock_guard<std::mutex> g(testMutex);
    return testResult;
}

bool netMqttWanted()
{
    for (int i = 0; i < NET_SLOTS; i++) if (gCfg.net[i].type == NET_MQTT) return true;
    return false;
}

bool netMqttMessage(const char* topic, const uint8_t* payload, unsigned int len)
{
    std::unique_ptr<NetExtra> extra;
    uint8_t err = NET_ERR_NO_VALUES;
    uint8_t pl = NET_PL_BAD;
    int slot;
    {
        NetGuard ng;   // parsed under the lock (no copy of the slot): the settings save waits a few ms at most
        char key[VP_KEY_LEN];
        uint8_t kind;
        slot = netMatchTopic(gCfg.net, topic, key, &kind);
        if (slot >= 0 && kind != NET_TK_MESSAGE) {   // plain / ESPHome: the payload is the number (or the device state), the topic its key
            float x;
            pl = netTopicPayload(kind, (const char*)payload, len, x);
            if (pl == NET_PL_VALUE || pl == NET_PL_NONE) {   // "nan": the value has no number now (NAN = no value, netApply())
                extra.reset(new (std::nothrow) NetExtra(1));
                if (extra && extra->add(key, pl == NET_PL_VALUE ? x : NAN)) err = NET_ERR_NONE;
            }
        } else if (slot >= 0) {
            pl = NET_PL_VALUE;
            extra.reset(new (std::nothrow) NetExtra());
            err = extra ? netParseJson(gCfg.net[slot], payload, len, *extra) : (uint8_t)NET_ERR_NO_VALUES;
        }
    }
    if (slot < 0) return false;
    NetSlotStatus& st = gNetStatus[slot];
    if (pl == NET_PL_ONLINE || pl == NET_PL_OFFLINE) {   // ESPHome <prefix>/status: no value, the device's state
        st.avail = pl == NET_PL_ONLINE ? NET_AVAIL_ONLINE : NET_AVAIL_OFFLINE;
        st.availMs = millis();
        if (pl == NET_PL_OFFLINE) offlineReq[slot] = true;   // the device is gone: its values are no values from now on
        return true;
    }
    if (pl == NET_PL_NONE) {   // ESPHome: a sensor without a state ("nan") - this value has none now (not the last one), no error
        if (err == NET_ERR_NONE) netPost(slot, VsValues(), nullptr, extra.get());
        return true;
    }
    st.lastErr = err;
    if (err == NET_ERR_NONE) { st.received++; st.lastOkMs = millis(); netPost(slot, VsValues(), nullptr, extra.get()); }
    else                     { st.failed++; dbgSerial.printf("Network sensor %d (MQTT %s): %s\n", slot + 1, topic, netErrKey(err)); }
    return true;
}

void netMqttService(bool connected, bool (*sub)(const char*), bool (*unsub)(const char*))
{
    if (connected) { subscribed.clear(); subscribedValid = false; }
    const uint32_t gen = gNetCfgGen;
    if (subscribedValid && subscribedGen == gen) return;
    std::vector<String> want;
    String status[NET_SLOTS];   // ESPHome: the <prefix>/status topic of the slot
    char t[NET_ADDR_LEN + 24];   // ESPHome: <prefix>/binary_sensor/+/state
    {
        NetGuard ng;
        for (int i = 0; i < NET_SLOTS; i++) {
            for (int n = 0; netTopicOf(gCfg.net[i], n, t, sizeof(t)); n++) want.push_back(String(t));
            if (gCfg.net[i].format == NET_FMT_ESPHOME && netTopicOf(gCfg.net[i], 2, t, sizeof(t))) status[i] = t;
        }
    }
    auto has = [](const std::vector<String>& l, const String& x) { for (const String& y : l) if (y == x) return true; return false; };
    // a device state of another topic is forgotten; a newly subscribed status topic brings the retained one again
    for (int i = 0; i < NET_SLOTS; i++) if (!status[i].length() || !has(subscribed, status[i])) gNetStatus[i].avail = NET_AVAIL_UNKNOWN;
    for (const String& o : subscribed) if (!has(want, o)) unsub(o.c_str());
    for (const String& w : want)
        if (!has(subscribed, w)) dbgSerial.printf("MQTT: network sensor topic '%s' %s\n", w.c_str(), sub(w.c_str()) ? "subscribed" : "NOT subscribed");
    subscribed = want;
    subscribedGen = gen;
    subscribedValid = true;
}
