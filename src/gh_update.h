#pragma once
// Firmware install straight from a GitHub release ("Install now", Settings ->
// System -> Firmware update). Only for an update URL of the form
// https://api.github.com/repos/<owner>/<repo>/releases (the update check's
// GitHub list); any other source stays a manual upload.
//
// Chain of trust: the release record (GET .../releases/tags/<tag>) is read
// over TLS verified against ESP-IDF's root bundle (the common public CAs); it names the file
// universal-weather-node-<tag>.bin with its size and SHA-256 ("digest").
// The file itself comes from the fixed URL
// https://github.com/<owner>/<repo>/releases/download/<tag>/<file> (GitHub
// redirects to its asset host) and is written through the browser-upload
// path (ota_upload.h, the same image checks); the new firmware becomes the
// boot one only if size and SHA-256 match. Any failure leaves the running
// firmware active. The pure parts below are host-tested
// (test/firmware_ghupdate.cpp).
#include "conn_error.h"
#include "derived.h"   // compareVersions, versionIsPreRelease
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

constexpr size_t GH_REPO_LEN  = 96;    // "<owner>/<repo>"
constexpr size_t GH_NOTES_LEN = 160;   // release notes URL

// "<owner>/<repo>" from a GitHub releases URL; false = not one.
inline bool ghRepoFromUpdateUrl(const char* url, char* out, size_t len)
{
    static const char P[] = "https://api.github.com/repos/";
    if (!url || strncmp(url, P, sizeof(P) - 1)) return false;
    const char* s = url + sizeof(P) - 1;
    auto name = [](const char* p) {   // length of an owner / repo name, 0 = invalid
        size_t n = 0;
        while ((p[n] >= 'a' && p[n] <= 'z') || (p[n] >= 'A' && p[n] <= 'Z') || (p[n] >= '0' && p[n] <= '9') ||
               p[n] == '-' || p[n] == '_' || p[n] == '.') n++;
        return (n == 0 || p[0] == '.') ? 0 : n;
    };
    const size_t o = name(s);
    if (!o || s[o] != '/') return false;
    const size_t r = name(s + o + 1);
    if (!r) return false;
    const size_t n = o + 1 + r;
    const char* rest = s + n;   // "/releases", optionally "/" or a query
    if (strncmp(rest, "/releases", 9)) return false;
    rest += 9;
    if (*rest == '/') rest++;
    if (*rest && *rest != '?') return false;   // ".../releases/latest" etc. is no list
    if (n >= len) return false;
    memcpy(out, s, n);
    out[n] = '\0';
    return true;
}

// "sha256:<64 hex>" (GitHub's asset digest) -> 32 bytes.
inline bool ghParseSha256(const char* s, uint8_t out[32])
{
    if (!s || strncmp(s, "sha256:", 7)) return false;
    s += 7;
    if (strlen(s) != 64) return false;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 32; i++) {
        const int h = hex(s[2 * i]), l = hex(s[2 * i + 1]);
        if (h < 0 || l < 0) return false;
        out[i] = (uint8_t)(h << 4 | l);
    }
    return true;
}

// The release file name and its download URL (the tag passed wxValidVersionTag).
inline bool ghAssetName(const char* tag, char* out, size_t len)
{
    const int n = snprintf(out, len, "universal-weather-node-%s.bin", tag);
    return n > 0 && (size_t)n < len;
}
inline bool ghAssetUrl(const char* repo, const char* tag, char* out, size_t len)
{
    const int n = snprintf(out, len, "https://github.com/%s/releases/download/%s/universal-weather-node-%s.bin", repo, tag, tag);
    return n > 0 && (size_t)n < len;
}

// A release notes URL from the update server, shown as a link: https only,
// no characters that could leave the HTML attribute.
inline bool ghNotesUrlOk(const char* u)
{
    if (!u || strncmp(u, "https://", 8) || strlen(u) >= GH_NOTES_LEN) return false;
    for (const char* p = u; *p; p++)
        if (*p <= ' ' || *p >= 0x7F || *p == '"' || *p == '\'' || *p == '<' || *p == '>' || *p == '\\' || *p == '`') return false;
    return true;
}

// The update check's choice, one release of the list at a time: does `tag` (with the list's "prerelease" flag; a
// missing flag counts as false) replace `best` ("" = none yet) as the version offered to a node running `current`?
// Only versions newer than `current` count; a tag that is no version (e.g. "test-424-1") never does
// (compareVersions() gives 0). Test versions - marked pre-release, or with a suffix like "-beta.1" - only with `beta`
// on. 4.2.4-beta.1 sorts below 4.2.4, so a node on a test version gets the release normally.
inline bool updatePickBetter(const char* tag, bool prerelease, const char* current, const char* best, bool beta)
{
    if (!beta && (prerelease || versionIsPreRelease(tag))) return false;
    return compareVersions(tag, current) > 0 && (!best[0] || compareVersions(tag, best) > 0);
}

// Does the update check contact the server now? The daily check needs the setting on; a click on "Check now" (forced)
// does not - the check is never automatic when it is off. Both need a URL and a valid clock (TLS).
inline bool updateCheckWanted(bool enabled, bool forced, bool haveUrl, bool clockOk)
{
    return (enabled || forced) && haveUrl && clockOk;
}

// When the next automatic update check runs: a usable answer (the releases list) in a day; anything else - an HTTP
// error, no connection, or a reply cut off or not a list (GitHub #20) - in an hour, so one bad try does not hide a
// new version for a whole day.
inline uint32_t updateNextCheckMs(bool answered)
{
    return answered ? 24UL * 3600000UL : 3600000UL;
}

// ---- device (wx_upload.cpp) ----
enum GhInstallState : uint8_t { GH_INST_IDLE = 0, GH_INST_RUNNING, GH_INST_FAILED, GH_INST_DONE };
struct GhInstallStatus {
    GhInstallState state;
    uint32_t done, total;   // bytes
    char     msg[96];       // failure reason (plain text) / stage
    ConnErr  ce;            // a failed connection / HTTP status in plain words (conn_error.h), shown instead of msg
};
// The update check found `tag` on a GitHub releases URL: install is offered.
bool ghInstallOffered(char* tag, size_t len);
// Web handler (admin, confirmed) / MQTT installUpdate: start installing the offered version `tag`; refused without an admin password.
bool ghInstallRequest(const char* tag);
GhInstallStatus ghInstallStatus();
// "Check now" (web, any state of the daily check): the next upload-task round asks the server once.
void wxUpdateCheckNow();
bool wxUpdateChecking();   // asked for and not finished yet
