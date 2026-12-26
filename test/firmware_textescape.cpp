// The shared text escaping (src/text_escape.h): JSON string content, URL components, the number format of /metrics and InfluxDB.
#include "text_escape.h"
#include <cassert>
#include <cmath>
#include <cstdio>

static std::string json(const char* s) { std::string o; jsonEscapeAppend(o, s); return o; }
static std::string url(const char* s) { std::string o; urlEncodeAppend(o, s); return o; }
static std::string num(double v, const char* nf = "NaN") { std::string o; numberAppend(o, v, nf); return o; }

int main()
{
    // JSON: quote, backslash, newline short, other control characters \u00xx, '<' as \u003c, UTF-8 untouched
    assert(json("plain text 123") == "plain text 123");
    assert(json("a\"b\\c") == "a\\\"b\\\\c");
    assert(json("l1\nl2") == "l1\\nl2");
    assert(json("t\tx\x01y") == "t\\u0009x\\u0001y");
    assert(json("<b>") == "\\u003cb>");
    assert(json("Gr\xC3\xBC\xC3\x9F" "e") == "Gr\xC3\xBC\xC3\x9F" "e");
    assert(json("") == "" && json(nullptr) == "");
    {   // appends to what is there
        std::string o = "x=";
        jsonEscapeAppend(o, "\"");
        assert(o == "x=\\\"");
    }

    // URL: unreserved stay, everything else (space, reserved, UTF-8 bytes) upper-case %XX
    assert(url("AZaz09-._~") == "AZaz09-._~");
    assert(url("a b") == "a%20b");
    assert(url("a+b&c=d/e?f#g:h@i") == "a%2Bb%26c%3Dd%2Fe%3Ff%23g%3Ah%40i");
    assert(url("100%") == "100%25");
    assert(url("\xC3\xBC") == "%C3%BC");
    assert(url("\n\x7F") == "%0A%7F");
    assert(url("") == "" && url(nullptr) == "");

    // per-character forms (the buffer writers)
    char b[8];
    assert(jsonEscapeChar('"', b) == 2 && std::string(b) == "\\\"");
    assert(jsonEscapeChar('<', b) == 6 && std::string(b) == "\\u003c");
    assert(jsonEscapeChar('x', b) == 1 && std::string(b) == "x");
    assert(urlEncodeChar(' ', b) == 3 && std::string(b) == "%20");
    assert(urlEncodeChar('~', b) == 1 && std::string(b) == "~");

    // numbers: whole without decimals, else 3 decimals; non-finite -> the caller's text
    assert(num(5) == "5" && num(-3) == "-3" && num(0) == "0");
    assert(num(12.5) == "12.500" && num(0.0004) == "0.000");
    assert(num(NAN) == "NaN" && num(INFINITY) == "NaN" && num(-INFINITY, "") == "");
    { std::string o; assert(numberAppend(o, 1.5, "NaN") && !numberAppend(o, NAN, "NaN")); }

    puts("ok");
    return 0;
}
