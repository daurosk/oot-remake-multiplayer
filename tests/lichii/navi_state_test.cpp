// Tests for design-navi-target phase 1 (lichii/hook/coop_navi_state.h): our Navi's look state read and sent, the
// others' kept and gone stale, the fairy calls planned, and the glow rule.
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_fairy.h"
#include "coop_navi_state.h"

namespace {

namespace proto = coop::protocol;
using namespace CoopNaviState;

static_assert(States::kStaleMs == CoopFairy::NaviSamples::kStaleMs, "her state goes stale with her place");

// A flat fake of guest memory, byte by byte.
struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof(T)];
        std::memcpy(b, &v, sizeof(T));
        for (std::size_t i = 0; i < sizeof(T); ++i) bytes[at + i] = b[i];
    }
    void Text(std::uint64_t at, std::string_view s) {
        for (std::size_t i = 0; i < s.size(); ++i) bytes[at + i] = static_cast<std::uint8_t>(s[i]);
        bytes[at + s.size()] = 0;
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
    // A name entry at `entry` naming `name` (chars at `chars`).
    void Entry(std::uint64_t entry, std::uint64_t chars, std::string_view name) {
        Put<std::uint64_t>(entry + addr::kEntryName, chars);
        Put<std::int32_t>(entry + addr::kEntrySize, static_cast<std::int32_t>(name.size() + 1));
        Text(chars, name);
    }
};

}  // namespace

TEST_CASE("navi state: her values -> the state sent, a type past the game's enum is None") {
    std::array<std::optional<std::int32_t>, kProps> v{};
    CHECK(FromValues(v) == State{});
    v[kType] = proto::kNaviAttentionEnemy;
    v[kLockingOn] = 1;
    State s = FromValues(v);
    CHECK(s.type == proto::kNaviAttentionEnemy);
    CHECK(s.flags == proto::kNaviLockingOn);
    CHECK(ValueOf(s, kType) == 3);
    CHECK(ValueOf(s, kLockingOn) == 1);
    CHECK(ValueOf(s, kHidden) == 0);
    v[kType] = 5;
    v[kHidden] = 7;
    s = FromValues(v);
    CHECK(s.type == proto::kNaviAttentionNone);
    CHECK(s.flags == (proto::kNaviLockingOn | proto::kNaviHidden));
    v[kType] = -1;
    CHECK(FromValues(v).type == proto::kNaviAttentionNone);
}

TEST_CASE("navi state: FindIndex reads the property names as the game's lookup does (two tables)") {
    Memory m;
    const std::uint64_t xlink = 0x1000, first = 0x2000, second = 0x3000;
    m.Put<std::uint64_t>(xlink + addr::kNames, first);
    m.Put<std::uint64_t>(xlink + addr::kNames2, second);
    // First table: 3 names, the type at index 2 (a longer name sharing its start first).
    m.Put<std::int32_t>(first + addr::kNamesCount, 3);
    m.Put<std::uint64_t>(first + addr::kNamesEntries, 0x2100);
    const std::string longer = std::string(kPropNames[kType]) + "X";
    const std::vector<std::string> names{"Common", longer, std::string(kPropNames[kType])};
    for (std::size_t i = 0; i < names.size(); ++i) {
        m.Put<std::uint64_t>(0x2100 + 8 * i, 0x4000 + 0x100 * i);
        m.Entry(0x4000 + 0x100 * i, 0x4080 + 0x100 * i, names[i]);
    }
    // Second table: 2 names, locking on at its index 1 (= 3 + 1).
    m.Put<std::int32_t>(second + addr::kNames2Count, 2);
    m.Put<std::uint64_t>(second + addr::kNames2Entries, 0x3100);
    m.Put<std::uint64_t>(0x3100, 0x5000);
    m.Entry(0x5000, 0x5080, "Fairy");
    m.Put<std::uint64_t>(0x3108, 0x5100);
    m.Entry(0x5100, 0x5180, kPropNames[kLockingOn]);

    const auto read = [&m](std::uint64_t a, void* out, std::size_t n) { return m.Read(a, out, n); };
    CHECK(FindIndex(read, xlink, kPropNames[kType]) == std::optional<std::int32_t>{2});
    CHECK(FindIndex(read, xlink, kPropNames[kLockingOn]) == std::optional<std::int32_t>{4});
    CHECK_FALSE(FindIndex(read, xlink, kPropNames[kHidden]).has_value());
    CHECK_FALSE(FindIndex(read, 0x9000, kPropNames[kType]).has_value());  // unreadable
    // No first table: the second's indices from 0.
    m.Put<std::uint64_t>(xlink + addr::kNames, 0);
    CHECK(FindIndex(read, xlink, kPropNames[kLockingOn]) == std::optional<std::int32_t>{1});
}

