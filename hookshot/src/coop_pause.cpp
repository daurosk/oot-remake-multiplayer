// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_pause.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/modes.hpp"
#include "coop_auto_rejoin.h"
#include "coop_session_request.h"
#include "coop_enemy_forms_game.h"   // (a save held back by an enemy form says so)
#include "coop_save_first.h"
#include "coop/net/link_end.hpp"
#include "coop_char_colours.h"
#include "coop_colors.h"
#include "coop_dbno_game.h"
#include "coop_dpad_game.h"
#include "coop_difficulty.h"
#include "coop_gold_mode.h"
#include "coop_race_clock.h"
#include "coop_race_mode.h"
#include "coop_own_file.h"
#include "coop_start_env.h"
#include "coop_hv_mode.h"
#include "coop_hv_place_game.h"
#include "coop_hv_setup_game.h"
#include "coop_hv_side.h"
#include "coop_hv_side_game.h"
#include "coop_pause_world_mode.h"
#include "coop_switch_stand_mode.h"
#include "coop_pickup_share.h"
#include "coop_enemy_set.h"    // design-enhanced-enemies-squadala-side-0153: this game's enemy files, for the log
#include "coop_player_report.h"   // design-ingame-bug-report-0153: Report a problem
#include "coop_fairy.h"           // (RoomTable: the report's room)
#include "coop_window_brand.h"    // (KitRelease: the report's version)
#include "coop/version.hpp"       // (version_text: the same)
#include "coop_file_write.h"   // design-custom-models-0145: coop-model.txt
#include "coop_hook.h"
#include "coop_hookshot.h"
#include "coop_host_menu.h"
#include "coop_i18n.h"
#include "coop_input.h"
#include "coop_lan.h"
#include "coop_lan_net.h"
#include "coop_lobby_game.h"
#include "coop_lobby_tab.h"
#include "coop_local_game.h"
#include "coop_local_start.h"
#include "coop_longshot_settings.h"
#include "coop_menu_handoff.h"
#include "coop_menu_tint.h"
#include "coop_puppet.h"
#include "coop_menu_tabs_rule.h"
#include "coop_look.h"
#include "coop_look_view.h"
#include "coop_mods_tab.h"
#include "coop_mod_share.h"
#include "coop_mods_runtime.h"
#include "coop_rando_tool.h"
#include "coop_seed_gate.h"
#include "coop_original.h"
#include "coop_mods_edits.h"
#include "coop_profile_mods.h"
#include "coop_start_merge.h"
#include "coop_pause_files.h"
#include "coop_pause_tab.h"
#include "coop_pause_world.h"
#include "coop_teleport_game.h"   // design-unstuck-row-0143: UnstuckHeld
#include "coop_rogue_kits.h"
#include "coop_core_switches.h"   // (TrialSwitch)
#include "coop_rogue_module.h"   // design-rogue-core P1b: Game modes > Trial of Courage
#include "coop_rogue_run.h"
#include "coop_rogue_feats.h"   // design-trial-feats-0153: Feats > Feat rewards
#include "coop_pvp_game.h"
#include "coop_party_wait_game.h"
#include "coop_enhance_game.h"
#include "coop_room_list.h"
#include "coop_runtime.h"
#include "coop_char_ages.h"
#include "coop_charsel_names.h"
#include "coop_ngplus.h"
#include "coop_puppet_config.h"
#include "coop_save.h"
#include <cstdlib>
#include <filesystem>
#include "coop_title.h"
#include "coop_title_menu.h"
#include "coop_ui_restart.h"
#include "coop_steam_link.h"   // (design-steam-relay-0144 phase 2: Join a game's Steam friends)
#include "coop_voice.h"
#include "hos_coop_host.h"
#include "nat_codes.hpp"
#include "nat_net.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include "coop_clipboard_posix.h"
#endif
#include "coop_clipboard_jobs.h"

namespace CoopPause {

namespace {

using CoopFiles::ClipboardText;
using CoopFiles::CoopIni;
using CoopFiles::FindKit;
using CoopFiles::ReadOptions;
using CoopFiles::ReadText;
using CoopFiles::SetClipboardText;
using CoopFiles::WriteText;

// A paste that found no clipboard to read (Request::Kind::kPaste): what is missing and what still works.
#ifdef _WIN32
constexpr const char* kClipboardUnread = "The clipboard could not be read (another program had it open): press this again.";
#else
constexpr const char* kClipboardUnread =
    "The clipboard could not be read: no clipboard tool. Press Ctrl+V while typing, install wl-clipboard (Wayland) "
    "or xclip (X11), or type the code.";
#endif
// Copy LAN / Copy VPN before this PC's networks were first read (CoopFiles::KeptLocalCards, off the frame).
constexpr const char* kNetworksReading = "Reading this PC's networks: press this again in a moment.";
using CoopPauseMenu::Input;
using CoopPauseMenu::Request;
using State = CoopPauseMenu::Session::State;

constexpr int kMultiplayerTab = 0;   // the strip's first; a Mods tab can come after it

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::mutex g_mutex;   // everything below
CoopPauseMenu::Menu g_menu;
bool g_coop_on = false;      // co-op came with the game's start (coop.ini named a server): Leave ends it for this run
std::string g_start_line;    // that game's join line (CoopTitleMenu::StartJoinLine; its password in it: never logged)
std::uint16_t g_start_local_port = 0;   // its port when its server is on this very PC, else 0
bool g_start_kept = false;   // KeepStartGame has decided for that game
bool g_shown = false;        // the tab shows in Hookshot's menu
std::atomic<bool> g_shown_any{false};   // g_shown, for the present's and window's threads (TabShown: no co-op lock)
bool g_native_title = false;   // OpenNative was the title's (false: the - menu's tab, the pause pages; A293)
bool g_native = false;       // the title's own rows show its pages instead (OpenNative): no overlay
std::string g_doing;         // what the tab started: "hosting", "joined", "" none
bool g_hosted_public = false;  // the game hosting now was started as a public game (the Host page's Game row)
bool g_hosted_friends_only = false;  // ... as Steam friends only (design-lobby-sections-0144 phase 2)
bool g_hosted_local = false;         // ... as local co-op's host: 127.0.0.1 only, with or without a server_bind
// Auto-rejoin (coop_auto_rejoin.h): the planner, and what the player did since its last update (its own Host or Join,
// a Leave), which stop what it planned; g_auto_join: the Join() being called now is the planner's, not the player's.
// Row 385: a join is in only updates later, so what it is stays with it: g_join_planned (g_auto_join's word) and
// g_join_keeps (made again after a drop: the game being played goes on).
CoopAutoRejoin::Planner g_rejoin;
CoopSessionRequest::Start g_request;   // (the launcher's Host or Join for this start, taken once: FollowStep)
CoopSessionRequest::PageAfterHost g_request_page;   // (... with mode = trial: the Trial page, once hosted; g_mutex)
std::atomic<bool> g_trial_asked{false};             // TrialAsked
CoopSessionRequest::Outcome g_request_outcome;   // (... and whether it is still to be said that it came to nothing)
bool g_player_acted = false, g_player_left = false, g_auto_join = false;
bool g_join_planned = false, g_join_keeps = false;
CoopAutoRejoin::WayBack g_way_back;   // (the link kept dropping: the player's own Join of that game keeps the game too)
std::uint32_t g_refusals_at_own_join = 0;   // Seen::refusals at the player's own last Host or Join (MayJoinByItself)
std::string g_join_asker;   // (the same join made again, at its other address or under another name, keeps it)
std::uint64_t g_last_game_ms = 0;   // when coop.ini's last_invite and the setting were last read
bool g_last_game = false;           // a last game is kept (coop.ini last_invite)
// Row 281: a restart to play the host's seed is due (RejoinAfterRestart, any thread; coop.ini rejoin_once follows it at
// the next update); this start follows one (read once at the first update, then cleared).
std::atomic<bool> g_rejoin_due{false};
std::atomic<bool> g_rejoin_due_mods{false};   // (RejoinForMods, design-mods-match-host-0144)
CoopAutoRejoin::RestartMark g_rejoin_mark;
bool g_rejoin_once_read = false, g_rejoin_once = false;
// The setting as the files have it (ReadOptions, with last_invite): g_menu's own settings are read only when co-op's
// menu opens, so at the game's start they are the defaults (a run: the switch saved them over coop.ini's name).
bool g_auto_rejoin_on = false;
bool g_reconnect_on = true;   // coop-options.ini reconnect (on unless off: a drop is tried again, defaults-0130)
bool g_copied = false;       // this session's invite code was put on the clipboard
bool g_answer_copied = false;   // this join's answer code (WAIT_HOST) was put on the clipboard
// Linux: the automatic copy is tried once per code (CopyThen, off the game's thread). A desktop where the tool
// fails (Steam Deck Game Mode) fails again, and each try forks the whole game.
bool g_copy_tried = false;
bool g_answer_copy_tried = false;
std::uint64_t g_session = 0;   // one more for each Host or Join: a clipboard result of an earlier one is dropped
std::string g_answer_note;   // what became of the friend's answer code the host pasted ("" when none)
// A bare name joined as a PC on the home network (CoopTitleMenu::BareJoinName) with a relay set: its room line, joined
// next when no game there answered within kPcTryMs (a router or ISP that answers any name). Empty: none.
std::string g_room_fallback;
std::uint64_t g_room_fallback_ms = 0;
constexpr std::uint64_t kPcTryMs = 6000;
std::string g_join_text;     // the code (or address) this join used: remembered once connected
bool g_join_saved = false;
CoopAutoRejoin::KeptHost g_join_host;   // the joined game's host, for coop.ini last_host
CoopAutoRejoin::JoinDecision g_after_join;   // (what the join does once in, when the race mode is told)
std::uint32_t g_join_epoch = 0;              // (CoopRaceMode::Epoch at the Join)
bool g_title_ask_ours = false;               // (the drive to the title now was asked by AfterJoin: DropJoinTrip)
bool g_leave_trip = false;                   // (... by a guest's own Leave or the Title screen row: StepLeaveTrip)
bool g_title_since = false;                  // (the title was up since this game was last in a session: KeepsGame)
// design-join-in-game-save-first-0153: a Join with the player's own file loaded, parked until their game is saved
// (SaveFirstStep); nothing of the join has started yet.
struct SaveFirst {
    std::string text;
    std::string asker;
    bool says = false;   // (g_join_says of the press)
    // (fix-retry-saves-own-file-first-0152: a join made by itself, a drop's try say, goes on as what it was)
    bool keeps = false;        // (Join's keeps_game, asked again after the wait)
    bool auto_join = false;    // (g_auto_join)
    bool name_retry = false;   // (g_name_retry)
    bool quiet = false;        // (an earlier try since the drop said these lines)
    std::string folder;
    CoopSaveFirst::SlotTimes before;   // (the folder's slots at the ask)
    CoopSaveFirst::Wait wait;
};
std::optional<SaveFirst> g_save_first;
// The join whose save was refused: the Join page's "Join without saving".
struct Unsaved {
    std::string text = {};
    std::string asker = {};
    // (fix-rejoin-from-boss-room-0152: what the player's next Join does, CoopSaveFirst::AfterRefusal)
    CoopSaveFirst::Refused why = CoopSaveFirst::Refused::passing;
    std::string folder = {};
    CoopSaveFirst::SlotTimes before = {};   // (the folder's slots when that save was asked)
    std::uint64_t at_ms = 0;                // (when it was refused)
};
std::optional<Unsaved> g_unsaved;
bool g_save_done = false;   // (the Join called now: the game was saved for it, or the player goes without)
bool g_join_save_done = false;   // (... of the join that runs: made again before it was in, it needs no second save)
// Joins made by themselves that save first: their lines are said once from a drop to the next time in (or the player's
// own Join), not at each of the tries.
bool g_tries_said_saving = false, g_tries_said_unsaved = false;
std::vector<std::string> g_lan_lines;   // "Same network"'s or "VPN"'s lines while they are shown
std::string g_lan_password;             // the join password those lines hold (a new one: they are old)
std::string g_host_bind;                // the last Host's server_bind ("": every adapter); before one, the game start's
std::uint64_t g_next_session_ms = 0;
std::atomic<int> g_wanted{HOS_COOP_MENU_WANT_NOTHING};

// Row 236 (and row 279's other half): g_mutex guards this file's state only. The game's own threads take it (the
// - menu's FollowMenu: CloseNative, NativeBackLeaves, NativeView, NativeInput, Key...; the title's rows), so Tick
// never holds it across network, file or device work: what it needs from co-op's other parts (the host's status, the
// session, the player list, the rules, coop.ini) is read before it takes g_mutex (Gather) and read from there
// (Status, Lobby, Players...). A Host, Join or Leave made meanwhile reads live again (Fresh).
struct Outside {
    HosCoopStatus st{};
    CoopLobby::Seen seen;
    decltype(CoopHook::PlayerList()) players;
    std::vector<std::string> asking;
    CoopDifficulty::State difficulty;
    CoopDifficulty::Choice next_lobby;   // (the next lobby's: its first read is a file)
    std::uint16_t character = 0;
    std::optional<std::string> ini;                  // coop.ini (every 5 s: Follow's launcher port and last game)
    std::optional<CoopTitleMenu::Options> options;   // the files' settings, with ini
    CoopVoice::MicStatus mic = CoopVoice::MicStatus::unknown;   // (row 229) the voice's microphone, its own lock
    // While a page shows (GatherPage): the save's and the Trial's answers, behind their own locks (a save being copied
    // or read holds the save's; fix-menu-step-stall-0152).
    std::optional<CoopRogueModule::MenuTrial> trial;
    std::optional<CoopSave::NewerSave> newer;
    std::optional<std::string> resync_held;
};
Outside Gather(bool files) {
    Outside o;
    o.st.size = sizeof o.st;
    CoopHookshot::HostMenu().Status(&o.st);   // (from any thread: coop_host_menu.h)
    o.seen = CoopLobby::Now();
    o.players = CoopHook::PlayerList();
    o.asking = CoopLobby::Asking();
    o.difficulty = CoopDifficulty::Get();
    o.next_lobby = CoopDifficulty::NextLobby();
    o.character = CoopCharColours::ShownCharacter();
    o.mic = CoopVoice::Status();
    if (files) {
        o.ini = ReadText(CoopIni());
        o.options = ReadOptions();
    }
    return o;
}
// Read once from the disk and kept: the Steam link's program beside the module.
bool SteamHere() {
    static const bool here = !CoopSteamLink::HelperProgram().empty();
    return here;
}
// What only a page that shows needs (SessionNow).
void GatherPage(Outside& o) {
    SteamHere();
    ExefsList();   // (its first read is files too: RefreshSession)
    o.trial = CoopRogueModule::MenuState();
    o.newer = CoopSave::NewerSaveOffer();
    o.resync_held = CoopSave::ResyncHeld();
}
const Outside* g_outside = nullptr;   // (under g_mutex, set by Tick and OpenNow only: their Gather; null: read live)
void Fresh() { g_outside = nullptr; }   // a Host, Join or Leave: what was gathered is old
CoopLobby::Seen Lobby() { return g_outside != nullptr ? g_outside->seen : CoopLobby::Now(); }
decltype(CoopHook::PlayerList()) Players() { return g_outside != nullptr ? g_outside->players : CoopHook::PlayerList(); }
std::vector<std::string> Asking() { return g_outside != nullptr ? g_outside->asking : CoopLobby::Asking(); }
CoopDifficulty::State Difficulty() { return g_outside != nullptr ? g_outside->difficulty : CoopDifficulty::Get(); }
CoopDifficulty::Choice NextLobby() { return g_outside != nullptr ? g_outside->next_lobby : CoopDifficulty::NextLobby(); }
std::uint16_t Character() { return g_outside != nullptr ? g_outside->character : CoopCharColours::ShownCharacter(); }

// Co-op that came with the game's start (g_coop_on: coop.ini's server line or LICHII_COOP_SERVER, as Nucleus's
// handler, an older kit's Host/Join .bat or a test kit write them) holds the Multiplayer page only while it is in a
// game: the server took this game in (WELCOME). A line that names no server running (a Nucleus instance folder or a
// copied game started by hand, row 170: "The menu items for mp in game don't work at all") never gets there, and
// the page's Host, Join and Find a game are the player's again.
bool LauncherLive() {
    return g_coop_on && Lobby().connected;
}

// The player ends co-op that came with the game's start: Leave (keep_ini), or their own Host or Join while it is not in
// a game. The client goes as the menu's own does (CoopHook::End; CoopHook::Begin may run again). Host and Join comment
// out coop.ini's server and join password lines, which named no game running, so the next start of this game by hand is
// solo (a launcher writes them again at its own start). Leave keeps them: it ends co-op for this run, and the next start
// joins as its settings say.
// A local co-op seat (player 2-9 of this PC's session, v4 profileB..): its coop.ini's session lines are player 1's game
// on this PC (127.0.0.1 only), the one game it can join; they are kept, and its own Join goes there (Join).
bool ThisLocalSeat() {
    return CoopLocalStart::LocalSeat(std::getenv(CoopLocalStart::kProfileEnv));
}

void EndLauncher(const char* why, bool keep_ini = false) {
    if (!g_coop_on) return;
    g_coop_on = false;
    CoopTitle::StopSaveWait();   // (A303: before the client goes, or the title says that the host's game ended)
    CoopHookshot::StopSteamWay();   // (Steam ways: it began beside the start's session)
    CoopHook::End();
    CoopLobby::Forget();   // (the Lobby tab shows nobody once co-op is left, as the menu's own Leave)
    if (keep_ini) {
        LOG_INFO(Core, "coop: multiplayer tab: co-op that came with the game's start ended: {} (its settings are kept: "
                       "the next start of the game joins as they say)", why);
        return;
    }
    const std::string before = ReadText(CoopIni());
    const std::string after = ThisLocalSeat() ? before   // (kept: the way back to player 1's game; the kit writes them anyway)
                                              : CoopTitleMenu::IniUnset(CoopTitleMenu::IniUnset(before, "server"), "password");
    const bool kept = after == before || WriteText(CoopIni(), after);
    LOG_INFO(Core, "coop: multiplayer tab: co-op that came with the game's start ended: {}{}", why,
             after == before ? "" : kept ? " (coop.ini's server line commented out)" : " (coop.ini could not be written)");
}
// What a page reads from the files and devices as it opens (ShowTab, Open): read before g_mutex too.
struct Opening {
    CoopTitleMenu::Options options;
    bool saves = false;    // CoopSave::MultiplayerSaves
    std::string coop;      // coop.ini (the Join page's last game)
    bool input = false;    // CoopInput::Available, and its rows
    std::string controller, keyboard;
    std::optional<std::vector<std::string>> microphones;   // (only while voice is on: none opened)
    bool skip_title = false;   // Longshot's Skip title screen is on (design-longshot4-ui 0028; off g_mutex: the game's list)
    std::shared_ptr<const CoopPuppetConfig::CharacterScan> characters;   // (the worker's last: FeedCharacterAges)
};
// `wait`: for the first character scan, when none has finished yet (a page that is not fed again later).
Opening GatherOpening(bool wait = true) {
    Opening o;
    o.options = ReadOptions();
    o.saves = CoopSave::MultiplayerSaves();
    o.coop = ReadText(CoopIni());
    o.input = CoopInput::Available();
    if (o.input) o.controller = CoopInput::ControllerRow(), o.keyboard = CoopInput::KeyboardRow();
    if (o.options.voice) o.microphones = CoopVoice::Microphones();
    const auto skip = CoopLongshotSettings::Find(CoopLongshotSettings::kSkipTitleKey);
    o.skip_title = skip.has_value() && skip->value != 0;
    o.characters = wait ? CoopPuppetConfig::CharactersWait() : CoopPuppetConfig::Characters();
    // (a mod pack added since that scan: on the page as soon as the worker has it, MenuStep)
    CoopPuppetConfig::RescanCharacters();
    return o;
}
const Opening* g_opening = nullptr;   // (under g_mutex, set by MenuStep for a SHOW: ShowTab reads it; null: live)

// The LAN line Follow made (the hosting game is there), said by FollowStep after g_mutex: it sends on the network.
std::optional<CoopLan::Game> g_announce;

// g_mutex, timed (row 236's proof): a wait or a hold over kSlowMs is logged with the function's name, again only when
// it is twice the longest logged for that name (a few lines per run, never one per frame).
constexpr std::uint64_t kSlowMs = 20;
CoopMenuHandoff::Parts g_parts;   // (g_mutex) the steps of the hold going on (fix-menu-step-stall-0152)
class MenuLock {
public:
    explicit MenuLock(const char* what) : what_(what) {
        const auto t0 = std::chrono::steady_clock::now();
        lock_ = std::unique_lock<std::mutex>(g_mutex);
        from_ = std::chrono::steady_clock::now();
        g_parts.Clear();
        Slow("waited", Ms(from_ - t0));
    }
    ~MenuLock() { Slow("held", Ms(std::chrono::steady_clock::now() - from_)); }
    MenuLock(const MenuLock&) = delete;
    MenuLock& operator=(const MenuLock&) = delete;
    static std::uint64_t Ms(std::chrono::steady_clock::duration d) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
    }

private:
    void Slow(const char* how, std::uint64_t ms) {   // (g_mutex held)
        if (ms <= kSlowMs) return;
        static std::map<std::string, std::uint64_t> logged;
        if (!CoopMenuHandoff::SlowToLog(logged[std::string(how) + " " + what_], ms, kSlowMs)) return;
        LOG_WARNING(Core, "coop: multiplayer tab: the menu's lock {} {} ms in {}{}", how, ms, what_, g_parts.Text(kSlowMs));
    }
    const char* what_;
    std::unique_lock<std::mutex> lock_;
    std::chrono::steady_clock::time_point from_;
};

// One step of the work under g_mutex, timed for the slow hold's line. `name`: a literal.
class Part {
public:
    explicit Part(const char* name) : name_(name) {}
    ~Part() { g_parts.Add(name_, MenuLock::Ms(std::chrono::steady_clock::now() - from_)); }
    Part(const Part&) = delete;
    Part& operator=(const Part&) = delete;

private:
    const char* name_;
    std::chrono::steady_clock::time_point from_ = std::chrono::steady_clock::now();
};

HosCoopStatus Status() {
    if (g_outside != nullptr) return g_outside->st;
    HosCoopStatus st{};
    st.size = sizeof st;
    CoopHookshot::HostMenu().Status(&st);
    return st;
}

// Link's look (coop_look.h): CoopLook::SetPending when the player picks, ApplyOnUnpause when the menu closes; the
// look is worn on the game's next frame (CoopLook::Frame). These two are the only places it is wired.
std::vector<std::string> ChooseLook(const std::string& colour) {
    LOG_INFO(Core, "coop: multiplayer tab: Link's look: {}", colour.empty() ? std::string("by player number") : colour);
    CoopLook::Look look = CoopLook::Shown();
    look[CoopLook::Part::tunic] = CoopColors::Parse(colour);   // ("" or an unknown name: by player number)
    CoopLook::SetPending(look);
    return {"Link wears it when this menu closes."};
}
void WearChosenLook() {
    CoopLook::ApplyOnUnpause();
}
// The Customize page's look (coop_look_menu.h): every part at once.
std::vector<std::string> ChooseLookParts(const CoopLook::Look& look) {
    LOG_INFO(Core, "coop: multiplayer tab: customize: {} part colour(s) chosen", CoopLook::Wire(look).size());
    CoopLook::SetPending(look);
    return {"Link wears it when this menu closes."};
}


std::string ShareCode(const HosCoopStatus& st, bool copied, bool steam);   // (below)
bool HostThisPcOnly();   // (below)

// What the module's host is doing, in plain words (CoopTitleMenu::PlainStatus). Only reads: what follows from
// the state (codes on the clipboard, the host's save loaded) is Tick's.
std::vector<std::string> StatusLines(const HosCoopStatus& st, const CoopLobby::Seen& seen) {
    CoopTitleMenu::HostView v;
    v.in_session = seen.connected;
    v.refused = seen.refused;
    v.banned = seen.banned;
    v.message = st.message;
    v.host = g_doing == "hosting";
    v.state = st.state;
    v.problem = st.problem;
    v.players = st.players;
    v.invite_done = st.invite_done != 0;
    v.invite = st.invite;
    v.code_shown = !ShareCode(st, false, false).empty();   // (as the Code row, RefreshSession)
    v.answer = st.answer;
    v.copied = g_copied;
    v.local_seat = !v.host && ThisLocalSeat();
    v.this_pc_only = HostThisPcOnly();
    if (v.host && v.state == HOS_COOP_HOSTING && !g_lan_lines.empty() && g_lan_password == st.password) {
        return g_lan_lines;
    }
    // (the room is the Host page's Room row: no line of its own here, which said it a second time)
    std::vector<std::string> lines = CoopTitleMenu::PlainStatus(v);
    if (!g_answer_note.empty() && v.problem != HOS_COOP_PROBLEM_BAD_CODE) {
        lines.push_back(v.players > 1 ? "Connected!" : g_answer_note);
    }
    return lines;
}

// The joined game's host, once, when the player list has the name (KeptHost).
std::optional<std::string> JoinedHost() {
    const CoopLobby::Seen seen = Lobby();
    return seen.connected ? g_join_host.Tick(seen.host, seen.no_host, Players()) : std::nullopt;
}

// A join that connected: remembered for "Join <host> again", and the host's save loaded at the title in one step
// (the menu closes there, so the game takes the presses). From Tick (the game's frame): writes coop.ini.
void Joined() {
    g_join_saved = true;
    g_way_back.Forget();   // (in: g_join_keeps has its word)
    g_join_host.Start();
    const std::string host = JoinedHost().value_or("your friend");
    std::string coop = ReadText(CoopIni());
    // (the start's game joined again: its password as KeptStartLine has it)
    coop = CoopTitleMenu::IniSet(coop, "last_invite",
                                 g_join_text == g_start_line ? CoopTitleMenu::KeptStartLine(coop, g_start_line) : g_join_text, true);
    coop = CoopTitleMenu::IniSet(coop, "last_host", host, true);
    WriteText(CoopIni(), coop);
    const bool title = CoopTitle::StartSaveWait(host);
    if (title) g_wanted = HOS_COOP_MENU_WANT_CLOSE;
    // The rest waits for the session's race mode (Tick, StepAfterJoin): the host's MOD_SETTINGS tell it, after the welcome.
    g_after_join.Start(NowMs(), title, g_join_keeps);
    if (!CoopAutoRejoin::ToldForJoin(g_join_epoch, CoopRaceMode::Epoch(), CoopRaceMode::Told())) {
        LOG_INFO(Core, "coop: multiplayer tab: joined: the race mode is not told yet");
    }
}

// The game that co-op's start settings joined: remembered as Joined does, so a Join after Leave, a kick or a lost link
// finds its address with its port. From Tick, each update while that co-op is on.
void KeepStartStep() {
    if (!g_coop_on || g_start_line.empty()) return;
    const CoopLobby::Seen seen = Lobby();
    if (!g_start_kept) {
        const auto what = CoopAutoRejoin::KeepStartGame(seen.connected, ThisLocalSeat(), g_start_local_port != 0, seen.self,
                                                         seen.host, seen.no_host);
        if (what == CoopAutoRejoin::KeepStart::wait) return;
        g_start_kept = true;
        if (what == CoopAutoRejoin::KeepStart::never) return;
        g_join_host.Start();
        const std::string before = ReadText(CoopIni());
        const std::string line = CoopTitleMenu::KeptStartLine(before, g_start_line);
        std::string coop = CoopTitleMenu::IniSet(before, "last_invite", line, true);
        const auto host = JoinedHost();
        // (the same game as last time keeps its host's name until the player list has it)
        if (host || CoopTitleMenu::IniGet(before, "last_invite").value_or("") != line) {
            coop = CoopTitleMenu::IniSet(coop, "last_host", host.value_or("your friend"), true);
        }
        const bool kept = coop == before || WriteText(CoopIni(), coop);
        LOG_INFO(Core, "coop: multiplayer tab: the game joined at the game's start is {}kept as the last game{}",
                 kept ? "" : "not ", kept ? "" : " (coop.ini could not be written)");
    } else if (const auto host = JoinedHost()) {
        WriteText(CoopIni(), CoopTitleMenu::IniSet(ReadText(CoopIni()), "last_host", *host, true));
    }
}

// The join's drive to the title: dropped once the session it was started for is over (`joined` false).
void DropJoinTrip(bool joined, const char* why) {
    switch (CoopAutoRejoin::JoinTripStep(g_title_ask_ours, CoopPauseTab::GoingToTitle(), joined, CoopSave::OnTitle())) {
    case CoopAutoRejoin::JoinTrip::keep: return;
    case CoopAutoRejoin::JoinTrip::cancel: CoopPauseTab::CancelToTitle(why); break;
    case CoopAutoRejoin::JoinTrip::clear: break;
    }
    g_title_ask_ours = false;
}

// A guest's own Leave walks to the title now: the file played is the friend's save, and not in race mode (each plays
// their own save there).
bool LeaveWalks() {
    return g_doing != "hosting" && CoopSave::PlaysCoopSave() && !CoopRaceMode::InForce();
}

// The game saves into the player's own folder now: not a friend's save's, not a Trial run's.
bool OwnSaveFolder() {
    const std::string dir = CoopSave::FolderNow();
    return !dir.empty() && !coop::host::save::is_coop_dir(dir) && !coop::host::save::is_trial_dir(dir);
}

// Whether a join with `text` keeps the game being played (CoopAutoRejoin::KeepsGame). `again`: made again after a drop.
bool KeepsGameNow(bool again, const std::string& text) {
    return CoopAutoRejoin::KeepsGame(again || g_way_back.Keeps(text), CoopOwnFile::TheHold().Waiting(), g_title_since,
                                     OwnSaveFolder());
}

// Row 378b: in race mode this game plays its own save, so no save to load at the title, and no way back to the title
// for one. The title says it (SaveWait's own saves).
void AfterJoin(CoopAutoRejoin::AfterJoin what) {
    switch (what) {
    case CoopAutoRejoin::AfterJoin::own_save:
        LOG_INFO(Core, "coop: multiplayer tab: joined in race mode: this game plays its own save");
        break;
    case CoopAutoRejoin::AfterJoin::title_load:
        CoopTitle::LoadHostSaveOnTitle();   // (the host's save, once in, loads by itself: Continue pressed for them)
        LOG_INFO(Core, "coop: multiplayer tab: joined at the title: the host's save loads once it is in");
        break;
    case CoopAutoRejoin::AfterJoin::to_title:
        // (the player's own join with a file loaded: back to the title by itself, where the host's save loads. An
        // auto-rejoin after a drop keeps the game being played: `stay`)
        LOG_INFO(Core, "coop: multiplayer tab: joined in the game: back to the title for the host's save");
        // (one that runs already is its own asker's, or an earlier try's of this join)
        g_title_ask_ours = CoopAutoRejoin::JoinTripOurs(g_title_ask_ours, CoopPauseTab::GoingToTitle());
        CoopPauseTab::ToTitle();
        CoopTitle::LoadHostSaveOnTitle();
        break;
    case CoopAutoRejoin::AfterJoin::stay:
        LOG_INFO(Core, "coop: multiplayer tab: joined in the game: the host's save is used from the title on");
        break;
    }
}

// A join that is in and has not done its AfterJoin yet: asked every update, answered once.
void StepAfterJoin(bool connected) {
    if (!g_after_join.Waiting()) return;
    if (g_doing != "joined") {
        g_after_join.Cancel();
        return;
    }
    if (!connected) {
        g_after_join.Hold(NowMs());
        return;
    }
    // (the epoch first, then told, then the mode, each its own statement: the network thread sets them the other way
    // round, so a welcome between two reads never passes the last session's "told" off as this one's)
    const std::uint32_t epoch = CoopRaceMode::Epoch();
    const bool told = CoopAutoRejoin::ToldForJoin(g_join_epoch, epoch, CoopRaceMode::Told());
    const auto what = g_after_join.Tick(NowMs(), told, CoopRaceMode::InForce(), CoopSave::TitleUp());
    if (!what) return;
    if (g_after_join.TimedOut()) {
        LOG_INFO(Core, "coop: multiplayer tab: joined: the host's settings did not come in {} ms: taken as no race",
                 CoopAutoRejoin::kRaceToldWaitMs);
    }
    AfterJoin(*what);
}

// What co-op is doing, for the tab.
std::string ShareCode(const HosCoopStatus& st, bool copied, bool steam = true);   // (below: the code a host gives its friends)
// Join a game > Steam friends (design-steam-relay-0144 phase 2): the Steam link runs only while that list shows.
CoopSteamLink::FriendsList& SteamFriends() {
    static CoopSteamLink::FriendsList list;
    return list;
}

CoopPauseMenu::Session SessionNow() {
    const HosCoopStatus st = Status();
    const CoopLobby::Seen seen = Lobby();   // what the Lobby tab shows too
    CoopPauseMenu::Session s;
    const bool launcher = LauncherLive();
    const int state = CoopTitleMenu::LauncherState(st.state, launcher);
    switch (CoopTitleMenu::ShownState(state, g_doing == "hosting", seen.connected)) {
    case HOS_COOP_STARTING: s.state = State::kStarting; break;
    case HOS_COOP_HOSTING: s.state = State::kHosting; break;
    case HOS_COOP_JOINING: s.state = State::kJoining; break;
    case HOS_COOP_WAIT_HOST: s.state = State::kWaitHost; break;
    case HOS_COOP_CONNECTED: s.state = State::kJoined; break;
    case HOS_COOP_FAILED: s.state = State::kFailed; break;
    default: s.state = State::kOff; break;
    }
    s.hosting = g_doing == "hosting";
    s.this_pc_only = HostThisPcOnly();
    s.public_game = s.hosting && g_hosted_public;
    s.friends_only = s.hosting && g_hosted_friends_only;
    s.by_launcher = launcher;
    s.saving = g_save_first.has_value();
    s.unsaved = g_unsaved.has_value();
    s.save_first = CoopAutoRejoin::BeforeJoined(false, CoopSave::OnTitle(), OwnSaveFolder(), false) ==
                   CoopAutoRejoin::BeforeJoin::save_first;
    s.rejoin_keeps = KeepsGameNow(false, g_menu.rejoin_code());
    s.leave_to_title = LeaveWalks();
    s.title_row = CoopSave::PlaysCoopSave() && !CoopPauseTab::GoingToTitle();
    // (design-steam-relay-0144 phase 2: Join a game's Steam friends row; the program and the switch do not change
    // while the game runs)
    // steam-opt-in-0151: the program is looked for once; whether it may run is the player's Use Steam answer, now
    const bool steam_here = SteamHere();
    s.steam_here = steam_here;
    s.steam_link = steam_here && CoopSteamLink::SteamAllowed();
    if (s.state == State::kJoined) {   // (row 620: the save's own answer)
        s.resync_held = g_outside != nullptr && g_outside->resync_held ? *g_outside->resync_held : CoopSave::ResyncHeld();
    }
    {   // design-rogue-core P1b: Game modes > Trial of Courage (also with no session: solo)
        const Part part("trial");
        CoopRogueModule::SetArena(g_menu.options().trial_arena);
        const CoopRogueModule::MenuTrial t =
            g_outside != nullptr && g_outside->trial ? *g_outside->trial : CoopRogueModule::MenuState();
        s.trial = {t.offered,  t.state,  t.wave,  t.elapsed_ms, t.arena,      t.problem,   t.result,
                   t.record,   t.shown,  t.own,   t.host_state, t.host_wave,  t.trip_busy, t.never_in,
                   t.orphan};
        s.trial.kit = t.kit;
        s.trial.weekly = t.weekly;
        s.trial.week_arena = t.week_arena;
        s.trial.week_problem = t.week_problem;
        s.trial.week_wave = t.week_wave;
        for (const auto& f : t.feats) s.trial.feats.push_back({f.id, f.have, f.done});   // design-trial-feats-0153
        // (design 4.6: Resync from host is refused in a run)
        if (s.state == State::kJoined && t.state != 0 && s.resync_held.empty()) {
            s.resync_held = CoopRogue::kNotInRunLine;
        }
    }
    // design-unstuck-row-0143: the hook's last plan says whether Unstuck can be pressed now (live sessions only)
    if (s.state == State::kJoined || s.state == State::kHosting) s.unstuck_held = CoopTeleport::UnstuckHeld();
    // fix-host-migration-page-0141: the server's host now (its HOST message), so a migrated host's pages are a host's.
    // Joined only (a reconnect is joining; its host number 0 for a moment is no host), never a local seat (seats never host).
    // design-official-game-host-rows-0145: a server with no hosting game (seen.no_host) gives that game no host's
    // powers: the guest's pages, and the words say nobody hosts (Session::no_host).
    s.host_now = !s.hosting && s.state == State::kJoined && seen.connected && seen.host != 0 && seen.host == seen.self &&
                 !seen.no_host;
    s.no_host = !s.hosting && s.state == State::kJoined && seen.connected && seen.no_host;
    if (s.hosting) {
        s.players = st.players;
        // (shown: never with the join password. design-steam-relay-0144 phase 2: the Code row keeps the code for
        // friends without Steam; the Steam code has its own row, first)
        s.code = ShareCode(st, false, false);
        s.steam_code.assign(st.steam_code, strnlen(st.steam_code, sizeof st.steam_code));
        s.steam_state = st.steam_state;
        // (owner8: local co-op's host, 127.0.0.1 only, runs no invite round: its Copy invite code row said
        // "Starting..." for ever. No round: done, with no code)
        s.no_code = st.no_invite != 0;
        s.code_done = st.invite_done != 0 || s.no_code;
        // (the Host page's Join password row, shown on A, and its Let in and Refuse rows; the password is never logged)
        if (st.state == HOS_COOP_HOSTING) s.password.assign(st.password, strnlen(st.password, sizeof st.password));
        s.asking = Asking();
    } else {
        if (s.host_now) s.asking = Asking();   // (the server asks the host now about a join: JoinKnock to its host_)
        const auto players = Players();
        s.players = static_cast<int>(players.size());
        // (read each time: at the join the list may still be empty, and the host can change)
        if (s.state == State::kJoined && seen.connected && seen.host != 0 && !seen.no_host) {
            for (const auto& row : players) {
                if (row.number == seen.host) s.host_name = row.name;
            }
        }
        s.code = st.state == HOS_COOP_WAIT_HOST ? st.answer : "";
    }
    // design-rehost-newer-save-0153: also the first player on a server that runs elsewhere, whose save is the game's
    if (s.host_now || (s.hosting && st.state == HOS_COOP_HOSTING)) {
        CoopSave::NewerSave newer = g_outside != nullptr && g_outside->newer ? *g_outside->newer : CoopSave::NewerSaveOffer();
        s.newer_save = std::move(newer.id);
        s.newer_save_help = std::move(newer.help);
        s.newer_save_from = std::move(newer.from);
        s.newer_save_down = newer.turned_down;
    }
    s.lines = StatusLines(st, seen);
    // (the session's rules in force, the server's: Co-op settings' host rows show them, and change them for a host)
    if (seen.connected) {
        const CoopDbno::Rules rules = CoopDbno::Current();
        s.rules = true;
        s.pvp = CoopPvp::SwitchOn();  // the switch's own value (H&V runs hits without it: CoopPvp::On)
        s.party_wait = CoopPartyWait::On();
        s.enhance = CoopEnhance::On();
        s.gold_own = CoopGoldMode::NotShared();
        s.race = CoopRaceMode::InForce();
        s.race_running = CoopRaceClock::Now().on;
        s.race_goal = static_cast<int>(CoopRaceClock::RowGoal());
        s.floor_switches = CoopSwitchStandMode::InForce();
        s.pickups_shared = CoopPickupShare::Setting();
        s.pause_world = CoopPauseWorldMode::InForce();
        s.hv = CoopHvMode::Wanted();
        s.side = CoopHvSideGame::MyPick();
        const CoopHvSetupGame::View setup = CoopHvSetupGame::Now();
        s.hv_stage = setup.stage;
        s.hv_preflight = setup.preflight;
        s.self_number = setup.self;
        s.hv_starting = setup.starting;
        s.hv_entered = CoopHvPlaceGame::Entered();   // (Phase 2: the Place row and Start)
        s.hv_place_names = CoopHvPlaceGame::Names();
        if (s.hv.on) {   // (the setup page's player and checklist rows)
            for (const auto& row : Players()) {
                s.sides.push_back({row.number, row.name, CoopHvSideGame::PickOf(row.number)});
            }
        }
        s.round_running = CoopHvSideGame::RoundRunning();
        s.dbno = rules.on;
        s.dbno_bleed_s = rules.bleed_s;
        s.dbno_revive_tenths = rules.revive_tenths;
        s.dbno_revive_life = rules.revive_life;
        s.dbno_boss = rules.boss_grow != 0;
    }
    return s;
}

}  // namespace

