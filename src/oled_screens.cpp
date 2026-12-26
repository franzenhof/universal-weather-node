#include "oled_screens.h"
#include "globals.h"
#include "sources.h"
#include "station_table.h"
#include "sensors.h"
#include "units.h"
#include "derived_now.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "value_read.h"
#include "lsensors.h"
#include "i18n.h"
#include "alarms.h"
#include "api_info.h"
#include "wifi_mqtt.h"
#include "oled_custom.h"
#include "ph_live.h"
#include "time_sync.h"
#include "wifi_ap.h"
#include "qr_code.h"
#include <OLEDDisplay.h>
#include <OLEDDisplayFonts.h>
#include <WiFi.h>
#include <math.h>
#include <memory>
#include <new>
#include <stdio.h>
#include <string.h>

namespace {
uint8_t lang() { const int l = uiLangToLang(gCfg.uiLang); return l >= 0 ? (uint8_t)l : (uint8_t)LANG_EN; }
const char* tx(TextId id) { return TL(lang(), id); }

// title line, big value (24 px), one or two small lines below
void layout(OLEDDisplay& d, const char* title, const char* big, const char* line1, const char* line2 = nullptr)
{
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    d.setFont(ArialMT_Plain_10);
    d.drawString(0, 0, title);
    d.drawHorizontalLine(0, 12, 128);
    d.setFont(ArialMT_Plain_24);
    d.drawString(0, 13, big);
    d.setFont(ArialMT_Plain_10);
    if (line1) d.drawString(0, line2 ? 40 : 46, line1);
    if (line2) d.drawString(0, OLED_ROW[5], line2);
}

const char* compass(int deg)
{
    static char pt[4];
    const char* list = tx(T_c_compass);   // 16 points, comma-separated
    int idx = ((deg % 360) * 16 + 180) / 360 % 16;
    for (int i = 0; i < idx && list; i++) { list = strchr(list, ','); if (list) list++; }
    if (!list) return "";
    size_t n = 0;
    while (list[n] && list[n] != ',' && n < sizeof(pt) - 1) { pt[n] = list[n]; n++; }
    pt[n] = '\0';
    return pt;
}

const char* trendWord(const char* en)
{
    static const struct { const char* en; TextId t; } m[] = {
        { "storm warning", T_oled_wt_storm }, { "worsening", T_oled_wt_worse }, { "improving", T_oled_wt_better },
        { "settled", T_oled_wt_settled }, { "unsettled", T_oled_wt_unsettled }, { "no change", T_oled_wt_same } };
    for (const auto& e : m) if (en && !strcmp(en, e.en)) return tx(e.t);
    return "";
}
// ---- custom screens ----------------------------------------------------
// Placeholders as for the uploads (ph_live.h), but in the device's units
// unless a placeholder names one, plus a few display-only names. A value
// that is not there (or a misspelt name) shows as "--".
struct DispCtx {
    PhLive live;
    char   clock[8] = "", date[12] = "", dateFull[12] = "", ip[16] = "";
};

bool dispLookup(const char* n, PhValue& o, void* ctx)
{
    DispCtx& c = *(DispCtx*)ctx;
    auto txt = [&](const char* s) { o.kind = PK_TEXT; o.text = s && *s ? s : "--"; return true; };
    if (!strcmp(n, "clock"))   return txt(c.clock);
    if (!strcmp(n, "date"))      return txt(c.date);
    if (!strcmp(n, "date_full")) return txt(c.dateFull);
    if (!strcmp(n, "ip"))      return txt(c.ip);
    if (!strcmp(n, "u_temp"))  { static char u[4]; snprintf(u, sizeof(u), "\xC2\xB0%s", temperatureUnitLabel(gCfg)); return txt(u); }
    if (!strcmp(n, "u_wind"))  return txt(windSpeedUnitLabel(gCfg));
    if (!strcmp(n, "u_rain"))  return txt(rainUnitLabel(gCfg));
    if (!strcmp(n, "u_rate"))  return txt(rainRateUnitLabel(gCfg));
    if (!strcmp(n, "u_press")) return txt(pressureUnitLabel(gCfg));
    if (!phLiveLookup(n, o, &c.live)) return txt(nullptr);
    o.defUnit = unitToken(unitDefault(o.kind, gCfg));   // the device's units (units.h)
    return true;
}

// ~300 bytes on the heap (off the web task's stack), filled for now; nullptr if no memory
DispCtx* newDispCtx()
{
    DispCtx* ctx = new (std::nothrow) DispCtx();
    if (!ctx) return nullptr;
    phLiveInit(ctx->live, nullptr, /*liveScalars=*/true);   // the display shows the newest value per packet
    struct tm lt;
    if (localTimeNow(lt)) {
        strftime(ctx->clock, sizeof(ctx->clock), "%H:%M", &lt);
        strftime(ctx->date, sizeof(ctx->date), gCfg.unitSystem == 1 ? "%m/%d" : "%d.%m.", &lt);
        strftime(ctx->dateFull, sizeof(ctx->dateFull), gCfg.unitSystem == 1 ? "%m/%d/%Y" : "%d.%m.%Y", &lt);
    }
    if (gCfg.wifiEn && wifiIsConnected()) strlcpy(ctx->ip, WiFi.localIP().toString().c_str(), sizeof(ctx->ip));
    else if (apIsActive()) strlcpy(ctx->ip, AP_IP_TEXT, sizeof(ctx->ip));
    return ctx;
}

void drawCustom(OLEDDisplay& d, const OledCustom& c)
{
    DispCtx* ctx = newDispCtx();
    if (!ctx) return;
    char title[64], l[OLED_CUSTOM_LINES][64];
    phRender(c.title, title, sizeof(title), PE_NONE, dispLookup, ctx);
    for (int i = 0; i < OLED_CUSTOM_LINES; i++) phRender(c.line[i], l[i], sizeof(l[i]), PE_NONE, dispLookup, ctx);
    delete ctx;
    if (c.layout == OCL_BIG) {
        layout(d, title, l[0], l[1][0] ? l[1] : nullptr, l[2][0] ? l[2] : nullptr);
        return;
    }
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    d.setFont(ArialMT_Plain_10);
    int row = 0;
    if (title[0]) { d.drawString(0, OLED_ROW[0], title); d.drawHorizontalLine(0, 11, 128); row = 1; }
    for (int i = 0; i < OLED_CUSTOM_LINES && row < 6; i++, row++) d.drawString(0, OLED_ROW[row], l[i]);
}

// Off-screen canvas for the preview: the display library's drawing, no I2C.
// The driver's UTF-8 decoder (DefaultFontTableLookup) keeps the previous byte in a
// static shared by every OLEDDisplay. The preview canvas draws on the web task while
// the loop task draws the real display, so it gets its own copy of that state.
char previewFontLookup(const uint8_t ch)
{
    static uint8_t last = 0;   // web task only (the previews)
    if (ch < 128) { last = 0; return (char)ch; }
    const uint8_t prev = last;
    last = ch;
    if (prev == 0xC2) return (char)ch;
    if (prev == 0xC3) return (char)(ch | 0xC0);
    if (prev == 0x82 && ch == 0xAC) return (char)0x80;   // the euro sign
    return 0;
}

class OledCanvas : public OLEDDisplay {
public:
    OledCanvas() { setGeometry(GEOMETRY_128_64); setFontTableLookupFunction(previewFontLookup); }
    void display() override {}
    const uint8_t* pixels() const { return buffer; }
protected:
    int  getBufferOffset() override { return 0; }
    bool connect() override { return true; }
};

} // namespace

