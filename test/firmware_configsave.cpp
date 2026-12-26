// saveConfig() outcome (config_save.h): a failed NVS open / write is never reported as saved; a save held for a pending
// restart (its earlier save stays) is not a failure.
#include "config_save.h"
#include <cassert>
#include <cstdio>

int main()
{
    assert(configSaveOk(false, true, true));      // everything written
    assert(!configSaveOk(false, true, false));    // a put failed
    assert(!configSaveOk(false, false, false));   // NVS namespace did not open / storage sealed
    assert(!configSaveOk(false, false, true));
    assert(configSaveOk(true, true, true));       // held for the pending restart
    puts("configsave ok");
    return 0;
}
