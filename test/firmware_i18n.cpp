// Web interface languages (src/i18n.cpp): Accept-Language parsing, the
// cookie / setting / browser order, lookup with English fallback, placeholders,
// parameter 57.
#include "i18n.h"
#include "i18n_table.h"
#include "params.h"
#include "globals.h"
#include <cassert>
#include <cstring>
#include <string>

int main()
{
    // ---- Accept-Language: highest q among the supported languages ----
    assert(i18nParseAcceptLanguage("de-AT,de;q=0.9,en;q=0.8") == LANG_DE);   // region tag counts for its language
    assert(i18nParseAcceptLanguage("en-US,en;q=0.9,de;q=0.8") == LANG_EN);
    assert(i18nParseAcceptLanguage("es-ES,es;q=0.9,fr;q=0.7,de;q=0.5") == LANG_FR);   // unsupported skipped (es / pt were removed)
    assert(i18nParseAcceptLanguage("nl-BE") == LANG_NL && i18nParseAcceptLanguage("pt-BR") == LANG_EN && i18nParseAcceptLanguage("es_ES") == LANG_EN);
    assert(i18nParseAcceptLanguage("de;q=0.3, fr;q=0.8") == LANG_FR);         // order does not matter, q does
    assert(i18nParseAcceptLanguage("fr;q=0, de") == LANG_DE);                   // q=0 = not acceptable
    assert(i18nParseAcceptLanguage("de, fr") == LANG_DE);                       // equal q: the first
    assert(i18nParseAcceptLanguage("*") == LANG_EN && i18nParseAcceptLanguage("") == LANG_EN && i18nParseAcceptLanguage(nullptr) == LANG_EN);
    assert(i18nParseAcceptLanguage("deu, english") == LANG_EN);                 // not two-letter tags
    assert(i18nParseAcceptLanguage("DE-de") == LANG_DE);                        // case-insensitive
    assert(langFromCode("NL", 2) == LANG_NL && langFromCode("es", 2) == -1 && langFromCode("pt", 2) == -1 && langFromCode("xx", 2) == -1 && langFromCode("e", 1) == -1);
    assert(!strcmp(langCode(LANG_FR), "fr") && !strcmp(langCode(99), "en"));

    // ---- order: per-browser cookie, then a fixed setting, then the browser ----
    assert(i18nLangFor(UI_LANG_AUTO, "", "fr-CH") == LANG_FR);
    assert(i18nLangFor(2, "", "fr-CH") == LANG_DE);                              // setting 2 = de
    assert(i18nLangFor(2, "a=1; wnLang=nl; b=2", "fr") == LANG_NL);              // cookie wins
    assert(i18nLangFor(2, "wnLang=", "fr") == LANG_DE);                          // empty cookie = device setting
    assert(i18nLangFor(0, "xwnLang=nl", "de") == LANG_DE);                       // another cookie's name
    assert(i18nLangFor(0, "wnLang=xx", "nl") == LANG_NL);
    assert(i18nLangFor(0, "wnLang=es", "de") == LANG_DE);                        // retired language in the cookie ignored                        // unsupported value ignored
    assert(i18nLangFor(1, nullptr, nullptr) == LANG_EN && i18nLangFor(6, nullptr, nullptr) == LANG_NL);
    assert(i18nLangFor(4, "", "de") == LANG_DE && i18nLangFor(5, "", "fr") == LANG_FR);   // retired settings = Auto
    assert(uiLangValid(0) && uiLangValid(1) && uiLangValid(2) && uiLangValid(3) && uiLangValid(6));
    assert(!uiLangValid(4) && !uiLangValid(5) && !uiLangValid(7) && !uiLangValid(-1));
    assert(uiLangToLang(6) == LANG_NL && uiLangToLang(0) == -1 && uiLangToLang(4) == -1 && uiLangOf(LANG_NL) == UI_LANG_NL && uiLangOf(LANG_DE) == 2);

    // ---- lookup: every language has every text (the generator falls back to English) ----
    for (int l = 0; l < LANG_COUNT; l++)
        for (int k = 0; k < T_COUNT_; k++) assert(TL((uint8_t)l, (TextId)k) && TL((uint8_t)l, (TextId)k)[0]);
    i18nSet(LANG_DE);
    assert(i18nCurrent() == LANG_DE && !strcmp(T(T_c_settings), I18N_TEXT[LANG_DE][T_c_settings]));
    i18nSet(42);
    assert(i18nCurrent() == LANG_EN && !strcmp(T(T_c_settings), "Settings"));
    assert(!strcmp(TL(LANG_EN, (TextId)T_COUNT_), ""));

    // ---- placeholders ----
    std::string out;
    const char* args[2] = { "42", "7" };
    i18nFormatT(out, "vor {0} s, {1} Werte, {2} bleibt", args, 2);
    assert(out == "vor 42 s, 7 Werte, {2} bleibt");
    out.clear();
    i18nFormatT(out, TL(LANG_EN, T_c_ago_s), args, 1);
    assert(out == "42 s ago");

    // ---- parameter 57 ----
    assert(applyParam(PARAM_UI_LANG, 2) && gCfg.uiLang == 2);
    assert(!applyParam(PARAM_UI_LANG, 4) && !applyParam(PARAM_UI_LANG, 5) && !applyParam(PARAM_UI_LANG, 7) && !applyParam(PARAM_UI_LANG, -1) && gCfg.uiLang == 2);
    assert(applyParam(PARAM_UI_LANG, 6) && gCfg.uiLang == 6);
    assert(applyParam(PARAM_UI_LANG, 0) && gCfg.uiLang == UI_LANG_AUTO);
    return 0;
}
