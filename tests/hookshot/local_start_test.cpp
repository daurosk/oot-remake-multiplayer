// SPDX-License-Identifier: GPL-3.0-or-later
// Local co-op started from the game (hookshot/src/coop_local_start.h): this game's player number, the session an extra
// game was started into, the launcher's answer and the line the page shows for it, and the launcher's command line.
#include <doctest/doctest.h>

#include <set>
#include <string>

#include "coop_local_start.h"
#include "hos_coop_restart.h"

using namespace CoopLocalStart;

TEST_CASE("local start: the player number comes from the game's folder") {
    CHECK(PlayerOf(std::filesystem::path("C:/kit/hookshot/game")) == 1);
    CHECK(PlayerOf(std::filesystem::path("C:/kit/hookshot/game/local-players/player2")) == 2);
    CHECK(PlayerOf(std::filesystem::path("C:/kit/hookshot/game/local-players/Player4/")) == 4);   // (case, a slash)
    CHECK(PlayerOf(std::filesystem::path("C:/kit/hookshot/game/local-players/player1")) == 1);   // (game 1 is the kit's)
    CHECK(PlayerOf(std::filesystem::path("C:/kit/hookshot/game/nucleus-players/player2")) == 1);   // (Nucleus: not ours)
    CHECK(PlayerOf(std::filesystem::path("C:/kit/hookshot/game/local-players/player22")) == 1);
}

// fix-v4-local-restart (audit-0140-game finding 1, audit-0140-kit F1): on Longshot v4 every player's game is the same
// program and game folder (the module's game folder is <version>\squadala for all of them), played with its own
// profile: <home>\profile is player 1, profileB-D players 2-4 (kit-paths.ps1 Get-KitV4ProfileDir).
TEST_CASE("local start: v4: the player number comes from the game's profile, not its folder") {
    CHECK(PlayerOfProfile("C:\\Users\\p\\AppData\\Local\\Squadala\\profile") == 1);
    CHECK(PlayerOfProfile("C:\\Users\\p\\AppData\\Local\\Squadala\\profileB") == 2);
    CHECK(PlayerOfProfile("C:/Squadala/ProfileD/") == 4);   // (case, a slash)
    CHECK(PlayerOfProfile("C:\\Squadala\\profileI") == 9);
    CHECK(PlayerOfProfile("C:\\Squadala\\profileA") == 0);   // (player 1 is "profile")
    CHECK(PlayerOfProfile("C:\\Squadala\\profileJ") == 0);
    CHECK(PlayerOfProfile("C:\\Squadala\\profiles") == 0);
    CHECK(PlayerOfProfile("C:\\Squadala\\myprofile") == 0);
    CHECK(PlayerOfProfile("") == 0);
    const std::filesystem::path module_home("C:/Squadala/versions/4.0.1/squadala");   // (every v4 game's GameDir)
    CHECK(ThisPlayer(module_home, "C:\\Squadala\\profileC") == 3);
    CHECK(ThisPlayer(module_home, "C:\\Squadala\\profile") == 1);
    CHECK(ThisPlayer(module_home, "C:\\Squadala\\other") == 1);   // (a profile that is not one of the kit's: game 1)
    CHECK(ThisPlayer(module_home, "") == 1);                        // (unset: v3's rule)
    CHECK(ThisPlayer(std::filesystem::path("C:/kit/game/local-players/player3"), nullptr) == 3);   // (v3 unchanged)
}