TEST_CASE("navi state: design-form-attack B1: FindIndex takes the entry's size as its BUFFER size, as the game does") {
    Memory m;
    const std::uint64_t xlink = 0x1000, first = 0x2000;
    m.Put<std::uint64_t>(xlink + addr::kNames, first);
    m.Put<std::uint64_t>(xlink + addr::kNames2, 0);
    m.Put<std::int32_t>(first + addr::kNamesCount, 4);
    m.Put<std::uint64_t>(first + addr::kNamesEntries, 0x2100);
    const std::string type(kPropNames[kType]), lock(kPropNames[kLockingOn]), hidden(kPropNames[kHidden]);
    // 0: a longer text starting with the type's name, in a 64-byte buffer: not the type.
    // 1: the type's name + zero + junk in a 64-byte buffer (the game's fixed-size string): the type.
    // 2: the locking-on name in a buffer exactly its length (no room for the zero): not found.
    // 3: the hidden name in a 64-byte buffer: found.
    const auto entry = [&](int i, std::string_view text, std::int32_t size) {
        const std::uint64_t e = 0x4000 + 0x100 * static_cast<std::uint64_t>(i), c = e + 0x80;
        m.Put<std::uint64_t>(0x2100 + 8 * static_cast<std::uint64_t>(i), e);
        m.Put<std::uint64_t>(e + addr::kEntryName, c);
        m.Put<std::int32_t>(e + addr::kEntrySize, size);
        m.Text(c, text);
        for (std::int32_t k = static_cast<std::int32_t>(text.size()) + 1; k < size; ++k) {
            m.bytes[c + static_cast<std::uint64_t>(k)] = 0x5a;  // junk after the zero
        }
    };
    entry(0, type + "XYZ", 64);
    entry(1, type, 64);
    entry(2, lock, static_cast<std::int32_t>(lock.size()));
    entry(3, hidden, 64);
    const auto read = [&m](std::uint64_t a, void* out, std::size_t n) { return m.Read(a, out, n); };
    CHECK(FindIndex(read, xlink, kPropNames[kType]) == std::optional<std::int32_t>{1});
    CHECK_FALSE(FindIndex(read, xlink, kPropNames[kLockingOn]).has_value());
    CHECK(FindIndex(read, xlink, kPropNames[kHidden]) == std::optional<std::int32_t>{3});
    // The table's head for the log: count, entry 0's size and first 16 bytes.
    const std::string head = TableHead(read, xlink);
    CHECK(head.find("first table count 4, entry 0 size 64 text e3 82 a2") == 0);
    CHECK(TableHead(read, 0x9000) == "first table unreadable");
}

