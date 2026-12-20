// SPDX-License-Identifier: GPL-3.0-or-later
// design-copy-feel-guards-0142 phase 1: the copy context counts feel requests (hookshot/src/coop_copy_feel.h,
// coop_copy_ctx.h, hos_coop_copy_feel.h; patch 0092).
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>

#include "coop_copy_ctx.h"
#include "coop_copy_feel.h"
#include "hos_coop_copy_ctx.h"
#include "hos_coop_copy_feel.h"
#include "hos_coop_copy_shot.h"

using CoopCopyCtx::Table;

namespace {
int g_ctx_a, g_ctx_b;
const void* const kA = &g_ctx_a;
const void* const kB = &g_ctx_b;
constexpr std::uint64_t kCopyActor = 0x2a000100, kSeatActor = 0x2a000200;
constexpr std::size_t kRumble = 0, kShake = 1, kNotice = 2, kShot = 3;

std::array<std::uint64_t, 32> Call(std::uint64_t lr) {
    std::array<std::uint64_t, 32> x{};
    x[0] = 0x7ff000;   // (the request on the caller's stack: never read)
    x[1] = 3;
    x[30] = lr;
    return x;
}
}  // namespace

TEST_CASE("copy feel: the three wrap ids are the rows, every other id is not a feel request") {
    CHECK(CoopCopyFeel::RowOf(HOS_COOP_WRAP_FEEL_RUMBLE) == kRumble);
    CHECK(CoopCopyFeel::RowOf(HOS_COOP_WRAP_FEEL_SHAKE) == kShake);
    CHECK(CoopCopyFeel::RowOf(HOS_COOP_WRAP_FEEL_NOTICE) == kNotice);
    for (std::uint32_t id : {HOS_COOP_WRAP_COPY_UPDATE, HOS_COOP_WRAP_SAVE_SET_W3, HOS_COOP_WRAP_SAVE_SET_W2,
                             HOS_COOP_WRAP_SAVE_SET_W1, 0u, 56u})
        CHECK_FALSE(CoopCopyFeel::RowOf(id));
    // The ids follow 0089's (52) and fit the 64-bit wrap mask of the hello.
    CHECK(HOS_COOP_WRAP_FEEL_FIRST == HOS_COOP_WRAP_SAVE_SET_W1 + 1);
    CHECK(HOS_COOP_WRAP_FEEL_LAST < 64u);
}

TEST_CASE("copy feel: a request inside another player's update counts by kind, outside it does not") {
    Table t;
    auto x = Call(0x804b17bc);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, x.data(), kA));   // our Link's own request: no note, nothing
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    auto k = t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, x.data(), kA);
    REQUIRE(k);
    CHECK(k->row == kRumble);
    CHECK(k->caller == 0x804b17bc);
    CHECK(k->kind == HOS_COOP_KIND_COPY);
    CHECK(k->actor == kCopyActor);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, x.data(), kA));   // the same caller again: counted, not named again
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_NOTICE, x.data(), kB));   // another context (our Link's thread): nothing
    auto n = Call(0x804adb0c);
    CHECK(t.Feel(HOS_COOP_WRAP_FEEL_NOTICE, n.data(), kA));         // another request: named once
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_SAVE_SET_W3, n.data(), kA));   // a setter is not a feel request
    // A seat's Link nested in the copy's update (another SP): its own kind.
    t.Enter(HOS_COOP_KIND_SEAT, kSeatActor, kA, 0x0f00);
    CHECK(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, x.data(), kA));         // same caller, another kind: named once more
    t.Leave(kA, 0x0f00);
    t.Leave(kA, 0x1000);
    CHECK(t.Open() == 0);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_SHAKE, x.data(), kA));    // after the update: nothing
    const auto f = t.FeelTotals();
    CHECK(f[kRumble][CoopCopyCtx::Kind::copy] == 2);
    CHECK(f[kRumble][CoopCopyCtx::Kind::seat] == 1);
    CHECK(f[kNotice][CoopCopyCtx::Kind::copy] == 1);
    CHECK(f[kShake][CoopCopyCtx::Kind::copy] == 0);
    // Count only: the registers stay as the game set them (the function runs as shipped).
    CHECK(x[0] == 0x7ff000);
    CHECK(x[1] == 3);
    CHECK(x[30] == 0x804b17bc);
}

