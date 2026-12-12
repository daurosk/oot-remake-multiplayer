// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rows 514/515/520/522/527 (reports design-fix-heart-restore, phase 1): co-op saves of 0.13.3-0.13.6 lost heart
// containers (a 4th heart piece or a boss's container whose MaxLife rise never reached the save). The save still
// holds what was taken: each placed heart piece's and heart container's 64-bit key, each heart chest's opened flag
// and each reward piece's flag (the kit's one-time list names them, `heart` lines, coop_pickups.h; phase 2: the
// chests and rewards, from the game's own heart piece map anchors) and the piece count
// (PouchData.Obj_Heart_Piece.StockNum). At the host's own
// save load the hearts the taken ones give are counted, and a MaxLife below that is raised once, through our Link's
// Life component (coop_cheat_give.h LinkBackedFlags), so the flag watcher sends it as any container rise (max rule).
// Raise only: a list that misses a source under-counts (no change); the StockNum guard refuses when the count does
// not add up. No emulator code: tested in tests/lichii/heart_restore_test.cpp.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop_pickups.h"

namespace CoopHeartRestore {

inline constexpr std::int32_t kStartMaxLife = 3 * 4;              // a new file's three hearts (quarters)
inline constexpr std::uint32_t kMaxLifeHash = 0xfbe01da1u;         // PlayerStatus.MaxLife (game_items.cpp)
inline constexpr std::uint32_t kPieceCountHash = 0x51ec97b3u;      // PouchData.Obj_Heart_Piece.StockNum (count rule)

// The taken heart sources of the save, read from its 64-bit-key flags and named Bools.
struct Taken {
    int containers = 0;
    int pieces = 0;   // every piece: placed, in a chest, a reward
    int chests = 0;   // of `pieces`: from a chest (its opened flag)
    int rewards = 0;  // of `pieces`: a reward (NPC, minigame, scrub)
    int unread = 0;   // flags the store could not read (counted as not taken: never an over-raise)
};
Taken Count(coop::host::FlagStore& game, const std::vector<CoopPickups::OneTimeHeart>& hearts);

// MaxLife the taken ones give: start + a heart per container + a heart per four pieces, at most the game's 20 hearts.
std::int32_t Expected(const Taken& taken);

struct HeartView {
    bool seed_served = false;   // a randomizer seed is served (CoopModShare::HelloSeeds non-empty)
    bool mod_list = false;      // the one-time list's `served` is a mod's saved values list (not the game's own)
    bool list = false;          // a one-time list with heart lines
    std::string list_why;       // !list: why there is none (the list's load note, the start merge's own lines)
    std::optional<std::int32_t> max_life;
    std::optional<std::int32_t> piece_count;
    Taken taken;
};

enum class Kind { wait, ok, raise, refused };
struct Decision {
    Kind kind = Kind::wait;
    std::int32_t to = 0;   // raise: the new MaxLife
    std::string reason;    // refused: why
};
Decision Decide(const HeartView& view);

// The always-on log line of a host load's check (design 4.4), without the "coop: " head.
std::string LogLine(const HeartView& view, const Decision& decision);

// Once per own save load (and at a session's start), host only. The hook calls Frame only while its gates hold
// (our Link present and not in an event, no load window, MaxLife not held lower or capped).
class Check {
public:
    void Arm() {
        armed_ = true;
        said_wait_ = false;
        said_failed_ = false;
    }
    bool Armed() const { return armed_; }
    struct Out {
        std::string log;   // a line to log (empty: none)
        std::string chat;  // a line for the chat (empty: none)
    };
    // `seed_served`: nullopt while the mods are not hashed yet (waits, one log line). `list`: the session's one-time
    // list, null when none was read. Writes MaxLife into `game` (a LinkBackedFlags in the hook) on a raise.
    // list_why: no list (or none with heart lines): why, for the refusal line (empty: the old advice).
    Out Frame(coop::host::FlagStore& game, std::optional<bool> seed_served, const CoopPickups::OneTime* list,
              std::string_view list_why = {});

private:
    bool armed_ = false;
    bool said_wait_ = false;
    bool said_failed_ = false;
};

}  // namespace CoopHeartRestore
