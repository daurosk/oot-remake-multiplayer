// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's one-shot Host or Join (hookshot/src/coop_session_request.h): taken once, deleted before it is checked,
// and never done when old, broken, not deletable, or with co-op on already.
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "coop_auto_rejoin.h"
#include "coop_session_request.h"
#include "../test_temp.h"

using namespace CoopSessionRequest;
namespace fs = std::filesystem;

namespace {

constexpr std::int64_t kNow = 1800000000;

std::string Text(const std::string& action, std::int64_t made = kNow - 20) {
    return "request = 1\r\nmade = " + std::to_string(made) + "\r\naction = " + action + "\r\n";
}

fs::path TempDir() {
    const fs::path dir = ModTestDir("coop-session-request");
    fs::create_directories(dir);
    return dir;
}

void Put(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary) << text;
}

}  // namespace

TEST_CASE("session request: a good host and a good join") {
    const Read host = Check(Text("host"), kNow);
    REQUIRE(host.action);
    CHECK(*host.action == Action::host);
    CHECK(host.age_s == 20);
    const Read join = Check("\xEF\xBB\xBF" + Text("join"), kNow);   // (with a mark: a hand-saved file)
    REQUIRE(join.action);
    CHECK(*join.action == Action::join);
}

TEST_CASE("session request: its age, from now to the longest start") {
    CHECK(Check(Text("host", kNow), kNow).action);
    CHECK(Check(Text("host", kNow - 45 * 60), kNow).action);   // (a first build)
    CHECK(Check(Text("host", kNow - kMaxAgeS), kNow).action);
    CHECK_FALSE(Check(Text("host", kNow - kMaxAgeS - 1), kNow).action);
    CHECK_FALSE(Check(Text("host", kNow + 1), kNow).action);   // (made in the future)
    CHECK_FALSE(Check(Text("host", 0), kNow).action);
    CHECK_FALSE(Check(Text("host", INT64_MIN), kNow).action);
}

TEST_CASE("session request: an unknown action, a broken, an empty and a huge file do nothing") {
    const std::string made = "made = " + std::to_string(kNow) + "\n";
    for (const std::string& text :
         {Text("leave"), Text(""), Text("HOST"), std::string(), std::string("\0\0\xff\xfe", 4), "action = host\n" + made,
          "request = 2\n" + made + "action = host\n", std::string("request = 1\naction = host\n"),
          std::string("request = 1\nmade = soon\naction = host\n"),
          std::string("request = 1\nmade = 1800000000x\naction = host\n"),
          std::string("request = 1\nmade = 99999999999999999999999\naction = host\n"),
          Text("host") + std::string(kMaxBytes, '#')}) {
        const Read r = Check(text, kNow);
        CHECK_FALSE(r.action);
        CHECK(std::string(r.why) != "");
    }
}

TEST_CASE("session request: the file is gone whatever it said, and none or a folder of that name is no request") {
    const fs::path dir = TempDir();
    const fs::path file = dir / kFile;
    CHECK_FALSE(Take(file, kNow));
    for (const std::string& text : {Text("host"), Text("leave"), Text("join", kNow - 99999), std::string(),
                                    Text("host") + std::string(1 << 20, 'x')}) {
        Put(file, text);
        const auto got = Take(file, kNow);
        REQUIRE(got);
        CHECK(got->action.has_value() == (text == Text("host")));
        CHECK_FALSE(fs::exists(file));
    }
    fs::create_directories(file);
    CHECK_FALSE(Take(file, kNow));
    CHECK(fs::exists(file));
}

TEST_CASE("session request: a file that cannot be deleted is never done") {
    const fs::path file = TempDir() / kFile;
    Put(file, Text("host"));
    Start s;
    CHECK(s.Look(file, kNow, 1000, false, [](const fs::path&) { return false; }) ==
          "not done: the file could not be deleted");
    CHECK_FALSE(s.Pending());
    CHECK_FALSE(s.Step(1000 + kStartDelayMs, false));
}

TEST_CASE("session request: done once, when the title is up, and never again") {
    const fs::path file = TempDir() / kFile;
    Put(file, Text("join"));
    Start s;
    CHECK(s.Look(file, kNow, 1000, false) == "join, made 20 s ago");
    CHECK(s.Looked());
    CHECK(s.Pending());
    CHECK_FALSE(s.Step(1000, false));
    CHECK_FALSE(s.Step(1000 + kStartDelayMs - 1, false));
    const auto got = s.Step(1000 + kStartDelayMs, false);
    REQUIRE(got);
    CHECK(*got == Action::join);
    CHECK_FALSE(s.Pending());
    CHECK_FALSE(s.Step(1000 + kStartDelayMs + 250, false));
    Put(file, Text("host"));   // (one made while this game runs: the next start's)
    CHECK(s.Look(file, kNow, 9000, false) == "");
    CHECK_FALSE(s.Pending());
    CHECK(fs::exists(file));
    fs::remove(file);
    Start next;   // (the next start finds none)
    CHECK(next.Look(file, kNow, 1000, false) == "");
    CHECK_FALSE(next.Pending());
}

TEST_CASE("session request: not with co-op on already, nor in a game of this PC's local co-op") {
    const fs::path file = TempDir() / kFile;
    Put(file, Text("host"));
    Start on;
    on.Look(file, kNow, 1000, false);
    CHECK_FALSE(on.Step(1250, true));
    CHECK_FALSE(on.Pending());
    CHECK_FALSE(on.Step(1000 + kStartDelayMs, false));   // (that session ended meanwhile: still dropped)

    Put(file, Text("host"));
    Start seat;
    CHECK(seat.Look(file, kNow, 1000, true) == "not done: this is a game of this PC's local co-op");
    CHECK_FALSE(seat.Pending());
    CHECK_FALSE(fs::exists(file));
}

TEST_CASE("session request: it is this start's session, so auto-rejoin's join at the start is not made") {
    for (const bool once : {false, true}) {   // (once: the restart for the host's seed, row 281)
        CoopAutoRejoin::Planner p;
        CoopAutoRejoin::Facts f;
        f.enabled = f.code = f.idle = true;
        f.once = once;
        f.asked = true;
        CHECK_FALSE(p.Tick(f, 1000));
        f.asked = false;   // (done, and refused or waiting for the clipboard)
        for (std::uint64_t t = 1250; t < 60000; t += 250) CHECK_FALSE(p.Tick(f, t));
        f.guest_in = true, f.idle = false;   // (in a game later: a drop is tried again as ever)
        CHECK_FALSE(p.Tick(f, 60000));
        f.guest_in = false, f.idle = true;
        CHECK_FALSE(p.Tick(f, 61000));
        CHECK(p.Tick(f, 61000 + CoopAutoRejoin::kFirstRetryMs));
    }
}
