#pragma once
#include "http_server.h"
// Pages of the web interface implemented in device_pages.cpp (used by web_api.cpp): the embedded decoder and
// the wind-direction calibration page.

// GET: the version-matched payload decoder (chirpstack/decoder.js) as a download.
void pageSendDecoder(HttpServer& srv);
// GET: the guided wind-direction calibration page (include/calibrate_page.h).
void pageSendCalibrate(HttpServer& srv);
// GET: {"adc":N}, the live wind-vane ADC reading (0 on a board without vane input).
void pageSendCalibrateSample(HttpServer& srv);
// POST {"positions":[{"deg":..,"adc":..},...]}: stores the calibration table
// (NVS and gCfg) and switches the wind-direction sensor type to "calibrated".
// Sends the response; true = saved.
bool pageCalibrateSave(HttpServer& srv);
