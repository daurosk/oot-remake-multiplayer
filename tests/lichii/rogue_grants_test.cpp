// Trial of Courage P3: the grants that are not weapons (lichii/hook/coop_rogue_grants.h; design-rogue-levelup 4.5).
// A fake game flag store (every item flag of coop/host game_items, as a save has them) and a fake LinkLife.
#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop/host/game_items.hpp"
#include "coop_cheat_give.h"
#include "coop_rogue_arsenal.h"
#include "coop_rogue_grants.h"
#include "coop_rogue_level.h"

namespace {

namespace gr = CoopRogueGrants;
namespace lv = CoopRogueLevel;
using coop::host::FlagKey;
using coop::protocol::FlagEntry;
using coop::protocol::FlagKind;

// rca-fairy-grant-not-readable-0144: the game's store (coop/host GameFlagStore::read/write) answers Bool, Int and a
// shared UInt item only; a per-player uint32 item flag (a bottle's contents: a game Enum) it neither reads nor writes.
// The fake refuses the same, so it can never do more than the game. The bottles' contents live in the fake Enum table
// (enums, the game's GameFlags get_enum / set_enum).
bool GameStoreRefuses(std::uint32_t hash, FlagKind kind) {
    return kind == FlagKind::uint32 && !coop::host::is_shared_uint_item(hash);
}

class FakeFlags final : public coop::host::FlagStore {
public:
    std::map<std::uint32_t, FlagEntry> flags;
    std::map<std::uint32_t, std::uint32_t> enums;   // the game's Enum table: the bottles' contents
    bool fail_next_set = false;                       // the next set_enum fails (once)
    std::set<std::uint32_t> refuse_writes;            // writes of these hashes fail (a partial gift)
    std::vector<std::uint32_t> writes;                // every write that landed, in order (store and Enum)
    FakeFlags() {   // a save: every item flag and every granted flag, at 0; 3 hearts, full
        for (const auto& f : coop::host::item_flags()) flags[f.hash] = FlagEntry(FlagKey(f.hash, 0), f.kind, 0);
        for (const auto& g : coop::host::all_item_grants()) flags[g.hash] = FlagEntry(FlagKey(g.hash, 0), g.kind, 0);
        for (const auto& b : coop::host::letters::kBottles) enums[b.item] = coop::host::letters::kEmpty;
        set("PlayerStatus.MaxLife", 12);
        set("PlayerStatus.Life", 12);
    }
    std::optional<std::uint32_t> get_enum(std::uint32_t h) const {
        const auto it = enums.find(h);
        if (it == enums.end()) return std::nullopt;
        return it->second;
    }
    bool set_enum(std::uint32_t h, std::uint32_t v) {
        if (fail_next_set) {
            fail_next_set = false;
            return false;
        }
        const auto it = enums.find(h);
        if (it == enums.end()) return false;
        it->second = v;
        writes.push_back(h);
        return true;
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
        if (it == flags.end() || GameStoreRefuses(key.hash, it->second.kind)) return std::nullopt;
        return it->second;
    }
    bool write(const FlagEntry& e) override {
        const auto it = flags.find(e.key.hash);
        if (it == flags.end() || it->second.kind != e.kind || GameStoreRefuses(e.key.hash, e.kind)) return false;
        if (refuse_writes.count(e.key.hash) != 0) return false;
        it->second.value = e.value;
        writes.push_back(e.key.hash);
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

// The present frame's store: the game's flags, the bottles' contents through the game's Enum port (coop_hook
// RogueGrantsFrame), Life / MaxLife / MP through our Link (Frame's LinkBackedFlags).
struct EnumGame {
    FakeFlags& flags;
    gr::EnumBackedFlags store{flags, [this](std::uint32_t h) { return flags.get_enum(h); },
                              [this](std::uint32_t h, std::uint32_t v) { return flags.set_enum(h, v); }};
    explicit EnumGame(FakeFlags& f) : flags(f) {}
};

struct Game {
    FakeFlags flags;
    FakeLink link;
    EnumGame enums{flags};
    gr::EnumBackedFlags& game = enums.store;
    CoopCheatGive::LinkBackedFlags store{game, &link};
    gr::Result give(std::uint8_t id, int level) { return gr::Apply(store, id, level); }
};

constexpr std::uint8_t kGrantRows[] = {lv::kGrantHeart,      lv::kGrantMagic,        lv::kGrantDefence,
                                       lv::kGrantBow,        lv::kGrantSlingshot,    lv::kGrantBombs,
                                       lv::kGrantDekuShield, lv::kGrantHylianShield, lv::kGrantMirrorShield,
                                       lv::kGrantBiggoron,   lv::kGrantHammer,       lv::kGrantSticks,
                                       lv::kGrantBoomerang};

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
    // P2c: the Ice Arrow gift of the arsenal row ice_arrow (a gift id, no row of the roll's table).
    CHECK(lv::Find(lv::kGrantIceArrow) == nullptr);
    REQUIRE(gr::FlagsOf(lv::kGrantIceArrow, 1).size() == 1);
    for (const auto n : gr::FlagsOf(lv::kGrantIceArrow, 1)) CHECK_MESSAGE(CoopCheatGive::IsItemFlag(n), std::string(n));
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
    EnumGame game(flags);   // (the present frame's store, coop_hook RogueGrantsFrame)
    CHECK(gr::Frame(game.store, &link).empty());
    CHECK_FALSE(gr::Wanted());

    gr::SetOn(true);
    CHECK(gr::Wanted());
    gr::Queue(lv::kGrantHeart, 1);
    auto lines = gr::Frame(game.store, nullptr);   // (no Link: nothing written, kept)
    CHECK(lines.empty());
    CHECK(flags.at("PlayerStatus.MaxLife") == 12);
    lines = gr::Frame(game.store, &link);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].rfind("rogue: grant Heart Container lv 1: PlayerStatus.MaxLife 12 -> 16", 0) == 0);
    CHECK(flags.at("PlayerStatus.MaxLife") == 16);
    CHECK(gr::Frame(game.store, &link).empty());   // (given once)

