#pragma once
// One place for the text escaping every output needs (JSON strings, URL components, the numbers of /metrics and InfluxDB).
// The per-character functions serve the callers that write into a fixed buffer and must not cut an escape sequence in half
// (they stop when the piece does not fit); the *Append functions serve std::string sinks.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>

// The JSON escape of one byte, written to b (NUL-terminated, at most 6 characters + NUL); returns its length. Quote, backslash,
// control characters (\n short, the rest \u00XX) and '<' (\u003c: a value can never close a <script> block or open a tag) are
// escaped; every other byte, UTF-8 included, passes unchanged.
inline size_t jsonEscapeChar(unsigned char c, char b[8])
{
    if (c == '"' || c == '\\') { b[0] = '\\'; b[1] = (char)c; b[2] = '\0'; return 2; }
    if (c == '\n') { memcpy(b, "\\n", 3); return 2; }
    if (c < 0x20 || c == '<') return (size_t)snprintf(b, 8, "\\u%04x", c);
    b[0] = (char)c; b[1] = '\0';
    return 1;
}

// The URL percent-encoding of one byte (RFC 3986: unreserved A-Za-z0-9-._~ stay, everything else, space included, is %XX in
// upper case); returns the length.
inline size_t urlEncodeChar(unsigned char c, char b[4])
{
    static const char hex[] = "0123456789ABCDEF";
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.' || c == '~') {
        b[0] = (char)c; b[1] = '\0';
        return 1;
    }
    b[0] = '%'; b[1] = hex[c >> 4]; b[2] = hex[c & 15]; b[3] = '\0';
    return 3;
}

// The JSON string content (no quotes) / URL component of s appended to out; null = empty.
inline void jsonEscapeAppend(std::string& out, const char* s)
{
    for (; s && *s; s++) { char b[8]; out.append(b, jsonEscapeChar((unsigned char)*s, b)); }
}
inline void urlEncodeAppend(std::string& out, const char* s)
{
    for (; s && *s; s++) { char b[4]; out.append(b, urlEncodeChar((unsigned char)*s, b)); }
}

// A number for a text output: integers without a decimal point, otherwise three decimals. A NaN / infinity writes nonFinite
// instead (Prometheus: "NaN"; InfluxDB line protocol has no such value, its caller leaves the field out before). Returns false
// when it wrote nonFinite.
inline bool numberAppend(std::string& out, double v, const char* nonFinite)
{
    if (!isfinite(v)) { out += nonFinite; return false; }
    char b[32];
    if (v == (double)(long long)v && fabs(v) < 1e15) snprintf(b, sizeof b, "%lld", (long long)v);
    else snprintf(b, sizeof b, "%.3f", v);
    out += b;
    return true;
}
