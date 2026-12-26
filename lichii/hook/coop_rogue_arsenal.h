// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): THE one table of every weapon, upgrade, ability and combo a run can give
// (design-rogue-arsenal section 2 "The ONE mechanism", appendix A1 row shape). Each row is performed by the Effect
// Runner (coop_rogue_effects.h) with exactly one of four blocks out of the game's own things:
//   make   - the game's own actor made by name at a place (requestCreateActorAsync, main+0x372a70); set_off: its life
//            set to 0 on its first live frame, so the game runs its own explosion (docs/spawns.md "Item_Bomb")
//   key    - a named effect / sound key started on our Link's own users (P1a: coop_rogue_effects_link.h)
//   scale  - a percent on the Life step's sum of a hit (P1a), or on the Runner's timers / counts (haste, bloom)
//   vitals - Link's Life / magic records (P1a)
// Levels change count, cooldown and the hit percent; damage is only ever the game's own hit.
//
// Every number here is a CHOICE of the design's appendix (a balance number), never a game value.
// P0a (build-rogue-p0-effect): ONE live row, bomb_bloom. P0b (build-rogue-arsenal-p0b): the next make rows
// (megaton_tremor, dins_ember, nut_burst, chu_pack) as TRIAL rows: the dev command fires them so their logs prove or
// drop design N1 / N2; a row whose proof fails is marked not in v1 here (trial off, live off). The pick screen, levels
// from play, upgrades and combos come with their own phases. P1a (build-rogue-arsenal-p1a): the Link-side
// abilities and the six proven upgrades. No emulator code: tests/lichii/rogue_arsenal_test.cpp.
// design-rogue-item-upgrades-0144 P1a: Kind::item rows (Item, Element, OnHit), performed on the item's own hits by
// coop_rogue_items.h (pure) and coop_rogue_items_game.cpp (the Life step's glue).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "coop_cond_proofs.h"   // design-rogue-item-upgrades-0144 P2 / P3: one switch per condition type

