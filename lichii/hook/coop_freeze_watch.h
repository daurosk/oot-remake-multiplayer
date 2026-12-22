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
//
// fix-freeze-watch-load-stall-0152 (rows 2015 2020 2039 2045 2063 2070 2090 2092): the line could not tell a game whose
// main thread alone stopped from one whose whole picture stood still. The one full log with the line (12-20) is the
// second kind: one frame of 5.2 s, the first picture of play after a load, 3.8 s of it one submit of the renderer, no
// present in it, co-op's own share 11 ms. So the presents are noted too (Present, solo and co-op alike):
//   - presents went on, a co-op call is open (on the main thread, or co-op's own work at the present), a real Player
//     body is between its create and state 4, or this Longshot never calls at a present: a warning at kStallMs;
//   - else the picture stood still with the main thread: an info line at kStallMs, and a warning at kStallAgainMs if it
//     still does. A hang of the main thread and the presents, in a load or not, is always said.
// The line when it moves again gives the real length: from the last frame before to the first one after.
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
#include <utility>

namespace CoopFreezeWatch {

inline constexpr std::uint64_t kStallMs = 5'000;        // no co-op frame this long while frames ran before: a stall
inline constexpr std::uint64_t kStallAgainMs = 20'000;  // said a second time (still the same place?)
inline constexpr std::uint64_t kPictureMs = 2'500;      // no present this long: the picture stands still
inline constexpr std::uint64_t kPicturePresents = 10;   // fewer presents than this in a whole stall: it stood still too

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

// A line of Check: a problem (a warning), or only said (info).
struct Line {
    std::string text;
    bool problem = true;
};

class Watch {
public:
    // The main thread, at the start of each co-op frame (Director::NewFrame). Marks this thread as the one watched.
    void Frame(std::uint64_t now_ms) noexcept {
        IsMain() = true;
        const std::uint64_t before = frame_ms_.load(std::memory_order_relaxed);
        // (before the first frame the frame hook's own call may have been taken for a present: PresentBegin)
        if (before == 0) presents_.store(0, std::memory_order_relaxed);
        const std::uint64_t presents = presents_.load(std::memory_order_relaxed);
        if (before != 0 && now_ms > before && now_ms - before >= kStallMs) {
            gap_presents_.store(presents - std::min(presents, frame_presents_.load(std::memory_order_relaxed)),
                                std::memory_order_relaxed);
            gap_ms_.store(now_ms - before, std::memory_order_relaxed);
        }
        frame_presents_.store(presents, std::memory_order_relaxed);
        frame_ms_.store(now_ms == 0 ? 1 : now_ms, std::memory_order_relaxed);
        frames_.fetch_add(1, std::memory_order_release);   // (last: Check reads it first)
    }
    // Co-op's work at a present (CoopHook::OnFrame), its start and its end. Not a present on the main thread: a
    // Longshot that never calls at a present has that work run in the frame hook, and says nothing about the picture.
    void PresentBegin(std::uint64_t now_ms) noexcept {
        if (IsMain()) return;
        present_ms_.store(now_ms == 0 ? 1 : now_ms, std::memory_order_relaxed);
        present_open_ms_.store(now_ms == 0 ? 1 : now_ms, std::memory_order_relaxed);
        presents_.fetch_add(1, std::memory_order_relaxed);
    }
    void PresentEnd() noexcept {
        if (IsMain()) return;
        present_open_ms_.store(0, std::memory_order_relaxed);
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
    // when frames run again). A stall of the whole picture is info until kStallAgainMs (see the top).
    std::optional<Line> Check(std::uint64_t now_ms) {
        const std::uint64_t frames = frames_.load(std::memory_order_acquire);
        const std::uint64_t frame_ms = frame_ms_.load(std::memory_order_relaxed);
        if (frame_ms == 0) return std::nullopt;  // no co-op frame yet
        if (frames != stalled_frames_) {
            const std::uint64_t gap = gap_ms_.exchange(0, std::memory_order_relaxed);
            stalled_frames_ = frames;
            if (said_ != 0 || told_) {
                const bool problem = said_ != 0;
                said_ = 0;
                told_ = false;
                return Line{"coop: freeze watch: the game's main thread runs co-op's frames again (stalled " +
                                Seconds(gap != 0 ? gap : stalled_ms_) + " s, " +
                                std::to_string(gap_presents_.load(std::memory_order_relaxed)) + " present(s) in it)",
                            problem};
            }
        }
        const std::uint64_t quiet = now_ms > frame_ms ? now_ms - frame_ms : 0;
        if (quiet < kStallMs || said_ >= 2 || (said_ == 1 && quiet < kStallAgainMs)) return std::nullopt;
        const auto since = [now_ms](std::uint64_t at_ms) { return now_ms > at_ms ? now_ms - at_ms : 0; };
        const std::uint64_t enter_ms = enter_ms_.load(std::memory_order_relaxed);
        const std::uint64_t presents = presents_.load(std::memory_order_relaxed);
        const std::uint64_t went_on = presents - std::min(presents, frame_presents_.load(std::memory_order_relaxed));
        const std::uint64_t present_quiet = since(present_ms_.load(std::memory_order_relaxed));
        const std::uint64_t present_open_ms = present_open_ms_.load(std::memory_order_relaxed);
        const bool present_open = present_open_ms != 0 && since(present_open_ms) >= kPictureMs;
        const bool picture_stood = presents != 0 && (present_quiet >= kPictureMs || went_on < kPicturePresents);
        BodyNote b;
        {
            std::lock_guard lock(mutex_);
            b = body_;
        }
        if (said_ == 0 && quiet < kStallAgainMs) {
            // Once told, the presents and co-op's calls start again a moment before the first frame does: only a call
            // open for a while is a problem then.
            const bool call = enter_ms != 0 && (!told_ || since(enter_ms) >= kPictureMs);
            const bool body = b.step != Step::none && b.step != Step::present;
            if (!call && !body && !present_open && (told_ || picture_stood)) {
                if (told_) return std::nullopt;
                told_ = true;
                stalled_ms_ = quiet;
                return Line{"coop: freeze watch: the whole picture has stood still for " + Seconds(quiet) +
                                " s: no co-op frame, the last present " + std::to_string(present_quiet) + " ms ago (" +
                                std::to_string(went_on) + " since that frame), no co-op call open (the game's or the "
                                "renderer's own work); said again as a problem at " +
                                std::to_string(kStallAgainMs / 1000) + " s",
                            false};
            }
        }
        said_ = quiet >= kStallAgainMs ? 2 : 1;
        stalled_ms_ = quiet;
        std::string line = "coop: freeze watch: the game's main thread has not run co-op's frame for " + Seconds(quiet) +
                           " s; ";
        if (enter_ms != 0) {
            const char* kind = kind_.load(std::memory_order_relaxed);
            line += std::string("it is inside co-op's ") + (kind ? kind : "?") + " " +
                    std::to_string(id_.load(std::memory_order_relaxed)) + " for " +
                    std::to_string(since(enter_ms)) + " ms";
        } else {
            line += "no co-op call is open on it (the game's own code)";
        }
        if (presents == 0) {
            line += "; presents not known";
        } else {
            line += std::string(picture_stood ? "; the picture stands still too" : "; the picture goes on") + " (" +
                    std::to_string(went_on) + " present(s) since, the last " + std::to_string(present_quiet) + " ms ago)";
        }
        if (present_open) {
            line += "; co-op's own work at the present is open for " + std::to_string(since(present_open_ms)) + " ms";
        }
        if (b.step == Step::none) {
            line += "; no real Player body was made this session";
        } else {
            char actor[24];
            std::snprintf(actor, sizeof actor, "%#llx", static_cast<unsigned long long>(b.actor));
            line += "; last real Player body step: P" + std::to_string(b.number) + " " + b.name.data() + " actor " +
                    actor + " '" + StepName(b.step) + "' " + std::to_string(since(b.at_ms)) +
                    " ms ago, " + std::to_string(frames - std::min(frames, b.at_frame)) + " co-op frame(s) after it";
        }
        return Line{std::move(line)};
    }

private:
    static std::string Seconds(std::uint64_t ms) {
        return std::to_string(ms / 1000) + "." + std::to_string(ms % 1000 / 100);
    }
    static bool& IsMain() noexcept {
        thread_local bool main = false;
        return main;
    }
    std::atomic<std::uint64_t> frames_{0};
    std::atomic<std::uint64_t> frame_ms_{0};
    std::atomic<const char*> kind_{nullptr};
    std::atomic<int> id_{0};
    std::atomic<std::uint64_t> enter_ms_{0};
    std::atomic<std::uint64_t> presents_{0};         // co-op's calls at a present so far (0: none ever)
    std::atomic<std::uint64_t> present_ms_{0};       // the last one's start
    std::atomic<std::uint64_t> present_open_ms_{0};  // its start while it runs, else 0
    std::atomic<std::uint64_t> frame_presents_{0};   // presents_ at the last co-op frame
    std::atomic<std::uint64_t> gap_ms_{0};           // the last stall's real length (frame to frame), until Check reads it
    std::atomic<std::uint64_t> gap_presents_{0};     // the presents in it
    std::mutex mutex_;
    BodyNote body_;
    // (the network thread only)
    std::uint64_t stalled_frames_ = 0;
    std::uint64_t stalled_ms_ = 0;
    int said_ = 0;       // the warnings of this stall
    bool told_ = false;  // its info line (the whole picture stood still)
};

inline Watch& The() {
    static Watch watch;
    return watch;
}

}  // namespace CoopFreezeWatch
