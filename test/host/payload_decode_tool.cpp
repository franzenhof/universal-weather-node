// Host helper of test/payload_decode.test.js: reads one payload per line as hex from stdin and prints the C++ decoder's output
// (src/payload_decode.cpp) as one line of JSON - {"error": "..."} when it cannot decode.
#include "payload_decode.h"
#include <stdio.h>
#include <string.h>
#include <string>

int main()
{
    char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        uint8_t b[400];
        size_t n = 0;
        for (const char* p = line; p[0] && p[1] && p[0] != '\n' && n < sizeof b; p += 2) {
            unsigned v = 0;
            if (sscanf(p, "%2x", &v) != 1) break;
            b[n++] = (uint8_t)v;
        }
        JsonDocument doc;
        const char* err = nullptr;
        if (!plDecodeBinary(b, n, doc.to<JsonObject>(), &err)) { doc.clear(); doc["error"] = err ? err : "?"; }
        std::string out;
        serializeJson(doc, out);
        puts(out.c_str());
    }
    return 0;
}
