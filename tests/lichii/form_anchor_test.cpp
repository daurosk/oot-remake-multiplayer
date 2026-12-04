// Row 342 P-ANCHOR: our Link under the player's enemy form (coop_form_anchor.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_boss_native.h"
#include "coop_form_anchor.h"
#include "coop_puppet.h"

using namespace CoopFormAnchor;

// PhiveConfig LayerHitMaskEntityCollection values (coop_form_anchor.h addr::kLayerCharacter).
constexpr std::uint64_t kDefaultMask = 0x3fffff;     // Default: all 22 entity layers
constexpr std::uint64_t kHitOnlyPlayer = 0x208008;   // HitOnlyPlayer: no Character bit
constexpr std::uint64_t kFilterWaterChar = 0x38bedf;  // FilterWaterCharacter (Link's PlayerWeight)

TEST_CASE("form anchor: entity bodies off the Character layer and back (the layer-mask node's rules)") {
    static_assert(addr::kCharacterBit == 0x10);
    static_assert((kDefaultMask & addr::kCharacterBit) != 0 && (kFilterWaterChar & addr::kCharacterBit) != 0);
    static_assert((kHitOnlyPlayer & addr::kCharacterBit) == 0);
    EntityOff off;
    const std::vector<EntityOff::Body> now{
        {0xa0, kDefaultMask, true}, {0xb0, kDefaultMask, false}, {0xc0, kHitOnlyPlayer, true}, {0xd0, 0, true}};
    const auto calls = off.Off(now);
    // Unsettled (a change pending), no-Character and no-layer bodies left alone.
    REQUIRE(calls.size() == 1);
    // Only the Character bit cleared: ground, Player-only checks (floor switches) and the rest kept.
    CHECK(calls[0] == EntityOff::Set{0xa0, 0x3fffef});
    CHECK(off.Kept() == 1);
    // The game turned it on again with another mask: that newer mask is the one given back.
    const auto again = off.Off({{0xa0, kFilterWaterChar, true}});
    REQUIRE(again.size() == 1);
    CHECK(again[0] == EntityOff::Set{0xa0, kFilterWaterChar & ~addr::kCharacterBit});
    // Leaving: given back only to a body still listed and still at the mask we set.
    const auto back = off.Back({{0xa0, kFilterWaterChar & ~addr::kCharacterBit, true}});
    REQUIRE(back.size() == 1);
    CHECK(back[0] == EntityOff::Set{0xa0, kFilterWaterChar});
    CHECK(off.Kept() == 0);
    off.Off({{0xa0, kDefaultMask, true}});
    CHECK(off.Back({{0xa0, 0x9, true}}).empty());  // the game set its own mask in between: kept as the game's
    off.Off({{0xa0, kDefaultMask, true}});
    CHECK(off.Back({}).empty());  // the body went: never a call on it
}

// design-forms-0433 F4 (row 476): our form's own entity bodies off the Player layer (bit 3); Link's instance unchanged.
TEST_CASE("form anchor: forms-0433 F4, the form's entity bodies off the Player layer") {
    static_assert(addr::kPlayerBit == 0x8);
    static_assert((kHitOnlyPlayer & addr::kPlayerBit) != 0);
    EntityOff form{addr::kPlayerBit};
    CHECK(form.Bit() == addr::kPlayerBit);
    const auto calls = form.Off({{0xa0, kHitOnlyPlayer, true}, {0xb0, kDefaultMask, true}, {0xc0, 0, true}});
    REQUIRE(calls.size() == 2);
    CHECK(calls[0] == EntityOff::Set{0xa0, 0x208000});
    CHECK(calls[1] == EntityOff::Set{0xb0, 0x3ffff7});  // (the mask 0 body: none)
    CHECK(form.Kept() == 2);
    // Every frame: a mask the game wrote back is cleared again; one already off asks nothing.
    CHECK(form.Off({{0xa0, 0x208000, true}}).empty());
    REQUIRE(form.Off({{0xa0, kHitOnlyPlayer, true}}).size() == 1);
    // Link's instance: still the Character bit only.
    EntityOff link;
    CHECK(link.Bit() == addr::kCharacterBit);
    const auto l = link.Off({{0xa0, kHitOnlyPlayer, true}, {0xb0, kDefaultMask, true}});
    REQUIRE(l.size() == 1);
    CHECK(l[0] == EntityOff::Set{0xb0, 0x3fffef});
}

