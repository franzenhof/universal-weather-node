// Settings loaded from NVS are kept inside what the settings form accepts
// (src/config_sanitize.cpp, sanitizeConfig()).
#include "config.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main()
{
    {   // coordinates: decimal point or decimal comma, stored with a point
        char o[12] = "keep";
        assert(coordParse("49.88", 90, o, sizeof(o)) && !strcmp(o, "49.88"));
        assert(coordParse("49,88", 90, o, sizeof(o)) && !strcmp(o, "49.88"));
        assert(coordParse("-112,4301", 180, o, sizeof(o)) && !strcmp(o, "-112.4301"));
        assert(coordParse("", 90, o, sizeof(o)) && !o[0]);   // empty = not set
        strcpy(o, "keep");
        assert(!coordParse("49,88,1", 90, o, sizeof(o)) && !coordParse("1.234,5", 90, o, sizeof(o)));
        assert(!coordParse("91", 90, o, sizeof(o)) && !coordParse("-180,5", 180, o, sizeof(o)));
        assert(!coordParse("49,88x", 90, o, sizeof(o)) && !coordParse("abc", 90, o, sizeof(o)) && !coordParse(",", 90, o, sizeof(o)));
        assert(!coordParse("12.3456789012", 90, o, sizeof(o)));   // longer than the field
        assert(!strcmp(o, "keep"));
    }
    {   // the defaults pass unchanged
        Config c;
        const Config d;
        sanitizeConfig(c);
        assert(c.altitudeM == d.altitudeM && c.awekasIntervalSec == d.awekasIntervalSec && c.wuIntervalSec == d.wuIntervalSec);
    }
    {   // weather-network intervals and the altitude: clamped to the form's ranges
        Config c;
        c.awekasIntervalSec = 0;  c.wuIntervalSec = 0;  c.wcloudIntervalSec = -5;
        c.wnetproIntervalSec = 59; c.windyIntervalSec = 100000; c.osemIntervalSec = 7200;
        c.altitudeM = -20;
        sanitizeConfig(c);
        assert(c.awekasIntervalSec == 300 && c.wuIntervalSec == 60 && c.wcloudIntervalSec == 60);
        assert(c.wnetproIntervalSec == 60 && c.windyIntervalSec == 3600 && c.osemIntervalSec == 3600);
        assert(c.altitudeM == 0);
        c.altitudeM = 9000;
        sanitizeConfig(c);
        assert(c.altitudeM == 4000);
        c.altitudeM = ALTITUDE_UNSET;   // no altitude entered yet stays so (no sea-level pressure); a fresh node has it
        sanitizeConfig(c);
        assert(c.altitudeM == ALTITUDE_UNSET && Config().altitudeM == ALTITUDE_UNSET);
    }
    {   // values inside the ranges are kept
        Config c;
        c.wuIntervalSec = 120; c.windyIntervalSec = 600; c.altitudeM = 1234;
        sanitizeConfig(c);
        assert(c.wuIntervalSec == 120 && c.windyIntervalSec == 600 && c.altitudeM == 1234);
    }
    {   // the LoRaWAN network (lw_interval.h): TTN by default, 0 / 1 kept, anything else back to TTN
        Config c;
        assert(c.lwNet == 0);
        c.lwNet = 1; sanitizeConfig(c); assert(c.lwNet == 1);
        c.lwNet = 2; sanitizeConfig(c); assert(c.lwNet == 0);
        c.lwNet = -1; sanitizeConfig(c); assert(c.lwNet == 0);
    }
    {   // the WeeWX output: interval one of 1/5/10/15, RAM days 1..7, flash days 1..14
        Config c;
        assert(!c.weewxEn && c.weewxIntervalMin == 5 && c.weewxDays == 7 && c.weewxFlashDays == 7 && !c.weewxPersist);
        for (int m : { 1, 5, 10, 15 }) { c.weewxIntervalMin = m; sanitizeConfig(c); assert(c.weewxIntervalMin == m); }
        c.weewxIntervalMin = 2; c.weewxDays = 0; c.weewxFlashDays = 30; sanitizeConfig(c);
        assert(c.weewxIntervalMin == 5 && c.weewxDays == 1 && c.weewxFlashDays == 14);
        c.weewxDays = 9; c.weewxFlashDays = 0; sanitizeConfig(c);
        assert(c.weewxDays == 7 && c.weewxFlashDays == 1);
    }
    {   // a two-option choice: -1 is no valid value either (it used to pass as the unused third option)
        Config c;
        c.payloadFormat = -1; c.loraWindAgg = -1; sanitizeConfig(c);
        assert(c.payloadFormat == Config().payloadFormat && c.loraWindAgg == Config().loraWindAgg);
    }
    {   // the http port mode (https_cert.h): all three kept - "redirect pages" (1) used to fall back to the default at every start
        Config c;
        for (int m : { 0, 1, 2 }) { c.httpPortMode = m; sanitizeConfig(c); assert(c.httpPortMode == m); }
        c.httpPortMode = 3; sanitizeConfig(c); assert(c.httpPortMode == Config().httpPortMode);
        c.httpPortMode = -1; sanitizeConfig(c); assert(c.httpPortMode == Config().httpPortMode);
    }
    std::puts("config sanitize ok");
    return 0;
}
