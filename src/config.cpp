#include "lock_diag.h"
#include "i18n_lang.h"
#include "config.h"
#include "config_save.h"
#include "value_rename.h"
#include "ha_groups.h"
#include "alarms.h"
#include "series.h"
#include "hist_sample.h"
#include "view_state.h"
#include "config_migrate_history.h"
#include "custom_upload.h"
#include "history.h"
#include "oled_screens.h"
#include "sources.h"
#include "computed.h"
#include "ha_rf.h"
#include "loxone.h"
#include "wind_window.h"
#include "serial_log.h"
#include "lsensors.h"
#include "rf_sensors.h"
#include "board_table.h"
#include "value_meta.h"
#include "view_meta.h"
#include "calibration.h"
#include "out_refs_store.h"
#include "weewx_out.h"
#include "sensors.h"
#include "gnss_logic.h"
#include <atomic>
#include "storage_layout.h"
#include "storage_blob.h"
#include "vs_store.h"
#include "storage_write.h"
#include <Preferences.h>
#include "config_migrate.h"
#include "config_migrate_views.h"
#include "globals.h"
#include <esp_random.h>
#include <memory>
#include "config_oldkeys.h"
#include <new>

uint64_t hexToUint64(const char* s) { return strtoull(s, nullptr, 16); }

void hexToBytes(const char* s, uint8_t* out, size_t maxLen)
{
    for (size_t i = 0; i < strlen(s) && (i / 2) < maxLen; i += 2) {
        char b[] = { s[i], s[i + 1], '\0' };
        out[i / 2] = (uint8_t)strtol(b, nullptr, 16);
    }
}

void uint64ToHex(uint64_t value, char* out, size_t outSize)
{
    if (outSize > 0) {
        snprintf(out, outSize, "%016llX", (unsigned long long)value);
    }
}

bool isSupportedRegion(const String& region)
{
    static const char* const kRegions[] = {
        "EU868", "US915", "AU915", "AS923", "IN865", "KR920", "CN470"   // RadioLib's bands (no RU864)
    };
    for (size_t i = 0; i < (sizeof(kRegions) / sizeof(kRegions[0])); ++i) {
        if (region == kRegions[i]) return true;
    }
    return false;
}

void normalizeRegionInput(const char* raw, char* out, size_t outSize)
{
    String region = raw ? String(raw) : String("");
    region.trim();
    region.toUpperCase();
    region.replace(" ", "");

    if (!isSupportedRegion(region)) {
        region = "EU868";
    }
    strlcpy(out, region.c_str(), outSize);
}

namespace {

// Preferences::put*() never surfaces failures (e.g. NVS partition full) to
// the caller other than through its return value, and nothing previously
// checked it — a write could silently drop with no indication anywhere.
// putInt/putFloat/putULong64/putBytes return exactly the number of bytes
// written on success (never 0 for our non-empty calls), so a 0 return is an
// unambiguous failure. putString instead returns strlen(value), which is
// legitimately 0 for an empty (but successfully written) optional field —
// comparing against the expected length instead of a flat 0 handles that.
bool checkWrite(const char* key, size_t written, size_t expected)
{
    if (written != expected) {
        dbgSerial.printf("Config save: FAILED to write '%s' (NVS full or error?)\n", key);
        return false;
    }
    return true;
}

bool checkWriteStr(const char* key, size_t written, const char* value)
{
    return checkWrite(key, written, strlen(value));
}

} // namespace

// The 4.0.x extra values (keys xsrc0..16), read at start only as the source of the conversion to the field references (the keys are
// removed by cmOldKeysCommit() once "orefs" is stored). Filled by loadConfig; the settings restore of an old backup fills it from the form.
char gLegacyExtra[CMX_COUNT][8] = { "", "auto", "auto", "auto", "auto", "", "", "", "", "auto", "auto", "auto", "auto", "auto", "auto", "auto", "auto" };

// ---- migration of the 4.0.x network sensors (config_migrate.h cmNetSlots): the key fields read at start, until the values are converted ----
static std::unique_ptr<CmNetValue[]> gNetOld;   // freed after the conversion
static int        gNetOldN = 0;
static bool       gNetOldPending = false;

// ---- migration of the 4.0.x value sources (config_migrate.h) ----
static bool gCmPending = false;
static CmOldSources gCmOld;
static char gCmNotes[160] = "";

void configMigrateStationRefs()
{
    if (!gCmPending) return;
    char out[SV_COUNT][SV_REF_LEN];
    char notes[400];
    int n = 0;
    lsWithTable([&](const LogicalSensorTable& t) { n = cmStationRefs(gCmOld, t, srcBoardChips(), out, notes, sizeof(notes)); });
    for (int i = 0; i < SV_COUNT; i++) svSetRef(i, out[i]);
    gCmPending = false;
    saveConfig(gCfg);   // writes sref0..6; the old keys go with cmOldKeysCommit() (config_oldkeys.h)
    strlcpy(gCmNotes, notes, sizeof(gCmNotes));
    dbgSerial.printf("Config: value sources converted to station value references (%d note%s)\n%s", n, n == 1 ? "" : "s", notes);
}
const char* configMigrationNotes() { return gCmNotes; }

// The older name spellings in the stored texts (formulas, virtual sensor sources, placeholder templates) -> the current ones,
// once at start (names.h, config_migrate.h cmNamesRewrite); idempotent, so it runs at every start and costs one pass. What
// has no sensor to point at stays as text and is reported (serial, status page).
void configMigrateNames()
{
    char notes[300] = "";
    int total = 0;
    auto fix = [&](char* text, size_t cap, CmNameText kind, const char* what) {
        int r = 0;
        lsWithTable([&](const LogicalSensorTable& t) { r = cmNamesRewrite(text, cap, kind, t, what, notes, sizeof(notes)); });
        total += r;
        return r;
    };
    bool cfgChanged = false;
    for (int k = 0; k < OLED_CUSTOM_COUNT; k++) {
        OledCustom& o = gCfg.dispCustom[k];
        cfgChanged |= fix(o.title, sizeof(o.title), CMN_TEMPLATE, "display screen") > 0;
        for (int j = 0; j < OLED_CUSTOM_LINES; j++) cfgChanged |= fix(o.line[j], sizeof(o.line[j]), CMN_TEMPLATE, "display screen") > 0;
    }
    alarmsLock();
    {
        bool ch = false;
        AlarmRule* rules = alarmsRules();
        for (int i = 0; i < ALARM_RULES; i++) {
            ch |= fix(rules[i].msg, sizeof(rules[i].msg), CMN_TEMPLATE, "alarm text") > 0;
            ch |= fix(rules[i].clearMsg, sizeof(rules[i].clearMsg), CMN_TEMPLATE, "alarm text") > 0;
        }
        AlarmChannels& wh = alarmsChannels();
        ch |= fix(wh.whUrl, sizeof(wh.whUrl), CMN_TEMPLATE, "webhook") > 0;
        ch |= fix(wh.whBody, sizeof(wh.whBody), CMN_TEMPLATE, "webhook") > 0;
        if (ch) alarmsSave();
    }
    alarmsUnlock();
    {   // the uploads' texts are rewritten on a copy: the rewrite reads the sensor table, which must not be taken under the
        // custom uploads' leaf lock (locks.h; the run-time check reported it)
        std::unique_ptr<CustomUpload[]> cu(new (std::nothrow) CustomUpload[CUSTOM_UPLOADS]);
        if (cu) {
            customUploadLock();
            for (int i = 0; i < CUSTOM_UPLOADS; i++) cu[i] = customUploads()[i];
            customUploadUnlock();
            bool ch = false;
            for (int i = 0; i < CUSTOM_UPLOADS; i++) {
                ch |= fix(cu[i].url, sizeof(cu[i].url), CMN_TEMPLATE, "custom upload") > 0;
                ch |= fix(cu[i].body, sizeof(cu[i].body), CMN_TEMPLATE, "custom upload") > 0;
            }
            if (ch) {   // at start, before the upload task runs: nothing changed them in between
                customUploadLock();
                for (int i = 0; i < CUSTOM_UPLOADS; i++) {
                    strlcpy(customUploads()[i].url, cu[i].url, sizeof(cu[i].url));
                    strlcpy(customUploads()[i].body, cu[i].body, sizeof(cu[i].body));
                }
                customUploadSave();
                customUploadUnlock();
            }
        }
    }
    {
        VsSettingsCopy vs = vsSettingsCopy();
        bool ch = false;
        if (vs) {
            for (VsSlotCfg& s : vs->slot) for (auto& src : s.src) ch |= fix(src, sizeof(src), CMN_SOURCE, "virtual sensor") > 0;
            if (ch) { vsSettingsWrite(*vs); cfgChanged = true; }
        }
    }
    {
        std::unique_ptr<CompSettings> cs(new (std::nothrow) CompSettings());
        if (cs) {
            compSettingsRead(*cs);
            bool ch = false;
            for (CompValue& v : cs->v) if (v.used()) ch |= fix(v.f, sizeof(v.f), CMN_FORMULA, "formula") > 0;
            if (ch) { compSettingsWrite(*cs); cfgChanged = true; }
        }
    }
    if (cfgChanged) saveConfig(gCfg);   // dispCustom, vsens, compvals
    if (total) dbgSerial.printf("Config: %d name%s rewritten to the current spelling (<custom ID>.<key>)\n", total, total == 1 ? "" : "s");
    if (notes[0]) {
        dbgSerial.printf("Config: names without a sensor, left as text (no value):\n%s", notes);
        strlcat(gCmNotes, notes, sizeof(gCmNotes));
    }
}

// The station's stateful rows became views (config_migrate_views.h): every stored text that names `station.rain_day`, `station.wind_10m`
// ... is rewritten to the current name IN MEMORY, at every start. Nothing is written here: the stores keep the old bytes until the
// first save (then cmViewsCommitBegin() has written the marker `vwnm`, and every store is written from RAM), so a rollback to the
// previous build before that finds its own settings. The recorded values and the dashboard use the names of the history columns.
static std::atomic<bool> gViewsCommitPending{false};
static bool gViewsMigrated = false;   // configMigrateViews() ran: the texts in RAM are in the current spelling, the marker may be written

// The marker as stored at start, read before any save of this start (main.cpp, right after the settings are loaded): the boot
// migrations save before configMigrateViews() runs, and their texts still have the stored meaning.
void configViewsMarkerLoad()
{
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) { cmViewsSetCommitted(prefs.getUChar("vwnm", 0) != 0); prefs.end(); }
}

void configMigrateViews()
{
    const bool total = cmViewsCommitted();   // as stored at start: a bare `station.rain` of a stored text is the reading (written by the new build)
    int n = 0;
    auto tpl = [&](char* t, size_t cap) { n += cmViewTemplate(t, cap, total); };
    auto ref = [&](char* t, size_t cap, CmViewCtx c = CMV_VALUE) { n += cmViewRef(t, cap, total, c); };
    for (int k = 0; k < OLED_CUSTOM_COUNT; k++) {
        OledCustom& o = gCfg.dispCustom[k];
        tpl(o.title, sizeof o.title);
        for (int j = 0; j < OLED_CUSTOM_LINES; j++) tpl(o.line[j], sizeof o.line[j]);
    }
    alarmsLock();
    {
        AlarmRule* rules = alarmsRules();
        for (int i = 0; i < ALARM_RULES; i++) {
            ref(rules[i].ref, sizeof rules[i].ref);
            tpl(rules[i].msg, sizeof rules[i].msg);
            tpl(rules[i].clearMsg, sizeof rules[i].clearMsg);
        }
        AlarmChannels& wh = alarmsChannels();
        tpl(wh.whUrl, sizeof wh.whUrl);
        tpl(wh.whBody, sizeof wh.whBody);
    }
    alarmsUnlock();
    customUploadLock();
    for (int i = 0; i < CUSTOM_UPLOADS; i++) { tpl(customUploads()[i].url, sizeof customUploads()[i].url); tpl(customUploads()[i].body, sizeof customUploads()[i].body); }
    customUploadUnlock();
    {
        VsSettingsCopy vs = vsSettingsCopy();
        if (vs) {
            int c = 0;
            for (VsSlotCfg& sl : vs->slot) for (auto& src : sl.src) c += cmViewRef(src, sizeof src, total, CMV_VALUE);
            if (c) { vsSettingsWrite(*vs); n += c; }
        }
    }
    {
        std::unique_ptr<CompSettings> cs(new (std::nothrow) CompSettings());
        if (cs) {
            compSettingsRead(*cs);
            int c = 0;
            for (CompValue& v : cs->v) if (v.used()) c += cmViewFormula(v.f, sizeof v.f, total);
            if (c) { compSettingsWrite(*cs); n += c; }
        }
    }
    {
        std::unique_ptr<OutRefs> refs(new (std::nothrow) OutRefs());
        if (refs) {
            orefsSnapshot(*refs);
            int c = 0;
            for (int i = 0; i < refs->n; i++) c += cmViewRef(refs->e[i].ref, sizeof refs->e[i].ref, total, CMV_VALUE);
            if (c) { orefsReplace(*refs); n += c; }
        }
    }
    {
        std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
        std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
        if (h && d) {
            histCfgRead(*h);
            dashCfgRead(*d);
            int c = 0;
            for (int i = 0; i < h->n; i++) c += cmViewRef(h->v[i].ref, sizeof h->v[i].ref, total, CMV_HISTORY);
            for (int i = 0; i < d->n; i++) for (int j = 0; j < d->ch[i].n; j++) c += cmViewRef(d->ch[i].c[j].ref, sizeof d->ch[i].c[j].ref, total, CMV_HISTORY);
            if (c) { histCfgWrite(*h); dashCfgWrite(*d); n += c; }
        }
    }
    vmEdit([&](ValueMetaTable& t) {
        for (int i = 0; i < t.n; i++) {
            if (strcmp(t.e[i].internalId, VM_STATION)) continue;
            const char* nk = cmViewKey(t.e[i].key, total, CMV_VALUE);
            if (nk && vmFind(t, VM_STATION, nk) < 0) { strlcpy(t.e[i].key, nk, sizeof t.e[i].key); n++; }
        }
    });
    historySetRefMapper(cmViewHistoryRefToDisk, cmViewHistoryRefFromDisk);
    if (n) dbgSerial.printf("Config: %d station name%s in the current spelling (in memory until the first save)\n", n, n == 1 ? "" : "s");
    gViewsMigrated = true;
}

