#pragma once
// The dashboard as an output (docs/design/inputs-values-outputs.md, step 4f): a list of charts, each a title and up to six
// curves of recorded values (hist_cfg.h) with a colour. Everything else about a chart follows from the values: the axes (the
// curves' units in curve order: the first unit left, a second unit right, a third is refused), bars and the range total
// (aggregation sum), the min / max band (the value's band flag), the comparison overlay (first curve), an axis from zero
// (quantity zeroBase, or a sum). Pure code, host-tested (test/firmware_dashcfg.cpp).
#include <stddef.h>
#include <stdint.h>
#include "hist_cfg.h"

constexpr int DASH_CHARTS_MAX = 24;
constexpr int DASH_CURVES_MAX = 6;
constexpr int DASH_TITLE_LEN = 32;   // incl. terminator; a title starting with '@' is an i18n key of the dashboard page; empty = the automatic title
constexpr int DASH_GROUP_LEN = 24;

struct DashCurve {
    char    ref[HIST_REF_LEN] = "";
    uint8_t r = 0x80, g = 0x80, b = 0x80;
};
struct DashChart {
    char      title[DASH_TITLE_LEN] = "";
    char      group[DASH_GROUP_LEN] = "";   // optional heading, shown when it changes between neighbours
    DashCurve c[DASH_CURVES_MAX];
    uint8_t   n = 0;                        // curves
};
// The cards beside the temperature hero card (hero: first and always there): which ones, in which order. A card without a value
// is hidden by the page as before.
constexpr int DASH_CARDS = 6;
extern const char* const DASH_CARD_KEYS[DASH_CARDS];   // the page's card keys, in the default order: humidityPct pressureQnh windSpeed rainMm uvIndex batteryVolt
struct DashCfg {
    DashChart ch[DASH_CHARTS_MAX];
    int       n = 0;                        // charts, packed at the front
    uint8_t   cardOrder[DASH_CARDS] = { 0, 1, 2, 3, 4, 5 };   // a permutation of the indices into DASH_CARD_KEYS
    uint8_t   cardOn = 0x3f;                // bit per DASH_CARD_KEYS index
};
// The cards as text: the keys in order, an off card with a leading '-' ("humidityPct,-pressureQnh,..."); form field dhcards and the
// settings backup. Parse needs every card exactly once (false = d untouched).
void dashCardsText(const DashCfg& d, char out[DASH_CARDS * 16 + 8]);
bool dashCardsParse(const char* text, DashCfg& d);

// "#rrggbb" <-> rgb
void   dashColorText(const DashCurve& c, char out[8]);
bool   dashColorParse(const char* text, DashCurve& c);   // false = not #rrggbb

enum DashErr : uint8_t { DE_OK = 0, DE_COUNT, DE_NO_CURVE, DE_REF, DE_NOT_RECORDED, DE_UNITS };
struct DashIssue { DashErr err = DE_OK; int chart = -1; int curve = -1; char why[96] = ""; };

// The unit of a recorded value's curve (quantity unit; "" for a plain number): identical strings share an axis.
const char* dashUnit(const HcInfo& i);
// The axes of a chart: axis[k] = 0 (left) / 1 (right) for curve k; returns the number of units (1..), -1 = a curve cannot be
// resolved. More than two units returns 3 (refused by dashCheck).
int  dashAxes(const DashChart& c, uint8_t axis[DASH_CURVES_MAX], HcResolveFn fn = hcResolve);

// A whole candidate list against the recorded values: at most 24 charts with at least one curve (the title may be empty), every curve a
// recorded value, at most two units per chart.
bool dashCheck(const DashCfg& d, const HistCfg& h, DashIssue& issue, HcResolveFn fn = hcResolve);

// A sensor's values were removed / renamed: curves of recorded values that are gone are dropped, charts without a curve too.
int  dashPrune(DashCfg& d, const HistCfg& h);
int  dashRename(DashCfg& d, const char* iid, const char* from, const char* to);

// Stored form (NVS blob "dash"): [version][n] + per chart titleLen title groupLen group nCurves + per curve refLen ref r g b;
// version 2 ends with the cards: DASH_CARDS order bytes and the on mask. Version 1 (no cards) is still read.
constexpr uint8_t DASH_BLOB_VERSION = 2;
constexpr size_t  DASH_BLOB_MAX = 2 + DASH_CARDS + 1 + DASH_CHARTS_MAX * (1 + DASH_TITLE_LEN + 1 + DASH_GROUP_LEN + 1 + DASH_CURVES_MAX * (1 + HIST_REF_LEN + 3));
size_t dashPack(const DashCfg& d, uint8_t* out, size_t len);
bool   dashUnpack(DashCfg& d, const uint8_t* in, size_t len);   // false = not this layout (d then empty)

// Today's dashboard (H16): charts whose values are recorded in h (curves of unrecorded values are left out, a chart without a
// curve too). Titles are the page's own i18n keys ("@temperature"). Replaces d.
void mdDashboard(DashCfg& d, const HistCfg& h, const LogicalSensorTable& t);
