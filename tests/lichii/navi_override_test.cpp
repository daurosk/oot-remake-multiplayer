// Tests for design-navi-target phase 3 (lichii/hook/coop_navi_override.h): the Navi manager's attention-type
// override set to Enemy while our lock-on names a player's body, put back after, and never a game-set value touched.
#include <doctest/doctest.h>

#include <cstring>
#include <map>
#include <string>

#include "coop_navi_override.h"

namespace {

using namespace CoopNaviOverride;

// A flat fake of guest memory, byte by byte.
struct OverrideMemory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof(T)];
        std::memcpy(b, &v, sizeof(T));
        for (std::size_t i = 0; i < sizeof(T); ++i) bytes[at + i] = b[i];
    }
    bool Read(std::uint64_t at, void* out, std::size_t n) const {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
};

bool Has(const Override::Out& out, const std::string& text) {
    for (const auto& l : out.log) {
        if (l.find(text) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("navi override: the field is found as the game's getter finds the Navi manager, else none") {
    OverrideMemory m;
    const std::uint64_t main = 0x80000000, got = 0x90000000, system = 0x91000000, list = 0x92000000,
                        array = 0x93000000, manager = 0x94000000;
    const auto read = [&m](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); };
    CHECK(FieldAt(read, main) == 0);  // nothing readable
    m.Put<std::uint64_t>(main + addr::kGameSystemGot, got);
    m.Put<std::uint64_t>(got, system);
    m.Put<std::uint64_t>(system + addr::kComponents, list);
    m.Put<std::int32_t>(list + addr::kComponentCount, 0x23);
    m.Put<std::uint64_t>(list + addr::kComponentArray, array);
    m.Put<std::uint64_t>(array + 0x110, manager);  // component 34
    CHECK(FieldAt(read, main) == manager + 0x1084);
    CHECK(FieldAt(read, 0) == 0);
    m.Put<std::int32_t>(list + addr::kComponentCount, 0x22);  // the getter's count check
    CHECK(FieldAt(read, main) == 0);
    m.Put<std::int32_t>(list + addr::kComponentCount, 0x40);
    m.Put<std::uint64_t>(array + 0x110, 0);  // no manager
    CHECK(FieldAt(read, main) == 0);
    m.Put<std::uint64_t>(array + 0x110, manager);
    m.Put<std::uint64_t>(system + addr::kComponents, 0);  // no list
    CHECK(FieldAt(read, main) == 0);
    m.Put<std::uint64_t>(system + addr::kComponents, list);
    m.Put<std::uint64_t>(got, 0);  // no system yet
    CHECK(FieldAt(read, main) == 0);
}

TEST_CASE("navi override: on while the lock names a player, off when it ends, logged once each") {
    Override o;
    auto out = o.Frame(0, kNone);  // no lock: nothing
    CHECK_FALSE(out.store.has_value());
    CHECK(out.log.empty());
    out = o.Frame(2, kNone);  // lock on P2: store 3
    CHECK(out.store == std::optional<std::uint32_t>{kEnemy});
    CHECK(Has(out, "coop: navi override: Enemy for P2"));
    CHECK(o.Ours());
    out = o.Frame(2, kEnemy);  // it reads our 3: nothing to do
    CHECK_FALSE(out.store.has_value());
    CHECK(out.log.empty());
    out = o.Frame(0, kEnemy);  // let go: 4 back
    CHECK(out.store == std::optional<std::uint32_t>{kNone});
    CHECK(Has(out, "coop: navi override: P2 off (0 game resets in 2 frames)"));
    CHECK_FALSE(o.Ours());
    out = o.Frame(0, kNone);
    CHECK_FALSE(out.store.has_value());
    CHECK(out.log.empty());
}

TEST_CASE("navi override: the game's reset during a lock is stored over once a frame and counted") {
    Override o;
    o.Frame(3, kNone);
    for (int i = 0; i < 5; ++i) {
        const auto out = o.Frame(3, kNone);  // the game reset it to 4 again
        CHECK(out.store == std::optional<std::uint32_t>{kEnemy});
        CHECK(out.log.empty());  // no line per store
        o.Frame(3, kEnemy);
    }
    const auto out = o.Frame(0, kEnemy);
    CHECK(out.store == std::optional<std::uint32_t>{kNone});
    CHECK(Has(out, "P3 off (5 game resets in 11 frames)"));
}

TEST_CASE("navi override: a value the game set itself is never touched") {
    Override o;
    // An event's override (None 0) before our lock: hands off, the whole lock.
    auto out = o.Frame(2, 0);
    CHECK_FALSE(out.store.has_value());
    CHECK_FALSE(o.Ours());
    out = o.Frame(0, 0);
    CHECK_FALSE(out.store.has_value());
    CHECK(out.log.empty());  // never on: no off line
    // Ours, then the game changes it under us: we forget it and write nothing, also at the lock's end.
    o.Frame(2, kNone);
    REQUIRE(o.Ours());
    out = o.Frame(2, 1);
    CHECK_FALSE(out.store.has_value());
    CHECK_FALSE(o.Ours());
    out = o.Frame(0, 1);
    CHECK_FALSE(out.store.has_value());
    // The game's own 3 (not ours) at the lock's end is not put back.
    o.Frame(4, kEnemy);
    out = o.Frame(0, kEnemy);
    CHECK_FALSE(out.store.has_value());
    // Ours, and the game reset it to 4 at the lock's end (a scene change): nothing to write.
    o.Frame(2, kNone);
    out = o.Frame(0, kNone);
    CHECK_FALSE(out.store.has_value());
    CHECK_FALSE(o.Ours());
    // Ours, an event takes it, then lets go (4) while the lock still holds: ours again.
    o.Frame(5, kNone);
    o.Frame(5, 0);
    out = o.Frame(5, kNone);
    CHECK(out.store == std::optional<std::uint32_t>{kEnemy});
    CHECK(o.Ours());
}

TEST_CASE("navi override: the manager unknown stores nothing, the lock moving to another player keeps it on") {
    Override o;
    o.Frame(2, kNone);
    auto out = o.Frame(0, std::nullopt);  // a load: the manager unknown
    CHECK_FALSE(out.store.has_value());
    CHECK(o.Ours());
    out = o.Frame(0, kEnemy);  // known again, still our 3: put back
    CHECK(out.store == std::optional<std::uint32_t>{kNone});
    // P2 -> P3 in one lock (the lock-on moved): no store, an off line for P2 and an on line for P3.
    o.Frame(2, kNone);
    out = o.Frame(3, kEnemy);
    CHECK_FALSE(out.store.has_value());
    CHECK(Has(out, "P2 off"));
    CHECK(Has(out, "Enemy for P3"));
    CHECK(o.Player() == 3);
    out = o.Frame(0, kEnemy);
    CHECK(out.store == std::optional<std::uint32_t>{kNone});
    CHECK(Has(out, "P3 off"));
}

TEST_CASE("navi override: design-form-attack B1: ManagerAt is the getter's walk, FieldAt its override field") {
    OverrideMemory m;
    const std::uint64_t main = 0x80000000, got = 0x90000000, system = 0x91000000, list = 0x92000000,
                        array = 0x93000000, manager = 0x94000000;
    const auto read = [&m](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); };
    CHECK(ManagerAt(read, main) == 0);
    m.Put<std::uint64_t>(main + addr::kGameSystemGot, got);
    m.Put<std::uint64_t>(got, system);
    m.Put<std::uint64_t>(system + addr::kComponents, list);
    m.Put<std::int32_t>(list + addr::kComponentCount, 0x23);
    m.Put<std::uint64_t>(list + addr::kComponentArray, array);
    m.Put<std::uint64_t>(array + 0x110, manager);
    CHECK(ManagerAt(read, main) == manager);
    CHECK(FieldAt(read, main) == manager + addr::kOverride);
    CHECK(addr::kTargetId == 0xa78);
}

TEST_CASE("navi override: design-form-attack B1: the game's own override is logged once per lock") {
    Override o;
    auto out = o.Frame(2, 0);
    CHECK(Has(out, "the field reads 0 (not 3 or 4): the game's own override, hands off"));
    out = o.Frame(2, 1);
    CHECK(out.log.empty());  // once per lock, also when the value changes
    out = o.Frame(0, 1);
    CHECK(out.log.empty());
    out = o.Frame(2, 1);  // a new lock: once again
    CHECK(Has(out, "the field reads 1"));
    CHECK_FALSE(out.store.has_value());
    // A plain lock (field 4) writes no such line.
    Override p;
    out = p.Frame(3, kNone);
    CHECK_FALSE(Has(out, "the field reads"));
}

TEST_CASE("navi override: design-form-attack B3: a Foe copy target gets no override, an earlier one of ours is put back") {
    CHECK(OverridePlayer(2, false) == 2);
    CHECK(OverridePlayer(2, true) == 0);
    CHECK(OverridePlayer(0, true) == 0);
    Override o;
    auto out = o.Frame(OverridePlayer(2, true), kNone);  // ZL on P2's Foe copy: nothing stored, nothing said
    CHECK_FALSE(out.store.has_value());
    CHECK(out.log.empty());
    CHECK_FALSE(o.Ours());
    out = o.Frame(OverridePlayer(2, false), kNone);  // on P2's Link body: Enemy as before
    CHECK(out.store == std::optional<std::uint32_t>{kEnemy});
    out = o.Frame(OverridePlayer(2, true), kEnemy);  // P2 forms, the lock is handed to the Foe: our 3 goes back to 4
    CHECK(out.store == std::optional<std::uint32_t>{kNone});
    CHECK(Has(out, "coop: navi override: P2 off"));
    CHECK_FALSE(o.Ours());
    out = o.Frame(OverridePlayer(2, true), 7u);  // the game's own value is never touched
    CHECK_FALSE(out.store.has_value());
}

TEST_CASE("navi override: design-form-attack B3: the Foe target line is said once per change") {
    FoeTargetLog log;
    CHECK_FALSE(log.Line(2, false, 0x1330, "Enemy_IronKnuckle", kNone).has_value());
    CHECK_FALSE(log.Line(0, true, 0x1330, "Enemy_IronKnuckle", kNone).has_value());
    const auto line = log.Line(2, true, 0x1330, "Enemy_IronKnuckle", kNone);
    REQUIRE(line.has_value());
    CHECK(*line == "coop: navi target: id 0x1330 = P2's foe copy (Enemy_IronKnuckle): no Enemy override, her type and "
                   "hover are the enemy's own (override field 4)");
    CHECK_FALSE(log.Line(2, true, 0x1330, "Enemy_IronKnuckle", kNone).has_value());
    const auto other = log.Line(2, true, 0x1400, "", std::nullopt);  // a new Foe (another kind, remade): said again
    REQUIRE(other.has_value());
    CHECK(other->find("(kind unknown)") != std::string::npos);
    CHECK(other->find("(override field unread)") != std::string::npos);
    CHECK_FALSE(log.Line(2, false, 0x1400, "", kNone).has_value());  // back to Link: quiet, and said again next time
    CHECK(log.Line(2, true, 0x1400, "", kNone).has_value());
}
