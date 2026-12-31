// Alarm rules: device part (see alarms.h, docs/alarms.md).
#include "lock_diag.h"
#include "alarms.h"
#include "rf_table.h"
#include "storage_blob.h"
#include "alarm_queue.h"
#include "psram_json.h"
#include "lsensors.h"
#include "value_meta.h"
#include "value_read.h"
#include "notify.h"
#include "tls_gate.h"
#include "backoff.h"
#include "http_ok.h"
#include "ph_live.h"
#include "out_fields_run.h"
#include "computed.h"
#include "station_table.h"
#include "view_meta.h"
#include "out_status.h"
#include "globals.h"
#include "i18n.h"
#include "rf_sensors.h"
#include "sources.h"
#include "time_sync.h"
#include "serial_log.h"
#include "storage_layout.h"
#include "storage_write.h"
#include "config_oldkeys.h"
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <math.h>
#include <memory>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {
AlarmRule         rules[ALARM_RULES];
AlarmState        states[ALARM_RULES];
AlarmChannels     channels;
SemaphoreHandle_t mtx = xSemaphoreCreateMutex();
unsigned long     lastPollMs = 0;
constexpr unsigned long POLL_MS = 30000UL;

// ---- notification queue (alarm events / tests -> upload task) ----
struct QMsg {
    uint8_t  rule;            // 0..ALARM_RULES-1, 0xFF = test
    uint8_t  event;           // AlarmEvent
    uint8_t  mask;            // channels still to send (AC_*, never AC_MQTT)
    uint8_t  priority;
    uint8_t  attempts;
    char     title[24];
    char     text[200];
    char     value[16], threshold[16], unit[8];
    // the rule's logical sensor at the time of the event ({sensor}; the
    // sender reads no rule, which the web task may edit meanwhile)
    char     sensorInternalId[sizeof(AlarmRule::statusIid)];
};
constexpr int QLEN = 6;
AlarmQueue<QMsg, QLEN> queue;   // under mtx
Backoff retry{15000, 300000};   // upload task only: 15 s after a failed send, doubling to 5 min (a memory wait: 10 s first)

// ---- MQTT events (<prefix>/alarm) ----
struct MEvent { uint8_t rule, event; char value[16]; };
MEvent        mq[4];
int           mqCount = 0;
uint16_t      mqttDirty = 0xFFFF;   // rules whose retained state is to be (re)published
volatile bool configChanged = false;

uint8_t lang() { const int l = uiLangToLang(gCfg.uiLang); return l >= 0 ? (uint8_t)l : (uint8_t)LANG_EN; }

// AS_STATUS: the state of a logical sensor (silent for, battery, reception, leak)
bool statusValue(const AlarmRule& r, float& v)
{
    LogicalSensor e;   // the logical sensor's current radio ID (lsensors.h; copied under its lock)
    const uint32_t rid = lsGetByInternalId(r.statusIid, e) ? e.sourceId : 0;
    RfBox sBox; RfSensorReading& s = *sBox;
    int i = -1;
    if (rid && rfReadById(rid, s, &i)) {
        const unsigned long age = millis() - s.lastMs;
        if (r.status == AST_SILENT_MIN) { v = (s.staleMask & RF_VAL_ANY) ? 1e6f : age / 60000.0f; return true; }
        const bool alive = !(s.staleMask & RF_VAL_ANY) && age <= rfFreshMs(s);
        switch (r.status) {
            case AST_LEAK:  v = s.leak ? 1 : 0; return s.hasLeak && alive;
            // shared with the WeeWX status fields (out_fields_run.h); unknown reception (no interval yet, silent) never raises or clears
            case AST_BATTERY_LOW: return ofSensorState(r.statusIid, OSS_BATTERY_LOW, v);
            case AST_RECEPTION_PCT: return ofSensorState(r.statusIid, OSS_RECEPTION_PCT, v);
            default: return false;
        }
    }
    // not in the table: "silent" is the only state that still means something
    if (r.status == AST_SILENT_MIN) { v = 1e6f; return true; }
    return false;
}

