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
// The run (P1a, solo; coop_rogue_run.h, design 4.1). Still only with the dev switch (the menu rows are P1b):
//   /trial start          refused with StartProblem's line, else the run's gather: the /trial kit trip, 60 frames
//                         after the load the map change to the arena; in the arena the countdown (chat "get ready!",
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
//   With LICHII_COOP_ROGUE_DEV=1 in a Hyrule Field scene the rogue walk adds 'rogue: field live N frame ms F
//   samples/s S dropped D', 'rogue: far check awake a asleep s gone g' and 'rogue: ring fill asked A made M
//   waited W' (coop_rogue_spawn.h, F1-F3).
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "coop_rogue_run.h"

namespace CoopRogueModule {

// LICHII_COOP_TRIAL_DEV=1 (read once).
bool DevOn();
// The chat box's line (any thread): true when it was a /trial command, then done here and not sent as chat.
// Always false without the dev switch.
bool OnChat(const std::string& text);
// Each game frame (Hookshot's frame site), also with no session. Nothing to do: returns at once.
void Frame();

// ---- design-rogue-levelup P1 (coop_rogue_levels.h) ----
// The run as the level glue sees it (any thread, never waits on the trip's steps): nothing while idle (one load).
struct RunView {
    CoopRogue::RunInfo info;
    bool owner = true;      // solo / host: our game owns the run
    bool in_arena = false;  // trial_me phase in_arena (design-rogue-levelup: the pick screen is made from here on)
};
std::optional<RunView> RunNow();
// A kill's XP into the party's pool (design-rogue-hordes "OnKill(kind, elite, xp) to levelup's party pool"; host or
// solo, waves only). The levels gained (0: none, or not ours to add). Any thread.
// Dev (until the hordes' director calls it): "/trial xp <n>" adds n.
int AddXp(std::uint32_t points);

}  // namespace CoopRogueModule
