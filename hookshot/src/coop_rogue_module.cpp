// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the module's glue (coop_rogue_module.h; design-rogue-core P0).
#include "coop_rogue_module.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "coop/host/save_transfer.hpp"
#include "coop/protocol/os_random.hpp"
#include "coop_background_scan.h"   // fix-menu-step-stall-0152: the story folder read for the menu's page
#include "coop_boss.h"
#include "coop_hook.h"
#include "coop_hv_mode.h"
#include "coop_i18n.h"
#include "coop_objects.h"
#include "coop_pause_tab.h"
#include "coop_local_game.h"
#include "coop_lobby_game.h"
#include "coop_race_mode.h"
#include "coop_rogue_arena.h"   // field arena F1: the arena rows, the field start refusal, dusk
#include "coop_rogue_director.h"
#include "coop_core_switches.h"     // design-rogue-bosses B1: LICHII_COOP_TRIAL_BOSSES
#include "coop_dbno_seats.h"        // design-trial-seats-0145 S1: the seats in the party
#include "coop_enemy_forms_game.h"  // rca-trial-form-start-0144: a form ends before Start's save
#include "coop_game_clock.h"        // fix-trial-clock-in-hold-0145: the run's clock (RunMs)
#include "coop_pause_world.h"       // fix-trial-pick-nav-0144: the party's pause holds the run's clock (RunMs)
#include "coop_file_write.h"
#include "coop_rogue_feats_game.h"  // design-trial-feats-0153: the feats
#include "coop_rogue_hud.h"      // trial-hud-look: the countdown's line
#include "coop_rogue_elite.h"      // P2: the champion wave's clock hold
#include "coop_rogue_features.h"   // design-trial-six-merge-0153: the run's features (FeaturesFrame)
#include "coop_rogue_kit.h"
#include "coop_rogue_kits.h"
#include "coop_rogue_records.h"
#include "coop_mod_data.h"
#include "coop_native_ui.h"
#include "coop_local_net.h"     // design-trial-seats-0145 S3: our seats' session numbers (trial_seats)
#include "coop_rogue_run.h"
#include "coop_rogue_wire.h"    // design-trial-six-merge-0153: mod "coop.trial"
#include "coop_rogue_spawn.h"   // field arena F0: ParseHour, CentreLine
#include "coop_save.h"
#include "coop_save_first.h"
#include "coop_teleport_game.h"
#include "coop_time.h"          // field arena F0: /trial time (the game's own setter)
#include "coop_testinput.h"
#include "coop_title.h"

namespace CoopRogueModule {
namespace {

namespace fs = std::filesystem;
namespace save = coop::host::save;

// trial-saves-trips-0144: no new save on disk = no trip: our autosave asked and waited for (CoopSaveFirst::Wait), else
// Start is refused and the story goes on.
constexpr std::uint64_t kTitleWaitMs = CoopPauseTab::kToTitleMs + 10000;
constexpr std::uint64_t kPressLineMs = 20000;    // on the title this long with the run file mounted: "Press Continue"
constexpr std::uint64_t kArenaWaitMs = 30000;
constexpr int kHeartsAfterFrames = 60;           // design Not proven 4: the hearts read 60 frames after the load
constexpr std::uint64_t kKitInMaxMs = 60000;     // rca-trial-start-warp-0144: the run file in, Link free by then
constexpr const char* kDefaultArena = "BarinadeStage";   // design-rogue-core 2 (fallback order: GanondorfStage)
constexpr const char* kCloseMenuLine = "close the menu: your game saves first, then the run starts.";
constexpr const char* kSaveRefusedLine =
    "your game did not save just now, so there is no run and your story goes on. (Is the game's autosave on?)";
constexpr const char* kSaveMenuLine =
    "the menu stayed open, so your game could not save: no run. Press Start run again and close the menu.";
constexpr const char* kSaveOffLine =
    "the game's autosave is off, so your game cannot save first: there is no run and your story goes on.";
// rca-trial-form-start-0144 F3: the form did not end in kFormLeaveCapMs; the gate took our ask and no save came.
constexpr const char* kFormLine =
    "your enemy form did not end, so there is no run and your story goes on. Leave the form, then Start run again.";
constexpr const char* kSaveHeldLine =
    "your game held its save back, so there is no run and your story goes on. Stand still on the ground as Link, then "
    "Start run again.";

// title_load (P1b): Start run on the title: Continue pressed for the story file, then the trip from the game.
// again_to_title (P1c): Again from the result: the title, the story folder mounted again, then kit_to_title's run file.
// title_stuck (fix-trial-title-answered-stuck-0144): a trip's answered title never came (ToTitleEnd::left_no_title): the
// game is leaving on its own and opens no menu; the run is cancelled for the session, no new Start from here, and a
// title that comes late goes home to the story folder (TitleStuckStep).
enum class Step { idle, kit_saving, kit_to_title, kit_loading, kit_in, arena, back_to_title, title_load, again_to_title,
                  title_stuck };

struct State {
    Step step = Step::idle;
    std::uint64_t t0 = 0;
    std::uint64_t until = 0;
    CoopRogue::Age age = CoopRogue::Age::child;
    std::string own_dir;
    std::string slot_dir;
    CoopSaveFirst::SlotTimes saves;               // own_dir's slots when our autosave was asked
    CoopSaveFirst::Wait wait;                     // kit_saving: the wait for that save
    std::uint64_t looked = 0;                     // the story folder's last look
    bool start = false;   // kit_saving: our own Start, its run begins once the save is in (BeginRun)
    int kit_values = 0;
    int frames = 0;
    bool said_press = false;
    std::string scene;
    bool run = false;   // (P1a) a step of the run's trip, not a dev command's
    // arena (rca-trial-start-warp-0144): the arena's kArenaWaitMs counts from the first real ask, with our Link there
    // (a load stands it still); the step's own cap is kGatherMaxMs from t0.
    std::uint64_t waited = 0;
    std::uint64_t last = 0;
    // kit_saving, rca-trial-form-start-0144: our Player in an enemy form, our autosave not asked yet (FormLeaveStep)
    bool form_leave = false;
    std::uint64_t form_ms = 0;       // formed with the menu shut
    std::uint64_t plain_ms = 0;      // plain Link in a row
    std::uint64_t end_asked_at = 0;  // the last EndForm (0: none yet)
    std::uint64_t asked = 0;    // rca-trial-guest-again-0144 F3: a trip to the title: our last ToTitle asked again
    bool rejoin = false;        // ... F4: back_to_title after a guest's failed Again: the host's run is joined late
};

std::mutex g_mutex;
State g_state;
// The run (design-rogue-core 4.1; P1a: solo, our game owns it) and what the frame step last said of it.
CoopRogue::Run g_run;
bool g_in_arena = false;          // our trip reached the arena (trial_me phase in_arena)
// design-trial-midrun-players-0152 P2: our trip reached the arena while a wave ran (a guest): shielded and not in yet
// (trial_me travelling) until the next wave's start (CoopRogue::ArriveAt).
bool g_waiting = false;
std::uint16_t g_arrived_wave = 0;
bool g_left = false;              // design-trial-guest-page-0145: our run ended by GuestDrop (until home)
CoopRogue::RunState g_said_state = CoopRogue::RunState::idle;
std::uint16_t g_said_wave = 0;
// Something to do each frame (a step under way or a run on): Frame looks at nothing else while it is false (design
// 4.4: "Run idle = no frame work beyond one bool").
std::atomic<bool> g_busy{false};
std::uint8_t g_arena = 0;   // the next run's arena id (SetArena: coop-options.ini's trial_arena)
// design-trial-hero-kits-0153: the kit our last run file was made with and its run (0: none). A rejoin of that run gets
// it again, whatever the settings say now.
std::uint8_t g_run_kit = 0;
std::uint32_t g_run_kit_run = 0;
std::uint8_t KitFor(std::uint32_t run_id) {
    return run_id != 0 && run_id == g_run_kit_run ? g_run_kit : CoopRogueKits::Choice();
}
// The run's base, kept from its Start for Again (design 4.1: "each game rewrites its run file").
struct Base {
    std::string own_dir, slot_dir;
    CoopRogue::Age age = CoopRogue::Age::child;
};
Base g_base;
std::uint64_t g_game_overs = 0;   // CoopSave::GameOverSaves when the waves began (Not proven 3's fallback)
std::string g_result;             // the last run's result line (the menu's page while the result shows)
bool g_record = false;            // and whether it was a new record
// MenuState's StartProblem, asked at most every kProblemEveryMs (StoryLooks' worker reads the save folder for it).
constexpr std::uint64_t kProblemEveryMs = 500;
std::uint64_t g_problem_at = 0;
std::string g_problem;
constexpr std::uint64_t kTitleLoadMs = 180000;   // Start on the title: the story file's load waited for this long
// P1d (sessions, design 4.3): a guest looks for the host's trial_run this often while nothing is under way.
constexpr std::uint64_t kPollMs = 250;
std::uint64_t g_poll_at = 0;      // (the emulator thread only: Frame before its lock)
std::uint32_t g_done_run_id = 0;  // a guest: the run it has left (the host's value for it is not taken again)
// design-trial-midrun-players-0152 P2 (a guest): the host's run that is ours to take unasked: we were there for its
// gather, or asked for it (Join / Rejoin run, a failed Again); and the run already on when we came (out of it,
// g_done_run_id, until Join run; 0 once we have been in its arena), with its banner's count and last wave.
std::uint32_t g_ours_run_id = 0;
std::atomic<std::uint32_t> g_late_run_id{0};
int g_late_said = 0;
std::uint16_t g_late_wave = 0;
// rca-trial-stale-run-rejoin-0144: an owner its session names a guest: since when another player hosts (OwnerUnderHost)
bool g_other_host = false;
std::uint64_t g_other_host_at = 0;
// review-0144-ig: a guest: the host whose trial_run we last mirrored (HostCleared reads only that player's clear: a new
// host after a migration whose own old run's clear is still on record has not cancelled the run we play).
std::uint8_t g_run_host = 0;
// design-trial-midrun-players-0152 P3 (a guest whose owner is gone, Run::Orphaned): why, as the menu's page says it.
const char* g_orphan_note = "";
CoopRogue::MeInfo g_me_sent;      // trial_me as last set
bool g_me_set = false;
std::uint64_t g_me_at = 0;
bool g_said_set_fail = false;
// Flags local (FlagWatcher::set_run): from the run's start until the story save has been played this long.
constexpr int kLocalAfterFrames = 180;
constexpr std::uint64_t kLocalMaxMs = 120000;
int g_local_frames = 0;
std::uint64_t g_local_since = 0;
// (levelup P1) What RunNow hands out: written under g_mutex at the end of each frame step and at each AddXp, read
// under its own lock (the level glue on the game's thread never waits on a trip step).
std::mutex g_view_mutex;
std::optional<RunView> g_view;
GatherWait g_gather_wait;             // (under g_mutex) design-trial-run-pages-0153 P3: GatherWaits
std::uint64_t g_gather_wait_at = 0;
std::atomic<bool> g_view_on{false};   // g_view holds a run (mode off: RunNow is one load)
// design-rogue-hordes P2 (coop_rogue_elite.h): the run owner's wave clock with the champion hold, and the run it is of.
CoopRogueElite::ChampionClock g_champion_clock;
// design-rogue-bosses B2: how many boss entries the clock's wave holds for, fixed when that wave begins, with the
// party size the director planned it with. party_size moves at every wave start (design-trial-midrun-players-0152 P1:
// SetParty, the arena's head count), so a plan made again at a kill of an older wave could count 1 boss of a 2-boss
// wave (a player left: the wave goes on with one alive) or 2 of a 1-boss wave (a player joined: the wave waits the
// whole hold).
std::uint16_t g_boss_of_wave = 0;
unsigned g_boss_of = 1;
template <class RunNowT>
unsigned BossesOf(const RunNowT& r, std::uint16_t wave) {
    const auto plan = CoopRogueWaves::Plan(r.seed, wave, std::max<unsigned>(r.party_size, 1),
                                           {(r.flags & CoopRogue::kFlagBosses) != 0, r.arena,
                                            (r.flags & CoopRogue::kFlagArenaBoss) != 0});
    return static_cast<unsigned>(std::max<std::size_t>(CoopRogueWaves::BossEntries(plan), 1));
}
std::uint32_t g_champion_clock_run = 0;
// design-trial-midrun-players-0152 P1 (G7): the most players (party_size) the run g_party_most_run had, for its record.
std::uint32_t g_party_most_run = 0;
int g_party_most = 0;
bool g_champion_held = false;   // the "held" line said for the current wave

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// fix-trial-clock-in-hold-0145: the run's clock, every g_run time (coop_rogue_run.h class Run): the game's clock
// (CoopGameClock: one step per game frame, at most 100 ms), so a stall of the owner (run 18: both games held ~3 min,
// wave 1 -> 7 on the wall) pauses the run, and a guest's stall changes nothing (it mirrors the owner's value). NowMs
// (the wall) stays for what watches the link or a trip: the 10 s rule (Run::HostLost, Mirror's wall stamp),
// OwnerUnderHost's kOtherHostMs, the send rule, the trips' waits and the spawn step's watch (DriveWatch).
// (read at the module's own wall, NowMs: the same steady clock as CoopGameClock::WallMs, and the trips test's fake)
// fix-trial-pick-nav-0144 (rc item 8): while the party's pause holds the world (a player picks a card,
// CoopPauseWorld::g_party_hold) the run's clock stands still too: no wave, champion or timer moves on meanwhile.
// (under CoopGameClock::g_mutex, as the clock)
bool g_party_held = false;
std::uint64_t g_party_since = 0, g_party_total = 0;
std::uint64_t RunMs() {
    const std::uint64_t wall = NowMs();
    std::lock_guard lock(CoopGameClock::g_mutex);
    const std::uint64_t raw = CoopGameClock::g_clock.Now(wall);
    const bool hold = CoopPauseWorld::g_party_hold.load(std::memory_order_acquire);
    if (hold && !g_party_held) {
        g_party_held = true;
        g_party_since = raw;
    } else if (!hold && g_party_held) {
        g_party_held = false;
        g_party_total += raw > g_party_since ? raw - g_party_since : 0;
    }
    const std::uint64_t now = g_party_held ? g_party_since : raw;
    return now > g_party_total ? now - g_party_total : 0;
}

// rca-trial-guest-nosave-0144 fault 3: the time from a stamp to the frame's now, 0 when the stamp is ahead (a stamp
// made by a later clock read than the frame's: never a wrapped, huge wait).
std::uint64_t Since(std::uint64_t now, std::uint64_t then) { return now > then ? now - then : 0; }

void Log(const std::string& line) { LOG_INFO(Core, "coop: rogue: {}", line); }
void Say(const std::string& line) {
    Log(line);
    CoopHook::LocalNotice("Trial of Courage: " + line);
}

// (Options: title.) rca-trial-start-warp-0144: and our Link's actor (MapView::link): the place and scene are read ~90
// frames before he stands after a load, and a map change asked then was lost.
bool InGame(CoopHook::MapView& v) { return !CoopSave::OnTitle() && CoopHook::CurrentMapView(v) && v.link; }

// tooling-live-kit-reach-0145 (ingame-proofs-0144-18 item 3: no player path makes an outsider, a session member who
// takes no part in a run, so the away-flags line 'coop: flags: back from the run: N group change(s) taken' was never
// proven): LICHII_COOP_TEST_TRIAL_OUT=1, a test switch only (default off, never set by a kit), keeps this guest out of
// every host run the way a guest whose trip was cancelled is out (g_done_run_id: its trial_me says out_run). It still
// sends trial_me, so the host's Start run is not greyed as for a game without the mode. Said once when on.
bool TestStaysOut() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_TEST_TRIAL_OUT");
        const bool yes = v != nullptr && std::string_view(v) == "1";
        if (yes) Log("test: LICHII_COOP_TEST_TRIAL_OUT=1: this game stays out of every host run (an outsider; tests only)");
        return yes;
    }();
    return on;
}

