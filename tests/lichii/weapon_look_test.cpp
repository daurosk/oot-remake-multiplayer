// Tests for the weapon look (lichii/hook/coop_weapon_look.h, design-trial-weapon-looks-0144 phases Q + 2): the Ember
// Stick's own flame on our drawn Deku Stick, and (P2, addendum noelem A2) the drawn sword's key SET (element + Coop_Look_Edge
// + Coop_Look_Powder), each started with the game's search + emit and killed on our own handle.
#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "coop_weapon_look.h"

namespace {

using namespace CoopWeaponLook;

struct Run {
    Look look;
    std::vector<std::string> lines;
    std::uint64_t now = 1000;
    Say say = [this](const std::string& l) { lines.push_back(l); };
    std::optional<Ask> Next(Element want, const Piece& p) { return look.Next(Item::stick, want, p, now, say); }
    void Finish(bool found) { look.Finish(found, Item::stick, say); }
    bool Said(const std::string& part) const {
        for (const auto& l : lines) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }
};

Piece Drawn(std::uint64_t actor = 0x100) { return Piece{actor, true, true, false}; }

// Runs the whole start on 'p' (nothing plays yet, both keys in the user).
void Start(Run& r, const Piece& p) {
    auto a = r.Next(Element::flame, p);
    REQUIRE(a);
    CHECK(a->op == Op::find);
    CHECK(a->key == "Chemical_Fire");
    r.Finish(false);
    a = r.Next(Element::flame, p);
    REQUIRE(a);
    CHECK(a->op == Op::search);
    CHECK(a->key == "Chemical_FireStart");
    r.Finish(true);
    a = r.Next(Element::flame, p);
    REQUIRE(a);
    CHECK(a->op == Op::emit);
    CHECK(a->handle == kStartHandle);
    r.Finish(false);
    a = r.Next(Element::flame, p);
    REQUIRE(a);
    CHECK(a->op == Op::search);
    CHECK(a->key == "Chemical_Fire");
    r.Finish(true);
    a = r.Next(Element::flame, p);
    REQUIRE(a);
    CHECK(a->op == Op::emit);
    CHECK(a->handle == kLoopHandle);
    CHECK(a->actor == p.actor);
    r.Finish(false);
}

}  // namespace

TEST_CASE("weapon look: the stick's flame (Q) and the sword's Coop_Look_* keys (P2)") {
    CHECK(KeysFor(Item::stick, Element::flame).loop == "Chemical_Fire");
    CHECK(KeysFor(Item::stick, Element::flame).start == "Chemical_FireStart");
    CHECK(KeysFor(Item::stick, Element::frost).loop == "Coop_Look_Frost");  // (frost_stick: P4)
    CHECK(KeysFor(Item::stick, Element::none).loop.empty());
    CHECK(KeysFor(Item::sword, Element::frost).loop == "Coop_Look_Frost");
    CHECK(KeysFor(Item::sword, Element::flame).loop == "Coop_Look_Flame");
    CHECK(KeysFor(Item::sword, Element::storm).loop == "Coop_Look_Storm");
    CHECK(KeysFor(Item::sword, Element::flame).start.empty());
    CHECK(KeysFor(Item::kokiri_sword, Element::frost).loop == "Coop_Look_Frost");  // a named sword is a sword
    CHECK(KeysFor(Item::sword, Element::none).loop.empty());
    CHECK(KeysFor(Item::sword, Lane::edge, kEdgeBit).loop == "Coop_Look_Edge");
    CHECK(KeysFor(Item::sword, Lane::powder, kPowderBit).loop == "Coop_Look_Powder");
    CHECK(KeysFor(Item::sword, Lane::edge, kPowderBit).loop.empty());
    CHECK(KeysFor(Item::sword, Lane::powder, kEdgeBit | BitsOf(Element::frost)).loop.empty());
    CHECK(KeysFor(Item::hammer, Lane::element, BitsOf(Element::frost)).loop == "Coop_Look_Frost");  // (P4)
    CHECK(KeysFor(Item::stick, Lane::edge, kEdgeBit).loop == "Coop_Look_Edge");                    // (P4)
    CHECK(KeysFor(Item::shield, Lane::element, BitsOf(Element::flame)).loop.empty());  // (no flame row on a shield)
    CHECK(KeysFor(Item::bow, Lane::element, BitsOf(Element::frost)).loop.empty());     // (P5: the arrow)
}

