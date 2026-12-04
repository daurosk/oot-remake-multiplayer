// SPDX-License-Identifier: GPL-3.0-or-later
// Row 149: an actor's blackboard move state goes with the actor (coop_brain_state.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "coop_brain_state.h"
#include "coop_move_probe.h"
#include "coop_move_state.h"

using namespace CoopBrainState;

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kDodongo = 0x1000000;
constexpr std::uint64_t kBoard = 0x2000000;
constexpr std::uint64_t kBlock = 0x3000000;
constexpr char kKing[] = "Enemy_DungeonBoss_Dodongo";
constexpr char kCorner[] = "DungeonBossDodongo_CurrentTargetCornerNum";
constexpr char kReverse[] = "DungeonBossDodongo_IsReverse";
constexpr char kSpawn[] = "DungeonBossDodongo_IsAfterRollingSpawn";
// Their numbers on the wire: the hash of the key's name.
constexpr std::uint32_t kCornerId = KeyId(kCorner);
constexpr std::uint32_t kReverseId = KeyId(kReverse);
constexpr std::uint32_t kSpawnId = KeyId(kSpawn);
static_assert(kCornerId == 0x44f0ae37u && kReverseId == 0x9419f2ceu && kSpawnId == 0xaa89a18fu);

BrainValue C(std::int32_t corner) { return {kCornerId, corner}; }
BrainValue R(std::int32_t reverse) { return {kReverseId, reverse}; }
BrainValue S(std::int32_t spawn) { return {kSpawnId, spawn}; }
// A component as it goes on the wire: its values by rising key.
BrainState State(std::vector<BrainValue> values) {
    std::sort(values.begin(), values.end(), [](const BrainValue& a, const BrainValue& b) { return a.key < b.key; });
    return BrainState{std::move(values)};
}
std::vector<std::string> Sorted(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    return names;
}