    // The held view: the kit's shield, my hearts.
    flags.set("PouchData.Weapon_Shield_Hylian.StockNum", 1);
    gr::SetOn(false);
    gr::SetOn(true);
    gr::Frame(game.store, &link);
    const auto held = gr::Snapshot();
    CHECK(held.known);
    CHECK_FALSE(held.hearts_low);
    REQUIRE(held.levels.size() == 1);
    CHECK(held.levels[0] == std::pair<std::uint8_t, int>{lv::kGrantHylianShield, 1});

    // A gift that never finds a Link: given up after kTries frames, one line.
    gr::Queue(lv::kGrantHeart, 2);
    std::size_t said = 0;
    for (int i = 0; i < gr::kTries; ++i) said += gr::Frame(game.store, nullptr).size();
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

TEST_CASE("rogue grants W1b: the arms, held once given, the sticks come full and stay held when used up") {
    using I = CoopRogueArsenal::Item;
    const auto has = [](std::uint32_t items, I i) { return ((items >> static_cast<int>(i)) & 1u) != 0; };
    Game g;
    CHECK(gr::ItemsHeld(g.flags) == 0);
    struct Arm {
        std::uint8_t id;
        const char* item;
        I opens;
    };
    for (const Arm& a : {Arm{lv::kGrantBiggoron, "Weapon_Sword_Biggoron", I::great_sword},
                         Arm{lv::kGrantHammer, "Item_Hammer", I::hammer},
                         Arm{lv::kGrantSticks, "Item_DekuStick", I::stick},
                         Arm{lv::kGrantBoomerang, "Item_Boomerang", I::boomerang}}) {
        CAPTURE(a.item);
        CHECK(gr::HeldLevel(g.flags, a.id) == 0);
        CHECK_FALSE(has(gr::ItemsHeld(g.flags), a.opens));
        CHECK(g.give(a.id, 1).ok);
        CHECK(g.flags.at("IsGet." + std::string(a.item)) == 1);
        CHECK(g.flags.at("PouchData." + std::string(a.item) + ".StockNum") == (a.id == lv::kGrantSticks ? 10 : 1));
        CHECK(gr::HeldLevel(g.flags, a.id) == 1);
        CHECK(has(gr::ItemsHeld(g.flags), a.opens));
        CHECK_FALSE(g.give(a.id, 2).changed);   // (one only)
    }
    CHECK(g.flags.at_hash(CapHash("DekuStick")) == 10);
    CHECK(has(gr::ItemsHeld(g.flags), I::sword));   // (Biggoron's Sword is a sword too)
    CHECK_FALSE(has(gr::ItemsHeld(g.flags), I::master_sword));
    CHECK_FALSE(has(gr::ItemsHeld(g.flags), I::kokiri_sword));
    CHECK_FALSE(has(gr::ItemsHeld(g.flags), I::effect));
    g.flags.set("PouchData.Item_DekuStick.StockNum", 0);
    CHECK(gr::HeldLevel(g.flags, lv::kGrantSticks) == 1);
    CHECK_FALSE(has(gr::ItemsHeld(g.flags), I::stick));   // (its upgrades wait until I hold one again)
    CHECK(g.give(lv::kFillerAmmo, 1).ok);
    CHECK(g.flags.at("PouchData.Item_DekuStick.StockNum") == 10);
}

// design-rogue-core-p2-rows-0145 phase A: the Bottled Fairy.
namespace {
// The run kit's bottles: none owned, every BottleItem Empty (coop_rogue_kit NotOwned).
void KitBottles(FakeFlags& f) {
    for (const auto& b : coop::host::letters::kBottles) {
        f.flags.at(b.valid).value = 0;
        f.enums.at(b.item) = coop::host::letters::kEmpty;
    }
}
bool GameSeesFairy(FakeFlags& f) {   // (the hook's own read for down but not out, coop_hook NoteBottledFairy)
    return coop::host::bottled_fairy([&](std::uint32_t h) -> std::optional<bool> { return f.at_hash(h) != 0; },
                                     [&](std::uint32_t h) { return f.get_enum(h); });
}
}  // namespace

TEST_CASE("rogue grants P2 A: the Bottled Fairy row: both ages, one held at a time, weight as Heart Container") {
    const lv::Row* r = lv::Find(lv::kGrantFairy);
    REQUIRE(r != nullptr);
    CHECK(r->kind == lv::Kind::grant);
    CHECK(r->name == "Bottled Fairy");
    CHECK(r->ages == lv::kAgesBoth);
    CHECK(r->max_level == 1);
    CHECK(r->cap == 1);
    CHECK(r->held_only);
    CHECK_FALSE(r->filler);
    CHECK(r->base_weight == lv::Find(lv::kGrantHeart)->base_weight);
    CHECK(gr::FlagsOf(lv::kGrantFairy, 1).empty());   // (its writes go by the bottles it finds)
    for (const std::uint8_t age : {lv::kAgeChild, lv::kAgeAdult}) {
        lv::Me me;
        me.age = age;
        CHECK(lv::Weight(*r, me, lv::Table()) == 10);
    }
}

TEST_CASE("rogue grants P2 A: Bottled Fairy: the first slot becomes a bottle with a fairy, the game's revive sees it") {
    Game g;
    KitBottles(g.flags);
    const auto& a = coop::host::letters::kBottles[0];
    CHECK(gr::HeldLevel(g.game, lv::kGrantFairy) == 0);
    CHECK_FALSE(GameSeesFairy(g.flags));
    const gr::Result r = g.give(lv::kGrantFairy, 1);
    CHECK(r.ok);
    CHECK(r.changed);
    CHECK(g.flags.at("PouchData.BottleA.StockNum") == 1);
    CHECK(g.flags.at_hash(a.valid) == 1);
    CHECK(g.flags.enums.at(a.item) == coop::host::kBottledFairy);
    for (std::size_t i = 1; i < coop::host::letters::kBottles.size(); ++i) {   // (one bottle only)
        CHECK(g.flags.at_hash(coop::host::letters::kBottles[i].valid) == 0);
    }
    CHECK(gr::HeldLevel(g.game, lv::kGrantFairy) == 1);
    CHECK(GameSeesFairy(g.flags));
    const gr::Result again = g.give(lv::kGrantFairy, 1);   // (one held: nothing more)
    CHECK(again.ok);
    CHECK_FALSE(again.changed);
    // The game's death used it: the bottle stays, empty; the next fairy goes into it, no new bottle.
    g.flags.enums.at(a.item) = coop::host::letters::kEmpty;
    CHECK(gr::HeldLevel(g.game, lv::kGrantFairy) == 0);
    CHECK_FALSE(GameSeesFairy(g.flags));
    CHECK(g.give(lv::kGrantFairy, 1).changed);
    CHECK(g.flags.enums.at(a.item) == coop::host::kBottledFairy);
    CHECK(g.flags.at_hash(coop::host::letters::kBottles[1].valid) == 0);
}

TEST_CASE("rogue grants P2 A: Bottled Fairy never touches a bottle holding something else") {
    namespace lt = coop::host::letters;
    Game g;
    KitBottles(g.flags);
    g.flags.flags.at(lt::kBottles[0].valid).value = 1;
    g.flags.enums.at(lt::kBottles[0].item) = lt::kLetter;   // (Ruto's Letter)
    g.flags.flags.at(lt::kBottles[2].valid).value = 1;            // (an owned empty bottle, after a slot not owned)
    CHECK(g.give(lv::kGrantFairy, 1).ok);
    CHECK(g.flags.enums.at(lt::kBottles[0].item) == lt::kLetter);
    CHECK(g.flags.at_hash(lt::kBottles[1].valid) == 0);   // (an owned empty bottle first, no new one)
    CHECK(g.flags.enums.at(lt::kBottles[2].item) == coop::host::kBottledFairy);
    // Every slot owned and full: not given, nothing written.
    Game full;
    for (const auto& b : lt::kBottles) {
        full.flags.flags.at(b.valid).value = 1;
        full.flags.enums.at(b.item) = lt::kLetter;
    }
    const gr::Result r = full.give(lv::kGrantFairy, 1);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.changed);
    for (const auto& b : lt::kBottles) CHECK(full.flags.enums.at(b.item) == lt::kLetter);
}

