// SPDX-License-Identifier: GPL-3.0-or-later
//
// The real second Player's input on the wire (coop_native_input.h, PLAYER_INPUT; docs/native-player.md step 2).
#include <doctest/doctest.h>

#include <cmath>
#include <optional>

#include "coop/protocol/codec.hpp"
#include "coop_native_input.h"

namespace proto = coop::protocol;
using namespace CoopNativeInput;

namespace {

// Each frame is told apart by its move stick x (Id): the copy gets no button (MovementOnly).
Frame Held(std::uint16_t hold, std::optional<float> x = std::nullopt, float y = 0.0f) {
    Frame f;
    f.held = hold;
    f.sticks = {x ? *x : hold * 0.001f, y, 0.5f, -0.5f};
    return f;
}

int Id(const Frame& f) { return static_cast<int>(std::lround(f.sticks[0] * 1000.0f)); }

Frame Pressed(std::uint16_t edge) {
    Frame f;
    f.pressed = edge;
    f.sticks[0] = edge * 0.001f;
    return f;
}

bool Encodes(const proto::PlayerInput& m) {
    std::vector<std::uint8_t> out;
    return proto::encode(proto::Message{m}, out) == proto::Error::none;
}

// A camera looking along `yaw` (radians) on the ground: forward (sin, cos), right turned a quarter from it.
View Looking(float yaw) {
    return View{std::cos(yaw), -std::sin(yaw), std::sin(yaw), std::cos(yaw)};
}

}  // namespace

TEST_CASE("native input: every frame arrives once, in order, over repeated and lost messages") {
    Sender s;
    Receiver r;
    const View none{};
    CHECK_FALSE(s.Make(none).has_value());  // nothing new: nothing sent

    s.Push({Held(1), Pressed(4)});
    auto m1 = s.Make(none);
    REQUIRE(m1);
    CHECK(m1->sequence == 0);
    auto got = r.Accept(*m1, none);
    REQUIRE(got.size() == 2);
    CHECK(Id(got[0]) == 1);
    CHECK(Id(got[1]) == 4);

    s.Push({Held(2)});
    auto m2 = s.Make(none);
    REQUIRE(m2);
    CHECK(m2->sequence == 0);  // the two frames before again, then the new one
    REQUIRE(Encodes(*m2));
    got = r.Accept(*m2, none);
    REQUIRE(got.size() == 1);  // the press is not given twice
    CHECK(Id(got[0]) == 2);
    CHECK(r.Accept(*m2, none).empty());  // the same message again: nothing

    // m3 is lost; m4 still carries m3's frame.
    s.Push({Pressed(8)});
    auto m3 = s.Make(none);
    s.Push({Held(3)});
    auto m4 = s.Make(none);
    REQUIRE(m3);
    REQUIRE(m4);
    got = r.Accept(*m4, none);
    REQUIRE(got.size() == 2);
    CHECK(Id(got[0]) == 8);
    CHECK(Id(got[1]) == 3);
    CHECK(r.Accept(*m3, none).empty());  // m3 late: already given
    CHECK(r.Next() == 5);

    // Two lost in a row: the frames between are gone, the newest still come.
    s.Push({Held(4)});
    (void)s.Make(none);
    s.Push({Held(5)});
    (void)s.Make(none);
    s.Push({Held(6)});
    got = r.Accept(*s.Make(none), none);
    REQUIRE(got.size() == 2);
    CHECK(Id(got[0]) == 5);
    CHECK(Id(got[1]) == 6);
}

TEST_CASE("native input: a stall gives up the oldest frames, never more than one message holds") {
    Sender s;
    std::vector<Frame> many;
    for (int i = 0; i < 100; ++i) many.push_back(Held(static_cast<std::uint16_t>(i)));
    s.Push(many);
    auto m = s.Make(View{});
    REQUIRE(m);
    CHECK(m->frames[0] == Sender::kMaxFrames);
    CHECK(m->sequence == 100 - Sender::kMaxFrames);
    CHECK(Encodes(*m));
    Receiver r;
    const auto got = r.Accept(*m, View{});
    REQUIRE(got.size() == Sender::kMaxFrames);
    CHECK(Id(got.back()) == 99);
}