using Named = std::vector<std::pair<std::string, std::int32_t>>;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            o[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            bytes[address + i] = b[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Write(address, &value, sizeof value);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    // An actor's blackboard as the game links it, [[[actor + 0x270]] + 0x10], with its s32 and bool groups.
    void Blackboard(std::uint64_t actor, std::uint64_t bb, const Named& s32s, const Named& bools) {
        Put<std::uint64_t>(actor + addr::kActorComponents, bb + 0x1000);
        Put<std::uint64_t>(bb + 0x1000, bb + 0x1100);
        Put<std::uint64_t>(bb + 0x1100 + addr::kHolderBlackboard, bb);
        Group(bb, s32s, addr::kS32NameCount, addr::kS32Names, addr::kS32ValueCount, addr::kS32Values, 0x10000, 4);
        Group(bb, bools, addr::kBoolNameCount, addr::kBoolNames, addr::kBoolValueCount, addr::kBoolValues, 0x40000,
              1);
    }
    std::int32_t S32(std::uint64_t bb, std::uint32_t index) {
        return Get<std::int32_t>(Get<std::uint64_t>(bb + addr::kS32Values) + index * 4);
    }
    bool Bool(std::uint64_t bb, std::uint32_t index) {
        return Get<std::uint8_t>(Get<std::uint64_t>(bb + addr::kBoolValues) + index) != 0;
    }
    void SetS32(std::uint64_t bb, std::uint32_t index, std::int32_t value) {
        Put<std::int32_t>(Get<std::uint64_t>(bb + addr::kS32Values) + index * 4, value);
    }
    void SetBool(std::uint64_t bb, std::uint32_t index, bool value) {
        Put<std::uint8_t>(Get<std::uint64_t>(bb + addr::kBoolValues) + index, value ? 1 : 0);
    }
    // Row 287: an actor's CCT as the game links it (coop_move_probe.h's chain), in move state `state`. The actor's
    // component table is the blackboard's when it has one.
    void Cct(std::uint64_t actor, std::uint64_t at, std::uint32_t state) {
        namespace m = CoopMoveProbe::addr;
        std::uint64_t table = Get<std::uint64_t>(actor + m::kActorComponents);
        if (table == 0) {
            table = at + 0x800;
            Put<std::uint64_t>(actor + m::kActorComponents, table);
        }
        Put<std::uint64_t>(table + m::kComponentPhysics, at + 0x100);
        Put<std::uint64_t>(at + 0x100 + m::kPhysicsInner, at + 0x200);
        Put<std::uint64_t>(at + 0x200 + m::kInnerHolder, at + 0x300);
        Put<std::uint64_t>(at + 0x300 + m::kHolderCct, at + 0x400);
        Put<std::uint64_t>(at + 0x400 + m::kCctMachine, at + 0x500);
        for (std::uint64_t i = 0; i < 3; ++i) {
            Put<std::uint64_t>(at + 0x500 + m::kMachineStates + i * 8, at + 0x600 + i * 0x40);
            Put<std::uint32_t>(at + 0x600 + i * 0x40 + m::kStateType, static_cast<std::uint32_t>(10 + i));
        }
        Put<std::uint32_t>(at + 0x500 + m::kMachineCurrent, state);
        Put<std::uint32_t>(at + 0x500 + m::kMachineCurrent + 4, 0);
    }
    std::uint32_t MoveState(std::uint64_t at) { return Get<std::uint32_t>(at + 0x500 + CoopMoveProbe::addr::kMachineCurrent); }
    // The game's own change (main+0x28fff10) as coop_move_state.h reads it: the actor and the next state through
    // the node's three pointers, the machine through the actor's chain, the result word into the node.
    std::uint64_t ChangeMove(const CoopPuppet::Call& c) {
        namespace m = CoopMoveProbe::addr;
        namespace b = CoopMoveState::block;
        const std::uint64_t node = c.x[0];
        moves.push_back(node);
        const std::uint64_t actor = Get<std::uint64_t>(Get<std::uint64_t>(Get<std::uint64_t>(node + 8) + 8) + 0x1f0);
        const std::uint32_t next = Get<std::uint32_t>(Get<std::uint64_t>(node + 0x20) & ~std::uint64_t{3});
        std::uint64_t at = Get<std::uint64_t>(actor + m::kActorComponents);
        for (const std::uint64_t link : {m::kComponentPhysics, m::kPhysicsInner, m::kInnerHolder, m::kHolderCct,
                                         m::kCctMachine}) {
            at = at == 0 ? 0 : Get<std::uint64_t>(at + link);
        }
        if (at == 0) {
            Put<std::uint32_t>(node + b::kResult, 0xc0000000u);
            return 0;
        }
        const std::uint32_t now = Get<std::uint32_t>(at + m::kMachineCurrent);
        if (now != next && !move_refused) {
            Put<std::uint32_t>(at + m::kMachineCurrent + 4, now);
            Put<std::uint32_t>(at + m::kMachineCurrent, next);
        }
        Put<std::uint32_t>(node + b::kResult, 0x80000000u);
        return 0;
    }
    // The game's malloc and its two setters (main+0x264f170, main+0xd6cb40): the key by its name, a locked key
    // left alone, the value from where x2 points.
    std::uint64_t Invoke(const CoopPuppet::Call& c) {
        if (c.function == game + addr::kMalloc) {
            ++mallocs;
            malloc_asked = c.x[0];
            return malloc_gives;
        }
        if (c.function == game + CoopMoveState::kChangeExecute) {
            return ChangeMove(c);
        }
        const bool is_s32 = c.function == game + addr::kSetS32;
        REQUIRE((is_s32 || c.function == game + addr::kSetBool));
        const std::uint64_t bb = c.x[0];
        const std::string key = Text(Get<std::uint64_t>(c.x[1]));
        const auto count = Get<std::int32_t>(bb + (is_s32 ? addr::kS32NameCount : addr::kBoolNameCount));
        const auto names = Get<std::uint64_t>(bb + (is_s32 ? addr::kS32Names : addr::kBoolNames));
        for (std::int32_t i = 0; i < count; ++i) {
            if (Text(Get<std::uint64_t>(names + static_cast<std::uint64_t>(i) * 8)) != key) {
                continue;
            }
            sets.push_back(key);
            if (locked.count(key) != 0) {
                return 0;
            }
            if (is_s32) {
                SetS32(bb, static_cast<std::uint32_t>(i), Get<std::int32_t>(c.x[2]));
            } else {
                SetBool(bb, static_cast<std::uint32_t>(i), Get<std::uint8_t>(c.x[2]) != 0);
            }
            return 0;
        }
        FAIL("a setter was asked for a key its blackboard does not have: " << key);
        return 0;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
    std::uint64_t game = kMain;  // the game the calls must be of
    std::uint64_t malloc_gives = kBlock;
    int mallocs = 0;
    std::uint64_t malloc_asked = 0;
    std::vector<std::uint64_t> moves;  // row 287: the nodes the game's move-state change was called with
    bool move_refused = false;
    std::vector<std::string> sets;   // the keys the setters were asked for, in order
    std::set<std::string> locked;

private:
    std::string Text(std::uint64_t at) {
        std::string out;
        for (char ch = Get<char>(at); ch != '\0'; ch = Get<char>(++at)) {
            out.push_back(ch);
        }
        return out;
    }
    void Group(std::uint64_t bb, const Named& keys, std::uint64_t name_count, std::uint64_t names,
               std::uint64_t value_count, std::uint64_t values, std::uint64_t at, std::uint64_t value_size) {
        Put<std::int32_t>(bb + name_count, static_cast<std::int32_t>(keys.size()));
        Put<std::int32_t>(bb + value_count, static_cast<std::int32_t>(keys.size()));
        Put<std::uint64_t>(bb + names, bb + at);
        Put<std::uint64_t>(bb + values, bb + at + 0x8000);
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const std::uint64_t text = bb + at + 0x10000 + i * 0x80;
            Put<std::uint64_t>(bb + at + i * 8, text);
            Write(text, keys[i].first.c_str(), keys[i].first.size() + 1);
            if (value_size == 4) {
                Put<std::int32_t>(bb + at + 0x8000 + i * 4, keys[i].second);
            } else {
                Put<std::uint8_t>(bb + at + 0x8000 + i, static_cast<std::uint8_t>(keys[i].second));
            }
        }
    }
};

// King Dodongo's blackboard with other keys around his (the corner is s32 index 2, the way round bool index 3,
// the spawn bool index 1), and a longer key that starts as IsReverse before it.
void King(FakeGuest& g, std::int32_t corner, bool reverse, bool spawn = false) {
    g.Blackboard(kDodongo, kBoard,
                 {{"DodongoCommon_LastEatTargetPerceptionID", -1}, {"Other", 7}, {kCorner, corner}},
                 {{"DungeonBossDodongo_IsReverseCondition", 1},
                  {kSpawn, spawn ? 1 : 0},
                  {"DungeonBossDodongo_IsReachedCorner", 0},
                  {kReverse, reverse ? 1 : 0}});
}

// One frame of the caller as the runtime runs it; returns the calls made.
std::vector<CoopPuppet::Call> Frame(Table& t, FakeGuest& g, std::uint64_t base = kMain) {
    std::vector<CoopPuppet::Call> calls;
    std::optional<CoopPuppet::Call> c = t.Step(g, false, 0, base);
    while (c) {
        REQUIRE(calls.size() < 64);
        calls.push_back(*c);
        c = t.Step(g, true, g.Invoke(*c), base);
    }
    return calls;
}

Member Ours(std::uint64_t actor = kDodongo, const char* name = kKing) { return {actor, Role::owner, 1, name, false}; }
Member Theirs(std::uint64_t actor = kDodongo, const char* name = kKing) { return {actor, Role::copy, 2, name, false}; }

void Publish(Table& t, Member m) { t.Publish(std::vector<Member>{std::move(m)}); }

}  // namespace

TEST_CASE("row 149: keys are named on the wire by the hash of their name, and King Dodongo's roll corner is one") {
    // Murmur3 x86_32, seed 0 (the reference values).
    CHECK(KeyId("") == 0u);
    CHECK(KeyId("abc") == 0xb3dd93fau);
    CHECK(KeyId("Hello, world!") == 0xc0363e43u);
    CHECK(KeyId(kCorner) == 0x44f0ae37u);
    for (const Key& k : kKeys) {
        CHECK(k.id == KeyId(k.name));
        const std::vector<Key> of = KeysOf(k.boss);
        CHECK(of.size() <= kMaxBrainValues);
        std::set<std::uint32_t> ids;
        for (std::size_t i = 0; i < of.size(); ++i) {
            CHECK(ids.insert(of[i].id).second);         // no two keys of an actor share a hash
            CHECK((i == 0 || of[i - 1].id < of[i].id)); // the wire's order
        }
    }
    const std::vector<Key> king = KeysOf(kKing);
    REQUIRE(king.size() == 7);  // (his three, his roll's target place (row 361) and every actor's CCT move state, row 287)
    const auto kind_of = [&king](std::string_view name) -> std::optional<Kind> {
        for (const Key& k : king) {
            if (k.name == name) return k.kind;
        }
        return std::nullopt;
    };
    CHECK(kind_of(kCorner) == Kind::s32);
    CHECK(kind_of(kReverse) == Kind::boolean);
    CHECK(kind_of(kSpawn) == Kind::boolean);
    CHECK(kind_of("Coop_RollTargetPosX") == Kind::target_x);
    CHECK(kind_of("Coop_RollTargetPosY") == Kind::target_y);
    CHECK(kind_of("Coop_RollTargetPosZ") == Kind::target_z);
    // Every boss whose AI keeps move state in its blackboard (Twinrova's is carried as orders, row 222).
    for (const char* boss : {"Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_PhantomGanon",
                             "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Morpha",
                             "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_Ganon",
                             "Enemy_DungeonBoss_Barinade"}) {
        CAPTURE(boss);
        CHECK_FALSE(KeysOf(boss).empty());
    }
    // Row 287: every actor carries its CCT move state, and nothing else unless listed (the exact name only).
    for (const char* other : {"Enemy_Keese", "Enemy_DungeonBoss_Dodongo_Attention", "Enemy_DungeonBoss_Koume"}) {
        CAPTURE(other);
        const std::vector<Key> of = KeysOf(other);
        REQUIRE(of.size() == 1);
        CHECK(of[0].id == kCctMoveKey.id);
        CHECK(of[0].kind == Kind::cct_move);
    }
    CHECK(kCctMoveKey.id == KeyId("Coop_PhysicsCctMoveState"));
}

