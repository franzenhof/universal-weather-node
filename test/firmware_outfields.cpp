// The field tables of the fixed outputs and the store of the references that differ from the default (src/out_fields.cpp).
#include "out_fields.h"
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
            assert(tab.f[i].id[0] && strlen(tab.f[i].id) < OF_ID_LEN && tab.f[i].wire[0] && tab.f[i].quantities);
            for (int j = 0; j < i; j++) assert(strcmp(tab.f[i].id, tab.f[j].id));
            assert(ofRefValid(t, i, tab.f[i].def));
            assert(!strcmp(mdFieldRef(t, tab.f[i].id), tab.f[i].def));
            // a station default names a real station row; Auto fields have a rule, the others none
            if (!strncmp(tab.f[i].def, "station.", 8)) assert(tab.f[i].autoRule == OA_STATION);
            if (!strcmp(tab.f[i].def, "auto")) assert(tab.f[i].autoRule != OA_NONE && tab.f[i].autoRule != OA_STATION);
        }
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
        for (int i = 0; i < ofFields(ti).n; i++) assert(ofSet(*full, ti, i, "@L3F9A2C.temp"));
    assert(full->n == total);
    assert(ofPack(*full, blob, OF_BLOB_MAX) > 0);
    delete[] blob; delete tp; delete up; delete bad; delete full;
    puts("outfields ok");
    return 0;
}