const std::string& ExefsList() {
    static const std::string text = [] {
        std::string t;
        std::error_code ec;
        const std::filesystem::path p = CoopRuntime::GameDir() / "exefs_patches.txt";
        if (std::filesystem::is_regular_file(p, ec)) {
            if (std::FILE* f = std::fopen(p.string().c_str(), "rb")) {
                char buf[4096];
                for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0 && t.size() < (1u << 20);) t.append(buf, n);
                std::fclose(f);
            }
        }
        // owner5b 5c: Longshot 4 writes no such file (its code mods are built in behind a switch): the same list from
        // profile.json (the boot list) and trust.json (CoopProfileMods::BuiltCodeList).
        if (const auto profile = CoopProfileMods::ProfileFromEnv(); t.empty() && !profile.empty()) {
            const auto boot = CoopProfileMods::Boot();
            t = CoopProfileMods::BuiltCodeList(profile, boot ? *boot : CoopProfileMods::Read(profile));
            std::size_t code = 0;
            for (std::size_t at = 0; (at = t.find("\tcode\t", at)) != std::string::npos; ++at) ++code;
            LOG_INFO(Core, "coop: pause: Longshot 4: the game's code mods from profile.json and trust.json ({}): {} built in "
                           "and on{}",
                     boot ? "the boot list" : "read now", code, code != 0 ? "" : " (none)");
        }
        return t;
    }();
    return text;
}

// The Local co-op page's Start (below, with the local co-op host): its kLocalStart text.
void LocalAsked(std::string_view text);

