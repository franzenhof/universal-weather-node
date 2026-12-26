// The overall deadline of one HTTP request: 20 s to a complete reply; streamed replies 20 s to the start, 60 s in all.
#include "http_deadline.h"
#include <cassert>
#include <cstdio>

int main()
{
    // normal request: nothing before 20 s, then abort; "started" makes no difference
    HttpDeadlineStep s = httpDeadlineStep(false, false, 0);
    assert(!s.abort && s.checkInMs == 20000);
    s = httpDeadlineStep(false, true, 5000);
    assert(!s.abort && s.checkInMs == 15000);
    assert(!httpDeadlineStep(false, false, 19999).abort);
    assert(httpDeadlineStep(false, false, 20000).abort);
    assert(httpDeadlineStep(false, true, 45000).abort);
    // streamed, no reply start: 20 s
    s = httpDeadlineStep(true, false, 0);
    assert(!s.abort && s.checkInMs == 20000);
    assert(httpDeadlineStep(true, false, 20000).abort);
    // streamed, reply started: runs on to 60 s, checked again at the end
    s = httpDeadlineStep(true, true, 20000);
    assert(!s.abort && s.checkInMs == 40000);
    s = httpDeadlineStep(true, true, 59999);
    assert(!s.abort && s.checkInMs == 1);
    assert(httpDeadlineStep(true, true, 60000).abort);
    assert(httpDeadlineStep(true, true, 120000).abort);
    // streamed, the reply starts only after the first look (at 20 s it had not: aborted; at 19 s check it had)
    assert(!httpDeadlineStep(true, true, 19000).abort);
    puts("http deadline ok");
    return 0;
}
