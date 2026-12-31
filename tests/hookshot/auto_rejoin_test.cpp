// SPDX-License-Identifier: GPL-3.0-or-later
// Auto-rejoin's planner (hookshot/src/coop_auto_rejoin.h): when the last friend's game is joined again by itself.
#include <doctest/doctest.h>

#include "coop_test_paths.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "coop_auto_rejoin.h"
#include "coop_lobby_game.h"
#include "coop_own_file.h"

using namespace CoopAutoRejoin;

namespace {

Facts IdleOn() {
    Facts f;
    f.enabled = f.code = f.idle = true;
    return f;
}

}  // namespace

TEST_CASE("auto-rejoin: once at the game's start, a few seconds in, with the setting on and a last game kept") {
    Planner p;
    const Facts f = IdleOn();
    CHECK_FALSE(p.Tick(f, 1000));
    CHECK_FALSE(p.Tick(f, 1000 + kStartDelayMs - 1));
    CHECK(p.Tick(f, 1000 + kStartDelayMs));
    CHECK(p.Why() == "at the game's start");
    CHECK_FALSE(p.Tick(f, 1000 + kStartDelayMs + 100));   // (once)
    CHECK_FALSE(p.Tick(f, 100000));
}

TEST_CASE("auto-rejoin: never with the setting off, no last game, or co-op from the game's start") {
    for (int which = 0; which < 3; ++which) {
        Planner p;
        Facts f = IdleOn();
        if (which == 0) f.enabled = false;
        if (which == 1) f.code = false;
        if (which == 2) f.launcher = true;
        for (std::uint64_t t = 1000; t < 100000; t += 500) CHECK_FALSE(p.Tick(f, t));
    }
}

TEST_CASE("auto-rejoin: the player's own Host or Join before the start's moment: no join of its own") {
    Planner p;
    Facts f = IdleOn();
    p.Tick(f, 1000);
    f.player_acted = true;
    f.idle = false;
    CHECK_FALSE(p.Tick(f, 2000));
    f.player_acted = false;
    f.idle = true;   // (the player's join failed: still nothing of ours)
    CHECK_FALSE(p.Tick(f, 1000 + kStartDelayMs + 10));
}

TEST_CASE("auto-rejoin: a dropped connection is tried again, five times, further apart, until it is in") {
    Planner p;
    Facts f = IdleOn();
    p.Tick(f, 1000);
    f.idle = false, f.guest_in = true;   // (in the friend's game)
    CHECK_FALSE(p.Tick(f, 2000));
    f.idle = true, f.guest_in = false;   // (it dropped)
    CHECK_FALSE(p.Tick(f, 10000));
    CHECK_FALSE(p.Tick(f, 10000 + kFirstRetryMs - 1));
    CHECK(p.Tick(f, 10000 + kFirstRetryMs));
    CHECK(p.Why() == "the connection dropped (try 1 of 5)");
    CHECK(p.Retrying());
    std::uint64_t t = 10000 + kFirstRetryMs;
    for (int i = 2; i <= kTries; ++i) {   // (each try failed: idle again)
        CHECK_FALSE(p.Tick(f, t + kRetryMs - 1));
        t += kRetryMs;
        CHECK(p.Tick(f, t));
    }
    CHECK_FALSE(p.Tick(f, t + kRetryMs));   // (five tried: it stops)
    CHECK_FALSE(p.Retrying());
    CHECK_FALSE(p.Tick(f, t + 10 * kRetryMs));
}

TEST_CASE("auto-rejoin: a try that gets in stops the tries, and the player's Leave is not a drop") {
    Planner p;
    Facts f = IdleOn();
    p.Tick(f, 1000);
    f.idle = false, f.guest_in = true;
    p.Tick(f, 2000);
    f.idle = true, f.guest_in = false;
    p.Tick(f, 3000);
    CHECK(p.Tick(f, 3000 + kFirstRetryMs));
    f.idle = false, f.guest_in = true;   // (back in)
    CHECK_FALSE(p.Tick(f, 3000 + kFirstRetryMs + 500));
    CHECK_FALSE(p.Retrying());
    f.idle = true, f.guest_in = false, f.player_left = true;   // (the player left)
    CHECK_FALSE(p.Tick(f, 20000));
    f.player_left = false;
    CHECK_FALSE(p.Tick(f, 20000 + kFirstRetryMs + 1));
    CHECK_FALSE(p.Retrying());
}

TEST_CASE("auto-rejoin: turned off while a drop is tried (and reconnect = off): no more tries") {
    Planner p;
    Facts f = IdleOn();
    p.Tick(f, 1000);
    f.idle = false, f.guest_in = true;
    p.Tick(f, 2000);
    f.idle = true, f.guest_in = false;
    p.Tick(f, 3000);
    f.enabled = false;
    f.reconnect = false;
    CHECK_FALSE(p.Tick(f, 3000 + kFirstRetryMs));
    f.enabled = true;
    CHECK_FALSE(p.Tick(f, 3000 + kFirstRetryMs + kRetryMs));   // (the plan was dropped with the setting)
}

TEST_CASE("auto-rejoin: turned on later in the game, it does not join at once: it waits for a drop") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    for (std::uint64_t t = 1000; t < 60000; t += 500) CHECK_FALSE(p.Tick(f, t));
    f.enabled = true;   // (the page's switch, a minute in)
    for (std::uint64_t t = 60000; t < 120000; t += 500) CHECK_FALSE(p.Tick(f, t));
    f.idle = false, f.guest_in = true;   // (joined by hand, then dropped: that is tried again)
    CHECK_FALSE(p.Tick(f, 120000));
    f.idle = true, f.guest_in = false;
    CHECK_FALSE(p.Tick(f, 121000));
    CHECK(p.Tick(f, 121000 + kFirstRetryMs));
}

TEST_CASE("auto-rejoin: turned on before the start's moment, the start's join is still made") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    CHECK_FALSE(p.Tick(f, 1000));
    f.enabled = true;
    CHECK_FALSE(p.Tick(f, 2000));
    CHECK(p.Tick(f, 1000 + kStartDelayMs));
}

