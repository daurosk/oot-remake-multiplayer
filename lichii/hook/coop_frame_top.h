// SPDX-License-Identifier: GPL-3.0-or-later
// Row 283 (fix-283-final-blow-frames): WHICH part of co-op's frame work made a slow present. The 5 s tally
// (hookshot/src/coop_frame_cost.h, `coop: frame:`) proved it is ours: in the 0.13.x player logs every boss kill, and
// ~93% of the events our Link is in (any cutscene or talk), are followed by ~5 calls of our present-site work over
// 25 ms (52-120 ms), while events with no local event work almost never are. That line cannot say which part.
//
// Marks: named checkpoints in the frame work. Mark("x") closes the span since the call began or since the last mark
// and names it "x" (the part that just ran); End() closes the rest as "rest" and gives the longest span. Per thread
// (the frame work runs on one thread at a time, OnFrameGate), nothing allocated: two clock reads a mark.
//
// Window: for kWindowUs after a boss is beaten (`the group beat the boss of room`) or our Link's event begins, one
// line per present slower than kSlowUs: `boss kill frame: <ms> ours=<ms> top=<part> <ms>` (or `event start frame:`),
// at most kLinesMax a window. Outside a window: nothing said, nothing built.
//
// fix-event-start-stutter-283-0141: the first 0.14.1 line (`event start frame: 64.5 ms ours=0.9 ms`) timed only the
// present call, while co-op also runs on the game's own threads inside the same interval: the every-frame site (the
// calc thread), the wraps of game functions (the event request, the event pause of each actor, the brains, the poses
// on the job threads), the world hooks, the AI hold, the menu screens, the pad, the draws. Outside sums those calls
// between two presents; ours= is the present call plus that sum, top= the longest single span of either, and the line
// ends `(present <ms>, outside it <ms> in <n> calls)`. The sum adds calls of several threads, some running side
// by side, so it is co-op's most, not its least. Timed only while a window is open (Armed: one atomic load).
// The event-start window also opens at the game's event request the manager took (the request wrap), co-op idle and
// Solo too, so the same line says what a frame costs with no session at all.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include "coop_freeze_watch.h"

