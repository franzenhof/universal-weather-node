// The dashboard as an output (src/dash_cfg.cpp): axes from the curves' units, refused third unit, curves need recorded values,
// stored form, prune / rename, the preset equals today's chart list.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "board_table.h"
#include "dash_cfg.h"
#include "dash_issue.h"
#include "i18n.h"
#include "ls_host.h"

static void curve(DashChart& c, const char* ref, const char* color = "#112233")
{
    DashCurve& cv = c.c[c.n++];
    strlcpy(cv.ref, ref, sizeof cv.ref);
    assert(dashColorParse(color, cv));
}

int main()
{
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    btEnsure(lsTestTable(), lsRandom);
    HistCfg h;
    mdHistory(h, HMP_BATTERY | HMP_UVINPUT | HMP_DS1 | HMP_DS2 | HMP_DS3, lsTestTable());

    // ---- colours ----
    DashCurve cv;
    char t[8];
    assert(dashColorParse("#e2694f", cv) && cv.r == 0xe2 && cv.g == 0x69 && cv.b == 0x4f);
    dashColorText(cv, t);
    assert(!strcmp(t, "#e2694f"));
    for (const char* bad : { "", "e2694f", "#e2694", "#e2694ff", "#gg0000" }) assert(!dashColorParse(bad, cv));
    assert(!dashColorParse(nullptr, cv));
    assert(dashColorParse("#ABCDEF", cv) && cv.r == 0xAB);

    // ---- axes: first unit left, a second unit right, two temperatures share one ----
    {
        DashChart c;
        uint8_t axis[DASH_CURVES_MAX];
        curve(c, "station.temp"); curve(c, "station.dew");
        assert(dashAxes(c, axis) == 1 && axis[0] == 0 && axis[1] == 0);
        curve(c, "station.hum");
        assert(dashAxes(c, axis) == 2 && axis[2] == 1);
        curve(c, "station.qnh");
        assert(dashAxes(c, axis) == 3 && axis[3] == 2);   // three units: refused by dashCheck
        DashChart r;
        curve(r, "station.hum"); curve(r, "station.temp"); curve(r, "station.hum");
        assert(dashAxes(r, axis) == 2 && axis[0] == 0 && axis[1] == 1 && axis[2] == 0);   // reorder curves to swap the sides
        DashChart bad;
        curve(bad, "station.nonsense");
        assert(dashAxes(bad, axis) == -1);
    }

    // ---- dashCheck ----
    {
        DashCfg d;
        DashIssue is;
        DashChart& c = d.ch[d.n++];
        strlcpy(c.title, "T", sizeof c.title);
        curve(c, "station.temp"); curve(c, "station.hum");
        assert(dashCheck(d, h, is) && is.err == DE_OK);
        curve(d.ch[0], "station.qnh");   // three units
        assert(!dashCheck(d, h, is) && is.err == DE_UNITS && is.chart == 0);
        d.ch[0].n = 2;
        // a curve of a value that is not recorded
        HistCfg thin = h;
        const int at = hcFind(thin, "station.dew");
        for (int k = at; k + 1 < thin.n; k++) thin.v[k] = thin.v[k + 1];
        thin.n--;
        curve(d.ch[0], "station.dew");
        d.ch[0].n = 3;
        assert(!dashCheck(d, thin, is) && is.err == DE_NOT_RECORDED && is.curve == 2 && !strcmp(is.why, "station.dew"));
        assert(dashCheck(d, h, is));
        strlcpy(d.ch[0].c[2].ref, "station.nonsense", sizeof d.ch[0].c[2].ref);
        assert(!dashCheck(d, h, is) && is.err == DE_REF);
        d.ch[0].n = 2;
        d.ch[0].title[0] = '\0';
        assert(dashCheck(d, h, is));   // an empty title is the automatic title
        strlcpy(d.ch[0].title, "T", sizeof d.ch[0].title);
        d.ch[0].n = 0;
        assert(!dashCheck(d, h, is) && is.err == DE_NO_CURVE);
        d.n = DASH_CHARTS_MAX + 1;
        assert(!dashCheck(d, h, is) && is.err == DE_COUNT);
    }

    // ---- the sentence for a refused dashboard: chart name, value name, reason; never the internal ID ----
    {
        i18nSet(0);
        DashCfg d;
        DashIssue is;
        char msg[400];
        auto name = [](const char* ref, char* out, size_t len) { if (!strcmp(ref, "station.dew")) strlcpy(out, "station.dew (Roof)", len); };
        DashChart& c = d.ch[d.n++];
        strlcpy(c.title, "Pressure", sizeof c.title);
        curve(c, "station.temp"); curve(c, "station.hum"); curve(c, "station.qnh");
        assert(!dashCheck(d, h, is));
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(!strcmp(msg, "Dashboard, chart \"Pressure\": more than two different units (\xC2\xB0" "C, %, hPa). A chart has only a left and a right axis. Move a curve to another chart."));
        strlcpy(c.title, "@pressureQnh", sizeof c.title);   // a preset shows its text
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(strstr(msg, "chart \"Pressure (QNH)\":"));
        c.title[0] = '\0';                                  // automatic title: the number
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(strstr(msg, "chart 1:"));
        c.n = 1;
        strlcpy(c.c[0].ref, "@L8686F1.press", sizeof c.c[0].ref);
        assert(!dashCheck(d, h, is) && is.err == DE_REF);
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(!strcmp(msg, "Dashboard, chart 1: the value \"press\" no longer exists (its sensor was removed or renamed). Remove this curve from the chart."));
        HistCfg thin = h;
        const int at = hcFind(thin, "station.dew");
        for (int k = at; k + 1 < thin.n; k++) thin.v[k] = thin.v[k + 1];
        thin.n--;
        strlcpy(c.c[0].ref, "station.dew", sizeof c.c[0].ref);
        assert(!dashCheck(d, thin, is) && is.err == DE_NOT_RECORDED);
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(!strcmp(msg, "Dashboard, chart 1: the value \"station.dew (Roof)\" has no history. Tick it in the list of values above, or remove this curve."));
        c.n = 0;
        assert(!dashCheck(d, h, is) && is.err == DE_NO_CURVE);
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(strstr(msg, "chart 1: it needs between 1 and 6 curves"));
        d.n = DASH_CHARTS_MAX + 1;
        assert(!dashCheck(d, h, is) && is.err == DE_COUNT);
        dashIssueText(is, d, name, msg, sizeof msg);
        assert(!strcmp(msg, "Dashboard: more than 24 charts. Remove a chart."));
    }

    // ---- stored form ----
    {
        DashCfg d;
        mdDashboard(d, h, lsTestTable());
        static uint8_t blob[DASH_BLOB_MAX];
        const size_t n = dashPack(d, blob, sizeof blob);
        assert(n > 2 && n <= DASH_BLOB_MAX && blob[0] == DASH_BLOB_VERSION && blob[1] == d.n);
        assert(dashPack(d, blob, n - 1) == 0);
        DashCfg u;
        assert(dashUnpack(u, blob, n) && u.n == d.n);
        for (int k = 0; k < d.n; k++) {
            assert(!strcmp(u.ch[k].title, d.ch[k].title) && !strcmp(u.ch[k].group, d.ch[k].group) && u.ch[k].n == d.ch[k].n);
            for (int j = 0; j < d.ch[k].n; j++)
                assert(!strcmp(u.ch[k].c[j].ref, d.ch[k].c[j].ref) && u.ch[k].c[j].r == d.ch[k].c[j].r && u.ch[k].c[j].b == d.ch[k].c[j].b);
        }
        uint8_t bad[DASH_BLOB_MAX];
        memcpy(bad, blob, n);
        bad[0] = 3;
        assert(!dashUnpack(u, bad, n) && u.n == 0);
        assert(!dashUnpack(u, blob, n - 1) && u.n == 0 && !dashUnpack(u, blob, 1) && !dashUnpack(u, nullptr, 9));
        // a chart with an empty title (the automatic one) survives the stored form
        DashCfg auto1;
        curve(auto1.ch[0], "station.temp");
        auto1.n = 1;
        uint8_t ab[DASH_BLOB_MAX];
        DashCfg back;
        assert(dashUnpack(back, ab, dashPack(auto1, ab, sizeof ab)) && back.n == 1 && !back.ch[0].title[0] && back.ch[0].n == 1);
        // the maximum fits the declared blob size
        DashCfg full;
        for (int k = 0; k < DASH_CHARTS_MAX; k++) {
            const int w = snprintf(full.ch[k].title, sizeof full.ch[k].title, "chart title %d of the longest xx", k);   // cut on purpose
            (void)w;
            snprintf(full.ch[k].group, sizeof full.ch[k].group, "a long group heading %d", k);
            for (int j = 0; j < DASH_CURVES_MAX; j++) curve(full.ch[k], "@L3F9A2C.abcdefghijklmnopqrstuv");
            full.n++;
        }
        assert(dashPack(full, blob, sizeof blob) == DASH_BLOB_MAX - 0 || dashPack(full, blob, sizeof blob) <= DASH_BLOB_MAX);
        assert(dashUnpack(u, blob, dashPack(full, blob, sizeof blob)) && u.n == DASH_CHARTS_MAX && u.ch[23].n == DASH_CURVES_MAX);
    }

    // ---- cards ----
    {
        DashCfg d;
        char t[DASH_CARDS * 16 + 8];
        dashCardsText(d, t);
        assert(!strcmp(t, "humidityPct,pressureQnh,windSpeed,rainMm,uvIndex,batteryVolt"));
        assert(dashCardsParse("batteryVolt,-rainMm,humidityPct,windSpeed,-uvIndex,pressureQnh", d));
        assert(d.cardOrder[0] == 5 && d.cardOrder[1] == 3 && d.cardOn == (0x3f & ~(1 << 3) & ~(1 << 4)));
        dashCardsText(d, t);
        assert(!strcmp(t, "batteryVolt,-rainMm,humidityPct,windSpeed,-uvIndex,pressureQnh"));
        DashCfg keep = d;
        for (const char* bad : { "", "humidityPct", "humidityPct,humidityPct,windSpeed,rainMm,uvIndex,batteryVolt", "x,pressureQnh,windSpeed,rainMm,uvIndex,batteryVolt",
                                 "humidityPct,pressureQnh,windSpeed,rainMm,uvIndex,batteryVolt,temp", "humidityPct,pressureQnh,windSpeed,rainMm,uvIndex,", "--humidityPct,pressureQnh,windSpeed,rainMm,uvIndex,batteryVolt" })
            assert(!dashCardsParse(bad, d) && !memcmp(d.cardOrder, keep.cardOrder, DASH_CARDS) && d.cardOn == keep.cardOn);
        assert(!dashCardsParse(nullptr, d));
        // stored form: the cards survive, a version-1 blob (no cards) gives the defaults, a broken order is refused
        static uint8_t blob[DASH_BLOB_MAX];
        d.n = 0;
        const size_t n = dashPack(d, blob, sizeof blob);
        DashCfg u;
        assert(dashUnpack(u, blob, n) && !memcmp(u.cardOrder, d.cardOrder, DASH_CARDS) && u.cardOn == d.cardOn);
        uint8_t v1[2] = { 1, 0 };
        u.cardOn = 0;
        assert(dashUnpack(u, v1, 2) && u.cardOn == 0x3f && u.cardOrder[0] == 0 && u.cardOrder[5] == 5);
        blob[n - 7] = blob[n - 6];   // two cards the same
        assert(!dashUnpack(u, blob, n));
        assert(dashPack(d, blob, 2 + DASH_CARDS) == 0);
    }

    // ---- prune / rename ----
    {
        DashCfg d;
        mdDashboard(d, h, lsTestTable());
        const int before = d.n;
        HistCfg thin = h;
        int at = hcFind(thin, "station.dew");
        for (int k = at; k + 1 < thin.n; k++) thin.v[k] = thin.v[k + 1];
        thin.n--;
        assert(dashPrune(d, thin) == 1 && d.n == before && d.ch[0].n == 1);   // the temperature chart keeps its first curve
        at = hcFind(thin, "station.hum");
        for (int k = at; k + 1 < thin.n; k++) thin.v[k] = thin.v[k + 1];
        thin.n--;
        assert(dashPrune(d, thin) == 2 && d.n == before - 1);                 // the humidity chart goes: its curve and the chart
        const char* ds = lsTestTable().s[btFind(lsTestTable(), btIndexOfProbe(0))].internalId;
        char from[HIST_REF_LEN], to[HIST_REF_LEN];
        snprintf(from, sizeof from, "@%s.temp", ds);
        snprintf(to, sizeof to, "@%s.t", ds);
        assert(dashRename(d, ds, "temp", "t") == 1 && dashRename(d, ds, "temp", "t") == 0);
        bool found = false;
        for (int k = 0; k < d.n; k++) for (int j = 0; j < d.ch[k].n; j++) found |= !strcmp(d.ch[k].c[j].ref, to);
        assert(found);
    }

    // ---- a posted chart list with a curve of a value unticked in the same save (Values form): prune, then the check holds ----
    {
        DashCfg d;
        mdDashboard(d, h, lsTestTable());
        HistCfg thin = h;
        int at = hcFind(thin, "station.dew");
        for (int k = at; k + 1 < thin.n; k++) thin.v[k] = thin.v[k + 1];
        thin.n--;
        DashIssue is;
        assert(!dashCheck(d, thin, is));                 // as posted: refused (not recorded)
        assert(dashPrune(d, thin) == 1 && dashCheck(d, thin, is));   // what applyDashForm does now
    }

    // ---- the preset is today's chart list ----
    {
        DashCfg d;
        mdDashboard(d, h, lsTestTable());
        static const char* const TITLES[] = { "@temperature", "@humidity", "@pressureQnh", "@windChart", "@rainRate", "@rainAmount", "@battery", "@uvVoltage", "@uvIndex", "@lightChart", "@ds18b20Chart" };
        assert(d.n == 11);
        for (int k = 0; k < 11; k++) assert(!strcmp(d.ch[k].title, TITLES[k]) && !d.ch[k].group[0]);
        assert(d.ch[0].n == 2 && !strcmp(d.ch[0].c[0].ref, "station.temp") && !strcmp(d.ch[0].c[1].ref, "station.dew") && d.ch[0].c[0].r == 0xe2);
        assert(d.ch[9].n == 1 && !strcmp(d.ch[9].c[0].ref, "station.lux"));
        assert(d.ch[3].n == 2 && !strcmp(d.ch[3].c[1].ref, "station.gust") && d.ch[5].n == 1 && !strcmp(d.ch[5].c[0].ref, "station.rain") && d.ch[10].n == 3);
        DashIssue is;
        assert(dashCheck(d, h, is));
        // without the battery, the UV input and the probes: those charts are not part of it
        HistCfg bare;
        mdHistory(bare, 0, lsTestTable());
        mdDashboard(d, bare, lsTestTable());
        assert(d.n == 8 && dashCheck(d, bare, is));   // incl. the light chart
        for (int k = 0; k < d.n; k++) assert(strcmp(d.ch[k].title, "@battery") && strcmp(d.ch[k].title, "@ds18b20Chart"));
        // every curve of the preset is a value the default history records
        mdDashboard(d, h, lsTestTable());
        for (int k = 0; k < d.n; k++) for (int j = 0; j < d.ch[k].n; j++) assert(hcFind(h, d.ch[k].c[j].ref) >= 0);
        // axes of the preset: every chart at most two units
        for (int k = 0; k < d.n; k++) { uint8_t ax[DASH_CURVES_MAX]; assert(dashAxes(d.ch[k], ax) <= 2); }
    }
    printf("dashcfg ok\n");
    return 0;
}
