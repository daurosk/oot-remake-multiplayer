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
#include "coop_enemy_forms_game.h"
#include "coop_form_anchor.h"
#include "coop_puppet.h"

using namespace CoopFormAnchor;

// PhiveConfig LayerHitMaskEntityCollection values (coop_form_anchor.h addr::kLayerCharacter).
constexpr std::uint64_t kDefaultMask = 0x3fffff;     // Default: all 22 entity layers
constexpr std::uint64_t kHitOnlyPlayer = 0x208008;   // HitOnlyPlayer: no Character bit
constexpr std::uint64_t kFilterWaterChar = 0x38bedf;  // FilterWaterCharacter (Link's PlayerWeight)
// Link's entity bodies' bits off while hidden (fix-form-switch: Character, and Player while F1b is on).
constexpr std::uint64_t kLinkOff = addr::LinkOffBits(addr::kFormPressesSwitches);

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

    // Frame 1: no-hit on the sensor, then (design-fix-492 F1) on both entity bodies (no keys of the map here: set
    // directly), the settled entity body's layers off (the sensor body never), the node block, Free, then Link on the
    // form's place.
    auto calls = Frame(g, a, kForm, at);
    REQUIRE(calls.size() == 7);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[0].x[0] == kSensor);
    CHECK(calls[0].x[1] == 1);
    CHECK(calls[1].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].x[0] == kEntity);
    CHECK(calls[1].x[1] == 1);
    CHECK(calls[2].function == kMain + addr::kNoHitSetter);
    CHECK(calls[2].x[0] == kEntityPending);
    CHECK(calls[2].x[1] == 1);
    CHECK(calls[3].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[3].x[0] == kEntity);
    CHECK(calls[3].x[1] == (kDefaultMask & ~kLinkOff));
    CHECK(calls[4].function == kMain + CoopBossNative::addr::kMalloc);
    CHECK(calls[4].x[0] == FakeNode::kSize);
    CHECK(calls[5].function == kMain + addr::kFreeEnter);
    CHECK(calls[5].x[0] == kBlock);
    CHECK(g.Get<std::uint64_t>(g.Get<std::uint64_t>(g.Get<std::uint64_t>(kBlock + 8) + 8) + addr::kNodeActor) ==
          kLink);
    CHECK(calls[6].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(calls[6].x[0] == kLink);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 4) == 2.0f);  // the form's height, nothing added
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == 0u);
    CHECK(a.Hidden());

    // The game applied it all: frame 2 only puts Link on the form's place again.
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask & ~kLinkOff);
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateFree);
    calls = Frame(g, a, kForm, {4.0f, 5.0f, 6.0f});
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == 4.0f);

    // The form went: everything of ours given back (the entity bodies' no-hit first), Link not moved.
    calls = Frame(g, a, 0, {});
    REQUIRE(calls.size() == 5);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[0].x[0] == kEntity);
    CHECK(calls[0].x[1] == 0);
    CHECK(calls[1].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].x[0] == kEntityPending);
    CHECK(calls[1].x[1] == 0);
    CHECK(calls[2].function == kMain + addr::kNoHitSetter);
    CHECK(calls[2].x[0] == kSensor);
    CHECK(calls[2].x[1] == 0);
    CHECK(calls[3].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[3].x[0] == kEntity);
    CHECK(calls[3].x[1] == kDefaultMask);
    CHECK(calls[4].function == kMain + addr::kFreeLeave);
    CHECK(calls[4].x[0] == kBlock);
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
    REQUIRE(calls.size() == 7);
    CHECK(calls[5].x[0] == kBlock);  // the block from the first game's malloc
    // No game, then a game again (the same Link address; the new game's Link fresh: his no-hit value 0, his layers
    // all on, his controller on the ground).
    a.Begin(g, 0, kLink, kForm, {});
    CHECK_FALSE(a.Next(g));
    g.Put<std::uint32_t>(kValue, 0);
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask);
    calls = Frame(g, a, kForm, {});
    REQUIRE(calls.size() == 7);
    CHECK(calls[4].function == kMain + CoopBossNative::addr::kMalloc);  // a new block asked first
    CHECK(calls[5].function == kMain + addr::kFreeEnter);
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

TEST_CASE("form anchor: a live lock on our own form or our own hidden Link is dropped and logged, never written") {
    CHECK(SelfLock(0x42, 0x42));
    CHECK_FALSE(SelfLock(0x42, 0x43));
    CHECK_FALSE(SelfLock(addr::kNoLock, addr::kNoLock));  // no lock and an unread form id: never a self lock
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    g.Put<std::uint32_t>(kForm + addr::kActorId, 0x42);
    g.Put<std::uint32_t>(kLink + addr::kActorId, 0xbe);
    auto own = [&](const char* what) {
        return std::count_if(said.begin(), said.end(),
                             [&](const std::string& s) { return s.find(std::string("lock-on is on our own ") + what) != s.npos; });
    };
    a.SetLiveLock(0x77u);  // a lock on someone else
    const auto calls = Frame(g, a, kForm, {});
    CHECK(own("form") == 0);
    CHECK(a.LockTarget() == 0x77u);
    a.SetLiveLock(0x42u);
    const auto with_lock = Frame(g, a, kForm, {});
    CHECK(own("form") == 1);
    CHECK_FALSE(a.LockTarget());
    a.SetLiveLock(0x42u);
    Frame(g, a, kForm, {});
    CHECK(own("form") == 1);  // logged once, not every frame
    CHECK_FALSE(a.LockTarget());
    a.SetLiveLock(0xbeu);  // our own hidden Link (game1 7735/9702: what the cursor link named every spell)
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());
    // Read only: the same calls as without a lock, nothing set on any link.
    for (const auto& c : with_lock) {
        CHECK(c.function != kMain + 0x2bc440);
    }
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
    REQUIRE(calls.size() == 8);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].function == kMain + addr::kNoHitSetter);  // (design-fix-492 F1: the two entity bodies)
    CHECK(calls[2].function == kMain + addr::kNoHitSetter);
    CHECK(calls[3].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[4].function == kMain + CoopBossNative::addr::kMalloc);
    CHECK(calls[5].function == kMain + addr::kFreeEnter);
    CHECK(calls[5].x[0] == kBlock);  // (the malloc's answer went to the Anchor)
    CHECK(calls[6].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(calls[7].function == kOwnCall);  // the move last
    // Exactly one placement a frame, and it is the Anchor's.
    CHECK(std::count_if(calls.begin(), calls.end(), [](const CoopPuppet::Call& c) {
              return c.function == kMain + CoopPuppet::addr::kSetMatrix;
          }) == 1);
    CHECK(std::count_if(said.begin(), said.end(),
                        [](const std::string& s) { return s.rfind("anchor: on (1 entity bodies", 0) == 0; }) == 1);

    // The form ends: the Anchor's Back calls, nothing of the caller's.
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask & ~kLinkOff);
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateFree);
    calls = CallerFrame(g, a, first, 0);
    REQUIRE(calls.size() == 5);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].function == kMain + addr::kNoHitSetter);
    CHECK(calls[2].function == kMain + addr::kNoHitSetter);
    CHECK(calls[3].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[4].function == kMain + addr::kFreeLeave);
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

// design-fix-493-2 phase 1: the live lock = Navi LockingOn 1 AND her manager's target id; the cursor link is never
// read (it names our own Link by default: every form was aimed at itself).
TEST_CASE("form anchor: LiveLock needs LockingOn 1 and a Navi target id, nothing else") {
    CHECK_FALSE(LiveLock(std::nullopt, addr::kNoLock));  // LockingOn unread (no Navi, a load)
    CHECK_FALSE(LiveLock(std::nullopt, 0x77));           // ... even with a target id
    CHECK_FALSE(LiveLock(0, addr::kNoLock));
    CHECK_FALSE(LiveLock(0, 0x77));  // Navi still names an old target, but no lock-on now (stale lock)
    CHECK_FALSE(LiveLock(1, addr::kNoLock));
    CHECK(LiveLock(1, 0x77) == 0x77u);
    CHECK(LiveLock(5, 0x77) == 0x77u);  // (a bool property: any non-zero is on)
}

