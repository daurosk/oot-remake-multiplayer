// Tests for design-fix-494 option C (lichii/hook/coop_navi_pos.h): while the game computes Navi's fly-to point for a
// slot that holds another player's body, the slot's affiliation byte reads Enemy (1); Player (3) is put back after.
// Our own Link, other targets, an empty snapshot and unreadable slots are never touched. fix-owner5c-u4 round 3: a slot
// on a parked body reads our Link's root (and Player) during the call, both put back after.
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>

#include "coop_navi_pos.h"

namespace {

using namespace CoopNaviPos;

// A flat fake of guest memory, byte by byte; `locked` addresses refuse writes.
struct PosMemory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    std::set<std::uint64_t> locked;
    int writes = 0;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof(T)];
        std::memcpy(b, &v, sizeof(T));
        for (std::size_t i = 0; i < sizeof(T); ++i) bytes[at + i] = b[i];
    }
    std::uint8_t Byte(std::uint64_t at) const { return bytes.at(at); }
    bool Read(std::uint64_t at, void* out, std::size_t n) const {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t at, const void* in, std::size_t n) {
        if (locked.count(at) != 0) return false;
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) bytes[at + i] = p[i];
        ++writes;
        return true;
    }
};

constexpr std::uint64_t kSlot = 0x10000;
constexpr std::uint32_t kBody = 1185;  // another player's _Pvp copy (owner log P9)
constexpr std::uint32_t kOwn = 77;     // our own Link

void Slot(PosMemory& m, std::uint64_t slot, std::uint8_t kind, std::uint8_t affiliation, std::uint32_t id) {
    m.Put<std::uint8_t>(slot + addr::kSlotKind, kind);
    m.Put<std::uint8_t>(slot + addr::kSlotAffiliation, affiliation);
    m.Put<std::uint32_t>(slot + addr::kSlotActorId, id);
}

struct Fixture {
    PosMemory m;
    Bodies bodies;
    Held held;
    bool Enter(std::uint64_t slot) {
        return CoopNaviPos::Enter([this](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); },
                                  [this](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); },
                                  slot, bodies, held);
    }
    bool Leave() {
        return CoopNaviPos::Leave([this](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); },
                                  [this](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); },
                                  held);
    }
};

}  // namespace

TEST_CASE("navi pos: another player's body reads Enemy during the call, Player again after") {
    Fixture f;
    f.bodies.Publish({kBody, 1330}, kOwn);
    Slot(f.m, kSlot, kActorSlot, kPlayer, kBody);
    CHECK(f.Enter(kSlot));
    CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kEnemy);
    CHECK(f.held.slot == kSlot);
    CHECK(f.held.id == kBody);
    CHECK(f.Leave());
    CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
    CHECK(f.held.slot == 0);
    CHECK_FALSE(f.Leave());  // (nothing held: nothing more)
    CHECK(f.m.writes == 2);
}

TEST_CASE("navi pos: our own Link, other kinds, other affiliations and unknown ids are left alone") {
    SUBCASE("our own Link's id, even if listed") {
        Fixture f;
        f.bodies.Publish({kBody, kOwn}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, kOwn);
        CHECK_FALSE(f.Enter(kSlot));
        CHECK_FALSE(f.bodies.Has(kOwn));
    }
    SUBCASE("not an actor slot") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        Slot(f.m, kSlot, 1, kPlayer, kBody);
        CHECK_FALSE(f.Enter(kSlot));
    }
    SUBCASE("affiliation not Player (a Foe body, an enemy)") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kEnemy, kBody);
        CHECK_FALSE(f.Enter(kSlot));
    }
    SUBCASE("an id that is no player's body") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, 999);
        CHECK_FALSE(f.Enter(kSlot));
    }
    SUBCASE("no id (-1)") {
        Fixture f;
        f.bodies.Publish({kBody, kNoId}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, kNoId);
        CHECK_FALSE(f.Enter(kSlot));
    }
}

TEST_CASE("navi pos: an empty snapshot (solo, PvP off), a null or unreadable slot, a refused write: nothing") {
    SUBCASE("empty snapshot") {
        Fixture f;
        Slot(f.m, kSlot, kActorSlot, kPlayer, kBody);
        CHECK(f.bodies.Empty());
        CHECK_FALSE(f.Enter(kSlot));
        f.bodies.Publish({kBody}, kOwn);
        f.bodies.Clear();
        CHECK_FALSE(f.Enter(kSlot));
    }
    SUBCASE("null slot") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        CHECK_FALSE(f.Enter(0));
    }
    SUBCASE("unreadable slot") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        CHECK_FALSE(f.Enter(kSlot));
        f.m.Put<std::uint8_t>(kSlot + addr::kSlotKind, kActorSlot);
        f.m.Put<std::uint8_t>(kSlot + addr::kSlotAffiliation, kPlayer);
        CHECK_FALSE(f.Enter(kSlot));  // (the id is unreadable)
    }
    SUBCASE("refused write") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, kBody);
        f.m.locked.insert(kSlot + addr::kSlotAffiliation);
        CHECK_FALSE(f.Enter(kSlot));
        CHECK(f.held.slot == 0);
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
    }
}

TEST_CASE("navi pos: phase 1 restores only a byte that still reads Enemy, one slot held per thread") {
    SUBCASE("the game wrote another value meanwhile: it is theirs") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, kBody);
        REQUIRE(f.Enter(kSlot));
        f.m.Put<std::uint8_t>(kSlot + addr::kSlotAffiliation, 2);
        CHECK_FALSE(f.Leave());
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == 2);
        CHECK(f.held.slot == 0);
    }
    SUBCASE("a nested call while one is held changes nothing more") {
        Fixture f;
        f.bodies.Publish({kBody, 1330}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, kBody);
        Slot(f.m, kSlot + 0x130, kActorSlot, kPlayer, 1330);
        REQUIRE(f.Enter(kSlot));
        CHECK_FALSE(f.Enter(kSlot + 0x130));
        CHECK(f.m.Byte(kSlot + 0x130 + addr::kSlotAffiliation) == kPlayer);
        CHECK(f.Leave());
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
    }
    SUBCASE("the same slot again (byte already Enemy) is not taken twice") {
        Fixture f;
        f.bodies.Publish({kBody}, kOwn);
        Slot(f.m, kSlot, kActorSlot, kEnemy, kBody);
        CHECK_FALSE(f.Enter(kSlot));
        CHECK_FALSE(f.Leave());
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kEnemy);
    }
}

TEST_CASE("navi pos: the snapshot keeps at most kMax ids and never our own Link") {
    Bodies b;
    std::vector<std::uint32_t> ids;
    for (std::uint32_t i = 1; i <= Bodies::kMax + 5; ++i) ids.push_back(i);
    b.Publish(ids, 3);
    CHECK(b.Has(1));
    CHECK_FALSE(b.Has(3));
    CHECK(b.Has(Bodies::kMax + 1));  // (3 skipped: one more fits)
    CHECK_FALSE(b.Has(Bodies::kMax + 2));
    b.Publish({}, kOwn);
    CHECK(b.Empty());
}

