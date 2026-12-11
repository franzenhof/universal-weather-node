// pool_names.cpp: names of a network sensor's pool values that have not arrived (the settings save's note)
#include "pool_names.h"
#include "value_pool.h"
#include "net_sensor.h"
#include "lsensors.h"
#include "ph_live.h"
#include <cassert>
#include <cstdio>
#include <cstring>

// ph_live.cpp is not linked here; the fixed fields of a wireless sensor (phRfField) come from rf_keys.cpp

int main()
{
    vpClearAll();
    lsTestTable() = LogicalSensorTable();
    const int li = lsAdd(lsTestTable(), netSensorId(1), "Pflanze", [] () -> uint32_t { return 0x5A5A5Au; });
    assert(li >= 0 && lsSetCustomId(lsTestTable(), li, "pflanze1"));
    // a ★ sensor that is not a network sensor
    const int lj = lsAdd(lsTestTable(), 0x300007DDu, "Funk", [] () -> uint32_t { return 0x6B6B6Bu; });
    assert(lj >= 0 && lsSetCustomId(lsTestTable(), lj, "funk1"));
    char out[128];
    auto run = [&](const char* t, bool braces) { out[0] = '\0'; return notReceivedNames(t, braces, out, sizeof out); };

    // not in the pool yet -> listed, once
    assert(run("pflanze1.soil_moisture + pflanze1.soil_moisture * 2", false) == 1 && !strcmp(out, "pflanze1.soil_moisture"));
    assert(run("pflanze1.a + pflanze1.b.age", false) == 2 && !strcmp(out, "pflanze1.a, pflanze1.b.age"));
    // arrived -> no note
    vpPut(netSensorId(1), "soil_moisture", 40.0f, 1000);
    assert(run("pflanze1.soil_moisture", false) == 0 && !out[0]);
    // fixed fields, other sensors, unknown names, numbers, plain words
    assert(run("pflanze1.temp + pflanze1.rain.today", false) == 0);
    assert(run("funk1.whatever", false) == 0);
    assert(run("nobody.x + 1.5 + max(1, 2)", false) == 0);
    // templates: only inside braces
    assert(run("pflanze1.leak happened. {pflanze1.vbat} {sensor.x}", true) == 1 && !strcmp(out, "pflanze1.vbat"));
    assert(run("end of sentence {pflanze1.vbat}.", true) == 1);
    // the stored form (@internalId.key)
    char stored[40];
    snprintf(stored, sizeof stored, "{@%s.vbat}", lsTestTable().s[li].internalId);
    assert(run(stored, true) == 1);
    // buffer full: cut, no overflow
    char small[8] = "";
    assert(notReceivedNames("pflanze1.verylongvaluename", false, small, sizeof small) == 0 && !small[0]);
    puts("pool names ok");
    return 0;
}