TEST_CASE("form anchor: the controller's Free move state is asked, kept and given back") {
    using Do = MoveState::Do;
    MoveState m;
    CHECK(m.Step(true, std::nullopt) == Do::none);  // unread: nothing done
    CHECK(m.Step(true, addr::kStateGround) == Do::free);
    CHECK(m.Step(true, addr::kStateFree) == Do::none);
    CHECK(m.Step(true, 1) == Do::free);  // the game changed it back: asked again
    CHECK(m.Step(false, addr::kStateFree) == Do::back);
    CHECK(m.Step(false, addr::kStateFree) == Do::none);  // (once)
    // Free before our first ask: the game's own, never given back by us.
    CHECK(m.Step(true, addr::kStateFree) == Do::none);
    CHECK(m.Step(false, addr::kStateFree) == Do::none);
    // Ours but the game changed it itself before we left: left as the game set it.
    CHECK(m.Step(true, addr::kStateGround) == Do::free);
    CHECK(m.Step(false, 1) == Do::none);
}

TEST_CASE("form anchor: the fake node gives the Free node's functions our actor") {
    const std::uint64_t at = 0x9000, actor = 0x1234;
    const auto n = FakeNode::Build(at, actor);
    auto get = [&](std::uint64_t a) {
        std::uint64_t v = 0;
        REQUIRE(a >= at);
        REQUIRE(a - at + 8 <= n.size());
        std::memcpy(&v, n.data() + (a - at), 8);
        return v;
    };
    // [[[node+8]+8]+0x1f0] (main+0x2791100 / main+0x2791210)
    CHECK(get(get(get(at + 8) + 8) + addr::kNodeActor) == actor);
    // node+0x18 (u32) and node+0x1f (byte), written by the function, are inside the block and not on a pointer.
    CHECK(0x1f < 0x40);
}

namespace {
struct Mem final : CoopPuppet::Guest {
    std::map<std::uint64_t, std::uint8_t> bytes;  // unwritten bytes read as 0
    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(a + i);
            o[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) {
            bytes[a + i] = p[i];
        }
        return true;
    }
    template <class T>
    void Put(std::uint64_t a, T v) {
        Write(a, &v, sizeof v);
    }
    template <class T>
    T Get(std::uint64_t a) {
        T v{};
        Read(a, &v, sizeof v);
        return v;
    }
};

constexpr std::uint64_t kMain = 0x7100000000ull;
constexpr std::uint64_t kLink = 0x1000, kForm = 0xf000;
constexpr std::uint64_t kEntity = 0xa000, kEntityPending = 0xb000, kSensor = 0xc000;
constexpr std::uint64_t kMachine = 0x8200, kValue = 0x7200, kBlock = 0x9000;

