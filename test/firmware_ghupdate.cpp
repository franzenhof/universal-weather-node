// "Install now" from a GitHub release (src/gh_update.h): which update URLs
// qualify, the digest parser, the fixed asset URL and the notes-link filter;
// the update check's choice of the offered version (beta channel).
#include "../src/gh_update.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

// The update check's loop over a releases list: the tag it offers ("" = none).
struct Rel { const char* tag; bool pre; };
static const char* pick(std::initializer_list<Rel> list, const char* current, bool beta)
{
    static char best[24];
    best[0] = '\0';
    for (const Rel& r : list)
        if (updatePickBetter(r.tag, r.pre, current, best, beta)) snprintf(best, sizeof(best), "%s", r.tag);
    return best;
}
static bool picks(std::initializer_list<Rel> list, const char* current, bool beta, const char* expect)
{
    const char* got = pick(list, current, beta);
    if (strcmp(got, expect)) printf("pick: got '%s', expected '%s' (current %s, beta %d)\n", got, expect, current, beta);
    return !strcmp(got, expect);
}

static bool repo(const char* url, const char* expect)
{
    char r[GH_REPO_LEN];
    const bool ok = ghRepoFromUpdateUrl(url, r, sizeof(r));
    if (!expect) return !ok;
    return ok && !strcmp(r, expect);
}

int main()
{
    // ---- GitHub releases list URLs only ----
    assert(repo("https://api.github.com/repos/franzenhof/universal-weather-node/releases", "franzenhof/universal-weather-node"));
    assert(repo("https://api.github.com/repos/a/b/releases/", "a/b"));
    assert(repo("https://api.github.com/repos/a.b_c/d-e.f/releases?per_page=5", "a.b_c/d-e.f"));
    assert(repo("https://api.github.com/repos/a/b/releases/latest", nullptr));
    assert(repo("https://api.github.com/repos/a/b/tags", nullptr));
    assert(repo("https://api.github.com/repos/a/releases", nullptr));
    assert(repo("https://api.github.com/repos//b/releases", nullptr));
    assert(repo("https://api.github.com/repos/../b/releases", nullptr));
    assert(repo("https://api.github.com/repos/a/../releases", nullptr));
    assert(repo("https://api.github.com/repos/a%2f/b/releases", nullptr));
    assert(repo("http://api.github.com/repos/a/b/releases", nullptr));
    assert(repo("https://api.github.com.evil.example/repos/a/b/releases", nullptr));
    assert(repo("https://git.example.org/api/v1/repos/a/b/releases", nullptr));   // Gitea: manual
    assert(repo(nullptr, nullptr));
    {   // too long for the buffer
        char r[4];
        assert(!ghRepoFromUpdateUrl("https://api.github.com/repos/ab/cd/releases", r, sizeof(r)));
    }

    // ---- digest ----
    uint8_t h[32];
    assert(ghParseSha256("sha256:88504c13fea3d26e93d00b608c665d9e4cead161b95f00af4022ee216c5edbbf", h));
    assert(h[0] == 0x88 && h[1] == 0x50 && h[31] == 0xbf);
    assert(ghParseSha256("sha256:88504C13FEA3D26E93D00B608C665D9E4CEAD161B95F00AF4022EE216C5EDBBF", h) && h[2] == 0x4c);
    assert(!ghParseSha256("sha1:88504c13fea3d26e93d00b608c665d9e4cead161b95f00af4022ee216c5edbbf", h));
    assert(!ghParseSha256("sha256:88504c13fea3d26e93d00b608c665d9e4cead161b95f00af4022ee216c5edbb", h));    // 63
    assert(!ghParseSha256("sha256:88504c13fea3d26e93d00b608c665d9e4cead161b95f00af4022ee216c5edbbf0", h));  // 65
    assert(!ghParseSha256("sha256:g8504c13fea3d26e93d00b608c665d9e4cead161b95f00af4022ee216c5edbbf", h));
    assert(!ghParseSha256(nullptr, h));

    // ---- asset name / URL ----
    char b[200];
    assert(ghAssetName("4.0.10", b, sizeof(b)) && !strcmp(b, "universal-weather-node-4.0.10.bin"));
    assert(ghAssetUrl("franzenhof/universal-weather-node", "4.0.10", b, sizeof(b)) &&
           !strcmp(b, "https://github.com/franzenhof/universal-weather-node/releases/download/4.0.10/universal-weather-node-4.0.10.bin"));
    assert(!ghAssetUrl("a/b", "1.0", b, 20));

    // ---- release notes link ----
    assert(ghNotesUrlOk("https://github.com/franzenhof/universal-weather-node/releases/tag/4.0.10"));
    assert(!ghNotesUrlOk("http://github.com/x"));
    assert(!ghNotesUrlOk("javascript:alert(1)"));
    assert(!ghNotesUrlOk("https://x/\"onmouseover=1"));
    assert(!ghNotesUrlOk("https://x/<script>"));
    assert(!ghNotesUrlOk("https://x/a b"));
    assert(!ghNotesUrlOk(nullptr));
    // the check contacts the server only when switched on, or on a click; always needs a URL and a clock
    assert(updateCheckWanted(true, false, true, true) && updateCheckWanted(false, true, true, true));
    assert(!updateCheckWanted(false, false, true, true));   // off: never automatic
    // next automatic check: a day after a usable answer, an hour after a failed or cut-off one (GitHub #20)
    assert(updateNextCheckMs(true) == 24UL * 3600000UL && updateNextCheckMs(false) == 3600000UL);
    assert(!updateCheckWanted(true, false, false, true) && !updateCheckWanted(false, true, true, false));

    // ---- beta channel: which release the update check offers ----
    // a stable user never gets a test version: neither one marked pre-release nor one with a suffix
    assert(picks({ { "4.2.4-beta.1", true }, { "4.2.4-beta.2", false }, { "4.2.3", false } }, "4.2.3", false, ""));
    assert(picks({ { "4.2.5", true }, { "4.2.4", false } }, "4.2.3", false, "4.2.4"));   // marked pre-release, even without suffix
    // a beta user gets beta.2 over beta.1, the release over its betas, and 4.2.5 over 4.2.4-beta.3
    assert(picks({ { "4.2.4-beta.1", true }, { "4.2.4-beta.2", true } }, "4.2.3", true, "4.2.4-beta.2"));
    assert(picks({ { "4.2.4-beta.2", true }, { "4.2.4", false }, { "4.2.4-beta.1", true } }, "4.2.3", true, "4.2.4"));
    assert(picks({ { "4.2.4-beta.3", true }, { "4.2.5", false } }, "4.2.3", true, "4.2.5"));
    // a tag that is no version is never offered, with or without beta
    assert(picks({ { "test-424-1", true } }, "4.2.3", true, ""));
    assert(picks({ { "test-424-1", false } }, "4.2.3", false, ""));
    assert(picks({ { "test-424-1", true }, { "4.2.4", false } }, "4.2.3", true, "4.2.4"));
    // a node on a test version: the release with beta off as well; nothing older or equal
    assert(picks({ { "4.2.4", false }, { "4.2.4-beta.2", true } }, "4.2.4-beta.1", false, "4.2.4"));
    assert(picks({ { "4.2.4-beta.2", true } }, "4.2.4-beta.1", false, ""));
    assert(picks({ { "4.2.4-beta.1", true }, { "4.2.3", false } }, "4.2.4-beta.1", true, ""));
    assert(versionIsPreRelease("4.2.4-beta.1") && !versionIsPreRelease("4.2.4") && !versionIsPreRelease("test-424-1"));
    puts("ghupdate ok");
    return 0;
}
