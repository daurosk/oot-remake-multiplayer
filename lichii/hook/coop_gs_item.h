// SPDX-License-Identifier: GPL-3.0-or-later
//
// A randomizer's Gold Skulltula item ("<pickup>_GH", in old seeds "<pickup>_GS") ends after its get event
// (design-rando-gs-item-stays-0152, fix-gs-hanging-item-0152).
//
// With shuffled Skulltulas the randomizer puts a pickup in the token's place and saves the Skulltula only when that
// actor dies with reason 10 (LifeDepleted), as the token does. The game's pickup update asks for that death once, in
// the frame its get event shows its end (main+0x2e89704: life L = [[actor + 0x270] + 0x1c0], call(L, 10, 0, 0)), or
// later only while Link still touches it. Missed, nothing asks again: the item lies there, or hangs over Link after a
// Boomerang catch, and the Skulltula is back with the scene. So each such actor is followed through its get event (the
// game's own EventMember state), and one still alive a little after it gets the same call from us.
//
// Ammo with no room (design-rando-ammo-no-room-0152): in the quiet kinds (IsQuietAmmoKit) the randomizer turned the get
// event for a full or missing pouch off, so a refused touch asks the death with reason 4 (PickedUp) at once. The token's
// death table has that one wait for a signal its graph gives on reason 10 only: the item stays, "dying", for good, and a
// later ask with 10 is refused. The game's pickup update asks 10 when its own "its get event was played" bit is set
// (main+0x2e89b30), so that bit is set as such an item is first seen: a refused touch then ends as one with room, the
// ammo lost as in the plain game. NET: any seed item seen dying with reason 4 for kStuckWalks walks is deleted (the
// call the wait held back); its Skulltula is not saved and comes back with the scene.
//
// Pure: the reads and the calls are coop_objects.cpp's (GsWalk, GsCaller). Solo and in a session alike; nothing is sent.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace CoopGsItem {

inline constexpr std::uint64_t kLifeSlot = 0x1c0;       // component table -> the actor's death component L
inline constexpr std::uint64_t kLifeWord = 0x20;        // L: u32, bit 0 = a death is asked, bits 1-3 its step, 4-7 its reason
inline constexpr std::uint64_t kLifeRefuse = 0x2c;      // L: u16, bit 5 = every ask is refused
inline constexpr std::uint32_t kDeathLifeDepleted = 10; // the reason the randomizer's token graph saves on
inline constexpr std::uint32_t kDeathPickedUp = 4;      // the reason a touch with no get event asks
inline constexpr std::uint64_t kPickupSlot = 0x380;     // component table -> the actor's pickup component C
inline constexpr std::uint64_t kPickupOwner = 0x18;     // C: its actor
inline constexpr std::uint64_t kPickupFlags = 0x40;     // C: u32
inline constexpr std::uint32_t kEventPlayed = 0x04000000;  // C's flags, bit 26: its get event was played (the death asks 10, not 4)
inline constexpr std::uint32_t kEventRunning = 3;       // the EventMember's state while its event runs
inline constexpr std::uint32_t kEventEnded = 4;         // and at the end, the game's own test (main+0x2e896e8)

inline constexpr std::uint64_t kWalkUs = 100'000;  // one walk
inline constexpr unsigned kGsGrace = 5;            // walks after the event's end the game has to end it itself
inline constexpr unsigned kGsAskEvery = 5;         // walks between two asks
inline constexpr unsigned kGsAskMost = 12;
inline constexpr unsigned kStuckWalks = 5;         // walks a reason 4 death may take; and walks after our delete
// Owner question 1 of the design: true = the Skulltula stays dead and the ammo is lost, as in the plain game; false = the
// item only goes (the NET, for every case) and the Skulltula comes back until the ammo fits.
inline constexpr bool kNoRoomCountsAsTaken = true;
inline constexpr unsigned kLinesMost = 24;         // state lines an actor may write

// The randomizer's names (pickup_pack/kit.rs): a pickup's own name and "_GH" (HANG, hangs where the token hangs: every
// Skulltula's item since v0.7.0, slice/skull_kit.rs kit_actor) or "_GS" (SUFFIX, falls to the floor: before v0.7.0).
// Both carry the token's graph and death table, so both are saved by death reason 10 alone. The one name test: the world
// sync's (CoopWorld::IsSeedGoldDrop) is this one.
inline constexpr std::array<std::string_view, 2> kGsSuffixes{"_GH", "_GS"};
inline constexpr std::string_view kGsPrefix = "Obj_";
inline bool IsGsItem(std::string_view name) {
    if (!name.starts_with(kGsPrefix)) {
        return false;
    }
    for (const std::string_view suffix : kGsSuffixes) {
        if (name.size() > kGsPrefix.size() + suffix.size() && name.ends_with(suffix)) {
            return true;
        }
    }
    return false;
}

