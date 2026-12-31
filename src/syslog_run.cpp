// Remote syslog, device side: see syslog_run.h.
#include "syslog_run.h"
#include "syslog_fmt.h"
#include "api_info.h"      // deviceHostname()
#include "dns_resolve.h"
#include "globals.h"
#include "serial_log.h"
#include "time_sync.h"     // epochNow()
#include <WiFi.h>
#include <WiFiUdp.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {
constexpr uint32_t RESOLVE_RETRY_MS   = 30000;    // no address yet: try again
constexpr uint32_t RESOLVE_REFRESH_MS = 600000;   // known address: look again (DHCP, a moved server)
constexpr size_t   MSG_MAX            = SYSLOG_LINE_MAX + 96;

// Under dbgSerial.mutex(): the queue, the line cutter. The buffers live in the PSRAM (allocated with the first server set).
uint8_t*    queueBuf = nullptr;
SyslogQueue queue(nullptr, 0);
SyslogLines lines;
std::atomic<bool> feedOn{false};      // syslogFeed() queues lines
std::atomic<bool> reconf{false};      // the task re-reads gCfg.syslogHost
TaskHandle_t task = nullptr;
SyslogStatus st;                      // written by the task, read by the web task (a snapshot, no lock: counters)

void emitLine(const char* text, size_t len, void*)
{
    int64_t t = 0;
    epochNow(t);   // stays 0 while the clock is not valid: "-" in the message
    queue.push(text, len, t);
}

void syslogTask(void*)
{
    char host[65] = "", name[40] = "";
    uint16_t port = SYSLOG_DEFAULT_PORT;
    bool valid = false, ipValid = false;
    IPAddress ip;
    uint32_t resolvedMs = 0, triedMs = 0;
    WiFiUDP udp;
    char* line = (char*)heap_caps_malloc(SYSLOG_LINE_MAX + 1 + MSG_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!line) line = (char*)malloc(SYSLOG_LINE_MAX + 1 + MSG_MAX);
    char* msg = line + SYSLOG_LINE_MAX + 1;
    for (;;) {
        if (reconf.exchange(false)) {
            char cfg[sizeof(gCfg.syslogHost)];
            strlcpy(cfg, (const char*)gCfg.syslogHost, sizeof(cfg));   // written before syslogReconfigure() was called
            valid = syslogParseTarget(cfg, host, sizeof(host), port);
            ipValid = false;
            triedMs = 0;
            st.on = valid;
            st.resolved = false;
            st.ip[0] = '\0';
            deviceHostname(name, sizeof(name));
            if (!valid) {
                xSemaphoreTake(dbgSerial.mutex(), portMAX_DELAY);
                queue.clear();
                xSemaphoreGive(dbgSerial.mutex());
            }
        }
        if (!valid || !line || WiFi.status() != WL_CONNECTED) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        const uint32_t now = millis();
        if ((!ipValid && (!triedMs || now - triedMs >= RESOLVE_RETRY_MS)) || (ipValid && now - resolvedMs >= RESOLVE_REFRESH_MS)) {
            triedMs = now;
            IPAddress a;
            if (dnsResolve(host, a)) {
                if (!ipValid || a != ip) dbgSerial.printf("Syslog: sending to %s (%s) port %u\n", host, a.toString().c_str(), port);
                ip = a;
                ipValid = true;
                resolvedMs = now;
                strlcpy(st.ip, a.toString().c_str(), sizeof(st.ip));
            } else if (!ipValid) {
                dbgSerial.printf("Syslog: server name %s not found - check the name, or enter its IP address; trying again in 30 s\n", host);
            }   // known address: keep it until a lookup works again
            st.resolved = ipValid;
        }
        if (!ipValid) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        int sentNow = 0;
        for (; sentNow < 16; sentNow++) {   // a burst, then a short pause for the others
            size_t len = 0;
            int64_t t = 0;
            xSemaphoreTake(dbgSerial.mutex(), portMAX_DELAY);
            const bool got = queue.pop(line, SYSLOG_LINE_MAX + 1, len, t);
            st.dropped = queue.dropped();
            xSemaphoreGive(dbgSerial.mutex());
            if (!got) break;
            const size_t n = syslogFormat(msg, MSG_MAX, t, name, line, len);
            if (udp.beginPacket(ip, port) && udp.write((const uint8_t*)msg, n) == n && udp.endPacket()) {
                st.sent++;
                st.lastSendMs = millis();
            } else {
                st.failed++;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(sentNow ? 10 : 200));
    }
}
} // namespace

void syslogFeed(const uint8_t* p, size_t n)
{
    if (!feedOn.load(std::memory_order_relaxed) || !queueBuf) return;
    lines.feed(p, n, emitLine, nullptr);
}

void syslogReconfigure(bool logSoFar)
{
    char host[65];
    uint16_t port;
    const bool on = syslogParseTarget((const char*)gCfg.syslogHost, host, sizeof(host), port);
    if (on && !queueBuf) {
        uint8_t* b = (uint8_t*)heap_caps_malloc(SYSLOG_QUEUE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (b) {
            xSemaphoreTake(dbgSerial.mutex(), portMAX_DELAY);
            queueBuf = b;
            queue = SyslogQueue(b, SYSLOG_QUEUE_BYTES);
            xSemaphoreGive(dbgSerial.mutex());
        }
    }
    if (on && queueBuf && logSoFar) {   // the start of the log, before the settings were loaded
        constexpr size_t SO_FAR = 8192;
        char* tmp = (char*)heap_caps_malloc(SO_FAR, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (tmp) {
            const size_t n = dbgSerial.snapshot(tmp, SO_FAR);   // the newest 8 KB, oldest first
            xSemaphoreTake(dbgSerial.mutex(), portMAX_DELAY);
            lines.feed((const uint8_t*)tmp, n, emitLine, nullptr);
            xSemaphoreGive(dbgSerial.mutex());
            free(tmp);
        }
    }
    feedOn = on && queueBuf;
    reconf = true;
    if (on && !task) xTaskCreatePinnedToCore(syslogTask, "syslog", 4096, nullptr, 1, &task, 0);
    if (on && !queueBuf) dbgSerial.println("Syslog: no PSRAM for the 16-KB queue - not sent");
}

SyslogStatus syslogStatus() { return st; }