TEST_CASE("row 149: the plan puts in only what differs, only carried and read keys, bools as 0 or 1") {
    const std::vector<Key> king = KeysOf(kKing);
    const BrainState ours = State({C(0), R(0), S(1)});
    CHECK(State(Plan(king, State({C(2), R(1), S(1)}), ours)) == State({C(2), R(1)}));
    CHECK(Plan(king, ours, ours).empty());
    // A bool that came as another non-zero value is true; a key of another actor or of a newer build is passed over.
    const BrainValue other{KeyId("DungeonBossVolvagia_BattleState"), 5};
    CHECK(State(Plan(king, State({R(7), other}), ours)) == State({R(1)}));
    CHECK(Plan(king, State({S(255)}), ours).empty());
    // A key our game could not read is left alone.
    CHECK(State(Plan(king, State({C(2), R(1)}), State({R(0)}))) == State({R(1)}));
}

TEST_CASE("row 149: on the wire the values are component 25's keyed values of the actor itself, a full list") {
    using coop::protocol::KeyedValue;
    using coop::protocol::KeyedValues;
    const BrainState state = State({C(2), R(1), S(0)});
    const KeyedValues keyed = ToKeyed(state);
    CHECK(keyed.full);
    REQUIRE(keyed.values.size() == 3);
    for (std::size_t i = 0; i < keyed.values.size(); ++i) {
        CHECK(keyed.values[i].owner == 0);  // the actor itself
        CHECK(std::holds_alternative<std::int32_t>(keyed.values[i].value));
        CHECK((i == 0 || keyed.values[i - 1].name < keyed.values[i].name));  // the wire's order
    }
    CHECK(FromKeyed(keyed) == state);
    // From the wire: a part's value (another owner), another type and a remove are passed over.
    KeyedValues in = keyed;
    in.values.push_back(KeyedValue{0x1234, kCornerId, std::int32_t{9}});
    in.values.push_back(KeyedValue{0, 0x11111111u, 1.5f});
    in.values.push_back(KeyedValue{0, 0x22222222u, coop::protocol::KeyedRemove{}});
    in.values.push_back(KeyedValue{0, 0x33333333u, std::uint64_t{77}});
    CHECK(FromKeyed(in) == state);
    CHECK(FromKeyed(KeyedValues{}) == BrainState{});
    CHECK(ToKeyed(BrainState{}).values.empty());
}

TEST_CASE("row 149: the owner's game reads its boss's move state for its samples") {
    Table t;
    FakeGuest g;
    King(g, 3, true);
    Publish(t, Ours());
    CHECK_FALSE(t.OwnerBoard(kDodongo));  // (not read yet)
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 1);  // the value block, made once
    CHECK(calls[0].function == kMain + addr::kMalloc);
    CHECK(t.OwnerBoard(kDodongo) == State({C(3), R(1), S(0)}));
    // The game moves on: the next frame's read follows it, with no call.
    g.SetS32(kBoard, 2, 0);
    g.SetBool(kBoard, 3, false);
    CHECK(Frame(t, g).empty());
    CHECK(t.OwnerBoard(kDodongo) == State({C(0), R(0), S(0)}));
    CHECK(g.sets.empty());
    CHECK(t.GetCounts().handed == 0);
}

TEST_CASE("row 149: King Dodongo made ours rolls on from his old owner's corner, not our stale one") {
    Table t;
    FakeGuest g;
    // Our copy counted corners by itself: corner 0, the other way round. The owner's is at corner 2, reversed.
    King(g, 0, false);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(1), S(0)}));
    // A copy: nothing of its own game is changed (only the block is made, ahead of the hand-over).
    CHECK(Frame(t, g).size() == 1);
    CHECK(Frame(t, g).empty());
    CHECK(g.sets.empty());
    CHECK(g.S32(kBoard, 2) == 0);
    CHECK_FALSE(t.OwnerBoard(kDodongo));  // (a copy sends nothing)

    // Made ours: until the values are in, his samples carry the old owner's, never our stale corner.
    Publish(t, Ours());
    CHECK(t.OwnerBoard(kDodongo) == State({C(2), R(1), S(0)}));
    // The same frame: both go in through the game's own setters, by the blackboard's own name pointers.
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 2);
    const bool corner_first = kCornerId < kReverseId;  // (the wire's order: by key hash)
    const CoopPuppet::Call& corner = calls[corner_first ? 0 : 1];
    const CoopPuppet::Call& reverse = calls[corner_first ? 1 : 0];
    CHECK(corner.function == kMain + addr::kSetS32);
    CHECK(corner.x[0] == kBoard);
    CHECK(corner.x[1] == g.Get<std::uint64_t>(kBoard + addr::kS32Names) + 2 * 8);
    CHECK(corner.x[2] == kBlock);
    CHECK_FALSE(corner.copy_game);
    CHECK(reverse.function == kMain + addr::kSetBool);
    CHECK(reverse.x[0] == kBoard);
    CHECK(reverse.x[1] == g.Get<std::uint64_t>(kBoard + addr::kBoolNames) + 3 * 8);
    CHECK(Sorted(g.sets) == Sorted({kCorner, kReverse}));
    CHECK(g.S32(kBoard, 2) == 2);
    CHECK(g.Bool(kBoard, 3));
    CHECK(g.Bool(kBoard, 0));        // (the longer key that starts the same: untouched)
    CHECK(g.S32(kBoard, 1) == 7);    // (no other key)
    const Counts c = t.GetCounts();
    CHECK(c.handed == 1);
    CHECK(c.put == 2);
    CHECK(c.same == 1);
    CHECK(c.refused == 0);
    // From here on it is our game's: read each frame, nothing put in again.
    g.SetS32(kBoard, 2, 3);
    CHECK(Frame(t, g).empty());
    CHECK(t.OwnerBoard(kDodongo) == State({C(3), R(1), S(0)}));
    t.Receive(kDodongo, State({C(2), R(1), S(0)}));  // (the same again: nothing)
    CHECK(Frame(t, g).empty());
    CHECK(g.S32(kBoard, 2) == 3);
    CHECK(t.GetCounts().handed == 1);
}

