// SPDX-License-Identifier: GPL-3.0-or-later
// The Multiplayer tab of Hookshot's own menu (docs/hookshot.md, "The
// Multiplayer tab"): Host, Join, Local co-op and Settings, worked from the
// pad, the keyboard or the mouse, so nobody edits files or runs a .bat to
// play together. This file is the tab's logic only (no game, no files, no
// network), so the tests drive it: the module (coop_pause.cpp) hands it the
// player's presses and what the session is doing, carries out its requests
// (host, join, leave, save the settings) and gives Hookshot its View to draw
// (hos_coop_menu.h). Not thread-safe: the module guards it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "coop_look.h"
#include "coop_look_menu.h"
#include "coop_title_menu.h"

namespace CoopPauseMenu {

enum class Input { kUp, kDown, kLeft, kRight, kDecide, kBack, kPaste, kErase };
enum class Page { kMain, kHost, kJoin, kLocal, kSettings, kCommands, kCustomize, kFind,
                  // design-menu-ux 3.1 (G2b): the tree's new pages
                  kYourGame, kInvite, kConnection, kRules, kQuestion,
                  kSetYou, kSetVoice, kSetControls, kSetMap, kSetHosting, kSetGame,
                  // design-menu-ux 3.1 (DESIGN QUESTION 12-07): Your game > Who can join; Game rules > Down but not
                  // out, Shared items, Difficulty
                  kWhoCanJoin, kDownButNotOut, kSharedItems, kDifficulty, kCustomDifficulty,
                  // Game rules > Game modes: Race mode and Heroes vs Villains (docs/heroes-villains.md "Host
                  // options"), two pages of rows while Heroes vs Villains is on
                  kGameModes,   // (kFind: the Join page's Find a game)
                  // design-native-tabs-redesign P2 (pages <= 7 rows): Join a game > Type an address (Address, Port,
                  // Password, Join), and a found-games list's List options (Search, Show, Sort, Refresh). Off the
                  // title, kFind is the list of one kind (Friends, Games near you or Public games: section_).
                  kAddress, kFindOptions,
                  // design-rogue-core P1b: Game rules > Game modes > Trial of Courage (Arena, Start run / End run)
                  kTrial,
                  // design-trial-feats-0153: Trial of Courage > Feats (goals, progress, Done, what they give), pages of 7 rows
                  kTrialFeats,
                  // design-hv-setup-menu-0144: Heroes vs Villains' setup page (from Game modes and the title's Host a
                  // game) and its More rules (the values' pages)
                  kHvSetup, kHvRules,
                  // design-ingame-bug-report-0153: Report a problem (Settings' row, or the window's key in play)
                  kReport };

// The chat's commands, as the Commands page lists them (docs/setup.md "Chat
// commands"): what is typed, and what it does. A new command adds its line here.
struct Command {
    const char* typed;   // "/teleport <player>"
    const char* help;    // one short paragraph
};
const std::vector<Command>& Commands();
// The help of the main page's rows that open a page (Local co-op, Settings, Customize Link, Commands): the same words
// on the - page's Settings and look rows (CoopPauseTab::MenuTabHelp), one source.
inline constexpr const char* kLocalHelp = "Two players on this PC.";
inline constexpr const char* kLocalLeaveHelp =
    "Local co-op starts its own game: stop hosting or leave this game on the Your game page.";
inline constexpr const char* kSettingsHelp = "Your name, Link's look, players, voice, the chat key, controls and the map.";
inline constexpr const char* kCustomizeHelp = "A colour for each part of your gear. Left and Right try colours; A picks your own.";
// guest-leave-to-title-0153: a guest's Leave that walks to the title (Session::leave_to_title), a migrated host's, and
// the Title screen row (Session::title_row).
inline constexpr const char* kLeaveToTitleHelp =
    "Leaves your friend's game and returns to the title screen and your own saves.";
inline constexpr const char* kLeaveHostNowToTitleHelp = "Leaves the game and returns to the title screen and your own saves.";
inline constexpr const char* kTitleRowHelp =
    "You are still in your friend's save. Returns to the title screen and your own saves.";
// design-join-in-game-save-first-0153: Join a game's rows while the player's own file is loaded (Session::save_first).
// One sentence each: both of the design's ran past the caption's 4 lines.
inline constexpr const char* kJoinSavesHelp =
    "Saves your game, joins, then loads your friend's save from the title screen.";
inline constexpr const char* kPasteSavesHelp =
    "Pastes the code, saves your game, joins, then loads your friend's save at the title.";
inline constexpr const char* kRejoinSavesHelp =
    "Saves your game, joins your last co-op game, then loads your friend's save at the title.";
inline constexpr const char* kReportHelp = "Tells the Squadala team what went wrong, with a picture if you took one.";
inline constexpr const char* kReportNotReady = "Pick what it is about, or type at least 10 letters, first.";
inline constexpr const char* kCommandsHelp = "The chat's commands, and the key that opens the chat.";
// The word the play-test bridge's `menu` state member shows for a page (docs/playtest.md): "main", "host", "join",
// "local", "settings", "commands", "customize", "find", and G2b's "your-game", "invite", "connection", "rules",
// "question", "set-you", "set-voice", "set-controls", "set-map", "set-hosting", "set-game", "who-can-join",
// "down-but-not-out", "shared-items", "difficulty", "game-modes", P2's "address", "find-options", "custom-difficulty",
// design-hv-setup-menu-0144's "hv-setup" and "hv-rules", design-rogue-core P1b's "trial" and
// design-trial-feats-0153's "trial-feats", design-ingame-bug-report-0153's "report"
// (words with '-': the test parsers take [\w-]+).
const char* PageWord(Page page);
// The key that opens the chat box, in words, from LICHII_COOP_CHAT_KEY ("T"
// by default; "off": none).
std::string ChatKeyWords(const std::string& chat_key);
// The Settings page's Microphone row (shown while voice chat is on): its
// choices in order: Default ("": Longshot's Insert menu's microphone) first,
// then the microphones listed now (each name once), then the chosen one when
// it is not among them (kept by its name while it is unplugged).
std::vector<std::string> MicChoices(const std::vector<std::string>& listed, const std::string& chosen);
// What the row shows: "Default", or the name cut to kMicChars characters
// ("..." at its end), with " (not connected)" when it is not listed.
constexpr std::size_t kMicChars = 28;
std::string MicWords(const std::string& chosen, const std::vector<std::string>& listed);
// With the voice's state after it (SetVoiceStatus's words), unless the name already says "(not connected)".
std::string MicWords(const std::string& chosen, const std::vector<std::string>& listed, const std::string& status);
// The most bytes one of the title's own buttons shows (CoopTitleNative::RowText cuts a longer row, "..." at its end).
constexpr std::size_t kTitleRowBytes = 40;
// design-longshot4-ui 0028: the Settings page's first lines while Longshot's Skip title screen is on (SetSkipTitle).
inline constexpr const char* kSkipTitleNotes[] = {"Skip title screen is on.", "Host or Join: pause > Multiplayer."};
// A game's name on a title row that has `rest` bytes after it ("1/4  Public", " asks for a password"), so the row's own
// words are never the part cut: "room (host)" when it fits, else without " (host)", else the name cut, "..." at its end.
std::string TitleGameName(const std::string& name, const std::string& host, std::size_t rest);
// The Host page's Level row (docs/play-online.md "Difficulty"): Easy, Normal, Hard, Custom, in that order (0-3),
// as the host's choice shows it, and the choice at one of them ("Scale with players" is its own row). Custom from
// another starts at that level's values, so the sliders open where it was.
// (protocol types only here: coop_difficulty.h uses std::max, which a file with windows.h before this one breaks)
constexpr int kDifficultyRows = 4;   // the Level row: Easy, Normal, Hard, Custom
// The Find a game page (Hookshot's menu, F1) lists this many games a page, under a "Page  < 2/3 >" row that Left and
// Right (or A) turn, round (row 264, coop_list_pages.h: every game list pages; none runs on under the menu's scroll).
// The title's own Join list pages on its buttons instead (CoopTitleNative::LookFor). Five: with List options and the
// Page row the page is the sheet's 7 rows (fix-menu-nits-pages-0141 M12; 8 made 10, the last 3 under the card).
inline constexpr int kFindPerPage = 5;   // (4 under the Section row: FindPerPage)
// design-lobby-sections-0144: the list the Find page shows; one value. The title's Browse games also has All (its
// default: the friends' games first, then this network's and the relay's).
enum class Section { kAll, kFriends, kNear, kPublic };
int DifficultyIndex(const coop::protocol::DifficultyChoice& choice);
coop::protocol::DifficultyChoice DifficultyAt(const coop::protocol::DifficultyChoice& now, int index);
// The session's difficulty as CoopDifficulty::Get says it (its State, field for field).
struct DifficultyState {
    bool connected = false;   // in a session, and the server has said its difficulty
    bool can_edit = false;    // we host
    coop::protocol::DifficultyChoice choice;
    coop::protocol::DifficultyValues values;
    // Not in a session: this player's next lobby's (CoopDifficulty::NextLobby), what the lobby-creation rows set.
    coop::protocol::DifficultyChoice next;
};

struct Request {
    // kHost: start the server and join it. kJoin: `text` is the code or the
    // address (CoopTitleMenu::ReadJoin says which). kLeave: stop hosting, or
    // leave the friend's game. kSave: write options() to the files. kLook:
    // `text` is the colour chosen for Link ("" the player number's); worn when
    // the menu closes. kPaste: hand the clipboard's text to Paste.
    // kCopyInvite: the session's invite code onto the clipboard. kPasteAnswer:
    // the friend's ANSWER CODE from the clipboard to the host. kCopyAnswer: a
    // guest's answer code (its host could not be reached) onto the clipboard.
    // kCopyLan / kCopyVpn: the line for friends on the same network / on a
    // VPN with the host onto the clipboard. kController / kKeyboard: the next choice of this game's
    // controller / keyboard (CoopInput::CycleController / CycleKeyboard),
    // applied and saved by the module, which then hands the new rows back
    // (SetInputRows). kLookParts: look() is the look chosen on the Customize
    // page (coop_look_menu.h); worn when the menu closes. kSetPassword: `text` is the host's new join password, "" for
    // a random one (CoopPause::SetJoinPassword; never logged). kAllow / kDeny: the oldest player asking to join let in or
    // turned away (the chat's /allow, /deny); `text` is their name. kRefreshFound: the Find page's list asked again.
    enum class Kind { kHost, kJoin, kLeave, kSave, kLook, kPaste, kCopyInvite, kPasteAnswer, kCopyAnswer, kCopyLan,
                      kController, kKeyboard, kLookParts, kCopyVpn,
                      kNgPlus,     // (Navi) kNgPlus: `text` is the New Game+ level chosen (coop_ngplus.h)
                      kSaveSet,    // (Navi) kSaveSet: `text` "multiplayer" or "solo" (CoopSave::ChooseSaveSet)
                      kSetPassword, kAllow, kDeny, kRefreshFound,
                      kCopyHvSetup,    // the Heroes vs Villains setup's "hv setup:" line onto the clipboard (CopyLine)
                      // kChat: `text` is a chat command line ("/pvp on", "/dbno time 60"), sent as the chat box sends
                      // it (CoopHook::SendChat), so a host row and the command are one path and the chat line says
                      // what changed; the server takes it from the host only.
                      kChat,
                      kDifficulty,     // kDifficulty: `text` the host's new choice (CoopDifficulty::FormatChoice)
                      kCharAges,       // kCharAges: "on", "off", "child=N" or "adult=N" (coop_char_ages.h)
                      // kLocalStart: `text` is how many games this PC runs (kLocalFewest to kLocalMost), this one
                      // included: this game hosts them (when it does not yet) and the launcher starts the missing ones;
                      // "N 2,3": Place the windows' second press, confirming LocalGames::confirm (row R2)
                      kLocalStart,
                      // Seed gate (docs/seed-gate.md, SetSeedOffer): kSeedYes: the offer's Yes (build the host's seed,
                      // or turn the randomizer off); kSeedNo: the offer dropped (Back); kSeedOk: the done page's Okay
                      // (the game closes).
                      kSeedYes, kSeedNo, kSeedOk,
                      kOpenLobby,   // (G2b) Your game's Players row: the module shows the Lobby tab; text "let-in":
                                    // the "NAME asks to join" row, the Lobby's Let in page (Let in / Refuse)
                      kResync,      // (G2b) a guest's Resync from host
                      // design-rehost-newer-save-0153: the host's answer on a newer save kept on this PC: "take <id>" or
                      // "keep <id>" (CoopSave::AnswerNewerSave); "ask": the ones turned down again (AskNewerSaveAgain)
                      kNewerSave,
                      kUnstuck,     // design-unstuck-row-0143: Your game's Unstuck (the module sends "/unstuck")
                      // design-rogue-core P1b: Game modes > Trial of Courage's Start run / End run (CoopRogueModule)
                      kTrialStart, kTrialEnd,
                      kTrialAgain,   // design-rogue-core P1c: the result's Again (its Back is kTrialEnd)
                      // design-trial-guest-page-0145 P2, a guest: Leave run (the result's Back too) / Rejoin run
                      kTrialLeave, kTrialRejoin,
                      // design-rando-settings-menu-0143 phase 5 (Q4): the Host page's Randomizer settings: the module
                      // puts the Mods tab on the randomizer's page and says where it is
                      kOpenRando,
                      kCopySteam,     // design-steam-relay-0144 phase 2: the host's Steam code (and password) copied
                      // design-custom-models-0145 phase 2: kModel: `text` the custom model to wear from the next start
                      // ("" Link): the module writes it to the kit's coop-model.txt. kRestart: Longshot's own Restart
                      // (CoopPause::WantRestart), as the Mods tab's.
                      kModel, kRestart,
                      // steam-opt-in-0151: the player's Use Steam answer (the question page, Settings' Use Steam row):
                      // `text` "on" or "off" (options().steam set too); "on\n<code>": a Steam code join that waited
                      // for the answer goes on
                      kSteam,
                      kJoinUnsaved,   // design-join-in-game-save-first-0153: the join whose save was refused, without it
                      kStaySaving,    // ... No to that: the next Join tries the save again
                      kToTitle,       // guest-leave-to-title-0153: the Title screen row
                      // design-ingame-bug-report-0153: the Report a problem page opened; its Send (report_draft()); its
                      // Cancel (the draft is empty by then; `text` "close": the key had opened it, the window closes)
                      kReportOpen, kReportSend, kReportCancel
    };
    Kind kind = Kind::kHost;
    std::string text;
};

// What co-op is doing, as the module sees it each frame.
struct Session {
    enum class State {
        kOff,        // not in a game
        kStarting,   // Host was pressed: the server is starting
        kHosting,
        kJoining,    // Join was pressed: trying the host
        kWaitHost,   // the host must take this game's answer code first (`code`)
        kJoined,
        kFailed      // hosting or joining did not work (`lines` say why); as kOff otherwise
    };
    State state = State::kOff;
    bool hosting = false;      // what was tried last: Host (else Join); tells a failed Host from a failed Join
    bool public_game = false;  // hosting: the game was started as a public game (HosCoopHostOptions::public_game)
    // hosting: the game was started as Steam friends only (HosCoopHostOptions::friends_only, design-lobby-sections-0144
    // phase 2): the Steam code and the password are the way in; no invite code, network address or answer code rows
    bool friends_only = false;
    // design-join-in-game-save-first-0153: a join now saves the player's own file first (CoopAutoRejoin::BeforeJoined);
    // `saving`: one waits for that save; `unsaved`: the last one's save was refused.
    bool save_first = false;
    bool saving = false;
    bool unsaved = false;
    // Join NAME again goes back into the game whose link kept dropping (CoopAutoRejoin::WayBack): it saves nothing first
    // and keeps the game being played.
    bool rejoin_keeps = false;
    // guest-leave-to-title-0153: a guest's own Leave walks to the title now (the file played is the friend's save);
    // `title_row`: that save is still played, so once out of the game the first page has a Title screen row.
    bool leave_to_title = false;
    bool title_row = false;
    bool by_launcher = false;  // co-op came with the game's start (Host.bat, Join.bat, coop.ini): Leave ends it for this run
    // kJoined: why Resync from host is held off now ("" it can be pressed: CoopSave::ResyncHeld). The page's state is
    // the join's; this is the save's own answer (row 620: a host migration, a reconnect, a fixed save folder, race mode).
    std::string resync_held;
    // hosting: a newer save of this game waits for the player's answer (CoopSave::NewerSaveOffer; "" none) and its help.
    // newer_save_from: the guest whose PC has it ("" this PC).
    // newer_save_down: there is one the player answered Keep for (Shared items: Ask again).
    std::string newer_save, newer_save_help, newer_save_from;
    bool newer_save_down = false;
    // design-unstuck-row-0143: in a live session, why Unstuck is held off now ("" it can be pressed:
    // CoopTeleport::UnstuckHeld, the hook's last plan).
    std::string unstuck_held;
    // kJoined: the server's HOST message names this game (CoopLobby's seen.host == seen.self, never 0): a host migration
    // made it the session's host (fix-host-migration-page-0141). The server is another game's or a coop_server: no code,
    // password, port or player cap of its own (RoleOf: Role::kHostNow).
    bool host_now = false;
    // kJoined: the server has no hosting game (design-official-game-host-rows-0145, CoopLobby seen.no_host): host_now
    // is false for every game, and the words say nobody hosts ("This public game has no host.", "The server sets this").
    bool no_host = false;
    std::string host_name;     // kJoined: the name of the player who hosts now ("" not heard yet: the name kept for a rejoin)
    int players = 0;           // in the session, this one included (0: not known)
    std::string code;          // the invite code (hosting), or the answer code (kWaitHost)
    bool code_done = false;    // hosting: the code's making ended (an empty `code` then: none could be made)
    bool no_code = false;      // hosting: this session makes no invite code at all (local co-op: this PC's games only)
    // design-steam-relay-0144 phase 2: the Steam link program sits next to the module and steam = on (Join a game's
    // Steam friends row); hosting: its Steam code ("" none yet) and HosCoopStatus::steam_state (0 off, 1 starting,
    // 2 ready, 3 failed). The Code row keeps the other code (room, join code or invite code) for friends without Steam.
    bool steam_link = false;
    // steam-opt-in-0151: the Steam link program is in this kit, whatever the player's answer (CoopSteamLink::
    // HelperProgram): Use Steam is asked (options().steam 0) and shown in Settings only then. steam_link: here and yes.
    bool steam_here = false;
    std::string steam_code;
    int steam_state = 0;
    std::vector<std::string> lines;   // what it is doing or what went wrong, in plain words
    std::string password;      // the host's join password while it hosts ("" none): shown on A, never logged
    std::vector<std::string> asking;  // who asks to join this host now, oldest first (CoopLobby::Asking)
    // The session's rules in force (the server's, as CoopPvp::On and CoopDbno::Current hear them), for the host rows
    // of Co-op settings; `rules` false: not heard yet (not in a session), the rows show what the next Host uses.
    bool rules = false;
    bool pvp = false;
    bool party_wait = false;   // wait for the party in this session (CoopPartyWait::On)
    bool gold_own = false;   // Gold Skulltulas not shared in this session (CoopGoldMode::InForce)
    bool race = false;       // race mode in this session (CoopRaceMode::InForce)
    bool floor_switches = true;   // shared floor switches in this session (CoopSwitchStandMode::InForce)
    bool pickups_shared = false;  // the host's item pickup rule in this session (CoopPickupShare::Setting)
    bool pause_world = false;     // the world runs in menus in this session (CoopPauseWorldMode::InForce)
    coop::protocol::HvSettings hv;   // Heroes vs Villains in this session, on = staged or started (CoopHvMode::Wanted)
    // design-hv-setup-menu-0144: the setup's stage, the server's last check (CoopHvSetupGame::Now), this player's number
    // and whether a Start waits for its answer.
    coop::protocol::HvStage hv_stage = coop::protocol::HvStage::off;
    std::optional<coop::protocol::HvPreflight> hv_preflight;
    std::uint8_t self_number = 0;
    bool hv_starting = false;
    // Phase 2, the Place row: bit i = coop::protocol::kHvPlaces[i] entered on this save (CoopHvPlaceGame::Entered;
    // nothing: no save in play), and each place's name as the game says it (empty: the table's).
    std::optional<std::uint16_t> hv_entered;
    std::array<std::string, coop::protocol::kHvPlaces.size()> hv_place_names;
    coop::protocol::HvSide side = coop::protocol::HvSide::hero;   // this player's side (the server's SIDE_STATE)
    struct SidePlayer {
        std::uint8_t number = 0;
        std::string name;
        coop::protocol::HvSide side = coop::protocol::HvSide::hero;
        bool operator==(const SidePlayer&) const = default;
    };
    std::vector<SidePlayer> sides;   // Heroes vs Villains staged or started: everyone, for the setup page's rows
    bool round_running = false;                                     // a Heroes vs Villains round runs
    bool dbno = true;
    int dbno_bleed_s = 45, dbno_revive_tenths = 50, dbno_revive_life = 12;
    bool dbno_boss = true;   // design-dbno-boss-revive-grow-0142: revives take longer in boss fights (boss_grow != 0)
    // Trial of Courage (design-rogue-core 3, P1b): the run as the module sees it (CoopRogueModule::MenuTrial).
    struct Trial {
        bool offered = true;          // false: an emulator kit (no save-folder switch): "Not on this version."
        int state = 0;                // CoopRogue::RunState (0 idle, 1 gather, 2 countdown, 3 waves, 4 over, 5 result,
                                      // 6 leaving)
        int wave = 0;
        std::uint32_t elapsed_ms = 0;
        std::string arena;            // the run's arena (idle: the one Start uses)
        std::string problem;          // why Start cannot be pressed now (StartProblem; "" it can)
        std::string result;           // P1c, at the result: "Wave 5   3:07   14 kills"
        bool record = false;          // and it is a new record
        bool shown = true;            // false: LICHII_COOP_TRIAL=0, no Trial of Courage row/page (build-unhide-trial-0144)
        bool own = false;             // rca-trial-stale-run-rejoin-0144: our game owns the run (End run row for any role)
        // design-trial-guest-page-0145 P2 (a guest): the host's run we are OUT of (its state and wave; 0: none), and
        // our trip at a step that cannot be left (Leave run fixed for those seconds)
        int host_state = 0;
        int host_wave = 0;
        bool trip_busy = false;
        bool never_in = false;   // design-trial-midrun-players-0152 P2: that run was on when we came (Join run)
        std::string orphan;      // ... P3, at the result: the run's owner is gone, the line that says so ("": it is not)
        // design-trial-feats-0153: our own feats in the table's order (coop_rogue_feats.h); empty: no Feats row
        struct Feat {
            std::uint8_t id = 0;
            std::uint32_t have = 0;   // of the number its goal needs
            bool done = false;
            bool operator==(const Feat&) const = default;
        };
        std::vector<Feat> feats = {};
        std::uint8_t kit = 0;         // design-trial-hero-kits-0153: our own kit in this run (coop_rogue_kits.h)
        bool operator==(const Trial&) const = default;
    };
    Trial trial;

