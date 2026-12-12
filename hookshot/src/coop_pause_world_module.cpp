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
// design-pause-live-world phase 1: the picture is keyed on SCREENS (kPictureScreens / kPicturePanes): every open table
// screen's frozen picture and darkening go while the world runs or, with no menu kind in front, while the world is free
// and the menu layer reads visible; the screens are resolved once (ScreenCache: no game call per update); one log line
// per open (capped 200 a session).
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
bool g_event_menu = false;                 // fix-emerald-menu-stuck-0141: the menu in front is an event's (EventMenuNow)
bool g_failed = false;                     // a release failed in this session: menus pause as in 0.12.0
bool g_fallback_logged = false;            // the fallback's line, once per session
bool g_release_logged = false;             // the first menu release's line, once per session
// The picture (the game's thread): the rows we hold hidden, the pane each was and the layout it was found on, the
// screen cache (design-pause-live-world C5), the menu layer found for this menu.
PaneSet g_hidden = 0;
std::array<std::uint64_t, kPicturePanes.size()> g_hidden_pane{};
std::array<std::uint64_t, kPicturePanes.size()> g_hidden_layout{};
// fix-owner8-pause-live-3 (cause 2): the moved rows (MovedRows) we hold off screen, each one's own x before and its
// held x (HeldX), so a restore puts back only a place that still reads ours.
PaneSet g_moved = 0;
std::array<float, kPicturePanes.size()> g_own_x{};
std::array<float, kPicturePanes.size()> g_held_x{};
std::atomic<unsigned> g_hidden_state{0};   // g_hidden for the bridge's state and OurInputOff (any thread; review B2)
ScreenCache g_cache;
std::uint64_t g_layer = 0;                 // the layer of kMenuLayerTag, looked up once per menu (0: not yet)
MenuKind g_kind = MenuKind::kNone;         // OnScreen's menu last time
bool g_free = false;                       // this update: in force, not failed, no hold held after the release
bool g_watch = false;                      // this update: in force and the manager read (screens read, lines per open)
bool g_picture_used = false;               // the session state below was touched (kIdle clears it once)
PaneSet g_row_skipped = 0;                 // rows said "not found: skipped" this session
std::array<std::uint32_t, 8> g_held_keys{};   // the held holds' keys at this update (for the lines per open)
std::size_t g_held_n = 0;
// design-pause-live-world G5: one line PER OPEN (not once a session) of a menu kind and of every table screen opened
// with no menu kind, capped at kOpenLines a session (then once "more not logged"; the count goes at kIdle).
inline constexpr unsigned kOpenLines = 200;
unsigned g_open_lines = 0;
bool g_more_said = false;
// A menu kind's line: what this menu's update did, once the world runs under it, or when it shuts without the world
// having run (the R item choice's open question, design "Not proven" 3).
struct Episode {
    std::string holds;        // the menu holds seen held
    unsigned released = 0;    // releases made
    int layer_before = -1, layer_after = -1;
    std::string hid;          // the panes hidden
    bool said = false;
    std::int32_t page = -1;   // the + menu's page last said (phase 2: a line at each page change)
    // fix-owner8-pause-live-2 probe: the page as shown (PageKey: + page, or 100 + the - menu's category), since when,
    // and whether its one steady-state line was said
    std::int32_t probe_key = -1;
    std::uint64_t probe_since_us = 0;
    bool probe_said = false;
};
Episode g_episode;
PaneSet g_reshown_said = 0;   // rows said "the game showed it again" this session (phase 2's check of its read)
// fix-owner8-pause-live-2 probe: per held row, how many times the game showed it again on the page shown now (reset at
// each page; the "said once a session" line above hid how often it happens)
std::array<std::uint32_t, kPicturePanes.size()> g_reshown_count{};
// A screen opened with no menu kind of its own (SystemBG_00, MessageLog_01, EnemyInfo_00): its open, as last seen.
struct LoneOpen {
    bool open = false, said = false;
    MenuKind kind = MenuKind::kNone;
    bool world_runs = false, held = false, input_off = false;
    int layer = -1;
    std::string holds, hid;
};
std::array<LoneOpen, kPictureScreens.size()> g_lone{};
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

