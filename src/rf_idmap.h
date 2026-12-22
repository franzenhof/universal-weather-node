#pragma once
// Wireless sensor IDs and the "ID:value|ID:value" lists kept in the settings (Config::rfNames, Config::rfMinRssi): one
// reader / writer for both. The stored text is unchanged: the ID in hex digits without leading zeros ("17000023", "1A2B"),
// entries separated by '|'. Host-tested (test/firmware_rfnames.cpp, firmware_rfminrssi.cpp, firmware_rfidmap.cpp).
#include <stddef.h>
#include <stdint.h>

// Reads hex digits at s (what strtoul(s, &end, 16) takes: leading blanks, a sign, "0x"). false = no digits (id = 0).
// end (optional) = the first character after the number.
bool rfIdParse(const char* s, uint32_t& id, const char** end = nullptr);
// The radio ID as shown (8 hex digits, zero padded: "0017AB23"); out holds at least 9 bytes.
void rfIdFormat(uint32_t id, char* out);

// The value of id in a list: val / n = its text (not terminated; may be empty). false = no entry.
bool rfIdMapFind(const char* list, uint32_t id, const char*& val, size_t& n);
// Sets the value of id (nullptr or "" removes the entry); the other entries stay as they are, entries that are not
// "hex:value" are dropped. false = no room in list[len] (list unchanged).
bool rfIdMapSet(char* list, size_t len, uint32_t id, const char* value);