// The first save of a start after configMigrateViews(): the marker first (a bare `station.rain` of a stored text is the reading from
// now on), then the stores of the names are written from RAM by the save itself (saveConfig) and, once, by configViewsCommitTick()
// (alarms, custom uploads). A save before (the boot migrations) writes the texts as they were stored, without the marker.
void cmViewsCommitBegin()
{
    if (!gViewsMigrated || cmViewsCommitted()) return;
    bool ok = false;
    {
        StorageWrite w("config");   // storage_write.h: refused once a reset sealed the storage
        ok = w.ok() && w.prefs().putUChar("vwnm", 1) == 1;
    }
    if (!ok) return;
    cmViewsSetCommitted(true);
    gViewsCommitPending = true;
}

void configViewsCommitTick()
{
    if (!gViewsCommitPending.exchange(false)) return;
    alarmsLock(); alarmsSave(); alarmsUnlock();
    customUploadLock(); customUploadSave(); customUploadUnlock();
    saveConfig(gCfg);
}

// 4.0.x blob "compsens" -> "compvals" (once): groups / values, the alarms and series that pointed at those sensors, the
// out flag of the migrated values; "compsens" goes with cmOldKeysArm(). Decided when the store was loaded (gCompPending): the boot
// migrations before this one save the settings, and "compvals" is not written until this conversion ran.
static bool gCompPending = false;
void configMigrateComputed()
{
    if (!gCompPending) return;
    std::unique_ptr<CompSettingsV1> old(new (std::nothrow) CompSettingsV1());
    std::unique_ptr<CompSettings> now(new (std::nothrow) CompSettings());
    if (!old || !now) return;   // "compsens" stays, "compvals" is not written: the next start tries again
    bool have = false;
    {
        Preferences prefs;
        if (!prefs.begin("config", true, "cfgdata")) return;
        BlobRaw r(prefs, "compsens", COMP_V1_PACKED_MAX + 1);
        if (r.ok() && r.size() > 1 && r.data()[0] == STORED_COMPUTED_SENSORS_VERSION)
            have = compFromPayloadV1(r.data() + 1, r.size() - 1, *old);
        prefs.end();
    }
    gCompPending = false;   // converted below, or not convertible (damaged / unknown layout): "compvals" is written from now on
    if (!have) dbgSerial.println("Config: the stored computed sensors of 4.0.x could not be read (damaged or unknown layout) - not converted.");
    char notes[300] = "";
    if (have) {
        int n = 0, a = 0, sr = 0;
        lsEdit([&](LogicalSensorTable& t) { n = cmComputed(*old, t, *now, notes, sizeof(notes)); });
        size_t at = strlen(notes);
        lsWithTable([&](const LogicalSensorTable& t) { vmEdit([&](ValueMetaTable& m) { cmComputedMeta(*now, t, m); }); });
        alarmsLock();
        lsWithTable([&](const LogicalSensorTable& t) { a = cmComputedAlarms(alarmsRules(), t, notes + at, sizeof(notes) - at); });
        if (a) alarmsSave();
        alarmsUnlock();
        at = strlen(notes);
        lsWithTable([&](const LogicalSensorTable& t) { sr = cmComputedSeries(seriesDefs(), t, notes + at, sizeof(notes) - at); });
        if (sr) seriesDefsChanged();
        compSettingsWrite(*now);
        dbgSerial.printf("Config: computed sensors converted to computed values (%d note%s, %d alarm%s, %d series)\n%s", n,
                         n == 1 ? "" : "s", a, a == 1 ? "" : "s", sr, notes);
    }
    if (have) saveConfig(gCfg);   // lsens, vmeta, series, compvals; "compsens" goes with cmOldKeysArm()
    if (have) strlcat(gCmNotes, notes, sizeof(gCmNotes));
}

// The values of the 4.0.x key fields (once, after the sensor table and the value metadata are loaded): their meaning and outputs, the
// station references that named a network sensor as a whole, then everything that points at the old fixed key (station references, the
// recorded values and dashboard, alarm rules, the fields of the weather networks) follows the new key.
void configMigrateNetValues()
{
    if (!gNetOldPending) return;
    int renamed = 0;
    lsWithTable([&](const LogicalSensorTable& t) {
        vmEdit([&](ValueMetaTable& m) { cmNetMeta(gNetOld.get(), gNetOldN, t, m); });
        char refs[SV_COUNT][SV_REF_LEN];
        for (int sv = 0; sv < SV_COUNT; sv++) strlcpy(refs[sv], gCfg.stationRef[sv], sizeof refs[sv]);
        if (cmNetStationRefs(gNetOld.get(), gNetOldN, t, refs))
            for (int sv = 0; sv < SV_COUNT; sv++) if (strcmp(refs[sv], gCfg.stationRef[sv])) svSetRef(sv, refs[sv]);
    });
    for (int i = 0; i < gNetOldN; i++) {
        if (!strcmp(gNetOld[i].from, gNetOld[i].to)) continue;
        char iid[LS_INTERNAL_ID_LEN + 1] = "";
        LogicalSensor e;
        if (lsGetBySourceId(netSensorId(gNetOld[i].slot), e)) strlcpy(iid, e.internalId, sizeof iid);
        if (!iid[0]) continue;
        valueKeyRenamedTable(iid, gNetOld[i].from, gNetOld[i].to);
        valueKeyRenamedOthers(iid, gNetOld[i].from, gNetOld[i].to);
        renamed++;
    }
    gNetOldPending = false;
    gNetOld.reset();
    dbgSerial.printf("Config: network sensor key fields converted to values (%d value%s, %d key%s renamed)\n", gNetOldN, gNetOldN == 1 ? "" : "s", renamed, renamed == 1 ? "" : "s");
    saveConfig(gCfg);   // netsens2, vmeta2, the references; removes the old key
}

