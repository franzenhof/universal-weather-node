#include "dash_cfg.h"
#include "board_table.h"
#include "reset_in_place.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char* const DASH_CARD_KEYS[DASH_CARDS] = { "humidityPct", "pressureQnh", "windSpeed", "rainMm", "uvIndex", "batteryVolt" };

void dashCardsText(const DashCfg& d, char out[DASH_CARDS * 16 + 8])
{
    out[0] = '\0';
    for (int i = 0; i < DASH_CARDS; i++) {
        const int k = d.cardOrder[i];
        strlcat(out, i ? "," : "", DASH_CARDS * 16 + 8);
        if (!(d.cardOn >> k & 1)) strlcat(out, "-", DASH_CARDS * 16 + 8);
        strlcat(out, DASH_CARD_KEYS[k], DASH_CARDS * 16 + 8);
    }
}

bool dashCardsParse(const char* text, DashCfg& d)
{
    if (!text) return false;
    uint8_t order[DASH_CARDS], on = 0;
    int n = 0;
    unsigned seen = 0;
    const char* p = text;
    while (*p) {
        const char* e = strchr(p, ',');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        const bool off = len && *p == '-';
        const char* k = p + off;
        len -= off;
        int idx = -1;
        for (int i = 0; i < DASH_CARDS; i++) if (strlen(DASH_CARD_KEYS[i]) == len && !strncmp(k, DASH_CARD_KEYS[i], len)) idx = i;
        if (idx < 0 || (seen >> idx & 1) || n >= DASH_CARDS) return false;
        seen |= 1u << idx;
        order[n++] = (uint8_t)idx;
        if (!off) on |= (uint8_t)(1u << idx);
        if (!e) break;
        p = e + 1;
    }
    if (n != DASH_CARDS) return false;
    memcpy(d.cardOrder, order, sizeof order);
    d.cardOn = on;
    return true;
}

void dashColorText(const DashCurve& c, char out[8]) { snprintf(out, 8, "#%02x%02x%02x", c.r, c.g, c.b); }

bool dashColorParse(const char* t, DashCurve& c)
{
    if (!t || t[0] != '#' || strlen(t) != 7) return false;
    for (int i = 1; i < 7; i++) if (!((t[i] >= '0' && t[i] <= '9') || (t[i] >= 'a' && t[i] <= 'f') || (t[i] >= 'A' && t[i] <= 'F'))) return false;
    const unsigned long v = strtoul(t + 1, nullptr, 16);
    c.r = (uint8_t)(v >> 16); c.g = (uint8_t)(v >> 8); c.b = (uint8_t)v;
    return true;
}

const char* dashUnit(const HcInfo& i) { return VP_QUANTITIES[i.quantity < VQ_COUNT ? (int)i.quantity : (int)VQ_NUMBER].unit; }

int dashAxes(const DashChart& c, uint8_t axis[DASH_CURVES_MAX], HcResolveFn fn)
{
    const char* units[3] = { nullptr, nullptr, nullptr };
    int nu = 0;
    for (int k = 0; k < c.n; k++) {
        HcInfo i;
        if (!hcResolveText(c.c[k].ref, i, fn)) return -1;
        const char* u = dashUnit(i);
        int a = -1;
        for (int j = 0; j < nu; j++) if (!strcmp(units[j], u)) a = j;
        if (a < 0) { if (nu < 3) units[nu] = u; a = nu++; }
        axis[k] = (uint8_t)(a > 1 ? 2 : a);
    }
    return nu > 2 ? 3 : nu;
}

static bool issue(DashIssue& is, DashErr e, int chart, int curve, const char* why)
{
    is.err = e; is.chart = chart; is.curve = curve;
    strlcpy(is.why, why ? why : "", sizeof(is.why));
    return false;
}

bool dashCheck(const DashCfg& d, const HistCfg& h, DashIssue& is, HcResolveFn fn)
{
    is = DashIssue();
    if (d.n < 0 || d.n > DASH_CHARTS_MAX) return issue(is, DE_COUNT, -1, -1, "too many charts");
    for (int k = 0; k < d.n; k++) {
        const DashChart& c = d.ch[k];
        const char* nm = c.title[0] ? c.title : "-";   // an empty title is the automatic title (the dashboard builds it)
        if (c.n < 1 || c.n > DASH_CURVES_MAX) return issue(is, DE_NO_CURVE, k, -1, nm);
        for (int j = 0; j < c.n; j++) {
            HcInfo i;
            if (!hcResolveText(c.c[j].ref, i, fn)) return issue(is, DE_REF, k, j, c.c[j].ref);
            if (hcFind(h, c.c[j].ref) < 0) return issue(is, DE_NOT_RECORDED, k, j, c.c[j].ref);
        }
        uint8_t axis[DASH_CURVES_MAX];
        if (dashAxes(c, axis, fn) > 2) return issue(is, DE_UNITS, k, -1, nm);
    }
    return true;
}

