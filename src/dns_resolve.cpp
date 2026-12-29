// dnsResolve() of dns_resolve.h: lwIP's asynchronous dns_gethostbyname() and a bounded wait. Device only.
//
// A lookup that is given up may still be answered later (lwIP keeps retrying): its callback must neither touch a waiter
// that has left nor wake the next one by mistake. So the slots live for good, the callback argument carries the slot and
// a generation, and a given-up lookup moves the generation on (under the slot's spinlock, like the callback's check). A
// stale wake-up that still slips through (the callback matched, then the waiter timed out) is harmless: a waiter only
// trusts `done` of its own generation and otherwise waits on for the rest of its time.
#include "dns_resolve.h"
#include <Arduino.h>
#include <atomic>
#include <lwip/dns.h>
#include <lwip/tcpip.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {
struct Slot {
    SemaphoreHandle_t sem = nullptr;
    portMUX_TYPE      mux = portMUX_INITIALIZER_UNLOCKED;
    std::atomic<bool> busy{ false };
    uint32_t gen = 0;     // under mux
    bool     done = false;
    uint32_t ip = 0;      // IPv4, network order; 0 = not found
};
constexpr int SLOTS = 4;   // upload task, loop task (MQTT), web task (connection test) at the same time, one spare
Slot slots[SLOTS];
constexpr uint32_t IDX_BITS = 2;
constexpr uint32_t GEN_MASK = 0xFFFFFFFFu >> IDX_BITS;   // the generation shares the callback argument with the slot index
static_assert((1 << IDX_BITS) >= SLOTS, "the callback argument carries the slot index in IDX_BITS");

void onFound(const char*, const ip_addr_t* addr, void* arg)   // lwIP thread
{
    const uint32_t a = (uint32_t)(uintptr_t)arg;
    Slot& s = slots[a & ((1u << IDX_BITS) - 1)];
    bool mine;
    portENTER_CRITICAL(&s.mux);
    mine = s.gen == (a >> IDX_BITS);
    if (mine) {
        s.ip = (addr && IP_IS_V4(addr)) ? ip4_addr_get_u32(ip_2_ip4(addr)) : 0;
        s.done = true;
    }
    portEXIT_CRITICAL(&s.mux);
    if (mine && s.sem) xSemaphoreGive(s.sem);
}

Slot* acquire(int& idx)
{
    static const bool made = [] { for (Slot& s : slots) s.sem = xSemaphoreCreateBinary(); return true; }();   // once, thread-safe
    (void)made;
    for (idx = 0; idx < SLOTS; idx++) {
        bool exp = false;
        if (slots[idx].sem && slots[idx].busy.compare_exchange_strong(exp, true)) return &slots[idx];
    }
    return nullptr;
}}

bool dnsResolve(const char* host, IPAddress& out, uint32_t timeoutMs)
{
    if (!host || !host[0]) return false;
    if (out.fromString(host)) return true;   // an address literal
    int idx = 0;
    Slot* s = acquire(idx);
    if (!s) return false;
    xSemaphoreTake(s->sem, 0);   // a stale wake-up of an earlier lookup in this slot
    uint32_t gen;
    portENTER_CRITICAL(&s->mux);
    gen = s->gen = (s->gen + 1) & GEN_MASK;
    s->done = false;
    s->ip = 0;
    portEXIT_CRITICAL(&s->mux);
    void* arg = (void*)(uintptr_t)((gen << IDX_BITS) | (uint32_t)idx);

    ip_addr_t addr;
    // the raw lwIP API outside the lwIP thread: only with the core lock (IDF 5 builds with CONFIG_LWIP_TCPIP_CORE_LOCKING)
#if CONFIG_LWIP_TCPIP_CORE_LOCKING
    LOCK_TCPIP_CORE();
#endif
    const err_t err = dns_gethostbyname(host, &addr, onFound, arg);
#if CONFIG_LWIP_TCPIP_CORE_LOCKING
    UNLOCK_TCPIP_CORE();
#endif
    uint32_t ip = 0;
    bool ok = false;
    if (err == ERR_OK) {   // from the cache
        ip = IP_IS_V4(&addr) ? ip4_addr_get_u32(ip_2_ip4(&addr)) : 0;
        ok = ip != 0;
    } else if (err == ERR_INPROGRESS) {
        const uint32_t t0 = millis();
        for (;;) {
            const uint32_t used = millis() - t0;
            if (used >= timeoutMs) break;
            xSemaphoreTake(s->sem, pdMS_TO_TICKS(timeoutMs - used));
            bool done;
            portENTER_CRITICAL(&s->mux);
            done = s->done;
            ip = s->ip;
            portEXIT_CRITICAL(&s->mux);
            if (done) { ok = ip != 0; break; }
        }
    }
    portENTER_CRITICAL(&s->mux);
    s->gen = (s->gen + 1) & GEN_MASK;   // a late answer to this lookup is ignored from now on
    portEXIT_CRITICAL(&s->mux);
    s->busy.store(false);
    if (ok) out = IPAddress(ip);
    return ok;
}
