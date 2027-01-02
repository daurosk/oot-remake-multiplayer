// SPDX-License-Identifier: GPL-3.0-or-later
// Row 149: an actor's blackboard move state goes with the actor (coop_brain_state.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "coop_boss_native.h"
#include "coop_brain_state.h"
#include "coop_cct_gate.h"
#include "coop_ganon_parts.h"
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
    void Name(std::uint64_t actor, std::uint64_t at, const std::string& name) {
        Write(at, name.c_str(), name.size() + 1);
        Put<std::uint64_t>(actor + CoopPuppet::addr::kActorName, at);
    }
    // An actor's BSA in its component table. After Cct.
    void Bsa(std::uint64_t actor, std::uint64_t at) {
        Put<std::uint64_t>(Get<std::uint64_t>(actor + CoopMoveProbe::addr::kActorComponents) + start::kComponentBsa, at);
    }
    // boss-prebattle-0153: an actor's Life with the no-reaction invincibility names, and its AttentionSender. After Bsa.
    void Waiting(std::uint64_t actor, std::uint64_t at, std::uint64_t bsa, std::int32_t brain,
                 const std::vector<std::uint32_t>& names, std::uint32_t reasons) {
        const std::uint64_t components = Get<std::uint64_t>(actor + CoopMoveProbe::addr::kActorComponents);
        Put<std::uint64_t>(components + start::kComponentLife, at);
        Put<std::uint64_t>(components + start::kComponentSender, at + 0x4000);
        Put<std::uint32_t>(at + 0x4000 + start::kSenderReasons, reasons);
        Put<std::int32_t>(bsa + start::kBrainVerb, brain);
        Put<std::uint64_t>(at + start::kNames, at + 0x5000);
        Put<std::int32_t>(at + start::kNamesRoom, 4);
        Put<std::int32_t>(at + start::kNamesHead, 3);  // (a ring: the second name is at 0)
        Put<std::int32_t>(at + start::kNamesCount, static_cast<std::int32_t>(names.size()));
        for (std::size_t i = 0; i < names.size(); ++i) {
            Put<std::uint32_t>(at + 0x5000 + 4 * ((3 + i) % 4), names[i]);
        }
    }
    std::int32_t Names(std::uint64_t life) { return Get<std::int32_t>(life + start::kNamesCount); }
    std::uint32_t Reasons(std::uint64_t life) { return Get<std::uint32_t>(life + 0x4000 + start::kSenderReasons); }
    // main+0x8d75e0 (taking out: the whole list goes when the name is in it) and main+0x6b9890 (clearing a reason).
    std::uint64_t StartStep(const CoopPuppet::Call& c) {
        ++start_calls;
        if (start_refused) {
            return 0;
        }
        if (c.function == game + start::kSetAttention) {
            REQUIRE(c.x[2] == 1);
            const auto was = Get<std::uint32_t>(c.x[0] + start::kSenderReasons);
            Put<std::uint32_t>(c.x[0] + start::kSenderReasons, was & ~(1u << c.x[1]));
            return 0;
        }
        REQUIRE(c.x[1] == 0);
        const std::uint32_t name = Get<std::uint32_t>(c.x[2]);
        const std::uint64_t names = Get<std::uint64_t>(c.x[0] + start::kNames);
        const std::int32_t count = Names(c.x[0]);
        for (std::int32_t i = 0; i < count; ++i) {
            if (Get<std::uint32_t>(names + 4 * static_cast<std::uint64_t>((3 + i) % 4)) == name) {
                Put<std::uint64_t>(c.x[0] + start::kNamesHead, 0);
                break;
            }
        }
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
        if (c.function == game + start::kSetInvincible || c.function == game + start::kSetAttention) {
            return StartStep(c);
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
    int start_calls = 0;  // boss-prebattle-0153
    bool start_refused = false;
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
    REQUIRE(king.size() == 8);  // (his three, his guard, his roll's target place (row 361) and every actor's CCT move state, row 287)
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

TEST_CASE("design-boss-sync-child P1: Gohma's egg drop, leave and climb end are carried, Barinade's arms are not") {
    const std::vector<Key> gohma = KeysOf("Enemy_DungeonBoss_Gohma");
    const auto find = [&](const std::vector<Key>& keys, std::string_view name) -> const Key* {
        for (const Key& k : keys) {
            if (k.id == KeyId(name)) return &k;
        }
        return nullptr;
    };
    for (const char* name : {"DungeonBossGohma_IsStartSpawnEgg", "DungeonBossGohma_IsLeaveMove",
                             "DungeonBossGohma_IsFinishClimb"}) {
        CAPTURE(name);
        const Key* k = find(gohma, name);
        REQUIRE(k != nullptr);
        CHECK(k->name == std::string_view(name));  // the full name: the short one hashes to another KeyId
        CHECK(k->kind == Kind::boolean);
    }
    // Gohma's 10 keys and her CCT move state fit one component.
    CHECK(gohma.size() == 11);
    CHECK(gohma.size() <= kMaxBrainValues);
    // Keys with no writer of their own, or set and reset by one state the copy runs itself: never carried.
    const std::vector<Key> barinade = KeysOf("Enemy_DungeonBoss_Barinade");
    CHECK(find(barinade, "RemainArmCount") == nullptr);
    CHECK(find(barinade, "IsDisableCounterAt") == nullptr);
    CHECK(find(barinade, "CurrentFormType") != nullptr);
    // fix-king-dodongo-roll-hits-0152: set and reset by one interrupt, but a copy misses its opening event: carried.
    CHECK(find(KeysOf("Enemy_DungeonBoss_Dodongo"), "DungeonBossDodongo_IsInvincible") != nullptr);
    CHECK(find(gohma, "DungeonBossGohma_IsEnabledGuard") == nullptr);
    for (const Key& k : kKeys) {
        CHECK(std::string_view(k.name) != "RemainArmCount");
    }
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

// fix-shield-nut-r3-0152
TEST_CASE("brain state: an enemy made ours while its own AI answers our hit keeps its own state") {
    Table t;
    FakeGuest g;
    King(g, 0, false);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(1), S(0)}));
    (void)Frame(t, g);
    Member ours = Ours();
    ours.keeps_own = true;
    Publish(t, ours);
    (void)Frame(t, g);
    (void)Frame(t, g);
    CHECK(g.sets.empty());
    CHECK(g.S32(kBoard, 2) == 0);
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
    CHECK(Frame(t, g).size() == 1);  // (the block; no setter call of a copy's)
    CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 38.0f);  // (SH2: a copy aims at the owner's place)
    // Its own roll leg set its stale corner again just before the hand-over.
    RollTarget(g, 9.2f, 73.4f, -77.6f);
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
        CHECK(g.Get<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags) == 1u);  // (SH2 neither)
        CHECK(t.GetCounts().aims_unplaced == 1);
        Publish(t, Ours());
        CHECK(Frame(t, g).empty());
        CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 0.0f);
        CHECK(g.Get<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags) == 1u);
        CHECK(t.GetCounts().targets == 0);
    }
    SUBCASE("only the place differs: written, no re-choice asked (TakeChanged empty)") {
        RollTarget(g, 9.2f, 73.4f, -77.6f);
        Member own = Theirs();
        own.runs_own = true;  // (no SH2 aim while it runs its own: the hand-over's put-in is what is looked at)
        Publish(t, own);
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        (void)Frame(t, g);
        Publish(t, Ours());
        CHECK(Frame(t, g).empty());
        CHECK(g.Get<float>(RollTargetAt() + addr::kTargetSlotPos) == 38.0f);
        CHECK(t.GetCounts().targets == 2);
        CHECK(t.TakeChanged().empty());
    }
}

namespace {
std::size_t AimNotes(Table& t, const std::string& with = {}) {
    std::size_t n = 0;
    for (const std::string& note : t.TakeNotes()) {
        n += note.find("aim slot 1:") != std::string::npos && note.find(with) != std::string::npos ? 1 : 0;
    }
    return n;
}
float Pos(FakeGuest& g, int axis) { return g.Get<float>(RollTargetAt() + addr::kTargetSlotPos + 4 * axis); }
}  // namespace

TEST_CASE("SH2: the aim rows are King Dodongo's slot 1 only, on his carried place keys") {
    REQUIRE(kAimSlots.size() == 1);
    CHECK(kAimSlots[0].actor == kKing);
    CHECK(kAimSlots[0].slot == 1u);
    const auto x = AimAxisOf(kKing, KeyId("Coop_RollTargetPosX"));
    const auto z = AimAxisOf(kKing, KeyId("Coop_RollTargetPosZ"));
    REQUIRE(x);
    REQUIRE(z);
    CHECK((x->slot == 1u && x->axis == 0u && z->axis == 2u));
    CHECK_FALSE(AimAxisOf("Enemy_DungeonBoss_Barinade", KeyId("Coop_RollTargetPosX")));
    CHECK_FALSE(AimAxisOf(kKing, KeyId("DungeonBossDodongo_CurrentTargetCornerNum")));
}

TEST_CASE("SH2: a copy's aim slot is set to its owner's place, only a slot that holds one, never while it runs its own") {
    Table t;
    FakeGuest g;
    King(g, 3, true);
    RollTarget(g, 9.2f, 73.4f, -77.6f);
    SUBCASE("the owner's place is written as it is, once per change, and a new aim of the owner's is noted") {
        Publish(t, Theirs());
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        CHECK(Frame(t, g).size() == 1);  // (the block only: the aim is no call)
        CHECK((Pos(g, 0) == 38.0f && Pos(g, 1) == 73.4f && Pos(g, 2) == -48.2f));
        CHECK(g.Get<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags) == (addr::kTargetHasPos | 1));
        CHECK(t.GetCounts().aims == 1);
        CHECK(t.GetCounts().targets == 0);  // (a hand-over's count, not this)
        CHECK(AimNotes(t, "owner (38.0, 73.4, -48.2), ours before (9.2, 73.4, -77.6): written") == 1);
        // Its own roll leg sets its stale corner again: put back, no second line (the owner's place did not change).
        RollTarget(g, 9.2f, 73.4f, -77.6f);
        (void)Frame(t, g);
        CHECK(Pos(g, 0) == 38.0f);
        CHECK(t.GetCounts().aims == 2);
        CHECK(AimNotes(t) == 0);
        (void)Frame(t, g);  // (the same: nothing written)
        CHECK(t.GetCounts().aims == 2);
        // The owner's next aim (his fire): written, one line naming what ours held.
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(1.0f, 2.0f, 3.0f)));
        (void)Frame(t, g);
        CHECK((Pos(g, 0) == 1.0f && Pos(g, 1) == 2.0f && Pos(g, 2) == 3.0f));
        CHECK(AimNotes(t, "owner (1.0, 2.0, 3.0), ours before (38.0, 73.4, -48.2): written") == 1);
        // No place in the owner's slot (its keys not sent): ours is left as it is.
        t.Receive(kDodongo, State({C(3), R(1), S(0)}));
        RollTarget(g, 5.0f, 5.0f, 5.0f);
        (void)Frame(t, g);
        CHECK(Pos(g, 0) == 5.0f);
        CHECK(t.GetCounts().aims == 3);
    }
    SUBCASE("a copy slot with no place is never turned on, one line per owner place") {
        RollTarget(g, 0.0f, 0.0f, 0.0f, false);
        Publish(t, Theirs());
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        (void)Frame(t, g);
        (void)Frame(t, g);
        CHECK(g.Get<std::uint32_t>(RollTargetAt() + addr::kTargetSlotFlags) == 1u);
        CHECK(Pos(g, 0) == 0.0f);
        CHECK(t.GetCounts().aims == 0);
        CHECK(t.GetCounts().aims_unplaced == 1);
        CHECK(AimNotes(t, "ours: no place: not written") == 1);
    }
    SUBCASE("while the copy runs its own changes (our event, our hit): nothing written") {
        Member own = Theirs();
        own.runs_own = true;
        Publish(t, own);
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        (void)Frame(t, g);
        CHECK(Pos(g, 0) == 9.2f);
        CHECK(t.GetCounts().aims == 0);
        CHECK(AimNotes(t) == 0);
    }
    SUBCASE("before any value of the owner's: nothing written") {
        Publish(t, Theirs());
        (void)Frame(t, g);
        CHECK(Pos(g, 0) == 9.2f);
        CHECK(t.GetCounts().aims == 0);
    }
}

