// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the module's glue (reports/design-rogue-core.md, phase P0: kit proof). Hidden: only with
// LICHII_COOP_TRIAL_DEV=1, no menu row; without it nothing here runs and every chat line goes on as before.
//
// Dev chat commands (solo, P0):
//   /trial kit            our autosave asked (<= 6 s), the story slot hashed into its marker, the game to its title,
//                         the trial folder emptied and the run file (the story slot + the kit) written, THEN mounted,
//                         Continue pressed; 60 frames after the load: "rogue: run file in: <n> kit values, hearts <h>".
//   /trial arena [scene]  the game's map change to the arena (BarinadeStage unless named), its first start point;
//                         "rogue: arena <scene> age <child|adult> in".
//   /trial back           the game to its title, the story folder mounted again, the story slot hashed and compared:
//                         "rogue: kit restored <n> files, <d> differ"; the marker deleted; Continue pressed.
//
// The run (P1a, solo; coop_rogue_run.h, design 4.1). The chat commands only with the dev switch; the menu rows (P1b) always:
//   /trial start          refused with StartProblem's line, else the run's gather: the /trial kit trip, 60 frames
//                         after the load the map change to the arena; in the arena the countdown (the banner: "get ready!",
//                         "3", "2", "1"), then "Wave 1". A trip step that fails before the run file is mounted cancels
//                         the run (idle, a line); once it is mounted the run ends and the trip home starts.
//   /trial xp <n>         (P1 levelup) n XP into the party's pool, as n kill points would.
//   /trial end            the run ends (leaving): the /trial back trip, then idle. Also when the title is opened by
//                         hand mid-run. While a run is on, /trial kit and /trial arena are refused, /trial back = end.
//
// Field arena F0 (coord reports/design-rogue-field-arena.md phase F0; measure only, also during a run):
//   /trial here           "rogue: field centre <scene> x y z" (where our Link stands: F4's centre candidate), and one
//                         pull-back place move onto a floor point he stood on: "rogue: edge pull-back <player>
//                         ok|failed" (F7; needs LICHII_COOP_ROGUE_DEV=1 too, whose walk keeps the learned points).
//   /trial time <h>       our clock to h:00 by the game's own setter (F5); a run file only, solo.
//   /trial props [clear]  the hand test of a run's torches, chests and pots, in a run too; answered before this file's
//                         OnChat (coop_hookshot.cpp LocalCommands, coop_rogue_prop_game.h).
//   With LICHII_COOP_ROGUE_DEV=1 in a Hyrule Field scene the rogue walk adds 'rogue: field live N frame ms F
//   samples/s S dropped D', 'rogue: far check awake a asleep s gone g' and 'rogue: ring fill asked A made M
//   waited W' (coop_rogue_spawn.h, F1-F3).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_rogue_run.h"
#include "coop_save_first.h"