TEST_CASE("weapon look: no row, nothing asked (solo and co-op idle)") {
    Run r;
    CHECK_FALSE(r.Next(Element::none, Drawn()));
    CHECK_FALSE(r.Next(Element::storm, Drawn()));  // (no stick key for storm: no storm_stick row)
    CHECK_FALSE(r.look.Busy());
    CHECK(r.lines.empty());
}

TEST_CASE("weapon look: Ember Stick owned and the stick drawn: search, emit, put away: kill on our handle") {
    Run r;
    Start(r, Drawn());
    CHECK(r.look.On());
    CHECK(r.Said("weapon-look: stick flame on"));
    CHECK_FALSE(r.Next(Element::flame, Drawn()));  // burning as wanted: no call
    Piece away = Drawn();
    away.drawn = false;
    auto a = r.Next(Element::flame, away);
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    CHECK(a->handle == kLoopHandle);
    r.Finish(false);
    CHECK_FALSE(r.look.On());
    CHECK_FALSE(r.look.Busy());
    CHECK(r.Said("off (put away)"));
    CHECK_FALSE(r.Next(Element::flame, away));
    // Drawn again: started again.
    Start(r, Drawn());
    CHECK(r.look.On());
}

TEST_CASE("weapon look: the row gone puts it out") {
    Run r;
    Start(r, Drawn());
    auto a = r.Next(Element::none, Drawn());
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    r.Finish(false);
    CHECK(r.Said("off (the row is gone)"));
    CHECK_FALSE(r.look.Busy());
}

TEST_CASE("weapon look: a real fire already playing: ours is not started, asked again later") {
    Run r;
    auto a = r.Next(Element::flame, Drawn());
    REQUIRE(a);
    CHECK(a->op == Op::find);
    r.Finish(true);  // the game's own Chemical_Fire plays
    CHECK(r.Said("ours not started"));
    CHECK_FALSE(r.look.On());
    CHECK_FALSE(r.Next(Element::flame, Drawn()));
    r.now += Look::kRealWaitMs;
    a = r.Next(Element::flame, Drawn());
    REQUIRE(a);
    CHECK(a->op == Op::find);
}

TEST_CASE("weapon look: the chemistry's fire seen: never two flames") {
    Run r;
    Piece real = Drawn();
    real.real_fire = true;
    CHECK_FALSE(r.Next(Element::flame, real));  // not started on a burning stick
    Start(r, Drawn());
    auto a = r.Next(Element::flame, real);       // ours plays, then the stick catches at a torch
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    r.Finish(false);
    CHECK(r.Said("off (a real fire caught it)"));
}

TEST_CASE("weapon look P4: a stick lit at a torch keeps its pack keys (only our flame gives way)") {
    Look edge;
    Piece lit = Drawn();
    lit.real_fire = true;
    auto a = edge.Next(Item::stick, Lane::edge, kEdgeBit, lit, 1000, {});
    REQUIRE(a);
    CHECK(a->op == Op::find);
    CHECK(a->key == "Coop_Look_Edge");
    Look frost;
    a = frost.Next(Item::stick, Lane::element, BitsOf(Element::frost), lit, 1000, {});
    REQUIRE(a);
    CHECK(a->key == "Coop_Look_Frost");
    Look flame;
    CHECK_FALSE(flame.Next(Item::stick, Lane::element, BitsOf(Element::flame), lit, 1000, {}));
}