namespace CoopRogueArsenal {

// item (design-rogue-item-upgrades-0144): an upgrade of an item Link owns; it acts only on that item's hits (OnHit).
enum class Kind : std::uint8_t { weapon, ability, upgrade, combo, item };
// area (design-trial-cool-abilities-0152 P1, APPENDED): at each fire the row's look on our Link, then for each enemy
// within radius_dm of the fire's centre (nearest first, at most count) its area_cond started (CoopStatus' request), and,
// if thing is set, thing made on it (set_off at pct). See Carrier below.
enum class Block : std::uint8_t { make, key, scale, vitals, area };
enum class Ages : std::uint8_t { child, adult, both };
// make: where a fire's actors go (CoopRogueEffects::Orders).
//   at_foe     - 1.5 m in front of the nearest enemies (no enemy within 12 m: 2 m ahead of Link)
//   at_link    - on Link's feet (the k-th one stagger_ms later)
//   ring       - evenly round Link, 2 m out, the first one ahead of him
//   toward_foe - 1 m from Link toward the nearest enemies (else ahead), turned to face it
//   orbit      - design-trial-cool-abilities-0152 P2 (APPENDED): on a circle round the fire's centre
//                (CoopRogueEffects::kOrbitM), the k-th of count k / count of a turn on (CirclePhase),
//                turning once every CoopRogueEffects::kOrbitTurnMs by the session's clock; the Runner moves each copy every frame and keeps
//                it while the row is armed (each fire makes the missing ones)
enum class Aim : std::uint8_t { at_foe, at_link, ring, toward_foe, orbit };

inline constexpr int kMaxLevel = 5;
using Levels = std::array<std::uint32_t, kMaxLevel>;

// design-rogue-item-upgrades-0144 (appendix A1): the item an item row upgrades. bow: every arrow cause; bombs: the bomb
// and the bombchu; hookshot: both hook kinds; dins_fire: the cast field (cause magic).
enum class Item : std::uint8_t {
    none, sword, hammer, stick, boomerang, hookshot, bow, slingshot, bombs, nuts, shield, dins_fire, nayrus_love,
    // design-rogue-weapon-upgrades-0144 (APPENDED): a named sword's rows act only on that sword's hits (Covers);
    // great_sword = Biggoron's Sword + the Giant's Knife (a broken knife is only "sword"). effect: a row on the hits of
    // the actors another row of this table made (W2's .of).
    kokiri_sword, master_sword, great_sword, effect
};

// The held-weapon ids of a hit (CoopPvpNative::WeaponId, h.weapon in the Life step; coop_rogue_items.cpp asserts they
// match): kept here as numbers so this table stays free of the emulator headers.
inline constexpr std::uint32_t kHeldKokiri = 1, kHeldMaster = 2, kHeldBiggoron = 3, kHeldGiant = 4, kHeldBroken = 5;

// design-rogue-weapon-upgrades-0144 section 3: the family a row's item belongs to (the three named swords: sword).
// The roll's element rule and its "x2 same family" go by it; spin_only / finisher_only are sword-family only.
constexpr Item FamilyOf(Item item) {
    return item == Item::kokiri_sword || item == Item::master_sword || item == Item::great_sword ? Item::sword : item;
}

// Does a row of 'row' act on a hit attributed to 'hit' (ItemOfWeapon / Attribute: every sword is Item::sword) made with
// the held weapon 'weapon'? sword covers every sword hit; a named sword only its own weapon ids; any other row its item.
constexpr bool Covers(Item row, Item hit, std::uint32_t weapon) {
    switch (row) {
    case Item::none: return false;
    case Item::kokiri_sword: return hit == Item::sword && weapon == kHeldKokiri;
    case Item::master_sword: return hit == Item::sword && weapon == kHeldMaster;
    case Item::great_sword: return hit == Item::sword && (weapon == kHeldBiggoron || weapon == kHeldGiant);
    default: return row == hit;
    }
}
// The element an item row gives (one per item: the roll keeps frost / flame / storm rows of one item apart).
enum class Element : std::uint8_t { none, frost, flame, storm };
// The ON-HIT block of an item row (design section 2 "The ONE mechanism"), in this order on a hit:
//   scale - a percent on the hit's sum, in the hitter's Life step (as Might)
//   make  - the game's own actor made at the hit place through the Runner's make path (Item_Bomb set off: its blast)
//   cond  - the game's own bad condition started on the struck enemy, in the enemy owner's game (CoopStatus' request)
enum class HitBlock : std::uint8_t { none, scale, make, cond };
struct OnHit {
    HitBlock block = HitBlock::none;
    Levels pct{};          // scale: the item hit's sum in percent
    Levels chance{};       // percent of the item's hits it acts on (a seeded roll; 100: every hit)
    Levels count{};        // make: actors a strike (spin_only: enemies a spin, one actor each)
    int cond_type = -1;    // cond: the game's BadCondition type (Burning 0, Frozen 1, stun 6: design-rogue-conditions-0144)
    bool spin_only = false;    // sword: a spin attack's hits only (strength word 0x03020302)
    // design-rogue-weapon-upgrades-0144: sword family: the last strike of a combo only (strength word 0x03010302).
    // spin_only and finisher_only test the masked word (w & 0x00ffff00) and gate SCALE as well as MAKE; never both.
    bool finisher_only = false;
    bool on_attacker = false;  // cond: on the enemy that struck Link (shield, Nayru's Love), not the struck one
    std::string_view thing{};  // make: the actor's name
    bool set_off = false;      // make: life 0 on its first live frame (the game's own explosion)
    std::uint32_t delay_ms = 0;  // make: made this long after the hit
    std::uint32_t ring_dm = 0;   // make: the actors evenly round the hit place this far out (0: on it)
    Levels cooldown_ms{};        // make: the least gap between two of the item's makes (0: once a shot only)
};

// Appendix A1: {id, kind, max_level, block, actor or key, cooldown_ms[5], count[5], radius_dm[5], pct[5], partner_a,
// partner_b, ages, proven} plus each phase's own fields below. Tables fill a Row BY FIELD NAME only (.id = ...,
// .pct = ...): two phases once added fields at the same place and positional rows shifted into each other's columns.
struct Row {
    std::string_view id{};
    std::string_view name{};  // shown to players (English; through coop_i18n once a screen shows it)
    Kind kind = Kind::weapon;
    int max_level = kMaxLevel;  // combo: 1
    Block block = Block::make;
    std::string_view thing{};  // make: the actor's name; key: the key
    bool set_off = false;    // make: life 0 on its first live frame (the game's own explosion)
    Levels cooldown_ms{};
    Levels count{};
    Levels radius_dm{};  // 0: the made actor's own reach (attribution by the hit record's attacker only)
    Levels pct{};        // the hit percent of the made actor's own hit (100: the game's hit as it is)
    std::string_view partner_a{};  // combo only ({}: rows leave it out by name; -Wmissing-field-initializers)
    std::string_view partner_b{};
    Ages ages = Ages::both;
    bool live = false;        // the Runner may arm it (its proof column has no open N-line)
    std::string_view proof{};   // the design's fact numbers
    Aim aim = Aim::at_foe;
    std::uint32_t lift_dm = 0;     // make: made this far above its place (decimetres)
    std::uint32_t stagger_ms = 0;  // make: the k-th actor of a fire k * this later (0: all at once)
    // P0b: an open N-line: the dev command may arm it for its proof; never offered by the pick screen. A row is
    // never both live and trial.
    bool trial = false;
    // P1a (key / scale / vitals rows; appendix A2 / A3), what each row's level gives besides the columns above:
    //   nayrus_ward: cooldown_ms the period, amount the ms the ward is up, pct what Link takes while it is up
    //   fairys_favor: cooldown_ms the period, amount quarter hearts mended
    //   great_fairys_gift: amount magic given back at a wave (percent of the most), ward_ms a ward that long
    //   might: pct of our hits on an enemy; fortitude: amount = percent of an enemy's hit Link takes
    //   haste: amount = every effect timer's cooldown in thousandths; bloom: count = more made actors, amount =
    //   the make rows' cooldown in thousandths; heart_vessel: amount = hearts; magic_font: amount = percent of the
    //   most magic back every cooldown_ms
    Levels amount{};
    Levels ward_ms{};
    // P1b (make rows): a key started on our own Link's effect user at each fire (the KEY block, coop_link_sound's emit
    // wrap sends it to every other screen as LINK_EFFECT). dins_ember: DinTrigger (appendix A2 "MAKE ExpandFireField +
    // KEY DinTrigger"). A user without the key (an older pack): the row works all the same, logged missing once.
    //   design-trial-powers-0152 P1b: a game key drawn only in water, in a cutscene, on the adult or in a real spin showed
    //   nothing, so the looks are the pack's Coop_Power_* keys (tools/puppet_pack/power_looks.py, both ages).
    //   look_big: the same look at levels 4 and 5 and on a combo ({}: one size). sound: a key started on our Link's
    //   sound user with the look (sent as LINK_SOUND; {}: none). Both only with a look (LookOf).
    std::string_view look{};
    std::string_view look_big{};
    std::string_view sound{};
    // P2 (combos, appendix A4, coop_rogue_combos.h; upgrades magnet and swiftness, appendix A3, N5):
    //   on_ward      make: fires (on its own timer) only while our ward is up (goddess_wrath)
    //   on_ward_hit  make: fires when our ward takes a hit or goes down, cooldown_ms the least gap (ward_breaker)
    //   ward_every_ms / ward_ms: the combo's own ward, up ward_ms every ward_every_ms (x Haste), its looks ward_looks
    //                beside the ward's own start (CoopRogueEffectsLink::kWardStartKey)
    //   every_nth    iron_hide: every nth enemy hit on our Link is dropped
    bool on_ward = false;
    bool on_ward_hit = false;
    Levels ward_every_ms{};
    std::array<std::string_view, 2> ward_looks{};
    std::uint32_t every_nth = 0;
    // P2c shatter (appendix A4, build-rogue-arsenal-a4-0144): a hit of this make row's actor on an enemy that is frozen
    // now (CoopRogueCombos::Frozen: its action verb InterruptFrozen, or the Frozen condition on it) takes this percent instead of pct (0: no such rule).
    std::uint32_t frozen_pct = 0;
    // design-rogue-item-upgrades-0144 (appendix A1): an item row (Kind::item, max_level 3) names its item, its element
    // and its ON-HIT block; none of the columns above (cooldown_ms .. look) is used by it. caption: the card's one line.
    Item item = Item::none;
    Element element = Element::none;
    OnHit on_hit{};
    // build-trial-ability-abouts-0152: EVERY row's card line (RowOk). A non-item row's caption is a template the pick
    // card fills with the level it gives (CoopRogueLevel::AboutOf): {cd} cooldown_ms in s, {n} count ({s}: "s" when it
    // is not 1), {pct} pct as "150%", {+pct} pct - 100 as "+50%", {amt} amount, {amt_s} amount ms in s, {+amt} amount -
    // 100 as "+5%", {less} 100 - amount as "10%", {cut} 1000 - amount thousandths as "8%" ({cut_opt}: ", their timers
    // -N%" or nothing), {qh} amount quarter hearts, {hearts} amount hearts, {reach} amount dm in m, {ward} ward_ms in s
    // ({ward_opt}: ", then a N s ward" or nothing), {every} ward_every_ms in s, {frozen} frozen_pct as "400%", {stunned} pct x stunned_pct as "400%", {nth}
    // every_nth as "10", {foes} the most enemies the row's area takes and {area} its reach in m (CoopRogueCombos::Areas).
    // An item row's caption is plain words: AboutOf adds its on-hit numbers.
    std::string_view caption{};
    // design-rogue-weapon-upgrades-0144 W2: an effect row (item Item::effect) names the weapon row of this table whose
    // made actors' hits it acts on (OnMadeHit). Never on any other row, but a kit's bonus (kit_bombs: our own bombs' hits
    // AND Bomb Bloom's); an item row's own bomb is never a weapon row's actor, so an effect row's blast never takes an
    // effect row again (no chains).
    std::string_view of{};
    // design-trial-cool-abilities-0152 P1: a Block::area row's condition type started on each enemy of its area (the
    // game's BadCondition type: Burning 0, Frozen 1, stun 6); -1: none (an area row then needs a thing).
    int area_cond = -1;
    // design-trial-cool-abilities-0152 P2:
    //   moving_only  a fire waits while its centre (our Link, our form) stood still this frame (fire_trail; Link on
    //                Epona moves too), its timer kept ready
    //   look_gap_ms  the least gap between two of its looks (0: every fire; fire_trail: the fire at the feet once a 1 s)
    //   touch_dm     a make row's Aim::orbit copies: an enemy within this of one has area_cond started, each enemy at
    //                most once a cooldown_ms (x Haste) (boomerang_orbit; CoopRogueEffects::Touches)
    bool moving_only = false;
    std::uint32_t look_gap_ms = 0;
    //                (design-trial-momentum-0153: on a scale row, goron_tumble, within this of our rolling Link, one
    //                enemy once a cooldown_ms)
    std::uint32_t touch_dm = 0;
    // design-trial-cool-abilities-0152 P3 thunderclap: a hit of this row's made actor on an enemy that is stunned now
    // (CoopRogueCombos::Stunned) takes pct x this percent (200: twice the row's own hit; 0: no such rule).
    std::uint32_t stunned_pct = 0;
    // design-trial-six-merge-0153: a hero kit's bonus row: the kit's id (CoopRogue::MeInfo::kit; 0: no kit's). Never on
    // the pick page: its level comes with the party's.
    std::uint8_t kit = 0;
    // ... and the feat that opens this row for the pick (0: open for all).
    std::uint8_t feat = 0;
    // Every table fills a Row by field name (designated initializers): a new field can never shift another's numbers.
};

// design-rogue-item-upgrades-0144 P2 / P3 (and design-rogue-weapon-upgrades-0144 W3): a cond row of a condition type
// is live (offered) exactly when that type's in-game proof passed (coop_cond_proofs.h, ONE switch per type: PROOF
// COND0 Burning, COND1 Frozen, COND6 stun); until then a trial row (the dev command only). Rows that also wait
// on U2 (hookshot, nut, shield, Nayru's Love: a hit the game counts 0, P4) stay trial whatever the type.
constexpr bool CondLive(int type) { return CoopCondProofs::Live(type); }
// P4: a row on a hit the game counts 0 (U2) is live once PROOF ZERO passed (coop_cond_proofs.h kZeroTakeLive) and, for a
// cond row, its type's proof too; a make row (blast_hook) passes kNoCond.
inline constexpr int kNoCond = -1;
constexpr bool ZeroLive(int type) { return CoopCondProofs::kZeroTakeLive && (type == kNoCond || CondLive(type)); }
// A frost row's caption: its stun fallback (ri::CondFor: an enemy ice cannot hold is stunned) is named only once the
// stun's own proof passed (COND6), since CondFor asks the stun only then; before that, the ice-only line.
constexpr std::string_view FrostCaption(std::string_view with_stun, std::string_view ice_only) {
    return CoopCondProofs::Live(CoopCondProofs::kStun) ? with_stun : ice_only;
}
// design-cool-abilities-owner-request-0152: a wave or dome row's caption says what is really made: the bare actor's words
// come back with its switch (kBareShootableLive), until then the carrier's (CarrierOf: blasts, stun, burn).
constexpr std::string_view CarriedCaption(std::string_view bare, std::string_view carried) {
    return CoopCondProofs::kBareShootableLive ? bare : carried;
}

// Appendix A2. P0a: bomb_bloom only ("a bomb flower's blast opens at the nearest enemy": MAKE Item_Bomb + set_off,
// both ages, facts 1-3). L1 -> L5 5.0/1/150, 4.75/1/200, 4.25/1/250, 3.75/2/150, 3.5/2/200: the balance sheet's levels
// (appendix A5, tests/lichii/rogue_balance_test.cpp kSheet). The bomb's 2-life hit is rounded to whole life per hit
// (CoopRogueEffects::Scaled), so the percents are whole hits: 3, 4, 5, then 2 bombs of 3 and of 4; every level adds
// 10-45 % to the row's damage; where the count rises each bomb takes a smaller percent.
// P0b trial rows (appendix A2, cooldown s / count / pct by level); design-trial-cool-abilities-0152 P1: live by the AREA
// carrier (Carrier below: the bare wave / dome carried by bombs and conditions, the nut's area stun, the chu fuse):
//   megaton_tremor: MAKE PlayerShockWave at Link's feet; 4.0/1/100, 3.6/1/130, 3.2/1/160, 2.8/2/160, 2.4/2/200
//                   (2 = a second ring 0.4 s later); fact 11, N1.
//   dins_ember:     MAKE ExpandFireField on Link; 9.0/1/67, 8.0/1/83, 7.0/1/100, 6.0/1/117, 5.5/1/133 (sheet); fact 12,
//                   N1 (its KEY DinTrigger cast flash is P1a's key block).
//   nut_burst:      MAKE Item_DekuNut x count in a ring 2 m out; 7.0/1, 6.5/2, 6.0/3, 5.5/4, 5.0/5 (stun only: pct
//                   100 throughout); fact 14, N2. CHOICE (P0b builder): made 1 m up, so it falls and lands.
//   chu_pack:       MAKE Item_Bombchu facing the nearest enemy; 8.0/1/300, 7.0/1/350, 6.0/2/200, 5.5/2/250,
//                   5.0/3/200 (sheet); fact 14, N2.
// Numbers marked (sheet) are appendix A5's balance sheet (tests/lichii/rogue_balance_test.cpp kSheet): where the
// appendix A2 / A3 number failed an A5 assert, the sheet's number is the one; Might and Haste pass as the appendix
// has them. Nayru's Ward and Kokiri Bloom below are the sheet's too (appendix ward failed assert 4, bloom assert 1).
inline constexpr std::array kRows{
    Row{.id = "bomb_bloom", .name = "Bomb Bloom", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::make,
        .thing = "Item_Bomb", .set_off = true, .cooldown_ms = Levels{5000, 4750, 4250, 3750, 3500},
        .count = Levels{1, 1, 1, 2, 2}, .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{150, 200, 250, 150, 200},
        .ages = Ages::both, .live = true, .proof = "facts 1-3",
        .caption = "{n} bomb blast{s} at the nearest enemy every {cd}, {pct} power"},
    Row{.id = "megaton_tremor", .name = "Megaton Tremor", .kind = Kind::weapon, .max_level = kMaxLevel,
        .block = Block::make, .thing = "PlayerShockWave", .cooldown_ms = Levels{4000, 3600, 3200, 2800, 2400},
        .count = Levels{1, 1, 1, 2, 2}, .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{100, 130, 160, 160, 200},
        .ages = Ages::both, .live = true, .proof = "fact 11, N1 (P0b); live by the area carrier (P1)", .aim = Aim::at_link, .stagger_ms = 400,
        .look = "Coop_Power_Quake", .look_big = "Coop_Power_Quake_Big",
        .sound = "JumpAttack",
        .caption = CarriedCaption("{n} ground wave{s} from Link every {cd}, {pct} power",
                                   "{n} stunning ring{s} of blasts within {area} of Link every {cd}, {pct} power")},
    Row{.id = "dins_ember", .name = "Din's Ember", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::make,
        .thing = "ExpandFireField", .cooldown_ms = Levels{9000, 8000, 7000, 6000, 5500},
        .count = Levels{1, 1, 1, 1, 1}, .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{67, 83, 100, 117, 133},
        .ages = Ages::both, .live = true, .proof = "facts 12-13, N1 (P0b); live by the area carrier (P1)", .aim = Aim::at_link, .look = "DinTrigger",
        .sound = "DinFire_Shoot",
        .caption = CarriedCaption("A fire dome around Link every {cd}, {pct} power",
                                   "Sets up to {foes} enemies within {area} of Link alight every {cd}")},
    Row{.id = "nut_burst", .name = "Nut Burst", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::make,
        .thing = "Item_DekuNut", .cooldown_ms = Levels{7000, 6500, 6000, 5500, 5000}, .count = Levels{1, 2, 3, 4, 5},
        .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{100, 100, 100, 100, 100}, .ages = Ages::both, .live = true,
        .proof = "fact 14, N2 (P0b); live by the area carrier (P1)", .aim = Aim::ring, .lift_dm = 10,
        .caption = "{n} stunning Deku Nut{s} around Link every {cd}"},
    Row{.id = "chu_pack", .name = "Chu Pack", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::make,
        .thing = "Item_Bombchu", .cooldown_ms = Levels{8000, 7000, 6000, 5500, 5000}, .count = Levels{1, 1, 2, 2, 3},
        .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{300, 350, 200, 250, 200}, .ages = Ages::both, .live = true,
        .proof = "fact 14, N2 (P0b); live by the area carrier (P1)", .aim = Aim::toward_foe,
        .caption = "{n} Bombchu{s} at the nearest enemy every {cd}, {pct} power"},
    // P1a (build-rogue-arsenal-p1a): appendix A2 abilities that are Link-side (key + scale + vitals) ...
    Row{.id = "nayrus_ward", .name = "Nayru's Ward", .kind = Kind::ability, .max_level = kMaxLevel,
        .block = Block::key, .thing = "NayruLove", .cooldown_ms = Levels{14000, 13500, 13000, 12500, 12000},
        .pct = Levels{0, 0, 0, 0, 0}, .ages = Ages::both, .live = true, .proof = "facts 6-8",
        .amount = Levels{2000, 2250, 2500, 2750, 3000},
        .caption = "Nayru's Love guards Link for {amt_s} every {cd}"},
    Row{.id = "fairys_favor", .name = "Fairy's Favor", .kind = Kind::ability, .max_level = kMaxLevel,
        .block = Block::vitals, .thing = "Healing_HP", .cooldown_ms = Levels{12000, 10000, 10000, 8000, 8000},
        .ages = Ages::both, .live = true, .proof = "facts 6, 7, 10", .amount = Levels{1, 1, 2, 2, 3},
        .caption = "Heals {qh} every {cd}"},
    Row{.id = "great_fairys_gift", .name = "Great Fairy's Gift", .kind = Kind::ability, .max_level = kMaxLevel,
        .block = Block::vitals, .thing = "Healing_MP_Full", .ages = Ages::both, .live = true,
        .proof = "facts 6, 7, 10", .amount = Levels{20, 40, 60, 80, 100}, .ward_ms = Levels{0, 0, 1000, 1500, 2000},
        .caption = "Each wave gives back {amt}% magic{ward_opt}"},
    // ... and appendix A3's six proven upgrades (magnet and swiftness wait on N5: P2).
    Row{.id = "might", .name = "Goron's Might", .kind = Kind::upgrade, .max_level = kMaxLevel, .block = Block::scale,
        .pct = Levels{115, 130, 150, 170, 200}, .ages = Ages::both, .live = true, .proof = "fact 8, N3",
        .caption = "Your hits deal {+pct}"},
    Row{.id = "bloom", .name = "Kokiri Bloom", .kind = Kind::upgrade, .max_level = kMaxLevel, .block = Block::scale,
        .count = Levels{1, 1, 2, 2, 3}, .ages = Ages::both, .live = true, .proof = "facts 1, 5",
        .amount = Levels{1000, 950, 950, 900, 850},
        .caption = "Your weapons make {n} more each fire{cut_opt}"},
    Row{.id = "haste", .name = "Zora's Haste", .kind = Kind::upgrade, .max_level = kMaxLevel, .block = Block::scale,
        .ages = Ages::both, .live = true, .proof = "pure rule", .amount = Levels{920, 850, 780, 720, 650},
        .caption = "Every effect fires {cut} sooner"},
    Row{.id = "heart_vessel", .name = "Heart Vessel", .kind = Kind::upgrade, .max_level = kMaxLevel,
        .block = Block::vitals, .ages = Ages::both, .live = true, .proof = "fact 10", .amount = Levels{1, 2, 3, 4, 6},
        .caption = "Max life +{hearts}"},
    Row{.id = "magic_font", .name = "Magic Font", .kind = Kind::upgrade, .max_level = kMaxLevel,
        .block = Block::vitals, .cooldown_ms = Levels{2000, 2000, 2000, 2000, 2000}, .ages = Ages::both, .live = true,
        .proof = "fact 10", .amount = Levels{1, 2, 3, 4, 6},
        .caption = "{amt}% magic back every {cd}"},
    Row{.id = "fortitude", .name = "Hylian Fortitude", .kind = Kind::upgrade, .max_level = kMaxLevel,
        .block = Block::scale, .ages = Ages::both, .live = true, .proof = "fact 8",
        .amount = Levels{90, 80, 70, 62, 55},
        .caption = "Link takes {less} less from enemy hits"},
    // P2c (appendix A3): the two upgrades that wait on N5, built as the GUESS the brief asks for (trial: the dev command
    // arms them, the pick never offers them; each logs whether its write stuck, coop_rogue_effects_game.cpp).
    //   magnet:    amount = the reach in decimetres (3, 4.5, 6, 8, 10 m): a drop within it is put nearer Link each frame
    //   swiftness: amount = Link's ground move in percent (105 .. 125): the extra put on his place each frame
    Row{.id = "magnet", .name = "Fairy's Lure", .kind = Kind::upgrade, .max_level = kMaxLevel, .block = Block::scale,
        .ages = Ages::both, .live = false, .proof = "N5 (P2c guess)", .trial = true,
        .amount = Levels{30, 45, 60, 80, 100},
        .caption = "Drops within {reach} drift to Link"},
    Row{.id = "swiftness", .name = "Bunny's Stride", .kind = Kind::upgrade, .max_level = kMaxLevel,
        .block = Block::scale, .ages = Ages::both, .live = false, .proof = "N5 (P2c guess)", .trial = true,
        .amount = Levels{105, 110, 115, 120, 125},
        .caption = "Link runs {+amt} faster"},
    // P2 combos (appendix A4: both partners at their max level -> the next level-up offers it; it replaces both). One
    // level; the make combos' parts are in coop_rogue_combos_a/b/c.cpp (a row without parts is its own one part). A
    // combo whose block rests on an open N-line is a trial row like its partners (never offered until they prove).
    // P2a: mountain_roar, sunburst, ward_breaker, forest_ambush.
    Row{.id = "mountain_roar", .name = "Death Mountain's Roar", .kind = Kind::combo, .max_level = 1,
        .block = Block::make, .thing = "PlayerShockWave", .cooldown_ms = Levels{5000}, .count = Levels{7},
        .pct = Levels{200}, .partner_a = "bomb_bloom", .partner_b = "megaton_tremor", .live = true, .proof = "A4, N1; live by the area carrier (P1)",
        .aim = Aim::at_link, .look = "Coop_Power_Quake", .look_big = "Coop_Power_Quake_Big",
        .sound = "JumpAttack",
        .caption = CarriedCaption("{n} ground waves every {cd}, {pct} power",
                                   "Stunning blasts every {cd}, {pct} power")},
    Row{.id = "sunburst", .name = "Sunburst", .kind = Kind::combo, .max_level = 1, .block = Block::make,
        .thing = "Item_DekuNut", .cooldown_ms = Levels{6000}, .count = Levels{2}, .pct = Levels{250},
        .partner_a = "dins_ember", .partner_b = "nut_burst", .live = true, .proof = "A4, N1, N2; live by the area carrier (P1)", .aim = Aim::at_link, .look = "Coop_Power_Sun",
        .sound = "DinFire_Shoot",
        .caption = CarriedCaption("{n} blazing Deku Nuts every {cd}",
                                   "Stuns near enemies, burns others every {cd}")},
    Row{.id = "ward_breaker", .name = "Ward Breaker", .kind = Kind::combo, .max_level = 1, .block = Block::make,
        .thing = "PlayerShockWave", .cooldown_ms = Levels{400}, .count = Levels{1}, .pct = Levels{200},
        .partner_a = "nayrus_ward", .partner_b = "megaton_tremor", .live = true, .proof = "A4, N1; live by the area carrier (P1)", .aim = Aim::at_link,
        .ward_ms = Levels{3000}, .look = "Coop_Power_Quake", .look_big = "Coop_Power_Quake_Big",
        .sound = "JumpAttack", .on_ward_hit = true,
        .ward_every_ms = Levels{12000},
        .caption = CarriedCaption("A {ward} ward every {every}, quakes when hit",
                                   "{ward} ward every {every}, stun blasts if hit")},
    Row{.id = "forest_ambush", .name = "Forest Ambush", .kind = Kind::combo, .max_level = 1, .block = Block::make,
        .thing = "Item_DekuNut", .cooldown_ms = Levels{5000}, .count = Levels{10}, .pct = Levels{200},
        .partner_a = "nut_burst", .partner_b = "bomb_bloom", .live = true, .proof = "A4, N2; live by the area carrier (P1)", .aim = Aim::ring,
        .caption = "{n} Deku Nuts ring Link every {cd}"},
    // P2b: chu_stampede, fairy_fountain, embrace.
    //   chu_stampede: haste L5's timers stay on every effect (amount, thousandths: the Link side's, as blazing_stride's).
    Row{.id = "chu_stampede", .name = "Chu Stampede", .kind = Kind::combo, .max_level = 1, .block = Block::make,
        .thing = "Item_Bombchu", .cooldown_ms = Levels{4000}, .count = Levels{5}, .pct = Levels{200},
        .partner_a = "chu_pack", .partner_b = "haste", .live = true, .proof = "A4, N2; live by the area carrier (P1)",
        .aim = Aim::toward_foe, .amount = Levels{650},
        .caption = "{n} Bombchus every {cd}; effects fire {cut} sooner"},
    Row{.id = "fairy_fountain", .name = "Fountain's Blessing", .kind = Kind::combo, .max_level = 1,
        .block = Block::vitals, .thing = "Healing_HP", .cooldown_ms = Levels{4000}, .partner_a = "fairys_favor",
        .partner_b = "great_fairys_gift", .live = true, .proof = "A4 (facts 6, 7, 10)", .amount = Levels{1},
        .ward_ms = Levels{500},
        .caption = "Heals {qh} every {cd}, {ward} ward"},
    Row{.id = "embrace", .name = "Great Fairy's Embrace", .kind = Kind::combo, .max_level = 1,
        .block = Block::vitals, .thing = "Healing_HP_Full", .partner_a = "fairys_favor", .partner_b = "heart_vessel",
        .live = true, .proof = "A4 (facts 6-8, 10)", .amount = Levels{6}, .ward_ms = Levels{3000},
        .caption = "Once a wave a killing blow leaves 3 hearts"},
    // P2c: goddess_wrath, iron_hide (shatter and its partner ice_arrow: at the end of the table, so no id above moves).
    Row{.id = "goddess_wrath", .name = "Wrath of the Three", .kind = Kind::combo, .max_level = 1,
        .block = Block::make, .thing = "ExpandFireField", .cooldown_ms = Levels{1500}, .count = Levels{1},
        .pct = Levels{133}, .partner_a = "dins_ember", .partner_b = "nayrus_ward", .live = true, .proof = "A4, N1; live by the area carrier (P1)",
        .aim = Aim::at_link, .ward_ms = Levels{3000}, .look = "DinTrigger",
        .sound = "DinFire_Shoot", .on_ward = true,
        .ward_every_ms = Levels{12000}, .ward_looks = {"FaroreTrigger"},
        .caption = CarriedCaption("A {ward} ward every {every} with fire domes",
                                   "A {ward} ward every {every}, burns near foes")},
    Row{.id = "iron_hide", .name = "Iron Knuckle's Hide", .kind = Kind::combo, .max_level = 1, .block = Block::scale,
        .pct = Levels{230}, .partner_a = "fortitude", .partner_b = "might", .live = true, .proof = "A4 (fact 8)",
        .amount = Levels{40}, .every_nth = 10,
        .caption = "Hits {+pct}, hurt -{less}, 1 in {nth} blocked"},
    // P2c shatter (DESIGN QUESTION rogue-arsenal answered 08:17 UTC 12-16, build-rogue-arsenal-a4-0144). Appended last:
    // the levelup ids are the index + 1, so every row above keeps its id.
    //   ice_arrow: the granted Ice Arrow item as a row of this table (design fact 15: elemental arrows stay REAL ITEMS
    //              on the bow's own button; the pick gives the item, coop_rogue_grants kGrantIceArrow). Its levels are
    //              a SCALE like Might: pct = our Link's own hits on a FROZEN enemy (CHOICE 110 .. 175). Adult only (the
    //              bow's age, as the Bow grant). Live: the gift is the game's own item flags; the frozen read logs
    //              itself ("rogue: frozen read: ...") so the owner's logs prove it.
    //   shatter:   megaton_tremor + ice_arrow at max -> the tremor (megaton_tremor L5's own numbers) whose hit on a
    //              frozen enemy takes pct 400 (appendix A4). A trial row while megaton_tremor is one (N1).
    Row{.id = "ice_arrow", .name = "Ice Arrows", .kind = Kind::upgrade, .max_level = kMaxLevel, .block = Block::scale,
        .pct = Levels{110, 120, 135, 150, 175}, .ages = Ages::adult, .live = true,
        .proof = "fact 15 (the item); the frozen read (A4 shatter)",
        .caption = "Ice Arrows: your hits on frozen enemies {+pct}"},
    Row{.id = "shatter", .name = "Frostbreak", .kind = Kind::combo, .max_level = 1, .block = Block::make,
        .thing = "PlayerShockWave", .cooldown_ms = Levels{2400}, .count = Levels{2}, .pct = Levels{200},
        .partner_a = "megaton_tremor", .partner_b = "ice_arrow", .live = true, .proof = "A4, N1 + the frozen read; live by the area carrier (P1)",
        .aim = Aim::at_link, .stagger_ms = 400, .look = "Coop_Power_Quake", .look_big = "Coop_Power_Quake_Big",
        .sound = "JumpAttack", .frozen_pct = 400,
        .caption = CarriedCaption("{n} waves every {cd}; {frozen} to frozen foes",
                                   "{n} blast rings every {cd}; {frozen} to frozen")},
    // design-rogue-item-upgrades-0144 (appendix A2): the item rows, appended last (no id above moves). Every number is
    // the appendix's CHOICE (balance). LIVE: the on-hit blocks P1a proves by code (scale, make); TRIAL: a row whose
    // proof is open (U10 / U1: a condition started by its request bit; U2: a hit the game counts 0; N1: the arsenal's
    // made tremor / dome): `/rogue item <id> [level]` arms it (dev switch) and its lines answer the check.
    Row{.id = "razor_boomerang", .name = "Razor Boomerang", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = true, .proof = "facts 1, 6, 10; U5", .item = Item::boomerang, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{250, 400, 600}, .chance = Levels{100, 100, 100}},
        .caption = "It stuns and bites: its hits take more"},
    Row{.id = "frost_boomerang", .name = "Frost Boomerang", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(1), .proof = "U10: PROOF COND1 (P2)", .trial = !CondLive(1),
        .item = Item::boomerang, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{40, 70, 100}, .cond_type = 1},
        .caption = FrostCaption("What it strikes freezes (or is stunned)",
                                 "What it strikes freezes solid")},
    Row{.id = "flame_boomerang", .name = "Flame Boomerang", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(0), .proof = "U10, U1: PROOF COND0 (P3)", .trial = !CondLive(0),
        .item = Item::boomerang, .element = Element::flame,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{40, 70, 100}, .cond_type = 0},
        .caption = "What it strikes bursts into flame"},
    Row{.id = "storm_boomerang", .name = "Storm Boomerang", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(6), .proof = "U10: PROOF COND6 (P3)", .trial = !CondLive(6),
        .item = Item::boomerang, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{40, 70, 100}, .cond_type = 6},
        .caption = "What it strikes is stunned"},
    Row{.id = "keen_arrows", .name = "Hawkeye Arrows", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "facts 6, 10", .item = Item::bow, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{150, 200, 250}, .chance = Levels{100, 100, 100}},
        .caption = "Arrows strike harder"},
    Row{.id = "bomb_arrows", .name = "Bomb Arrows", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "facts 6, 9, 11", .item = Item::bow, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{34, 67, 100}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true},
        .caption = "A bomb blast opens where an arrow strikes"},
    Row{.id = "frost_arrows", .name = "Frost Fletching", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = CondLive(1), .proof = "U10: PROOF COND1 (P2)", .trial = !CondLive(1),
        .item = Item::bow, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{20, 35, 50}, .cond_type = 1},
        .caption = FrostCaption("Any arrow may freeze (or stun what ice can't hold)",
                                 "Any arrow may freeze")},
    Row{.id = "blast_seeds", .name = "Blast Seeds", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = true, .proof = "facts 6, 9, 11", .item = Item::slingshot, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{20, 35, 50}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true},
        .caption = "A seed's strike may burst into a blast"},
    Row{.id = "frost_seeds", .name = "Frost Seeds", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(1), .proof = "U10: PROOF COND1 (P2)", .trial = !CondLive(1),
        .item = Item::slingshot, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{20, 35, 50}, .cond_type = 1},
        .caption = FrostCaption("A seed may freeze (or stun what ice can't hold)",
                                 "A seed's strike may freeze")},
    Row{.id = "twin_blast", .name = "Twin Blast", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "facts 6, 9 (Runner bombs never chain)", .item = Item::bombs, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{100, 100, 100}, .count = Levels{1, 2, 3}, .thing = "Item_Bomb", .set_off = true, .delay_ms = 500, .ring_dm = 20},
        .caption = "Each blast that hits sets off more around it"},
    Row{.id = "frost_bombs", .name = "Frost Bombs", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(1), .proof = "U10: PROOF COND1 (P2)", .trial = !CondLive(1),
        .item = Item::bombs, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{50, 75, 100}, .cond_type = 1},
        .caption = FrostCaption("Enemies caught in a blast freeze (or are stunned)",
                                 "Enemies caught in a blast freeze")},
    Row{.id = "spin_burst", .name = "Spin Burst", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "facts 7, 9", .item = Item::sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{100, 100, 100}, .count = Levels{1, 2, 3}, .spin_only = true, .thing = "Item_Bomb", .set_off = true},
        .caption = "A spin attack sets off a blast on what it strikes"},
    Row{.id = "frost_blade", .name = "Frost Blade", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(1), .proof = "U10: PROOF COND1 (P2)", .trial = !CondLive(1),
        .item = Item::sword, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{10, 20, 30}, .cond_type = 1},
        .caption = FrostCaption("A sword hit may freeze (or stun what ice can't hold)",
                                 "A sword strike may freeze")},
    Row{.id = "flame_blade", .name = "Flame Blade", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(0), .proof = "U10, U1: PROOF COND0 (P3)", .trial = !CondLive(0),
        .item = Item::sword, .element = Element::flame,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{10, 20, 30}, .cond_type = 0},
        .caption = "A sword strike may set the enemy alight"},
    Row{.id = "storm_blade", .name = "Storm Blade", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(6), .proof = "U10: PROOF COND6 (P3)", .trial = !CondLive(6),
        .item = Item::sword, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{10, 20, 30}, .cond_type = 6},
        .caption = "A sword strike may stun"},
    Row{.id = "heavy_hammer", .name = "Titan's Hammer", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "facts 7, 10", .item = Item::hammer, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{150, 200, 300}, .chance = Levels{100, 100, 100}},
        .caption = "Hammer blows take far more"},
    Row{.id = "frost_hammer", .name = "Glacier Hammer", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = CondLive(1), .proof = "U10: PROOF COND1 (P2)", .trial = !CondLive(1),
        .item = Item::hammer, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{40, 70, 100}, .cond_type = 1},
        .caption = FrostCaption("A hammer blow freezes (or stuns what ice can't hold)",
                                 "A hammer blow freezes")},
    Row{.id = "quake_hammer", .name = "Quake Hammer", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "arsenal fact 11, N1; live by the area carrier (P1)", .item = Item::hammer, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{100, 100, 100}, .count = Levels{1, 1, 2}, .thing = "PlayerShockWave"},
        .caption = CarriedCaption("A hammer blow sends the hammer's ground wave out",
                                   "A hammer blow blasts and stuns enemies around it")},
    Row{.id = "ember_stick", .name = "Ember Stick", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(0), .proof = "U10, U1: PROOF COND0 (P3)", .trial = !CondLive(0),
        .item = Item::stick, .element = Element::flame,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{20, 35, 50}, .cond_type = 0},
        .caption = "The stick's strike may set the enemy alight"},
    Row{.id = "blast_hook", .name = "Blast Hook", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = ZeroLive(kNoCond), .proof = "U2 (P4)", .trial = !ZeroLive(kNoCond), .item = Item::hookshot, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{100, 100, 100}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true, .cooldown_ms = Levels{4000, 3000, 2000}},
        .caption = "The tip blows up where it bites"},
    Row{.id = "storm_hook", .name = "Lightning Chain", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = ZeroLive(6), .proof = "U2, U10, U1 (P4)", .trial = !ZeroLive(6), .item = Item::hookshot, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{50, 75, 100}, .cond_type = 6},
        .caption = "The bitten enemy is stunned"},
    Row{.id = "frost_hook", .name = "Frost Chain", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = ZeroLive(1), .proof = "U2, U10 (P4)", .trial = !ZeroLive(1), .item = Item::hookshot, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{50, 75, 100}, .cond_type = 1},
        .caption = FrostCaption("The bitten enemy freezes (or is stunned)",
                                 "The bitten enemy freezes")},
    Row{.id = "thunder_nut", .name = "Thunder Nut", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = ZeroLive(6), .proof = "U2, U10, U1 (P4)", .trial = !ZeroLive(6), .item = Item::nuts, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{50, 75, 100}, .cond_type = 6},
        .caption = "A nut's flash stuns again"},
    Row{.id = "frost_guard", .name = "Frost Guard", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = ZeroLive(1), .proof = "U2, U10 (P4)", .trial = !ZeroLive(1), .item = Item::shield, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{30, 60, 100}, .cond_type = 1, .on_attacker = true},
        .caption = "An enemy striking the raised shield freezes"},
    Row{.id = "dins_inferno", .name = "Din's Inferno", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(0), .proof = "U10, U1: PROOF COND0 (P3)", .trial = !CondLive(0),
        .item = Item::dins_fire, .element = Element::flame,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{50, 75, 100}, .cond_type = 0},
        .caption = "Enemies the dome strikes keep burning"},
    Row{.id = "dins_echo", .name = "Din's Echo", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "arsenal fact 12, N1; live by the area carrier (P1)", .item = Item::dins_fire, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{100, 100, 100}, .count = Levels{1, 1, 1}, .thing = "ExpandFireField", .delay_ms = 1000},
        .caption = CarriedCaption("A second dome swells after the first",
                                   "Din's Fire leaps to enemies near what it strikes")},
    Row{.id = "nayrus_rebuke", .name = "Nayru's Rebuke", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = ZeroLive(1), .proof = "U2, U10 (P4)", .trial = !ZeroLive(1), .item = Item::nayrus_love, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{50, 75, 100}, .cond_type = 1, .on_attacker = true},
        .caption = "Enemies striking Link while Nayru's Love is up freeze"},
    // design-rogue-weapon-upgrades-0144 section 4 (W1a): the held weapons' own rows, appended last. Every number is the
    // design's CHOICE; each SCALE level adds at least +1 life on the weapon's plain hit (W1 base hits, W2 whole life).
    // The make rows' blast at sword's reach: WU2 (if it staggers our Link, they go trial).
    Row{.id = "kokiri_edge", .name = "Forest Edge", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = true, .proof = "weapon W1, W2, W5", .item = Item::kokiri_sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{200, 300, 400}, .chance = Levels{100, 100, 100}},
        .caption = "The Kokiri Sword cuts deeper"},
    Row{.id = "master_edge", .name = "Sage's Edge", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "weapon W1, W2, W5", .item = Item::master_sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{150, 200, 250}, .chance = Levels{100, 100, 100}},
        .caption = "The Master Sword cuts deeper"},
    Row{.id = "great_edge", .name = "Goron Temper", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "weapon W1, W2, W5", .item = Item::great_sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{125, 150, 175}, .chance = Levels{100, 100, 100}},
        .caption = "The two-handed sword cuts deeper"},
    Row{.id = "finisher_edge", .name = "Final Cut", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "weapon W3, WU1", .item = Item::sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{200, 300, 400}, .chance = Levels{100, 100, 100}, .finisher_only = true},
        .caption = "The last strike of a combo hits far harder"},
    Row{.id = "spin_edge", .name = "Whirling Blade", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "weapon W3, WU1", .item = Item::sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{200, 300, 400}, .chance = Levels{100, 100, 100}, .spin_only = true},
        .caption = "A spin attack hits far harder"},
    Row{.id = "finish_blast", .name = "Blast Finish", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "weapon W3, W8; WU1, WU2", .item = Item::sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{34, 67, 100}, .count = Levels{1, 1, 1}, .finisher_only = true, .thing = "Item_Bomb", .set_off = true},
        .caption = "The last strike of a combo may set off a blast"},
    Row{.id = "blast_hammer", .name = "Volcano Hammer", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = true, .proof = "weapon W8; WU2", .item = Item::hammer, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{50, 75, 100}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true},
        .caption = "A hammer blow may set off a blast"},
    Row{.id = "stick_edge", .name = "Heartwood Stick", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = true, .proof = "weapon W1, W2", .item = Item::stick, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{150, 200, 300}, .chance = Levels{100, 100, 100}},
        .caption = "The Deku Stick hits harder"},
    Row{.id = "blast_stick", .name = "Powder Stick", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = true, .proof = "weapon W8; WU2", .item = Item::stick, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{34, 50, 67}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true},
        .caption = "A stick's strike may set off a blast"},
    Row{.id = "hard_seeds", .name = "Stone Seeds", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = true, .proof = "weapon W1, W2", .item = Item::slingshot, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{200, 300, 400}, .chance = Levels{100, 100, 100}},
        .caption = "Seeds strike harder"},
    Row{.id = "heavy_bombs", .name = "Goron Powder", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "weapon W1, W2", .item = Item::bombs, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{150, 200, 300}, .chance = Levels{100, 100, 100}},
        .caption = "Your bombs blast harder"},
    // design-rogue-weapon-upgrades-0144 section 4 (W2): Bomb Bloom's own upgrades and the trial weapons' (effect rows,
    // .of the weapon row whose made actors' hits they act on; live only while that row is). Order on a made hit:
    // the row's pct, then these SCALE rows, then Might. bloom_echo: once per bomb, 400 ms after the hit.
    Row{.id = "bloom_powder", .name = "Big Bloom", .kind = Kind::item, .max_level = 2, .ages = Ages::both,
        .live = true, .proof = "weapon W9", .item = Item::effect, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{125, 150}, .chance = Levels{100, 100}},
        .caption = "Bomb Bloom blasts harder", .of = "bomb_bloom"},
    Row{.id = "bloom_echo", .name = "Second Bloom", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "weapon W9; facts 6, 9 (Runner bombs never chain)", .item = Item::effect,
        .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{34, 67, 100}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true, .delay_ms = 400},
        .caption = "What Bomb Bloom hits may blast again", .of = "bomb_bloom"},
    Row{.id = "ember_heart", .name = "Din's Fury", .kind = Kind::item, .max_level = 2, .ages = Ages::both,
        .live = true, .proof = "weapon W9; arsenal N1; live by the area carrier (P1)", .item = Item::effect, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{125, 150}, .chance = Levels{100, 100}},
        .caption = CarriedCaption("Din's Ember burns hotter",
                                   "Din's Ember reaches farther and more enemies"), .of = "dins_ember"},
    Row{.id = "chu_powder", .name = "Chu Fury", .kind = Kind::item, .max_level = 2, .ages = Ages::both,
        .live = true, .proof = "weapon W9; arsenal N2; live by the area carrier (P1)", .item = Item::effect, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{125, 150}, .chance = Levels{100, 100}},
        .caption = "Your Bombchus blast harder", .of = "chu_pack"},
    Row{.id = "aftershock", .name = "Aftershock", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = true, .proof = "weapon W9; arsenal N1; live by the area carrier (P1)", .item = Item::effect, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::make, .chance = Levels{25, 50, 75}, .count = Levels{1, 1, 1}, .thing = "Item_Bomb", .set_off = true},
        .caption = "What the tremor hits may blast", .of = "megaton_tremor"},
    // design-rogue-weapon-upgrades-0144 section 4 (W3): the weapons' element rows and Bomb Bloom's, live with their
    // condition type's proof (CondLive; trial until then). One element per family (per .of for Bomb Bloom's rows).
    Row{.id = "flame_hammer", .name = "Lava Hammer", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = CondLive(0), .proof = "weapon W3; U10, U1: PROOF COND0", .trial = !CondLive(0),
        .item = Item::hammer, .element = Element::flame,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{40, 70, 100}, .cond_type = 0},
        .caption = "A hammer blow sets the enemy alight"},
    Row{.id = "storm_hammer", .name = "Thunder Hammer", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = CondLive(6), .proof = "weapon W3; U10: PROOF COND6", .trial = !CondLive(6),
        .item = Item::hammer, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{40, 70, 100}, .cond_type = 6},
        .caption = "A hammer blow stuns the enemy"},
    Row{.id = "frost_stick", .name = "Frostwood Stick", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(1), .proof = "weapon W3; U10: PROOF COND1", .trial = !CondLive(1),
        .item = Item::stick, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{20, 35, 50}, .cond_type = 1},
        .caption = FrostCaption("A stick hit may freeze (or stun what ice can't hold)",
                                 "The stick's strike may freeze")},
    Row{.id = "storm_arrows", .name = "Storm Fletching", .kind = Kind::item, .max_level = 3, .ages = Ages::adult,
        .live = CondLive(6), .proof = "weapon W3; U10: PROOF COND6", .trial = !CondLive(6),
        .item = Item::bow, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{20, 35, 50}, .cond_type = 6},
        .caption = "An arrow may stun what it strikes"},
    Row{.id = "storm_seeds", .name = "Storm Seeds", .kind = Kind::item, .max_level = 3, .ages = Ages::child,
        .live = CondLive(6), .proof = "weapon W3; U10: PROOF COND6", .trial = !CondLive(6),
        .item = Item::slingshot, .element = Element::storm,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{20, 35, 50}, .cond_type = 6},
        .caption = "A seed may stun what it strikes"},
    Row{.id = "frost_bloom", .name = "Frost Bloom", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(1), .proof = "weapon W3, W9; U10: PROOF COND1", .trial = !CondLive(1),
        .item = Item::effect, .element = Element::frost,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{30, 50, 70}, .cond_type = 1},
        .caption = FrostCaption("Bomb Bloom may freeze (or stun) what it hits",
                                 "Bomb Bloom may freeze what it hits"), .of = "bomb_bloom"},
    Row{.id = "flame_bloom", .name = "Fire Bloom", .kind = Kind::item, .max_level = 3, .ages = Ages::both,
        .live = CondLive(0), .proof = "weapon W3, W9; U10, U1: PROOF COND0", .trial = !CondLive(0),
        .item = Item::effect, .element = Element::flame,
        .on_hit = OnHit{.block = HitBlock::cond, .chance = Levels{30, 50, 70}, .cond_type = 0},
        .caption = "Bomb Bloom may set alight what it hits", .of = "bomb_bloom"},
    // design-trial-cool-abilities-0152 P2 (section 3 table; 5 levels each): the new rows, APPENDED after the item rows
    // (the levelup ids are the index + 1, so no id above moves). The area rows: the look on our Link, then the
    // condition (spin_tempest: and a bomb set off) on the enemies within radius_dm, nearest first, at most count
    // (Carrier); a condition row has no hit of its own (pct 100: the game's, balance sheet base 0). Each is live by its
    // condition type's proof (CondLive: one switch per type); fairy_guardian stays trial (N6, the owner's hand list).
    // spin_tempest's percents are the balance sheet's (the design's 100 .. 180 fail its 10-45 % a level rule: the
    // bomb's 2-life hit is rounded to whole life): whole hits of 5, 3, 4, 3, 3 on 1, 2, 2, 3, 4 enemies.
    // CHOICE (P2 builder): weapons for every Runner row (the pick's weapon slots are the Runner's four), farores_step
    // an ability (a Link-side row as nayrus_ward).
    Row{.id = "storm_call", .name = "Storm Call", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::area,
        .cooldown_ms = Levels{6000, 5500, 5000, 4500, 4000}, .count = Levels{2, 3, 4, 5, 6},
        .radius_dm = Levels{40, 45, 50, 55, 60}, .pct = Levels{100, 100, 100, 100, 100}, .ages = Ages::both,
        .live = CondLive(6), .proof = "cool-abilities F6, F7: PROOF COND6", .trial = !CondLive(6),
        .look = "Coop_Power_Storm", .look_big = "Coop_Power_Storm_Big",
        .sound = "Condition_ElectricShock", .caption = "Stuns up to {foes} foes within {area} every {cd}", .area_cond = 6},
    Row{.id = "frost_nova", .name = "Frost Nova", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::area,
        .cooldown_ms = Levels{10000, 9500, 9000, 8000, 7000}, .count = Levels{3, 4, 5, 6, 8},
        .radius_dm = Levels{35, 40, 45, 50, 55}, .pct = Levels{100, 100, 100, 100, 100}, .ages = Ages::both,
        .live = CondLive(1), .proof = "cool-abilities F6, F7: PROOF COND1", .trial = !CondLive(1),
        .look = "Coop_Power_Frost", .look_big = "Coop_Power_Frost_Big",
        .sound = "Condition_Frozen", .caption = "Freezes up to {foes} foes within {area} every {cd}", .area_cond = 1},
    Row{.id = "fire_trail", .name = "Fire Trail", .kind = Kind::weapon, .max_level = kMaxLevel, .block = Block::area,
        .cooldown_ms = Levels{500, 500, 500, 500, 500}, .count = Levels{2, 2, 3, 3, 4},
        .radius_dm = Levels{25, 25, 30, 30, 35}, .pct = Levels{100, 100, 100, 100, 100}, .ages = Ages::both,
        .live = CondLive(0), .proof = "cool-abilities F6, F7: PROOF COND0", .trial = !CondLive(0),
        .look = "Coop_Power_FireFeet", .look_big = "Coop_Power_FireFeet_Big",
        .caption = "On the move, sets up to {foes} foes within {area} alight", .area_cond = 0,
        .moving_only = true, .look_gap_ms = 1000},
    Row{.id = "spin_tempest", .name = "Spin Tempest", .kind = Kind::weapon, .max_level = kMaxLevel,
        .block = Block::area, .thing = "Item_Bomb", .set_off = true, .cooldown_ms = Levels{8000, 7500, 7000, 6500, 6000},
        .count = Levels{1, 2, 2, 3, 4}, .radius_dm = Levels{30, 30, 35, 35, 40}, .pct = Levels{250, 150, 200, 150, 150},
        .ages = Ages::both, .live = CondLive(6), .proof = "cool-abilities F5, F6, F7: PROOF COND6",
        .trial = !CondLive(6), .look = "Coop_Power_Spin", .look_big = "Coop_Power_Spin_Big",
        .sound = "RotationCut_ChargeFull",
        .caption = "Blasts and stuns {n} foe{s} within {area} every {cd}, {pct} power", .area_cond = 6},
    // farores_step: one enemy hit on our Link dropped once a cooldown_ms (x Haste), then a ward_ms ward and the game's
    // FaroreTrigger look (CoopRogueEffectsLink::kStepKey; the Life step drops the hit, as iron_hide's).
    Row{.id = "farores_step", .name = "Farore's Step", .kind = Kind::ability, .max_level = kMaxLevel,
        .block = Block::scale, .cooldown_ms = Levels{12000, 11000, 10000, 9000, 8000}, .ages = Ages::both,
        .live = true, .proof = "cool-abilities F7 (FaroreTrigger); fact 8 (the Life step)",
        .ward_ms = Levels{1000, 1000, 1250, 1250, 1500}, .caption = "Dodges one hit every {cd}, then a {ward} ward"},
    // boomerang_orbit: the pack's boomerang model (CoopShot_Boomerang: no hit of its own) circling Link; a touch stuns.
    // CHOICE (P2 builder): 0.8 m up (Link's waist; at his feet it would run in the ground), the touch measured from
    // the ground under it. Every screen draws it from its owner's picks (CoopRogueEffects::CirclesOf); the stun is synced as every condition.
    Row{.id = "boomerang_orbit", .name = "Boomerang Orbit", .kind = Kind::weapon, .max_level = kMaxLevel,
        .block = Block::make, .thing = "CoopShot_Boomerang", .cooldown_ms = Levels{3000, 2750, 2500, 2250, 2000},
        .count = Levels{1, 1, 2, 2, 3}, .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{100, 100, 100, 100, 100},
        .ages = Ages::both, .live = CondLive(6), .proof = "cool-abilities F6, F9: PROOF COND6", .aim = Aim::orbit,
        .lift_dm = 8, .trial = !CondLive(6), .caption = "{n} boomerang{s} circle Link, stunning foes they touch", .area_cond = 6,
        .touch_dm = 10},
    // fairy_guardian (TRIAL, N6: whether the bare Obj_Fairy runs and heals by itself on touch is not proven): the
    // game's fairy circling Link 1.2 m up; the heal is the Link side's own (amount quarter hearts every cooldown_ms,
    // as fairys_favor). Its actor is made only while we play alone (coop_rogue_effects_game.cpp): in a session the drop
    // sync would take an Obj_Fairy for our own roll and share it; there the heal alone goes on while it is trial.
    Row{.id = "fairy_guardian", .name = "Fairy Guardian", .kind = Kind::weapon, .max_level = kMaxLevel,
        .block = Block::make, .thing = "Obj_Fairy", .cooldown_ms = Levels{15000, 13500, 12000, 10500, 9000},
        .count = Levels{1, 1, 1, 1, 1}, .radius_dm = Levels{0, 0, 0, 0, 0}, .pct = Levels{100, 100, 100, 100, 100},
        .ages = Ages::both, .live = false, .proof = "cool-abilities F11, N6", .aim = Aim::orbit, .lift_dm = 12,
        .trial = true, .amount = Levels{1, 1, 2, 2, 3}, .caption = "A fairy circles Link, healing {qh} every {cd}"},
    // design-trial-cool-abilities-0152 P3 (section 3 "New combos"), appended last: area rows, each at least what BOTH
    // partners gave at level 5. avalanche / thunderclap: count is the enemies the condition takes; their bombs are the
    // row's parts (coop_rogue_combos_c.cpp), made a moment after the condition so that the blasts find it on them.
    //   avalanche:      frost_nova L5's ring (8 enemies, 5.5 m) on bomb_bloom L5's timer with its 2 bombs of 200 %;
    //                   400 % on a frozen enemy (as shatter).
    //   thunderclap:    storm_call L5's stun (6 enemies, 6 m) on megaton_tremor L5's timer with its 2 rings of 200 %;
    //                   twice that on a stunned enemy.
    //   blazing_stride: fire_trail, on up to 5 enemies; haste L5's timers stay (amount, thousandths: the Link side's, as
    //                   iron_hide keeps might's and fortitude's), else the pick would slow every other effect.
    Row{.id = "avalanche", .name = "Avalanche", .kind = Kind::combo, .max_level = 1, .block = Block::area,
        .thing = "Item_Bomb", .set_off = true, .cooldown_ms = Levels{3500}, .count = Levels{8},
        .radius_dm = Levels{55}, .pct = Levels{200}, .partner_a = "frost_nova", .partner_b = "bomb_bloom",
        .live = CondLive(1), .proof = "cool-abilities F5, F6, F7: PROOF COND1", .trial = !CondLive(1),
        .look = "Coop_Power_Frost", .look_big = "Coop_Power_Frost_Big",
        .sound = "Condition_Frozen", .frozen_pct = 400,
        .caption = "Freezes {foes} foes, {frozen} blasts every {cd}", .area_cond = 1},
    Row{.id = "thunderclap", .name = "Thunderclap", .kind = Kind::combo, .max_level = 1, .block = Block::area,
        .thing = "Item_Bomb", .set_off = true, .cooldown_ms = Levels{2400}, .count = Levels{6},
        .radius_dm = Levels{60}, .pct = Levels{200}, .partner_a = "storm_call", .partner_b = "megaton_tremor",
        .live = CondLive(6), .proof = "cool-abilities F5, F6, F7: PROOF COND6", .trial = !CondLive(6),
        .look = "Coop_Power_Storm", .look_big = "Coop_Power_Storm_Big",
        .sound = "Condition_ElectricShock",
        .caption = "Stuns {foes} foes, {stunned} blasts every {cd}", .area_cond = 6,
        .stunned_pct = 200},
    Row{.id = "blazing_stride", .name = "Blazing Stride", .kind = Kind::combo, .max_level = 1, .block = Block::area,
        .cooldown_ms = Levels{500}, .count = Levels{5}, .radius_dm = Levels{35}, .pct = Levels{100},
        .partner_a = "fire_trail", .partner_b = "haste", .live = CondLive(0),
        .proof = "cool-abilities F6, F7: PROOF COND0", .trial = !CondLive(0), .amount = Levels{650},
        .look = "Coop_Power_FireFeet", .look_big = "Coop_Power_FireFeet_Big",
        .caption = "Moving burns {foes} foes; effects fire {cut} sooner", .area_cond = 0,
        .moving_only = true, .look_gap_ms = 1000},
    // design-trial-momentum-0153 P2, appended last (coop_rogue_momentum.h; the rows' order: design-trial-six-merge-0153):
    //   goron_tumble: the enemy our Link's roll passes within touch_dm has area_cond started, one enemy once a cooldown_ms
    //                 (x Haste); in a session its owner's game starts it, as every touch.
    //   full_stride:  amount ms after reaching the top of Momentum every make row makes one more a fire.
    //   sure_footing: a hit takes amount levels of Momentum, not all.
    Row{.id = "goron_tumble", .name = "Goron Tumble", .kind = Kind::ability, .max_level = kMaxLevel,
        .block = Block::scale, .cooldown_ms = Levels{3000, 2600, 2200, 1800, 1500}, .ages = Ages::both,
        .live = CondLive(6), .proof = "momentum 2 (Rolling); cool-abilities F6: PROOF COND6", .trial = !CondLive(6),
        .caption = "Rolling into a foe stuns it, once every {cd}", .area_cond = 6, .touch_dm = 10},
    Row{.id = "full_stride", .name = "Full Stride", .kind = Kind::upgrade, .max_level = 3, .block = Block::scale,
        .ages = Ages::both, .live = true, .proof = "momentum 2 (Tune)", .amount = Levels{3000, 5000, 8000},
        .caption = "At full Momentum, weapons make 1 more for {amt_s}"},
    Row{.id = "sure_footing", .name = "Sure Footing", .kind = Kind::upgrade, .max_level = 3, .block = Block::scale,
        .ages = Ages::both, .live = true, .proof = "momentum 2 (the Life step)", .amount = Levels{4, 3, 2},
        .caption = "A hit costs {amt} levels of Momentum, not all"},
    // design-trial-six-merge-0153, appended last in the merge's one order.
    //   kit_*:   design-trial-hero-kits-0153, a kit's bonus row: 110 .. 150 % on one item's hits (coop_rogue_items.h Scale
    //            carries the parts of a life a small hit leaves, so each level counts); kit_magic magic back. Live, never
    //            offered (coop_rogue_level.cpp Weight): KitRows gives them.
    //   power_*: STUBS, trial rows (never offered; the dev command arms them) whose numbers are their design's; their
    //            phase fills its own lines and makes them live.
    Row{.id = "kit_sword", .name = "Sword Kit", .kind = Kind::item, .max_level = kMaxLevel, .ages = Ages::both,
        .live = true, .proof = "hero-kits P2 (KitRows)", .item = Item::sword, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{110, 120, 130, 140, 150}, .chance = Levels{100, 100, 100, 100, 100}},
        .caption = "Your kit: sword hits take more", .kit = 1},
    Row{.id = "kit_seeds", .name = "Slingshot Kit", .kind = Kind::item, .max_level = kMaxLevel, .ages = Ages::child,
        .live = true, .proof = "hero-kits P2 (KitRows)", .item = Item::slingshot, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{110, 120, 130, 140, 150}, .chance = Levels{100, 100, 100, 100, 100}},
        .caption = "Your kit: seeds take more", .kit = 2},
    Row{.id = "kit_arrows", .name = "Bow Kit", .kind = Kind::item, .max_level = kMaxLevel, .ages = Ages::adult,
        .live = true, .proof = "hero-kits P2 (KitRows)", .item = Item::bow, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{110, 120, 130, 140, 150}, .chance = Levels{100, 100, 100, 100, 100}},
        .caption = "Your kit: arrows take more", .kit = 2},
    Row{.id = "kit_bombs", .name = "Bomb Kit", .kind = Kind::item, .max_level = kMaxLevel, .ages = Ages::both,
        .live = true, .proof = "hero-kits P2 (KitRows)", .item = Item::bombs, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{110, 120, 130, 140, 150}, .chance = Levels{100, 100, 100, 100, 100}},
        .caption = "Your kit: bombs take more", .of = "bomb_bloom", .kit = 3},
    Row{.id = "kit_stick", .name = "Stick Kit", .kind = Kind::item, .max_level = kMaxLevel, .ages = Ages::child,
        .live = true, .proof = "hero-kits P2 (KitRows)", .item = Item::stick, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{110, 120, 130, 140, 150}, .chance = Levels{100, 100, 100, 100, 100}},
        .caption = "Your kit: stick hits take more", .kit = 4},
    Row{.id = "kit_hammer", .name = "Hammer Kit", .kind = Kind::item, .max_level = kMaxLevel, .ages = Ages::adult,
        .live = true, .proof = "hero-kits P2 (KitRows)", .item = Item::hammer, .element = Element::none,
        .on_hit = OnHit{.block = HitBlock::scale, .pct = Levels{110, 120, 130, 140, 150}, .chance = Levels{100, 100, 100, 100, 100}},
        .caption = "Your kit: hammer hits take more", .kit = 4},
    Row{.id = "kit_magic", .name = "Magic Kit", .kind = Kind::upgrade, .max_level = kMaxLevel, .block = Block::vitals,
        .cooldown_ms = Levels{2000, 2000, 2000, 2000, 2000}, .ages = Ages::both, .live = true,
        .proof = "hero-kits P2 (KitRows)", .amount = Levels{2, 3, 4, 5, 6},
        .caption = "Your kit: {amt}% magic back every {cd}", .kit = 5},
    //   power_*: design-trial-pots-and-drops-0153, what a pot's rare drop sets off once round its place (never timed: the
    //            cooldown is only the dev command's: CoopRogueEffectsGame::FireOnce). power_flash: storm_call's look on
    //            our Link, and a Deku Nut over each enemy it reaches (1 m up, as nut_burst's: it falls and lands), as many as
    //            LiveCap has room for.
    Row{.id = "power_flash", .name = "Deku Flash", .kind = Kind::weapon, .max_level = 1, .block = Block::area,
        .thing = "Item_DekuNut", .cooldown_ms = Levels{10000}, .count = Levels{32}, .radius_dm = Levels{250}, .pct = Levels{100},
        .ages = Ages::both, .live = false, .proof = "pots-and-drops P2", .lift_dm = 10, .trial = true,
        .look = "Coop_Power_Storm", .sound = "Condition_ElectricShock",
        .caption = "Stuns up to {foes} foes within {area}", .area_cond = 6},
    Row{.id = "power_ember", .name = "Din's Flare", .kind = Kind::weapon, .max_level = 1, .block = Block::area,
        .cooldown_ms = Levels{10000}, .count = Levels{16}, .radius_dm = Levels{150}, .pct = Levels{100},
        .ages = Ages::both, .live = false, .proof = "pots-and-drops P2", .trial = true, .look = "DinTrigger",
        .sound = "DinFire_Shoot",
        .caption = "Sets up to {foes} foes within {area} alight", .area_cond = 0},
};

