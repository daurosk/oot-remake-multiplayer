// design-forms-native-463 P2: Link drives, the body follows (coop_form_anchor.h Follow).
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

namespace {
struct Mem final : CoopPuppet::Guest {
    std::map<std::uint64_t, std::uint8_t> bytes;  // unwritten bytes read as 0
    std::vector<std::uint64_t> written;           // the start of every write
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
        written.push_back(a);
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
constexpr std::uint64_t kSensor = 0xc000, kValue = 0x7200;
constexpr std::uint64_t kFormEntity = 0x1a000, kFormEntityPending = 0x1b000, kFormSensor = 0x1c000;
constexpr std::uint64_t kDefaultMask = 0x3fffff;  // PhiveConfig LayerHitMaskEntityCollection Default (all 22)

// One actor's body lists as the game lays them out (addr): `entities` in one group, `sensors` in another.
void LayBodies(Mem& g, std::uint64_t actor, std::uint64_t base, const std::vector<std::uint64_t>& entities,
               const std::vector<std::uint64_t>& sensors) {
    g.Put<std::uint64_t>(actor + CoopBossNative::addr::kActorComponents, base);
    g.Put<std::uint64_t>(base + addr::kComponentPhysics, base + 0x1000);
    g.Put<std::uint64_t>(base + 0x1000 + addr::kPhysicsBodies, base + 0x2000);
    const std::uint64_t lists = base + 0x2000;
    const auto lay = [&](std::uint64_t count_at, std::uint64_t list_at, std::uint64_t at,
                         const std::vector<std::uint64_t>& bodies) {
        g.Put<std::int32_t>(lists + count_at, 1);
        g.Put<std::uint64_t>(lists + list_at, at);
        g.Put<std::uint64_t>(at, at + 0x100);
        g.Put<std::uint64_t>(at + 0x108, at + 0x200);
        g.Put<std::int32_t>(at + 0x210, static_cast<std::int32_t>(bodies.size()));
        g.Put<std::uint64_t>(at + 0x218, at + 0x300);
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            g.Put<std::uint64_t>(at + 0x300 + 0x18 * i + 8, bodies[i]);
        }
    };
    if (!entities.empty()) {
        lay(addr::kEntityCount, addr::kEntityList, base + 0x3000, entities);
    }
    if (!sensors.empty()) {
        lay(addr::kSensorCount, addr::kSensorList, base + 0x4000, sensors);
    }
}

// Our Link (one sensor body in his no-hit map, his model bits on, his transform) and the form (two entity bodies, one
// with a change pending, one sensor body).
void Lay(Mem& g) {
    LayBodies(g, kLink, 0x20000, {0xa000}, {kSensor});
    g.Put<std::uint64_t>(0xa000 + addr::kBodyMask, kDefaultMask);
    g.Put<std::uint64_t>(0x20000 + CoopBossNative::addr::kComponentNoHit, 0x7000);
    g.Put<std::uint64_t>(0x7000 + CoopBossNative::addr::kNoHitKeys, 0x7100);
    g.Put<std::uint64_t>(0x7000 + CoopBossNative::addr::kNoHitValues, kValue);
    g.Put<std::int32_t>(0x7000 + CoopBossNative::addr::kNoHitSlots, 1);
    g.Put<std::uint64_t>(0x7100, kSensor);
    g.Put<std::uint32_t>(kLink + 0x4ac, 0x00810001);
    LayBodies(g, kForm, 0x40000, {kFormEntity, kFormEntityPending}, {kFormSensor});
    g.Put<std::uint64_t>(kFormEntity + addr::kBodyMask, kDefaultMask);
    g.Put<std::uint64_t>(kFormEntityPending + addr::kBodyMask, kDefaultMask);
    g.Put<std::uint64_t>(kFormEntityPending + addr::kBodyPendingA, 1);
    g.Put<std::uint64_t>(kFormSensor + addr::kBodyMask, 0xff);  // (a sensor: never touched)
}

void LinkAt(Mem& g, const std::array<float, 3>& at, const std::array<float, 9>& rows) {
    g.Write(kLink + CoopPuppet::addr::kActorPosition, at.data(), sizeof at);
    g.Write(kLink + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows);
}

std::vector<CoopPuppet::Call> Frame(Mem& g, Follow& f, std::uint64_t form) {
    f.Begin(g, kMain, kLink, form);
    std::vector<CoopPuppet::Call> out;
    for (int i = 0; i < 32; ++i) {
        const auto c = f.Next(g);
        if (!c) {
            break;
        }
        out.push_back(*c);
        f.Answer(0);
    }
    return out;
}

std::size_t Count(const std::vector<CoopPuppet::Call>& calls, std::uint64_t function) {
    return static_cast<std::size_t>(
        std::count_if(calls.begin(), calls.end(), [&](const CoopPuppet::Call& c) { return c.function == function; }));
}

constexpr std::array<float, 9> kTurned{0, 0, 1, 0, 1, 0, -1, 0, 0};  // facing +X (yaw a quarter turn)
}  // namespace

