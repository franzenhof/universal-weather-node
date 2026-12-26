// Settings backup (src/settings_backup.cpp): header, format check, secret
// omission, value conversion and the restore comparison / round trip;
// version 2: the logical sensor table, version 1 read without its references.
#include "settings_backup.h"
#include "reset_in_place.h"
#include "settings_backup_values.h"
#include "board_table.h"
#include "view_meta.h"
#include "config_migrate.h"
#include <cassert>
#include <memory>
#include <cstring>
#include <string>

static bool sameSecret(const char* key, const char* v) { return !strcmp(key, "mqttpass") && !strcmp(v, "same"); }

int main()
{
    // a backup as web_api.cpp writes it (fields recorded from the settings page)
    JsonDocument b;
    backupHeader(b, "2.0.0", "garden", "2026-11-20", false);
    JsonObject s = b["settings"].to<JsonObject>();
    s["devname"] = "Garden"; s["unitsys"] = "0"; s["caltemp"] = "-0.4"; s["rainen"] = "1";
    s["mqttcacert"] = std::string(1500, 'A').c_str();
    assert(backupCheck(b) == BK_OK);
    // the secret list: every write-only field of the settings page
    for (const char* k : { "webadminpw", "wifipass", "mqttpass", "appkey", "awkpass", "wukey", "wckey", "wnpkey", "hwapw", "windypw", "osemtok",
                           "wowpin", "nttok", "potok", "pouser", "tgtok", "whurl", "cu0url", "cu1url", "appass" })
        assert(backupIsSecret(k));
    assert(!backupIsSecret("mqttuser") && !backupIsSecret("deveui") && !backupIsSecret("wifissid") && !backupIsSecret("apssid"));
    assert(!backupIsSecret("nttopic") && !backupIsSecret("tgchat") && !backupIsSecret("whbody") && !backupIsSecret("cu0body"));

    // network sensor addresses: a backup without secrets carries them without credentials
    {
        assert(backupIsNetAddress("ns0a") && backupIsNetAddress("ns3a"));
        assert(!backupIsNetAddress("ns0") && !backupIsNetAddress("ns0ap") && !backupIsNetAddress("ns0app") && !backupIsNetAddress("ns0k") && !backupIsNetAddress("nsxa"));
        const struct { const char* in; const char* out; } cases[] = {
            { "http://user:pass@host.example:8080/path?x=1", "http://host.example:8080/path?x=1" },
            { "https://tok@host/api", "https://host/api" },
            { "user:pw@192.168.1.5:1883", "192.168.1.5:1883" },
            { "http://h/api?token=SECRET&unit=c", "http://h/api?token=&unit=c" },
            { "http://h/api?unit=c&API_KEY=abc", "http://h/api?unit=c&API_KEY=" },
            { "http://h/api?apikey=a&key=b&password=c&pass=d&auth=e&other=f", "http://h/api?apikey=&key=&password=&pass=&auth=&other=f" },
            { "http://h/api?keyboard=1&mykey=2&Token=3#frag", "http://h/api?keyboard=1&mykey=2&Token=#frag" },
            { "http://h/api?x=1;auth=zz", "http://h/api?x=1;auth=" },
            { "http://h/p#a?token=1", "http://h/p#a?token=1" },          // a '?' inside the fragment is no query
            { "http://u@h/p?token=1#f", "http://h/p?token=#f" },
            { "http://h/mail@x?y=1", "http://h/mail@x?y=1" },             // an '@' in the path is no userinfo
            { "192.168.1.5:1883", "192.168.1.5:1883" },
            { "", "" },
        };
        for (const auto& c : cases) {
            char out[128];
            backupStripCredentials(c.in, out, sizeof(out));
            if (strcmp(out, c.out)) { printf("strip: '%s' -> '%s', expected '%s'\n", c.in, out, c.out); return 1; }
        }
        char tiny[8];
        backupStripCredentials("http://user:pass@host.example/path", tiny, sizeof(tiny));   // cut, terminated
        assert(strlen(tiny) == 7);
    }

    // round trip: serialized, parsed back, compared with the same settings -> nothing changes
    std::string text;
    serializeJsonPretty(b, text);
    assert(text.find("\"secrets\": false") != std::string::npos);
    JsonDocument in;
    assert(!deserializeJson(in, text) && backupCheck(in) == BK_OK);
    JsonDocument changes;
    assert(backupPrepare(in["settings"].as<JsonObject>(), b["settings"].as<JsonObjectConst>(), changes.to<JsonArray>(), sameSecret) == 0);
    assert(changes.as<JsonArray>().size() == 0);

    // changes, values typed by hand (numbers, true), unknown fields dropped, secrets
    JsonDocument cur;
    cur.set(b["settings"]);
    in["settings"]["unitsys"] = 1;                 // number instead of "1"
    in["settings"]["rainen"] = false;              // bool instead of "0"
    in["settings"]["auxainen"] = "1";              // not on this node's page (no PCB v2.0)
    in["settings"]["mqttpass"] = "same";           // unchanged secret
    in["settings"]["wukey"] = "new-key";           // changed secret
    in["settings"]["awkpass"] = "";                // empty secret: keeps the stored one
    changes.clear();
    JsonObject set = in["settings"].as<JsonObject>();
    const int n = backupPrepare(set, cur.as<JsonObjectConst>(), changes.to<JsonArray>(), sameSecret);
    assert(n == 3);
    assert(set["auxainen"].isNull() && !set["wukey"].isNull());
    std::string seen;
    for (JsonObjectConst c : changes.as<JsonArrayConst>()) {
        seen += c["key"].as<std::string>() + ";";
        if (c["key"] == "wukey") assert(c["secret"] == true && c["new"].isNull());   // the secret itself is never listed
        if (c["key"] == "unitsys") assert(c["old"] == "0" && c["new"] == "1");
        if (c["key"] == "rainen") assert(c["old"] == "1" && c["new"] == "0");
    }
    assert(seen == "unitsys;rainen;wukey;");

    // refused: other format, missing settings, newer major version
    JsonDocument bad;
    deserializeJson(bad, "{\"format\":\"other\",\"version\":1,\"settings\":{}}");
    assert(backupCheck(bad) == BK_INVALID);
    deserializeJson(bad, "{\"format\":\"uwn-settings\",\"version\":1}");
    assert(backupCheck(bad) == BK_INVALID);
    deserializeJson(bad, "{\"format\":\"uwn-settings\",\"version\":6,\"settings\":{}}");
    assert(backupCheck(bad) == BK_NEWER);
    // versions 1 to 5 are read; a backup is written as version 5
    deserializeJson(bad, "{\"format\":\"uwn-settings\",\"version\":1,\"settings\":{}}");
    assert(backupCheck(bad) == BK_OK);
    deserializeJson(bad, "{\"format\":\"uwn-settings\",\"version\":2,\"settings\":{}}");
    assert(backupCheck(bad) == BK_OK);
    deserializeJson(bad, "{\"format\":\"uwn-settings\",\"version\":3,\"settings\":{}}");
    assert(backupCheck(bad) == BK_OK);
    deserializeJson(bad, "{\"format\":\"uwn-settings\",\"version\":4,\"settings\":{}}");
    assert(backupCheck(bad) == BK_OK);
    assert(b["version"] == 5 && SETTINGS_BACKUP_VERSION == 5);

    // ---- version 2: the logical sensor table (keys differ from the internal IDs) ----
    {
        LogicalSensorTable t;
        LogicalSensor e;
        strcpy(e.internalId, "L3F9A2C"); strcpy(e.customId, "garten"); strcpy(e.displayName, "Garten S\xC3\xBC" "d"); e.sourceId = 0x17000008; e.minRssiDbm = -95;
        assert(lsAppend(t, e));
        e = LogicalSensor();
        strcpy(e.internalId, "L0A0B0C"); strcpy(e.customId, "900181A2"); e.sourceId = 0x900181A2;
        assert(lsAppend(t, e));
        JsonDocument d;
        backupHeader(d, "4.0.0", "garden", "2026-11-26", false);
        backupSensors(d["sensors"].to<JsonArray>(), t);
        std::string txt;
        serializeJson(d, txt);
        assert(txt.find("\"internalId\":\"L3F9A2C\",\"customId\":\"garten\"") != std::string::npos);
        assert(txt.find("\"sourceId\":\"17000008\",\"minRssiDbm\":-95}") != std::string::npos);
        assert(txt.find("\"sourceId\":\"900181A2\"}") != std::string::npos);   // no minimum set: none written
        JsonDocument r;
        assert(!deserializeJson(r, txt) && backupCheck(r) == BK_INVALID);        // no "settings" here
        LogicalSensorTable u;
        int skipped = -1;
        assert(backupReadSensors(r["sensors"], u, &skipped) && skipped == 0 && lsEqual(t, u));
        assert(u.s[0].minRssiDbm == -95 && !u.s[0].flags && !u.s[1].flags && !strcmp(u.s[1].customId, "900181A2") && u.s[1].minRssiDbm == 0);
        // damaged / duplicate entries are left out, the rest is kept
        deserializeJson(r, "[{\"internalId\":\"L3F9A2C\",\"customId\":\"garten\",\"displayName\":\"a|b\",\"radioId\":\"17000008\"},"
                           "{\"internalId\":\"L3F9A2C\",\"customId\":\"other\",\"radioId\":\"17000009\"},"     // internalId taken
                           "{\"internalId\":\"L111111\",\"customId\":\"GARTEN\",\"radioId\":\"17000010\"},"    // key taken
                           "{\"internalId\":\"L222222\",\"customId\":\"x\",\"radioId\":\"17000008\"},"         // radio ID taken
                           "{\"internalId\":\"garten\",\"customId\":\"y\",\"radioId\":\"17000011\"},"          // not an internal ID
                           "{\"internalId\":\"L333333\",\"customId\":\"temp\",\"radioId\":\"17000012\"},"      // key refused
                           "{\"internalId\":\"L444444\",\"customId\":\"z\",\"radioId\":\"zz\"},"               // radio ID damaged
                           "{\"internalId\":\"L666666\",\"customId\":\"abcdefghijklmnopq\",\"radioId\":\"17000014\"},"   // key of 17 characters: damaged, not cut
                           "{\"internalId\":\"L555555\",\"customId\":\"beet\",\"radioId\":\"17000013\",\"minRssiDbm\":-5}]");
        assert(backupReadSensors(r.as<JsonVariantConst>(), u, &skipped) && skipped == 7 && u.count() == 2);
        assert(!strcmp(u.s[0].displayName, "ab") && !strcmp(u.s[1].customId, "beet") && u.s[1].minRssiDbm == 0);   // name cleaned, minimum out of range
        assert(!backupReadSensors(JsonVariantConst(), u) && u.count() == 0);
        // the same list in the 4.0.x spelling ("radioId") and with "sourceId" is read alike
        deserializeJson(r, "[{\"internalId\":\"L3F9A2C\",\"customId\":\"garten\",\"radioId\":\"17000008\"},"
                           "{\"internalId\":\"L111111\",\"customId\":\"beet\",\"sourceId\":\"17000013\",\"indoor\":true}]");
        assert(backupReadSensors(r.as<JsonVariantConst>(), u, &skipped) && skipped == 0 && u.count() == 2 && u.s[0].sourceId == 0x17000008 && !u.s[0].flags);
        assert(u.s[1].sourceId == 0x17000013 && !u.s[1].flags);   // an old "indoor" key is ignored
        // board entries survive: they are written, read back into the board block in front of the ★ entries
        LogicalSensorTable bt;
        uint32_t (*rn)() = lsRandom;
        assert(lsAdd(bt, 0x17000008, "Garten", rn) == 0);
        assert(lsAdd(bt, 0xE3000002UL, "", rn) == 0 && lsAdd(bt, 0xE3000001UL, "", rn) == 0);   // board entries go to the front, sorted
        JsonDocument bd;
        backupSensors(bd["sensors"].to<JsonArray>(), bt);
        LogicalSensorTable back;
        assert(backupReadSensors(bd["sensors"], back, &skipped) && skipped == 0 && lsEqual(bt, back));
        assert(back.s[0].sourceId == 0xE3000001UL && back.s[1].sourceId == 0xE3000002UL && back.s[2].sourceId == 0x17000008);
    }

    // ---- version 1: references by radio ID are dropped (not converted), the rest stays ----
    {
        JsonDocument d;
        deserializeJson(d, "{\"srcair\":\"r17000008\",\"srcwind\":\"2\",\"srcrain\":\"0\",\"se0n\":\"Feuchte\",\"se0s\":\"510F651B\","
                           "\"se0f\":\"2\",\"se1n\":\"Probe\",\"se1s\":\"B\",\"se1f\":\"15\",\"se2s\":\"\",\"devname\":\"x\"}");
        backupDropV1Refs(d.as<JsonObject>());
        JsonObjectConst o = d.as<JsonObjectConst>();
        assert(o["srcair"].isNull() && o["srcwind"] == "2" && o["srcrain"] == "0");
        assert(o["se0n"].isNull() && o["se0s"].isNull() && o["se0f"].isNull());
        assert(o["se1s"] == "B" && o["se1n"] == "Probe" && o["se2s"] == "" && o["devname"] == "x");
    }

    // ---- versions 1 / 2: the value-source numbers and bound IDs become the station values' references ----
    {
        LogicalSensorTable t;
        btEnsure(t, lsRandom);
        const int ei = lsAdd(t, 0x300000AA, "A", lsRandom);
        assert(ei >= 0);
        const std::string iid = t.s[ei].internalId;
        JsonDocument d;
        d["srcair"] = iid; d["srcwind"] = "1"; d["srcrain"] = "0"; d["srcuv"] = "34"; d["srcpress"] = "1"; d["srchum"] = "38"; d["devname"] = "x";
        const int n = backupConvertSources(d.as<JsonObject>(), t, airBit(AIR_BME280));
        JsonObjectConst o = d.as<JsonObjectConst>();
        assert(n == 6 && o["srcair"].isNull() && o["srchum"].isNull() && o["srcwind"].isNull() && o["devname"] == "x");
        assert(o["sv_temp"] == "@" + iid && o["sv_hum"] == "@" + iid && o["sv_rain"] == "auto" && o["sv_uv"] == "" && o["sv_light"].isNull());
        assert(std::string(o["sv_wind"] | "")[0] == '@' && std::string(o["sv_press"] | "")[0] == '@');
        // no chip found: "board" becomes auto; a v3 backup is not touched
        JsonDocument d2;
        deserializeJson(d2, "{\"srcpress\":\"1\",\"sv_temp\":\"auto\"}");
        assert(backupConvertSources(d2.as<JsonObject>(), t, 0) == 1 && d2["sv_press"] == "auto" && d2["sv_temp"] == "auto");
    }

    char v[8];
    backupValue(JsonVariantConst(), v, sizeof(v));
    assert(v[0] == '\0');
    {   // every field the current page does not have is dropped - not only the first 96
        JsonDocument in2, cur2, changes2;
        JsonObject set = in2["settings"].to<JsonObject>();
        cur2["devname"] = "x";
        cur2["altitude"] = "560";
        set["devname"] = "y";
        char k[16];
        for (int i = 0; i < 120; i++) { snprintf(k, sizeof(k), "unk%d", i); set[k] = "1"; }
        set["altitude"] = "600";   // a known field after them
        set["wukey"] = "secret";   // secrets stay: the page renders them empty
        const int n = backupPrepare(set, cur2.as<JsonObjectConst>(), changes2.to<JsonArray>(), nullptr);
        assert(n == 3 && set.size() == 3);
        assert(!strcmp(set["devname"] | "", "y") && !strcmp(set["altitude"] | "", "600") && set["wukey"].is<const char*>());
    }
    {   // the 4.0.x computed sensors' fields become groups and value rows
        JsonDocument d;
        JsonObject set = d.to<JsonObject>();
        set["cs0on"] = "1"; set["cs0_temp"] = "min(a_temp, b_temp)"; set["cs0_hum"] = ""; set["cs2_lux"] = "gh_lux * 2"; set["altitude"] = "5";
        assert(cmBackupComputed(set));
        assert(!set["cs0on"].is<const char*>() && !set["cs0_temp"].is<const char*>() && set["cs0_temp"].isNull());
        assert(!strcmp(set["cg0on"] | "", "1") && !strcmp(set["cv0k"] | "", "temp") && !strcmp(set["cv0f"] | "", "min(a_temp, b_temp)"));
        assert(!strcmp(set["cv0q"] | "", "temperature") && !strcmp(set["cv0t"] | "", "measurement") && set["cv0g"].as<int>() == 0);
        assert(!strcmp(set["cv1k"] | "", "lux") && set["cv1g"].as<int>() == 2 && !strcmp(set["cv1q"] | "", "illuminance"));
        assert(set["cv2k"].isNull() && !strcmp(set["altitude"] | "", "5"));
        JsonDocument d2;
        JsonObject none = d2.to<JsonObject>();
        none["altitude"] = "5";
        assert(!cmBackupComputed(none) && none.size() == 1);
    }
    {   // ---- version 4: the per-value settings (valueMeta, history, dashboard) + the field sections: backup -> wipe -> restore ----
        LogicalSensorTable sens;
        btEnsure(sens, lsRandom);
        const int gi = lsAdd(sens, 0x17000008, "Garten", lsRandom);
        const int ni = lsAdd(sens, 0xE1000001UL, "Netz", lsRandom);
        assert(gi >= 0 && ni >= 0);
        const std::string g = sens.s[gi].internalId, nw = sens.s[ni].internalId;

        ValueMetaTable meta;
        auto put = [&](const std::string& id, const char* key, uint8_t q) -> ValueMeta& {
            ValueMeta& m = meta.e[meta.n++];
            strcpy(m.internalId, id.c_str()); strcpy(m.key, key); m.quantity = q;
            return m;
        };
        { ValueMeta& m = put(g, "temp", (uint8_t)vpQuantityByKey("temperature")); m.corrF = 1.0f; m.corrO = 0.6f; }        // a correction
        { ValueMeta& m = put(g, "rain", (uint8_t)vpQuantityByKey("rain")); m.corrF = 1.016f; }                              // a factor only
        { ValueMeta& m = put(nw, "flow", (uint8_t)vpQuantityByKey("number")); m.kind = VKIND_COUNTER; m.inUnit = 3;
          m.outSet = obMask(OB_MQTT) | obMask(OB_HA) | obMask(OB_LOXONE); m.outMask = obMask(OB_MQTT) | obMask(OB_LOXONE); }  // output bits: decided on / off
        put(VM_STATION, "hum", (uint8_t)vpQuantityByKey("humidity")).corrO = -2.0f;
        put("LZZZZZZ", "temp", 0);                                                                                           // a sensor that is not in the file's table

        HistCfg hist;
        auto rec = [&](const std::string& ref, uint8_t agg, uint8_t band) { HistValue& v = hist.v[hist.n++]; strcpy(v.ref, ref.c_str()); v.agg = agg; v.band = band; };
        rec("station.temp", HAGG_DEFAULT, 0);
        rec("@" + g + ".temp", HAGG_MAX, 1);
        rec("@" + nw + ".flow", HAGG_SUM, 0);
        rec("@LZZZZZZ.temp", HAGG_DEFAULT, 0);                                                                                // unknown sensor

        DashCfg dash;
        { DashChart& c = dash.ch[dash.n++]; strcpy(c.title, "@temperature"); strcpy(c.group, "Garden");
          strcpy(c.c[0].ref, "station.temp"); c.c[0].r = 0x3b; c.c[0].g = 0x82; c.c[0].b = 0xf6;
          strcpy(c.c[1].ref, ("@" + g + ".temp").c_str()); c.c[1].r = 0x22; c.c[1].g = 0xc5; c.c[1].b = 0x5e; c.n = 2; }
        { DashChart& c = dash.ch[dash.n++]; strcpy(c.title, ""); strcpy(c.c[0].ref, "@LZZZZZZ.temp"); c.n = 1; }             // only an unknown curve

        // fields of the settings page: a computed group, an oref (a weather network's field), a network slot, a station value
        JsonDocument d;
        backupHeader(d, "4.1.0", "garden", "2026-12-08", false);
        backupSensors(d["sensors"].to<JsonArray>(), sens);
        JsonObject f = d["settings"].to<JsonObject>();
        f["cg0on"] = "1"; f["cv0k"] = "dew"; f["cv0f"] = "dewpoint(t, h)"; f["cv0q"] = "temperature"; f["cv0t"] = "measurement"; f["cv0g"] = "0"; f["cv0p"] = "0";
        f["of1_temp"] = "@" + g + ".temp";
        f["ns0t"] = "1"; f["ns0f"] = "0"; f["ns0topic"] = "home/+"; f["sv_temp"] = "@" + g;
        backupValueMeta(d["valueMeta"].to<JsonArray>(), meta);
        backupHistory(d["history"].to<JsonArray>(), hist);
        backupDashboard(d["dashboard"].to<JsonArray>(), dash);
        {   // the values with records (the ticks of the Values tab, no data)
            std::unique_ptr<RecStore> rs(new RecStore());
            strcpy(rs->e[0].ref, "station.temp"); strcpy(rs->e[1].ref, ("@" + g + ".temp").c_str()); strcpy(rs->e[2].ref, "@LZZZZZZ.temp"); rs->n = 3;
            backupRecords(d["records"].to<JsonArray>(), *rs);
        }
        std::string txt;
        serializeJsonPretty(d, txt);
        assert(txt.find("\"version\": 5") != std::string::npos && txt.find("\"valueMeta\"") != std::string::npos);

        // wipe: everything empty, then restore from the text
        meta = ValueMetaTable(); hist = HistCfg(); dash = DashCfg();
        JsonDocument in;
        assert(!deserializeJson(in, txt) && backupCheck(in) == BK_OK);
        LogicalSensorTable back;
        int sk = 0;
        assert(backupReadSensors(in["sensors"], back, &sk) && sk == 0 && lsEqual(sens, back));
        int skipped = -1;
        assert(backupReadValueMeta(in["valueMeta"], back, meta, &skipped) && skipped == 1 && meta.n == 4);   // the unknown sensor's entry is skipped
        const ValueMeta* m0 = nullptr; const ValueMeta* m1 = nullptr; const ValueMeta* m2 = nullptr; const ValueMeta* m3 = nullptr;
        for (int i = 0; i < meta.n; i++) {
            const ValueMeta& m = meta.e[i];
            if (g == m.internalId && !strcmp(m.key, "temp")) m0 = &m;
            if (g == m.internalId && !strcmp(m.key, "rain")) m1 = &m;
            if (nw == m.internalId) m2 = &m;
            if (!strcmp(m.internalId, VM_STATION)) m3 = &m;
        }
        assert(m0 && m1 && m2 && m3);
        assert(m0->corrF == 1.0f && m0->corrO == 0.6f && m0->quantity == vpQuantityByKey("temperature") && !m0->outSet && !m0->kind && !m0->inUnit);
        assert(m1->corrF == 1.016f && m1->corrO == 0.0f);
        assert(m2->kind == VKIND_COUNTER && m2->inUnit == 3 && m2->outSet == (obMask(OB_MQTT) | obMask(OB_HA) | obMask(OB_LOXONE)) && m2->outMask == (obMask(OB_MQTT) | obMask(OB_LOXONE)));
        assert(m3->corrO == -2.0f && m3->corrF == 1.0f);
        assert(backupReadHistory(in["history"], back, hist, &skipped) && skipped == 1 && hist.n == 3);
        assert(!strcmp(hist.v[0].ref, "station.temp") && hist.v[0].agg == HAGG_DEFAULT && !hist.v[0].band);
        assert(hist.v[1].ref == "@" + g + ".temp" && hist.v[1].agg == HAGG_MAX && hist.v[1].band == 1 && hist.v[2].agg == HAGG_SUM);
        assert(backupReadDashboard(in["dashboard"], back, dash, &skipped) && skipped == 2 && dash.n == 1);       // the unknown curve, and the chart that is left empty
        assert(!strcmp(dash.ch[0].title, "@temperature") && !strcmp(dash.ch[0].group, "Garden") && dash.ch[0].n == 2);
        {   // the records ticks: the unknown sensor's skipped, each ref once, a file without the section leaves the stored ticks
            char refs[REC_VALUES_MAX][REC_REF_LEN];
            int nr = -1;
            assert(backupReadRecords(in["records"], back, refs, nr, &skipped) && nr == 2 && skipped == 1);
            assert(!strcmp(refs[0], "station.temp") && refs[1] == "@" + g + ".temp");
            JsonDocument twice;
            deserializeJson(twice, "[\"station.temp\",\"station.temp\",\"nonsense\",7]");
            assert(backupReadRecords(twice.as<JsonVariantConst>(), back, refs, nr, &skipped) && nr == 1 && skipped == 3);
            assert(!backupReadRecords(in["nothing"], back, refs, nr));
        }
        assert(dash.ch[0].c[0].r == 0x3b && dash.ch[0].c[0].b == 0xf6 && dash.ch[0].c[1].g == 0xc5 && !strcmp(dash.ch[0].c[1].ref, ("@" + g + ".temp").c_str()));
        // the fields: computed group / row, oref, network slot, station value come back as the form sends them and count as changes on an empty page
        JsonDocument cur2, ch2;
        cur2.to<JsonObject>();
        for (const char* k : { "cg0on", "cv0k", "cv0f", "of1_temp", "ns0t", "ns0topic", "sv_temp" }) cur2[k] = "";
        const int n2 = backupPrepare(in["settings"].as<JsonObject>(), cur2.as<JsonObjectConst>(), ch2.to<JsonArray>(), nullptr);
        assert(n2 == 7 && in["settings"]["of1_temp"] == "@" + g + ".temp" && in["settings"]["cv0f"] == "dewpoint(t, h)");
        // a version-3 file has no sections: nothing is read, the stored lists stay
        JsonDocument v3;
        deserializeJson(v3, "{\"format\":\"uwn-settings\",\"version\":3,\"settings\":{\"devname\":\"x\"}}");
        assert(backupCheck(v3) == BK_OK && !backupReadValueMeta(v3["valueMeta"], back, meta) && !backupReadHistory(v3["history"], back, hist) && !backupReadDashboard(v3["dashboard"], back, dash));
        assert(meta.n == 0 && hist.n == 0 && dash.n == 0);   // the failed read leaves a cleared box: the caller keeps the node's lists
        // damaged entries
        deserializeJson(v3, "[{\"id\":\"station\",\"key\":\"TEMP\",\"quantity\":\"temperature\"},{\"id\":\"station\",\"key\":\"temp\",\"quantity\":\"nope\"},"
                            "{\"id\":\"station\",\"key\":\"temp\",\"quantity\":\"temperature\",\"corrF\":0},{\"id\":\"station\",\"key\":\"temp\",\"quantity\":\"temperature\"},"
                            "{\"id\":\"station\",\"key\":\"temp\",\"quantity\":\"humidity\"}]");
        assert(backupReadValueMeta(v3.as<JsonVariantConst>(), back, meta, &skipped) && meta.n == 1 && skipped == 4);   // bad key, bad quantity, factor 0, a second entry of the same value
    }
    {   // the document must own its strings: the tables the sections were built from are overwritten before serialization (a const char[N]
        // member of a const reference is kept by pointer otherwise - garbage on the device, where the source lives on the heap and is freed)
        LogicalSensorTable* sens = new LogicalSensorTable();
        const int gi = lsAdd(*sens, 0x17000008, "Garten", lsRandom);
        assert(gi >= 0);
        ValueMetaTable* meta = new ValueMetaTable();
        strcpy(meta->e[0].internalId, sens->s[gi].internalId); strcpy(meta->e[0].key, "temp"); meta->e[0].corrO = 0.5f; meta->e[0].outSet = 1; meta->n = 1;
        HistCfg* hist = new HistCfg();
        strcpy(hist->v[0].ref, "@L3F9A2C.temp"); hist->n = 1;
        DashCfg* dash = new DashCfg();
        strcpy(dash->ch[0].title, "@temperature"); strcpy(dash->ch[0].group, "Garden"); strcpy(dash->ch[0].c[0].ref, "station.temp"); dash->ch[0].n = 1; dash->n = 1;
        JsonDocument d;
        backupSensors(d["sensors"].to<JsonArray>(), *sens);
        backupValueMeta(d["valueMeta"].to<JsonArray>(), *meta);
        backupHistory(d["history"].to<JsonArray>(), *hist);
        backupDashboard(d["dashboard"].to<JsonArray>(), *dash);
        const std::string iid = sens->s[gi].internalId;
        memset((void*)sens, 'Z', sizeof(*sens)); memset((void*)meta, 'Z', sizeof(*meta)); memset((void*)hist, 'Z', sizeof(*hist)); memset((void*)dash, 'Z', sizeof(*dash));
        delete sens; delete meta; delete hist; delete dash;
        std::string txt;
        serializeJson(d, txt);
        assert(txt.find("\"internalId\":\"" + iid + "\"") != std::string::npos);
        assert(txt.find("\"id\":\"" + iid + "\",\"key\":\"temp\"") != std::string::npos && txt.find("\"corrO\":\"0.5\"") != std::string::npos && txt.find("\"mqtt\":false") != std::string::npos);
        assert(txt.find("\"ref\":\"@L3F9A2C.temp\"") != std::string::npos && txt.find("\"title\":\"@temperature\",\"group\":\"Garden\"") != std::string::npos);
        assert(txt.find("\"ref\":\"station.temp\",\"color\":\"#808080\"") != std::string::npos);
        assert(txt.find('Z') == std::string::npos);
    }
    {   // the views selected for the outputs (view_meta.h): "valueViews", the owner must be a sensor of the file; a named station row's dotted key is a key
        LogicalSensorTable sens;
        const int gi = lsAdd(sens, 0x17000009, "Garten", lsRandom);
        assert(gi >= 0);
        const std::string iid = sens.s[gi].internalId;
        ViewMetaTable vm;
        assert(vwmSetBitIn(vm, iid.c_str(), "rain", VW_TODAY, OB_MQTT, true) && vwmSetBitIn(vm, iid.c_str(), "rain", VW_TODAY, OB_HA, true) && vwmSetBitIn(vm, iid.c_str(), "temp", VW_AVG1H, OB_LOXONE, true));
        JsonDocument d;
        backupViewMeta(d["valueViews"].to<JsonArray>(), vm);
        std::string txt;
        serializeJson(d, txt);
        assert(txt.find("\"view\":\"today\",\"out\":[\"mqtt\",\"ha\"]") != std::string::npos && txt.find("\"view\":\"avg1h\",\"out\":[\"loxone\"]") != std::string::npos);
        ViewMetaTable back;
        int skipped = -1;
        assert(backupReadViewMeta(d["valueViews"], sens, back, &skipped) && skipped == 0 && back.n == 2);
        assert(vwmFind(back, iid.c_str(), "rain", VW_TODAY) >= 0 && back.e[vwmFind(back, iid.c_str(), "rain", VW_TODAY)].outMask == (obMask(OB_MQTT) | obMask(OB_HA)));
        JsonDocument bad;   // an unknown sensor, an unknown view, no output, a damaged key
        deserializeJson(bad, "[{\"id\":\"L000000\",\"key\":\"rain\",\"view\":\"today\",\"out\":[\"mqtt\"]},{\"id\":\"" + iid + "\",\"key\":\"rain\",\"view\":\"nope\",\"out\":[\"mqtt\"]},"
                        "{\"id\":\"" + iid + "\",\"key\":\"rain\",\"view\":\"today\",\"out\":[]},{\"id\":\"" + iid + "\",\"key\":\"Rain.x\",\"view\":\"today\",\"out\":[\"mqtt\"]},"
                        "{\"id\":\"" + iid + "\",\"key\":\"rain\",\"view\":\"week\",\"out\":[\"mqtt\",\"future\"]}]");
        assert(backupReadViewMeta(bad.as<JsonVariantConst>(), sens, back, &skipped) && back.n == 1 && skipped == 4);   // the unknown output is ignored, the rest counts
        assert(!backupReadViewMeta(d["nothing"], sens, back) && back.n == 0);   // no section: the node's list stays
        // a station row with a dotted key (a named view) is a valid key of the value metadata
        JsonDocument st;
        deserializeJson(st, "[{\"id\":\"station\",\"key\":\"rain.week\",\"quantity\":\"precipitation\",\"out\":{\"mqtt\":true}}]");
        ValueMetaTable meta;
        assert(backupReadValueMeta(st.as<JsonVariantConst>(), sens, meta, &skipped) && meta.n == 1 && skipped == 0 && !strcmp(meta.e[0].key, "rain.week"));
    }
    {   // the readers reset the table in place (resetInPlace, no 10 KB temporary on the web server stack): every entry back to its defaults
        ValueMetaTable* t = new ValueMetaTable;
        for (int i = 0; i < VM_MAX; i++) { strcpy(t->e[i].internalId, "L123456"); t->e[i].corrF = 2.0f; t->e[i].outSet = 7; }
        t->n = VM_MAX;
        resetInPlace(*t);
        assert(t->n == 0 && !t->e[0].internalId[0] && !t->e[VM_MAX - 1].internalId[0] && t->e[VM_MAX - 1].corrF == 1.0f && t->e[5].outSet == 0 && t->e[5].quantity == VQ_NUMBER);
        delete t;
    }
    puts("backup ok");
    return 0;
}
