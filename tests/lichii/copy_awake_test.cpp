// SPDX-License-Identifier: GPL-3.0-or-later
// design-enemy-copy-awake-0145 phase 1: the hold rule (lichii/hook/coop_copy_awake.h), tests (a)-(k) of the design;
// phase 2 (2026-12-19 a): only a present copy (state 4, no sleep reason) is held, and the far-skip table; phase 3:
// the fall guard through the table, the Trial count with holds.
#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "coop_copy_awake.h"
#include "coop_test_paths.hpp"

using namespace CoopCopyAwake;

namespace {

constexpr std::uint8_t kSelf = 1;
constexpr std::uint64_t kWalkUs = 100'000;
constexpr std::string_view kScene = "Field";

// A copy of player 2's Tektite, 35 m away, present (state 4) and far-skipped by its game, in view.
Copy Tektite(std::uint64_t address = 0x1000, float metres = 35.0f) {
    Copy c;
    c.address = address;
    c.name = "Enemy_Tektite_Blue";
    c.owner = 2;
    c.plain = true;
    c.life = 10;
    c.move = "Wait";
    c.owner_place = Vec3{0.0f, 0.0f, metres};
    c.place = Vec3{0.0f, 0.0f, metres};
    c.state = kStateAwake;
    c.mask = 0;
    c.requests = 0x2e241u;  // (the tester's 'gated (requests 0x2e241)')
    c.in_view = true;
    c.metres = metres;
    c.near_metres = metres;
    return c;
}

bool Has(const std::vector<Line>& lines, Line::Kind kind, Why why = Why::none) {
    return std::any_of(lines.begin(), lines.end(), [&](const Line& l) {
        return l.kind == kind && (kind != Line::Kind::let_go || l.why == why);
    });
}

// Walks every kWalkUs from `t` up to (not past) `until`, each with `make(t)`'s copies; every line seen.
template <typename Make>
std::vector<Line> Walks(Rule& r, std::uint64_t& t, std::uint64_t until, Make make) {
    std::vector<Line> all;
    for (; t <= until; t += kWalkUs) {
        auto lines = r.Step(make(t), kSelf, kScene, t);
        all.insert(all.end(), lines.begin(), lines.end());
    }
    return all;
}

// A copy that is hit on every walk (fresh life evidence).
Copy Fought(std::uint64_t t, std::uint64_t address = 0x1000, float metres = 35.0f) {
    Copy c = Tektite(address, metres);
    c.life = 100 - static_cast<std::int32_t>(t / kWalkUs);
    return c;
}

// Held at the end of it: fought from t = 1 s for 0.5 s.
std::uint64_t HoldOne(Rule& r, std::uint64_t address = 0x1000) {
    std::uint64_t t = 1'000'000;
    Walks(r, t, 1'500'000, [&](std::uint64_t at) { return std::vector<Copy>{Fought(at, address)}; });
    REQUIRE(r.Held(address));
    return t;
}

}  // namespace

TEST_CASE("copy awake (a): a life drop 1 s ago, in view, 35 m: held after 0.3 s, said once") {
    Rule r;
    std::uint64_t t = 1'000'000;
    CHECK(r.Step({Tektite()}, kSelf, kScene, t).empty());  // first sighting: no evidence yet
    Copy hit = Tektite();
    hit.life = 9;
    t += kWalkUs;
    const std::uint64_t evidence = t;
    CHECK(r.Step({hit}, kSelf, kScene, t).empty());
    t += 2 * kWalkUs;  // 0.2 s: not yet
    CHECK(r.Step({hit}, kSelf, kScene, t).empty());
    CHECK_FALSE(r.Held(0x1000));
    t = evidence + kHoldInUs;
    const auto lines = r.Step({hit}, kSelf, kScene, t);
    REQUIRE(lines.size() == 1);
    CHECK(r.Held(0x1000));
    CHECK(Text(lines[0]) == "coop: awake: would hold 'Enemy_Tektite_Blue' of player 2 (life 0.3 s ago, 35 m, in view)");
    t += kWalkUs;
    CHECK(r.Step({hit}, kSelf, kScene, t).empty());  // (said once)
}

TEST_CASE("copy awake (b): evidence 4 s old: let go 2 s later, fight over") {
    Rule r;
    std::uint64_t t = HoldOne(r);
    const std::uint64_t last = t - kWalkUs;  // the last hit
    auto lines = Walks(r, t, last + kFightKeepUs, [](std::uint64_t) {
        Copy c = Tektite();
        c.life = 100 - static_cast<std::int32_t>(1'500'000 / kWalkUs);  // no more changes
        return std::vector<Copy>{c};
    });
    CHECK(lines.empty());
    CHECK(r.Held(0x1000));
    lines = Walks(r, t, last + kFightKeepUs + kHoldOutUs + 2 * kWalkUs, [](std::uint64_t) {
        Copy c = Tektite();
        c.life = 100 - static_cast<std::int32_t>(1'500'000 / kWalkUs);
        return std::vector<Copy>{c};
    });
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].why == Why::fight_over);
    CHECK_FALSE(r.Held(0x1000));
    CHECK(Text(lines[0]).starts_with("coop: awake: would let go 'Enemy_Tektite_Blue' of player 2 (fight over) after "));
}

TEST_CASE("copy awake (c): out of view 2 s: let go, back in view: held again") {
    Rule r;
    std::uint64_t t = HoldOne(r);
    const std::uint64_t away = t;
    auto lines = Walks(r, t, away + kHoldOutUs - kWalkUs, [](std::uint64_t at) {
        Copy c = Fought(at);
        c.in_view = false;
        return std::vector<Copy>{c};
    });
    CHECK(lines.empty());
    lines = Walks(r, t, away + kHoldOutUs, [](std::uint64_t at) {
        Copy c = Fought(at);
        c.in_view = false;
        return std::vector<Copy>{c};
    });
    REQUIRE(lines.size() == 1);
    CHECK(Has(lines, Line::Kind::let_go, Why::out_of_view));
    const std::uint64_t back = t;
    lines = Walks(r, t, back + kHoldInUs, [](std::uint64_t at) { return std::vector<Copy>{Fought(at)}; });
    CHECK(Has(lines, Line::Kind::hold));
    CHECK(r.Held(0x1000));
}

