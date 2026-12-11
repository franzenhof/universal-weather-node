#pragma once
// A value of a sensor got another key (a computed value renamed in the settings, a network sensor's key fields converted at the
// update): what refers to it by structure follows - its metadata, the station value references (table part, under the sensor
// table's lock; the caller must not hold it) and the recorded values, the dashboard, the alarm rules and the fields of the weather
// networks (others: their own locks; run AFTER the table lock is released). Formulas are rewritten by the caller (compRenameName);
// free texts (placeholders in messages, uploads) are not. web_api.cpp.
void valueKeyRenamedTable(const char* iid, const char* from, const char* to);
void valueKeyRenamedOthers(const char* iid, const char* from, const char* to);