// Our Link as the game lays him out (coop_form_anchor.h addr): one group of two entity bodies (one with a change
// pending), one sensor body in the no-hit map, his controller on the ground.
void Lay(Mem& g) {
    g.Put<std::uint64_t>(kLink + CoopBossNative::addr::kActorComponents, 0x2000);
    g.Put<std::uint64_t>(0x2000 + addr::kComponentPhysics, 0x3000);
    g.Put<std::uint64_t>(0x3000 + addr::kPhysicsBodies, 0x4000);
    g.Put<std::int32_t>(0x4000 + addr::kEntityCount, 1);
    g.Put<std::uint64_t>(0x4000 + addr::kEntityList, 0x5000);
    g.Put<std::uint64_t>(0x5000, 0x5100);
    g.Put<std::uint64_t>(0x5108, 0x5200);
    g.Put<std::int32_t>(0x5210, 2);
    g.Put<std::uint64_t>(0x5218, 0x5300);
    g.Put<std::uint64_t>(0x5308, kEntity);
    g.Put<std::uint64_t>(0x5320, kEntityPending);
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask);
    g.Put<std::uint64_t>(kEntityPending + addr::kBodyMask, kDefaultMask);
    g.Put<std::uint64_t>(kEntityPending + addr::kBodyPendingA, 1);
    g.Put<std::int32_t>(0x4000 + addr::kSensorCount, 1);
    g.Put<std::uint64_t>(0x4000 + addr::kSensorList, 0x6000);
    g.Put<std::uint64_t>(0x6000, 0x6100);
    g.Put<std::uint64_t>(0x6108, 0x6200);
    g.Put<std::int32_t>(0x6210, 1);
    g.Put<std::uint64_t>(0x6218, 0x6300);
    g.Put<std::uint64_t>(0x6308, kSensor);
    g.Put<std::uint64_t>(kSensor + addr::kBodyMask, 0xff);  // (a sensor: never touched)
    g.Put<std::uint64_t>(0x2000 + CoopBossNative::addr::kComponentNoHit, 0x7000);
    g.Put<std::uint64_t>(0x7000 + CoopBossNative::addr::kNoHitKeys, 0x7100);
    g.Put<std::uint64_t>(0x7000 + CoopBossNative::addr::kNoHitValues, kValue);
    g.Put<std::int32_t>(0x7000 + CoopBossNative::addr::kNoHitSlots, 1);
    g.Put<std::uint64_t>(0x7100, kSensor);
    g.Put<std::uint64_t>(0x4000 + addr::kCct, 0x8000);
    g.Put<std::uint64_t>(0x8000 + addr::kCctController, 0x8100);
    g.Put<std::uint64_t>(0x8100 + addr::kControllerStates, kMachine);
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateGround);
    g.Put<std::uint32_t>(kLink + 0x4ac, 0x00810001);
}

std::vector<CoopPuppet::Call> Frame(Mem& g, Anchor& a, std::uint64_t form, const std::array<float, 3>& at) {
    a.Begin(g, kMain, kLink, form, at);
    std::vector<CoopPuppet::Call> out;
    for (int i = 0; i < 32; ++i) {
        const auto c = a.Next(g);
        if (!c) {
            break;
        }
        out.push_back(*c);
        a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
    }
    return out;
}
}  // namespace

TEST_CASE("form anchor: a spell in a form, frame by frame") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    const std::array<float, 3> at{1.0f, 2.0f, 3.0f};

    // Frame 1: no-hit on the sensor, the settled entity body's layers off (the sensor body never), the node block,
    // Free, then Link on the form's place.
    auto calls = Frame(g, a, kForm, at);
    REQUIRE(calls.size() == 5);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[0].x[0] == kSensor);
    CHECK(calls[0].x[1] == 1);
    CHECK(calls[1].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[1].x[0] == kEntity);
    CHECK(calls[1].x[1] == (kDefaultMask & ~addr::kCharacterBit));
    CHECK(calls[2].function == kMain + CoopBossNative::addr::kMalloc);
    CHECK(calls[2].x[0] == FakeNode::kSize);
    CHECK(calls[3].function == kMain + addr::kFreeEnter);
    CHECK(calls[3].x[0] == kBlock);
    CHECK(g.Get<std::uint64_t>(g.Get<std::uint64_t>(g.Get<std::uint64_t>(kBlock + 8) + 8) + addr::kNodeActor) ==
          kLink);
    CHECK(calls[4].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(calls[4].x[0] == kLink);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 4) == 2.0f);  // the form's height, nothing added
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == 0u);
    CHECK(a.Hidden());

    // The game applied it all: frame 2 only puts Link on the form's place again.
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask & ~addr::kCharacterBit);
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateFree);
    calls = Frame(g, a, kForm, {4.0f, 5.0f, 6.0f});
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == 4.0f);

    // The form went: everything of ours given back, Link not moved.
    calls = Frame(g, a, 0, {});
    REQUIRE(calls.size() == 3);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[0].x[1] == 0);
    CHECK(calls[1].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[1].x[0] == kEntity);
    CHECK(calls[1].x[1] == kDefaultMask);
    CHECK(calls[2].function == kMain + addr::kFreeLeave);
    CHECK(calls[2].x[0] == kBlock);
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == CoopEnemyForms::BodyHide::kBits);
    CHECK_FALSE(a.Hidden());
    CHECK(g.Get<std::uint32_t>(kValue) == 0u);

    // Plain Link afterwards: no call at all.
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateGround);
    CHECK(Frame(g, a, 0, {}).empty());
}