namespace {
void ShowFiles(const CoopTitleMenu::Options& files);   // the menu takes the files' settings, and the game with it (below)

void RefreshSession(bool now) {
    if (now || NowMs() >= g_next_session_ms) {
        const Part part("session");
        g_next_session_ms = NowMs() + 250;
        g_menu.SetSession(SessionNow());
        const CoopDifficulty::State d = Difficulty();
        g_menu.SetDifficulty({d.connected, d.can_edit, d.choice, d.values, NextLobby()},
                             static_cast<int>(CoopHvSideGame::Heroes(CoopHvSide::Numbers(Players()))));
        g_menu.SetCharacter(Character() != 0);   // (#308's Customize page: Link's colours wait)
        // (one home for Link's look: Character Select's Customize screen when his code is in the game)
        g_menu.SetSnailHome(CoopPauseTab::CharselCodeBuiltIn(ExefsList()));
    }
}

// The clipboard without stopping the game (row 236's rule: no device work under g_mutex on the game's threads).
// On Linux a copy or a paste runs wl-copy / wl-paste, xclip or xsel and waits for it (up to 2 s); done on the game's
// thread, that stopped the frames (hosting in Steam Deck Game Mode, where the tool fails, fell to a few frames a
// second). On Windows OpenClipboard fails while another program holds the clipboard, and its retries held the menu's
// lock ~200 ms in NativeInput (row 565: "the menu's lock held 202 ms"). On both a copy or a paste runs on the
// clipboard's own thread (coop_clipboard_jobs.h) and `done` runs on a later Tick (Delivered), under g_mutex; each
// `done` checks the page, field or session that asked is still the one. SDL's own clipboard (a Linux paste on the
// window's thread) is read at once.
using CopyDone = std::function<void(bool)>;
using PasteDone = std::function<void(std::optional<std::string>)>;
std::vector<std::pair<std::uint64_t, CopyDone>> g_copying;
const char* g_copy_way = "";   // (Delivered, for the copy's `done`: the way that took it, CoopClipboard::Done::way)
std::string g_copy_why;        // (Delivered, the same: why none took it, CoopClipboard::Done::why; "" taken or Windows)
// The log's words for a copy's result: "" taken, " (it could not be: <why>)" not (each way's answer, Linux).
std::string CopyResult(bool ok) {
    if (ok) {
        return {};
    }
    return g_copy_why.empty() ? std::string(" (it could not be)") : " (it could not be: " + g_copy_why + ")";
}
#ifndef _WIN32
// Linux: a copy neither SDL's clipboard nor a tool took (the paste note's words: coop_host_menu.cpp ReadPastedAnswer).
constexpr const char* kCopyFailedWhy =
    "The code could not be copied: no clipboard tool. Type it into your chat, or install wl-clipboard (Wayland) or "
    "xclip (X11).";
#endif
std::vector<std::pair<std::uint64_t, PasteDone>> g_pasting;

#ifdef _WIN32
// Windows' clipboard thread: CoopFiles::SetClipboardText / ReadClipboard (their OpenClipboard retries) run there.
CoopClipboard::Jobs& ClipboardJobs() {
    static CoopClipboard::Jobs jobs;
    return jobs;
}

std::uint64_t CopyLater(std::string text) {
    return ClipboardJobs().Add([text = std::move(text)] {
        CoopClipboard::Done d;
        d.ok = SetClipboardText(text);
        return d;
    });
}

std::uint64_t PasteLater() {
    return ClipboardJobs().Add([] {
        CoopClipboard::Done d;
        d.text = CoopFiles::ReadClipboard();
        d.ok = d.text.has_value();
        return d;
    });
}

std::optional<CoopClipboard::Done> TakeClipboard(std::uint64_t ticket) {
    return ClipboardJobs().Take(ticket);
}
#else
using CoopClipboard::CopyLater;
using CoopClipboard::PasteLater;
std::optional<CoopClipboard::Done> TakeClipboard(std::uint64_t ticket) {
    return CoopClipboard::Take(ticket);
}
#endif

void CopyThen(const std::string& text, CopyDone done) {
    g_copying.emplace_back(CopyLater(text), std::move(done));
}

void PasteThen(PasteDone done) {
#ifndef _WIN32
    if (std::optional<std::string> now = CoopClipboard::PasteNow()) {
        done(std::move(now));
        return;
    }
#endif
    g_pasting.emplace_back(PasteLater(), std::move(done));
}

// The clipboard's finished jobs, handed to their `done` (each may start another job).
void Delivered() {
    for (std::size_t i = 0; i < g_copying.size();) {
        if (const auto d = TakeClipboard(g_copying[i].first)) {
            CopyDone done = std::move(g_copying[i].second);
            g_copying.erase(g_copying.begin() + static_cast<std::ptrdiff_t>(i));
            g_copy_way = d->way != nullptr ? d->way : "";
            g_copy_why = d->why;
            done(d->ok);
            g_copy_way = "";
            g_copy_why.clear();
        } else {
            ++i;
        }
    }
    for (std::size_t i = 0; i < g_pasting.size();) {
        if (auto d = TakeClipboard(g_pasting[i].first)) {
            PasteDone done = std::move(g_pasting[i].second);
            g_pasting.erase(g_pasting.begin() + static_cast<std::ptrdiff_t>(i));
            done(std::move(d->text));
        } else {
            ++i;
        }
    }
}

bool Busy();
// `asker`: who asks, for the relay's answer in the log (row 1218); a join of the planner's passes its reason.
bool Join(const std::string& text, bool keeps_game = false, const std::string& asker = "the menu's Join");
void JoinLooked();   // (a join waiting for its name lookup goes on: FollowStep, each Tick)
void DropJoinWait();   // (a join waiting for its name lookup: dropped; Host, Join, Leave)
// A join the host turned away because the name is in use there (two PCs' Nucleus players both "Player1", a friend of
// the same name): joined again as "<name> (2)", (3)... for this session only, the saved name kept. g_mutex.
std::string g_name_suffix;
int g_name_tries = 0;
bool g_name_retry = false;   // (the Join now is that one: its suffix kept)

// The code a host gives its friends (CoopTitleMenu::HostShareText): its room on the relay ("<room>@<relay>"), else the
// relay's join code ("<CODE>@<relay>"), else the invite code; "" none yet. Join takes each of them. `copied` (the
// clipboard): the join password after a relay line, so a friend's paste joins (a line without it never did); shown on
// the Host page: bare (the password only when the player asks for it).
constexpr std::uint64_t kRelayWaitMs = 6000;
// Hosting on a loopback address (server_bind, or local co-op's host): only this PC reaches the server, so no code or
// address is given out.
bool HostThisPcOnly() { return g_doing == "hosting" && (g_hosted_local || CoopTitleMenu::ThisPcAddress(g_host_bind)); }

std::string ShareCode(const HosCoopStatus& st, bool copied, bool steam) {
    if (HostThisPcOnly()) return {};
    return CoopTitleMenu::HostShareText(std::string_view(st.relay_room, strnlen(st.relay_room, sizeof st.relay_room)),
                                        std::string_view(st.relay_code, strnlen(st.relay_code, sizeof st.relay_code)),
                                        std::string_view(st.invite, strnlen(st.invite, sizeof st.invite)),
                                        copied ? std::string_view(st.password, strnlen(st.password, sizeof st.password))
                                               : std::string_view(),
                                        copied,
                                        steam ? std::string_view(st.steam_code, strnlen(st.steam_code, sizeof st.steam_code))
                                              : std::string_view());
}

// What follows from co-op's state, whether the tab is shown or not: the code to give friends on the clipboard once
// there is one (ShareCode; a guest's answer code too), the message logged, a connected join remembered and the host's
// save loaded.
void Leave(bool to_title = false, bool host_ended = false);   // (below)
void StepLeaveTrip();                  // (below)
void SetEndNote(std::vector<std::string> lines);   // (below)
void SaySaveInChat();                  // (below)
void SayOnPage(const char* otherwise);   // (below)
void SaveFirstStep(std::uint64_t now);   // (below)

void Follow(const HosCoopStatus& st) {
    const bool host = g_doing == "hosting";
    if (st.state == HOS_COOP_HOSTING) {
        // fps-spike-0121: this PC's network cards read once, off the frame, for the Copy LAN / Copy VPN rows
        (void)CoopFiles::KeptLocalCards(NowMs(), true);
    }
    const std::uint64_t session = g_session;
    // (the relay's room or code first, which needs no router: it is asked at once with the built-in relay, and the
    // invite code is only taken alone when the relay has not answered in kRelayWaitMs or said why not)
    static std::uint64_t waited_session = 0, wait_from = 0;
    if (waited_session != session) waited_session = session, wait_from = NowMs();
    // (the Steam code comes first when the Steam link has one: while it is still asking Steam, the copy waits for it
    // as for the relay, at most kRelayWaitMs; design-steam-relay-0144)
    const bool relay_in = st.relay_room[0] != 0 || st.relay_code[0] != 0 || st.steam_code[0] != 0;
    const bool relay_out = st.problem == HOS_COOP_PROBLEM_RELAY_FAILED || NowMs() - wait_from > kRelayWaitMs;
    const bool steam_asking = st.steam_state == HOS_COOP_STEAM_STARTING && NowMs() - wait_from <= kRelayWaitMs;
    const std::string share = ShareCode(st, true);
    if (host && !share.empty() && (relay_in || relay_out) && !steam_asking && !g_copied && !g_copy_tried) {
        // One copy at a time (it ends on a later Tick, and a busy clipboard's tries take ~0.5 s: queued each 250 ms
        // round they piled up and later wrote over what the player copied since). Linux: one try per code; Windows
        // tries again on the next round when it failed (a busy clipboard frees up).
        g_copy_tried = true;
        CopyThen(share, [session, relay_in](bool ok) {
            if (session != g_session) {
                return;
            }
            g_copied = ok;
#ifdef _WIN32
            g_copy_tried = ok;
#else
            if (!ok) {
                g_menu.SetNote({kCopyFailedWhy});   // (once: one try per code on Linux)
            }
#endif
            LOG_INFO(Core, "coop: multiplayer tab: host: the {} is on the clipboard{}{}{}",
                     relay_in ? "relay's room or join code" : "invite code", CopyResult(ok),
                     *g_copy_way != 0 ? ", through " : "", g_copy_way);
        });
    }
    if (!host && st.state == HOS_COOP_WAIT_HOST && st.answer[0] != 0 && !g_answer_copied && !g_answer_copy_tried) {
        g_answer_copy_tried = true;   // (one copy at a time, as the invite code's above)
        CopyThen(st.answer, [session](bool ok) {
            if (session == g_session) {
                g_answer_copied = ok;
#ifdef _WIN32
                g_answer_copy_tried = ok;
#else
                if (!ok) {
                    g_menu.SetNote({kCopyFailedWhy});
                }
#endif
                LOG_INFO(Core, "coop: multiplayer tab: join: the answer code is on the clipboard{}{}{}",
                         CopyResult(ok), *g_copy_way != 0 ? ", through " : "", g_copy_way);
            }
        });
    }
    if (st.message[0] != 0) {
        static std::string said;
        if (said != st.message) {
            said = st.message;
            LOG_INFO(Core, "coop: multiplayer tab: {}", said);   // (the English detail, for the log)
        }
    }
    // A bare name tried as a PC: no game answered there in time, so it is the room of that name on the relay.
    if (!g_room_fallback.empty()) {
        if (g_doing != "joined" || Lobby().connected ||
            !CoopAutoRejoin::MayJoinByItself(g_refusals_at_own_join, Lobby().refusals)) {
            g_room_fallback.clear();   // (a game answered: it took this one in, or turned it away)
        } else if (NowMs() - g_room_fallback_ms >= kPcTryMs) {
            const std::string line = std::exchange(g_room_fallback, std::string());
            const auto bare = CoopTitleMenu::BareJoinName(line.substr(0, line.find('@')));
            LOG_INFO(Core, "coop: multiplayer tab: join: no game answered at that PC: as a room on the relay");
            CoopHookshot::HostMenu().LeaveSoon();
            Fresh();
            g_doing.clear();
            g_menu.SetNote({"No game answered at a PC called " + bare.value_or("that") + ": trying the room " +
                            bare.value_or("") + " on your relay."});
            g_auto_join = g_join_planned;   // (the same join, its other address: the planner's stays the planner's)
            g_save_done = g_join_save_done;   // (... and saved for already, if there was a file to save)
            Join(line, g_join_keeps, g_join_asker);
            g_save_done = false;
            g_auto_join = false;
            return;
        }
    }
    // Once the session took this game in: the host's name is known then (PlayerList).
    if (g_doing == "joined" && st.state == HOS_COOP_CONNECTED && !g_join_saved && !g_join_text.empty() &&
        Lobby().connected) {
        Joined();
    } else if (g_doing == "joined" && st.state == HOS_COOP_CONNECTED && g_join_saved) {
        // (the player list came after the join: the name is written then, once)
        if (const auto host = JoinedHost()) {
            WriteText(CoopIni(), CoopTitleMenu::IniSet(ReadText(CoopIni()), "last_host", *host, true));
        }
    }
    KeepStartStep();
    StepAfterJoin(st.state == HOS_COOP_CONNECTED && Lobby().connected);
    DropJoinTrip(g_doing == "joined", "the join's session is over");
    StepLeaveTrip();
    const std::uint64_t now = NowMs();
    SaveFirstStep(now);
    // Games on this network (coop_lan.h): a hosting game says it is there (its name, port, players, room; never the
    // join password), every CoopLan::kEveryMs.
    // A game the launcher started on a server of this very PC (Nucleus Co-op's host PC, Host.bat: coop.ini's server
    // 127.0.0.1) says so too, once it is the session's host: without it Nucleus's "Join a game on this network" on
    // another PC found nothing (a tester's two PCs, 2026-11-20). Its port is the start settings'.
    std::uint16_t launcher_port = 0;
    if (g_coop_on) {
        const CoopLobby::Seen seen = Lobby();
        if (seen.connected && seen.self != 0 && seen.self == seen.host) launcher_port = g_start_local_port;
    }
    // (a public game, in the game or Host.bat's (coop-options.ini public_game): the relay only, no LAN line; Steam
    // friends only: Steam is the one door, so no LAN line either; nor with server_bind, one address only)
    if ((host && st.state == HOS_COOP_HOSTING && !g_hosted_public && !g_hosted_friends_only && !g_hosted_local && g_host_bind.empty()) ||
        (launcher_port != 0 && !g_menu.options().public_game && !g_menu.options().friends_only && g_host_bind.empty())) {
        const CoopTitleMenu::Options& o = g_menu.options();
        CoopLan::Game g;
        g.name = o.name;
        for (const auto& row : Players()) {   // (the name co-op plays this game under, once it is in)
            if (row.self && !row.name.empty()) g.name = row.name;
        }
        g.port = launcher_port != 0 ? launcher_port : o.host_port != 0 ? o.host_port : CoopTitleMenu::kDefaultPort;
        const CoopLobby::Seen seen = Lobby();
        g.players = seen.connected ? static_cast<int>(seen.players.size()) : 1;
        g.max = o.max_players;
        std::string room = st.relay_room;
        if (const auto at = room.find('@'); at != std::string::npos) room.resize(at);
        g.room = room;
        g.protocol = coop::protocol::kProtocolVersion;
        static const std::string id = CoopLan::NewId();   // (one for this game's run: one row however many networks)
        g.id = id;
        g_announce = std::move(g);   // (said after g_mutex: FollowStep)
    }
    // Auto-rejoin (coop_auto_rejoin.h): the last friend's game again, at the start and after a drop.
    if (g_outside != nullptr && g_outside->ini) {   // (coop.ini read at most every 5 s, by Gather)
        g_last_game_ms = now;
        const auto code = CoopTitleMenu::IniGet(*g_outside->ini, "last_invite");
        g_last_game = code && !code->empty();
        g_auto_rejoin_on = g_outside->options->auto_rejoin;
        CoopDifficulty::SetDamageTaken(g_outside->options->damage_taken);
        g_reconnect_on = g_outside->options->reconnect;
    }
    // (once, from what Gather read, with last_invite; cleared at once, as Joined writes: a later start does not join
    // again by itself)
    if (!g_rejoin_once_read && g_outside != nullptr && g_outside->ini) {
        g_rejoin_once_read = true;
        if (const auto once = CoopTitleMenu::IniGet(*g_outside->ini, "rejoin_once"); once && *once == "1") {
            g_rejoin_once = true;
            WriteText(CoopIni(), CoopTitleMenu::IniSet(ReadText(CoopIni()), "rejoin_once", "0", true));
            LOG_INFO(Core, "coop: multiplayer tab: auto-rejoin: this start follows the restart for the host's "
                           "randomizer seed: the last game is joined again once");
        }
    }
    CoopAutoRejoin::Facts f;
    f.enabled = g_auto_rejoin_on;
    f.reconnect = g_reconnect_on;
    f.once = g_rejoin_once;
    f.code = g_last_game;
    f.launcher = g_coop_on;
    f.idle = !Busy();
    f.asked = g_request.Pending();
    f.saving = g_save_first.has_value();
    f.guest_in = g_doing == "joined" && st.state == HOS_COOP_CONNECTED;
    f.player_left = std::exchange(g_player_left, false);
    f.player_acted = std::exchange(g_player_acted, false);
    if (f.player_left || f.player_acted) CoopLobby::LinkLoop()->reset();   // (their own choice: the full tries again)
    if (CoopTitle::Up()) g_way_back.Forget();   // (the file that was played is left)
    // (the same for the joins made again by themselves: the planner's, a taken name's)
    if (st.state == HOS_COOP_CONNECTED && Lobby().connected) g_title_since = g_tries_said_saving = g_tries_said_unsaved = false;
    else if (CoopSave::OnTitle()) g_title_since = true;
    {   // (a refusal counted since the last update: CoopLobby's count only grows, so none is missed)
        static std::uint32_t refusals_seen = 0;
        static std::uint32_t names_taken_seen = 0;
        const auto seen = Lobby();
        f.turned_away = seen.refusals != refusals_seen;
        refusals_seen = seen.refusals;
        // (the relay's "no host has it" or "slow down": the same count kept by the join's thread; the page shows that
        // answer once, as the status' message, and no try by itself asks the relay again with that code)
        static std::uint32_t relay_no_game_seen = 0;
        const std::uint32_t relay_no_game = CoopHookshot::HostMenu().RelayNoGame();
        f.relay_no_game = relay_no_game != relay_no_game_seen;
        relay_no_game_seen = relay_no_game;
        if (f.relay_no_game && g_join_planned) {
            LOG_INFO(Core, "coop: multiplayer tab: auto-rejoin: the relay has no game with that code (or this address "
                           "asked for too many): no more tries by itself until the player's own Host or Join");
        }
        const bool name_taken = seen.names_taken != names_taken_seen;
        names_taken_seen = seen.names_taken;
        if (f.turned_away && seen.link_loop && !seen.connected) {
            // (co-op from the game's start: the line it is kept with as the last game)
            // (the walk to the title was still on: the file played is the player's own, never that game's. Nothing to go
            // back into with it: the next Join is a new one, saved first and walked to the title)
            g_way_back.Looped(CoopOwnFile::TheHold().Waiting() ? std::string()
                              : !g_coop_on ? g_join_text
                                         : g_start_line);
        }
        // A join the host turned away (a wrong join password, a full game, a ban): co-op stops by itself and the Join
        // rows come back with why. Kept on, the title's Join page offered only Leave the game, a tester's "janky".
        // The name in use there (another PC's player of the same name: two Nucleus PCs' "Player1"), after the
        // client's own retries ran out: joined again as "<name> (2)", (3)... Not a game started by the launcher (its
        // server is the launcher's; a new name saved in Settings goes to its client).
        if (name_taken && g_doing == "joined" && !seen.connected && !g_coop_on && g_name_tries < 8 &&
            !g_join_text.empty()) {
            ++g_name_tries;
            g_name_suffix = " (" + std::to_string(g_name_tries + 1) + ")";
            LOG_INFO(Core, "coop: multiplayer tab: the name is in use in that game: joining again with \"{}\" after it "
                           "(this session only)",
                     g_name_suffix);
            const std::string again = g_join_text;
            const bool keeps = g_join_keeps || g_join_saved;   // (it was in: this is the way back after a drop)
            CoopHookshot::HostMenu().LeaveSoon();   // (the refused client stopped; quietly: no "Co-op stopped" note)
            Fresh();
            g_doing.clear();
            g_name_retry = true;
            g_auto_join = true;   // (not the player's own join: auto-rejoin's plans stay)
            g_save_done = g_join_save_done && !g_join_saved;   // (never in: saved for a moment ago)
            const bool joined = Join(again, keeps, g_join_asker);
            g_save_done = false;
            g_auto_join = false;
            if (joined && !g_save_first) {
                g_menu.SetNote({"Your name is in use in that game: joined with" + g_name_suffix + " after it."});
            }
            g_name_retry = false;
        } else if (f.turned_away && g_doing == "joined" && !seen.connected && !g_coop_on && seen.link_loop) {
            // fix-reconnect-loop-breaker-0152: welcomed and dropped over and over: the client stopped (its line is in
            // the chat). The game being played goes on, as after any drop; no tries (turned_away), Join again is there.
            LOG_INFO(Core, "coop: multiplayer tab: the link kept dropping: co-op stopped, the Join rows again");
            const std::string says = seen.refused + ". Co-op stopped: choose Join again to retry.";
            Leave();
            SetEndNote({says});
            if (!g_native || !CoopTitle::Up()) SayOnPage(says.c_str());
        } else if (f.turned_away && g_doing == "joined" && !seen.connected && !g_coop_on && seen.host_ended) {
            // (defaults-0130: the host's own stop is no refusal: said plainly, and auto-rejoin makes no tries)
            LOG_INFO(Core, "coop: multiplayer tab: the host ended the session: co-op stopped, no rejoin tries");
            Leave(false, true);
            SetEndNote({CoopPauseTab::kHostEndedSays});
            if (!g_native || !CoopTitle::Up()) SayOnPage(CoopPauseTab::kHostEndedSays);
        } else if (f.turned_away && g_doing == "joined" && !seen.connected && !g_coop_on) {
            const std::string why = CoopTitleMenu::RefusedLine(seen.refused);
            LOG_INFO(Core, "coop: multiplayer tab: the join was turned away ({}): co-op stopped, the Join rows again",
                     CoopTitleMenu::ShortReason(seen.refused));
            Leave();
            SetEndNote({CoopTitleMenu::TurnedAwayLine(seen.refused),
                        !seen.refused_next.empty() ? seen.refused_next
                        : seen.banned ? std::string("You cannot join that game again.")
                        : seen.mods_differ ? std::string("Match the host's mods (Mods tab), then Join again.")
                                           : std::string("Check the room and the join password, then Join again.")});
            // (the pause page's Session view says it only for a join made there: one made on the title said it on the
            // title's Join page, and the page opened later in the game on that old line)
            if (!g_native || !CoopTitle::Up()) SayOnPage(why.c_str());
        }
    }
    if (const std::optional<bool> mark = g_rejoin_mark.Tick(g_rejoin_due.load() || g_rejoin_due_mods.load(), f)) {
        WriteText(CoopIni(), CoopTitleMenu::IniSet(ReadText(CoopIni()), "rejoin_once", *mark ? "1" : "0", true));
        LOG_INFO(Core, "coop: multiplayer tab: auto-rejoin: {}",
                 *mark ? "the randomizer asked for a restart for the host's seed: the next start joins this game again "
                         "once"
                       : "no restart for the host's seed any more (or the player's own choice): the next start does "
                         "not join by itself");
    }
    if (g_rejoin.Tick(f, now)) {
        const std::string code = CoopTitleMenu::LastInvite(ReadText(CoopIni()), g_start_line);
        LOG_INFO(Core, "coop: multiplayer tab: auto-rejoin: the last game again ({})", g_rejoin.Why());
        if (!code.empty()) {
            ShowFiles(ReadOptions());   // (the files' settings: the name, the relay; not the menu's defaults)
            g_auto_join = true;
            // (refused or failed: the next try, if any, comes on its own. A drop's try keeps the game being played,
            // unless that is the player's own file: saved first then, as for their own Join; the start's join is a
            // first one: the host's save)
            Join(code, g_rejoin.Retrying(), "auto-rejoin, " + g_rejoin.Why());
            g_auto_join = false;
        }
    } else if (g_rejoin.TakeGaveUp()) {
        LOG_INFO(Core, "coop: multiplayer tab: auto-rejoin: {}", g_rejoin.Why());
        DropJoinTrip(false, "the join's session is over: no more tries");
        SetEndNote({CoopPauseTab::kGaveUpSays});
        if (!g_native || !CoopTitle::Up()) SayOnPage(CoopPauseTab::kGaveUpSays);
        CoopHook::LocalNotice(CoopPauseTab::kGaveUpSays);
        SaySaveInChat();
    }
}

// Host and Join through the module's own host (native-host-b, hos_coop_host.h): the co-op server or the
// invite code's join helper on the module's "coop host" thread, and this game's client connected to it.
bool Busy() {
    const HosCoopStatus st = Status();
    return g_coop_on || (st.state != HOS_COOP_IDLE && st.state != HOS_COOP_FAILED);
}

void Save(bool restarting = false);   // (restarting: Host ends this session next)

// The room name the hosted game's made join password is kept with (CoopTitleMenu::PasswordRoom); "" none.
std::string g_password_room;

// `password` kept with that room name in coop-options.ini, so the next Host on it uses it again. Never logged.
void KeepJoinPassword(std::string_view password) {
    if (g_password_room.empty()) return;
    const Part part("password file");
    const std::string before = CoopTitle::ReadKitOptions();
    const std::string after = CoopTitleMenu::KeepPassword(before, g_password_room, password);
    if (after == before) return;
    std::string failed;
    const bool ok = CoopTitle::WriteKitOptions(after, &failed);
    LOG_INFO(Core, "coop: multiplayer tab: host: the join password {} the room name{}",
             ok ? "is kept with" : "is for this session only, not kept with",
             ok ? std::string() : " (the file could not be written: " + failed + ")");
}

// The host's new join password ("": a random one), handed to the host and kept as the made one was. g_mutex.
// False: `why` says it in plain words (never the password).
bool TakeJoinPassword(std::string_view typed, std::string* why) {
    std::string password(CoopTitleMenu::Trim(typed));
    if (password.empty()) password = coop::server::nat::make_password();
    if (CoopHookshot::HostMenu().SetPassword(password.c_str(), why) == 0) return false;
    KeepJoinPassword(password);
    return true;
}

// False when it did not start: refused (co-op is on already; the menu's note says so) or the host could not start
// (the session's lines say why). `o`: the menu's options (the Host row), or the autotest's (TestHost: no router port,
// no invite).
bool Host(const CoopTitleMenu::Options& o, bool test, bool local = false) {
    Fresh();
    // (server_allow and server_bind as the file has them at this press; not readable: who may join is not known, so
    // nothing is hosted. Local co-op and the test host are this PC's alone: they need neither)
    const std::optional<std::string> host_options = CoopTitle::ReadHostOptions();
    if (!host_options && !test) {
        LOG_WARNING(Core, "coop: multiplayer tab: host: coop-options.ini is there but could not be read: not hosting");
        g_menu.SetNote({"coop-options.ini could not be read: close the program that has it open, then Host again."});
        return false;
    }
    DropJoinWait();   // (a join still waiting for its name lookup: dropped)
    g_save_first.reset();   // (... or for its save)
    g_unsaved.reset();
    g_player_acted = true;
    g_way_back.Forget();
    CoopOwnFile::TheHold().Hosting();
    g_refusals_at_own_join = Lobby().refusals;
    if (!LauncherLive()) {
        const Part part("launcher's session");
        EndLauncher("the player hosts while it is not in a game");
    }
    if (g_doing == "hosting" && !g_coop_on) {
        Save(true);
        CoopHookshot::HostMenu().LeaveSoon();
        g_doing.clear();
    } else if (Busy()) {
        g_menu.SetNote({"Co-op is on already in this game: stop it first, or start the game again."});
        return false;
    }
    CoopHookshot::HostMenu().LeaveSoon();   // (a failed start: clear it)
    CoopTitle::StopSaveWait();   // (the player's own Host: nothing of the last host's save is said any more)
    CoopFiles::SetCoopEnvironment(o);
    CoopGoldMode::SetChoice(o.gold_own ? CoopGoldMode::Mode::own : CoopGoldMode::Mode::shared);   // (row 63)
    CoopRaceMode::SetChoice(o.race);
    CoopSwitchStandMode::SetChoice(o.floor_switches);
    CoopPickupShare::SetChoice(o.pickups_shared);
    CoopPauseWorldMode::SetChoice(o.pause_world);
    CoopHvMode::SetChoice(o.hv);
    HosCoopHostOptions h{};
    h.size = sizeof h;
    h.name = o.name.c_str();
    h.port = o.host_port;
    h.upnp = o.HostAsksRouter(test) ? 1 : 0;   // the router forward (nothing to set up; upnp = no: not asked)
    h.invite = test ? 0 : 1;
    h.pvp = o.pvp ? 1 : 0;
    h.party_wait = o.party_wait ? 1 : 0;
    h.enhance = o.enhance ? 1 : 0;
    // The lobby's difficulty, picked on the Host page (or Host settings) as it is made: the server starts with it, and
    // the game lists show it (CoopDifficulty::NextLobby: Normal, scaled, when none was picked).
    const CoopDifficulty::Choice lobby = CoopDifficulty::NextLobby();
    const bool plain = lobby.auto_scale && lobby.preset == CoopDifficulty::Preset::normal;
    h.difficulty = plain ? 0 : static_cast<std::uint8_t>(static_cast<int>(lobby.preset) + 1);
    h.difficulty_no_scale = lobby.auto_scale ? 0 : 1;
    h.difficulty_life = lobby.custom.hp_pct;
    h.difficulty_damage = lobby.custom.damage_pct;
    h.difficulty_enemies = lobby.custom.count_pct;
    h.difficulty_boss_life = lobby.custom.boss_hp_pct;
    h.difficulty_boss_damage = lobby.custom.boss_damage_pct;
    // (a public game: its own Approve joins, on unless turned off, as its password is public; open_joins says off)
    h.approve_joins = (o.public_game ? o.public_approve_joins : o.approve_joins) ? 1 : 0;
    h.open_joins = o.public_game && !o.public_approve_joins ? 1 : 0;
    h.same_network_open = o.same_network_open ? 1 : 0;   // (on, the default: this network's players need no password)
    // (`access` lives until HostStart has copied the two)
    const CoopTitleMenu::Options access = CoopTitleMenu::WithAccessNow(o, host_options.value_or(std::string()));
    h.server_allow = access.server_allow.c_str();
    h.server_bind = access.server_bind.c_str();
    g_host_bind = access.server_bind;
    h.new_players_open = o.ask_new_players ? 0 : 1;   // (design-perma-ban-0144 Phase 2: on unless turned off)
    h.max_players = static_cast<std::uint8_t>(o.max_players);
    // coop-options.ini's relay lines, as Host.bat uses them (issue 261: a room name friends type in Join a game).
    h.relay_via = o.relay.empty() ? nullptr : o.relay.c_str();
    h.relay_key = o.relay_key.empty() ? nullptr : o.relay_key.c_str();
    h.relay_room = o.relay_room.empty() ? nullptr : o.relay_room.c_str();
    // (the room on the relay's public list only when they turned it on, list_room: shown as list_name, or as the
    // room name without one; never the player's name unless they typed it there)
    const std::string& shown = o.list_name.empty() ? o.relay_room : o.list_name;
    h.relay_list = o.list_room && !o.relay_room.empty() ? shown.c_str() : nullptr;
    // A public game (the Host page's Game row): anyone joins with no password, relay only, always listed.
    h.public_game = o.public_game ? 1u : 0u;
    // The host's kept bans (by player key), beside coop.ini: a player banned once stays out of every game hosted here.
    const std::string bans_file = CoopFiles::Utf8Path(CoopFiles::PlayerDir() / "coop-bans.txt");
    h.bans_file = bans_file.c_str();
    if (o.public_game) h.relay_list = shown.c_str();
    // Steam friends only (design-lobby-sections-0144 phase 2; only with the Steam link): the host menu shuts the other
    // doors itself (127.0.0.1, no invite, relay or UPnP) and wins over public_game.
    const bool friends_only = o.friends_only && !CoopSteamLink::HelperFile().empty();
    h.friends_only = friends_only ? 1u : 0u;
    // The join password: the host's own, else the one made before for this room name (a friend's Join again still works),
    // else a new one, kept below.
    g_password_room = CoopTitleMenu::PasswordRoom(o, friends_only);
    const std::string password =
        !o.password.empty() ? o.password : CoopTitleMenu::KeptPassword(CoopTitle::ReadKitOptions(), g_password_room);
    h.password = password.empty() ? nullptr : password.c_str();
    g_hosted_public = o.public_game && !friends_only;
    g_hosted_friends_only = friends_only;
    g_hosted_local = local;
    g_doing = "hosting";
    g_menu.SetEnded({});   // (the next game: how the last one ended is old)
    ++g_session;
    g_copied = false;
    g_copy_tried = false;
    g_lan_lines.clear();
    g_answer_note.clear();
    const int started = [&h] {
        const Part part("host start");
        return CoopHookshot::HostMenu().HostStart(&h);
    }();
    if (!started) {
        RefreshSession(true);
        return false;
    }
    LOG_INFO(Core, "coop: multiplayer tab: host: started (up to {} players, port {})", o.max_players, o.host_port);
    if (password.empty()) {   // (HostStart made one: in the status at once)
        const HosCoopStatus st = Status();
        KeepJoinPassword(std::string_view(st.password, strnlen(st.password, sizeof st.password)));
    }
    RefreshSession(true);
    return true;
}

bool Host() {
    return Host(g_menu.options(), false);
}

// False when it did not start: refused (co-op on already, the code not readable; the menu's note says why) or the
// join could not start (the session's lines say why).
// A name looked up for a Join (rows 1046, 980, 833): a bare name tried as a PC first ("mypc", "forest-gang"), or a
// host's address by its name ("mypc:27511", "friend.example.net"). The OS lookup blocks: a one-word name no PC has
// is answered only when the home network's name lookups time out (~2.7 s on Windows), and done here, under g_mutex on
// the game's thread, it froze the whole game ("the menu's lock held 2730 ms in MenuStep"). It runs on its own thread
// (the clipboard's job runner, coop_clipboard_jobs.h, a second one so it never waits behind a copy) and the Join goes
// on with the answer on a later Tick (JoinLooked, under g_mutex). Leave, Host or another Join drops it: its answer
// never joins late. CoopHostMenu::Menu::Join is then given the address looked up (no lookup of its own).
CoopClipboard::Jobs& LookupJobs() {
    static CoopClipboard::Jobs jobs;
    return jobs;
}

struct JoinWait {
    std::uint64_t ticket = 0;
    std::string name;   // (what is looked up)
    std::string text;   // (the line the Join goes on with)
    bool keeps = false, auto_join = false, name_retry = false, says = false, save_done = false;
    std::string asker;
};
std::optional<JoinWait> g_join_wait;   // the Join waiting for its lookup (one at most)
// The answers the Join being carried on has (a bare name's, then its address's when they differ): name, "ip:port"
// (nothing: no PC by that name).
std::vector<std::pair<std::string, std::optional<std::string>>> g_looked_up;
bool g_resuming = false;    // (the Join called now goes on with g_looked_up: JoinLooked)
bool g_join_says = false;   // (the Join called now is a title or - menu row's: a refusal is said there, JoinOrSay)

void DropJoinWait() {
    if (g_join_wait) {
        LookupJobs().Forget(g_join_wait->ticket);
        g_join_wait.reset();
    }
    g_looked_up.clear();
}

// `name`'s answer when the Join going on has it; nullptr: not looked up yet.
const std::optional<std::string>* LookedUp(const std::string& name) {
    for (const auto& [n, where] : g_looked_up) {
        if (n == name) return &where;
    }
    return nullptr;
}

// Looks `name` up off the game's threads and returns at once (true: the Join is under way); JoinLooked goes on.
bool LookUpThenJoin(const std::string& name, const std::string& text, bool keeps_game, const std::string& asker) {
    if (g_join_wait) LookupJobs().Forget(g_join_wait->ticket);
    JoinWait w;
    w.name = name;
    w.text = text;
    w.keeps = keeps_game;
    w.asker = asker;
    w.auto_join = g_auto_join;
    w.name_retry = g_name_retry;
    w.says = g_join_says;
    w.save_done = g_save_done;
    w.ticket = LookupJobs().Add([name] {
        CoopClipboard::Done d;
        if (enet_initialize() != 0) {   // (no network: joined as typed, the join itself says so)
            d.ok = true;
            d.text = name;
            return d;
        }
        if (const auto a = coop::server::nat::resolve(name, CoopTitleMenu::kDefaultPort)) {
            d.ok = true;
            d.text = coop::server::nat::show(*a);
        }
        enet_deinitialize();
        return d;
    });
    g_join_wait = std::move(w);
    LOG_INFO(Core, "coop: multiplayer tab: join: the name is looked up first (off the game's threads)");
    return true;
}

// ---- a Join with the player's own file loaded: their game is saved first (design-join-in-game-save-first-0153) ----

// The save did not come: nothing joined, the game goes on; the note, the chat, and the Join page's "Join without saving".
// A drop's next try, if any, asks the save again.
void NotSaved(SaveFirst p, CoopSaveFirst::Wait::What what) {
    using What = CoopSaveFirst::Wait::What;
    const bool formed = CoopEnemyFormsGame::OurFormStarted() || CoopEnemyFormsGame::OurFormOn();
    // (a boss room refuses as long as its fight lasts, a talk only for its own time, and the gate does not tell them
    // apart: never "stand still", nor that no save can come here; the next Join asks, JoinAfterRefusal)
    const char* says = "Your game could not save, so you have not joined. Choose Join again: it asks to join without saving.";
    const char* why = what == What::refused_held ? "the gate took the ask and no save came" : "no save in time";
    if (what == What::refused_off) {
        says = "The game's autosave is off, so your game was not saved. Save in System, then Join again.";
        why = "the game's autosave is off";
    } else if (what == What::refused_menu) {
        says = "The menu stayed open, so your game could not save. Join again and close the menu.";
        why = "the pause menu stayed up";
    } else if (formed) {
        says = "Your game could not save. Leave your enemy form, then Join again.";
    }
    LOG_INFO(Core, "coop: multiplayer tab: join: not saved first ({}{}): not joined", why, formed ? ", in an enemy form" : "");
    g_unsaved = Unsaved{std::move(p.text), std::move(p.asker), CoopSaveFirst::RefusedBy(what, formed),
                        std::move(p.folder), std::move(p.before), NowMs()};
    RefreshSession(true);
    g_menu.SetNote({says});
    if (p.auto_join && std::exchange(g_tries_said_unsaved, true)) return;
    SayOnPage(says);
    CoopHook::LocalNotice(says);
}

// The player's own Join that would save first, after one whose save was refused (`last`): asked on the question page
// where the game does not save, instead of the same refusal at every Join. NextJoin::ask: the page is up.
CoopSaveFirst::NextJoin JoinAfterRefusal(Unsaved last, const std::string& text, const std::string& asker) {
    using CoopSaveFirst::NextJoin;
    using CoopSaveFirst::Refused;
    if (last.folder != CoopSave::FolderNow()) return NextJoin::save;   // (another file's)
    const auto clock = std::filesystem::file_time_type::clock::now();
    std::optional<std::uint64_t> new_save;
    if (const auto slot = CoopSaveFirst::NewSlot(last.folder, last.before)) {
        // (dated ahead of the clock: there is one, but not known to be a fresh one)
        new_save = CoopSaveFirst::AgeMs(slot->second, clock).value_or(CoopSaveFirst::kHandSaveMs + 1);
    }
    const NextJoin next = CoopSaveFirst::AfterRefusal(last.why, g_auto_join, new_save, NowMs() - last.at_ms);
    if (next == NextJoin::saved) {
        LOG_INFO(Core, "coop: multiplayer tab: join: the player saved by hand a moment ago: joined with that save");
    }
    if (next != NextJoin::ask) return next;
    const std::string age = CoopSaveFirst::LastSaveWords(CoopSaveFirst::LastSaveOf(CoopSaveFirst::SlotsOf(last.folder), clock));
    const char* why = last.why == Refused::off ? "The game's autosave is off." : "Your game could not save a moment ago.";
    LOG_INFO(Core, "coop: multiplayer tab: join: its save was refused before: the player is asked (Join without saving?) {} {}",
             why, age);
    last.text = text;
    last.asker = asker;
    g_unsaved = std::move(last);
    RefreshSession(true);
    g_menu.SetNote({});
    g_menu.AskUnsaved(why, age);
    return next;
}

// Parks the join and asks our game's autosave. SaveFirstStep goes on.
void ParkJoin(const std::string& text, bool keeps_game, const std::string& asker) {
    g_request_outcome.Forget();   // (what comes of this join is said in the chat already: NotSaved, SaveFirstStep)
    SaveFirst p;
    p.text = text;
    p.asker = asker;
    p.says = g_join_says;
    p.keeps = keeps_game;
    p.auto_join = g_auto_join;
    p.name_retry = std::exchange(g_name_retry, false);
    p.quiet = g_auto_join && std::exchange(g_tries_said_saving, true);
    p.folder = CoopSave::FolderNow();
    p.before = CoopSaveFirst::SlotsOf(p.folder);
    if (!CoopSave::AskOwnAutoSave()) return NotSaved(std::move(p), CoopSaveFirst::Wait::What::refused_none);
    p.wait.Start(NowMs(), CoopPauseTab::GameMenuUp());
    const bool quiet = p.quiet;
    g_save_first = std::move(p);
    LOG_INFO(Core, "coop: multiplayer tab: join: the player's own file is loaded: it is saved first (our autosave asked)");
    constexpr const char* kSaving = "Saving your game, then joining. Close the menu.";
    RefreshSession(true);
    g_menu.SetNote({kSaving});
    if (!quiet) CoopHook::LocalNotice(kSaving);
}

void SaveFirstStep(std::uint64_t now) {
    if (g_unsaved && CoopSave::OnTitle()) g_unsaved.reset();   // (that file is left)
    if (!g_save_first) return;
    using Wait = CoopSaveFirst::Wait;
    SaveFirst& p = *g_save_first;
    const CoopSave::OwnAutoSave gate = CoopSave::OwnAutoSaveWait();
    const Wait::Result r = p.wait.Step({now, CoopPauseTab::GameMenuUp(), CoopSave::OnTitle(), gate.gate, gate.left_us},
                                       [&p] { return CoopSaveFirst::NewSlot(p.folder, p.before); });
    if (p.quiet) {
        // (said at an earlier try)
    } else if (r.line == Wait::Line::close_menu) {
        CoopHook::LocalNotice("Close the menu: your game saves first, then you join.");
    } else if (r.line == Wait::Line::cooling) {
        CoopHook::LocalNotice("Your game saved a moment ago: you join in " +
                              (r.secs ? "about " + std::to_string(*r.secs) + " s" : std::string("a moment")) +
                              ", keep the menu closed.");
    }
    if (r.ask != Wait::Ask::none) CoopSave::AskOwnAutoSave();
    if (r.what == Wait::What::wait) return;
    const SaveFirst done = std::move(*g_save_first);
    g_save_first.reset();
    if (r.what != Wait::What::saved && r.what != Wait::What::on_title) return NotSaved(done, r.what);
    LOG_INFO(Core, "coop: multiplayer tab: join: {}",
             r.what == Wait::What::saved ? "saved first: " + r.slot : std::string("the player went to the title: joined there"));
    g_save_done = true;
    g_join_says = done.says;
    g_auto_join = done.auto_join;
    g_name_retry = done.name_retry;
    const bool started = Join(done.text, done.keeps, done.asker);
    g_name_retry = false;
    g_auto_join = false;
    g_join_says = false;
    g_save_done = false;
    if (started || done.auto_join) return;   // (a drop's next try, if any, comes on its own)
    // (the menu is shut by now: what the press would have said on the page is said in the chat too)
    SayOnPage("Co-op did not start.");
    std::string why;
    for (const std::string& line : g_menu.NoteLines()) why += (why.empty() || line.empty() ? "" : " ") + line;
    CoopHook::LocalNotice(why.empty() ? std::string("Co-op did not start.") : why);
}

bool Join(const std::string& text_in, bool keeps_game, const std::string& asker) {
    Fresh();
    g_save_first.reset();   // (a new Join replaces one that waits for its save)
    std::optional<Unsaved> refused = std::exchange(g_unsaved, std::nullopt);
    if (!g_resuming) DropJoinWait();   // (a new Join: an earlier one's lookup never joins)
    const std::uint32_t refusals = Lobby().refusals;
    if (!g_auto_join) {
        g_player_acted = true;
        g_refusals_at_own_join = refusals;
        g_tries_said_saving = g_tries_said_unsaved = false;
    } else if (!CoopAutoRejoin::MayJoinByItself(g_refusals_at_own_join, refusals)) {
        LOG_INFO(Core, "coop: multiplayer tab: join: not made ({}): that game turned this one away, and joining again "
                       "does not change it", asker);
        return false;
    }
    // (the player's own Join; auto-rejoin never ends co-op that came with the game's start: it may be connecting)
    if (!g_auto_join && !LauncherLive()) EndLauncher("the player joins while it is not in a game");
    if (Busy()) {
        g_menu.SetNote({"Co-op is on already in this game: stop it first, or start the game again."});
        return false;
    }
    if (!g_auto_join) CoopTitle::StopSaveWait();   // (the player's own Join: the last host's line goes)
    // steam-opt-in-0151: a Steam code while Use Steam is not on: asked first (the player's own join only). The code is
    // the line's first word: the host's copied line and a Friends row are "S-<code> <password>" (review of
    // fix-steam-code-tab-join-0151: those got HostMenu's "turn on Use Steam" refusal, not the question); Yes joins
    // the whole line, its password with it.
    if (const std::string line(CoopTitleMenu::Trim(text_in));
        !g_auto_join && CoopSteamLink::IsSteamCode(line.substr(0, line.find_first_of(" \t"))) &&
        !CoopSteamLink::SteamAllowed() && g_menu.AskSteam(line)) {
        LOG_INFO(Core, "coop: steam: a Steam code join asks Use Steam first");
        return false;
    }
    // (the join's walk to the title is on already, dropped on the way and tried again: saved before it, and the game's
    // menu is up for it)
    const bool walking = g_title_ask_ours && CoopPauseTab::GoingToTitle();
    if (CoopAutoRejoin::BeforeJoined(KeepsGameNow(keeps_game, text_in), CoopSave::OnTitle(), OwnSaveFolder(),
                                     g_save_done || walking) == CoopAutoRejoin::BeforeJoin::save_first) {
        using CoopSaveFirst::NextJoin;
        const NextJoin next = refused ? JoinAfterRefusal(std::move(*refused), text_in, asker) : NextJoin::save;
        if (next == NextJoin::ask) return true;   // (taken: the question page's Yes joins)
        if (next == NextJoin::save) {
            ParkJoin(text_in, keeps_game, asker);
            return true;   // (taken: SaveFirstStep joins, or says why not)
        }
        g_save_done = true;   // (NextJoin::saved)
        const bool started = Join(text_in, keeps_game, asker);
        g_save_done = false;
        return started;
    }
    namespace nat = coop::server::nat;
    // A bare name ("mypc", "forest-gang"): a PC on the home network first, then a room on the relay.
    std::string text = text_in;
    if (ThisLocalSeat() && !g_auto_join) {
        // A local co-op seat joins player 1's game on this PC: it hosts on 127.0.0.1 only (OOT_COOP_LOCAL_HOST), so
        // game 1's code or address, pasted here, never reached it ("Your friend could not be reached", 0.14.0-rc1).
        if (const auto seat = CoopTitleMenu::LocalSeatJoinLine(ReadText(CoopIni()))) {
            const bool typed = !CoopTitleMenu::Trim(text).empty() && CoopTitleMenu::Trim(text) != *seat;
            LOG_INFO(Core, "coop: multiplayer tab: join: a local co-op seat: player 1's game on this PC ({}){}",
                     seat->substr(0, seat->find(' ')), typed ? " (what was typed is not used: game 1 takes only this PC's games)" : "");
            text = *seat;
        } else {
            LOG_INFO(Core, "coop: multiplayer tab: join: a local co-op seat with no server line in {}: the typed text is joined",
                     CoopFiles::Utf8Path(CoopIni()));
        }
    }
    std::string fallback;   // (a bare name joined as a PC: its room, should no game answer there)
    const auto bare = CoopTitleMenu::BareJoinName(text);
    const std::string relay(CoopTitleMenu::Trim(g_menu.options().relay));
    const std::optional<std::string>* pc = nullptr;   // (a bare name: whether a PC here has it)
    if (bare && !nat::looks_like_code(text) && (pc = LookedUp(*bare)) == nullptr) {
        return LookUpThenJoin(*bare, text, keeps_game, asker);
    }
    if (pc != nullptr && pc->has_value()) {
        if (!relay.empty()) fallback = CoopTitleMenu::RoomJoinLine(text, relay);
    } else if (pc != nullptr) {
        if (relay.empty()) {
            g_menu.SetNote({"No PC called " + *bare + " was found. To join a room by its name, set a relay first: "
                            "Co-op Settings, Relay. Or type the host's IP address."});
            LOG_INFO(Core, "coop: multiplayer tab: join: a bare name is no PC here and no relay is set");
            return false;
        }
        text = CoopTitleMenu::RoomJoinLine(text, relay);
        LOG_INFO(Core, "coop: multiplayer tab: join: a bare name is no PC here: as a room on the relay");
    }
    CoopTitleMenu::CodeResult code;
    code.looks_like_code = nat::looks_like_code(text);
    if (code.looks_like_code) {
        const auto r = nat::read_invite(text);
        if (r.error == nat::CodeError::kOk) {
            code.invite = CoopTitleMenu::JoinInvite{nat::show(r.invite.host), r.invite.password};
        } else {
            code.error = nat::explain_invite(r.error);
        }
    }
    const auto target = CoopTitleMenu::ReadJoin(text, code);
    if (const auto* err = std::get_if<std::string>(&target)) {
        g_menu.SetNote({*err});
        return false;
    }
    const bool invite = std::holds_alternative<CoopTitleMenu::JoinInvite>(target);
    const std::string typed_where = invite ? text : std::get<CoopTitleMenu::JoinAddress>(target).server;
    std::string where = typed_where;
    bool not_found = false;   // (an address by a name this PC does not find: refused as Menu::Join's own lookup did)
    if (!invite && CoopTitleMenu::NeedsNameLookup(where)) {
        const std::optional<std::string>* found = LookedUp(where);
        if (found == nullptr) {
            return LookUpThenJoin(where, text, keeps_game, asker);
        }
        if (found->has_value()) {
            where = **found;
        } else {
            not_found = true;
        }
    }
    CoopHookshot::HostMenu().LeaveSoon();
    const CoopTitleMenu::Options o = g_menu.options();
    CoopFiles::SetCoopEnvironment(o);
    // Only what the player gave (the invite code, or the password after the address): never this game's own
    // server_password, which is its host secret and not the other server's.
    const std::string password = invite ? std::string() : std::get<CoopTitleMenu::JoinAddress>(target).password;
    if (!std::exchange(g_name_retry, false)) g_name_suffix.clear(), g_name_tries = 0;   // (a join of the player's own)
    std::string name = o.name;
    if (!g_name_suffix.empty()) {   // (at most 16 bytes in all: the name cut before a UTF-8 letter's start)
        std::size_t n = (std::min)(name.size(), std::size_t{16} > g_name_suffix.size() ? 16 - g_name_suffix.size() : 0);
        while (n > 0 && n < name.size() && (static_cast<unsigned char>(name[n]) & 0xc0) == 0x80) --n;
        name = std::string(CoopTitleMenu::Trim(name.substr(0, n))) + g_name_suffix;
    }
    HosCoopJoinOptions j{};
    j.size = sizeof j;
    j.name = name.c_str();
    j.target = where.c_str();
    j.password = password.empty() ? nullptr : password.c_str();
    g_doing = "joined";
    g_menu.SetEnded({});   // (as Host)
    g_join_text = text;
    g_join_planned = g_auto_join;
    g_join_asker = asker;
    g_join_save_done = g_save_done;
    g_join_keeps = KeepsGameNow(keeps_game, text);
    if (g_join_keeps && !keeps_game) {
        LOG_INFO(Core, "coop: multiplayer tab: join: the game whose link kept dropping: the game being played goes on");
    } else if (keeps_game && !g_join_keeps) {
        LOG_INFO(Core, "coop: multiplayer tab: join: made again, and the file being played is the player's own: as a "
                       "new join (the host's save is loaded from the title)");
    }
    if (!g_join_keeps) CoopOwnFile::TheHold().NewJoin();   // (a file played now is not the session's: until the title)
    g_room_fallback = fallback;
    g_room_fallback_ms = NowMs();
    g_join_saved = false;
    g_after_join.Cancel();
    g_join_epoch = CoopRaceMode::Epoch();
    ++g_session;
    g_answer_copied = false;
    g_answer_copy_tried = false;
    const int started = [&] {
        const Part part("join start");
        return not_found ? CoopHookshot::HostMenu().Refuse(
                               "'" + typed_where + "' is neither an invite code nor an address this PC can find",
                               HOS_COOP_PROBLEM_NO_TARGET)
                         : CoopHookshot::HostMenu().Join(&j, asker);
    }();
    if (!started) {
        RefreshSession(true);
        return false;
    }
    LOG_INFO(Core, "coop: multiplayer tab: join: {}",
             invite ? std::string("an invite code")
                    : "the address " + where + (where != typed_where ? std::string(" (a name looked up)") : std::string()));
    RefreshSession(true);
    return true;
}

// The note of co-op that ended here. While the game plays on in the co-op folder, its last line says that this play is
// not in their own saves, and where those are (the folder changes only on the title: CoopSave's HomeFrame). g_mutex.
void SetEndNote(std::vector<std::string> lines) {
    if (CoopSave::PlaysCoopSave()) lines.emplace_back(CoopPauseTab::kStillInCoopSave);
    g_menu.SetNote(std::move(lines));
}

// The same line in the chat, once per end: Leave (every end of a session that goes through it) and the tries given up.
void SaySaveInChat() {
    if (!CoopSave::PlaysCoopSave()) return;
    LOG_INFO(Core, "coop: multiplayer tab: co-op ended with the co-op save folder's file played: said so");
    CoopHook::EndNotice(CoopPauseTab::kStillInCoopSave);
}

// A guest's own Leave (or the Title screen row after an end they did not ask for): the game walks to the title as a
// join's trip does, where this game is back on its own saves (CoopSave's HomeFrame). Nothing is saved first: this play
// is in the co-op folder, whose last save the next join keeps for that game's host. g_mutex.
void WalkToTitle() {
    LOG_INFO(Core, "coop: multiplayer tab: left the friend's save: to the title for this game's own saves");
    CoopTitle::StopSaveWait();   // (no save of that session loads by itself there)
    g_leave_trip = true;
    CoopPauseTab::ToTitle("a guest left (their own saves are there)");
    RefreshSession(true);
    g_menu.SetNote({CoopPauseTab::kLeftToTitle});
    CoopHook::EndNotice(CoopPauseTab::kLeftToTitle);
}

void StepLeaveTrip() {
    const bool title = CoopSave::OnTitle() || CoopPauseTab::LastToTitleEnd() == CoopPauseTab::ToTitleEnd::arrived;
    switch (CoopAutoRejoin::LeaveTripStep(g_leave_trip, CoopPauseTab::GoingToTitle(), title, g_doing == "joined",
                                          g_doing == "hosting")) {
    case CoopAutoRejoin::LeaveTrip::keep: return;
    case CoopAutoRejoin::LeaveTrip::clear: g_leave_trip = false; return;
    case CoopAutoRejoin::LeaveTrip::cancel:
        g_leave_trip = false;
        CoopPauseTab::CancelToTitle("this game hosts now");
        return;
    case CoopAutoRejoin::LeaveTrip::not_there:   // (still in the friend's save: said, and the Title screen row is there)
        g_leave_trip = false;
        LOG_INFO(Core, "coop: multiplayer tab: the walk to the title after a Leave did not get there");
        RefreshSession(true);
        SetEndNote({"Co-op stopped. You play on alone."});
        SaySaveInChat();
        return;
    }
}

// `to_title`: the player's own Leave as a guest in the friend's save (LeaveWalks). An end they did not ask for never
// walks: the note says where they are, with the Title screen row.
// `host_ended`: not the player's Leave, the host stopped the session: the title keeps what it says of that.
void Leave(bool to_title, bool host_ended) {
    Fresh();
    g_unsaved.reset();
    if (g_save_first) {   // (a join that waits for its save: nothing of it has started)
        const bool by_itself = g_save_first->auto_join;
        g_save_first.reset();
        LOG_INFO(Core, "coop: multiplayer tab: join: cancelled while the game was to be saved first");
        if (!by_itself) {
            RefreshSession(true);
            g_menu.SetNote({"Join cancelled."});
            return;
        }   // (a drop's try: that game is left, no more tries)
    }
    DropJoinWait();   // (a join still waiting for its name lookup: dropped, it never joins late)
    g_player_left = true;
    g_join_planned = g_join_keeps = false;
    g_room_fallback.clear();
    LOG_INFO(Core, "coop: multiplayer tab: {}", g_doing == "hosting" ? "stop hosting" : "leave the friend's game");
    if (host_ended) {
        CoopTitle::HostEndedSaveWait();
    } else {
        CoopTitle::StopSaveWait();   // (A303: before the client goes, or the title says that the host's game ended)
    }
    // (co-op that came with the game's start has no session of HostMenu's to stop: its client is ended here, the server
    // and the other players go on; fix-leave-config-session-0152: the menu's Leave left it running)
    const bool from_start = g_coop_on;
    EndLauncher("the player left", true);
    CoopHookshot::HostMenu().LeaveSoon();
    g_doing.clear();
    DropJoinTrip(false, "the join's session is over");
    g_lan_lines.clear();
    g_answer_note.clear();
    if (to_title) return WalkToTitle();
    RefreshSession(true);
    if (from_start) {   // (the page may stay open: its Join again row is this game's now, KeepStartStep)
        const std::string coop = ReadText(CoopIni());
        g_menu.SetRejoin(CoopTitleMenu::IniGet(coop, "last_host").value_or(""),
                         CoopTitleMenu::LastInvite(coop, g_start_line));
    }
    SetEndNote({"Co-op stopped. You play on alone."});
    SaySaveInChat();
}

// Row 229: what the voice's microphone gives now, on the Voice rows (the Microphone row's words, the Proximity voice
// chat row's help). g_mutex. Only FollowStep's Gather reads CoopVoice::Status (off g_mutex, row 236); without a
// fresh Gather (a settings change) the rows say what the last one saw; the next one (250 ms) brings them up to date.
CoopVoice::MicStatus g_mic_seen = CoopVoice::MicStatus::unknown;   // (g_mutex: the last Gather's microphone)
void VoiceStatusRows() {
    if (g_outside != nullptr) g_mic_seen = g_outside->mic;
    const CoopVoice::MicStatus s = !g_menu.options().voice ? CoopVoice::MicStatus::unknown : g_mic_seen;
    g_menu.SetVoiceStatus(CoopVoice::MicStatusWords(s), CoopVoice::MicStatusNote(s));
}

// The Settings page's Microphone row (voice on): the microphones there now, listed only while voice is on (none
// opened); none when this game cannot choose one (an older patch 0009).
void MicRows() {
    g_menu.SetMicrophones(g_menu.options().voice ? CoopVoice::Microphones() : std::nullopt);
    VoiceStatusRows();
}

// The settings that count at once, each that `changed` names put in force in the running game (Save, ShowFiles).
void ApplyLive(const CoopTitleMenu::Options& now, const CoopTitleMenu::Options::Live& changed) {
    if (changed.voice) {   // voice chat and its mode
        CoopVoice::SetMode(!now.voice      ? coop::voice::Mode::off
                           : now.voice_ptt ? coop::voice::Mode::push_to_talk
                                           : coop::voice::Mode::open_mic);
    }
    if (changed.voice_mic) CoopVoice::SetMicrophone(now.voice_mic);   // and its microphone
    if (changed.chat_key) CoopHookshot::SetChatKey(now.chat_key);
    if (changed.map) CoopHookshot::SetMapOptions(now.map_players, now.map_names);
    if (changed.name_tags) CoopHook::SetNameTags(now.name_tags);   // (player-markers-toggle-0144: this screen only)
    if (changed.aim_stick) CoopAimStick::Seats::SetAll(now.aim_stick);   // (design-n64-aim-stick-0152: this game only)
    if (changed.dpad) CoopDpad::SetChoices(now.dpad);   // (the D-pad page: the same)
    if (changed.enemy_hearts) CoopHookshot::SetEnemyHearts(now.enemy_hearts);   // (design-enemy-health-display P3)
    if (changed.party_bar) CoopHookshot::SetPartyBar(now.party_bar);   // (Party health)
    if (changed.chat_background) CoopHookshot::SetChatBackground(now.chat_background);
    if (changed.come_back) CoopTeleport::SetComeBack(now.come_back);   // design-join-load-place-0142 phase 3
}

// The menu takes the files' settings, and the running game what another game of this PC saved in them since (hearts-timer:
// a row read "Enemy hearts On" in a game that had them off).
void ShowFiles(const CoopTitleMenu::Options& files) {
    g_menu.Show(files);
    const CoopTitleMenu::Options::Live changed = g_menu.Follow();
    if (changed == CoopTitleMenu::Options::Live{}) return;
    LOG_INFO(Core, "coop: multiplayer tab: the settings file has changes of another game: they count here now");
    ApplyLive(g_menu.options(), changed);
}

// Original game as this run had it (v4): off at the module's start (it stays off in Original game), then as saved.
bool g_original_was_on = false;

void Save(bool restarting) {
    const Part part("settings files");
    // (the coop-options.ini the game reads at its start: the kit's, or the one beside longshot.exe in a game with no kit
    // of its own, Nucleus Co-op's instances: before, those saved nothing but coop.ini, a tester's "not saving")
    // (with this game's coop-player.ini, local co-op and Nucleus: its controller and look there, the rest in the kit's)
    const bool kit = CoopTitle::KitOptionsFile() || CoopTitle::PlayerOptionsFile();
    std::string coop = ReadText(CoopIni());
    std::string options = kit ? CoopTitle::ReadKitOptions() : std::string();
    // (before Saved() moves shown() on: a change the running host's server takes only at the next Host; the game's kind
    // set back to the hosted one is none)
    bool next_host = false;
    if (g_doing == "hosting") {
        CoopTitleMenu::Options hosted = g_menu.shown();
        const CoopTitleMenu::Options& o = g_menu.options();
        if ((o.friends_only ? g_hosted_friends_only : !g_hosted_friends_only && o.public_game == g_hosted_public)) {
            hosted.public_game = o.public_game;
            hosted.friends_only = o.friends_only;
        }
        next_host = CoopTitleMenu::NextHostChange(hosted, o);
    }
    // (only what this menu changed: games 2 to 4 and the setup window share the kit's coop-options.ini, so a line one of
    // them wrote since this menu read it stays; audit-v4-21 finding 2)
    g_menu.options().WriteChanges(g_menu.shown(), coop, options);
    // A new name counts at once, however co-op was started: the running client sends it and joins with it from now on.
    const bool renamed = g_menu.options().name != g_menu.in_force().name && CoopTitleMenu::NameOk(g_menu.options().name);
    if (renamed) {
        g_name_suffix.clear();
        g_name_tries = 0;
        CoopHook::SetName(g_menu.options().name);
    }
    // (the name of each file that could not be written: in the log line and the note, fix-settings-write-fail-0143)
    std::string failed;
    CoopFileWrite::Failure why;
    bool ok = WriteText(CoopIni(), coop, &why);
    if (!ok) {
        failed = why.file;
    }
    if (kit) {
        const bool written = CoopTitle::WriteKitOptions(options, &failed);
        // The next Save writes only what changes after this one, also when something else of this save fails (coop.ini,
        // which is written whole each time, or the mods list): a setting changed back is then written back too.
        if (written) {
            // A changed row is the player's now: the launcher's value no longer goes over the file's when the menu reads
            // it. (Before Saved(), after which nothing counts as changed.)
            for (const auto& key : CoopTitleMenu::ChangedSwitches(g_menu.shown(), g_menu.options())) {
                CoopStartEnv::TheOwn().Take(key);
            }
            g_menu.Saved();
        }
        ok = written && ok;
    } else if (ok) {
        // (no options file: a changed switch counts for this run, also when the menu reads the settings again)
        const auto changed_keys = CoopTitleMenu::ChangedSwitches(g_menu.shown(), g_menu.options());
        for (const auto& [key, value] : g_menu.options().Environment()) {
            if (std::find(changed_keys.begin(), changed_keys.end(), key) != changed_keys.end()) {
                CoopStartEnv::TheOwn().Keep(key, value);
            }
        }
        g_menu.Saved();
    }
    CoopRogueFeats::SetAllOpen(g_menu.options().trial_feats_all);   // our own Trial feats' rewards: at once
    const bool live = g_coop_on || g_doing == "hosting" || g_doing == "joined";
    if (!live) {
        CoopFiles::SetCoopEnvironment(g_menu.options());   // co-op has not started: they count for this run
    }
    // At once too, but only what this menu changed: a start option the files do not have (LICHII_COOP_PARTY_BAR=1) stays
    // when something else is saved, or when Host saves (the party bars went back to hearts there). Against what was last
    // put in force, not what was last written: a setting changed back after a failed write counts too.
    const CoopTitleMenu::Options& now = g_menu.options();
    const CoopTitleMenu::Options::Live changed = now.LiveChanges(g_menu.in_force());
    g_menu.PutInForce();
    ApplyLive(now, changed);
    MicRows();   // (voice just turned on: the Microphone row's list)
    CoopHvMode::SetChoice(now.hv);   // Heroes vs Villains: a host's change counts at once
    CoopRogueKits::SetChoice(now.trial_kit);   // our own kit of the next Trial run
    g_auto_rejoin_on = now.auto_rejoin;   // (the Auto-rejoin row: as the files have it now)
    CoopDifficulty::SetDamageTaken(g_menu.options().damage_taken);
    g_reconnect_on = g_menu.options().reconnect;
    {   // Original game (coop_original.h): the mods list follows the switch now; the rest counts from the next start
        std::string why;
        if (const char* profile = std::getenv(CoopProfileMods::kProfileEnv); profile != nullptr && *profile != '\0') {
            // Longshot v4 (coop_start_merge.h): the list is profile.json, edited through the Squadala window. ON: the
            // on mods saved, then switched off; OFF: the next start puts the saved ones back (the module is off in
            // Original game, so its boot call does it before the game reads the list).
            const bool was = g_original_was_on;
            if (g_menu.options().original_game && !was) {
                const std::string p(profile);
                const std::filesystem::path pp(std::u8string(p.begin(), p.end()));
                if (!CoopStartMerge::SwitchOn(pp, CoopStartMerge::SavedHome(pp), CoopModsEdits::Global(), &why)) {
                    LOG_WARNING(Core, "coop: original game: {}", why);
                    ok = false;
                }
            }
            g_original_was_on = g_menu.options().original_game;
        } else if (!CoopOriginal::ApplyMods(CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()),
                                             g_menu.options().original_game, why)) {
            LOG_WARNING(Core, "coop: original game: {}", why);
            ok = false;
        }
    }
    LOG_INFO(Core, "coop: multiplayer tab: settings saved{}{}",
             ok ? "" : " (a file could not be written" + (failed.empty() ? std::string() : ": " + failed) + ")",
             kit ? "" : " (no kit found: coop.ini only)");
    std::vector<std::string> note;
    if (!ok) {
        note.push_back("A settings file could not be written.");
        if (!failed.empty()) {
            note.push_back(failed);   // (the file's name only: nothing to translate)
        }
    }
    if (!kit) {
        note.push_back("No co-op kit found with this game: only your name was saved (coop.ini).");
    }
    if (live && ok) {
        if (renamed) {
            note.push_back("Saved. Your new name counts now.");
        } else if (const int state = Status().state; !restarting && CoopTitleMenu::SessionRuns(state, LauncherLive())) {
            note.push_back(next_host ? "Applies at your next Host: stop hosting, then start again."
                                     : "Saved. Co-op is on: some settings count the next time you host or join.");
        } else {
            LOG_INFO(Core, "coop: multiplayer tab: saved with no session running (state {}): no co-op note", state);
        }
    }
    if (!note.empty()) {
        g_menu.SetNote(note);
    }
}

