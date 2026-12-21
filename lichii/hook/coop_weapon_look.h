// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-trial-weapon-looks-0144 (Trial of Courage weapon looks), phase Q: a weapon with an element upgrade wears that
// element on its OWN effect user while it is in the hand (design F1: a held weapon's look is a key on the weapon's own
// ELink user, never on Link's). Phase Q is the Ember Stick: our Link's drawn Deku Stick plays its own Chemical_FireStart
// (the flash as it catches) and Chemical_Fire (flame, heat haze, smoke, embers while swinging), the keys the stick's
// user Item_DekuStick ships (docs/puppet.md "A lit Deku stick"). A picture only: the stick's chemistry is never
// written, so nothing is lit by it and its hits stay the row's own (the struck enemy's Burning look stays P3's).
// Others see it through PLAYER_EQUIP component 17 (`lit`): PlayerReader::read_lit sees Chemical_Fire playing on our
// stick's user and every other screen starts the same key on its copy (coop_puppet_flame.h).
//
// The game's own calls (the same as coop_puppet_flame.h, design F6):
// - before a start: kFindPlaying (user, &handle, "Chemical_Fire"): the stick already burns (a real fire caught at a
//   torch, the chemistry's): ours is not started, never two flames;
// - start: kSearchAsset (accessor, &asset, key), then kEmit (user, &asset, &handle, 0);
// - stop: kKill (&handle) on OUR emit's handle (the handle's serial is checked by the game: a stale one is ignored, and a
//   real fire's own event is never the one killed).
// While ours plays, the stick catching a real fire (CoopBurnLook::RealFire on the stick's chemistry) stops ours.
// Rule: ours plays exactly while (the row's element has keys for the item) AND (our Link holds that piece) AND (it is
// drawn: actor state 4) AND (no real fire). A piece made again or gone took its effect with it (nothing to kill).
// No emulator code in the pure part: coop_weapon_look_game.cpp reads the piece and runs the calls.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_projectiles.h"
#include "coop_rogue_arsenal.h"

namespace CoopPuppet {
class Guest;
struct Call;
}  // namespace CoopPuppet