// design-trial-cool-abilities-0152 P2: a Runner row whose Link side owns a part too (a make combo's own ward;
// fairy_guardian's heal; P3 blazing_stride's and chu_stampede's timers).
constexpr bool LinkSideToo(const Row& r) {
    return r.ward_every_ms[0] != 0 || r.id == "fairy_guardian" || r.id == "blazing_stride" || r.id == "chu_stampede";
}

// design-trial-powers-0152 P1b: a fire's look at `level`: the big one from level 4, and always on a combo (its partners
// were at their last level).
inline constexpr int kBigLookLevel = 4;
constexpr std::string_view LookOf(const Row& r, int level) {
    return !r.look_big.empty() && (level >= kBigLookLevel || r.kind == Kind::combo) ? r.look_big : r.look;
}

constexpr const Row* Find(std::string_view id) {
    for (const Row& r : kRows) {
        if (r.id == id) {
            return &r;
        }
    }
    return nullptr;
}

// A level within the row's own 1..max_level.
constexpr int ClampLevel(const Row& row, int level) {
    return level < 1 ? 1 : level > row.max_level ? row.max_level : level;
}

// The value of `levels` at `level` (1-based) of `row`.
constexpr std::uint32_t At(const Row& row, const Levels& levels, int level) {
    return levels[static_cast<std::size_t>(ClampLevel(row, level) - 1)];
}