// The Settings page's Controller and Keyboard rows (coop_input.h): none without patch 0015.
void InputRows() {
    if (CoopInput::Available()) {
        g_menu.SetInputRows(CoopInput::ControllerRow(), CoopInput::KeyboardRow());
    } else {
        g_menu.SetInputRows({}, {});
    }
}

// The next controller (or keyboard) choice: at once, and in coop-options.ini for the next start.
void CycleInput(bool controller) {
    const CoopInput::Setting s = controller ? CoopInput::CycleController() : CoopInput::CycleKeyboard();
    const char* key = controller ? "LICHII_COOP_PAD" : "LICHII_COOP_KEYBOARD";
    const std::string value = controller ? CoopInput::PadValue(s.pad) : CoopInput::KeyboardValue(s.keyboard);
    const bool usual = controller ? s.pad == CoopInput::kAuto : s.keyboard == CoopInput::Keyboard::Focus;
    InputRows();
    LOG_INFO(Core, "coop: multiplayer tab: {} = {}", key, value);
    // (the file the game reads at its start, as Save: the kit's, or this game's coop-player.ini where several games of
    // this PC share the kit, so player 2's controller is not player 1's)
    if (!CoopTitle::KitOptionsFile() && !CoopTitle::PlayerOptionsFile()) {
        g_menu.SetNote({"No co-op kit found with this game: the choice counts until the game closes."});
        return;
    }
    const std::string before = CoopTitle::ReadKitOptions();
    const std::string after =
        usual ? CoopTitleMenu::IniUnset(before, key) : CoopTitleMenu::IniSet(before, key, value, false);
    std::string failed;
    if (!CoopTitle::WriteKitOptions(after, &failed)) {
        std::vector<std::string> note{"A settings file could not be written: the choice counts until the game closes."};
        if (!failed.empty()) {
            note.push_back(failed);
        }
        g_menu.SetNote(note);
    }
}

// The address and the join password for a friend on the host's home network (Same network) or on a VPN with the
// host (VPN): the first address's line on the clipboard (never logged).
void CopyLan(bool vpn) {
    const HosCoopStatus st = Status();
    if (st.state != HOS_COOP_HOSTING || st.port == 0) {
        g_menu.SetNote({"The server is not running yet."});
        return;
    }
    if (HostThisPcOnly() || CoopTitleMenu::ThisPcAddress(g_host_bind)) {   // (the second: a launcher's session)
        g_menu.SetNote({"Only this PC can join."});
        return;
    }
    const auto cards = CoopFiles::KeptLocalCards(NowMs());   // (fps-spike-0121: read off the frame)
    if (!cards) {
        g_menu.SetNote({kNetworksReading});
        return;
    }
    const CoopTitleMenu::LanSplit split = CoopTitleMenu::SplitLan(*cards);
    const auto addresses = CoopTitleMenu::HeardAddresses(vpn ? split.vpn : split.home, g_host_bind);
    const std::uint64_t session = g_session;
    const bool open = st.same_network_open != 0;   // (this network's players need no password: none on the line)
    const auto show = [vpn, session, addresses, open, port = st.port, password = std::string(st.password)](bool copied) {
        if (session != g_session) {
            return;   // (hosted again or joined since: these lines are old)
        }
        g_lan_password = password;
        g_lan_lines = vpn ? CoopTitleMenu::VpnLines(addresses, port, password, copied, open)
                          : CoopTitleMenu::HomeLines(addresses, port, password, copied, open);
        LOG_INFO(Core, "coop: multiplayer tab: host: {}: {} address(es){}", vpn ? "VPN" : "same network",
                 addresses.size(), copied ? ", the join line is on the clipboard" : "");
        RefreshSession(true);
    };
    if (addresses.empty()) {
        show(false);
        return;
    }
    CopyThen(CoopTitleMenu::LanJoinText(addresses.front().address, st.port,
                                        CoopTitleMenu::LanLinePassword(addresses.front().address, st.password, open)),
             show);
}

void TakeAnswer(const std::optional<std::string>& clip);   // (below)

void PasteAnswer() {
    g_lan_lines.clear();
    const HosCoopStatus st = Status();
    if (st.state != HOS_COOP_HOSTING || st.invite[0] == '\0') {
        g_answer_note.clear();
        g_menu.SetNote({st.state != HOS_COOP_HOSTING
                            ? "Host a game first: a friend's answer code is pasted while you host."
                            : "There is no invite code this time, so no answer code: friends on the same network or "
                              "a VPN paste your address line instead."});
        return;
    }
    const std::uint64_t session = g_session;
    PasteThen([session](std::optional<std::string> clip) {
        if (session == g_session) {
            TakeAnswer(clip);
        }
    });
}

// The clipboard's text for PasteAnswer: the friend's answer code, given to the server.
void TakeAnswer(const std::optional<std::string>& clip) {
    const HosCoopStatus st = Status();
    if (st.state != HOS_COOP_HOSTING || st.invite[0] == '\0') {
        return;   // (the server stopped while the clipboard was read)
    }
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const CoopHostMenu::PastedAnswer paste = CoopHostMenu::ReadPastedAnswer(clip, st.invite, st.password, now);
    if (!paste.ok || !CoopHookshot::HostMenu().Answer(paste.text.c_str())) {
        g_answer_note.clear();
        g_menu.SetNote({paste.ok ? "That answer code could not be used: host again and ask your friend to join again."
                                 : paste.line});
        LOG_INFO(Core, "coop: multiplayer tab: host: a pasted answer code was not taken: {}", paste.line);
        return;
    }
    LOG_INFO(Core, "coop: multiplayer tab: host: the friend's answer code was pasted");
    g_answer_note = paste.line;
    RefreshSession(true);
}

// `shown`: the note's text when it is not the clipboard's (the host's relay line: copied with the join password after
// it, said bare, as its row shows it); "" the copied text.
void Copy(const std::string& text, const char* what, const std::string& shown = {}) {
    if (text.empty()) {
        g_menu.SetNote({std::string("No ") + what + " yet."});
        return;
    }
    CopyThen(text, [said = shown.empty() ? text : shown, what = std::string(what)](bool ok) {
        if (!ok) {
            LOG_INFO(Core, "coop: multiplayer tab: the {} is on the clipboard{}", what, CopyResult(ok));
        }
#ifdef _WIN32
        g_menu.SetNote({ok ? std::string("Copied: ") + said
                           : std::string("The clipboard could not be used: write the code down instead.")});
#else
        g_menu.SetNote({ok ? std::string("Copied: ") + said : std::string(kCopyFailedWhy)});
#endif
    });
}

// The words for ShareCode's line ("room name", "join code", "invite code").
const char* ShareWords(const HosCoopStatus& st, bool steam = true) {
    return CoopTitleMenu::HostShareWords(std::string_view(st.relay_room, strnlen(st.relay_room, sizeof st.relay_room)),
                                         std::string_view(st.relay_code, strnlen(st.relay_code, sizeof st.relay_code)),
                                         steam ? std::string_view(st.steam_code, strnlen(st.steam_code, sizeof st.steam_code))
                                               : std::string_view());
}

// The scan the Character by age rows were last filled from (g_mutex).
std::shared_ptr<const CoopPuppetConfig::CharacterScan> g_fed_characters;

// The Settings page's Character by age rows (coop_char_ages.h): the picks and the characters this PC can show.
void FeedCharacterAges(std::shared_ptr<const CoopPuppetConfig::CharacterScan> scan) {
    g_fed_characters = std::move(scan);
    static const CoopPuppetConfig::CharacterScan none;   // (the scan failed)
    const CoopPuppetConfig::CharacterScan& found = g_fed_characters ? *g_fed_characters : none;
    const auto all = CoopCharAges::ParseCharacters(found.list);
    const auto list = CoopCharAges::Pickable(all, found.own);
    const auto stored = CoopCharAges::Current();
    // (his model ids, "Hylia_MN_005", by the names his picker shows after the kit's merge: numbered by the ids among his
    // whole list, not among the characters this PC can show, nor by any list's order; coop_charsel_names.h)
    std::vector<std::string> names;
    for (const auto& c : all) names.push_back(c.name);
    const auto readable = CoopCharselNames::Readable(names);
    std::map<int, std::string> shown;
    for (std::size_t i = 0; i < all.size(); ++i) shown.emplace(all[i].number, readable[i]);
    std::vector<std::pair<int, std::string>> rows;
    for (const auto& c : list) {
        const auto it = shown.find(c.number);
        rows.emplace_back(c.number, it != shown.end() ? it->second : c.name);
    }
    g_menu.SetCharacterAges(list.size() > 1, stored.on, stored.child.value_or(-1), stored.adult.value_or(-1),
                            std::move(rows));
}

// (no file is read here and no scan waited for: before the first one ends the page has no rows, and MenuStep feeds them)
void FeedCharacterAges() { FeedCharacterAges(CoopPuppetConfig::Characters()); }

// A page opens: the menu takes what was read (Opening) for its rows.
void OpenRows(const Opening& o) {
    ShowFiles(o.options);
    g_menu.SetLook(CoopLook::Shown());   // the Customize page opens on the look waiting, else the one worn
    FeedCharacterAges(o.characters);
    g_menu.SetNgPlus(CoopNgPlus::Level(), CoopNgPlus::Unlocked(), CoopNgPlus::Hearts());   // (Navi) New Game+
    g_menu.SetSaveSet(o.saves);   // (Navi) the Saves row
    g_menu.SetInputRows(o.input ? o.controller : std::string(), o.input ? o.keyboard : std::string());
    g_menu.SetMicrophones(o.options.voice ? o.microphones : std::nullopt);
    g_menu.SetSkipTitle(o.skip_title);
    std::array<bool, CoopAimStick::kSeats> aim_seats{};   // (design-n64-aim-stick-0152: split screen's players in play)
    if (const CoopLocalGame::Game* local = CoopLocalGame::Installed()) {
        for (int seat = 1; seat < CoopAimStick::kSeats; ++seat) {
            aim_seats[static_cast<std::size_t>(seat)] = local->Players().Has(seat);
        }
    }
    g_menu.SetAimSeats(aim_seats);
    if (const auto seen = CoopDpad::See()) {   // (the D-pad page lists the items this save has)
        g_menu.SetDpadSeen(seen->age, seen->owned);
    } else {
        g_menu.SetDpadSeen(std::nullopt, CoopDpadSlots::kAllItems);
    }
    g_menu.SetLocalSeat(ThisLocalSeat());   // (game 1 has voice: the Voice page reads it, review note 1b)
    // design-custom-models-0145 phase 2: the custom models in the pack (the kit's LICHII_COOP_MODELS, "A,B") and the one
    // worn since this start (LICHII_COOP_SKIN), once: a choice made since stays while the game runs.
    static bool models_fed = false;
    if (!models_fed) {
        models_fed = true;
        std::vector<std::string> ids;
        const char* list = std::getenv("LICHII_COOP_MODELS");
        const std::string text = list != nullptr ? list : "";
        for (std::size_t at = 0; at <= text.size();) {
            const std::size_t end = std::min(text.find(',', at), text.size());
            std::string id = text.substr(at, end - at);
            const bool ok = !id.empty() && id.size() <= 20 &&
                            std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
            if (ok) ids.push_back(std::move(id));
            at = end + 1;
        }
        const char* worn = std::getenv("LICHII_COOP_SKIN");
        g_menu.SetModels(std::move(ids), worn != nullptr ? worn : "");
    }
}

// What OpenNow needs from outside: on the pad's thread, so read before g_mutex (row 236).
Outside GatherOpenNow() {
    Outside o = Gather(false);
    GatherPage(o);
    return o;
}

// Opens `page` from the session as it is now (g_mutex; `now` was read before it). The menu's own is refreshed only
// while a page shows, so the first Join after co-op came or went showed the other page (title-join-first-list).
void OpenNow(CoopPauseMenu::Page page, const Outside& now) {
    g_outside = &now;
    const bool old = g_menu.Open(page, SessionNow());
    g_outside = nullptr;
    if (old) {
        LOG_INFO(Core, "coop: multiplayer tab: page {} opened from the session as it is now: the menu's last one was old",
                 static_cast<int>(page));
    }
}

// design-custom-models-0145 phase 2: the Model row's choice into the kit's coop-model.txt (LICHII_COOP_MODEL_FILE),
// worn from the next start. A game started without the kit has no file to write: the note says so.
std::vector<std::string> ChooseModel(const std::string& id) {
    const char* file = std::getenv("LICHII_COOP_MODEL_FILE");
    if (file == nullptr || *file == '\0') {
        LOG_WARNING(Core, "coop: custom models: no LICHII_COOP_MODEL_FILE (a start without the kit): the model choice "
                          "is not saved");
        return {"Start the game from the kit to choose a model."};
    }
    const std::string p(file);
    CoopFileWrite::Failure why;
    if (!CoopFileWrite::WriteWhole(std::filesystem::path(std::u8string(p.begin(), p.end())), id.empty() ? "" : id + "\n",
                                   &why)) {
        LOG_WARNING(Core, "coop: custom models: the model choice could not be saved: {}", why.Text());
        return {"The model choice could not be saved (" + why.file + ")."};
    }
    LOG_INFO(Core, "coop: custom models: from the next start you wear {}", id.empty() ? std::string("Link") : id);
    return {"Applies at the next start."};
}

// Seed gate (docs/seed-gate.md): a join the host refused for the randomizer seed, its offer on the Join page, and what
// a Yes does: the host's seed made this game's own (built in the background) or the randomizer off, the refused game
// kept for Join <host> again, then the game closes (Start Squadala starts it again, so the kit fits the seed for the
// co-op players). g_mutex.
std::optional<CoopSeedGate::Offer> g_seed;
std::string g_seed_join;            // the refused join's code (coop.ini last_invite on a Yes)
std::uint64_t g_seed_since_ms = 0;  // the Yes
std::atomic<bool> g_seed_close{false};   // Tick closes the game, out of g_mutex (its exit stops co-op, which locks it)
bool g_seed_repaint = false;   // (g_mutex) SeedGateWork changed the page: MenuStep publishes it
bool g_seed_came = false;      // (g_mutex) a new offer: MenuStep brings Longshot's menu to the Multiplayer tab
constexpr std::uint64_t kSeedGraceMs = 2000;   // (the randomizer's check starts its build at once; asked after this)
// fix-rando-players-0142: the Building page's ceiling. A build is OOTRR's generate and build, each ended at its own
// limit (coop_rando.h kRunLimit, 10 minutes): past both and a margin the page shows the failed page with the
// randomizer's last line, never "Building" for ever.
constexpr std::uint64_t kSeedWorkCeilingMs = 25ull * 60 * 1000;

// The page for the offer at `state`: its lines (coop_seed_gate.h, each fits a title button), Yes on the question,
// `why` (a failure's) in the help line under the rows.
CoopPauseMenu::SeedOffer SeedOfferOf(const CoopSeedGate::Offer& o, CoopPauseMenu::SeedOffer::State state,
                                     std::string why = {}) {
    using S = CoopPauseMenu::SeedOffer::State;
    CoopPauseMenu::SeedOffer v;
    v.state = state;
    v.lines = state == S::kAsk       ? o.lines
              : state == S::kWorking ? CoopSeedGate::WorkingLines(o)
              : state == S::kDone    ? CoopSeedGate::DoneLines(o.action)
                                     : CoopSeedGate::FailedLines(o.action);
    if (state == S::kAsk) v.yes = o.yes;
    v.help = state == S::kWorking ? std::string(CoopSeedGate::kBuildingHelp) : std::move(why);
    // (Longshot's menu: the Yes and Okay rows' values and the page's help; the title keeps its plain rows)
    if (state == S::kAsk) v.value = CoopSeedGate::YesValue(o.action), v.menu_help = CoopSeedGate::AskHelp(o.action);
    if (state == S::kDone) v.value = CoopSeedGate::kOkayValue, v.menu_help = CoopSeedGate::DoneHelp(o);
    if (state == S::kAsk && !o.changed.empty()) {   // (design-rando-settings-menu-0143 phase 3: View settings, off the title)
        v.settings = o.summary;
        for (const std::string& line : o.changed) v.settings_lines.push_back(CoopSeedGate::FitLine(line, 46));
    }
    return v;
}

// A Yes, g_mutex held: the refused game kept for Join <host> again, and the answer queued for Tick, which carries it
// out without g_mutex (the randomizer's settings call the mods' own setting callbacks, and its folder scan is slow).
std::optional<CoopSeedGate::Offer> g_seed_run;   // (g_mutex) the Yes waiting for Tick

void SeedYes() {
    if (!g_seed) return;
    const CoopSeedGate::Offer& o = *g_seed;
    // Join <host> again: the game that was refused, as a join that connected keeps it (Joined).
    if (!g_seed_join.empty()) {
        std::string coop = ReadText(CoopIni());
        coop = CoopTitleMenu::IniSet(coop, "last_invite", g_seed_join, true);
        coop = CoopTitleMenu::IniSet(coop, "last_host", o.host_name, true);
        WriteText(CoopIni(), coop);
        g_menu.SetRejoin(o.host_name, g_seed_join);
    }
    g_seed_run = o;
    g_seed_since_ms = NowMs();
    // (turning off is done at once: no page of its own while it runs)
    if (o.action == CoopSeedGate::Action::kBuild) {
        g_menu.SetSeedOffer(SeedOfferOf(o, CoopPauseMenu::SeedOffer::State::kWorking));
    }
}

// Each frame, g_mutex held: a refusal that came (`world`, taken before the lock with `by_hand`, the OOTRR-* folders on:
// CoopModsRuntime::HandSeedsOn) becomes an offer. True when the page changed.
bool SeedGateStep(std::optional<coop::protocol::JoinWorld> world, const std::vector<std::string>& by_hand) {
    if (!world) return false;
    const std::vector<coop::protocol::ModEntry> mine =
        CoopModShare::HelloSeeds().value_or(std::vector<coop::protocol::ModEntry>{});
    g_seed = CoopSeedGate::Plan(*world, mine, CoopHook::OwnRelease(), by_hand);
    if (!by_hand.empty()) {
        LOG_INFO(Core, "coop: seed gate: {} is on, put in by hand (OOTRR's own folder): no seed co-op counts; the "
                       "offer says so, and its Yes switches it off",
                 by_hand.front());
    }
    g_seed_join = g_join_text;
    g_seed_run.reset();
    g_seed_since_ms = 0;
    if (g_seed->action == CoopSeedGate::Action::kEnemiesDiffer) {
        LOG_INFO(Core, "coop: seed gate: the host's game refused this one for its enemy files: {} ({})", g_seed->title,
                 CoopSeedGate::EnemyDiff(world->host_enemies, CoopEnemySet::ForHello()));
    } else {
        LOG_INFO(Core, "coop: seed gate: the host's game refused this one for the randomizer seed: {}", g_seed->title);
    }
    g_menu.SetSeedOffer(SeedOfferOf(*g_seed, CoopPauseMenu::SeedOffer::State::kAsk));
    g_seed_came = true;
    return true;
}

// design-rando-settings-menu-0143 phase 3, each frame from SeedGateWork (without g_mutex): the host's settings string in
// words, decoded by this game's OOTRR on the tool's worker (SummaryOf asks once; nothing here waits, F6); the offer's
// page follows once they come. Until then, and when OOTRR could not read it, the line of today.
void SeedGateSummary() {
    std::string want;
    {
        MenuLock lock(__func__);
        if (!g_seed || !g_seed->summary.empty()) return;
        want = CoopRando::SettingsString(g_seed->settings);
    }
    if (want.empty()) return;
    CoopRandoTool::Tool* tool = CoopModsRuntime::RandoTool();
    if (tool == nullptr) return;
    tool->SummaryOf(want);
    const std::shared_ptr<const CoopRandoSchema::Schema> schema = tool->Schema();
    const std::optional<CoopRandoSchema::Values> values = tool->ValuesOf(want);
    if (!schema || !values) return;
    MenuLock lock(__func__);
    if (!g_seed || !g_seed->summary.empty() || CoopRando::SettingsString(g_seed->settings) != want) return;
    CoopSeedGate::FillSummary(*g_seed, *schema, *values);
    LOG_INFO(Core, "coop: seed gate: the host's settings: {} ({} changed)", g_seed->summary, g_seed->changed.size());
    const auto& shown = g_menu.seed_offer();
    if (!shown) return;
    const CoopPauseMenu::SeedOffer::State state = shown->state;
    if (state == CoopPauseMenu::SeedOffer::State::kAsk || state == CoopPauseMenu::SeedOffer::State::kWorking) {
        g_menu.SetSeedOffer(SeedOfferOf(*g_seed, state));
        g_seed_repaint = true;
    }
}

