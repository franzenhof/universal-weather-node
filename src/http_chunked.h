#pragma once
// HTTP/1.1 chunked transfer coding (RFC 9112 section 7.1), decoded byte by
// byte. Streamed replies (update check, REST / TTN network sensors) are parsed
// straight from the connection; an HTTP/1.1 server may send them chunked (GitHub's
// API does, and this node's own web server, ESP-IDF httpd), so the chunk sizes are
// taken out here instead of landing in the JSON. Host-tested
// (test/firmware_httpchunked.cpp).
#include <stdint.h>

struct ChunkDecoder {
    enum State : uint8_t { SIZE, EXT, SIZE_LF, DATA, DATA_CR, DATA_LF, DONE, BAD };
    State    st = SIZE;
    uint32_t left = 0;      // body bytes left in the current chunk
    bool     digits = false;

    // One byte of the coded stream; true when it is a body byte (in `out`).
    bool feed(uint8_t c, uint8_t& out)
    {
        switch (st) {
            case SIZE: {
                const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (v >= 0) {
                    if (left > 0x0FFFFFFFu) { st = BAD; return false; }
                    left = left << 4 | (uint32_t)v; digits = true;
                } else if (c == ';' || c == ' ' || c == '\t') st = digits ? EXT : BAD;
                else if (c == '\r') st = digits ? SIZE_LF : BAD;
                else st = BAD;
                return false;
            }
            case EXT:      if (c == '\r') st = SIZE_LF; return false;   // chunk extension: ignored
            case SIZE_LF:
                if (c != '\n') { st = BAD; return false; }
                st = left ? DATA : DONE;   // size 0: the last chunk - the body is complete (trailers are not read)
                return false;
            case DATA:
                out = c;
                if (--left == 0) st = DATA_CR;
                return true;
            case DATA_CR:  st = c == '\r' ? DATA_LF : BAD; return false;
            case DATA_LF:  if (c == '\n') { st = SIZE; digits = false; } else st = BAD; return false;
            default: return false;
        }
    }
    bool finished() const { return st == DONE || st == BAD; }
};

// One byte, waiting up to timeoutMs while the source has none yet (rd() < 0). The secure WiFi client's read()
// answers -1 as long as nothing is buffered, and its readBytes() takes that -1 for an error and stops at once
// instead of waiting for its timeout (arduino-esp32 NetworkClient::readBytes), so a reply that arrives with a
// pause between two TLS records ended mid-document: the release record of *Install now* failed with
// "IncompleteInput" (GitHub #25). now(): milliseconds; wait(): lets other tasks run.
template <class ReadFn, class NowFn, class WaitFn>
int patientRead(ReadFn rd, NowFn now, WaitFn wait, uint32_t timeoutMs)
{
    const uint32_t t0 = now();
    for (;;) {
        const int c = rd();
        if (c >= 0) return c;
        if ((uint32_t)(now() - t0) >= timeoutMs) return -1;
        wait();
    }
}

#ifdef ARDUINO
#include <Stream.h>
// A Stream over the connection that waits for each byte up to its timeout (patientRead); streamed replies
// are read through it (httpRequest()).
class PatientStream : public Stream {
public:
    explicit PatientStream(Stream& in) : in_(in) { setTimeout(in.getTimeout()); }
    int available() override { return in_.available(); }
    int read() override { return patientRead([this] { return in_.read(); }, millis, [] { delay(1); }, getTimeout()); }
    int peek() override { return patientRead([this] { return in_.peek(); }, millis, [] { delay(1); }, getTimeout()); }
    size_t write(uint8_t) override { return 0; }
private:
    Stream& in_;
};
// A Stream that hands out the decoded body of a chunked reply.
class ChunkedStream : public Stream {
public:
    explicit ChunkedStream(Stream& in) : in_(in) { setTimeout(in.getTimeout()); }
    int available() override { return peeked_ >= 0 ? 1 : (dec_.finished() ? 0 : in_.available()); }
    int read() override
    {
        if (peeked_ >= 0) { const int c = peeked_; peeked_ = -1; return c; }
        return next();
    }
    int peek() override
    {
        if (peeked_ < 0) peeked_ = next();
        return peeked_;
    }
    size_t write(uint8_t) override { return 0; }
private:
    int next()
    {
        in_.setTimeout(getTimeout());   // a caller's setTimeout() reaches the connection (a PatientStream)
        uint8_t out;
        while (!dec_.finished()) {
            const int c = in_.read();
            if (c < 0) return -1;
            if (dec_.feed((uint8_t)c, out)) return out;
        }
        return -1;
    }
    Stream&      in_;
    ChunkDecoder dec_;
    int          peeked_ = -1;
};
#endif