    bool operator==(const Session&) const = default;
};

// Who this game is in its session, for every Multiplayer page, the rule rows and the footer (fix-host-migration-page-0141):
// one answer from the connection state, what was pressed (Session::hosting) and the server's host now (Session::host_now).
enum class Role {
    kNone,      // not in a session (off or failed, and no co-op that came with the game's start)
    kHost,      // this game's own server: Host was pressed
    kHostNow,   // joined, and a host migration made this game the session's host: the host's rows the server lets it use
                // (kick, ban, let in, the rules in force: hosts_rules), none of a server of its own; leaving hands it on
    kGuest,
};
Role RoleOf(const Session& s);

// Local co-op started from the game (the Local co-op page; owner 2026-11-24: two to four games on one PC, one click):
// this PC's games as the module sees them (SetLocal; coop_local_start.h starts them).
struct LocalGames {
    bool offered = false;   // this game can start the others (a Windows kit with the launcher; not an extra game)
    int player = 0;         // this game is player N (2 to 4) of this PC's games, an extra game; 0 not one
    int asked = 0;          // the local session's games (0: no local session in this game)
    int running = 0;        // this PC's games that run, this one included (0: not counted)
    int joined = 0;         // the players in this game's session, this one included
    bool starting = false;  // the launcher is starting games now
    bool restart = false;   // row 446: Start restarts this game first (started alone: its picture keeps the shape it
                            // started with), with its part of the screen's shape; asks a second press
    std::string note;       // what the last start did ("" nothing yet)
    std::string problem;    // the launcher's one problem line ("" none): the Start row's help says it first
    std::vector<int> confirm;   // row R2: the games the launcher's last answer asks to restart to fit their part
                                // (restart=; "" none): Place the windows' next press restarts them
    bool operator==(const LocalGames&) const = default;
};
// The most games of one PC: a controller each and a quarter of the screen (the kit's scripts\local-coop.ps1).
inline constexpr int kLocalFewest = 2, kLocalMost = 4;

// Seed gate (docs/seed-gate.md): a join the host refused for the randomizer seed, and what this game can do about it
// (coop_seed_gate.h Offer), shown on the Join page in place of its rows until the player answers.
// Its lines are notes (each short enough for a title button, coop_seed_gate.h kLineBytes; "" a blank line); the only
// rows to press are Yes (kAsk, when `yes` is set) and Okay (kDone: the game closes). No row of its own goes back: the
// menu's Back is the No (the title's Back button, the overlay's B), does nothing while the seed is built, and closes the
// game as Okay does on the done page.
struct SeedOffer {
    enum class State { kAsk, kWorking, kDone, kFailed };
    State state = State::kAsk;
    std::vector<std::string> lines;
    std::string yes;                 // kAsk: the Yes row's words; "" none (a seed this game cannot build: Back only)
    std::string help;                // the help line under the rows ("" none: a long one pages on the title)
    // Off the title (SetTitle: Longshot's menu, the - page): the Yes or Okay row's value (the box on its right), and the
    // help in place of `help` when set. On the title the plain row and `help`, as every page's title rows.
    std::string value;
    std::string menu_help;
    // design-rando-settings-menu-0143 phase 3, off the title only (no layout insert on its native page): a View settings
    // row on the question, its value the host's settings in words (CoopSeedGate::Offer::summary), A listing every
    // setting the host changed (`settings_lines`, each a note); B back to the question. Empty: no such row.
    std::string settings;
    std::vector<std::string> settings_lines;
    bool operator==(const SeedOffer&) const = default;
};

// A row as Hookshot draws it (the numbers are hos_coop_menu.h's HOS_COOP_MENU_*).
enum class RowKind : std::uint8_t { kAction = 0, kChoice = 1, kToggle = 2, kHeading = 3, kNote = 4 };
struct Row {
    std::string name;
    std::string value;
    RowKind kind = RowKind::kAction;
    bool on = false;                  // kToggle
    bool left = false, right = false; // kChoice: it can go that way
    bool fixed = false;               // it cannot be used now
    // Words that are not the tab's own: a player's, a room's or a mod's text (a name, a room, a port, a password, a
    // search, a mod's title or setting), or words already in the player's language. They are shown as they are and
    // never looked up in the translation table (a player called "Link" must not read 林克, a name typed "On" must not
    // become 开启). The tab's own words stay as they are: the row's name beside a text field is looked up, its value is not.
    bool own_name = false, own_value = false;
    // A choice of two shown as the game's own Options toggle where the page can (the title's Host page: its two cells,
    // the chosen one `cell`, 0 or 1; -1 none): the value's words then are cells[cell].
    std::array<std::string, 2> cells{};
    int cell = -1;
    // design-menu-ux 3.4.1: the row's colour (coop_menu_tint.h): 0 the game's, 1-16 a player's, 17 dim, 18 gold. The v4
    // window's `page` row field `tint` (written by G6); the native list and Longshot's v3 menu ignore it until then.
    std::uint8_t tint = 0;
};
struct View {
    std::vector<Row> rows;
    int selected = -1;         // -1: the page has no row to select
    bool typing = false;       // the keyboard types into the selected row
    std::string help_title;
    // native-tabs P4: the page's own title in the left column (a page of the Multiplayer or Lobby tab, a mod's name on
    // the Mods tab), already in the player's language; "" the tab's name
    std::string title;
    std::string help;          // a paragraph
    std::string hint;          // set off under it: a code
    std::string gold;          // one short line at the foot
    std::string change;        // the prompts' words; "": no such prompt
    std::string confirm;
    std::string back;
    // design-menu-ux 3.4.3: open at the END of the rows and stay there while rows are added, unless the player scrolled
    // (the chat). The v4 window's `page` field `end` (G6); the native list windows the rows itself (CoopLobbyTab).
    bool end = false;
    // The typing row's whole text, for a real text field (the v4 window's TextInput, which sends back all it holds):
    // the row's value is what the native list draws (the text's end, "..." before it, and a "_" cursor), so a field
    // filled from it would send that back as the text (owner-rando-settings-string-too-long-0152). nullopt: the
    // window takes the row's value less its "_".
    std::optional<std::string> field;
};

class Menu {
public:
    // The tab came to show: the settings as the files have them. The page and
    // the selection stay where the player left them.
    void Show(const CoopTitleMenu::Options& options);
    // It shows no more: a field's typing ends (a name half typed is dropped).
    void Hide();
    // Straight to a page, as its row on the first page would go (the title's
    // Host, Join and Co-op Settings rows): Host hosts at once when no session
    // runs. kMain: the first page.
    void Open(Page page);