TEST_CASE("native input: a sender that starts again is followed, not ignored") {
    Sender a;
    Receiver r;
    for (int i = 0; i < 50; ++i) {
        a.Push(std::vector<Frame>(20, Held(1)));
        (void)r.Accept(*a.Make(View{}), View{});
    }
    CHECK(r.Next() == 1000);
    Sender b;  // a rejoin: its count starts at 0
    b.Push({Held(7)});
    const auto got = r.Accept(*b.Make(View{}), View{});
    REQUIRE(got.size() == 1);
    CHECK(Id(got[0]) == 7);
}

TEST_CASE("native input: the camera stick never reaches the copy, the move stick keeps its world direction") {
    Sender s;
    Receiver r;
    // The sender looks along +z and pushes straight up (forward): the world direction is +z.
    s.Push({Held(0, 0.0f, 1.0f)});
    const auto m = s.Make(Looking(0.0f));
    REQUIRE(m);
    // We look along +x: +z is to our left... or right, whatever the handedness: the stick must give +z back.
    const View ours = Looking(1.5707963f);
    const auto got = r.Accept(*m, ours);
    REQUIRE(got.size() == 1);
    CHECK(got[0].sticks[2] == 0.0f);
    CHECK(got[0].sticks[3] == 0.0f);
    const float wx = got[0].sticks[0] * ours[0] + got[0].sticks[1] * ours[2];
    const float wz = got[0].sticks[0] * ours[1] + got[0].sticks[1] * ours[3];
    CHECK(wx == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(wz == doctest::Approx(1.0f).epsilon(0.001));

    // No camera on either side: the stick as it came.
    Frame f = Held(0, 0.3f, -0.4f);
    Restick(f, View{}, ours);
    CHECK(f.sticks[0] == 0.3f);
    CHECK(f.sticks[1] == -0.4f);
}

TEST_CASE("native input: a camera's ground directions from its matrix") {
    std::array<float, 16> m{};
    m[0] = 2.0f;   // clip x grows with world x
    m[14] = 3.0f;  // clip w grows with world z
    const auto v = ViewOf(m);
    REQUIRE(v);
    CHECK((*v)[0] == 1.0f);
    CHECK((*v)[1] == 0.0f);
    CHECK((*v)[2] == 0.0f);
    CHECK((*v)[3] == 1.0f);
    std::array<float, 16> down{};
    down[0] = 1.0f;
    down[13] = 1.0f;  // looking straight down: no forward on the ground
    CHECK_FALSE(ViewOf(down).has_value());
}

// Row 11 P6: a copy must never open a door, start a talk, play the Ocarina or use an item of this game's save.
TEST_CASE("native input: a copy gets its move stick only, no button and no camera stick, sent or received") {
    Frame all;
    all.pressed = 0xffff;
    all.held = 0xffff;
    all.released = 0xff;
    all.sticks = {0.25f, -0.75f, 1.0f, -1.0f};
    const Frame m = CoopPlayerInput::MovementOnly(all);
    CHECK(m.pressed == 0);
    CHECK(m.held == 0);
    CHECK(m.released == 0);
    CHECK((m.sticks == std::array<float, 4>{0.25f, -0.75f, 0.0f, 0.0f}));
    CHECK(m.Level());

    // Each button bit alone, as pressed, held and released: nothing of it is sent.
    for (int bit = 0; bit < 16; ++bit) {
        Sender s;
        Frame f;
        f.pressed = static_cast<std::uint16_t>(1u << bit);
        f.held = static_cast<std::uint16_t>(1u << bit);
        f.released = bit < 8 ? static_cast<std::uint8_t>(1u << bit) : 0;
        f.sticks = {0.5f, 0.5f, 0.5f, 0.5f};
        s.Push({f});
        const auto msg = s.Make(View{});
        REQUIRE(msg);
        const auto sent = CoopPlayerInput::DecodeBatch(msg->frames.data(), msg->frames.size());
        REQUIRE(sent);
        REQUIRE(sent->size() == 1);
        INFO("bit " << bit);
        CHECK((*sent)[0].pressed == 0);
        CHECK((*sent)[0].held == 0);
        CHECK((*sent)[0].released == 0);
        CHECK((*sent)[0].sticks[2] == 0.0f);
        CHECK((*sent)[0].sticks[0] == 0.5f);
    }

    // A message from a game without the mask (an older or changed build): the receiver drops the buttons too.
    proto::PlayerInput raw;
    raw.player_number = 2;
    raw.sequence = 0;
    raw.frames = CoopPlayerInput::EncodeBatch({all, all});
    Receiver r;
    const auto got = r.Accept(raw, View{});
    REQUIRE(got.size() == 2);
    for (const Frame& f : got) {
        CHECK(f.pressed == 0);
        CHECK(f.held == 0);
        CHECK(f.released == 0);
        CHECK(f.sticks[2] == 0.0f);
        CHECK(f.sticks[3] == 0.0f);
    }
}


// ---- design-native-copies-uses-0144 U1: CONFIRMED EDGES ----------------------------------------------------------

namespace {
Frame Words(std::uint16_t pressed, std::uint16_t held, std::uint8_t released = 0) {
    Frame f;
    f.pressed = pressed;
    f.held = held;
    f.released = released;
    f.sticks = {0.25f, 0.5f, 1.0f, -1.0f};
    return f;
}
}  // namespace

TEST_CASE("live uses: the families are N-U1's AS commands, the same for both ages, no aim, lock-on or dodge") {
    CHECK(UseOf("Rolling") == Use::roll);
    for (const char* c : {"CrouchGuard", "CrouchGuardFailHit", "GuardFailHit", "GuardBreak"}) CHECK(UseOf(c) == Use::guard);
    for (const char* c : {"CutS1", "CutS2", "CutS3", "CutS4", "CutS5", "CutSF", "CutReverse", "CutReverseQuick",
                          "StepCut", "StepCutApproach", "SwordStopped"}) {
        CHECK(UseOf(c) == Use::sword);
    }
    // U4: spin / charge, jump attack, the hammer's own pound commands.
    for (const char* c : {"ChargeWait", "ChargeMove", "ChargeAttack", "ChargeAttackReverse"}) CHECK(UseOf(c) == Use::spin);
    for (const char* c : {"CutJumpSt", "CutJumpEd", "CutJumpLand", "CutAfterJumpSt", "CutAfterLand"}) {
        CHECK(UseOf(c) == Use::jump);
    }
    for (const char* c : {"CutHammerAfter", "CutHammerNoGround"}) CHECK(UseOf(c) == Use::hammer);
    // Never (or not yet): moves, dodges, lock-on, the mirror beam and Nayru's guard, aim and shots (U3), upper twins,
    // the Deku nut throw (N-U2: its create cannot be refused without a patch) and the stick's ignition (no press).
    for (const char* c : {"", "Move", "Wait", "SideStep", "BackFlip", "LockOnWait", "GuardBeam", "GuardNayru",
                          "BowShootUpper", "BoomerangThrowUpper", "HookshotReturnUpper", "DekuNutThrow",
                          "DekuStickIgnition", "DekuStickBurnedUpper", "AttackA", "Roll", "Guard", "Hammer", "Stick",
                          "Throw"}) {
        INFO(c);
        CHECK(UseOf(c) == Use::none);
    }
}

TEST_CASE("live uses U4: armed, feel and chain rules of the families") {
    for (Use u : {Use::sword, Use::spin, Use::jump, Use::hammer}) CHECK(Armed(u));
    for (Use u : {Use::none, Use::roll, Use::guard}) CHECK_FALSE(Armed(u));
    for (Use u : {Use::spin, Use::jump, Use::hammer}) CHECK(NeedsFeelGuard(u));
    for (Use u : {Use::none, Use::roll, Use::guard, Use::sword}) CHECK_FALSE(NeedsFeelGuard(u));
    CHECK(Chained(Use::sword, Use::spin));
    CHECK(Chained(Use::jump, Use::sword));
    CHECK(Chained(Use::sword, Use::hammer));
    CHECK(Chained(Use::roll, Use::roll));
    CHECK_FALSE(Chained(Use::roll, Use::sword));
    CHECK_FALSE(Chained(Use::guard, Use::spin));
    CHECK_FALSE(Chained(Use::none, Use::sword));
    CHECK_FALSE(Chained(Use::sword, Use::none));
    CHECK(std::string(UseName(Use::spin)) == "spin");
    CHECK(std::string(UseName(Use::jump)) == "jump");
    CHECK(std::string(UseName(Use::hammer)) == "hammer");
}

TEST_CASE("live uses U4: a swing held into its charge keeps the given press held, another family releases it") {
    ConfirmGate g;
    g.Heard(Words(0x2, 0x2), 1000);           // B
    CHECK(g.Enter(Use::sword, 1050) == 1);    // CutS1
    CHECK(g.Give(Words(0, 0x2), 1060).pressed == 0x2);
    g.Heard(Words(0, 0x2), 1100);             // still held
    CHECK(g.Enter(Use::spin, 1300) == 0);     // ChargeWait: the same press, no new edge
    Frame out = g.Give(Words(0, 0x2), 1310);
    CHECK(out.pressed == 0);
    CHECK(out.held == 0x2);                   // kept: the charge goes on
    CHECK(out.released == 0);
    CHECK(g.Current() == Use::spin);
    g.Heard(Words(0, 0), 1500);               // they let go: the spin is let off
    out = g.Give(Words(0, 0), 1510);
    CHECK(out.held == 0);
    // A roll after a held swing: not one chain, the level ends.
    g.Heard(Words(0x2, 0x2), 2000);
    CHECK(g.Enter(Use::sword, 2010) == 1);
    CHECK(g.Give(Words(0, 0x2), 2020).held == 0x2);
    g.Heard(Words(0x1, 0x3), 2300);
    CHECK(g.Enter(Use::roll, 2340) == 1);
    out = g.Give(Words(0, 0x3), 2350);
    CHECK(out.pressed == 0x1);
    CHECK(out.held == 0x1);                   // B's level ended with the swing's family
    // A press beside a chain step (a C item while the swing turns into its charge): the step never gives it.
    g.Leave();
    g.Heard(Words(0, 0), 2900);
    g.Heard(Words(0x2, 0x2), 3000);
    CHECK(g.Enter(Use::sword, 3010) == 1);
    CHECK(g.Give(Words(0, 0x2), 3020).pressed == 0x2);
    g.Heard(Words(0x40, 0x42), 3200);         // a C press, after the swing's entry window
    CHECK(g.Enter(Use::spin, 3250) == 0);     // the charge: no new press
    out = g.Give(Words(0, 0x42), 3260);
    CHECK(out.pressed == 0);
    CHECK(out.held == 0x2);
    g.Heard(Words(0x40, 0x42), 3300);         // a press heard right after the step: not the step's either
    CHECK(g.Give(Words(0, 0x42), 3310).pressed == 0);
    const auto c = g.TakeCounts();
    CHECK(c.given[static_cast<std::size_t>(Use::sword)] == 3);
    CHECK(c.given[static_cast<std::size_t>(Use::roll)] == 1);
    CHECK(c.given[static_cast<std::size_t>(Use::spin)] == 0);
}

TEST_CASE("live uses U4: a jump attack's press is confirmed by the jump family, a nut throw's never") {
    ConfirmGate g;
    g.Heard(Words(0x1, 0x1), 3000);           // A while Z-targeting
    CHECK(g.Enter(Use::jump, 3040) == 1);     // CutJumpSt
    CHECK(g.Give(Words(0, 0x1), 3050).pressed == 0x1);
    CHECK(g.Enter(Use::sword, 3400) == 0);    // CutAfterLand -> a swing: one chain, nothing new
    g.Heard(Words(0, 0), 3500);
    g.Leave();
    g.Heard(Words(0x40, 0x40), 4000);         // a nut's C press: DekuNutThrow is no family
    CHECK(g.Enter(UseOf("DekuNutThrow"), 4040) == 0);
    CHECK(g.Give(Words(0, 0x40), 4050).pressed == 0);
    CHECK(g.Give(Words(0, 0x40), 4300).pressed == 0);
    CHECK(g.TakeCounts().dropped == 1);
}

TEST_CASE("live uses: an edge reaches the copy once, only when their command confirms it within kConfirmMs") {
    ConfirmGate g;
    std::uint64_t t = 10'000;
    g.Heard(Words(0x1, 0x1), t);
    CHECK(g.WordsSeen());
    // Before any confirm: nothing given (MovementOnly).
    Frame out = g.Give(Words(0x1, 0x1), t + 5);
    CHECK(out.pressed == 0);
    CHECK(out.held == 0);
    CHECK(out.sticks[0] == 0.25f);
    CHECK(out.sticks[2] == 0.0f);  // never the camera stick
    CHECK(g.Enter(Use::roll, t + ConfirmGate::kConfirmMs) == 1);
    out = g.Give(Words(0, 0x1), t + 160);
    CHECK(out.pressed == 0x1);     // given once
    CHECK(out.held == 0x1);
    out = g.Give(Words(0, 0x1), t + 176);
    CHECK(out.pressed == 0);       // a repeat never presses twice
    CHECK(out.held == 0x1);        // held while they hold it
    g.Heard(Words(0, 0), t + 180);  // they let go
    out = g.Give(Words(0, 0), t + 192);
    CHECK(out.held == 0);
    CHECK(g.Give(Words(0, 0), t + 208).held == 0);
    const auto c = g.TakeCounts();
    CHECK(c.given[static_cast<std::size_t>(Use::roll)] == 1);
    CHECK(c.dropped == 0);
}

TEST_CASE("live uses: an edge no command confirms is dropped, and an older one never confirms a later command") {
    ConfirmGate g;
    std::uint64_t t = 50'000;
    g.Heard(Words(0x10, 0x10), t);      // a press for a door, a talk, the Ocarina...
    g.Heard(Words(0, 0x10), t + 16);
    CHECK(g.Give(Words(0, 0x10), t + 100).held == 0);
    CHECK(g.Enter(Use::guard, t + ConfirmGate::kConfirmMs + 1) == 0);  // too late: not theirs
    const Frame out = g.Give(Words(0, 0x10), t + 200);
    CHECK(out.pressed == 0);
    CHECK(out.held == 0);
    CHECK(g.TakeCounts().dropped == 1);
}

TEST_CASE("live uses: their command may come first, a press within kConfirmMs after it is confirmed") {
    ConfirmGate g;
    g.Heard(Words(0, 0), 900);  // (their words seen: a sender of this build)
    CHECK(g.Enter(Use::sword, 1000) == 0);
    g.Heard(Words(0x2, 0x2), 1000 + ConfirmGate::kConfirmMs);
    CHECK(g.Give(Words(0x2, 0x2), 1160).pressed == 0x2);
    // A combo's next swing: the next command of the family confirms the next press.
    g.Heard(Words(0, 0), 1200);
    g.Heard(Words(0x2, 0x2), 1300);
    CHECK(g.Enter(Use::sword, 1350) == 1);
    CHECK(g.Give(Words(0, 0x2), 1360).pressed == 0x2);
    CHECK(g.GivenMs() == 1350);
}

TEST_CASE("live uses: one press per entry: another button pressed before or just after the use is never given") {
    ConfirmGate g;
    g.Heard(Words(0x40, 0x40), 1000);  // a C item press: their game did something else with it
    g.Heard(Words(0, 0), 1016);
    g.Heard(Words(0x1, 0x1), 1060);    // the roll's press
    CHECK(g.Enter(Use::roll, 1100) == 1);
    g.Heard(Words(0x2, 0x3), 1120);    // the sword pressed during the roll, inside kConfirmMs of the entry
    Frame out = g.Give(Words(0, 0x3), 1130);
    CHECK(out.pressed == 0x1);         // only the roll's press
    CHECK(out.held == 0x1);
    out = g.Give(Words(0, 0x3), 1146);
    CHECK(out.pressed == 0);
    CHECK((out.held & 0x2) == 0);      // the sword's level never follows
    const auto c = g.TakeCounts();
    CHECK(c.dropped == 1);             // the C press
    CHECK(c.given[static_cast<std::size_t>(Use::roll)] == 1);
    // The waiting sword press is given only when their command enters its own family (a new entry).
    CHECK(g.Enter(Use::sword, 1200) == 1);
    CHECK(g.Give(Words(0, 0x2), 1210).pressed == 0x2);
    // Their command came first: one press is confirmed after it, the next waits.
    ConfirmGate h;
    h.Heard(Words(0, 0), 900);
    CHECK(h.Enter(Use::guard, 1000) == 0);
    h.Heard(Words(0x8, 0x8), 1050);
    h.Heard(Words(0x40, 0x48), 1070);
    out = h.Give(Words(0, 0x48), 1080);
    CHECK(out.pressed == 0x8);
    CHECK(out.held == 0x8);
}

TEST_CASE("live uses: the held level ends when their command leaves the family, with its released bit") {
    ConfirmGate g;
    // held bit 3 is controller bit 4, released bit 0 (the read's layout).
    CHECK(ReleasedOf(0x8) == 0x1);
    CHECK(ReleasedOf(0x1) == 0);
    g.Heard(Words(0x8, 0x8), 100);
    CHECK(g.Enter(Use::guard, 150) == 1);
    CHECK(g.Give(Words(0, 0x8), 160).held == 0x8);
    CHECK(g.Give(Words(0, 0x8), 176).held == 0x8);   // shield up while they hold it
    g.Leave();                                       // their command left the guard
    const Frame out = g.Give(Words(0, 0x8), 192);
    CHECK(out.held == 0);
    CHECK(out.released == 0x1);
    CHECK(g.Give(Words(0x8, 0x8), 208).held == 0);    // nothing more until a new confirm
    // A tap released before the confirmed press is given: pressed, then released at the next read.
    g.Heard(Words(0x8, 0x8), 300);
    g.Heard(Words(0, 0, 0x1), 316);
    CHECK(g.Enter(Use::guard, 330) == 1);
    Frame a = g.Give(Words(0, 0), 340);
    CHECK(a.pressed == 0x8);
    CHECK(a.held == 0x8);
    a = g.Give(Words(0, 0), 356);
    CHECK(a.held == 0);
    CHECK(a.released == 0x1);
}

TEST_CASE("live uses: reset (scene, parked, a new copy) and leaving forget the waiting edges, per player") {
    Gates& gates = TheGates();
    gates.ResetAll();
    for (std::uint8_t n = 2; n <= 5; ++n) gates.Heard(n, {Words(0x1, 0x1)}, 1000 + n);
    gates.Reset(3);         // parked
    gates.Reset(4, true);   // left
    CHECK(gates.Of(2).words_seen);
    CHECK(gates.Of(3).words_seen);     // (a reset keeps that their game sends words)
    CHECK_FALSE(gates.Of(3).waiting);
    CHECK_FALSE(gates.Of(4).words_seen);
    CHECK(gates.Enter(2, Use::roll, 1050) == 1);
    CHECK(gates.Enter(3, Use::roll, 1050) == 0);
    CHECK(gates.Enter(5, Use::guard, 1050) == 1);
    CHECK(gates.Give(2, Words(0, 0x1), 1060).pressed == 0x1);
    CHECK(gates.Give(3, Words(0, 0x1), 1060).pressed == 0);
    CHECK(gates.Give(5, Words(0, 0x1), 1060).pressed == 0x1);
    CHECK(gates.Of(5).current == Use::guard);
    CHECK(gates.Give(0, Words(0x1, 0x1), 1060).pressed == 0);   // not a player number
    CHECK(gates.Give(17, Words(0x1, 0x1), 1060).pressed == 0);
    gates.ResetAll();
}

TEST_CASE("live uses: with the switch on the words are sent and kept, never the camera stick, off: as before") {
    Frame all = Words(0x1, 0x3, 0x4);
    Sender s;
    s.SetWords(true);
    s.Push({all});
    const auto msg = s.Make(View{});
    REQUIRE(msg);
    const auto sent = CoopPlayerInput::DecodeBatch(msg->frames.data(), msg->frames.size());
    REQUIRE(sent);
    REQUIRE(sent->size() == 1);
    CHECK((*sent)[0].pressed == 0x1);
    CHECK((*sent)[0].held == 0x3);
    CHECK((*sent)[0].released == 0x4);
    CHECK((*sent)[0].sticks[2] == 0.0f);
    CHECK((*sent)[0].sticks[3] == 0.0f);
    Receiver on;
    on.SetWords(true);
    proto::PlayerInput raw;
    raw.player_number = 2;
    raw.frames = CoopPlayerInput::EncodeBatch({all});
    auto got = on.Accept(raw, View{});
    REQUIRE(got.size() == 1);
    CHECK(got[0].held == 0x3);
    CHECK(got[0].sticks[2] == 0.0f);
    Receiver off;  // an older receiver (or the switch off): the words go
    got = off.Accept(raw, View{});
    REQUIRE(got.size() == 1);
    CHECK(got[0].held == 0);
    CHECK(got[0].pressed == 0);
}


// ---- design-native-copies-uses-0144 U3: shots ---------------------------------------------------------------------
TEST_CASE("live uses U3: bow (and slingshot) and hookshot families are N-U1's commands, upper twins and the boomerang are not") {
    for (const char* c : {"BowCharge", "BowReLoad", "BowShoot"}) CHECK(UseOf(c) == Use::bow);
    for (const char* c : {"HookshotShoot", "HookshotAimEd", "HookshotCancel", "HookshotHit", "HookshotMove",
                          "HookshotMoveEd", "HookshotReturn", "HookshotStings", "HookshotCatch"}) {
        CHECK(UseOf(c) == Use::hookshot);
    }
    for (const char* c : {"BowAim", "HookAim", "BowShootUpper", "BoomerangThrow", "BoomerangCatch",
                          "BoomerangThrowUpper", "HookshotReturnUpper", "DekuNutThrow", "ItemEmpty", "WeaponEmpty"}) {
        INFO(c);
        CHECK(UseOf(c) == Use::none);
    }
    CHECK(Shoots(Use::bow));
    CHECK(Shoots(Use::hookshot));
    CHECK_FALSE(Shoots(Use::sword));
    CHECK(std::string(UseName(Use::bow)) == "bow");
    CHECK(std::string(UseName(Use::hookshot)) == "hookshot");
    CHECK(static_cast<std::size_t>(Use::hookshot) < kUseCount);
}

TEST_CASE("live uses U3: aim is off until N-U4 is proven, LICHII_COOP_LIVE_AIM=1 turns it on, shots need both") {
    CHECK_FALSE(kAimProven);
    CHECK(AimSwitchFrom(nullptr) == kAimProven);
    CHECK(AimSwitchFrom("") == kAimProven);
    CHECK(AimSwitchFrom("1"));
    CHECK(AimSwitchFrom("on"));
    CHECK_FALSE(AimSwitchFrom("0"));
    CHECK_FALSE(AimSwitchFrom("off"));
    CHECK(AimSwitchFrom("yes") == kAimProven);
    LiveAimForce() = -1;
    ShotGuardOn() = false;
    CHECK_FALSE(ShotsLive());
    LiveAimForce() = 1;
    CHECK_FALSE(ShotsLive());          // the switch alone: no wrap, no shot guard
    ShotGuardOn() = true;
    CHECK(ShotsLive());
    CHECK(AimWatch::Watching());
    LiveAimForce() = 0;
    CHECK_FALSE(ShotsLive());          // the wrap alone: aim not allowed
    CHECK_FALSE(AimWatch::Watching());
    ShotGuardOn() = false;
    LiveAimForce() = -1;
}

TEST_CASE("live uses U3 (N-U4): the aim camera watch counts our camera word's changes apart while a copy aims") {
    AimWatch w;
    CHECK_FALSE(w.Line(10'000));       // nothing aimed: no line
    w.Word(0x10, false);
    w.Word(0x10, false);
    w.Word(0x30, false);               // our own move: counted apart
    CHECK_FALSE(w.Line(10'000));       // still no copy aimed: no line
    w.Word(0x30, true);
    w.Word(0x30, true);                // a copy aims, our camera stays
    auto line = w.Line(10'000);
    REQUIRE(line);
    CHECK(*line == "live use: aim camera watch (N-U4, LICHII_COOP_LIVE_AIM): a copy aimed 2 camera updates, our camera's "
                   "state word changed 0 times then (bits 0); 1 times while none aimed (bits 0x20)");
    w.Word(0x1030, true);              // a copy aims and our word changes: the FAIL count
    CHECK_FALSE(w.Line(12'000));       // at most every kLineMs
    line = w.Line(15'000);
    REQUIRE(line);
    CHECK(line->find("a copy aimed 3 camera updates, our camera's state word changed 1 times then (bits 0x1000)") !=
          std::string::npos);
    CHECK_FALSE(w.Line(30'000));       // no copy aimed since: quiet
    CHECK(w.Now().aim_changes == 1);
}