void loadConfigInto(Config& c)
{
    Preferences prefs;
    // Own dedicated NVS-formatted partition (see partitions.csv) rather than
    // the stock "nvs" partition — keeps our config fully isolated from
    // ESP-IDF's own WiFi credential storage and from any other
    // firmware project that happens to share the "config" namespace name.
    //
    // On first boot this partition doesn't have a "config" namespace yet, so
    // begin() returns false. Return the all-defaults Config (devEui == 0),
    // which makes the node start as not provisioned (setup access point).
    if (!prefs.begin("config", true, "cfgdata")) {
        return;
    }
    // Key set version (storage_layout.h): an older one is converted first by
    // the migration hook; a newer one (downgrade) is read as far as the keys
    // are known - saving writes this firmware's key set and version.
    if (prefs.isKey("cfgver")) {
        const int stored = prefs.getUChar("cfgver", STORED_CONFIG_VERSION);
        const StoredVersionAction a = storedVersionAction((uint8_t)stored, STORED_CONFIG_VERSION);
        if (a == STORED_MIGRATE) {
            prefs.end();
            storageMigrateConfig((uint8_t)stored);
            if (!prefs.begin("config", true, "cfgdata")) return;
        } else if (a == STORED_NEWER) {
            dbgSerial.printf("Config: stored by a newer firmware (key set %d, this one %d) - unknown keys are ignored.\n",
                             stored, (int)STORED_CONFIG_VERSION);
        }
    }
    // A config stored by any earlier firmware always has "deveui" (saveConfig()
    // writes every key; a factory reset clears them all). For such a node, a
    // key added later falls back to the pre-2.0.0-rc.2 default, not to the
    // new-node default (ConfigLegacyDefaults, config.h).
    if (prefs.isKey("deveui")) {
        const ConfigLegacyDefaults l;
        c.loraEn = l.loraEn;  c.wifiEn = l.wifiEn;  c.webApiEn = l.webApiEn;
        c.rfEn = l.rfEn;      c.rfProto = l.rfProto;
        c.windEn = l.windEn;  c.rainEn = l.rainEn;
    }
    c.provisioned      = prefs.getInt    ("provisioned", c.provisioned);
    // a node with settings but no stored altitude keeps the old default once (first_setup.h altitudeAtLoad); a fresh node has none
    c.altitudeM        = altitudeAtLoad(prefs.isKey("altitude"), prefs.getInt("altitude", c.altitudeM), prefs.isKey("deveui") || prefs.isKey("provisioned"));
    c.uplinkIntervalSec = prefs.getInt   ("uplinksec", prefs.getInt("delay", c.uplinkIntervalSec));
    c.sampleSec        = windSampleSecNormalized(prefs.getInt("samplesec", c.sampleSec));
    c.mqttIntervalSec  = prefs.getInt    ("mqttsec",   c.mqttIntervalSec);
    c.loraWindAgg      = prefs.getInt    ("lorawagg",  c.loraWindAgg);
    c.mqttWindAgg      = prefs.getInt    ("mqttwagg",  c.mqttWindAgg);
    c.rfEn             = prefs.getInt    ("rfen",      c.rfEn);
    c.rfProto          = prefs.getInt    ("rfproto",   c.rfProto);
    c.rfBand           = prefs.getInt    ("rfband",    c.rfBand);
    prefs.getString("rfignore", c.rfIgnore, sizeof(c.rfIgnore));
    c.uiLang           = prefs.getInt    ("uilang",    c.uiLang);
    c.setupDone        = prefs.isKey("setupdone") ? prefs.getInt("setupdone", 0) : (prefs.isKey("deveui") ? 1 : 0);
    if (!uiLangValid(c.uiLang)) c.uiLang = 0;
    c.rfOnlyMine       = prefs.getInt    ("rfonly",    c.rfOnlyMine);
    c.rfRxBoost        = prefs.getInt    ("rfboost",   c.rfRxBoost);
    c.davisTxId        = prefs.getInt    ("dvid",      c.davisTxId);
    c.davisTxMore      = prefs.getInt    ("dvmore",    c.davisTxMore);
    c.davisOffsetHz    = prefs.getInt    ("dvoff",     c.davisOffsetHz);
    c.davisWindowMs    = prefs.getInt    ("dvwin",     c.davisWindowMs);
    c.davisGuardMs     = prefs.getInt    ("dvguard",   c.davisGuardMs);
    c.davisRainFilter  = prefs.getInt    ("dvrfilt",   c.davisRainFilter);
    c.davisRainMaxPkt  = prefs.getInt    ("dvrpkt",    c.davisRainMaxPkt);
    c.davisRainMaxMin  = prefs.getInt    ("dvrmin",    c.davisRainMaxMin);
    c.davisBucket      = prefs.getInt    ("dvbucket",  c.davisBucket);
    c.davisModel       = prefs.getInt    ("dvmodel",   c.davisModel);
    c.davisSniffer     = prefs.getInt    ("dvsniff",   c.davisSniffer);
    c.davisRaw         = prefs.getInt    ("dvraw",     c.davisRaw);
    c.davisRawCh       = prefs.getInt    ("dvrawch",   c.davisRawCh);
    c.davisScanKhz     = prefs.getInt    ("dvscan",    c.davisScanKhz);
    c.davisAfc         = prefs.getInt    ("dvafc",     c.davisAfc);
    c.davisTable       = prefs.getInt    ("dvtable",   c.davisTable);
    c.davisRxBw        = prefs.getInt    ("dvbw",      c.davisRxBw);
    for (int i = 0; i < SV_COUNT; i++) {   // the station values' references; an invalid text is Auto (station_ref.h)
        char key[8]; snprintf(key, sizeof(key), "sref%d", i);
        if (!prefs.isKey(key)) continue;
        char t[SV_REF_LEN];
        prefs.getString(key, t, sizeof(t));
        if (svRefCheckForm((StationValue)i, t)) strlcpy(c.stationRef[i], t, sizeof(c.stationRef[i]));
        else strlcpy(c.stationRef[i], "auto", sizeof(c.stationRef[i]));
    }
    {   // the wind's gust / direction parts (a single value as the wind): "" or "@iid.key"
        static const char* const keys[2] = { "swg", "swd" };
        for (int i = 0; i < 2; i++) {
            char t[SV_REF_LEN] = "";
            if (prefs.isKey(keys[i])) prefs.getString(keys[i], t, sizeof(t));
            if (windPartFormOk(t)) strlcpy(c.windPartRef[i], t, sizeof(c.windPartRef[i]));
        }
    }
    for (int i = 0; i < DF_COUNT + DF_INPUT_SLOTS; i++) {   // the derived fields' references; an invalid text is the default
        char key[8], t[SV_REF_LEN] = "";
        snprintf(key, sizeof(key), i < DF_COUNT ? "dfo%d" : "dfi%d", i < DF_COUNT ? i : i - DF_COUNT);
        if (prefs.isKey(key)) prefs.getString(key, t, sizeof(t));
        char* dst = i < DF_COUNT ? c.derivedRef.own[i] : c.derivedRef.in[i - DF_COUNT];
        strlcpy(dst, (i < DF_COUNT ? dfOwnFormOk(t) : dfInputFormOk(t)) ? t : "", SV_REF_LEN);
    }
    // 4.0.x value sources (src0..5, srciid0..5, srchum, srchiid) and no references yet: kept for the one-time migration
    // (configMigrateStationRefs(), after the sensor table and the air chips are known)
    gCmPending = !prefs.isKey("sref0") && prefs.isKey("src0");
    if (gCmPending) {
        gCmOld = CmOldSources();
        for (int i = 0; i < 6; i++) {
            char key[10]; snprintf(key, sizeof(key), "src%d", i);
            gCmOld.sel[i] = prefs.getInt(key, 0);
            snprintf(key, sizeof(key), "srciid%d", i);
            if (prefs.isKey(key)) prefs.getString(key, gCmOld.iid[i], sizeof(gCmOld.iid[i]));
            if (!lsIsInternalId(gCmOld.iid[i])) gCmOld.iid[i][0] = '\0';
        }
        gCmOld.hum = prefs.getInt("srchum", 38);
        if (prefs.isKey("srchiid")) prefs.getString("srchiid", gCmOld.humIid, sizeof(gCmOld.humIid));
        if (!lsIsInternalId(gCmOld.humIid)) gCmOld.humIid[0] = '\0';
    }
    c.windDirOffsetDeg = prefs.getInt    ("windoff",  c.windDirOffsetDeg);
    c.windUnitMs       = prefs.getInt    ("windunit", c.windUnitMs);
    c.cloudBaseFt      = prefs.getInt    ("cbunit",   c.cloudBaseFt);
    c.windEn           = prefs.getInt    ("winden",   c.windEn);
    c.rainEn           = prefs.getInt    ("rainen",   c.rainEn);
    c.rainPersist      = prefs.getInt    ("rainpersist", c.rainPersist);
    c.lipoEn           = prefs.getInt    ("lipoen",   c.lipoEn);
    c.lipoCutoffCv     = prefs.getInt    ("lipocut",  c.lipoCutoffCv);
    c.debugMode        = prefs.getInt    ("debugmode", c.debugMode);
    c.cpuFreqMhz       = prefs.getInt    ("cpufreq",  c.cpuFreqMhz);
    c.payloadFormat    = prefs.getInt    ("payfmt",   c.payloadFormat);
    c.lwWide           = prefs.getInt    ("lwwide",   c.lwWide);
    c.lwNet            = prefs.getInt    ("lwnet",    c.lwNet);
    c.unitSystem       = prefs.getInt    ("unitsys",  c.unitSystem);
    c.rainMmPerTip     = prefs.getFloat  ("rainmmtip", c.rainMmPerTip);
    c.windMsPerPps     = prefs.getFloat  ("windmspp",  c.windMsPerPps);
    c.calTempDc        = prefs.getInt    ("caltemp",   c.calTempDc);
    c.calHumDpct       = prefs.getInt    ("calhum",    c.calHumDpct);
    c.calPressDhpa     = prefs.getInt    ("calpress",  c.calPressDhpa);
    c.calRainPermil    = prefs.getInt    ("calrain",   c.calRainPermil);
    c.calWindPermil    = prefs.getInt    ("calwind",   c.calWindPermil);
    c.sunMethod        = prefs.getInt    ("sunmethod", c.sunMethod);
    // "luxf" since 4.2.6 (default 126.7, also for station.solar); before, "sunluxf" (default off, used by the sunshine methods
    // only) was written by every save, so its 0 says nothing: only a factor someone set is taken over
    if (prefs.isKey("luxf")) c.sunLuxFactor10 = prefs.getInt("luxf", c.sunLuxFactor10);
    else if (prefs.getInt("sunluxf", 0) > 0) c.sunLuxFactor10 = prefs.getInt("sunluxf", 0);
    c.windHeight10     = prefs.getInt    ("windh",     c.windHeight10);
    c.pressReduction   = prefs.getInt    ("pressred",  c.pressReduction);
    c.dispMode         = prefs.getInt    ("dispmode",  c.dispMode);
    c.dispMinutes      = prefs.getInt    ("dispmin",   c.dispMinutes);
    c.dispScreens      = prefs.getInt    ("dispscr",   c.dispScreens);
    c.dispRotateSec    = prefs.getInt    ("disprot",   c.dispRotateSec);
    c.dispContrast     = prefs.getInt    ("dispcon",   c.dispContrast);
    c.dispNightFrom    = prefs.getInt    ("dispnf",    c.dispNightFrom);
    c.dispFlip         = prefs.getInt    ("dispflip",  c.dispFlip);
    c.measureSec       = prefs.getInt    ("measec",    c.measureSec);
    c.dispBattery      = prefs.getInt    ("dispbat",   c.dispBattery);
    c.dispLed          = prefs.getInt    ("displed",   c.dispLed);
    c.saverMode        = prefs.getInt    ("svmode",    c.saverMode);
    c.saverMin         = prefs.getInt    ("svmin",     c.saverMin);
    c.saverSec         = prefs.getInt    ("svsec",     c.saverSec);
    {   // network sensors (net_sensor.h): "netsens2" [version][the slots] (storage_layout.h); else the 4.0.x blob "netsens" (key fields),
        // converted here (the slots) and by configMigrateNetValues() (the values; needs the sensor table) - the old key stays until then
        static_assert(1 + sizeof(c.net) <= STORED_BLOB_READ_MAX, "netsens2 beyond the loaders' read ceiling");
        BlobLoad l(prefs, "netsens2", SF_NETWORK_SENSORS, STORED_NETWORK_SENSORS_VERSION, sizeof(c.net), sizeof(c.net));
        if (l.ok()) memcpy(c.net, l.payload(), sizeof(c.net));
        else {
            static_assert(1 + sizeof(CmNetSlotV2) * NET_SLOTS <= STORED_BLOB_READ_MAX, "netsens beyond the loaders' read ceiling");
            BlobLoad old(prefs, "netsens", SF_NETWORK_SENSORS, STORED_NETWORK_SENSORS_V2, sizeof(CmNetSlotV2) * NET_SLOTS, sizeof(CmNetSlotV2) * NET_SLOTS);
            if (old.ok()) {
                std::unique_ptr<CmNetSlotV2[]> slots(new (std::nothrow) CmNetSlotV2[NET_SLOTS]);
                gNetOld.reset(new (std::nothrow) CmNetValue[CM_NET_VALUES_MAX]);
                if (slots && gNetOld) {
                    char notes[160];
                    memcpy(slots.get(), old.payload(), sizeof(CmNetSlotV2) * NET_SLOTS);
                    gNetOldN = cmNetSlots(slots.get(), c.net, gNetOld.get(), notes, sizeof notes);
                    strlcat(gCmNotes, notes, sizeof(gCmNotes));
                    gNetOldPending = true;
                }
            }
        }
    }
    for (NetSlotCfg& n : c.net) netSanitize(n);
    for (int i = 0; i < OLED_CUSTOM_COUNT; i++) {   // "dcus0", "dcus1", oled_custom.h
        char key[8], s[400] = "";   // layout + title + 5 lines
        snprintf(key, sizeof(key), "dcus%d", i);
        if (prefs.isKey(key)) prefs.getString(key, s, sizeof(s));
        oledCustomUnpack(s, c.dispCustom[i]);
    }
    c.dispNightTo      = prefs.getInt    ("dispnt",    c.dispNightTo);
    prefs.getString(prefs.isKey("rfcal2") ? "rfcal2" : "rfcal", c.rfCal, sizeof(c.rfCal));   // rfcal: the 4.0.x list with offsets / gains (converted by vmLoad())
    prefs.getString("rfnames", c.rfNames, sizeof(c.rfNames));
    prefs.getString("rfminrssi", c.rfMinRssi, sizeof(c.rfMinRssi));
    for (int i = 0; i < 4; i++) {
        char key[8]; snprintf(key, sizeof(key), "ain%d", i);
        if (prefs.isKey(key)) prefs.getString(key, c.ain[i], sizeof(c.ain[i]));
    }
    c.inaShuntMohm     = prefs.getInt    ("inashunt",  c.inaShuntMohm);
    c.windDirSensorType = prefs.getInt   ("winddirtyp", c.windDirSensorType);
    c.windDirCalCount  = prefs.getInt    ("wdcalcnt",  c.windDirCalCount);
    prefs.getBytes("wdcaladc", c.windDirCalAdc, sizeof(c.windDirCalAdc));
    prefs.getBytes("wdcaldeg", c.windDirCalDeg, sizeof(c.windDirCalDeg));
    c.devEui           = prefs.getULong64("deveui",   0);
    c.joinEui          = prefs.getULong64("joineui",  0);
    prefs.getBytes("appkey", c.appKey, 16);
    String region      = prefs.getString("region", c.region);
    normalizeRegionInput(region.c_str(), c.region, sizeof(c.region));

    c.loraEn           = prefs.getInt    ("loraen",   c.loraEn);
    c.lowPowerEn       = prefs.getInt    ("lowpower", c.lowPowerEn);
    c.vanePowerSave    = prefs.getInt    ("vanesave", c.vanePowerSave);
    c.wifiEn           = prefs.getInt    ("wifien",   c.wifiEn);
    c.mqttEn           = prefs.getInt    ("mqtten",   c.mqttEn);
    c.webApiEn         = prefs.getInt    ("webapien", c.webApiEn);
    c.mqttCtrlEn       = prefs.getInt    ("mqttctrlen", c.mqttCtrlEn);
    c.outRxMask        = prefs.getInt    ("outrx",    c.outRxMask);
    c.mqttPerValue     = prefs.getInt    ("mqttpv",   c.mqttPerValue);
    c.mqttPvRetain     = prefs.getInt    ("mqttpvr",  c.mqttPvRetain);
    c.haDiscEn         = prefs.getInt    ("hadisc",   c.haDiscEn);
    c.haSystemEn       = prefs.getInt    ("hasys",    c.haSystemEn);
    c.httpsEn          = prefs.getInt    ("httpsen",  c.httpsEn);
    c.httpPortMode     = prefs.getInt    ("httpport", c.httpPortMode);
    prefs.getString("devname",    c.deviceName,   sizeof(c.deviceName));
    c.staticIpEn       = prefs.getInt    ("staticipen", c.staticIpEn);
    prefs.getString("staticip",   c.staticIp,      sizeof(c.staticIp));
    prefs.getString("staticgw",   c.staticGateway, sizeof(c.staticGateway));
    prefs.getString("staticsn",   c.staticSubnet,  sizeof(c.staticSubnet));
    prefs.getString("staticdns",  c.staticDns,     sizeof(c.staticDns));
    c.apMode           = prefs.getInt    ("apmode",   c.apMode);
    prefs.getString("apssid",     c.apSsid,        sizeof(c.apSsid));
    prefs.getString("appass",     c.apPass,        sizeof(c.apPass));
    c.apChannel        = prefs.getInt    ("apchan",   c.apChannel);
    prefs.getString("mqtthost",   c.mqttHost,     sizeof(c.mqttHost));
    c.mqttPort         = prefs.getInt    ("mqttport", c.mqttPort);
    prefs.getString("mqttuser",   c.mqttUser,     sizeof(c.mqttUser));
    prefs.getString("mqttpass",   c.mqttPass,     sizeof(c.mqttPass));
    prefs.getString("mqtttopic",  c.mqttTopic,    sizeof(c.mqttTopic));
    c.mqttTlsMode      = prefs.getInt    ("mqtttls",  c.mqttTlsMode);
    prefs.getString("mqttcacert", c.mqttCaCert,   sizeof(c.mqttCaCert));
    c.loxEn            = prefs.getInt    ("loxen",    c.loxEn);
    prefs.getString("loxhost",    c.loxHost,      sizeof(c.loxHost));
    c.loxPort          = prefs.getInt    ("loxport",  c.loxPort);
    prefs.getString("loxprefix",  c.loxPrefix,    sizeof(c.loxPrefix));
    c.loxSec           = prefs.getInt    ("loxsec",   c.loxSec);
    prefs.getString("webadminpw", c.webAdminPass, sizeof(c.webAdminPass));

    prefs.getString("tz",         c.timeZone,     sizeof(c.timeZone));
    prefs.getString("ntpserver",  c.ntpServer,    sizeof(c.ntpServer));
    prefs.getString("sysloghost", c.syslogHost,   sizeof(c.syslogHost));
    prefs.getString("lat",        c.latitude,     sizeof(c.latitude));
    prefs.getString("lon",        c.longitude,    sizeof(c.longitude));
    c.gnssEn           = prefs.getInt    ("gnssen",   c.gnssEn);
    c.gnssBaud         = prefs.getInt    ("gnssbaud", c.gnssBaud);
    c.gnssTime         = prefs.getInt    ("gnsstime", c.gnssTime);
    // a node updated from 4.0.x (it wrote "gnsspos" on every save) starts with off: its stored location stays
    c.gnssLoc          = prefs.getInt    ("gnssloc",  prefs.isKey("gnsspos") ? 0 : c.gnssLoc);
    prefs.getString("awkuser",    c.awekasUser,   sizeof(c.awekasUser));
    prefs.getString("awkpass",    c.awekasPass,   sizeof(c.awekasPass));
    c.awekasIntervalSec  = prefs.getInt("awkint", c.awekasIntervalSec);
    for (int i = 0; i < CMX_COUNT; i++) {   // the 4.0.x extra values: only read, converted to the field references (configMigrateExtraRefs)
        char k[12]; snprintf(k, sizeof(k), "xsrc%d", i);
        if (prefs.isKey(k)) prefs.getString(k, gLegacyExtra[i], sizeof(gLegacyExtra[i]));
        if (!cmExtraValid(i, gLegacyExtra[i])) strlcpy(gLegacyExtra[i], CM_EXTRA_DEFAULTS[i], sizeof(gLegacyExtra[i]));
    }
    c.extraSnowZeroMm    = (uint16_t)prefs.getInt("xsnz", c.extraSnowZeroMm);
    for (int i = 0; i < BS_PROBES; i++) {   // board sensors (board_sensors.h)
        char k[8];
        snprintf(k, sizeof(k), "pr%d", i); c.probeRom[i] = prefs.getULong64(k, 0);
    }
    prefs.getString("wuid",       c.wuStationId,  sizeof(c.wuStationId));
    prefs.getString("wukey",      c.wuStationKey, sizeof(c.wuStationKey));
    c.wuIntervalSec      = prefs.getInt("wuint",  c.wuIntervalSec);
    prefs.getString("wcid",       c.wcloudId,     sizeof(c.wcloudId));
    prefs.getString("wckey",      c.wcloudKey,    sizeof(c.wcloudKey));
    c.wcloudIntervalSec  = prefs.getInt("wcint",  c.wcloudIntervalSec);
    prefs.getString("wnpid",      c.wnetproId,    sizeof(c.wnetproId));
    prefs.getString("wnpkey",     c.wnetproKey,   sizeof(c.wnetproKey));
    c.wnetproIntervalSec = prefs.getInt("wnpint", c.wnetproIntervalSec);
    prefs.getString("hwaid",      c.hwaId,        sizeof(c.hwaId));
    prefs.getString("hwapw",      c.hwaPass,      sizeof(c.hwaPass));
    c.hwaIntervalSec     = prefs.getInt("hwaint", c.hwaIntervalSec);
    prefs.getString("windyid",    c.windyId,      sizeof(c.windyId));
    prefs.getString("windypw",    c.windyPass,    sizeof(c.windyPass));
    c.windyIntervalSec   = prefs.getInt("windyint", c.windyIntervalSec);
    prefs.getString("osemid",     c.osemBoxId,    sizeof(c.osemBoxId));
    prefs.getString("osemtok",    c.osemToken,    sizeof(c.osemToken));
    prefs.getString("osemmap",    c.osemSensors,  sizeof(c.osemSensors));
    c.osemIntervalSec    = prefs.getInt("osemint", c.osemIntervalSec);
    prefs.getString("wowid",      c.wowSiteId,    sizeof(c.wowSiteId));
    prefs.getString("wowpin",     c.wowPin,       sizeof(c.wowPin));
    c.wowIntervalSec     = prefs.getInt("wowint", c.wowIntervalSec);
    prefs.getString("cwopcall",   c.cwopCall,     sizeof(c.cwopCall));
    c.cwopPasscode       = prefs.getInt("cwoppass", c.cwopPasscode);
    prefs.getString("cwopsrv",    c.cwopServer,   sizeof(c.cwopServer));
    c.cwopIntervalSec    = prefs.getInt("cwopint", c.cwopIntervalSec);
    c.updateCheckEn      = prefs.getBool("updchk", c.updateCheckEn);
    c.updateBeta         = prefs.getBool("updbeta", c.updateBeta);
    c.uiFlashEn          = prefs.getBool("uiflash", c.uiFlashEn);
    c.uiAgeEn            = prefs.getBool("uiage",   c.uiAgeEn);
    if (prefs.isKey("updurl")) prefs.getString("updurl", c.updateUrl, sizeof(c.updateUrl));

    c.influxEn           = prefs.getInt   ("influxen",  c.influxEn);
    prefs.getString("influxurl",  c.influxUrl,         sizeof(c.influxUrl));
    prefs.getString("influxtok",  c.influxToken,       sizeof(c.influxToken));
    if (prefs.isKey("influxmeas")) prefs.getString("influxmeas", c.influxMeasurement, sizeof(c.influxMeasurement));
    c.influxIntervalSec  = prefs.getInt   ("influxint", c.influxIntervalSec);

    c.linkTxEn           = prefs.getInt   ("ultxen",    c.linkTxEn);
    c.linkTxSec          = prefs.getInt   ("ultxsec",   c.linkTxSec);
    c.linkTxSf           = prefs.getInt   ("ultxsf",    c.linkTxSf);
    c.linkTxDbm          = prefs.getInt   ("ultxdbm",   c.linkTxDbm);
    prefs.getString("ultxkey",    c.linkTxKey,         sizeof(c.linkTxKey));

    c.weewxEn          = prefs.getBool  ("weewxen",    c.weewxEn);
    c.weewxIntervalMin = prefs.getInt   ("weewxint",   c.weewxIntervalMin);
    c.weewxDays        = prefs.getInt   ("weewxdays",  c.weewxDays);
    c.weewxFlashDays   = prefs.getInt   ("weewxfdays", c.weewxFlashDays);
    c.weewxPersist     = prefs.getBool  ("weewxpers",  c.weewxPersist);

    c.auxAinEn         = prefs.getInt    ("auxainen",   c.auxAinEn);
    c.auxAinScale      = prefs.getFloat  ("auxainscale", c.auxAinScale);
    c.auxPulseEn       = prefs.getInt    ("auxpulseen", c.auxPulseEn);
    c.wind2Mode        = prefs.getInt    ("wind2",      c.wind2Mode);
    c.wind2DirOffsetDeg = prefs.getInt   ("wind2off",   c.wind2DirOffsetDeg);
    c.heaterMode       = prefs.getInt    ("heatmode",   c.heaterMode);
    c.heaterDutyPct    = prefs.getInt    ("heatduty",   c.heaterDutyPct);
    c.heaterOnBelowDc  = prefs.getInt    ("heatbelow",  c.heaterOnBelowDc);
    c.heaterMinDutyPct = prefs.getInt    ("heatminduty", c.heaterMinDutyPct);
    c.heaterFullBelowDc = prefs.getInt   ("heatfull",   c.heaterFullBelowDc);
    c.fanMode          = prefs.getInt    ("fanmode",    c.fanMode);
    c.fanDutyPct       = prefs.getInt    ("fanduty",    c.fanDutyPct);
    c.fanOnAboveDc     = prefs.getInt    ("fanabove",   c.fanOnAboveDc);
    c.fanMinPvW        = prefs.getInt    ("fanminpv",   c.fanMinPvW);
    c.tachoEn          = prefs.getInt    ("tachoen",    c.tachoEn);
    c.tachoPpr         = prefs.getInt    ("tachoppr",   c.tachoPpr);
    c.veDirectEn       = prefs.getInt    ("vedirecten", c.veDirectEn);
    c.outMinBattDv     = prefs.getInt    ("outminbatt", c.outMinBattDv);
    c.uvEn             = prefs.getInt    ("uven", c.uvEn);
    c.uvAinScale       = prefs.getFloat  ("uvscale", c.uvAinScale);
    c.uvIndexEn        = prefs.getInt    ("uvindexen", c.uvIndexEn);
    c.uvCalibrated     = prefs.getInt    ("uvcal", c.uvCalibrated);
    c.uvIndexSlope     = prefs.getFloat  ("uvslope", c.uvIndexSlope);
    c.uvIndexOffset    = prefs.getFloat  ("uvoffset", c.uvIndexOffset);

    prefs.end();
    sanitizeConfig(c);
}