// rca-trial-form-start-0144: our Player is an enemy form (started, or live on the Anchor).
bool Formed() { return CoopEnemyFormsGame::OurFormStarted() || CoopEnemyFormsGame::OurFormOn(); }

// Our trip is out of the arena, or not in it yet.
void NotInArena() {
    g_in_arena = false;
    g_waiting = false;
}

void Back(State& s);
void RunHome(bool rejoin = false);
void GuestDrop(std::uint64_t now, const std::string& why);
void StartRun(State& s);
bool BeginRun(State& s);

// A trip step failed. A run's trip: cancelled (idle at once) while the run file is not mounted; once it is, the run
// ends and the trip home starts (design 6 P1a fallback: "ToTitle gives up -> run cancelled with a line, state idle").
void Abort(State& s, const std::string& why) {
    Say(why);
    CoopTeleport::DropMapChange("the trial's trip stopped");   // (a held arena ask never fires in the story save)
    const bool run = s.run, start = s.start;
    const std::string own = s.own_dir;
    const bool to_title = s.step == Step::kit_to_title || s.step == Step::again_to_title;
    // rca-trial-guest-again-0144 F4: a guest's Again trip failed: home, then the host's run joined late (RunHome)
    const bool rejoin = s.step == Step::again_to_title && !g_run.Idle() && !g_run.Owner();
    s = State{};
    if (!CoopSave::TrialOn()) {
        CoopSave::DropTripHold();
        if (to_title) {
            std::error_code ec;
            if (!own.empty()) fs::remove(CoopRogue::MarkerPath(own), ec);   // (nothing mounted: the story never left)
            // (on the title already: the story file, just saved, is loaded again)
            if (CoopSave::TitleUp() && CoopSave::SetTrial(false)) CoopTitle::LoadHostSaveOnTitle(false, true);
        }
    }
    if (!run || start || g_run.Idle()) return;
    if (CoopSave::TrialOn()) {
        Say("the run ends: back to your story file.");
        if (g_run.State() != CoopRogue::RunState::leaving) g_run.End(RunMs());
        Back(s);
        s.run = true;
        s.rejoin = rejoin;
        return;
    }
    Say("the run is cancelled.");
    g_done_run_id = g_run.Now(RunMs()).run_id;   // (a guest: out of this run, not pulled into it again)
    g_run.Cancel();
    NotInArena();
    g_left = false;
}

// build-trial-again-reask-0144: every ask of the trial's trips to the title goes through AskTitle and is ours until
// the trip step is left or a title page is up (Frame drops it then: CancelToTitle), so no ask outlives its trip.
std::atomic<bool> g_title_ask_ours{false};
void AskTitle() {
    g_title_ask_ours = true;
    CoopPauseTab::ToTitle();
}
bool TripToTitle(Step step) {
    return step == Step::kit_to_title || step == Step::again_to_title || step == Step::back_to_title;
}

// rca-trial-guest-again-0144 F3: a trip to the title whose menu trip gave up (CoopPauseTab: the menu did not get
// there, the cursor never reached Title Screen, or the answered title never came) is asked again, 2 s apart, inside the
// step's own limit, while no title page is up and no menu trip runs. Only after a give-up (build-trial-again-reask-0144:
// a drive still on the game's own way to the title is not asked again).
constexpr std::uint64_t kTitleAskAgainMs = 2000;
void AskTitleAgain(State& s, std::uint64_t now) {
    if (CoopSave::OnTitle() || CoopPauseTab::GoingToTitle()) return;
    if (CoopPauseTab::LastToTitleEnd() != CoopPauseTab::ToTitleEnd::gave_up) return;
    if (Since(now, std::max(s.t0, s.asked)) < kTitleAskAgainMs) return;
    s.asked = now;
    Log("trip: no title and no menu trip: the title asked again");
    AskTitle();
}

// fix-trial-title-answered-stuck-0144: the game took the question's answer and never reached the title (left_no_title):
// asking again opens no menu, and 'your story goes on' would be untrue (the game's own load screen stays up). The run is
// cancelled for the session at once (the host's value cleared as Abort does: the guests leave; a guest's left_no_title
// tells the host nothing new: it is out as a cancelled trip), the trip's holds released, one notice, step title_stuck.
constexpr const char* kTitleStuckLine =
    "the game did not reach the title. Your story is saved: restart the game.";
bool LeftNoTitle() {
    return !CoopPauseTab::GoingToTitle() && CoopPauseTab::LastToTitleEnd() == CoopPauseTab::ToTitleEnd::left_no_title;
}
void TitleStuck(State& s, std::uint64_t now) {
    Log(std::string("trip: answered, no title (") + (s.step == Step::kit_to_title     ? "kit_to_title"
                                                     : s.step == Step::again_to_title ? "again_to_title"
                                                                                      : "back_to_title") +
        "): the game is leaving on its own: run cancelled, title_stuck");
    Say(kTitleStuckLine);
    CoopTeleport::DropMapChange("the trial's trip stopped");
    const std::string own = s.own_dir;
    if (!CoopSave::TrialOn()) {   // (nothing mounted: the story never left, as Abort)
        CoopSave::DropTripHold();
        std::error_code ec;
        if (!own.empty()) fs::remove(CoopRogue::MarkerPath(own), ec);
    }
    if (!g_run.Idle()) {
        g_done_run_id = g_run.Now(RunMs()).run_id;   // (a guest: out of this run, not pulled into it again)
        g_run.Cancel();
        NotInArena();
        g_left = false;
    }
    s = State{};
    s.step = Step::title_stuck;
    s.t0 = now;
}
// title_stuck: the title comes late (the game's own way there ended after all): home to the story folder, never a
// trial folder (with the run file mounted, Back's way: the story folder mounted again, the marker compared); otherwise
// nothing (the player restarts the game).
void TitleStuckStep(State& s) {
    if (!CoopSave::TitleUp()) return;
    Log("title_stuck: the title came: the story file");
    if (CoopSave::TrialOn()) {
        Back(s);
        return;
    }
    s = State{};
    if (CoopSave::SetTrial(false)) CoopTitle::LoadHostSaveOnTitle(false, true);
}
// A guest's trip to the title whose run the host cancelled (GuestDrop: leaving) while its drive is still on the way to
// the question (phases 1-2, or between asks): the trip stops (Abort: the step left, so Frame drops the drive with
// CancelToTitle) and the game stays playable. An answered drive (3) is the game's own way: the title step handles it.
bool TripRunGone(const State& s) {
    return s.run && (g_run.Idle() || g_run.State() == CoopRogue::RunState::leaving) && CoopPauseTab::ToTitlePhase() != 3;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// ---- the commands (under g_mutex) ----

void Kit(State& s, bool run = false, std::uint64_t now = 0) {   // (now: the frame's own clock, a frame step's call)
    if (CoopSave::TrialOn()) return Say("a run file is in already: /trial back first");
    if (!run && CoopSave::SessionLive()) return Say("the kit proof runs solo only (no Host/Join)");
    CoopHook::MapView v;
    if (!InGame(v)) return Say("load your story file first");
    const std::string own = CoopSave::FolderNow();
    if (own.empty()) return Say("this game has no save-folder switch: not on this version");
    // (a run in a session: a guest's base is the host's save in its -coop folder, design 4.3)
    if (save::is_trial_dir(own) || (save::is_coop_dir(own) && !(run && CoopSave::SessionLive()))) {
        return Say("not from this save folder: " + own);
    }
    const std::string slot = CoopSave::PlayedSlotDir();
    if (slot.empty()) return Say("no saved slot to start from: save your story file once");
    s = State{};
    // build-trial-child-start-0144 (owner rc-0144-3: "Trial runs should start as CHILD Link; becoming adult Link should
    // be an upgrade card"): a run's Link is a child whatever the story's age (the run file says so: CoopRogue::PutAge;
    // the Adult Link card grows him up mid-run). A dev /trial kit keeps the story's age (its place is the story's).
    s.age = run || !v.adult ? CoopRogue::Age::child : CoopRogue::Age::adult;
    s.own_dir = own;
    s.slot_dir = slot;
    s.saves = CoopSaveFirst::SlotsOf(own);
    if (Formed()) {   // (rca-trial-form-start-0144 F1: no ask while formed; KitSaving ends the form, then asks)
        Log("kit: our Player is in a form: it ends first, then our autosave is asked; story slot so far " + slot);
        Say("you go in as Link: your form ends, then your game saves.");
        s.form_leave = true;
        s.step = Step::kit_saving;
        s.t0 = now != 0 ? now : NowMs();
        s.wait.Start(s.t0, CoopPauseTab::GameMenuUp());
        return;
    }
    const bool asked = CoopSave::AskOwnAutoSave();
    Log(std::string("kit: our autosave ") + (asked ? "asked" : "could not be asked") + "; story slot so far " + slot);
    if (!asked) {
        s = State{};
        return Say(kSaveRefusedLine);
    }
    s.step = Step::kit_saving;
    s.t0 = now != 0 ? now : NowMs();
    s.wait.Start(s.t0, CoopPauseTab::GameMenuUp());
}

void Arena(State& s, std::string scene) {
    if (!CoopSave::TrialOn()) return Say("no run file in: /trial kit first");
    CoopHook::MapView v;
    if (!InGame(v)) return Say("the run file is not loaded yet");
    if (scene.empty()) scene = kDefaultArena;
    if (const std::string why = CoopTestInput::WarpProblem(scene, ""); !why.empty()) return Say(why);
    if (!CoopTeleport::MapChange(scene, "")) return Say("the map change cannot be asked (teleport off?)");
    s = State{};
    s.step = Step::arena;
    s.scene = scene;
    s.t0 = NowMs();
    s.until = s.t0 + kArenaWaitMs;
    s.last = s.t0;
    Log("arena " + scene + " asked");
}

void Back(State& s) {
    if (!CoopSave::TrialOn()) return Say("no run file in: nothing to go back from");
    CoopTeleport::DropMapChange("the trial goes back to the story file");
    s = State{};
    s.step = Step::back_to_title;
    s.t0 = NowMs();
    s.until = s.t0 + kTitleWaitMs;
    if (!CoopSave::OnTitle()) AskTitle();   // (on a title page already: no to-title asked)
    Log("back: to the title");
}

// ---- design-rogue-field-arena F0 (measure only, coord reports/design-rogue-field-arena.md 2 F4, F5, F7) ----

// /trial here: where our Link stands, as the field arena's centre candidate (F4), and one pull-back place move onto a
// floor point he stood on (F7: the rogue walk logs 'rogue: edge pull-back <player> ok|failed').
void HereCmd() {
    CoopHook::MapView v;
    if (!InGame(v)) return Say("load a game first");
    const CoopRogueSpawn::Point at{v.self[0], v.self[1], v.self[2]};
    LOG_INFO(Core, "coop: {}", CoopRogueSpawn::CentreLine(v.scene, at));
    char text[64];
    std::snprintf(text, sizeof text, "%.1f %.1f %.1f", at[0], at[1], at[2]);
    Say(std::string("centre noted: ") + v.scene + " " + text +
        (CoopRogueSpawn::IsFieldScene(v.scene) ? "" : " (not a Hyrule Field scene)"));
    if (CoopObjects::AskRoguePullBack()) {
        Log("edge pull-back: one place move asked for the next rogue walk");
    } else {
        Log("edge pull-back - failed (LICHII_COOP_ROGUE_DEV=1 is needed too: the learned points)");
    }
}

// /trial time <h>: our clock to h:00 by the game's own setter (CoopTime::RequestSet, as a Sun's Song; F5). On a run
// file only (the set may open the clock gate, which writes save flags) and solo (in a session it is a group jump).
void TimeCmd(const std::string& arg) {
    const auto h = CoopRogueSpawn::ParseHour(arg);
    if (!h) return Say("/trial time <hour 0-23>");
    if (!CoopSave::TrialOn()) return Say("the clock is set on a run file only: /trial kit first");
    if (CoopSave::SessionLive()) return Say("solo only in this version (no Host/Join).");
    if (!CoopTime::RequestSet(*h * 3600u)) return Say("the clock cannot be set now");
    Say("clock to " + std::to_string(*h) + ":00 asked");
}

// ---- the frame steps (under g_mutex) ----

// rca-trial-form-start-0144 F2: kit_saving while our Player is in an enemy form. Under the menu: today's menu time and
// its line only. Menu shut and formed: the forms' own leave, at most once a second, capped; plain Link kFormSettleMs in
// a row: the slots are taken again (a save from the leave frames is never the kit's), then our autosave is asked.
void KitFormLeave(State& s, std::uint64_t now, bool menu) {
    bool close_menu = false;
    const std::uint64_t dt = s.wait.Hold(now, menu, close_menu);
    if (close_menu) Say(kCloseMenuLine);
    const bool formed = Formed();
    if (menu) {   // (its time and its line only: Hold)
    } else if (formed) {
        s.form_ms += dt;
        s.plain_ms = 0;
    } else {
        s.plain_ms += dt;
    }
    const std::uint64_t since_end = s.end_asked_at == 0 ? kFormEndEveryMs : Since(now, s.end_asked_at);
    switch (FormLeaveStep(menu, formed, s.form_ms, s.plain_ms, since_end, s.wait.MenuMs())) {
    case FormLeave::wait: return;
    case FormLeave::menu:
        Log("kit: the pause menu stayed up " + std::to_string(s.wait.MenuMs() / 1000) + " s while our form was to end: no run");
        return Abort(s, kSaveMenuLine);
    case FormLeave::cap:
        Log("kit: our form did not end in " + std::to_string(kFormLeaveCapMs / 1000) + " s: no run");
        return Abort(s, kFormLine);
    case FormLeave::end_form:
        s.end_asked_at = now != 0 ? now : 1;
        CoopEnemyFormsGame::EndForm();
        return;
    case FormLeave::ask: break;
    }
    s.saves = CoopSaveFirst::SlotsOf(s.own_dir);
    if (!CoopSave::AskOwnAutoSave()) {
        Log("kit: the form ended: our autosave could not be asked");
        return Abort(s, kSaveRefusedLine);
    }
    Log("kit: the form ended (" + std::to_string(Since(now, s.t0)) + " ms): our autosave asked");
    s.form_leave = false;
    s.t0 = now;
    s.wait.Asked(now);
}

// The story's save first (trial-saves-trips-0144): the game rotates its autosaves, so the new save is in another slot of
// the folder, seldom the slot played before. None in time: no trip, nothing loaded, the story goes on.
void KitSaving(State& s, std::uint64_t now) {
    if (s.run && !s.start && g_run.State() == CoopRogue::RunState::leaving) return Abort(s, "the run is over already.");
    if (CoopSave::OnTitle()) return Abort(s, kSaveRefusedLine);   // (a hand quit: nothing is played that could be saved)
    const bool menu = CoopPauseTab::GameMenuUp();
    if (!s.form_leave && !s.wait.Seen() && Formed()) {   // (formed again before the save: a strip pick, a restart)
        Log("kit: our Player is in a form again before our save: it ends first");
        s.form_leave = true;
        s.form_ms = s.plain_ms = s.end_asked_at = 0;
    }
    if (s.form_leave) return KitFormLeave(s, now, menu);
    // (build-trial-start-cooldown-0144: the gate's answers to our ask, noted by Hookshot's RequestHostAutoSave)
    using Wait = CoopSaveFirst::Wait;
    const auto gate = CoopSave::OwnAutoSaveWait();
    const Wait::Result r = s.wait.Step({now, menu, false, gate.gate, gate.left_us},
                                       [&s] { return CoopSaveFirst::NewSlot(s.own_dir, s.saves); });
    if (r.line == Wait::Line::close_menu) Say(kCloseMenuLine);
    if (r.line == Wait::Line::cooling) {
        const std::string n = r.secs ? std::to_string(*r.secs) : std::string();
        Log("kit: our game's gate refuses for its cooldown after a save: waited for (" +
            (n.empty() ? std::string("not measured yet") : "about " + n + " s") + ")");
        Say(n.empty() ? "your game saved a moment ago: the run starts in a moment, keep the menu closed."
                      : "your game saved a moment ago: the run starts in about " + n + " s, keep the menu closed.");
    }
    if (r.ask == Wait::Ask::ended) Log("kit: our autosave asked again (its window ended refused)");
    if (r.ask != Wait::Ask::none) CoopSave::AskOwnAutoSave();
    switch (r.what) {
    case Wait::What::wait: return;
    case Wait::What::saved: break;
    case Wait::What::refused_off:
        Log("kit: our game's gate refuses for its autosave-off setting (step 2): no run");
        return Abort(s, kSaveOffLine);
    case Wait::What::refused_menu:
        Log("kit: the pause menu stayed up " + std::to_string(s.wait.MenuMs() / 1000) + " s while our save was asked: no run");
        return Abort(s, kSaveMenuLine);
    case Wait::What::refused_held: return Abort(s, kSaveHeldLine);   // (rca-trial-form-start-0144 F3: its own line)
    case Wait::What::on_title:
    case Wait::What::refused_none: return Abort(s, kSaveRefusedLine);
    }
    if (!CoopSave::HoldForTrip(s.own_dir)) return Abort(s, kSaveRefusedLine);
    s.slot_dir = r.slot;
    s.looked = now;                      // (the folder was looked at just now)
    s.said_press = s.wait.SaidMenu();    // (as one line for the trip: "Press Continue" is not said after it)
    Log("kit: saved: story slot " + s.slot_dir);
    if (s.start && !BeginRun(s)) return;
    if (s.run) g_base = Base{s.own_dir, s.slot_dir, s.age};
    AskTitle();
    s.step = Step::kit_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
}

void KitToTitle(State& s, std::uint64_t now) {
    if (!CoopSave::TitleUp()) {
        if (LeftNoTitle()) return TitleStuck(s, now);
        if (TripRunGone(s)) return Abort(s, "the host cancelled the run: your story goes on.");
        if (now > s.until) return Abort(s, "the game did not go to its title: no run file made");
        AskTitleAgain(s, now);
        if (now - s.looked < CoopSaveFirst::kSaveLookMs) return;
        s.looked = now;
        // (the game saved once more on the way: that slot is the story now. Not looked at on the title: the title's slot
        // fixes write old slots again, CoopSave::NoteTitle)
        const auto slot = CoopSaveFirst::NewSlot(s.own_dir, s.saves);
        if (slot && !CoopSave::TitleUp()) s.slot_dir = slot->first;
        return;
    }
    if (s.run && g_run.State() == CoopRogue::RunState::leaving) return Abort(s, "the run is over already.");
    if (CoopSave::FolderNow() != s.own_dir) return Abort(s, "the story folder is not the one left: no run file made");
    if (s.run) g_base.slot_dir = s.slot_dir;
    const auto slot = save::read_slot(s.slot_dir);
    if (!slot) return Abort(s, "the story slot could not be read: no run file made");
    const CoopRogue::Marker m{fs::path(s.slot_dir), CoopRogue::FolderHash(s.slot_dir)};
    const fs::path marker = CoopRogue::MarkerPath(s.own_dir);
    const std::string text = CoopRogue::MarkerText(m);
    std::FILE* f = std::fopen(marker.string().c_str(), "wb");
    const bool ok = f != nullptr && std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f != nullptr) std::fclose(f);
    if (!ok || m.files.empty()) return Abort(s, "could not keep the story slot's marker in " + marker.string());
    Log("kit: story slot hashed (" + std::to_string(m.files.size()) + " files) into " + marker.string());
    int n = 0;
    // design-rogue-core-p2-rows-0145 phase D (one load): a run's file also says where it loads, the arena row's scene and
    // place by age, so Continue loads it straight in the arena (KitIn's scene check). A dev /trial kit: the story's place.
    const auto place = s.run ? CoopRogue::ArenaPlace(g_run.Now(NowMs()).arena, s.age) : std::nullopt;
    const std::uint32_t run_id = s.run ? g_run.Now(RunMs()).run_id : 0;
    const std::uint8_t hero = KitFor(run_id);
    const auto run = CoopRogue::KitSlot(*slot, s.age, CoopRogue::KitOf(hero), &n, place);
    const fs::path trial = save::trial_dir_of(s.own_dir);
    // (design REVIEW FIX: written while the trial folder is NOT mounted; mounted only after, SetTrial(true). The settings
    // files come from the player's own folder, also for a guest that plays the host's save in its co-op folder)
    const auto result = run ? save::write_trial_save(trial, *run, save::own_dir_of(s.own_dir)) : save::WriteResult::failed;
    if (result != save::WriteResult::written) return Abort(s, "the run file could not be written into " + trial.string());
    if (!CoopSave::SetTrial(true, s.slot_dir)) {
        return Abort(s, "the trial folder could not be mounted: the story file stays");
    }
    CoopTitle::LoadHostSaveOnTitle(false, true);
    s.kit_values = n;
    if (s.run) {
        g_run_kit = hero, g_run_kit_run = run_id;
        CoopRogueFeatures::SetMyKit(hero);
    }
    Log("kit: " + std::string(CoopRogueKits::Of(hero).name));
    s.step = Step::kit_loading;
    s.t0 = now;
    Log("kit: run file written (" + std::to_string(n) + " kit values, " +
        (s.age == CoopRogue::Age::adult ? "adult" : "child") + ") into " + trial.string() + " and mounted");
    if (place) {
        std::optional<CoopRogue::Place> now_at;
        for (const auto& f : run->files) {
            if (f.name == save::kSlotFiles[0]) now_at = CoopRogue::ReadPlace(f.bytes);
        }
        char at[64] = {};
        std::snprintf(at, sizeof at, "(%.2f, %.2f, %.2f)", static_cast<double>(place->pos[0]),
                      static_cast<double>(place->pos[1]), static_cast<double>(place->pos[2]));
        Log(now_at == place ? "kit: place " + place->banc + " " + at + " written: one load"
                            : std::string("kit: the story save has no place values: the arena by map change"));
    }
}