namespace CoopFrameTop {

inline constexpr std::uint64_t kSlowUs = 25'000;       // as coop_frame_cost.h: a frame and a half at 60 Hz
inline constexpr std::uint64_t kWindowUs = 10'000'000;  // the brief's 10 s after the kill
inline constexpr unsigned kLinesMax = 40;               // a window's lines at most (a PC slow all along says enough)

struct Top {
    const char* name = "none";
    std::uint64_t us = 0;
};

class Marks {
public:
    void Begin(std::uint64_t now_us) noexcept {
        last_us_ = now_us;
        top_ = Top{};
        open_ = true;
    }
    // The span since the last mark (or Begin) was the part `name` (a string literal). Before Begin: no span.
    void Mark(const char* name, std::uint64_t now_us) noexcept {
        last_ = name;  // (kept outside a call too: Last)
        if (!open_) return;
        Close(name, now_us);
    }
    // fix-onframe-map-key-0144: the last part marked, timed or not (a frame's throw names the step after it). From(x):
    // the frame work starts at x (Last is x until the next mark).
    const char* Last() const noexcept { return last_; }
    void From(const char* name) noexcept { last_ = name; }
    Top End(std::uint64_t now_us) noexcept {
        if (open_) Close("rest", now_us);
        open_ = false;
        return top_;
    }

private:
    void Close(const char* name, std::uint64_t now_us) noexcept {
        const std::uint64_t span = now_us >= last_us_ ? now_us - last_us_ : 0;
        if (span > top_.us) top_ = Top{name, span};
        last_us_ = now_us;
    }
    std::uint64_t last_us_ = 0;
    Top top_{};
    bool open_ = false;
    const char* last_ = "none";
};

// A boss's own body (an Enemy_DungeonBoss_ actor that is not one of its parts or spawns: Gohma's eggs, the baby
// Dodongos, Bongo Bongo's hands, Barinade's jellyfish), as reports/boss-blow-283.md counted deaths.
inline bool MainBossBody(std::string_view name) noexcept {
    if (!name.starts_with("Enemy_DungeonBoss_")) return false;
    for (const std::string_view part : {"Egg", "Baby", "_Hand", "Spawn", "Jellyfish"}) {
        if (name.find(part) != std::string_view::npos) return false;
    }
    return true;
}

enum class Why : int { none = 0, boss_kill = 1, event_start = 2 };

// Co-op's calls outside the present call, between two presents (any thread; see the top).
struct Taken {
    std::uint64_t us = 0;         // their sum
    unsigned calls = 0;
    const char* kind = nullptr;   // the longest one's entry point (a string literal), nullptr: none
    int id = -1;                  // its site / wrap id / world event, -1: none
    std::uint64_t top_us = 0;
};
class Outside {
public:
    void Add(const char* kind, int id, std::uint64_t us) noexcept {
        total_us_.fetch_add(us, std::memory_order_relaxed);
        calls_.fetch_add(1, std::memory_order_relaxed);
        std::uint64_t top = top_us_.load(std::memory_order_relaxed);
        while (us > top) {
            if (top_us_.compare_exchange_weak(top, us, std::memory_order_relaxed)) {
                // (a racing Add may pair another's name with this time: a log line, the time stays right)
                top_kind_.store(kind, std::memory_order_relaxed);
                top_id_.store(id, std::memory_order_relaxed);
                break;
            }
        }
    }
    // The present: what came since the last one, and a fresh count.
    Taken Take() noexcept {
        Taken t;
        t.us = total_us_.exchange(0, std::memory_order_relaxed);
        t.calls = calls_.exchange(0, std::memory_order_relaxed);
        t.top_us = top_us_.exchange(0, std::memory_order_relaxed);
        t.kind = top_kind_.exchange(nullptr, std::memory_order_relaxed);
        t.id = top_id_.exchange(-1, std::memory_order_relaxed);
        return t;
    }

private:
    std::atomic<std::uint64_t> total_us_{0};
    std::atomic<unsigned> calls_{0};
    std::atomic<std::uint64_t> top_us_{0};
    std::atomic<const char*> top_kind_{nullptr};
    std::atomic<int> top_id_{-1};
};

class Window {
public:
    // Any thread: a boss was beaten or our Link's event began. A boss kill is not displaced by an event start (the
    // death's own cutscene begins right after it).
    // An event start inside an event start's window makes it last 10 s from now, its line budget kept (the game asks
    // for events often: each request must not give the window 40 more lines).
    void Open(Why why, std::uint64_t now_us) noexcept {
        const Why current = Current(now_us);
        if (why == Why::event_start && current == Why::boss_kill) return;
        if (why == Why::event_start && current == Why::event_start) {
            until_us_.store(now_us + kWindowUs, std::memory_order_relaxed);
            return;
        }
        lines_.store(0, std::memory_order_relaxed);
        until_us_.store(now_us + kWindowUs, std::memory_order_relaxed);
        why_.store(static_cast<int>(why), std::memory_order_release);
    }
    Why Current(std::uint64_t now_us) const noexcept {
        const Why why = static_cast<Why>(why_.load(std::memory_order_acquire));
        return why != Why::none && now_us < until_us_.load(std::memory_order_relaxed) ? why : Why::none;
    }
    // Co-op's calls outside the present are timed: a window is open, as the last present saw the clock (no clock
    // read here: the wraps' hottest path). One atomic load when none was ever opened.
    bool Armed() const noexcept {
        if (why_.load(std::memory_order_relaxed) == 0) return false;
        return until_us_.load(std::memory_order_relaxed) > seen_us_.load(std::memory_order_relaxed);
    }
    // One present: `frame_us` since the one before, `ours_us` our work in it, `top` its longest part; `outside`
    // co-op's calls on the other threads since the last present (Outside::Take).
    std::optional<std::string> Note(std::uint64_t frame_us, std::uint64_t ours_us, const Top& top,
                                    std::uint64_t now_us, const Taken& outside = {}) {
        seen_us_.store(now_us, std::memory_order_relaxed);
        const Why why = Current(now_us);
        if (why == Why::none || frame_us < kSlowUs) return std::nullopt;
        if (lines_.fetch_add(1, std::memory_order_relaxed) >= kLinesMax) return std::nullopt;
        const bool out_top = outside.kind != nullptr && outside.top_us > top.us;
        char id[16] = "";
        if (out_top && outside.id >= 0) std::snprintf(id, sizeof id, "-%d", outside.id);
        char text[260];
        const char* what = why == Why::boss_kill ? "boss kill" : "event start";
        int n = std::snprintf(text, sizeof text, "%s frame: %.1f ms ours=%.1f ms top=%s%s %.1f ms", what,
                              static_cast<double>(frame_us) / 1000.0, static_cast<double>(ours_us + outside.us) / 1000.0,
                              out_top ? outside.kind : top.name, id,
                              static_cast<double>(out_top ? outside.top_us : top.us) / 1000.0);
        if (outside.calls > 0 && n > 0 && static_cast<std::size_t>(n) < sizeof text) {
            std::snprintf(text + n, sizeof text - n, " (present %.1f ms, outside it %.1f ms in %u calls)",
                          static_cast<double>(ours_us) / 1000.0, static_cast<double>(outside.us) / 1000.0,
                          outside.calls);
        }
        return std::string(text);
    }

private:
    std::atomic<int> why_{0};
    std::atomic<std::uint64_t> until_us_{0};
    std::atomic<unsigned> lines_{0};
    std::atomic<std::uint64_t> seen_us_{0};   // the last present's clock (Armed)
};

// The module's: hos_coop_frame Begins/Ends the marks; the frame work marks its parts; boss / event code opens the
// window. NowUs as CoopEvery's steady clock (the callers pass it).
inline Marks& ThreadMarks() noexcept {
    thread_local Marks marks;
    return marks;
}
inline Window& TheWindow() noexcept {
    static Window window;
    return window;
}
// The steady clock in microseconds (CoopEvery::NowUs's and hos_coop_frame's clock).
inline std::uint64_t NowUs() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}
// The part of the frame work that just ran was `name` (a string literal).
inline void Here(const char* name) noexcept { ThreadMarks().Mark(name, NowUs()); }
// fix-onframe-map-key-0144: the part this thread's frame work marked last (Here); From: a fresh frame starts at name.
inline const char* LastHere() noexcept { return ThreadMarks().Last(); }
inline void HereFrom(const char* name) noexcept { ThreadMarks().From(name); }