TEST_CASE("form anchor: the lock-on target for the form's aim is the live lock only, never a cursor link id") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    g.Put<std::uint32_t>(kForm + addr::kActorId, 0x42);
    g.Put<std::uint32_t>(kLink + addr::kActorId, 0xbe);
    // The old cursor link place, holding someone: never read any more.
    constexpr std::uint64_t kCursorManager = 0xd000;
    g.Put<std::uint64_t>(kMain + 0x4e24b28, kCursorManager);
    g.Put<std::uint32_t>(kCursorManager + 0xb38 + 0x10, 0x99);
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // no live lock given: no lock (moves go ahead)
    a.SetLiveLock(LiveLock(0, 0x77));
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // Navi target but LockingOn 0: no lock
    a.SetLiveLock(LiveLock(1, 0x77));
    Frame(g, a, kForm, {});
    CHECK(a.LockTarget() == 0x77u);
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // a live lock is one Begin's only: never kept as an old target
    a.SetLiveLock(LiveLock(1, 0x42));
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // our own form
    a.SetLiveLock(LiveLock(1, 0xbe));
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // our own hidden Link
    a.SetLiveLock(LiveLock(1, 0x77));
    Frame(g, a, 0, {});
    CHECK_FALSE(a.LockTarget());  // no form: none
    Frame(g, a, kForm, {});
    CHECK_FALSE(a.LockTarget());  // (and the one given before a no-form frame is not carried over)
}

// design-fix-493-2 10.4 + 11.4: the row 493 phase 2 gate log (read only).
namespace {
constexpr std::uint64_t kRecv = 0x20000, kAll = 0x21000, kLocks = 0x22000;
// Our Link's receiver ([[link+0x270]+0x158]): category 1 at [1, 2) of 3 targets, two lock nodes (one valid record).
void LayRecv(Mem& g) {
    g.Put<std::uint64_t>(0x2000 + 0x158, kRecv);
    g.Put<std::uint16_t>(kRecv + 0x1bc, 0x1);
    g.Put<float>(kRecv + 0x180, 0.0f);
    g.Put<std::int32_t>(kRecv + 0x28, 3);
    g.Put<std::uint64_t>(kRecv + 0x30, kAll);
    const std::int32_t starts[11] = {0, 1, 2, -1, -1, -1, -1, -1, -1, -1, -1};
    for (int i = 0; i < 11; ++i) g.Put<std::int32_t>(kRecv + 0x38 + 4 * i, starts[i]);
    g.Put<std::uint32_t>(kRecv + 0x78, 2);
    g.Put<std::uint64_t>(kRecv + 0x80, kLocks);
    g.Put<std::uint32_t>(kRecv + 0xc8, 3);
    g.Put<std::uint32_t>(kRecv + 0xcc, 1);
    g.Put<std::uint64_t>(kLocks, 0x23000);  // node 0 -> record 0x24000 (valid, state 2)
    g.Put<std::uint64_t>(0x23000, 0x24000);
    g.Put<std::uint16_t>(0x24000 + 0x20, 0x1);
    g.Put<std::uint32_t>(0x24000 + 0x40, 2);
    g.Put<std::uint64_t>(kLocks + 8, 0x23100);  // node 1 -> record 0x24100 (not valid)
    g.Put<std::uint64_t>(0x23100, 0x24100);
    g.Put<std::uint64_t>(kAll + 8, 0x25000);  // all-list entry 1 (category 1) -> record 0x26000 (valid, leaving)
    g.Put<std::uint64_t>(0x25000, 0x26000);
    g.Put<std::uint16_t>(0x26000 + 0x20, 0x1);
    g.Put<std::uint32_t>(0x26000 + 0x40, 4);
}
int Count(const std::vector<std::string>& said, const std::string& what) {
    return static_cast<int>(
        std::count_if(said.begin(), said.end(), [&](const std::string& s) { return s.find(what) != s.npos; }));
}
}  // namespace

TEST_CASE("form anchor: the gate log line reads the receiver's gates, lists and first record") {
    Mem g;
    Lay(g);
    LayRecv(g);
    g.Put<std::uint32_t>(kLink + 0x464, 0x40);
    const std::string l = AttnLine(g, kLink, 3, 2, 4, true);
    CAPTURE(l);
    CHECK(l.rfind("anchor attn: f 3 req464 0x40 flags1bc 0x1 t180 0 all 3 cat1 1 starts 0 1 2 -1 -1 -1 -1 -1 -1 -1 -1 "
                  "lock 2 valid 1 rec0 0x1 st 2 cmd 3 res 1 state 2 nohit 4 placed 1",
                  0) == 0);
    // No lock: rec0 is the first category-1 entry of the all list.
    g.Put<std::uint32_t>(kRecv + 0x78, 0);
    const std::string l2 = AttnLine(g, kLink, -1, std::nullopt, 0, false);
    CAPTURE(l2);
    CHECK(l2.find("lock 0 valid 0 rec0 0x1 st 4 ") != std::string::npos);
    CHECK(l2.find("state - nohit 0 placed 0") != std::string::npos);
    // Category 1 empty (its end = its start): no record.
    g.Put<std::int32_t>(kRecv + 0x38 + 8, 1);
    CHECK(AttnLine(g, kLink, 0, 0, 0, false).find("rec0 - st -") != std::string::npos);
    // No receiver.
    g.Put<std::uint64_t>(0x2000 + 0x158, 0);
    CHECK(AttnLine(g, kLink, 0, 0, 0, false).find(" recv none state 0") != std::string::npos);
}

TEST_CASE("form anchor: the gate log runs f -1..5, every 5th to 70 (owner8 N5 cadence), then every 60th, first 3 spells, request list once on G1") {
    Mem g;
    Lay(g);
    LayRecv(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    const auto spell = [&](int frames) {
        Frame(g, a, 0, {});
        Frame(g, a, 0, {});
        for (int i = 0; i < frames; ++i) Frame(g, a, kForm, {});
    };
    spell(130);
    CHECK(Count(said, "anchor attn: f -1 ") == 1);
    for (const int f : {0, 1, 2, 3, 4, 5, 10, 15, 30, 60, 65, 70, 120}) {
        CAPTURE(f);
        CHECK(Count(said, "anchor attn: f " + std::to_string(f) + " ") == 1);
    }
    CHECK(Count(said, "anchor attn: f 6 ") == 0);
    CHECK(Count(said, "anchor attn: f 75 ") == 0);
    CHECK(Count(said, "anchor attn: f ") == 1 + 6 + 13 + 1);
    CHECK(Count(said, "Link's requests") == 0);  // req464 0: no G1
    // At most 10 every-60 lines a spell; a G1 request mask lists his requests once.
    g.Put<std::uint32_t>(kLink + 0x464, 0x80);
    g.Put<std::uint64_t>(kLink + 0x468, 0x27000);
    g.Put<std::uint32_t>(0x27000 + 0x18, 0x1234);
    g.Put<std::uint32_t>(0x27000 + 0x1c, 0x80);
    said.clear();
    spell(60 * 12 + 1);
    CHECK(Count(said, "anchor attn: f ") == 1 + 6 + 13 + 10);
    CHECK(Count(said, "Link's requests 00001234:00000080") == 1);
    said.clear();
    spell(10);
    CHECK(Count(said, "anchor attn: f ") == 7);
    said.clear();
    spell(10);  // a fourth spell: nothing
    CHECK(Count(said, "anchor attn") == 0);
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
TEST_CASE("form move P1: the Anchor puts Link at the form's place (kLeadM ahead, fix-form-control-0140) and rows and writes nothing to the form") {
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
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(7.0f + addr::kLeadM));  // (facing +x)
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8) == doctest::Approx(-2.0f));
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