TEST_CASE("copy awake (d): 9 candidates: 6 held, form first, life next, nearest next, seats stay") {
    Rule r;
    std::uint64_t t = 1'000'000;
    // 1 form body (50 m, moves), 2 hit (45, 48 m), 6 moving only (10..15 m).
    const auto make = [](std::uint64_t at) {
        std::vector<Copy> v;
        const auto moving = [at](Copy c) {
            c.move = (at / kWalkUs) % 2 ? "Jump" : "Land";
            return c;
        };
        Copy form = moving(Tektite(0x100, 50.0f));
        form.plain = false;
        form.form = true;
        form.name = "CoopFormFoe_Tektite";
        v.push_back(form);
        v.push_back(Fought(at, 0x200, 45.0f));
        v.push_back(Fought(at, 0x201, 48.0f));
        for (std::uint64_t i = 0; i < 6; ++i) {
            Copy near = moving(Tektite(0x300 + i, 10.0f + static_cast<float>(i)));
            near.requests = 0;  // (near our Link: not far-skipped, so no seat is taken for it)
            v.push_back(near);
        }
        return v;
    };
    Walks(r, t, 1'000'000 + kWalkUs + kHoldInUs, make);
    CHECK(r.HeldCount() == kHoldCap);
    CHECK(r.Held(0x100));
    CHECK(r.Held(0x200));
    CHECK(r.Held(0x201));
    CHECK(r.Held(0x300));
    CHECK(r.Held(0x301));
    CHECK(r.Held(0x302));
    CHECK_FALSE(r.Held(0x303));
    CHECK_FALSE(r.Held(0x305));
    // A nearer, hit one comes: no swap, the seats stay.
    const auto more = [&make](std::uint64_t at) {
        auto v = make(at);
        v.push_back(Fought(at, 0x400, 5.0f));
        v.back().requests = 0;
        return v;
    };
    const std::uint64_t until = t + 2'000'000;
    const auto lines = Walks(r, t, until, more);
    CHECK_FALSE(Has(lines, Line::Kind::let_go, Why::cap));
    CHECK(std::none_of(lines.begin(), lines.end(), [](const Line& l) { return l.kind == Line::Kind::let_go; }));
    CHECK_FALSE(r.Held(0x400));
    CHECK(r.HeldCount() == kHoldCap);
    // The count after 60 s: held 6, the holds and the cap skips of the minute.
    const auto count = Walks(r, t, 1'000'000 + kCountUs, more);
    const auto c = std::find_if(count.begin(), count.end(), [](const Line& l) { return l.kind == Line::Kind::count; });
    REQUIRE(c != count.end());
    CHECK(Text(*c) == "coop: awake: held now 6 (cap 6), holds 6, cap skips 4");
}

TEST_CASE("copy awake (e): no copies, an empty list, our own enemies: nothing, no allocation") {
    Rule r;
    const auto none = r.Step({}, kSelf, "", 1'000'000);
    CHECK(none.empty());
    CHECK(none.capacity() == 0);
    CHECK(r.Tracked() == 0);
    std::uint64_t t = 1'000'000;
    const auto lines = Walks(r, t, 3'000'000, [](std::uint64_t at) {
        Copy c = Fought(at);
        c.owner = kSelf;  // role owner
        return std::vector<Copy>{c};
    });
    CHECK(lines.empty());
    CHECK(r.Tracked() == 0);
    CHECK(r.HeldCount() == 0);
}

TEST_CASE("copy awake (f): a boss or a boss part is never held") {
    Rule r;
    std::uint64_t t = 1'000'000;
    const auto lines = Walks(r, t, 3'000'000, [](std::uint64_t at) {
        Copy boss = Fought(at, 0x1);
        boss.name = "Enemy_Boss_Goma";
        boss.plain = false;
        boss.boss = true;
        Copy part = Fought(at, 0x2);
        part.boss = true;  // (IsBossOrPart)
        return std::vector<Copy>{boss, part};
    });
    CHECK(lines.empty());
    CHECK(r.HeldCount() == 0);
    CHECK(r.Tracked() == 0);
}

TEST_CASE("copy awake (g): owner rests or its LOD animation: never held") {
    Rule r;
    std::uint64_t t = 1'000'000;
    const auto lines = Walks(r, t, 3'000'000, [](std::uint64_t at) {
        Copy c = Fought(at);
        c.owner_rests = true;
        return std::vector<Copy>{c};
    });
    CHECK(lines.empty());
    CHECK_FALSE(r.Held(0x1000));
}

