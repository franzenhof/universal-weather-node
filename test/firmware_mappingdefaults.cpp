#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mapping_defaults.h"

int main()
{
    // the Config initialisers (first start) and the table agree
    Config fresh, c;
    strcpy(c.stationRef[SV_TEMP], "@L3F9A2C"); strcpy(c.stationRef[SV_HUM], "");
    mdApplyStation(c);
    for (int i = 0; i < SV_COUNT; i++) assert(!strcmp(c.stationRef[i], fresh.stationRef[i]));
    // what the page sends as data-def
    for (int i = 0; i < SV_COUNT; i++) assert(!strcmp(mdStationRef(i), "auto") && vrValidText(mdStationRef(i)));
    assert(!strcmp(mdFieldRef(OFT_WU, "temp"), "station.temp") && !strcmp(mdFieldRef(OFT_WU, "soil_temp1"), "auto") && !strcmp(mdFieldRef(OFT_WU, "indoor_temp"), ""));
    puts("mapping defaults ok");
    return 0;
}
