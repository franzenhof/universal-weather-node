// The "ID:value|ID:value" lists and the radio ID text (src/rf_idmap.cpp): what the old copies in rf_names / rf_minrssi
// read and wrote stays readable and byte-identical.
#include "rf_idmap.h"
#include <cassert>
#include <cstring>
#include <string>

int main()
{
    uint32_t id = 7;
    const char* end = nullptr;
    assert(rfIdParse("1A2b:rest", id, &end) && id == 0x1A2B && *end == ':');
    assert(rfIdParse("0x10", id) && id == 0x10 && rfIdParse(" 17000023", id) && id == 0x17000023);
    assert(!rfIdParse("zz", id) && id == 0 && !rfIdParse("", id));
    char b[9];
    rfIdFormat(0x1A2B, b);
    assert(std::string(b) == "00001A2B");
    rfIdFormat(0x900181A2, b);
    assert(std::string(b) == "900181A2");

    // the stored text: no zero padding, in order, new entries at the end
    char list[64] = "";
    assert(rfIdMapSet(list, sizeof list, 0x1A2B, "Beet"));
    assert(rfIdMapSet(list, sizeof list, 0x300002B2, "-80"));
    assert(std::string(list) == "1A2B:Beet|300002B2:-80");
    // an old list, junk entries are dropped, the changed one moves to the end
    std::strcpy(list, "00001A2B:Alt|junk|:x|5:|300002B2:-80");
    const char* v; size_t n;
    assert(rfIdMapFind(list, 0x1A2B, v, n) && std::string(v, n).substr(0, 3) == "Alt");
    assert(rfIdMapSet(list, sizeof list, 0x1A2B, "Neu"));
    assert(std::string(list) == "300002B2:-80|1A2B:Neu");
    assert(rfIdMapFind(list, 0x1A2B, v, n) && std::string(v, n) == "Neu");
    assert(!rfIdMapFind(list, 0x77, v, n) && !rfIdMapFind(nullptr, 0x77, v, n));
    // empty / null removes; no room leaves the list alone
    assert(rfIdMapSet(list, sizeof list, 0x300002B2, nullptr) && std::string(list) == "1A2B:Neu");
    char small[8] = "1:a";
    assert(!rfIdMapSet(small, sizeof small, 2, "toolong") && std::string(small) == "1:a");
    assert(rfIdMapSet(list, sizeof list, 0x1A2B, "") && list[0] == '\0');
    return 0;
}