TEST_CASE("local start: v4: the session's other players are found by their profiles' coop.ini") {
    const std::filesystem::path p1("C:/Squadala/profile");
    CHECK(ProfileOf(p1, 1) == std::filesystem::path("C:/Squadala/profile"));
    CHECK(ProfileOf(p1, 2) == std::filesystem::path("C:/Squadala/profileB"));
    CHECK(ProfileOf(std::filesystem::path("C:/Squadala/profileC/"), 4) == std::filesystem::path("C:/Squadala/profileD"));
    const std::filesystem::path module_home("C:/Squadala/versions/4.0.1/squadala");
    // (the kit's Write-KitLocalPlayer -V4 writes <profileN>\squadala\coop.ini; the old code read
    // <module home>\local-players\playerN\coop.ini, which no v4 start writes, so a restarted game 1 made a new session)
    CHECK(PlayerCoopIni(module_home, "C:/Squadala/profile", 3) == std::filesystem::path("C:/Squadala/profileC/squadala/coop.ini"));
    CHECK(PlayerCoopIni(std::filesystem::path("C:/kit/game"), nullptr, 2) ==
          std::filesystem::path("C:/kit/game/local-players/player2/coop.ini"));   // (v3 unchanged)
    CHECK(PlayerCoopIni(std::filesystem::path("C:/kit/game"), "", 2) == std::filesystem::path("C:/kit/game/local-players/player2/coop.ini"));
}

TEST_CASE("local start: v4: games 2-4 of a local session restart as game 1 does, never through Start Squadala.bat") {
    // (coop_ui_restart_os.cpp LocalMark: OOT_COOP_LOCAL_HOST for game 1, a local seat's mark for games 2-4)
    const auto how = [](const char* local_host, const char* profile) {
        const char* mark = local_host != nullptr && *local_host != 0 ? local_host : LocalSeat(profile) ? "local-seat" : nullptr;
        return hos_coop_restart_how("1", "C:\\Squadala", mark, nullptr, 1, 1);
    };
    CHECK(LocalSeat("C:\\Squadala\\profileB"));
    CHECK(LocalSeat("C:\\Squadala\\profileD"));
    CHECK_FALSE(LocalSeat("C:\\Squadala\\profile"));
    CHECK_FALSE(LocalSeat(nullptr));
    CHECK_FALSE(LocalSeat(""));
    CHECK(how("50123:pw", "C:\\Squadala\\profile") == HOS_COOP_RESTART_DIRECT);    // (game 1: as before)
    CHECK(how(nullptr, "C:\\Squadala\\profileB") == HOS_COOP_RESTART_DIRECT);      // (game 2: was KIT_SPAWN)
    CHECK(how(nullptr, "C:\\Squadala\\profileD") == HOS_COOP_RESTART_DIRECT);
    CHECK(how(nullptr, "C:\\Squadala\\profile") == HOS_COOP_RESTART_KIT_SPAWN);   // (a game alone: the kit's start)
    CHECK(how(nullptr, nullptr) == HOS_COOP_RESTART_KIT_SPAWN);
}

TEST_CASE("local start: an extra game's session is its coop.ini's 127.0.0.1, port and password") {
    const auto s = SessionOf("# Local co-op\r\nserver = 127.0.0.1\r\nport = 27561\r\nname = Player 2\r\npassword = abc\r\n");
    REQUIRE(s);
    CHECK(s->port == 27561);
    CHECK(s->password == "abc");
    const auto colon = SessionOf("server = localhost:27562\npassword = x\n");
    REQUIRE(colon);
    CHECK(colon->port == 27562);
    CHECK_FALSE(SessionOf("server = 203.0.113.5\nport = 27561\npassword = abc\n"));   // (a friend's: not this PC's)
    CHECK_FALSE(SessionOf("server = 127.0.0.1\nport = 27561\n"));                     // (no password: not the launcher's)
    CHECK_FALSE(SessionOf(""));
}

TEST_CASE("local start: instances.txt gives the session's games") {
    CHECK(GamesListed("2=C:\\g\\local-players\\player2\r\n3=C:\\g\\local-players\\player3\r\n") == 3);
    CHECK(GamesListed("2=a\n") == 2);
    CHECK(GamesListed("") == 0);
    CHECK(GamesListed("x=1\n") == 0);
}