TEST_CASE("navi state: design-form-attack B1: NaviTarget reads Navi's own manager target id, names a player's body") {
    Memory m;
    const std::uint64_t main = 0x80000000, got = 0x90000000, system = 0x91000000, list = 0x92000000,
                        array = 0x93000000, manager = 0x94000000;
    namespace no = CoopNaviOverride::addr;
    const std::vector<Body> bodies{{2, 0x100}, {2, 0x101}, {3, 0x200}};
    const auto read = [&m](std::uint64_t a, void* out, std::size_t n) { return m.Read(a, out, n); };
    CHECK_FALSE(NaviTarget(read, main, bodies).manager);  // unreadable -> 0
    CHECK(NaviTargetPlayer(read, main, bodies) == 0);
    m.Put<std::uint64_t>(main + no::kGameSystemGot, got);
    m.Put<std::uint64_t>(got, system);
    m.Put<std::uint64_t>(system + no::kComponents, list);
    m.Put<std::int32_t>(list + no::kComponentCount, 0x23);
    m.Put<std::uint64_t>(list + no::kComponentArray, array);
    m.Put<std::uint64_t>(array + 0x110, manager);
    CHECK(NaviTargetPlayer(read, main, bodies) == 0);  // the manager, but its target id unreadable
    m.Put<std::uint32_t>(manager + 0xa78, 0x101);
    NaviLock t = NaviTarget(read, main, bodies);
    CHECK(t.manager);
    CHECK(t.navi_id == 0x101);
    CHECK(t.player == 2);
    m.Put<std::uint32_t>(manager + 0xa78, 0x200);
    CHECK(NaviTargetPlayer(read, main, bodies) == 3);
    m.Put<std::uint32_t>(manager + 0xa78, 0x999);  // an enemy
    CHECK(NaviTargetPlayer(read, main, bodies) == 0);
    m.Put<std::uint32_t>(manager + 0xa78, kNoLock);
    CHECK(NaviTargetPlayer(read, main, bodies) == 0);
    m.Put<std::uint32_t>(manager + 0xa78, 0x100);
    CHECK(NaviTargetPlayer(read, main, {}) == 0);  // solo / PvP off: no bodies
    CHECK(NaviTargetPlayer(read, 0, bodies) == 0);
}

TEST_CASE("navi state: fix-owner5b-u6: a player is our Navi's target only while ZL holds the lock (LockingOn 1 or ZL)") {
    const NaviLock on_p1{true, 0x318, 1};
    const std::optional<std::int32_t> zero{0}, one{1};
    CHECK(HeldPlayer(on_p1, std::nullopt, false) == 0);  // LockingOn unread (no Navi, a load), no ZL
    CHECK(HeldPlayer(on_p1, zero, false) == 0);          // her own pick, no ZL: she stays by our Link
    CHECK(HeldPlayer(on_p1, one, false) == 1);           // the game's lock is on (ZL let go in Switch targeting)
    // fix-owner5b-u6-4: the ZL press starts the lock before the game sets LockingOn (it does so only with the override on)
    CHECK(HeldPlayer(on_p1, zero, true) == 1);
    CHECK(HeldPlayer(on_p1, std::nullopt, true) == 1);
    CHECK(HeldPlayer(on_p1, one, true) == 1);
    CHECK(HeldSource(zero, true) == HeldBy::zl);
    CHECK(HeldSource(one, true) == HeldBy::locking_on);
    CHECK(HeldSource(std::nullopt, false) == HeldBy::none);
    const NaviLock on_enemy{true, 0x999, 0};
    CHECK(HeldPlayer(on_enemy, one, true) == 0);  // ZL on an enemy: no player
    CHECK(HeldPlayer(on_enemy, zero, true) == 0);
    CHECK(HeldPlayer(NaviLock{}, one, true) == 0);
    CHECK(kPadZl == (1ull << 8));
}