const char* const OLED_PH_NAMES[] = { "clock", "date", "date_full", "ip", "u_temp", "u_wind", "u_rain", "u_rate", "u_press" };
const int OLED_PH_NAME_COUNT = sizeof(OLED_PH_NAMES) / sizeof(OLED_PH_NAMES[0]);

void oledPlaceholderValues(const char* const* names, int n,
                           void (*cb)(int i, const char* text, uint8_t kind, void* arg), void* arg)
{
    DispCtx* ctx = newDispCtx();
    if (!ctx) return;
    for (int i = 0; i < n; i++) {
        PhValue v;
        if (!dispLookup(names[i], v, ctx)) continue;
        if (v.kind == PK_TEXT && v.text && !strcmp(v.text, "--")) continue;   // not available now
        char t[48];
        phFormat(v, nullptr, t, sizeof(t));
        cb(i, t, v.kind, arg);
    }
    delete ctx;
}

static_assert(OS_CUSTOM1 + OLED_CUSTOM_COUNT == OS_QR, "one OledScreen per custom screen");
static_assert(OS_QR == 8, "config.h: the dispScreens default sets bit 8 (QR screen)");

bool oledPreviewCustom(const OledCustom& c, uint8_t out[1024])
{
    OledCanvas cv;
    // init(), not allocateBuffer() alone: only init() sets the library's
    // BufferOffset - without it the buffers land at a random offset and
    // the heap is corrupted (seen as a crash loop on the first previews)
    if (!cv.init()) return false;
    cv.clear();
    drawCustom(cv, c);
    memcpy(out, cv.pixels(), 1024);
    return true;   // the canvas frees its buffers
}