TEST_CASE("form follow: a spell in a form, frame by frame: the FORM is set on Link, nothing written to Link") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    LinkAt(g, {1.0f, 2.0f, 3.0f}, kTurned);

    // Frame 1: Link's sensor no-hit, the form's settled entity body to mask 0 (the pending one waits, its sensor
    // never), then ONE setter call on the form with Link's whole transform written to it.
    g.written.clear();
    auto calls = Frame(g, f, kForm);
    REQUIRE(calls.size() == 3);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[0].x[0] == kSensor);
    CHECK(calls[0].x[1] == 1);
    CHECK(calls[1].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[1].x[0] == kFormEntity);
    CHECK(calls[1].x[1] == 0u);
    CHECK(calls[2].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(calls[2].x[0] == kForm);
    CHECK(Count(calls, kMain + CoopPuppet::addr::kSetMatrix) == 1);
    for (int k = 0; k < 3; ++k) {
        CHECK(g.Get<float>(kForm + CoopPuppet::addr::kActorPosition + 4 * k) == static_cast<float>(k + 1));
    }
    for (int k = 0; k < 9; ++k) {
        CHECK(g.Get<float>(kForm + CoopPuppet::addr::kActorRotation + 4 * k) == kTurned[k]);
    }
    // Link: only his flag word (atomic hide) and his no-hit value are touched; his place and rotation never.
    for (const std::uint64_t a : g.written) {
        CHECK_FALSE((a >= kLink + CoopPuppet::addr::kActorPosition && a < kLink + 0x34c));
    }
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == 0u);
    CHECK(f.Hidden());
    CHECK(f.Cleared() == 1);
    CHECK(std::count_if(said.begin(), said.end(), [](const std::string& s) {
              return s.rfind("follow: the form's 2 entity bodies to layer mask 0 (as a copy's), its 1 sensor", 0) == 0;
          }) == 1);

    // The game applied the mask (and the pending one settled with its mask set by the game): frame 2 clears the
    // other body once, the first never again.
    g.Put<std::uint64_t>(kFormEntity + addr::kBodyMask, 0);
    g.Put<std::uint64_t>(kFormEntityPending + addr::kBodyPendingA, 0);
    LinkAt(g, {4.0f, 5.0f, 6.0f}, kTurned);
    calls = Frame(g, f, kForm);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[0].x[0] == kFormEntityPending);
    CHECK(calls[1].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(g.Get<float>(kForm + CoopPuppet::addr::kActorPosition) == 4.0f);
    CHECK(f.Cleared() == 2);
    // Frame 3: both bodies at mask 0: only the setter.
    g.Put<std::uint64_t>(kFormEntityPending + addr::kBodyMask, 0);
    calls = Frame(g, f, kForm);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(g.Get<std::uint64_t>(kFormSensor + addr::kBodyMask) == 0xffu);  // the form's sensor kept

    // The form went: Link shown, his no-hit bit given back; no setter, no layer call (his bodies were never ours).
    calls = Frame(g, f, 0);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[0].x[1] == 0);
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == CoopEnemyForms::BodyHide::kBits);
    CHECK_FALSE(f.Hidden());
    CHECK(g.Get<std::uint32_t>(kValue) == 0u);
    CHECK(std::count_if(said.begin(), said.end(),
                        [](const std::string& s) { return s.rfind("follow: off (our no-hit bit off 1 of 1", 0) == 0; }) ==
          1);
    // Plain Link afterwards: no call at all.
    CHECK(Frame(g, f, 0).empty());
}

