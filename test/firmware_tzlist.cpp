// Time zone list (src/tz_list.h): every POSIX string, run through the C
// library's TZ handling, gives the expected UTC offset in January and July
// (minutes east of UTC) and the DST switch dates of the zones with DST.
#include "tz_list.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

static int offsetMin(const char* tz, int month, int day, int hour)   // local time offset at 2026-month-day hour:00 UTC
{
    struct tm u = {};
    u.tm_year = 126; u.tm_mon = month - 1; u.tm_mday = day; u.tm_hour = hour;
    const time_t t = timegm(&u);
    setenv("TZ", tz, 1);
    tzset();
    struct tm l;
    localtime_r(&t, &l);
    return (int)(l.tm_gmtoff / 60);
}

struct Exp { const char* posix; int winter, summer; };   // January / July offsets, minutes

int main()
{
    // the wizard summary shows the zone's name, not the POSIX string (an own string: none)
    assert(!strcmp(tzLabelOf("CET-1CEST,M3.5.0,M10.5.0/3"), TZ_ZONES[3].label) && !strcmp(tzLabelOf("UTC0"), "UTC"));
    assert(tzLabelOf("XYZ-3") == nullptr && tzLabelOf("") == nullptr && tzLabelOf("CET-1CEST,M3.5.0,M10.5.0/3x") == nullptr && tzLabelOf("CET-1") == nullptr);
    const Exp expect[] = {
        { "UTC0", 0, 0 }, { "WET0WEST,M3.5.0/1,M10.5.0", 0, 60 }, { "GMT0BST,M3.5.0/1,M10.5.0", 0, 60 },
        { "CET-1CEST,M3.5.0,M10.5.0/3", 60, 120 }, { "EET-2EEST,M3.5.0/3,M10.5.0/4", 120, 180 },
        { "<+03>-3", 180, 180 }, { "MSK-3", 180, 180 },
        { "EST5EDT,M3.2.0,M11.1.0", -300, -240 }, { "CST6CDT,M3.2.0,M11.1.0", -360, -300 },
        { "MST7MDT,M3.2.0,M11.1.0", -420, -360 }, { "MST7", -420, -420 }, { "PST8PDT,M3.2.0,M11.1.0", -480, -420 },
        { "AKST9AKDT,M3.2.0,M11.1.0", -540, -480 }, { "HST10", -600, -600 },
        { "AST4ADT,M3.2.0,M11.1.0", -240, -180 }, { "NST3:30NDT,M3.2.0,M11.1.0", -210, -150 }, { "<-03>3", -180, -180 },
        { "IST-5:30", 330, 330 }, { "CST-8", 480, 480 }, { "JST-9", 540, 540 }, { "AWST-8", 480, 480 },
        { "ACST-9:30ACDT,M10.1.0,M4.1.0/3", 630, 570 }, { "AEST-10", 600, 600 },
        { "AEST-10AEDT,M10.1.0,M4.1.0/3", 660, 600 }, { "NZST-12NZDT,M9.5.0,M4.1.0/3", 780, 720 },
    };
    for (int i = 0; i < TZ_ZONE_COUNT; i++) {
        const Exp* e = nullptr;
        for (const Exp& x : expect) if (!strcmp(x.posix, TZ_ZONES[i].posix)) e = &x;
        if (!e) { printf("no expectation for %s\n", TZ_ZONES[i].posix); return 1; }
        const int w = offsetMin(e->posix, 1, 15, 12), s = offsetMin(e->posix, 7, 15, 12);
        if (w != e->winter || s != e->summer) { printf("%s: %d/%d, expected %d/%d\n", e->posix, w, s, e->winter, e->summer); return 1; }
        for (int j = 0; j < i; j++) assert(strcmp(TZ_ZONES[j].label, TZ_ZONES[i].label));   // labels unique
    }
    // DST switch dates 2026: EU last Sunday of March (29th) 01:00 UTC / October (25th); US second Sunday of March (8th) / first of November (1st)
    assert(offsetMin("CET-1CEST,M3.5.0,M10.5.0/3", 3, 29, 0) == 60 && offsetMin("CET-1CEST,M3.5.0,M10.5.0/3", 3, 29, 2) == 120);
    assert(offsetMin("CET-1CEST,M3.5.0,M10.5.0/3", 10, 25, 0) == 120 && offsetMin("CET-1CEST,M3.5.0,M10.5.0/3", 10, 25, 2) == 60);
    assert(offsetMin("EET-2EEST,M3.5.0/3,M10.5.0/4", 3, 29, 0) == 120 && offsetMin("EET-2EEST,M3.5.0/3,M10.5.0/4", 3, 29, 2) == 180);
    assert(offsetMin("GMT0BST,M3.5.0/1,M10.5.0", 3, 29, 0) == 0 && offsetMin("GMT0BST,M3.5.0/1,M10.5.0", 3, 29, 2) == 60);
    assert(offsetMin("EST5EDT,M3.2.0,M11.1.0", 3, 8, 6) == -300 && offsetMin("EST5EDT,M3.2.0,M11.1.0", 3, 8, 8) == -240);
    assert(offsetMin("EST5EDT,M3.2.0,M11.1.0", 11, 1, 4) == -240 && offsetMin("EST5EDT,M3.2.0,M11.1.0", 11, 1, 7) == -300);
    // southern hemisphere: Australia first Sunday of October (4th) 02:00 standard, April (5th) 03:00 DST; NZ last Sunday of September (27th) / first of April (5th)
    assert(offsetMin("AEST-10AEDT,M10.1.0,M4.1.0/3", 10, 3, 12) == 600 && offsetMin("AEST-10AEDT,M10.1.0,M4.1.0/3", 10, 5, 12) == 660);
    assert(offsetMin("AEST-10AEDT,M10.1.0,M4.1.0/3", 4, 4, 12) == 660 && offsetMin("AEST-10AEDT,M10.1.0,M4.1.0/3", 4, 6, 12) == 600);
    assert(offsetMin("NZST-12NZDT,M9.5.0,M4.1.0/3", 9, 26, 12) == 720 && offsetMin("NZST-12NZDT,M9.5.0,M4.1.0/3", 9, 28, 12) == 780);
    puts("ok");
    return 0;
}