namespace CoopWeaponLook {

using Element = CoopRogueArsenal::Element;
using Item = CoopRogueArsenal::Item;

namespace addr {
inline constexpr std::uint64_t kFindPlaying = 0x37416c0;  // (user, &handle, key) -> bool (coop_puppet_flame.h)
inline constexpr std::uint64_t kKill = 0x7cc120;          // (&handle)
inline constexpr std::uint64_t kSearchAsset = 0x43db00;   // (accessor, &asset, key) -> bool
inline constexpr std::uint64_t kEmit = 0x440630;          // (user, &asset, &handle, 0)
}  // namespace addr

// The keys a piece of 'item' plays (start: once as it lights, may be empty; loop: while drawn). Empty loop: no look.
struct Keys {
    std::string_view start{};
    std::string_view loop{};
};

// Phase 2 (design-trial-weapon-looks-noelem-0144 A2): a piece plays a SET of up to three keys, one a LANE: its element
// (one per item, F9), Coop_Look_Edge (it has a SCALE row: hits harder) and Coop_Look_Powder (a MAKE row: sets
// something off). The set travels as 4 look bits a piece (the wire's 4 bits a slot, addendum A2): bits 0-1 the
// element (Element's own numbers: 0 none, 1 frost, 2 flame, 3 storm), bit 2 Edge, bit 3 Powder. One look per kind:
// a second Edge row on a piece changes nothing more.
enum class Lane : std::uint8_t { element, edge, powder };
inline constexpr std::uint8_t kElementBits = 0x3, kEdgeBit = 0x4, kPowderBit = 0x8;
constexpr std::uint8_t BitsOf(Element e) { return static_cast<std::uint8_t>(e) & kElementBits; }
constexpr Element ElementOfBits(std::uint8_t bits) { return static_cast<Element>(bits & kElementBits); }
// An item row's look bits by its own on-hit block (addendum G1: an element only on a COND row; every other item row
// is a SCALE row -> Edge or a MAKE row -> Powder). Not an item row: none.
constexpr std::uint8_t BitsOf(const CoopRogueArsenal::Row& row) {
    if (row.kind != CoopRogueArsenal::Kind::item) return 0;
    if (row.element != Element::none) return BitsOf(row.element);
    switch (row.on_hit.block) {
    case CoopRogueArsenal::HitBlock::scale: return kEdgeBit;
    case CoopRogueArsenal::HitBlock::make: return kPowderBit;
    case CoopRogueArsenal::HitBlock::cond:
    case CoopRogueArsenal::HitBlock::none: break;
    }
    return 0;
}
// Two rows' bits on one piece: the flags add up; the element is the first one's (one element an item: F9).
constexpr std::uint8_t Merge(std::uint8_t a, std::uint8_t b) {
    const std::uint8_t element = (a & kElementBits) != 0 ? (a & kElementBits) : (b & kElementBits);
    return static_cast<std::uint8_t>(element | ((a | b) & (kEdgeBit | kPowderBit)));
}
// The look bits our rows give each piece family (from CoopRogueItemsGame::LookBits per exact item).
struct Wants {
    std::uint8_t stick = 0;
    std::uint8_t sword = 0;   // Item::sword rows: every sword
    std::uint8_t kokiri = 0;  // named swords (Covers): only that sword's own hits, so only that sword wears them
    std::uint8_t master = 0;
    std::uint8_t great = 0;   // the Biggoron's Sword and the Giant's Knife (a broken knife is only "sword")
    // Phase 4: the other held pieces (design 4.5), each its own item's rows.
    std::uint8_t hammer = 0;
    std::uint8_t shield = 0;
    std::uint8_t boomerang = 0;
    std::uint8_t hookshot = 0;
    std::uint8_t slingshot = 0;
};
// The bits the drawn sword 'weapon' (CoopPvpNative weapon id, kHeld* numbers) wears.
constexpr std::uint8_t SwordBits(const Wants& w, std::uint32_t weapon) {
    using namespace CoopRogueArsenal;
    const std::uint8_t named = weapon == kHeldKokiri                               ? w.kokiri
                               : weapon == kHeldMaster                             ? w.master
                               : weapon == kHeldBiggoron || weapon == kHeldGiant ? w.great
                                                                                   : 0;
    return Merge(w.sword, named);
}
// The bits any sword could wear (Wanted: a sword row of any kind owned).
constexpr std::uint8_t AnySwordBits(const Wants& w) { return Merge(Merge(w.sword, w.kokiri), Merge(w.master, w.great)); }
// The bits the piece of item family 'family' wears ('weapon': the drawn sword's id; kHeld* numbers, 0: any sword).
constexpr std::uint8_t PieceBits(const Wants& w, Item family, std::uint32_t weapon) {
    switch (family) {
    case Item::stick: return w.stick;
    case Item::sword: return weapon == 0 ? AnySwordBits(w) : SwordBits(w, weapon);
    case Item::hammer: return w.hammer;
    case Item::shield: return w.shield;
    case Item::boomerang: return w.boomerang;
    case Item::hookshot: return w.hookshot;
    case Item::slingshot: return w.slingshot;
    default: return 0;
    }
}

// Phase 4 (design 4.5 + addendum A3): the keys the pack puts on each held piece's own ELink user
// (tools/puppet_pack/weapon_looks.py PIECES), one bit a key. Exactly the keys some item row of kRows gives that item
// family: weapon_look_test checks it both ways, tools/puppet_pack/tests/test_elink.py checks the pack's table against
// the same rows. The stick's flame is its own Chemical_Fire (phase Q), not a pack key.
inline constexpr std::uint8_t kKeyFrost = 0x01, kKeyFlame = 0x02, kKeyStorm = 0x04, kKeyEdge = 0x08, kKeyPowder = 0x10;
constexpr std::uint8_t PackKeys(Item family) {
    switch (family) {
    case Item::sword:
    case Item::hammer: return kKeyFrost | kKeyFlame | kKeyStorm | kKeyEdge | kKeyPowder;
    case Item::stick: return kKeyFrost | kKeyEdge | kKeyPowder;
    case Item::shield: return kKeyFrost;
    case Item::boomerang: return kKeyFrost | kKeyFlame | kKeyStorm | kKeyEdge;
    case Item::hookshot: return kKeyFrost | kKeyStorm | kKeyPowder;
    case Item::slingshot: return kKeyFrost | kKeyStorm | kKeyEdge | kKeyPowder;
    default: return 0;
    }
}
// The item families with no held piece wearing a look in phase 4, each with why (the table test: every item row has
// a piece or one of these). {}: it has a piece.
constexpr std::string_view NoPiece(Item family) {
    switch (family) {
    // (phase 5: the bow, bombs, nuts and effect rows have no held piece but wear their look on the thing itself:
    // ShotKeys / MadeKind below)
    case Item::dins_fire:
    case Item::nayrus_love: return "none: a spell has no held piece (owner question 2: the struck enemy's look)";
    default: return {};
    }
}
// The key bit lane 'lane' of look bits 'bits' asks for (0: none).
constexpr std::uint8_t KeyBit(Lane lane, std::uint8_t bits) {
    switch (lane) {
    case Lane::element:
        switch (ElementOfBits(bits)) {
        case Element::frost: return kKeyFrost;
        case Element::flame: return kKeyFlame;
        case Element::storm: return kKeyStorm;
        case Element::none: break;
        }
        return 0;
    case Lane::edge: return (bits & kEdgeBit) != 0 ? kKeyEdge : 0;
    case Lane::powder: return (bits & kPowderBit) != 0 ? kKeyPowder : 0;
    }
    return 0;
}
constexpr std::string_view KeyName(std::uint8_t key) {
    switch (key) {
    case kKeyFrost: return "Coop_Look_Frost";
    case kKeyFlame: return "Coop_Look_Flame";
    case kKeyStorm: return "Coop_Look_Storm";
    case kKeyEdge: return "Coop_Look_Edge";
    case kKeyPowder: return "Coop_Look_Powder";
    default: return {};
    }
}

// The key 'item''s piece plays on 'lane' for look bits 'bits'. Phase Q: the stick's own flame. Phase 2: the five swords.
// Phase 4: every held piece of design 4.5 (PackKeys); a pack without the key: refused once.
constexpr Keys KeysFor(Item item, Lane lane, std::uint8_t bits) {
    const Item family = CoopRogueArsenal::FamilyOf(item);
    if (family == Item::stick && lane == Lane::element && ElementOfBits(bits) == Element::flame) {
        return Keys{"Chemical_FireStart", "Chemical_Fire"};
    }
    const std::uint8_t key = KeyBit(lane, bits);
    return (PackKeys(family) & key) != 0 ? Keys{{}, KeyName(key)} : Keys{};
}
constexpr Keys KeysFor(Item item, Element element) { return KeysFor(item, Lane::element, BitsOf(element)); }
constexpr std::string_view PieceName(Item item) {
    switch (CoopRogueArsenal::FamilyOf(item)) {
    case Item::stick: return "stick";
    case Item::sword: return "sword";
    case Item::hammer: return "hammer";
    case Item::shield: return "shield";
    case Item::boomerang: return "boomerang";
    case Item::hookshot: return "hookshot";
    case Item::slingshot: return "slingshot";
    default: return "piece";
    }
}
constexpr std::string_view LaneName(Lane lane, std::uint8_t bits) {
    switch (lane) {
    case Lane::element:
        switch (ElementOfBits(bits)) {
        case Element::frost: return "frost";
        case Element::flame: return "flame";
        case Element::storm: return "storm";
        case Element::none: break;
        }
        return "look";
    case Lane::edge: return "edge";
    case Lane::powder: return "powder";
    }
    return "look";
}

// What the game side read of our Link's piece of the item (the calc thread).
struct Piece {
    std::uint64_t actor = 0;  // 0: our Link holds none
    bool drawn = false;       // in the hand (actor state 4), not put away
    bool user = false;        // it has an ELink user with a resource accessor (else asked again next frame)
    bool real_fire = false;   // the chemistry's own flame plays on it
};

enum class Op : std::uint8_t { none, find, search, emit, kill };
inline constexpr int kStartHandle = 0, kLoopHandle = 1;
struct Ask {
    Op op = Op::none;
    std::string_view key{};  // find / search: the key
    int handle = kLoopHandle;  // find / emit / kill: which of the two handles
    std::uint64_t actor = 0;   // the piece whose user the call goes to
};

using Say = std::function<void(const std::string&)>;

class Look {
public:
    static constexpr std::uint64_t kRealWaitMs = 1000;  // the piece already burned: asked again this much later
    static constexpr unsigned kMaxLines = 64;          // lines a session

