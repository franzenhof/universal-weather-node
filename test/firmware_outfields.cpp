// The field tables of the fixed outputs and the store of the references that differ from the default (src/out_fields.cpp).
#include "out_fields.h"
#include "value_read.h"
#include "mapping_defaults.h"
#include "payload_fields.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main()
{
    // every target has a table; ids are unique per table, wire names are not empty, defaults are valid references of their field
    for (int t = 0; t < OFT_COUNT; t++) {
        const OfTable tab = ofFields(t);
        assert(tab.f && tab.n > 5 && tab.n <= OF_REFS_MAX);
        assert(ofTargetByKey(OF_TARGET_KEYS[t]) == t);
        for (int i = 0; i < tab.n; i++) {
            assert(tab.f[i].id[0] && strlen(tab.f[i].id) < OF_ID_LEN && (tab.f[i].wire[0] || (tab.f[i].flags & OFF_WX_FREE)) && tab.f[i].quantities);   // a free WeeWX column's name is the user's
            for (int j = 0; j < i; j++) assert(strcmp(tab.f[i].id, tab.f[j].id));
            assert(ofRefValid(t, i, tab.f[i].def));
            assert(!strcmp(mdFieldRef(t, tab.f[i].id), tab.f[i].def));
            // a station default names a real station row; Auto fields have a rule, the others none
            if (!strncmp(tab.f[i].def, "station.", 8)) assert(tab.f[i].autoRule == OA_STATION);
            if (!strcmp(tab.f[i].def, "auto")) assert(tab.f[i].autoRule != OA_NONE && tab.f[i].autoRule != OA_STATION);
        }
    }
    // the free WeeWX columns (TODO 107): after the fixed ones, off by default, a value (a station row or a sensor's value), no Auto, no bare sensor
    {
        const OfTable wx = ofFields(OFT_WEEWX);
        assert(wx.n == WX_FIXED_FIELDS + 24 && wx.n <= OF_FIELDS_MAX);
        for (int i = 0; i < wx.n; i++) assert(((wx.f[i].flags & OFF_WX_FREE) != 0) == (i >= WX_FIXED_FIELDS));
        const int f = ofFieldIndex(OFT_WEEWX, "free7");
        assert(f == WX_FIXED_FIELDS + 6 && !wx.f[f].def[0] && wx.f[f].quantities == 0xFFFFFFFFu);
        assert(ofRefValid(OFT_WEEWX, f, "") && ofRefValid(OFT_WEEWX, f, "station.temp") && ofRefValid(OFT_WEEWX, f, "station.rain.today"));
        assert(ofRefValid(OFT_WEEWX, f, "@L3F9A2C.co2") && ofRefValid(OFT_WEEWX, f, "@L3F9A2C.rain.today"));
        assert(!ofRefValid(OFT_WEEWX, f, "auto") && !ofRefValid(OFT_WEEWX, f, "@L3F9A2C") && !ofRefValid(OFT_WEEWX, f, "station.nosuchrow"));
    }
    // the LoRaWAN payload (target OFT_LORAWAN): the slot rows are the remappable rows of the payload's field table, in bit order
    {
        const OfTable lw = ofFields(OFT_LORAWAN);
        assert(lw.n == LW_ROWS && LW_ROWS == LW_SLOT_ROWS + LW_CUSTOM_ROWS && LW_ROWS <= OF_FIELDS_MAX);
        int row = 0;
        for (int bit = 0; bit < BIN_FIELD_COUNT; bit++) {
            if (!BIN_FIELDS[bit].remap) continue;
            const OfField& f = lw.f[row++];
            assert(!strcmp(f.id, BIN_FIELDS[bit].id) && !strcmp(f.wire, BIN_FIELDS[bit].decKey) && f.quantities == BIN_FIELDS[bit].quantities);
            assert(f.kind == BIN_FIELDS[bit].kind && (f.flags & OFF_LORA_SLOT) && !strcmp(f.def, "fixed"));
        }
        assert(row == LW_SLOT_ROWS);
        for (int c = 0; c < LW_CUSTOM_ROWS; c++) {
            const OfField& f = lw.f[LW_SLOT_ROWS + c];
            char id[8];
            snprintf(id, sizeof id, "c%d", c + 1);
            assert(!strcmp(f.id, id) && (f.flags & OFF_LORA_CUSTOM) && !strcmp(f.def, "") && f.quantities == 0xFFFFFFFFu);
        }
        const int ds3 = ofFieldIndex(OFT_LORAWAN, "ds3"), c1 = ofFieldIndex(OFT_LORAWAN, "c1");
        // `fixed` only in a slot row, no Auto, no bare sensor
        assert(ofRefValid(OFT_LORAWAN, ds3, "fixed") && ofRefValid(OFT_LORAWAN, ds3, "") && ofRefValid(OFT_LORAWAN, ds3, "@L3F9A2C.temp") &&
               ofRefValid(OFT_LORAWAN, ds3, "station.temp"));
        assert(!ofRefValid(OFT_LORAWAN, c1, "fixed") && ofRefValid(OFT_LORAWAN, c1, "") && ofRefValid(OFT_LORAWAN, c1, "@L3F9A2C.volt.avg10m"));
        assert(!ofRefValid(OFT_LORAWAN, ds3, "auto") && !ofRefValid(OFT_LORAWAN, ds3, "@L3F9A2C") && !ofRefValid(OFT_WU, ofFieldIndex(OFT_WU, "temp"), "fixed"));
        // the store: `fixed` / empty custom are the defaults (no entry), off is an entry; v5 only for a remap or a custom field (off stays version 4)
        OutRefs* st = new OutRefs();
        assert(ofSet(*st, OFT_LORAWAN, ds3, "fixed") && st->n == 0 && ofSet(*st, OFT_LORAWAN, c1, "") && st->n == 0);
        char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
        auto fill = [&]() { for (int i = 0; i < lw.n; i++) ofRefOf(*st, OFT_LORAWAN, i, rows[i], VR_TEXT_MAX); };
        fill();
        assert(!lwIsV5(rows));
        assert(ofSet(*st, OFT_LORAWAN, ds3, "") && st->n == 1);             // off: the slot is absent, the payload stays version 4
        fill();
        assert(!strcmp(rows[ds3], "") && !lwIsV5(rows));
        assert(ofSet(*st, OFT_LORAWAN, ofFieldIndex(OFT_LORAWAN, "ds2"), "station.temp"));
        fill();
        assert(lwIsV5(rows));                                                // a remapped slot
        assert(ofResetTarget(*st, OFT_LORAWAN) == 2);
        assert(ofSet(*st, OFT_LORAWAN, c1, "@L3F9A2C.volt"));
        fill();
        assert(lwIsV5(rows));                                                // a custom field
        assert(ofSet(*st, OFT_LORAWAN, ds3, "fixed") && !ofSet(*st, OFT_LORAWAN, c1, "fixed"));
        delete st;
    }
    assert(ofTargetByKey("nope") < 0 && ofFieldIndex(OFT_WU, "nope") < 0 && !mdFieldRef(OFT_WU, "nope") && !ofFields(99).f);

    // what the networks send today, as the default references
    assert(!strcmp(mdFieldRef(OFT_WU, "temp"), "station.temp") && !strcmp(mdFieldRef(OFT_WU, "press"), "station.qnh"));
    assert(!strcmp(mdFieldRef(OFT_WU, "wind"), "station.wind.avg10m") && !strcmp(mdFieldRef(OFT_WU, "gust"), "station.wind.gust10m") &&
           !strcmp(mdFieldRef(OFT_WU, "dir"), "station.dir.avg10m"));
    assert(!strcmp(mdFieldRef(OFT_WU, "rain_day"), "station.rain.today") && !strcmp(mdFieldRef(OFT_WU, "rain_1h"), "station.rain.1h"));
    assert(!strcmp(mdFieldRef(OFT_AWEKAS, "tendency"), "station.qnh.trend3h") && !strcmp(mdFieldRef(OFT_AWEKAS, "sunshine"), "station.sun.today"));
    assert(!strcmp(mdFieldRef(OFT_AWEKAS, "snow"), "auto") && !strcmp(mdFieldRef(OFT_WU, "soil_temp3"), "auto"));
    assert(!strcmp(mdFieldRef(OFT_ECOWITT1, "gust_max"), "station.gust.max_today"));
    // the Ecowitt upload sends the wind now like a gateway (the receivers average themselves), the networks the 10-min values
    assert(!strcmp(mdFieldRef(OFT_ECOWITT1, "wind"), "station.wind") && !strcmp(mdFieldRef(OFT_ECOWITT1, "gust"), "station.gust") &&
           !strcmp(mdFieldRef(OFT_ECOWITT1, "dir"), "station.dir") && !strcmp(mdFieldRef(OFT_WU, "wind"), "station.wind.avg10m"));
    // indoor and extra humidity: empty, no Auto
    assert(!strcmp(mdFieldRef(OFT_WU, "indoor_temp"), "") && !strcmp(mdFieldRef(OFT_WCLOUD, "indoor_hum"), "") && !strcmp(mdFieldRef(OFT_AWEKAS, "hum3"), ""));
    assert(!ofRefValid(OFT_WU, ofFieldIndex(OFT_WU, "indoor_temp"), "auto"));
    assert(!ofRefValid(OFT_WU, ofFieldIndex(OFT_WU, "temp"), "auto"));   // a station field has no Auto
    assert(ofRefValid(OFT_WU, ofFieldIndex(OFT_WU, "soil_temp1"), "auto"));

    // reference forms
    const int tf = ofFieldIndex(OFT_WU, "temp");
    assert(ofRefValid(OFT_WU, tf, "") && ofRefValid(OFT_WU, tf, "station.dew") && ofRefValid(OFT_WU, tf, "@L3F9A2C") &&
           ofRefValid(OFT_WU, tf, "@L3F9A2C.temp") && ofRefValid(OFT_WU, tf, "@L3F9A2C.temp.avg10m"));
    assert(!ofRefValid(OFT_WU, tf, "station.nope") && !ofRefValid(OFT_WU, tf, "station") && !ofRefValid(OFT_WU, tf, "temp") &&
           !ofRefValid(OFT_WU, tf, "@x") && !ofRefValid(OFT_WU, tf, "@L3F9A2C_temp") && !ofRefValid(OFT_WU, -1, "") && !ofRefValid(OFT_WU, 999, ""));

    // windows: a station row is taken as it is, only a plain measurement stays averaged; a sensor value follows the field
    assert(ofWindowOf(OFT_WU, tf, "station.temp") == OWN_MEAN);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "wind"), "station.wind.avg10m") == OWN_LAST);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "gust"), "station.wind.gust10m") == OWN_LAST);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "dir"), "station.dir.avg10m") == OWN_LAST);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "rain_day"), "station.rain.today") == OWN_LAST);
    assert(ofWindowOf(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "rain_rate"), "station.rain.rate") == OWN_MEAN);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "wind"), "@L3F9A2C.wind") == OWN_MEAN);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "gust"), "@L3F9A2C.gust") == OWN_MAX);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "dir"), "@L3F9A2C.dir") == OWN_VECTOR);
    assert(ofWindowOf(OFT_WU, ofFieldIndex(OFT_WU, "uv"), "@L3F9A2C.uv") == OWN_LAST);

    // the raw-wind fallback: only the default 10-min rows
    assert(!strcmp(ofFallbackRef(OFT_WU, ofFieldIndex(OFT_WU, "wind"), "station.wind.avg10m"), "station.wind"));
    assert(!strcmp(ofFallbackRef(OFT_WU, ofFieldIndex(OFT_WU, "gust"), "station.wind.gust10m"), "station.gust"));
    assert(!strcmp(ofFallbackRef(OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "dir"), "station.dir.avg10m"), "station.dir"));
    assert(!ofFallbackRef(OFT_WU, ofFieldIndex(OFT_WU, "wind"), "@L3F9A2C.wind") && !ofFallbackRef(OFT_WU, ofFieldIndex(OFT_WU, "wind"), "station.wind"));
    assert(!ofFallbackRef(OFT_WU, ofFieldIndex(OFT_WU, "temp"), "station.temp"));

    // the store: only fields that differ from the default
    OutRefs* tp = new OutRefs();
    OutRefs& t = *tp;
    char b[VR_TEXT_MAX];
    ofRefOf(t, OFT_WU, tf, b, sizeof b); assert(!strcmp(b, "station.temp"));
    assert(ofSet(t, OFT_WU, tf, "@L3F9A2C.temp") && t.n == 1);
    ofRefOf(t, OFT_WU, tf, b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    ofRefOf(t, OFT_WNETPRO, tf, b, sizeof b); assert(!strcmp(b, "station.temp"));   // another target
    assert(ofSet(t, OFT_WU, tf, "@L3F9A2D") && t.n == 1);                          // changed, not added
    assert(ofSet(t, OFT_WU, tf, "station.temp") && t.n == 0);                      // the default removes the entry
    assert(ofSet(t, OFT_WU, ofFieldIndex(OFT_WU, "indoor_temp"), "@L3F9A2C.temp") && ofSet(t, OFT_WU, ofFieldIndex(OFT_WU, "soil_temp1"), "") && t.n == 2);
    ofRefOf(t, OFT_WU, ofFieldIndex(OFT_WU, "soil_temp1"), b, sizeof b); assert(!strcmp(b, ""));   // off is a decision
    assert(!ofSet(t, OFT_WU, tf, "auto") && !ofSet(t, OFT_WU, tf, "station.nope") && !ofSet(t, OFT_WU, 999, "") && t.n == 2);

    // pack / unpack
    uint8_t* blob = new uint8_t[OF_BLOB_MAX];
    const size_t n = ofPack(t, blob, OF_BLOB_MAX);
    assert(n > 3 && !ofPack(t, blob, 10));
    OutRefs* up = new OutRefs();
    assert(ofUnpack(*up, blob, n) && up->n == 2);
    ofRefOf(*up, OFT_WU, ofFieldIndex(OFT_WU, "indoor_temp"), b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    ofRefOf(*up, OFT_WU, ofFieldIndex(OFT_WU, "soil_temp1"), b, sizeof b); assert(!strcmp(b, ""));
    // damaged: cut, wrong version, empty; an entry of a field that is gone / an invalid text is dropped, the rest kept
    OutRefs* bad = new OutRefs();
    assert(!ofUnpack(*bad, blob, n - 1) && bad->n == 0);
    assert(!ofUnpack(*bad, blob, 2) && !ofUnpack(*bad, blob, 0));
    blob[0] = 9; assert(!ofUnpack(*bad, blob, n) && bad->n == 0); blob[0] = 1;
    {
        uint8_t raw[64]; size_t p = 3;
        raw[0] = 1; raw[1] = 3; raw[2] = 0;
        const struct { uint8_t t; const char* id; const char* ref; } rec[3] = {
            { OFT_WU, "gone_field", "station.temp" }, { OFT_WU, "temp", "auto" }, { OFT_WU, "uv", "station.dew" } };
        for (int i = 0; i < 3; i++) {
            raw[p++] = rec[i].t; raw[p++] = (uint8_t)strlen(rec[i].id); memcpy(raw + p, rec[i].id, strlen(rec[i].id)); p += strlen(rec[i].id);
            raw[p++] = (uint8_t)strlen(rec[i].ref); memcpy(raw + p, rec[i].ref, strlen(rec[i].ref)); p += strlen(rec[i].ref);
        }
        assert(ofUnpack(*bad, raw, p) && bad->n == 1);
        ofRefOf(*bad, OFT_WU, ofFieldIndex(OFT_WU, "uv"), b, sizeof b); assert(!strcmp(b, "station.dew"));
    }
    // the WeeWX target (plan C9): the wview_extended column names, METRICWX, one weewx_rec.h slot per field
    {
        const OfTable w = ofFields(OFT_WEEWX);
        assert(OFT_WEEWX == 11 && OFT_CMX2 == OFT_COUNT - 1 && !strcmp(OF_TARGET_KEYS[OFT_WEEWX], "weewx") && ofTargetByKey("weewx") == OFT_WEEWX);
        assert(WX_FIXED_FIELDS == 54 && w.n == WX_FIXED_FIELDS + 24 && w.n <= OF_FIELDS_MAX && WX_FIXED_FIELDS <= 64);   // 54 fixed columns, 24 free rows
        auto fld = [&](const char* id) -> const OfField& { const int i = ofFieldIndex(OFT_WEEWX, id); assert(i >= 0); return w.f[i]; };
        assert(!strcmp(fld("outTemp").def, "station.temp") && fld("outTemp").window == OWN_MEAN);
        assert(!strcmp(fld("barometer").def, "station.qnh") && !strcmp(fld("pressure").def, "station.press"));
        // raw cycle values, not the 10-min wind: WeeWX aggregates itself
        assert(!strcmp(fld("windSpeed").def, "station.wind") && fld("windSpeed").window == OWN_MEAN);
        assert(!strcmp(fld("windGust").def, "station.gust") && fld("windGust").window == OWN_MAX);
        assert(!strcmp(fld("windDir").def, "station.dir") && fld("windDir").window == OWN_VECTOR);
        assert(!strcmp(fld("rain").def, "station.rain") && fld("rain").window == OWN_COUNTER_SUM);
        assert(!strcmp(fld("rainRate").def, "station.rain.rate") && !strcmp(fld("radiation").def, "station.solar") && !strcmp(fld("UV").def, "station.uv"));
        // Auto like AWEKAS; indoor and extra values are off
        assert(!strcmp(fld("soilTemp3").def, "auto") && fld("soilTemp3").autoRule == OA_SOIL && fld("soilTemp3").autoN == 2);
        assert(fld("soilMoist2").autoRule == OA_MOIST && fld("leafWet2").autoRule == OA_LEAF && fld("pm2_5").autoRule == OA_AIR);
        assert(!strcmp(mdFieldRef(OFT_WEEWX, "inTemp"), "") && !strcmp(mdFieldRef(OFT_WEEWX, "extraHumid3"), "") && !strcmp(mdFieldRef(OFT_WEEWX, "extraTemp1"), ""));
        assert(!ofRefValid(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "inTemp"), "auto"));
        // lightning: the column names are the wire names, the sensor's counter is summed, the nearest strike is the lowest distance
        assert(!strcmp(fld("strikes").wire, "lightning_strike_count") && fld("strikes").autoRule == OA_LIGHTNING && fld("strikes").window == OWN_COUNTER_SUM);
        assert(!strcmp(fld("strike_km").wire, "lightning_distance") && fld("strike_km").window == OWN_MIN);
        assert(!strcmp(ofSensorKey(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "strikes")), "strikes") && !strcmp(ofSensorKey(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "strike_km")), "lightning_km"));
        assert(!strcmp(ofSensorKey(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "soilMoist4")), "moist") && !strcmp(ofSensorKey(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "pm2_5")), "pm25"));
        // the window is always the field's own, a station row included (the other targets take it as it is unless a plain measurement)
        assert(ofWindowOf(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "windSpeed"), "station.wind") == OWN_MEAN);
        assert(ofWindowOf(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "windGust"), "station.gust") == OWN_MAX);
        assert(ofWindowOf(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "rain"), "@L3F9A2C.rain") == OWN_COUNTER_SUM);
        // stored overrides: only this target's row changes, the same id in another target stays
        OutRefs* o = new OutRefs();
        const int ot = ofFieldIndex(OFT_WEEWX, "outTemp"), st = ofFieldIndex(OFT_WEEWX, "soilTemp1"), ex = ofFieldIndex(OFT_WEEWX, "extraTemp2");
        assert(ofSet(*o, OFT_WEEWX, ot, "@L3F9A2C.temp") && ofSet(*o, OFT_WEEWX, st, "") && ofSet(*o, OFT_WEEWX, ex, "@L111111.temp"));
        assert(!ofSet(*o, OFT_WEEWX, ex, "auto") && o->n == 3);
        char r[VR_TEXT_MAX];
        ofRefOf(*o, OFT_WEEWX, ot, r, sizeof r); assert(!strcmp(r, "@L3F9A2C.temp"));
        ofRefOf(*o, OFT_WEEWX, st, r, sizeof r); assert(!strcmp(r, ""));
        ofRefOf(*o, OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "temp"), r, sizeof r); assert(!strcmp(r, "station.temp"));
        uint8_t* b = new uint8_t[OF_BLOB_MAX];
        OutRefs* u = new OutRefs();
        assert(ofUnpack(*u, b, ofPack(*o, b, OF_BLOB_MAX)) && u->n == 3);
        ofRefOf(*u, OFT_WEEWX, ex, r, sizeof r); assert(!strcmp(r, "@L111111.temp"));
        assert(ofSet(*u, OFT_WEEWX, ot, "station.temp") && u->n == 2 && ofResetTarget(*u, OFT_WEEWX) == 2 && u->n == 0);   // back to the default removes the entry
        delete[] b; delete o; delete u;

        // the sensor status fields (GitHub #29): appended after the 32 value fields (a record's slot is the field's place)
        assert(ofFieldIndex(OFT_WEEWX, "strike_km") == 31 && ofFieldIndex(OFT_WEEWX, "rxCheckPercent") == 32);
        static const struct { const char* id; const char* col; const char* src; uint8_t flag; } SF[] = {
            { "rxCheckPercent", "rxCheckPercent", "outTemp", OFF_STATUS_RX }, { "txBatteryStatus", "txBatteryStatus", "outTemp", OFF_STATUS_BATT },
            { "bat_out", "outTempBatteryStatus", "outTemp", OFF_STATUS_BATT }, { "bat_wind", "windBatteryStatus", "windSpeed", OFF_STATUS_BATT },
            { "bat_rain", "rainBatteryStatus", "rain", OFF_STATUS_BATT }, { "bat_uv", "uvBatteryStatus", "UV", OFF_STATUS_BATT } };
        for (const auto& x : SF) {
            const OfField& f = fld(x.id);
            assert(!strcmp(f.wire, x.col) && f.flags == x.flag && f.autoRule == OA_STATUS && !strcmp(f.def, "auto"));
            assert(!strcmp(w.f[f.autoN].id, x.src));                  // Auto follows that field's sensor
            assert(f.window == (x.flag == OFF_STATUS_RX ? OWN_MEAN : OWN_MAX));
        }
        for (int k = 1; k <= 8; k++) {
            char a[16], c[16];
            snprintf(a, sizeof a, "signal%d", k); snprintf(c, sizeof c, "batteryStatus%d", k);
            assert(fld(a).flags == OFF_STATUS_RX && fld(c).flags == OFF_STATUS_BATT && !fld(a).def[0] && !fld(c).def[0]);
            assert(fld(a).autoRule == OA_NONE && fld(a).window == OWN_MEAN && fld(c).window == OWN_MAX);
        }
        // a status field takes a whole sensor (or Auto where it has one), never a value or a station row
        const int fRx = ofFieldIndex(OFT_WEEWX, "rxCheckPercent"), fS1 = ofFieldIndex(OFT_WEEWX, "signal1"), fB3 = ofFieldIndex(OFT_WEEWX, "batteryStatus3");
        assert(ofRefValid(OFT_WEEWX, fRx, "auto") && ofRefValid(OFT_WEEWX, fRx, "") && ofRefValid(OFT_WEEWX, fRx, "@L3F9A2C"));
        assert(!ofRefValid(OFT_WEEWX, fRx, "@L3F9A2C.temp") && !ofRefValid(OFT_WEEWX, fRx, "station.temp") && !ofRefValid(OFT_WEEWX, fRx, "fixed"));
        assert(!ofRefValid(OFT_WEEWX, fS1, "auto") && ofRefValid(OFT_WEEWX, fS1, "@L3F9A2C") && ofRefValid(OFT_WEEWX, fB3, "@L111111"));
        assert(!ofRefValid(OFT_WEEWX, fB3, "@L111111.batt") && !ofRefValid(OFT_WEEWX, fB3, "@nonsense"));
        assert(!strcmp(ofSensorKey(OFT_WEEWX, fRx), ""));
        // the reference a status field is read with: Auto = its source field's reference, otherwise its own
        static char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
        for (int i = 0; i < w.n; i++) strcpy(rows[i], w.f[i].def);
        assert(!strcmp(ofStatusRef(OFT_WEEWX, fRx, rows), "station.temp"));
        assert(!strcmp(ofStatusRef(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "bat_wind"), rows), "station.wind"));
        assert(!strcmp(ofStatusRef(OFT_WEEWX, ofFieldIndex(OFT_WEEWX, "bat_rain"), rows), "station.rain"));
        strcpy(rows[ot], "@L3F9A2C.temp");
        assert(!strcmp(ofStatusRef(OFT_WEEWX, fRx, rows), "@L3F9A2C.temp"));
        strcpy(rows[ot], "");
        assert(!strcmp(ofStatusRef(OFT_WEEWX, fRx, rows), ""));       // outdoor temperature off: no main sensor
        strcpy(rows[fRx], "@L111111");
        assert(!strcmp(ofStatusRef(OFT_WEEWX, fRx, rows), "@L111111"));
        strcpy(rows[fS1], "@L222222");
        assert(!strcmp(ofStatusRef(OFT_WEEWX, fS1, rows), "@L222222") && !strcmp(ofStatusRef(OFT_WEEWX, ot, rows), ""));
        assert(!strcmp(ofStatusRef(OFT_WEEWX, w.n, rows), "") && !strcmp(ofStatusRef(OFT_WEEWX, 0, nullptr), ""));
    }
    // reset one target, prune
    assert(ofSet(t, OFT_AWEKAS, ofFieldIndex(OFT_AWEKAS, "temp"), "@L3F9A2C.temp") && t.n == 3);
    assert(ofResetTarget(t, OFT_WU) == 2 && t.n == 1);
    assert(ofPrune(t) == 0 && t.n == 1);
    // every field of every target can be set at the same time
    int total = 0;
    for (int ti = 0; ti < OFT_COUNT; ti++) total += ofFields(ti).n;
    assert(total <= OF_REFS_MAX);
    OutRefs* full = new OutRefs();
    for (int ti = 0; ti < OFT_COUNT; ti++)
        for (int i = 0; i < ofFields(ti).n; i++) assert(ofSet(*full, ti, i, (ofFields(ti).f[i].flags & OFF_STATUS) ? "@L3F9A2C" : "@L3F9A2C.temp"));
    assert(full->n == total);
    assert(ofPack(*full, blob, OF_BLOB_MAX) > 0);
    delete[] blob; delete tp; delete up; delete bad; delete full;
    // a field whose Auto / bare sensor reads a radio key must offer that key's values in its select (the quantity
    // filter): the snow height filtered on lengths in m, so the LDS01 distance (a number in mm) was not offered (Dirk27)
    for (int ti = 0; ti < OFT_COUNT; ti++) {
        const OfTable t = ofFields(ti);
        for (int i = 0; i < t.n; i++) {
            const RfKey* k = rfKey(ofSensorKey(ti, i));
            if (k && !(t.f[i].quantities & ofQ(k->quantity))) { printf("%s.%s does not accept its key %s\n", OF_TARGET_KEYS[ti], t.f[i].id, k->key); assert(false); }
        }
    }
    {   // HetWeerActueel: the ninth weather network, appended (the stored target is a number: the others keep theirs)
        assert(OFT_AWEKAS == 0 && OFT_CWOP == 7 && OFT_ECOWITT1 == 8 && OFT_LORAWAN == 10 && OFT_WEEWX == 11 && OFT_HWA == 12 && OFT_CMX1 == 13 && OFT_CMX2 == 14 && OFT_COUNT == 15);
        assert(ofTargetByKey("hwa") == OFT_HWA && !strcmp(OF_TARGET_KEYS[OFT_HWA], "hwa"));
        const OfTable h = ofFields(OFT_HWA), wu = ofFields(OFT_WU);
        assert(h.f && h.n > wu.n);
        for (int i = 0; i < wu.n; i++) assert(ofFieldIndex(OFT_HWA, wu.f[i].id) >= 0);   // Weather Underground's fields ...
        const int g = ofFieldIndex(OFT_HWA, "grass_temp");                                // ... plus grass temperature (no Auto, off) ...
        assert(g >= 0 && !strcmp(h.f[g].wire, "temp5f") && !strcmp(h.f[g].def, "") && h.f[g].autoRule == OA_NONE && (h.f[g].quantities & ofQ(VQ_TEMPERATURE)));
        assert(!ofRefValid(OFT_HWA, g, "auto") && ofRefValid(OFT_HWA, g, "@L3F9A2C.temp"));
        assert(!strcmp(h.f[ofFieldIndex(OFT_HWA, "solar")].wire, "solarradiation") && !strcmp(h.f[ofFieldIndex(OFT_HWA, "rain_year")].wire, "yearlyrainin"));
        // the weather networks' upload index and their target
        for (int i = 0; i < OF_WX_COUNT; i++) assert(wxIndexOf(wxTargetOf(i)) == i);
        assert(wxTargetOf(7) == OFT_CWOP && wxTargetOf(8) == OFT_HWA && wxIndexOf(OFT_ECOWITT1) < 0 && wxIndexOf(OFT_WEEWX) < 0);
    }
    puts("outfields ok");
    return 0;
}