bool ruleValue(const AlarmRule& r, PhLive& l, float& v)
{
    switch (r.src) {
        case AS_FROST: case AS_FOG: case AS_SULTRY: {
            if (!l.d.warnValid) return false;
            const uint8_t bit = r.src == AS_FROST ? WARN_FROST : r.src == AS_FOG ? WARN_FOG : WARN_SULTRY;
            v = (l.d.warnings & bit) ? 1.0f : 0.0f;
            return true;
        }
        case AS_STATUS: return rfTableOn() && statusValue(r, v);
        case AS_VALUE:  return ofReadValueRef(r.ref, &l, v);   // station row or any value of the sensor list: the one reader, its own freshness rules
        default: return false;
    }
}

// The internal ID of the sensor a rule is about ({sensor}): the status' sensor, or the sensor of a value reference.
void ruleSensor(const AlarmRule& r, char* out, size_t len)
{
    out[0] = '\0';
    if (r.src == AS_STATUS) strlcpy(out, r.statusIid, len);
    else if (r.src == AS_VALUE && r.ref[0] == '@' && len > LS_INTERNAL_ID_LEN) { memcpy(out, r.ref + 1, LS_INTERNAL_ID_LEN); out[LS_INTERNAL_ID_LEN] = '\0'; }
}

} // namespace

// What an AS_VALUE rule's value measures now (the unit follows the value's meaning, Settings -> Values).
uint8_t alarmRefQuantity(const char* ref)
{
    if (!strncmp(ref, "station.", 8)) {
        const CompStationValue* sv = compStationFind(ref + 8);
        if (sv) return (uint8_t)sv->quantity;
        const StRef sr = stRefParse(ref + 8);   // a view of a base row: the result of the view's rule
        if (sr.ok && sr.view != VW_NONE && sr.base >= 0) return viewResultQuantity(sr.view, (uint8_t)COMP_STATION[sr.base].quantity);
        return alarmStationQuantity(ref + 8);
    }
    char iid[LS_INTERNAL_ID_LEN + 1];
    if (ref[0] != '@' || strlen(ref) < 1 + LS_INTERNAL_ID_LEN + 2) return VQ_NUMBER;
    memcpy(iid, ref + 1, LS_INTERNAL_ID_LEN); iid[LS_INTERNAL_ID_LEN] = '\0';
    char key[VP_KEY_LEN];
    strlcpy(key, ref + 2 + LS_INTERNAL_ID_LEN, sizeof key);
    char* dot = strchr(key, '.');
    if (dot) *dot = '\0';
    LogicalSensor e;
    return lsGetByInternalId(iid, e) ? vmQuantity(e.internalId, key) : (uint8_t)VQ_NUMBER;
}

