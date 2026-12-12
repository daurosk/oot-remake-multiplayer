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
#include <string_view>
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
// fix-emerald-menu-stuck-0141 (Discord, 0.14.0 co-op: after the Kokiri Emerald get a pause menu came up that neither
// player could shut): a menu an EVENT opened keeps the game's own pause, as in the original game. The Emerald's event
// (Dm_Kokiri_0130's EventOpenPerformanceImportantMenu) opens the - menu on Key Items for its "open performance"
// (GameData UI_IsImportantMenuOpenPerformance): the stone flies onto the page, the strip reveals the tab, Key Items
// shows its A key, and only then does SeqQueryIsClosableMinusMenuByBbutton let B or A close it (the menu manager's
// pouch object +0x314 reads 6; main 1.1.1 f_8331b980, f_833fdaa0, UIMenuOverlayScreen slot 96 f_83406560). That
// performance was made for a paused world; "World runs in menus" let the menu's holds go under it. A player cannot open
// the + or - menu during an event, so the + / - menu (kMenu) in front while an event runs is the event's own. Only
// kMenu: the free ocarina's notes (kOcarina) are shown under an event of their own (Dm_SY_Ocarina / PlayOcarina_Base),
// and so may the R item choice (kQuick); their holds still go in a session (design-pause-run-v2 phase 1a, owner
// 2026-12-03 "nothing pauses in multiplayer"). The latch holds while that menu is in front and through its closing
// tail (PostGamePause), and ends once another kind or no menu is in front past the tail. A player's own - menu open
// when an event starts on their game (a shared flag, a remote item) latches too: the original game's pause for the
// rest of that menu, nothing stuck.
inline bool EventMenuNow(bool was, MenuKind k, bool tail, bool event_running) {
    if (k == MenuKind::kNone) return was && tail;   // (its closing tail stays the game's too)
    if (k != MenuKind::kMenu) return false;         // (the ocarina's notes, the item choice: never the event's menu)
    return was || event_running;
}
// The gate with the latch: under an event's menu no hold goes (the plan waits, the world stays paused, our Link's
// input is the game's, the picture the game's frozen one).
constexpr MenuGate GateFor(MenuKind k, bool tail, bool event_menu) {
    return event_menu ? MenuGate{} : GateFor(k, tail);
}
// fix-tp-event (NEXT2-101): the game's map change event (Dm_SY_BancChangeGo: a loading zone, Longshot's teleport,
// /teleport, the down-but-not-out respawn) is not started while the world runs under a menu. In solo the menu's hold
// keeps a taken one waiting until the menu shuts. Run under the open menu, the event ended in about 1 s with no load
// (Main's selector picks the menu case before the Event case, docs/scenes.md "Free-play scene change", so its
// ChangeBancOnEvent never ran): our Link had no position and the picture stayed black. The request wrap refuses it
// (x0 0, the manager's own "not taken"): its asker sees a refusal (an exit asks again while Link stands in it,
// Longshot's teleport when the player asks again; /teleport, the bridge and the respawn never ask under a game menu).
inline bool RefuseMapChangeUnderMenu(std::string_view event_name, bool world_runs) {
    return world_runs && event_name == "Dm_SY_BancChangeGo";
}