TEST_CASE("copy awake (h): a sleep reason in the mask, or asleep (state 6): never held (phase 2)") {
    for (const std::uint32_t mask : {1u << 7, 1u << kRangeReason, (1u << kRangeReason) | (1u << 7), 1u << 9}) {
        Rule r;
        std::uint64_t t = 1'000'000;
        const auto lines = Walks(r, t, 3'000'000, [mask](std::uint64_t at) {
            Copy c = Fought(at);
            c.mask = mask;
            return std::vector<Copy>{c};
        });
        CHECK(lines.empty());
        CHECK_FALSE(r.Held(0x1000));
    }
    // A sleeper: state 6, whatever its mask (the range reason alone too: phase 1 held it, phase 2 never).
    for (const std::uint32_t mask : {0u, 1u << kRangeReason}) {
        Rule r;
        std::uint64_t t = 1'000'000;
        const auto lines = Walks(r, t, 3'000'000, [mask](std::uint64_t at) {
            Copy c = Fought(at);
            c.state = kStateAsleep;
            c.mask = mask;
            return std::vector<Copy>{c};
        });
        CHECK(lines.empty());
        CHECK_FALSE(r.Held(0x1000));
    }
    // A held copy that the game puts to sleep is let go (2 s later, as any other reason).
    Rule held;
    std::uint64_t t = HoldOne(held);
    const auto lines = Walks(held, t, t + kHoldOutUs + kWalkUs, [](std::uint64_t at) {
        Copy c = Fought(at);
        c.state = kStateAsleep;
        return std::vector<Copy>{c};
    });
    CHECK(Has(lines, Line::Kind::let_go, Why::asleep));
    CHECK_FALSE(held.Held(0x1000));
    // Present with no reason (mask 0): a candidate, held.
    Rule awake;
    t = 1'000'000;
    Walks(awake, t, 1'600'000, [](std::uint64_t at) { return std::vector<Copy>{Fought(at)}; });
    CHECK(awake.Held(0x1000));
}

TEST_CASE("copy awake (i): owner to another remote: stays, to us: let go the same step") {
    Rule r;
    std::uint64_t t = HoldOne(r);
    Copy c = Fought(t);
    c.owner = 3;
    CHECK(r.Step({c}, kSelf, kScene, t).empty());
    CHECK(r.Held(0x1000));
    t += kWalkUs;
    c = Fought(t);
    c.owner = kSelf;
    const auto lines = r.Step({c}, kSelf, kScene, t);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].why == Why::owner_now_us);
    CHECK(lines[0].owner == 3);
    CHECK_FALSE(r.Held(0x1000));
    // Gone from the walk, the owner unknown, a scene change: at once too.
    Rule g;
    t = HoldOne(g);
    CHECK(Has(g.Step({}, kSelf, kScene, t), Line::Kind::let_go, Why::gone));
    Rule u;
    t = HoldOne(u);
    c = Fought(t);
    c.owner = 0;
    CHECK(Has(u.Step({c}, kSelf, kScene, t), Line::Kind::let_go, Why::owner_unknown));
    Rule s;
    t = HoldOne(s);
    CHECK(Has(s.Step({Fought(t)}, kSelf, "Other", t), Line::Kind::let_go, Why::scene));
    CHECK_FALSE(s.Held(0x1000));
    Rule d;
    t = HoldOne(d);
    c = Fought(t);
    c.mask |= kDeleteAsked;
    CHECK(Has(d.Step({c}, kSelf, kScene, t), Line::Kind::let_go, Why::deleted));
}

TEST_CASE("copy awake (j): 3 m below its owner's place on 10 walks: let go, not held again for 30 s") {
    Rule r;
    std::uint64_t t = HoldOne(r);
    const auto low = [](std::uint64_t at) {
        Copy c = Fought(at);
        c.place[1] = (*c.owner_place)[1] - kFallM;
        return std::vector<Copy>{c};
    };
    const std::uint64_t first = t;
    auto lines = Walks(r, t, first + static_cast<std::uint64_t>(kFallWalks - 2) * kWalkUs, low);
    CHECK(lines.empty());
    lines = Walks(r, t, first + static_cast<std::uint64_t>(kFallWalks - 1) * kWalkUs, low);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].why == Why::fell);
    const std::uint64_t fell = t - kWalkUs;
    lines = Walks(r, t, fell + kFallBanUs - kWalkUs, [](std::uint64_t at) { return std::vector<Copy>{Fought(at)}; });
    CHECK_FALSE(Has(lines, Line::Kind::hold));
    lines = Walks(r, t, fell + kFallBanUs + kHoldInUs + kWalkUs,
                  [](std::uint64_t at) { return std::vector<Copy>{Fought(at)}; });
    CHECK(Has(lines, Line::Kind::hold));
}

TEST_CASE("copy awake (k): 61 m from our Link: never held, and the view test") {
    Rule r;
    std::uint64_t t = 1'000'000;
    const auto lines = Walks(r, t, 3'000'000, [](std::uint64_t at) { return std::vector<Copy>{Fought(at, 0x1000, 61.0f)}; });
    CHECK(lines.empty());
    CHECK_FALSE(r.Held(0x1000));
    // InView: identity-like projection looking down +z (w = z): ndc = x / z, y / z, 15 % margin, in front only.
    std::array<float, 16> m{};
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[14] = 1.0f;  // row 3: w = z
    CHECK(InView(m, {0.0f, 0.0f, 10.0f}));
    CHECK(InView(m, {11.4f, 0.0f, 10.0f}));
    CHECK_FALSE(InView(m, {11.6f, 0.0f, 10.0f}));
    CHECK_FALSE(InView(m, {0.0f, 0.0f, -10.0f}));
}

