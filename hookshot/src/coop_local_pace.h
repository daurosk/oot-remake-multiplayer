// SPDX-License-Identifier: GPL-3.0-or-later
// Rows 436 + 83 (design-unfocus-436, phase 1): two to four games on one PC (the kit's local co-op windows, the in-game
// "Start the games", Nucleus Co-op) share the PC's frames, and the window in front is served first: when the games
// together want more frames than the PC makes, the windows behind get uneven leftovers ("choppy"). Every Squadala game
// marks itself in one small block shared by the games of this PC (coop_local_pace_os.cpp) about once a second: its
// frame rate, its own frame cap and a heartbeat. Phase 1 only reads and logs (which games share the PC, each one's cap
// and rate, so a player's logs tell a cap above 60 from a PC that cannot make N x 60); phase 2 holds a game whose own
// cap is above 60 to 60 while another game runs (owner 2026-12-03: "Have both capped at 60"). One game alone: nothing
// changes and nothing is logged.
// This file is the logic without the OS (tests/hookshot/local_pace_test.cpp); the block, the clock and the log lines'
// writing are coop_local_pace_os.cpp's. Phase 2: the hold is the game's own (patch 0071, HosCoopApi.frame_cap: lower
// only, never saved); this file says when to call it and with what.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

struct HosCoopApi;

namespace CoopLocalPace {

// The two numbers of the mechanism (and the log's pace), in one place.
struct Tuning {
    int common_cap = 60;                  // the one cap every game of a PC with 2+ games holds to (owner: 60)
    std::uint64_t alive_ms = 3000;        // another game's heartbeat younger than this: it runs
    std::uint64_t window_ms = 1000;       // the frame count's window (and the heartbeat's beat)
    std::uint64_t log_every_ms = 60000;   // the "N games" line once a minute while 2+ games run
};

inline constexpr int kSlots = 8;            // games one PC can count (a 9th is logged once and runs alone)
inline constexpr int kUncapped = 1000;      // Longshot's "Uncapped" (nn_vi.c FPS_UNCAPPED)

// One game's slot as this game reads it. beat_ms is on ONE clock every process of the PC shares (GetTickCount64),
// never a per-process clock.
struct Sample {
    std::uint32_t pid = 0;        // 0: a free slot
    std::uint32_t fps_x10 = 0;    // frames over its last window, x10 (38.4 fps = 384)
    std::int32_t own_cap = 0;     // its own cap (CapOfRow / CapOfEnv)
    std::uint32_t in_play = 0;    // past the title, not loading, not minimized
    std::uint32_t front = 0;      // 1 its window is the one in front, 0 behind, 2 unknown (Linux: no such question)
    std::uint64_t beat_ms = 0;    // its last heartbeat
    std::uint32_t running = 0;    // (not in the shared slot) its process still runs: asked by the OS side, stale slots only
};

// A heartbeat younger than alive_ms. A beat a little ahead of our `now` (written by another process after we read the
// clock) is fresh.
inline bool Fresh(const Sample& s, std::uint64_t now_ms, const Tuning& t = {}) {
    return s.beat_ms >= now_ms || now_ms - s.beat_ms < t.alive_ms;
}

// A slot whose game still runs: a fresh heartbeat, or (a game whose frames stopped a while: a load, a shader compile,
// minimized) its process still runs (phase 2), so the others' cap does not flap; only its exit or crash ends it.
inline bool Alive(const Sample& s, std::uint64_t now_ms, const Tuning& t = {}) {
    return s.pid != 0 && (Fresh(s, now_ms, t) || s.running != 0);
}

// The count of OTHER live games (our own slot is never one).
inline int Others(std::uint64_t now_ms, const Sample* slots, int n, std::uint32_t my_pid, const Tuning& t = {}) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        if (slots[i].pid != my_pid && Alive(slots[i], now_ms, t)) ++count;
    }
    return count;
}

// The cap this game should hold to: common_cap (60) only while another game runs, its own cap is above it and the
// player has not turned it off (LICHII_COOP_LOCAL_PACE=off); else 0 = leave the game's own cap. Only ever LOWERS.
inline int CapFor(int others, int own_cap, bool off, const Tuning& t = {}) {
    return others >= 1 && !off && own_cap > t.common_cap ? t.common_cap : 0;
}

// The Insert menu's frame_rate_cap row as a cap (nn_vi.c fps_refresh): -1 the 30 FPS cap, 0 the console's 60, 1..5 =
// 90, 120, 144, 165, 240, 6 Uncapped; a value this build does not know is 60.
inline int CapOfRow(int row) {
    static constexpr int caps[] = {60, 90, 120, 144, 165, 240, kUncapped};
    if (row == -1) return 30;
    return row >= 0 && row < static_cast<int>(sizeof caps / sizeof caps[0]) ? caps[row] : 60;
}

// HOS_FPS_MAX as nn_vi.c reads it (fps_of(atoi(e))): 30, 61..1000 as given (above 1000: 1000), anything else 60.
inline int CapOfEnv(const char* text) {
    const int want = std::atoi(text);
    return want == 30 ? 30 : want > 60 ? (want > kUncapped ? kUncapped : want) : 60;
}

// This game's own cap: HOS_FPS_MAX when set (it goes over the row, nn_vi.c), else the menu row, else (row not
// readable: an older Hookshot) 60.
inline int OwnCap(const char* env, const int* row) {
    if (env != nullptr) return CapOfEnv(env);
    return row != nullptr ? CapOfRow(*row) : 60;
}