    // The next call for 'item''s 'lane' (look bits 'bits' our rows give the piece; 0: no row), or none. Not while a call
    // is pending. One Look plays one key: a piece's set is one Look a lane (phase 2).
    std::optional<Ask> Next(Item item, Lane lane, std::uint8_t bits, const Piece& p, std::uint64_t now_ms,
                            const Say& say) {
        if (pending_ != Step::idle) return std::nullopt;
        now_ms_ = now_ms;
        const std::string name(PieceName(item));
        if ((on_ || step_ != Step::idle) && p.actor != actor_) {
            if (on_) Line(say, "weapon-look: " + name + " " + Elem() + " off (the piece is gone or made again: its effect went with it)");
            Reset();
        }
        const Keys keys = KeysFor(item, lane, bits);
        // The chemistry's own flame only stops our flame (never two Chemical_Fire); the stick's pack keys (Frost, Edge,
        // Powder) are independent of it (addendum A2) and keep playing on a stick lit at a torch.
        const bool fire = p.real_fire && keys.loop == KeysFor(Item::stick, Element::flame).loop;
        const bool wanted = !keys.loop.empty() && p.actor != 0 && p.drawn && p.user && !fire;
        if (step_ == Step::idle) {
            if (on_ && (!wanted || keys.loop != keys_.loop)) {  // (another key wanted: this one out first)
                why_ = keys.loop.empty()                            ? "the row is gone"
                       : keys.loop != keys_.loop                    ? "the row changed"
                       : fire                                       ? "a real fire caught it"
                       : !p.drawn                                   ? "put away"
                                                                    : "no effect user";
                step_ = Step::kill;
            } else if (!on_ && wanted && p.actor != refused_ && now_ms >= real_until_) {
                actor_ = p.actor;
                keys_ = keys;
                label_ = LaneName(lane, bits);
                step_ = Step::find;
            } else {
                return std::nullopt;
            }
        } else if (step_ != Step::kill && !wanted) {
            Reset();  // a start under way, no longer wanted: nothing of ours plays yet (a flash may)
            return std::nullopt;
        }
        Ask a;
        switch (step_) {
        case Step::find: a = Ask{Op::find, keys_.loop, kLoopHandle, actor_}; break;
        case Step::start_search: a = Ask{Op::search, keys_.start, kStartHandle, actor_}; break;
        case Step::start_emit: a = Ask{Op::emit, keys_.start, kStartHandle, actor_}; break;
        case Step::loop_search: a = Ask{Op::search, keys_.loop, kLoopHandle, actor_}; break;
        case Step::loop_emit: a = Ask{Op::emit, keys_.loop, kLoopHandle, actor_}; break;
        case Step::kill: a = Ask{Op::kill, keys_.loop, kLoopHandle, actor_}; break;
        case Step::idle: return std::nullopt;
        }
        pending_ = step_;
        step_ = Step::idle;
        return a;
    }

