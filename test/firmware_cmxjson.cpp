// The CumulusMX JSON upload body (src/cmx_json.cpp): metric units declared, Unix lastupdated, every value only when present,
// the array indexes fixed by the field's number.
#include "cmx_json.h"
#include <cassert>
#include <cstring>
#include <string>

int main()
{
    char q[1024];
    CmxObs o;
    o.epoch = 1798372800;
    assert(cmxJsonBody(o, q, sizeof(q)));
    assert(std::string(q) == "{\"units\":{\"temperature\":\"C\",\"windspeed\":\"ms\",\"rainfall\":\"mm\",\"pressure\":\"hPa\"},\"lastupdated\":1798372800}");   // nothing measured

    o.hasTemp = true; o.tempC = 20.04f; o.hasHum = true; o.humidity = 55.4f; o.hasDew = true; o.dewC = 10.96f;
    o.hasQnh = true; o.qnhHpa = 1013.25f; o.hasAbs = true; o.pressAbsHpa = 950.0f;
    o.hasWind = true; o.windMs = 1.234f; o.gustMs = 4.5f; o.hasDir = true; o.dirDeg = 270;
    o.hasRainTotal = true; o.rainTotalMm = 123.456f; o.hasRainRate = true; o.rainRateMmH = 2.5f;
    o.hasUv = true; o.uv = 3.44f; o.hasSolar = true; o.solarWm2 = 412.5f;
    o.x.hasIndoorTemp = true; o.x.indoorTempC = 21.5f; o.x.hasIndoorHum = true; o.x.indoorHum = 44.4f;
    o.x.hasXtemp[0] = true; o.x.xtempC[0] = 5.25f;
    o.x.hasXtemp[2] = true; o.x.xtempC[2] = -3.0f;     // extra temperature 2 has no value: index 3 stays 3
    o.x.hasHum[2] = true; o.x.hum[2] = 61;             // the humidity of the same index goes into the same entry
    o.x.hasHum[3] = true; o.x.hum[3] = 70;             // humidity only
    o.x.hasSoil[1] = true; o.x.soilTempC[1] = 8.0f;
    o.x.hasMoist[3] = true; o.x.moistPct[3] = 33;
    o.x.hasLeaf[0] = true; o.x.leafPct[0] = 12;
    o.x.hasPm25 = true; o.x.pm25 = 8.25f;
    assert(cmxJsonBody(o, q, sizeof(q)));
    assert(std::string(q) ==
        "{\"units\":{\"temperature\":\"C\",\"windspeed\":\"ms\",\"rainfall\":\"mm\",\"pressure\":\"hPa\"},\"lastupdated\":1798372800,"
        "\"temperature\":{\"outdoor\":20,\"indoor\":21.5,\"dewpoint\":11},"
        "\"humidity\":{\"outdoor\":55,\"indoor\":44},"
        "\"wind\":{\"speed\":1.23,\"direction\":270,\"gust10m\":4.5},"
        "\"rain\":{\"counter\":123.46,\"rate\":2.5},"
        "\"pressure\":{\"absolute\":950,\"sealevel\":1013.3},"
        "\"solar\":{\"irradiation\":413,\"uvi\":3.4},"
        "\"extratemp\":[{\"index\":1,\"temperature\":5.3},{\"index\":3,\"temperature\":-3,\"humidity\":61},{\"index\":4,\"humidity\":70}],"
        "\"soiltemp\":[{\"index\":2,\"temperature\":8}],"
        "\"soilmoisture\":[{\"index\":4,\"value\":33}],"
        "\"leafwetness\":[{\"index\":1,\"value\":12}],"
        "\"airquality\":[{\"index\":1,\"pm2p5\":8.3}]}");
    assert(strlen(q) < 1024);                           // fits the request body (notify.h)
    o.dirDeg = 0;                                       // north is 360 for CumulusMX (0 = calm)
    assert(cmxJsonBody(o, q, sizeof(q)) && std::string(q).find("\"direction\":360") != std::string::npos);
    char tiny[40];
    assert(!cmxJsonBody(o, tiny, sizeof(tiny)));
    return 0;
}
