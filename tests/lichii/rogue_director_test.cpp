// Tests for the Trial of Courage wave director (lichii/hook/coop_rogue_director.cpp; coord
// reports/design-rogue-hordes.md phase 1: wave clock, cap, host change, kill once, End leaves 0).
#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "coop_rogue_director.h"
#include "coop_rogue_arena.h"
#include "coop_rogue_waves.h"

using namespace CoopRogueDirector;
namespace W = CoopRogueWaves;

namespace {

constexpr std::uint64_t kSeed = 0x5eed'1234'abcdULL;
constexpr std::uint64_t kPulse = W::kWaveRules.pulse_ms;

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

// Every pulse until nothing more comes, nothing live (no caps reached): every ask of the wave.
std::vector<Ask> Drain(Director& d, std::uint64_t& now, std::uint16_t wave, unsigned players) {
    std::vector<Ask> all;
    for (int i = 0; i < 100; ++i) {
        const auto asks = d.Tick(now, wave, players, Counts{}, CapsFor(false));
        all.insert(all.end(), asks.begin(), asks.end());
        now += kPulse;
        if (asks.empty() && d.Waiting() == 0) {
            break;
        }
    }
    return all;
}

}  // namespace

TEST_CASE("rogue director: the wave clock is the run's clock (30 s a wave, never waits for kills)") {
    CHECK(WaveAt(0) == 1);
    CHECK(WaveAt(29'999) == 1);
    CHECK(WaveAt(30'000) == 2);
    CHECK(WaveAt(9 * 30'000 + 5) == 10);
    CHECK(WaveAt(0xffffffffu) >= 1);
}

TEST_CASE("rogue director: the caps (appendix B, field arena 8)") {
    CHECK(kAwakeCap == 18);
    CHECK(kOwnCap == 8);   // floor(200 / 25), the guessed per-enemy sample rate
    CHECK(kTotalCap == 64);
    const Caps solo = CapsFor(false);
    CHECK(solo.awake == 18);
    CHECK(solo.own == 18);
    CHECK(solo.total == 18);
    const Caps session = CapsFor(true);
    CHECK(session.own == 8);
    CHECK(session.total == 64);
}

TEST_CASE("rogue director: nothing before Start, nothing for wave 0") {
    Director d;
    CHECK(d.Tick(0, 1, 1, {}, CapsFor(false)).empty());
    d.Start(7, kSeed, 1);
    CHECK(d.Tick(0, 0, 1, {}, CapsFor(false)).empty());
    CHECK(d.Running());
}

TEST_CASE("rogue director: a wave asks its plan in order, 4 a pulse, a pulse every 3 s, the first at once") {
    Director d;
    d.Start(1, kSeed, 1);
    const auto plan = W::Plan(kSeed, 1, 1);
    REQUIRE(plan.size() > 4);
    auto first = d.Tick(1000, 1, 1, {}, CapsFor(false));
    CHECK(first.size() == W::kWaveRules.per_pulse);
    CHECK(d.Tick(1000 + kPulse - 1, 1, 1, {}, CapsFor(false)).empty());
    auto second = d.Tick(1000 + kPulse, 1, 1, {}, CapsFor(false));
    CHECK_FALSE(second.empty());
    first.insert(first.end(), second.begin(), second.end());
    std::uint64_t now = 1000 + 2 * kPulse;
    const auto rest = Drain(d, now, 1, 1);
    first.insert(first.end(), rest.begin(), rest.end());
    REQUIRE(first.size() == plan.size());
    unsigned cost = 0;
    for (std::size_t i = 0; i < plan.size(); ++i) {
        CHECK(first[i].kind == plan[i].kind);
        CHECK(first[i].wave == 1);
        cost += W::kKinds[first[i].kind].cost;
    }
    CHECK(cost <= W::Budget(1, 1));
    // Tags: unique.
    std::vector<std::uint64_t> tags;
    for (const Ask& a : first) tags.push_back(a.tag);
    std::sort(tags.begin(), tags.end());
    CHECK(std::adjacent_find(tags.begin(), tags.end()) == tags.end());
}

TEST_CASE("rogue director: the same seed asks the same, another seed or another party size differs") {
    Director a, b, c;
    a.Start(1, kSeed, 1);
    b.Start(2, kSeed, 1);
    c.Start(3, kSeed ^ 0xff, 1);
    std::uint64_t ta = 0, tb = 0, tc = 0;
    const auto x = Drain(a, ta, 3, 2);
    const auto y = Drain(b, tb, 3, 2);
    const auto z = Drain(c, tc, 3, 2);
    REQUIRE(x.size() == y.size());
    for (std::size_t i = 0; i < x.size(); ++i) CHECK(x[i].kind == y[i].kind);
    bool differs = x.size() != z.size();
    for (std::size_t i = 0; !differs && i < x.size(); ++i) differs = x[i].kind != z[i].kind;
    CHECK(differs);
    // 2 players: the budget of (3, 2).
    unsigned cost = 0;
    for (const Ask& s : x) cost += W::kKinds[s.kind].cost;
    CHECK(cost == W::Budget(3, 2));   // (a cost-1 kind is in every wave: the plan spends it all)
}

TEST_CASE("rogue director: never over a cap, asks waiting to bind count as live") {
    Director d;
    d.Start(1, kSeed, 1);
    Counts live;
    live.awake = 17;
    live.own = 17;
    live.total = 17;
    CHECK(d.Tick(0, 1, 1, live, CapsFor(false)).size() == 1);   // 18 now
    live.awake = 18;
    CHECK(d.Tick(kPulse, 1, 1, live, CapsFor(false)).empty());
    // A session: the own cap (8) holds first.
    Director s;
    s.Start(1, kSeed, 4);
    Counts mine;
    mine.awake = 2;
    mine.own = 7;
    mine.total = 30;
    CHECK(s.Tick(0, 5, 4, mine, CapsFor(true)).size() == 1);
    mine.own = 0;
    mine.total = 63;
    CHECK(s.Tick(kPulse, 5, 4, mine, CapsFor(true)).size() == 1);
}

TEST_CASE("rogue director: a new wave says the last one, carries its unasked entries in front, drops older ones") {
    Director d;
    d.Start(1, kSeed, 1);
    Counts full;
    full.awake = full.own = full.total = 18;
    // Wave 1 at the cap the whole time: nothing asked.
    CHECK(d.Tick(0, 1, 1, full, CapsFor(false)).empty());
    const std::size_t w1 = d.Waiting();
    CHECK(w1 == W::Plan(kSeed, 1, 1).size());
    // Wave 2: wave 1's entries in front of wave 2's.
    auto asks = d.Tick(kPulse, 2, 1, {}, CapsFor(false));
    REQUIRE_FALSE(asks.empty());
    CHECK(asks.front().wave == 1);
    auto lines = d.TakeLines();
    CHECK(Has(lines, "rogue: wave 1 budget 8 made 0 of"));
    CHECK(d.Waiting() + asks.size() == w1 + W::Plan(kSeed, 2, 1).size());
    // Wave 4 straight from 2 (a skipped tick): wave 2's carried? no: only wave 3's would be; 1's and 2's dropped.
    d.Tick(2 * kPulse, 4, 1, full, CapsFor(false));
    lines = d.TakeLines();
    CHECK(Has(lines, "rogue: wave 2 budget 10 made 0 of"));
    CHECK(Has(lines, "rogue: wave 4: dropped"));
    CHECK(d.Waiting() == W::Plan(kSeed, 4, 1).size());
    CHECK(d.Wave() == 4);
}

TEST_CASE("rogue director: made_index counts the wave's binds, a give-up goes in front once, then is dropped") {
    Director d;
    d.Start(1, kSeed, 1);
    const auto asks = d.Tick(0, 1, 1, {}, CapsFor(false));
    REQUIRE(asks.size() == 4);
    d.Bound(asks[0].tag);
    d.Bound(asks[0].tag);   // (once)
    d.Bound(asks[1].tag);
    CHECK(d.MadeIndex() == 2);
    const std::size_t waiting = d.Waiting();
    d.GaveUp(asks[2].tag);
    CHECK(d.Waiting() == waiting + 1);
    const auto again = d.Tick(kPulse, 1, 1, {}, CapsFor(false));
    REQUIRE_FALSE(again.empty());
    CHECK(again.front().kind == asks[2].kind);
    d.GaveUp(again.front().tag);   // the second time: dropped
    CHECK(Has(d.TakeLines(), "given up 2 times: dropped"));
    CHECK(d.Waiting() == waiting - again.size() + 1);
    d.GaveUp(asks[0].tag);   // a bound one is not given up
    CHECK(d.MadeIndex() == 2);
}

TEST_CASE("rogue director: a kill counts once, only a bound one, with its kind's experience") {
    Director d;
    d.Start(1, kSeed, 1);
    const auto asks = d.Tick(0, 1, 1, {}, CapsFor(false));
    REQUIRE(asks.size() >= 2);
    CHECK_FALSE(d.Died(asks[0].tag).has_value());   // not bound: no kill
    d.Bound(asks[0].tag);
    CHECK(d.WaveOf(asks[0].tag) == std::optional<std::uint16_t>(1));
    const auto k = d.Died(asks[0].tag);
    REQUIRE(k.has_value());
    CHECK(k->kind == asks[0].kind);
    CHECK(k->wave == 1);
    CHECK(k->xp == W::XpOf(W::kKinds[asks[0].kind], false));
    CHECK_FALSE(d.Died(asks[0].tag).has_value());   // once
    CHECK_FALSE(d.WaveOf(asks[0].tag).has_value());
    CHECK(d.Kills() == 1);
    // Another key (a rogue id's death in a session): once per key.
    CHECK(d.DiedKey(77, 5, false, 3).has_value());
    CHECK_FALSE(d.DiedKey(77, 5, false, 3).has_value());
    CHECK(d.Kills() == 2);
    CHECK_FALSE(d.Died(9999).has_value());
}

TEST_CASE("rogue director: a new host goes on from made_index with the same plan") {
    Director old_host;
    old_host.Start(5, kSeed, 2);
    std::uint64_t now = 0;
    const auto asks = old_host.Tick(now, 3, 2, {}, CapsFor(true));
    REQUIRE(asks.size() == 4);
    old_host.Bound(asks[0].tag);
    old_host.Bound(asks[1].tag);   // two bound; two asked, not bound: the new host makes those again
    Director host;
    host.Resume(5, kSeed, 3, old_host.MadeIndex(), 2);
    CHECK(host.Running());
    CHECK(host.Wave() == 3);
    CHECK(host.MadeIndex() == 2);
    const auto plan = W::Plan(kSeed, 3, 2);
    CHECK(host.Waiting() == plan.size() - 2);
    CHECK(Has(host.TakeLines(), "host change: wave 3 goes on from made_index 2"));
    const auto next = host.Tick(now, 3, 2, {}, CapsFor(true));
    REQUIRE(next.size() >= 2);
    CHECK(next[0].kind == asks[2].kind);
    CHECK(next[1].kind == asks[3].kind);
}

TEST_CASE("rogue director: End says the last wave and the totals, then leaves nothing") {
    Director d;
    d.Start(9, kSeed, 1);
    const auto asks = d.Tick(0, 1, 1, {}, CapsFor(false));
    d.Bound(asks[0].tag);
    d.Died(asks[0].tag);
    d.End();
    CHECK_FALSE(d.Running());
    CHECK(d.Waiting() == 0);
    CHECK(d.Asked() == 0);
    CHECK(d.Wave() == 0);
    const auto lines = d.TakeLines();
    CHECK(Has(lines, "rogue: wave 1 budget 8 made 1 of"));
    CHECK(Has(lines, "rogue: run 9 director end: wave 1, kills 1"));
    CHECK(d.Tick(kPulse, 1, 1, {}, CapsFor(false)).empty());
    d.End();   // (twice: nothing)
    CHECK(d.TakeLines().empty());
}

TEST_CASE("rogue director: the published run and the kill queue") {
    CHECK_FALSE(RunOn());
    CHECK(Current() == RunView{});
    RunView v;
    v.on = true;
    v.waves = true;
    v.run_id = 4;
    v.seed = kSeed;
    v.wave = 2;
    Publish(v);
    CHECK(RunOn());
    CHECK(Current() == v);
    PostKill(Kill{1, false, 2, 1});
    PostKill(Kill{5, false, 2, 3});
    const auto kills = TakeKills();
    REQUIRE(kills.size() == 2);
    CHECK(kills[1].xp == 3);
    CHECK(TakeKills().empty());
    PostKill(Kill{1, false, 2, 1});
    DropKills();
    CHECK(TakeKills().empty());
    Publish(RunView{});
    CHECK_FALSE(RunOn());
    CHECK(Current() == RunView{});
}

// ---- design-rogue-field-arena F2: shares, caps, recycle, night swap ----
namespace {

namespace RA = CoopRogueArena;

// Every ask of one wave for one share (no caps reached), as plan indexes are not visible: the kinds in ask order.
std::vector<Ask> DrainShare(Director& d, std::uint64_t& now, std::uint16_t wave, unsigned players, RA::Share s) {
    std::vector<Ask> all;
    for (int i = 0; i < 200; ++i) {
        const auto asks = d.Tick(now, wave, players, Counts{}, CapsFor(true), s);
        all.insert(all.end(), asks.begin(), asks.end());
        now += kPulse;
        if (asks.empty() && d.Waiting() == 0) {
            break;
        }
    }
    return all;
}

std::vector<std::uint8_t> Kinds(const std::vector<Ask>& asks) {
    std::vector<std::uint8_t> out;
    for (const Ask& a : asks) {
        out.push_back(a.kind);
    }
    return out;
}

}  // namespace

TEST_CASE("rogue field F2: ShareOf over 1-8 players: every plan entry made by exactly one game, solo = every entry") {
    for (unsigned n = 1; n <= 8; ++n) {
        std::vector<std::uint8_t> roster;
        for (unsigned p = 0; p < n; ++p) {
            roster.push_back(static_cast<std::uint8_t>(10 + 3 * p));   // (player numbers with gaps)
        }
        const auto plan = W::Plan(kSeed, 7, n);
        std::vector<std::uint8_t> joined(plan.size(), 0xff);
        std::vector<unsigned> count(n, 0);
        for (unsigned p = 0; p < n; ++p) {
            const RA::Share s = RA::ShareOf(roster, roster[p]);
            CHECK(s.n == n);
            CHECK(s.rank == p);
            Director d;
            d.Start(1, kSeed, n);
            std::uint64_t now = 0;
            // (wave 7 planned at once: the first Tick)
            const auto asks = DrainShare(d, now, 7, n, s);
            count[p] = static_cast<unsigned>(asks.size());
            // Our share is the plan's entries i with i mod n == rank, in plan order.
            std::size_t k = 0;
            for (std::size_t i = 0; i < plan.size(); ++i) {
                if (RA::Mine(static_cast<std::uint32_t>(i), s)) {
                    REQUIRE(k < asks.size());
                    CHECK(asks[k].kind == plan[i].kind);
                    CHECK(joined[i] == 0xff);
                    joined[i] = static_cast<std::uint8_t>(p);
                    ++k;
                }
            }
            CHECK(k == asks.size());
        }
        CHECK(std::count(joined.begin(), joined.end(), 0xff) == 0);
        const auto [lo, hi] = std::minmax_element(count.begin(), count.end());
        CHECK(*hi - *lo <= 1);   // (an even split)
    }
    // Solo / sealed: {0, 1} = today's rule.
    CHECK(RA::ShareOf({}, 4) == RA::Share{0, 1});
    const std::uint8_t one[] = {4};
    CHECK(RA::ShareOf(one, 4) == RA::Share{0, 1});
    Director solo, share1;
    solo.Start(1, kSeed, 1);
    share1.Start(1, kSeed, 1);
    std::uint64_t a = 0, b = 0;
    CHECK(Kinds(Drain(solo, a, 3, 1)) == Kinds(DrainShare(share1, b, 3, 1, RA::Share{0, 1})));
}

TEST_CASE("rogue field F2: the roster is by player number, a player not in it makes nothing, repeats ignored") {
    const std::uint8_t roster[] = {7, 2, 5, 2};
    CHECK(RA::ShareOf(roster, 2) == RA::Share{0, 3});
    CHECK(RA::ShareOf(roster, 5) == RA::Share{1, 3});
    CHECK(RA::ShareOf(roster, 7) == RA::Share{2, 3});
    const RA::Share out = RA::ShareOf(roster, 9);   // (not in the arena at the wave's start)
    CHECK(out == RA::Share{3, 3});
    for (std::uint32_t i = 0; i < 30; ++i) {
        CHECK_FALSE(RA::Mine(i, out));
    }
    Director d;
    d.Start(1, kSeed, 3);
    std::uint64_t now = 0;
    CHECK(DrainShare(d, now, 4, 3, out).empty());
}

TEST_CASE("rogue field F2: a leave mid-wave: the wave keeps its split, the next wave splits among those left") {
    // Three players at wave 2's start; player 3 (rank 2) leaves during it. Wave 3 is planned with the roster then.
    const std::uint8_t three[] = {1, 2, 3};
    const std::uint8_t two[] = {1, 2};
    Director p1, p2;
    p1.Start(1, kSeed, 3);
    p2.Start(1, kSeed, 3);
    std::uint64_t t1 = 0, t2 = 0;
    const auto w2a = DrainShare(p1, t1, 2, 3, RA::ShareOf(three, 1));
    const auto w2b = DrainShare(p2, t2, 2, 3, RA::ShareOf(three, 2));
    CHECK(p1.ShareNow() == RA::Share{0, 3});
    // (the share a Tick gets mid-wave does not change the wave already planned)
    CHECK(p1.Tick(t1, 2, 3, Counts{}, CapsFor(true), RA::ShareOf(two, 1)).empty());
    CHECK(p1.ShareNow() == RA::Share{0, 3});
    const auto plan3 = W::Plan(kSeed, 3, 3);   // (the party at the countdown: the budget does not shrink)
    const auto w3a = DrainShare(p1, t1, 3, 3, RA::ShareOf(two, 1));
    const auto w3b = DrainShare(p2, t2, 3, 3, RA::ShareOf(two, 2));
    CHECK(p1.ShareNow() == RA::Share{0, 2});
    CHECK(w3a.size() + w3b.size() == plan3.size());
    CHECK(w2a.size() + w2b.size() < W::Plan(kSeed, 2, 3).size());   // (rank 2's third of wave 2 went with him)
}

TEST_CASE("rogue field F2: far-apart players: each game's caps are its own, one at its awake cap stops only itself") {
    const std::uint8_t roster[] = {1, 2};
    Director near, far;
    near.Start(1, kSeed, 2);
    far.Start(1, kSeed, 2);
    const Counts full{kAwakeCap, 3, 20};   // (its walk is full; its own and the session's are not)
    CHECK(near.Tick(0, 5, 2, full, CapsFor(true), RA::ShareOf(roster, 1)).empty());
    CHECK(far.Tick(0, 5, 2, Counts{0, 0, 20}, CapsFor(true), RA::ShareOf(roster, 2)).size() ==
          W::kWaveRules.per_pulse);
}

TEST_CASE("rogue field F2: MayMake under each cap, and the budget after hand-overs (own = made + handed over)") {
    const Caps c = CapsFor(true);
    CHECK(MayMake(Counts{0, 0, 0}, c));
    CHECK_FALSE(MayMake(Counts{kAwakeCap, 0, 0}, c));
    CHECK_FALSE(MayMake(Counts{0, kOwnCap, 0}, c));
    CHECK_FALSE(MayMake(Counts{0, 0, kTotalCap}, c));
    CHECK(MayMake(Counts{kAwakeCap - 1, kOwnCap - 1, kTotalCap - 1}, c));
    // Five made here and three handed over to us by the near rule: we own eight now, the own cap holds.
    Director d;
    d.Start(1, kSeed, 2);
    const Counts handed{6, 5 + 3, 12};
    CHECK(d.Tick(0, 6, 2, handed, c).empty());
    // One of them dies: one ask, and never past the cap within a pulse (asks count as they go).
    const auto asks = d.Tick(kPulse, 6, 2, Counts{5, 7, 11}, c);
    CHECK(asks.size() == 1);
}

TEST_CASE("rogue field F2: the sample budget per owner stays under 200 a second") {
    CHECK(OwnSamplesMost(kOwnCap) <= kOwnSampleBudget);
    CHECK(OwnSamplesMost(kOwnCap + 1) > kOwnSampleBudget);   // (the cap is the largest that fits)
    CHECK(kOwnSampleBudget < 240);                           // (under the server's channel-4 limit)
    // An owner asked pulse after pulse with nothing dying never owns more than kOwnCap.
    Director d;
    d.Start(1, kSeed, 4);
    std::size_t own = 0;
    for (int i = 0; i < 40; ++i) {
        own += d.Tick(static_cast<std::uint64_t>(i) * kPulse, 10, 4, Counts{0, own, own}, CapsFor(true)).size();
    }
    CHECK(own == kOwnCap);
    CHECK(OwnSamplesMost(own) <= 200);
}

TEST_CASE("rogue field F2: the cap by player count (section 5's table), players spread") {
    // Each game: its own awake walk (spread: only its own crowd), its own owned count, the session's total.
    const auto most = [](unsigned n) {
        std::vector<Director> games(n);
        std::vector<std::size_t> own(n, 0);
        std::vector<std::uint8_t> roster;
        for (unsigned p = 0; p < n; ++p) {
            roster.push_back(static_cast<std::uint8_t>(p + 1));
            games[p].Start(1, kSeed, n);
        }
        const bool session = n > 1;
        for (int pulse = 0; pulse < 60; ++pulse) {
            for (unsigned p = 0; p < n; ++p) {
                std::size_t total = 0;
                for (const std::size_t o : own) {
                    total += o;
                }
                const Counts c{own[p], session ? own[p] : own[p], session ? total : own[p]};
                own[p] += games[p]
                              .Tick(static_cast<std::uint64_t>(pulse) * kPulse, 60, n, c, CapsFor(session),
                                    session ? RA::ShareOf(roster, roster[p]) : RA::Share{})
                              .size();
            }
        }
        std::size_t total = 0;
        for (const std::size_t o : own) {
            total += o;
        }
        return total;
    };
    CHECK(most(1) == kAwakeCap);    // solo: 18 (frame only)
    CHECK(most(2) == 2 * kOwnCap);  // 2: 16-20
    CHECK(most(4) == 4 * kOwnCap);  // 4: 32-40 spread
    CHECK(most(8) == kTotalCap);    // 8+: 64 (kTotalCap)
    CHECK(most(12) == kTotalCap);
}

TEST_CASE("rogue field F2: recycle after 10 s asleep: the entry goes in front again, no kill, the lines say it") {
    Director d;
    d.Start(1, kSeed, 1);
    std::uint64_t now = 0;
    const auto first = d.Tick(now, 3, 1, Counts{}, CapsFor(false));
    REQUIRE(!first.empty());
    CHECK_FALSE(d.Recycle(first[0].tag));   // (not bound yet: nothing)
    d.Bound(first[0].tag);
    CHECK(d.Recycle(first[0].tag));
    CHECK_FALSE(d.Recycle(first[0].tag));   // (once)
    CHECK(d.Recycled() == 1);
    CHECK_FALSE(d.Died(first[0].tag).has_value());   // (no kill)
    CHECK(d.Kills() == 0);
    now += kPulse;
    const auto again = d.Tick(now, 3, 1, Counts{}, CapsFor(false));
    REQUIRE(!again.empty());
    CHECK(again[0].kind == first[0].kind);   // (in front)
    CHECK(again[0].tag != first[0].tag);
    d.End();
    const auto lines = d.TakeLines();
    CHECK(Has(lines, "recycled 1"));

    RA::AsleepWatch w;
    using S = RA::AsleepWatch::Seen;
    const S asleep[] = {{0xa0, true}, {0xb0, false}};
    CHECK(w.Step(asleep, 1000).empty());
    CHECK(w.Step(asleep, 1000 + RA::kRecycleAsleepMs - 1).empty());
    const auto due = w.Step(asleep, 1000 + RA::kRecycleAsleepMs);
    CHECK(due == std::vector<std::uint64_t>{0xa0});
    // A waking starts it again from 0; one off the list is forgotten.
    const S woke[] = {{0xa0, false}};
    CHECK(w.Step(woke, 20'000).empty());
    const S slept[] = {{0xa0, true}};
    CHECK(w.Step(slept, 21'000).empty());
    CHECK(w.Step(slept, 21'000 + RA::kRecycleAsleepMs - 1).empty());
    CHECK(w.Step({}, 40'000).empty());
    CHECK(w.Asleep() == 0);
}

TEST_CASE("rogue field F2: the night swap: Stalchild by day or with players together becomes the next kind of its cost") {
    const auto stal = static_cast<std::uint8_t>(W::FindKind("Stalchild") - W::kKinds.data());
    const auto dodongo = static_cast<std::uint8_t>(W::FindKind("BabyDodongo") - W::kKinds.data());
    CHECK(DayKind(stal, 1) == dodongo);
    CHECK(DayKind(dodongo, 1) == dodongo);   // (no other cost-1 day kind by wave 1: itself)
    CHECK(W::kKinds[DayKind(stal, 9)].cost == W::kKinds[stal].cost);
    CHECK(RA::IsNight(19u * 3600u));
    CHECK(RA::IsNight(3u * 3600u));
    CHECK_FALSE(RA::IsNight(6u * 3600u));
    CHECK_FALSE(RA::IsNight(12u * 3600u));
    CHECK_FALSE(RA::SwapNightKind(false, 12u * 3600u, 4));   // (a sealed room: never)
    CHECK_FALSE(RA::SwapNightKind(true, 20u * 3600u, 1));    // (solo at night: the Stalchild rise)
    CHECK_FALSE(RA::SwapNightKind(true, std::nullopt, 1));   // (no clock read: as planned)
    CHECK(RA::SwapNightKind(true, 12u * 3600u, 1));          // (solo by day)
    CHECK(RA::SwapNightKind(true, 20u * 3600u, 2));          // (together: copies sink)
    // A wave asked with the swap has no Stalchild; the wave line counts the swaps; the plan is unchanged.
    Director d;
    d.Start(1, kSeed, 1);
    std::uint64_t now = 0;
    std::size_t stals = 0;
    for (const auto& e : W::Plan(kSeed, 1, 1)) {
        stals += e.kind == stal ? 1 : 0;
    }
    std::vector<Ask> all;
    for (int i = 0; i < 20; ++i) {
        const auto asks = d.Tick(now, 1, 1, Counts{}, CapsFor(false), RA::Share{}, true);
        all.insert(all.end(), asks.begin(), asks.end());
        now += kPulse;
    }
    CHECK(std::none_of(all.begin(), all.end(), [&](const Ask& a) { return a.kind == stal; }));
    d.End();
    const auto lines = d.TakeLines();
    if (stals != 0) {
        CHECK(Has(lines, "night kinds swapped " + std::to_string(stals)));
    }
}