TEST_CASE("form anchor: Link gone or no game: never a call on his old bodies") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    REQUIRE_FALSE(Frame(g, a, kForm, {}).empty());
    a.Begin(g, kMain, 0, kForm, {});
    CHECK_FALSE(a.Next(g));
    a.Begin(g, 0, kLink, kForm, {});
    CHECK_FALSE(a.Next(g));
    // Back with a Link (the same address, a new spell): nothing of ours on him, so leaving gives nothing back.
    a.Begin(g, kMain, kLink, 0, {});
    CHECK_FALSE(a.Next(g));
}

TEST_CASE("form anchor: a new game drops the old game's node block (never written or called again)") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    auto calls = Frame(g, a, kForm, {});
    REQUIRE(calls.size() == 5);
    CHECK(calls[3].x[0] == kBlock);  // the block from the first game's malloc
    // No game, then a game again (the same Link address; the new game's Link fresh: his no-hit value 0, his layers
    // all on, his controller on the ground).
    a.Begin(g, 0, kLink, kForm, {});
    CHECK_FALSE(a.Next(g));
    g.Put<std::uint32_t>(kValue, 0);
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask);
    calls = Frame(g, a, kForm, {});
    REQUIRE(calls.size() == 5);
    CHECK(calls[2].function == kMain + CoopBossNative::addr::kMalloc);  // a new block asked first
    CHECK(calls[3].function == kMain + addr::kFreeEnter);
    // A game at another main: the same, before any Free call.
    a.Begin(g, kMain + 0x100000, kLink, kForm, {});
    bool malloc_first = false;
    for (int i = 0; i < 32; ++i) {
        const auto c = a.Next(g);
        if (!c) {
            break;
        }
        if (c->function == kMain + 0x100000 + CoopBossNative::addr::kMalloc) {
            malloc_first = true;
        }
        CHECK(c->function != kMain + 0x100000 + addr::kFreeEnter);  // (no block yet: the malloc answer is 0 below)
        a.Answer(0);
    }
    CHECK(malloc_first);
}

TEST_CASE("form anchor: our lock-on on our own form is seen and logged (case B), never written") {
    CHECK(SelfLock(0x42, 0x42));
    CHECK_FALSE(SelfLock(0x42, 0x43));
    CHECK_FALSE(SelfLock(addr::kNoLock, addr::kNoLock));  // no lock and an unread form id: never a self lock
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    constexpr std::uint64_t kManager = 0xd000;
    g.Put<std::uint64_t>(kMain + addr::kLockManagerSlot, kManager);
    g.Put<std::uint32_t>(kForm + addr::kActorId, 0x42);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x77);  // a lock on someone else
    const auto calls = Frame(g, a, kForm, {});
    auto locked = [&] {
        return std::count_if(said.begin(), said.end(),
                             [](const std::string& s) { return s.find("lock-on is on our own form") != s.npos; });
    };
    CHECK(locked() == 0);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x42);
    const auto with_lock = Frame(g, a, kForm, {});
    CHECK(locked() == 1);
    Frame(g, a, kForm, {});
    CHECK(locked() == 1);  // logged once, not every frame
    // Read only: the same calls as without a lock, and the lock left as the game set it.
    for (const auto& c : with_lock) {
        CHECK(c.function != kMain + 0x2bc440);
    }
    CHECK(g.Get<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId) == 0x42u);
    (void)calls;
}

