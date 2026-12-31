#pragma once
// Remote syslog, the device side (syslog_fmt.h for the format and the queue).
//
// syslogFeed() is called by the device log (serial_log.cpp) with every write, under the log's mutex:
// it only cuts the bytes into lines and queues them (no network, no other lock, no log line of its
// own). A task of its own (started when a server is set, never stopped: 4 KB stack) takes the lines
// out under the same mutex, a few at a time, and sends them over UDP outside it. The server's name is
// looked up with the 5-s limit (dns_resolve.h) when it changes, after a failure (every 30 s) and every
// 10 minutes; while there is no Wi-Fi or no address the lines wait in the queue (16 KB), which keeps
// the boot log until the network is up.
#include <stddef.h>
#include <stdint.h>

void syslogFeed(const uint8_t* p, size_t n);
// After the settings changed gCfg.syslogHost (web task, after the write): the task takes the new
// target on its next pass; starts the task on the first server set. setup() calls it right after
// loading the settings with logSoFar: the lines logged before (start banner, reset reason) are queued
// too, stamped with the time of that moment ("-" while the clock is not set; after a software
// restart the clock usually runs on).
void syslogReconfigure(bool logSoFar = false);

struct SyslogStatus {
    bool     on = false;         // a valid server is set
    bool     resolved = false;   // its address is known
    uint32_t sent = 0;           // datagrams handed to the network
    uint32_t failed = 0;         // sends refused by the network stack
    uint32_t dropped = 0;        // lines that found the queue full
    uint32_t lastSendMs = 0;     // millis() of the last datagram, 0 = none yet
    char     ip[16] = "";
};
SyslogStatus syslogStatus();
