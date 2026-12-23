// design-enemy-status-looks P0 (reports/design-enemy-status-looks.md 6, P0a / P0c): the probe that reads a body's bad
// condition (CoopStatus) and its log lines. Read only: the fake counts writes, and none may happen.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <chrono>
#include <thread>
#include <vector>

#include "coop_colors.h"
#include "coop_status.h"
#include "coop_stun_start.h"

namespace {

namespace addr = CoopColors::addr;

class Memory : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t i = 0; i < size; ++i) bytes_[address + i];
    }
    void Unmap(std::uint64_t address, std::size_t size) {
        for (std::uint64_t i = 0; i < size; ++i) bytes_.erase(address + i);
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        ++reads;
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes_.find(address + i);
            if (it == bytes_.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t, const void*, std::size_t) override {
        ++writes;
        return false;
    }
    template <typename T>
    void Put(std::uint64_t address, const T& value) {
        Map(address, sizeof(T));
        const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
        for (std::size_t i = 0; i < sizeof(T); ++i) bytes_[address + i] = p[i];
    }
    int reads = 0;
    int writes = 0;

private:
    std::map<std::uint64_t, std::uint8_t> bytes_;
};

constexpr std::uint64_t kActor = 0x80001000;
constexpr std::uint64_t kTable = 0x80010000;
constexpr std::uint64_t kCond = 0x80020000;
constexpr std::uint64_t kParam = 0x80030000;
constexpr std::uint64_t kModel = 0x80050000;

// A body with a Condition component, its param (enable bits 0x7) and a model (dirty word 0x4004).
void Body(Memory& m, std::uint64_t actor = kActor, std::uint64_t off = 0) {
    m.Put<std::uint64_t>(actor + CoopStatus::kActorComponents, kTable + off);
    m.Put<std::uint64_t>(kTable + off + CoopStatus::kConditionEntry, kCond + off);
    m.Put<std::uint32_t>(kCond + off + CoopStatus::kActive, 0);
    m.Put<std::uint64_t>(kCond + off + CoopStatus::kParam, kParam);
    m.Put<std::uint8_t>(kParam + CoopStatus::kParamEnable, 0x7);
    for (int t = 0; t < CoopStatus::kTypes; ++t) {
        m.Put<float>(kCond + off + CoopStatus::kTimers + 8 * t, 65.0f);
        m.Put<float>(kCond + off + CoopStatus::kTimers + 8 * t + 4, 0.0f);
    }
    static_assert(addr::kActorParts == CoopStatus::kActorComponents);  // one table: the model's and the condition's
    m.Put<std::uint64_t>(kTable + off + addr::kPartsModel, kModel + off);
    m.Put<std::uint32_t>(kModel + off + CoopStatus::kModelDirty, 0x4004);
}
void Set(Memory& m, std::uint32_t active, std::uint64_t off = 0) {
    m.Put<std::uint32_t>(kCond + off + CoopStatus::kActive, active);
}
CoopStatus::Probe::BodyFacts Facts(const char* name = "Enemy_Wolfos", const char* side = "owner") {
    CoopStatus::Probe::BodyFacts f;
    f.name = name;
    f.side = side;
    f.slot0 = "Wait";
    return f;
}

}  // namespace

TEST_CASE("status P0: Read finds the Condition component at [[actor + 0x270] + 0x1b0] and its active mask") {
    Memory m;
    CHECK_FALSE(CoopStatus::Read(m, kActor));  // nothing mapped: no table
    m.Put<std::uint64_t>(kActor + CoopStatus::kActorComponents, 0);
    CHECK_FALSE(CoopStatus::Read(m, kActor));  // table 0
    m.Put<std::uint64_t>(kActor + CoopStatus::kActorComponents, kTable);
    m.Put<std::uint64_t>(kTable + CoopStatus::kConditionEntry, 0);
    CHECK_FALSE(CoopStatus::Read(m, kActor));  // no component
    CHECK_FALSE(CoopStatus::ComponentOf(m, kActor));
    m.Put<std::uint64_t>(kTable + CoopStatus::kConditionEntry, kCond);
    CHECK_FALSE(CoopStatus::Read(m, kActor));  // its active word unreadable
    CHECK(CoopStatus::ComponentOf(m, kActor) == kCond);
    m.Put<std::uint32_t>(kCond + CoopStatus::kActive, 0);
    REQUIRE(CoopStatus::Read(m, kActor));
    CHECK(CoopStatus::Read(m, kActor)->active == 0);
    for (int type = 0; type < CoopStatus::kTypes; ++type) {  // each kind
        Set(m, 1u << type);
        CHECK(CoopStatus::Read(m, kActor)->active == (1u << type));
    }
    CHECK_FALSE(CoopStatus::Read(m, 0));
    CHECK(m.writes == 0);
}

TEST_CASE("status P0: the kind table both ways (only Frozen = 1 proven), and the log word") {
    CHECK(CoopStatus::KindOf(1) == CoopStatus::Kind::frozen);
    CHECK(CoopStatus::TypeOf(CoopStatus::Kind::frozen) == 1);
    for (const auto& t : CoopStatus::kTable) {
        if (!CoopStatus::Mapped(t)) continue;   // (Burning before its proof: design-rogue-item-upgrades-0144 P3)
        CHECK(CoopStatus::TypeOf(CoopStatus::KindOf(t.type)) == t.type);
    }
    CHECK(CoopStatus::KindOf(0) == (CoopCondProofs::kBurningLive ? CoopStatus::Kind::burning : CoopStatus::Kind::none));
    CHECK(CoopStatus::KindOf(5) == CoopStatus::Kind::none);
    CHECK(CoopStatus::TypeOf(CoopStatus::Kind::burning).has_value() == CoopCondProofs::kBurningLive);
    CHECK_FALSE(CoopStatus::TypeOf(CoopStatus::Kind::none));
    CHECK(CoopStatus::Word(1) == "freeze");
    CHECK(CoopStatus::Word(12) == "type 12");
}