Config loadConfig()
{
    Config c;
    loadConfigInto(c);
    return c;
}

static bool lsSave(Preferences& prefs);
static bool vmSave(Preferences& prefs);
static bool vwmSave(Preferences& prefs);
static bool orefsSave(Preferences& prefs);
static bool wxFreeSave(Preferences& prefs);
static void wxFreeLoad(Preferences& prefs);
static bool histCfgSave(Preferences& prefs);
static bool vwCfgSave(Preferences& prefs);
static bool vsSettingsSave(Preferences& prefs);
static bool compSettingsSave(Preferences& prefs);

namespace {
std::atomic<bool> heldForRestart{false};
}

void configHoldForRestart() { heldForRestart.store(true); }
bool configHeldForRestart() { return heldForRestart.load(); }

bool saveConfig(const Config& c)
{
    cmViewsCommitBegin();   // the first save of a start: the marker of the station names first (config_migrate_views.h)
    gSvGen = gSvGen + 1;   // the station references may have come with a whole-Config copy: rebuild the bind table (sources.h)
    if (heldForRestart.load()) {
        dbgSerial.println("Config save skipped: settings saved for the pending restart stay as they are.");
        return configSaveOk(true, true, true);
    }
    StorageWrite w("config");   // storage_write.h: refused once a reset sealed the storage
    if (!w.ok()) {
        dbgSerial.println(storageSealed() ? "Config save: storage sealed by a reset - nothing was saved."
                                          : "Config save: FAILED to open NVS namespace 'config' in partition 'cfgdata' — nothing was saved.");
        return configSaveOk(false, false, false);
    }
    const bool ok = saveConfigKeys(w.prefs(), c);

    // Non-secret summary only — never log AppKey/WiFi/MQTT credentials/CA cert.
    dbgSerial.printf("Config saved%s: loraEn=%d region=%s wifiEn=%d mqttEn=%d webApiEn=%d "
                      "staticIpEn=%d uplinkSec=%d sampleSec=%d\n",
                      ok ? "" : " (WITH ERRORS, see above)",
                      c.loraEn, c.region, c.wifiEn, c.mqttEn, c.webApiEn,
                      c.staticIpEn, c.uplinkIntervalSec, c.sampleSec);
    return configSaveOk(false, true, ok);
}