namespace {
// Row 361: King Dodongo's Target slot 1 (his roll's place) as the game lays it out: [[actor + 0x270] + 0x418], slots of
// 0x130 from +0x28, the place at +0xe0, the flags at +0x120 (bit 1: a place).
constexpr std::uint64_t kTarget = 0x4000000;
std::uint64_t RollTargetAt() { return kTarget + addr::kTargetSlots + kRollTargetSlot * addr::kTargetSlotSize; }
void RollTarget(FakeGuest& g, float x, float y, float z, bool has_pos = true) {
    g.Put<std::uint64_t>(g.Get<std::uint64_t>(kDodongo + addr::kActorComponents) + addr::kComponentTarget, kTarget);
    g.Put<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags, has_pos ? addr::kTargetHasPos | 1 : 1);
    g.Put<float>(RollTargetAt() + addr::kTargetSlotPos, x);
    g.Put<float>(RollTargetAt() + addr::kTargetSlotPos + 4, y);
    g.Put<float>(RollTargetAt() + addr::kTargetSlotPos + 8, z);
}
std::int32_t Bits(float f) { return std::bit_cast<std::int32_t>(f); }
std::vector<BrainValue> Place(float x, float y, float z) {
    return {{KeyId("Coop_RollTargetPosX"), Bits(x)}, {KeyId("Coop_RollTargetPosY"), Bits(y)},
            {KeyId("Coop_RollTargetPosZ"), Bits(z)}};
}
BrainState With(std::vector<BrainValue> values, const std::vector<BrainValue>& more) {
    values.insert(values.end(), more.begin(), more.end());
    return State(std::move(values));
}
}  // namespace

TEST_CASE("row 361: King Dodongo's roll target place goes with him: a game made his owner mid-roll rolls on to it") {
    Table t;
    FakeGuest g;
    // Our copy's own roll leg aimed at our stale corner (9.2, 73.4, -77.6); the owner's at (38, 73.4, -48.2).
    King(g, 2, true);
    RollTarget(g, 9.2f, 73.4f, -77.6f);
    // The owner's game sends its place in its samples, with his corner.
    {
        Table owner;
        FakeGuest og;
        King(og, 3, true);
        RollTarget(og, 38.0f, 73.4f, -48.2f);
        Publish(owner, Ours());
        (void)Frame(owner, og);
        CHECK(owner.OwnerBoard(kDodongo) == With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        // No place in its slot (bit 1 off): none sent.
        RollTarget(og, 1.0f, 2.0f, 3.0f, false);
        (void)Frame(owner, og);
        CHECK(owner.OwnerBoard(kDodongo) == State({C(3), R(1), S(0)}));
    }
    Publish(t, Theirs());
    t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
    CHECK(Frame(t, g).size() == 1);  // (the block; a copy writes nothing of its own game)
    CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 9.2f);
    // Made ours (its old owner loaded, left or was handed past mid-roll): the place is in our slot in the frame of
    // the hand-over, before any call (the corner goes in through the setter as before).
    Publish(t, Ours());
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + addr::kSetS32);
    CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 38.0f);
    CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos + 4) == 73.4f);
    CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos + 8) == -48.2f);
    CHECK(g.Get<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags) == (addr::kTargetHasPos | 1));  // (untouched)
    CHECK(g.S32(kBoard, 2) == 3);
    const Counts c = t.GetCounts();
    CHECK(c.targets == 2);  // (x and z differed; y the same)
    CHECK(c.put == 3);
    // Ours from here: read each frame, nothing put in again.
    CHECK(Frame(t, g).empty());
    CHECK(t.OwnerBoard(kDodongo) == With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
    CHECK(t.TakeChanged() == std::vector<std::uint64_t>{kDodongo});  // (the corner changed; the place alone would not)
}

TEST_CASE("row 361: a slot with no place of ours is never turned on, and the place alone names no changed move") {
    Table t;
    FakeGuest g;
    King(g, 3, true);
    SUBCASE("our slot holds no place: nothing written") {
        RollTarget(g, 0.0f, 0.0f, 0.0f, false);
        Publish(t, Theirs());
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        (void)Frame(t, g);
        Publish(t, Ours());
        CHECK(Frame(t, g).empty());
        CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 0.0f);
        CHECK(g.Get<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags) == 1u);
        CHECK(t.GetCounts().targets == 0);
    }
    SUBCASE("only the place differs: written, no re-choice asked (TakeChanged empty)") {
        RollTarget(g, 9.2f, 73.4f, -77.6f);
        Publish(t, Theirs());
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        (void)Frame(t, g);
        Publish(t, Ours());
        CHECK(Frame(t, g).empty());
        CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 38.0f);
        CHECK(t.GetCounts().targets == 2);
        CHECK(t.TakeChanged().empty());
    }
}

TEST_CASE("row 149: a hand-over that changed a value names its boss once (its resumed move chooses again)") {
    // KD proof r2 round 3: B's game reloaded (a fresh KD, its own corner), was made his owner between moves and
    // walked on to its stale corner across the lava pit. The boss table re-chooses on this news (StateChanged).
    {
        Table t;
        FakeGuest g;
        King(g, 0, false);
        Publish(t, Theirs());
        t.Receive(kDodongo, State({C(3), R(0), S(0)}));
        (void)Frame(t, g);
        CHECK(t.TakeChanged().empty());  // (a copy: nothing put in)
        Publish(t, Ours());
        (void)Frame(t, g);
        (void)Frame(t, g);
        CHECK(g.S32(kBoard, 2) == 3);
        CHECK(t.TakeChanged() == std::vector<std::uint64_t>{kDodongo});
        CHECK(t.TakeChanged().empty());  // (once)
    }
    {
        // All the same: nothing to choose again.
        Table t;
        FakeGuest g;
        King(g, 2, true);
        Publish(t, Theirs());
        t.Receive(kDodongo, State({C(2), R(1), S(0)}));
        (void)Frame(t, g);
        Publish(t, Ours());
        (void)Frame(t, g);
        (void)Frame(t, g);
        CHECK(t.GetCounts().handed == 1);
        CHECK(t.TakeChanged().empty());
    }
}

