// Tests for the Trial of Courage wave director (lichii/hook/coop_rogue_director.cpp; coord
// reports/design-rogue-hordes.md phase 1: wave clock, cap, host change, kill once, End leaves 0).
#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "coop_rogue_director.h"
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
