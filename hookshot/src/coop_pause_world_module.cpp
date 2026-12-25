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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "coop_pause_world_mode.h"
#include "hos_coop_api.h"

namespace CoopPauseWorld {
namespace {

const HosCoopApi* g_api = nullptr;
std::atomic<bool> g_listed{false};
std::atomic<std::int64_t> g_release{-1};   // the hold index a test asked to release, -1 none
std::atomic<bool> g_world_runs{false};     // WorldRuns
std::atomic<MenuKind> g_front_kind{MenuKind::kNone};  // the menu kind the last OnScreen saw in front (CameraInputOff)
std::atomic<MenuKind> g_runs_kind{MenuKind::kNone};   // the menu kind Follow last saw (OurInputOff)
std::atomic<bool> g_forms_live{false};     // design-pause-run phase 2: FormsInputOff at the last Follow (OurInputOff)
std::atomic<bool> g_menu_up{false};        // OnScreen's menu_up last time (state `menu_up`, for the test)
std::atomic<std::uint64_t> g_last_us{0};   // the last OnScreen (steady clock): WorldRuns only while it is Fresh
std::atomic<std::uint64_t> g_frame{0};     // the game's frames (NoteFrame)
std::atomic<std::uint64_t> g_last_frame{0};   // g_frame at the last OnScreen
// Row 462 (design-fix-462b): OnScreen's turn. Patch 0030 calls hos_coop_game_screen for every menu screen's update, on
// several of the game's worker threads at once; every plain global below is read and written only by the thread that
// has the turn. Taken with try_to_lock (a second caller skips, never waits: our game calls inside a turn take the
// game's own locks); a call nested on the same thread skips before the mutex is touched.
std::mutex g_turn_mutex;
thread_local bool t_in_turn = false;
std::atomic<bool> g_skip_said{false};      // the skip's line, once a process
// The last OnScreen is recent, in time or in the game's frames. Any thread.
bool ScreensFresh(std::uint64_t now_us) {
    return Fresh(g_last_us.load(std::memory_order_relaxed), now_us) ||
           FreshByFrames(g_last_frame.load(std::memory_order_relaxed), g_frame.load(std::memory_order_relaxed));
}
bool g_let_go = false;                     // a menu hold let go since the menu last came up (the game's thread)
bool g_was_up = false;
std::uint64_t g_last_menu_us = 0;          // the last update with a menu kind in front (PostGamePause's tail, InTail)
bool g_event_menu = false;                 // fix-emerald-menu-stuck-0141: the menu in front is an event's (EventMenuNow)
// fix-title-stuck-session-world-0144: the hold at System's question (TitleHold; the game's thread, the turn). The
// question's and the pages' updates come from coop_pause_tab_module.cpp (QuestionSeen, PagesSeen), on any thread.
TitleHold g_title;
std::uint64_t g_q_start_seen = 0;          // the question g_title knows (its first update's time)
std::atomic<std::uint64_t> g_q_last_us{0}, g_q_start_us{0};   // System's question: its last update, its first
std::atomic<std::uint64_t> g_pages_us{0};  // the + menu's pages: their last update, state and page
std::atomic<int> g_pages_state{-1}, g_pages_page{-1};
std::atomic<bool> g_hold_live{false};      // in force and not fallen back at the last update (HoldPending)
std::atomic<bool> g_hold_on{false};        // the latch at the last update (OurInputOff, the phase 0 line)
// fix-title-stuck-root-0144: the wait's start each applies to (the question's first update, or the latch's start at the
// System page: PendingStart), the latch's start, and what the phase 0 answer line reads (any thread)
std::atomic<std::uint64_t> g_hold_held_for{0}, g_hold_failed_for{0};
std::atomic<bool> g_hold_taken{false};
std::atomic<std::uint64_t> g_latch_start_us{0};
// fix-title-stuck-black-0144: the answer to the question g_answer_q (its first update's time) as AnswerSeen gave it
std::atomic<std::uint8_t> g_answer{0};
std::atomic<std::uint64_t> g_answer_q{0};
// fix-title-cancel-hold-flaps-0144: answers AnswerSeen stored (any thread); the question spent by a No (or a yes whose
// menu stayed open) and the answer count then (the game's thread): QuestionSpent
std::atomic<std::uint32_t> g_answer_n{0};   // (A presses only, review-0144-jq: a B never opens a question again)
// (atomic: TitleHoldPending reads them on the pad's thread, fix-title-save-and-fade-0144 item 2)
std::atomic<std::uint64_t> g_no_q{0};
std::atomic<std::uint32_t> g_no_answers{0};
std::atomic<bool> g_let_go_pub{false};     // g_let_go at the last update (MenuLetGo)
// fix-title-save-yes-world-stopped-0144: the latch went off because the + menu was gone (no No, no page left): when;
// a fresh + menu within kTripMaxUs with no title / drive / trip end since is the game's reopen (a Save's yes): its page
// is spent at once (the game's thread)
std::uint64_t g_gone_held_us = 0;
std::atomic<std::uint64_t> g_pages_open_us{0};   // (review-0144-ki: the last pages read in state 0 / 1, any thread)
std::uint64_t g_prev_update_us = 0;        // our last update (the question live = updated since)
std::atomic<bool> g_trip_over_pending{false};   // TripOver could not take the turn: the next update does it
bool g_forgot_now = false;                 // a picture row was forgotten (a new pane: the menu made anew / closing)
bool g_hold_picture_off = false;           // the held picture failed while the menu closed: not kept until MenuUp
bool g_closing_fail_said = false;          // (that line once a menu)
bool g_page_spent = false;                 // the System page's question was answered No: the page asks no more until left
bool g_q_in_latch = false;                 // a question was up under this latch
std::array<std::atomic<std::uint32_t>, TitleHold::kKeys> g_let_pub{};
std::atomic<std::size_t> g_let_pub_n{0};
std::array<std::atomic<std::uint32_t>, 8> g_held_pub{};
std::atomic<std::size_t> g_held_pub_n{0};
std::atomic<std::uint64_t> g_held_since_pub{0};
std::atomic<int> g_made_pub{-1};
// item 4: the reads at the update a menu kind went away, said if the same menu comes back inside the tail (once a menu)
struct NoneReads {
    int strip_state = -1;
    std::int64_t strip_ago_ms = -1;
    bool menu_open = false;
    int pages_state = -1;
    std::int64_t pages_ago_ms = -1;
};
NoneReads g_none_reads;
bool g_none_said = false;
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

// The clock every time rule here reads; unit tests hand their own (SetClockForTest) so they step time themselves
// instead of sleeping past a margin. The game never sets it: the steady clock, as before.
std::atomic<std::uint64_t (*)()> g_clock_for_test{nullptr};

std::uint64_t NowUs() {
    if (const auto clock = g_clock_for_test.load(std::memory_order_relaxed)) return clock();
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

std::string Hex32(std::uint32_t v) {
    char b[12];
    std::snprintf(b, sizeof b, "%x", v);
    return b;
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
    g_forgot_now = true;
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
                lo.input_off = InputOff(world_runs, kind, g_hidden != 0) || FormsInputOff(kind, g_free);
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

// design-pause-run phase 2, the guess's log line: the forms swap strip is read as taking no hold (its screen is a
// UISimpleInfoScreen, opened by vtable slot 5 with no pause call: coop_form_swap_screen.h). The menu holds held at this
// update are named, so a hold that comes with the strip shows here (and the world stays held: nothing is let go).
std::string FormsHolds() {
    std::string keys;
    for (std::size_t i = 0; i < g_held_n; ++i) {
        if (!IsMenuHold(g_held_keys[i])) continue;
        char key[16];
        std::snprintf(key, sizeof key, "0x%x", g_held_keys[i]);
        keys += std::string(keys.empty() ? "" : " ") + key;
    }
    return ", menu holds held " + (keys.empty() ? std::string("none") : keys) + " (the strip takes none)";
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
            (kind == MenuKind::kMenu ? PlusLook(ctx) : std::string()) +
            (kind == MenuKind::kForms ? FormsHolds() : std::string()));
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
// `hold_picture` (fix-title-stuck-session-world-0144): the world held at System's question after it ran: the picture
// stays as while it ran (panes hidden, the layer on: a still, sharp world behind the dialog), WorldRuns false.
// fix-title-stuck-black-0144 item 5: a picture that fails while the menu closes (no menu kind, pages state 3, or a row
// whose pane was made anew) is restored and is no session failure; g_failed stays for one with the menu open.
void Follow(void* ctx, bool runs, MenuKind kind, bool hold_picture = false) {
    g_runs_kind.store(kind);
    g_world_runs.store(runs);
    std::string why;
    g_forgot_now = false;
    if (!Picture(ctx, runs || hold_picture, kind, why)) {
        const bool closing = kind == MenuKind::kNone || g_forgot_now ||
                             (Within(g_pages_us.load(), NowUs(), kQuestionUs) && g_pages_state.load() == 3);
        if (closing) {
            g_free = g_watch = false;
            g_world_runs.store(false);
            g_hold_picture_off = true;
            std::string ignored;
            Picture(ctx, false, kind, ignored);
            if (!std::exchange(g_closing_fail_said, true)) {
                Log("coop: pause world: the live picture: " + why +
                    " while the menu closes: restored, no fallback (said once a menu)");
            }
            g_forms_live.store(FormsInputOff(kind, g_free));
            return;
        }
        g_failed = true;
        LogFallback("the live picture: " + why);
        g_free = g_watch = false;   // (the fallback: every row shown again, nothing watched)
        g_world_runs.store(false);
        std::string ignored;
        Picture(ctx, false, kind, ignored);
    }
    if (runs && g_world_runs.load()) SayEpisode(ctx, kind, true);
    // design-pause-run phase 2: the forms swap strip, on every path (the drops come with g_free false)
    g_forms_live.store(FormsInputOff(kind, g_free));
    if (g_forms_live.load()) SayEpisode(ctx, kind, true);
}

// fix-title-stuck-black-0144 item 3: every hold we took back at System's question and the manager still holds, let go
// now (one release each), before our state is forgotten. Not readable or not callable: kept for a later path.
void GiveBackAll(void* ctx, const std::string& why) {
    if (g_title.TakenCount() == 0 || !CanCall()) return;
    Snapshot s = Take(Read, Base());
    while (s.ok) {
        const std::uint32_t key = g_title.GiveBack(s);
        if (key == 0) break;
        for (const Hold& h : s.held) {
            if (h.key != key) continue;
            Log("coop: pause world: the hold taken back at System's question (key 0x" + Hex32(key) +
                ") is still held, " + why + ": let go");
            Release(ctx, s, h.index, "taken hold", false);
            break;
        }
        s = Take(Read, Base());
    }
}

// The game's own take of a hold (count 0 -> 1 and its notify), through the api (TakeBack).
TakeIo IoFor(void* ctx) {
    TakeIo io;
    io.read = Read;
    io.cas = [](std::uint64_t at, std::uint32_t expected, std::uint32_t desired, std::uint32_t* seen) {
        return g_api->cas32(at, expected, desired, seen) != 0;
    };
    io.notify = [ctx](std::uint64_t fn, std::uint64_t sub, std::uint32_t key, std::uint32_t value) {
        HosCoopCall k{};
        k.function = fn;
        k.x[0] = sub, k.x[1] = key, k.x[2] = value;
        std::uint64_t r = 0;
        return g_api->call(ctx, &k, &r) != 0;
    };
    return io;
}

// fix-join-inside-black-0152: the setting off (the session ended) or fallen back: menus pause as the game made them, the
// one open now too. Its open hold we let go is put back while it is open (TitleHold::OwedToMenu), and a hold we took back
// at System's question stays with it: both go at the menu's own close; what is left then After gives back, and a yes
// already given keeps its hold to the title. True: nothing of a menu is left to look after.
bool SettleMenu(void* ctx, MenuKind menu, bool tail, const Reads& reads, bool yes, std::uint64_t now_us, const char* why) {
    if (g_title.LetCount() == 0 && g_title.TakenCount() == 0) return true;   // (solo, co-op idle: nothing read)
    if (!CanCall()) return true;
    Snapshot s = Take(Read, Base());
    if (!s.ok) return false;
    const bool menu_up = MenuLetsGo(menu);
    // (the tab strip shows on every page of the + and the - menu; its state 2 = open, 3 = closing)
    const bool open = menu == MenuKind::kMenu && reads.strip_state == 2 && reads.strip_ago_ms >= 0 &&
                      reads.strip_ago_ms * 1000 <= static_cast<std::int64_t>(kQuestionUs);
    if (yes && menu_up) g_title.AnsweredYes();
    if (const std::uint32_t key = open ? g_title.OwedToMenu(s) : 0; key != 0) {
        const TakeResult t = TakeBack(IoFor(ctx), s, key, why);
        g_title.PutBackToMenu(t.took == Took::kYes, t.took == Took::kFailed);
        if (!t.line.empty()) Log(t.line);
        s = Take(Read, Base());
    }
    if (open) g_title.MenuKeeps(s, now_us);
    TitleHold::AfterIn after;
    after.menu_up = menu_up, after.drive_phase = reads.drive_phase, after.title_up = reads.title_up;
    after.yes_side = g_title.YesGiven(), after.now_us = now_us;
    if (const std::uint32_t left = g_title.After(s, after); left != 0) {
        for (const Hold& h : s.held) {
            if (h.key != left) continue;
            Log("coop: pause world: the hold taken back (key 0x" + Hex32(left) + ") is still held, the menu gone (" + why +
                "): let go");
            Release(ctx, s, h.index, "taken hold", false);
            break;
        }
    }
    return !menu_up && !tail && g_title.TakenCount() == 0;
}

// item 4, inside the turn: the title screen is made, the trip is over.
void TripOverInTurn(void* ctx) {
    g_gone_held_us = 0;   // (fix-title-save-yes-world-stopped-3-0144: the trip over: the next + menu is a new one)
    if (g_title.TakenCount() == 0 && !g_title.On()) return;
    const bool was_on = g_title.On();
    GiveBackAll(ctx, "the trip over (the title is up)");
    g_title.Idle();
    g_hold_on = false, g_hold_taken = g_title.TakenCount() != 0;
    g_latch_start_us = 0, g_page_spent = false, g_q_in_latch = false, g_no_q = 0, g_gone_held_us = 0;
    if (was_on) Log("coop: pause world: title hold off (the trip over: the title screen is made)");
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

namespace {
// The wait's start (HoldPending): the question's first update while it is up, else the latch's start (the System page).
std::uint64_t PendingStart(bool question_up) {
    return question_up ? g_q_start_us.load() : g_latch_start_us.load();
}
}  // namespace

void OnScreen(void* ctx, MenuKind (*kind_now)(), Reads (*reads_now)()) noexcept {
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
    Reads reads;
    try {
        if (reads_now != nullptr) reads = reads_now();
    } catch (...) {
        reads = Reads{};
    }
    // (design-pause-run phase 2: the forms swap strip lets nothing go and keeps no tail: MenuLetsGo)
    const bool menu_up = MenuLetsGo(menu);
    g_front_kind.store(menu, std::memory_order_relaxed);   // (fix-quickswitch-camera-0144: whatever the setting)
    g_free = g_watch = false;   // (set for the picture only at the normal end below, after the release)
    try {
        if (g_release.load(std::memory_order_relaxed) >= 0) {
            const std::int64_t index = g_release.exchange(-1);
            if (index >= 0 && CanCall()) {
                Release(ctx, Take(Read, Base()), static_cast<std::uint32_t>(index), "test release", false);
            }
        }
        if (g_trip_over_pending.exchange(false)) TripOverInTurn(ctx);   // (fix-title-stuck-black-0144 item 4)
        const std::uint64_t now_us = NowUs();
        g_menu_up.store(menu_up, std::memory_order_relaxed);
        g_last_us.store(now_us, std::memory_order_relaxed);
        g_last_frame.store(g_frame.load(std::memory_order_relaxed), std::memory_order_relaxed);
        const std::uint64_t last_menu_was = g_last_menu_us;   // (fix-title-stuck-root-0144 item 4: before this update)
        if (menu_up) g_last_menu_us = now_us;
        // (the gate: no menu kind in front, no hold goes but PostGamePause in its tail: LoadCheck once its load starts
        // pauses; the ocarina's notes are a menu kind, design-pause-run-v2 phase 1a)
        const bool tail = InTail(g_last_menu_us, now_us);
        // (item 4: a menu up after none for longer than the tail is a new menu; a shorter "no menu" read is the same one)
        const bool fresh_up = menu_up && !g_was_up && !InTail(last_menu_was, now_us);
        // (fix-emerald-menu-stuck-0141: a menu an event opened keeps the game's pause: EventMenuNow)
        if (const bool event_menu = EventMenuNow(g_event_menu, menu, tail, menu_up && EventSessionNow());
            event_menu != g_event_menu) {
            g_event_menu = event_menu;
            Log(event_menu ? std::string("coop: pause world: a menu an event opened (") + MenuName(menu) +
                                 "; the Kokiri Emerald's Key Items, #emerald): its pause is the game's, nothing let go"
                           : std::string("coop: pause world: the event's menu is gone: menus let their holds go again"));
        }
        const bool in_force = CoopPauseWorldMode::InForce();
        // fix-title-stuck-session-world-0144: System's question under the + menu holds the world (TitleHold)
        if (const std::uint64_t q = g_q_start_us.load(); q != g_q_start_seen) {
            g_q_start_seen = q;
            g_title.NewQuestion();
        }
        const std::uint64_t q_last = g_q_last_us.load();
        const bool question_up = Within(q_last, now_us, kQuestionUs);
        // (fix-title-stuck-black-0144 item 2: live = updated since our last update; its 400 ms tail alone asks nothing)
        const bool question_live = question_up && q_last > g_prev_update_us;
        g_prev_update_us = now_us;
        const bool pages_fresh = Within(g_pages_us.load(), now_us, kQuestionUs);
        const int pages_state = g_pages_state.load();
        const bool menu_open = pages_fresh && pages_state == 2;
        const bool pages_closing = pages_fresh && pages_state == 3;
        const bool system_page = menu_open && g_pages_page.load() == kSystemPageCategory;
        // (item 1: yes / No from the answer itself, AnswerSeen; a button not read: yes-side until the menu closes, No
        // after kNoAfterUs of state-2 pages past the question's last update)
        const std::uint32_t answers = g_answer_n.load();   // (before the answer: a press after it reads as new)
        // (review-0144-jq: an A on the spent question, Title Screen again inside its close fade, asks it anew as a NEW
        // question: its hold fresh, the answer waits until held and quiet, the 8 s cap from now (NewQuestion, start now);
        // that A's own answer, read off the fading window's focus (Cancel's: a No at once), is the reopen, not an answer:
        // it was stored for the old start, so the new one reads none)
        if (g_no_q != 0 && g_q_start_seen == g_no_q && answers != g_no_answers) {
            g_no_q = 0, g_q_start_us = now_us, g_q_start_seen = now_us, g_title.NewQuestion();
        }
        const Answer answer = g_q_start_seen != 0 && g_answer_q.load() == g_q_start_seen
                                  ? static_cast<Answer>(g_answer.load())
                                  : Answer::kNone;
        // (review-0144-jl: a yes whose menu stays open, no question up, is no trip (a Save): the latch goes as for No)
        const bool yes_stayed = g_title.On() && g_title.YesGiven() && menu_open && !question_up && q_last != 0 &&
                                now_us >= q_last && now_us - q_last >= kYesStaysOpenUs;
        if (yes_stayed) g_title.YesUndone(), g_page_spent = true, g_q_in_latch = false, g_no_q = g_q_start_seen, g_no_answers = answers;
        if (g_title.On() && question_up) g_q_in_latch = true;
        if (g_title.On() && g_q_in_latch && !g_title.YesGiven() && AnswerSaysYes(answer, pages_closing)) {
            g_title.AnsweredYes();
            Log(std::string("coop: pause world: System's question answered yes (") +
                (answer == Answer::kYes ? "its yes button" : "an A, the menu closing") +
                "): the world held until the menu is gone, no new hold taken");
        }
        const bool answered_no = g_q_in_latch && !g_title.YesGiven() &&
                                 AnswerSaysNo(answer, menu_open, now_us >= q_last ? now_us - q_last : 0);
        // (the System page left with no question open: the page's latch goes; never after a yes)
        const bool page_left = menu_open && !system_page && !question_up && !g_title.YesGiven();
        if ((menu_open && !system_page) || (!menu_up && !tail)) g_page_spent = false;
        if (answered_no) g_page_spent = true, g_q_in_latch = false, g_no_q = g_q_start_seen, g_no_answers = answers;
        // (fix-title-save-yes-world-stopped-0144, fix-title-save-and-fade-0144 item 1, -3: a + menu the game brings back
        // after closing it itself is the SAME menu and the same game pause, however long kind read none: the game's Save
        // keeps one pause over close -> save screen -> reopen, releases nothing at that close and takes no hold at the
        // reopen. Stamp: the + menu's pages closing (state 3), latch on or off, or the latch gone with the menu; no title,
        // no drive, no trip end since. Reopen: ONLY the pages opening again (state 0 / 1) within kTripMaxUs (ReopenSeen);
        // a kind edge never spends the stamp: the close fade's late kMenu read is not the reopen, keep-ip38-title 25169)
        if (reads.title_up || reads.drive_phase >= 1 || !TripPending(g_gone_held_us, now_us)) g_gone_held_us = 0;
        if (pages_closing && !reads.title_up && reads.drive_phase == 0) g_gone_held_us = now_us;
        // (review-0144-js, -3: the game's own close fade can read "no menu" for a moment and the + menu again, while its
        // pages still close (keep-ip34-title g 24655) or after they went quiet (keep-ip38-title 25169): that is the
        // closing menu, never a reopen (a Title Screen yes would lose its latch and takes mid-trip); the real reopen opens
        // the pages again (state 0 / 1))
        // (-3: while the stamp stands, a fresh + menu's edge changes nothing: keys and let-go state wait for the pages)
        const bool trip_pending = TripPending(g_gone_held_us, now_us);
        const bool reopen = ReopenSeen(g_gone_held_us, now_us, menu, pages_fresh, pages_state, g_pages_open_us.load());
        if (reopen) {
            g_page_spent = true;
            Log("coop: pause world: the + menu back within 20 s of its close under System's hold, no title: the game "
                "reopened the menu (no trip; a Save's yes): its holds go again");
            // (our takes go now: the game holds nothing for this menu; a yes seen kept them for a trip there is not)
            GiveBackAll(ctx, "the game reopened the menu (no trip)");
            g_hold_taken = g_title.TakenCount() != 0;
        }
        if (reopen) g_gone_held_us = 0;
        // (fix-title-cancel-hold-flaps-0144: the spent question's close fade asks nothing; a new question or press does)
        const bool question_asks = question_live && !QuestionSpent(g_q_start_seen, answers, g_no_q, g_no_answers);
        const bool open_for_ask = menu_open || (question_asks && menu == MenuKind::kMenu && pages_state == 2);
        // (one rule for both: a question asks while not spent; the page while not spent, once this menu had its release)
        const bool page_asks = kHoldAtSystemPage &&
                               PageAsks(g_page_spent, fresh_up, g_let_go, g_event_menu || reads.drive_phase >= 1);
        const bool asks = HoldAsks(page_asks, question_asks, system_page, open_for_ask);
        const bool live = in_force && !g_failed && CanCall();
        if (g_title.Latch(live, asks, menu, tail, answered_no || page_left || yes_stayed || reopen, g_world_runs.load())) {
            std::string keys;
            for (std::size_t i = 0; i < g_title.LetCount(); ++i) keys += " 0x" + Hex32(g_title.LetKey(i));
            g_latch_start_us = g_title.On() ? now_us : 0;
            if (!g_title.On()) g_q_in_latch = false;
            if (!g_title.On() && live && menu == MenuKind::kNone && !reads.title_up && reads.drive_phase == 0) {
                g_gone_held_us = now_us;   // (the menu gone under it, no title, no drive of ours)
            }
            // (item 6: the real reason)
            const std::string off_why =
                !in_force         ? std::string("the setting not in force")
                : !live           ? std::string("fallback: ") + (g_failed ? "a release failed" : "this exe cannot call the game's release")
                : reopen          ? std::string("the game reopened the menu (no trip; a Save's yes): its holds go again")
                : yes_stayed      ? std::string("answered yes, but the menu stayed open (no trip): its holds go again")
                : answered_no     ? std::string("answered No, the menu open: its holds go again")
                : g_title.YesGiven() ? std::string("answered yes: held until the menu is gone; the menu is gone")
                : menu == MenuKind::kMenu ? std::string("the System page left: its holds go again")
                : menu == MenuKind::kNone ? std::string("the menu gone")
                                          : std::string("another menu in front");
            Log(g_title.On() ? std::string("coop: pause world: System's ") + (question_asks ? "question" : "page") +
                                   " under the + menu: the world is held until it is answered (title hold on; world ran " +
                                   (g_title.Picture() ? "yes" : "no") + ", holds to take" + (keys.empty() ? " none" : keys) +
                                   ")"
                             : "coop: pause world: title hold off (" + off_why + ")");
        }
        g_hold_on.store(g_title.On());
        // (fix-title-stuck-root-0144 item 1: our to-title drive is solo's menu: from before its + press until it ends, no
        // menu hold is let go; it ended with the menu still open (gave up): the normal plan lets go again)
        const bool drive_on = reads.drive_phase >= 1;
        const MenuGate gate = GateFor(menu, tail, g_event_menu || g_title.On() || drive_on);
        // (item 4: the episode is kept through a "no menu" read shorter than the tail)
        const bool short_none = menu == MenuKind::kNone && tail && g_kind != MenuKind::kNone;
        // (a reopen: a new episode, so its 'menu up: ... world_runs 1' line is said, on the short-none way too)
        if ((menu != g_kind && !short_none) || (fresh_up && menu == g_kind && g_kind != MenuKind::kNone) || reopen) {
            // (the menu shut or changed: its line, if the world never ran under it; a new menu looks its layer up anew)
            if (in_force && g_kind != MenuKind::kNone) SayEpisode(ctx, g_kind, false);
            g_kind = menu;
            g_episode = Episode{};
            g_layer = 0;
        }
        if (menu_up != g_was_up) {
            g_was_up = menu_up;
            if (fresh_up) {
                // (a reopen keeps the let-go state: the same menu; a new menu learns it anew; while a trip's stamp stands
                // the pages decide which one it is, fix-title-save-yes-world-stopped-3-0144)
                if (!reopen && !trip_pending) g_let_go = false, g_title.MenuUp();
                g_none_said = false;
                g_hold_picture_off = false, g_closing_fail_said = false;   // (a hold taken before the menu read as up waits for it)
            } else if (menu_up) {
                // fix-title-stuck-root-0144 item 4: the same menu after a "no menu" read shorter than the tail: g_let_go, the
                // keys and the episode kept (one read named, once a menu: coop_hookshot.cpp's kind read)
                if ((g_let_go || g_title.LetCount() != 0) && !g_none_said) {
                    g_none_said = true;
                    const NoneReads& r = g_none_reads;
                    Log("coop: pause world: menu kind read none under the open menu (strip state " +
                        std::to_string(r.strip_state) + " seen " + std::to_string(r.strip_ago_ms) + " ms ago, menu_open " +
                        (r.menu_open ? "1" : "0") + ", pages state " + std::to_string(r.pages_state) + " seen " +
                        std::to_string(r.pages_ago_ms) + " ms ago): let-go state kept");
                }
            } else {
                const std::uint64_t pages_us = g_pages_us.load();
                g_none_reads = NoneReads{reads.strip_state, reads.strip_ago_ms, reads.menu_open, g_pages_state.load(),
                                         pages_us == 0 || pages_us > now_us
                                             ? std::int64_t{-1}
                                             : static_cast<std::int64_t>((now_us - pages_us) / 1000)};
            }
        }
        if (reopen) g_title.Reopened();
        Snapshot s = in_force ? Take(Read, Base()) : Snapshot{};
        if (reopen) {
            // (-3: the game took no hold at its reopen (its Save): the release this menu had still stands; it took one (a
            // player's new + within 20 s): that hold's own release sets it, never one update of 'runs' before it)
            g_let_go = g_title.LetCount() != 0 && s.ok && Releasable(s, gate) == nullptr;
        }
        if (in_force && s.ok) SayOtherHolds(s);
        // (fix-join-inside-black-0152: "nothing let go" is a held world only while something holds it. The + menu open on
        // System with no hold at all lost its own somewhere we did not see: taken as let go, so it is taken back)
        if (g_title.On() && asks && s.ok && s.held.empty() && g_title.LetCount() == 0) {
            g_title.LetGo(kMenuOpenHold);
            Log("coop: pause world: nothing holds the world under System's " + std::string(question_asks ? "question" : "page") +
                " and no let-go hold is known: the open menu's own is taken");
        }
        const std::uint32_t take_key = g_title.WantsTake(s, asks);
        switch (PlanFor(in_force, CanCall(), g_failed, s, gate, take_key != 0)) {
        case Plan::kIdle:
            // (the session ended or the host turned it off: the next session tries again and says its fallback again)
            g_let_go = false, g_failed = false, g_fallback_logged = false, g_release_logged = false, g_let_go_pub = false;
            g_other = {};
            // (item 3: nothing of ours is forgotten before the open menu has its hold back or is gone: SettleMenu)
            if (SettleMenu(ctx, menu, tail, reads, answer == Answer::kYes && question_up, now_us, "the session's setting off")) {
                g_title.Idle();
            }
            g_hold_on = false, g_hold_live = false, g_hold_taken = g_title.TakenCount() != 0;
            g_hold_picture_off = false, g_closing_fail_said = false;
            g_latch_start_us = 0, g_page_spent = false, g_q_in_latch = false, g_let_pub_n = 0, g_held_since_pub = 0;
            g_no_q = 0, g_gone_held_us = 0;
            Follow(ctx, false, menu);
            if (g_hidden == 0) ResetPictureSession();   // (after the restore: the next session resolves anew)
            return;
        case Plan::kFallback:
            LogFallback(!CanCall() ? std::string("this exe cannot call the game's release")
                        : g_failed ? std::string("a release failed")
                                   : "the pause manager cannot be read (" + s.why + ")");
            g_let_go = false, g_hold_live = false, g_let_go_pub = false;
            // (item 3: what we took is given back on this path too; the open menu pauses again: SettleMenu)
            SettleMenu(ctx, menu, tail, reads, answer == Answer::kYes && question_up, now_us, "fallback");
            g_hold_taken = g_title.TakenCount() != 0;
            Follow(ctx, false, menu);
            return;
        case Plan::kWait:
            break;
        case Plan::kTake: {
            // fix-title-stuck-session-world-0144: the hold this menu let go, taken back under System's question (once
            // per latch; the game's own release at the menu's close then finds 1 and lets it go: counts stay even)
            const TakeResult t = TakeBack(IoFor(ctx), s, take_key);
            g_title.Taken(take_key, t.took == Took::kYes, t.took == Took::kFailed);
            if (!t.line.empty()) Log(t.line);
            s = Take(Read, Base());
            break;
        }
        case Plan::kRelease: {
            // fix-trial-pick-nav-0144 (rc item 8): the Trial party's pause holds the world (GamePause, a menu key):
            // a menu opened under it lets nothing go until every player has picked (CoopPauseWorld::g_party_hold)
            if (g_party_hold.load(std::memory_order_acquire)) break;
            // Only the menu's own keys (kMenuHolds) under the gate, one release per screen update as the menu's own:
            // an event's or Game Over's hold is never touched, and the menu's release at its next state finds 0.
            const Hold* held = Releasable(s, gate);
            const std::uint32_t let_key = held->key;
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
                if (menu_up) ++g_episode.released, g_title.LetGo(let_key);   // (the hold a System question takes back)
            }
            s = Take(Read, Base());
            break;
        }
        }
        // (order inside one update, design phase 1: release -> WorldRuns again -> the picture; design-pause-live-world:
        // a screen with no menu kind follows WorldFree, the world free after the release)
        // (fix-title-stuck-root-0144 items 3 and 6: held and quiet under the latch; a hold we took stays ours until the
        // trip is over: the title up, our drive ended, or no drive and no title kTripMaxUs after the menu went)
        TitleHold::AfterIn after;
        after.world_runs = menu_up && g_let_go && WorldFree(s), after.menu_up = menu_up;
        after.made_lately = reads.made_lately, after.drive_phase = reads.drive_phase, after.title_up = reads.title_up;
        after.question_up = question_up, after.now_us = now_us;
        // (fix-title-hold-game-closed-menu-0144: only a yes keeps our takes past the menu: no answer or No gives them back)
        after.yes_side = g_title.YesGiven() || (g_q_in_latch && answer == Answer::kUnread);
        if (const std::uint32_t left = g_title.After(s, after); left != 0) {
            for (const Hold& h : s.held) {
                if (h.key != left) continue;
                Log("coop: pause world: the hold taken back at System's question (key 0x" + Hex32(left) +
                    ") is still held, the trip over (" +
                    (reads.title_up ? "the title is up" : reads.drive_phase == 0 ? "no title came" : "?") + "): let go");
                Release(ctx, s, h.index, "taken hold", false);
                break;
            }
            s = Take(Read, Base());
        }
        g_hold_live = true;
        {
            const std::uint64_t start = PendingStart(question_up);
            g_hold_held_for = g_title.HeldSeen() ? start : 0;
            g_hold_failed_for = g_title.Failed() ? start : 0;
            g_hold_taken = g_title.TakenCount() != 0;
            // (fixed-size loops: gcc 13 -O3 read past the arrays in the counted ones, -Werror=stringop-overflow)
            for (std::size_t i = 0; i < g_let_pub.size(); ++i) g_let_pub[i] = g_title.LetKey(i);
            g_let_pub_n = g_title.LetCount();
            g_held_since_pub = g_title.HeldSinceUs();
            g_made_pub = reads.made_lately;
        }
        g_free = !g_failed && WorldFree(s);
        g_watch = s.ok;
        g_held_n = 0;
        for (const Hold& h : s.held) {
            if (g_held_n < g_held_keys.size()) g_held_keys[g_held_n++] = h.key;
        }
        for (std::size_t i = 0; i < g_held_n; ++i) g_held_pub[i] = g_held_keys[i];
        g_held_pub_n = g_held_n;
        const bool runs = menu_up && g_let_go && WorldFree(s);
        g_let_go_pub = g_let_go;
        Follow(ctx, runs, menu, !runs && g_title.Picture() && !g_hold_picture_off);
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

void NoteFrame() noexcept {
    g_frame.fetch_add(1, std::memory_order_relaxed);
}

bool WorldRuns() noexcept {
    return g_world_runs.load(std::memory_order_relaxed) && ScreensFresh(NowUs());
}

bool OurInputOff() noexcept {
    // (design-pause-live-world C2 / review B2: a row we hold hidden over the live world, from the atomic, while fresh)
    // (fix-title-stuck-session-world-0144: under the hold at System's question too, as under the picture it keeps)
    const bool picture_live = (g_hidden_state.load(std::memory_order_relaxed) != 0 || g_hold_on.load()) &&
                              ScreensFresh(NowUs());
    // (design-pause-run phase 2: under the forms swap strip, while the world is free)
    const bool forms_live = g_forms_live.load(std::memory_order_relaxed) &&
                            ScreensFresh(NowUs());
    return InputOff(WorldRuns(), g_runs_kind.load(std::memory_order_relaxed), picture_live) || forms_live;
}

bool CameraInputOff() noexcept {
    return CameraOff(g_front_kind.load(std::memory_order_relaxed)) && ScreensFresh(NowUs());
}

bool RefuseMapChangeNow(std::string_view event_name) noexcept {
    return RefuseMapChangeUnderMenu(event_name, WorldRuns());
}

MenuKind RunsKind() noexcept {
    return g_runs_kind.load(std::memory_order_relaxed);
}

void QuestionSeen() noexcept {
    const std::uint64_t now = NowUs();
    if (!Within(g_q_last_us.exchange(now), now, kQuestionUs)) g_q_start_us = now;   // (a new question)
}

void PagesSeen(int state, int page) noexcept {
    g_pages_state = state, g_pages_page = page;
    g_pages_us = NowUs();
    if (state == 0 || state == 1) g_pages_open_us = g_pages_us.load();   // (review-0144-ki: a 0 -> 2 between two reads)
}

void AnswerSeen(Answer a, bool a_press) noexcept {
    const std::uint64_t q = g_q_start_us.load();
    if (q == 0 || a == Answer::kNone) return;
    // (a yes is final for its question: a B in the question's closing tail does not undo it)
    if (g_answer_q.load() == q && static_cast<Answer>(g_answer.load()) == Answer::kYes) return;
    g_answer = static_cast<std::uint8_t>(a);
    g_answer_q = q;
    if (a_press) g_answer_n.fetch_add(1);   // (fix-title-cancel-hold-flaps-0144: a new A press un-spends its question)
}

void TripOver(void* ctx) noexcept {
    try {
        if (t_in_turn) {   // (nested in one of our own calls: the turn's next update does it)
            g_trip_over_pending = true;
            return;
        }
        std::unique_lock turn(g_turn_mutex, std::defer_lock);
        for (int i = 0; i < 50 && !turn.try_lock(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!turn.owns_lock()) {
            g_trip_over_pending = true;   // (an update holds the turn: it does it next)
            return;
        }
        t_in_turn = true;
        try {
            TripOverInTurn(ctx);
        } catch (...) {
        }
        t_in_turn = false;
    } catch (...) {
    }
}

bool TitleHoldPending() noexcept {
    const std::uint64_t now = NowUs();
    const bool question_up = Within(g_q_last_us.load(), now, kQuestionUs);
    // (fix-title-stuck-root-0144: System's buttons wait too, under the latch the page started)
    const bool page_up = g_hold_on.load() && Within(g_pages_us.load(), now, kQuestionUs) && g_pages_state.load() == 2 &&
                         g_pages_page.load() == kSystemPageCategory;
    // (fix-title-save-and-fade-0144 item 2: a spent question with the latch off waits for nothing: QuestionWaits)
    const bool spent = QuestionSpent(g_q_start_us.load(), g_answer_n.load(), g_no_q.load(), g_no_answers.load());
    const bool q_waits = QuestionWaits(question_up, spent, g_hold_on.load());
    const bool under_menu = (q_waits || page_up) && g_front_kind.load(std::memory_order_relaxed) == MenuKind::kMenu &&
                            ScreensFresh(now);
    const std::uint64_t start = PendingStart(question_up);
    return HoldPending(g_hold_live.load(), under_menu, start != 0 && g_hold_held_for.load() == start,
                       start != 0 && g_hold_failed_for.load() == start, start != 0 && now >= start ? now - start : 0);
}

bool TitleHoldOn() noexcept {
    return g_hold_on.load();
}

bool MenuLetGo() noexcept {
    return g_let_go_pub.load();
}

bool TitleHoldTaken() noexcept {
    return g_hold_taken.load();
}

std::string TitleAnswerLine(int drive_phase) noexcept {
    try {
        const std::uint64_t now = NowUs();
        AnswerState a;
        a.let_n = std::min(g_let_pub_n.load(), a.let.size());
        static_assert(std::tuple_size_v<decltype(a.let)> == std::tuple_size_v<decltype(g_let_pub)>);
        static_assert(std::tuple_size_v<decltype(a.held)> == std::tuple_size_v<decltype(g_held_pub)>);
        for (std::size_t i = 0; i < a.let.size(); ++i) a.let[i] = i < a.let_n ? g_let_pub[i].load() : 0;
        a.held_n = std::min(g_held_pub_n.load(), a.held.size());
        for (std::size_t i = 0; i < a.held.size(); ++i) a.held[i] = i < a.held_n ? g_held_pub[i].load() : 0;
        const std::uint64_t since = g_held_since_pub.load();
        a.held_ms = since == 0 || since > now ? -1 : static_cast<std::int64_t>((now - since) / 1000);
        a.made = g_made_pub.load();
        a.drive_phase = drive_phase;
        const std::uint64_t start = PendingStart(Within(g_q_last_us.load(), now, kQuestionUs));
        const std::uint64_t waited = start != 0 && now >= start ? now - start : 0;
        a.waited_ms = waited / 1000;
        a.cap = waited >= kHoldPendingMaxUs && g_hold_held_for.load() != start;
        return AnswerLine(a);
    } catch (...) {
        return {};
    }
}

std::uint64_t QuestionStartUs() noexcept {
    return g_q_start_us.load();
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

void SetClockForTest(std::uint64_t (*now_us)()) noexcept { g_clock_for_test.store(now_us, std::memory_order_relaxed); }

}  // namespace CoopPauseWorld
