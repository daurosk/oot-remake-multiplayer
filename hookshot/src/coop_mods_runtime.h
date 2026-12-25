// The mod loader inside hookshot_coop.dll (docs/mods.md): the one Loader (the
// Mods tab's rows) and the one plugin Host, started with the module, driven
// from its exports. coop_hookshot.cpp calls these and nothing else of the
// loader.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "coop_mod_plugins.h"
#include "coop_mod_screens.h"
#include "coop_mods.h"
#include "coop_rando.h"
#include "hos_coop_api.h"
#include "hos_coop_draw.h"

namespace CoopRandoTool {
class Tool;
}

namespace CoopModsRuntime {

// Once, when the module stays loaded (hos_coop_start answers 1): reads the mods folder (HOS_MODS, else "mods" beside
// hookshot.exe) and logs one line per mod. The code mods start at the first Frame (by then the exe has told its hooks).
// HOS_COOP_MODS_CODE=0: no code mod is loaded (game files and the tab still work).
void Start();
void Stop();

// nullptr before Start.
CoopMods::Loader* Loader();
CoopRando::Rando* Rando();  // the built-in randomizer: its status line for the tab
// The randomizer's settings in words (design-rando-settings-menu-0143 phase 1): what a settings string holds, as the
// installed OOTRR reads it (CoopRandoTool::Tool::SummaryOf); "" until known or without OOTRR. Cheap: every frame.
std::string RandoSettingsSummary(const std::string& settings_string);
// The installed OOTRR's settings tool (design-rando-settings-menu-0143 phase 2: the Customize settings pages); null
// before Start.
CoopRandoTool::Tool* RandoTool();
// Row 280 (coop_part_fallback.h): the line of each mod the running game uses whose part the kit made with files left
// out (the game's own used), for the banner and the Mods tab. Read once, at the first call after Start (the kit
// writes it before the game starts); empty before Start.
std::vector<std::string> PartFallbackLines();

// Seed gate (docs/seed-gate.md, coop_seed_gate.h): the answer to a join refused for the randomizer seed, as this
// game's own choice (it stays so after the restart: the player's own randomizer settings, the Mods tab's).
// AdoptSeed: the host's values (`seed`, `preset`, `settings`: a settings string or "") become this game's own and the
// randomizer on: its seed is built in the background when it is not built yet, and switched on (the first row) with
// every other seed folder off. SeedsOff: the randomizer off and every seed folder off (also one put in by hand). False
// (and `problem`) when a setting or a switch could not be written.
bool AdoptSeed(const std::string& seed, const std::string& preset, const std::string& settings, std::string* problem);
bool SeedsOff(std::string* problem);
// The OOTRR-* folders on now (CoopRando::IsOotrrFolder: OOTRR's own output put in by hand, no seed co-op counts), for
// the seed gate's question (fix-seed-builds-old-one-0144). Not with the menu's lock held: the loader's rows are copied.
std::vector<std::string> HandSeedsOn();
// How AdoptSeed's seed stands: still building (`status` the randomizer's line), ready (its folder `folder` built and
// switched on for the next start), or failed (`status` says why: its build's own failure line or what the randomizer's
// settings plan instead, CoopRando::Rando::For; never a line left from an earlier step).
struct Adoption {
    bool building = false;
    bool ready = false;
    std::string status;
};
Adoption Adopting(const std::string& folder);

// The module's exports' parts. Each is cheap when no code mod registered for it.
void Frame();                                   // the calc thread, every frame (HOS_COOP_SITE_FRAME)
// A guest's mods are being matched to the host's (the notice, then the restart): the host's save does not load by itself
// meanwhile, or the player would be in play with the mods still on. Any thread, no lock.
bool MatchHoldsLoad();
// What the match says on the title's own hint line, where no chat shows (CoopMatchHost::TitleNote): `now`: in place of
// what the line says else; not `now`: only where it says nothing else. Any thread; not under the title's lock.
struct MatchTitle {
    std::string line;
    bool now = false;
};
MatchTitle MatchTitleLine();
bool Key(std::uint32_t vk, bool repeat);        // the window's thread: true when a mod took it (down only on Hookshot)
bool OverlayWanted();
void Overlay(const HosCoopDraw& d);             // the render thread, after co-op's own drawing
// Hooks (hos_coop_world.h wraps, once patch 0005 is in): the exe's hooks as bits (HOS_COOP_WORLD_HELLO's b), then each
// wrapped call.
void SetHooks(std::uint64_t bits);
int Hook(std::uint32_t id, int phase, std::uint64_t* x);
bool Hooked(std::uint32_t id);

// (mod API v2, docs/mods.md "Menu screens") The game side, once at the module's start: its table (the game calls) and
// co-op's own answer whether a mod may choose a button now (nullptr: free; else why not: hosting, joining, the host's
// save on its way, as Skip title screen's hold).
void SetGame(const HosCoopApi* api, std::function<const char*()> coop_busy);
// Patch 0030's call for every menu screen's update (the game's thread; ctx may call()). Nothing is read when no mod
// asked for screens.
void Screen(void* ctx, std::uint64_t screen);
// hos_coop_pad: player 1's buttons as our pause page passed them on (the mods' screens see them), then the buttons the
// mods hold from the game now (COOP_MOD_HOLD_ALL: the sticks too), 0 none.
void NotePad(std::uint64_t buttons);
std::uint64_t HeldButtons();
// (mod API v5, coop_mod_labels.h) The code mods' labels (CoopModPlugins::Host::Labels; empty while no host runs),
// and dropping them (a scene change, the title; API v6: an actor gone, only that very label: `serial`). Any thread.
CoopModPlugins::LabelSnapshot Labels();
void DropLabels(const std::string& why);
void DropLabel(std::size_t mod, std::uint32_t slot, const std::string& why, std::uint64_t serial = 0);

// (mod API v2) Whether a save screen's file select runs now: a code mod whose mod.json says "file_select": true and
// that asked for the game's menu screens (the title's own menu then has one Start row, CoopTitleMenu::MenuFor). Any
// other menu-screen mod is not one. Takes no lock of co-op's.
bool FileSelectRuns();

// A screen's own menu sound by name on its update (ctx may call()), with the caller's game table:
// CoopModScreens::PlaySound through api's scratch + call (the user's search, then the screen sound call). The mod API's
// play_sound, the - menu's pages and strip, and the title use it (row 424: what the game did, read from the search).
CoopModScreens::Sound ScreenSound(const HosCoopApi* api, void* ctx, std::uint64_t screen, const char* name);

}  // namespace CoopModsRuntime
