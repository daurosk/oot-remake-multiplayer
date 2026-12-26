// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-trial-upgrade-aura-0144 P1 (lichii/hook/coop_rogue_aura.h): the upgrade looks' table and the Keeper that keeps
// a body's leaves playing.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_aura.h"
#include "coop_rogue_level.h"

namespace au = CoopRogueAura;
using Type = au::Op::Type;

namespace {

constexpr std::uint64_t kBody = 0x1000;
constexpr au::Kinds kPower = au::Bit(au::Kind::power);
constexpr au::Kinds kTide = au::Bit(au::Kind::tide);
constexpr au::Kinds kPT = kPower | kTide;  // (two kinds, one pack key each: two leaves)

std::size_t LeafOf(std::string_view key) {
    for (std::size_t i = 0; i < au::kLeaves.size(); ++i) {
        if (au::kLeaves[i].key == key) {
            return i;
        }
    }
    return au::kLeaves.size();
}

// Runs one leaf's chain from `first` with the game's answers; the ops made, in order.
std::vector<Type> Chain(au::Keeper& k, std::optional<au::Op> first, std::vector<bool> answers) {
    std::vector<Type> made;
    std::optional<au::Op> op = first;
    std::size_t n = 0;
    while (op) {
        made.push_back(op->type);
        op = k.Done(n < answers.size() ? answers[n] : false);
        ++n;
    }
    return made;
}

}  // namespace

TEST_CASE("upgrade aura table: P1 kinds, every leaf once, rows that exist") {
    CHECK(au::KindsOf("might") == kPower);
    CHECK(au::KindsOf("haste") == kTide);
    CHECK(au::KindsOf("nope") == 0);
    std::set<std::string_view> keys;
    for (const au::Leaf& l : au::kLeaves) {
        CHECK(keys.insert(l.key).second);  // no two kinds share a leaf name
        CHECK(l.key.size() < 0x40);        // (the game block's text room)
    }
    for (const char* key : {"Coop_Aura_Power", "Coop_Aura_Tide", "Coop_Aura_Stride", "Coop_Aura_Arsenal"}) {
        CHECK(LeafOf(key) < au::kLeaves.size());
    }
    // (fix-trial-effects-show-0152: never the game's state-bound leaves: they show nothing outside the state)
    for (const char* key : {"右前腕", "左前腕", "水ポタ_肩_左", "水ポタ_肩_右", "蒸気_右足_立ち止まり", "腰"}) {
        CHECK(LeafOf(key) == au::kLeaves.size());
    }
    for (const au::RowKinds& r : au::kRowKinds) {
        const auto* row = CoopRogueArsenal::Find(r.id);
        REQUIRE(row != nullptr);
        CHECK(row->kind != CoopRogueArsenal::Kind::combo);  // (a combo's kinds come from its partners)
        CHECK(row->kind != CoopRogueArsenal::Kind::item);   // (an item row's piece wears the weapon look)
        CHECK(r.kinds != 0);
    }
    const auto owned = au::KindsOwned([](std::string_view id) { return id == "haste" ? 2 : 0; });
    CHECK(owned == kTide);
}

