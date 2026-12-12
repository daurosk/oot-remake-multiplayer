// SPDX-License-Identifier: GPL-3.0-or-later
// A load that never ends (hookshot/src/coop_stuck_load.h, black-01112).
#include <doctest/doctest.h>

#include <cstdint>

#include "coop_stuck_load.h"

using namespace CoopStuckLoad;

namespace {

constexpr std::uint64_t kFrame = 16;

// Runs `ms` of frames with sample `s` from `at`; returns the steps other than none, in order, and moves `at` on.
struct Run {
    Watch w;
    std::uint64_t at = 1000;
    int stuck = 0, ended = 0, unclear = 0;
    void For(std::uint64_t ms, Sample s) {
        for (std::uint64_t end = at + ms; at < end; at += kFrame) {
            switch (w.Frame(s, at)) {
            case Step::stuck: ++stuck; break;
            case Step::ended: ++ended; break;
            case Step::unclear: ++unclear; break;
            case Step::none: break;
            }
        }
    }
};

const Sample kTitle{true, false, false, false};
const Sample kLoading{false, true, false, false};
const Sample kPlay{false, false, true, false};
const Sample kNoLink{false, false, false, false};   // a cutscene without Link, a movie, the staff roll

}  // namespace

TEST_CASE("stuck load: a scene load that never ends is stuck once (row 242: the world stays black)") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kStuckMs - kFrame, kLoading);
    CHECK(r.stuck == 0);
    r.For(10 * 60'000, kLoading);   // (ten more minutes: still once)
    CHECK(r.stuck == 1);
    CHECK(r.w.Marked());
    CHECK(r.unclear == 0);
}