TEST_CASE("rogue grants P2 A: Bottled Fairy is offered only while no bottle holds one, again after the game used it") {
    lv::Picks p;
    CHECK(lv::Take(p, lv::kGrantFairy, 0) == 1);   // (taken once)
    const lv::Row& row = *lv::Find(lv::kGrantFairy);
    const std::pair<std::uint8_t, int> holds[] = {{lv::kGrantFairy, 1}};
    const lv::Me with = lv::MeOf(p, lv::kAgeChild, false, holds);
    CHECK(lv::Weight(row, with, lv::Table()) == 0);   // (a fairy in my bottle: not offered twice)
    for (std::uint64_t seed = 0; seed < 200; ++seed) {
        for (const auto& o : lv::Roll(seed, 1, 2, 0, with, lv::Table())) CHECK(o.id != lv::kGrantFairy);
    }
    const lv::Me used = lv::MeOf(p, lv::kAgeChild, false, {});   // (its BottleItem back to Empty)
    CHECK(used.Owned(lv::kGrantFairy) == 0);   // (my take does not count: what I hold does)
    CHECK(lv::Weight(row, used, lv::Table()) == 10);
    bool offered = false;
    for (std::uint64_t seed = 0; seed < 200 && !offered; ++seed) {
        for (const auto& o : lv::Roll(seed, 1, 2, 0, used, lv::Table())) offered = offered || o.id == lv::kGrantFairy;
    }
    CHECK(offered);
    CHECK(lv::Take(p, lv::kGrantFairy, 0) == 1);   // (taken again: still level 1)
    CHECK(p.Level(lv::kGrantFairy) == 1);
    lv::Picks full;   // (my picks hold kMaxPickRows rows, the fairy's among them: it is still offered once used)
    full.rows.emplace_back(lv::kGrantFairy, 1);
    for (std::uint8_t id = 1; full.rows.size() < lv::kMaxPickRows; ++id) full.rows.emplace_back(id, 1);
    const lv::Me at_cap = lv::MeOf(full, lv::kAgeChild, false, {});
    REQUIRE(at_cap.rows_full);
    CHECK(lv::Weight(row, at_cap, lv::Table()) == 10);
}