// P3 (design 4.5): the table test over kRows + grants.
TEST_CASE("upgrade aura table: all 8 kinds, every row and grant mapped or named none") {
    using K = au::Kind;
    // Every kind has at least one lasting leaf; at most 2 leaves a kind play at once (a P4 fallback set, at most 2,
    // plays only while the kind's pack key is refused); the whole table fits the game block.
    for (std::size_t k = 0; k < au::kKinds; ++k) {
        const auto n = std::count_if(au::kLeaves.begin(), au::kLeaves.end(), [k](const au::Leaf& l) {
            return static_cast<std::size_t>(l.kind) == k && !l.fallback;
        });
        const auto fb = std::count_if(au::kLeaves.begin(), au::kLeaves.end(), [k](const au::Leaf& l) {
            return static_cast<std::size_t>(l.kind) == k && l.fallback;
        });
        CHECK(n >= 1);
        CHECK(n <= 2);
        CHECK(fb <= 2);
    }
    CHECK(au::kLeaves.size() <= au::kLeavesMax);
    // The leaf keys of design 4.5, each a single row of both Link users (au.py), the ice adult only.
    constexpr std::array<std::string_view, 9> kBothAges{"Coop_Aura_Power",   "Coop_Aura_Tide",    "Coop_Aura_Stride",
                                                      "Coop_Aura_Arsenal", "NayruTrigger_01_L", "NayruTrigger_01_R",
                                                      "Coop_Power_GuardHands",   "Coop_Aura_Life",    "Coop_Aura_Magic"};
    constexpr std::array<std::string_view, 2> kBothAgesVeils{"Healing_HP_Full_01", "Healing_MP_Full_01"};
    constexpr std::array<std::string_view, 2> kAdultOnly{"右手氷", "左手氷"};
    for (const au::Leaf& l : au::kLeaves) {
        const bool both = std::find(kBothAges.begin(), kBothAges.end(), l.key) != kBothAges.end() ||
                          std::find(kBothAgesVeils.begin(), kBothAgesVeils.end(), l.key) != kBothAgesVeils.end();
        const bool adult = std::find(kAdultOnly.begin(), kAdultOnly.end(), l.key) != kAdultOnly.end();
        CHECK_MESSAGE(both != adult, l.key);
        CHECK(l.adult_only == adult);
        // Never a whole state key (NayruLove, Chemical_Fire, Wet_*, Condition_*, Charge): only leaves.
        CHECK(l.key != "NayruLove");
        CHECK(l.key != "Chemical_Fire");
        CHECK(l.key.substr(0, 4) != "Wet_");
        CHECK(l.key.substr(0, 10) != "Condition_");
    }
    // Pulsed: only the game one-shots of Guard, Life, Magic, each a fallback of that kind's P4 pack key.
    for (const au::Leaf& l : au::kLeaves) {
        const bool kind57 = l.kind == K::guard || l.kind == K::life || l.kind == K::magic;
        CHECK((l.pulse_ms != 0) == (kind57 && (l.fallback || l.key == "Coop_Power_GuardHands")));
    }
    // Every row of kRows: an item row has no aura (named); every other row lights at least one kind.
    for (const auto& row : CoopRogueArsenal::kRows) {
        if (row.kind == CoopRogueArsenal::Kind::item) {
            CHECK_MESSAGE(au::KindsOf(row.id) == 0, row.id);
        } else if (std::find(au::kRowsNone.begin(), au::kRowsNone.end(), row.id) != au::kRowsNone.end()) {
            CHECK_MESSAGE(au::KindsOf(row.id) == 0, row.id);   // (named none)
        } else {
            CHECK_MESSAGE(au::KindsOf(row.id) != 0, row.id);
        }
        // The combo rule: a combo wears both partners' kinds.
        if (row.kind == CoopRogueArsenal::Kind::combo) {
            CHECK_MESSAGE(au::KindsOf(row.id) == (au::KindsOf(row.partner_a) | au::KindsOf(row.partner_b)), row.id);
        }
    }
    // Design 4.5's rows, kind by kind.
    CHECK(au::KindsOf("swiftness") == au::Bit(K::stride));
    CHECK(au::KindsOf("magnet") == au::Bit(K::stride));
    for (std::string_view id : {"bomb_bloom", "megaton_tremor", "dins_ember", "nut_burst", "chu_pack", "bloom"}) {
        CHECK_MESSAGE(au::KindsOf(id) == au::Bit(K::arsenal), id);
    }
    CHECK(au::KindsOf("ice_arrow") == au::Bit(K::frost));
    CHECK(au::KindsOf("fortitude") == au::Bit(K::guard));
    CHECK(au::KindsOf("nayrus_ward") == au::Bit(K::guard));
    CHECK(au::KindsOf("heart_vessel") == au::Bit(K::life));
    CHECK(au::KindsOf("fairys_favor") == au::Bit(K::life));
    CHECK(au::KindsOf("magic_font") == au::Bit(K::magic));
    CHECK(au::KindsOf("great_fairys_gift") == au::Bit(K::magic));
    // Design 4.5's combos.
    for (std::string_view id : {"mountain_roar", "sunburst", "forest_ambush"}) {
        CHECK_MESSAGE(au::KindsOf(id) == au::Bit(K::arsenal), id);
    }
    CHECK(au::KindsOf("ward_breaker") == (au::Bit(K::arsenal) | au::Bit(K::guard)));
    CHECK(au::KindsOf("goddess_wrath") == (au::Bit(K::arsenal) | au::Bit(K::guard)));
    CHECK(au::KindsOf("chu_stampede") == (au::Bit(K::arsenal) | au::Bit(K::tide)));
    CHECK(au::KindsOf("fairy_fountain") == (au::Bit(K::life) | au::Bit(K::magic)));
    CHECK(au::KindsOf("embrace") == au::Bit(K::life));
    CHECK(au::KindsOf("iron_hide") == (au::Bit(K::guard) | au::Bit(K::power)));
    CHECK(au::KindsOf("shatter") == (au::Bit(K::arsenal) | au::Bit(K::frost)));
    // A combo replaced both partners (their levels gone): the look stays.
    const auto merged = au::KindsOwned([](std::string_view id) { return id == "iron_hide" ? 1 : 0; });
    CHECK(merged == (au::Bit(K::guard) | au::Bit(K::power)));
    // Grants: every grant / filler id of the level table (0xE1..0xF3) lights a kind or is named none, never both.
    for (unsigned id = 0xE1; id <= 0xF3; ++id) {
        const auto g = static_cast<std::uint8_t>(id);
        const bool lit = au::KindsOfGrant(g) != 0;
        const bool none = std::find(au::kGrantsNone.begin(), au::kGrantsNone.end(), g) != au::kGrantsNone.end();
        CHECK_MESSAGE(lit != none, id);
    }
    CHECK(au::KindsOfGrant(CoopRogueLevel::kGrantDefence) == au::Bit(K::guard));
    CHECK(au::KindsOfGrant(CoopRogueLevel::kGrantHeart) == au::Bit(K::life));
    CHECK(au::KindsOfGrant(CoopRogueLevel::kGrantMagic) == au::Bit(K::magic));
    const auto granted =
        au::KindsOwnedGrants([](std::uint8_t id) { return id == CoopRogueLevel::kGrantHeart ? 1 : 0; });
    CHECK(granted == au::Bit(K::life));
}

