// AWEKAS upload string (src/awekas.cpp): field order, empty fields, the
// new solar / UV / brightness / sunshine / tendency fields.
#include "awekas.h"
#include <cassert>
#include <cstring>
#include <string>
#include <vector>

static std::vector<std::string> fields(const char* s)
{
    std::vector<std::string> f(1);
    for (; *s; s++) {
        if (*s == ';') f.emplace_back();
        else f.back() += *s;
    }
    return f;
}

int main()
{
    char v[400];
    AwekasData d;
    d.user = "station1"; d.md5Pass = "5f4dcc3b5aa765d61d8327deb882cf99"; d.date = "15.06.2026"; d.time = "14:05";
    d.hasTemp = true; d.tempC = 18.44f; d.hasHum = true; d.humidity = 63.4f; d.hasPress = true; d.pressureHpa = 1013.27f;
    d.hasRain = true; d.dailyRainMm = 2.4f; d.hasRainRate = true; d.rainRateMmH = 0.6f;
    d.hasWind = true; d.hasGust = true; d.hasDir = true; d.windKmh = 12.34f; d.gustKmh = 25.0f; d.dirDeg = 235;
    d.software = "UWN_2.0.0"; d.lon = "13.04"; d.lat = "47.80";
    // the fields the firmware sent before (no tendency/solar/UV/lux/sunshine): byte-identical
    awekasVal(d, v, sizeof(v));
    assert(std::string(v) == "station1;5f4dcc3b5aa765d61d8327deb882cf99;15.06.2026;14:05;18.4;63;1013.3;2.40;12.3;235;"
                             ";;;en;;25.0;;;;;;0.6;UWN_2.0.0;13.04;47.80");
    std::vector<std::string> f = fields(v);
    assert(f.size() == 25);   // positions 1..25
    // new fields at their positions (1-based: 15 tendency, 17 solar, 18 UV, 19 lux, 20 sunshine)
    d.hasTendency = true; d.tendency = awekasTendency(-2.1f);
    d.hasSolar = true; d.solarWm2 = 512.4f;
    d.hasUv = true; d.uvIndex = 4.25f;
    d.hasLux = true; d.lux = 30123.6f;
    d.hasSunshine = true; d.sunshineHours = 5.85f;
    awekasVal(d, v, sizeof(v));
    f = fields(v);
    assert(f.size() == 25);
    assert(f[14] == "-1" && f[15] == "25.0" && f[16] == "512" && f[17] == "4.2" && f[18] == "30124" && f[19] == "5.85");
    assert(f[20].empty() && f[21] == "0.6" && f[13] == "en" && f[10].empty() && f[11].empty() && f[12].empty());
    // direction not known: its field empty, speed and gust stay
    d.hasDir = false;
    awekasVal(d, v, sizeof(v));
    f = fields(v);
    assert(f.size() == 25 && f[9].empty() && f[8] == "12.3" && f[15] == "25.0");
    d.hasDir = true;
    // absent values stay empty, the field count stays
    AwekasData e; e.user = "u"; e.md5Pass = "p"; e.date = "d"; e.time = "t";
    awekasVal(e, v, sizeof(v));
    f = fields(v);
    assert(f.size() == 25 && f[4].empty() && f[6].empty() && f[14].empty() && f[16].empty() && f[19].empty() && f[24].empty());
    // tendency classes (hPa / 3 h): steady, slowly/normal = 1, quickly/very rapidly = 2
    assert(awekasTendency(0.05f) == 0 && awekasTendency(-0.05f) == 0);
    assert(awekasTendency(0.5f) == 1 && awekasTendency(3.0f) == 1 && awekasTendency(-1.0f) == -1);
    assert(awekasTendency(4.0f) == 2 && awekasTendency(-7.0f) == -2);
    // truncation never overruns
    char small[20];
    assert(awekasVal(d, small, sizeof(small)) == sizeof(small) - 1 && strlen(small) == sizeof(small) - 1);
    {   // field 23: "UWN_" + version, at most 15 characters (AWEKAS, 2026-12-02)
        char f[16];
        awekasSoftwareFlag("4.0.6", f, sizeof(f));            assert(!strcmp(f, "UWN_4.0.6"));
        awekasSoftwareFlag("4.0.6-3-gabc1234", f, sizeof(f)); assert(!strcmp(f, "UWN_4.0.6-dev") && strlen(f) <= 15);
        awekasSoftwareFlag("4.0.10-12-gabc1234-dirty", f, sizeof(f)); assert(!strcmp(f, "UWN_4.0.10-dev"));
        awekasSoftwareFlag("12.34.567-1-gx", f, sizeof(f));  assert(strlen(f) <= 15);
    }
    {   // fields 13 (snow height) and 21 (soil temperature 1)
        AwekasData e2; e2.user = "u"; e2.md5Pass = "p"; e2.date = "d"; e2.time = "t";
        e2.hasSnow = true; e2.snowCm = 12.34f; e2.hasSoil = true; e2.soilTempC = -1.26f;
        awekasVal(e2, v, sizeof(v));
        f = fields(v);
        assert(f.size() == 25 && f[12] == "12.3" && f[20] == "-1.3" && f[13] == "en" && f[21].empty());
        e2.hasSnow = false; e2.hasSoil = false;
        awekasVal(e2, v, sizeof(v));
        f = fields(v);
        assert(f.size() == 25 && f[12].empty() && f[20].empty());
    }
    {   // the extra query
        char q[300];
        AwekasExtra none;
        assert(awekasExtraQuery(none, q, sizeof(q)) == strlen("&output=json") && !strcmp(q, "&output=json"));
        AwekasExtra x;
        x.hasIndoorTemp = true; x.indoorTempC = 21.34f; x.hasIndoorHum = true; x.indoorHum = 45.6f;
        x.hasSoil[0] = true; x.soilTempC[0] = 8.44f; x.hasSoil[3] = true; x.soilTempC[3] = -0.51f;
        x.hasHum[1] = true; x.hum[1] = 70.4f;
        x.hasLeaf[0] = true; x.leafPct[0] = 55; x.hasLeaf[1] = true; x.leafPct[1] = 0;
        x.hasMoist[0] = true; x.moistPct[0] = 41; x.hasMoist[2] = true; x.moistPct[2] = 100;   // % as is, never cbar
        x.hasPm1 = true; x.pm1 = 3.04f; x.hasPm25 = true; x.pm25 = 7.26f; x.hasPm10 = true; x.pm10 = 12;
        awekasExtraQuery(x, q, sizeof(q));
        assert(std::string(q) == "&indoortemp=21.3&indoorhumidity=46&soiltemp1=8.4&soiltemp4=-0.5&hum2=70"
                                 "&soilmoisture1=41&soilmoisture3=100"
                                 "&leafwetness1=55&leafwetness2=0&AqPM1=3.0&AqPM2.5=7.3&AqPM10=12.0&output=json");
        AwekasExtra part; part.hasSoil[1] = true; part.soilTempC[1] = 5; part.hasPm25 = true; part.pm25 = 1;
        awekasExtraQuery(part, q, sizeof(q));
        assert(std::string(q) == "&soiltemp2=5.0&AqPM2.5=1.0&output=json");
        {   // the worst case fits the buffer in wx_upload.cpp (q[384])
            AwekasExtra w;
            w.hasIndoorTemp = w.hasIndoorHum = w.hasPm1 = w.hasPm25 = w.hasPm10 = true;
            w.indoorTempC = -39.9f; w.indoorHum = 100; w.pm1 = w.pm25 = w.pm10 = 999.9f;
            for (int i = 0; i < 4; i++) { w.hasSoil[i] = w.hasHum[i] = w.hasMoist[i] = true; w.soilTempC[i] = -39.9f; w.hum[i] = 100; w.moistPct[i] = 100; }
            for (int i = 0; i < 2; i++) { w.hasLeaf[i] = true; w.leafPct[i] = 100; }
            char big[1024];
            const size_t n = awekasExtraQuery(w, big, sizeof(big));
            assert(n > 256 && n < 384);   // > 256: why the buffer grew with the soil moisture
        }
        char tiny[10];
        assert(awekasExtraQuery(x, tiny, sizeof(tiny)) == sizeof(tiny) - 1 && strlen(tiny) == sizeof(tiny) - 1);
    }
    {   // snow depth
        float cm = -1;
        assert(!awekasSnowDepthCm(0, 500, cm));
        assert(awekasSnowDepthCm(1000, 880, cm) && cm > 11.99f && cm < 12.01f);
        assert(awekasSnowDepthCm(1000, 1000, cm) && cm == 0.0f);
        assert(awekasSnowDepthCm(1000, 1040, cm) && cm == 0.0f);   // below the ground level: clamped
    }
    {   // the JSON reply
        char s[200];
        assert(awekasReply("{\"status\":2,\"authentication\":1,\"minuploadtime\":300,\"error\":{\"count\":0,\"temp\":0},\"disabled\":{\"temp\":0}}", 300, s, sizeof(s))
               && !strcmp(s, "stored"));
        assert(awekasReply("{\"status\":1,\"authentication\":1,\"minuploadtime\":300,\"error\":{\"count\":2,\"temp\":0,\"airp\":1,\"indoortemp\":1},"
                           "\"disabled\":{\"temp\":1,\"hum\":0}}", 300, s, sizeof(s))
               && !strcmp(s, "partly stored - rejected: airp, indoortemp; disabled: temp"));
        assert(awekasReply("{\"status\":1,\"error\":{\"airp\":0},\"disabled\":{\"temp\":1}}", 300, s, sizeof(s))
               && !strcmp(s, "partly stored - disabled: temp"));
        assert(!awekasReply("{\"status\":0,\"authentication\":0,\"minuploadtime\":300}", 300, s, sizeof(s))
               && !strcmp(s, "not stored: user or password wrong"));
        assert(!awekasReply("{\"status\":0,\"authentication\":1,\"minuploadtime\":0}", 300, s, sizeof(s))
               && !strcmp(s, "not stored: too many requests"));
        {   // a long reply with blanks (many extra values): read whole, it parses (it once was cut after 256 bytes)
            const char* longReply =
                "{ \"status\": 1, \"authentication\": 1, \"minuploadtime\": 60,\n"
                "  \"error\": { \"count\": 1, \"temp\": 0, \"hum\": 0, \"airp\": 0, \"rain\": 0, \"rainrate\": 0, \"wind\": 0, \"gust\": 0,"
                " \"snow\": 0, \"solar\": 0, \"uv\": 0, \"brightness\": 0, \"indoortemp\": 0, \"indoorhumidity\": 0, \"soiltemp1\": 0,"
                " \"soiltemp2\": 0, \"soiltemp3\": 0, \"soiltemp4\": 0, \"hum1\": 0, \"hum2\": 0, \"leafwetness1\": 1, \"leafwetness2\": 0 },\n"
                "  \"disabled\": { \"temp\": 0, \"hum\": 0, \"airp\": 0, \"AqPM2.5\": 0, \"AqPM10\": 0 } }";
            assert(strlen(longReply) > 256);
            assert(awekasReply(longReply, 300, s, sizeof(s)) && !strcmp(s, "partly stored - rejected: leafwetness1"));
        }
        // the configured interval is shorter than AWEKAS' minimum
        assert(awekasReply("{\"status\":2,\"authentication\":1,\"minuploadtime\":300}", 60, s, sizeof(s))
               && !strcmp(s, "stored (AWEKAS minimum interval 300 s)"));
        assert(!awekasReply("{\"status\":0,\"authentication\":1,\"minuploadtime\":60}", 30, s, sizeof(s))
               && !strcmp(s, "not stored (AWEKAS minimum interval 60 s)"));
        // no JSON: the old rule
        assert(awekasReply("OK", 300, s, sizeof(s)) && !strcmp(s, "OK"));
        assert(!awekasReply("ERROR: user", 300, s, sizeof(s)) && !strcmp(s, "ERROR: user"));
        assert(!awekasReply("", 300, s, sizeof(s)) && !s[0]);
        assert(!awekasReply("{\"status\":", 300, s, sizeof(s)));
        char t[8];
        awekasReply("{\"status\":2}", 300, t, sizeof(t));
        assert(!strcmp(t, "stored"));
    }
    return 0;
}