// design-fix-492 F1 (rows 492/495/488): Link's entity bodies no-hit while hidden, through his no-hit map's bookkeeping
// for a body that is a key (our bit; a game requester's no-hit never cleared by us), directly for one that is not.
namespace {
constexpr std::uint64_t kEntityValue = 0x7204;  // the map value of kEntity (slot 1) when it is a key

void KeyEntity(Mem& g) {
    g.Put<std::int32_t>(0x7000 + CoopBossNative::addr::kNoHitSlots, 2);
    g.Put<std::uint64_t>(0x7108, kEntity);
}

std::vector<CoopPuppet::Call> NoHits(const std::vector<CoopPuppet::Call>& calls, std::uint64_t flag) {
    std::vector<CoopPuppet::Call> out;
    for (const auto& c : calls) {
        if (c.function == kMain + addr::kNoHitSetter && c.x[0] != kSensor && c.x[1] == flag) {
            out.push_back(c);
        }
    }
    return out;
}

std::size_t Said(const std::vector<std::string>& said, const char* start) {
    return static_cast<std::size_t>(
        std::count_if(said.begin(), said.end(), [&](const std::string& s) { return s.rfind(start, 0) == 0; }));
}
}  // namespace

TEST_CASE("fix-492 F1: Begin sets the flag on every entity body once, leave clears it on every body still there") {
    static_assert(addr::kBodyFlags == 0x70 && addr::kBodyNoHitBit == 0x800);
    Mem g;
    Lay(g);
    KeyEntity(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    auto calls = Frame(g, a, kForm, {});
    auto on = NoHits(calls, 1);
    REQUIRE(on.size() == 2);
    CHECK(on[0].x[0] == kEntity);         // the key: through the map
    CHECK(on[1].x[0] == kEntityPending);  // no key: directly
    CHECK(g.Get<std::uint32_t>(kEntityValue) == CoopEnemyForms::NoHit::kOurBit);
    CHECK(a.EntityNoHitCount() == 2);
    CHECK(Said(said, "anchor: Link's 2 entity bodies no-hit while hidden (1 by his no-hit map, 1 set directly") == 1);
    // Each no-hit call comes before every layer-mask call of the frame.
    std::size_t first_mask = calls.size(), last_no_hit = 0;
    for (std::size_t i = 0; i < calls.size(); ++i) {
        if (calls[i].function == kMain + addr::kLayerMaskSetter) {
            first_mask = std::min(first_mask, i);
        }
        if (calls[i].function == kMain + addr::kNoHitSetter) {
            last_no_hit = i;
        }
    }
    CHECK(last_no_hit < first_mask);

    // A second frame (a second Begin with no leave): nothing set twice. The read-back logs the flags the game landed.
    g.Put<std::uint64_t>(kEntity + addr::kBodyFlags, addr::kBodyNoHitBit);
    g.Put<std::uint64_t>(kEntityPending + addr::kBodyFlags, addr::kBodyNoHitBit | 0x40);
    calls = Frame(g, a, kForm, {});
    CHECK(NoHits(calls, 1).empty());
    CHECK(Said(said, "anchor: Link's entity bodies' no-hit read back after 1 frame: 2 of 2 set") == 1);
    Frame(g, a, kForm, {});
    CHECK(Said(said, "anchor: Link's entity bodies' no-hit read back") == 1);  // (once)

    // Leave: our bit off the key (the setter: ours was all), the direct body's flag off; both before the masks.
    calls = Frame(g, a, 0, {});
    const auto off = NoHits(calls, 0);
    REQUIRE(off.size() == 2);
    CHECK(off[0].x[0] == kEntity);
    CHECK(off[1].x[0] == kEntityPending);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].function == kMain + addr::kNoHitSetter);
    CHECK(g.Get<std::uint32_t>(kEntityValue) == 0u);
    CHECK(Said(said, "anchor: Link's entity bodies hit again (2 of 2)") == 1);
    CHECK(a.EntityNoHitCount() == 0);
}

TEST_CASE("fix-492 F1: leaving never clears a no-hit the game asked for") {
    Mem g;
    Lay(g);
    KeyEntity(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    g.Put<std::uint32_t>(kEntityValue, 1);  // an event's OneshotChangeForceNoHitMode (bit 0) before our form
    auto calls = Frame(g, a, kForm, {});
    auto on = NoHits(calls, 1);
    REQUIRE(on.size() == 1);  // only the direct body: the key was already no-hit (the value was not 0)
    CHECK(on[0].x[0] == kEntityPending);
    CHECK(g.Get<std::uint32_t>(kEntityValue) == (CoopEnemyForms::NoHit::kOurBit | 1u));
    // Meanwhile the game makes the direct body a key with its own bit (slot 2).
    g.Put<std::int32_t>(0x7000 + CoopBossNative::addr::kNoHitSlots, 3);
    g.Put<std::uint64_t>(0x7110, kEntityPending);
    g.Put<std::uint32_t>(kValue + 8, 1);
    calls = Frame(g, a, 0, {});
    CHECK(NoHits(calls, 0).empty());                      // both kept: the game's own asks
    CHECK(g.Get<std::uint32_t>(kEntityValue) == 1u);      // our bit off, the game's left
    CHECK(Said(said, "anchor: Link's entity bodies hit again (0 of 2, 2 kept no-hit by the game's own ask)") == 1);
}

TEST_CASE("fix-492 F1: the read-back names flags that did not land, after the wait") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    Frame(g, a, kForm, {});
    // kEntityPending's change still queued ([body+0x60] with bit 19), kEntity never set.
    g.Put<std::uint64_t>(kEntityPending + addr::kBodyPendingB, 0xe000);
    g.Put<std::uint64_t>(0xe000 + addr::kBodyPendingFlags, addr::kBodyPendingNoHitBit);
    Frame(g, a, kForm, {});
    CHECK(Said(said, "anchor: Link's entity bodies' no-hit read back after 1 frame: 0 of 2 set (body+0x70 bit 11), "
                     "1 still queued: checked again") == 1);
    for (int i = 0; i < addr::kReadBackFrames + 2; ++i) {
        Frame(g, a, kForm, {});
    }
    CHECK(Said(said, "anchor: Link's entity bodies' no-hit read back after 30 frames: 0 of 2 set") == 1);
    CHECK(Said(said, "anchor: Link's entity bodies' no-hit read back") == 2);
}

TEST_CASE("fix-492 F1: Link gone: his entity bodies are forgotten, never a call on them") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    Frame(g, a, kForm, {});
    REQUIRE(a.EntityNoHitCount() == 2);
    a.Begin(g, kMain, 0, kForm, {});
    CHECK_FALSE(a.Next(g));
    CHECK(a.EntityNoHitCount() == 0);
}

