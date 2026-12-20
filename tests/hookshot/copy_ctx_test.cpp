// SPDX-License-Identifier: GPL-3.0-or-later
// design-copy-context-0142 phase 1: the copy context (hookshot/src/coop_copy_ctx.h, hos_coop_copy_ctx.h; patch 0089).
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>

#include "coop_copy_ctx.h"
#include "hos_coop_copy_ctx.h"

using CoopCopyCtx::Table;

namespace {
int g_ctx_a, g_ctx_b;   // two guest contexts (only their addresses are used)
const void* const kA = &g_ctx_a;
const void* const kB = &g_ctx_b;
constexpr std::uint64_t kCopyActor = 0x2a000100, kSeatActor = 0x2a000200, kFormActor = 0x2a000300;

std::array<std::uint64_t, 32> Regs(std::uint64_t w1, std::uint64_t w2, std::uint64_t w3, std::uint64_t lr) {
    std::array<std::uint64_t, 32> x{};
    x[1] = w1;
    x[2] = w2;
    x[3] = w3;
    x[30] = lr;
    return x;
}
}  // namespace

TEST_CASE("copy ctx: kind bits are the per-site guards' test (named Coop..., a listed copy, a seat's Link)") {
    const unsigned char coop[] = "CoopNative_Adult";
    const unsigned char link[] = "Player_Adult";
    const unsigned char cooq[] = "Cooq";
    CHECK(hos_coop_kind_bits(nullptr, 0, 0) == 0);           // our Link, a game actor, no name
    CHECK(hos_coop_kind_bits(link, 0, 0) == 0);
    CHECK(hos_coop_kind_bits(cooq, 0, 0) == 0);
    CHECK(hos_coop_kind_bits(coop, 0, 0) == HOS_COOP_KIND_NAMED);
    CHECK(hos_coop_kind_bits(link, 1, 0) == HOS_COOP_KIND_COPY);
    CHECK(hos_coop_kind_bits(link, 0, 1) == HOS_COOP_KIND_SEAT);
    CHECK(hos_coop_kind_bits(coop, 1, 0) == (HOS_COOP_KIND_COPY | HOS_COOP_KIND_NAMED));
    // The old inline test (named || copy || seat) and "any bit" give the same answer for every input.
    for (int named = 0; named < 2; ++named)
        for (int copy = 0; copy < 2; ++copy)
            for (int seat = 0; seat < 2; ++seat)
                CHECK((hos_coop_kind_bits(named ? coop : link, copy, seat) != 0) == (named || copy || seat));
    CHECK(CoopCopyCtx::KindOf(HOS_COOP_KIND_COPY | HOS_COOP_KIND_NAMED) == CoopCopyCtx::Kind::copy);
    CHECK(CoopCopyCtx::KindOf(HOS_COOP_KIND_SEAT) == CoopCopyCtx::Kind::seat);
    CHECK(CoopCopyCtx::KindOf(HOS_COOP_KIND_NAMED) == CoopCopyCtx::Kind::named);
    CHECK(CoopCopyCtx::BitsName(HOS_COOP_KIND_COPY | HOS_COOP_KIND_NAMED) == "copy+named");
    CHECK(CoopCopyCtx::BitsName(0) == "none");
}

TEST_CASE("copy ctx: notes nest by guest SP and close at their own return, other contexts are apart") {
    Table t;
    CHECK(t.Open() == 0);
    CHECK_FALSE(t.Now(kA));
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    CHECK(t.Open() == 1);
    REQUIRE(t.Now(kA));
    CHECK(t.Now(kA)->actor == kCopyActor);
    CHECK_FALSE(t.Now(kB));   // another context (our Link's update on another thread) has no note
    // An update that opened no note returns (our Link's, a game actor's, nested deeper): the note stays.
    t.Leave(kA, 0x0e00);
    REQUIRE(t.Now(kA));
    // A nested other actor's update: the inner note, then back to the outer one.
    t.Enter(HOS_COOP_KIND_SEAT, kSeatActor, kA, 0x0f00);
    CHECK(t.Now(kA)->kind == HOS_COOP_KIND_SEAT);
    t.Leave(kA, 0x0f00);
    CHECK(t.Now(kA)->actor == kCopyActor);
    t.Leave(kA, 0x1000);
    CHECK_FALSE(t.Now(kA));
    CHECK(t.Open() == 0);
    CHECK(t.Totals().leaks == 0);
    CHECK(t.Totals().notes[CoopCopyCtx::Kind::copy] == 1);
    CHECK(t.Totals().notes[CoopCopyCtx::Kind::seat] == 1);
}