TEST_CASE("row 149: a copy follows the owner's newest values, and a hand-over state after the news goes in too") {
    Table t;
    FakeGuest g;
    King(g, 0, false);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(1), R(0)}));
    t.Receive(kDodongo, State({C(2), R(0)}));  // the newest counts
    (void)Frame(t, g);
    Publish(t, Ours());
    (void)Frame(t, g);
    CHECK(g.S32(kBoard, 2) == 2);
    CHECK(g.sets == std::vector<std::string>{kCorner});
    // The server's hand-over state came after the owner news, one corner on.
    t.Receive(kDodongo, State({C(3), R(1)}));
    CHECK(t.OwnerBoard(kDodongo) == State({C(3), R(1)}));
    (void)Frame(t, g);
    CHECK(g.S32(kBoard, 2) == 3);
    CHECK(g.Bool(kBoard, 3));
    CHECK(t.GetCounts().handed == 2);
    CHECK(t.GetCounts().put == 3);
}

TEST_CASE("row 149: no move state from the old owner (an older build): our own stays and is sent") {
    Table t;
    FakeGuest g;
    King(g, 1, true);
    Publish(t, Theirs());
    (void)Frame(t, g);
    Publish(t, Ours());
    CHECK(Frame(t, g).empty());
    CHECK(g.sets.empty());
    CHECK(t.OwnerBoard(kDodongo) == State({C(1), R(1), S(0)}));
    CHECK(t.GetCounts().handed == 0);
    // An empty component changes nothing either.
    Publish(t, Theirs());
    t.Receive(kDodongo, BrainState{});
    Publish(t, Ours());
    CHECK(Frame(t, g).empty());
    CHECK(g.sets.empty());
}

TEST_CASE("row 149: a key the game holds locked is left to the game, once") {
    Table t;
    FakeGuest g;
    King(g, 0, false);
    g.locked.insert(kCorner);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(1)}));
    (void)Frame(t, g);
    Publish(t, Ours());
    CHECK(Frame(t, g).size() == 2);
    CHECK(g.S32(kBoard, 2) == 0);  // the game's own rule
    CHECK(g.Bool(kBoard, 3));
    CHECK(t.GetCounts().refused == 1);
    CHECK(t.GetCounts().put == 1);
    CHECK(Frame(t, g).empty());  // not asked again
    CHECK(t.OwnerBoard(kDodongo) == State({C(0), R(1), S(0)}));
}

TEST_CASE("row 149: a call the runtime did not make is asked again, and with no block no stale values are sent") {
    Table t;
    FakeGuest g;
    King(g, 0, false);
    g.malloc_gives = 0;  // the game's malloc gives nothing yet
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(0)}));
    CHECK(Frame(t, g).size() == 1);
    Publish(t, Ours());
    CHECK(Frame(t, g).size() == 1);  // asked again, nothing put in
    CHECK(g.sets.empty());
    CHECK(t.OwnerBoard(kDodongo) == State({C(2), R(0)}));  // still the old owner's
    g.malloc_gives = kBlock;
    // A call the runtime did not make (its limit) is asked again the next frame.
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.S32(kBoard, 2) == 0);
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kMain + addr::kMalloc);
    CHECK(calls[1].function == kMain + addr::kSetS32);
    CHECK(g.S32(kBoard, 2) == 2);
    CHECK(t.GetCounts().put == 1);
}

TEST_CASE("row 149: an actor with no carried key, a boss with no blackboard, and a new game") {
    Table t;
    FakeGuest g;
    t.Publish(std::vector<Member>{Ours(0x5000000, "Enemy_Keese")});
    CHECK(Frame(t, g).empty());  // nothing listed: not even the block
    CHECK(g.mallocs == 0);
    CHECK_FALSE(t.OwnerBoard(0x5000000));
    // King Dodongo before his blackboard is made: told once, read when it is there.
    Publish(t, Ours());
    CHECK(Frame(t, g).size() == 1);
    CHECK_FALSE(t.OwnerBoard(kDodongo));
    (void)Frame(t, g);
    CHECK(t.GetCounts().unread == 1);
    King(g, 2, false);
    (void)Frame(t, g);
    CHECK(t.OwnerBoard(kDodongo) == State({C(2), R(0), S(0)}));
    // A blackboard without his keys (another build's): nothing carried, nothing written.
    FakeGuest other;
    Table t2;
    other.Blackboard(kDodongo, kBoard, {{"Other", 1}}, {{"OtherFlag", 1}});
    Publish(t2, Theirs());
    t2.Receive(kDodongo, State({C(2), R(1)}));
    (void)Frame(t2, other);
    Publish(t2, Ours());
    (void)Frame(t2, other);
    CHECK(other.sets.empty());
    CHECK(t2.GetCounts().unread == 1);
    // A new game process: the block and the bosses were the old one's.
    const int before = g.mallocs;
    g.game = kMain + 0x10000;
    (void)Frame(t, g, kMain + 0x10000);
    CHECK_FALSE(t.OwnerBoard(kDodongo));
    Publish(t, Ours());
    const auto calls = Frame(t, g, kMain + 0x10000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + 0x10000 + addr::kMalloc);
    CHECK(g.mallocs == before + 1);
    t.Reset();
    CHECK(t.GetCounts().put == 0);
    CHECK(t.TakeNotes().empty());
}

constexpr std::uint64_t kPhantom = 0x6000000;
constexpr std::uint64_t kCct = 0x7000000;
constexpr char kKoume[] = "Enemy_DungeonBoss_Koume";  // (no blackboard key of ours: the CCT move state alone)
BrainValue M(std::int32_t state) { return {kCctMoveKey.id, state}; }

TEST_CASE("row 287: the plan asks the owner's CCT move state only when ours differs and the game has a slot for it") {
    const std::vector<Key> keys = KeysOf(kKoume);
    CHECK(Plan(keys, State({M(2)}), State({M(1)})) == std::vector<BrainValue>{M(2)});
    CHECK(Plan(keys, State({M(0)}), State({M(2)})) == std::vector<BrainValue>{M(0)});
    CHECK(Plan(keys, State({M(2)}), State({M(2)})).empty());
    CHECK(Plan(keys, State({M(3)}), State({M(1)})).empty());   // no slot for it
    CHECK(Plan(keys, State({M(-1)}), State({M(1)})).empty());
    CHECK(Plan(keys, State({M(2)}), State({})).empty());       // ours not read (no CCT)
    CHECK(Plan(keys, State({}), State({M(1)})).empty());       // an older owner sent none
    // With blackboard keys: each by its own rule.
    const std::vector<Key> king = KeysOf(kKing);
    CHECK(Plan(king, State({C(2), M(2)}), State({C(1), R(0), S(0), M(1)})) ==
          State({C(2), M(2)}).values);
}