TEST_CASE("fix-form-switch F1b: on by default, the form's Character body goes on entity layer Player once") {
    static_assert(addr::kFormPressesSwitches);  // (fix-form-switch: on)
    static_assert(kLinkOff == (addr::kCharacterBit | addr::kPlayerBit));
    static_assert(addr::LinkOffBits(false) == addr::kCharacterBit);
    static_assert((kFilterWaterChar & addr::kPlayerBit) != 0);  // (Link's PlayerWeight asks for the Player layer)
    constexpr std::uint64_t kFormBody = 0xf800, kFormInfo = 0xf900;
    auto lay_form = [&](Mem& g) {
        g.Put<std::uint64_t>(kForm + CoopBossNative::addr::kActorComponents, 0xf100);
        g.Put<std::uint64_t>(0xf100 + addr::kComponentPhysics, 0xf200);
        g.Put<std::uint64_t>(0xf200 + addr::kPhysicsBodies, 0xf300);
        g.Put<std::int32_t>(0xf300 + addr::kEntityCount, 1);
        g.Put<std::uint64_t>(0xf300 + addr::kEntityList, 0xf400);
        g.Put<std::uint64_t>(0xf400, 0xf500);
        g.Put<std::uint64_t>(0xf508, 0xf600);
        g.Put<std::int32_t>(0xf610, 1);
        g.Put<std::uint64_t>(0xf618, 0xf700);
        g.Put<std::uint64_t>(0xf708, kFormBody);
        g.Put<std::uint64_t>(kFormBody + addr::kBodyMask, kDefaultMask & ~addr::kPlayerBit);
        g.Put<std::uint64_t>(kFormBody + addr::kBodyLayerInfo, kFormInfo);
        g.Put<std::uint32_t>(kFormInfo + addr::kBodyLayerInfoLayer, 0x40 | addr::kLayerCharacter);
    };
    auto layer_calls = [](const std::vector<CoopPuppet::Call>& calls) {
        return std::count_if(calls.begin(), calls.end(),
                             [](const auto& c) { return c.function == kMain + addr::kBodyLayerSetter; });
    };
    {
        // Off (F1a): no layer call, and Link keeps his Player bit (Character only off).
        Mem g;
        Lay(g);
        lay_form(g);
        Anchor a([](const std::string&) {});
        a.SetFormPressesSwitches(false);
        const auto calls = Frame(g, a, kForm, {});
        CHECK(layer_calls(calls) == 0);
        const auto m = std::find_if(calls.begin(), calls.end(), [](const auto& c) {
            return c.function == kMain + addr::kLayerMaskSetter && c.x[0] == kEntity;
        });
        REQUIRE(m != calls.end());
        CHECK(m->x[1] == (kDefaultMask & ~addr::kCharacterBit));
    }
    Mem g;
    Lay(g);
    lay_form(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    auto calls = Frame(g, a, kForm, {});
    REQUIRE(layer_calls(calls) == 1);
    const auto c = *std::find_if(calls.begin(), calls.end(),
                                 [](const auto& c) { return c.function == kMain + addr::kBodyLayerSetter; });
    CHECK(c.x[0] == kFormBody);
    CHECK(c.x[1] == addr::kEntityLayerPlayer);
    // Hidden Link's entity body: Character AND Player bits off, so no mask on either side asks for the other.
    const auto m = std::find_if(calls.begin(), calls.end(), [](const auto& c) {
        return c.function == kMain + addr::kLayerMaskSetter && c.x[0] == kEntity;
    });
    REQUIRE(m != calls.end());
    CHECK(m->x[1] == (kDefaultMask & ~(addr::kCharacterBit | addr::kPlayerBit)));
    CHECK(Said(said, "anchor: on (1 entity bodies off the Character and Player layers") == 1);
    g.Put<std::uint64_t>(kEntity + addr::kBodyMask, kDefaultMask & ~kLinkOff);
    CHECK(layer_calls(Frame(g, a, kForm, {})) == 0);  // (asked once)
    g.Put<std::uint32_t>(kFormInfo + addr::kBodyLayerInfoLayer, addr::kEntityLayerPlayer);
    Frame(g, a, kForm, {});
    CHECK(Said(said, "anchor: form body 0xf800 on entity layer Player (was 4): floor switches see the form") == 1);
    CHECK(std::none_of(said.begin(), said.end(),
                       [](const std::string& s) { return s.find("a switch may not see it") != std::string::npos; }));
    // Swap back: Link's own mask given back whole (both bits), nothing given to the form (it is deleted).
    calls = Frame(g, a, 0, {});
    CHECK(layer_calls(calls) == 0);
    const auto back = std::find_if(calls.begin(), calls.end(), [](const auto& c) {
        return c.function == kMain + addr::kLayerMaskSetter && c.x[0] == kEntity;
    });
    REQUIRE(back != calls.end());
    CHECK(back->x[1] == kDefaultMask);
    CHECK(std::none_of(calls.begin(), calls.end(), [](const auto& c) { return c.x[0] == kFormBody; }));
}

TEST_CASE("fix-form-switch F1b: the body with the SmallObject bit is picked, F1a when the layer does not take") {
    // Two Character bodies: an anti-overlap one (HitOnlyPlayer: no SmallObject) first, the walking body second.
    constexpr std::uint64_t kAnti = 0xf800, kWalk = 0xf880, kInfoA = 0xf900, kInfoW = 0xf980;
    Mem g;
    Lay(g);
    g.Put<std::uint64_t>(kForm + CoopBossNative::addr::kActorComponents, 0xf100);
    g.Put<std::uint64_t>(0xf100 + addr::kComponentPhysics, 0xf200);
    g.Put<std::uint64_t>(0xf200 + addr::kPhysicsBodies, 0xf300);
    g.Put<std::int32_t>(0xf300 + addr::kEntityCount, 1);
    g.Put<std::uint64_t>(0xf300 + addr::kEntityList, 0xf400);
    g.Put<std::uint64_t>(0xf400, 0xf500);
    g.Put<std::uint64_t>(0xf508, 0xf600);
    g.Put<std::int32_t>(0xf610, 2);
    g.Put<std::uint64_t>(0xf618, 0xf700);
    g.Put<std::uint64_t>(0xf708, kAnti);
    g.Put<std::uint64_t>(0xf720, kWalk);
    g.Put<std::uint64_t>(kAnti + addr::kBodyMask, kHitOnlyPlayer & ~addr::kPlayerBit);
    g.Put<std::uint64_t>(kWalk + addr::kBodyMask, kDefaultMask & ~addr::kPlayerBit);
    g.Put<std::uint64_t>(kAnti + addr::kBodyLayerInfo, kInfoA);
    g.Put<std::uint64_t>(kWalk + addr::kBodyLayerInfo, kInfoW);
    g.Put<std::uint32_t>(kInfoA + addr::kBodyLayerInfoLayer, addr::kLayerCharacter);
    g.Put<std::uint32_t>(kInfoW + addr::kBodyLayerInfoLayer, addr::kLayerCharacter);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    const auto calls = Frame(g, a, kForm, {});
    const auto it = std::find_if(calls.begin(), calls.end(),
                                 [](const auto& c) { return c.function == kMain + addr::kBodyLayerSetter; });
    REQUIRE(it != calls.end());
    CHECK(it->x[0] == kWalk);
    // The layer never changes: after kReadBackFrames the F1a line, then no more asks.
    for (int i = 0; i < addr::kReadBackFrames + 2; ++i) {
        const auto f = Frame(g, a, kForm, {});
        CHECK(std::none_of(f.begin(), f.end(),
                           [](const auto& c) { return c.function == kMain + addr::kBodyLayerSetter; }));
    }
    CHECK(Said(said, "anchor: form body 0xf880 still on entity layer 4 after 30 frames: the layer change did not take, "
                     "the form presses no floor switch (F1a)") == 1);
}

TEST_CASE("fix-form-switch F1b: no form body on Character -> the F1a line once, no call") {
    Mem g;
    Lay(g);
    g.Put<std::uint64_t>(kForm + CoopBossNative::addr::kActorComponents, 0xf100);
    g.Put<std::uint64_t>(0xf100 + addr::kComponentPhysics, 0xf200);
    g.Put<std::uint64_t>(0xf200 + addr::kPhysicsBodies, 0xf300);
    g.Put<std::int32_t>(0xf300 + addr::kEntityCount, 1);
    g.Put<std::uint64_t>(0xf300 + addr::kEntityList, 0xf400);
    g.Put<std::uint64_t>(0xf400, 0xf500);
    g.Put<std::uint64_t>(0xf508, 0xf600);
    g.Put<std::int32_t>(0xf610, 1);
    g.Put<std::uint64_t>(0xf618, 0xf700);
    g.Put<std::uint64_t>(0xf708, 0xf800);
    g.Put<std::uint64_t>(0xf800 + addr::kBodyMask, kDefaultMask & ~addr::kPlayerBit);
    g.Put<std::uint64_t>(0xf800 + addr::kBodyLayerInfo, 0xf900);
    g.Put<std::uint32_t>(0xf900 + addr::kBodyLayerInfoLayer, 0);  // (Object)
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    for (int i = 0; i < 3; ++i) {
        const auto f = Frame(g, a, kForm, {});
        CHECK(std::none_of(f.begin(), f.end(),
                           [](const auto& c) { return c.function == kMain + addr::kBodyLayerSetter; }));
    }
    CHECK(Said(said, "anchor: no form body on entity layer Character: the form presses no floor switch (F1a)") == 1);
}

TEST_CASE("fix-492 step 4: stray asks counted by verb, one line every 600 frames when the count rose") {
    CoopEnemyForms::StrayAsks s;
    CHECK_FALSE(s.Line(600));
    s.Count(112);
    s.Count(112);
    s.Count(40);
    s.Count(-1);
    s.Count(100000);
    CHECK_FALSE(s.Line(599));
    const auto line = s.Line(600);
    REQUIRE(line);
    CHECK(*line == "form stray asks: 5 (verb 112 x 2, verb other x 2, verb 40 x 1)");
    CHECK_FALSE(s.Line(1200));  // (no rise)
    s.Count(7);
    CHECK(s.Line(1200));
    s.Reset();
    CHECK(s.Total() == 0);
    CHECK_FALSE(s.Line(1800));
}

// ---- design-forms-known-issues-0141 phase 1: Link stands outside the form's body while ZL is held.
TEST_CASE("forms Z-target P1: LockR, the kind's radius + 0.25 m, capped at 2.5 m") {
    auto r = LockR(1.4f);
    CHECK(r.r == doctest::Approx(1.65f));
    CHECK_FALSE(r.capped);
    r = LockR(2.25f);
    CHECK(r.r == doctest::Approx(2.5f));
    CHECK_FALSE(r.capped);
    r = LockR(2.3f);
    CHECK(r.r == doctest::Approx(2.5f));
    CHECK(r.kind_m == doctest::Approx(2.55f));
    CHECK(r.capped);
    r = LockR(5.5f);
    CHECK(r.r == doctest::Approx(2.5f));
    CHECK(r.capped);
    CHECK(LockR(std::nanf("")).r == doctest::Approx(addr::kLeadM));  // (unread: today's place)
    CHECK(LockR(0.0f).r == doctest::Approx(addr::kLeadM));
}

namespace {
// Rows facing yaw (atan2(x, z)): rows[2] = sin, rows[8] = cos (as LeadPlace / ef::FacingDeg read them).
std::array<float, 9> Facing(float yaw) {
    return {std::cos(yaw), 0, std::sin(yaw), 0, 1, 0, -std::sin(yaw), 0, std::cos(yaw)};
}
}  // namespace

TEST_CASE("forms Z-target P1: LockPlace, facing at R or on the line to the target") {
    const std::array<float, 3> at{1, 2, 3};
    CHECK(LockPlace(at, std::nullopt, 2.0f, std::nullopt) == at);  // (no rows: the form's place)
    auto p = LockPlace(at, Facing(0.0f), 2.0f, std::nullopt);
    CHECK(p[0] == doctest::Approx(1.0f));
    CHECK(p[1] == 2.0f);  // (dy 0)
    CHECK(p[2] == doctest::Approx(5.0f));
    p = LockPlace(at, Facing(1.5707964f), 2.0f, std::nullopt);
    CHECK(p[0] == doctest::Approx(3.0f));
    CHECK(p[2] == doctest::Approx(3.0f).epsilon(1e-4));
    p = LockPlace(at, Facing(3.1415927f), 2.0f, std::nullopt);
    CHECK(p[2] == doctest::Approx(1.0f));
    // Target 4 m ahead (+x) and 2 m up, R 2: half-way = 2, on the line: dy 1.
    p = LockPlace(at, Facing(0.0f), 2.0f, std::array<float, 3>{5, 4, 3});
    CHECK(p[0] == doctest::Approx(3.0f));
    CHECK(p[1] == doctest::Approx(3.0f));
    CHECK(p[2] == doctest::Approx(3.0f));
    // Target 1 m away: half-way 0.5 m. 0.2 m away: never under kLeadM.
    p = LockPlace(at, Facing(0.0f), 2.0f, std::array<float, 3>{2, 2, 3});
    CHECK(p[0] == doctest::Approx(1.5f));
    p = LockPlace(at, Facing(0.0f), 2.0f, std::array<float, 3>{1.2f, 2, 3});
    CHECK(p[0] == doctest::Approx(1.0f + addr::kLeadM));
    // Target on the form's own spot, or not finite: the facing.
    p = LockPlace(at, Facing(0.0f), 2.0f, std::array<float, 3>{1, 9, 3});
    CHECK(p[2] == doctest::Approx(5.0f));
    p = LockPlace(at, Facing(0.0f), 2.0f, std::array<float, 3>{std::nanf(""), 2, 3});
    CHECK(p[2] == doctest::Approx(5.0f));
}

TEST_CASE("forms Z-target P1: the winner line's verdict") {
    CHECK(HoldVerdict(false, 0.0f, 0.01f, std::nullopt) == "clean");
    CHECK(HoldVerdict(false, 0.05f, std::nullopt, 0.05f) == "clean");
    CHECK(HoldVerdict(true, 0.0f, 0.0f, std::nullopt) == "not clean (capped)");
    CHECK(HoldVerdict(false, 0.5f, 0.0f, std::nullopt) == "not clean (dy)");
    CHECK(HoldVerdict(false, 0.0f, 0.2f, std::nullopt) == "not clean (read off)");
    CHECK(HoldVerdict(true, -0.3f, 0.0f, 0.4f) == "not clean (capped, dy, slope)");
}

namespace {
// One Anchor driven as the forms caller drives it: SetZl / SetLockR / SetLiveLock / SetLockTarget / SetAim, Begin,
// Next to the end. The form faces +x at (7, 1, -2); a target actor 0x77 at (11, 1, -2) (4 m ahead).
struct Hold {
    Mem g;
    std::vector<std::string> said;
    Anchor a{[this](const std::string& s) { said.push_back(s); }};
    std::array<float, 3> at{7.0f, 1.0f, -2.0f};
    std::array<float, 9> rows = Facing(1.5707964f);
    std::array<float, 3> target{11.0f, 1.0f, -2.0f};
    Hold() {
        Lay(g);
        g.Put<std::uint32_t>(kForm + addr::kActorId, 0x42);
        g.Put<std::uint32_t>(kLink + addr::kActorId, 0xbe);
        a.SetLockR(LockR(1.75f));  // (R 2.0, not capped)
    }
    std::vector<CoopPuppet::Call> Step(bool zl, bool lock = false, std::optional<float> aim = std::nullopt,
                                       std::uint64_t form = kForm) {
        a.SetZl(zl);
        if (lock) {
            a.SetLiveLock(LiveLock(1, 0x77));
            a.SetLockTarget(target);
        }
        a.SetAim(aim);
        a.Begin(g, kMain, kLink, form, at, rows);
        std::vector<CoopPuppet::Call> out;
        for (int i = 0; i < 32; ++i) {
            const auto c = a.Next(g);
            if (!c) break;
            out.push_back(*c);
            a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
        }
        return out;
    }
    float X() { return g.Get<float>(kLink + CoopPuppet::addr::kActorPosition); }
    float Z() { return g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8); }
    std::size_t Said(const std::string& part) const {
        return static_cast<std::size_t>(std::count_if(said.begin(), said.end(),
                                                      [&](const std::string& s) { return s.find(part) != std::string::npos; }));
    }
};
bool Sets(const std::vector<CoopPuppet::Call>& calls) {
    return std::any_of(calls.begin(), calls.end(), [](const CoopPuppet::Call& c) {
        return c.function == kMain + CoopPuppet::addr::kSetMatrix && c.x[0] == kLink;
    });
}
}  // namespace