TEST_CASE("rogue grants P2 A: the queue gives the fairy on the frame and the held view sees it") {
    gr::SetOn(false);
    gr::SetOn(true);
    FakeFlags flags;
    KitBottles(flags);
    EnumGame game(flags);
    FakeLink link;
    gr::Queue(lv::kGrantFairy, 1);
    const auto lines = gr::Frame(game.store, &link);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].rfind("rogue: grant Bottled Fairy lv 1: ", 0) == 0);
    const auto held = gr::Snapshot();
    CHECK(std::find(held.levels.begin(), held.levels.end(), std::pair<std::uint8_t, int>{lv::kGrantFairy, 1}) !=
          held.levels.end());
    gr::SetOn(false);
}

// rca-fairy-grant-not-readable-0144: the game's store does not hold a bottle's contents; the grants go through the Enum
// port, offer and grant use one room test, a part gift is asked again.
namespace {
bool Offered(const lv::Me& me) {
    for (std::uint64_t seed = 0; seed < 200; ++seed) {
        for (const auto& o : lv::Roll(seed, 1, 2, 0, me, lv::Table())) {
            if (o.id == lv::kGrantFairy) return true;
        }
    }
    return false;
}
// The roll's view of me after one present frame on `store` (the held view the module reads).
lv::Me MeAfterFrame(coop::host::FlagStore& store, FakeLink& link) {
    gr::SetOn(false);
    gr::SetOn(true);
    gr::Frame(store, &link);
    const auto held = gr::Snapshot();
    gr::SetOn(false);
    lv::Picks p;
    return lv::MeOf(p, lv::kAgeChild, false, held.levels);
}
}  // namespace