TEST_CASE("weapon look: a piece made again took its effect along, the new one starts unlit") {
    Run r;
    Start(r, Drawn(0x100));
    auto a = r.Next(Element::flame, Drawn(0x200));
    REQUIRE(a);
    CHECK(a->op == Op::find);  // no kill of the old one: it went with its actor
    CHECK(a->actor == 0x200);
    CHECK(r.Said("gone or made again"));
    // No stick at all (a load, the stick broke): nothing asked.
    Run q;
    Start(q, Drawn(0x100));
    CHECK_FALSE(q.Next(Element::flame, Piece{}));
    CHECK_FALSE(q.look.Busy());
}

TEST_CASE("weapon look: a user without the key is refused once") {
    Run r;
    r.Next(Element::flame, Drawn());
    r.Finish(false);
    r.Next(Element::flame, Drawn());
    r.Finish(false);  // no flash key: straight to the flame's search
    auto a = r.Next(Element::flame, Drawn());
    REQUIRE(a);
    CHECK(a->op == Op::search);
    CHECK(a->key == "Chemical_Fire");
    r.Finish(false);
    CHECK(r.Said("refused"));
    CHECK_FALSE(r.Next(Element::flame, Drawn()));
    CHECK_FALSE(r.look.Busy());
}

TEST_CASE("weapon look: a call not made is asked again, a start no longer wanted is dropped") {
    Run r;
    auto a = r.Next(Element::flame, Drawn());
    REQUIRE(a);
    CHECK_FALSE(r.Next(Element::flame, Drawn()));  // pending: nothing new
    r.look.Dropped();
    auto b = r.Next(Element::flame, Drawn());
    REQUIRE(b);
    CHECK(b->op == Op::find);
    r.Finish(false);
    Piece away = Drawn();
    away.drawn = false;
    CHECK_FALSE(r.Next(Element::flame, away));
    CHECK_FALSE(r.look.Busy());
}

namespace {
const CoopRogueArsenal::Row* RowOf(std::string_view id) {
    for (const auto& r : CoopRogueArsenal::kRows) {
        if (r.id == id) return &r;
    }
    return nullptr;
}
}  // namespace

TEST_CASE("weapon look P2: a row's look kind follows its own on-hit block (addendum G1)") {
    REQUIRE(RowOf("frost_blade"));
    CHECK(BitsOf(*RowOf("frost_blade")) == BitsOf(Element::frost));
    CHECK(BitsOf(*RowOf("flame_blade")) == BitsOf(Element::flame));
    CHECK(BitsOf(*RowOf("storm_blade")) == BitsOf(Element::storm));
    CHECK(BitsOf(*RowOf("finisher_edge")) == kEdgeBit);
    CHECK(BitsOf(*RowOf("spin_edge")) == kEdgeBit);
    CHECK(BitsOf(*RowOf("kokiri_edge")) == kEdgeBit);
    CHECK(BitsOf(*RowOf("spin_burst")) == kPowderBit);
    CHECK(BitsOf(*RowOf("finish_blast")) == kPowderBit);
    REQUIRE(RowOf("might"));
    CHECK(BitsOf(*RowOf("might")) == 0);  // not an item row: no piece wears it
    // Every sword-family item row has exactly one look kind.
    int swords = 0;
    for (const auto& r : CoopRogueArsenal::kRows) {
        if (r.kind != CoopRogueArsenal::Kind::item || CoopRogueArsenal::FamilyOf(r.item) != Item::sword) continue;
        ++swords;
        const std::uint8_t b = BitsOf(r);
        const int kinds = ((b & kElementBits) != 0) + ((b & kEdgeBit) != 0) + ((b & kPowderBit) != 0);
        CHECK_MESSAGE(kinds == 1, r.id);
    }
    CHECK(swords >= 10);
}

