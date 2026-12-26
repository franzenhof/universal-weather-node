#pragma once
// Common time zones for the settings page / setup wizard: label + POSIX TZ
// string (what is stored in Config::timeZone). A stored string that is not
// in this list shows as "Other (POSIX string)". Host-tested against the C
// library's own TZ handling (test/firmware_tzlist.cpp).
struct TzZone { const char* label; const char* posix; };

constexpr TzZone TZ_ZONES[] = {
    { "UTC",                                                   "UTC0" },
    { "Europe/Lisbon (Portugal, WET/WEST)",                    "WET0WEST,M3.5.0/1,M10.5.0" },
    { "Europe/London, Dublin (UK, Ireland, GMT/BST)",          "GMT0BST,M3.5.0/1,M10.5.0" },
    { "Europe/Berlin, Vienna, Zurich, Paris, Rome, Madrid (CET/CEST)", "CET-1CEST,M3.5.0,M10.5.0/3" },
    { "Europe/Helsinki, Riga, Tallinn, Vilnius, Kyiv, Bucharest (EET/EEST)", "EET-2EEST,M3.5.0/3,M10.5.0/4" },
    { "Europe/Athens (Greece, Cyprus, EET/EEST)",              "EET-2EEST,M3.5.0/3,M10.5.0/4" },
    { "Europe/Istanbul (Turkey, UTC+3)",                       "<+03>-3" },
    { "Europe/Moscow (MSK)",                                   "MSK-3" },
    { "America/New_York (US Eastern)",                         "EST5EDT,M3.2.0,M11.1.0" },
    { "America/Chicago (US Central)",                          "CST6CDT,M3.2.0,M11.1.0" },
    { "America/Denver (US Mountain)",                          "MST7MDT,M3.2.0,M11.1.0" },
    { "America/Phoenix (Arizona, no DST)",                     "MST7" },
    { "America/Los_Angeles (US Pacific)",                      "PST8PDT,M3.2.0,M11.1.0" },
    { "America/Anchorage (Alaska)",                            "AKST9AKDT,M3.2.0,M11.1.0" },
    { "Pacific/Honolulu (Hawaii)",                             "HST10" },
    { "America/Halifax (Canada Atlantic)",                     "AST4ADT,M3.2.0,M11.1.0" },
    { "America/St_Johns (Newfoundland)",                       "NST3:30NDT,M3.2.0,M11.1.0" },
    { "America/Sao_Paulo (Brazil, UTC-3)",                     "<-03>3" },
    { "Asia/Kolkata (India)",                                  "IST-5:30" },
    { "Asia/Shanghai (China)",                                 "CST-8" },
    { "Asia/Tokyo (Japan)",                                    "JST-9" },
    { "Australia/Perth",                                       "AWST-8" },
    { "Australia/Adelaide",                                    "ACST-9:30ACDT,M10.1.0,M4.1.0/3" },
    { "Australia/Brisbane (no DST)",                           "AEST-10" },
    { "Australia/Sydney, Melbourne",                           "AEST-10AEDT,M10.1.0,M4.1.0/3" },
    { "Pacific/Auckland (New Zealand)",                        "NZST-12NZDT,M9.5.0,M4.1.0/3" },
};
constexpr int TZ_ZONE_COUNT = (int)(sizeof(TZ_ZONES) / sizeof(TZ_ZONES[0]));

// The label of a stored POSIX string (the first zone with it), nullptr for one that is not in the list (setup wizard summary).
inline const char* tzLabelOf(const char* posix)
{
    for (int i = 0; i < TZ_ZONE_COUNT; i++) {
        const char* a = TZ_ZONES[i].posix;
        const char* b = posix;
        while (*a && *a == *b) { a++; b++; }
        if (!*a && !*b) return TZ_ZONES[i].label;
    }
    return nullptr;
}
