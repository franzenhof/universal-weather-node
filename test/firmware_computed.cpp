// Computed values, pure part (src/computed.h): blob, keys, validation, order of evaluation, stages, templates.
#include "../src/computed.h"
#include "../src/storage_layout.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace {
uint32_t rnd() { static uint32_t n = 0x1000; return ++n; }

void addGroup(LogicalSensorTable& t, int j, const char* id)
{
    const int e = lsAdd(t, compSensorId(j), id, rnd);
    assert(e >= 0 && lsSetCustomId(t, e, id));
}
int addRow(CompSettings& s, int group, const char* key, const char* f, uint8_t q = VQ_NUMBER)
{
    const int n = compRowCount(s);
    assert(n < COMP_VALUES);
    CompValue& v = s.v[n];
    v.group = (uint8_t)group; v.quantity = q;
    strcpy(v.key, key); strcpy(v.f, f);
    return n;
}
}

int main()
{
    std::unique_ptr<CompSettings> s(new CompSettings()), back(new CompSettings());
    std::unique_ptr<LogicalSensorTable> t(new LogicalSensorTable());
    std::unique_ptr<CompPlan> plan(new CompPlan());
    CompIssue issue;
    const StationInputs none;
    addGroup(*t, 0, "gh");
    addGroup(*t, 1, "air");

    // keys and ids
    assert(compKeyCheck("dew") && compKeyCheck("vpd_leaf") && compKeyCheck("a1"));
    assert(!compKeyCheck("") && !compKeyCheck("1a") && !compKeyCheck("A") && !compKeyCheck("a-b") && !compKeyCheck("a.b"));
    assert(!compKeyCheck("abcdefghijklmnopqrstuvwx"));   // 24
    assert(compSlotOfId(compSensorId(0)) == 0 && compSlotOfId(compSensorId(7)) == 7 && compSlotOfId(compSensorId(8)) == -1 && compSlotOfId(0xE3000001UL) == -1);
    assert(lsCustomIdCheck("station") != LS_ID_OK);   // the predefined group's name is taken

    // blob round trip
    s->on[0] = 1;
    addRow(*s, 0, "dew", "dewpoint(air.temp, air.hum)", VQ_TEMPERATURE);
    addRow(*s, 1, "temp", "20");
    char longf[FORMULA_MAX_LEN + 1]; memset(longf, 'x', FORMULA_MAX_LEN); longf[FORMULA_MAX_LEN] = 0;
    addRow(*s, 1, "long", longf);
    s->v[1].kind = VKIND_COUNTER;
    std::unique_ptr<uint8_t[]> buf(new uint8_t[COMP_BLOB_MAX]);
    const size_t n = compPack(*s, buf.get(), COMP_BLOB_MAX);
    assert(n > 1 && buf[0] == STORED_COMPUTED_VALUES_VERSION);
    assert(compFromPayload(buf.get() + 1, n - 1, *back));
    assert(back->on[0] == 1 && back->on[1] == 0 && compRowCount(*back) == 3);
    assert(!strcmp(back->v[0].key, "dew") && back->v[0].quantity == VQ_TEMPERATURE && back->v[1].kind == VKIND_COUNTER);
    assert(strlen(back->v[2].f) == FORMULA_MAX_LEN && !back->v[3].used());
    assert(compPack(*s, buf.get(), n - 1) == 0);
    // damaged
    assert(!compFromPayload(buf.get() + 1, n - 2, *back) && !compAnyOn(*back) && compRowCount(*back) == 0);   // cut short
    buf[n] = 0;
    assert(!compFromPayload(buf.get() + 1, n, *back));                                                          // trailing byte
    assert(compPack(*s, buf.get(), COMP_BLOB_MAX) == n);
    buf[2] = 99;                                                                                            // row count too big
    assert(!compFromPayload(buf.get() + 1, n - 1, *back));
    assert(compPack(*s, buf.get(), COMP_BLOB_MAX) == n);
    buf[3] = 9;                                                                                             // group of row 0 invalid
    assert(!compFromPayload(buf.get() + 1, n - 1, *back));
    {
        CompSettings e;
        const size_t en = compPack(e, buf.get(), COMP_BLOB_MAX);
        assert(en > 1 && compFromPayload(buf.get() + 1, en - 1, *back) && !compAnyOn(*back) && compRowCount(*back) == 0);
    }

    // lookup helpers
    assert(compFindRow(*s, 0, "dew") == 0 && compFindRow(*s, 1, "dew") < 0 && compGroupRows(*s, 1) == 2);

    // validation
    assert(compValidate(*s, *t, none, *plan, issue));
    {
        CompSettings x = *s;
        strcpy(x.v[0].key, "Bad");
        assert(!compValidate(x, *t, none, *plan, issue) && issue.err == CE_KEY && issue.row == 0);
        x = *s; strcpy(x.v[1].key, "dew"); x.v[1].group = 0;
        assert(!compValidate(x, *t, none, *plan, issue) && issue.err == CE_DUPLICATE);
        x = *s; x.v[0].group = 5;
        assert(!compValidate(x, *t, none, *plan, issue) && issue.err == CE_GROUP);
        x = *s; x.v[0].quantity = VQ_COUNT;
        assert(!compValidate(x, *t, none, *plan, issue) && issue.err == CE_QUANTITY);
        x = *s; x.v[0].kind = VKIND_COUNT;
        assert(!compValidate(x, *t, none, *plan, issue) && issue.err == CE_KIND);
        CompSettings full;
        for (int i = 0; i < COMP_GROUP_MAX + 1; i++) { char k[8]; snprintf(k, sizeof(k), "k%d", i); addRow(full, 0, k, "1"); }
        assert(!compValidate(full, *t, none, *plan, issue) && issue.err == CE_GROUP_FULL);
    }

    // order: a chain is evaluated from the end, whatever the page order
    {
        CompSettings x;
        addRow(x, 0, "c", "gh.b + 1");
        addRow(x, 0, "b", "air.a * 2");
        addRow(x, 1, "a", "5");
        assert(compOrder(x, *t, none, *plan, nullptr, 0) && plan->n == 3 && plan->maxLevel == 0);
        assert(plan->order[0] == 2 && plan->order[1] == 1 && plan->order[2] == 0);
        // diamond
        CompSettings d;
        addRow(d, 0, "top", "gh.l + gh.r");
        addRow(d, 0, "l", "air.base + 1");
        addRow(d, 0, "r", "air.base + 2");
        addRow(d, 1, "base", "1");
        assert(compOrder(d, *t, none, *plan, nullptr, 0) && plan->order[0] == 3 && plan->order[3] == 0);
        // the age suffix counts as a use
        CompSettings g;
        addRow(g, 0, "x", "gh.y.age");
        addRow(g, 0, "y", "1");
        assert(compOrder(g, *t, none, *plan, nullptr, 0) && plan->order[0] == 1);
        // a dependency in an untaken branch still counts (the order is static)
        CompSettings u;
        addRow(u, 0, "x", "if 1 then 1 else gh.y endif");
        addRow(u, 0, "y", "gh.x");
        char why[96];
        assert(!compOrder(u, *t, none, *plan, why, sizeof(why)) && strstr(why, "gh.x") && strstr(why, "gh.y"));
    }
    // cycles, with the names spelt out
    {
        char why[96] = "";
        CompSettings x;
        addRow(x, 0, "a", "gh.a + 1");
        assert(!compOrder(x, *t, none, *plan, why, sizeof(why)) && !strcmp(why, "gh.a -> gh.a"));
        CompSettings y;
        addRow(y, 0, "a", "air.b");
        addRow(y, 1, "b", "gh.a");
        assert(!compOrder(y, *t, none, *plan, why, sizeof(why)) && strstr(why, "gh.a") && strstr(why, "air.b") && strstr(why, " -> "));
        assert(!compValidate(y, *t, none, *plan, issue) && issue.err == CE_CYCLE && strstr(issue.why, "air.b"));
        CompSettings z;
        addRow(z, 0, "a", "gh.b"); addRow(z, 0, "b", "air.c"); addRow(z, 1, "c", "gh.a");
        assert(!compOrder(z, *t, none, *plan, why, sizeof(why)) && strstr(why, "gh.a") && strstr(why, "gh.b") && strstr(why, "air.c"));
    }
    // rows of a group without a table entry do not take part
    {
        CompSettings x;
        addRow(x, 3, "a", "gh.zz");
        assert(compOrder(x, *t, none, *plan, nullptr, 0) && plan->n == 0);
        assert(compRowOfName(*s, *t, "gh.dew") == 0 && compRowOfName(*s, *t, "GH.DEW.age") == 0 && compRowOfName(*s, *t, "gh.nope") < 0);
    }

    // levels: a row that reads station.* runs after the station is published (level 1), spreading through the rows that read it
    {
        CompSettings x;
        addRow(x, 0, "dd", "gh.st - 1");              // 1 through gh.st
        addRow(x, 0, "st", "station.temp * 2");       // 1
        addRow(x, 1, "pure", "gh.dd + 0");            // 1
        addRow(x, 1, "free", "air.base + 1");         // 0
        addRow(x, 1, "base", "10");                   // 0
        assert(compOrder(x, *t, none, *plan, nullptr, 0));
        assert(plan->n == 5 && plan->maxLevel == 1);
        assert(plan->level[3] == 0 && plan->level[4] == 0 && plan->level[0] == 1 && plan->level[1] == 1 && plan->level[2] == 1);
        assert(plan->order[0] == 4 && plan->order[1] == 3);                       // level 0: base, free
        assert(plan->order[2] == 1 && plan->order[3] == 0 && plan->order[4] == 2); // level 1: st, dd, pure
        for (int f = 0; f < SV_COUNT; f++) assert(plan->fieldLevel[f] == 0);
    }
    // the station's references take part: a base field has the level of the row it names, a reader of it one more
    {
        const std::string gh = std::string("@") + t->s[lsFindBySourceId(*t, compSensorId(0))].internalId;
        const std::string air = std::string("@") + t->s[lsFindBySourceId(*t, compSensorId(1))].internalId;
        char refs[SV_COUNT][SV_REF_LEN] = { "auto", "auto", "auto", "auto", "auto", "auto", "auto" };
        char parts[2][SV_REF_LEN] = { "", "" };
        StationInputs in;
        char why[96] = "";
        // Gyvate (wsf #131): UV from a formula over station.lux - level 1, the station UV is published after level 1
        CompSettings g;
        addRow(g, 0, "uv", "station.lux / 1000", VQ_UV_INDEX);   // 0
        addRow(g, 0, "uvx", "station.uv * 2");                   // 1
        strcpy(refs[SV_UV], (gh + ".uv").c_str());
        compStationInputs(g, *t, refs, parts, in);
        assert(in.rows[SV_UV] == 1ull && !in.rows[SV_LIGHT] && !in.rows[SV_TEMP]);
        assert(compOrder(g, *t, in, *plan, why, sizeof(why)));
        assert(plan->level[0] == 1 && plan->fieldLevel[SV_UV] == 1 && plan->fieldLevel[SV_LIGHT] == 0 && plan->level[1] == 2 && plan->maxLevel == 2);
        assert(plan->order[0] == 0 && plan->order[1] == 1);
        // humidity from a formula over station.temp: level 1, no special case; dew point reads T + H, so after it
        CompSettings h;
        addRow(h, 1, "hum", "station.temp * 2", VQ_HUMIDITY);     // 0
        addRow(h, 1, "dewx", "station.dew + 1");                  // 1
        addRow(h, 1, "tonly", "station.temp.max_today + 1");      // 2: a view of the temperature
        strcpy(refs[SV_UV], "auto");
        strcpy(refs[SV_HUM], (air + ".hum").c_str());
        compStationInputs(h, *t, refs, parts, in);
        assert(compOrder(h, *t, in, *plan, why, sizeof(why)));
        assert(plan->level[0] == 1 && plan->fieldLevel[SV_HUM] == 1 && plan->level[1] == 2 && plan->level[2] == 1 && plan->maxLevel == 2);
        assert(plan->order[0] == 0 && plan->order[1] == 2 && plan->order[2] == 1);   // by level
        // a two-step chain through the station: temp from a formula, humidity from one over station.temp, a reader of the humidity
        CompSettings c;
        addRow(c, 0, "t", "21", VQ_TEMPERATURE);                   // 0
        addRow(c, 0, "h", "station.temp + 40", VQ_HUMIDITY);       // 1
        addRow(c, 0, "x", "station.hum + station.press");          // 2
        strcpy(refs[SV_TEMP], (gh + ".t").c_str());
        strcpy(refs[SV_HUM], (gh + ".h").c_str());
        compStationInputs(c, *t, refs, parts, in);
        assert(compOrder(c, *t, in, *plan, why, sizeof(why)));
        assert(plan->level[0] == 0 && plan->fieldLevel[SV_TEMP] == 0 && plan->level[1] == 1 && plan->fieldLevel[SV_HUM] == 1);
        assert(plan->level[2] == 2 && plan->maxLevel == 2 && plan->fieldLevel[SV_PRESS] == 0);
        // a cycle through a base field, with its path
        CompSettings y;
        addRow(y, 0, "uv", "station.uv + 1", VQ_UV_INDEX);
        strcpy(refs[SV_TEMP], "auto"); strcpy(refs[SV_HUM], "auto");
        strcpy(refs[SV_UV], (gh + ".uv").c_str());
        compStationInputs(y, *t, refs, parts, in);
        assert(!compOrder(y, *t, in, *plan, why, sizeof(why)) && !strcmp(why, "gh.uv -> station.uv -> gh.uv"));
        assert(compOrder(y, *t, none, *plan, nullptr, 0));   // without the reference no cycle
        // a formula edit that closes the cycle through the stored reference is refused at the formula, with the path
        assert(!compValidate(y, *t, in, *plan, issue) && issue.err == CE_CYCLE && !strcmp(issue.why, "gh.uv -> station.uv -> gh.uv"));
        assert(compValidate(g, *t, none, *plan, issue));
        // ... across two rows and a derived key (station.feels reads the wind)
        CompSettings w;
        addRow(w, 0, "a", "station.feels - 1");
        addRow(w, 1, "w", "gh.a * 0", VQ_WIND_SPEED);
        strcpy(refs[SV_UV], "auto");
        strcpy(refs[SV_WIND], (air + ".w").c_str());
        compStationInputs(w, *t, refs, parts, in);
        assert(!compOrder(w, *t, in, *plan, why, sizeof(why)) && strstr(why, "station.wind") && strstr(why, "gh.a") && strstr(why, "air.w"));
        // the wind's parts: a single value's gust / direction; a whole group's own gust / dir
        CompSettings p;
        addRow(p, 0, "w", "3", VQ_WIND_SPEED);
        addRow(p, 0, "g", "5", VQ_WIND_SPEED);
        addRow(p, 0, "dir", "station.wind * 0");
        strcpy(refs[SV_WIND], (gh + ".w").c_str());
        strcpy(parts[0], (gh + ".g").c_str());
        compStationInputs(p, *t, refs, parts, in);
        assert(in.rows[SV_WIND] == 3ull);
        strcpy(parts[1], (gh + ".dir").c_str());
        compStationInputs(p, *t, refs, parts, in);
        assert(in.rows[SV_WIND] == 7ull && !compOrder(p, *t, in, *plan, why, sizeof(why)) && strstr(why, "gh.dir"));
        assert(!compValidate(p, *t, in, *plan, issue) && issue.err == CE_CYCLE && strstr(issue.why, "station.wind"));   // 4.1 never checked a gust / direction part
        strcpy(p.v[0].key, "wind");
        strcpy(refs[SV_WIND], gh.c_str());   // the whole group: its keys wind / gust / dir (here: wind and dir)
        compStationInputs(p, *t, refs, parts, in);
        assert(in.rows[SV_WIND] == 5ull);
        // Auto, off and a sensor add no edge
        strcpy(refs[SV_WIND], "auto"); strcpy(refs[SV_TEMP], ""); parts[0][0] = parts[1][0] = '\0';
        compStationInputs(p, *t, refs, parts, in);
        for (uint64_t r : in.rows) assert(!r);
        assert(compOrder(p, *t, in, *plan, nullptr, 0) && plan->maxLevel == 1);
    }
    // the derived fields are nodes: their edges follow from their formula (inputs / own value)
    {
        const std::string gh = std::string("@") + t->s[lsFindBySourceId(*t, compSensorId(0))].internalId;
        const char refs[SV_COUNT][SV_REF_LEN] = { "auto", "auto", "auto", "auto", "auto", "auto", "auto" };
        const char parts[2][SV_REF_LEN] = { "", "" };
        const int dew = STF_DERIVED + DF_DEW, qnh = STF_DERIVED + DF_QNH;
        StationInputs in;
        char why[96] = "";
        CompSettings d;
        addRow(d, 0, "dd", "station.dew + 1");          // 0
        addRow(d, 0, "t2", "5", VQ_TEMPERATURE);        // 1
        addRow(d, 0, "t3", "gh.dd * 2", VQ_TEMPERATURE); // 2
        compStationInputs(d, *t, refs, parts, in);     // defaults: dew reads station.temp + station.hum
        assert(!in.rows[dew] && in.fields[dew] == (svBit(SV_TEMP) | svBit(SV_HUM)) && in.fields[qnh] == svBit(SV_PRESS));
        assert(in.fields[STF_DERIVED + DF_FEELS] == (svBit(SV_TEMP) | svBit(SV_HUM) | svBit(SV_WIND)));
        assert(in.fields[STF_DERIVED + DF_ABSHUM] == (svBit(SV_TEMP) | svBit(SV_HUM)));
        // ET0: station.solar (the light source's W/m2) reads the light
        assert(in.fields[STF_DERIVED + DF_ET0] == (svBit(SV_TEMP) | svBit(SV_HUM) | svBit(SV_WIND) | svBit(SV_LIGHT) | svBit(SV_PRESS)));
        {
            char f[FORMULA_MAX_LEN + 1];
            assert(dfFormulaOf(DF_ET0, DfRefs(), *t, false, 300, f, sizeof f) &&
                   !strcmp(f, "et0(station.temp, station.hum, station.wind, station.solar, station.press)"));
            assert(dfFormulaOf(DF_ABSHUM, DfRefs(), *t, false, 300, f, sizeof f) && !strcmp(f, "abshum(station.temp, station.hum)"));
        }
        compStationInputs(d, *t, refs, parts, in, nullptr, true);   // QFF: built in
        assert(in.fields[qnh] == (svBit(SV_PRESS) | svBit(SV_TEMP) | svBit(SV_HUM)));
        DfRefs df;
        strcpy(df.in[DF_INFO[DF_DEW].slot], (gh + ".t2").c_str());   // dew from a row's temperature and station.hum
        compStationInputs(d, *t, refs, parts, in, &df);
        assert(in.rows[dew] == 2ull && in.fields[dew] == svBit(SV_HUM));
        assert(compOrder(d, *t, in, *plan, why, sizeof(why)) && plan->level[0] == 1 && plan->fieldLevel[dew] == 0 && plan->level[1] == 0);
        strcpy(df.in[DF_INFO[DF_DEW].slot], (gh + ".t3").c_str());   // t3 reads dd, which reads station.dew: a cycle
        compStationInputs(d, *t, refs, parts, in, &df);
        assert(!compOrder(d, *t, in, *plan, why, sizeof(why)) && strstr(why, "station.dew") && strstr(why, "gh.dd") && strstr(why, "gh.t3"));
        df = DfRefs();
        strcpy(df.own[DF_DEW], (gh + ".dd").c_str());                // dew as an own value that reads station.dew
        compStationInputs(d, *t, refs, parts, in, &df);
        assert(in.rows[dew] == 1ull && !in.fields[dew]);
        assert(!compOrder(d, *t, in, *plan, why, sizeof(why)) && !strcmp(why, "gh.dd -> station.dew -> gh.dd"));
        assert(!compValidate(d, *t, in, *plan, issue) && issue.err == CE_CYCLE);
    }
    // what a station key depends on
    assert(compStationReads("dew") == stfBit(STF_DERIVED + DF_DEW) && compStationReads("rain.today") == svBit(SV_RAIN));
    assert(compStationReads("hum.max24h") == svBit(SV_HUM) && compStationReads("sun.today") == svBit(SV_LIGHT));
    assert(compStationReads("nope") == STFB_ALL && compStationReads("qnh") == stfBit(STF_DERIVED + DF_QNH));
    assert(compStationReads("qnh.trend3h") == stfBit(STF_DERIVED + DF_QNH) && compStationReads("vpd") == stfBit(STF_DERIVED + DF_VPD));
    // the station group
    assert(compStationFind("dew") && compStationFind("feels") && compStationFind("vpd") && !compStationFind("nope"));
    assert(!strcmp(compStationKeyOf("station.dew"), "dew") && !strcmp(compStationKeyOf("STATION.dew"), "dew"));
    assert(!compStationKeyOf("gh.dew") && !compStationKeyOf("stationx"));
    for (int i = 0; i < DF_COUNT; i++) assert(compStationFind(DF_INFO[i].key) && dfOfKey(DF_INFO[i].key) == i);   // every derived field is a station row

    // templates parse and fit
    for (int i = 0; i < COMP_TEMPLATE_COUNT; i++) {
        const CompTemplate& tp = COMP_TEMPLATES[i];
        const char* names[4] = { "station.temp", "station.hum", "air.wind_speed_with_a_long_name", "x.tl" };
        char f[FORMULA_MAX_LEN + 1];
        assert(compTemplateFormula(tp, names, 4, f, sizeof(f)));
        if (!f[0]) continue;
        FormulaEnv env;
        env.unknownIsMissing = true;
        const FormulaResult r = formulaEval(f, env);
        assert(r.err == FE_OK);
    }
    {   // WBGT (TODO 43): the black globe of a sensor, the outdoor air from the station
        const CompTemplate* w = nullptr;
        for (int i = 0; i < COMP_TEMPLATE_COUNT; i++) if (!strcmp(COMP_TEMPLATES[i].id, "wbgt")) w = &COMP_TEMPLATES[i];
        assert(w && w->quantity == VQ_TEMPERATURE && !strcmp(w->key, "wbgt"));
        const char* names[3] = { "wn38.temp", "station.temp", "station.hum" };
        char f[FORMULA_MAX_LEN + 1];
        assert(compTemplateFormula(*w, names, 3, f, sizeof(f)) && !strcmp(f, "wbgt(wn38.temp, station.temp, station.hum)"));
    }
    {
        char tiny[8];
        const char* names[4] = { "a", "b", "c", "d" };
        assert(!compTemplateFormula(COMP_TEMPLATES[0], names, 4, tiny, sizeof(tiny)));
    }
    // renames: custom ID (prefix) and key (exact + the .age suffix); names only; too long = unchanged
    {
        CompSettings x;
        addRow(x, 0, "a", "dewpoint(gh.temp, GH.hum) + gh.temp.age + gh_other.temp + min(gh, 1)");
        addRow(x, 0, "b", "if gh.temp > 1 then ghx.temp else 0 endif");
        int nf = -1;
        assert(compRenameName(x, "gh", "garden", false, &nf) == 2 && nf == 0);
        assert(!strcmp(x.v[0].f, "dewpoint(garden.temp, garden.hum) + garden.temp.age + gh_other.temp + min(gh, 1)"));   // `gh` alone is no value name
        assert(!strcmp(x.v[1].f, "if garden.temp > 1 then ghx.temp else 0 endif"));   // ghx is another sensor
        assert(compRenameName(x, "garden.temp", "garden.t2", true, &nf) == 2 && strstr(x.v[0].f, "garden.t2, garden.hum") && strstr(x.v[0].f, "garden.t2.age"));
        assert(compRenameName(x, "garden.hum", "garden.humid", true) == 1 && strstr(x.v[0].f, "garden.humid"));
        assert(compRenameName(x, "nothing", "x", false) == 0);
        CompSettings big;
        std::string f;
        while (f.size() + 9 <= FORMULA_MAX_LEN) f += "gh.temp+1;";
        for (char& c : f) if (c == ';') c = ' ';
        addRow(big, 0, "l", f.c_str());
        assert(compRenameName(big, "gh", "a_much_longer_custom", false, &nf) == 0 && nf == 1 && !strcmp(big.v[0].f, f.c_str()));
    }
    puts("ok");
    return 0;
}