// design-trial-cool-abilities-0152 P1: the AREA carrier. What one make of 'thing' (a row's, a combo part's or an item row's
// ON-HIT make) really does, ONE function for every caller (CoopRogueCombos::Orders / Areas, CoopRogueItemsGame's
// on-hit make):
//   PlayerShockWave (bare: design F2, nothing drives it) while kBareShootableLive is false: Item_Bomb set off on each
//     enemy of the area (F5, bomb_bloom's proven path; never at Link) + the stun (F6, COND6) on them;
//   ExpandFireField (bare: F2) while kBareShootableLive is false: nothing made, the burn (F6, COND0) on the area;
//   Item_DekuNut: the nut as before (F3) PLUS the stun on the area, so the stun never rests on the nut's own attack;
//   Item_Bombchu: the chu as before, set off by the Runner's fuse (F4: CoopRogueEffects::ChuFuse);
//   anything else: as it is (no area).
// No row is copied or renamed: the rows keep their actor's name, the carrier swaps it at the make.
// CHOICES (P1 builder): the area's reach per carried thing, and the enemies one made thing's area takes
// (kAreaFoesPerActor x its count: one wave / dome / flash reached several enemies).
inline constexpr std::uint32_t kShockAreaDm = 40;   // 4 m: the hammer's ground wave
inline constexpr std::uint32_t kFireAreaDm = 50;    // 5 m: Din's Fire's dome
inline constexpr std::uint32_t kNutAreaDm = 40;     // 4 m: a nut's flash
inline constexpr std::uint32_t kAreaFoesPerActor = 3;
struct Carried {
    std::string_view thing{};     // what is made ({}: nothing, the area's condition only)
    bool set_off = false;
    bool at_foes = false;         // made on each enemy of the area (one each), not by the row's Aim
    int cond = -1;                // started on each enemy of the area (-1: none)
    std::uint32_t radius_dm = 0;  // the area round the fire's (or hit's) centre (0: no area)
    bool fuse = false;            // the Runner's chu fuse sets it off
};
constexpr Carried CarrierOf(std::string_view thing, bool set_off) {
    if (!CoopCondProofs::kBareShootableLive && thing == "PlayerShockWave") {
        return Carried{"Item_Bomb", true, true, CoopCondProofs::kStun, kShockAreaDm, false};
    }
    if (!CoopCondProofs::kBareShootableLive && thing == "ExpandFireField") {
        return Carried{{}, false, false, CoopCondProofs::kBurning, kFireAreaDm, false};
    }
    if (thing == "Item_DekuNut") {
        return Carried{thing, set_off, false, CoopCondProofs::kStun, kNutAreaDm, false};
    }
    if (thing == "Item_Bombchu") {
        return Carried{thing, set_off, false, -1, 0, true};
    }
    return Carried{thing, set_off, false, -1, 0, false};
}
// design-cool-abilities-owner-request-0152 3: a condition-only carrier of a timed row makes no hit its pct could scale, so
// the pct is the area's POWER: its radius and its enemies x pct (and x 'of_pct', the effect rows of this row, ember_heart).
// In hundredths of a percent; 10000 (as it is) for any other carrier, and for a row with no pct.
constexpr std::uint64_t AreaPower(const Row& row, const Carried& c, int level, std::uint32_t of_pct) {
    const std::uint32_t pct = At(row, row.pct, level);
    return row.block == Block::area || !c.thing.empty() || c.cond < 0 || pct == 0 ? 10000
                                                                                   : std::uint64_t{pct} * of_pct;
}
constexpr std::uint32_t Powered(std::uint32_t v, std::uint64_t power) {
    return static_cast<std::uint32_t>((v * power + 5000) / 10000);
}
// A row's own carrier at 'level': a Block::area row is its own (its area_cond, radius_dm; its thing made at the foes).
constexpr Carried Carrier(const Row& row, int level, std::uint32_t of_pct = 100) {
    if (row.block == Block::area) {
        return Carried{row.thing, row.set_off, !row.thing.empty(), row.area_cond, At(row, row.radius_dm, level), false};
    }
    Carried c = CarrierOf(row.thing, row.set_off);
    c.radius_dm = Powered(c.radius_dm, AreaPower(row, c, level, of_pct));
    return c;
}
// A carried thing at the foes with a stagger: its actors are RINGS, one bomb on each of the nearest kAreaFoesPerActor
// enemies per ring, stagger_ms apart (megaton_tremor L4 / L5, shatter: "a second ring").
constexpr bool Rings(const Row& row, const Carried& c) {
    return row.block != Block::area && c.at_foes && row.stagger_ms != 0;
}
// The most enemies one carried make's area takes: a Block::area row its count; a ring row kAreaFoesPerActor; any other
// 'actors' (the make's count) x kAreaFoesPerActor, a condition-only one x its power (at least 1).
constexpr std::uint32_t AreaMost(const Row& row, int level, std::uint32_t actors, std::uint32_t of_pct = 100) {
    if (row.block == Block::area) {
        return At(row, row.count, level);
    }
    const Carried c = CarrierOf(row.thing, row.set_off);
    if (Rings(row, c)) {
        return kAreaFoesPerActor;
    }
    const std::uint32_t most = actors * kAreaFoesPerActor;
    const std::uint32_t powered = Powered(most, AreaPower(row, c, level, of_pct));
    return most != 0 && powered == 0 ? 1 : powered;
}

