// coop_mods_runtime.h: the module's one Loader and Host.
#include "coop_mods_runtime.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <chrono>
#include <functional>
#include <cstdlib>
#include <memory>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include <vector>

#include <monocypher.h>

#include "coop/protocol/mod_world.hpp"
#include "coop_exit_thread.h"
#include "coop_hook.h"
#include "coop_mod_plugins.h"
#include "coop_mod_screens.h"
#include "coop_mod_data.h"
#include "coop_mod_share.h"
#include "coop_mods_edits.h"
#include "coop_start_merge.h"
#include "coop_profile_mods.h"
#include "coop_part_fallback.h"
#include "coop_pause.h"
#include "coop_pause_tab.h"
#include "coop_enemy_forms.h"
#include "coop_forms_switch.h"
#include "coop_rando.h"
#include "coop_rando_modes.h"
#include "coop_rando_tool.h"
#include "coop_shop_sale.h"
#include "coop_story.h"
#include "coop_runtime.h"
#include "coop_save.h"
#include "coop_title.h"
#include "coop_match_host.h"
#include "coop_ui_restart.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <limits>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace CoopModsRuntime {

CoopModScreens::Sound ScreenSound(const HosCoopApi* api, void* ctx, std::uint64_t screen, const char* name) {
    if (screen == 0) return CoopModScreens::Sound::kNoUser;   // (no screen: no sound user to ask; row 777 said "no call")
    if (api == nullptr || api->call == nullptr || ctx == nullptr ||
        api->size < offsetof(HosCoopApi, scratch) + sizeof(api->scratch) || api->scratch == nullptr) {
        return CoopModScreens::Sound::kNoCall;
    }
    const CoopModScreens::Reader read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    const CoopModScreens::ScratchCall call = [api, ctx](std::uint64_t offset, std::uint64_t x0,
                                                        const std::vector<std::uint8_t>& block, std::uint64_t x1_at,
                                                        std::optional<std::uint64_t> x2_at) -> std::optional<std::uint64_t> {
        const std::uint64_t at = api->scratch(ctx, block.data(), block.size());
        if (at == 0) return std::nullopt;
        HosCoopCall k{};
        k.function = CoopRuntime::MainBase() + offset;
        k.x[0] = x0, k.x[1] = at + x1_at, k.x[2] = x2_at ? at + *x2_at : 0;
        std::uint64_t r = 0;
        if (api->call(ctx, &k, &r) == 0) return std::nullopt;
        return r;
    };
    return CoopModScreens::PlaySound(read, call, CoopRuntime::MainBase(), screen, name);
}

namespace {

std::unique_ptr<CoopMods::Loader> g_loader;
std::unique_ptr<CoopModPlugins::Host> g_host;
std::unique_ptr<CoopRando::Rando> g_rando;  // the built-in randomizer (coop_rando.h)
std::unique_ptr<CoopRandoTool::Tool> g_rando_tool;  // OOTRR asked about its settings (coop_rando_tool.h)
std::atomic<bool> g_pending{false};  // the code mods start at the next frame
std::atomic<bool> g_running{false};
// Frame's own steps (the loader's waiting switches, MatchTick) run from Start's end, code mods or not. Under g_running
// they never ran for a player with no code mod: nobody's mods were matched and nothing said so.
std::atomic<bool> g_ticks{false};
std::atomic<std::uint64_t> g_hooks{0};
// Co-op's list of our mods (coop_mod_share.h): made by g_hasher, read by the present thread.
std::mutex g_mine_mutex;
std::optional<coop::protocol::ModList> g_mine;   // (the mods with zero hashes until g_hashed)
bool g_hashed = false;                           // (g_mine_mutex)
coop::protocol::ModList g_looks;   // the looks-only mods that are on (g_mine_mutex; zero hashes until read, after g_mine's)
CoopExitThread::Thread g_hasher;   // (crash-age-0130: coop_exit_thread.h)
std::atomic<bool> g_stop_hashing{false};
// (mod API v2) The module's table and co-op's own busy answer (SetGame).
const HosCoopApi* g_api = nullptr;
std::function<const char*()> g_coop_busy;
std::atomic<std::uint64_t> g_pad{0};   // (mod API v2) player 1's buttons before the holds (NotePad)

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool ReadGame(std::uint64_t a, void* out, std::size_t n) {
    return CoopRuntime::Read(a, out, n);
}

// (mod API v2) choose_focused: Button::Decide on the screen's focused button, on the screen's own update (ctx), as
// patch 0028 chooses. Not while co-op is busy at the title (a mod's Continue would load a save under the host's).
bool ChooseFocused(void* ctx, std::uint64_t screen) {
    if (const char* why = g_coop_busy ? g_coop_busy() : nullptr; why != nullptr) {
        static std::atomic<const char*> said{nullptr};
        if (said.exchange(why) != why) {
            CoopRuntime::Log(std::string("coop: mods: a mod's button choice is refused while co-op is busy: ") + why);
        }
        return false;
    }
    // Why a choice did not happen, once per reason (a mod tries again at the next update).
    static std::atomic<int> said{-1};
    const auto no = [](int why, const char* line) {
        if (said.exchange(why) != why) {
            CoopRuntime::Log(std::string("coop: mods: a mod's button choice did not happen: ") + line);
        }
        return false;
    };
    if (g_api == nullptr || g_api->call == nullptr || ctx == nullptr) {
        return no(0, "this run has no game calls on the screens' update");
    }
    const std::uint64_t button = CoopModScreens::FocusedButton(ReadGame, screen);
    if (button == 0) {
        return no(1, "no focused button now");
    }
    HosCoopCall k{};
    k.function = CoopRuntime::MainBase() + CoopModScreens::kButtonDecide;
    k.x[0] = button;
    k.x[1] = 0;
    std::uint64_t x0 = 0;
    if (g_api->call(ctx, &k, &x0) == 0) {
        return no(2, "the game's Button::Decide could not be called");
    }
    if ((x0 & 1) == 0) {
        // (Button::Decide says no when the button's flags (+0x40) lack 0x14, as on the title while it fades in, or when
        // another button of its control is being chosen. Seen in a game: the title's Continue has 0x3b while it opens
        // and 0x3f once it takes input.)
        return !CoopModScreens::Choosable(ReadGame, button)
                   ? no(3, "the button cannot be chosen yet (its screen is still opening): asked again at a later update")
                   : no(4, "another button of its screen is being chosen: asked again at a later update");
    }
    said = -1;
    return true;
}

// (mod API v2) play_sound: the screen's own menu sound by name, on its update (ScreenSound). False when the screen has no
// sound user, its user does not know the name, or a call could not be made (row 424: the screen sound call itself
// returns nothing to test).
bool PlaySound(void* ctx, std::uint64_t screen, const std::string& name) {
    return CoopModsRuntime::ScreenSound(g_api, ctx, screen, name.c_str()) == CoopModScreens::Sound::kStarted;
}

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? v : "";
}