TEST_CASE("copy ctx: a note whose update never returned is closed below it (SP) or by the frame step") {
    Table t;
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x0f00);   // (inner one longjmps out: never leaves)
    t.Leave(kA, 0x1000);                                    // the outer returns: the inner is a leak, both close
    CHECK_FALSE(t.Now(kA));
    CHECK(t.Totals().leaks == 1);
    CHECK(t.Open() == 0);
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);    // (never returns)
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);    // the same SP again: the old one is gone
    CHECK(t.Totals().leaks == 2);
    REQUIRE(t.Now(kA));
    // Untouched for kStaleFrames frames: stale (never read), dropped at the context's next touch.
    for (std::uint32_t f = 0; f <= CoopCopyCtx::kStaleFrames + 1; ++f) t.OnFrame(1000);
    CHECK(t.Totals().stale == 1);
    CHECK_FALSE(t.Now(kA));
    t.Leave(kA, 0x2000);
    CHECK(t.Totals().leaks == 3);
    CHECK(t.Open() == 0);
    // A stale note first touched by a setter's write: dropped, the slot freed ("open" back to 0), nothing logged.
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    CHECK(t.Open() == 1);
    for (std::uint32_t f = 0; f <= CoopCopyCtx::kStaleFrames + 1; ++f) t.OnFrame(1000);
    auto x = Regs(1, 0, 0xd59b0d24, 0x80628228);
    CHECK_FALSE(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kA));
    CHECK(t.Open() == 0);
    CHECK(t.Totals().leaks == 4);
}

TEST_CASE("copy ctx: a write in a note is logged once per setter kind, hash, caller and kind") {
    Table t;
    auto x = Regs(1, 0, 0xd59b0d24, 0x80628228);
    CHECK_FALSE(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kA));   // no note: not ours to log
    t.Enter(HOS_COOP_KIND_COPY | HOS_COOP_KIND_NAMED, kCopyActor, kA, 0x1000);
    auto k = t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kA);
    REQUIRE(k);
    CHECK(k->hash == 0xd59b0d24);
    CHECK(k->caller == 0x80628228);
    CHECK(k->actor == kCopyActor);
    CHECK(k->kind == (HOS_COOP_KIND_COPY | HOS_COOP_KIND_NAMED));
    CHECK_FALSE(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kA));   // the same key: once
    CHECK_FALSE(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kB));   // another context: no note
    x[30] = 0x80628300;
    CHECK(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kA));         // another caller: a new key
    auto y = Regs(0xbf031fb5, 0x56390f26, 7, 0x80628400);
    auto k2 = t.Write(HOS_COOP_WRAP_SAVE_SET_W2, y.data(), kA);
    REQUIRE(k2);
    CHECK(k2->hash == 0x56390f26);   // w2
    auto k1 = t.Write(HOS_COOP_WRAP_SAVE_SET_W1, y.data(), kA);
    REQUIRE(k1);
    CHECK(k1->hash == 0xbf031fb5);   // w1
    const auto tot = t.Totals();
    CHECK(tot.writes[CoopCopyCtx::Kind::copy] == 5);
    CHECK(tot.keys == 4);
    // Nothing a write does changes the registers (log only).
    CHECK(y[1] == 0xbf031fb5);
    CHECK(y[2] == 0x56390f26);
}