// Each frame from Tick, without g_mutex: a queued Yes carried out, its build followed, the close timed.
void SeedGateWork() {
    SeedGateSummary();
    std::optional<CoopSeedGate::Offer> run, working;
    bool poll = false;
    std::uint64_t since = 0;
    {
        MenuLock lock(__func__);
        run = std::exchange(g_seed_run, std::nullopt);
        const auto& shown = g_menu.seed_offer();
        poll = !run && g_seed && shown && shown->state == CoopPauseMenu::SeedOffer::State::kWorking &&
               g_seed->action == CoopSeedGate::Action::kBuild && NowMs() >= g_seed_since_ms + kSeedGraceMs;
        if (poll) working = g_seed;
        since = g_seed_since_ms;
    }
    if (run) {
        std::string problem;
        const bool ok = run->action == CoopSeedGate::Action::kBuild
                            ? CoopModsRuntime::AdoptSeed(run->seed, run->preset, run->settings, &problem)
                            : CoopModsRuntime::SeedsOff(&problem);
        LOG_INFO(Core, "coop: seed gate: yes: {}{}",
                 run->action == CoopSeedGate::Action::kBuild ? "the host's seed " + run->folder
                                                             : std::string("randomizer off"),
                 ok ? "" : ": " + problem);
        MenuLock lock(__func__);
        if (!g_seed) return;   // (dropped meanwhile)
        if (!ok) {
            g_menu.SetSeedOffer(SeedOfferOf(*run, CoopPauseMenu::SeedOffer::State::kFailed, problem));
        } else if (run->action == CoopSeedGate::Action::kTurnOff) {
            g_menu.SetSeedOffer(SeedOfferOf(*run, CoopPauseMenu::SeedOffer::State::kDone));
        }
        g_seed_since_ms = NowMs();
        g_seed_repaint = true;
        return;
    }
    if (!poll) return;
    CoopModsRuntime::Adoption a = CoopModsRuntime::Adopting(working->folder);
    if (!a.ready && a.building) {
        if (NowMs() < since + kSeedWorkCeilingMs) return;
        a.building = false;   // (the failed page below, with the randomizer's last line)
        a.status = "still building after " + std::to_string(kSeedWorkCeilingMs / 60000) + " minutes" +
                   (a.status.empty() ? std::string() : ": " + a.status);
    }
    MenuLock lock(__func__);
    if (!g_seed) return;
    if (a.ready) {
        LOG_INFO(Core, "coop: seed gate: the host's seed {} is ready: the game closes on Okay", working->folder);
        g_menu.SetSeedOffer(SeedOfferOf(*working, CoopPauseMenu::SeedOffer::State::kDone));
    } else {
        LOG_WARNING(Core, "coop: seed gate: the host's seed {} was not built: {}", working->folder, a.status);
        g_menu.SetSeedOffer(SeedOfferOf(*working, CoopPauseMenu::SeedOffer::State::kFailed,
                                        a.status.empty() ? std::string("the randomizer did not build it") : a.status));
    }
    g_seed_repaint = true;
}

// steam-opt-in-0151: the player's Use Steam answer (g_menu.options().steam is set already): kept in coop-options.ini
// and in force at once; "on\n<code>": the Steam code join that asked goes on.
void SteamAnswer(const std::string& text) {
    const std::size_t nl = text.find('\n');
    const bool yes = text.substr(0, nl) == "on";
    CoopSteamLink::SetSteamChoice(yes ? CoopSteamLink::Choice::kYes : CoopSteamLink::Choice::kNo);
    LOG_INFO(Core, "coop: steam: Use Steam {}", yes ? "on" : "off (nothing of Steam starts)");
    Save();
    if (yes && nl != std::string::npos) Join(text.substr(nl + 1));
}

// design-ingame-bug-report-0153: Report a problem. The page and its draft are g_menu's; the picture, the files and the
// kit's answer are the desk's (its own thread: nothing here waits). ReportStep, each Tick, brings the two together.
struct ReportPlace {   // where the player was: read at the key, so a scene change before Send does not lose it
    std::string scene = "title";
    std::array<float, 3> pos{};
    bool adult = false;
    std::string form = "none";
    bool paused = false;
};
constexpr std::uint64_t kReportKeepMs = 10 * 60 * 1000;   // a draft and its picture not looked at for this long are dropped
std::optional<ReportPlace> g_report_place;   // (g_mutex) the key's; none: read at Send
std::uint64_t g_report_ms = 0;               // (g_mutex) the page showed, or the key was pressed, last
std::uint64_t g_report_taken_ms = 0;         // (g_mutex) the picture's time
bool g_report_menu_open = false;             // (g_mutex) the key was pressed over a menu: no picture
std::string g_report_sending;                // (g_mutex) the id of the report on its way to the disk
std::string g_report_with;                   // (g_mutex) ... and the other player's report it goes beside ("" none)
std::uint64_t g_report_tell = 0;             // (g_mutex) ... and the session whose others are to be told of it (0 nobody)
std::string g_report_offer;                  // (g_mutex) our report the others are told of once the team has it ("" none)
std::uint64_t g_report_offer_session = 0;    // (g_mutex) ... in this session only: not the players of a later game
CoopPlayerReport::Offers g_report_offers;    // (g_mutex) phase 2A: the others' reports ours can go beside
std::atomic<bool> g_report_used{false};      // the page or the key was used in this run: ReportStep follows it
std::atomic<bool> g_report_preview{false};   // the page shows, its picture On

CoopPlayerReport::Desk& ReportDesk() {
    // (never destroyed: StopReports ends its thread, and at exit() that runs after the statics made in play are gone)
    static CoopPlayerReport::Desk& desk = *new CoopPlayerReport::Desk([] {
        CoopPlayerReport::Desk::Hooks h;
        h.log = [](const std::string& line) { LOG_INFO(Core, "{}", line); };
        h.room = [](const std::string& scene, const std::array<float, 3>& at) -> std::optional<int> {
            static const CoopRooms::Table rooms = CoopFairy::RoomTable();   // (the pack's file, read at the first report)
            const auto guess = rooms.Nearest(scene, at);
            return guess ? std::optional<int>(guess->room) : std::nullopt;
        };
        return h;
    }());
    return desk;
}

ReportPlace ReportPlaceNow() {
    ReportPlace p;
    p.paused = CoopPauseTab::GameMenuUp();
    CoopHook::MapView view;
    if (CoopSave::OnTitle() || !CoopHook::CurrentMapView(view)) return p;
    p.scene = view.scene;
    p.pos = view.self;
    p.adult = view.adult;
    if (CoopEnemyFormsGame::OurFormOn()) {
        if (const std::string_view kind = CoopEnemyFormsGame::ChosenKind(); !kind.empty()) p.form = std::string(kind);
    }
    return p;
}

void ReportSend() {   // (g_mutex)
    static const std::string version =
        CoopPlayerReport::ModuleVersion(coop::version_text(), CoopWindowBrand::KitRelease(CoopRuntime::GameDir()));
    const auto& draft = g_menu.report_draft();
    const CoopPauseMenu::Session& s = g_menu.session();
    CoopPlayerReport::Report r;
    r.id = CoopPlayerReport::NewId();
    r.kind = draft.kind;
    r.text = draft.text;
    r.picture = draft.picture;
    r.module = version;
    r.protocol = static_cast<int>(coop::protocol::kProtocolVersion);
    const bool host = s.host_now || (s.hosting && s.state == State::kHosting);
    if (host || s.state == State::kJoined) {
        r.role = host ? "host" : "guest";
        r.players = std::max(1, s.players);
        r.slot = std::max<int>(1, s.self_number);
    }
    const ReportPlace place = g_report_place ? *g_report_place : ReportPlaceNow();
    r.scene = place.scene, r.pos = place.pos, r.adult = place.adult, r.form = place.form, r.paused = place.paused;
    const CoopRando::Rando* rando = CoopModsRuntime::Rando();
    r.seed = rando != nullptr && rando->PlaysSeed();
    // Phase 2A: beside the other player's report; else, in a session, ours is offered to the others once it is sent.
    if (const auto& offer = g_report_offers.Open(); offer && draft.with) r.about = offer->id;
    g_report_with = r.about;
    g_report_tell = r.role != "solo" && r.about.empty() ? CoopHook::SessionSerial() : 0;
    g_report_sending = r.id;
    ReportDesk().Send(CoopFiles::BugReports(), std::move(r));
}

void ReportDrop() {   // (g_mutex) the draft and what the key kept for it
    g_menu.ClearReport();
    ReportDesk().Drop();
    g_report_place.reset();
    g_report_menu_open = false;
}

// A request's name in a slow hold's line.
const char* ActName(Request::Kind kind) {
    switch (kind) {
    case Request::Kind::kHost: return "host";
    case Request::Kind::kJoin:
    case Request::Kind::kJoinUnsaved: return "join";
    case Request::Kind::kLeave:
    case Request::Kind::kToTitle: return "leave";
    case Request::Kind::kSaveSet: return "save set";
    case Request::Kind::kTrialStart:
    case Request::Kind::kTrialWeek:
    case Request::Kind::kTrialAgain:
    case Request::Kind::kTrialEnd:
    case Request::Kind::kTrialLeave:
    case Request::Kind::kTrialRejoin: return "trial press";
    case Request::Kind::kSeedYes: return "seed yes";
    default: return "other request";
    }
}

void Act(const Request& r) {
    const Part part(ActName(r.kind));
    switch (r.kind) {   // (the player's own from here on: the chat line of the launcher's request is not for it)
    case Request::Kind::kHost:
    case Request::Kind::kJoin:
    case Request::Kind::kJoinUnsaved:
    case Request::Kind::kSteam:
    case Request::Kind::kLeave:
    case Request::Kind::kToTitle: g_request_outcome.Forget(); break;
    default: break;
    }
    switch (r.kind) {
    case Request::Kind::kReportOpen:   // design-ingame-bug-report-0153
        g_report_used = true;
        g_report_ms = NowMs();
        ReportDesk().Clear();
        break;
    case Request::Kind::kReportSend: ReportSend(); break;
    case Request::Kind::kReportCancel:
        ReportDrop();
        ReportDesk().Clear();
        if (r.text == "close") WantClose();
        break;
    case Request::Kind::kSteam: SteamAnswer(r.text); break;
    case Request::Kind::kHost: Host(); break;
    case Request::Kind::kJoin: Join(r.text); break;
    case Request::Kind::kJoinUnsaved:   // (its save was refused, and the player goes without)
        if (g_unsaved) {
            const Unsaved u = std::move(*g_unsaved);
            LOG_INFO(Core, "coop: multiplayer tab: join: without saving first, the player's choice");
            g_save_done = true;
            Join(u.text, false, u.asker);
            g_save_done = false;
        }
        break;
    case Request::Kind::kStaySaving:   // (No to Join without saving?)
        LOG_INFO(Core, "coop: multiplayer tab: join: the player stays: nothing joined, the next Join asks the save again");
        g_unsaved.reset();
        RefreshSession(true);
        break;
    case Request::Kind::kLeave: Leave(LeaveWalks()); break;
    case Request::Kind::kToTitle:
        if (CoopSave::PlaysCoopSave()) Leave(true);   // (what is left of that session's tries goes too)
        break;
    case Request::Kind::kSave: Save(); break;
    case Request::Kind::kLook: {
        Save();
        const auto note = ChooseLook(r.text);
        g_menu.SetNote(note);
        g_menu.SetLook(CoopLook::Shown());   // (the Customize page shows the tunic chosen here)
        break;
    }
    case Request::Kind::kLookParts: g_menu.SetNote(ChooseLookParts(g_menu.look())); break;
    case Request::Kind::kModel: g_menu.SetNote(ChooseModel(r.text)); break;   // (design-custom-models-0145 phase 2)
    case Request::Kind::kRestart: WantRestart(); break;
    case Request::Kind::kPaste:
        // Into the field that asked only: the text comes a moment later (PasteThen, on Tick), and a field the
        // player moved to meanwhile (another row or page) does not get it.
        PasteThen([page = g_menu.page(), row = g_menu.selected(), typing = g_menu.typing()](std::optional<std::string> clip) {
            if (g_menu.page() != page || g_menu.selected() != row || g_menu.typing() != typing) {
                LOG_INFO(Core, "coop: multiplayer tab: a paste came after the field changed: not used");
                return;
            }
            g_menu.Paste(clip.value_or(std::string()));
            if (!clip) {   // (said, not a silent nothing: what is missing, and the ways that still work)
                g_menu.SetNote({kClipboardUnread});
                LOG_INFO(Core, "coop: multiplayer tab: a paste found no clipboard to read");
            }
        });
        break;
    case Request::Kind::kCopyInvite: {
        // fix-copy-code-wrong-0143: the code the row shows (SessionNow's s.code = ShareCode: the relay's room or join
        // code first), as the automatic copy and the pause page's row. It took the invite code alone: with a relay
        // code on the row, another code than the one shown went to the clipboard, every time.
        g_lan_lines.clear();
        const HosCoopStatus st = Status();
        // (design-steam-relay-0144 phase 2: the Code row's own code, not the Steam code, which has its row)
        Copy(ShareCode(st, true, false), ShareWords(st, false), ShareCode(st, false, false));
        break;
    }
    case Request::Kind::kCopySteam: {   // (the Steam code row: the code, with the join password after it)
        g_lan_lines.clear();
        const HosCoopStatus st = Status();
        const std::string steam(st.steam_code, strnlen(st.steam_code, sizeof st.steam_code));
        if (steam.empty()) break;
        Copy(CoopTitleMenu::HostShareText({}, {}, {}, std::string_view(st.password, strnlen(st.password, sizeof st.password)),
                                          true, steam),
             "Steam code", steam);
        break;
    }
    case Request::Kind::kCopyAnswer: Copy(Status().answer, "answer code"); break;
    case Request::Kind::kPasteAnswer: PasteAnswer(); break;
    case Request::Kind::kCopyLan: CopyLan(false); break;
    case Request::Kind::kCopyVpn: CopyLan(true); break;
    case Request::Kind::kCopyHvSetup: Copy(CoopHvSetupGame::CopyLine(), "Heroes vs Villains setup"); break;
    case Request::Kind::kController: CycleInput(true); break;
    case Request::Kind::kKeyboard: CycleInput(false); break;
    case Request::Kind::kSaveSet:   // (Navi) solo or multiplayer saves (coop_save.h)
        g_menu.SetNote({CoopSave::ChooseSaveSet(r.text == "multiplayer")});
        g_menu.SetSaveSet(CoopSave::MultiplayerSaves());
        break;
    case Request::Kind::kSetPassword: {   // (the host's new join password, typed on the Host page: never logged)
        std::string why;
        const bool taken = TakeJoinPassword(r.text, &why);
        LOG_INFO(Core, "coop: multiplayer tab: host: a new join password typed: {}", taken ? "handed to the host" : "not taken: " + why);
        if (taken) {
            g_menu.SetNote({"New join password: players who join from now on need it."});
        } else {
            g_menu.SetNote({"The join password was not changed.", why});
        }
        RefreshSession(true);
        break;
    }
    case Request::Kind::kAllow:
    case Request::Kind::kDeny: {   // (as the chat's /allow and /deny: the oldest asking; the chat says what came of it)
        const bool allow = r.kind == Request::Kind::kAllow;
        const bool sent = CoopHook::SendChat(allow ? "/allow" : "/deny");
        LOG_INFO(Core, "coop: multiplayer tab: host: {} the player asking to join{}", allow ? "let in" : "turned away",
                 sent ? "" : " (not sent)");
        g_menu.SetNote({!sent  ? std::string("Not sent: co-op is not connected.")
                        : allow ? "Letting " + r.text + " in."
                                : r.text + " was turned away."});
        RefreshSession(true);
        break;
    }
    case Request::Kind::kChat: {   // (a host row of Co-op settings: its chat command, one path with the chat box)
        const bool sent = CoopHook::SendChat(r.text);
        LOG_INFO(Core, "coop: multiplayer tab: host rule {}{}", r.text, sent ? "" : " (not sent)");
        Save();   // (PvP's choice is the next Host's too)
        g_menu.SetNote({sent ? std::string("Sent: the chat says what changed.") : std::string("Not sent: co-op is not connected.")});
        RefreshSession(true);
        break;
    }
    case Request::Kind::kRefreshFound:   // (the Find page's list asked again: the relay's rooms, or this network's games)
        if (g_menu.find_steam()) {   // (the Steam friends: asked again; design-steam-relay-0144 phase 2)
            SteamFriends().AskNow();
        } else if (g_native && g_menu.title()) {   // (the title's list: every kind; All: the friends' too)
            if (g_menu.section() == CoopPauseMenu::Section::kAll) SteamFriends().AskNow();
            CoopRoomList::AskNow();
            CoopLanNet::Forget();
        } else if (g_menu.find_online()) {
            CoopRoomList::AskNow();
        } else {
            CoopLanNet::Forget();
        }
        break;
    case Request::Kind::kDifficulty: {   // the host's choice, for everyone (the chat says it once the server has); with
                                         // no session, the next lobby's (HostStart gives it to the server)
        const auto choice = CoopDifficulty::ParseChoice(r.text);
        const bool live = choice && CoopDifficulty::Set(*choice);
        const bool lobby = choice && !live && CoopDifficulty::SetNextLobby(*choice);
        if (!live && !lobby) {
            g_menu.SetNote({"Only the host can change the difficulty, while hosting."});
        }
        LOG_INFO(Core, "coop: multiplayer tab: difficulty {}", live ? "asked" : lobby ? "kept for the next lobby" : "refused");
        g_next_session_ms = 0;   // (the rows show the kept one at the next refresh)
        break;
    }
    case Request::Kind::kCharAges: {   // "on", "off", "child=N" or "adult=N" (coop_char_ages.h)
        if (r.text == "on" || r.text == "off") {
            CoopCharAges::SetOn(r.text == "on");
        } else if (const bool child = r.text.rfind("child=", 0) == 0; child || r.text.rfind("adult=", 0) == 0) {
            CoopCharAges::SetPick(child, std::atoi(r.text.c_str() + 6));
        }
        FeedCharacterAges();
        break;
    }
    case Request::Kind::kSeedYes:   // (seed gate: build the host's seed, or the randomizer off, then close)
        SeedYes();
        break;
    case Request::Kind::kSeedOk:   // (the done page's Okay: Tick closes the game, out of g_mutex)
        LOG_INFO(Core, "coop: seed gate: okay: the game closes");
        g_seed_close = true;
        break;
    case Request::Kind::kSeedNo:
        LOG_INFO(Core, "coop: seed gate: no: the offer is dropped");
        g_seed.reset();
        g_seed_run.reset();
        break;
    case Request::Kind::kResync:   // (G2b) a guest's Resync from host: the host's save again (the chat says how it goes)
        // (row 620: the note only when the ask was taken; otherwise the chat says why, with no claim it was asked)
        if (CoopSave::RequestResync()) g_menu.SetNote({"Asked the host for their save again."});
        break;
    case Request::Kind::kNewerSave:   // "take <id>" / "keep <id>" / "ask" (the chat says what follows)
        if (r.text == "ask") CoopSave::AskNewerSaveAgain();
        if (r.text.size() > 5) CoopSave::AnswerNewerSave(r.text.substr(5), r.text.starts_with("take "));
        break;
    case Request::Kind::kRaceStart:   // the race clock: taken at the hook's next frame
        CoopRaceClock::RequestStart();
        g_menu.SetNote({"Race: close this menu, then 3, 2, 1."});
        break;
    case Request::Kind::kRaceStop:
        CoopRaceClock::RequestStop();
        break;
    case Request::Kind::kRaceGoal:
        CoopRaceClock::SetGoal(static_cast<CoopRaceClock::Goal>(r.text.empty() ? 0 : (r.text[0] - '0') % 3));
        break;
    case Request::Kind::kTrialStart:   // design-rogue-core P1b: the module says each step in the chat
        CoopRogueModule::MenuStart();
        g_menu.SetNote({"Trial of Courage: close this menu to save, then the title screen."});
        break;
    case Request::Kind::kTrialWeek:
        CoopRogueModule::MenuStart(true);
        g_menu.SetNote({"Trial of Courage: close this menu to save, then the title screen."});
        break;
    case Request::Kind::kTrialAgain:   // design-rogue-core P1c
        CoopRogueModule::MenuAgain();
        g_menu.SetNote({"Trial of Courage: again."});
        break;
    case Request::Kind::kTrialEnd:
        CoopRogueModule::MenuEnd();
        g_menu.SetNote({"Trial of Courage: back to your story file."});
        break;
    case Request::Kind::kTrialLeave:   // design-trial-guest-page-0145 P2: a guest's Leave run / Back
        CoopRogueModule::MenuLeave();
        g_menu.SetNote({"Trial of Courage: back to your story file."});
        break;
    case Request::Kind::kTrialRejoin:
        CoopRogueModule::MenuRejoin();
        g_menu.SetNote({"Trial of Courage: saving, then the title screen."});
        break;
    case Request::Kind::kOpenRando:   // design-rando-settings-menu-0143 phase 5 (Q4): the Mods tab, the randomizer's page
        // (no jump between tabs from here: the design's fallback. The Mods tab is put on the randomizer's page, so R
        // lands there, and the note says where)
        CoopModsTab::OpenRandomizer();
        g_menu.SetNote({"Randomizer settings: the Mods tab (R), OoT Remake Randomizer."});
        break;
    case Request::Kind::kUnstuck:   // design-unstuck-row-0143: the hook's /unstuck; it moves Link once the menu is closed
        if (CoopHook::SendChat("/unstuck")) g_menu.SetNote({"Close the menu to use Unstuck"});
        break;
    case Request::Kind::kOpenLobby:   // (G2b) Players / "NAME asks to join": the Lobby tab
        // (G3a: on the - menu's Multiplayer tab the Lobby tab is shown, its Let in view for an asker; elsewhere (the
        // Squadala window, Longshot's menu) the page says where it is)
        if (CoopPauseTab::ShowLobby(r.text == "let-in")) break;
        g_menu.SetNote({r.text == "let-in" ? std::string("Let them in or refuse them: the Lobby tab (L / R), Let in.")
                                           : std::string("Who is in your game: the Lobby tab (L / R).")});
        break;
    case Request::Kind::kLocalStart:   // (the Local co-op page's Start: this PC's other games, into this game's session)
        LocalAsked(r.text);
        break;
    case Request::Kind::kNgPlus: {   // (Navi) New Game+ (coop_ngplus.h)
        CoopNgPlus::SetLevel(std::atoi(r.text.c_str()));
        g_menu.SetNgPlus(CoopNgPlus::Level(), CoopNgPlus::Unlocked(), CoopNgPlus::Hearts());
        const std::string where = CoopNgPlus::WhereLine(CoopNgPlus::Here(), CoopNgPlus::Level());
        g_menu.SetNote({CoopNgPlus::Level() == 0 ? std::string("New Game+ off.")
                        : !where.empty()         ? where   // (our level does not count in this session)
                                                 : "New Game+ " + std::to_string(CoopNgPlus::Level()) +
                                                       ": start a new file to play it (your hearts carry over)."});
        break;
    }
    }
}

// The requests a press left, carried out (one can lead to another: a typed name ended, then saved).
void Settle() {
    for (int i = 0; i < 4; ++i) {
        const auto r = g_menu.TakeRequest();
        if (!r) {
            return;
        }
        Act(*r);
    }
}

void ShowTab() {
    g_shown = true;
    g_shown_any = true;
    // (the files, the saves, a controller or microphone plugged in while the menu was closed: read by MenuStep before
    // g_mutex, row 236; live only when none was)
    const Opening o = g_opening != nullptr ? *g_opening : GatherOpening();
    OpenRows(o);
    g_menu.SetRandoShortcut(CoopModsTab::Available() && CoopModsRuntime::Rando() != nullptr);   // (phase 5, Q4)
    const std::string last = CoopTitleMenu::LastInvite(o.coop, g_start_line);
    g_menu.SetRejoin(CoopTitleMenu::IniGet(o.coop, "last_host").value_or(""), last);
    RefreshSession(true);
}

}  // namespace

// Nucleus's "Join a game on this network" (tools/nucleus/OoTCoop.js): coop.ini's join_lan ("first", or a host's
// name) and no server: at the start the games on this network are listened for, and the first that can be joined (or
// that host's) is joined, with no password (a host lets its own network in). None in kLanJoinMs: said, and the player
// picks one in Browse games. g_mutex.
std::string g_lan_join;            // what to join, "" none (or done)
std::uint64_t g_lan_join_since = 0;
constexpr std::uint64_t kLanJoinMs = 60000;

void LanJoinStep(std::uint64_t now) {
    if (g_lan_join.empty()) return;
    if (g_lan_join_since == 0) {
        g_lan_join_since = now;
        LOG_INFO(Core, "coop: multiplayer tab: join_lan: listening for a game on this network to join ({})",
                 g_lan_join == "first" ? std::string("the first that can be joined") : "the host " + g_lan_join);
    }
    if (const HosCoopStatus st = Status(); st.state != HOS_COOP_IDLE && st.state != HOS_COOP_FAILED) {
        g_lan_join.clear();   // (a session already: the player's own)
        return;
    }
    CoopLanNet::Look(true, now);
    if (const auto pick = CoopLan::PickToJoin(CoopLanNet::Games(now), g_lan_join, coop::protocol::kProtocolVersion)) {
        LOG_INFO(Core, "coop: multiplayer tab: join_lan: joining {}'s game on this network ({} ms after the start)",
                 pick->game.name, now - g_lan_join_since);
        g_lan_join.clear();
        CoopLanNet::Look(false, now);
        // (the files' settings first, the player's name above all: the menu's own are its defaults until it opens,
        // and a join as "Player" was refused, the host's own name, a test run 2026-11-20; as auto-rejoin does)
        ShowFiles(ReadOptions());
        const std::string line = pick->address + ":" + std::to_string(pick->game.port);
        if (!Join(line)) LOG_INFO(Core, "coop: multiplayer tab: join_lan: the join did not start");
        return;
    }
    if (now - g_lan_join_since > kLanJoinMs) {
        LOG_INFO(Core, "coop: multiplayer tab: join_lan: no game found on this network in {} s",
                 kLanJoinMs / 1000);
        g_lan_join.clear();
        CoopLanNet::Look(false, now);
        g_menu.SetNote({"No game found on this network. Pick one in Browse games, or host one."});
    }
}

// Local co-op (the kit's Start Squadala with 2 to 4 players on this PC, scripts\local-coop.ps1): game 1 hosts the
// session itself at its start, on the port and with the password the launcher gave in OOT_COOP_LOCAL_HOST
// (CoopHostMenu::kLocalHostEnv), as the Multiplayer page's Host does: a private game, no relay, router port or
// invite, the listener on 127.0.0.1 only (Menu::LoopbackNextHost: this host alone). The other games of this PC join it from their coop.ini. The
// host is this game: when it closes, the others get the usual "the host left". Nothing is pressed on the title (the
// players load their saves themselves). g_mutex.
std::optional<std::pair<std::uint16_t, std::string>> g_local_host;

void LocalHostStep() {
    if (!g_local_host) return;
    const auto [port, password] = *g_local_host;
    g_local_host.reset();
    if (Busy()) {
        LOG_INFO(Core, "coop: multiplayer tab: local co-op: co-op is on already in this game: not hosting");
        return;
    }
    ShowFiles(ReadOptions());   // (the files' settings, the player's name above all, as LanJoinStep)
    CoopTitleMenu::Options o = g_menu.options();
    o.host_port = port;
    o.password = password;
    o.public_game = false;
    o.friends_only = false;
    o.approve_joins = false;
    o.relay.clear();
    o.relay_key.clear();
    o.relay_room.clear();
    o.list_room = false;
    // (every game of this PC fits: the session is this PC's alone, and a player's own "Players when you host" of 2
    // left games 3 and 4 out)
    o.max_players = std::max(o.max_players, CoopPauseMenu::kLocalMost);
    LOG_INFO(Core, "coop: multiplayer tab: local co-op: this game hosts the session of this PC's games (port {}, "
                   "127.0.0.1 only)", port);
    CoopHookshot::HostMenu().LoopbackNextHost();   // (this host only: a later Host from the menu is a usual one)
    if (!Host(o, true, true)) LOG_WARNING(Core, "coop: multiplayer tab: local co-op: the host did not start");
}

// Local co-op from the game (the Local co-op page's Start, coop_local_start.h): this game hosts the session (as the
// launcher's game 1 does, LocalHostStep) and then runs the kit's launcher, which starts the games of players 2 to N
// that do not run into it. g_mutex, so no process, file or port work here (row 236): what it needs is read before
// (GatherLocal), and what it starts runs after (LocalOrder, LocalAct), as Gather and g_announce.
struct LocalRun {
    std::optional<int> ask;           // Start was pressed for so many games: taken at the next Follow (LocalStep)
    std::vector<int> ask_reshape;     // row R2: with Place's confirming press, the games it restarts
    int games = 0;                    // the local session's games, this one included (0: none in this game)
    CoopLocalStart::Session session;  // its port and password
    bool launch = false;              // the launcher runs once this game hosts
    bool restart = false;             // row 446: and closes this game and starts it again with its part's shape first
    bool waiting = false;             // its answer (CoopLocalStart::kResultFile) is awaited, since asked_ms
    std::uint64_t asked_ms = 0;
    // rows 557/562: the wait counts silence: heard_ms the launcher's last word (its start, or a new working= line in
    // the file, heard); late: the wait gave up on a launcher still running (or not watched), whose answer is still shown
    std::uint64_t heard_ms = 0;
    std::string heard;
    bool late = false;
    std::uint64_t counted_ms = 0;     // this PC's games last counted (every 2 s while the page shows)
    std::string note, problem;
    // row R2: the launcher's last answer asked these games to restart to fit their part (restart=): the page's next
    // Place press confirms them (CoopPauseMenu's local_reshape_); any later answer, or the page dropping it, clears it
    std::vector<int> confirm;
    std::vector<int> reshape;         // the launcher, once it runs, restarts these (-Reshape)
    CoopLocalStart::AutoPlace auto_place;   // row R2 [R1]: a game of the session dropped and came back
    // The controller and keyboard this game reads for the session (LocalAct, or the launcher's variables: Init): given
    // back to the player's saved ones once the session is over and no other game of this PC runs (LocalStep)
    std::optional<CoopInput::Setting> input;
};
LocalRun g_local;

// What LocalStep needs from outside, read before g_mutex (GatherLocal); nothing is read while none of it is wanted.
struct LocalOutside {
    bool offered = false;
    bool offered_known = false;     // offered was read (the tab shows): the menu keeps it for its previews
    bool counted = false;           // this PC's games were counted: running
    std::vector<int> running;
    bool asked = false;             // a Start waits: the session it would host
    CoopLocalStart::Session session;   // a session the running games keep (port 0: none), else a free port to make one on
    std::uint16_t free_port = 0;
    std::optional<std::string> result;   // the launcher's answer file, while it is awaited (or late)
    CoopLocalStart::Launcher launcher = CoopLocalStart::Launcher::kUnknown;   // its process, taken before the file
    std::optional<int> test_ask;         // (local-start.now)
};

// What LocalStep decided, carried out by LocalAct after g_mutex.
struct LocalOrder {
    bool pad = false;      // this game reads controller 1 and the keyboard
    std::optional<int> pad1;   // fix-local-pad-assign-0151: player 1's claimed controller (ParsePlayer1Pad), this run
    bool launch = false;   // the launcher runs, for `games` into `session`
    bool restart = false;  // row 446: -Restart (this game is closed and started again first, with its part's shape)
    std::vector<int> reshape;   // row R2: -Reshape (Place's confirmed restarts)
    bool input_back = false;    // the session is over: the player's own controller again (LocalRun::input)
    bool place_only = false;    // row R2 [R1]: -PlaceOnly, the auto move-only order: no waiting, no answer read
    int games = 0;
    CoopLocalStart::Session session;
};
LocalOrder g_local_order;

std::filesystem::path LocalRoot() {
    return CoopRuntime::GameDir() / "local-players";
}

// "2,3" for the log (row R2's -Reshape list)
std::string ReshapeText(const std::vector<int>& players) {
    std::string out;
    for (const int p : players) out += (out.empty() ? "" : ",") + std::to_string(p);
    return out;
}