// Longshot v4: the profile the builder started the game with (LONGSHOT_PROFILE); empty on v3.
std::filesystem::path Profile() {
    const std::string env = Env(CoopProfileMods::kProfileEnv);
    return env.empty() ? std::filesystem::path() : CoopMods::FromUtf8(env);
}

// As Hookshot's host/mods.c finds it; on Longshot v4 the profile's mods/ folder (design-longshot4-p4 2.9).
std::filesystem::path ModsRoot() { return CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()); }

unsigned long ThisProcess() {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return static_cast<unsigned long>(getpid());
#endif
}

// Whether another game with that id still runs (its coop-mods.starting is then not a crash).
bool ProcessRuns(unsigned long pid) {
#ifdef _WIN32
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (p == nullptr) {
        return false;
    }
    const bool runs = WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
    CloseHandle(p);
    return runs;
#else
    if (pid == 0 || pid > static_cast<unsigned long>(std::numeric_limits<pid_t>::max())) {
        return false;
    }
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;  // EPERM: it runs, as another user
#endif
}

// OOTRR is stopped when the game closes, or after this long (it takes about a minute).
std::atomic<bool> g_stop_ootrr{false};

// The draw table a mod gets: the parts of Hookshot's it may use.
struct DrawUser {
    const HosCoopDraw* d;
};
void DrawRect(void* user, float x0, float y0, float x1, float y1, std::uint32_t rgba, float rounding) {
    const HosCoopDraw* d = static_cast<DrawUser*>(user)->d;
    if (d->rect) d->rect(d->user, x0, y0, x1, y1, rgba, rounding);
}
void DrawText(void* user, float x, float y, float px, std::uint32_t rgba, const char* utf8) {
    const HosCoopDraw* d = static_cast<DrawUser*>(user)->d;
    if (d->text && utf8 != nullptr) d->text(d->user, x, y, px, rgba, utf8);
}
float DrawTextWidth(void* user, float px, const char* utf8) {
    const HosCoopDraw* d = static_cast<DrawUser*>(user)->d;
    return d->text_width && utf8 != nullptr ? d->text_width(d->user, px, utf8) : 0.0f;
}

// Match host (coop_match_host.h, design-mods-match-host-0144): the calc thread's state; the lines go out with the notes.
CoopMatchHost::Matcher g_matcher;
std::mutex g_match_mutex;
std::vector<std::string> g_match_lines;   // (g_match_mutex)
std::uint64_t g_match_next_ms = 0;        // the next look (every 250 ms)
std::uint64_t g_match_option_ms = 0;      // coop-options.ini read again after this
bool g_match_option = true;
std::uint64_t g_match_restart_ms = 0;     // the restart after a match (once rejoin_once is written); 0: none
std::atomic<bool> g_match_holds_load{false};   // MatchHoldsLoad
CoopMatchHost::TitleNote g_match_note;    // the title's line (the calc thread) ...
MatchTitle g_match_title;                 // ... as it is now (g_match_mutex)
bool g_match_act_refused = false;         // the match under way began with a public game's refusal
bool g_match_auto_rejoin = false;         // Auto-rejoin, read with g_match_option
bool g_match_record_read = false;         // coop-match-host.txt looked at in this run (BootRestore was before it)
std::optional<CoopMatchHost::Record> g_match_record;   // ... as it is now
CoopMatchHost::Leftover g_match_leftover;

std::uint64_t MatchNowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void MatchLine(std::string line) {
    CoopRuntime::Log("coop: mods: match host: " + line);
    const std::lock_guard lock(g_match_mutex);
    if (g_match_lines.size() < 32) g_match_lines.push_back(std::move(line));
}

// How the match under way ended, for the title's line (it is at the title that a match is made).
void MatchOutcome(const char* line) {
    using For = CoopMatchHost::TitleNote::For;
    g_match_note.StopCount();
    g_match_note.Outcome(line, g_match_act_refused ? For::refused : For::guest, MatchNowMs(), true);
}

std::filesystem::path MatchFile() {
    return CoopStartMerge::SavedHome(CoopProfileMods::ProfileFromEnv()) / CoopMatchHost::kFile;
}