TEST_CASE("SH2: with 3 players, both copies aim at the owner's same place") {
    for (const float stale : {9.2f, -20.0f}) {
        Table t;
        FakeGuest g;
        King(g, 3, true);
        RollTarget(g, stale, 73.4f, stale);
        Publish(t, Theirs());
        t.Receive(kDodongo, With({C(3), R(1), S(0)}, Place(38.0f, 73.4f, -48.2f)));
        (void)Frame(t, g);
        CHECK((Pos(g, 0) == 38.0f && Pos(g, 1) == 73.4f && Pos(g, 2) == -48.2f));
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

// boss-copy-sync (rows 222, 286, 287; player-ideas item 4): a copy never runs ahead of its owner's move state.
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

// fix-gohma-walls-0144: Queen Gohma's copy stayed in its ceiling state (2) the whole fight while its owner's went to
// climb (1) and ground (0): her brain alone changes it, and a copy's brain is skipped.
TEST_CASE("fix-gohma-walls-0144: Gohma's copy follows its owner's CCT move state, by the copy plan's frames") {
    CHECK(CoopMoveState::CopyFollowsOwner("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(CoopMoveState::CopyFollowsOwner(""));
    const std::vector<Key> keys = KeysOf("Enemy_DungeonBoss_Gohma");
    const BrainValue m1{kCctMoveKey.id, 1};
    std::map<std::uint32_t, std::uint64_t> differ;
    const BrainState theirs = State({m1});
    const BrainState ours = State({{kCctMoveKey.id, 2}});
    CHECK(CopyPlan(keys, theirs, ours, differ, 10, true).empty());
    CHECK(CopyPlan(keys, theirs, ours, differ, 10 + kCopyBackFrames - 1, true).empty());
    CHECK(CopyPlan(keys, theirs, ours, differ, 10 + kCopyBackFrames, true) == std::vector<BrainValue>{m1});
    // Not followed: never (the old rule), and never a state the game has no slot for.
    differ.clear();
    CHECK(CopyPlan(keys, theirs, ours, differ, 10, false).empty());
    CHECK(CopyPlan(keys, theirs, ours, differ, 10 + kCopyBackFrames, false).empty());
    CHECK(differ.empty());
    CHECK(CopyPlan(keys, State({{kCctMoveKey.id, 3}}), ours, differ, 10, true).empty());
    CHECK(CopyPlan(keys, State({{kCctMoveKey.id, 3}}), ours, differ, 10 + kCopyBackFrames, true).empty());
    CHECK(CopyPlan(keys, State({{kCctMoveKey.id, 2}}), ours, differ, 10 + kCopyBackFrames, true).empty());
}

TEST_CASE("fix-gohma-walls-0144: Gohma's copy is put in her owner's surface state through the game's own change") {
    constexpr char kGohma[] = "Enemy_DungeonBoss_Gohma";
    constexpr std::uint64_t kQueen = 0x6000000;
    constexpr std::uint64_t kQueenCct = 0x7000000;
    const auto run = [](Table& t, FakeGuest& g, int frames) {
        std::size_t calls = 0;
        for (int i = 0; i < frames; ++i) {
            calls += Frame(t, g).size();
        }
        return calls;
    };
    {
        // The copy's body sat on the ceiling state (2); its owner climbs (1), then walks the ground (0).
        Table t;
        FakeGuest g;
        g.Cct(kQueen, kQueenCct, 2);
        Publish(t, Theirs(kQueen, kGohma));
        t.Receive(kQueen, State({{kCctMoveKey.id, 1}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        CHECK(g.MoveState(kQueenCct) == 1);
        CHECK(t.GetCounts().moves == 1);
        CHECK(t.GetCounts().copy_back == 1);
        t.Receive(kQueen, State({{kCctMoveKey.id, 0}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        CHECK(g.MoveState(kQueenCct) == 0);
        CHECK(t.GetCounts().moves == 2);
        // In step: nothing more asked.
        CHECK(run(t, g, 20) == 0);
        // Made ours mid-climb: her body is in her old owner's state already, nothing to put in.
        Publish(t, Ours(kQueen, kGohma));
        (void)run(t, g, 2);
        CHECK(g.MoveState(kQueenCct) == 0);
        CHECK(t.GetCounts().moves == 2);
    }
    {
        // While the copy runs its own (our event, its death): its own state stays.
        Table t;
        FakeGuest g;
        g.Cct(kQueen, kQueenCct, 2);
        Member own = Theirs(kQueen, kGohma);
        own.runs_own = true;
        Publish(t, own);
        t.Receive(kQueen, State({{kCctMoveKey.id, 0}}));
        CHECK(run(t, g, static_cast<int>(kCopyBackFrames) + 4) <= 1);  // (at most the block's malloc)
        CHECK(g.MoveState(kQueenCct) == 2);
    }
    {
        // fix-boss-copy-body-0151: another boss's copy (Koume) follows too (was: left to its own actions).
        Table t;
        FakeGuest g;
        g.Cct(kQueen, kQueenCct, 2);
        Publish(t, Theirs(kQueen, kKoume));
        t.Receive(kQueen, State({{kCctMoveKey.id, 0}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 4);
        CHECK(g.MoveState(kQueenCct) == 0);
        CHECK(t.GetCounts().moves == 1);
    }
    {
        // The game refuses the change: asked once, again only when the owner's state changes.
        Table t;
        FakeGuest g;
        g.move_refused = true;
        g.Cct(kQueen, kQueenCct, 2);
        Publish(t, Theirs(kQueen, kGohma));
        t.Receive(kQueen, State({{kCctMoveKey.id, 1}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        CHECK(t.GetCounts().copy_refused == 1);
        CHECK(run(t, g, 20) == 0);
        t.Receive(kQueen, State({{kCctMoveKey.id, 0}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        CHECK(t.GetCounts().copy_refused == 2);
    }
    {
        // fix-owner-gohma-stuck-air-0152 (Gohma hung in the air at her fight start until her owner's wall-climb): her
        // landing's put (ceiling 2 -> ground 0) not taken once is asked again while the owner's state stays 0, and goes
        // in once the game takes it; the owner's next state is not needed.
        Table t;
        FakeGuest g;
        g.move_refused = true;
        g.Cct(kQueen, kQueenCct, 2);
        Publish(t, Theirs(kQueen, kGohma));
        t.Receive(kQueen, State({{kCctMoveKey.id, 0}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        CHECK(t.GetCounts().copy_refused == 1);
        (void)run(t, g, static_cast<int>(kCctRetryFrames + kCopyBackFrames) + 2);
        CHECK(t.GetCounts().copy_refused == 2);  // (asked again, still refused)
        // Held in the old state kCctStuckFrames: noted once, with its tries.
        (void)run(t, g, static_cast<int>(kCctStuckFrames));
        auto notes = t.TakeNotes();
        CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
                  return n.find("its body in CCT move state 2, its owner's 0") != std::string::npos;
              }) == 1);
        CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
                  return n.find("NOT in (try 1,") != std::string::npos;
              }) == 1);
        // Another state of the owner's (climb), not taken either: a first try again, noted.
        t.Receive(kQueen, State({{kCctMoveKey.id, 1}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        notes = t.TakeNotes();
        CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
                  return n.find("its owner's 1: NOT in (try 1,") != std::string::npos;
              }) == 1);
        t.Receive(kQueen, State({{kCctMoveKey.id, 0}}));
        (void)run(t, g, static_cast<int>(kCopyBackFrames) + 2);
        // The game takes it now: in at the next try, with no new state of the owner's.
        g.move_refused = false;
        (void)run(t, g, static_cast<int>(kCctRetryFrames + kCopyBackFrames) + 2);
        CHECK(g.MoveState(kQueenCct) == 0);
        CHECK(t.GetCounts().moves == 1);
        notes = t.TakeNotes();
        CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
                  return n.find("its owner's 0: in at try 2 ") != std::string::npos;
              }) == 1);
        // In step: nothing more asked.
        CHECK(run(t, g, 2 * static_cast<int>(kCctRetryFrames)) == 0);
    }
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
    // design-boss-sync-adult1 r7 (L1): the first put-back of EACH key is noted, by its name.
    CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
              return n.find("put back to its owner's value") != std::string::npos;
          }) == 2);
    CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
              return n.find(std::string("key ") + kCorner + " (0x44f0ae37) put back") != std::string::npos;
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

TEST_CASE("fix-king-dodongo-roll-hits-0152: a copy of King Dodongo opens and closes with its owner's, made ours it is closed") {
    static constexpr char kGuard[] = "DungeonBossDodongo_IsInvincible";
    const auto G = [](std::int32_t v) { return BrainValue{KeyId(kGuard), v}; };
    const auto board = [](FakeGuest& g, bool closed) {
        g.Blackboard(kDodongo, kBoard, {{kCorner, 0}}, {{kReverse, 0}, {kSpawn, 0}, {kGuard, closed ? 1 : 0}});
    };
    const auto frames = [](Table& t, FakeGuest& g) {
        for (std::uint64_t i = 0; i <= kCopyBackFrames + 1; ++i) {
            (void)Frame(t, g);
        }
    };
    Table t;
    FakeGuest g;
    board(g, true);  // 'BombEat' as a copy: closed, and its own AI misses the event that opens him
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(0), R(0), S(0), G(1)}));
    frames(t, g);
    CHECK(g.Bool(kBoard, 2));
    CHECK(g.sets.empty());
    // The blast in his owner's game: open there, so open here, for his whole 'Down'.
    t.Receive(kDodongo, State({C(0), R(0), S(0), G(0)}));
    frames(t, g);
    CHECK_FALSE(g.Bool(kBoard, 2));
    CHECK(g.sets == std::vector<std::string>{kGuard});
    SUBCASE("the stun's end in his owner's game closes him here") {
        t.Receive(kDodongo, State({C(0), R(0), S(0), G(1)}));
        frames(t, g);
        CHECK(g.Bool(kBoard, 2));
    }
    SUBCASE("made ours in his Down (its old owner left): closed, and no re-choice asked for that alone") {
        Publish(t, Ours());
        (void)Frame(t, g);
        CHECK_FALSE(g.Bool(kBoard, 2));  // (never put in by the hand-over: the boss table asks it)
        CHECK(t.PutAfter(kDodongo, true, false));
        (void)Frame(t, g);
        CHECK(g.Bool(kBoard, 2));
        CHECK(t.TakeChanged().empty());
        // Our own game's inhale opens him afterwards: never put back.
        g.SetBool(kBoard, 2, false);
        frames(t, g);
        CHECK_FALSE(g.Bool(kBoard, 2));
    }
    SUBCASE("the session ends in his Down: the board keeps him for that one write") {
        CHECK(t.PutAfter(kDodongo, true, false));
        t.Publish({});
        (void)Frame(t, g);
        CHECK(g.Bool(kBoard, 2));
        g.SetBool(kBoard, 2, false);
        frames(t, g);
        CHECK_FALSE(g.Bool(kBoard, 2));
    }
    SUBCASE("made ours after his roll: the corner our own module's end chose is undone, once") {
        Publish(t, Ours());
        (void)Frame(t, g);
        g.SetS32(kBoard, 0, 3);
        frames(t, g);
        CHECK(g.S32(kBoard, 0) == 3);
        CHECK(t.PutAfter(kDodongo, false, true));
        (void)Frame(t, g);
        CHECK(g.S32(kBoard, 0) == 0);
        g.SetS32(kBoard, 0, 1);  // (his next roll's own choice)
        frames(t, g);
        CHECK(g.S32(kBoard, 0) == 1);
    }
    SUBCASE("an owner of an older build sends no guard: ours stays as our game has it") {
        FakeGuest g2;
        board(g2, true);
        Table t2;
        Publish(t2, Theirs());
        t2.Receive(kDodongo, State({C(0), R(0), S(0)}));
        frames(t2, g2);
        CHECK(g2.sets.empty());
    }
}

TEST_CASE("fix-boss-guards-follow-owner-0152: a copy's guard is its owner's at every frame's start, never handed over, at rest when made ours") {
    constexpr std::uint64_t kBoss = 0x10000000;
    constexpr std::uint64_t kBossBoard = 0x11000000;
    std::size_t tried = 0;
    for (const Guard& guard : kGuards) {
        if (!guard.each_frame) {
            continue;  // (King Dodongo: the case above)
        }
        ++tried;
        const auto key = std::find_if(kKeys.begin(), kKeys.end(), [&guard](const Key& k) {
            return k.boss == guard.actor && k.id == guard.key;
        });
        REQUIRE(key != kKeys.end());
        const std::string actor(guard.actor);
        const std::string name(key->name);
        CAPTURE(actor);
        CAPTURE(name);
        CHECK(CoopBossNative::GuardCloses(actor, "Wait"));  // (the boss table asks its rest: the two lists agree)
        const bool rest = guard.rest != 0;
        const auto board = [&](FakeGuest& g) {
            g.Blackboard(kBoss, kBossBoard, {}, {{"Other", rest ? 0 : 1}, {name, rest ? 1 : 0}});
            // Its change counters, one per key.
            g.Put<std::int32_t>(kBossBoard + addr::kBoolChangeCount, 2);
            g.Put<std::uint64_t>(kBossBoard + addr::kBoolChanges, kBossBoard + 0x90000);
        };
        const auto says = [&guard](bool v) { return State({{guard.key, v ? 1 : 0}}); };
        const Member theirs = Theirs(kBoss, actor.c_str());
        const Member ours = Ours(kBoss, actor.c_str());
        FakeGuest g;
        board(g);
        Table t;
        Publish(t, theirs);
        t.Receive(kBoss, says(rest));
        (void)Frame(t, g);
        CHECK(g.Bool(kBossBoard, 1) == rest);
        CHECK(t.GetCounts().guard_puts == 0);
        // Opened in its owner's game: here at the next frame's start, and at every one after it, though the copy's own AI
        // writes its own value on every frame (the reader sees one value, no flicker).
        t.Receive(kBoss, says(!rest));
        for (std::uint64_t i = 1; i <= 3 * kCopyBackFrames; ++i) {
            (void)Frame(t, g);
            CHECK(g.Bool(kBossBoard, 1) == !rest);
            CHECK(t.GetCounts().guard_puts == i);
            CHECK(g.Get<std::uint8_t>(kBossBoard + 0x90001) == i);  // (counted as the game's setter counts)
            g.SetBool(kBossBoard, 1, rest);
        }
        CHECK(g.sets.empty());
        CHECK(g.Bool(kBossBoard, 0) == !rest);  // (its neighbour is left alone)
        (void)Frame(t, g);
        REQUIRE(g.Bool(kBossBoard, 1) == !rest);
        SUBCASE("closed in its owner's game: closed here") {
            t.Receive(kBoss, says(rest));
            (void)Frame(t, g);
            CHECK(g.Bool(kBossBoard, 1) == rest);
        }
        SUBCASE("the copy runs its own changes: its own AI's value stays") {
            Member own = theirs;
            own.runs_own = true;
            Publish(t, own);
            g.SetBool(kBossBoard, 1, rest);
            Frame(t, g);
            CHECK(g.Bool(kBossBoard, 1) == rest);
        }
        SUBCASE("made ours: not handed over, put at rest once, then our own AI's") {
            Publish(t, ours);
            CHECK(t.PutAfter(kBoss, true, false));
            // In at the hand-over's own frame, before the boss table's caller starts a move of ours in it: what that
            // move writes once (a hand's shield) stays.
            CHECK(Frame(t, g).size() == 1);
            for (std::uint64_t i = 0; i < 3; ++i) {
                CHECK(g.Bool(kBossBoard, 1) == rest);
                (void)Frame(t, g);
            }
            CHECK(t.TakeChanged().empty());
            g.SetBool(kBossBoard, 1, !rest);
            for (std::uint64_t i = 0; i <= kCopyBackFrames + 1; ++i) {
                (void)Frame(t, g);
            }
            CHECK(g.Bool(kBossBoard, 1) == !rest);
        }
        SUBCASE("made ours at rest: the old owner's open guard is not put in") {
            g.SetBool(kBossBoard, 1, rest);
            Publish(t, ours);
            (void)Frame(t, g);
            CHECK(g.Bool(kBossBoard, 1) == rest);
        }
        SUBCASE("the session ends: at rest, then left alone") {
            CHECK(t.PutAfter(kBoss, true, false));
            t.Publish({});
            (void)Frame(t, g);
            CHECK(g.Bool(kBossBoard, 1) == rest);
            g.SetBool(kBossBoard, 1, !rest);
            (void)Frame(t, g);
            CHECK(g.Bool(kBossBoard, 1) == !rest);
        }
        SUBCASE("an owner of an older build sends no guard, or our own boss: ours stays") {
            FakeGuest g2;
            board(g2);
            Table t2;
            Publish(t2, theirs);
            t2.Receive(kBoss, State({{KeyId("Some_Other_Key"), 1}}));
            (void)Frame(t2, g2);
            CHECK(g2.Bool(kBossBoard, 1) == rest);
            Publish(t2, ours);
            g2.SetBool(kBossBoard, 1, !rest);
            (void)Frame(t2, g2);
            CHECK(g2.Bool(kBossBoard, 1) == !rest);
            CHECK(t2.GetCounts().guard_puts == 0);
        }
    }
    CHECK(tried == 7);
}

// design-boss-sync-adult1 Phase 1 (r7-r9, review-r9 CHANGES 1): a copy's put-backs readable from the log.
namespace {

constexpr char kVolvagia[] = "Enemy_DungeonBoss_Volvagia";
constexpr char kHole[] = "DungeonBossVolvagia_HoldingAppearHoleIndex";
constexpr std::uint32_t kHoleId = KeyId(kHole);
static_assert(CopyWatched(kHoleId) && !CopyWatched(kCornerId));
BrainValue Hole(std::int32_t hole) { return {kHoleId, hole}; }

// Volvagia's blackboard (the held hole is s32 index 2), a copy of her, the owner's first sample at hole `owner`, and
// the value block made.
void VolvagiaCopy(Table& t, FakeGuest& g, std::int32_t ours, std::int32_t owner) {
    g.Blackboard(kDodongo, kBoard, {{"Other", 7}, {"DungeonBossVolvagia_BattleState", 1}, {kHole, ours}},
                 {{"DungeonBossVolvagia_IsTurnLeft", 0}});
    Publish(t, Theirs(kDodongo, kVolvagia));
    t.Receive(kDodongo, State({Hole(owner)}));
    REQUIRE(Frame(t, g).size() == 1);  // (the value block)
}
// Frames enough for one put-back (kCopyBackFrames after the difference is first seen); the setter calls made.
std::size_t PutBack(Table& t, FakeGuest& g) {
    std::size_t calls = 0;
    for (std::uint64_t i = 0; i <= kCopyBackFrames; ++i) {
        calls += Frame(t, g).size();
    }
    return calls;
}
void Frames(Table& t, FakeGuest& g, std::uint64_t n) {
    for (std::uint64_t i = 0; i < n; ++i) {
        (void)Frame(t, g);
    }
}
KeyCounts Of(const Table& t, std::uint32_t key) {
    const Counts c = t.GetCounts();
    const auto it = c.per_key.find(key);
    return it != c.per_key.end() ? it->second : KeyCounts{};
}
long long Uncancelled(const KeyCounts& c) {
    return static_cast<long long>(c.back) - 2 * static_cast<long long>(c.lag) - static_cast<long long>(c.catch_up);
}
std::string HexOf(std::uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%x", v);
    return text;
}
std::size_t Saying(const std::vector<std::string>& notes, const std::string& text) {
    return static_cast<std::size_t>(std::count_if(notes.begin(), notes.end(), [&text](const std::string& n) {
        return n.find(text) != std::string::npos;
    }));
}

}  // namespace

TEST_CASE("boss-sync-adult1 r9: a copy behind the owner's hole is a catch-up, what it writes next is its own choice") {
    Table t;
    FakeGuest g;
    VolvagiaCopy(t, g, 1, 1);
    // The owner's airdive chose hole 2; the copy's own Enter has not run yet: it still holds 1 for kCopyBackFrames.
    t.Receive(kDodongo, State({Hole(2)}));
    CHECK(PutBack(t, g) == 1);
    CHECK(g.S32(kBoard, 2) == 2);
    const auto notes = t.TakeNotes();
    CHECK(Saying(notes, std::string("watched key ") + kHole) == 1);
    CHECK(Saying(notes, " #1 own 1 -> owner's 2 (frame ") == 1);
    CHECK(Saying(notes, "(catch-up: the copy had not chosen yet; owner's previous 1)") == 1);
    SUBCASE("then the copy writes the owner's hole (r9 test 1): nothing more") {
        g.SetS32(kBoard, 2, 2);
        CHECK(PutBack(t, g) == 0);
        const KeyCounts c = Of(t, kHoleId);
        CHECK(c.back == 1);
        CHECK(c.catch_up == 1);
        CHECK(c.lag == 0);
        CHECK(Uncancelled(c) == 0);
        Publish(t, Theirs(kDodongo + 8, kKing));  // (her fight is over: no longer listed)
        CHECK(Saying(t.TakeNotes(), std::string(kVolvagia) + ": copy key " + kHole + " (" + HexOf(kHoleId) +
                                        "): 1 put back, 0 lag pairs, 1 catch-ups, 0 uncancelled, 0 refused") == 1);
    }
    SUBCASE("then the copy writes another hole (r9 test 2): uncancelled") {
        g.SetS32(kBoard, 2, 3);
        CHECK(PutBack(t, g) == 1);
        const KeyCounts c = Of(t, kHoleId);
        CHECK(c.catch_up == 1);
        CHECK(Uncancelled(c) == 1);
    }
    SUBCASE("then the copy writes the old hole again (r9 test 3): uncancelled") {
        g.SetS32(kBoard, 2, 1);
        CHECK(PutBack(t, g) == 1);
        const KeyCounts c = Of(t, kHoleId);
        CHECK(c.catch_up == 1);
        CHECK(Uncancelled(c) == 1);
        CHECK(Saying(t.TakeNotes(), "catch-up") == 0);
    }
}

TEST_CASE("boss-sync-adult1 review-r9 CHANGES 1: a copy that caught up in time, then went back to the old hole, is uncancelled") {
    Table t;
    FakeGuest g;
    VolvagiaCopy(t, g, 1, 1);
    // Owner W -> X; the copy writes X at once (row 1: no put-back, nothing to count).
    t.Receive(kDodongo, State({Hole(2)}));
    g.SetS32(kBoard, 2, 2);
    CHECK(PutBack(t, g) == 0);
    // Later, while the owner still holds X, the copy's AI writes W (the old hole): a real divergence.
    g.SetS32(kBoard, 2, 1);
    CHECK(PutBack(t, g) == 1);
    const KeyCounts c = Of(t, kHoleId);
    CHECK(c.back == 1);
    CHECK(c.catch_up == 0);
    CHECK(c.lag == 0);
    CHECK(Uncancelled(c) == 1);
}

TEST_CASE("boss-sync-adult1 r8/r9: a copy ahead of the owner's sample is a lag pair, the lag test before the catch-up") {
    Table t;
    FakeGuest g;
    VolvagiaCopy(t, g, 1, 1);
    // r9 test 4: the copy chose hole 2 before the owner's sample with it came: put back to 1, then forward to 2.
    g.SetS32(kBoard, 2, 2);
    CHECK(PutBack(t, g) == 1);
    CHECK(g.S32(kBoard, 2) == 1);
    t.Receive(kDodongo, State({Hole(2)}));
    CHECK(PutBack(t, g) == 1);
    CHECK(g.S32(kBoard, 2) == 2);
    KeyCounts c = Of(t, kHoleId);
    CHECK(c.back == 2);
    CHECK(c.lag == 1);
    CHECK(c.catch_up == 0);
    CHECK(Uncancelled(c) == 0);
    const auto notes = t.TakeNotes();
    CHECK(Saying(notes, " #1 own 2 -> owner's 1") == 1);
    CHECK(Saying(notes, " #2 own 1 -> owner's 2") == 1);
    CHECK(Saying(notes, "(lag: cancels #1 at frame ") == 1);
    SUBCASE("a third reverse never pairs again (r8)") {
        t.Receive(kDodongo, State({Hole(1)}));
        g.SetS32(kBoard, 2, 5);  // (the copy holds another hole for a frame: no catch-up after it)
        (void)Frame(t, g);
        g.SetS32(kBoard, 2, 2);
        CHECK(PutBack(t, g) == 1);
        c = Of(t, kHoleId);
        CHECK(c.back == 3);
        CHECK(c.lag == 1);
        CHECK(c.catch_up == 0);
        CHECK(Uncancelled(c) == 1);
    }
}

TEST_CASE("boss-sync-adult1 r8/r9: a reverse more than kCopyLagFrames later is no lag pair, no first sample, no catch-up") {
    Table t;
    FakeGuest g;
    SUBCASE("the pair kCopyLagFrames apart: the second half is the catch-up of the owner's change (r9 wins over r8)") {
        VolvagiaCopy(t, g, 1, 1);
        g.SetS32(kBoard, 2, 2);
        CHECK(PutBack(t, g) == 1);
        Frames(t, g, kCopyLagFrames);
        t.Receive(kDodongo, State({Hole(2)}));
        CHECK(PutBack(t, g) == 1);
        const KeyCounts c = Of(t, kHoleId);
        CHECK(c.lag == 0);
        CHECK(c.catch_up == 1);
        CHECK(Uncancelled(c) == 1);
    }
    SUBCASE("X->Y then Y->Z is no lag pair (r8)") {
        VolvagiaCopy(t, g, 1, 1);
        g.SetS32(kBoard, 2, 2);
        CHECK(PutBack(t, g) == 1);  // (#1 own 2 -> owner's 1)
        t.Receive(kDodongo, State({Hole(3)}));
        CHECK(PutBack(t, g) == 1);  // (#2 own 1 -> owner's 3)
        const KeyCounts c = Of(t, kHoleId);
        CHECK(c.lag == 0);
        CHECK(Saying(t.TakeNotes(), "(lag: ") == 0);
    }
    SUBCASE("the owner's first sample already has a hole (r9 test 5, row 8): uncancelled, conservative") {
        VolvagiaCopy(t, g, 5, 2);
        CHECK(PutBack(t, g) == 1);
        const KeyCounts c = Of(t, kHoleId);
        CHECK(c.back == 1);
        CHECK(c.catch_up == 0);
        CHECK(Uncancelled(c) == 1);
    }
}

TEST_CASE("boss-sync-adult1 r9 test 6: a refused put-back is noted with its values and does not disarm the catch-up") {
    Table t;
    FakeGuest g;
    VolvagiaCopy(t, g, 1, 1);
    t.Receive(kDodongo, State({Hole(2)}));
    g.locked.insert(kHole);
    CHECK(PutBack(t, g) == 1);
    CHECK(g.S32(kBoard, 2) == 1);
    CHECK(Saying(t.TakeNotes(), "own 1 -> owner's 2 (frame ") == 1);
    // The refused value is asked again (here: a role change drops it), and now the set lands.
    g.locked.clear();
    Publish(t, Ours(kDodongo, kVolvagia));
    Publish(t, Theirs(kDodongo, kVolvagia));
    CHECK(PutBack(t, g) == 1);
    const KeyCounts c = Of(t, kHoleId);
    CHECK(c.refused == 1);
    CHECK(c.back == 1);
    CHECK(c.catch_up == 1);
    CHECK(Uncancelled(c) == 0);
}

TEST_CASE("boss-sync-adult1 r7/r8: every key's first put-back and refusal is noted, each entry's summary when it is forgotten") {
    Table t;
    FakeGuest g;
    King(g, 0, false);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(0), S(0)}));
    Frames(t, g, kCopyBackFrames + 1);
    CHECK(g.S32(kBoard, 2) == 2);
    // The same key again: counted, not noted again. A locked key: one note.
    g.SetS32(kBoard, 2, 3);
    CHECK(PutBack(t, g) == 1);
    g.locked.insert(kCorner);
    g.SetS32(kBoard, 2, 4);
    CHECK(PutBack(t, g) == 1);
    auto notes = t.TakeNotes();
    CHECK(Saying(notes, std::string("key ") + kCorner + " (0x44f0ae37) put back to its owner's value") == 1);
    CHECK(Saying(notes, std::string("key ") + kCorner + " (0x44f0ae37) left alone: a locked key") == 1);
    KeyCounts c = Of(t, kCornerId);
    CHECK(c.back == 2);
    CHECK(c.refused == 1);
    g.locked.clear();
    SUBCASE("a role change keeps the entry's counts, the boss no longer listed: one summary") {
        Publish(t, Ours());
        Publish(t, Theirs());
        CHECK(PutBack(t, g) == 1);
        Publish(t, Theirs(kDodongo + 8, kVolvagia));
        notes = t.TakeNotes();
        CHECK(Saying(notes, std::string(kKing) + ": copy key " + kCorner + " (0x44f0ae37): 3 put back, 1 refused") == 1);
        CHECK(Saying(notes, ": copy key ") == 1);
    }
    SUBCASE("a new game: the summary before its bosses are dropped") {
        (void)Frame(t, g, kMain + 0x100000);
        CHECK(Saying(t.TakeNotes(), std::string(kKing) + ": copy key " + kCorner + " (0x44f0ae37): 2 put back, 1 refused") == 1);
    }
}

TEST_CASE("boss-sync-adult1 r8 L4: two entries' summaries are each their own, the table's counts are the sum") {
    constexpr std::uint64_t kSecond = 0x1400000;
    constexpr std::uint64_t kSecondBoard = 0x2400000;
    Table t;
    FakeGuest g;
    King(g, 0, false);
    g.Blackboard(kSecond, kSecondBoard, {{kCorner, 0}}, {{kReverse, 0}});
    t.Publish(std::vector<Member>{Theirs(), Theirs(kSecond)});
    t.Receive(kDodongo, State({C(2), R(0)}));
    t.Receive(kSecond, State({C(2), R(0)}));
    Frames(t, g, kCopyBackFrames + 1);
    CHECK(g.S32(kBoard, 2) == 2);
    CHECK(g.S32(kSecondBoard, 0) == 2);
    CHECK(Of(t, kCornerId).back == 2);
    (void)t.TakeNotes();
    const std::string one = std::string(kKing) + ": copy key " + kCorner + " (0x44f0ae37): 1 put back, 0 refused";
    Publish(t, Theirs(kSecond));
    CHECK(Saying(t.TakeNotes(), one) == 1);
    t.Publish(std::vector<Member>{});
    CHECK(Saying(t.TakeNotes(), one) == 1);
}

namespace {

// design-boss-sync-adult2: Bongo Bongo's blackboard: the attack he is forced to (s32 0), each hand's last order (s32 1
// left, s32 2 right), his weak point (bool 0, a guard: kGuards), and his forced model (bool 1, a watched key: no row).
constexpr std::uint64_t kBongo = 0x8000000;
constexpr std::uint64_t kBongoBoard = 0x9000000;
constexpr char kBongoName[] = "Enemy_DungeonBoss_BongoBongo";
constexpr char kLeftHand[] = "Enemy_DungeonBoss_BongoBongo_LeftHandState";
constexpr char kRightHand[] = "Enemy_DungeonBoss_BongoBongo_RightHandState";
constexpr char kWeakpoint[] = "Enemy_DungeonBoss_BongoBongo_IsWeakpointEnable";
constexpr char kForceModel[] = "Enemy_DungeonBoss_BongoBongo_IsForceModelVisible";
BrainValue L(std::int32_t order) { return {KeyId(kLeftHand), order}; }
BrainValue Rh(std::int32_t order) { return {KeyId(kRightHand), order}; }
void Bongo(FakeGuest& g, std::int32_t left, std::int32_t right, bool weakpoint) {
    g.Blackboard(kBongo, kBongoBoard,
                 {{"Enemy_DungeonBoss_BongoBongo_ForceAttackCommand", 0}, {kLeftHand, left}, {kRightHand, right}},
                 {{kWeakpoint, weakpoint ? 1 : 0}, {kForceModel, 1}});
}

// design-boss-sync-adult2 P2: Twinrova's blackboard: her element streak (s32 0), her last element (s32 1), and the
// streak's most (s32 2, a watched key: no row).
constexpr std::uint64_t kTwinrova = 0xa000000;
constexpr std::uint64_t kTwinrovaBoard = 0xb000000;
constexpr char kTwinrovaName[] = "Enemy_DungeonBoss_Twinrova";
constexpr char kStreak[] = "Twinrova_SameElementBulletContinuityNum";
constexpr char kPrevElement[] = "Twinrova_PrevElement";
constexpr char kStreakMax[] = "Twinrova_SameElementBulletContinuityMaxNum";
BrainValue Streak(std::int32_t n) { return {KeyId(kStreak), n}; }
BrainValue Element(std::int32_t e) { return {KeyId(kPrevElement), e}; }
void Twinrova(FakeGuest& g, std::int32_t streak, std::int32_t element) {
    g.Blackboard(kTwinrova, kTwinrovaBoard, {{kStreak, streak}, {kPrevElement, element}, {kStreakMax, 3}}, {});
}

std::uint64_t g_now_us = 1'000'000;
std::uint64_t TestNow() { return g_now_us; }

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

}  // namespace

TEST_CASE("design-boss-sync-adult2 P1: Bongo Bongo's hand orders are s32 rows, his weak point and his look while down are guards") {
    const std::vector<Key> keys = KeysOf(kBongoName);
    for (const char* name : {kLeftHand, kRightHand}) {
        const auto it = std::find_if(keys.begin(), keys.end(), [name](const Key& k) { return k.name == name; });
        REQUIRE(it != keys.end());
        CHECK(it->kind == Kind::s32);
        CHECK(it->id == KeyId(name));
    }
    CHECK(keys.size() == 9);  // (forced attack, three forced flags, two hand orders, two guards, the CCT move state)
    const std::vector<Key> watch = WatchKeysOf(kBongoName);
    CHECK(watch.size() == 1);  // (IsForceModelVisible)
    CHECK(std::any_of(keys.begin(), keys.end(), [](const Key& k) { return k.name == kWeakpoint; }));
    CHECK_FALSE(HandedOver(KeyId(kWeakpoint)));
    // A hand's order its copy wrote by itself is put back to the owner's after kCopyBackFrames.
    std::map<std::uint32_t, std::uint64_t> differ;
    CHECK(CopyPlan(keys, State({L(2), Rh(1)}), State({L(3), Rh(1)}), differ, 5).empty());
    CHECK(CopyPlan(keys, State({L(2), Rh(1)}), State({L(3), Rh(1)}), differ, 5 + kCopyBackFrames) ==
          std::vector<BrainValue>{L(2)});
}

TEST_CASE("design-boss-sync-adult2 P1: a copy's hand order is put back, and a game made his owner goes on with the old owner's") {
    Table t;
    t.SetClock(TestNow);
    FakeGuest g;
    Bongo(g, 3, 1, false);
    Publish(t, Theirs(kBongo, kBongoName));
    t.Receive(kBongo, State({L(2), Rh(1)}));
    CHECK(Frame(t, g).size() == 1);  // (the value block)
    for (std::uint64_t i = 1; i < kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(Frame(t, g).size() == 1);
    CHECK(g.S32(kBongoBoard, 1) == 2);
    CHECK(g.S32(kBongoBoard, 2) == 1);
    CHECK(t.GetCounts().copy_back == 1);
    // The turn: the old owner's last orders (the right hand down, order 4) go in before his brain decides.
    t.Receive(kBongo, State({L(2), Rh(4)}));
    Publish(t, Ours(kBongo, kBongoName));
    (void)Frame(t, g);
    CHECK(g.S32(kBongoBoard, 1) == 2);
    CHECK(g.S32(kBongoBoard, 2) == 4);
    CHECK_FALSE(g.Bool(kBongoBoard, 0));  // (a guard is never put in)
}

TEST_CASE("Bongo's small hands: our own Bongo Bongo's weak point is read each frame, a copy's never") {
    Table t;
    t.SetClock(TestNow);
    FakeGuest g;
    Bongo(g, 3, 1, true);
    CHECK_FALSE(t.OwnValue(kBongo, kWeakpoint));  // (not listed)
    Publish(t, Ours(kBongo, kBongoName));
    (void)Frame(t, g);
    CHECK(t.OwnValue(kBongo, kWeakpoint) == 1);
    Bongo(g, 3, 1, false);
    (void)Frame(t, g);
    CHECK(t.OwnValue(kBongo, kWeakpoint) == 0);
    CHECK_FALSE(t.OwnValue(kBongo, kForceModel));  // (a watched key: no row)
    Publish(t, Theirs(kBongo, kBongoName));
    (void)Frame(t, g);
    CHECK_FALSE(t.OwnValue(kBongo, kWeakpoint));
}

TEST_CASE("design-boss-sync-adult2 P2: Twinrova's element streak and last element are s32 rows, the streak's most only watched") {
    const std::vector<Key> keys = KeysOf(kTwinrovaName);
    for (const char* name : {kStreak, kPrevElement}) {
        const auto it = std::find_if(keys.begin(), keys.end(), [name](const Key& k) { return k.name == name; });
        REQUIRE(it != keys.end());
        CHECK(it->kind == Kind::s32);
        CHECK(it->id == KeyId(name));
    }
    CHECK(keys.size() == 3);  // (the streak, the last element, the CCT move state)
    const std::vector<Key> watch = WatchKeysOf(kTwinrovaName);
    CHECK(watch.size() == 10);
    for (const char* name : {kStreak, kPrevElement}) {
        CHECK(std::none_of(watch.begin(), watch.end(), [name](const Key& k) { return k.name == name; }));
    }
    CHECK(std::none_of(keys.begin(), keys.end(), [](const Key& k) { return k.name == kStreakMax; }));
    CHECK(std::any_of(watch.begin(), watch.end(), [](const Key& k) { return k.name == kStreakMax; }));
    // A streak its copy counted by itself is put back to the owner's after kCopyBackFrames.
    std::map<std::uint32_t, std::uint64_t> differ;
    CHECK(CopyPlan(keys, State({Streak(2), Element(1)}), State({Streak(0), Element(1)}), differ, 5).empty());
    CHECK(CopyPlan(keys, State({Streak(2), Element(1)}), State({Streak(0), Element(1)}), differ, 5 + kCopyBackFrames) ==
          std::vector<BrainValue>{Streak(2)});
}

TEST_CASE("design-boss-sync-adult2 P2: a copy's streak is put back, and a game made her owner goes on with the old owner's") {
    Table t;
    t.SetClock(TestNow);
    FakeGuest g;
    Twinrova(g, 0, 2);
    Publish(t, Theirs(kTwinrova, kTwinrovaName));
    t.Receive(kTwinrova, State({Streak(1), Element(2)}));
    CHECK(Frame(t, g).size() == 1);  // (the value block)
    for (std::uint64_t i = 1; i < kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(Frame(t, g).size() == 1);
    CHECK(g.S32(kTwinrovaBoard, 0) == 1);
    CHECK(g.S32(kTwinrovaBoard, 1) == 2);
    CHECK(t.GetCounts().copy_back == 1);
    // The turn: the old owner's last streak (two shots of element 1) goes in before her brain shoots again.
    t.Receive(kTwinrova, State({Streak(2), Element(1)}));
    Publish(t, Ours(kTwinrova, kTwinrovaName));
    (void)Frame(t, g);
    CHECK(g.S32(kTwinrovaBoard, 0) == 2);
    CHECK(g.S32(kTwinrovaBoard, 1) == 1);
    CHECK(g.S32(kTwinrovaBoard, 2) == 3);  // (a watched key is never put in)
}

TEST_CASE("design-boss-sync-adult2 P0: the fight line names each row, each watched key and each row's put-backs") {
    Member none{1, Role::owner, 0, "X", false};
    CHECK(FightLine(none, {}, {}, {}, {}, {}) == "X owner p0: rows -; watch -; back -");
    const std::vector<Key> keys = KeysOf(kKing);
    const std::map<std::uint32_t, std::uint64_t> back{{kCornerId, 3}};
    const std::string line = FightLine(Theirs(), keys, State({C(2), R(1)}), {}, {}, back);
    CHECK(Has(line, std::string(kKing) + " copy p2: rows "));
    CHECK(Has(line, std::string(kCorner) + "=2"));
    CHECK(Has(line, std::string(kReverse) + "=1"));
    CHECK_FALSE(Has(line, std::string(kSpawn) + "="));  // (not read: not named)
    CHECK(Has(line, "; watch -; back " + std::string(kCorner) + "=3"));

    // In the table: a line at once, then one each kFightLineUs, owner and copy alike; its put-backs counted by row.
    g_now_us = 10'000'000;
    Table t;
    t.SetClock(TestNow);
    FakeGuest g;
    Bongo(g, 3, 1, true);
    t.Publish(std::vector<Member>{Theirs(kBongo, kBongoName), Theirs(0x5000000, "Enemy_Other")});
    t.Receive(kBongo, State({L(2), Rh(1)}));
    (void)Frame(t, g);
    std::vector<std::string> lines = t.TakeFightLines();
    REQUIRE(lines.size() == 1);  // (an actor with no row and no watched key in a blackboard: no line)
    CHECK(Has(lines[0], std::string(kBongoName) + " copy p2: rows "));
    CHECK(Has(lines[0], std::string(kLeftHand) + "=3"));
    CHECK(Has(lines[0], std::string(kWeakpoint) + "=1"));
    CHECK(Has(lines[0], "; watch " + std::string(kForceModel) + "=1"));
    CHECK(Has(lines[0], "; back -"));
    for (std::uint64_t i = 0; i < kCopyBackFrames; ++i) {
        (void)Frame(t, g);
    }
    CHECK(t.TakeFightLines().empty());  // (not yet: kFightLineUs)
    g_now_us += kFightLineUs;
    (void)Frame(t, g);
    lines = t.TakeFightLines();
    REQUIRE(lines.size() == 1);
    CHECK(Has(lines[0], std::string(kLeftHand) + "=2"));
    CHECK(Has(lines[0], "; back " + std::string(kLeftHand) + "=1"));
    CHECK(g.Bool(kBongoBoard, 0));  // (this owner sent no weak point: the copy's own stays)
    CHECK(g.Bool(kBongoBoard, 1));  // (a watched key is never put in)
    const std::vector<std::string> notes = t.TakeNotes();  // (the lines are not notes)
    CHECK(std::none_of(notes.begin(), notes.end(), [](const std::string& n) { return Has(n, "; watch "); }));
}

namespace {

// design-boss-sync-adult1 Phase 2 (r6 row 2): Phantom Ganon's blackboard (s32 0 the aura, bools 0 the sky battle,
// 1 the vanish).
constexpr std::uint64_t kPgActor = 0xA000000;
constexpr std::uint64_t kPgBoard = 0xB000000;
constexpr char kPgName[] = "Enemy_DungeonBoss_PhantomGanon";
constexpr char kPgFly[] = "IsFlyingBattleEnv";
constexpr char kPgVanish[] = "IsEstablishDisappear";
BrainValue Fly(bool on) { return {KeyId(kPgFly), on ? 1 : 0}; }
BrainValue Vanish(bool on) { return {KeyId(kPgVanish), on ? 1 : 0}; }
void PhantomGanon(FakeGuest& g, bool fly, bool vanish) {
    g.Blackboard(kPgActor, kPgBoard, {{"Ganondorf_Common_CurrentDarknessAuraType", 0}},
                 {{kPgFly, fly ? 1 : 0}, {kPgVanish, vanish ? 1 : 0}});
}

}  // namespace

TEST_CASE("boss-sync-adult1 Phase 2: Phantom Ganon carries his sky battle and his vanish as bool rows, 7+2 in budget") {
    const std::vector<Key> keys = KeysOf(kPgName);
    for (const char* name : {kPgFly, kPgVanish}) {
        CAPTURE(name);
        const auto it = std::find_if(keys.begin(), keys.end(), [name](const Key& k) { return k.name == name; });
        REQUIRE(it != keys.end());
        CHECK(it->kind == Kind::boolean);
        CHECK(it->id == KeyId(name));
    }
    CHECK(keys.size() == 10);  // (7 rows before, the 2 P6 rows, the CCT move state)
    CHECK(keys.size() <= kMaxBrainValues);
    // Not carried (no writer, design r3), and no painting key (each game's own prop, design r6).
    for (const char* name : {"Ganondorf_Common_IsDamageTriggerForChanceTime", "IsSpecialAttackForNearPlayer",
                             "IsTrigAppear", "IsTrigDisappear"}) {
        CAPTURE(name);
        CHECK(std::none_of(keys.begin(), keys.end(), [name](const Key& k) { return k.name == name; }));
    }
    CHECK(KeysOf("Obj_ForestTemple_PhantomGanonPainting_A_01").size() == 1);  // (its CCT move state only)
    // A sky battle its copy left by itself is put back to the owner's after kCopyBackFrames.
    std::map<std::uint32_t, std::uint64_t> differ;
    CHECK(CopyPlan(keys, State({Fly(true), Vanish(false)}), State({Fly(false), Vanish(false)}), differ, 5).empty());
    CHECK(CopyPlan(keys, State({Fly(true), Vanish(false)}), State({Fly(false), Vanish(false)}), differ,
                   5 + kCopyBackFrames) == std::vector<BrainValue>{Fly(true)});
}

TEST_CASE("boss-sync-adult1 Phase 2: a copy's sky battle is put back, a game made his owner goes on with the old owner's vanish") {
    Table t;
    FakeGuest g;
    PhantomGanon(g, false, false);
    Publish(t, Theirs(kPgActor, kPgName));
    t.Receive(kPgActor, State({Fly(true), Vanish(false)}));
    CHECK(Frame(t, g).size() == 1);  // (the value block)
    for (std::uint64_t i = 1; i < kCopyBackFrames; ++i) {
        CHECK(Frame(t, g).empty());
    }
    CHECK(Frame(t, g).size() == 1);
    CHECK(g.Bool(kPgBoard, 0));
    CHECK_FALSE(g.Bool(kPgBoard, 1));
    CHECK(t.GetCounts().copy_back == 1);
    // The turn: the old owner's last values (back on the ground, his vanish begun) go in before his brain decides.
    t.Receive(kPgActor, State({Fly(false), Vanish(true)}));
    Publish(t, Ours(kPgActor, kPgName));
    (void)Frame(t, g);
    CHECK_FALSE(g.Bool(kPgBoard, 0));
    CHECK(g.Bool(kPgBoard, 1));
    // Ours now: both are sent in his samples.
    PhantomGanon(g, true, false);
    (void)Frame(t, g);
    const auto sent = t.OwnerBoard(kPgActor);
    REQUIRE(sent);
    const std::vector<BrainValue>& v = sent->values;
    CHECK(std::find(v.begin(), v.end(), Fly(true)) != v.end());
    CHECK(std::find(v.begin(), v.end(), Vanish(false)) != v.end());
}

// bsc-miniboss-rows (design-boss-sync-complete phase 4): the mini-boss rows docs/boss-multiplayer.md "Mini-bosses" proved.
namespace {
struct MiniRow {
    const char* actor;
    const char* key;
    Kind kind;
};
constexpr MiniRow kMiniRows[] = {
    {"Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_DarkLink_IsPlayedBerserkStartAnim", Kind::boolean},
    {"Enemy_MiddleBoss_FlareDancer", "RideOffLife", Kind::s32},
    {"Enemy_MiddleBoss_FlareDancer", "FlareDancer_IsAfterRideOffSetUp", Kind::boolean},
    {"Enemy_MiddleBoss_GerudoThief", "IsRequestSpinAttack", Kind::boolean},
    {"Enemy_MiddleBoss_GerudoThief_02", "IsRequestSpinAttack", Kind::boolean},
    {"Enemy_MiddleBoss_GerudoThief_03", "IsRequestSpinAttack", Kind::boolean},
    {"Enemy_MiddleBoss_GerudoThief_04", "IsRequestSpinAttack", Kind::boolean},
    {"Enemy_MiddleBoss_IronKnuckle_Nabooru", "HasArmor", Kind::boolean},
    {"Enemy_MiddleBoss_Lizalfos", "BasicAttackNotHitCount", Kind::s32},
    {"Enemy_MiddleBoss_Lizalfos", "IsReceivedCoopAttackMessage", Kind::boolean},
    {"Enemy_MiddleBoss_Lizalfos", "IsReceivedCoopStandbyMessage", Kind::boolean},
    {"Enemy_MiddleBoss_Poe_Meg", "PoeSisters_ComboAttackNum", Kind::s32},
    {"Enemy_MiddleBoss_Poe_Meg", "PoeMeg_IsCried", Kind::boolean},
    {"Enemy_DeadHand", "DeadHand_LandBattleBeginningLife", Kind::s32},
};
constexpr std::uint64_t kMini = 0xc000000;
constexpr std::uint64_t kMiniBoard = 0xd000000;

// A mini-boss's blackboard holding its rows (s32s and bools each in row order) at `s32` / `b`, and the owner's
// values of them as a sample.
void MiniBoard(FakeGuest& g, std::string_view actor, std::int32_t s32, bool b) {
    Named s32s;
    Named bools;
    for (const MiniRow& r : kMiniRows) {
        if (r.actor != actor) continue;
        (r.kind == Kind::s32 ? s32s : bools).push_back({r.key, r.kind == Kind::s32 ? s32 : std::int32_t{b}});
    }
    g.Blackboard(kMini, kMiniBoard, s32s, bools);
}
BrainState MiniState(std::string_view actor, std::int32_t s32, bool b) {
    std::vector<BrainValue> values;
    for (const Key& k : KeysOf(actor)) {
        if (k.kind == Kind::s32) values.push_back({k.id, s32});
        if (k.kind == Kind::boolean) values.push_back({k.id, std::int32_t{b}});
    }
    return State(std::move(values));
}
// Every row of `actor` as its game holds it now (s32 index / bool index in row order).
void CheckMiniBoard(FakeGuest& g, std::string_view actor, std::int32_t s32, bool b) {
    std::uint32_t si = 0;
    std::uint32_t bi = 0;
    for (const MiniRow& r : kMiniRows) {
        if (r.actor != actor) continue;
        CAPTURE(r.key);
        if (r.kind == Kind::s32) {
            CHECK(g.S32(kMiniBoard, si++) == s32);
        } else {
            CHECK(g.Bool(kMiniBoard, bi++) == b);
        }
    }
}
}  // namespace

TEST_CASE("bsc-miniboss-rows: each proven mini-boss key is a row of its own actor, the not-proven ones are not") {
    for (const MiniRow& r : kMiniRows) {
        CAPTURE(r.actor);
        CAPTURE(r.key);
        const std::vector<Key> keys = KeysOf(r.actor);
        const auto it = std::find_if(keys.begin(), keys.end(), [&r](const Key& k) { return k.name == r.key; });
        REQUIRE(it != keys.end());
        CHECK(it->kind == r.kind);
        CHECK(it->id == KeyId(r.key));
        // (its rows + the CCT move state, nothing else)
        const auto rows = std::count_if(std::begin(kMiniRows), std::end(kMiniRows),
                                        [&r](const MiniRow& o) { return std::string_view(o.actor) == r.actor; });
        CHECK(keys.size() == static_cast<std::size_t>(rows) + 1);
    }
    // Not rows: Big Octo's way round and front count, Dark Link's armor, the thief's arrest (per player), Meg's
    // appear wait; Big Octo's one row is his weak point, the Lizalfos pair's calls are no plain Lizalfos's.
    const auto has = [](std::string_view actor, std::string_view key) {
        const std::vector<Key> keys = KeysOf(actor);
        return std::any_of(keys.begin(), keys.end(), [key](const Key& k) { return k.name == key; });
    };
    CHECK(KeysOf("Enemy_MiddleBoss_BigOcto").size() == 2);
    CHECK(has("Enemy_MiddleBoss_BigOcto", "Enemy_MiddleBoss_IsWeakPointOpen"));
    CHECK_FALSE(has("Enemy_MiddleBoss_BigOcto", "RotateFrontCount"));
    CHECK_FALSE(has("Enemy_MiddleBoss_BigOcto", "IsLogicRotate"));
    CHECK_FALSE(has("Enemy_MiddleBoss_DarkLink", "IsEnabledArmor"));
    CHECK_FALSE(has("Enemy_MiddleBoss_GerudoThief", "IsRequestArrestEvent"));
    CHECK_FALSE(has("Enemy_MiddleBoss_Poe_Meg", "PoeMeg_IsBattleDisabledUntilAppear"));
    CHECK(KeysOf("Enemy_Lizalfos").size() == 1);
    CHECK(KeysOf("Enemy_IronKnuckle").size() == 1);
}

TEST_CASE("bsc-miniboss-rows: a mini-boss copy's rows are put back to its owner's, a game made its owner goes on with them") {
    for (const char* actor : {"Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_FlareDancer", "Enemy_MiddleBoss_GerudoThief",
                              "Enemy_MiddleBoss_GerudoThief_04", "Enemy_MiddleBoss_IronKnuckle_Nabooru",
                              "Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_Poe_Meg", "Enemy_DeadHand"}) {
        CAPTURE(actor);
        Table t;
        t.SetClock(TestNow);
        FakeGuest g;
        MiniBoard(g, actor, 0, false);
        Publish(t, Theirs(kMini, actor));
        t.Receive(kMini, MiniState(actor, 3, true));
        for (std::uint64_t i = 0; i <= kCopyBackFrames + 1; ++i) {
            (void)Frame(t, g);
        }
        CheckMiniBoard(g, actor, 3, true);
        CHECK(t.GetCounts().copy_back >= 1);
        // The turn: the old owner's last values go in before its brain chooses again.
        t.Receive(kMini, MiniState(actor, 5, false));
        Publish(t, Ours(kMini, actor));
        (void)Frame(t, g);
        CheckMiniBoard(g, actor, 5, false);
    }
}

TEST_CASE("bsc-miniboss-rows: the Lizalfos pair's partner call pending at a whole-pair turn goes on in the new owner's game") {
    constexpr char kLiz[] = "Enemy_MiddleBoss_Lizalfos";
    Table t;
    t.SetClock(TestNow);
    FakeGuest g;
    MiniBoard(g, kLiz, 0, false);  // (a copy: its own AI never got the call, sent in the owner's game)
    Publish(t, Theirs(kMini, kLiz));
    // The owner's half got its partner's attack call and has not taken it yet; no standby call.
    const BrainState called = State({{KeyId("BasicAttackNotHitCount"), 1}, {KeyId("IsReceivedCoopAttackMessage"), 1},
                                     {KeyId("IsReceivedCoopStandbyMessage"), 0}});
    t.Receive(kMini, called);
    for (std::uint64_t i = 0; i <= kCopyBackFrames + 1; ++i) {
        (void)Frame(t, g);
    }
    CHECK(g.S32(kMiniBoard, 0) == 1);
    CHECK(g.Bool(kMiniBoard, 0));        // IsReceivedCoopAttackMessage
    CHECK_FALSE(g.Bool(kMiniBoard, 1));  // IsReceivedCoopStandbyMessage
    // The whole pair turns to us: the call is still there for our brain to take.
    Publish(t, Ours(kMini, kLiz));
    (void)Frame(t, g);
    CHECK(g.Bool(kMiniBoard, 0));
}

TEST_CASE("design-boss-part-targets 6a: Bongo Bongo's two-hand order is out while both hands have the clap and no end") {
    const std::uint32_t left = KeyId("Enemy_DungeonBoss_BongoBongo_LeftHandState");
    const std::uint32_t right = KeyId("Enemy_DungeonBoss_BongoBongo_RightHandState");
    const std::uint32_t end = KeyId("Enemy_DungeonBoss_BongoBongo_ActionEnd");
    const auto board = [](std::uint32_t a, std::int32_t av, std::uint32_t b, std::int32_t bv) {
        BrainState s;
        s.values.push_back({std::min(a, b), a < b ? av : bv});
        s.values.push_back({std::max(a, b), a < b ? bv : av});
        return s;
    };
    const BrainState clap = board(left, kBongoClapState, right, kBongoClapState);
    const BrainState going{{{end, 0}}};
    const BrainState ended{{{end, 1}}};
    const char* bongo = "Enemy_DungeonBoss_BongoBongo";
    CHECK(TwoHandOrderOut(bongo, clap, going));
    CHECK_FALSE(TwoHandOrderOut(bongo, clap, ended));  // a hand's action end (0x34260001): over
    CHECK_FALSE(TwoHandOrderOut(bongo, board(left, kBongoClapState, right, 1), going));  // one hand punches
    CHECK_FALSE(TwoHandOrderOut(bongo, board(left, 1, right, 1), going));
    CHECK_FALSE(TwoHandOrderOut(bongo, clap, BrainState{}));  // ActionEnd not read: no bit
    CHECK_FALSE(TwoHandOrderOut(bongo, BrainState{}, going));
    // Every other boss never sets it (Morpha's tentacles and Twinrova's sisters are own parts too).
    for (const char* other : {"Enemy_DungeonBoss_Morpha", "Enemy_KotakeKoumeBattleManager", "Enemy_DungeonBoss_Twinrova",
                              "Enemy_DungeonBoss_BongoBongo_LeftHand"}) {
        CHECK_FALSE(TwoHandOrderOut(other, clap, going));
    }
    // ActionEnd is read only: never carried (KeysOf), so no hand-over or copy write changes.
    const auto keys = KeysOf(bongo);
    CHECK(std::none_of(keys.begin(), keys.end(), [&](const Key& k) { return k.id == end; }));
    const auto reads = ReadKeysOf(bongo);
    REQUIRE(reads.size() == 1);
    CHECK(reads[0].id == end);
    CHECK(ReadKeysOf("Enemy_DungeonBoss_Morpha").empty());
}

TEST_CASE("brain state: a fight line names its boss's owner, from an owner's line and a copy's alike") {
    using CoopBrainState::FightLineOwner;
    CHECK(FightLineOwner("Enemy_DungeonBoss_PhantomGanon copy p3: rows X=1; watch -; back -") == 3);
    CHECK(FightLineOwner("Enemy_DungeonBoss_Ganondorf owner p1: rows -") == 1);
    CHECK(FightLineOwner("Enemy_DungeonBoss_Ganondorf copy p12: rows -") == 12);
    CHECK(FightLineOwner("Enemy_DungeonBoss_Ganondorf copy p: rows -") == 0);
    CHECK(FightLineOwner("Enemy_DungeonBoss_Ganondorf copy p3 rows") == 0);
    CHECK(FightLineOwner("owner changes 9") == 0);
}

TEST_CASE("fix-twinrova-merge-0144: ForceMerge sets a sister's own DungeonBossKotake_IsDamagedDie once, no key: nothing") {
    constexpr std::uint64_t kKotake = 0x1100000, kKoume = 0x1200000, kBoardK = 0x2100000;
    constexpr char kMergeKey[] = "DungeonBossKotake_IsDamagedDie";
    FakeGuest g;
    g.Blackboard(kKotake, kBoardK, {}, {{"IsRequestEvent", 0}, {kMergeKey, 0}});
    Table t;
    t.Publish(std::vector<Member>{{kKotake, Role::owner, 1, "Enemy_DungeonBoss_Kotake", false},
                                  {kKoume, Role::copy, 2, "Enemy_DungeonBoss_Koume", false}});
    Frame(t, g);
    t.TakeNotes();
    CHECK(MergeKeysOf("Enemy_DungeonBoss_Twinrova").empty());
    CHECK(t.ForceMerge("Enemy_DungeonBoss_Twinrova") == 0);
    CHECK(t.ForceMerge("Enemy_DungeonBoss_Kotake") == kKotake);
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets == std::vector<std::string>{kMergeKey});
    CHECK(g.Bool(kBoardK, 1));
    CHECK_FALSE(g.Bool(kBoardK, 0));  // her ask flag is her own AI's
    // Koume's brain not there (gone, or loading): nothing set, one note, no call.
    g.sets.clear();
    CHECK(t.ForceMerge("Enemy_DungeonBoss_Koume") == kKoume);
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets.empty());
    int said = 0;
    for (const auto& n : t.TakeNotes()) said += n.find("IsDamagedDie not found: not set") != std::string::npos;
    CHECK(said == 1);
}

TEST_CASE("build-twinrova-sisters-idle-0144: ClearLock sets a sister's own lock flag false by name, no key: nothing") {
    constexpr std::uint64_t kKotake = 0x1100000, kKoume = 0x1200000, kBoardK = 0x2100000;
    constexpr char kLockKey[] = "DungeonBossKotake_IsStateChangeLockedByAnime";
    FakeGuest g;
    g.Blackboard(kKotake, kBoardK, {}, {{"IsRequestEvent", 1}, {kLockKey, 1}});
    Table t;
    t.Publish(std::vector<Member>{{kKotake, Role::owner, 1, "Enemy_DungeonBoss_Kotake", false},
                                  {kKoume, Role::owner, 1, "Enemy_DungeonBoss_Koume", false}});
    Frame(t, g);
    CHECK(LockKeysOf("Enemy_DungeonBoss_Twinrova").empty());
    CHECK(t.LockRead(kKotake) == std::optional<bool>(true));
    CHECK_FALSE(t.LockRead(kKoume));  // her brain not there
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets.empty());  // never by itself
    CHECK_FALSE(t.ClearLock(0x9900000));
    CHECK(t.ClearLock(kKotake));
    // A frame whose call was not made: asked again.
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Bool(kBoardK, 1));
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets == std::vector<std::string>{kLockKey});
    CHECK_FALSE(g.Bool(kBoardK, 1));
    CHECK(g.Bool(kBoardK, 0));  // every other flag is her own AI's
    CHECK(t.LockRead(kKotake) == std::optional<bool>(false));
    // Already false: no call. No brain (gone, or loading): no call, one note.
    g.sets.clear();
    t.TakeNotes();
    CHECK(t.ClearLock(kKotake));
    CHECK(t.ClearLock(kKoume));
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets.empty());
    int not_found = 0, nothing = 0;
    for (const auto& n : t.TakeNotes()) {
        not_found += n.find("IsStateChangeLockedByAnime not found") != std::string::npos;
        nothing += n.find("nothing to clear") != std::string::npos;
    }
    CHECK(not_found == 1);
    CHECK(nothing == 1);
}