bool saveConfigKeys(Preferences& prefs, const Config& c)
{
    bool ok = true;
    // the hidden list and the minimum signals of the live config change on other tasks under the lists' lock (rf_sensors.h
    // RfIdLists): written from a copy taken under that lock; a Config copy (restore, defaults) is nobody else's
    char rfIgnore[sizeof(c.rfIgnore)], rfMinRssi[sizeof(c.rfMinRssi)];
    if (&c == &gCfg) rfListsTexts(rfIgnore, sizeof(rfIgnore), rfMinRssi, sizeof(rfMinRssi));
    else { strlcpy(rfIgnore, c.rfIgnore, sizeof(rfIgnore)); strlcpy(rfMinRssi, c.rfMinRssi, sizeof(rfMinRssi)); }
    ok &= checkWrite   ("provisioned", prefs.putInt    ("provisioned", c.provisioned), 4);
    ok &= checkWrite   ("altitude",    prefs.putInt    ("altitude", c.altitudeM), 4);
    ok &= checkWrite   ("uplinksec",   prefs.putInt    ("uplinksec", c.uplinkIntervalSec), 4);
    ok &= checkWrite   ("samplesec",   prefs.putInt    ("samplesec", c.sampleSec), 4);
    ok &= checkWrite   ("mqttsec",     prefs.putInt    ("mqttsec",   c.mqttIntervalSec), 4);
    ok &= checkWrite   ("lorawagg",    prefs.putInt    ("lorawagg",  c.loraWindAgg), 4);
    ok &= checkWrite   ("mqttwagg",    prefs.putInt    ("mqttwagg",  c.mqttWindAgg), 4);
    ok &= checkWrite   ("rfen",        prefs.putInt    ("rfen",      c.rfEn), 4);
    ok &= checkWrite   ("rfproto",     prefs.putInt    ("rfproto",   c.rfProto), 4);
    ok &= checkWrite   ("rfband",      prefs.putInt    ("rfband",    c.rfBand), 4);
    ok &= checkWriteStr("rfignore",    prefs.putString ("rfignore",  rfIgnore), rfIgnore);
    ok &= checkWrite   ("uilang",      prefs.putInt    ("uilang",    c.uiLang), 4);
    ok &= checkWrite   ("setupdone",   prefs.putInt    ("setupdone", c.setupDone), 4);
    ok &= checkWrite   ("rfonly",      prefs.putInt    ("rfonly",    c.rfOnlyMine), 4);
    ok &= checkWrite   ("rfboost",     prefs.putInt    ("rfboost",   c.rfRxBoost), 4);
    ok &= checkWrite   ("dvid",        prefs.putInt    ("dvid",      c.davisTxId), 4);
    ok &= checkWrite   ("dvmore",      prefs.putInt    ("dvmore",    c.davisTxMore), 4);
    ok &= checkWrite   ("dvoff",       prefs.putInt    ("dvoff",     c.davisOffsetHz), 4);
    ok &= checkWrite   ("dvwin",       prefs.putInt    ("dvwin",     c.davisWindowMs), 4);
    ok &= checkWrite   ("dvguard",     prefs.putInt    ("dvguard",   c.davisGuardMs), 4);
    ok &= checkWrite   ("dvrfilt",     prefs.putInt    ("dvrfilt",   c.davisRainFilter), 4);
    ok &= checkWrite   ("dvrpkt",      prefs.putInt    ("dvrpkt",    c.davisRainMaxPkt), 4);
    ok &= checkWrite   ("dvrmin",      prefs.putInt    ("dvrmin",    c.davisRainMaxMin), 4);
    ok &= checkWrite   ("dvbucket",    prefs.putInt    ("dvbucket",  c.davisBucket), 4);
    ok &= checkWrite   ("dvmodel",     prefs.putInt    ("dvmodel",   c.davisModel), 4);
    ok &= checkWrite   ("dvsniff",     prefs.putInt    ("dvsniff",   c.davisSniffer), 4);
    ok &= checkWrite   ("dvraw",       prefs.putInt    ("dvraw",     c.davisRaw), 4);
    ok &= checkWrite   ("dvrawch",     prefs.putInt    ("dvrawch",   c.davisRawCh), 4);
    ok &= checkWrite   ("dvscan",      prefs.putInt    ("dvscan",    c.davisScanKhz), 4);
    ok &= checkWrite   ("dvafc",       prefs.putInt    ("dvafc",     c.davisAfc), 4);
    ok &= checkWrite   ("dvtable",     prefs.putInt    ("dvtable",   c.davisTable), 4);
    ok &= checkWrite   ("dvbw",        prefs.putInt    ("dvbw",      c.davisRxBw), 4);
    for (int i = 0; i < SV_COUNT && !gCmPending; i++) {   // until the migration ran, the old keys are the only copy
        char key[8]; snprintf(key, sizeof(key), "sref%d", i);
        ok &= checkWriteStr(key, prefs.putString(key, c.stationRef[i]), c.stationRef[i]);
    }
    ok &= checkWriteStr("swg",         prefs.putString("swg", c.windPartRef[0]), c.windPartRef[0]);
    ok &= checkWriteStr("swd",         prefs.putString("swd", c.windPartRef[1]), c.windPartRef[1]);
    for (int i = 0; i < DF_COUNT + DF_INPUT_SLOTS; i++) {
        char key[8];
        snprintf(key, sizeof(key), i < DF_COUNT ? "dfo%d" : "dfi%d", i < DF_COUNT ? i : i - DF_COUNT);
        const char* v = i < DF_COUNT ? c.derivedRef.own[i] : c.derivedRef.in[i - DF_COUNT];
        ok &= checkWriteStr(key, prefs.putString(key, v), v);
    }
    ok &= checkWrite   ("windoff",     prefs.putInt    ("windoff",  c.windDirOffsetDeg), 4);
    ok &= checkWrite   ("windunit",    prefs.putInt    ("windunit", c.windUnitMs), 4);
    ok &= checkWrite   ("cbunit",      prefs.putInt    ("cbunit",   c.cloudBaseFt), 4);
    ok &= checkWrite   ("winden",      prefs.putInt    ("winden",   c.windEn), 4);
    ok &= checkWrite   ("rainen",      prefs.putInt    ("rainen",   c.rainEn), 4);
    ok &= checkWrite   ("rainpersist", prefs.putInt    ("rainpersist", c.rainPersist), 4);
    ok &= checkWrite   ("lipoen",      prefs.putInt    ("lipoen",   c.lipoEn), 4);
    ok &= checkWrite   ("lipocut",     prefs.putInt    ("lipocut",  c.lipoCutoffCv), 4);
    ok &= checkWrite   ("debugmode",   prefs.putInt    ("debugmode", c.debugMode), 4);
    ok &= checkWrite   ("cpufreq",     prefs.putInt    ("cpufreq",  c.cpuFreqMhz), 4);
    ok &= checkWrite   ("payfmt",      prefs.putInt    ("payfmt",   c.payloadFormat), 4);
    ok &= checkWrite   ("lwwide",      prefs.putInt    ("lwwide",   c.lwWide), 4);
    ok &= checkWrite   ("lwnet",       prefs.putInt    ("lwnet",    c.lwNet), 4);
    ok &= checkWrite   ("unitsys",     prefs.putInt    ("unitsys",  c.unitSystem), 4);
    ok &= checkWrite   ("rainmmtip",   prefs.putFloat  ("rainmmtip", c.rainMmPerTip), 4);
    ok &= checkWrite   ("windmspp",    prefs.putFloat  ("windmspp",  c.windMsPerPps), 4);
    ok &= checkWrite   ("sunmethod",   prefs.putInt    ("sunmethod", c.sunMethod), 4);
    ok &= checkWrite   ("luxf",        prefs.putInt    ("luxf",     c.sunLuxFactor10), 4);
    ok &= checkWrite   ("windh",       prefs.putInt    ("windh",     c.windHeight10), 4);
    ok &= checkWrite   ("pressred",    prefs.putInt    ("pressred",  c.pressReduction), 4);
    ok &= checkWrite   ("dispmode",    prefs.putInt    ("dispmode",  c.dispMode), 4);
    ok &= checkWrite   ("dispmin",     prefs.putInt    ("dispmin",   c.dispMinutes), 4);
    ok &= checkWrite   ("dispscr",     prefs.putInt    ("dispscr",   c.dispScreens), 4);
    ok &= checkWrite   ("disprot",     prefs.putInt    ("disprot",   c.dispRotateSec), 4);
    ok &= checkWrite   ("dispcon",     prefs.putInt    ("dispcon",   c.dispContrast), 4);
    ok &= checkWrite   ("dispnf",      prefs.putInt    ("dispnf",    c.dispNightFrom), 4);
    ok &= checkWrite   ("dispflip",    prefs.putInt    ("dispflip",  c.dispFlip), 4);
    ok &= checkWrite   ("measec",      prefs.putInt    ("measec",    c.measureSec), 4);
    ok &= checkWrite   ("dispbat",     prefs.putInt    ("dispbat",   c.dispBattery), 4);
    ok &= checkWrite   ("displed",     prefs.putInt    ("displed",   c.dispLed), 4);
    ok &= checkWrite   ("svmode",      prefs.putInt    ("svmode",    c.saverMode), 4);
    ok &= checkWrite   ("svmin",       prefs.putInt    ("svmin",     c.saverMin), 4);
    ok &= checkWrite   ("svsec",       prefs.putInt    ("svsec",     c.saverSec), 4);
    if (!gNetOldPending) {   // until the 4.0.x key fields are converted, the old blob is the only copy of them
        std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[1 + sizeof(c.net)]);
        if (b) {
            b[0] = STORED_NETWORK_SENSORS_VERSION;
            memcpy(b.get() + 1, c.net, sizeof(c.net));
            ok &= checkWrite("netsens2", prefs.putBytes("netsens2", b.get(), 1 + sizeof(c.net)), 1 + sizeof(c.net));   // "netsens" goes with cmOldKeysCommit()
        } else ok = false;
    }
    for (int i = 0; i < OLED_CUSTOM_COUNT; i++) {
        char key[8], s[400];
        snprintf(key, sizeof(key), "dcus%d", i);
        oledCustomPack(c.dispCustom[i], s, sizeof(s));
        ok &= checkWriteStr(key, prefs.putString(key, s), s);
    }
    ok &= checkWrite   ("dispnt",      prefs.putInt    ("dispnt",    c.dispNightTo), 4);
    ok &= checkWriteStr("rfcal2",      prefs.putString ("rfcal2",    c.rfCal), c.rfCal);   // the presets / AD calibration only; the corrections are values
    ok &= checkWriteStr("rfnames",     prefs.putString ("rfnames",   c.rfNames), c.rfNames);
    ok &= checkWriteStr("rfminrssi",   prefs.putString ("rfminrssi", rfMinRssi), rfMinRssi);
    for (int i = 0; i < 4; i++) {
        char key[8]; snprintf(key, sizeof(key), "ain%d", i);
        ok &= checkWriteStr(key, prefs.putString(key, c.ain[i]), c.ain[i]);
    }
    ok &= checkWrite   ("inashunt",    prefs.putInt    ("inashunt",  c.inaShuntMohm), 4);
    ok &= checkWrite   ("winddirtyp",  prefs.putInt    ("winddirtyp", c.windDirSensorType), 4);
    ok &= checkWrite   ("wdcalcnt",    prefs.putInt    ("wdcalcnt",  c.windDirCalCount), 4);
    ok &= checkWrite   ("wdcaladc",    prefs.putBytes  ("wdcaladc",  c.windDirCalAdc, sizeof(c.windDirCalAdc)), sizeof(c.windDirCalAdc));
    ok &= checkWrite   ("wdcaldeg",    prefs.putBytes  ("wdcaldeg",  c.windDirCalDeg, sizeof(c.windDirCalDeg)), sizeof(c.windDirCalDeg));
    ok &= checkWrite   ("deveui",      prefs.putULong64("deveui",   c.devEui), 8);
    ok &= checkWrite   ("joineui",     prefs.putULong64("joineui",  c.joinEui), 8);
    ok &= checkWrite   ("appkey",      prefs.putBytes  ("appkey",   c.appKey, 16), 16);
    ok &= checkWriteStr("region",      prefs.putString ("region",   c.region), c.region);

    ok &= checkWrite   ("loraen",      prefs.putInt    ("loraen",   c.loraEn), 4);
    ok &= checkWrite   ("lowpower",    prefs.putInt    ("lowpower", c.lowPowerEn), 4);
    ok &= checkWrite   ("vanesave",    prefs.putInt    ("vanesave", c.vanePowerSave), 4);
    ok &= checkWrite   ("wifien",      prefs.putInt    ("wifien",   c.wifiEn), 4);
    ok &= checkWrite   ("mqtten",      prefs.putInt    ("mqtten",   c.mqttEn), 4);
    ok &= checkWrite   ("webapien",    prefs.putInt    ("webapien", c.webApiEn), 4);
    ok &= checkWrite   ("mqttctrlen",  prefs.putInt    ("mqttctrlen", c.mqttCtrlEn), 4);
    ok &= checkWrite   ("outrx",       prefs.putInt    ("outrx",    c.outRxMask), 4);
    ok &= checkWrite   ("mqttpv",      prefs.putInt    ("mqttpv",   c.mqttPerValue), 4);
    ok &= checkWrite   ("mqttpvr",     prefs.putInt    ("mqttpvr",  c.mqttPvRetain), 4);
    ok &= checkWrite   ("hadisc",      prefs.putInt    ("hadisc",   c.haDiscEn), 4);
    ok &= checkWrite   ("hasys",       prefs.putInt    ("hasys",    c.haSystemEn), 4);
    ok &= checkWrite   ("httpsen",     prefs.putInt    ("httpsen",  c.httpsEn), 4);
    ok &= checkWrite   ("httpport",    prefs.putInt    ("httpport", c.httpPortMode), 4);
    ok &= checkWriteStr("devname",     prefs.putString ("devname",    c.deviceName), c.deviceName);
    ok &= checkWrite   ("staticipen",  prefs.putInt    ("staticipen", c.staticIpEn), 4);
    ok &= checkWriteStr("staticip",    prefs.putString ("staticip",   c.staticIp), c.staticIp);
    ok &= checkWriteStr("staticgw",    prefs.putString ("staticgw",   c.staticGateway), c.staticGateway);
    ok &= checkWriteStr("staticsn",    prefs.putString ("staticsn",   c.staticSubnet), c.staticSubnet);
    ok &= checkWriteStr("staticdns",   prefs.putString ("staticdns",  c.staticDns), c.staticDns);
    ok &= checkWrite   ("apmode",      prefs.putInt    ("apmode",   c.apMode), 4);
    ok &= checkWriteStr("apssid",      prefs.putString ("apssid",     c.apSsid), c.apSsid);
    ok &= checkWriteStr("appass",      prefs.putString ("appass",     c.apPass), c.apPass);
    ok &= checkWrite   ("apchan",      prefs.putInt    ("apchan",   c.apChannel), 4);
    ok &= checkWriteStr("mqtthost",    prefs.putString ("mqtthost",   c.mqttHost), c.mqttHost);
    ok &= checkWrite   ("mqttport",    prefs.putInt    ("mqttport", c.mqttPort), 4);
    ok &= checkWriteStr("mqttuser",    prefs.putString ("mqttuser",   c.mqttUser), c.mqttUser);
    ok &= checkWriteStr("mqttpass",    prefs.putString ("mqttpass",   c.mqttPass), c.mqttPass);
    ok &= checkWriteStr("mqtttopic",   prefs.putString ("mqtttopic",  c.mqttTopic), c.mqttTopic);
    ok &= checkWrite   ("mqtttls",     prefs.putInt    ("mqtttls",  c.mqttTlsMode), 4);
    ok &= checkWriteStr("mqttcacert",  prefs.putString ("mqttcacert", c.mqttCaCert), c.mqttCaCert);
    ok &= checkWrite   ("loxen",       prefs.putInt    ("loxen",    c.loxEn), 4);
    ok &= checkWriteStr("loxhost",     prefs.putString ("loxhost",  c.loxHost), c.loxHost);
    ok &= checkWrite   ("loxport",     prefs.putInt    ("loxport",  c.loxPort), 4);
    ok &= checkWriteStr("loxprefix",   prefs.putString ("loxprefix", c.loxPrefix), c.loxPrefix);
    ok &= checkWrite   ("loxsec",      prefs.putInt    ("loxsec",   c.loxSec), 4);
    ok &= checkWriteStr("webadminpw",  prefs.putString ("webadminpw", c.webAdminPass), c.webAdminPass);

    ok &= checkWriteStr("tz",          prefs.putString ("tz",         c.timeZone), c.timeZone);
    ok &= checkWriteStr("ntpserver",   prefs.putString ("ntpserver",  c.ntpServer), c.ntpServer);
    ok &= checkWriteStr("sysloghost",  prefs.putString ("sysloghost", c.syslogHost), c.syslogHost);
    ok &= checkWriteStr("lat",         prefs.putString ("lat",        c.latitude), c.latitude);
    ok &= checkWriteStr("lon",         prefs.putString ("lon",        c.longitude), c.longitude);
    ok &= checkWrite   ("gnssen",      prefs.putInt    ("gnssen",   c.gnssEn), 4);
    ok &= checkWrite   ("gnssbaud",    prefs.putInt    ("gnssbaud", c.gnssBaud), 4);
    ok &= checkWrite   ("gnsstime",    prefs.putInt    ("gnsstime", c.gnssTime), 4);
    ok &= checkWrite   ("gnssloc",     prefs.putInt    ("gnssloc",  c.gnssLoc), 4);
    ok &= checkWriteStr("awkuser",     prefs.putString ("awkuser",    c.awekasUser), c.awekasUser);
    ok &= checkWriteStr("awkpass",     prefs.putString ("awkpass",    c.awekasPass), c.awekasPass);
    ok &= checkWrite   ("awkint",      prefs.putInt    ("awkint",     c.awekasIntervalSec), 4);
    ok &= checkWrite   ("xsnz",        prefs.putInt    ("xsnz",       c.extraSnowZeroMm), 4);
    for (int i = 0; i < BS_PROBES; i++) {   // board sensors (board_sensors.h)
        char k[8];
        snprintf(k, sizeof(k), "pr%d", i); ok &= checkWrite(k, prefs.putULong64(k, c.probeRom[i]), 8);
    }
    ok &= checkWriteStr("wuid",        prefs.putString ("wuid",       c.wuStationId), c.wuStationId);
    ok &= checkWriteStr("wukey",       prefs.putString ("wukey",      c.wuStationKey), c.wuStationKey);
    ok &= checkWrite   ("wuint",       prefs.putInt    ("wuint",      c.wuIntervalSec), 4);
    ok &= checkWriteStr("wcid",        prefs.putString ("wcid",       c.wcloudId), c.wcloudId);
    ok &= checkWriteStr("wckey",       prefs.putString ("wckey",      c.wcloudKey), c.wcloudKey);
    ok &= checkWrite   ("wcint",       prefs.putInt    ("wcint",      c.wcloudIntervalSec), 4);
    ok &= checkWriteStr("wnpid",       prefs.putString ("wnpid",      c.wnetproId), c.wnetproId);
    ok &= checkWriteStr("wnpkey",      prefs.putString ("wnpkey",     c.wnetproKey), c.wnetproKey);
    ok &= checkWrite   ("wnpint",      prefs.putInt    ("wnpint",     c.wnetproIntervalSec), 4);
    ok &= checkWriteStr("hwaid",       prefs.putString ("hwaid",      c.hwaId), c.hwaId);
    ok &= checkWriteStr("hwapw",       prefs.putString ("hwapw",      c.hwaPass), c.hwaPass);
    ok &= checkWrite   ("hwaint",      prefs.putInt    ("hwaint",     c.hwaIntervalSec), 4);
    ok &= checkWriteStr("windyid",     prefs.putString ("windyid",    c.windyId), c.windyId);
    ok &= checkWriteStr("windypw",     prefs.putString ("windypw",    c.windyPass), c.windyPass);
    ok &= checkWrite   ("windyint",    prefs.putInt    ("windyint",   c.windyIntervalSec), 4);
    ok &= checkWriteStr("osemid",      prefs.putString ("osemid",     c.osemBoxId), c.osemBoxId);
    ok &= checkWriteStr("osemtok",     prefs.putString ("osemtok",    c.osemToken), c.osemToken);
    ok &= checkWriteStr("osemmap",     prefs.putString ("osemmap",    c.osemSensors), c.osemSensors);
    ok &= checkWrite   ("osemint",     prefs.putInt    ("osemint",    c.osemIntervalSec), 4);
    ok &= checkWriteStr("wowid",       prefs.putString ("wowid",      c.wowSiteId), c.wowSiteId);
    ok &= checkWriteStr("wowpin",      prefs.putString ("wowpin",     c.wowPin), c.wowPin);
    ok &= checkWrite   ("wowint",      prefs.putInt    ("wowint",     c.wowIntervalSec), 4);
    ok &= checkWriteStr("cwopcall",    prefs.putString ("cwopcall",   c.cwopCall), c.cwopCall);
    ok &= checkWrite   ("cwoppass",    prefs.putInt    ("cwoppass",   c.cwopPasscode), 4);
    ok &= checkWriteStr("cwopsrv",     prefs.putString ("cwopsrv",    c.cwopServer), c.cwopServer);
    ok &= checkWrite   ("cwopint",     prefs.putInt    ("cwopint",    c.cwopIntervalSec), 4);
    ok &= checkWrite   ("updchk",      prefs.putBool   ("updchk",     c.updateCheckEn), 1);
    ok &= checkWrite   ("updbeta",     prefs.putBool   ("updbeta",    c.updateBeta), 1);
    ok &= checkWriteStr("updurl",      prefs.putString ("updurl",     c.updateUrl), c.updateUrl);
    ok &= checkWrite   ("uiflash",     prefs.putBool   ("uiflash",    c.uiFlashEn), 1);
    ok &= checkWrite   ("uiage",       prefs.putBool   ("uiage",      c.uiAgeEn), 1);

    ok &= checkWrite   ("influxen",    prefs.putInt    ("influxen",   c.influxEn), 4);
    ok &= checkWriteStr("influxurl",   prefs.putString ("influxurl",  c.influxUrl), c.influxUrl);
    ok &= checkWriteStr("influxtok",   prefs.putString ("influxtok",  c.influxToken), c.influxToken);
    ok &= checkWriteStr("influxmeas",  prefs.putString ("influxmeas", c.influxMeasurement), c.influxMeasurement);
    ok &= checkWrite   ("influxint",   prefs.putInt    ("influxint",  c.influxIntervalSec), 4);

    ok &= checkWrite   ("ultxen",      prefs.putInt    ("ultxen",     c.linkTxEn), 4);
    ok &= checkWrite   ("ultxsec",     prefs.putInt    ("ultxsec",    c.linkTxSec), 4);
    ok &= checkWrite   ("ultxsf",      prefs.putInt    ("ultxsf",     c.linkTxSf), 4);
    ok &= checkWrite   ("ultxdbm",     prefs.putInt    ("ultxdbm",    c.linkTxDbm), 4);
    ok &= checkWriteStr("ultxkey",     prefs.putString ("ultxkey",    c.linkTxKey), c.linkTxKey);

    ok &= checkWrite   ("weewxen",     prefs.putBool   ("weewxen",    c.weewxEn), 1);
    ok &= checkWrite   ("weewxint",    prefs.putInt    ("weewxint",   c.weewxIntervalMin), 4);
    ok &= checkWrite   ("weewxdays",   prefs.putInt    ("weewxdays",  c.weewxDays), 4);
    ok &= checkWrite   ("weewxfdays",  prefs.putInt    ("weewxfdays", c.weewxFlashDays), 4);
    ok &= checkWrite   ("weewxpers",   prefs.putBool   ("weewxpers",  c.weewxPersist), 1);

    ok &= checkWrite   ("auxainen",    prefs.putInt    ("auxainen",   c.auxAinEn), 4);
    ok &= checkWrite   ("auxainscale", prefs.putFloat  ("auxainscale", c.auxAinScale), 4);
    ok &= checkWrite   ("auxpulseen",  prefs.putInt    ("auxpulseen", c.auxPulseEn), 4);
    ok &= checkWrite   ("wind2",       prefs.putInt    ("wind2",      c.wind2Mode), 4);
    ok &= checkWrite   ("wind2off",    prefs.putInt    ("wind2off",   c.wind2DirOffsetDeg), 4);
    ok &= checkWrite   ("heatmode",    prefs.putInt    ("heatmode",   c.heaterMode), 4);
    ok &= checkWrite   ("heatduty",    prefs.putInt    ("heatduty",   c.heaterDutyPct), 4);
    ok &= checkWrite   ("heatbelow",   prefs.putInt    ("heatbelow",  c.heaterOnBelowDc), 4);
    ok &= checkWrite   ("heatminduty", prefs.putInt    ("heatminduty", c.heaterMinDutyPct), 4);
    ok &= checkWrite   ("heatfull",    prefs.putInt    ("heatfull",   c.heaterFullBelowDc), 4);
    ok &= checkWrite   ("fanmode",     prefs.putInt    ("fanmode",    c.fanMode), 4);
    ok &= checkWrite   ("fanduty",     prefs.putInt    ("fanduty",    c.fanDutyPct), 4);
    ok &= checkWrite   ("fanabove",    prefs.putInt    ("fanabove",   c.fanOnAboveDc), 4);
    ok &= checkWrite   ("fanminpv",    prefs.putInt    ("fanminpv",   c.fanMinPvW), 4);
    ok &= checkWrite   ("tachoen",     prefs.putInt    ("tachoen",    c.tachoEn), 4);
    ok &= checkWrite   ("tachoppr",    prefs.putInt    ("tachoppr",   c.tachoPpr), 4);
    ok &= checkWrite   ("vedirecten",  prefs.putInt    ("vedirecten", c.veDirectEn), 4);
    ok &= checkWrite   ("outminbatt",  prefs.putInt    ("outminbatt", c.outMinBattDv), 4);
    ok &= checkWrite   ("uven",        prefs.putInt    ("uven", c.uvEn), 4);
    ok &= checkWrite   ("uvscale",     prefs.putFloat  ("uvscale", c.uvAinScale), 4);
    ok &= checkWrite   ("uvindexen",   prefs.putInt    ("uvindexen", c.uvIndexEn), 4);
    ok &= checkWrite   ("uvcal",       prefs.putInt    ("uvcal", c.uvCalibrated), 4);
    ok &= checkWrite   ("uvslope",     prefs.putFloat  ("uvslope", c.uvIndexSlope), 4);
    ok &= checkWrite   ("uvoffset",    prefs.putFloat  ("uvoffset", c.uvIndexOffset), 4);
    ok &= checkWrite   ("cfgver",      prefs.putUChar  ("cfgver",   STORED_CONFIG_VERSION), 1);   // storage_layout.h
    ok &= lsSave(prefs);   // the logical sensor table is saved with every settings save
    ok &= vmSave(prefs);   // and the value table (value_meta.h)
    ok &= vwmSave(prefs);  // and the views selected for the outputs (view_meta.h)
    ok &= orefsSave(prefs);   // and the references of the fixed outputs' fields (out_fields.h)
    ok &= wxFreeSave(prefs);  // and the free WeeWX columns (weewx_free.h)
    ok &= histCfgSave(prefs);   // the recorded values and the dashboard (hist_sample.h), likewise
    ok &= vwCfgSave(prefs);     // the sliding windows of the views (view_state.h), likewise
    ok &= vsSettingsSave(prefs);   // the virtual sensors (vs_store.h), likewise
    ok &= compSettingsSave(prefs);   // the computed sensors (computed.h), likewise
    return ok;
}