namespace CoopRogueModule {

// LICHII_COOP_TRIAL_DEV=1 (read once).
bool DevOn();
// The chat box's line (any thread): true when it was a /trial command, then done here and not sent as chat.
// Always false without the dev switch.
bool OnChat(const std::string& text);
// Each game frame (Hookshot's frame site), also with no session. Nothing to do: returns at once.
void Frame();

// The menu (P1b: Game rules > Game modes > Trial of Courage, at the title and in the pause tab, with no Host/Join).
// Not behind the dev switch: the row is the mode's entry; LICHII_COOP_TRIAL=0 hides it (build-unhide-trial-0144).
// Any thread.
struct MenuTrial {
    bool offered = true;          // false: no save-folder switch (an emulator kit): "Not on this version."
    int state = 0;                // CoopRogue::RunState
    int wave = 0;
    std::uint32_t elapsed_ms = 0;
    std::string arena;            // the scene the run is (or would be) fought in
    std::uint8_t kit = 0;         // our own hero kit: this run's (also of one we left and may rejoin), else the next one's
    std::string problem;          // StartProblem now ("" Start can be pressed)
    std::string result;           // at the result: "Wave 5   3:07   14 kills" (design 4.5)
    bool record = false;          // and it is a new record
    bool shown = true;            // false: LICHII_COOP_TRIAL=0, no row anywhere (build-unhide-trial-0144)
    // rca-trial-stale-run-rejoin-0144: our game owns the run on (solo, host, or an owner its session now names a guest):
    // its page keeps End run (Back at the result) whatever the role
    bool own = false;
    // design-trial-guest-page-0145 P2 (a guest): the host's run we are OUT of (left or cancelled; else 0), and whether
    // our trip is at a step that cannot be left (Leave run fixed for those seconds).
    int host_state = 0;
    int host_wave = 0;
    bool trip_busy = false;
    bool never_in = false;   // design-trial-midrun-players-0152 P2: ... and we were never in it (Join run, not Rejoin run)
    // design-trial-midrun-players-0152 P3: at the result, the run's owner gone: why ("" otherwise). Nobody chooses Again
    // or Back: our game goes home by itself, Back at once (also with no session any more).
    std::string orphan;
    // design-trial-feats-0153: every feat in the table's order (coop_rogue_feats.h kFeats); empty: not offered here.
    struct Feat {
        std::uint8_t id = 0;
        std::uint32_t have = 0;   // of the number its goal needs
        bool done = false;
    };
    std::vector<Feat> feats = {};
};
MenuTrial MenuState();
// coop-options.ini's trial_arena (the menu's Options, read each time the tab shows): the arena the next Start uses.
// "" or a scene the run does not know: BarinadeStage (design-rogue-core 2's first).
void SetArena(const std::string& scene);
// Ends the worker that reads the story folder for MenuState and waits for it (co-op's stop, before any static goes).
void StopStoryLooks();
// Start run: refused with its line, else the trip (in game: autosave, title, run file, arena; on the title: Continue
// first, then the same trip). End run: the run ends (the trip home).
void MenuStart();
void MenuEnd();
// Again (P1c, at the result): a fresh run with the kit (Back is MenuEnd: the trip home).
void MenuAgain();
// design-trial-guest-page-0145 P2, a guest: Leave run (also the result's Back): the disconnect path (Run::Drop) asked by
// the row: our trip home, the others play on. Rejoin run: the run we left is ours to take again (the mid-run join);
// Join run (design-trial-midrun-players-0152 P2: a run already on when we came): the same.
void MenuLeave();
void MenuRejoin();

// ---- design-rogue-levelup P1 (coop_rogue_levels.h) ----
// The run as the level glue sees it (any thread, never waits on the trip's steps): nothing while idle (one load).
// design-trial-run-pages-0153 P3: who the gather waits for, as our game counts it (coop_rogue_module.cpp PartyNow): the
// players (their split-screen seats too) not in the arena yet, and the names of those players.
struct GatherWait {
    int count = 0;
    std::vector<std::string> names = {};
};
struct RunView {
    CoopRogue::RunInfo info;
    bool owner = true;      // solo / host: our game owns the run
    bool in_arena = false;  // trial_me phase in_arena (design-rogue-levelup: the pick screen is made from here on)
    bool left = false;      // a guest whose run ended by its own way out (Leave run, a lost link: GuestDrop), till home
    // design-trial-run-pages-0153: at the result (the card's choices)
    bool orphaned = false;    // the run's owner is gone: nobody chooses Again or Back
    bool host_guest = false;  // our game owns the run, its session names another player the host: Back, never Again
    bool waiting = false;     // P3: in the arena, but in the run only from the next wave (came while a wave ran)
    GatherWait gather_wait = {};   // ... in the gather, once we are in the arena
    std::optional<std::uint8_t> kit = std::nullopt;   // the hero kit this run's file was made with (none: not made yet)
};
std::optional<RunView> RunNow();
// A kill's XP into the party's pool (design-rogue-hordes "OnKill(kind, elite, xp) to levelup's party pool"; host or
// solo, waves only). The levels gained (0: none, or not ours to add). Any thread.
// Dev (until the hordes' director calls it): "/trial xp <n>" adds n.
int AddXp(std::uint32_t points);

// ---- Start run's wait for our game's save (KitSaving; rca-trial-levelup-crash-0144 fault 10): coop_save_first.h ----
using CoopSaveFirst::kSaveCapMs;
using CoopSaveFirst::kSaveCoolCapMs;
using CoopSaveFirst::kSaveMenuCapMs;
using CoopSaveFirst::kSaveWaitMs;
using CoopSaveFirst::SaveWait;
inline constexpr auto& KitSaveWait = CoopSaveFirst::Limit;

// rca-trial-form-start-0144 (RC fault 14): Start run in an enemy form. The game takes our autosave ask but saves nothing
// while our Link is the form's hidden Link, so the form ends first by the forms' own leave (CoopEnemyFormsGame::EndForm,
// at most once a kFormEndEveryMs, never under the pause menu), then the ask goes out once our Link has been plain
// kFormSettleMs in a row. formed = OurFormStarted() || OurFormOn(); form_ms = the time formed with the menu shut,
// plain_ms = the time plain in a row, since_end_ms = since the last EndForm (none yet: any value >= kFormEndEveryMs),
// menu_ms = the whole wait's time under the menu (KitSaveWait's cap). Pure.
inline constexpr std::uint64_t kFormLeaveCapMs = 10000;   // (> FormLife::kDieMostMs 6 s: a dying form ends in it)
inline constexpr std::uint64_t kFormSettleMs = 500;
inline constexpr std::uint64_t kFormEndEveryMs = 1000;
enum class FormLeave { wait, end_form, ask, cap, menu };
inline FormLeave FormLeaveStep(bool menu_up, bool formed, std::uint64_t form_ms, std::uint64_t plain_ms,
                               std::uint64_t since_end_ms, std::uint64_t menu_ms) {
    if (menu_ms > kSaveMenuCapMs) return FormLeave::menu;
    if (menu_up) return FormLeave::wait;
    if (formed) {
        if (form_ms > kFormLeaveCapMs) return FormLeave::cap;
        return since_end_ms >= kFormEndEveryMs ? FormLeave::end_form : FormLeave::wait;
    }
    return plain_ms >= kFormSettleMs ? FormLeave::ask : FormLeave::wait;
}

}  // namespace CoopRogueModule