TEST_CASE("forms Z-target P1: ZL held puts Link R out, ZL up gives kLeadM the next frame, lock live or not") {
    Hold w;
    w.Step(false);
    CHECK(w.X() == doctest::Approx(7.0f + addr::kLeadM));
    CHECK(Sets(w.Step(true)));  // ZL down: the next set is R out along the facing
    CHECK(w.a.HoldOn());
    CHECK(w.X() == doctest::Approx(9.0f));
    CHECK(w.a.PlaceAt()[0] == doctest::Approx(9.0f));  // (NotePlace gets the set place)
    w.Step(true, true);  // ZL held + lock live: on the target line (4 m ahead: half-way 2 = R)
    CHECK(w.X() == doctest::Approx(9.0f));
    w.target = {7.0f, 1.0f, 2.0f};  // the target moves to +z
    w.Step(true, true);
    CHECK(w.X() == doctest::Approx(7.0f));
    CHECK(w.Z() == doctest::Approx(0.0f));
    CHECK(w.a.PlaceAt()[2] == doctest::Approx(0.0f));
    w.Step(false, true);  // lock live, ZL up: kLeadM the next frame
    CHECK_FALSE(w.a.HoldOn());
    CHECK(w.X() == doctest::Approx(7.0f + addr::kLeadM));
    CHECK(w.Z() == doctest::Approx(-2.0f));
}

