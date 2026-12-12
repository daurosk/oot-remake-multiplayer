// design-enemy-status-looks P0 (reports/design-enemy-status-looks.md 6, P0a / P0c): the probe that reads a body's bad
// condition (CoopStatus) and its log lines. Read only: the fake counts writes, and none may happen.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop_colors.h"
#include "coop_status.h"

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
        CHECK(CoopStatus::TypeOf(CoopStatus::KindOf(t.type)) == t.type);
    }
    CHECK(CoopStatus::KindOf(0) == CoopStatus::Kind::none);
    CHECK(CoopStatus::KindOf(5) == CoopStatus::Kind::none);
    CHECK_FALSE(CoopStatus::TypeOf(CoopStatus::Kind::burning));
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