TEST_CASE("build-twinrova-idle-2-0144: SisterStateRead names a sister's four state bools and her lock, not found: ?") {
    constexpr std::uint64_t kKotake = 0x1100000, kKoume = 0x1200000, kBoardK = 0x2100000;
    FakeGuest g;
    g.Blackboard(kKotake, kBoardK, {},
                 {{"DungeonBossKotake_IsMainMove", 1}, {"DungeonBossKotake_IsPreMainMove", 0},
                  {"DungeonBossKotake_IsStartAttackAnime", 1}, {"DungeonBossKotake_IsStateChangeLockedByAnime", 1}});
    Table t;
    t.Publish(std::vector<Member>{{kKotake, Role::owner, 1, "Enemy_DungeonBoss_Kotake", false},
                                  {kKoume, Role::owner, 1, "Enemy_DungeonBoss_Koume", false}});
    Frame(t, g);
    CHECK(SisterStateKeysOf("Enemy_DungeonBoss_Twinrova").empty());
    CHECK(SisterStateKeysOf("Enemy_DungeonBoss_Koume").size() == 4);
    CHECK(t.SisterStateRead(kKotake) == "main=1 pre=0 interval=? start-anime=1 lock=1");
    CHECK(t.SisterStateRead(kKoume) == "main=? pre=? interval=? start-anime=? lock=?");  // her brain not there
    CHECK(t.SisterStateRead(0x9900000) == "not listed");
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets.empty());  // read only
}