TEST_CASE("navi pos: only the held player's shown bodies are published (fix-owner5c-u4, owner5c symptom 6)") {
    // owner5c P1 log: P2's live body 872, its twin 871 and a parked one 1292 (500 m under the map); P3's 900.
    const std::vector<Candidate> bodies{{2, 872, false}, {2, 871, false}, {2, 1292, true}, {3, 900, false},
                                        {2, 872, false}, {2, kNoId, false}};
    SUBCASE("no held lock (her own pick, no ZL): nothing, the wrap leaves every slot alone") {
        CHECK(HeldBodyIds(0, bodies).empty());
        Fixture f;
        f.bodies.Publish(HeldBodyIds(0, bodies), kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, 872);
        CHECK_FALSE(f.Enter(kSlot));
        CHECK(f.m.writes == 0);
    }
    SUBCASE("ZL holds P2: P2's shown bodies once each, never the parked one, never P3's") {
        const auto ids = HeldBodyIds(2, bodies);
        CHECK(ids == std::vector<std::uint32_t>{872, 871});
        Fixture f;
        f.bodies.Publish(ids, kOwn);
        Slot(f.m, kSlot, kActorSlot, kPlayer, 1292);
        CHECK_FALSE(f.Enter(kSlot));  // the parked body: she is never sent 500 m down
        Slot(f.m, kSlot + 0x130, kActorSlot, kPlayer, 900);
        CHECK_FALSE(f.Enter(kSlot + 0x130));  // another player, not held
        Slot(f.m, kSlot + 0x260, kActorSlot, kPlayer, 872);
        CHECK(f.Enter(kSlot + 0x260));
        CHECK(f.Leave());
    }
    SUBCASE("a held player with only parked bodies: nothing") {
        CHECK(HeldBodyIds(2, {{2, 1292, true}}).empty());
    }
}

TEST_CASE("navi pos: the publish line comes once per change") {
    PublishLog log;
    CHECK_FALSE(log.Line(0, 0));  // solo / PvP off / no lock yet: quiet
    const auto held = log.Line(2, 2);
    REQUIRE(held);
    CHECK(*held == "coop: navi pos: bodies published for P2 (held): 2 shown body(ies); 0 parked body(ies): she waits by "
                   "our Link on them");
    CHECK_FALSE(log.Line(2, 2));
    const auto none = log.Line(0, 0);
    REQUIRE(none);
    CHECK(*none == "coop: navi pos: bodies published: none (no held lock); 0 parked body(ies): she waits by our Link on "
                   "them");
    const auto parked = log.Line(0, 0, 2);  // a change in the parked list alone is said too
    REQUIRE(parked);
    CHECK(parked->find("; 2 parked body(ies)") != std::string::npos);
    CHECK_FALSE(log.Line(0, 0, 2));
    CHECK(log.Line(0, 0));  // the parked list empty again: said
    CHECK_FALSE(log.Line(0, 0));
    const auto empty = log.Line(3, 0);
    REQUIRE(empty);
    CHECK(empty->find("the held player has no shown body") != std::string::npos);
}

namespace {
// Round 3 fakes: a parked slot (owner5c P1: 871 = P2's real Player twin, parked 500 m up) and, apart, the Navi manager
// with its own target place (manager+0xaf0) and our Link: the change reads neither; it only uses the published root.
constexpr std::uint64_t kManager = 0x30000;
constexpr std::uint64_t kLink = 0x50000;
const std::array<float, 3> kTwinRoot{-2.39f, 607.95f, 3.28f};
const std::array<float, 3> kLinkRoot{-1.5f, 109.95f, 2.0f};
// Round 4: the twin's mode-8 root (slot+0x2c) and attention point (slot+0x68, 0.6 over the root, so ours is too).
const std::array<float, 3> kTwinRootB{-2.4f, 607.9f, 3.3f};
const std::array<float, 3> kTwinAttention{-2.39f, 608.55f, 3.28f};
std::array<float, 3> Point(const PosMemory& m, std::uint64_t at) {
    std::array<float, 3> v{};
    REQUIRE(m.Read(at, v.data(), sizeof v));
    return v;
}
std::array<float, 3> Root(const PosMemory& m, std::uint64_t slot) { return Point(m, slot + addr::kSlotRoot); }
struct ParkedFixture {
    PosMemory m;
    Bodies parked;
    Held held;
    ParkedFixture() {
        parked.Publish({871, 1480}, kOwn);
        Slot(m, kSlot, kActorSlot, kPlayer, 871);
        m.Put(kSlot + addr::kSlotRoot, kTwinRoot);
        m.Put(kSlot + addr::kSlotRootB, kTwinRootB);
        m.Put(kSlot + addr::kSlotAttention, kTwinAttention);
        m.Put<float>(kManager + 0xaf0, kTwinRoot[0]);  // her target place: the twin, 500 m up
        m.Put(kLink + addr::kActorPosition, kLinkRoot);
        m.writes = 0;
    }
    bool Enter(std::optional<std::array<float, 3>> root = kLinkRoot, std::uint64_t slot = kSlot) {
        return EnterParked([this](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); },
                           [this](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); }, slot,
                           parked, root, held);
    }
    bool Leave() {
        return CoopNaviPos::Leave([this](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); },
                                  [this](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); },
                                  held);
    }
};
}  // namespace

TEST_CASE("navi pos round 2: a hidden plain puppet and every parked body are parked, the drawn one never") {
    // P2: drawn 1292 (aim), parked twin 871, LivePvpActor a plain puppet hidden for a hide 1480 (not the aim);
    // P3: a plain puppet hidden (aim 0, so only its parked entry) 900.
    const std::vector<Candidate> all{{2, 1292, false}, {2, 871, true}, {2, 1480, true}, {2, 871, true},
                                     {3, 900, true},   {2, kNoId, true}, {0, 5, true}};
    CHECK(ParkedBodyIds(all) == std::vector<std::uint32_t>{871, 1480, 900});
    // A body given as drawn (the aim) is never parked, even if a parked list still names it for a frame.
    CHECK(ParkedBodyIds({{2, 1292, false}, {2, 1292, true}}).empty());
    // Item 2: the held player's published (Enemy) bodies are the aim only; the hidden puppet is not among them.
    CHECK(HeldBodyIds(2, {{2, 1292, false}}) == std::vector<std::uint32_t>{1292});
}