TEST_CASE("status P0a: one line when a condition goes on and one when it goes off, once per change") {
    Memory m;
    Body(m);
    CoopStatus::Probe p;
    auto f = Facts();
    f.life = 40;
    f.hit = 0x1234;
    CHECK(p.Note(m, kActor, f).empty());  // none on: nothing
    CHECK(p.Watched() == 0);
    Set(m, 1u << 1);
    auto lines = p.Note(m, kActor, f);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] ==
          "look: freeze actor=Enemy_Wolfos side=owner on type=1 left=65/0 enable=0x7 mask=0x2 slot0='Wait' "
          "dirty=0x4004 life=40 hit=0x1234");
    CHECK(p.Note(m, kActor, f).empty());  // same: once per change
    Set(m, (1u << 1) | (1u << 5));         // a second one on: its own line only
    lines = p.Note(m, kActor, f);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with("look: type 5 actor=Enemy_Wolfos side=owner on type=5 "));
    Set(m, 0);
    lines = p.Note(m, kActor, f);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].starts_with("look: freeze actor=Enemy_Wolfos side=owner off type=1 "));
    CHECK(lines[1].starts_with("look: type 5 actor=Enemy_Wolfos side=owner off type=5 "));
    CHECK(p.Watched() == 0);
    CHECK(m.writes == 0);
}

TEST_CASE("status P0a: tick lines per life drop while on, at most kMaxTicks a look") {
    Memory m;
    Body(m);
    CoopStatus::Probe p;
    auto f = Facts("Enemy_Dodongo", "copy");
    f.life = 100;
    Set(m, 1u << 3);
    CHECK(p.Note(m, kActor, f).size() == 1);
    std::vector<std::string> ticks;
    for (int i = 1; i <= 12; ++i) {
        f.life = 100 - i;
        for (auto& l : p.Note(m, kActor, f)) ticks.push_back(l);
    }
    REQUIRE(ticks.size() == static_cast<std::size_t>(CoopStatus::Probe::kMaxTicks));
    CHECK(ticks[0] == "look: tick actor=Enemy_Dodongo life=100->99 hit=?");
    f.life = 80;  // a heal or no drop: no tick
    Set(m, 0);
    CHECK(p.Note(m, kActor, f).size() == 1);  // off
    Set(m, 1u << 3);                           // a new look: its ticks count again
    CHECK(p.Note(m, kActor, f).size() == 1);
    f.life = 79;
    CHECK(p.Note(m, kActor, f).size() == 1);
}

TEST_CASE("status P0a: no component, a reused address and a scene change") {
    Memory m;
    CoopStatus::Probe p;
    CHECK(p.Note(m, kActor, Facts()).empty());  // unreadable: nothing
    Body(m);
    Set(m, 1u << 1);
    CHECK(p.Note(m, kActor, Facts()).size() == 1);
    CHECK(p.Note(m, kActor, Facts("Enemy_Keese")).size() == 1);  // another actor there: its own on line
    p.Forget();
    CHECK(p.Note(m, kActor, Facts("Enemy_Keese")).size() == 1);
}

TEST_CASE("status P0a: one body noted twice a walk under one name says on once (our form: Link branch + walk)") {
    Memory m;
    Body(m);
    CoopStatus::Probe p;
    auto f = Facts("Enemy_Stalchild");
    f.form = true;
    Set(m, 1u << 1);
    std::vector<std::string> lines;
    for (int walk = 0; walk < 50; ++walk) {
        for (int note = 0; note < 2; ++note) {
            for (auto& l : p.Note(m, kActor, f)) lines.push_back(l);
        }
    }
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with("look: freeze actor=Enemy_Stalchild side=owner form on type=1 "));
    CHECK(p.Lines() == 1);
    // Two names for one address (the old Form_ + walk notes) would erase and re-say on every note.
    auto other = Facts("Form_Enemy_Stalchild");
    CHECK(p.Note(m, kActor, other).size() == 1);
    CHECK(p.Note(m, kActor, f).size() == 1);
    CHECK(m.writes == 0);
}

TEST_CASE("status P0a: at most kMaxLines lines a session") {
    Memory m;
    CoopStatus::Probe p;
    std::size_t lines = 0;
    for (std::uint64_t i = 0; i < 200; ++i) {
        const std::uint64_t actor = kActor + 0x100 * (i + 1);
        Body(m, actor, 0x1000 * (i + 1));
        Set(m, 1u << 1, 0x1000 * (i + 1));
        lines += p.Note(m, actor, Facts()).size();
    }
    CHECK(lines == CoopStatus::Probe::kMaxLines);
    CHECK(p.Lines() == CoopStatus::Probe::kMaxLines);
}

TEST_CASE("status P0c: each player's shown body kind said once with whether it has a Condition component") {
    Memory m;
    Body(m);
    constexpr std::uint64_t kBare = 0x81000000;
    m.Put<std::uint64_t>(kBare + CoopStatus::kActorComponents, 0);
    CoopStatus::Bodies b;
    using B = CoopStatus::Body;
    CHECK(b.Note(m, 2, kActor, B::twin) == "look: bodies: P2 twin cond=yes");
    CHECK_FALSE(b.Note(m, 2, kActor, B::twin));  // unchanged: not even read
    const int reads = m.reads;
    CHECK_FALSE(b.Note(m, 2, kActor, B::twin));
    CHECK(m.reads == reads);
    CHECK(b.Note(m, 2, kBare, B::donor) == "look: bodies: P2 donor cond=no");
    CHECK_FALSE(b.Note(m, 2, kActor, B::twin));  // the swing's swap back: said already
    CHECK_FALSE(b.Note(m, 2, kBare, B::donor));
    CHECK(b.Note(m, 3, kActor, B::foe) == "look: bodies: P3 foe cond=yes");
    CHECK_FALSE(b.Note(m, 3, 0, B::none));
    CHECK(m.writes == 0);
}

