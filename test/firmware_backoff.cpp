// Backoff / due timer (src/backoff.h): steps, caps, explicit waits, reset, wrap.
#include "backoff.h"
#include <cassert>
#include <cstdio>

int main()
{
    // unarmed: due at once
    Backoff b(15000, 300000);
    assert(b.due(0) && b.delayMs == 0);

    // first failure: min, then doubling up to max
    b.fail(1000);
    assert(b.delayMs == 15000 && !b.due(1000 + 14999) && b.due(1000 + 15000));
    b.fail(20000);
    assert(b.delayMs == 30000 && !b.due(20000 + 29999) && b.due(20000 + 30000));
    for (int i = 0; i < 10; i++) b.fail(0);
    assert(b.delayMs == 300000);
    b.ok();
    assert(b.delayMs == 0 && b.due(0) && !b.armed);
    b.fail(0);
    assert(b.delayMs == 15000);

    // other factor / other first wait (alarms: 10 s after a memory wait, 15 s after a failure; InfluxDB: 30 s .. 10 min)
    Backoff a(15000, 300000);
    a.fail(0, 10000);
    assert(a.delayMs == 10000);
    a.fail(0, 10000);
    assert(a.delayMs == 20000);
    Backoff inf(30000, 600000);
    uint32_t want[] = { 30000, 60000, 120000, 240000, 480000, 600000, 600000 };
    for (uint32_t w : want) { inf.fail(0); assert(inf.delayMs == w); }
    Backoff tri(100, 1000, 3);
    tri.fail(0); tri.fail(0); assert(tri.delayMs == 300);
    tri.fail(0); tri.fail(0); assert(tri.delayMs == 1000);
    Backoff big(1, 0xFFFFFFF0u, 4);   // no 32-bit overflow
    for (int i = 0; i < 40; i++) big.fail(0);
    assert(big.delayMs == 0xFFFFFFF0u);

    // nextDelayMs() is what fail() will pick
    Backoff lora(60000, 3600000);
    assert(lora.nextDelayMs() == 60000);
    lora.fail(0);
    assert(lora.delayMs == 60000 && lora.nextDelayMs() == 120000);

    // retryIn: an explicit wait that keeps the failure steps
    Backoff r(15000, 300000);
    r.fail(0); r.fail(0);
    r.retryIn(5000, 10000);
    assert(r.delayMs == 30000 && !r.due(14999) && r.due(15000));
    r.release();
    assert(r.due(0) && r.delayMs == 30000);
    Backoff poll;                    // a plain due timer
    assert(poll.due(123));
    poll.retryIn(1000, 60000);
    assert(!poll.due(60999) && poll.due(61000));

    // millis() wrap
    Backoff w(15000, 300000);
    w.fail(0xFFFFF000u);
    assert(!w.due(0xFFFFF000u + 1000) && !w.due(0xFFFFFFFFu) && w.due(0xFFFFF000u + 15000));
    w.retryIn(0xFFFFFF00u, 1000);
    assert(!w.due(0xFFFFFF00u + 999) && w.due(0xFFFFFF00u + 1000));
    // armed with next == 0 is still armed (the old "0 = unarmed" convention broke here)
    Backoff z; z.retryIn(0xFFFFFF00u, 0x100);
    assert(z.nextMs == 0 && z.armed && !z.due(0xFFFFFFFFu) && z.armed && z.due(0));

    // a reached wait is cleared: after 24.8 days it must not read as a wait in the future again
    Backoff st(15000, 300000);
    st.fail(1000);
    assert(st.due(1000 + 15000) && !st.armed && st.delayMs == 15000);
    assert(st.due(1000 + 0x80000000u + 5));
    puts("backoff ok");
    return 0;
}
