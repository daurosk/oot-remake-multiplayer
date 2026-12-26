#pragma once

// The host's save for the guests (issue 167; docs/flags.md, "The host's save
// file"; coop/host/save_transfer.hpp).
//
// A guest's game reads and writes a co-op save folder, <title>-coop beside its
// own (lichii/patches/0006-coop-save-folder.patch calls SaveDirectory), so the
// host's save never goes over the player's own. On joining it asks the host
// for its save; the host sends its newest slot, and again to everyone after
// its own save load (once the game has saved after it).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace coop::net {
class Client;
struct Event;
}  // namespace coop::net

namespace CoopSave {

// Whether this game uses the co-op save folder. Where the folder is fixed when
// the game starts (the emulator): LICHII_COOP_HOST_SAVE=1 (play.ps1 sets it
// for a join, by address or invite code), else its own saves. Never from
// coop.ini's address (save::folder_choice). Where it can be switched while
// the game runs (SetSwitch: Hookshot), the session decides it in OnFrame.
bool UseCoopFolder();

// Hookshot (patch 0008): the folder the account save is mounted from now ("" none yet), and a re-mount of it
// from another folder (true when done). With them, a guest switches to <folder>-coop when it joins.
void SetSwitch(std::function<std::string()> root, std::function<bool(const std::string&)> remount);

// Each frame: whether Link is in the game (a loaded save): no switch then.
void NoteInGame(bool in_game);
// Rows 239/240/241 (coop_char_slots.h FixSavePick): puts a slot's progress.sav right before the game can read it (a
// Character Select pick whose model is not here becomes Link); returns a line for the log, "" when nothing changed.
// Run on the host's save a guest writes, and on every slot of the folder the game plays from each time the title comes
// up. Unset: nothing.
using SaveFixFn = std::function<std::string(std::vector<std::uint8_t>& progress)>;
void SetSaveFix(SaveFixFn fix);
// Player report 120, Hookshot's patch 0025 (hos_coop_fs_save_slot_opened): the count of opens of a slot's
// progress.sav on the account save, the last one's slot folder and whether it was a write, so the host sends the slot
// its game plays (save::PlayedSlot). Unset (the emulator, an older Hookshot): the newest slot on disk, as before.
using SlotOpenedFn = unsigned (*)(char* slot_dir, std::size_t cap, int* write);
void SetSlotOpens(SlotOpenedFn opened);
// Each frame, also without a session: takes the new opens and the load windows (cheap when there are none).
void PollSlotOpens();
// The host's save as it is NOW for a guest that asks (case 1 of the join's state): Hookshot says at start that it can
// ask our game for its own autosave (SetSaveRequests(true)); then a guest's ask while our file is played waits for
// that save (save::Planner's round), and Hookshot's game-thread step takes the request once (TakeSaveRequest) and
// makes the game's call (the EventTriggerRequestAutoSave node's own). Unset (the emulator): the save on disk at once.
void SetSaveRequests(bool on);
// Which ask the game-thread step takes (once): a guest's (the send waits for that save) or the test commands'
// `autosave` (AskOwnAutoSave); none when no file is played.
enum class SaveRequest { none, guests, test };
SaveRequest TakeSaveRequest();
// The test commands' `autosave` (rejoin-host-273-2) and a Trial of Courage Start: our game asked for its own autosave
// with the same call, at the game-thread step. False when it cannot be: on the title, or a runtime with no such call (the
// emulator). Also solo, with co-op off and after a session (it goes by the title, not by a session's frames).
bool AskOwnAutoSave();
// build-trial-start-cooldown-0144 (rca-trial-no-enemies-0144 fault 2): how our own ask stands at Hookshot's game-thread
// step (RequestHostAutoSave notes it; each AskOwnAutoSave starts it anew), for a Trial Start's wait (KitSaving).
// waiting: no answer yet (or none noted: the emulator); cooldown / off / other: the gate's step at its last refusal
// (its cooldown after a save; the game's autosave-off Bool, for good; anything else); taken: the gate took it, the
// game saves at its next step; ended: the ask's window ended refused. left_us: the cooldown still lasts about this
// long, at the rate it fell between two refusals (none: not measured yet, or it does not fall: the pause menu).
struct OwnAutoSave {
    enum class Gate : std::uint8_t { waiting, cooldown, off, other, taken, ended };
    Gate gate = Gate::waiting;
    std::optional<std::uint64_t> left_us;
};
void NoteOwnAutoSave(OwnAutoSave::Gate gate, std::optional<std::uint64_t> left_us = std::nullopt);
OwnAutoSave OwnAutoSaveWait();
// row 583: our game refused the guests' autosave ask for its cooldown after its own save, and that cooldown outlasts
// the round's window (Hookshot measured it): the round ends at once with our save on disk (save::Planner's
// end_round_cooldown), so the guests do not wait the whole window for nothing.
void EndSaveRoundCooldown();
// row 600/620: our game will save soon for the guests' ask (its gate took it, or only its player state refuses: a
// talk or a cutscene): the round waits past its first 6 s, up to save::Planner::kFreshSaveCapUs (extend_round).
void NoteSaveTaken();
// row 620: our game's own autosave-off Bool refuses the ask (gate step 2): the round ends at once with our save on
// disk (save::Planner::end_round_off).
void NoteSaveOff();
// rejoin-host-273-2: the title's slot fixes (rows 239/240/241) written into the folder the game already mounted
// (Longshot 3.1 plays a work copy made at the mount): RestageDue says the folder is to be mounted again, and the
// title's step calls RestageSaveFolder when the game is not reading its save list (the list is then re-read).
// (Also due with a newer save to take, below: ImportNewerSave first, then the folder is mounted again with it.)
bool RestageDue();
void RestageSaveFolder();
// design-rehost-newer-save-0153, the host of its own session: a save of this game that was played on without it is kept on
// this PC (save::KeptSave) and is newer than the save its load decided on. NewerSaveOffer: the first one waiting for the
// player's answer, for the Multiplayer tab's row (id "" none). AnswerNewerSave: Take puts it, with the player's own values,
// into a free slot of the player's own saves at the title's next idle step; the game's own load of that slot then decides
// for the group. Keep: the row goes, the copy stays kept. Nothing answers by itself and no slot is written over.
// Phase 3: a guest whose PC kept such a save offers it when it joins (SAVE_OFFER); the same row, and Take gets the file
// first. SetGroupSaveOffer: coop-options.ini group_save_offer (on unless turned off), for host and guest.
// Phase 4: Keep is remembered (group-saves/kept-older.txt), so that save is not asked about by itself again, in no later
// session either; AskNewerSaveAgain brings those rows back (turned_down: there are some).
void SetGroupSaveOffer(bool on);
struct NewerSave {
    std::string id;
    std::string help;
    std::string from;   // phase 3: the guest whose PC has it (of several the first: the chat line names all); "" on this PC
    bool turned_down = false;   // phase 4: a newer save the player answered Keep for (AskNewerSaveAgain)
};
NewerSave NewerSaveOffer();
void AnswerNewerSave(const std::string& id, bool take);
void AskNewerSaveAgain();
// The title's step, with the places the game's save list has per quest (its caption manager): the save taken is written.
struct SaveListPlaces {
    int normal = 0;
    int master_quest = 0;
};
bool ImportDue();
void ImportNewerSave(SaveListPlaces places);
// After it the game's list was read again: the slot folders it shows a save for (slot_NN), only when awaited.
bool SaveListAwaited();
void NoteSaveList(const std::vector<std::string>& listed);
// The Lobby tab's "Resync from host" (a guest; save::resync_check): taken at the next OnFrame, which asks the host
// again; the chat says how it goes. CanResync: the row can be pressed (a live guest of the session, on a switchable
// folder, not keeping its own race save); ResyncHeld: why not ("" it can), the line the press would say. RequestResync
// is true when the ask was taken (the row's note says so only then).
bool RequestResync();
bool CanResync();
std::string ResyncHeld();

// The host's save has been written whole into this game's co-op folder and (Hookshot) the game plays from it now:
// a title menu may load it. Before that a guest's game stays on its own folder.
bool HostSaveReady();

// The host's save is on its way: parts came in the last 10 s, or it is in and waits for the title's menu to be
// written and switched to. (A title waiting for it counts no wait time then.)
bool HostSaveComing();

// A303: a guest's host's save was asked for (whichever way) and is not in yet: until it is, the title offers this
// player's own saves (save::host_save_awaited).
bool HostSaveAwaited();

// The save folder the title lists now is the co-op one with the host's save, and no switch waits: Continue loads it.
bool TitleListsHostSave();

// The host said it has no save yet (a new game): nothing to wait for.
bool HostHasNoSave();

// Row 378b: this guest's session chose its own saves because the host's race mode is on (the folder choice itself says
// so): no host's save is asked or comes, so nothing may wait for one. LICHII_COOP_TEST_OWN_SAVE (a test) is not this.
bool KeepsOwnSaves();

// The file our game plays now is the group's save in the co-op folder (the title does not list that folder once the
// session is over, and the next join as a guest empties it), and the title brings this game back to its own saves.
// Whether a session is still on is not looked at: the menu asks as it ends one (CoopPause's "Co-op stopped" notes).
// False on the title, on its own saves (the usual host, a race guest), in a Trial of Courage trip, and on the emulator.
bool PlaysCoopSave();

// Hookshot: a session has chosen its save folder and is still connected (false before that, and once it ended:
// the host dropped, the link went, Leave). A title waiting for the host's save stops when it goes off.
bool SessionLive();

// That session is on and this game is its host (also one that took over when the host left).
bool HostsSession();
// Emulator thread, each frame with no session (solo, after the menu's Leave; also with a code mod): the session that
// chose the save folder is over. A guest on the co-op folder (the host's save) goes back to its own saves on the
// title's menu, never under a file being played (remount-leave; OnFrame does the same for a session that ended with
// its client still kept: a kick, a refused join, a host migration).
void SoloFrame();
// Row 63, Gold Skulltulas Not shared, a guest: the game plays from the co-op folder whose host's save was written with
// our race (coop_gold_mode.h), so the Skulltulas it shows are ours and the hook keeps the race from them.
bool PlaysRaceSave();

// Hookshot's title module, each pad poll: whether the title's menu is up. A guest switches to the host's save only
// then (never while a file loads).
void NoteTitle(bool title_up);
// What NoteTitle last said (false on the emulator, which has no title module).
bool TitleUp();
// fix-stuck-load-title-subscreen-0144: Hookshot's title module, from the title screen's own calls (CoopTitle OnTitle):
// the game's UITitleScreen lives, from its set-up to its deleting destructor (HOS_COOP_TITLE_GONE). A page of the title
// (Options) only hides it (NormalTitle.module: SeqOneShotSetScreenVisible Title_00 false) and stops its step, so
// TitleUp is false there while this stays true; a file pick (Continue, New Game, a host's save) unloads it
// (CloseTitle.module: SeqExecuteCloseAndUnloadScreen Title_00) as its load starts. False on the emulator.
void NoteTitleScreen(bool lives);
bool TitleScreen();
// On the title: its menu up or a page of it open over it (TitleUp || TitleScreen). Not on the title: play or a load.
bool OnTitle();
// The title's focused button as its step last saw it (-1: none yet this run), for the stuck-load record.
void NoteTitleFocus(int button);
int TitleFocus();
// Player report 124: true once after each switch of the save folder (every switch: a join's host's save, Resync from
// host, back to the player's own folder for a new session). Hookshot's title step then has the game re-read its save
// list (its caption manager: Continue and Load), as the game itself does at boot.
bool TakeSaveListStale();

// Hookshot's save-load wraps (patch 0024, hos_coop_save_load.h), from the game's thread: the game's own sequence
// nodes start loading a save (start) or say the save is in (!start). Every save the game loads: the title, the System
// menu's Load, Game Over's Try Again. The emulator never calls these.
void NoteGameSaveLoad(bool start);
// Game Over saved its last state (its Try Again or its Quit Game: SeqExecuteAutoSaveMgrLastGameOverSave). A save load
// after it with no title menu between (NoteTitle) is Try Again.
void NoteGameOverSave();
// How many times Game Over has saved its last state since boot (NoteGameOverSave), never reset: a reader keeps the
// last count it saw (row 350: the dbno machine's sign that our Link's death was the game's real one).
std::uint64_t GameOverSaves();
// Whether this Hookshot has all four wraps (its hello's bits); false on the emulator.
void SetNativeSaveLoads(bool on);
bool NativeSaveLoads();
// How many save loads the game has started since boot (NoteGameSaveLoad(true): the title's Continue/Load, the System
// menu's Load, Game Over's Try Again, the host's save), never reset: a reader keeps the last count it saw.
std::uint64_t SaveLoadStarts();
// The starts and loads since the last call (the session's flag watcher takes them).
// Only fresh ones: a start older than kGameSaveLoadFreshMs (the game's own start loads a save before any session) or
// a Game Over mark older than kGameOverFreshMs is dropped.
struct GameSaveLoads {
    unsigned starts = 0;
    unsigned loads = 0;
    bool retry = false;  // the save in is Game Over's Try Again (NoteGameOverSave, no title since)
};
inline constexpr long long kGameSaveLoadFreshMs = 30'000;
inline constexpr long long kGameOverFreshMs = 120'000;
GameSaveLoads TakeGameSaveLoads();
// Row 360 (the host, at its game's save load): whether the slot that load read (patch 0025, save::PlayedSlot) is a save
// of the playthrough in force until now (CoopGoldMode::Playthroughs: the slot's id against Current()). nullopt when
// either is not known (no slot read in the load, a slot never seen, no playthrough yet). Reads the slot opens first
// (PollSlotOpens), and runs before PlaythroughLocked moves the id in force to the loaded slot's.
std::optional<bool> LoadedSlotSamePlay();
// True once after each save load (the solo map keeper drops its baseline; with or without a session).
bool TakeKeeperSaveLoad();
// Once after each save load: whether it was Game Over's Try Again (rows 1949, A256: the save's quest steps put right,
// coop_saved_fights.h; with or without a session). Nothing: no load since.
std::optional<bool> TakeMendSaveLoad();

// (Navi) Solo or multiplayer saves: the Multiplayer tab's Settings page, "Saves". The multiplayer saves are their own
// folder beside the solo ones (<account>-mp; a guest's copy of the host's save is then <account>-mp-coop), first made
// as a copy of the solo saves. Switched on the title's menu with no file loaded and no session, and kept in
// coop-saves.ini beside coop.ini for the next start (put in force on the first title). Hookshot only.
// What it did, in plain words, for the menu's note.
std::string ChooseSaveSet(bool multiplayer);
// The saves chosen (as kept: in force from the title's menu on).
bool MultiplayerSaves();

// A guest's switch to the host's save that has not happened yet waits (the player picked a file on the title):
// never while that file loads. Once Link is in the game the hold ends; the switch still waits (never under a game
// being played) and goes when the player is back on the title's menu with no file loaded.
void CancelPendingSwitch(std::string_view why);
// The player is back on the title's menu with no file loaded (they backed out of their pick): the waiting switch
// goes again (the host's save, once in, is written and switched to on the title's menu).
void ResumePendingSwitch();

// Trial of Courage (design-rogue-core 3, P0): a run plays from a third save folder, <title>-trial
// (save::trial_dir_of), so no save of the run can reach the story folder. Hookshot only (the folder switch); on the
// title's menu with no file loaded only. SetTrial(true): the trial folder is mounted (its run file written BEFORE, while
// it is not mounted: Longshot plays a work copy made at the mount); a run holds it, so HomeFrame leaves it. false: back
// to exactly the folder the trip left (the own folder; the co-op folder of a guest, or of a host on the group's save),
// whatever the session is now. False when it could not be done (not on the title, a file loaded, no switch, the remount
// refused). `story_slot`: the slot the run file was made from, which a guest that joins during the run gets (empty: the
// newest of the folder left). Any thread.
bool SetTrial(bool want, const std::string& story_slot = {});
// trial-saves-trips-0144: from here to the title and until the way home's file is loading, only SetTrial switches the
// save folder: a role change, a reconnect, a host that left or the host's save coming in waits for the next title, as
// with a file loaded. False when `story_dir` is not the folder mounted now. DropTripHold: the trip ended before SetTrial.
bool HoldForTrip(const std::string& story_dir);
void DropTripHold();
// A run holds the trial folder (SetTrial(true) and no SetTrial(false) since).
bool TrialOn();
// The folder SetTrial last asked for is mounted, on the title's menu with no file loaded: for a run, the trial folder
// with a slot in it; after a run, a folder that is not the trial folder. The title's auto-load waits for it.
bool TrialFolderReady();
// The folder the game's account save is mounted from now ("" none known yet). Any thread.
std::string FolderNow();
// The slot folder our game plays (patch 0025's opens), else the newest slot of the folder mounted now; "" none.
std::string PlayedSlotDir();

// The emulator's save folder path for a user's account save (relative to the
// NAND, "/user/save/0000000000000000/<user>/<title>"): with the co-op folder
// on, the same path with "-coop" added. Any thread (the game's file service).
std::string SaveDirectory(const std::string& path, bool account_save);

// The real folder the emulator opened for the game's account save (the
// redirected one on a guest). Any thread.
void NoteSaveDir(const std::string& real_path);

// Network thread, under the session's lock: SAVE_ASK (host), SAVE_PART, SAVE_OFFER (host) and its answer (guest),
// PLAYER_LEFT (a waiting ask or offer goes), and the session's or the host's end. Only kept here, for the next OnFrame:
// never g_mutex, whose holders do file work (fix-slow-handler-event5-0152).
void OnEvent(const coop::net::Event& event, coop::net::Client& client);

// Emulator thread, each frame, with the client under the session's lock:
// `host_reset` is FrameReport::host_reset (on the host: its own save load).
// `host_kept` (row 360): the host loaded a save behind the group mid-session (FrameReport::save_load_kept): the
// group's progress went back into its game, so the guests get the host's next save, not the older file on disk.
// Sends what the host owes, a part a frame.
void OnFrame(coop::net::Client& client, bool host_reset, bool host_kept = false);

// One line for the log and chat when something happened (a save written, a
// transfer refused), or "".
std::string TakeNotice();

}  // namespace CoopSave
