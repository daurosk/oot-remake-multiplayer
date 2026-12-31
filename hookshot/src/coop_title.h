// SPDX-License-Identifier: GPL-3.0-or-later
// The game's title screen, in hookshot_coop.dll (docs/hookshot.md, "The
// Multiplayer tab"). Co-op itself is the Multiplayer tab of Hookshot's menu
// (coop_pause.h); the title only leads there. Patch 0004 tells the module when
// the game's UITitleScreen is up (hos_coop_title) and hands it the pad first
// (hos_coop_pad). The puppet pack's title has its own Host, Join and Co-op
// Settings rows: each opens the tab at that page. Without them a
// "(-) Multiplayer" prompt shows at the bottom left and Minus opens the tab.
// After a join the title says what the host's save is doing (CoopTitleMenu::SaveWait); nothing is pressed.
// The module stays loaded, co-op idle, when coop.ini names no server.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "coop_draw.h"
#include "coop_look.h"
#include "hos_coop_api.h"

namespace CoopTitle {

// At the module's start: the table.
void Init(const HosCoopApi* api);
// The kit's coop-options.ini as the launcher's variables, for the ones not
// set (the game started without Host.bat or play.cmd). Before co-op starts.
// No kit above the game (FindKit): the coop-options.ini beside longshot.exe.
void ApplyKitOptions();
// The coop-options.ini ApplyKitOptions reads: the kit's, or the one beside longshot.exe (a game with no kit of its own);
// none when neither is there.
std::optional<std::filesystem::path> KitOptionsFile();
// This game's own player file, coop-player.ini (CoopTitleMenu::PlayerKey: the controller, the keyboard, the look), when
// it has one: a local co-op game (v3 <game>\local-players\playerN, Longshot 4 <profile>\squadala: PlayerOptionsDir) or
// a Nucleus Co-op instance.
std::optional<std::filesystem::path> PlayerOptionsFile();
// The coop-options.ini text this game goes by: KitOptionsFile's, with coop-player.ini's lines over it.
std::string ReadKitOptions();
// KitOptionsFile's text for Host's server_allow and server_bind; nothing when the file is there and could not be read.
std::optional<std::string> ReadHostOptions();
// `text` (ReadKitOptions' after an edit) written back: the player's keys to coop-player.ini when there is one, the rest
// to KitOptionsFile. False when a file could not be written (or there is neither file); the name of each file that could
// not be is added to *failed (", " between) when given.
bool WriteKitOptions(const std::string& text, std::string* failed = nullptr);
// The file Link's look is saved to (SaveLook) and read from at the start (coop_look_live): KitOptionsFile, else
// coop.ini. One place, so the two never differ (row 198).
std::filesystem::path LookFile();
// The text Link's look is read from at the start: ReadKitOptions when there is a kit's or a player's file, else coop.ini.
std::string LookText();
// The look the player chose in the pause menu (coop_look.h), written to the
// kit's coop-options.ini (else coop.ini) so the next start keeps it (the
// title's Settings page reads the files when it opens). The calc thread.
void SaveLook(const CoopLook::Look& look);

// hos_coop_title: the game's calc thread (ctx may call()).
void OnTitle(void* ctx, std::uint64_t screen, int event);
// hos_coop_pad: player 1's pad before the game gets it; what the game gets.
std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4]);