TEST_CASE("weapon look P2: a piece's set stacks, a named sword's rows only on that sword") {
    const std::uint8_t frost = BitsOf(Element::frost);
    CHECK(Merge(frost, kEdgeBit) == (frost | kEdgeBit));
    CHECK(Merge(kEdgeBit, kEdgeBit) == kEdgeBit);  // one look per kind
    CHECK(Merge(frost, BitsOf(Element::flame)) == frost);  // one element a piece
    Wants w;
    w.sword = frost;
    w.kokiri = kEdgeBit;
    w.great = kPowderBit;
    CHECK(SwordBits(w, CoopRogueArsenal::kHeldKokiri) == (frost | kEdgeBit));
    CHECK(SwordBits(w, CoopRogueArsenal::kHeldMaster) == frost);
    CHECK(SwordBits(w, CoopRogueArsenal::kHeldBiggoron) == (frost | kPowderBit));
    CHECK(SwordBits(w, CoopRogueArsenal::kHeldGiant) == (frost | kPowderBit));
    CHECK(SwordBits(w, CoopRogueArsenal::kHeldBroken) == frost);  // a broken knife is only "sword"
    CHECK(AnySwordBits(w) == (frost | kEdgeBit | kPowderBit));
    CHECK(AnySwordBits(Wants{}) == 0);
    CHECK(LaneName(Lane::element, frost) == "frost");
    CHECK(LaneName(Lane::edge, kEdgeBit) == "edge");
}

namespace {
// One sword lane: find, search, emit (no start key), as phase 2 runs it.
void StartSword(Look& l, Lane lane, std::uint8_t bits, const Piece& p, std::uint64_t now, const Say& say,
                std::string_view key) {
    auto a = l.Next(Item::sword, lane, bits, p, now, say);
    REQUIRE(a);
    CHECK(a->op == Op::find);
    CHECK(a->key == key);
    l.Finish(false, Item::sword, say);
    a = l.Next(Item::sword, lane, bits, p, now, say);
    REQUIRE(a);
    CHECK(a->op == Op::search);
    CHECK(a->key == key);
    l.Finish(true, Item::sword, say);
    a = l.Next(Item::sword, lane, bits, p, now, say);
    REQUIRE(a);
    CHECK(a->op == Op::emit);
    CHECK(a->handle == kLoopHandle);
    l.Finish(false, Item::sword, say);
    CHECK(l.On());
}
}  // namespace

TEST_CASE("weapon look P2: Frost Blade + an Edge row: two keys on the drawn sword, sheath kills both, row loss only its own") {
    std::vector<std::string> lines;
    Say say = [&](const std::string& l) { lines.push_back(l); };
    auto said = [&](const std::string& part) {
        for (const auto& l : lines) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    };
    Look element, edge, powder;
    const std::uint8_t bits = BitsOf(Element::frost) | kEdgeBit;
    const Piece sword = Drawn(0x300);
    StartSword(element, Lane::element, bits, sword, 1000, say, "Coop_Look_Frost");
    StartSword(edge, Lane::edge, bits, sword, 1000, say, "Coop_Look_Edge");
    CHECK_FALSE(powder.Next(Item::sword, Lane::powder, bits, sword, 1000, say));  // no Powder row: nothing asked
    CHECK(said("weapon-look: sword frost on (Coop_Look_Frost"));
    CHECK(said("weapon-look: sword edge on (Coop_Look_Edge"));
    // The Edge row is gone (a lost row): only its key is put out.
    const std::uint8_t frost_only = BitsOf(Element::frost);
    CHECK_FALSE(element.Next(Item::sword, Lane::element, frost_only, sword, 1001, say));
    auto a = edge.Next(Item::sword, Lane::edge, frost_only, sword, 1001, say);
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    edge.Finish(false, Item::sword, say);
    CHECK(said("weapon-look: sword edge off (the row is gone)"));
    CHECK(element.On());
    // Sheathed: the frost goes too.
    Piece away = sword;
    away.drawn = false;
    a = element.Next(Item::sword, Lane::element, frost_only, away, 1002, say);
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    element.Finish(false, Item::sword, say);
    CHECK(said("weapon-look: sword frost off (put away)"));
    // Drawn again: started again.
    StartSword(element, Lane::element, frost_only, sword, 1003, say, "Coop_Look_Frost");
}

