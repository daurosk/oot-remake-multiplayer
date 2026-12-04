// Row 299: the module's side of the PauseMgr (coop_pause_world.h). Phase 1: while the host's "World runs in menus" is
// in force (CoopPauseWorldMode::InForce: a session only), OnScreen lets the menu's own holds go while a menu is in
// front (MenuGate; since design-pause-run-v2 phase 1a the ocarina's notes are a menu kind and go too, the load check
// takes the same holds and keeps them outside a menu). Phase 2 (on by
// default, docs/pause-world.md "Phase 2"): every failure falls back to 0.12.0's menu pause for the rest of the session,
// logged once (PlanFor); a release never lets a count down without the game's notify; WorldRuns goes false when the
// screen updates stop. The probe's parts (the play-test bridge's `state` asks StateJson, the test step
// `menu hold release N` asks TestRelease) stay.
// design-pause-run phase 1: the picture follows WorldRuns (Follow): while the world runs under the + / - menu, the R
// item choice or the ocarina's notes, the 3D layer the menu hid is visible again and the backdrop's capture picture panes are hidden; on every
// path that makes WorldRuns false they are shown again in the same update (Follow is the one place g_world_runs is set).
#include "coop_pause_world.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include "coop_pause_world_mode.h"
#include "hos_coop_api.h"

