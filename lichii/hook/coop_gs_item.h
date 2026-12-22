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
// Pure: the reads and the call are coop_objects.cpp's (GsWalk, GsCaller). Solo and in a session alike; nothing is sent.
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
inline constexpr std::uint32_t kEventRunning = 3;       // the EventMember's state while its event runs
inline constexpr std::uint32_t kEventEnded = 4;         // and at the end, the game's own test (main+0x2e896e8)

inline constexpr std::uint64_t kWalkUs = 100'000;  // one walk
inline constexpr unsigned kGsGrace = 5;            // walks after the event's end the game has to end it itself
inline constexpr unsigned kGsAskEvery = 5;         // walks between two asks
inline constexpr unsigned kGsAskMost = 12;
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

// Whether a death is under way, as the game's pickup update tests it before it asks (main+0x2e891f0, 0x2e89b14): bit 0
// alone is a death asked before and over (its steps, bits 1-3, are 0 again), and the game asks again then.
inline bool DeathAsked(std::uint32_t life_word) {
    return (life_word & 1) != 0 && (life_word & 0x6000) != 0x2000 && (life_word & 0xe) != 0;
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
    bool ready = false;  // awake, and its EventMember and L were read: nothing is counted otherwise
};

class Items {
public:
    // One actor in one walk. True: ask its death now.
    bool Step(const Seen& s) {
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

    // After a whole walk: the actors that are gone are forgotten.
    void Keep(const std::unordered_set<std::uint64_t>& alive) {
        for (auto it = items_.begin(); it != items_.end();) {
            if (alive.contains(it->first)) {
                ++it;
                continue;
            }
            if (it->second.asks != 0) {
                lines_.push_back(Head(it->second.name, it->first) + " gone after our ask");
            }
            it = items_.erase(it);
        }
    }

    bool Empty() const { return items_.empty(); }
    void Clear() { items_.clear(); }
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

private:
    static std::string Hex(std::uint64_t v, int width) {
        char text[24];
        std::snprintf(text, sizeof text, "%0*llx", width, static_cast<unsigned long long>(v));
        return text;
    }
    static std::string Head(const std::string& name, std::uint64_t address) { return name + " 0x" + Hex(address, 1); }
    static std::string LifeText(const Seen& s) {
        return "(life " + Hex(s.life_word, 8) + " refuse " + (s.refuse ? "1" : "0") + ")";
    }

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
    };
    std::unordered_map<std::uint64_t, Item> items_;
    std::vector<std::string> lines_;
};

} // namespace CoopGsItem
