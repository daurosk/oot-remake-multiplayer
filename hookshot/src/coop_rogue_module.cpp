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
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

#include "common/logging.h"
#include "coop/host/save_transfer.hpp"
#include "coop_boss.h"
#include "coop_hook.h"
#include "coop_hv_mode.h"
#include "coop_objects.h"
#include "coop_pause_tab.h"
#include "coop_local_game.h"
#include "coop_lobby_game.h"
#include "coop_race_mode.h"
#include "coop_rogue_arena.h"   // field arena F1: the arena rows, the field start refusal, dusk
#include "coop_rogue_director.h"
#include "coop_rogue_kit.h"
#include "coop_rogue_records.h"
#include "coop_mod_data.h"
#include "coop_rogue_run.h"
#include "coop_rogue_spawn.h"   // field arena F0: ParseHour, CentreLine
#include "coop_save.h"
#include "coop_teleport_game.h"
#include "coop_time.h"          // field arena F0: /trial time (the game's own setter)
#include "coop_testinput.h"
#include "coop_title.h"

namespace CoopRogueModule {
namespace {

namespace fs = std::filesystem;
namespace save = coop::host::save;

constexpr std::uint64_t kSaveWaitMs = 6000;      // our autosave asked: the trip goes on after it, or after this
constexpr std::uint64_t kTitleWaitMs = CoopPauseTab::kToTitleMs + 10000;
constexpr std::uint64_t kPressLineMs = 20000;    // on the title this long with the run file mounted: "Press Continue"
constexpr std::uint64_t kArenaWaitMs = 30000;
constexpr int kHeartsAfterFrames = 60;           // design Not proven 4: the hearts read 60 frames after the load
constexpr const char* kDefaultArena = "BarinadeStage";   // design-rogue-core 2 (fallback order: GanondorfStage)
constexpr const char* kSaveRefusedLine =
    "Your game could not save just now: the story continues from your last save.";

// title_load (P1b): Start run on the title: Continue pressed for the story file, then the trip from the game.
// again_to_title (P1c): Again from the result: the title, the story folder mounted again, then kit_to_title's run file.
enum class Step { idle, kit_saving, kit_to_title, kit_loading, kit_in, arena, back_to_title, title_load, again_to_title };

struct State {
    Step step = Step::idle;
    std::uint64_t t0 = 0;
    std::uint64_t until = 0;
    CoopRogue::Age age = CoopRogue::Age::child;
    std::string own_dir;
    std::string slot_dir;
    std::optional<fs::file_time_type> saved_at;
    int kit_values = 0;
    int frames = 0;
    bool said_press = false;
    std::string scene;
    bool run = false;   // (P1a) a step of the run's trip, not a dev command's
};

std::mutex g_mutex;
State g_state;
// The run (design-rogue-core 4.1; P1a: solo, our game owns it) and what the frame step last said of it.
CoopRogue::Run g_run;
bool g_in_arena = false;          // our trip reached the arena (trial_me phase in_arena)
CoopRogue::RunState g_said_state = CoopRogue::RunState::idle;
std::uint16_t g_said_wave = 0;
int g_said_count = 0;             // the countdown's last number said (3, 2, 1)
// Something to do each frame (a step under way or a run on): Frame looks at nothing else while it is false (design
// 4.4: "Run idle = no frame work beyond one bool").
std::atomic<bool> g_busy{false};
std::uint8_t g_arena = 0;   // the next run's arena id (SetArena: coop-options.ini's trial_arena)
// The run's base, kept from its Start for Again (design 4.1: "each game rewrites its run file").
struct Base {
    std::string own_dir, slot_dir;
    CoopRogue::Age age = CoopRogue::Age::child;
};
Base g_base;
std::uint64_t g_game_overs = 0;   // CoopSave::GameOverSaves when the waves began (Not proven 3's fallback)
std::string g_result;             // the last run's result line (the menu's page while the result shows)
bool g_record = false;            // and whether it was a new record
// MenuState's StartProblem, asked at most every kProblemEveryMs (it reads the save folder).
constexpr std::uint64_t kProblemEveryMs = 500;
std::uint64_t g_problem_at = 0;
std::string g_problem;
constexpr std::uint64_t kTitleLoadMs = 180000;   // Start on the title: the story file's load waited for this long
// P1d (sessions, design 4.3): a guest looks for the host's trial_run this often while nothing is under way.
constexpr std::uint64_t kPollMs = 250;
std::uint64_t g_poll_at = 0;      // (the emulator thread only: Frame before its lock)
std::uint32_t g_done_run_id = 0;  // a guest: the run it has left (the host's value for it is not taken again)
CoopRogue::MeInfo g_me_sent;      // trial_me as last set
bool g_me_set = false;
std::uint64_t g_me_at = 0;
bool g_said_set_fail = false;
// Flags local (FlagWatcher::set_run): from the run's start until the story save has been played this long.
constexpr int kLocalAfterFrames = 180;
constexpr std::uint64_t kLocalMaxMs = 120000;
int g_local_frames = 0;
std::uint64_t g_local_since = 0;

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

void Log(const std::string& line) { LOG_INFO(Core, "coop: rogue: {}", line); }
void Say(const std::string& line) {
    Log(line);
    CoopHook::LocalNotice("Trial of Courage: " + line);
}

std::optional<fs::file_time_type> WriteTime(const std::string& slot_dir) {
    std::error_code ec;
    const auto t = fs::last_write_time(fs::path(slot_dir) / std::string(save::kSlotFiles[0]), ec);
    if (ec) return std::nullopt;
    return t;
}

bool InGame(CoopHook::MapView& v) { return !CoopSave::TitleUp() && CoopHook::CurrentMapView(v); }

void Back(State& s);
void RunHome();
void StartRun(State& s);

// A trip step failed. A run's trip: cancelled (idle at once) while the run file is not mounted; once it is, the run
// ends and the trip home starts (design 6 P1a fallback: "ToTitle gives up -> run cancelled with a line, state idle").
void Abort(State& s, const std::string& why) {
    Say(why);
    const bool run = s.run;
    const std::string own = s.own_dir;
    s = State{};
    if (!run || g_run.Idle()) return;
    if (CoopSave::TrialOn()) {
        Say("the run ends: back to your story file.");
        if (g_run.State() != CoopRogue::RunState::leaving) g_run.End(NowMs());
        Back(s);
        s.run = true;
        return;
    }
    Say("the run is cancelled.");
    if (!own.empty()) {
        std::error_code ec;
        fs::remove(CoopRogue::MarkerPath(own), ec);   // (nothing was mounted: the story folder never left)
    }
    g_run.Cancel();
    g_in_arena = false;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// ---- the commands (under g_mutex) ----

void Kit(State& s, bool run = false) {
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
    s.age = v.adult ? CoopRogue::Age::adult : CoopRogue::Age::child;
    s.own_dir = own;
    s.slot_dir = slot;
    s.saved_at = WriteTime(slot);
    const bool asked = CoopSave::AskOwnAutoSave();
    Log(std::string("kit: our autosave ") + (asked ? "asked" : "could not be asked") + "; story slot " + slot);
    s.step = Step::kit_saving;
    s.t0 = NowMs();
    s.until = s.t0 + kSaveWaitMs;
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
    Log("arena " + scene + " asked");
}

void Back(State& s) {
    if (!CoopSave::TrialOn()) return Say("no run file in: nothing to go back from");
    s = State{};
    s.step = Step::back_to_title;
    s.t0 = NowMs();
    s.until = s.t0 + kTitleWaitMs;
    if (!CoopSave::TitleUp()) CoopPauseTab::ToTitle();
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

void KitSaving(State& s, std::uint64_t now) {
    const auto t = WriteTime(s.slot_dir);
    const bool saved = t && (!s.saved_at || *t != *s.saved_at);
    if (!saved && now < s.until) return;
    if (!saved) Say(kSaveRefusedLine);
    const CoopRogue::Marker m{fs::path(s.slot_dir), CoopRogue::FolderHash(s.slot_dir)};
    const fs::path marker = CoopRogue::MarkerPath(s.own_dir);
    const std::string text = CoopRogue::MarkerText(m);
    std::FILE* f = std::fopen(marker.string().c_str(), "wb");
    const bool ok = f != nullptr && std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f != nullptr) std::fclose(f);
    if (!ok || m.files.empty()) return Abort(s, "could not keep the story slot's marker in " + marker.string());
    Log("kit: story slot hashed (" + std::to_string(m.files.size()) + " files) into " + marker.string());
    CoopPauseTab::ToTitle();
    s.step = Step::kit_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
}

void KitToTitle(State& s, std::uint64_t now) {
    if (!CoopSave::TitleUp()) {
        if (now > s.until) Abort(s, "the game did not go to its title: no run file made");
        return;
    }
    const auto slot = save::read_slot(s.slot_dir);
    if (!slot) return Abort(s, "the story slot could not be read: no run file made");
    int n = 0;
    const auto run = CoopRogue::KitSlot(*slot, s.age, CoopRogue::DefaultKit(), &n);
    const fs::path trial = save::trial_dir_of(s.own_dir);
    // (design REVIEW FIX: written while the trial folder is NOT mounted; mounted only after, SetTrial(true))
    const auto result = run ? save::write_trial_save(trial, *run, s.own_dir) : save::WriteResult::failed;
    if (result != save::WriteResult::written) return Abort(s, "the run file could not be written into " + trial.string());
    if (!CoopSave::SetTrial(true)) return Abort(s, "the trial folder could not be mounted: the story file stays");
    CoopTitle::LoadHostSaveOnTitle(false, true);
    s.kit_values = n;
    s.step = Step::kit_loading;
    s.t0 = now;
    Log("kit: run file written (" + std::to_string(n) + " kit values, " +
        (s.age == CoopRogue::Age::adult ? "adult" : "child") + ") into " + trial.string() + " and mounted");
}

void KitLoading(State& s, std::uint64_t now) {
    CoopHook::MapView v;
    if (InGame(v)) {
        s.step = Step::kit_in;
        s.frames = 0;
        return;
    }
    if (!s.said_press && now - s.t0 > kPressLineMs && CoopSave::TitleUp()) {
        s.said_press = true;
        Say("Press Continue to load the run file.");
    }
}

void KitIn(State& s) {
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
    const CoopRogueArena::Row& row = CoopRogueArena::RowOf(g_run.Now(NowMs()).arena);
    const std::string scene(CoopRogueArena::SceneOf(row, s.age == CoopRogue::Age::adult));
    const std::string start(row.start);
    if (const std::string why = CoopTestInput::WarpProblem(scene, start); !why.empty()) return Abort(s, why);
    if (!CoopTeleport::MapChange(scene, start)) return Abort(s, "the map change to the arena cannot be asked");
    const std::string own = s.own_dir;
    s = State{};
    s.run = true;
    s.own_dir = own;
    s.step = Step::arena;
    s.scene = scene;
    s.t0 = NowMs();
    s.until = s.t0 + kArenaWaitMs;
    Log("run: arena " + scene + " asked");
}

void ArenaStep(State& s, std::uint64_t now) {
    CoopHook::MapView v;
    if (InGame(v) && v.scene == s.scene) {
        Log("arena " + s.scene + " age " + (v.adult ? "adult" : "child") + " in");
        if (s.run) g_in_arena = true;   // (trial_me phase in_arena: the gather's count)
        s = State{};
    } else if (now > s.until) {
        Abort(s, "the arena " + s.scene + " was not reached in " + std::to_string(kArenaWaitMs / 1000) + " s");
    }
}

// The trip home failed: the run is left idle (the line says where the game stays; /trial back tries again).
void BackFailed(State& s, const std::string& why) {
    const bool run = s.run;
    Say(why + (run ? ": /trial back tries again" : ""));
    s = State{};
    if (run) RunHome();
}

void BackToTitle(State& s, std::uint64_t now) {
    if (!CoopSave::TitleUp()) {
        if (now > s.until) BackFailed(s, "the game did not go to its title: still on the run file");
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
    if (s.run) RunHome();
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

void RunHome() {
    g_done_run_id = g_run.Now(NowMs()).run_id;   // (a guest: the host's value for this run is not taken again)
    g_run.Home();
    g_in_arena = false;
    Log("run: idle");
}

std::uint32_t NewRunId() {
    static std::random_device rd;
    std::uint32_t id = rd();
    return id == 0 ? 1 : id;
}

std::uint64_t NewSeed() {
    static std::random_device rd;
    return (static_cast<std::uint64_t>(rd()) << 32) | rd();
}

// design-rogue-field-arena F1: whether the story slot's progress.sav has reached Hyrule Field (the clock gate's two
// flags, CoopRogueArena::FieldReached), read again only when the file was written since. A slot not read: reached
// (the trip's own checks still hold; the field's clock may then stay pinned, logged once).
bool FieldReachedOf(const std::string& slot_dir) {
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

// design 4.4's refusals, as the game is now (P1b: the menu's Start row says the first one).
CoopRogue::StartAsk Ask(const State& s) {
    CoopRogue::StartAsk a;
    a.run = g_run.State();
    if (s.step != Step::idle) a.run = CoopRogue::RunState::gather;   // (a trip or a dev command under way: busy)
    a.folder_switch = !CoopSave::FolderNow().empty();
    a.session = CoopSave::SessionLive();
    // (P1b guess, from coop_pause.cpp's host_now: a session's host is the game whose Lobby says host == self)
    const CoopLobby::Seen seen = CoopLobby::Now();
    a.host = a.session && seen.connected && seen.host != 0 && seen.host == seen.self;
    // (one game mode at a time, design 4.6: also the next Host's choice, so the row says it before a session starts)
    a.race = CoopRaceMode::InForce() || CoopRaceMode::Choice();
    a.hv = CoopHvMode::InForce().on || CoopHvMode::Choice().on;
    a.split_seat = CoopLocalGame::HasSeats();
    a.file = !CoopSave::PlayedSlotDir().empty();
    CoopHook::MapView v;
    a.event_fight = InGame(v) && (v.event || CoopBoss::Fighting());
    // design-rogue-field-arena F1: the field arena needs a story file that reached Hyrule Field (its clock gate)
    a.field_arena = CoopRogueArena::RowOf(g_arena).Circle();
    if (a.field_arena && a.file) a.field_reached = FieldReachedOf(CoopSave::PlayedSlotDir());
    // P1d: a player whose game sent no trial_me (an older game: it cannot take part)
    if (a.session) {
        const std::uint8_t me = CoopModData::MyNumber();
        for (const auto& [n, name] : CoopModData::Players()) {
            if (n == me) continue;
            const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
            if (!b || !CoopRogue::UnpackMe(*b)) a.needs_update.push_back(name);
        }
    }
    return a;
}

void StartRun(State& s) {
    const CoopRogue::StartAsk a = Ask(s);
    // (P1b guess: a randomizer seed is not read here yet; the session's seed is P1d's. Logged so a run on a seed shows.)
    Log(std::string("start asked: race ") + (a.race ? "on" : "off") + ", hv " + (a.hv ? "on" : "off") +
        ", seat " + (a.split_seat ? "in" : "none") + ", randomizer seed not read (guess: none)");
    if (const std::string why = CoopRogue::StartProblem(a); !why.empty()) return Say(why);
    Kit(s, true);   // the trip to the arena: autosave, title, run file (its own refusals said there)
    if (s.step != Step::kit_saving) return;
    s.run = true;
    g_base = Base{s.own_dir, s.slot_dir, s.age};
    g_result.clear();
    g_record = false;
    const std::uint64_t now = NowMs();
    g_run.Start(now, NewRunId(), NewSeed(), g_arena, a.session ? std::uint8_t{0} : CoopRogue::kFlagSoloPause);
    CoopRogue::SetFlagsLocal(true);   // (before the trip to the title: design 3 REVIEW FIX, timing)
    g_in_arena = false;
    g_said_state = CoopRogue::RunState::gather;
    g_said_wave = 0;
    g_said_count = 0;
    CoopHook::LocalNotice("Trial of Courage: saving, then the title screen.");
    const auto r = g_run.Now(now);
    Log("run: start (run " + std::to_string(r.run_id) + ", arena " + std::string(CoopRogue::ArenaName(r.arena)) +
        "): gather");
}

void EndRun(State& s) {
    if (g_run.Idle()) return Say("no run is on.");
    if (g_run.State() == CoopRogue::RunState::leaving) return Say("on the way back already.");
    // (mid-trip only where the trip can be left: the title waiting for Continue, or nothing under way)
    if (s.step != Step::idle && s.step != Step::kit_loading) return Say("wait: the trip to the arena is under way.");
    g_run.End(NowMs());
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
    return CoopRogue::UnpackRun(*b);   // (empty: an idle RunInfo, the host's cleared value)
}

// A guest: the host has a run on we have not left.
bool HostRunHeard() {
    const auto r = HostRun();
    return r && r->state != CoopRogue::RunState::idle && r->run_id != g_done_run_id;
}

CoopRogue::Phase PhaseNow() {
    using RS = CoopRogue::RunState;
    if (g_run.Idle()) return CoopRogue::Phase::idle;
    if (g_run.State() == RS::result) return CoopRogue::Phase::result_seen;
    return g_in_arena ? CoopRogue::Phase::in_arena : CoopRogue::Phase::travelling;
}

// Our trial_me (design 4.2): on change, at most once a second (force: now).
void SetMe(std::uint64_t now, bool force) {
    CoopRogue::MeInfo me;
    me.phase = PhaseNow();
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

// The owner's party (design 4.1's gather): the players whose game sent a trial_me, and those in the arena.
CoopRogue::Party PartyNow() {
    CoopRogue::Party p{1, g_in_arena ? 1 : 0};
    if (!CoopSave::SessionLive()) return p;
    const std::uint8_t me = CoopModData::MyNumber();
    for (const auto& [n, name] : CoopModData::Players()) {
        if (n == me) continue;
        const auto b = CoopModData::Get(n, CoopModData::kCoopModId, "trial_me");
        const auto m = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
        if (!m) continue;   // (an older game: not waited for; Start refuses with it in)
        ++p.players;
        if (m->phase == CoopRogue::Phase::in_arena) ++p.in_arena;
    }
    return p;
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
    if (!g_run.Owner() || !g_run.SendDue(now)) return;
    const auto bytes = CoopRogue::PackRun(g_run.Now(now));
    const auto result = CoopModData::Set(CoopModData::kCoopModId, "trial_run", bytes);
    if (result != CoopModData::SetResult::done && !g_said_set_fail) {
        g_said_set_fail = true;
        Log(std::string("trial_run not kept: ") + CoopModData::Words(result));
    }
    g_run.Sent(now);
}

// A guest's Again (the host chose it: a new run id in gather): the same trip as the owner's, without Run::Again.
void GuestAgain(State& s, std::uint64_t now) {
    if (g_base.slot_dir.empty()) {
        Log("again (guest): the story slot is not known: our run ends");
        g_run.Drop(now);
        return;
    }
    g_in_arena = false;
    g_said_wave = 0;
    g_said_count = 0;
    s = State{};
    s.run = true;
    s.step = Step::again_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
    if (!CoopSave::TitleUp()) CoopPauseTab::ToTitle();
    CoopHook::LocalNotice("Trial of Courage: again: the title screen, then a fresh run file.");
    Log("run: again (guest, run " + std::to_string(g_run.Now(now).run_id) + "): to the title");
}

// Each busy frame (under g_mutex): the host's trial_run mirrored, migration, our own end, a guest's trips.
void SessionFrame(State& s, std::uint64_t now) {
    using RS = CoopRogue::RunState;
    const bool live = CoopSave::SessionLive();
    if (!g_run.Idle() && !g_run.Owner()) {
        if (!live) {
            Log("run: our connection is gone: our run ends (a disconnect), the trip home");
            g_run.Drop(now);
            return;
        }
        if (WeHost()) {   // (design 4.3 migration: the server named us; our mirror goes on as the owner)
            if (g_run.TakeOver(now)) {
                const auto r = g_run.Now(now);
                Log("run: we host now: the run is ours (run " + std::to_string(r.run_id) + ", " +
                    CoopRogue::StateName(r.state) + ", wave " + std::to_string(r.wave) + ", " +
                    std::to_string(r.elapsed_ms) + " ms)");
                CoopHook::LocalNotice("Trial of Courage: you host the run now.");
            }
            return;
        }
    }
    if (!live || WeHost() || (!g_run.Idle() && g_run.Owner())) return;
    const auto in = HostRun();
    if (!in || in->state == RS::idle) {
        // (the host cleared its value, or none has come: the 10 s rule)
        if (!g_run.Idle() && (in || g_run.HostLost(now))) {
            Log(in ? "run: the host's run is over (its value cleared): our trip home"
                   : "run: no host value for 10 s: our run ends (a disconnect), the trip home");
            g_run.Drop(now);
        }
        return;
    }
    if (in->run_id == g_done_run_id) return;   // (that run is over for us: the host is on its way back too)
    const bool was_idle = g_run.Idle();
    const std::uint32_t was_id = was_idle ? 0 : g_run.Now(now).run_id;
    g_run.Mirror(*in, now);
    if (was_idle) {
        g_said_state = RS::idle;
        g_said_wave = 0;
        g_said_count = 0;
        g_in_arena = false;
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
        Kit(s, true);
        if (s.step != Step::kit_saving) {
            Log("run: our trip could not start: our run ends");
            g_run.Drop(now);
            return;
        }
        s.run = true;
        g_base = Base{s.own_dir, s.slot_dir, s.age};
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

// The result (design 4.5): its lines in the chat, the records file (each game its own, never sent).
void Result(const CoopRogue::RunInfo& r) {
    g_result = "Wave " + std::to_string(r.wave) + "   " + Clock(r.elapsed_ms) + "   " + std::to_string(r.kills) +
               (r.kills == 1 ? " kill" : " kills");
    CoopRogue::Record rec;
    rec.arena = std::string(CoopRogue::ArenaName(r.arena));
    rec.players = std::max<int>(1, r.party_size);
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
    fs::path file;
    if (const auto opts = CoopTitle::KitOptionsFile()) {
        file = opts->parent_path() / CoopRogue::kRecordsFile;
    } else if (!g_base.own_dir.empty()) {
        file = save::own_dir_of(fs::path(g_base.own_dir)).parent_path() / CoopRogue::kRecordsFile;
    }
    g_record = false;
    if (!file.empty()) {
        std::string text;
        if (std::FILE* f = std::fopen(file.string().c_str(), "rb")) {
            char buf[4096];
            std::size_t got = 0;
            while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, got);
            std::fclose(f);
        }
        const auto added = CoopRogue::AddRecord(text, rec);
        bool ok = false;
        if (std::FILE* f = std::fopen(file.string().c_str(), "wb")) {
            ok = std::fwrite(added.text.data(), 1, added.text.size(), f) == added.text.size();
            std::fclose(f);
        }
        g_record = added.new_record;
        Log("result: " + CoopRogue::FormatRecord(rec) + (ok ? " written to " : " NOT written to ") + file.string() +
            (added.new_record ? " (new record)" : ""));
    } else {
        Log("result: " + CoopRogue::FormatRecord(rec) + " (no records file: no coop-options.ini found)");
    }
    CoopHook::LocalNotice("Trial of Courage: " + g_result + (g_record ? ". A new record!" : "."));
    CoopHook::LocalNotice(g_run.Owner() ? "Trial of Courage: Again or Back: Game modes > Trial of Courage."
                                        : "Trial of Courage: the host chooses Again or Back.");
}

// Again (host/solo, from the result): a new run id and seed, the run file written again from the story slot.
void AgainRun(State& s) {
    if (g_run.State() != CoopRogue::RunState::result) return Say("Again: only at the result.");
    if (s.step != Step::idle) return Say("wait: a trip is under way.");
    if (g_base.slot_dir.empty()) return Say("Again: the story slot is not known: Back, then Start run.");
    const std::uint64_t now = NowMs();
    if (!g_run.Again(now, NewRunId(), NewSeed())) return;
    g_in_arena = false;
    g_said_wave = 0;
    g_said_count = 0;
    s = State{};
    s.run = true;
    s.step = Step::again_to_title;
    s.t0 = now;
    s.until = now + kTitleWaitMs;
    if (!CoopSave::TitleUp()) CoopPauseTab::ToTitle();
    CoopHook::LocalNotice("Trial of Courage: again: the title screen, then a fresh run file.");
    Log("run: again (run " + std::to_string(g_run.Now(now).run_id) + "): to the title");
}

// Again's trip: on the title the story folder is mounted again (the run file is written only while the trial folder
// is not mounted, design 3's REVIEW FIX), then kit_to_title writes it and mounts it.
void AgainToTitle(State& s, std::uint64_t now) {
    if (!CoopSave::TitleUp() || !CoopSave::SetTrial(false)) {
        if (now > s.until) Abort(s, "Again: the title or the story folder did not come: the run ends");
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

// Each frame with a run on (under g_mutex): the owner's timed steps, the lines, the trip home.
void RunFrame(State& s, std::uint64_t now) {
    using RS = CoopRogue::RunState;
    if (g_run.Idle()) return;
    // A hand quit to the title mid-run (no trip of ours): the run ends (design 4.4).
    if (s.step == Step::idle && g_run.State() != RS::leaving && g_run.State() != RS::gather && CoopSave::TrialOn() &&
        CoopSave::TitleUp()) {
        Log("run: the title came up with no trip of ours: the run ends");
        if (g_run.Owner()) {
            g_run.End(now);
        } else {
            g_run.Drop(now);   // (a guest: our own run ends; the others play on)
        }
    }
    if (g_run.Owner()) g_run.Tick(now, PartyNow());
    // design 4.4 (P1c): nobody standing (the DBNO machine's run rule) = over. Not proven 3's fallback: a Game Over
    // of the game's own in the waves (the Life step guard not live) is the same.
    {
        const bool all_down = CoopRogue::TakeAllDown();
        const std::uint64_t game_overs = CoopSave::GameOverSaves();
        if (g_run.State() == CoopRogue::RunState::waves) {
            if (all_down) {
                Log("run: nobody standing: over");
                g_run.AllDown(now);
            } else if (game_overs != g_game_overs) {
                Log("run: the game's own Game Over in the waves (no Life step guard?): over");
                g_run.AllDown(now);
            }
        }
        if (g_run.State() != CoopRogue::RunState::waves) g_game_overs = game_overs;
    }
    // design-rogue-hordes P1 (coop_rogue_director.h): the wave is the run's clock (it never waits for kills); the
    // director's kills go into the party's count and pool of experience.
    if (g_run.Owner() && g_run.State() == RS::waves) {
        const auto clock = g_run.Now(now);
        if (const std::uint16_t w = CoopRogueDirector::WaveAt(clock.elapsed_ms); w > clock.wave) g_run.SetWave(w);
        // (merge with build-rogue-levelup-p1: also AddXpLocked(k.xp) here, once per kill: its pool entry under the
        // g_mutex this frame already holds; the public CoopRogueModule::AddXp takes g_mutex itself and would deadlock)
        for (const CoopRogueDirector::Kill& k : CoopRogueDirector::TakeKills()) g_run.AddKill(k.xp);
    }
    const auto r = g_run.Now(now);
    CoopRogue::SetReviveAll(r.state == CoopRogue::RunState::result || r.state == CoopRogue::RunState::leaving);
    if (r.state != g_said_state) {
        Log(std::string("run: ") + CoopRogue::StateName(r.state) + " (wave " + std::to_string(r.wave) + ", " +
            std::to_string(r.elapsed_ms) + " ms)");
        if (r.state == RS::countdown) CoopHook::LocalNotice("Trial of Courage: get ready!");
        // design-rogue-field-arena F1 (4.4 "Time"): the owner (host, or solo) sets dusk once at the countdown in a
        // circle arena; guests follow by the shipped time sync. The clock is the run file's: Back loads the story's.
        if (r.state == RS::countdown && g_run.Owner() && CoopRogueArena::RowOf(r.arena).Circle()) {
            const bool asked = CoopTime::RequestSet(CoopRogueArena::kDuskHour * 3600u);
            Log(std::string("field arena: dusk ") + std::to_string(CoopRogueArena::kDuskHour) + ":00 " +
                (asked ? "asked" : "could not be asked (the clock stays as the file's)"));
        }
        if (r.state == RS::leaving) CoopHook::LocalNotice("Trial of Courage: the run ends: back to your story file.");
        if (r.state == RS::result) Result(r);
        g_said_state = r.state;
        g_said_count = 0;
    }
    if (r.state == RS::countdown) {
        const int n = static_cast<int>((r.state_left_ms + 999) / 1000);   // (5 s: 3, 2, 1 said)
        if (n >= 1 && n <= 3 && n != g_said_count) {
            g_said_count = n;
            CoopHook::LocalNotice(std::to_string(n));
        }
    }
    if (r.state == RS::waves && r.wave != g_said_wave) {
        g_said_wave = r.wave;
        CoopHook::LocalNotice("Wave " + std::to_string(r.wave));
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

// What the objects' side needs of the run (coop_rogue_director.h RunView): published when it changes.
void PublishRun(std::uint64_t now) {
    using RS = CoopRogue::RunState;
    static CoopRogueDirector::RunView said;
    const auto r = g_run.Now(now);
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
        v.share = ShareNow();
    }
    if (v == said) return;
    if (said.waves && !v.waves) CoopRogueDirector::DropKills();   // (a kill after the waves' end counts nothing)
    said = v;
    CoopRogueDirector::Publish(v);
}

}  // namespace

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
        Say("/trial start | /trial end | /trial again | /trial kit | /trial arena [scene] | /trial back | /trial here | "
            "/trial time <h>");
    }
    g_busy.store(g_state.step != Step::idle || !g_run.Idle(), std::memory_order_relaxed);
    return true;
}

void Frame() {
    if (!g_me_set) {   // (once: "this game knows the mode", design 4.2's trial_me; kept and sent at each join)
        std::lock_guard lock(g_mutex);
        SetMe(NowMs(), true);
    }
    if (!g_busy.load(std::memory_order_relaxed)) {   // (nothing under way: the one bool)
        if (!CoopSave::SessionLive()) return;
        const std::uint64_t now = NowMs();
        if (now - g_poll_at < kPollMs) return;   // (a guest: the host's trial_run looked at 4 times a second)
        g_poll_at = now;
        if (!HostRunHeard()) return;
        g_busy.store(true, std::memory_order_relaxed);
    }
    std::lock_guard lock(g_mutex);
    const std::uint64_t now = NowMs();
    SessionFrame(g_state, now);   // P1d: the host's run mirrored, migration, the 10 s rule, a guest's trips
    switch (g_state.step) {
    case Step::idle: break;
    case Step::kit_saving: KitSaving(g_state, now); break;
    case Step::kit_to_title: KitToTitle(g_state, now); break;
    case Step::kit_loading: KitLoading(g_state, now); break;
    case Step::kit_in: KitIn(g_state); break;
    case Step::arena: ArenaStep(g_state, now); break;
    case Step::back_to_title: BackToTitle(g_state, now); break;
    case Step::title_load: TitleLoad(g_state, now); break;
    case Step::again_to_title: AgainToTitle(g_state, now); break;
    }
    RunFrame(g_state, now);   // (idle run: returns at once)
    // design 4.6: every other mode reads the one switch (difficulty, PvP, Race, HV, pause-world, party wait, teleport)
    CoopRogue::SetRunOn(!g_run.Idle(), CoopSave::SessionLive());
    if (g_run.Idle()) CoopRogue::SetReviveAll(false);
    Publish(now);
    PublishRun(now);   // design-rogue-hordes P1: the director's view of the run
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

MenuTrial MenuState() {
    MenuTrial t;
    std::lock_guard lock(g_mutex);
    const std::uint64_t now = NowMs();
    const auto r = g_run.Now(now);
    t.state = static_cast<int>(r.state);
    t.wave = r.wave;
    t.elapsed_ms = r.elapsed_ms;
    t.arena = std::string(CoopRogue::ArenaName(g_run.Idle() ? g_arena : r.arena));
    t.offered = !CoopSave::FolderNow().empty();
    if (g_run.Idle() && (g_problem_at == 0 || now - g_problem_at >= kProblemEveryMs)) {
        g_problem_at = now;
        CoopRogue::StartAsk a = Ask(g_state);
        // (on the title with no file loaded: a file to continue counts, design 4.4 "none to continue")
        g_problem = CoopRogue::StartProblem(a);
    }
    t.problem = g_run.Idle() ? g_problem : std::string();
    if (r.state == CoopRogue::RunState::result) {
        t.result = g_result;
        t.record = g_record;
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
    std::lock_guard lock(g_mutex);
    Log("menu: Start run");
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

}  // namespace CoopRogueModule