// Our Link's input held off (both input-off wraps: kWrapInputOff and the Player's pad read main+0x574ab0) while the
// world runs under a game menu, EXCEPT under the ocarina's notes: the notes are played with the Player's pad, so a cut
// there would make every song unplayable in a session (0.13.0 kept input on under the notes; carry-rca-rc13 CHANGES on
// pause-run-p1c, design-pause-run-v2 phase 1a). design-pause-live-world C2: also while we hold a row hidden over the
// live world (`picture_live`: a sharp dialog with no menu kind, SystemBG_00 / MessageLog_01 / EnemyInfo_00), so Link
// never walks under a dialog we made sharp; one source (OurInputOff).
constexpr bool InputOff(bool world_runs, MenuKind k, bool picture_live = false) {
    return (world_runs || picture_live) && k != MenuKind::kOcarina;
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

// design-pause-live-world phase 1 (reports/design-pause-live-world.md, Round 2): the blur is a property of SCREENS, not of
// menus. Every layout whose `_CapturePane_` picture is drawn under a MultiFilter material blurs, whoever opens it (romfs
// UI/Layout2Archive Common blarc scan, design section 2). One table of those screens and of the panes that darken or
// freeze the world on them; the picture follows the world per SCREEN (PicturePlan). The capture source panes (C_*) and
// every panel's own art (P_Bg_00, P_MenuBg_00, P_Black_00, ...) are never touched (design C4).
struct PictureScreen {
    const char* name;            // the screen's name
    std::uint32_t hash;          // MurmurHash3 x86_32 seed 0 of `name` (docs/game-ui.md:113-121), as SeqOneShotCloseScreen
    MenuKind backdrop_of;        // the menu kind whose open sequence shows it (kNone: opened with no menu kind)
    MenuKind with = MenuKind::kNone;   // a menu's own screen (design-pause-live-world phase 2): its rows count only by its
                                       // own open state and only while that menu kind is in front; never a lone line
};
inline constexpr std::array<PictureScreen, 6> kPictureScreens{{
    {"MenuBG_00", 0xf5b7168bu, MenuKind::kMenu, MenuKind::kNone},        // + and - menus (PlusMinusPauseCapture)
    {"ShortCutBG_00", 0xc5a49707u, MenuKind::kQuick, MenuKind::kNone},   // R item choice and the ocarina's notes
    {"SystemBG_00", 0x41d368beu, MenuKind::kNone, MenuKind::kNone},      // System page dialogs (title, reset, ...)
    {"MessageLog_01", 0x8f87396du, MenuKind::kNone, MenuKind::kNone},    // the message log (Event.module)
    {"EnemyInfo_00", 0x94d1edb3u, MenuKind::kNone, MenuKind::kNone},     // enemy info (OnLoadBancParam; not Resident)
    {"PlusMenu_00", 0xc0a4dec4u, MenuKind::kNone, MenuKind::kMenu},   // the + menu's pages (Resident; docs/game-ui.md:118)
}};
struct PicturePane {
    std::uint8_t screen;         // index in kPictureScreens
    const char* pane;            // the pane hidden while the world runs behind it
    bool essential;              // the menu backdrop's own frozen picture (design-pause-run p1): not found = the
                                 // session falls back to 0.12.0's pause (live picture iff the world runs); any other row
                                 // not found is skipped and logged once, the others work (design section 6 fallback)
    bool moved = false;          // also held off screen by its place (+0x6c x), not by the visible bit alone: the
                                 // game's own layout animations key this pane's VISIBLE bit (60 02), so a hide by the
                                 // bit alone loses the race with them; none of their animations read keys its place
                                 // (fix-owner8-pause-live-3, design-owner8-pause-live cause 2)
};
// Phase 1 = 10 rows (Q2 a: fully clear, the noise / gradient darkening goes too). Phase 2 = 2 rows, the Equipment fades.
// Phase 2's read (design C1 step 1; dump/romfs Common blarc, MenuBG_00.buil + PlusMenu_00.buil, read 2026-12-08 with
// tools/puppet_pack ui_pack + byte reads of the pane / material / animation records; no game bytes kept):
// - P_Equipment3DFade_00 (MenuBG_00, and PlusMenu_00 under N_3DFade_01): 3840x2160, a material with NO texture (MenuBG_00
//   material 1 of 3, between _CapturePane_0's and DecoNoise_00's; PlusMenu_00 material 2, between _CapturePane_1's and
//   Gradation128_00's): a plain full-screen fill over the world, drawn above the frozen picture and under the panels.
//   Hidden on EVERY page (where the game keeps it clear, hiding it changes nothing), so no page test.
// Animation target codes (design-owner8-pause-live settled fact 1, MenuBG_00 / PlusMenu_00 records read byte by byte):
//   `60 02` is a pane's VISIBLE bit (In / Out step N_InOut_00 with it inside one frame), `60 04` its alpha (ActorFade's
//   15-frame fade). So the game's own animations DO write these rows' visible bit: MenuBG_00 IsMask sets P_Capture_00
//   1 -> 0 and P_Equipment3DFade_00 0 -> 1; PlusMenu_00's page steps (CollectToEquip, ItemToEquip, ...) key the visible
//   bit of P_3DFade_01/02 and P_Equipment3DFade_00. (Phase 2's "moves alpha, so the visible bit is ours" was wrong.) A
//   row the game keys that way is `moved`: also held off screen by its place, which none of the animations read keys.
// - P_3DFade_01/02 (PlusMenu_00, 1680x2000 at x -1080/+1080: the whole screen but a 480 middle strip): draw
//   C_3DFade_00/01's one-shot captures of the 3D model (_CapturePane_0/1); ActorFade takes their parent 1 -> 0 in 15
//   frames at a page change. Hidden while the world runs (cause 3): only the model's crossfade at a page change goes;
//   the model itself is drawn by the menu's 3D pass, not by these panes.
inline constexpr std::array<PicturePane, 14> kPicturePanes{{
    {0, "P_Capture_00", true, true},           // MenuBG_00: the frozen picture (MultiFilter); IsMask keys its visible bit
    {1, "P_CaptureBG_00", true, false},        // ShortCutBG_00: the frozen picture
    {1, "P_CaptureClearBG_00", true, false},
    {0, "P_Noise_00", false, false},           // MenuBG_00: noise/darkening over it (Q2 a)
    {1, "P_Grad_00", false, false},            // ShortCutBG_00: the gradient darkening (Q2 a, design C4 new row)
    {2, "P_Capture_00", false, false},         // SystemBG_00: picture + noise (P_Bg_00, the dialog's backing, kept)
    {2, "P_Noise_00", false, false},
    {3, "P_Capture_00", false, false},         // MessageLog_01: picture + noise
    {3, "P_Noise_00", false, false},
    {4, "P_Capture_00", false, false},         // EnemyInfo_00: the picture's right part (W_Base_00 frame kept)
    {0, "P_Equipment3DFade_00", false, true},  // MenuBG_00: the Equipment page's plain fill (phase 2)
    {5, "P_Equipment3DFade_00", false, true},  // PlusMenu_00: the same fill on the pages' own layout (phase 2)
    {5, "P_3DFade_01", false, true},           // PlusMenu_00: the model's captures (cause 3, fix-owner8-pause-live-3)
    {5, "P_3DFade_02", false, true},
}};
// bit i = kPicturePanes[i]. A 17th row needs std::uint32_t (review B4).
using PaneSet = std::uint16_t;
static_assert(kPicturePanes.size() <= 16, "PaneSet is 16 bits: a 17th row needs std::uint32_t");
static_assert(kPictureScreens.size() <= 8, "screen masks are 8 bits");
using ScreenSet = std::uint8_t;   // bit s = kPictureScreens[s]
// The backdrop a menu kind's open sequence shows: the ocarina takes the R item choice's (ShortCutBG_00).
constexpr MenuKind BackdropOf(MenuKind k) {
    return k == MenuKind::kOcarina ? MenuKind::kQuick : k;
}
constexpr PaneSet RowsOf(ScreenSet screens) {
    PaneSet s = 0;
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if ((screens >> kPicturePanes[i].screen) & 1u) s = static_cast<PaneSet>(s | (1u << i));
    }
    return s;
}
constexpr ScreenSet ScreensOf(PaneSet rows) {
    ScreenSet s = 0;
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if ((rows >> i) & 1u) s = static_cast<ScreenSet>(s | (1u << kPicturePanes[i].screen));
    }
    return s;
}
// The screens a menu kind's open sequence shows (counted open while that kind is in front, as design-pause-run p1 did
// with no open test: its backdrop is Resident and its own state is not what the gate reads).
constexpr ScreenSet BackdropScreens(MenuKind k) {
    k = BackdropOf(k);
    ScreenSet s = 0;
    if (k != MenuKind::kMenu && k != MenuKind::kQuick) return 0;
    for (std::size_t i = 0; i < kPictureScreens.size(); ++i) {
        if (kPictureScreens[i].backdrop_of == k) s = static_cast<ScreenSet>(s | (1u << i));
    }
    return s;
}
// The screens that come with a menu kind (`with`): all of them (k = kNone), or those of the kind in front.
constexpr ScreenSet WithScreens(MenuKind k = MenuKind::kNone) {
    k = BackdropOf(k);
    ScreenSet s = 0;
    for (std::size_t i = 0; i < kPictureScreens.size(); ++i) {
        if (kPictureScreens[i].with != MenuKind::kNone && (k == MenuKind::kNone || kPictureScreens[i].with == k)) {
            s = static_cast<ScreenSet>(s | (1u << i));
        }
    }
    return s;
}
// The rows also held off screen by their place while hidden (PicturePane::moved).
constexpr PaneSet MovedRows() {
    PaneSet s = 0;
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if (kPicturePanes[i].moved) s = static_cast<PaneSet>(s | (1u << i));
    }
    return s;
}
// A moved row's place while held: its own x pushed this far right (the panes are at most 3840 wide on a 3840-wide
// screen, centred: any x past 3840 draws nothing). Restored to the x it had, only while it still reads ours.
inline constexpr float kHoldAway = 20000.0f;
constexpr float HeldX(float own) { return own + kHoldAway; }
// What to put back at a restore: the own x when the pane still reads our held place, else nothing (the game placed it
// itself since: its place is left as the game made it).
constexpr bool PutBack(float now, float held) { return now == held; }
inline constexpr std::uint64_t kPaneOwnX = 0x6c;              // pane +: f32 its own x (coop_native_tags.h kPaneXY)
inline constexpr std::uint64_t kPaneMovedFn = 0x152af50;      // main+: (pane): its place marked changed, matrices made
                                                              // again (coop_pause_tab.h kPaneMoved)