void KitLoading(State& s, std::uint64_t now) {
    CoopHook::MapView v;
    if (InGame(v)) {
        // (nothing but SetTrial moves the folder during a trip: never an arena trip, a pick or an autosave in the story)
        if (!CoopSave::TrialOn() || !save::is_trial_dir(CoopSave::FolderNow())) {
            return Abort(s, "the file loaded is not the run file: no arena");
        }
        s.step = Step::kit_in;
        s.frames = 0;
        s.until = now + kKitInMaxMs;
        return;
    }
    if (!s.said_press && now - s.t0 > kPressLineMs && CoopSave::TitleUp()) {
        s.said_press = true;
        Say("Press Continue to load the run file.");
    }
}

void KitIn(State& s, std::uint64_t now) {
    // rca-trial-start-warp-0144: kHeartsAfterFrames in a row with our Link and no event: the run file's arrival event
    // starts a few frames after Link appears, and a map change asked into it is refused. Capped, with its line.
    CoopHook::MapView v;
    if (!InGame(v) || v.event) {
        s.frames = 0;
        if (now > s.until) Abort(s, "the run file is in but our Link never stood free: no arena");
        return;
    }
    if (++s.frames < kHeartsAfterFrames) return;
    const auto life = CoopObjects::OurLinkLife();   // (quarter hearts; nothing when no object walk saw our Link)
    std::string hearts = "unread";
    if (life) {
        char buf[32] = {};
        std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(*life) / 4.0);
        hearts = buf;
    }
    Log("run file in: " + std::to_string(s.kit_values) + " kit values, hearts " + hearts);
    if (!s.run) {
        s = State{};
        return;
    }
    if (g_run.State() == CoopRogue::RunState::leaving) {   // (the run ended while we travelled: straight home)
        s = State{};
        Back(s);
        s.run = true;
        return;
    }
    // (the run's trip: on to the arena, the game's own map change)
    // (design-rogue-field-arena F1: the row's scene by the run file's age and its start point; a sealed room: its own)
    const CoopRogueArena::Row& row = CoopRogueArena::RowOf(g_run.Now(RunMs()).arena);
    const std::string scene(CoopRogueArena::SceneOf(row, s.age == CoopRogue::Age::adult));
    const std::string start(row.start);
    const std::string own = s.own_dir;
    // design-rogue-core-p2-rows-0145 phase D: the run file loaded in the arena's scene (its place, kit()): no map change,
    // straight to ArenaStep's 'in'. Elsewhere (the game did not load that place): on by the trip of today, same path.
    if (v.scene == scene) {
        s = State{};
        s.run = true;
        s.own_dir = own;
        s.step = Step::arena;
        s.scene = scene;
        s.t0 = NowMs();
        s.until = s.t0 + kArenaWaitMs;
        s.last = s.t0;
        Log("run: one load: the run file loaded in the arena " + scene + ", no map change");
        return;
    }
    Log("run: the run file loaded in " + v.scene + ", not the arena " + scene + ": on by map change");
    if (const std::string why = CoopTestInput::WarpProblem(scene, start); !why.empty()) return Abort(s, why);
    if (!CoopTeleport::MapChange(scene, start)) return Abort(s, "the map change to the arena cannot be asked");
    s = State{};
    s.run = true;
    s.own_dir = own;
    s.step = Step::arena;
    s.scene = scene;
    s.t0 = NowMs();
    s.until = s.t0 + kArenaWaitMs;
    s.last = s.t0;
    Log("run: arena " + scene + " asked");
}

// Our trip reached the arena. design-trial-midrun-players-0152 P2: a guest that comes while a wave runs is in from the
// next wave's start (RunFrame); the run's owner, and a guest in the gather or countdown, at once.
void Arrived() {
    const auto r = g_run.Now(RunMs());
    g_late_run_id = 0;
    g_arrived_wave = r.wave;
    g_in_arena = g_run.Owner() || CoopRogue::ArriveAt(r.wave, r.wave, r.state);   // (trial_me in_arena)
    g_waiting = !g_in_arena;
    if (!g_waiting || r.state != CoopRogue::RunState::waves) return;
    Log("run: we came in wave " + std::to_string(r.wave) + ": in from the next wave's start");
    CoopHook::LocalNotice("Trial of Courage: you join at the next wave.");
}

void ArenaStep(State& s, std::uint64_t now) {
    CoopHook::MapView v;
    const bool in = InGame(v);
    if (in && v.scene == s.scene) {
        Log("arena " + s.scene + " age " + (v.adult ? "adult" : "child") + " in");
        if (s.run) Arrived();
        s = State{};
        return;
    }
    // rca-trial-start-warp-0144: the ask is held until our Link stands free (MapAsk), so the kArenaWaitMs count from
    // its first real ask and stand still while no Link stands (the load); given up by the teleport glue: at once.
    using Phase = CoopTeleport::MapAsk::Phase;
    const Phase phase = CoopTeleport::MapChangePhase(s.scene);
    if (phase == Phase::failed || phase == Phase::none) {   // (none: dropped on the title, or replaced)
        return Abort(s, "the map change to the arena " + s.scene + " was not taken by the game");
    }
    if ((phase == Phase::asked || phase == Phase::taken || s.waited > 0) && in) s.waited += Since(now, s.last);
    s.last = now;
    if (s.waited > kArenaWaitMs || Since(now, s.t0) > CoopRogue::kGatherMaxMs) {
        Abort(s, "the arena " + s.scene + " was not reached in " +
                     std::to_string((s.waited > kArenaWaitMs ? kArenaWaitMs : CoopRogue::kGatherMaxMs) / 1000) + " s");
    }
}

// The trip home failed. A run's goes on trying (trial-saves-trips-0144: left idle, the player went on in the run file as
// if it were the story); a dev command's ends with its line.
void BackFailed(State& s, const std::string& why) {
    Say(why + (s.run ? ": tried again" : ""));
    if (!s.run) {
        s = State{};
        return;
    }
    s.t0 = NowMs();
    s.until = s.t0 + kTitleWaitMs;
    if (!CoopSave::OnTitle()) AskTitle();
}