TEST_CASE("navi pos round 3: a slot on a parked body is measured from our Link's root during the call (review r2 item 1)") {
    ParkedFixture f;
    SUBCASE("parked twin as her target (Player byte, no ZL): root = our Link's, byte Player, both back after") {
        REQUIRE(f.Enter());
        CHECK(f.held.slot == kSlot);
        CHECK(f.held.id == 871);
        CHECK(f.held.parked);
        CHECK(Root(f.m, kSlot) == kLinkRoot);  // the game's Player branch: her wait place + this root
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kLinkRoot);  // wait-place mode 8 reads this one
        const auto attention = Point(f.m, kSlot + addr::kSlotAttention);  // the [sp+60] path reads this one
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(attention[i] == doctest::Approx(kLinkRoot[i] + (kTwinAttention[i] - kTwinRoot[i])));
        }
        CHECK(f.m.writes == 3);  // three points; the byte was already Player
        CHECK(f.Leave());
        CHECK(Root(f.m, kSlot) == kTwinRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kTwinRootB);
        CHECK(Point(f.m, kSlot + addr::kSlotAttention) == kTwinAttention);
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
        CHECK(f.held.slot == 0);
        float manager_place = 0;  // the manager is never read or written
        REQUIRE(f.m.Read(kManager + 0xaf0, &manager_place, sizeof manager_place));
        CHECK(manager_place == kTwinRoot[0]);
    }
    SUBCASE("a parked body with another byte (Enemy): Player during the call, Enemy again after") {
        Slot(f.m, kSlot, kActorSlot, kEnemy, 871);
        REQUIRE(f.Enter());
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
        CHECK(f.Leave());
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kEnemy);
        CHECK(Root(f.m, kSlot) == kTwinRoot);
    }
    SUBCASE("values someone else wrote during the call stay theirs") {
        Slot(f.m, kSlot, kActorSlot, kEnemy, 871);
        REQUIRE(f.Enter());
        const std::array<float, 3> fresh{9.0f, 9.0f, 9.0f};
        f.m.Put(kSlot + addr::kSlotRoot, fresh);
        f.m.Put(kSlot + addr::kSlotRootB, fresh);
        f.m.Put(kSlot + addr::kSlotAttention, fresh);
        f.m.Put<std::uint8_t>(kSlot + addr::kSlotAffiliation, 2);
        CHECK_FALSE(f.Leave());
        CHECK(Root(f.m, kSlot) == fresh);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == fresh);
        CHECK(Point(f.m, kSlot + addr::kSlotAttention) == fresh);
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == 2);
    }
    SUBCASE("a shown body, our own Link, another kind, an empty list, a null slot: untouched") {
        Slot(f.m, kSlot, kActorSlot, kPlayer, 1292);
        CHECK_FALSE(f.Enter());
        Slot(f.m, kSlot, kActorSlot, kPlayer, kOwn);
        CHECK_FALSE(f.Enter());
        Slot(f.m, kSlot, 1, kPlayer, 871);
        CHECK_FALSE(f.Enter());
        Slot(f.m, kSlot, kActorSlot, kPlayer, 871);
        f.parked.Clear();
        CHECK_FALSE(f.Enter());
        f.parked.Publish({871}, kOwn);
        CHECK_FALSE(f.Enter(kLinkRoot, 0));
        CHECK(f.m.writes == 0);
        CHECK(f.held.slot == 0);
    }
    SUBCASE("no root from the calc thread or a non-finite one: untouched") {
        CHECK_FALSE(f.Enter(std::nullopt));
        CHECK_FALSE(f.Enter(std::array<float, 3>{0.0f, std::numeric_limits<float>::infinity(), 0.0f}));
        CHECK_FALSE(f.Enter(std::array<float, 3>{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}));
        CHECK(f.m.writes == 0);
    }
    SUBCASE("a refused root write: nothing, a refused byte write: the root is put back") {
        f.m.locked.insert(kSlot + addr::kSlotRoot);
        CHECK_FALSE(f.Enter());
        CHECK(Root(f.m, kSlot) == kTwinRoot);
        f.m.locked.clear();
        Slot(f.m, kSlot, kActorSlot, kEnemy, 871);
        f.m.locked.insert(kSlot + addr::kSlotAffiliation);
        CHECK_FALSE(f.Enter());
        CHECK(Root(f.m, kSlot) == kTwinRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kTwinRootB);
        CHECK(Point(f.m, kSlot + addr::kSlotAttention) == kTwinAttention);
        CHECK(f.held.slot == 0);
    }
    SUBCASE("round 4: a refused attention write puts both roots back, one point refreshed meanwhile keeps its value") {
        f.m.locked.insert(kSlot + addr::kSlotAttention);
        CHECK_FALSE(f.Enter());
        CHECK(Root(f.m, kSlot) == kTwinRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kTwinRootB);
        CHECK(f.held.slot == 0);
        f.m.locked.clear();
        REQUIRE(f.Enter());
        const std::array<float, 3> fresh{7.0f, 7.0f, 7.0f};
        f.m.Put(kSlot + addr::kSlotRootB, fresh);  // a slot refresh wrote mode 8's point during the call
        CHECK(f.Leave());
        CHECK(Root(f.m, kSlot) == kTwinRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == fresh);
        CHECK(Point(f.m, kSlot + addr::kSlotAttention) == kTwinAttention);
    }
    SUBCASE("round 4: an unreadable point: untouched") {
        for (std::uint64_t i = 0; i < 12; ++i) f.m.bytes.erase(kSlot + addr::kSlotAttention + i);
        CHECK_FALSE(f.Enter());
        CHECK(f.m.writes == 0);
    }
    SUBCASE("one slot held per thread: a second call before phase 1 changes nothing") {
        REQUIRE(f.Enter());
        const int writes = f.m.writes;
        CHECK_FALSE(f.Enter(kLinkRoot, kSlot + 0x130));
        CHECK(f.m.writes == writes);
    }
}

TEST_CASE("navi pos round 4: our Link's matching points (review r3 item 1)") {
    const std::array<std::array<float, 3>, 3> was{kTwinRoot, kTwinRootB, kTwinAttention};
    const auto put = PointsFor(kLinkRoot, was);
    CHECK(put[0] == kLinkRoot);
    CHECK(put[1] == kLinkRoot);
    CHECK(put[2][1] == doctest::Approx(kLinkRoot[1] + 0.6f));
    // A stale attention point (left 500 m away) or a broken one: our Link's root, never carried over.
    auto stale = was;
    stale[2] = {kLinkRoot[0], kLinkRoot[1], kLinkRoot[2]};
    CHECK(PointsFor(kLinkRoot, stale)[2] == kLinkRoot);
    stale[2] = {0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f};
    CHECK(PointsFor(kLinkRoot, stale)[2] == kLinkRoot);
}

TEST_CASE("navi pos round 3: our Link's root snapshot") {
    LinkPlace place;
    CHECK_FALSE(place.Get());
    place.Publish(kLinkRoot);
    REQUIRE(place.Get());
    CHECK(*place.Get() == kLinkRoot);
    place.Clear();
    CHECK_FALSE(place.Get());
}

namespace {
// owner8 form control P2: her slot holds OUR Link (kOwn) while we are in a form; the form's root is published.
const std::array<float, 3> kFormRoot{-1.4f, 109.9f, 2.1f};
struct OwnFormFixture {
    PosMemory m;
    Held held;
    OwnFormFixture() {
        Slot(m, kSlot, kActorSlot, kPlayer, kOwn);
        m.Put(kSlot + addr::kSlotRoot, kLinkRoot);
        m.Put(kSlot + addr::kSlotRootB, kLinkRoot);
        m.Put(kSlot + addr::kSlotAttention, std::array<float, 3>{kLinkRoot[0], kLinkRoot[1] + 0.6f, kLinkRoot[2]});
        m.writes = 0;
    }
    bool Enter(std::optional<OwnFormPlace> form, std::uint64_t slot = kSlot) {
        return EnterOwnForm([this](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); },
                            [this](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); }, slot,
                            form, held);
    }
    bool Leave() {
        return CoopNaviPos::Leave([this](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); },
                                  [this](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); },
                                  held);
    }
};
OwnFormPlace Formed(std::uint32_t id = kOwn) {
    OwnFormPlace p;
    p.link_id = id;
    p.root = kFormRoot;
    return p;
}
}  // namespace

TEST_CASE("navi pos P2: a slot on our own Link reads the form's root during the call, Link's again after") {
    OwnFormFixture f;
    SUBCASE("formed: the three points read the form's (attention keeps Link's lift), the byte stays Player") {
        REQUIRE(f.Enter(Formed()));
        CHECK(f.held.slot == kSlot);
        CHECK(f.held.parked);
        CHECK(Root(f.m, kSlot) == kFormRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kFormRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotAttention)[1] == doctest::Approx(kFormRoot[1] + 0.6f));
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
        CHECK(f.m.writes == 3);
        CHECK(f.Leave());
        CHECK(Root(f.m, kSlot) == kLinkRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kLinkRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotAttention)[1] == doctest::Approx(kLinkRoot[1] + 0.6f));
        CHECK(f.m.Byte(kSlot + addr::kSlotAffiliation) == kPlayer);
        CHECK(f.held.slot == 0);
    }
    SUBCASE("no form (solo or co-op, nothing published): nothing, not one write") {
        CHECK_FALSE(f.Enter(std::nullopt));
        CHECK(f.m.writes == 0);
        CHECK(Root(f.m, kSlot) == kLinkRoot);
    }
    SUBCASE("a slot on another actor, an enemy byte, another kind, a null slot: nothing") {
        CHECK_FALSE(f.Enter(Formed(kBody)));
        Slot(f.m, kSlot, kActorSlot, kEnemy, kOwn);
        CHECK_FALSE(f.Enter(Formed()));
        Slot(f.m, kSlot, 1, kPlayer, kOwn);
        CHECK_FALSE(f.Enter(Formed()));
        CHECK_FALSE(f.Enter(Formed(), 0));
        CHECK(f.m.writes == 0);
    }
    SUBCASE("a refused write puts back what was stored, a held slot on this thread is never doubled") {
        f.m.locked.insert(kSlot + addr::kSlotAttention);
        CHECK_FALSE(f.Enter(Formed()));
        CHECK(Root(f.m, kSlot) == kLinkRoot);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kLinkRoot);
        f.m.locked.clear();
        REQUIRE(f.Enter(Formed()));
        CHECK_FALSE(f.Enter(Formed()));
    }
    SUBCASE("a value the game wrote meanwhile is its own") {
        REQUIRE(f.Enter(Formed()));
        const std::array<float, 3> game{9.0f, 9.0f, 9.0f};
        f.m.Put(kSlot + addr::kSlotRoot, game);
        f.Leave();
        CHECK(Root(f.m, kSlot) == game);
        CHECK(Point(f.m, kSlot + addr::kSlotRootB) == kLinkRoot);
    }
}