TEST_CASE("form follow: Link's transform unread or not finite: the form is not set that frame") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    std::array<float, 9> bad = kTurned;
    bad[4] = std::nanf("");
    LinkAt(g, {1, 2, 3}, bad);
    g.Put<float>(kForm + CoopPuppet::addr::kActorPosition, 9.0f);
    auto calls = Frame(g, f, kForm);
    CHECK(Count(calls, kMain + CoopPuppet::addr::kSetMatrix) == 0);
    CHECK(g.Get<float>(kForm + CoopPuppet::addr::kActorPosition) == 9.0f);
    CHECK(f.Hidden());  // (Link still hidden: the rest of the frame runs)
    LinkAt(g, {std::nanf(""), 2, 3}, kTurned);
    calls = Frame(g, f, kForm);
    CHECK(Count(calls, kMain + CoopPuppet::addr::kSetMatrix) == 0);
    CHECK(std::count_if(said.begin(), said.end(), [](const std::string& s) {
              return s.rfind("follow: could not read our Link's transform", 0) == 0;
          }) == 1);  // named once a spell
    LinkAt(g, {1, 2, 3}, kTurned);
    calls = Frame(g, f, kForm);
    CHECK(Count(calls, kMain + CoopPuppet::addr::kSetMatrix) == 1);
}

TEST_CASE("form follow: Link gone, no game or another form: never a call on old bodies") {
    Mem g;
    Lay(g);
    LinkAt(g, {1, 2, 3}, kTurned);
    Follow f([](const std::string&) {});
    REQUIRE_FALSE(Frame(g, f, kForm).empty());
    f.Begin(g, kMain, 0, kForm);
    CHECK_FALSE(f.Next(g));
    f.Begin(g, 0, kLink, kForm);
    CHECK_FALSE(f.Next(g));
    // Back with a Link (the same address, a new spell): nothing of ours on him, so leaving gives nothing back.
    f.Begin(g, kMain, kLink, 0);
    CHECK_FALSE(f.Next(g));
    // Another form: its own bodies counted afresh, the setter on the new form only.
    constexpr std::uint64_t kOther = 0x90000;
    LayBodies(g, kOther, 0x60000, {0x2a000}, {});
    g.Put<std::uint64_t>(0x2a000 + addr::kBodyMask, kDefaultMask);
    Frame(g, f, kForm);
    const auto calls = Frame(g, f, kOther);
    CHECK(f.Cleared() == 1);
    for (const auto& c : calls) {
        CHECK(c.x[0] != kForm);
        CHECK(c.x[0] != kFormEntity);
    }
}

TEST_CASE("form follow: the gap between the form and Link before each set is measured per form") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    LinkAt(g, {0, 0, 0}, kTurned);
    Frame(g, f, kForm);
    CHECK(f.GapNow().frames == 0);  // (no set before the first frame)
    // The game's walk module moved the form 0.1 m past where we set it; Link moved 0.05 m.
    g.Put<float>(kForm + CoopPuppet::addr::kActorPosition, 0.15f);
    LinkAt(g, {0.05f, 0, 0}, kTurned);
    Frame(g, f, kForm);
    CHECK(f.GapNow().frames == 1);
    CHECK(f.GapNow().max_m == doctest::Approx(0.1f));
    Frame(g, f, 0);
    CHECK(std::count_if(said.begin(), said.end(), [](const std::string& s) {
              return s.find("the form's gap to Link before each set: mean 0.100 m, max 0.100 m over 1 frames") !=
                     s.npos;
          }) == 1);
    CHECK(f.GapNow().frames == 0);
}