TEST_CASE("forms Z-target P1: the press-frame set (PlaceAim) goes through the same place rule") {
    Hold w;
    for (int i = 0; i < 3; ++i) w.Step(false);
    // ZL up + aimed press: AimPlace as today.
    REQUIRE(w.a.PlaceAim(w.g, 0.0f));
    CHECK(w.Z() == doctest::Approx(-2.0f + addr::kLeadM));
    CHECK(w.a.PlaceAt()[2] == doctest::Approx(-2.0f + addr::kLeadM));
    // ZL held + lock live + aimed press (+z): R out along the target (+x), not AimPlace.
    w.Step(true, true);
    REQUIRE(w.a.PlaceAim(w.g, 0.0f));
    CHECK(w.X() == doctest::Approx(9.0f));
    CHECK(w.Z() == doctest::Approx(-2.0f));
    CHECK(w.a.PlaceAt()[0] == doctest::Approx(9.0f));
    // ZL held, no lock + aimed press: R out along the facing.
    w.Step(true);
    REQUIRE(w.a.PlaceAim(w.g, 0.0f));
    CHECK(w.X() == doctest::Approx(9.0f));
    CHECK(w.Z() == doctest::Approx(-2.0f));
    // An aimed Begin with ZL held: the hold's place too.
    w.Step(true, false, 0.0f);
    CHECK(w.X() == doctest::Approx(9.0f));
}

TEST_CASE("forms Z-target P1: one winner line per hold, each text") {
    {
        Hold w;
        w.Step(true);
        w.Step(true);
        w.Step(true, true);
        CHECK(w.Said("anchor lock: zl f1: target 0x77 after 3 frames, Link 2.00 m out (kind 2.00 m, capped no), dy 0.00 m") == 1);
        w.Step(true, true);
        w.Step(false);
        CHECK(w.Said("anchor lock: zl") == 1);  // (once per hold: no line at ZL up after a target)
        w.Step(true);
        w.Step(false);
        CHECK(w.Said("anchor lock: zl f6: no target in 1 frames (zl up), Link 2.00 m out") == 1);
        CHECK(w.Said("anchor lock: zl") == 2);
    }
    {
        Hold w;
        w.Step(true);
        w.Step(true, false, std::nullopt, 0xe000);  // form swap
        CHECK(w.Said("anchor lock: zl f1: no target in 1 frames (form swap)") == 1);
        w.Step(true, false, std::nullopt, 0);  // form end: the new hold's line
        CHECK(w.Said("anchor lock: zl f1: no target in 1 frames (form end)") == 1);
    }
    {
        Hold w;
        w.Step(true);
        w.a.Begin(w.g, kMain, 0, 0, {});  // Link gone: Drop
        CHECK(w.Said("no target in 1 frames (drop)") == 1);
    }
    {
        Hold w;
        w.a.SetLockR(LockR(5.5f));
        w.Step(true);
        w.Step(false);
        CHECK(w.Said("Link 2.50 m out (kind 5.75 m, capped yes)") == 1);
        CHECK(w.Said("not clean (capped)") == 1);
    }
    {
        Hold w;  // target 4 m ahead and 2 m up: dy 1 on the line
        w.target = {11.0f, 3.0f, -2.0f};
        w.Step(true, true);
        CHECK(w.Said("dy 1.00 m") == 1);
        CHECK(w.Said("not clean (dy)") == 1);
    }
    {
        Hold w;  // up a slope: 0.3 m up over 1 m walked
        w.Step(false);
        w.at = {8.0f, 1.3f, -2.0f};
        w.Step(true);
        w.Step(false);
        CHECK(w.Said("slope 0.30: not clean (slope)") == 1);
    }
    {
        Hold w;  // clean: flat, small kind, Link read where he was set
        w.Step(true);
        w.Step(true);
        w.Step(false);
        CHECK(w.Said("no target in 2 frames (zl up), Link 2.00 m out (kind 2.00 m, capped no), dy 0.00 m, read off 0.00 m, slope n/a: clean") == 1);
    }
}

TEST_CASE("forms Z-target P1: leaving a form with ZL held puts Link on the form's place before he is shown") {
    Hold w;
    w.Step(true);
    REQUIRE(w.X() == doctest::Approx(9.0f));
    const auto calls = w.Step(true, false, std::nullopt, 0);  // form end, ZL still held
    CHECK_FALSE(w.a.Hidden());
    CHECK(w.X() == doctest::Approx(7.0f));
    CHECK(w.Z() == doctest::Approx(-2.0f));
    REQUIRE_FALSE(calls.empty());
    CHECK(calls.front().function == kMain + CoopPuppet::addr::kSetMatrix);  // (first: before Show's give-backs)
    CHECK_FALSE(w.a.HoldOn());
    // Leaving with ZL up (Link at kLeadM): no extra set, as before.
    Hold v;
    v.Step(false);
    const auto off = v.Step(false, false, std::nullopt, 0);
    CHECK_FALSE(Sets(off));
}

TEST_CASE("forms Z-target P1: Solo guard, no form: no place set, no hold, no line") {
    Hold w;
    for (int i = 0; i < 5; ++i) {
        const auto calls = w.Step(true, true, std::nullopt, 0);
        CHECK_FALSE(Sets(calls));
    }
    CHECK_FALSE(w.a.HoldOn());
    CHECK(w.Said("anchor lock") == 0);
    CHECK(w.X() == 0.0f);
}

TEST_CASE("forms Z-target P1: pad::FormZl, ZL as Link gets it in a form, nothing eaten") {
    namespace pad = CoopEnemyFormsGame::pad;
    CHECK(pad::FormZl(pad::LinkInForm(pad::zl | pad::b | pad::a)));
    CHECK_FALSE(pad::FormZl(pad::LinkInForm(pad::b | pad::zr)));
    CHECK(pad::FormZl(pad::StunnedInForm(pad::zl)));
    CHECK(pad::LinkInForm(pad::zl | pad::stick_r_dirs) == (pad::zl | pad::stick_r_dirs));  // (Link keeps ZL + camera)
}