TEST_CASE("weapon look P2: the element changes (Frost -> Flame): the old key put out, the new one started") {
    std::vector<std::string> lines;
    Say say = [&](const std::string& l) { lines.push_back(l); };
    Look l;
    StartSword(l, Lane::element, BitsOf(Element::frost), Drawn(0x300), 1000, say, "Coop_Look_Frost");
    auto a = l.Next(Item::sword, Lane::element, BitsOf(Element::flame), Drawn(0x300), 1001, say);
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    l.Finish(false, Item::sword, say);
    StartSword(l, Lane::element, BitsOf(Element::flame), Drawn(0x300), 1002, say, "Coop_Look_Flame");
}

TEST_CASE("weapon look P2: an old pack without Coop_Look_Edge: Edge refused once, the element still plays") {
    std::vector<std::string> lines;
    Say say = [&](const std::string& l) { lines.push_back(l); };
    Look element, edge;
    const std::uint8_t bits = BitsOf(Element::storm) | kEdgeBit;
    const Piece sword = Drawn(0x300);
    StartSword(element, Lane::element, bits, sword, 1000, say, "Coop_Look_Storm");
    auto a = edge.Next(Item::sword, Lane::edge, bits, sword, 1000, say);
    REQUIRE(a);
    edge.Finish(false, Item::sword, say);  // find: not playing
    a = edge.Next(Item::sword, Lane::edge, bits, sword, 1000, say);
    REQUIRE(a);
    CHECK(a->op == Op::search);
    edge.Finish(false, Item::sword, say);  // the user has no such key
    CHECK_FALSE(edge.Next(Item::sword, Lane::edge, bits, sword, 1001, say));
    CHECK_FALSE(edge.Busy());
    int refused = 0;
    for (const auto& line : lines) refused += line.find("refused") != std::string::npos;
    CHECK(refused == 1);
    CHECK(element.On());
    // The sword made again (a scene change): asked again once on the new actor.
    a = edge.Next(Item::sword, Lane::edge, bits, Drawn(0x400), 1002, say);
    REQUIRE(a);
    CHECK(a->op == Op::find);
}

