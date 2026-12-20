// SPDX-License-Identifier: GPL-3.0-or-later
// fix-crash-own-call-note-0144 (row 1760): the crash note names our game call while it runs, and only then.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_call_note.h"

namespace {
std::vector<std::string> g_seen;
void Sink(const char* text, std::uint32_t bytes) { g_seen.emplace_back(text, bytes); }
}  // namespace

TEST_CASE("crash note: our game call is named while it runs and not after") {
    g_seen.clear();
    CoopCallNote::Note note;
    note.SetSink(&Sink);
    note.SetRest("boss: copy 3 verb 7\n");
    REQUIRE(g_seen.size() == 1);
    CHECK(g_seen.back() == "boss: copy 3 verb 7\n");
    note.Begin(71, 0x8000'1234ULL + 0x80000000ULL, 0x80000000ULL, 0x106672e6b0ULL, false);
    REQUIRE(g_seen.size() == 2);
    CHECK(g_seen.back() == "boss: copy 3 verb 7\nown call: caller 71 main+0x80001234 x0 0x106672e6b0\n");
    CHECK(note.in_flight());
    note.End();
    REQUIRE(g_seen.size() == 3);
    CHECK(g_seen.back() == "boss: copy 3 verb 7\n");
    note.End();  // (nothing in flight: nothing handed)
    CHECK(g_seen.size() == 3);
    note.SetRest("boss: copy 3 verb 7\n");  // (unchanged: nothing handed)
    CHECK(g_seen.size() == 3);
}

TEST_CASE("crash note: no boss text, the autosave ask, a copy's game code, a scope") {
    g_seen.clear();
    CoopCallNote::Note note;
    note.Begin(5, 0x10, 0, 1, false);  // (no sink yet: nothing)
    CHECK(g_seen.empty());
    CHECK_FALSE(note.in_flight());
    note.SetSink(&Sink);
    note.Begin(CoopCallNote::kHostAutoSave, 0x1000, 0x2000, 2, true);
    REQUIRE(g_seen.size() == 1);
    CHECK(g_seen.back() == "own call: caller host-autosave 0x1000 x0 0x2 (copy game)\n");
    note.End();
    CHECK(g_seen.back().empty());
    note.SetRest("a");  // (a rest with no newline: the line starts on its own line)
    note.Begin(0, 0x2010, 0x2000, 0, false);
    CHECK(g_seen.back() == "a\nown call: caller 0 main+0x10 x0 0x0\n");
    note.Clear();
    CHECK(g_seen.back().empty());
    CHECK_FALSE(note.in_flight());
    {
        CoopCallNote::The().SetSink(&Sink);
        const CoopCallNote::InFlight f(60, 0x3000, 0x2000, 9, false);
        CHECK(g_seen.back() == "own call: caller 60 main+0x1000 x0 0x9\n");
    }
    CHECK(g_seen.back().empty());
    CoopCallNote::The().SetSink(nullptr);
}

TEST_CASE("crash note: a long boss text leaves room for the line") {
    g_seen.clear();
    CoopCallNote::Note note;
    note.SetSink(&Sink);
    note.SetRest(std::string(4000, 'b'));
    CHECK(g_seen.back().size() == CoopCallNote::kCap - CoopCallNote::kLineCap);
    note.Begin(73, ~0ULL, 1, ~0ULL, true);
    CHECK(g_seen.back().size() <= CoopCallNote::kCap);
    CHECK(g_seen.back().find("own call: caller 73 main+0xfffffffffffffffe x0 0xffffffffffffffff") != std::string::npos);
}