TEST_CASE("fix-enemy-sync-gap-0144-2: down and spectating, a fight 80 m from our Link beside the watched player is held") {
    // Our Link lies at the origin; the player we watch stands 80 m away (SpectateOffset), fought 3 m from them.
    const Vec3 link{0.0f, 0.0f, 0.0f};
    const Vec3 fight{0.0f, 0.0f, 83.0f};
    const std::optional<Vec3> watching = Vec3{0.0f, 0.0f, 80.0f};
    CHECK(WatchMetres(fight, link, std::nullopt) == doctest::Approx(83.0f));  // not spectating: from our Link
    CHECK(WatchMetres(fight, link, watching) == doctest::Approx(3.0f));        // spectating: from the watched player
    CHECK(WatchMetres(Vec3{0.0f, 0.0f, 5.0f}, link, watching) == doctest::Approx(5.0f));  // nearer our Link: that
    const std::optional<Vec3> bad = Vec3{std::nanf(""), 0.0f, 0.0f};
    CHECK(WatchMetres(fight, link, bad) == doctest::Approx(83.0f));  // a broken offset: our Link
    Rule spectating, standing;
    std::uint64_t t = 1'000'000, u = 1'000'000;
    Walks(spectating, t, 1'500'000, [&](std::uint64_t at) {
        Copy c = Fought(at, 0x1000, 83.0f);
        c.metres = WatchMetres(*c.owner_place, link, watching);
        return std::vector<Copy>{c};
    });
    Walks(standing, u, 1'500'000, [&](std::uint64_t at) {
        Copy c = Fought(at, 0x1000, 83.0f);
        c.metres = WatchMetres(*c.owner_place, link, std::nullopt);
        return std::vector<Copy>{c};
    });
    CHECK(spectating.Held(0x1000));
    CHECK_FALSE(standing.Held(0x1000));
}

// ---- Phase 2 (design 2026-12-19 a): the far-skip table and the real lines. ----

TEST_CASE("copy awake p2: the table refuses the far-skip only for held actors, at both sites, counted") {
    Table table;
    CHECK(table.Count() == 0);
    CHECK(*table.Word() == 0u);  // (the word Hookshot reads before it asks: 0 = never asked)
    CHECK_FALSE(table.Ask(0x1000, kSiteCalc));
    table.Publish({0x1000, 0x2000});
    CHECK(table.Count() == 2);
    CHECK(*table.Word() == 2u);
    CHECK(table.Ask(0x1000, kSiteCalc));
    CHECK(table.Ask(0x1000, kSiteLevel));
    CHECK(table.Ask(0x2000, kSiteLevel));
    CHECK_FALSE(table.Ask(0x3000, kSiteCalc));   // not held: its game's own test
    CHECK_FALSE(table.Ask(0x3000, kSiteLevel));
    CHECK_FALSE(table.Ask(0, kSiteCalc));
    const Table::Refused refused = table.TakeRefused();
    CHECK(refused.calc == 1);
    CHECK(refused.level == 2);
    CHECK(table.TakeRefused().calc == 0);  // (since the last take)
    // At most kHoldCap kept; zeros and repeats left out.
    table.Publish({1, 2, 3, 4, 5, 6, 7, 0, 1});
    CHECK(table.Count() == kHoldCap);
    CHECK_FALSE(table.Ask(7, kSiteCalc));
}

TEST_CASE("copy awake p2: linked only once Hookshot looked the word up (an older game: never)") {
    Table table;
    CHECK_FALSE(table.Linked());
    table.Publish({0x1000});
    CHECK_FALSE(table.Linked());  // (publishing is not a link: an unpatched game never reads the word)
    table.MarkLinked();
    CHECK(table.Linked());
}

TEST_CASE("copy awake: NEXT2-222: a switch just told is kept awake beside the held copies") {
    Table table;
    table.PublishLooks({0x5000});
    CHECK(*table.Word() == 1u);  // (asked with no copy held too)
    CHECK(table.Ask(0x5000, kSiteCalc));
    CHECK(table.Ask(0x5000, kSiteLevel));
    table.Publish({0x1000});
    CHECK(table.Count() == 2);
    table.Publish({});
    CHECK(table.Ask(0x5000, kSiteCalc));
    CHECK_FALSE(table.Ask(0x1000, kSiteCalc));
    table.PublishLooks({});
    CHECK(*table.Word() == 0u);
    CHECK_FALSE(table.Ask(0x5000, kSiteCalc));
    table.PublishLooks({0x5000});
    table.Clear();
    CHECK(table.Count() == 0);
}

TEST_CASE("copy awake p2: a release answers 0 on the next ask, a copy still held keeps its slot") {
    Table table;
    table.Publish({0x1000, 0x2000, 0x3000});
    table.Publish({0x3000, 0x4000});  // 0x1000, 0x2000 let go; 0x4000 new
    CHECK_FALSE(table.Ask(0x1000, kSiteCalc));
    CHECK_FALSE(table.Ask(0x2000, kSiteLevel));
    CHECK(table.Ask(0x3000, kSiteCalc));
    CHECK(table.Ask(0x4000, kSiteCalc));
    CHECK(table.Count() == 2);
    table.Clear();
    CHECK(table.Count() == 0);
    CHECK_FALSE(table.Ask(0x3000, kSiteCalc));
}

TEST_CASE("copy awake p2: LICHII_COOP_COPY_AWAKE=0 (SetOn false): the count stays 0, nothing refused") {
    Table table;
    table.Publish({0x1000});
    table.SetOn(false);  // (off empties it)
    CHECK(table.Count() == 0);
    table.Publish({0x1000, 0x2000});
    CHECK(table.Count() == 0);
    CHECK(*table.Word() == 0u);
    CHECK_FALSE(table.Ask(0x1000, kSiteCalc));
    table.SetOn(true);
    table.Publish({0x1000});
    CHECK(table.Ask(0x1000, kSiteCalc));
}

TEST_CASE("copy awake p2: the rule's held set feeds the table, a hold and a release are lines only") {
    Rule r;
    r.SetReal(true);
    Table table;
    std::uint64_t t = 1'000'000;
    std::vector<Line> lines = Walks(r, t, 1'500'000, [&](std::uint64_t at) { return std::vector<Copy>{Fought(at)}; });
    table.Publish(r.HeldAddresses());
    REQUIRE(r.Held(0x1000));
    CHECK(table.Ask(0x1000, kSiteCalc));
    for (const Line& l : lines) {
        CHECK((l.kind == Line::Kind::hold || l.kind == Line::Kind::refused));  // (no other output: no game call)
    }
    // The owner's enemy becomes ours: let go the same step, the next ask answers 0.
    Copy c = Fought(t);
    c.owner = kSelf;
    lines = r.Step({c}, kSelf, kScene, t);
    table.Publish(r.HeldAddresses());
    CHECK(Has(lines, Line::Kind::let_go, Why::owner_now_us));
    CHECK_FALSE(table.Ask(0x1000, kSiteCalc));
    CHECK(table.Count() == 0);
}