namespace {

// placeholders of a message: the rule's own plus the live values. The
// rendering task's own buffer for {sensor} (enqueue: loop / web task, the
// webhook: upload task).
struct MsgCtx { const QMsg* m; PhLive* live; char sensorLabel[LS_DISPLAY_NAME_MAX + 1]; };
bool msgLookup(const char* n, PhValue& o, void* ctx)
{
    MsgCtx& c = *static_cast<MsgCtx*>(ctx);
    auto txt = [&o](const char* s) { o.kind = PK_TEXT; o.text = s; return true; };
    if (!strcmp(n, "name"))      return txt(c.m->title);
    if (!strcmp(n, "value"))     return txt(c.m->value);
    if (!strcmp(n, "unit"))      return txt(c.m->unit);
    if (!strcmp(n, "threshold")) return txt(c.m->threshold);
    if (!strcmp(n, "message"))   return txt(c.m->text);
    if (!strcmp(n, "state"))     return txt(c.m->rule == 0xFF ? "test" : c.m->event == AE_CLEAR ? "cleared" : "raised");
    if (!strcmp(n, "priority"))  { o.kind = PK_PLAIN; o.v = c.m->priority; return true; }
    if (!strcmp(n, "rule"))      { if (c.m->rule == 0xFF) return false; o.kind = PK_PLAIN; o.v = c.m->rule + 1; return true; }
    if (!strcmp(n, "time"))      return phLiveLookup("time_local", o, c.live);
    if (!strcmp(n, "sensor")) {
        if (!c.m->sensorInternalId[0]) return false;   // not a wireless-sensor rule, or the test
        // the logical sensor's name, else its custom ID (A5c D7)
        LogicalSensor e;
        if (!lsGetByInternalId(c.m->sensorInternalId, e)) return false;
        snprintf(c.sensorLabel, sizeof(c.sensorLabel), "%s", e.displayName[0] ? e.displayName : e.customId);
        return txt(c.sensorLabel);
    }
    return phLiveLookup(n, o, c.live);
}

// caller holds mtx
// hasValue false: an all-clear because the value is gone (alarms.h ALARM_NO_VALUE_CLEAR_SEC): the message says "no value" instead of a number
void enqueue(uint8_t rule, AlarmEvent ev, const AlarmRule* r, float value, bool hasValue, PhLive& live)
{
    // the channels this queue sends (MQTT goes its own way: mq[]); none = nothing
    // queued - and no pending message dropped for it
    const uint8_t mask = r ? (uint8_t)(r->channels & ~(1 << AC_MQTT)) : (uint8_t)(1 << (int)value);   // test: value = channel
    if (!mask) return;
    bool dropped = false;
    QMsg& m = queue.push(dropped);
    if (dropped) dbgSerial.println("Alarms: queue full, oldest message dropped.");
    m.rule = rule; m.event = ev; m.attempts = 0; m.mask = mask;
    if (r) {
        const PhKind k = alarmKind(*r);
        m.priority = r->priority;
        ruleSensor(*r, m.sensorInternalId, sizeof(m.sensorInternalId));
        strlcpy(m.title, r->name[0] ? r->name : alarmSrcKey(r->src), sizeof(m.title));
        const int dec = r->src == AS_VALUE && r->valueQuantity < VQ_COUNT ? (k == PK_PLAIN ? VP_QUANTITIES[r->valueQuantity].decimals : 1)
                        : k == PK_PLAIN ? 0 : 1;
        snprintf(m.value, sizeof(m.value), "%.*f", dec, (double)alarmToDisplay(k, value, gCfg));
        snprintf(m.threshold, sizeof(m.threshold), "%.*f", dec,
                 (double)alarmToDisplay(k, ev == AE_CLEAR ? r->clear : r->raise, gCfg));
        strlcpy(m.unit, alarmUnit(*r, gCfg), sizeof(m.unit));
        if (!hasValue) { strlcpy(m.value, TL(lang(), T_al_value_none), sizeof(m.value)); m.unit[0] = '\0'; }
        const char* tpl = ev == AE_CLEAR ? (r->clearMsg[0] ? r->clearMsg : TL(lang(), hasValue ? T_al_msg_clear : T_al_msg_clear_novalue))
                                         : (r->msg[0] ? r->msg : TL(lang(), T_al_msg_raise));
        MsgCtx c{ &m, &live, "" };
        phRender(tpl, m.text, sizeof(m.text), PE_NONE, msgLookup, &c);
    } else {   // test
        m.priority = 3;
        strlcpy(m.title, gCfg.deviceName[0] ? gCfg.deviceName : "Weather node", sizeof(m.title));
        MsgCtx c{ &m, &live, "" };
        phRender(TL(lang(), T_al_msg_test), m.text, sizeof(m.text), PE_NONE, msgLookup, &c);
    }
}

// load(): true = the rules came from the 4.0.x blob "rules" (alarmsSetup() saves them as "alarms4": the old key can go)
bool fromOld = false;

void load()
{
    Preferences prefs;
    if (!prefs.begin("alarms", true, "cfgdata")) return;   // never written
    {
        // "alarms4" (references); else the 4.0.x blob "rules" (converted, saved as "alarms4" by alarmsSetup(), then removed)
        const bool haveNew = prefs.isKey("alarms4");
        BlobRaw r(prefs, haveNew ? "alarms4" : "rules", ALARM_BLOB_READ_MAX);   // ~3 KB, only at start
        if (r.ok()) {
            bool conv = false;
            const bool decoded = alarmsDecode(r.data(), r.size(), rules, &conv);
            if (decoded && conv) dbgSerial.println("Alarms: rules converted to value references.");
            fromOld = decoded && !haveNew;
        }
    }
    // [version][AlarmChannels] (storage_layout.h)
    // the stored blob (also longer than today's: an older layout for the hook) + the migration scratch, only at start
    static_assert(1 + sizeof(AlarmChannels) <= STORED_BLOB_READ_MAX, "alarm channels beyond the loaders' read ceiling");
    BlobLoad chan(prefs, "chan", SF_ALARM_CHANNELS, STORED_ALARM_CHANNELS_VERSION, sizeof(AlarmChannels), sizeof(AlarmChannels));
    if (chan.ok()) {
        memcpy(&channels, chan.payload(), sizeof(channels));
        const AlarmChannels& c = channels;
        // never trust stored strings
        channels.ntfyUrl[sizeof(c.ntfyUrl) - 1] = channels.ntfyTopic[sizeof(c.ntfyTopic) - 1] = '\0';
        channels.ntfyToken[sizeof(c.ntfyToken) - 1] = channels.ntfyTags[sizeof(c.ntfyTags) - 1] = '\0';
        channels.poToken[sizeof(c.poToken) - 1] = channels.poUser[sizeof(c.poUser) - 1] = '\0';
        channels.tgToken[sizeof(c.tgToken) - 1] = channels.tgChat[sizeof(c.tgChat) - 1] = '\0';
        channels.whUrl[sizeof(c.whUrl) - 1] = channels.whBody[sizeof(c.whBody) - 1] = '\0';
    }
    prefs.end();
}
} // namespace

