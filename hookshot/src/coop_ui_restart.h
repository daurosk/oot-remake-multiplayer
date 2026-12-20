// SPDX-License-Identifier: GPL-3.0-or-later
// The module's own restart through the kit's start file, on Longshot v4 (row 0072; design-longshot4-ui 2.2, group G2).
//
// On v3 the Mods tab's Reset game asked Hookshot's menu for its Restart (HOS_COOP_MENU_WANT_RESTART) and Hookshot's
// relaunch (host/hos_relaunch.c, our patch 0072) asked the kit's start file. v4 has no hos_relaunch.c: the game never
// starts a process of its own, only Longshot Builder starts it (v4 host/hos_close.c). So the module does the kit's part
// itself, with the same rule and environment block (hos_coop_restart.h, shared with v3's patch 0072), when the Squadala
// window's question is answered yes (`restart yes`, coop_ui_ipc_codec.h):
//   Windows (HOS_COOP_RESTART_KIT_SPAWN): "<kit>\Start Squadala.bat" started in a new console, out of the game's job,
//     with this game's environment plus OOT_COOP_RESTART_OF=<its pid> (scripts\start.ps1 waits for it to end) and
//     without the restart marks; then the game's clean close with exit code 0.
//   Linux (HOS_COOP_RESTART_KIT_EXIT): the game's clean close with exit code 75, on which start.sh starts itself again.
// The clean close is the host's hos_quit (v4 host/hos_close.c: the close tail, saves waited for, co-op's clean leave,
// then the exit with that code), handed to the module by the bridge through the optional export hos_coop_set_quit
// (patches-v4 0018). A game the kit did not start (or with no hos_quit) is not the module's to restart: the window asks
// Longshot's own restart (RestartAsk.kit false).
#ifndef COOP_UI_RESTART_H
#define COOP_UI_RESTART_H

namespace CoopUiRestart {

// The host's clean close with an exit code (v4 hos_quit: returns at once, the close runs on a thread of the host's).
using QuitFn = void (*)(int code);
// Set by hos_coop_set_quit (any thread, once at start); nullptr: none (v3's Hookshot, an older bridge).
void SetQuit(QuitFn quit);

// Which restart this game makes (HOS_COOP_RESTART_DIRECT / _KIT_SPAWN / _KIT_EXIT), from its environment and the kit's
// folder (hos_coop_restart_how).
int How();
// true: Restart() can restart this game through the kit (How() is not DIRECT and the host's close is known).
bool Kit();

// The kit restart now: Windows starts the kit's start file, then (both) asks the host's close with the kit's exit
// code. false when nothing was done (not a kit game, no close, the start file could not be started): logged.
using LogFn = void (*)(const char* line);
bool Restart(LogFn log);

// The game's clean close, with no restart: the host's close asked with exit code 0 (it stops co-op, waits for the saves
// and ends the process, on its own thread; the caller returns to the game). false: the game gave no close.
bool Close();
// The process ends now (a game that gave no close; the caller has stopped co-op): open streams written out, then no
// static destructor, and on Windows no other DLL's unload either (hos_coop_end.h). Does not return.
[[noreturn]] void EndNow();

}  // namespace CoopUiRestart

#endif