// design-trial-weapon-looks-0144 P4 + addendum A3: the table test. Every Kind::item row of the arsenal maps by its
// on-hit block to one key kind, and its item's held piece wears that key (PackKeys, or the stick's own flame), or the
// item is a named "none" (NoPiece). And no pack key is one no row asks for (the pack's table, weapon_looks.py PIECES,
// is checked against the same rows in tools/puppet_pack/tests/test_elink.py).
TEST_CASE("weapon look P4: every item row has a piece or a named none, and every pack key a row") {
    using CoopRogueArsenal::FamilyOf;
    using CoopRogueArsenal::Kind;
    using CoopRogueArsenal::kRows;
    std::array<std::uint8_t, static_cast<std::size_t>(Item::effect) + 1> used{};
    std::array<std::uint8_t, 8> shot_used{};  // by ShotKind
    int rows = 0;
    for (const auto& row : kRows) {
        if (row.kind != Kind::item) continue;
        ++rows;
        const std::string id(row.id);
        CAPTURE(id);
        const std::uint8_t bits = BitsOf(row);
        REQUIRE(bits != 0);  // (G1: an element, a scale or a make row)
        const Lane lane = row.element != Element::none ? Lane::element
                          : (bits & kEdgeBit) != 0    ? Lane::edge
                                                      : Lane::powder;
        const Item family = FamilyOf(row.item);
        if (!NoPiece(family).empty()) {
            CHECK(PackKeys(family) == 0);
            CHECK(KeysFor(row.item, lane, bits).loop.empty());
            continue;
        }
        // Phase 5: the things of its item wear the key too (an effect row: what its parent makes, or a named none).
        if (family == Item::effect) {
            const auto made = MadeKind(row.of);
            CHECK((made.has_value() || !NoMade(row.of).empty()));
            if (made) {
                CHECK((ShotKeys(*made) & KeyBit(lane, bits)) != 0);
                shot_used[static_cast<std::size_t>(*made)] |= KeyBit(lane, bits);
            }
            continue;
        }
        bool thing = false;
        for (std::size_t k = 0; k < shot_used.size(); ++k) {
            if (ShotItem(static_cast<ShotKind>(k)) != family) continue;
            thing = true;
            CHECK((ShotKeys(static_cast<ShotKind>(k)) & KeyBit(lane, bits)) != 0);
            shot_used[k] |= KeyBit(lane, bits);
        }
        if (PackKeys(family) == 0) {  // (no held piece: the bow, bombs, nuts wear it on the thing only)
            CHECK(thing);
            continue;
        }
        const Keys keys = KeysFor(row.item, lane, bits);
        CHECK_FALSE(keys.loop.empty());
        used[static_cast<std::size_t>(family)] |= KeyBit(lane, bits);
    }
    // Every thing's pack key is one some row asks for (the boomerang's user is the held piece's: its keys).
    for (std::size_t k = 0; k < shot_used.size(); ++k) {
        const auto kind = static_cast<ShotKind>(k);
        CAPTURE(k);
        CHECK(ShotKeys(kind) == (kind == ShotKind::boomerang ? PackKeys(Item::boomerang)
                                 : kind == ShotKind::hook_long ? shot_used[static_cast<std::size_t>(ShotKind::hook)]
                                                               : shot_used[k]));
    }
    CHECK(rows > 40);
    for (const Item family : {Item::sword, Item::hammer, Item::stick, Item::shield, Item::boomerang, Item::hookshot,
                              Item::slingshot}) {
        CAPTURE(static_cast<int>(family));
        std::uint8_t want = used[static_cast<std::size_t>(family)];
        if (family == Item::stick) want &= static_cast<std::uint8_t>(~kKeyFlame);  // (its own Chemical_Fire)
        CHECK(PackKeys(family) == want);
        CHECK(NoPiece(family).empty());
    }
}

TEST_CASE("weapon look P4: each held piece's bits, a named sword's only on that sword") {
    Wants w{};
    w.hammer = BitsOf(Element::storm) | kPowderBit;
    w.shield = BitsOf(Element::frost);
    w.boomerang = kEdgeBit;
    w.hookshot = kPowderBit;
    w.slingshot = BitsOf(Element::frost) | kEdgeBit;
    w.kokiri = kEdgeBit;
    CHECK(PieceBits(w, Item::hammer, 0) == (BitsOf(Element::storm) | kPowderBit));
    CHECK(KeysFor(Item::hammer, Lane::element, PieceBits(w, Item::hammer, 0)).loop == "Coop_Look_Storm");
    CHECK(KeysFor(Item::hammer, Lane::powder, PieceBits(w, Item::hammer, 0)).loop == "Coop_Look_Powder");
    CHECK(KeysFor(Item::shield, Lane::element, PieceBits(w, Item::shield, 0)).loop == "Coop_Look_Frost");
    CHECK(KeysFor(Item::boomerang, Lane::edge, PieceBits(w, Item::boomerang, 0)).loop == "Coop_Look_Edge");
    CHECK(KeysFor(Item::hookshot, Lane::powder, PieceBits(w, Item::hookshot, 0)).loop == "Coop_Look_Powder");
    CHECK(KeysFor(Item::slingshot, Lane::edge, PieceBits(w, Item::slingshot, 0)).loop == "Coop_Look_Edge");
    CHECK(PieceBits(w, Item::sword, CoopRogueArsenal::kHeldKokiri) == kEdgeBit);
    CHECK(PieceBits(w, Item::sword, CoopRogueArsenal::kHeldMaster) == 0);
    CHECK(PieceBits(w, Item::sword, 0) == kEdgeBit);  // (any sword: Wanted)
    CHECK(PieceBits(w, Item::bow, 0) == 0);
}

