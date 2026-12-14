// Trial of Courage P3: the grants that are not weapons (lichii/hook/coop_rogue_grants.h; design-rogue-levelup 4.5).
// A fake game flag store (every item flag of coop/host game_items, as a save has them) and a fake LinkLife.
#include <doctest/doctest.h>

#include <map>
#include <optional>
#include <set>
#include <string>

#include "coop/host/game_items.hpp"
#include "coop_cheat_give.h"
#include "coop_rogue_grants.h"
#include "coop_rogue_level.h"

namespace {

namespace gr = CoopRogueGrants;
namespace lv = CoopRogueLevel;
using coop::host::FlagKey;
using coop::protocol::FlagEntry;
using coop::protocol::FlagKind;

class FakeFlags final : public coop::host::FlagStore {
public:
    std::map<std::uint32_t, FlagEntry> flags;
    FakeFlags() {   // a save: every item flag and every granted flag, at 0; 3 hearts, full
        for (const auto& f : coop::host::item_flags()) flags[f.hash] = FlagEntry(FlagKey(f.hash, 0), f.kind, 0);
        for (const auto& g : coop::host::all_item_grants()) flags[g.hash] = FlagEntry(FlagKey(g.hash, 0), g.kind, 0);
        set("PlayerStatus.MaxLife", 12);
        set("PlayerStatus.Life", 12);
    }
    void set(std::string_view name, std::int32_t v) {
        flags.at(coop::host::flag_hash(name)).value = static_cast<std::uint32_t>(v);
    }
    std::int32_t at(std::string_view name) const {
        return static_cast<std::int32_t>(flags.at(coop::host::flag_hash(name)).value);
    }
    std::int32_t at_hash(std::uint32_t h) const { return static_cast<std::int32_t>(flags.at(h).value); }
    std::optional<FlagEntry> read(FlagKey key) override {
        const auto it = flags.find(key.hash);
        if (it == flags.end()) return std::nullopt;
        return it->second;
    }
    bool write(const FlagEntry& e) override {
        const auto it = flags.find(e.key.hash);
        if (it == flags.end() || it->second.kind != e.kind) return false;
        it->second.value = e.value;
        return true;
    }
};

// Our Link's Life component and magic record.
class FakeLink final : public CoopCheatGive::LinkLife {
public:
    std::optional<std::int32_t> life, max, mp;
    bool set_life(std::int32_t q) override { life = q; return true; }
    bool set_max(std::int32_t q) override { max = q; return true; }
    bool set_mp(std::int32_t v) override { mp = v; return true; }
};

struct Game {
    FakeFlags flags;
    FakeLink link;
    CoopCheatGive::LinkBackedFlags store{flags, &link};
    gr::Result give(std::uint8_t id, int level) { return gr::Apply(store, id, level); }
};

constexpr std::uint8_t kGrantRows[] = {lv::kGrantHeart,      lv::kGrantMagic,        lv::kGrantDefence,
                                       lv::kGrantBow,        lv::kGrantSlingshot,    lv::kGrantBombs,
                                       lv::kGrantDekuShield, lv::kGrantHylianShield, lv::kGrantMirrorShield};

std::uint32_t CapHash(std::string_view member) {
    const std::string want = "0xf80f8077." + std::string(member);
    for (const auto& g : coop::host::all_item_grants()) {
        if (g.name == want) return g.hash;
    }
    return 0;
}

}  // namespace

