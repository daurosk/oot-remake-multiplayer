// Tests for the frame's path and the ended session's last frame (lichii/hook/coop_session_end.h).
#include <doctest/doctest.h>

#include "coop_session_end.h"
#include "coop_test_paths.hpp"

#include <fstream>
#include <iterator>
#include <string>

using CoopSessionEnd::LastFrame;
using CoopSessionEnd::Path;
using CoopSessionEnd::PathOf;

namespace {
struct Session {};
}  // namespace

TEST_CASE("session end: the frame's path, a code mod reads only (issue 136)") {
    CHECK(PathOf(true, false) == Path::session);
    CHECK(PathOf(false, false) == Path::solo);
    CHECK(PathOf(false, true) == Path::read_only);  // refused at the start: the Customize picture still reads
    CHECK(PathOf(true, true) == Path::read_only);   // refused mid-session: its Coop stays, never its frame
}

TEST_CASE("session end: a menu leave gives the ended session one last frame, once End has kept it") {
    Session a;
    LastFrame<Session> last;
    CHECK(last.Note(nullptr).started == false);  // solo from the start
    CHECK(last.Take(nullptr, false) == nullptr);
    CHECK(last.Note(&a).started);
    CHECK(last.Take(nullptr, false) == nullptr);  // in a session: nothing due
    CHECK(last.Note(nullptr).ended);              // End cleared it ...
    CHECK(last.Take(nullptr, false) == nullptr);  // ... but has not kept it yet (its client still stopping)
    CHECK(last.Note(nullptr).ended == false);
    CHECK(last.Take(&a, false) == &a);            // kept: its last frame
    CHECK(last.Take(&a, false) == nullptr);       // once
}

TEST_CASE("session end: a new session before the last frame, and a code mod, give none") {
    Session a, b;
    LastFrame<Session> last;
    last.Note(&a);
    last.Note(nullptr);
    last.Note(&b);                                // a new session began first
    CHECK(last.Take(&a, false) == nullptr);
    last.Note(nullptr);
    CHECK(last.Take(&b, true) == nullptr);        // a code mod: that frame would write to the game
}

TEST_CASE("session end (rca-mp-tab-after-host-left-0144): 'disconnected' told exactly once however a session ends") {
    using CoopSessionEnd::LeaveTold;
    using Seen = LeaveTold::Seen;
    {   // own Leave while connected: told at the end, the Lobby told too
        LeaveTold t;
        t.Note(Seen::welcomed), t.Note(Seen::other);
        const auto e = t.Take();
        CHECK(e.tell);
        CHECK_FALSE(e.after_refused);
        CHECK_FALSE(t.Take().tell);   // (once)
    }
    {   // the host ended it / kicked / banned (a REFUSED after the welcome): told at the end, the refusal kept
        LeaveTold t;
        t.Note(Seen::welcomed), t.Note(Seen::refused);
        const auto e = t.Take();
        CHECK(e.tell);
        CHECK(e.after_refused);
    }
    {   // refused before any welcome (wrong password, mods differ, full): nothing to tell
        LeaveTold t;
        t.Note(Seen::refused);
        CHECK_FALSE(t.Take().tell);
    }
    {   // a lost link: the client told it; the Leave after it tells nothing more
        LeaveTold t;
        t.Note(Seen::welcomed), t.Note(Seen::disconnected);
        CHECK_FALSE(t.Take().tell);
    }
    {   // lost, then refused on the way back (the host ended it meanwhile): told once, by the client
        LeaveTold t;
        t.Note(Seen::welcomed), t.Note(Seen::disconnected), t.Note(Seen::refused);
        CHECK_FALSE(t.Take().tell);
    }
    {   // lost, back in (reconnected), then the host ended it: told again for that welcome, once
        LeaveTold t;
        t.Note(Seen::welcomed), t.Note(Seen::disconnected), t.Note(Seen::welcomed), t.Note(Seen::refused);
        const auto e = t.Take();
        CHECK(e.tell);
        CHECK(e.after_refused);
        CHECK_FALSE(t.Take().tell);
    }
}

TEST_CASE("session end: the solo clean-up runs until our Link has been clean for a second") {
    {
        // No session: PvP's frame returns early, and lets a stun of our Link go first.
        std::ifstream in(std::string(COOP_TEST_SOURCE_DIR) + "/../lichii/hook/coop_pvp_native_game.cpp", std::ios::binary);
        const std::string pvp((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(pvp.find("CoopPvpStunGame::Frame(false, scene, false, false, false, std::nullopt);") != std::string::npos);
    }
    CoopSessionEnd::CleanUp c;
    CHECK_FALSE(c.On());  // solo from the start: never
    c.Step(true, 100);
    CHECK_FALSE(c.On());
    c.Start();
    CHECK(c.On());
    c.Step(false, 1000);   // still down, in a form, or shielded
    c.Step(true, 60000);   // clean
    CHECK(c.On());
    c.Step(false, 60500);  // not after all: the second starts again
    c.Step(true, 61000);
    c.Step(true, 61999);
    CHECK(c.On());
    c.Step(true, 62000);
    CHECK_FALSE(c.On());
    c.Start();
    c.Stop();  // a new session has its own frames
    CHECK_FALSE(c.On());
}