TEST_CASE("copy ctx: N8 counts each per-site hit in a note of its kind and actor, or outside") {
    Table t;
    t.Site(HOS_COOP_SITE_POS, HOS_COOP_KIND_COPY, kCopyActor, kA);    // outside any note (a Player made, S10)
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    t.Site(HOS_COOP_SITE_POS, HOS_COOP_KIND_COPY, kCopyActor, kA);    // in
    t.Site(HOS_COOP_SITE_POS, HOS_COOP_KIND_SEAT, kSeatActor, kA);    // another kind and actor: out
    t.Site(HOS_COOP_SITE_POS, HOS_COOP_KIND_COPY, kCopyActor, kB);    // another context: out
    t.Site(0, HOS_COOP_KIND_COPY, kCopyActor, kA);                     // unknown site: ignored
    t.Site(HOS_COOP_SITE_COUNT, HOS_COOP_KIND_COPY, kCopyActor, kA);
    const auto s = t.Totals().sites[HOS_COOP_SITE_POS];
    CHECK(s[CoopCopyCtx::Kind::copy][0] == 1);
    CHECK(s[CoopCopyCtx::Kind::copy][1] == 2);
    CHECK(s[CoopCopyCtx::Kind::seat][1] == 1);
    CHECK(CoopCopyCtx::SiteName(HOS_COOP_SITE_STATUS_FIRST) == "0085 S1");
    CHECK(CoopCopyCtx::SiteName(HOS_COOP_SITE_STATUS_FIRST + 10) == "0085 S11");
    CHECK(CoopCopyCtx::SiteName(HOS_COOP_SITE_SLOT) == "0080 SavedPlace");
}

TEST_CASE("copy ctx: off, nothing is noted, the 60 s lines only when something happened") {
    Table t;
    t.SetOn(false);
    CHECK(t.Words().on == 0);
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    CHECK(t.Open() == 0);
    CHECK_FALSE(t.Now(kA));
    t.SetOn(true);
    CHECK(t.OnFrame(1000).empty());                         // (the first frame sets the first line's time)
    CHECK(t.OnFrame(1000 + CoopCopyCtx::kLineEveryMs).empty());   // nothing happened: no line
    t.Words().updates += 500;                               // (Hookshot's per-update count)
    t.Enter(HOS_COOP_KIND_NAMED, kFormActor, kA, 0x1000);
    auto x = Regs(0, 0, 0x239a10a3, 0x80001000);
    t.Write(HOS_COOP_WRAP_SAVE_SET_W3, x.data(), kA);
    t.Site(HOS_COOP_SITE_STATUS_FIRST + 10, HOS_COOP_KIND_NAMED, kFormActor, kA);
    t.Leave(kA, 0x1000);
    const auto lines = t.OnFrame(1000 + 2 * CoopCopyCtx::kLineEveryMs);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].find("copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 "
                        "seat 0 named 1; refused copy 0 seat 0 (refuse off); new keys 1") == 0);
    CHECK(lines[1] == "copy ctx: N8 site hits in/out (totals): [0085 S11: named 1/0]");
    CHECK(t.OnFrame(1000 + 3 * CoopCopyCtx::kLineEveryMs).empty());
    CHECK(CoopCopyCtx::Switch(nullptr));
    CHECK(CoopCopyCtx::Switch("1"));
    CHECK_FALSE(CoopCopyCtx::Switch("0"));
}