void alarmsSetup()   { alarmsLock(); load(); if (fromOld) alarmsSave(); alarmsUnlock(); }
void alarmsLock()    { lockOrderEnter(LOCK_ALARMS); lockTake(mtx, "alarms"); }
void alarmsUnlock()  { xSemaphoreGive(mtx); lockOrderLeave(LOCK_ALARMS); }
AlarmRule* alarmsRules()          { return rules; }
AlarmChannels& alarmsChannels()   { return channels; }
void alarmsResetState(int i)      { if (i >= 0 && i < ALARM_RULES) { states[i] = AlarmState(); mqttDirty |= 1 << i; } }

void alarmsSave()
{
    uint8_t* blob = (uint8_t*)malloc(ALARM_BLOB_SIZE);   // ~2 KB while saving
    if (!blob) { dbgSerial.println("Alarms: no memory to save."); return; }
    alarmsEncode(rules, blob);
    bool ok;
    {
        StorageWrite w("alarms");   // storage_write.h: refused once a reset sealed the storage
        if (!w.ok()) { free(blob); return; }
        Preferences& prefs = w.prefs();
        ok = blobSave(prefs, "alarms4", blob, ALARM_BLOB_SIZE);   // the guard of the old "rules" (config_oldkeys.h)
        free(blob);
        uint8_t* chanBlob = (uint8_t*)malloc(1 + sizeof(channels));
        if (chanBlob) {
            chanBlob[0] = STORED_ALARM_CHANNELS_VERSION;   // storage_layout.h
            memcpy(chanBlob + 1, &channels, sizeof(channels));
            ok &= blobSave(prefs, "chan", chanBlob, 1 + sizeof(channels));
            free(chanBlob);
        } else ok = false;
    }
    if (!ok) dbgSerial.println("Alarms: NVS write failed.");
    else cmOldKeysCommit();   // "alarms4" stored: the 4.0.x "rules" goes (config_oldkeys.h)
    mqttDirty = 0xFFFF;
    configChanged = true;
}

void alarmChannelsConfigured(bool* c)
{
    alarmsLock();
    c[0] = channels.ntfyTopic[0] != 0;
    c[1] = channels.poToken[0] && channels.poUser[0];
    c[2] = channels.tgToken[0] && channels.tgChat[0];
    c[3] = channels.whUrl[0] != 0;
    alarmsUnlock();
}

bool alarmsConfigChanged() { const bool c = configChanged; configChanged = false; return c; }

void alarmsSnapshot(AlarmRule* r, AlarmState* s)
{
    alarmsLock();
    if (r) memcpy(r, rules, sizeof(rules));
    if (s) memcpy(s, states, sizeof(states));
    alarmsUnlock();
}

bool alarmsSetEnabledMask(uint16_t mask)
{
    if (mask >> ALARM_RULES) return false;
    alarmsLock();
    for (int i = 0; i < ALARM_RULES; i++) rules[i].enabled = (mask >> i) & 1;
    alarmsSave();
    alarmsUnlock();
    return true;
}

void alarmsPollSoon() { lastPollMs = 0; }