TEST_CASE("fix-boss-takeover-edges-0145: a lock clear asked as the session ends is made once, then the entry goes") {
    constexpr std::uint64_t kKotake = 0x1100000, kBoardK = 0x2100000;
    constexpr char kLockKey[] = "DungeonBossKotake_IsStateChangeLockedByAnime";
    FakeGuest g;
    g.Blackboard(kKotake, kBoardK, {}, {{"IsRequestEvent", 1}, {kLockKey, 1}});
    Table t;
    const std::vector<Member> copy{{kKotake, Role::copy, 2, "Enemy_DungeonBoss_Kotake", false}};
    t.Publish(copy);
    Frame(t, g);
    CHECK(t.LockRead(kKotake) == std::optional<bool>(true));
    // The session's end: her clear asked, then nothing listed (Publish({})). Before: the entry dropped, no write.
    CHECK(t.ClearLock(kKotake));
    t.Publish({});
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets == std::vector<std::string>{kLockKey});
    CHECK_FALSE(g.Bool(kBoardK, 1));
    CHECK_FALSE(t.LockRead(kKotake));  // (made: forgotten)
    // Her flag set again by her own move: nothing of ours writes it any more.
    g.sets.clear();
    g.SetBool(kBoardK, 1, true);
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets.empty());
    // Not made before the next session lists her: a fresh entry there, no clear carried in.
    CHECK(t.ClearLock(kKotake) == false);
    t.Publish(copy);
    CHECK(t.ClearLock(kKotake));
    t.Publish({});
    t.Publish(copy);  // (the next session's first listing, no frame between)
    for (int i = 0; i < 3; ++i) Frame(t, g);
    CHECK(g.sets.empty());
    CHECK(t.LockRead(kKotake) == std::optional<bool>(true));
}

