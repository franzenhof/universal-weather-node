// HTTP chunked transfer decoding (http_chunked.h).
#include "http_chunked.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static std::string decode(const char* in, ChunkDecoder::State* end = nullptr)
{
    ChunkDecoder d;
    std::string out;
    for (const char* p = in; *p && !d.finished(); p++) {
        uint8_t c;
        if (d.feed((uint8_t)*p, c)) out += (char)c;
    }
    if (end) *end = d.st;
    return out;
}

int main()
{
    ChunkDecoder::State st;
    // what a node's /api/data looks like (ESP-IDF httpd, 0x200 = 512 bytes per chunk)
    std::string big(0x200, 'x');
    std::string coded = "200\r\n" + big + "\r\n6\r\n,\"a\":1\r\n0\r\n\r\n";
    assert(decode(coded.c_str(), &st) == big + ",\"a\":1" && st == ChunkDecoder::DONE);
    // GitHub's releases list over HTTP/1.1 (update check, GitHub #20): one 32 KB chunk, then the rest
    std::string gh1(0x8000, 'r'), gh2(4360, 's');
    std::string ghCoded = "8000\r\n" + gh1 + "\r\n1108\r\n" + gh2 + "\r\n0\r\n\r\n";
    assert(decode(ghCoded.c_str(), &st) == gh1 + gh2 && st == ChunkDecoder::DONE);
    // upper-case hex, chunk extension, trailer after the last chunk
    assert(decode("A;name=v\r\n{\"t\":1.25}\r\n0\r\nX-T: 1\r\n\r\n", &st) == "{\"t\":1.25}" && st == ChunkDecoder::DONE);
    assert(decode("a\r\n0123456789\r\n0\r\n\r\n") == "0123456789");
    // CRLF inside the data is data
    assert(decode("4\r\na\r\nb\r\n0\r\n\r\n") == "a\r\nb");
    // broken: no size, missing CRLF after the data, junk in the size
    decode("\r\n", &st);              assert(st == ChunkDecoder::BAD);
    decode("2\r\nabX\r\n", &st);      assert(st == ChunkDecoder::BAD);
    decode("1g\r\n", &st);            assert(st == ChunkDecoder::BAD);
    decode("FFFFFFFFF\r\n", &st);     assert(st == ChunkDecoder::BAD);   // size overflow
    // cut off: neither done nor bad, the stream end ends it
    assert(decode("5\r\nab", &st) == "ab" && st == ChunkDecoder::DATA);
    // patientRead: a source with no byte yet (-1, the secure client's read() between two TLS records) is waited for ...
    {
        uint32_t clock = 0;
        int calls = 0;
        const char* src = "{}";
        auto rd = [&] { return ++calls <= 3 ? -1 : (unsigned char)*src++; };
        auto now = [&] { return clock; };
        auto wait = [&] { clock += 5; };
        assert(patientRead(rd, now, wait, 1000) == '{' && patientRead(rd, now, wait, 1000) == '}' && calls == 5);
        // ... but only up to the timeout (the connection really ended)
        clock = 0;
        auto none = [] { return -1; };
        assert(patientRead(none, now, wait, 100) == -1 && clock == 100);
    }
    printf("All http chunked tests passed.\n");
    return 0;
}
