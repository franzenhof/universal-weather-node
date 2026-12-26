// LiPo deep-discharge protection (battery_guard.h).
#include "battery_guard.h"
#include "globals.h"
#include "sensors.h"
#include "heltec_board.h"
#include "radio_board.h"
#include "lora_transport.h"
#include "davis_rx.h"
#include "history.h"
#include "records.h"
#include "reset_history.h"
#include "system_restart.h"
#include "serial_log.h"
#include "oled_display.h"
#include "display_takeover.h"
#include <Arduino.h>
#include <esp_sleep.h>

static_assert(BATTERY_GUARD_PRESENT_V == BATTERY_PRESENT_V, "one 'no battery' limit");

namespace {
// Survives the deep sleep: the cutoff the guard went to sleep with
// (0 = this wake-up is not the guard's).
RTC_DATA_ATTR int sleepCutoffCv = 0;
uint8_t lowCount = 0;

[[noreturn]] void deepSleep()
{
    esp_sleep_enable_timer_wakeup((uint64_t)BATTERY_GUARD_WAKE_S * 1000000ULL);
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);   // PRG button: start normally
    esp_deep_sleep_start();
}
} // namespace

void batteryGuardBoot()
{
    const int cv = sleepCutoffCv;
    sleepCutoffCv = 0;
    if (cv <= 0 || esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_TIMER) return;
    pinMode(PIN_ADC_BATCTRL, OUTPUT);
    pinMode(PIN_ADC_VOLTBATTERY, INPUT);
    if (batteryGuardCanResume(readBatteryVoltage(), cv)) return;
    sleepCutoffCv = cv;
    deepSleep();
}

void batteryGuardCycle(float volt)
{
    const int cv = gCfg.lipoCutoffCv;
    if (!batteryGuardLow(lowCount, volt, cv)) return;
    dbgSerial.printf("Battery: %.2f V below the cutoff %.2f V - deep sleep, back at %.2f V (checked every %u min)\n",
                     volt, cv / 100.0f, (cv + BATTERY_GUARD_RESUME_CV) / 100.0f, (unsigned)(BATTERY_GUARD_WAKE_S / 60));
    char l2[24];
    snprintf(l2, sizeof l2, "%.2f V - sleeping", (double)volt);
    const char* const lines[3] = { "Battery low", l2, "PRG: wake up" };
    const int16_t rows[3] = { 0, 16, 32 };
    displayTakeover(lines, rows, 3, true);
    resetHistoryNoteRestart("battery low");
    storesFlushAll();   // also the counters (the copied list here had lost them)
    loraKeepSessionForRestart();   // RadioLib keeps no session over a deep sleep: no new join
    // The shutdown path: takes the radio outside the radio plan (rf_plan.h) on purpose - nothing runs afterwards.
    if (davisRadioOwned()) davisRxStop();
    loraRadioTaken();
    radio.sleep();                 // SX1262 and the front end off (pads held)
    delay(2000);                   // the message stays readable a moment
    display.displayOff();
    boardVext(false);
    sleepCutoffCv = cv;
    deepSleep();
}
