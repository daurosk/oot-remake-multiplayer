// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the module's glue (coop_rogue_module.h; design-rogue-core P0).
#include "coop_rogue_module.h"

#include <algorithm>
#include <atomic>
#include <chrono>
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
#include "coop_hook.h"
#include "coop_objects.h"
#include "coop_pause_tab.h"
#include "coop_local_game.h"
#include "coop_mod_data.h"
#include "coop_race_mode.h"
#include "coop_rogue_director.h"
#include "coop_rogue_kit.h"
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

enum class Step { idle, kit_saving, kit_to_title, kit_loading, kit_in, arena, back_to_title };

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
// (levelup P1) What RunNow hands out: written under g_mutex at the end of each frame step and at each AddXp, read
// under its own lock (the level glue on the game's thread never waits on a trip step).
std::mutex g_view_mutex;
std::optional<RunView> g_view;
std::atomic<bool> g_view_on{false};   // g_view holds a run (mode off: RunNow is one load)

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

void Kit(State& s) {
    if (CoopSave::TrialOn()) return Say("a run file is in already: /trial back first");
    if (CoopSave::SessionLive()) return Say("the kit proof runs solo only (no Host/Join)");
    CoopHook::MapView v;
    if (!InGame(v)) return Say("load your story file first");
    const std::string own = CoopSave::FolderNow();
    if (own.empty()) return Say("this game has no save-folder switch: not on this version");
    if (save::is_trial_dir(own) || save::is_coop_dir(own)) return Say("not from this save folder: " + own);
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
    // (the run's trip: on to the arena, the game's own map change)
    const std::string scene(CoopRogue::ArenaName(g_run.Now(NowMs()).arena));
    if (const std::string why = CoopTestInput::WarpProblem(scene, ""); !why.empty()) return Abort(s, why);
    if (!CoopTeleport::MapChange(scene, "")) return Abort(s, "the map change to the arena cannot be asked");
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

// ---- the run (P1a: solo; design 4.1) ----

void RunHome() {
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

void StartRun(State& s) {
    CoopRogue::StartAsk a;
    a.run = g_run.State();
    a.folder_switch = !CoopSave::FolderNow().empty();
    a.session = CoopSave::SessionLive();
    a.host = a.session;   // (P1a: solo only, refused below; a guest's refusal and a session's run: P1b/P1d)
    a.race = CoopRaceMode::InForce();
    a.split_seat = CoopLocalGame::HasSeats();
    a.file = !CoopSave::PlayedSlotDir().empty();
    // (Heroes vs Villains, a randomizer seed, an event/boss fight: P1b's refusals)
    if (const std::string why = CoopRogue::StartProblem(a); !why.empty()) return Say(why);
    if (a.session) return Say("solo only in this version (no Host/Join).");
    Kit(s);   // the trip to the arena: autosave, title, run file (its own refusals said there)
    if (s.step != Step::kit_saving) return;
    s.run = true;
    const std::uint64_t now = NowMs();
    g_run.Start(now, NewRunId(), NewSeed(), 0, CoopRogue::kFlagSoloPause);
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

int AddXpLocked(std::uint32_t points);   // (below: the party pool, under g_mutex)

// Each frame with a run on (under g_mutex): the owner's timed steps, the lines, the trip home.
void RunFrame(State& s, std::uint64_t now) {
    using RS = CoopRogue::RunState;
    if (g_run.Idle()) return;
    // A hand quit to the title mid-run (no trip of ours): the run ends (design 4.4).
    if (s.step == Step::idle && g_run.State() != RS::leaving && g_run.State() != RS::gather && CoopSave::TrialOn() &&
        CoopSave::TitleUp()) {
        Log("run: the title came up with no trip of ours: the run ends");
        g_run.End(now);
    }
    g_run.Tick(now, CoopRogue::Party{1, g_in_arena ? 1 : 0});
    // design-rogue-hordes P1 (coop_rogue_director.h): the wave is the run's clock (it never waits for kills); the
    // director's kills go into the party's count and pool of experience.
    if (g_run.Owner() && g_run.State() == RS::waves) {
        const auto clock = g_run.Now(now);
        if (const std::uint16_t w = CoopRogueDirector::WaveAt(clock.elapsed_ms); w > clock.wave) g_run.SetWave(w);
        // Each kill: the party's count (AddKill) and its pool entry (design-rogue-levelup 4.0) through AddXpLocked,
        // under the g_mutex this frame already holds (the public CoopRogueModule::AddXp takes g_mutex itself).
        for (const CoopRogueDirector::Kill& k : CoopRogueDirector::TakeKills()) {
            g_run.AddKill(k.xp);
            AddXpLocked(k.xp);
        }
    }
    const auto r = g_run.Now(now);
    if (r.state != g_said_state) {
        Log(std::string("run: ") + CoopRogue::StateName(r.state) + " (wave " + std::to_string(r.wave) + ", " +
            std::to_string(r.elapsed_ms) + " ms)");
        if (r.state == RS::countdown) CoopHook::LocalNotice("Trial of Courage: get ready!");
        if (r.state == RS::leaving) CoopHook::LocalNotice("Trial of Courage: the run ends: back to your story file.");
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
    }
    if (v == said) return;
    if (said.waves && !v.waves) CoopRogueDirector::DropKills();   // (a kill after the waves' end counts nothing)
    said = v;
    CoopRogueDirector::Publish(v);
}

// (under g_mutex) The run's view for RunNow.
void PublishView(std::uint64_t now) {
    std::optional<RunView> v;
    if (!g_run.Idle()) v = RunView{g_run.Now(now), g_run.Owner(), g_in_arena};
    std::lock_guard lock(g_view_mutex);
    g_view = v;
    g_view_on.store(v.has_value(), std::memory_order_release);
}

// (under g_mutex) design-rogue-levelup 4.0: the host's (solo: our) party pool.
int AddXpLocked(std::uint32_t points) {
    const std::uint64_t now = NowMs();
    // (the players in the run: everyone in the session; solo 1. P1a runs solo only.)
    const int party = std::max<int>(1, static_cast<int>(CoopModData::Players().size()));
    const int gained = g_run.AddXp(points, party);
    if (gained > 0) {
        const auto r = g_run.Now(now);
        Log("level " + std::to_string(r.party_level) + " xp " + std::to_string(r.xp) + "/" + std::to_string(r.xp_need) +
            " party " + std::to_string(r.party_size));
    }
    PublishView(now);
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
        Say("/trial start | /trial end | /trial xp <n> | /trial kit | /trial arena [scene] | /trial back | /trial here | "
            "/trial time <h>");
    }
    return true;
}

void Frame() {
    if (!DevOn()) return;
    std::lock_guard lock(g_mutex);
    const std::uint64_t now = NowMs();
    switch (g_state.step) {
    case Step::idle: break;
    case Step::kit_saving: KitSaving(g_state, now); break;
    case Step::kit_to_title: KitToTitle(g_state, now); break;
    case Step::kit_loading: KitLoading(g_state, now); break;
    case Step::kit_in: KitIn(g_state); break;
    case Step::arena: ArenaStep(g_state, now); break;
    case Step::back_to_title: BackToTitle(g_state, now); break;
    }
    RunFrame(g_state, now);   // (idle run: returns at once)
    PublishRun(now);
    PublishView(now);
}

}  // namespace CoopRogueModule
