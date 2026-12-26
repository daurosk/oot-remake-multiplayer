// SPDX-License-Identifier: GPL-3.0-or-later
// The pause menu's Multiplayer tab (coop_pause_tab.h): when its page shows, what
// the module does to the game, what the pad lets through, and the probe's lines.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "coop_list_pages.h"
#include "coop_pause_tab.h"
#include "coop/net/link_end.hpp"
#include "hos_coop_host.h"

namespace {

using namespace CoopPauseTab;

constexpr int kMinusMode = 0;   // (the strip's mode in the - menu: any mode but kPlusMode; one for every case)

Facts Strip(std::uint64_t screen, int tabs, int lit, int mode = kPlusMode, int state = 2) {
    Facts f;
    f.kind = Kind::kStrip;
    f.screen = screen;
    f.tabs = tabs, f.lit = lit, f.mode = mode, f.state = state;
    return f;
}

Facts Pages(std::uint64_t screen, int page, int asked, int state = 2) {
    Facts f;
    f.kind = Kind::kPages;
    f.screen = screen;
    f.page = page, f.asked = asked, f.state = state;
    return f;
}

Facts Blocker(int state) {
    Facts f;
    f.kind = Kind::kBlocker;
    f.screen = 0xb000;
    f.state = state;
    return f;
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    for (const auto& l : lines) {
        if (l.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// A page whose panes and game calls were found (the module's SetUsable), as in a game with the pack and module.
Page UsablePage() {
    Page p;
    p.SetUsable(true);
    return p;
}

// The menu open on System, the strip with `tabs` tabs (the page needs 4 or more), at `now`.
void OnSystem(Page& p, std::uint64_t now, int tabs = 5) {
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now);
    p.OnScreen(Strip(0x9000, tabs, kSystemPage), now);
}

// A page that can open Longshot's own menu from System's Longshot Settings button (player report 261).
Page LongshotPage() {
    Page p = UsablePage();
    p.SetSettingsUsable(true);
    p.SetLongshotMenu(true);
    return p;
}

// The - menu's first tab of ours open (R on Map), its page's views and its list on the right (the module's rows and
// lines set as MinusWords would).
Page MinusPageOn(std::uint64_t now) {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(kPadR, now + 2), p.OnPad(0, now + 4);
    p.TakeStripSound();
    p.MinusTabChanged();
    return p;
}

// A on System's Longshot Settings button (which: 1; -1 another of System's buttons), as the module tells the page
// while A is held: the buttons the game gets.
std::uint64_t Open(Page& p, std::uint64_t now, int which = 1) {
    p.SetSystemButton(which);
    const std::uint64_t got = p.OnPad(kPadA, now);
    p.SetSystemButton(-1);
    return got;
}

}  // namespace

TEST_CASE("pause tab: the screens are known by their class's vtable") {
    CHECK(KindOf(kPagesVtable) == Kind::kPages);
    CHECK(KindOf(kStripVtable) == Kind::kStrip);
    for (const std::uint64_t v : kBlockerVtables) {
        CHECK(KindOf(v) == Kind::kBlocker);
    }
    CHECK(KindOf(0x4bf06e8) == Kind::kOther);   // the title (UITitleScreen)
    CHECK(KindOf(0x4be8300) == Kind::kOther);   // the HUD (UIMapMenuScreen): updates every frame in play
    // Guest addresses, main at 0x80020000 (docs/game-ui.md and the game's names list).
    CHECK(0x80020000 + kPagesVtable == 0x84c0baa8);
    CHECK(0x80020000 + kStripVtable == 0x84c08aa0);
    CHECK(0x80020000 + kMenuManager == 0x84e9cfa8);
    CHECK(0x80020000 + kBlockerVtables[0] == 0x84c0fbf8);   // UISystemWindowScreen
    CHECK(0x80020000 + kBlockerVtables[7] == 0x84c07068);   // UIGameOverScreen
    CHECK(0x80020000 + kSetVisible == 0x8022aea0);
    CHECK(0x80020000 + kTabFill == 0x80a8ab50);
    CHECK(0x80020000 + kTabLight == 0x802ecf60);
    CHECK(0x80020000 + kPaneTable == 0x8045c040);
    CHECK(0x80020000 + kPaneAlpha == 0x802f8ac0);
    CHECK(0x80020000 + kTabOpen == 0x80228350);
    CHECK(0x80020000 + kPaneMoved == 0x8154af50);
    CHECK(0x80020000 + kScreenSound == 0x8045e400);
    CHECK(0x80020000 + kPathFind == 0x8045c4a0);
    CHECK(0x80020000 + kPaneSetMsg == 0x80459520);
    CHECK(0x80020000 + kPaneByName == 0x8045e300);
}

TEST_CASE("pause tab: the presses the module takes have the game's own sounds") {
    Page p = LongshotPage();
    OnSystem(p, 1000);
    CHECK(p.TakePagesSound() == nullptr);
    p.OnPad(kPadR, 1000);   // (R on System: the game's own, no sound of ours)
    CHECK(p.TakePagesSound() == nullptr);
    p.OnPad(0, 1016);
    Open(p, 1032);   // (A on the Longshot Settings button: taken from the game, so its sound is ours)
    CHECK(std::string(p.TakePagesSound()) == "button_decide");
    CHECK(p.TakePagesSound() == nullptr);   // (once)
    p.OnPad(0, 1048);
    p.OnPad(kPadA, 1064);   // (A on one of System's own buttons: the game's, no sound of ours)
    CHECK(p.TakePagesSound() == nullptr);
}

TEST_CASE("pause tab: Longshot Settings does not open off System, mid-step, in the Minus menu, on a strip of under four tabs or under a window") {
    std::uint64_t now = 1000;
    SUBCASE("on Items") {
        Page p = LongshotPage();
        p.OnScreen(Pages(0xa000, 4, 4), now);
        p.OnScreen(Strip(0x9000, 5, 4), now);
        CHECK(p.OnPad(kPadR, now) == kPadR);   // (the game's: Items to System)
        CHECK_FALSE(p.TakeOpenLongshotMenu());
        p.OnPad(0, now + 1);
        CHECK(Open(p, now + 2) == 0);   // (on our button, the menu not opened: kept from the game)
        CHECK_FALSE(p.TakeOpenLongshotMenu());
    }
    SUBCASE("mid-step to System") {
        Page p = LongshotPage();
        p.OnScreen(Pages(0xa000, 4, kSystemPage), now);
        p.OnScreen(Strip(0x9000, 5, kSystemPage), now);
        CHECK(Open(p, now) == 0);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
    }
    SUBCASE("the Minus menu") {
        Page p = LongshotPage();
        p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now);
        p.OnScreen(Strip(0x9000, 5, 2, 0), now);
        CHECK(Open(p, now) == 0);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
    }
    SUBCASE("three tabs: fewer than the game's four") {
        Page p = LongshotPage();
        OnSystem(p, now, 3);
        CHECK(Open(p, now) == 0);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
        // (the game's own four are enough: no tab of ours is needed)
        p.OnPad(0, now + 1);
        OnSystem(p, now + 2, 4);
        CHECK(Open(p, now + 2) == 0);
        CHECK(p.TakeOpenLongshotMenu());
    }
    SUBCASE("the menu still opening") {
        Page p = LongshotPage();
        p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage, 1), now);
        p.OnScreen(Strip(0x9000, 5, kSystemPage, kPlusMode, 1), now);
        CHECK(Open(p, now) == 0);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
    }
    SUBCASE("a window over the System page (Save, Options, a question)") {
        Page p = LongshotPage();
        OnSystem(p, now);
        p.OnScreen(Blocker(2), now);
        CHECK(Open(p, now + 10) == kPadA);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
        // Gone (state 0) for a while: the button's A is ours again.
        p.OnScreen(Blocker(0), now + 20);
        p.OnPad(0, now + 299);
        OnSystem(p, now + 300);
        CHECK(Open(p, now + 300) == 0);
        CHECK(p.TakeOpenLongshotMenu());
    }
    SUBCASE("the screens' updates stopped") {
        Page p = LongshotPage();
        OnSystem(p, now);
        // (the pad is polled every frame while the game runs; with no call at all it would be a stall of the whole
        // game, which keeps the screens fresh: AfterStall)
        for (std::uint64_t t = now + 16; t < now + 1000; t += 16) p.OnPad(0, t);
        CHECK(Open(p, now + 1000) == 0);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
    }
}

TEST_CASE("pause tab: the probe logs a screen's first update, its first second's count and each change") {
    Probe p;
    auto lines = p.Seen(Strip(0x9000, 5, 5), 1000);
    REQUIRE(lines.size() == 1);
    CHECK(Has(lines, "the tab strip (MenuOverlay_00), screen 0x9000: its updates reach the module (patch 0030)"));
    CHECK(Has(lines, "5 tabs, the Plus menu, lights category 5, state 2"));
    for (int i = 1; i < 60; ++i) {
        CHECK(p.Seen(Strip(0x9000, 5, 5), 1000 + 16 * static_cast<std::uint64_t>(i)).empty());
    }
    lines = p.Seen(Strip(0x9000, 5, 5), 2000);
    REQUIRE(lines.size() == 1);
    CHECK(Has(lines, "the tab strip (MenuOverlay_00): 61 updates in its first 1000 ms"));
    CHECK(p.Seen(Strip(0x9000, 5, 5), 3000).empty());
    lines = p.Seen(Strip(0x9000, 5, 4), 3016);
    REQUIRE(lines.size() == 1);
    CHECK(Has(lines, "lights category 4, state 2 (was 5 tabs, the Plus menu, lights category 5, state 2)"));
    CHECK(Has(p.Seen(Strip(0x9000, 5, 2, 0), 3032), "the Minus menu, lights category 2"));   // (mode 0: Minus, seen in a run)
    lines = p.Seen(Pages(0xa000, 5, 5), 3048);
    CHECK(Has(lines, "the pause menu's pages (PlusMenu_00), screen 0xa000: its updates reach the module"));
    CHECK(Has(p.Seen(Pages(0xa000, 5, 4), 3064), "page 5, asked 4, state 2 (was page 5, asked 5, state 2)"));
    CHECK(Has(p.Seen(Strip(0x9100, 4, 5), 4000), "screen 0x9100: its updates reach the module"));
    Facts other;
    other.screen = 0x9000;
    CHECK(p.Seen(other, 0).empty());
    CHECK(p.Seen(Blocker(2), 0).empty());
}

TEST_CASE("pause tab (0.11.9): the five entries' words, in at most a row's width") {
    SessionView idle;
    CHECK(RowTexts(idle) ==
          std::vector<std::string>{"Find a game", "Host a game", "Join a game", "Players", "Co-op settings"});
    SessionView host;
    host.s.hosting = host.s.in_one = true;
    host.players = 1;
    CHECK(RowTexts(host) ==
          std::vector<std::string>{"Find a game", "Your game", "Join a game", "Players (just you)", "Co-op settings"});
    host.players = 3;
    host.asking = {"Saria"};
    CHECK(RowTexts(host)[kRowHost] == "Your game: Saria asks");
    CHECK(RowTexts(host)[kRowPlayers] == "Players (3)");
    host.asking = {"Saria", "Mido"};
    CHECK(RowTexts(host)[kRowHost] == "Your game: 2 ask");
    SessionView guest;
    guest.s.in_one = true;
    guest.players = 2;
    CHECK(RowTexts(guest) ==
          std::vector<std::string>{"Find a game", "Host a game", "Your game", "Players (2)", "Co-op settings"});
    SessionView joining;
    joining.connecting = true;
    joining.s.in_one = true;
    CHECK(RowTexts(joining)[kRowJoin] == "Connecting...");
    SessionView w;
    w.s.in_one = w.s.wait_host = true;
    CHECK(RowTexts(w)[kRowJoin] == "Copy answer code");
    SessionView starting;
    starting.s.in_one = starting.s.hosting = true;
    starting.connecting = true;
    CHECK(RowTexts(starting)[kRowHost] == "Starting to host...");
    SessionView fv;
    fv.s.failed = true;
    CHECK(RowTexts(fv)[kRowHost] == "Co-op failed: why");
    SessionView turned;
    turned.s.in_one = true;
    turned.turned_away = "full";
    CHECK(RowTexts(turned)[kRowJoin] == "Turned away");
    turned.link_loop = true;   // (nobody turned it away: the link kept dropping)
    CHECK(RowTexts(turned)[kRowJoin] == "Connection lost");

    for (const SessionView& v : {idle, host, guest, joining, w, starting, fv, turned}) {
        for (const std::string& r : RowTexts(v)) CHECK(r.size() <= kRowChars);
    }
}

TEST_CASE("pause tab: without System's panes or the game's calls Longshot Settings never opens, and the mouse is told so") {
    // (an old or mismatched pack, a module without the scratch API: System's A and its focused button stay System's)
    std::uint64_t now = 1000;
    Page p;   // (not usable until the module says so)
    p.SetSettingsUsable(true);
    p.SetLongshotMenu(true);
    CHECK(p.MousePage() == -2);
    OnSystem(p, now);
    CHECK(Open(p, now) == 0);   // (kept from the game: it does not know our button)
    CHECK_FALSE(p.TakeOpenLongshotMenu());
    p.OnPad(0, now + 1);
    CHECK(p.OnPad(kPadA, now + 2) == kPadA);   // (System's A)
    p.OnPad(0, now + 3);
    // Usable: the mouse's tabs are the game's four (-1), and A on the button opens Longshot's menu.
    p.SetUsable(true);
    CHECK(p.MousePage() == -1);
    OnSystem(p, now + 4);
    CHECK(Open(p, now + 4) == 0);
    CHECK(p.TakeOpenLongshotMenu());
    CHECK(p.MousePage() == -1);
    // Its panes lost (a new screen whose look-up failed): the mouse is told, System's own A is the game's.
    p.OnPad(0, now + 5);
    p.SetUsable(false);
    CHECK(p.MousePage() == -2);
    CHECK(p.OnPad(kPadA, now + 6) == kPadA);
    CHECK_FALSE(p.TakeOpenLongshotMenu());
}

TEST_CASE("pause tab: a screen reopened at the same address, or with a new layout, is a new screen") {
    std::uint64_t now = 1000;
    Page p = UsablePage();
    const std::uint64_t g1 = p.Track(Pages(0xa000, kSystemPage, kSystemPage, 1));
    CHECK(g1 != 0);
    CHECK(p.Track(Pages(0xa000, kSystemPage, kSystemPage, 1)) == g1);   // (still opening)
    CHECK(p.Track(Pages(0xa000, kSystemPage, kSystemPage, 2)) == g1);   // (open)
    CHECK_FALSE(p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now).any());   // (nothing of ours set in the pages)
    // Closed and opened again at the same address: a new screen.
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage, 3), now + 10);
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage, 0), now + 20);
    const std::uint64_t g2 = p.Track(Pages(0xa000, kSystemPage, kSystemPage, 1));
    CHECK(g2 != g1);
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage, 2), now + 30);
    // A new layout at the same address: a new screen too.
    Facts f = Pages(0xa000, kSystemPage, kSystemPage, 2);
    f.layout = 0x7000;
    CHECK(p.Track(f) != g2);
    // The strip the same way (nothing of ours is set in it, but a look-up there goes stale with it).
    const std::uint64_t s1 = p.Track(Strip(0x9000, 5, kSystemPage, kPlusMode, 1));
    CHECK(s1 != 0);
    CHECK(p.Track(Strip(0x9000, 5, kSystemPage)) == s1);   // (open)
    CHECK_FALSE(p.OnScreen(Strip(0x9000, 5, kSystemPage), now + 50).any());
    p.OnScreen(Strip(0x9000, 5, kSystemPage, kPlusMode, 0), now + 60);
    const std::uint64_t s2 = p.Track(Strip(0x9000, 5, kSystemPage, kPlusMode, 1));
    CHECK(s2 != s1);
    CHECK(p.Track(Strip(0x9000, 5, kSystemPage)) == s2);
    CHECK(p.Track(Strip(0x9100, 5, kSystemPage)) != s2);   // (a new address)
}

TEST_CASE("pause tab: co-op that came with the game's start, and a failed Host, show the Session view") {
    // (the launcher rule, as co-op's menu: Host.bat / Join.bat / coop.ini co-op is not started or stopped here)
    Session launcher;
    launcher.by_launcher = launcher.in_one = true;
    launcher.in_one = false;   // (not connected yet: still not Host)
    SessionView lv;
    lv.s = launcher;
    CHECK(RowTexts(lv)[kRowJoin] == "Your game");
    // A Host (or Join) that failed: the row says so (why: the details list).
    Session failed;
    failed.failed = true;
    SessionView fv;
    fv.s = failed;
    CHECK(RowTexts(fv)[kRowHost] == "Co-op failed: why");
}

TEST_CASE("pause tab: a screen update nested on the same thread is told so, other threads are not") {
    {
        const ScreenGuard outer;
        CHECK_FALSE(outer.Nested());
        {
            const ScreenGuard inner;   // (a game call of ours ran a screen update again)
            CHECK(inner.Nested());
        }
        const ScreenGuard again;
        CHECK(again.Nested());   // (the inner one ending leaves the outer one in place)
        bool other = true;
        std::thread t([&] {
            const ScreenGuard g;
            other = g.Nested();
        });
        t.join();
        CHECK_FALSE(other);
    }
    const ScreenGuard after;
    CHECK_FALSE(after.Nested());
}

TEST_CASE("pause tab: co-op ended in the friend's save: the note keeps its header and the save's line shows whole") {
    const std::string loop = std::string(coop::net::kLinkLoopSays) +
                             " (closed by the host's server). Co-op stopped: choose Join again to retry.";
    const struct {
        std::string note, header;
    } ends[] = {{kHostEndedSays, kHostEndedHeader},
                {kGaveUpSays, kLinkLostHeader},
                {loop, kLinkLostHeader},
                {"Turned away: the host took you out of the game Check the room and the join password, then Join again.",
                 "Could not start"}};
    for (const auto& e : ends) {
        CAPTURE(e.note);
        SessionView v;
        v.version = "Squadala! v0.11.6";
        const auto text = [&v] {
            std::string all;
            const auto lines = DetailLines(v);
            for (std::size_t i = 1; i < lines.size(); ++i) {
                if (lines[i].name.empty() || !lines[i].value.empty()) continue;   // (the Release row has a value)
                if (!all.empty()) all += ' ';
                all += lines[i].name;
                while (!all.empty() && all.back() == ' ') all.pop_back();
            }
            return all;
        };
        v.says = e.note;
        CHECK(DetailLines(v)[0].name == e.header);
        CHECK(text() == e.note);
        v.says = e.note + " " + kStillInCoopSave;   // (SayOnPage: the note's lines, a space between)
        CHECK(DetailLines(v)[0].name == e.header);
        CHECK(text() == v.says);   // (all of it: nothing cut with "...")
    }
}

TEST_CASE("pause tab: the details list on the right: the session, why co-op failed, the release") {
    // In no session: the header says so, auto-rejoin, and the release last (its brand left off).
    SessionView idle;
    idle.version = "Squadala! v0.11.6";
    idle.s.auto_rejoin = true;
    std::vector<ListLine> d = DetailLines(idle);
    REQUIRE(d.size() == static_cast<std::size_t>(kListRows));
    CHECK(d[0].name == "Not in a session");
    CHECK(d[0].value.empty());   // (the header: no value box)
    CHECK(d[1].name == "Room name");
    CHECK(d[1].value == "None");
    CHECK(d[2].name == "List my room");
    CHECK(d[2].value == "Off");
    CHECK(d[3].name == "Auto-rejoin");
    CHECK(d[3].value == "On");
    CHECK(d[4].name == "Release");
    CHECK(d[4].value == "v0.11.6");
    CHECK(d[5].name.empty());
    idle.room_name = "kokiri";
    idle.s.list_room = true;
    CHECK(DetailLines(idle)[1].value == "kokiri");
    CHECK(DetailLines(idle)[2].value == "On");
    CHECK(DetailLines(idle)[0].name == "Not in a session");   // (the same on the Session view)
    // fix-refusal-text-in-game-0152: turned away, co-op the launcher started: what helps when joining again does not.
    SessionView away;
    away.s.in_one = true;
    away.turned_away = "wrong protocol version";
    CHECK(DetailLines(away)[1].name.find("Leave, then") != std::string::npos);
    away.turned_next = "Run Update.bat in the older kit.";
    CHECK((DetailLines(away)[1].name + " " + DetailLines(away)[2].name).find("Run Update.bat") != std::string::npos);
    CHECK((DetailLines(away)[1].name + " " + DetailLines(away)[2].name).find("Leave") == std::string::npos);
    // Failed: why as lines of text (no value) on the free lines, the release kept on the last.
    SessionView fv;
    fv.s.failed = true;
    fv.version = "Squadala! v0.11.6";
    fv.why = "no answer from the relay 127.0.0.1:27530: is the address right, and is the relay running? (a relay from "
             "before room names does not answer room names: ask the host for the join code; a relay behind a "
             "firewall needs its UDP port open to the internet, and a relay on this PC needs the port forwarded)";
    d = DetailLines(fv);
    CHECK(d[0].name == "Co-op failed");
    CHECK(d[1].name.rfind("no answer from the relay", 0) == 0);
    // (lines with no value: the hidden value box's room too, row 139)
    std::size_t widest = 0;
    for (int i = 1; i < kListRows; ++i) {
        CHECK(!d[static_cast<std::size_t>(i)].name.empty());
        CHECK(d[static_cast<std::size_t>(i)].value.empty());
        CHECK(d[static_cast<std::size_t>(i)].name.size() <= kListLineChars);
        widest = std::max(widest, d[static_cast<std::size_t>(i)].name.size());
    }
    CHECK(widest > kListNameChars);
    // (it needs every line: the release gives its line up, and the rest is cut)
    CHECK(d[kListRows - 1].name.substr(d[kListRows - 1].name.size() - 3) == "...");
    fv.why = "The port 27015 is in use";   // (a short one: the release on the line after it)
    d = DetailLines(fv);
    CHECK(d[1].name == "The port 27015 is in use");
    CHECK(d[2].name == "Release");
    // Hosting: the room, how many, the join password (hidden until asked, then in fives), who asks.
    SessionView hv;
    hv.s.hosting = hv.s.in_one = hv.s.code = hv.s.has_password = true;
    hv.room = "forest-gang";
    hv.players = 2;
    d = DetailLines(hv);
    CHECK(d[0].name == "Hosting");
    CHECK(d[1].name == "Room");
    CHECK(d[1].value == "forest-gang");
    CHECK(d[2].value == "2");
    CHECK(d[3].name == "Join password");
    CHECK(d[3].value == "Hidden");
    CHECK(d[4].name.empty());   // (nobody asks: the Let in row says so)
    hv.asking = {"Mido"};
    d = DetailLines(hv);
    CHECK(d[4].name == "Asking to join");
    CHECK(d[4].value == "1");
    hv.asking.clear();
    hv.s.password_shown = true;
    hv.host_password = "ABCDEFGHJKLMNPQRSTUV";
    d = DetailLines(hv);
    CHECK(d[3].value == "ABCDE FGHJK");
    CHECK(d[4].name == " ");
    CHECK(d[4].value == "LMNPQ RSTUV");
    CHECK(d[5].name.empty());
    for (const ListLine& l : d) {
        CHECK(l.name.size() <= kListNameChars);
        CHECK(l.value.size() <= kListValueChars);
    }
    // A guest: whose game and how many; a hint as text.
    SessionView gv;
    gv.s.in_one = true;
    gv.host_name = "Saria";
    gv.players = 3;
    gv.why = "Voice chat is off";
    d = DetailLines(gv);
    CHECK(d[0].name == "In a session");
    CHECK(d[1].name == "Host");
    CHECK(d[1].value == "Saria");
    CHECK(d[2].value == "3");
    CHECK(d[3].name == "Voice chat is off");
    CHECK(d[3].value.empty());
}

