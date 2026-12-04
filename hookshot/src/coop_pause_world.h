// Row 299 (owner 2026-11-27): the world keeps running while a player's pause menu is open. Design and evidence:
// docs/pause-world.md. Phase 0 is this probe: reads only, test only.
//
// The game's pause is the PauseMgr's named holds (read from main 1.1.1, build e0f3ccfaf50065ae, 2026-11-27):
// - the manager: main+kPauseMgrSlot is a GOT slot holding the address of the global that holds the manager
//   (SeqOneShotRequestPause's run, main+0xd9aec0: `adrp x9; ldr x9, [x9, #0x6d8]; ldr x0, [x9]`, page 0x84cda000);
// - manager +0: u32 the number of holds, +8: -> the holds, kHoldSize bytes each, sorted by key (the run's binary search);
// - a hold: +8 u32 its key (the hash of its name, main+0x1739e0(name, 0); e.g. Game Over's "GameOverPause",
//   main+0x30310e0), +0x1c u32 how many hold it now (Request: ldadd +1; Release, main+0xdad2c0: cas -1, never below 0);
// - after the count moved, both call the manager's sub-object at +0x48 through its vtable's slot 0: (sub, key, 1 or 0);
// - manager +0x30..+0x3c: a 128-bit set, one bit per hold in force; a screen tests one hold's bit (its key looked up in
//   the manager's +0x40 table), e.g. main+0x2cf094..0x2cf0c4 tests 0x7bf055fc and 0x0778e566, never the menu's keys.
//
// Phase 1 (the host's "World runs in menus", coop_pause_world_mode.h; docs/pause-world.md "Phase 1"): while it is in
// force, each hold in kMenuHolds is let go with the game's own release at the next screen update while a menu is in
// front (MenuGate, PlanFor: a menu kind includes the ocarina's notes since design-pause-run-v2 phase 1a; the load
// check's same holds are kept outside a menu). Off (the host turned
// it off; solo, co-op idle): nothing is released. On by default since 2026-11-29 (owner), so every failure falls back
// to 0.12.0's menu pause (Plan::kFallback, logged once) instead of a half-run world. The probe's parts (the bridge's `state` member `pause_world`, the test step
// `menu hold release N`) stay, test only.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace CoopPauseWorld {

inline constexpr std::uint64_t kPauseMgrSlot = 0x4cba6d8;   // main+: GOT slot -> the global -> the manager
inline constexpr std::uint64_t kHolds = 0x8;                 // manager +: -> the holds
inline constexpr std::uint64_t kHoldSize = 0x20;
inline constexpr std::uint64_t kHoldKey = 0x8;               // hold +: u32 key
inline constexpr std::uint64_t kHoldCount = 0x1c;            // hold +: u32 how many hold it
inline constexpr std::uint64_t kNotify = 0x48;               // manager +: the sub-object called after a change
inline constexpr std::uint64_t kWords = 0x30;                // manager +: four u32 (the UI's test)
inline constexpr std::uint32_t kMostHolds = 512;             // a count above it is not a manager (a wrong read)

// The pause menu's own holds: one screen object keeps one of them by its state (+0x384), from its table at
// main+0x3f16804 {1: opening, 2: open, 3: shutting}; each key is asked and let go only there (main+0x33eb440,
// main+0x2d6880, main+0x33ec974, main+0x2d6840: an immediate scan of main's text finds no other use, and no bit test).
// 0xba597383 is the one phase 0's run saw while the + menu was open.
inline constexpr std::array<std::uint32_t, 3> kMenuHolds{0xb584333eu, 0xba597383u, 0x90ddf88bu};
constexpr bool IsMenuHold(std::uint32_t key) {
    for (const std::uint32_t k : kMenuHolds) {
        if (k == key) return true;
    }
    return false;
}

struct Hold {
    std::uint32_t index = 0;
    std::uint32_t key = 0;
    std::uint32_t count = 0;
    std::array<std::uint64_t, 4> raw{};   // the hold's 32 bytes as read (the probe: which word names it)
};

struct Snapshot {
    bool ok = false;
    std::string why;              // when not ok
    std::uint64_t manager = 0;
    std::uint32_t holds = 0;      // how many the manager has
    std::array<std::uint32_t, 4> words{};
    std::vector<Hold> held;       // the holds with a count above 0
};

