#include "strike_watch.h"
#include "out_fields.h"
#include "out_fields_run.h"
#include "value_read.h"
#include "weewx_out.h"
#include "alarms.h"
#include "wifi_mqtt.h"
#include "serial_log.h"
#include <Arduino.h>

void strikeWatchTick()
{
    static uint32_t lastMs = 0;
    static StrikeRise rise;
    const uint32_t ms = millis();
    if (ms - lastMs < 1000) return;
    lastMs = ms;
    bool any = false;
    for (int n = 0; n < StrikeRise::N; n++) {
        const uint32_t id = ofAutoRfId(OA_LIGHTNING, n);
        if (!id) break;
        float count;
        uint32_t age;
        if (!vrdRead(id, RF_KEYS[VK_STRIKES].key, count, age) || !rise.update(id, count)) continue;
        any = true;
        dbgSerial.printf("Lightning: sensor %08lX count %.0f, sending at once\n", (unsigned long)id, (double)count);
        mqttRfSensorNow(id);
    }
    if (!any) return;
    weewxOnStrike();
    alarmsPollSoon();
}