    // One press; false when nothing took it (a Back on the first page: the
    // caller closes the whole menu). A request may be waiting after it.
    bool Press(Input input);
    // Whether a Back now would be taken (Press(kBack) true): typing ends, or a page under the first goes back. Hookshot's
    // menu is answered from it at once while the press waits for the game's thread (coop_menu_handoff.h, row 279).
    bool BackTaken() const {
        return typing_ || (page_ != Page::kMain && !(page_ == Page::kReport && report_by_key_));
    }
    // The mouse: over a row, and a click on its name (side 0) or on the left
    // (-1) or right (1) half of its value.
    void Select(std::size_t row);
    void Click(std::size_t row, int side);
    // A typed character (Unicode) into the field being typed into; false when
    // there is none.
    bool Char(std::uint32_t cp);
    // The field being typed into set to this text whole (the Squadala window's text field, design-longshot4-ui row
    // 0022): emptied, then each code point typed as Char types it (so a port keeps its digits, a room name its
    // letters, every field its length). false when there is none.
    bool SetTyped(const std::vector<std::uint32_t>& text);
    // The clipboard's text: the Join page's code (the whole field), or added
    // to a name being typed. Line ends and tabs become spaces. False when no
    // field takes it.
    bool Paste(std::string_view text);
    std::optional<Request> TakeRequest();

