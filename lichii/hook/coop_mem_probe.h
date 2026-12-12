// SPDX-License-Identifier: GPL-3.0-or-later
// Issue #242 (row 271): a host's game crashed in Zora's Domain with the PC's commit limit nearly used up.
// 1. TrimToLive: the per-actor note tables that only grew with the actor addresses a session ever saw (coop_objects.cpp
//    checked_sample_, played_at_, anim_logged_; coop_pose.cpp not_built_said) keep only live actors once they pass a cap.
// 2. The probe: the objects walk notes its table sizes (Note); every game's once-a-minute memory line adds
//    `mem: commit_free=<MB> ours=<MB> actors=<n> notes=<n>` (Line). `ours` is an estimate of the per-actor tables'
//    bytes (entries x (entry + node)), not every co-op allocation: what these trims bound. Solo: zeros.
// 3. LowCommit: when the PC's free commit falls under kLowMb, one log line and one chat line tell the player (the game,
//    not co-op, is what fails at the limit); said again only after free commit came back over kRearmMb.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>

namespace CoopMemProbe {

// Above `cap` entries, drops every entry whose key is not live; if that still leaves more than `cap`, clears it all
// (these tables are notes and log-once marks: losing one costs a repeated line or check, never game state).
// Works on maps (key = first) and sets. Returns the entries dropped.
template <class Table, class IsLive>
std::size_t TrimToLive(Table& table, std::size_t cap, IsLive&& is_live) {
    if (table.size() <= cap) {
        return 0;
    }
    const std::size_t before = table.size();
    for (auto it = table.begin(); it != table.end();) {
        if constexpr (requires { it->first; }) {
            it = is_live(it->first) ? std::next(it) : table.erase(it);
        } else {
            it = is_live(*it) ? std::next(it) : table.erase(it);
        }
    }
    if (table.size() > cap) {
        table.clear();
    }
    return before - table.size();
}

// The bytes a node table holds, estimated: each entry and about two pointers and a hash/colour word of node.
template <class Table>
std::uint64_t TableBytes(const Table& table) {
    return static_cast<std::uint64_t>(table.size()) * (sizeof(typename Table::value_type) + 24);
}

inline constexpr std::size_t kNoteCap = 2048;   // per table: far over one scene's actors (a few hundred)

struct Counts {
    std::uint64_t actors = 0;
    std::uint64_t notes = 0;
    std::uint64_t bytes = 0;
};

// Two sources, each with its own slot (relaxed stores, no lock): the objects walk (its actor table and anim notes) and
// the Mover (the copies' play notes). Read sums them.
enum class Source : std::size_t { walk = 0, plays = 1 };

namespace detail {
struct Slot {
    std::atomic<std::uint64_t> actors{0}, notes{0}, bytes{0};
};
inline Slot g_slots[2];
}  // namespace detail

inline void Note(Source source, const Counts& c) {
    detail::Slot& s = detail::g_slots[static_cast<std::size_t>(source)];
    s.actors.store(c.actors, std::memory_order_relaxed);
    s.notes.store(c.notes, std::memory_order_relaxed);
    s.bytes.store(c.bytes, std::memory_order_relaxed);
}

inline Counts Read() {
    Counts out;
    for (const detail::Slot& s : detail::g_slots) {
        out.actors += s.actors.load(std::memory_order_relaxed);
        out.notes += s.notes.load(std::memory_order_relaxed);
        out.bytes += s.bytes.load(std::memory_order_relaxed);
    }
    return out;
}

inline std::string Line(std::optional<std::uint64_t> commit_free_mb, const Counts& c) {
    const std::uint64_t ours_mb = (c.bytes + (1u << 20) - 1) >> 20;   // rounded up: 1 MB means "under one"
    return "mem: commit_free=" + (commit_free_mb ? std::to_string(*commit_free_mb) : std::string("?")) +
           " ours=" + std::to_string(c.bytes == 0 ? 0 : ours_mb) + " actors=" + std::to_string(c.actors) +
           " notes=" + std::to_string(c.notes);
}

inline constexpr std::uint64_t kLowMb = 1024;
inline constexpr std::uint64_t kRearmMb = 2048;

// Once per low spell: the warning text when free commit falls under kLowMb, nothing else (and nothing again until it
// was back over kRearmMb). Called once a minute from the memory line's thread.
class LowCommit {
public:
    std::optional<std::string> Check(std::uint64_t commit_free_mb) {
        if (commit_free_mb >= kRearmMb) {
            said_ = false;
            return std::nullopt;
        }
        if (commit_free_mb >= kLowMb || said_) {
            return std::nullopt;
        }
        said_ = true;
        return "This PC is almost out of memory (" + std::to_string(commit_free_mb) +
               " MB left). The game may close: close other programs, or make the page file larger.";
    }

private:
    bool said_ = false;
};

namespace detail {
inline std::mutex g_notice_mutex;
inline std::string g_notice;
inline std::atomic<bool> g_notice_set{false};   // (the frame's check: one load)
}  // namespace detail

// The chat line for the frame thread (coop_hook.cpp's notices): set by the memory line's thread, taken once.
inline void PostNotice(std::string text) {
    std::lock_guard lock(detail::g_notice_mutex);
    detail::g_notice = std::move(text);
    detail::g_notice_set.store(true, std::memory_order_release);
}

inline std::string TakeNotice() {
    if (!detail::g_notice_set.load(std::memory_order_relaxed) ||
        !detail::g_notice_set.exchange(false, std::memory_order_acquire)) {
        return {};
    }
    std::lock_guard lock(detail::g_notice_mutex);
    std::string out;
    out.swap(detail::g_notice);
    return out;
}

}  // namespace CoopMemProbe