TEST_CASE("navi state: design-form-attack B1: the target line names both ids, once per change, never solo") {
    TargetLog log;
    NaviLock t{true, 0x1a2, 2};
    auto line = log.Line(t, 3, 0xbe);
    REQUIRE(line.has_value());
    CHECK(*line == "coop: navi target: Navi's target id 0x1a2 = P2's body; cursor link id 0xbe");
    CHECK_FALSE(log.Line(t, 3, 0xbe).has_value());  // no change
    CHECK_FALSE(log.Line(t, 4, 0xbe).has_value());  // the body count alone is no change
    line = log.Line(NaviLock{true, 0x77, 0}, 3, kNoLock);
    REQUIRE(line.has_value());
    CHECK(*line == "coop: navi target: Navi's target id 0x77 = no player body (3 bodies); cursor link id none");
    line = log.Line(NaviLock{true, 0x77, 0}, 3, 0x1a2);  // the cursor id changed
    CHECK(line.has_value());
    CHECK_FALSE(log.Line(t, 0, 0xbe).has_value());  // no bodies: nothing
    CHECK_FALSE(log.Line(NaviLock{}, 3, 0xbe).has_value());  // manager unread: nothing
    CHECK(log.Line(t, 3, 0xbe).has_value());  // and said again after
}

TEST_CASE("navi state: Sender sends a change at once, else every 500 ms (33 ms while on a player)") {
    Sender s;
    State none;
    auto m = s.Tick(none, 1000);
    REQUIRE(m.has_value());
    CHECK(m->player_number == 0);
    CHECK(m->type == 0);
    CHECK_FALSE(s.Tick(none, 1100).has_value());
    CHECK_FALSE(s.Tick(none, 1499).has_value());
    CHECK(s.Tick(none, 1500).has_value());
    State locked{proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 0, {}};
    m = s.Tick(locked, 1501);  // a change: at once
    REQUIRE(m.has_value());
    CHECK(m->type == proto::kNaviAttentionEnemy);
    CHECK(m->flags == proto::kNaviLockingOn);
    CHECK_FALSE(s.Tick(locked, 1600).has_value());
    CHECK(s.Tick(none, 1601).has_value());  // let go: at once
    State on_player{proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 4, {0.0f, 1.5f, 0.0f}};
    REQUIRE(s.Tick(on_player, 1700).has_value());
    CHECK_FALSE(s.Tick(on_player, 1720).has_value());
    m = s.Tick(on_player, 1733);
    REQUIRE(m.has_value());
    CHECK(m->target == 4);
    CHECK(m->rel[1] == 1.5f);
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{*m}, bytes) == proto::Error::none);
    s.Reset();
    CHECK(s.Tick(on_player, 1734).has_value());
}

TEST_CASE("navi state: States keeps each player's last, no target once stale, a player never heard not listed") {
    States st;
    proto::NaviState m{2, proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 0, {}};
    CHECK(st.Receive(m, 1000));        // first: changed
    CHECK_FALSE(st.Receive(m, 1100));  // same: not
    auto fresh = st.Fresh(1200);
    REQUIRE(fresh.size() == 1);
    CHECK(fresh[2].type == proto::kNaviAttentionEnemy);
    CHECK(st.TypeOf(2, 1200) == proto::kNaviAttentionEnemy);
    CHECK(st.TypeOf(3, 1200) == 0);
    // Stale: still listed, as no target (her fairy is set back), and TypeOf says None.
    fresh = st.Fresh(1100 + States::kStaleMs);
    REQUIRE(fresh.count(2) == 1);
    CHECK(fresh[2] == State{});
    CHECK(st.TypeOf(2, 1100 + States::kStaleMs) == 0);
    CHECK(st.Receive(m, 1100 + States::kStaleMs + 1));  // back after stale: logged again
    m.player_number = 0;
    CHECK_FALSE(st.Receive(m, 2000));  // not relayed: ignored
    st.Forget(2);
    CHECK(st.Fresh(2000).empty());
}