// The table's own rules: unique ids, levels 1..5 (combo 1), a make row names its actor, a timed row has a cooldown
// that never grows with the level, a count that never shrinks and a whole fire (count x pct) that never shrinks
// (a level that adds actors may give each a smaller percent, balance sheet appendix A5), a combo names two partners
// in the table.
// design-rogue-item-upgrades-0144: an item row's own rules: it names its item and an ON-HIT block, uses none of the
// Runner's columns, its chance rises (1..100) and its cooldown never grows with the level; scale rows raise the hit
// (pct above 100, never shrinking), make rows name their actor and a count that never shrinks, cond rows a type of the
// game's 17 (and an element); an element only on a cond row; spin_only only on the sword, on_attacker only on a cond.
constexpr bool ItemRowOk(const Row& r) {
    const OnHit& h = r.on_hit;
    if (r.item == Item::none || h.block == HitBlock::none || r.caption.empty() ||
        r.max_level > (r.kit != 0 ? kMaxLevel : 3)) {  // (a kit's bonus grows with the party's level, to 5)
        return false;
    }
    if (!r.thing.empty() || r.set_off || !r.look.empty() || r.cooldown_ms[0] != 0 || r.count[0] != 0 ||
        r.pct[0] != 0 || !r.partner_a.empty() || !r.partner_b.empty() || r.frozen_pct != 0 || r.stunned_pct != 0 ||
        r.area_cond != -1) {
        return false;
    }
    if ((h.block == HitBlock::make) != !h.thing.empty() || (h.block != HitBlock::make && (h.set_off || h.ring_dm != 0 ||
                                                                                        h.delay_ms != 0))) {
        return false;
    }
    if ((h.block == HitBlock::cond) != (h.cond_type >= 0) || h.cond_type >= 17 ||
        (h.block == HitBlock::cond) != (r.element != Element::none) || (h.on_attacker && h.block != HitBlock::cond) ||
        ((h.spin_only || h.finisher_only) && FamilyOf(r.item) != Item::sword) || (h.spin_only && h.finisher_only)) {
        return false;
    }
    // W2: .of only on an effect row (or beside a kit bonus's own item), and it names a weapon row (the made actors' row);
    // such a row is live only while its .of row is (trial with it).
    if (r.item == Item::effect ? r.of.empty() : !r.of.empty() && r.kit == 0) {
        return false;
    }
    if (!r.of.empty()) {
        const Row* of = Find(r.of);
        if (of == nullptr || of->kind != Kind::weapon || (r.live && !of->live)) {
            return false;
        }
    }
    for (int l = 1; l <= r.max_level; ++l) {
        const auto i = static_cast<std::size_t>(l - 1);
        if (h.chance[i] == 0 || h.chance[i] > 100 || (h.block == HitBlock::scale && h.pct[i] <= 100) ||
            (h.block == HitBlock::make && h.count[i] == 0)) {
            return false;
        }
        if (l > 1 && (h.chance[i] < h.chance[i - 1] || h.pct[i] < h.pct[i - 1] || h.count[i] < h.count[i - 1] ||
                      h.cooldown_ms[i] > h.cooldown_ms[i - 1])) {
            return false;
        }
    }
    return true;
}