    // What co-op is doing now; the pages follow it.
    void SetSession(Session session);
    // This PC's games (the Local co-op page's rows follow them).
    void SetLocal(LocalGames local);
    // This game's player (0 game 1, else 2..) and whether it can start the others, known while the menu stands on another page (the module counts the games
    // only while the Local co-op page itself shows): the - menu's tree previews that page from its first one
    // (Menu::Child), and its list takes the pad only on a row it can pick. Unknown there, an in-game page never opened
    // before showed the by-hand steps, notes only, and could not be entered (0.14.1, a player's shot).
    void SetLocalKnown(int player, bool offered);
    const LocalGames& local() const { return local_; }
    bool local_reshape() const { return local_reshape_; }   // row R2: Place's next press confirms local().confirm
    int local_count() const { return local_count_; }
    // The answer to the last request, shown until the next press ("Settings
    // saved.", "Copy your friend's answer code first").
    void SetNote(std::vector<std::string> lines);
    // steam-opt-in-0151: a Steam code join while Use Steam is not on: the question page asks first (Yes joins it,
    // No stays). False when the kit has no Steam link (nothing to ask).
    bool AskSteam(std::string code);
    // fix-rejoin-from-boss-room-0152: a join while the game does not save where Link is (or its autosave is off): the
    // question page asks first. `why`, `last_save`: its lines ("" none). Yes: kJoinUnsaved; No: kStaySaving.
    void AskUnsaved(std::string why, std::string last_save);
    const std::vector<std::string>& NoteLines() const { return note_; }
    // The last code this game joined with, offered first on the Join page as
    // "Join <host> again" (one press). An empty code: no such row.
    void SetRejoin(std::string host, std::string code);
    const std::string& rejoin_code() const { return rejoin_code_; }
    // Seed gate (docs/seed-gate.md): the offer after a join refused for the randomizer seed; the Join page shows it
    // (and opens on it when it comes) until the player answers (kSeedYes / kSeedNo) or it is set to nullopt. Its state
    // follows what the module does with a Yes (SetSeedOffer again with the new state and status).
    void SetSeedOffer(std::optional<SeedOffer> offer);
    const std::optional<SeedOffer>& seed_offer() const { return seed_offer_; }
    // The Settings page's Controller and Keyboard rows, as CoopInput's
    // ControllerRow / KeyboardRow say them ("Controller: 2 - Xbox Wireless
    // Controller"). Empty: this Hookshot cannot choose (no patch 0015), so
    // the rows are not shown.
    void SetInputRows(std::string controller, std::string keyboard);
    // The Microphone row's list, the microphones there now by their names
    // (CoopVoice::Microphones). None: this game cannot choose one for the
    // voice (an older patch 0009), so the row is not shown.
    void SetMicrophones(std::optional<std::vector<std::string>> listed);
    // design-longshot4-ui 0028: Longshot's Skip title screen is on (CoopLongshotSettings::kSkipTitleKey): the title's
    // Host and Join are passed by at the start, so the Settings page says where they are (kSkipTitleNotes).
    void SetSkipTitle(bool on);
    // design-ingame-bug-report-0153, the Report a problem page. What the module says of it: `here` (there is a folder to
    // write a report to: the row shows), the picture taken by the key, how the last Send stands.
    struct ReportState {
        bool here = false;
        enum class Picture { kNone, kMaking, kReady };
        Picture picture = Picture::kNone;
        int taken_s = 0;          // kReady: how long ago
        bool menu_open = false;   // kNone: the key was pressed over a menu, so none was taken
        bool sending = false;
        std::string said{};       // how the last Send stands, in English ("" none): CoopPlayerReport::Said
        std::string brief{};      // ... in the Send row's cell: CoopPlayerReport::Brief
        bool refused = false;     // ... it was not taken, the draft is still the page's
        std::string with{};       // phase 2A: the player whose report ours can go beside ("" nobody's)
        bool operator==(const ReportState&) const = default;
    };
    void SetReport(ReportState state);
    // What the player picked and typed; it stays while pages and windows come and go (the module drops an old one).
    struct ReportDraft {
        int kind = -1;   // CoopPlayerReport::kKinds; -1 not picked
        std::string text{};
        bool picture = true;
        bool with = true;   // beside ReportState::with's report, when there is one
    };
    const ReportDraft& report_draft() const { return report_draft_; }
    void ClearReport();
    // The key opened the page over the game: Back and Cancel there close the window, not go to the first page.
    void SetReportByKey(bool on) { report_by_key_ = on; }
    // design-rando-settings-menu-0143 phase 5 (Q4): the Host page (off the title, before hosting) has a Randomizer
    // settings row (the module: the Mods tab has the randomizer). Off: no such row (the tests that do not ask for it).
    void SetRandoShortcut(bool on) { rando_shortcut_ = on; }
    // Player 2 to 9 of this PC's local co-op (CoopLocalStart::LocalSeat): game 1 has voice, this game's is off for the
    // run (coop_voice.cpp ForLocalSeat), so the Voice page shows it off as a value to read with kGame1HasVoice.
    void SetLocalSeat(bool on) { local_seat_ = on; }
    // design-n64-aim-stick-0152: which of local co-op's extra players in this game (seat 1 to 3; [0] is not read) are in
    // play: each has its own Aim with the left stick row.
    void SetAimSeats(const std::array<bool, CoopAimStick::kSeats>& in) { aim_seats_ = in; }
    // Row 229: what the voice's microphone gives now (CoopVoice::MicStatus): the Microphone row's words after its
    // name ("(Off in Longshot)", MicStatusWords) and one sentence after the Proximity voice chat row's help
    // (MicStatusNote); both "" when it reaches the others or is not known yet.
    void SetVoiceStatus(std::string words, std::string note);
    // The look shown now (the one waiting for the menu to close, else the one
    // worn): the Customize page opens on it.
    void SetLook(const CoopLook::Look& look);
    // (Navi) New Game+ (coop_ngplus.h): the level chosen, the highest unlocked (0: Ganon not beaten yet), the
    // hearts carried (quarters). The Settings page's New Game+ row.
    void SetNgPlus(int level, int unlocked, int hearts);
    // A Character Select pick per age (coop_char_ages.h): the Settings page's "Character by age" rows, shown only
    // when `shown` (the mod and its NPC models are there). `characters`: the pickable ones (number, name), Link first.
    void SetCharacterAges(bool shown, bool on, int child, int adult,
                          std::vector<std::pair<int, std::string>> characters);
    // (Navi) The Settings page's Saves row: solo or multiplayer saves (CoopSave::MultiplayerSaves).
    void SetSaveSet(bool multiplayer);
    // The session's difficulty (CoopDifficulty::Get) and its players: the Settings page's Difficulty rows, among
    // the host's rows (the host changes it there; everyone else sees it, dimmed).
    void SetDifficulty(const DifficultyState& state, int players);
    // Character Select (coop_char_colours.h ShownCharacter): this game shows a character, not Link, so the
    // Customize page says Link's colours wait for Link (#308's live display; the character keeps its own).
    void SetCharacter(bool picked);
    // Character Select's code is in the game (coop_pause_tab.h SnailCodeBuiltIn): his Customize screen, with co-op's
    // rows (coop_snail_custom.h), is the one home of Link's look (the owner, 0.11.9: "one home per thing"). The Customize
    // page keeps Your name and says where the colours are; the main page's Customize Link row says it too.
    void SetSnailHome(bool on) { snail_home_ = on; }
    // design-custom-models-0145 phase 2: the custom models the puppet pack has (the kit's LICHII_COOP_MODELS) and the one
    // worn since this start (LICHII_COOP_SKIN; "" Link). With one or more: Settings > You's Model row (Left and Right:
    // Link, then each; saved at once, worn from the next start) with a Restart row while the choice is not the one
    // worn, and Settings > You's "Show others' custom models". None: neither (the game as without them).
    void SetModels(std::vector<std::string> ids, std::string worn);
    const std::string& ModelChosen() const { return model_; }
    bool SnailHome() const { return snail_home_; }
    static constexpr const char* kSnailHomeNote = "Link's colours are on the Characters tab: pick Link there, then Customize.";
    // (fix-menu-help-fit-0141-2: two note lines on the page, each within a list line; after every row's help they ran
    // past the - page's 4 lines)
    static constexpr const char* kCharacterNote = "A character is picked: these show on Link.";
    static constexpr const char* kCharacterOwnNote = "Its own colours: X on its Characters page.";
    // The Find a game page's list (the Join page's first row): the games on this network or the relay's public
    // rooms, as the module hears them while the page shows (find_online() says which). A game picked fills the Join
    // page: `join` its room name or its address, `port` its port (0: the default), then Join.
    struct Found {
        std::string name;      // "Saria's game: kokiri", "kokiri (Saria)"
        std::string players;   // "1/4", "Full", "Runs 0.13.7", "Newer version"
        std::string join;      // a room name, or an address
        int port = 0;
        bool joinable = true;
        std::string host;          // its host's name (the search finds it too)
        int count = 0, max = 0;    // its players and the most it takes (the sort, the filter)
        bool same_version = true;
        bool is_public = false;    // a public game (CoopRoomList::Room::is_public): joined at once, no password
        bool online = false;       // the title's list (both kinds): a relay room (else a game on this network)
        std::string why{};         // one that cannot be joined: why, and what to do (CoopPauseTab::ListWhy)
        bool steam = false;        // a Steam friend's game: `join` is its Steam code (design-steam-relay-0144 phase 2)
        std::string steam_room{};  // a friend's public game over Steam (is_public): its room, whose public password joins it
        bool operator==(const Found&) const = default;
    };
    void SetFound(std::vector<Found> games, std::string state);
    // A private game picked on a public list (Browse games, the Lobby tab): the Join page with `room` typed and its
    // Password row chosen, saying the game needs the host's password. Nothing is tried.
    void PrefillJoin(const std::string& room);
    Section section() const { return section_; }
    bool find_online() const { return section_ == Section::kPublic; }
    // The Find page lists the Steam friends hosting a co-op game (Join a game > Friends; the module asks the Steam link
    // only while this list shows: nothing of Steam starts otherwise). design-lobby-sections-0144: its Section row flips
    // between Friends, Public games and Games near you.
    bool find_steam() const { return section_ == Section::kFriends; }
    // The title's own pages (CoopPause::OpenNative; docs/hookshot.md "The title menu"): Join opens straight on the
    // list of games, this network's and the relay's public ones in one (the module hands both, Found::online), with
    // "Enter a code or address" after the games and no filter rows; that row's page (the Join page) has Paste a code,
    // Type an address, its Password once an address is in, and Join; a picked game that needs a password shows a
    // page of its password and Join. Host opens on its choices (Who can join first) and hosts on Start hosting only.
    // B goes back one page. Off: the overlay's and the pause tab's pages, unchanged.
    void SetTitle(bool on);
    bool title() const { return title_; }
    // B here leaves the pages (the caller's Multiplayer rows again): Press(kBack) would go to the first page.
    bool BackLeaves() const;
    // The Find page's list asked again (its Refresh row; the title's Y).
    void RefreshFound();
    const std::string& find_search() const { return find_search_; }
    // The Customize page's picture of Link (hos_coop_menu_picture.h); empty
    // on the other pages.
    std::vector<CoopLookMenu::Shape> Picture() const;
    const CoopLook::Look& look() const { return look_; }