TEST_CASE("pause tab: the details list: who can reach a host, the router in words of ours, Auto-rejoin's A") {
    // The header's value says who can reach the host (it had none: the game's cursor framed an empty box there).
    SessionView hv;
    hv.s.hosting = hv.s.in_one = hv.s.has_password = true;
    hv.version = "Squadala! v0.11.7";
    hv.players = 1;
    CHECK(DetailLines(hv)[0].value == "Starting...");
    hv.s.invite = hv.s.code = true;
    std::vector<ListLine> d = DetailLines(hv);
    CHECK(d[0].name == "Hosting");
    CHECK(d[0].value == "Online");
    // The router kept its port shut: a line of ours for it and one hint line, the release still on the last.
    hv.problem = HOS_COOP_PROBLEM_UPNP_REFUSED;
    hv.why = "the router did not open the port (UPnP, PCP and NAT-PMP are off on it, or it said no)";
    hv.port = 27510;
    d = DetailLines(hv);
    CHECK(d[1].name == "Room");
    CHECK(d[1].value == "Invite code");
    CHECK(d[1].act == RowAction::kCopyCode);          // (an A copies it)
    CHECK(d[2].name == "Players in");
    CHECK(d[2].act == RowAction::kNone);              // (just us: no list)
    CHECK(d[3].act == RowAction::kChangePassword);    // (a new one on the keyboard)
    CHECK(d[4].name == "Port");
    CHECK(d[4].value == "27510 shut");
    CHECK(d[4].act == RowAction::kChangePort);        // (another port, hosting again on it)
    CHECK(d[5].name == "Forward UDP 27510 to this PC");   // (what to forward by hand)
    CHECK(d[5].value.empty());
    CHECK(d[5].act == RowAction::kNone);
    CHECK(d[6].name == "Release");
    for (const ListLine& l : d) {
        CHECK(l.name.find("UPnP") == std::string::npos);
        CHECK(l.name.size() <= kListNameChars);
        CHECK(l.value.size() <= kListValueChars);
    }
    // UPnP error 718: the router forwards the port to another device already: shut, and said so (not "forward it").
    hv.problem = HOS_COOP_PROBLEM_UPNP_PORT_TAKEN;
    hv.why = "the router did not open the port: it already forwards it to another device (or to an old address of "
             "this PC)";
    d = DetailLines(hv);
    CHECK(d[4].value == "27510 shut");
    CHECK(d[4].act == RowAction::kChangePort);        // (another port is one fix)
    CHECK(d[5].name == "UDP 27510 forwarded elsewhere");
    CHECK(d[6].name == "Release");
    hv.port = 65535;
    for (const ListLine& l : DetailLines(hv)) {
        CHECK(l.name.size() <= kListNameChars);
        CHECK(l.value.size() <= kListValueChars);
    }
    hv.port = 0;
    CHECK(DetailLines(hv)[5].name == "Port forwarded elsewhere");
    hv.port = 27510;
    hv.problem = HOS_COOP_PROBLEM_UPNP_REFUSED;
    // No invite code and no room: this network only.
    SessionView lan;
    lan.s.hosting = lan.s.in_one = true;
    lan.problem = HOS_COOP_PROBLEM_NO_INVITE_CODE;
    lan.why = "no invite code: STUN did not answer";
    d = DetailLines(lan);
    CHECK(d[0].value == "This network");
    CHECK(d[1].value == "Coming...");
    // The port open: said so, no hint.
    SessionView open;
    open.s.hosting = open.s.in_one = open.s.invite = true;
    open.port_open = true;
    d = DetailLines(open);
    CHECK(d[0].value == "Online");
    CHECK(d[4].name == "Port");
    CHECK(d[4].value == "open");   // (no port known here)
    // Another hint keeps its words, with a capital letter.
    open.why = "voice chat is off";
    CHECK(DetailLines(open)[5].name == "Voice chat is off");
    // Not in a session: the Room name line types it, List my room and Auto-rejoin are switches (an A on them), the
    // others nothing.
    SessionView idle;
    idle.version = "Squadala! v0.11.7";
    d = DetailLines(idle);
    CHECK(d[1].act == RowAction::kTypeRoomName);
    CHECK(d[2].act == RowAction::kListRoom);
    CHECK(d[3].name == "Auto-rejoin");
    CHECK(d[3].act == RowAction::kAutoRejoin);
    CHECK(d[0].act == RowAction::kNone);
    CHECK(d[4].act == RowAction::kNone);
}

TEST_CASE("pause tab: a room name typed with a pad: Up and Down cycle a letter, Left and Right move, Y deletes") {
    TextField f(TextField::Kind::kRoom);
    CHECK(f.Shown(false, 40) == "");
    CHECK(f.Shown(true, 40) == "[ ]");
    f.Cycle(+1);                       // (after the last: a new letter, the first)
    CHECK(f.text() == "a");
    f.Cycle(+1);
    f.Cycle(+1);
    CHECK(f.text() == "c");
    f.Cycle(-1);
    CHECK(f.text() == "b");
    f.Move(+1);                        // (one past the end: the next letter)
    f.Cycle(-1);                       // (a new one from the end of the letters: _)
    CHECK(f.text() == "b_");
    CHECK(f.Shown(true, 40) == "b[_]");
    f.Move(-1);
    CHECK(f.Shown(true, 40) == "[b]_");
    f.Delete();
    CHECK(f.text() == "_");
    CHECK_FALSE(f.Ready());            // (3 letters at least)
    f.Clear();
    for (const char c : std::string("Forest-Gang")) CHECK(f.Type(static_cast<unsigned char>(c)));
    CHECK(f.text() == "forest-gang");  // (any case: the relay's)
    CHECK(f.Ready());
    CHECK_FALSE(f.Type(' '));
    CHECK_FALSE(f.Type('!'));
    CHECK_FALSE(f.Type(0xe9));         // (no accents: not a room's letter)
    f.Backspace();
    CHECK(f.text() == "forest-gan");
}

TEST_CASE("pause tab: a room name stops at 24, a password at 128, and the cursor stays on the last letter then") {
    TextField room(TextField::Kind::kRoom);
    for (int i = 0; i < 30; ++i) room.Type('a');
    CHECK(room.text().size() == 24);
    room.Move(+1);
    CHECK(room.cursor() == 23);        // (full: no place after the last)
    room.Cycle(+1);
    CHECK(room.text().back() == 'b');
    TextField pw(TextField::Kind::kPassword);
    for (int i = 0; i < 200; ++i) pw.Type('x');
    CHECK(pw.text().size() == 128);
    CHECK(pw.Ready());                 // (a password may be anything, none included)
    TextField code(TextField::Kind::kPassword);
    code.Cycle(+1);
    CHECK(code.text() == "A");         // (a host's own password's letters first: the pad reaches them soonest)
    code.Cycle(-1);
    CHECK(code.text() == "_");
}

TEST_CASE("pause tab: a password shows as stars but for the letter typed into, and a long text keeps the cursor in view") {
    TextField pw(TextField::Kind::kPassword);
    for (const char c : std::string("Hunter2!")) pw.Type(static_cast<unsigned char>(c));
    CHECK(pw.text() == "Hunter2!");    // (capitals and punctuation kept)
    CHECK(pw.Shown(false, 40) == "********");
    pw.Move(-1);
    CHECK(pw.Shown(true, 40) == "*******[!]");
    TextField room(TextField::Kind::kRoom);
    for (int i = 0; i < 24; ++i) room.Type(static_cast<char>('a' + i % 26));
    const std::string shown = room.Shown(true, 12);
    CHECK(shown.size() == 12);
    CHECK(shown.find('[') != std::string::npos);   // (the cursor's letter in view)
    // A long password with '[' in it: the view follows the cursor, wherever the brackets fall.
    TextField brackets(TextField::Kind::kPassword);
    for (int i = 0; i < 30; ++i) brackets.Type(i % 3 == 0 ? '[' : 'x');
    for (int i = 0; i < 26; ++i) brackets.Move(-1);   // (the cursor on the fifth letter, an 'x')
    CHECK(brackets.Shown(true, 12).find("[x]") != std::string::npos);
    while (brackets.cursor() < brackets.text().size()) brackets.Move(+1);
    CHECK(brackets.Shown(true, 12).find("[ ]") != std::string::npos);   // (at the end: the empty place in view)
}

TEST_CASE("pause tab: typing with the pad: letter rows, A types, Y deletes, X capitals, + OK, B Cancel (design-menu-ux G4)") {
    Page p = MinusPageOn(990);   // (a field of the - page's view)
    const auto MinusUp = [](Page& q, std::uint64_t at) { q.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), at); };
    p.OnPad(0, 1016);
    REQUIRE(p.MinusTab() == 0);
    p.StartTyping(0);
    CHECK(p.Typing() == 0);
    CHECK(p.TypingKey() == 1);                  // (the first letter row, the q row under the number row: QWERTY)
    CHECK(p.TypingLetter() == 'q');
    CHECK_FALSE(p.TypingCaps());
    CHECK(p.OnPad(kPadA, 1032) == 0);           // (the A that opened it, coming again: a click taps A just after)
    CHECK(p.Field(0).text().empty());
    p.OnPad(0, 1048);
    CHECK(p.OnPad(kPadA, 1432) == 0);           // (A: the letter picked in, a room name's q)
    CHECK(p.Field(0).text() == "q");
    CHECK(p.OnPad(0, 1448) == 0);
    CHECK(p.OnPad(kPadRight, 1464) == 0);       // (Right: the next letter in the row; none reaches System)
    CHECK(p.TypingLetter() == 'w');
    CHECK(p.OnPad(kPadRight | kPadA, 1480) == 0);
    CHECK(p.Field(0).text() == "qw");
    p.OnPad(0, 1485);
    p.OnPad(kPadLeft, 1486);                    // (Left: back, round the row's letters)
    p.OnPad(0, 1487);
    p.OnPad(kPadLeft, 1488);
    CHECK(p.TypingLetter() == 'p');             // (before q: the row's last, q w e r t y u i o p)
    p.OnPad(0, 1489);
    p.OnPad(kPadDown, 1490);                    // (Down: the next row, the letter's place kept, the row's last when shorter)
    CHECK(p.TypingKey() == 2);
    CHECK(p.TypingLetter() == 'l');
    p.OnPad(0, 1491);
    p.OnPad(kPadDown, 1492);
    CHECK(p.TypingKey() == 3);
    CHECK(p.TypingLetter() == ':');             // (z x c v b n m . : - _: a room name's signs after m)
    CHECK(p.TypingRows().rows.size() == 4u);
    p.OnPad(0, 1493);
    p.OnPad(kPadDown, 1494);                    // (a fresh Down on the last row: round to the first, 1..0)
    CHECK(p.TypingKey() == 0);
    CHECK(p.TypingLetter() == '9');
    // Held: again and again after a moment (the screens updating meanwhile, as in a game).
    p.OnPad(0, 1499);
    MinusUp(p, 1500);
    p.OnPad(kPadDown, 1500);
    CHECK(p.TypingKey() == 1);
    MinusUp(p, 1650);
    p.OnPad(kPadDown, 1650);
    MinusUp(p, 1800);
    p.OnPad(kPadDown, 1800);
    MinusUp(p, 1950);
    p.OnPad(kPadDown, 1950);   // (held over 400 ms: a step)
    CHECK(p.TypingKey() == 2);
    CHECK(p.OnPad(0, 2060) == 0);
    CHECK(p.OnPad(kPadY, 2070) == 0);            // (Y: a letter off)
    CHECK(p.Field(0).text() == "q");
    p.OnPad(0, 2071);
    p.OnPad(kPadX, 2072);                        // (X: a room name takes no capitals, nothing)
    CHECK_FALSE(p.TypingCaps());
    p.OnPad(0, 2073);
    p.OnPad(kPadA, 2074);                        // (a s d f g h j k [l])
    CHECK(p.Field(0).text() == "ql");
    p.OnPad(0, 2075);
    p.PressKey(0);                               // (the mouse's click on the 1..0 row: its letter in)
    CHECK(p.TypingKey() == 0);
    CHECK(p.Field(0).text() == "ql9");
    p.PressKey(9);                               // (no such row: nothing)
    CHECK(p.Field(0).text() == "ql9");
    CHECK(p.Typing() == 0);
    p.OnPad(0, 2080);
    p.OnPad(kPadPlus, 2090);                     // (+: OK)
    CHECK(p.Typing() == -1);
    CHECK(p.TakeTyped() == 0);
    CHECK(p.TakeTyped() == -1);                  // (once)
    CHECK(p.MinusTab() == 0);
    CHECK(p.TypingRows().rows.empty());
    p.OnPad(0, 2100);
    // B is Cancel: the field as it was.
    p.StartTyping(2);
    p.PressKey(1);
    CHECK(p.Field(2).text() == "Q");
    p.OnPad(kPadB, 2110);
    CHECK(p.Typing() == -1);
    CHECK(p.TakeTyped() == -1);
    CHECK(p.Field(2).text().empty());
    p.OnPad(0, 2120);
    // A password starts in capitals (a host's codes are), X switches them.
    p.StartTyping(2);
    CHECK(p.TypingCaps());
    CHECK(p.TypingLetter() == 'Q');
    p.OnPad(kPadX, 2130);
    CHECK_FALSE(p.TypingCaps());
    CHECK(p.TypingLetter() == 'q');
    p.OnPad(0, 2140);
    p.PressKey(2);
    p.OnPad(kPadX, 2150);
    p.PressKey(2);
    p.OnPad(0, 2160);
    p.OnPad(kPadPlus, 2170);
    CHECK(p.Typing() == -1);
    CHECK(p.TakeTyped() == 2);
    CHECK(p.Field(2).text() == "aA");
    p.PressKey(0);                               // (not typing: nothing)
    CHECK(p.Field(2).text() == "aA");
    // The PC keyboard: its characters and keys while typing, none otherwise; Esc puts the field back.
    CHECK_FALSE(p.Char('x'));
    p.StartTyping(1);
    CHECK(p.Char('P'));
    CHECK(p.Char(' '));                          // (taken, but not a password's letter)
    CHECK(p.Key(0x25, false));                   // (Left)
    CHECK(p.Char('a'));
    CHECK(p.Field(1).text() == "aP");
    CHECK(p.Key(0x28, false));                   // (Down: the letter row picked)
    CHECK(p.TypingKey() == 2);
    CHECK(p.Key(0x26, false));                   // (Up)
    CHECK(p.TypingKey() == 1);
    CHECK(p.Key(0x0d, false));                   // (Enter: OK)
    CHECK(p.Typing() == -1);
    CHECK(p.TakeTyped() == 1);
    CHECK_FALSE(p.Key(0x0d, false));
    p.StartTyping(1);
    CHECK(p.Char('z'));
    CHECK(p.Key(0x1b, false));                   // (Esc: Cancel)
    CHECK(p.Field(1).text() == "aP");
}

TEST_CASE("pause tab: the typing list: the field on the header, then the letter rows, the picked letter in brackets") {
    TextField pw(TextField::Kind::kPassword);
    for (const char c : std::string("Hunter2")) pw.Type(static_cast<unsigned char>(c));
    const CoopMenuNav::KeyRows k = CoopMenuNav::MakeKeyRows(pw.Letters());
    const std::vector<ListLine> l = TypingLines(2, pw, k, 1, 2, true);
    REQUIRE(l.size() == static_cast<std::size_t>(kListRows));
    CHECK(l[0].name == "New join password");
    CHECK(l[0].value == pw.Shown(true, kListValueChars));
    CHECK(l[0].value.find("Hunter") == std::string::npos);   // (a password: stars)
    CHECK(l[0].value.find('*') != std::string::npos);
    CHECK_FALSE(l[0].arrows);
    REQUIRE(k.rows.size() == 5u);
    CHECK(l[1].name == "1 2 3 4 5 6 7 8 9 0");   // (QWERTY: the number row, then the letter rows)
    CHECK(l[2].name == "Q W [E] R T Y U I O P");
    CHECK(l[3].name == "A S D F G H J K L");
    CHECK(l[4].name == "Z X C V B N M ! # $ %");
    CHECK(l[5].name == "& * + - . = ? @ _");
    CHECK(l[6].name.empty());                    // (no sixth row: a password's keys fit five)
    CHECK_FALSE(l[6].own_name);
    for (int i = 1; i <= static_cast<int>(k.rows.size()); ++i) {
        const ListLine& r = l[static_cast<std::size_t>(i)];
        CHECK(r.own_name);
        CHECK_FALSE(r.arrows);
        CHECK(r.value.empty());
        CHECK(r.name.size() <= kRowChars);
    }
    const std::vector<ListLine> small = KeyLines(k, 0, 0, false);
    CHECK(small[0].name.empty());                // (co-op's menu puts its row there)
    CHECK(small[1].name == "[1] 2 3 4 5 6 7 8 9 0");
    CHECK(std::string(TypingTitle(0)) == "Room name");
    CHECK(std::string(TypingTitle(1)) == "Join password");
}

TEST_CASE("pause tab: pad typing reaches every letter of each field kind, and only letters the field takes (G4)") {
    const auto reach = [](const CoopMenuNav::KeyRows& k, const std::string& letters, const TextField* f) {
        CHECK(k.rows.size() <= static_cast<std::size_t>(kListRows - 1));   // (under the field's own row)
        CHECK(k.rows.size() <= static_cast<std::size_t>(CoopMenuNav::kKeyRowsMost));
        std::string reached;
        for (int r = 0; r < static_cast<int>(k.rows.size()); ++r) {
            for (std::size_t c = 0; c < k.rows[static_cast<std::size_t>(r)].size(); ++c) {
                for (const bool caps : {false, true}) {
                    const char ch = CoopMenuNav::KeyAt(k, r, c, caps);
                    if (f != nullptr) CHECK_MESSAGE(f->Allowed(ch), "not the field's: " << ch);
                    reached.push_back(ch);
                    CHECK(CoopMenuNav::KeyRowText(k, r, static_cast<int>(c), caps).size() <= kRowChars);
                }
            }
        }
        for (const char ch : letters) CHECK_MESSAGE(reached.find(ch) != std::string::npos, "not reached: '" << ch << "'");
    };
    for (const TextField::Kind kind :
         {TextField::Kind::kRoom, TextField::Kind::kPassword, TextField::Kind::kPort, TextField::Kind::kAddress}) {
        const TextField f(kind);
        reach(CoopMenuNav::MakeKeyRows(f.Letters()), f.Letters(), &f);
    }
    CHECK(CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kPort).Letters()).rows.size() == 1u);   // (1..0 only)
    CHECK(CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kPort).Letters()).rows[0] == "1234567890");
    CHECK(CoopMenuNav::KeyRowsHome(CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kPort).Letters())) == 0);
    // QWERTY rows per field kind: the number row, the three letter rows, the signs after m while the row fits.
    const CoopMenuNav::KeyRows room = CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kRoom).Letters());
    CHECK(room.rows == std::vector<std::string>{"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm.:-_"});
    CHECK(CoopMenuNav::KeyRowsHome(room) == 1);
    const CoopMenuNav::KeyRows address = CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kAddress).Letters());
    CHECK(address.rows == std::vector<std::string>{"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm.-:"});
    const CoopMenuNav::KeyRows pass = CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kPassword).Letters());
    CHECK(pass.rows == std::vector<std::string>{"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm!#$%", "&*+-.=?@_"});
    CHECK_FALSE(CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kRoom).Letters()).caps);
    CHECK(CoopMenuNav::MakeKeyRows(TextField(TextField::Kind::kPassword).Letters()).caps);
    // Co-op's menu's own rows (a name, the relay): every letter it offers, the space on its own row.
    const CoopMenuNav::KeyRows menu = CoopMenuNav::MakeKeyRows(kMenuTypingLetters);
    reach(menu, std::string(kMenuTypingLetters), nullptr);
    CHECK(menu.caps);
    CHECK(CoopMenuNav::KeyRowText(menu, static_cast<int>(menu.rows.size()) - 1, 0, false) == "[Space]");
    CHECK(menu.rows == std::vector<std::string>{"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm-_.:", " "});
    CHECK(CoopMenuNav::KeyRowsHome(menu) == 1);
}

TEST_CASE("pause tab: the focused row is the System button's number under it, by its name") {
    CHECK(RowOfButton("Pa_Button_00") == 0);
    CHECK(RowOfButton("Pa_Button_04") == 4);
    CHECK(RowOfButton("Pa_Button_05") == 5);    // (System's Longshot Settings button, and Longshot Settings' sixth row)
    CHECK(RowOfButton("Pa_Button_06") == -1);
    CHECK(RowOfButton("Pa_Button_0") == -1);
    CHECK(RowOfButton("Pa_Button_010") == -1);
    CHECK(RowOfButton("N_SlideList_00") == -1);
    CHECK(RowOfButton("") == -1);
}

TEST_CASE("pause tab: the kit's release shows on the page's details, solo and in a session (0.11.6)") {
    SessionView solo;
    solo.version = "Squadala! v0.11.6";
    CHECK(RowTexts(solo)[kRowSettings] == "Co-op settings");
    const auto last = [](const std::vector<ListLine>& d) {
        for (auto it = d.rbegin(); it != d.rend(); ++it) {
            if (!it->name.empty()) return *it;
        }
        return ListLine{};
    };
    CHECK(last(DetailLines(solo)).name == "Release");
    CHECK(last(DetailLines(solo)).value == "v0.11.6");
    SessionView guest = solo;
    guest.s.in_one = true;
    guest.players = 2;
    CHECK(last(DetailLines(guest)).value == "v0.11.6");
    SessionView dev;                                  // a developer's build (no kit): no release line
    for (const ListLine& l : DetailLines(dev)) CHECK(l.name != "Release");
}

TEST_CASE("pause tab: a stall of the whole game keeps System's button usable, screens that stop while the pad goes on do not") {
    Page p = LongshotPage();
    std::uint64_t now = 1000;
    OnSystem(p, now);
    p.OnPad(0, now);
    // 40 s with no pad call and no screen update (a run froze the game that long): the button still opens Longshot's menu.
    now += 40000;
    p.OnPad(0, now);
    CHECK(Open(p, now + 16) == 0);
    CHECK(p.TakeOpenLongshotMenu());
    p.OnPad(0, now + 32);
    // The screens stop while the pad's calls go on: stale, the A kept from the game, nothing opened.
    std::uint64_t t = now + 48;
    for (; t < now + 48 + 400; t += 16) p.OnPad(0, t);
    CHECK(Open(p, t) == 0);
    CHECK_FALSE(p.TakeOpenLongshotMenu());
}

TEST_CASE("pause tab: after a stall, the first call may be a screen's update: the strip's or the pages' first") {
    for (int first = 0; first < 2; ++first) {
        INFO("first after the stall: " << (first == 0 ? "the strip" : "the pages"));
        Page p = LongshotPage();
        std::uint64_t now = 1000;
        OnSystem(p, now);
        p.OnPad(0, now);
        now += 40000;   // (40 s with no call at all)
        // (the other screen's last update is as old as the stall: still fresh, the button opens Longshot's menu)
        if (first == 0) {
            p.OnScreen(Strip(0x9000, 5, kSystemPage), now);
        } else {
            p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now);
        }
        CHECK(Open(p, now) == 0);
        CHECK(p.TakeOpenLongshotMenu());
        p.OnPad(0, now + 1);
        OnSystem(p, now + 2);
        // (and screens that stop while the other calls go on are still stale)
        std::uint64_t t = now + 16;
        for (; t < now + 16 + 400; t += 16) p.OnPad(0, t);   // (the pad's calls go on: the game runs)
        CHECK(Open(p, t) == 0);
        CHECK_FALSE(p.TakeOpenLongshotMenu());
    }
}

TEST_CASE("pause tab: the mouse: a client pixel in the layout's units") {
    auto [x, y] = LayoutPoint(800, 450, 1600, 900);   // (the centre)
    CHECK(x == doctest::Approx(0));
    CHECK(y == doctest::Approx(0));
    std::tie(x, y) = LayoutPoint(0, 0, 1600, 900);   // (the top left: 3840 x 2160 fit, y up)
    CHECK(x == doctest::Approx(-1920));
    std::tie(x, y) = LayoutPoint(0, 0, 1920, 1200);   // (a taller window: bars above and below, the width fits)
    CHECK(x == doctest::Approx(-1920));
    CHECK(y == doctest::Approx(1200));
}

TEST_CASE("pause tab: the slide follows the game's measured curve") {
    CHECK(SlideProgress(0) == doctest::Approx(0.0f));
    CHECK(SlideProgress(17) == doctest::Approx(0.18f).epsilon(0.02));
    CHECK(SlideProgress(67) == doctest::Approx(0.51f).epsilon(0.02));   // (half by about 65 ms)
    CHECK(SlideProgress(250) > 0.92f);   // (92% by 250 ms)
    CHECK(SlideProgress(kSlideMs) == doctest::Approx(1.0f));
    CHECK(SlideProgress(5000) == 1.0f);
    for (std::uint64_t t = 0; t < kSlideMs; t += 5) CHECK(SlideProgress(t + 5) >= SlideProgress(t));   // (never back)
}

TEST_CASE("pause tab (tabs-overhaul-01110): the - menu's tabs slide like the game's pages, the Map with them") {
    // R on Map: ours in from the right as the Map's content goes out to the left; at the end ours in place.
    auto o = MinusSlideAt(-1, 0, 0.0f);
    CHECK(o.page == doctest::Approx(kPageWidth));
    CHECK(o.map == doctest::Approx(0.0f));
    o = MinusSlideAt(-1, 0, 1.0f);
    CHECK(o.page == doctest::Approx(0.0f));
    CHECK(o.map == doctest::Approx(-kPageWidth));
    // L on our first: back the other way.
    o = MinusSlideAt(0, -1, 0.0f);
    CHECK(o.page == doctest::Approx(0.0f));
    CHECK(o.map == doctest::Approx(-kPageWidth));
    o = MinusSlideAt(0, -1, 1.0f);
    CHECK(o.page == doctest::Approx(kPageWidth));
    CHECK(o.map == doctest::Approx(0.0f));
    // Between ours: the next one from its side (R from the right, L from the left), the Map kept off the screen.
    o = MinusSlideAt(0, 1, 0.0f);
    CHECK(o.page == doctest::Approx(kPageWidth));
    CHECK(o.map == doctest::Approx(-kPageWidth));
    o = MinusSlideAt(2, 1, 0.0f);
    CHECK(o.page == doctest::Approx(-kPageWidth));
    o = MinusSlideAt(2, 1, 1.0f);
    CHECK(o.page == doctest::Approx(0.0f));
    // Midway (the game's curve) somewhere between; none for no change.
    o = MinusSlideAt(-1, 0, SlideProgress(67));
    CHECK(o.page > 0.0f);
    CHECK(o.page < kPageWidth);
    CHECK(o.page + -o.map == doctest::Approx(kPageWidth));   // (the two a page apart all the way)
    o = MinusSlideAt(1, 1, 0.3f);
    CHECK(o.page == 0.0f);
    CHECK(o.map == 0.0f);
    o = MinusSlideAt(-1, -1, 0.3f);
    CHECK(o.page == 0.0f);
}

