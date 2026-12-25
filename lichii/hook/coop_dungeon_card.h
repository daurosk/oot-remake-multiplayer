// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dungeon report card (docs/dungeon.md, "Report card"): after a dungeon boss, one card with the time, the enemies, the
// chests and one kind title for each player. Each game counts only its own deeds (coop_deeds.h) and publishes them as
// one mod data value (mod "coop.card", key "deeds"); no new message. No emulator code: tested on its own.
//
// Threads: the module frame calls Frame; the native step calls Show and Lines. Card has no lock of its own.
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace CoopDungeonCard {

inline constexpr const char* kModId = "coop.card";
inline constexpr const char* kKey = "deeds";
inline constexpr std::uint8_t kVersion = 1;
inline constexpr std::size_t kSize = 14;
inline constexpr std::uint64_t kSettleMs = 3'000;  // after the boss: the others' values arrive
inline constexpr std::uint64_t kJoinMs = 5'000;    // a death learned this soon after we came in: it fell before
inline constexpr std::uint64_t kPageMs = 5'000;
inline constexpr std::uint64_t kShownMs = 10'000;  // at least
inline constexpr std::size_t kPlayersPerPage = 4;

struct Deeds {
    std::uint8_t room = 0;  // CoopBoss room 0..7
    std::uint16_t hits = 0;
    std::uint16_t revives = 0;
    std::uint16_t pots = 0;
    std::uint16_t enemies = 0;
    std::uint32_t seconds = 0;
};

// u8 version, u8 room, u16 hits, u16 revives, u16 pots, u16 enemies, u32 seconds; little-endian.
std::vector<std::uint8_t> Encode(const Deeds& d);
// An unknown version or a wrong length: nothing.
std::optional<Deeds> Decode(std::span<const std::uint8_t> bytes);

struct Player {
    std::string name;
    std::optional<Deeds> deeds;  // none, or for another dungeon: "-"
};

struct Lines {
    std::string head;
    std::vector<std::pair<std::string, std::string>> players;  // name, title ("-": nothing told)
    std::string foot;
};

// The card's text for `room`. `tr` translates one of our English strings.
Lines Build(std::uint8_t room, std::span<const Player> players, std::uint32_t chests,
            std::string (*tr)(const char*));

struct In {
    std::uint64_t now_ms = 0;
    std::optional<std::uint8_t> room;  // our scene's dungeon (its boss's room), if it is one
    bool at_boss = false;              // in that boss's room or at its door
    bool trial = false;                // a Trial of Courage run is on: its arena may be in a dungeon's scene
    std::span<const std::uint8_t> beaten;
    // Taken from CoopDeeds::Tally() since the last frame.
    std::uint32_t hits = 0, revives = 0, pots = 0, enemies = 0;
    std::uint32_t chests = 0;  // of our dungeon, opened now
};

class Card {
public:
    // Counts, and finds the boss beaten in a dungeon we were in.
    void Frame(const In& in);
    // A frame with no session: the counts stay, its time is not ours in the dungeon.
    void Away() { last_ms_ = 0; }
    // What to publish now; nothing before a boss we saw fall.
    std::optional<Deeds> Ours() const { return ours_; }
    // The dungeon whose card waits or is open.
    std::optional<std::uint8_t> Due() const { return due_; }
    std::uint32_t Chests() const;
    // Each frame while a card is due. `held`: something else is on screen. `close`: A was pressed.
    // Returns the page to show, or nothing.
    std::optional<std::size_t> Show(std::uint64_t now_ms, bool held, bool close, std::size_t players);
    // The title screen: another save may come.
    void Clear();

private:
    struct Dungeon {
        Deeds deeds;
        std::uint64_t ms = 0;
        std::uint32_t chests = 0;
        bool carded = false;  // its card is over, or its boss was dead when we came
    };
    std::map<std::uint8_t, Dungeon> dungeons_;
    std::optional<std::uint8_t> due_;
    std::optional<Deeds> ours_;
    std::uint64_t due_ms_ = 0;
    std::uint64_t shown_ms_ = 0;  // time on screen
    std::uint64_t last_ms_ = 0;
    std::uint64_t last_show_ms_ = 0;
    bool at_boss_ = false;
};

// The game's one card: the module frame fills it, the native step shows it.
struct State {
    std::mutex mutex;
    Card card;
    std::vector<Player> players;  // in number order
};
inline State& TheState() {
    static State s;
    return s;
}

}  // namespace CoopDungeonCard