std::optional<CoopMatchHost::Record> ReadMatchRecord() {
    std::ifstream in(MatchFile(), std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return CoopMatchHost::Parse(s.str());
}

// The record as it is now: kept, and the rows of the mods it switched off say so.
void SetMatchRecord(std::optional<CoopMatchHost::Record> record) {
    g_match_record = std::move(record);
    std::vector<std::string> off;
    if (g_match_record) {
        for (const CoopProfileMods::Switch& s : g_match_record->own) {
            if (s.on) off.push_back(s.id);
        }
    }
    g_loader->SetMatchedOff(g_match_record ? g_match_record->host : std::string(), std::move(off));
}

// This run is in somebody's game with the match's set on: an Auto-rejoin start may keep it (Record::joined).
void MatchJoined() {
    if (!g_match_record || g_match_record->joined) return;
    g_match_record->joined = true;
    if (!CoopMatchHost::WriteRecord(MatchFile(), *g_match_record)) {
        CoopRuntime::Log("coop: mods: match host: joined, not written: the next start puts your own mods back");
    }
}

// In a played file (not the title, whose own scene has a Link), with a session or none (a start that hosts and joins
// nothing: CurrentMapView then reads our own Link; PlayerList has no row at all).
bool MatchInFile() {
    CoopHook::MapView view;
    return !CoopSave::OnTitle() && CoopHook::CurrentMapView(view) && !view.scene.empty();
}

// The mods this game has that are matched to the host's (CoopMods::Loader::MatchRows), on (wanted) or off, by MOD_LIST
// id; with their row names.
std::vector<coop::protocol::InstalledMod> MatchInstalled(const coop::protocol::ModList& host,
                                                         std::vector<std::pair<std::string, std::string>>* names) {
    const auto host_lists = [&](const std::string& id) {
        return std::any_of(host.mods.begin(), host.mods.end(), [&](const auto& e) { return e.id == id; });
    };
    std::vector<coop::protocol::InstalledMod> out;
    for (CoopMods::MatchRow& m : g_loader->MatchRows(host_lists)) {
        out.push_back({m.id, m.version.substr(0, coop::protocol::kMaxModVersionChars), m.on});
        if (names != nullptr) names->emplace_back(std::move(m.id), std::move(m.name));
    }
    return out;
}

// The match itself: the player's own values recorded first (the first of an id kept), then each switch asked (the
// window now, else the next boot), then rejoin_once, then the restart (MatchTick, once the mark is written).
// `rejoin`: false after a public game refused the mods: the player joins again by hand, as the notice says (a switch
// that did not take would else go refused, restart, join, refused without end).
void MatchAct(const coop::protocol::MatchPlan& plan, const std::vector<std::pair<std::string, std::string>>& names,
              const std::string& host, bool rejoin) {
    const auto name_of = [&](const std::string& id) -> std::string {
        for (const auto& [i, n] : names) {
            if (i == id) return n;
        }
        return {};
    };
    std::vector<std::pair<std::string, bool>> asks;
    for (const auto& [i, n] : names) {   // (every folder with the id: two copies of a mod are two rows)
        if (std::find(plan.off.begin(), plan.off.end(), i) != plan.off.end()) asks.emplace_back(n, false);
    }
    for (const std::string& id : plan.on) asks.emplace_back(name_of(id), true);
    std::vector<CoopProfileMods::Switch> before;
    for (const auto& [name, on] : asks) {
        if (name.empty()) continue;
        if (std::optional<CoopProfileMods::Switch> s = g_loader->SwitchOf(name)) before.push_back(std::move(*s));
    }
    const std::filesystem::path file = MatchFile();
    CoopMatchHost::Record record;
    if (std::optional<CoopMatchHost::Record> had = ReadMatchRecord()) record = std::move(*had);
    CoopMatchHost::Remember(record, host, before);
    record.asked = CoopMatchHost::SwitchKey(plan);
    record.keep_next_start = true;   // (the restart's start keeps the match, also when the player joins by hand)
    if (!CoopMatchHost::WriteRecord(file, record)) {
        MatchLine(CoopMatchHost::kNotSaved);
        MatchOutcome(CoopMatchHost::kNotSaved);
        return;
    }
    SetMatchRecord(record);
    int asked = 0;
    for (const auto& [name, on] : asks) {
        std::string problem;
        if (name.empty() || !g_loader->AskOn(name, on, &problem)) {
            CoopRuntime::Log("coop: mods: match host: " + name + (on ? " on" : " off") + " not asked: " + problem);
            continue;
        }
        ++asked;
    }
    CoopRuntime::Log("coop: mods: match host: " + std::to_string(asked) + " of " + std::to_string(asks.size()) +
                     " switches asked; your own values kept in " + CoopMods::ToUtf8(file));
    if (asked == 0) {   // (a restart would change nothing, and the next join would ask for it again, without end)
        MatchLine(CoopMatchHost::kNotTaken);
        MatchOutcome(CoopMatchHost::kNotTaken);
        return;
    }
    CoopPause::RejoinForMods(rejoin);
    g_match_restart_ms = MatchNowMs() + CoopMatchHost::kRestartMs;
}

void MatchTick() {
    if (!g_loader) return;
    const std::uint64_t now = MatchNowMs();
    if (!g_loader->V4()) {   // (v3: no boot switches; the Mods tab says what differs)
        static bool said = false;
        if (said || now < g_match_next_ms) return;
        g_match_next_ms = now + 1000;
        const CoopModShare::View v = CoopModShare::Now();
        said = v.connected && !v.hosting;
        if (said) CoopRuntime::Log("coop: mods: match host: not matched: this game has no switches co-op can ask for");
        return;
    }
    if (g_match_restart_ms != 0 && now >= g_match_restart_ms) {
        g_match_restart_ms = 0;
        const bool kit = CoopUiRestart::Kit();
        if (!kit || !CoopUiRestart::Restart([](const char* line) { CoopRuntime::Log(line); })) {
            MatchLine(CoopMatchHost::kRestartByHand);
            MatchOutcome(CoopMatchHost::kRestartByHand);
            g_match_next_ms = 0;   // (on the title's line at once; the hold ends once it could be read)
        } else {
            g_match_next_ms = now + 30000;   // (the game closes: the hold stays, or the save would load meanwhile)
            CoopMatchHost::TitleNote::Look note = g_match_note.Tick(now, false, false);   // ("restarts now")
            const std::lock_guard lock(g_match_mutex);
            g_match_title = {std::move(note.line), note.now};
        }
        return;
    }
    if (now < g_match_next_ms) return;
    // (in play a second: nothing there waits for it. The title's own load comes 1.5 s after its menu at the soonest)
    const bool at_title = CoopTitle::Up();
    g_match_next_ms = now + (at_title ? 250 : 1000);
    if (!g_match_record_read) {
        g_match_record_read = true;
        SetMatchRecord(ReadMatchRecord());
    }
    // A public game's server closed this game for its mods: its host's list, to match at the title all the same.
    // (Taken before Now: one that comes in between is taken next time, never dropped as an earlier session's.)
    static std::optional<CoopModShare::ModsRefusal> refused;
    if (std::optional<CoopModShare::ModsRefusal> r = CoopModShare::TakeModsRefusal()) refused = std::move(*r);
    CoopModShare::View v = CoopModShare::Now();
    CoopMatchHost::Facts f;
    f.guest = v.connected && !v.hosting;
    if (f.guest) MatchJoined();
    if (v.connected) refused.reset();   // (a new session: its own host decides)
    if (!f.guest && refused) {
        f.guest = f.refused = true;
        v.host_list = refused->host;
        v.host_name = refused->host_name;
    }
    std::optional<coop::protocol::ModList> mine;
    bool hashed = false;
    {
        const std::lock_guard lock(g_mine_mutex);
        mine = g_mine;
        hashed = g_hashed;
        if (mine && v.host_list) mine = CoopModShare::WithLooks(std::move(*mine), g_looks, *v.host_list);
    }
    f.lists_known = v.host_list.has_value() && hashed;
    f.at_title = at_title;
    if ((f.guest || g_match_record) && now >= g_match_option_ms) {   // (solo with no match made: no file read)
        const std::string options = CoopTitle::ReadKitOptions();
        g_match_option = CoopMatchHost::OnIn(options);
        g_match_auto_rejoin = CoopMatchHost::AutoRejoinIn(options);
        g_match_option_ms = now + 2000;
    }
    f.option_on = g_match_option;
    f.now_ms = now;
    coop::protocol::MatchPlan plan;
    std::vector<std::pair<std::string, std::string>> names;
    if (f.guest && f.lists_known) {
        plan = coop::protocol::match_plan(*v.host_list, MatchInstalled(*v.host_list, &names), mine ? &*mine : nullptr);
    }
    if (g_match_record && f.guest && f.lists_known) {
        if (!plan.switches()) g_match_record->asked.clear();   // (they took: a later match is a new one)
        f.asked_before = plan.switches() && g_match_record->asked == CoopMatchHost::SwitchKey(plan);
    }
    f.host = v.host_name;
    f.differences = v.differences.size();
    std::vector<std::string> on_names;
    if (plan.switches()) {   // (what the notice names and warns of)
        const auto in = [](const std::vector<std::string>& ids, const std::string& id) {
            return std::find(ids.begin(), ids.end(), id) != ids.end();
        };
        for (const CoopMods::Mod& m : g_loader->Mods()) {
            const bool off = in(plan.off, m.manifest.id);
            const bool on = in(plan.on, m.manifest.id);
            if (off) f.off_names.push_back(m.manifest.name);
            if (on) on_names.push_back(m.manifest.name);
            f.builds = f.builds || (!m.exefs_patches.empty() && (off || on));
        }
    }
    if (g_match_record) {
        CoopMatchHost::LeftFacts left;
        left.record = &*g_match_record;
        left.still_off = g_loader->AnyMatchedOff();
        left.connected = v.connected;
        left.hosting = v.hosting;
        left.in_file = !v.connected && MatchInFile();
        left.auto_rejoin = g_match_auto_rejoin;
        left.now_ms = now;
        if (std::string line = g_match_leftover.Tick(left); !line.empty()) {
            // (LocalNotice, not MatchLine: those lines wait for a session's frame, and alone there may be none)
            CoopRuntime::Log("coop: mods: match host: " + line);
            CoopHook::LocalNotice(std::move(line));
            if (at_title && v.hosting) {
                g_match_note.Outcome(CoopMatchHost::kTitleLeft, CoopMatchHost::TitleNote::For::host, now, false);
            }
        }
    }
    CoopMatchHost::Out out = g_matcher.Tick(f, plan);
    for (std::string& l : out.lines) MatchLine(std::move(l));
    if (!out.why_not.empty()) CoopRuntime::Log("coop: mods: match host: not matched: " + out.why_not);
    // (a restart on its way keeps its countdown on the title's line, whatever the plan is by then)
    if (g_match_restart_ms == 0) {
        using For = CoopMatchHost::TitleNote::For;
        if (out.outcome) g_match_note.Outcome(*out.outcome, f.refused ? For::refused : For::guest, now, at_title);
        if (out.restart_at_ms != 0) {
            g_match_act_refused = f.refused;
            g_match_note.Count({f.off_names, on_names, f.refused, f.builds}, out.restart_at_ms);
        } else {
            g_match_note.StopCount();
        }
    }
    if (out.act) {
        MatchAct(plan, names, v.host_name, !f.refused);
        refused.reset();
    }
    CoopMatchHost::TitleNote::Look note = g_match_note.Tick(now, v.connected && !v.hosting, v.connected && v.hosting);
    g_match_holds_load = out.holds_load || g_match_restart_ms != 0 || note.holds;
    const std::lock_guard lock(g_match_mutex);
    g_match_title = {std::move(note.line), note.now};
}

// The mods on in this run (their game files indexed, or their code to be loaded): `shared`, those every player needs
// alike, and `looks`, those that are the player's own by their files alone (one whose mod.json says "own" is in neither).
struct ModsOn {
    std::vector<CoopMods::Mod> shared;
    std::vector<CoopMods::Mod> looks;
};
ModsOn SharedMods() {
    ModsOn out;
    const std::vector<CoopMods::Mod> mods = g_loader->Mods();
    for (const CoopMods::Row& row : g_loader->Rows()) {
        if (!(row.on_now || (row.has_code && row.on))) {
            continue;
        }
        for (const CoopMods::Mod& m : mods) {
            if (m.name != row.name || m.internal) {
                continue;
            }
            if (CoopMods::Counts(m) == CoopMods::Share::Everyone) {
                out.shared.push_back(m);
            } else if (!m.manifest.share_said) {
                out.looks.push_back(m);
            }
        }
    }
    return out;
}

// One hash for a mod's game files and its code.
coop::protocol::ModHash Combined(const CoopMods::Hashes& h) {
    coop::protocol::ModHash out{};
    if (h.code == CoopMods::kNoHash || h.game_files == CoopMods::kNoHash) {
        const CoopMods::Hash& one = h.code == CoopMods::kNoHash ? h.game_files : h.code;
        std::copy(one.begin(), one.end(), out.begin());
        return out;
    }
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, out.size());
    crypto_blake2b_update(&ctx, h.game_files.data(), h.game_files.size());
    crypto_blake2b_update(&ctx, h.code.data(), h.code.size());
    crypto_blake2b_final(&ctx, out.data());
    return out;
}