TEST_CASE("navi pos P2: the own-form snapshot and the follow record") {
    OwnForm form;
    CHECK_FALSE(form.Get());
    form.Publish(kOwn, kFormRoot);
    REQUIRE(form.Get());
    CHECK(form.Get()->link_id == kOwn);
    CHECK(form.Get()->root == kFormRoot);
    form.Publish(kNoId, kFormRoot);  // no id read: never valid
    CHECK_FALSE(form.Get());
    form.Publish(kOwn, {0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f});
    CHECK_FALSE(form.Get());
    form.Publish(kOwn, kFormRoot);
    form.Clear();
    CHECK_FALSE(form.Get());
    FollowSeen seen;
    CHECK(seen.Take().calls == 0);
    seen.Note(kLinkRoot, kFormRoot);
    seen.Note(kLinkRoot, kFormRoot);
    const auto s = seen.Take();
    CHECK(s.calls == 2);
    CHECK(s.slot_root == kLinkRoot);
    CHECK(s.put == kFormRoot);
    CHECK(seen.Take().calls == 0);
}

TEST_CASE("fix-navi-form-choppy-0141: her slot root is answered with the form root Link was placed from") {
    const std::array<float, 3> place_a{-54.13f, 96.65f, 44.26f}, form_a{-54.13f, 96.65f, 43.91f};
    const std::array<float, 3> place_b{-53.81f, 96.65f, 44.26f}, form_b{-53.81f, 96.65f, 43.91f};
    OwnForm form;
    form.Publish(kOwn, form_b);
    form.NotePlace(place_a, form_a);
    form.NotePlace(place_b, form_b);
    const auto got = form.Get();
    REQUIRE(got);
    CHECK(got->placed_count == 2);
    bool matched = false;
    SUBCASE("a slot root on last frame's placement: last frame's form root, not the newer published one") {
        CHECK(FormRootFor(*got, place_a, &matched) == form_a);
        CHECK(matched);
        CHECK(FormRootFor(*got, place_b, &matched) == form_b);
        CHECK(matched);
    }
    SUBCASE("a slot root no placement made (Link moved by the game): the published root, as P2") {
        CHECK(FormRootFor(*got, std::array<float, 3>{-50.0f, 96.65f, 44.26f}, &matched) == form_b);
        CHECK_FALSE(matched);
    }
    SUBCASE("Clear forgets every placement, a new form starts with none") {
        form.Clear();
        CHECK_FALSE(form.Get());
        form.Publish(kOwn, kFormRoot);
        REQUIRE(form.Get());
        CHECK(form.Get()->placed_count == 0);
        CHECK(FormRootFor(*form.Get(), place_a, &matched) == kFormRoot);
        CHECK_FALSE(matched);
    }
    SUBCASE("only the last kOwnFormPlaced placements are kept, a broken one is never kept") {
        form.NotePlace({0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f}, form_a);
        for (std::size_t i = 0; i < kOwnFormPlaced; ++i) {
            form.NotePlace({static_cast<float>(i), 0.0f, 0.0f}, {static_cast<float>(i), 1.0f, 0.0f});
        }
        const auto g = form.Get();
        REQUIRE(g);
        CHECK(g->placed_count == kOwnFormPlaced);
        CHECK(FormRootFor(*g, place_a, &matched) == form_b);
        CHECK_FALSE(matched);
        CHECK(FormRootFor(*g, std::array<float, 3>{2.01f, 0.0f, 0.0f}, &matched) == std::array<float, 3>{2.0f, 1.0f, 0.0f});
        CHECK(matched);
    }
    SUBCASE("the wrap's swap uses it: her slot (Link on place_a) reads form_a during the call") {
        OwnFormFixture f;
        f.m.Put(kSlot + addr::kSlotRoot, place_a);
        OwnFormPlace p = *got;
        p.link_id = kOwn;
        REQUIRE(f.Enter(p));
        CHECK(Root(f.m, kSlot) == form_a);
        CHECK(f.held.placed);
        CHECK(f.Leave());
        CHECK(Root(f.m, kSlot) == place_a);
    }
}

TEST_CASE("fix-navi-form-choppy-0141: the follow record counts placement answers and frames with two answers") {
    FollowSeen seen;
    seen.Note(kLinkRoot, kFormRoot, true, 7);
    seen.Note(kLinkRoot, kFormRoot, true, 7);
    seen.Note(kLinkRoot, std::array<float, 3>{0.0f, 0.0f, 0.0f}, false, 7);  // another root, same frame
    seen.Note(kLinkRoot, kFormRoot, true, 7);                                 // the same frame counts once
    seen.Note(kLinkRoot, std::array<float, 3>{1.0f, 0.0f, 0.0f}, true, 8);   // a new frame: a new root is fine
    const auto s = seen.Take();
    CHECK(s.calls == 5);
    CHECK(s.placed == 4);
    CHECK(s.mixed == 1);
    const auto t = seen.Take();
    CHECK(t.calls == 0);
    CHECK(t.placed == 0);
    CHECK(t.mixed == 0);
}

TEST_CASE("fix-navi-swap-0140: another player's drawn body not held by our ZL lock waits by our Link") {
    // P2 drawn 711 (aim) and parked twin 710; P3 drawn 900. No lock: both drawn bodies wait by our Link, after the parked.
    const std::vector<Candidate> all{{2, 711, false}, {2, 710, true}, {3, 900, false}, {3, 900, false},
                                     {0, 5, false},   {2, kNoId, false}};
    CHECK(UnheldBodyIds(0, all) == std::vector<std::uint32_t>{711, 900});
    CHECK(WaitBodyIds(0, all) == std::vector<std::uint32_t>{710, 711, 900});
    // ZL holds P2: P2's drawn body is Enemy (HeldBodyIds) and never waits; P3's still does.
    CHECK(UnheldBodyIds(2, all) == std::vector<std::uint32_t>{900});
    CHECK(WaitBodyIds(2, all) == std::vector<std::uint32_t>{710, 900});
    CHECK(HeldBodyIds(2, all) == std::vector<std::uint32_t>{711});
    // Solo / PvP off: nothing.
    CHECK(WaitBodyIds(0, {}).empty());
}

TEST_CASE("fix-navi-swap-0140: her own pick of a drawn body (no ZL) is measured from our Link, put back after") {
    ParkedFixture f;
    f.parked.Publish(WaitBodyIds(0, {{2, 711, false}}), kOwn);
    const std::array<float, 3> body{-0.7f, 110.0f, 1.6f};
    Slot(f.m, kSlot + 0x1000, kActorSlot, kPlayer, 711);
    f.m.Put(kSlot + 0x1000 + addr::kSlotRoot, body);
    f.m.Put(kSlot + 0x1000 + addr::kSlotRootB, body);
    f.m.Put(kSlot + 0x1000 + addr::kSlotAttention, std::array<float, 3>{body[0], body[1] + 0.6f, body[2]});
    REQUIRE(f.Enter(kLinkRoot, kSlot + 0x1000));
    CHECK(Root(f.m, kSlot + 0x1000) == kLinkRoot);
    CHECK(f.m.Byte(kSlot + 0x1000 + addr::kSlotAffiliation) == kPlayer);
    CHECK(f.Leave());
    CHECK(Root(f.m, kSlot + 0x1000) == body);
}

