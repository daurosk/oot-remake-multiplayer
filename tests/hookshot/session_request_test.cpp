// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's one-shot Host or Join (hookshot/src/coop_session_request.h): taken once, deleted before it is checked,
// and never done when old, broken, not deletable, or with co-op on already.
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "coop_auto_rejoin.h"
#include "coop_rogue_run.h"
#include "coop_session_request.h"
#include "coop_title_menu.h"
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

TEST_CASE("session request: its age, from now to the longest way from the game's process to its first update") {
    CHECK(kMaxAgeS == 300);
    CHECK(Check(Text("host", kNow), kNow).action);
    CHECK(Check(Text("host", kNow - 250), kNow).action);         // (a cold shader cache)
    CHECK_FALSE(Check(Text("host", kNow - 3600), kNow).action);   // (left by a start that failed: a later start is solo)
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
    CHECK_FALSE(s.Step(1000 + kStartDelayMs, false, false));
}

TEST_CASE("session request: done once, when the title is up, and never again") {
    const fs::path file = TempDir() / kFile;
    Put(file, Text("join"));
    Start s;
    CHECK(s.Look(file, kNow, 1000, false) == "join, made 20 s ago");
    CHECK(s.Looked());
    CHECK(s.Pending());
    CHECK_FALSE(s.Step(1000, false, false));
    CHECK_FALSE(s.Step(1000 + kStartDelayMs - 1, false, false));
    const auto got = s.Step(1000 + kStartDelayMs, false, false);
    REQUIRE(got);
    CHECK(*got == Action::join);
    CHECK_FALSE(s.Pending());
    CHECK_FALSE(s.Step(1000 + kStartDelayMs + 250, false, false));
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
    CHECK_FALSE(on.Step(1250, true, false));
    CHECK_FALSE(on.Pending());
    CHECK_FALSE(on.Step(1000 + kStartDelayMs, false, false));   // (that session ended meanwhile: still dropped)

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

TEST_CASE("session request: the launcher's newer file moved over the old one is read whole, and none is left") {
    const fs::path file = TempDir() / kFile;
    const fs::path fresh = file.parent_path() / "session-request.ini.new";
    Put(file, Text("host", kNow - kMaxAgeS - 60));   // (made when the start began, a build ago)
    Put(fresh, Text("host", kNow - 5));
    fs::rename(fresh, file);
    const auto got = Take(file, kNow);
    REQUIRE(got);
    REQUIRE(got->action);
    CHECK(got->age_s == 5);
    CHECK_FALSE(fs::exists(file));
    const std::string whole = Text("host");   // (one cut short anywhere never does another thing than asked)
    for (std::size_t n = 0; n < whole.size(); ++n) {
        const Read r = Check(std::string_view(whole).substr(0, n), kNow);
        CHECK((!r.action || *r.action == Action::host));
    }
}

TEST_CASE("session request: that it came to nothing is said once, and only of the request's own Host or Join") {
    using Say = Outcome::Say;
    const Outcome::Facts before{7, 3, true, false};   // (an older failure is not the request's)
    Outcome::Facts f = before;
    Outcome none;
    CHECK(none.Step({8, 4, true, false}, 1000) == Say::nothing);   // (no request: never)

    Outcome refused;
    refused.Asked(before, 1000);
    CHECK(refused.Step(f, 1250) == Say::nothing);
    f.page_gen = 8;
    CHECK(refused.Step(f, 1500) == Say::page);
    CHECK(refused.Step(f, 1750) == Say::nothing);

    Outcome failed;
    failed.Asked(before, 1000);
    CHECK(failed.Step({7, 4, false, false}, 1250) == Say::nothing);   // (joining)
    CHECK(failed.Step({7, 4, true, false}, 1500) == Say::failed);
    CHECK(failed.Step({7, 4, true, false}, 1750) == Say::nothing);

    Outcome in;
    in.Asked(before, 1000);
    CHECK(in.Step({7, 4, false, true}, 1250) == Say::nothing);
    CHECK(in.Step({8, 5, true, false}, 1500) == Say::nothing);   // (later in the game: not the request's any more)

    Outcome by_hand;
    by_hand.Asked(before, 1000);
    by_hand.Forget();   // (the player's own Host, Join or Leave)
    CHECK(by_hand.Step({8, 5, true, false}, 1250) == Say::nothing);

    Outcome late;
    late.Asked(before, 1000);
    CHECK(late.Step({7, 4, false, false}, 1000 + kOutcomeMs) == Say::nothing);
    CHECK(late.Step({8, 4, true, false}, 1250 + kOutcomeMs) == Say::nothing);
}

TEST_CASE("session request: a solo trial waits for the title's buttons, then is done once") {
    const fs::path file = TempDir() / kFile;
    Put(file, Text("trial"));
    Start s;
    CHECK(s.Look(file, kNow, 1000, false) == "trial, made 20 s ago");
    CHECK(s.Trial());
    CHECK_FALSE(s.TrialPage());
    CHECK_FALSE(s.Step(1000 + kStartDelayMs - 1, false, true));
    for (std::uint64_t at = 1000 + kStartDelayMs; at < 90000; at += 250) CHECK_FALSE(s.Step(at, false, false));   // (a slow start)
    CHECK(s.Pending());
    const auto got = s.Step(90000, false, true);
    REQUIRE(got);
    CHECK(*got == Action::trial);
    CHECK_FALSE(s.Step(90250, false, true));
    CHECK(s.Trial());   // (Skip title screen's hold lasts the start)
    CHECK_FALSE(s.SayLocalTrial(90250, true));

    Put(file, Text("trial"));
    Start late;   // (never after its time, ready or not; said, as it is no session's doing)
    late.Look(file, kNow, 1000, false);
    CHECK_FALSE(late.Step(1000 + kTrialWaitMs - 1, false, false));
    CHECK(late.Pending());
    CHECK_FALSE(late.Step(1000 + kTrialWaitMs, false, true));
    CHECK_FALSE(late.Pending());
    CHECK(late.TrialLate());
    CHECK_FALSE(late.Step(1250 + kTrialWaitMs, false, true));

    Put(file, Text("trial"));
    Start on;   // (the player hosts or joins by hand meanwhile)
    on.Look(file, kNow, 1000, false);
    CHECK_FALSE(on.Step(9000, true, true));
    CHECK_FALSE(on.Pending());
    CHECK_FALSE(on.TrialLate());
}

TEST_CASE("session request: Start run's own refusals are what a trial from the launcher is told") {
    CoopRogue::StartAsk good;   // (MenuStart asks this anew: the title, no session)
    good.folder_switch = good.file = true;
    CHECK(CoopRogue::StartProblem(good) == "");
    CoopRogue::StartAsk a = good;
    a.folder_switch = false;
    CHECK(CoopRogue::StartProblem(a) == "Not on this version.");
    a = good, a.file = false;
    CHECK(CoopRogue::StartProblem(a) == "Load or save a story file first.");
    a = good, a.race = true;
    CHECK(CoopRogue::StartProblem(a) != "");
    a = good, a.run = CoopRogue::RunState::waves;
    CHECK(CoopRogue::StartProblem(a) == "A run is on already.");
}

TEST_CASE("session request: a trial in this PC's local co-op is not done and said once, when the title is up") {
    const fs::path file = TempDir() / kFile;
    Put(file, Text("trial"));
    Start s;
    CHECK(s.Look(file, kNow, 1000, true) == "not done: this is a game of this PC's local co-op");
    CHECK_FALSE(s.Pending());
    CHECK_FALSE(s.Trial());
    CHECK_FALSE(s.SayLocalTrial(1000, true));
    CHECK_FALSE(s.SayLocalTrial(9000, false));
    CHECK(s.SayLocalTrial(9250, true));
    CHECK_FALSE(s.SayLocalTrial(9500, true));
    Put(file, Text("host"));   // (host and join as before: the log only)
    Start host;
    host.Look(file, kNow, 1000, true);
    CHECK_FALSE(host.SayLocalTrial(9000, true));
}

TEST_CASE("session request: host with a mode") {
    const Read trial = Check(Text("host") + "mode = trial\r\n", kNow);
    REQUIRE(trial.action);
    CHECK(*trial.action == Action::host);
    CHECK(trial.trial_page);
    CHECK_FALSE(trial.mode_unknown);
    CHECK_FALSE(Check(Text("host"), kNow).trial_page);
    CHECK_FALSE(Check(Text("join") + "mode = trial\r\n", kNow).trial_page);

    const fs::path file = TempDir() / kFile;
    Put(file, Text("host") + "mode = race\r\n");
    Start s;
    CHECK(s.Look(file, kNow, 1000, false) ==
          "host, made 20 s ago; a mode this version does not know: hosted without it");
    CHECK_FALSE(s.TrialPage());
    CHECK_FALSE(s.Trial());
    const auto got = s.Step(1000 + kStartDelayMs, false, false);   // (a host waits for no title, as before)
    REQUIRE(got);
    CHECK(*got == Action::host);

    Put(file, Text("host") + "mode = trial\r\n");
    Start page;
    CHECK(page.Look(file, kNow, 1000, false) == "host with the Trial page, made 20 s ago");
    CHECK(page.Trial());
    CHECK(page.Step(1000 + kStartDelayMs, false, false));
    CHECK(page.TrialPage());
}

TEST_CASE("session request: the Trial page opens once hosted, never after a refused or failed host") {
    PageAfterHost p;
    CHECK_FALSE(p.Step({3, false, true, true}));   // (nothing asked)
    p.Asked(3, 4);
    CHECK_FALSE(p.Step({4, false, false, true}));   // (starting)
    CHECK_FALSE(p.Step({4, false, true, false}));   // (the title is not up yet)
    CHECK(p.Step({4, false, true, true}));
    CHECK_FALSE(p.Step({4, false, true, true}));

    PageAfterHost refused;
    refused.Asked(3, 3);
    CHECK_FALSE(refused.Waits());
    CHECK_FALSE(refused.Step({4, false, true, true}));   // (the player's own Host later)

    PageAfterHost failed;
    failed.Asked(3, 4);
    CHECK_FALSE(failed.Step({4, true, false, true}));
    CHECK_FALSE(failed.Step({4, false, true, true}));

    PageAfterHost other;
    other.Asked(3, 4);
    CHECK_FALSE(other.Step({5, false, true, true}));   // (another session)
    CHECK_FALSE(other.Waits());
}

TEST_CASE("session request: Skip title screen does not choose Continue in a start for Trial of Courage") {
    CoopTitleMenu::SkipTitleInput in;
    CHECK(CoopTitleMenu::SkipTitleHold(in) == nullptr);
    in.trial_asked = true;
    CHECK(CoopTitleMenu::SkipTitleHold(in) != nullptr);
}