// design-forms-control-452 P1: the forms caller drives the Anchor through FirstAnchor, as Caller::Next does: every
// Anchor call of the frame first (its answers back to it), then the caller's own; the caller never places Link.
namespace {
constexpr std::uint64_t kOwnCall = kMain + 0x777000;  // (stands for the caller's request block / move)

std::vector<CoopPuppet::Call> CallerFrame(Mem& g, Anchor& a, FirstAnchor& first, std::uint64_t form) {
    a.Begin(g, kMain, kLink, form, {7.0f, 8.0f, 9.0f});
    std::vector<CoopPuppet::Call> out;
    bool own_done = false;
    for (int i = 0; i < 32; ++i) {
        std::optional<CoopPuppet::Call> c = first.Next(g);
        if (!c && form != 0 && !own_done) {
            own_done = true;
            CoopPuppet::Call own;
            own.function = kOwnCall;
            c = own;
        }
        if (!c) {
            break;
        }
        out.push_back(*c);
        const std::uint64_t result = c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0;
        const bool anchors = first.Answered(result);
        CHECK(anchors == (c->function != kOwnCall));
    }
    return out;
}
}  // namespace

TEST_CASE("form anchor: the forms caller's order (the Anchor's calls first, then the move, and Back first on leaving)") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    FirstAnchor first(a);

    auto calls = CallerFrame(g, a, first, kForm);
    REQUIRE(calls.size() == 6);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[2].function == kMain + CoopBossNative::addr::kMalloc);
    CHECK(calls[3].function == kMain + addr::kFreeEnter);
    CHECK(calls[3].x[0] == kBlock);  // (the malloc's answer went to the Anchor)
    CHECK(calls[4].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(calls[5].function == kOwnCall);  // the move last
    // Exactly one placement a frame, and it is the Anchor's.
    CHECK(std::count_if(calls.begin(), calls.end(), [](const CoopPuppet::Call& c) {
              return c.function == kMain + CoopPuppet::addr::kSetMatrix;
          }) == 1);
    CHECK(std::count_if(said.begin(), said.end(),
                        [](const std::string& s) { return s.rfind("anchor: on (1 entity bodies", 0) == 0; }) == 1);

    // The form ends: the Anchor's Back calls, nothing of the caller's.
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask & ~addr::kCharacterBit);
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateFree);
    calls = CallerFrame(g, a, first, 0);
    REQUIRE(calls.size() == 3);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[2].function == kMain + addr::kFreeLeave);
    CHECK(std::count_if(said.begin(), said.end(), [](const std::string& s) {
              return s.rfind("anchor: off (1 of 1 masks given back, move state back to the ground next", 0) == 0;
          }) == 1);
}

TEST_CASE("form anchor: a failed read is named once a spell") {
    Mem g;  // (nothing laid out: no bodies, no controller)
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    Frame(g, a, kForm, {});
    Frame(g, a, kForm, {});
    auto named = [&](const char* what) {
        return std::count_if(said.begin(), said.end(), [&](const std::string& s) {
            return s.rfind("anchor: could not read our Link's ", 0) == 0 && s.find(what) != s.npos;
        });
    };
    CHECK(named("sensor bodies") == 1);
    CHECK(named("entity bodies") == 1);
    CHECK(named("move state") == 1);
}

TEST_CASE("form anchor: the lock-on target for the form's aim, never our own form") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    constexpr std::uint64_t kManager = 0xd000;
    g.Put<std::uint64_t>(kMain + addr::kLockManagerSlot, kManager);
    g.Put<std::uint32_t>(kForm + addr::kActorId, 0x42);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, addr::kNoLock);
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // no lock
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x77);
    Frame(g, a, kForm, {});
    CHECK(a.LockTarget() == 0x77u);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x42);
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // our own form: ignored
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x77);
    Frame(g, a, 0, {});
    CHECK_FALSE(a.LockTarget());  // no form: not read
}

TEST_CASE("form anchor: Link takes the form's rotation rows with its place (P3 facing), never non-finite ones") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    std::array<float, 9> rows{0, 0, 1, 0, 1, 0, -1, 0, 0};
    a.Begin(g, kMain, kLink, kForm, {1, 2, 3}, rows);
    bool placed = false;
    for (int i = 0; i < 32; ++i) {
        const auto c = a.Next(g);
        if (!c) break;
        if (c->function == kMain + CoopPuppet::addr::kSetMatrix) {
            placed = true;
            for (int k = 0; k < 9; ++k) {  // written before the setter call
                CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorRotation + 4 * k) == rows[k]);
            }
        }
        a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
    }
    CHECK(placed);
    // NaN rows: the place only, the rotation left as it is.
    std::array<float, 9> bad = rows;
    bad[4] = std::nanf("");
    g.Put<float>(kLink + CoopPuppet::addr::kActorRotation + 16, 0.5f);
    a.Begin(g, kMain, kLink, kForm, {1, 2, 3}, bad);
    for (int i = 0; i < 32; ++i) {
        const auto c = a.Next(g);
        if (!c) break;
        a.Answer(0);
    }
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorRotation + 16) == 0.5f);
}