TEST_CASE("copy feel: a stale note counts nothing and frees its context") {
    Table t;
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);   // (its update never returns: a longjmp out of it)
    CHECK(t.Open() == 1);
    for (std::uint32_t i = 0; i <= CoopCopyCtx::kStaleFrames + 1; ++i) t.OnFrame(1);
    auto x = Call(0x804b17bc);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, x.data(), kA));
    CHECK(t.Open() == 0);
    CHECK(t.FeelTotals()[kRumble][CoopCopyCtx::Kind::copy] == 0);
}

TEST_CASE("copy feel: the totals line comes when the counts changed, and names every request") {
    Table t;
    CHECK(t.OnFrame(1000).empty());
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    auto x = Call(0x804b17bc);
    t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, x.data(), kA);
    t.Feel(HOS_COOP_WRAP_FEEL_SHAKE, x.data(), kA);
    t.Leave(kA, 0x1000);
    const auto lines = t.OnFrame(1000 + CoopCopyCtx::kLineEveryMs);
    REQUIRE(lines.size() == 2);   // the 60 s line (a note opened) and the feel line
    CHECK(lines[1] ==
          "copy ctx: feel (totals): rumble copy 1 seat 0 named 0; camera shake copy 1 seat 0 named 0; HUD notice copy 0 "
          "seat 0 named 0; shot copy 0 seat 0 named 0; callers 2");
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    t.Leave(kA, 0x1000);
    const auto again = t.OnFrame(1000 + 2 * CoopCopyCtx::kLineEveryMs);
    REQUIRE(again.size() == 1);   // a note, no new feel request: no feel line
    CHECK(again[0].find("copy ctx: 60 s:") == 0);
}

TEST_CASE("copy feel: more callers than the list holds are counted, the line says the list is full") {
    CoopCopyFeel::Counters c;
    std::size_t named = 0;
    for (std::uint64_t i = 0; i < CoopCopyFeel::kCallers + 10; ++i)
        if (c.Count(kRumble, 0, HOS_COOP_KIND_COPY, kCopyActor, 0x80000000 + 4 * i)) ++named;
    CHECK(named == CoopCopyFeel::kCallers);
    CHECK(c.CallersFull());
    CHECK(c.Now()[kRumble][0] == CoopCopyFeel::kCallers + 10);
    CHECK_FALSE(c.Count(CoopCopyFeel::kFeels, 0, HOS_COOP_KIND_COPY, kCopyActor, 1));
    CHECK(CoopCopyFeel::Line(c.Now(), c.Callers(), c.CallersFull()).find("(caller list full)") != std::string::npos);
}

TEST_CASE("copy feel phase 2: refuse skips a copy's request with the function's own nothing answer, seats keep theirs") {
    Table t;
    CHECK(t.OnFrame(1000).empty());
    // Off (the default until the owner check): counted, the call runs, the registers are the game's.
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    auto off = Call(0x804b17bc);
    bool skip = true;
    auto k0 = t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, off.data(), kA, &skip);
    REQUIRE(k0);
    CHECK_FALSE(k0->refused);
    CHECK_FALSE(skip);
    CHECK(off[0] == 0x7ff000);

    t.SetRefuse(true);
    // A copy: each request skipped, x0 (x1) the function's own "nothing" answer.
    auto r = Call(0x804b1800);
    auto kr = t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, r.data(), kA, &skip);
    REQUIRE(kr);
    CHECK(kr->refused);
    CHECK(skip);
    CHECK(r[0] == 0);
    CHECK(r[1] == 0);   // rumble: x0:x1 0:0
    auto s = Call(0x804b1900);
    CHECK(t.Feel(HOS_COOP_WRAP_FEEL_SHAKE, s.data(), kA, &skip));
    CHECK(skip);
    CHECK(s[0] == 0xffffffffu);   // camera shake: w0 -1
    CHECK(s[1] == 3);             // (x1 left alone)
    auto n = Call(0x804adb0c);
    CHECK(t.Feel(HOS_COOP_WRAP_FEEL_NOTICE, n.data(), kA, &skip));
    CHECK(skip);
    CHECK(n[0] == 0);   // HUD notice: w0 0
    // A known caller is skipped again without a new line.
    auto again = Call(0x804b1800);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, again.data(), kA, &skip));
    CHECK(skip);
    CHECK(again[0] == 0);
    // A seat's Link nested in it: its own feel (it plays at this PC).
    t.Enter(HOS_COOP_KIND_SEAT, kSeatActor, kA, 0x0f00);
    auto seat = Call(0x804b1800);
    CHECK(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, seat.data(), kA, &skip));
    CHECK_FALSE(skip);
    CHECK(seat[0] == 0x7ff000);
    t.Leave(kA, 0x0f00);
    t.Leave(kA, 0x1000);
    // A name alone (our own form): never refused.
    t.Enter(HOS_COOP_KIND_NAMED, kCopyActor, kA, 0x2000);
    auto form = Call(0x804b1a00);
    CHECK(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, form.data(), kA, &skip));
    CHECK_FALSE(skip);
    t.Leave(kA, 0x2000);
    // Our own Link (no note): nothing, the call runs.
    auto ours = Call(0x804b1800);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_FEEL_RUMBLE, ours.data(), kA, &skip));
    CHECK_FALSE(skip);
    CHECK(ours[0] == 0x7ff000);
    // The feel line names the refusals.
    const auto lines = t.OnFrame(1000 + CoopCopyCtx::kLineEveryMs);
    bool said = false;
    for (const auto& l : lines) said = said || l.find("; refused rumble 2 camera shake 1 HUD notice 1") != std::string::npos;
    CHECK(said);
}