TEST_CASE("row 287: our boss's CCT move state is sent, a copy's is left alone") {
    Table t;
    FakeGuest g;
    g.Cct(kPhantom, kCct, 2);
    Publish(t, Ours(kPhantom, kKoume));
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 1);  // the block, for a hand-over to come
    CHECK(calls[0].function == kMain + addr::kMalloc);
    CHECK(g.malloc_asked == addr::kBlockSize);
    CHECK(addr::kBlockSize == 0x10 + CoopMoveState::kBlockBytes);
    CHECK(t.OwnerBoard(kPhantom) == State({M(2)}));
    g.Cct(kPhantom, kCct, 1);  // (its own fall-down's first step)
    (void)Frame(t, g);
    CHECK(t.OwnerBoard(kPhantom) == State({M(1)}));
    // With blackboard keys: in the wire's order with them.
    Table k;
    King(g, 2, false);
    g.Cct(kDodongo, kCct + 0x10000, 0);
    Publish(k, Ours());
    (void)Frame(k, g);
    CHECK(k.OwnerBoard(kDodongo) == State({C(2), R(0), S(0), M(0)}));
    // A copy: nothing asked of the game, whatever its owner's state.
    Table c;
    FakeGuest gc;
    gc.Cct(kPhantom, kCct, 1);
    Publish(c, Theirs(kPhantom, kKoume));
    (void)Frame(c, gc);
    c.Receive(kPhantom, State({M(2)}));
    CHECK(Frame(c, gc).empty());
    CHECK(gc.moves.empty());
    CHECK(gc.MoveState(kCct) == 1);
    CHECK_FALSE(c.OwnerBoard(kPhantom));
}

TEST_CASE("row 287: a copy made ours takes its old owner's CCT move state through the game's own change") {
    Table t;
    FakeGuest g;
    g.Cct(kPhantom, kCct, 1);  // the copy's own fall-down was cut before its last step
    Publish(t, Theirs(kPhantom, kKoume));
    (void)Frame(t, g);  // (the block)
    t.Receive(kPhantom, State({M(2)}));
    (void)Frame(t, g);
    (void)t.TakeNotes();
    Publish(t, Ours(kPhantom, kKoume));
    CHECK(t.OwnerBoard(kPhantom) == State({M(2)}));  // until it is in: the old owner's, never our stale own
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + CoopMoveState::kChangeExecute);
    const std::uint64_t node = kBlock + addr::kNodeAt;
    CHECK(calls[0].x[0] == node);
    CHECK(g.moves == std::vector<std::uint64_t>{node});
    // The node as the game reads it.
    CHECK(g.Get<std::uint64_t>(g.Get<std::uint64_t>(g.Get<std::uint64_t>(node + 8) + 8) + 0x1f0) == kPhantom);
    CHECK(g.Get<std::uint32_t>(g.Get<std::uint64_t>(node + 0x20)) == 2);
    CHECK(g.MoveState(kCct) == 2);
    CHECK(t.OwnerBoard(kPhantom) == State({M(2)}));
    CHECK(t.GetCounts().moves == 1);
    CHECK(t.GetCounts().put == 1);
    CHECK(t.GetCounts().refused == 0);
    CHECK(t.TakeChanged().empty());  // (its body's state alone: its AI does not choose again)
    bool said = false;
    for (const std::string& note : t.TakeNotes()) {
        said = said || note.find("CCT move state 2 asked of the game: in (result 0x80000000)") != std::string::npos;
    }
    CHECK(said);
    // Once: the next frames ask nothing.
    CHECK(Frame(t, g).empty());
    CHECK(g.moves.size() == 1);
}

TEST_CASE("row 287: our Phantom Ganon put back by the fall guard is put in his battle move state through the game's change") {
    constexpr const char* kPg = "Enemy_DungeonBoss_PhantomGanon";
    CHECK(CoopMoveState::BattleState(kPg) == std::optional<std::uint32_t>{2});
    CHECK_FALSE(CoopMoveState::BattleState(kKing).has_value());  // (no battle state read for him: nothing asked)
    Table t;
    FakeGuest g;
    g.Cct(kPhantom, kCct, 1);  // left in his knock-down's state: put back, he would fall again
    Publish(t, Ours(kPhantom, kPg));
    (void)Frame(t, g);  // (the block)
    (void)Frame(t, g);
    CHECK(g.moves.empty());  // (ours from the start: nothing asked)
    CHECK_FALSE(t.PutBack(kDodongo));  // (not listed)
    REQUIRE(t.PutBack(kPhantom));
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + CoopMoveState::kChangeExecute);
    CHECK(g.MoveState(kCct) == 2);
    CHECK(t.GetCounts().moves == 1);
    bool asked = false;
    bool said = false;
    for (const std::string& note : t.TakeNotes()) {
        asked = asked || note.find("CCT move state 2 asked of the game: in") != std::string::npos;
        said = said || note.find("put back: 1 move state put in") != std::string::npos;
    }
    CHECK(asked);
    CHECK(said);
    CHECK(t.TakeChanged().empty());  // (its body's state alone: no re-choice from here; the guard asks its own)
    CHECK(Frame(t, g).empty());  // once
    // A copy is never put back here (its owner's game guards it).
    Table c;
    FakeGuest gc;
    gc.Cct(kPhantom, kCct, 1);
    Publish(c, Theirs(kPhantom, kPg));
    (void)Frame(c, gc);
    CHECK_FALSE(c.PutBack(kPhantom));
    // A boss with no battle state known: nothing.
    Table k;
    FakeGuest gk;
    gk.Cct(kPhantom, kCct, 1);
    Publish(k, Ours(kPhantom, kKoume));
    (void)Frame(k, gk);
    CHECK_FALSE(k.PutBack(kPhantom));
}