// The game's event manager: an event (cutscene, talk, item get) runs while [[main + 0x4e94840] + 0x68] is set
// (coop_pause_tab_module.cpp EventNow, lichii/hook/coop_live_events.h kEventStatePtr / kEventSession).
constexpr std::uint64_t kEventStatePtr = 0x4e94840, kEventSession = 0x68;
bool EventSessionNow() {
    const std::uint64_t manager = Read64(Base() + kEventStatePtr);
    return manager != 0 && Read64(manager + kEventSession) != 0;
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

// The screen cache's game side: the hash -> index lookup SeqOneShotCloseScreen makes (mgr+0x48's vtable slot 10; a
// bad index is no screen, never slot 0) and the pane by name (kFindPaneFn). Calls only on a resolve / first find.
ScreenGame Game(void* ctx) {
    ScreenGame g;
    g.read = Read;
    g.index_of = [ctx](std::uint64_t mgr, std::uint32_t hash) -> std::int32_t {
        const std::uint64_t hashes = Read64(mgr + kUiMgrHashes);
        const std::uint64_t vtable = hashes != 0 ? Read64(hashes) : 0;
        const std::uint64_t fn = vtable != 0 ? Read64(vtable + 8ull * kUiMgrIndexSlot) : 0;
        std::uint64_t index = 0;
        if (fn == 0 || !Call2(ctx, fn, hashes, hash, &index)) return -1;
        return static_cast<std::int32_t>(index & 0xffffffffu);
    };
    g.find_pane = [ctx](std::uint64_t layout, const char* pane) -> std::uint64_t {
        const std::uint64_t name = g_api->scratch(ctx, pane, std::strlen(pane) + 1);
        std::uint64_t out = 0;
        return name != 0 && Call2(ctx, Base() + kFindPaneFn, layout, name, &out) ? out : 0;
    };
    return g;
}

std::uint64_t UiMgr() {
    return Read64(Read64(Base() + kUiMgrGot));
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

bool SayLine(const std::string& line) {
    if (g_open_lines >= kOpenLines) {
        if (!std::exchange(g_more_said, true)) {
            Log("coop: pause world: more screen opens not logged this session (" + std::to_string(kOpenLines) + " said)");
        }
        return false;
    }
    ++g_open_lines;
    Log(line);
    return true;
}

std::string HeldKeys() {
    std::string out;
    for (std::size_t i = 0; i < g_held_n && i < g_held_keys.size(); ++i) {
        char key[16];
        std::snprintf(key, sizeof key, "0x%x", g_held_keys[i]);
        out += std::string(out.empty() ? "" : " ") + key;
    }
    return out.empty() ? std::string("none") : out;
}

// Forgets row i without a game call: the pane we hid is no longer the one its screen has (a layout made anew, the
// screen freed or re-made, e.g. after a quit to the title: the new one starts visible and the old may be freed).
void ForgetRow(std::size_t i) {
    g_hidden = static_cast<PaneSet>(g_hidden & ~(1u << i));
    g_moved = static_cast<PaneSet>(g_moved & ~(1u << i));
    g_hidden_pane[i] = 0;
    g_hidden_layout[i] = 0;
    Log(std::string("coop: pause world: ") + kPictureScreens[kPicturePanes[i].screen].name + " " + kPicturePanes[i].pane +
        " is a new pane since it was hidden: left as made");
}

// A moved row's pane off screen (HeldX of its own x), as the game's place setter does it: x at +0x6c, then the pane's
// place marked changed (coop_pause_tab's PlacePane). Kept: the x it had. false: not read or not written.
bool HoldAway(void* ctx, std::size_t i, std::uint64_t pane) {
    float own = 0.0f;
    if (!Read(pane + kPaneOwnX, &own, sizeof own)) return false;
    const float held = HeldX(own);
    if (g_api->write(pane + kPaneOwnX, &held, sizeof held) == 0) return false;
    Call2(ctx, Base() + kPaneMovedFn, pane, 0);
    g_moved = static_cast<PaneSet>(g_moved | (1u << i));
    g_own_x[i] = own, g_held_x[i] = held;
    return true;
}
// Its own x back, only while the pane still reads our held x (PutBack). The caller made sure it is the pane we moved.
void PutPlaceBack(void* ctx, std::size_t i, std::uint64_t pane) {
    if (((g_moved >> i) & 1u) == 0) return;
    g_moved = static_cast<PaneSet>(g_moved & ~(1u << i));
    float now = 0.0f;
    if (!Read(pane + kPaneOwnX, &now, sizeof now) || !PutBack(now, g_held_x[i])) return;
    const float own = g_own_x[i];
    if (g_api->write(pane + kPaneOwnX, &own, sizeof own) != 0) Call2(ctx, Base() + kPaneMovedFn, pane, 0);
}

// Shows row i again: only the very pane we hid, on the layout it was found on (read this update).
void RestoreRow(void* ctx, std::size_t i, const ScreensNow& now, const ScreenGame& game) {
    const std::uint64_t was = g_hidden_pane[i], layout = g_hidden_layout[i];
    const std::size_t s = kPicturePanes[i].screen;
    if (was == 0 || !CanPicture()) {
        g_moved = static_cast<PaneSet>(g_moved & ~(1u << i));
        g_hidden = static_cast<PaneSet>(g_hidden & ~(1u << i));
        g_hidden_pane[i] = 0, g_hidden_layout[i] = 0;
        return;
    }
    if (((now.valid >> s) & 1u) == 0 || g_cache.slots[s].layout != layout || PaneOf(g_cache, game, i) != was) {
        ForgetRow(i);
        return;
    }
    g_hidden = static_cast<PaneSet>(g_hidden & ~(1u << i));
    g_hidden_pane[i] = 0, g_hidden_layout[i] = 0;
    PutPlaceBack(ctx, i, was);
    Call2(ctx, Base() + kSetPaneVisible, was, 1);
}

// The + menu's page and pouch display type, and MenuBG_00's Equipment fade pane's visible bit (design C1: phase 2's
// read, said on every + open). Reads, and one pane lookup by name.
std::int32_t PlusPage() {
    const std::uint64_t mgr = Read64(Base() + kPlusManager);
    std::int32_t page = -1;
    if (mgr == 0 || !Read(mgr + kPlusPage, &page, sizeof page)) page = -1;
    return page;
}
std::string PlusLook(void* ctx) {
    const std::uint64_t mgr = Read64(Base() + kPlusManager);
    std::int32_t page = PlusPage(), type = -1;
    const std::uint64_t pouch = mgr != 0 ? Read64(mgr + kPlusPouch) : 0;
    if (pouch == 0 || !Read(pouch + kPouchType, &type, sizeof type)) type = -1;
    int fade = -1;
    const ScreenSlot& sl = g_cache.slots[0];   // (MenuBG_00)
    if (CanPicture() && sl.layout != 0) {
        const std::uint64_t pane = Game(ctx).find_pane(sl.layout, "P_Equipment3DFade_00");
        std::uint8_t flags = 0;
        if (pane != 0 && Read(pane + kPaneFlags, &flags, 1)) fade = flags & 1;
    }
    return ", page " + std::to_string(page) + ", pouch type " + std::to_string(type) + ", P_Equipment3DFade_00 " +
           (fade < 0 ? std::string("?") : std::to_string(fade));
}
// The page as shown: the + menu's page, or 100 + the - menu's category while a - category is current (manager +0x53c;
// docs/game-ui.md "The page index"). The + page (+0x530) stays at the last + page under the - menu: the 0.14.0 owner
// log's `menu up ... page 4, pouch type 4` (squadala-run.log:1839) was the - menu (Map), not Items.
std::int32_t PageKey() {
    const std::uint64_t mgr = Read64(Base() + kPlusManager);
    std::int32_t minus_on = 0, minus = -1;
    if (mgr != 0 && Read(mgr + kMinusOn, &minus_on, sizeof minus_on) && minus_on == 1 &&
        Read(mgr + kMinusPage, &minus, sizeof minus) && minus >= 0) {
        return 100 + minus;
    }
    return PlusPage();
}
std::string PaneLook(void* ctx, std::size_t screen, const char* name) {
    const ScreenSlot& sl = g_cache.slots[screen];
    std::uint64_t pane = 0;
    if (CanPicture() && sl.layout != 0) pane = Game(ctx).find_pane(sl.layout, name);
    std::uint8_t flags = 0;
    float alpha = -1.0f;
    if (pane == 0 || !Read(pane + kPaneFlags, &flags, 1)) return std::string(" ") + name + " ?";
    if (!Read(pane + kPaneDrawAlpha, &alpha, sizeof alpha)) alpha = -1.0f;
    char buf[96];
    std::snprintf(buf, sizeof buf, " %s %u/%.2f", name, static_cast<unsigned>(flags & 1u), static_cast<double>(alpha));
    return buf;
}
// One line per page shown (+ or -) while the world runs, kProbeSettleUs after the page settled: the open guesses for
// the still on every page but System (reports/fix-owner8-pause-live-2.md): (1) the game shows a held picture pane again
// every frame on that page (count per row since the page came), (2) PlusMenu_00's P_3DFade_01/02 (drawing
// C_3DFade_00/01's captures) stay over the world, (3) the pouch display type there (steady, not at the page flip).
void ProbePage(void* ctx, std::uint64_t now_us) {
    const std::int32_t key = PageKey();
    if (key != g_episode.probe_key) {
        g_episode.probe_key = key;
        g_episode.probe_since_us = now_us;
        g_episode.probe_said = false;
        g_reshown_count.fill(0);
        return;
    }
    if (g_episode.probe_said || now_us < g_episode.probe_since_us + kProbeSettleUs) return;
    g_episode.probe_said = true;
    std::string again;
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if (g_reshown_count[i] == 0) continue;
        again += std::string(again.empty() ? "" : " ") + kPictureScreens[kPicturePanes[i].screen].name + "/" +
                 kPicturePanes[i].pane + " x" + std::to_string(g_reshown_count[i]);
    }
    char away[16];
    std::snprintf(away, sizeof away, "0x%x", static_cast<unsigned>(g_moved));
    // (cause 1's read: the render mode the model's view runs in on this page; reads only)
    const std::uint64_t got = Read64(Base() + kRenderModeGot);
    const std::uint64_t rm = got != 0 ? Read64(got) : 0;
    std::uint8_t mode[2] = {0xff, 0xff};
    const bool mode_ok = rm != 0 && Read(rm + kRenderModeNow, &mode[0], 1) && Read(rm + kRenderModeAsk, &mode[1], 1);
    char render[32] = "?";
    if (mode_ok) std::snprintf(render, sizeof render, "%u (asked %u)", mode[0], mode[1]);
    SayLine(std::string("coop: pause world: probe: ") + (key >= 100 ? "- category " + std::to_string(key - 100)
                                                                     : "+ page " + std::to_string(key)) +
            " steady" + PlusLook(ctx) + ", shown again by the game: " + (again.empty() ? std::string("none") : again) +
            ";" + PaneLook(ctx, 5, "P_3DFade_01") + PaneLook(ctx, 5, "P_3DFade_02") + PaneLook(ctx, 5, "C_3DFade_00") +
            PaneLook(ctx, 0, "P_Capture_00") + PaneLook(ctx, 0, "C_Capture_00") + "; held away " + away + "; render mode " + render);
}

// This update's picture (PicturePlan, design-pause-live-world). false + `why`: a read or call failed (the caller falls
// back). Order: screens read (cache) -> rows no longer ours forgotten -> layer read (no menu kind) -> plan -> restore ->
// layer on (menu kinds) -> hide.
bool Picture(void* ctx, bool world_runs, MenuKind kind, std::string& why) {
    const bool can = CanPicture();
    const bool menu_front = BackdropScreens(kind) != 0;
    const bool may_live = can && ((world_runs && menu_front) || g_free);
    ScreensNow now;
    ScreenGame game;
    if (can && (g_watch || g_hidden != 0)) {
        g_picture_used = true;
        game = Game(ctx);
        // (a lookup, the game's call, only while a row may go live, or for a row we hold: never under a held world)
        const auto all = static_cast<ScreenSet>((1u << kPictureScreens.size()) - 1u);
        now = ReadScreens(g_cache, game, UiMgr(), NowUs(), may_live ? all : ScreensOf(g_hidden));
        for (std::size_t s = 0; s < kPictureScreens.size(); ++s) {
            if ((now.missing >> s) & 1u) {
                Log(std::string("coop: pause world: ") + kPictureScreens[s].name +
                    " not found by its name hash: its rows skipped (said once a session)");
            }
        }
        for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
            const std::size_t s = kPicturePanes[i].screen;
            if (((g_hidden >> i) & 1u) == 0) continue;
            if (((now.dropped >> s) & 1u) || (((now.valid >> s) & 1u) && g_cache.slots[s].layout != g_hidden_layout[i])) {
                ForgetRow(i);   // (counts as not hidden: hidden again below on the new pane if still wanted)
            }
        }
    }
    int layer_reads = -1;
    if (may_live && !menu_front && now.open != 0) {   // (design C2: a READ, never LayerVisible's write)
        if (g_layer == 0) g_layer = FindMenuLayer(ctx);
        std::uint16_t flags = 0;
        if (g_layer != 0 && Read(g_layer + kLayerFlags, &flags, sizeof flags)) layer_reads = flags & 1;
    }
    const PictureOut plan = PicturePlan(PictureIn{world_runs, kind, g_free, layer_reads, now.open, g_hidden, false});
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if ((plan.restore >> i) & 1u) RestoreRow(ctx, i, now, game);
    }
    g_hidden_state.store(g_hidden, std::memory_order_relaxed);
    // Phase 2's check of its read (the Equipment fills' visible bit is ours, the game moves only their alpha): a row we
    // hold whose pane reads visible again was shown by the game; hidden again, said once a session per row. Only on a
    // screen read this update whose layout is the one we hid on (a read per held row, a game call only on a flip).
    if (CanPicture()) {
        for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
            const std::size_t s = kPicturePanes[i].screen;
            if (((g_hidden >> i) & 1u) == 0 || ((plan.hide >> i) & 1u) || ((now.valid >> s) & 1u) == 0) continue;
            if (g_hidden_pane[i] == 0 || g_cache.slots[s].layout != g_hidden_layout[i]) continue;
            // (cause 2: a moved row's place is checked EVERY update too: placed again by the game = held away again
            // from its new own x; a hold that could not be made is tried again here)
            if (kPicturePanes[i].moved) {
                float x = 0.0f;
                if (((g_moved >> i) & 1u) == 0 || (Read(g_hidden_pane[i] + kPaneOwnX, &x, sizeof x) && x != g_held_x[i])) {
                    g_moved = static_cast<PaneSet>(g_moved & ~(1u << i));
                    HoldAway(ctx, i, g_hidden_pane[i]);
                }
            }
            std::uint8_t flags = 0;
            if (!Read(g_hidden_pane[i] + kPaneFlags, &flags, 1) || (flags & 1u) == 0) continue;
            ++g_reshown_count[i];
            if (((g_reshown_said >> i) & 1u) == 0) {
                g_reshown_said = static_cast<PaneSet>(g_reshown_said | (1u << i));
                Log(std::string("coop: pause world: ") + kPictureScreens[s].name + " " + kPicturePanes[i].pane +
                    ": the game showed it again: hidden again (said once a session)");
            }
            if (!Call2(ctx, Base() + kSetPaneVisible, g_hidden_pane[i], 0)) {
                why = std::string(kPicturePanes[i].pane) + " could not be hidden again";
                return false;
            }
        }
    }
    if (plan.layer_on || plan.hide != 0) {
        if (!can) {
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
        for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
            if (((plan.hide >> i) & 1u) == 0) continue;
            const PicturePane& row = kPicturePanes[i];
            const PictureScreen& screen = kPictureScreens[row.screen];
            const std::uint64_t pane = ((now.valid >> row.screen) & 1u) ? PaneOf(g_cache, game, i) : 0;
            if (pane == 0) {
                if (row.essential) {
                    why = std::string(screen.name) + " " + row.pane + " not found";
                    return false;   // (never hide a pane we did not find)
                }
                if (((g_row_skipped >> i) & 1u) == 0) {
                    g_row_skipped = static_cast<PaneSet>(g_row_skipped | (1u << i));
                    Log(std::string("coop: pause world: ") + screen.name + " " + row.pane +
                        " not found: skipped, the other rows work (said once a session)");
                }
                continue;
            }
            if (!Call2(ctx, Base() + kSetPaneVisible, pane, 0)) {
                why = std::string(row.pane) + " could not be hidden";
                return false;
            }
            g_hidden = static_cast<PaneSet>(g_hidden | (1u << i));
            g_hidden_pane[i] = pane;
            g_hidden_layout[i] = g_cache.slots[row.screen].layout;
            if (row.moved) HoldAway(ctx, i, pane);   // (not held = the visible bit alone; tried again next update)
            std::string& hid = screen.backdrop_of != MenuKind::kNone ? g_episode.hid : g_lone[row.screen].hid;
            hid += std::string(hid.empty() ? "" : " ") + row.pane;
        }
        g_hidden_state.store(g_hidden, std::memory_order_relaxed);
    }
    // The lines per open of the screens with no menu kind of their own (design minor): at the first update a row of
    // it is hidden, or at its close if none ever was.
    if (g_watch) {
        for (std::size_t s = 0; s < kPictureScreens.size(); ++s) {
            if (kPictureScreens[s].backdrop_of != MenuKind::kNone || kPictureScreens[s].with != MenuKind::kNone) continue;
            const auto rows = RowsOf(static_cast<ScreenSet>(1u << s));
            const bool open = (now.open & rows) != 0;
            LoneOpen& lo = g_lone[s];
            if (open && !lo.open) {
                const std::string hid = lo.hid;   // (rows hidden this very update, before the open was seen)
                lo = LoneOpen{};
                lo.open = true, lo.hid = hid;
            }
            const std::string head = std::string("coop: pause world: ") + kPictureScreens[s].name + " open: kind ";
            if (open) {
                lo.kind = kind, lo.world_runs = world_runs, lo.held = !g_free, lo.layer = layer_reads;
                lo.input_off = InputOff(world_runs, kind, g_hidden != 0);
                lo.holds = HeldKeys();
                if (!lo.said && (g_hidden & rows) != 0) {
                    lo.said = true;
                    SayLine(head + MenuName(lo.kind) + ", world_runs " + (lo.world_runs ? "1" : "0") + ", holds " +
                            lo.holds + ", layer read " + (lo.layer < 0 ? std::string("?") : std::to_string(lo.layer)) +
                            ", hid " + lo.hid + ", input_off " + (lo.input_off ? "1" : "0"));
                }
            } else if (lo.open) {
                if (!lo.said) {
                    SayLine(head + MenuName(lo.kind) + ", world_runs " + (lo.world_runs ? "1" : "0") + ", holds " +
                            lo.holds + ", layer read " + (lo.layer < 0 ? std::string("?") : std::to_string(lo.layer)) +
                            ", hid none | kept (" + (lo.held ? "world held" : lo.layer != 1 ? "layer hidden" : "not live") +
                            "), input_off " + (lo.input_off ? "1" : "0"));
                }
                lo = LoneOpen{};
            }
        }
    }
    return true;
}