TEST_CASE("rogue grants: the game's store does not read a bottle's contents: the fairy goes through the Enum port") {
    namespace lt = coop::host::letters;
    Game g;
    KitBottles(g.flags);
    CHECK_FALSE(g.flags.read(FlagKey(lt::kBottles[0].item, 0)).has_value());   // (as GameFlagStore)
    CHECK_FALSE(g.flags.write(FlagEntry(FlagKey(lt::kBottles[0].item, 0), FlagKind::uint32, coop::host::kBottledFairy)));
    // Through the game's store alone: not readable, nothing written.
    CoopCheatGive::LinkBackedFlags plain(g.flags, &g.link);
    const gr::Result no = gr::Apply(plain, lv::kGrantFairy, 1);
    CHECK_FALSE(no.ok);
    CHECK(no.text.find("BottleA: not readable") != std::string::npos);
    CHECK(g.flags.writes.empty());
    // Through the Enum port: given.
    const auto r = g.give(lv::kGrantFairy, 1);
    CHECK(r.ok);
    CHECK(g.flags.enums.at(lt::kBottles[0].item) == coop::host::kBottledFairy);
    CHECK(g.flags.at_hash(lt::kBottles[0].valid) == 1);
    CHECK(g.flags.at("PouchData.BottleA.StockNum") == 1);
    // The write order: the contents first, then the slot unit, IsValid last.
    REQUIRE(g.flags.writes.size() >= 3);
    CHECK(g.flags.writes.front() == lt::kBottles[0].item);
    CHECK(g.flags.writes.back() == lt::kBottles[0].valid);
    CHECK(GameSeesFairy(g.flags));
    CHECK(gr::HeldLevel(g.game, lv::kGrantFairy) == 1);
    // The held view the roll reads: no Bottled Fairy card while it is held.
    CHECK_FALSE(Offered(MeAfterFrame(g.game, g.link)));
    // Kit bottles, nothing held: offered.
    Game fresh;
    KitBottles(fresh.flags);
    CHECK(Offered(MeAfterFrame(fresh.game, fresh.link)));
}

