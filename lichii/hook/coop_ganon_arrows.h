// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ganon's first half in a multiplayer fight: light arrows do nothing while his helpers live, and his down takes the
// arrows of several players (docs/boss-multiplayer.md, "Ganon's light arrows"). Rules only, no game code here: the game
// that runs him counts, the others read its count from his state. Alone, or with the option off, it says nothing and
// one arrow puts him down, as in the game.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace CoopGanonArrows {

struct Numbers {
    std::uint64_t clear_ms = 2'000;      // refused this long after the last helper is gone
    std::uint64_t say_ms = 8'000;        // "protected" at most this often
};
inline constexpr Numbers kNumbers{};

// Hits for his down, each from another player: half the players who are up, rounded up, at least 2 (16 players: 8). One alone: 1, as the game.
constexpr unsigned Need(unsigned up) { return up < 2 ? 1 : std::max(2u, (std::min(up, 16u) + 1) / 2); }

// The count as it goes with his state: who has hit, bit 0 is player 1. Each player counts once until he is down, so
// the players are the count.
constexpr std::int32_t Pack(std::uint16_t who) { return who; }
constexpr std::optional<std::uint16_t> Unpack(std::int32_t v) {
    if (v < 0 || v > 0xffff) return std::nullopt;  // (not ours: a newer game's)
    return static_cast<std::uint16_t>(v);
}

struct Look {
    bool on = false;         // his first half, alive, a multiplayer fight
    bool ours = false;       // this game runs him
    bool down = false;       // he is down, or his tail is open
    std::uint64_t body = 0;  // his actor
    unsigned up = 0;         // players who are up
    unsigned helpers = 0;    // helpers alive
    std::optional<std::int32_t> theirs;  // his owner's count; ours: the one that came with him
};

class Arrows {
public:
    enum class Answer : std::uint8_t {
        game,       // not our matter: as the game does
        refused,    // his helpers protect him
        again,      // this player has one in already: another one is needed
        counted,
        down,       // the last one: he goes down now
    };

    // One walk. True: he goes down now with no new hit (fewer players are needed than have hit).
    bool Walk(const Look& look, std::uint64_t now_ms);
    // A light arrow of `player` (1..16) hit him. In his owner's game only.
    Answer Hit(std::uint8_t player, std::uint64_t now_ms);

    // The light shock is switched off on his body (every game of the fight, his copies too).
    bool Held() const { return look_.on && look_.up >= 2 && !look_.down && !let_; }
    bool Protected(std::uint64_t now_ms) const;
    unsigned Hits() const { return static_cast<unsigned>(std::popcount(who_)); }
    unsigned Needed() const { return Need(look_.up); }
    std::int32_t State() const { return Pack(who_); }
    // The lines for the player, each once: a new count, and "protected" after a refused arrow of ours.
    std::optional<std::string> Line();
    // Why an arrow of our own did nothing, told to our player only: his helpers live, or ours is in already.
    void Refused(std::uint64_t now_ms);
    void Again(std::uint64_t now_ms);
    bool In(std::uint8_t player) const { return player >= 1 && player <= 16 && (who_ >> (player - 1) & 1) != 0; }
    bool On() const { return look_.on && look_.up >= 2; }
    bool Ours() const { return look_.ours; }
    // Once per down: enough have hit, his owner's game starts the light shock itself now that it is let in.
    bool TakeGo() { return std::exchange(go_, false); }

private:
    void Clear();
    Look look_;
    std::uint16_t who_ = 0;
    bool let_ = false;                       // the last hit is in: until he is down the game may take it
    std::uint64_t let_ms_ = 0;
    std::uint64_t helpers_ms_ = 0;           // when a helper was last alive
    bool helpers_met_ = false;
    std::uint64_t said_ms_ = 0;
    bool said_ = false;
    std::uint64_t again_ms_ = 0;
    bool again_ = false;
    bool go_ = false;
    unsigned told_ = 0;                      // the count the player was told
    std::optional<std::string> line_;
};

inline constexpr std::uint64_t kLetMs = 1'500;  // he is not down by then: held again, the count stays

constexpr std::string_view NameOf(Arrows::Answer a) {
    switch (a) {
    case Arrows::Answer::refused: return "refused, his helpers live";
    case Arrows::Answer::again: return "this player's is in already";
    case Arrows::Answer::counted: return "counted";
    case Arrows::Answer::down: return "the last one";
    default: return "as the game";
    }
}

// The one fight of this game. Every use holds its lock (the object walk, the sync, the notices).
struct Shared {
    std::mutex mutex;
    Arrows arrows;
};
Shared& TheFight();

}  // namespace CoopGanonArrows