constexpr bool RowOk(const Row& r) {
    if (r.id.empty() || r.name.empty() || r.caption.empty() || r.max_level < 1 || r.max_level > kMaxLevel) {
        return false;
    }
    if (r.look.empty() && (!r.look_big.empty() || !r.sound.empty())) {
        return false;  // (a big look and a sound go with the row's look)
    }
    if ((r.kind == Kind::item) != (r.item != Item::none) || (r.kind != Kind::item && r.on_hit.block != HitBlock::none)) {
        return false;
    }
    if (r.kind == Kind::item) {
        return !(r.live && r.trial) && ItemRowOk(r);
    }
    if (r.kind == Kind::combo && (r.max_level != 1 || r.partner_a.empty() || r.partner_b.empty() ||
                                  Find(r.partner_a) == nullptr || Find(r.partner_b) == nullptr)) {
        return false;
    }
    if (((r.block == Block::make || r.block == Block::key) && r.thing.empty()) || (r.live && r.trial)) {
        return false;
    }
    // design-trial-cool-abilities-0152 P1: area_cond only on an area row, a type of the game's 17; an area row starts a
    // condition or makes a thing (or both).
    const bool fires = r.block == Block::make || r.block == Block::area;
    // P2: a make row's Aim::orbit copies start area_cond on what they touch (touch_dm), nothing else does.
    // design-trial-momentum-0153: ... or our Link's own roll does (a scale row: goron_tumble), once a cooldown_ms.
    const bool touches = r.touch_dm != 0 && ((r.block == Block::make && r.aim == Aim::orbit) ||
                                             (r.block == Block::scale && r.cooldown_ms[0] != 0));
    if ((r.block != Block::area && !touches && r.area_cond != -1) || r.area_cond < -1 || r.area_cond >= 17 ||
        (r.block == Block::area && r.area_cond < 0 && r.thing.empty()) || (touches && r.area_cond < 0) ||
        (r.touch_dm != 0 && !touches)) {
        return false;
    }
    // P2: moving_only on a fired row only; a look gap only with a look.
    if ((r.moving_only && !fires) || (r.look_gap_ms != 0 && r.look.empty())) {
        return false;
    }
    if ((r.on_ward || r.on_ward_hit) && (!fires || r.ward_every_ms[0] == 0 || r.ward_ms[0] == 0)) {
        return false;  // (a make combo tied to its own ward)
    }
    if ((r.frozen_pct != 0 || r.stunned_pct != 0) && (!fires || r.thing.empty())) {
        return false;  // (shatter's and thunderclap's rules are their made actor's hit)
    }
    if (!fires && (r.set_off || !r.look.empty())) {
        return false;  // (only a made actor is set off; a make row's look goes with its fire)
    }
    for (int l = 1; l <= r.max_level; ++l) {
        const auto i = static_cast<std::size_t>(l - 1);
        if (fires && (r.cooldown_ms[i] == 0 || r.count[i] == 0)) {
            return false;
        }
        if (r.block == Block::area && r.radius_dm[i] == 0) {
            return false;  // (an area row's reach is its own)
        }
        if (l > 1 && (r.cooldown_ms[i] > r.cooldown_ms[i - 1] || r.count[i] < r.count[i - 1] ||
                      r.count[i] * r.pct[i] < r.count[i - 1] * r.pct[i - 1])) {
            return false;
        }
    }
    return true;
}

constexpr bool TableOk() {
    for (std::size_t i = 0; i < kRows.size(); ++i) {
        if (!RowOk(kRows[i])) {
            return false;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (kRows[i].id == kRows[j].id) {
                return false;
            }
        }
    }
    return true;
}
static_assert(TableOk(), "coop_rogue_arsenal.h: a row breaks the table's rules (RowOk)");

}  // namespace CoopRogueArsenal