TEST_CASE("navi state: Applier looks up each property once per fairy, then sets what changed, 2 calls a frame") {
    Applier a;
    const std::vector<Applier::Fairy> live{{2, 0xA000}, {3, 0xB000}};
    std::map<std::uint8_t, State> want;
    want[2] = State{proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 0, {}};
    const Handle good0{5, 1}, good1{6, 3}, good2{7, 1};
    const std::array<Handle, kProps> handles{good0, good1, good2};

    // Frame 1: two lookups for P2; P3 has no state: nothing for it.
    a.Frame(live, want);
    for (int i = 0; i < 2; ++i) {
        auto s = a.Next();
        REQUIRE(s.has_value());
        CHECK(s->kind == Applier::Kind::lookup);
        CHECK(s->number == 2);
        CHECK(s->actor == 0xA000);
        CHECK(s->prop == static_cast<Prop>(i));
        a.Looked(*s, handles[i]);
    }
    CHECK_FALSE(a.Next().has_value());
    // Frame 2: the last lookup, then the type set.
    a.Frame(live, want);
    auto s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->kind == Applier::Kind::lookup);
    CHECK(s->prop == kHidden);
    a.Looked(*s, good2);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->kind == Applier::Kind::set);
    CHECK(s->prop == kType);
    CHECK(s->value == 3);
    CHECK(s->handle.index == 5);
    a.Set(*s);
    CHECK_FALSE(a.Next().has_value());
    // Frame 3: locking on 1, hidden 0 (the first set of each: the fairy's own value is not known).
    a.Frame(live, want);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->prop == kLockingOn);
    CHECK(s->value == 1);
    a.Set(*s);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->prop == kHidden);
    CHECK(s->value == 0);
    a.Set(*s);
    CHECK_FALSE(a.Next().has_value());
    // Nothing changed: no calls.
    a.Frame(live, want);
    CHECK_FALSE(a.Next().has_value());
    // She lets go (or the state went stale): type 0 and lock 0 set, nothing looked up again.
    want[2] = State{};
    a.Frame(live, want);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK((s->kind == Applier::Kind::set && s->prop == kType && s->value == 0));
    a.Set(*s);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK((s->kind == Applier::Kind::set && s->prop == kLockingOn && s->value == 0));
    a.Set(*s);
    CHECK_FALSE(a.Next().has_value());
    // A new fairy actor for P2 (a load): looked up and set again.
    a.Frame({{2, 0xC000}}, want);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->kind == Applier::Kind::lookup);
    CHECK(s->actor == 0xC000);
    // A step for the old actor answered late changes nothing.
    Applier::Step old{Applier::Kind::set, 2, 0xA000, kType, 3, good0};
    a.Set(old);
    CHECK(a.Next()->actor == 0xC000);
}

TEST_CASE("navi state: Applier skips a property the fairy's users do not use, and waits after a failed call") {
    Applier a;
    std::map<std::uint8_t, State> want;
    want[4] = State{proto::kNaviAttentionGimmick, 0, 0, {}};
    a.Frame({{4, 0xD000}}, want);
    auto s = a.Next();
    REQUIRE(s.has_value());
    a.Looked(*s, Handle{-1, 0});  // no such property: never set
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->prop == kLockingOn);
    a.Looked(*s, Handle{3, 0});  // found but used by neither user: the game's setter would do nothing
    a.Frame({{4, 0xD000}}, want);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->prop == kHidden);
    a.Failed(*s);
    CHECK_FALSE(a.Next().has_value());  // this frame: no more for her
    a.Frame({{4, 0xD000}}, want);
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->prop == kHidden);
    a.Looked(*s, Handle{9, 1});
    s = a.Next();
    REQUIRE(s.has_value());
    CHECK(s->kind == Applier::Kind::set);
    CHECK(s->prop == kHidden);  // type and lock are not usable: only hidden is set
    a.Set(*s);
    a.Frame({}, want);  // her fairy gone
    CHECK_FALSE(a.Next().has_value());
}

