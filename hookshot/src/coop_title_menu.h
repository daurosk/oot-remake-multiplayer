// SPDX-License-Identifier: GPL-3.0-or-later
// What the Multiplayer tab of Hookshot's menu works with (coop_pause_menu.h,
// docs/hookshot.md "The Multiplayer tab"): the settings files, what the Join
// field may hold, Host's and Join's status in plain words, the addresses for
// friends on the same network, and the host's save loaded in one step at the
// title after a join (SaveWait). Logic only (no game, no files, no
// processes), so the tests drive it. The name is from the title screen's
// menu, where all of it began.
#pragma once

#include <functional>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop_aim_stick.h"
#include "coop_dpad_slots.h"

namespace CoopTitleMenu {

// ---------------------------------------------------------------------------
// Settings files: `key = value` lines (coop.ini beside longshot.exe, the kit's
// coop-options.ini). Comments and everything else are kept as they are.

// The value of the last line `key = value` without a '#' or ';' in front (the
// key as written: coop-options.ini's are lower case, its LICHII_COOP_* upper
// case). A comment after the value (" # mine") is not part of it. Nothing
// when no such line is there.
std::optional<std::string> IniGet(std::string_view text, std::string_view key);
// `text` with `key` set: the line that has it now (the first; later ones are
// commented out), else the first commented-out line of that key ("# color =
// blue") made the line, else a new line at the end. `spaced`: "key = value"
// (coop-options.ini's own keys and coop.ini), else "KEY=value" (as the kit
// writes the LICHII_COOP_* switches). Keeps the file's line ends (CRLF when
// it has them).
std::string IniSet(std::string_view text, std::string_view key, std::string_view value, bool spaced);
// `text` with every line that sets `key` commented out ("# " in front): the
// default comes back.
std::string IniUnset(std::string_view text, std::string_view key);

// One player's own settings where several games share one kit (local co-op's
// <game>\local-players\playerN, Nucleus Co-op's instances): coop-player.ini
// beside that game's longshot.exe holds them, the kit's coop-options.ini the
// rest, so a setting changed in the kit reaches every game.
// PlayerOptionsDir: the folder of that coop-player.ini. v3: the game's folder
// (game_dir). Longshot 4 (profile, LONGSHOT_PROFILE, set): the profile's own
// <profile>\squadala, where the kit writes it (local-coop.ps1
// Write-KitLocalPlayer), as every profile's game shares one game folder, the
// module home. (Read beside the module home, player 2's pad 2 and keyboard off
// were never seen: game 2 read every controller and the keyboard.)
std::filesystem::path PlayerOptionsDir(const std::filesystem::path& game_dir, const std::filesystem::path& profile);
// Whether `key` is one of them: the controller, its aim stick mode, the keyboard, the look.
bool PlayerKey(std::string_view key);
// Whether `key` is one of this game's own view options, "own, else the kit's"
// (design-local-coop-remember-0143 phase 3): the HUD look, the chat key
// and background, the players list, the map's players and names. Each is read only by this game's
// own picture and input (the module's env at start, coop_hud, coop_hookshot).
// LICHII_COOP_TUNICS is not one: the kit's scripts read it too (kit-paths.ps1
// Your own Link's colour), so it stays the kit's, shared.
bool ViewKey(std::string_view key);
// The kit's text with the player's lines over it: each player key as
// coop-player.ini has it, or unset (the kit's value is another player's);
// each view key as coop-player.ini has it, else the kit's line as it is.
std::string WithPlayerOptions(std::string_view kit, std::string_view player);
// `merged` (WithPlayerOptions' text after an edit) back into the two files:
// `kit` (in: the kit's text before) gets every other line, its own player and
// view keys kept as they were; `player` (in: coop-player.ini's text before, may
// be empty) the player keys `merged` sets, and each view key it had already or
// that `merged` now gives another value than the kit's (none: the kit's, so a
// game that never changed one keeps following the kit).
void SplitPlayerOptions(std::string_view merged, std::string& kit, std::string& player);

// ---------------------------------------------------------------------------
// What the Settings page edits.

// The colours coop-options.ini's `color` takes (coop_colors.h names), after
// "" (none: the player number's colour).
const std::vector<std::string>& Colours();
// The chat box's keys to choose from (LICHII_COOP_CHAT_KEY): "T" (the
// default), a few free letters, F2 to F4 and "off".
const std::vector<std::string>& ChatKeys();

inline constexpr std::size_t kMaxNameChars = 16;   // coop_settings.h
inline constexpr std::size_t kMaxPasswordBytes = 128;
inline constexpr int kMinPlayers = 2, kMaxPlayers = 16;   // a session's size (protocol 11: up to 16)
inline constexpr std::uint16_t kDefaultPort = 27510;
// The relay a kit uses when coop-options.ini names none, or an empty one (relay = ...): the co-op project's own, run by
// its maintainer (given 2026-11-20). It cannot be removed: clearing the Relay row (Co-op Settings) goes back to it. A
// player may use another (a relay line of their own, or the row typed).
inline constexpr const char* kDefaultRelay = "159.54.182.85:27530";
inline constexpr const char* kDefaultRelayName = "Squadala relay";   // (what the Relay row shows for it)
// A room name the relay takes: 3 to 24 letters, digits, - or _ ("": none).
bool RoomNameOk(std::string_view room);
// A relay line: host[:port] (a host of letters, digits, '.' and '-'; a port from 1 to 65535), at most 128 bytes
// ("": the kit's default).
bool RelayOk(std::string_view relay);

// A name the server takes: 1 to 16 characters (code points), no control
// characters. Spaces at the ends do not count.
bool NameOk(std::string_view name);
// A join password the server takes: 1 to 128 bytes, no spaces or control
// characters.
bool PasswordOk(std::string_view password);

// Trial of Courage: whether a run has arena shrines with no trial_shrines line (coop_rogue_shrine_game.h).
inline constexpr bool kTrialShrinesByDefault = true;

struct Options {
    std::string name = "Player";   // coop.ini name
    std::string colour;            // coop-options.ini color ("": the player number's); a tunic name, or the
                                   // file's own text when it is another colour (gray, #F82, rgb(...)): kept
    std::string colour_in_file;    // the color line's value as read: Write leaves the line alone while
                                   // colour still equals it (only a change of the colour row writes it)
    bool tunics = true;            // LICHII_COOP_TUNICS (0: everyone in green)
    bool hud = true;               // LICHII_COOP_HUD (0: the plain look)
    std::string chat_key = "T";    // LICHII_COOP_CHAT_KEY
    bool show_players = false;     // LICHII_COOP_SHOW_PLAYERS (the list always shown)
    bool pvp = true;               // pvp (the host's; no line: on, row 309)
    bool enhance = true;           // enhance = off (the host's: the fights' multiplayer changes; no line: on)
    bool party_wait = true;        // party_wait = off (the host's: wait for the party, docs/party-wait.md; no line: on)
    std::string local_layout;      // local_layout, local_fit (the Local co-op page's Layout and Picture rows;
    std::string local_fit;         // local-coop.ps1 reads them). "": no line, or a word it does not know (tile, fill)
    bool local_split = false;      // local_split = on (one game, the game's own views); read only. Longshot 3 only: on
                                   // Longshot 4 it is off whatever the line says (Read's longshot4; local-coop.ps1
                                   // Get-KitLocalSetupPlan -V4 starts no split screen there)
    bool approve_joins = false;    // approve_joins (the host's: each new player waits for /allow or /deny); read only
    // public_approve_joins = off (the host's, for a public game: Approve joins there; no line: on, as its password is
    // public and the room is on the open list, so a stranger waits for the host's answer: HostServiceConfig)
    bool public_approve_joins = true;
    // ask_new_players = off (design-perma-ban-0144 Phase 2; the host's: after a ban, players it has not played with
    // join without asking; no line: on, they wait for the host's answer)
    bool ask_new_players = true;
    bool gold_own = false;         // gold_skulltulas = own (the host's: Gold Skulltulas not shared; no line: shared)
    bool race = false;             // race = on (the host's race mode, coop_race_mode.h; no line: off)
    bool trial_feats_all = false;  // trial_feat_rewards = all (design-trial-feats-0153: our own Trial of Courage feats give
                                   // what they give without being done, coop_rogue_feats.h; no line: earned)
    bool floor_switches = true;    // floor_switches = off (the host's: coop_switch_stand_mode.h; no line: on)
    bool group_save_offer = true;    // group_save_offer = off (host and guest: a newer save of the host's game is offered
                                     // to it, CoopSave::SetGroupSaveOffer; no line: on; no menu row)
    bool pickups_shared = false;   // pickups = shared (the host's item pickup rule: coop_pickup_share.h; no line: not)
    bool pause_world = true;       // pause_world = off (the host's: coop_pause_world_mode.h; no line: on)
    // trial_arena = <scene> (design-rogue-core 3: Trial of Courage's arena; no line: BarinadeStage). From
    // design-rogue-field-arena F1 the Arena row writes it: HyruleField, or no line.
    std::string trial_arena;
    // trial_kit = <key> (design-trial-hero-kits-0153: the kit of our own next run, coop_rogue_kits.h; no line: the
    // Starter kit). Each player's own, a guest's too.
    std::string trial_kit;
    // trial_shrines = on / off (design-trial-arena-shrines-0153: arena shrines in the runs this game starts; the Shrines
    // row; no line: the default)
    bool trial_shrines = kTrialShrinesByDefault;
    coop::protocol::HvSettings hv;   // heroes_villains, hv_* (the host's Heroes vs Villains: coop_hv_mode.h; no line:
                                     // the default)
    bool same_network_open = true;    // the host's: on, the default, players from a private address join without
                                      // the join password; off (same_network_password = on), they need it too
    bool auto_rejoin = false;      // auto_rejoin (join the last friend's game again by itself: coop_auto_rejoin.h)
    bool match_host_mods = true;   // match_host_mods = off (a guest's mods are not switched to the host's:
                                   // coop_match_host.h; on, the default: no line)
    // LICHII_COOP_COME_BACK (design-join-load-place-0142 phase 3, "Come back where I left"): on unless 0; "start" (a
    // hand-set line, the design's fallback: the start point only, no place move) is kept as it is while on.
    bool come_back = true;
    bool come_back_start = false;
    int damage_taken = 100;        // damage_taken (our own "Damage taken", percent: coop_difficulty.h)
    bool reconnect = true;         // reconnect = off (a dropped friend's game tried again even with auto_rejoin off:
                                   // on by default, defaults-0130; no menu row, the ini line only; never written)
    bool original_game = false;    // original_game (from the next start: the game as it came, coop_original.h)
    bool list_room = false;        // list_room (hosting with a relay room: the room on the relay's public list)
    // public_game (the Host view's choice, remembered): on, a public game (anyone can join with no password,
    // through the relay only, listed in Public games; HosCoopHostOptions::public_game); off, the default, a
    // private game (friends with the password).
    bool public_game = false;
    // friends_only (design-lobby-sections-0144 phase 2; the third Who can join value, only with the Steam link): on, Steam
    // friends only (only the host's Steam friends see and join it; HosCoopHostOptions::friends_only); off, the default.
    // Wins over public_game.
    bool friends_only = false;
    // LICHII_COOP_STEAM (steam-opt-in-0151, Use Steam: the player's answer, CoopSteamLink::Choice): 0 not asked (no
    // line: nothing of Steam starts until the player says yes), 1 on, 2 off.
    int steam = 0;
    bool upnp = true;              // upnp (the host's router forward)
    std::string server_allow;      // server_allow and server_bind (the host's), as written: CoopHostMenu checks them;
    std::string server_bind;       // read only
    std::string password;          // server_password ("": a made one, kept with the room name: PasswordRoom)
    bool debug_panel = false;      // LICHII_COOP_DEBUG_PANEL
    bool cheats = false;           // LICHII_COOP_CHEATS
    int max_players = 4;           // max_players (the host's: 2 to kMaxPlayers)
    std::uint16_t host_port = kDefaultPort;  // server_port (the host's: 1 to 65535)
    bool voice = false;            // LICHII_COOP_VOICE (open or ptt: proximity voice chat; off or unset, the default: off, row 401)
    bool voice_ptt = false;        // push to talk: LICHII_COOP_VOICE=ptt (or an older on, 1); open: open mic, what turning it on gives
    std::string voice_key = "V";   // LICHII_COOP_VOICE_KEY as the Voice mode row names it (read only)
    std::string voice_mic;         // LICHII_COOP_VOICE_MIC: the voice's microphone by its name ("": the game's)
    bool map_players = true;       // LICHII_COOP_MAP (0: no other players on the minimap and the pause map)
    bool map_names = true;         // LICHII_COOP_MAP_NAMES (0: their icons without names)
    bool name_tags = true;         // LICHII_COOP_NAME_TAGS (0: no other player's name tag or edge arrow on this screen)
    // LICHII_COOP_AIM_STICK (design-n64-aim-stick-0152, "Aim with the left stick"): each seat's mode, "on,off,inverted,off"
    // in seat order (this game's first Link, then its extra local players); no line = every seat off (the default).
    // Never sent, and each game's own (PlayerKey).
    CoopAimStick::Modes aim_stick{};
    // LICHII_COOP_DPAD (Settings > Controls > D-pad): what each direction does, alone and with L held, per age
    // (coop_dpad_slots.h Write); no line = the game's own four. Never sent, and each game's own (PlayerKey).
    CoopDpadSlots::Choices dpad{};
    // LICHII_COOP_OTHERS_MODELS (design-custom-models-0145 phase 2, "Show others' custom models"; 0: every other player as
    // without a model, ours still worn and sent; from the next start). On by default: it shows only files this PC has.
    bool others_models = true;
    bool party_bar = false;        // LICHII_COOP_PARTY_BAR (1: the other players' health as a bar instead of hearts)
    bool chat_background = false;  // LICHII_COOP_CHAT_BACKGROUND (1: the dark band behind the chat's text; off by default)
    bool enemy_hearts = false;     // LICHII_COOP_ENEMY_HEARTS (1: the Z-targeted enemy's hearts at the top middle of the
                                   // HUD, design-enemy-health-display; off by default)
    std::string relay = kDefaultRelay;   // relay (host and join rooms through it, Host.bat's too; kDefaultRelay without a
                                   // line; Co-op Settings' Relay row writes it)
    std::string relay_key;         // relay_key (that relay's host key; read only)
    std::string relay_room;        // relay_room (a room name on the relay, issue 261; Co-op Settings' Room name)
    std::string list_name;         // list_name (the name list_room shows the room as; "": the room name; read only)