uint8_t oledNextScreen(uint8_t cur, uint16_t mask)
{
    mask &= (1 << OS_COUNT) - 1;
    if (!mask) return OS_CLASSIC;
    for (uint8_t k = 1; k <= OS_COUNT; k++) {
        const uint8_t s = (uint8_t)((cur + k) % OS_COUNT);
        if (mask & (1 << s)) return s;
    }
    return OS_CLASSIC;
}

uint16_t oledScreenMask()
{
    uint16_t m = (uint16_t)gCfg.dispScreens;
    if (!apIsActive()) m &= (uint16_t)~(1u << OS_QR);
    return m;
}

// After the wizard's network step joined a Wi-Fi: a QR code of the node's new address (the dashboard there goes on with
// the wizard), and the address as text - the same address works typed in or found in the router.
void oledDrawWizardLink(OLEDDisplay& d)
{
    const String ip = WiFi.localIP().toString();
    char url[48];
    snprintf(url, sizeof(url), "http://%s/", ip.c_str());
    QrCode q;
    const size_t len = strlen(url);
    bool ok = qrEncode((const uint8_t*)url, len, QR_ECC_L, q);
    if (ok) { const int v = q.version; if (!qrEncode((const uint8_t*)url, len, QR_ECC_M, q, v)) ok = qrEncode((const uint8_t*)url, len, QR_ECC_L, q); }
    if (ok) qrOledRender(q, d.buffer);
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    d.drawString(66, OLED_ROW[0], "Setup:");
    d.drawString(66, OLED_ROW[1], "in your Wi-Fi");
    int cutAt = -1;
    if (d.getStringWidth(ip.c_str()) > 62) { cutAt = ip.indexOf('.'); cutAt = ip.indexOf('.', cutAt + 1); }
    if (cutAt > 0) {
        d.drawString(66, OLED_ROW[3], ip.substring(0, cutAt + 1).c_str());
        d.drawString(66, OLED_ROW[4], ip.substring(cutAt + 1).c_str());
    } else d.drawString(66, OLED_ROW[3], ip.c_str());
}

// Wi-Fi QR code of the own access point: the code on the left (lit box,
// qrOledRender), network name, password and address on the right.
static void drawQr(OLEDDisplay& d)
{
    char text[WIFI_QR_TEXT_MAX];
    QrCode q;   // ~420 bytes on the loop task's stack
    // error correction M when it fits in the same size as L (the size decides the module pixels on 64 x 64), else L
    const size_t len = apIsActive() && apQrText(text, sizeof(text)) ? strlen(text) : 0;
    bool ok = len && qrEncode((const uint8_t*)text, len, QR_ECC_L, q);
    if (ok) { const int v = q.version; if (!qrEncode((const uint8_t*)text, len, QR_ECC_M, q, v)) ok = qrEncode((const uint8_t*)text, len, QR_ECC_L, q); }
    if (!ok) {
        d.setFont(ArialMT_Plain_10);
        d.drawString(0, 0, "Wi-Fi AP off");
        return;
    }
    qrOledRender(q, d.buffer);
    ApStatus st;
    apStatus(st);
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    // three lines each for the name and the password would not fit: one each, cut to the 62 px
    // (measured as drawn: UTF-8, cut at a character boundary)
    auto cut = [&d](const char* s, char* out, size_t cap) {
        strlcpy(out, s, cap);
        size_t n = strlen(out);
        while (n > 0 && d.getStringWidth(out, (uint16_t)n, true) > 62) {
            do n--; while (n > 0 && ((uint8_t)out[n] & 0xC0) == 0x80);
            out[n] = '\0';
        }
    };
    char l[64];
    char pw[AP_PASS_MAX + 1] = "";
    apRunPass(pw, sizeof(pw));
    if (!pw[0]) {
        // the setup access point (open): the name in two lines (WeatherNode / -0A18) instead of cut, no password
        const char* dash = strrchr(st.ssid, '-');
        if (dash && d.getStringWidth(st.ssid) > 62) {
            char head[33];
            strlcpy(head, st.ssid, (size_t)(dash - st.ssid) + 1 < sizeof(head) ? (size_t)(dash - st.ssid) + 1 : sizeof(head));
            cut(head, l, sizeof(l));
            d.drawString(66, OLED_ROW[0], l);
            cut(dash, l, sizeof(l));
            d.drawString(66, OLED_ROW[1], l);
        } else {
            cut(st.ssid, l, sizeof(l));
            d.drawString(66, OLED_ROW[0], l);
        }
        d.drawString(66, OLED_ROW[2], "no password");
        d.drawString(66, OLED_ROW[3], AP_IP_TEXT);
        snprintf(l, sizeof(l), "%u / %d", (unsigned)st.clients, AP_MAX_CLIENTS);
        d.drawString(66, OLED_ROW[4], l);
        return;
    }
    // the own access point: one line each, cut to the 62 px
    cut(st.ssid, l, sizeof(l));
    d.drawString(66, OLED_ROW[0], l);
    cut(pw, l, sizeof(l));
    d.drawString(66, OLED_ROW[1], l);
    d.drawString(66, OLED_ROW[3], AP_IP_TEXT);
    snprintf(l, sizeof(l), "%u / %d", (unsigned)st.clients, AP_MAX_CLIENTS);
    d.drawString(66, OLED_ROW[4], l);
}

