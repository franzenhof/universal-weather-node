#include "dash_issue.h"
#include "i18n.h"
#include <string>
#include <string.h>

const DashPreset DASH_PRESETS[] = {
    { "temperature", T_set_dash_p_temperature }, { "humidity", T_set_dash_p_humidity }, { "pressureQnh", T_set_dash_p_pressure_qnh },
    { "windChart", T_set_dash_p_wind_chart }, { "rainRate", T_set_dash_p_rain_rate }, { "rainAmount", T_set_dash_p_rain_amount },
    { "battery", T_set_dash_p_battery }, { "uvVoltage", T_set_dash_p_uv_voltage }, { "uvIndex", T_set_dash_p_uv_index }, { "lightChart", T_set_dash_p_light },
    { "ds18b20Chart", T_set_dash_p_ds18b20_chart } };
const int DASH_PRESETS_N = (int)(sizeof(DASH_PRESETS) / sizeof(DASH_PRESETS[0]));

// What the editor shows for the chart: "Title" (a preset by its text), else its number (an automatic title has no name yet).
static std::string chartName(const DashChart& c, int k)
{
    if (c.title[0] == '@') {
        for (int i = 0; i < DASH_PRESETS_N; i++)
            if (!strcmp(c.title + 1, DASH_PRESETS[i].key)) return std::string("\"") + T(DASH_PRESETS[i].text) + "\"";
    } else if (c.title[0]) return std::string("\"") + c.title + "\"";
    return std::to_string(k + 1);
}

static std::string valueName(const char* ref, DashNameFn name)
{
    char buf[80] = "";
    if (name) name(ref, buf, sizeof buf);
    if (buf[0]) return buf;
    HcRef r;
    return hcRefParse(ref, r) ? r.key : ref;   // a value that is gone: its key ("press") is all that is left
}

void dashIssueText(const DashIssue& is, const DashCfg& d, DashNameFn name, char* out, size_t len, HcResolveFn fn)
{
    std::string s;
    const bool inChart = is.chart >= 0 && is.chart < d.n;
    const DashChart* c = inChart ? &d.ch[is.chart] : nullptr;
    const std::string cn = inChart ? chartName(*c, is.chart) : "";
    const std::string vn = (c && is.curve >= 0 && is.curve < c->n) ? valueName(c->c[is.curve].ref, name) : "";
    std::string units;   // the chart's different units, "hPa, °C, %"
    if (is.err == DE_UNITS && c)
        for (int j = 0; j < c->n; j++) {
            HcInfo i;
            if (!hcResolveText(c->c[j].ref, i, fn)) continue;
            const std::string u = dashUnit(i);
            if (u.empty() || (", " + units + ", ").find(", " + u + ", ") != std::string::npos) continue;
            units += (units.empty() ? "" : ", ") + u;
        }
    const std::string maxCharts = std::to_string(DASH_CHARTS_MAX), maxCurves = std::to_string(DASH_CURVES_MAX);
    switch (is.err) {
        case DE_COUNT:        { const char* a[] = { maxCharts.c_str() }; i18nFormatT(s, T(T_set_dash_err_count), a, 1); break; }
        case DE_NO_CURVE:     { const char* a[] = { cn.c_str(), maxCurves.c_str() }; i18nFormatT(s, T(T_set_dash_err_no_curve), a, 2); break; }
        case DE_REF:          { const char* a[] = { cn.c_str(), vn.c_str() }; i18nFormatT(s, T(T_set_dash_err_ref), a, 2); break; }
        case DE_NOT_RECORDED: { const char* a[] = { cn.c_str(), vn.c_str() }; i18nFormatT(s, T(T_set_dash_err_not_recorded), a, 2); break; }
        case DE_UNITS:        { const char* a[] = { cn.c_str(), units.c_str() }; i18nFormatT(s, T(T_set_dash_err_units), a, 2); break; }
        default:              s = T(T_set_dash_title); break;
    }
    strlcpy(out, s.c_str(), len);
}
