#pragma once
// The node's OutRefs (out_fields.h): the references of the fixed outputs' fields that differ from the default, in PSRAM, under
// their own leaf mutex (nothing is called while it is held). Writers: the web task (POST, restore), the boot (migration). Readers:
// the upload task and the loop task (the windows), the settings page. NVS blob "orefs" (config.cpp).
#include "out_fields.h"

void     orefsRefOf(int target, int field, char* out, size_t len);   // the effective reference (entry, else the default)
// Every field's effective reference of a target into refs[field] (OF_FIELDS_MAX rows); returns the field count.
int      orefsTargetRefs(int target, char (*refs)[VR_TEXT_MAX], int maxFields);
bool     orefsSet(int target, int field, const char* text);
int      orefsResetTarget(int target);
void     orefsSnapshot(OutRefs& out);                                  // a copy (~30 KB: never on a stack)
void     orefsReplace(const OutRefs& in);
int      orefsRename(const char* from, const char* to);                // every field that reads value `from` (with or without a view) reads `to`; returns the count
uint32_t orefsGen();                                                   // counts every change
size_t   orefsPackNode(uint8_t* out, size_t len);                      // the NVS blob, 0 = does not fit
bool     orefsUnpackNode(const uint8_t* in, size_t len);               // false = damaged (the store is then empty)