// ---- logical sensor table (lsensors.h): NVS blob "lsens", same namespace
// (a factory reset clears it too). Written by saveConfig() when it changed.
uint32_t lsRandom() { return esp_random(); }

// The lock of the sensor table, the value metadata and the computed store (tables_lock.h; scheme: lsensors.h, "concurrent access"). Created during
// static construction like the other mutexes here, so it exists before any
// task runs. Recursive: a writer may call helpers that lock again.
static SemaphoreHandle_t lsMutex = xSemaphoreCreateRecursiveMutex();
void tablesLock()   { lockTakeRecursive(lsMutex, "tables"); }   // the order check is in TablesGuard (tables_lock.h)
void tablesUnlock() { xSemaphoreGiveRecursive(lsMutex); }

// One table blob ("lsens"): packed under the lock, written without it; unchanged = no flash write.
static bool tableSave(Preferences& prefs, const char* key, const LogicalSensorTable& table)
{
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[LS_BLOB_MAX]);
    if (!b) return false;
    size_t n;
    { TablesGuard g; n = lsPack(table, b.get(), LS_BLOB_MAX); }   // packed under the lock, written without it
    return blobSave(prefs, key, b.get(), n);
}

// Reads a table blob into t (lsUnpack() takes version 2 and the 4.0.x version 1 itself). false = none stored;
// an unreadable one leaves t empty (and says so).
static bool tableRead(Preferences& prefs, const char* key, LogicalSensorTable& t)
{
    BlobRaw r(prefs, key);
    if (!r.ok()) return false;
    if (!lsUnpack(t, r.data(), r.size())) dbgSerial.printf("Config: sensor table '%s' of an unknown layout - starting empty.\n", key);
    return true;
}

