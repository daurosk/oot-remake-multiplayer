// SPDX-License-Identifier: GPL-3.0-or-later
// Local co-op started from the game (the Local co-op page's Start; owner 2026-11-24: two to four games on one PC, one
// click, not split screen). Game 1, the game the player is in, hosts a private game for this PC only (CoopPause's
// LocalHostStep, the listener on 127.0.0.1) and runs the kit's launcher, scripts\local-coop-start.ps1, which starts
// the games of players 2 to N that do not run yet into it: the same folders, files, controllers and frame cap as
// Start Squadala's local co-op start (scripts\local-coop.ps1, one home for both). Each extra game is its own player:
// its own slot, colour (by player number until they pick one) and name, from its own folder
// <game>\local-players\playerN.
//
// The pure parts are here (tests/hookshot/local_start_test.cpp); the process and the port are coop_local_start_os.cpp.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopLocalStart {

// The launcher, in the kit's scripts folder.
inline constexpr const char* kScript = "local-coop-start.ps1";
// The Linux kit's launcher (design-linux-local-coop phase 4): <kit>/scripts/local-coop.sh --add, where the kit
// (CoopFiles::FindKit) is the Linux kit's data/ folder, so the script is in the folder beside it.
inline constexpr const char* kShellScript = "local-coop.sh";
// What it wrote (beside the extra games' folders): <game>\local-players\start-result.txt.
inline constexpr const char* kResultFile = "start-result.txt";
// The first port tried for the session (as the launcher's Get-KitLocalPort: a Host.bat server may hold 27510).
inline constexpr std::uint16_t kFirstPort = 27560;
// The page's wait for the launcher's answer (rows 557/562: a first start of game 2 on Longshot 4, its profile and mods
// made and its window waited for, takes well over a minute, so a wait for the whole job said "did not answer" while it
// worked). It counts SILENCE, from the launcher's last word (its start, or a new working= line, ParseWorking), and
// ends early only when the launcher's process is gone with no answer (Waited). kAnswerMs: the silence allowed when its
// process cannot be watched; kHungMs: when it still runs (a launcher hung that long). A later answer is still shown.
inline constexpr std::uint64_t kAnswerMs = 180000;
inline constexpr std::uint64_t kHungMs = 900000;
// (Row 325's local co-op Field of view, 150%, is undone (owner 2026-12-08): every game keeps its player's own; neither
// the kit nor this page sets one.)

// This game's player number among this PC's games: <game>\local-players\playerN gives N (2 to 9), else 1 (game 1, or
// a game that is not one of them). Longshot v3: there every player's game is its own exe folder.
int PlayerOf(const std::filesystem::path& game_dir);

// Longshot v4: every player's game is the same program and game folder played with its own PROFILE (the kit's
// kit-paths.ps1 Get-KitV4ProfileDir: <home>\profile is player 1, profileB to profileI players 2 to 9), and the builder
// gives each game its profile in LONGSHOT_PROFILE. Unset (or ""): a v3 game.
inline constexpr const char* kProfileEnv = "LONGSHOT_PROFILE";

// The player of a v4 profile folder: "profile" 1, "profileB".."profileI" (any case, a trailing slash allowed) 2..9;
// 0 for any other folder or "". Inline: coop_ui_restart_os.cpp's restart rule asks it too.
inline int PlayerOfProfile(std::string_view profile) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    while (!profile.empty() && (profile.back() == '\\' || profile.back() == '/')) profile.remove_suffix(1);
    const std::size_t cut = profile.find_last_of("\\/");
    const std::string_view leaf = cut == std::string_view::npos ? profile : profile.substr(cut + 1);
    constexpr std::string_view kStem = "profile";
    if (leaf.size() != kStem.size() && leaf.size() != kStem.size() + 1) return 0;
    for (std::size_t i = 0; i < kStem.size(); ++i) {
        if (lower(leaf[i]) != kStem[i]) return 0;
    }
    if (leaf.size() == kStem.size()) return 1;
    const char c = lower(leaf.back());
    return c >= 'b' && c <= 'i' ? c - 'a' + 1 : 0;
}