void BackToTitle(State& s, std::uint64_t now) {
    if (!CoopSave::TitleUp()) {
        if (LeftNoTitle()) return TitleStuck(s, now);
        if (now > s.until) BackFailed(s, "the game did not go to its title: still on the run file");
        else AskTitleAgain(s, now);
        return;
    }
    if (!CoopSave::SetTrial(false)) {
        if (now > s.until) BackFailed(s, "the story folder could not be mounted again: still on the run file");
        return;
    }
    const fs::path own = save::own_dir_of(fs::path(CoopSave::FolderNow()));
    const fs::path marker = CoopRogue::MarkerPath(own);
    std::string text;
    if (std::FILE* f = std::fopen(marker.string().c_str(), "rb")) {
        char buf[4096];
        std::size_t got = 0;
        while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, got);
        std::fclose(f);
    }
    if (const auto m = CoopRogue::ParseMarker(text)) {
        const auto r = CoopRogue::Compare(m->files, CoopRogue::FolderHash(m->slot_dir));
        Log("kit restored " + std::to_string(r.files) + " files, " + std::to_string(r.differ) + " differ");
        std::error_code ec;
        fs::remove(marker, ec);
    } else {
        Log("back: no marker at " + marker.string() + ": nothing to compare");
    }
    CoopTitle::LoadHostSaveOnTitle(false, true);
    if (s.run) RunHome(s.rejoin);
    s = State{};
}

// Start run pressed on the title (P1b): the story file is loaded first (Continue pressed for the player), then the
// trip starts from the game as /trial start's. (Guess, logged: the slot Continue loads is PlayedSlotDir's newest.)
void TitleLoad(State& s, std::uint64_t now) {
    CoopHook::MapView v;
    if (InGame(v)) {
        if (++s.frames < kHeartsAfterFrames) return;   // (a second for the file to settle, as the kit's read)
        Log("title start: story file in (" + v.scene + "): the trip starts");
        s = State{};
        StartRun(s);
        return;
    }
    s.frames = 0;
    if (!s.said_press && now - s.t0 > kPressLineMs && CoopSave::TitleUp()) {
        s.said_press = true;
        Say("Press Continue to load your story file: the run starts from it.");
    }
    if (now - s.t0 > kTitleLoadMs) {
        Say("no story file was loaded: no run.");
        s = State{};
    }
}

// ---- the run (P1a: solo; design 4.1) ----

void RunHome(bool rejoin) {
    CoopTeleport::DropMapChange("the trial's run is over");
    // (a guest: the host's value for this run is not taken again; rca-trial-guest-again-0144 F4: after a failed Again
    // it is: the mid-run join (SessionFrame) takes us in late; a second failure is Abort's cancel, which marks it)
    const std::uint32_t id = g_run.Now(RunMs()).run_id;
    g_done_run_id = rejoin ? 0 : id;
    if (rejoin) g_ours_run_id = id;
    g_run.Home();
    NotInArena();
    g_left = false;
    Log("run: idle");
    if (rejoin) {
        CoopHook::LocalNotice("Trial of Courage: you missed the start: joining the run now.");
        Log("run: our Again trip failed: the host's run is joined late");
    }
}

// design-trial-guest-page-0145 P2: a guest's own end of the run (a lost link, the host gone, a quit by hand, a trip that
// cannot start, Leave run): Run::Drop (leaving, ours from here, nothing sent) and out of the arena at once: until RunHome
// a dropped guest still said in_arena, so the others counted a player on his way to the title as standing.
void GuestDrop(std::uint64_t /*now*/, const std::string& why) {   // (the drop takes the run clock: RunMs)
    Log(why);
    g_run.Drop(RunMs());   // (fix-trial-clock-in-hold-0145: the run clock, never the wall)
    NotInArena();
    g_left = true;
}

// design-trial-midrun-players-0152 P3: a guest whose run has no owner any more (no new host in 10 s, or our own link
// gone). In the arena: the result first (Run::Orphan; SessionFrame takes us home after kOrphanResultMs, Back at once);
// nothing to show (still in the gather, or our trip under way): straight home, as before.
void OwnerGone(const State& s, std::uint64_t now, bool link, const std::string& why) {
    const bool there = s.step == Step::idle && (g_in_arena || g_waiting) && CoopSave::TrialOn();
    if (!there || !g_run.Orphan(RunMs(), now)) return GuestDrop(now, why + ": our run ends (a disconnect), the trip home");
    g_orphan_note = link ? "The connection to the host is gone." : "The host left the game.";
    Log(why + ": our run ends (a disconnect), its result first");
    CoopHook::LocalNotice(link ? "Trial of Courage: the connection to the host is gone. Back to your story file in 20 seconds."
                               : "Trial of Courage: the host left the game. Back to your story file in 20 seconds.");
}

// Where our trip stands, for LeaveGate.
CoopRogue::TripAt TripAtOf(const State& s) {
    switch (s.step) {
    case Step::idle: return CoopRogue::TripAt::idle;
    case Step::kit_saving: return CoopRogue::TripAt::saving;
    case Step::kit_loading: return CoopRogue::TripAt::loading;
    default: return CoopRogue::TripAt::busy;
    }
}

std::uint32_t NewRunId() {
    const std::uint32_t id = coop::protocol::os_random_u32();
    return id == 0 ? 1 : id;
}

std::uint64_t NewSeed() {
    return coop::protocol::os_random_u64();
}

// design-rogue-field-arena F1: whether the story slot's progress.sav has reached Hyrule Field (the clock gate's two
// flags, CoopRogueArena::FieldReached), read again only when the file was written since. A slot not read: reached
// (the trip's own checks still hold; the field's clock may then stay pinned, logged once).
bool FieldReachedOf(const std::string& slot_dir) {
    static std::mutex mutex;   // (the game's thread at a Start, StoryLooks' worker for the menu's page)
    std::lock_guard lock(mutex);
    static std::string dir;
    static std::optional<fs::file_time_type> when;
    static bool reached = true;
    std::error_code ec;
    const auto t = fs::last_write_time(fs::path(slot_dir) / "progress.sav", ec);
    const std::optional<fs::file_time_type> now = ec ? std::nullopt : std::optional<fs::file_time_type>(t);
    if (dir == slot_dir && when == now) return reached;
    dir = slot_dir;
    when = now;
    reached = true;
    const auto slot = save::read_slot(slot_dir);
    if (!slot || slot->files.empty()) {
        Log("field arena: the story slot's progress.sav could not be read: taken as reached");
        return reached;
    }
    const auto& p = slot->files.front().bytes;
    const auto value = [&](std::uint32_t hash) -> std::optional<std::uint32_t> {
        auto at = save::save_value_at(p, hash);
        if (!at) at = save::save_value_at(p, hash, save::kSaveTypeBool);
        if (!at || at->offset + 4 > p.size()) return std::nullopt;
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[at->offset + i]) << (8 * i);
        return v;
    };
    const auto arrive = value(CoopRogueArena::kArriveEntranceHash);
    const auto adult_first = value(CoopRogueArena::kEnteredFirstAdultHash);
    reached = CoopRogueArena::FieldReached(arrive, adult_first);
    Log(std::string("field arena: story slot ") + (reached ? "has" : "has NOT") + " reached Hyrule Field (arrive " +
        (arrive ? std::to_string(*arrive) : std::string("-")) + ", first adult " +
        (adult_first ? std::to_string(*adult_first) : std::string("-")) + ")");
    return reached;
}

// fix-menu-step-stall-0152: what the menu's Start row needs from the disk, read on a worker. The page asks every
// kProblemEveryMs on the game's main thread, and the folder's walk (with a field arena also the whole progress.sav) ran
// there under the menu's lock. The defaults stand until the first look is in: no refusal shown (Start reads it anew).
struct StoryLook {
    bool file = true;
    bool field_reached = true;
};
std::atomic<bool> g_look_field{false};   // the next run's arena is a field one: field_reached is asked too
CoopBackgroundScan::Scan<StoryLook>& StoryLooks() {
    // (never destroyed, as CoopPuppetConfig's scan: StopStoryLooks ends and joins the worker before any static goes)
    static auto* looks = new CoopBackgroundScan::Scan<StoryLook>([] {
        StoryLook look;
        const std::string slot = CoopSave::PlayedSlotDir();
        look.file = !slot.empty();
        if (look.file && g_look_field.load()) look.field_reached = FieldReachedOf(slot);
        return look;
    });
    return *looks;
}

// design 4.4's refusals, as the game is now (P1b: the menu's Start row says the first one). `look`: the disk's part as
// the worker last read it (the menu's page); null: read now (a Start).
CoopRogue::StartAsk Ask(const State& s, const StoryLook* look = nullptr) {
    CoopRogue::StartAsk a;
    a.run = g_run.State();
    if (s.step != Step::idle) a.run = CoopRogue::RunState::gather;   // (a trip or a dev command under way: busy)
    a.folder_switch = !CoopSave::FolderNow().empty();
    a.session = CoopSave::SessionLive();
    // (P1b guess, from coop_pause.cpp's host_now: a session's host is the game whose Lobby says host == self)
    const CoopLobby::Seen seen = CoopLobby::Now();
    a.host = a.session && seen.connected && seen.host != 0 && seen.host == seen.self &&
             !seen.no_host;   // (design-official-game-host-rows-0145: a server with no hosting game counts no run)
    // (one game mode at a time, design 4.6: also the next Host's choice, so the row says it before a session starts)
    a.race = CoopRaceMode::InForce() || CoopRaceMode::Choice();
    a.hv = CoopHvMode::InForce().on || CoopHvMode::Choice().on;
    a.file = look != nullptr ? look->file : !CoopSave::PlayedSlotDir().empty();
    CoopHook::MapView v;
    a.event_fight = InGame(v) && (v.event || CoopBoss::Fighting());
    // design-rogue-field-arena F1: the field arena needs a story file that reached Hyrule Field (its clock gate)
    a.field_arena = CoopRogueArena::RowOf(g_arena).Circle();
    if (a.field_arena && a.file) {
        a.field_reached = look != nullptr ? look->field_reached : FieldReachedOf(CoopSave::PlayedSlotDir());
    }
    // P1d: a player whose game sent no trial_me, or an older one (it cannot take part: CoopRogue::kStartMeVersion)
    if (a.session) {
        const std::uint8_t me = CoopModData::MyNumber();
        for (const auto& [n, name] : CoopModData::Players()) {
            if (n == me) continue;
            const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
            if (!CoopRogue::MayStart(b ? CoopRogue::UnpackMe(*b) : std::nullopt)) a.needs_update.push_back(name);
        }
    }
    return a;
}

void StartRun(State& s) {
    const CoopRogue::StartAsk a = Ask(s);
    // (P1b guess: a randomizer seed is not read here yet; the session's seed is P1d's. Logged so a run on a seed shows.)
    Log(std::string("start asked: race ") + (a.race ? "on" : "off") + ", hv " + (a.hv ? "on" : "off") +
        ", seats " + (CoopLocalGame::HasSeats() ? std::to_string(CoopDbno::SeatsInPlay()) + " in (they play this run file with us, design P2)" : "none") + ", randomizer seed not read (guess: none)");
    if (const std::string why = CoopRogue::StartProblem(a); !why.empty()) return Say(why);
    Kit(s, true);   // the trip to the arena: autosave, title, run file (its own refusals said there)
    if (s.step != Step::kit_saving) return;
    s.run = true;
    s.start = true;   // (the run begins once the save is in: a Start refused for its save never reaches the guests)
    CoopHook::LocalNotice("Trial of Courage: saving, then the title screen.");
}

// Our Start's save is in (KitSaving): the run begins, just before the trip to the title. False: refused with its line.
bool BeginRun(State& s) {
    const CoopRogue::StartAsk a = Ask(State{});   // (asked again: the session may have changed while the game saved)
    if (const std::string why = CoopRogue::StartProblem(a); !why.empty()) {
        Abort(s, why);
        return false;
    }
    s.start = false;
    g_result.clear();
    g_record = false;
    // design-rogue-bosses B1: the host's boss waves switch rides trial_run's flags (every game plans the same).
    const std::uint8_t flags = static_cast<std::uint8_t>((a.session ? 0u : CoopRogue::kFlagSoloPause) |
                                                         (CoopCoreSwitches::TrialBosses() ? CoopRogue::kFlagBosses : 0u) |
                                                         (CoopCoreSwitches::TrialArenaBoss() ? CoopRogue::kFlagArenaBoss : 0u));
    g_run.Start(RunMs(), NewRunId(), NewSeed(), g_arena, flags);
    CoopRogue::SetFlagsLocal(true);   // (before the trip to the title: design 3 REVIEW FIX, timing)
    NotInArena();
    g_said_state = CoopRogue::RunState::gather;
    g_said_wave = 0;
    const auto r = g_run.Now(RunMs());
    Log("run: start (run " + std::to_string(r.run_id) + ", arena " + std::string(CoopRogue::ArenaName(r.arena)) +
        "): gather");
    return true;
}

void EndRun(State& s) {
    using LA = CoopRogue::LeaveAsk;
    // review-0144-gf: the wait for our game's save (its cooldown: up to kSaveCoolCapMs of shut menu) can be left at any
    // time: nothing is mounted or written by us yet, the story goes on as it is. (design-trial-guest-page-0145: the
    // gate is LeaveGate, shared with a guest's Leave run)
    switch (CoopRogue::LeaveGate(g_run.Owner(), false, g_run.State(), TripAtOf(s))) {
    case LA::cancel_save:
        Log("kit: End run during the wait for our game's save: no run");
        return Abort(s, "Start cancelled: there is no run and your story goes on.");
    case LA::no_run: return Say("no run is on.");
    case LA::not_yours: return Say("only the host ends the run: Leave run takes you back to your story file.");
    case LA::already: return Say("on the way back already.");
    case LA::wait: return Say("wait: the trip to the arena is under way.");
    case LA::go: break;
    }
    g_run.End(RunMs());
    Log("run: end asked: leaving");
    if (s.step == Step::kit_loading) {   // (on the title with the run file mounted: straight home)
        Back(s);
        s.run = true;
    }
}

// ---- P1d: a run in a session (design 4.3) ----

// The session's host by our Lobby (0: none known).
std::uint8_t HostNumber() {
    const CoopLobby::Seen seen = CoopLobby::Now();
    return seen.connected ? seen.host : std::uint8_t{0};
}
bool WeHost() {
    const CoopLobby::Seen seen = CoopLobby::Now();
    return seen.connected && seen.host != 0 && seen.host == seen.self;
}