// (address, out, size) -> read; the module gives CoopRuntime::Read, the unit test a map.
using ReadFn = std::function<bool(std::uint64_t, void*, std::size_t)>;

Snapshot Take(const ReadFn& read, std::uint64_t main_base);
// The first held hold that is the menu's own (kMenuHolds), if any: the one to let go now.
const Hold* MenuHeld(const Snapshot& s);
// Nothing holds the world (no hold with a count above 0): the menu's hold let go and no event's, Game Over's or other
// menu's in force.
inline bool WorldFree(const Snapshot& s) { return s.ok && s.held.empty(); }

// The release is gated on a menu (design-pause-run Changes 2026-12-03): the same three holds are also taken by the
// ocarina's (Sequence OcarinaPauseOn) and the load check's (Sequence LoadCheck) sequences. PreGamePause / GamePause go
// only while a menu kind is in front; PostGamePause (the closing state, taken as the menu goes down) also for kTailUs
// after a menu kind was last in front; otherwise nothing goes. design-pause-run-v2 phase 1a (owner 2026-12-03: nothing
// pauses in multiplayer): the ocarina's notes screen is a menu kind (MenuKind::kOcarina), so in a session its holds go
// too; the load check stays the game's outside a menu (no menu kind is in front once its load starts; inside the +
// menu's System page the + menu is in front and the world runs behind the dialog, design-pause-run-v2 4.4).
inline constexpr std::uint32_t kPostGamePause = 0x90ddf88bu;
inline constexpr std::uint64_t kTailUs = 1000000;
struct MenuGate {
    bool menu_up = false;   // a menu kind is in front at this screen update
    bool tail = false;      // none is, but one was within kTailUs (InTail)
};
inline bool InTail(std::uint64_t last_menu_us, std::uint64_t now_us) {
    return last_menu_us != 0 && now_us >= last_menu_us && now_us - last_menu_us <= kTailUs;
}
constexpr bool MayGo(std::uint32_t key, MenuGate g) {
    return IsMenuHold(key) && (g.menu_up || (g.tail && key == kPostGamePause));
}
// The first held hold that MayGo now, if any: the one to let go at this update.
const Hold* Releasable(const Snapshot& s, MenuGate g);

// What OnScreen does at one screen update (docs/pause-world.md "Phase 2"). kIdle: the setting is not in force (the
// host turned it off, solo, co-op idle): nothing. kFallback: in force, but the exe cannot call the game's release, the
// manager cannot be read, or a release failed earlier in this session: nothing is released, menus pause as in 0.12.0.
// kWait: no hold may go now (none of the menu's held, or no menu in front: a load check, solo never gets here). kRelease: let
// Releasable(s, g) go.
enum class Plan : std::uint8_t { kIdle, kFallback, kWait, kRelease };
inline Plan PlanFor(bool in_force, bool can_call, bool failed, const Snapshot& s, MenuGate g) {
    if (!in_force) return Plan::kIdle;
    if (!can_call || failed || !s.ok) return Plan::kFallback;
    return Releasable(s, g) != nullptr ? Plan::kRelease : Plan::kWait;
}
// The world runs under a menu now: a menu in front, one of its holds let go since it came up, nothing else holds the
// world. And the last screen update is recent (kFreshUs): with no screen update after the menu went (nothing calls
// OnScreen), a stale true must not keep our Link's input off or tell the others we are not in a menu.
inline constexpr std::uint64_t kFreshUs = 250000;
inline bool Fresh(std::uint64_t last_us, std::uint64_t now_us) {
    return last_us != 0 && now_us >= last_us && now_us - last_us <= kFreshUs;
}
std::string Json(const Snapshot& s);