TEST_CASE("pause tab (tabs-overhaul-01110): each - tab of ours keeps its cursor's row") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(kPadR, now + 10), p.OnPad(0, now + 12);
    REQUIRE(p.MinusTab() == 0);
    p.SetMinusRows(0b1111);
    p.OnPad(kPadDown, now + 14), p.OnPad(0, now + 16);
    p.OnPad(kPadDown, now + 18), p.OnPad(0, now + 20);
    CHECK(p.MinusRow() == 2);
    // Lobby: its own first row; down once.
    p.OnPad(kPadR, now + 22), p.OnPad(0, now + 24);
    REQUIRE(p.MinusTab() == 1);
    p.SetMinusRows(0b111);
    CHECK(p.MinusRow() == 0);
    p.OnPad(kPadDown, now + 26), p.OnPad(0, now + 28);
    CHECK(p.MinusRow() == 1);
    // Back to Multiplayer: its first button (design-menu-ux 3.2, G3a: the tree opens on button 1 and remembers nothing
    // else); then Lobby: its row 1, as before.
    p.OnPad(kPadL, now + 30), p.OnPad(0, now + 32);
    REQUIRE(p.MinusTab() == 0);
    p.SetMinusRows(0b1111);
    CHECK(p.MinusRow() == 0);
    p.OnPad(kPadR, now + 34), p.OnPad(0, now + 36);
    p.SetMinusRows(0b111);
    CHECK(p.MinusRow() == 1);
    // A row gone since (fewer rows now): the next shown one, as before.
    p.OnPad(kPadL, now + 38), p.OnPad(0, now + 40);
    p.SetMinusRows(0b0011);
    CHECK(p.MinusRow() == 0);
}

TEST_CASE("pause tab (tabs-overhaul-01110): ZL and ZR on our page step the list's page, never the game's") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(kPadR, now + 10), p.OnPad(0, now + 12);
    p.OnPad(kPadR, now + 14), p.OnPad(0, now + 16);
    REQUIRE(p.MinusTab() == 1);   // (Lobby)
    p.TakeStripSound();
    CHECK((p.OnPad(kPadZR, now + 18) & kPadZR) == 0);
    CHECK(p.TakeMinusPageStep() == 1);
    CHECK(p.TakeMinusPageStep() == 0);
    CHECK(p.TakeStripSound() == nullptr);   // (a list of one page: kept from the game, but no click: review-01110-c)
    p.SetMinusPageable(true);
    p.OnPad(0, now + 19);
    CHECK((p.OnPad(kPadZR, now + 19) & kPadZR) == 0);
    CHECK(p.TakeMinusPageStep() == 1);
    CHECK(std::string(p.TakeStripSound()) == "button_on");
    p.OnPad(0, now + 20);
    CHECK((p.OnPad(kPadZL, now + 22) & kPadZL) == 0);
    CHECK(p.TakeMinusPageStep() == -1);
    p.OnPad(0, now + 24);
    CHECK(p.MinusTab() == 1);   // (the tab stays)
}

TEST_CASE("pause tab (review-01110-c): ZR on Mods is kept from the game (Map.module's own ZL / ZR) with no click") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    for (int i = 0; i < 3; ++i) p.OnPad(kPadR, now + 10 + 4 * i), p.OnPad(0, now + 12 + 4 * i);
    REQUIRE(p.MinusTab() == 2);   // (Mods)
    p.TakeStripSound();
    CHECK((p.OnPad(kPadZR, now + 30) & kPadZR) == 0);
    CHECK(p.TakeStripSound() == nullptr);
    p.OnPad(0, now + 32);
    CHECK((p.OnPad(kPadZL, now + 34) & kPadZL) == 0);   // (else Map.module's ZL: Threads of Time under our tab)
    CHECK(p.TakeStripSound() == nullptr);
    CHECK(p.MinusTab() == 2);
}

TEST_CASE("pause tab: Longshot Settings opens Longshot's own menu, never our copy of its rows (player report 261)") {
    Page p = UsablePage();
    p.SetLongshotMenu(true);
    p.SetSettingsUsable(true);
    std::uint64_t now = 1000;
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now);
    p.OnScreen(Strip(0x9000, 5, kSystemPage), now);
    p.OnPad(0, now);
    // A on another of System's buttons is the game's.
    p.SetSystemButton(-1);
    CHECK(p.OnPad(kPadA, now + 16) == kPadA);
    CHECK_FALSE(p.TakeOpenLongshotMenu());
    p.OnPad(0, now + 32);
    // A on the Longshot Settings button: Longshot's own menu (once), the game's A kept from the button, no page of ours.
    p.SetSystemButton(1);
    CHECK(p.OnPad(kPadA, now + 48) == 0);
    CHECK(p.TakeOpenLongshotMenu());
    CHECK_FALSE(p.TakeOpenLongshotMenu());
    // System's pages stay the game's: nothing set, System's tab lit.
    CHECK_FALSE(p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now + 64).any());
    CHECK_FALSE(p.OnScreen(Strip(0x9000, 5, kSystemPage), now + 80).any());
    // Held, the A opens it no second time; let go and pressed again, it does.
    CHECK(p.OnPad(kPadA, now + 96) == 0);
    CHECK_FALSE(p.TakeOpenLongshotMenu());
    p.OnPad(0, now + 112);
    CHECK(p.OnPad(kPadA, now + 128) == 0);
    CHECK(p.TakeOpenLongshotMenu());
}

TEST_CASE("pause tab: Longshot Settings where its menu cannot be opened shows nothing of ours (player report 261)") {
    Page p = UsablePage();
    p.SetLongshotMenu(false);
    p.SetSettingsUsable(true);   // (the module never offers it then; even so, no copy of its rows)
    std::uint64_t now = 1000;
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now);
    p.OnScreen(Strip(0x9000, 5, kSystemPage), now);
    p.OnPad(0, now);
    p.SetSystemButton(1);
    CHECK(p.OnPad(kPadA, now + 16) == 0);   // (kept from the game: it does not know the button)
    CHECK_FALSE(p.TakeOpenLongshotMenu());
    CHECK(p.TakeRefusedA());
}

TEST_CASE("pause tab: without Longshot Settings (an older pack, or no settings from Longshot), A on its place is the game's") {
    Page p = UsablePage();
    std::uint64_t now = 1000;
    p.OnScreen(Pages(0xa000, kSystemPage, kSystemPage), now);
    p.OnScreen(Strip(0x9000, 5, kSystemPage), now);
    p.OnPad(0, now);
    p.SetSystemButton(1);
    CHECK(p.OnPad(kPadA, now + 16) == 0);
    CHECK_FALSE(p.TakeOpenLongshotMenu());
    p.SetSystemButton(-1);
    // Another of System's buttons: the game's A.
    p.OnPad(0, now + 32);
    CHECK(p.OnPad(kPadA, now + 48) == kPadA);
}

TEST_CASE("pause tab: the port and relay fields take what each can hold") {
    TextField port(TextField::Kind::kPort);
    for (char c : std::string("27a5.10")) port.Type(static_cast<unsigned char>(c));
    CHECK(port.text() == "27510");   // (digits only)
    CHECK(port.PortValue() == 27510);
    port.Type('9');                  // (five digits at most)
    CHECK(port.text() == "27510");
    port.Set("70000");
    CHECK(port.PortValue() == 0);    // (past 65535: no port)
    port.Set("");
    CHECK(port.PortValue() == 0);
    TextField relay(TextField::Kind::kAddress);
    for (char c : std::string("Relay.Example.org:27530 x")) relay.Type(static_cast<unsigned char>(c));
    CHECK(relay.text() == "relay.example.org:27530x");   // (lower case, no spaces)
    CHECK(relay.Shown(false, 40) == "relay.example.org:27530x");   // (shown as it is, not as a password)
}

TEST_CASE("census (the - menu research): screens first seen, state changes, gone, and the menu's categories") {
    CoopPauseTab::Census c;
    CoopPauseTab::Census::Menu plus{4, 1, 0};
    auto lines = c.Seen(0x4bebaa8, 1, plus, 0);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "census: menu plus=4 minus=1 minus_on=0");
    CHECK(lines[1] == "census: screen 0x4bebaa8 seen, state 1");
    CHECK(c.Seen(0x4bebaa8, 1, plus, 16).empty());              // the same again: nothing
    CHECK(c.Seen(0x4be8aa0, 1, plus, 20) == std::vector<std::string>{"census: screen 0x4be8aa0 seen, state 1"});
    CHECK(c.Seen(0x4bebaa8, 2, plus, 30) == std::vector<std::string>{"census: screen 0x4bebaa8 state 1 -> 2"});
    CoopPauseTab::Census::Menu minus{4, 2, 1};
    CHECK(c.Seen(0x4be8aa0, 1, minus, 40) == std::vector<std::string>{"census: menu plus=4 minus=2 minus_on=1"});
    // The pages screen stops updating (the - menu): said gone once, at the next update after kCensusGoneMs.
    lines = c.Seen(0x4be8aa0, 1, minus, 40 + CoopPauseTab::Census::kCensusGoneMs);
    CHECK(lines == std::vector<std::string>{"census: screen 0x4bebaa8 gone"});
    CHECK(c.Seen(0x4be8aa0, 1, minus, 50 + CoopPauseTab::Census::kCensusGoneMs).empty());
    CHECK(c.Seen(0x4bebaa8, 1, minus, 60 + CoopPauseTab::Census::kCensusGoneMs) ==
          std::vector<std::string>{"census: screen 0x4bebaa8 seen, state 1"});   // back: seen anew
}

TEST_CASE("the - strip counts slot 3 only with Character Select's code in the game, so no empty slot before ours") {
  CHECK(GameTabsShown(false, false) == 3);   // the game's own - menu: slot 3 hidden
  CHECK(GameTabsShown(true, false) == 3);    // Character Select's header without his code (0.11.9 kit): no gap
  CHECK(GameTabsShown(true, true) == 4);     // his code built in: his Characters tab and the game's three
  CHECK(GameTabsShown(false, true) == 3);    // his code, but no fourth tab shown
  // His header with only another mod's code (or his patch refused as for another version): still no gap
  // (review-0119-b: the slot follows his code, not any mod's)
  CHECK(GameTabsShown(true, SnailCodeBuiltIn("Other mod\tE0.ips\t1\tcode\t\n")) == 3);
  CHECK(GameTabsShown(true, SnailCodeBuiltIn("OoT Character Select\tE0.ips\t1\tunsupported\tanother version\n")) == 3);
  CHECK(GameTabsShown(true, SnailCodeBuiltIn("Other mod\tx.ips\t1\tcode\t\nOoT Character Select\tE0.ips\t2\tcode\t\n")) ==
        4);
}

TEST_CASE("exefs_patches.txt: a code patch the game was built with") {
  const char* header = "# The mods' ExeFS patch files this game was built with (nx2/exefs_patches.py): mod, file, ...\n";
  CHECK_FALSE(ModCodeBuiltIn(""));
  CHECK_FALSE(ModCodeBuiltIn(header));
  CHECK(ModCodeBuiltIn(std::string(header) + "OoT Character Select\tE0F3CCFA.ips\t64a49145\tcode\t\n"));
  CHECK(ModCodeBuiltIn(std::string(header) + "OoT Character Select\tE0F3CCFA.ips\t64a49145\tcode\t\r\n"));
  CHECK(ModCodeBuiltIn("OoT Character Select\tE0F3CCFA.ips\t64a49145\tcode"));   // (no note, no line end)
  CHECK_FALSE(ModCodeBuiltIn(std::string(header) + "Some mod\tx.pchtxt\t0000\tunsupported\tanother version\n"));
  CHECK_FALSE(ModCodeBuiltIn("Some mod\tx.pchtxt\t0000\tdata\t\n"));
  CHECK_FALSE(ModCodeBuiltIn("broken line without fields\ncode\n"));
  CHECK(ModCodeBuiltIn("Other\ty.ips\t1\tunsupported\t\nOoT Character Select\tE0.ips\t2\tcode\tnote\n"));
  // Character Select's own code (the home of Link's look): his name in any case, a code line only
  CHECK(SnailCodeBuiltIn("# list\nOoT Character Select\tE0F3CCFA.ips\t64a49145\tcode\t\n"));
  CHECK(SnailCodeBuiltIn("mods/oot character select v3\tE0.ips\t1\tcode\t\r\n"));
  CHECK_FALSE(SnailCodeBuiltIn("Other mod\tE0.ips\t1\tcode\t\n"));
  CHECK_FALSE(SnailCodeBuiltIn("OoT Character Select\tE0.ips\t1\tunsupported\tanother version\n"));
  CHECK_FALSE(SnailCodeBuiltIn(""));
  // A Characters tab's code: his, or co-op's own in the puppet pack (charsel-native-0119); not his name alone
  constexpr const char* ours = "contents/0400486024DEC000/coop-puppet\tE0F3CCFA.ips\t5a5a5a5a\tcode\t\n";
  CHECK(CharselCodeBuiltIn(ours));
  CHECK_FALSE(SnailCodeBuiltIn(ours));
  CHECK(CharselCodeBuiltIn("contents/0400486024dec000/Coop-Puppet\tE0.ips\t1\tcode\t\r\n"));
  CHECK(CharselCodeBuiltIn("OoT Character Select\tE0.ips\t1\tcode\t\n"));
  CHECK_FALSE(CharselCodeBuiltIn("contents/0400486024DEC000/coop-puppet\tE0.ips\t1\tunsupported\tanother version\n"));
  CHECK_FALSE(CharselCodeBuiltIn("contents/0400486024DEC000/coop-puppet-old\tE0.ips\t1\tcode\t\n"));
  CHECK_FALSE(CharselCodeBuiltIn("Other mod\tE0.ips\t1\tcode\t\n"));
  CHECK(GameTabsShown(true, CharselCodeBuiltIn(ours)) == 4);
}

TEST_CASE("the - strip: a name of the game's its fade never showed is shown, once the fade is over (fix-ootrr-menu-3)") {
  CHECK(NameStuck(2, kNameFadeMs + 1, 1.0f, 0.0f));        // (an OOTRR seed's strip: the fade never ran)
  CHECK(NameStuck(2, kNameFadeMs + 1, 0.0f, 1.0f));
  CHECK_FALSE(NameStuck(2, kNameFadeMs, 1.0f, 0.4f));      // still fading in
  CHECK_FALSE(NameStuck(2, 5000, 1.0f, 1.0f));             // shown by the game
  CHECK_FALSE(NameStuck(3, 5000, 1.0f, 0.5f));             // closing: the game fades it out
  CHECK_FALSE(NameStuck(2, 5000, 1.0f, std::nanf("")));    // not an alpha: left alone
  CHECK_FALSE(NameStuck(2, 5000, 7.0f, 0.0f));
}

TEST_CASE("the - strip's tabs: one game step apart, centred where the game's were") {
  // (four game tabs 400 apart from x -600: Characters, Key Items, Threads of Time, Map; then Multiplayer, Lobby, Mods)
  const std::vector<float> x = TabRowX(-600.0f, 400.0f, 4, 7);
  REQUIRE(x.size() == 7);
  for (std::size_t i = 1; i < x.size(); ++i) CHECK(x[i] - x[i - 1] == doctest::Approx(400.0f));
  CHECK((x.front() + x.back()) / 2 == doctest::Approx(0.0f));   // centred on the game's -600..600
  // (three game tabs: no Characters tab)
  const std::vector<float> z = TabRowX(-400.0f, 400.0f, 3, 6);
  REQUIRE(z.size() == 6);
  for (std::size_t i = 1; i < z.size(); ++i) CHECK(z[i] - z[i - 1] == doctest::Approx(400.0f));
  CHECK((z.front() + z.back()) / 2 == doctest::Approx(0.0f));
  CHECK(TabRowX(0.0f, 100.0f, 3, 0).empty());
}

TEST_CASE("pause tab (row 199): the menu is up while the tab strip is open or opening and fresh") {
    CHECK(MenuUpFrom(2, 1000, 1000));
    CHECK(MenuUpFrom(1, 1000, 1000 + kMenuUpMs - 1));       // (opening; a frame or a few later)
    CHECK_FALSE(MenuUpFrom(2, 1000, 1000 + kMenuUpMs));     // (no update since: closed, or a load)
    CHECK_FALSE(MenuUpFrom(3, 1000, 1000));                 // (closing: the marks come back with the game's HUD)
    CHECK_FALSE(MenuUpFrom(0, 1000, 1000));
    CHECK_FALSE(MenuUpFrom(2, 0, 50));                      // (never seen)
    CHECK_FALSE(MenuUpFrom(2, 2000, 1000));                 // (a clock that went back)
}

TEST_CASE("gate-ui-epona-0121: a stepped or hitching game keeps its menu-up and free-play readings") {
    // (presents: the strip / free play stamped at present 10; a reader at present 11 = the first frame after the
    // bridge held the game, or a hitch: no newer stamp could exist)
    CHECK(MenuUpFrom(2, 1000, 1000 + 5000, 10, 11));                       // (held 5 s, then one present)
    CHECK(MenuUpFrom(2, 1000, 1000 + 5000, 10, 10));                       // (held: no present at all)
    CHECK_FALSE(MenuUpFrom(2, 1000, 1000 + kMenuUpMs, 10, 12));            // (presents went on: closed, or a load)
    CHECK(MenuUpFrom(2, 1000, 1000 + kMenuUpMs - 1, 10, 40));              // (fresh by the clock)
    CHECK_FALSE(MenuUpFrom(3, 1000, 1000, 10, 10));                        // (closing)
    CHECK_FALSE(MenuUpFrom(2, 0, 50, 0, 0));                               // (never seen)
    CHECK_FALSE(MenuUpFrom(2, 2000, 1000, 10, 10));                        // (a clock that went back)
    // S 309d7180c gate-ui: free play 'yes' stamped, the bridge's `menu open` 12 s later at the next frame
    CHECK(FreePlayFresh(true, 1000, 1000 + 12000, 10, 11));
    CHECK_FALSE(FreePlayFresh(true, 1000, 1000 + kFreePlayFreshMs, 10, 12));   // (presents on, no stamp: a load)
    CHECK(FreePlayFresh(true, 1000, 1000 + kFreePlayFreshMs - 1, 10, 50));
    CHECK_FALSE(FreePlayFresh(false, 1000, 1000, 10, 10));                     // (stamped "no": at once)
    CHECK_FALSE(FreePlayFresh(true, 0, 100, 0, 0));                            // (never stamped)
    CHECK_FALSE(FreePlayFresh(true, 2000, 1000, 10, 10));
}

TEST_CASE("chartab-0121-5: a stepped or hitching game keeps its pause pages up for A on System's Longshot button") {
    // (the pages updated at present 10; a reader at present 11 = the first frame after the bridge held the game)
    CHECK(PagesUpFrom(1000, 1000, 10, 10));
    CHECK(PagesUpFrom(1000, 1000 + kPagesUpMs - 1, 10, 40));              // (fresh by the clock)
    CHECK(PagesUpFrom(1000, 1000 + 5000, 10, 11));                       // (held 5 s, then one present)
    CHECK(PagesUpFrom(1000, 1000 + 5000, 10, 10));                       // (held: no present at all)
    CHECK_FALSE(PagesUpFrom(1000, 1000 + kPagesUpMs, 10, 12));            // (presents went on: pages closed)
    CHECK_FALSE(PagesUpFrom(1000, 1000 + 60000, 10, 4000));               // (the field long after: A is the game's)
    CHECK_FALSE(PagesUpFrom(0, 50, 0, 0));                               // (never seen)
    CHECK_FALSE(PagesUpFrom(2000, 1000, 10, 10));                        // (a clock that went back)
}

TEST_CASE("pause tab (0.11.9, lane 062917): Character Select's Customize screen is taken as open only in a menu that is up") {
    // A real opening: his state reads open at 1000 with the strip's update of the frame before (990, open); taken once
    // the strip has updated since (1006), and kept while it stays up.
    CHECK(SnailEdgeFrom(false, 1000, 2, 990, 1000) == SnailEdge::kWait);
    CHECK(SnailEdgeFrom(false, 1000, 2, 1006, 1008) == SnailEdge::kOpen);
    CHECK(SnailEdgeFrom(true, 1000, 2, 1500, 1510) == SnailEdge::kOpen);
    // The - menu closing (the lane's 'opened' that kept his rows' keys a second after the menu left): his state reads
    // open again, the strip's last update still open (the frame before), then closing (3): never taken.
    CHECK(SnailEdgeFrom(false, 2000, 2, 1990, 2000) == SnailEdge::kWait);
    CHECK(SnailEdgeFrom(false, 2000, 3, 2006, 2008) == SnailEdge::kWait);
    CHECK(SnailEdgeFrom(false, 2000, 0, 2400, 2900) == SnailEdge::kWait);   // (closed, then no strip update at all)
    // Open while the menu closes: closed at once.
    CHECK(SnailEdgeFrom(true, 1000, 3, 3006, 3008) == SnailEdge::kClose);
    CHECK(SnailEdgeFrom(true, 1000, 0, 3006, 3008) == SnailEdge::kClose);
}

TEST_CASE("pause tab (row 262): a screen at addresses taken as another's is looked at again when it opens") {
    // The owner's 0.11.11 game: another screen (no panes of his) at a layout and screen address pair, then freed; his
    // Customize screen made at the same two addresses. Before: "not his" kept per address pair, never found.
    ScreenPanes p;
    int looks = 0;
    bool his_panes = false;
    const auto look = [&] { ++looks; return his_panes; };
    // (one update a frame from `from` to `to`: the last one's verdict)
    const auto frames = [&](ScreenPanes& s, bool open, std::uint64_t from, std::uint64_t to) {
        bool ours = false;
        for (std::uint64_t t = from; t <= to; t += 16) ours = s.Update(0x100, 0x200, open, t, look);
        return ours;
    };
    CHECK_FALSE(frames(p, true, 1000, 1000 + kScreenLookMs + 32));   // the other screen, open past its window
    const int settled = looks;
    CHECK(settled > 1);   // (looked at through its opening's window)
    CHECK_FALSE(frames(p, true, 1000 + kScreenLookMs + 48, 3000));
    CHECK(looks == settled);   // (no game calls each frame once settled)
    CHECK_FALSE(frames(p, false, 3016, 3100));   // it closes (state 3, then 0)
    CHECK(looks == settled);   // (nothing looked at while closed)
    his_panes = true;          // freed; his screen made at the same place
    CHECK(p.Update(0x100, 0x200, true, 3116, look));   // its opening: looked at again, his
    // The same with no closed update between (freed and made again between two frames): a gap in its updates.
    ScreenPanes q;
    his_panes = false;
    CHECK_FALSE(frames(q, true, 1000, 1000 + kScreenLookMs + 32));
    his_panes = true;
    CHECK_FALSE(frames(q, true, 1000 + kScreenLookMs + 48, 2600));   // (no gap, no opening: held)
    CHECK(q.Update(0x100, 0x200, true, 2600 + kScreenGapMs + 16, look));
}

TEST_CASE("pause tab (row 262): his panes that come a few frames after the opening are found in that opening") {
    ScreenPanes p;
    bool his_panes = false;
    const auto look = [&] { return his_panes; };
    CHECK_FALSE(p.Update(0x100, 0x200, false, 900, look));   // made, still closed: nothing decided
    CHECK_FALSE(p.Update(0x100, 0x200, true, 1000, look));   // open, his panes not there yet
    his_panes = true;
    CHECK(p.Update(0x100, 0x200, true, 1050, look));   // there now, inside the opening's window
    his_panes = false;
    CHECK(p.Update(0x100, 0x200, false, 2000, look));   // closing: still his (its close is seen), nothing looked at
    // Another screen at the layout: looked at anew.
    CHECK_FALSE(p.Update(0x100, 0x300, true, 4000, look));
    // A first update past the window with its panes there (a menu screen opened before the module saw it): found.
    ScreenPanes q;
    his_panes = true;
    CHECK(q.Update(0x500, 0x600, true, 5000, look));
    CHECK(q.size() == 1);
}