TEST_CASE("fix-navi-form-choppy-0141 round 2: a Player body in none of our lists waits by our Link, ours never") {
    ParkedFixture f;
    const auto rd = [&f](std::uint64_t a, void* o, std::size_t n) { return f.m.Read(a, o, n); };
    const auto wr = [&f](std::uint64_t a, const void* i, std::size_t n) { return f.m.Write(a, i, n); };
    const std::uint64_t slot = kSlot + 0x2000;
    const std::array<float, 3> body{-8.2f, 97.0f, 47.9f};  // a body a character swap left, at its player's place
    Slot(f.m, slot, kActorSlot, kPlayer, 0x342);
    f.m.Put(slot + addr::kSlotRoot, body);
    f.m.Put(slot + addr::kSlotRootB, body);
    f.m.Put(slot + addr::kSlotAttention, std::array<float, 3>{body[0], body[1] + 0.6f, body[2]});
    SUBCASE("measured from our Link during the call, put back after") {
        REQUIRE(EnterStray(rd, wr, slot, kOwn, kLinkRoot, f.held));
        CHECK(f.held.id == 0x342);
        CHECK(f.held.parked);
        CHECK(Root(f.m, slot) == kLinkRoot);
        CHECK(f.m.Byte(slot + addr::kSlotAffiliation) == kPlayer);
        CHECK(f.Leave());
        CHECK(Root(f.m, slot) == body);
    }
    SUBCASE("our own Link, no id known (solo, PvP off), no home root, another byte, another kind: nothing") {
        Slot(f.m, slot, kActorSlot, kPlayer, kOwn);
        CHECK_FALSE(EnterStray(rd, wr, slot, kOwn, kLinkRoot, f.held));
        Slot(f.m, slot, kActorSlot, kPlayer, 0x342);
        CHECK_FALSE(EnterStray(rd, wr, slot, kNoId, kLinkRoot, f.held));
        CHECK_FALSE(EnterStray(rd, wr, slot, kOwn, std::nullopt, f.held));
        Slot(f.m, slot, kActorSlot, kEnemy, 0x342);
        CHECK_FALSE(EnterStray(rd, wr, slot, kOwn, kLinkRoot, f.held));
        Slot(f.m, slot, 1, kPlayer, 0x342);
        CHECK_FALSE(EnterStray(rd, wr, slot, kOwn, kLinkRoot, f.held));
        CHECK(f.m.writes == 0);
        CHECK(Root(f.m, slot) == body);
    }
    SUBCASE("one slot held per thread") {
        f.held.slot = kSlot;
        CHECK_FALSE(EnterStray(rd, wr, slot, kOwn, kLinkRoot, f.held));
    }
    SUBCASE("the published id") {
        OwnLink own;
        CHECK(own.Get() == kNoId);
        own.Publish(kOwn);
        CHECK(own.Get() == kOwn);
    }
}

TEST_CASE("fix-navi-swap-0140: in a form a parked slot is measured from the form's root, else our Link's") {
    const std::array<float, 3> form_root{3.0f, 110.0f, 4.0f};
    OwnFormPlace form;
    form.link_id = kOwn;
    form.root = form_root;
    CHECK(HomeRoot(form, kLinkRoot) == std::optional<std::array<float, 3>>(form_root));
    CHECK(HomeRoot(std::nullopt, kLinkRoot) == std::optional<std::array<float, 3>>(kLinkRoot));
    CHECK_FALSE(HomeRoot(std::nullopt, std::nullopt));
    OwnFormPlace bad = form;
    bad.root = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
    CHECK(HomeRoot(bad, kLinkRoot) == std::optional<std::array<float, 3>>(kLinkRoot));
    bad = form;
    bad.link_id = kNoId;
    CHECK(HomeRoot(bad, kLinkRoot) == std::optional<std::array<float, 3>>(kLinkRoot));
    ParkedFixture f;
    REQUIRE(f.Enter(HomeRoot(form, kLinkRoot)));
    CHECK(Root(f.m, kSlot) == form_root);
    CHECK(f.Leave());
    CHECK(Root(f.m, kSlot) == kTwinRoot);
}

TEST_CASE("fix-navi-swap-0140: the publish line names the unheld drawn bodies only when there are some") {
    PublishLog log;
    const auto line = log.Line(0, 0, 3, 1);
    REQUIRE(line);
    CHECK(line->find("; 3 parked body(ies): she waits by our Link on them (1 of them drawn") != std::string::npos);
    CHECK_FALSE(log.Line(0, 0, 3, 1));
    const auto two = log.Line(0, 0, 3);
    REQUIRE(two);
    CHECK(*two == "coop: navi pos: bodies published: none (no held lock); 3 parked body(ies): she waits by our Link on "
                  "them");
}

// fix-navi-swap-0140-2: Navi's own pick (patch 0086) skips another player's body our ZL lock does not hold.
namespace {
constexpr std::uint64_t kRecv = 0x50000, kEntries = 0x51000;
// A receiver whose lock-on list holds `ids` in order (valid[i] its record's bit 0); records at 0x60000 + 0x100 i,
// actors at 0x70000 + 0x100 i.
PosMemory LockOnList(const std::vector<std::uint32_t>& ids, const std::vector<bool>& valid) {
    PosMemory m;
    m.Put<std::uint32_t>(kRecv + pick::kLockOnCount, static_cast<std::uint32_t>(ids.size()));
    m.Put<std::uint64_t>(kRecv + pick::kLockOnEntries, kEntries);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const std::uint64_t entry = 0x58000 + 0x10 * i, record = 0x60000 + 0x100 * i, actor = 0x70000 + 0x100 * i;
        m.Put<std::uint64_t>(kEntries + 8 * i, entry);
        m.Put<std::uint64_t>(entry, record);
        m.Put<std::uint16_t>(record + pick::kRecordFlags, valid[i] ? 0x81 : 0x80);
        m.Put<std::uint64_t>(record + pick::kRecordActor, actor);
        m.Put<std::uint32_t>(actor + pick::kActorId, ids[i]);
    }
    return m;
}
std::vector<PickEntry> ReadList(const PosMemory& m) {
    return ReadLockOnList([&m](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); }, kRecv);
}
}  // namespace

TEST_CASE("navi pick: only Navi's own refill call (main+0x498074, category 1, n 0)") {
    constexpr std::uint64_t kMain = 0x80020000;
    CHECK(IsNaviPickCall(kMain, kMain + 0x498074, 1, 0));
    CHECK_FALSE(IsNaviPickCall(kMain, kMain + 0x211034, 1, 0));  // another caller (the cursor's own)
    CHECK_FALSE(IsNaviPickCall(kMain, kMain + 0x498074, 0, 0));  // another category
    CHECK_FALSE(IsNaviPickCall(kMain, kMain + 0x498074, 1, 1));  // another n
    CHECK_FALSE(IsNaviPickCall(0, 0x498074, 1, 0));              // main unknown
}

