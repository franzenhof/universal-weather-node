// WxFs on Arduino LittleFS (see weewx_store_lfs.h). Device only.
//
// The file operations go through the VFS with POSIX calls (open / read / write /
// opendir / stat) instead of the Arduino File class: listing with
// File::openNextFile() opens every entry (more than one file open), and stdio
// FILE* would malloc a stream buffer per open.
//
// Internal RAM (from the sdkconfig of the Arduino libs: CONFIG_LITTLEFS_CACHE_SIZE
// 512, LOOKAHEAD 128, PAGE 256; malloc default strategy, and with
// SPIRAM_MALLOC_ALWAYSINTERNAL = 4096 every one of these small blocks lands in
// internal RAM): while mounted the read + prog caches (2 x 512 B), the lookahead
// (128 B) and the lfs / VFS state (a few hundred bytes); per open file another
// 512 B cache + the file struct. Roughly 2 KB mounted, ~2.7 KB during an append
// or read. maxOpenFiles is ignored by this Arduino LittleFS version (cast to void
// in LittleFS::begin); the store keeps one file open at a time itself. The real
// figure is measured on the V4 in step 7.
#ifdef ARDUINO
#include "weewx_store_lfs.h"
#include <LittleFS.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>

namespace {

constexpr size_t FULL_PATH = sizeof(WX_LFS_BASE) + WX_PATH_LEN + 16;   // room for a foreign name in listDir

bool full(const char* path, char* out, size_t cap)
{
    const int n = snprintf(out, cap, "%s%s", WX_LFS_BASE, path);
    return n > 0 && (size_t)n < cap;
}

class LfsFs : public WxFs {
public:
    bool makeDir(const char* dir) override
    {
        char p[FULL_PATH];
        if (!full(dir, p, sizeof p)) return false;
        struct stat st;
        if (stat(p, &st) == 0) return S_ISDIR(st.st_mode);
        return mkdir(p, 0775) == 0;
    }

    bool listDir(const char* dir, DirVisit fn, void* ctx) override
    {
        char p[FULL_PATH];
        if (!full(dir, p, sizeof p)) return false;
        DIR* d = opendir(p);
        if (!d) return false;
        while (struct dirent* e = readdir(d)) {
            char fp[FULL_PATH + 64];
            struct stat st;
            const int n = snprintf(fp, sizeof fp, "%s/%s", p, e->d_name);
            if (n <= 0 || (size_t)n >= sizeof fp || stat(fp, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            fn(e->d_name, (size_t)st.st_size, ctx);
        }
        closedir(d);
        return true;
    }

    bool append(const char* path, const uint8_t* data, size_t n) override
    {
        char p[FULL_PATH];
        if (rd_ >= 0 || !full(path, p, sizeof p)) return false;
        const int fd = ::open(p, O_WRONLY | O_CREAT | O_APPEND, 0664);
        if (fd < 0) return false;
        const ssize_t w = ::write(fd, data, n);
        const bool closed = ::close(fd) == 0;   // LittleFS commits here
        return w == (ssize_t)n && closed;
    }

    bool remove(const char* path) override
    {
        char p[FULL_PATH];
        return full(path, p, sizeof p) && unlink(p) == 0;
    }

    bool openRead(const char* path) override
    {
        char p[FULL_PATH];
        if (rd_ >= 0 || !full(path, p, sizeof p)) return false;
        rd_ = ::open(p, O_RDONLY);
        return rd_ >= 0;
    }

    size_t read(uint8_t* buf, size_t n) override
    {
        size_t got = 0;
        while (rd_ >= 0 && got < n) {
            const ssize_t r = ::read(rd_, buf + got, n - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        return got;
    }

    void closeRead() override
    {
        if (rd_ >= 0) ::close(rd_);
        rd_ = -1;
    }

    size_t totalBytes() override { return LittleFS.totalBytes(); }
    size_t usedBytes() override { return LittleFS.usedBytes(); }

private:
    int rd_ = -1;
};

// Function-local: no static constructor, so nothing of this file (and of the LittleFS
// library) is linked until the WeeWX output calls it.
LfsFs& lfs() { static LfsFs fs; return fs; }
bool  gMounted = false;

}   // namespace

bool wxLfsMount()
{
    if (!gMounted) gMounted = LittleFS.begin(true, WX_LFS_BASE, 2, WX_LFS_LABEL);
    return gMounted;
}

void wxLfsUnmount()
{
    if (!gMounted) return;
    lfs().closeRead();
    LittleFS.end();
    gMounted = false;
}

bool  wxLfsMounted() { return gMounted; }
WxFs* wxLfsFs() { return &lfs(); }

#endif   // ARDUINO
