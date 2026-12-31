// Remote syslog (src/syslog_fmt.cpp): target parsing, the RFC 5424 line, the queue when full, cutting
// the log stream into lines.
#include "syslog_fmt.h"
#include <cassert>
#include <cstring>
#include <string>
#include <vector>

static void collect(const char* t, size_t n, void* ctx) { static_cast<std::vector<std::string>*>(ctx)->push_back(std::string(t, n)); }

int main()
{
    char host[64];
    uint16_t port = 0;
    assert(syslogParseTarget("192.168.1.20", host, sizeof(host), port) && !strcmp(host, "192.168.1.20") && port == 514);
    assert(syslogParseTarget("nas.local:1514", host, sizeof(host), port) && !strcmp(host, "nas.local") && port == 1514);
    assert(!syslogParseTarget("", host, sizeof(host), port));
    assert(!syslogParseTarget("nas:0", host, sizeof(host), port));
    assert(!syslogParseTarget("nas:65536", host, sizeof(host), port));
    assert(!syslogParseTarget("nas:", host, sizeof(host), port));
    assert(!syslogParseTarget(":514", host, sizeof(host), port));
    assert(!syslogParseTarget("udp://nas", host, sizeof(host), port));
    assert(!syslogParseTarget("my nas", host, sizeof(host), port));
    char tiny[4];
    assert(!syslogParseTarget("longhost", tiny, sizeof(tiny), port));

    char out[128];
    size_t n = syslogFormat(out, sizeof(out), 1798617600, "uwn-test", "MQTT connected", 14);   // 2026-12-30 08:00:00 UTC
    assert(std::string(out) == "<14>1 2026-12-30T08:00:00Z uwn-test uwn - - - MQTT connected" && n == strlen(out));
    syslogFormat(out, sizeof(out), 0, "uwn-test", "boot\tline", 9);   // clock not set yet, a tab
    assert(std::string(out) == "<14>1 - uwn-test uwn - - - boot line");
    n = syslogFormat(out, 30, 0, "uwn-test", "a long line that does not fit", 29);
    assert(n == 29 && strlen(out) == 29);

    // queue: FIFO, a full queue drops the new line and counts it, room again after a pop
    uint8_t buf[64];
    SyslogQueue q(buf, sizeof(buf));
    assert(q.push("first", 5, 100) && q.push("second line", 11, 0));
    assert(!q.push("this one is far too long for what is left", 41, 1) && q.dropped() == 1);
    size_t len; int64_t ts;
    assert(q.pop(out, sizeof(out), len, ts) && std::string(out) == "first" && len == 5 && ts == 100);
    assert(q.push("third", 5, 7));   // wraps around the end of the ring
    assert(q.pop(out, sizeof(out), len, ts) && std::string(out) == "second line" && ts == 0);
    assert(q.pop(out, 4, len, ts) && std::string(out) == "thi" && len == 3 && ts == 7);   // cut to the caller's buffer
    assert(!q.pop(out, sizeof(out), len, ts) && q.used() == 0);

    // lines: CR LF and LF end a line, empty lines vanish, a split write is joined, an overlong line comes in pieces
    std::vector<std::string> lines;
    SyslogLines s;
    const char* a = "Boot 4.2.6\r\nWiFi: conn";
    s.feed((const uint8_t*)a, strlen(a), collect, &lines);
    assert(lines.size() == 1 && lines[0] == "Boot 4.2.6");
    s.feed((const uint8_t*)"ected\n\n\r\n", 9, collect, &lines);
    assert(lines.size() == 2 && lines[1] == "WiFi: connected");
    std::string big(SYSLOG_LINE_MAX + 10, 'x');
    big += "\n";
    s.feed((const uint8_t*)big.data(), big.size(), collect, &lines);
    assert(lines.size() == 4 && lines[2].size() == SYSLOG_LINE_MAX && lines[3].size() == 10);
    return 0;
}