TEST_CASE("pause tab (row 262, review-01112-e): a screen taken as his is looked at again at each opening too") {
    ScreenPanes p;
    int looks = 0;
    bool his_panes = true;
    const auto look = [&] { ++looks; return his_panes; };
    const auto frames = [&](bool open, std::uint64_t from, std::uint64_t to) {
        bool ours = false;
        for (std::uint64_t t = from; t <= to; t += 16) ours = p.Update(0x100, 0x200, open, t, look);
        return ours;
    };
    CHECK(frames(true, 1000, 1500));   // his screen
    CHECK(looks == 1);                 // (found at once: no more calls)
    CHECK(frames(false, 1516, 1600));  // it closes
    // Freed; ANOTHER screen made at the same two addresses (lane 053539's symptom): not taken as his.
    his_panes = false;
    CHECK_FALSE(frames(true, 1616, 1616 + 3 * kScreenLookMs));
    // (the opening before at these addresses was his: looked at through the whole opening, for late panes)
    CHECK(looks > 1 + static_cast<int>(kScreenLookMs / 16));
    CHECK_FALSE(frames(false, 5000, 5100));
    // His again, panes late in the reopening (lane 061445): past the window, still found in that opening (the opening
    // before was not his, so this one looks for the window only; his panes within it are found).
    CHECK_FALSE(frames(true, 5116, 5300));
    his_panes = true;
    CHECK(frames(true, 5316, 5400));
    CHECK(frames(false, 5416, 5500));
    // A reopening of his where the panes come later than the window: found, the opening before was his.
    his_panes = false;
    CHECK_FALSE(frames(true, 5516, 5516 + kScreenLookMs + 500));
    his_panes = true;
    CHECK(frames(true, 5516 + kScreenLookMs + 516, 5516 + kScreenLookMs + 600));
}

TEST_CASE("map page (row 262, review-01112-e): a new one of a screen at the same address is searched again") {
    ScreenInstance at;
    CHECK(at.Next(0x200, 0x100, true, 1000));         // first
    CHECK_FALSE(at.Next(0x200, 0x100, true, 1016));   // the same, each frame
    CHECK(at.Next(0x200, 0x180, true, 1032));         // another layout: another screen at that address
    CHECK_FALSE(at.Next(0x200, 0x180, true, 1048));
    CHECK(at.Next(0x300, 0x180, true, 1064));                      // another screen
    CHECK(at.Next(0x300, 0x180, true, 1064 + kScreenGapMs + 1));   // a gap in its updates: freed and made again
    CHECK_FALSE(at.Next(0x300, 0x180, false, 1300));               // closed
    CHECK(at.Next(0x300, 0x180, true, 1316));                      // open after a closed update
    CHECK(at.Next(0x300, 0x180, true, 1000));                      // (a clock that went back: a gap)
}

TEST_CASE("pause tab (cs-customize-0119, lane gc198-l5b): a stall keeps Character Select's Customize screen open") {
    // The lane: the game's threads waited 645 ms for a core; the open screen was taken as closed and opened again on its
    // first page, so 3 Y presses reached page 2 only. A strip not updated lately but last seen up is a stall: kept.
    CHECK(SnailEdgeFrom(true, 1000, 2, 3000, 3000 + kMenuUpMs) == SnailEdge::kWait);
    CHECK(SnailEdgeFrom(true, 1000, 1, 3000, 3000 + 645) == SnailEdge::kWait);
    CHECK(SnailEdgeFrom(true, 1000, 2, 3700, 3705) == SnailEdge::kOpen);   // (the strip updates again: driven)
    // Not yet open: a stall opens nothing (lane 062917's rule unchanged).
    CHECK(SnailEdgeFrom(false, 1000, 2, 990, 1000 + kMenuUpMs) == SnailEdge::kWait);
    // The pad: driven while his screen updates, the game's keys (co-op's page kept) in a stall, closed when long gone.
    constexpr std::uint64_t kRan = kSnailStaleReads + 1;   // (the game ran on: its pad read without his update)
    CHECK(SnailPadFrom(1000, 1000, kRan) == SnailPadState::kDrive);
    CHECK(SnailPadFrom(1000, 1000 + kSnailPauseMs, kRan) == SnailPadState::kDrive);
    CHECK(SnailPadFrom(1000, 1000 + kSnailPauseMs + 1, kRan) == SnailPadState::kPause);
    CHECK(SnailPadFrom(1000, 1645, kRan) == SnailPadState::kPause);   // (the lane's stall: paused, not closed)
    CHECK(SnailPadFrom(1000, 1000 + kSnailGoneMs, kRan) == SnailPadState::kPause);
    CHECK(SnailPadFrom(1000, 1000 + kSnailGoneMs + 1, kRan) == SnailPadState::kGone);
    CHECK(SnailPadFrom(2000, 1000, kRan) == SnailPadState::kDrive);   // (a clock that went back)
    // chartab-0121-5 (lane chartab-fix-1346ef34): a game held still reads its pad first when it runs again, before his
    // update: still driven, however long it was held (Y's page turn at that read reached the driver), until the game
    // runs on without his screen.
    CHECK(SnailPadFrom(1000, 1000 + kSnailPauseMs + 1, 1) == SnailPadState::kDrive);
    CHECK(SnailPadFrom(1000, 1000 + kSnailGoneMs + 1, 1) == SnailPadState::kDrive);
    CHECK(SnailPadFrom(1000, 1000 + kSnailGoneMs + 1, kSnailStaleReads) == SnailPadState::kDrive);
    CHECK(SnailPadFrom(1000, 1000 + kSnailPauseMs + 1, kSnailStaleReads + 1) == SnailPadState::kPause);
    CHECK(SnailPadFrom(1000, 1000 + kSnailGoneMs + 1, kSnailStaleReads + 1) == SnailPadState::kGone);
    CHECK(SnailPadFrom(1000, 1000, 1000) == SnailPadState::kDrive);   // (many reads, just seen: driven)
}

TEST_CASE("pause tab (row 288): no tab key of the game's lands on the Characters page while its layouts are missing") {
    using namespace CoopPauseTab;
    const std::uint64_t other = kPadA | kPadUp;
    {
        CharactersHold h;
        bool held = false;
        // Key Items (6): L and ZL kept, the rest goes through; said at the press only.
        CHECK(CharactersHoldPad(h, true, false, 6, kPadL | other, 1000, &held) == other);
        CHECK(held);
        CHECK(CharactersHoldPad(h, true, false, 6, kPadL | other, 1016, &held) == other);
        CHECK_FALSE(held);
        // Still kept when the category reads another tab: a held L is never a late press.
        CHECK(CharactersHoldPad(h, true, false, 1, kPadL, 5000, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, 0, 5016, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 6, kPadZL, 5032, &held) == 0);
        CHECK(held);
    }
    {
        CharactersHold h;
        bool held = false;
        // Map (2): L is the game's, as a tap: the read it is pressed at, never while held (a step that repeated on a
        // held L would walk Map, Threads of Time, Key Items, the page).
        CHECK(CharactersHoldPad(h, true, false, 2, kPadL, 1000, &held) == kPadL);
        CHECK_FALSE(held);
        CHECK(CharactersHoldPad(h, true, false, 2, kPadL, 1016, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, kPadL, 2500, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 6, kPadL, 4000, &held) == 0);
        CHECK_FALSE(held);   // (no press there: nothing asked for)
        CHECK(CharactersHoldPad(h, true, false, 6, 0, 4016, &held) == 0);
        // Threads of Time (1), a tap through; a second L before the slide ended is kept (the category is written at
        // the slide's end: it may still read 1 on Key Items); kHoldSettleMs after the tap the reading counts again.
        CHECK(CharactersHoldPad(h, true, false, 1, kPadL, 6000, &held) == kPadL);
        CHECK(CharactersHoldPad(h, true, false, 1, 0, 6100, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, kPadL, 6200, &held) == 0);
        CHECK_FALSE(held);   // (kept for the slide, not for the page: nothing said)
        CHECK(CharactersHoldPad(h, true, false, 1, 0, 6300, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, kPadL, 6000 + kHoldSettleMs, &held) == kPadL);
    }
    {
        CharactersHold h;
        bool held = false;
        // R: from Key Items and Threads of Time a tap; on Map (the game's last tab: a strip that went round would
        // land on the page) and where the category is not known, kept. Our own tab taking R on Map is `ours`.
        CHECK(CharactersHoldPad(h, true, false, 6, kPadR, 1000, &held) == kPadR);
        CHECK(CharactersHoldPad(h, true, false, 6, kPadR, 1016, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, 0, 1032, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, kPadZR, 1000 + kHoldSettleMs, &held) == kPadZR);
        CHECK(CharactersHoldPad(h, true, false, 1, 0, 2100, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 2, kPadR, 5000, &held) == 0);
        CHECK_FALSE(held);
        CHECK(CharactersHoldPad(h, true, false, 2, 0, 5016, &held) == 0);
        CHECK(CharactersHoldPad(h, true, true, 2, kPadR, 6000, &held) == kPadR);
        CHECK(CharactersHoldPad(h, true, true, 2, kPadR, 6016, &held) == kPadR);   // (on our tabs: Page's own pad)
        CHECK(CharactersHoldPad(h, true, true, 2, 0, 6032, &held) == 0);
        // L and R at once: only where both are safe (Threads of Time).
        CHECK(CharactersHoldPad(h, true, false, 2, kPadL | kPadR, 8000, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 2, 0, 8016, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 1, kPadL | kPadR, 9000, &held) == (kPadL | kPadR));
    }
    {
        CharactersHold h;
        bool held = false;
        // A category not readable or not known: kept, nothing said (not known to be the step onto the page).
        CHECK(CharactersHoldPad(h, true, false, -1, kPadL, 1000, &held) == 0);
        CHECK_FALSE(held);
        CHECK(CharactersHoldPad(h, true, false, -1, 0, 1016) == 0);
        CHECK(CharactersHoldPad(h, true, false, 9, kPadL, 1032, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 9, 0, 1048) == 0);
        // Our own tabs, the + menu, no menu: never touched, held or not.
        CHECK(CharactersHoldPad(h, true, true, 6, kPadL, 2000, &held) == kPadL);
        CHECK_FALSE(held);
        // ... but that L still down once a game tab shows (our first tab's L back to Map) is no press of the
        // game's any more.
        CHECK(CharactersHoldPad(h, true, false, 2, kPadL, 2016, &held) == 0);
        CHECK(CharactersHoldPad(h, true, false, 2, 0, 2032) == 0);
        CHECK(CharactersHoldPad(h, false, false, 6, kPadL | kPadZL, 3000, &held) == (kPadL | kPadZL));
        CHECK(CharactersHoldPad(h, false, false, 6, kPadL | kPadZL, 3016, &held) == (kPadL | kPadZL));
        CHECK_FALSE(held);
        // Down before the - menu came and still down on Key Items: kept until let go.
        CHECK(CharactersHoldPad(h, true, false, 6, kPadL | kPadZL, 3032, &held) == 0);
        CHECK_FALSE(held);
        CHECK(CharactersHoldPad(h, true, false, 6, 0, 3048) == 0);
    }
}

TEST_CASE("pause tab (#322): the hop to the Characters tab taps L until the strip reads it, or the left edge") {
    using namespace CoopPauseTab;
    CharactersHop h;
    // Our page shows: L (our tab to Map), then the pace.
    CHECK(CharactersHopNext(h, true, true, 2, 1000) == HopStep::kTapL);
    CHECK(CharactersHopNext(h, true, true, 2, 1100) == HopStep::kWait);
    // Our page gone, Map (2) current: the game's L (Map to Threads of Time 1), then Key Items (6), then Characters.
    CHECK(CharactersHopNext(h, false, true, 2, 1500) == HopStep::kTapL);
    CHECK(CharactersHopNext(h, false, true, 1, 2000) == HopStep::kTapL);
    CHECK(CharactersHopNext(h, false, true, 6, 2500) == HopStep::kTapL);   // (Key Items is the game's: one more tap)
    CHECK(CharactersHopNext(h, false, true, 0, 3000) == HopStep::kDone);   // (anything else: Characters)
    CHECK(GameMinusCategory(6));
    CHECK(GameMinusCategory(1));
    CHECK(GameMinusCategory(2));
    CHECK_FALSE(GameMinusCategory(0));
    CHECK_FALSE(GameMinusCategory(3));
    CHECK_FALSE(GameMinusCategory(-1));
    CharactersHop c4;
    CHECK(CharactersHopNext(c4, false, true, 2, 1000) == HopStep::kTapL);
    CHECK(CharactersHopNext(c4, false, true, 6, 1500) == HopStep::kTapL);
    CHECK(CharactersHopNext(c4, false, true, 4, 2000) == HopStep::kDone);
    // The category not readable: waits.
    CharactersHop unread;
    CHECK(CharactersHopNext(unread, false, true, -1, 1000) == HopStep::kWait);
    // The - menu no longer the open screen (closed, the Plus menu, another screen, a load, typing): over at once, no tap.
    for (const bool ours : {true, false}) {
        CharactersHop w;
        CHECK(CharactersHopNext(w, ours, false, 2, 1000) == HopStep::kGiveUp);
        CharactersHop mid;
        CHECK(CharactersHopNext(mid, ours, true, 2, 1000) == HopStep::kTapL);
        CHECK(CharactersHopNext(mid, ours, false, 2, 1600) == HopStep::kGiveUp);   // (shut between two taps)
        CHECK(CharactersHopNext(mid, ours, false, 0, 1700) == HopStep::kGiveUp);   // (not "arrived" either)
    }
    // The left edge: a tap that moved nothing ends it (the strip's own numbering unknown).
    CharactersHop e;
    CHECK(CharactersHopNext(e, false, true, 2, 1000) == HopStep::kTapL);
    CHECK(CharactersHopNext(e, false, true, 1, 1500) == HopStep::kTapL);
    CHECK(CharactersHopNext(e, false, true, 1, 2000) == HopStep::kDone);   // (a tap that left Threads where it was)
    // The first game tap is not an edge before it has sent one.
    CharactersHop f;
    CHECK(CharactersHopNext(f, false, true, 2, 1000) == HopStep::kTapL);
    // Given up: too many taps, or too long.
    CharactersHop t;
    std::uint64_t now = 1000;
    int taps = 0;
    for (int i = 0; i < 20; ++i, now += 600) {
        const HopStep s = CharactersHopNext(t, true, true, 2, now);
        if (s == HopStep::kTapL) ++taps;
        if (s == HopStep::kGiveUp) break;
    }
    CHECK(taps == kHopMaxTaps);
    CharactersHop slow;
    CHECK(CharactersHopNext(slow, true, true, 2, 1000) == HopStep::kTapL);
    CHECK(CharactersHopNext(slow, true, true, 2, 1000 + kHopMaxMs + 1) == HopStep::kGiveUp);
}

TEST_CASE("pause tab (rca-f1-lost-press-0144): each hop L is held for kHopTapMs, so a late read of the game still gets it") {
    using namespace CoopPauseTab;
    CharactersHop h;
    CHECK(CharactersHopNext(h, false, true, 2, 1000) == HopStep::kTapL);
    // The game took no step yet (Map still lit): L held at every read, never "the left edge" meanwhile.
    for (std::uint64_t now = 1004; now < 1000 + kHopTapMs; now += 4) CHECK(CharactersHopNext(h, false, true, 2, now) == HopStep::kTapL);
    CHECK(CharactersHopNext(h, false, true, 1, 1000 + kHopTapMs) == HopStep::kWait);   // (let go, then the gap)
    CHECK(h.taps == 1);
    CHECK(CharactersHopNext(h, false, true, 1, 1000 + kHopGapMs) == HopStep::kTapL);
    CHECK(h.taps == 2);
    // The last tap is held to its end, then the limit.
    CharactersHop t;
    std::uint64_t now = 1000;
    int edges = 0, reads = 0;
    bool prev = false;
    for (; now < 1000 + kHopMaxMs; now += 4) {
        const HopStep s = CharactersHopNext(t, true, true, 2, now);
        const bool l = s == HopStep::kTapL;
        edges += (l && !prev) ? 1 : 0, reads += l ? 1 : 0, prev = l;
        if (s == HopStep::kGiveUp) break;
    }
    CHECK(edges == kHopMaxTaps);
    CHECK(reads == kHopMaxTaps * static_cast<int>(kHopTapMs / 4));
    // Shut while held: over at once.
    CharactersHop s;
    CHECK(CharactersHopNext(s, false, true, 2, 1000) == HopStep::kTapL);
    CHECK(CharactersHopNext(s, false, false, 2, 1004) == HopStep::kGiveUp);
}

TEST_CASE("pause tab: the fourth tab's place and fades taken one update ahead, not past where they head") {
    CHECK(Ahead(1023.83f, 1020.12f, 1000.0f) == doctest::Approx(1016.41f));   // (the strip's drop, a run's numbers)
    CHECK(Ahead(1000.48f, 1000.34f, 1000.0f) == doctest::Approx(1000.20f));
    CHECK(Ahead(1000.19f, 1000.0f, 1000.0f) == 1000.0f);                      // (at rest: stays)
    CHECK(Ahead(1001.0f, 1000.2f, 1000.0f) == 1000.0f);                       // (not past its rest)
    CHECK(Ahead(0.5f, 0.844f, 1.0f) == 1.0f);                                 // (a fade in: not past 1)
    CHECK(Ahead(0.156f, 0.5f, 1.0f) == doctest::Approx(0.844f));
    CHECK(Ahead(0.8f, 0.5f, 0.0f) == doctest::Approx(0.2f));                  // (a fade out)
    CHECK(Ahead(0.4f, 0.1f, 0.0f) == 0.0f);
    CHECK(Ahead(1.0f, 1.0f, 1.0f) == 1.0f);
}

TEST_CASE("pause tab (0.11.9): the - menu's tabs: R on Map onto Multiplayer, R and L among ours, L back to Map") {
    Page p = UsablePage();
    std::uint64_t now = 1000;
    // Without the pack's tabs: the - menu's R and L stay the game's.
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(0, now);
    CHECK(p.OnPad(kPadR, now + 10) == kPadR);
    CHECK(p.MinusTab() == -1);
    p.OnPad(0, now + 12);

    p.SetMinusTabsUsable(true);
    Page::Do d = p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 20);
    CHECK(d.set_minus);
    CHECK(d.minus_shown);
    CHECK(d.fill_minus);
    CHECK(d.minus_lit == -1);
    // R on Map: our first tab, sliding in, the game's tab sound; never the game's R.
    CHECK(p.OnPad(kPadR, now + 30) == 0);
    CHECK(p.MinusTab() == 0);
    CHECK(std::string(kMinusTabNames[p.MinusTab()]) == "Multiplayer");
    CHECK(std::string(p.TakeStripSound()) == "mc_TabToRight");
    d = p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 40);
    CHECK(d.set_minus);
    CHECK(d.minus_lit == 0);
    CHECK(d.minus_slide == 1);
    CHECK_FALSE(d.fill_minus);
    // Its page has the pad: A and the d-pad are ours, B / + / - the game's.
    p.OnPad(0, now + 42);
    CHECK(p.OnPad(kPadA, now + 44) == 0);
    p.OnPad(0, now + 46);
    CHECK((p.OnPad(kPadB, now + 48) & kPadB) != 0);
    p.OnPad(0, now + 50);
    // R to Local co-op and Mods, then nothing past the last.
    p.OnPad(kPadR, now + 52), p.OnPad(0, now + 54);
    CHECK(p.MinusTab() == 1);
    p.OnPad(kPadR, now + 56), p.OnPad(0, now + 58);
    CHECK(p.MinusTab() == 2);
    p.TakeStripSound();
    CHECK(p.OnPad(kPadR, now + 60) == 0);
    CHECK(p.MinusTab() == 2);
    CHECK(p.TakeStripSound() == nullptr);
    p.OnPad(0, now + 62);
    // L back through ours to Map.
    for (int want : {1, 0, -1}) {
        CHECK(p.OnPad(kPadL, now + 64) == 0);
        CHECK(p.MinusTab() == want);
        CHECK(std::string(p.TakeStripSound()) == "mc_TabToLeft");
        p.OnPad(0, now + 66);
    }
    d = p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 70);
    CHECK(d.minus_lit == -1);
    CHECK(d.minus_slide == -1);
    // (row 339b: the footer's A key showed on ours, d.minus_lit 0 above; on Map again it goes, the game's guide alone)
    CHECK(MinusGuideKeyShown(true, 0));
    CHECK(MinusGuideKeyShown(true, 2));
    CHECK_FALSE(MinusGuideKeyShown(d.minus_shown, d.minus_lit));
    CHECK_FALSE(MinusGuideKeyShown(false, 1));   // (the strip not the - menu's, or closing: never)
    // R on another - page (Key Items): the game's.
    p.OnScreen(Strip(0x9000, 8, 6, kMinusMode), now + 80);
    CHECK(p.OnPad(kPadR, now + 82) == kPadR);
    CHECK(p.MinusTab() == -1);
    p.OnPad(0, now + 84);
    // The menu closing (or the + menu) leaves ours, and the tabs go.
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 90);
    p.OnPad(kPadR, now + 92), p.OnPad(0, now + 94);
    REQUIRE(p.MinusTab() == 0);
    d = p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode, 3), now + 100);
    CHECK(p.MinusTab() == -1);
    CHECK(d.set_minus);
    CHECK_FALSE(d.minus_shown);
    // In the + menu nothing of ours there.
    d = p.OnScreen(Strip(0x9000, 8, kSystemPage), now + 120);
    CHECK_FALSE(d.minus_shown);
}

TEST_CASE("pause tab (0.11.9): the - menu's own page: up and down among its rows shown, A picks one, then the + menu") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(kPadR, now + 10), p.OnPad(0, now + 12);
    REQUIRE(p.MinusTab() == 0);
    p.TakeStripSound();
    // No rows yet (the module has not set them): A and the d-pad do nothing, and stay kept from the game.
    CHECK(p.OnPad(kPadDown, now + 14) == 0);
    p.OnPad(0, now + 16);
    CHECK(p.OnPad(kPadA, now + 18) == 0);
    CHECK(p.TakeMinusDecide() == -1);
    p.OnPad(0, now + 20);
    // Rows 0, 1 and 3 (2 empty): down skips the empty one, stops at the last, up stops at the first; the game's sound.
    p.SetMinusRows(0b1011);
    CHECK(p.MinusRow() == 0);
    p.OnPad(kPadDown, now + 22), p.OnPad(0, now + 24);
    CHECK(p.MinusRow() == 1);
    CHECK(std::string(p.TakeStripSound()) == "button_on");
    p.OnPad(kPadStickDown, now + 26), p.OnPad(0, now + 28);
    CHECK(p.MinusRow() == 3);
    p.OnPad(kPadDown, now + 30), p.OnPad(0, now + 32);
    CHECK(p.MinusRow() == 3);
    CHECK(p.TakeStripSound() != nullptr);   // (the move to 3's)
    CHECK(p.TakeStripSound() == nullptr);   // (none at the end)
    // The row under the cursor gone (out of a game): the next shown one around.
    p.SetMinusRows(0b0011);
    CHECK(p.MinusRow() == 0);
    p.OnPad(kPadDown, now + 34), p.OnPad(0, now + 36);
    p.OnPad(kPadUp, now + 38), p.OnPad(0, now + 40);
    CHECK(p.MinusRow() == 0);
    p.OnPad(kPadDown, now + 42), p.OnPad(0, now + 44);
    // A: the row, once, with the game's decide sound; never the game's A.
    CHECK(p.OnPad(kPadA, now + 46) == 0);
    CHECK(p.TakeMinusDecide() == 1);
    CHECK(p.TakeMinusDecide() == -1);
    CHECK(std::string(p.TakeStripSound()) == "button_decide");
    p.OnPad(0, now + 48);
    // Another tab: its first row, its rows set again.
    p.OnPad(kPadR, now + 50), p.OnPad(0, now + 52);
    CHECK(p.MinusTab() == 1);
    CHECK(p.MinusRow() == 0);
    p.OnPad(kPadDown, now + 54), p.OnPad(0, now + 56);
    CHECK(p.MinusRow() == 0);   // (no rows set for it yet)
    // (0.11.9, one home: a row's view shows on this same page; the game never gets a - or + from us)
    p.SetMinusRows(0b111);
    CHECK(p.OnPad(kPadA, now + 58) == 0);
    CHECK(p.TakeMinusDecide() == 0);
    p.OnPad(0, now + 60);
    for (std::uint64_t t = now + 62; t < now + 600; t += 16) CHECK((p.OnPad(0, t) & (kPadMinus | kPadPlus)) == 0);
    CHECK(p.MinusTab() == 1);
}