// The host's trial_run as we have it (a guest; nothing when we host, are alone, or have no value from the host).
std::optional<CoopRogue::RunInfo> HostRun() {
    if (!CoopSave::SessionLive() || WeHost()) return std::nullopt;
    const std::uint8_t host = HostNumber();
    if (host == 0) return std::nullopt;
    const auto b = CoopModData::Get(host, CoopModData::kCoopModId, "trial_run");
    if (!b) return std::nullopt;
    return CoopRogue::UnpackRun(*b);   // (a cleared value is an erased key, never an empty one: no idle RunInfo here)
}

// fix-trial-host-cancel-wait-0145: a guest: the host, still in the session, cleared its trial_run itself (its cancel or
// its way home done), not a host gone or a value that has not come yet.
bool HostCleared() {
    if (!CoopSave::SessionLive() || WeHost()) return false;
    const std::uint8_t host = HostNumber();
    return host != 0 && host == g_run_host && CoopModData::Cleared(host, CoopModData::kCoopModId, "trial_run");
}

// A guest: the host has a run on we have not left.
bool HostRunHeard() {
    if (!CoopCoreSwitches::TrialSwitch()) return false;   // (LICHII_COOP_TRIAL=0: no run followed)
    return CoopRogue::HostRunTakesUs(true, HostRun(), g_done_run_id);
}

CoopRogue::Phase PhaseNow() {
    using RS = CoopRogue::RunState;
    if (g_run.Idle()) return CoopRogue::Phase::idle;
    if (g_run.State() == RS::result) return CoopRogue::Phase::result_seen;
    return g_in_arena ? CoopRogue::Phase::in_arena : CoopRogue::Phase::travelling;
}

// Our trial_me's value now: the phase, and (a guest out of the host's run on: its trip cancelled) out_run.
CoopRogue::MeInfo MeNow() {
    CoopRogue::MeInfo me;
    me.phase = PhaseNow();
    if (g_run.Idle()) me.out_run = CoopRogue::OutRunOf(HostRun(), g_done_run_id);   // (build-trial-edge-gate-0144)
    me.kit = CoopRogueFeatures::MyKit();
    return me;
}

// Our trial_me (design 4.2): on change, at most once a second (force: now).
void SetMe(std::uint64_t now, bool force) {
    const CoopRogue::MeInfo me = MeNow();
    if (!force && (me == g_me_sent || now - g_me_at < 1000)) return;
    const auto result = CoopModData::Set(CoopModData::kCoopModId, "trial_me", CoopRogue::PackMe(me));
    g_me_set = true;
    g_me_sent = me;
    g_me_at = now;
    if (result != CoopModData::SetResult::done && !g_said_set_fail) {
        g_said_set_fail = true;
        Log(std::string("trial_me not kept: ") + CoopModData::Words(result));
    }
}

// design-trial-seats-0145 S3 (4): our split-screen seats in the session, as MOD_DATA trial_seats (their session
// numbers; membership only), on change. A game that never had a seat in a session never sets it (every byte as before).
std::vector<std::uint8_t> g_seats_sent;
void SetSeats() {
    const std::vector<std::uint8_t> now = CoopLocalNet::SeatNumbers();
    if (now == g_seats_sent) return;
    g_seats_sent = now;   // (once per change, also when not kept)
    const auto result = CoopModData::Set(CoopModData::kCoopModId, "trial_seats", CoopRogue::PackSeats(now));
    if (result != CoopModData::SetResult::done) {
        Log(std::string("trial_seats not kept: ") + CoopModData::Words(result));
        return;
    }
    Log("run: trial_seats: " + std::to_string(now.size()) + " seat(s) of ours in the session");
}

// The owner's party (design 4.1's gather): the players whose game sent a trial_me, and those in the arena.
// design-trial-seats-0145 S3: each with the seats its trial_seats lists (a seat has no trial_me of its own).
// `waits`: gets the name of each player counted who is not (or whose seats are not) in the arena.
CoopRogue::Party PartyCount(std::vector<std::string>* waits = nullptr) {
    CoopRogue::Party p{1, g_in_arena ? 1 : 0};
    if (!CoopSave::SessionLive()) return p;
    const std::uint8_t me = CoopModData::MyNumber();
    static std::uint32_t said_run = 0;     // (build-trial-edge-gate-0144: the 'out' line once per player and run)
    static std::set<std::uint8_t> said_out;
    const std::uint32_t run_id = g_run.Idle() ? 0 : g_run.Now(RunMs()).run_id;
    if (run_id != said_run) said_run = run_id, said_out.clear();
    for (const auto& [n, name] : CoopModData::Players()) {
        if (n == me) continue;
        const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
        const auto m = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
        if (!m) continue;   // (an older game: not waited for; Start refuses with it in)
        if (run_id != 0 && CoopRogue::OutOf(*m, run_id)) {   // its trip was cancelled: the gather does not wait for it
            if (said_out.insert(n).second) {
                Log("run: player " + std::to_string(n) + " (" + name + ") is out of run " + std::to_string(run_id) +
                    " (its trip was cancelled): not waited for");
            }
            continue;
        }
        const auto sb = CoopModData::Get(n, CoopModData::kCoopModId, "trial_seats");
        const auto seats = sb ? CoopRogue::UnpackSeats(*sb) : std::nullopt;
        const CoopRogue::Party share = CoopRogue::PlayerShare(*m, seats ? seats->size() : 0);
        p.players += share.players;
        p.in_arena += share.in_arena;
        if (waits != nullptr && share.in_arena < share.players) waits->push_back(name);
    }
    return p;
}

// design-trial-seats-0145 S1: and this PC's split-screen seats, in the arena with us (made beside our Link).
CoopRogue::Party PartyNow(std::vector<std::string>* waits = nullptr) {
    const CoopRogue::Party p = PartyCount(waits);
    const int seats = CoopDbno::SeatsInPlay();
    const CoopDbno::PartyCount with = CoopDbno::WithSeats({p.players, p.in_arena}, seats, g_in_arena);
    static CoopDbno::PartyCount said{0, 0};
    if (seats > 0 && !(with == said)) {
        said = with;
        Log("run: party: 1 + " + std::to_string(seats) + " seats here, " + std::to_string(with.players) + " players, " +
            std::to_string(with.in_arena) + " in the arena");
    }
    return CoopRogue::Party{with.players, with.in_arena};
}

// design-rogue-field-arena F2 (shares): the roster is every player whose trial_me says in_arena (we: our trip reached
// the arena), by player number; our rank in it. Each game reads the same MOD_DATA, so every game finds the same split
// (a game one value late makes one entry late, never a foreign one). Downed players are not left out: each wave's start
// brings the spectating ones back up beside one standing (SignalWaveStart), so at a wave's start nobody is down.
// Solo: {0, 1}. The director takes it when it plans a wave, and uses it only in a circle arena.
CoopRogueArena::Share ShareNow() {
    if (!CoopSave::SessionLive()) return {};
    const std::uint8_t me = CoopModData::MyNumber();
    std::vector<std::uint8_t> roster;
    if (g_in_arena) roster.push_back(me);
    for (const auto& [n, name] : CoopModData::Players()) {
        if (n == me) continue;
        const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
        const auto m = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
        if (m && m->phase == CoopRogue::Phase::in_arena) roster.push_back(n);
    }
    return CoopRogueArena::ShareOf(roster, me);
}

// The owner's trial_run (design 4.2), in a session only: on a state or wave change, else every 1 s in waves; the
// cleared value once after a run. Our trial_me each frame it changes.
void Publish(std::uint64_t now) {
    if (!CoopSave::SessionLive()) return;
    SetMe(now, false);
    SetSeats();
    if (!g_run.Owner() || !g_run.SendDue(now)) return;
    const auto bytes = CoopRogue::PackRun(g_run.Now(RunMs()));
    const auto result = CoopModData::Set(CoopModData::kCoopModId, "trial_run", bytes);
    if (result != CoopModData::SetResult::done && !g_said_set_fail) {
        g_said_set_fail = true;
        Log(std::string("trial_run not kept: ") + CoopModData::Words(result));
    }
    g_run.Sent(now);
}

// The trial_me versions of the other players in the run (CoopRogue::OnTheRun; a player with no trial_me is in no run),
// and whether each of their games knows the props (CoopRogue::KnowsProps): looked at 4 times a second.
struct RunGames {
    std::vector<std::uint8_t> versions;
    bool props = true;
};
const RunGames& GamesInRun(std::uint64_t now) {
    static RunGames games;
    static std::uint64_t at = 0;
    if (!CoopSave::SessionLive()) {
        at = 0;
        games = RunGames{};
        return games;
    }
    if (at != 0 && now - at < kPollMs) return games;
    at = now;
    games.versions.clear();
    const std::uint8_t me = CoopModData::MyNumber();
    std::string who;
    for (const auto& [n, name] : CoopModData::Players()) {
        if (n == me) continue;
        const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
        const auto m = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
        if (m && CoopRogue::OnTheRun(*m)) games.versions.push_back(m->version);
        if (m && !CoopRogue::KnowsProps(*m)) who += (who.empty() ? "" : ", ") + name;
    }
    if (who.empty() != games.props) {
        Log(who.empty() ? std::string("run: every game in the run knows the shrines, chests and pots")
                        : "run: no shrine, chest or pot while an older game is in the run (" + who + ")");
    }
    games.props = who.empty();
    return games;
}

// (under g_mutex) design-trial-six-merge-0153: the run's features, from this one place: their values under mod
// "coop.trial", a wave's start, the run's end, a host change (coop_rogue_features.h). Solo too, with nothing sent.
void FeaturesFrame(std::uint64_t now) {
    namespace fe = CoopRogueFeatures;
    static fe::Driver driver(fe::List());
    static const fe::Io io{
        [](std::string_view key, std::span<const std::uint8_t> value) {
            const auto r = CoopModData::Set(CoopRogueWire::kModId, key, value);
            return r == CoopModData::SetResult::done ? std::string() : std::string(CoopModData::Words(r));
        },
        [](std::uint8_t player, std::string_view key) { return CoopModData::Get(player, CoopRogueWire::kModId, key); },
        [](std::uint8_t player, std::string_view key) {
            return CoopModData::Cleared(player, CoopRogueWire::kModId, key);
        },
        [] {
            const std::uint8_t me = CoopModData::MyNumber();
            std::vector<std::uint8_t> others;
            for (const auto& [n, name] : CoopModData::Players()) {
                if (n != me) others.push_back(n);
            }
            return others;
        },
        [](const std::string& line) { Log(line); },
    };
    fe::Now v;
    if (!g_run.Idle()) {
        v.run = g_run.Now(RunMs());
        v.owner = g_run.Owner();
        v.in_arena = g_in_arena;
        v.session = CoopSave::SessionLive();
        const RunGames& games = GamesInRun(now);
        v.props = games.props;
        v.versions = games.versions;
        v.from = v.owner ? std::uint8_t{0} : g_run_host;
    }
    driver.Step(v, now, io);
}

// A guest's Again (the host chose it: a new run id in gather): the same trip as the owner's, without Run::Again.
void GuestAgain(State& s, std::uint64_t now) {
    if (g_base.slot_dir.empty()) {
        GuestDrop(now, "again (guest): the story slot is not known: our run ends");
        return;
    }
    NotInArena();
    g_said_wave = 0;
    CoopTeleport::DropMapChange("the trial's run starts again");
    s = State{};
    s.run = true;
    s.step = Step::again_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
    if (!CoopSave::TitleUp()) AskTitle();
    CoopHook::LocalNotice("Trial of Courage: again: the title screen, then a fresh run file.");
    Log("run: again (guest, run " + std::to_string(g_run.Now(RunMs()).run_id) + "): to the title");
}

// rca-trial-stale-run-rejoin-0144: we own a run (solo / host) and the session names another player host (we came back
// as a guest: the server was lost and a friend rejoined first, or our link dropped long enough for a migration). The
// host runs our run (it took it over while we were gone): we follow it as a mirror (the guest's rules from here);
// another run of its own, or none for kOtherHostMs: our run ends, the owner's own end (RunFrame: the trip home, the
// kit's check once, the cleared value once). 'Another host' is positive (CoopRogue::OwnerUnderHost): never while
// reconnecting, never when we host again (the run goes on and is published again, as before).
void OwnerUnderHostFrame(const State& s, std::uint64_t now, bool live) {
    const CoopLobby::Seen seen = CoopLobby::Now();
    const bool connected = live && seen.connected;
    if (!connected || seen.host == 0 || seen.host == seen.self) {
        g_other_host = false;
        return;
    }
    if (!g_other_host) {
        g_other_host = true;
        g_other_host_at = now;
    }
    const auto in = HostRun();
    const auto r = g_run.Now(RunMs());
    const std::uint64_t since = now >= g_other_host_at ? now - g_other_host_at : 0;
    const auto u = CoopRogue::OwnerUnderHost(g_run.Owner(), r.state, connected, seen.host, seen.self, in, r.run_id, since);
    if (s.step != Step::idle) return;   // (a trip of ours under way: acted on once it is done)
    const std::string who = "player " + std::to_string(seen.host);
    if (u == CoopRogue::UnderHost::follow) {
        Log("run: " + who + " hosts our run now: we follow it (run " + std::to_string(r.run_id) + ", " +
            CoopRogue::StateName(in->state) + ", wave " + std::to_string(in->wave) + ")");
        g_run.Mirror(*in, RunMs(), now);
        g_run_host = seen.host;
        g_other_host = false;
    } else if (u == CoopRogue::UnderHost::end) {
        Log("run: our session changed (" + who + " hosts, run " + std::to_string(r.run_id) +
            " is not its): our run ends, the trip home");
        g_run.End(RunMs());
        g_other_host = false;
    }
}

// design-trial-midrun-players-0152 P2 (under g_mutex): the banner of a run already on when we came, in our own story
// play (never on the title): once, then at each of its next two waves (LateLineDue).
void LateLine() {
    if (g_late_run_id.load(std::memory_order_relaxed) == 0 || !g_run.Idle() || g_state.step != Step::idle) return;
    const auto in = HostRun();
    if (!in || in->run_id != g_late_run_id || !CoopRogue::LateLineDue(g_late_said, g_late_wave, *in)) return;
    CoopHook::MapView v;
    if (!InGame(v)) return;
    ++g_late_said;
    g_late_wave = in->wave;
    std::string host = "The host";
    const std::uint8_t number = HostNumber();
    for (const auto& [n, name] : CoopModData::Players()) {
        if (n == number && !name.empty()) host = name;
    }
    CoopHook::LocalNotice(host + "'s Trial of Courage run is on" +
                          (in->wave > 0 ? " (wave " + std::to_string(in->wave) + ")" : std::string()) +
                          ". Join it: Game rules > Game modes > Trial of Courage.");
}