    Page page() const { return page_; }
    std::size_t selected() const { return selected_; }
    bool typing() const { return typing_; }
    const CoopTitleMenu::Options& options() const { return options_; }
    // The settings as Show had them (the files' when it was read): Save writes only what differs from them
    // (Options::WriteChanges), then Saved takes the saved ones as the new base.
    const CoopTitleMenu::Options& shown() const { return shown_; }
    void Saved() { shown_ = options_; }
    // The settings as last put in force in the running game: Save puts in force only what differs from them
    // (Options::LiveChanges), then PutInForce takes the menu's. Apart from shown(), which moves on only when the file was
    // written: after a failed write a setting changed back still counts. The first Show reads what the game started with;
    // a later one (each opening) leaves them.
    const CoopTitleMenu::Options& in_force() const { return in_force_; }
    void PutInForce() { in_force_ = options_; }
    // A setting changed from outside the rows (the overlay's Relay, Room name, ...): as a row's change, saved by the next
    // Save; the base stays the one Show read.
    void Edit(const CoopTitleMenu::Options& options) { options_ = options; }
    const std::string& join_text() const { return join_; }
    const std::string& join_ip() const { return join_ip_; }
    const std::string& join_port() const { return join_port_; }
    const Session& session() const { return session_; }
    View view() const;
    // The typing row's text for the window's text field (View::field); nullopt when not typing.
    std::optional<std::string> Field() const;
    // Co-op settings' first host row (Game): where the pause tab's Host settings row opens the page (0 elsewhere).
    std::size_t HostRulesRow() const;
    // The page a row of this page opens, as it would show (read only: nothing changes, nothing is asked); an empty
    // View for a row that opens no page. The native tab previews a button's page with it (design-menu-ux 3.2).
    View Child(std::size_t row) const;

private:
    enum class Act {
        kNone,
        kOpenHost, kOpenJoin, kOpenLocal, kOpenSettings, kOpenCommands, kCommand,
        kStartHost, kHostPort, kCopyInvite, kPasteAnswer, kCopyAnswer, kCopyLan, kCopyVpn, kLeave,
        kRejoin, kCode, kClearCode, kJoinIp, kJoinPort, kJoinPassword, kJoinNow, kRelay, kRoom,
        kName, kLook, kPlayers, kVoice, kMic, kVoiceMode, kChatKey, kController, kKeyboard, kMapPlayers, kMapNames,
        kNameTags,   // (player-markers-toggle-0144)
        kAimStick, kAimStick2, kAimStick3, kAimStick4,   // (design-n64-aim-stick-0152: one per seat, in seat order)
        kModel, kModelRestart, kOthersModels,   // (design-custom-models-0145 phase 2)
        kSameNetwork, kGameKind,
        kOpenCustomize, kNgPlus, kSaveSet,
        kOpenFind, kFindList, kFindSearch, kFindGame, kFindFilter, kFindSort, kFindRefresh, kFindPage,
        kShowPassword, kNewPassword, kLetIn, kRefuse, kListRoom, kAutoRejoin, kMatchMods, kComeBack, kDamageTaken, kEnemyHearts, kPartyHealth, kOriginal,
        kApproveJoins, kAskNewPlayers, kGoldSkulltulas, kRace, kFloorSwitches, kPickups, kPauseWorld, kPvp, kPartyWait, kDbno, kDbnoTime, kDbnoHold, kDbnoHearts, kDbnoBoss,
        kDifficulty, kDifficultyScale, kDifficultyLife, kDifficultyDamage, kDifficultyCount,
        kDifficultyBossLife, kDifficultyBossDamage, kDifficultyNow, kOpenCustomDifficulty,
        kCharAges, kCharChild, kCharAdult,
        kLocalGames, kLocalStart, kLocalLayout, kLocalFit,
        kSeedYes, kSeedNo, kSeedOk, kSeedView, kOpenRando,
        kOpenYourGame, kOpenInvite, kOpenConnection, kOpenRules,
        kOpenSetYou, kOpenSetVoice, kOpenSetControls, kOpenSetMap, kOpenSetHosting, kOpenSetGame,
        kYes, kNo, kPasteJoin, kOpenLobby, kResync, kNewerSave, kNewerSaveAsk, kUnstuck,
        kOpenLetIn, kOpenWhoCanJoin, kOpenDownButNotOut, kOpenSharedItems, kOpenDifficulty,
        kOpenGameModes, kHvPage, kHvSide, kHvRoundGo, kHv, kHvPreset, kHvLook, kHvArea, kHvSwap, kHvHearts, kHvScore, kHvFanfare, kHvVillains, kHvLives, kHvRespawns, kHvBonus, kHvFriendlyFire, kHvRounds, kHvGoal,
        kHvRoundMin, kHvInfection, kHvEject, kHvLeave, kHvHop, kHvNear, kHvSeeHeroes, kHvShowNames,
        kHvAmbush, kHvLock, kHvEngaged, kHvProtect, kHvGrace, kHvWarn, kHvWindup,
        kHvMalice, kHvMaliceStart, kHvMaliceTime, kHvMaliceLoss, kHvMaliceHit,
        kHvSides, kHvAssign1, kHvAssign2, kHvAssign3, kHvAssign4, kHvAssign5,  // (the host's player rows, in order)
        // design-native-tabs-redesign P2: Join's rows to its lists and its address page; a list's List options
        kOpenNear, kOpenPublic, kOpenSteam, kCopySteam, kOpenAddress, kOpenFindOptions,
        // design-hv-setup-menu-0144: the setup page, its pages, Start / Test alone / Stop (the module's /hv), More rules
        kOpenHvSetup, kHvSetupPage, kHvStart, kHvTestAlone, kHvStop, kOpenHvRules,
        kHvPlace,  // (Phase 2: the setup's Place row)
        kHvCopy,   // (Phase 3: the checklist's Copy setup)
        // design-rogue-core P1b: Game modes' Trial of Courage row and its page's rows
        kOpenTrial, kTrialArena, kTrialKit, kTrialShrines, kTrialStart, kTrialEnd, kTrialInfo, kTrialAgain, kTrialBack,
        kTrialLeave, kTrialRejoin,   // design-trial-guest-page-0145 P2: a guest's rows
        kOpenTrialFeats, kTrialFeatsPage,   // design-trial-feats-0153: the Trial page's last row, its page's Page row
        kTrialFeatRewards,                  // ... and its Feat rewards row
        kSteam,   // steam-opt-in-0151: Settings' Use Steam row, and the question page that asks it first
        kJoinUnsaved,   // design-join-in-game-save-first-0153: Join a game's Join without saving
        kToTitle,       // guest-leave-to-title-0153: the first page's Title screen, still in a friend's save
        // design-ingame-bug-report-0153
        kOpenReport, kReportAbout, kReportWith, kReportText, kReportPicture, kReportWhat, kReportSend, kReportCancel
    };
    struct Line;   // a row, what it does and its help
    std::vector<Line> Lines() const;
    // The Local page: this PC's games that run (the session's count where the launcher cannot tell them apart), and
    // whether every one of the page's count runs (Start places the windows then; else it starts the missing ones).
    int LocalRunning() const;
    bool LocalAllRun() const;
    void LauncherLines(std::vector<Line>& out) const;
    void TitleListLines(std::vector<Line>& out, bool off) const;
    Line SearchLine() const;   // List options' Search row, and the title's list's (native-tabs M18)
    void TitleCodeLines(std::vector<Line>& out, bool off) const;
    void TitleHostLines(std::vector<Line>& out, bool host, bool guest) const;
    // The Host page's Code row's value, on the title and the - page alike: the code (ShownCode), "Starting..." until
    // there is one, "None" when none could be made (the page's help says why).
    std::string CodeValue() const;
    void SteamCodeLine(std::vector<Line>& out) const;   // the host's Steam code row (none when the link is off)
    std::string SectionName() const;   // the Find page's Section row: the list it shows (design-lobby-sections-0144)
    bool SectionRow() const;           // the Find page has it (only with the Steam link)
    int FindPerPage() const;           // games a page: kFindPerPage, one less under the Section row (7 rows at most)
    void HostRuleLines(std::vector<Line>& out, bool guest) const;
    // The Approve joins rows' value: a public game's own (public_approve_joins, on unless turned off), else approve_joins.
    bool ApproveJoinsChoice() const { return options_.public_game ? options_.public_approve_joins : options_.approve_joins; }
    int HvPages() const;         // More rules' pages
    int HvSetupPages() const;    // the setup page's pages: the setup, the players (5 a page), the checklist
    std::string HvNameOf(std::uint8_t number) const;
    std::string HvFirstFail(bool test_alone) const;   // Start's grey reason, "" none
    void HvSetupLines(std::vector<Line>& out, bool guest) const;
    // Phase 2: a place's name ("" the whole world), and why the host's Start waits for the place ("" it does not).
    std::string HvPlaceName(const std::string& scene) const;
    std::string HvPlaceHeld(const std::string& scene) const;
    bool RaceBlocksHv() const;   // Race mode on (chosen, or this session's)
    void HvLines(std::vector<Line>& out, bool guest) const;   // More rules
    bool TrialOn() const { return session_.trial.state != 0; }   // a Trial of Courage run is on (design-rogue-core 4.6)
    bool TrialKitPick() const;                                    // the Kit row can be turned now
    Line TrialRow() const;                                        // Game modes' Trial of Courage row
    void TrialLines(std::vector<Line>& out) const;                // its page
    int TrialFeatsPages() const;
    void TrialFeatsLines(std::vector<Line>& out) const;           // ... > Feats
    void FoundLines(std::vector<Line>& out) const;   // the games found, a page of them (Games near you, Public games)
    void JoinFormLines(std::vector<Line>& out, bool off) const;   // Type an address's rows
    void YourGameLines(std::vector<Line>& out, bool host) const;
    void NewerSaveLine(std::vector<Line>& out) const;   // the host's Take / Keep row, only while a newer save waits
    bool newer_keep_ = false;                           // its value shown: Keep (else Take); A answers with it
    void WhoCanJoinLines(std::vector<Line>& out) const;   // (hosting: Your game > Who can join)
    // Who can join (design-lobby-sections-0144 phase 2): kKindPrivate (friends with the code), kKindSteam (Steam friends
    // only: only with session_.steam_link), kKindPublic. NextKind: the next host's choice; HostedKind: the session's.
    enum GameKind { kKindPrivate = 0, kKindSteam = 1, kKindPublic = 2 };
    GameKind NextKind() const;
    GameKind HostedKind() const;
    const char* KindHelp(GameKind kind) const;
    const char* QuestionTitle() const;
    void Ask(Act act);   // a question page (No, stay / Yes) before `act` (kLeave, kLocalStart)
    // Local co-op's Start / Place now asks first (P2: a question page, no "Press again"): this game restarts (row 446)
    // or the kit named games that restart to fit (row R2, local_reshape_).
    bool LocalAsks() const;
    void LocalStartNow();   // Local co-op's Start / Place as asked: the request
    // The page the join form is on: the title's Join page, else Join a game > Type an address (P2).
    Page JoinForm() const { return title_ ? Page::kJoin : Page::kAddress; }
    // The first page has its Title screen row: out of a game, still in the friend's save, in the - menu.
    bool TitleRowShown() const { return session_.title_row && !title_ && !InSession(); }
    void CustomizeLine(std::vector<Line>& out) const;   // the Customize Link row
    void ModelLines(std::vector<Line>& out) const;      // Model and Restart to wear it (none without a model)
    static Page SettingsGroup(Act act);   // the Settings group page a Settings row is on
    static std::optional<Page> Opens(Act act);   // the page a row opens
    bool PasteText(std::string_view text);
    bool Selectable(const Line& line) const;
    void Go(Page page, Act select = Act::kNone);
    void Clamp();
    void Move(int step);
    void Decide(Act act);
    void Change(Act act, int step);
    void EndTyping(bool keep);
    std::string* Typed();
    void SyncManualJoinFromText();
    std::vector<Found> FoundShown() const;   // the Find page's games the search keeps, in its order
    std::vector<Found> TitleFound() const;   // the title's list: the games its Search keeps, in the order handed
    int FindPage(std::size_t games) const;   // find_page_ within the pages `games` take now
    std::optional<Found> GameChosen() const;   // the game whose row is chosen on the Find page, if one is
    void KeepGame(const std::optional<Found>& game);   // its row chosen again (its page turned to); gone: nothing changes
    void UpdateJoinFromIpPort();
    bool InSession() const;
    bool Guest() const;   // in a friend's game, by the menu or the launcher