TEST_CASE("auto-rejoin: the host's Kick or ban is not a drop: no join by itself until the player joins") {
    Planner p;
    Facts f = IdleOn();
    std::uint64_t t = 1000;
    CHECK_FALSE(p.Tick(f, t));
    CHECK(p.Tick(f, t += kStartDelayMs));   // (the start's join)
    Facts in = f;
    in.idle = false, in.guest_in = true;
    CHECK_FALSE(p.Tick(in, t += 1000));     // (in the friend's game)
    Facts away = in;
    away.turned_away = true;                // (the host's Kick: refused, still "connected" a moment)
    CHECK_FALSE(p.Tick(away, t += 100));
    away.guest_in = false, away.turned_away = false;
    CHECK_FALSE(p.Tick(away, t += 100));
    for (std::uint64_t end = t + 120000; t < end; t += 500) CHECK_FALSE(p.Tick(f, t));   // (idle: no try at all)
    CHECK_FALSE(p.Retrying());
}

TEST_CASE("auto-rejoin: a refusal while idle after the drop also stops the tries planned") {
    Planner p;
    Facts f = IdleOn();
    std::uint64_t t = 1000;
    CHECK_FALSE(p.Tick(f, t));
    CHECK(p.Tick(f, t += kStartDelayMs));
    Facts in = f;
    in.idle = false, in.guest_in = true;
    CHECK_FALSE(p.Tick(in, t += 1000));
    CHECK_FALSE(p.Tick(f, t += 100));       // (the drop: a try is planned)
    CHECK(p.Retrying());
    Facts away = f;
    away.turned_away = true;                // (the refusal's event came after the disconnect)
    CHECK_FALSE(p.Tick(away, t += 100));
    CHECK_FALSE(p.Retrying());
    for (std::uint64_t end = t + 120000; t < end; t += 500) CHECK_FALSE(p.Tick(f, t));
}

TEST_CASE("auto-rejoin: after a refusal, the player's own Join brings the drop's tries back") {
    Planner p;
    Facts f = IdleOn();
    std::uint64_t t = 1000;
    CHECK_FALSE(p.Tick(f, t));
    CHECK(p.Tick(f, t += kStartDelayMs));
    Facts in = f;
    in.idle = false, in.guest_in = true;
    in.turned_away = true;
    CHECK_FALSE(p.Tick(in, t += 100));     // (kicked)
    Facts acted = f;
    acted.player_acted = true;             // (the player's own Join)
    CHECK_FALSE(p.Tick(acted, t += 1000));
    in.turned_away = false;
    CHECK_FALSE(p.Tick(in, t += 1000));    // (in again)
    CHECK_FALSE(p.Tick(f, t += 100));      // (a real drop now)
    CHECK(p.Retrying());
}

TEST_CASE("auto-rejoin: the relay's 'no host has it' or 'slow down' ends the drop's tries until the player's Join") {
    Planner p;
    Facts f = IdleOn();
    std::uint64_t t = 1000;
    CHECK_FALSE(p.Tick(f, t));
    CHECK(p.Tick(f, t += kStartDelayMs));
    Facts in = f;
    in.idle = false, in.guest_in = true;
    CHECK_FALSE(p.Tick(in, t += 1000));
    CHECK_FALSE(p.Tick(f, t += 100));       // (the host's game went away: a try is planned)
    CHECK(p.Tick(f, t += kFirstRetryMs));   // (try 1: the relay has no host with that code now)
    Facts gone = f;
    gone.relay_no_game = true;
    CHECK_FALSE(p.Tick(gone, t += 2000));
    CHECK_FALSE(p.Retrying());
    int asks = 0;
    for (std::uint64_t end = t + 600000; t < end; t += 500) asks += p.Tick(f, t) ? 1 : 0;
    CHECK(asks == 0);                       // (one ask in all, not five: the relay's limit is not used up)
    Facts acted = f;
    acted.player_acted = true;              // (the player's own Join with a fresh code)
    CHECK_FALSE(p.Tick(acted, t += 100));
    CHECK_FALSE(p.Tick(in, t += 1000));     // (in)
    CHECK_FALSE(p.Tick(f, t += 100));       // (a later drop is tried again)
    CHECK(p.Retrying());
}

TEST_CASE("auto-rejoin: the start's join with a dead code asks the relay once") {
    Planner p;
    Facts f = IdleOn();
    std::uint64_t t = 1000;
    CHECK_FALSE(p.Tick(f, t));
    CHECK(p.Tick(f, t += kStartDelayMs));
    Facts gone = f;
    gone.relay_no_game = true;
    CHECK_FALSE(p.Tick(gone, t += 3000));
    for (std::uint64_t end = t + 600000; t < end; t += 500) CHECK_FALSE(p.Tick(f, t));
}

TEST_CASE("auto-rejoin: the restart's one join (row 281) is not kept when the relay has no game with the code") {
    RestartMark m;
    Facts in = IdleOn();
    in.idle = false, in.guest_in = true;
    CHECK(m.Tick(true, in) == std::optional<bool>(true));
    Facts gone = IdleOn();
    gone.relay_no_game = true;
    CHECK(m.Tick(true, gone) == std::optional<bool>(false));
}

TEST_CASE("auto-rejoin: only the host's choice and hopeless refusals stop it, a full server or a name taken retries") {
    using R = coop::protocol::RefuseReason;
    for (const R r : {R::kicked, R::banned, R::not_let_in, R::bad_password, R::wrong_protocol_version,
                      R::wrong_game_build, R::wrong_coop_version, R::wrong_world, R::mods_differ, R::no_player_key,
                      R::bad_name, R::not_encrypted, R::host_ended}) {   // (host_ended: the host's own stop, defaults-0130)
        CHECK(CoopLobby::StopsRejoin(r));
    }
    for (const R r : {R::server_full, R::name_taken, R::world_not_ready}) {
        CHECK_FALSE(CoopLobby::StopsRejoin(r));
    }
}