// Whether this game is player 2 to 9 of a v4 local session ("profile": LONGSHOT_PROFILE, nullptr: not set). The kit's
// Set-KitLocalEnvironment gives OOT_COOP_LOCAL_HOST to game 1 alone, so the restart rule (hos_coop_restart_how's
// local_host) knows games 2 to 9 by their profile: they restart as game 1 does (Longshot's own restart: the same
// profile, session and window), never through Start Squadala.bat, which finds their session's games running (or their
// profile held) and starts nothing.
inline bool LocalSeat(const char* profile) {
    return profile != nullptr && PlayerOfProfile(profile) >= 2;
}

// This game's player: v4 ("profile" set): its profile's (1 when the profile is not one of the kit's); v3: PlayerOf.
int ThisPlayer(const std::filesystem::path& game_dir, const char* profile);
// Player "player"'s profile folder beside "profile" (v4; any player's profile): <home>\profile or <home>\profileB.. .
std::filesystem::path ProfileOf(const std::filesystem::path& profile, int player);
// The coop.ini the kit wrote for player "player" (2 to 9) of this PC's session (local-coop.ps1 Write-KitLocalPlayer):
// v4 <its profile>\squadala\coop.ini, v3 <game>\local-players\playerN\coop.ini.
std::filesystem::path PlayerCoopIni(const std::filesystem::path& game_dir, const char* profile, int player);

// The session an extra game was started into: its coop.ini's server 127.0.0.1 (or localhost), port and password.
struct Session {
    std::uint16_t port = 0;
    std::string password;
    bool operator==(const Session&) const = default;
};
std::optional<Session> SessionOf(std::string_view coop_ini);

// The highest player number <game>\local-players\instances.txt lists ("2=<folder>" lines), so the local session's
// games, game 1 included: 0 when it lists none.
int GamesListed(std::string_view instances_txt);

// The launcher's answer (kResultFile): the players it started, the ones that ran already and the ones that did not
// start, with its one problem line. Row R2 (design-local-seat-reshape 3.4, Longshot v4 kits only; a v3 kit never
// writes them): restart= the games whose picture no longer fits their part, asked at Place's first press (1 in it:
// the whole session, every running game listed), restarted= the ones its second press restarted, lost= restarted but
// did not come back, notrefit= moved only (not started by the kit's last start, or their player chose their own
// picture; 1: game 1 under -KeepHost). Players 1..9 there (game 1 can be one), 2..9 in the first three.
struct Result {
    std::vector<int> started, running, failed;
    std::vector<int> restart, restarted, lost, notrefit;
    std::string problem;
};
std::optional<Result> ParseResult(std::string_view text);
// The launcher's word while it works (local-coop.ps1 Write-KitLocalWorking: "working=Starting game 2..." alone in
// kResultFile until the answer replaces it), cut to a native list line (kWorkingChars); nullopt for none, or once the
// answer (started=) is there. A module before this reads only started=, so to it the file is still unwritten.
inline constexpr std::size_t kWorkingChars = 46;
std::optional<std::string> ParseWorking(std::string_view text);
// fix-local-pad-assign-0151: player 1's controller as the launcher claimed it from the setup window (local-coop.ps1
// Get-KitLocalPad1Line: "pad1=none" or "pad1=N", in its working lines and its answer), for this game, game 1, which
// set itself to controller 1 when it asked for the start (coop_pause.cpp LocalAct): -1 (CoopInput::kNone: the keyboard
// and mouse alone) or the PC's pad number 1..8; nullopt when the file says none (nothing claimed, an older launcher).
std::optional<int> ParsePlayer1Pad(std::string_view text);

// The launcher's process, as the page's wait sees it (LastLauncher): unknown (none started by this game, or it cannot be
// watched), running, or ended.
enum class Launcher { kUnknown, kRunning, kEnded };
// What the page's wait does now, no answer read yet (the launcher's state is taken BEFORE its file is read, so an
// ended one had written all it ever will): wait on; gone (it ended with no answer: "did not answer"); silent (no word
// for kHungMs while it runs, kAnswerMs when it cannot be watched: the page stops waiting but still reads a later answer).
enum class Waited { kWait, kGone, kSilent };
Waited WaitVerdict(std::uint64_t now_ms, std::uint64_t heard_ms, Launcher launcher);
// The page's line for it (at most CoopPauseTab::kListLineChars: a native list line). Most important first: lost >
// failed > restart (the ask) > restarted (+started) > started > notrefit > placed.
std::string ResultNote(const Result& r);
// What the page's help adds to the launcher's problem line for it ("" nothing): why a game was not refit, and that a
// whole-session restart gives every game its part's picture again.
std::string ResultHelp(const Result& r);