    Page page_ = Page::kMain;
    std::size_t selected_ = 0;
    bool typing_ = false;
    Act typing_act_ = Act::kNone;
    bool typing_fresh_ = false;
    bool paste_on_open_ = false;   // Room or address was just opened with A: the clipboard is asked, used only when
                                   // it holds an invite code or an address line (a pad has no Ctrl+V)
    bool drop_open_paste_ = false;  // a key was typed before that clipboard came (on Linux it can come late): unused
    bool replace_typed_ = false;   // the Join field was opened with a code in it: a typed character starts a new one
    // row R2: LocalGames::confirm stands: the question page's Yes confirms it (kLocalStart's " 2,3"). Kept while the
    // menu closes (the players save in the game); forgotten by No, when the page is left with Back or its Games on
    // this PC, Layout or Picture row changes (another plan: the kit asks again).
    bool local_reshape_ = false;
    Act question_act_ = Act::kNone;   // the question page asks before this (kLeave)
    Page question_from_ = Page::kMain;   // and No goes back here
    // steam-opt-in-0151: Use Steam asked before this page opens (Host a game, Join a game, a games list), with this
    // row, or before this Steam code join (steam_join_)
    Page steam_to_ = Page::kMain;
    Act steam_select_ = Act::kNone;
    std::string steam_join_;
    std::string unsaved_why_, unsaved_last_;   // AskUnsaved's lines
    bool SteamAsks() const { return session_.steam_here && options_.steam == 0; }
    void SteamAnswer(bool yes);
    Page rules_from_ = Page::kHost;   // Game rules was opened from here (Host a game or Your game)
    Page trial_from_ = Page::kGameModes;   // Trial of Courage was opened from here (Game modes, the title's first page or Host page)
    bool paste_join_ = false;   // Paste code and join: the paste that comes joins at once
    bool show_password_ = false;   // the Host page shows the join password (A on its row; hidden on another page)
    std::string new_password_;     // Change join password, while typed (handed to the host on Enter, then cleared)
    CoopTitleMenu::Options options_;
    CoopTitleMenu::Options shown_;   // options_ as Show had them (shown())
    CoopTitleMenu::Options in_force_;   // options_ as last put in force (in_force())
    bool in_force_read_ = false;   // a Show gave in_force_ its start
    bool local_placing_ = false;   // the Local page's Start was pressed while every game ran: Place the windows
    std::string name_before_;      // the name as it was when its typing began
    std::string port_text_;        // port buffer while typing Host / Join Port
    std::string join_;
    std::string join_ip_;
    std::string join_port_;
    std::string join_password_;
    std::string ip_before_;        // join_ip_ as it was when its typing began
    std::string password_before_;  // join_password_ as it was when its typing began
    std::string rejoin_host_, rejoin_code_;
    std::optional<SeedOffer> seed_offer_;   // SetSeedOffer
    bool seed_view_ = false;                 // its View settings list shows (off the title)
    void SeedOfferLines(std::vector<Line>& out) const;
    std::string controller_row_, keyboard_row_;
    std::optional<std::vector<std::string>> microphones_;
    bool skip_title_ = false;   // SetSkipTitle
    ReportState report_;          // SetReport
    ReportDraft report_draft_;
    bool report_by_key_ = false;  // SetReportByKey
    void ReportLines(std::vector<Line>& out) const;
    bool rando_shortcut_ = false;   // SetRandoShortcut
    bool local_seat_ = false;   // SetLocalSeat
    std::array<bool, CoopAimStick::kSeats> aim_seats_{};   // SetAimSeats
    std::string voice_words_, voice_note_;   // SetVoiceStatus
    int ngplus_level_ = 0, ngplus_unlocked_ = 0, ngplus_hearts_ = 0;   // (Navi) New Game+ (SetNgPlus)
    struct CharAges {   // SetCharacterAges
        bool shown = false, on = false;
        int child = -1, adult = -1;
        std::vector<std::pair<int, std::string>> characters;
    } char_ages_;
    bool mp_saves_ = false;   // (Navi) the Saves row (SetSaveSet)
    DifficultyState difficulty_;   // SetDifficulty
    int difficulty_players_ = 0;
    std::optional<coop::protocol::DifficultyChoice> difficulty_wish_;   // the host's change, until the server says it
    coop::protocol::DifficultyChoice DifficultyShown() const;
    coop::protocol::DifficultyValues DifficultyValuesShown() const;
    void DifficultyLines(std::vector<Line>& out) const;
    void CustomDifficultyLines(std::vector<Line>& out) const;
    Page custom_from_ = Page::kDifficulty;   // where Custom values was opened (B goes back there)
    // Whether this player's Difficulty rows change something: the host's in the session, or the next lobby's while
    // in none (a guest's and a joining game's are read only).
    bool DifficultyEditable() const;
    bool character_ = false;  // SetCharacter
    bool snail_home_ = false;  // SetSnailHome
    std::vector<std::string> models_;   // SetModels
    std::string model_, model_worn_;    // the choice, and the one worn since this start ("" Link)
    bool model_restart_armed_ = false;  // the Restart row pressed once (a second press restarts)
    bool title_ = false;      // SetTitle
    std::string picked_;      // the title: the game picked on the list that asks for a password ("": none)
    std::string picked_host_; // (its host, so a long name gives way on the page's note: TitleGameName)
    Section section_ = Section::kPublic;       // the Find page's list (design-lobby-sections-0144; the title: All)
    std::string find_search_, search_before_; // its search, as typed
    int find_filter_ = 0, find_sort_ = 0;      // its filter and order (CoopBrowse)
    int trial_feats_page_ = 0;                 // Feats' page of rows (from 0)
    int hv_page_ = 0;                          // More rules' page of rows (from 0)
    int hv_setup_page_ = 0;                    // the setup page's page (from 0)
    Page hv_setup_from_ = Page::kGameModes;    // where the setup page was opened (B goes back there)
    int find_page_ = 0;                        // its page of games (kFindPerPage a page; FindPage keeps it in range)
    std::vector<Found> found_;                // what it lists now (SetFound), the search kept
    std::string found_state_;                 // why it lists none ("" looking)
    Session session_;
    LocalGames local_;        // SetLocal
    int local_count_ = kLocalFewest;   // the Games on this PC row (kLocalFewest to kLocalMost)
    void LocalLines(std::vector<Line>& out) const;
    std::vector<std::string> note_;
    std::optional<Request> request_;
    // The Customize page (coop_look_menu.h): it has its own rows and presses.
    CoopLookMenu::Page customize_;
    // Customize Link's first row, above the parts: Your name (the Settings page's own field; a tester asked for the
    // name and the look in one place). Shown while the parts' list is (not in a colour's mixer); true while selected.
    bool customize_name_ = false;
    std::size_t CustomizeFirst() const;   // the parts' list's first row that can be selected
    CoopLook::Look look_;
    void TakeCustomize();
};

}  // namespace CoopPauseMenu

