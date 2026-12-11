#pragma once
// ArduinoJson keeps a const char[N] member (of a const reference) by pointer, like a literal. Every string that lives in a table or a
// buffer of the caller - not in flash - is copied into the document explicitly with jcopy(): the document may outlive the buffer.
#include <ArduinoJson.h>

inline JsonString jcopy(const char* s) { return JsonString(s, false); }
