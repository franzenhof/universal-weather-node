#pragma once
// Support report (TODO 99, docs/troubleshooting.md "Report for an issue"): one text file with what we ask for in almost every
// issue - firmware, board, memory, resets, /api/info, /api/data, the I2C test, the settings without secrets, the end of the
// device log. web_api.cpp (handleSupportReport) writes it; the pure parts are here (host-tested: test/firmware_supportreport.cpp).
#include <stddef.h>
#include <ArduinoJson.h>

// Removes secrets from a JSON tree (the settings backup, /api/info, /api/data), at any depth: the value of every secret
// field (backupIsSecret(), settings_backup.h - the one list) and of a few fields that identify the home (Wi-Fi name,
// position, the ntfy topic URL) becomes "***" ("" / null stay: not set); every other string with "://" loses its
// "user:pass@" and the values of token / key / password query parameters (backupStripCredentials()).
void reportRedact(JsonVariant v);

// Start of the last `lines` lines of a text (the device log ring's copy).
const char* reportLogTail(const char* text, size_t len, int lines);

// Overwrites every occurrence of `word` in text[0..len) with '*' (the Wi-Fi name in the log); words shorter than 3 are left.
void reportMaskWord(char* text, size_t len, const char* word);