// Row 446: this game was started alone (no shape, no local session from the kit): Start restarts it to fill its part.
bool LocalRestartWanted() {
    static const bool wanted =
        CoopLocalStart::RestartWanted(std::getenv("HOS_ASPECT"), std::getenv(CoopHostMenu::kLocalHostEnv));
    return wanted;
}

bool LocalOffered() {
    static const bool offered = CoopLocalStart::Offered(CoopFiles::FindKit(), CoopRuntime::GameDir(),
                                                                std::getenv(CoopLocalStart::kProfileEnv));
    return offered;
}

// (a test's trigger, LICHII_COOP_TEST_LOCAL=1 only: a file "local-start.now" in the game's folder holding N asks what
// the page's Start asks, and the page's state is counted and logged even with the page closed)
bool TestLocal() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_TEST_LOCAL");
        const bool set = v != nullptr && v[0] == '1';
        if (set) LOG_INFO(Core, "coop: multiplayer tab: test: local-start.now in {} asks Start (local co-op)",
                          CoopRuntime::GameDir().string());
        return set;
    }();
    return on;
}

// The Local co-op page's Start: taken at the next Follow. g_mutex.
void LocalAsked(std::string_view text) {
    CoopLocalStart::Ask a = CoopLocalStart::ParseAsk(text);
    g_local.ask = a.games;
    g_local.ask_reshape = std::move(a.reshape);
}

// Not under g_mutex (Tick's thread, before LocalStep).
LocalOutside GatherLocal(std::uint64_t now) {
    LocalOutside o;
    const std::filesystem::path game = CoopRuntime::GameDir();
    if (TestLocal()) {
        const std::filesystem::path asked = game / "local-start.now";
        const std::string n = ReadText(asked);
        std::error_code ec;
        if (!n.empty() && std::filesystem::remove(asked, ec)) o.test_ask = std::atoi(n.c_str());
    }
    bool waiting = false;
    bool tab = false;
    {
        MenuLock lock(__func__);
        tab = g_shown || g_native;
        o.asked = g_local.ask || o.test_ask;
        waiting = g_local.waiting || g_local.late;
        const bool shown = (g_shown || g_native) && g_menu.page() == CoopPauseMenu::Page::kLocal;
        o.counted = (shown || TestLocal()) && (o.asked || g_local.counted_ms == 0 || now - g_local.counted_ms >= 2000);
        // (the local session is over: counted until the others are closed, so this game's controller is its own again)
        if (g_local.games == 0 && g_local.input && now - g_local.counted_ms >= 2000) o.counted = true;
    }
    if (waiting) {
        // (the process first: one seen ended had written all it ever will, so no answer in the file then is none)
        o.launcher = CoopLocalStart::LastLauncher();
        o.result = ReadText(LocalRoot() / CoopLocalStart::kResultFile);
    }
    // (read while the tab shows, as the title's Local co-op page reads it: the - menu's tree previews the Local co-op
    // page from its first page, where the games are not counted, and needs it known there; LocalStep keeps it)
    if (tab || o.asked || o.counted) o.offered = LocalOffered(), o.offered_known = true;
    if (!o.asked && !o.counted) return o;
    if (!o.offered) return o;
    const char* profile = std::getenv(CoopLocalStart::kProfileEnv);   // (v4: the players are profiles)
    o.running = CoopLocalStart::RunningPlayers(game, profile);
    if (!o.asked) return o;
    // (this game was closed and started again while the others ran: they keep their session, so this game hosts that
    // one again and they can join it again; else a new one)
    for (const int p : o.running) {
        const auto old = CoopLocalStart::SessionOf(ReadText(CoopLocalStart::PlayerCoopIni(game, profile, p)));
        if (old && CoopLocalStart::PortFree(old->port)) {
            o.session = *old;
            break;
        }
    }
    if (o.session.port == 0) o.free_port = CoopLocalStart::FreePort();
    return o;
}

void LocalStart(int games, std::vector<int> reshape, const LocalOutside& o) {
    games = std::clamp(games, CoopPauseMenu::kLocalFewest, CoopPauseMenu::kLocalMost);
    g_local.confirm.clear();   // (row R2: a press answers the ask, or drops it: the next answer asks again)
    if (!o.offered) {
        g_local.note = "This game cannot start the others.";
        return;
    }
    const bool ours = g_local.games > 0 && g_doing == "hosting";
    if (!ours) {
        if (Busy()) {
            g_local.note = "Leave this game first.";
            return;
        }
        CoopLocalStart::Session s = o.session;
        if (s.port == 0 && o.free_port != 0) {
            s.port = o.free_port;
            const auto wall = static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
            s.password = CoopLocalStart::NewPassword(
                NowMs() ^ wall ^ (static_cast<std::uint64_t>(CoopLocalStart::ThisPid()) << 32));
        }
        if (s.port == 0) {
            g_local.note = "No free port on this PC for the session.";
            LOG_WARNING(Core, "coop: multiplayer tab: local co-op: no free UDP port from {}", CoopLocalStart::kFirstPort);
            return;
        }
        g_local.session = s;
        g_local_host = std::make_pair(s.port, s.password);   // (LocalHostStep hosts it at the next Follow)
        g_local_order.pad = true;
    }
    // (row 446: this game still hosts first, so a restart that fails leaves it hosting and the others join it as before)
    g_local.restart = !ours && LocalRestartWanted();
    // (row R2: only into this game's own session; with kReshapeAsk off the kit's ask stays an ask)
    g_local.reshape = ours && CoopLocalStart::kReshapeAsk ? std::move(reshape) : std::vector<int>{};
    g_local.games = games;
    g_local.launch = true;
    g_local.note.clear();
    g_local.problem.clear();
    LOG_INFO(Core, "coop: multiplayer tab: local co-op: {} games on this PC asked ({}{}{}{})", games,
             ours ? "this game hosts them already" : "this game hosts them first",
             g_local.restart ? "; then it restarts to fill its part of the screen" : "",
             g_local.reshape.empty() ? "" : "; restart to fit, confirmed: ", ReshapeText(g_local.reshape));
}

// Each Follow: a Start taken, the launcher ordered once this game hosts, its answer read, and this PC's games counted
// for the page. g_mutex; `o` was read before it.
void LocalStep(std::uint64_t now, const LocalOutside& o) {
    if (o.test_ask) {
        LOG_INFO(Core, "coop: multiplayer tab: test: Start asked for {} games (local-start.now)", *o.test_ask);
        LocalAsked(std::to_string(*o.test_ask));
    }
    if (g_local.games > 0 && !g_local_host) {
        const HosCoopStatus st = Status();
        const bool hosting = g_doing == "hosting" && st.state != HOS_COOP_IDLE && st.state != HOS_COOP_FAILED;
        if (g_local.launch && hosting && st.state == HOS_COOP_HOSTING) {
            g_local.launch = false;
            g_local.waiting = true;   // (LocalAct: not, when the launcher does not start)
            g_local.asked_ms = now;
            g_local.heard_ms = now;
            g_local.heard.clear();
            g_local.late = false;
            g_local_order.launch = true;
            g_local_order.restart = std::exchange(g_local.restart, false);
            g_local_order.reshape = std::exchange(g_local.reshape, {});
            g_local_order.games = g_local.games;
            g_local_order.session = g_local.session;
        } else if (!hosting && !g_local.waiting) {   // (the host did not start, or was stopped: no local session)
            if (g_local.launch) g_local.note = "This game could not host: see Host a game.";
            g_local.games = 0;
            g_local.launch = false;
            g_local.restart = false;
            g_local.reshape.clear();
            g_local.confirm.clear();
            g_local.auto_place.Reset();
        }
        // Row R2 [R1]: a game of this session dropped and came back (Longshot's own restart brings it back at the place
        // its builder started it with, maybe over another game's part): the launcher moves the running windows into
        // their parts again, nothing else (-PlaceOnly: no start, no restart, no answer; the page is not touched). The
        // session's count, not this PC's: the kit's running games are builders, which outlive that restart. Longshot v4
        // only (a v3 game comes back through the kit, placed).
        static const bool v4 = [] {
            const char* p = std::getenv(CoopLocalStart::kProfileEnv);
            return p != nullptr && *p != 0;
        }();
        if (CoopLocalStart::kAutoPlace && v4 && hosting && g_local.games > 0) {
            const bool allowed = !g_local.launch && !g_local.waiting && !g_local.late && g_local.confirm.empty() &&
                                 !g_local_order.launch;
            if (g_local.auto_place.Step(now, static_cast<int>(st.players), allowed)) {
                g_local_order.launch = true;
                g_local_order.place_only = true;
                g_local_order.games = g_local.games;
                g_local_order.session = g_local.session;
                LOG_INFO(Core, "coop: multiplayer tab: local co-op: auto place after a game came back ({} players in)",
                         st.players);
            }
        }
    }
    if ((g_local.waiting || g_local.late) && o.result) {
        // fix-local-pad-assign-0151: the controller the launcher claimed for player 1 (in its working lines and its
        // answer): this game reads it, not the "controller 1" it took at the ask, which may be another player's pad
        if (const auto p1 = CoopLocalStart::ParsePlayer1Pad(*o.result)) g_local_order.pad1 = *p1;
        if (const auto r = CoopLocalStart::ParseResult(*o.result)) {
            if (g_local.late) {
                LOG_INFO(Core, "coop: multiplayer tab: local co-op: the launcher answered late, {} s after it was asked",
                         (now - g_local.asked_ms) / 1000);
            }
            g_local.waiting = false;
            g_local.late = false;
            g_local.note = CoopLocalStart::ResultNote(*r);
            const std::string help = CoopLocalStart::ResultHelp(*r);
            g_local.problem = r->problem.empty() || help.empty() ? r->problem + help : r->problem + " " + help;
            g_local.confirm = r->restart;   // (row R2: Place's next press confirms it; none: an earlier ask is gone)
            LOG_INFO(Core, "coop: multiplayer tab: local co-op: launcher: {} started, {} ran already, {} did not start; "
                           "restart asked [{}], restarted [{}], lost [{}], not refit [{}]{}{}",
                     r->started.size(), r->running.size(), r->failed.size(), ReshapeText(r->restart),
                     ReshapeText(r->restarted), ReshapeText(r->lost), ReshapeText(r->notrefit),
                     r->problem.empty() ? "" : ": ", r->problem);
        } else if (g_local.waiting) {
            // (rows 557/562: a new word from the launcher restarts the silence, and the page shows it)
            if (*o.result != g_local.heard) {
                g_local.heard = *o.result;
                g_local.heard_ms = now;
                if (const auto w = CoopLocalStart::ParseWorking(*o.result); w && !w->empty()) {
                    if (g_local.note != *w) LOG_INFO(Core, "coop: multiplayer tab: local co-op: launcher: {}", *w);
                    g_local.note = *w;
                }
            }
            switch (CoopLocalStart::WaitVerdict(now, g_local.heard_ms, o.launcher)) {
            case CoopLocalStart::Waited::kWait: break;
            case CoopLocalStart::Waited::kGone:
                g_local.waiting = false;
                g_local.note = "The launcher did not answer.";
                LOG_WARNING(Core, "coop: multiplayer tab: local co-op: the launcher ended with no answer, {} s after it "
                                  "was asked (see the kit's logs\\local-coop-start.log)",
                            (now - g_local.asked_ms) / 1000);
                break;
            case CoopLocalStart::Waited::kSilent:
                g_local.waiting = false;
                g_local.late = true;
                g_local.note = "No word from the launcher yet.";
                LOG_WARNING(Core, "coop: multiplayer tab: local co-op: no word from the launcher in {} s (its process: {}); "
                                  "a later answer is still shown",
                            (now - g_local.heard_ms) / 1000,
                            o.launcher == CoopLocalStart::Launcher::kRunning ? "runs" : "not watched");
                break;
            }
        } else if (o.launcher == CoopLocalStart::Launcher::kEnded ||
                   now - g_local.heard_ms > CoopLocalStart::kHungMs + CoopLocalStart::kAnswerMs) {
            g_local.late = false;   // (late: it ended with no answer after all, or never will: stop reading)
            LOG_WARNING(Core, "coop: multiplayer tab: local co-op: the launcher never answered");
        }
    }
    if (g_local.ask && o.asked) {   // (one pressed since GatherLocal waits for the next Follow)
        LocalStart(*std::exchange(g_local.ask, std::nullopt), std::exchange(g_local.ask_reshape, {}), o);
    }
    if (o.counted && g_local.games == 0 && g_local.input && o.running.empty()) g_local_order.input_back = true;
    if (!o.counted) {
        // (not counted: the menu stands on another page; its previews of the Local co-op page still need offered)
        if (o.offered_known) {   // (an extra game too: its own notes, not the by-hand steps or "Leave game first")
            const int p = CoopLocalStart::ThisPlayer(CoopRuntime::GameDir(), std::getenv(CoopLocalStart::kProfileEnv));
            g_menu.SetLocalKnown(p >= CoopPauseMenu::kLocalFewest ? p : 0, o.offered);
        }
        return;
    }
    g_local.counted_ms = now;
    CoopPauseMenu::LocalGames l;
    const int player = CoopLocalStart::ThisPlayer(CoopRuntime::GameDir(), std::getenv(CoopLocalStart::kProfileEnv));
    l.player = player >= CoopPauseMenu::kLocalFewest ? player : 0;
    l.offered = l.player == 0 && o.offered;
    l.asked = g_local.games;
    if (l.offered) {
        int running = 1;   // (this game; then the others of this session's count)
        for (const int p : o.running) {
            if (g_local.games == 0 || p <= g_local.games) ++running;
        }
        l.running = running;
    }
    if (g_local.games > 0) l.joined = std::max(1, static_cast<int>(Status().players));
    l.starting = g_local.launch || g_local.waiting;
    l.restart = l.offered && g_local.games == 0 && LocalRestartWanted();
    l.note = g_local.note;
    l.problem = g_local.problem;
    l.confirm = g_local.confirm;
    if (TestLocal() && !(l == g_menu.local())) {
        LOG_INFO(Core, "coop: multiplayer tab: test: local page: asked {} running {} joined {} starting {} note '{}' "
                       "problem '{}'", l.asked, l.running, l.joined, l.starting, l.note, l.problem);
    }
    g_menu.SetLocal(std::move(l));
    // (row R2: the page dropped the ask (Back, or another Layout, Picture or count): so does the module, and the auto
    // move-only order may run again)
    if (!g_local.confirm.empty() && g_menu.local().confirm == g_local.confirm && !g_menu.local_reshape() &&
        !g_local.ask) {
        g_local.confirm.clear();
    }
}

// Not under g_mutex (Tick's thread, after LocalStep): what it ordered.
void LocalAct(const LocalOrder& order) {
    if (order.input_back) {
        MenuLock lock(__func__);
        if (const auto given = std::exchange(g_local.input, std::nullopt)) {
            const std::string options = CoopTitle::ReadKitOptions();
            const auto saved = CoopInput::FromValues(
                CoopTitleMenu::IniGet(options, "LICHII_COOP_PAD").value_or(""),
                CoopTitleMenu::IniGet(options, "LICHII_COOP_KEYBOARD").value_or(""), nullptr);
            if (const auto s = CoopInput::AfterLocal(CoopInput::Current(), *given, saved)) {
                CoopInput::Apply(*s);
                InputRows();
                LOG_INFO(Core, "coop: multiplayer tab: local co-op: over: this game reads controller {}, keyboard {} again",
                         CoopInput::PadValue(s->pad), CoopInput::KeyboardValue(s->keyboard));
            }
        }
    }
    const CoopInput::Setting input_before = CoopInput::Current();
    // This game is player 1: controller 1 and the keyboard, for this run (its own choice kept when it made one; with
    // every controller, the other players' pads moved this Link too)
    if (order.pad && CoopInput::Current().pad == CoopInput::kAuto) {
        CoopInput::Apply({1, CoopInput::Keyboard::Focus});
        LOG_INFO(Core, "coop: multiplayer tab: local co-op: this game reads controller 1 and the keyboard (this run)");
    }
    // fix-local-pad-assign-0151: the setup window's controller for player 1, as the launcher claimed it on this PC's
    // shared pad numbers (local-coop.ps1 Lock-KitLocalPads): the other games were given the other numbers, so this game
    // reads its own, and the keyboard with the window in front (player 1's). For this run; nothing saved.
    if (order.pad1 && CoopInput::Current().pad != *order.pad1) {
        CoopInput::Setting s = CoopInput::Current();
        s.pad = *order.pad1;
        if (s.keyboard == CoopInput::Keyboard::Off) s.keyboard = CoopInput::Keyboard::Focus;
        CoopInput::Apply(s);
        LOG_INFO(Core, "coop: multiplayer tab: local co-op: this game reads {} (player 1's in the setup window, this run)",
                 s.pad == CoopInput::kNone ? std::string("no controller, the keyboard and mouse")
                                           : "controller " + std::to_string(s.pad));
    }
    if (CoopInput::Current() != input_before) {
        MenuLock lock(__func__);
        g_local.input = CoopInput::Current();   // (given back when the session is over)
    }
    if (!order.launch) return;
    const auto kit = CoopFiles::FindKit();
    const std::filesystem::path exe = CoopLocalStart::ThisExe();
    std::string note;
    if (!kit || exe.empty()) {
        note = "The launcher was not found.";
    } else {
        std::error_code ec;
        std::filesystem::create_directories(LocalRoot(), ec);
        const std::filesystem::path result = LocalRoot() / CoopLocalStart::kResultFile;
        // (before the next GatherLocal, this thread's too; a move-only order writes none, and may not take one away)
        if (!order.place_only) std::filesystem::remove(result, ec);
        CoopLocalStart::LineFlags flags;
        flags.restart = order.restart;
        flags.reshape = order.reshape;
        flags.place_only = order.place_only;
        // (row R2 [C1]: inside this game's job the same line with -KeepHost: a launcher that may end with this game
        // never closes it; the kit then says game 1 was not refit)
        const CoopLocalStart::LauncherLines lines =
            CoopLocalStart::Lines(*kit, exe, order.games, order.session, CoopLocalStart::ThisPid(), result, flags);
        if (!CoopLocalStart::Launch(lines.line, lines.in_job)) {
            note = "The launcher did not start.";
            LOG_WARNING(Core, "coop: multiplayer tab: local co-op: powershell did not start (kit {})",
                        CoopFiles::Utf8Path(*kit));
        }
    }
    if (order.place_only) {   // (row R2 [R1]: the page's note, problem and ask are never touched by it)
        if (note.empty()) LOG_INFO(Core, "coop: multiplayer tab: local co-op: the launcher moves the windows only");
        return;
    }
    if (note.empty()) {
        LOG_INFO(Core, "coop: multiplayer tab: local co-op: the launcher starts the games of players 2 to {} that do "
                       "not run (port {}){}", order.games, order.session.port,
                 order.restart ? "; it restarts this game first with its part of the screen's shape (row 446)"
                 : !order.reshape.empty() ? "; it restarts the confirmed games to fit their part (row R2)"
                                          : "");
        // (no Field of view set here: row 325's 150% is undone, every game keeps its player's own)
        return;
    }
    MenuLock lock(__func__);
    g_local.waiting = false;
    g_local.late = false;
    g_local.note = note;
}

void Init(const CoopHook::Settings& start) {
    const bool coop_on = start.enabled();
    const char* local = std::getenv(CoopHostMenu::kLocalHostEnv);
    const std::string listed = local != nullptr && *local != 0 ? ReadText(LocalRoot() / "instances.txt") : std::string();
    MenuLock lock(__func__);
    g_coop_on = coop_on;
    if (coop_on) {
        g_start_line = CoopTitleMenu::StartJoinLine(start.server, start.port, start.password);
        g_start_local_port = CoopTitleMenu::ThisPcAddress(start.server) ? start.port : 0;
    }
    if (local != nullptr && *local != 0) {
        g_local_host = coop_on ? std::nullopt : CoopHostMenu::ParseTestHost(local);
        if (g_local_host) {   // (the launcher's game 1: its session is the page's, so Start missing games adds to it)
            g_local.session = {g_local_host->first, g_local_host->second};
            g_local.games = std::clamp(CoopLocalStart::GamesListed(listed),
                                       CoopPauseMenu::kLocalFewest, CoopPauseMenu::kLocalMost);
            g_local.input = CoopInput::Current();   // (the launcher's variables, taken before: UseInputSelect)
        }
        if (!g_local_host) {
            LOG_WARNING(Core, "coop: multiplayer tab: local co-op: {} {}: not hosting", CoopHostMenu::kLocalHostEnv,
                        coop_on ? "with a server in coop.ini" : "is not PORT:PASSWORD");
        }
    }
    if (!coop_on) {
        if (const auto want = CoopTitleMenu::IniGet(ReadText(CoopIni()), "join_lan"); want && !CoopTitleMenu::Trim(*want).empty()) {
            g_lan_join = std::string(CoopTitleMenu::Trim(*want));
        }
    }
    LOG_INFO(Core, "coop: multiplayer tab: ready (the first tab of Hookshot's menu: F1, or Home on a pad){}",
             coop_on ? "; co-op came with the game's start" : "");
}

// The Find a game page (the title's Join page's first row): while it shows, the games on this network or the relay's
// public rooms are heard and handed to it, as the pause menu's browser lists them. g_mutex.
bool g_finding = false;
void RefreshFound(std::uint64_t now) {
    const bool want = (g_shown || g_native) && (g_menu.page() == CoopPauseMenu::Page::kFind ||
                                                g_menu.page() == CoopPauseMenu::Page::kFindOptions);   // (P2: its options page keeps the list fresh)
    // design-lobby-sections-0144: the menu's one section value says which lists are heard; the title's All hears all
    // three (the friends' games first, word "Steam friend")
    using Section = CoopPauseMenu::Section;
    const Section section = g_menu.section();
    const bool title = g_native && g_menu.title();
    const bool all = title && section == Section::kAll;
    const bool steam = want && section == Section::kFriends;
    bool friends_shown = false;
    {
        static bool steam_looking = false;
        const bool look = steam || (want && all);
        if (look || steam_looking) {   // (no Steam friends list ever shown: nothing of it is touched)
            static const std::string found = CoopSteamLink::HelperProgram();
            const std::string program = CoopSteamLink::SteamAllowed() ? found : std::string();   // (steam-opt-in-0151)
            friends_shown = look && !program.empty();
            SteamFriends().Look(program, friends_shown);
            steam_looking = friends_shown;
        }
    }
    // (a game whose host is a Steam friend, named by the friend's Steam name; a public one joined with its room's
    // public password, none typed)
    const auto friend_games = [](const CoopSteamLink::FriendsList::Snapshot& heard) {
        const int mine = coop::protocol::kProtocolVersion;
        std::vector<CoopPauseMenu::Menu::Found> games;
        for (const CoopSteamLink::FriendGame& f : heard.games) {
            CoopPauseMenu::Menu::Found g;
            g.name = f.name + "'s game";
            g.players = f.protocol == mine ? std::string("Steam") : CoopI18n::Tr(CoopPauseTab::ListValue(0, 0, f.protocol, mine));
            g.join = f.code;
            g.joinable = f.protocol == mine;
            g.host = f.name;
            g.same_version = f.protocol == mine;
            g.why = g.joinable ? std::string() : CoopPauseTab::ListWhy(0, 0, f.protocol, mine);
            g.steam = true;
            g.is_public = f.kind == 'p' && !f.room.empty();
            g.steam_room = g.is_public ? f.room : std::string();
            games.push_back(std::move(g));
        }
        return games;
    };
    if (steam) {
        if (g_finding) CoopLanNet::Look(false, now), CoopRoomList::Look(CoopRoomList::Viewer::kMenu, false, now, {});
        g_finding = false;
        const CoopSteamLink::FriendsList::Snapshot heard = SteamFriends().Now();
        g_menu.SetFound(friend_games(heard), heard.state);
        return;
    }
    if (!want) {
        if (g_finding) CoopLanNet::Look(false, now), CoopRoomList::Look(CoopRoomList::Viewer::kMenu, false, now, {});
        g_finding = false;
        return;
    }
    g_finding = true;
    // (the title's list: All = every kind at once, the friends' first, then this network's; the overlay's: the one its
    // Section row says)
    const bool both = title;
    const bool online = section != Section::kNear;
    const bool near_heard = title ? all || section == Section::kNear : !online;
    const bool rooms_heard = title ? all || section == Section::kPublic : online;
    CoopLanNet::Look(near_heard, now);
    CoopRoomList::Look(CoopRoomList::Viewer::kMenu, rooms_heard, now, g_menu.options().relay);
    std::vector<CoopPauseMenu::Menu::Found> games;
    std::string state;
    const int mine = coop::protocol::kProtocolVersion;
    if (both) {
        // (All: a friend's public game once, as the friend's row: the relay's room of the same name left out; a Steam
        // FAIL is never said here, only in Friends)
        const auto lower = [](std::string s) {
            for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
            return s;
        };
        std::vector<std::string> friend_rooms;
        if (friends_shown) {
            games = friend_games(SteamFriends().Now());
            for (const auto& g : games) {
                if (!g.steam_room.empty()) friend_rooms.push_back(lower(g.steam_room));
            }
        }
        for (const CoopLan::Heard& h : near_heard ? CoopLanNet::Games(now) : std::vector<CoopLan::Heard>{}) {
            const bool full = h.game.max > 0 && h.game.players >= h.game.max;
            games.push_back({h.game.name + "'s game",
                             full && h.game.protocol == mine
                                 ? std::string("Full")
                                 : CoopPauseTab::ListValue(h.game.players, h.game.max, h.game.protocol, mine),
                             h.address, h.game.port, CoopLan::Joinable(h, mine), h.game.name, h.game.players,
                             h.game.max, h.game.protocol == mine, false, false,
                             CoopPauseTab::ListWhy(h.game.players, h.game.max, h.game.protocol, mine)});
        }
        for (const CoopRoomList::Room& r : rooms_heard ? CoopRoomList::Now().rooms : std::vector<CoopRoomList::Room>{}) {
            if (std::find(friend_rooms.begin(), friend_rooms.end(), lower(r.room)) != friend_rooms.end()) continue;
            const bool full = r.max > 0 && r.players >= r.max;
            // (another version: which one it runs, row fix-join-rows-blocked; the player's report read "Other version"
            // on every room as the list being broken)
            const std::string count = r.protocol != mine ? CoopI18n::Tr(CoopPauseTab::ListValue(r.players, r.max, r.protocol, mine))
                                      : full             ? CoopI18n::Tr("Full")
                                      : std::to_string(r.players) + "/" + std::to_string(r.max);
            games.push_back({CoopPauseTab::ListName(r.host, r.room), count, r.room, 0, CoopRoomList::Joinable(r, mine),
                             r.host, r.players, r.max, r.protocol == mine, r.is_public, true,
                             CoopPauseTab::ListWhy(r.players, r.max, r.protocol, mine)});
        }
        // (a run's screenshots, LICHII_COOP_TEST_TITLE_GAMES=1: three made-up rooms after the real ones, a public one,
        // one that asks a password and a full one, never joinable for real: their rooms are not on any relay)
        static const bool test_games = [] {
            const char* e = std::getenv("LICHII_COOP_TEST_TITLE_GAMES");
            return e != nullptr && std::string(e) == "1";
        }();
        if (test_games) {
            games.push_back({"forest-4821 (dauro)", "2/4", "test-forest-4821", 0, true, "dauro", 2, 4, true, true, true});
            games.push_back({"kokiri (Mido)", "3/4", "test-kokiri", 0, true, "Mido", 3, 4, true, false, true});
            games.push_back({"lost-woods (Link2)", CoopI18n::Tr("Full"), "test-lost-woods", 0, false, "Link2", 4, 4, true,
                             true, true});
        }
        g_menu.SetFound(std::move(games), {});
        return;
    }
    if (online) {
        const CoopRoomList::Snapshot rooms = CoopRoomList::Now();
        for (const CoopRoomList::Room& r : rooms.rooms) {
            // (the same words as the Lobby tab's and the pause tab's Public games: CoopRoomList::DetailText)
            games.push_back({CoopPauseTab::ListName(r.host, r.room), CoopI18n::Tr(CoopRoomList::DetailText(r, mine)),
                             r.room, 0, CoopRoomList::Joinable(r, mine), r.host, r.players, r.max, r.protocol == mine,
                             r.is_public, false, CoopPauseTab::ListWhy(r.players, r.max, r.protocol, mine)});
        }
        state = rooms.state.empty() ? std::string() : CoopI18n::Tr(rooms.state);
    } else {
        for (const CoopLan::Heard& h : CoopLanNet::Games(now)) {
            games.push_back({h.game.name + "'s game" + (h.game.room.empty() ? "" : " (" + h.game.room + ")"),
                             CoopPauseTab::ListValue(h.game.players, h.game.max, h.game.protocol, mine), h.address,
                             h.game.port, CoopLan::Joinable(h, mine), h.game.name, h.game.players, h.game.max,
                             h.game.protocol == mine, false, false,
                             CoopPauseTab::ListWhy(h.game.players, h.game.max, h.game.protocol, mine)});
        }
    }
    g_menu.SetFound(std::move(games), std::move(state));
}

namespace {
void RequestSays(std::uint64_t now);   // (below: the launcher's request, why it did not start)
void RequestNow(CoopSessionRequest::Action action, std::uint64_t now);
bool TrialReady();
void OpenTrialPage();
}  // namespace

// The follow-ups of the Multiplayer tab and the session (Tick, the game's main thread).
// Tick's thread only. What Follow needs from outside is gathered before g_mutex, and the LAN line is said after it.
static void FollowStep() {
    static std::uint64_t next_ms = 0, next_files_ms = 0;
    const std::uint64_t due = NowMs();
    std::optional<Outside> outside;
    LocalOutside local;
    if (due >= next_ms) {
        next_ms = due + 250;
        const bool files = due >= next_files_ms;
        if (files) next_files_ms = due + 5000;
        outside = Gather(files);
        local = GatherLocal(due);
        if (!g_request.Looked()) {   // (once, at the first update: this thread alone uses it)
            const bool local_game = ThisLocalSeat() || !CoopFiles::Env(CoopHostMenu::kLocalHostEnv).empty() ||
                                    !CoopFiles::Env("LICHII_COOP_LOCAL").empty();
            const std::string line = g_request.Look(CoopFiles::PlayerDir() / CoopSessionRequest::kFile,
                                                    static_cast<std::int64_t>(std::time(nullptr)), due, local_game);
            g_trial_asked = g_request.Trial();
            if (!line.empty()) LOG_INFO(Core, "coop: multiplayer tab: the launcher's request: {}", line);
        }
    }
    std::optional<CoopLan::Game> announce;
    LocalOrder order;
    std::uint64_t now = 0;
    bool trial_page = false;
    {
        MenuLock lock(__func__);
        {
            const Part part("clipboard");
            Delivered();   // (each frame: a finished copy or paste shows at once)
        }
        {
            const Part part("looked-up join");
            JoinLooked();  // (a Join's name lookup answered: the Join goes on)
        }
        if (!outside) {
            return;
        }
        g_outside = &*outside;
        now = NowMs();
        VoiceStatusRows();   // (row 229: a microphone found silent while the page shows says so there)
        {
            const Part part("follow");
            Follow(Status());
        }
        {
            const Part part("found games");
            RefreshFound(now);
        }
        CoopHvSetupGame::SetPageOpen((g_shown || g_native) && g_menu.page() == CoopPauseMenu::Page::kHvSetup);
        {
            const Part part("local co-op");
            LocalHostStep();
            LocalStep(now, local);
        }
        {
            const Part part("network join");
            LanJoinStep(now);
        }
        RequestSays(now);
        g_outside = nullptr;
        if (g_request.Pending()) {   // (after Follow: auto-rejoin saw it wait, so the start's join is not made)
            if (const auto asked = g_request.Step(due, Busy(), TrialReady())) {
                RequestNow(*asked, now);
            } else if (g_request.TrialLate()) {
                LOG_INFO(Core, "coop: multiplayer tab: the launcher's request: not done: the title was not up in time");
                CoopHook::LocalNotice("Trial of Courage: the title took too long. Start it from the menu.");
            } else if (!g_request.Pending()) {
                LOG_INFO(Core, "coop: multiplayer tab: the launcher's request: not done: co-op is on already");
            }
        }
        if (g_request.LocalTrial() && g_request.SayLocalTrial(due, TrialReady())) {
            CoopHook::LocalNotice("Trial of Courage: in local co-op, start it from the menu.");
        }
        if (g_request_page.Waits()) {
            const HosCoopStatus st = Status();
            trial_page = g_request_page.Step({g_session, st.state == HOS_COOP_FAILED, st.state == HOS_COOP_HOSTING, TrialReady()});
        }
        announce = std::exchange(g_announce, std::nullopt);
        order = std::exchange(g_local_order, LocalOrder{});
    }
    LocalAct(order);
    if (trial_page) OpenTrialPage();   // (out of g_mutex: Open reads files first)
    if (announce) {
        CoopLanNet::Announce(*announce, now);
    }
    // (a test's trigger, LICHII_COOP_TEST_TO_TITLE=1 only: a file "to-title.now" in the game's folder starts the way
    // back to the title a join with a file loaded takes, with no host to join; the file's text "stay" leaves the game on
    // the title: no LoadHostSaveOnTitle auto-Continue, for a test that drives the title's own menu)
    static const bool test_to_title = [] {
        const char* v = std::getenv("LICHII_COOP_TEST_TO_TITLE");
        const bool on = v != nullptr && v[0] == '1';
        if (on) LOG_INFO(Core, "coop: multiplayer tab: test: to-title.now in {} starts the way back to the title",
                         CoopRuntime::GameDir().string());
        return on;
    }();
    if (test_to_title) {
        const std::filesystem::path ask = CoopRuntime::GameDir() / "to-title.now";
        std::error_code ec;
        if (std::filesystem::exists(ask, ec)) {
            std::string text;
            if (std::FILE* f = std::fopen(ask.string().c_str(), "rb")) {
                char buf[16] = {};
                text.assign(buf, std::fread(buf, 1, sizeof(buf) - 1, f));
                std::fclose(f);
            }
            const bool stay = text.rfind("stay", 0) == 0;
            if (std::filesystem::remove(ask, ec)) {
                LOG_INFO(Core, "coop: multiplayer tab: test: back to the title asked (to-title.now)");
                CoopPauseTab::ToTitle();
                if (stay) {
                    LOG_INFO(Core, "coop: multiplayer tab: test: to-title.now 'stay': no Continue on the title");
                } else {
                    CoopTitle::LoadHostSaveOnTitle(true);
                }
            }
        }
    }
}