static bool lsSave(Preferences& prefs)
{
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[LS_BLOB_MAX]);
    if (!b) return false;
    size_t n = 0;
    lsWithTable([&](const LogicalSensorTable& t) { n = lsPack(t, b.get(), LS_BLOB_MAX); });   // packed under the lock, written without it
    return n && blobSave(prefs, "lsens", b.get(), n);
}

// Names and custom IDs of the 4.0.x / early ivo keys pn<i> pi<i> (probe slots) cn<i> ci<i> (chips): taken over once
// into the entries that still have the defaults, then the old keys are removed (so a field the user clears stays clear).
static void bsImportOld()
{
    struct Old { char name[LS_DISPLAY_NAME_MAX + 1]; char id[BS_ID_MAX + 1]; bool any; } old[BT_COUNT] = {};
    bool found = false;
    Preferences prefs;
    if (!prefs.begin("config", false, "cfgdata")) return;
    for (int i = 0; i < BS_PROBES + AIR_CHIP_COUNT; i++) {   // probes and chips: the PCB entries are new
        const bool probe = i < BS_PROBES;
        const int n = probe ? i : i - BS_PROBES;
        char kn[8], ki[8];
        snprintf(kn, sizeof(kn), probe ? "pn%d" : "cn%d", n);
        snprintf(ki, sizeof(ki), probe ? "pi%d" : "ci%d", n);
        if (prefs.isKey(kn)) { prefs.getString(kn, old[i].name, sizeof(old[i].name)); prefs.remove(kn); old[i].any = found = true; }
        if (prefs.isKey(ki)) { prefs.getString(ki, old[i].id, sizeof(old[i].id)); prefs.remove(ki); old[i].any = found = true; }
    }
    prefs.end();
    if (!found) return;
    for (int i = 0; i < BS_PROBES + AIR_CHIP_COUNT; i++) {   // probes and chips: the PCB entries are new
        if (!old[i].any) continue;
        btAdoptOld(i, old[i].name, old[i].id);
    }
    Preferences w;
    if (w.begin("config", false, "cfgdata")) { lsSave(w); w.end(); }
}

// The logical sensor table (lsensors.h): the board block (board_table.h) first, the ★ entries after it.
void lsLoad()
{
    static_assert(LS_BLOB_MAX <= STORED_BLOB_READ_MAX, "lsens beyond the loaders' read ceiling");
    // unpacked into local tables (3 KB each, on the heap), put in place under the lock - never across NVS I/O
    std::unique_ptr<LogicalSensorTable> t(new (std::nothrow) LogicalSensorTable()), old(new (std::nothrow) LogicalSensorTable());
    if (!t || !old) return;
    bool haveOld = false;
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) {
        tableRead(prefs, "lsens", *t);
        haveOld = tableRead(prefs, "bsens", *old);   // ivo dev builds only - remove before merging ivo into main
        prefs.end();
    }
    if (haveOld) {   // ivo dev builds only - remove before merging ivo into main
        // the board sensors' own table (internal ID, custom ID, display name by board table ID): folded into the board block
        for (int i = 0; i < old->count(); i++) if (lsIsBoard((*old)[i]) && btIsBoardId((*old)[i].sourceId)) lsAppend(*t, (*old)[i]);
        Preferences w;
        if (w.begin("config", false, "cfgdata")) {
            if (tableSave(w, "lsens", *t)) w.remove("bsens");   // removed only once the entries are stored in "lsens"
            w.end();
        }
    }
    lsEdit([&](LogicalSensorTable& table) { table = *t; btEnsure(table, lsRandom); });
    bsImportOld();
}

// What the values mean / which go to the free outputs (value_meta.h): NVS blob "vmeta2" (version 2: a bit per output). The
// version 1 blob "vmeta" (the old flag) is read when there is no "vmeta2" and converted (the old flag = the four legacy bits); it
// is removed once the new form is saved (vmSave) - until then flashing the previous firmware back still finds it.
void vmLoad()
{
    static_assert(VM_BLOB_MAX <= STORED_BLOB_READ_MAX, "vmeta3 beyond the loaders' read ceiling");
    bool migrate = false;   // no version 3 blob yet: the 4.0.x corrections (rfcal gains, the calibration box) become values' corrections below
    std::unique_ptr<ValueMetaTable> t(new (std::nothrow) ValueMetaTable());
    if (!t) return;
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) {
        migrate = !prefs.isKey("vmeta3");
        const char* key = prefs.isKey("vmeta3") ? "vmeta3" : prefs.isKey("vmeta2") ? "vmeta2" : "vmeta";
        BlobRaw r(prefs, key, VM_BLOB_MAX);
        if (r.ok() && !vmUnpack(*t, r.data(), r.size()))
            dbgSerial.println("Config: value table of an unknown layout - starting empty.");
        prefs.end();
    }
    vmReplace(*t);
    if (migrate) {
        const int n = calMigrateRfList(gCfg.rfCal, sizeof(gCfg.rfCal));
        calMigrateStationBox();
        if (n) dbgSerial.printf("Config: corrections of %d wireless sensor%s are values' corrections now\n", n, n == 1 ? "" : "s");
    }
}

static bool vmSave(Preferences& prefs)
{
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[VM_BLOB_MAX]);
    if (!b) return false;
    size_t n = 0;
    vmEdit([&](ValueMetaTable& m) {
        vmPrune(m);   // sensors that are gone take their entries along
        n = vmPack(m, b.get(), VM_BLOB_MAX);
    });
    if (!n) return false;
    return blobSave(prefs, "vmeta3", b.get(), n);   // the old keys go with cmOldKeysCommit()
}

// The views selected for the free outputs (view_meta.h): NVS blob "vwmeta". Missing = none selected.
void vwmLoad()
{
    static_assert(VWM_BLOB_MAX <= STORED_BLOB_READ_MAX, "vwmeta beyond the loaders' read ceiling");
    std::unique_ptr<ViewMetaTable> t(new (std::nothrow) ViewMetaTable());
    if (!t) return;
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) {
        if (prefs.isKey("vwmeta")) {
            BlobRaw r(prefs, "vwmeta", VWM_BLOB_MAX);
            if (r.ok() && !vwmUnpack(*t, r.data(), r.size())) dbgSerial.println("Config: view selection of an unknown layout - starting empty.");
        }
        prefs.end();
    }
    vwmReplace(*t);
}

static bool vwmSave(Preferences& prefs)
{
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[VWM_BLOB_MAX]);
    std::unique_ptr<ViewMetaTable> t(new (std::nothrow) ViewMetaTable());
    if (!b || !t) return false;
    vwmPruneNode();   // sensors that are gone take their views along
    vwmSnapshot(*t);
    if (!t->n) { if (prefs.isKey("vwmeta")) prefs.remove("vwmeta"); return true; }
    const size_t n = vwmPack(*t, b.get(), VWM_BLOB_MAX);
    return n && blobSave(prefs, "vwmeta", b.get(), n);
}

// The references of the fixed outputs' fields (out_fields.h) that differ from the default: NVS blob "orefs". A missing blob means the
// first start with this layout: the extra values of the 4.0.x settings (keys xsrc0..16) are
// converted once by configMigrateExtraRefs() after the sensor table and the air chips are known; until then no save writes "orefs"
// (the boot migrations before it save the settings: a stored "orefs" would skip the conversion at the next start). The old keys go
// with cmOldKeysArm().
static bool gOrefsMissing = false;

void orefsLoad()
{
    static_assert(OF_BLOB_MAX <= STORED_BLOB_READ_MAX, "orefs beyond the loaders' read ceiling");
    gOrefsMissing = true;
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return;
    if (prefs.isKey("orefs")) {
        BlobRaw r(prefs, "orefs", OF_BLOB_MAX);
        gOrefsMissing = false;
        if (r.ok() && !orefsUnpackNode(r.data(), r.size())) dbgSerial.println("Config: output field references of an unknown layout - starting empty.");
    }
    wxFreeLoad(prefs);
    prefs.end();
}

static bool orefsSave(Preferences& prefs)
{
    if (gOrefsMissing) return true;   // not converted yet (configMigrateExtraRefs()): the xsrc keys are the only copy
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[OF_BLOB_MAX]);
    if (!b) return false;
    const size_t n = orefsPackNode(b.get(), OF_BLOB_MAX);
    if (!n) return false;
    return blobSave(prefs, "orefs", b.get(), n);   // the xsrc keys go with cmOldKeysCommit()
}

// The free WeeWX columns (weewx_free.h): NVS blob "wxfree", absent while no row is used. Loaded with orefsLoad().
static void wxFreeLoad(Preferences& prefs)
{
    static_assert(WX_FREE_BLOB_MAX <= STORED_BLOB_READ_MAX, "wxfree beyond the loaders' read ceiling");
    if (!prefs.isKey("wxfree")) return;
    BlobRaw r(prefs, "wxfree", WX_FREE_BLOB_MAX);
    if (r.ok() && !weewxFreeUnpackNode(r.data(), r.size())) dbgSerial.println("Config: free WeeWX columns of an unknown layout - starting empty.");
}

static bool wxFreeSave(Preferences& prefs)
{
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[WX_FREE_BLOB_MAX]);
    if (!b) return false;
    const size_t n = weewxFreePackNode(b.get(), WX_FREE_BLOB_MAX);
    if (!n) { if (prefs.isKey("wxfree")) prefs.remove("wxfree"); return true; }
    return blobSave(prefs, "wxfree", b.get(), n);
}

// The extra values' slots -> the fields of every target (config_migrate.h cmExtraRefs); the board chip and the probes by their
// table entries. `force`: also when orefs exist (the restore of an old backup that carries the xsrc fields).
void configApplyExtraRefs(bool force)
{
    if (!gOrefsMissing && !force) return;
    CmExtraIds ids;
    lsWithTable([&](const LogicalSensorTable& t) {
        svBoardEntry(SV_TEMP, t, srcBoardChips(), ids.board);
        for (int p = 0; p < 3; p++) {
            const int e = btFind(t, btIndexOfProbe(p));
            if (e >= 0) strlcpy(ids.probe[p], t[e].internalId, sizeof ids.probe[p]);
        }
    });
    std::unique_ptr<OutRefs> refs(new (std::nothrow) OutRefs());
    if (!refs) return;
    orefsSnapshot(*refs);
    const int n = cmExtraRefs(gLegacyExtra, ids, *refs);
    orefsReplace(*refs);
    gOrefsMissing = false;   // converted: "orefs" is written from now on
    dbgSerial.printf("Config: extra values converted to output field references (%d field%s)\n", n, n == 1 ? "" : "s");
    if (!force) saveConfig(gCfg);   // writes orefs (the settings POST saves itself)
}
void configMigrateExtraRefs() { configApplyExtraRefs(false); }

// ---- custom series (series.h): NVS string "series", same namespace. Not in
// Config (see series.h); loaded once at start, written by saveConfig().
void seriesLoad()
{
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return;
    // [version][the stored form, no terminator] (storage_layout.h)
    static_assert(SERIES_PACKED_MAX + 1 <= STORED_BLOB_READ_MAX, "series beyond the loaders' read ceiling");
    std::unique_ptr<char[]> str(new (std::nothrow) char[SERIES_PACKED_MAX + 1]);
    if (str) {
        str[0] = '\0';
        BlobLoad l(prefs, "series", SF_SERIES, STORED_SERIES_VERSION, 0, SERIES_PACKED_MAX);   // also longer than today's form: an older layout for the hook
        if (l.ok() && l.size() <= SERIES_PACKED_MAX) { memcpy(str.get(), l.payload(), l.size()); str[l.size()] = '\0'; }
        seriesUnpackLocked(str.get());
    }
    prefs.end();
}

// ---- recorded values and dashboard (hist_sample.h): NVS blobs "histvals" and "dash", same namespace, PSRAM copies. An empty list
// is not written (a reset clears the namespace: the defaults are made at the next start, configMigrateHistory()).
static bool histCfgSave(Preferences& prefs)
{
    constexpr size_t cap = DASH_BLOB_MAX > HC_BLOB_MAX ? DASH_BLOB_MAX : HC_BLOB_MAX;
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[cap]);
    if (!b) return false;
    bool ok = true;
    size_t n = histCfgPackLocked(b.get(), cap);
    if (n > 2 && b[1] > 0) ok &= blobSave(prefs, "histvals", b.get(), n);
    n = dashCfgPackLocked(b.get(), cap);
    if (n > 2) ok &= blobSave(prefs, "dash", b.get(), n);
    return ok;
}

