#include "syslog_fmt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool syslogParseTarget(const char* s, char* host, size_t hostLen, uint16_t& port)
{
    if (!s || !*s || hostLen < 2) return false;
    const char* colon = strchr(s, ':');
    const size_t n = colon ? (size_t)(colon - s) : strlen(s);
    if (n == 0 || n >= hostLen) return false;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    port = SYSLOG_DEFAULT_PORT;
    if (colon) {
        const char* p = colon + 1;
        if (!*p || strlen(p) > 5) return false;
        long v = 0;
        for (; *p; p++) {
            if (*p < '0' || *p > '9') return false;
            v = v * 10 + (*p - '0');
        }
        if (v < 1 || v > 65535) return false;
        port = (uint16_t)v;
    }
    memcpy(host, s, n);
    host[n] = '\0';
    return true;
}

size_t syslogFormat(char* out, size_t cap, int64_t epochSec, const char* host, const char* text, size_t textLen)
{
    if (!cap) return 0;
    char ts[24] = "-";
    if (epochSec > 0) {
        const time_t t = (time_t)epochSec;
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tm);
    }
    int n = snprintf(out, cap, "<14>1 %s %s uwn - - - ", ts, (host && *host) ? host : "-");
    if (n < 0) { out[0] = '\0'; return 0; }
    size_t len = (size_t)n < cap ? (size_t)n : cap - 1;
    for (size_t i = 0; i < textLen && len + 1 < cap; i++) {
        const unsigned char c = (unsigned char)text[i];
        out[len++] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
    }
    out[len] = '\0';
    return len;
}

void SyslogQueue::put(const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { buf_[head_] = b[i]; head_ = (head_ + 1) % cap_; }
    used_ += n;
}

void SyslogQueue::get(void* p, size_t n)
{
    uint8_t* b = (uint8_t*)p;
    for (size_t i = 0; i < n; i++) { if (b) b[i] = buf_[tail_]; tail_ = (tail_ + 1) % cap_; }
    used_ -= n;
}

bool SyslogQueue::push(const char* text, size_t len, int64_t epochSec)
{
    if (len > 0xffff) len = 0xffff;
    const size_t need = 2 + 8 + len;
    if (!buf_ || need > cap_ - used_) { dropped_++; return false; }
    const uint16_t l = (uint16_t)len;
    put(&l, 2);
    put(&epochSec, 8);
    put(text, len);
    return true;
}

bool SyslogQueue::pop(char* out, size_t outCap, size_t& len, int64_t& epochSec)
{
    if (used_ < 10 || !outCap) return false;
    uint16_t l;
    get(&l, 2);
    get(&epochSec, 8);
    const size_t keep = l < outCap - 1 ? l : outCap - 1;
    get(out, keep);
    get(nullptr, l - keep);
    out[keep] = '\0';
    len = keep;
    return true;
}

void SyslogLines::feed(const uint8_t* p, size_t n, Emit emit, void* ctx)
{
    for (size_t i = 0; i < n; i++) {
        const char c = (char)p[i];
        if (c == '\r') continue;
        if (c == '\n') {
            if (len_) emit(line_, len_, ctx);
            len_ = 0;
            continue;
        }
        line_[len_++] = c;
        if (len_ == SYSLOG_LINE_MAX) { emit(line_, len_, ctx); len_ = 0; }
    }
}