// Tab 1: the Lobby (coop_lobby_tab.h), always: who is in the game, the host's controls.
// Tab 2: Mods (coop_mods_tab.h), once the mod loader runs.
constexpr int kLobbyTab = 1;
constexpr int kModsTab = 2;
constexpr int kTabsMax = 3;

// Hookshot's menu asks the pages and hands the presses on its present's thread, under its menu lock (row 279): there
// they only go through these (coop_menu_handoff.h). Tick carries the presses out and publishes the pages.
static CoopMenuHandoff::Handoff g_handoff[kTabsMax];
static bool g_tab_shown[kTabsMax] = {};   // (Tick only) the Lobby and Mods tabs: SHOW came and no HIDE since
static std::atomic<bool> g_window_shown{false};   // any of the three (WindowShown)

int Tabs() {
    return CoopModsTab::Available() ? 3 : 2;
}

const char* TabName(int tab) {
    const char* en = nullptr;
    if (tab == kModsTab && CoopModsTab::Available()) {
        en = CoopModsTab::TabName();
    } else if (tab == kLobbyTab) {
        en = CoopLobbyTab::TabName();
    } else if (tab == kMultiplayerTab) {
        en = "Multiplayer";
    }
    if (en == nullptr) {
        return nullptr;
    }
    // The strip's name in the menu's language now (coop_i18n.h). Hookshot
    // copies it at once, so this thread's copy holds until the next call.
    thread_local std::string name;
    name = CoopI18n::Tr(en);
    return name.c_str();
}

namespace {

// The page's words in the player's language (coop_i18n.h), looked up here on the game's main thread so the present's
// thread copies them as they are. The hint (a code, an address, a path) as it is.
CoopMenuHandoff::Page InLanguage(CoopPauseMenu::View v, bool back_taken, bool empty_words_none) {
    if (CoopI18n::Current() != nullptr) {
        const auto tr = [](std::string& text) {
            if (!text.empty()) text = CoopI18n::Tr(text);
        };
        for (CoopPauseMenu::Row& r : v.rows) {
            tr(r.name);
            tr(r.value);
        }
        tr(v.help_title);
        tr(v.help);
        tr(v.gold);
        tr(v.change);
        tr(v.confirm);
        tr(v.back);
    }
    CoopMenuHandoff::Page page;
    page.view = std::move(v);
    page.back_taken = back_taken;
    page.empty_words_none = empty_words_none;
    // design-menu-ux G6: the players' colours for rows tinted with one (the v4 window's `tint_rgb`), as the native
    // list colours them (CoopPuppet::NameColor by the player's number, as the chat banner and the name tags).
    const bool player_tint = std::any_of(page.view.rows.begin(), page.view.rows.end(),
                                         [](const CoopPauseMenu::Row& r) { return CoopMenuTint::IsPlayer(r.tint); });
    if (player_tint) {
        std::uint8_t self = 0;
        for (const auto& row : Players()) {
            if (row.self) self = row.number;
        }
        for (std::uint8_t n = CoopMenuTint::kPlayerFirst; n <= CoopMenuTint::kPlayerLast; ++n) {
            page.player_rgb[n - 1] = CoopPuppet::NameColor(n, self) & 0xFFFFFFu;
        }
    }
    return page;
}

// One press on the Multiplayer tab, carried out; whether it was taken (Back: false on the first page, nothing to go
// back to). Under g_mutex.
bool MultiplayerPress(const CoopMenuHandoff::Event& e) {
    bool taken = true;
    switch (e.event) {
    case HOS_COOP_MENU_UP: g_menu.Press(Input::kUp); break;
    case HOS_COOP_MENU_DOWN: g_menu.Press(Input::kDown); break;
    case HOS_COOP_MENU_LEFT: g_menu.Press(Input::kLeft); break;
    case HOS_COOP_MENU_RIGHT: g_menu.Press(Input::kRight); break;
    case HOS_COOP_MENU_CONFIRM: g_menu.Press(Input::kDecide); break;
    case HOS_COOP_MENU_BACK: taken = g_menu.Press(Input::kBack); break;
    case HOS_COOP_MENU_SHOW: ShowTab(); break;
    case HOS_COOP_MENU_HIDE:
        g_shown = false;
        g_shown_any = false;
        g_menu.Hide();
        WearChosenLook();
        break;
    case HOS_COOP_MENU_SELECT:
        if (e.arg >= 0) {
            g_menu.Select(static_cast<std::size_t>(e.arg));
        }
        break;
    case HOS_COOP_MENU_CLICK:
        if (e.arg >= 0) {
            g_menu.Click(static_cast<std::size_t>(e.arg), e.arg2 < 0 ? -1 : e.arg2 > 0 ? 1 : 0);
        }
        break;
    default: return false;
    }
    Settle();
    return taken;
}

// Whether the tab shows after these presses (SHOW / HIDE).
bool ShownAfter(bool shown, const std::vector<CoopMenuHandoff::Event>& events) {
    for (const CoopMenuHandoff::Event& e : events) {
        if (e.event == HOS_COOP_MENU_SHOW) shown = true;
        if (e.event == HOS_COOP_MENU_HIDE) shown = false;
    }
    return shown;
}

}  // namespace

// The Mods tab's paste: the clipboard (PasteThen: it comes a few frames later, on Tick) goes to
// the field that asked, if the player is still on it (Tab::Paste drops it otherwise). Under g_mutex, as the
// Multiplayer tab's own paste is; the tab's own lock is taken inside, never the other way round.
static void ModsPaste(bool into_typing) {
    MenuLock lock(__func__);
    PasteThen([into_typing](std::optional<std::string> clip) { CoopModsTab::Paste(clip, into_typing); });
}

// design-rando-settings-menu-0143 phase 5: Customize settings' Copy settings string onto the clipboard (CopyThen: its
// thread), the tab told how it went. As ModsPaste: under g_mutex, the tab's own lock taken inside.
static void ModsCopy(const std::string& text) {
    MenuLock lock(__func__);
    CopyThen(text, [](bool ok) { CoopModsTab::Copied(ok); });
}

// Hookshot's menu, on the game's main thread (Tick): the presses its present's thread queued, carried out, and each
// tab's page published while it shows (and once after a press). Not under g_mutex: the Lobby tab's presses take it
// (JoinRoomNow) and its reads take the network lock; the Multiplayer tab's part takes it, the Mods paste too.
static bool Showing() {
    MenuLock lock(__func__);
    return g_shown || g_native;
}

// design-ingame-bug-report-0153: the window's key (ReportKey), then what the desk did, onto the page and into the chat.
static std::mutex g_report_key_mutex;
static std::optional<std::optional<std::string>> g_report_key;   // (g_report_key_mutex) pressed, with its picture

static void ReportPressed(const std::optional<std::string>& picture) {
    using Page = CoopPauseMenu::Page;
    std::optional<std::filesystem::path> shot;
    if (picture) shot = std::filesystem::path(std::u8string(picture->begin(), picture->end()));
    const bool menu_up = CoopPauseTab::GameMenuUp();
    const ReportPlace place = ReportPlaceNow();
    {
        MenuLock lock(__func__);
        g_report_used = true;
        if (g_shown && g_menu.page() == Page::kReport) {   // (pressed again: closed, the draft kept)
            if (shot) ReportDesk().Discard(*shot);
            g_wanted = HOS_COOP_MENU_WANT_CLOSE;
            LOG_INFO(Core, "coop: player report: the key closes the page (it was open)");
            return;
        }
        g_report_ms = NowMs();
        ReportDesk().Clear();   // (how the last one ended was read)
        if (menu_up || g_native) {   // (it would be a picture of the menu; one kept from play stays)
            if (shot) ReportDesk().Discard(*shot);
            g_report_menu_open = true;
        } else {
            if (shot) ReportDesk().Take(*shot);
            else ReportDesk().Drop();
            g_report_taken_ms = NowMs();
            g_report_place = place;
            g_report_menu_open = false;
        }
        LOG_INFO(Core, "coop: player report: the key opens the page ({})",
                 menu_up || g_native ? "a menu is open: no new picture" : shot ? "with a picture" : "no picture could be taken");
    }
    Open(Page::kReport);
    MenuLock lock(__func__);
    g_menu.SetReportByKey(true);
}

// Phase 2A: another player's report went to the team. The chat says so, and our page offers to put ours beside it; nothing
// of ours goes without our own Send.
static void ReportOffersIn() {
    const auto in = CoopHook::TakeReportOffers();
    if (in.empty() || CoopFiles::BugReports().empty()) return;   // (no folder: no page to add one on)
    {
        MenuLock lock(__func__);
        for (const auto& o : in) g_report_offers.Take({CoopPlayerReport::ToId(o.id), o.name, NowMs()});
        g_report_used = true;
    }
    for (const auto& o : in) {
        LOG_INFO(Core, "coop: player report: player {} sent one: ours can go beside it", o.player);
        CoopHook::LocalNotice(CoopI18n::TrAround("", o.name, CoopPlayerReport::kOfferSent));
    }
    // (a line of its own: in one with the name it was cut over two pages of the banner, in the middle of the way there)
    CoopHook::LocalNotice(CoopI18n::Tr(CoopPlayerReport::kOfferWhere));
}

static void ReportStep() {
    using CoopPlayerReport::Desk;
    using State = CoopPlayerReport::State;
    ReportOffersIn();
    std::optional<std::optional<std::string>> key;
    {
        std::lock_guard lock(g_report_key_mutex);
        key = std::exchange(g_report_key, std::nullopt);
    }
    if (key) ReportPressed(*key);
    // (nobody reports: the row is told of once, then nothing more runs)
    static bool told = false;
    static bool here = false;
    static std::uint64_t next_ms = 0;
    const std::uint64_t now = NowMs();
    if (told && (!g_report_used.load() || (!key && now < next_ms))) return;
    next_ms = now + 250;
    if (!std::exchange(told, true)) here = !CoopFiles::BugReports().empty();
    const Desk::Seen seen = ReportDesk().Look();
    static CoopPlayerReport::Status said;
    if (seen.status != said) {
        said = seen.status;
        // (the page may be shut by now: how it ended is said in this game's own chat too)
        if (const std::string line = CoopPlayerReport::Told(said); !line.empty()) {
            CoopHook::LocalNotice(CoopI18n::Tr(line));
        }
    }
    if (seen.status.state == State::kSent) {   // (phase 2A: the team has ours: the others may add theirs)
        std::string id;
        std::uint64_t session = 0;
        {
            MenuLock lock(__func__);
            if (!g_report_offer.empty() && seen.written == g_report_offer) id = std::exchange(g_report_offer, {});
            session = g_report_offer_session;
        }
        if (const auto bytes = CoopPlayerReport::ToBytes(id)) {
            LOG_INFO(Core, "coop: player report: {}", CoopHook::SendReportOffer(*bytes, session)
                                                            ? "the others are told of it"
                                                            : "nobody of that game here to tell of it");
        }
    }
    static CoopPauseMenu::Menu::ReportState last;
    MenuLock lock(__func__);
    const bool page = g_menu.page() == CoopPauseMenu::Page::kReport && (g_shown || g_native);
    if (page) g_report_ms = now;
    CoopPauseMenu::Menu::ReportState state;
    state.here = here;
    state.picture = seen.picture == Desk::Picture::kReady    ? CoopPauseMenu::Menu::ReportState::Picture::kReady
                    : seen.picture == Desk::Picture::kMaking ? CoopPauseMenu::Menu::ReportState::Picture::kMaking
                                                             : CoopPauseMenu::Menu::ReportState::Picture::kNone;
    if (!g_report_sending.empty() && seen.written == g_report_sending) {   // (on the disk: the draft is done with)
        g_report_sending.clear();
        g_report_offers.Done(std::exchange(g_report_with, {}));
        if (const std::uint64_t session = std::exchange(g_report_tell, 0); session != 0) {
            g_report_offer = seen.written;
            g_report_offer_session = session;
        }
        ReportDrop();
        state.picture = CoopPauseMenu::Menu::ReportState::Picture::kNone;
    } else if (!page && g_report_ms != 0 && now - g_report_ms > kReportKeepMs) {
        g_report_ms = 0;
        ReportDrop();
        state.picture = CoopPauseMenu::Menu::ReportState::Picture::kNone;
    }
    if (state.picture == CoopPauseMenu::Menu::ReportState::Picture::kReady) {
        // (as the row shows it, so the page changes only when its words do)
        const int s = static_cast<int>((now - std::min(now, g_report_taken_ms)) / 1000);
        state.taken_s = s < 60 ? s / 10 * 10 : s / 60 * 60;
    }
    state.menu_open = g_report_menu_open;
    g_report_offers.Step(page, now);
    if (const auto& offer = g_report_offers.Open()) state.with = offer->name;
    state.sending = seen.status.state == State::kSending;
    state.said = CoopPlayerReport::Said(seen.status);
    state.brief = CoopPlayerReport::Brief(seen.status);
    state.refused = CoopPlayerReport::Refused(seen.status);
    g_report_preview = page && g_menu.report_draft().picture;
    if (state != last) {
        last = state;
        g_menu.SetReport(std::move(state));
    }
}

void ReportKey(std::optional<std::string> picture) {
    std::lock_guard lock(g_report_key_mutex);
    g_report_key = std::move(picture);
}

std::shared_ptr<const CoopPlayerReport::Preview> ReportPreview(int tab) {
    if (tab != kMultiplayerTab || !g_report_preview.load()) return nullptr;
    return ReportDesk().Look().preview;
}

void StopReports() {
    ReportDesk().Stop();
}

static void MenuStep() {
    {
        const std::vector<CoopMenuHandoff::Event> events = g_handoff[kMultiplayerTab].Take();
        // (the session as the page shows it, every 250 ms while a page shows: gathered before g_mutex, row 236)
        static std::uint64_t next_ms = 0;
        std::optional<Outside> outside;
        if (NowMs() >= next_ms && (Showing() || !events.empty())) {
            next_ms = NowMs() + 250;
            outside = Gather(false);
            GatherPage(*outside);
        }
        std::optional<Opening> opening;   // (a SHOW: the page opens, ShowTab)
        for (const CoopMenuHandoff::Event& e : events) {
            if (e.event == HOS_COOP_MENU_SHOW && !opening) opening = GatherOpening(false);   // (fed again below)
        }
        // (seed gate: the refusal and the hand-put OOTRR folders taken before the lock: the loader's rows have their own)
        std::optional<coop::protocol::JoinWorld> refusal = CoopModShare::TakeRefusal();
        const std::vector<std::string> by_hand = refusal ? CoopModsRuntime::HandSeedsOn() : std::vector<std::string>{};
        MenuLock lock(__func__);
        const bool seed_changed = [&] {
            const Part part("seed gate");
            return SeedGateStep(std::move(refusal), by_hand) || std::exchange(g_seed_repaint, false);
        }();
        // (seed gate: a join refused from another tab, the Lobby's Public games: Longshot's menu goes to the Multiplayer
        // tab, whose Join page shows the offer, as a private game picked there goes to it (OpenJoinRoom). Only while
        // Longshot's menu shows one of co-op's tabs. On the title (fix-seed-builds-old-one-0144): its own Join page
        // opens on the offer; a join made there had closed the page, so the offer came with nothing showing it and the
        // player's next Join went to the list, never to the offer)
        if (std::exchange(g_seed_came, false)) {
            if (!g_native && (g_shown || g_tab_shown[kLobbyTab] || g_tab_shown[kModsTab])) {
                g_wanted = kMultiplayerTab;
                LOG_INFO(Core, "coop: seed gate: Longshot's menu goes to the Multiplayer tab, where the offer is");
            } else if (CoopTitle::Up()) {
                CoopTitle::AskJoinPage();
                LOG_INFO(Core, "coop: seed gate: the title opens co-op's Join page, where the offer is");
            }
        }
        g_outside = outside ? &*outside : nullptr;
        g_opening = opening ? &*opening : nullptr;
        // (a press can change the save's or the Trial's answers: read live after it)
        if (outside && !events.empty()) outside->trial.reset(), outside->newer.reset(), outside->resync_held.reset();
        for (const CoopMenuHandoff::Event& e : events) {
            const Part part("press");
            MultiplayerPress(e);   // (a Host, Join or Leave reads live from there on: Fresh)
        }
        g_opening = nullptr;
        // (a newer character scan while a page shows: the rows take it)
        if (outside && (g_shown || g_native) && CoopPuppetConfig::Characters() != g_fed_characters) FeedCharacterAges();
        if ((outside || seed_changed) && (g_shown || g_native || !events.empty() || seed_changed)) {
            RefreshSession(true);   // (also what NativeView reads: the title's rows and the - menu's page)
        }
        g_outside = nullptr;
        if (g_shown || !events.empty() || seed_changed) {
            const Part part("page");
            CoopMenuHandoff::Page page = InLanguage(g_menu.view(), g_menu.BackTaken(), true);
            page.picture = g_menu.Picture();
            g_handoff[kMultiplayerTab].Publish(std::move(page));
        }
    }
    CoopLobbyTab::NativeTick();   // (design-menu-ux G3b: the - menu's Lobby tab, its presses and its snapshot)
    {
        const std::vector<CoopMenuHandoff::Event> events = g_handoff[kLobbyTab].Take();
        g_tab_shown[kLobbyTab] = ShownAfter(g_tab_shown[kLobbyTab], events);
        for (const CoopMenuHandoff::Event& e : events) {
            CoopLobbyTab::MenuInput(e.event, e.arg, e.arg2);
        }
        CoopPauseMenu::View view;
        bool back_taken = false;
        if ((g_tab_shown[kLobbyTab] || !events.empty()) && CoopLobbyTab::MenuView(&view, &back_taken)) {
            g_handoff[kLobbyTab].Publish(InLanguage(std::move(view), back_taken, false));
        }
    }
    {
        const std::vector<CoopMenuHandoff::Event> events = g_handoff[kModsTab].Take();
        g_tab_shown[kModsTab] = ShownAfter(g_tab_shown[kModsTab], events);
        for (const CoopMenuHandoff::Event& e : events) {
            CoopModsTab::MenuInput(e.event, e.arg, e.arg2);
            if (CoopModsTab::TakePasteRequest()) {   // a text row's Paste (pad: Left / Right; mouse: its sides)
                ModsPaste(false);
            }
        }
        // (design-rando-settings-menu-0143 phase 5: Customize settings' Copy settings string, at once or once OOTRR
        // made the draft's string)
        if (std::optional<std::string> text = CoopModsTab::TakeCopyRequest()) ModsCopy(*text);
        if (g_tab_shown[kModsTab] || !events.empty()) {
            CoopPauseMenu::View view;
            bool on_mod_page = false;
            if (CoopModsTab::View(&view, &on_mod_page)) {
                const bool back_taken = on_mod_page || view.typing;   // (Tab::Press: Back ends typing, then the list)
                g_handoff[kModsTab].Publish(InLanguage(std::move(view), back_taken, false));
            } else {
                g_handoff[kModsTab].Clear();
            }
        }
    }
    g_window_shown = g_shown_any.load() || g_tab_shown[kLobbyTab] || g_tab_shown[kModsTab];
}

void Tick() {
    FollowStep();
    ReportStep();
    MenuStep();
    SeedGateWork();   // (seed gate: a Yes carried out, without g_mutex)
    if (g_seed_close.exchange(false)) {
        // Seed gate: the host's seed is this game's for the next start (or the randomizer off); the game closes as its
        // own Quit does, out of every co-op lock (the exit stops co-op): the host's clean close, which waits for this
        // call to return, stops co-op, waits for the saves and writes the mods' stores (patch-v4 0083: row 1563).
        LOG_INFO(Core, "coop: seed gate: closing the game: start it again with Start Squadala, then Join again");
        if (CoopUiRestart::Close()) return;
        // A game that gave no close (v3's Hookshot, an older bridge): co-op stopped as the game's own exit stops it (its
        // threads joined: the mods' hasher, the network, our server), then the process ends without static destructors,
        // which would run while the game's threads still run.
        CoopHookshot::Stop();
        CoopUiRestart::EndNow();
    }
}

// The page each thread's last Page call filled, per tab (Hookshot's present thread on v3, the Squadala window's server
// thread on v4): held until that thread's next call (hos_coop_menu.h), and what HeldPage reads.
thread_local CoopMenuHandoff::Held t_held[kTabsMax];

// The present's thread (hos_coop_menu.h): the page last published, with no co-op lock (coop_menu_handoff.h).
bool Page(int tab, HosCoopMenuPage* out) {
    if (tab < 0 || tab >= kTabsMax || (tab == kModsTab && !CoopModsTab::Available())) {
        return false;
    }
    return CoopMenuHandoff::Fill(g_handoff[tab], t_held[tab], out);
}

std::shared_ptr<const CoopMenuHandoff::Page> HeldPage(int tab) {
    if (tab < 0 || tab >= kTabsMax) return nullptr;
    return t_held[tab].page;
}

// The present's thread: the Customize page's picture from the page last published; the live window's questions go to
// CoopLookView, whose own lock is held around its state only.
bool Picture(int tab, HosCoopMenuPicture* out) {
    if (tab != kMultiplayerTab || out == nullptr || out->size < sizeof(HosCoopMenuPicture)) {
        return false;
    }
    thread_local std::vector<HosCoopMenuShape> shapes;   // (Hookshot copies them before the next call on its thread)
    const std::shared_ptr<const CoopMenuHandoff::Page> page = g_handoff[kMultiplayerTab].Read();
    static const std::vector<CoopLookMenu::Shape> kNone;
    const std::vector<CoopLookMenu::Shape>& picture = page != nullptr ? page->picture : kNone;
    shapes.clear();
    if (picture.empty()) {
        return false;   // (not the Customize page)
    }
    // Your own Link in the game, through a clear window, the camera around him (coop_look_view.h); the flat picture
    // when he cannot be shown (the title screen, a cutscene), or while the camera's eye is blocked with no clear
    // view yet (it is still asked for, so the camera keeps turning toward one).
    const CoopLookView::Window window{out->window[0], out->window[1], out->window[2], out->window[3], out->aspect};
    bool clear = true;
    const bool shown = window.Valid() && CoopLookView::LinkShown(&clear);
    if (shown) {
        CoopLookView::Ask(window);
    }
    if (shown && clear) {
        out->live = 1;
        out->shapes_n = 0;
        out->shapes = nullptr;
        return true;
    }
    for (const CoopLookMenu::Shape& p : picture) {
        if (shapes.size() == HOS_COOP_MENU_MAX_SHAPES) {
            break;
        }
        HosCoopMenuShape s{};
        s.rgba = p.rgba;
        s.outline = p.outline ? 1 : 0;
        s.n = static_cast<std::uint8_t>(std::min<std::size_t>(p.points.size(), HOS_COOP_MENU_SHAPE_POINTS));
        for (std::size_t k = 0; k < s.n; ++k) {
            s.xy[2 * k] = p.points[k].first;
            s.xy[2 * k + 1] = p.points[k].second;
        }
        shapes.push_back(s);
    }
    out->shapes_n = static_cast<std::int32_t>(shapes.size());
    out->shapes = shapes.data();
    return !shapes.empty();
}

// The present's thread: the press queued for Tick; the answer from the page last published (coop_menu_handoff.h).
bool Input(int tab, int event, int arg, int arg2) {
    if (tab < 0 || tab >= kTabsMax || (tab == kModsTab && !CoopModsTab::Available())) {
        return false;
    }
    return g_handoff[tab].Press(event, arg, arg2);
}

int Wanted() {
    return g_wanted.exchange(HOS_COOP_MENU_WANT_NOTHING);
}

void WantLongshotMenu() {
    g_wanted = kWantLongshotMenu;
}

void WantRestart() {
    g_wanted = kWantRestart;
}

void WantClose() {
    g_wanted = HOS_COOP_MENU_WANT_CLOSE;
}

void WantMultiplayerTab() {
    g_wanted = kMultiplayerTab;
}

bool TabShown() {
    return g_shown_any.load();
}

bool WindowShown() {
    return g_window_shown.load();
}