void alarmsPoll()
{
    if (lastPollMs && millis() - lastPollMs < POLL_MS) return;
    lastPollMs = millis();
    static PhLive live;   // ~200 bytes, not on the loop task's stack
    phLiveInit(live, nullptr);
    const uint32_t now = alarmClockSec();
    alarmsLock();
    for (int i = 0; i < ALARM_RULES; i++) {
        AlarmRule& r = rules[i];
        if (r.src == AS_VALUE) r.valueQuantity = alarmRefQuantity(r.ref);   // the unit follows the value's meaning (Settings -> Values)
        float v = 0.0f;
        const bool valid = r.src != AS_OFF && r.enabled && ruleValue(r, live, v);
        const AlarmEvent ev = alarmStep(r, states[i], valid, v, now);
        if (ev == AE_NONE) continue;
        dbgSerial.printf("Alarm %d '%s': %s\n", i + 1, r.name, ev == AE_CLEAR ? "cleared" : ev == AE_RAISE ? "raised" : "repeat");
        mqttDirty |= 1 << i;
        if (r.channels & (1 << AC_MQTT) && mqCount < 4) {
            MEvent& e = mq[mqCount++];
            e.rule = (uint8_t)i; e.event = ev;
            if (valid) snprintf(e.value, sizeof(e.value), "%.2f", (double)alarmToDisplay(alarmKind(r), v, gCfg));
            else e.value[0] = '\0';   // an all-clear because the value is gone: "value": null, not a made-up 0
        }
        if (ev == AE_CLEAR && (!r.allClear || r.src == AS_OFF || !r.enabled)) continue;
        enqueue((uint8_t)i, ev, &r, v, valid, live);
    }
    alarmsUnlock();
}

bool alarmsTest(uint8_t ch)
{
    if (ch >= AC_COUNT) return false;
    static PhLive live;
    phLiveInit(live, nullptr);
    alarmsLock();
    if (ch == AC_MQTT) {
        if (mqCount < 4) { MEvent& e = mq[mqCount++]; e.rule = 0xFF; e.event = AE_RAISE; strcpy(e.value, ""); }
    } else {
        enqueue(0xFF, AE_RAISE, nullptr, ch, true, live);
    }
    alarmsUnlock();
    return true;
}

int alarmsActiveCount()
{
    int n = 0;
    alarmsLock();
    for (const AlarmState& s : states) n += s.active;
    alarmsUnlock();
    return n;
}

void alarmsActiveJson(JsonArray a)
{
    alarmsLock();
    for (int i = 0; i < ALARM_RULES; i++) {
        if (!states[i].active) continue;
        JsonObject o = a.add<JsonObject>();
        o["n"] = i + 1;
        o["name"] = rules[i].name[0] ? rules[i].name : alarmSrcKey(rules[i].src);
        o["priority"] = rules[i].priority;
    }
    alarmsUnlock();
}

void alarmsNotifyService(AlarmHttpFn http)
{
    if (!retry.due(millis())) return;
    static QMsg m;          // upload task only: a copy of the head, sent without the lock
    uint32_t sendingId = 0;
    alarmsLock();
    const bool have = queue.front(m, sendingId);
    alarmsUnlock();
    if (!have) return;
    // the lowest channel still open, one request per call
    uint8_t ch = 0;
    while (ch < AC_COUNT && !(m.mask & (1 << ch))) ch++;
    std::unique_ptr<NotifyReq> reqBuf(new (std::nothrow) NotifyReq());   // ~1 KB while sending
    if (!reqBuf) return;
    NotifyReq& req = *reqBuf;
    static PhLive live;
    bool built = false;
    const NotifyMsg nm{ m.title, m.text, m.priority };
    alarmsLock();
    const AlarmChannels c = channels;   // copy: the web task may edit
    alarmsUnlock();
    switch (ch) {
        case AC_NTFY:     built = notifyNtfy(c, nm, req); break;
        case AC_PUSHOVER: built = notifyPushover(c, nm, req); break;
        case AC_TELEGRAM: built = notifyTelegram(c, nm, req); break;
        case AC_WEBHOOK: {
            phLiveInit(live, nullptr);
            MsgCtx ctx{ &m, &live, "" };
            built = notifyWebhook(c, msgLookup, &ctx, req);
            break;
        }
        default: break;
    }
    const uint8_t outId = OUT_NOTIFY_FIRST + (ch == AC_WEBHOOK ? 3 : ch);
    bool done = true;
    if (built && req.truncated) {   // a cut URL / JSON body is never sent (permanent: not retried)
        dbgSerial.printf("Alarm notification %s: URL or body too long with the values filled in - not sent\n", alarmChannelKey(ch));
        outReport(outId, false, 0, "too long, not sent");
    } else if (built) {
        // HTTPS only with enough memory and no heavy web page being built (tls_gate.h)
        if (urlIsHttps(req.url)) {
            const TlsDecision g = tlsMayStart(alarmChannelKey(ch));
            if (g == TLS_WAIT_WEB) { retry.retryIn(millis(), 5000UL); return; }   // a few seconds
            if (g == TLS_WAIT_HEAP) {
                retry.fail(millis(), 10000UL);
                return;
            }
        }
        char reply[48] = "";
        const int code = http(req, reply, sizeof(reply));
        const bool ok = notifyOk(ch, code);
        // never log the URL (tokens)
        dbgSerial.printf("Alarm notification %s: HTTP %d -> %s\n", alarmChannelKey(ch), code, ok ? "OK" : "FAILED");
        outReport(outId, ok, code, ok ? nullptr : reply);
        if (!ok && ++m.attempts < 4) {
            done = false;
            retry.fail(millis());
        }
    } else {
        outReport(outId, false, 0, "not configured");
    }
    if (done) { retry.ok(); m.attempts = 0; m.mask &= (uint8_t)~(1 << ch); }
    alarmsLock();
    // only onto the message that was sent: dropped meanwhile (queue full) = nothing to write back
    if (QMsg* head = queue.frontIfStill(sendingId)) {
        head->mask = m.mask;
        head->attempts = m.attempts;
        if (!m.mask) queue.popFront();
    }
    alarmsUnlock();
}

