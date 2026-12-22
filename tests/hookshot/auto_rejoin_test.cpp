// SPDX-License-Identifier: GPL-3.0-or-later
// Auto-rejoin's planner (hookshot/src/coop_auto_rejoin.h): when the last friend's game is joined again by itself.
#include <doctest/doctest.h>

#include "coop_test_paths.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "coop_auto_rejoin.h"
#include "coop_lobby_game.h"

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
    CHECK(pause.find("g_join_keeps = keeps_game || g_way_back.Keeps(text);") != std::string::npos);
    CHECK(pause.find("g_way_back.Looped(") != std::string::npos);
    CHECK(pause.find("if (CoopTitle::Up()) g_way_back.Forget();") != std::string::npos);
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
