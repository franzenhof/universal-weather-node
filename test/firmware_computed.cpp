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
    assert(compValidate(*s, *t, *plan, issue));
    {
        CompSettings x = *s;
        strcpy(x.v[0].key, "Bad");
        assert(!compValidate(x, *t, *plan, issue) && issue.err == CE_KEY && issue.row == 0);
        x = *s; strcpy(x.v[1].key, "dew"); x.v[1].group = 0;
        assert(!compValidate(x, *t, *plan, issue) && issue.err == CE_DUPLICATE);
        x = *s; x.v[0].group = 5;
        assert(!compValidate(x, *t, *plan, issue) && issue.err == CE_GROUP);
        x = *s; x.v[0].quantity = VQ_COUNT;
        assert(!compValidate(x, *t, *plan, issue) && issue.err == CE_QUANTITY);
        x = *s; x.v[0].kind = VKIND_COUNT;
        assert(!compValidate(x, *t, *plan, issue) && issue.err == CE_KIND);
        CompSettings full;
        for (int i = 0; i < COMP_GROUP_MAX + 1; i++) { char k[8]; snprintf(k, sizeof(k), "k%d", i); addRow(full, 0, k, "1"); }
        assert(!compValidate(full, *t, *plan, issue) && issue.err == CE_GROUP_FULL);
    }

    // order: a chain is evaluated from the end, whatever the page order
    {
        CompSettings x;
        addRow(x, 0, "c", "gh.b + 1");
        addRow(x, 0, "b", "air.a * 2");
        addRow(x, 1, "a", "5");
        assert(compOrder(x, *t, *plan, nullptr, 0) && plan->n == 3 && plan->nA == 3);
        assert(plan->order[0] == 2 && plan->order[1] == 1 && plan->order[2] == 0);
        // diamond
        CompSettings d;
        addRow(d, 0, "top", "gh.l + gh.r");
        addRow(d, 0, "l", "air.base + 1");
        addRow(d, 0, "r", "air.base + 2");
        addRow(d, 1, "base", "1");
        assert(compOrder(d, *t, *plan, nullptr, 0) && plan->order[0] == 3 && plan->order[3] == 0);
        // the age suffix counts as a use
        CompSettings g;
        addRow(g, 0, "x", "gh.y.age");
        addRow(g, 0, "y", "1");
        assert(compOrder(g, *t, *plan, nullptr, 0) && plan->order[0] == 1);
        // a dependency in an untaken branch still counts (the order is static)
        CompSettings u;
        addRow(u, 0, "x", "if 1 then 1 else gh.y endif");
        addRow(u, 0, "y", "gh.x");
        char why[96];
        assert(!compOrder(u, *t, *plan, why, sizeof(why)) && strstr(why, "gh.x") && strstr(why, "gh.y"));
    }
    // cycles, with the names spelt out
    {
        char why[96] = "";
        CompSettings x;
        addRow(x, 0, "a", "gh.a + 1");
        assert(!compOrder(x, *t, *plan, why, sizeof(why)) && !strcmp(why, "gh.a -> gh.a"));
        CompSettings y;
        addRow(y, 0, "a", "air.b");
        addRow(y, 1, "b", "gh.a");
        assert(!compOrder(y, *t, *plan, why, sizeof(why)) && strstr(why, "gh.a") && strstr(why, "air.b") && strstr(why, " -> "));
        assert(!compValidate(y, *t, *plan, issue) && issue.err == CE_CYCLE && strstr(issue.why, "air.b"));
        CompSettings z;
        addRow(z, 0, "a", "gh.b"); addRow(z, 0, "b", "air.c"); addRow(z, 1, "c", "gh.a");
        assert(!compOrder(z, *t, *plan, why, sizeof(why)) && strstr(why, "gh.a") && strstr(why, "gh.b") && strstr(why, "air.c"));
    }
    // rows of a group without a table entry do not take part
    {
        CompSettings x;
        addRow(x, 3, "a", "gh.zz");
        assert(compOrder(x, *t, *plan, nullptr, 0) && plan->n == 0);
        assert(compRowOfName(*s, *t, "gh.dew") == 0 && compRowOfName(*s, *t, "GH.DEW.age") == 0 && compRowOfName(*s, *t, "gh.nope") < 0);
    }

    // stages: station.* splits A / B, spreading through values that use a B value
    {
        CompSettings x;
        addRow(x, 0, "dd", "gh.st - 1");              // B through gh.st
        addRow(x, 0, "st", "station.temp * 2");       // B
        addRow(x, 1, "pure", "gh.dd + 0");            // B
        addRow(x, 1, "free", "air.base + 1");         // A
        addRow(x, 1, "base", "10");                   // A
        assert(compOrder(x, *t, *plan, nullptr, 0));
        assert(plan->n == 5 && plan->nA == 2);
        assert(!plan->stageB[3] && !plan->stageB[4] && plan->stageB[0] && plan->stageB[1] && plan->stageB[2]);
        assert(plan->order[0] == 4 && plan->order[1] == 3);                       // A: base, free
        assert(plan->order[2] == 1 && plan->order[3] == 0 && plan->order[4] == 2); // B: st, dd, pure
        // a station source on a B value loops, on an A value not
        assert(compStationLoop(*plan, x, *t, t->s[lsFindBySourceId(*t, compSensorId(0))].internalId, "st"));
        assert(compStationLoop(*plan, x, *t, t->s[lsFindBySourceId(*t, compSensorId(1))].internalId, "pure"));
        assert(!compStationLoop(*plan, x, *t, t->s[lsFindBySourceId(*t, compSensorId(1))].internalId, "base"));
        assert(!compStationLoop(*plan, x, *t, t->s[lsFindBySourceId(*t, compSensorId(1))].internalId, "nope"));
        assert(!compStationLoop(*plan, x, *t, "L000000", "st"));
    }
    // the station group
    assert(compStationFind("dew") && compStationFind("feels") && compStationFind("vpd") && !compStationFind("nope"));
    assert(!strcmp(compStationKeyOf("station.dew"), "dew") && !strcmp(compStationKeyOf("STATION.dew"), "dew"));
    assert(!compStationKeyOf("gh.dew") && !compStationKeyOf("stationx"));
    assert(!strcmp(compStationFind("dew")->formula, "dewpoint(station.temp, station.hum)"));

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
