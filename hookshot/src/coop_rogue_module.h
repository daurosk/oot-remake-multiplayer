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
//                         after the load the map change to the arena; in the arena the countdown (chat "get ready!",
//                         "3", "2", "1"), then "Wave 1". A trip step that fails before the run file is mounted cancels
//                         the run (idle, a line); once it is mounted the run ends and the trip home starts.
//   /trial end            the run ends (leaving): the /trial back trip, then idle. Also when the title is opened by
//                         hand mid-run. While a run is on, /trial kit and /trial arena are refused, /trial back = end.
//
// Field arena F0 (coord reports/design-rogue-field-arena.md phase F0; measure only, also during a run):
//   /trial here           "rogue: field centre <scene> x y z" (where our Link stands: F4's centre candidate), and one
//                         pull-back place move onto a floor point he stood on: "rogue: edge pull-back <player>
//                         ok|failed" (F7; needs LICHII_COOP_ROGUE_DEV=1 too, whose walk keeps the learned points).
//   /trial time <h>       our clock to h:00 by the game's own setter (F5); a run file only, solo.
//   With LICHII_COOP_ROGUE_DEV=1 in a Hyrule Field scene the rogue walk adds 'rogue: field live N frame ms F
//   samples/s S dropped D', 'rogue: far check awake a asleep s gone g' and 'rogue: ring fill asked A made M
//   waited W' (coop_rogue_spawn.h, F1-F3).
#pragma once

#include <cstdint>
#include <string>

namespace CoopRogueModule {

// LICHII_COOP_TRIAL_DEV=1 (read once).
bool DevOn();
// The chat box's line (any thread): true when it was a /trial command, then done here and not sent as chat.
// Always false without the dev switch.
bool OnChat(const std::string& text);
// Each game frame (Hookshot's frame site), also with no session. Nothing to do: returns at once.
void Frame();

// The menu (P1b: Game rules > Game modes > Trial of Courage, at the title and in the pause tab, with no Host/Join).
// Not behind the dev switch: the row is the mode's entry. Any thread.
struct MenuTrial {
    bool offered = true;          // false: no save-folder switch (an emulator kit): "Not on this version."
    int state = 0;                // CoopRogue::RunState
    int wave = 0;
    std::uint32_t elapsed_ms = 0;
    std::string arena;            // the scene the run is (or would be) fought in
    std::string problem;          // StartProblem now ("" Start can be pressed)
    std::string result;           // at the result: "Wave 5   3:07   14 kills" (design 4.5)
    bool record = false;          // and it is a new record
};
MenuTrial MenuState();
// coop-options.ini's trial_arena (the menu's Options, read each time the tab shows): the arena the next Start uses.
// "" or a scene the run does not know: BarinadeStage (design-rogue-core 2's first).
void SetArena(const std::string& scene);
// Start run: refused with its line, else the trip (in game: autosave, title, run file, arena; on the title: Continue
// first, then the same trip). End run: the run ends (the trip home).
void MenuStart();
void MenuEnd();
// Again (P1c, at the result): a fresh run with the kit (Back is MenuEnd: the trip home).
void MenuAgain();

}  // namespace CoopRogueModule