TEST_CASE("navi pick: the lock-on list reads as the game's call does") {
    const PosMemory m = LockOnList({kBody, 500, 600}, {true, false, true});
    const auto list = ReadList(m);
    REQUIRE(list.size() == 3);
    CHECK(list[0].valid);
    CHECK(list[0].id == kBody);
    CHECK_FALSE(list[1].valid);
    CHECK(list[2].id == 600);
    PosMemory empty;
    CHECK(ReadList(empty).empty());                        // unreadable receiver
    PosMemory zero = LockOnList({}, {});
    CHECK(ReadList(zero).empty());                         // count 0
    PosMemory broken = LockOnList({kBody, 500}, {true, true});
    broken.bytes.erase(kEntries + 8);                      // entry 1 unreadable
    const auto b = ReadList(broken);
    REQUIRE(b.size() == 2);
    CHECK_FALSE(b[1].valid);
    CHECK(b[1].id == kNoId);
}

TEST_CASE("navi pick: another player's body at entry 0 gives way to the next valid real target") {
    Bodies wait;
    wait.Publish({kBody, 1330}, kOwn);  // WaitBodyIds: their drawn body (not held) and a parked one
    const auto waits = [&wait](std::uint32_t id) { return wait.Has(id); };
    // Body first, a parked body, an invalid enemy, then an NPC: the NPC (entry 3).
    const PickChoice c = ChoosePick(ReadList(LockOnList({kBody, 1330, 500, 600}, {true, true, false, true})), waits);
    CHECK(c.skip);
    CHECK(c.index == 3);
    CHECK(c.from_id == kBody);
    CHECK(c.to_id == 600);
    // Entry 0 a real target: the game's own pick.
    CHECK_FALSE(ChoosePick(ReadList(LockOnList({600, kBody}, {true, true})), waits).skip);
    // Entry 0 not valid: the game takes nothing, so do we.
    CHECK_FALSE(ChoosePick(ReadList(LockOnList({kBody, 600}, {false, true})), waits).skip);
    // Only player bodies: n stays 0 (she takes the body and waits by our Link, 2454f541d).
    const PickChoice only = ChoosePick(ReadList(LockOnList({kBody, 1330}, {true, true})), waits);
    CHECK_FALSE(only.skip);
    CHECK(only.from_id == kBody);
    // Our own Link is never a waiting body (Bodies::Has), nor a body our ZL lock holds (not in WaitBodyIds).
    CHECK_FALSE(ChoosePick(ReadList(LockOnList({kOwn, 600}, {true, true})), waits).skip);
    // Solo / PvP off: nothing published, nothing skipped.
    Bodies none;
    CHECK_FALSE(ChoosePick(ReadList(LockOnList({kBody, 600}, {true, true})),
                           [&none](std::uint32_t id) { return none.Has(id); })
                    .skip);
}

TEST_CASE("navi pick: the log says a skip once, its end once, and a line in our form") {
    PickLog log;
    Bodies wait;
    wait.Publish({kBody}, kOwn);
    const auto waits = [&wait](std::uint32_t id) { return wait.Has(id); };
    const auto list = ReadList(LockOnList({kBody, 600}, {true, true}));
    const PickChoice c = ChoosePick(list, waits);
    const auto first = log.Line(0, list, c, false, false);
    REQUIRE(first);
    CHECK(first->find("next target id 600 (entry 1 of 2)") != std::string::npos);
    CHECK(first->find("fix-navi-swap-0140-2") != std::string::npos);
    CHECK_FALSE(log.Line(10, list, c, false, false));  // unchanged
    const auto game = ReadList(LockOnList({600}, {true}));
    const auto end = log.Line(20, game, PickChoice{}, false, false);
    REQUIRE(end);
    CHECK(end->find("the game's own pick again") != std::string::npos);
    CHECK_FALSE(log.Line(30, game, PickChoice{}, false, false));  // no form, no skip: silent
    // In our form: a line, again only after a change and kFormEveryMs.
    const auto form = log.Line(40, game, PickChoice{}, true, false);
    REQUIRE(form);
    CHECK(*form == "coop: navi pick: in our form: 1 lock-on targets, entry 0 id 600, her pick id 600");
    CHECK_FALSE(log.Line(50, game, PickChoice{}, true, false));
    const std::vector<PickEntry> none;
    CHECK_FALSE(log.Line(60, none, PickChoice{}, true, false));  // changed, but within 1 s
    const auto later = log.Line(1100, none, PickChoice{}, true, true);
    REQUIRE(later);
    CHECK(*later == "coop: navi pick: in our form: 0 lock-on targets, entry 0 id none, her pick id none (ZL lock held)");
}

TEST_CASE("owner fix revert proof: the navi wrap's order, our form, parked, drawn, then a stray Player body") {
    // test-owner-fix-revert-proof-0141: EnterFirst (coop_hookshot.cpp HOS_COOP_WRAP_NAVI_POS phase 0, moved unchanged).
    ParkedFixture f;
    const auto rd = [&f](std::uint64_t a, void* o, std::size_t n) { return f.m.Read(a, o, n); };
    const auto wr = [&f](std::uint64_t a, const void* i, std::size_t n) { return f.m.Write(a, i, n); };
    int place_reads = 0;
    const auto link_place = [&place_reads]() -> std::optional<std::array<float, 3>> {
        ++place_reads;
        return kLinkRoot;
    };
    const auto own_id = [] { return kOwn; };
    const std::uint64_t slot = kSlot + 0x2000;
    const std::array<float, 3> body{-8.2f, 97.0f, 47.9f};
    const auto lay = [&](std::uint32_t id) {
        Slot(f.m, slot, kActorSlot, kPlayer, id);
        f.m.Put(slot + addr::kSlotRoot, body);
        f.m.Put(slot + addr::kSlotRootB, body);
        f.m.Put(slot + addr::kSlotAttention, std::array<float, 3>{body[0], body[1] + 0.6f, body[2]});
    };
    Bodies drawn;
    SUBCASE("our own Link while formed: the form's root, nothing else asked") {
        OwnForm form;
        form.Publish(kOwn, kFormRoot);
        lay(kOwn);
        CHECK(EnterFirst(rd, wr, slot, form.Get(), f.parked, drawn, link_place, own_id, f.held) == Entered::own_form);
        CHECK(place_reads == 0);
        CHECK(Root(f.m, slot) == kFormRoot);
    }
    SUBCASE("our own Link with no form (Solo, co-op idle): untouched") {
        lay(kOwn);
        CHECK(EnterFirst(rd, wr, slot, std::nullopt, f.parked, drawn, link_place, own_id, f.held) == Entered::none);
        CHECK(Root(f.m, slot) == body);
    }
    SUBCASE("a parked body: parked, before the drawn and stray steps") {
        drawn.Publish({871}, kOwn);
        CHECK(EnterFirst(rd, wr, kSlot, std::nullopt, f.parked, drawn, link_place, own_id, f.held) == Entered::parked);
        CHECK(Root(f.m, kSlot) == kLinkRoot);
    }
    SUBCASE("a drawn body: as enemy, before the stray step") {
        lay(0x342);
        drawn.Publish({0x342}, kOwn);
        CHECK(EnterFirst(rd, wr, slot, std::nullopt, f.parked, drawn, link_place, own_id, f.held) == Entered::body);
    }
    SUBCASE("a Player body in none of our lists: by our Link (fix-navi-form-choppy-0141 round 2)") {
        lay(0x342);
        CHECK(EnterFirst(rd, wr, slot, std::nullopt, f.parked, drawn, link_place, own_id, f.held) == Entered::stray);
        CHECK(Root(f.m, slot) == kLinkRoot);
        CHECK(f.Leave());
        CHECK(Root(f.m, slot) == body);
    }
    SUBCASE("no own id published (Solo, PvP off): a stray body is left alone") {
        lay(0x342);
        CHECK(EnterFirst(rd, wr, slot, std::nullopt, f.parked, drawn, link_place, [] { return kNoId; }, f.held) ==
              Entered::none);
        CHECK(f.m.writes == 0);
    }
}