TEST_CASE("navi state: a fairy's glow steps aside while her player's Navi is on a target") {
    CHECK(FairyGlow(0x102030u, proto::kNaviAttentionNone) == std::optional<std::uint32_t>{0x102030u});
    CHECK_FALSE(FairyGlow(0x102030u, proto::kNaviAttentionEnemy).has_value());
    CHECK_FALSE(FairyGlow(0x102030u, proto::kNaviAttentionGimmick).has_value());
    CHECK_FALSE(FairyGlow(std::nullopt, proto::kNaviAttentionNone).has_value());
    // Our own Navi (OWNER 06:59, Q7): the same rule in a session only; solo the glow is kept whatever she shows.
    CHECK(OwnGlow(0x102030u, false, proto::kNaviAttentionEnemy) == std::optional<std::uint32_t>{0x102030u});
    CHECK(OwnGlow(0x102030u, true, proto::kNaviAttentionNone) == std::optional<std::uint32_t>{0x102030u});
    CHECK_FALSE(OwnGlow(0x102030u, true, proto::kNaviAttentionEnemy).has_value());
    CHECK_FALSE(OwnGlow(0x102030u, true, proto::kNaviAttentionAsEnemyGimmick).has_value());
    CHECK_FALSE(OwnGlow(std::nullopt, true, proto::kNaviAttentionNone).has_value());
}

// design-navi-target phase 2: her target and place.
TEST_CASE("navi state: Sender sends her place on a player at the 33 ms pace, never every frame") {
    Sender s;
    State on{proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 3, {0.0f, 1.0f, 0.0f}};
    REQUIRE(s.Tick(on, 1000).has_value());
    State moved = on;
    moved.rel = {0.5f, 1.2f, 0.0f};  // she flies: not a change of her look
    CHECK_FALSE(s.Tick(moved, 1016).has_value());
    const auto m = s.Tick(moved, 1033);
    REQUIRE(m.has_value());
    CHECK(m->rel[0] == 0.5f);
    State other = moved;
    other.target = 5;  // a new target: at once
    CHECK(s.Tick(other, 1034).has_value());
    CHECK(s.Changed(State{}));
    CHECK_FALSE(s.Changed(State{other.type, other.flags, other.target, {9.0f, 9.0f, 9.0f}}));
}

TEST_CASE("navi state: PlayerOfLock names the player whose body our lock-on holds") {
    const std::vector<Body> bodies{{2, 0x100}, {2, 0x101}, {3, 0x200}};
    CHECK(PlayerOfLock(kNoLock, bodies) == 0);
    CHECK(PlayerOfLock(0x100, bodies) == 2);
    CHECK(PlayerOfLock(0x101, bodies) == 2);  // a parked body (the hand-over moves the lock) is still theirs
    CHECK(PlayerOfLock(0x200, bodies) == 3);
    CHECK(PlayerOfLock(0x999, bodies) == 0);  // an enemy
    CHECK(PlayerOfLock(0x300, {{0, 0x300}, {17, 0x300}}) == 0);  // no player / out of range
    CHECK(PlayerOfLock(0x100, {}) == 0);
}

TEST_CASE("navi state: design-form-attack B3: a formed player's Foe copy id names that player") {
    // PlayerBodies lists LivePvpAimActor first: with a live Foe it IS the Foe (CoopPuppet::FoeBodies::Apply), and
    // the _Pvp body that held the place is among the parked ones (the lock-on switch off for it, row 382).
    const std::vector<Body> bodies{{2, 0x1330 /* Foe copy */}, {2, 0x1330}, {2, 0x100 /* parked Link body */}};
    CHECK(PlayerOfLock(0x1330, bodies) == 2);
    CHECK(PlayerOfLock(0x100, bodies) == 2);
    CHECK(PlayerOfLock(0x999, bodies) == 0);  // a real enemy of the same kind is no player
}