TEST_CASE("stuck load: normal loads (seconds) and long play never count") {
    Run r;
    r.For(5'000, kTitle);
    for (int i = 0; i < 50; ++i) {   // (50 scene changes, 40 s each at worst: a slow disk)
        r.For(40'000, kLoading);
        r.For(60'000, kPlay);
    }
    CHECK(r.stuck == 0);
    CHECK(r.ended == 0);
    CHECK(r.unclear == 0);
}

TEST_CASE("stuck load: Link-less scenes are not a load (New Game intro, Deku Tree, staff roll, title demo, collapse, "
          "warps)") {
    Run r;
    r.For(5'000, kTitle);
    r.For(3'000, kLoading);
    r.For(30 * 60'000, kNoLink);   // (half an hour of cutscene: the staff roll and more)
    CHECK(r.stuck == 0);
    CHECK(r.unclear == 1);   // (logged once, never asked about)
    r.For(1'000, kPlay);
    r.For(30 * 60'000, kNoLink);
    CHECK(r.unclear == 2);   // (once a stretch)
    CHECK(r.stuck == 0);
    CHECK_FALSE(r.w.Marked());
}

TEST_CASE("stuck load: the boot before the first title never counts (a fresh install's first start)") {
    Run r;
    r.For(10 * 60'000, kLoading);   // (the game's own start: shader caches made for minutes)
    r.For(10 * 60'000, kNoLink);    // (the boot movie)
    CHECK(r.stuck == 0);
    CHECK(r.unclear == 0);
    r.For(1'000, kTitle);
    r.For(kStuckMs + 1'000, kLoading);
    CHECK(r.stuck == 1);
}

TEST_CASE("stuck load: the title stops the time, a load that ends after all takes its record back") {
    Run r;
    r.For(1'000, kTitle);
    r.For(kStuckMs - 10'000, kLoading);
    r.For(1'000, kTitle);   // (back to the title: the time starts again)
    r.For(kStuckMs - 10'000, kLoading);
    CHECK(r.stuck == 0);
    r.For(20'000, kLoading);
    CHECK(r.stuck == 1);
    r.For(10'000, kNoLink);   // (the load ended, no Link yet: still marked)
    CHECK(r.ended == 0);
    r.For(1'000, kPlay);      // (the world came after all: a slow PC, not a stuck load)
    CHECK(r.ended == 1);
    CHECK_FALSE(r.w.Marked());
}

TEST_CASE("stuck load: quitting to the title from a black screen keeps the record") {
    Run r;
    r.For(1'000, kTitle);
    r.For(kStuckMs + 1'000, kLoading);
    REQUIRE(r.stuck == 1);
    r.For(5'000, kTitle);
    CHECK_FALSE(r.w.Marked());   // (that load never ended: nothing may take its record back)
    CHECK(r.w.Recorded());
    CHECK(r.ended == 0);
    r.For(kStuckMs + 1'000, kLoading);   // (stuck again: the record is there already)
    CHECK(r.stuck == 1);
}

// review-fix-stuck-load-path: a real stuck load, a quit to the title, then playing on (a save loaded, a retry, a new
// file): the record stays for the next start's ask. Round 1 gave ended here and took it back.
TEST_CASE("stuck load: a quit to the title from a stuck load, then playing on, keeps the record") {
    Run r;
    r.For(1'000, kTitle);
    r.For(kStuckMs + 1'000, kLoading);
    REQUIRE(r.stuck == 1);
    r.For(5'000, kTitle);
    r.For(3'000, kLoading);   // (a short load: a save, a retry or a new file)
    r.For(1'000, kNoLink);
    r.For(10'000, kPlay);
    CHECK(r.ended == 0);
    CHECK(r.w.Recorded());
    r.For(5'000, kTitle);     // (and again: the title, a load that sticks)
    r.For(kStuckMs + 1'000, kLoading);
    CHECK(r.stuck == 1);      // (one record a run)
    r.For(5'000, kPlay);
    CHECK(r.ended == 0);
}

TEST_CASE("stuck load: after a load that ended after all, a later stuck load makes a record again") {
    Run r;
    r.For(1'000, kTitle);
    r.For(kStuckMs + 1'000, kLoading);
    r.For(1'000, kPlay);      // (a slow PC: the record goes)
    REQUIRE(r.ended == 1);
    CHECK_FALSE(r.w.Recorded());
    r.For(5'000, kTitle);
    r.For(kStuckMs + 1'000, kLoading);
    CHECK(r.stuck == 2);
    r.For(5'000, kTitle);
    r.For(5'000, kPlay);
    CHECK(r.ended == 1);
}

TEST_CASE("stuck load: LoadMs is the current load's running time") {
    Watch w;
    CHECK(w.Frame(kTitle, 100) == Step::none);
    CHECK(w.Frame(kLoading, 600) == Step::none);
    CHECK(w.Frame(kLoading, 900) == Step::none);
    CHECK(w.LoadMs() == 300);
    CHECK(w.Frame(kPlay, 1'000) == Step::none);
    CHECK(w.LoadMs() == 0);
}

// review-01111-a-2: the module's frame stops while the game does not run; such a gap is never a load's time.
TEST_CASE("stuck load: a pause mid-load (the emulator's pause) is not stuck") {
    Run r;
    r.For(1'000, kTitle);
    r.For(60'000, kLoading);
    r.at += 10 * 60'000;   // (paused ten minutes: no frames)
    r.For(30'000, kLoading);
    CHECK(r.stuck == 0);
    r.For(5'000, kPlay);   // (the load ends)
    CHECK(r.stuck == 0);
    CHECK(r.ended == 0);
}

TEST_CASE("stuck load: the window in the background (pause on unfocus), again and again, is not stuck") {
    Run r;
    r.For(1'000, kTitle);
    for (int i = 0; i < 20; ++i) {   // (4 s of frames, then 3 minutes away: 20 times)
        r.For(4'000, kLoading);
        r.at += 3 * 60'000;
    }
    CHECK(r.stuck == 0);   // (80 s of frames + 19 capped gaps of 1 s)
    CHECK(r.w.LoadMs() < kStuckMs);
}

TEST_CASE("stuck load: the PC asleep in a cutscene or a load is neither stuck nor unclear") {
    Run r;
    r.For(1'000, kTitle);
    r.For(30'000, kNoLink);
    r.at += 8 * 3'600'000;   // (eight hours asleep)
    r.For(30'000, kNoLink);
    CHECK(r.unclear == 0);
    r.For(30'000, kLoading);
    r.at += 8 * 3'600'000;
    r.For(30'000, kLoading);
    CHECK(r.stuck == 0);
}

TEST_CASE("stuck load: a pause does not hide a real stuck load (2 minutes of frames still count)") {
    Run r;
    r.For(1'000, kTitle);
    r.For(60'000, kLoading);
    r.at += 10 * 60'000;
    CHECK(r.stuck == 0);
    r.For(61'000, kLoading);   // (60 s + 1 s capped gap + 61 s: over 2 minutes of the game running)
    CHECK(r.stuck == 1);
}

TEST_CASE("stuck load: a clock that goes back adds nothing") {
    Watch w;
    CHECK(w.Frame(kTitle, 5'000) == Step::none);
    CHECK(w.Frame(kLoading, 6'000) == Step::none);
    CHECK(w.Frame(kLoading, 1'000) == Step::none);
    CHECK(w.LoadMs() == 0);
}

// fix-stuck-load-0141 (rows 537-554): New Game's load plays the opening's movie (154 s) with the load flag on.
namespace {
const Sample kOpeningLoad{false, true, false, true};   // the game took its request for the opening this sample
const Sample kOpeningAsked{false, false, false, true};  // the request just before the load
}  // namespace

TEST_CASE("stuck load: a new file's opening (its movie inside New Game's load) is not stuck") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kFrame, kOpeningLoad);
    r.For(156'000, kLoading);   // (akira-20261201, kortez-0132: the load ended a second after the 154 s movie)
    r.For(10'000, kPlay);
    CHECK(r.stuck == 0);
    CHECK(r.ended == 0);
    CHECK(r.unclear == 0);
}

TEST_CASE("stuck load: the opening's request just before its load counts for that load") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kFrame, kOpeningAsked);
    r.For(kStuckMs + 60'000, kLoading);
    CHECK(r.stuck == 0);
    CHECK(r.w.LimitMs() == kStuckMs + kOpeningMs);
}

TEST_CASE("stuck load: an opening's load that never ends is still stuck, after the movie's time on top") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kFrame, kOpeningLoad);
    r.For(kStuckMs + kOpeningMs - 2 * kFrame, kLoading);
    CHECK(r.stuck == 0);
    r.For(60'000, kLoading);
    CHECK(r.stuck == 1);
    CHECK(r.w.Opening());
}

TEST_CASE("stuck load: once Link is in the world (or the title is up) the next load has the plain limit") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kFrame, kOpeningLoad);
    r.For(30'000, kLoading);
    r.For(10'000, kPlay);
    CHECK_FALSE(r.w.Opening());
    r.For(kStuckMs + 1'000, kLoading);
    CHECK(r.stuck == 1);

    Run t;
    t.For(5'000, kTitle);
    t.For(kFrame, kOpeningAsked);
    t.For(5'000, kTitle);   // (back to the title before the load: a later load is no opening)
    t.For(kStuckMs + 1'000, kLoading);
    CHECK(t.stuck == 1);
}

namespace {
// Runs a window of `frames` (1/60 s) frames from `from`; counts the lines.
struct Lines {
    WindowLog log;
    int opening = 0, warn = 0;
    void For(std::uint64_t from, std::uint64_t to, bool is_opening) {
        for (std::uint64_t f = from; f < to; ++f) {
            switch (log.Frame(f, is_opening)) {
            case WindowLine::opening: ++opening; break;
            case WindowLine::warn: ++warn; break;
            case WindowLine::none: break;
            }
        }
    }
};
}  // namespace

TEST_CASE("load window line: a window that is no opening warns every minute, as before (rows 106/107)") {
    Lines l;
    l.For(1, 4 * kLongWindowFrames + 1, false);
    CHECK(l.warn == 4);
    CHECK(l.opening == 0);
    l.log.Frame(0, false);   // (the window closed: the next one counts from 0 again)
    l.For(1, kLongWindowFrames + 1, false);
    CHECK(l.warn == 5);
}

TEST_CASE("load window line: a new file's opening (rows 557/621: 240 s) is one info line, no warning") {
    Lines l;
    l.For(1, 240 * 60 + 1, true);
    CHECK(l.opening == 1);
    CHECK(l.warn == 0);
    l.log.Frame(0, false);   // Link in the world: the window ends; the next window is plain again
    l.For(1, kLongWindowFrames + 1, false);
    CHECK(l.warn == 1);
}

TEST_CASE("load window line: a slow opening (300 s, past the old 280 s) is still one info line, no warning") {
    Lines l;   // (review note 2: the allowance ends when the opening ends, not after a fixed time)
    l.For(1, 300 * 60 + 1, true);
    CHECK(l.opening == 1);
    CHECK(l.warn == 0);
    l.For(300 * 60 + 1, 600 * 60 + 1, true);   // (a very slow reader: ten minutes)
    CHECK(l.warn == 0);
}

TEST_CASE("load window line: the settle after the opening never warns, a window stuck a minute after it does") {
    Lines l;
    l.For(1, 179 * 60 + 30, true);   // the opening ends half a second before a minute mark
    l.For(179 * 60 + 30, 179 * 60 + 30 + 150, false);   // Link read: the flags' settle (2.5 s) crosses 180 s
    CHECK(l.warn == 0);
    CHECK(l.opening == 1);
    l.For(179 * 60 + 30 + 150, 179 * 60 + 30 + kLongWindowFrames + 1, false);   // still open a minute after the opening
    CHECK(l.warn == 1);
    l.log.Frame(0, false);   // the window closed: a later stuck load after the opening warns as any window
    l.For(1, 2 * kLongWindowFrames + 1, false);
    CHECK(l.warn == 3);
    CHECK(l.opening == 1);
}

TEST_CASE("load window line: minutes at the title before the opening warn as before, the opening then does not") {
    Lines l;
    l.For(1, 3 * kLongWindowFrames + 1, false);   // three minutes at the title / file select first: warned as before
    CHECK(l.warn == 3);
    l.For(3 * kLongWindowFrames + 1, 3 * kLongWindowFrames + 300 * 60, true);
    CHECK(l.warn == 3);
    CHECK(l.opening == 1);
}