// ---- fix-navi-form-choppy-0144: the burst probe, its verdict and the S1 / S2 holds ----

namespace {
chop::Sample ChopFrame(int i, float step = 0.16f) {
    chop::Sample s;
    const float x = step * static_cast<float>(i);
    s.form = {x, 0, 0};
    s.link = {x + 0.35f, 0, 0};
    s.put = std::array<float, 3>{x, 0, 0};
    s.navi = std::array<float, 3>{x - 0.5f, 1.0f, 0.4f};
    s.manager = true;
    s.player_mode = 3;
    s.mode = chop::kModeNone;
    s.facing_x = chop::kFacingNone;
    s.player_x = 1.0f;
    s.player_z = 0.0f;
    return s;
}
std::vector<chop::Sample> ChopRun(std::size_t n = chop::kFrames) {
    std::vector<chop::Sample> v;
    for (std::size_t i = 0; i < n; ++i) v.push_back(ChopFrame(static_cast<int>(i)));
    return v;
}
}  // namespace

TEST_CASE("fix-navi-form-choppy-0144: a smooth run is smooth") {
    const auto v = chop::Judge(ChopRun());
    CHECK(v.Smooth());
    CHECK(v.mode_changed == 0);
    CHECK(v.facing_jumped == 0);
    CHECK(v.no_step + v.doubled == 0);
    CHECK(v.step_uneven == 0);
    CHECK(v.Line("Wolfos").find("-> smooth") != std::string::npos);
    CHECK(chop::Judge({}).Smooth());
    CHECK(chop::Judge(ChopRun(1)).Smooth());
}

TEST_CASE("fix-navi-form-choppy-0144: S1, the player's mode flipping under a none override") {
    auto run = ChopRun();
    for (std::size_t i = 10; i < 20; ++i) run[i].player_mode = (i % 2) != 0 ? 5 : 3;
    const auto v = chop::Judge(run);
    CHECK(v.mode_changed == 10);
    CHECK(v.S1());
    CHECK_FALSE(v.S3());
    CHECK(v.Line("Wolfos").find("S1 (mode)") != std::string::npos);
    // one change (the form starting to run) is not a cause; an override held at one value hides the flips
    auto once = ChopRun();
    for (std::size_t i = 40; i < once.size(); ++i) once[i].player_mode = 5;
    CHECK_FALSE(chop::Judge(once).S1());
    for (auto& s : run) s.mode = 2;
    CHECK(chop::Judge(run).mode_changed == 0);
    // unread manager frames count nothing
    auto unread = ChopRun();
    for (std::size_t i = 0; i < unread.size(); ++i) {
        unread[i].player_mode = (i % 2) != 0 ? 5 : 3;
        if (i % 2 != 0) unread[i].manager = false;
    }
    CHECK(chop::Judge(unread).mode_changed == 0);
}

TEST_CASE("fix-navi-form-choppy-0144: S2, the facing pair jumping (player's column, or the override when set)") {
    auto run = ChopRun();
    for (std::size_t i = 30; i < 34; ++i) {
        run[i].player_x = 0.0f;
        run[i].player_z = 1.0f;  // 90 deg away and back
    }
    auto v = chop::Judge(run);
    CHECK(v.facing_jumped == 2);
    CHECK(v.S2());
    // a slow turn (5 deg a frame) is no jump, also across +-180
    auto turn = ChopRun();
    for (std::size_t i = 0; i < turn.size(); ++i) {
        const float a = (170.0f + 5.0f * static_cast<float>(i)) / 57.29578f;
        turn[i].player_x = std::sin(a);
        turn[i].player_z = std::cos(a);
    }
    CHECK(chop::Judge(turn).facing_jumped == 0);
    // the override (+0x1074 not NaN) is what she reads: a steady override over a jumping column is smooth
    for (auto& s : run) {
        s.facing_x = chop::Word(0.0f);
        s.facing_z = 1.0f;
    }
    CHECK(chop::Judge(run).facing_jumped == 0);
}

TEST_CASE("fix-navi-form-choppy-0144: target uneven, no step and double steps") {
    auto run = ChopRun();
    run[20].put = run[19].put;                                 // no step at 20, double at 21
    run[50].put = run[49].put;                                 // and again
    run[70].put = run[69].put;
    const auto v = chop::Judge(run);
    CHECK(v.no_step == 3);
    CHECK(v.doubled == 3);
    CHECK(v.Target());
    CHECK_FALSE(v.S3());  // her step is judged only against an even target
    // standing still is never uneven; no put yet counts nothing
    auto rest = ChopRun();
    for (auto& s : rest) {
        s.form = {1, 0, 0};
        s.put = std::array<float, 3>{1, 0, 0};
    }
    CHECK(chop::Judge(rest).Smooth());
    auto none = ChopRun();
    for (auto& s : none) s.put.reset();
    CHECK(chop::Judge(none).no_step == 0);
}

TEST_CASE("fix-navi-form-choppy-0144: S3, her step uneven with a smooth target, only when nothing else is seen") {
    auto run = ChopRun();
    for (std::size_t i = 10; i < 80; i += 10) (*run[i].navi)[0] += 0.2f;  // she jerks forward and back
    auto v = chop::Judge(run);
    CHECK(v.step_uneven >= chop::kStepCause);
    CHECK(v.S3());
    CHECK(v.Line("Wolfos").find("S3 (her own step)") != std::string::npos);
    for (std::size_t i = 10; i < 20; ++i) run[i].player_mode = (i % 2) != 0 ? 5 : 3;
    v = chop::Judge(run);
    CHECK(v.S1());
    CHECK_FALSE(v.S3());
    // her own smooth catch-up (a steady speed change) is no jerk
    auto glide = ChopRun();
    for (std::size_t i = 0; i < glide.size(); ++i) (*glide[i].navi)[0] = 0.0016f * static_cast<float>(i * i);
    CHECK(chop::Judge(glide).step_uneven == 0);
}

TEST_CASE("fix-navi-form-choppy-0144: bursts start over 2 m/s, run 90 frames, 2 a form and 6 a session") {
    chop::Burst b;
    CHECK_FALSE(b.Wants(1.9f));
    CHECK_FALSE(b.Wants(std::numeric_limits<float>::quiet_NaN()));
    CHECK(b.Wants(2.5f));
    int lines = 0, verdicts = 0;
    auto one = [&] {
        for (std::size_t i = 0; i < chop::kFrames; ++i) {
            REQUIRE(b.Wants(i == 0 ? 3.0f : 0.0f));  // once started, every frame in a row
            const auto out = b.Add(ChopFrame(static_cast<int>(i)), "Wolfos");
            lines += static_cast<int>(out.lines.size());
            if (out.verdict) ++verdicts;
        }
    };
    one();
    CHECK(lines == 10);  // 9 frame lines + the verdict
    CHECK(verdicts == 1);
    CHECK_FALSE(b.Running());
    one();
    CHECK_FALSE(b.Wants(9.0f));  // 2 a form
    for (int f = 0; f < 4; ++f) {
        b.NewForm();
        CHECK(b.Wants(9.0f));
        one();
    }
    CHECK(b.SessionBursts() == 6);
    b.NewForm();
    CHECK_FALSE(b.Wants(9.0f));  // 6 a session
    // a swap drops a burst in flight
    chop::Burst c;
    c.Add(ChopFrame(0), "Wolfos");
    CHECK(c.Running());
    c.NewForm();
    CHECK_FALSE(c.Running());
}