TEST_CASE("row 287: a put-back stays last when the old owner's state comes late, and a role change drops it") {
    constexpr const char* kPg = "Enemy_DungeonBoss_PhantomGanon";
    {
        // Made ours before its old owner's state came, put back, then the late state (his knock-down's 1) comes:
        // the battle state still goes in after it.
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Theirs(kPhantom, kPg));
        (void)Frame(t, g);  // (the block)
        Publish(t, Ours(kPhantom, kPg));
        CHECK(Frame(t, g).empty());
        REQUIRE(t.PutBack(kPhantom));
        t.Receive(kPhantom, State({M(1)}));
        (void)Frame(t, g);
        CHECK(g.MoveState(kCct) == 2);
        CHECK(Frame(t, g).empty());  // once
        // A later board, the put-in over: nothing more.
        t.Receive(kPhantom, State({M(3)}));
        (void)Frame(t, g);
        CHECK(g.MoveState(kCct) == 2);  // (put back while ours: the battle state stays the last one)
    }
    {
        // The put-back already in, then the late state: 1 would go in last; 2 goes in after it.
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Theirs(kPhantom, kPg));
        (void)Frame(t, g);
        Publish(t, Ours(kPhantom, kPg));
        (void)Frame(t, g);
        REQUIRE(t.PutBack(kPhantom));
        CHECK(Frame(t, g).size() == 1);
        CHECK(g.MoveState(kCct) == 2);
        t.Receive(kPhantom, State({M(1)}));  // (the plan alone would put 1 in: ours is in 2 now)
        CHECK(Frame(t, g).size() == 1);
        CHECK(g.MoveState(kCct) == 2);
        CHECK(Frame(t, g).empty());
    }
    {
        // Put back while ours, made a copy before it went in, then ours again from an old owner in 1: the old
        // put-back is not asked again, nor named in the note.
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Theirs(kPhantom, kPg));
        (void)Frame(t, g);
        t.Receive(kPhantom, State({M(1)}));
        Publish(t, Ours(kPhantom, kPg));
        REQUIRE(t.PutBack(kPhantom));  // (the hand-over's plan not made yet: kept for after it)
        Publish(t, Theirs(kPhantom, kPg));
        (void)Frame(t, g);
        Publish(t, Ours(kPhantom, kPg));
        (void)t.TakeNotes();
        (void)Frame(t, g);
        CHECK(g.moves.empty());
        CHECK(g.MoveState(kCct) == 1);
        bool put_back_said = false;
        for (const std::string& note : t.TakeNotes()) {
            put_back_said = put_back_said || note.find("put back: ") != std::string::npos;
        }
        CHECK_FALSE(put_back_said);
    }
    {
        // Put back with nothing due (ours from the start), made a copy before the frame, then ours again: no stale
        // put-back note or state.
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Ours(kPhantom, kPg));
        (void)Frame(t, g);
        REQUIRE(t.PutBack(kPhantom));
        Publish(t, Theirs(kPhantom, kPg));
        (void)Frame(t, g);
        t.Receive(kPhantom, State({M(1)}));
        Publish(t, Ours(kPhantom, kPg));
        (void)t.TakeNotes();
        (void)Frame(t, g);
        CHECK(g.moves.empty());
        bool put_back_said = false;
        for (const std::string& note : t.TakeNotes()) {
            put_back_said = put_back_said || note.find("put back: ") != std::string::npos;
        }
        CHECK_FALSE(put_back_said);
    }
}

TEST_CASE("row 287: the same state, a state with no slot, a change the game did not make, the state after the news") {
    {
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 2);
        Publish(t, Theirs(kPhantom, kKoume));
        (void)Frame(t, g);
        t.Receive(kPhantom, State({M(2)}));
        Publish(t, Ours(kPhantom, kKoume));
        CHECK(Frame(t, g).empty());
        CHECK(g.moves.empty());
        CHECK(t.GetCounts().same == 1);
    }
    {
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Theirs(kPhantom, kKoume));
        (void)Frame(t, g);
        t.Receive(kPhantom, State({M(7)}));
        Publish(t, Ours(kPhantom, kKoume));
        CHECK(Frame(t, g).empty());
        CHECK(g.moves.empty());
        CHECK(g.MoveState(kCct) == 1);
    }
    {
        Table t;
        FakeGuest g;
        g.move_refused = true;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Theirs(kPhantom, kKoume));
        (void)Frame(t, g);
        t.Receive(kPhantom, State({M(2)}));
        Publish(t, Ours(kPhantom, kKoume));
        CHECK(Frame(t, g).size() == 1);  // asked once, not again
        CHECK(Frame(t, g).empty());
        CHECK(t.GetCounts().refused == 1);
        CHECK(t.GetCounts().moves == 0);
        CHECK(t.OwnerBoard(kPhantom) == State({M(1)}));  // our own from here on
    }
    {
        // Made ours before its old owner's state came (HANDOVER_STATE after the news).
        Table t;
        FakeGuest g;
        g.Cct(kPhantom, kCct, 1);
        Publish(t, Theirs(kPhantom, kKoume));
        (void)Frame(t, g);
        Publish(t, Ours(kPhantom, kKoume));
        CHECK(Frame(t, g).empty());
        t.Receive(kPhantom, State({M(2)}));
        CHECK(Frame(t, g).size() == 1);
        CHECK(g.MoveState(kCct) == 2);
    }
    {
        // A boss with blackboard keys: both go in, and only the blackboard value makes its AI choose again.
        Table t;
        FakeGuest g;
        King(g, 1, false);
        g.Cct(kDodongo, kCct, 1);
        Publish(t, Theirs());
        (void)Frame(t, g);
        t.Receive(kDodongo, State({C(2), R(0), S(0), M(0)}));
        Publish(t, Ours());
        const auto calls = Frame(t, g);
        REQUIRE(calls.size() == 2);
        CHECK(g.S32(kBoard, 2) == 2);
        CHECK(g.MoveState(kCct) == 0);
        CHECK(t.TakeChanged() == std::vector<std::uint64_t>{kDodongo});
        CHECK(t.GetCounts().moves == 1);
        CHECK(t.GetCounts().put == 2);
    }
}

TEST_CASE("row 149: the hand-over goes before the boss table's caller") {
    CHECK(CoopCallerOrders::kBrainState < CoopCallerOrders::kBossTable);
    CHECK(Table::kCallerOrder == CoopCallerOrders::kBrainState);
}