TEST_CASE("copy awake p2: the three line texts (real hold and let go, the held line 2 walks later, the count)") {
    Rule r;
    r.SetReal(true);
    std::uint64_t t = 1'000'000;
    CHECK(r.Step({Tektite()}, kSelf, kScene, t).empty());
    Copy hit = Tektite();
    hit.life = 9;
    t += kWalkUs;
    CHECK(r.Step({hit}, kSelf, kScene, t).empty());
    t += kHoldInUs;
    std::vector<Line> lines = r.Step({hit}, kSelf, kScene, t);
    REQUIRE(lines.size() == 1);
    CHECK(Text(lines[0]) == "coop: awake: hold 'Enemy_Tektite_Blue' of player 2 (life 0.3 s ago, 35 m, in view)");
    // Two walks later: the +0x464 word before (0x2e241) and now (its game took the "not far" exits: 0x20000).
    hit.requests = 0x20000u;
    t += kWalkUs;
    CHECK(r.Step({hit}, kSelf, kScene, t).empty());
    t += kWalkUs;
    lines = r.Step({hit}, kSelf, kScene, t);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].kind == Line::Kind::refused);
    CHECK(Text(lines[0]) == "coop: awake: held Enemy_Tektite_Blue of player 2: its game's far-skip is refused "
                            "(requests 0x2e241 -> 0x20000)");
    t += kWalkUs;
    CHECK(r.Step({hit}, kSelf, kScene, t).empty());  // (once per hold)
    // The let go line has no "would".
    Line go;
    go.kind = Line::Kind::let_go;
    go.real = true;
    go.name = "Enemy_Dekubaba";
    go.owner = 1;
    go.why = Why::fight_over;
    go.held_us = 12'300'000;
    CHECK(Text(go) == "coop: awake: let go 'Enemy_Dekubaba' of player 1 (fight over) after 12.3 s");
    go.real = false;
    CHECK(Text(go) == "coop: awake: would let go 'Enemy_Dekubaba' of player 1 (fight over) after 12.3 s");
    // The 60 s line, real: the refused asks of the two sites (filled by the walk from Table::TakeRefused).
    Line count;
    count.kind = Line::Kind::count;
    count.real = true;
    count.held_now = 2;
    count.holds = 14;
    count.cap_skips = 3;
    count.refused_calc = 120;
    count.refused_level = 118;
    CHECK(Text(count) == "coop: awake: held now 2 (cap 6), holds 14, cap skips 3, refused skip asks 120 calc, 118 level, 0 tier");
    count.real = false;
    CHECK(Text(count) == "coop: awake: held now 2 (cap 6), holds 14, cap skips 3");
    // A word not read.
    Line held;
    held.kind = Line::Kind::refused;
    held.name = "Enemy_Skulltula";
    held.owner = 2;
    held.requests_before = 0x2e241u;
    CHECK(Text(held) == "coop: awake: held Enemy_Skulltula of player 2: its game's far-skip is refused (requests 0x2e241 "
                        "-> not read)");
}

TEST_CASE("copy awake p2: not real (env 0, the emulator): phase 1's would lines, no held line") {
    Rule r;  // (SetReal not called: false)
    std::uint64_t t = 1'000'000;
    const auto lines = Walks(r, t, 2'500'000, [](std::uint64_t at) { return std::vector<Copy>{Fought(at)}; });
    REQUIRE(Has(lines, Line::Kind::hold));
    CHECK_FALSE(Has(lines, Line::Kind::refused));
    for (const Line& l : lines) {
        if (l.kind == Line::Kind::hold) CHECK(Text(l).find("coop: awake: would hold '") == 0);
    }
}

TEST_CASE("copy awake p3: the fall guard on the walk's read place: 3 m under on 10 walks, the table lets it go") {
    // The walk hands in our game's own read of the copy (actor +0x31c, coop_objects.cpp Seen::position) as place and
    // the Mover's owner place: under by less than kFallM never counts; kFallM on kFallWalks walks: a real 'fell'
    // line, the next Publish leaves the copy out, so its next far-skip ask is the game's own again.
    Rule r;
    r.SetReal(true);
    Table table;
    std::uint64_t t = HoldOne(r);
    table.Publish(r.HeldAddresses());
    REQUIRE(table.Ask(0x1000, kSiteCalc));
    const auto under = [](float metres) {
        return [metres](std::uint64_t at) {
            Copy c = Fought(at);
            c.place[1] = (*c.owner_place)[1] - metres;
            return std::vector<Copy>{c};
        };
    };
    std::uint64_t until = t + 3 * static_cast<std::uint64_t>(kFallWalks) * kWalkUs;
    auto lines = Walks(r, t, until, under(kFallM - 0.1f));
    CHECK_FALSE(Has(lines, Line::Kind::let_go, Why::fell));
    CHECK(r.Held(0x1000));
    until = t + static_cast<std::uint64_t>(kFallWalks - 1) * kWalkUs;
    lines = Walks(r, t, until, under(kFallM));
    REQUIRE(Has(lines, Line::Kind::let_go, Why::fell));
    const auto fell = std::find_if(lines.begin(), lines.end(), [](const Line& l) { return l.why == Why::fell; });
    const std::string text = Text(*fell);
    CHECK(text.find("let go") != std::string::npos);
    CHECK(text.find("(fell)") != std::string::npos);
    CHECK(text.find("would") == std::string::npos);
    table.Publish(r.HeldAddresses());
    CHECK_FALSE(table.Ask(0x1000, kSiteCalc));
    CHECK_FALSE(table.Ask(0x1000, kSiteLevel));
    CHECK(table.Count() == 0);
}