TEST_CASE("fix-navi-form-choppy-0144: the frame lines are compact (10 frames) and name unread values") {
    chop::Burst b;
    std::vector<std::string> lines;
    for (int i = 0; i < 10; ++i) {
        auto s = ChopFrame(i);
        if (i == 3) s.navi.reset();
        if (i == 4) s.manager = false;
        if (i == 5) s.put.reset();
        for (auto& l : b.Add(s, "Wolfos").lines) lines.push_back(l);
    }
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("navi chop: burst 1 f 0-9") == 0);
    CHECK(lines[0].find("[n ? f 0.48") != std::string::npos);
    CHECK(lines[0].find(" m ?]") != std::string::npos);
    CHECK(lines[0].find(" p ? m 3/15 F 90]") != std::string::npos);
}

TEST_CASE("fix-navi-form-choppy-0144: a fix is on only for the causes a burst of the kind showed") {
    chop::Fixes fx;
    CHECK_FALSE(fx.Take(chop::Judge(ChopRun())));
    CHECK_FALSE(fx.mode);
    CHECK_FALSE(fx.facing);
    CHECK_FALSE(fx.live_root);
    chop::Verdict s1;
    s1.mode_changed = 4;
    CHECK(fx.Take(s1));
    CHECK(fx.mode);
    CHECK_FALSE(fx.facing);
    CHECK_FALSE(fx.Take(s1));  // already on
    chop::Verdict s3;
    s3.step_uneven = 9;
    CHECK_FALSE(fx.Take(s3));  // S3 has no fix here (a design round)
    // the rest mode: the player's mode with the form still and no override
    auto s = ChopFrame(0);
    fx.NoteRest(5.0f, s);
    CHECK_FALSE(fx.rest_mode);
    fx.NoteRest(0.1f, s);
    CHECK(fx.rest_mode == 3u);
    s.player_mode = 0;  // not in the game's table
    fx.NoteRest(0.0f, s);
    CHECK(fx.rest_mode == 3u);
    s.player_mode = 7;
    s.mode = 3;  // an override is set (ours or the game's): not her own rest mode
    fx.NoteRest(0.0f, s);
    CHECK(fx.rest_mode == 3u);
}

TEST_CASE("fix-navi-form-choppy-0144: a hold takes only a free field, keeps it, puts back only what is still ours") {
    using H = chop::Hold<1>;
    H h;
    // nothing wanted, not ours: nothing
    CHECK_FALSE(h.Frame(std::nullopt, H::Words{15}, true).store);
    // the field unread: nothing, also with a want
    CHECK_FALSE(h.Frame(H::Words{3}, std::nullopt, true).store);
    // the game's own value: hands off
    CHECK_FALSE(h.Frame(H::Words{3}, H::Words{6}, false).store);
    CHECK_FALSE(h.Ours());
    // free: taken
    auto o = h.Frame(H::Words{3}, H::Words{15}, true);
    REQUIRE(o.store);
    CHECK((*o.store)[0] == 3u);
    CHECK(o.taken);
    CHECK(h.Ours());
    // still ours, same want: no store
    CHECK_FALSE(h.Frame(H::Words{3}, H::Words{3}, false).store);
    // let go: what it read when taken
    o = h.Frame(std::nullopt, H::Words{3}, false);
    REQUIRE(o.store);
    CHECK((*o.store)[0] == 15u);
    CHECK(o.given);
    CHECK_FALSE(h.Ours());
    // the game wrote over ours: lost, no put back
    h.Frame(H::Words{3}, H::Words{15}, true);
    o = h.Frame(std::nullopt, H::Words{8}, false);
    CHECK(o.lost);
    CHECK_FALSE(o.store);
    // a scene load's own reset reads free again: taken again the same frame
    h.Frame(H::Words{3}, H::Words{15}, true);
    o = h.Frame(H::Words{3}, H::Words{15}, true);
    CHECK(o.lost);
    CHECK(o.taken);
    // a refused store / a new manager: nothing of ours
    h.Refused();
    CHECK_FALSE(h.Frame(std::nullopt, H::Words{3}, false).store);
}

TEST_CASE("fix-navi-form-choppy-0144: the facing pair follows the form's turn, NaN back at the end") {
    using H = chop::Hold<2>;
    std::array<float, 9> rows{};
    rows[2] = 3.0f;
    rows[8] = 4.0f;
    const auto w = chop::FacingWords(rows);
    REQUIRE(w);
    CHECK(chop::Bits((*w)[0]) == doctest::Approx(0.6f));
    CHECK(chop::Bits((*w)[1]) == doctest::Approx(0.8f));
    CHECK_FALSE(chop::FacingWords(std::array<float, 9>{}));
    rows[2] = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(chop::FacingWords(rows));
    H h;
    const H::Words none{chop::kFacingNone, chop::Word(0.25f)};
    auto o = h.Frame(*w, none, true);
    REQUIRE(o.store);
    // turned: a new store each frame while still ours
    const H::Words turned{chop::Word(0.0f), chop::Word(1.0f)};
    o = h.Frame(turned, *w, false);
    REQUIRE(o.store);
    CHECK(*o.store == turned);
    // the end: NaN (and +0x107c as it was) back
    o = h.Frame(std::nullopt, turned, false);
    REQUIRE(o.store);
    CHECK(*o.store == none);
    // the game's own pair (not NaN, not ours) is never written over
    const H::Words game{chop::Word(0.5f), chop::Word(0.5f)};
    CHECK_FALSE(h.Frame(*w, game, false).store);
}

TEST_CASE("fix-navi-form-choppy-0144: the target fix reads the form actor's own root at the call, else the placement") {
    PosMemory m;
    Slot(m, kSlot, kActorSlot, kPlayer, kOwn);
    const std::array<float, 3> link{10.35f, 0, 0};
    for (std::uint64_t p : kSlotPoints) m.Put(kSlot + p, link);
    constexpr std::uint64_t kForm = 0x40000;
    m.Put(kForm + addr::kActorPosition, std::array<float, 3>{10.1f, 0, 0});
    OwnFormPlace form;
    form.link_id = kOwn;
    form.root = {9.0f, 0, 0};
    form.placed_count = 1;
    form.placed[0] = OwnFormPlaced{link, {10.0f, 0, 0}};
    form.actor = kForm;
    const auto read = [&m](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); };
    const auto write = [&m](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); };
    // off (no burst showed it): the placement's form root, no read of the actor
    Held held;
    REQUIRE(EnterOwnForm(read, write, kSlot, form, held));
    CHECK(held.points_put[0][0] == doctest::Approx(10.0f));
    Leave(read, write, held);
    // on: the actor's own root
    form.live_root = true;
    REQUIRE(EnterOwnForm(read, write, kSlot, form, held));
    CHECK(held.points_put[0][0] == doctest::Approx(10.1f));
    CHECK(held.placed);
    Leave(read, write, held);
    // on but unreadable: the placement again
    form.actor = 0x50000;
    REQUIRE(EnterOwnForm(read, write, kSlot, form, held));
    CHECK(held.points_put[0][0] == doctest::Approx(10.0f));
    Leave(read, write, held);
}

TEST_CASE("fix-navi-form-choppy-0144: the own-form publish carries the actor and the target fix flag") {
    OwnForm f;
    f.Publish(kOwn, {1, 2, 3});
    auto g = f.Get();
    REQUIRE(g);
    CHECK(g->actor == 0);
    CHECK_FALSE(g->live_root);
    f.Publish(kOwn, {1, 2, 3}, 0x1234, true);
    g = f.Get();
    REQUIRE(g);
    CHECK(g->actor == 0x1234);
    CHECK(g->live_root);
    f.Publish(kOwn, {1, 2, 3}, 0, true);  // no actor: never on
    CHECK_FALSE(f.Get()->live_root);
    FollowSeen seen;
    CHECK_FALSE(seen.LastPut());
    seen.Note({1, 1, 1}, {2, 2, 2});
    REQUIRE(seen.LastPut());
    CHECK((*seen.LastPut())[0] == 2.0f);
    seen.Take();
    CHECK(seen.LastPut());  // the counts' Take leaves it
}