// A menu kind's line, once per open (design-pause-live-world G5; the + menu adds its page, C1).
// The rows we hold hidden on the screens in `screens`, by name ("none" if none).
std::string HiddenOn(ScreenSet screens) {
    std::string out;
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if (((g_hidden >> i) & 1u) == 0 || ((screens >> kPicturePanes[i].screen) & 1u) == 0) continue;
        out += std::string(out.empty() ? "" : " ") + kPictureScreens[kPicturePanes[i].screen].name + "/" +
               kPicturePanes[i].pane;
    }
    return out.empty() ? std::string("none") : out;
}

void SayEpisode(void* ctx, MenuKind kind, bool world_runs) {
    if (kind == MenuKind::kNone) return;
    if (g_episode.said) {
        // (phase 2: the + menu's page changes while the world runs, one line each: which page, what we hold hidden on
        // MenuBG_00 / PlusMenu_00; the owner's look at the Equipment page goes with it)
        if (kind != MenuKind::kMenu || !world_runs) return;
        ProbePage(ctx, NowUs());
        const std::int32_t page = PlusPage();
        if (page == g_episode.page) return;
        g_episode.page = page;
        SayLine(std::string("coop: pause world: menu page change") + PlusLook(ctx) + ", hid " +
                HiddenOn(static_cast<ScreenSet>(BackdropScreens(kind) | WithScreens(kind))));
        return;
    }
    g_episode.said = true;
    if (kind == MenuKind::kMenu) {
        g_episode.page = PlusPage();
        if (world_runs) ProbePage(ctx, NowUs());
    }
    SayLine(std::string("coop: pause world: ") + MenuName(kind) + " up: holds " +
            (g_episode.holds.empty() ? std::string("none") : g_episode.holds) + ", released " +
            std::to_string(g_episode.released) + ", world_runs " + (world_runs ? "1" : "0") + ", layer " +
            std::to_string(g_episode.layer_before) + "->" + std::to_string(g_episode.layer_after) + ", hid " +
            (g_episode.hid.empty() ? std::string("none") : g_episode.hid) +
            (kind == MenuKind::kMenu ? PlusLook(ctx) : std::string()));
}