TEST_CASE("copy awake p3: the Trial's awake count is the same with holds (a hold keeps actor state 4)") {
    // walk.others_awake (coop_objects.cpp PlanRogue / the solo walk) counts a run enemy whose actor state is not 6.
    // A far copy its game far-skips stays in state 4 (design 2026-12-19 a), held or not: a hold refuses only the
    // far-skip and never changes the state, and a sleeper (state 6) is never held. So the count reads the same.
    const auto count = [](const std::vector<Copy>& walk) {
        return std::count_if(walk.begin(), walk.end(), [](const Copy& c) { return c.state != kStateAsleep; });
    };
    Rule r;
    std::uint64_t t = HoldOne(r);
    const auto walk = [&](std::uint64_t at) {
        Copy sleeper = Fought(at, 0x3000);
        sleeper.state = kStateAsleep;
        return std::vector<Copy>{Fought(at, 0x1000), Tektite(0x2000, 50.0f), sleeper};
    };
    Walks(r, t, t + 10 * kWalkUs, walk);
    const std::vector<Copy> now = walk(t);
    CHECK(r.Held(0x1000));
    CHECK_FALSE(r.Held(0x2000));  // no fight evidence: the game's far-skip as always
    CHECK_FALSE(r.Held(0x3000));  // asleep: never held
    for (const std::uint64_t held : r.HeldAddresses()) {
        const auto c = std::find_if(now.begin(), now.end(), [held](const Copy& x) { return x.address == held; });
        REQUIRE(c != now.end());
        CHECK(c->state == kStateAwake);
    }
    Rule none;  // the same walk with no rule at all (holds off)
    CHECK(count(now) == 2);
    CHECK(none.HeldCount() == 0);
}

TEST_CASE("copy awake p3: the Trial's awake count never asks the hold (coop_objects.cpp, both sites)") {
    // The pin: the two places that add to walk.others_awake read the actor state only. A count that leaves held copies
    // out has to ask the rule or the table (Held / HeldAddresses / TheRule / TheTable) there: this test then fails.
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_objects.cpp",
                    std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    const std::string text = s.str();
    REQUIRE_FALSE(text.empty());
    int adds = 0;
    for (std::size_t at = text.find("others_awake"); at != std::string::npos; at = text.find("others_awake", at + 1)) {
        const std::string after = text.substr(at + 12, 4);
        CHECK(after.rfind(" -=", 0) == std::string::npos);
        const std::string before = text.substr(at >= 7 ? at - 7 : 0, 7);  // "++walk." / "--walk."
        CHECK(before != "--walk.");
        if (before != "++walk." && after.rfind(" +=", 0) != 0) continue;
        ++adds;
        const std::size_t from = text.rfind("if (", at);  // the condition (site 1) or the branch (site 2) it sits in
        REQUIRE(from != std::string::npos);
        const std::string site = text.substr(from, text.find(';', at) - from);
        for (const char* word : {"CoopCopyAwake", "Held", "TheRule", "TheTable", "awake_table"}) {
            INFO(word, " in: ", site);
            CHECK(site.find(word) == std::string::npos);
        }
    }
    CHECK(adds == 2);
}

// fix-copy-lod-area-0144: a held copy's LOD judge answer (hos_coop_hold after main+0x369df8) loses its area tiers,
// flag bits 6 and 8 (+0x464 bits 15 and 17: the owner's TorchSlug copy had requests 0x28000 at 38 m); everything else,
// and every component not a held copy's, stays as the game judged it.
TEST_CASE("fix-copy-lod-area-0144: a held copy's LOD answer is judged near (bits 6, 8 off), nothing else changes") {
    using namespace CoopCopyAwake;
    CHECK(kTierBits == 0x140u);
    Table t;
    constexpr std::uint64_t kActor = 0x8100'0000, kLod = 0x8200'0000, kOtherLod = 0x8300'0000;
    CHECK(t.Near(kLod, 0x1ffu) == 0x1ffu);  // nothing held (solo, idle): as judged
    t.PublishLods({kLod});                  // (before any hold: not taken)
    CHECK(t.Near(kLod, 0x1ffu) == 0x1ffu);
    t.Publish({kActor});
    t.PublishLods({kLod});
    CHECK(t.Near(kLod, 0x1ffu) == 0x0bfu);       // the area tiers off: judged near, as on its owner's screen
    CHECK(t.Near(kLod, 0x100u) == 0x000u);       // the owner's case: tier bit 8 only
    CHECK(t.Near(kLod, 0x013u) == 0x013u);       // no tier bit: the far bits are the far-skip ask's, untouched here
    CHECK(t.Near(kOtherLod, 0x1ffu) == 0x1ffu);  // our own enemy (near nobody): as judged, no frame cost
    CHECK(t.Near(0, 0x1ffu) == 0x1ffu);
    CHECK(t.TakeRefused().tier == 2);
    CHECK(t.TakeRefused().tier == 0);
    t.Publish({});  // let go (the walk's next Publish without it): judged as the game says again
    CHECK(t.Near(kLod, 0x1ffu) == 0x1ffu);
    t.Publish({kActor});  // held again: its component comes with the walk's next PublishLods, not from before
    CHECK(t.Near(kLod, 0x1ffu) == 0x1ffu);
    t.PublishLods({kLod});
    t.SetOn(false);  // LICHII_COOP_COPY_AWAKE=0: nothing held, nothing near
    CHECK(t.Near(kLod, 0x1ffu) == 0x1ffu);
}

