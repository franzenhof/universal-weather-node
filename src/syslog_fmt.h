#pragma once
// Remote syslog (RFC 5424 over UDP): the pure parts, host-tested in test/firmware_syslog.cpp.
//
// Every line of the device log (serial_log.h) is also queued for a syslog server when one is set
// (Settings -> System -> Diagnostics, gCfg.syslogHost). The log side only copies bytes into the queue
// (SyslogQueue, under the log's own mutex, never waits for the network); a small task (syslog_run.cpp)
// takes the lines out and sends one UDP datagram each. Lost datagrams stay lost, as usual with syslog.
#include <stddef.h>
#include <stdint.h>

constexpr uint16_t SYSLOG_DEFAULT_PORT = 514;
constexpr size_t   SYSLOG_LINE_MAX     = 400;     // longer log lines go out in pieces
constexpr size_t   SYSLOG_QUEUE_BYTES  = 16384;   // in the PSRAM; about 200 lines of the boot log

// "host" or "host:port" (port 1-65535; default 514). Host: letters, digits, '.', '-', '_' (no IPv6 literal).
// false = empty or invalid (host and port then undefined).
bool syslogParseTarget(const char* s, char* host, size_t hostLen, uint16_t& port);

// One RFC 5424 message: "<14>1 2026-12-30T12:00:00Z host uwn - - - text" (facility user, severity
// informational; "-" as the time while the clock is not valid: epochSec <= 0). The text is taken as
// it is; control characters become spaces. Returns the length (out is NUL-terminated, cut to cap).
size_t syslogFormat(char* out, size_t cap, int64_t epochSec, const char* host, const char* text, size_t textLen);

// The lines waiting to be sent: a byte ring of [length 2 bytes][epoch 8 bytes][text]. A line that
// does not fit is dropped and counted (the newest go, the queued older ones stay: the boot log and
// what led up to a problem are worth more than the flood after it).
class SyslogQueue {
public:
    SyslogQueue(uint8_t* buf, size_t cap) : buf_(buf), cap_(cap) {}
    bool   push(const char* text, size_t len, int64_t epochSec);
    // false = empty. out gets the text NUL-terminated (cut to outCap - 1).
    bool   pop(char* out, size_t outCap, size_t& len, int64_t& epochSec);
    size_t used() const { return used_; }
    uint32_t dropped() const { return dropped_; }
    void   clear() { head_ = tail_ = used_ = 0; }
private:
    void put(const void* p, size_t n);
    void get(void* p, size_t n);
    uint8_t* buf_;
    size_t   cap_, head_ = 0, tail_ = 0, used_ = 0;
    uint32_t dropped_ = 0;
};

// Cuts the byte stream of the log into lines: feed() collects up to '\n' ('\r' dropped), emits each
// non-empty line through the callback; a line longer than SYSLOG_LINE_MAX goes out in pieces.
class SyslogLines {
public:
    using Emit = void (*)(const char* text, size_t len, void* ctx);
    void feed(const uint8_t* p, size_t n, Emit emit, void* ctx);
private:
    char   line_[SYSLOG_LINE_MAX];
    size_t len_ = 0;
};