// design-form-move P1 (1): the Anchor writes Link only: the form's place, rows and bodies are never written.
TEST_CASE("form move P1: the Anchor puts Link on the form's place and rows and writes nothing to the form") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    const std::array<float, 9> rows{0, 0, 1, 0, 1, 0, -1, 0, 0};
    std::map<std::uint64_t, std::uint8_t> form_before;
    for (std::uint64_t i = 0; i < 0x400; ++i) {
        g.bytes[kForm + i] = static_cast<std::uint8_t>(i * 7);
    }
    form_before = g.bytes;
    for (int frame = 0; frame < 3; ++frame) {
        a.Begin(g, kMain, kLink, kForm, {7.0f, 1.0f, -2.0f}, rows);
        for (int i = 0; i < 32; ++i) {
            const auto c = a.Next(g);
            if (!c) {
                break;
            }
            CHECK(c->x[0] != kForm);  // (no call on the form either)
            a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
        }
    }
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == 7.0f);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8) == -2.0f);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorRotation + 8) == 1.0f);
    for (std::uint64_t i = 0; i < 0x400; ++i) {
        CAPTURE(i);
        CHECK(g.bytes[kForm + i] == form_before[kForm + i]);
    }
}

// design-form-move P1 (7), N3: "anchor: Link off the body before the set" at the form's end.
TEST_CASE("form move P1: the Anchor logs how far Link was off the body before each set, at the form's end") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    Frame(g, a, kForm, {0.0f, 0.0f, 0.0f});  // set Link on (0, 0, 0)
    CHECK(a.GapNow().frames == 0);            // (no set before the first frame)
    Frame(g, a, kForm, {0.3f, 0.0f, 0.4f});   // the body walked 0.5 m: Link was 0.5 m off before this set
    CHECK(a.GapNow().frames == 1);
    CHECK(a.GapNow().max_m == doctest::Approx(0.5f));
    Frame(g, a, 0, {});
    bool line = false;
    for (const auto& s : said) {
        line = line || s.find("anchor: Link off the body before the set: mean 0.50 m, max 0.50 m over 1 frames") !=
                           std::string::npos;
    }
    CHECK(line);
    CHECK(a.GapNow().frames == 0);
}