// ---- design-pause-run phase 1: the live picture (reports/design-pause-run.md; docs/pause-world.md "Phase 0 reading") ----
// A menu's open sequence pauses (the holds above), takes a one-shot screen capture shown blurred in its backdrop's
// P_Capture* panes, and hides the 3D layer 0x1b6ce343. While WorldRuns() the module undoes the last two: the layer
// visible again, the capture PICTURE panes hidden. When WorldRuns() goes false the panes are shown again in the same
// update (the backdrops are Resident: a flag left behind would change solo); the layer is left to the game's close.
enum class MenuKind : std::uint8_t {
    kNone,    // no game menu in front
    kMenu,    // the + or the - menu (any page): backdrop MenuBG_00
    kQuick,   // the R item choice (UIShortCutScreen): backdrop ShortCutBG_00
    kForms,   // the forms swap menu (design-dpad-menu, not built): opens no capture and makes no layer call in a session
    kOcarina, // the ocarina's notes, Ocarina_00 (UIOcarinaScreen; design-pause-run-v2 phase 1a): backdrop ShortCutBG_00
              // (Sequence OcarinaPauseOn takes the item choice's capture, design-pause-run section 2)
};
const char* MenuName(MenuKind k);
// The gate at one screen update: any menu kind in front (the ocarina's notes included) lets the menu holds go; with
// none, only PostGamePause in its tail.
constexpr MenuGate GateFor(MenuKind k, bool tail) {
    return MenuGate{k != MenuKind::kNone, k == MenuKind::kNone && tail};
}
// Our Link's input held off (both input-off wraps: kWrapInputOff and the Player's pad read main+0x574ab0) while the
// world runs under a game menu, EXCEPT under the ocarina's notes: the notes are played with the Player's pad, so a cut
// there would make every song unplayable in a session (0.13.0 kept input on under the notes; carry-rca-rc13 CHANGES on
// pause-run-p1c, design-pause-run-v2 phase 1a).
constexpr bool InputOff(bool world_runs, MenuKind k) {
    return world_runs && k != MenuKind::kOcarina;
}
// The ocarina's notes screen is open (design-pause-run-v2 phase 1a), read as QuickSwitchOpen reads the R item choice
// (coop_map_page.h): one of the screens patch 0018 says ran in the last 100 ms has the class UIOcarinaScreen's vtable
// (0x84c0a4f8, named by its factory 0x84c0a860 slot 2: tools/game_scan/vtables.py on main 1.1.1, 2026-12-03;
// game_names.tsv) and the screen state every screen has (+0x1a6, coop_pause_tab.h) reads 1 (opening) or 2 (open).
inline constexpr std::uint64_t kOcarinaVtable = 0x4bea4f8;   // main+: UIOcarinaScreen (guest 0x84c0a4f8)
inline constexpr std::uint64_t kScreenState = 0x1a6;         // screen +: u8 0, 1 opening, 2 open, 3 closing
constexpr bool OcarinaShows(std::uint64_t vtable_offset, int state) {
    return vtable_offset == kOcarinaVtable && (state == 1 || state == 2);
}

// The pane table: the backdrop's capture picture panes, each with its screen (by the MurmurHash3 of its name, as
// SeqOneShotCloseScreen finds it, docs/pause-world.md "Phase 0 reading" 2). Read from romfs UI/Layout2Archive (design
// section 2: MenuBG_00.buil, ShortCutBG_00.buil). The capture panes (C_*), P_Noise_00, P_Grad_00 and every menu pane are
// never touched; P_Noise_00 / P_Grad_00 stay as the darkening (owner question 1 answer a; answer b = add them here).
struct BackdropPane {
    const char* screen;          // the backdrop screen's name
    std::uint32_t screen_hash;   // MurmurHash3 x86_32 seed 0 of `screen` (docs/game-ui.md:118-121, :113-117)
    const char* pane;            // the picture pane showing `_CapturePane_*` through the blur material
    MenuKind kind;               // the menu whose backdrop it is
};
inline constexpr std::array<BackdropPane, 3> kBackdropPanes{{
    {"MenuBG_00", 0xf5b7168bu, "P_Capture_00", MenuKind::kMenu},
    {"ShortCutBG_00", 0xc5a49707u, "P_CaptureBG_00", MenuKind::kQuick},
    {"ShortCutBG_00", 0xc5a49707u, "P_CaptureClearBG_00", MenuKind::kQuick},
}};
using PaneSet = std::uint8_t;   // bit i = kBackdropPanes[i]
static_assert(kBackdropPanes.size() <= 8, "PaneSet is 8 bits");
// The backdrop a menu kind's open sequence shows: the ocarina takes the R item choice's (ShortCutBG_00).
constexpr MenuKind BackdropOf(MenuKind k) {
    return k == MenuKind::kOcarina ? MenuKind::kQuick : k;
}
constexpr PaneSet PanesOf(MenuKind k) {
    k = BackdropOf(k);
    PaneSet s = 0;
    for (std::size_t i = 0; i < kBackdropPanes.size(); ++i) {
        if (kBackdropPanes[i].kind == k) s = static_cast<PaneSet>(s | (1u << i));
    }
    return s;
}