// boss-copy-sync (rows 222, 286, 287; ideas-study item 4): a copy never runs ahead of its owner's move state.
TEST_CASE("boss-copy-sync: the copy plan puts back only s32 and bool keys that differed kCopyBackFrames frames") {
    const std::vector<Key> keys = KeysOf(kKing);
    std::map<std::uint32_t, std::uint64_t> differ;
    const BrainState theirs = State({C(2), R(1), S(0), {kCctMoveKey.id, 3}, {KeyId("Coop_RollTargetPosX"), 9}});
    const BrainState ours = State({C(0), R(5), S(0), {kCctMoveKey.id, 1}, {KeyId("Coop_RollTargetPosX"), 4}});
    // First seen differing at frame 10: nothing yet (the owner's next samples may still bring the same change).
    CHECK(CopyPlan(keys, theirs, ours, differ, 10).empty());
    CHECK(differ.size() == 1);  // (the corner only: a bool 5 is 1, the CCT state and the target place never)
    CHECK(CopyPlan(keys, theirs, ours, differ, 10 + kCopyBackFrames - 1).empty());
    const auto due = CopyPlan(keys, theirs, ours, differ, 10 + kCopyBackFrames);
    CHECK(due == std::vector<BrainValue>{C(2)});
    // A key that agrees again is forgotten: a new difference waits its own frames.
    CHECK(CopyPlan(keys, theirs, State({C(2), R(1), S(0)}), differ, 20).empty());
    CHECK(differ.empty());
    CHECK(CopyPlan(keys, theirs, State({C(1), R(1), S(0)}), differ, 21).empty());
    CHECK(CopyPlan(keys, theirs, State({C(1), R(1), S(0)}), differ, 21 + kCopyBackFrames) ==
          std::vector<BrainValue>{C(2)});
    // A key the owner did not send, or we did not read: never.
    differ.clear();
    CHECK(CopyPlan(keys, State({R(0)}), State({C(1), S(1)}), differ, 1).empty());
    CHECK(differ.empty());
}

TEST_CASE("boss-copy-sync: a copy's own blackboard write is put back to its owner's value through the game's setters") {
    Table t;
    FakeGuest g;
    // The copy's own AI counted to corner 0, the other way round; the owner's is at corner 2, reversed.
    King(g, 0, false);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(1), S(0)}));
    CHECK(Frame(t, g).size() == 1);  // (the value block)
    for (std::uint64_t i = 1; i < kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 2);
    for (const CoopPuppet::Call& c : calls) {
        CHECK(c.x[0] == kBoard);
        CHECK(c.x[2] == kBlock);
        CHECK((c.function == kMain + addr::kSetS32 || c.function == kMain + addr::kSetBool));
    }
    CHECK(g.S32(kBoard, 2) == 2);
    CHECK(g.Bool(kBoard, 3));
    CHECK(g.S32(kBoard, 1) == 7);  // (no other key)
    Counts c = t.GetCounts();
    CHECK(c.copy_back == 2);
    CHECK(c.put == 0);     // (no hand-over)
    CHECK(c.handed == 0);
    CHECK_FALSE(t.OwnerBoard(kDodongo));  // (a copy still sends nothing)
    const auto notes = t.TakeNotes();
    CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
              return n.find("put back to its owner's value") != std::string::npos;
          }) == 1);
    // Its own AI moves the corner on by itself: put back again after the frames.
    g.SetS32(kBoard, 2, 3);
    for (std::uint64_t i = 0; i < kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(Frame(t, g).size() == 1);
    CHECK(g.S32(kBoard, 2) == 2);
    // The owner's own change comes: the copy's value that is already the owner's new one is left alone.
    g.SetS32(kBoard, 2, 3);
    t.Receive(kDodongo, State({C(3), R(1), S(0)}));
    for (std::uint64_t i = 0; i < 2 * kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(t.GetCounts().copy_back == 3);
}

TEST_CASE("boss-copy-sync: no put-back while the copy runs its own changes, before the owner's values, or a locked key") {
    Table t;
    FakeGuest g;
    King(g, 0, false);
    // No value of the owner's yet: its own stays.
    Publish(t, Theirs());
    for (std::uint64_t i = 0; i <= 2 * kCopyBackFrames; ++i) {
        (void)Frame(t, g);
    }
    CHECK(g.sets.empty());
    // Running its own (our event, its reaction to our hit, its death): its writes are its own meanwhile.
    Member own = Theirs();
    own.runs_own = true;
    Publish(t, own);
    t.Receive(kDodongo, State({C(2), R(0), S(0)}));
    for (std::uint64_t i = 0; i <= 2 * kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(g.S32(kBoard, 2) == 0);
    // Its own time over: the frames start then, and the value goes back.
    Publish(t, Theirs());
    for (std::uint64_t i = 0; i < kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(Frame(t, g).size() == 1);
    CHECK(g.S32(kBoard, 2) == 2);
    // A key the game holds locked: asked once, then left to the game until the owner's values change.
    g.locked.insert(kCorner);
    g.SetS32(kBoard, 2, 1);
    for (std::uint64_t i = 0; i < kCopyBackFrames; ++i) {
        (void)Frame(t, g);
    }
    CHECK(Frame(t, g).size() == 1);
    CHECK(t.GetCounts().copy_refused == 1);
    for (std::uint64_t i = 0; i <= 2 * kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    // review-b213-1: the owner's board changing elsewhere (its CCT move state, its roll target place, another key)
    // does not ask the locked key again; only a new value of that key does.
    const std::uint64_t refused = t.GetCounts().copy_refused;
    for (std::int32_t m = 0; m < 4; ++m) {
        t.Receive(kDodongo, State({C(2), R(0), S(0), {kCctMoveKey.id, m}, {KeyId("Coop_RollTargetPosX"), 10 + m}}));
        for (std::uint64_t i = 0; i <= kCopyBackFrames; ++i) {
            (void)Frame(t, g);
        }
    }
    CHECK(t.GetCounts().copy_refused == refused);
    CHECK(g.sets.size() == 2);  // (the corner put back once, refused once: none more)
    // review-b213-2: the lock was only for a while: the game's own write of the key ends it, while the owner's value
    // never changes. The key is asked again and goes back to the owner's.
    g.locked.clear();
    g.SetS32(kBoard, 2, 5);
    for (std::uint64_t i = 0; i <= kCopyBackFrames; ++i) {
        (void)Frame(t, g);
    }
    CHECK(g.S32(kBoard, 2) == 2);
    CHECK(g.sets.size() == 3);
    CHECK(t.GetCounts().copy_refused == refused);
    g.locked.clear();
    t.Receive(kDodongo, State({C(4), R(0), S(1)}));  // (the owner's next corner: asked again)
    for (std::uint64_t i = 0; i <= kCopyBackFrames; ++i) {
        (void)Frame(t, g);
    }
    CHECK(g.S32(kBoard, 2) == 4);
    CHECK(g.Bool(kBoard, 1));
    // Made ours: the hand-over's own plan (nothing differs), then our own game's values: never put back.
    const std::uint64_t back = t.GetCounts().copy_back;
    Publish(t, Ours());
    (void)Frame(t, g);
    g.SetS32(kBoard, 2, 3);
    for (std::uint64_t i = 0; i <= 2 * kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(g.S32(kBoard, 2) == 3);
    CHECK(t.GetCounts().copy_back == back);
}