// A mod's entry in this game's list (the hash: zero until it is known).
coop::protocol::ModEntry Entry(const CoopMods::Mod& m, const coop::protocol::ModHash& hash) {
    return {m.manifest.id, m.manifest.version.substr(0, coop::protocol::kMaxModVersionChars), hash};
}

// The mods' entries with their hashes; nothing when the game ends meanwhile.
std::optional<coop::protocol::ModList> HashList(const std::vector<CoopMods::Mod>& mods) {
    coop::protocol::ModList list;
    const std::function<bool()> stop = [] { return g_stop_hashing.load(); };
    for (const CoopMods::Mod& m : mods) {
        if (list.mods.size() == coop::protocol::kMaxModEntries) {
            CoopRuntime::Log("coop: mods: more than " + std::to_string(coop::protocol::kMaxModEntries) +
                             " shared mods: the rest are not compared with the other players'");
            break;
        }
        // Only what decides the mod's world, alike on every PC with the same kit (row 274: CoopRando::ShareStandIn).
        const CoopMods::StandIn stand_in = [&m](const std::filesystem::path& file, const std::string& key) {
            return CoopRando::ShareStandIn(m.folder, file, key);
        };
        const auto h = CoopMods::HashMod(m, &stop, &stand_in);
        if (!h) {
            return std::nullopt;  // stopped
        }
        coop::protocol::ModHash hash = Combined(*h);
        if (hash != coop::protocol::ModHash{}) coop::protocol::mark_hash_way(hash, CoopRando::ShareHashWay(m.folder));
        list.mods.push_back(Entry(m, hash));
    }
    return list;
}