// P3: a pulsed kind (one-shot leaf) is started again only after its period, not at every 500 ms check.
TEST_CASE("upgrade aura keeper: a pulsed kind starts again every pulse, not every check") {
    au::Keeper k;
    const au::Kinds life = au::Bit(au::Kind::life);
    const std::size_t veil = LeafOf("Healing_HP_Full_01");
    REQUIRE(veil < au::kLeaves.size());
    const std::uint32_t pulse = au::kLeaves[veil].pulse_ms;
    REQUIRE(pulse > au::kCheckMs);
    std::uint64_t now = 1000;
    auto op = k.Step(now, life, kBody, false);
    REQUIRE(op);
    CHECK(op->Key() == "Coop_Aura_Life");  // (P4: the pack key first; refused here: no pack -> the pulse)
    CHECK(Chain(k, op, {false, false}) == std::vector<Type>{Type::find, Type::search});
    op = k.Step(now, life, kBody, false);
    REQUIRE(op);
    CHECK(op->leaf == veil);
    CHECK(Chain(k, op, {false, true, true}) == std::vector<Type>{Type::find, Type::search, Type::emit});
    // The one-shot ended at once: no call until its period is over.
    for (std::uint64_t t = now + au::kCheckMs; t < now + pulse; t += au::kCheckMs) {
        CHECK_FALSE(k.Step(t, life, kBody, false));
    }
    op = k.Step(now + pulse, life, kBody, false);
    REQUIRE(op);
    CHECK(Chain(k, op, {false, true, true}) == std::vector<Type>{Type::find, Type::search, Type::emit});
}