// ---------------------------------------------------------------------------------------------------------------
// design-enemy-status-looks P1: the owner's read (ReadStatus, StatusChanged) and the copy side (StatusLooks, 5.2).
namespace {
class RwMemory : public Memory {
public:
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        ++writes;
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) Put<std::uint8_t>(address + i, p[i]);
        return true;
    }
};
std::uint32_t Word32(Memory& m, std::uint64_t at) {
    std::uint32_t v = 0;
    REQUIRE(m.Read(at, &v, sizeof v));
    return v;
}
void Clear(Memory& m, std::uint64_t word) { m.Put<std::uint32_t>(kCond + word, 0); }
// A body whose request words (start +0x158, heal +0x15c) are mapped, as in the game, so the copy side can set them.
void RwBody(Memory& m) {
    Body(m);
    Clear(m, CoopStatus::kStartRequest);
    Clear(m, CoopStatus::kHealRequest);
}
using SL = CoopStatus::StatusLooks;
SL::Want Owner(std::optional<std::uint8_t> kind, std::uint16_t left = 2000) {
    SL::Want w;
    w.actor = kActor;
    w.from = SL::From::owner;
    if (kind) w.status = coop::protocol::StatusLook{*kind, left};
    w.name = "Enemy_Wolfos";
    return w;
}
SL::Want Of(SL::From from) {
    SL::Want w;
    w.actor = kActor;
    w.from = from;
    w.name = "Enemy_Wolfos";
    return w;
}
const SL::Alive kAlive = [](std::uint64_t) { return true; };
namespace sk = coop::protocol::status_kind;
}  // namespace

TEST_CASE("status P1: ReadStatus sends a mapped condition with the frames left as ms, nothing else") {
    RwMemory m;
    RwBody(m);
    CHECK_FALSE(CoopStatus::ReadStatus(m, kActor));  // none on
    Set(m, 0x80);                                     // type 7 (a stun: StunLooks'), not ours
    CHECK_FALSE(CoopStatus::ReadStatus(m, kActor));
    Set(m, 0x82);
    m.Put<float>(kCond + CoopStatus::kTimers + 8 * 1 + 4, 60.0f);  // 60 frames left (60 a second)
    const auto s = CoopStatus::ReadStatus(m, kActor);
    REQUIRE(s);
    CHECK(s->kind == sk::frozen);
    CHECK(s->left_ms == 1000);
    Set(m, 0x8);  // type 3: sleep paralysis (P1's guess)
    REQUIRE(CoopStatus::ReadStatus(m, kActor));
    CHECK(CoopStatus::ReadStatus(m, kActor)->kind == sk::sleep_paralysis);
    CHECK(CoopStatus::KindOf(1) == CoopStatus::Kind::frozen);
    CHECK(CoopStatus::TypeOf(CoopStatus::Kind::sleep_paralysis) == 3);
    CHECK(CoopStatus::TypeOf(CoopStatus::Kind::burning).has_value() == CoopCondProofs::kBurningLive);  // (U5 / COND0)
}

TEST_CASE("status P3 (design-rogue-item-upgrades-0144): Burning 0 syncs only once proven, ElectricShock 2 and stun 6 never (design-rogue-conditions-0144)") {
    using CoopStatus::Kind;
    CHECK(CoopStatus::KindOf(0) == (CoopCondProofs::kBurningLive ? Kind::burning : Kind::none));
    CHECK(CoopStatus::KindOf(2) == Kind::none);
    CHECK(CoopStatus::KindOf(6) == Kind::none);   // (the stun look on copies is StunLooks')
    CHECK(CoopStatus::TypeOf(Kind::burning) == (CoopCondProofs::kBurningLive ? std::optional<int>(0) : std::nullopt));
    CHECK_FALSE(CoopStatus::TypeOf(Kind::shocked));
    CHECK(CoopStatus::KindOf(1) == Kind::frozen);   // (frozen's look stays mapped either way)
    CHECK(CoopStatus::Word(2) == "type 2");
    // A body burning and frozen at once: the lowest mapped type is its look (frozen until Burning is proven).
    RwMemory m;
    RwBody(m);
    Set(m, 0x3);
    const auto s = CoopStatus::ReadStatus(m, kActor);
    REQUIRE(s);
    CHECK(s->kind == static_cast<std::uint8_t>(CoopCondProofs::kBurningLive ? Kind::burning : Kind::frozen));
    Set(m, 0x5);   // burning + type 2: only burning, once proven
    CHECK(CoopStatus::ReadStatus(m, kActor).has_value() == CoopCondProofs::kBurningLive);
    Set(m, 0x44);  // type 2 + stun 6: nothing mapped
    CHECK_FALSE(CoopStatus::ReadStatus(m, kActor));
}