// fix-boss-copy-body-0151 (owner 12-20, non-leaders, v0.15.0): King Dodongo inside the floor and not moving, a Twinrova
// sister and Phantom Ganon unseen or spazzing. Since the one-owner fight a non-leader's boss is a copy for the whole
// fight and never made ours, so only the copy rule can bring its body into its owner's CCT move state; on dev that rule
// was Gohma's alone, and every other boss copy kept the state it had when the owner's verbs came.
TEST_CASE("fix-boss-copy-body-0151: every boss copy follows its owner's CCT move state, never a mirror boss") {
    constexpr const char* kPg = "Enemy_DungeonBoss_PhantomGanon";
    for (const char* boss : {kKing, kPg, kKoume, "Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Barinade",
                             "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_BongoBongo",
                             "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganon"}) {
        INFO(boss);
        CHECK(CoopMoveState::CopyFollowsOwner(boss));
    }
    CHECK_FALSE(CoopMoveState::CopyFollowsOwner("Enemy_MiddleBoss_DarkLink"));
    constexpr std::uint64_t kBoss = 0x6100000;
    constexpr std::uint64_t kBossCct = 0x7100000;
    const auto run = [](Table& t, FakeGuest& g, int frames) {
        for (int i = 0; i < frames; ++i) {
            (void)Frame(t, g);
        }
    };
    for (const char* boss : {kKing, kPg, kKoume}) {
        INFO(boss);
        // The copy's body kept the state it had when the owner's verbs came (1); its owner fights in another (2).
        Table t;
        FakeGuest g;
        g.Cct(kBoss, kBossCct, 1);
        Publish(t, Theirs(kBoss, boss));
        t.Receive(kBoss, State({{kCctMoveKey.id, 2}}));
        run(t, g, static_cast<int>(kCopyBackFrames) + 4);
        CHECK(g.MoveState(kBossCct) == 2);
        CHECK(t.GetCounts().moves == 1);
        // The owner's next change comes the same way.
        t.Receive(kBoss, State({{kCctMoveKey.id, 0}}));
        run(t, g, static_cast<int>(kCopyBackFrames) + 4);
        CHECK(g.MoveState(kBossCct) == 0);
        CHECK(t.GetCounts().moves == 2);
    }
}

// design-boss-rally-0151 P-B (coop_cct_gate.h): Phantom Ganon's copy, downed: its own knock-down module asks the game's
// change for state 1 every frame (host log rc-0151-2 18034..18079, 260 times), and our follow put took it back to its
// owner's 0 every frame. The brain table hands its copies to the CCT gate each frame; the wrap refuses the copy's own
// ask, so the body stays in its owner's state and our put is asked only when the owner's state changes.
TEST_CASE("design-boss-rally-0151 P-B: a downed copy's own asks are refused: one put per owner change, not one per frame") {
    constexpr char kPgName[] = "Enemy_DungeonBoss_PhantomGanon";
    constexpr std::uint64_t kPg = 0x6100000;
    constexpr std::uint64_t kPgCct = 0x7100000;
    // The copy's own knock-down: the game's change of the CCT, as the wrap lets it run.
    const auto own_ask = [&](FakeGuest& g, std::uint32_t asked) {
        if (!CoopCctGate::TheTable().Refuse(kPg, asked, false)) {
            g.Cct(kPg, kPgCct, asked);
        }
    };
    const auto downed = [&](bool gate_on, int& fall_frames) {
        CoopCctGate::TheTable().Clear();
        CoopCctGate::TheTable().SetOn(gate_on);
        Table t;
        FakeGuest g;
        g.Cct(kPg, kPgCct, 0);
        Publish(t, Theirs(kPg, kPgName));
        t.Receive(kPg, State({{kCctMoveKey.id, 0}}));
        (void)Frame(t, g);  // (its first frame: handed in)
        fall_frames = 0;
        for (int i = 0; i < 260; ++i) {
            own_ask(g, 1);
            fall_frames += g.MoveState(kPgCct) == 1 ? 1 : 0;  // (what its gravity step meets before our put)
            (void)Frame(t, g);
        }
        const std::uint64_t moves = t.GetCounts().moves;
        // The owner gets up (2, its battle state): one put, its own asks for 1 still refused.
        t.Receive(kPg, State({{kCctMoveKey.id, 2}}));
        for (int i = 0; i < static_cast<int>(kCopyBackFrames) + 4; ++i) {
            own_ask(g, 1);
            (void)Frame(t, g);
        }
        if (gate_on) {
            CHECK(g.MoveState(kPgCct) == 2);
            CHECK(t.GetCounts().moves == moves + 1);
        }
        // Made ours: its own asks run at once (the next frame hands it in no more).
        Publish(t, Ours(kPg, kPgName));
        (void)Frame(t, g);
        own_ask(g, 1);
        CHECK(g.MoveState(kPgCct) == 1);
        CoopCctGate::TheTable().Clear();
        CoopCctGate::TheTable().SetOn(true);
        return moves;
    };
    int fall_on = 0, fall_off = 0;
    const std::uint64_t on = downed(true, fall_on);
    const std::uint64_t off = downed(false, fall_off);
    CHECK(on == 0);         // (its body never left its owner's state: nothing to put)
    CHECK(fall_on == 0);
    CHECK(off >= 20);       // (the old path: a put after nearly every own ask)
    CHECK(fall_off >= 200); // (and the body met the frame in the fall state)
}

