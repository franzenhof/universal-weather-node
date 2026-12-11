// Host helper of lorawan_e2e.test.js: the receiving node's TTN extraction (net_sensor.cpp netTtnFilter + netTtnExtract) of one uplink
// read from a file (argv[1]; argv[2] = "wrapped" for a storage line); prints the fixed values and the extra values as JSON.
#include "net_json.h"
#include "net_sensor.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>
#include <string>

int main(int argc, char** argv)
{
    if (argc < 2) { puts("lorawan_e2e_rx: no input (used by lorawan_e2e.test.js)"); return 0; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) return 2;
    std::string body;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
    fclose(f);
    const bool wrapped = argc > 2 && !strcmp(argv[2], "wrapped");
    JsonDocument filter, doc;
    netTtnFilter(filter, wrapped);
    if (deserializeJson(doc, body.data(), body.size(), DeserializationOption::Filter(filter))) return 3;
    VsValues v;
    NetTtnUplink up;
    NetExtra x;
    const uint8_t err = netTtnExtract(wrapped ? doc["result"].as<JsonVariantConst>() : doc.as<JsonVariantConst>(), v, up, &x);
    printf("{\"err\": %u, \"has\": %u, \"v\": [", err, (unsigned)v.has);
    for (int i = 0; i < VF_COUNT; i++) printf("%s%.6g", i ? ", " : "", (double)v.v[i]);
    printf("], \"extra\": [");
    for (int i = 0; i < x.n; i++) printf("%s{\"key\": \"%s\", \"v\": %.6g, \"q\": %u}", i ? ", " : "", x.e[i].key, (double)x.e[i].v, (unsigned)x.e[i].quantity);
    printf("]}\n");
    return 0;
}
