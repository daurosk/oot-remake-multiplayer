// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bongo Bongo's small hands in a multiplayer fight (docs/boss-multiplayer.md, "Bongo Bongo"): now and then a few small
// hands come at different players, by how many players stand in his room now (not down, not left). Solo, the option off
// (CoopEnhance::ForFight) or one player standing: none.
//
// A small hand is the game's own Enemy_Floormaster_Little, made by the spawn director in the game that runs him and
// shared as an ordinary enemy (Sync::ShareFight), so each one is run by the game of the player nearest to it. It has no
// Floormaster, so it has nothing to grow back into. While one holds a player the game takes no hit on it: here another
// player's hit goes through, and one that has held for kHoldMs is taken off the same way.
//
// Pure. Tests: tests/lichii/bongo_hands_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <vector>

namespace CoopBongoHands {

using Point = std::array<float, 3>;

inline constexpr std::string_view kBongo = "Enemy_DungeonBoss_BongoBongo";
inline constexpr std::string_view kHand = "Enemy_Floormaster_Little";
inline constexpr std::uint8_t kRoom = 6;  // CoopBoss::Rooms(): his room

struct Rules {
    unsigned wave = 0;        // new hands at once: one per two players, rounded up
    unsigned most_alive = 0;  // alive at once
    bool operator==(const Rules&) const = default;
};
// `on` false or one player: none.
Rules For(bool on, unsigned players);
// In his room: by the drum's middle `drum` (its skin's height), at most kRoomM off and in the room's height.
inline constexpr float kRoomM = 22.0f;
bool Near(const Point& at, const Point& drum);

class Hands {
public:
    static constexpr std::uint64_t kFirstMs = 20'000;    // from the fight's start to the first wave
    static constexpr std::uint64_t kGapMs = 30'000;      // from one wave to the next
    static constexpr std::uint64_t kCalmMs = 5'000;      // none this long after his eye was open
    static constexpr std::uint64_t kBindWaitMs = 4'000;  // one not made by then is given up
    static constexpr std::uint64_t kHoldMs = 4'000;      // a hold's longest time
    static constexpr std::uint64_t kAgainMs = 2'000;     // a hand told to go that is still there is told again
    static constexpr float kFromPlayerM = 5.0f;          // where one starts, from its player
    static constexpr float kClearM = 3.5f;               // ... and at least this far from every player
    static constexpr float kApartM = 2.0f;               // ... and from every other hand

    static constexpr float kDrumM = 8.5f;                // ... on the drum: a player is safe to 9.4 m, off it at 10.9

    struct Seen {
        std::uint64_t address = 0;
        Point at{};
        bool dead = false;
        bool ours = false;    // this game runs it
        bool no_hit = false;  // ours: the game takes no hit on it now
    };
    struct Made {
        std::uint64_t key = 0;
        Point at{};
        std::uint64_t asked_ms = 0;
        std::uint64_t address = 0;  // once the director made it
        bool gone = false;
    };

    // One walk while he is alive, in every game of the fight; only the one that runs him (`ours`) makes any. `open`: his
    // eye is open. `players`: those in his room; `drum` its middle. Every game keeps the time of the last wave by the hands it sees, so a
    // hand-over makes no wave twice (with no rules too: a wave due while one player stands is let pass). Answers how many were added.
    unsigned Plan(const Rules& rules, bool ours, bool open, const std::vector<Seen>& seen,
                  const std::vector<Point>& players, const Point& drum, std::uint64_t now_ms);
    // The hands of ours that are to go now: all when he is dead or gone (`over`), else those holding too long.
    std::vector<std::uint64_t> LetGo(const std::vector<Seen>& seen, bool over, std::uint64_t now_ms);
    // One LetGo answered had been told before and is still there: it did not take the hit it was told with.
    bool ToldAgain(std::uint64_t address) const { return again_.contains(address); }
    // The director's actors, key to actor: answers those bound just now, to be shared.
    std::vector<std::uint64_t> Bind(const std::map<std::uint64_t, std::uint64_t>& live);
    void Keep(const std::vector<std::uint64_t>& actors);  // the whole walk: one of ours not in it is gone
    bool Waiting() const;  // one is asked and not bound yet
    const std::vector<Made>& All() const { return made_; }
    void Reset() { *this = {}; }

private:
    std::vector<Made> made_;
    std::set<std::uint64_t> known_;                // the living hands seen last walk
    std::map<std::uint64_t, std::uint64_t> held_;  // ours that take no hit: since when
    std::map<std::uint64_t, std::uint64_t> told_;  // told to go: when
    std::set<std::uint64_t> again_;                // ... more than once
    bool started_ = false;
    std::uint64_t next_ms_ = 0;
    std::uint64_t calm_until_ms_ = 0;
    std::uint64_t next_key_ = 1;
};

}  // namespace CoopBongoHands
