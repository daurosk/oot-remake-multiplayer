// SPDX-License-Identifier: GPL-3.0-or-later
// fix-native-adopt-freeze-0144: the freeze watch's line (lichii/hook/coop_freeze_watch.h).
#include <doctest/doctest.h>

#include <string>
#include <thread>

#include "coop_freeze_watch.h"

using CoopFreezeWatch::kStallAgainMs;
using CoopFreezeWatch::kStallMs;
using CoopFreezeWatch::Step;
using CoopFreezeWatch::Watch;

TEST_CASE("freeze watch: nothing before a frame, nothing while frames run") {
    Watch w;
    CHECK_FALSE(w.Check(100'000).has_value());
    w.Frame(1'000);
    CHECK_FALSE(w.Check(1'000 + kStallMs - 1).has_value());
    w.Frame(5'000);
    CHECK_FALSE(w.Check(5'000 + kStallMs - 1).has_value());
}

TEST_CASE("freeze watch: a stall after a take names the body's step and that no frame ran after it") {
    Watch w;
    w.Frame(1'000);
    w.Note(6, "CoopNative_Child_C095_Pvp", 0x106ac16020, Step::taken, 1'000, 7);
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->text.find("has not run co-op's frame for 5.0 s") != std::string::npos);
    CHECK(line->text.find("no co-op call is open on it (the game's own code)") != std::string::npos);
    CHECK(line->text.find("P6 CoopNative_Child_C095_Pvp actor 0x106ac16020 'taken from its request' 5000 ms ago, "
                     "0 co-op frame(s) after it") != std::string::npos);
    // said once more later, then no more while it stays stalled
    CHECK_FALSE(w.Check(1'000 + kStallMs + 1'000).has_value());
    CHECK(w.Check(1'000 + kStallAgainMs).has_value());
    CHECK_FALSE(w.Check(1'000 + kStallAgainMs + 60'000).has_value());
    // frames again: one line, then quiet
    w.Frame(90'000);
    const auto again = w.Check(90'001);
    REQUIRE(again.has_value());
    CHECK(again->text.find("runs co-op's frames again") != std::string::npos);
    CHECK_FALSE(w.Check(90'002).has_value());
}

TEST_CASE("freeze watch: an open co-op call on the main thread is named, other threads' calls are not") {
    Watch w;
    w.Frame(1'000);  // this thread is the main one from here
    w.Enter("wrap", 19, 2'000);
    std::thread([&w] {
        w.Enter("world", 3, 2'500);  // not the main thread: not noted
        w.Leave();
    }).join();
    const auto line = w.Check(2'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->text.find("it is inside co-op's wrap 19 for 5000 ms") != std::string::npos);
    CHECK(line->text.find("no real Player body was made this session") != std::string::npos);
    w.Leave();
    w.Frame(8'000);
    (void)w.Check(8'001);  // the "again" line
    const auto later = w.Check(8'000 + kStallMs);
    REQUIRE(later.has_value());
    CHECK(later->text.find("no co-op call is open on it") != std::string::npos);
}

TEST_CASE("freeze watch: Last gives the note only for its actor, with the noting Director's frame") {
    Watch w;
    w.Note(4, "CoopNative_Child_C000", 0x1069a12090, Step::taken, 10, 42);
    CHECK_FALSE(w.Last(0x1234).has_value());
    CHECK_FALSE(w.Last(0).has_value());
    const auto n = w.Last(0x1069a12090);
    REQUIRE(n.has_value());
    CHECK(n->step == Step::taken);
    CHECK(n->own_frame == 42);
    CHECK(std::string(n->name.data()) == "CoopNative_Child_C000");
}

// fix-freeze-watch-load-stall-0152: the game's own load or title is no problem line; real stalls still are.
TEST_CASE("freeze watch: a load at boot before the first co-op frame says nothing") {
    Watch w;
    w.Load(true, 500);
    CHECK_FALSE(w.Check(60'000).has_value());
}

TEST_CASE("freeze watch: the game's load or title: no warning, one info line when frames come back") {
    Watch w;
    w.Frame(1'000);
    w.Load(true, 1'100);   // the title's save list read / a scene load: the main thread runs no co-op frame
    w.Load(true, 3'000);
    CHECK_FALSE(w.Check(1'000 + kStallMs).has_value());
    CHECK_FALSE(w.Check(1'000 + kStallAgainMs).has_value());
    w.Load(true, 21'400);    // (sampled every 100 ms while on)
    w.Load(false, 21'500);   // the load ended, frames follow
    CHECK_FALSE(w.Check(22'000).has_value());
    w.Frame(22'500);
    const auto back = w.Check(22'600);
    REQUIRE(back.has_value());
    CHECK_FALSE(back->problem);
    CHECK(back->text.find("after about 21 s of the game's own load or title (not a problem)") != std::string::npos);
    CHECK_FALSE(w.Check(22'700).has_value());
    // frames run: a later plain stall (no load since that frame) still warns
    const auto plain = w.Check(22'500 + kStallMs);
    REQUIRE(plain.has_value());
    CHECK(plain->problem);
    CHECK(plain->text.find("the game's own code") != std::string::npos);
    CHECK(plain->text.find("load or title was last reported") == std::string::npos);
}

TEST_CASE("freeze watch: a load reported before the last co-op frame explains nothing") {
    Watch w;
    w.Load(true, 900);
    w.Load(false, 950);
    w.Frame(1'000);
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
}

TEST_CASE("freeze watch: the load ended long ago and frames never came back: warns") {
    Watch w;
    w.Frame(1'000);
    w.Load(true, 2'000);
    CHECK_FALSE(w.Check(1'000 + kStallMs).has_value());
    w.Load(true, 6'900);   // its last sample on
    w.Load(false, 7'000);
    CHECK_FALSE(w.Check(6'900 + kStallMs - 1).has_value());
    const auto line = w.Check(6'900 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
    CHECK(line->text.find("the game's load or title was last reported 5000 ms ago") != std::string::npos);
    w.Frame(20'000);
    const auto again = w.Check(20'001);
    REQUIRE(again.has_value());
    CHECK(again->problem);   // the warned stall's end stays a problem line
    CHECK(again->text.find("stalled about") != std::string::npos);
}

TEST_CASE("freeze watch: during a load, an open co-op call on the main thread still warns") {
    Watch w;
    w.Frame(1'000);
    w.Enter("wrap", 7, 1'200);
    w.Load(true, 1'500);
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
    CHECK(line->text.find("it is inside co-op's wrap 7") != std::string::npos);
    w.Leave();
}

TEST_CASE("freeze watch: during a load, a real Player body between its create and state 4 still warns") {
    Watch w;
    w.Frame(1'000);
    w.Note(3, "CoopNative_Child_C000", 0x1069a12090, Step::taken, 1'000, 5);
    w.Load(true, 1'500);
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
    CHECK(line->text.find("'taken from its request'") != std::string::npos);
}