// The Local co-op page's Start (CoopPauseMenu's kLocalStart text): "3" the games, "3 2,3" Place's confirming second
// press with the games it restarts (row R2).
struct Ask {
    int games = 0;
    std::vector<int> reshape;
};
Ask ParseAsk(std::string_view text);

// Row R2 fallback switches (design-local-seat-reshape 5): off, Place never sends -Reshape (the kit still asks, the
// note says so and nothing restarts), and the auto move-only order after a game came back is never sent.
inline constexpr bool kReshapeAsk = true;
inline constexpr bool kAutoPlace = true;
// How long the session's player count must hold after it rose before the auto move-only order (the window exists).
inline constexpr std::uint64_t kSettleMs = 3000;

// Row R2 [R1]: game 1 sends the launcher a move-only order (-PlaceOnly) of its own when a game of its session dropped
// and came back (Longshot's own restart brings a game back at the rect its builder was started with, maybe over
// another game's part). The kit's running seats are builders, which live through that restart, so only the session's
// joined count sees it: it rose above its lowest value since the last order and then held for kSettleMs. At most one
// order a rise; none while the launcher is asked or awaited or a restart ask stands (allowed false): the count is
// taken again as the new lowest then. Pure (local_start_test).
class AutoPlace {
public:
    // Each Follow of a local session game 1 hosts; true: send the order now.
    bool Step(std::uint64_t now_ms, int joined, bool allowed);
    // No local session (or a new one): forget the count.
    void Reset() { *this = AutoPlace{}; }

private:
    bool seen_ = false;
    int lowest_ = 0, last_ = 0;
    std::uint64_t since_ms_ = 0;   // last_ held since
};

// A join password for a session of this PC only: 12 letters and digits from `seed`.
std::string NewPassword(std::uint64_t seed);

// Row 446: whether this game (game 1) restarts at Start to fill its part of the screen. A game's picture shape is read
// once, at its start (Hookshot patch 0047: HOS_ASPECT / HOS_OUTPUT_RES), and the kit gives it only to the games it
// starts for a local session (scripts\local-coop.ps1 Set-KitLocalEnvironment, which also sets OOT_COOP_LOCAL_HOST for
// game 1). A game started alone has neither: the games the page starts fill their part, this one kept bars in its own.
// `aspect` and `local_host` are those two variables (nullptr: not set).
bool RestartWanted(const char* aspect, const char* local_host);

// What a launcher line asks beyond starting the missing games and placing every window.
struct LineFlags {
    // row 446: -Restart, the launcher closes this game (host_pid) and starts it again with its part's shape into the
    // same session before the others (local-coop.ps1 Add-KitLocalCoop)
    bool restart = false;
    // row R2: -Reshape "2,3": Place's confirming second press, restarting those games (the kit's own restart= of the
    // first press) to fit their part; 1 in it the whole session
    std::vector<int> reshape;
    // row R2 [C1]: -KeepHost, this launcher runs inside this game's job and cannot outlive it, so it never closes game 1
    // (the kit ignores -Restart and game 1 of -Reshape, and says notrefit=1)
    bool keep_host = false;
    // row R2 [R1]: -PlaceOnly, only move the running games' windows: nothing started or restarted, no result file
    // (-Restart and -Reshape are not sent with it)
    bool place_only = false;
};
// The command line that runs the launcher (UTF-8; the OS part widens it): powershell with the script and its
// arguments, each quoted.
std::string CommandLine(const std::filesystem::path& kit, const std::filesystem::path& exe, int players,
                        const Session& session, std::uint32_t host_pid, const std::filesystem::path& result,
                        const LineFlags& flags = {});