TEST_CASE("fix-copy-lod-area-0144: Hookshot's hold answer asks Near first, the walk publishes the held LOD components") {
    const auto read = [](const char* dir, const char* name) {
        std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / dir / name, std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    };
    const std::string hook = read("hookshot/src", "coop_hookshot.cpp");
    REQUIRE_FALSE(hook.empty());
    const std::size_t hold = hook.find("std::uint32_t Hold(std::uint64_t component, std::uint32_t bits) {");
    REQUIRE(hold != std::string::npos);
    const std::size_t near = hook.find("bits = CoopCopyAwake::TheTable().Near(component, bits);", hold);
    const std::size_t gate = hook.find("if (!g_hold", hold);
    REQUIRE(near != std::string::npos);
    CHECK(near < gate);  // (not behind LICHII_COOP_OBJECTS_AI_HOLD: on in every co-op game)
    const std::string walk = read("lichii/hook", "coop_objects.cpp");
    const std::size_t pub = walk.find("awake_table.Publish(awake.HeldAddresses());");
    REQUIRE(pub != std::string::npos);
    const std::size_t lods = walk.find("awake_table.PublishLods(lods);", pub);
    REQUIRE(lods != std::string::npos);
    CHECK(walk.substr(pub, lods - pub).find("CoopCopyLook::kHolderLod") != std::string::npos);
}

// fix-copy-near-stays-awake-0153: player 2's enemy beside us, or the one our Navi targets, is not left unshown.
namespace {
Copy Still(std::uint64_t address, float metres, std::uint32_t requests = 0x2e241u) {
    Copy c = Tektite(address, metres);  // (never fought: life and move stay)
    c.requests = requests;
    return c;
}
}  // namespace

TEST_CASE("fix-copy-near-stays-awake-0153: near and fight over, out of view, owner rests, no owner place: kept") {
    for (int how = 0; how < 4; ++how) {
        CAPTURE(how);
        Rule r;
        std::uint64_t t = HoldOne(r);
        const auto near = [how](std::uint64_t) {
            Copy c = Still(0x1000, 9.6f, 0x20000u);  // (held: its game runs it)
            if (how == 1) c.in_view = false;
            if (how == 2) c.owner_rests = true;
            if (how == 3) {
                c.owner_place.reset();
                c.metres = kHoldFarM + 1.0f;
            }
            return std::vector<Copy>{c};
        };
        const auto lines = Walks(r, t, t + 20'000'000, near);
        CHECK_FALSE(std::any_of(lines.begin(), lines.end(),
                                [](const Line& l) { return l.kind == Line::Kind::let_go; }));
        CHECK(r.Held(0x1000));
        // Our Link goes 16 m away: let go as before.
        const auto gone = Walks(r, t, t + kHoldOutUs + kWalkUs,
                                [](std::uint64_t) { return std::vector<Copy>{Still(0x1000, 16.0f, 0x20000u)}; });
        CHECK(Has(gone, Line::Kind::let_go, Why::fight_over));
        CHECK_FALSE(r.Held(0x1000));
    }
}

TEST_CASE("fix-copy-near-stays-awake-0153: the one we target is kept to 60 m, let go when we target it no more") {
    Rule r;
    std::uint64_t t = HoldOne(r);
    const auto at = [](float metres, bool targeted) {
        return [metres, targeted](std::uint64_t) {
            Copy c = Still(0x1000, metres, 0x20000u);
            c.targeted = targeted;
            return std::vector<Copy>{c};
        };
    };
    Walks(r, t, t + 10'000'000, at(28.0f, true));
    CHECK(r.Held(0x1000));
    Walks(r, t, t + kHoldOutUs + kWalkUs, at(28.0f, false));
    CHECK_FALSE(r.Held(0x1000));
    Walks(r, t, t + 2'000'000, at(kHoldFarM + 0.5f, true));
    CHECK_FALSE(r.Held(0x1000));
}

TEST_CASE("fix-copy-near-stays-awake-0153: never fought: held near only when our game far-skips it") {
    Rule r;
    r.SetReal(true);
    std::uint64_t t = 1'000'000;
    CHECK(Walks(r, t, t + 2'000'000, [](std::uint64_t) {
              return std::vector<Copy>{Still(0x1, 8.0f, 0x28000u), Still(0x2, 20.0f)};
          }).empty());  // near but run; far-skipped but not near
    CHECK(r.HeldCount() == 0);
    const auto lines =
        Walks(r, t, t + kHoldInUs, [](std::uint64_t) { return std::vector<Copy>{Still(0x1, 8.0f), Still(0x2, 20.0f)}; });
    REQUIRE(lines.size() == 1);
    CHECK(Text(lines[0]) == "coop: awake: hold 'Enemy_Tektite_Blue' of player 2 (near, 8 m, requests 0x2e241)");
    CHECK(r.Held(0x1));
    CHECK_FALSE(r.Held(0x2));
    // Never what the game itself put to sleep, deletes, or our event refuses; nor a boss.
    for (int how = 0; how < 5; ++how) {
        CAPTURE(how);
        Rule n;
        t = 1'000'000;
        Walks(n, t, t + 2'000'000, [how](std::uint64_t) {
            Copy c = Still(0x1, 8.0f);
            c.targeted = true;
            if (how == 0) c.state = kStateAsleep;
            if (how == 1) c.mask = 1u << kRangeReason;
            if (how == 2) c.mask = kDeleteAsked;
            if (how == 3) c.refused = true;
            if (how == 4) c.boss = true;
            return std::vector<Copy>{c};
        });
        CHECK(n.HeldCount() == 0);
    }
}