// Each busy frame (under g_mutex): the host's trial_run mirrored, migration, our own end, a guest's trips.
void SessionFrame(State& s, std::uint64_t now) {
    using RS = CoopRogue::RunState;
    const bool live = CoopSave::SessionLive();
    if (g_run.Idle() || !g_run.Owner()) g_other_host = false;
    if (g_run.Orphaned()) {   // (design-trial-midrun-players-0152 P3: our own result, whatever the session does now)
        // (a next run gathering already: home at once, so its trip takes us along as everyone)
        const auto in = live ? HostRun() : std::nullopt;
        const bool next = in && in->state == RS::gather && in->run_id != g_run.Now(RunMs()).run_id;
        if (next) g_ours_run_id = in->run_id;
        if (next || g_run.OrphanDone(now)) {
            GuestDrop(now, next ? "run: the host's next run gathers: our result ends, the trip home"
                                : "run: our result was shown: the trip home");
        }
        return;
    }
    if (!g_run.Idle() && !g_run.Owner()) {
        if (!live) {
            if (g_run.State() != RS::leaving) OwnerGone(s, now, true, "run: our connection is gone");
            else GuestDrop(now, "run: our connection is gone on the way home");
            return;
        }
        if (WeHost()) {   // (design 4.3 migration: the server named us; our mirror goes on as the owner)
            if (g_run.TakeOver(RunMs())) {
                const auto r = g_run.Now(RunMs());
                Log("run: we host now: the run is ours (run " + std::to_string(r.run_id) + ", " +
                    CoopRogue::StateName(r.state) + ", wave " + std::to_string(r.wave) + ", " +
                    std::to_string(r.elapsed_ms) + " ms)");
                CoopHook::LocalNotice("Trial of Courage: you host the run now.");
            }
            return;
        }
    }
    if (!g_run.Idle() && g_run.Owner()) {
        OwnerUnderHostFrame(s, now, live);
        return;
    }
    if (!live || WeHost()) return;
    const auto in = HostRun();
    if (!in) {
        // fix-trial-host-cancel-wait-0145: the host, still here, cleared its value: its run is over, ours ends at once;
        // none has come (a host gone, a connection of ours that is new): the 10 s rule. (A cleared value is an erased
        // key, so no idle value ever comes: UnpackRun.)
        if (g_run.HostCancelled(HostCleared())) {
            GuestDrop(now, "run: the host cancelled its run (its value cleared, the host still in the session): our trip home");
        } else if (g_run.HostLost(now)) {
            OwnerGone(s, now, false, "run: no host value for 10 s");
        }
        return;
    }
    if (in->run_id == g_done_run_id) return;   // (that run is over for us: the host is on its way back too)
    if (in->state == RS::gather) g_ours_run_id = in->run_id;   // (here for its start, also while still on our way home)
    // trial-saves-trips-0144: the host's next run while we are still on the way home from the last one: taken once we are
    // home (else the way home marked the new run as done, RunHome, and we stayed out of it).
    // rca-trial-guest-again-0144 F2: on our way home (back_to_title) nothing is mirrored, whatever the run id (a failed
    // Again: the new id was mirrored first, and its gather put over our leaving undid the way home's safe window).
    if (!g_run.Idle() && (s.step == Step::back_to_title ||
                          (in->run_id != g_run.Now(RunMs()).run_id && g_run.State() == RS::leaving && s.step == Step::idle))) {
        return;
    }
    if (g_run.Idle() && TestStaysOut()) {   // (a test's outsider: never taken, as a cancelled trip)
        g_done_run_id = in->run_id;
        Log("run: the host's run " + std::to_string(in->run_id) + " (" + CoopRogue::StateName(in->state) +
            "): we stay out (LICHII_COOP_TEST_TRIAL_OUT=1, tests only)");
        return;
    }
    // design-trial-midrun-players-0152 P2: a run already on when we came: out of it (the done-run state, told to the
    // others at once) until the player picks Join run.
    if (CoopRogue::LateJoin(g_run.Idle(), in->state, in->run_id == g_ours_run_id)) {
        g_done_run_id = in->run_id;
        g_late_run_id = in->run_id;
        g_late_said = 0;
        g_late_wave = 0;
        SetMe(now, true);
        Log("run: the host's run " + std::to_string(in->run_id) + " (" + CoopRogue::StateName(in->state) + ", wave " +
            std::to_string(in->wave) + ") was on when we came: ours to join (Join run)");
        return;
    }
    const bool was_idle = g_run.Idle();
    const std::uint32_t was_id = was_idle ? 0 : g_run.Now(RunMs()).run_id;
    g_run.Mirror(*in, RunMs(), now);
    g_run_host = HostNumber();
    if (was_idle) {
        g_said_state = RS::idle;
        g_said_wave = 0;
        NotInArena();
        g_left = false;
        g_result.clear();
        g_record = false;
        CoopRogue::SetFlagsLocal(true);   // (before our trip to the title)
        Log("run: the host's run " + std::to_string(in->run_id) + " (" + CoopRogue::StateName(in->state) + ", wave " +
            std::to_string(in->wave) + "): we take part");
    } else if (was_id != in->run_id && in->state == RS::gather && CoopSave::TrialOn() && s.step == Step::idle) {
        GuestAgain(s, now);
        return;
    }
    // Our trip to the arena: in gather, countdown or waves with no run file in (a joiner too: design 4.3; over and
    // result: we wait for the next state). P1d guess: the base is the save this game plays now (a guest: the
    // host's save in its -coop folder, as the join wrote it), not the save the host sends in the run.
    const bool travel = in->state == RS::gather || in->state == RS::countdown || in->state == RS::waves;
    if (travel && !CoopSave::TrialOn() && s.step == Step::idle) {
        CoopHook::MapView v;
        if (!InGame(v)) return;   // (on the title: the join's own load of the host's save comes first)
        Kit(s, true, now);   // (fault 3: the wait starts on this frame's clock, as KitSaving below reads it)
        if (s.step != Step::kit_saving) {
            GuestDrop(now, "run: our trip could not start: our run ends");
            return;
        }
        s.run = true;   // (g_base: once its save is in, KitSaving)
        CoopHook::LocalNotice("Trial of Courage: the host started a run: saving, then the title screen.");
        Log(std::string("run: our trip (guest") + (in->state == RS::gather ? "" : ", mid-run") + ")");
    }
}

// Flags local (FlagWatcher::set_run) from the run's start until the story save has been played kLocalAfterFrames
// frames (its load window over), or kLocalMaxMs after the run went idle.
void LocalFlags(const State& s, std::uint64_t now) {
    if (!g_run.Idle() || (s.step != Step::idle && s.run)) {
        g_local_frames = 0;
        g_local_since = 0;
        return;
    }
    if (!CoopRogue::FlagsLocal()) return;
    if (g_local_since == 0) g_local_since = now;
    CoopHook::MapView v;
    if (InGame(v) && !CoopSave::TrialOn()) ++g_local_frames;
    if (g_local_frames >= kLocalAfterFrames || now - g_local_since > kLocalMaxMs) {
        CoopRogue::SetFlagsLocal(false);
        Log(std::string("flags shared again (") +
            (g_local_frames >= kLocalAfterFrames ? "the story save played 3 s" : "2 min after the run") +
            "; guess: the load window is over by then)");
        g_local_frames = 0;
        g_local_since = 0;
    }
}

// "3:07".
std::string Clock(std::uint32_t ms) {
    const std::uint32_t sec = ms / 1000;
    return std::to_string(sec / 60) + (sec % 60 < 10 ? ":0" : ":") + std::to_string(sec % 60);
}

// The records file (coop-trial-records.txt: the records and the feats): beside coop-options.ini, else beside our own save
// folder. "" when neither is known yet.
fs::path RecordsPath() {
    if (const auto opts = CoopTitle::KitOptionsFile()) return opts->parent_path() / CoopRogue::kRecordsFile;
    std::string own = g_base.own_dir;
    if (own.empty() && !CoopSave::TrialOn()) own = CoopSave::FolderNow();
    if (own.empty()) return {};
    return save::own_dir_of(fs::path(own)).parent_path() / CoopRogue::kRecordsFile;
}

// trial-hud-look: the result's line, a timed one too: queued behind the last fight's notices it came seconds late. A
// line too wide for the banner leaves out "Trial of Courage: ".
void CueResult(const std::string& result) {
    std::string line = "Trial of Courage: " + result;
    if (CoopNativeUi::Width(line) > CoopNativeUi::BannerWidth()) line = result;
    CoopNativeUi::CueBanner(line, CoopGameClock::NowMs() + CoopRogueHud::kResultCueMs);
}

// The result (design 4.5): its line on the banner, the records file (each game its own, never sent).
void Result(const CoopRogue::RunInfo& r) {
    g_result = "Wave " + std::to_string(r.wave) + "   " + Clock(r.elapsed_ms) + "   " + std::to_string(r.kills) +
               (r.kills == 1 ? " kill" : " kills");
    CoopRogue::Record rec;
    rec.arena = std::string(CoopRogue::ArenaName(r.arena));
    const int most = r.run_id == g_party_most_run ? std::max<int>(g_party_most, r.party_size) : r.party_size;
    rec.players = std::max(1, most);
    rec.wave = r.wave;
    rec.time_ms = r.elapsed_ms;
    rec.kills = r.kills;
    rec.level = r.party_level;
    {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char buf[16] = {};
        std::strftime(buf, sizeof buf, "%Y-%m-%d", &tm);
        rec.date = buf;
    }
    // (design-trial-midrun-players-0152 P3: the owner gone in the countdown: no wave was fought, no record)
    if (r.wave == 0) {
        Log("result: no wave was fought: no record");
        g_record = false;
        CueResult(g_result + ".");
        return;
    }
    const fs::path file = RecordsPath();
    g_record = false;
    if (!file.empty()) {
        // (the feats' lines are in it too: written whole beside it and moved over, never over a file that is there and
        // cannot be read)
        const auto text = CoopRogueFeatsGame::ReadWhole(file);
        const auto added = CoopRogue::AddRecord(text.value_or(std::string()), rec);
        CoopFileWrite::Failure why{file.filename().string(), "read", 0, "it is there and cannot be read"};
        const bool ok = text && CoopFileWrite::WriteWhole(file, added.text, &why);
        g_record = text && added.new_record;
        Log("result: " + CoopRogue::FormatRecord(rec) + (ok ? " written to " : " NOT written to ") + file.string() +
            (g_record ? " (new record)" : "") + (ok ? std::string() : ": " + why.Text()));
    } else {
        Log("result: " + CoopRogue::FormatRecord(rec) + " (no records file: no coop-options.ini found)");
    }
    CueResult(g_result + (g_record ? ". A new record!" : "."));
    if (g_run.Orphaned()) return;   // (OwnerGone has said what comes next: nobody chooses)
    CoopHook::LocalNotice(g_run.Owner() ? "Trial of Courage: Again or Back: Game modes > Trial of Courage."
                                        : "Trial of Courage: the host chooses Again or Back.");
}

// Again (host/solo, from the result): a new run id and seed, the run file written again from the story slot.
void AgainRun(State& s) {
    if (g_run.State() != CoopRogue::RunState::result) return Say("Again: only at the result.");
    if (s.step != Step::idle) return Say("wait: a trip is under way.");
    if (g_base.slot_dir.empty()) return Say("Again: the story slot is not known: Back, then Start run.");
    const std::uint64_t now = NowMs();
    if (!g_run.Again(RunMs(), NewRunId(), NewSeed())) return;
    NotInArena();
    g_said_wave = 0;
    CoopTeleport::DropMapChange("the trial's run starts again");
    s = State{};
    s.run = true;
    s.step = Step::again_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
    if (!CoopSave::TitleUp()) AskTitle();
    CoopHook::LocalNotice("Trial of Courage: again: the title screen, then a fresh run file.");
    Log("run: again (run " + std::to_string(g_run.Now(RunMs()).run_id) + "): to the title");
}

// Again's trip: on the title the story folder is mounted again (the run file is written only while the trial folder
// is not mounted, design 3's REVIEW FIX), then kit_to_title writes it and mounts it.
void AgainToTitle(State& s, std::uint64_t now) {
    if (!CoopSave::TitleUp() || !CoopSave::SetTrial(false)) {
        if (!CoopSave::TitleUp() && LeftNoTitle()) return TitleStuck(s, now);
        if (now > s.until) Abort(s, "Again: the title or the story folder did not come: the run ends");
        else AskTitleAgain(s, now);
        return;
    }
    s.own_dir = g_base.own_dir;
    s.slot_dir = g_base.slot_dir;
    s.age = g_base.age;
    s.step = Step::kit_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
    Log("again: the story folder is mounted: the run file next");
}
int AddXpLocked(std::uint32_t points);   // (below: the party pool, under g_mutex)

// rca-trial-guest-again-0144 F1: our own trip steps out of a run, and the safe window (ReviveAll + the shield) set
// with one line per flip.
CoopRogue::TripStep TripStepOf(const State& s) {
    switch (s.step) {
    case Step::kit_to_title: return CoopRogue::TripStep::kit_to_title;
    case Step::again_to_title: return CoopRogue::TripStep::again_to_title;
    case Step::back_to_title: return CoopRogue::TripStep::back_to_title;
    default: return CoopRogue::TripStep::none;
    }
}
void SetSafe(bool on, const State& s, CoopRogue::RunState state) {
    CoopRogue::SetReviveAll(on);
    if (on == CoopRogue::TripSafe()) return;
    CoopRogue::SetTripSafe(on);
    if (!on) return Log("trip safe: off");
    const auto step = TripStepOf(s);
    const char* why = step == CoopRogue::TripStep::kit_to_title     ? "kit_to_title"
                      : step == CoopRogue::TripStep::again_to_title ? "again_to_title"
                      : step == CoopRogue::TripStep::back_to_title  ? "back_to_title"
                                                                    : CoopRogue::StateName(state);
    Log(std::string("trip safe: on (") + why + ")");
}