// A slot for `my_pid`: the one it already holds, else the first free one (pid 0) or one whose game is gone (dead
// heartbeat and its process not running), taken by a compare-exchange on its pid so two games starting at once never share one (the loser takes
// the next). load(i) -> Sample (as read now), cas(i, expected_pid, my_pid) -> bool. -1: all kSlots are taken.
template <class Load, class Cas>
int Claim(int n, std::uint32_t my_pid, std::uint64_t now_ms, Load load, Cas cas, const Tuning& t = {}) {
    for (int i = 0; i < n; ++i) {
        if (load(i).pid == my_pid) return i;
    }
    for (int i = 0; i < n; ++i) {
        const Sample s = load(i);
        if ((s.pid == 0 || !Alive(s, now_ms, t)) && cas(i, s.pid, my_pid)) return i;
    }
    return -1;
}

// When the "N games on this PC" line is due: while 2+ games run, when their count changed or once a minute. One game
// alone: never (it only notes the count, so a second game's start is a change again).
struct LogClock {
    int games = 1;
    std::uint64_t next_ms = 0;
};
inline bool LineDue(LogClock& c, int games, std::uint64_t now_ms, const Tuning& t = {}) {
    const bool changed = games != c.games;
    c.games = games;
    if (games < 2) return false;
    if (!changed && now_ms < c.next_ms) return false;
    c.next_ms = now_ms + t.log_every_ms;
    return true;
}

inline std::string CapText(int cap) {
    return cap >= kUncapped ? std::string("uncapped") : std::to_string(cap);
}
inline std::string FpsText(std::uint32_t fps_x10) {
    return std::to_string(fps_x10 / 10) + "." + std::to_string(fps_x10 % 10);
}

// The log line's words in brackets: " (window in front)", " (window behind, not in play)"; with the window unknown
// (front 2) only " (not in play)", or nothing.
inline std::string Where(const Sample& me) {
    if (me.front == 2) return me.in_play ? std::string() : std::string(" (not in play)");
    return std::string(" (window ") + (me.front ? "in front" : "behind") + (me.in_play ? "" : ", not in play") + ")";
}

// "coop: local pace: 2 games on this PC; this game 38.4 fps, own cap 60 (window behind); slowest 38.4, fastest 59.8".
// slowest/fastest over the live games in play (all live games when none is), this one included.
inline std::string LogLine(std::uint64_t now_ms, const Sample* slots, int n, const Sample& me, const Tuning& t = {}) {
    int games = 1;
    bool any_in_play = me.in_play != 0;
    for (int i = 0; i < n; ++i) {
        if (slots[i].pid != me.pid && Alive(slots[i], now_ms, t)) {
            ++games;
            any_in_play = any_in_play || slots[i].in_play != 0;
        }
    }
    std::uint32_t lo = 0, hi = 0;
    bool first = true;
    auto take = [&](const Sample& s) {
        if (any_in_play && s.in_play == 0) return;
        if (first || s.fps_x10 < lo) lo = s.fps_x10;
        if (first || s.fps_x10 > hi) hi = s.fps_x10;
        first = false;
    };
    take(me);
    for (int i = 0; i < n; ++i) {
        if (slots[i].pid != me.pid && Alive(slots[i], now_ms, t)) take(slots[i]);
    }
    return "coop: local pace: " + std::to_string(games) + " games on this PC; this game " + FpsText(me.fps_x10) +
           " fps, own cap " + CapText(me.own_cap) + Where(me) + "; slowest " + FpsText(lo) + ", fastest " + FpsText(hi);
}

// The hold this game has handed the game (HosCoopApi.frame_cap), so it is called only when the cap changes.
struct Hold {
    int applied = 0;   // 0: the game's own cap (nothing held)
};
// The one value to hand frame_cap for this window's CapFor `cap`, or -1: no call (it is already in effect).
inline int NextCall(Hold& h, int cap) {
    if (cap == h.applied) return -1;
    h.applied = cap;
    return cap;
}

// "coop: local pace: this game held to 60 (own cap 144) while another game runs on this PC".
inline std::string HoldLine(int cap, int own_cap) {
    return "coop: local pace: this game held to " + std::to_string(cap) + " (own cap " + CapText(own_cap) +
           ") while another game runs on this PC";
}
// The line of a hold given back (frame_cap(0)): no other game is left; or another still runs and the player's own cap
// came down to 60 or below (the Insert menu in play); or LICHII_COOP_LOCAL_PACE=off was set while held.
inline std::string BackLine(int own_cap, int others, bool off, const Tuning& t = {}) {
    if (others == 0) return "coop: local pace: this game back to its own cap (" + CapText(own_cap) + "): no other game on this PC";
    if (off && own_cap > t.common_cap) {
        return "coop: local pace: this game back to its own cap (" + CapText(own_cap) + "): LICHII_COOP_LOCAL_PACE=off";
    }
    return "coop: local pace: this game's own cap is now " + CapText(own_cap) + ": nothing to hold";
}

// The module's side (coop_local_pace_os.cpp). Init: where CoopLongshotSettings::Init is (the game's HosCoopApi; its
// frame_cap from patch 0071, none from an older Hookshot: then this game only marks itself).
void Init(const HosCoopApi* api);
// From the every-frame hook, solo too (as CoopWindowBrand::Tick), at every
// site: frame_site counts a game frame. in_play is asked once a window (the log line's rates only). Windows and
// Linux (phase 4: POSIX shared memory; a sandboxed game that cannot see the others' block counts as alone).
void Tick(bool frame_site, bool (*in_play)());

}  // namespace CoopLocalPace