// One screen update's picture: `layer_on` = make the layer visible (only when its flag reads hidden), `hide` = panes to
// hide now, `restore` = panes we hid that are shown again now. `hidden_now` = the panes we hold hidden. `keep_capture`:
// the page in front keeps the game's picture (owner question 3 answer a, for the + menu's Equipment page should its 3D
// Link not share the screen with the live world; no page asks it yet). Invariant: live picture iff the world runs.
struct Backdrop {
    bool layer_on = false;
    PaneSet hide = 0;
    PaneSet restore = 0;
};
constexpr Backdrop BackdropPlan(bool world_runs, MenuKind kind, PaneSet hidden_now, bool keep_capture = false) {
    const MenuKind b = BackdropOf(kind);
    const bool live = world_runs && !keep_capture && (b == MenuKind::kMenu || b == MenuKind::kQuick);
    const PaneSet want = live ? PanesOf(kind) : PaneSet{0};
    return Backdrop{live, static_cast<PaneSet>(want & ~hidden_now), static_cast<PaneSet>(hidden_now & ~want)};
}

// The layer the menus hide: SeqOneShotSetLayerVisible's run (main+0x32e4ea0) re-read 2026-12-03 for phase 1 with
// capstone on dump/main.plain (file offset = main offset + 0x100): it calls no game function, it writes the flag itself.
//   R = *(*(main+kLayerRegistry) + 0x38); under nn::os::LockMutex(R+0x120): for each bit i set in u32 R+0x108, group
//   g = *(R+8+8i) (0 skipped), n = u32 g+0x10, skipped unless 1 <= n and n-1 < u32 g+0; binary search of the tag in the
//   u32 array *(g+8); the first hit's index = s32 g+0x38; UnlockMutex(R+0x120).
//   T = *(main+kLayerTable); layer = (*(T+0x28))[index < u32 T+0x20 ? index : 0]; index < 0 or layer 0 = nothing.
//   Flag: layer +0x88 u16 bit 0 = visible; written only when it differs, under LockMutex(*(layer+0x20)+0x4c0).
// (main+0x32e4f08..0x32e4f0c `ldr x9,[x9]; ldr x21,[x9,#0x38]` and main+0x32e4fec..0x32e4ff8 `ldr x8,[x8,#0x28]; ...;
// ldr x20,[x8,w9,uxtw #3]`, guest 0x83304f08 and 0x83304fec..0x83304ff8, re-read 2026-12-03: the registry and the layer
// array are each one load deeper than phase 0's table said; docs/pause-world.md is fixed.)
inline constexpr std::uint32_t kMenuLayerTag = 0x1b6ce343u;   // the menus' LayerTag (Sequence ainb, word at +0xc)
inline constexpr std::uint64_t kLayerRegistry = 0x4e950a8;    // main+: global (0x84eb50a8)
inline constexpr std::uint64_t kRegistryAt = 0x38;            // *global +: -> R
inline constexpr std::uint64_t kRegistryMutex = 0x120;        // R +: nn::os::MutexType
inline constexpr std::uint64_t kRegistryBits = 0x108;         // R +: u32, a bit per group in use
inline constexpr std::uint64_t kRegistryGroups = 0x8;         // R +: 32 group pointers
inline constexpr std::uint64_t kGroupCap = 0x0;               // group +: u32
inline constexpr std::uint64_t kGroupTags = 0x8;              // group +: -> sorted u32 tags
inline constexpr std::uint64_t kGroupCount = 0x10;            // group +: u32
inline constexpr std::uint64_t kGroupIndex = 0x38;            // group +: s32 the layer index
inline constexpr std::uint64_t kLayerTable = 0x4e81cf0;       // main+: global (0x84ea1cf0)
inline constexpr std::uint64_t kLayerCount = 0x20;            // T +: u32
inline constexpr std::uint64_t kLayerArray = 0x28;            // T +: -> layer pointers
inline constexpr std::uint64_t kLayerFlags = 0x88;            // layer +: u16, bit 0 visible
inline constexpr std::uint64_t kLayerOwner = 0x20;            // layer +: -> the object whose +0x4c0 is its mutex
inline constexpr std::uint64_t kLayerMutex = 0x4c0;
inline constexpr std::uint64_t kLockMutex = 0x3c42460;        // main+: PLT nn::os::LockMutex (0x83c62460)
inline constexpr std::uint64_t kUnlockMutex = 0x3c42470;      // main+: PLT nn::os::UnlockMutex (0x83c62470)
// The tag search over the registry's groups, as the run does it, on a reader (the module reads the game; the test a
// map). -1: not found or unreadable. The caller holds R's mutex.
std::int32_t LayerIndex(const ReadFn& read, std::uint64_t registry, std::uint32_t tag);

