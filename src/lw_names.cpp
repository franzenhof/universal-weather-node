#include "lw_names.h"
#include "payload_fields.h"
#include <stdio.h>
#include <string.h>

namespace {

const char BEGIN[] = "// UWN-NAMES-BEGIN";
const char END[]   = "// UWN-NAMES-END";

bool append(char* out, size_t len, size_t& n, const char* s)
{
    const size_t l = strlen(s);
    if (n + l + 1 > len) return false;
    memcpy(out + n, s, l + 1);
    n += l;
    return true;
}

// a JS string literal: quotes, backslashes and control characters escaped (the names are vpMakeKey forms, so this is a guard)
bool appendJs(char* out, size_t len, size_t& n, const char* s)
{
    if (!append(out, len, n, "\"")) return false;
    for (; *s; s++) {
        char b[8];
        if (*s == '"' || *s == '\\') snprintf(b, sizeof b, "\\%c", *s);
        else if ((unsigned char)*s < 0x20) snprintf(b, sizeof b, "\\u%04x", (unsigned)(unsigned char)*s);
        else { b[0] = *s; b[1] = '\0'; }
        if (!append(out, len, n, b)) return false;
    }
    return append(out, len, n, "\"");
}

} // namespace

bool lwName(const char* ref, const LwNameResolver& r, char out[VP_KEY_LEN])
{
    char flat[VR_TEXT_MAX + LS_DISPLAY_NAME_MAX + 4];
    const char* rest;
    char prefix[VR_TEXT_MAX] = "";
    if (!strncmp(ref, "station.", 8)) {
        strcpy(prefix, "station");
        rest = ref + 8;
    } else if (ref[0] == '@' && strlen(ref) > 1 + LS_INTERNAL_ID_LEN + 1 && ref[1 + LS_INTERNAL_ID_LEN] == '.') {
        char iid[LS_INTERNAL_ID_LEN + 1];
        memcpy(iid, ref + 1, LS_INTERNAL_ID_LEN);
        iid[LS_INTERNAL_ID_LEN] = '\0';
        if (!r.customId || !r.customId(iid, prefix, sizeof prefix, r.ctx) || !prefix[0]) strcpy(prefix, iid);   // no custom ID: the internal ID
        rest = ref + 2 + LS_INTERNAL_ID_LEN;
    } else {
        return false;
    }
    snprintf(flat, sizeof flat, "%s_%s", prefix, rest);   // the dots of key.view become '_' in vpMakeKey
    return vpMakeKey(flat, out);
}

size_t lwNamesBlock(const char (*refs)[VR_TEXT_MAX], const LwNameResolver& r, char* out, size_t len)
{
    size_t n = 0;
    out[0] = '\0';
    char used[LW_ROWS][VP_KEY_LEN];
    int nUsed = 0;
    int first = 1;
    if (!append(out, len, n, BEGIN) || !append(out, len, n, "\nvar UWN_NAMES = {")) return 0;
    int row = 0;
    for (int bit = 0; bit < BIN_FIELD_COUNT + LW_CUSTOM_MAX; bit++) {
        const char* generic;
        char custom[12];
        const char* ref;
        if (bit < BIN_FIELD_COUNT) {
            if (!BIN_FIELDS[bit].remap) continue;
            ref = refs[row++];
            if (!ref[0] || !strcmp(ref, "fixed")) continue;
            generic = BIN_FIELDS[bit].decKey;
        } else {
            ref = refs[LW_SLOT_ROWS + (bit - BIN_FIELD_COUNT)];
            if (!ref[0]) continue;
            snprintf(custom, sizeof custom, "custom%d", bit - BIN_FIELD_COUNT + 1);
            generic = custom;
        }
        char name[VP_KEY_LEN];
        if (!lwName(ref, r, name)) continue;
        for (int k = 2; k <= 9; k++) {   // a clash: _2 .. _9 (the base is cut so the suffix fits)
            bool clash = false;
            for (int u = 0; u < nUsed; u++) if (!strcmp(used[u], name)) clash = true;
            if (!clash) break;
            char base[VP_KEY_LEN];
            lwName(ref, r, base);
            base[VP_KEY_LEN - 3] = '\0';
            snprintf(name, sizeof name, "%s_%d", base, k);
        }
        strcpy(used[nUsed++], name);
        if (!append(out, len, n, first ? "\n  " : ",\n  ") || !appendJs(out, len, n, generic) || !append(out, len, n, ": ") || !appendJs(out, len, n, name)) return 0;
        first = 0;
    }
    if (!append(out, len, n, first ? "};\n" : "\n};\n") || !append(out, len, n, END) || !append(out, len, n, "\n")) return 0;
    return n;
}

size_t lwDecoderText(const char* js, const char* block, char* out, size_t len)
{
    const char* b = strstr(js, BEGIN);
    const char* e = b ? strstr(b, END) : nullptr;
    if (!b || !e) return 0;
    e += sizeof(END) - 1;
    if (*e == '\n') e++;
    const size_t head = (size_t)(b - js), bl = strlen(block), tail = strlen(e);
    if (head + bl + tail + 1 > len) return 0;
    memcpy(out, js, head);
    memcpy(out + head, block, bl);
    memcpy(out + head + bl, e, tail + 1);
    return head + bl + tail;
}