TEST_CASE("copy ctx phase 2: refuse gives the setter hash 0 (a copy's every write, a seat's PlayerStatus members)") {
    using CoopCopyCtx::Refuses;
    // The lists: a copy's every key (empty allow list), a seat only the per-site guards' members, a name alone nothing.
    CHECK(Refuses(HOS_COOP_KIND_COPY, 0x12345678));
    CHECK(Refuses(HOS_COOP_KIND_COPY | HOS_COOP_KIND_NAMED, 0xd59b0d24));
    CHECK_FALSE(Refuses(HOS_COOP_KIND_COPY, 0));
    for (std::uint32_t h : CoopCopyCtx::kSeatRefused) CHECK(Refuses(HOS_COOP_KIND_SEAT, h));
    CHECK_FALSE(Refuses(HOS_COOP_KIND_SEAT, 0x12345678));   // a seat's items, rupees, switches: the shared save's
    CHECK_FALSE(Refuses(HOS_COOP_KIND_NAMED, 0xd59b0d24));  // our own form, a shot
    CHECK_FALSE(Refuses(0, 0xd59b0d24));

    Table t;
    // Off (the default until the owner check): log only, the registers are the game's.
    t.Enter(HOS_COOP_KIND_COPY, kCopyActor, kA, 0x1000);
    auto off = Regs(1, 0, 0xd59b0d24, 0x80628228);
    auto k0 = t.Write(HOS_COOP_WRAP_SAVE_SET_W3, off.data(), kA);
    REQUIRE(k0);
    CHECK_FALSE(k0->refused);
    CHECK(off[3] == 0xd59b0d24);

    t.SetRefuse(true);
    CHECK(t.Refusing());
    // A copy: each setter kind's hash register gets 0, the key is still logged with its real hash.
    auto w3 = Regs(1, 0, 0xd59b0d24, 0x80628300);
    auto k3 = t.Write(HOS_COOP_WRAP_SAVE_SET_W3, w3.data(), kA);
    REQUIRE(k3);
    CHECK(k3->refused);
    CHECK(k3->hash == 0xd59b0d24);
    CHECK(w3[3] == 0);
    CHECK(w3[1] == 1);   // the value is left alone
    auto w2 = Regs(1, 0xf1b4a5cc, 0, 0x80628400);
    CHECK(t.Write(HOS_COOP_WRAP_SAVE_SET_W2, w2.data(), kA));
    CHECK(w2[2] == 0);
    auto w1 = Regs(0x239a10a3, 0, 0, 0x80628500);
    CHECK(t.Write(HOS_COOP_WRAP_SAVE_SET_W1, w1.data(), kA));
    CHECK(w1[1] == 0);
    // A known key is refused again without a new log line.
    auto again = Regs(1, 0, 0xd59b0d24, 0x80628300);
    CHECK_FALSE(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, again.data(), kA));
    CHECK(again[3] == 0);
    t.Leave(kA, 0x1000);
    // Out of a note: never touched.
    auto ours = Regs(1, 0, 0xd59b0d24, 0x80628300);
    CHECK_FALSE(t.Write(HOS_COOP_WRAP_SAVE_SET_W3, ours.data(), kA));
    CHECK(ours[3] == 0xd59b0d24);

    // A seat: its PlayerStatus member refused, its other writes pass.
    t.Enter(HOS_COOP_KIND_SEAT, kSeatActor, kB, 0x2000);
    auto pos = Regs(1, 0, 0xbf031fb5, 0x80608228);
    auto kp = t.Write(HOS_COOP_WRAP_SAVE_SET_W3, pos.data(), kB);
    REQUIRE(kp);
    CHECK(kp->refused);
    CHECK(pos[3] == 0);
    auto rupees = Regs(1, 0, 0x0badf00d, 0x80700000);
    auto kr = t.Write(HOS_COOP_WRAP_SAVE_SET_W3, rupees.data(), kB);
    REQUIRE(kr);
    CHECK_FALSE(kr->refused);
    CHECK(rupees[3] == 0x0badf00d);
    t.Leave(kB, 0x2000);
    // A name alone (our own form): never refused.
    t.Enter(HOS_COOP_KIND_NAMED, kFormActor, kA, 0x3000);
    auto form = Regs(1, 0, 0xd59b0d24, 0x80628900);
    auto kf = t.Write(HOS_COOP_WRAP_SAVE_SET_W3, form.data(), kA);
    REQUIRE(kf);
    CHECK_FALSE(kf->refused);
    CHECK(form[3] == 0xd59b0d24);
    t.Leave(kA, 0x3000);

    const auto tot = t.Totals();
    CHECK(tot.refused[CoopCopyCtx::Kind::copy] == 4);
    CHECK(tot.refused[CoopCopyCtx::Kind::seat] == 1);
    CHECK(tot.refused[CoopCopyCtx::Kind::named] == 0);
    // The 60 s line says the refusals.
    const auto lines = t.OnFrame(1);
    const auto later = t.OnFrame(1 + CoopCopyCtx::kLineEveryMs);
    bool said = false;
    for (const auto& l : later) said = said || l.find("refused copy 4 seat 1;") != std::string::npos;
    CHECK(said);
    CHECK(lines.empty());
}