namespace {
constexpr std::uint64_t kOwner = 0x80060000;
constexpr std::uint64_t kParamA = 0x80070000, kParamB = 0x80071000, kParamC = 0x80072000;
// A ConditionParam at 'p' with nothing set (flags 0, values 0, no parent), key 'key'.
void Param(Memory& m, std::uint64_t p, std::uint32_t key) {
    m.Map(p, 0x180);
    m.Put<std::uint32_t>(p + CoopStatus::kOwnKey, key);
}
// 'child' -> 'parent': [child + 0x10] set, [child + 0x18] = a holder whose + 0 is the parent and + 0xc the child's key.
void Link(Memory& m, std::uint64_t child, std::uint64_t parent, std::uint64_t holder, std::uint32_t key) {
    m.Put<std::uint64_t>(child + CoopStatus::kParentA, 1);
    m.Put<std::uint64_t>(child + CoopStatus::kParentB, holder);
    m.Put<std::uint64_t>(holder, parent);
    m.Put<std::uint32_t>(holder + CoopStatus::kParentKey, key);
}
}  // namespace

TEST_CASE("design-rogue-conditions-0144: the dev switch maps Burning 0 before its proof, and only Burning") {
    using CoopStatus::Kind;
    const bool before = CoopStatus::BurnSynced();
    CHECK(before == CoopCondProofs::kBurningLive);   // (no LICHII_COOP_ROGUE_DEV in the test run)
    CoopStatus::TestBurnSync() = true;
    CHECK(CoopStatus::KindOf(0) == Kind::burning);
    CHECK(CoopStatus::TypeOf(Kind::burning) == 0);
    CHECK(CoopStatus::Word(0) == "burn");
    CHECK(CoopStatus::KindOf(2) == Kind::none);
    CHECK(CoopStatus::KindOf(6) == Kind::none);
    RwMemory m;
    RwBody(m);
    Set(m, 0x3);   // burning + frozen: the lowest mapped type, burning
    const auto s = CoopStatus::ReadStatus(m, kActor);
    REQUIRE(s);
    CHECK(s->kind == static_cast<std::uint8_t>(Kind::burning));
    CoopStatus::TestBurnSync() = false;
    CHECK(CoopStatus::KindOf(0) == (CoopCondProofs::kBurningLive ? Kind::burning : Kind::none));
}

TEST_CASE("design-rogue-conditions-0144: Takes reads the enemy's own ConditionParam, its parents, the root's default") {
    Memory m;
    Body(m);
    CHECK_FALSE(CoopStatus::Takes(m, kActor, 1));   // (no owner word yet: unreadable = do not ask)
    m.Put<std::uint64_t>(kCond + CoopStatus::kParamOwner, kOwner);
    m.Put<std::uint64_t>(kOwner + CoopStatus::kParamOfOwner, kParamA);
    Param(m, kParamA, 7);
    Param(m, kParamB, 8);
    Param(m, kParamC, 9);
    // Root alone, nothing set: the root's own value bytes (the class defaults: Burn on, the rest off).
    m.Put<std::uint8_t>(kParamA + 0x151, 1);
    CHECK(CoopStatus::Takes(m, kActor, 0) == true);
    CHECK(CoopStatus::Takes(m, kActor, 1) == false);
    CHECK(CoopStatus::Takes(m, kActor, 2) == false);
    CHECK(CoopStatus::Takes(m, kActor, 6) == false);
    CHECK_FALSE(CoopStatus::Takes(m, kActor, 3));   // (a type without known bytes: nullopt)
    // Its own value, by its flag.
    m.Put<std::uint8_t>(kParamA + 0x16a, 1);
    m.Put<std::uint8_t>(kParamA + 0x153, 1);
    CHECK(CoopStatus::Takes(m, kActor, 1) == true);
    m.Put<std::uint8_t>(kParamA + 0x153, 0);
    CHECK(CoopStatus::Takes(m, kActor, 1) == false);
    // A parent's value: A (flag unset) -> B (flag set, stun on); B's parent C is not reached.
    Link(m, kParamA, kParamB, 0x80073000, 7);
    m.Put<std::uint8_t>(kParamB + 0x176, 1);
    m.Put<std::uint8_t>(kParamB + 0x158, 1);
    CHECK(CoopStatus::Takes(m, kActor, 6) == true);
    // Two hops: A -> B (flag unset) -> C (burn off, set).
    Link(m, kParamB, kParamC, 0x80074000, 8);
    m.Put<std::uint8_t>(kParamC + 0x167, 1);
    CHECK(CoopStatus::Takes(m, kActor, 0) == false);
    // A broken link (the holder's key is not A's): A is the root, its own value counts.
    m.Put<std::uint32_t>(0x80073000 + CoopStatus::kParentKey, 99);
    CHECK(CoopStatus::Takes(m, kActor, 6) == false);
    CHECK(CoopStatus::Takes(m, kActor, 0) == true);
    // No [p + 0x10]: no link either.
    m.Put<std::uint32_t>(0x80073000 + CoopStatus::kParentKey, 7);
    CHECK(CoopStatus::Takes(m, kActor, 6) == true);
    m.Put<std::uint64_t>(kParamA + CoopStatus::kParentA, 0);
    CHECK(CoopStatus::Takes(m, kActor, 6) == false);
    // A loop (A -> A) stops after kMaxParents: nullopt.
    Link(m, kParamA, kParamA, 0x80075000, 7);
    CHECK_FALSE(CoopStatus::Takes(m, kActor, 2));
    // An unreadable byte: nullopt. Nothing was ever written.
    m.Unmap(kParamA + 0x16d, 1);
    CHECK_FALSE(CoopStatus::Takes(m, kActor, 2));
    CHECK(m.writes == 0);
}