TEST_CASE("rogue grants: the game's store does not read a bottle's contents: five full bottles: not offered and not given") {
    namespace lt = coop::host::letters;
    Game g;
    for (const auto& b : lt::kBottles) {
        g.flags.flags.at(b.valid).value = 1;
        g.flags.enums.at(b.item) = lt::kLetter;
    }
    CHECK(gr::HeldLevel(g.game, lv::kGrantFairy) == 1);
    CHECK_FALSE(Offered(MeAfterFrame(g.game, g.link)));   // (200 seeds)
    g.flags.writes.clear();
    const auto r = g.give(lv::kGrantFairy, 1);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.changed);
    CHECK(g.flags.writes.empty());
    for (const auto& b : lt::kBottles) CHECK(g.flags.enums.at(b.item) == lt::kLetter);
}

TEST_CASE("rogue grants: the game's store does not read a bottle's contents: contents unreadable: not offered, not given, nothing written") {
    namespace lt = coop::host::letters;
    Game g;
    KitBottles(g.flags);
    g.flags.enums.erase(lt::kBottles[3].item);   // (BottleD's contents not in the Enum table now)
    CHECK(gr::HeldLevel(g.game, lv::kGrantFairy) == 1);
    CHECK_FALSE(Offered(MeAfterFrame(g.game, g.link)));
    g.flags.writes.clear();
    const auto r = g.give(lv::kGrantFairy, 1);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.changed);
    CHECK(r.text.find("BottleD: not readable") != std::string::npos);
    CHECK(g.flags.writes.empty());
    CHECK(g.flags.at("PouchData.BottleA.StockNum") == 0);
    CHECK(g.flags.at_hash(lt::kBottles[0].valid) == 0);
}

TEST_CASE("rogue grants: the game's store does not read a bottle's contents: the Enum write fails once: no bottle made, given on the next frame") {
    namespace lt = coop::host::letters;
    gr::SetOn(false);
    gr::SetOn(true);
    FakeFlags flags;
    KitBottles(flags);
    EnumGame game(flags);
    FakeLink link;
    flags.fail_next_set = true;
    gr::Queue(lv::kGrantFairy, 1);
    CHECK(gr::Frame(game.store, &link).empty());   // (not given: kept for the next frame)
    CHECK(flags.at_hash(lt::kBottles[0].valid) == 0);   // (no empty bottle made)
    CHECK(flags.at("PouchData.BottleA.StockNum") == 0);
    CHECK(flags.enums.at(lt::kBottles[0].item) == lt::kEmpty);
    const auto lines = gr::Frame(game.store, &link);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].rfind("rogue: grant Bottled Fairy lv 1: ", 0) == 0);
    CHECK(lines[0].find("PARTLY") == std::string::npos);
    CHECK(flags.enums.at(lt::kBottles[0].item) == coop::host::kBottledFairy);
    CHECK(flags.at_hash(lt::kBottles[0].valid) == 1);
    CHECK(flags.at("PouchData.BottleA.StockNum") == 1);
    CHECK(gr::Frame(game.store, &link).empty());   // (given once)
    gr::SetOn(false);
}