TEST_CASE("pause tab (0.11.9): the - page's list: Right into it, up and down among the lines picked, A, Left or B back") {
    std::uint64_t now = 1000;
    Page p = MinusPageOn(now);
    p.SetMinusRows(0b111);   // (G3b: the tab's own rows, the only rows there are: no views)
    // No line to pick: Right does nothing.
    p.OnPad(kPadRight, now + 10), p.OnPad(0, now + 12);
    CHECK_FALSE(p.MinusInList());
    // Lines 1, 2 and 4 can be picked (0 the header, 3 a note): Right goes onto the first.
    p.SetMinusLines(0b10110, false);
    CHECK(p.OnPad(kPadRight, now + 14) == 0);
    p.OnPad(0, now + 16);
    CHECK(p.MinusInList());
    CHECK(p.MinusLine() == 1);
    CHECK(std::string(p.TakeStripSound()) == "button_on");
    // Down skips the note, stops at the last; up stops at the first; the rows' cursor stays.
    p.OnPad(kPadDown, now + 18), p.OnPad(0, now + 20);
    CHECK(p.MinusLine() == 2);
    p.OnPad(kPadDown, now + 22), p.OnPad(0, now + 24);
    CHECK(p.MinusLine() == 4);
    p.OnPad(kPadDown, now + 26), p.OnPad(0, now + 28);
    CHECK(p.MinusLine() == 4);
    CHECK(p.MinusRow() == 0);
    // A: that line, once; never a row's.
    CHECK(p.OnPad(kPadA, now + 30) == 0);
    CHECK(p.TakeMinusLineDecide() == 4);
    CHECK(p.TakeMinusLineDecide() == -1);
    CHECK(p.TakeMinusDecide() == -1);
    p.OnPad(0, now + 32);
    // The line picked gone (a game left the list): the nearest before it.
    p.SetMinusLines(0b00110, false);
    CHECK(p.MinusLine() == 2);
    // B: back to the rows, not the game's.
    CHECK(p.OnPad(kPadB, now + 34) == 0);
    CHECK_FALSE(p.MinusInList());
    p.OnPad(0, now + 36);
    // Left too.
    p.OnPad(kPadRight, now + 38), p.OnPad(0, now + 40);
    REQUIRE(p.MinusInList());
    p.OnPad(kPadLeft, now + 42), p.OnPad(0, now + 44);
    CHECK_FALSE(p.MinusInList());
    // Every line gone: the list gives the pad back.
    p.OnPad(kPadRight, now + 46), p.OnPad(0, now + 48);
    REQUIRE(p.MinusInList());
    p.SetMinusLines(0, false);
    CHECK_FALSE(p.MinusInList());
    // B on the rows: the game's (the menu closes; G3b: no view to step back out of).
    p.OnPad(0, now + 50);
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 52);
    CHECK((p.OnPad(kPadB, now + 54) & kPadB) != 0);
    CHECK_FALSE(p.MinusInList());
}

TEST_CASE("pause tab (0.11.9): co-op's menu's page on the - page's list: the pad's moves are its own events") {
    std::uint64_t now = 1000;
    Page p = MinusPageOn(now);
    p.SetMinusRows(0b1111);
    p.SetMinusLines(0b110, true);   // (Co-op settings: its rows on the list, its own selection)
    p.OnPad(kPadRight, now + 10), p.OnPad(0, now + 12);
    REQUIRE(p.MinusInList());
    p.TakeMinusMoves();
    // Up, down, left, right and A: that menu's own, each once; nothing to the game.
    CHECK(p.OnPad(kPadDown, now + 14) == 0);
    p.OnPad(0, now + 16);
    CHECK(p.OnPad(kPadRight, now + 18) == 0);
    p.OnPad(0, now + 20);
    CHECK(p.OnPad(kPadLeft, now + 22) == 0);
    p.OnPad(0, now + 24);
    p.OnPad(kPadA, now + 26), p.OnPad(0, now + 28);
    CHECK(p.TakeMinusMoves() == (Page::kMinusMoveDown | Page::kMinusMoveRight | Page::kMinusMoveLeft | Page::kMinusMoveA));
    CHECK(p.TakeMinusMoves() == 0);
    CHECK(p.MinusInList());   // (Left is the menu's: a choice changed, not back to the rows)
    CHECK(p.TakeMinusLineDecide() == -1);
    // B: the menu's Back, and the rows have the pad again.
    CHECK(p.OnPad(kPadB, now + 30) == 0);
    CHECK(p.TakeMinusListBack());
    CHECK_FALSE(p.MinusInList());
    // B again, on the rows now: the game's (the menu closes), not the menu's Back a second time.
    p.OnPad(0, now + 32);
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 34);
    CHECK((p.OnPad(kPadB, now + 36) & kPadB) != 0);
    CHECK_FALSE(p.TakeMinusListBack());
}

TEST_CASE("pause tab (0.11.9): the Mods tab's page is its list: B is its Back on a mod's page, else the game's") {
    std::uint64_t now = 1000;
    Page p = MinusPageOn(now);
    p.OnPad(kPadR, now + 10), p.OnPad(0, now + 12);
    p.OnPad(kPadR, now + 14), p.OnPad(0, now + 16);
    REQUIRE(p.MinusTab() == 2);
    // No rows of its own: the list has the pad at once.
    p.SetMinusRows(0);
    p.SetMinusLines(0b1110, true);
    p.OnPad(kPadDown, now + 18), p.OnPad(0, now + 20);
    CHECK(p.MinusInList());
    CHECK(p.TakeMinusMoves() == Page::kMinusMoveDown);
    // On the mods' list: B is the game's (the menu closes).
    CHECK(p.OnPad(kPadB, now + 22) == kPadB);
    CHECK_FALSE(p.TakeMinusListBack());
    p.OnPad(0, now + 24);
    // On a mod's page: B is its Back, and the list keeps the pad (no rows to go back to).
    p.SetMinusRawBack(true);
    CHECK(p.OnPad(kPadB, now + 26) == 0);
    CHECK(p.TakeMinusListBack());
    CHECK(p.MinusInList());
    p.OnPad(0, now + 28);
    // L: Lobby again.
    p.OnPad(kPadL, now + 30), p.OnPad(0, now + 32);
    CHECK(p.MinusTab() == 1);
    CHECK_FALSE(p.MinusInList());
}

TEST_CASE("pause tab (0.11.9): a field typed into on the - page: every button is the field's, B cancels it") {
    std::uint64_t now = 1000;
    Page p = MinusPageOn(now);
    p.SetMinusRows(0b11);
    p.Field(0).Clear();
    p.StartTyping(0);
    REQUIRE(p.Typing() == 0);
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 498);   // (the - menu still up)
    p.OnPad(0, now + 500);   // (past the start's moment)
    CHECK(p.OnPad(kPadB, now + 510) == 0);
    p.OnPad(0, now + 512);
    CHECK(p.Typing() == -1);   // (that B was the field's Cancel only: not the game's, the menu stays)
    // The next B, no field typed into: the game's (the menu closes).
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 514);
    CHECK((p.OnPad(kPadB, now + 516) & kPadB) != 0);
    // Without the - page or our page: no typing starts.
    Page q = UsablePage();
    q.StartTyping(0);
    CHECK(q.Typing() == -1);
}

TEST_CASE("pause tab (tabs-overhaul-01110 step 2): native mode leaves the Map's R / ZR and L from Multiplayer to the game's sequence") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    p.SetMinusNative(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    // R on the Map: ours, and the game's too (the sequence opens CoopMenu_00 and plays its own tab sound).
    CHECK((p.OnPad(kPadR, now + 10) & kPadR) != 0);
    CHECK(p.MinusTab() == 0);
    CHECK(p.TakeStripSound() == nullptr);
    p.OnPad(0, now + 12);
    // L on Multiplayer: back to the Map, the game's too.
    CHECK((p.OnPad(kPadL, now + 14) & kPadL) != 0);
    CHECK(p.MinusTab() == -1);
    CHECK(p.TakeStripSound() == nullptr);
    p.OnPad(0, now + 16);
    // ZR on the Map: the same as R.
    CHECK((p.OnPad(kPadZR, now + 18) & kPadZR) != 0);
    CHECK(p.MinusTab() == 0);
    p.OnPad(0, now + 20);
    // Inside ours: R, ZR, ZL and L on Lobby / Mods are kept from the game (the sequence ignores them in ours).
    CHECK((p.OnPad(kPadZR, now + 22) & kPadZR) == 0);
    p.OnPad(0, now + 24);
    CHECK((p.OnPad(kPadR, now + 26) & kPadR) == 0);
    CHECK(p.MinusTab() == 1);
    CHECK(std::string(p.TakeStripSound()) == "mc_TabToRight");
    p.OnPad(0, now + 28);
    CHECK((p.OnPad(kPadR, now + 30) & kPadR) == 0);
    p.OnPad(0, now + 32);
    REQUIRE(p.MinusTab() == 2);
    CHECK((p.OnPad(kPadL, now + 34) & kPadL) == 0);
    CHECK(p.MinusTab() == 1);
    CHECK(std::string(p.TakeStripSound()) == "mc_TabToLeft");
    p.OnPad(0, now + 36);
    CHECK((p.OnPad(kPadL, now + 38) & kPadL) == 0);
    p.OnPad(0, now + 40);
    REQUIRE(p.MinusTab() == 0);
    // A held through L back to the Map stays kept (no fresh A for the Map).
    p.OnPad(kPadA, now + 42);
    CHECK((p.OnPad(kPadA | kPadL, now + 44) & kPadA) == 0);
    CHECK(p.MinusTab() == -1);
    p.OnPad(0, now + 46);
    // CoopMenu_00 never came: the module puts the Map back, no slide.
    p.OnPad(kPadR, now + 48), p.OnPad(0, now + 50);
    REQUIRE(p.MinusTab() == 0);
    p.MinusToMap();
    CHECK(p.MinusTab() == -1);
}

TEST_CASE("pause tab (rca-mp-tab-after-host-left-0144): the R / ZR that opens ours stays the game's while held, once") {
    for (const std::uint64_t right : {kPadR, kPadZR}) {
        Page p = UsablePage();
        p.SetMinusTabsUsable(true);
        p.SetMinusNative(true);
        std::uint64_t now = 1000;
        p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
        // Held for 5 reads (the game reads the pad several times a frame): every read has it, one step only.
        for (int i = 0; i < 5; ++i) {
            CHECK((p.OnPad(right, now + 10 + i) & right) != 0);
            CHECK(p.MinusTab() == 0);
        }
        CHECK(p.TakeStripSound() == nullptr);
        // B, + and - stay the game's beside it; A and the D-pad stay ours.
        CHECK((p.OnPad(right | kPadB, now + 16) & (right | kPadB)) == (right | kPadB));
        CHECK((p.OnPad(right | kPadA, now + 17) & kPadA) == 0);
        CHECK((p.OnPad(right | kPadA, now + 17) & right) != 0);
        // Let go, then again: a new press is ours (R steps to Lobby, ZR pages), kept from the game.
        p.OnPad(0, now + 20);
        CHECK((p.OnPad(right, now + 22) & right) == 0);
        CHECK(p.MinusTab() == (right == kPadR ? 1 : 0));
        CHECK((p.OnPad(right, now + 24) & right) == 0);
        p.OnPad(0, now + 26);
    }
    // The module puts the Map back (CoopMenu_00 never came) with R still held: no new step onto ours.
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    p.SetMinusNative(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(kPadR, now + 10);
    REQUIRE(p.MinusTab() == 0);
    p.MinusToMap();
    for (int i = 0; i < 3; ++i) {
        p.OnPad(kPadR, now + 12 + i);
        CHECK(p.MinusTab() == -1);
    }
    p.OnPad(0, now + 16);
    p.OnPad(kPadR, now + 18);
    CHECK(p.MinusTab() == 0);
    // Without native mode nothing of this: the R that opens ours is kept from the game as before.
    Page c = UsablePage();
    c.SetMinusTabsUsable(true);
    c.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    CHECK((c.OnPad(kPadR, now + 10) & kPadR) == 0);
    CHECK((c.OnPad(kPadR, now + 11) & kPadR) == 0);
    CHECK(c.MinusTab() == 0);
}

TEST_CASE("pause tab (tabs-overhaul-01110 step 2): without native mode the Map's ZR stays the game's and R is kept from it") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    CHECK((p.OnPad(kPadZR, now + 10) & kPadZR) != 0);
    CHECK(p.MinusTab() == -1);
    p.OnPad(0, now + 12);
    CHECK((p.OnPad(kPadR, now + 14) & kPadR) == 0);
    CHECK(p.MinusTab() == 0);
    p.OnPad(0, now + 16);
    CHECK((p.OnPad(kPadL, now + 18) & kPadL) == 0);
    CHECK(p.MinusTab() == -1);
}

TEST_CASE("pause tab (tabs-overhaul-01110 step 2): the Map under CoopMenu_00 hides only after its out animation, back at once") {
    // The strip's own page: hidden while ours shows and nothing slides.
    CHECK(MapUnderHidden(true, true, false, false, 0, 0, 5000));
    CHECK_FALSE(MapUnderHidden(true, true, true, false, 0, 0, 5000));
    CHECK_FALSE(MapUnderHidden(false, true, false, false, 0, 0, 5000));
    CHECK_FALSE(MapUnderHidden(true, false, false, false, 0, 0, 5000));
    // Native: not before CoopMenu_00 has been open kMapUnderAfterMs, then while its updates come.
    CHECK_FALSE(MapUnderHidden(true, true, false, true, 0, 0, 5000));
    CHECK_FALSE(MapUnderHidden(true, true, false, true, 5000, 5000, 5000 + kMapUnderAfterMs - 1));
    CHECK(MapUnderHidden(true, true, false, true, 5000, 5440, 5000 + kMapUnderAfterMs));
    CHECK_FALSE(MapUnderHidden(true, true, false, true, 5000, 5000, 5000 + kMapUnderAfterMs + kMenuUpMs));   // (unloaded)
    CHECK_FALSE(MapUnderHidden(false, true, false, true, 5000, 6000, 6000));   // (L: given back at once)
}

TEST_CASE("pause tab (menu-tab-0121): CoopMenu_00 held by the play-test bridge or a hitch is the same opening, never given up") {
    // rc3 tour, lane 2 A's game-out 9678-12506: each held step read as a new opening (the page forgotten, 210 times),
    // and 9308 / 10065: the strip gave our tab up for the Map while CoopMenu_00 was still drawn (a blank page).
    // A new opening: none known, another screen, or a gap by wall time AND presents.
    CHECK(CoopMenuNewOpening(false, true, 1000, 1010, 10, 11));
    CHECK(CoopMenuNewOpening(true, false, 1000, 1010, 10, 11));
    CHECK_FALSE(CoopMenuNewOpening(true, true, 1000, 1033, 10, 11));                       // (the next frame)
    CHECK_FALSE(CoopMenuNewOpening(true, true, 1000, 1000 + 1500, 10, 11));                // (held 1.5 s, one step)
    CHECK_FALSE(CoopMenuNewOpening(true, true, 1000, 1000 + 5000, 10, 10));                // (held: no present)
    CHECK(CoopMenuNewOpening(true, true, 1000, 1000 + kCoopMenuGapMs, 10, 20));           // (presents went on: unloaded)
    CHECK(CoopMenuNewOpening(true, true, 0, 1000, 0, 10));                                 // (never seen)
    CHECK(CoopMenuNewOpening(true, true, 2000, 1000, 10, 11));                             // (a clock that went back)
    // Given up: ours lit kCoopMenuWaitMs and kCoopMenuWaitPresents, CoopMenu_00 never seen or stale.
    CHECK_FALSE(CoopMenuGivenUp(1000, 10, 0, 0, 1000 + kCoopMenuWaitMs - 1, 10 + kCoopMenuWaitPresents));
    CHECK_FALSE(CoopMenuGivenUp(1000, 10, 0, 0, 1000 + 30000, 10 + 3));                  // (held after R: 3 steps)
    CHECK(CoopMenuGivenUp(1000, 10, 0, 0, 1000 + kCoopMenuWaitMs, 10 + kCoopMenuWaitPresents));   // (another Map.module)
    CHECK_FALSE(CoopMenuGivenUp(1000, 10, 9000, 99, 9000 + 1500, 100));                  // (open, held 1.5 s a step)
    CHECK_FALSE(CoopMenuGivenUp(1000, 10, 9000, 99, 9000 + 40, 140));                    // (open, running)
    CHECK(CoopMenuGivenUp(1000, 10, 9000, 99, 9000 + kCoopMenuWaitMs, 140));             // (it closed, presents on)
    CHECK_FALSE(CoopMenuGivenUp(0, 0, 0, 0, 50000, 5000));                                 // (ours not lit)
    // The Map's content under ours stays hidden while the game is held.
    CHECK(MapUnderHidden(true, true, false, true, 5000, 5440, 5000 + 5000, 50, 51));
    CHECK_FALSE(MapUnderHidden(true, true, false, true, 5000, 5440, 5440 + kMenuUpMs, 50, 60));
    CHECK_FALSE(MapUnderHidden(true, true, false, true, 5000, 5000, 5000 + kMapUnderAfterMs - 1, 50, 50));
}

TEST_CASE("pause tab (row 295): L from co-op's - page gives the Map page's content back when the same Map screen opens again") {
    // The player's case: R on the Map (native), co-op's Multiplayer page up, its content hidden under ours; L back:
    // CoopMenu_00 closes and the Map sequence opens the same Map screen (2 -> 3 -> 1 at the same addresses). That
    // opening is a look-again (LayoutLookAgain), and before row 295 it forgot "hidden" without showing a pane: the
    // Map page stayed its backdrop only until the menu was opened again.
    CHECK(LayoutLookAgain(true, 0x100, 3, 0x100, 1));
    const MapPaneBack same = MapPaneOnLookAgain(0x5000, 0x5000, true, true, false);
    CHECK(same.show);
    CHECK_FALSE(same.place);
    // A slide cut by the opening: the pane back at its own x (else it stays off to the side, the page as blank).
    const MapPaneBack slid = MapPaneOnLookAgain(0x5000, 0x5000, false, true, true);
    CHECK_FALSE(slid.show);
    CHECK(slid.place);
    // Not hidden by us, or hidden by the game itself before ours showed: left as it is.
    CHECK_FALSE(MapPaneOnLookAgain(0x5000, 0x5000, false, true, false).show);
    CHECK_FALSE(MapPaneOnLookAgain(0x5000, 0x5000, true, false, false).show);
    // A new Map screen's panes (another address, or none found): never touched.
    const MapPaneBack other = MapPaneOnLookAgain(0x5000, 0x6000, true, true, true);
    CHECK_FALSE(other.show);
    CHECK_FALSE(other.place);
    CHECK_FALSE(MapPaneOnLookAgain(0x5000, 0, true, true, true).show);
    CHECK_FALSE(MapPaneOnLookAgain(0, 0, true, true, true).place);
}

TEST_CASE("pause tab (charsel-native-0119, run 4620f3e7): a screen layout's verdict is looked at again at every opening") {
    // No verdict yet, or another screen object at that layout: look.
    CHECK(LayoutLookAgain(false, 0, -1, 0x100, 1));
    CHECK(LayoutLookAgain(true, 0x100, 2, 0x200, 2));
    // The same screen open, frame after frame: kept (no pane walk each frame).
    CHECK_FALSE(LayoutLookAgain(true, 0x100, 2, 0x100, 2));
    CHECK_FALSE(LayoutLookAgain(true, 0x100, 1, 0x100, 1));
    CHECK_FALSE(LayoutLookAgain(true, 0x100, 1, 0x100, 2));    // (opening -> open: the same opening)
    // The run: his Customize screen closed (3, then 0) and CoopMenu_00 came at the very same screen and layout
    // addresses, opening (1): looked at again, so his "his" / our "not ours" is not kept for it.
    CHECK(LayoutLookAgain(true, 0x100, 3, 0x100, 1));
    CHECK(LayoutLookAgain(true, 0x100, 0, 0x100, 1));
    CHECK(LayoutLookAgain(true, 0x100, 0, 0x100, 2));          // (open again without an opening state seen)
    CHECK(LayoutLookAgain(true, 0x100, 2, 0x100, 1));          // (freed while open, the next one opening there)
    CHECK(LayoutLookAgain(true, 0x100, -1, 0x100, 1));         // (no state kept yet)
    // Closing or closed: no new look (nothing to take).
    CHECK_FALSE(LayoutLookAgain(true, 0x100, 2, 0x100, 3));
    CHECK_FALSE(LayoutLookAgain(true, 0x100, 3, 0x100, 0));
}

TEST_CASE("pause tab (run 4620f3e7): CoopMenu_00 made at his freed Customize screen's addresses is ours, never his") {
    // SnailScreen and CoopMenuScreen each keep a ScreenPanes; both see every screen update (state 1/2: open).
    ScreenPanes snail, coop;
    bool his_panes = true, coop_pane = false;
    const auto his = [&] { return his_panes; };
    const auto ours = [&] { return coop_pane; };
    // (one update of the screen: 1 his, 2 ours, 0 neither, 3 both)
    const auto frame = [&](bool open, std::uint64_t t) {
        return (snail.Update(0x100, 0x200, open, t, his) ? 1 : 0) + (coop.Update(0x100, 0x200, open, t, ours) ? 2 : 0);
    };
    CHECK(frame(true, 1000) == 1);  // his Customize screen
    CHECK(frame(false, 1016) == 1);  // it closes (his close is seen)
    // Freed; CoopMenu_00 made at the same screen and layout addresses, its page pane a few frames late.
    his_panes = false;
    CHECK(frame(true, 1032) == 0);  // (not his: his panes are not there)
    coop_pane = true;
    for (std::uint64_t t = 1048; t <= 1048 + 2 * kScreenLookMs; t += 16) {
        CHECK(frame(true, t) == 2);  // ours from its pane on; never his for the whole opening
    }
}

TEST_CASE("pause tab: System's button of ours is the last of its names, a seed's own button the one before") {
    using CoopPauseTab::OurSystemButton;
    CHECK(OurSystemButton(true, {true, false, false}) == 5);
    CHECK(OurSystemButton(true, {true, true, false}) == 6);    // (the seed's Save Warp is Pa_Button_05)
    CHECK(OurSystemButton(true, {false, true, true}) == 7);
    CHECK(OurSystemButton(true, {false, false, false}) == -1);
    CHECK(OurSystemButton(false, {true, false, false}) == -1);   // (co-op's part not made: the seed's, never ours)
    // The game's step for the four rows we always had; five rows end where the lowest one may be.
    CHECK(CoopPauseTab::SystemRowStep(-140.0f, 188.0f, 4) == 188.0f);
    CHECK(CoopPauseTab::SystemRowStep(-140.0f, 188.0f, 5) == 160.0f);
    CHECK(CoopPauseTab::SystemRowStep(-140.0f, 188.0f, 1) == 188.0f);
}

TEST_CASE("pause tab: an A on Title Screen just after the cursor left Longshot Settings is the game's (player report 261)") {
    using CoopPauseTab::SystemButtonOf;
    using CoopPauseTab::SystemButtonSeen;
    // Boxes: Longshot Settings above Title Screen (the layout's units, y up).
    const SystemButtonSeen ls_box{1, 0, -400, 100, 400, 200};
    const SystemButtonSeen title_box{-1, 0, -400, -40, 400, 60};
    const auto with = [](SystemButtonSeen b, std::uint8_t state) { b.state = state; return b; };
    // The owner's run (2026-11-23): Title Screen 3 (the cursor on it), Longshot Settings 2 (left a moment ago).
    CHECK(SystemButtonOf({with(title_box, 3), with(ls_box, 2)}, std::nullopt) == -1);
    CHECK(SystemButtonOf({with(title_box, 1), with(ls_box, 2)}, std::nullopt) == -1);   // (coming to Title Screen)
    // The cursor on Longshot Settings (settled, or coming to it from Title Screen): ours.
    CHECK(SystemButtonOf({with(ls_box, 3)}, std::nullopt) == 1);
    CHECK(SystemButtonOf({with(title_box, 2), with(ls_box, 1)}, std::nullopt) == 1);
    // Only one leaving, none at the cursor: no button of ours.
    CHECK(SystemButtonOf({with(ls_box, 2)}, std::nullopt) == -1);
    CHECK(SystemButtonOf({}, std::nullopt) == -1);
    // Two at the cursor (the mouse moved the focus just before its click): the one under the mouse ...
    CHECK(SystemButtonOf({with(title_box, 3), with(ls_box, 1)}, std::make_pair(0.0f, 150.0f)) == 1);
    CHECK(SystemButtonOf({with(title_box, 1), with(ls_box, 3)}, std::make_pair(0.0f, 10.0f)) == -1);
    // ... else the one the focus comes to.
    CHECK(SystemButtonOf({with(title_box, 3), with(ls_box, 1)}, std::nullopt) == 1);
    CHECK(SystemButtonOf({with(title_box, 1), with(ls_box, 3)}, std::nullopt) == -1);
    // The same for Customize Link and Multiplayer beside the game's own buttons.
    const SystemButtonSeen cl_box{2, 0, -400, 300, 400, 400};
    CHECK(SystemButtonOf({with(cl_box, 2), with(title_box, 3)}, std::nullopt) == -1);
    CHECK(SystemButtonOf({with(cl_box, 3), with(ls_box, 2)}, std::nullopt) == 2);
    CHECK(CoopPauseTab::CursorOnState(1));
    CHECK(CoopPauseTab::CursorOnState(3));
    CHECK_FALSE(CoopPauseTab::CursorOnState(2));
    CHECK_FALSE(CoopPauseTab::CursorOnState(0));
    CHECK_FALSE(CoopPauseTab::CursorOnState(4));
    CHECK_FALSE(CoopPauseTab::CursorOnState(5));
}

TEST_CASE("pause tab: the - page's words read again while a Lobby press waits for the frame site (lobby nav delay 0.14.3)") {
    // The Lobby's presses are queued and run a frame site later: words read from a snapshot without them are read
    // again at the next update (not 250 ms later); once the snapshot holds every press, the clock again.
    CHECK(CoopPauseTab::MinusWordsAgain(true, false));
    CHECK_FALSE(CoopPauseTab::MinusWordsAgain(true, true));
    // Every other tab's presses run at once (the tree: CoopPause::NativeInput; Mods: g_mods_sent): never.
    CHECK_FALSE(CoopPauseTab::MinusWordsAgain(false, false));
    CHECK_FALSE(CoopPauseTab::MinusWordsAgain(false, true));
}