// The windows of the views (view_state.h): NVS blob "vwcfg". Missing = the defaults (mdViews), made at the first start.
static bool gVwCfgStored = false;
static bool vwCfgSave(Preferences& prefs)
{
    if (!gVwCfgStored) return true;   // not loaded / defaulted yet: an empty list would count as stored
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[VW_BLOB_MAX]);
    std::unique_ptr<ViewCfg> c(new (std::nothrow) ViewCfg());
    if (!b || !c) return false;
    vwCfgRead(*c);
    const size_t n = vwCfgPack(*c, b.get(), VW_BLOB_MAX);
    return n < 2 || blobSave(prefs, "vwcfg", b.get(), n);
}
void vwCfgLoad()
{
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return;
    BlobRaw r(prefs, "vwcfg", VW_BLOB_MAX);
    if (r.ok()) {
        std::unique_ptr<ViewCfg> c(new (std::nothrow) ViewCfg());
        if (c && vwCfgUnpack(*c, r.data(), r.size())) { vwCfgWrite(*c); gVwCfgStored = true; }
        else dbgSerial.println("Config: sliding views of an unknown layout - defaults.");
    }
    prefs.end();
}
// Once, when no "vwcfg" is stored: the default windows (after the sensor table is loaded).
void vwCfgDefaults()
{
    if (gVwCfgStored) return;
    std::unique_ptr<ViewCfg> c(new (std::nothrow) ViewCfg());
    if (!c) return;
    lsWithTable([&](const LogicalSensorTable& t) { mdViews(*c, t); });
    vwCfgWrite(*c);
    gVwCfgStored = true;
}

// Loads both at start (before historyConfigure()); a missing key leaves the list empty (configMigrateHistory() fills it).
static bool gHistCfgStored = false;
void histCfgLoad()
{
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return;
    static_assert(HC_BLOB_MAX <= STORED_BLOB_READ_MAX && DASH_BLOB_MAX <= STORED_BLOB_READ_MAX, "beyond the loaders' read ceiling");
    {
        BlobRaw r(prefs, "histvals", HC_BLOB_MAX);
        if (r.ok()) {
            if (histCfgUnpackLocked(r.data(), r.size())) gHistCfgStored = true;
            else dbgSerial.println("Config: recorded values of an unknown layout - defaults.");
        }
    }
    {
        BlobRaw r(prefs, "dash", DASH_BLOB_MAX);
        if (r.ok() && !dashCfgUnpackLocked(r.data(), r.size()))
            dbgSerial.println("Config: dashboard of an unknown layout - empty.");
    }
    prefs.end();
}

// Once, when no "histvals" is stored (4.0.x upgrade, a new node, a reset): the default recorded values and dashboard (H8 / H16)
// and - with a "series" key of 4.0.x - one recorded value + chart per used series (cmSeries()), the sensors' out flags, the
// {series_<n>} placeholders of the alarm texts and custom uploads, the "histmig" mapping for the history tier conversion.
void configMigrateHistory()
{
    if (gHistCfgStored) return;
    std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    if (!h || !d) return;
    histCfgDefaults(*h, *d);
    bool hadSeries = false;
    {
        Preferences prefs;
        if (prefs.begin("config", true, "cfgdata")) { hadSeries = prefs.isKey("series"); prefs.end(); }
    }
    char notes[400] = "";
    int nSer = 0, nNotes = 0;
    if (hadSeries) {
        std::unique_ptr<SeriesDef[]> defs(new (std::nothrow) SeriesDef[SERIES_MAX]);
        std::unique_ptr<HistMigSeries[]> map(new (std::nothrow) HistMigSeries[HIST_MIG_SERIES_MAX]);
        if (defs && map) {
            { SeriesGuard g; for (int i = 0; i < SERIES_MAX; i++) defs[i] = seriesDefs()[i]; }
            const AirMask chips = srcBoardChips();
            lsWithTable([&](const LogicalSensorTable& t) {
                nNotes = cmSeries(defs.get(), t, chips, *h, *d, map.get(), nSer, notes, sizeof notes, hcResolve);
                vmEdit([&](ValueMetaTable& m) { cmSeriesMeta(defs.get(), t, chips, m); });
            });
            // the texts with {series_<n>}
            int kept = 0, done = 0;
            char buf[300];
            {
                // a copy of the sensor table under its lock; the alarm / upload locks are taken after it is released
                std::unique_ptr<LogicalSensorTable> tab(new (std::nothrow) LogicalSensorTable());
                if (!tab) return;
                lsSnapshotTable(*tab);
                auto fix = [&](char* s, size_t cap) {
                    if (!strstr(s, "{series_")) return false;
                    done += cmSeriesPlaceholders(defs.get(), *tab, chips, s, buf, cap < sizeof buf ? cap : sizeof buf, &kept);
                    if (strcmp(buf, s)) { strlcpy(s, buf, cap); return true; }
                    return false;
                };
                alarmsLock();
                bool any = false;
                AlarmRule* r = alarmsRules();
                for (int i = 0; i < ALARM_RULES; i++) any |= fix(r[i].msg, sizeof r[i].msg) | fix(r[i].clearMsg, sizeof r[i].clearMsg);
                AlarmChannels& ch = alarmsChannels();
                any |= fix(ch.whUrl, sizeof ch.whUrl) | fix(ch.whBody, sizeof ch.whBody);
                if (any) alarmsSave();
                alarmsUnlock();
                customUploadLock();
                bool cu = false;
                CustomUpload* u = customUploads();
                for (int i = 0; i < CUSTOM_UPLOADS; i++) cu |= fix(u[i].url, sizeof u[i].url) | fix(u[i].body, sizeof u[i].body);
                if (cu) customUploadSave();
                customUploadUnlock();
            }
            if (done || kept) dbgSerial.printf("Config: %d {series_<n>} placeholder%s rewritten, %d kept (not expressible - edit by hand)\n", done, done == 1 ? "" : "s", kept);
            if (nSer) {
                std::unique_ptr<uint8_t[]> mb(new (std::nothrow) uint8_t[HIST_MIG_BLOB_MAX]);   // ~1.9 KB: not on the stack
                const size_t mn = mb ? histMigPack(map.get(), nSer, mb.get(), HIST_MIG_BLOB_MAX) : 0;
                Preferences prefs;
                if (mn && prefs.begin("config", false, "cfgdata")) { blobSave(prefs, "histmig", mb.get(), mn); prefs.end(); }
            }
        }
    }
    histCfgWrite(*h);
    dashCfgWrite(*d);
    saveConfig(gCfg);   // histvals, dash, vmeta
    if (hadSeries) {
        { SeriesGuard g; seriesUnpackLocked(""); }
        // the "series" key stays until the converted history is saved (cmHistoryConverted(), config_oldkeys.h); "histmig" stays for good (a 4.0.x history backup)
        dbgSerial.printf("Config: custom series converted to recorded values and charts (%d series, %d note%s)\n%s", nSer, nNotes, nNotes == 1 ? "" : "s", notes);
        strlcat(gCmNotes, notes, sizeof(gCmNotes));
    }
    gHistCfgStored = true;
}

// ---- virtual sensors (vs_store.h): NVS blob "vsens", same namespace (a
// factory reset clears it too). Not in Config; loaded once at start.
void vsSettingsLoad()
{
    VsSettings s;   // defaults: off
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) {
        static_assert(VS_BLOB_MAX <= STORED_BLOB_READ_MAX, "vsens beyond the loaders' read ceiling");
        BlobLoad l(prefs, "vsens", SF_VIRTUAL_SENSORS, STORED_VIRTUAL_SENSORS_VERSION, 0, VS_BLOB_MAX);   // also longer than VS_BLOB_MAX: an older layout for the hook
        if (l.storedLen() && (!l.ok() || !vsSettingsFromPayload(l.payload(), l.size(), s)))
            dbgSerial.println("Config: virtual sensor settings of an unknown layout - off.");
        prefs.end();
    }
    vsSettingsWrite(s);
}

static bool vsSettingsSave(Preferences& prefs)
{
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[VS_BLOB_MAX]);
    VsSettingsCopy cur = vsSettingsCopy();
    if (!b || !cur) return false;
    const size_t n = vsSettingsPack(*cur, b.get(), VS_BLOB_MAX);
    if (!n) return false;
    return blobSave(prefs, "vsens", b.get(), n);
}

// ---- computed values (computed.h): NVS blob "compvals", same namespace, in the PSRAM like the virtual sensors; loaded
// once at start. The 4.0.x blob "compsens" is read once by the migration (configMigrateComputed()) and removed.
void compSettingsLoad()
{
    std::unique_ptr<CompSettings> s(new (std::nothrow) CompSettings());   // defaults: no group, no value
    if (!s) return;
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) {
        gCompPending = prefs.isKey("compsens") && !prefs.isKey("compvals");   // 4.0.x: configMigrateComputed() converts it
        static_assert(COMP_BLOB_MAX <= STORED_BLOB_READ_MAX, "compvals beyond the loaders' read ceiling");
        BlobLoad l(prefs, "compvals", SF_COMPUTED_VALUES, STORED_COMPUTED_VALUES_VERSION, 0, COMP_BLOB_MAX);
        if (l.storedLen() && (!l.ok() || !compFromPayload(l.payload(), l.size(), *s)))
            dbgSerial.println("Config: computed value settings of an unknown layout - empty.");
        prefs.end();
    }
    compSettingsWrite(*s);
}

static bool compSettingsSave(Preferences& prefs)
{
    if (gCompPending) return true;   // until the 4.0.x computed sensors are converted, "compsens" is the only copy (and no "compvals" decides it)
    std::unique_ptr<uint8_t[]> b(new (std::nothrow) uint8_t[COMP_BLOB_MAX]);
    std::unique_ptr<CompSettings> cur(new (std::nothrow) CompSettings());
    if (!b || !cur) return false;
    compSettingsRead(*cur);
    const size_t n = compPack(*cur, b.get(), COMP_BLOB_MAX);
    if (!n) return false;
    return blobSave(prefs, "compvals", b.get(), n);
}

void saveRfProto(int proto)
{
    StorageWrite w("config");
    if (!w.ok()) {
        dbgSerial.println("Config save: storage sealed or NVS namespace 'config' not available - wireless sensor type not saved.");
        return;
    }
    Preferences& prefs = w.prefs();
    checkWrite("rfproto", prefs.putInt("rfproto", proto), 4);
}

void saveProbeSlots(const Config& c)
{
    StorageWrite w("config");
    if (!w.ok()) {
        dbgSerial.println("Config save: storage sealed or NVS namespace 'config' not available - DS18B20 slots not saved.");
        return;
    }
    Preferences& prefs = w.prefs();
    for (int i = 0; i < BS_PROBES; i++) {
        char k[8];
        snprintf(k, sizeof(k), "pr%d", i);
        checkWrite(k, prefs.putULong64(k, c.probeRom[i]), 8);
    }
}

void saveStationPosition(const Config& c, bool pos, bool alt, bool loc)
{
    StorageWrite w("config");
    if (!w.ok()) {
        dbgSerial.println("Config save: storage sealed or NVS namespace 'config' not available - GNSS position not saved.");
        return;
    }
    Preferences& prefs = w.prefs();
    if (pos) {
        checkWriteStr("lat", prefs.putString("lat", c.latitude), c.latitude);
        checkWriteStr("lon", prefs.putString("lon", c.longitude), c.longitude);
    }
    if (alt) checkWrite("altitude", prefs.putInt("altitude", c.altitudeM), 4);
    if (loc) checkWrite("gnssloc", prefs.putInt("gnssloc", c.gnssLoc), 4);
}

// IDs whose Home Assistant configs were published (ha_rf.h): written only
// when that set changes. Not part of Config (no setting), but in the same
// namespace, so a factory reset clears it too.
void loadHaRfIds(char* out, size_t len)
{
    if (!len) return;
    out[0] = '\0';
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return;
    if (prefs.isKey("harfids")) prefs.getString("harfids", out, len);
    prefs.end();
}

// The removal of the 4.0.x custom series entities (ha_discovery.cpp, series_1..32) went out once: key "haseries" in the same namespace.
bool haLegacySeriesDone()
{
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return false;
    const bool done = prefs.isKey("haseries") && prefs.getUChar("haseries", 0) != 0;
    prefs.end();
    return done;
}

void haLegacySeriesMarkDone()
{
    StorageWrite w("config");
    if (!w.ok()) return;   // not stored: the removals go out once more after the next start (harmless)
    w.prefs().putUChar("haseries", 1);
}

// The announced Home Assistant entities (ha_announced.h): NVS blob "haann". The old keys "harfids" / "haseen" are read once for the
// conversion (loadHaRfIds / loadHaGroupsSeen); cmOldKeysCommit() removes them once "haann" is stored.
size_t haAnnLoadBlob(uint8_t* out, size_t cap)
{
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return 0;
    size_t n = 0;
    {
        BlobRaw r(prefs, "haann", cap);
        if (r.ok() && r.size() <= cap) { memcpy(out, r.data(), r.size()); n = r.size(); }
    }
    prefs.end();
    return n;
}

bool haAnnSaveBlob(const uint8_t* data, size_t len)
{
    bool ok;
    {
        StorageWrite w("config");
        if (!w.ok()) {
            dbgSerial.println("Config save: storage sealed or NVS namespace 'config' not available - announced Home Assistant entities not saved.");
            return false;
        }
        ok = blobSave(w.prefs(), "haann", data, len);
    }
    if (ok) cmOldKeysCommit();   // the guard of "harfids" / "haseen" (config_oldkeys.h)
    return ok;
}

// Value groups announced to Home Assistant (ha_groups.h): written only when a
// group is seen for the first time; same namespace, so a reset clears it.
uint8_t loadHaGroupsSeen()
{
    Preferences prefs;
    if (!prefs.begin("config", true, "cfgdata")) return 0;
    const uint8_t v = prefs.isKey("haseen") ? prefs.getUChar("haseen", 0) : 0;
    prefs.end();
    return v;
}

