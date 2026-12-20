// SPDX-License-Identifier: GPL-3.0-or-later
// F6 opens the game's - menu on co-op's Multiplayer tab, Players view (hookshot/src/coop_players_open.h).
#include <doctest/doctest.h>

#include "coop_players_open.h"

using CoopPlayersOpen::Run;
using CoopPlayersOpen::Seen;
using CoopPlayersOpen::Step;
using CoopPlayersOpen::Tabs;

namespace {
Seen Shut(bool free_play = true) {
    Seen s;
    s.free_play = free_play;
    return s;
}
Seen Open(int tab, Tabs tabs = Tabs::kYes) {
    Seen s;
    s.strip_open = true;
    s.our_tab = tab;
    s.tabs = tabs;
    s.free_play = true;
    return s;
}
}  // namespace

TEST_CASE("F6 players: Minus opens the - menu, R taps to Multiplayer, then the Players view") {
    Run r;
    CHECK(r.Next(Shut(), 0) == Step::kWait);   // (not started: nothing)
    r.Start(1000, false);
    CHECK(r.On());
    CHECK(r.Next(Shut(), 1000) == Step::kPressMinus);
    CHECK(r.Next(Shut(), 1050) == Step::kPressMinus);   // held for kPressMs
    CHECK(r.Next(Shut(), 1000 + CoopPlayersOpen::kPressMs) == Step::kWait);   // let go
    CHECK(r.Next(Open(-1), 1300) == Step::kWait);   // the strip opened on a game tab: settles first
    CHECK(r.Next(Open(-1), 1300 + CoopPlayersOpen::kTapGapMs) == Step::kTapR);
    CHECK(r.Next(Open(-1), 1300 + CoopPlayersOpen::kTapGapMs + 10) == Step::kTapR);   // held for kTapMs
    CHECK(r.Next(Open(-1), 1300 + CoopPlayersOpen::kTapGapMs + CoopPlayersOpen::kTapMs) == Step::kWait);   // then the gap
    CHECK(r.Next(Open(-1), 1300 + 2 * CoopPlayersOpen::kTapGapMs) == Step::kTapR);
    CHECK(r.Next(Open(0), 1300 + 2 * CoopPlayersOpen::kTapGapMs + 50) == Step::kTapR);   // (our tab up: R still held)
    CHECK(r.Next(Open(0), 1300 + 2 * CoopPlayersOpen::kTapGapMs + CoopPlayersOpen::kTapMs) == Step::kShowPlayers);
    CHECK_FALSE(r.On());
    CHECK(r.taps() == 2);
    CHECK(r.presses() == 1);
}

TEST_CASE("F6 players: from Lobby or Mods it taps L, already on Multiplayer it shows at once") {
    Run r;
    r.Start(0, true);   // the - menu is up already: no Minus (it would shut it)
    CHECK(r.Next(Open(2), 0) == Step::kTapL);
    CHECK(r.Next(Open(1), CoopPlayersOpen::kTapGapMs) == Step::kTapL);
    CHECK(r.Next(Open(0), 2 * CoopPlayersOpen::kTapGapMs) == Step::kShowPlayers);
    Run at;
    at.Start(0, true);
    CHECK(at.Next(Open(0), 0) == Step::kShowPlayers);
    CHECK(at.presses() == 0);
}

TEST_CASE("F6 players: gives up, never presses into another screen") {
    // Another menu in front (the + menu: not the - strip): no Minus, given up.
    Run plus;
    plus.Start(0, true);
    CHECK(plus.Next(Shut(), 0) == Step::kGiveUp);
    // The game never opens the - menu (a cutscene, a load): two presses, then given up.
    Run never;
    never.Start(0, false);
    CHECK(never.Next(Shut(), 0) == Step::kPressMinus);
    CHECK(never.Next(Shut(), 500) == Step::kWait);
    CHECK(never.Next(Shut(), CoopPlayersOpen::kOpenWaitMs + 1) == Step::kPressMinus);
    CHECK(never.Next(Shut(), CoopPlayersOpen::kOpenWaitMs + 200) == Step::kWait);
    CHECK(never.Next(Shut(), 2 * CoopPlayersOpen::kOpenWaitMs + 2) == Step::kGiveUp);
    CHECK(never.presses() == CoopPlayersOpen::kMostPresses);
    // The player shuts the menu on the way: not opened again.
    Run shut;
    shut.Start(0, false);
    CHECK(shut.Next(Shut(), 0) == Step::kPressMinus);
    CHECK(shut.Next(Open(-1), 300) == Step::kWait);
    CHECK(shut.Next(Shut(), 900) == Step::kGiveUp);
    // Typing, the chat box, a load: at once.
    Run typing;
    typing.Start(0, false);
    Seen t = Shut();
    t.blocked = true;
    CHECK(typing.Next(t, 0) == Step::kGiveUp);
    // A strip that never reaches our tab (taps stop) and the whole run's limit.
    Run far;
    far.Start(0, true);
    std::uint64_t now = 0;
    int taps = 0;
    for (; taps < 20; ++taps, now += CoopPlayersOpen::kTapGapMs) {
        const Step s = far.Next(Open(-1), now);
        if (s != Step::kTapR) {
            CHECK(s == Step::kGiveUp);
            break;
        }
    }
    CHECK(taps == CoopPlayersOpen::kMostTaps);
    Run slow;
    slow.Start(0, true);
    CHECK(slow.Next(Open(-1), CoopPlayersOpen::kMostMs + 1) == Step::kGiveUp);
}