    // Phase Q's form: the element lane of 'item' for an owned element 'want'.
    std::optional<Ask> Next(Item item, Element want, const Piece& p, std::uint64_t now_ms, const Say& say) {
        return Next(item, Lane::element, BitsOf(want), p, now_ms, say);
    }

    // The call Next gave was made; 'found' = its result's bit 0 (find / search).
    void Finish(bool found, Item item, const Say& say) {
        const Step done = pending_;
        pending_ = Step::idle;
        const std::string name(PieceName(item));
        switch (done) {
        case Step::find:
            if (found) {
                Line(say, "weapon-look: " + name + " already plays " + std::string(keys_.loop) +
                              " (the game's own, or one we no longer hold): ours not started");
                real_until_ = now_ms_ + kRealWaitMs;
                actor_ = 0;
            } else {
                step_ = keys_.start.empty() ? Step::loop_search : Step::start_search;
            }
            break;
        case Step::start_search: step_ = found ? Step::start_emit : Step::loop_search; break;
        case Step::start_emit: step_ = Step::loop_search; break;
        case Step::loop_search:
            if (found) {
                step_ = Step::loop_emit;
            } else {
                Line(say, "weapon-look: " + name + " refused: its effect user has no '" + std::string(keys_.loop) +
                              "' (an old pack, or a mod replaced ELink2): no look, nothing else changes");
                refused_ = actor_;
                actor_ = 0;
            }
            break;
        case Step::loop_emit:
            on_ = true;
            Line(say, "weapon-look: " + name + " " + Elem() + " on (" + std::string(keys_.loop) +
                          " on its own effect user; a picture only, nothing lit)");
            break;
        case Step::kill:
            Line(say, "weapon-look: " + name + " " + Elem() + " off (" + why_ + ")");
            Reset();
            break;
        case Step::idle: break;
        }
    }
    // The call Next gave was not made: asked again.
    void Dropped() {
        if (pending_ != Step::idle) step_ = std::exchange(pending_, Step::idle);
    }
    // Something plays or is under way (the caller keeps stepping until it is put out).
    bool Busy() const { return on_ || step_ != Step::idle || pending_ != Step::idle; }
    bool On() const { return on_; }
    std::uint64_t Actor() const { return actor_; }
    // A search found the key and its emit is next: that emit goes before any other look's call (the asset sits in the
    // one shared room, kAsset, until it is emitted).
    bool Emitting() const { return step_ == Step::start_emit || step_ == Step::loop_emit; }

private:
    enum class Step : std::uint8_t { idle, find, start_search, start_emit, loop_search, loop_emit, kill };
    void Reset() {
        on_ = false;
        step_ = Step::idle;
        actor_ = 0;
    }
    std::string Elem() const { return std::string(label_); }
    void Line(const Say& say, const std::string& line) {
        if (lines_ < kMaxLines && say) {
            ++lines_;
            say(line);
        }
    }
    Step step_ = Step::idle;
    Step pending_ = Step::idle;
    std::uint64_t actor_ = 0;
    Keys keys_{};
    std::string_view label_ = "look";
    bool on_ = false;
    std::uint64_t refused_ = 0;
    std::uint64_t real_until_ = 0;
    std::uint64_t now_ms_ = 0;
    std::string why_;
    unsigned lines_ = 0;
};

// ---------------------------------------------------------------- phase 5: thrown and shot things
// design-trial-weapon-looks-0144 4.5 + addendum A3, phase 5: an arrow, a seed, a bomb, a bombchu, a nut, the thrown
// boomerang and the hookshot's tip wear their item's look on THEIR OWN ELink user (pack keys, as the held pieces),
// and so do the Effect Runner's made actors of an effect row's parent (bomb_bloom's bombs). Step 1 (N4, N5) from the
// game's own tables (ActorInfo ELinkUserName, ELink2 users; lane1-A romfs):
// - N4: the thrown boomerang is a Weapon_Boomerang, the hand's piece too, user Item_Boomerang: the same keys fly.
//   The hookshot's tip is NOT the held piece (Shootable_Hook / _HookLong, user Shootable_Hook, the hand's is
//   Weapon_Range_Hookshot): the tip gets keys of its own.
// - N5: Link's own nut is Item_DekuNut, user ExpandLightField (only Chemical_Light; ScrubDeku_DekuNut is the
//   scrub's); bombs Item_Bomb / Item_Bombchu (own users); arrows NormalArrow, seeds Shootable_DekuSeed (own users).
// A thing is dressed ONCE when it is made (its keys started; no kill: the effect goes with the actor). Its copies on
// other screens get the same keys from the object's spawn (component 40 shot_look, coop_spawn.cpp).
using ShotKind = CoopProjectiles::Kind;
// The arsenal item whose rows a thing of 'kind' of our Link wears.
constexpr Item ShotItem(ShotKind kind) {
    switch (kind) {
    case ShotKind::bomb:
    case ShotKind::bombchu: return Item::bombs;
    case ShotKind::nut: return Item::nuts;
    case ShotKind::seed: return Item::slingshot;
    case ShotKind::arrow: return Item::bow;
    case ShotKind::boomerang: return Item::boomerang;
    case ShotKind::hook:
    case ShotKind::hook_long: return Item::hookshot;
    }
    return Item::none;
}
// The keys the pack puts on the thing's own ELink user (tools/puppet_pack/weapon_looks.py PIECES): exactly the kinds
// some row gives it (its item's rows; the bomb also bomb_bloom's effect rows, Frost Bloom's flame among them).
constexpr std::uint8_t ShotKeys(ShotKind kind) {
    switch (kind) {
    case ShotKind::arrow:  // NormalArrow
    case ShotKind::seed: return kKeyFrost | kKeyStorm | kKeyEdge | kKeyPowder;  // Shootable_DekuSeed
    case ShotKind::bomb: return kKeyFrost | kKeyFlame | kKeyEdge | kKeyPowder;  // Item_Bomb
    case ShotKind::bombchu: return kKeyFrost | kKeyEdge | kKeyPowder;            // Item_Bombchu
    case ShotKind::nut: return kKeyStorm;                                       // ExpandLightField
    case ShotKind::boomerang: return PackKeys(Item::boomerang);                 // Item_Boomerang (the hand's user)
    case ShotKind::hook:
    case ShotKind::hook_long: return kKeyFrost | kKeyStorm | kKeyPowder;        // Shootable_Hook
    }
    return 0;
}
constexpr std::string_view ShotName(ShotKind kind) {
    switch (kind) {
    case ShotKind::bomb: return "bomb";
    case ShotKind::bombchu: return "bombchu";
    case ShotKind::nut: return "nut";
    case ShotKind::seed: return "seed";
    case ShotKind::arrow: return "arrow";
    case ShotKind::boomerang: return "boomerang";
    case ShotKind::hook: return "hookshot tip";
    case ShotKind::hook_long: return "longshot tip";
    }
    return "thing";
}
// The key bits a thing of 'kind' with look bits 'bits' plays: one a lane, only keys its user has.
constexpr std::uint8_t ShotKeyBits(ShotKind kind, std::uint8_t bits) {
    return static_cast<std::uint8_t>((KeyBit(Lane::element, bits) | KeyBit(Lane::edge, bits) |
                                      KeyBit(Lane::powder, bits)) &
                                     ShotKeys(kind));
}
// An effect row (Item::effect) dresses what its parent (.of) row makes, the made actor's kind; a parent whose made
// actor has no user of these is a named none.
constexpr std::optional<ShotKind> MadeKind(std::string_view parent) {
    if (parent == "bomb_bloom") return ShotKind::bomb;     // (its thing: Item_Bomb)
    if (parent == "chu_pack") return ShotKind::bombchu;    // (Item_Bombchu)
    return std::nullopt;
}
constexpr std::string_view NoMade(std::string_view parent) {
    if (parent == "dins_ember") return "none: its dome is the caster's cast field (ExpandFireField, row 343), no thing of ours";
    if (parent == "megaton_tremor") return "none: its tremor (PlayerShockWave) has no effect keys (addendum G6)";
    return {};
}

// The thing's keys started once each (the calc thread): a queue of our things seen lately and the keys still to
// start. Calls: find (the boomerang only: the hand's look may already play on it, N4) -> search -> emit; one key at a
// time, its asset in the shared room until emitted. A thing in our Link's hand is the hand's look's (skipped; asked
// again once it leaves the hand); one not seen for kForgetMs is forgotten (it is gone; its effect went with it).
class ShotLooks {
public:
    static constexpr std::uint64_t kForgetMs = 1500;
    static constexpr std::uint64_t kFreshMs = 250;   // a key is started only on a thing seen this recently
    static constexpr std::size_t kMax = 24;     // things kept (the oldest goes first)
    static constexpr unsigned kMaxLines = 48;   // lines a session

