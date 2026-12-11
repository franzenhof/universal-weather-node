// Custom series definitions (src/series_def.cpp): stored form round trip
// (all 32 slots, aggregation overrides), damaged lines, name clean-up, int16
// scaling and clamping, keys, Home Assistant entities; the node's store
// (src/series_store.cpp). A wireless
// source is a logical sensor's internal ID (A5c); lines of the radio-ID form
// before it are dropped (no conversion), board probes are kept.
#include "series_def.h"
#include "series.h"
#include "placeholders.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

void* bigAlloc(size_t n) { return malloc(n); }   // psram.h: the host has no PSRAM

int main()
{
    SeriesDef d[SERIES_MAX];
    strcpy(d[0].name, "Hochbeet Feuchte"); strcpy(d[0].sensorInternalId, "L3F9A2C"); d[0].field = SF_MOIST;
    strcpy(d[2].name, "Blitze");           strcpy(d[2].sensorInternalId, "L0A0B0C"); d[2].field = SF_STRIKES;
    strcpy(d[3].name, "Fühler 2");                                         d[3].field = SF_DS2;
    assert(d[0].used() && d[3].used());
    char s[512];
    seriesPack(d, s, sizeof(s));
    assert(std::string(s) == "Hochbeet Feuchte|L3F9A2C|moist\n\nBlitze|L0A0B0C|strikes\nF\xC3\xBChler 2|B|ds2" + std::string(SERIES_MAX - 4, '\n'));
    SeriesDef u[SERIES_MAX];
    seriesUnpack(s, u);
    assert(u[0].used() && !strcmp(u[0].name, "Hochbeet Feuchte") && !strcmp(u[0].sensorInternalId, "L3F9A2C") && u[0].field == SF_MOIST);
    assert(!u[1].used());
    assert(u[2].used() && u[2].field == SF_STRIKES && !strcmp(u[2].sensorInternalId, "L0A0B0C"));
    assert(u[3].used() && !u[3].sensorInternalId[0] && u[3].field == SF_DS2);
    for (int i = 4; i < SERIES_MAX; i++) assert(!u[i].used());

    // a board value with a sensor, a wireless value without one: unused
    SeriesDef w;
    strcpy(w.name, "x"); w.field = SF_DS1; strcpy(w.sensorInternalId, "L3F9A2C"); assert(!w.used());
    w.field = SF_TEMP; w.sensorInternalId[0] = '\0';                               assert(!w.used());

    // damaged / foreign: unused slots, nothing else touched
    seriesUnpack("x|zz|moist\nA|L3F9A2C|nope\nB|L3F9A2C\n|L3F9A2C|moist\nC|0|moist\nD|garten|temp\nE|l3f9a2c|temp", u);
    for (int i = 0; i < SERIES_MAX; i++) assert(!u[i].used());   // no ID, unknown key, short, no name, no ID, a key, lower case
    // before A5c: a wireless line (radio ID) is dropped, a board probe line ("00000000") kept
    seriesUnpack("Feuchte|510F651B|moist\nProbe|00000000|ds1", u);
    assert(!u[0].used() && u[1].used() && u[1].field == SF_DS1 && !u[1].sensorInternalId[0]);
    seriesUnpack(nullptr, u);
    assert(!u[0].used());

    // names: '|' and control characters dropped, trimmed, UTF-8 not split
    char n[8];
    seriesCleanName("  a|b\tc  ", n, sizeof(n));          assert(!strcmp(n, "abc"));
    seriesCleanName("abcdef\xC3\xBC", n, sizeof(n));      assert(!strcmp(n, "abcdef"));
    seriesCleanName(nullptr, n, sizeof(n));               assert(!n[0]);

    // scaling
    assert(seriesEncode(SF_TEMP, 21.37f) == 214);
    assert(std::fabs(seriesDecode(SF_TEMP, 214) - 21.4f) < 1e-4);
    assert(seriesEncode(SF_LUX, 123456.0f) == 12346);       // 10-lx steps
    assert(seriesEncode(SF_CO2, 99999.0f) == 32767);        // clamped, never the gap
    assert(seriesEncode(SF_TEMP, -99999.0f) == -32767);
    assert(seriesEncode(SF_TEMP, NAN) == SERIES_GAP);
    assert(seriesEncode(SF_COUNT, 1.0f) == SERIES_GAP);

    // keys: same definition, same key; any change, another key
    SeriesDef a = d[0], b = d[0];
    assert(seriesKey(a) == seriesKey(b));
    b.field = SF_LEAF;            assert(seriesKey(a) != seriesKey(b));
    b = a; b.sensorInternalId[6] = 'D';      assert(seriesKey(a) != seriesKey(b));
    b = a; strcpy(b.name, "X");   assert(seriesKey(a) != seriesKey(b));
    assert(seriesFieldByKey("pm25") == SF_PM25 && seriesFieldByKey("x") == -1);
    // the board's air sensor: board values (no sensor ID), stored by their own keys
    {
        assert(seriesFieldByKey("btemp") == SF_BTEMP && seriesFieldByKey("bhum") == SF_BHUM && seriesFieldByKey("bpress") == SF_BPRESS);
        assert(SERIES_FIELDS[SF_BTEMP].board && SERIES_FIELDS[SF_BTEMP].isTemp && SERIES_FIELDS[SF_BHUM].board && SERIES_FIELDS[SF_BPRESS].board);
        SeriesDef in[SERIES_MAX], out[SERIES_MAX];
        strcpy(in[0].name, "Innen"); in[0].field = SF_BTEMP;
        strcpy(in[1].name, "Druck"); in[1].field = SF_BPRESS;
        char buf[SERIES_PACKED_MAX];
        seriesPack(in, buf, sizeof(buf));
        seriesUnpack(buf, out);
        assert(out[0].used() && out[0].field == SF_BTEMP && !out[0].sensorInternalId[0]);
        assert(out[1].used() && out[1].field == SF_BPRESS);
    }
    // a board series keeps its key (and so its stored history) across the A5c change: the
    // key mixed a 4-byte radio ID of 0 before - the same bytes as now for "no sensor"
    {
        SeriesDef p;
        strcpy(p.name, "Probe"); p.field = SF_DS1;
        uint32_t h = 2166136261u;
        auto mix = [&h](const void* q, size_t n) { const uint8_t* x = (const uint8_t*)q; for (size_t i = 0; i < n; i++) { h ^= x[i]; h *= 16777619u; } };
        const uint32_t zero = 0;
        mix(p.name, strlen(p.name)); mix(&zero, 4); mix(&p.field, 1);
        assert(seriesKey(p) == (h ? h : 1));
    }

    // all 32 slots with the longest names and an own aggregation on every other one
    {
        SeriesDef f[SERIES_MAX];
        for (int i = 0; i < SERIES_MAX; i++) {
            memset(f[i].name, 'a' + i % 26, SERIES_NAME_LEN - 1);
            f[i].name[SERIES_NAME_LEN - 1] = '\0';
            snprintf(f[i].sensorInternalId, sizeof(f[i].sensorInternalId), "L%06X", 0xA00000 + i);
            f[i].field = (uint8_t)(i % SF_DS1);   // the wireless values
            seriesSetAgg(f[i], (uint8_t)(i % 2 ? SA_MAX : SA_DEFAULT));
            assert(f[i].used());
        }
        static char big[SERIES_PACKED_MAX];
        const size_t n = seriesPack(f, big, sizeof(big));
        assert(n > 0 && n < sizeof(big) - 1 && strlen(big) == n);
        SeriesDef g[SERIES_MAX];
        seriesUnpack(big, g);
        for (int i = 0; i < SERIES_MAX; i++) {
            assert(g[i].used() && !strcmp(g[i].name, f[i].name) && !strcmp(g[i].sensorInternalId, f[i].sensorInternalId));
            assert(g[i].field == f[i].field && seriesAgg(g[i]) == seriesAgg(f[i]) && seriesKey(g[i]) == seriesKey(f[i]));
        }
        assert(seriesAgg(g[1]) == SA_MAX && seriesAgg(g[4]) == SERIES_FIELDS[SF_STRIKES].agg && g[4].agg == SA_DEFAULT);
        // a buffer one byte short: cut at a whole line, never a partial one
        SeriesDef h2[SERIES_MAX];
        const size_t m = seriesPack(f, big, n);
        assert(m < n);
        seriesUnpack(big, h2);
        for (int i = 0; i < SERIES_MAX - 1; i++) assert(h2[i].used());
        assert(!h2[SERIES_MAX - 1].used());
    }

    // aggregation: stored only when not the value's default; unknown keys give the default
    {
        SeriesDef arr[SERIES_MAX];
        SeriesDef& a2 = arr[0];
        strcpy(a2.name, "Blitz"); strcpy(a2.sensorInternalId, "L0A0B0C"); a2.field = SF_STRIKES;
        seriesSetAgg(a2, SA_SUM);   assert(a2.agg == SA_DEFAULT && seriesAgg(a2) == SA_SUM);
        const uint32_t k0 = seriesKey(a2);
        seriesSetAgg(a2, SA_MAX);   assert(a2.agg == SA_MAX && seriesKey(a2) != k0);
        char t[96];
        seriesPack(arr, t, sizeof(t));
        assert(!strncmp(t, "Blitz|L0A0B0C|strikes|max\n", 26));
        SeriesDef u2[SERIES_MAX];
        seriesUnpack("A|L0A0B0C|strikes|min\nB|L0A0B0C|temp|sum\nC|L0A0B0C|temp|weird\nD|B|ds1|mean", u2);
        assert(seriesAgg(u2[0]) == SA_MIN && seriesAgg(u2[1]) == SA_SUM);
        assert(u2[2].used() && u2[2].agg == SA_DEFAULT && seriesAgg(u2[2]) == SA_MEAN);
        assert(u2[3].used() && u2[3].agg == SA_DEFAULT);
        assert(seriesAggByKey("max") == SA_MAX && seriesAggByKey("avg") == -1);
        SeriesDef off;
        assert(seriesAgg(off) == SA_MEAN);
    }

    // Home Assistant: object id per slot, a template on the "series" object, unit and class from the value
    {
        SeriesDef t2;
        strcpy(t2.name, "Gew\xC3\xA4" "chshaus"); strcpy(t2.sensorInternalId, "L3F9A2C"); t2.field = SF_TEMP;
        SeriesHaEntity e;
        seriesHaEntity(2, t2, false, e);
        assert(!strcmp(e.key, "series_3") && !strcmp(e.unit, "\xC2\xB0" "C") && !strcmp(e.deviceClass, "temperature"));
        assert(!strcmp(e.tmpl, "{{ (value_json.series | default([]) | selectattr('slot', 'eq', 3) | map(attribute='value') | first) | default(None) }}"));
        seriesHaEntity(2, t2, true, e);     assert(!strcmp(e.unit, "\xC2\xB0" "F"));
        t2.field = SF_CO2;   seriesHaEntity(31, t2, false, e);
        assert(!strcmp(e.key, "series_32") && !strcmp(e.unit, "ppm") && !strcmp(e.deviceClass, "carbon_dioxide") && strlen(e.tmpl) < sizeof(e.tmpl) - 1);
        t2.field = SF_STRIKES; seriesHaEntity(0, t2, false, e);   assert(!e.unit[0] && !e.deviceClass);
    }

    {
        SeriesDef* defs = seriesDefs();   // the legacy store (only the migration reads it)
        assert(defs && !defs[0].used());
        seriesDefsChanged();
    }
    {   // a slot rewritten on one task (the settings POST) while another copies it:
        // every copy is one whole definition, never a mix of the old and the new
        SeriesDef a, b;
        strcpy(a.name, "aaaaaaaaaaaaaaaaaaaaaaa"); strcpy(a.sensorInternalId, "LAAAAAA"); a.field = SF_MOIST;
        strcpy(b.name, "bbbbbbbbbbbbbbbbbbbbbbb"); b.field = SF_DS2;
        SeriesDef* defs = seriesDefs();
        { SeriesGuard g; defs[9] = a; }
        std::thread writer([&] {
            for (int i = 0; i < 200000; i++) { SeriesGuard g; defs[9] = (i & 1) ? b : a; }
        });
        int torn = 0;
        for (int i = 0; i < 200000; i++) {
            SeriesDef c;
            { SeriesGuard g; c = defs[9]; }
            const bool isA = !memcmp(&c, &a, sizeof(c)), isB = !memcmp(&c, &b, sizeof(c));
            if (!isA && !isB) torn++;
        }
        writer.join();
        assert(torn == 0);
        // the stored form under the lock: round trip of all slots
        char packed[SERIES_PACKED_MAX];
        seriesPackLocked(packed, sizeof(packed));
        SeriesDef before[SERIES_MAX];
        for (int i = 0; i < SERIES_MAX; i++) { SeriesGuard g; before[i] = defs[i]; }
        seriesUnpackLocked(packed);
        for (int i = 0; i < SERIES_MAX; i++) { SeriesGuard g; assert(seriesKey(defs[i]) == seriesKey(before[i])); }
    }
    {   // the settings page's combined choice "<source>:<value>"
        SeriesDef a;
        char out[24], src[8];
        int f;
        seriesChoiceFormat(a, out, sizeof(out));
        assert(!out[0]);
        strcpy(a.name, "x"); a.field = SF_DS2;
        seriesChoiceFormat(a, out, sizeof(out));
        assert(!strcmp(out, "B:16") && seriesChoiceParse(out, src, f) && !strcmp(src, "B") && f == SF_DS2);
        strcpy(a.sensorInternalId, "L3F9A2C"); a.field = SF_MOIST;
        seriesChoiceFormat(a, out, sizeof(out));
        assert(!strcmp(out, "L3F9A2C:2") && seriesChoiceParse(out, src, f) && !strcmp(src, "L3F9A2C") && f == SF_MOIST);
        assert(!seriesChoiceParse("", src, f) && !seriesChoiceParse("B", src, f) && !seriesChoiceParse("B:", src, f));
        char past[8]; snprintf(past, sizeof(past), "B:%d", (int)SF_COUNT);   // one past the last value
        assert(!seriesChoiceParse(past, src, f) && !seriesChoiceParse("B:-1", src, f) && !seriesChoiceParse("B:2x", src, f));
        assert(!seriesChoiceParse("Q123456:2", src, f) && !seriesChoiceParse(":2", src, f) && !seriesChoiceParse("L3F9A2CZZ:2", src, f));
        assert(!seriesChoiceParse(nullptr, src, f));

        // ---- pool series: a quantity's field + the value's key ----
        for (int q = 0; q < VQ_COUNT; q++) {   // the series fields use the scale of the quantity table
            const SeriesFieldInfo& fi = SERIES_FIELDS[SF_POOL_FIRST + q];
            assert(seriesIsPool((uint8_t)(SF_POOL_FIRST + q)) && seriesPoolQuantity((uint8_t)(SF_POOL_FIRST + q)) == q);
            assert(fi.step == VP_QUANTITIES[q].step && fi.decimals == VP_QUANTITIES[q].decimals && fi.isTemp == (VP_QUANTITIES[q].kind == PK_TEMP));
            assert(!strcmp(fi.unit, VP_QUANTITIES[q].unit) && !fi.board && fi.key[0] == '~' && !strcmp(fi.key + 1, VP_QUANTITIES[q].key));
        }
        assert(!seriesIsPool(SF_BPRESS) && !seriesIsPool(SF_COUNT));
        SeriesDef pd;
        strcpy(pd.name, "Akku"); strcpy(pd.sensorInternalId, "L3F9A2C"); pd.field = SF_P_VOLTAGE;
        assert(!pd.used());                                 // a pool series needs its key
        strcpy(pd.valueKey, "vbat");
        assert(pd.used());
        SeriesDef notPool;
        strcpy(notPool.name, "x"); strcpy(notPool.sensorInternalId, "L3F9A2C"); notPool.field = SF_MOIST; strcpy(notPool.valueKey, "vbat");
        assert(!notPool.used());                            // a key on a fixed field is damage
        seriesChoiceFormat(pd, out, sizeof(out));
        assert(!strcmp(out, "L3F9A2C:36@vbat") || strstr(out, "@vbat"));
        char vk[VP_KEY_LEN];
        assert(seriesChoiceParse(out, src, f, vk) && !strcmp(src, "L3F9A2C") && f == SF_P_VOLTAGE && !strcmp(vk, "vbat"));
        assert(!seriesChoiceParse(out, src, f));            // the caller does not take pool values
        assert(!seriesChoiceParse("L3F9A2C:2@vbat", src, f, vk));          // a fixed field with a key
        char nokey[24]; snprintf(nokey, sizeof nokey, "L3F9A2C:%d", (int)SF_P_VOLTAGE);
        assert(!seriesChoiceParse(nokey, src, f, vk));      // a pool field without a key
        char badkey[40]; snprintf(badkey, sizeof badkey, "L3F9A2C:%d@Vbat", (int)SF_P_VOLTAGE);
        assert(!seriesChoiceParse(badkey, src, f, vk));     // keys are in lower case
        // stored form round trip, with a non-default aggregation too
        SeriesDef pin[SERIES_MAX], pout[SERIES_MAX];
        pin[0] = pd;
        pin[2] = pd; strcpy(pin[2].name, "Akku max"); strcpy(pin[2].valueKey, "soil_moisture"); pin[2].field = SF_P_SOIL_MOISTURE; seriesSetAgg(pin[2], SA_MAX);
        char pbuf[SERIES_PACKED_MAX];
        const size_t pn = seriesPack(pin, pbuf, sizeof(pbuf));
        assert(pn > 0 && strstr(pbuf, "Akku|L3F9A2C|~voltage@vbat") && strstr(pbuf, "~soil_moisture@soil_moisture|max"));
        seriesUnpack(pbuf, pout);
        assert(pout[0].used() && pout[0].field == SF_P_VOLTAGE && !strcmp(pout[0].valueKey, "vbat"));
        assert(pout[2].used() && pout[2].field == SF_P_SOIL_MOISTURE && !strcmp(pout[2].valueKey, "soil_moisture") && seriesAgg(pout[2]) == SA_MAX);
        assert(seriesKey(pout[0]) == seriesKey(pin[0]) && seriesKey(pin[0]) != seriesKey(pin[2]));
        SeriesDef other = pd; strcpy(other.valueKey, "vsolar");
        assert(seriesKey(other) != seriesKey(pd));          // another value of the sensor: another history
        // damaged lines give an unused slot
        seriesUnpack("A|L3F9A2C|~voltage\nB|L3F9A2C|~voltage@\nC|L3F9A2C|temp@vbat\nD|L3F9A2C|~nope@x", pout);
        assert(!pout[0].used() && !pout[1].used() && !pout[2].used() && !pout[3].used());
    }
    return 0;
}