TEST_CASE("weapon look P4: Glacier Hammer drawn: search + emit Coop_Look_Frost on the hammer, put away: kill") {
    Look look;
    std::vector<std::string> lines;
    const Say say = [&](const std::string& l) { lines.push_back(l); };
    const Piece hammer{0x200, true, true, false};
    const std::uint8_t bits = BitsOf(Element::frost);
    auto a = look.Next(Item::hammer, Lane::element, bits, hammer, 1000, say);
    REQUIRE(a);
    CHECK(a->op == Op::find);
    CHECK(a->key == "Coop_Look_Frost");
    look.Finish(false, Item::hammer, say);
    a = look.Next(Item::hammer, Lane::element, bits, hammer, 1000, say);
    REQUIRE(a);
    CHECK(a->op == Op::search);
    look.Finish(true, Item::hammer, say);
    a = look.Next(Item::hammer, Lane::element, bits, hammer, 1000, say);
    REQUIRE(a);
    CHECK(a->op == Op::emit);
    CHECK(a->actor == 0x200);
    look.Finish(true, Item::hammer, say);
    CHECK(look.On());
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back().find("weapon-look: hammer frost on") != std::string::npos);
    Piece away = hammer;
    away.drawn = false;
    a = look.Next(Item::hammer, Lane::element, bits, away, 1000, say);
    REQUIRE(a);
    CHECK(a->op == Op::kill);
    look.Finish(true, Item::hammer, say);
    CHECK_FALSE(look.On());
    CHECK(lines.back().find("hammer frost off (put away)") != std::string::npos);
}

// ---------------------------------------------------------------- phase 5: thrown and shot things
namespace {
struct ShotRun {
    ShotLooks shots;
    std::vector<std::string> lines;
    std::uint64_t now = 5000;
    std::array<std::uint64_t, 8> hands{};
    Say say = [this](const std::string& l) { lines.push_back(l); };
    std::optional<Ask> Next() { return shots.Next(now, hands, say); }
};
}  // namespace

TEST_CASE("weapon look P5: N4 / N5 settled in the table: each thing's own user, the tip apart from the hand") {
    CHECK(ShotItem(ShotKind::arrow) == Item::bow);
    CHECK(ShotItem(ShotKind::seed) == Item::slingshot);
    CHECK(ShotItem(ShotKind::bombchu) == Item::bombs);
    CHECK(ShotItem(ShotKind::nut) == Item::nuts);
    CHECK(ShotItem(ShotKind::hook_long) == Item::hookshot);
    CHECK(ShotKeys(ShotKind::boomerang) == PackKeys(Item::boomerang));  // (one user: the hand's keys fly)
    CHECK(ShotKeys(ShotKind::nut) == kKeyStorm);                       // (Thunder Nut only)
    CHECK(ShotKeyBits(ShotKind::nut, BitsOf(Element::frost)) == 0);
    CHECK(ShotKeyBits(ShotKind::arrow, BitsOf(Element::storm) | kPowderBit) == (kKeyStorm | kKeyPowder));
    CHECK(MadeKind("bomb_bloom") == std::optional<ShotKind>(ShotKind::bomb));
    CHECK_FALSE(MadeKind("megaton_tremor"));
    CHECK_FALSE(NoMade("megaton_tremor").empty());
    for (const Item i : {Item::bow, Item::bombs, Item::nuts, Item::effect}) CHECK(NoPiece(i).empty());
}

TEST_CASE("weapon look P5: a frost arrow made: search + emit Coop_Look_Frost once, then nothing") {
    ShotRun r;
    r.shots.Note(0x700, ShotKind::arrow, BitsOf(Element::frost), r.now);
    auto a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::search);
    CHECK(a->key == "Coop_Look_Frost");
    CHECK(a->actor == 0x700);
    r.shots.Finish(true, r.say);
    CHECK(r.shots.Emitting());
    a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::emit);
    r.shots.Finish(false, r.say);
    CHECK_FALSE(r.shots.Busy());
    for (int i = 0; i < 5; ++i) {  // seen again each walk: started once
        r.now += 33;
        r.shots.Note(0x700, ShotKind::arrow, BitsOf(Element::frost), r.now);
        CHECK_FALSE(r.Next());
    }
    CHECK(r.lines.size() == 1);
    CHECK(r.lines[0].find("arrow wears Coop_Look_Frost") != std::string::npos);
}