TEST_CASE("F6 players: a pack without our - tabs stops once the strip settled (F6's drawn list then)") {
    Run r;
    r.Start(0, false);
    CHECK(r.Next(Shut(), 0) == Step::kPressMinus);
    CHECK(r.Next(Open(-1, Tabs::kNo), 200) == Step::kWait);   // (just opened: settles first)
    CHECK(r.Next(Open(-1, Tabs::kNo), 200 + CoopPlayersOpen::kTapGapMs) == Step::kNoTabs);
    CHECK_FALSE(r.On());
    // This opening's lookup not run yet (a stall): no verdict, no tap, it waits; then the tabs are found and it taps.
    Run late;
    late.Start(0, true);
    CHECK(late.Next(Open(-1, Tabs::kUnknown), 0) == Step::kWait);
    CHECK(late.Next(Open(-1, Tabs::kUnknown), 3000) == Step::kWait);
    CHECK(late.taps() == 0);
    CHECK(late.Next(Open(-1, Tabs::kYes), 3100) == Step::kTapR);
    // Never looked up within the run's limit: given up, not "no tabs" (the next F6 tries again).
    Run never;
    never.Start(0, true);
    CHECK(never.Next(Open(-1, Tabs::kUnknown), 0) == Step::kWait);
    CHECK(never.Next(Open(-1, Tabs::kUnknown), CoopPlayersOpen::kMostMs + 1) == Step::kGiveUp);
}

TEST_CASE("F6 players: Minus only in free play (no event, load or other screen)") {
    // An event, a load or another screen with the - menu shut: nothing pressed, stopped.
    Run cutscene;
    cutscene.Start(0, false);
    CHECK(cutscene.Next(Shut(false), 0) == Step::kNotFree);
    CHECK(cutscene.presses() == 0);
    CHECK_FALSE(cutscene.On());
    // Free play at the first press, an event before the second: no second press.
    Run talk;
    talk.Start(0, false);
    CHECK(talk.Next(Shut(), 0) == Step::kPressMinus);
    CHECK(talk.Next(Shut(false), CoopPlayersOpen::kOpenWaitMs + 1) == Step::kNotFree);
    CHECK(talk.presses() == 1);
    // The strip opened after the second press (a stall): said, so the log can tell.
    Run slow;
    slow.Start(0, false);
    CHECK(slow.Next(Shut(), 0) == Step::kPressMinus);
    CHECK(slow.Next(Shut(), CoopPlayersOpen::kOpenWaitMs + 1) == Step::kPressMinus);
    CHECK(slow.Next(Open(-1), CoopPlayersOpen::kOpenWaitMs + 900) == Step::kWait);
    CHECK(slow.opened_after_second());
    // In the - menu already (not free play there): the taps still go.
    Run in_menu;
    in_menu.Start(0, true);
    Seen open = Open(2);
    open.free_play = false;
    CHECK(in_menu.Next(open, 0) == Step::kTapL);
}

// F6's run under CoopNavLock (coop_pause_tab_module.cpp OnPad): while the run is on, the page and the game get its taps
// only; the read after its end the player's own press goes through.
#include "coop_nav_lock.h"

TEST_CASE("F6 players: a player's L, R, B, Minus or A during the run does not reach the page, after it it does") {
    constexpr std::uint64_t kA = 0x1, kB = 0x2, kL = 0x400, kR = 0x800, kMinus = 0x800000;   // (any distinct bits)
    const std::uint64_t player = kA | kB | kL | kR;
    CoopNavLock::Track lock;
    Run r;
    r.Start(0, true);   // (the - menu up: L taps to Multiplayer)
    const auto read = [&](const Seen& seen, std::uint64_t now) {
        std::uint64_t in = player;
        bool held = false;
        lock.Note(r.On(), player, now, &held);
        if (held) in = 0;
        if (r.On()) {
            switch (r.Next(seen, now)) {
            case Step::kPressMinus: in |= kMinus; break;
            case Step::kTapL: in |= kL; break;
            case Step::kTapR: in |= kR; break;
            default: break;
            }
        }
        return in;
    };
    CHECK(read(Open(2), 0) == kL);                               // (its tap, not the player's A B R)
    CHECK(read(Open(1), 100) == 0);                              // (its wait: nothing of the player's)
    CHECK(read(Open(1), CoopPlayersOpen::kTapGapMs) == kL);
    CHECK(read(Open(0), CoopPlayersOpen::kTapGapMs + 50) == kL);  // (its L still held, not the player's)
    CHECK(read(Open(0), CoopPlayersOpen::kTapGapMs + CoopPlayersOpen::kTapMs) == 0);  // (kShowPlayers: done this read)
    CHECK_FALSE(r.On());
    constexpr std::uint64_t after = CoopPlayersOpen::kTapGapMs + CoopPlayersOpen::kTapMs + 16;
    CHECK(read(Open(0), after) == player);   // (the next read: the player's own)
    CHECK_FALSE(lock.Held(after));
}