    // A ready room name for a public game ("forest-4821"): a plain word, a dash, four digits; `seed` any number
    // (the time), so each call can offer another.
    static std::string RandomRoomName(std::uint64_t seed);
    // From the two files' texts (a missing file: "").
    // `longshot4`: this game is a Longshot 4 game (LONGSHOT_PROFILE set): local_split = on does not count there, as the
    // launcher has it (one owner of that rule: the launcher starts no split screen on Longshot 4, so neither do the rows).
    static Options Read(std::string_view coop_ini, std::string_view options_ini, bool longshot4 = false);
    // The in-game Host's router forward (HosCoopHostOptions::upnp): coop-options.ini upnp = no counts there too, as
    // Host.bat has it (defaults-0130: it asked the router whatever the line said); never for the autotest's host.
    bool HostAsksRouter(bool test) const { return upnp && !test; }
    // The two files with these settings in them.
    void Write(std::string& coop_ini, std::string& options_ini) const;
    // Write, but in options_ini only the lines where these settings differ from `base` (the settings as this menu read
    // them: the rows it changed since). Games 2 to 4 of a PC and the setup window share coop-options.ini: a line another
    // of them wrote since this menu read the file stays (a stale copy never writes over a newer value). coop_ini (this
    // game's own) as Write.
    void WriteChanges(const Options& base, std::string& coop_ini, std::string& options_ini) const;
    // The settings a save puts in force at once, each only when it differs from `base` (WriteChanges' twin for the running
    // game). A start option (LICHII_COOP_PARTY_BAR=1 with no line in coop-options.ini) is in the menu's copy and in its
    // base (WithLaunchSwitches), so a save of something else, or the one Host makes, does not change it.
    struct Live {
        bool voice = false, voice_mic = false, chat_key = false, map = false, name_tags = false, aim_stick = false,
             enemy_hearts = false, party_bar = false, come_back = false, dpad = false, chat_background = false;
        bool operator==(const Live&) const = default;
    };
    Live LiveChanges(const Options& base) const;
    // The LICHII_COOP_* variables these settings stand for, as the kit's
    // launcher sets them from coop-options.ini (name, "" = not set), so they
    // count for this run when co-op has not started yet.
    std::vector<std::pair<std::string, std::string>> Environment() const;
    // LICHII_COOP_VOICE's value while voice is on: "ptt" for push to talk, else "open" (open mic).
    std::string VoiceMode() const;
};

// `options_ini` with every switch of the menu that was set before the game started (`launched`: a launcher's, a
// test's) written over the file's line: it wins, as at a kit start. Hosting from the menu sets every switch from the
// menu's own values, so a value the menu never read was wiped (LICHII_COOP_CHEATS after `menu host`).
std::string WithLaunchSwitches(
    std::string_view options_ini, const std::function<std::optional<std::string>(const std::string&)>& launched);

// Whether a saved look makes the tunic's colour the player's own: the file's `color` changed (`had` to `now`), or it is
// not the one a launcher gave (`given`): the file's own colour picked again, or "by player number", over a launcher's.
bool ColourTaken(const std::optional<std::string>& had, const std::optional<std::string>& now,
                 const std::optional<std::string>& given);

// The switches (Options::Environment names) that differ between what the menu showed and what it saves.
std::vector<std::string> ChangedSwitches(const Options& shown, const Options& saved);

// The join password Host makes when the host gives none (no server_password) is kept with the room name it was made for,
// so a friend's Join again still works after the host starts again: coop-options.ini kept_password and
// kept_password_room (Host.bat keeps the same two lines, kit-paths.ps1).
// The room name a private game's made password is kept with, in lower case as the relay has it; "": none is kept (a
// password of the host's own, a public game, Steam friends only, no relay or room name): a new one each time.
std::string PasswordRoom(const Options& o, bool friends_only);
// The password kept for `room` (PasswordRoom's), or "": none, another room's, or not one a host may use.
std::string KeptPassword(std::string_view options_ini, std::string_view room);
// coop-options.ini's text with `password` kept for `room` (one room's at a time); as it was for no room or a password
// no host may use.
std::string KeepPassword(std::string_view options_ini, std::string_view room, std::string_view password);

// coop.ini with what joining a server needs: server ("host:port"), name and
// the join password (an empty one: the line commented out).
std::string CoopIniFor(std::string_view coop_ini, std::string_view server, std::string_view name,
                       std::string_view password);

// The variables the kit's launcher sets from coop-options.ini (play.ps1
// Read-KitOptions): each LICHII_COOP_* and EDEN_NX2_* line without a '#', and
// `color` as LICHII_COOP_COLOR (none when empty). The module sets the ones not
// set already when the game was started without the launcher. In file order.
std::vector<std::pair<std::string, std::string>> KitVariables(std::string_view options_ini);

// ---------------------------------------------------------------------------
// What the Join page's field may hold.

struct JoinInvite {   // an invite code (coop_server --invite): the helper window joins
    std::string host;   // "203.0.113.5:27510"
    std::string password;
};
struct JoinAddress {   // a server's address (VPN, home network, port forward), then its join password
    std::string server;     // "host" or "host:port"
    std::string password;   // "" when none was typed after it
};
// The field's text as an invite code or an address (with the join password
// after a space: "25.1.2.3:27510 PASSWORD"), or one line saying what is
// wrong. `explain_code` turns an invite code's letters into the invite or the
// reason it is refused (server/nat_codes.hpp read_invite, given by the module,
// so this file needs no network code).
struct CodeResult {
    std::optional<JoinInvite> invite;
    std::string error;   // when there is no invite
    bool looks_like_code = false;
};
using JoinTarget = std::variant<JoinInvite, JoinAddress, std::string>;
JoinTarget ReadJoin(std::string_view typed, const CodeResult& code);
// Whether `typed` is shaped as a server address ("host" or "host:port", as
// coop-ini.ps1 Test-CoopServer).
bool AddressOk(std::string_view typed);
// A Join line ("<address>[ <password>]") whose address is a bare name: no '.', ':' or '@', and a room name's letters
// (RoomNameOk, 3 to 24). Such a name is a PC on the home network ("mypc") or a room on the relay ("forest-gang"):
// Join tries it as a PC first, then as a room (CoopPause's Join). Nothing for any other line, nor for a Steam code
// ("S-<code>": the Steam join, CoopSteamLink::IsSteamCode).
std::optional<std::string> BareJoinName(std::string_view join_line);
// Whether a join's address ("host[:port]", ReadJoin's JoinAddress server) has a name in it that the OS must look up
// (blocks, ~2.7 s for a name no PC has: CoopPause's Join does it off the game's threads). Not for an IPv4 address,
// a relay line ('@': the relay's own thread looks it up) or an empty host.
bool NeedsNameLookup(std::string_view server);
// That line through the relay: "<name>@<relay>[ <password>]".
std::string RoomJoinLine(std::string_view join_line, std::string_view relay);
// The line a host gives its friends for its relay room or join code ("<room or code>@<relay>", hos_coop_host.h's
// relay_room / relay_code): with the join password after it, as Join reads a line (ReadJoin), so a friend's paste joins
// at once. Without it a pasted room line was refused before the relay was ever asked ("type the join password"), and
// almost no guest reached a private room (private-lobby-fix, 2026-11-24). `relay_line` as it is when it has no '@'
// (an invite code holds its password already) or there is no password.
std::string RelayShareLine(std::string_view relay_line, std::string_view password);
// The code a host gives its friends: its relay room line, else the relay's join code line, else the invite code (which
// holds its password); "" none yet. `copied` (the clipboard) puts the join password after a relay line
// (RelayShareLine); shown (the Host page's Code row) it is bare: the password is shown only when the player asks.
// The host's Steam code (hos_coop_host.h steam_code, design-steam-relay-0144) comes first when there is one (owner,
// 12-16: "Steam code first on the Host screen when Steam runs"), with the join password after it when copied.
std::string HostShareText(std::string_view relay_room, std::string_view relay_code, std::string_view invite,
                          std::string_view password, bool copied, std::string_view steam_code = {});
// What HostShareText's line is, for the note after a copy: "room name", "join code" or "invite code". Every Copy row
// of the host's code takes its text from HostShareText and its words from here, so the clipboard always holds the
// code the row shows (fix-copy-code-wrong-0143: one row showed the relay's code and copied the invite code).
const char* HostShareWords(std::string_view relay_room, std::string_view relay_code, std::string_view steam_code = {});
// A Join line that names a relay room or join code ("<room or code>@<relay>") but no join password after it: the line
// an older host copied. Join cannot use it alone; the guest types the host's password.
bool RelayLineWithoutPassword(std::string_view join_line);
// Valid UDP port in 1..65535 (after trimming ends), or empty.
std::optional<std::uint16_t> ParsePort(std::string_view text);

// What Host or Join is doing, in plain words for the dialog (hos_coop_host.h's
// HOS_COOP_* state and HOS_COOP_PROBLEM_* problem): nothing about ports,
// addresses or passwords; what to do when it did not work.
struct HostView {
    bool host = false;      // hosting (else joining)
    int state = 0;          // HOS_COOP_*
    int problem = 0;        // HOS_COOP_PROBLEM_*
    int players = 0;
    bool invite_done = false;
    std::string invite;     // the code (host)
    bool code_shown = false;   // the Host page's Code row shows a code (the relay's room or code counts, HostShareText)
    std::string answer;     // the ANSWER CODE (guest, when the host could not be reached)
    bool copied = false;    // the code is on the clipboard
    // HOS_COOP_CONNECTED only says this game was told to connect: in_session is whether the session took it in
    // (WELCOME came), as the Lobby tab counts it; refused is why the session turned it away ("" it did not).
    bool in_session = true;
    std::string refused;
    std::string message;    // a failed join's own words (HosCoopStatus::message), for a problem with no plain text here
    bool banned = false;    // refused by the host's ban: joining again cannot work
    bool local_seat = false;   // a guest that is player 2-9 of a local co-op session on this PC (CoopLocalStart::LocalSeat)
    bool this_pc_only = false;   // hosting with a loopback server_bind: no other PC can reach the server
};
std::vector<std::string> PlainStatus(const HostView& v);
// A setting a running host's server does not take changed between the two: it counts at the next Host.
bool NextHostChange(const Options& before, const Options& after);
// Does a session run now, so the page may say "Co-op is on"? Not while one starts, and not after a refused or
// failed Host (the menu still counts that as "hosting", to show why on the Host page).
bool SessionRuns(int state, bool launcher);
// A local co-op seat's join line (player 2-9 of this PC's session: the kit's coop.ini, local-coop.ps1
// Write-KitLocalPlayer): "server:port password" as ReadJoin reads a typed line; nothing when its server line is unset.
// Player 1's game hosts on 127.0.0.1 only (OOT_COOP_LOCAL_HOST), so a code or address from its Host page never reaches it.
std::optional<std::string> LocalSeatJoinLine(std::string_view coop_ini);
// The join line of the game that co-op's start settings named, as the Join page writes one typed there: "host[:port]
// [password]", the port only when it is not the default. "" when the host is no address Join takes. A password Join
// cannot take (a space in it) is left out.
std::string StartJoinLine(std::string_view host, std::uint16_t port, std::string_view password);
// `start_line` (StartJoinLine) as coop.ini keeps it for "Join <host> again": without its password when coop.ini does not
// have that password already (it came by LICHII_COOP_PASSWORD only, which is never written to a file).
std::string KeptStartLine(std::string_view coop_ini, std::string_view start_line);
// coop.ini's last_invite as Join takes it: the password KeptStartLine left out is put back while this run knows it.
std::string LastInvite(std::string_view coop_ini, std::string_view start_line);
// 127.x.x.x or localhost: an address of this very PC.
bool ThisPcAddress(std::string_view host);
// The HOS_COOP_* state the menus show: a join told to connect is still joining until the session took it in, so
// the Multiplayer tab and the Lobby tab agree.
int ShownState(int state, bool host, bool in_session);
// Co-op that came with the game's start (coop.ini's server line: a launcher's or a test kit's Join): the menu started
// nothing, so its own state stays idle. A guest the session took in is joined; its Your game page said only
// "Connecting..." for ever (kit2 lanes, 2026-12-11). Its host is the same: the server lives outside this game, so it
// is a joined game the server named host (host_now), whether it hosts from the start or after a hand-over
// (fix-handover-host-page-0145: an idle state left it "Connecting..." with no Game rules).
int LauncherState(int state, bool launcher_live);
// A refusal reason for one menu row: the part before its first ':' (the full text is in the chat and the log).
std::string ShortReason(const std::string& reason);
// What was done to this player, as a sentence of its own ("The host took you out of the game.", "You were kicked by a
// vote."): kicked or banned.
// "" for every other reason, which turned a join away.
std::string HostSentence(const std::string& reason);
bool IsHostSentence(const std::string& line);   // (one of HostSentence's)
// The end note's first line: HostSentence, else "Turned away: <ShortReason>".
std::string TurnedAwayLine(const std::string& reason);
// The menus' line for a refusal: HostSentence, else "Your friend's game turned this one away: <ShortReason>."
std::string RefusedLine(const std::string& reason);

// Friends on the host's home network or on a VPN (Radmin VPN, Hamachi, Tailscale) join by address, not by the
// invite code (the code holds the host's internet address). The Host dialog's "Same network or VPN" row copies
// one line for them, "address:port password", which Join's code field takes as it is.
struct LanAddress {
    std::string address;   // IPv4, dotted
    std::string label;     // "Radmin VPN", "Hamachi", "Tailscale", "home network"
};
// "" for an address no friend can use (loopback, link-local, a public one).
std::string LanLabel(std::string_view ipv4);
// This PC's addresses a friend can use, VPN ones first; the rest dropped, no address twice.
std::vector<LanAddress> LanAddresses(const std::vector<std::string>& ipv4s);
std::string LanJoinText(std::string_view address, std::uint16_t port, std::string_view password);
// The Host dialog's lines for it: the first address's join text (copied: it is on the clipboard), the others.
std::vector<std::string> LanLines(const std::vector<LanAddress>& addresses, std::uint16_t port,
                                  std::string_view password, bool copied);

// The Host dialog's two rows for friends who join by address: "Same network" (this PC's home-network address, the
// card with the router first) and "VPN" (a VPN program's card: Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard,
// found by the card's name, so any address range it uses works).
struct LocalCard {
    std::string address;   // IPv4, dotted
    std::string adapter;   // the card's name and description as the system gives them ("" when it does not say)
    bool gateway = false;  // the card has a router (the default way out)
};
// The VPN program a card belongs to ("" when none): by its name ("Radmin VPN", "Hamachi Network Interface",
// "ZeroTier One Virtual Port", "Tailscale", "WireGuard Tunnel"; on Linux ham0, zt..., tailscale0, wg0).
std::string VpnLabel(std::string_view adapter);
struct LanSplit {
    std::vector<LanAddress> home;   // label "home network"; a card with a router first
    std::vector<LanAddress> vpn;    // label the VPN program's name
};
// `page` with server_allow and server_bind as coop-options.ini has them now: Host reads them at the press, not as they
// were when the page opened. Nothing else of the page changes.
Options WithAccessNow(Options page, std::string_view options_ini);

// The addresses a friend can use: with server_bind set the server hears no other.
std::vector<LanAddress> HeardAddresses(std::vector<LanAddress> addresses, std::string_view server_bind);
// A card without a name (the system did not say) counts as a VPN by its address range (LanLabel), as before.
LanSplit SplitLan(const std::vector<LocalCard>& cards);
// The password a friend's line for `address` carries: none when the host lets its own network in without it
// (same_network_open, the default since row 251) and the address is a private one, as the server decides by the
// friend's address (coop::server::is_same_network); else `password`.
std::string_view LanLinePassword(std::string_view address, std::string_view password, bool same_network_open);
// The lines each row shows (the first address's join text is on the clipboard when `copied`; without the password
// when LanLinePassword drops it, and the line above says so).
std::vector<std::string> HomeLines(const std::vector<LanAddress>& home, std::uint16_t port, std::string_view password,
                                   bool copied, bool same_network_open = false);
std::vector<std::string> VpnLines(const std::vector<LanAddress>& vpn, std::uint16_t port, std::string_view password,
                                  bool copied, bool same_network_open = false);

// After Join connects at the title: what the title's bottom-left line says
// while the host's save (lichii/hook/coop_save.h, the co-op folder) comes.
// Nothing is pressed for the player: they load a save themselves when the
// chat says Success (save::GuestNotices). The states:
// - wait: the save is not in yet. Only time on the title's menu with nothing
//   coming counts (not a menu over it, a file list, a transfer under way, a
//   hitch); after kWaitSaveMs of it: late.
// - late: still not here; the line says Continue plays the player's own save.
//   A save that comes now is still written and announced.
// - chose: the player picked a title button themselves (PlayerChose) while it
//   waited or was late: no line. Link in the game: done. Back on the title's
//   menu for kBackMs after it had gone (they backed out of their own file or a
//   new game): wait again (Tick::rearm: the host's save is offered again).
// - ready: the save is in and the game plays from the co-op folder: "load any
//   save" until Link is in the game (done).
// - own saves: race mode is on, so no host's save comes (row 378b): the line says whose save Continue plays, until
//   Link is in the game or the session ends. Nothing waits.
// - host none: the host has no save yet (until the session ends or Link is in the game). host gone: the host went
//   while it waited: the session ended, or the server made this game the host in its place (until Link is in the game,
//   or the player's own Host, Join or Leave: Stop). done: Link is in the game.
// Ready, own saves and host none end with the session (CoopSave's HomeFrame puts the game back on its own saves then)
// and once this game is made the host (the host left, the others stayed): no line outlives what it says.
class SaveWait {
public:
    static constexpr std::uint64_t kWaitSaveMs = 60000;    // title time with nothing coming, before "late"
    static constexpr std::uint64_t kStepGapMs = 1000;      // a longer gap between two looks counts as this much
    static constexpr std::uint64_t kBackMs = 1500;         // chose: back on the title this long, then wait again