inline Outside& TheOutside() noexcept {
    static Outside outside;
    return outside;
}
// Co-op's entry points open on this thread now (Timed): only the outermost one is counted, so a wrap of a game
// function our own frame work calls is not counted twice.
inline unsigned& Depth() noexcept {
    thread_local unsigned depth = 0;
    return depth;
}
// One co-op entry point (an export's first line): timed only while a window is open. kind nullptr: the present call
// (timed by hos_coop_frame itself): only nests what it calls.
class Timed {
public:
    Timed(const char* kind, int id) noexcept
        : kind_(kind), id_(id), outer_(Depth()++ == 0),
          began_us_(outer_ && kind != nullptr && TheWindow().Armed() ? NowUs() : 0) {
        // fix-native-adopt-freeze-0144: which co-op call the game's main thread is in (coop_freeze_watch.h)
        if (outer_) CoopFreezeWatch::The().EnterHere(kind, id);
    }
    ~Timed() {
        --Depth();
        if (outer_) CoopFreezeWatch::The().Leave();
        if (began_us_ != 0) TheOutside().Add(kind_, id_, NowUs() - began_us_);
    }
    Timed(const Timed&) = delete;
    Timed& operator=(const Timed&) = delete;

private:
    const char* kind_;
    int id_;
    bool outer_;
    std::uint64_t began_us_;
};

}  // namespace CoopFrameTop