TEST_CASE("weapon look P5: a bomb with frost + Edge + Powder: three keys, one at a time, no row: nothing") {
    ShotRun r;
    r.shots.Note(0x800, ShotKind::bomb, 0, r.now);
    CHECK_FALSE(r.Next());
    CHECK_FALSE(r.shots.Busy());
    r.shots.Note(0x800, ShotKind::bomb, BitsOf(Element::frost) | kEdgeBit | kPowderBit, r.now);  // (bits came late)
    std::vector<std::string> keys;
    for (int i = 0; i < 3; ++i) {
        auto a = r.Next();
        REQUIRE(a);
        REQUIRE(a->op == Op::search);
        keys.emplace_back(a->key);
        r.shots.Finish(true, r.say);
        a = r.Next();
        REQUIRE(a);
        CHECK(a->op == Op::emit);
        r.shots.Finish(false, r.say);
    }
    CHECK(keys == std::vector<std::string>{"Coop_Look_Frost", "Coop_Look_Edge", "Coop_Look_Powder"});
    CHECK_FALSE(r.Next());
}

TEST_CASE("weapon look P5: an old pack's user without the key is refused once for that thing") {
    ShotRun r;
    r.shots.Note(0x900, ShotKind::seed, kEdgeBit, r.now);
    auto a = r.Next();
    REQUIRE(a);
    r.shots.Finish(false, r.say);
    CHECK_FALSE(r.Next());
    CHECK(r.lines.size() == 1);
    CHECK(r.lines[0].find("refused") != std::string::npos);
}

TEST_CASE("weapon look P5: the boomerang: in the hand it is the hand's look's, thrown: find first (N4)") {
    ShotRun r;
    r.hands[2] = 0xa00;
    r.shots.Note(0xa00, ShotKind::boomerang, BitsOf(Element::frost), r.now);
    CHECK_FALSE(r.Next());  // (in the hand: the hand's look)
    CHECK_FALSE(r.shots.Busy());
    r.hands[2] = 0;  // thrown
    auto a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::find);
    CHECK(a->key == "Coop_Look_Frost");
    r.shots.Finish(true, r.say);  // the hand's key flew with it
    CHECK_FALSE(r.Next());
    // Caught and thrown again: looked at again; this time nothing plays: started.
    r.hands[0] = 0xa00;
    r.now += 33;
    r.shots.Note(0xa00, ShotKind::boomerang, BitsOf(Element::frost), r.now);
    CHECK_FALSE(r.Next());
    r.hands[0] = 0;
    a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::find);
    r.shots.Finish(false, r.say);
    a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::search);
    r.shots.Finish(true, r.say);
    a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::emit);
}

TEST_CASE("weapon look P5: a thing gone is forgotten, one seen long ago gets no new start, a dropped call is asked again") {
    ShotRun r;
    r.shots.Note(0xb00, ShotKind::arrow, kEdgeBit, r.now);
    auto a = r.Next();
    REQUIRE(a);
    r.shots.Dropped();  // (the call was not made)
    a = r.Next();
    REQUIRE(a);
    CHECK(a->op == Op::search);
    r.shots.Finish(true, r.say);
    r.now += ShotLooks::kForgetMs + 1;  // gone before its emit
    CHECK_FALSE(r.Next());
    CHECK_FALSE(r.shots.Any());
    r.shots.Note(0xc00, ShotKind::arrow, kEdgeBit, r.now);
    r.now += ShotLooks::kFreshMs + 1;  // not seen since: no start on what may be gone
    CHECK_FALSE(r.Next());
}