    // A thing of ours seen this walk with its look bits (0: none, kept so a late bit is still seen).
    void Note(std::uint64_t actor, ShotKind kind, std::uint8_t bits, std::uint64_t now_ms) {
        if (actor == 0) return;
        for (Entry& e : entries_) {
            if (e.actor != actor) continue;
            if (e.kind != kind) e = Entry{actor, kind};  // (another thing at the old one's place)
            e.bits = bits;
            e.seen_ms = now_ms;
            return;
        }
        if (entries_.size() >= kMax) {
            auto oldest = entries_.begin();
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->actor != actor_ && it->seen_ms < oldest->seen_ms) oldest = it;
            }
            entries_.erase(oldest);
        }
        Entry e{actor, kind};
        e.bits = bits;
        e.seen_ms = now_ms;
        entries_.push_back(e);
    }

    // The next call ('hands': the actors in our Link's hand slots now), or none.
    template <std::size_t N>
    std::optional<Ask> Next(std::uint64_t now_ms, const std::array<std::uint64_t, N>& hands, const Say& say) {
        if (pending_ != Step::idle) return std::nullopt;
        for (auto it = entries_.begin(); it != entries_.end();) {
            const bool gone = now_ms > it->seen_ms + kForgetMs;
            if (gone && it->actor == actor_) Reset();
            it = gone ? entries_.erase(it) : std::next(it);
        }
        for (Entry& e : entries_) {
            const bool held = std::find(hands.begin(), hands.end(), e.actor) != hands.end();
            if (held) {
                e.done = 0;  // (the hand's look owns it; out of the hand it is looked at again: N4)
                if (e.actor == actor_) Reset();
            }
            e.held = held;
        }
        if (step_ == Step::idle) {
            for (const Entry& e : entries_) {
                const std::uint8_t todo = static_cast<std::uint8_t>(ShotKeyBits(e.kind, e.bits) & ~e.done);
                if (e.held || todo == 0 || now_ms > e.seen_ms + kFreshMs) continue;
                actor_ = e.actor;
                key_ = static_cast<std::uint8_t>(todo & (~todo + 1));  // (the lowest key first)
                step_ = e.kind == ShotKind::boomerang ? Step::find : Step::search;
                break;
            }
            if (step_ == Step::idle) return std::nullopt;
        }
        Ask a;
        switch (step_) {
        case Step::find: a = Ask{Op::find, KeyName(key_), kLoopHandle, actor_}; break;
        case Step::search: a = Ask{Op::search, KeyName(key_), kLoopHandle, actor_}; break;
        case Step::emit: a = Ask{Op::emit, KeyName(key_), kLoopHandle, actor_}; break;
        case Step::idle: return std::nullopt;
        }
        (void)say;
        pending_ = step_;
        step_ = Step::idle;
        return a;
    }

    // The call Next gave was made; 'found': its result's bit 0 (find / search).
    void Finish(bool found, const Say& say) {
        const Step done = std::exchange(pending_, Step::idle);
        Entry* e = Find(actor_);
        if (e == nullptr) {
            Reset();
            return;
        }
        const std::string name(ShotName(e->kind));
        switch (done) {
        case Step::find:
            if (found) {
                e->done |= key_;  // (already plays: the hand's look started it and it flew with the piece)
                Line(say, "weapon-look: thrown " + name + " already wears " + std::string(KeyName(key_)) +
                              " (the hand's look flew with it)");
                Reset();
            } else {
                step_ = Step::search;
            }
            break;
        case Step::search:
            if (found) {
                step_ = Step::emit;
            } else {
                e->done |= key_;
                Line(say, "weapon-look: " + name + " refused: its effect user has no '" + std::string(KeyName(key_)) +
                              "' (an old pack, or a mod replaced ELink2): no look, nothing else changes");
                Reset();
            }
            break;
        case Step::emit:
            e->done |= key_;
            Line(say, "weapon-look: " + name + " wears " + std::string(KeyName(key_)) +
                          " (on its own effect user, once as it is made; a picture only)");
            Reset();
            break;
        case Step::idle: break;
        }
    }
    // The call Next gave was not made: asked again (a thing gone meanwhile is forgotten by Next).
    void Dropped() {
        if (pending_ != Step::idle) step_ = std::exchange(pending_, Step::idle);
    }
    // A thing could not be read (no effect user now): its key is dropped for this thing.
    void Unreadable() {
        if (Entry* e = Find(actor_)) e->done |= key_;
        pending_ = Step::idle;
        Reset();
    }
    bool Busy() const {
        if (step_ != Step::idle || pending_ != Step::idle) return true;
        for (const Entry& e : entries_) {
            if (!e.held && (ShotKeyBits(e.kind, e.bits) & ~e.done) != 0) return true;
        }
        return false;
    }
    bool Emitting() const { return step_ == Step::emit; }
    bool Any() const { return !entries_.empty(); }
    std::optional<ShotKind> KindOf(std::uint64_t actor) const {
        for (const Entry& e : entries_) {
            if (e.actor == actor) return e.kind;
        }
        return std::nullopt;
    }