int dashPrune(DashCfg& d, const HistCfg& h)
{
    int removed = 0, w = 0;
    for (int k = 0; k < d.n; k++) {
        DashChart& c = d.ch[k];
        int cw = 0;
        for (int j = 0; j < c.n; j++) {
            if (hcFind(h, c.c[j].ref) < 0) { removed++; continue; }
            if (cw != j) c.c[cw] = c.c[j];
            cw++;
        }
        for (int j = cw; j < c.n; j++) c.c[j] = DashCurve();
        c.n = (uint8_t)cw;
        if (!c.n) { removed++; continue; }   // a chart without a curve goes
        if (w != k) d.ch[w] = c;
        w++;
    }
    for (int k = w; k < d.n; k++) d.ch[k] = DashChart();
    d.n = w;
    return removed;
}

int dashRename(DashCfg& d, const char* iid, const char* from, const char* to)
{
    int changed = 0;
    char oldRef[HIST_REF_LEN], newRef[HIST_REF_LEN];
    if (!iid || !from || !to || snprintf(oldRef, sizeof oldRef, "@%s.%s", iid, from) >= (int)sizeof oldRef ||
        snprintf(newRef, sizeof newRef, "@%s.%s", iid, to) >= (int)sizeof newRef) return 0;
    for (int k = 0; k < d.n; k++)
        for (int j = 0; j < d.ch[k].n; j++)
            if (!strcmp(d.ch[k].c[j].ref, oldRef)) { strlcpy(d.ch[k].c[j].ref, newRef, sizeof(d.ch[k].c[j].ref)); changed++; }
    return changed;
}

size_t dashPack(const DashCfg& d, uint8_t* out, size_t len)
{
    size_t at = 0;
    if (len < 2) return 0;
    out[at++] = DASH_BLOB_VERSION;
    out[at++] = (uint8_t)d.n;
    for (int k = 0; k < d.n; k++) {
        const DashChart& c = d.ch[k];
        const size_t tl = strlen(c.title), gl = strlen(c.group);
        if (at + 1 + tl + 1 + gl + 1 > len) return 0;
        out[at++] = (uint8_t)tl; memcpy(out + at, c.title, tl); at += tl;
        out[at++] = (uint8_t)gl; memcpy(out + at, c.group, gl); at += gl;
        out[at++] = c.n;
        for (int j = 0; j < c.n; j++) {
            const size_t rl = strlen(c.c[j].ref);
            if (at + 1 + rl + 3 > len) return 0;
            out[at++] = (uint8_t)rl; memcpy(out + at, c.c[j].ref, rl); at += rl;
            out[at++] = c.c[j].r; out[at++] = c.c[j].g; out[at++] = c.c[j].b;
        }
    }
    if (at + DASH_CARDS + 1 > len) return 0;
    memcpy(out + at, d.cardOrder, DASH_CARDS); at += DASH_CARDS;
    out[at++] = d.cardOn;
    return at;
}

bool dashUnpack(DashCfg& d, const uint8_t* in, size_t len)
{
    resetInPlace(d);
    if (!in || len < 2 || (in[0] != DASH_BLOB_VERSION && in[0] != 1) || in[1] > DASH_CHARTS_MAX) return false;
    const int n = in[1];
    size_t at = 2;
    auto bad = [&]() { resetInPlace(d); return false; };
    for (int k = 0; k < n; k++) {
        DashChart c;
        if (at >= len) return bad();
        size_t tl = in[at++];
        if (tl >= (size_t)DASH_TITLE_LEN || at + tl + 1 > len) return bad();
        memcpy(c.title, in + at, tl); c.title[tl] = '\0'; at += tl;
        size_t gl = in[at++];
        if (gl >= (size_t)DASH_GROUP_LEN || at + gl + 1 > len) return bad();
        memcpy(c.group, in + at, gl); c.group[gl] = '\0'; at += gl;
        const int nc = in[at++];
        if (nc > DASH_CURVES_MAX) return bad();
        for (int j = 0; j < nc; j++) {
            if (at >= len) return bad();
            const size_t rl = in[at++];
            if (rl >= (size_t)HIST_REF_LEN || at + rl + 3 > len) return bad();
            DashCurve cv;
            memcpy(cv.ref, in + at, rl); cv.ref[rl] = '\0'; at += rl;
            cv.r = in[at++]; cv.g = in[at++]; cv.b = in[at++];
            HcRef r;
            if (hcRefParse(cv.ref, r)) c.c[c.n++] = cv;
        }
        if (c.n) d.ch[d.n++] = c;
    }
    if (in[0] == DASH_BLOB_VERSION) {
        if (at + DASH_CARDS + 1 != len) return bad();
        unsigned seen = 0;
        for (int i = 0; i < DASH_CARDS; i++) { if (in[at + i] >= DASH_CARDS || (seen >> in[at + i] & 1)) return bad(); seen |= 1u << in[at + i]; }
        memcpy(d.cardOrder, in + at, DASH_CARDS);
        d.cardOn = in[at + DASH_CARDS] & 0x3f;
        at += DASH_CARDS + 1;
    }
    if (at != len) return bad();
    return true;
}