TEST_CASE("pause tab: one cursor a page, the frame on the one row or line lit or on none (player report 276)") {
    const std::uint32_t all = (1u << kRows) - 1;
    // The rows have the pad: the frame on the row the cursor is on, the rows not dimmed, no line framed.
    PageCursor c = CursorAt(2, all, false, 3);
    CHECK(c.frame_row == 2);
    CHECK(c.frame_line == -1);
    CHECK_FALSE(c.list);
    CHECK(MinusRowAlpha(c, 2) == 1.0f);
    CHECK(MinusRowAlpha(c, 0) == 0.8f);
    // A row with no words (not shown): no frame on it, so never an outline on a row that does not show.
    CHECK(CursorAt(4, all & ~(1u << 4), false, -1).frame_row == -1);
    CHECK(CursorAt(-1, all, false, -1).frame_row == -1);
    CHECK(CursorAt(kRows, all, false, -1).frame_row == -1);
    // The list has the pad: the frame on the line picked, none on the rows (the outline stayed on the row's button
    // while a line of the list was the one lit), every row dimmed.
    c = CursorAt(2, all, true, 3);
    CHECK(c.frame_row == -1);
    CHECK(c.frame_line == 3);
    CHECK(c.list);
    for (int r = 0; r < kRows; ++r) CHECK(MinusRowAlpha(c, r) == (r == c.open_row ? 1.0f : 0.7f));
    // Nothing picked in the list (or past its panes): no frame anywhere rather than one on what is not lit.
    CHECK(CursorAt(2, all, true, -1) == PageCursor{-1, -1, true, 2});
    CHECK(CursorAt(2, all, true, kCursorLines).frame_line == -1);
    CHECK(CursorAt(2, all, true, kCursorLines - 1).frame_line == kCursorLines - 1);
    // The same inputs, the same cursor: the frames and the alphas set from it agree at every update.
    CHECK(CursorAt(1, all, false, -1) == CursorAt(1, all, false, 5));
}

TEST_CASE("pause tab: the - page's list's alphas come from the same pick as its frame (player report 276)") {
    const std::uint32_t pickable = (1u << 1) | (1u << 2) | (1u << 3);   // three games; the heading (0) and a note (4) not
    // The rows have the pad: the heading a little dim, a line of text dim, the lines that can be picked bright.
    CHECK(MinusLineAlpha(0, pickable, -1, false) == 0.7f);
    CHECK(MinusLineAlpha(4, pickable, -1, false) == 0.8f);
    CHECK(MinusLineAlpha(2, pickable, -1, false) == 1.0f);
    // The list has the pad on line 2: it bright, the other games dimmed; the framed line is that same one.
    CHECK(MinusLineAlpha(2, pickable, 2, true) == 1.0f);
    CHECK(MinusLineAlpha(1, pickable, 2, true) == 0.8f);
    CHECK(MinusLineAlpha(3, pickable, 2, true) == 0.8f);
    // (only a row that cannot be used now is dim; the picked one can still be read: a guest on the host's rules)
    CHECK(MinusLineAlpha(3, pickable, 2, true, 1u << 3) == 0.45f);
    CHECK(MinusLineAlpha(2, pickable, 2, true, 1u << 2) == 0.7f);
    CHECK(MinusLineAlpha(2, pickable, 2, false, 1u << 2) == 0.45f);
    CHECK(CursorAt(0, 1u, true, 2).frame_line == 2);
    // A field's keys (nothing in `pickable`): the key picked bright, as its frame.
    CHECK(MinusLineAlpha(5, 0, 5, true) == 1.0f);
    CHECK(MinusLineAlpha(6, 0, 5, true) == 0.8f);
    // A heading that can be picked (co-op's menu's): as any line.
    CHECK(MinusLineAlpha(0, 1u, 0, true) == 1.0f);
    CHECK(MinusLineAlpha(0, 1u, 1, true) == 0.8f);
}

TEST_CASE("pause tab: the frames given back to the game after the list show only where its cursor is now (review-01112-h)") {
    // The game's focused button's name: a row, a line of the list, or none.
    CHECK(GameFrameOf("Pa_Button_03") == GameFrame{3, -1});
    CHECK(GameFrameOf("Pa_List_02") == GameFrame{-1, 2});
    CHECK(GameFrameOf("Pa_List_07") == GameFrame{-1, kCursorLines - 1});
    CHECK(GameFrameOf("") == GameFrame{});
    CHECK(GameFrameOf("Pa_Button_05") == GameFrame{});   // (System's own buttons: not one of our rows)
    CHECK(GameFrameOf("Pa_List_08") == GameFrame{});
    CHECK(GameFrameOf("Pa_Button_3") == GameFrame{});
    CHECK(GameFrameOf("Pa_Button_0x") == GameFrame{});
    CHECK(GameFrameOf("W_Pa_Button_01") == GameFrame{});
    // The rows' cursor on row 1 at the opening, moved to row 3, Right into the list, B: back to the game, the frame on
    // row 3 alone (as the opening had them, row 1 kept its frame beside row 3's: two outlines).
    const GameFrame now = GameFrameOf("Pa_Button_03");
    int shown = 0;
    for (int r = 0; r < kRows; ++r) shown += GivenBackShown(false, r, now.row) ? 1 : 0;
    CHECK(shown == 1);
    CHECK(GivenBackShown(false, 3, now.row));
    CHECK_FALSE(GivenBackShown(false, 1, now.row));
    // No button focused for a moment: no frame of ours left shown (the game's next Select shows its own).
    for (int r = 0; r < kRows; ++r) CHECK_FALSE(GivenBackShown(false, r, -1));
    // A layout that showed every frame at the opening (the Select animation, not the pane, is what the focus moves):
    // all shown again, as it had them.
    for (int r = 0; r < kRows; ++r) CHECK(GivenBackShown(true, r, now.row));
}

TEST_CASE("pause tab: a page's note stands over the help, once") {
    CHECK(CoopPauseTab::HelpWithNote("", "Help.") == "Help.");
    CHECK(CoopPauseTab::HelpWithNote("Applied.", "") == "Applied.");
    CHECK(CoopPauseTab::HelpWithNote("Applied.", "Help.") == "Applied.\nHelp.");
    CHECK(CoopPauseTab::HelpWithNote("Reset.", "Reset.\nHelp.") == "Reset.\nHelp.");
}

TEST_CASE("pause tab: the chat page row has its help and its log words") {
    CHECK(std::string(RowHelp(RowAction::kChatPage)).size() > 3);
    CHECK(std::string(ActionWords(RowAction::kChatPage)).size() > 3);
}

TEST_CASE("row 223: the details list's second page is the key items, only with a game loaded") {
    SessionView v;
    // no game: the one page, no page line, no key items
    CHECK(DetailLines(v)[0].name == "Not in a session");
    CHECK_FALSE(DetailLines(v)[0].paged);
    v.tally_ok = true;
    v.tally.groups[static_cast<std::size_t>(coop::host::TallyGroup::songs)] = {8, 13};
    v.tally.groups[static_cast<std::size_t>(coop::host::TallyGroup::medallions)] = {0, 6};
    // page 1: the session's lines, the heading says there are two pages
    auto d = DetailLines(v);
    CHECK(d[0].name.ends_with("Page 1/2"));
    CHECK(d[0].paged);
    // page 2: the tally, 4 lines that fit the list
    v.detail_page = 1;
    d = DetailLines(v);
    CHECK(d[0].name == "Not in a session  Page 2/2");   // (row 370: co-op's state on both pages)
    CHECK(d[0].paged);
    CHECK(d[0].state);
    CHECK(d[0].state_word == "Not in a session");
    CHECK(d[1].name == "Songs");
    CHECK(d[1].value == "8 of 13");
    CHECK(d[2].value == "0 of 6");
    CHECK(d[4].name == "Dungeon items");
    CHECK(d.size() == static_cast<std::size_t>(kListRows));
    // the page wraps (ZR from the last is the first)
    v.detail_page = 2;
    CHECK(DetailLines(v)[0].name.ends_with("Page 1/2"));
    // other views have no key items page
    v.detail_page = 1;
}

TEST_CASE("row 223: DetailPages is the details list's page rule (DetailLines and the play-test state)") {
    SessionView v;
    v.detail_page = 1;
    CHECK(DetailPages(v).pages == 1);   // (no game: one page, shown as page 0)
    CHECK(DetailPages(v).page == 0);
    v.tally_ok = true;
    CHECK(DetailPages(v).pages == 2);
    CHECK(DetailPages(v).page == 1);
    v.detail_page = 2;   // (wraps round)
    CHECK(DetailPages(v).page == 0);
}

TEST_CASE("pause tab: co-op's menu has the on-screen keys on the - menu's tabs too (row 297)") {
    const int none = -1, mp = static_cast<int>(MinusPage::kMultiplayer), lobby = static_cast<int>(MinusPage::kLobby);
    const int mods = static_cast<int>(MinusPage::kMods);
    // row 297: the - menu's Multiplayer tab (co-op's home in free play): Room name, Your name, Port... get the keys
    CHECK(MenuKeysOn(mp, -1, true, true));
    CHECK(MenuKeysOn(lobby, -1, true, true));
    // the Mods tab types through its own field; nowhere shown, no keys
    CHECK_FALSE(MenuKeysOn(mods, -1, true, true));
    CHECK_FALSE(MenuKeysOn(none, -1, true, true));
    // not typing, another view, or a field of the page itself typed into (its own keys): none of co-op's menu's
    CHECK_FALSE(MenuKeysOn(mp, -1, true, false));
    CHECK_FALSE(MenuKeysOn(mp, -1, false, true));
    CHECK_FALSE(MenuKeysOn(mp, 6, true, true));
}

TEST_CASE("pause tab: the - page's list: line 0 at the foot is last for the pad (row 365)") {
    CHECK(FootOrder(0) == 31);
    CHECK(FootOrder(3) == 2);
    CHECK(FootLine(FootOrder(0)) == 0);
    CHECK(FootLine(FootOrder(5)) == 5);
    CHECK(FootOrderMask(0b1011u) == ((0b101u) | (1u << 31)));
    std::uint64_t now = 1000;
    Page p = MinusPageOn(now);
    p.SetMinusRows(0b111);
    // (a list with a pickable foot, line 0, as a Refresh, and lines 1 and 2): Right goes onto the top game, not Refresh
    p.SetMinusLines(0b111, false);
    p.OnPad(kPadRight, now + 10), p.OnPad(0, now + 12);
    REQUIRE(p.MinusInList());
    CHECK(p.MinusLine() == 1);
    p.OnPad(kPadUp, now + 14), p.OnPad(0, now + 16);
    CHECK(p.MinusLine() == 1);   // (the top: no wrap to the foot)
    p.OnPad(kPadDown, now + 18), p.OnPad(0, now + 20);
    CHECK(p.MinusLine() == 2);
    p.OnPad(kPadDown, now + 22), p.OnPad(0, now + 24);
    CHECK(p.MinusLine() == 0);   // (under the last game: Refresh)
    p.OnPad(kPadDown, now + 26), p.OnPad(0, now + 28);
    CHECK(p.MinusLine() == 0);
    p.OnPad(kPadUp, now + 30), p.OnPad(0, now + 32);
    CHECK(p.MinusLine() == 2);
    // (no games: Refresh alone is picked)
    p.SetMinusLines(0b1, false);
    CHECK(p.MinusLine() == 0);
    CHECK(p.OnPad(kPadA, now + 34) == 0);
    CHECK(p.TakeMinusLineDecide() == 0);
}

TEST_CASE("pause tab: co-op's menu's list says its count when it scrolls (row 365)") {
    using CoopPauseMenu::Row;
    using CoopPauseMenu::RowKind;
    CoopPauseMenu::View m;
    for (int i = 0; i < 3; ++i) m.rows.push_back(Row{"Part " + std::to_string(i), "Default", RowKind::kChoice});
    CHECK_FALSE(MenuLines(m, 0, 0, false).lines[0].counted);
    for (int i = 3; i < 20; ++i) m.rows.push_back(Row{"Part " + std::to_string(i), "Default", RowKind::kChoice});
    CHECK(MenuLines(m, 0, 0, false).lines[0].counted);
    // (row 370, B #197: shown at the foot as a row, the menu page's name and its count in the value box)
    const ListLine foot = BottomHeading(MenuLines(m, 0, 0, false).lines[0], false);
    CHECK_FALSE(foot.name.empty());
    CHECK(foot.name.find('<') == std::string::npos);
    CHECK(foot.value.starts_with("< 1 of "));
    CHECK(foot.value.ends_with(" >"));
}

// A293: the Multiplayer tab's tree and the Lobby tab hand no page name (tab -1). Their heading was the count alone, all of
// it was taken for the count's tail, the foot's name came out empty and MapLines showed no foot: 8 rows, 6 in view, and
// nothing said there were more.
TEST_CASE("pause tab: a list with no page name says its count at the foot too (A293)") {
    using CoopPauseMenu::Row;
    using CoopPauseMenu::RowKind;
    CoopPauseMenu::View m;
    for (int i = 0; i < 7; ++i) m.rows.push_back(Row{"Part " + std::to_string(i), "", RowKind::kAction});
    MenuList ml = FrameMenuLines(m, -1, 0, true, 7);
    CHECK(BottomHeading(ml.lines[0], false).name.empty());   // (all 7 in view: no foot)
    m.rows.push_back(Row{"Part 7", "", RowKind::kAction});   // (a row added while the page is open)
    for (const char* language : {"en", "zh-Hans", "zh-Hant"}) {
        CAPTURE(language);
        CoopI18n::ForceLanguage(language);
        ml = FrameMenuLines(m, -1, 0, true, 7);
        ml.lines[0] = BottomHeading(ml.lines[0], false);
        CHECK(ml.lines[0].name == CoopI18n::Tr("Page"));
        CHECK(ml.lines[0].value == (std::string(language) == "en" ? "< 1 of 2 >" : "< 1/2 >"));
        const FrameMap map = MapLines(ml.lines, false, true, false);
        CHECK(map.line_pane[0] == CoopTabLayout::kSlots - 1);   // (shown, on the foot's pane)
    }
    CoopI18n::ForceLanguage(nullptr);
}

TEST_CASE("pause tab: a long list's page number is that of the row the pad is on (A304)") {
    using CoopPauseMenu::Row;
    using CoopPauseMenu::RowKind;
    CoopPauseMenu::View m;
    for (int i = 0; i < 40; ++i) m.rows.push_back(Row{"Row " + std::to_string(i), "", RowKind::kAction});
    int top = 0;
    for (int sel = 0; sel < 40; ++sel) {
        m.selected = sel;
        const MenuList ml = MenuLines(m, -1, top, true, 6);
        top = ml.top;
        const std::string want = "< " + std::to_string(sel / 6 + 1) + " of 7 >";
        CHECK_MESSAGE(ml.lines[0].name.find(want) != std::string::npos, ml.lines[0].name << " for row " << sel);
    }
}

// fix-local-coop-not-offered-ingame-0143: a note of co-op's menu draws as a note (no strip, no right arrow), not as a
// button no pad or mouse can pick.
TEST_CASE("pause tab: co-op's menu's notes draw as notes, without the button's arrow") {
    using CoopPauseMenu::Row;
    using CoopPauseMenu::RowKind;
    CoopPauseMenu::View v;
    v.rows.push_back(Row{"", "Steps: PLAY-LAN.md.", RowKind::kNote});
    v.rows.push_back(Row{"Start the games", "", RowKind::kAction});
    const MenuList ml = FrameMenuLines(v, 0, 0, false, kMenuMost);
    const FrameMap f = MapLines(ml.lines, false, false, false);
    REQUIRE(f.line_pane[1] >= 0);
    REQUIRE(f.line_pane[2] >= 0);
    CHECK(f.kind[static_cast<std::size_t>(f.line_pane[1])] == CoopTabLayout::Kind::kNote);
    CHECK_FALSE(CoopTabLayout::LookOf(f.kind[static_cast<std::size_t>(f.line_pane[1])]).arrow_r);
    CHECK(f.kind[static_cast<std::size_t>(f.line_pane[2])] == CoopTabLayout::Kind::kButton);
}

TEST_CASE("pause tab (native-tabs P1): the list's lines in the frame's slots, line 0 at FOOT") {
    const auto line = [](const char* name, const char* value = "", bool arrows = false) {
        ListLine l;
        l.name = name, l.value = value, l.arrows = arrows;
        return l;
    };
    // (a short page: rows from slot 1 in order, an empty line skipped, no FOOT)
    std::vector<ListLine> lines(kMenuMost + 1);
    lines[1] = line("Host a game"), lines[2] = line("Copy invite code", "ABCD"), lines[4] = line("Speed", "1", true);
    FrameMap m = MapLines(lines, false, false, false);
    CHECK(m.pane_line[0] == 1);
    CHECK(m.pane_line[1] == 2);
    CHECK(m.pane_line[2] == 4);
    CHECK(m.pane_line[3] == -1);
    CHECK(m.line_pane[3] == -1);
    CHECK(m.line_pane[4] == 2);
    CHECK(m.line_pane[0] == -1);
    CHECK(m.kind[0] == CoopTabLayout::Kind::kButton);
    CHECK(m.kind[1] == CoopTabLayout::Kind::kInfo);
    CHECK(m.kind[2] == CoopTabLayout::Kind::kChoice);
    CHECK_FALSE(m.look.foot);
    CHECK(m.look.rows_shown == 3);
    // (a note: rows from slot 3)
    m = MapLines(lines, true, false, false);
    CHECK(m.pane_line[0] == -1);
    CHECK(m.pane_line[2] == 1);
    CHECK(m.look.note);
    // (7 rows fill SLOT 1..7; with the foot shown the 7th has no slot (P2 caps pages): cut, never on FOOT's pane)
    for (int i = 1; i <= kMenuMost; ++i) lines[static_cast<std::size_t>(i)] = line(("Row " + std::to_string(i)).c_str());
    m = MapLines(lines, false, false, false);
    CHECK(m.look.rows_shown == 7);
    CHECK(m.pane_line[6] == 7);
    lines[0] = line("Chat", "Page 1/2");
    m = MapLines(lines, false, true, false);
    CHECK(m.look.foot);
    CHECK(m.look.keys);
    CHECK(m.pane_line[6] == 0);
    CHECK(m.line_pane[0] == 6);
    CHECK(m.line_pane[7] == -1);
    CHECK(m.look.rows_cut == 1);
    // (paging with no foot words: the keys alone, slot 7 empty)
    lines[0] = ListLine{};
    m = MapLines(lines, false, true, false);
    CHECK(m.look.keys);
    CHECK(m.pane_line[6] == -1);
    CHECK(m.line_pane[0] == -1);
    // (a typed field's foot: a field's look, box and text)
    lines[0] = line("Name", "Link");
    m = MapLines(lines, false, false, true);
    CHECK(m.kind[6] == CoopTabLayout::Kind::kField);
    // (every pane shows one line at most, every line one pane at most)
    for (std::size_t p = 0; p < m.pane_line.size(); ++p) {
        if (m.pane_line[p] >= 0) CHECK(m.line_pane[static_cast<std::size_t>(m.pane_line[p])] == static_cast<int>(p));
    }
}

TEST_CASE("pause tab (native-tabs P1 step 6): every page of co-op's menu on the frame: first row, order, Up/Down stay") {
    // (MapLines decides which pane draws each line since P1: on every page, idle and hosting, with and without the note,
    // the cursor's line opens on the first line that can be picked, is drawn in a pane, panes keep the lines' order,
    // and Up / Down keep the cursor on a drawn line of the same page: it never leaves the list's column)
    using CoopPauseMenu::Input;
    using CoopPauseMenu::Page;
    std::vector<CoopPauseMenu::Session> sessions(2);
    sessions[1].state = CoopPauseMenu::Session::State::kHosting;
    sessions[1].hosting = true, sessions[1].players = 2, sessions[1].code = "ABCDE-FGHJK", sessions[1].code_done = true;
    int pages_seen = 0;
    for (const auto& session : sessions) {
        for (int pg = 0; pg <= static_cast<int>(Page::kFindOptions); ++pg) {
            const Page page = static_cast<Page>(pg);
            {
                CoopPauseMenu::Menu m;
                m.Show({});
                m.SetSession(session);
                m.Open(page);
                if (m.page() != page || m.view().typing) continue;
                int top = 0;
                MenuList ml = FrameMenuLines(m.view(), -1, top, true, kMenuMost);
                top = ml.top;
                bool note = false;
                const auto map = [&] {   // (as MinusWords: an empty list's note goes in the note box, its line not drawn)
                    const int k = NoteLine(ml.lines);
                    note = k >= 0;
                    if (note) ml.lines[static_cast<std::size_t>(k)].name.clear();
                    ml.lines[0] = BottomHeading(ml.lines[0], false);   // (a scrolling page's count on FOOT)
                    return MapLines(ml.lines, note, ml.lines[0].paged, false);
                };
                FrameMap f = map();
                INFO("page " << pg << " hosting " << session.hosting << " note " << note);
                // (panes in the lines' order; the foot's line 0 only on FOOT)
                int last = 0;
                for (int p = 0; p < CoopTabLayout::kSlots; ++p) {
                    const int l = f.pane_line[static_cast<std::size_t>(p)];
                    if (l <= 0) continue;
                    CHECK(l > last);
                    CHECK(p >= CoopTabLayout::FirstSlot(note));
                    CHECK(f.line_pane[static_cast<std::size_t>(l)] == p);
                    last = l;
                }
                if (f.line_pane[0] >= 0) CHECK(f.line_pane[0] == CoopTabLayout::kSlots - 1);
                if (ml.picked < 0) continue;
                ++pages_seen;
                // (first cursor row: the menu's selected row on opening, on a line that can be picked, drawn in a pane)
                CHECK(ml.selectable[static_cast<std::size_t>(ml.picked + 1)]);
                CHECK(f.line_pane[static_cast<std::size_t>(ml.picked + 1)] >= 0);
                // (Up / Down: the same page, the cursor's line always drawn in a pane of the list)
                for (const Input step : {Input::kDown, Input::kDown, Input::kDown, Input::kDown, Input::kDown,
                                         Input::kDown, Input::kDown, Input::kDown, Input::kUp, Input::kUp, Input::kUp,
                                         Input::kUp, Input::kUp, Input::kUp, Input::kUp, Input::kUp, Input::kUp}) {
                    m.Press(step);
                    (void)m.TakeRequest();
                    REQUIRE(m.page() == page);
                    ml = FrameMenuLines(m.view(), -1, top, true, kMenuMost);
                    top = ml.top;
                    f = map();
                    REQUIRE(ml.picked >= 0);
                    const int line = ml.picked + 1;
                    CHECK(ml.selectable[static_cast<std::size_t>(line)]);
                    CHECK(f.line_pane[static_cast<std::size_t>(line)] >= 0);
                }
            }
        }
    }
    CHECK(pages_seen > 20);
}

TEST_CASE("pause tab (native-tabs P1 step 6): Up / Down on the buttons never go into the list, Right does, B and L leave it") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    const auto press = [&](std::uint64_t b) {
        p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
        p.OnPad(b, now + 2), p.OnPad(0, now + 4);
        now += 10;
    };
    press(kPadR);
    REQUIRE(p.MinusTab() == 0);
    p.SetMinusRows(0b11111);
    p.SetMinusLines(0b110, true);
    p.SetMinusRawBackKeeps(true);
    CHECK(p.MinusRow() == 0);   // (first cursor row on opening: button 1)
    for (int i = 0; i < 7; ++i) {
        press(kPadDown);
        CHECK_FALSE(p.MinusInList());
        CHECK(p.MinusRow() >= 0);
        CHECK(p.MinusRow() <= 4);
    }
    for (int i = 0; i < 9; ++i) {
        press(kPadUp);
        CHECK_FALSE(p.MinusInList());
        CHECK(p.MinusRow() >= 0);
        CHECK(p.MinusRow() <= 4);
    }
    const int row = p.MinusRow();
    press(kPadRight);
    REQUIRE(p.MinusInList());
    for (const std::uint64_t b : {kPadDown, kPadDown, kPadUp, kPadDown, kPadUp, kPadUp}) {
        press(b);
        CHECK(p.MinusInList());     // (Up / Down are the list's: the menu's moves, never the buttons')
        CHECK(p.MinusRow() == row);
    }
    press(kPadB);
    CHECK(p.TakeMinusListBack());
    p.MinusLeaveList();
    CHECK_FALSE(p.MinusInList());
    CHECK(p.MinusRow() == row);
    press(kPadRight);
    REQUIRE(p.MinusInList());
    press(kPadL);   // (L from the list: the tab before, on its buttons)
    CHECK_FALSE(p.MinusInList());
}

TEST_CASE("pause tab (owner6): the buttons' column panel stands behind its title and help too, rows or none") {
    CHECK(ColumnPanelShown(0b1, false, false));     // (rows: as before)
    CHECK(ColumnPanelShown(0, true, false));        // (the Mods tab: no rows, its title in the column)
    CHECK(ColumnPanelShown(0, false, true));        // (its help under where the rows stand)
    CHECK(ColumnPanelShown(0, true, true));
    CHECK_FALSE(ColumnPanelShown(0, false, false)); // (nothing in the column: no empty panel)
}

