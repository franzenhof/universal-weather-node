#pragma once
// The web interface languages and the stored setting gCfg.uiLang (no texts, no
// Arduino: the pure part of i18n.h, also used by the API code and host tests).
#include <stdint.h>

enum Lang : uint8_t { LANG_EN = 0, LANG_DE, LANG_FR, LANG_NL, LANG_COUNT };

// Setting gCfg.uiLang / parameter 57: 0 = Auto (browser), 1 = en, 2 = de, 3 = fr,
// 6 = nl. 4 and 5 (the former es / pt, up to 4.1.14) are retired and not accepted.
constexpr int UI_LANG_AUTO = 0;
constexpr int UI_LANG_NL = 6;
inline bool uiLangValid(int v) { return v == 0 || (v >= 1 && v <= 3) || v == UI_LANG_NL; }
// setting -> Lang (-1 = Auto / invalid), Lang -> setting
inline int uiLangToLang(int setting)
{
    switch (setting) { case 1: return LANG_EN; case 2: return LANG_DE; case 3: return LANG_FR; case UI_LANG_NL: return LANG_NL; default: return -1; }
}
// The code the API shows for the setting: "auto" for Auto and anything retired / invalid
inline const char* uiLangName(int setting)
{
    switch (setting) { case 1: return "en"; case 2: return "de"; case 3: return "fr"; case UI_LANG_NL: return "nl"; default: return "auto"; }
}
inline int uiLangOf(uint8_t lang)
{
    switch (lang) { case LANG_EN: return 1; case LANG_DE: return 2; case LANG_FR: return 3; case LANG_NL: return UI_LANG_NL; default: return 0; }
}