private:
    enum class Step : std::uint8_t { idle, find, search, emit };
    struct Entry {
        std::uint64_t actor = 0;
        ShotKind kind = ShotKind::bomb;
        std::uint8_t bits = 0;
        std::uint8_t done = 0;   // key bits started (or refused) on it
        std::uint64_t seen_ms = 0;
        bool held = false;       // in our Link's hand now (the hand's look's)
    };
    Entry* Find(std::uint64_t actor) {
        for (Entry& e : entries_) {
            if (e.actor == actor) return &e;
        }
        return nullptr;
    }
    void Reset() {
        step_ = Step::idle;
        actor_ = 0;
        key_ = 0;
    }
    void Line(const Say& say, const std::string& line) {
        if (lines_ < kMaxLines && say) {
            ++lines_;
            say(line);
        }
    }
    std::vector<Entry> entries_;
    Step step_ = Step::idle;
    Step pending_ = Step::idle;
    std::uint64_t actor_ = 0;
    std::uint8_t key_ = 0;
    unsigned lines_ = 0;
};

}  // namespace CoopWeaponLook

// The game side (coop_weapon_look_game.cpp): our own Link's pieces, inside the Link-side rows' caller
// (coop_rogue_effects_link_game.cpp, its lock held, its block). Idle (no element row owned, nothing playing): no read.
namespace CoopWeaponLookGame {

// The looks the game side runs, one a (piece, lane) a pack key or the stick's flame can fill (phase 4: every held
// piece of design 4.5; coop_weapon_look_game.cpp kSlots).
inline constexpr std::size_t kLooks = 17;
// Our look's room in the caller's block, from 'base': the key's text, the search's asset, two 16-byte handles a look.
inline constexpr std::uint64_t kText = 0x00;
inline constexpr std::uint64_t kTextMax = 0x20;
inline constexpr std::uint64_t kAsset = 0x20;
inline constexpr std::uint64_t kHandles = 0x28;
inline constexpr std::uint64_t kHandleSize = 0x10;
// Phase 5: one more handle the things' emits fill (a thing's look is never put out by us: its own end takes it).
inline constexpr std::uint64_t kShotHandle = kHandles + 2 * kHandleSize * kLooks;
inline constexpr std::uint64_t kSize = kShotHandle + kHandleSize;

// Any thread: a look plays or a step is under way.
bool Busy();
// Wanted at all: an owned row with a look on a piece, or something still to put out.
bool Wanted(const CoopWeaponLook::Wants& wants);
// The calc thread: the next call (our Link 'link', never 0), or none. 'wants': the look bits our item rows give.
std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t base,
                                     const CoopWeaponLook::Wants& wants, std::uint64_t now_ms);
void Finish(std::uint64_t result);
void Dropped();

// Phase 5, any thread: a thing of ours seen this walk with its look bits: our Link's shot or thrown thing
// (CoopRogueItemsGame's walk) or one the Effect Runner made for a row (made: kept for the spawn sync, MadeBits).
void NoteShot(std::uint64_t actor, CoopProjectiles::Kind kind, std::uint8_t bits, std::uint64_t now_ms,
              bool made = false);
// Any thread: the look bits of the Runner's made actors seen lately, by actor (the spawn sync sends them along).
std::vector<std::pair<std::uint64_t, std::uint8_t>> MadeBits();

}  // namespace CoopWeaponLookGame