TEST_CASE("rogue grants: every row's flags are item flags of game_items, at every level up to its max") {
    for (const std::uint8_t id : kGrantRows) {
        const lv::Row* r = lv::Find(id);
        REQUIRE(r != nullptr);
        CHECK(r->kind == lv::Kind::grant);
        CHECK_FALSE(r->filler);
        CHECK(r->cap == r->max_level);
        for (int level = 1; level <= r->max_level; ++level) {
            const auto names = gr::FlagsOf(id, level);
            CHECK_FALSE(names.empty());
            for (const auto n : names) CHECK_MESSAGE(CoopCheatGive::IsItemFlag(n), std::string(n));
        }
    }
    // The ammo refill's flags too (count, got, capacity).
    for (const char* n : {"PouchData.Item_Arrow_Normal.StockNum", "IsGet.Item_Arrow_Normal",
                          "PouchData.Item_DekuSeed.StockNum", "IsGet.Item_DekuSeed", "PouchData.Item_Bomb.StockNum",
                          "IsGet.Item_Bomb", "PouchData.Item_DekuNut.StockNum", "IsGet.Item_DekuNut",
                          "PouchData.Item_DekuStick.StockNum", "IsGet.Item_DekuStick"}) {
        CHECK_MESSAGE(CoopCheatGive::IsItemFlag(n), n);
    }
    for (const char* m : {"Arrow", "DekuSeed", "Bomb", "DekuNut", "DekuStick"}) CHECK(CapHash(m) != 0);
}

TEST_CASE("rogue grants: ages and caps of the rows (design 4.5)") {
    CHECK(lv::Find(lv::kGrantHeart)->max_level == 17);
    CHECK(lv::Find(lv::kGrantMagic)->max_level == 2);
    CHECK(lv::Find(lv::kGrantBow)->ages == lv::kAgeAdult);
    CHECK(lv::Find(lv::kGrantSlingshot)->ages == lv::kAgeChild);
    CHECK(lv::Find(lv::kGrantDekuShield)->ages == lv::kAgeChild);
    CHECK(lv::Find(lv::kGrantHylianShield)->ages == lv::kAgesBoth);
    CHECK(lv::Find(lv::kGrantMirrorShield)->ages == lv::kAgeAdult);
    lv::Me child;
    child.age = lv::kAgeChild;
    lv::Me adult;
    adult.age = lv::kAgeAdult;
    const auto table = lv::Table();
    CHECK(lv::Weight(*lv::Find(lv::kGrantBow), child, table) == 0);
    CHECK(lv::Weight(*lv::Find(lv::kGrantBow), adult, table) == 10);
    CHECK(lv::Weight(*lv::Find(lv::kGrantSlingshot), adult, table) == 0);
    CHECK(lv::Weight(*lv::Find(lv::kGrantMirrorShield), child, table) == 0);
    adult.owned = {{lv::kGrantBow, 3}};
    CHECK(lv::Weight(*lv::Find(lv::kGrantBow), adult, table) == 0);   // (at its cap)
    adult.owned = {{lv::kGrantBow, 1}};
    adult.hearts_low = true;
    CHECK(lv::Weight(*lv::Find(lv::kGrantBow), adult, table) == 40);  // (owned x2, hearts low x2)
}

TEST_CASE("rogue grants: Heart Container: one more heart into our Link's component, then full") {
    Game g;
    g.flags.set("PlayerStatus.Life", 5);
    const auto r = g.give(lv::kGrantHeart, 1);
    CHECK(r.ok);
    CHECK(r.changed);
    CHECK(g.flags.at("PlayerStatus.MaxLife") == 16);
    CHECK(g.flags.at("PlayerStatus.Life") == 16);
    CHECK(g.link.max == 16);
    CHECK(g.link.life == 16);
    // At the game's most hearts: no more, held at its cap (never offered again).
    g.flags.set("PlayerStatus.MaxLife", coop::host::kMostMaxLife);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantHeart) == 17);
    g.give(lv::kGrantHeart, 2);
    CHECK(g.flags.at("PlayerStatus.MaxLife") == coop::host::kMostMaxLife);
}

TEST_CASE("rogue grants: no Link in play: a heart writes nothing (the queue tries again)") {
    FakeFlags flags;
    CoopCheatGive::LinkBackedFlags store(flags, nullptr);
    const auto r = gr::Apply(store, lv::kGrantHeart, 1);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.changed);
    CHECK(flags.at("PlayerStatus.MaxLife") == 12);
}