TEST_CASE("local start: the launcher's answer and the page's line for it") {
    CHECK_FALSE(ParseResult(""));   // (not written yet)
    const auto all = ParseResult("started=2,3\r\nrunning=\r\nfailed=\r\nproblem=\r\n");
    REQUIRE(all);
    CHECK(all->started == std::vector<int>{2, 3});
    CHECK(ResultNote(*all) == "Started: player 2 and 3. They join soon.");
    // fewer than asked: one did not start (the most important line), one ran already
    const auto some = ParseResult("started=2\r\nrunning=4\r\nfailed=3\r\nproblem=Player 3's game did not start: x\r\n");
    REQUIRE(some);
    CHECK(some->running == std::vector<int>{4});
    CHECK(some->failed == std::vector<int>{3});
    CHECK(some->problem == "Player 3's game did not start: x");
    CHECK(ResultNote(*some) == "Did not start: player 3.");
    // a game closed and started again: only the missing one; all running already
    const auto none = ParseResult("started=\r\nrunning=2,3\r\nfailed=\r\nproblem=\r\n");
    REQUIRE(none);
    CHECK(ResultNote(*none) == "Windows placed.");   // (row R2: Place's line when nothing else happened)
    const auto stopped = ParseResult("started=\r\nrunning=\r\nfailed=\r\nproblem=The launcher stopped: x\r\n");
    REQUIRE(stopped);
    CHECK(ResultNote(*stopped) == "Not started: see Start's help.");
    // every line fits a native list line (CoopPauseTab::kListLineChars, 46)
    auto worst = ParseResult("started=2,3,4\nrunning=\nfailed=2,3,4\nproblem=\n");
    REQUIRE(worst);
    CHECK(ResultNote(*worst).size() <= 46);
    worst->failed.clear();
    CHECK(ResultNote(*worst).size() <= 46);
}

TEST_CASE("local start: a session password is 12 letters and digits, another each time") {
    std::set<std::string> seen;
    for (std::uint64_t seed : {1ull, 2ull, 0ull, 0xdeadbeefull, 1ull << 40}) {
        const std::string p = NewPassword(seed);
        CHECK(p.size() == 12);
        for (const char c : p) CHECK(((c >= 'a' && c <= 'z') || (c >= '2' && c <= '9')));
        seen.insert(p);
    }
    CHECK(seen.size() == 5);
}