void Hash(ModsOn mods) {
    std::optional<coop::protocol::ModList> list = HashList(mods.shared);
    if (!list) return;
    CoopRuntime::Log("coop: mods: " + std::to_string(list->mods.size()) + " shared mods ready for co-op");
    {
        const std::lock_guard lock(g_mine_mutex);
        g_mine = std::move(*list);
        g_hashed = true;
    }
    // The looks-only mods after them, so nobody waits for these to join: only a host before 0.15.2 lists them.
    list = HashList(mods.looks);
    if (!list) return;
    const std::lock_guard lock(g_mine_mutex);
    g_looks = std::move(*list);
}

// Each mod's place in co-op, once per start (a player's log then says why a mod was matched).
void LogCounts() {
    for (const CoopMods::Mod& m : g_loader->Mods()) {
        if (!m.internal) CoopRuntime::Log("coop: mods: " + m.name + ": " + CoopMods::CountsLine(m));
    }
}

void StartSharing() {
    CoopModShare::Provider p;
    p.mine = []() -> std::optional<coop::protocol::ModList> {
        const std::lock_guard lock(g_mine_mutex);
        return g_mine;
    };
    p.look = []() -> std::optional<coop::protocol::ModList> {
        const std::lock_guard lock(g_mine_mutex);
        return g_looks;
    };
    p.hashed = [] {
        const std::lock_guard lock(g_mine_mutex);
        return g_hashed;
    };
    p.shared = [] {
        std::vector<coop::protocol::ModSetting> out;
        for (CoopMods::SharedValue& v : g_loader->SharedValues()) {
            if (v.value.size() > coop::protocol::kMaxModSettingValueChars) {
                continue;  // too long to send: each player keeps its own (docs/mods.md)
            }
            out.push_back({std::move(v.id), std::move(v.key), std::move(v.value)});
        }
        // The seed folder put in by hand that this run plays (coop_rando.h kHandSeedKey): a guest with the same files
        // keeps it on. Last, so a full list drops it first (kMaxModSettingEntries).
        if (g_rando) {
            if (std::optional<std::string> hand = g_rando->HandValue()) {
                out.push_back({CoopRando::kId, CoopRando::kHandSeedKey, std::move(*hand)});
            }
        }
        return out;
    };
    p.host_values = [](std::optional<std::vector<coop::protocol::ModSetting>> values) {
        if (!values) {
            g_loader->SetHostValues(std::nullopt);
            if (g_rando) g_rando->Recheck();  // a host without the randomizer changes no value of ours
            return;
        }
        std::vector<CoopMods::SharedValue> in;
        for (auto& v : *values) {
            in.push_back({std::move(v.mod_id), std::move(v.key), std::move(v.value)});
        }
        g_loader->SetHostValues(std::move(in));
        if (g_rando) g_rando->Recheck();
    };
    p.notes = [] {
        std::vector<std::string> out = g_rando ? g_rando->TakeLines() : std::vector<std::string>{};
        const std::lock_guard lock(g_match_mutex);
        for (std::string& l : g_match_lines) out.push_back(std::move(l));
        g_match_lines.clear();
        return out;
    };
    // The mods (and the seed played) are known now, their hashes in a while: the others are told at once which seed
    // this game plays, so nobody on another one is let into its world meanwhile (row 281).
    LogCounts();
    ModsOn mods = SharedMods();
    const auto early = [](const std::vector<CoopMods::Mod>& of) {
        coop::protocol::ModList list;
        for (const CoopMods::Mod& m : of) {
            if (list.mods.size() == coop::protocol::kMaxModEntries) break;
            list.mods.push_back(Entry(m, {}));
        }
        return list;
    };
    {
        const std::lock_guard lock(g_mine_mutex);
        g_mine = early(mods.shared);
        g_looks = early(mods.looks);
    }
    CoopModShare::SetProvider(std::move(p));
    g_hasher = std::thread(Hash, std::move(mods));
}

}  // namespace

