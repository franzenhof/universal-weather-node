#include "awekas.h"
#include "derived.h"
#include <ArduinoJson.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace {

struct Buf {
    Buf(char* o, size_t l) : out(o), len(l) {}
    char*  out;
    size_t len, n = 0;
    void add(const char* fmt, ...)
    {
        if (!len || n + 1 >= len) return;
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(out + n, len - n, fmt, ap);
        va_end(ap);
        if (k > 0) n += (size_t)k < len - n ? (size_t)k : len - n - 1;
    }
    void sep() { add(";"); }
};

} // namespace

size_t awekasVal(const AwekasData& d, char* out, size_t len)
{
    Buf b(out, len);
    if (len) out[0] = '\0';
    b.add("%s;%s;%s;%s;", d.user, d.md5Pass, d.date, d.time);        // 1-4
    // one field and its separator; an absent value stays empty
    auto num = [&b](bool present, const char* fmt, double v) {
        if (present) b.add(fmt, v);
        b.sep();
    };
    num(d.hasTemp,  "%.1f", d.tempC);                                 // 5
    num(d.hasHum,   "%.0f", d.humidity);                              // 6
    num(d.hasPress, "%.1f", d.pressureHpa);                           // 7
    num(d.hasRain,  "%.2f", d.dailyRainMm);                           // 8
    num(d.hasWind,  "%.1f", d.windKmh);                               // 9
    num(d.hasWind && d.hasDir, "%.0f", (double)d.dirDeg);             // 10
    b.add(";;");                                                      // 11 condition, 12 warning text
    num(d.hasSnow,  "%.1f", d.snowCm);                                // 13
    b.add("en;");                                                     // 14 language
    num(d.hasTendency, "%.0f", (double)d.tendency);                   // 15
    num(d.hasWind && d.hasGust, "%.1f", d.gustKmh);                               // 16
    num(d.hasSolar, "%.0f", d.solarWm2);                              // 17
    num(d.hasUv,    "%.1f", d.uvIndex);                               // 18
    num(d.hasLux,   "%.0f", (double)lroundf(d.lux));                  // 19 (integer lux)
    num(d.hasSunshine, "%.2f", d.sunshineHours);                      // 20
    num(d.hasSoil,  "%.1f", d.soilTempC);                             // 21
    num(d.hasRainRate, "%.1f", d.rainRateMmH);                           // 22
    b.add("%s;%s;%s", d.software, d.lon, d.lat);                      // 23-25
    return b.n;
}

int awekasTendency(float delta3hHpa)
{
    int k = (int)pressureTendency(delta3hHpa);   // -4..4
    int a = k < 0 ? -k : k;
    int m = a == 0 ? 0 : a <= 2 ? 1 : 2;
    return k < 0 ? -m : m;
}

void awekasSoftwareFlag(const char* version, char* out, size_t len)
{
    if (!len) return;
    const char* v = version ? version : "";
    if (snprintf(out, len, "UWN_%s", v) <= 15) return;   // the full length, not what fitted
    const char* dash = strchr(v, '-');
    const int base = dash ? (int)(dash - v) : (int)strlen(v);
    snprintf(out, len < 16 ? len : 16, "UWN_%.*s-dev", base, v);
}

size_t awekasExtraQuery(const AwekasExtra& x, char* out, size_t len)
{
    Buf b(out, len);
    if (len) out[0] = '\0';
    if (x.hasIndoorTemp) b.add("&indoortemp=%.1f", (double)x.indoorTempC);
    if (x.hasIndoorHum)  b.add("&indoorhumidity=%.0f", (double)x.indoorHum);
    for (int i = 0; i < 4; i++) if (x.hasSoil[i]) b.add("&soiltemp%d=%.1f", i + 1, (double)x.soilTempC[i]);
    for (int i = 0; i < 4; i++) if (x.hasHum[i])  b.add("&hum%d=%.0f", i + 1, (double)x.hum[i]);
    for (int i = 0; i < 4; i++) if (x.hasMoist[i]) b.add("&soilmoisture%d=%.0f", i + 1, (double)x.moistPct[i]);   // % as is (AWEKAS 2026-12-05: never convert)
    for (int i = 0; i < 2; i++) if (x.hasLeaf[i]) b.add("&leafwetness%d=%.0f", i + 1, (double)x.leafPct[i]);
    if (x.hasPm1)  b.add("&AqPM1=%.1f", (double)x.pm1);
    if (x.hasPm25) b.add("&AqPM2.5=%.1f", (double)x.pm25);
    if (x.hasPm10) b.add("&AqPM10=%.1f", (double)x.pm10);
    b.add("&output=json");
    return b.n;
}

bool awekasSnowDepthCm(unsigned zeroMm, unsigned distanceMm, float& cm)
{
    return extraSnowDepthCm(zeroMm, distanceMm, cm);
}

namespace {

// "airp, indoortemp" for the names whose value is 1 in an object like {"temp":0,"airp":1}
void listFlagged(JsonObjectConst o, char* out, size_t len)
{
    size_t n = 0;
    if (len) out[0] = '\0';
    for (JsonPairConst kv : o) {
        if (!kv.value().is<int>() || kv.value().as<int>() != 1 || !strcmp(kv.key().c_str(), "count")) continue;   // "count" is the number, not a field
        const int k = snprintf(out + n, len - n, "%s%s", n ? ", " : "", kv.key().c_str());
        if (k < 0 || (size_t)k >= len - n) break;
        n += (size_t)k;
    }
}

} // namespace

bool awekasReply(const char* body, unsigned configuredIntervalSec, char* summary, size_t len)
{
    if (!len) return false;
    summary[0] = '\0';
    if (!body) body = "";
    JsonDocument doc;
    const bool json = deserializeJson(doc, body) == DeserializationError::Ok && doc.is<JsonObjectConst>() && doc["status"].is<int>();
    if (!json) {
        snprintf(summary, len, "%s", body);
        return strstr(body, "OK") != nullptr;
    }
    const int status = doc["status"].as<int>();
    const int minUpload = doc["minuploadtime"] | -1;
    char err[96], dis[96], why[200];
    listFlagged(doc["error"].as<JsonObjectConst>(), err, sizeof(err));
    listFlagged(doc["disabled"].as<JsonObjectConst>(), dis, sizeof(dis));
    if (status >= 2) {
        snprintf(why, sizeof(why), "stored");
    } else if (status == 1) {
        int n = snprintf(why, sizeof(why), "partly stored");
        if (err[0]) n += snprintf(why + n, sizeof(why) - n, " - rejected: %s", err);
        if (dis[0] && n < (int)sizeof(why)) snprintf(why + n, sizeof(why) - n, "%s disabled: %s", err[0] ? ";" : " -", dis);
    } else if (doc["authentication"].is<int>() && doc["authentication"].as<int>() == 0) {
        snprintf(why, sizeof(why), "not stored: user or password wrong");
    } else if (doc["minuploadtime"].is<int>() && minUpload == 0) {
        snprintf(why, sizeof(why), "not stored: too many requests");
    } else {
        snprintf(why, sizeof(why), "not stored");
    }
    if (minUpload > 0 && (unsigned)minUpload > configuredIntervalSec) {
        const size_t n = strlen(why);
        snprintf(why + n, sizeof(why) - n, " (AWEKAS minimum interval %d s)", minUpload);
    }
    snprintf(summary, len, "%s", why);
    return status >= 1;
}