// The session's picture state goes (kIdle: the session ended or the host turned it off), after the restore.
void ResetPictureSession() {
    if (!std::exchange(g_picture_used, false)) return;
    g_cache = ScreenCache{};
    g_lone = {};
    g_row_skipped = 0, g_open_lines = 0, g_more_said = false, g_layer = 0, g_reshown_said = 0, g_moved = 0;
    g_reshown_count.fill(0);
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
        g_free = g_watch = false;   // (the fallback: every row shown again, nothing watched)
        g_world_runs.store(false);
        std::string ignored;
        Picture(ctx, false, kind, ignored);
    }
    if (runs && g_world_runs.load()) SayEpisode(ctx, kind, true);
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
    g_free = g_watch = false;   // (set for the picture only at the normal end below, after the release)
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
        const bool tail = InTail(g_last_menu_us, now_us);
        // (fix-emerald-menu-stuck-0141: a menu an event opened keeps the game's pause: EventMenuNow)
        if (const bool event_menu = EventMenuNow(g_event_menu, menu, tail, menu_up && EventSessionNow());
            event_menu != g_event_menu) {
            g_event_menu = event_menu;
            Log(event_menu ? std::string("coop: pause world: a menu an event opened (") + MenuName(menu) +
                                 "; the Kokiri Emerald's Key Items, #emerald): its pause is the game's, nothing let go"
                           : std::string("coop: pause world: the event's menu is gone: menus let their holds go again"));
        }
        const MenuGate gate = GateFor(menu, tail, g_event_menu);
        const bool in_force = CoopPauseWorldMode::InForce();
        if (menu != g_kind) {
            // (the menu shut or changed: its line, if the world never ran under it; a new menu looks its layer up anew)
            if (in_force && g_kind != MenuKind::kNone) SayEpisode(ctx, g_kind, false);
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
            g_let_go = false, g_failed = false, g_fallback_logged = false, g_release_logged = false;
            g_other = {};
            Follow(ctx, false, menu);
            if (g_hidden == 0) ResetPictureSession();   // (after the restore: the next session resolves anew)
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
        // (order inside one update, design phase 1: release -> WorldRuns again -> the picture; design-pause-live-world:
        // a screen with no menu kind follows WorldFree, the world free after the release)
        g_free = !g_failed && WorldFree(s);
        g_watch = s.ok;
        g_held_n = 0;
        for (const Hold& h : s.held) {
            if (g_held_n < g_held_keys.size()) g_held_keys[g_held_n++] = h.key;
        }
        Follow(ctx, menu_up && g_let_go && WorldFree(s), menu);
    } catch (...) {
        g_failed = true;
        g_free = g_watch = false;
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
    // (design-pause-live-world C2 / review B2: a row we hold hidden over the live world, from the atomic, while fresh)
    const bool picture_live = g_hidden_state.load(std::memory_order_relaxed) != 0 &&
                              Fresh(g_last_us.load(std::memory_order_relaxed), NowUs());
    return InputOff(WorldRuns(), g_runs_kind.load(std::memory_order_relaxed), picture_live);
}

bool RefuseMapChangeNow(std::string_view event_name) noexcept {
    return RefuseMapChangeUnderMenu(event_name, WorldRuns());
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