TEST_CASE("local start: the launcher's command line keeps a folder with spaces one argument") {
    Session s;
    s.port = 27560;
    s.password = "pw2abc";
    const std::string cmd = CommandLine(std::filesystem::path("C:/OOT REMAKE/kit"),
                                        std::filesystem::path("C:/OOT REMAKE/kit/hookshot/game/longshot.exe"), 3, s,
                                        4242, std::filesystem::path("C:/OOT REMAKE/kit/hookshot/game/local-players/r.txt"));
    CHECK(cmd.rfind("powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"", 0) == 0);
    CHECK(cmd.find("local-coop-start.ps1\"") != std::string::npos);
    CHECK(cmd.find(" -Kit \"C:") != std::string::npos);
    CHECK(cmd.find("OOT REMAKE") != std::string::npos);
    CHECK(cmd.find(" -Players 3 -Port 27560 -Password \"pw2abc\" -HostPid 4242 -Result \"") != std::string::npos);
    // more than the most: the most
    CHECK(CommandLine("k", "e", 9, s, 0, "r").find(" -Players 4 ") != std::string::npos);
}

TEST_CASE("local start: row 446: a game started alone restarts at Start to fill its part, a kit-started one never") {
    CHECK(RestartWanted(nullptr, nullptr));                  // (started alone: no shape, no local session)
    CHECK(RestartWanted("", ""));
    CHECK_FALSE(RestartWanted("938:984", "27560:pw"));       // (the kit's game 1 of a local session)
    CHECK_FALSE(RestartWanted(nullptr, "27560:pw"));         // (the kit's game 1 on a screen too small for a shape)
    CHECK_FALSE(RestartWanted("2.3889", nullptr));           // (the player's own HOS_ASPECT: kept, no restart)
    Session s;
    s.port = 27560;
    s.password = "pw";
    LineFlags restart;
    restart.restart = true;
    const std::string with = CommandLine("k", "e", 2, s, 4242, "r", restart);
    CHECK(with.size() >= 9);
    CHECK(with.compare(with.size() - 9, 9, " -Restart") == 0);
    CHECK(CommandLine("k", "e", 2, s, 4242, "r").find("-Restart") == std::string::npos);
    CHECK(CommandLine("k", "e", 2, s, 0, "r", restart).find("-Restart") == std::string::npos);   // (no pid: nothing to restart)
}

TEST_CASE("local start: row R2: the launcher's new answer keys, read by name") {
    const auto ask = ParseResult("started=\nrunning=2,3\nfailed=\nproblem=\nrestart=1,2,3\nrestarted=\nlost=\nnotrefit=\n");
    REQUIRE(ask);
    CHECK(ask->restart == std::vector<int>{1, 2, 3});   // (game 1 can be one: 1..9 there)
    CHECK(ask->restarted.empty());
    const auto done = ParseResult("notrefit=1\nrestarted=2, 3\nstarted=4\nlost=\nrunning=\nfailed=\nproblem=\n");
    REQUIRE(done);
    CHECK(done->restarted == std::vector<int>{2, 3});
    CHECK(done->notrefit == std::vector<int>{1});
    CHECK(done->started == std::vector<int>{4});
    const auto lost = ParseResult("started=\nlost=1\nrestarted=1\n");
    REQUIRE(lost);
    CHECK(lost->lost == std::vector<int>{1});
    // an older launcher's answer (no new keys): all empty, as before
    const auto old = ParseResult("started=2\nrunning=\nfailed=\nproblem=\n");
    REQUIRE(old);
    CHECK((old->restart.empty() && old->restarted.empty() && old->lost.empty() && old->notrefit.empty()));
    // started=, running=, failed= stay 2..9 (game 1 is never started or counted there)
    CHECK(ParseResult("started=1,2\n")->started == std::vector<int>{2});
}

TEST_CASE("local start: rows 557/562: the launcher's working line, and the wait counts silence") {
    CHECK(ParseWorking("working=Starting game 2...\r\n") == std::optional<std::string>("Starting game 2..."));
    CHECK_FALSE(ParseWorking(""));                                   // (nothing yet)
    CHECK_FALSE(ParseWorking("started=2\r\nworking=Starting game 2...\r\n"));   // (the answer is there)
    CHECK_FALSE(ParseResult("working=Starting game 2...\r\n"));   // (to ParseResult, an older module's too, no answer)
    const auto cut = ParseWorking("working=" + std::string(80, 'x') + "\n");
    REQUIRE(cut);
    CHECK(cut->size() == kWorkingChars);
    // the launcher's process gone with no answer: did not answer, at once
    CHECK(WaitVerdict(1000, 0, Launcher::kEnded) == Waited::kGone);
    // still running: a long silence is fine (a first start of game 2 waits up to 120 s for its window alone)
    CHECK(WaitVerdict(kAnswerMs + 1, 0, Launcher::kRunning) == Waited::kWait);
    CHECK(WaitVerdict(kHungMs + 1, 0, Launcher::kRunning) == Waited::kSilent);
    CHECK(WaitVerdict(kHungMs + 500, 1000, Launcher::kRunning) == Waited::kWait);   // (counted from the last word)
    // not watched: the shorter silence
    CHECK(WaitVerdict(kAnswerMs, 0, Launcher::kUnknown) == Waited::kWait);
    CHECK(WaitVerdict(kAnswerMs + 1, 0, Launcher::kUnknown) == Waited::kSilent);
    CHECK(WaitVerdict(0, 5000, Launcher::kUnknown) == Waited::kWait);   // (a clock behind the last word)
    CHECK(kAnswerMs > 120000);   // (longer than any one wait of the kit's, which may have no working line between)
}

TEST_CASE("local start: fix-local-pad-assign-0151: player 1's claimed controller, in the working lines and the answer") {
    CHECK(ParsePlayer1Pad("working=Starting game 2...\r\npad1=2\r\n") == std::optional<int>(2));
    CHECK(ParsePlayer1Pad("started=2\r\nrunning=\r\nfailed=\r\nproblem=\r\npad1=none\r\n") == std::optional<int>(-1));
    CHECK(ParsePlayer1Pad("pad1 = 8\n") == std::optional<int>(8));
    CHECK(ParsePlayer1Pad("pad1=NONE\n") == std::optional<int>(-1));
    CHECK_FALSE(ParsePlayer1Pad("working=Starting game 2...\r\n"));   // (nothing claimed, or an older launcher)
    CHECK_FALSE(ParsePlayer1Pad("pad1=\r\n"));
    CHECK_FALSE(ParsePlayer1Pad("pad1=0\n"));    // (0 is "every pad": never a claim)
    CHECK_FALSE(ParsePlayer1Pad("pad1=9\n"));    // (past the 8 pads Hookshot opens)
    CHECK_FALSE(ParsePlayer1Pad("pad1=2x\n"));
    CHECK_FALSE(ParsePlayer1Pad("pad1=-1\n"));
    // (the working line and the answer read as before with it there)
    CHECK(ParseWorking("working=Starting game 2...\r\npad1=2\r\n") == std::optional<std::string>("Starting game 2..."));
    CHECK(ParseResult("started=2\r\npad1=1\r\n")->started == std::vector<int>{2});
}

TEST_CASE("local start: row R2: the note's order and every line within 46 letters") {
    const auto note = [](const char* text) { return ResultNote(*ParseResult(text)); };
    // lost > failed > ask > restarted (+started) > started > notrefit > placed
    CHECK(note("started=4\nfailed=3\nrestart=2\nrestarted=2\nlost=2,3,4\nnotrefit=1\n") == "Did not come back: player 2, 3, 4.");
    CHECK(note("started=4\nfailed=3\nrestart=2\nrestarted=2\nnotrefit=1\n") == "Did not start: player 3.");
    CHECK(note("started=4\nrestart=2,3,4\nrestarted=2\nnotrefit=1\n") == "Everyone save, then Yes: restarts 2, 3, 4.");
    CHECK(note("started=\nrestart=1,2,3\n") == "Everyone save, then Yes: all games restart.");
    CHECK(note("started=4\nrestarted=2,3\nnotrefit=1\n") == "Restarted 2, 3; started 4. They join soon.");
    CHECK(note("started=\nrestarted=2,3\nnotrefit=1\n") == "Restarted to fit: player 2, 3.");
    CHECK(note("started=2\nnotrefit=1\n") == "Started: player 2. They join soon.");
    CHECK(note("started=\nrunning=2\nnotrefit=2\n") == "Placed; not refit: 2 (see help).");
    CHECK(note("started=\nrunning=2,3\n") == "Windows placed.");   // (Place with nothing else; was "Every game runs already.")
    // the 46-letter table at its longest
    for (const char* text :
         {"started=\nlost=1,2,3,4\n", "started=\nfailed=2,3,4\n", "started=\nrestart=2,3,4\n", "started=\nrestart=1,2,3,4\n",
          "started=\nrestarted=1,2,3,4\n", "started=3,4\nrestarted=1,2\n", "started=4\nrestarted=1,2,3\n",
          "started=2,3,4\n", "started=\nnotrefit=1,2,3,4\n", "started=\nrunning=2\n", "started=\nproblem=x\n"}) {
        CAPTURE(text);
        CHECK(note(text).size() <= 46);
    }
    // the help: why not refit, and a whole-session restart's picture
    CHECK(ResultHelp(*ParseResult("started=\nnotrefit=1\n")) == "Restart Squadala to refit game 1.");
    CHECK(ResultHelp(*ParseResult("started=\nnotrefit=2\n")).find("Game 2 was not started by this Place") == 0);
    CHECK(ResultHelp(*ParseResult("started=\nnotrefit=2,3\n")).find("Games 2 and 3 were not started") == 0);
    CHECK(ResultHelp(*ParseResult("started=\nrestart=1,2\n")).find("When all games restart") == 0);
    CHECK(ResultHelp(*ParseResult("started=\nrestart=2\n")).empty());
    CHECK(ResultHelp(*ParseResult("started=\nrunning=2\n")).empty());
}

TEST_CASE("local start: row R2: Place's confirming press, -Reshape, -KeepHost in the job and -PlaceOnly") {
    CHECK(ParseAsk("3").games == 3);
    CHECK(ParseAsk("3").reshape.empty());
    const Ask confirmed = ParseAsk("3 1,2,3");
    CHECK(confirmed.games == 3);
    CHECK(confirmed.reshape == std::vector<int>{1, 2, 3});
    Session s;
    s.port = 27560;
    s.password = "pw";
#ifdef _WIN32   // (the powershell lines; the Linux kit's: "the Linux launcher's line" below)
    LineFlags place;   // (a plain Place: the first press)
    LauncherLines l = Lines("k", "e", 3, s, 4242, "r", place);
    CHECK(l.line.find("-Reshape") == std::string::npos);
    CHECK(l.line.find("-KeepHost") == std::string::npos);   // (out of the job: no -KeepHost)
    CHECK(l.in_job == l.line + " -KeepHost");                // (in it: the same line, -KeepHost)
    LineFlags again;
    again.reshape = {2, 3};
    l = Lines("k", "e", 3, s, 4242, "r", again);
    CHECK(l.line.find(" -Reshape \"2,3\"") != std::string::npos);
    CHECK(l.in_job.find(" -Reshape \"2,3\"") != std::string::npos);   // (the same list)
    CHECK(l.in_job.find(" -KeepHost") != std::string::npos);
    CHECK(l.line.find("-KeepHost") == std::string::npos);
    LineFlags restart;   // (row 446's -Restart: the same rule, kept in the job and -KeepHost with it)
    restart.restart = true;
    l = Lines("k", "e", 2, s, 4242, "r", restart);
    CHECK(l.line.find(" -Restart") != std::string::npos);
    CHECK(l.in_job.find(" -Restart -KeepHost") != std::string::npos);
    LineFlags only;   // (the auto move-only order: -PlaceOnly, never -Reshape or -Restart)
    only.place_only = true;
    only.reshape = {1, 2};
    only.restart = true;
    l = Lines("k", "e", 3, s, 4242, "r", only);
    CHECK(l.line.find(" -PlaceOnly") != std::string::npos);
    CHECK(l.line.find("-Reshape") == std::string::npos);
    CHECK(l.line.find("-Restart") == std::string::npos);
    CHECK(l.in_job.find(" -PlaceOnly -KeepHost") != std::string::npos);
#else
    LineFlags only;   // (the same rules in the Linux kit's words)
    only.place_only = true;
    only.reshape = {1, 2};
    only.restart = true;
    const LauncherLines l = Lines("k/data", "e", 3, s, 4242, "r", only);
    CHECK(l.line.find(" '--place-only'") != std::string::npos);
    CHECK(l.line.find("--reshape") == std::string::npos);
    CHECK(l.line.find("--restart") == std::string::npos);
    CHECK(l.in_job == l.line + " '--keep-host'");
#endif
}

TEST_CASE("local start: the Linux launcher's line: local-coop.sh --add beside the kit's data folder, every argument one word") {
    Session s;
    s.port = 27561;
    s.password = "it's \"x\" $(no)";
    const std::filesystem::path kit("/home/a b/Squadala files/data");
    CHECK(ShellScript(kit) == std::filesystem::path("/home/a b/Squadala files/scripts/local-coop.sh"));
    CHECK(ShellScript(std::filesystem::path("/k/data/")) == std::filesystem::path("/k/scripts/local-coop.sh"));
    LineFlags restart;
    restart.restart = true;
    restart.reshape = {2, 3};
    const std::vector<std::string> args = ShellArgs(kit, "/x/longshot-game", 9, s, 4242, "/r/start-result.txt", restart);
    const std::vector<std::string> want = {"bash", "/home/a b/Squadala files/scripts/local-coop.sh", "--add", "--exe",
                                           "/x/longshot-game", "--players", "4", "--port", "27561", "--password",
                                           "it's \"x\" $(no)", "--host-pid", "4242", "--result", "/r/start-result.txt",
                                           "--restart", "--reshape", "2,3"};
    CHECK(args == want);
    CHECK(ShellArgs(kit, "e", 2, s, 0, "r", restart).end()[-3] == "r");   // (no pid: no --restart)
    // the line and back: the same words (spaces, quotes, $ and an empty one), never a shell's reading
    std::vector<std::string> odd = args;
    odd.emplace_back("");
    odd.emplace_back("''");
    odd.emplace_back("a'b'c");
    const std::string line = ShellLine(odd);
    CHECK(line.rfind("'bash' '/home/a b/Squadala files/scripts/local-coop.sh' '--add'", 0) == 0);
    CHECK(line.find("'it'\\''s \"x\" $(no)'") != std::string::npos);
    CHECK(SplitShellLine(line) == odd);
    CHECK(SplitShellLine("bash  'a b'   c") == std::vector<std::string>{"bash", "a b", "c"});
    // anything ShellLine never writes: nothing (Launch starts nothing)
    CHECK(SplitShellLine("'open").empty());
    CHECK(SplitShellLine("a \"b c\"").empty());
    CHECK(SplitShellLine("a $(b)").empty());
    CHECK(SplitShellLine("a \\b").empty());
    CHECK(SplitShellLine("").empty());
}

TEST_CASE("local start: row R2 [R1]: the auto move-only order fires once when a game dropped and came back") {
    AutoPlace a;
    std::uint64_t t = 1000;
    CHECK_FALSE(a.Step(t, 3, true));   // (the first count: the lowest)
    CHECK_FALSE(a.Step(t += 5000, 3, true));   // (held, never rose: nothing)
    CHECK_FALSE(a.Step(t += 100, 2, true));    // (game 2 dropped: Longshot's own restart)
    CHECK_FALSE(a.Step(t += 2000, 3, true));   // (came back: not before kSettleMs)
    CHECK_FALSE(a.Step(t += kSettleMs - 1, 3, true));
    CHECK(a.Step(t += 1, 3, true));            // (held kSettleMs: one order)
    CHECK_FALSE(a.Step(t += 10000, 3, true));  // (once a rise)
    // a rise that does not hold long enough (dropped again) waits for the count to hold
    CHECK_FALSE(a.Step(t += 100, 2, true));
    CHECK_FALSE(a.Step(t += 100, 3, true));
    CHECK_FALSE(a.Step(t += 1000, 2, true));
    CHECK_FALSE(a.Step(t += 1000, 3, true));
    CHECK(a.Step(t += kSettleMs, 3, true));
    // never while the launcher is asked or awaited, or a restart ask stands: the count there is the new lowest
    CHECK_FALSE(a.Step(t += 100, 2, true));
    CHECK_FALSE(a.Step(t += 100, 3, false));   // (came back while not allowed)
    CHECK_FALSE(a.Step(t += kSettleMs * 2, 3, false));
    CHECK_FALSE(a.Step(t += kSettleMs * 2, 3, true));   // (allowed again: no rise since)
    // a game closed for good: no rise, no order (it is never started again by it)
    CHECK_FALSE(a.Step(t += 100, 2, true));
    CHECK_FALSE(a.Step(t += kSettleMs * 5, 2, true));
    // a new session forgets it
    a.Reset();
    CHECK_FALSE(a.Step(t += 100, 1, true));
    CHECK_FALSE(a.Step(t += kSettleMs * 2, 1, true));
}