TEST_CASE("status P1: StatusChanged sends a start, an end, another kind and a refresh at once, not the count down") {
    using coop::protocol::StatusLook;
    const std::optional<StatusLook> none;
    CHECK(CoopStatus::StatusChanged(StatusLook{sk::frozen, 1000}, none));
    CHECK(CoopStatus::StatusChanged(none, StatusLook{sk::frozen, 1000}));
    CHECK_FALSE(CoopStatus::StatusChanged(none, none));
    CHECK(CoopStatus::StatusChanged(StatusLook{sk::burning, 1000}, StatusLook{sk::frozen, 1000}));
    CHECK_FALSE(CoopStatus::StatusChanged(StatusLook{sk::frozen, 900}, StatusLook{sk::frozen, 1000}));
    CHECK_FALSE(CoopStatus::StatusChanged(StatusLook{sk::frozen, 1090}, StatusLook{sk::frozen, 1000}));
    CHECK(CoopStatus::StatusChanged(StatusLook{sk::frozen, 1200}, StatusLook{sk::frozen, 1000}));
}

TEST_CASE("status P1: a copy is started with the owner's condition and ended with the game's heal when it ends") {
    RwMemory m;
    RwBody(m);
    SL looks;
    auto lines = looks.Show(m, {Owner(sk::frozen, 300)}, kAlive, 1000);  // join mid-look: 300 ms left
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x2);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "look: freeze actor=Enemy_Wolfos side=copy on left=300 why=sync");
    CHECK(looks.Wears(kActor));
    // The game takes it; five frames on, the request line (U10), and the timer set to the owner's left + the guard.
    Set(m, 0x2);
    std::vector<std::string> all;
    for (int i = 0; i < SL::kTakeFrames; ++i) {
        for (auto& l : looks.Show(m, {Owner(sk::frozen, 300)}, kAlive, 1000 + 33 * i)) all.push_back(l);
    }
    REQUIRE(all.size() == 1);
    CHECK(all[0].starts_with("look: freeze actor=Enemy_Wolfos side=copy req type=1 act1=1 act5=1"));
    float second = 0.0f;
    REQUIRE(m.Read(kCond + CoopStatus::kTimers + 8 + 4, &second, sizeof second));
    CHECK(second == doctest::Approx(800.0f / CoopStatus::kFrameMs));
    // The owner's shown sample has none: the heal request, and forgotten.
    lines = looks.Show(m, {Owner(std::nullopt)}, kAlive, 1300);
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0x2);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "look: freeze actor=Enemy_Wolfos side=copy off left=0 why=sync");
    CHECK_FALSE(looks.Wears(kActor));
}

TEST_CASE("design-rogue-stun-burn-0145 S1: the timers count 60 a second: 240 frames <-> 4000 ms both ways") {
    CHECK(CoopStatus::kFrameMs == doctest::Approx(1000.0f / 60.0f));
    // Owner: a freeze of 240 frames left is sent as 4000 ms.
    RwMemory owner;
    RwBody(owner);
    Set(owner, 0x2);
    owner.Put<float>(kCond + CoopStatus::kTimers + 8 * 1 + 4, 240.0f);
    const auto s = CoopStatus::ReadStatus(owner, kActor);
    REQUIRE(s);
    CHECK(s->left_ms == 4000);
    // Copy: the owner's 4000 ms is written back as frames: (4000 + the 500 ms guard) * 60 / 1000 = 270.
    RwMemory m;
    RwBody(m);
    SL looks;
    looks.Show(m, {Owner(sk::frozen, 4000)}, kAlive, 1000);
    Set(m, 0x2);
    for (int i = 0; i < SL::kTakeFrames; ++i) looks.Show(m, {Owner(sk::frozen, 4000)}, kAlive, 1000 + 16 * i);
    float second = 0.0f;
    REQUIRE(m.Read(kCond + CoopStatus::kTimers + 8 + 4, &second, sizeof second));
    CHECK(second == doctest::Approx(270.0f));
    CHECK(CoopStatus::kGuessLines.size() == 2);   // (the 30-a-second guess is gone)
}

TEST_CASE("status P1: the copy's own condition (our own arrow first) is never ours: no start, no end") {
    RwMemory m;
    RwBody(m);
    Set(m, 0x2);
    SL looks;
    CHECK(looks.Show(m, {Owner(sk::frozen)}, kAlive, 1000).empty());
    CHECK(m.writes == 0);
    CHECK_FALSE(looks.Wears(kActor));
    CHECK(looks.Show(m, {Owner(std::nullopt)}, kAlive, 1100).empty());
    CHECK(m.writes == 0);  // the end of a condition not ours is its own game's
}

TEST_CASE("status P1: hand-over mid-look forgets without an end, a gone body is forgotten unwritten") {
    RwMemory m;
    RwBody(m);
    SL looks;
    looks.Show(m, {Owner(sk::frozen)}, kAlive, 1000);
    Clear(m, CoopStatus::kStartRequest);
    const int before = m.writes;
    const auto lines = looks.Show(m, {Of(SL::From::ours)}, kAlive, 1100);
    CHECK(m.writes == before);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].ends_with("why=handover"));
    CHECK_FALSE(looks.Wears(kActor));
    looks.Show(m, {Owner(sk::frozen)}, kAlive, 1200);
    REQUIRE(looks.Wears(kActor));
    const int before2 = m.writes;
    looks.Show(m, {Owner(sk::frozen)}, [](std::uint64_t) { return false; }, 1300);
    CHECK(m.writes == before2);
    CHECK_FALSE(looks.Wears(kActor));
    looks.Show(m, {Owner(sk::frozen)}, kAlive, 1400);
    REQUIRE(looks.Wears(kActor));
    looks.Show(m, {}, kAlive, 1500);  // no longer listed (the walk forgot it)
    CHECK_FALSE(looks.Wears(kActor));
}

