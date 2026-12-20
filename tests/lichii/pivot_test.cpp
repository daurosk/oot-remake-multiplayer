// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <cmath>
#include <cstring>
#include <map>
#include <vector>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "coop_brain_state.h"
#include "coop_pivot.h"
#include "coop/protocol/codec.hpp"

using CoopPivot::Follower;

TEST_CASE("pivot: directions are eighths of a lap, 45 degrees each (run st-pivot3: a push to yaw -45 read flag 7)") {
    CHECK(CoopPivot::YawOfDir(0) == doctest::Approx(0.0f));
    CHECK(CoopPivot::YawOfDir(7) == doctest::Approx(-45.0f));
    CHECK(CoopPivot::YawOfDir(1) == doctest::Approx(45.0f));
    CHECK(CoopPivot::YawOfDir(5) == doctest::Approx(-135.0f));
    CHECK(std::fabs(CoopPivot::YawOfDir(4)) == doctest::Approx(180.0f));
    CHECK(CoopPivot::YawOfDir(8) == doctest::Approx(0.0f));
    CHECK(CoopPivot::Short(170.0f, -170.0f) == doctest::Approx(20.0f));  // across the seam, the short way
    CHECK(CoopPivot::Short(-170.0f, 170.0f) == doctest::Approx(-20.0f));
}

TEST_CASE("pivot: another player's push turns ours the short way at the game's speed, once it has rested") {
    Follower f;
    CHECK_FALSE(f.Look(1000, 0.0f, 0));
    CHECK_FALSE(f.Look(1100, 0.0f, 7));  // the flag says one push on, but our floor was seen still only now
    const auto t = f.Look(1700, 0.0f, 7);  // still 0.6 s
    REQUIRE(t);
    CHECK(t->from == doctest::Approx(0.0f));
    CHECK(t->to == doctest::Approx(-45.0f));
    CHECK(t->ms == 1400);
    CHECK(t->At(1700 + 700) == doctest::Approx(-22.5f));
    CHECK(t->At(9000) == doctest::Approx(-45.0f));
    // While it is driven no second turn starts, and our writes are not taken for anything else.
    CHECK_FALSE(f.Look(2000, -10.0f, 7));
    CHECK(f.Driving());
    CHECK_FALSE(f.Look(3200, -45.0f, 7));  // done, at the direction
    CHECK_FALSE(f.Driving());
    CHECK_FALSE(f.Look(4000, -45.0f, 7));
    // Two pushes at once (a late flag): one turn of 90 degrees, twice as long.
    const auto two = f.Look(4100, -45.0f, 5);
    REQUIRE(two);
    CHECK(two->to == doctest::Approx(-135.0f));
    CHECK(two->ms == 2800);
}

TEST_CASE("pivot: our own player's push is never fought, however slowly it starts (run st-pivot3 v4)") {
    Follower f;
    CHECK_FALSE(f.Look(1000, 0.0f, 0));
    CHECK_FALSE(f.Look(1700, 0.0f, 0));
    // The grab: the floor creeps (0.2 degrees a look), the flag still 0: a moving floor is never turned.
    float yaw = 0.0f;
    for (std::uint64_t ms = 1733; ms < 2500; ms += 33) {
        yaw -= 0.2f;
        CHECK_FALSE(f.Look(ms, yaw, 0));
    }
    // Held part way (the player stops pushing): still, but not at a resting place.
    CHECK_FALSE(f.Look(2600, -20.0f, 0));
    CHECK_FALSE(f.Look(3600, -20.0f, 0));
    // The push ends at -45 with the flag 7: nothing to do.
    CHECK_FALSE(f.Look(4000, -45.0f, 7));
    CHECK_FALSE(f.Look(5000, -45.0f, 7));
    CHECK_FALSE(f.Driving());
}

TEST_CASE("pivot: no direction known, a new room, a broken read") {
    Follower f;
    CHECK_FALSE(f.Look(1000, 0.0f, std::nullopt));
    CHECK_FALSE(f.Look(2000, 0.0f, std::nullopt));
    CHECK_FALSE(f.Look(2100, NAN, 2));
    CHECK_FALSE(f.Look(2200, 0.0f, 2));
    REQUIRE(f.Look(2900, 0.0f, 2));
    f.Reset();
    CHECK_FALSE(f.Driving());
    CHECK_FALSE(f.Look(3000, 90.0f, 2));  // the room loaded again at the direction
    CHECK_FALSE(f.Look(4000, 90.0f, 2));
}

