#include "cmx_json.h"
#include <ArduinoJson.h>
#include <math.h>

namespace {
// A value as the number CumulusMX reads: rounded, so the text is "20.1", not a float's 20.100000381...
double rnd(float v, int decimals)
{
    const double k = decimals == 0 ? 1.0 : decimals == 1 ? 10.0 : 100.0;
    return round((double)v * k) / k;
}
}

bool cmxJsonBody(const CmxObs& o, char* out, size_t len)
{
    JsonDocument doc;
    const ExtraValues& x = o.x;
    JsonObject u = doc["units"].to<JsonObject>();
    u["temperature"] = "C"; u["windspeed"] = "ms"; u["rainfall"] = "mm"; u["pressure"] = "hPa";
    doc["lastupdated"] = o.epoch;
    if (o.hasTemp || x.hasIndoorTemp || o.hasDew) {
        JsonObject t = doc["temperature"].to<JsonObject>();
        if (o.hasTemp) t["outdoor"] = rnd(o.tempC, 1);
        if (x.hasIndoorTemp) t["indoor"] = rnd(x.indoorTempC, 1);
        if (o.hasDew) t["dewpoint"] = rnd(o.dewC, 1);
    }
    if (o.hasHum || x.hasIndoorHum) {
        JsonObject h = doc["humidity"].to<JsonObject>();
        if (o.hasHum) h["outdoor"] = (int)lroundf(o.humidity);
        if (x.hasIndoorHum) h["indoor"] = (int)lroundf(x.indoorHum);
    }
    if (o.hasWind) {
        JsonObject w = doc["wind"].to<JsonObject>();
        w["speed"] = rnd(o.windMs, 2);
        if (o.hasDir) w["direction"] = o.dirDeg ? o.dirDeg : 360;   // CumulusMX counts 1-360 (0 = calm, if enabled there)
        w["gust10m"] = rnd(o.gustMs, 2);
    }
    if (o.hasRainTotal || o.hasRainRate) {
        JsonObject r = doc["rain"].to<JsonObject>();
        if (o.hasRainTotal) r["counter"] = rnd(o.rainTotalMm, 2);
        if (o.hasRainRate) r["rate"] = rnd(o.rainRateMmH, 2);
    }
    if (o.hasQnh || o.hasAbs) {
        JsonObject p = doc["pressure"].to<JsonObject>();
        if (o.hasAbs) p["absolute"] = rnd(o.pressAbsHpa, 1);
        if (o.hasQnh) p["sealevel"] = rnd(o.qnhHpa, 1);
    }
    if (o.hasSolar || o.hasUv) {
        JsonObject s = doc["solar"].to<JsonObject>();
        if (o.hasSolar) s["irradiation"] = (int)lroundf(o.solarWm2);
        if (o.hasUv) s["uvi"] = rnd(o.uv, 1);
    }
    JsonArray xt;
    for (int i = 0; i < 4; i++) {
        if (!x.hasXtemp[i] && !x.hasHum[i]) continue;
        if (xt.isNull()) xt = doc["extratemp"].to<JsonArray>();
        JsonObject e = xt.add<JsonObject>();
        e["index"] = i + 1;
        if (x.hasXtemp[i]) e["temperature"] = rnd(x.xtempC[i], 1);
        if (x.hasHum[i]) e["humidity"] = (int)lroundf(x.hum[i]);
    }
    JsonArray st;
    for (int i = 0; i < 4; i++) {
        if (!x.hasSoil[i]) continue;
        if (st.isNull()) st = doc["soiltemp"].to<JsonArray>();
        JsonObject e = st.add<JsonObject>();
        e["index"] = i + 1;
        e["temperature"] = rnd(x.soilTempC[i], 1);
    }
    JsonArray sm;
    for (int i = 0; i < 4; i++) {
        if (!x.hasMoist[i]) continue;
        if (sm.isNull()) sm = doc["soilmoisture"].to<JsonArray>();
        JsonObject e = sm.add<JsonObject>();
        e["index"] = i + 1;
        e["value"] = (int)lroundf(x.moistPct[i]);
    }
    JsonArray lw;
    for (int i = 0; i < 2; i++) {
        if (!x.hasLeaf[i]) continue;
        if (lw.isNull()) lw = doc["leafwetness"].to<JsonArray>();
        JsonObject e = lw.add<JsonObject>();
        e["index"] = i + 1;
        e["value"] = (int)lroundf(x.leafPct[i]);
    }
    if (x.hasPm25 || x.hasPm10) {
        JsonObject a = doc["airquality"].add<JsonObject>();
        a["index"] = 1;
        if (x.hasPm25) a["pm2p5"] = rnd(x.pm25, 1);
        if (x.hasPm10) a["pm10"] = rnd(x.pm10, 1);
    }
    if (doc.overflowed() || measureJson(doc) >= len) { if (len) out[0] = '\0'; return false; }
    serializeJson(doc, out, len);
    return true;
}