    // What the module sees at one look (each pad poll).
    struct Input {
        bool host_save_ready = false;   // written whole, and the game plays from the co-op folder
        bool save_coming = false;       // parts coming in, or in and waiting for the title's menu
        bool title_up = false;          // the title's menu is up (TitleUp)
        bool in_game = false;           // Link is in the game
        bool session_live = true;       // the co-op session is on (CoopSave::SessionLive)
        bool hosting = false;           // this game is the session's host now (CoopSave::HostsSession)
    };

    // `rows_wait`: the title's co-op rows wait too (a Join from them). Not for a guest back on the title (A303): Leave
    // and the other rows stay open to it.
    void Start(std::uint64_t now_ms, std::string host, bool rows_wait = true);
    void Stop() { phase_ = Phase::kOff; }
    // The host ended the session and co-op leaves by itself (not the player's Leave): a wait for its save says so.
    // Every other line ends with the session, as on Stop.
    void HostEnded() {
        if (waiting()) {
            phase_ = Phase::kHostGone;
        } else if (phase_ != Phase::kHostGone) {
            phase_ = Phase::kOff;
        }
    }
    // The host has no save yet (a new game): stop waiting, say so.
    void NoSave() {
        if (waiting()) phase_ = Phase::kHostNone;
    }
    // Race mode: this guest plays its own save (CoopSave::KeepsOwnSaves): stop waiting, say so.
    void OwnSaves() {
        if (waiting()) phase_ = Phase::kOwnSaves;
    }
    // Waiting with nothing late yet (the title's co-op rows wait).
    bool active() const { return phase_ == Phase::kWait && rows_wait_; }
    // Step is called: wait, late, chose, ready or own saves.
    bool watching() const {
        return waiting() || phase_ == Phase::kChose || phase_ == Phase::kReady || phase_ == Phase::kOwnSaves;
    }
    // An end that is said until it is no longer so: host none or host gone. Step is called for it too.
    bool told() const { return phase_ == Phase::kHostNone || phase_ == Phase::kHostGone; }
    // For the host's save: wait or late.
    bool waiting() const { return phase_ == Phase::kWait || phase_ == Phase::kLate; }
    // The player picked a file on the title while it waited: no line (their choice), until Link is in the game or
    // they are back on the title.
    void PlayerChose() {
        if (waiting()) {
            phase_ = Phase::kChose;
            chose_gone_ = false;
            back_ms_ = 0;
        }
    }
    bool chose() const { return phase_ == Phase::kChose; }
    // One look: what the module should do (never a button press).
    struct Tick {
        bool rearm = false;   // chose -> wait: the module offers the host's save again (CoopSave)
    };
    Tick Step(std::uint64_t now_ms, const Input& in);
    // What the player sees (bottom left of the title); "" when nothing.
    std::string Line() const;