void Start() {
    if (g_loader) {
        return;
    }
    CoopMods::Loader::Hooks hooks{[](const std::string& l) { CoopRuntime::Log("coop: mods: " + l); }, ThisProcess(),
                                  ProcessRuns, [] { return CoopPause::ExefsList(); }};
    CoopMods::Loader::Profile v4{Profile(), nullptr, nullptr};
    if (!v4.profile.empty()) {
        // (v4: profile.json is the list, edits go through the Squadala window; no "as built" exe list: a code mod's
        // switch needs no build there, v4 builds on its restart, design 2.9 F5)
        v4.edits = &CoopModsEdits::Global();
        v4.boot_list = [] { return CoopProfileMods::Boot(); };
        hooks.exefs_list = nullptr;
    }
    g_loader = std::make_unique<CoopMods::Loader>(ModsRoot(), std::move(hooks), std::move(v4));
    g_loader->Start();
    if (g_loader->V4()) {
        // Original game's way back (coop_start_merge.h): the saved mods the boot edit could not switch on itself go
        // through the Squadala window once it can edit; their saved list goes once it answered ok.
        CoopStartMerge::Boot boot;
        std::filesystem::path saved;
        if (CoopStartMerge::TakePending(&boot, &saved)) {
            if (!boot.left_out.empty()) {
                std::string names;
                for (const auto& id : boot.left_out) names += (names.empty() ? "" : ", ") + id;
                g_loader->AddPageLine("Left as they were: " + names + " (required / no longer installed)");
            }
            std::vector<std::pair<std::string, bool>> ids;
            for (const auto& id : boot.when_window) ids.emplace_back(id, true);
            const bool remove = boot.remove_saved_on_ok;
            g_loader->SetWhenWindowIds(std::move(ids), [remove, saved](bool ok) {
                if (!ok) {
                    CoopRuntime::Log("coop: original game off: the window did not switch every saved mod on; the next "
                                     "start tries again");
                    return;
                }
                std::error_code ec;
                if (remove) std::filesystem::remove(saved, ec);
                CoopRuntime::Log("coop: original game off: the saved mods are on (Restart needed for those with code)");
            });
        }
    }
    if constexpr (CoopEnemyForms::kBuilt) {
        // forms-default-off-0140: the Enemy forms row (off by default; in co-op the host's), before the list for
        // co-op is made (its shared value goes with the randomizer's).
        CoopFormsSwitch::Start(*g_loader, [](const std::string& l) { CoopRuntime::Log("coop: mods: " + l); });
    }
    CoopRando::Rando::Hooks rando;
    rando.log = [](const std::string& l) { CoopRuntime::Log("coop: mods: " + l); };
    rando.game_dir = CoopRuntime::GameDir();
    // Longshot 4: Squadala home, two folders above the module home (<version>\squadala; design-v4-kit-mods P2). v3 (the
    // module home is the game folder itself): none.
    if (!Profile().empty()) {
        // (api.game_dir is the module home <version>/squadala itself since patch-v4 0027: Home() of it is itself)
        rando.squadala_home = CoopStartMerge::SquadalaHome(rando.game_dir);
        // Longshot 4: the player's game (profile.json "game", the .nup) is what ootrr build reads (design-v4-kit-mods-p2b);
        // there is no romfs folder. v3: none.
        rando.game_file = CoopProfileMods::GameFile(Profile());
    }
    rando.run = [](const std::filesystem::path& program, const std::vector<std::string>& args,
                   const std::filesystem::path& log) {
        return CoopRando::RunProgram(program, args, log, CoopRando::kRunLimit, &g_stop_ootrr);
    };
    // Each preset tried once per OOTRR (#16) is one short `generate`: 90 s at most (a stop is not cached).
    rando.probe_run = [](const std::filesystem::path& program, const std::vector<std::string>& args,
                         const std::filesystem::path& log) {
        return CoopRando::RunProgram(program, args, log, CoopRando::kProbeLimit, &g_stop_ootrr);
    };
    // (chat goes to every player: the host's chat shows this guest's name with the line)
    rando.tell_others = [](const std::string& line) { return CoopHook::SendChat(line); };
    rando.in_coop = [] { return CoopModShare::Now().connected; };
    // (row 281: back in the host's game after it)
    rando.restart_for_host = [](bool due) { CoopPause::RejoinAfterRestart(due); };
    // (row 288: whose Characters tab the game's code makes, for the layouts it needs)
    rando.characters_code = [] {
        const std::string& list = CoopPause::ExefsList();
        return CoopPauseTab::SnailCodeBuiltIn(list)     ? CoopRando::CharactersCode::character_select
               : CoopPauseTab::CharselCodeBuiltIn(list) ? CoopRando::CharactersCode::pack
                                                        : CoopRando::CharactersCode::none;
    };
    rando.entropy = [] {
        return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) * 31 +
               ThisProcess();
    };
    {
        // design-rando-settings-menu-0143 phase 1: the installed OOTRR's settings schema, read once (off the game's
        // thread; kept per OOTRR beside presets-ok.txt), and the settings string's words for its row.
        CoopRandoTool::Tool::Hooks tool;
        tool.log = rando.log;
        tool.run = [](const std::filesystem::path& program, const std::vector<std::string>& args,
                      const std::filesystem::path& out, const std::filesystem::path& in,
                      const std::vector<std::string>& env, std::chrono::milliseconds limit,
                      const std::atomic<bool>* stop) {
            return CoopRando::RunProgram(program, args, out, limit, stop, in, env);
        };
        tool.ootrr = [game_dir = rando.game_dir, home = rando.squadala_home]() -> std::optional<std::filesystem::path> {
            std::string setting;
            for (const CoopMods::SettingRow& s : g_loader->Settings(CoopRando::kFolder)) {
                if (s.setting.key == "ootrr") setting = s.value;
            }
            return CoopRando::FindOotrr(setting, game_dir, g_loader->Root(), home);
        };
        tool.control = g_loader->Root() / CoopRando::kFolder;
        tool.entropy = rando.entropy;
        g_rando_tool = std::make_unique<CoopRandoTool::Tool>(std::move(tool));
    }
    g_rando = std::make_unique<CoopRando::Rando>(*g_loader, std::move(rando));
    g_rando->Start();  // before the list for co-op is made: it may switch seeds
    g_rando_tool->LoadSchema();  // (its log line: "randomizer: OOTRR v0.9.1 has 144 settings on 13 pages, 6 presets")
    CoopShopSale::SetPlaysSeed(g_rando->PlaysSeed());  // fix-rando-once-gifts-0152: kSeedGifts, SeedQuests
    CoopShopSale::SetSeedHasShops(g_rando->SeedHasShops());  // docs/items.md "One-time sales": read at Host/Join
    CoopShopSale::SetSeedTradeShuffle(g_rando->SeedShufflesTrade());  // OOTRR >= 0.9.0: the trade step is OOTRR's own
    // The randomizer's Triforce Hunt (coop_rando_modes.h); a seed whose file is not read may have it.
    CoopRandoModes::SetHunt(g_rando->PlaysSeed() ? CoopRandoModes::HuntOf(g_rando->PlayedSettings())
                                                 : CoopRandoModes::Hunt{});
    {
        // Row 331 (docs/items.md, "Randomizer tokens"): a seed that places a token off a Skulltula (or one whose
        // placements are not read: a hand-put folder) lets another one-time pickup pay for a token gain first.
        const bool tokens = g_rando->PlaysSeed() && (!g_rando->SeedRead() || g_rando->SeedTokensElsewhere());
        CoopShopSale::SetSeedTokensElsewhere(tokens);
        if (tokens) {
            CoopRuntime::Log("coop: randomizer: the seed places Gold Skulltula tokens off the Skulltulas: a token "
                             "from a chest, pot or reward counts as that pickup's");
        }
    }
    {
        // Row 237 (coop_story.h GiftShuffled): a story gift whose spot this run's seed gives another item is neither
        // held nor mended; a seed whose placements are not read (a hand-put folder) counts as shuffled everywhere.
        const auto gifts = CoopStory::Gifts();
        for (std::size_t i = 0; i < gifts.size() && i < CoopStory::kGiftsMax; ++i) {
            const bool shuffled = g_rando->PlaysSeed() &&
                                  (!g_rando->SeedRead() ||
                                   !CoopStory::GiftKeepsVanilla(g_rando->PlacementAt(gifts[i].location)));
            CoopStory::SetGiftShuffled(i, shuffled);
            if (shuffled) {
                CoopRuntime::Log(std::string("coop: randomizer: ") + gifts[i].where +
                                 " gives the seed's item: shared as the scene that gave it, never held or mended");
            }
        }
    }
    StartSharing();
    g_ticks = true;   // (before the returns below: they are about code mods only)
    if (Env("HOS_COOP_MODS_CODE") == "0") {
        CoopRuntime::Log("coop: mods: code mods not loaded (HOS_COOP_MODS_CODE=0)");
        return;
    }
    if (g_loader->CodeToLoad().empty()) {
        return;
    }
    CoopModPlugins::Game game;
    game.log = [](const std::string& l) { CoopRuntime::Log("coop: " + l); };
    game.main_base = [] { return CoopRuntime::MainBase(); };
    game.read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    game.write = [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); };
    game.has_hook = [](std::uint32_t id) { return id < 64 && (g_hooks.load() >> id & 1) != 0; };
    game.runtime = "hookshot";
    game.choose_focused = ChooseFocused;
    game.play_sound = PlaySound;
    game.reload_save_list = [] {
        // The game reads its save list again only at the title's step (CoopTitle::RefreshSaveList): asked anywhere
        // else (the pause menu's System > Load), save_list_ready would stay 0 until the title, so it is refused there.
        if (!CoopTitle::AskSaveListRead()) {
            static std::atomic<bool> said{false};
            if (!said.exchange(true)) {
                CoopRuntime::Log("coop: mods: a mod's save list read is refused off the title (the game reads it there)");
            }
            return false;
        }
        return true;
    };
    game.now_ms = SteadyMs;
    // (API v4) The data channel (MOD_DATA, issue 250): lichii/hook/coop_mod_data.h.
    game.data_set = [](const std::string& id, const std::string& key, const std::vector<std::uint8_t>& value) {
        const CoopModData::SetResult r = CoopModData::Set(id, key, value);
        return r == CoopModData::SetResult::done ? std::string() : std::string(CoopModData::Words(r));
    };
    game.data_get = [](std::uint8_t player, const std::string& id, const std::string& key) {
        return CoopModData::Get(player, id, key);
    };
    game.players = [] {
        std::vector<CoopModPlugins::Game::PlayerInfo> out;
        const std::uint8_t me = CoopModData::MyNumber();
        for (auto& [number, name] : CoopModData::Players()) {
            out.push_back({number, number == me, std::move(name)});
        }
        return out;
    };
    game.my_number = [] { return CoopModData::MyNumber(); };
    game.take_data = [] {
        std::vector<CoopModPlugins::Game::DataChange> out;
        for (auto& c : CoopModData::TakeChanges()) {
            out.push_back({c.player, std::move(c.mod_id), std::move(c.key), std::move(c.value)});
        }
        return out;
    };
    g_host = std::make_unique<CoopModPlugins::Host>(*g_loader, CoopModPlugins::SystemLibrary(), std::move(game));
    g_pending = true;  // started at the first frame: the exe has told its hooks by then
}

