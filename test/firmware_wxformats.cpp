// Met Office WOW URL and CWOP / APRS packet (src/wx_formats.cpp).
#include "wx_formats.h"
#include "derived.h"
#include <cassert>
#include <cstring>
#include <string>

int main()
{
    WxObs o;
    o.hasTemp = o.hasHum = o.hasPress = o.hasWind = o.hasGust = o.hasDir = o.hasRain1h = o.hasRain24h = o.hasRainDay = true;
    o.tempC = 20.0f; o.humidity = 50.0f; o.qnhHpa = 1013.2f;
    o.hasDew = true; o.dewC = dewPointC(20.0f, 50.0f);   // the station's dew point (station.dew), predefined formula
    o.windMs = 2.0f; o.gustMs = 4.5f; o.dirDeg = 220;
    o.rain1hMm = 0.0f; o.rain24hMm = 1.27f; o.rainDayMm = 0.254f;
    char b[400];
    // WOW: WU-style imperial fields; dateutc encoded (space, colons)
    assert(wowUrl(o, "123456", "654321", "2026-11-20 10:32:55", "uwn-2.0", b, sizeof(b)));
    assert(std::string(b) == "http://wow.metoffice.gov.uk/automaticreading?siteid=123456&siteAuthenticationKey=654321"
                             "&dateutc=2026-11-20%2010%3A32%3A55&softwaretype=uwn-2.0&tempf=68.0&humidity=50&dewptf=48.7"
                             "&baromin=29.92&windspeedmph=4.5&windgustmph=10.1&winddir=220&dailyrainin=0.01");
    assert(!wowUrl(o, "123456", "654321", "2026-11-20 10:32:55", "uwn-2.0", b, 40));   // no room
    o.hasDir = false;                                       // direction not known (calm): left out, never "0" = north
    assert(wowUrl(o, "123456", "654321", "2026-11-20 10:32:55", "uwn-2.0", b, sizeof(b)));
    assert(std::string(b).find("&windspeedmph=4.5&windgustmph=10.1&dailyrainin") != std::string::npos);

    // APRS 1.01 complete weather report (the spec's example layout):
    // @092345z4903.50N/07201.75W_220/004g005t077r000p000P000h50b09900
    WxObs a;
    a.hasTemp = a.hasHum = a.hasPress = a.hasWind = a.hasGust = a.hasDir = a.hasRain1h = a.hasRain24h = a.hasRainDay = true;
    a.tempC = 25.0f; a.humidity = 50.0f; a.qnhHpa = 990.0f;
    a.windMs = 4.0f / 2.236936f; a.gustMs = 5.0f / 2.236936f; a.dirDeg = 220;
    assert(cwopPacket(a, "CW1234", 49.0583333, -72.0291667, 9, 23, 45, "", b, sizeof(b)));
    assert(std::string(b) == "CW1234>APRS,TCPIP*:@092345z4903.50N/07201.75W_220/004g005t077r000p000P000h50b09900");
    // negative temperature, humidity 100 % -> "00", southern / eastern hemisphere, software tag
    a.tempC = -20.6f; a.humidity = 100.0f; a.rain1hMm = 2.54f; a.rain24hMm = 25.4f; a.rainDayMm = 12.7f;
    assert(cwopPacket(a, "CW1234", -33.8688, 151.2093, 1, 0, 5, "UWN", b, sizeof(b)));
    assert(std::string(b) == "CW1234>APRS,TCPIP*:@010005z3352.13S/15112.56E_220/004g005t-05r010p100P050h00b09900UWN");
    // direction not known: dots (APRS), speed and gust stay
    a.hasDir = false;
    assert(cwopPacket(a, "CW1234", -33.8688, 151.2093, 1, 0, 5, "UWN", b, sizeof(b)));
    assert(std::string(b) == "CW1234>APRS,TCPIP*:@010005z3352.13S/15112.56E_.../004g005t-05r010p100P050h00b09900UWN");
    // missing wind / temperature as dots; other groups left out
    WxObs m;
    m.hasPress = true; m.qnhHpa = 1013.25f;
    assert(cwopPacket(m, "DW5678", 47.8, 13.04, 20, 12, 0, "", b, sizeof(b)));
    assert(std::string(b) == "DW5678>APRS,TCPIP*:@201200z4748.00N/01302.40E_.../...g...t...b10133");
    assert(cwopLogin("CW1234", -1, "UWN", "2.0.0", b, sizeof(b)) && std::string(b) == "user CW1234 pass -1 vers UWN 2.0.0");
    {   // the APRS-IS server: empty = CWOP default, host alone = port 14580, host:port; junk refused, host / port unchanged
        char h[64]; unsigned p = 0;
        assert(aprsServerParse("", h, sizeof h, p) && std::string(h) == "cwop.aprs.net" && p == 14580);
        assert(aprsServerParse(nullptr, h, sizeof h, p) && std::string(h) == "cwop.aprs.net" && p == 14580);
        assert(aprsServerParse("euro.aprs2.net", h, sizeof h, p) && std::string(h) == "euro.aprs2.net" && p == 14580);
        assert(aprsServerParse("rotate.aprs2.net:14580", h, sizeof h, p) && std::string(h) == "rotate.aprs2.net" && p == 14580);
        assert(aprsServerParse("192.168.1.5:10152", h, sizeof h, p) && std::string(h) == "192.168.1.5" && p == 10152);
        for (const char* bad : { ":14580", "host:", "host:0", "host:65536", "host:123456", "host:12a", "ho st", "host/x", "-host", ".host",
                                 "host:14580:1", "http://host" }) {
            strcpy(h, "keep"); p = 7;
            assert(!aprsServerParse(bad, h, sizeof h, p) && std::string(h) == "keep" && p == 7);
        }
        char small[5];
        assert(aprsServerParse("abcd", small, sizeof small, p) && !aprsServerParse("abcde", small, sizeof small, p));
    }
    {   // extra values: Weather Underground / Wetternetzwerk.pro and Weathercloud tails
        char q[400];
        ExtraValues none;
        assert(wuExtraQuery(none, q, sizeof(q)) == 0 && !q[0]);
        assert(wcloudExtraQuery(none, q, sizeof(q)) == 0 && !q[0]);
        ExtraValues x;
        x.hasIndoorTemp = true; x.indoorTempC = 21.5f;  x.hasIndoorHum = true; x.indoorHum = 44.4f;
        x.hasSoil[0] = true; x.soilTempC[0] = 10.0f;  x.hasSoil[3] = true; x.soilTempC[3] = -5.0f;
        x.hasHum[0] = true; x.hum[0] = 60;                       // no WU / Weathercloud parameter
        x.hasLeaf[0] = true; x.leafPct[0] = 70.4f;  x.hasLeaf[1] = true; x.leafPct[1] = 20;
        x.hasPm1 = true; x.pm1 = 3; x.hasPm25 = true; x.pm25 = 12.34f; x.hasPm10 = true; x.pm10 = 20.06f;
        x.hasSnow = true; x.snowCm = 12;                         // none either
        x.hasMoist[0] = true; x.moistPct[0] = 41; x.hasMoist[1] = true; x.moistPct[1] = 7;   // WU: % as the protocol has it
        size_t n = wuExtraQuery(x, q, sizeof(q));
        assert(std::string(q) == "&indoortempf=70.7&indoorhumidity=44&soiltempf=50.0&soiltemp4f=23.0"
                                 "&soilmoisture=41&soilmoisture2=7&leafwetness=70&leafwetness2=20&AqPM2.5=12.3&AqPM10=20.1" && n == strlen(q));
        n = wcloudExtraQuery(x, q, sizeof(q));
        assert(std::string(q) == "&tempin=215&humin=44&pm25=12&pm10=20" && n == strlen(q));
        // partial
        ExtraValues p; p.hasSoil[1] = true; p.soilTempC[1] = 0; p.hasPm10 = true; p.pm10 = 7;
        wuExtraQuery(p, q, sizeof(q));
        assert(std::string(q) == "&soiltemp2f=32.0&AqPM10=7.0");
        wcloudExtraQuery(p, q, sizeof(q));
        assert(std::string(q) == "&pm10=7");
        char tiny[8];                                            // no room: cut, terminated
        wuExtraQuery(x, tiny, sizeof(tiny));
        assert(strlen(tiny) < sizeof(tiny));
        ExtraValues w;                                           // the worst case fits wx_upload.cpp's q[384]
        w.hasIndoorTemp = w.hasIndoorHum = w.hasPm25 = w.hasPm10 = true; w.indoorTempC = -39.9f; w.indoorHum = 100; w.pm25 = w.pm10 = 999.9f;
        for (int i = 0; i < 4; i++) { w.hasSoil[i] = w.hasMoist[i] = true; w.soilTempC[i] = -39.9f; w.moistPct[i] = 100; }
        for (int i = 0; i < 2; i++) { w.hasLeaf[i] = true; w.leafPct[i] = 100; }
        assert(wuExtraQuery(w, q, sizeof(q)) < 384);
    }
    {   // Ecowitt protocol body
        char q[1024];
        EcowittObs o;
        o.passkey = "0123456789ABCDEF0123456789ABCDEF"; o.stationType = "UWN_4.0.10"; o.model = "UWN"; o.freq = "868M";
        o.dateUtc = "2026-12-04 21:30:05"; o.runtimeSec = 3600;
        assert(ecowittBody(o, q, sizeof(q)));
        assert(std::string(q) == "PASSKEY=0123456789ABCDEF0123456789ABCDEF&stationtype=UWN_4.0.10&runtime=3600"
                                 "&dateutc=2026-12-04+21:30:05&freq=868M&model=UWN");   // nothing measured: header only
        o.hasTemp = true; o.tempC = 20.0f; o.hasHum = true; o.humidity = 55.4f;
        o.hasRel = true; o.qnhHpa = 1013.25f; o.hasAbs = true; o.pressAbsHpa = 950.0f;
        o.hasWind = true; o.windMs = 1.0f; o.gustMs = 2.0f; o.hasDir = true; o.dirDeg = 270;
        o.hasGustMax = true; o.gustMaxMs = 5.0f;
        o.hasRain = true; o.rainRateMmH = 2.54f; o.rain1hMm = 1.27f; o.rainEventMm = 5.08f; o.rainDayMm = 25.4f;
        o.hasPeriods = true; o.rainWeekMm = 50.8f; o.rainMonthMm = 101.6f; o.rainYearMm = 254.0f;
        o.hasUv = true; o.uv = 3.4f; o.hasSolar = true; o.solarWm2 = 412.5f;
        o.x.hasIndoorTemp = true; o.x.indoorTempC = 21.5f; o.x.hasIndoorHum = true; o.x.indoorHum = 44.4f;
        o.x.hasSoil[1] = true; o.x.soilTempC[1] = 0.0f; o.x.hasHum[0] = true; o.x.hum[0] = 61;
        o.x.hasLeaf[0] = true; o.x.leafPct[0] = 12; o.x.hasPm25 = true; o.x.pm25 = 8.25f;
        o.x.hasMoist[3] = true; o.x.moistPct[3] = 33;
        assert(ecowittBody(o, q, sizeof(q)));
        assert(std::string(q) == "PASSKEY=0123456789ABCDEF0123456789ABCDEF&stationtype=UWN_4.0.10&runtime=3600"
                                 "&dateutc=2026-12-04+21:30:05&freq=868M&model=UWN"
                                 "&tempinf=70.7&humidityin=44&baromrelin=29.921&baromabsin=28.053&tempf=68.0&humidity=55"
                                 "&winddir=270&windspeedmph=2.24&windgustmph=4.47&maxdailygust=11.18&solarradiation=412.50&uv=3"
                                 "&rainratein=0.100&eventrainin=0.200&hourlyrainin=0.050&dailyrainin=1.000"
                                 "&weeklyrainin=2.000&monthlyrainin=4.000&yearlyrainin=10.000"
                                 "&tf_ch2=32.0&humidity1=61&soilmoisture4=33&leafwetness_ch1=12&pm25_ch1=8.2");
        assert(strlen(q) < 1024);                                // fits the request body (notify.h)
        char tiny[40];
        assert(!ecowittBody(o, tiny, sizeof(tiny)) && strlen(tiny) < sizeof(tiny));
    }
    {   // the worst case: every field, negative °F values, a long dev version - must fit NotifyReq::body (1024)
        EcowittObs o;
        o.passkey = "0123456789ABCDEF0123456789ABCDEF"; o.stationType = "UWN_4.0.10-123-g0123456-dirty";
        o.model = "UWN_heltec_wifi_lora_32_V4"; o.freq = "868M"; o.dateUtc = "2026-12-04 23:59:59"; o.runtimeSec = 99999999;
        o.hasTemp = o.hasHum = o.hasRel = o.hasAbs = true; o.tempC = -39.9f; o.humidity = 100; o.qnhHpa = 1050.5f; o.pressAbsHpa = 1049.9f;
        o.hasWind = o.hasDir = o.hasGustMax = true; o.windMs = 55.5f; o.gustMs = 66.6f; o.gustMaxMs = 77.7f; o.dirDeg = 359;
        o.hasRain = o.hasPeriods = true; o.rainRateMmH = 999.9f; o.rain1hMm = 999.9f; o.rainEventMm = 9999.9f; o.rainDayMm = 9999.9f;
        o.rainWeekMm = o.rainMonthMm = 9999.9f; o.rainYearMm = 99999.9f;
        o.hasUv = o.hasSolar = true; o.uv = 15; o.solarWm2 = 1999.99f;
        o.x.hasIndoorTemp = o.x.hasIndoorHum = o.x.hasPm25 = true; o.x.indoorTempC = -39.9f; o.x.indoorHum = 100; o.x.pm25 = 999.9f;
        for (int i = 0; i < 4; i++) { o.x.hasSoil[i] = o.x.hasHum[i] = o.x.hasMoist[i] = true; o.x.soilTempC[i] = -39.9f; o.x.hum[i] = 100; o.x.moistPct[i] = 100; }
        for (int i = 0; i < 2; i++) { o.x.hasLeaf[i] = true; o.x.leafPct[i] = 100; }
        char q[1024];
        assert(ecowittBody(o, q, sizeof(q)));
        assert(strlen(q) > 640);                                 // why NotifyReq::body grew from 640
    }
    puts("wxformats ok");
    return 0;
}