TEST_CASE("rogue grants: Great Fairy's magic and defence") {
    Game g;
    CHECK(g.give(lv::kGrantMagic, 1).ok);
    CHECK(g.flags.at("PlayerStatus.MPMax") == 240);
    CHECK(g.flags.at("PlayerStatus.MP") == 240);
    CHECK(g.link.mp == 240);
    CHECK(g.flags.at("IsGet.Item_FairyBless_MP") == 1);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantMagic) == 1);
    CHECK(g.give(lv::kGrantMagic, 2).ok);
    CHECK(g.flags.at("PlayerStatus.MPMax") == 480);
    CHECK(g.link.mp == 480);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantMagic) == 2);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantDefence) == 0);
    CHECK(g.give(lv::kGrantDefence, 1).ok);
    CHECK(g.flags.at("PouchData.Item_FairyBless_DefenseDouble.StockNum") == 1);
    CHECK(g.flags.at("PlayerStatus.IsDefenseUP") == 1);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantDefence) == 1);
}

TEST_CASE("rogue grants: Bow with 30 arrows, then the quivers fill, Slingshot and bullet bags, Bomb Bag") {
    Game g;
    CHECK(g.give(lv::kGrantBow, 1).ok);
    CHECK(g.flags.at("PouchData.Weapon_Range_Bow.StockNum") == 1);
    CHECK(g.flags.at("IsGet.Weapon_Range_Bow") == 1);
    CHECK(g.flags.at("PouchData.Item_Arrow_Normal.StockNum") == 30);
    CHECK(g.flags.at_hash(CapHash("Arrow")) == 30);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantBow) == 1);
    g.flags.set("PouchData.Item_Arrow_Normal.StockNum", 3);
    CHECK(g.give(lv::kGrantBow, 2).ok);
    CHECK(g.flags.at("PouchData.Item_Arrow_Normal.StockNum") == 40);
    CHECK(g.flags.at_hash(CapHash("Arrow")) == 40);
    CHECK(g.give(lv::kGrantBow, 3).ok);
    CHECK(g.flags.at_hash(CapHash("Arrow")) == 50);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantBow) == 3);

    CHECK(g.give(lv::kGrantSlingshot, 1).ok);
    CHECK(g.flags.at("IsGet.Weapon_Range_SlingShot") == 1);
    CHECK(g.flags.at("PouchData.Item_DekuSeed.StockNum") == 30);
    CHECK(g.give(lv::kGrantSlingshot, 2).ok);
    CHECK(g.flags.at_hash(CapHash("DekuSeed")) == 40);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantSlingshot) == 2);

    CHECK(g.give(lv::kGrantBombs, 1).ok);
    CHECK(g.flags.at("PouchData.Item_Bomb.StockNum") == 20);
    CHECK(g.give(lv::kGrantBombs, 2).ok);
    CHECK(g.flags.at("PouchData.Item_Bomb.StockNum") == 30);
    CHECK(g.give(lv::kGrantBombs, 3).ok);
    CHECK(g.flags.at_hash(CapHash("Bomb")) == 40);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantBombs) == 3);
    CHECK_FALSE(g.give(lv::kGrantBombs, 4).ok);   // (no such level)
}

TEST_CASE("rogue grants: shields, one the kit gave counts as held") {
    Game g;
    for (const std::uint8_t id : {lv::kGrantDekuShield, lv::kGrantHylianShield, lv::kGrantMirrorShield}) {
        CHECK(gr::HeldLevel(g.flags, id) == 0);
        CHECK(g.give(id, 1).ok);
        CHECK(gr::HeldLevel(g.flags, id) == 1);
    }
    CHECK(g.flags.at("IsGet.Weapon_Shield_Mirror") == 1);
}

TEST_CASE("rogue grants: the fillers refill hearts, magic and every owned ammo to its capacity") {
    Game g;
    g.flags.set("PlayerStatus.Life", 3);
    CHECK(g.give(lv::kFillerHeart, 1).ok);
    CHECK(g.flags.at("PlayerStatus.Life") == 12);
    CHECK(g.link.life == 12);
    // No meter: nothing to fill, done.
    auto r = g.give(lv::kFillerMagic, 1);
    CHECK(r.ok);
    CHECK_FALSE(r.changed);
    g.give(lv::kGrantMagic, 1);
    g.flags.set("PlayerStatus.MP", 10);
    CHECK(g.give(lv::kFillerMagic, 1).ok);
    CHECK(g.flags.at("PlayerStatus.MP") == 240);
    // Arrows got (bow), bombs never got: only the arrows fill.
    g.give(lv::kGrantBow, 1);
    g.flags.set("PouchData.Item_Arrow_Normal.StockNum", 2);
    CHECK(g.give(lv::kFillerAmmo, 1).ok);
    CHECK(g.flags.at("PouchData.Item_Arrow_Normal.StockNum") == 30);
    CHECK(g.flags.at("PouchData.Item_Bomb.StockNum") == 0);
}