void Stop() {
    g_stop_hashing = true;
    if (g_hasher.joinable()) {
        g_hasher.join();
    }
    g_pending = false;
    g_running = false;
    g_ticks = false;
    if (g_rando_tool) {
        g_rando_tool->Stop();  // a settings call that runs now is ended, its thread joined
    }
    if (g_rando) {
        g_stop_ootrr = true;  // an OOTRR that runs now is stopped (the seed is made again at the next start)
        g_rando->Wait();
    }
    if (g_host) {
        g_host->Stop();  // the host and the loader stay: a game thread may still be in a call
    }
}

CoopMods::Loader* Loader() {
    return g_loader.get();
}

CoopRando::Rando* Rando() {
    return g_rando.get();
}

std::string RandoSettingsSummary(const std::string& settings_string) {
    return g_rando_tool ? g_rando_tool->SummaryOf(settings_string) : std::string();
}

CoopRandoTool::Tool* RandoTool() {
    return g_rando_tool.get();
}

std::vector<std::string> PartFallbackLines() {
    static std::mutex m;
    static std::optional<std::vector<std::string>> lines;
    CoopMods::Loader* loader = g_loader.get();
    if (loader == nullptr) return {};
    const std::lock_guard<std::mutex> lock(m);
    if (!lines) {
        std::vector<std::string> used;
        for (const CoopMods::Row& r : loader->Rows()) {
            if (r.on_now && r.has_files) used.push_back(r.name);
        }
        lines = CoopPartFallback::Lines(loader->Root(), used);
        for (const std::string& l : *lines) CoopRuntime::Log("coop: mods: part check: " + l);
    }
    return *lines;
}

void Frame() {
    if (g_pending.exchange(false)) {
        g_host->Start();
        g_running = true;
    }
    if (g_ticks) {   // (g_loader is set before it)
        g_loader->Tick();   // (v4: switches waiting for the Squadala window, sent once it can edit)
        MatchTick();        // (design-mods-match-host-0144)
    }
    if (g_running) g_host->Frame();
}

bool MatchHoldsLoad() {
    return g_match_holds_load;
}

MatchTitle MatchTitleLine() {
    const std::lock_guard lock(g_match_mutex);
    return g_match_title;
}

bool Key(std::uint32_t vk, bool repeat) {
    return g_running && g_host->Key(vk, true, repeat);
}

CoopModPlugins::LabelSnapshot Labels() {
    return g_running ? g_host->Labels() : CoopModPlugins::LabelSnapshot{};
}

void DropLabels(const std::string& why) {
    if (g_running) g_host->DropLabels(why);
}

void DropLabel(std::size_t mod, std::uint32_t slot, const std::string& why, std::uint64_t serial) {
    if (g_running) g_host->DropLabel(mod, slot, why, serial);
}

bool OverlayWanted() {
    return g_running && g_host->WantsOverlay();
}

void Overlay(const HosCoopDraw& d) {
    if (!g_running) {
        return;
    }
    DrawUser user{&d};
    CoopModDraw t{};
    t.width = d.width;
    t.height = d.height;
    t.user = &user;
    t.rect = DrawRect;
    t.text = DrawText;
    t.text_width = DrawTextWidth;
    g_host->Overlay(t);
}

void SetHooks(std::uint64_t bits) {
    g_hooks = bits;
}

int Hook(std::uint32_t id, int phase, std::uint64_t* x) {
    return g_running ? g_host->Hook(id, phase, x) : 0;
}

bool Hooked(std::uint32_t id) {
    return g_running && g_host->Hooks(id);
}