TEST_CASE("form anchor: owner8 P3, only Link's damage sensors (layer Player) or unread ones are made no-hit") {
    CHECK(SensorNoHit(addr::kLayerPlayer));
    CHECK(SensorNoHit(std::nullopt));  // (unread: as before, no hit)
    CHECK_FALSE(SensorNoHit(addr::kLayerPlayerAttack));
    CHECK_FALSE(SensorNoHit(addr::kLayerEnemy));
    CHECK_FALSE(SensorNoHit(19u));  // (any other sensor layer keeps its hit: the attention receiver's, if a sensor)
}

TEST_CASE("form anchor: fix-form-control-0140, Link's controller body no-hit while formed, and Link set ahead of the form") {
    // The game's no-hit node (main+0x295f0d0) does the controller body [[[lists+0x10]+8]+0x20] first; the old Anchor
    // never did, so Link's controller and the form's pushed each other (the rest glide).
    Mem g;
    Lay(g);
    constexpr std::uint64_t kCtlBody = 0xd000;
    g.Put<std::uint64_t>(0x8100 + addr::kControllerBody, kCtlBody);
    Anchor a([](const std::string&) {});
    const std::array<float, 3> at{1.0f, 2.0f, 3.0f};
    // The form faces +x (rows[2] = 1, rows[8] = 0, as ef::FacingDeg reads them: bearing 90).
    const std::optional<std::array<float, 9>> rows = std::array<float, 9>{0, 0, 1, 0, 1, 0, -1, 0, 0};
    a.Begin(g, kMain, kLink, kForm, at, rows, false);
    std::vector<CoopPuppet::Call> calls;
    for (int i = 0; i < 32; ++i) {
        const auto c = a.Next(g);
        if (!c) break;
        calls.push_back(*c);
        a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
    }
    const auto on = std::count_if(calls.begin(), calls.end(), [&](const CoopPuppet::Call& c) {
        return c.function == kMain + addr::kNoHitSetter && c.x[0] == kCtlBody && c.x[1] == 1;
    });
    CHECK(on == 1);
    // Never a layer-mask call on it (only the no-hit flag, as the game's node).
    CHECK(std::none_of(calls.begin(), calls.end(), [&](const CoopPuppet::Call& c) {
        return c.function == kMain + addr::kLayerMaskSetter && c.x[0] == kCtlBody;
    }));
    // Link kLeadM ahead along the facing, the form's height.
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(1.0f + addr::kLeadM));
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 4) == 2.0f);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8) == doctest::Approx(3.0f));
    // Leaving: the controller body's no-hit off again.
    const auto off_calls = Frame(g, a, 0, {});
    CHECK(std::count_if(off_calls.begin(), off_calls.end(), [&](const CoopPuppet::Call& c) {
              return c.function == kMain + addr::kNoHitSetter && c.x[0] == kCtlBody && c.x[1] == 0;
          }) == 1);
}

TEST_CASE("form anchor: fix-form-control-0140, LeadPlace") {
    const std::array<float, 3> at{1.0f, 2.0f, 3.0f};
    CHECK(LeadPlace(at, std::nullopt) == at);
    // Facing +z, scaled rows: still kLeadM.
    const auto p = LeadPlace(at, std::array<float, 9>{0, 0, 0, 0, 1, 0, 0, 0, 2.0f});
    CHECK(p[0] == doctest::Approx(1.0f));
    CHECK(p[1] == 2.0f);
    CHECK(p[2] == doctest::Approx(3.0f + addr::kLeadM));
    // A facing too short to read: the form's place.
    CHECK(LeadPlace(at, std::array<float, 9>{}) == at);
}

TEST_CASE("form anchor: fix-form-attack-direction-0141, AimPlace") {
    const std::array<float, 3> at{1, 2, 3};
    const auto p = AimPlace(at, 0.0f);  // yaw 0: +z
    CHECK(p[0] == doctest::Approx(1.0f));
    CHECK(p[1] == doctest::Approx(2.0f));
    CHECK(p[2] == doctest::Approx(3.0f + addr::kLeadM));
    const auto q = AimPlace(at, 1.5707964f);  // +x
    CHECK(q[0] == doctest::Approx(1.0f + addr::kLeadM));
    CHECK(q[2] == doctest::Approx(3.0f));
    CHECK(AimPlace(at, std::nan("")) == at);
}

TEST_CASE("form anchor: fix-form-attack-direction-0141 round 2, PlaceAim puts Link along the aim after this frame's set") {
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    const std::array<float, 9> rows{0, 0, 1, 0, 1, 0, -1, 0, 0};  // (facing +x)
    CHECK_FALSE(a.PlaceAim(g, 0.0f));  // (no frame, no form: nothing written)
    for (int frame = 0; frame < 3; ++frame) {
        a.Begin(g, kMain, kLink, kForm, {7.0f, 1.0f, -2.0f}, rows);
        for (int i = 0; i < 32; ++i) {
            const auto c = a.Next(g);
            if (!c) {
                break;
            }
            a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
        }
    }
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(7.0f + addr::kLeadM));
    const auto c = a.PlaceAim(g, 0.0f);  // the press frame's aim: +z, not the facing's +x
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(c->x[0] == kLink);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(7.0f));
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8) == doctest::Approx(-2.0f + addr::kLeadM));
    CHECK_FALSE(a.PlaceAim(g, std::nanf("")));
    a.Begin(g, kMain, kLink, 0, {});  // (form gone: never)
    CHECK_FALSE(a.PlaceAim(g, 0.0f));
}

TEST_CASE("owner fix revert proof: owner8 form control P3, Hide makes only Link's Player-layer or unread sensors no-hit") {
    // test-owner-fix-revert-proof-0141: Anchor::Hide's call of SensorNoHit (aa268ab61), not only the rule.
    const auto sensor_no_hits = [](std::optional<std::uint32_t> layer) {
        Mem g;
        Lay(g);
        if (layer) {
            g.Put<std::uint64_t>(kSensor + addr::kBodyLayerInfo, 0x30000);
            g.Put<std::uint32_t>(0x30000 + addr::kBodyLayerInfoLayer, *layer);
        }
        Anchor a([](const std::string&) {});
        const auto calls = Frame(g, a, kForm, {1.0f, 2.0f, 3.0f});
        return std::count_if(calls.begin(), calls.end(), [](const CoopPuppet::Call& c) {
            return c.function == kMain + addr::kNoHitSetter && c.x[0] == kSensor;
        });
    };
    CHECK(sensor_no_hits(std::nullopt) == 1);  // (unread: no-hit, as before)
    CHECK(sensor_no_hits(addr::kLayerPlayer) == 1);
    CHECK(sensor_no_hits(addr::kLayerPlayerAttack) == 0);  // (keeps its hit: lock-on sees targets)
    CHECK(sensor_no_hits(19u) == 0);
}

TEST_CASE("owner fix revert proof: fix-form-attack-direction-0141, an aimed Begin puts Link along the aim, the next along the facing") {
    // test-owner-fix-revert-proof-0141: Anchor::Begin's use of SetAim (AimPlace for that Begin only), not only AimPlace.
    Mem g;
    Lay(g);
    Anchor a([](const std::string&) {});
    const std::array<float, 9> rows{0, 0, 1, 0, 1, 0, -1, 0, 0};  // (facing +x)
    const auto frame = [&](std::optional<float> aim) {
        a.SetAim(aim);
        a.Begin(g, kMain, kLink, kForm, {7.0f, 1.0f, -2.0f}, rows);
        for (int i = 0; i < 32; ++i) {
            const auto c = a.Next(g);
            if (!c) break;
            a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
        }
    };
    for (int i = 0; i < 3; ++i) frame(std::nullopt);
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(7.0f + addr::kLeadM));
    frame(0.0f);  // the press frame's aim: +z, not the facing's +x
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(7.0f));
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8) == doctest::Approx(-2.0f + addr::kLeadM));
    frame(std::nullopt);  // (that Begin only: the facing again)
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition) == doctest::Approx(7.0f + addr::kLeadM));
    CHECK(g.Get<float>(kLink + CoopPuppet::addr::kActorPosition + 8) == doctest::Approx(-2.0f));
}

