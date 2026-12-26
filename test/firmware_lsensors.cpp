// Logical sensors (src/lsensors.cpp, A5c): key rules, add / find / re-key /
// re-bind / remove / move, the NVS blob, placeholder conversion, and the ★
// state of the sensor table (rf_sensors_data.cpp) on the table. Keys in these tests
// always differ from the internal IDs, so a mix-up of the two fails here.
#include "Arduino.h"
#include "lsensors.h"
#include "globals.h"
#include "rf_sensors.h"
#include "rf_names.h"
#include "rf_minrssi.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <memory>

static uint32_t seq = 0;
static uint32_t fakeRnd() { return 0xA1B2C3u + seq++; }
static uint32_t dupRnd()  { return seq++ < 3 ? 0x111111u : 0x222222u; }   // collides on purpose

int main()
{
    // ---- key rules ----
    assert(!lsCustomIdProblem("garten") && !lsCustomIdProblem("17000008") && !lsCustomIdProblem("Garten_Sued-2"));
    // the default a wireless sensor gets (its radio ID, maybe with a suffix) vs. a name of its own
    assert(lsCustomIdIsRadioDefault("8003002A") && lsCustomIdIsRadioDefault("80030020") && lsCustomIdIsRadioDefault("17000042_2") &&
           lsCustomIdIsRadioDefault("17000042-2") && lsCustomIdIsRadioDefault("abcdef01"));
    assert(!lsCustomIdIsRadioDefault("ws80") && !lsCustomIdIsRadioDefault("garten") && !lsCustomIdIsRadioDefault("8003002") &&
           !lsCustomIdIsRadioDefault("8003002A9") && !lsCustomIdIsRadioDefault("8003002A_x") && !lsCustomIdIsRadioDefault("8003002A_") &&
           !lsCustomIdIsRadioDefault("net1") && !lsCustomIdIsRadioDefault("") && !lsCustomIdIsRadioDefault(nullptr));
    assert(lsCustomIdProblem("") && lsCustomIdProblem("a b") && lsCustomIdProblem("garten!") && lsCustomIdProblem("ä"));
    assert(lsCustomIdProblem("abcdefghijklmnopq"));                         // 17 characters
    assert(!lsCustomIdProblem("abcdefghijklmnop"));                         // 16
    assert(lsCustomIdCheck("series") == LS_ID_BUILTIN_START && lsCustomIdCheck("Series") == LS_ID_BUILTIN_START);   // {series_<n>}
    assert(!lsCustomIdProblem("series1") && !lsCustomIdProblem("myseries"));
    assert(lsCustomIdProblem("L3F9A2C") && lsCustomIdProblem("l3f9a2c"));         // internal-ID shape
    assert(!lsCustomIdProblem("L3F9A2X") && !lsCustomIdProblem("L3F9A2C1"));     // not that shape
    assert(lsCustomIdProblem("temp") && lsCustomIdProblem("TEMP") && lsCustomIdProblem("u_temp") && lsCustomIdProblem("clock"));
    assert(lsCustomIdProblem("rain") && lsCustomIdProblem("time") && lsCustomIdProblem("u") && lsCustomIdProblem("date"));   // prefixes of built-ins
    assert(!lsCustomIdProblem("rainy") && !lsCustomIdProblem("gartentemp"));
    assert(lsCustomIdProblem("rf3") && lsCustomIdProblem("rf17000008") && lsCustomIdProblem("RF2A"));   // legacy wireless placeholders
    assert(!lsCustomIdProblem("rfgarten") && !lsCustomIdProblem("rf"));

    // ---- add, find ----
    LogicalSensorTable t;
    assert(t.count() == 0);
    const int a = lsAdd(t, 0x17000008, "Garten Süd", fakeRnd);
    assert(a == 0 && t.count() == 1);
    assert(std::string(t.s[0].customId) == "17000008" && t.s[0].sourceId == 0x17000008);
    assert(strlen(t.s[0].internalId) == LS_INTERNAL_ID_LEN && t.s[0].internalId[0] == 'L' && lsCustomIdProblem(t.s[0].internalId));   // never a valid key
    assert(std::string(t.s[0].displayName) == "Garten Süd");
    assert(lsAdd(t, 0x17000008, "again", fakeRnd) < 0);              // radio ID bound already
    const int b = lsAdd(t, 0x900181A2, nullptr, fakeRnd);
    assert(b == 1 && strcmp(t.s[0].internalId, t.s[1].internalId) != 0);
    assert(lsFindByCustomId(t, "900181a2") == 1 && lsFindBySourceId(t, 0x900181A2) == 1 && lsFindByInternalId(t, t.s[1].internalId) == 1);
    assert(lsFindByCustomId(t, t.s[1].internalId) < 0);                            // an internal ID is no key
    assert(lsFindByInternalId(t, "900181A2") < 0);                             // a key is no internal ID

    // ---- the generation counter: a cache of internal ID -> source ID is valid while it matches ----
    {
        LogicalSensorTable g;
        uint32_t gen = g.gen();
        const int e = lsAdd(g, 0x17000008, nullptr, fakeRnd);
        assert(g.gen() != gen); gen = g.gen();                                                  // add
        assert(lsRebindRadioId(g, e, 0x17000009) && g.gen() != gen); gen = g.gen();             // re-bind
        assert(!lsRebindRadioId(g, e, 0) && g.gen() == gen);                                  // refused: unchanged
        LogicalSensor x;
        strcpy(x.internalId, "L00ABCD"); strcpy(x.customId, "ab"); x.sourceId = 0x17000010;
        assert(lsAppend(g, x) && g.gen() != gen); gen = g.gen();                                // append
        assert(!lsAppend(g, x) && g.gen() == gen);
        assert(lsSetCustomId(g, 0, "cd") && g.gen() == gen);                                  // names do not matter to a bind
        lsMove(g, 0, 1); (void)lsFindByCustomId(g, "cd"); (void)lsMineAt(g, 0); (void)lsEqual(g, g); (void)g.count();
        assert(g.gen() == gen);                                                               // readers and moves do not count
        lsRemove(g, 0); assert(g.gen() != gen); gen = g.gen();                                  // remove
        lsRemove(g, 7); assert(g.gen() == gen);                                               // nothing removed
        uint8_t blob[LS_BLOB_MAX];
        const size_t nb = lsPack(g, blob, sizeof blob);
        assert(lsUnpack(g, blob, nb) && g.gen() != gen); gen = g.gen();                         // unpack
        LogicalSensorTable h;
        g = h; assert(g.gen() != gen); gen = g.gen();                                           // the whole table replaced (restore, load)
        LogicalSensorTable copy(g); assert(copy.gen() == 0 && lsEqual(copy, g));              // a copy starts at 0
        assert(g.gen() == gen);
    }

    // ---- re-key ----
    assert(lsSetCustomId(t, 0, "garten"));
    assert(lsFindByCustomId(t, "GARTEN") == 0 && lsFindByCustomId(t, "17000008") < 0);
    assert(!lsSetCustomId(t, 1, "Garten"));                                // taken (case-insensitive)
    assert(!lsSetCustomId(t, 1, "temp") && !lsSetCustomId(t, 1, "a b"));
    const std::string internalId0 = t.s[0].internalId;
    assert(lsSetCustomId(t, 0, "beet") && internalId0 == t.s[0].internalId);             // the internal ID never changes

    // ---- re-bind (battery change) ----
    assert(lsRebindRadioId(t, 0, 0x17000023) && t.s[0].sourceId == 0x17000023);
    assert(lsFindBySourceId(t, 0x17000008) < 0 && lsFindBySourceId(t, 0x17000023) == 0);
    assert(std::string(t.s[0].customId) == "beet" && internalId0 == t.s[0].internalId);
    assert(!lsRebindRadioId(t, 1, 0x17000023));                              // bound to the other one

    // a new sensor whose proposed key is taken gets a suffix
    assert(lsSetCustomId(t, 1, "17000042"));
    const int c = lsAdd(t, 0x17000042, nullptr, fakeRnd);
    assert(c == 2 && std::string(t.s[2].customId) == "17000042_2");

    // ---- move, remove (order kept, packed) ----
    lsMove(t, 2, -1);
    assert(t.s[1].sourceId == 0x17000042 && t.s[2].sourceId == 0x900181A2);
    lsMove(t, 0, -1);                                                 // no-op at the top
    assert(t.s[0].sourceId == 0x17000023);
    lsRemove(t, 0);
    assert(t.count() == 2 && t.s[0].sourceId == 0x17000042 && t.s[1].sourceId == 0x900181A2 && !t.s[2].internalId[0]);

    // ---- internal IDs stay unique although the random source repeats ----
    {
        LogicalSensorTable u; seq = 0;
        lsAdd(u, 1, nullptr, dupRnd);
        lsAdd(u, 2, nullptr, dupRnd);
        assert(strcmp(u.s[0].internalId, u.s[1].internalId) != 0);
    }

    // ---- NVS blob round trip (lsPack / lsUnpack) ----
    {
        LogicalSensorTable p; seq = 0;
        assert(lsAdd(p, 0x17000008, "Garten S\xC3\xBC" "d", fakeRnd) == 0 && lsSetCustomId(p, 0, "garten"));
        assert(lsAdd(p, 0x900181A2, nullptr, fakeRnd) == 1);
        p.s[0].minRssiDbm = -95;
        uint8_t blob[LS_BLOB_MAX];
        const size_t n = lsPack(p, blob, sizeof blob);
        assert(n == 2 + 2 * LS_REC_SIZE && blob[0] == LS_BLOB_VERSION && blob[1] == 2);
        LogicalSensorTable q;
        assert(lsUnpack(q, blob, n) && lsEqual(p, q) && q.s[0].minRssiDbm == -95 && !strcmp(q.s[0].customId, "garten"));
        assert(lsPack(p, blob, n - 1) == 0);                          // too small: nothing
        // empty table
        LogicalSensorTable e;
        assert(lsPack(e, blob, sizeof blob) == 2 && lsUnpack(q, blob, 2) && q.count() == 0);
        // other layout / size / count: refused, empty
        lsPack(p, blob, sizeof blob);
        blob[0] = LS_BLOB_VERSION + 1;  assert(!lsUnpack(q, blob, n) && q.count() == 0);
        blob[0] = LS_BLOB_VERSION;
        assert(!lsUnpack(q, blob, n - 1) && !lsUnpack(q, blob, 1) && !lsUnpack(q, nullptr, 0));
        // a damaged entry is dropped, the others kept
        blob[2 + LS_REC_SIZE] = 'x';                                  // the 2nd internal ID
        assert(lsUnpack(q, blob, n) && q.count() == 1 && !strcmp(q.s[0].customId, "garten"));
        // a full table fits LS_BLOB_MAX
        LogicalSensorTable f; seq = 0;
        for (int i = 0; i < LS_BOARD_MAX; i++) assert(lsAdd(f, LS_BOARD_ID_BASE + 1 + i, "abcdefghijklmnopqrstuvwx", fakeRnd) == i);
        for (int i = 0; i < LS_MINE_MAX; i++) assert(lsAdd(f, 0x40000000u + i, "abcdefghijklmnopqrstuvwx", fakeRnd) == LS_BOARD_MAX + i);
        assert(f.count() == LS_MAX);
        assert(lsPack(f, blob, sizeof blob) == LS_BLOB_MAX && lsUnpack(q, blob, LS_BLOB_MAX) && lsEqual(f, q));
        // lsEqual sees every field
        q.s[5].minRssiDbm = -90; assert(!lsEqual(f, q));
        // lsAppend: as it is, but never a second internalId / key / radio ID
        LogicalSensorTable g;
        LogicalSensor x; strcpy(x.internalId, "L3F9A2C"); strcpy(x.customId, "garten"); x.sourceId = 1;
        assert(lsAppend(g, x) && !lsAppend(g, x));
        strcpy(x.internalId, "L3F9A2D"); assert(!lsAppend(g, x));          // key taken
        strcpy(x.customId, "beet");    assert(!lsAppend(g, x));          // radio ID taken
        x.sourceId = 2;            assert(lsAppend(g, x) && g.count() == 2);
        strcpy(x.internalId, "L3F9A2E"); strcpy(x.customId, "L3F9A2F"); x.sourceId = 3; assert(!lsAppend(g, x));   // key of the internalId shape
        assert(lsRadioIds(g).size() == 2 && lsRadioIds(g)[1] == 2);
    }

    // ---- one table: the board block in front, the ★ entries after it (lsensors.h, order invariant) ----
    {
        LogicalSensorTable m; seq = 0;
        assert(lsAdd(m, 0x17000008, "A", fakeRnd) == 0 && lsAdd(m, 0x17000009, "B", fakeRnd) == 1);
        // btEnsure-like inserts: a board entry goes to the front of the table, into the board block by its ID
        assert(lsAdd(m, LS_BOARD_ID_BASE + 3, "", fakeRnd) == 0);
        assert(lsAdd(m, LS_BOARD_ID_BASE + 1, "", fakeRnd) == 0);
        assert(lsAdd(m, LS_BOARD_ID_BASE + 2, "", fakeRnd) == 1);
        assert(m.s[0].sourceId == LS_BOARD_ID_BASE + 1 && m.s[1].sourceId == LS_BOARD_ID_BASE + 2 && m.s[2].sourceId == LS_BOARD_ID_BASE + 3);
        assert(m.s[3].sourceId == 0x17000008 && m.s[4].sourceId == 0x17000009 && m.count() == 5);
        assert(lsIsBoard(m.s[0]) && lsIsBoard(m.s[2]) && !lsIsBoard(m.s[3]));
        // ★ helpers: the table index is not a ★ position
        assert(lsMineCount(m) == 2 && lsMineAt(m, 0) == 3 && lsMineAt(m, 1) == 4 && lsMineAt(m, 2) == -1 && lsMineAt(m, -1) == -1);
        assert(lsMinePos(m, 3) == 0 && lsMinePos(m, 4) == 1 && lsMinePos(m, 0) == -1 && lsMinePos(m, 5) == -1 && lsMinePos(m, -1) == -1);
        // lsRadioIds / lsFindBySourceId: board entries are found by ID but are no radio IDs
        assert(lsRadioIds(m).size() == 2 && lsRadioIds(m)[0] == 0x17000008 && lsFindBySourceId(m, LS_BOARD_ID_BASE + 2) == 1);
        // lsMove: only inside the ★ block
        lsMove(m, 3, -1);                                              // up from the first ★ entry: would cross a board entry
        assert(m.s[3].sourceId == 0x17000008 && m.s[2].sourceId == LS_BOARD_ID_BASE + 3);
        lsMove(m, 2, 1);                                               // a board entry: not movable
        assert(m.s[2].sourceId == LS_BOARD_ID_BASE + 3 && m.s[3].sourceId == 0x17000008);
        lsMove(m, 3, 1);
        assert(m.s[3].sourceId == 0x17000009 && m.s[4].sourceId == 0x17000008);
        lsMove(m, 4, 1);                                               // at the end: no-op
        assert(m.s[4].sourceId == 0x17000008);
        // lsRemove closes the gap
        lsRemove(m, 1);
        assert(m.count() == 4 && m.s[1].sourceId == LS_BOARD_ID_BASE + 3 && lsMineCount(m) == 2);
        // lsAdd refuses at LS_MINE_MAX ★ entries even with the board block present
        LogicalSensorTable full; seq = 0;
        for (int i = 0; i < LS_BOARD_MAX; i++) assert(lsAdd(full, LS_BOARD_ID_BASE + 1 + i, "", fakeRnd) >= 0);
        for (int i = 0; i < LS_MINE_MAX; i++) assert(lsAdd(full, 0x40000000u + i, "", fakeRnd) == LS_BOARD_MAX + i);
        assert(lsAdd(full, 0x40000100u, "", fakeRnd) < 0 && lsAdd(full, LS_BOARD_ID_BASE + 0x100, "", fakeRnd) < 0 && full.count() == LS_MAX);
        lsRemove(full, LS_BOARD_MAX + 5);                              // one ★ place free: the next ★ entry goes to the end
        assert(lsAdd(full, 0x40000100u, "", fakeRnd) == LS_MAX - 1);
        // table with ★ entries only (a 4.0.x state): inserting board entries puts them in front
        LogicalSensorTable star; seq = 0;
        lsAdd(star, 0x17000008, "", fakeRnd);
        lsAdd(star, LS_BOARD_ID_BASE + 5, "", fakeRnd);
        assert(star.s[0].sourceId == LS_BOARD_ID_BASE + 5 && star.s[1].sourceId == 0x17000008);
    }

    // ---- NVS blob version 2 with flags and board entries; version 1 (4.0.x) is read, every entry becomes a ★ entry ----
    {
        LogicalSensorTable p; seq = 0;
        assert(lsAdd(p, 0x17000008, "Garten", fakeRnd) >= 0 && lsAdd(p, LS_BOARD_ID_BASE + 2, "", fakeRnd) == 0);
        p.s[0].flags = 0x01;   // reserved byte: stored as is p.s[1].minRssiDbm = -80;
        uint8_t blob[LS_BLOB_MAX];
        const size_t n = lsPack(p, blob, sizeof blob);
        assert(n == 2 + 2 * LS_REC_SIZE && blob[0] == 2 && LS_BLOB_VERSION == 2);
        LogicalSensorTable q;
        assert(lsUnpack(q, blob, n) && lsEqual(p, q) && q.s[0].flags == 0x01 && !q.s[1].flags && lsIsBoard(q.s[0]));
        // a 4.0.x blob: version 1, 55-byte records without flags
        uint8_t v1[2 + 2 * LS_REC_SIZE_V1];
        v1[0] = 1; v1[1] = 2;
        for (int i = 0; i < 2; i++) {
            uint8_t* d = v1 + 2 + i * LS_REC_SIZE_V1;
            const uint8_t* src = blob + 2 + i * LS_REC_SIZE;
            memcpy(d, src, LS_REC_SIZE_V1);
        }
        LogicalSensorTable old;
        assert(lsUnpack(old, v1, sizeof v1) && old.count() == 2 && old.s[0].flags == 0 && old.s[1].flags == 0);
        assert(old.s[0].sourceId == LS_BOARD_ID_BASE + 2 && old.s[1].sourceId == 0x17000008 && old.s[1].minRssiDbm == p.s[1].minRssiDbm);
        assert(!strcmp(old.s[1].customId, p.s[1].customId) && !strcmp(old.s[1].internalId, p.s[1].internalId));
        assert(!lsUnpack(old, v1, sizeof v1 - 1) && old.count() == 0);   // a v1 blob has its own size
        // a real v1 table: ★ entries only, they stay in order
        LogicalSensorTable star; seq = 0;
        lsAdd(star, 0x17000008, "", fakeRnd); lsAdd(star, 0x17000009, "", fakeRnd);
        uint8_t w[2 + 2 * LS_REC_SIZE_V1];
        w[0] = 1; w[1] = 2;
        uint8_t full[LS_BLOB_MAX];
        lsPack(star, full, sizeof full);
        for (int i = 0; i < 2; i++) memcpy(w + 2 + i * LS_REC_SIZE_V1, full + 2 + i * LS_REC_SIZE, LS_REC_SIZE_V1);
        assert(lsUnpack(old, w, sizeof w) && old.s[0].sourceId == 0x17000008 && old.s[1].sourceId == 0x17000009 && lsMineCount(old) == 2);
    }

    // ---- internal ID shape ----
    assert(lsIsInternalId("L3F9A2C") && lsIsInternalId("L000000"));
    assert(!lsIsInternalId("l3f9a2c") && !lsIsInternalId("L3F9A2") && !lsIsInternalId("L3F9A2C0") && !lsIsInternalId("L3f9A2C") && !lsIsInternalId("") && !lsIsInternalId(nullptr));

    // (placeholder names: test/firmware_names.cpp)

    // ---- the ★ state on the table (rf_sensors_data.cpp): name and minimum move with it ----
    {
        lsTestTable() = LogicalSensorTable();
        snprintf(gCfg.rfNames, sizeof(gCfg.rfNames), "17000008:Garten|30000001:Nachbar");
        rfListsEdit([] { gCfg.rfIgnore[0] = '\0'; snprintf(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), "17000008:-95"); });   // the lists only under their lock
        assert(rfSetState(0x17000008, RF_STATE_MINE) && lsTestTable().count() == 1);
        const LogicalSensor& m = lsTestTable().s[0];
        assert(!strcmp(m.displayName, "Garten") && m.minRssiDbm == -95 && !strcmp(m.customId, "17000008") && lsIsInternalId(m.internalId));
        assert(std::string(gCfg.rfNames) == "30000001:Nachbar" && !gCfg.rfMinRssi[0]);   // moved, not copied
        assert(!strcmp(rfNameOf(0x17000008), "Garten") && rfMinRssiOf(0x17000008) == -95 && !strcmp(rfNameOf(0x30000001), "Nachbar"));
        lsTestTable().s[0].minRssiDbm = -90;                                       // edited in the table
        assert(rfMinRssiOf(0x17000008) == -90);
        assert(rfStateOf(0x17000008) == RF_STATE_MINE && rfStateOf(0x30000001) == RF_STATE_RECEIVED);
        // given up: back to the received-only lists
        assert(rfSetState(0x17000008, RF_STATE_RECEIVED) && lsTestTable().count() == 0);
        assert(!strcmp(rfNameOf(0x17000008), "Garten") && rfMinRssiOf(0x17000008) == -90);
        // ★ again: a new internal ID (never reused)
        assert(rfSetState(0x17000008, RF_STATE_MINE) && lsTestTable().count() == 1);
        // hidden from ★: out of the table, into the hidden list
        assert(rfSetState(0x17000008, RF_STATE_HIDDEN) && lsTestTable().count() == 0 && rfStateOf(0x17000008) == RF_STATE_HIDDEN);
        assert(rfSetState(0x17000008, RF_STATE_MINE) && rfStateOf(0x17000008) == RF_STATE_MINE && !gCfg.rfIgnore[0]);
        // the ★ order on the table
        assert(rfSetState(0x30000001, RF_STATE_MINE) && lsTestTable().count() == 2 && lsTestTable().s[1].sourceId == 0x30000001);
        assert(rfMoveMine(0x30000001, -1) && lsTestTable().s[0].sourceId == 0x30000001 && !rfMoveMine(0x30000001, -1));
        assert(!rfMoveMine(0x17000008, 1) && !rfMoveMine(0x12345678, -1));
        // a full table refuses, nothing changes
        for (uint32_t k = 0; lsMineCount() < LS_MINE_MAX; k++) assert(rfSetState(0x50000000u + k, RF_STATE_MINE));
        assert(!rfSetState(0x60000000u, RF_STATE_MINE) && rfStateOf(0x60000000u) == RF_STATE_RECEIVED);
        lsTestTable() = LogicalSensorTable(); gCfg.rfNames[0] = '\0';
        rfListsEdit([] { gCfg.rfMinRssi[0] = '\0'; });
    }

    // ---- battery change: same kind, "replaces?" candidate ----
    {
        lsTestTable() = LogicalSensorTable(); rfListsEdit([] { gCfg.rfIgnore[0] = '\0'; });
        auto mk = [](uint32_t id, int proto, uint8_t type, const char* model, unsigned long first, unsigned long last) {
            RfSensorReading r; r.used = true; r.id = id; r.proto = proto; r.type = type; r.model = model;
            r.firstMs = first; r.lastMs = last; return r;
        };
        const RfSensorReading it = mk(0x17000008, RF_PROTO_ITPLUS17, 0, nullptr, 1, 1000);
        const RfSensorReading itHum = mk(0x17000108, RF_PROTO_ITPLUS17, 0, nullptr, 1, 1000);
        assert(rfSameKind(it, mk(0x17000023, RF_PROTO_ITPLUS17, 0, nullptr, 1, 1)));
        assert(!rfSameKind(it, itHum));                                            // humidity variant
        assert(!rfSameKind(it, mk(0x09000023, RF_PROTO_ITPLUS9, 0, nullptr, 1, 1)));   // other protocol
        assert(rfSameKind(mk(1, RF_PROTO_FINEOFFSET, 0, "WS90", 1, 1), mk(2, RF_PROTO_FINEOFFSET, 0, "WS90", 1, 1)));
        assert(!rfSameKind(mk(1, RF_PROTO_FINEOFFSET, 0, "WS90", 1, 1), mk(2, RF_PROTO_FINEOFFSET, 0, "WH31", 1, 1)));
        assert(rfSameKind(mk(1, RF_PROTO_BRESSER, 1, nullptr, 1, 1), mk(2, RF_PROTO_BRESSER, 1, nullptr, 1, 1)));
        assert(!rfSameKind(mk(1, RF_PROTO_BRESSER, 1, nullptr, 1, 1), mk(2, RF_PROTO_BRESSER, 2, nullptr, 1, 1)));

        assert(rfSetState(0x17000008, RF_STATE_MINE));
        const unsigned long fresh = rfFreshMs(it), later = 1000 + fresh + 5000;
        RfSensorReading all[4];
        all[0] = it;
        all[1] = mk(0x17000023, RF_PROTO_ITPLUS17, 0, nullptr, later - 2000, later - 1000);   // new, after the silence
        assert(rfReplaceCandidate(all, 4, all[0], later) == 1);
        assert(rfReplaceCandidate(all, 4, all[0], 1000 + fresh - 1) == -1);                  // star still fresh
        all[2] = mk(0x17000040, RF_PROTO_ITPLUS17, 0, nullptr, later - 500, later - 100);    // a second candidate
        assert(rfReplaceCandidate(all, 4, all[0], later) == -1);                             // ambiguous: no offer
        all[2] = mk(0x17000141, RF_PROTO_ITPLUS17, 0, nullptr, later - 500, later - 100);    // other variant: no candidate
        assert(rfReplaceCandidate(all, 4, all[0], later) == 1);
        all[2] = mk(0x17000050, RF_PROTO_ITPLUS17, 0, nullptr, 500, later - 100);            // there before the silence: neighbour
        assert(rfReplaceCandidate(all, 4, all[0], later) == 1);                              // an ID that was already there is no candidate; still one
        all[2] = RfSensorReading();
        all[1].firstMs = 1000 + 30000;                                                        // battery change: new ID 30 s after the last packet
        assert(rfReplaceCandidate(all, 4, all[0], later) == 1);                              // offered (inside the old freshness window)
        all[1].firstMs = 900;                                                                 // heard while the star spoke
        assert(rfReplaceCandidate(all, 4, all[0], later) == -1);
        all[1].firstMs = later - 2000;
        assert(rfSetState(0x17000023, RF_STATE_HIDDEN));                                      // hidden: no offer
        assert(rfReplaceCandidate(all, 4, all[0], later) == -1);
        assert(rfSetState(0x17000023, RF_STATE_RECEIVED));
        // the re-bind itself keeps internalId / key / name; the new ID is ★, the old one received-only again
        char internalId[8]; strcpy(internalId, lsTestTable().s[0].internalId);
        assert(lsRebindRadioId(lsTestTable(), 0, 0x17000023) && rfStateOf(0x17000023) == RF_STATE_MINE && rfStateOf(0x17000008) == RF_STATE_RECEIVED);
        assert(std::string(lsTestTable().s[0].internalId) == internalId && std::string(lsTestTable().s[0].customId) == "17000008");
        lsTestTable() = LogicalSensorTable();
    }

    // ---- network entries: readable default custom ID net1 .. net4 (new entries, and old ones still on the hex default) ----
    {
        LogicalSensorTable t;
        assert(lsAdd(t, 0xE1000002UL, "", lsRandom) == 0 && !strcmp(t[0].customId, "net2"));
        assert(lsAdd(t, 0x17000008, "", lsRandom) >= 0 && lsFindByCustomId(t, "17000008") >= 0);        // other kinds keep the hex default
        LogicalSensorTable old;
        assert(lsAdd(old, 0xE1000001UL, "", lsRandom) == 0 && lsAdd(old, 0xE1000003UL, "", lsRandom) == 1);
        snprintf(old.s[0].customId, sizeof old.s[0].customId, "E1000001");     // an old build's default
        snprintf(old.s[1].customId, sizeof old.s[1].customId, "wetter");       // a user-set ID stays
        uint8_t blob[LS_BLOB_MAX]; const size_t nb = lsPack(old, blob, sizeof blob);
        LogicalSensorTable q;
        assert(nb && lsUnpack(q, blob, nb) && !strcmp(q[0].customId, "net1") && !strcmp(q[1].customId, "wetter"));
    }
    // ---- the node's accessors (lsensors.h): the table itself is private, everything goes through copies ----
    {
        lsTestTable() = LogicalSensorTable();
        LogicalSensor e; int idx = -9;
        assert(lsCount() == 0 && !lsGet(0, e) && !lsGetBySourceId(0x17000008, e, &idx) && idx == -1 && !e.internalId[0]);
        assert(lsAdd(lsTestTable(), 0xE3000001UL, "", lsRandom) == 0);                    // a board entry: the front block
        assert(lsAdd(lsTestTable(), 0x17000008, "Garten", lsRandom) == 1);
        assert(lsAdd(lsTestTable(), 0xE1000001UL, "Net", lsRandom) == 2);
        assert(lsAdd(lsTestTable(), 0xE2000001UL, "Comp", lsRandom) == 3);
        assert(lsCount() == 4 && lsMineCount() == 3);
        assert(lsGet(1, e) && !strcmp(e.displayName, "Garten") && !lsGet(4, e) && !lsGet(-1, e));
        assert(lsGetBySourceId(0x17000008, e, &idx) && idx == 1);
        char iid[8]; strcpy(iid, e.internalId);
        assert(lsGetByInternalId(iid, e, &idx) && idx == 1 && lsGetByCustomId("17000008", e, &idx) && idx == 1);
        assert(lsGetByCustomId("17000008", e) && !lsGetByCustomId("nope", e) && !lsGetByInternalId("", e));
        assert(lsMineEntry(0, e, &idx) && idx == 1 && lsMineEntry(2, e, &idx) && idx == 3 && !lsMineEntry(3, e));
        assert(lsMinePosBySourceId(0xE1000001UL) == 1 && lsMinePosBySourceId(0xE3000001UL) == -1 && lsMinePosBySourceId(7) == -1);
        uint32_t ids[LS_MINE_MAX];
        assert(lsMineIds(ids) == 3 && ids[0] == 0x17000008 && ids[2] == 0xE2000001UL && lsMineIdList().size() == 3);
        assert(lsKindOf(lsTestTable()[0]) == LSK_BOARD && lsKindOf(lsTestTable()[1]) == LSK_RADIO && lsKindOf(lsTestTable()[2]) == LSK_NETWORK && lsKindOf(lsTestTable()[3]) == LSK_COMPUTED);
        // the iteration: kinds, order, stop
        std::string seen;
        lsForEach(LSK_RADIO | LSK_COMPUTED, [&](int i, const LogicalSensor& c) { seen += std::to_string(i) + ":" + c.displayName + " "; });
        assert(seen == "1:Garten 3:Comp ");
        int visited = 0;
        lsForEach(LSK_ALL, [&](int, const LogicalSensor&) -> bool { visited++; return visited < 2; });
        assert(visited == 2);
        // whole-table access under the lock; the edits count `gen`
        const uint32_t g0 = lsGen();
        int mine = 0;
        lsWithTable([&](const LogicalSensorTable& t) { mine = lsMineCount(t); });
        assert(mine == 3 && lsGen() == g0);
        lsEdit([&](LogicalSensorTable& t) { assert(lsRebindRadioId(t, 1, 0x17000009)); });
        assert(lsGen() != g0 && lsGetBySourceId(0x17000009, e) && !lsGetBySourceId(0x17000008, e));
        // the setters
        assert(lsSetDisplayName(1, "Beet") && lsSetMinRssi(1, -90));
        assert(lsGet(1, e) && !strcmp(e.displayName, "Beet") && e.minRssiDbm == -90);
        // copy out and back in (NVS save / restore)
        std::unique_ptr<LogicalSensorTable> snap(new LogicalSensorTable());
        lsSnapshotTable(*snap);
        assert(lsEqual(*snap, lsTestTable()));
        lsReplace(LogicalSensorTable());
        assert(lsCount() == 0);
        const uint32_t g1 = lsGen();
        lsReplace(*snap);
        assert(lsCount() == 4 && lsGen() != g1 && lsGetBySourceId(0x17000009, e));
        lsTestTable() = LogicalSensorTable();
    }

    printf("Firmware logical sensors passed.\n");
    return 0;
}