TEST_CASE("F6 players: given up, the player's pad is back the next read") {
    CoopNavLock::Track lock;
    Run r;
    r.Start(0, false);
    bool held = false;
    lock.Note(r.On(), 0x1, 0, &held);
    CHECK(held);
    Seen typing = Shut();
    typing.blocked = true;
    CHECK(r.Next(typing, 10) == Step::kGiveUp);
    lock.Note(r.On(), 0x1, 26, &held);
    CHECK_FALSE(held);
}

// rca-f1-lost-press-0144: the game reads its pad several times a frame and its Map step may take a later read than our
// page did. A tap at one read only lost R about half the time (CoopMenu_00 never opened, the Map came back).
namespace {
// Reads every 4 ms from the strip's opening; our page's tab follows the press edge of R or L at the read it sees it.
struct Sim {
    int tab;
    int r_reads = 0, l_reads = 0, show = 0, max_tab = -1;
    bool prev_r = false, prev_l = false;
    std::uint64_t show_ms = 0, last_tap_ms = 0;
};
void Drive(Run& r, Sim& s, std::uint64_t until) {
    for (std::uint64_t now = 0; now < until && r.On(); now += 4) {
        const Step st = r.Next(Open(s.tab), now);
        const bool rr = st == Step::kTapR, ll = st == Step::kTapL;
        s.r_reads += rr ? 1 : 0, s.l_reads += ll ? 1 : 0;
        if (rr || ll) s.last_tap_ms = now;
        if (rr && !s.prev_r) s.tab = s.tab < 0 ? 0 : s.tab + 1;   // (press edge: one step)
        if (ll && !s.prev_l) s.tab = s.tab - 1;
        s.prev_r = rr, s.prev_l = ll;
        if (s.tab > s.max_tab) s.max_tab = s.tab;
        if (st == Step::kShowPlayers) ++s.show, s.show_ms = now;
    }
}
}  // namespace

TEST_CASE("F1/F6: R is held for kTapMs, so a late read of the game's Map step still gets it: one step, then the page") {
    Run r;
    r.Start(0, true);   // (the - menu up on the Map)
    Sim s{-1};
    Drive(r, s, 2000);
    CHECK_FALSE(r.On());
    CHECK(s.show == 1);
    CHECK(s.r_reads == static_cast<int>(CoopPlayersOpen::kTapMs / 4));   // (every read of the hold: was 1)
    CHECK(s.l_reads == 0);
    CHECK(s.max_tab == 0);   // (one page step only: never Lobby)
    CHECK(s.tab == 0);
    CHECK(s.show_ms >= s.last_tap_ms + 4);   // (the page after the hold, never while R is still pressed)
    CHECK(r.taps() == 1);
}

TEST_CASE("F1/F6: from Lobby L is held for kTapMs and it ends on Multiplayer") {
    Run r;
    r.Start(0, true);
    Sim s{1};
    Drive(r, s, 2000);
    CHECK(s.show == 1);
    CHECK(s.l_reads == static_cast<int>(CoopPlayersOpen::kTapMs / 4));
    CHECK(s.r_reads == 0);
    CHECK(s.tab == 0);
    CHECK(r.taps() == 1);
}

TEST_CASE("F1/F6: the hold ends at once when the run is stopped or blocked, the strip shuts, or the time runs out") {
    Run blocked;
    blocked.Start(0, true);
    CHECK(blocked.Next(Open(-1), 0) == Step::kTapR);
    Seen t = Open(-1);
    t.blocked = true;
    CHECK(blocked.Next(t, 4) == Step::kGiveUp);
    CHECK(blocked.Next(Open(-1), 8) == Step::kWait);
    Run shut;
    shut.Start(0, true);
    CHECK(shut.Next(Open(-1), 0) == Step::kTapR);
    CHECK(shut.Next(Shut(), 4) == Step::kGiveUp);
    Run stopped;
    stopped.Start(0, true);
    CHECK(stopped.Next(Open(-1), 0) == Step::kTapR);
    stopped.Stop();
    CHECK(stopped.Next(Open(-1), 4) == Step::kWait);
    Run late;
    late.Start(0, true);
    CHECK(late.Next(Open(-1, Tabs::kUnknown), 0) == Step::kWait);
    CHECK(late.Next(Open(-1), CoopPlayersOpen::kMostMs - 10) == Step::kTapR);
    CHECK(late.Next(Open(-1), CoopPlayersOpen::kMostMs + 1) == Step::kGiveUp);
    // A new run starts with no tap held.
    Run again;
    again.Start(0, true);
    CHECK(again.Next(Open(-1), 0) == Step::kTapR);
    again.Start(10, true);
    CHECK(again.Next(Open(0), 14) == Step::kShowPlayers);
}