TEST_CASE("fix-copy-near-stays-awake-0153: at the cap a near far-skipped copy takes the farthest's seat") {
    Rule r;
    std::uint64_t t = 1'000'000;
    const auto six = [](std::uint64_t at) {
        std::vector<Copy> v;
        for (std::uint64_t i = 0; i < 5; ++i) v.push_back(Fought(at, 0x100 + i, 20.0f + 5.0f * static_cast<float>(i)));
        Copy form = Fought(at, 0x200, 55.0f);  // the farthest, but a player's form body
        form.plain = false;
        form.form = true;
        v.push_back(form);
        return v;
    };
    Walks(r, t, t + 1'000'000, six);
    REQUIRE(r.HeldCount() == kHoldCap);
    const auto lines = Walks(r, t, t + 5'000'000, [&](std::uint64_t at) {
        auto v = six(at);
        v.push_back(Still(0x300, 9.0f));
        return v;
    });
    CHECK(std::count_if(lines.begin(), lines.end(), [](const Line& l) { return l.kind == Line::Kind::let_go; }) == 1);
    CHECK(Has(lines, Line::Kind::let_go, Why::cap));
    CHECK(r.Held(0x300));
    CHECK_FALSE(r.Held(0x104));  // 40 m: the farthest plain one
    CHECK(r.Held(0x200));
    CHECK(r.HeldCount() == kHoldCap);

    // All near: the seat changes only for one 3 m nearer, never the targeted one's, and never back and forth.
    Rule all;
    t = 1'000'000;
    const auto near = [](std::uint64_t) {
        std::vector<Copy> v;
        for (std::uint64_t i = 0; i < 6; ++i) v.push_back(Still(0x100 + i, 9.0f + static_cast<float>(i)));
        v[5].targeted = true;  // 14 m
        return v;
    };
    Walks(all, t, t + 1'000'000, near);
    REQUIRE(all.HeldCount() == kHoldCap);
    const auto with = [&near](float metres) {
        return [&near, metres](std::uint64_t at) {
            auto v = near(at);
            v.push_back(Still(0x300, metres));
            return v;
        };
    };
    CHECK_FALSE(Has(Walks(all, t, t + 3'000'000, with(11.0f)), Line::Kind::let_go, Why::cap));
    const auto swap = Walks(all, t, t + 5'000'000, with(5.0f));
    CHECK(std::count_if(swap.begin(), swap.end(), [](const Line& l) { return l.kind == Line::Kind::let_go; }) == 1);
    CHECK(all.Held(0x300));
    CHECK_FALSE(all.Held(0x104));
    CHECK(all.Held(0x105));
    CHECK(all.HeldCount() == kHoldCap);
}

TEST_CASE("fix-copy-near-stays-awake-0153: our target gets a seat past six near ones, and nothing goes back and forth") {
    Rule r;
    std::uint64_t t = 1'000'000;
    const auto crowd = [](float target_metres, bool targeted) {
        return [=](std::uint64_t) {
            std::vector<Copy> v;
            for (std::uint64_t i = 0; i < 8; ++i) v.push_back(Still(0x100 + i, 5.0f + static_cast<float>(i)));
            v.push_back(Still(0x300, target_metres));
            v.back().targeted = targeted;
            return v;
        };
    };
    Walks(r, t, t + 1'000'000, crowd(28.0f, false));
    REQUIRE(r.HeldCount() == kHoldCap);
    CHECK_FALSE(r.Held(0x300));
    const auto lines = Walks(r, t, t + 20'000'000, crowd(28.0f, true));
    CHECK(std::count_if(lines.begin(), lines.end(), [](const Line& l) { return l.kind == Line::Kind::let_go; }) == 1);
    CHECK(r.Held(0x300));
    CHECK_FALSE(r.Held(0x105));  // 10 m: the farthest of the six
    CHECK(r.HeldCount() == kHoldCap);
    // Targeted no more: the near one has its seat back, once.
    const auto back = Walks(r, t, t + 20'000'000, crowd(28.0f, false));
    CHECK(std::count_if(back.begin(), back.end(), [](const Line& l) { return l.kind == Line::Kind::let_go; }) == 1);
    CHECK_FALSE(r.Held(0x300));
    CHECK(r.Held(0x105));
    // All gone from the walk: nothing stays held.
    Walks(r, t, t + kWalkUs, [](std::uint64_t) { return std::vector<Copy>{}; });
    CHECK(r.HeldCount() == 0);
    CHECK(r.Tracked() == 0);
}

TEST_CASE("fix-copy-near-stays-awake-0153: a target our game does not run is said once") {
    Rule r;
    TargetWatch w;
    Copy c = Still(0x1000, 9.6f);
    std::uint64_t t = 1'000'000;
    CHECK_FALSE(w.Step({}, r, t));
    CHECK_FALSE(w.Step({c}, r, t));  // not targeted
    c.targeted = true;
    CHECK_FALSE(w.Step({c}, r, t));  // not yet kTargetSayUs
    t += kTargetSayUs;
    const auto said = w.Step({c}, r, t);
    REQUIRE(said);
    CHECK(*said == "coop: awake: we target 'Enemy_Tektite_Blue' of player 2 but our game has it as a far model (9.6 m, "
                   "requests 0x2e241, state 4, sleep mask 0x0, held no, ours 0.0 m from its owner's place)");
    CHECK_FALSE(w.Step({c}, r, t + 10'000'000));  // once
    t += 10'000'000;
    c.state = kStateAsleep;
    c.mask = 1u << kRangeReason;
    c.owner_place.reset();
    CHECK_FALSE(w.Step({c}, r, t));
    const auto asleep = w.Step({c}, r, t + kTargetSayUs);
    REQUIRE(asleep);
    CHECK(asleep->find("asleep (9.6 m, requests 0x2e241, state 6, sleep mask 0x8, held no, its owner's place not known)") !=
          std::string::npos);
    c.state = kStateAwake;
    c.requests = 0x28000u;  // our game runs it: nothing
    CHECK_FALSE(w.Step({c}, r, t + 20'000'000));
    CHECK_FALSE(w.Step({c}, r, t + 21'000'000));
}
