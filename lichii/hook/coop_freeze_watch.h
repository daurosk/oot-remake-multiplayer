// SPDX-License-Identifier: GPL-3.0-or-later
// fix-native-adopt-freeze-0144: a game whose main thread stops (no crash record, the host threads go on) after another
// player's real Player body was taken from its create request ("took actor", never "spawned after": owner runs .4, .3
// and the latest of 12-14, two runs of another player the same evening). Nothing on the main thread can log once it
// hangs, so the main thread only notes where it is (cheap atomic stores) and the network thread (coop_hook.cpp Run, a
// round every few ms while connected) says it: once a stall passes kStallMs, one line naming
//   - whether the main thread is inside a co-op call (which kind and id, for how long) or in the game's own code,
//   - the last real-Player body's step between its create and its state 4 (Step), its actor and how long ago,
//     and how many co-op frames ran after that step (0: the game hung in the frame of that step).
// Then again at kStallAgainMs if it still has not moved, and one line when it moves again.
// fix-freeze-watch-load-stall-0152 (rows 2015 2020 2039 2045 2063 2070 2090 2092, 7+ installs): 5 to 20 s stalls with no
// co-op call open and no real Player body pending are the game's own load or title (its save list read on a slow disk,
// its scene load, its boot title): the main thread does not run co-op's frame there at all. The module's frame tells
// the watch when the game reports one (Load: Sequence_IsLoadingBanc on, or the title's menu or screen up, the samples
// StuckLoadFrame already takes). Such a quiet is no problem line: nothing at kStallMs, one info line when frames run
// again. It still warns as before when a co-op call is open on the main thread, when a real Player body is between its
// create and state 4, or when the game's load ended kStallMs ago and the frames still have not come back (a load that
// never ends at all is the stuck-load watch's, coop_stuck_load.h).
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace CoopFreezeWatch {

inline constexpr std::uint64_t kStallMs = 5'000;        // no co-op frame this long while frames ran before: a stall
inline constexpr std::uint64_t kStallAgainMs = 20'000;  // said a second time (still the same place?)

// A real Player body's steps from its create to its first live frame (coop_puppet.cpp Director).
enum class Step : int {
    none = 0,
    asked,        // create requested (the game's request in its handle slot)
    ready,        // the request said ready (state 3): our take is the next game call
    taken,        // the game's take returned the actor (TookActor)
    first_frame,  // a co-op frame after the take saw the actor (state below 4: not run by the game yet)
    present,      // state 4: the game ran it ("spawned after")
};

inline const char* StepName(Step s) noexcept {
    switch (s) {
    case Step::asked: return "create asked";
    case Step::ready: return "request ready, take asked";
    case Step::taken: return "taken from its request";
    case Step::first_frame: return "first frame after its take";
    case Step::present: return "present (state 4)";
    case Step::none: break;
    }
    return "none";
}

struct BodyNote {
    int number = 0;
    std::array<char, 48> name{};
    std::uint64_t actor = 0;
    Step step = Step::none;
    std::uint64_t at_ms = 0;     // when the step was noted
    std::uint64_t at_frame = 0;  // the co-op frame count then
    std::uint64_t own_frame = 0; // the noting Director's own frame count then (several Directors run a frame each)
};

// A line Check gives: problem lines are warnings; the rest (a quiet the game's own load explains, ended) are info.
struct Line {
    std::string text;
    bool problem = true;
};

class Watch {
public:
    // The module's frame (StuckLoadFrame's sample, any thread but the main one): the game reports a load or its title.
    void Load(bool on, std::uint64_t now_ms) noexcept {
        if (on) load_ms_.store(now_ms == 0 ? 1 : now_ms, std::memory_order_relaxed);
        load_on_.store(on, std::memory_order_relaxed);
    }
    // The main thread, at the start of each co-op frame (Director::NewFrame). Marks this thread as the one watched.
    void Frame(std::uint64_t now_ms) noexcept {
        IsMain() = true;
        frames_.fetch_add(1, std::memory_order_relaxed);
        frame_ms_.store(now_ms == 0 ? 1 : now_ms, std::memory_order_relaxed);
    }
    // Any thread, at the outermost co-op entry (CoopFrameTop::Timed): noted only on the main thread. kind: a string
    // literal (never freed), nullptr for the co-op frame itself.
    void Enter(const char* kind, int id, std::uint64_t now_ms) noexcept {
        if (!IsMain()) return;
        kind_.store(kind == nullptr ? "frame" : kind, std::memory_order_relaxed);
        id_.store(id, std::memory_order_relaxed);
        enter_ms_.store(now_ms == 0 ? 1 : now_ms, std::memory_order_relaxed);
    }
    // Enter with the clock read only on the main thread (Timed runs on every co-op entry of every thread).
    void EnterHere(const char* kind, int id) noexcept {
        if (!IsMain()) return;
        Enter(kind, id,
              static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count()));
    }
    void Leave() noexcept {
        if (!IsMain()) return;
        enter_ms_.store(0, std::memory_order_relaxed);
    }
    // The main thread: a real Player body reached `step` (only bodies of other players' real Players).
    void Note(int number, std::string_view name, std::uint64_t actor, Step step, std::uint64_t now_ms,
              std::uint64_t own_frame = 0) {
        std::lock_guard lock(mutex_);   // (a few stores; the watch reads it under the same lock, never a game call)
        body_.number = number;
        body_.name.fill(0);
        name.copy(body_.name.data(), std::min(name.size(), body_.name.size() - 1));
        body_.actor = actor;
        body_.step = step;
        body_.at_ms = now_ms;
        body_.at_frame = frames_.load(std::memory_order_relaxed);
        body_.own_frame = own_frame;
    }
    // The last note, when it is `actor`'s (none: another body's, or none yet). The main thread.
    std::optional<BodyNote> Last(std::uint64_t actor) {
        std::lock_guard lock(mutex_);
        if (actor == 0 || body_.actor != actor) return std::nullopt;
        return body_;
    }
    // The network thread, each round: the line to log, if any (once at kStallMs, once more at kStallAgainMs, and one
    // when frames run again).
    std::optional<Line> Check(std::uint64_t now_ms) {
        const std::uint64_t frame_ms = frame_ms_.load(std::memory_order_relaxed);
        const std::uint64_t frames = frames_.load(std::memory_order_relaxed);
        if (frame_ms == 0) return std::nullopt;  // no co-op frame yet
        if (frames != stalled_frames_ && (said_ != 0 || load_quiet_ms_ != 0)) {
            const bool problem = said_ != 0;
            const std::uint64_t was = problem ? stalled_ms_ : load_quiet_ms_;
            said_ = 0;
            load_quiet_ms_ = 0;
            stalled_frames_ = frames;
            if (!problem) {
                return Line{"coop: freeze watch: the game's main thread runs co-op's frames again after about " +
                                std::to_string(was / 1000) + " s of the game's own load or title (not a problem)",
                            false};
            }
            return Line{"coop: freeze watch: the game's main thread runs co-op's frames again (stalled about " +
                        std::to_string(was / 1000) + " s)"};
        }
        stalled_frames_ = frames;
        const std::uint64_t quiet = now_ms > frame_ms ? now_ms - frame_ms : 0;
        if (quiet < kStallMs || said_ >= 2 || (said_ == 1 && quiet < kStallAgainMs)) return std::nullopt;
        const std::uint64_t enter_ms = enter_ms_.load(std::memory_order_relaxed);
        BodyNote b;
        {
            std::lock_guard lock(mutex_);
            b = body_;
        }
        // fix-freeze-watch-load-stall-0152: the game's own load or title explains it (see the top), not yet said.
        const std::uint64_t load_ms = load_ms_.load(std::memory_order_relaxed);
        const bool load_now = load_on_.load(std::memory_order_relaxed);
        const bool load_since = load_ms != 0 && load_ms >= frame_ms;   // reported after the last co-op frame
        if (said_ == 0 && enter_ms == 0 && (b.step == Step::none || b.step == Step::present) && load_since &&
            (load_now || now_ms - std::min(now_ms, load_ms) < kStallMs)) {
            load_quiet_ms_ = quiet;
            return std::nullopt;
        }
        load_quiet_ms_ = 0;
        ++said_;
        stalled_ms_ = quiet;
        std::string line = "coop: freeze watch: the game's main thread has not run co-op's frame for " +
                           std::to_string(quiet / 1000) + "." + std::to_string(quiet % 1000 / 100) + " s; ";
        if (enter_ms != 0) {
            const char* kind = kind_.load(std::memory_order_relaxed);
            line += std::string("it is inside co-op's ") + (kind ? kind : "?") + " " +
                    std::to_string(id_.load(std::memory_order_relaxed)) + " for " +
                    std::to_string(now_ms > enter_ms ? now_ms - enter_ms : 0) + " ms";
        } else {
            line += "no co-op call is open on it (the game's own code)";
        }
        if (load_since) {
            line += "; the game's load or title was last reported " +
                    std::to_string(now_ms > load_ms ? now_ms - load_ms : 0) + " ms ago";
        }
        if (b.step == Step::none) {
            line += "; no real Player body was made this session";
        } else {
            char actor[24];
            std::snprintf(actor, sizeof actor, "%#llx", static_cast<unsigned long long>(b.actor));
            line += "; last real Player body step: P" + std::to_string(b.number) + " " + b.name.data() + " actor " +
                    actor + " '" + StepName(b.step) + "' " + std::to_string(now_ms > b.at_ms ? now_ms - b.at_ms : 0) +
                    " ms ago, " + std::to_string(frames - std::min(frames, b.at_frame)) + " co-op frame(s) after it";
        }
        return Line{std::move(line)};
    }

private:
    static bool& IsMain() noexcept {
        thread_local bool main = false;
        return main;
    }
    std::atomic<std::uint64_t> frames_{0};
    std::atomic<std::uint64_t> frame_ms_{0};
    std::atomic<const char*> kind_{nullptr};
    std::atomic<int> id_{0};
    std::atomic<std::uint64_t> enter_ms_{0};
    std::atomic<std::uint64_t> load_ms_{0};   // the last module frame that saw the game's load or title (0: none)
    std::atomic<bool> load_on_{false};        // that frame's sample: on now
    std::mutex mutex_;
    BodyNote body_;
    // (the network thread only)
    std::uint64_t stalled_frames_ = 0;
    std::uint64_t stalled_ms_ = 0;
    int said_ = 0;
    std::uint64_t load_quiet_ms_ = 0;   // a quiet past kStallMs the game's load explained (not said; info when it ends)
};

inline Watch& The() {
    static Watch watch;
    return watch;
}

}  // namespace CoopFreezeWatch
