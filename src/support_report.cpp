#include "support_report.h"
#include "settings_backup.h"
#include <string.h>

namespace {
// Not secret, but they locate the home, name the owner (user names) or work like a password (an ntfy topic, the APRS passcode).
bool reportIsPrivate(const char* name)
{
    static const char* const names[] = { "wifissid", "lat", "lon", "nturl", "cwoppass", "mqttuser", "awkuser" };
    for (const char* n : names) if (!strcmp(n, name)) return true;
    return false;
}

bool isSet(JsonVariantConst v) { return !v.isNull() && !(v.is<const char*>() && !*v.as<const char*>()); }

void redactString(JsonVariant v)
{
    const char* s = v.as<const char*>();
    if (!s || !strstr(s, "://")) return;
    char clean[520];
    backupStripCredentials(s, clean, sizeof(clean));
    v.set(clean);   // copied by the document
}
}

void reportRedact(JsonVariant v)
{
    if (JsonObject o = v.as<JsonObject>()) {
        for (JsonPair kv : o) {
            JsonVariant val = kv.value();
            const char* key = kv.key().c_str();
            if (backupIsSecret(key) || reportIsPrivate(key)) { if (isSet(val)) val.set("***"); }
            else reportRedact(val);
        }
    }
    else if (JsonArray a = v.as<JsonArray>()) { for (JsonVariant e : a) reportRedact(e); }
    else if (v.is<const char*>()) redactString(v);
}

const char* reportLogTail(const char* text, size_t len, int lines)
{
    const char* p = text + len;
    if (p > text && p[-1] == '\n') p--;   // the last line's own end
    while (p > text) {
        if (p[-1] == '\n' && --lines <= 0) break;
        p--;
    }
    return p;
}

void reportMaskWord(char* text, size_t len, const char* word)
{
    const size_t n = word ? strlen(word) : 0;
    if (n < 3) return;
    for (size_t i = 0; i + n <= len; i++)
        if (!memcmp(text + i, word, n)) { memset(text + i, '*', n); i += n - 1; }
}
