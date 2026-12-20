// SPDX-License-Identifier: GPL-3.0-or-later
// No puppet pack (lichii/hook/coop_pack_notice.h): the chat says so once per
// game run, when another player is first shown, and never with a pack.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_pack_notice.h"

TEST_CASE("pack notice: once, only without a pack and with someone shown") {
    CoopPackNotice::Once once;
    CHECK_FALSE(once.Due(false, false));  // alone: nothing to explain yet
    CHECK(once.Due(false, true));
    CHECK_FALSE(once.Due(false, true));   // once per run
    CoopPackNotice::Once with_pack;
    CHECK_FALSE(with_pack.Due(true, true));
}

TEST_CASE("pack notice: off until the module turns it on, then the line says what to do") {
    CHECK(CoopPackNotice::TakeLines(true).empty());  // the emulator never calls Enable
    CoopPackNotice::Enable(false);
    CHECK(CoopPackNotice::TakeLines(false).empty());
    const auto lines = CoopPackNotice::TakeLines(true);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("No puppet pack") == 0);
#ifdef _WIN32
    CHECK(lines[0].find("Start Squadala.bat") != std::string::npos);
#else
    CHECK(lines[0].find("start-squadala.sh") != std::string::npos);
#endif
    CHECK(CoopPackNotice::TakeLines(true).empty());
}

TEST_CASE("pack notice: a game started by hand says to use the kit's start file once, with or without a pack") {
    CoopPackNotice::EnableDirect(false);
    CoopPackNotice::Enable(true);
    CHECK(CoopPackNotice::TakeLines(false).empty());   // started by the kit: nothing to say
    CoopPackNotice::EnableDirect(true);
    const auto lines = CoopPackNotice::TakeLines(false);   // at once, nobody needs to be shown
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("not started with") != std::string::npos);
    CHECK(lines[0].find("do not need your own Longshot build") != std::string::npos);
#ifdef _WIN32
    CHECK(lines[0].find("Start Squadala.bat") != std::string::npos);
#else
    CHECK(lines[0].find("start-squadala.sh") != std::string::npos);
#endif
    CHECK(CoopPackNotice::TakeLines(false).empty());   // once per run
    CoopPackNotice::EnableDirect(false);
}

TEST_CASE("pack notice: the title's hint line (solo, no chat box) follows the same switch") {
    CoopPackNotice::EnableDirect(false);
    CHECK_FALSE(CoopPackNotice::DirectOn());
    CoopPackNotice::EnableDirect(true);
    CHECK(CoopPackNotice::DirectOn());
    CHECK(std::string(CoopPackNotice::kDirectHint).find("Start Squadala") != std::string::npos);
    CHECK(std::string(CoopPackNotice::kDirectHint).size() <= 159);   // the hint line's placeholder holds 159 bytes
    CoopPackNotice::EnableDirect(false);
}

TEST_CASE("pack notice: the stand-in line once when one is made, the names-only line only after rung 4") {
    using CoopPackNotice::Bodies;
    CoopPackNotice::detail::ResetForTests();
    CoopPackNotice::EnableDirect(false);
    CoopPackNotice::Enable(true);  // (a manifest, rule (b): the stand-in line still speaks)
    CHECK(CoopPackNotice::TakeLines(true, Bodies{false, false, false}).empty());  // nothing made yet
    CHECK(CoopPackNotice::TakeLines(false, Bodies{true, false, false}).empty());  // solo: nothing
    auto lines = CoopPackNotice::TakeLines(true, Bodies{true, false, false});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == CoopPackNotice::kTextStandIn);
    CHECK(lines[0].find("plain Link") != std::string::npos);
#ifdef _WIN32
    CHECK(lines[0].find("Start Squadala.bat") != std::string::npos);
#else
    CHECK(lines[0].find("start-squadala.sh") != std::string::npos);
#endif
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, false, false}).empty());  // once
    CoopPackNotice::Enable(false);
    lines = CoopPackNotice::TakeLines(true, Bodies{true, true, false});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == CoopPackNotice::kText);
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, true, false}).empty());  // at most these two in a run
}

namespace {
bool g_waiting = false;
int g_looks = 0;
bool FakeWaiting() {
    ++g_looks;
    return g_waiting;
}
}  // namespace

TEST_CASE("pack notice phase 2: the pack is ready line once, only while a stand-in shows, looked for every 10 s") {
    using CoopPackNotice::Bodies;
    CoopPackNotice::detail::ResetForTests();
    CoopPackNotice::EnableDirect(false);
    CoopPackNotice::Enable(false);
    g_waiting = true;
    g_looks = 0;
    // No look set (the emulator): never said.
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, false, false, true}, 1000) ==
          std::vector<std::string>{CoopPackNotice::kTextStandIn});
    CoopPackNotice::SetPackWaiting(&FakeWaiting);
    CHECK(CoopPackNotice::TakeLines(false, Bodies{true, false, false, true}, 1000).empty());  // solo: never
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, false, false, false}, 1000).empty());  // no stand-in shown
    CHECK(g_looks == 0);
    g_waiting = false;
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, false, false, true}, 1000).empty());  // nothing waits yet
    CHECK(g_looks == 1);
    g_waiting = true;
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, false, false, true}, 5000).empty());  // not looked again yet
    CHECK(g_looks == 1);
    const auto lines = CoopPackNotice::TakeLines(true, Bodies{true, false, false, true}, 1000 + CoopPackNotice::kReadyLookMs);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == CoopPackNotice::kTextReady);
    CHECK(lines[0].find("puppet pack is ready") != std::string::npos);
#ifdef _WIN32
    CHECK(lines[0].find("Start Squadala.bat") != std::string::npos);
#else
    CHECK(lines[0].find("start-squadala.sh") != std::string::npos);
#endif
    CHECK(CoopPackNotice::TakeLines(true, Bodies{true, false, false, true}, 99000).empty());  // once per run
    CHECK(g_looks == 2);
    CoopPackNotice::SetPackWaiting(nullptr);
    CoopPackNotice::detail::ResetForTests();
}