TEST_CASE("boss-prebattle-0153: Gohma made ours in her fight can be hit, and only then") {
    // NEXT2-305 B-run3: a copy that waited ('PreBattle' in her Life's list, brain verb 1) got move state 1 and brain verb
    // 12 from her owner and was handed over: the name stayed to the end of the log, on the ground and on the ceiling.
    constexpr char kGohma[] = "Enemy_DungeonBoss_Gohma";
    constexpr std::uint64_t kQueen = 0x6000000;
    constexpr std::uint64_t kCct = 0x7000000;
    constexpr std::uint64_t kBsa = 0x7100000;
    constexpr std::uint64_t kLife = 0x7200000;
    const std::uint32_t wait = KeyId("PreBattle");
    CHECK(wait == 0xd97d6368u);
    const auto run = [](Table& t, FakeGuest& g, int frames) {
        for (int i = 0; i < frames; ++i) {
            (void)Frame(t, g);
        }
    };
    const auto make = [&](FakeGuest& g, std::uint32_t cct, std::int32_t brain, const std::vector<std::uint32_t>& names,
                          std::uint32_t reasons) {
        g.Cct(kQueen, kCct, cct);
        g.Bsa(kQueen, kBsa);
        g.Waiting(kQueen, kLife, kBsa, brain, names, reasons);
    };
    const int done = 2 * static_cast<int>(kCctRetryFrames) + 20;
    {
        Table t;
        FakeGuest g;
        make(g, 2, 1, {wait}, 0x81);  // (bit 7: another reason, not ours to clear)
        Publish(t, Theirs(kQueen, kGohma));
        t.Receive(kQueen, State({{kCctMoveKey.id, 2}}));
        run(t, g, 30);
        g.Put<std::int32_t>(kBsa + start::kBrainVerb, 12);
        t.Receive(kQueen, State({{kCctMoveKey.id, 1}}));
        run(t, g, 30);
        CHECK(g.start_calls == 0);  // (a copy: her owner's game judges her hits)
        Publish(t, Ours(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.Names(kLife) == 0);
        CHECK(g.Reasons(kLife) == 0x80);
        CHECK(g.start_calls == 2);
        // Closed: a later hold of the game's own is left alone.
        g.Waiting(kQueen, kLife, kBsa, 15, {wait}, 1);
        run(t, g, done);
        CHECK(g.start_calls == 2);
        // Handed away and back (leave and come back): asked again.
        Publish(t, Theirs(kQueen, kGohma));
        run(t, g, 5);
        Publish(t, Ours(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.Names(kLife) == 0);
    }
    {
        // Made ours while she still waits: she stays invincible until the fight. Her own start step does it: no call.
        // Her event here: not then either.
        Table t;
        FakeGuest g;
        make(g, 2, 1, {wait}, 1);
        Publish(t, Theirs(kQueen, kGohma));
        t.Receive(kQueen, State({{kCctMoveKey.id, 2}}));
        run(t, g, 5);
        Member event = Ours(kQueen, kGohma);
        Publish(t, event);
        run(t, g, done);
        g.Put<std::int32_t>(kBsa + start::kBrainVerb, 8);
        run(t, g, done);
        event.runs_own = true;
        g.Put<std::int32_t>(kBsa + start::kBrainVerb, 12);
        Publish(t, event);
        run(t, g, done);
        CHECK(g.start_calls == 0);
        CHECK(g.Names(kLife) == 1);
        g.Waiting(kQueen, kLife, kBsa, 12, {}, 0);
        Publish(t, Ours(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.start_calls == 0);
    }
    {
        // A second name (her down's start) is not lost with ours: we wait until ours is alone.
        Table t;
        FakeGuest g;
        make(g, 0, 12, {wait, KeyId("ChanceTimeDownStart")}, 0);
        Publish(t, Theirs(kQueen, kGohma));
        Publish(t, Ours(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.start_calls == 0);
        g.Waiting(kQueen, kLife, kBsa, 12, {wait}, 0);
        run(t, g, done);
        CHECK(g.Names(kLife) == 0);
        CHECK(g.start_calls == 1);
    }
    {
        // Another name alone is the game's own; a game that takes no call is given up; hers from the start (solo) and
        // another boss: never touched.
        Table other;
        FakeGuest g;
        make(g, 0, 12, {KeyId("ChanceTimeDownStart")}, 0);
        Publish(other, Theirs(kQueen, kGohma));
        Publish(other, Ours(kQueen, kGohma));
        run(other, g, done);
        CHECK(g.start_calls == 0);
        Table refused;
        FakeGuest r;
        r.start_refused = true;
        make(r, 0, 12, {wait}, 0);
        Publish(refused, Theirs(kQueen, kGohma));
        Publish(refused, Ours(kQueen, kGohma));
        run(refused, r, 10 * done);
        CHECK(r.start_calls == static_cast<int>(kStartTries));
        Table solo;
        FakeGuest s;
        make(s, 0, 12, {wait}, 1);
        Publish(solo, Ours(kQueen, kGohma));
        run(solo, s, done);
        CHECK(s.start_calls == 0);
        Table king;
        FakeGuest k;
        make(k, 0, 12, {wait}, 1);
        Publish(king, Theirs(kQueen, kKing));
        Publish(king, Ours(kQueen, kKing));
        run(king, k, done);
        CHECK(k.start_calls == 0);
    }
}

TEST_CASE("boss-prebattle-0153: a session that ends while Gohma is a copy in her fight leaves her hittable") {
    constexpr char kGohma[] = "Enemy_DungeonBoss_Gohma";
    constexpr std::uint64_t kQueen = 0x6000000;
    constexpr std::uint64_t kLife = 0x7200000;
    constexpr std::uint64_t kBsa = 0x7100000;
    const std::uint32_t wait = KeyId("PreBattle");
    const int done = 2 * static_cast<int>(kCctRetryFrames) + 20;
    const auto run = [](Table& t, FakeGuest& g, int frames) {
        for (int i = 0; i < frames; ++i) {
            (void)Frame(t, g);
        }
    };
    Table t;
    FakeGuest g;
    g.Cct(kQueen, 0x7000000, 1);
    g.Bsa(kQueen, kBsa);
    g.Name(kQueen, 0x7300000, kGohma);
    g.Waiting(kQueen, kLife, kBsa, 12, {wait}, 0x81);
    Publish(t, Theirs(kQueen, kGohma));
    t.Receive(kQueen, State({{kCctMoveKey.id, 1}}));
    run(t, g, 30);
    REQUIRE(g.start_calls == 0);
    SUBCASE("we leave, or the host quits") {
        t.EndSession();
        t.Publish({});
        t.Publish({});  // (more than one round with nothing listed)
        run(t, g, done);
        CHECK(g.Names(kLife) == 0);
        CHECK(g.Reasons(kLife) == 0x80);
        CHECK(g.start_calls == 2);
        // Done: a later hold of the game's own is left alone.
        g.Waiting(kQueen, kLife, kBsa, 12, {wait}, 1);
        run(t, g, done);
        CHECK(g.start_calls == 2);
    }
    SUBCASE("she still waits then: her own start step's, not ours") {
        g.Waiting(kQueen, kLife, kBsa, 1, {wait}, 1);
        t.EndSession();
        t.Publish({});
        run(t, g, done);
        CHECK(g.start_calls == 0);
        CHECK(g.Names(kLife) == 1);
    }
    SUBCASE("her body goes, or a load: no call on it") {
        t.EndSession();
        t.Publish({});
        t.KeepAlone([](std::uint64_t, std::string_view) { return false; });
        run(t, g, done);
        CHECK(g.start_calls == 0);
    }
    SUBCASE("a load with no session to walk the actors: another body, or none, at her address") {
        t.EndSession();
        t.Publish({});
        g.Name(kQueen, 0x7300000, "Enemy_DungeonBoss_Gohma_Egg");
        run(t, g, done);
        CHECK(g.start_calls == 0);
        CHECK(g.Names(kLife) == 1);
        g.Name(kQueen, 0x7300000, kGohma);  // (forgotten: a new body of hers there is not ours to change)
        run(t, g, done);
        CHECK(g.start_calls == 0);
    }
    SUBCASE("a new session lists her before the calls: its copy") {
        t.EndSession();
        t.Publish({});
        Publish(t, Theirs(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.start_calls == 0);
    }
    SUBCASE("a new session lists her as ours at once, before the calls: still made (review of f41fc4005)") {
        t.EndSession();
        t.Publish({});
        Publish(t, Ours(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.Names(kLife) == 0);
        CHECK(g.Reasons(kLife) == 0x80);
        CHECK(g.start_calls == 2);
    }
    SUBCASE("a new session lists her as ours between the two calls: the second is still made") {
        t.EndSession();
        t.Publish({});
        run(t, g, static_cast<int>(kCopyBackFrames) + 5);
        REQUIRE(g.start_calls == 1);
        Publish(t, Ours(kQueen, kGohma));
        run(t, g, done);
        CHECK(g.Reasons(kLife) == 0x80);
        CHECK(g.start_calls == 2);
    }
    SUBCASE("no longer listed with the session still on (another room): nothing kept") {
        t.Publish({});
        run(t, g, done);
        CHECK(g.start_calls == 0);
    }
}

TEST_CASE("boss-prebattle-0153: the event orders of NEXT2-340 and NEXT2-343: a hit refused before counts after") {
    // Both logs: the guest's copy says "invincible 1+0" through the fight, her owner's 0+0. 340: she is handed over on
    // the ceiling as she lays eggs ('Spawn'). 343: the session ends with her in 'CeilingMove', then we host again and hit.
    constexpr char kGohma[] = "Enemy_DungeonBoss_Gohma";
    constexpr std::uint64_t kQueen = 0x6000000;
    constexpr std::uint64_t kBsa = 0x7100000;
    constexpr std::uint64_t kLife = 0x7200000;
    const int done = 2 * static_cast<int>(kCctRetryFrames) + 20;
    Table t;
    FakeGuest g;
    int life = 21;
    const auto hit = [&] { life -= g.Names(kLife) == 0 ? 1 : 0; };  // (the game's damage step: none while a name is there)
    const auto run = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            (void)Frame(t, g);
        }
    };
    const auto copy = [&](std::uint32_t cct, std::int32_t brain) {
        g.Cct(kQueen, 0x7000000, cct);
        g.Bsa(kQueen, kBsa);
        g.Name(kQueen, 0x7300000, kGohma);
        g.Waiting(kQueen, kLife, kBsa, 1, {KeyId("PreBattle")}, 1);
        Publish(t, Theirs(kQueen, kGohma));
        run(30);
        g.Put<std::int32_t>(kBsa + start::kBrainVerb, brain);  // (into the fight by her owner's verb)
        t.Receive(kQueen, State({{kCctMoveKey.id, static_cast<std::int32_t>(cct)}}));
        run(30);
        hit();
        CHECK(life == 21);
    };
    SUBCASE("340: a new owner") {
        copy(2, 15);
        Publish(t, Ours(kQueen, kGohma));
    }
    SUBCASE("343: the session ends, then a new one") {
        copy(2, 15);
        t.EndSession();
        t.Publish({});
        run(done);
        Publish(t, Ours(kQueen, kGohma));
    }
    run(done);
    hit();
    CHECK(life == 20);
}

TEST_CASE("fix-gohma-retry-freeze-0152: a body that waits for its fight takes no old owner's move state") {
    // gohma-4313-dieretry1 A22288-22588: both died; our game loaded first, its new Gohma was player 2's copy while
    // their old fight still ran, then ours: the old fight's rows went into the new boss asleep on the ceiling.
    Table t;
    FakeGuest g;
    King(g, 0, false);
    Publish(t, Theirs());
    t.Receive(kDodongo, State({C(2), R(1), S(0)}));
    (void)Frame(t, g);
    (void)Frame(t, g);
    t.SetWaiting({kDodongo});
    Publish(t, Ours());
    (void)Frame(t, g);
    CHECK(g.sets.empty());
    CHECK(g.S32(kBoard, 2) == 0);
    CHECK(t.GetCounts().handed == 0);
    CHECK(t.OwnerBoard(kDodongo) == State({C(0), R(0), S(0)}));  // our own, as read: what our copies get
    // The server's hand-over state after the news (A22525): the same fight's, left out too.
    t.Receive(kDodongo, State({C(3), R(1), S(0)}));
    Publish(t, Ours());
    (void)Frame(t, g);
    CHECK(g.sets.empty());
    CHECK(g.S32(kBoard, 2) == 0);
    CHECK(t.OwnerBoard(kDodongo) == State({C(0), R(0), S(0)}));
    // Its fight begins: nothing of the old one goes in afterwards.
    t.SetWaiting({});
    Publish(t, Ours());
    (void)Frame(t, g);
    CHECK(g.sets.empty());
    CHECK(g.S32(kBoard, 2) == 0);
    // A boss in its fight made ours takes its old owner's state, as before.
    Table u;
    FakeGuest h;
    King(h, 0, false);
    Publish(u, Theirs());
    u.Receive(kDodongo, State({C(2), R(1), S(0)}));
    (void)Frame(u, h);
    (void)Frame(u, h);
    Publish(u, Ours());
    (void)Frame(u, h);
    CHECK(h.S32(kBoard, 2) == 2);
}

TEST_CASE("bossvar: ForceVar holds our boss's next attack for its frames through the game's setter, else says why") {
    constexpr std::uint64_t kBoss = 0x1100000, kBoard = 0x2100000;
    constexpr char kName[] = "Enemy_DungeonBoss_Morpha";
    constexpr char kNext[] = "Enemy_DungeonBoss_Morpha_NextTentacleAttack";
    constexpr char kNow[] = "Enemy_DungeonBoss_Morpha_NowTentacleAttack";
    FakeGuest g;
    g.Blackboard(kBoss, kBoard, {{kNext, 0}, {kNow, 0}}, {});
    Table t;
    t.Publish(std::vector<Member>{{kBoss, Role::owner, 1, kName, false}});
    Frame(t, g);
    t.TakeNotes();
    CHECK(TestVarProblem(kName, kNext, 2).empty());
    CHECK_FALSE(TestVarProblem(kName, "NoSuchKey", 2).empty());
    CHECK_FALSE(TestVarProblem(kName, "Enemy_DungeonBoss_Morpha_IsHalfPhase", 2).empty());
    CHECK_FALSE(t.ForceVar("Enemy_DungeonBoss_Koume", kNext, 2, 3).empty());
    CHECK(t.ForceVar(kName, kNext, 2, 3).empty());
    Frame(t, g);
    CHECK(g.S32(kBoard, 0) == 2);
    CHECK(g.sets == std::vector<std::string>{kNext});
    for (int i = 0; i < 5; ++i) Frame(t, g);
    CHECK(g.sets.size() == 1);  // it already reads 2: not written again
    std::string said;
    for (const auto& n : t.TakeNotes()) said += n + "\n";
    CHECK(said.find("written, held 3 frames: reads 2") != std::string::npos);
    CHECK(said.find("hold ended after 3 frames: reads 2") != std::string::npos);
    // A copy is its owner's: refused.
    t.Publish(std::vector<Member>{{kBoss, Role::copy, 2, kName, false}});
    CHECK_FALSE(t.ForceVar(kName, kNext, 2, 3).empty());
}

// twinrova-blast-twice: the store of fused Twinrova's guard as the game runs it: a player's own blast on her guard
// stores its type and amount, her post-sensor AI asks for the damage while she falls and takes the ask back once hit,
// her damage extension makes a hit of the store at each Life step while asked.
namespace {
constexpr char kTwin[] = "Enemy_DungeonBoss_Twinrova";
struct TwinFight {
    FakeGuest g;
    Table t;
    int made = 0;  // hits by nobody this game made of its store
    explicit TwinFight(bool ours) {
        g.Blackboard(kDodongo, kBoard, {{"Twinrova_PrevElement", 0}, {"Twinrova_GuardBreakDamageType", 0}},
                     {{"Twinrova_IsTargetUnderField", 0}, {"Twinrova_IsGuardBreakDamageRequest", 0}});
        Publish(t, ours ? Ours(kDodongo, kTwin) : Theirs(kDodongo, kTwin));
        (void)Frame(t, g);
    }
    void Store() { g.SetS32(kBoard, 1, 12); }
    // One fall: `replay` when the other game's hit lands here (frame of the fall; -1: none).
    void Fall(int replay) {
        for (int frame = 0; frame < 6; ++frame) {
            if (frame == 1) {
                g.SetBool(kBoard, 1, true);  // event 68 begins
            }
            (void)Frame(t, g);  // the frame's start
            bool hit = frame == replay;
            if (g.Bool(kBoard, 1) && g.S32(kBoard, 1) != 0) {  // the Life step
                ++made;
                hit = true;
            }
            if (hit) {
                g.SetBool(kBoard, 1, false);  // the post-sensor AI
            }
        }
        (void)Frame(t, g);
    }
};
}  // namespace

TEST_CASE("twinrova-blast-twice: a player's stored blast makes one hit, and none at another player's blast") {
    TwinFight f(false);
    f.Store();  // our own blast on our copy: its hit is the one that goes to her owner
    f.Fall(-1);
    CHECK(f.made == 1);
    CHECK(f.g.S32(kBoard, 1) == 0);
    f.Fall(4);  // the owner's blast: its hit comes replayed
    CHECK(f.made == 1);
    f.Store();  // our own again: still counts, once
    f.Fall(-1);
    CHECK(f.made == 2);
}

TEST_CASE("twinrova-blast-twice: the owner's game too, and across a change of owner in the fall") {
    TwinFight f(true);
    f.Store();
    f.Fall(-1);
    f.Fall(4);  // a guest's blast
    CHECK(f.made == 1);
    f.Store();
    f.g.SetBool(kBoard, 1, true);
    (void)Frame(f.t, f.g);
    Publish(f.t, Theirs(kDodongo, kTwin));  // hers now while the ask is on
    f.g.SetBool(kBoard, 1, false);
    (void)Frame(f.t, f.g);
    CHECK(f.g.S32(kBoard, 1) == 0);
}

TEST_CASE("twinrova-blast-twice: an ask with nothing stored is taken back, so the next own blast waits for its fall") {
    TwinFight f(false);
    f.Fall(0);  // the owner's blast, its hit here before her AI asks
    CHECK(f.made == 0);
    CHECK_FALSE(f.g.Bool(kBoard, 1));
    f.Store();
    (void)Frame(f.t, f.g);
    CHECK(f.g.S32(kBoard, 1) == 12);  // (kept until it is paid)
    f.Fall(-1);
    CHECK(f.made == 1);
}

TEST_CASE("twinrova-blast-twice: a blast from before the session is gone at the first read") {
    FakeGuest g;
    Table t;
    g.Blackboard(kDodongo, kBoard, {{"Twinrova_PrevElement", 0}, {"Twinrova_GuardBreakDamageType", 12}},
                 {{"Twinrova_IsTargetUnderField", 0}, {"Twinrova_IsGuardBreakDamageRequest", 0}});
    Publish(t, Ours(kDodongo, kTwin));
    (void)Frame(t, g);
    CHECK(g.S32(kBoard, 1) == 0);
}

// fix-ganon-tail-arm-phase-0153 (Ganon's last fight, two players: one broke both arms and stayed in "running wild" until
// the other had broken them too): the second half's arms, eye and sequence are one for everyone.
namespace {
constexpr char kGanon2[] = "Enemy_DungeonBoss_Ganon_SecondHalfBattle";
constexpr std::uint64_t kGanonBody = 0x8100000;
constexpr std::uint64_t kGanonBoard = 0x9100000;
constexpr std::uint32_t kSeqId = KeyId("CurrentSequenceType");
constexpr std::uint32_t kRightId = KeyId("DungeonBossGanon_RightHandWeakPointLife");
constexpr std::uint32_t kLeftId = KeyId("DungeonBossGanon_LeftHandWeakPointLife");
constexpr std::uint32_t kEyeId = KeyId("DungeonBossGanon_ThirdEyeWeakPointLife");
constexpr std::uint32_t kEyeBrokenId = KeyId("DungeonBossGanon_IsBrokenThirdEyeWeakPoint");
constexpr std::uint32_t kTriggerId = KeyId("DungeonBossGaonon_IsDamageTriggerForChanceTime");

// s32: 0 sequence, 1 right, 2 left, 3 eye; bool: 0 eye broken, 1 the down's trigger.
void Ganon2(FakeGuest& g, std::int32_t sequence, std::int32_t right, std::int32_t left, std::int32_t eye, bool broken) {
    g.Blackboard(kGanonBody, kGanonBoard,
                 {{"CurrentSequenceType", sequence},
                  {"DungeonBossGanon_RightHandWeakPointLife", right},
                  {"DungeonBossGanon_LeftHandWeakPointLife", left},
                  {"DungeonBossGanon_ThirdEyeWeakPointLife", eye}},
                 {{"DungeonBossGanon_IsBrokenThirdEyeWeakPoint", broken ? 1 : 0},
                  {"DungeonBossGaonon_IsDamageTriggerForChanceTime", 0}});
}
BrainState Ganon2State(std::int32_t sequence, std::int32_t right, std::int32_t left, std::int32_t eye, bool broken) {
    return State({{kSeqId, sequence}, {kRightId, right}, {kLeftId, left}, {kEyeId, eye},
                  {kEyeBrokenId, broken ? 1 : 0}, {kTriggerId, 0}});
}
}  // namespace

TEST_CASE("fix-ganon-tail-arm-phase-0153: the second half's rows go one way only, on a copy and at a hand-over") {
    const std::vector<Key> keys = KeysOf(kGanon2);
    CHECK(keys.size() == 7);  // (the six and the CCT move state)
    const auto put = [&keys](const BrainState& theirs, const BrainState& ours) {
        std::map<std::uint32_t, std::uint64_t> differ;
        (void)CopyPlan(keys, theirs, ours, differ, 1);
        std::vector<BrainValue> copy = CopyPlan(keys, theirs, ours, differ, 1 + kCopyBackFrames);
        CHECK(copy == Plan(keys, theirs, ours));  // (a player made his owner in the middle: the same rule)
        return copy;
    };
    // The copy is ahead (its own hits; both arms broken, running wild): nothing is put back.
    CHECK(put(Ganon2State(0, 12, 12, 4, false), Ganon2State(0, 5, 0, 4, false)).empty());
    CHECK(put(Ganon2State(0, 12, 12, 4, false), Ganon2State(1, 0, 0, 4, false)).empty());
    CHECK(put(Ganon2State(4, 0, 0, 4, false), Ganon2State(4, 0, 0, 0, true)).empty());
    // The owner is ahead: an arm, then the phase (a late joiner starts at the first one).
    CHECK(put(Ganon2State(0, 12, 0, 4, false), Ganon2State(0, 12, 7, 4, false)) ==
          std::vector<BrainValue>{{kLeftId, 0}});
    CHECK(put(Ganon2State(4, 0, 0, 4, false), Ganon2State(0, 0, 0, 4, false)) == std::vector<BrainValue>{{kSeqId, 4}});
    // The one-shot trigger is never another game's.
    CHECK(put(State({{kTriggerId, 1}}), State({{kTriggerId, 0}})).empty());
    // His first half and every other boss: both ways, as before.
    CHECK(MayPut(MakeKey("Enemy_DungeonBoss_Ganon", "CurrentSequenceType", Kind::s32), 0, 3));
    CHECK(MayPut(KeysOf(kKing)[0], 0, 3));
}

TEST_CASE("fix-ganon-tail-arm-phase-0153: a copy tells which part broke here and not in its owner's game") {
    namespace P = CoopGanonParts;
    const BrainState whole = Ganon2State(0, 12, 12, 4, false);
    CHECK(BrokenHere(kGanon2, whole, Ganon2State(0, 1, 12, 4, false)) == 0);
    CHECK(BrokenHere(kGanon2, whole, Ganon2State(0, 0, 12, 4, false)) == P::kRightHand);
    CHECK(BrokenHere(kGanon2, whole, Ganon2State(1, 0, 0, 4, false)) == (P::kRightHand | P::kLeftHand));
    CHECK(BrokenHere(kGanon2, Ganon2State(0, 0, 12, 4, false), Ganon2State(1, 0, 0, 4, false)) == P::kLeftHand);
    CHECK(BrokenHere(kGanon2, Ganon2State(1, 0, 0, 4, false), Ganon2State(1, 0, 0, 4, false)) == 0);
    CHECK(BrokenHere(kGanon2, Ganon2State(3, 12, 12, 4, false), Ganon2State(4, 0, 0, 0, true)) == 0);  // (not there yet)
    CHECK(BrokenHere(kGanon2, Ganon2State(4, 0, 0, 4, false), Ganon2State(4, 0, 0, 0, true)) == P::kThirdEye);
    CHECK(BrokenHere("Enemy_DungeonBoss_Ganon", whole, Ganon2State(0, 0, 12, 4, false)) == 0);
    CHECK(BrokenHere(kGanon2, State({}), Ganon2State(0, 0, 0, 4, false)) == 0);  // (an owner that sends none)

    // Through the table: said while it is so, not once the owner's game has it broken.
    Table t;
    FakeGuest g;
    Ganon2(g, 0, 12, 12, 4, false);
    Publish(t, Theirs(kGanonBody, kGanon2));
    t.Receive(kGanonBody, whole);
    Frames(t, g, 2);
    CHECK(t.Broken().empty());
    g.SetS32(kGanonBoard, 1, 0);  // (our player's last hit on it)
    Frames(t, g, 2 * kCopyBackFrames);
    const std::vector<std::pair<std::uint64_t, std::uint32_t>> want{{kGanonBody, P::kRightHand}};
    CHECK(t.Broken() == want);
    CHECK(g.S32(kGanonBoard, 1) == 0);  // (never made whole again)
    CHECK_FALSE(t.TakeBroken(kGanonBody, P::kLeftHand, 2));  // (not ours)
    t.Receive(kGanonBody, Ganon2State(0, 0, 12, 4, false));
    Frames(t, g, 2);
    CHECK(t.Broken().empty());
}

TEST_CASE("fix-ganon-tail-arm-phase-0153: the owner's game breaks the part another player broke, once and in its phase") {
    namespace P = CoopGanonParts;
    Table t;
    FakeGuest g;
    Ganon2(g, 0, 12, 9, 4, false);
    Publish(t, Ours(kGanonBody, kGanon2));
    CHECK_FALSE(t.TakeBroken(kGanonBody, P::kRightHand, 2));  // (nothing read yet)
    Frames(t, g, 2);
    CHECK_FALSE(t.TakeBroken(kGanonBody, P::kThirdEye, 2));  // (the arm phase)
    CHECK_FALSE(t.TakeBroken(kGanonBody, 1u << 4, 2));       // (his tail: none of these)
    CHECK(t.TakeBroken(kGanonBody, P::kRightHand, 2));
    Frames(t, g, 2);
    CHECK(g.S32(kGanonBoard, 1) == 0);
    CHECK(g.S32(kGanonBoard, 2) == 9);
    CHECK_FALSE(t.TakeBroken(kGanonBody, P::kRightHand, 2));  // (broken already)
    // The eye, in its phase: as the game's own damage code leaves it.
    g.SetS32(kGanonBoard, 0, 4);
    Frames(t, g, 2);
    CHECK_FALSE(t.TakeBroken(kGanonBody, P::kLeftHand, 2));
    CHECK(t.TakeBroken(kGanonBody, P::kThirdEye, 2));
    Frames(t, g, 2);
    CHECK(g.S32(kGanonBoard, 3) == 0);
    CHECK(g.Bool(kGanonBoard, 0));
    CHECK(g.Bool(kGanonBoard, 1));
}

TEST_CASE("fix-ganon-tail-arm-phase-0153: a broken part's hit record names that part, and no other hit does") {
    namespace P = CoopGanonParts;
    for (const std::uint32_t part : P::kParts) {
        CHECK(P::ClaimOf(kGanon2, P::Claim(part)) == part);
        CHECK(P::ClaimOf("Enemy_DungeonBoss_Ganon", P::Claim(part)) == 0);
    }
    CHECK(P::ClaimOf(kGanon2, CoopHitReplay::kHitTemplate) == 0);
    CoopHitReplay::Record real = P::Claim(P::kLeftHand);
    real[CoopHitReplay::kRecPlace] ^= 1u;  // (a hit has its own place)
    CHECK(P::ClaimOf(kGanon2, real) == 0);
}

TEST_CASE("fix-ganon-tail-arm-phase-0153: the line for a Ganon that makes no attack comes every 10 s, only then") {
    CoopGanonParts::IdleWatch w;
    CHECK_FALSE(w.Walk(true, false, 1'000));
    CHECK_FALSE(w.Walk(true, false, 10'999));
    CHECK(w.Walk(true, false, 11'000) == std::optional<std::uint64_t>(10'000));
    CHECK_FALSE(w.Walk(true, false, 11'100));
    CHECK(w.Walk(true, false, 21'000) == std::optional<std::uint64_t>(20'000));
    CHECK_FALSE(w.Walk(true, true, 22'000));
    CHECK_FALSE(w.Walk(true, false, 31'000));
    CHECK_FALSE(w.Walk(false, false, 40'000));
    CHECK_FALSE(w.Walk(true, false, 60'000));
}

// Review of round 1: a 0 read before the game has set the lives is no broken arm, in neither direction.
TEST_CASE("fix-ganon-tail-arm-phase-0153 r2: a fresh copy that reads 0 claims nothing") {
    Table t;
    FakeGuest g;
    Ganon2(g, 0, 0, 0, 0, false);
    Publish(t, Theirs(kGanonBody, kGanon2));
    t.Receive(kGanonBody, Ganon2State(0, 12, 12, 4, false));
    Frames(t, g, 2 * kCopyBackFrames);
    CHECK(t.Broken().empty());
    // Its own Enter fills them; from then on a break is one.
    g.SetS32(kGanonBoard, 1, 12);
    g.SetS32(kGanonBoard, 2, 12);
    Frames(t, g, 2);
    CHECK(t.Broken().empty());
    g.SetS32(kGanonBoard, 2, 0);
    Frames(t, g, 2);
    const std::vector<std::pair<std::uint64_t, std::uint32_t>> want{{kGanonBody, CoopGanonParts::kLeftHand}};
    CHECK(t.Broken() == want);
}

TEST_CASE("fix-ganon-tail-arm-phase-0153 r2: a fresh owner that reads 0 sends none of it, so nobody loses an arm") {
    const auto of = [](const Table& t, std::uint32_t key) -> std::optional<std::int32_t> {
        const std::optional<BrainState> out = t.OwnerBoard(kGanonBody);
        if (!out) return std::nullopt;
        for (const BrainValue& v : out->values) {
            if (v.key == key) return v.value;
        }
        return std::nullopt;
    };
    Table owner;
    FakeGuest og;
    Ganon2(og, 0, 0, 0, 0, false);
    Publish(owner, Ours(kGanonBody, kGanon2));
    Frames(owner, og, 2);
    CHECK(of(owner, kSeqId) == std::optional<std::int32_t>(0));
    CHECK_FALSE(of(owner, kRightId));
    CHECK_FALSE(of(owner, kLeftId));
    CHECK_FALSE(of(owner, kEyeId));
    // A whole copy takes what he sends: nothing lost, nothing claimed.
    Table copy;
    FakeGuest cg;
    Ganon2(cg, 0, 12, 12, 4, false);
    Publish(copy, Theirs(kGanonBody, kGanon2));
    copy.Receive(kGanonBody, *owner.OwnerBoard(kGanonBody));
    Frames(copy, cg, 2 * kCopyBackFrames);
    CHECK(cg.S32(kGanonBoard, 1) == 12);
    CHECK(cg.S32(kGanonBoard, 2) == 12);
    CHECK(copy.Broken().empty());
    // After the owner's Enter: whole; then his own player breaks one: sent as it is.
    og.SetS32(kGanonBoard, 1, 12);
    og.SetS32(kGanonBoard, 2, 12);
    Frames(owner, og, 2);
    CHECK(of(owner, kRightId) == std::optional<std::int32_t>(12));
    og.SetS32(kGanonBoard, 1, 0);
    Frames(owner, og, 2);
    CHECK(of(owner, kRightId) == std::optional<std::int32_t>(0));
}

TEST_CASE("fix-ganon-tail-arm-phase-0153 r2: a late joiner has the arm that is really broken, also after its own Enter") {
    Table t;
    FakeGuest g;
    Ganon2(g, 0, 0, 0, 0, false);
    Publish(t, Theirs(kGanonBody, kGanon2));
    t.Receive(kGanonBody, Ganon2State(0, 12, 0, 4, false));
    Frames(t, g, 2 * kCopyBackFrames);
    g.SetS32(kGanonBoard, 1, 12);  // (its Enter, after the owner's values came)
    g.SetS32(kGanonBoard, 2, 12);
    Frames(t, g, 2 * kCopyBackFrames);
    CHECK(g.S32(kGanonBoard, 1) == 12);
    CHECK(g.S32(kGanonBoard, 2) == 0);
    CHECK(t.Broken().empty());
    // Made his owner, and Enter runs only then: it stays broken, and is sent so in every frame.
    Publish(t, Ours(kGanonBody, kGanon2));
    Frames(t, g, 2);
    g.SetS32(kGanonBoard, 2, 12);
    for (int i = 0; i < 4; ++i) {
        (void)Frame(t, g);
        const std::optional<BrainState> out = t.OwnerBoard(kGanonBody);
        REQUIRE(out);
        for (const BrainValue& v : out->values) {
            if (v.key == kLeftId) {
                CHECK(v.value == 0);
            }
        }
    }
    CHECK(g.S32(kGanonBoard, 2) == 0);
    CHECK(g.S32(kGanonBoard, 1) == 12);
}

TEST_CASE("ganon raid: a broken part made whole again is whole in every game, and can be broken again") {
    namespace P = CoopGanonParts;
    Table owner, copy;
    FakeGuest g, h;
    Ganon2(g, 4, 0, 0, 9, false);
    Ganon2(h, 4, 0, 0, 9, false);
    Publish(owner, Ours(kGanonBody, kGanon2));
    Publish(copy, Theirs(kGanonBody, kGanon2));
    const auto both = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            (void)Frame(owner, g);
            if (const auto out = owner.OwnerBoard(kGanonBody)) copy.Receive(kGanonBody, FromKeyed(ToKeyed(*out)));
            (void)Frame(copy, h);
            CHECK(copy.Broken().empty());  // (its old 0 is no new break)
        }
    };
    both(4);
    CHECK_FALSE(owner.Heal(kGanonBody, P::kThirdEye, 100));  // (not broken)
    for (int round = 0; round < 2; ++round) {
        CAPTURE(round);
        REQUIRE(owner.TakeBroken(kGanonBody, P::kThirdEye, 2));
        both(2 * kCopyBackFrames);
        CHECK(h.S32(kGanonBoard, 3) == 0);
        CHECK(h.Bool(kGanonBoard, 0));
        CHECK_FALSE(owner.Heal(kGanonBody, P::kLeftHand, 100));  // (not its phase)
        CHECK_FALSE(copy.Heal(kGanonBody, P::kThirdEye, 100));   // (not ours)
        REQUIRE(owner.Heal(kGanonBody, P::kThirdEye, 100));
        both(2 * kCopyBackFrames);
        CHECK(g.S32(kGanonBoard, 3) == 9);
        CHECK_FALSE(g.Bool(kGanonBoard, 0));
        CHECK(h.S32(kGanonBoard, 3) == 9);
        CHECK_FALSE(h.Bool(kGanonBoard, 0));
    }
    // The copy breaks it now: said, as the first time.
    h.SetS32(kGanonBoard, 3, 0);
    h.SetBool(kGanonBoard, 0, true);
    (void)Frame(copy, h);
    const std::vector<std::pair<std::uint64_t, std::uint32_t>> want{{kGanonBody, P::kThirdEye}};
    CHECK(copy.Broken() == want);
}

// Raid: an owner and two copies, each with its own player's hits taken off by its own game.
namespace {
struct Arms3 {
    Table t[3];
    FakeGuest g[3];
    int games = 3;  // (1: the two copies are not there yet)
    explicit Arms3(bool late = false) : games(late ? 1 : 3) {
        for (int i = 0; i < 3; ++i) {
            const std::int32_t life = late && i > 0 ? 0 : 12;
            Ganon2(g[i], 0, life, life, 4, false);
            Publish(t[i], i == 0 ? Ours(kGanonBody, kGanon2) : Theirs(kGanonBody, kGanon2));
        }
    }
    int broke = 0;
    void Run(int frames) {
        for (int f = 0; f < frames; ++f) {
            (void)Frame(t[0], g[0]);
            const auto out = t[0].OwnerBoard(kGanonBody);
            for (int i = 1; i < games; ++i) {
                if (out) t[i].Receive(kGanonBody, FromKeyed(ToKeyed(*out)));
                (void)Frame(t[i], g[i]);
                for (const auto& c : t[i].TakeArmCuts()) {
                    broke += t[0].TakeCut(c.actor, c.cut, static_cast<std::uint8_t>(i + 1)) == Table::CutTaken::broke;
                }
            }
        }
    }
    void Hit(int game, std::uint64_t slot, std::int32_t life) {  // (the game stops at 0)
        g[game].SetS32(kGanonBoard, slot, std::max(g[game].S32(kGanonBoard, slot) - life, 0));
    }
    void All(std::uint64_t slot, std::int32_t want) {
        for (auto& one : g) CHECK(one.S32(kGanonBoard, slot) == want);
    }
};
constexpr int kSettle = 2 * static_cast<int>(kCopyBackFrames) + 4;
}  // namespace

TEST_CASE("ganon raid: everybody's hits on an arm count together, and the arms have more life in a group") {
    namespace P = CoopGanonParts;
    Arms3 a;
    a.Run(3);
    CHECK_FALSE(a.t[1].RaiseArms(kGanonBody, 200));  // (not ours)
    CHECK_FALSE(a.t[0].RaiseArms(kGanonBody, 100));  // (alone: the game's own)
    REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
    a.Run(kSettle);
    CHECK_FALSE(a.t[0].RaiseArms(kGanonBody, 200));  // (once)
    a.All(1, 24);
    a.All(2, 24);
    for (const Table& t : a.t) {  // (the notices and the last stage's downs read it in every game)
        CHECK(t.OwnValue(kGanonBody, "DungeonBossGanon_LeftHandWeakPointLife") == 24);
    }
    // All three in the same frame on his right arm, then the two copies again before the first came back.
    a.Hit(0, 1, 2);
    a.Hit(1, 1, 3);
    a.Hit(2, 1, 4);
    a.Run(1);
    a.Hit(1, 1, 3);
    a.Hit(2, 1, 4);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 24 - 2 - 3 - 4 - 3 - 4);
    a.All(2, 24);
    CHECK(a.broke == 0);
    a.Hit(1, 1, 8);
    a.Run(kSettle);
    a.All(1, 0);
    a.All(2, 24);
    CHECK(a.broke == 1);
}

// NEXT2-483: raised while his intro still ran; as it ended the arm phase's Enter wrote 12 into both arms in every game.
// The copies sent that as 12 damage for each arm, and both arms broke with nobody near him.
TEST_CASE("ganon raid: the arm phase's own fill after the raise is no hit, and the arms keep their life") {
    Arms3 a;
    a.Run(3);
    REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
    a.Run(kSettle);
    const auto enter = [&a](int game) {
        a.g[game].SetS32(kGanonBoard, 1, 12);
        a.g[game].SetS32(kGanonBoard, 2, 12);
    };
    SUBCASE("in every game in one frame") {
        for (int i = 0; i < 3; ++i) enter(i);
    }
    SUBCASE("his owner's first") {
        enter(0);
        a.Run(20);
        enter(1);
        enter(2);
    }
    SUBCASE("the copies' first") {
        enter(1);
        enter(2);
        a.Run(20);
        enter(0);
    }
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 24);
    a.All(2, 24);
    CHECK(a.broke == 0);
    // Hits count from there, also one that takes both arms to just the game's own life.
    a.Hit(1, 1, 4);
    a.Hit(0, 2, 2);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 20);
    a.All(2, 22);
    a.Hit(1, 1, 8);
    a.Hit(1, 2, 10);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 12);
    a.All(2, 12);
    a.Hit(2, 1, 12);
    a.Run(kSettle);
    a.All(1, 0);
    a.All(2, 12);
    CHECK(a.broke == 1);
}

TEST_CASE("ganon raid: a hit on one arm is a hit, also before the arm phase's own fill was seen") {
    Arms3 a;
    a.Run(3);
    REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
    a.Run(kSettle);
    a.Hit(1, 2, 12);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 24);
    a.All(2, 12);
}

TEST_CASE("ganon raid: the arm phase's own fill in the game just made his owner takes nothing from the hits before") {
    Arms3 a;
    a.Run(3);
    REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
    a.Run(kSettle);
    a.Hit(0, 1, 6);
    a.Hit(0, 2, 16);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 18);
    a.All(2, 8);
    Publish(a.t[1], Ours(kGanonBody, kGanon2));
    for (int i = 0; i < 4; ++i) (void)Frame(a.t[1], a.g[1]);
    a.g[1].SetS32(kGanonBoard, 1, 12);
    a.g[1].SetS32(kGanonBoard, 2, 12);
    for (int i = 0; i < kSettle; ++i) (void)Frame(a.t[1], a.g[1]);
    CHECK(a.g[1].S32(kGanonBoard, 1) == 18);
    CHECK(a.g[1].S32(kGanonBoard, 2) == 8);
}

// Late joiners: their bodies read 0 before the arm phase's own start, and the owner's arm may stand at just its 12.
TEST_CASE("ganon raid: the arm phase's own fill in a game that came late is no hit, whatever the arms had") {
    for (const std::int32_t left : {24, 12, 5}) {
        for (const bool made_owner : {false, true}) {
            CAPTURE(left);
            CAPTURE(made_owner);
            Arms3 a(true);
            a.Run(3);
            REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
            a.Run(kSettle);
            if (left != 24) a.Hit(0, 2, 24 - left);
            a.games = 3;
            a.Run(kSettle + static_cast<int>(kArmFollowFrames));
            a.All(1, 24);
            a.All(2, left);
            if (made_owner) {
                Publish(a.t[1], Ours(kGanonBody, kGanon2));
                for (int i = 0; i < 4; ++i) (void)Frame(a.t[1], a.g[1]);
            }
            for (int i = 1; i < 3; ++i) {
                a.g[i].SetS32(kGanonBoard, 1, 12);
                a.g[i].SetS32(kGanonBoard, 2, 12);
            }
            if (made_owner) {
                for (int i = 0; i < kSettle; ++i) (void)Frame(a.t[1], a.g[1]);
                CHECK(a.g[1].S32(kGanonBoard, 1) == 24);
                CHECK(a.g[1].S32(kGanonBoard, 2) == left);
                continue;
            }
            a.Run(kSettle + static_cast<int>(kArmFollowFrames));
            a.All(1, 24);
            a.All(2, left);
            CHECK(a.broke == 0);
            a.Hit(1, 1, 4);  // (a hit counts from there)
            a.Run(kSettle + static_cast<int>(kArmFollowFrames));
            a.All(1, 20);
            a.All(2, left);
        }
    }
}

TEST_CASE("ganon raid: without more life the arm phase's own fill is the game's") {
    Arms3 a;
    a.Run(3);
    a.Hit(0, 1, 3);
    a.Hit(0, 2, 3);
    (void)Frame(a.t[0], a.g[0]);
    a.g[0].SetS32(kGanonBoard, 1, 12);
    a.g[0].SetS32(kGanonBoard, 2, 12);
    for (int i = 0; i < kSettle; ++i) (void)Frame(a.t[0], a.g[0]);
    CHECK(a.g[0].S32(kGanonBoard, 1) == 12);
    CHECK(a.g[0].S32(kGanonBoard, 2) == 12);
}

TEST_CASE("ganon raid: without more life the hits count together too") {
    Arms3 a;
    a.Run(3);
    a.Hit(1, 2, 5);
    a.Hit(2, 2, 5);
    a.Run(kSettle);
    CHECK(a.g[0].S32(kGanonBoard, 2) == 2);
    a.Hit(0, 2, 2);
    a.Run(kSettle);
    a.All(2, 0);
}

TEST_CASE("ganon raid: Multiplayer fights off: a hit on an arm is its own game's, only the broken arm is everyone's") {
    namespace P = CoopGanonParts;
    Arms3 a;
    for (auto& t : a.t) t.SetArmsTogether(false);
    a.Run(3);
    a.Hit(1, 2, 5);
    a.Hit(0, 2, 2);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    CHECK(a.g[0].S32(kGanonBoard, 2) == 10);
    CHECK(a.g[1].S32(kGanonBoard, 2) == 7);  // (not undone by his owner's 10)
    CHECK(a.g[2].S32(kGanonBoard, 2) == 10);  // (his owner's life falls everywhere, as before: Way::falls)
    CHECK(a.broke == 0);
    CHECK(a.t[0].TakeCut(kGanonBody, {P::kLeftHand, 5, 0}, 2) == Table::CutTaken::no);
    a.Hit(1, 2, 7);
    (void)Frame(a.t[1], a.g[1]);
    const auto broken = a.t[1].Broken();
    REQUIRE(broken.size() == 1);
    CHECK((broken[0].second & P::kLeftHand) != 0);
}

TEST_CASE("ganon raid: a broken arm heals partway in every game, and a game made his owner goes on from it") {
    namespace P = CoopGanonParts;
    Arms3 a;
    a.Run(3);
    REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
    a.Run(kSettle);
    for (int round = 0; round < 2; ++round) {
        CAPTURE(round);
        a.Hit(1, 2, 24);
        a.Run(kSettle);
        a.All(2, 0);
        REQUIRE(a.t[0].Heal(kGanonBody, P::kLeftHand, 50));
        a.Run(kSettle);
        a.All(2, 12);
        a.All(1, 24);
    }
    // A hit from before a healing takes nothing.
    CHECK(a.t[0].TakeCut(kGanonBody, {P::kLeftHand, 5, 1}, 2) == Table::CutTaken::no);
    // Broken again, then another game becomes his owner: its healing reaches the others too.
    a.Hit(2, 2, 12);
    a.Run(kSettle);
    a.All(2, 0);
    Publish(a.t[1], Ours(kGanonBody, kGanon2));
    for (int i = 0; i < 4; ++i) (void)Frame(a.t[1], a.g[1]);
    CHECK_FALSE(a.t[1].RaiseArms(kGanonBody, 200));  // (the old owner did)
    REQUIRE(a.t[1].Heal(kGanonBody, P::kLeftHand, 50));
    for (int i = 0; i < kSettle; ++i) {
        (void)Frame(a.t[1], a.g[1]);
        if (const auto out = a.t[1].OwnerBoard(kGanonBody)) a.t[2].Receive(kGanonBody, FromKeyed(ToKeyed(*out)));
        (void)Frame(a.t[2], a.g[2]);
    }
    CHECK(a.g[1].S32(kGanonBoard, 2) == 12);
    CHECK(a.g[2].S32(kGanonBoard, 2) == 12);
}

TEST_CASE("ganon raid: the second arm broken just as the first one heals: both are broken") {
    namespace P = CoopGanonParts;
    Arms3 a;
    a.Run(3);
    REQUIRE(a.t[0].RaiseArms(kGanonBody, 200));
    a.Run(kSettle);
    a.Hit(0, 2, 24);
    a.Run(kSettle);
    SUBCASE("in his owner's game, before the life is in") {
        REQUIRE(a.t[0].Heal(kGanonBody, P::kLeftHand, 50));
        a.Hit(0, 1, 24);
    }
    SUBCASE("in another player's game, which had not seen it heal") {
        REQUIRE(a.t[0].Heal(kGanonBody, P::kLeftHand, 50));
        (void)Frame(a.t[0], a.g[0]);
        (void)Frame(a.t[0], a.g[0]);
        CHECK(a.g[0].S32(kGanonBoard, 2) == 12);
        a.Hit(2, 1, 24);
    }
    a.Run(kSettle);
    CHECK(a.g[0].S32(kGanonBoard, 1) == 0);
    CHECK(a.g[0].S32(kGanonBoard, 2) == 0);
    a.Run(kSettle + static_cast<int>(kArmFollowFrames));
    a.All(1, 0);
    a.All(2, 0);
}

TEST_CASE("fix-ganon-tail-arm-phase-0153 r2: a retry starts with whole arms in every game") {
    // A copy left in the last fight's eye phase while its owner's body is a new one.
    Table t;
    FakeGuest g;
    Ganon2(g, 0, 12, 12, 4, false);
    Publish(t, Theirs(kGanonBody, kGanon2));
    t.Receive(kGanonBody, Ganon2State(4, 0, 0, 0, true));
    Frames(t, g, 2 * kCopyBackFrames);
    CHECK(g.S32(kGanonBoard, 0) == 4);
    CHECK(g.Bool(kGanonBoard, 0));
    // Values that cross at a hand-over: nothing goes back for a moment of them.
    t.Receive(kGanonBody, Ganon2State(0, 12, 12, 4, false));
    Frames(t, g, kAnewFrames / 2);
    CHECK(g.S32(kGanonBoard, 0) == 4);
    t.Receive(kGanonBody, Ganon2State(4, 0, 0, 0, true));
    Frames(t, g, 2);
    // The new fight: it lasts, so ours follows, and claims nothing of the old one.
    t.Receive(kGanonBody, Ganon2State(0, 12, 12, 4, false));
    for (std::uint64_t i = 0; i < kAnewFrames + 3 * kCopyBackFrames; ++i) {
        (void)Frame(t, g);
        CHECK(t.Broken().empty());
    }
    CHECK(g.S32(kGanonBoard, 0) == 0);
    CHECK(g.S32(kGanonBoard, 1) == 12);
    CHECK(g.S32(kGanonBoard, 2) == 12);
    CHECK_FALSE(g.Bool(kGanonBoard, 0));
    // ... and is one way again.
    g.SetS32(kGanonBoard, 1, 0);
    Frames(t, g, 2 * kCopyBackFrames);
    CHECK(g.S32(kGanonBoard, 1) == 0);
    const std::vector<std::pair<std::uint64_t, std::uint32_t>> want{{kGanonBody, CoopGanonParts::kRightHand}};
    CHECK(t.Broken() == want);

    // A body made anew at the same address: another blackboard, nothing remembered.
    PartsMemory m;
    StepParts(m, true, 0x10, Ganon2State(0, 12, 12, 4, false), BrainState{}, 1);
    CHECK(m.whole == (CoopGanonParts::kLeftHand | CoopGanonParts::kRightHand));
    m.known = CoopGanonParts::kLeftHand;
    StepParts(m, true, 0x20, Ganon2State(0, 0, 0, 0, false), BrainState{}, 2);
    CHECK(m.whole == 0);
    CHECK(m.known == 0);
    // The phase begun again on the same body: the same.
    StepParts(m, true, 0x20, Ganon2State(1, 0, 0, 4, false), BrainState{}, 3);
    m.known = CoopGanonParts::kLeftHand;
    StepParts(m, true, 0x20, Ganon2State(0, 0, 0, 4, false), BrainState{}, 4);
    CHECK(m.known == 0);

    // A second half that still waits for its fight takes nothing of the last one.
    Table w;
    FakeGuest wg;
    Ganon2(wg, 0, 12, 12, 4, false);
    w.SetWaiting({kGanonBody});
    Publish(w, Theirs(kGanonBody, kGanon2));
    w.Receive(kGanonBody, Ganon2State(4, 0, 0, 0, true));
    Frames(w, wg, 2 * kCopyBackFrames);
    CHECK(wg.S32(kGanonBoard, 0) == 0);
    CHECK(wg.S32(kGanonBoard, 1) == 12);
}