namespace {
struct PresetCurve { const char* key; const char* color; };   // key: "station.x" or "board:<index>:<key>"
void addChart(DashCfg& d, const HistCfg& h, const LogicalSensorTable& t, const char* title, const char* const* refs, const char* const* colors, int n)
{
    if (d.n >= DASH_CHARTS_MAX) return;
    DashChart c;
    strlcpy(c.title, title, sizeof(c.title));
    for (int i = 0; i < n; i++) {
        char ref[HIST_REF_LEN];
        if (!strncmp(refs[i], "board:", 6)) {   // board:<index>:<key>
            const int idx = atoi(refs[i] + 6);
            const char* key = strchr(refs[i] + 6, ':') + 1;
            const int e = btFind(t, idx);
            if (e < 0) continue;
            snprintf(ref, sizeof ref, "@%s.%s", t[e].internalId, key);
        } else strlcpy(ref, refs[i], sizeof ref);
        if (hcFind(h, ref) < 0 || c.n >= DASH_CURVES_MAX) continue;
        DashCurve& cv = c.c[c.n++];
        strlcpy(cv.ref, ref, sizeof cv.ref);
        dashColorParse(colors[i], cv);
    }
    if (c.n) d.ch[d.n++] = c;
}
}

void mdDashboard(DashCfg& d, const HistCfg& h, const LogicalSensorTable& t)
{
    resetInPlace(d);
    char probe[3][24];
    for (int s = 0; s < 3; s++) snprintf(probe[s], sizeof probe[s], "board:%d:temp", btIndexOfProbe(s));
    char bat[24], uvv[24];
    snprintf(bat, sizeof bat, "board:%d:volt", btIndexOfPcb(BT_PCB_BATTERY));
    snprintf(uvv, sizeof uvv, "board:%d:volt", btIndexOfPcb(BT_PCB_UVINPUT));
    { const char* r[] = { "station.temp", "station.dew" }; const char* c[] = { "#e2694f", "#4f86c6" }; addChart(d, h, t, "@temperature", r, c, 2); }
    { const char* r[] = { "station.hum" };  const char* c[] = { "#4aa8e0" }; addChart(d, h, t, "@humidity", r, c, 1); }
    { const char* r[] = { "station.qnh" };  const char* c[] = { "#59b370" }; addChart(d, h, t, "@pressureQnh", r, c, 1); }
    { const char* r[] = { "station.wind", "station.gust" }; const char* c[] = { "#4a90d9", "#a468c9" }; addChart(d, h, t, "@windChart", r, c, 2); }
    { const char* r[] = { "station.rain.rate" }; const char* c[] = { "#3f7fc1" }; addChart(d, h, t, "@rainRate", r, c, 1); }
    { const char* r[] = { "station.rain" }; const char* c[] = { "#2f6690" }; addChart(d, h, t, "@rainAmount", r, c, 1); }
    { const char* r[] = { bat }; const char* c[] = { "#e0a63e" }; addChart(d, h, t, "@battery", r, c, 1); }
    { const char* r[] = { uvv }; const char* c[] = { "#7b61a8" }; addChart(d, h, t, "@uvVoltage", r, c, 1); }
    { const char* r[] = { "station.uv" }; const char* c[] = { "#d9822b" }; addChart(d, h, t, "@uvIndex", r, c, 1); }
    { const char* r[] = { "station.lux" }; const char* c[] = { "#e0b43e" }; addChart(d, h, t, "@lightChart", r, c, 1); }
    { const char* r[] = { probe[0], probe[1], probe[2] }; const char* c[] = { "#c96fa8", "#7a5fc4", "#3f9b8c" }; addChart(d, h, t, "@ds18b20Chart", r, c, 3); }
}