TEST_CASE("navi state: WithTarget measures her place from the target's shown body, else no target") {
    State s{proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 0, {}};
    const std::array<float, 3> navi{10.0f, 3.0f, -4.0f};
    const std::array<float, 3> body{9.0f, 1.0f, -4.5f};
    State t = WithTarget(s, 2, navi, body);
    CHECK(t.target == 2);
    CHECK(t.rel == std::array<float, 3>{1.0f, 2.0f, 0.5f});
    CHECK(t.type == s.type);
    CHECK(t.flags == s.flags);
    // No lock, no Navi place, no body shown: no target, zero rel (the codec refuses a rel with target 0).
    CHECK(WithTarget(s, 0, navi, body).target == 0);
    CHECK(WithTarget(s, 2, std::nullopt, body) == s);
    CHECK(WithTarget(s, 2, navi, std::nullopt) == s);
    CHECK(WithTarget(s, 17, navi, body) == s);
    // A body parked 500 m away (a wrong place) or a non-finite read: no target.
    CHECK(WithTarget(s, 2, navi, std::array<float, 3>{10.0f, -497.0f, -4.0f}) == s);
    CHECK(WithTarget(s, 2, std::array<float, 3>{std::nanf(""), 0.0f, 0.0f}, body) == s);
    // The bound itself is kept (the codec allows |rel| <= 50).
    CHECK(WithTarget(s, 2, std::array<float, 3>{59.0f, 1.0f, -4.5f}, body).target == 2);
    State old = s;
    old.target = 4;
    old.rel = {1.0f, 1.0f, 1.0f};
    CHECK(WithTarget(old, 0, navi, body) == s);  // let go: target and rel cleared
    // What it makes encodes.
    Sender sender;
    const auto m = sender.Tick(t, 1000);
    REQUIRE(m.has_value());
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{*m}, bytes) == proto::Error::none);
}

TEST_CASE("navi state: Place puts her over the target as shown here: us, another player, not here, stale") {
    const std::array<float, 3> ours{1.0f, 0.0f, 1.0f};
    const std::array<float, 3> p3{20.0f, 5.0f, 20.0f};
    const ShownPlace shown = [&](std::uint8_t n) -> std::optional<std::array<float, 3>> {
        if (n == 3) return p3;
        return std::nullopt;
    };
    State s{proto::kNaviAttentionEnemy, proto::kNaviLockingOn, 2, {0.0f, 1.8f, 0.2f}};
    // P4's Navi on P2 = us: over our own Link, wherever our Link is now.
    CHECK(Place(s, 4, 2, ours, shown) == std::optional<std::array<float, 3>>{{1.0f, 1.8f, 1.2f}});
    CHECK(Place(s, 4, 2, std::array<float, 3>{5.0f, 2.0f, 0.0f}, shown) ==
          std::optional<std::array<float, 3>>{{5.0f, 3.8f, 0.2f}});
    CHECK_FALSE(Place(s, 4, 2, std::nullopt, shown).has_value());  // our place not read
    // On P3, another player: over our copy of P3 as drawn.
    s.target = 3;
    CHECK(Place(s, 4, 2, ours, shown) == std::optional<std::array<float, 3>>{{20.0f, 6.8f, 20.2f}});
    // On P5, whose body is not shown here (another scene, hidden, gone): her NAVI_SAMPLE place.
    s.target = 5;
    CHECK_FALSE(Place(s, 4, 2, ours, shown).has_value());
    CHECK_FALSE(Place(s, 4, 2, ours, {}).has_value());
    // No target, a stale state (Fresh gives no target), a target naming the sender: nothing.
    CHECK_FALSE(Place(State{}, 4, 2, ours, shown).has_value());
    s.target = 4;
    CHECK_FALSE(Place(s, 4, 2, ours, shown).has_value());
    States states;
    proto::NaviState m;
    m.player_number = 4;
    m.type = proto::kNaviAttentionEnemy;
    m.target = 2;
    m.rel = {0.0f, 1.8f, 0.2f};
    states.Receive(m, 1000);
    CHECK(Place(states.Fresh(1100).at(4), 4, 2, ours, shown).has_value());
    CHECK_FALSE(Place(states.Fresh(1000 + States::kStaleMs).at(4), 4, 2, ours, shown).has_value());
}

