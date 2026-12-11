// Host helper of lorawan_e2e.test.js: the firmware's v4 / v5 payloads of a few configurations, as JSON byte lists.
#include <stdio.h>
#include "payload_fields.h"

static void emit(const char* name, const BinValues& bv, bool last)
{
    uint8_t buf[BIN_MAX_SIZE];
    const size_t n = encodeBinaryValues(bv, buf);
    printf("  \"%s\": [", name);
    for (size_t i = 0; i < n; i++) printf("%s%u", i ? ", " : "", buf[i]);
    printf("]%s\n", last ? "" : ",");
}

int main()
{
    Measurements m;
    m.status = 0x83;
    m.hasWind = true; m.windDirDeg = 225; m.windSpeed = 5.4f; m.windGust = 9.7f;
    m.hasBme = true; m.humidityPct = 81.5f; m.bmeTemp = 4.2f;
    m.hasPressure = true; m.pressureQnh = 1012.3f; m.pressureAbs = 912.3f;
    m.hasBattery = true; m.batteryV = 4.01f;
    BinValues v4 = binFromMeasurements(m);

    BinValues v5 = v4;   // DS18B20 #3 remapped (a slot of an absent group), three custom fields
    v5.version = 5;
    binPut(v5, BIN_DS18B20_2, 25.1);
    v5.c[1].on = v5.c[1].has = true; v5.c[1].code = VQ_VOLTAGE; v5.c[1].v = 12.34;
    v5.c[4].on = v5.c[4].has = true; v5.c[4].code = VQ_ENERGY | 0x80; v5.c[4].v = 1234.5;
    v5.c[6].on = v5.c[6].has = true; v5.c[6].code = VQ_TEMPERATURE; v5.c[6].v = -3.5;

    BinValues unknown = v4;   // a quantity code a newer firmware may send
    unknown.version = 5;
    unknown.c[0].on = unknown.c[0].has = true; unknown.c[0].code = 99; unknown.c[0].v = 1.0;

    printf("{\n");
    emit("v4", v4, false);
    emit("v5", v5, false);
    emit("unknown", unknown, true);
    printf("}\n");
    return 0;
}