TEST_CASE("pause tab (owner6): in co-op's own menus' lists the frame goes only on a line that can be picked") {
    const std::uint32_t pickable = 0b0110;          // (lines 1 and 2; 0 the foot heading, 3 a note)
    CHECK(FramedLine(1, pickable, true) == 1);
    CHECK(FramedLine(2, pickable, true) == 2);
    CHECK(FramedLine(0, pickable, true) == -1);     // (the heading)
    CHECK(FramedLine(3, pickable, true) == -1);     // (a note)
    CHECK(FramedLine(5, pickable, true) == -1);     // (an empty pane)
    CHECK(FramedLine(-1, pickable, true) == -1);
    CHECK(FramedLine(40, ~0u, true) == -1);
    CHECK(FramedLine(3, pickable, false) == 3);     // (the page's own lists: as the Page picks)
    CHECK(FramedLine(-1, pickable, false) == -1);
    // (owner6 review: the bright line is the framed one: a heading the menu reports picked is neither framed nor lit)
    CHECK(MinusLineAlpha(0, pickable, FramedLine(0, pickable, true), true) == 0.7f);
    CHECK(MinusLineAlpha(3, pickable, FramedLine(3, pickable, true), true) == 0.8f);
    CHECK(MinusLineAlpha(1, pickable, FramedLine(1, pickable, true), true) == 1.0f);
    CHECK(MinusLineAlpha(2, pickable, FramedLine(1, pickable, true), true) == 0.8f);
}

TEST_CASE("pause tab: the footer's A key hides when the game lays it on a shown key of its own (row 339b safety)") {
    // (global matrices, 3 x 4 by column: scales at [0] / [4], place at [9] / [10]; our key 120 x 40 at scale 1)
    auto at = [](float x, float y, float s = 1.0f) {
        std::array<float, 12> m{};
        m[0] = s, m[4] = s, m[8] = 1.0f, m[9] = x, m[10] = y;
        return m;
    };
    const auto ours = at(400, -300);
    CHECK_FALSE(FooterKeysClash(ours.data(), 120, 40, at(250, -300).data()));   // (beside "Back": 150 apart)
    CHECK_FALSE(FooterKeysClash(ours.data(), 120, 40, at(400, -200).data()));   // (another row)
    CHECK(FooterKeysClash(ours.data(), 120, 40, at(400, -300).data()));         // (on it: the same place)
    CHECK(FooterKeysClash(ours.data(), 120, 40, at(300, -310).data()));         // (within its width)
    // (scaled: the width is the drawn one)
    CHECK(FooterKeysClash(at(400, -300, 2.0f).data(), 120, 40, at(250, -300).data()));
    // Not trusted (no size, no scale, not finite): hidden, 0.12.0's footer.
    CHECK(FooterKeysClash(ours.data(), 0, 40, at(250, -300).data()));
    CHECK(FooterKeysClash(ours.data(), 120, 40, at(250, -300, 0.0f).data()));
    auto bad = at(250, -300);
    bad[9] = std::nanf("");
    CHECK(FooterKeysClash(ours.data(), 120, 40, bad.data()));
    CHECK(kGuideCheckFrames >= 2);
}

TEST_CASE("pause tab (row 355 b): a Map pane MapType keys is not shown again once the Map is the HUD's minimap") {
    // rc8 hand shot 12: the - menu closed from co-op's tab with B; the Map had become the minimap (MapType hid its
    // N_LocalMap_00 and BG_00) before our give-back showed the parchment again over play, until MINUS.
    CHECK(MapPaneGiveBack(true, false, false));    // (not MapType's: back as it was)
    CHECK(MapPaneGiveBack(true, true, true));      // (MapType's, the Map still the pause page: back)
    CHECK_FALSE(MapPaneGiveBack(true, true, false));   // (MapType's, the minimap now: left to the game)
    CHECK_FALSE(MapPaneGiveBack(false, false, true));  // (hidden before ours: stays hidden)
    CHECK_FALSE(MapPaneGiveBack(false, true, true));
}

TEST_CASE("pause tab (row 364): the Map screen made again with another layout: its old panes are never written") {
    // A scene load from co-op's tab (Join, Resync, Teleport) while ours hid the Map page: the HUD screen is made again;
    // the old layout's panes went with it, so the give-back must not write to them.
    CHECK_FALSE(MapOldPanesTouched(0x1000, 0x2000, false));   // (another layout)
    CHECK_FALSE(MapOldPanesTouched(0x1000, 0x2000, true));    // (another layout, even at an opening)
    CHECK_FALSE(MapOldPanesTouched(0, 0x2000, false));        // (none known yet)
    CHECK(MapOldPanesTouched(0x1000, 0x1000, true));          // (the same screen opening again: row 295's look-up)
    CHECK_FALSE(MapOldPanesTouched(0x1000, 0x1000, false));   // (no change at all: nothing to look up)
}

TEST_CASE("pause tab (row 355 c): a value box's own bit is the first opening's, not the bit we set later") {
    // rc8 hand shot 16 (join): the Mods tab hid lines 1 and 2's value boxes (lines without a value); at the next
    // opening the page was looked up again and read those hidden bits as the layout's: Join's Host and Players lines
    // never showed their values.
    auto seen = NoneSeen<2>();
    CHECK(seen[1][0] == -1);
    CHECK(LayoutOwnShown(&seen[1][0], true));    // (first opening: the layout shows it)
    CHECK(LayoutOwnShown(&seen[1][0], false));   // (later: hidden by us, still the layout's own "shown")
    CHECK_FALSE(LayoutOwnShown(&seen[1][1], false));   // (a box the layout hides stays the layout's "hidden")
    CHECK_FALSE(LayoutOwnShown(&seen[1][1], true));
}

TEST_CASE("pause tab (row 357): no tab's word runs under a neighbour's lit box") {
  // rc11 hand shot 06-minus-map-tabs-A, in px at 1280 (step 153, the lit box as wide): Characters 105, Key Items 95,
  // Threads of Time 150, Map 45, Multiplayer 110, Lobby 60, Mods 55. Packed by widths, Map sat 128 (later 114)
  // from Threads: its lit box began 51 right of Threads' centre, the word's half is 75 ("Threads of T").
  const std::vector<float> w = {105.0f, 95.0f, 150.0f, 45.0f, 110.0f, 60.0f, 55.0f};
  const float step = 153.0f;
  const std::vector<float> x = TabRowX(0.0f, step, 4, static_cast<int>(w.size()));
  REQUIRE(x.size() == w.size());
  for (std::size_t i = 1; i < x.size(); ++i) {
    // (either lit: the other's word ends before the box's edge)
    CHECK(x[i] - step / 2 >= x[i - 1] + w[i - 1] / 2);
    CHECK(x[i - 1] + step / 2 <= x[i] - w[i] / 2);
  }
  // centred where the game's four were
  CHECK((x.front() + x.back()) / 2 == doctest::Approx(3 * step / 2));
}

TEST_CASE("pause tab (row 357): the randomizer's preset names show whole on the Mods list") {
  // rc11 hand shots 09-rando-*: "< Full shuffl...", "Open areas,...": the value was cut at 16 letters.
  for (const char* name : {"Full shuffle (all open)", "Open areas, fast fortress", "Open world", "Keysanity"}) {
    CoopPauseMenu::View v;
    CoopPauseMenu::Row r{"Settings", name, CoopPauseMenu::RowKind::kChoice};
    r.left = r.right = true;
    r.own_value = true;
    v.rows = {r};
    const MenuList ml = MenuLines(v, -1, 0, false, kMenuMost);
    CHECK(ml.lines[1].value == name);   // (whole, between the row's own arrows)
    CHECK(ml.lines[1].arrows);
    r.right = false;                    // (the last choice: the typed "<" form, still whole)
    v.rows = {r};
    CHECK(MenuLines(v, -1, 0, false, kMenuMost).lines[1].value == std::string("< ") + name);
  }
}

// defaults-0130: a drop is tried again with Auto-rejoin off too (coop-options.ini reconnect, on by default): the row
// says so while it tries, and Off again after.
TEST_CASE("pause tab: Auto-rejoin's row shows Trying... while a drop is tried, with the setting off too") {
    SessionView idle;
    idle.version = "Squadala! v0.13.0";
    idle.s.auto_rejoin = false;
    idle.s.rejoining = true;
    std::vector<ListLine> d = DetailLines(idle);
    REQUIRE(d.size() == static_cast<std::size_t>(kListRows));
    CHECK(d[3].name == "Auto-rejoin");
    CHECK(d[3].value == "Trying...");
    idle.s.rejoining = false;
    CHECK(DetailLines(idle)[3].value == "Off");
    idle.s.auto_rejoin = true;
    CHECK(DetailLines(idle)[3].value == "On");
}

TEST_CASE("pause tab: row 429: the lists' names are measured, their values teach the scale (coop_pause_tab_module FitPut)") {
  // every list's row as the module names it (Pa_Coop_00 the browser, Pa_Settings_00, Pa_CoopMinus_00 the - page)
  for (const char* page : {"Pa_Coop_00", "Pa_Settings_00", "Pa_CoopMinus_00"}) {
    const std::string row = std::string(page) + "/Pa_List_03/";
    CHECK(RowNamePane(row + "T_Option_00"));
    CHECK_FALSE(RowValuePane(row + "T_Option_00"));
    CHECK(RowValuePane(row + "T_Text_00"));
    CHECK_FALSE(RowNamePane(row + "T_Text_00"));
  }
  // the buttons (centred: the game keeps their width) and the strip's tabs (another font) neither
  for (const char* p : {"Pa_Settings_00/Pa_Button_02/T_Btn_00", "Pa_Category_04/T_Text_00", "T_Label_00"}) {
    CHECK_FALSE(RowNamePane(p));
    CHECK_FALSE(RowValuePane(p));
  }
  CHECK(kPaneTextWidth == 0x13c);
  CHECK(kPaneTextLeft == 0x134);
  CHECK(kPaneTextHeight == 0x140);
}

// --- design-menu-ux G3a: the - menu's Multiplayer tab draws co-op's menu's tree (3.1, 3.2) ---
namespace {

CoopPauseMenu::Menu TreeMenu(const CoopPauseMenu::Session& s) {
    CoopPauseMenu::Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(s);
    return m;
}

CoopPauseMenu::Session TreeHosting(std::vector<std::string> asking = {}) {
    CoopPauseMenu::Session s;
    s.state = CoopPauseMenu::Session::State::kHosting;
    s.hosting = true;
    s.players = 1;
    s.code = "ABCDE-FGHJK";
    s.code_done = true;
    s.asking = std::move(asking);
    return s;
}

std::vector<std::string> TreeLineNames(const MenuList& ml) {
    std::vector<std::string> out;
    for (std::size_t k = 1; k < ml.lines.size(); ++k) out.push_back(ml.lines[k].name);
    return out;
}

}  // namespace

TEST_CASE("pause tab (design-menu-ux G3a): the Multiplayer tab's buttons are the tree's first page, no Back row") {
    const CoopPauseMenu::Menu solo = TreeMenu({});
    TreeButtons b = TreeRows(solo.view());
    CHECK(b.rows == std::vector<std::string>{"Host a game", "Join a game", "Local co-op", "Customize Link", "Settings"});
    CHECK(b.menu_row == std::array<int, kRows>{0, 1, 2, 3, 4});
    CHECK(b.note.empty());
    for (const std::string& r : b.rows) CHECK(r.size() <= kRowChars);
    const CoopPauseMenu::Menu host = TreeMenu(TreeHosting());
    b = TreeRows(host.view());
    CHECK(b.rows == std::vector<std::string>{"Your game", "Invite a friend", "Local co-op", "Customize Link", "Settings"});
    // A note on the first page (a failed Host's why): not a button; the buttons' menu rows step over it; the help has it.
    CoopPauseMenu::View v = solo.view();
    CoopPauseMenu::Row note;
    note.kind = CoopPauseMenu::RowKind::kNote;
    note.name = "Hosting did not work.";
    v.rows.insert(v.rows.begin(), note);
    b = TreeRows(v);
    CHECK(b.rows.front() == "Host a game");
    CHECK(b.menu_row == std::array<int, kRows>{1, 2, 3, 4, 5});
    CHECK(b.note == "Hosting did not work.");
    // More rows than buttons: the first five; an empty page: no buttons.
    v.rows.push_back(v.rows.back());
    CHECK(TreeRows(v).menu_row.back() == 5);
    b = TreeRows(CoopPauseMenu::View{});
    CHECK(b.rows == std::vector<std::string>(kRows));
    CHECK(b.menu_row == std::array<int, kRows>{-1, -1, -1, -1, -1});
}

// A293: TreeRows drops what comes after the fifth row, so the first page never has more, whatever shows.
TEST_CASE("pause tab: every row of the Multiplayer tab's first page has a button (A293)") {
    CoopPauseMenu::Session over;   // (out of the game, still in the friend's save)
    over.title_row = true;
    for (const CoopPauseMenu::Session& s : {CoopPauseMenu::Session{}, over, TreeHosting()}) {
        for (const bool model : {false, true}) {
            CAPTURE(s.title_row);
            CAPTURE(model);
            CoopPauseMenu::Menu m = TreeMenu(s);
            if (model) m.SetModels({"SSLink"}, "");
            CoopPauseMenu::Menu::ReportState report;   // (Report a problem: Settings' row, no button of its own)
            report.here = true;
            m.SetReport(report);
            const auto page = m.view().rows;
            const auto rows = TreeRows(m.view()).rows;
            const auto has = [&rows](const char* row) { return std::find(rows.begin(), rows.end(), row) != rows.end(); };
            CHECK(page.size() <= static_cast<std::size_t>(kRows));
            CHECK(has("Settings"));
            CHECK(has("Local co-op"));
            CHECK(has("Title screen") == s.title_row);
            CHECK(has("Customize Link") == !s.title_row);
        }
    }
    // Beside Title screen, Customize Link is on Settings > You, and Back from it goes there.
    CoopPauseMenu::Menu m = TreeMenu(over);
    m.Open(CoopPauseMenu::Page::kSetYou);
    const auto you = m.view().rows;
    CHECK(std::any_of(you.begin(), you.end(), [](const CoopPauseMenu::Row& r) { return r.name == "Customize Link"; }));
    m.Open(CoopPauseMenu::Page::kCustomize);
    REQUIRE(m.page() == CoopPauseMenu::Page::kCustomize);
    m.Press(CoopPauseMenu::Input::kBack);
    CHECK(m.page() == CoopPauseMenu::Page::kSetYou);
    CoopPauseMenu::Menu plain = TreeMenu({});
    plain.Open(CoopPauseMenu::Page::kCustomize);
    plain.Press(CoopPauseMenu::Input::kBack);
    CHECK(plain.page() == CoopPauseMenu::Page::kMain);
}

TEST_CASE("pause tab (design-menu-ux G3a): the list is the page of the button under the cursor, the page A opens") {
    for (const CoopPauseMenu::Session& s : {CoopPauseMenu::Session{}, TreeHosting()}) {
        const CoopPauseMenu::Menu m = TreeMenu(s);
        const TreeButtons b = TreeRows(m.view());
        for (int k = 0; k < kRows; ++k) {
            CAPTURE(k);
            const int row = b.menu_row[static_cast<std::size_t>(k)];
            REQUIRE(row >= 0);
            const CoopPauseMenu::View child = m.Child(static_cast<std::size_t>(row));
            REQUIRE_FALSE(child.rows.empty());   // (every button opens a page: its preview is never empty)
            const MenuList preview = MenuLines(child, -1, 0, false, kMenuMost);
            CHECK(preview.picked == -1);   // (a preview: nothing picked until the list has the pad)
            const bool pickable =
                std::any_of(preview.selectable.begin(), preview.selectable.end(), [](bool on) { return on; });
            // Local co-op off a PC that can start its games (LocalGames not offered): the page is the steps by hand, notes
            // only (3.2: notes are never selectable), so A / Right leave the pad on the buttons (the pad test below).
            // Every other button's page has a row to pick.
            const bool notes_only = b.rows[static_cast<std::size_t>(k)] == "Local co-op";
            CHECK(pickable == !notes_only);
            // A (or Right): the menu's row decided on its first page: the same page, the cursor on its first row
            CoopPauseMenu::Menu entered = m;
            entered.Select(static_cast<std::size_t>(row));
            entered.Press(CoopPauseMenu::Input::kDecide);
            REQUIRE(entered.page() != CoopPauseMenu::Page::kMain);
            const MenuList in = MenuLines(entered.view(), -1, 0, true, kMenuMost);
            CHECK(TreeLineNames(in) == TreeLineNames(preview));
            if (notes_only) {
                CHECK(in.picked == -1);
            } else {
                CHECK(in.picked >= 0);
                CHECK(in.selectable[static_cast<std::size_t>(in.picked + 1)]);
            }
            // B from that page: the first page again (the module gives the buttons the pad then: TreeFollow)
            entered.Press(CoopPauseMenu::Input::kBack);
            CHECK(entered.page() == CoopPauseMenu::Page::kMain);
        }
    }
    // Hosting and somebody asks: the tab opens on button 1, Your game, whose page starts with who asks (under the cursor)
    const CoopPauseMenu::Menu asked = TreeMenu(TreeHosting({"Saria"}));
    const TreeButtons b = TreeRows(asked.view());
    CHECK(b.rows[0] == "Your game");
    const CoopPauseMenu::View yours = asked.Child(static_cast<std::size_t>(b.menu_row[0]));
    REQUIRE_FALSE(yours.rows.empty());
    CHECK(yours.rows[0].name == "Saria asks to join");
    CHECK(yours.selected == 0);
    // A PC that can start its games (LocalGames offered): Local co-op's page has rows to pick, Start the games among
    // them, and A puts the cursor on its first pickable row
    CoopPauseMenu::Menu offered = TreeMenu({});
    CoopPauseMenu::LocalGames local;
    local.offered = true;
    offered.SetLocal(local);
    const TreeButtons ob = TreeRows(offered.view());
    REQUIRE(ob.rows[2] == "Local co-op");
    const std::size_t local_row = static_cast<std::size_t>(ob.menu_row[2]);
    const CoopPauseMenu::View lv = offered.Child(local_row);
    CHECK(std::any_of(lv.rows.begin(), lv.rows.end(),
                      [](const CoopPauseMenu::Row& r) { return r.name == "Start the games"; }));
    const MenuList lp = MenuLines(lv, -1, 0, false, kMenuMost);
    CHECK(lp.picked == -1);
    CHECK(std::any_of(lp.selectable.begin(), lp.selectable.end(), [](bool on) { return on; }));
    const std::vector<std::string> lnames = TreeLineNames(lp);
    offered.Select(local_row);
    offered.Press(CoopPauseMenu::Input::kDecide);
    REQUIRE(offered.page() == CoopPauseMenu::Page::kLocal);
    const MenuList lin = MenuLines(offered.view(), -1, 0, true, kMenuMost);
    CHECK(TreeLineNames(lin) == lnames);
    REQUIRE(lin.picked >= 0);
    // (design-menu-ux appendix G3c: Start the games is the preview's first row and the entered page's picked row)
    REQUIRE_FALSE(lnames.empty());
    CHECK(lnames[0] == "Start the games");
    CHECK(lin.lines[static_cast<std::size_t>(lin.picked + 1)].name == "Start the games");
    CHECK(lin.selectable[static_cast<std::size_t>(lin.picked + 1)]);
    for (int j = 0; j < lin.picked; ++j) CHECK_FALSE(lin.selectable[static_cast<std::size_t>(j + 1)]);
}

// TreeRows drops what comes after the fifth row: Report a problem was the fifth, and Settings had no button.
TEST_CASE("pause tab: Report a problem takes no button of the Multiplayer tab: Settings keeps its own") {
    for (const CoopPauseMenu::Session& s : {CoopPauseMenu::Session{}, TreeHosting()}) {
        CoopPauseMenu::Menu m = TreeMenu(s);
        const auto before = TreeRows(m.view()).rows;
        CoopPauseMenu::Menu::ReportState report;
        report.here = true;
        for (const char* with : {"", "Zelda"}) {   // (its own row, or the one for another player's report)
            report.with = with;
            m.SetReport(report);
            const auto rows = TreeRows(m.view()).rows;
            CHECK(rows == before);
            CHECK(std::find(rows.begin(), rows.end(), "Settings") != rows.end());
        }
    }
}

// More than five rows to pick on the first page: TreeRows drops the last, which is Settings.
TEST_CASE("pause tab: Settings has its button with a custom model, a report and the Title screen row, and no row is dropped") {
    CoopPauseMenu::Session left, guest;   // (out of a friend's game, still in their save; in a friend's game)
    left.title_row = true;
    guest.state = CoopPauseMenu::Session::State::kJoined;
    guest.players = 2;
    for (const CoopPauseMenu::Session& s : {CoopPauseMenu::Session{}, left, TreeHosting(), TreeHosting({"Zelda"}), guest}) {
        for (const char* worn : {"", "SSLink"}) {   // (the model chosen is worn, or waits for a restart)
            for (const bool model : {false, true}) {
                CAPTURE(s.title_row);
                CAPTURE(s.hosting);
                CAPTURE(model);
                CoopPauseMenu::Menu m = TreeMenu(s);
                if (model) m.SetModels({"SSLink"}, worn);
                CoopPauseMenu::Menu::ReportState report;
                report.here = true;
                m.SetReport(report);
                std::vector<std::string> buttons;
                for (const std::string& b : TreeRows(m.view()).rows) {
                    if (!b.empty()) buttons.push_back(b);
                }
                std::vector<std::string> page;
                for (const CoopPauseMenu::Row& r : m.view().rows) page.push_back(r.name);
                CHECK(buttons == page);
                CHECK(buttons.back() == "Settings");
                const auto on = [&m](CoopPauseMenu::Page p, const char* name) {
                    m.Open(p);
                    const auto rows = m.view().rows;
                    return std::any_of(rows.begin(), rows.end(), [name](const CoopPauseMenu::Row& r) { return r.name == name; });
                };
                CHECK(on(CoopPauseMenu::Page::kSetYou, "Model") == model);
                CHECK(on(CoopPauseMenu::Page::kSetYou, "Customize Link") == s.title_row);
                CHECK(on(CoopPauseMenu::Page::kSettings, "Report a problem"));
            }
        }
    }
}

TEST_CASE("pause tab (design-menu-ux G3a): Left in the list goes to the buttons only on a row Left does not change") {
    CoopPauseMenu::View v;
    v.rows.resize(4);
    v.rows[0].kind = CoopPauseMenu::RowKind::kAction;
    v.rows[1].kind = CoopPauseMenu::RowKind::kChoice;
    v.rows[2].kind = CoopPauseMenu::RowKind::kToggle;
    v.rows[3].kind = CoopPauseMenu::RowKind::kNote;
    v.selected = 0;
    CHECK(TreeLeftLeaves(v));
    v.selected = 1;
    CHECK_FALSE(TreeLeftLeaves(v));   // (the choice's own Left)
    v.selected = 2;
    CHECK_FALSE(TreeLeftLeaves(v));   // (the switch's)
    v.selected = 3;
    CHECK(TreeLeftLeaves(v));
    v.selected = -1;
    CHECK(TreeLeftLeaves(v));
    v.selected = 0, v.typing = true;
    CHECK_FALSE(TreeLeftLeaves(v));   // (typing: the field's)
    CHECK(MenuTabPage(kTabTree) == CoopPauseMenu::Page::kMain);
}

TEST_CASE("pause tab (design-menu-ux G3a): the tree's pad: Right / A in, B one page back, L / R out, button 1 on opening") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    const auto press = [&](std::uint64_t b) {
        p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
        p.OnPad(b, now + 2), p.OnPad(0, now + 4);
        now += 10;
    };
    press(kPadR);
    REQUIRE(p.MinusTab() == 0);
    const auto set = [&] {   // (what MinusWords sets for the tree: five buttons, co-op's menu's page on the list)
        p.SetMinusRows(0b11111);
        p.SetMinusLines(0b110, true);
        p.SetMinusRawBackKeeps(true);
    };
    set();
    CHECK(p.MinusRow() == 0);
    press(kPadDown), press(kPadDown);
    CHECK(p.MinusRow() == 2);
    CHECK_FALSE(p.MinusInList());   // (Up / Down on the buttons: the list shows that button's page, no pad)
    // Right: into the list; its moves are the menu's
    press(kPadRight);
    CHECK(p.MinusInList());
    (void)p.TakeMinusMoves();
    press(kPadDown), press(kPadLeft), press(kPadA);
    CHECK(p.TakeMinusMoves() == (Page::kMinusMoveDown | Page::kMinusMoveLeft | Page::kMinusMoveA));
    CHECK(p.MinusRow() == 2);   // (the buttons' cursor stays)
    // B: the menu's Back, one page; the list keeps the pad until the module sees the first page (MinusLeaveList)
    press(kPadB);
    CHECK(p.TakeMinusListBack());
    CHECK(p.MinusInList());
    p.MinusLeaveList();
    CHECK_FALSE(p.MinusInList());
    CHECK(p.TakeMinusMoves() == 0u);
    CHECK(p.MinusRow() == 2);
    // A on a button: that button (the module opens its page and gives the list the pad)
    press(kPadA);
    CHECK(p.TakeMinusDecide() == 2);
    // R / L from the list: another tab, on its buttons; back on Multiplayer: button 1 again (nothing remembered)
    press(kPadRight);
    REQUIRE(p.MinusInList());
    press(kPadR);
    CHECK(p.MinusTab() == 1);
    CHECK_FALSE(p.MinusInList());
    press(kPadL);
    CHECK(p.MinusTab() == 0);
    set();
    CHECK(p.MinusRow() == 0);
    CHECK_FALSE(p.MinusInList());
    // Without the tree's rule (Co-op settings' list): B gives the buttons the pad at once, as before
    p.SetMinusRawBackKeeps(false);
    press(kPadRight);
    REQUIRE(p.MinusInList());
    press(kPadB);
    CHECK(p.TakeMinusListBack());
    CHECK_FALSE(p.MinusInList());
    // B on the buttons: the game's (the menu closes): not ours
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    CHECK((p.OnPad(kPadB, now + 2) & kPadB) != 0);
    p.OnPad(0, now + 4);
    now += 10;
    // A notes-only page (Local co-op without LocalGames offered): Right does nothing, A is the button's but the list
    // does not take the pad (MinusDecide's MinusEnterList: nothing to pick), the buttons keep it
    p.SetMinusRawBackKeeps(true);
    p.SetMinusLines(0, true);
    press(kPadDown), press(kPadDown);
    REQUIRE(p.MinusRow() == 2);
    press(kPadRight);
    CHECK_FALSE(p.MinusInList());
    press(kPadA);
    CHECK(p.TakeMinusDecide() == 2);
    p.MinusEnterList();
    CHECK_FALSE(p.MinusInList());
    CHECK(p.MinusRow() == 2);
}