// A join connected: the title says what the host's save is doing until it is
// in (nothing is pressed: the player loads a save themselves when the chat
// says Success). True when the title is up now (the menu should close).
bool StartSaveWait(const std::string& host);
// The seed gate's offer came (a join refused for the randomizer seed, coop_pause.cpp): co-op's Join page opens on the
// title's own buttons, where the offer is (or the page already open goes to Join). Any thread: only marks it for OnPad.
void AskJoinPage();
// The launcher's host with mode = trial (coop_session_request.h): the Trial of Courage page opens on the title's own
// buttons at OnPad's next read; B leaves to Multiplayer's rows, on Host. For kTrialPageMs only. False: the title has no buttons of
// ours (an older pack): the page is not opened here. Any thread.
inline constexpr std::uint64_t kTrialPageMs = 60000;
bool AskTrialPage();
// Co-op stopped: the title's line goes.
void StopSaveWait();
// The host ended the session and co-op leaves by itself: as StopSaveWait, but a wait for its save becomes the line that
// its game ended.
void HostEndedSaveWait();
// A join with a file loaded went back to the title (CoopPauseTab::ToTitle): once the host's save is in and the title's
// menu is up, its Continue is chosen for the player (the host's save loads), within kAutoLoadMs. Any thread.
inline constexpr std::uint64_t kAutoLoadMs = 180000;
// Trial of Courage (design-rogue-core P0, 'trial'): the same presses for the run file (or, back from a run, the story
// save) once the folder SetTrial asked for is mounted (CoopSave::TrialFolderReady); no session is needed or waited for.
void LoadHostSaveOnTitle(bool test = false, bool trial = false);
// One of co-op's runs presses the game's menu for the player now (coop_nav_lock.h: the title's load, the way back to
// the title, F6's run, the Characters hop): the game's menu mouse neither points nor clicks (hos_coop_menu_mouse_held,
// Longshot patch 0030). Any thread.
bool MenuMouseHeld();   // (test: no session; the save as it is (LICHII_COOP_TEST_TO_TITLE))
// The title waits for the host's save (Longshot patch 0028's hold, hos_coop_title_hold).
bool SaveWaitWaiting();
// Player 1's buttons before the code mods' holds come off (coop_pad_order.h step 2), for the player's own A on the
// title (CoopTitleMenu::PlayerChoice): an A on a title button that is not a co-op row drops a guest's pending switch to
// the host's save (also when a code mod holds it: Save Profiles' file select takes that A), and one on the title's
// first button (Continue, or Start in the title's own menu) makes a code mod's button choice the player's for
// PlayerChoice::kWindowMs, so co-op being busy at the title does not refuse it (a mod's own choice with no A from the
// player before it, as at the game's start, is still refused). The window ends once Link is in the game, when a join
// starts (StartSaveWait) and when the host's save is offered again (the player backed out of their pick).
void NotePlayerPad(std::uint64_t buttons);
bool PlayerChoseLately();

// Co-op's own rows are on the title's buttons now (Multiplayer's rows, or a page of co-op's menu): the title's first
// button is not the game's Continue then, so a code mod is not given the title screen nor holds the pad there (Save
// Profiles took the A of a click on co-op's first row for its file select, a test run 2026-11-20). Any thread.
bool RowsOurs();
// The title's menu is up with its focus off its first button (Continue, or Start): a code mod's hold for that button
// (Save Profiles' A and +) is late letting go, and took the click on Multiplayer the mouse made just after passing
// over Start (a tester clicked it twice). Any thread.
bool FocusOffFirst();
// The title's menu is up (the game's UITitleScreen, its step running). Any thread.
bool Up();
// A test's view of the title (LICHII_COOP_TEST_STATE=1): "key=value" words, one line.
std::string TestState();

// This PC's own id for rejoining (coop.ini client_id, made once): the module's
// join helper uses the same nonce and port for the same invite with it.
std::string ClientId();

// A code mod changed the save folder's files (coop_mod_api.h reload_save_list): the game re-reads its save list at
// the title's next step, as after co-op's own switch of the folder. False (nothing asked) when the title is not up:
// the read runs only at the title's step. Any thread.
bool AskSaveListRead();
// The game's save list is read: no re-read asked or running, and the game's own state says read. Any thread.
bool SaveListReady();

// What to draw: the prompt, or the host's save loading; nothing when the
// title is not up.
std::optional<CoopDraw::TitleView> View();

}  // namespace CoopTitle
