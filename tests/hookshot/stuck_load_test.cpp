// SPDX-License-Identifier: GPL-3.0-or-later
// A load that never ends (hookshot/src/coop_stuck_load.h, black-01112).
#include <doctest/doctest.h>

#include <cstdint>
#include <string>

#include "coop_stuck_load.h"

using namespace CoopStuckLoad;

namespace {

constexpr std::uint64_t kFrame = 16;

// Runs `ms` of frames with sample `s` from `at`; returns the steps other than none, in order, and moves `at` on.
struct Run {
    Watch w;
    std::uint64_t at = 1000;
    int stuck = 0, ended = 0, unclear = 0, left = 0, still = 0;
    void For(std::uint64_t ms, Sample s) {
        for (std::uint64_t end = at + ms; at < end; at += kFrame) {
            switch (w.Frame(s, at)) {
            case Step::stuck: ++stuck; break;
            case Step::ended: ++ended; break;
            case Step::unclear: ++unclear; break;
            case Step::left: ++left; break;
            case Step::still: ++still; break;
            case Step::none: break;
            }
        }
    }
};

const Sample kTitle{true, false, false, false};
const Sample kLoading{false, true, false, false};
const Sample kPlay{false, false, true, false};
const Sample kNoLink{false, false, false, false};   // a cutscene without Link, a movie, the staff roll
// fix-stuck-load-title-subscreen-0144: a page of the title (Options): its step stops (the menu is not up), its screen
// stays, and the boot's Sequence_IsLoadingBanc is still on.
const Sample kTitlePage{false, true, false, false, true};
// A file picked at the title: the screen is gone (CloseTitle.module) and the load runs.
const Sample kPickLoad{false, true, false, false, false};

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

// fix-stuck-load-title-subscreen-0144 (rows 1287 1297 1336 1343 1348): a page of the boot title held minutes is no load.
TEST_CASE("stuck load: the title's Options page held 10 minutes with the boot's load flag on is not stuck") {
    Run r;
    r.For(5'000, kTitle);
    r.For(10 * 60'000, kTitlePage);
    CHECK(r.stuck == 0);
    CHECK(r.unclear == 0);
    CHECK(r.w.LoadMs() == 0);
    CHECK(r.w.MenuGoneMs() == 0);   // (still on the title)
    r.For(2'000, kTitle);           // (back from Options: nothing was marked, nothing left)
    CHECK(r.left == 0);
    CHECK_FALSE(r.w.Recorded());
    r.For(3'000, kPickLoad);        // (Continue: the screen goes, the load counts from here)
    r.For(20'000, kPlay);
    CHECK(r.stuck == 0);
}

TEST_CASE("stuck load: a file picked (the title screen gone, the load on) for 120 s is still stuck") {
    Run r;
    r.For(5'000, kTitle);
    r.For(30'000, kTitlePage);   // (Options first)
    r.For(2'000, kTitle);
    r.For(kStuckMs - kFrame * 2, kPickLoad);
    CHECK(r.stuck == 0);
    r.For(2'000, kPickLoad);
    REQUIRE(r.stuck == 1);
    CHECK(r.w.BeganAt() == Began::boot_title);
    CHECK(r.w.MenuGoneMs() >= kStuckMs);   // (from the screen's going, not from the Options page's opening)
    CHECK(r.w.MenuGoneMs() <= kStuckMs + 2'100);
}

TEST_CASE("stuck load: a marked load, then the title's screen back (set up before its step): left once") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kStuckMs + 1'000, kPickLoad);
    REQUIRE(r.stuck == 1);
    r.For(500, kTitlePage);   // (a new title screen, its menu not up yet)
    CHECK(r.left == 1);
    r.For(2'000, kTitle);
    CHECK(r.left == 1);
    CHECK(r.w.Recorded());
}

TEST_CASE("stuck load: New Game picked after Options still has the opening's movie on top") {
    Run r;
    r.For(5'000, kTitle);
    r.For(60'000, kTitlePage);
    r.For(1'000, kTitle);
    Sample opening = kPickLoad;
    opening.opening = true;
    r.For(kFrame, opening);
    r.For(kStuckMs + 30'000, kPickLoad);
    CHECK(r.stuck == 0);
    CHECK(r.w.LimitMs() == kStuckMs + kOpeningMs);
    r.For(kOpeningMs, kPickLoad);
    CHECK(r.stuck == 1);
}

// tooling-stuck-load-record-0143 (rows 927 950 952): what the load was, and how it was left.
TEST_CASE("stuck load record: a first load from the boot title says so, with the time since the menu went away") {
    Run r;
    r.For(5'000, kTitle);
    r.For(3'000, kNoLink);   // (the title's menu went away: a file picked, the screen fades)
    r.For(kStuckMs + 1'000, kLoading);
    REQUIRE(r.stuck == 1);
    CHECK(r.w.BeganAt() == Began::boot_title);
    CHECK(r.w.MenuGoneMs() >= kStuckMs + 3'900);   // (3 s before the load, the load's 121 s)
    CHECK(r.w.MenuGoneMs() <= kStuckMs + 4'100);
}

TEST_CASE("stuck load record: a load from a title reached from play, and one in play") {
    Run r;
    r.For(5'000, kTitle);
    r.For(10'000, kLoading);
    r.For(60'000, kPlay);
    r.For(2'000, kTitle);   // (quit to the title)
    r.For(kStuckMs + 1'000, kLoading);
    REQUIRE(r.stuck == 1);
    CHECK(r.w.BeganAt() == Began::title_from_play);
    Run p;
    p.For(5'000, kTitle);
    p.For(10'000, kLoading);
    p.For(60'000, kPlay);   // (a door: the next load begins in play)
    p.For(kStuckMs + 1'000, kLoading);
    REQUIRE(p.stuck == 1);
    CHECK(p.w.BeganAt() == Began::play);
}

TEST_CASE("stuck load record: a marked load left for the title says so once, the record stays") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kStuckMs + 30'000, kLoading);
    REQUIRE(r.stuck == 1);
    r.For(2'000, kTitle);
    CHECK(r.left == 1);
    CHECK(r.w.LeftMs() >= kStuckMs + 29'000);
    CHECK(r.w.Recorded());
    CHECK_FALSE(r.w.Marked());
    CHECK(r.w.Exit() == Step::none);   // (left already: the game's end adds nothing)
    Run n;   // a load that was never marked: the title adds nothing
    n.For(5'000, kTitle);
    n.For(30'000, kLoading);
    n.For(2'000, kTitle);
    CHECK(n.left == 0);
}

TEST_CASE("stuck load record: still loading at 300 s once, the game's end leaves it (exit)") {
    Run r;
    r.For(5'000, kTitle);
    r.For(kStillMs - kFrame * 2, kLoading);
    CHECK(r.still == 0);
    r.For(10 * 60'000, kLoading);
    CHECK(r.still == 1);
    CHECK(r.w.Exit() == Step::left);
    CHECK(r.w.LeftMs() >= kStillMs + 9 * 60'000);
    CHECK(r.w.Exit() == Step::none);   // (once)
    Run e;   // the game ends while a load runs that was never marked
    e.For(5'000, kTitle);
    e.For(20'000, kLoading);
    CHECK(e.w.Exit() == Step::none);
}

TEST_CASE("stuck load record: the record's lines") {
    About a;
    a.began = Began::play;
    a.map = "spot00";
    a.menu_gone_ms = 125'400;
    a.coop = CoopState::guest;
    a.save_coming = true;
    a.free_mb = 572;
    const std::string t = AboutText(a);
    CHECK(t == "began in play (last map: spot00), 125 s after the title's menu went away; co-op guest, host's save "
               "coming: yes, session live: no; opening: no; free memory: 572 MB; title screen: gone, focus none");
    About b;
    CHECK(AboutText(b) == "began at the boot title, 0 s after the title's menu went away; solo, host's save coming: no, "
                          "session live: no; opening: no; free memory: not read; title screen: gone, focus none");
    About c;
    c.title = TitleState::page;
    c.title_focus = 2;
    CHECK(AboutText(c).find("; title screen: a page (screen still there), focus on button 2") != std::string::npos);
    c.title = TitleState::up;
    CHECK(AboutText(c).find("; title screen: up, focus on button 2") != std::string::npos);
    CHECK(t.size() < 200);   // (a kit's problem line is cut at 250)
    CHECK(LeftLine(181'900, false) == "left with the load on after 181 s (title)");
    CHECK(LeftLine(400'000, true) == "left with the load on after 400 s (exit)");
    CHECK(StillLine() == "still loading at 300 s");
}