TEST_CASE("navi state: design-row481 P2-1, the 'navi own:' line once a second on a player or an enemy") {
    OwnLog log;
    NaviLock t;
    t.manager = true;
    t.navi_id = 77;
    t.player = 3;
    const std::array<float, 3> navi{10.5f, 2.4f, 5.0f}, hover{10.0f, 1.2f, 5.0f}, body{10.0f, 0.0f, 5.0f};
    auto line = log.Line(1000, t, navi, hover, body);
    REQUIRE(line.has_value());
    CHECK(line->find("navi own: on P3 (id 77): off target (0.50 1.20 0.00; 0.50 m aside)") != std::string::npos);
    CHECK(line->find("off body (0.50 2.40 0.00; 0.50 m aside)") != std::string::npos);
    CHECK_FALSE(log.Line(1500, t, navi, hover, body).has_value());  // once a second
    // An enemy lock: the same line, no body part.
    t.player = 0;
    line = log.Line(2000, t, navi, hover, std::nullopt);
    REQUIRE(line.has_value());
    CHECK(line->find("on an enemy/object (id 77): off target") != std::string::npos);
    CHECK(line->find("off body") == std::string::npos);
    // A player whose body is not shown here: said so.
    t.player = 3;
    line = log.Line(3000, t, navi, hover, std::nullopt);
    REQUIRE(line.has_value());
    CHECK(line->find("off body (no shown body)") != std::string::npos);
    // No target, no manager, nothing read: nothing said.
    t.navi_id = kNoLock;
    CHECK_FALSE(log.Line(5000, t, navi, hover, body).has_value());
    t.navi_id = 77;
    CHECK_FALSE(log.Line(5000, t, std::nullopt, hover, body).has_value());
    CHECK_FALSE(log.Line(5000, t, navi, std::nullopt, body).has_value());
    t.manager = false;
    CHECK_FALSE(log.Line(5000, t, navi, hover, body).has_value());
}

TEST_CASE("navi state: fix-form-player-lockon-0144, the form's hold player is held when her own pick names no player") {
    const NaviLock none{true, kNoLock, 0}, on_p2{true, 0x318, 2}, on_p3{true, 0x418, 3}, on_enemy{true, 0x999, 0};
    const std::optional<std::int32_t> zero{0}, one{1};
    // no hold player (as Link, solo, the hold off): exactly HeldPlayer
    CHECK(HeldPlayerOrHold(none, zero, false, 0) == 0);
    CHECK(HeldPlayerOrHold(on_p2, zero, false, 0) == 0);  // fix-owner5b-u6: her own pick with no ZL stays held back
    CHECK(HeldPlayerOrHold(on_p2, zero, true, 0) == 2);
    // a hold player (published only while the form's ZL hold is on): held though her pick is none or an enemy
    CHECK(HeldPlayerOrHold(none, zero, false, 2) == 2);
    CHECK(HeldPlayerOrHold(none, std::nullopt, false, 2) == 2);
    CHECK(HeldPlayerOrHold(on_enemy, zero, true, 2) == 2);
    CHECK(HeldPlayerOrHold(on_p2, zero, false, 2) == 2);  // her pick is the same player
    // her own pick of a player wins when it is held
    CHECK(HeldPlayerOrHold(on_p3, zero, true, 2) == 3);
    CHECK(HeldPlayerOrHold(on_p3, one, false, 2) == 3);
    // her pick of another player not held: no player (never the hold over her own pick)
    CHECK(HeldPlayerOrHold(on_p3, zero, false, 2) == 0);
    // a live lock on an enemy (LockingOn 1, her pick no player's body): the game's lock wins, never the hold
    CHECK(HeldPlayerOrHold(on_enemy, one, true, 2) == 0);
    CHECK(HeldPlayerOrHold(on_enemy, one, false, 2) == 0);
    // LockingOn 1 with her pick on the hold player: that player (HeldPlayer)
    CHECK(HeldPlayerOrHold(on_p2, one, true, 2) == 2);
}
