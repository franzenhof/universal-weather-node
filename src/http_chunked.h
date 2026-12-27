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

#ifdef ARDUINO
#include <Stream.h>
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
        in_.setTimeout(getTimeout());   // a caller's setTimeout() reaches the socket
        uint8_t c, out;
        while (!dec_.finished()) {
            if (in_.readBytes(&c, 1) != 1) return -1;
            if (dec_.feed(c, out)) return out;
        }
        return -1;
    }
    Stream&      in_;
    ChunkDecoder dec_;
    int          peeked_ = -1;
};
#endif