namespace CoopPauseWorld {
namespace {

const HosCoopApi* g_api = nullptr;
std::atomic<bool> g_listed{false};
std::atomic<std::int64_t> g_release{-1};   // the hold index a test asked to release, -1 none
std::atomic<bool> g_world_runs{false};     // WorldRuns
std::atomic<MenuKind> g_runs_kind{MenuKind::kNone};   // the menu kind Follow last saw (OurInputOff)
std::atomic<bool> g_menu_up{false};        // OnScreen's menu_up last time (state `menu_up`, for the test)
std::atomic<std::uint64_t> g_last_us{0};   // the last OnScreen (steady clock): WorldRuns only while it is Fresh
// Row 462 (design-fix-462b): OnScreen's turn. Patch 0030 calls hos_coop_game_screen for every menu screen's update, on
// several of the game's worker threads at once; every plain global below is read and written only by the thread that
// has the turn. Taken with try_to_lock (a second caller skips, never waits: our game calls inside a turn take the
// game's own locks); a call nested on the same thread skips before the mutex is touched.
std::mutex g_turn_mutex;
thread_local bool t_in_turn = false;
std::atomic<bool> g_skip_said{false};      // the skip's line, once a process
bool g_let_go = false;                     // a menu hold let go since the menu last came up (the game's thread)
bool g_was_up = false;
std::uint64_t g_last_menu_us = 0;          // the last update with a menu kind in front (PostGamePause's tail, InTail)
bool g_failed = false;                     // a release failed in this session: menus pause as in 0.12.0
bool g_fallback_logged = false;            // the fallback's line, once per session
bool g_release_logged = false;             // the first menu release's line, once per session
// The picture (the game's thread): the panes we hold hidden and the pane each was, the menu layer found for this menu.
PaneSet g_hidden = 0;
std::array<std::uint64_t, kBackdropPanes.size()> g_hidden_pane{};
std::atomic<unsigned> g_hidden_state{0};   // g_hidden for the bridge's state (any thread)
std::uint64_t g_layer = 0;                 // the layer of kMenuLayerTag, looked up once per menu (0: not yet)
MenuKind g_kind = MenuKind::kNone;         // OnScreen's menu last time
// One log line per menu kind per session (design section 3): what this menu's update did, once the world runs under
// it, or when it shuts without the world having run (the R item choice's open question, design "Not proven" 3).
struct Episode {
    std::string holds;        // the menu holds seen held
    unsigned released = 0;    // releases made
    int layer_before = -1, layer_after = -1;
    std::string hid;          // the panes hidden
    bool said = false;
};
Episode g_episode;
unsigned g_said_kinds = 0;   // bit per MenuKind: its line said this session
// design-pause-run appendix (v1 phase 1b = v2 phase 1a): a hold that is not the menu's, held for kOtherUpdates screen
// updates in a session, logged once per key per session: the pauses a session still has (the game's thread).
inline constexpr unsigned kOtherUpdates = 30;
struct OtherHold {
    std::uint32_t key = 0;
    unsigned updates = 0;   // consecutive updates seen held
    bool said = false;
};
std::array<OtherHold, 16> g_other{};

std::uint64_t NowUs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

bool Read(std::uint64_t a, void* out, std::size_t n) {
    return g_api != nullptr && g_api->read != nullptr && g_api->read(a, out, n) != 0;
}

void Log(const std::string& line) {
    if (g_api != nullptr && g_api->log != nullptr) g_api->log(line.c_str());
}

std::uint64_t Base() {
    return g_api != nullptr ? g_api->main_base : 0;
}

bool CanCall() {
    return g_api != nullptr && g_api->call != nullptr && g_api->cas32 != nullptr &&
           g_api->size >= offsetof(HosCoopApi, call) + sizeof(g_api->call);
}

// SeqOneShotReleasePause's own steps (main+0xdad2c0; the menu screen's own release main+0xafba70 is the same), for
// hold `index`: its count down by one unless 0 (cas), then the manager's sub-object at +0x48, vtable slot 0, called
// with (sub, key, 0). `who` names the caller in the log ("test release", "menu hold"); `quiet`: no line on success.
// Everything is read BEFORE the count moves: a count let down with no notify would leave the hold's bit in the
// manager's set, the world paused after the menu (the menu's own release then finds 0).
enum class Released : std::uint8_t { kYes, kMoved, kFailed };
Released Release(void* ctx, const Snapshot& s, std::uint32_t index, const char* who, bool quiet) {
    const std::string tag = std::string("coop: pause world: ") + who + " " + std::to_string(index);
    if (!s.ok || index >= s.holds) {
        Log(tag + ": no such hold (" + (s.ok ? std::to_string(s.holds) + " holds" : s.why) + ")");
        return Released::kFailed;
    }
    std::uint64_t array = 0, vtable = 0, fn = 0;
    std::uint32_t key = 0, count = 0;
    const std::uint64_t sub = s.manager + kNotify;
    if (!Read(sub, &vtable, sizeof vtable) || !Read(vtable, &fn, sizeof fn) || fn == 0) {
        Log(tag + ": no notify function, not released");
        return Released::kFailed;
    }
    if (!Read(s.manager + kHolds, &array, sizeof array) || array == 0) {
        Log(tag + ": the holds cannot be read, not released");
        return Released::kFailed;
    }
    const std::uint64_t at = array + kHoldSize * index;
    if (!Read(at + kHoldKey, &key, sizeof key) || !Read(at + kHoldCount, &count, sizeof count)) {
        Log(tag + ": the hold cannot be read, not released");
        return Released::kFailed;
    }
    if ((count & 0x7fffffffu) != 0) {
        std::uint32_t seen = 0;
        g_api->cas32(at + kHoldCount, count, count - 1, &seen);
        if (seen != count) {
            if (!quiet) Log(tag + ": count moved meanwhile, not released");
            return Released::kMoved;   // (the menu changed state in between: the next update tries again)
        }
    }
    HosCoopCall k{};
    k.function = fn;
    k.x[0] = sub, k.x[1] = key, k.x[2] = 0;
    std::uint64_t r = 0;
    const bool called = g_api->call(ctx, &k, &r) != 0;
    std::uint32_t after = 0;
    Read(at + kHoldCount, &after, sizeof after);
    if (!quiet || !called) {
        char b[200];
        std::snprintf(b, sizeof b, "%s key 0x%x: count %u -> %u, notify 0x%llx %s", tag.c_str(), key, count, after,
                      static_cast<unsigned long long>(fn), called ? "called" : "NOT called");
        Log(b);
    }
    return called ? Released::kYes : Released::kFailed;
}

bool CanPicture() {
    return CanCall() && g_api->write != nullptr && g_api->size >= offsetof(HosCoopApi, scratch) + sizeof(g_api->scratch) &&
           g_api->scratch != nullptr;
}

std::uint64_t Read64(std::uint64_t a) {
    std::uint64_t v = 0;
    return Read(a, &v, sizeof v) ? v : 0;
}

bool Call2(void* ctx, std::uint64_t fn, std::uint64_t a0, std::uint64_t a1, std::uint64_t* r = nullptr) {
    HosCoopCall k{};
    k.function = fn;
    k.x[0] = a0, k.x[1] = a1;
    std::uint64_t out = 0;
    const bool ok = g_api->call(ctx, &k, &out) != 0;
    if (r != nullptr) *r = out;
    return ok;
}

// The backdrop screen of kBackdropPanes[i] by its name hash, the lookup SeqOneShotCloseScreen makes; then its picture
// pane by name. 0: not found (a bad index is no screen, never slot 0; a screen without the pane is not the backdrop).
std::uint64_t FindBackdropPane(void* ctx, std::size_t i) {
    const BackdropPane& b = kBackdropPanes[i];
    const std::uint64_t mgr = Read64(Read64(Base() + kUiMgrGot));
    const std::uint64_t hashes = mgr != 0 ? Read64(mgr + kUiMgrHashes) : 0;
    const std::uint64_t vtable = hashes != 0 ? Read64(hashes) : 0;
    const std::uint64_t fn = vtable != 0 ? Read64(vtable + 8ull * kUiMgrIndexSlot) : 0;
    std::uint64_t index = 0;
    std::uint32_t count = 0;
    if (fn == 0 || !Call2(ctx, fn, hashes, b.screen_hash, &index) || !Read(mgr + kUiMgrCount, &count, sizeof count)) {
        return 0;
    }
    const auto at = static_cast<std::int32_t>(index & 0xffffffffu);
    if (at < 0 || static_cast<std::uint32_t>(at) >= count) return 0;
    const std::uint64_t screens = Read64(mgr + kUiMgrScreens);
    const std::uint64_t screen = screens != 0 ? Read64(screens + 8ull * static_cast<std::uint32_t>(at)) : 0;
    const std::uint64_t layout = screen != 0 ? Read64(screen + kBackdropLayout) : 0;
    if (layout == 0) return 0;
    const std::uint64_t name = g_api->scratch(ctx, b.pane, std::strlen(b.pane) + 1);
    std::uint64_t pane = 0;
    return name != 0 && Call2(ctx, Base() + kFindPaneFn, layout, name, &pane) ? pane : 0;
}

// The layer of kMenuLayerTag, found as SeqOneShotSetLayerVisible's run finds it (coop_pause_world.h), the search under
// the registry's own mutex. 0: not found.
std::uint64_t FindMenuLayer(void* ctx) {
    const std::uint64_t global = Read64(Base() + kLayerRegistry);
    const std::uint64_t registry = global != 0 ? Read64(global + kRegistryAt) : 0;
    if (registry == 0) return 0;
    const std::uint64_t mutex = registry + kRegistryMutex;
    if (!Call2(ctx, Base() + kLockMutex, mutex, 0)) return 0;
    std::int32_t index = -1;
    try {
        index = LayerIndex(Read, registry, kMenuLayerTag);
    } catch (...) {
        index = -1;
    }
    Call2(ctx, Base() + kUnlockMutex, mutex, 0);   // (always, once locked)
    if (index < 0) return 0;
    const std::uint64_t table = Read64(Base() + kLayerTable);
    std::uint32_t count = 0;
    if (table == 0 || !Read(table + kLayerCount, &count, sizeof count) || static_cast<std::uint32_t>(index) >= count) {
        return 0;
    }
    const std::uint64_t array = Read64(table + kLayerArray);
    return array != 0 ? Read64(array + 8ull * static_cast<std::uint32_t>(index)) : 0;
}

// The layer visible, as the run writes it: only when its flag reads hidden, under the layer's own mutex. false: failed.
bool LayerVisible(void* ctx, std::uint64_t layer, int& before, int& after) {
    std::uint16_t flags = 0;
    if (!Read(layer + kLayerFlags, &flags, sizeof flags)) return false;
    before = after = flags & 1;
    if (before == 1) return true;   // (the run's own `b.eq`: never written when it already reads visible)
    const std::uint64_t owner = Read64(layer + kLayerOwner);
    if (owner == 0) return false;
    const std::uint64_t mutex = owner + kLayerMutex;
    if (!Call2(ctx, Base() + kLockMutex, mutex, 0)) return false;
    bool wrote = false;
    if (Read(layer + kLayerFlags, &flags, sizeof flags)) {
        flags = static_cast<std::uint16_t>((flags & 0xfffeu) | 1u);
        wrote = g_api->write(layer + kLayerFlags, &flags, sizeof flags) != 0;
    }
    Call2(ctx, Base() + kUnlockMutex, mutex, 0);   // (always, once locked)
    if (Read(layer + kLayerFlags, &flags, sizeof flags)) after = flags & 1;
    return wrote && after == 1;
}

// Shows kBackdropPanes[i] again: only the very pane we hid, found again by name (a layout made anew since, e.g. after a
// quit to the title, starts visible and the old pane may be freed: nothing is called on it).
void RestorePane(void* ctx, std::size_t i) {
    const std::uint64_t was = g_hidden_pane[i];
    g_hidden = static_cast<PaneSet>(g_hidden & ~(1u << i));
    g_hidden_pane[i] = 0;
    if (was == 0 || !CanPicture()) return;
    const std::uint64_t pane = FindBackdropPane(ctx, i);
    if (pane == was) {
        Call2(ctx, Base() + kSetPaneVisible, pane, 1);
    } else {
        Log(std::string("coop: pause world: ") + kBackdropPanes[i].pane + " is a new pane since it was hidden: left as made");
    }
}

// This update's picture (BackdropPlan). false + `why`: a read or call failed (the caller falls back).
bool Picture(void* ctx, bool world_runs, MenuKind kind, std::string& why) {
    const Backdrop plan = BackdropPlan(world_runs, kind, g_hidden);
    for (std::size_t i = 0; i < kBackdropPanes.size(); ++i) {
        if ((plan.restore >> i) & 1u) RestorePane(ctx, i);
    }
    g_hidden_state.store(g_hidden, std::memory_order_relaxed);
    if (!plan.layer_on && plan.hide == 0) return true;
    if (!CanPicture()) {
        why = "this exe cannot make the game's calls for the picture";
        return false;
    }
    if (plan.layer_on) {
        if (g_layer == 0) g_layer = FindMenuLayer(ctx);
        int before = -1, after = -1;
        if (g_layer == 0) {
            why = "the menu layer (tag 0x1b6ce343) not found";
            return false;
        }
        if (!LayerVisible(ctx, g_layer, before, after)) {
            why = "the menu layer could not be shown";
            return false;
        }
        if (g_episode.layer_before < 0) g_episode.layer_before = before;
        g_episode.layer_after = after;
    }
    // (panes only once the layer shows: a hidden picture over a hidden layer would leave nothing behind the menu)
    for (std::size_t i = 0; i < kBackdropPanes.size(); ++i) {
        if (((plan.hide >> i) & 1u) == 0) continue;
        const std::uint64_t pane = FindBackdropPane(ctx, i);
        if (pane == 0) {
            why = std::string(kBackdropPanes[i].screen) + " " + kBackdropPanes[i].pane + " not found";
            return false;   // (never hide a pane we did not find)
        }
        if (!Call2(ctx, Base() + kSetPaneVisible, pane, 0)) {
            why = std::string(kBackdropPanes[i].pane) + " could not be hidden";
            return false;
        }
        g_hidden = static_cast<PaneSet>(g_hidden | (1u << i));
        g_hidden_pane[i] = pane;
        g_episode.hid += std::string(g_episode.hid.empty() ? "" : " ") + kBackdropPanes[i].pane;
    }
    g_hidden_state.store(g_hidden, std::memory_order_relaxed);
    return true;
}

void SayEpisode(MenuKind kind, bool world_runs) {
    const unsigned bit = 1u << static_cast<unsigned>(kind);
    if (kind == MenuKind::kNone || g_episode.said || (g_said_kinds & bit) != 0) return;
    g_episode.said = true;
    g_said_kinds |= bit;
    Log(std::string("coop: pause world: ") + MenuName(kind) + " up: holds " +
        (g_episode.holds.empty() ? std::string("none") : g_episode.holds) + ", released " +
        std::to_string(g_episode.released) + ", world_runs " + (world_runs ? "1" : "0") + ", layer " +
        std::to_string(g_episode.layer_before) + "->" + std::to_string(g_episode.layer_after) + ", hid " +
        (g_episode.hid.empty() ? std::string("none") : g_episode.hid));
}

// One update's look at the holds that are not the menu's (kMenuHolds): a key held kOtherUpdates updates in a row is
// said once a session. A key no longer held starts again from 0 (its said mark stays).
void SayOtherHolds(const Snapshot& s) {
    for (OtherHold& o : g_other) {
        if (o.key == 0) continue;
        bool held = false;
        for (const Hold& h : s.held) held = held || h.key == o.key;
        if (!held) o.updates = 0;
    }
    for (const Hold& h : s.held) {
        if (IsMenuHold(h.key) || h.key == 0) continue;
        OtherHold* slot = nullptr;
        for (OtherHold& o : g_other) {
            if (o.key == h.key) {
                slot = &o;
                break;
            }
            if (slot == nullptr && o.key == 0) slot = &o;
        }
        if (slot == nullptr) continue;   // (more than 16 keys this session: the rest are not counted)
        if (slot->key == 0) *slot = OtherHold{h.key, 0, false};
        if (slot->key != h.key) continue;
        if (++slot->updates >= kOtherUpdates && !slot->said) {
            slot->said = true;
            char line[96];
            std::snprintf(line, sizeof line, "coop: pause world: other hold key 0x%x count %u held", h.key, h.count);
            Log(line);
        }
    }
}

void LogFallback(const std::string& why) {
    if (std::exchange(g_fallback_logged, true)) return;
    Log("coop: pause world: " + why + ": menus pause the world as in 0.12.0 (fallback; said once a session)");
}

// The ONE place WorldRuns is set: the picture follows it in the same update (live iff the world runs). A picture that
// cannot be made live falls back to 0.12.0's menu pause for the session, as a failed release does, with the picture
// restored.
void Follow(void* ctx, bool runs, MenuKind kind) {
    g_runs_kind.store(kind);
    g_world_runs.store(runs);
    std::string why;
    if (!Picture(ctx, runs, kind, why)) {
        g_failed = true;
        LogFallback("the live picture: " + why);
        g_world_runs.store(false);
        std::string ignored;
        Picture(ctx, false, kind, ignored);
    }
    if (runs && g_world_runs.load()) SayEpisode(kind, true);
}

}  // namespace

void Init(const void* api) {
    g_api = static_cast<const HosCoopApi*>(api);
}

std::string StateJson() {
    if (g_api == nullptr) return "null";
    if (!g_listed.exchange(true)) {
        for (const std::string& line : AllHoldLines(Read, Base())) Log(line);
    }
    // (phase 1: the host's setting in force here and WorldRuns, added to the snapshot's object)
    std::string json = Json(Take(Read, Base()));
    if (!json.empty() && json.back() == '}') json.pop_back();
    return json + ",\"in_force\":" + (CoopPauseWorldMode::InForce() ? "true" : "false") +
           ",\"world_runs\":" + (WorldRuns() ? "true" : "false") +
           ",\"menu_up\":" + (g_menu_up.load(std::memory_order_relaxed) ? "true" : "false") +
           ",\"picture_hidden\":" + std::to_string(g_hidden_state.load(std::memory_order_relaxed)) + "}";
}

bool TestRelease(const std::string& index) {
    char* end = nullptr;
    const long v = std::strtol(index.c_str(), &end, 10);
    if (index.empty() || end == nullptr || *end != '\0' || v < 0 || v >= static_cast<long>(kMostHolds)) return false;
    g_release.store(v);
    Log("coop: pause world: test release " + index + ": waits for the next menu screen update");
    return true;
}

void OnScreen(void* ctx, MenuKind (*kind_now)()) noexcept {
    if (t_in_turn) return;   // (nested on this thread, from one of our game calls: the turn is already ours)
    std::unique_lock turn(g_turn_mutex, std::try_to_lock);
    if (!turn.owns_lock()) {
        if (!g_skip_said.exchange(true)) {
            try {
                Log("coop: pause world: a screen update came on another thread at the same time: skipped (one at a "
                    "time; said once)");
            } catch (...) {
            }
        }
        return;
    }
    struct InTurn {
        InTurn() { t_in_turn = true; }
        ~InTurn() { t_in_turn = false; }
        InTurn(const InTurn&) = delete;
        InTurn& operator=(const InTurn&) = delete;
    } in_turn;
    MenuKind menu = MenuKind::kNone;
    try {
        menu = kind_now != nullptr ? kind_now() : MenuKind::kNone;   // (asked inside the turn: applied in read order)
    } catch (...) {
        menu = MenuKind::kNone;
    }
    const bool menu_up = menu != MenuKind::kNone;
    try {
        if (g_release.load(std::memory_order_relaxed) >= 0) {
            const std::int64_t index = g_release.exchange(-1);
            if (index >= 0 && CanCall()) {
                Release(ctx, Take(Read, Base()), static_cast<std::uint32_t>(index), "test release", false);
            }
        }
        const std::uint64_t now_us = NowUs();
        g_menu_up.store(menu_up, std::memory_order_relaxed);
        g_last_us.store(now_us, std::memory_order_relaxed);
        if (menu_up) g_last_menu_us = now_us;
        // (the gate: no menu kind in front, no hold goes but PostGamePause in its tail: LoadCheck once its load starts
        // pauses; the ocarina's notes are a menu kind, design-pause-run-v2 phase 1a)
        const MenuGate gate = GateFor(menu, InTail(g_last_menu_us, now_us));
        const bool in_force = CoopPauseWorldMode::InForce();
        if (menu != g_kind) {
            // (the menu shut or changed: its line, if the world never ran under it; a new menu looks its layer up anew)
            if (in_force && g_kind != MenuKind::kNone) SayEpisode(g_kind, false);
            g_kind = menu;
            g_episode = Episode{};
            g_layer = 0;
        }
        if (menu_up != g_was_up) {
            g_was_up = menu_up;
            if (menu_up) g_let_go = false;   // (a hold taken before the menu read as up waits for it: the gate)
        }
        Snapshot s = in_force ? Take(Read, Base()) : Snapshot{};
        if (in_force && s.ok) SayOtherHolds(s);
        switch (PlanFor(in_force, CanCall(), g_failed, s, gate)) {
        case Plan::kIdle:
            // (the session ended or the host turned it off: the next session tries again and says its fallback again)
            g_let_go = false, g_failed = false, g_fallback_logged = false, g_release_logged = false, g_said_kinds = 0;
            g_other = {};
            Follow(ctx, false, menu);
            return;
        case Plan::kFallback:
            LogFallback(!CanCall() ? std::string("this exe cannot call the game's release")
                        : g_failed ? std::string("a release failed")
                                   : "the pause manager cannot be read (" + s.why + ")");
            g_let_go = false;
            Follow(ctx, false, menu);
            return;
        case Plan::kWait:
            break;
        case Plan::kRelease: {
            // Only the menu's own keys (kMenuHolds) under the gate, one release per screen update as the menu's own:
            // an event's or Game Over's hold is never touched, and the menu's release at its next state finds 0.
            const Hold* held = Releasable(s, gate);
            if (menu_up) {
                char key[16];
                std::snprintf(key, sizeof key, "0x%x", held->key);
                if (g_episode.holds.find(key) == std::string::npos) {
                    g_episode.holds += std::string(g_episode.holds.empty() ? "" : " ") + key;
                }
            }
            const Released r = Release(ctx, s, held->index, "menu hold", g_release_logged);
            if (r == Released::kFailed) {
                g_failed = true;
                LogFallback("a release failed");
                g_let_go = false;
                Follow(ctx, false, menu);
                return;
            }
            if (r == Released::kYes) {
                g_let_go = true, g_release_logged = true;
                if (menu_up) ++g_episode.released;
            }
            s = Take(Read, Base());
            break;
        }
        }
        // (order inside one update, design phase 1: release -> WorldRuns again -> the picture)
        Follow(ctx, menu_up && g_let_go && WorldFree(s), menu);
    } catch (...) {
        g_failed = true;
        try {
            Follow(ctx, false, menu);
        } catch (...) {
            g_world_runs.store(false);   // (the picture could not be restored: WorldRuns false at least)
        }
    }
}

bool WorldRuns() noexcept {
    return g_world_runs.load(std::memory_order_relaxed) && Fresh(g_last_us.load(std::memory_order_relaxed), NowUs());
}

bool OurInputOff() noexcept {
    return InputOff(WorldRuns(), g_runs_kind.load(std::memory_order_relaxed));
}

bool OcarinaOpen(const std::uint64_t* screens, std::uint32_t count) noexcept {
    const std::uint64_t main = Base();
    if (screens == nullptr || main == 0) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t vtable = 0;
        std::uint8_t state = 0;
        if (screens[i] == 0 || !Read(screens[i], &vtable, sizeof vtable) || vtable < main) continue;
        if (Read(screens[i] + kScreenState, &state, 1) && OcarinaShows(vtable - main, state)) return true;
    }
    return false;
}

}  // namespace CoopPauseWorld
