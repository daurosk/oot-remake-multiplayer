// SPDX-License-Identifier: GPL-3.0-or-later
// Row 953 (reports/rca-crash-953-0143.md): a game closed in Havok's physics step (main+0x81785c00 asked its LIFO
// scratch allocator main+0x80ab8e00 for ~12 MB, ~69k entries of 176 bytes, and the large-block heap gave none). Two
// causes were open: (A) bodies of ours piling up (puppets, real Player copies, strays, the spawn director's copies, or
// a game actor list that only grows) or (B) the game's own memory running out. This header counts what co-op keeps in
// the game, so the next record of that crash says which:
// - every frame, the counters (relaxed atomics, no lock) are set by their owners: the objects walk (the game's actor
//   list count), the puppet director (live puppets, real Players, strays, watched late creates, and the two ways an
//   actor of ours is left in the game untracked: a late create no longer watched, a stray given up), the spawn
//   director (its live copies);
// - once a minute, the memory line's thread logs Line (info: a routine line, the crash context's last lines);
// - each frame of a session, Rise says one warning (a problem line) when the counts are high or a leak happened, at
//   most once per kGapMs and again only on a new peak, with the PC's free commit the memory line last read (the
//   game's own Havok heap is a runtime object: not readable here).
// Solo (co-op idle): nothing sets the counters, no line, no warning.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace CoopBodyCount {

enum class Field : std::size_t {
    game_actors = 0,  // the game's actor list count (all actors, the objects walk)
    puppets,          // the puppet director's slots with a live actor
    natives,          // ... of which real Player copies (a character controller each)
    strays,           // actors of ours being deleted
    late,             // creates past their timeout still watched
    copies,           // the spawn director's live copies (shots, drops, enemy and form copies, rogue makes)
    leaked_late,      // total: late creates no longer watched (a landing one stays in the game, untracked)
    leaked_strays,    // total: strays given up while alive (the game kept them through every delete)
    count
};

namespace detail {
inline std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(Field::count)> g_fields{};
inline std::atomic<std::uint64_t> g_commit_free_mb{0};   // 0: not read yet
}  // namespace detail

inline void Set(Field f, std::uint64_t value) {
    detail::g_fields[static_cast<std::size_t>(f)].store(value, std::memory_order_relaxed);
}
inline void Add(Field f, std::uint64_t n = 1) {
    detail::g_fields[static_cast<std::size_t>(f)].fetch_add(n, std::memory_order_relaxed);
}
inline void SetCommitFree(std::uint64_t mb) { detail::g_commit_free_mb.store(mb, std::memory_order_relaxed); }
// The PC's free commit in MB as the memory line last read it (once a minute); 0: not read yet.
inline std::uint64_t CommitFree() { return detail::g_commit_free_mb.load(std::memory_order_relaxed); }

struct Counts {
    std::uint64_t game_actors = 0, puppets = 0, natives = 0, strays = 0, late = 0, copies = 0;
    std::uint64_t leaked_late = 0, leaked_strays = 0;
    std::uint64_t commit_free_mb = 0;   // 0: unknown
    std::uint64_t Ours() const { return puppets + strays + copies; }
    std::uint64_t Leaked() const { return leaked_late + leaked_strays; }
    bool Any() const { return game_actors + Ours() + late + Leaked() != 0; }
};

inline Counts Read() {
    auto get = [](Field f) { return detail::g_fields[static_cast<std::size_t>(f)].load(std::memory_order_relaxed); };
    Counts c;
    c.game_actors = get(Field::game_actors);
    c.puppets = get(Field::puppets);
    c.natives = get(Field::natives);
    c.strays = get(Field::strays);
    c.late = get(Field::late);
    c.copies = get(Field::copies);
    c.leaked_late = get(Field::leaked_late);
    c.leaked_strays = get(Field::leaked_strays);
    c.commit_free_mb = detail::g_commit_free_mb.load(std::memory_order_relaxed);
    return c;
}

// `physics load: actors=N ours=N (puppets=N real=N strays=N late=N copies=N) left untracked=N (late N, strays N)`
inline std::string Line(const Counts& c) {
    return "physics load: actors=" + std::to_string(c.game_actors) + " ours=" + std::to_string(c.Ours()) +
           " (puppets=" + std::to_string(c.puppets) + " real=" + std::to_string(c.natives) +
           " strays=" + std::to_string(c.strays) + " late=" + std::to_string(c.late) +
           " copies=" + std::to_string(c.copies) + ") left untracked=" + std::to_string(c.Leaked()) +
           " (late " + std::to_string(c.leaked_late) + ", strays " + std::to_string(c.leaked_strays) + ")";
}

// A scene has a few hundred actors (coop_mem_probe.h kNoteCap); ours stay under 2 per player plus the spawn
// director's 16 slots in a full session. Over these, a pile-up is in reach of the physics step.
inline constexpr std::uint64_t kHighActors = 1500;
inline constexpr std::uint64_t kHighOurs = 40;
inline constexpr std::uint64_t kGapMs = 10'000;

// Each frame of a session: the warning text (logged as a warning: a problem line) when the counts are high or an actor
// of ours was left untracked since the last one; said again only on a new peak (actors +25 %, ours +8, any new
// untracked one) and at most once per kGapMs.
class Rise {
public:
    std::optional<std::string> Check(std::uint64_t now_ms, const Counts& c) {
        const bool high = c.game_actors >= kHighActors || c.Ours() >= kHighOurs;
        const bool leak = c.Leaked() > said_leaked_;
        if (!high && !leak) {
            return std::nullopt;
        }
        const bool peak = !said_ || c.game_actors >= said_actors_ + said_actors_ / 4 + 1 ||
                          c.Ours() >= said_ours_ + 8 || leak;
        if (!peak || (said_ && now_ms - last_ms_ < kGapMs)) {
            return std::nullopt;
        }
        said_ = true;
        last_ms_ = now_ms;
        said_actors_ = c.game_actors;
        said_ours_ = c.Ours();
        said_leaked_ = c.Leaked();
        return std::string(leak ? "physics load: an actor of ours was left in the game untracked (row 953 watch): "
                                : "physics load: many bodies in the game, the physics step may run out of memory (row 953 watch): ") +
               Line(c) + ", commit_free=" + (c.commit_free_mb != 0 ? std::to_string(c.commit_free_mb) + " MB" : "?");
    }

private:
    bool said_ = false;
    std::uint64_t last_ms_ = 0;
    std::uint64_t said_actors_ = 0, said_ours_ = 0, said_leaked_ = 0;
};

}  // namespace CoopBodyCount