// Each frame with a run on (under g_mutex): the owner's timed steps, the lines, the trip home.
void RunFrame(State& s, std::uint64_t now) {
    using RS = CoopRogue::RunState;
    if (g_run.Idle()) return;
    // A hand quit to the title mid-run (no trip of ours): the run ends (design 4.4).
    if (s.step == Step::idle && g_run.State() != RS::leaving && g_run.State() != RS::gather && CoopSave::TrialOn() &&
        CoopSave::TitleUp()) {
        Log("run: the title came up with no trip of ours: the run ends");
        if (g_run.Owner()) {
            g_run.End(RunMs());
        } else {
            GuestDrop(now, "run: a guest's own run ends: the others play on");
        }
    }
    if (g_run.Owner()) g_run.Tick(RunMs(), PartyNow());
    // design 4.4 (P1c): nobody standing (the DBNO machine's run rule) = over. Not proven 3's fallback: a Game Over
    // of the game's own in the waves (the Life step guard not live) is the same.
    {
        const bool all_down = CoopRogue::TakeAllDown();
        const std::uint64_t game_overs = CoopSave::GameOverSaves();
        if (g_run.State() == CoopRogue::RunState::waves) {
            if (all_down) {
                Log("run: nobody standing: over");
                g_run.AllDown(RunMs());
            } else if (game_overs != g_game_overs) {
                Log("run: the game's own Game Over in the waves (no Life step guard?): over");
                g_run.AllDown(RunMs());
            }
        }
        if (g_run.State() != CoopRogue::RunState::waves) g_game_overs = game_overs;
    }
    // design-rogue-hordes P1 (coop_rogue_director.h): the wave is the run's clock (it never waits for kills); the
    // director's kills go into the party's count and pool of experience.
    if (g_run.Owner() && g_run.State() == RS::waves) {
        const auto clock = g_run.Now(RunMs());
        // P2: the clock with the champion hold. A new run starts it at wave 1; a host change (or a clock out of step
        // with the run's wave) goes on from the run's wave as beginning now (that wave may run up to one wave long).
        const std::uint16_t run_wave = std::max<std::uint16_t>(clock.wave, 1);
        // rca-trial-no-enemies-0144: the waves count here whether or not the spawn step runs: said when it does not.
        static CoopRogueDirector::DriveWatch drive;
        if (const auto line = drive.Step(clock.run_id, run_wave, now, CoopRogueDirector::DrivenAt(clock.run_id))) {
            Log(*line);
            CoopHook::LocalNotice("The trial could not bring its enemies.");
        }
        g_champion_clock.SetBosses((clock.flags & CoopRogue::kFlagBosses) != 0);  // design-rogue-bosses B1
        if (clock.run_id != g_champion_clock_run || g_champion_clock.Wave() != run_wave) {
            if (run_wave == 1) {
                g_champion_clock.Reset();
            } else {
                g_champion_clock.Resume(run_wave, clock.elapsed_ms);
                Log("wave clock goes on from wave " + std::to_string(run_wave) + " at " +
                    std::to_string(clock.elapsed_ms) + " ms");
            }
            g_champion_clock_run = clock.run_id;
            g_champion_held = false;
            g_boss_of_wave = run_wave;
            g_boss_of = BossesOf(clock, run_wave);
        }
        // Each kill: the party's count (AddKill) and its pool entry (design-rogue-levelup 4.0) through AddXpLocked,
        // under the g_mutex this frame already holds (the public CoopRogueModule::AddXp takes g_mutex itself).
        for (const CoopRogueDirector::Kill& k : CoopRogueDirector::TakeKills()) {
            g_run.AddKill(k.xp);
            AddXpLocked(k.xp);
            CoopRogueFeatsGame::CountKill(clock.run_id, k.kind, k.elite);   // (design-trial-feats-0153 phase 3)
            const CoopRogueWaves::KindRow* row = CoopRogueWaves::RowAt(k.kind);
            if (row != nullptr && row->tier == CoopRogueWaves::Tier::champion) {
                g_champion_clock.ChampionDone(k.wave, clock.elapsed_ms);
                Log("champion of wave " + std::to_string(k.wave) + " down at " +
                    std::to_string(clock.elapsed_ms) + " ms");
            }
            // design-rogue-bosses B1: a boss wave holds until its boss falls (a pair: both).
            if (const CoopRogueWaves::BossRow* boss = CoopRogueWaves::BossAt(k.kind)) {
                // (B2: the wave's boss entries, a pair or two kinds, all fall before it goes on)
                const unsigned of = k.wave == g_boss_of_wave ? g_boss_of : BossesOf(clock, k.wave);
                g_champion_clock.ChampionDone(k.wave, clock.elapsed_ms, of);
                CoopRogueFeatsGame::CountBoss(clock.run_id, k.wave, of);
                Log("boss " + std::string(boss->kind.actor) + " of wave " + std::to_string(k.wave) + " down at " +
                    std::to_string(clock.elapsed_ms) + " ms (xp " + std::to_string(k.xp) + ")");
            }
        }
        if (g_champion_clock.Holding(clock.elapsed_ms) && !g_champion_held) {
            g_champion_held = true;
            Log("wave " + std::to_string(g_champion_clock.Wave()) +
                " held for its champion (at most " + std::to_string(g_champion_clock.HoldMostMs() / 1000) +
                " s from its start)");
        }
        if (const std::uint16_t w = g_champion_clock.Tick(clock.elapsed_ms); w > clock.wave) {
            g_run.SetWave(w);
            // design-trial-midrun-players-0152 P1: the arena's head count, read once here at the wave start (trial_me
            // in_arena + seats), before this wave's plan: its budget, its bosses, the next level's need, the records.
            const int in_arena = std::max(PartyNow().in_arena, 1);
            const bool moved = g_run.SetParty(in_arena);
            Log("run: party " + std::to_string(in_arena) + " at wave " + std::to_string(w) + (moved ? " (changed)" : ""));
            g_champion_held = false;
            g_boss_of_wave = w;
            g_boss_of = BossesOf(g_run.Now(RunMs()), w);   // (the party size the director plans wave w with)
        }
    }
    const auto r = g_run.Now(RunMs());
    // design-trial-midrun-players-0152 P1 (G7): the records' bucket is the most players this run had (each game its own).
    if (r.run_id != g_party_most_run) {
        g_party_most_run = r.run_id;
        g_party_most = 0;
    }
    g_party_most = std::max<int>(g_party_most, r.party_size);
    // design-trial-midrun-players-0152 P2: a guest that came mid-wave is in from this wave's start (before the wave is
    // said and published: its picks and its share begin with it); one that hosts the run now: at once.
    if (g_waiting && (g_run.Owner() ? r.state == RS::waves : CoopRogue::ArriveAt(g_arrived_wave, r.wave, r.state))) {
        g_waiting = false;
        g_in_arena = true;
        Log("run: in the arena from wave " + std::to_string(r.wave) + " (came in wave " +
            std::to_string(g_arrived_wave) + ")");
    }
    // (and shielded while its run file is in and it is not: the loads, the arrival, the wait for the wave)
    const bool joining = !g_run.Owner() && r.state == RS::waves && !g_in_arena && CoopSave::TrialOn();
    SetSafe(joining || CoopRogue::TripSafe(r.state, TripStepOf(s)), s, r.state);
    if (r.state != g_said_state) {
        Log(std::string("run: ") + CoopRogue::StateName(r.state) + " (wave " + std::to_string(r.wave) + ", " +
            std::to_string(r.elapsed_ms) + " ms)");
        CoopNativeUi::EndCue();   // (a timed line of the state left: gone with it)
        // design-rogue-field-arena F1 (4.4 "Time"): every game in the arena (its run file in) sets dusk once at the
        // countdown in a circle arena (rca-trial-bystander-0144 fix 5.3: no clock crosses worlds, so none waits for
        // another's). The clock is the run file's: Back loads the story's.
        if (r.state == RS::countdown && CoopSave::TrialOn() && CoopRogueArena::RowOf(r.arena).Circle()) {
            const bool asked = CoopTime::RequestSet(CoopRogueArena::kDuskHour * 3600u);
            Log(std::string("field arena: dusk ") + std::to_string(CoopRogueArena::kDuskHour) + ":00 " +
                (asked ? "asked" : "could not be asked (the clock stays as the file's)"));
        }
        if (r.state == RS::leaving) CoopHook::LocalNotice("Trial of Courage: the run ends: back to your story file.");
        if (r.state == RS::result) Result(r);
        g_said_state = r.state;
    }
    // trial-hud-look: the countdown and the wave's start are timed lines on the banner (CueBanner), not notices: queued,
    // each waited for the one before it and "3, 2, 1" showed after wave 1 had started.
    if (r.state == RS::countdown) {
        if (const auto c = CoopRogueHud::CountdownAt(r.state_left_ms); c.ms > 0) {
            CoopNativeUi::CueBanner(c.number == 0 ? CoopI18n::Tr("Trial of Courage: get ready!")
                                                  : std::to_string(c.number),
                                    CoopGameClock::NowMs() + c.ms);
        }
    }
    if (r.state == RS::waves && r.wave != g_said_wave) {
        g_said_wave = r.wave;
        CoopNativeUi::CueBanner(CoopI18n::Tr("Wave") + " " + std::to_string(r.wave), CoopGameClock::NowMs() + CoopRogueHud::kWaveCueMs);
        Log("run: wave " + std::to_string(r.wave));
        CoopRogue::SignalWaveStart();   // (design 4.4: a spectating player comes back up beside one standing)
    }
    if (r.state == RS::leaving && s.step == Step::idle) {
        if (CoopSave::TrialOn()) {
            Back(s);
            s.run = true;
        } else {
            RunHome();
        }
    }
}

// design-trial-guest-page-0145 4.2: every game still in the run reads the others' trial_me once a second: a player who
// says he is out of this run (Leave run, a lost link, a cancelled trip) gets one banner per run, and one when he says
// in_arena again (Rejoin); a late joiner's first in_arena: "joined the run" (NewsOf). No new message: trial_me's phase and out_run as sent since build-trial-edge-gate-0144.
void Notices(std::uint64_t now) {
    static std::uint32_t run = 0;
    static std::map<std::uint8_t, CoopRogue::PlayerSeen> seen;
    static std::uint64_t at = 0;
    if (!CoopSave::SessionLive() || g_run.Idle() || g_run.State() == CoopRogue::RunState::leaving) return;
    if (g_run.Orphaned()) return;   // (the run is over for everyone: the others going home is no news)
    if (now - at < 1000) return;
    at = now;
    const auto r = g_run.Now(RunMs());
    const std::uint32_t id = r.run_id;
    const bool first = id != run;
    if (first) run = id, seen.clear();
    const std::uint8_t me = CoopModData::MyNumber();
    for (const auto& [n, name] : CoopModData::Players()) {
        if (n == me) continue;
        const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
        const auto m = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
        if (!m) continue;
        switch (CoopRogue::NewsOf(seen[n], *m, id, r.state, first)) {
        case CoopRogue::RunNews::none: break;
        case CoopRogue::RunNews::left:
            Log("run: player " + std::to_string(n) + " (" + name + ") left run " + std::to_string(id));
            CoopHook::LocalNotice(name + " left the run.");
            break;
        case CoopRogue::RunNews::back:
            Log("run: player " + std::to_string(n) + " (" + name + ") is back in run " + std::to_string(id));
            CoopHook::LocalNotice(name + " is back in the run.");
            break;
        case CoopRogue::RunNews::joined: {   // (design-trial-midrun-players-0152 P2)
            const std::string kit(CoopRogueKits::Said(m->kit));   // (design-trial-hero-kits-0153)
            LOG_INFO(Core, "coop: trial: P{} joined the run at wave {}", static_cast<int>(n), r.wave);
            CoopHook::LocalNotice(name + " joined the run" + (kit.empty() ? "" : " (" + kit + ")") + ".");
            break;
        }
        }
    }
}

// What the objects' side needs of the run (coop_rogue_director.h RunView): published when it changes.
void PublishRun(std::uint64_t run_now) {   // (run_now: RunMs)
    using RS = CoopRogue::RunState;
    static CoopRogueDirector::RunView said;
    const auto r = g_run.Now(run_now);
    CoopRogueDirector::RunView v;
    v.on = r.state != RS::idle;
    v.waves = r.state == RS::waves;
    v.owner = g_run.Owner();
    if (v.on) {
        v.run_id = r.run_id;
        v.seed = r.seed;
        v.wave = r.wave;
        v.arena = r.arena;
        v.players = static_cast<std::uint8_t>(r.party_size == 0 ? 1 : r.party_size);
        v.bosses = (r.flags & CoopRogue::kFlagBosses) != 0;  // design-rogue-bosses B1
        v.arena_boss = (r.flags & CoopRogue::kFlagArenaBoss) != 0;  // B3
        v.share = ShareNow();
        v.in_arena = g_in_arena || g_waiting;   // (the edge rule waits for our trip: the run file's load is no arena yet)
    }
    if (v == said) return;
    if (said.waves && !v.waves) CoopRogueDirector::DropKills();   // (a kill after the waves' end counts nothing)
    said = v;
    CoopRogueDirector::Publish(v);
}

// (under g_mutex) design-trial-run-pages-0153 P3: who the gather waits for, counted by every game that stands in the
// arena (not only the owner's, whose Tick decides), 4 times a second as the others' values are read.
void GatherWaits(std::uint64_t now) {
    if (g_run.Idle() || g_run.State() != CoopRogue::RunState::gather || !g_in_arena) {
        g_gather_wait = GatherWait{};
        g_gather_wait_at = 0;
        return;
    }
    if (g_gather_wait_at != 0 && now - g_gather_wait_at < kPollMs) return;
    g_gather_wait_at = now;
    GatherWait w;
    const CoopRogue::Party p = PartyNow(&w.names);
    w.count = std::max(p.players - p.in_arena, 0);
    g_gather_wait = std::move(w);
}

// (under g_mutex) The run's view for RunNow.
void PublishView(std::uint64_t run_now) {   // (run_now: RunMs)
    std::optional<RunView> v;
    if (!g_run.Idle()) {
        v = RunView{g_run.Now(run_now), g_run.Owner(), g_in_arena, g_left};
        v->waiting = g_waiting;
        v->gather_wait = g_gather_wait;
        if (g_run_kit_run != 0 && g_run_kit_run == v->info.run_id) v->kit = g_run_kit;
        if (v->info.state == CoopRogue::RunState::result) {
            v->orphaned = g_run.Orphaned();
            v->host_guest = v->owner && CoopSave::SessionLive() && !WeHost();
        }
    }
    std::lock_guard lock(g_view_mutex);
    g_view = v;
    g_view_on.store(v.has_value(), std::memory_order_release);
}

// (under g_mutex) design-rogue-levelup 4.0: the host's (solo: our) party pool.
int AddXpLocked(std::uint32_t points) {
    // (each new level takes the run's party_size: the arena's head count at the last wave start, SetParty)
    const int gained = g_run.AddXp(points);
    // (the 'rogue: level L xp X/N party P' line is the levels' (Owe), on every game: one line a level, rca fault 9)
    PublishView(RunMs());
    return gained;
}

}  // namespace