TEST_CASE("form follow: our lock-on on our own form is seen and logged (case B), never written") {
    CHECK(SelfLock(0x42, 0x42));
    CHECK_FALSE(SelfLock(0x42, 0x43));
    CHECK_FALSE(SelfLock(addr::kNoLock, addr::kNoLock));  // no lock and an unread form id: never a self lock
    Mem g;
    Lay(g);
    LinkAt(g, {1, 2, 3}, kTurned);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    constexpr std::uint64_t kManager = 0xd000;
    g.Put<std::uint64_t>(kMain + addr::kLockManagerSlot, kManager);
    g.Put<std::uint32_t>(kForm + addr::kActorId, 0x42);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x77);  // a lock on someone else
    Frame(g, f, kForm);
    CHECK(f.LockTarget() == 0x77u);
    auto locked = [&] {
        return std::count_if(said.begin(), said.end(),
                             [](const std::string& s) { return s.find("lock-on is on our own form") != s.npos; });
    };
    CHECK(locked() == 0);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x42);
    const auto with_lock = Frame(g, f, kForm);
    CHECK(locked() == 1);
    CHECK_FALSE(f.LockTarget());  // our own form: ignored
    Frame(g, f, kForm);
    CHECK(locked() == 1);  // logged once, not every frame
    for (const auto& c : with_lock) {
        CHECK(c.function != kMain + 0x2bc440);
    }
    CHECK(g.Get<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId) == 0x42u);
    g.Put<std::uint32_t>(kManager + addr::kLockLink + addr::kLockLinkId, 0x77);
    Frame(g, f, 0);
    CHECK_FALSE(f.LockTarget());  // no form: not read
}

// The forms caller drives the Follow through FirstFollow, as Caller::Next does: every Follow call of the frame first
// (its answers back to it), then the caller's own.
namespace {
constexpr std::uint64_t kOwnCall = kMain + 0x777000;  // (stands for the caller's request block / move)

std::vector<CoopPuppet::Call> CallerFrame(Mem& g, Follow& f, FirstFollow& first, std::uint64_t form) {
    f.Begin(g, kMain, kLink, form);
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
        const bool follows = first.Answered(0);
        CHECK(follows == (c->function != kOwnCall));
    }
    return out;
}
}  // namespace

TEST_CASE("form follow: the forms caller's order (the Follow's calls first, then the move)") {
    Mem g;
    Lay(g);
    LinkAt(g, {7, 8, 9}, kTurned);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    FirstFollow first(f);
    auto calls = CallerFrame(g, f, first, kForm);
    REQUIRE(calls.size() == 4);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
    CHECK(calls[1].function == kMain + addr::kLayerMaskSetter);
    CHECK(calls[2].function == kMain + CoopPuppet::addr::kSetMatrix);
    CHECK(calls[2].x[0] == kForm);
    CHECK(calls[3].function == kOwnCall);  // the move last
    CHECK(std::count_if(said.begin(), said.end(),
                        [](const std::string& s) { return s.rfind("follow: on (Link drives", 0) == 0; }) == 1);
    calls = CallerFrame(g, f, first, 0);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + addr::kNoHitSetter);
}

TEST_CASE("form follow: a failed read is named once a spell") {
    Mem g;  // (nothing laid out: no bodies, no transform beyond zeros)
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    Frame(g, f, kForm);
    Frame(g, f, kForm);
    auto named = [&](const char* what) {
        return std::count_if(said.begin(), said.end(), [&](const std::string& s) {
            return s.rfind("follow: could not read ", 0) == 0 && s.find(what) != s.npos;
        });
    };
    CHECK(named("sensor bodies") == 1);
    CHECK(named("the form's entity bodies") == 1);
}