TEST_CASE("rogue grants: the game's store does not read a bottle's contents: Frame asks a part-given fairy again") {
    namespace lt = coop::host::letters;
    gr::SetOn(false);
    gr::SetOn(true);
    FakeFlags flags;
    KitBottles(flags);
    EnumGame game(flags);
    FakeLink link;
    flags.refuse_writes.insert(lt::kBottles[0].valid);   // (the contents and the slot unit land, IsValid does not)
    gr::Queue(lv::kGrantFairy, 1);
    CHECK(gr::Frame(game.store, &link).empty());   // (part given: asked again, no line yet)
    CHECK(flags.enums.at(lt::kBottles[0].item) == coop::host::kBottledFairy);
    CHECK(flags.at_hash(lt::kBottles[0].valid) == 0);
    CHECK_FALSE(GameSeesFairy(flags));
    flags.refuse_writes.clear();
    const auto lines = gr::Frame(game.store, &link);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].rfind("rogue: grant Bottled Fairy lv 1: ", 0) == 0);
    CHECK(lines[0].find("PARTLY") == std::string::npos);
    CHECK(flags.at_hash(lt::kBottles[0].valid) == 1);
    CHECK(flags.at("PouchData.BottleA.StockNum") == 1);   // (the slot unit once, not twice)
    for (std::size_t i = 1; i < lt::kBottles.size(); ++i) CHECK(flags.at_hash(lt::kBottles[i].valid) == 0);
    CHECK(GameSeesFairy(flags));
    // Never given: one 'NOT given' line after kTries frames.
    flags.refuse_writes.insert(lt::kBottles[1].valid);
    flags.enums.at(lt::kBottles[0].item) = lt::kLetter;   // (BottleA now holds something else: the next slot)
    gr::Queue(lv::kGrantFairy, 1);
    std::size_t said = 0;
    std::string last;
    for (int i = 0; i < gr::kTries; ++i) {
        for (const auto& l : gr::Frame(game.store, &link)) {
            ++said;
            last = l;
        }
    }
    CHECK(said == 1);
    CHECK(last.find("NOT given after") != std::string::npos);
    gr::SetOn(false);
}

TEST_CASE("build-trial-child-start-0144: Adult Link gives the adult kit's sword and shield, then the age change once") {
    // the row: a child-only grant, taken once, with the Master Sword's picture (coop_rogue_pick_ui)
    const lv::Row* row = lv::Find(lv::kGrantAdult);
    REQUIRE(row != nullptr);
    CHECK(row->kind == lv::Kind::grant);
    CHECK(row->ages == lv::kAgeChild);
    CHECK(row->cap == 1);
    CHECK(row->max_level == 1);
    CHECK_FALSE(row->caption.empty());
    for (const auto name : gr::FlagsOf(lv::kGrantAdult, 1)) {
        CHECK_MESSAGE(coop::host::find_item(coop::host::flag_hash(name)) != nullptr, std::string(name));
    }
    CHECK(gr::FlagsOf(lv::kGrantAdult, 2).empty());
    // the gift
    Game g;
    CHECK(g.give(lv::kGrantAdult, 1).ok);
    CHECK(g.flags.at("PouchData.Weapon_Sword_Master.StockNum") == 1);
    CHECK(g.flags.at("IsGet.Weapon_Sword_Master") == 1);
    CHECK(g.flags.at("PouchData.Weapon_Shield_Hylian.StockNum") == 1);
    // the queue: the age change is asked once, after the gift, and never while no run is on
    gr::SetOn(false);
    gr::SetOn(true);
    FakeFlags flags;
    FakeLink link;
    EnumGame game(flags);
    CHECK_FALSE(gr::TakeAgeUp());
    gr::Queue(lv::kGrantAdult, 1);
    const auto lines = gr::Frame(game.store, &link);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].rfind("rogue: grant Adult Link lv 1: ", 0) == 0);
    CHECK(gr::TakeAgeUp());
    CHECK_FALSE(gr::TakeAgeUp());   // (once)
    gr::Queue(lv::kGrantHeart, 1);
    gr::Frame(game.store, &link);
    CHECK_FALSE(gr::TakeAgeUp());   // (another grant: no age change)
    gr::Queue(lv::kGrantAdult, 1);
    gr::Frame(game.store, &link);
    gr::SetOn(false);               // (the run ended before the present frame took it: dropped)
    CHECK_FALSE(gr::TakeAgeUp());
}