TEST_CASE("pause tab (design-menu-ux G3a): Your game's Players row shows the Lobby tab as R would") {
    Page p = UsablePage();
    p.SetMinusTabsUsable(true);
    std::uint64_t now = 1000;
    p.MinusShowTab(1);   // (no tab of ours shows: nothing)
    CHECK(p.MinusTab() == -1);
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now);
    p.OnPad(kPadR, now + 2), p.OnPad(0, now + 4);
    REQUIRE(p.MinusTab() == 0);
    (void)p.TakeStripSound();
    (void)p.MinusTabChanged();
    p.SetMinusRows(0b11111);
    p.SetMinusLines(0b10, true);
    p.MinusEnterList();
    REQUIRE(p.MinusInList());
    p.MinusShowTab(1);
    CHECK(p.MinusTab() == 1);
    CHECK_FALSE(p.MinusInList());
    CHECK(p.MinusTabChanged());   // (the module's view back to the tab's rows, then the Let in view it asked for)
    CHECK(std::string(p.TakeStripSound()) == "mc_TabToRight");
    const Page::Do d = p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode), now + 10);
    CHECK(d.minus_lit == 1);
    p.MinusShowTab(1);   // (already there: nothing)
    CHECK(p.TakeStripSound() == nullptr);
    p.MinusShowTab(7);   // (not a tab)
    CHECK(p.MinusTab() == 1);
}

// native-tabs P5 (A10, A11): the mouse finds the line under it from the frame's table (CoopTabLayout::kSlotRects), the
// rects the pack placed the panes by: every shown slot's centre, at 4 window sizes (pixels -> LayoutPoint), is its
// line; a note's slots, the gap between two slots and the column of buttons are none.
TEST_CASE("pause tab: the mouse's line from the frame's table at every window size (native-tabs P5)") {
    std::vector<ListLine> lines(6);
    lines[0].name = "Say something", lines[0].value = "hi";   // (the typed field: FOOT)
    for (int k = 1; k <= 4; ++k) lines[static_cast<std::size_t>(k)].name = std::string("row ") + std::to_string(k);
    const FrameMap m = MapLines(lines, false, false, true);
    for (const auto& [w, h] : std::array<std::pair<int, int>, 4>{{{960, 1032}, {1280, 720}, {1920, 1080}, {3840, 2160}}}) {
        CAPTURE(w);
        int found = 0;
        for (std::size_t s = 0; s < static_cast<std::size_t>(CoopTabLayout::kSlots); ++s) {
            const CoopTabLayout::Rect& r = CoopTabLayout::kSlotRects[s];
            const CoopTabLayout::Px px = CoopTabLayout::WindowPoint(r.x, r.y, w, h);
            const auto [lx, ly] = LayoutPoint(static_cast<int>(px.x), static_cast<int>(px.y), w, h);
            CHECK(FrameLineAt(m.pane_line, m.kind, lx, ly) == m.pane_line[s]);
            if (m.pane_line[s] >= 0) ++found;
        }
        CHECK(found == 5);   // (4 letter rows + the field on FOOT)
    }
    const CoopTabLayout::Rect& a = CoopTabLayout::kSlotRects[0];
    const CoopTabLayout::Rect& b = CoopTabLayout::kSlotRects[1];
    CHECK(FrameLineAt(m.pane_line, m.kind, a.x, (a.Bottom() + b.Top()) / 2.0f) == -1);   // (between two rows)
    CHECK(FrameLineAt(m.pane_line, m.kind, -1330.0f, a.y) == -1);                         // (the buttons' column)
    // A note over slots 1-2: its place is no line; the rows under it are.
    const FrameMap n = MapLines(lines, true, false, false);
    CHECK(FrameLineAt(n.pane_line, n.kind, a.x, a.y) == -1);
    CHECK(FrameLineAt(n.pane_line, n.kind, CoopTabLayout::kSlotRects[2].x, CoopTabLayout::kSlotRects[2].y) == 1);
    // A heading or empty line has no slot (MapLines skips it): never lit, never hit.
    std::vector<ListLine> gap = lines;
    gap[2].name.clear();
    const FrameMap g = MapLines(gap, false, false, false);
    for (std::size_t s = 0; s < static_cast<std::size_t>(CoopTabLayout::kSlots); ++s) {
        CHECK(FrameLineAt(g.pane_line, g.kind, CoopTabLayout::kSlotRects[s].x, CoopTabLayout::kSlotRects[s].y) != 2);
    }
}

// native-tabs P5 (A10): the mouse moved onto a letter row picks it and types nothing; a click (PressKey) types.
TEST_CASE("pause tab: hovering a letter row picks it, typing nothing (native-tabs P5)") {
    Page p = MinusPageOn(990);
    p.OnPad(0, 1016);
    REQUIRE(p.MinusTab() == 0);
    p.HoverKey(2);                                // (not typing: nothing)
    p.StartTyping(0);
    const std::string before = p.Field(0).text();
    p.HoverKey(2);
    CHECK(p.TypingKey() == 2);
    CHECK(p.Field(0).text() == before);
    p.HoverKey(99);                               // (no such row: the pick stays)
    CHECK(p.TypingKey() == 2);
    p.PressKey(2);
    CHECK(p.Field(0).text().size() == before.size() + 1);
}

// L6: a "Players" press from the Squadala window just after the - menu closed: the tree is not up (the caller tells the
// player where the Lobby is), not taken as the tree's for 500 ms and answered by nothing (the old stamp was kept).
TEST_CASE("pause tab: the tree is up only while the pad's last read showed it (L6)") {
    std::uint64_t stamp = 0;
    CHECK_FALSE(TreeSeenUp(stamp, 1000));
    stamp = TreeSeenStamp(true, 1000);
    CHECK(TreeSeenUp(stamp, 1000));
    CHECK(TreeSeenUp(stamp, 1000 + kTreeSeenMs));
    CHECK_FALSE(TreeSeenUp(stamp, 1001 + kTreeSeenMs));   // (the pad not read since: a load)
    stamp = TreeSeenStamp(false, 1016);                    // (the - menu shut at the next read)
    CHECK_FALSE(TreeSeenUp(stamp, 1020));
    CHECK_FALSE(TreeSeenUp(stamp, 1100));
    CHECK(TreeSeenStamp(true, 0) != 0);                    // (a clock at 0 still stamps "shown")
}

// fix-emerald-menu-stuck-0141: the Key Items open performance an event opens the - menu for closes only at step 6
// (SeqQueryIsClosableMinusMenuByBbutton). Each change is said once; a step stuck below 6 for kPerformanceStuckMs is set
// to 6 only when B or A is pressed, at most once per stuck spell.
TEST_CASE("pause tab: the Key Items open performance: said per step, unstuck only when stuck and pressed (#emerald)") {
    using CoopPauseTab::PerformanceAct;
    CoopPauseTab::PerformanceWatch w;
    CHECK(CoopPauseTab::PerformanceNext(w, false, -1, true, 1000) == PerformanceAct::kNone);   // (no performance)
    CHECK(CoopPauseTab::PerformanceNext(w, true, 0, false, 1000) == PerformanceAct::kSay);     // it began
    CHECK(CoopPauseTab::PerformanceNext(w, true, 1, false, 1500) == PerformanceAct::kSay);     // each step said
    CHECK(CoopPauseTab::PerformanceNext(w, true, 1, false, 1600) == PerformanceAct::kNone);    // once
    // A press before the step is stuck long enough: nothing (the original game's performance takes a few seconds).
    CHECK(CoopPauseTab::PerformanceNext(w, true, 1, true, 1500 + CoopPauseTab::kPerformanceStuckMs - 1) ==
          PerformanceAct::kNone);
    // Stuck long enough but no press: nothing (the player's B or A asks for it).
    CHECK(CoopPauseTab::PerformanceNext(w, true, 1, false, 1500 + CoopPauseTab::kPerformanceStuckMs) ==
          PerformanceAct::kNone);
    CHECK(CoopPauseTab::PerformanceNext(w, true, 1, true, 1500 + CoopPauseTab::kPerformanceStuckMs) ==
          PerformanceAct::kUnstick);
    // Once per stuck spell: the next press right after does nothing.
    CHECK(CoopPauseTab::PerformanceNext(w, true, 1, true, 1501 + CoopPauseTab::kPerformanceStuckMs) ==
          PerformanceAct::kNone);
    // The written 6 is read back: said; at 6 nothing more is done (B or A closes it in the game's own way).
    CHECK(CoopPauseTab::PerformanceNext(w, true, CoopPauseTab::kPerformanceDone, false, 20000) == PerformanceAct::kSay);
    CHECK(CoopPauseTab::PerformanceNext(w, true, CoopPauseTab::kPerformanceDone, true, 99000) == PerformanceAct::kNone);
    // Its end said once, then nothing.
    CHECK(CoopPauseTab::PerformanceNext(w, false, -1, false, 99100) == PerformanceAct::kSay);
    CHECK(CoopPauseTab::PerformanceNext(w, false, -1, true, 99200) == PerformanceAct::kNone);
    // An unreadable step (-1) is never written, however long.
    CoopPauseTab::PerformanceWatch u;
    CHECK(CoopPauseTab::PerformanceNext(u, true, -1, false, 0) == PerformanceAct::kSay);
    CHECK(CoopPauseTab::PerformanceNext(u, true, -1, true, 60000) == PerformanceAct::kNone);
    // A step that keeps moving is never written.
    CoopPauseTab::PerformanceWatch g;
    std::uint64_t t = 0;
    for (int step = 0; step <= CoopPauseTab::kPerformanceDone; ++step, t += 1500) {
        CHECK(CoopPauseTab::PerformanceNext(g, true, step, true, t) == PerformanceAct::kSay);
    }
}

TEST_CASE("pause tab: a sound whose game call could not be made is kept for the next update, once") {
    Page p = LongshotPage();
    OnSystem(p, 1000);
    Open(p, 1032);
    const char* s = p.TakePagesSound();
    REQUIRE(s != nullptr);
    p.KeepPagesSound(s);   // (row 777: no call ran, nothing played)
    CHECK(std::string(p.TakePagesSound()) == "button_decide");
    CHECK(p.TakePagesSound() == nullptr);
    p.Sound("button_on");   // (a newer press since: that one plays, the kept one does not too)
    p.KeepPagesSound("button_decide");
    CHECK(std::string(p.TakePagesSound()) == "button_on");
    CHECK(p.TakePagesSound() == nullptr);
    p.KeepStripSound("mc_TabToRight");
    CHECK(std::string(p.TakeStripSound()) == "mc_TabToRight");
    CHECK(p.TakeStripSound() == nullptr);
}

// build-trial-again-reask-0144 (fault 15b): the drive to the title (ToTitleDrive), replayed from the tester's log
// (keep-ip21-again-title-twice): the question answered, the game's own trip slow, a second ask, the title held by its
// event, the loads, the arena.
namespace {
using Drive = CoopPauseTab::ToTitleDrive;
Drive::In Walk(std::uint64_t now) {   // (the pause menu up on System, the cursor on Title Screen)
    Drive::In in;
    in.now = now;
    in.seen = in.open = in.on_system = in.on_title_button = true;
    return in;
}
Drive::In Quiet(std::uint64_t now, bool title = false, bool event = false, bool map_change = false) {
    Drive::In in;
    in.now = now;
    in.title = title, in.event = event, in.map_change = map_change, in.underway = map_change;
    return in;
}
// Walked to the question and answered at the end; returns the time.
std::uint64_t Answer(Drive& d, std::uint64_t now) {
    for (int i = 0; i < 10 && d.Phase() == 1; ++i, now += 50) d.Step(Walk(now));
    REQUIRE(d.Phase() == 2);
    d.Answered(now, true);
    return now;
}
}  // namespace

TEST_CASE("build-trial-again-reask-0144 T1: a slow title after the answer: no second ask, nothing pressed after it") {
    Drive d;
    std::uint64_t now = 100000;
    REQUIRE(d.Ask(now));
    now = Answer(d, now);
    CHECK(d.Phase() == 3);
    for (int i = 0; i < 62; ++i, now += 50) d.Step(Quiet(now));   // 3.1 s: the game's trip, no title yet
    const bool second = d.Ask(now);   // (the trial's AskTitleAgain: GoingToTitle false before)
    CHECK_FALSE(second);
    CHECK(d.Phase() == 3);
    for (int i = 0; i < 100; ++i, now += 50) d.Step(Quiet(now, true, true));   // the title, its event
    CHECK(d.Phase() == 0);
    CHECK(d.End() == CoopPauseTab::ToTitleEnd::arrived);
    int pressed = 0;
    for (int i = 0; i < 200; ++i, now += 50) {   // the loads (map changes), then the arena's wave 1
        if (d.Phase() == 0) continue;
        const auto out = d.Step(Quiet(now, false, false, i < 100));
        if (out.tap != Drive::Tap::over && out.tap != Drive::Tap::hold && out.tap != Drive::Tap::none) ++pressed;
    }
    CHECK(pressed == 0);
    CHECK(d.Phase() == 0);
}

TEST_CASE("build-trial-again-reask-0144 T2: the title up while an event holds: the way there is over") {
    Drive d;
    std::uint64_t now = 5000;
    REQUIRE(d.Ask(now));
    auto out = d.Step(Quiet(now += 50, false, true));
    CHECK(out.tap == Drive::Tap::hold);
    out = d.Step(Quiet(now += 50, true, true));
    CHECK(out.tap == Drive::Tap::over);
    CHECK(out.line == Drive::Line::title_up);
    CHECK(d.Phase() == 0);
    CHECK(d.End() == CoopPauseTab::ToTitleEnd::arrived);
    // answered, the title inside 3 s: over at the title, as today
    REQUIRE(d.Ask(now += 50));
    now = Answer(d, now);
    d.Step(Quiet(now += 1000));
    CHECK(d.Phase() == 3);
    out = d.Step(Quiet(now += 50, true));
    CHECK(d.Phase() == 0);
    CHECK(d.End() == CoopPauseTab::ToTitleEnd::arrived);
}

TEST_CASE("build-trial-again-reask-0144 T3: Cancel drops a drive on the way to the question, never an answered one") {
    Drive d;
    std::uint64_t now = 5000;
    CHECK_FALSE(d.Cancel());
    REQUIRE(d.Ask(now));
    CHECK(d.Cancel());
    CHECK(d.Phase() == 0);
    CHECK(d.End() == CoopPauseTab::ToTitleEnd::dropped);
    REQUIRE(d.Ask(now += 50));
    d.Step(Walk(now += 50));
    d.Step(Walk(now += 200));
    REQUIRE(d.Phase() == 2);
    CHECK(d.Cancel());
    CHECK(d.Phase() == 0);
    REQUIRE(d.Ask(now += 50));
    now = Answer(d, now);
    CHECK_FALSE(d.Cancel());
    CHECK(d.Phase() == 3);
    CHECK(d.End() == CoopPauseTab::ToTitleEnd::running);
}

TEST_CASE("build-trial-again-reask-0144 T4: an answer not taken walks again, an answered title that never comes gives up") {
    Drive d;
    std::uint64_t now = 5000;
    REQUIRE(d.Ask(now));
    for (int i = 0; i < 10 && d.Phase() == 1; ++i, now += 50) d.Step(Walk(now));
    REQUIRE(d.Phase() == 2);
    d.Answered(now, false);   // (it did not take it)
    CHECK(d.Phase() == 1);
    now = Answer(d, now);
    REQUIRE(d.Phase() == 3);
    for (int i = 0; i < 200; ++i, now += 50) d.Step(Quiet(now, false, false, true));   // 10 s of a load: not counted
    for (int i = 0; i < 380; ++i, now += 50) d.Step(Quiet(now));                       // 19 s
    CHECK(d.Phase() == 3);
    Drive::Out out;
    for (int i = 0; i < 40 && d.Phase() == 3; ++i, now += 50) out = d.Step(Quiet(now));
    CHECK(d.Phase() == 0);
    CHECK(out.line == Drive::Line::answered_no_title);
    CHECK(d.End() == CoopPauseTab::ToTitleEnd::left_no_title);
}

// fix-trial-title-answered-stuck-0144: gave_up means the game is still in play (a new ask walks the menu again);
// an answer the game took whose title never comes is left_no_title (the game is leaving: never asked again).
TEST_CASE("fix-trial-title-answered-stuck-0144: phase 3 over kAnsweredMaxMs ends left_no_title, phases 1-2 end gave_up") {
    Drive::Out out;
    {   // phase 1: the menu never comes
        Drive d;
        std::uint64_t now = 5000;
        REQUIRE(d.Ask(now));
        for (int i = 0; i < 2000 && d.Phase() != 0; ++i, now += 50) out = d.Step(Quiet(now));
        CHECK(out.line == Drive::Line::given_up);
        CHECK(d.End() == CoopPauseTab::ToTitleEnd::gave_up);
    }
    {   // phase 2: Title Screen pressed, the question never comes
        Drive d;
        std::uint64_t now = 5000;
        REQUIRE(d.Ask(now));
        for (int i = 0; i < 10 && d.Phase() == 1; ++i, now += 50) d.Step(Walk(now));
        REQUIRE(d.Phase() == 2);
        for (int i = 0; i < 2000 && d.Phase() != 0; ++i, now += 50) out = d.Step(Quiet(now));
        CHECK(out.line == Drive::Line::given_up);
        CHECK(d.End() == CoopPauseTab::ToTitleEnd::gave_up);
    }
    {   // phase 3: answered, the game's own way never ends
        Drive d;
        std::uint64_t now = 5000;
        REQUIRE(d.Ask(now));
        now = Answer(d, now);
        const std::uint64_t answered = now;
        for (int i = 0; i < 2000 && d.Phase() != 0; ++i, now += 50) out = d.Step(Quiet(now));
        CHECK(out.line == Drive::Line::answered_no_title);
        CHECK(d.End() == CoopPauseTab::ToTitleEnd::left_no_title);
        CHECK(now - answered > CoopPauseTab::kAnsweredMaxMs);
        CHECK(now - answered < CoopPauseTab::kAnsweredMaxMs + 200);
    }
}

TEST_CASE("fix-trial-title-answered-stuck-0144 phase 0: the answered-no-title line names the game's state") {
    CoopPauseTab::AnsweredNoTitleState s;
    const std::string none = CoopPauseTab::AnsweredNoTitleLine(s);
    CHECK(none.find("Sequence_IsLoadingBanc off") != std::string::npos);
    CHECK(none.find("pause pages never seen") != std::string::npos);
    CHECK(none.find("LoadingFade_00 not read") != std::string::npos);
    CHECK(none.find("our Link not read") != std::string::npos);
    s.loading = true, s.event_load_waits = true, s.event = true;
    s.pages_ago_ms = 120, s.pages_state = 3, s.page = 4;
    s.menu = "menu", s.world_runs = true;
    s.link = true, s.scene = "KokiriForest_Child", s.x = -46.2f, s.y = 118.4f, s.z = 15.4f;
    CHECK(CoopPauseTab::AnsweredNoTitleLine(s) ==
          "coop: pause tab: back to the title: answered, no title: the game's state: Sequence_IsLoadingBanc on, an "
          "event's map change waits yes, an event runs yes, pause pages seen 120 ms ago (state 3, page 4), menu in front "
          "menu, world runs yes, LoadingFade_00 not read, our Link KokiriForest_Child -46.2 118.4 15.4, actors made in "
          "the last 5 s: not read, title hold: off, taken no");
    s.made_5s = 163, s.title_hold = true, s.title_taken = true;   // (fix-title-stuck-session-world-0144)
    CHECK(CoopPauseTab::AnsweredNoTitleLine(s).find(", actors made in the last 5 s: 163, title hold: on, taken yes") !=
          std::string::npos);
}

TEST_CASE("ToTitleDrive: no answer while the hold is pending, give-up time not spent (fix-title-stuck-session-world-0144)") {
    Drive d;
    REQUIRE(d.Ask(1000));
    d.Step(Quiet(1000));
    // the drive got to the question (phase 2) as the module does: A on System's Title Screen
    std::uint64_t now = 1000;
    for (int i = 0; i < 400 && d.Phase() != 2; ++i) {
        now += 16;
        Drive::In in = Quiet(now);
        in.seen = in.open = in.on_system = in.on_title_button = true;
        d.Step(in);
    }
    REQUIRE(d.Phase() == 2);
    // the hold pending for 5 s of the game's clock: held, no tap, the question's 3 s wait and the give-up not spent
    for (int i = 0; i < 300; ++i) {
        now += 16;
        Drive::In in = Quiet(now);
        in.hold_pending = true;
        const Drive::Out o = d.Step(in);
        CHECK(o.tap == Drive::Tap::hold);
        CHECK(o.hold);
        CHECK(o.line == Drive::Line::none);
    }
    CHECK(d.Phase() == 2);
    // in force: the question still awaited (phase 2), nothing given up
    now += 16;
    const Drive::Out o = d.Step(Quiet(now));
    CHECK_FALSE(o.hold);
    CHECK(o.line == Drive::Line::none);
    CHECK(d.Phase() == 2);
}

// The Characters hop under CoopNavLock (coop_pause_tab_module.cpp OnPad): its L taps only while it runs; the player's
// L, B, Minus and A reach the page again the read after it arrives or gives up.
#include "coop_nav_lock.h"

TEST_CASE("Characters hop: the player's presses wait while it runs, and are theirs right after") {
    using namespace CoopPauseTab;
    const std::uint64_t player = kPadL | kPadB | kPadMinus | kPadA;
    CoopNavLock::Track lock;
    CharactersHop h;
    bool on = true;
    const auto read = [&](bool ours, int lit, std::uint64_t now) {
        std::uint64_t in = player;
        bool held = false;
        lock.Note(on, player, now, &held);
        if (held) in = 0;
        if (on) {
            const HopStep s = CharactersHopNext(h, ours, true, lit, now);
            if (s == HopStep::kTapL) in |= kPadL;
            else if (s != HopStep::kWait) on = false;
        }
        return in;
    };
    CHECK(read(true, 2, 1000) == kPadL);            // (its L)
    CHECK(read(true, 2, 1100) == 0);                // (its gap: none of the player's)
    CHECK(read(false, 2, 1500) == kPadL);
    CHECK(read(false, 0, 2000) == 0);               // (Characters: done this read)
    CHECK_FALSE(on);
    CHECK(read(false, 0, 2016) == player);          // (the next read: the player's)
    CHECK_FALSE(lock.Held(2016));
}

// fix-form-held-rearm-0144 lock-in L3: the stick click held under our - tab stays kept over the menu's close, a B
// press does not give it back; only letting it go does.
TEST_CASE("pause tab: a stick click held under our - tab is kept over the close until let go, B does not free it") {
    constexpr std::uint64_t kLS = 1ull << 4;
    std::uint64_t now = 2000;
    Page p = MinusPageOn(now);
    REQUIRE(p.MinusTab() == 0);
    CHECK(p.OnPad(kLS, now + 10) == 0);                     // (ours shows: not the game's)
    p.OnScreen(Strip(0x9000, 8, kMapCategory, kMinusMode, 3), now + 20);   // the menu closes
    CHECK(p.OnPad(kLS, now + 30) == 0);                     // still held: still kept
    CHECK(p.OnPad(kLS | kPadB, now + 40) == kPadB);         // a B press: the game's, LS still kept
    CHECK(p.OnPad(kLS, now + 50) == 0);
    CHECK(p.OnPad(0, now + 60) == 0);                       // let go
    CHECK(p.OnPad(kLS, now + 70) == kLS);                   // a new press: the game's
}
