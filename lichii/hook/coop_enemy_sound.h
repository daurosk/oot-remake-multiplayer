// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy sounds (build-sync-net-lanes-0144 P3, ENEMY_SOUND 502, docs/protocol.md "Enemy sounds"): a sound the game
// itself starts on a shared enemy that our game owns (its SLink user, [[[actor + 0x270] + 0x68] + 0x78]) goes to the
// others in our place by the enemy's id and the asset's name; each other game starts the same name on its copy of that
// enemy with the game's own two calls (0x43db00 finds the asset in the copy's user, 0x440630 starts it, as the Link
// copies' sounds, coop_link_sound.h), so the game places it at the copy.
// - The owner decides: only the owner's starts are sent, a copy's own starts never are.
// - One sound, not two: a copy's own game may start the same name itself (an animation's sound on the owner's
//   animation replayed on it). Within kSameMs of each other only the first plays: a replay is not started over a
//   copy's own start of that name, and a copy's own start right after the replay of that name is answered (the wrap's
//   phase 0 skips the game's function, as for our enemy form's emits).
// - Our own replays pass the wrap untouched (their asset cell is in our block).
// Nothing shared or heard (alone, co-op idle): no call is made and no memory taken. Guest access and game calls come
// through CoopPuppet::Guest / Call, so the tests run it without a game.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopPuppet {
class Guest;
struct Call;
}

namespace CoopEnemySound {

inline constexpr std::size_t kCaughtMax = 32;        // kept between two frames, then dropped
inline constexpr std::uint64_t kRepeatMs = 80;       // one enemy's same name again this soon: not sent
inline constexpr std::uint32_t kSendPerSecond = 30;  // sent per second, all our enemies together
inline constexpr std::size_t kQueueMax = 16;         // heard and waiting; the oldest goes
inline constexpr std::uint64_t kStaleMs = 400;       // older than this when it could play: dropped
inline constexpr std::uint32_t kPlayPerSecond = 24;  // started per second, all copies together
inline constexpr std::uint64_t kSameMs = 500;        // a copy's own start and a replay of one name this close: one
inline constexpr std::size_t kPlaysPerFrame = 2;     // searches started per game frame
inline constexpr std::size_t kNotesMax = 32;         // distinct "not in its user" names said
// review-0144-af: the owner's stop of a looped asset is not sent, so a replay is stopped by the game's own handle kill
// after kLongestMs (as the Link copies' sounds, CoopLinkSound::kLongestMs), when the same name starts again on that
// copy, or when its handle is needed for a newer one; a one-shot has ended by then (the kill does nothing).
inline constexpr std::uint64_t kLongestMs = 3000;

using Read = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;

// The objects' share step (the present thread): the sound users of the shared enemies our game owns now, and our
// copies of the others' (actor and user, by id). Each call replaces the last list.
struct Ours {
    std::uint64_t user = 0;
    coop::protocol::ObjectId id;
};
struct Copy {
    coop::protocol::ObjectId id;
    std::uint64_t actor = 0;
    std::uint64_t user = 0;
};
void SetOurs(std::vector<Ours> ours);
void SetCopies(std::vector<Copy> copies);

// The emit wrap's phase 0 (any game thread; quick when nothing is shared: one atomic read). x0 the user, x1 the asset
// cell. Keeps the name when the user is one of our enemies'. Returns true when the game's own emit is to be answered
// (not run): a copy's own start of a name a replay started on it within kSameMs.
bool OnEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read, std::uint64_t now_ms);

struct Out {
    coop::protocol::ObjectId id;
    std::string name;
    bool operator==(const Out&) const = default;
};
// What OnEmit kept since the last call, oldest first.
std::vector<Out> TakeCaught();

// The sender's rate (the frame's thread): one enemy's same name within kRepeatMs, and past kSendPerSecond, not sent.
class Limiter {
public:
    bool Allow(const Out& out, std::uint64_t now_ms);

private:
    std::map<std::pair<coop::protocol::ObjectId, std::string>, std::uint64_t> last_ms_;
    std::deque<std::uint64_t> sent_ms_;
};

// Any thread: an ENEMY_SOUND received (relayed: player_number is its owner).
void Heard(const coop::protocol::EnemySound& m, std::uint64_t now_ms);

struct Counts {
    std::uint64_t caught = 0, heard = 0, played = 0, same = 0, no_copy = 0, missing = 0, stale = 0, answered = 0;
    std::uint64_t stopped = 0;  // review-0144-af: replays stopped by a handle kill (kLongestMs, restart, reuse)
};
Counts CountsNow();
// Everything back to nothing (a session's end; tests). The block stays (the game's memory). With keep_playing the
// replays still playing stay listed, so they are still stopped after kLongestMs (co-op went idle meanwhile).
void Reset(bool keep_playing = false);

// The next game call (CoopCallers::Caller), the calc thread.
std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                     std::uint64_t now_ms, std::uint64_t main_base);
// Log lines since the last call.
std::vector<std::string> TakeNotes();

// The block's layout (tests).
inline constexpr std::uint64_t kAssetAt = 0x00;
inline constexpr std::uint64_t kTextAt = 0x08;      // kTextSize bytes
inline constexpr std::uint64_t kTextSize = 0x40;    // a name (at most 55) and its 0
inline constexpr std::uint64_t kHandlesAt = kTextAt + kTextSize;
inline constexpr std::size_t kHandles = 8;
inline constexpr std::uint64_t kBlockSize = kHandlesAt + kHandles * 8;

}  // namespace CoopEnemySound
