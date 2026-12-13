// Alarm rules (src/alarms.cpp): hysteresis, minimum duration, repeat, all
// clear, unavailable data, templates, display units, storage, JSON.
#include "alarms.h"
#include "units.h"
#include <cassert>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <string>

Config gCfg;

int main()
{
    AlarmRule r;
    r.src = AS_VALUE; strcpy(r.ref, "station.temp"); r.enabled = 1; r.above = 0; r.raise = 0.0f; r.clear = 1.0f;   // frost-like: < 0 °C, clear at >= 1 °C
    AlarmState s;
    // hysteresis
    assert(alarmStep(r, s, true, 2.0f, 100) == AE_NONE && !s.active);
    assert(alarmStep(r, s, true, -0.5f, 130) == AE_RAISE && s.active && s.since == 130);
    assert(alarmStep(r, s, true, 0.5f, 160) == AE_NONE && s.active);    // between thresholds: stays
    assert(alarmStep(r, s, true, 1.0f, 190) == AE_CLEAR && !s.active);  // clear at the clear threshold
    assert(alarmStep(r, s, true, 0.5f, 220) == AE_NONE && !s.active);   // between: does not raise again

    {   // the alarm clock (seconds since boot from the 64-bit timer) runs on where
        // millis() / 1000 wraps (4294967 s = 49.7 days), so minimum duration and
        // repeat hold across that day; alarmStep's unsigned deltas also hold across 2^32 s
        const int64_t millisWrapSec = 4294967;
        assert(alarmClockSecFrom((millisWrapSec + 30) * 1000000LL) == millisWrapSec + 30);
        AlarmRule held = r; held.minDurationMin = 30;
        AlarmState hs;
        assert(alarmStep(held, hs, true, -1.0f, alarmClockSecFrom((millisWrapSec - 60) * 1000000LL)) == AE_NONE);
        assert(alarmStep(held, hs, true, -1.0f, alarmClockSecFrom((millisWrapSec + 30) * 1000000LL)) == AE_NONE);   // 90 s pending
        assert(alarmStep(held, hs, true, -1.0f, alarmClockSecFrom((millisWrapSec - 60 + 1800) * 1000000LL)) == AE_RAISE);
        AlarmRule rep = r; rep.minDurationMin = 0; rep.repeatMin = 60;
        AlarmState rs;
        assert(alarmStep(rep, rs, true, -1.0f, alarmClockSecFrom((millisWrapSec - 120) * 1000000LL)) == AE_RAISE);
        assert(alarmStep(rep, rs, true, -1.0f, alarmClockSecFrom((millisWrapSec + 30) * 1000000LL)) == AE_NONE);    // 150 s later
        assert(alarmStep(rep, rs, true, -1.0f, alarmClockSecFrom((millisWrapSec - 120 + 3600) * 1000000LL)) == AE_REPEAT);
        AlarmState ws;   // across 2^32 s
        assert(alarmStep(held, ws, true, -1.0f, 0xFFFFFFF0u) == AE_NONE);
        assert(alarmStep(held, ws, true, -1.0f, 100) == AE_NONE);
        assert(alarmStep(held, ws, true, -1.0f, 0xFFFFFFF0u + 1800) == AE_RAISE);
    }

    // minimum duration: pending, interrupted, then held long enough
    r.minDurationMin = 5;
    s = AlarmState();
    assert(alarmStep(r, s, true, -1.0f, 1000) == AE_NONE && s.pendingSince == 1000);
    assert(alarmStep(r, s, true, -1.0f, 1200) == AE_NONE);
    assert(alarmStep(r, s, true, 0.5f, 1230) == AE_NONE && s.pendingSince == 0);   // interrupted
    assert(alarmStep(r, s, true, -1.0f, 1260) == AE_NONE);
    assert(alarmStep(r, s, true, -1.0f, 1559) == AE_NONE);
    assert(alarmStep(r, s, true, -1.0f, 1560) == AE_RAISE);

    // repeat interval
    r.repeatMin = 10;
    assert(alarmStep(r, s, true, -2.0f, 1560 + 599) == AE_NONE);
    assert(alarmStep(r, s, true, -2.0f, 1560 + 600) == AE_REPEAT && s.lastNotify == 2160);
    assert(alarmStep(r, s, true, -2.0f, 2160 + 300) == AE_NONE);

    // unavailable (stale) data: neither raise nor clear, pending starts over
    assert(alarmStep(r, s, false, 5.0f, 3000) == AE_NONE && s.active && !s.valid);
    assert(alarmStep(r, s, true, NAN, 3030) == AE_NONE && s.active);
    AlarmState p;
    r.minDurationMin = 1;
    assert(alarmStep(r, p, true, -1.0f, 4000) == AE_NONE && p.pendingSince);
    assert(alarmStep(r, p, false, 0, 4030) == AE_NONE && !p.pendingSince);
    assert(alarmStep(r, p, true, -1.0f, 4060) == AE_NONE);   // the minute starts again
    assert(alarmStep(r, p, true, -1.0f, 4120) == AE_RAISE);

    {   // a raised value rule whose value is gone for good clears after 90 s (lightning distance after the last strike); others stay quiet
        AlarmRule lr; lr.src = AS_VALUE; strcpy(lr.ref, "@L3F9A2C.lightning_km"); lr.enabled = 1; lr.above = 0; lr.raise = 10.0f; lr.clear = 15.0f; lr.allClear = 1;
        AlarmState ls;
        assert(alarmStep(lr, ls, false, 0, 100) == AE_NONE && !ls.active && !ls.noValueSince);   // not raised, no value: quiet
        assert(alarmStep(lr, ls, true, 5.0f, 200) == AE_RAISE && ls.active);
        assert(alarmStep(lr, ls, false, 0, 230) == AE_NONE && ls.active && ls.noValueSince == 230);   // the last strike is long gone: no value
        assert(alarmStep(lr, ls, false, 0, 230 + ALARM_NO_VALUE_CLEAR_SEC - 1) == AE_NONE && ls.active);
        assert(alarmStep(lr, ls, false, 0, 230 + ALARM_NO_VALUE_CLEAR_SEC) == AE_CLEAR && !ls.active && !ls.noValueSince);
        assert(alarmStep(lr, ls, false, 0, 400) == AE_NONE);                                           // and stays quiet
        // a value that comes back in time keeps the alarm and restarts the hold time
        assert(alarmStep(lr, ls, true, 5.0f, 500) == AE_RAISE);
        assert(alarmStep(lr, ls, false, 0, 530) == AE_NONE && alarmStep(lr, ls, true, 6.0f, 560) == AE_NONE && ls.active && !ls.noValueSince);
        assert(alarmStep(lr, ls, false, 0, 590) == AE_NONE && ls.noValueSince == 590 && alarmStep(lr, ls, false, 0, 640) == AE_NONE && ls.active);
        // a state rule keeps its old meaning: no value never clears it
        AlarmRule sr; sr.src = AS_STATUS; sr.enabled = 1; sr.raise = sr.clear = 0.5f;
        AlarmState ss;
        assert(alarmStep(sr, ss, true, 1.0f, 100) == AE_RAISE && alarmStep(sr, ss, false, 0, 100000) == AE_NONE && ss.active);
    }

    // switching a raised rule off clears it once
    r.enabled = 0;
    assert(alarmStep(r, s, true, -5.0f, 5000) == AE_CLEAR && !s.active);
    assert(alarmStep(r, s, true, -5.0f, 5030) == AE_NONE);

    // sensor states: only what the sensor reports (silent / battery always)
    {
        const uint8_t wh51 = alarmStatusMask(true, false);
        assert(alarmStatusAvailable(AST_SILENT_MIN, wh51) && alarmStatusAvailable(AST_BATTERY_LOW, wh51) && alarmStatusAvailable(AST_RECEPTION_PCT, wh51));
        assert(!alarmStatusAvailable(AST_LEAK, wh51) && !alarmStatusAvailable(AST_COUNT, 0xFF));
        assert(alarmStatusAvailable(AST_LEAK, alarmStatusMask(true, true)));
        // reception: radio sensors only (a network sensor has no reception to watch)
        const uint8_t net = alarmStatusMask(false, false);
        assert(!alarmStatusAvailable(AST_RECEPTION_PCT, net) && alarmStatusAvailable(AST_SILENT_MIN, net));
        assert(!strcmp(alarmStatusKey(AST_RECEPTION_PCT), "receptionPct") && !strcmp(alarmSrcKey(AS_STATUS), "status") && !strcmp(alarmSrcKey(AS_VALUE), "value"));
    }

    // templates: storm and rain start watch station rows through references
    AlarmRule t;
    assert(alarmTemplate(0, t) && t.src == AS_FROST && t.above && t.raise == 0.5f && t.allClear);
    assert(alarmTemplate(3, t) && t.src == AS_VALUE && !strcmp(t.ref, "station.qnh.trend3h") && t.valueQuantity == VQ_PRESSURE && !t.above && t.raise == -6.0f && t.clear == -3.0f);
    assert(alarmTemplate(4, t) && t.src == AS_VALUE && !strcmp(t.ref, "station.rain.rate") && t.valueQuantity == VQ_PRECIPITATION_RATE && t.raise > 0 && t.clear == 0.0f && !t.allClear);
    AlarmRule none;
    assert(!alarmTemplate(ALARM_TEMPLATES, none));
    // thunderstorm nearby: the distance of the ★ lightning sensor, refused without one
    assert(!alarmTemplate(ALARM_TPL_THUNDER, none) && !alarmTemplate(ALARM_TPL_THUNDER, none, ""));
    {
        AlarmRule th;
        assert(alarmTemplate(ALARM_TPL_THUNDER, th, "L3F9A2C") && th.src == AS_VALUE && !strcmp(th.ref, "@L3F9A2C.lightning_km"));
        assert(!th.above && th.raise == 10.0f && th.clear == 15.0f && th.allClear && th.enabled);
        AlarmState ts;
        assert(alarmStep(th, ts, true, 25, 10) == AE_NONE);
        assert(alarmStep(th, ts, true, 8, 20) == AE_RAISE);
        assert(alarmStep(th, ts, false, 0, 30) == AE_NONE);                                  // after the storm the value goes away ...
        assert(alarmStep(th, ts, false, 0, 30 + ALARM_NO_VALUE_CLEAR_SEC) == AE_CLEAR);     // ... and the alarm clears
    }
    // rain starts: raises above 0.1 mm/h, clears at 0
    AlarmState rs;
    assert(alarmStep(t, rs, true, 0.05f, 10) == AE_NONE);
    assert(alarmStep(t, rs, true, 1.2f, 40) == AE_RAISE);
    assert(alarmStep(t, rs, true, 0.0f, 70) == AE_CLEAR);

    // display units
    gCfg.unitSystem = 1;
    assert(std::fabs(alarmToDisplay(PK_TEMP, 0.0f, gCfg) - 32.0f) < 0.01f);
    assert(std::fabs(alarmFromDisplay(PK_TEMP, 50.0f, gCfg) - 10.0f) < 0.01f);
    assert(std::fabs(alarmFromDisplay(PK_PRESS, alarmToDisplay(PK_PRESS, 1013.0f, gCfg), gCfg) - 1013.0f) < 0.01f);
    assert(std::fabs(alarmFromDisplay(PK_SPEED, alarmToDisplay(PK_SPEED, 12.0f, gCfg), gCfg) - 12.0f) < 0.01f);
    gCfg.unitSystem = 0;
    AlarmRule leak; leak.src = AS_STATUS; leak.status = AST_LEAK;
    assert(alarmKind(leak) == PK_PLAIN && !strcmp(alarmUnit(leak, gCfg), ""));
    AlarmRule rx; rx.src = AS_STATUS; rx.status = AST_RECEPTION_PCT;
    assert(!strcmp(alarmUnit(rx, gCfg), "%"));
    rx.status = AST_SILENT_MIN; assert(!strcmp(alarmUnit(rx, gCfg), "min"));

    // storage round trip; corrupt / foreign blob refused; enums sanitized
    AlarmRule rules[ALARM_RULES], back[ALARM_RULES];
    alarmTemplate(1, rules[0]);
    rules[5] = leak; strcpy(rules[5].statusIid, "L3F9A2C"); strcpy(rules[5].name, "Leak"); strcpy(rules[5].msg, "{@L3F9A2C.temp}");
    static uint8_t blob[ALARM_BLOB_SIZE];
    alarmsEncode(rules, blob);
    bool conv = true;
    assert(alarmsDecode(blob, sizeof(blob), back, &conv) && !conv && back[0].src == AS_FOG && back[5].src == AS_STATUS && back[5].status == AST_LEAK &&
           !strcmp(back[5].statusIid, "L3F9A2C") && !strcmp(back[5].name, "Leak"));

    {   // the 4.0.x layouts: ALR3 / ALR2 / ALR1, converted to references (every rule kept where it can be)
        struct Old { uint8_t src, enabled, rfField, above, priority, channels, allClear, valueQuantity; char iid[8]; char key[VP_KEY_LEN];
                     float raise, clear; uint16_t minDurationMin, repeatMin; char name[24], msg[72], clearMsg[48]; };
        enum { O_TEMP = 1, O_FEELS, O_HUM, O_DEW, O_QNH, O_PTEND, O_WIND, O_GUST, O_RAINRATE, O_RAINDAY, O_RAIN1H, O_UV, O_FROST, O_FOG, O_SULTRY, O_RF, O_VALUE };
        enum { F_TEMP = 0, F_HUM, F_WIND, F_GUST, F_UV, F_LUX, F_LEAK, F_LIGHTNING_KM, F_MOISTURE, F_CO2, F_PM25, F_SILENT_MIN, F_BATTERY_LOW, F_RECEPTION_PCT };
        Old o[ALARM_RULES];
        memset(o, 0, sizeof o);
        for (int i = 0; i < ALARM_RULES; i++) { o[i].above = 1; o[i].priority = 3; }
        const uint8_t stationSrc[] = { O_TEMP, O_FEELS, O_HUM, O_DEW, O_QNH, O_PTEND, O_WIND, O_GUST, O_RAINRATE, O_RAINDAY, O_RAIN1H, O_UV };
        const char* const stationRef[] = { "station.temp", "station.feels", "station.hum", "station.dew", "station.qnh", "station.qnh.trend3h", "station.wind",
                                           "station.gust", "station.rain.rate", "station.rain.today", "station.rain.1h", "station.uv" };
        for (int i = 0; i < 12; i++) { o[i].src = stationSrc[i]; o[i].enabled = 1; o[i].raise = (float)i; snprintf(o[i].name, sizeof o[i].name, "s%d", i); }
        // 12 slots only: the next checks reuse them in a second blob
        static uint8_t b3[4 + sizeof(Old) * ALARM_RULES + 4];
        auto seal = [](uint8_t* b, size_t len) { uint32_t h = 2166136261u; for (size_t i = 0; i + 4 < len; i++) { h ^= b[i]; h *= 16777619u; } memcpy(b + len - 4, &h, 4); };
        const uint32_t m3 = 0x414C5233;
        memcpy(b3, &m3, 4); memcpy(b3 + 4, o, sizeof o); seal(b3, sizeof b3);
        assert(alarmsDecode(b3, sizeof b3, back, &conv) && conv);
        for (int i = 0; i < 12; i++) {
            assert(back[i].src == AS_VALUE && !strcmp(back[i].ref, stationRef[i]) && back[i].enabled && back[i].raise == (float)i && !strcmp(back[i].name, o[i].name));
            assert(back[i].valueQuantity == alarmStationQuantity(stationRef[i] + 8));
        }
        assert(back[0].valueQuantity == VQ_TEMPERATURE && back[2].valueQuantity == VQ_HUMIDITY && back[6].valueQuantity == VQ_WIND_SPEED &&
               back[8].valueQuantity == VQ_PRECIPITATION_RATE && back[11].valueQuantity == VQ_UV_INDEX);
        // warnings, a wireless sensor's measurements and states, a value, the rules that cannot be kept
        memset(o, 0, sizeof o);
        for (int i = 0; i < ALARM_RULES; i++) { o[i].above = 1; o[i].priority = 3; }
        o[0].src = O_FROST; o[1].src = O_FOG; o[2].src = O_SULTRY;
        o[3].src = O_RF; o[3].rfField = F_MOISTURE; strcpy(o[3].iid, "L3F9A2C"); o[3].enabled = 1; strcpy(o[3].msg, "{@L3F9A2C.moist}"); o[3].raise = 15;
        o[4].src = O_RF; o[4].rfField = F_LEAK; strcpy(o[4].iid, "L3F9A2C"); o[4].channels = 5;
        o[5].src = O_RF; o[5].rfField = F_SILENT_MIN; strcpy(o[5].iid, "L3F9A2D");
        o[6].src = O_RF; o[6].rfField = F_BATTERY_LOW; strcpy(o[6].iid, "L3F9A2D");
        o[7].src = O_RF; o[7].rfField = F_RECEPTION_PCT; strcpy(o[7].iid, "L3F9A2D");
        o[8].src = O_RF; o[8].rfField = F_GUST; strcpy(o[8].iid, "L3F9A2C");
        o[9].src = O_RF; o[9].rfField = F_LIGHTNING_KM; strcpy(o[9].iid, "L3F9A2C");
        o[10].src = O_VALUE; strcpy(o[10].iid, "L3F9A2C"); strcpy(o[10].key, "vpd"); o[10].valueQuantity = VQ_VPD; o[10].enabled = 1;
        o[11].src = O_RF; o[11].rfField = F_TEMP;   // a measurement of no sensor (damaged ID): nothing to watch
        memcpy(b3 + 4, o, sizeof o); seal(b3, sizeof b3);
        assert(alarmsDecode(b3, sizeof b3, back, &conv) && conv);
        assert(back[0].src == AS_FROST && back[1].src == AS_FOG && back[2].src == AS_SULTRY);
        assert(back[3].src == AS_VALUE && !strcmp(back[3].ref, "@L3F9A2C.moist") && back[3].raise == 15 && !strcmp(back[3].msg, "{@L3F9A2C.moist}") && back[3].enabled);
        assert(back[4].src == AS_STATUS && back[4].status == AST_LEAK && !strcmp(back[4].statusIid, "L3F9A2C") && back[4].channels == 5);
        assert(back[5].src == AS_STATUS && back[5].status == AST_SILENT_MIN && !strcmp(back[5].statusIid, "L3F9A2D"));
        assert(back[6].status == AST_BATTERY_LOW && back[7].status == AST_RECEPTION_PCT);
        assert(back[8].src == AS_VALUE && !strcmp(back[8].ref, "@L3F9A2C.gust") && !strcmp(back[9].ref, "@L3F9A2C.lightning_km"));
        assert(back[10].src == AS_VALUE && !strcmp(back[10].ref, "@L3F9A2C.vpd") && back[10].valueQuantity == VQ_VPD);
        assert(back[11].src == AS_OFF);
        // a damaged ID: a state loses its sensor (silent stays: a rule on "no sensor" is what it was)
        strcpy(o[5].iid, "garten"); memcpy(b3 + 4, o, sizeof o); seal(b3, sizeof b3);
        assert(alarmsDecode(b3, sizeof b3, back) && back[5].src == AS_STATUS && !back[5].statusIid[0]);
        // damaged / cut blobs are refused
        b3[30] ^= 1;
        assert(!alarmsDecode(b3, sizeof b3, back) && !alarmsDecode(b3, sizeof b3 - 1, back));
        b3[30] ^= 1;
        {   // "ALR2" (before AS_VALUE: no valueKey)
            constexpr size_t head = offsetof(Old, iid), tailAt = offsetof(Old, raise), tail = sizeof(Old) - tailAt;
            constexpr size_t rec = head + sizeof(Old::iid) + tail;
            static uint8_t v2[4 + rec * ALARM_RULES + 4];
            const uint32_t m = 0x414C5232;
            memcpy(v2, &m, 4);
            for (int i = 0; i < ALARM_RULES; i++) {
                const uint8_t* r = reinterpret_cast<const uint8_t*>(&o[i]);
                uint8_t* d = v2 + 4 + rec * i;
                memcpy(d, r, head + sizeof(Old::iid));
                memcpy(d + head + sizeof(Old::iid), r + tailAt, tail);
            }
            strcpy(o[5].iid, "L3F9A2D");
            for (int i = 0; i < ALARM_RULES; i++) memcpy(v2 + 4 + rec * i + head, o[i].iid, sizeof(Old::iid));
            seal(v2, sizeof v2);
            assert(alarmsDecode(v2, sizeof v2, back, &conv) && conv);
            assert(back[3].src == AS_VALUE && !strcmp(back[3].ref, "@L3F9A2C.moist") && back[4].status == AST_LEAK && back[10].src == AS_OFF);   // no valueKey: nothing to watch
        }
        {   // "ALR1" (a 4-byte radio ID where the internal ID is): every rule kept, the sensor dropped
            constexpr size_t head = offsetof(Old, iid), tailAt = offsetof(Old, raise), tail = sizeof(Old) - tailAt;
            constexpr size_t rec = head + 4 + tail;
            static uint8_t v1[4 + rec * ALARM_RULES + 4];
            const uint32_t m = 0x414C5231, rid = 0x17000008;
            memcpy(v1, &m, 4);
            for (int i = 0; i < ALARM_RULES; i++) {
                const uint8_t* r = reinterpret_cast<const uint8_t*>(&o[i]);
                uint8_t* d = v1 + 4 + rec * i;
                memcpy(d, r, head); memcpy(d + head, &rid, 4); memcpy(d + head + 4, r + tailAt, tail);
            }
            seal(v1, sizeof v1);
            assert(alarmsDecode(v1, sizeof v1, back, &conv) && conv);
            assert(back[0].src == AS_FROST && back[4].src == AS_STATUS && back[4].status == AST_LEAK && !back[4].statusIid[0] && back[3].src == AS_OFF);   // a measurement of no sensor
        }
    }
    {   // AS_VALUE: stored with its reference, unit and conversion from the quantity, JSON names it; a rule without a usable reference is dropped
        AlarmRule v[ALARM_RULES], w[ALARM_RULES];
        v[0].src = AS_VALUE; v[0].enabled = 1; strcpy(v[0].ref, "@LABCDEF.vpd"); v[0].valueQuantity = VQ_VPD;
        v[1] = v[0]; strcpy(v[1].ref, "station.temp"); v[1].valueQuantity = VQ_TEMPERATURE;
        v[2] = v[0]; v[2].ref[0] = '\0';
        v[3] = v[0]; strcpy(v[3].ref, "@LABCDEF.wind"); v[3].valueQuantity = VQ_WIND_SPEED;
        v[4] = v[0]; strcpy(v[4].ref, "@garten.temp");   // not a stored reference
        v[5] = v[0]; strcpy(v[5].ref, "station.");
        static uint8_t vb[ALARM_BLOB_SIZE];
        alarmsEncode(v, vb);
        assert(alarmsDecode(vb, sizeof(vb), w));
        assert(w[0].src == AS_VALUE && !strcmp(w[0].ref, "@LABCDEF.vpd") && w[0].valueQuantity == VQ_VPD);
        assert(w[2].src == AS_OFF && w[4].src == AS_OFF && w[5].src == AS_OFF);
        assert(alarmKind(w[0]) == PK_PLAIN && alarmKind(w[1]) == PK_TEMP && alarmKind(w[3]) == PK_SPEED);
        assert(!strcmp(alarmUnit(w[0], gCfg), "kPa") && !strcmp(alarmUnit(w[1], gCfg), temperatureUnitLabel(gCfg)) &&
               !strcmp(alarmUnit(w[3], gCfg), windSpeedUnitLabel(gCfg)));
        gCfg.unitSystem = 1;
        assert(!strcmp(alarmUnit(w[1], gCfg), temperatureUnitLabel(gCfg)) && !strcmp(temperatureUnitLabel(gCfg), "F") && !strcmp(alarmUnit(w[0], gCfg), "kPa"));
        gCfg.unitSystem = 0;
        AlarmState vs[ALARM_RULES];
        AlarmChannels vc;
        JsonDocument vd;
        alarmsJson(vd, w, vs, vc, gCfg, 0, nullptr, [](const char* stored, char* out, size_t len) -> size_t { snprintf(out, len, "%s", !strcmp(stored, "@LABCDEF.vpd") ? "gh.vpd" : "x"); return strlen(out); });
        assert(vd["rules"].size() == 3 && vd["rules"][0]["value"] == "value" && vd["rules"][0]["ref"] == "@LABCDEF.vpd" && vd["rules"][0]["refName"] == "gh.vpd" &&
               vd["rules"][0]["unit"] == "kPa" && vd["rules"][1]["ref"] == "station.temp" && vd["rules"][1]["refName"] == "station.temp");
        // the stepping itself is the one every rule uses
        AlarmState as;
        w[0].raise = 2.0f; w[0].clear = 1.5f; w[0].above = 1;
        assert(alarmStep(w[0], as, true, 2.5f, 100) == AE_RAISE && alarmStep(w[0], as, true, 1.0f, 200) == AE_CLEAR);
        assert(alarmStep(w[0], as, false, 0.0f, 300) == AE_NONE);
    }
    blob[20] ^= 1;
    assert(!alarmsDecode(blob, sizeof(blob), back));
    assert(!alarmsDecode(blob, sizeof(blob) - 1, back));
    {   // a damaged internal ID of a state is dropped
        AlarmRule r2[ALARM_RULES];
        r2[1] = leak; strcpy(r2[1].statusIid, "garten");
        static uint8_t b2[ALARM_BLOB_SIZE];
        alarmsEncode(r2, b2);
        assert(alarmsDecode(b2, sizeof(b2), back) && back[1].src == AS_STATUS && !back[1].statusIid[0]);
    }

    // JSON: no secrets, channels as booleans
    AlarmState st[ALARM_RULES];
    st[0].active = true; st[0].since = 100;
    AlarmChannels ch;
    strcpy(ch.tgToken, "123:SECRET"); strcpy(ch.tgChat, "42");
    strcpy(ch.whUrl, "https://h/?key=SECRET");
    JsonDocument doc;
    alarmsJson(doc, rules, st, ch, gCfg, 160, [](const char* internalId, char* customId) -> uint32_t {
        if (strcmp(internalId, "L3F9A2C")) return 0;
        strcpy(customId, "teich");   // a custom ID, never shaped like the internal ID
        return 0xABCD;
    });
    std::string js;
    serializeJson(doc, js);
    assert(js.find("SECRET") == std::string::npos);
    assert(doc["active"][0] == 1 && doc["rules"].size() == 2 && doc["rules"][0]["activeSec"] == 60);
    assert(doc["channels"]["telegram"] == true && doc["channels"]["webhook"] == true && doc["channels"]["ntfy"] == false);
    assert(doc["rules"][1]["value"] == "status" && doc["rules"][1]["sensorId"] == "0000ABCD" && doc["rules"][1]["status"] == "leak");   // the bound radio ID
    assert(doc["rules"][1]["customId"] == "teich");                                                                                       // and its key
    alarmsJson(doc, rules, st, ch, gCfg, 160);                    // none known: no sensorId
    assert(doc["rules"][1]["sensorId"].isNull() && doc["rules"][1]["customId"].isNull() && doc["rules"][1]["status"] == "leak");
    puts("alarms ok");
    return 0;
}