TEST_CASE("status P1: a silent owner's look is ended by the guard 1 s past its until, EndAll ends the rest") {
    RwMemory m;
    RwBody(m);
    SL looks;
    looks.Show(m, {Owner(sk::frozen, 1000)}, kAlive, 1000);  // until = 1000 + 1000 + 500
    CHECK(looks.Show(m, {Of(SL::From::stale)}, kAlive, 3400).empty());
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0);
    const auto lines = looks.Show(m, {Of(SL::From::stale)}, kAlive, 3501);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].ends_with("why=guard"));
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0x2);
    Clear(m, CoopStatus::kHealRequest);
    looks.Show(m, {Owner(sk::frozen)}, kAlive, 4000);
    looks.EndAll(m, kAlive);
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0x2);
    CHECK(looks.Worn().empty());
}

TEST_CASE("status P1: a refresh starts again, a start not taken (or ended by the copy's own timer) is asked again") {
    RwMemory m;
    RwBody(m);
    SL looks;
    looks.Show(m, {Owner(sk::frozen, 1000)}, kAlive, 1000);
    Clear(m, CoopStatus::kStartRequest);
    looks.Show(m, {Owner(sk::frozen, 1050)}, kAlive, 1033);  // under 100 ms more: the count down's jitter
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0);
    const auto lines = looks.Show(m, {Owner(sk::frozen, 2000)}, kAlive, 1066);  // hit again in the owner's game
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x2);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].ends_with("why=refresh"));
    Clear(m, CoopStatus::kStartRequest);
    // Never taken (the active bit stays off): asked again once kTakeFrames frames went by.
    for (int i = 0; i <= SL::kTakeFrames; ++i) looks.Show(m, {Owner(sk::frozen, 2000)}, kAlive, 1100 + i);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x2);
}

TEST_CASE("status P1: another kind from the owner ends ours and starts the new one, an unmapped kind is none") {
    RwMemory m;
    RwBody(m);
    SL looks;
    looks.Show(m, {Owner(sk::frozen)}, kAlive, 1000);
    Clear(m, CoopStatus::kStartRequest);
    looks.Show(m, {Owner(sk::sleep_paralysis)}, kAlive, 1100);
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0x2);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x8);
    REQUIRE(looks.Worn().size() == 1);
    CHECK(looks.Worn()[0].second == CoopStatus::Kind::sleep_paralysis);
    Clear(m, CoopStatus::kHealRequest);
    looks.Show(m, {Owner(sk::light_shock)}, kAlive, 1200);  // no game type for it: as none, ours ends
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0x8);
    CHECK_FALSE(looks.Wears(kActor));
}

// ---------------------------------------------------------------------------------------------------------------
// design-enemy-status-looks P2: each player's shown body wears their condition; a body swapped away gets the end once.
TEST_CASE("status P2: a player's condition goes on their shown body, a swap ends it on the old one and starts the new") {
    RwMemory m;
    constexpr std::uint64_t kOther = 0x80002000;
    constexpr std::uint64_t kOff = 0x4000;
    RwBody(m);
    Body(m, kOther, kOff);
    Clear(m, kOff + CoopStatus::kStartRequest);
    Clear(m, kOff + CoopStatus::kHealRequest);
    CoopStatus::PlayerStatusBoard board;
    board.Set(2, coop::protocol::StatusLook{sk::frozen, 2000});
    CoopStatus::PlayerBodies bodies;
    SL looks;
    auto wants = bodies.Wants({0, 0, kActor, 0}, board);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].from == SL::From::owner);
    CHECK(wants[0].name == "P2");
    looks.Show(m, wants, kAlive, 1000);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x2);
    CHECK(looks.Wears(kActor));
    // Player 3 sent nothing yet: stale, nothing started on their body.
    wants = bodies.Wants({0, 0, kOther, kActor + 0x10}, board);
    REQUIRE(wants.size() == 3);  // P2's old body's end, P2's new body, P3's (stale)
    looks.Show(m, wants, kAlive, 1100);
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0x2);  // the twin left: its ice ends once
    CHECK(Word32(m, kCond + kOff + CoopStatus::kStartRequest) == 0x2);
    CHECK_FALSE(looks.Wears(kActor));
    CHECK(looks.Wears(kOther));
    CHECK_FALSE(looks.Wears(kActor + 0x10));
    // The next frame lists only the new bodies: no second end.
    Clear(m, CoopStatus::kHealRequest);
    looks.Show(m, bodies.Wants({0, 0, kOther, 0}, board), kAlive, 1133);
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0);
}

TEST_CASE("status P2: the boards: an unknown player is stale, ours goes stale when the walk stops seeing our Link") {
    CoopStatus::PlayerStatusBoard board;
    CHECK(board.Get(3).first == SL::From::stale);
    CHECK(board.Get(200).first == SL::From::stale);  // no such player
    board.Set(3, std::nullopt);
    CHECK(board.Get(3).first == SL::From::owner);  // fresh, with none: the copy's end
    CHECK_FALSE(board.Get(3).second);
    CoopStatus::OurStatusBoard ours;
    CHECK_FALSE(ours.Get());  // never set: nothing sent
    ours.Set(coop::protocol::StatusLook{sk::frozen, 500});
    REQUIRE(ours.Get());
    CHECK(ours.Get()->kind == sk::frozen);
}

// The boards' clock, stepped by the test.
struct BoardClock {
    BoardClock() { CoopStatus::BoardClockForTest() = 1'000'000; }
    ~BoardClock() { CoopStatus::BoardClockForTest() = 0; }
    void Pass(std::uint64_t ms) { CoopStatus::BoardClockForTest() += ms; }
};

