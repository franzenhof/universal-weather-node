// SeqBox (src/seqlock.h): read / write, a reader during an open write gives up after the bound, two threads never see a torn value.
#include "seqlock.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

struct Big { uint32_t a, b, c, d; double e; char s[16]; };

int main()
{
    SeqBox<Big> box;
    memset(static_cast<void*>(&box), 0, sizeof box);
    Big out;
    uint32_t ver = 99;
    assert(box.read(out, &ver) && ver == 0 && out.a == 0);   // never written: version 0
    {
        SeqBox<Big>::Write w(box);
        w->a = 1; w->b = 2; w->c = 3; w->d = 4; w->e = 5.5; strcpy(w->s, "hello");
    }
    assert(box.read(out, &ver) && ver == 2 && out.a == 1 && out.e == 5.5 && !strcmp(out.s, "hello"));
    assert(box.peek().d == 4);

    {   // a reader during an open write retries and fails after the bound
        SeqBox<Big>::Write w(box);
        w->a = 7;
        Big x;
        assert(!box.read(x));
    }
    assert(box.read(out, &ver) && ver == 4 && out.a == 7);

    // two threads hammering: every copy is consistent (all four words equal)
    { SeqBox<Big>::Write w(box); w->a = w->b = w->c = w->d = 0; w->e = 0; }   // consistent start
    std::atomic<bool> stop(false);
    std::thread writer([&] {
        for (uint32_t i = 1; !stop; i++) {
            { SeqBox<Big>::Write w(box); w->a = w->b = w->c = w->d = i; w->e = i; }
            std::this_thread::yield();
        }
    });
    long good = 0, gaveUp = 0;
    while (good < 5000 && gaveUp < 50000000L) {
        Big x;
        if (!box.read(x)) { gaveUp++; continue; }
        assert(x.a == x.b && x.b == x.c && x.c == x.d && x.e == (double)x.a);
        good++;
    }
    stop = true;
    writer.join();
    assert(good == 5000);
    printf("seqlock: %ld consistent reads, %ld gave up\n", good, gaveUp);
    printf("Firmware seqlock regressions passed.\n");
    return 0;
}