    // Whether an A that went in is the player picking a file (or a new game, or the title's options) on the title
    // itself: a title button focused, and not one of the co-op rows (Host, Join, Settings: they open our menu). A
    // guest's pending switch to the host's save is dropped then (CoopSave).
    static bool PlayerPicksFile(bool title_up, int focused_button, bool on_coop_row) {
        return title_up && focused_button >= 0 && !on_coop_row;
    }

private:
    enum class Phase { kOff, kWait, kLate, kChose, kReady, kDone, kOwnSaves, kHostNone, kHostGone };
    Phase phase_ = Phase::kOff;
    std::string host_;
    bool rows_wait_ = true;
    std::uint64_t last_ms_ = 0;          // the last look
    std::uint64_t waited_ms_ = 0;        // wait: title time with nothing coming
    std::uint64_t back_ms_ = 0;          // chose: title time since it came back
    bool chose_gone_ = false;            // chose: the title went after the pick
    // The session was seen on, with another game as its host, since Start (a join still connecting is not off).
    bool live_seen_ = false;
};

// The player's own A on the title, seen on player 1's buttons BEFORE a code mod's hold takes them
// (CoopTitle::NotePlayerPad, coop_pad_order.h step 2). Save Profiles' file select holds that A, so the title's watch on
// the game's buttons (step 3) never sees it: this one does, for both things the A means.
// - picks_file: the player picks their own file (or a new game, or the title's options) on a title button that is not
//   a co-op row: a guest's pending switch to the host's save is dropped (CoopSave::CancelPendingSwitch), else the
//   switch could change the save folder under the load a mod's Continue starts.
// - the window: an A on the title's first button (Continue, or Start in the title's own menu) makes a code mod's
//   button choice the player's for kWindowMs (a file picked with the mouse brings no A after the first), co-op busy or
//   not (coop_hookshot.cpp, TitleHoldWhy). It ends once Link is in the game (the load came, or a later return to the
//   title is a new choice) and on Clear: a join begun after the A (StartSaveWait), or the host's save offered again
//   because the player backed out of their pick (SaveWait's rearm).
class PlayerChoice {
public:
    static constexpr std::uint64_t kA = 1ull << 0;          // (nn::hid::NpadButton A)
    static constexpr std::uint64_t kWindowMs = 120000;      // naming a file in a mod's file select takes a while
    struct Pad {
        std::uint64_t buttons = 0;   // player 1's, before the mods' holds
        bool title_up = false;
        int focused = -1;            // the title's focused button (-1: none)
        bool on_coop_row = false;    // a row the module answers (Host, Join, Co-op Settings, Multiplayer, Back, ...)
        bool in_game = false;        // Link is in the game
    };
    struct Seen {
        bool picks_file = false;     // drop the pending switch
        bool window_opened = false;  // a new window (for the log)
    };
    Seen Step(std::uint64_t now_ms, const Pad& in) {
        const std::uint64_t down = in.buttons & ~last_;
        last_ = in.buttons;
        if (in.in_game) {
            at_ms_ = 0;
        }
        Seen s;
        if ((down & kA) == 0) {
            return s;
        }
        s.picks_file = SaveWait::PlayerPicksFile(in.title_up, in.focused, in.on_coop_row);
        if (s.picks_file && in.focused == 0) {
            s.window_opened = !Lately(now_ms);
            at_ms_ = now_ms + 1;   // (+1: 0 is "none")
        }
        return s;
    }
    bool Lately(std::uint64_t now_ms) const { return at_ms_ != 0 && now_ms + 1 - at_ms_ < kWindowMs; }
    void Clear() { at_ms_ = 0; }

private:
    std::uint64_t last_ = 0;    // the buttons last seen (A edges only)
    std::uint64_t at_ms_ = 0;   // the A that opened the window, + 1 (0: none)
};

// ---------------------------------------------------------------------------
// Text, for the menu's fields (coop_pause_menu.h).

// Without the spaces, tabs and line ends at its two ends.
std::string_view Trim(std::string_view s);
// Its characters (UTF-8 code points).
std::size_t CodePoints(std::string_view s);
// Without its last character.
void PopCodePoint(std::string& s);
// A character as UTF-8; "" for what is not one.
std::string Utf8(std::uint32_t cp);
// On one line: line ends and tabs become spaces.
std::string OneLine(std::string_view text);

// ---------------------------------------------------------------------------
// Player report 124: after the save folder is switched (CoopSave, a join's host's save, Resync from host, a new
// session back on the player's own folder) the game's save list still shows the old folder: no Continue until a
// restart. The game keeps that list in its caption manager (the title's SeqQueryIsExistSave reads it). Its state
// byte: 0 cleared, 1-3 reading, 4 read (done once every slot entry says so: the game's own idle test). A new read
// starts only from 0, so the game's order is: its idle test, its list reset (back to 0), then its read
// (SeqOneshotRequestLoadAndSerializeCaption's body). SaveListRefresh says when the title's step does that, and when
// the game is done: idle again with state 4. Only on the title (its step), once per switch.
class SaveListRefresh {
public:
    struct Input {
        bool stale = false;          // CoopSave::TakeSaveListStale() this step
        bool title = false;          // the title's step runs (on its menu)
        bool manager = false;        // the caption manager was found
        bool busy = true;            // the game's own idle test says it is reading (or it could not be asked)
        std::uint8_t state = 0;      // its state byte
        std::uint64_t now_ms = 0;
    };
    // slow: the read runs past kSlowMs (said once; still watched, never asked twice while the game reads);
    // stopped: past kSlowMs the game is idle with its list cleared (state 0): its read never ran, nothing more comes.
    enum class Action { none, ask, done, slow, stopped };
    // Why nothing is asked yet (for a log line once per wait): nothing pending, no title, no manager, the game busy.
    enum class Wait { none, title, manager, busy };
    static constexpr std::uint8_t kRead = 4;            // the state byte once the game's read is done
    static constexpr std::uint64_t kSlowMs = 10000;     // not read after this: said once, still watched (row 560)