TEST_CASE("auto-rejoin: after the restart for the host's randomizer seed (row 281) the start joins once, setting off") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    f.once = true;
    CHECK_FALSE(p.Tick(f, 1000));
    CHECK_FALSE(p.Tick(f, 1000 + kStartDelayMs - 1));
    CHECK(p.Tick(f, 1000 + kStartDelayMs));
    CHECK(p.Why() == "after the restart for the host's randomizer seed");
    CHECK_FALSE(p.Tick(f, 1000 + kStartDelayMs + 100));   // (once)
    // In, then dropped: with the setting and reconnect off it is not tried again (the one join was the restart's).
    Facts in = f;
    in.guest_in = true;
    in.idle = false;
    CHECK_FALSE(p.Tick(in, 20000));
    Facts no_reconnect = f;
    no_reconnect.reconnect = false;
    for (std::uint64_t t = 20500; t < 100000; t += 500) CHECK_FALSE(p.Tick(no_reconnect, t));
    // With the setting on it says the usual why.
    Planner on;
    Facts both = IdleOn();
    both.once = true;
    CHECK(on.Tick(both, 1000 + kStartDelayMs) == false);   // (the first update starts the clock)
    CHECK(on.Tick(both, 1000 + 2 * kStartDelayMs));
    CHECK(on.Why() == "at the game's start");
}

TEST_CASE("auto-rejoin: the restart's one join is never made with no last game, co-op from the start, or the player's own") {
    for (int which = 0; which < 4; ++which) {
        Planner p;
        Facts f = IdleOn();
        f.enabled = false;
        f.once = true;
        if (which == 0) f.code = false;
        if (which == 1) f.launcher = true;
        if (which == 2) f.idle = false;   // (co-op on already: hosting or joining by itself)
        bool any = false;
        for (std::uint64_t t = 1000; t < 100000; t += 500) {
            Facts now = f;
            if (which == 3 && t == 1500) now.player_acted = true;   // (the player's own Join before the moment)
            any = p.Tick(now, t) || any;
        }
        CHECK_FALSE(any);
    }
}

TEST_CASE("auto-rejoin: the restart's one join (row 281) is taken back by the player's choice or when none is due") {
    Facts in = IdleOn();
    in.enabled = false;
    in.idle = false;
    in.guest_in = true;
    const auto marked = [&] {
        RestartMark m;
        CHECK_FALSE(m.Tick(false, in).has_value());
        CHECK(m.Tick(true, in) == std::optional<bool>(true));
        CHECK_FALSE(m.Tick(true, in).has_value());   // (written once)
        return m;
    };
    for (int which = 0; which < 4; ++which) {
        RestartMark m = marked();
        Facts f = in;
        f.guest_in = false;
        f.idle = true;
        if (which == 0) f.player_left = true;
        if (which == 1) f.player_acted = true;   // (Host, or Join of another game)
        if (which == 2) f.turned_away = true;
        CHECK(m.Tick(which != 3, f) == std::optional<bool>(false));   // (3: no restart is due any more)
        Facts after = in;   // out of the game: the old word that it is due does not bring it back
        after.guest_in = false;
        after.idle = true;
        CHECK_FALSE(m.Tick(true, after).has_value());
        CHECK(m.Tick(true, in) == std::optional<bool>(true));   // (in a game again with a restart due: again)
    }
    // A drop alone (the client tries again by itself) changes nothing while the restart is still due.
    RestartMark dropped = marked();
    Facts out = in;
    out.guest_in = false;
    CHECK_FALSE(dropped.Tick(true, out).has_value());
    // Never with no last game kept, or co-op from the game's start.
    for (const bool launcher : {false, true}) {
        RestartMark m;
        Facts f = in;
        (launcher ? f.launcher : f.code) = launcher;
        CHECK_FALSE(m.Tick(true, f).has_value());
    }
}

// defaults-0130 (OWNER 2026-11-29 "everything should be on by default"): a drop is tried again by default, with the
// Auto-rejoin setting off; the start's join stays the setting's alone, so a solo start never joins by itself.
TEST_CASE("auto-rejoin: reconnect is on by default, and alone never joins at the game's start") {
    CHECK(Facts{}.reconnect);
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;   // (the setting's default: off)
    for (std::uint64_t t = 1000; t < 60000; t += 500) CHECK_FALSE(p.Tick(f, t));   // (a solo start: nothing)
    CHECK_FALSE(p.Retrying());
}

TEST_CASE("auto-rejoin: with the setting off, a dropped friend's game is tried again (reconnect, the default)") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    std::uint64_t t = 1000;
    CHECK_FALSE(p.Tick(f, t));
    Facts in = f;
    in.idle = false, in.guest_in = true;   // (the player's own Join, then in)
    CHECK_FALSE(p.Tick(in, t += 1000));
    CHECK_FALSE(p.Tick(f, t += 1000));     // (it dropped)
    CHECK(p.Retrying());
    CHECK(p.Tick(f, t + kFirstRetryMs));
    CHECK(p.Why() == "the connection dropped (try 1 of 5)");
    std::uint64_t at = t + kFirstRetryMs;
    for (int i = 2; i <= kTries; ++i) CHECK(p.Tick(f, at += kRetryMs));
    CHECK_FALSE(p.Tick(f, at + kRetryMs));   // (five tried: it stops)
    CHECK_FALSE(p.Retrying());
}

TEST_CASE("auto-rejoin: reconnect alone keeps the usual stops: Leave, the host's Kick, co-op from the start, no code") {
    for (int which = 0; which < 4; ++which) {
        Planner p;
        Facts f = IdleOn();
        f.enabled = false;
        if (which == 2) f.launcher = true;
        if (which == 3) f.code = false;
        std::uint64_t t = 1000;
        p.Tick(f, t);
        Facts in = f;
        in.idle = false, in.guest_in = true;
        if (which == 1) in.turned_away = true;   // (kicked)
        p.Tick(in, t += 1000);
        Facts out = f;
        if (which == 0) out.player_left = true;
        bool any = p.Tick(out, t += 100);
        for (std::uint64_t end = t + 120000; t < end; t += 500) any = p.Tick(f, t) || any;
        CHECK_FALSE(any);
    }
}