namespace {

std::string ObjectsSource() {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_objects.cpp",
                    std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// The text of the function that starts with `head` up to the closing brace at column 0 (or 4 for a member).
std::string Body(const std::string& text, const std::string& head, const std::string& end) {
    const auto at = text.find(head);
    if (at == std::string::npos) return {};
    const auto stop = text.find(end, at);
    return text.substr(at, stop == std::string::npos ? std::string::npos : stop - at);
}

}  // namespace

TEST_CASE("pivot: row 362: the floor follows in normal play, not only with the debug or cheat switch") {
    // Before: OnFrame ran Frame() (and so Pivot) only with LICHII_COOP_DEBUG_OBJECTS or LICHII_COOP_OBJECTS_CHEAT,
    // so in a player's game no floor ever followed another player's push (the host's room stayed still).
    const std::string text = ObjectsSource();
    REQUIRE_FALSE(text.empty());
    const std::string on_frame = Body(text, "void OnFrame(Core::System& system) {", "\n}\n");
    REQUIRE_FALSE(on_frame.empty());
    CHECK(on_frame.find(".Frame(system)") != std::string::npos);
    CHECK(on_frame.find("debug_") == std::string::npos);
    CHECK(on_frame.find("cheat_") == std::string::npos);
    const std::string frame = Body(text, "    void Frame(Core::System& system) {", "\n    }\n");
    CHECK(frame.find("Pivot(system);") != std::string::npos);
    CHECK(frame.find("if (debug_)") != std::string::npos);  // the debug walk keeps its own switch
    // Solo and co-op idle: the floor is the game's own.
    const std::string pivot = Body(text, "    void Pivot(Core::System& system) {", "\n    }\n");
    CHECK(pivot.find("!sharing_") != std::string::npos);
}

TEST_CASE("pivot: row 362: the grab note's flag is the one coop_dungeon shares") {
    CHECK(coop::protocol::flag_hash(CoopPivot::kSwitchFlag) == CoopPivot::kSwitchFlagHash);
    CHECK(coop::protocol::flag_hash(CoopPivot::kFlag) == CoopPivot::kFlagHash);
}

namespace {

// A guest memory of a few cells: the floor actor's blackboard as the game lays it out (coop_brain_state.h addr).
struct FakeBoard {
    std::map<std::uint64_t, std::vector<std::uint8_t>> cells;
    void Put(std::uint64_t at, const void* v, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(v);
        cells[at] = std::vector<std::uint8_t>(b, b + n);
    }
    void Put64(std::uint64_t at, std::uint64_t v) { Put(at, &v, 8); }
    void Put32(std::uint64_t at, std::int32_t v) { Put(at, &v, 4); }
    void PutText(std::uint64_t at, const std::string& s) { Put(at, s.c_str(), s.size() + 1); }
    // Reads within one cell only (a read past it or of an unknown address fails, as an unmapped one would).
    CoopPivot::ReadFn Reader() const {
        return [this](std::uint64_t a, void* out, std::size_t n) {
            for (const auto& [at, bytes] : cells) {
                if (a >= at && a + n <= at + bytes.size()) {
                    std::memcpy(out, bytes.data() + (a - at), n);
                    return true;
                }
            }
            return false;
        };
    }
};

// One AINB file of the fake: its own name, its s32 and bool blackboard names (coop_pivot.h ai: the game's layout).
struct FakeAinb {
    std::string name;
    std::vector<std::string> s32;
    std::vector<std::string> bools;
};

void PutBytes(FakeBoard& m, std::uint64_t at, std::vector<std::uint8_t> bytes) { m.Put(at, bytes.data(), bytes.size()); }

template <typename T>
void Poke(std::vector<std::uint8_t>& cell, std::size_t at, T v) {
    std::memcpy(cell.data() + at, &v, sizeof v);
}

// A graph at `graph` (+0x100 its file, +0x200 its bytes, +0x600 its names, +0x800 its board, +0xa00 its values),
// whose node list is `nodes` and whose own board holds `s32_values` / `bool_values` in the order of its names.
void PutGraph(FakeBoard& m, std::uint64_t graph, const FakeAinb& f, const std::vector<std::uint64_t>& nodes,
              const std::vector<std::int32_t>& s32_values, const std::vector<std::uint8_t>& bool_values,
              std::uint64_t caller = 0) {
    namespace a = CoopPivot::ai;
    const std::uint64_t file = graph + 0x100, bytes = graph + 0x200, names = graph + 0x600, board = graph + 0x800,
                        values = graph + 0xa00, list = graph + 0xc00;
    std::vector<std::uint8_t> g(0xb0);
    Poke<std::uint64_t>(g, a::kGraphFile, file);
    Poke<std::uint64_t>(g, a::kGraphBoard, board);
    Poke<std::uint32_t>(g, a::kGraphNodeCount, static_cast<std::uint32_t>(nodes.size()));
    Poke<std::uint64_t>(g, a::kGraphNodes, list);
    Poke<std::uint64_t>(g, a::kGraphCaller, caller);
    PutBytes(m, graph, g);
    std::vector<std::uint8_t> l(8 * nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) Poke<std::uint64_t>(l, 8 * i, nodes[i]);
    PutBytes(m, list, l);
    std::vector<std::uint8_t> fc(0x38);
    Poke<std::uint64_t>(fc, a::kFileBytes, bytes);
    Poke<std::uint64_t>(fc, a::kFileNames, names);
    PutBytes(m, file, fc);
    // The bytes: the file's name at pool offset 0, each key name 0x40 apart after it.
    std::vector<std::uint8_t> hdr(0x28);
    Poke<std::uint32_t>(hdr, a::kBytesName, 0);
    Poke<std::int32_t>(hdr, a::kBytesStrings, 0x100);
    PutBytes(m, bytes, hdr);
    m.PutText(bytes + 0x100, f.name);
    std::vector<std::uint8_t> t(a::kNamesEntries + 8 * (f.s32.size() + f.bools.size()));
    Poke<std::uint16_t>(t, a::kNamesS32, static_cast<std::uint16_t>(f.s32.size()));
    Poke<std::uint16_t>(t, a::kNamesS32 + 2, 0);
    Poke<std::uint16_t>(t, a::kNamesBool, static_cast<std::uint16_t>(f.bools.size()));
    Poke<std::uint16_t>(t, a::kNamesBool + 2, static_cast<std::uint16_t>(f.s32.size()));
    std::size_t k = 0;
    for (const auto* group : {&f.s32, &f.bools}) {
        for (const std::string& key : *group) {
            const std::uint32_t off = 0x40 * static_cast<std::uint32_t>(k + 1);
            Poke<std::uint32_t>(t, a::kNamesEntries + 8 * k, off | 0x40000000u);  // high bits: flags, not the name
            m.PutText(bytes + 0x100 + off, key);
            ++k;
        }
    }
    PutBytes(m, names, t);
    std::vector<std::uint8_t> b(0x120);
    Poke<std::uint64_t>(b, a::kBoardFile, file);
    Poke<std::uint32_t>(b, a::kBoardS32Count, static_cast<std::uint32_t>(s32_values.size()));
    Poke<std::uint64_t>(b, a::kBoardS32Values, values);
    Poke<std::uint32_t>(b, a::kBoardBoolCount, static_cast<std::uint32_t>(bool_values.size()));
    Poke<std::uint64_t>(b, a::kBoardBoolValues, values + 0x100);
    PutBytes(m, board, b);
    m.Put(values, s32_values.data(), 4 * s32_values.size());
    m.Put(values + 0x100, bool_values.data(), bool_values.size());
}

// A runner's state at `state` listing `node` (its nodes at +0x100).
void PutState(FakeBoard& m, std::uint64_t state, std::uint64_t node) {
    namespace a = CoopPivot::ai;
    std::vector<std::uint8_t> s(0xa0);
    Poke<std::int32_t>(s, a::kStateCount, 1);
    Poke<std::uint64_t>(s, a::kStateNodes, state + 0x100);
    PutBytes(m, state, s);
    std::vector<std::uint8_t> items(0x10);
    Poke<std::uint64_t>(items, 0, node);
    Poke<std::uint32_t>(items, 8, 3);
    PutBytes(m, state + 0x100, items);
}

// A node at `node` of graph `graph`, its +0x28 `module_state` (0: none).
void PutNode(FakeBoard& m, std::uint64_t node, std::uint64_t graph, std::uint64_t module_state) {
    std::vector<std::uint8_t> n(0x30);
    Poke<std::uint64_t>(n, CoopPivot::ai::kNodeGraph, graph);
    Poke<std::uint64_t>(n, CoopPivot::ai::kNodeModuleState, module_state);
    PutBytes(m, node, n);
}

// The floor as the game holds it: actor 0x1000 -> components 0x2000 -> AI 0x3000 -> runners 0x3100 (2, one empty)
// -> entry 0x3300 -> runner 0x3400 -> [+0x20] 0x3500 -> state 0x3600 listing node 0x4000 of the root graph 0x10000.
// The root's node 0x4100 calls the Capstan module (its state 0x6000 lists node 0x6800 of graph 0x20000, whose
// caller is 0x4100). Node 0x4200's +0x28 leads to a graph that names another caller: not a module of ours.
// fix-pivot-no-ai-boards: the floor's AI is an object's ([table + 0x48], its list at +0x28), not a BSA
// ([table + 0x188], its list at +0x1b0); `bsa` builds the BSA's instead.
FakeBoard MakeAiFloor(bool bsa = false) {
    namespace a = CoopPivot::ai;
    FakeBoard m;
    m.Put64(0x1000 + a::kActorComponents, 0x2000);
    m.Put64(0x2000 + (bsa ? a::kComponentAi : a::kComponentObjAi), 0x3000);
    m.Put64(0x3000 + (bsa ? a::kAiRunners : a::kObjAiRunners), 0x3100);
    std::vector<std::uint8_t> runners(0x10);
    Poke<std::uint32_t>(runners, 0, 2);
    Poke<std::uint64_t>(runners, a::kRunnersEntries, 0x3200);
    PutBytes(m, 0x3100, runners);
    std::vector<std::uint8_t> entries(0x10);
    Poke<std::uint64_t>(entries, 0, 0);
    Poke<std::uint64_t>(entries, 8, 0x3300);
    PutBytes(m, 0x3200, entries);
    m.Put64(0x3300 + a::kEntryRunner, 0x3400);
    m.Put64(0x3400 + a::kRunnerState, 0x3500);
    m.Put64(0x3500, 0x3600);
    PutState(m, 0x3600, 0x4000);
    PutNode(m, 0x4000, 0x10000, 0);
    PutNode(m, 0x4100, 0x10000, 0x6000);
    PutNode(m, 0x4200, 0x10000, 0x7000);
    PutGraph(m, 0x10000, {"Obj_ForestTemple_PivotedFloor_A_01.root", {"InitialDirIndex"}, {"IsDebugCreate", "CanRidden"}},
             {0x4000, 0x4100, 0, 0x4200}, {0}, {0, 1});
    PutState(m, 0x6000, 0x6800);
    PutNode(m, 0x6800, 0x20000, 0);
    PutGraph(m, 0x20000,
             {"Capstan.module", {"CurrentRotateState", "CurrentDirIndexX", "CurrentDirIndex", "MovedDirIndex"},
              {"IsRotating"}},
             {0x6800}, {0, 5, 3, 3}, {0}, 0x4100);
    PutState(m, 0x7000, 0x7800);
    PutNode(m, 0x7800, 0x30000, 0);
    PutGraph(m, 0x30000, {"Other.module", {"CurrentDirIndex"}, {}}, {0x7800}, {6}, {}, 0x9999);
    return m;
}

}  // namespace

TEST_CASE("pivot: row 362: a direction is kept as the floor's AI keeps it, 0 to 7") {
    CHECK(CoopPivot::DirOf(0) == 0);
    CHECK(CoopPivot::DirOf(7) == 7);
    CHECK(CoopPivot::DirOf(8) == 0);
    CHECK(CoopPivot::DirOf(-1) == 7);
    CHECK(CoopPivot::DirOf(-9) == 7);
    CHECK(CoopPivot::DirOf(15) == 7);
}

TEST_CASE("pivot: fix-pivot-dir-keys: the floor's AI graphs are its root and, through the call, its Capstan module") {
    const FakeBoard m = MakeAiFloor();
    const auto read = m.Reader();
    const auto graphs = CoopPivot::AiGraphsOf(read, 0x1000);
    REQUIRE(graphs.size() == 2);
    CHECK(graphs[0].graph == 0x10000);
    CHECK(graphs[0].board == 0x10800);
    CHECK(graphs[0].file == "Obj_ForestTemple_PivotedFloor_A_01.root");
    CHECK(graphs[1].graph == 0x20000);
    CHECK(graphs[1].board == 0x20800);
    CHECK(graphs[1].file == "Capstan.module");
    CHECK(CoopPivot::GraphFiles(graphs) == "Obj_ForestTemple_PivotedFloor_A_01.root, Capstan.module");
    // No actor, a broken chain: no graph, never a guess.
    CHECK(CoopPivot::AiGraphsOf(read, 0).empty());
    CHECK(CoopPivot::AiGraphsOf(read, 0x9000).empty());
    CHECK(CoopPivot::GraphFiles({}) == "none");
}

TEST_CASE("pivot: fix-pivot-no-ai-boards: an object's AI component is walked, not only a BSA's") {
    namespace a = CoopPivot::ai;
    // Rows 1296/1304: the floor has no BSA, so walking [table + 0x188] alone found no graph ("(none)").
    FakeBoard m = MakeAiFloor();
    CHECK(CoopPivot::GraphFiles(CoopPivot::AiGraphsOf(m.Reader(), 0x1000)) ==
          "Obj_ForestTemple_PivotedFloor_A_01.root, Capstan.module");
    // A BSA with an empty list beside it changes nothing.
    m.Put64(0x2000 + a::kComponentAi, 0x5000);
    m.Put64(0x5000 + a::kAiRunners, 0x5100);
    std::vector<std::uint8_t> none(0x10);
    PutBytes(m, 0x5100, none);
    REQUIRE(CoopPivot::FindAiKey(m.Reader(), 0x1000, CoopPivot::kDirKeys[1], true));
    CHECK(CoopPivot::FindAiKey(m.Reader(), 0x1000, CoopPivot::kDirKeys[1], true)->board == 0x20800);
    // An actor whose AI is its BSA (an enemy's) is still found the old way.
    const FakeBoard e = MakeAiFloor(true);
    CHECK(CoopPivot::AiGraphsOf(e.Reader(), 0x1000).size() == 2);
    // No AI component at all: none, never a guess.
    FakeBoard n = MakeAiFloor();
    n.cells.erase(0x2000 + a::kComponentObjAi);
    CHECK(CoopPivot::AiGraphsOf(n.Reader(), 0x1000).empty());
}

TEST_CASE("pivot: fix-pivot-dir-keys: the direction keys are found in the module's own board by their whole name") {
    // Row 651: they were looked for in the actor's blackboard, which holds neither (its pack's tables name only
    // GrabObject_MoveState, InitialDirIndexGameDataPath and IsSuccessSetSaddleOffset).
    const FakeBoard m = MakeAiFloor();
    const auto read = m.Reader();
    const auto dir = CoopPivot::FindAiKey(read, 0x1000, CoopPivot::kDirKeys[0], true);
    REQUIRE(dir);
    CHECK(dir->board == 0x20800);
    CHECK(dir->index == 2);  // "CurrentDirIndexX" before it is not taken for it
    CHECK(dir->file == "Capstan.module");
    CHECK(CoopPivot::BoardValue(read, dir->board, dir->index, true) == 3);
    const auto moved = CoopPivot::FindAiKey(read, 0x1000, CoopPivot::kDirKeys[1], true);
    REQUIRE(moved);
    CHECK(moved->index == 3);
    const auto state = CoopPivot::FindAiKey(read, 0x1000, CoopPivot::kRotateStateKey, true);
    REQUIRE(state);
    CHECK(CoopPivot::BoardValue(read, state->board, state->index, true) == 0);
    // CanRidden is the root's own bool.
    const auto ridden = CoopPivot::FindAiKey(read, 0x1000, CoopPivot::kCanRiddenKey, false);
    REQUIRE(ridden);
    CHECK(ridden->board == 0x10800);
    CHECK(ridden->index == 1);
    CHECK(CoopPivot::BoardValue(read, ridden->board, ridden->index, false) == 1);
    // Not there, or the wrong group: none.
    CHECK_FALSE(CoopPivot::FindAiKey(read, 0x1000, "GrabObject_MoveState", true));
    CHECK_FALSE(CoopPivot::FindAiKey(read, 0x1000, CoopPivot::kCanRiddenKey, true));
    CHECK_FALSE(CoopPivot::BoardIndex(read, 0, CoopPivot::kDirKeys[0], true));
    CHECK_FALSE(CoopPivot::BoardValue(read, dir->board, 4, true));   // past its values
    CHECK_FALSE(CoopPivot::BoardValue(read, dir->board, -1, true));
}

TEST_CASE("pivot: fix-pivot-dir-keys: a key bound to another board is not read from this one") {
    FakeBoard m = MakeAiFloor();
    namespace a = CoopPivot::ai;
    // The module board's binds: CurrentDirIndex (2) forwarded to the caller's board (s16 +2 = 0), the rest its own.
    std::vector<std::uint8_t> binds(4 * a::kBoardBindSize, 0xff);
    binds[2 * a::kBoardBindSize + 2] = 0;
    binds[2 * a::kBoardBindSize + 3] = 0;
    PutBytes(m, 0x20f00, binds);
    std::vector<std::uint8_t> b(0x120);
    const auto read0 = m.Reader();
    REQUIRE(read0(0x20800, b.data(), b.size()));
    Poke<std::uint64_t>(b, a::kBoardS32Binds, 0x20f00);
    Poke<std::uint32_t>(b, a::kBoardS32BindCount, 4);
    PutBytes(m, 0x20800, b);
    const auto read = m.Reader();
    CHECK_FALSE(CoopPivot::BoardValue(read, 0x20800, 2, true));
    CHECK(CoopPivot::BoardValue(read, 0x20800, 3, true) == 3);
    // A board that shares its values elsewhere ([board + 0x118] set): not read either.
    Poke<std::uint64_t>(b, a::kBoardShared, 0x1234);
    PutBytes(m, 0x20800, b);
    CHECK_FALSE(CoopPivot::BoardValue(m.Reader(), 0x20800, 3, true));
}

TEST_CASE("pivot: row 362: a turn we drove tells the floor's AI its direction when it ends") {
    // Before: the Mover turned the floor's body only, so its AI's CurrentDirIndex stayed at the room load's: our
    // player's next push snapped the floor to that old direction +-1 and wrote it to every game's shared flag.
    // fix-pivot-dir-keys: the keys are set in the Capstan module graph's own board with its own setter.
    const std::string text = ObjectsSource();
    REQUIRE_FALSE(text.empty());
    CHECK(text.find("floor_dir_ = FloorDir{f.actor, f.dir, 0, {}, {}, {}};") != std::string::npos);
    const std::string call = Body(text, "    std::optional<CoopPuppet::Call> FloorDirCall(CoopPuppet::Guest& guest) {",
                                  "\n    }\n");
    REQUIRE_FALSE(call.empty());
    CHECK(call.find("CoopPivot::kDirKeys") != std::string::npos);
    CHECK(call.find("CoopPivot::FindAiKey") != std::string::npos);
    CHECK(call.find("CoopPivot::ai::kVtS32Set") != std::string::npos);  // the board's own setter
    CHECK(call.find("BlackboardOf") == std::string::npos);              // not the actor's blackboard
    const std::string note = Body(text, "    void PivotGrabNote(", "\n    }\n");
    CHECK(note.find("CoopPivot::FindAiKey") != std::string::npos);
    const std::string pivot = Body(text, "    void Pivot(Core::System& system) {", "\n    }\n");
    CHECK(pivot.find("TurnFloor(main_, pivot_actor_, *at, *t, dir.value_or(0))") != std::string::npos);
}

TEST_CASE("pivot: row 362: the attention ActionType names, Crawl 14 (proven by issue 337) and Grab 15") {
    CHECK(CoopPivot::ActionName(0) == "None");
    CHECK(CoopPivot::ActionName(1) == "Talk");
    CHECK(CoopPivot::ActionName(3) == "Lift");
    CHECK(CoopPivot::ActionName(14) == "Crawl");
    CHECK(CoopPivot::ActionName(CoopPivot::kActionGrab) == "Grab");
    CHECK(CoopPivot::ActionName(-1) == "?");
    CHECK(CoopPivot::ActionName(29) == "?");
}

TEST_CASE("pivot: row 362: beside the bars, what our Link's A press does is told apart from not being at a bar") {
    using CoopPivot::GrabPick;
    // No Grab target in the list: not at a bar (or the bars' attention is off): nothing said.
    CHECK(GrabPick({}, 0u) == CoopPivot::kNoGrabNear);
    CHECK(GrabPick({1, 3, -1}, 1u) == CoopPivot::kNoGrabNear);
    // The bars' Grab is picked: the prompt.
    CHECK(GrabPick({15}, 15u) == 15);
    // Another target sorted first took A (a Talk, a Lift copy of another player): the bars' gate was open.
    CHECK(GrabPick({1, 15}, 1u) == 1);
    CHECK(GrabPick({3, -1, 15}, 3u) == 3);
    CHECK(GrabPick({15}, 0u) == 0);
    // The do action not read.
    CHECK(GrabPick({15}, std::nullopt) == -1);
}

TEST_CASE("pivot: row 362: the grab note reads our Link's attention list and do action") {
    const std::string text = ObjectsSource();
    REQUIRE_FALSE(text.empty());
    const std::string note =
        Body(text, "    void PivotGrabNote(Reader& r, CoopHook::EmulatorMemory& memory, u64 now_ms) {", "\n    }\n");
    REQUIRE_FALSE(note.empty());
    CHECK(note.find("CoopDbno::Body::ReadAttention(guest, *link)") != std::string::npos);
    CHECK(note.find("CoopDbno::Body::ReadDoAction(guest, *link)") != std::string::npos);
    CHECK(note.find("CoopPivot::GrabPick(") != std::string::npos);
    CHECK(note.find("our Link beside the bars: A does") != std::string::npos);
    CHECK(text.find("std::optional<std::array<int, 6>> pivot_grab_said_;") != std::string::npos);
}

TEST_CASE("objects wiring: fix-discord-u16-b1-3: the dying parts go to the boss table before its step, held copies keep their keys") {
    // Review note 3: coop_objects.cpp's side of fix-discord-u16-b1 (Table and Sync are tested in boss_native_test and
    // objects_test). SetPartsDying must come before Publish (Publish runs the step that holds), and the blackboard's
    // own list must be CopiesKeepingOwnKeys (CopiesRunningOwn alone lets the owner's keys in during a hold).
    const std::string text = ObjectsSource();
    REQUIRE_FALSE(text.empty());
    const auto parts = text.find("bosses.SetPartsDying(sync_.BossesWithPartsDying());");
    const auto publish = text.find("bosses.Publish(list);");
    REQUIRE(parts != std::string::npos);
    REQUIRE(publish != std::string::npos);
    CHECK(parts < publish);
    CHECK(text.find("bosses.SetPartsDying(", parts + 1) == std::string::npos);  // one place sets it
    const std::string board = Body(text, "CoopBrainState::Table& board = CoopBrainState::TheTable();", "board.Publish(members);");
    REQUIRE_FALSE(board.empty());
    CHECK(board.find("bosses.CopiesKeepingOwnKeys()") != std::string::npos);
    CHECK(board.find("CopiesRunningOwn()") == std::string::npos);
    CHECK(board.find("std::find(own.begin(), own.end(), b.actor) != own.end()") != std::string::npos);
    CHECK(text.find("CoopBrainState::TheTable();") > publish);
}