    Action Step(const Input& in);
    // The ask could not be made (the game's reset said no: a save screen is busy): asked again at a later step.
    void Refused() { asked_ = false; slow_ = false; pending_ = true; }
    // The title was left (a new one set up): the way back to the title re-reads the list itself and its OpenTitle
    // arranges the new title, so an ask still watched ends here. True when one was.
    bool Left() {
        const bool was = asked_;
        asked_ = false, slow_ = false;
        return was;
    }
    bool pending() const { return pending_; }
    bool asked() const { return asked_; }
    std::uint64_t asked_ms() const { return asked_ms_; }
    Wait waiting() const { return wait_; }

private:
    bool pending_ = false;   // a switch happened, the game has not re-read its list since
    bool asked_ = false;
    bool slow_ = false;      // past kSlowMs, said once
    Wait wait_ = Wait::none;
    std::uint64_t asked_ms_ = 0;
};

// Player report 124, its second half: the re-read list is not what the open title shows. The title's buttons are
// arranged once, by the game's Sequence graph OpenTitle.module when the title opens: from SeqQueryIsExistSave's
// IsExist (the caption manager's +0x8e) it stops the Title_00 layout's `BtnNum` animation at frame 3 (three buttons:
// Continue, New Game, Options) or 2 (two: New Game, Options), sets the buttons' texts from LayoutMsg/Title_00 and the
// title's sound-link arrangement (SeqOneShotSetSLinkPropertyTitleBtnArrangementType: 1 with a save, 0 without).
// TitleArrangement is that branch's values as the graph has them (read from the game's OpenTitle.module.ainb: nodes
// 6-8 and 20 without a save, 11-14 and 21 with one). After a re-read (SaveListRefresh's done) the title's step makes
// the same calls the graph's nodes end in, so the open title shows the list the game has now. What a press does is the
// game's NormalTitle.module, which asks SeqQueryIsExistSave again at the press: it already follows the new list.
struct TitleButtonText {
    const char* pane = nullptr;    // the button's text pane in Title_00
    const char* label = nullptr;   // its message in LayoutMsg/Title_00 (0000 New Game, 0001 Continue, 0002 Options)
};
struct TitleArrangement {
    float btn_num_frame = 0;                 // the frame BtnNum stops at: the buttons shown
    std::int32_t sound_type = 0;             // the title's sound-link property (its arrangement type)
    std::array<TitleButtonText, 3> texts{};  // the first `count` are set
    std::size_t count = 0;
};
TitleArrangement ArrangementFor(bool any_save);

// The layout the title's own requests are carried out with (row 193 / report 124): the screen's update (main+0x2d1380)
// hands each queued request the object at the screen's +0xf0 (main+0x2d1594: ldr x1, [screen, #0xf0]), and the
// requests use that object's +0x28 as the layout (stop an animation main+0xbad090, a message main+0x377a160: ldr x0,
// [x1, #0x28]). The screen's +0xb8..+0xe8 is the request queue itself (+0xd8 a count, +0xe0 an array of slots,
// +0xe8 the list's head), not an object with a layout: +0xe0 read as one gave a heap pointer (in player logs exactly
// the layout + 0xb8), so the old check always failed and the open title never re-arranged. 0 when not known.
inline constexpr std::uint64_t kScreenRequestsOwner = 0xf0;   // the object the screen's requests get
inline constexpr std::uint64_t kRequestsOwnerLayout = 0x28;   // that object's layout
template <class Read64>
std::uint64_t RequestsLayout(Read64&& read64, std::uint64_t screen) {
    if (screen == 0) return 0;
    const std::uint64_t owner = read64(screen + kScreenRequestsOwner);
    return owner != 0 ? read64(owner + kRequestsOwnerLayout) : 0;
}

// The title's own menu (a pack whose Title_00 has the hidden marker pane kMenuMarker, tools/puppet_pack/title_menu.py):
// three rows on the game's own buttons, Start, Multiplayer and Options; Multiplayer turns them into Host, Join, Local
// co-op and Settings (no Back row: B goes back; the words are live texts, so no pack rebuild),
// the game's hidden fourth slot shown (BtnNum's frame 4).
// With a save-screen mod's file select,
// Continue and New Game led to the same place, so one Start row stands for both (one_start): the game's first button,
// Continue with a save, New Game without. Without such a mod (one_start false: no running code mod whose mod.json says
// "file_select": true, CoopModsRuntime::FileSelectRuns; another menu-screen mod does not count) and with a save the rows are Continue, New Game, Multiplayer and Options, the fourth
// slot shown for Options (the game's third button decided in its place), so New Game stays reachable; without a save
// New Game, Multiplayer, Options. Options is the game's own (its third button with a save; without one the game's
// second is Options, decided by the module when the third row is chosen). The other rows are the module's: it takes
// their A (the game never sees it) and plays the decide sound itself.
inline constexpr const char* kMenuMarker = "Pa_CoopMenu_00";
enum class TitleDo {
    kGame,         // the game's own press (the A goes through)
    kDecide,       // the game's button `decide` chosen in its place (Button::Decide)
    kMultiplayer,  // the submenu
    kHost,
    kJoin,
    kSettings,
    kBack,         // the title's rows again: B in the submenu; a row only in a pack without the live texts
    kLocal,
};
struct TitleMenuRow {
    const char* label = nullptr;   // LayoutMsg/Title_00 (the pack's 0100..0106)
    TitleDo action = TitleDo::kGame;
    int decide = -1;               // kDecide: which of the game's buttons
    const char* words = nullptr;   // English, set as the button's live text (Coop_Live_T<row>) in the label's place
};
struct TitleMenuLook {
    float btn_num_frame = 3;   // the game's buttons shown (BtnNum's frame)
    std::array<TitleMenuRow, 4> rows{};
    std::size_t count = 0;
    int focus = -1;            // where the cursor goes when this look comes in (-1: where it is)
};
// `live`: the pack takes live texts. Without them Multiplayer keeps the pack's labels: Join, Host, Co-op Settings, Back.
TitleMenuLook MenuFor(bool any_save, bool multiplayer, bool one_start, bool live = true);
// A live text's outcome (SetLiveText): set; kMissing: the pack has no placeholder for it (an older pack, or a Hookshot
// without patch 0004's scratch), which stays so for this title; kFailed: a call failed this time only (no scratch
// memory yet, a game call or a write refused), so the caller tries again at its next step.
enum class LiveText { kSet, kMissing, kFailed };
// Puts the look's texts on its buttons: live(row, words) for a row with words, else pack(row, label). A live text the
// pack lacks stops it (no_live): the caller takes MenuFor's look without them. A failed one only (failed): the other
// rows still go on and the caller tries again.
struct RowTexts {
    int set = 0;
    bool no_live = false;
    bool failed = false;
};
template <class Live, class Pack>
RowTexts PutRowTexts(const TitleMenuLook& look, Live&& live, Pack&& pack) {
    RowTexts r;
    for (std::size_t i = 0; i < look.count; ++i) {
        const TitleMenuRow& row = look.rows[i];
        if (row.words == nullptr) {
            r.set += pack(i, row.label) ? 1 : 0;
        } else if (const LiveText t = live(i, row.words); t == LiveText::kSet) {
            ++r.set;
        } else if (t == LiveText::kFailed) {
            r.failed = true;
        } else {
            r.no_live = true;
            break;
        }
    }
    return r;
}
// Whether an A on that row is the player's own choice on the title (the game's press, or Options decided in its
// place): it drops a guest's pending switch to the host's save. The module's rows (Multiplayer, Host, Join, Co-op
// Settings, Back) and no row are not.
inline bool PlayersOwn(const TitleMenuRow* row) {
    return row != nullptr && (row->action == TitleDo::kGame || row->action == TitleDo::kDecide);
}
// The first row of `look` that does `action` (-1: none).
int RowOf(const TitleMenuLook& look, TitleDo action);
// The line under Multiplayer's rows for the focused one (the title's hint line, Coop_Live_Hint); nullptr: none.
const char* MenuHint(TitleDo action);
// The pack's labels: 0100 Host, 0101 Join, 0102 Co-op Settings (the older packs' rows too), 0103 Start,
// 0104 Multiplayer, 0105 Options, 0106 Back. (Continue and New Game rows use the game's own 0001 and 0000.)
inline constexpr std::array<std::pair<const char*, const char*>, 7> kMenuLabels{{{"0100", "Host"},
                                                                               {"0101", "Join"},
                                                                               {"0102", "Co-op Settings"},
                                                                               {"0103", "Start"},
                                                                               {"0104", "Multiplayer"},
                                                                               {"0105", "Options"},
                                                                               {"0106", "Back"}}};

// ---------------------------------------------------------------------------
// Player report 133: Longshot's Skip title screen (its Insert menu row, off by default) starts a launch with the newest
// save. Patch 0028 makes it choose the title's own buttons natively (the game's Button::Decide on the focused one, no
// pressed buttons), once per launch, and first asks the module (hos_coop_title_hold): while co-op is doing something
// at the title, the choice is the player's. SkipTitleHold is that answer: why it must not choose now, or nullptr (free:
// solo, co-op idle). Any state but idle holds, a failed try too (the player was choosing co-op).
struct SkipTitleInput {
    int host_state = 0;          // HosCoopStatus.state (hos_coop_host.h HOS_COOP_*): 0 idle
    bool session_live = false;   // CoopSave::SessionLive(): a session chose its save folder and is connected
    bool save_coming = false;    // CoopSave::HostSaveComing(): the host's save is on its way or waits for the title
    bool save_wait = false;      // the title waits for the host's save (CoopTitle's SaveWait)
    bool trial_asked = false;    // this start is the launcher's for Trial of Courage (coop_session_request.h)
};
const char* SkipTitleHold(const SkipTitleInput& in);

}  // namespace CoopTitleMenu