void SetGame(const HosCoopApi* api, std::function<const char*()> coop_busy) {
    g_api = api;
    g_coop_busy = std::move(coop_busy);
}

void Screen(void* ctx, std::uint64_t screen) {
    if (!g_running || screen == 0 || !g_host->WantsScreens()) {
        return;
    }
    const std::uint64_t base = CoopRuntime::MainBase();
    std::uint64_t vtable = 0;
    if (!CoopRuntime::Read(screen, &vtable, sizeof vtable) || vtable < base) {
        return;
    }
    CoopModPlugins::ScreenUpdate u;
    u.ctx = ctx;
    u.screen = screen;
    u.kind = CoopModScreens::KindOf(vtable - base);
    const std::uint64_t focused = CoopModScreens::FocusedButton(ReadGame, screen);
    u.focused = CoopModScreens::ButtonName(ReadGame, focused);
    u.focused_ready = CoopModScreens::Choosable(ReadGame, focused);
    u.save_list_ready = CoopTitle::SaveListReady();
    u.buttons = g_pad.load();
    g_host->Screen(u);
}

void NotePad(std::uint64_t buttons) {
    g_pad = buttons;
}

std::uint64_t HeldButtons() {
    return g_running ? g_host->HeldButtons() : 0;
}

bool FileSelectRuns() {
    return g_running && g_host->FileSelectRuns();
}

namespace {
// Seed gate: a row the server counts as a randomizer seed (its mod id randomizer-..., coop/protocol/mod_world.hpp
// is_seed_id), or one whose folder is named so in any case, or OOTRR's own output folder put in by hand (OOTRR-*,
// CoopRando::IsOotrrFolder: no seed co-op counts, fix-seed-builds-old-one-0144): switched off, unless it is `keep`.
bool SeedRowsOff(const std::string& keep, std::string* problem) {
    bool ok = true;
    for (const CoopMods::Row& r : g_loader->Rows()) {
        std::string low = r.name;
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const bool seed = coop::protocol::is_seed_id(r.id) || low.rfind(CoopRando::kSeedPrefix, 0) == 0 ||
                          CoopRando::IsOotrrFolder(r.name);
        if (seed && r.on && (keep.empty() || !CoopMods::NameSame(r.name, keep))) {
            ok = g_loader->AskOn(r.name, false, problem) && ok;   // (v4 with no window: at the next start)
        }
    }
    return ok;
}
}  // namespace

bool AdoptSeed(const std::string& seed, const std::string& preset, const std::string& settings, std::string* problem) {
    if (!g_loader || !g_rando) {
        if (problem != nullptr) *problem = "the mod loader is not running";
        return false;
    }
    // Off first, then the values, then on: one build, of the host's seed (each Set runs the randomizer's check). A
    // Yes is the player asking again: a build of this seed that failed earlier in this run is tried again (row 643).
    g_rando->Retry();
    const char* folder = CoopRando::kFolder;
    const bool ok = g_loader->Set(folder, "on", "0", problem) && g_loader->Set(folder, "seed", seed, problem) &&
                    g_loader->Set(folder, "preset", preset.empty() ? "default" : preset, problem) &&
                    g_loader->Set(folder, "settings", settings, problem) && g_loader->Set(folder, "on", "1", problem) &&
                    SeedRowsOff(CoopRando::FolderFor(seed, CoopRando::SettingsString(settings).empty()
                                                               ? (preset.empty() ? std::string("default") : preset)
                                                               : CoopRando::SettingsString(settings)),
                                problem);   // (a seed folder of another case or id the randomizer's own check passes over)
    CoopRuntime::Log(std::string("coop: seed gate: the host's randomizer seed ") + seed + " (" +
                     CoopRando::SettingsName(CoopRando::SettingsString(settings).empty() ? preset : settings) +
                     ") becomes this game's own" + (ok ? "" : ": a setting could not be written"));
    return ok;
}

std::vector<std::string> HandSeedsOn() {
    std::vector<std::string> out;
    if (!g_loader) return out;
    for (const CoopMods::Row& r : g_loader->Rows()) {
        if (r.on && CoopRando::IsOotrrFolder(r.name)) out.push_back(r.name);
    }
    return out;
}

bool SeedsOff(std::string* problem) {
    if (!g_loader) {
        if (problem != nullptr) *problem = "the mod loader is not running";
        return false;
    }
    bool ok = g_loader->Set(CoopRando::kFolder, "on", "0", problem);
    ok = SeedRowsOff({}, problem) && ok;   // (also a seed folder put in by hand: the host plays none)
    CoopRuntime::Log(std::string("coop: seed gate: the randomizer and every seed folder off (the host plays the base "
                                 "game)") + (ok ? "" : ": a switch could not be written"));
    return ok;
}

Adoption Adopting(const std::string& folder) {
    Adoption a;
    if (!g_loader || !g_rando) {
        a.status = "the mod loader is not running";
        return a;
    }
    // fix-rando-players-0142: ready = the folder is built (its seed file and preset) and switched on, or asked on for
    // the next start (the row shows an ask as on); its place in the list is not part of it. Not while OOTRR makes it
    // (a refresh rewrites a folder that has both files), but no more waiting on the worker after that: it may still
    // switch rows it cannot change in this run (Longshot 4), and the Join page waited on it for ever.
    if (g_rando->Generating()) {
        a.building = true;
        a.status = g_rando->Status();
        return a;
    }
    g_loader->Refresh();   // (a seed built just now: its folder in the rows)
    std::error_code ec;
    const std::filesystem::path dir = g_loader->Root() / CoopMods::FromUtf8(folder);
    const bool built = std::filesystem::is_regular_file(dir / CoopRando::kSeedFile, ec) &&
                       std::filesystem::is_regular_file(dir / CoopRando::kPresetFile, ec);
    for (const CoopMods::Row& r : g_loader->Rows()) {
        if (built && CoopMods::NameSame(r.name, folder) && r.on) {
            a.ready = true;
            return a;
        }
    }
    if (g_rando->Building()) {
        a.building = true;
        a.status = g_rando->Status();
        return a;
    }
    // Not there: why, from its build's end or the plan (row 643: never the last line said, which was AdoptSeed's own
    // "the randomizer is off" step); a build the plan wants and no check started is started now.
    const CoopRando::Rando::Outcome o = g_rando->For(folder);
    a.building = o.building;
    a.status = o.building ? g_rando->Status() : o.why;
    return a;
}

}  // namespace CoopModsRuntime