constexpr PaneSet EssentialRows() {
    PaneSet s = 0;
    for (std::size_t i = 0; i < kPicturePanes.size(); ++i) {
        if (kPicturePanes[i].essential) s = static_cast<PaneSet>(s | (1u << i));
    }
    return s;
}

// One screen update's picture. Inputs: `world_runs` (WorldRuns: a menu kind in front, its hold let go, nothing else
// holds the world), `kind` the menu kind in front, `world_free` (in force, not failed, no hold held after our release:
// WorldFree), `layer_reads` the menu layer's +0x88 bit 0 as READ (0, 1, -1 unknown; never written for a screen with no
// menu kind: design C2), `open` the rows whose screen reads open (+0x1a6 1/2), `hidden_now` the rows we hold hidden,
// `keep_capture` the page in front keeps the game's picture (Q3 a, phase 2; no page asks it yet).
// Rule: with a menu kind (+/-, R, ocarina) whose world runs: the layer on, every row of an open screen and of the
// menu's own backdrop hidden. With no menu kind (or forms): a row of an open screen is hidden only while the world is
// free and the menu layer READS visible (only the menus' and the load check's sequences hide it). Everything else
// shows: restore = what we hold and no longer want (every drop of the world restores every row the same update).
struct PictureIn {
    bool world_runs = false;
    MenuKind kind = MenuKind::kNone;
    bool world_free = false;
    int layer_reads = -1;
    PaneSet open = 0;
    PaneSet hidden_now = 0;
    bool keep_capture = false;
};
struct PictureOut {
    bool layer_on = false;   // make the menu layer visible (only when its flag reads hidden)
    PaneSet hide = 0;
    PaneSet restore = 0;
};
constexpr PictureOut PicturePlan(const PictureIn& in) {
    const bool menu_front = BackdropScreens(in.kind) != 0;
    const bool layer_on = in.world_runs && menu_front && !in.keep_capture;
    // (a menu's own screen counts only while its kind is in front: PlusMenu_00 under the + menu, phase 2)
    const PaneSet loose = static_cast<PaneSet>(in.open & ~RowsOf(WithScreens()));
    PaneSet want = 0;
    if (layer_on) {
        want = static_cast<PaneSet>(loose | (in.open & RowsOf(WithScreens(in.kind))) | RowsOf(BackdropScreens(in.kind)));
    } else if (!menu_front && !in.keep_capture && in.world_free && in.layer_reads == 1) {
        want = loose;
    }
    return PictureOut{layer_on, static_cast<PaneSet>(want & ~in.hidden_now), static_cast<PaneSet>(in.hidden_now & ~want)};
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
inline constexpr std::uint64_t kPaneFlags = 0xa8;               // pane +: u8, bit 0 visible (kSetPaneVisible's write)
// The + menu's page for the per-open line (design C1, phase 2's read): coop_pause_tab.h kMenuManager / kManagerPage;
// the pouch actor's display type at (manager +0x4e8) +0x228 (docs/game-ui.md:564-568).
inline constexpr std::uint64_t kPlusManager = 0x4e7cfa8;      // main+: the global holding the menu manager
inline constexpr std::uint64_t kPlusPage = 0x530;             // manager +: s32 the page (3 Equipment)
inline constexpr std::uint64_t kPlusPouch = 0x4e8;            // manager +: -> the pouch actor's holder
inline constexpr std::uint64_t kPouchType = 0x228;            // holder +: s32 its display type
// The - menu (docs/game-ui.md "The page index"): manager +0x52c the current - category, +0x53c 1 while it is current
// (the + page +0x530 keeps the last + page meanwhile). fix-owner8-pause-live-2's probe line keys pages on both.
inline constexpr std::uint64_t kMinusPage = 0x52c;            // manager +: s32 the - menu's category (1, 2, 6)
inline constexpr std::uint64_t kMinusOn = 0x53c;              // manager +: s32 1 while a - category is current
inline constexpr std::uint64_t kPaneDrawAlpha = 0x78;         // pane +: f32 its alpha with its parents' (coop_pause_tab.h)
inline constexpr std::uint64_t kProbeSettleUs = 1000000;      // a page's probe line: this long after it came
// fix-owner8-pause-live-3, cause 1 read (capstone on dump/main.plain, 2026-12-10): the pouch display setter's tail
// (main+0xde1f24..0xde1f5c) also writes byte +0x2e6 of the object at **(main+0x4c7e740), under its +0x2c0 mutex: the
// type when 2 or 3, else 0. That byte is a request (0xff = none): the object's update (main+0x31bff10) moves it to
// +0x2e7 and calls main+0xe83a30, which sets up the render view [*(main+0x4e950a8)+0x58][1] for that mode (mode 1 one
// way, every other mode another). Read only, for the probe line: the mode each page runs the model's view in.
inline constexpr std::uint64_t kRenderModeGot = 0x4c7e740;    // main+: -> the global holding the object
inline constexpr std::uint64_t kRenderModeNow = 0x2e7;        // object +: u8 the mode applied
inline constexpr std::uint64_t kRenderModeAsk = 0x2e6;        // object +: u8 the mode asked (0xff: none pending)

// design-pause-live-world C5 + review B1: the screen cache. Per table screen resolve ONCE (hash -> index, the game's
// call) and keep its INDEX, screen pointer and layout; per update only reads: mgr+kUiMgrScreens, then per resolved
// screen its slot screens[at] (compared with the cached pointer: a non-Resident screen can be freed and re-made outside a
// load), +0x28 layout (compared), +0x1a6 state. No game call per update. A slot whose pointer changed, or a read that
// failed, drops the screen (re-resolved later; nothing is called on the old one); a layout that changed drops its
// panes (found again by name on the next hide). A screen not found is tried again after kResolveRetryUs. The whole
// cache goes at kIdle (session end) and when the manager differs.
inline constexpr std::uint64_t kResolveRetryUs = 1000000;
struct ScreenSlot {
    std::int32_t at = -1;          // the index (-1: not resolved)
    std::uint64_t screen = 0;      // screens[at] when resolved
    std::uint64_t layout = 0;      // its +0x28 when last read
    std::uint64_t retry_us = 0;    // not resolved before this (a lookup failed)
    bool said_missing = false;     // "not found" logged (once a session)
};
struct ScreenCache {
    std::uint64_t mgr = 0;
    std::array<ScreenSlot, kPictureScreens.size()> slots{};
    std::array<std::uint64_t, kPicturePanes.size()> panes{};        // a row's pane as found ...
    std::array<std::uint64_t, kPicturePanes.size()> pane_layout{};  // ... on this layout
};
// The game's side of the cache: reads, the hash -> index lookup (-1: none) and the pane by name (0: none).
struct ScreenGame {
    ReadFn read;
    std::function<std::int32_t(std::uint64_t mgr, std::uint32_t hash)> index_of;
    std::function<std::uint64_t(std::uint64_t layout, const char* pane)> find_pane;
};
struct ScreensNow {
    bool ok = false;           // the manager and its screen array read
    ScreenSet valid = 0;       // screens resolved and read this update (layout known)
    PaneSet open = 0;          // rows whose screen reads 1 opening / 2 open
    ScreenSet missing = 0;     // screens whose lookup failed for the first time this session (log once)
    ScreenSet dropped = 0;     // screens whose slot pointer changed or a read failed this update
};
// One update: `may_resolve` = the screens a lookup (game call) may be made for now.
ScreensNow ReadScreens(ScreenCache& c, const ScreenGame& g, std::uint64_t mgr, std::uint64_t now_us,
                       ScreenSet may_resolve);
// Row `row`'s pane on its screen's layout (valid this update): the cached one, else found by name (cached). 0: none.
std::uint64_t PaneOf(ScreenCache& c, const ScreenGame& g, std::size_t row);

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
// "World runs in menus" is in force, the menu's own holds let go, then the picture (PicturePlan) follows the world per
// open screen (design-pause-live-world).
// `kind_now`: which game menu is in front (row 199's test, and the quick-switch item menu), kNone when none; asked
// inside the turn. Row 462: one turn at a time (the calls come on several of the game's threads at once): a call while
// another thread has the turn, or nested in one on the same thread, skips (the next screen update is the retry).
void OnScreen(void* ctx, MenuKind (*kind_now)()) noexcept;
// A game menu is in front and the world runs under it (this menu's hold let go, nothing else holds the world): our
// Link's input is held off (the input-off wrap) and PLAYER_STATUS sends neither in_menu nor paused. Any thread.
bool WorldRuns() noexcept;
// InputOff(WorldRuns(), the menu kind the world runs under): what both input-off wraps read. Any thread.
bool OurInputOff() noexcept;
// fix-tp-event: RefuseMapChangeUnderMenu(event_name, WorldRuns()), for the request wrap. Any thread.
bool RefuseMapChangeNow(std::string_view event_name) noexcept;
// The ocarina's notes screen among `screens` (patch 0018's running screens, CoopMapPage::Menu::screens): OcarinaShows
// on each screen's vtable and state, read from the game. Any thread.
bool OcarinaOpen(const std::uint64_t* screens, std::uint32_t count) noexcept;

}  // namespace CoopPauseWorld