// P3: the adult-only Frost on a child body: the search refuses, said once, never asked again; other kinds go on.
TEST_CASE("upgrade aura keeper: frost on a child body is refused once, power still starts") {
    au::Keeper k;
    const au::Kinds want = kPower | au::Bit(au::Kind::frost);
    std::uint64_t now = 1000;
    int started = 0, refused = 0;
    for (int i = 0; i < 3; ++i) {
        const auto op = k.Step(now, want, kBody, false);
        REQUIRE(op);
        const bool frost = au::kLeaves[op->leaf].kind == au::Kind::frost;
        const auto made = Chain(k, op, frost ? std::vector<bool>{false, false} : std::vector<bool>{false, true, true});
        started += made.size() == 3 ? 1 : 0;
        refused += made.size() == 2 ? 1 : 0;
    }
    CHECK(started == 1);  // (Coop_Aura_Power: one key, both wrists)
    CHECK(refused == 2);
    for (int i = 0; i < 4; ++i) {
        now += au::kCheckMs;
        for (auto op = k.Step(now, want, kBody, false); op; op = k.Step(now, want, kBody, false)) {
            CHECK(au::kLeaves[op->leaf].kind == au::Kind::power);  // (frost never asked again on this body)
            Chain(k, op, {true});
        }
    }
    const auto lines = k.TakeLines();
    CHECK(std::count(lines.begin(), lines.end(), "aura frost 右手氷: not in this body's user") == 1);
}

TEST_CASE("upgrade aura keeper: want -> find, search, emit once per leaf, playing -> no start") {
    au::Keeper k;
    std::uint64_t now = 1000;
    CHECK_FALSE(k.Step(now, 0, kBody, false));  // nothing wanted: no call
    CHECK_FALSE(k.Busy());
    // Power + Tide: each key started by find (not playing), search (found), emit.
    for (int leaf = 0; leaf < 2; ++leaf) {
        const auto op = k.Step(now, kPT, kBody, false);
        REQUIRE(op);
        CHECK(au::kLeaves[op->leaf].kind == (leaf == 0 ? au::Kind::power : au::Kind::tide));
        CHECK(Chain(k, op, {false, true, true}) == std::vector<Type>{Type::find, Type::search, Type::emit});
        CHECK(k.Started(op->leaf));
    }
    CHECK_FALSE(k.Step(now, kPT, kBody, false));  // (both asked this check)
    CHECK(k.Busy());
    // 500 ms on: asked again, both still play -> no start.
    now += au::kCheckMs;
    for (int leaf = 0; leaf < 2; ++leaf) {
        const auto op = k.Step(now, kPT, kBody, false);
        REQUIRE(op);
        CHECK(Chain(k, op, {true}) == std::vector<Type>{Type::find});
    }
    CHECK_FALSE(k.Step(now, kPT, kBody, false));
    const auto lines = k.TakeLines();
    CHECK(std::count(lines.begin(), lines.end(), "aura power Coop_Aura_Power: found") == 1);
    CHECK(std::count(lines.begin(), lines.end(), "aura power Coop_Aura_Power: started") == 1);
    CHECK(std::count(lines.begin(), lines.end(), "aura tide Coop_Aura_Tide: started") == 1);
}