// The two lines Launch takes: `line` outside this game's job, `in_job` the same with -KeepHost (row R2 [C1]: one rule
// for every order, a launcher that cannot outlive game 1 never closes it).
struct LauncherLines {
    std::string line, in_job;
};
// Windows: CommandLine's powershell lines; elsewhere ShellLine(ShellArgs(...)), the same order for the Linux kit.
LauncherLines Lines(const std::filesystem::path& kit, const std::filesystem::path& exe, int players,
                    const Session& session, std::uint32_t host_pid, const std::filesystem::path& result,
                    LineFlags flags);

// The Linux kit's launcher (kShellScript) for kit (its data/ folder: <kit>/../scripts/local-coop.sh).
std::filesystem::path ShellScript(const std::filesystem::path& kit);
// Its arguments, one each (no shell ever reads them): bash, the script, --add, --exe, --players (2 to 4), --port,
// --password, --host-pid, --result, then --place-only, or --restart (host_pid set) / --reshape "2,3", and --keep-host.
std::vector<std::string> ShellArgs(const std::filesystem::path& kit, const std::filesystem::path& exe, int players,
                                   const Session& session, std::uint32_t host_pid, const std::filesystem::path& result,
                                   const LineFlags& flags = {});
// The arguments as one line, each in single quotes (a ' inside as '\''), and back: SplitShellLine reads only what
// ShellLine writes (words in single quotes, '\'' and bare words without quotes, spaces between); {} for anything else.
std::string ShellLine(const std::vector<std::string>& args);
std::vector<std::string> SplitShellLine(std::string_view line);

// --- The OS part (coop_local_start_os.cpp; Windows, and Linux for Longshot 4 games: design-linux-local-coop P4) ---
// Whether this game can start the others: a kit with the launcher (Windows: local-coop-start.ps1; Linux: a v4 game,
// the kit's scripts/local-coop.sh), game 1 (ThisPlayer: not an extra game; not a Nucleus Co-op instance: those have
// coop-player.ini, v4 in <profile>\squadala). "profile": LONGSHOT_PROFILE. Files only: no process is looked at.
bool Offered(const std::optional<std::filesystem::path>& kit, const std::filesystem::path& game_dir, const char* profile);
// The players 2..9 whose game runs now: v3 a longshot.exe from <game>\local-players\playerN; v4 ("profile" set) a
// profileB.. whose builder holds it (<profile>\.longshot.lock, as the kit's Test-KitV4ProfileHeld: the builder that
// plays a profile holds its lock until it ends). Linux (v4 only): RunningSeatsIn("/proc", ...).
std::vector<int> RunningPlayers(const std::filesystem::path& game_dir, const char* profile);
#ifndef _WIN32
// The players 2..9 of the profiles beside "profile" that a game plays now, from a /proc tree ("proc"): a process
// (not self_pid) whose program's name holds "longshot" (the builder's longshot-game, or the builder become the game)
// and whose environment's LONGSHOT_PROFILE (the builder gives its game its profile) is profileB.. in the same folder.
// The kit's local_coop_seat_pid has the same rule.
std::vector<int> RunningSeatsIn(const std::filesystem::path& proc, const std::filesystem::path& profile,
                                std::uint32_t self_pid);
#endif
// A UDP port on 127.0.0.1 nobody holds, from kFirstPort up (0 none); whether that one port is free.
std::uint16_t FreePort();
bool PortFree(std::uint16_t port);
// This game's own exe and process id (the launcher starts the others from the same exe's folder, and places this
// game's window).
std::filesystem::path ThisExe();
std::uint32_t ThisPid();
// Runs the command line with no window, outside this game's job; false when it did not start. A job that does not let
// it out: `in_job_line` instead when given (row R2 [C1]: the same line with -KeepHost, as a launcher inside the job may
// end with this game, so it must never close it), else command_line inside the job. Linux: the line is ShellLine's
// (SplitShellLine; never a shell): fork + exec of its program from PATH in a session of its own, stdin/out/err on
// /dev/null, none of this game's other files (its sockets, the session's port) open in it, signals as new.
bool Launch(const std::string& command_line, const std::string& in_job_line = {});
// The process the last Launch started (the page's wait for its answer, WaitVerdict); kUnknown when none (or, on
// Linux, when this game's own child reaping took it first).
Launcher LastLauncher();

}  // namespace CoopLocalStart
