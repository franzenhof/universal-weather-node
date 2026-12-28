#pragma once
// The allowed range of a setting, in one place. Used by applyParam() (params.cpp: LoRaWAN
// downlink / MQTT), sanitizeConfig() (config_sanitize.cpp: values loaded from flash) and the
// settings form (web_api.cpp). Scaled values (x1000, tenths) are limits of the scaled number.
#include "status_led.h"
#include "uwn_link.h"
#include "weewx_cfg.h"
#include "weewx_store.h"

struct Lim {
    int lo, hi;
    constexpr bool has(long v) const { return v >= lo && v <= hi; }
};

// Intervals
constexpr Lim LIM_UPLINK_SEC{5, 3600};
constexpr Lim LIM_MQTT_SEC{2, 3600};          // or 0 = off
constexpr Lim LIM_MEASURE_SEC{10, 600};
constexpr Lim LIM_INFLUX_SEC{10, 3600};
constexpr Lim LIM_WX_NET_SLOW_SEC{300, 3600};  // AWEKAS, HWA, Windy, WOW, CWOP
constexpr Lim LIM_WX_NET_FAST_SEC{60, 3600};   // Weather Underground, Weathercloud, Wetternetzwerk Pro, openSenseMap

// Wind, rain, corrections
constexpr Lim LIM_DIR_OFFSET_DEG{-180, 180};   // wind vane offsets
constexpr Lim LIM_WIND_UNIT{0, 2};
constexpr Lim LIM_RAIN_TIP_X1000{1, 5000};
constexpr Lim LIM_WIND_PPS_X1000{1, 10000};
constexpr Lim LIM_CAL_TEMP_DC{-100, 100};
constexpr Lim LIM_CAL_HUM_DPCT{-200, 200};
constexpr Lim LIM_CAL_PRESS_DHPA{-200, 200};
constexpr Lim LIM_CAL_FACTOR_PERMIL{500, 2000};  // rain and wind
constexpr Lim LIM_SUN_METHOD{0, 2};
constexpr Lim LIM_SUN_LUX_FACTOR10{0, 30000};
constexpr Lim LIM_WIND_HEIGHT10{10, 300};          // 1.0 .. 30.0 m
constexpr Lim LIM_ALTITUDE_M{0, 4000};
constexpr Lim LIM_SNOW_ZERO_MM{0, 10000};
constexpr Lim LIM_CWOP_PASSCODE{-1, 32767};

// V4 Full I/O
constexpr Lim LIM_AUX_AIN_SCALE_X1000{1, 20000};
constexpr Lim LIM_UV_AIN_SCALE_X1000{1000, 5000};
constexpr Lim LIM_UV_SLOPE_X1000{1, 30000};
constexpr Lim LIM_UV_OFFSET_X1000{-10000, 10000};
constexpr Lim LIM_OUT_MODE{0, 2};              // heater, fan and 2nd wind sensor mode
constexpr Lim LIM_DUTY_PCT{1, 100};
constexpr Lim LIM_HEATER_DC{-400, 400};        // 0.1 degC
constexpr Lim LIM_FAN_ON_ABOVE_DC{-400, 600};
constexpr Lim LIM_FAN_MIN_PV_W{0, 5000};
constexpr Lim LIM_TACHO_PPR{1, 8};
constexpr Lim LIM_OUT_MIN_BATT_DV{0, 600};

// Display
constexpr Lim LIM_DISP_MODE{0, 2};
constexpr Lim LIM_DISP_MINUTES{1, 120};
constexpr Lim LIM_DISP_ROTATE_SEC{2, 60};
constexpr Lim LIM_DISP_CONTRAST{1, 255};
constexpr Lim LIM_HOUR{0, 23};
constexpr Lim LIM_DISP_LED{0, LED_MODE_MAX};
constexpr Lim LIM_SAVER_MODE{0, 4};
constexpr Lim LIM_SAVER_MIN{1, 60};
constexpr Lim LIM_SAVER_SEC{3, 30};

// Network
constexpr Lim LIM_AP_CHANNEL{0, 13};
constexpr Lim LIM_PORT{1, 65535};

// Davis receiver
constexpr Lim LIM_DAVIS_TX_ID{0, 8};
constexpr Lim LIM_DAVIS_SCAN_KHZ{0, 60};
constexpr Lim LIM_DAVIS_WINDOW_MS{5, 500};     // receive window and guard time
constexpr Lim LIM_DAVIS_RAIN_MAX{1, 127};      // packets and minutes

// UWN-Link output
constexpr Lim LIM_UL_INTERVAL_SEC{UL_INTERVAL_MIN_S, UL_INTERVAL_MAX_S};
constexpr Lim LIM_UL_SF{UL_SF_MIN, UL_SF_MAX};
constexpr Lim LIM_UL_POWER_DBM{UL_POWER_MIN_DBM, UL_POWER_MAX_DBM};

// WeeWX
constexpr Lim LIM_WEEWX_RAM_DAYS{1, WX_RAM_DAYS_MAX};
constexpr Lim LIM_WEEWX_FLASH_DAYS{1, WX_FLASH_DAYS_MAX};

static_assert(LIM_UL_INTERVAL_SEC.lo < LIM_UL_INTERVAL_SEC.hi && LIM_UL_SF.lo < LIM_UL_SF.hi &&
              LIM_UL_POWER_DBM.lo < LIM_UL_POWER_DBM.hi && LIM_DISP_LED.lo < LIM_DISP_LED.hi &&
              LIM_WEEWX_RAM_DAYS.lo < LIM_WEEWX_RAM_DAYS.hi && LIM_WEEWX_FLASH_DAYS.lo < LIM_WEEWX_FLASH_DAYS.hi,
              "a limit derived from another header must stay a range");