TEST_CASE("form anchor: the form's sensor layers are logged once per form, as the game's layer setter reads them") {
    // design-form-attack A1 step 4 (f_71008d53c0: pending bit 12 -> [[body+0x60]+0x90], else [[body+0x150]+8] & 0x3f),
    // logged from Anchor::Hide (read only: the form's bodies are never called on, design-form-move P1).
    Mem g;
    Lay(g);
    constexpr std::uint64_t kTgt = 0x1c000, kAtk = 0x1d000, kAtkPending = 0x1e000;
    // The form's sensor list as SensorBodiesOf walks it: one group of three sensor bodies.
    g.Put<std::uint64_t>(kForm + CoopBossNative::addr::kActorComponents, 0x40000);
    g.Put<std::uint64_t>(0x40000 + addr::kComponentPhysics, 0x41000);
    g.Put<std::uint64_t>(0x41000 + addr::kPhysicsBodies, 0x42000);
    g.Put<std::int32_t>(0x42000 + addr::kSensorCount, 1);
    g.Put<std::uint64_t>(0x42000 + addr::kSensorList, 0x43000);
    g.Put<std::uint64_t>(0x43000, 0x43100);
    g.Put<std::uint64_t>(0x43108, 0x43200);
    g.Put<std::int32_t>(0x43210, 3);
    g.Put<std::uint64_t>(0x43218, 0x43300);
    g.Put<std::uint64_t>(0x43308, kTgt);
    g.Put<std::uint64_t>(0x43320, kAtk);
    g.Put<std::uint64_t>(0x43338, kAtkPending);
    g.Put<std::uint64_t>(kTgt + addr::kBodyLayerInfo, 0x30000);
    g.Put<std::uint32_t>(0x30000 + addr::kBodyLayerInfoLayer, 0x1c2);  // Player (2), high bits not the layer
    g.Put<std::uint64_t>(kAtk + addr::kBodyLayerInfo, 0x30100);
    g.Put<std::uint32_t>(0x30100 + addr::kBodyLayerInfoLayer, addr::kLayerPlayerAttack);
    g.Put<std::uint64_t>(kAtkPending + addr::kBodyLayerInfo, 0x30200);
    g.Put<std::uint32_t>(0x30200 + addr::kBodyLayerInfoLayer, addr::kLayerEnemyAttack);  // (the old layer)
    g.Put<std::uint64_t>(kAtkPending + addr::kBodyPendingB, 0x31000);
    g.Put<std::uint64_t>(0x31000 + addr::kBodyPendingFlags, addr::kBodyPendingLayerBit);
    g.Put<std::uint32_t>(0x31000 + addr::kBodyPendingLayer, addr::kLayerPlayerAttack);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    for (const auto& c : Frame(g, a, kForm, {1.0f, 2.0f, 3.0f})) {
        CHECK(c.x[0] != kTgt);
        CHECK(c.x[0] != kAtk);
        CHECK(c.x[0] != kAtkPending);
    }
    Frame(g, a, kForm, {1.0f, 2.0f, 3.0f});
    const std::string want =
        "follow: the form's sensor layers: 2 7 7 (2 attack sensors on PlayerAttack, 1 target sensors on Player)";
    CHECK(std::count(said.begin(), said.end(), want) == 1);
    // another form (none, then this one again): logged again for it
    Frame(g, a, 0, {});
    Frame(g, a, kForm, {1.0f, 2.0f, 3.0f});
    CHECK(std::count(said.begin(), said.end(), want) == 2);
}

TEST_CASE("form follow: a sensor left on EnemyAttack or Enemy is named in the layers line") {
    CHECK(SensorLayersLine({3, 8, 7, 2}) ==
          "follow: the form's sensor layers: 3 8 7 2 (1 attack sensors on PlayerAttack, 1 target sensors on Player; "
          "still on EnemyAttack 1, on Enemy 1: the pack's edit did not reach them)");
    CHECK(SensorLayersLine({}) ==
          "follow: the form's sensor layers: (0 attack sensors on PlayerAttack, 0 target sensors on Player)");
}

TEST_CASE("form anchor: form to form (keep_hidden) keeps Link hidden with no form, never hides a shown Link") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    const std::array<float, 3> at{1.0f, 2.0f, 3.0f};
    const auto shown = [&] {
        return (g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == CoopEnemyForms::BodyHide::kBits;
    };
    const auto offs = [&] {
        return std::count_if(said.begin(), said.end(), [](const std::string& s) { return s.rfind("anchor: off", 0) == 0; });
    };
    // keep_hidden with Link shown (no form yet): nothing hidden, no call.
    a.Begin(g, kMain, kLink, 0, at, std::nullopt, true);
    CHECK_FALSE(a.Hidden());
    CHECK_FALSE(a.Next(g));
    CHECK(shown());
    Frame(g, a, kForm, at);  // (a form: Link hidden)
    REQUIRE(a.Hidden());
    REQUIRE_FALSE(shown());
    // The form went while a switch is under way: Link stays hidden, nothing given back, no "anchor: off".
    a.Begin(g, kMain, kLink, 0, at, std::nullopt, true);
    CHECK(a.Hidden());
    CHECK_FALSE(shown());
    a.Begin(g, kMain, kLink, 0, at, std::nullopt, true);
    CHECK(a.Hidden());
    // The next form is live: on as before.
    Frame(g, a, kForm, at);
    CHECK(a.Hidden());
    CHECK(offs() == 0);
    // The switch ended with no form: shown at once.
    a.Begin(g, kMain, kLink, 0, at, std::nullopt, false);
    CHECK_FALSE(a.Hidden());
    CHECK(shown());
}
