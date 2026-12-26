// Golden requests of every weather network (src/wx_requests.cpp, 4c-2/26): for two scenarios (A: everything measured, B: a sparse
// station) the URL / body / packet each network gets, byte for byte, in test/fixtures/wx_requests/<set>.txt. Captured from the
// builders as they were in wx_upload.cpp before the fields moved onto value references (4c-2 session D); the default mapping must
// leave them identical (firmware_wxfields.cpp). UPDATE_GOLDEN=1 rewrites the files (a deliberate change of a request only).
#include "wx_golden.h"
#include <cstdio>
#include <fstream>
#include <sstream>

static void check(const char* name, const std::string& got)
{
    const std::string path = std::string("test/fixtures/wx_requests/") + name + ".txt";
    if (getenv("UPDATE_GOLDEN")) { std::ofstream(path) << got; return; }
    std::ifstream f(path);
    assert(f && "missing fixture: run with UPDATE_GOLDEN=1");
    std::stringstream ss; ss << f.rdbuf();
    if (ss.str() != got) { fprintf(stderr, "fixture %s differs\n--- expected\n%s--- got\n%s", name, ss.str().c_str(), got.c_str()); abort(); }
}

int main()
{
    for (int sc = 0; sc < 2; sc++) {
        WxScenario s;
        if (sc == 0) wxScenarioA(s); else wxScenarioB(s);
        const WxClock clock = wxGoldenClock();   // s.e keeps a pointer into it
        wxEcowittFixed(s.e, clock);
        wxEcowittFrom(s.e, s.r, s.x);
        std::string out;
        const int order[] = { OFT_AWEKAS, OFT_WU, OFT_WNETPRO, OFT_WCLOUD, OFT_WINDY, OFT_OSEM, OFT_WOW, OFT_CWOP, OFT_ECOWITT1, OFT_HWA };   // the fixture's order
        for (int t : order) out += wxRequestLine(t, s.r, s.c, s.x, s.rain24h, s.e) + "\n";
        check(s.name, out);
    }
    puts("wx requests ok");
    return 0;
}