TEST_CASE("form follow: form to form (keep_hidden) keeps Link hidden with no form, never hides a shown Link") {
    Mem g;
    Lay(g);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    LinkAt(g, {1.0f, 2.0f, 3.0f}, kTurned);
    // keep_hidden with Link shown (no form yet): nothing hidden, no call.
    f.Begin(g, kMain, kLink, 0, true);
    CHECK_FALSE(f.Hidden());
    CHECK_FALSE(f.Next(g));
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == CoopEnemyForms::BodyHide::kBits);
    Frame(g, f, kForm);  // (a form: Link hidden)
    REQUIRE(f.Hidden());
    // The form went while a switch is under way: Link stays hidden, his no-hit kept (no call), no "follow: off".
    f.Begin(g, kMain, kLink, 0, true);
    CHECK(f.Hidden());
    CHECK_FALSE(f.Next(g));
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == 0u);
    f.Begin(g, kMain, kLink, 0, true);
    CHECK(f.Hidden());
    // The next form is live: on as before.
    Frame(g, f, kForm);
    CHECK(f.Hidden());
    CHECK(std::count_if(said.begin(), said.end(),
                        [](const std::string& s) { return s.rfind("follow: off", 0) == 0; }) == 0);
    // The switch ended with no form: shown at once.
    f.Begin(g, kMain, kLink, 0, false);
    CHECK_FALSE(f.Hidden());
    CHECK((g.Get<std::uint32_t>(kLink + 0x4ac) & CoopEnemyForms::BodyHide::kBits) == CoopEnemyForms::BodyHide::kBits);
}

TEST_CASE("form follow: the form's sensor layers are logged once per form, as the game's layer setter reads them") {
    // design-form-attack A1 step 4 (f_71008d53c0: pending bit 12 -> [[body+0x60]+0x90], else [[body+0x150]+8] & 0x3f)
    Mem g;
    Lay(g);
    constexpr std::uint64_t kAtk = 0x1d000, kAtkPending = 0x1e000;
    LayBodies(g, kForm, 0x40000, {kFormEntity, kFormEntityPending}, {kFormSensor, kAtk, kAtkPending});
    g.Put<std::uint64_t>(kFormSensor + addr::kBodyLayerInfo, 0x30000);
    g.Put<std::uint32_t>(0x30000 + addr::kBodyLayerInfoLayer, 0x1c2);  // Player (2), high bits not the layer
    g.Put<std::uint64_t>(kAtk + addr::kBodyLayerInfo, 0x30100);
    g.Put<std::uint32_t>(0x30100 + addr::kBodyLayerInfoLayer, addr::kLayerPlayerAttack);
    g.Put<std::uint64_t>(kAtkPending + addr::kBodyLayerInfo, 0x30200);
    g.Put<std::uint32_t>(0x30200 + addr::kBodyLayerInfoLayer, addr::kLayerEnemyAttack);  // (the old layer)
    g.Put<std::uint64_t>(kAtkPending + addr::kBodyPendingB, 0x31000);
    g.Put<std::uint64_t>(0x31000 + addr::kBodyPendingFlags, addr::kBodyPendingLayerBit);
    g.Put<std::uint32_t>(0x31000 + addr::kBodyPendingLayer, addr::kLayerPlayerAttack);
    std::vector<std::string> said;
    Follow f([&](const std::string& s) { said.push_back(s); });
    LinkAt(g, {1.0f, 2.0f, 3.0f}, kTurned);
    Frame(g, f, kForm);
    Frame(g, f, kForm);
    const std::string want =
        "follow: the form's sensor layers: 2 7 7 (2 attack sensors on PlayerAttack, 1 target sensors on Player)";
    CHECK(std::count(said.begin(), said.end(), want) == 1);
    CHECK(std::count_if(said.begin(), said.end(),
                        [](const std::string& s) { return s.find("(its attack sensors hit)") != std::string::npos; }) == 0);
    // another form: logged again for it
    Frame(g, f, 0);
    Frame(g, f, kForm);
    CHECK(std::count(said.begin(), said.end(), want) == 2);
}

TEST_CASE("form follow: a sensor left on EnemyAttack or Enemy is named in the layers line") {
    CHECK(SensorLayersLine({3, 8, 7, 2}) ==
          "follow: the form's sensor layers: 3 8 7 2 (1 attack sensors on PlayerAttack, 1 target sensors on Player; "
          "still on EnemyAttack 1, on Enemy 1: the pack's edit did not reach them)");
    CHECK(SensorLayersLine({}) ==
          "follow: the form's sensor layers: (0 attack sensors on PlayerAttack, 0 target sensors on Player)");
}