TEST_CASE("upgrade aura keeper: a leaf that ended is started again and counted") {
    au::Keeper k;
    std::uint64_t now = 1000;
    const std::size_t power = LeafOf("Coop_Aura_Power");
    for (int leaf = 0; leaf < 2; ++leaf) {
        Chain(k, k.Step(now, kPT, kBody, false), {false, true, true});
    }
    now += au::kCheckMs;
    auto op = k.Step(now, kPT, kBody, false);
    REQUIRE(op);
    CHECK(op->leaf == power);
    CHECK(Chain(k, op, {false, true, true}) == std::vector<Type>{Type::find, Type::search, Type::emit});  // ended
    Chain(k, k.Step(now, kPT, kBody, false), {true});
    k.TakeLines();
    // The count line after 60 s: power restarted once (only one "started" line ever: once per body).
    now = 1000 + au::kCountMs;
    k.Step(now, kPT, kBody, false);  // (the first Step set the clock at 1000)
    const auto lines = k.TakeLines();
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.front() == "aura: kinds 0x03, playing 2, restarted in 60 s: power 1 tide 0");
}

TEST_CASE("upgrade aura keeper: a kind that goes kills its own handles only") {
    au::Keeper k;
    std::uint64_t now = 1000;
    for (int leaf = 0; leaf < 2; ++leaf) {
        Chain(k, k.Step(now, kPower | kTide, kBody, false), {false, true, true});
    }
    // Power goes: its key killed by our own handle (its leaf index); Tide untouched.
    std::set<std::size_t> killed;
    for (int i = 0; i < 1; ++i) {
        const auto op = k.Step(now, kTide, kBody, false);
        REQUIRE(op);
        CHECK(op->type == Type::kill);
        CHECK(au::kLeaves[op->leaf].kind == au::Kind::power);
        killed.insert(op->leaf);
        CHECK_FALSE(k.Done(true));
    }
    CHECK(killed.size() == 1);
    CHECK_FALSE(k.Step(now, kTide, kBody, false));
    // A leaf the game itself plays but we never started is never killed.
    au::Keeper k2;
    const auto op = k2.Step(now, kPower, kBody, false);
    Chain(k2, op, {true});  // (already playing: the game's own state)
    CHECK_FALSE(k2.Started(op->leaf));
    k2.Step(now, kPower, kBody, false);
    k2.Done(true);
    CHECK_FALSE(k2.Step(now + au::kCheckMs, 0, kBody, false));  // nothing of ours to kill
    CHECK_FALSE(k2.Busy());
}

TEST_CASE("upgrade aura keeper: held -> no call, run over -> killed, idle -> no call") {
    au::Keeper k;
    std::uint64_t now = 1000;
    CHECK_FALSE(k.Step(now, kPT, kBody, true));  // held (menu, event, downed): nothing asked
    for (int leaf = 0; leaf < 2; ++leaf) {
        Chain(k, k.Step(now, kPT, kBody, false), {false, true, true});
    }
    CHECK_FALSE(k.Step(now + 10 * au::kCheckMs, 0, kBody, true));  // held: not killed yet
    CHECK(k.Busy());
    auto op = k.Step(now + 10 * au::kCheckMs, 0, kBody, false);  // (the run ends / a form: want 0)
    REQUIRE(op);
    CHECK(op->type == Type::kill);
    k.Done(true);
    op = k.Step(now + 10 * au::kCheckMs, 0, kBody, false);
    REQUIRE(op);
    CHECK(op->type == Type::kill);
    k.Done(true);
    CHECK_FALSE(k.Step(now + 20 * au::kCheckMs, 0, kBody, false));
    CHECK_FALSE(k.Busy());
}