// fix-hv-spirit-415-0141 (issue 415: X and B never changed a spirit's height): the spirit's hidden Link has his
// controller in the Free move state as under a form (asked again when the game changes it), given back on leaving;
// a hidden-only Begin with no `free` (as before) never asks it.
TEST_CASE("form anchor: a Heroes vs Villains spirit's Link is hidden and in the Free move state, back on the ground after") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Anchor a([&](const std::string& s) { said.push_back(s); });
    const auto hidden = [&](bool hide, bool free) {
        a.BeginHidden(g, kMain, kLink, hide, free);
        std::vector<CoopPuppet::Call> out;
        for (int i = 0; i < 32; ++i) {
            const auto c = a.Next(g);
            if (!c) break;
            out.push_back(*c);
            a.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
        }
        return out;
    };
    const auto count = [](const std::vector<CoopPuppet::Call>& calls, std::uint64_t function) {
        return std::count_if(calls.begin(), calls.end(), [&](const CoopPuppet::Call& c) { return c.function == function; });
    };
    auto calls = hidden(true, true);
    CHECK(a.Hidden());
    CHECK(count(calls, kMain + addr::kFreeEnter) == 1);
    CHECK(count(calls, kMain + CoopPuppet::addr::kSetMatrix) == 0);  // (no form: never placed)
    CHECK(a.FreeOurs());
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateFree);
    CHECK(count(hidden(true, true), kMain + addr::kFreeEnter) == 0);  // kept
    g.Put<std::int32_t>(kMachine + addr::kStateNow, 1);              // the game changed it (a fall)
    CHECK(count(hidden(true, true), kMain + addr::kFreeEnter) == 1);  // asked again
    g.Put<std::int32_t>(kMachine + addr::kStateNow, addr::kStateFree);
    calls = hidden(false, true);  // no longer a spirit: back on the ground, shown
    CHECK(count(calls, kMain + addr::kFreeLeave) == 1);
    CHECK_FALSE(a.Hidden());
    CHECK_FALSE(a.FreeOurs());

    // Hidden with no `free`: no move state asked.
    Mem g2;
    Lay(g2);
    Anchor b([](const std::string&) {});
    b.BeginHidden(g2, kMain, kLink, true);
    int frees = 0;
    for (int i = 0; i < 32; ++i) {
        const auto c = b.Next(g2);
        if (!c) break;
        frees += c->function == kMain + addr::kFreeEnter ? 1 : 0;
        b.Answer(c->function == kMain + CoopBossNative::addr::kMalloc ? kBlock : 0);
    }
    CHECK(frees == 0);
    CHECK(b.Hidden());
}

// fix-form-target-player-0142 (owner 12-12: a formed player's copy "teleports forward" on the others' screens).
TEST_CASE("form target player: the sent place is the form's while it is live, Link's otherwise") {
    const std::array<float, 3> link{9.25f, 1.0f, -2.0f};
    const std::array<float, 3> form{7.0f, 1.0f, -2.0f};
    CHECK(SentPlace(link, form) == form);
    CHECK(SentPlace(link, std::nullopt) == link);  // (no form: our Link's own place)
    CHECK(SentPlace(link, std::array<float, 3>{std::nanf(""), 1.0f, -2.0f}) == link);
}

// fix-form-target-player-0142 (owner 12-12: "targeting works but its very clunky"): a player up close ahead.
TEST_CASE("form target player: NearPlayerAhead takes the nearest player ahead of the form, short of R") {
    const std::array<float, 3> at{7.0f, 1.0f, -2.0f};
    const auto rows = Facing(1.5707964f);  // (+x)
    CHECK_FALSE(NearPlayerAhead(at, rows, 2.0f, {}));
    CHECK_FALSE(NearPlayerAhead(at, std::nullopt, 2.0f, {{2, {8.0f, 1.0f, -2.0f}}}));  // (no rows: no ahead)
    auto p = NearPlayerAhead(at, rows, 2.0f, {{2, {8.0f, 1.0f, -2.0f}}});
    REQUIRE(p);
    CHECK(p->number == 2);
    CHECK(p->ahead_m == doctest::Approx(1.0f));
    CHECK(p->flat_m == doctest::Approx(1.0f));
    // Behind the form, at R or past it (in front of Link already), or out of reach to the side: none.
    CHECK_FALSE(NearPlayerAhead(at, rows, 2.0f, {{2, {6.0f, 1.0f, -2.0f}}}));
    CHECK_FALSE(NearPlayerAhead(at, rows, 2.0f, {{2, {9.5f, 1.0f, -2.0f}}}));
    CHECK_FALSE(NearPlayerAhead(at, rows, 2.0f, {{2, {8.0f, 1.0f, 3.0f}}}));
    CHECK_FALSE(NearPlayerAhead(at, rows, 2.0f, {{2, {std::nanf(""), 1.0f, -2.0f}}}));
    // The nearest of two (flat distance), one to the side.
    p = NearPlayerAhead(at, rows, 2.0f, {{2, {8.5f, 1.0f, -2.0f}}, {3, {7.5f, 1.0f, -1.0f}}});
    REQUIRE(p);
    CHECK(p->number == 3);
    CHECK(p->ahead_m == doctest::Approx(0.5f));
}

TEST_CASE("form target player: a ZL hold with no lock stands Link half-way to a player up close, a live lock wins") {
    Hold w;  // form at (7, 1, -2) facing +x, R 2.0
    const std::vector<NearPlayer> near{{2, {8.4f, 1.0f, -2.0f}}};  // 1.4 m ahead: behind Link at R
    w.a.SetNearPlayers(near);
    w.Step(false);  // ZL up: kLeadM, the players change nothing
    CHECK(w.X() == doctest::Approx(7.0f + addr::kLeadM));
    CHECK_FALSE(w.a.NearNow());
    w.a.SetNearPlayers(near);
    w.Step(true);  // ZL held, no lock: half-way to the player (0.7 m), not R out (9.0)
    REQUIRE(w.a.NearNow());
    CHECK(w.X() == doctest::Approx(7.7f));
    CHECK(w.Z() == doctest::Approx(-2.0f));
    CHECK(w.a.PlaceAt()[0] == doctest::Approx(7.7f));
    w.a.SetNearPlayers(near);
    REQUIRE(w.a.PlaceAim(w.g, 0.0f));  // the press-frame set: the same place
    CHECK(w.X() == doctest::Approx(7.7f));
    w.a.SetNearPlayers(near);
    w.Step(true, true);  // the lock goes live (target 4 m ahead): its line, R out
    CHECK_FALSE(w.a.NearNow());
    CHECK(w.X() == doctest::Approx(9.0f));
    CHECK(w.Said("anchor lock: zl f2: target 0x77 after 2 frames") == 1);
    CHECK(w.Said("; player P2 1.40 m ahead (1.40 m away): Link half-way to them") == 1);
    w.Step(true);  // (players not given this Begin: none, R out along the facing)
    CHECK(w.X() == doctest::Approx(9.0f));
}

TEST_CASE("form target player: the winner line says when no player was ahead within R") {
    Hold w;
    w.a.SetNearPlayers({{2, {12.0f, 1.0f, -2.0f}}});  // 5 m ahead: in front of Link at R already
    w.Step(true);
    CHECK(w.X() == doctest::Approx(9.0f));
    w.Step(false);
    CHECK(w.Said("no target in 1 frames (zl up)") == 1);
    CHECK(w.Said("; no player ahead within R") == 1);
}

TEST_CASE("form target player: the lockable players' list goes stale") {
    NearPlayers n;
    CHECK(n.Get().empty());
    n.Publish({{2, {1.0f, 2.0f, 3.0f}}});
    REQUIRE(n.Get().size() == 1);
    CHECK(n.Get()[0].number == 2);
    n.Publish({});
    CHECK(n.Get().empty());
}
