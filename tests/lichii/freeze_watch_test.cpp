// SPDX-License-Identifier: GPL-3.0-or-later
// fix-native-adopt-freeze-0144: the freeze watch's line (lichii/hook/coop_freeze_watch.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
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

// fix-freeze-watch-load-stall-0152: the presents tell a stuck main thread from a picture that stood still.
namespace {
// A present: never on the main thread (the test's own, once it called Frame).
void Present(Watch& w, std::uint64_t from_ms, std::uint64_t to_ms = 0, std::uint64_t step_ms = 16) {
    std::thread([&] {
        for (std::uint64_t at = from_ms; at <= (to_ms == 0 ? from_ms : to_ms); at += step_ms) {
            w.PresentBegin(at);
            w.PresentEnd();
        }
    }).join();
}
bool Has(const std::optional<CoopFreezeWatch::Line>& line, const char* text) {
    return line && line->text.find(text) != std::string::npos;
}
}  // namespace

TEST_CASE("freeze watch: one long frame after a load, the picture still too: info only, with its real length") {
    // the full log of 12-20: frames of the load, then 5238 ms with neither a frame nor a present
    Watch w;
    w.Frame(1'000);
    Present(w, 1'010);
    CHECK_FALSE(w.Check(1'000 + kStallMs - 1).has_value());
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK_FALSE(line->problem);
    CHECK(Has(line, "the whole picture has stood still for 5.0 s"));
    CHECK_FALSE(w.Check(6'100).has_value());
    // it moves again: the present and co-op's call on the main thread come a moment before the frame's note
    Present(w, 6'230);
    w.Enter("frame-site", 1, 6'235);
    CHECK_FALSE(w.Check(6'236).has_value());
    w.Frame(6'238);
    w.Leave();
    const auto again = w.Check(6'240);
    REQUIRE(again.has_value());
    CHECK_FALSE(again->problem);
    CHECK(Has(again, "(stalled 5.2 s, 2 present(s) in it)"));
    CHECK_FALSE(w.Check(6'250).has_value());
}

TEST_CASE("freeze watch: main thread and presents hang for good (a load too): a warning at the second time") {
    Watch w;
    w.Frame(1'000);
    Present(w, 1'010);
    const auto told = w.Check(1'000 + kStallMs);
    REQUIRE(told.has_value());
    CHECK_FALSE(told->problem);
    CHECK_FALSE(w.Check(1'000 + kStallAgainMs - 1).has_value());
    const auto line = w.Check(1'000 + kStallAgainMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
    CHECK(Has(line, "has not run co-op's frame for 20.0 s"));
    CHECK(Has(line, "the picture stands still too (1 present(s) since, the last 19990 ms ago)"));
    CHECK_FALSE(w.Check(3'600'000).has_value());   // (said once at that mark)
    w.Frame(3'700'000);
    const auto again = w.Check(3'700'001);
    REQUIRE(again.has_value());
    CHECK(again->problem);
    CHECK(Has(again, "(stalled 3699.0 s, "));   // the real length, not the last line's 20 s
}

TEST_CASE("freeze watch: presents go on and the main thread does not: a warning at once") {
    Watch w;
    w.Frame(1'000);
    Present(w, 1'010, 5'990);
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
    CHECK(Has(line, "the picture goes on ("));
    CHECK_FALSE(w.Check(1'000 + kStallAgainMs - 1).has_value());
    const auto second = w.Check(1'000 + kStallAgainMs);
    REQUIRE(second.has_value());
    CHECK(second->problem);
}

TEST_CASE("freeze watch: the picture still, but co-op may hold it: a warning at once") {
    SUBCASE("a co-op call open on the main thread") {
        Watch w;
        w.Frame(1'000);
        Present(w, 1'010);
        w.Enter("wrap", 7, 1'200);
        const auto line = w.Check(1'000 + kStallMs);
        w.Leave();
        REQUIRE(line.has_value());
        CHECK(line->problem);
        CHECK(Has(line, "it is inside co-op's wrap 7 for 4800 ms"));
    }
    SUBCASE("co-op's own work at the present") {
        Watch w;
        w.Frame(1'000);
        std::thread([&] { w.PresentBegin(1'010); }).join();   // (never ends)
        const auto line = w.Check(1'000 + kStallMs);
        REQUIRE(line.has_value());
        CHECK(line->problem);
        CHECK(Has(line, "co-op's own work at the present is open for 4990 ms"));
    }
    SUBCASE("a real Player body between its create and state 4") {
        Watch w;
        w.Frame(1'000);
        Present(w, 1'010);
        w.Note(3, "CoopNative_Child_C000", 0x1069a12090, Step::taken, 1'000, 5);
        const auto line = w.Check(1'000 + kStallMs);
        REQUIRE(line.has_value());
        CHECK(line->problem);
        CHECK(Has(line, "'taken from its request'"));
    }
}

TEST_CASE("freeze watch: a call that opens during a still picture and stays open is said before the second time") {
    Watch w;
    w.Frame(1'000);
    Present(w, 1'010);
    REQUIRE(w.Check(1'000 + kStallMs).has_value());
    w.Enter("wrap", 7, 7'000);
    CHECK_FALSE(w.Check(7'100).has_value());
    const auto line = w.Check(7'000 + CoopFreezeWatch::kPictureMs);
    w.Leave();
    REQUIRE(line.has_value());
    CHECK(line->problem);
}

TEST_CASE("freeze watch: a Longshot that never calls at a present: the warning as before") {
    Watch w;
    Present(w, 900);   // (the frame hook's own call before the main thread is known)
    w.Frame(1'000);
    w.PresentBegin(1'001);   // (on the main thread: no present)
    w.PresentEnd();
    const auto line = w.Check(1'000 + kStallMs);
    REQUIRE(line.has_value());
    CHECK(line->problem);
    CHECK(Has(line, "presents not known"));
}