TEST_CASE("upgrade aura keeper: a new body starts again, a refused key is asked once per body") {
    au::Keeper k;
    std::uint64_t now = 1000;
    // Power's key is not in this body's user (N1 false for it): said once, never asked again here.
    for (int leaf = 0; leaf < 2; ++leaf) {
        const auto op = k.Step(now, kPT, kBody, false);
        REQUIRE(op);
        const bool left = op->Key() == "Coop_Aura_Power";
        Chain(k, op, {false, !left, true});
    }
    now += au::kCheckMs;
    auto op = k.Step(now, kPT, kBody, false);
    REQUIRE(op);
    CHECK(op->Key() == "Coop_Aura_Tide");
    k.Done(true);
    CHECK_FALSE(k.Step(now, kPT, kBody, false));
    auto lines = k.TakeLines();
    CHECK(std::count(lines.begin(), lines.end(), "aura power Coop_Aura_Power: not in this body's user") == 1);
    // A new body (a load, an age change): nothing killed (its leaves went with the old one), both asked again.
    constexpr std::uint64_t kNew = 0x2000;
    std::set<std::string_view> asked;
    for (int leaf = 0; leaf < 2; ++leaf) {
        op = k.Step(now, kPT, kNew, false);
        REQUIRE(op);
        CHECK(op->type == Type::find);
        asked.insert(op->Key());
        Chain(k, op, {false, true, true});
    }
    CHECK(asked.size() == 2);
    lines = k.TakeLines();
    CHECK(std::count(lines.begin(), lines.end(), "aura power Coop_Aura_Power: started") == 1);  // (once per body)
    // Forget (the Link was made again): the same.
    k.Forget();
    op = k.Step(now, kPT, kNew, false);
    REQUIRE(op);
    CHECK(op->type == Type::find);
}

TEST_CASE("upgrade aura P4: Guard / Life / Magic wear the pack key, the game's pulse only when it is missing") {
    constexpr au::Kinds kGuard = au::Bit(au::Kind::guard);
    constexpr au::Kinds kLife = au::Bit(au::Kind::life);
    constexpr au::Kinds kMagic = au::Bit(au::Kind::magic);
    // Guard's is a one-shot of its own: pulsed, and never the ward's crystal (design-trial-powers-0152 F3).
    CHECK(au::kLeaves[LeafOf("Coop_Power_GuardHands")].pulse_ms == 6000);
    CHECK_FALSE(au::kLeaves[LeafOf("Coop_Power_GuardHands")].fallback);
    CHECK(LeafOf("Coop_Aura_Guard") == au::kLeaves.size());
    for (const char* key : {"Coop_Aura_Life", "Coop_Aura_Magic"}) {
        REQUIRE(LeafOf(key) < au::kLeaves.size());
        CHECK(au::kLeaves[LeafOf(key)].pulse_ms == 0);  // (lasting)
        CHECK_FALSE(au::kLeaves[LeafOf(key)].fallback);
    }
    for (const au::Leaf& l : au::kLeaves) {
        CHECK((l.fallback || l.key == "Coop_Power_GuardHands") == (l.pulse_ms != 0));  // (every other pulsed leaf is a fallback)
        if (l.fallback) {
            CHECK(std::any_of(au::kLeaves.begin(), au::kLeaves.end(),
                              [&](const au::Leaf& o) { return o.kind == l.kind && !o.fallback; }));
        }
    }
    CHECK(au::kLeaves.size() <= au::kLeavesMax);
    // The pack is in: one lasting key a kind, started once, never the game's pulse.
    {
        au::Keeper k;
        std::uint64_t now = 1000;
        std::set<std::string_view> started;
        for (int round = 0; round < 40; ++round, now += au::kCheckMs) {
            while (auto op = k.Step(now, kGuard | kLife | kMagic, kBody, false)) {
                if (op->type == Type::find && !k.Started(op->leaf)) {
                    started.insert(op->Key());
                    Chain(k, op, {false, true, true});
                } else {
                    Chain(k, op, {true});  // (still playing)
                }
            }
        }
        CHECK(started == std::set<std::string_view>{"Coop_Power_GuardHands", "Coop_Aura_Life", "Coop_Aura_Magic"});
        // Guard goes: its own key killed, nothing else.
        auto op = k.Step(now, kLife | kMagic, kBody, false);
        REQUIRE(op);
        CHECK(op->type == Type::kill);
        CHECK(op->Key() == "Coop_Power_GuardHands");
        k.Done(true);
    }
    // No pack (an old pack): the key is refused once, the game's leaves pulse instead, on their period.
    {
        au::Keeper k;
        std::uint64_t now = 1000;
        auto op = k.Step(now, kGuard, kBody, false);
        REQUIRE(op);
        CHECK(op->Key() == "Coop_Power_GuardHands");
        CHECK(Chain(k, op, {false, false}) == std::vector<Type>{Type::find, Type::search});
        std::vector<std::string_view> emitted;
        for (int round = 0; round < 30; ++round, now += au::kCheckMs) {  // 15 s
            while (auto next = k.Step(now, kGuard, kBody, false)) {
                CHECK(next->Key() != "Coop_Power_GuardHands");  // (asked once per body)
                const auto made = Chain(k, next, {false, true, true});  // (a one-shot: ended by the next check)
                if (made.back() == Type::emit) {
                    emitted.push_back(next->Key());
                }
            }
        }
        CHECK(std::count(emitted.begin(), emitted.end(), "NayruTrigger_01_L") == 3);  // (0, 6, 12 s)
        CHECK(std::count(emitted.begin(), emitted.end(), "NayruTrigger_01_R") == 3);
        const auto lines = k.TakeLines();
        CHECK(std::count(lines.begin(), lines.end(), "aura guard Coop_Power_GuardHands: not in this body's user") == 1);
    }
}