// The screen lookup SeqOneShotOpenScreen / SeqOneShotCloseScreen make (docs/pause-world.md "Phase 0 reading" 2):
// mgr = **(main+kUiMgrGot); index = (*(mgr+0x48))->vtable[10](*(mgr+0x48), hash); screen = (*(mgr+0x10))[index]. The
// game clamps a bad index to slot 0; we do not (no screen), and the screen is trusted only once its pane is found.
inline constexpr std::uint64_t kUiMgrGot = 0x4c7e098;         // main+ (coop_native_ui.h kUiManagerGot)
inline constexpr std::uint64_t kUiMgrHashes = 0x48;           // mgr +: the hash -> index object
inline constexpr int kUiMgrIndexSlot = 10;
inline constexpr std::uint64_t kUiMgrCount = 0x8;             // mgr +: u32
inline constexpr std::uint64_t kUiMgrScreens = 0x10;          // mgr +: -> screen pointers
inline constexpr std::uint64_t kBackdropLayout = 0x28;        // screen +: its layout
inline constexpr std::uint64_t kFindPaneFn = 0x76e2b0;        // main+: (layout, "name") -> pane or 0 (coop_map_page.h)
inline constexpr std::uint64_t kSetPaneVisible = 0x20aea0;    // main+: (pane, 0/1): pane +0xa8 bit 0 (coop_pause_tab.h)

// Every hold (held or not) as one log line each, for the probe's first look: which keys exist.
std::vector<std::string> AllHoldLines(const ReadFn& read, std::uint64_t main_base);

// ---- the module (coop_pause_world_module.cpp; not in the unit test) ----
void Init(const void* api);   // (const HosCoopApi*)
// The bridge's `state` member: the snapshot now (and, once per boot, every hold to the log).
std::string StateJson();
// Test step `menu hold release N`: the game's own release (SeqOneShotReleasePause's) of hold N, done at the next menu
// screen update (OnScreen, the game's thread). false: N is not a number.
bool TestRelease(const std::string& index);
// Every menu screen's update (hos_coop_game_screen), the game's thread: a pending test release, and, while the host's
// "World runs in menus" is in force, the menu's own holds let go, then the picture (BackdropPlan) follows WorldRuns.
// `kind_now`: which game menu is in front (row 199's test, and the quick-switch item menu), kNone when none; asked
// inside the turn. Row 462: one turn at a time (the calls come on several of the game's threads at once): a call while
// another thread has the turn, or nested in one on the same thread, skips (the next screen update is the retry).
void OnScreen(void* ctx, MenuKind (*kind_now)()) noexcept;
// A game menu is in front and the world runs under it (this menu's hold let go, nothing else holds the world): our
// Link's input is held off (the input-off wrap) and PLAYER_STATUS sends neither in_menu nor paused. Any thread.
bool WorldRuns() noexcept;
// InputOff(WorldRuns(), the menu kind the world runs under): what both input-off wraps read. Any thread.
bool OurInputOff() noexcept;
// The ocarina's notes screen among `screens` (patch 0018's running screens, CoopMapPage::Menu::screens): OcarinaShows
// on each screen's vtable and state, read from the game. Any thread.
bool OcarinaOpen(const std::uint64_t* screens, std::uint32_t count) noexcept;

}  // namespace CoopPauseWorld
