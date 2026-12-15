#include "mapping_defaults.h"
#include <string.h>

void mdApplyStation(Config& c)
{
    for (int sv = 0; sv < SV_COUNT; sv++) strlcpy(c.stationRef[sv], mdStationRef(sv), sizeof(c.stationRef[sv]));
    c.windPartRef[0][0] = c.windPartRef[1][0] = '\0';
    c.derivedRef = DfRefs();
}