// design-enemy-status-looks P3: a form's status hit on us starts the game's own condition on our body one frame on,
// only where the hit or the verb started none (no stacking).
TEST_CASE("status P3: a self start waits a frame, is asked once, skipped when already on, said when it cannot") {
    RwMemory m;
    RwBody(m);
    BoardClock clock;   // (on the real clock a loaded PC passed kDropMs between an Ask and its Run)
    CoopStatus::SelfStarts starts;
    starts.Ask(CoopStatus::Kind::frozen, "P2's ice hit");
    clock.Pass(1);
    CHECK(starts.Run(m, kActor).empty());  // not a frame on yet
    CHECK(starts.Pending() == 1);
    clock.Pass(CoopStatus::SelfStarts::kWaitMs);
    auto lines = starts.Run(m, kActor);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("asked") != std::string::npos);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x2);
    CHECK(starts.Pending() == 0);
    CHECK(starts.Run(m, kActor).empty());  // asked once
    // The verb (or the replayed hit) started it already: ours is skipped.
    Clear(m, CoopStatus::kStartRequest);
    Set(m, 0x2);
    starts.Ask(CoopStatus::Kind::frozen, "again");
    clock.Pass(CoopStatus::SelfStarts::kWaitMs);
    lines = starts.Run(m, kActor);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("skipped") != std::string::npos);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0);
    // A kind with no game type (light_shock: never mapped), and no body: said, nothing written.
    starts.Ask(CoopStatus::Kind::light_shock, "spark");
    starts.Ask(CoopStatus::Kind::frozen, "no body");
    clock.Pass(CoopStatus::SelfStarts::kWaitMs);
    lines = starts.Run(m, 0);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].find("no game type yet") != std::string::npos);
    CHECK(lines[1].find("no Condition component") != std::string::npos);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0);
}

TEST_CASE("fix-boss-guest-stun-0152: a stun's condition is asked once of the game, not while on, not on a gone actor") {
    RwMemory m;
    RwBody(m);
    const auto alive = [](std::uint64_t) { return true; };
    CoopStunStart::Starts starts;
    starts.Ask(kActor, CoopStunStart::kBoomerang, "P2", 1000);
    starts.Ask(kActor, CoopStunStart::kBoomerang, "P3", 1010);  // two players' at once: one start
    CHECK(starts.Run(m, 1020, alive).empty());
    CHECK(starts.Run(m, 1060, alive).size() == 1);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 1u << 7);
    Clear(m, CoopStatus::kStartRequest);
    Set(m, 1u << 7);  // on now
    starts.Ask(kActor, CoopStunStart::kBoomerang, "P3", 1100);
    const auto lines = starts.Run(m, 1200, alive);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("on already") != std::string::npos);
    starts.Ask(kActor, CoopStunStart::kHookshot, "P3", 1300);
    CHECK(starts.Run(m, 1400, [](std::uint64_t) { return false; }).empty());
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0);
}

// ---------------------------------------------------------------------------------------------------------------
// design-enemy-status-looks P4: bosses' parts (the refused rule, the per-boss table's guess lines) and Epona (U6).

TEST_CASE("status P4: a start the copy's game never takes is let go after kRefuseTries asks: not worn, no heal") {
    RwMemory m;
    RwBody(m);
    SL looks;
    std::vector<std::string> all;
    int starts = 0;
    for (int i = 0; i < 3 * (SL::kTakeFrames + 1) + 4; ++i) {
        for (auto& l : looks.Show(m, {Owner(sk::frozen, 2000)}, kAlive, 1000 + 33 * i)) all.push_back(l);
        if (Word32(m, kCond + CoopStatus::kStartRequest) != 0) ++starts;
        Clear(m, CoopStatus::kStartRequest);
    }
    CHECK(starts == SL::kRefuseTries);  // three asks, none taken: the third window never taken refuses
    REQUIRE(all.size() == 3);
    CHECK(all[0] == "look: freeze actor=Enemy_Wolfos side=copy on left=2000 why=sync");
    CHECK(all[1].starts_with("look: freeze actor=Enemy_Wolfos side=copy req type=1 act1=0 act5=0"));
    CHECK(all[2] == "look: freeze actor=Enemy_Wolfos side=copy off left=2000 why=refused");
    CHECK_FALSE(looks.Wears(kActor));
    CHECK(looks.Worn().empty());  // a boss copy is not held as frozen for a freeze its game never showed
    // A refresh asks nothing either; the owner's end heals nothing and says nothing (said at the refusal).
    CHECK(looks.Show(m, {Owner(sk::frozen, 4000)}, kAlive, 2000).empty());
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0);
    CHECK(looks.Show(m, {Owner(std::nullopt)}, kAlive, 2100).empty());
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0);
    // The next look asks again (a new hit; the refusal was for that look only).
    const auto lines = looks.Show(m, {Owner(sk::frozen, 2000)}, kAlive, 2200);
    CHECK(Word32(m, kCond + CoopStatus::kStartRequest) == 0x2);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].ends_with("why=sync"));
    CHECK(looks.Wears(kActor));
    // EndAll heals a refused look nothing either.
    for (int i = 0; i < 3 * (SL::kTakeFrames + 1); ++i) looks.Show(m, {Owner(sk::frozen, 2000)}, kAlive, 2300 + i);
    CHECK_FALSE(looks.Wears(kActor));
    looks.EndAll(m, kAlive);
    CHECK(Word32(m, kCond + CoopStatus::kHealRequest) == 0);
}