TEST_CASE("copy shot (U3, patches-v4 0082): a copy's shoot node is refused with x0 kept, a seat, a form and our Link keep theirs") {
    CHECK(CoopCopyFeel::RowOf(HOS_COOP_WRAP_COPY_SHOOT) == kShot);
    CHECK(CoopCopyFeel::kRows[kShot].keep_x0);
    CHECK(CoopCopyFeel::kRows[kShot].refuse);
    CHECK(HOS_COOP_WRAP_COPY_SHOOT > HOS_COOP_WRAP_FEEL_LAST);
    CHECK(HOS_COOP_WRAP_COPY_SHOOT < 64u);
    // The done state the module writes is the function's own end's: top bits 10, the low 30 bits kept.
    CHECK(((0x4000'0123u & HOS_COOP_COPY_SHOOT_KEEP) | HOS_COOP_COPY_SHOOT_DONE) == 0x8000'0123u);
    CHECK(((0xc000'0007u & HOS_COOP_COPY_SHOOT_KEEP) | HOS_COOP_COPY_SHOOT_DONE) == 0x8000'0007u);
    Table t;
    CHECK(t.OnFrame(1000).empty());
    bool skip = true;
    // Refuse off: counted only, the node runs.
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    auto off = Call(0x82964000);
    off[0] = 0x3a0000;   // (the node)
    auto k0 = t.Feel(HOS_COOP_WRAP_COPY_SHOOT, off.data(), kA, &skip);
    REQUIRE(k0);
    CHECK_FALSE(skip);
    CHECK_FALSE(k0->refused);
    t.SetRefuse(true);
    // A copy (another player's real Player aiming its bow): refused, x0 still the node (void: no answer).
    auto c = Call(0x82964100);
    c[0] = 0x3a0000;
    auto k = t.Feel(HOS_COOP_WRAP_COPY_SHOOT, c.data(), kA, &skip);
    REQUIRE(k);
    CHECK(k->refused);
    CHECK(skip);
    CHECK(c[0] == 0x3a0000);
    CHECK(c[1] == 3);
    // A local seat's Link nested in it: its shot is its own (it plays at this PC).
    t.Enter(HOS_COOP_KIND_SEAT, kSeatActor, kA, 0x0f00);
    auto seat = Call(0x82964100);
    CHECK(t.Feel(HOS_COOP_WRAP_COPY_SHOOT, seat.data(), kA, &skip));
    CHECK_FALSE(skip);
    t.Leave(kA, 0x0f00);
    t.Leave(kA, 0x1000);
    // A name alone (our own form, a shot): never refused.
    t.Enter(HOS_COOP_KIND_NAMED, kCopyActor, kA, 0x2000);
    auto form = Call(0x82964200);
    CHECK(t.Feel(HOS_COOP_WRAP_COPY_SHOOT, form.data(), kA, &skip));
    CHECK_FALSE(skip);
    t.Leave(kA, 0x2000);
    // Our own Link, an enemy (no note): nothing, the node runs.
    auto ours = Call(0x82964100);
    CHECK_FALSE(t.Feel(HOS_COOP_WRAP_COPY_SHOOT, ours.data(), kA, &skip));
    CHECK_FALSE(skip);
    CHECK(t.FeelTotals()[kShot][CoopCopyCtx::Kind::copy] == 2);
    CHECK(t.FeelTotals()[kShot][CoopCopyCtx::Kind::seat] == 1);
    const auto lines = t.OnFrame(1000 + CoopCopyCtx::kLineEveryMs);
    bool said = false;
    for (const auto& l : lines) said = said || l.find("HUD notice 0 shot 1") != std::string::npos;
    CHECK(said);
}