// Solo: whether the actor list is walked now. `known`: an item is followed; `tokens`: the seed shuffles the Skulltulas;
// `window`: our game's event runs, or ended a moment ago; `seed`: this run may play a seed (the plain game has no such item).
inline bool SoloWalks(bool known, bool tokens, bool window, bool seed) {
    return known || tokens || (window && seed);
}

// The kinds whose get event for a full or missing pouch the randomizer (since v0.8.0) turned off (slice/skull_kit.rs).
// In older seeds the event plays with no room too: the bit set early changes nothing there.
inline constexpr std::array<std::string_view, 5> kQuietAmmo{
    "Obj_Bomb", "Obj_ArrowBundle_Small", "Obj_ArrowBundle_Medium", "Obj_ArrowBundle_Large", "Obj_DekuSeed"};
inline bool IsQuietAmmoKit(std::string_view name) {
    if (!IsGsItem(name)) {
        return false;
    }
    name.remove_suffix(kGsSuffixes[0].size());  // (both suffixes are as long)
    for (const std::string_view kind : kQuietAmmo) {
        if (name == kind) {
            return true;
        }
    }
    return false;
}
static_assert(kGsSuffixes[0].size() == kGsSuffixes[1].size());

// Whether a death is under way, as the game's pickup update tests it before it asks (main+0x2e891f0, 0x2e89b14): bit 0
// alone is a death asked before and over (its steps, bits 1-3, are 0 again), and the game asks again then.
inline bool DeathAsked(std::uint32_t life_word) {
    return (life_word & 1) != 0 && (life_word & 0x6000) != 0x2000 && (life_word & 0xe) != 0;
}
// Dying as picked up with no get event: with the token's death table this never ends by itself.
inline bool DyingPickedUp(std::uint32_t life_word) {
    return DeathAsked(life_word) && ((life_word >> 4) & 0xf) == kDeathPickedUp;
}
inline bool Refuses(std::uint16_t bits) { return (bits & 0x20) != 0; }

using Stamp = std::array<std::uint64_t, 3>;  // what tells an actor from another at the same address

// One such actor as a walk read it.
struct Seen {
    std::uint64_t address = 0;
    std::string name;
    Stamp stamp{};
    std::uint64_t placement = 0;
    std::uint32_t member_state = 0;
    std::uint32_t life_word = 0;
    bool refuse = false;
    bool ready = false;  // awake, and its EventMember and L were read: no get event is counted otherwise
    bool awake = false;  // awake, and L's word was read: enough for the bit and the NET
    std::uint64_t pickup = 0;        // C (0: none read)
    std::uint64_t pickup_owner = 0;  // [C + kPickupOwner]: the actor itself, or C is not what we take it for
    std::uint32_t pickup_flags = 0;
};

// What a walk wants done to an actor, on the game's thread.
struct Want {
    bool ask = false;     // its death with reason 10 (after its get event)
    bool flag = false;    // kEventPlayed set in its C
    bool remove = false;  // deleted (NET): once per actor
};

class Items {
public:
    // One actor in one walk.
    Want Step(const Seen& s) {
        auto it = items_.find(s.address);
        if (it != items_.end() && it->second.stamp != s.stamp) {
            items_.erase(it);  // the address is another actor's now
            it = items_.end();
        }
        if (it == items_.end()) {
            it = items_.emplace(s.address, Item{s.name, s.stamp}).first;
            lines_.push_back(Head(s.name, s.address) + " (placement " + Hex(s.placement, 16) +
                             ") seen: a Gold Skulltula item");
        }
        Item& item = it->second;
        Want want;
        if (s.awake) {
            item.life = s.life_word;
            want.flag = WantFlag(item, s);
        }
        want.remove = WantRemove(item, s);
        want.ask = !item.removed && WantAsk(item, s);
        return want;
    }

    // After a whole walk: the actors that are gone are forgotten.
    void Keep(const std::unordered_set<std::uint64_t>& alive) {
        for (auto it = items_.begin(); it != items_.end();) {
            const Item& item = it->second;
            if (alive.contains(it->first)) {
                ++it;
                continue;
            }
            const std::string head = Head(item.name, it->first);
            if (item.removed) {
                lines_.push_back(head + " gone after our delete");
            } else if (item.asks != 0) {
                lines_.push_back(head + " gone after our ask");
            } else if (item.flagged && !item.had_event) {
                // (Its death may run between two walks: a life word with no death asked can also be a scene left.)
                lines_.push_back(DeathAsked(item.life)
                                     ? head + " ended with no get event (life " + Hex(item.life, 8) +
                                           "): taken with no room"
                                     : head + " gone with no get event (life " + Hex(item.life, 8) +
                                           "): taken with no room, or the scene was left");
            }
            it = items_.erase(it);
        }
    }