uint32_t alarmClockSec() { return alarmClockSecFrom(esp_timer_get_time()); }

void alarmsMqttService(AlarmPublishFn pub, const char* prefix, bool all)
{
    // Collected under the lock, published after it: a publish is network I/O
    // that can block for seconds on a stalled broker, and alarmsPoll(),
    // /api/data and /api/alarms wait for this lock.
    struct Batch {
        uint16_t dirty = 0, active = 0, deleted = 0;
        int      events = 0;
        char     eventPayload[4][200];
    };
    static_assert(sizeof(mq) / sizeof(mq[0]) == 4, "one payload per queued MQTT event");
    std::unique_ptr<Batch> b(new (std::nothrow) Batch());   // ~820 bytes while publishing
    if (!b) return;   // tried again on the next call (nothing taken)
    alarmsLock();
    if (all) mqttDirty = 0xFFFF;
    b->dirty = mqttDirty;
    for (int i = 0; i < ALARM_RULES; i++) {
        if (states[i].active)       b->active  |= 1 << i;
        if (rules[i].src == AS_OFF) b->deleted |= 1 << i;
    }
    mqttDirty = 0;
    for (int k = 0; k < mqCount; k++) {
        const MEvent& e = mq[k];
        char* payload = b->eventPayload[b->events++];
        if (e.rule == 0xFF) {
            snprintf(payload, sizeof(b->eventPayload[0]), "{\"rule\":0,\"name\":\"test\",\"state\":\"test\"}");
        } else {
            JsonDocument d(psramJsonAllocator());
            d["rule"] = e.rule + 1;
            d["name"] = rules[e.rule].name;
            d["state"] = e.event == AE_CLEAR ? "cleared" : e.event == AE_RAISE ? "raised" : "repeat";
            if (e.value[0]) d["value"] = serialized(e.value);
            else d["value"] = nullptr;
            d["unit"] = alarmUnit(rules[e.rule], gCfg);
            d["priority"] = rules[e.rule].priority;
            serializeJson(d, payload, sizeof(b->eventPayload[0]));
        }
    }
    mqCount = 0;
    alarmsUnlock();

    char topic[96];
    for (int i = 0; i < ALARM_RULES; i++) {
        if (!(b->dirty & (1 << i))) continue;
        snprintf(topic, sizeof(topic), "%s/alarm/%d", prefix, i + 1);
        if (b->deleted & (1 << i)) pub(topic, "", true);   // a deleted rule: retained state removed
        else pub(topic, (b->active & (1 << i)) ? "ON" : "OFF", true);
    }
    snprintf(topic, sizeof(topic), "%s/alarm", prefix);
    for (int k = 0; k < b->events; k++) pub(topic, b->eventPayload[k], false);
}