bool oledNightNow(int from, int to, int h)
{
    if (from == to) return false;
    return from < to ? (h >= from && h < to) : (h >= from || h < to);
}

void oledDrawScreen(OLEDDisplay& d, uint8_t s)
{
    const StationSnap stn = stSnap();
    char big[24], l1[48], l2[48] = "";
    static DerivedNow dn;   // ~150 bytes, not on the loop task's stack
    derivedNow(dn, stn.base.windSpeedMs, stn.base.windDirDeg);
    const SrcValues live = srcLive();   // instantaneous scalars (per packet); derived (dn) stays on the cycle
    const char* none = tx(T_oled_nodata);
    if (s == OS_QR) { drawQr(d); return; }
    if (s >= OS_CUSTOM1 && s < OS_QR) { drawCustom(d, gCfg.dispCustom[s - OS_CUSTOM1]); return; }
    switch (s) {
        case OS_TEMP:
            if (live.tempValid) snprintf(big, sizeof(big), "%.1f\xC2\xB0%s", temperatureForOutput(live.tempC, gCfg), temperatureUnitLabel(gCfg));
            else strlcpy(big, none, sizeof(big));
            l1[0] = '\0';
            if (live.humValid) {
                int n = snprintf(l1, sizeof(l1), "%.0f %%", live.humidity);
                if (dn.dewValid) snprintf(l1 + n, sizeof(l1) - n, "  %s %.1f\xC2\xB0", tx(T_oled_dew), temperatureForOutput(dn.dewPointC, gCfg));
            }
            if (dn.feelsValid) snprintf(l2, sizeof(l2), "%s %.1f\xC2\xB0", tx(T_oled_feels), temperatureForOutput(dn.feelsLikeC, gCfg));
            layout(d, tx(T_oled_temp), big, l1, l2[0] ? l2 : nullptr);
            break;
        case OS_WIND:
            if (stn.windOk()) {
                snprintf(big, sizeof(big), "%.1f %s", windSpeedForOutput(stn.base.windSpeedMs, gCfg), windSpeedUnitLabel(gCfg));
                snprintf(l1, sizeof(l1), "%s %.1f   %s %d\xC2\xB0", tx(T_oled_gust), windSpeedForOutput(stn.base.windGustMs, gCfg),
                         compass(stn.base.windDirDeg), stn.base.windDirDeg);
            } else { strlcpy(big, none, sizeof(big)); l1[0] = '\0'; }
            layout(d, tx(T_oled_wind), big, l1);
            break;
        case OS_RAIN: {
            const bool rain = srcActive(SV_RAIN);
            const int dec = gCfg.unitSystem == 1 ? 2 : 1;
            if (rain && dn.daily.valid) snprintf(big, sizeof(big), "%.*f %s", dec, rainForOutput(dn.daily.rainTodayMm, gCfg), rainUnitLabel(gCfg));
            else strlcpy(big, rain ? "--" : none, sizeof(big));
            l1[0] = '\0';
            if (rain) snprintf(l1, sizeof(l1), "%s %.*f  %.*f %s", tx(T_oled_1h), dec, rainForOutput(dn.rain1hMm, gCfg),
                               dec, rainRateForOutput(stn.base.rainRateMmH, gCfg), rainRateUnitLabel(gCfg));
            char title[32];
            snprintf(title, sizeof(title), "%s %s", tx(T_oled_rain), tx(T_oled_today));
            layout(d, title, big, l1);
            break;
        }
        case OS_PRESS:
            if (live.qnhValid) snprintf(big, sizeof(big), "%.*f %s", gCfg.unitSystem == 1 ? 2 : 1,
                                          pressureForOutput(live.pressSeaHpa, gCfg), pressureUnitLabel(gCfg));
            else strlcpy(big, none, sizeof(big));
            l1[0] = '\0';
            if (dn.pressTrendValid) {
                const float dp = dn.pressDelta3hHpa;
                const char* arrow = dp >= 0.1f ? "/" : dp <= -0.1f ? "\\" : "-";
                snprintf(l1, sizeof(l1), "%s %+.*f / 3 h  %s", arrow, gCfg.unitSystem == 1 ? 2 : 1, pressureForOutput(dp, gCfg),
                         trendWord(dn.weatherTrend));
            }
            {
                char title[40];
                snprintf(title, sizeof(title), "%s (%s)", tx(T_oled_press), srcPressSeaName());
                layout(d, title, big, l1);
            }
            break;
        default: {   // status
            d.setFont(ArialMT_Plain_10);
            d.setTextAlignment(TEXT_ALIGN_LEFT);
            d.drawString(0, 0, tx(T_oled_status));
            d.drawHorizontalLine(0, 12, 128);
            if (!gCfg.wifiEn) snprintf(l1, sizeof(l1), "WiFi off: hold PRG 3s");   // the way back: the setup access point (wifi_ap.h)
            else if (wifiIsConnected()) snprintf(l1, sizeof(l1), "%s  %d dBm", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
            else if (apIsActive()) snprintf(l1, sizeof(l1), "AP %s", AP_IP_TEXT);
            else snprintf(l1, sizeof(l1), "WiFi ...");
            d.drawString(0, 14, l1);
            char host[40];
            deviceHostname(host, sizeof(host));
            snprintf(l1, sizeof(l1), "%s.local", host);
            d.drawString(0, 26, l1);
            int n = 0;
            n = rfUsedCount();
            snprintf(l1, sizeof(l1), "%d %s   %d %s", rfTableOn() ? n : 0, tx(T_oled_sensors), alarmsActiveCount(), tx(T_oled_alarms));
            d.drawString(0, 38, l1);
            break;
        }
    }
}

// ---- screensaver input -------------------------------------------------------
static bool          frostSeen = false;
static unsigned long frostMs   = 0;

constexpr unsigned long THAW_MS = 12UL * 3600UL * 1000UL;

void oledSaverNoteCycle()
{
    const StationSnap stn = stSnap();
    if (stn.tempValid && stn.tempC < 0) { frostSeen = true; frostMs = millis(); }
    else if (frostSeen && millis() - frostMs >= THAW_MS) frostSeen = false;   // over: the millis() wrap never brings it back
}

void oledSaverInput(SaverInput& in)
{
    const StationSnap stn = stSnap();
    const SrcValues live = srcLive();
    std::unique_ptr<DerivedNow> dn(new (std::nothrow) DerivedNow());   // its own: also called from the web task (preview)
    if (dn) derivedNow(*dn, stn.base.windSpeedMs, stn.base.windDirDeg);
    if (live.tempValid) in.tempC = live.tempC;
    if (live.humValid) in.humidity = live.humidity;
    if (live.uvFromRadio()) in.uvIndex = live.uvIndex;
    if (srcActive(SV_RAIN)) { in.rainRateMmH = stn.base.rainRateMmH; if (dn && dn->rainValid) in.rain1hMm = dn->rain1hMm; }
    if (stn.windOk()) { in.windMs = stn.base.windSpeedMs; in.gustMs = stn.base.windGustMs; }
    // the ★ sensors' values through the one reader (value_read.h): a sensor that is only received (○) never drives the saver
    lsForEach(LSK_RADIO | LSK_NETWORK, [&](int, const LogicalSensor& e) {
        if (!e.sourceId) return;
        float v;
        uint32_t age;
        if (vrdRead(e.sourceId, "lightning_km", v, age) && v > 0) in.lightning = true;
        if (vrdRead(e.sourceId, "pm25", v, age) && (isnan(in.pm25) || v > in.pm25)) in.pm25 = v;
        if (vrdRead(e.sourceId, "co2", v, age) && (isnan(in.co2Ppm) || v > in.co2Ppm)) in.co2Ppm = v;
        if (vrdRead(e.sourceId, "moist", v, age) && (in.soilPct < 0 || v < in.soilPct)) in.soilPct = v;
    });
    in.thawed = frostSeen && millis() - frostMs < THAW_MS;
    struct tm lt;
    in.night = localTimeNow(lt) && (lt.tm_hour >= 21 || lt.tm_hour < 6);
}
