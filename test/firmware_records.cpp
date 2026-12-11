// Records (src/records.cpp): the per-value store - entries, periods, roll-over at local midnight / month / year, daily-rain
// maxima, reset, the "v2" blob, the migration from the "v1" blob (the station's part of 4.0), the station's part back in that
// layout, and the JSON.
#include "records.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

Config gCfg;

static struct tm day(int y, int m, int d)
{
    struct tm t = {};
    t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_hour = 12;
    return t;
}

int main()
{
    std::unique_ptr<RecStore> rp(new RecStore());
    RecStore& r = *rp;
    recDefaults(r);
    assert(r.n == RQ_COUNT && recFind(r, "station.temp") == RQ_TEMP && recFind(r, "station.rain.rate") == RQ_RAINRATE);
    assert(r.e[RQ_GUST].maxOnly && r.e[RQ_RAINRATE].maxOnly && !r.e[RQ_TEMP].maxOnly);
    assert(recLocked("station.qnh") && !recLocked("station.dew") && !recLocked("@L3F9A2C.temp"));
    // a sensor's value: added once, the station's five cannot be removed
    assert(recAdd(r, "@L3F9A2C.temp") && recAdd(r, "@L3F9A2C.temp") && r.n == RQ_COUNT + 1);
    const int g = recFind(r, "@L3F9A2C.temp");
    assert(g == RQ_COUNT && !r.e[g].maxOnly);
    assert(!recRemove(r, "station.temp") && !recRemove(r, "@nope.x"));
    assert(!recAdd(r, "@L3F9A2C.a_key_that_is_far_too_long_to_fit"));

    // day 1
    assert(recRoll(r, day(2026, 12, 30)) && r.ymd == 20261230);
    assert(!recRoll(r, day(2026, 12, 30)));
    recUpdate(r, RQ_TEMP, 5.0f, 1000);
    recUpdate(r, RQ_TEMP, -2.0f, 2000);
    recUpdate(r, RQ_TEMP, 3.0f, 3000);
    recUpdate(r, RQ_GUST, 12.0f, 2500);
    recUpdate(r, RQ_TEMP, NAN, 3500);          // ignored
    recUpdate(r, g, 31.5f, 2600);
    recUpdate(r, g, 30.0f, 2700);
    recDailyRain(r, 4.0f);
    assert(r.e[RQ_TEMP].s.mn[RP_TODAY].v == -2.0f && r.e[RQ_TEMP].s.mn[RP_TODAY].t == 2000);
    assert(r.e[RQ_TEMP].s.mx[RP_TODAY].v == 5.0f && r.e[RQ_TEMP].s.mx[RP_ALL].t == 1000);
    assert(r.e[RQ_GUST].s.mn[RP_TODAY].t == 0);        // gust: maximum only
    assert(r.e[g].s.mn[RP_ALL].v == 30.0f && r.e[g].s.mx[RP_YEAR].v == 31.5f);
    // the refill from the history: a value that only came back rounded keeps the live record's exact time
    recUpdate(r, RQ_GUST, 12.04f, 2800, REC_PRIME_TOL);
    recUpdate(r, RQ_TEMP, -2.03f, 2900, REC_PRIME_TOL);
    assert(r.e[RQ_GUST].s.mx[RP_TODAY].t == 2500 && r.e[RQ_TEMP].s.mn[RP_TODAY].t == 2000);
    recUpdate(r, RQ_GUST, 12.5f, 2800, REC_PRIME_TOL);   // a real new extreme still wins
    assert(r.e[RQ_GUST].s.mx[RP_TODAY].v == 12.5f && r.e[RQ_GUST].s.mx[RP_TODAY].t == 2800);
    r.e[RQ_GUST].s.mx[RP_TODAY] = r.e[RQ_GUST].s.mx[RP_MONTH] = r.e[RQ_GUST].s.mx[RP_YEAR] = r.e[RQ_GUST].s.mx[RP_ALL] = RecVal{ 12.0f, 2500 };   // back to the state the checks below expect
    assert(r.rainDay[0].v == 4.0f && r.rainDay[0].t == 20261230);

    // day 2 (new year): yesterday = day 1, month and year cleared, all time kept
    assert(recRoll(r, day(2027, 1, 1)));
    assert(r.e[RQ_TEMP].s.mn[RP_YESTERDAY].v == -2.0f && r.e[RQ_TEMP].s.mx[RP_YESTERDAY].v == 5.0f);
    assert(r.e[RQ_TEMP].s.mx[RP_TODAY].t == 0 && r.e[RQ_TEMP].s.mx[RP_MONTH].t == 0 && r.e[RQ_TEMP].s.mx[RP_YEAR].t == 0);
    assert(r.e[g].s.mx[RP_YESTERDAY].v == 31.5f && r.e[g].s.mx[RP_YEAR].t == 0 && r.e[g].s.mx[RP_ALL].v == 31.5f);
    assert(r.e[RQ_TEMP].s.mx[RP_ALL].v == 5.0f && r.rainDay[2].v == 4.0f && r.rainDay[0].t == 0 && r.rainDay[1].t == 0);
    recUpdate(r, RQ_TEMP, 7.0f, 90000);
    recDailyRain(r, 1.0f);
    assert(r.e[RQ_TEMP].s.mx[RP_ALL].v == 7.0f && r.e[RQ_TEMP].s.mn[RP_ALL].v == -2.0f);
    assert(r.rainDay[1].v == 1.0f && r.rainDay[2].v == 4.0f);

    // a day later in the same month: month kept
    assert(recRoll(r, day(2027, 1, 2)));
    assert(r.e[RQ_TEMP].s.mx[RP_MONTH].v == 7.0f && r.e[RQ_TEMP].s.mx[RP_YESTERDAY].v == 7.0f && r.e[RQ_TEMP].s.mx[RP_TODAY].t == 0);

    // "v2" round trip; corruption / truncation refused; a newer one recognised
    {
        std::unique_ptr<uint8_t[]> blob(new uint8_t[REC_BLOB_MAX]);
        const size_t n = recEncode(r, blob.get(), REC_BLOB_MAX);
        assert(n > 0 && n < REC_BLOB_MAX && !recEncode(r, blob.get(), 20));
        std::unique_ptr<RecStore> back(new RecStore());
        assert(recDecode(blob.get(), n, *back) && back->n == r.n && back->ymd == r.ymd && !strcmp(back->e[g].ref, "@L3F9A2C.temp"));
        assert(!memcmp(&back->e[g].s, &r.e[g].s, sizeof(RecSet)) && back->e[RQ_GUST].maxOnly && back->rainDay[2].v == 4.0f);
        // decoded in place: an invalid blob leaves the target as it was (no temporary store on the stack, records.h)
        const RecStore before = *back;
        blob[12] ^= 1;
        assert(!recDecode(blob.get(), n, *back));
        assert(!memcmp(&before, back.get(), sizeof(RecStore)));
        // a decode over a fuller store: nothing of the old entries is left behind
        std::unique_ptr<RecStore> other(new RecStore());
        for (int i = 0; i < 20; i++) { char ref[REC_REF_LEN]; snprintf(ref, sizeof ref, "@L%06X.x", i); assert(recAdd(*other, ref)); }
        other->e[19].s.mx[RP_ALL] = RecVal{ 9.0f, 7 };
        blob[12] ^= 1;
        assert(recDecode(blob.get(), n, *other) && other->n == r.n && other->e[19].s.mx[RP_ALL].t == 0 && !other->e[19].ref[0]);
        recClear(*other);
        assert(other->n == 0 && other->ymd == 0 && !other->e[0].ref[0]);
        blob[12] ^= 1;
        blob[12] ^= 1;
        assert(!recDecode(blob.get(), n - 1, *back));
        assert(!recBlobIsNewer(blob.get(), n));
        blob[0] = '3';                                            // magic "REC3", little-endian: the digit first
        assert(recBlobIsNewer(blob.get(), n) && !recDecode(blob.get(), n, *back));
        // the full store fits the blob
        std::unique_ptr<RecStore> full(new RecStore());
        for (int i = 0; i < REC_VALUES_MAX; i++) { char ref[REC_REF_LEN]; snprintf(ref, sizeof ref, "@L%06X.k_twenty_three_chars_x", i); assert(recAdd(*full, ref)); }
        assert(!recAdd(*full, "@LFFFFFF.one_more"));
        assert(recEncode(*full, blob.get(), REC_BLOB_MAX) > 0);
    }

    // the station's part in the old layout ("v1"), and the migration from it: nothing of the station's records is lost
    {
        Records old;
        recToLegacy(r, old);
        assert(old.ymd == r.ymd && old.mx[RQ_TEMP][RP_ALL].v == 7.0f && old.mn[RQ_TEMP][RP_ALL].v == -2.0f && old.mx[RQ_GUST][RP_ALL].v == 12.0f);
        assert(old.mn[RQ_GUST][RP_ALL].t == 0 && old.rainDay[2].v == 4.0f);
        uint8_t blob[RECORDS_BLOB_SIZE];
        recordsEncode(old, blob);
        Records back;
        assert(recordsDecode(blob, sizeof(blob), back) && memcmp(&back, &old, sizeof(old)) == 0);
        blob[10] ^= 1;
        assert(!recordsDecode(blob, sizeof(blob), back));
        assert(!recordsDecode(blob, sizeof(blob) - 1, back));
        std::unique_ptr<RecStore> m(new RecStore());
        recFromLegacy(old, *m);
        assert(m->n == RQ_COUNT && m->ymd == r.ymd && m->rainDay[2].v == 4.0f);
        for (int q = 0; q < RQ_COUNT; q++) assert(!memcmp(&m->e[q].s, &r.e[q].s, sizeof(RecSet)));   // the station's five 1:1
        assert(recFind(*m, "@L3F9A2C.temp") < 0);
        // a newer firmware's "v1" ("REC2", other size): recognised, so the store keeps it
        uint8_t newer[RECORDS_BLOB_SIZE + 16] = {};
        recordsEncode(old, newer);
        assert(!recordsBlobIsNewer(newer, RECORDS_BLOB_SIZE));
        newer[0] = '2';
        assert(recordsBlobIsNewer(newer, sizeof(newer)) && !recordsDecode(newer, sizeof(newer), back));
        newer[0] = '2'; newer[2] = 'X';                           // not a records blob at all
        assert(!recordsBlobIsNewer(newer, sizeof(newer)) && !recordsBlobIsNewer(newer, 3) && !recordsBlobIsNewer(nullptr, 8));
    }

    // a key renamed: the reference follows
    assert(recRename(r, "L3F9A2C", "temp", "globe") == 1 && recFind(r, "@L3F9A2C.globe") == g && recRename(r, "L3F9A2C", "temp", "x") == 0);
    assert(recRename(r, "L3F9A2C", "globe", "temp") == 1);

    // JSON: units, entries only where recorded, rainDayMax date, the other values with their info
    JsonDocument doc;
    gCfg.unitSystem = 0;
    recordsJson(doc, r, gCfg, true);
    assert(doc["valid"] == true && doc["tempUnit"] == std::string("C") && doc["values"].isNull());
    assert(doc["month"]["tempMax"]["value"].as<float>() == 7.0f);
    assert(std::string(doc["month"]["tempMax"]["time"].as<const char*>()) == "1970-01-02T01:00:00Z");
    assert(doc["today"]["tempMax"].isNull() && doc["allTime"]["gustMax"]["value"].as<float>() == 12.0f);
    assert(std::string(doc["allTime"]["rainDayMax"]["date"].as<const char*>()) == "2026-12-30");
    assert(doc["today"]["rainDayMax"].isNull());
    auto info = [](const char* ref, RecInfo& o, void*) -> bool {
        if (strcmp(ref, "@L3F9A2C.temp")) return false;
        strcpy(o.name, "wn38.temp"); o.quantity = "temperature"; o.unit = "°C"; o.kind = PK_TEMP; o.decimals = 1;
        return true;
    };
    recordsJson(doc, r, gCfg, true, info);
    assert(doc["values"].size() == 1 && doc["values"][0]["name"] == std::string("wn38.temp") && doc["values"][0]["unit"] == std::string("C"));
    assert(doc["values"][0]["allTime"]["max"]["value"].as<float>() == 31.5f && doc["values"][0]["allTime"]["min"]["value"].as<float>() == 30.0f);
    assert(doc["values"][0]["today"]["max"].isNull() && doc["values"][0]["decimals"] == 1);
    gCfg.unitSystem = 1;
    recordsJson(doc, r, gCfg, true, info);
    assert(doc["tempUnit"] == std::string("F") && std::fabs(doc["month"]["tempMax"]["value"].as<float>() - 44.6f) < 0.01f);
    assert(doc["values"][0]["unit"] == std::string("F") && std::fabs(doc["values"][0]["allTime"]["max"]["value"].as<float>() - 88.7f) < 0.01f);
    recordsJson(doc, r, gCfg, false);
    assert(doc["valid"] == false);

    // reset: periods only, then everything; the entries stay
    recReset(r, false);
    assert(r.e[RQ_TEMP].s.mx[RP_MONTH].t == 0 && r.e[RQ_TEMP].s.mx[RP_YESTERDAY].t == 0 && r.e[RQ_TEMP].s.mx[RP_ALL].v == 7.0f && r.rainDay[2].t);
    recReset(r, true);
    assert(r.e[RQ_TEMP].s.mx[RP_ALL].t == 0 && r.rainDay[2].t == 0 && r.ymd == 20270102 && r.n == RQ_COUNT + 1);
    assert(recRemove(r, "@L3F9A2C.temp") && r.n == RQ_COUNT && recFind(r, "@L3F9A2C.temp") < 0);

    puts("records ok");
    {   // the clock steps back over midnight (a better time source): today stays, yesterday is not overwritten
        std::unique_ptr<RecStore> bp(new RecStore());
        RecStore& b = *bp;
        recDefaults(b);
        recRoll(b, day(2027, 1, 1));
        recUpdate(b, RQ_TEMP, 7.0f, 1000);
        assert(recRoll(b, day(2027, 1, 2)));
        recUpdate(b, RQ_TEMP, 4.0f, 2000);
        assert(!recRoll(b, day(2027, 1, 1)) && b.ymd == 20270102);
        assert(b.e[RQ_TEMP].s.mx[RP_TODAY].v == 4.0f && b.e[RQ_TEMP].s.mx[RP_YESTERDAY].v == 7.0f);
        assert(!recRoll(b, day(2027, 1, 2)));
        assert(recRoll(b, day(2026, 12, 30)) && b.ymd == 20261230);   // further back: a real date change
    }
    return 0;
}