TEST_CASE("auto-rejoin: reconnect = off with the setting off: a drop is not tried again (as before 0.13.0)") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    f.reconnect = false;
    std::uint64_t t = 1000;
    p.Tick(f, t);
    Facts in = f;
    in.idle = false, in.guest_in = true;
    p.Tick(in, t += 1000);
    bool any = false;
    for (std::uint64_t end = t + 120000; t < end; t += 500) any = p.Tick(f, t) || any;
    CHECK_FALSE(any);
    CHECK_FALSE(p.Retrying());
}

// defaults-0130 (B #197): the host's own stop counts as a refusal (Seen::refusals via StopsRejoin(host_ended)): with
// reconnect on by default, the guest makes no tries at all; it says "The host ended the session." instead.
TEST_CASE("auto-rejoin: a join made again after a drop keeps the game being played (row 385)") {
    static_assert(AfterJoined(false, false, false) == AfterJoin::to_title);   // (the player's own join, a file loaded)
    static_assert(AfterJoined(false, false, true) == AfterJoin::stay);
    for (const bool keeps : {false, true}) {
        CAPTURE(keeps);
        CHECK(AfterJoined(false, true, keeps) == AfterJoin::title_load);   // (at the title: the host's save)
        CHECK(AfterJoined(true, true, keeps) == AfterJoin::own_save);      // (race mode: never)
        CHECK(AfterJoined(true, false, keeps) == AfterJoin::own_save);
    }
    // What the join is told (Retrying, right after Tick says join): the start's join is a first one, a drop's try not.
    Planner p;
    const Facts f = IdleOn();
    p.Tick(f, 1000);
    REQUIRE(p.Tick(f, 1000 + kStartDelayMs));
    CHECK_FALSE(p.Retrying());
    Facts in = f;
    in.idle = false, in.guest_in = true;
    p.Tick(in, 10000);
    p.Tick(f, 20000);   // (the drop)
    for (int i = 0; i < kTries; ++i) {
        CAPTURE(i);
        REQUIRE(p.Tick(f, 20000 + kFirstRetryMs + static_cast<std::uint64_t>(i) * kRetryMs));
        CHECK(p.Retrying());
    }
}