TEST_CASE("rogue grants: hearts low at or below half") {
    FakeFlags f;
    CHECK_FALSE(gr::HeartsLow(f));
    f.set("PlayerStatus.Life", 6);
    CHECK(gr::HeartsLow(f));
    f.set("PlayerStatus.Life", 7);
    CHECK_FALSE(gr::HeartsLow(f));
}

TEST_CASE("rogue grants: the queue gives on the frame, waits for a Link, drops everything when the run ends") {
    gr::SetOn(false);
    gr::Queue(lv::kGrantHeart, 1);   // (off: dropped)
    FakeFlags flags;
    FakeLink link;
    CHECK(gr::Frame(flags, &link).empty());
    CHECK_FALSE(gr::Wanted());

    gr::SetOn(true);
    CHECK(gr::Wanted());
    gr::Queue(lv::kGrantHeart, 1);
    auto lines = gr::Frame(flags, nullptr);   // (no Link: nothing written, kept)
    CHECK(lines.empty());
    CHECK(flags.at("PlayerStatus.MaxLife") == 12);
    lines = gr::Frame(flags, &link);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].rfind("rogue: grant Heart Container lv 1: PlayerStatus.MaxLife 12 -> 16", 0) == 0);
    CHECK(flags.at("PlayerStatus.MaxLife") == 16);
    CHECK(gr::Frame(flags, &link).empty());   // (given once)

    // The held view: the kit's shield, my hearts.
    flags.set("PouchData.Weapon_Shield_Hylian.StockNum", 1);
    gr::SetOn(false);
    gr::SetOn(true);
    gr::Frame(flags, &link);
    const auto held = gr::Snapshot();
    CHECK(held.known);
    CHECK_FALSE(held.hearts_low);
    REQUIRE(held.levels.size() == 1);
    CHECK(held.levels[0] == std::pair<std::uint8_t, int>{lv::kGrantHylianShield, 1});

    // A gift that never finds a Link: given up after kTries frames, one line.
    gr::Queue(lv::kGrantHeart, 2);
    std::size_t said = 0;
    for (int i = 0; i < gr::kTries; ++i) said += gr::Frame(flags, nullptr).size();
    CHECK(said == 1);
    gr::SetOn(false);
    CHECK(gr::Snapshot().levels.empty());
}

TEST_CASE("rogue grants: the roll and the pick see what my inventory holds") {
    lv::Picks p;
    const std::pair<std::uint8_t, int> held[] = {{lv::kGrantHylianShield, 1}, {lv::kGrantBow, 2}};
    const lv::Me me = lv::MeOf(p, lv::kAgeAdult, false, held);
    CHECK(me.Owned(lv::kGrantHylianShield) == 1);
    CHECK(lv::Weight(*lv::Find(lv::kGrantHylianShield), me, lv::Table()) == 0);   // (the kit's shield: not offered)
    CHECK(lv::Weight(*lv::Find(lv::kGrantBow), me, lv::Table()) == 20);           // (an upgrade: x2)
    for (std::uint64_t seed = 0; seed < 200; ++seed) {
        for (const auto& o : lv::Roll(seed, 1, 2, 0, me, lv::Table())) CHECK(o.id != lv::kGrantHylianShield);
    }
    CHECK(lv::Take(p, lv::kGrantBow, 2) == 3);   // (one above what the inventory has)
    CHECK(p.Level(lv::kGrantBow) == 3);
    CHECK(lv::Take(p, lv::kGrantBow, 0) == 3);   // (at its max)
    CHECK(lv::Take(p, lv::kGrantHeart, 0) == 1);
    CHECK(lv::Take(p, lv::kGrantHeart, 0) == 2);
}