std::optional<RunView> RunNow() {
    if (!g_view_on.load(std::memory_order_acquire)) return std::nullopt;
    std::lock_guard lock(g_view_mutex);
    return g_view;
}

int AddXp(std::uint32_t points) {
    if (!g_view_on.load(std::memory_order_acquire)) return 0;   // (no run: nothing to add to)
    std::lock_guard lock(g_mutex);
    return AddXpLocked(points);
}

bool DevOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_TRIAL_DEV");
        const bool yes = v != nullptr && std::string_view(v) == "1";
        if (yes) {
            LOG_INFO(Core, "coop: rogue: LICHII_COOP_TRIAL_DEV=1: /trial kit, /trial arena, /trial back, /trial here, "
                           "/trial time");
        }
        return yes;
    }();
    return on;
}

bool OnChat(const std::string& text) {
    if (!DevOn()) return false;
    std::string_view line = Trim(text);
    if (!line.starts_with("/trial") || (line.size() > 6 && line[6] != ' ' && line[6] != '\t')) return false;
    line = Trim(line.substr(6));
    const auto sp = line.find_first_of(" \t");
    const std::string_view cmd = line.substr(0, sp);
    const std::string arg(sp == std::string_view::npos ? std::string_view{} : Trim(line.substr(sp)));
    std::lock_guard lock(g_mutex);
    // (/trial back and /trial end also while the run file waits on the title to be loaded: else nothing leaves it)
    const bool leave_cmd = cmd == "back" || cmd == "end";
    if (cmd == "end") {
        EndRun(g_state);
    } else if (cmd == "xp") {
        // (levelup P1: stands in for kills until the hordes' director calls AddXp)
        char* end = nullptr;
        const unsigned long n = std::strtoul(arg.c_str(), &end, 10);
        if (g_run.State() != CoopRogue::RunState::waves || !g_run.Owner()) {
            Say("XP counts only in the waves of a run of ours.");
        } else if (arg.empty() || end == nullptr || *end != '\0' || n == 0 || n > 100000) {
            Say("/trial xp <1-100000>");
        } else {
            const int gained = AddXpLocked(static_cast<std::uint32_t>(n));
            Log("xp " + arg + " (dev): " + std::to_string(gained) + " level(s) gained");
        }
    } else if (g_state.step != Step::idle && !(leave_cmd && g_state.step == Step::kit_loading)) {
        Say("busy with the last command");
    } else if (cmd == "here") {
        HereCmd();
    } else if (cmd == "time") {
        TimeCmd(arg);
    } else if (cmd == "start") {
        StartRun(g_state);
    } else if (cmd == "again") {
        AgainRun(g_state);
    } else if (!g_run.Idle() && cmd == "back") {
        EndRun(g_state);   // (a run on: /trial back is its End)
    } else if (!g_run.Idle()) {
        Say("a run is on: /trial end first");
    } else if (cmd == "kit") {
        Kit(g_state);
    } else if (cmd == "arena") {
        Arena(g_state, arg);
    } else if (cmd == "back") {
        Back(g_state);
    } else {
        Say("/trial start | /trial end | /trial again | /trial xp <n> | /trial kit | /trial arena [scene] | /trial back | "
            "/trial here | /trial time <h>");
    }
    g_busy.store(g_state.step != Step::idle || !g_run.Idle(), std::memory_order_relaxed);
    return true;
}

void Frame() {
    // build-unhide-trial-0144: the mode switched off (LICHII_COOP_TRIAL=0, no dev switch): no trial_me, no host's run
    // looked at, nothing armed; every other mode takes its normal branch (CoopRogue::RunOn stays false).
    if (!CoopCoreSwitches::TrialSwitch() && !DevOn()) return;
    if (!g_me_set) {   // (once: "this game knows the mode", design 4.2's trial_me; kept and sent at each join)
        std::lock_guard lock(g_mutex);
        SetMe(NowMs(), true);
    }
    // (an ask of ours still alive: dropped below, even with nothing else under way)
    if (!g_busy.load(std::memory_order_relaxed) && !g_title_ask_ours.load(std::memory_order_relaxed)) {
        // (the clock first: an idle game, solo too, takes the save lock 4 times a second, never each frame)
        const std::uint64_t now = NowMs();
        if (now - g_poll_at < kPollMs) return;   // (a guest: the host's trial_run looked at 4 times a second)
        g_poll_at = now;
        if (!CoopSave::SessionLive()) return;
        if (!HostRunHeard()) {
            if (g_late_run_id.load(std::memory_order_relaxed) != 0) {   // (a run on we were never in: its banner)
                std::lock_guard lock(g_mutex);
                LateLine();
            }
            return;
        }
        g_busy.store(true, std::memory_order_relaxed);
    }
    std::lock_guard lock(g_mutex);
    const std::uint64_t now = NowMs();
    SessionFrame(g_state, now);   // P1d: the host's run mirrored, migration, the 10 s rule, a guest's trips
    // build-trial-again-reask-0144: the trip to the title is over (a title page up, or the step left: the run file
    // loading, the arena, idle after Abort or the way home): our ask is dropped, so it never fires in a run or at home.
    if (g_title_ask_ours.load(std::memory_order_relaxed) && (CoopSave::OnTitle() || !TripToTitle(g_state.step))) {
        CoopPauseTab::CancelToTitle("the trial's trip is over");
        g_title_ask_ours = false;
    }
    switch (g_state.step) {
    case Step::idle: break;
    case Step::kit_saving: KitSaving(g_state, now); break;
    case Step::kit_to_title: KitToTitle(g_state, now); break;
    case Step::kit_loading: KitLoading(g_state, now); break;
    case Step::kit_in: KitIn(g_state, now); break;
    case Step::arena: ArenaStep(g_state, now); break;
    case Step::back_to_title: BackToTitle(g_state, now); break;
    case Step::title_load: TitleLoad(g_state, now); break;
    case Step::again_to_title: AgainToTitle(g_state, now); break;
    case Step::title_stuck: TitleStuckStep(g_state); break;
    }
    RunFrame(g_state, now);   // (idle run: returns at once)
    // design 4.6: every other mode reads the one switch (difficulty, PvP, Race, HV, pause-world, party wait, teleport)
    CoopRogue::SetRunOn(!g_run.Idle(), CoopSave::SessionLive());
    if (g_run.Idle()) SetSafe(false, g_state, CoopRogue::RunState::idle);
    Publish(now);
    FeaturesFrame(now);   // (after the wave's own step and trial_run: a new owner's values go with it)
    Notices(now);      // (design-trial-guest-page-0145: the others' leave and return)
    LateLine();        // (design-trial-midrun-players-0152 P2: the banner of a run already on when we came)
    PublishRun(RunMs());   // (design-rogue-hordes P1: the objects' side's run view)
    GatherWaits(now);
    PublishView(RunMs());  // (design-rogue-levelup P1: RunNow's view; the frame the run goes idle clears it)
    CoopRogueFeatsGame::Step(RunNow(), now, RecordsPath);   // (design-trial-feats-0153: each game its own)
    LocalFlags(g_state, now);
    g_busy.store(g_state.step != Step::idle || !g_run.Idle() || CoopRogue::FlagsLocal() ||
                     (CoopSave::SessionLive() && HostRunHeard()),
                 std::memory_order_relaxed);
}

void SetArena(const std::string& scene) {
    std::lock_guard lock(g_mutex);
    const std::uint8_t id = CoopRogue::ArenaId(scene).value_or(0);
    if (id != g_arena) Log("arena for the next run: " + std::string(CoopRogue::ArenaName(id)));
    g_arena = id;
}

void StopStoryLooks() { StoryLooks().Stop(); }

MenuTrial MenuState() {
    MenuTrial t;
    std::lock_guard lock(g_mutex);
    const std::uint64_t now = NowMs();
    const auto r = g_run.Now(RunMs());
    t.state = static_cast<int>(r.state);
    t.wave = r.wave;
    t.elapsed_ms = r.elapsed_ms;
    t.arena = std::string(CoopRogue::ArenaName(g_run.Idle() ? g_arena : r.arena));
    t.kit = KitFor(g_run.Idle() ? 0 : r.run_id);
    t.shown = CoopCoreSwitches::TrialSwitch();   // (LICHII_COOP_TRIAL=0: no row anywhere)
    // rca-trial-stale-run-rejoin-0144: a run of ours on (not the way home: a guest's own end, Drop, is an owner there too)
    t.own = !g_run.Idle() && g_run.Owner() && r.state != CoopRogue::RunState::leaving;
    t.offered = t.shown && !CoopSave::FolderNow().empty();
    if (g_run.Idle() && (g_problem_at == 0 || now - g_problem_at >= kProblemEveryMs)) {
        g_problem_at = now;
        g_look_field = CoopRogueArena::RowOf(g_arena).Circle();
        StoryLooks().Request();
        const auto look = StoryLooks().Latest();
        const StoryLook none;
        CoopRogue::StartAsk a = Ask(g_state, look ? look.get() : &none);
        // (on the title with no file loaded: a file to continue counts, design 4.4 "none to continue")
        g_problem = CoopRogue::StartProblem(a);
    }
    t.problem = g_run.Idle() ? g_problem : std::string();
    // review-0144-gf: our own Start waits for the game's save: shown as travelling, so End run can leave the wait
    if (g_run.Idle() && g_state.step == Step::kit_saving && g_state.start) {
        t.state = static_cast<int>(CoopRogue::RunState::gather);
    }
    if (r.state == CoopRogue::RunState::result) {
        t.result = g_result;
        t.record = g_record;
        if (g_run.Orphaned()) t.orphan = g_orphan_note;
    }
    // design-trial-guest-page-0145 P2: a guest out of the host's run (left or cancelled) reads it; the trip's step
    if (g_run.Idle() && t.shown) {
        if (const auto h = HostRun(); CoopRogue::OutRunOf(h, g_done_run_id) != 0) {
            t.host_state = static_cast<int>(h->state);
            t.host_wave = h->wave;
            t.kit = KitFor(h->run_id);
            t.never_in = g_late_run_id != 0 && g_late_run_id == g_done_run_id;
        }
    }
    t.trip_busy = TripAtOf(g_state) == CoopRogue::TripAt::busy;
    if (t.offered) {   // (design-trial-feats-0153: also on the title, with no run and no session)
        for (const auto& f : CoopRogueFeatsGame::Rows(now, RecordsPath)) t.feats.push_back({f.id, f.have, f.done});
    }
    return t;
}

void MenuAgain() {
    std::lock_guard lock(g_mutex);
    Log("menu: Again");
    AgainRun(g_state);
    g_busy.store(g_state.step != Step::idle || !g_run.Idle(), std::memory_order_relaxed);
}

void MenuStart() {
    if (!CoopCoreSwitches::TrialSwitch()) return;   // (LICHII_COOP_TRIAL=0: no row asks it; refused all the same)
    std::lock_guard lock(g_mutex);
    Log("menu: Start run");
    if (g_state.step == Step::title_stuck) return Say(kTitleStuckLine);
    if (g_state.step != Step::idle) {
        Say("busy: the last trip is still under way.");
        return;
    }
    CoopHook::MapView v;
    if (CoopSave::TitleUp() && !InGame(v) && g_run.Idle()) {
        const CoopRogue::StartAsk a = Ask(g_state);
        if (const std::string why = CoopRogue::StartProblem(a); !why.empty()) return Say(why);
        g_state = State{};
        g_state.step = Step::title_load;
        g_state.t0 = NowMs();
        CoopTitle::LoadHostSaveOnTitle(false, true);   // (Continue pressed: our own folder, no run file yet)
        CoopHook::LocalNotice("Trial of Courage: loading your story file first.");
        Log("title start: Continue pressed for the story file (guess: it loads PlayedSlotDir's slot)");
    } else {
        StartRun(g_state);
    }
    g_busy.store(g_state.step != Step::idle || !g_run.Idle(), std::memory_order_relaxed);
}

void MenuEnd() {
    std::lock_guard lock(g_mutex);
    Log("menu: End run");
    EndRun(g_state);
    g_busy.store(g_state.step != Step::idle || !g_run.Idle(), std::memory_order_relaxed);
}

void MenuLeave() {
    using LA = CoopRogue::LeaveAsk;
    std::lock_guard lock(g_mutex);
    Log("menu: Leave run");
    State& s = g_state;
    switch (CoopRogue::LeaveGate(g_run.Owner(), true, g_run.State(), TripAtOf(s))) {
    case LA::cancel_save:   // (a joiner's wait for its save: nothing mounted, its story goes on)
        Log("kit: Leave run during the wait for our game's save: out of the run");
        Abort(s, "You left the run: your story goes on.");
        break;
    case LA::no_run: Say("no run is on."); break;
    case LA::not_yours: Say("you host the run: End run ends it."); break;
    case LA::already: Say("on the way back already."); break;
    case LA::wait: Say("wait: the trip to the arena is under way."); break;
    case LA::go: {
        const std::uint64_t now = NowMs();
        const auto r = g_run.Now(RunMs());
        GuestDrop(now, std::string("run: leave asked (guest, ") + CoopRogue::StateName(r.state) + ", wave " +
                           std::to_string(r.wave) + "): our trip home");
        if (s.step == Step::kit_loading) {   // (on the title with the run file mounted: straight home, as End run)
            Back(s);
            s.run = true;
        }
        break;
    }
    }
    g_busy.store(g_state.step != Step::idle || !g_run.Idle(), std::memory_order_relaxed);
}

void MenuRejoin() {
    if (!CoopCoreSwitches::TrialSwitch()) return;
    std::lock_guard lock(g_mutex);
    Log("menu: Join / Rejoin run");
    if (!g_run.Idle() || g_state.step != Step::idle) return Say("busy: the last trip is still under way.");
    const auto in = HostRun();
    if (!CoopRogue::RejoinOpen(in, g_done_run_id)) return Say("the run is ending: wait for the host's next one.");
    g_ours_run_id = in->run_id;   // (asked for: not a late joiner any more)
    g_late_said = CoopRogue::kLateLines;
    Log(std::string("run: ") + (g_late_run_id != 0 ? "join" : "rejoin") + " asked (run " + std::to_string(in->run_id) + ")");
    g_done_run_id = 0;   // (the host's run takes us again: the existing mid-run join, a fresh kit, my own picks: levels Kept)
    g_busy.store(true, std::memory_order_relaxed);
}

}  // namespace CoopRogueModule
