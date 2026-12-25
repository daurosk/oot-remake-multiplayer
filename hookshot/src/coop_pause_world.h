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
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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
// The hold the + / - menu keeps while it is open (state 2): its close lets this one go, and no other.
inline constexpr std::uint32_t kMenuOpenHold = kMenuHolds[1];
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
// kTake (fix-title-stuck-session-world-0144): System's question is up under the + menu and the hold this menu's
// release let go reads 0: take it back (TakeBack, the mirror of the release), before anything else this update.
enum class Plan : std::uint8_t { kIdle, kFallback, kWait, kRelease, kTake };
inline Plan PlanFor(bool in_force, bool can_call, bool failed, const Snapshot& s, MenuGate g, bool take = false) {
    if (!in_force) return Plan::kIdle;
    if (!can_call || failed || !s.ok) return Plan::kFallback;
    if (take) return Plan::kTake;
    return Releasable(s, g) != nullptr ? Plan::kRelease : Plan::kWait;
}
// The world runs under a menu now: a menu in front, one of its holds let go since it came up, nothing else holds the
// world. And the last screen update is recent (kFreshUs): with no screen update after the menu went (nothing calls
// OnScreen), a stale true must not keep our Link's input off or tell the others we are not in a menu.
inline constexpr std::uint64_t kFreshUs = 250000;
inline bool Fresh(std::uint64_t last_us, std::uint64_t now_us) {
    return last_us != 0 && now_us >= last_us && now_us - last_us <= kFreshUs;
}
// The same by the game's own frames: a game that stood still (a hitch, the test bridge's hold) has updated no screen,
// but no menu went either. In time alone the update was old then, and a map change was let in under the open menu.
// Frames never counted (0): time only.
inline constexpr std::uint64_t kFreshFrames = 15;
inline bool FreshByFrames(std::uint64_t last_frame, std::uint64_t frame) {
    return last_frame != 0 && frame >= last_frame && frame - last_frame <= kFreshFrames;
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
    kForms,   // the forms swap strip (row 342 P-MENU, CoopFormSwap_00; design-pause-run phase 2): takes no hold, opens no
              // capture and makes no layer call, so it lets nothing go (MenuLetsGo) and only holds our Link's input off
              // while the world is free in a session (FormsInputOff)
    kOcarina, // the ocarina's notes, Ocarina_00 (UIOcarinaScreen; design-pause-run-v2 phase 1a): backdrop ShortCutBG_00
              // (Sequence OcarinaPauseOn takes the item choice's capture, design-pause-run section 2)
};
const char* MenuName(MenuKind k);
// design-pause-run phase 2: the menu kinds whose own sequences take the menu holds (+/-, the R item choice, the ocarina's
// notes). The forms swap strip is a screen of ours that reads no pad and takes no hold (coop_form_swap_screen.h; D3's
// HoldMenu is never asked in a session with the option in force, design-dpad-menu.md:95-97), so a menu hold held while
// it is up is someone else's (the load check's, an event's): it is never let go, and the strip keeps no tail.
constexpr bool MenuLetsGo(MenuKind k) {
    return k != MenuKind::kNone && k != MenuKind::kForms;
}
// The gate at one screen update: any menu kind that lets go in front (the ocarina's notes included) lets the menu holds
// go; with none (or only the forms strip), only PostGamePause in its tail.
constexpr MenuGate GateFor(MenuKind k, bool tail) {
    return MenuGate{MenuLetsGo(k), !MenuLetsGo(k) && tail};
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

// fix-title-stuck-session-world-0144 (reports/design-title-stuck-session-world-0144.md; docs/pause-world.md "System's
// questions hold the world"): with "World runs in menus" in force the + menu's hold is let go, so the world ran under
// System's question (Title Screen, Load, Save, Reset). With Link on the save's load spot the game then took the Title
// Screen answer, showed its load screen and never deleted the scene (keep-ip29-title T2/T3); with the world held (solo,
// same spot) the title came. So while a System question is up under the + menu the module takes back the hold this
// menu's release let go (TakeBack: count 0 -> 1 and the manager's notify with 1, Release mirrored) and lets no menu hold
// go (the latch in the gate); the answer waits for that hold (HoldPending). Answered No: the latch goes and the normal
// plan lets the hold go again at the next update. The state the game was made for (design-pause-run-v2 4.4: 'title:
// pause as the game does'), begun at the question instead of at the load. Option off, solo, co-op idle: none of this
// runs (nothing was let go).
// fix-title-stuck-root-0144 (reports/rca-title-stuck-hold-fails-0144.md): step 2 ships. The latch begins when the System
// PAGE is in front (the pad's way: the menu's holds are taken back before Title Screen is pressed), and once the page's
// question was answered No the page asks no more until it is left (the world behind moves again at once).
inline constexpr bool kHoldAtSystemPage = true;
inline constexpr int kSystemPageCategory = 5;                // the + menu's System page (coop_pause_tab.h kSystemPage)
inline constexpr std::uint64_t kQuestionUs = 400000;          // a question / the pages count as up this long after an update
inline constexpr std::uint64_t kHoldPendingMaxUs = 8000000;   // the answer waits for held-and-quiet at most this long
inline constexpr unsigned kHeldUpdates = 2;                   // held and quiet this many updates: the answer goes
inline constexpr std::uint64_t kQuietMs = 1000;               // quiet: no actor made in this window (CoopObjects::MadeLately)
// fix-title-stuck-quiet-0144: HELD FLOOR: every let-go key held without a break at least this long (the re-make loop
// stops at the hold at once, 4 of 4 runs; design-title-stuck-quiet-0144). The rule that decides; the made count (always
// on, from the share scan) only catches "keys held but the world still makes actors".
inline constexpr std::uint64_t kHeldFloorUs = 1000000;
// fix-title-stuck-black-0144: an answer not read from its button (or none seen) reads No once the pages have updated
// in state 2 this long after the question's last update; before that it is yes-side (the latch stays). 2 s: the + menu
// fades in state 2 for ~0.85 s after a title yes (keep-ip32-title B 22379 -> 22418, ~50 presents at 60/s); a world
// held 1 s longer under an open menu is harmless, a hold let go during the fade is the old fault (review-0144-jl).
inline constexpr std::uint64_t kNoAfterUs = 2000000;
// review-0144-jl: a yes whose + menu stays open (pages in state 2 this long after the question's last update, no
// question up) did not start a trip (a Save's yes): the latch goes as for No, so neither the open menu's world nor,
// after the close, our takes (kTripMaxUs) stay held.
inline constexpr std::uint64_t kYesStaysOpenUs = 3000000;
// A trip with no drive of ours (the pad's yes, or an A not read) that brought no title: our taken holds are let go this
// long after the latch and the menu went (with no yes: at once) (coop_pause_tab.h kAnsweredMaxMs, 20 s: the same wait; static_assert in the pause tab module).
inline constexpr std::uint64_t kTripMaxUs = 20000000;
inline bool Within(std::uint64_t last_us, std::uint64_t now_us, std::uint64_t span_us) {
    return last_us != 0 && now_us >= last_us && now_us - last_us <= span_us;
}
// What starts the latch: System's question live (updated since our last update), or the System page in front with
// step 2's switch; both only with the menu open (pages in state 2: fix-title-stuck-black-0144 item 2: a closing menu,
// state 3, asks nothing, and the question's 400 ms tail alone never asks).
constexpr bool HoldAsks(bool at_page, bool question_live, bool system_page, bool menu_open) {
    return menu_open && (question_live || (at_page && system_page));
}
// fix-title-cancel-hold-flaps-0144 (reports/rca-title-cancel-hold-flaps-0144.md): a question answered No (or a yes whose
// menu stayed open) is SPENT: its window's close fade keeps updating it (question_live) for ~0.5 s, and it must not
// latch again. `no_q` / `no_answers`: the question (its first update's time) and the answer count when it was spent.
// Only a new question (another first update) or a new A press (AnswerSeen stored one; a B never) un-spends it; no timer.
constexpr bool QuestionSpent(std::uint64_t q_start, std::uint32_t answers, std::uint64_t no_q, std::uint32_t no_answers) {
    return no_q != 0 && q_start == no_q && answers == no_answers;
}
static_assert(QuestionSpent(100, 3, 100, 3), "the No's question, no new press: spent");
static_assert(!QuestionSpent(200, 3, 100, 3), "a new question: asks again");
static_assert(!QuestionSpent(100, 4, 100, 3), "a new answer press on the same question: asks again");
static_assert(!QuestionSpent(100, 3, 0, 3), "nothing spent yet");
static_assert(!HoldAsks(false, true && !QuestionSpent(100, 3, 100, 3), true, true),
              "the No's question in its fade, the page spent: the latch is not asked");
static_assert(HoldAsks(false, true && !QuestionSpent(200, 3, 100, 3), true, true), "a new question: asked");
// fix-title-save-yes-world-stopped-0144 (reports/rca-title-save-yes-world-stopped-0144.md): the System PAGE asks only once
// this menu had its release: not in the update a menu is first seen (`fresh_up`: the game reopening the + menu straight
// on System after a Save reads kind and pages state 2 in one update; the latch there held the world before anything was
// let go: no 'menu up ... world_runs 1', the dark capture), and only after it let a hold go (`let_go`); a menu that lets
// nothing go anyway (`lets_none`: an event's menu, our drive) asks as before. `spent`: answered No / carried (module).
constexpr bool PageAsks(bool spent, bool fresh_up, bool let_go, bool lets_none) {
    return !spent && (lets_none || (!fresh_up && let_go));
}
static_assert(!PageAsks(false, true, true, false), "the reopened menu's first update: its release goes first");
static_assert(!PageAsks(false, false, false, false), "nothing let go yet: no page latch");
static_assert(PageAsks(false, false, true, false), "a menu that let its hold go: the page latches (world ran yes)");
static_assert(PageAsks(false, true, false, true), "our drive / an event's menu: as before");
static_assert(!PageAsks(true, false, true, true), "spent: never");
// fix-title-save-and-fade-0144 item 1, fix-title-save-yes-world-stopped-3-0144 (reports/rca-title-save-yes-world-stopped-4-0144.md):
// the game's reopen of the + menu it closed (a Save's yes), ONE way: `gone_us` the stamp (the + menu's pages closing,
// state 3, no title, no drive; or the latch gone with the menu; module), within kTripMaxUs (TripPending), the + menu in
// front and its pages opening again (state 0 / 1). A kind edge alone never is: the close fade's kMenu read can come after
// the pages went quiet and BEFORE the save screen (keep-ip38-title save-game-out-B 25169), the real reopen after it.
constexpr bool TripPending(std::uint64_t gone_us, std::uint64_t now_us) {
    return gone_us != 0 && now_us >= gone_us && now_us - gone_us <= kTripMaxUs;
}
// (review-0144-ki: the pages' screen updates on the game's worker threads, the module reads once a frame: a 0 -> 2 between
// two reads is still the reopen. `opened_us` the last pages read in state 0 / 1 (PagesSeen); after the stamp = opened again)
constexpr bool ReopenSeen(std::uint64_t gone_us, std::uint64_t now_us, MenuKind k, bool pages_fresh, int pages_state,
                          std::uint64_t opened_us = 0) {
    return k == MenuKind::kMenu && TripPending(gone_us, now_us) &&
           ((pages_fresh && (pages_state == 0 || pages_state == 1)) || opened_us > gone_us);
}
static_assert(ReopenSeen(100, 200, MenuKind::kMenu, true, 2, 150), "opened after the stamp, read already open: the reopen");
static_assert(!ReopenSeen(100, 200, MenuKind::kMenu, true, 2, 90), "opened before the stamp (the menu's first open): no reopen");
static_assert(ReopenSeen(100, 200, MenuKind::kMenu, true, 0), "the pages open again: the reopen");
static_assert(ReopenSeen(100, 200, MenuKind::kMenu, true, 1), "the pages open again: the reopen");
static_assert(!ReopenSeen(100, 200, MenuKind::kMenu, false, 3), "the + menu risen alone, pages stale: no reopen");
static_assert(!ReopenSeen(100, 200, MenuKind::kMenu, false, 0), "stale pages: no reopen");
static_assert(!ReopenSeen(100, 200, MenuKind::kMenu, true, 2), "still open: no reopen");
static_assert(!ReopenSeen(100, 200, MenuKind::kNone, true, 0), "no + menu in front: no reopen");
static_assert(!ReopenSeen(0, 200, MenuKind::kMenu, true, 0), "no stamp: a new menu");
static_assert(!ReopenSeen(100, 100 + kTripMaxUs + 1, MenuKind::kMenu, true, 0), "too late: a new menu");
static_assert(!TripPending(100, 100 + kTripMaxUs + 1) && TripPending(100, 100 + kTripMaxUs), "the bound: kTripMaxUs");
// fix-title-stuck-black-0144 item 1: the answer to System's question as the pad / our drive gave it (AnswerSeen):
// kYes the yes button (Pa_Button_00, Title Screen) decided, kNo the other one or B, kUnread an A with no button read.
enum class Answer : std::uint8_t { kNone, kYes, kNo, kUnread };
// No: the No button / B, or (no button read, or no answer seen) the pages updating in state 2 kNoAfterUs after the
// question's last update. Before that, and for a yes, never No.
constexpr bool AnswerSaysNo(Answer a, bool menu_open, std::uint64_t since_question_us) {
    if (a == Answer::kNo) return true;
    if (a == Answer::kYes) return false;
    return menu_open && since_question_us >= kNoAfterUs;
}
// Yes: the yes button, or an A whose button was not read and the menu then closing (pages state 3).
constexpr bool AnswerSaysYes(Answer a, bool pages_closing) {
    return a == Answer::kYes || (a == Answer::kUnread && pages_closing);
}
// The latch, one condition for every System question. On: asked with the + / - menu (kMenu) in front. Stays on after
// the question went while the pages do not say No (a yes: closing, state 3, or no pages update) and through its tail.
// Off: `said_no` (answered No, or the System page left with no question) with the menu still open, another kind in
// front, or no menu past the tail. (Plan kIdle clears it: the module.)
constexpr bool TitleHoldNow(bool was, bool asked, MenuKind k, bool tail, bool said_no) {
    if (k == MenuKind::kMenu) return asked || (was && !said_no);
    if (k == MenuKind::kNone) return was && tail;
    return false;
}
// The answer (the player's A on System's buttons or its question, our drive's press) waits while the world is not yet
// held and quiet: `live` (in force, not fallen back), System's page or question up under the + menu, not `held_seen`
// (TitleHold::After: every key this menu let go held again, all of them without a break for kHeldFloorUs, and no
// actor made in kQuietMs, for kHeldUpdates updates),
// the take not failed, and less than kHoldPendingMaxUs since the wait began (then it passes; the phase 0 line says so,
// and phase 1's honest cancel stays the net).
constexpr bool HoldPending(bool live, bool question_under_menu, bool held_seen, bool take_failed, std::uint64_t since_us) {
    return live && question_under_menu && !held_seen && !take_failed && since_us < kHoldPendingMaxUs;
}
// fix-title-save-and-fade-0144 item 2: a question up makes the answer wait only while it is live for the hold: the latch
// on, or a question not spent (a new one before its first latch update). A question answered No, its latch off, in its
// close fade waits for nothing: an A there (Title Screen again) goes to the game, which opens the question anew (the
// A, stored by AnswerSeen, un-spends it: the module re-asks it, latched and held, and its yes waits as usual). Kept, it
// was never given to the game nor counted: the question never opened and the press was lost.
constexpr bool QuestionWaits(bool question_up, bool spent, bool latch_on) {
    return question_up && (latch_on || !spent);
}
static_assert(!QuestionWaits(true, true, false), "the No's question fading, latch off: an A goes to the game");
static_assert(QuestionWaits(true, false, false), "a new question before its latch: the A waits");
static_assert(QuestionWaits(true, true, true), "under the latch: waits");
static_assert(!QuestionWaits(false, false, true), "no question: the page decides");

// The per-update state of the hold at System's question (the module's game thread, inside OnScreen's turn).
class TitleHold {
public:
    static constexpr std::size_t kKeys = kMenuHolds.size();
    // A menu came up after none for longer than the tail (fix-title-stuck-root-0144 item 4): the keys its release lets
    // go are learned anew.
    void MenuUp() { let_ = {}, let_n_ = 0, held_since_us_ = 0, answered_yes_ = false, back_tried_ = false, back_us_ = 0; }
    // fix-title-save-and-fade-0144 item 1: the game brought back the menu it closed under System's hold (a Save's yes):
    // the same menu and the same game pause, so the keys it let go stay known (a question there takes them back); only
    // the yes and the held stamp go.
    void Reopened() { held_since_us_ = 0, answered_yes_ = false; }
    // fix-title-stuck-black-0144 item 1: the question answered yes: the latch stays until the menu is gone, and no new
    // latch and no take until a new menu (MenuUp).
    void AnsweredYes() { answered_yes_ = true; }
    // review-0144-jl: the yes did not close the menu (kYesStaysOpenUs): a question in this menu latches again.
    void YesUndone() { answered_yes_ = false; }
    bool YesGiven() const { return answered_yes_; }
    // This menu's release let `key` go (only with a menu kind in front): every such key is kept (item 2), never replaced.
    void LetGo(std::uint32_t key) {
        if (key == kMenuOpenHold) back_tried_ = false, back_us_ = 0;   // (let go again: owed again)
        if (key == 0 || Has(let_, let_n_, key) || let_n_ >= kKeys) return;
        let_[let_n_++] = key;
    }
    // A new question (its first update): its takes, its wait and its failure start again.
    void NewQuestion() { tried_ = {}, failed_ = false, held_updates_ = 0, held_seen_ = false; }
    // The latch at this update; true when it changed. `world_ran`: WorldRuns before this update (the picture stays live
    // under the latch only if the world ran when it came on).
    bool Latch(bool in_force, bool asked, MenuKind k, bool tail, bool said_no, bool world_ran) {
        const bool now = in_force && TitleHoldNow(on_, asked && !(answered_yes_ && !on_), k, tail, said_no);
        if (now == on_) return false;
        on_ = now;
        if (on_) tried_ = {}, held_updates_ = 0, held_seen_ = false, picture_ = world_ran;
        else picture_ = false, held_seen_ = false, held_updates_ = 0;
        return true;
    }
    // kTake wanted: the next key this menu let go that reads 0 and is not yet tried under this latch / question (0:
    // none); the latch on, no failure. One key per update (already above 0: nothing, never 2).
    // fix-title-stuck-black-0144 item 2: only while `asking` (the menu open and the page or a live question asking this
    // update), never after a yes: a closing menu's holds are the game's to let go.
    std::uint32_t WantsTake(const Snapshot& s, bool asking = true) const {
        if (!on_ || failed_ || !s.ok || !asking || answered_yes_) return 0;
        for (std::size_t i = 0; i < let_n_; ++i) {
            if (!tried_[i] && !HeldIn(s, let_[i])) return let_[i];
        }
        return 0;
    }
    // The take's outcome for `key` (once per latch / question each).
    void Taken(std::uint32_t key, bool yes, bool failed) {
        for (std::size_t i = 0; i < let_n_; ++i) {
            if (let_[i] == key) tried_[i] = true;
        }
        if (failed) failed_ = true;
        if (yes && !Has(taken_, taken_n_, key) && taken_n_ < kKeys) taken_[taken_n_++] = key, taken_ever_ = true;
    }
    // fix-join-inside-black-0152: the setting went off (the session ended: Stop hosting, Leave, the host gone) or fell
    // back while the menu whose hold we let go is still open. The game takes that hold once, at the menu's open, so the
    // world went on running under a menu that is solo's again, the next session in the same menu knew of nothing let go,
    // and Title Screen answered there never came (black for good). The menu's open hold, owed to it: 0 when none is owed
    // (not let go, held, already put back once, or a yes given: the menu is leaving).
    std::uint32_t OwedToMenu(const Snapshot& s) const {
        return s.ok && !back_tried_ && !answered_yes_ && Has(let_, let_n_, kMenuOpenHold) && !HeldIn(s, kMenuOpenHold)
                   ? kMenuOpenHold
                   : 0;
    }
    // The outcome of putting it back: tried once per release. Ours (After gives it back) until MenuKeeps.
    void PutBackToMenu(bool yes, bool failed) {
        back_tried_ = true;
        Taken(kMenuOpenHold, yes, failed);
    }
    // The menu still open and its open hold held for kHeldFloorUs with the setting off: it was not closing when we put the
    // hold back, so its own close lets it go, as in solo: ours no more. A yes given: never (the trip's rules, After).
    void MenuKeeps(const Snapshot& s, std::uint64_t now_us) {
        if (!s.ok || answered_yes_ || !HeldIn(s, kMenuOpenHold)) {
            back_us_ = 0;
            return;
        }
        if (back_us_ == 0) back_us_ = now_us != 0 ? now_us : 1;
        if (now_us < back_us_ || now_us - back_us_ < kHeldFloorUs) return;
        const auto drop = [](std::array<std::uint32_t, kKeys>& a, std::size_t& count) {
            std::size_t n = 0;
            for (std::size_t i = 0; i < count; ++i) {
                if (a[i] != kMenuOpenHold) a[n++] = a[i];
            }
            count = n;
        };
        drop(taken_, taken_n_), drop(let_, let_n_);
    }
    // What After reads besides the snapshot (the module: OnScreen's update and its Reads).
    struct AfterIn {
        bool world_runs = false;     // menu up, a hold let go, nothing holding the world
        bool menu_up = false;        // a menu kind that lets go in front
        int made_lately = 0;         // actors made in the last kQuietMs (CoopObjects::MadeLately)
        int drive_phase = 0;         // our to-title drive (CoopPauseTab::ToTitlePhase)
        bool question_up = false;    // System's question up (only an answer to it can start a trip to the title)
        bool title_up = false;       // the title is up
        bool yes_side = false;       // a yes is possible: answered yes, or an A whose button was not read
        std::uint64_t now_us = 0;
    };
    // After the plan, with this update's snapshot: held-and-quiet (item 3), and the holds we took (item 6): ours until
    // the trip is over: the title up, our drive ended (it was on during this trip), or with no drive kTripMaxUs after
    // the latch and the menu went when a yes was possible then (yes_side: its yes button, or an A whose button was not
    // read); at once then with no yes (no answer: the menu shut by the game; No; the page's latch: no trip; a key a
    // question let go earlier in this menu may have no claim of the game's left and would hold the world with no menu). Then each one still held is let go, one per update. Returns that key (0: none).
    std::uint32_t After(const Snapshot& s, const AfterIn& in) {
        const bool all_held = s.ok && !in.world_runs && AllHeld(s);
        // fix-title-stuck-quiet-0144: the stamp at which every let-go key last read held (none let go, our drive's
        // menu held from its open: from the latch's first update); reset by a break, the latch off, MenuUp.
        if (!(on_ && all_held)) held_since_us_ = 0;
        else if (held_since_us_ == 0) held_since_us_ = in.now_us != 0 ? in.now_us : 1;
        const bool floor = held_since_us_ != 0 && in.now_us >= held_since_us_ && in.now_us - held_since_us_ >= kHeldFloorUs;
        if (on_ && all_held && floor && in.made_lately == 0) {
            if (++held_updates_ >= kHeldUpdates) held_seen_ = true;
        } else if (on_) {
            held_updates_ = 0, held_seen_ = false;
        }
        // (a key the manager no longer holds: let go by the game's own release at the close, or ours after No)
        std::size_t n = 0;
        for (std::size_t i = 0; i < taken_n_; ++i) {
            if (s.ok && HeldIn(s, taken_[i])) taken_[n++] = taken_[i];
        }
        if (s.ok) taken_n_ = n;
        if (taken_n_ == 0) {
            trip_drive_ = false, trip_q_ = false, off_us_ = 0;
            return 0;
        }
        if (in.drive_phase >= 1) trip_drive_ = true;
        if (on_ || in.menu_up) {
            trip_q_ = in.yes_side;   // (fix-title-hold-game-closed-menu-0144: frozen once the latch and the menu went)
            off_us_ = 0;
            return 0;
        }
        if (off_us_ == 0) off_us_ = in.now_us != 0 ? in.now_us : 1;
        const bool over = in.title_up || (trip_drive_ ? in.drive_phase == 0
                                                       : !trip_q_ || (in.now_us >= off_us_ && in.now_us - off_us_ >= kTripMaxUs));
        if (!over) return 0;
        return GiveBack(s);
    }
    // fix-title-stuck-black-0144 item 3: the next hold we took that the manager still holds, removed from ours (0: none
    // left). Every path that ends our state (the trip over, kFallback, kIdle) releases each one first.
    std::uint32_t GiveBack(const Snapshot& s) {
        std::size_t n = 0;
        for (std::size_t i = 0; i < taken_n_; ++i) {
            if (!s.ok || HeldIn(s, taken_[i])) taken_[n++] = taken_[i];
        }
        taken_n_ = n;
        if (taken_n_ == 0) return 0;
        const std::uint32_t key = taken_[0];
        for (std::size_t i = 1; i < taken_n_; ++i) taken_[i - 1] = taken_[i];
        --taken_n_;
        return key;
    }
    // Plan kIdle (the session ended, the host turned it off), the trip over: everything goes but a hold we took that is
    // not yet given back (GiveBack first; a take is never forgotten while held).
    void Idle() {
        const auto taken = taken_;
        const std::size_t n = taken_n_;
        *this = TitleHold{};
        taken_ = taken, taken_n_ = n;
    }
    bool On() const { return on_; }
    bool Picture() const { return on_ && picture_; }
    bool HeldSeen() const { return held_seen_; }
    bool Failed() const { return failed_; }
    bool TakenEver() const { return taken_ever_; }   // (a take this question, for the phase 0 line)
    std::size_t LetCount() const { return let_n_; }
    std::uint32_t LetKey(std::size_t i = 0) const { return i < let_n_ ? let_[i] : 0; }
    std::size_t TakenCount() const { return taken_n_; }
    std::uint32_t TakenKey(std::size_t i = 0) const { return i < taken_n_ ? taken_[i] : 0; }
    std::uint64_t HeldSinceUs() const { return held_since_us_; }   // (every let-go key held since: the phase 0 line)

private:
    static bool Has(const std::array<std::uint32_t, kKeys>& a, std::size_t n, std::uint32_t key) {
        for (std::size_t i = 0; i < n; ++i) {
            if (a[i] == key) return true;
        }
        return false;
    }
    static bool HeldIn(const Snapshot& s, std::uint32_t key) {
        for (const Hold& h : s.held) {
            if (h.key == key) return true;
        }
        return false;
    }
    // Every key this menu let go reads held (none let go: the menu held from its open, as in solo).
    bool AllHeld(const Snapshot& s) const {
        for (std::size_t i = 0; i < let_n_; ++i) {
            if (!HeldIn(s, let_[i])) return false;
        }
        return true;
    }
    bool on_ = false, picture_ = false, failed_ = false, held_seen_ = false, taken_ever_ = false, trip_drive_ = false,
         trip_q_ = false, answered_yes_ = false, back_tried_ = false;
    std::uint64_t back_us_ = 0;
    std::array<std::uint32_t, kKeys> let_{}, taken_{};
    std::array<bool, kKeys> tried_{};
    std::size_t let_n_ = 0, taken_n_ = 0;
    unsigned held_updates_ = 0;
    std::uint64_t held_since_us_ = 0, off_us_ = 0;
};

// fix-title-stuck-root-0144 item 7: the phase 0 line at every answer to System's question (the pad's A or our drive's).
struct AnswerState {
    std::array<std::uint32_t, TitleHold::kKeys> let{};
    std::size_t let_n = 0;
    std::array<std::uint32_t, 8> held{};
    std::size_t held_n = 0;
    std::int64_t held_ms = -1;   // every let-go key held this long (-1: not held)
    int made = -1;               // actors made in the last kQuietMs (-1: not read)
    int drive_phase = 0;
    std::uint64_t waited_ms = 0;
    bool cap = false;            // passed at kHoldPendingMaxUs, not held and quiet
};
inline std::string AnswerLine(const AnswerState& a) {
    const auto keys = [](const std::uint32_t* k, std::size_t n) {
        std::string out;
        char one[16];
        for (std::size_t i = 0; i < n; ++i) {
            std::snprintf(one, sizeof one, "0x%x", k[i]);
            out += (out.empty() ? "" : " ") + std::string(one);
        }
        return out.empty() ? std::string("none") : out;
    };
    return "coop: pause world: title answer: keys let go " + keys(a.let.data(), a.let_n) + ", held " +
           keys(a.held.data(), a.held_n) + ", held for " +
           (a.held_ms < 0 ? std::string("no") : std::to_string(a.held_ms)) + " ms, actors made in the last 1 s: " +
           (a.made < 0 ? std::string("not read") : std::to_string(a.made)) + ", drive phase " +
           std::to_string(a.drive_phase) + ", waited " + std::to_string(a.waited_ms) + " ms" +
           (a.cap ? " (the 8 s cap passed: answered without held-and-quiet)" : "");
}

// The take (SeqOneShotReleasePause's steps mirrored, as the game's own ask does them): every read BEFORE the count
// moves (the notify, the hold array, the hold's key and count), then cas count 0 -> 1, then the manager's sub-object at
// +0x48, vtable slot 0, called with (sub, key, 1). A count already above 0: nothing (kHeld). The cas finding it moved:
// kHeld (someone took it). The call failing: the count put back to 0 (no count without its notify) and kFailed.
enum class Took : std::uint8_t { kYes, kHeld, kFailed };
struct TakeIo {
    ReadFn read;
    std::function<bool(std::uint64_t at, std::uint32_t expected, std::uint32_t desired, std::uint32_t* seen)> cas;
    std::function<bool(std::uint64_t fn, std::uint64_t sub, std::uint32_t key, std::uint32_t value)> notify;
};
struct TakeResult {
    Took took = Took::kFailed;
    std::uint32_t index = 0;
    std::uint32_t before = 0, after = 0;
    std::string line;   // the log line ('taken back', or why not)
};
TakeResult TakeBack(const TakeIo& io, const Snapshot& s, std::uint32_t key, const char* for_what = "System's question");

// fix-trial-pick-nav-0144 (rc item 8): the Trial of Courage party's pause (CoopRoguePick::PartyPause: any player of the
// run has a pick open). Each game holds its own world with the game's GamePause hold, as the + menu's open state does
// (no menu, no capture: only the hold), taken and let go with TakeBack's steps (count 0 -> 1 and the notify with 1;
// count down by one and the notify with 0, SeqOneShotReleasePause's). g_party_hold: the party's pause is wanted now
// (coop_rogue_levels.cpp sets it each step): the "World runs in menus" release lets no hold go meanwhile (a menu opened
// under it would let ours go and the world run), and the run's clock waits (coop_rogue_module.cpp RunMs).
inline constexpr std::uint32_t kPartyHoldKey = 0xba597383u;   // GamePause (kMenuHolds' second)
inline std::atomic<bool> g_party_hold{false};
// fix-rogue-lost-kinds-0152: in a run's arena one of the game's own pause holds (kMenuHolds) is in now: the party's
// pause above, or a menu that stops the world (solo, or a session with "World runs in menus" off). The spawner asks for
// no enemy meanwhile (coop_rogue_spawn.h WorldHeld). Set each step by coop_rogue_levels.cpp; no run: false.
inline std::atomic<bool> g_run_world_held{false};
struct PartyHoldResult {
    bool taken = false;   // our count is in the hold now
    std::string line;     // what changed, or why it could not ("" nothing)
};
// One step: wanted and not taken (or taken but the count was let go by someone): take it when its count is 0 (above 0:
// the world is held already, nothing of ours); not wanted and taken: let ours go. taken: ours is in (the last result's).
PartyHoldResult PartyHoldStep(const TakeIo& io, const Snapshot& s, bool want, bool taken);
// fix-tp-event (NEXT2-101): the game's map change event (Dm_SY_BancChangeGo: a loading zone, Longshot's teleport,
// /teleport, the down-but-not-out respawn) is not started while the world runs under a menu. In solo the menu's hold
// keeps a taken one waiting until the menu shuts. Run under the open menu, the event ended in about 1 s with no load
// (Main's selector picks the menu case before the Event case, docs/scenes.md "Free-play scene change", so its
// ChangeBancOnEvent never ran): our Link had no position and the picture stayed black. The request wrap refuses it
// (x0 0, the manager's own "not taken"): its asker sees a refusal (an exit asks again while Link stands in it,
// Longshot's teleport once more 1.5 s later, then only when the player asks again; /teleport, the bridge's own map
// change and the respawn never ask under a game menu).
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
// design-pause-run phase 2: the forms swap strip in a session with the option in force. Nothing is let go for it
// (MenuLetsGo), so WorldRuns stays false under it (no map change refused, the scene flow as before); our Link's input is
// held off while the world is free (`world_free`: in force, not failed, no hold held), as under the game's menus. Solo /
// co-op idle: never (OnScreen's kIdle leaves `world_free` false).
constexpr bool FormsInputOff(MenuKind k, bool world_free) {
    return k == MenuKind::kForms && world_free;
}
// fix-quickswitch-camera-0144 (dauro 12-16: "turn off camera controls when navigating the quick switch menu for gear"):
// the R item choice (UIShortCutScreen, also what the D-pad's quick gear switching opens) moves its cursor with the right
// stick, which the screen reads from the controller itself. It takes none of the menu's holds, so the world and the
// player camera's update (f_80644c80) run under it, solo and in a session alike: nothing is let go for it, WorldRuns
// stays false and InputOff never covers it. The camera takes that same stick from our Link's pad read (main+0x574f68:
// controller +0x128 into s12/s11, stored to the Player's blackboard; the camera reads it at blackboard +0x538/+0x53c
// and scales it by its turn speeds f_80643f10 / f_80643b60), so it turned with the cursor. While the item choice is in
// front the camera stick is zeroed at that read (the screen still reads the controller) and the module's camera turn
// keeps the mouse camera's angles (hos_coop_turn); the move stick and the buttons keep their own rules. Only the item
// choice: the + / - menus take holds (solo: the world stops; a session: InputOff zeroes the whole pad), the forms strip
// zeroes both sticks before the game gets them, and the ocarina's notes keep our Link's pad for the songs.
constexpr bool CameraOff(MenuKind k) {
    return k == MenuKind::kQuick;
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
// fix-title-stuck-root-0144: `reads_now` (may be null: nothing read) gives what the module reads from outside it, once a
// screen update, inside the turn: our to-title drive's phase (item 1: while it is on, no menu hold is let go), the title
// up, actors made lately (held-and-quiet), and the strip's reads (the line when a "no menu" read under the open menu is
// kept, item 4).
struct Reads {
    int drive_phase = 0;
    bool title_up = false;
    int made_lately = 0;
    int strip_state = -1;
    std::int64_t strip_ago_ms = -1;
    bool menu_open = false;   // the menu manager's own menu_open (coop_hookshot.cpp's kind read)
};
void OnScreen(void* ctx, MenuKind (*kind_now)(), Reads (*reads_now)() = nullptr) noexcept;
// The game ran one frame (the frame site, any menu or none): tells a game that stood still from screens that stopped.
void NoteFrame() noexcept;
// A game menu is in front and the world runs under it (this menu's hold let go, nothing else holds the world): our
// Link's input is held off (the input-off wrap) and PLAYER_STATUS sends neither in_menu nor paused. Any thread.
bool WorldRuns() noexcept;
// InputOff(WorldRuns(), the menu kind the world runs under): what both input-off wraps read. Any thread.
bool OurInputOff() noexcept;
// fix-quickswitch-camera-0144: CameraOff(the menu kind the last screen update saw in front), while that update is
// Fresh: the pad site zeroes our Link's camera stick and hos_coop_turn keeps the camera's angles. Solo, co-op idle and
// a session alike (no setting: the item choice never stops the world). Any thread.
bool CameraInputOff() noexcept;
// fix-tp-event: RefuseMapChangeUnderMenu(event_name, WorldRuns()), for the request wrap. Any thread.
bool RefuseMapChangeNow(std::string_view event_name) noexcept;
// The menu kind in front as the screen update last saw it (OurInputOff's), for log lines (coop_scene_flow.h). Any thread.
MenuKind RunsKind() noexcept;
// fix-title-stuck-session-world-0144: System's question (UISystemWindowScreen) updated now, and the + menu's pages'
// state and page: coop_pause_tab_module.cpp's own reads (g_system_window_ms, g_pages_seen_*), given here once. Any thread.
void QuestionSeen() noexcept;
void PagesSeen(int state, int page) noexcept;
// fix-title-stuck-black-0144 item 1: the answer given to System's question now (the pad's A on the focused button or
// B, our drive's decide on Pa_Button_00), for the question up now. Any thread.
void AnswerSeen(Answer a, bool a_press = true) noexcept;   // (a_press: an A, not a B)
// fix-title-stuck-black-0144 item 4: the title screen was made (CoopTitle::OnTitle, a game thread with ctx): every
// hold we took back at System's question and still held is let go now, the trip over. Safe with no session.
void TripOver(void* ctx) noexcept;
// The answer to System's question waits: HoldPending at this moment. Any thread.
bool TitleHoldPending() noexcept;
// For the phase 0 line: the latch on now, a hold taken back at the last question. Any thread.
bool TitleHoldOn() noexcept;
bool TitleHoldTaken() noexcept;
// fix-title-save-and-fade-0144: the menu in front let a hold go (WorldRuns' let-go term) at the last update. Any thread.
bool MenuLetGo() noexcept;
// fix-title-stuck-root-0144 item 7: the phase 0 line for an answer given now (`drive_phase`: our drive's, 0 the pad's).
// Any thread.
std::string TitleAnswerLine(int drive_phase) noexcept;
// The question's first update (0: none yet), to say the pad's answer once a question. Any thread.
std::uint64_t QuestionStartUs() noexcept;
// The ocarina's notes screen among `screens` (patch 0018's running screens, CoopMapPage::Menu::screens): OcarinaShows
// on each screen's vtable and state, read from the game. Any thread.
bool OcarinaOpen(const std::uint64_t* screens, std::uint32_t count) noexcept;
// Unit tests only: the module's clock (microseconds) becomes now_us, so a test steps time itself; nullptr = the steady
// clock again. The game never calls it.
void SetClockForTest(std::uint64_t (*now_us)()) noexcept;

}  // namespace CoopPauseWorld