    bool Empty() const { return items_.empty(); }
    void Clear() { items_.clear(); }
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

private:
    struct Item {
        std::string name;
        Stamp stamp{};
        std::uint32_t state = 0;
        unsigned state_walks = 0;
        unsigned ended_walks = 0;
        unsigned asks = 0;
        unsigned lines = 0;
        bool had_event = false;
        bool done = false;
        std::uint32_t life = 0;       // the last life word read
        bool flagged = false;         // its bit was wanted (said once)
        bool pickup_said = false;     // no pickup component (said once)
        unsigned pickup_walks = 0;    // awake walks with none
        unsigned stuck_walks = 0;     // walks in a row dying with reason 4
        bool removed = false;         // its delete was wanted
        unsigned removed_walks = 0;
    };

    // The bit, wanted until a walk reads it set (a write may be dropped: the actor asleep in that frame).
    bool WantFlag(Item& item, const Seen& s) {
        if (!kNoRoomCountsAsTaken || !IsQuietAmmoKit(s.name) || DeathAsked(s.life_word)) {
            return false;
        }
        if (s.pickup == 0 || s.pickup_owner != s.address) {
            if (++item.pickup_walks == kStuckWalks && !item.pickup_said) {
                item.pickup_said = true;
                lines_.push_back(Head(s.name, s.address) + ": no pickup component (owner " + Hex(s.pickup_owner, 1) +
                                 "): left to the net");
            }
            return false;
        }
        if ((s.pickup_flags & kEventPlayed) != 0) {
            return false;
        }
        if (!item.flagged) {
            item.flagged = true;
            lines_.push_back(Head(s.name, s.address) + ": pickup flags " + Hex(s.pickup_flags, 8) +
                             ", event-played bit set");
        }
        return true;
    }

    // NET: dying with reason 4 for kStuckWalks walks in a row. One delete, and one line when it did nothing.
    bool WantRemove(Item& item, const Seen& s) {
        if (item.removed) {
            if (++item.removed_walks == kStuckWalks) {
                lines_.push_back(Head(s.name, s.address) + " still there " + std::to_string(kStuckWalks) +
                                 " walks after the delete: left alone");
            }
            return false;
        }
        if (!s.awake) {
            return false;
        }
        if (!DyingPickedUp(s.life_word)) {
            item.stuck_walks = 0;
            return false;
        }
        if (++item.stuck_walks < kStuckWalks) {
            return false;
        }
        item.removed = true;
        lines_.push_back(Head(s.name, s.address) + " dying with reason " + std::to_string(kDeathPickedUp) + " for " +
                         std::to_string(kStuckWalks) + " walks (life " + Hex(s.life_word, 8) + ", flags " +
                         Hex(s.pickup_flags, 8) + "): removed, its Skulltula comes back");
        return true;
    }

    // The death the game asks as the get event ends, still missing a little after it.
    bool WantAsk(Item& item, const Seen& s) {
        if (!s.ready) {
            return false;
        }
        ++item.state_walks;
        if (s.member_state != item.state) {
            if (item.lines < kLinesMost) {
                ++item.lines;
                lines_.push_back(Head(s.name, s.address) + " get event: member state " + std::to_string(item.state) +
                                 "->" + std::to_string(s.member_state) + " (after " +
                                 std::to_string(item.state_walks) + " walks)");
            }
            item.state = s.member_state;
            item.state_walks = 0;
        }
        if (s.member_state == kEventRunning) {  // its event runs (again): counted from its end
            item.had_event = true;
            item.ended_walks = item.asks = 0;
            item.done = false;
            return false;
        }
        if (s.member_state == kEventEnded) {
            item.had_event = true;
        }
        if (!item.had_event || item.done) {
            return false;
        }
        const unsigned walks = ++item.ended_walks;
        if (walks < kGsGrace || (walks - kGsGrace) % kGsAskEvery != 0) {
            return false;
        }
        const bool last = walks >= kGsGrace + kGsAskEvery * kGsAskMost;
        if (last) {
            item.done = true;
            lines_.push_back(Head(s.name, s.address) + " still alive after " + std::to_string(item.asks) + " asks " +
                             LifeText(s) + ": left alone");
            return false;
        }
        if (DeathAsked(s.life_word)) {
            return false;  // the game (or our last ask) has it dying already
        }
        if (item.asks++ == 0) {
            lines_.push_back(Head(s.name, s.address) + " alive " + std::to_string(walks) +
                             " walks after its get event " + LifeText(s) + ": the game's death (reason " +
                             std::to_string(kDeathLifeDepleted) + ") asked");
        }
        return true;
    }

    static std::string Hex(std::uint64_t v, int width) {
        char text[24];
        std::snprintf(text, sizeof text, "%0*llx", width, static_cast<unsigned long long>(v));
        return text;
    }
    static std::string Head(const std::string& name, std::uint64_t address) { return name + " 0x" + Hex(address, 1); }
    static std::string LifeText(const Seen& s) {
        return "(life " + Hex(s.life_word, 8) + " refuse " + (s.refuse ? "1" : "0") + ")";
    }

    std::unordered_map<std::uint64_t, Item> items_;
    std::vector<std::string> lines_;
};

} // namespace CoopGsItem