// Ctrl and Shift held now. Windows: GetKeyState. Linux: the game's own SDL (SDL2 or SDL3, the library the game
// loaded: CoopClipboard::GameSdl; Longshot loads it RTLD_LOCAL, so RTLD_DEFAULT never saw it and Ctrl+V did not
// paste on Linux), whose KMOD_CTRL / KMOD_SHIFT bits are the same in both; without SDL, neither.
static std::pair<bool, bool> Modifiers() {
#ifdef _WIN32
    return {(GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0};
#else
    using GetModState = unsigned int (*)();
    const auto get = reinterpret_cast<GetModState>(CoopClipboard::GameSdl("SDL_GetModState"));
    if (get == nullptr) {
        return {false, false};
    }
    const unsigned int mod = get() & 0xFFFFu;
    return {(mod & 0x00C0u) != 0, (mod & 0x0003u) != 0};
#endif
}

bool Key(std::uint32_t vk, bool repeat) {
    if (CoopModsTab::KeysTaken()) {   // Ctrl+V / Shift+Insert into the Mods tab's text field, as on the Join page
        const auto [ctrl_down, shift_down] = Modifiers();
        if ((vk == 'V' && ctrl_down) || (vk == 0x2D && shift_down && !ctrl_down)) {
            if (!repeat) {
                ModsPaste(true);
            }
            return true;
        }
    }
    if (CoopModsTab::Key(vk, repeat)) {  // the Mods tab's text field, while it is typed into
        return true;
    }
    if (CoopLobbyTab::MenuKey(vk)) {   // the Lobby's Say something, while it is typed into (design-menu-ux 3.3)
        return true;
    }
    MenuLock lock(__func__);
    if (!g_shown && !g_native) {
        return false;
    }
    const auto [ctrl_down, shift_down] = Modifiers();
    // Ctrl+V and Shift+Insert paste, typing or not: on the Host page that is Paste answer code (players press
    // Ctrl+V there), on Join the code. A plain Insert stays Hookshot's.
    if (!repeat && ((vk == 'V' && ctrl_down) || (vk == 0x2D && shift_down && !ctrl_down))) {
        const bool taken = g_menu.Press(Input::kPaste);
        Settle();
        if (taken || g_menu.typing()) {
            return true;
        }
    }
    if (!g_menu.typing()) {
        return false;
    }
    if (vk == 0x70 || vk == 0x2D) {   // F1, Insert: Hookshot's (the menu closes, the typing with it)
        return false;
    }
    const bool ctrl = ctrl_down;
    switch (vk) {
    case 0x26: g_menu.Press(Input::kUp); break;
    case 0x28: g_menu.Press(Input::kDown); break;
    case 0x0D: g_menu.Press(Input::kDecide); break;
    case 0x1B: g_menu.Press(Input::kBack); break;
    case 0x08: g_menu.Press(Input::kErase); break;
    case 'V':
        if (ctrl) {
            g_menu.Press(Input::kPaste);
        }
        break;
    default: break;
    }
    Settle();
    return true;   // every other key while typing: its character comes as Char (Q, E and Tab type, too)
}

bool Char(std::uint32_t cp) {
    if (CoopModsTab::Char(cp)) {
        return true;
    }
    if (CoopLobbyTab::MenuChar(cp)) {   // the Lobby's Say something
        return true;
    }
    MenuLock lock(__func__);
    if ((!g_shown && !g_native) || !g_menu.typing()) {
        return false;
    }
    if (cp >= 0x20 && cp != 0x7F) {
        g_menu.Char(cp);
    }
    return true;
}

bool SetText(int tab, int row, const std::vector<std::uint32_t>& text) {
    if (tab < 0 || tab >= kTabsMax) {
        return false;
    }
    // (the row the window typed into must be the one the page last published as selected and typing: a page that moved
    // on since drops the text, as a key typed after the field closed went nowhere)
    const std::shared_ptr<const CoopMenuHandoff::Page> page = g_handoff[tab].Read();
    if (page == nullptr || !page->view.typing || page->view.selected != row) {
        return false;
    }
    if (tab == kModsTab) {
        return CoopModsTab::SetTyped(text);
    }
    if (tab == kLobbyTab) {
        return CoopLobbyTab::MenuSetTyped(text);   // (Say something, design-menu-ux 3.3)
    }
    if (tab != kMultiplayerTab) {
        return false;
    }
    MenuLock lock(__func__);
    if ((!g_shown && !g_native) || !g_menu.typing()) {
        return false;
    }
    return g_menu.SetTyped(text);
}

bool KeysTaken() {
    if (CoopModsTab::KeysTaken() || CoopLobbyTab::KeysTaken()) {
        return true;
    }
    MenuLock lock(__func__);
    return (g_shown || g_native) && g_menu.typing();
}

void OpenNative(CoopPauseMenu::Page page, bool title) {
    {
        MenuLock lock(__func__);
        g_native = true;
        g_native_title = title;
    }
    Open(page);
    g_wanted = HOS_COOP_MENU_WANT_NOTHING;   // (no overlay: the title's own rows show the page)
    LOG_INFO(Core, "coop: multiplayer tab: its page on the title's own rows (no overlay){}",
             title ? "" : ", for the - menu: the pause pages");
}

// (the game's main thread: carried out at once, not through Hookshot's queue)
bool NativeInput(int event, int arg, int arg2) {
    MenuLock lock(__func__);
    if (!g_native) return false;
    return MultiplayerPress(CoopMenuHandoff::Event{event, arg, arg2});
}

CoopPauseMenu::View NativeView() {
    MenuLock lock(__func__);
    if (!g_native) return CoopPauseMenu::View{};
    // (the session is kept fresh by Tick while the page shows (MenuStep): without it the title's rows kept the page of
    // the moment Start hosting was pressed, title-join-shots 2026-11-21. Read here, it was network work on the game's
    // threads under g_mutex: row 236)
    return g_menu.view();
}

CoopPauseMenu::Page NativePage() {
    MenuLock lock(__func__);
    return g_menu.page();
}

bool SnailHome() {
    MenuLock lock(__func__);
    return g_menu.SnailHome();
}

bool NativeOpen() {
    MenuLock lock(__func__);
    return g_native;
}

void NativeGo(CoopPauseMenu::Page page) {
    const Outside now = GatherOpenNow();   // (before g_mutex)
    MenuLock lock(__func__);
    if (!g_native) return;
    OpenNow(page, now);
    Settle();
}

namespace {
CoopPauseMenu::Menu NativeFirstMenu() {   // (MenuLock held: a copy of the menu on its first page)
    CoopPauseMenu::Menu first = g_menu;
    if (first.page() != CoopPauseMenu::Page::kMain || first.typing()) first.Open(CoopPauseMenu::Page::kMain);
    return first;
}
}  // namespace

CoopPauseMenu::View NativeFirst(int row) {
    MenuLock lock(__func__);
    if (!g_native) return CoopPauseMenu::View{};
    CoopPauseMenu::Menu first = NativeFirstMenu();
    if (row >= 0) first.Select(static_cast<std::size_t>(row));
    return first.view();
}

CoopPauseMenu::View NativeChild(int row) {
    MenuLock lock(__func__);
    if (!g_native || row < 0) return CoopPauseMenu::View{};
    return NativeFirstMenu().Child(static_cast<std::size_t>(row));
}

void NativeSelectHostRules() {
    MenuLock lock(__func__);
    if (!g_native || g_menu.page() != CoopPauseMenu::Page::kSettings) return;
    g_menu.Select(g_menu.HostRulesRow());
}

void CloseNative() {
    MenuLock lock(__func__);
    if (!g_native) return;
    g_native = false;
    g_menu.SetTitle(false);
    if (!g_shown) g_menu.Hide();
}

bool NativeBackLeaves() {
    MenuLock lock(__func__);
    return !g_native || g_menu.BackLeaves();
}

void NativeRefresh() {
    MenuLock lock(__func__);
    if (!g_native || g_menu.page() != CoopPauseMenu::Page::kFind) return;
    g_menu.RefreshFound();
}

void OpenJoinRoom(const std::string& room) {
    Open(CoopPauseMenu::Page::kJoin);
    MenuLock lock(__func__);
    g_menu.PrefillJoin(room);
    LOG_INFO(Core, "coop: multiplayer tab: a private game from the Lobby's Public games: the Join page, its password next");
}

void Open(CoopPauseMenu::Page page) {
    const Opening o = GatherOpening();   // (before g_mutex: files and devices, row 236)
    const Outside now = GatherOpenNow();
    MenuLock lock(__func__);
    // (as the overlay's tab, ShowTab: the pause page's Settings and look opens Customize and Co-op settings here)
    OpenRows(o);
    g_menu.SetTitle(g_native && g_native_title);   // (the title's own buttons: its pages, docs/hookshot.md "The title menu")
    OpenNow(page, now);
    if (page == CoopPauseMenu::Page::kJoin) {
        const std::string last = CoopTitleMenu::LastInvite(o.coop, g_start_line);
        g_menu.SetRejoin(CoopTitleMenu::IniGet(o.coop, "last_host").value_or(""), last);
        // A new code copied already: ready to press Join (if the Join page is still open when the clipboard is read).
        PasteThen([last](std::optional<std::string> got) {
            const std::string clip = got.value_or(std::string());
            if (g_menu.page() == CoopPauseMenu::Page::kJoin && !g_menu.seed_offer() &&   // (an offer's page: no paste)
                coop::server::nat::looks_like_code(clip) &&
                (last.empty() || clip.find(last) == std::string::npos)) {
                g_menu.Paste(clip);
            }
        });
    }
    Settle();
    g_wanted = kMultiplayerTab;
    if (g_native && g_native_title && LauncherLive() &&
        (page == CoopPauseMenu::Page::kHost || page == CoopPauseMenu::Page::kJoin)) {
        LOG_INFO(Core, "coop: multiplayer tab: title: co-op came with the game's start: the page has Your game's rows "
                       "(Leave the game)");
    }
    LOG_INFO(Core, "coop: multiplayer tab: opened on a page (the title's rows, or the pause menu's Multiplayer page)");
}

namespace {

std::string g_page_says;             // (the words last said on the page, and one more for each: RequestSays; g_mutex)
std::uint64_t g_page_says_gen = 0;

// The pause menu's Multiplayer page's actions go through the menu's own requests (Act), with the menu's rules: co-op
// that came with the game's start (Host.bat, Join.bat, coop.ini) is not started or stopped here, and what was refused
// or went wrong is said on the page itself (SayOnPage: the menu's note, else co-op's status line), in the game's own
// rows; co-op's menu stays shut. Under g_mutex.
void SayOnPage(const char* otherwise) {
    std::vector<std::string> lines = g_menu.NoteLines();
    std::erase_if(lines, [](const std::string& l) { return l.empty(); });
    if (lines.empty()) {
        const HosCoopStatus st = Status();
        lines = {std::string(st.message, strnlen(st.message, sizeof st.message))};
    }
    if (lines[0].empty()) lines = {otherwise};
    std::string t;
    for (const std::string& line : lines) t += (t.empty() ? "" : " ") + line;
    g_menu.SetEnded(std::move(lines));
    // (these words stay: the problem report's filters know a harmless refusal by them, tools/release/kit)
    LOG_INFO(Core, "coop: multiplayer tab: the pause menu's Multiplayer page says: {}", t);
    g_page_says = std::move(t);
    ++g_page_says_gen;
}

constexpr const char* kSayLauncher = "Leave this game first (Your game page).";
constexpr const char* kSayRefused = "Co-op did not start.";

// The launcher's Host or Join (coop_session_request.h) was pressed in no menu, so none is open to say why it did not
// start: what the page would say (SayOnPage), or a failed start's status line, is said in the chat, once. g_mutex.
CoopSessionRequest::Outcome::Facts RequestFacts(const HosCoopStatus& st) {
    return {g_page_says_gen, g_session, st.state == HOS_COOP_FAILED,
            st.state == HOS_COOP_HOSTING || st.state == HOS_COOP_CONNECTED};
}
void RequestSays(std::uint64_t now) {
    using Say = CoopSessionRequest::Outcome::Say;
    const HosCoopStatus st = Status();
    const Say say = g_request_outcome.Step(RequestFacts(st), now);
    if (say == Say::nothing) return;
    std::string why = say == Say::page ? g_page_says : std::string(st.message, strnlen(st.message, sizeof st.message));
    if (why.empty()) why = kSayRefused;
    CoopHook::LocalNotice(why);
}

// A title or - menu row's Join: refused, the page says why (also when the refusal comes with a name lookup's answer).
bool JoinOrSay(const std::string& line) {
    g_join_says = true;
    const bool started = Join(line);
    g_join_says = false;
    if (!started) SayOnPage(kSayRefused);
    return started;
}

// A Join's name lookup answered (FollowStep, under g_mutex): the Join goes on with it, as the player's or the
// planner's own (g_auto_join, the name retry as when it was asked); one try for auto-rejoin, as before.
void JoinLooked() {
    if (!g_join_wait) return;
    std::optional<CoopClipboard::Done> d = LookupJobs().Take(g_join_wait->ticket);
    if (!d) return;
    const JoinWait w = std::move(*g_join_wait);
    g_join_wait.reset();
    g_looked_up.emplace_back(w.name, d->ok ? d->text : std::nullopt);
    g_auto_join = w.auto_join;
    g_name_retry = w.name_retry;
    g_join_says = w.says;
    g_save_done = w.save_done;
    g_resuming = true;
    const bool started = Join(w.text, w.keeps, w.asker);
    g_resuming = false;
    g_save_done = false;
    g_join_says = false;
    g_auto_join = false;
    g_name_retry = false;
    if (!g_join_wait) g_looked_up.clear();   // (done: a later Join looks up afresh)
    if (!started && w.says) SayOnPage(kSayRefused);
}

// The menu on its main page, the settings as the files have them now (Host reads them from the menu), no note.
void FreshMain() {
    g_request_outcome.Forget();   // (a page's own Host or Join: the chat line is not for it; RequestNow asks after this)
    ShowFiles(ReadOptions());
    g_menu.Open(CoopPauseMenu::Page::kMain);
    RefreshSession(true);
}

void HostHere();        // (HostNow and JoinPasteNow, with g_mutex held)
void JoinPasteHere();

// The launcher's request done: the page's own Host or Join (every refusal is theirs). FollowStep, under g_mutex, so no
// press of the player's comes between it and what is kept of it.
void RequestNow(CoopSessionRequest::Action action, std::uint64_t now) {
    LOG_INFO(Core, "coop: multiplayer tab: the launcher's request: done now");
    if (action == CoopSessionRequest::Action::trial) {
        // (the settings read again as for a Host: the arena is the menu's, SetArena in SessionNow; then Start run's own
        // call, which reads everything anew and says each refusal and each step in the chat)
        FreshMain();
        if (!CoopCoreSwitches::TrialSwitch()) {   // (LICHII_COOP_TRIAL=0: no row, and MenuStart does nothing)
            CoopHook::LocalNotice("Trial of Courage: Not on this version.");
            return;
        }
        CoopRogueModule::MenuStart();
        return;
    }
    const CoopSessionRequest::Outcome::Facts before = RequestFacts(Status());
    action == CoopSessionRequest::Action::host ? HostHere() : JoinPasteHere();
    g_request_outcome.Asked(before, now);
    if (action == CoopSessionRequest::Action::host && g_request.TrialPage()) {
        g_request_page.Asked(before.session, g_session);
    }
}

// The Trial's Start run and page can be pressed as by hand: the title's buttons are up (for the menu's rows and for the
// save folder alike), or a file is played and Link stands in it (MenuStart's two cases).
bool TrialReady() {
    if (CoopTitle::Up() && CoopSave::TitleUp()) return true;
    CoopHook::MapView v;
    return !CoopSave::OnTitle() && CoopHook::CurrentMapView(v) && v.link;
}

// Not under g_mutex. The page open already (the title's, the - menu's) goes to it; else on the title's own buttons, else
// in the overlay.
void OpenTrialPage() {
    LOG_INFO(Core, "coop: multiplayer tab: the launcher's request: hosting: the Trial of Courage page opens");
    if (NativeOpen()) {
        NativeGo(CoopPauseMenu::Page::kTrial);
    } else if (!CoopTitle::Up() || !CoopTitle::AskTrialPage()) {
        Open(CoopPauseMenu::Page::kTrial);
    }
}

}  // namespace

bool ByLauncher() {
    MenuLock lock(__func__);
    return LauncherLive();
}

bool HostStarted() {
    MenuLock lock(__func__);
    return g_doing == "hosting";
}

void HostNow() {
    MenuLock lock(__func__);
    HostHere();
}

namespace {
void HostHere() {
    FreshMain();
    LOG_INFO(Core, "coop: multiplayer tab: host from the pause menu's Multiplayer page");
    if (LauncherLive()) {   // (the Host page says why: LauncherLines; not in a game: Host() ends it first)
        LOG_INFO(Core, "coop: multiplayer tab: not hosting: co-op came with the game's start");
        SayOnPage(kSayLauncher);
        return;
    }
    if (!Host()) {
        SayOnPage(kSayRefused);
    }
}
}  // namespace

void LeaveNow() {
    MenuLock lock(__func__);
    Act(Request{Request::Kind::kLeave, {}});
}

void JoinPasteNow() {
    MenuLock lock(__func__);
    JoinPasteHere();
}

namespace {
void JoinPasteHere() {
    FreshMain();
    LOG_INFO(Core, "coop: multiplayer tab: join with the clipboard's code from the pause menu's Multiplayer page");
    if (LauncherLive()) {   // (not in a game: Join() ends it first, row 170)
        SayOnPage(kSayLauncher);
        return;
    }
    const std::uint64_t session = g_session;
    // (the text comes a moment later, under g_mutex: a Host or Join started meanwhile wins)
    PasteThen([session](std::optional<std::string> clip) {
        if (session != g_session) return;
        std::string line = CoopTitleMenu::OneLine(clip.value_or(std::string()));
        const auto first = line.find_first_not_of(' ');
        line = first == std::string::npos ? std::string() : line.substr(first, line.find_last_not_of(' ') - first + 1);
        if (line.empty()) {
            g_menu.SetNote({clip ? "Copy your friend's code first, then choose Paste code and join." : kClipboardUnread});
            SayOnPage(kSayRefused);
            return;
        }
        if (CoopTitleMenu::RelayLineWithoutPassword(line)) {
            // (an older host's room line: the room, not its password; Join alone would only say "type the password")
            LOG_INFO(Core, "coop: multiplayer tab: join: the pasted relay line has no join password after it");
            g_menu.SetNote({"That room line has no password after it. Ask the host for the join password, then "
                            "type the room and the password in Join a game."});
            SayOnPage(kSayRefused);
            return;
        }
        JoinOrSay(line);
    });
}
}  // namespace

bool TrialAsked() {
    return g_trial_asked.load(std::memory_order_relaxed);
}

bool AutoRejoin() {
    MenuLock lock(__func__);
    return g_auto_rejoin_on;
}

std::string Relay() {
    return ReadOptions().relay;
}

bool ListRoom() {
    return ReadOptions().list_room;   // (the files' setting: the menu's are defaults until it opens)
}

void StartedWith(const CoopTitleMenu::Options& options) {
    MenuLock lock(__func__);
    g_menu.StartedWith(options);
    g_host_bind = options.server_bind;   // (a launcher's server read the file at this start)
}

void SetListRoom(bool on) {
    MenuLock lock(__func__);
    ShowFiles(ReadOptions());   // (the files' settings: Save writes what differs from them)
    CoopTitleMenu::Options o = g_menu.options();
    o.list_room = on;
    g_menu.Edit(o);   // (this menu's change, as its own rows make them)
    LOG_INFO(Core, "coop: multiplayer tab: this game's room {} the relay's public list when it hosts (from the pause "
                   "menu's Multiplayer page)", on ? "goes on" : "stays off");
    Save();
}

void RejoinAfterRestart(bool due) {
    g_rejoin_due = due;
}

void RejoinForMods(bool due) {
    g_rejoin_due_mods = due;
}

bool AutoRejoining() {
    MenuLock lock(__func__);
    return g_rejoin.Retrying();
}

bool SetHostPort(int port) {
    MenuLock lock(__func__);
    if (port < 1 || port > 65535) return false;
    ShowFiles(ReadOptions());   // (the files' settings: Save writes what differs from them)
    CoopTitleMenu::Options o = g_menu.options();
    o.host_port = static_cast<std::uint16_t>(port);
    g_menu.Edit(o);   // (this menu's change, as its own rows make them)
    Save();
    const bool again = g_doing == "hosting" && !g_coop_on;
    LOG_INFO(Core, "coop: multiplayer tab: the port when hosting is {} now (from the pause menu's Multiplayer page){}", port,
             again ? ": hosting again on it" : "");
    if (again && !Host()) SayOnPage(kSayRefused);
    return true;
}

std::string RoomName() {
    return ReadOptions().relay_room;
}

bool SetRoomName(const std::string& name) {
    MenuLock lock(__func__);
    if (!name.empty() && !CoopTitleMenu::RoomNameOk(name)) return false;
    ShowFiles(ReadOptions());   // (the files' settings: Save writes what differs from them)
    CoopTitleMenu::Options o = g_menu.options();
    o.relay_room = name;
    g_menu.Edit(o);   // (this menu's change, as its own rows make them)
    Save();
    LOG_INFO(Core, "coop: multiplayer tab: the room name {} (from the pause menu's Multiplayer page; from the next "
                   "Host on)", name.empty() ? "cleared" : "set");
    return true;
}

bool SetJoinPassword(const std::string& typed, std::string* why) {
    MenuLock lock(__func__);
    return TakeJoinPassword(typed, why);
}

bool SetRelay(const std::string& relay) {
    MenuLock lock(__func__);
    if (!relay.empty() && !CoopTitleMenu::RelayOk(relay)) return false;
    ShowFiles(ReadOptions());   // (the files' settings: Save writes what differs from them)
    CoopTitleMenu::Options o = g_menu.options();
    o.relay = relay;
    g_menu.Edit(o);   // (this menu's change, as its own rows make them)
    Save();
    LOG_INFO(Core, "coop: multiplayer tab: the relay {} (from the pause menu's Multiplayer page)", relay.empty() ? "cleared" : "set");
    return true;
}

void SetAutoRejoin(bool on) {
    MenuLock lock(__func__);
    ShowFiles(ReadOptions());   // (the files' settings: Save writes what differs from them)
    CoopTitleMenu::Options o = g_menu.options();
    o.auto_rejoin = on;
    g_menu.Edit(o);   // (this menu's change, as its own rows make them)
    g_auto_rejoin_on = on;
    LOG_INFO(Core, "coop: multiplayer tab: auto-rejoin {} from the pause menu's Multiplayer page", on ? "on" : "off");
    Save();
}

void JoinLanNow(const std::string& address, std::uint16_t port, const std::string& password) {
    MenuLock lock(__func__);
    FreshMain();
    LOG_INFO(Core, "coop: multiplayer tab: join a game on this network from the pause menu's Multiplayer page");
    if (LauncherLive()) {   // (not in a game: Join() ends it first, row 170)
        SayOnPage(kSayLauncher);
        return;
    }
    // (the same-network line: "<address>:<port> <password>", as the host's Copy network address gives it)
    const std::string line = address + ":" + std::to_string(port) + (password.empty() ? std::string() : " " + password);
    JoinOrSay(line);
}

bool RelaySet() {
    // (the files' settings: the menu's own are its defaults until it opens; read only while the Join view shows)
    return !ReadOptions().relay.empty();
}

void JoinRoomNow(const std::string& room, const std::string& password) {
    MenuLock lock(__func__);
    FreshMain();
    LOG_INFO(Core, "coop: multiplayer tab: join a room by its name from the pause menu's Multiplayer page");
    if (LauncherLive()) {   // (not in a game: Join() ends it first, row 170)
        SayOnPage(kSayLauncher);
        return;
    }
    const std::string relay = g_menu.options().relay;
    if (relay.empty()) {
        g_menu.SetNote({"No relay is set in coop-options.ini (relay = ...), so a room name has nowhere to be found. "
                        "Ask your host for their whole room@relay line and paste it."});
        SayOnPage(kSayRefused);
        return;
    }
    // (the line friends type into Join: "<room>@<relay> <password>", docs/play-online.md)
    JoinOrSay(room + "@" + relay + (password.empty() ? std::string() : " " + password));
}

bool Rejoin(std::string* host) {
    const std::string coop = ReadText(CoopIni());
    const auto code = CoopTitleMenu::IniGet(coop, "last_invite");
    if (host != nullptr) *host = CoopTitleMenu::IniGet(coop, "last_host").value_or("");
    return code && !code->empty();
}

void RejoinNow() {
    MenuLock lock(__func__);
    FreshMain();
    LOG_INFO(Core, "coop: multiplayer tab: the last game again from the pause menu's Multiplayer page");
    const std::string code = CoopTitleMenu::LastInvite(ReadText(CoopIni()), g_start_line);
    const bool live = LauncherLive();   // (not in a game: Join() ends it first, row 170)
    if (live || code.empty()) {
        if (!live) g_menu.SetNote({"No last game to join again: paste your friend's code."});
        SayOnPage(live ? kSayLauncher : kSayRefused);
        return;
    }
    JoinOrSay(code);
}

void PasteAnswerNow() {
    MenuLock lock(__func__);
    FreshMain();   // (first: opening clears the page's note)
    LOG_INFO(Core, "coop: multiplayer tab: paste answer from the pause menu's Multiplayer page");
    Act(Request{Request::Kind::kPasteAnswer, {}});
    SayOnPage("The answer code was taken.");
}

namespace {

// The page's own note (PageCopyNow's result) and when it was set; under g_mutex.
std::string g_page_note;
std::uint64_t g_page_note_ms = 0;
inline constexpr std::uint64_t kPageNoteMs = 4000;

void SetPageNote(std::string note) {
    g_page_note = std::move(note);
    g_page_note_ms = NowMs();
}

}  // namespace

void PageCopyNow(PageCopy what) {
    MenuLock lock(__func__);
    const HosCoopStatus st = Status();
    std::string text;
    std::string words;
    switch (what) {
    case PageCopy::kCode:
        // (a relay room's name first: friends type it; then the relay's join code, then the invite code)
        text = ShareCode(st, true);   // (a relay line with the join password after it: a friend's paste joins at once)
        words = ShareWords(st);
        break;
    case PageCopy::kAnswer:
        text = st.answer;
        words = "answer code";
        break;
    case PageCopy::kLan:
    case PageCopy::kVpn: {
        const bool vpn = what == PageCopy::kVpn;
        if (st.state != HOS_COOP_HOSTING || st.port == 0) {
            SetPageNote("The server is not up yet");
            return;
        }
        // (as the menu's Same network / VPN rows: the first address of that kind, the port and the password)
        const auto cards = CoopFiles::KeptLocalCards(NowMs());   // (fps-spike-0121: read off the frame)
        if (!cards) {
            SetPageNote(kNetworksReading);
            return;
        }
        if (HostThisPcOnly() || CoopTitleMenu::ThisPcAddress(g_host_bind)) {
            SetPageNote("Only this PC can join.");
            return;
        }
        const CoopTitleMenu::LanSplit split = CoopTitleMenu::SplitLan(*cards);
        const auto addresses = CoopTitleMenu::HeardAddresses(vpn ? split.vpn : split.home, g_host_bind);
        if (addresses.empty()) {
            SetPageNote(vpn ? "No VPN address found" : "No network address found");
            return;
        }
        text = CoopTitleMenu::LanJoinText(
            addresses.front().address, st.port,
            CoopTitleMenu::LanLinePassword(addresses.front().address, st.password, st.same_network_open != 0));
        words = vpn ? "VPN line" : "network line";
        break;
    }
    }
    if (text.empty()) {
        SetPageNote("No " + words + " yet");
        return;
    }
    LOG_INFO(Core, "coop: multiplayer tab: the {} copied from the pause menu's Multiplayer page", words);
    const std::uint64_t session = g_session;
    // (on Linux the result comes a moment later, under g_mutex: a Host or Join started meanwhile drops it)
    CopyThen(text, [session, words](bool ok) {
        if (session != g_session) return;
        SetPageNote(ok ? "Copied the " + words : "No clipboard here");   // (the rows fit 24 letters: kRowChars)
    });
}

std::string PageNote() {
    MenuLock lock(__func__);
    return NowMs() - g_page_note_ms < kPageNoteMs ? g_page_note : std::string();
}

// The autotest's in-game host (CoopHostMenu::ParseTestHost): the Multiplayer page's Host, on the harness's port and
// password, a private game with no router port or invite, and no relay unless the harness names its relay room. The host thread listens on 127.0.0.1 only.
bool TestHost() {
    const char* text = std::getenv(CoopHostMenu::kTestHostEnv);
    const auto test = text != nullptr ? CoopHostMenu::ParseTestHost(text) : std::nullopt;
    if (!test) {
        LOG_WARNING(Core, "coop: multiplayer tab: test host: {} is not PORT:PASSWORD: not hosting", CoopHostMenu::kTestHostEnv);
        return false;
    }
    MenuLock lock(__func__);
    FreshMain();
    // (as the page's Host row, HostNow: refused only while that co-op is in a game; a server line naming no server
    // running, row 170, is ended by Host() and the test hosts, as a player's press there does)
    if (LauncherLive()) {
        LOG_WARNING(Core, "coop: multiplayer tab: test host: co-op came with the game's start and is in a game: not hosting");
        return false;
    }
    CoopTitleMenu::Options o = g_menu.options();
    o.host_port = test->first;
    o.password = test->second;
    o.public_game = false;
    o.friends_only = false;
    o.approve_joins = false;
    o.relay.clear();
    o.relay_key.clear();
    o.relay_room.clear();
    o.list_room = false;
    // (the harness's relay room, both or neither: a private room on its loopback relay, as a player's Room name row)
    const char* relay = std::getenv(CoopHostMenu::kTestRelayEnv);
    const char* room = std::getenv(CoopHostMenu::kTestRelayRoomEnv);
    if (relay != nullptr || room != nullptr) {
        if (relay == nullptr || room == nullptr || *relay == 0 || !CoopTitleMenu::RelayOk(relay) ||
            !CoopTitleMenu::RoomNameOk(room)) {
            LOG_WARNING(Core, "coop: multiplayer tab: test host: {} and {} want a relay host:port and a room name: not hosting",
                        CoopHostMenu::kTestRelayEnv, CoopHostMenu::kTestRelayRoomEnv);
            return false;
        }
        o.relay = relay;
        o.relay_room = room;
        LOG_INFO(Core, "coop: multiplayer tab: test host: private room {} on relay {}", o.relay_room, o.relay);
    }
    LOG_INFO(Core, "coop: multiplayer tab: test host on port {} (Multiplayer > Host, as the page's Host row)", o.host_port);
    return Host(o, true);
}

std::string MenuState() {
    MenuLock lock(__func__);
    if (!g_shown && !g_native) return "closed";
    return CoopPauseMenu::PageWord(g_menu.page());
}

CoopMenuState::Tab MenuTab() {
    MenuLock lock(__func__);
    CoopMenuState::Tab tab;
    if (!g_shown && !g_native) return tab;
    tab.open = true;
    tab.page = CoopPauseMenu::PageWord(g_menu.page());
    tab.view = g_menu.view();
    return tab;
}

// A test's page opened where a player has it now (C #145), by F1's rule (coop_menu_tabs_rule.h OnF1, the same parts as
// coop_hookshot.cpp MenuNow): in free play co-op's home is the game's - menu, so the Multiplayer tab there on the page's
// view (CoopPauseTab::OpenMultiplayerOn, F1's own run); elsewhere (the title, an event, a load) or with a pack without
// our - tabs, Longshot's menu on co-op's tab (Open). The f9f3b9c26 gate: in free play Open's want was lost, because
// Longshot's menu carries no co-op tab then (LongshotTabs 0) and takes a want only below its tab count (Longshot
// gpu/vk/vk_menu.cpp coop_want < coop_tabs), so host170's and test_menu_pages' pages never came.
static void OpenAsPlayer(CoopPauseMenu::Page page) {
    static const bool has_pack = CoopPuppetConfig::HasPack();
    CoopMenuTabsRule::Now now;
    now.minus_tabs = has_pack && !CoopPauseTab::NoMinusTabs();
    now.minus_now = now.minus_tabs && CoopPauseTab::MinusMenuNow();
    now.tab_shown = TabShown();
    if (CoopMenuTabsRule::OnF1(now) == CoopMenuTabsRule::F1::kMinusMenu && CoopPauseTab::OpenMultiplayerOn(page)) {
        LOG_INFO(Core, "coop: test menu: {}: the - menu's Multiplayer tab (free play: co-op's home there)",
                 CoopPauseMenu::PageWord(page));
        return;
    }
    // (why not the - menu, for the test's log: gate-ui-epona-0121 had only 'opened on a page' to go by)
    LOG_INFO(Core, "coop: test menu: {}: Longshot's menu on co-op's tab (our - tabs {}, the - menu can open now {}, "
                   "a co-op tab shows {})",
             CoopPauseMenu::PageWord(page), now.minus_tabs ? "yes" : "no", now.minus_now ? "yes" : "no",
             now.tab_shown ? "yes" : "no");
    Open(page);
}

bool TestMenu(const std::string& page) {
    if (page.rfind("hold release ", 0) == 0) {   // (row 299 probe: the game's own release of PauseMgr hold N)
        return CoopPauseWorld::TestRelease(page.substr(13));
    }
    if (page == "world on" || page == "world off") {   // (row 299 phase 1: the host's "World runs in menus" now)
        CoopPauseWorldMode::TestSet(page == "world on");
        LOG_INFO(Core, "coop: test menu: world runs in menus {} (in force: {})", page == "world on" ? "on" : "off",
                 CoopPauseWorldMode::InForce() ? "on" : "off");
        return true;
    }
    if (page == "host") {
        return TestHost();
    }
    if (page == "paste") {   // (the Multiplayer page's "Paste code and join", with this PC's clipboard)
        // (the row is on the Multiplayer page: a player has it open, and the refusal note is drawn there, so the test
        // opens it too; the note is then on screen for a shot)
        OpenAsPlayer(CoopPauseMenu::Page::kMain);
        JoinPasteNow();
        return true;
    }
    if (page == "customize") {
        OpenAsPlayer(CoopPauseMenu::Page::kCustomize);
        return true;
    }
    if (page == "main") {   // (the Multiplayer page opened, nothing pressed: its rows for a shot, row 170)
        OpenAsPlayer(CoopPauseMenu::Page::kMain);
        return true;
    }
    if (page == "window") {   // (the Squadala window, as its own key does: F1 on v3, F5 on v4; that key needs the game's window in front)
        WantMultiplayerTab();
        LOG_INFO(Core, "coop: test menu: the Squadala window asked for");
        return true;
    }
    // `menu open PAGE` (B #138, port-g7; CoopTestInput::kMenuPages): any page of the tab opened and nothing pressed, for
    // its shot, by the path the title's rows open a page (coop_title.cpp, kRowPages -> CoopPause::Open): Menu::Open, the
    // main page and then the page's own row decided, as a player's press of it (coop_pause_menu.cpp Menu::Open).
    if (page.rfind("open ", 0) == 0) {
        static const std::pair<std::string_view, CoopPauseMenu::Page> kPages[] = {
            {"main", CoopPauseMenu::Page::kMain},         {"host", CoopPauseMenu::Page::kHost},
            {"join", CoopPauseMenu::Page::kJoin},         {"local", CoopPauseMenu::Page::kLocal},
            {"settings", CoopPauseMenu::Page::kSettings}, {"commands", CoopPauseMenu::Page::kCommands},
            {"customize", CoopPauseMenu::Page::kCustomize}, {"find", CoopPauseMenu::Page::kFind},
            // design-menu-ux 3.1 (G2b): the tree's new pages (CoopTestInput::kMenuPages; not kQuestion: only a row asks)
            {"your-game", CoopPauseMenu::Page::kYourGame}, {"invite", CoopPauseMenu::Page::kInvite},
            {"connection", CoopPauseMenu::Page::kConnection}, {"rules", CoopPauseMenu::Page::kRules},
            {"set-you", CoopPauseMenu::Page::kSetYou}, {"set-voice", CoopPauseMenu::Page::kSetVoice},
            {"set-controls", CoopPauseMenu::Page::kSetControls}, {"dpad", CoopPauseMenu::Page::kDpad}, {"set-map", CoopPauseMenu::Page::kSetMap},
            {"set-hosting", CoopPauseMenu::Page::kSetHosting}, {"set-game", CoopPauseMenu::Page::kSetGame},
            {"who-can-join", CoopPauseMenu::Page::kWhoCanJoin}, {"down-but-not-out", CoopPauseMenu::Page::kDownButNotOut},
            {"shared-items", CoopPauseMenu::Page::kSharedItems}, {"difficulty", CoopPauseMenu::Page::kDifficulty},
            {"game-modes", CoopPauseMenu::Page::kGameModes},
            {"hv-setup", CoopPauseMenu::Page::kHvSetup},
            {"hv-rules", CoopPauseMenu::Page::kHvRules},
            {"address", CoopPauseMenu::Page::kAddress},       {"find-options", CoopPauseMenu::Page::kFindOptions},
            {"trial", CoopPauseMenu::Page::kTrial},
            {"trial-feats", CoopPauseMenu::Page::kTrialFeats},
            {"report", CoopPauseMenu::Page::kReport},
            {"custom-difficulty", CoopPauseMenu::Page::kCustomDifficulty}};
        const std::string_view which = std::string_view(page).substr(5);
        for (const auto& [word, at] : kPages) {
            if (which == word) {
                OpenAsPlayer(at);
                return true;
            }
        }
        return false;
    }
    if (page == "close") {
        g_wanted = HOS_COOP_MENU_WANT_CLOSE;
        return true;
    }
    if (page == "report") {   // (the window's Report a problem key, from where the window hands it over: ReportKey. The
        // picture is the file Longshot's own would be, when the test put one there; the key press, Longshot's screenshot
        // and the window's message are not run)
        const std::filesystem::path shot =
            CoopFiles::BugReports().parent_path() / "screenshots" / "system" / "squadala" / "report.png";
        std::error_code ec;
        const bool there = std::filesystem::is_regular_file(shot, ec);
        LOG_INFO(Core, "coop: test menu: report: the report key's call, {}", there ? "with report.png" : "no picture");
        ReportKey(there ? std::optional<std::string>(CoopFiles::Utf8Path(shot)) : std::nullopt);
        return true;
    }
    if (page == "leave") {   // (remount-leave: the Multiplayer page's Leave row, as a player leaves)
        LeaveNow();
        return true;
    }
    // gear-link: "look KEY=VALUE" (coop_testinput's `menu look`): that part chosen as the Customize page chooses a
    // look (ChooseLookParts' SetPending) and worn as when the menu closes (ApplyOnUnpause); VALUE "none" unsets it.
    if (page.rfind("look ", 0) == 0) {
        const std::string spec = page.substr(5);
        const std::size_t eq = spec.find('=');
        if (eq == std::string::npos) return false;
        const std::string key = spec.substr(0, eq), value = spec.substr(eq + 1);
        for (const CoopLook::PartInfo& info : CoopLook::Parts()) {
            if (info.part == CoopLook::Part::tunic || key != info.key) continue;
            CoopLook::Look look = CoopLook::Shown();
            if (value == "none") {
                look[info.part] = std::nullopt;
            } else {
                std::vector<std::string> errors;
                const CoopLook::Look one = CoopLook::ReadParts("look_" + key + " = " + value + "\n", &errors);
                if (!one[info.part]) return false;
                look[info.part] = one[info.part];
            }
            ChooseLookParts(look);
            WearChosenLook();
            return true;
        }
        return false;
    }
    return false;
}

}  // namespace CoopPause