TEST_CASE("upgrade aura keeper: a dropped call is asked again, no body -> no call") {
    au::Keeper k;
    std::uint64_t now = 1000;
    CHECK_FALSE(k.Step(now, kPower, 0, false));
    auto op = k.Step(now, kPower, kBody, false);
    REQUIRE(op);
    CHECK_FALSE(k.Step(now, kPower, kBody, false));  // (one call at a time)
    k.Dropped();
    auto again = k.Step(now, kPower, kBody, false);
    REQUIRE(again);
    CHECK(again->type == Type::find);
}

// fix-trial-effects-show-0152 E1: a "lasting" key whose set ends at once (the heal glow, ~1.5 s) was started again at
// every 500 ms check (34-41 restarts a minute in the owner's log). Three quick ends in a row: said once, then pulsed.
TEST_CASE("upgrade aura keeper: a lasting leaf that ends at once is said once and pulsed, not restarted forever") {
    au::Keeper k;
    const au::Kinds life = au::Bit(au::Kind::life);
    std::uint64_t now = 1000;
    int emits = 0;
    for (int round = 0; round < 40; ++round, now += au::kCheckMs) {  // 20 s
        while (auto op = k.Step(now, life, kBody, false)) {
            CHECK(op->Key() == "Coop_Aura_Life");  // (the pack key is in: never the fallback)
            const auto made = Chain(k, op, {false, true, true});  // (ended by every check)
            emits += made.back() == Type::emit ? 1 : 0;
        }
    }
    CHECK(emits == 6);  // 1.0, 1.5, 2.0, 2.5 s (the third quick end), then every 8 s: 10.5, 18.5 s
    const auto lines = k.TakeLines();
    CHECK(std::count(lines.begin(), lines.end(),
                     "aura life Coop_Aura_Life: ends at once (restarted 3 times within 2500 ms of a start): pulsed "
                     "every 8 s") == 1);
    // A lasting leaf ended once by the game after it played a while (a cutscene) is started again at the next check.
    au::Keeper k2;
    now = 1000;
    Chain(k2, k2.Step(now, kPower, kBody, false), {false, true, true});
    for (int i = 0; i < 6; ++i) {
        now += au::kCheckMs;
        Chain(k2, k2.Step(now, kPower, kBody, false), {true});
    }
    for (int i = 0; i < 4; ++i) {  // (ended 3 s after its start, then again and again: each a slow end)
        now += 3 * au::kQuickMs;
        auto op = k2.Step(now, kPower, kBody, false);
        REQUIRE(op);
        CHECK(Chain(k2, op, {false, true, true}).back() == Type::emit);
    }
    const auto lines2 = k2.TakeLines();
    CHECK(std::none_of(lines2.begin(), lines2.end(), [](const std::string& l) { return l.find("ends at once") != std::string::npos; }));
}