// audit-regressions-0152 finding 4: before the loop stop, a drop's tries kept the game being played for ever. The player's
// own Join it asks for does too.
TEST_CASE("auto-rejoin: the player's Join after the link kept dropping keeps the game being played") {
    WayBack back;
    CHECK_FALSE(back.Keeps("K7QX2M"));   // (no loop: a first join, the host's save)
    CHECK_FALSE(back.Keeps(""));
    back.Looped("forest-gang@relay.example secret");
    CHECK(back.Keeps("forest-gang@relay.example secret"));
    CHECK(back.Keeps(" Forest-Gang@relay.example newsecret "));   // (typed by hand, a changed password)
    CHECK(back.Keeps("forest-gang@relay.example"));               // (a try that failed: the next one too)
    CHECK_FALSE(back.Keeps("other-gang@relay.example secret"));   // (another game: its host's save)
    CHECK_FALSE(back.Keeps(""));
    back.Forget();   // (in again, hosting, or the title)
    CHECK_FALSE(back.Keeps("forest-gang@relay.example secret"));
    back.Looped("");
    CHECK_FALSE(back.Keeps(""));
    // The module's wiring: set at the loop stop, asked by every Join, ended at the title, by a Host and once in.
    std::ifstream file(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "hookshot" / "src" / "coop_pause.cpp", std::ios::binary);
    const std::string pause((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(pause.find("KeepsGame(again || g_way_back.Keeps(text), CoopOwnFile::TheHold().Waiting(), g_title_since,") !=
          std::string::npos);
    CHECK(pause.find("BeforeJoined(KeepsGameNow(keeps_game, text_in), CoopSave::OnTitle(), OwnSaveFolder(),") != std::string::npos);
    // (a join parked for its save goes on as what it was: a drop's try stays one)
    CHECK(pause.find("Join(done.text, done.keeps, done.asker)") != std::string::npos);
    CHECK(pause.find("g_auto_join = done.auto_join;") != std::string::npos);
    CHECK(pause.find("f.saving = g_save_first.has_value();") != std::string::npos);
    // (read before the hold is set by this very join)
    const auto keeps_at = pause.find("g_join_keeps = KeepsGameNow(keeps_game, text);");
    REQUIRE(keeps_at != std::string::npos);
    CHECK(pause.find("TheHold().NewJoin();") > keeps_at);
    // (not while the walk to the title is still on: the file played is the player's own, CoopOwnFile)
    CHECK(pause.find("g_way_back.Looped(CoopOwnFile::TheHold().Waiting() ? std::string()") != std::string::npos);
    CHECK(pause.find("if (CoopTitle::Up()) g_way_back.Forget();") != std::string::npos);
}

TEST_CASE("co-op ended: what the host did is one chat line, the chat's own with its capital, not the Lobby's too") {
    std::ifstream file(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_lobby_game.cpp",
                       std::ios::binary);
    const std::string lobby((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(lobby.find("g.Line(coop::net::refuse_line(event))") == std::string::npos);
    CHECK(lobby.find("line.starts_with(\"refused: \")) g.Line(") != std::string::npos);
}

TEST_CASE("co-op ended: every note goes through SetEndNote, and the chat has the save's line once per end") {
    std::ifstream file(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "hookshot" / "src" / "coop_pause.cpp", std::ios::binary);
    const std::string pause((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto count = [&pause](const std::string& what) {
        int n = 0;
        for (auto at = pause.find(what); at != std::string::npos; at = pause.find(what, at + 1)) ++n;
        return n;
    };
    // (Leave, a walk to the title that did not get there)
    CHECK(count("SetEndNote({\"Co-op stopped. You play on alone.\"") == 2);
    CHECK(count("SetEndNote({CoopPauseTab::kHostEndedSays});") == 1);
    CHECK(count("SetEndNote({CoopPauseTab::kGaveUpSays});") == 1);
    CHECK(count("SetEndNote({says});") == 1);   // (the link loop)
    CHECK(count("SetEndNote({CoopTitleMenu::TurnedAwayLine(") == 1);
    CHECK(count("SetNote({\"Co-op stopped") == 0);
    CHECK(count("    SaySaveInChat();") == 3);   // (Leave, the tries given up, the walk not there)
    // guest-leave-to-title-0153: only the player's own Leave and the Title screen row walk; the three ends nobody asked
    // for never walk: the link loop and turned away call Leave() as it is, the host ended says so to the title.
    CHECK(count("Leave(LeaveWalks());") == 1);
    CHECK(count("Leave(true);") == 1);
    CHECK(count("            Leave();\n") == 2);
    CHECK(count("            Leave(false, true);\n") == 1);
    CHECK(count("return WalkToTitle();") == 1);   // (Leave)
    CHECK(count("return g_doing != \"hosting\" && CoopSave::PlaysCoopSave() && !CoopRaceMode::InForce();") == 1);
}

TEST_CASE("leave: the menu's Leave also ends co-op that came with the game's start (fix-leave-config-session-0152)") {
    std::ifstream file(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "hookshot" / "src" / "coop_pause.cpp", std::ios::binary);
    std::string pause((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    pause.erase(std::remove(pause.begin(), pause.end(), '\r'), pause.end());
    const auto body = [&pause](const std::string& head) {
        const auto at = pause.find("\n" + head + " {\n");
        REQUIRE(at != std::string::npos);
        return pause.substr(at, pause.find("\n}\n", at) - at);
    };
    // the one Leave every row, page and window asks for ends the start's client, before the walk to the title returns
    const std::string leave = body("void Leave(bool to_title, bool host_ended)");
    const auto ends = leave.find("EndLauncher(\"the player left\", true);");
    REQUIRE(ends != std::string::npos);
    CHECK(ends < leave.find("return WalkToTitle();"));
    CHECK(leave.find("g_player_left = true;") < ends);
    // the test step's Leave is that same one, with no branch of its own
    CHECK(body("void LeaveNow()").find("Act(Request{Request::Kind::kLeave, {}});") != std::string::npos);
    CHECK(body("void LeaveNow()").find("g_coop_on") == std::string::npos);
    // the client is stopped, and the settings are kept: returned before coop.ini is written
    const std::string end = body("void EndLauncher(const char* why, bool keep_ini = false)");
    const auto stop = end.find("CoopHook::End();"), keep = end.find("if (keep_ini) {");
    REQUIRE(stop != std::string::npos);
    REQUIRE(keep != std::string::npos);
    CHECK(stop < keep);
    CHECK(keep < end.find("WriteText("));
}

TEST_CASE("auto-rejoin: co-op that came with the game's start, left by the player: the last game is not joined by itself") {
    for (const std::uint64_t left_at : {std::uint64_t{500}, std::uint64_t{kStartDelayMs + 60000}}) {
        CAPTURE(left_at);
        Planner p;
        Facts f = IdleOn();
        f.reconnect = true;
        f.launcher = true, f.idle = false;
        const std::uint64_t t = 1000;
        CHECK_FALSE(p.Tick(f, t));
        f.launcher = false, f.idle = true, f.player_left = true;   // (Leave)
        CHECK_FALSE(p.Tick(f, t + left_at));
        f.player_left = false;
        for (std::uint64_t s = 1; s <= 600; ++s) CHECK_FALSE(p.Tick(f, t + left_at + s * 1000));
    }
}

TEST_CASE("our own Leave on the title: the wait for the host's save stops before the client goes (A303)") {
    // (after it, the title saw the session gone while it still waited: "<host>'s game ended before the save came")
    std::ifstream file(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "hookshot" / "src" / "coop_pause.cpp", std::ios::binary);
    const std::string pause((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto stops_first = [&pause](const std::string& function, const std::string& client_goes) {
        const auto from = pause.find(function);
        REQUIRE(from != std::string::npos);
        const auto goes = pause.find(client_goes, from);
        REQUIRE(goes != std::string::npos);
        return pause.find("CoopTitle::StopSaveWait();", from) < goes;
    };
    CHECK(stops_first("\nvoid EndLauncher(const char* why, bool keep_ini = false) {", "CoopHook::End();"));   // (the launcher's session)
    CHECK(stops_first("\nvoid Leave(bool to_title, bool host_ended) {", "HostMenu().LeaveSoon();"));    // (the menu's own)
    // (the host ended the session: co-op's own leave is not the player's, the title keeps what it says, NEXT2-463)
    const auto ended = pause.find("the host ended the session: co-op stopped, no rejoin tries");
    REQUIRE(ended != std::string::npos);
    CHECK(pause.find("Leave(false, true);", ended) < pause.find("SetEndNote(", ended));
    CHECK(stops_first("\nvoid Leave(bool to_title, bool host_ended) {", "EndLauncher(\"the player left\", true);"));
}

TEST_CASE("auto-rejoin: the host ended the session: no reconnect tries, with reconnect on and Auto-rejoin on or off") {
    for (const bool setting : {false, true}) {
        CAPTURE(setting);
        Planner p;
        Facts f = IdleOn();
        f.enabled = setting;
        std::uint64_t t = 1000;
        p.Tick(f, t);
        Facts in = f;
        in.idle = false, in.guest_in = true;
        CHECK_FALSE(p.Tick(in, t += kStartDelayMs + 1000));   // (in the friend's game)
        Facts ended = f;
        ended.idle = false, ended.turned_away = true;          // (the refusal comes before co-op goes idle)
        CHECK_FALSE(p.Tick(ended, t += 100));
        bool any = false;
        for (std::uint64_t end = t + 120000; t < end; t += 500) any = p.Tick(f, t) || any;
        CHECK_FALSE(any);
        CHECK_FALSE(p.Retrying());
    }
}

TEST_CASE("auto-rejoin: the joined host's name is kept once, when the player list first has it") {
    struct Row {
        std::uint8_t number;
        std::string name;
        bool self;
    };
    using Rows = std::vector<Row>;
    const Rows both = {{1, "Malon", false}, {2, "Link", true}, {3, "Saria", false}};
    KeptHost k;
    CHECK_FALSE(k.Tick(3, false, both));   // (no join)
    k.Start();
    CHECK_FALSE(k.Tick(0, false, Rows{}));
    CHECK_FALSE(k.Tick(3, false, Rows{}));   // (the list is still empty at the join)
    CHECK_FALSE(k.Tick(1, false, Rows{}));   // (the host changed before its name came: still the first one's)
    CHECK(k.Tick(1, false, both) == "Saria");   // (the server's host, not player 1)
    CHECK_FALSE(k.Tick(1, false, both));   // (once: a later host has another address)
    k.Start();
    CHECK_FALSE(k.Tick(3, true, both));   // (nobody hosts)
}

TEST_CASE("auto-rejoin: the game joined at the game's start is kept as the last game, a guest's only") {
    CHECK(KeepStartGame(false, false, false, 0, 0, false) == KeepStart::wait);
    CHECK(KeepStartGame(true, false, false, 2, 0, false) == KeepStart::wait);    // (the host is not heard yet)
    CHECK(KeepStartGame(true, false, false, 2, 1, false) == KeepStart::keep);
    CHECK(KeepStartGame(true, false, false, 1, 1, false) == KeepStart::never);   // (Host.bat: this game hosts)
    CHECK(KeepStartGame(true, false, false, 2, 0, true) == KeepStart::keep);     // (a server with no hosting game)
    CHECK(KeepStartGame(true, true, false, 2, 1, false) == KeepStart::never);    // (a local co-op seat)
    CHECK(KeepStartGame(true, false, true, 2, 1, false) == KeepStart::never);   // (Join.bat's helper for an invite code)
    CHECK(KeepStartGame(true, false, true, 1, 0, true) == KeepStart::never);
}

TEST_CASE("auto-rejoin: no join by itself after a refusal joining again cannot change, until the player's own") {
    CHECK(MayJoinByItself(0, 0));         // (the start's join; a full game or a taken name is not counted)
    CHECK_FALSE(MayJoinByItself(0, 1));   // (another version: StopsRejoin)
    CHECK(MayJoinByItself(1, 1));         // (the player's own Join since)
    // The planner: at the start and after a drop, one refused join and never another.
    for (const bool drop : {false, true}) {
        Planner p;
        Facts f = IdleOn();
        std::uint64_t t = 1000;
        if (drop) {
            f.idle = false, f.guest_in = true;
            CHECK_FALSE(p.Tick(f, t));
            f.idle = true, f.guest_in = false;
        }
        int joins = 0;
        for (; t < 600000; t += 250) {
            f.turned_away = false;
            if (p.Tick(f, t)) {
                ++joins;
                f.turned_away = true;
                p.Tick(f, t += 250);
            }
        }
        CHECK(joins == 1);
    }
}

// fix-reconnect-loop-breaker-0152: the last failed try is told on screen, each time (it was one log line per game run).
TEST_CASE("auto-rejoin: giving up is told once per drop") {
    Planner p;
    Facts f = IdleOn();
    std::uint64_t t = 1000;
    p.Tick(f, t);
    for (int drop = 0; drop < 2; ++drop) {
        CAPTURE(drop);
        Facts in = f;
        in.idle = false, in.guest_in = true;
        p.Tick(in, t += 10000);
        int told = 0;
        for (int i = 0; i < 400; ++i) {
            p.Tick(f, t += 500);
            told += p.TakeGaveUp() ? 1 : 0;
        }
        CHECK(told == 1);
        CHECK(p.Why() == "gave up after 5 tries");
    }
}

// fix-race-join-to-title-0153: what a join does once in waits for the session's race mode ("not told yet" is not "off":
// a racer's own file was closed for a host's save that never comes in a race).
TEST_CASE("join decision: the race mode told already: the same update answers") {
    struct Row {
        bool race = false, title = false, keeps = false;
        AfterJoin want = AfterJoin::stay;
    };
    for (const Row& r : {Row{true, false, false, AfterJoin::own_save}, Row{true, true, false, AfterJoin::own_save},
                         Row{true, false, true, AfterJoin::own_save}, Row{false, false, false, AfterJoin::to_title},
                         Row{false, true, false, AfterJoin::title_load}, Row{false, false, true, AfterJoin::stay}}) {
        CAPTURE(r.race);
        CAPTURE(r.title);
        CAPTURE(r.keeps);
        JoinDecision d;
        CHECK_FALSE(d.Waiting());
        CHECK_FALSE(d.Tick(500, true, r.race, r.title).has_value());   // (no join: nothing to answer)
        d.Start(1000, r.title, r.keeps);
        CHECK(d.Waiting());
        CHECK(d.Tick(1000, true, r.race, r.title) == r.want);
        CHECK_FALSE(d.TimedOut());
        CHECK_FALSE(d.Waiting());
        CHECK_FALSE(d.Tick(1016, true, r.race, r.title).has_value());   // (one answer per Start)
    }
}

TEST_CASE("join decision: told late, a file loaded: a race keeps the game, no race goes to the title") {
    for (const bool race : {true, false}) {
        CAPTURE(race);
        JoinDecision d;
        d.Start(1000, false, false);
        for (std::uint64_t t = 1000; t < 1000 + kRaceToldWaitMs - 1; ++t) {
            REQUIRE_FALSE(d.Tick(t, false, false, false).has_value());
        }
        CHECK(d.Tick(1000 + kRaceToldWaitMs - 1, true, race, false) ==
              (race ? AfterJoin::own_save : AfterJoin::to_title));
        CHECK_FALSE(d.TimedOut());
    }
}

TEST_CASE("join decision: never told: no race at the limit, once") {
    JoinDecision d;
    d.Start(1000, false, false);
    CHECK_FALSE(d.Tick(1000 + kRaceToldWaitMs - 1, false, false, false).has_value());
    CHECK(d.Tick(1000 + kRaceToldWaitMs, false, false, false) == AfterJoin::to_title);
    CHECK(d.TimedOut());
    for (std::uint64_t t = 5000; t < 20000; t += 500) CHECK_FALSE(d.Tick(t, false, false, false).has_value());
    d.Start(30000, false, false);   // (the next join starts its own wait)
    CHECK_FALSE(d.TimedOut());
    CHECK_FALSE(d.Tick(30000, false, false, false).has_value());
}

TEST_CASE("join decision: a Leave or another Join during the wait: no answer") {
    JoinDecision d;
    d.Start(1000, false, false);
    d.Cancel();
    CHECK_FALSE(d.Waiting());
    CHECK_FALSE(d.Tick(1100, true, false, false).has_value());
    CHECK_FALSE(d.Tick(9000, false, false, false).has_value());
}

TEST_CASE("join decision: the title came up during the wait: the save loads there, nothing is closed") {
    JoinDecision d;
    d.Start(1000, false, false);
    CHECK_FALSE(d.Tick(1500, false, false, true).has_value());
    CHECK(d.Tick(1600, true, false, true) == AfterJoin::title_load);
}

TEST_CASE("join decision: the link down during the wait: the limit counts from when it is back") {
    JoinDecision d;
    d.Start(1000, false, false);
    CHECK_FALSE(d.Tick(1100, false, false, false).has_value());
    for (std::uint64_t t = 1200; t <= 9000; t += 100) d.Hold(t);
    CHECK_FALSE(d.Tick(9016, false, false, false).has_value());   // (back, the settings a moment behind again)
    CHECK(d.Tick(9100, true, true, false) == AfterJoin::own_save);
}

TEST_CASE("join decision: a mode left from the session before is not this one's") {
    CHECK_FALSE(ToldForJoin(4, 4, true));
    CHECK_FALSE(ToldForJoin(4, 5, false));
    CHECK(ToldForJoin(4, 5, true));
}

// fix-race-drop-before-told-0153: the link drops before the race mode is told; the planned retry (or a taken name's "(2)")
// asked to keep the game, which was the player's own file: it stayed there, held, and nothing was shared.
TEST_CASE("join made again: the player's own file is never kept as the session's") {
    CHECK(KeepsGame(true, false, false, false));         // (a drop in play, the host's save: it goes on)
    CHECK(KeepsGame(true, false, false, true));          // (a race: the player's own save, shared as it was)
    CHECK_FALSE(KeepsGame(true, true, false, true));     // (dropped before told, or on the way to the title)
    CHECK_FALSE(KeepsGame(true, true, false, false));    // (... with an earlier host's save played)
    CHECK_FALSE(KeepsGame(true, false, true, true));     // (the title since the drop, their own file picked there)
    CHECK(KeepsGame(true, false, true, false));          // (a Trial run's trip over the title)
    for (const bool held : {false, true}) CHECK_FALSE(KeepsGame(false, held, false, true));   // (a new join)

    // The whole way: joined with a file loaded, dropped in the wait, tried again.
    CoopOwnFile::Hold hold;
    hold.NewJoin();
    CHECK(hold.Frame({.connected = true}));
    CHECK(hold.Frame({.connected = false}));   // (the drop)
    for (const bool race : {false, true}) {
        CAPTURE(race);
        const bool keeps = KeepsGame(true, hold.Waiting(), false, true);
        CHECK_FALSE(keeps);
        JoinDecision d;
        d.Start(20000, false, keeps);
        CHECK(d.Tick(20100, true, race, false) == (race ? AfterJoin::own_save : AfterJoin::to_title));
    }
    // In at the title: the session's from there, so a later drop's tries keep it.
    hold.NewJoin();
    CHECK_FALSE(hold.Frame({.connected = true, .on_title = true}));
    CHECK(KeepsGame(true, hold.Waiting(), false, false));
}

TEST_CASE("join trip: a join made again keeps its earlier try's drive to the title") {
    CHECK(JoinTripOurs(false, false));         // (asked now)
    CHECK(JoinTripOurs(true, true));           // (the earlier try's, still going: its session's end still drops it)
    CHECK_FALSE(JoinTripOurs(false, true));    // (a Trial's)
    CHECK(JoinTripStep(JoinTripOurs(true, true), true, false, false) == JoinTrip::cancel);
}

TEST_CASE("before a join: a join that closes the player's own file, not saved yet, saves first") {
    const auto save_first = BeforeJoin::save_first, join_now = BeforeJoin::join_now;
    CHECK(BeforeJoined(false, false, true, false) == save_first);
    CHECK(BeforeJoined(true, false, true, false) == join_now);     // (the way back: the game goes on)
    CHECK(BeforeJoined(false, true, true, false) == join_now);     // (on the title: nothing is played)
    CHECK(BeforeJoined(false, false, false, false) == join_now);   // (a friend's save, a Trial run)
    CHECK(BeforeJoined(false, false, true, true) == join_now);     // (saved, or Join without saving)
}

// fix-retry-saves-own-file-first-0152: a drop's try walked to the title without a save when the player's own file was
// loaded, and what they played since their last save was lost.
TEST_CASE("before a drop's try: the player's own file is saved first, the host's copy goes on, the title joins at once") {
    struct Case {
        bool held, title_since, on_title, own_folder;
        BeforeJoin want;
    };
    for (const Case& c : {
             Case{false, true, false, true, BeforeJoin::save_first},   // (their own file, picked on the title since)
             Case{true, false, false, true, BeforeJoin::save_first},   // (dropped before the race mode was told)
             Case{false, false, false, false, BeforeJoin::join_now},   // (the host's copy: kept)
             Case{false, false, false, true, BeforeJoin::join_now},    // (a race: their own save, kept)
             Case{true, false, false, false, BeforeJoin::join_now},    // (an earlier host's copy: not theirs)
             Case{false, true, true, true, BeforeJoin::join_now},      // (no file loaded)
         }) {
        CAPTURE(c.held);
        CAPTURE(c.title_since);
        CAPTURE(c.on_title);
        CAPTURE(c.own_folder);
        CHECK(BeforeJoined(KeepsGame(true, c.held, c.title_since, c.own_folder), c.on_title, c.own_folder, false) == c.want);
    }
}

// fix-rejoin-from-boss-room-0152: Join() looks at the refusal before it, and no words send the player round again.
TEST_CASE("before a join: a refused save's next Join goes through AfterRefusal, and a boss room is not told to stand still") {
    std::ifstream file(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "hookshot" / "src" / "coop_pause.cpp", std::ios::binary);
    const std::string pause((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(pause.find("refused ? JoinAfterRefusal(std::move(*refused), text_in, asker) : NextJoin::save") != std::string::npos);
    CHECK(pause.find("CoopSaveFirst::AfterRefusal(last.why, g_auto_join, new_save, NowMs() - last.at_ms)") != std::string::npos);
    CHECK(pause.find("Stand still on the ground") == std::string::npos);
    CHECK(pause.find("cannot save here") == std::string::npos);   // (a talk refuses the same way: not known to be the place)
}

TEST_CASE("auto-rejoin: a try that waits for the save is one try, and a refused save is asked again at the next") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    std::uint64_t t = 1000;
    p.Tick(f, t);
    f.idle = false, f.guest_in = true;
    p.Tick(f, t += 1000);
    f.idle = true, f.guest_in = false;
    p.Tick(f, t += 1000);   // (it dropped)
    t += kFirstRetryMs;
    for (int i = 1; i <= kTries; ++i) {
        CAPTURE(i);
        CHECK(p.Tick(f, t));
        CHECK(p.Why() == "the connection dropped (try " + std::to_string(i) + " of 5)");
        f.saving = true;   // (longer than the time between two tries)
        for (const std::uint64_t end = t + 3 * kRetryMs; t < end;) CHECK_FALSE(p.Tick(f, t += 500));
        CHECK(p.Retrying());
        f.saving = false;   // (refused: nothing joined, the game goes on)
        CHECK_FALSE(p.Tick(f, t + kRetryMs - 1));
        t += kRetryMs;
    }
    CHECK_FALSE(p.Tick(f, t));
    CHECK(p.TakeGaveUp());
}

TEST_CASE("auto-rejoin: Cancel join while a try waits for the save ends the tries, and solo never tries") {
    Planner p;
    Facts f = IdleOn();
    f.enabled = false;
    p.Tick(f, 1000);
    f.idle = false, f.guest_in = true;
    p.Tick(f, 2000);
    f.idle = true, f.guest_in = false;
    p.Tick(f, 3000);
    CHECK(p.Tick(f, 3000 + kFirstRetryMs));
    f.saving = true;
    CHECK_FALSE(p.Tick(f, 9000));
    f.saving = false, f.player_left = true;
    CHECK_FALSE(p.Tick(f, 10000));
    f.player_left = false;
    CHECK_FALSE(p.Retrying());
    for (std::uint64_t t = 10000; t < 100000; t += 500) CHECK_FALSE(p.Tick(f, t));
    Planner solo;   // (never in a game: no join, so nothing is saved or left)
    for (std::uint64_t t = 1000; t < 100000; t += 500) CHECK_FALSE(solo.Tick(f, t));
}

TEST_CASE("a guest's Leave walks to the title: kept until there, dropped by hosting, said when it did not get there") {
    for (const bool going : {false, true}) {
        for (const bool title : {false, true}) CHECK(LeaveTripStep(false, going, title, false, false) == LeaveTrip::keep);
    }
    CHECK(LeaveTripStep(true, true, false, false, false) == LeaveTrip::keep);
    CHECK(LeaveTripStep(true, true, false, true, false) == LeaveTrip::keep);        // (a new join: the title is its way too)
    CHECK(LeaveTripStep(true, true, false, false, true) == LeaveTrip::cancel);      // (hosting: this file plays on)
    CHECK(LeaveTripStep(true, false, true, false, false) == LeaveTrip::clear);      // (there)
    CHECK(LeaveTripStep(true, true, true, false, true) == LeaveTrip::clear);
    CHECK(LeaveTripStep(true, false, false, false, false) == LeaveTrip::not_there);
    CHECK(LeaveTripStep(true, false, false, true, false) == LeaveTrip::clear);      // (in co-op again: nothing to say)
    CHECK(LeaveTripStep(true, false, false, false, true) == LeaveTrip::clear);
}

TEST_CASE("a join's drive to the title: dropped with its session, never another asker's") {
    for (const bool going : {false, true}) {
        for (const bool joined : {false, true}) {
            for (const bool title : {false, true}) CHECK(JoinTripStep(false, going, joined, title) == JoinTrip::keep);
        }
    }
    CHECK(JoinTripStep(true, true, true, false) == JoinTrip::keep);     // (walking, also over a drop being tried again)
    CHECK(JoinTripStep(true, true, false, false) == JoinTrip::cancel);  // (left, turned away, host ended, tries given up)
    CHECK(JoinTripStep(true, true, true, true) == JoinTrip::clear);     // (the title is up)
    CHECK(JoinTripStep(true, true, false, true) == JoinTrip::clear);
    CHECK(JoinTripStep(true, false, true, false) == JoinTrip::clear);   // (it gave up: the next drive is not ours)
    CHECK(JoinTripStep(true, false, false, false) == JoinTrip::clear);
}