TEST_CASE("status P4: a look the game took and then ended by its own timer is asked again, never refused") {
    RwMemory m;
    RwBody(m);
    SL looks;
    looks.Show(m, {Owner(sk::frozen, 9000)}, kAlive, 1000);
    Set(m, 0x2);  // taken
    looks.Show(m, {Owner(sk::frozen, 9000)}, kAlive, 1033);
    Set(m, 0);  // its own timer ended it (U7)
    int starts = 0;
    std::vector<std::string> all;
    for (int i = 0; i < 6 * (SL::kTakeFrames + 1); ++i) {
        Clear(m, CoopStatus::kStartRequest);
        for (auto& l : looks.Show(m, {Owner(sk::frozen, 9000)}, kAlive, 1066 + i)) all.push_back(l);
        if (Word32(m, kCond + CoopStatus::kStartRequest) != 0) ++starts;
    }
    CHECK(starts >= 5);
    CHECK(looks.Wears(kActor));
    for (const auto& l : all) CHECK_FALSE(l.ends_with("why=refused"));
}

TEST_CASE("status P4: the per-boss table: one row per (part, kind), parent rows name a parent, kinds are real") {
    std::set<std::pair<std::string_view, CoopStatus::Kind>> rows;
    for (const CoopStatus::BossLook& b : CoopStatus::kBossLooks) {
        CHECK(rows.emplace(b.actor, b.kind).second);
        CHECK(b.actor.starts_with("Enemy_"));
        CHECK_FALSE(b.source.empty());
        if (b.expect == CoopStatus::Expect::parent) {
            CHECK(b.kind == CoopStatus::Kind::none);
            CHECK(b.actor.starts_with(b.parent));
            CHECK(b.actor.size() > b.parent.size());
        } else {
            CHECK(b.kind != CoopStatus::Kind::none);
            CHECK(b.parent.empty());
        }
    }
    // The design's C4b rows: each Twinrova sister off for her own element, Burn off on Volvagia and King Dodongo.
    const auto expect = [](std::string_view actor, CoopStatus::Kind kind) {
        for (const CoopStatus::BossLook& b : CoopStatus::kBossLooks) {
            if (b.actor == actor && b.kind == kind) return std::optional<CoopStatus::Expect>(b.expect);
        }
        return std::optional<CoopStatus::Expect>();
    };
    CHECK(expect("Enemy_DungeonBoss_Koume", CoopStatus::Kind::burning) == CoopStatus::Expect::off);
    CHECK(expect("Enemy_DungeonBoss_Koume", CoopStatus::Kind::frozen) == CoopStatus::Expect::synced);
    CHECK(expect("Enemy_DungeonBoss_Kotake", CoopStatus::Kind::frozen) == CoopStatus::Expect::off);
    CHECK(expect("Enemy_DungeonBoss_Kotake", CoopStatus::Kind::burning) == CoopStatus::Expect::synced);
    CHECK(expect("Enemy_DungeonBoss_Volvagia", CoopStatus::Kind::burning) == CoopStatus::Expect::off);
    CHECK(expect("Enemy_DungeonBoss_Dodongo", CoopStatus::Kind::burning) == CoopStatus::Expect::off);
    CHECK(expect("Enemy_DungeonBoss_BongoBongo_LeftHand", CoopStatus::Kind::frozen) == CoopStatus::Expect::synced);
    CHECK(expect("Enemy_DungeonBoss_BongoBongo_RightHand", CoopStatus::Kind::frozen) == CoopStatus::Expect::synced);
}

TEST_CASE("status P4: each boss part's guess lines once a session, naming the P0 line that confirms them") {
    CoopStatus::BossGuesses g;
    const auto v = g.Seen("Enemy_DungeonBoss_Volvagia");
    REQUIRE(v.size() == 2);
    // (design-rogue-item-upgrades-0144 P3: the burn word names its type once PROOF COND0 maps it)
    CHECK(v[0] == std::string("look guess: Enemy_DungeonBoss_Volvagia burn expected off: she breathes fire and lives in "
                              "lava (confirmed by no 'look: ") +
                      (CoopCondProofs::kBurningLive ? "burn" : "burn|type N") +
                      " actor=Enemy_DungeonBoss_Volvagia side=owner on' line in its fight; overturned by one: its "
                      "copies then show it as any body)");
    CHECK(v[1].starts_with("look guess: Enemy_DungeonBoss_Volvagia freeze synced: an ice arrow (confirmed by the "
                           "owner's 'look: freeze actor=Enemy_DungeonBoss_Volvagia side=owner on ... enable=' line"));
    CHECK(g.Seen("Enemy_DungeonBoss_Volvagia").empty());
    CHECK(g.Seen("Enemy_Wolfos").empty());
    CHECK(g.Seen("").empty());
    const auto arm = g.Seen("Enemy_DungeonBoss_Barinade_Arm");
    REQUIRE(arm.size() == 1);
    CHECK(arm[0].starts_with("look guess: Enemy_DungeonBoss_Barinade_Arm any shown on Enemy_DungeonBoss_Barinade: "));
    std::size_t total = v.size() + arm.size();
    for (const CoopStatus::BossLook& b : CoopStatus::kBossLooks) total += g.Seen(b.actor).size();
    CHECK(total == CoopStatus::kBossLooks.size());  // every row said exactly once
}

TEST_CASE("status P4: Epona (U6): whether a horse copy has a Condition component, once per answer, read only") {
    Memory m;
    CoopStatus::HorseCheck h;
    constexpr std::uint64_t kHorse = 0x80009000;
    CHECK(h.Note(m, 0) == std::nullopt);
    CHECK(h.Note(m, kHorse) == std::optional<std::string>("look: bodies: horse cond=no"));
    CHECK(h.Note(m, kHorse) == std::nullopt);  // same horse: not read again
    const int reads = m.reads;
    CHECK(h.Note(m, kHorse) == std::nullopt);
    CHECK(m.reads == reads);
    Body(m);
    CHECK(h.Note(m, kActor) == std::optional<std::string>("look: bodies: horse cond=yes enable=0x7"));
    CHECK(h.Note(m, kHorse) == std::nullopt);  // cond=no said already
    CHECK(m.writes == 0);
}
