// SPDX-License-Identifier: GPL-3.0-or-later
//
// Elites in the story (docs/play-online.md "Story elites"): in a session of two or more players, at most one placed
// ReDead or Gibdo of an area is an elite. It is the Trial of Courage's elite (coop_rogue_elite.h: its kind's own
// lasting effect key is the tell), with less life than the arena's: x1.5 on top of what Difficulty gives it.
// The pick is made from the placement data only, so every game names the same enemy with no message, whatever it has
// loaded and whenever it joined. Pure: no game; tested in tests/lichii/story_elite_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_difficulty.h"

namespace CoopStoryElite {

inline constexpr unsigned kNormalChancePct = 5;  // of each eligible placement (Normal and Custom)
inline constexpr unsigned kHardChancePct = 10;   // (Easy: 0)

unsigned ChancePct(CoopDifficulty::Preset preset);
// A placed ReDead or Gibdo that no puzzle, key, shutter or event uses, and that the game does not make again.
bool Eligible(std::string_view name, std::uint64_t hash);
// The elite of the area that holds `hash`: of its eligible placements whose roll is under the chance, the one with the
// lowest roll. Nothing: the area has none (or `hash` is in no area: a made actor, a mod's placement).
std::optional<std::uint64_t> EliteOfArea(std::uint64_t hash, CoopDifficulty::Preset preset);
// Whether the enemy `name` placed with `hash` is an elite for `players` in the session.
bool IsElite(std::string_view name, std::uint64_t hash, CoopDifficulty::Preset preset, unsigned players);
// What the elite is scaled by (CoopDifficulty::RoguePercents): the percents it would have had, its life x1.5
// (at most the Trial's most, kMaxHpPct).
std::uint64_t Percents(std::string_view name, std::uint64_t hash, const CoopDifficulty::Values& values, bool no_spot);

// ---- The extras: the name on the hearts line, a heart of one's own, the gold colour, the Captain's death stagger ----

inline constexpr float kStaggerM = 8.0f;                 // enemies of the elite's kind this near stagger at its death
inline constexpr std::uint64_t kStaggerMs = 2000;        // the game's own stun, ended by us after this
inline constexpr std::uint64_t kHeartReleaseMs = 5000;   // the heart's create is asked and then let go this long
inline constexpr std::uint64_t kHeartKeepMs = 30000;     // and kept out of the drop share this long
inline constexpr float kHeartLiftM = 0.5f;               // above the elite's place
inline constexpr std::uint32_t kGoldRgb = 0xFFC83C;      // the elite's materials are multiplied by this (sRGB)

// "ReDead" or "Gibdo" (the game's own names of them), "" for another actor.
std::string_view ShortName(std::string_view actor);

// The elites here now (actor -> short name): the walk writes, the game's thread reads (the hearts' name, the gold).
class Board {
public:
    void Set(std::map<std::uint64_t, std::string> elites);
    std::optional<std::string> NameOf(std::uint64_t actor) const;
    std::vector<std::uint64_t> Actors() const;

private:
    mutable std::mutex mutex_;
    std::map<std::uint64_t, std::string> elites_;
};
Board& TheBoard();

// An elite dies once: seen alive (life > 0), then seen with none. One never seen alive (joined late) does not.
class Deaths {
public:
    bool Step(std::uint64_t hash, std::int32_t life);
    void Reset() { alive_.clear(); }

private:
    std::set<std::uint64_t> alive_;
};

// The heart each game makes of its own where an elite died (never told to the others).
struct Heart {
    std::uint64_t number = 0;    // from 1, for the director's key
    std::uint64_t address = 0;   // its actor once the director made it
    std::array<float, 3> at{};
    std::uint64_t since_ms = 0;
};
class Hearts {
public:
    void Add(std::array<float, 3> at, std::uint64_t now_ms);
    void Bound(std::uint64_t number, std::uint64_t address);
    // The ones still kept (older than kHeartKeepMs are dropped).
    const std::vector<Heart>& Step(std::uint64_t now_ms);
    void Reset() { hearts_.clear(); }

private:
    std::vector<Heart> hearts_;
    std::uint64_t made_ = 0;
};

// The stuns the Captain's death asks for: the walk asks, the game's thread starts them and ends them after kStaggerMs.
class Staggers {
public:
    struct Act {
        std::uint64_t actor = 0;
        std::uint64_t vtable = 0;  // the actor's when asked: another there since is left alone
        bool start = false;        // else end
    };
    void Ask(std::uint64_t actor, std::uint64_t vtable);
    bool Pending() const;
    std::vector<Act> Due(std::uint64_t now_ms);

private:
    struct Entry {
        std::uint64_t actor = 0;
        std::uint64_t vtable = 0;
        std::uint64_t started_ms = 0;  // 0: not yet
    };
    mutable std::mutex mutex_;
    std::vector<Entry> entries_;
};
Staggers& TheStaggers();

}  // namespace CoopStoryElite
