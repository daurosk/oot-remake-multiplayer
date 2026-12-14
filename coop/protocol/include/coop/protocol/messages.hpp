#pragma once

// The messages of protocol version 0, stages 0 and 1 (docs/protocol.md).
// Plain structs only: no sockets, no ENet, no game. The codec in codec.hpp
// turns them into bytes and back.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/traffic_crypto.hpp"

namespace coop::protocol {

// 2: OBJECT_SPAWN of a placed id; 3: TIME_OF_DAY; 4: the messages
// (types 28 to 39) and the server sending HANDOVER_ASK; 9: the join password
// (JOIN_CHALLENGE, JOIN_PROOF, REFUSED bad_password).
// 12: DAMAGE's hit place (boss-intro, 0.11); 13: the host's approval of
// joiners (JOIN_KNOCK, JOIN_ALLOW, REFUSED not_let_in; issue 261).
// 14: the hit that happened (HitRecord) in DAMAGE and in the owner's samples (component 21), so every
// game's enemy takes the real hit through its own damage step (0.11.5, every hit shows on every screen).
// 15: PLATFORM_CLOCK keys in a mover's GroundControl node (regions 0xfffe / 0xfffd, #196, 0.11.6): a protocol 14
// reader refuses them as bad_value and drops the whole message, so a 0.11.5 game must be refused at HELLO.
// 16: OBJECT_SAMPLE component 23, a battle manager's orders (BossOrders, row 222 Twinrova, 0.11.11): a protocol 15
// server keeps only the components it knows in an object's last state (HANDOVER_STATE), and a 0.11.9 game's copies
// would follow their own manager again, so mixed versions are refused at HELLO.
// 18 (0.12.0; 17 was never released): PLAYER_RIDE flag bit 1 (kRideFree) with a world place, a player's own Epona
// while nobody rides her (epona-sync; a protocol 16 reader refuses the bit as bad_value), and
// OBJECT_SAMPLE components 25-28, an object's kept keyed values (KeyedValues, sync plan S1, 0.12.0): one bump
// for the whole sync plan. A protocol 17 server drops them from an object's last state, so a new owner or a late
// player would get none of them; mixed versions are refused at HELLO. Nobody else bumps the version in 0.12.0: new
// keyed data goes in 25-28 under new keys (docs/protocol.md "Keyed values").
// 19 (0.12.1): PARTY_WAIT_MODE (560); and the seed gate (docs/seed-gate.md): HELLO names the randomizer seeds the game
// plays (`seeds`, after the nickname), REFUSED 11 wrong_world carries what the host plays and 12 world_not_ready is
// new, JOIN_KNOCK's flag bit 1 is the wait for the host's seed check, and MOD_SETTINGS values go up to 400 characters
// (256 before: an OOTRR settings string is up to 400). A protocol 18 reader cannot read such a HELLO, so mixed versions
// are refused at HELLO.
// 20 (0.13.2): MOD_SETTINGS and REFUSED's randomizer values go up to kMaxModSettingValueChars (30000) each, all values
// of one message together at most kMaxModSettingValuesBytes (row 447: an OOTRR settings string with excluded
// locations is longer than 400, up to about 34000). A protocol 19 reader refuses such a value as string_too_long and
// drops the whole message (the guest builds another world), so mixed versions are refused at HELLO.
// 21 (0.14.0): OBJECT_GROUP flag bit 1 (object_group::own_owner, Morpha's tentacles, design-boss-sync-adult1 SH5).
// A protocol 20 server's check_group refuses the bit as bad_value and drops the whole message with every entry in it
// (no group link, no boss fight lock, the parts do not follow), so mixed versions are refused at HELLO. HORSE_HIT
// (575) and LIFT_PLACE's throw mark (its heading now used) came in the same release and ride on this bump.
// 22 (0.14.1): object component 32 part_orders (design-boss-part-targets S4: a root's orders per part). A protocol 21
// server keeps the decoded state, which has no 32, as an object's last state and re-encodes what it relays, so the
// orders would never reach the other games, a new owner (HANDOVER_STATE) or a player who comes later; mixed versions
// are refused at HELLO. Component 33 is kept for ocarina-songs-p1, which rides on this bump.
// 23 (#363, on top of 0.14.1's 22): DIFFICULTY's scaled byte and Custom level, BOSS_DIFFICULTY (481).
// 24 (on top of #363's 23): Heroes vs Villains (SIDE_PICK 580 to ROUND_STATE 584, docs/heroes-villains.md). An older
// game would skip POSSESS_STATE and keep showing, and fighting, an enemy a Villain has taken, and an older server would
// not keep sides apart in PvP, so mixed versions are refused at HELLO.
// 25 (0.14.1, on top of 24; two changes on one bump): design-boss-part-targets 6a, object_state::parts_join (bit 6,
// an older server relays it but never joins a root's parts); clock-gate, TIME_OF_DAY flag bit 1, held (the host's
// clock gate holds its clock; a protocol 24 game or server refuses the bit as bad_value and drops the word, so a guest
// would run its clock away from a held host's). Mixed versions are refused at HELLO.
// 26 (0.14.3, on top of 25; the release's one bump): DBNO_MODE boss grow + DBNO_STATE hold tenths (dbno-boss-revive-grow);
// WHISPER (650), private chat (docs/protocol.md, "Private chat"); TIME_OF_DAY flag bit 2, test_gate (PR #385, the
// play-test settime). Mixed versions are refused at HELLO.
// 27 (0.14.4, on top of 26): design-reset-fence-seq-0144 phase 1, FLAG_RESET's load number and FLAG_LOAD (136), the
// guest's ack of a host save load on channel 1 (docs/protocol.md, "Saves"). A 26 game or server refuses type 136 and
// would read the load number as flags, so mixed versions are refused at HELLO. Rides 27 too: Heroes vs Villains setup
// (design-hv-setup-menu-0144 P1), HV_READY 586, HV_PREFLIGHT 587, HV_SETUP 589.
inline constexpr std::uint16_t kProtocolVersion = 27;
// A public game (anyone joins without typing a password) lists itself on the relay's room list with this bit
// on top of kProtocolVersion; the relay repeats the version as given. A listing without it is a private game
// (or an older kit's): the joiner asks for the host's password and never tries the public one on it.
inline constexpr std::uint16_t kPublicListingBit = 0x8000;
constexpr std::uint16_t public_listing_version() { return kPublicListingBit | kProtocolVersion; }
inline constexpr std::uint16_t kDefaultPort = 27510;
inline constexpr std::uint8_t kMaxPlayers = 16;  // protocol 11; 4 before

// Size of the message header: u16 type, u16 length.
inline constexpr std::size_t kHeaderSize = 4;
// Size of a component header: u16 id, u16 length.
inline constexpr std::size_t kComponentHeaderSize = 4;

// Maximum lengths of string fields, in Unicode characters (code points).
// A string may also never be longer than 4 bytes per character, must be valid
// UTF-8 and holds no control characters (U+0000-U+001F, U+007F-U+009F).
inline constexpr std::size_t kMaxBuildIdChars = 64;

// A client's name for HELLO's build_id (docs/crossplay.md) cut to kMaxBuildIdChars characters, so a long version text
// (a long `git describe`, a launcher's own version) never keeps the HELLO from being encoded and the player from
// joining. Cut at a character's start, never inside a UTF-8 sequence.
inline std::string clamp_build_id(std::string_view id) {
  std::size_t chars = 0;
  for (std::size_t i = 0; i < id.size(); ++i) {
    if ((static_cast<unsigned char>(id[i]) & 0xC0) != 0x80 && chars++ == kMaxBuildIdChars) {
      return std::string(id.substr(0, i));
    }
  }
  return std::string(id);
}
// The co-op release a HELLO's build_id names (docs/crossplay.md): its first word that is a version, "v0.11.7" or
// "0.11.7" (at least two numbers with dots), without a `git describe` tail ("-86-gab12cd34", "-dirty"); "" when it names
// none (a launcher's own name, a commit alone, a test tool). Two games of different releases are not let play together.
inline std::string coop_release(std::string_view id) {
  std::size_t at = 0;
  while (at < id.size()) {
    const std::size_t end = (std::min)(id.find(' ', at), id.size());   // (parenthesised: windows.h's min macro)
    std::string_view word = id.substr(at, end - at);
    at = end + 1;
    if (word.starts_with('v') || word.starts_with('V')) word.remove_prefix(1);
    word = word.substr(0, word.find('-'));
    std::size_t dots = 0;
    bool ok = !word.empty() && word.front() != '.' && word.back() != '.';
    for (std::size_t i = 0; ok && i < word.size(); ++i) {
      if (word[i] == '.') {
        ok = word[i - 1] != '.';
        ++dots;
      } else {
        ok = word[i] >= '0' && word[i] <= '9';
      }
    }
    if (ok && dots >= 1) return "v" + std::string(word);
  }
  return {};
}
inline constexpr std::size_t kMaxGameBuildIdChars = 32;
inline constexpr std::size_t kMaxGameVersionChars = 16;
inline constexpr std::size_t kMaxNicknameChars = 16;
inline constexpr std::size_t kMaxChatChars = 200;
inline constexpr std::size_t kMaxSceneChars = 64;
inline constexpr std::size_t kMaxAnimationChars = 64;

// ENet channels (docs/protocol.md, "Transport").
inline constexpr std::uint8_t kChannelSession = 0;
inline constexpr std::uint8_t kChannelProgress = 1;
inline constexpr std::uint8_t kChannelOwnership = 2;
inline constexpr std::uint8_t kChannelPlayerSamples = 3;
inline constexpr std::uint8_t kChannelObjectSamples = 4;
// Proximity voice chat (VOICE_FRAME), unreliable: its own channel, so a late
// voice packet never holds up or drops a pose or object sample.
inline constexpr std::uint8_t kChannelVoice = 5;
inline constexpr std::uint8_t kChannelCount = 6;
// The largest UDP payload ENet puts in one datagram (its MTU), on the server
// and in every game; ENet takes the smaller of the two sides, so either side
// alone is enough. ENet's default of 1392 makes 1420-byte IP packets, more
// than a VPN adapter carries (Hamachi about 1404, Tailscale 1280): those were
// split or dropped, and a large reliable message (a snapshot) was sent again
// until the connection timed out (issue 143). A home line can be smaller
// still: a DS-Lite (IPv4 in IPv6) or PPPoE tunnel, one reporter's at 1200
// bytes, where 1200-byte datagrams (1228-byte packets) did not fit either.
// 1100 + 28 header bytes fits them all. Not part of the protocol version:
// ENet agrees on it at connect.
inline constexpr std::uint32_t kDatagramBytes = 1100;

// Message type numbers on the wire. Never renumber; add new ones at the end.
enum class MessageType : std::uint16_t {
  hello = 1,
  welcome = 2,
  refused = 3,
  player_joined = 4,
  player_left = 5,
  ping = 6,
  pong = 7,
  player_status = 8,
  chat = 9,
  player_sample = 10,
  test_payload = 11,
  join_partner = 12,
  flag_set = 13,
  flag_state = 14,
  flag_snapshot = 15,
  host = 16,
  player_equip = 17,
  object_present = 18,
  object_owner = 19,
  handover_ask = 20,
  handover_state = 21,
  object_spawn = 22,
  object_sample = 23,
  object_remove = 24,
  damage = 25,
  player_pose = 26,
  time_of_day = 27,
  grass_cut = 28,
  object_group = 29,  // 30, 31: kept for enemy ownership
  world_break = 32,
  world_move = 33,
  world_place = 34,
  world_hit = 35,
  drop_spawn = 36,
  drop_take = 37,
  drop_ask = 38,
  boss_room = 50,  // 50 to 54: boss rooms (docs/dungeons-boss.md)
  sign_cut = 80,   // 80 to 84: signs (docs/world.md, "Signs")
  flag_reset = 135,  // 135 to 139: the host's save load (docs/protocol.md, "Saves")
  flag_load = 136,
  ocarina_note = 140,  // 140 to 144: the other players' Ocarina (docs/protocol.md, "Ocarina")
  ocarina_sound = 141,
  ocarina_bend = 142,
  flag_origin = 150,  // 150 to 154: who made a shared change (docs/protocol.md, "Who did it")
  join_challenge = 191,  // 191 to 195: the join password (docs/protocol.md, "Join password")
  join_proof = 192,
  save_ask = 206,   // 206 to 215: the host's save sent to guests (docs/protocol.md, "Save transfer")
  save_part = 207,
  pvp_mode = 241,  // 241 to 250: player against player (docs/protocol.md, "PvP")
  pvp_hit = 242,
  pvp_hurt = 243,
  player_life = 251,  // 251 to 255: the co-op HUD (docs/protocol.md, "Hearts")
  fish_lure = 320,  // 320 to 324: the fishing pond (docs/protocol.md, "Fishing")
  rejoin_token = 345,  // 345 to 349: rejoin after a crash or drop (docs/protocol.md, "Rejoin")
  rejoin_claim = 346,
  switch_state = 356,  // room-objects: a room switch's own state (docs/protocol.md, "Switch states")
  dungeon_event = 355,  // 355 to 359: a room gimmick's event started (docs/protocol.md, "Gimmick events")
  door_play = 590,  // 590 to 594: a door another player opens, seen moving (docs/protocol.md, "Doors seen opening")
  pickup_share = 595,  // 595 to 599: shared item pickups (docs/protocol.md, "Shared item pickups"; 596 to 599 kept)
  story_end = 365,  // 365 to 369: shared story cutscenes (docs/protocol.md, "Story cutscene end")
  player_ride = 385,  // 385 to 389: riding Epona (docs/protocol.md, "Riding")
  platform_clock = 400,  // 400 to 404: moving platforms' clocks (docs/protocol.md, "Moving platforms")
  platform_counter = 401,  // looping platforms' pause counters (docs/protocol.md, "Moving platforms")
  dbno_mode = 470,  // 470 to 479: down but not out (docs/protocol.md, "Down but not out")
  dbno_state = 471,
  dbno_revive = 472,
  dbno_threat = 473,
  difficulty = 480,  // 480 to 489: difficulty (docs/protocol.md, "Difficulty")
  boss_difficulty = 481,
  voice_frame = 420,  // 420 to 424: proximity voice chat (docs/protocol.md, "Voice")
  mod_list = 490,  // 490 to 499: mods (docs/protocol.md, "Mods")
  mod_settings = 491,
  mod_data = 492,  // protocol 18 (issue 250): the mods' own small values per player
  lobby_action = 510,  // 510 to 519: the Lobby's host moderation (docs/protocol.md, "Lobby")
  lobby_mutes = 511,
  lobby_result = 512,
  local_join = 460,  // 460 to 469: split screen's extra players (docs/protocol.md, "Local players")
  local_joined = 461,
  local_leave = 462,
  local_sample = 463,
  local_message = 464,
  player_look = 430,  // 430 to 434: a look of several parts (docs/protocol.md, "Looks")
  link_sound = 500,  // 500 to 509: the other Links' sounds (docs/protocol.md, "Link sounds")
  link_effect = 501,  // the other Links' effects (row 310; docs/protocol.md, "Link effects")
  boss_scene = 520,  // 520 to 524: boss intro and death cutscenes (docs/protocol.md, "Boss cutscenes")
  boss_heart = 521,
  boss_alive = 522,
  join_knock = 525,  // 525 to 529: the host lets joiners in (docs/protocol.md, "Host approval")
  join_allow = 526,
  bomb_take = 530,  // 530 to 534: a bomb changes hands (docs/protocol.md, "Bomb hand-over")
  bomb_answer = 531,
  bomb_share = 532,
  lift_ask = 535,  // 535 to 539: one player lifts another (docs/protocol.md, "Player lift")
  lift_answer = 536,
  lift_place = 537,
  lift_share = 538,
  pvp_strike = 540,  // 540 to 544: PvP on real bodies (docs/protocol.md, "PvP on real bodies")
  pvp_result = 541,
  pvp_native = 542,
  navi_sample = 545,  // 545 to 549: the players' fairies (docs/protocol.md, "Navi")
  navi_state = 546,
  player_input = 550,  // 550 to 554: a real second Player's input (docs/protocol.md, "Native player input")
  party_wait_mode = 560,  // 560 to 564: wait for the party (docs/party-wait.md, protocol 19)
  player_form = 570,  // 570 to 574: enemy forms in co-op (docs/enemy-forms.md, row 342 P3; 574 kept)
  form_moves = 571,
  kill_credit = 572,
  grab_state = 573,  // design-form-grab phase 2 (574 kept)
  horse_hit = 575,  // 575 to 579: hits on another player's Epona (docs/protocol.md, "Horse hits")
  side_pick = 580,  // 580 to 589: Heroes vs Villains (docs/heroes-villains.md, protocol 24; 586, 587, 589 protocol 27)
  side_state = 581,
  possess_ask = 582,
  possess_state = 583,
  round_state = 584,
  side_set = 585,
  hv_ready = 586,  // 586, 587, 589: the setup page (design-hv-setup-menu-0144, protocol 27)
  hv_preflight = 587,
  hv_score = 588,
  hv_setup = 589,
  emote = 615,  // 615 to 619: emotes and pings (docs/protocol.md, "Emotes")
  player_name = 630,  // 630 to 634: names (docs/protocol.md, "Changing the name")
  flag_digest = 640,  // 640 to 644: flag heal (docs/protocol.md, "Flag heal"; design-flag-heal-0142)
  flag_digest_ask = 641,
  whisper = 650,  // 650 to 654: private chat (docs/protocol.md, "Private chat", protocol 26; 651 to 654 kept)
};

// PLAYER_SAMPLE component ids.
enum class SampleComponent : std::uint16_t {
  time = 1,
  position = 2,
  velocity = 3,
  rotation = 4,
  scene = 5,
  age = 6,
  animation = 7,
  as_vars = 8,  // row 307: AsVars (older builds skip it as unknown)
  as_ints = 9,  // row 324: AsVars::ints, s32 each (older builds skip it as unknown)
  as_move = 10,  // row 380: AsVars::move, u8 count + f32 each + u32 bits (older builds skip it as unknown)
  shield_state = 11,  // fix-twinrova-0140: u32, the Link's Mirror Shield state (older builds skip it as unknown)
  guard_state = 12,  // build-pvp-shield-block-p1: u8, the Link's guard (kGuardState* bits; older builds skip it as unknown)
};

// PLAYER_EQUIP component ids. 1 to 8 are the game's equipped actor names
// (PlayerStatus.Equip*), 9 the drawn bits, 10 the actor name of the item in
// the hand slot (slingshot, bow; read from the piece itself).
enum class EquipComponent : std::uint16_t {
  weapon = 1,
  shield = 2,
  armor = 3,
  boots = 4,
  head = 5,
  hand = 6,
  ocarina = 7,
  arrow = 8,
  drawn = 9,
  held = 10,
  // The actor in each other hand slot of the game's EquipmentUser, by name,
  // as `held` is for slot 3 (docs/puppet.md, "The other hand slots").
  weapon_slot = 11,   // slot 0, Weapon: the sword, or a Deku stick in its place
  sub_weapon = 12,    // slot 1, SubWeapon
  third_weapon = 13,  // slot 2, ThirdWeapon
  tool = 14,          // slot 5, Tool
  sub_tool = 15,      // slot 6, SubTool
  // The player's colour (coop-options.ini `color`): 3 bytes, red, green,
  // blue. Others tint that player's puppet with it (docs/puppet.md, "Colour").
  color = 16,
  // Bit i set: the piece in equipment slot i burns (a lit Deku stick), as
  // the owner's game shows it. Others play the piece's own flame effect on
  // their puppet's piece, as a picture only (docs/puppet.md, "A lit Deku stick").
  lit = 17,
};

// Longest equipped actor name: the game keeps each in a String64 flag.
inline constexpr std::size_t kMaxEquipNameChars = 64;

// Player numbers are 1 to 4. In PLAYER_STATUS, CHAT and PLAYER_SAMPLE a
// client sends 0 ("me"); the server fills in the sender's number when it
// relays the message to the others.
inline constexpr std::uint8_t kPlayerSelf = 0;

// Mods' ids, hashes and settings (protocol 11; see "Mods" below), here for HELLO and REFUSED (seed gate).
inline constexpr std::size_t kMaxModEntries = 32;
inline constexpr std::size_t kMaxModIdChars = 48;
inline constexpr std::size_t kMaxModVersionChars = 32;
inline constexpr std::size_t kMaxModSettingEntries = 32;
inline constexpr std::size_t kMaxModSettingKeyChars = 32;
// One value (256 before protocol 19, 400 in 19, row 447: 30000 since 20). The longest value is OOTRR's settings
// string (hookshot/src/coop_rando.h kSettingsMax is this): OOTRR 0.8.2 with every setting at its longest and its
// "Excluded locations" list full (500 names, the longest of its 1484 locations; names that are not locations are
// refused) encodes to 33987 characters. 30000 holds about 440 excluded locations: the string goes to `ootrr generate`
// on its command line, which Windows ends at 32767 characters with the program, seed and file paths (coop_rando.cpp
// CommandLine). The mods tab, the mods' settings file and the clipboard (coop_pause_files.h kMaxClipboardChars)
// take this too (hookshot/src/coop_mod_library.h kMaxSettingValue is this).
inline constexpr std::size_t kMaxModSettingValueChars = 30000;
// All values of one MOD_SETTINGS (or one REFUSED's randomizer values) together, in bytes, so a message stays inside
// one packet (a body is at most 65535 bytes: 32 entries' ids and keys take at most 32 x 86) without every entry's
// budget growing: one long settings string and the short rest fit; a game leaves out a value that would not fit.
inline constexpr std::size_t kMaxModSettingValuesBytes = 48 * 1024;
static_assert(kMaxModSettingValueChars <= kMaxModSettingValuesBytes);
using ModHash = std::array<std::uint8_t, 16>;

struct ModEntry {
  std::string id;       // 1 to kMaxModIdChars, [a-z0-9._-]
  std::string version;  // 0 to kMaxModVersionChars
  ModHash hash{};       // the mod's game files and code (all zero: not known yet)
  bool operator==(const ModEntry&) const = default;
};

struct ModSetting {
  std::string mod_id;  // as ModEntry::id
  std::string key;     // 1 to kMaxModSettingKeyChars, [a-z0-9_]
  std::string value;   // 0 to kMaxModSettingValueChars
  bool operator==(const ModSetting&) const = default;
};

// HELLO, client to server. The protocol version is always the first two bytes
// of the body, in every protocol version, so a server can refuse a client
// whose HELLO it cannot otherwise read (see hello_protocol_version).
struct Hello {
  std::uint16_t protocol_version = kProtocolVersion;
  std::string build_id;       // emulator or recomp, and its version
  std::string game_build_id;  // for example "e0f3ccfaf50065ae"
  std::string game_version;   // for example "1.1.1"
  std::string nickname;       // 1 to 16 characters
  // The game's X25519 public key for traffic encryption (traffic_crypto.hpp),
  // 32 bytes after the nickname. Sent by every game since protocol 10; a
  // server with a join password refuses a HELLO without it.
  std::optional<KeyShare> key_share{};
  // Since protocol 10 (this release's): the player number this game had in its last session
  // (1 to 4), one byte after the key share (or after the nickname without
  // one). The server gives it back when it is free, so a server restart
  // does not swap the players' numbers (and with them their colours and
  // every object's owner). Nothing on a game's first join.
  std::optional<std::uint8_t> previous_number{};
  // Seed gate: the randomizer seeds this game plays, as its MOD_LIST names them (mod id
  // randomizer-..., and the hash of its game files, never all zero), at most kMaxHelloSeeds; empty: none (the base
  // game). Written after the nickname, before the key share. The server lets the game in only when these are the
  // host's (coop/protocol/mod_world.hpp join_check). ModEntry::version is not sent (always empty).
  std::vector<ModEntry> seeds{};
  bool operator==(const Hello&) const = default;
};

struct PlayerInfo {
  std::uint8_t number = 1;  // 1 to 4
  std::string nickname;
  bool operator==(const PlayerInfo&) const = default;
};

struct Welcome {
  std::uint8_t player_number = 1;  // 1 to 4
  std::uint64_t server_time_us = 0;
  std::uint16_t tick_rate = 0;
  std::vector<PlayerInfo> players;  // the players already in, at most kMaxPlayers - 1
  bool operator==(const Welcome&) const = default;
};

// Reasons are kept as raw numbers on decode, so a newer server's reason
// still reaches the client (which shows it as unknown).
enum class RefuseReason : std::uint8_t {
  wrong_protocol_version = 1,
  wrong_game_build = 2,
  server_full = 3,
  name_taken = 4,
  bad_name = 5,  // empty or nothing but spaces
  bad_password = 6,  // the server has a join password and the JOIN_PROOF did not match
  // Protocol 11, the Lobby (docs/protocol.md "Lobby"): the host took this
  // player out. Sent after WELCOME too, right before the server closes the
  // connection; the game then stops and does not join again by itself.
  kicked = 7,
  // The host banned this player for the rest of the session: as kicked, and
  // a HELLO with that name or from that address is refused with this.
  banned = 8,
  // Protocol 13, host approval (docs/protocol.md "Host approval"): the host
  // did not let this player in (it said no, did not answer in time, or left).
  not_let_in = 9,
  // The game runs another co-op release than the host's (coop_release of the HELLO's build_id against the session's
  // first player's; a build that names none is let in). Older games show it as an unknown reason.
  wrong_coop_version = 10,
  // Seed gate: the game's randomizer seed is not the host's (it plays none, another, or the same seed
  // word built unlike the host's), or it plays one while the host plays the base game. REFUSED's `world` says what
  // the host plays, so the game can offer to build it.
  wrong_world = 11,
  // Seed gate: the host's own seed is not checked yet (its game is still hashing its files, or its MOD_LIST has not
  // come), and it did not come within the server's wait (SessionConfig::world_wait_us). Try again in a moment.
  world_not_ready = 12,
  // Never sent: the game's own refusal of a server that did not encrypt
  // although the game has a join password (docs/protocol.md "Encrypted
  // traffic"), so nobody on the path can stand in for a no-password server.
  not_encrypted = 200,
  // Never sent either: the server closed this connection with net::kDisconnectHostEnded (enet_path.hpp), the host
  // ending the session on purpose (its Leave, the dedicated server's stop). The game stops, says so, and does not
  // join again by itself (defaults-0130); a host that crashes or loses its line sends nothing: a drop, tried again.
  host_ended = 201,
};

// Seed gate: what the host plays, sent with REFUSED wrong_world.
inline constexpr std::size_t kMaxHelloSeeds = 4;
enum class WorldMismatch : std::uint8_t {
  missing = 1,      // the host plays a seed the game lacks (it plays the base game, or another seed)
  other_files = 2,  // the game has the host's seed folder, with other files (another OOTRR, or another copy)
  extra = 3,        // the game plays a seed the host does not (the host plays the base game, or another seed)
};
struct JoinWorld {
  WorldMismatch mismatch = WorldMismatch::missing;
  std::string host_name;                // the host's nickname, 1 to kMaxNicknameChars
  std::string host_release;             // the host's co-op release (coop_release of its build_id); may be empty
  std::vector<ModEntry> host_seeds;     // the host's seed entries (id + hash), 0 to kMaxHelloSeeds; empty: base game
  // The host's MOD_SETTINGS values of the randomizer (mod id "oot-remake-randomizer": on, seed, preset, settings,
  // hand_seed, ...), as it sent them; empty when it sent none. At most kMaxModSettingEntries.
  std::vector<ModSetting> rando;
  bool operator==(const JoinWorld&) const = default;
};

struct Refused {
  RefuseReason reason = RefuseReason::wrong_protocol_version;
  // Seed gate: only with wrong_world (and then always). Written after the reason.
  std::optional<JoinWorld> world{};
  bool operator==(const Refused&) const = default;
};

// JOIN_CHALLENGE, server to client, in answer to a HELLO when the server has
// a join password: a fresh random nonce for this connection only. The client
// answers with JOIN_PROOF; WELCOME or REFUSED follows.
struct JoinChallenge {
  JoinNonce nonce{};
  // The server's X25519 public key, 32 bytes after the nonce, when the
  // HELLO had one: from the JOIN_PROOF on, the connection is encrypted.
  std::optional<KeyShare> key_share{};
  bool operator==(const JoinChallenge&) const = default;
};

// JOIN_PROOF, client to server: join_proof(password, nonce) for the nonce of
// this connection's JOIN_CHALLENGE (an empty password when it has none).
struct JoinProof {
  JoinProofBytes proof{};
  // Protocol 11 (the Lobby): the player key, sealed (seal_player_key), 32
  // bytes after the proof.
  std::optional<SealedPlayerKey> player_key{};
  bool operator==(const JoinProof&) const = default;
};

// REJOIN_TOKEN, server to client, right after WELCOME: a fresh random token
// for this player's place. Only a connection that shows it (REJOIN_CLAIM)
// may take that place over while the old connection is quiet, so two players
// behind one address cannot push each other out by name.
using RejoinTokenBytes = JoinNonce;
struct RejoinToken {
  RejoinTokenBytes token{};
  bool operator==(const RejoinToken&) const = default;
};

// REJOIN_CLAIM, client to server, before its HELLO on a new connection: the
// token its last WELCOME came with. Without one no takeover happens.
struct RejoinClaim {
  RejoinTokenBytes token{};
  bool operator==(const RejoinClaim&) const = default;
};

struct PlayerJoined {
  std::uint8_t player_number = 1;  // 1 to 4
  std::string nickname;
  bool operator==(const PlayerJoined&) const = default;
};

// PLAYER_NAME (630): a player's new nickname in a running session. A client sends it with player 0; the
// server checks the name as it checks HELLO's, keeps it and sends it to every player with the sender's
// number, the sender included. A name it refuses is answered to the sender alone with the name it still has.
// A reader that does not know the type skips it.
struct PlayerName {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 from the server
  std::string nickname;                      // 1 to kMaxNicknameChars
  bool operator==(const PlayerName&) const = default;
};

enum class LeaveReason : std::uint8_t {
  left = 0,
  timed_out = 1,
  kicked = 2,
};

struct PlayerLeft {
  std::uint8_t player_number = 1;  // 1 to 4
  LeaveReason reason = LeaveReason::left;  // raw value kept on decode
  bool operator==(const PlayerLeft&) const = default;
};

struct Ping {
  std::uint64_t sender_time_us = 0;
  bool operator==(const Ping&) const = default;
};

struct Pong {
  std::uint64_t ping_sender_time_us = 0;  // echoed from the PING
  std::uint64_t receiver_time_us = 0;     // the PONG sender's clock
  bool operator==(const Pong&) const = default;
};

// PLAYER_STATUS flag bits. Unknown bits are kept, not refused.
namespace status {
inline constexpr std::uint8_t paused = 1u << 0;
inline constexpr std::uint8_t loading = 1u << 1;
inline constexpr std::uint8_t in_cutscene = 1u << 2;
inline constexpr std::uint8_t in_menu = 1u << 3;
inline constexpr std::uint8_t dead = 1u << 4;
// Row 341 (0.13.0): the player has the chat box open with text in it. Shown to the others as a typing mark (name
// tag, party HUD, Players page); never part of `away`. A 0.12.0 game or server keeps and relays the bit unread
// (every reader masks the bits it names), so it just shows nothing there.
inline constexpr std::uint8_t typing = 1u << 5;
// Not really here: a player who cannot fight or be fought now (PvP never hits them, and with the
// puppets perceived no enemy picks their puppet: coop_pvp.cpp Guarded, coop_dbno_body.h UnseenWhy).
inline constexpr std::uint8_t away = paused | loading | in_cutscene | in_menu | dead;
}  // namespace status

struct PlayerStatus {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;
  bool operator==(const PlayerStatus&) const = default;
};

// PLAYER_LIFE (protocol 10): a player's hearts, in quarter hearts as the game
// keeps them (4 = one heart): life now and the most it can be. Sent reliably
// on every change and again when another player joins; the others draw it
// under their own hearts (docs/overlay.md). Same player field rules as
// PLAYER_STATUS. max_life 0: not known (the game's Link is not loaded).
struct PlayerLife {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint16_t life = 0;
  std::uint16_t max_life = 0;
  bool operator==(const PlayerLife&) const = default;
};

// The most quarter hearts PLAYER_LIFE carries: 20 hearts, with room for a
// game that allows more.
inline constexpr std::uint16_t kMaxLifeQuarters = 4 * 40;

struct Chat {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string text;  // up to 200 characters
  bool operator==(const Chat&) const = default;
};

// WHISPER (650, protocol 26): a private chat line to one player. The server writes the sender and hands it to the
// target's game only (a split-screen seat's: its parent connection), the target kept so that game knows whom it is for.
struct Whisper {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed (the sender)
  std::uint8_t target = 1;                   // 1 to 16, never the sender
  std::string text;                          // 1 to 200 characters
  bool operator==(const Whisper&) const = default;
};

// The time of a sample is on the server clock, not the sender's: the server
// relays it unchanged, and a receiver can place it only on a clock everyone
// shares. The sender works it out from its own clock and its offset estimate
// (coop::net::Client::server_now_us or to_server_time).
struct SampleTime {
  std::uint64_t server_time_us = 0;
  std::uint32_t sequence = 0;
  bool operator==(const SampleTime&) const = default;
};

using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>;  // x, y, z, w

enum class Age : std::uint8_t {
  child = 0,
  adult = 1,
};

struct Animation {
  std::string name;
  float frame = 0.0f;
  float rate = 0.0f;
  bool operator==(const Animation&) const = default;
};

// PLAYER_RIDE (protocol 10, issue 199): the horse a player rides, sent with
// its samples (channel 3) while it rides, and once with riding off when it
// gets down. The others draw a copy of the horse under the rider's puppet:
// at the puppet's place plus `offset` (the horse's place minus the rider's,
// metres), turned `rotation`, playing `animation` (the horse's AS slot 0).
// Same player field rules as PLAYER_STATUS. Floats must be finite.
// Protocol 18 (epona-sync): kRideFree, the player's own Epona while nobody
// rides her (called with her song, waiting where the rider got off): the copy
// is at `place` (the world, metres) turned `rotation` (the world), `offset`
// zero. Never with kRideRiding. `place` is zero without kRideFree.
inline constexpr std::uint8_t kRideRiding = 0x01;
inline constexpr std::uint8_t kRideFree = 0x02;
inline constexpr float kMaxRideOffset = 10.0f;  // each axis
inline constexpr float kMaxRidePlace = 100000.0f;  // each axis
inline constexpr std::size_t kMaxRideHorseChars = 64;
struct PlayerRide {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;                     // kRideRiding or kRideFree; other bits refused
  std::string horse;                          // the horse's actor name; empty when off
  Vec3 offset{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
  std::optional<Animation> animation;
  Vec3 place{};                               // kRideFree only: the horse's place in the world
  bool operator==(const PlayerRide&) const = default;
};

// NAVI_SAMPLE (row 316, 0.13.0): where a player's own fairy (its game's Npc_Navi) is, sent with its samples
// (channel 3, unreliable) about 30 times a second while she moves, about 7 while she sits still. The others put
// their copy of that player's fairy at the player's puppet plus `offset` (her place minus her Link's, metres,
// turned back by her Link's turn: her Link's own frame), turned `rotation` (her turn relative to her Link's).
// With kNaviShown off the player has no fairy out (a cutscene, the C-up view, child Link before Navi, adult
// Navi hidden): the others hide theirs; offset and rotation are then zero and identity. Same player field rules
// as PLAYER_STATUS. Floats must be finite. Relayed like PLAYER_RIDE; an older reader skips the type.
inline constexpr std::uint8_t kNaviShown = 0x01;
inline constexpr float kMaxNaviOffset = 50.0f;  // each axis: she flies to what her Link Z-targets
struct NaviSample {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;                     // kNaviShown; other bits refused
  Vec3 offset{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
  bool operator==(const NaviSample&) const = default;
};

// NAVI_STATE (0.13.2, design-navi-target): the XLink properties a player's own Navi's effects pick her look by
// (her AttentionType and her locking-on / hidden bools, which her AI sets), so the others set the same on their
// copy of that player's fairy and the game shows her own target colour and lock ring. Sent on the samples channel
// (unreliable) at once on a change, then every 500 ms (with every NAVI_SAMPLE while `target` is not 0). `target`
// is the player she is locked on (1 to 16, never the sender's own number; 0 none) and `rel` her place minus that
// player's body's place (world axes, metres, each within kMaxNaviOffset; zero when target is 0). `type` is the
// game's enum (kNaviAttentionNone 0 to kNaviAttentionAsEnemyGimmick 4). Same player field rules as PLAYER_STATUS.
// Floats must be finite. Relayed like NAVI_SAMPLE, never kept; a 0.13.0 reader and server ignore the type.
inline constexpr std::uint8_t kNaviAttentionNone = 0;
inline constexpr std::uint8_t kNaviAttentionNpc = 1;
inline constexpr std::uint8_t kNaviAttentionGimmick = 2;
inline constexpr std::uint8_t kNaviAttentionEnemy = 3;
inline constexpr std::uint8_t kNaviAttentionAsEnemyGimmick = 4;
inline constexpr std::uint8_t kNaviLockingOn = 0x01;  // ロックオン中か
inline constexpr std::uint8_t kNaviHidden = 0x02;     // 隠れているか
struct NaviState {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t type = kNaviAttentionNone;
  std::uint8_t flags = 0;                     // kNaviLockingOn, kNaviHidden; other bits refused
  std::uint8_t target = 0;                    // 0 none, 1 to 16 a player (never the sender)
  Vec3 rel{};
  bool operator==(const NaviState&) const = default;
};

// PLAYER_INPUT (row 11, 0.13.0; docs/native-player.md): the buttons and sticks the sender's own Link read, game
// frame by game frame, for the others' real Player_<Age> of that player (LICHII_COOP_NATIVE_PLAYER). Samples
// channel (unreliable): each message repeats the frames of the one before, and `sequence` (the sender's game-frame
// count of the first frame) lets the reader drop the ones it already gave. `frames` is the batch of
// lichii/hook/coop_player_input.h (EncodeBatch): [u8 runs, 1 to kMaxPlayerInputRuns] then runs x ([u8 repeat, 1 to
// 255][21 bytes of one frame]). `view` is the sender's camera on the ground (right x, z; forward x, z; all zero:
// no camera), so the move stick is put back into the reader's camera. Same player field rules as PLAYER_STATUS.
// Relayed like NAVI_SAMPLE, never kept; an older reader skips the type.
inline constexpr std::size_t kMaxPlayerInputRuns = 32;
inline constexpr std::size_t kPlayerInputFrameBytes = 21;
struct PlayerInput {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t sequence = 0;
  std::array<float, 4> view{};
  std::vector<std::uint8_t> frames;
  bool operator==(const PlayerInput&) const = default;
};

// PLAYER_SAMPLE. The time component is always sent; the others only when the
// sender has them. Floats must be finite.
// Row 307 (a character's puppet runs like a fast walk): the sender's own AS variables that the player's
// code writes each frame and the 'Move' command's walk/run blend reads; nothing writes them on a puppet, so
// the receiver writes these into the puppet's AS (coop_as_vars.h). Floats must be finite; `bits` is kept raw
// (a newer build's bit still arrives, an unknown one is ignored).
inline constexpr std::uint8_t kAsVarLeftStickInput = 0x01;  // IsLeftStickInput
inline constexpr std::uint8_t kAsVarDash = 0x02;            // IsDash
// Row 324 (a character's idle animations not shown to others): the idle ('Wait') blend's state bools, which only the
// player's own code sets. Older builds send these bits 0 and ignore them (the byte is kept raw).
inline constexpr std::uint8_t kAsVarServiceWait = 0x04;     // ServiceWait (the idle fidget)
inline constexpr std::uint8_t kAsVarBattleMode = 0x08;      // BattleMode
inline constexpr std::uint8_t kAsVarCaution = 0x10;         // IsCaution
inline constexpr std::uint8_t kAsVarCautionLife = 0x20;     // IsCautionLife (low life)
inline constexpr std::uint8_t kAsVarInHotPlace = 0x40;      // IsInHotPlace
inline constexpr std::uint8_t kAsVarInRain = 0x80;          // IsInRain
// The ONE table of AsVars' names (the game's own AS variable names: main's name tables, f32 0x3ee5990 + offsets at
// +0x6a0, bool 0x3ee5400 + offsets at +0x474, reports/puppet-run-307-4.md and -5.md). The sender reads them
// (coop/host/as_vars.hpp), the receiver writes them (lichii/hook/coop_as_vars.h Writer): both use this table.
inline constexpr std::array<std::string_view, 3> kAsVarFloatNames{"LeftStickLength", "LinearVelXZ", "XZSpeed"};
struct AsVarBool {
  std::string_view name;
  std::uint8_t bit;
};
inline constexpr std::array<AsVarBool, 8> kAsVarBools{{{"IsLeftStickInput", kAsVarLeftStickInput},
                                                       {"IsDash", kAsVarDash},
                                                       {"ServiceWait", kAsVarServiceWait},
                                                       {"BattleMode", kAsVarBattleMode},
                                                       {"IsCaution", kAsVarCaution},
                                                       {"IsCautionLife", kAsVarCautionLife},
                                                       {"IsInHotPlace", kAsVarInHotPlace},
                                                       {"IsInRain", kAsVarInRain}}};
// Row 324: the s32 AS variables, in this order (main's s32 name table: AS/Player_Child.root.asb variable 16).
// WaitServiceType picks which idle fidget the 'Wait' blend plays (Wait_Service_LookAround, _Stretch, _TapFloor,
// _Rain, _Hot, _Cold, _SwordSpin, _RetightBelt clips in the player's AS); only the player's own code sets it, so a
// puppet without it stands in the plain wait. Sent as component as_ints: one s32 per name; a receiver reads the
// names it knows and skips any more (a newer build's), and a sample without it leaves the puppet's values alone.
// carry-walk-fable-4 (owner rc0130 cd044db67: "gliding while carrying persists"): what the game's own carry reads.
// LiftableType is the kind of thing held (the held actor's Liftable parameter, main+0x2d0c610: 0 Rock, 1 RockM,
// 3 Pod, 4 Bomb, 5 Cucco, 6 Plant, 7 Ruto, 12 BombChu, 14 Box; 8 = nothing held): the 'CommonUpper' command's tree
// (root node 12097 > UsingItem and WeaponType at their defaults > 13394 > 13396) picks Pose_<Type>, blended with
// Pose_<Type>_Run by LinearVelXZ, and 'Wait' and 'Move' pick their carry legs by it (nodes 808, 1370, 2637).
// UsingItem and WeaponType are the two switches above it in that tree: UsingItem is written with it on a real Player
// that holds (as sampled, never a value of ours), and WeaponType too since row 501 (design-fix-501 F4a). An older sender sends WaitServiceType only: the others then arrive as kAsVarIntUnsent and
// are not written.
inline constexpr std::array<std::string_view, 4> kAsVarIntNames{"WaitServiceType", "LiftableType", "UsingItem",
                                                                "WeaponType"};
inline constexpr std::int32_t kAsVarIntUnsent = INT32_MIN;
// Row 380 (a character's puppet stands still in its full-stick run while its half-stick jog animates): the rest of
// what the game's 'Move' command reads (AS/Player_Child.root.asb, the same in Player_Adult's: the command's tree, its
// value references and blackboard indices, reports/jog-anim-380.md). The full-stick run's frame controller plays
// Move_Run at a rate from LeftStickLengthClampMin, which only the player's code writes: on a puppet it stayed 0. The
// others pick Move's clip the same way: the turn (RadDiffDirAndLeftStick: the _Curve_ clips), slopes (PerimeterGrade,
// PerimeterGradeSide: _U30/_D30/_LU30/_RU30), ground (sand, ice, grass, water, lava, a narrow ledge, poison water).
// Sent as component as_move: a count, one f32 per name, then a u32 with bit i for kAsVarMoveBools[i]. A receiver reads
// the names it knows and skips any more (a newer build's); a sample without it leaves the puppet's values alone.
inline constexpr std::array<std::string_view, 11> kAsVarMoveFloatNames{
    "LeftStickLengthClampMin", "RadDiffDirAndLeftStick", "PerimeterGrade", "PerimeterGradeSide",
    "Strain", "RadDiffDirAndForwardDir", "DriftingSandRate", "MoveOnIceRate",
    "WaterSurfaceVel", "RadDiffDirAndWaterSurfaceVel", "TouchGrassHeight"};
// Row 501 (design-fix-501 F4b): EquipShield, the switch of the 'CommonUpper' tree between WeaponType and LiftableType
// (FALSE is the branch that plays Pose_<Type>); a receiver writes it on a real Player ONLY while it holds a thing for
// its player (lichii/hook/coop_as_vars.h IsCarryOnlyVar). The bits have no 'unsent': an older sender's bit 7 arrives
// as 0 (false), the value the carry needs anyway, so it is never written outside a carry.
inline constexpr std::array<std::string_view, 8> kAsVarMoveBools{
    "InAir", "InWater", "IsMoveOnLava", "IsEnableGuardAnim", "IsOnNarrowGround", "IsTouchPoisonBogWater", "IsIce",
    "EquipShield"};
struct AsMove {
  std::array<float, kAsVarMoveFloatNames.size()> f{};
  std::uint32_t bits = 0;  // bit i: kAsVarMoveBools[i]; kept raw (a newer build's bit still arrives)
  bool operator==(const AsMove&) const = default;
};
struct AsVars {
  float left_stick_length = 0.0f;  // LeftStickLength
  float linear_vel_xz = 0.0f;      // LinearVelXZ
  float xz_speed = 0.0f;           // XZSpeed
  std::uint8_t bits = 0;
  std::optional<std::array<std::int32_t, kAsVarIntNames.size()>> ints;  // row 324; nothing: an older sender
  std::optional<AsMove> move;  // row 380; nothing: an older sender (or a read that failed)
  bool operator==(const AsVars&) const = default;
};

// PLAYER_SAMPLE component 12's bits (build-pvp-shield-block-p1).
inline constexpr std::uint8_t kGuardStateGuarding = 1u << 0;  // the game's guard bit (EquipmentUser +0x13a0 bit 5)
inline constexpr std::uint8_t kGuardStateLockOn = 1u << 1;    // Z-targeting (a lock-on AS): the guard's narrower angle
inline constexpr std::uint8_t kGuardStateBits = kGuardStateGuarding | kGuardStateLockOn;

struct PlayerSample {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  SampleTime time;
  std::optional<Vec3> position;
  std::optional<Vec3> velocity;  // metres a second
  std::optional<Quat> rotation;
  std::optional<std::string> scene;
  std::optional<Age> age;
  std::optional<Animation> animation;
  std::optional<AsVars> as_vars;
  // fix-twinrova-0140 (component 11, no bump): the sender's Link's Mirror Shield state, as the game's main+0x3062350
  // returns it (coop/host/mirror_shield.hpp; 0 with no shield). Nothing: an older sender or a failed read.
  std::optional<std::uint32_t> shield_state;
  // build-pvp-shield-block-p1 (component 12, no bump): the sender's Link's guard as its game has it, kGuardState* bits
  // (bit 0 the game's guard bit, EquipmentUser +0x13a0 bit 5; bit 1 the Z-target stance). Other bits: never written, dropped on read.
  // Nothing: an older sender or a failed read.
  std::optional<std::uint8_t> guard_state;
  bool operator==(const PlayerSample&) const = default;
};

// TEST_PAYLOAD, used only by the stage 0 test tool. The filler is the rest of
// the body after the sequence number.
struct TestPayload {
  std::uint32_t sequence = 0;
  std::vector<std::uint8_t> filler;
  bool operator==(const TestPayload&) const = default;
};

// JOIN_PARTNER: a warp to another player's scene, in three steps.
//   1. The asker sends kind request, other = the player to join.
//   2. The server relays it to that player, with the asker in the player field.
//   3. That player answers with kind accept (where it stands) or refuse,
//      other = the asker; the server relays it back the same way.
// The server itself answers refuse / not_there when the player to join is
// not in the session. The request id is the asker's own; the answer echoes
// it, so a late answer to an older request can be told apart.
enum class JoinKind : std::uint8_t {
  request = 0,
  accept = 1,
  refuse = 2,
};

// Kept as a raw number on decode, so a newer build's reason still arrives.
enum class JoinRefuseReason : std::uint8_t {
  busy = 1,         // loading, in a cutscene, in a menu or dead
  declined = 2,     // the player said no
  cannot_warp = 3,  // a place nobody may warp into (a boss fight, for example)
  not_there = 4,    // sent by the server: that player is not in the session
};

// Where the answering player stands, for kind accept.
struct JoinTarget {
  std::string scene;  // the game's scene name, 1 to 64 characters
  Vec3 position{};
  Quat rotation{};  // x, y, z, w, as in PLAYER_SAMPLE
  bool operator==(const JoinTarget&) const = default;
};

struct JoinPartner {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t other_player = 1;  // 1 to 4: who to join, or who asked
  std::uint16_t request_id = 0;
  JoinKind kind = JoinKind::request;
  std::optional<JoinTarget> target;  // set only for kind accept
  JoinRefuseReason reason = JoinRefuseReason::busy;  // read only for kind refuse
  bool operator==(const JoinPartner&) const = default;
};

// One shared world flag. Two kinds of key (docs/protocol.md):
// - named: the Murmur3 x86 32-bit hash, seed 0, of the flag's name in the
//   game (flag_hash in codec.hpp), and for an array flag the element in
//   index (0 for a plain flag).
// - key64: a 64-bit-key flag (the game's Bool64bitKey: chests, pots, rupees,
//   Gold Skulltula tokens, enemies), keyed by the placement's 64-bit hash.
//   table names the Bool64bitKey table by its hash; 0 is the game's one
//   table, the only one so far. Always a bool.
// The fields a kind does not use are 0. The value is 4 bytes on the wire,
// read by kind.
enum class FlagKeyKind : std::uint8_t {
  named = 0,
  key64 = 1,
};

struct FlagKey {
  FlagKeyKind kind = FlagKeyKind::named;
  std::uint32_t hash = 0;   // named only
  std::uint16_t index = 0;  // named only
  std::uint64_t key = 0;    // key64 only
  std::uint32_t table = 0;  // key64 only; 0 = the game's one table

  constexpr FlagKey() = default;
  // A named flag.
  constexpr FlagKey(std::uint32_t name_hash, std::uint16_t element)
      : hash(name_hash), index(element) {}
  static constexpr FlagKey key64_flag(std::uint64_t key, std::uint32_t table = 0) {
    FlagKey k;
    k.kind = FlagKeyKind::key64;
    k.key = key;
    k.table = table;
    return k;
  }
  auto operator<=>(const FlagKey&) const = default;
};

enum class FlagKind : std::uint8_t {
  boolean = 0,   // value 0 or 1
  int32 = 1,     // two's complement
  float32 = 2,   // IEEE-754 bits, finite
  uint32 = 3,    // an enum flag's hash, or any other unsigned value
  // A change to a count (small keys, Gold Skulltula tokens, heart pieces),
  // two's complement: +1 got, -1 used. FLAG_SET only, named keys only; the
  // host adds it to its value and answers FLAG_STATE with the int32 total.
  count_delta = 4,
};

struct FlagEntry {
  FlagKey key;
  FlagKind kind = FlagKind::boolean;
  std::uint32_t value = 0;  // raw bits; see FlagKind

  constexpr FlagEntry() = default;
  constexpr FlagEntry(FlagKey k, FlagKind value_kind, std::uint32_t v)
      : key(k), kind(value_kind), value(v) {}
  // A named flag.
  constexpr FlagEntry(std::uint32_t hash, std::uint16_t index, FlagKind value_kind,
                      std::uint32_t v)
      : key(hash, index), kind(value_kind), value(v) {}
  bool operator==(const FlagEntry&) const = default;
};

// Bytes of one flag entry on the wire: u8 key kind, the key (named: u32
// hash, u16 index; key64: u64 key, u32 table), u8 kind, u32 value.
inline constexpr std::size_t kFlagEntrySize = 12;       // named
inline constexpr std::size_t kFlagEntryKey64Size = 18;  // key64
// Most entries one FLAG_SET, FLAG_STATE or FLAG_SNAPSHOT may carry. Keeps a
// message of key64 entries in the u16 body length (3600 x 18 + 5 bytes); a
// larger snapshot is split (split_snapshot).
inline constexpr std::size_t kMaxFlagEntries = 3600;

// FLAG_SET: a player's game changed shared flags. Goes to the server, which
// relays it to the host only. 1 to kMaxFlagEntries entries, each key at most
// once.
struct FlagSet {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::vector<FlagEntry> flags;
  bool operator==(const FlagSet&) const = default;
};

// FLAG_STATE: the host's answer, which every player applies, the host
// included. Sent by the host; the server keeps the values and relays it to
// everyone else. Same rules for the entries as FLAG_SET.
struct FlagState {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, 1 to 4 relayed
  std::vector<FlagEntry> flags;
  bool operator==(const FlagState&) const = default;
};

// FLAG_RESET: the host loaded a save. The flags its load changed, as its
// game has them now, 0s included. Sent by the host only; the server keeps
// the values (replacing what it had) and relays it to everyone else, who
// write them exactly: no merging (max, OR) and no one-way rule, so the
// group's state follows the host's save (docs/flags.md, "Saves"). Same
// entries as FLAG_STATE (1 to kMaxFlagEntries, no count deltas); a longer
// reset is several messages in a row.
// FLAG_ORIGIN (server only): the player whose FLAG_SET the server just
// passed to the host. Sent to every other player but the host, before the
// host's FLAG_STATE answer, so a game can say who made the change it gets
// (the chat notices, docs/setup.md). The flags are the FLAG_SET's.
struct FlagOrigin {
  std::uint8_t player_number = kPlayerSelf;  // 1 to 4: who asked
  std::vector<FlagEntry> flags;
  bool operator==(const FlagOrigin&) const = default;
};

struct FlagReset {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, 1 to 4 relayed
  std::vector<FlagEntry> flags;
  // design-reset-fence-seq-0144: the server's load number for this message (each part its own, rising); 0 from the
  // host (the server refuses a host's non-zero one and stamps it). A guest's game sends it back as FLAG_LOAD.
  std::uint32_t load = 0;
  bool operator==(const FlagReset&) const = default;
};

// FLAG_LOAD (136, design-reset-fence-seq-0144), channel 1, both ways. From a guest's game: the highest load number of
// the FLAG_RESETs its game has applied, sent in the frame that applied them, before that frame's FLAG_SET; the same
// ordered channel makes every FLAG_SET before it "made before the reset". From the server, once to a joiner before
// its snapshot: the room and the load number it starts at. room: the server session's random id (0 never sent by a
// server).
struct FlagLoad {
  std::uint32_t room = 0;
  std::uint32_t load = 0;
  bool operator==(const FlagLoad&) const = default;
};

// SAVE_ASK: a guest asks the host for its save (docs/protocol.md, "Save
// transfer"). The server passes it to the host only, with the asker's number.
struct SaveAsk {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a guest, 1 to 4 relayed
  bool operator==(const SaveAsk&) const = default;
};

// SAVE_PART: one part of the host's save (a packed save slot, see
// coop/host/save_transfer.hpp). Every part carries the whole transfer's
// header, so a receiver can check each one alone. Only the host sends it; the
// server passes it to `to_player`, or to every other player for 0.
inline constexpr std::uint32_t kMaxSaveBytes = 1u << 20;  // a slot is about 170 KB
inline constexpr std::size_t kMaxSavePart = 16384;
inline constexpr std::uint16_t kMaxSaveParts =
    static_cast<std::uint16_t>((kMaxSaveBytes + kMaxSavePart - 1) / kMaxSavePart);
enum class SaveReason : std::uint8_t {
  join = 1,       // a guest asked (it joined)
  host_load = 2,  // the host loaded a save: every guest reloads
};
struct SavePart {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, 1 to 4 relayed
  std::uint8_t to_player = 0;                // 0: every guest; 1 to 4: that one
  std::uint32_t transfer_id = 0;
  SaveReason reason = SaveReason::join;
  std::uint32_t total_size = 0;  // 1 to kMaxSaveBytes
  std::uint32_t crc32 = 0;       // of all total_size bytes
  std::uint16_t index = 0;       // 0 to count - 1
  std::uint16_t count = 1;       // ceil(total_size / kMaxSavePart)
  std::vector<std::uint8_t> data;  // kMaxSavePart bytes, the last part the rest
  bool operator==(const SavePart&) const = default;
};
// The parts a save of `total_size` bytes has, and part `index`'s size; 0 for
// a size out of range.
std::uint16_t save_part_count(std::uint32_t total_size);
std::size_t save_part_size(std::uint32_t total_size, std::uint16_t index);

// FLAG_SNAPSHOT: every shared flag, in parts 0 to part_count - 1, sent in
// order on the progress channel. The server sends it to a player who joins;
// a new host sends it to the server to start the table. An empty table is
// one part with no entries. 0 to kMaxFlagEntries entries per part, each key
// at most once in a part.
struct FlagSnapshot {
  std::uint16_t part = 0;
  std::uint16_t part_count = 1;  // at least 1, more than part
  std::vector<FlagEntry> flags;
  bool operator==(const FlagSnapshot&) const = default;
};

// HOST: who hosts the session, the player whose game is the truth for
// shared flags. Sent by the server on the progress channel to a player who
// joins (before its FLAG_SNAPSHOT) and to everyone when the host changes. The
// first player in hosts; when the host leaves, the remaining player with the
// lowest number takes over.
struct Host {
  std::uint8_t player_number = 1;  // 1 to 4
  bool operator==(const Host&) const = default;
};

// The child's Goron's Bracelet, sent as `hand`: the game wears it as an
// accessory (kind 14), not as hand armor (docs/puppet.md).
inline constexpr std::string_view kChildBraceletPrefix = "Armor_Child_Gauntlet_";

// The only head pieces a puppet wears: the masks, `Armor_Child_Mask_*` (the
// game's ten; there are no adult masks, and the base `Armor_Mask_Base` is none).
// PlayerStatus.EquipHeadArmor also names the Lens of Truth once a player has
// it: `Armor_GlassTruth`, the age-less base actor whose model is the ADULT
// glasses with no animation or physics for their hanging lenses. The game
// never draws that name on Link (it wears Armor_Child_/Adult_GlassTruth only
// while the Lens is in use). Worn and shown on a puppet it drew the adult
// glasses' unposed mesh as orange spikes from the head and shoulders and a
// long streak along the ground on every puppet (row 197; 0.11.6 to 0.11.8).
constexpr bool is_drawn_head(std::string_view name) {
  constexpr std::string_view kPrefix = "Armor_Child_Mask_";
  return name.size() > kPrefix.size() && name.starts_with(kPrefix);
}

// What a player wears and holds (docs/puppet.md, "Equipment"). Each name is
// the game's actor name of that piece, for example "Weapon_Sword_Kokiri" or
// "Armor_Adult_Goron"; an empty name is nothing in that slot. A field that is
// not set is unknown: the sender could not read it, and the receiver keeps
// what it had.
struct Equipment {
  std::optional<std::string> weapon;   // sword
  std::optional<std::string> shield;
  std::optional<std::string> armor;    // tunic
  std::optional<std::string> boots;
  std::optional<std::string> head;     // mask (child), or head armor
  std::optional<std::string> hand;     // gauntlets, or the child's bracelet
  std::optional<std::string> ocarina;
  std::optional<std::string> arrow;    // arrow kind for the bow
  // Bit i set: the game's equipment slot i is drawn (in hand), not sheathed.
  // Slots 0 to 7; see docs/puppet.md for which slot is which.
  std::optional<std::uint8_t> drawn;
  // The item in the game's equipment slot 3 (slingshot, bow), by the name of
  // its actor; "" when the slot is empty. In hand when bit 3 of drawn is set.
  std::optional<std::string> held;
  // The same for the other hand slots: 0 (what is really in the sword hand),
  // 1, 2, 5 and 6. In hand when that slot's bit of drawn is set.
  std::optional<std::string> weapon_slot;
  std::optional<std::string> sub_weapon;
  std::optional<std::string> third_weapon;
  std::optional<std::string> tool;
  std::optional<std::string> sub_tool;
  // The player's colour, 0xRRGGBB. Unset: the player chose none (a receiver
  // uses its slot's colour, coop::protocol::slot_color).
  std::optional<std::uint32_t> color;
  // Bit i set: the piece in slot i burns (its ELink user plays Chemical_Fire,
  // the flame the game's chemistry starts on a lit Deku stick). 0 when none.
  std::optional<std::uint8_t> lit;
  bool operator==(const Equipment&) const = default;
};

// `now` with each field it does not carry taken from `before`: what a
// receiver keeps after a PLAYER_EQUIP, and what a sender sends after a read
// that failed for one frame.
inline Equipment merge_equipment(const Equipment& before, const Equipment& now) {
  Equipment e = now;
  auto keep = [](auto& field, const auto& old) {
    if (!field) field = old;
  };
  keep(e.weapon, before.weapon);
  keep(e.shield, before.shield);
  keep(e.armor, before.armor);
  keep(e.boots, before.boots);
  keep(e.head, before.head);
  keep(e.hand, before.hand);
  keep(e.ocarina, before.ocarina);
  keep(e.arrow, before.arrow);
  keep(e.drawn, before.drawn);
  keep(e.held, before.held);
  keep(e.weapon_slot, before.weapon_slot);
  keep(e.sub_weapon, before.sub_weapon);
  keep(e.third_weapon, before.third_weapon);
  keep(e.tool, before.tool);
  keep(e.sub_tool, before.sub_tool);
  keep(e.color, before.color);
  keep(e.lit, before.lit);
  return e;
}

// The colour of a player who chose none: one per player number (1 to 4),
// far apart on the colour wheel. 0 (and anything above 4) gets white.
inline constexpr std::uint32_t slot_color(std::uint8_t player_number) {
  switch (player_number) {
    case 1: return 0x3070FF;  // blue
    case 2: return 0xFF3030;  // red
    case 3: return 0x30D040;  // green
    case 4: return 0xFFC020;  // yellow
    // Protocol 11: up to 16 players, each its own colour.
    case 5: return 0xA040FF;   // purple
    case 6: return 0xFF7A20;   // orange
    case 7: return 0x20D0E0;   // cyan
    case 8: return 0xFF60B0;   // pink
    case 9: return 0xA0FF40;   // lime
    case 10: return 0x20A080;  // teal
    case 11: return 0x9A6030;  // brown
    case 12: return 0x2040A0;  // navy
    case 13: return 0xA02040;  // crimson
    case 14: return 0x909020;  // olive
    case 15: return 0xB0B0B0;  // silver
    case 16: return 0x404040;  // charcoal
    default: return 0xFFFFFF;
  }
}

// PLAYER_EQUIP: a player's equipment, sent reliably on every change and again
// when another player joins. Same player field rules as PLAYER_SAMPLE.
struct PlayerEquip {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  Equipment equipment;
  bool operator==(const PlayerEquip&) const = default;
};

// ---------------------------------------------------------------- objects
// Shared enemies and projectiles (docs/objects.md, docs/protocol.md "Objects").

enum class ObjectKind : std::uint8_t {
  placed = 0,  // value is the placement hash; maker is 0
  made = 1,    // value is the maker's own counter; maker is 1 to 4
};

// 10 bytes on the wire: u8 kind, u8 maker, u64 value.
struct ObjectId {
  ObjectKind kind = ObjectKind::placed;
  std::uint8_t maker = 0;
  std::uint64_t value = 0;
  auto operator<=>(const ObjectId&) const = default;
  bool operator==(const ObjectId&) const = default;
};

// OBJECT_SAMPLE component ids. 1 to 4 and 7 are laid out as in PLAYER_SAMPLE.
enum class ObjectComponent : std::uint16_t {
  time = 1,
  position = 2,
  velocity = 3,
  rotation = 4,
  animation = 7,
  life = 16,
  fuse = 17,
  state = 18,
  slots = 19,  // protocol 10, issue 150: a boss's other AS slots (below)
  bsa = 20,    // native boss sync: a boss's brain and action verbs (BossBsa below)
  hit = 21,    // protocol 14: the hit the owner's game took (ObjectHit below)
  strike = 22,  // row 230: a Redead's or Gibdo's scream that froze the owner's Link (ObjectStrike below)
  orders = 23,  // protocol 16, row 222: the battle manager's orders this enemy took (BossOrders below)
  variants = 24,  // row 222 part 2: the variation (plug name) of the owner's boss actions (BossVariants below)
  // 25-28: protocol 18, sync plan S1, keyed values (KeyedValues below) the server keeps and merges for every object
  // without knowing what they mean.
  brain = 25,   // an actor's AI blackboard keys, by the hash of the game's key name (sync plan S2: row 149 and on)
  plugs = 26,   // a room's plugs: switches, torches, block seats, held floor switches (sync plan S4)
  clocks = 27,  // a room's platform clocks: mover words on the server clock (sync plan S4)
  events = 28,  // a room's running gimmick events, with their start time (sync plan S4/S6)
  shots = 29,   // Twinrova hand-over: the owner's boss's bullets awake now (BossShots below)
  shooter = 30,  // rows 222, 286: the calls a boss part's Shooter took on its owner's game (BossShooterCalls below)
  look = 31,     // row 344: how the owner's game draws its model now (ObjectLook below)
  // design-boss-part-targets S4 (0.14.1): a group root's orders to each of its parts, in the root's samples
  // (BossPartOrders below). The first id over 31: read_object_state's seen mask is 64 bits wide.
  part_orders = 32,
};

struct ObjectLife {
  std::int32_t life = 0;
  std::int32_t max = 0;
  bool operator==(const ObjectLife&) const = default;
};

namespace object_state {
inline constexpr std::uint8_t in_fight = 1u << 0;
inline constexpr std::uint8_t held = 1u << 1;
inline constexpr std::uint8_t asleep = 1u << 2;
// S2 (event-owner-0116): its owner's own Link's event binds it (a talk, a
// cutscene the owner's game plays with it). A copy of an actor with its own
// game logic (an Enemy_: a Deku Scrub) then keeps that logic; only the
// event's result reaches it (its flags). An older build ignores the bit.
inline constexpr std::uint8_t in_event = 1u << 3;
// Boss turns (0.11.8): the owner's enemy is in an attack, read from its game's own action verb attribute Attack
// (the attributes of its BSA's current action verbs, as the game's own method main+0x507be0 reads them). The server
// hands the enemy to the next player at an attack end (Session::next_turn). An older build ignores the bit.
inline constexpr std::uint8_t attacking = 1u << 4;
// The sender reads attacks (the bit above means something): set on every sample of an enemy whose BSA it reads.
// Turns only for enemies whose owner sets it, so an older owner's boss keeps its one owner.
inline constexpr std::uint8_t attack_read = 1u << 5;
// design-boss-part-targets 6a (protocol 25): on a group root's samples, its owner's game has a joined order out to
// its parts (Bongo Bongo's two-hand order, the clap: both hands must run in one game). The server then gives every
// own part of that root (object_group::own_owner) to the root's owner and holds the parts' rotation until the bit is
// gone and no part is mid-attack (server/boss_parts.hpp). An older server ignores the bit (no join).
inline constexpr std::uint8_t parts_join = 1u << 6;
}  // namespace object_state

// Issue 150 (protocol 10): one more AS slot of the owner's actor than slot 0
// (Gohma's eye guard and eyelids play on their own slots). slot is 1 or more
// and below 32; no slot twice. An empty name: the slot plays nothing.
struct SlotAnimation {
  std::uint8_t slot = 1;
  Animation animation;
  bool operator==(const SlotAnimation&) const = default;
};
inline constexpr std::size_t kMaxObjectSlots = 8;
inline constexpr std::uint8_t kMaxSlotIndex = 31;

// Native boss sync (docs/dungeons-boss.md, "Native boss sync"): what the
// owner's game did to a boss's BSA component (the game's brain and action
// verbs), so the other games do the same to their copy through the game's own
// functions. An optional component: an older build skips it.
// - A change is one call of the owner's game: a brain verb set (verb, force)
//   or an action verb request. seq counts them for this boss, from 1.
// - recent holds the newest kMaxBossChanges changes, oldest first, in every
//   sample, so a lost sample loses none and a copy makes every change once,
//   in the owner's order.
// - brain_verb and action are the state now (the verb the owner's boss has,
//   the last action asked): where a copy starts (it joined, the owner
//   changed, or it missed more than recent holds), and what it is put back
//   to when it differs for long.
struct BossAction {
  std::int32_t verb = 0;
  std::int32_t slot = 0;
  std::uint16_t flags = 0;
  // The request's three places (target, look-at, a third), each optional
  // (the game marks a missing one NaN), and its pair of extra values.
  std::array<std::optional<Vec3>, 3> places{};
  std::optional<std::array<float, 2>> extra;
  bool changed = true;  // the game's own "the verb changed" argument
  bool operator==(const BossAction&) const = default;
};
struct BossBrain {
  std::int32_t verb = 0;
  bool force = false;
  bool operator==(const BossBrain&) const = default;
};
struct BossChange {
  std::uint32_t seq = 0;
  std::variant<BossBrain, BossAction> what;
  bool operator==(const BossChange&) const = default;
};
inline constexpr std::size_t kMaxBossChanges = 8;
struct BossBsa {
  std::uint32_t seq = 0;  // the owner's changes so far (the newest one's seq)
  std::int32_t brain_verb = 0;
  std::optional<BossAction> action;
  // At most kMaxBossChanges, seqs rising by one or more, none above seq.
  std::vector<BossChange> recent;
  bool operator==(const BossBsa&) const = default;
};

// Protocol 14 (every hit shows on every screen): the incoming hit an enemy's Life component took, as the
// game's own damage step read it (Life +0x240..+0x2d8, 38 words: attacker, hit id, present, attack kind and
// its parameters, the hit's place at +0x27c, the attacker's place at +0x2a0). The sender zeroes the attacker
// pointer (words 0 and 1); the receiver puts its own attacker, a fresh hit id and its present flag in, so its
// game judges the same hit (weapon, element, place) through its own damage step. Passed on unread otherwise.
inline constexpr std::size_t kHitRecordWords = 38;
using HitRecord = std::array<std::uint32_t, kHitRecordWords>;

// Component 21: the newest hit the owner's game took on this object, sent in its samples for a short
// while after (they may be lost); seq is the owner's own hit count for it, from 1, so each is replayed once.
struct ObjectHit {
  std::uint32_t seq = 0;
  HitRecord record{};
  bool operator==(const ObjectHit&) const = default;
};

// Component 22 (row 230): the scream of a Redead or Gibdo that froze its owner's own Link (the game's
// Redead.action.sleepparalysis module sets up a sensor attack on its target: the owner's Link only, as a
// game's AI never targets a puppet). The kind words of the hit the owner's Link took (Life +0x250 up to the
// hit's place, as PvpKind below: plain values). Sent in its samples for a short while (they may be lost); seq
// is the owner's own count of them, from 1. Each other game whose own Link stands in the scream's reach
// (RedeadParam: within 5.5 m and 45 degrees of the enemy's front) takes that hit on its own Link once.
// An older reader skips it by its length: no version change.
inline constexpr std::size_t kStrikeKindWords = 11;
struct ObjectStrike {
  std::uint32_t seq = 0;
  std::array<std::uint32_t, kStrikeKindWords> kind{};
  bool operator==(const ObjectStrike&) const = default;
};

// Component 23 (protocol 16, row 222): the orders a boss part took from its game's battle manager, as the game's own
// message (Twinrova: Enemy_KotakeKoumeBattleManager tells Kotake and Koume the battle state through messages
// 0x70210000 and 0x70210001, read by ExecuteKotakeKoumeReceiveMessageProc). The owner's game sends the ones its
// part took; a copy game puts the same messages into its part (coop_boss_orders.h), so one manager decides for
// every game. `type` is the game's message type and `payload` its 0x16-byte payload, passed on unread. seq is the
// owner's own count for this part, from 1; recent holds the newest kMaxBossOrders, oldest first.
inline constexpr std::size_t kBossOrderPayload = 0x16;
inline constexpr std::size_t kMaxBossOrders = 6;
struct BossOrder {
  std::uint32_t seq = 0;
  std::uint32_t type = 0;
  std::array<std::uint8_t, kBossOrderPayload> payload{};
  bool operator==(const BossOrder&) const = default;
};
struct BossOrders {
  std::uint32_t seq = 0;  // the newest order's seq
  std::vector<BossOrder> recent;
  bool operator==(const BossOrders&) const = default;
};

// Component 32 (design-boss-part-targets S4, 0.14.1): the orders a group root's game gave each of its parts, sent in
// the ROOT's samples. The deciding game is the root's owner's, also for a part with a player of its own
// (object_group::own_owner), so a part's game takes them from the root's samples, not from the part's. `to` is the
// part's place in the root's fixed part-name list (lichii/hook/coop_objects_sync.h OrdersPartIndex), each at most
// once, and `orders` is as component 23 (same seqs: the root owner's own count for that part). Protocol 22: a game
// skips 32 by its length, but a protocol 21 server re-encodes the samples it relays and keeps without 32, so mixed
// versions are refused at HELLO. Ganondorf's floor tiles never ride here (his tiles entry stays in component 23).
inline constexpr std::size_t kMaxBossPartOrders = 8;
struct BossPartOrder {
  std::uint8_t to = 0;
  BossOrders orders;
  bool operator==(const BossPartOrder&) const = default;
};
struct BossPartOrders {
  std::vector<BossPartOrder> parts;  // at most kMaxBossPartOrders, each `to` once
  bool operator==(const BossPartOrders&) const = default;
};

// Component 24 (row 222 part 2, protocol 17: an older reader skips it by its length, but a protocol 16 server keeps
// only the components it knows in an object's last state, and a 0.11.12 copy runs its own variation): the variation of the owner's boss actions. The game asks a move with an optional plug name and runs
// the command '<verb's name>:<plug name>' (no plug: the verb's plain command), main+0xbe070: Twinrova's ranged
// attack is plain for Fire and 'Ice', '1FeintFire', ... for the others. The bsa component (20) carries no name, so a
// copy named its own last plug and could run another variation. One entry per action change in bsa's recent (its
// seq), the plug name or empty for a plain ask; recent holds the newest kMaxBossVariants, oldest first; names are
// 1 to kMaxBossVariantChars printable ASCII characters or empty.
inline constexpr std::size_t kMaxBossVariants = 8;
inline constexpr std::size_t kMaxBossVariantChars = 32;
struct BossVariant {
  std::uint32_t seq = 0;  // the action change's seq (bsa's recent)
  std::string name;       // its plug name; empty: asked with no plug
  // A named ask's places (row 222, diag run 20261123-160338: Twinrova's 'Ice' aims at the Link these name): bsa's
  // action leaves them out for an ask by plug, as older copies expect. Finite; none for a plain ask (bsa has them).
  std::array<std::optional<Vec3>, 3> places{};
  // The ask's place kind (its request's word at 0x34; the game's default 0x10), plain or named. Row 222 (run
  // 20261124-011531): the game keeps it with the move's places and each asking node sets its own (Twinrova's 121
  // node 0, another of her nodes 0x10); the owner's places put in under another kind gave the copy no shot.
  std::uint32_t kind = 0x10;
  bool operator==(const BossVariant&) const = default;
};
struct BossVariants {
  std::vector<BossVariant> recent;
  bool operator==(const BossVariants&) const = default;
};
// Whether a plug name may go on the wire (empty, or 1 to kMaxBossVariantChars printable ASCII characters).
bool ValidVariantName(std::string_view name);

// Component 30 (rows 222 and 286, protocol 18; 0.12.0 is the first release with it, so no bump): the calls a boss
// part's Shooter took on its owner's game, the game's own three verbs (prepare wakes a kept bullet, shoot fires it,
// sleep puts it back; hos_coop_boss_shooter.h). A copy runs the same calls through the same verbs
// (lichii/hook/coop_boss_shooter.h), so the owner's game decides every shot. `asked`: the record the caller asked
// (-1: the first free one); `index`: the record prepare took (else as asked). `tail` holds the params' plain words:
// kBossShooterPrepareTail for prepare, kBossShooterShootTail for shoot (the rest 0), none for sleep; on the wire
// only those bytes. seq is the owner's count for this part, from 1; recent holds the newest kMaxBossShooterCalls,
// oldest first, seqs rising, nonzero, at most `seq`. An empty list with any seq (also 0) is valid: it tells a copy
// its owner shares shots.
inline constexpr std::size_t kBossShooterTail = 0x48;
inline constexpr std::size_t kBossShooterPrepareTail = 0x48;
inline constexpr std::size_t kBossShooterShootTail = 0x20;
inline constexpr std::size_t kMaxBossShooterCalls = 8;
enum class BossShooterKind : std::uint8_t { prepare = 1, shoot = 2, sleep = 3 };
struct BossShooterCall {
  std::uint32_t seq = 0;
  BossShooterKind kind = BossShooterKind::prepare;
  std::uint32_t key = 0;
  std::int32_t asked = -1;
  std::int32_t index = -1;
  std::array<std::uint8_t, kBossShooterTail> tail{};
  bool operator==(const BossShooterCall&) const = default;
};
struct BossShooterCalls {
  std::uint32_t seq = 0;  // the newest call's seq (0: none yet)
  std::vector<BossShooterCall> recent;
  bool operator==(const BossShooterCalls&) const = default;
};
// The bytes of a call's tail that go on the wire.
constexpr std::size_t BossShooterTailOnWire(BossShooterKind kind) {
  return kind == BossShooterKind::prepare ? kBossShooterPrepareTail
       : kind == BossShooterKind::shoot   ? kBossShooterShootTail
                                          : 0;
}

// Components 25-28 (protocol 18, sync plan S1): keyed values of an object (25 its AI blackboard; 26-28 a room's) (docs/protocol.md "Keyed
// values"). A key is an owner (u64: a placement hash, or 0 for the object itself) and a name (u32: Murmur3 of the
// game's own name for it: a blackboard key, a plug, a word, an event). The server keeps one merged list per component in the object's
// last state, so HANDOVER_STATE, a late player's OBJECT_SPAWN and a new owner all get every value: a full list
// replaces it, a delta changes only the keys it names (remove takes a key away). Keys rise (owner, then name), each
// once; a full list holds no remove; floats finite; at most kMaxKeyedValues, kept or sent.
inline constexpr std::size_t kMaxKeyedValues = 256;
struct KeyedRemove {
  bool operator==(const KeyedRemove&) const = default;
};
// Wire type: 0 remove, 1 s32 (a bool as 0 or 1), 2 f32, 3 vec3, 4 u64 time (server clock, microseconds).
using KeyedData = std::variant<KeyedRemove, std::int32_t, float, Vec3, std::uint64_t>;
struct KeyedValue {
  std::uint64_t owner = 0;
  std::uint32_t name = 0;
  KeyedData value = std::int32_t{0};
  bool operator==(const KeyedValue&) const = default;
};
struct KeyedValues {
  bool full = false;  // the whole list (replaces what is kept); false: a delta
  std::vector<KeyedValue> values;
  bool operator==(const KeyedValues&) const = default;
};
// kept (if any) changed by in, as a full list without removes. Keys a delta adds past kMaxKeyedValues are left out
// and counted in dropped.
KeyedValues MergeKeyed(const KeyedValues* kept, const KeyedValues& in, std::size_t& dropped);

// Row 344: how the owner's game draws the actor's model now, so the copies are drawn the same. Sent only while
// one value is not 0 (no component: all 0). On the wire: a u8 mask, then one f32 for each bit set, lowest bit
// first; a reader keeps the bits it knows and skips the others' f32s, so a later build can add values.
// - bit 0, stun: the model's stun look (the blue of a Deku Nut, boomerang or hookshot stun), the ratio the game's
//   own setter main+0x2e1e970 stores at model + 0x94 (the AI node ExecuteModelStunRatio sets it, fading it out
//   over the enemy's EnemyParam StunColorFadeTime by its StunColorIntensityCurve; its colour is SpecialFxParam's
//   StunFxColorHigh/Middle/Low).
// - bit 1, stun_shown: the value that setter stores at model + 0x9c (the ratio itself, or its curve's value
//   when the model's + 0x12a bit 6 is set).
// - bits 2-5, hurt (row 349): the model's hit flash colour, r g b and strength, the four floats at model + 0x20
//   (the AI node ExecuteSetAndCountModelDamageColor sets them through main+0x2e1d200: (1, 0, 0, 1) the red flash,
//   0 to end it; dirty bit 0x4). Sent (all four) while one is not 0.
// - bits 6-7, damage and damage_shown (row 349): the stun look's sibling, the damage look's ratio at model + 0x90
//   and the value drawn at + 0x98 (setter main+0x6323d0, dirty bit 0x4000). Sent (both) while one is not 0.
// The stun pair is always sent with the component. All eight bits are used: a further value needs a new component.
namespace object_look {
inline constexpr std::uint8_t stun = 1u << 0;
inline constexpr std::uint8_t stun_shown = 1u << 1;
inline constexpr std::uint8_t hurt = 0x3cu;  // bits 2-5: hurt[0..3]
inline constexpr std::uint8_t damage = 1u << 6;
inline constexpr std::uint8_t damage_shown = 1u << 7;
inline constexpr std::uint8_t known = 0xffu;
}  // namespace object_look
struct ObjectLook {
  float stun = 0.0f;
  float stun_shown = 0.0f;
  std::array<float, 4> hurt{};  // row 349: the hit flash (r, g, b, strength)
  float damage = 0.0f;          // row 349
  float damage_shown = 0.0f;    // row 349
  bool operator==(const ObjectLook&) const = default;
};
// Component 29 (Twinrova hand-over, no protocol bump: older builds skip it by its length): the owner's boss's
// bullets in flight. Twinrova's bullets are made once at room load and kept (state 3); her AI fires one by waking it
// (state 4, NEXT66), with no create. A copy's own AI wakes its bullets on its own time and after hand-overs in other
// windows than the owner's (NEXT49: 4 of 11): a copy knows the owner's shots by these (coop_boss_shots.h). Each: seq
// (the owner's game's own count of wakes, from 1, never back over hand-overs and rejoins), the bullet's name (1 to
// kMaxBossShotChars printable ASCII) and its place now.
// recent holds the bullets awake now, at most kMaxBossShots, oldest first; an empty list (sent for a while after the
// last one ends) says none is.
inline constexpr std::size_t kMaxBossShots = 8;
inline constexpr std::size_t kMaxBossShotChars = 64;
struct BossShot {
  std::uint32_t seq = 0;
  std::string name;
  Vec3 position{};
  bool operator==(const BossShot&) const = default;
};
struct BossShots {
  std::uint32_t seq = 0;  // the newest shot's seq
  std::vector<BossShot> recent;
  bool operator==(const BossShots&) const = default;
};
// Whether a bullet name may go on the wire (1 to kMaxBossShotChars printable ASCII characters).
bool ValidShotName(std::string_view name);

// The components of OBJECT_SAMPLE, OBJECT_SPAWN and HANDOVER_STATE. time is
// always sent; the others when the sender has them. Floats must be finite.
struct ObjectState {
  SampleTime time;
  std::optional<Vec3> position;
  std::optional<Vec3> velocity;  // metres a second
  std::optional<Quat> rotation;
  std::optional<Animation> animation;
  std::optional<ObjectLife> life;
  std::optional<float> fuse;          // seconds left
  std::optional<std::uint8_t> state;  // object_state bits
  std::optional<std::vector<SlotAnimation>> slots;  // issue 150: bosses only
  std::optional<BossBsa> bsa;                       // native boss sync: bosses only
  std::optional<ObjectHit> hit;                     // protocol 14: the owner's newest hit taken
  std::optional<ObjectStrike> strike;               // row 230: the owner's Link frozen by its scream
  std::optional<BossOrders> orders;                 // protocol 16: its battle manager's orders (row 222)
  std::optional<BossVariants> variants;             // row 222 part 2: its owner's action variations (protocol 17)
  std::optional<KeyedValues> brain;                 // protocol 18 (sync plan S1): keyed values, components 25-28
  std::optional<KeyedValues> plugs;
  std::optional<KeyedValues> clocks;
  std::optional<KeyedValues> events;
  std::optional<BossShots> shots;                   // Twinrova hand-over: its owner's shots (component 29, no bump)
  std::optional<BossShooterCalls> shooter;          // rows 222, 286: its Shooter's calls (component 30)
  std::optional<ObjectLook> look;                   // row 344: its model's stun look (component 31)
  std::optional<BossPartOrders> part_orders;        // design-boss-part-targets S4: a root's orders per part (32)
  bool operator==(const ObjectState&) const = default;
};
// The server's keep rule for components 25-28: each of s's keyed lists merged onto kept's (MergeKeyed); a list s
// lacks stays as kept. Returns the keys left out (over kMaxKeyedValues).
std::size_t KeepKeyed(const ObjectState* kept, ObjectState& s);

namespace object_presence {
inline constexpr std::uint8_t awake = 1u << 0;
inline constexpr std::uint8_t in_fight = 1u << 1;
inline constexpr std::uint8_t targeting = 1u << 2;  // targeting our player
// A boss whose intro this game has not played: its own boss is still in its
// pre-battle phase (Gohma on the ceiling), so it must not own the boss; its AI
// would hold every game's boss there.
inline constexpr std::uint8_t unready = 1u << 3;
// Boss turns (boss-turns-older-0119): this game reads its bosses' attacks (object_state::attack_read in its
// samples when it owns one) and takes turns. An older build never sets it: the server gives it no turn, as a
// boss it owned would never send an attack end and keep its one owner for the rest of the fight.
// A game also sets it on the plain enemy kinds it lists for turns (ai-turns, CoopObjects::TurnsAsEnemy): no layout change.
inline constexpr std::uint8_t takes_turns = 1u << 4;
// Row 212 (gerudo-212): this game's own level logic made this encounter (not a copy of another game's) and answers
// its death with its own defeat event: Gerudo Fortress's cell guards (GerudoFortress_Common_Level_CarpenterSet_0N:
// SageOfSpirit_RescueCarpenter, Player_Event EventPlayerWarpToTargetActor, GerudoThiefDropKey). The server keeps
// such an object with a game that sets this bit (OBJECT_OWNER never moves it to one that does not), so the death,
// the key and the carpenter freed run in a game whose logic made the fight. An older server ignores the bit.
inline constexpr std::uint8_t own_logic = 1u << 5;
// Row 222 (Twinrova, option C): this object is a boss's battle manager (Enemy_KotakeKoumeBattleManager): its game's
// manager chooses its sisters' battle state the whole fight, from its own Link, and no other game's manager knows
// that state. The server moves such a group's root only from an unfit, unready or gone owner (Session::orders_root),
// never by distance, a nearer player, a chase or a stun hit. An older server ignores the bit.
inline constexpr std::uint8_t battle_manager = 1u << 6;
// Row 232 (Dead Hand): set on a boss's entry by a game where a summoned piece of that boss that this game owns holds
// this game's own Link (one of Dead Hand's hands, owned here, in its grab). The boss's AI answers a grab only in its
// own game (OneShotDeadHandHandSendMessage MessageAppear: he rises by the held Link), so a player grabbed in a game
// that does not own him was held with nothing rising. The server hands the boss to that game once its owner's attack
// has ended (Session::grab_owner), unless its owner is held too. An older server ignores the bit.
// Row 306: on a non-boss object the same bit says "this game's own Link holds it" (the hook's carry claim: a Cucco's
// `Lifted`, child Ruto's `Act_LiftRest`, not its owner's own carry). The server hands it to that game at once, fight
// lock or cooldown (Session::carry_owner), unless its owner holds it too. An older server ignores it there as well.
inline constexpr std::uint8_t grabbed_here = 1u << 7;
}  // namespace object_presence

struct ObjectPresence {
  ObjectId id;
  std::uint8_t flags = 0;  // object_presence bits
  bool operator==(const ObjectPresence&) const = default;
};

// Most objects in one OBJECT_PRESENT.
inline constexpr std::size_t kMaxPresentObjects = 1024;
inline constexpr std::size_t kMaxActorNameChars = 64;

// OBJECT_PRESENT: the shared objects the sender has loaded in a scene. It
// replaces the sender's previous list for that scene. No id twice.
struct ObjectPresent {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::vector<ObjectPresence> objects;
  bool operator==(const ObjectPresent&) const = default;
};

// OBJECT_OWNER (server only): who owns an object now. owner 0: nobody.
struct ObjectOwner {
  ObjectId id;
  std::uint8_t owner = 0;
  std::uint16_t epoch = 0;
  std::uint32_t group = 0;  // 0: none
  bool operator==(const ObjectOwner&) const = default;
};

// HANDOVER_ASK (server only, to the owner): let go of it to `to_player`.
struct HandoverAsk {
  ObjectId id;
  std::uint16_t epoch = 0;
  std::uint8_t to_player = 1;
  bool operator==(const HandoverAsk&) const = default;
};

// HANDOVER_STATE: the old owner's last state, relayed to the new owner.
struct HandoverState {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  ObjectState state;
  bool operator==(const HandoverState&) const = default;
};

namespace object_spawn {
inline constexpr std::uint8_t projectile = 1u << 0;
// design-farore-puppet: read only for FaroreWindWarpPoint. settled = it was
// already there (no flash; the server adds it to every spawn it sends again),
// arrived = its maker came out of a warp at it (the arrive flash). Neither =
// just set (the set flash).
inline constexpr std::uint8_t settled = 1u << 1;
inline constexpr std::uint8_t arrived = 1u << 2;
}  // namespace object_spawn

// OBJECT_SPAWN: the maker made it (kind made, maker = the sender's number).
// Owner is implied: the maker, epoch 0.
struct ObjectSpawn {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::string actor;  // the game's actor name, up to 64 characters
  std::uint8_t flags = 0;  // object_spawn bits
  ObjectState state;
  bool operator==(const ObjectSpawn&) const = default;
};

// OBJECT_SAMPLE, on the object samples channel.
struct ObjectSample {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  ObjectState state;
  bool operator==(const ObjectSample&) const = default;
};

enum class RemoveReason : std::uint8_t {
  gone = 0,
  dead = 1,
  exploded = 2,
  hit = 3,
  picked_up = 4,
};

struct ObjectRemove {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  RemoveReason reason = RemoveReason::gone;
  Vec3 position{};
  bool operator==(const ObjectRemove&) const = default;
};

// Causes in DAMAGE. Other values are kept and passed on unchanged.
enum class DamageCause : std::uint8_t {
  unknown = 0,
  sword = 1,
  arrow = 2,
  fire_arrow = 3,
  ice_arrow = 4,
  light_arrow = 5,
  seed = 6,
  bomb = 7,
  nut = 8,
  boomerang = 9,
  hookshot = 10,
  hammer = 11,
  magic = 12,
  // The hitter's copy of an enemy whose life cannot be read died in its game (its own death
  // animation as it left): no life drop to send, so the kill itself goes (amount 1).
  killed = 13,
  // Row 177 (docs/objects.md, "Shots sent back"): the sender's Link sent the owner's shot (a made projectile,
  // an enemy's light ball, rock or nut) back on its copy, by the hit the game sends that shot back with; the
  // owner's game sends its real one back. Amount 0. Older modules take it as a hit of 0 on an unknown object.
  reflected = 14,
};

// DAMAGE: life lost on a copy, for the owner to take off. Amount 0 or more.
struct Damage {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;  // the epoch the hitter knew
  std::int32_t amount = 0;
  std::uint8_t cause = 0;  // DamageCause
  Vec3 position{};
  // Where the hit landed, from the hitter's game's own hit record (a boss copy only; boss-intro): Gohma's weak
  // point is a headshot check against her Eyelid_Down bone, so the owner's replay lands there, not at her feet.
  // Optional, after position on the wire (protocol 12).
  std::optional<Vec3> hit_at{};
  // Protocol 14: the hit as the hitter's game took it on its copy (its newest in this DAMAGE), so the owner's
  // game takes the same hit (bomb, arrow, fire, hammer ...) instead of a stand-in sword hit. Optional, after
  // hit_at (or after position when there is no hit_at) on the wire.
  std::optional<HitRecord> hit_record{};
  bool operator==(const Damage&) const = default;
};

// PLAYER_POSE: the sender's Link skeleton after its animation, for the
// puppet to copy bone by bone (docs/puppet.md, "Pose"). Only the bones that
// move are listed, in increasing bone order, each with the parts it carries:
// the local rotation (one u32, "smallest three": bits 31-30 the left-out largest
// part, then three 10-bit parts over +-1/sqrt2, each at most 1022; protocol 26), translation
// and scale (both scaled by kPoseUnit, so +-4). flags is the game's own bone
// flag byte, passed on unread. skeleton names the skeleton (bone count and a
// check of its layout); a puppet with another skeleton ignores the message.
// A piece in Link's hands (the slingshot, the bow) goes as a pose of its own
// skeleton, every bone, and is written onto the piece of that skeleton.
inline constexpr std::size_t kMaxPoseBones = 512;
inline constexpr float kPoseUnit = 8192.0f;
// A PoseBone rotation's three 10-bit parts are each at most this; 1023 is refused.
inline constexpr std::uint32_t kPoseRotationTop = 1022;
constexpr bool valid_pose_rotation(std::uint32_t r) {
  return ((r >> 20) & 0x3ffu) <= kPoseRotationTop && ((r >> 10) & 0x3ffu) <= kPoseRotationTop &&
         (r & 0x3ffu) <= kPoseRotationTop;
}

namespace pose_part {
inline constexpr std::uint8_t rotation = 1u << 0;
inline constexpr std::uint8_t translation = 1u << 1;
inline constexpr std::uint8_t scale = 1u << 2;
}  // namespace pose_part

struct PoseBone {
  std::uint16_t bone = 0;
  std::uint8_t flags = 0;
  std::optional<std::uint32_t> rotation;
  std::optional<std::array<std::int16_t, 3>> translation;
  std::optional<std::array<std::int16_t, 3>> scale;
  bool operator==(const PoseBone&) const = default;
};

struct PlayerPose {
  std::uint8_t player_number = kPlayerSelf;
  SampleTime time;
  std::uint32_t skeleton = 0;
  std::vector<PoseBone> bones;
  bool operator==(const PlayerPose&) const = default;
};

// TIME_OF_DAY (docs/time.md): a game's clock, in seconds since midnight.
// The host sends it about once a second; any player whose clock jumped (the
// Sun's Song, a night's sleep, an event) sends it with `jump`, and every game
// takes a jump at once. Relayed to everyone else.
inline constexpr std::uint32_t kSecondsPerDay = 86'400;
namespace time_of_day {
inline constexpr std::uint8_t jump = 1u << 0;
// clock-gate (protocol 25): the host's word only. The game's clock gate holds the host's clock (docs/time.md "Clock
// gate"): it stands for good, not for a time change or a room. Every guest holds its own clock to it.
inline constexpr std::uint8_t held = 1u << 1;
// Tests only (issue 385, the play-test bridge's settime; protocol 26): the sender opened its game's clock gate
// (docs/time.md "Clock gate") for a test set; a game that hears it opens its own, so its clock moves to the set time
// and runs.
inline constexpr std::uint8_t test_gate = 1u << 2;
inline constexpr std::uint8_t known = jump | held | test_gate;
}  // namespace time_of_day

// OCARINA_NOTE (issue 152): a note the sender's Link starts or stops on the
// Ocarina, relayed to everyone else, who play it on that player's puppet.
// `note` 0: the note held so far was let go; 1 to kOcarinaNotes: the game's
// own note table (OcarinaMgr + 0x40, the SLink assets Ocarina_LowB ...
// Ocarina_HighF in that order), plus one.
inline constexpr std::uint8_t kOcarinaNotes = 19;
struct OcarinaNote {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t note = 0;                     // 0 to kOcarinaNotes
  bool operator==(const OcarinaNote&) const = default;
};

// OCARINA_SOUND (141, design-ocarina-songs-heard): a long Ocarina sound the
// sender's own game started (a song played back, later the "song correct"
// jingle), caught in the emit wrap, never guessed. `id`: the module's fixed
// table (coop_ocarina_sound.h kOcarinaSounds), never a note: 32 to 43 the
// twelve song playbacks, 48 to 63 kept for the jingle. `what`: 1 start, 2
// stop (it left the sender's user), 3 stop all (id 0: the sender's session
// closed). `seq` goes up by one per message (wraps). An older game skips
// the type (unknown_type): nothing is heard there, nothing breaks.
inline constexpr std::uint8_t kOcarinaSoundFirst = 32;
inline constexpr std::uint8_t kOcarinaSoundLast = 63;
namespace ocarina_sound {
inline constexpr std::uint8_t start = 1;
inline constexpr std::uint8_t stop = 2;
inline constexpr std::uint8_t stop_all = 3;
}  // namespace ocarina_sound
struct OcarinaSound {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t id = 0;                       // kOcarinaSoundFirst..Last; 0 with stop_all
  std::uint8_t what = ocarina_sound::start;
  std::uint8_t seq = 0;
  bool operator==(const OcarinaSound&) const = default;
};

// OCARINA_BEND (142, design-ocarina-songs-heard phase 4): the pitch bend and
// vibrato of the note the sender's Link holds, read from the sender's own game
// (OcarinaMgr bytes +0x238 / +0x239, 128 = rest, which the game takes from the
// stick), never from the pad. `pitch` = byte 0x238 - 128 (the game's bend is
// pitch / 128, +/- 2 semitones); `vibrato` = max(0, byte 0x239 - 128), 0 to
// kOcarinaVibratoMost (its depth is vibrato / 128, +/- 12.5 cents). Sent only
// on change, at most 15 a second, and 0/0 at note end; every OCARINA_NOTE puts
// the receiver back at rest. An older game skips the type (unknown_type).
inline constexpr std::uint8_t kOcarinaVibratoMost = 127;
struct OcarinaBend {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::int8_t pitch = 0;
  std::uint8_t vibrato = 0;                  // 0 to kOcarinaVibratoMost
  bool operator==(const OcarinaBend&) const = default;
};

// FLAG_DIGEST (640, design-flag-heal-0142): the host's shared flags that only go up for the group (one-time
// pickups, up-only gates, items of the any and max rules), folded into kFlagDigestBuckets buckets: each the XOR of
// one 32-bit hash per such flag whose value is not 0 (coop/host/flag_digest.hpp). A guest folds its own game the
// same way and compares; it never sends anything from it but FLAG_DIGEST_ASK. `list_id` and `count`: the hash
// and number of the keys the digest covers, one-time pickups left out (the object walk shares them as seen);
// unequal ids are not compared. `held`: bit b = bucket b holds a key the host keeps lower on purpose now (a
// reset or cap hold, a load window's put-back): that bucket is not compared. Host only, every 15 s while settled;
// the server relays it to every other player with the host's number. An older game skips the type.
inline constexpr std::size_t kFlagDigestBuckets = 64;
struct FlagDigest {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t list_id = 0;
  std::uint16_t count = 0;
  std::uint64_t held = 0;
  std::array<std::uint32_t, kFlagDigestBuckets> buckets{};
  bool operator==(const FlagDigest&) const = default;
};

// FLAG_DIGEST_ASK (641, design-flag-heal-0142 phase 2): a guest asks the host for the flags of buckets that
// differed twice in a row (1 to 64 bucket numbers, each 0 to 63, none twice), for the digest of `list_id`. The
// server relays it to the host only, with the guest's number.
struct FlagDigestAsk {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t list_id = 0;
  std::vector<std::uint8_t> buckets;
  bool operator==(const FlagDigestAsk&) const = default;
};

// LINK_SOUND (500, issues 131 and 152): a sound the game itself started on the
// sender's own Link (its SLink user), by the asset's name ("Pl_Voice_Attack",
// "Ocarina_D"), relayed to everyone else, who start the same asset on that
// player's Link with the game's own call. The name is the game's: letters,
// digits and '_', 1 to kMaxLinkSoundChars.
inline constexpr std::size_t kMaxLinkSoundChars = 55;
// PLAYER_LOOK (430): the colours a player chose for the parts of its Link
// (docs/protocol.md, "Looks"; hookshot/src/coop_look.h numbers the parts),
// sent when it changes and again when a player joins; relayed to everyone
// else. Only the set parts are listed, each once, by number (0 to
// kMaxLookParts - 1: a part a build does not know is passed over by it).
inline constexpr std::size_t kMaxLookParts = 64;
struct LookPart {
  std::uint8_t part = 0;
  std::uint32_t colour = 0;   // 0xRRGGBB
  bool operator==(const LookPart&) const = default;
};
struct PlayerLook {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::vector<LookPart> parts;
  bool operator==(const PlayerLook&) const = default;
};

struct LinkSound {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string name;                          // the asset's name
  bool operator==(const LinkSound&) const = default;
};
// LINK_EFFECT (501, row 310): an effect the game itself started on the
// sender's own Link (its ELink user: the spin charge, the sword trail, Din's
// Fire, Nayru's Love), by its key, relayed to everyone else, who start the same
// key on that player's puppet with the game's own call. kLinkEffectEnd: the
// sender's game no longer plays it (a held loop let go): the others stop it.
// The key follows the LINK_SOUND name rule. `piece`: whose ELink user it is on,
// 0 the Link's own, 1 to kLinkEffectPieces a held piece's (its equipment slot + 1:
// the sword trail `Blur_Default` is the sword's own user's key, not the Link's),
// kLinkEffectNavi (row 316) the sender's own Navi's (her lock-on, attention and
// talk effects), played on that player's fairy. A build before it refuses piece
// kLinkEffectNavi as bad_value: it drops that one message, nothing else.
inline constexpr std::uint8_t kLinkEffectEnd = 0x01;
inline constexpr std::uint8_t kLinkEffectFlags = kLinkEffectEnd;  // every flag this build knows
inline constexpr std::uint8_t kLinkEffectPieces = 8;              // the EquipmentUser's held slots
inline constexpr std::uint8_t kLinkEffectNavi = kLinkEffectPieces + 1;  // her own Navi's ELink user
struct LinkEffect {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;                    // kLinkEffectEnd
  std::string name;                          // the effect's key
  std::uint8_t piece = 0;                    // 0 the Link; 1 to kLinkEffectPieces a held slot + 1; kLinkEffectNavi
  bool operator==(const LinkEffect&) const = default;
};
inline bool valid_link_sound_name(std::string_view name) {
  if (name.empty() || name.size() > kMaxLinkSoundChars) return false;
  for (const char ch : name) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
    if (!ok) return false;
  }
  return true;
}

struct TimeOfDay {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t seconds = 0;                 // 0 to kSecondsPerDay - 1
  std::uint8_t flags = 0;                    // time_of_day bits
  bool operator==(const TimeOfDay&) const = default;
};

// OBJECT_GROUP (client only, not relayed): which objects belong together, so
// the server keeps them with one owner (docs/objects.md "Groups"). Each entry
// names a member and its root: a boss part and the boss, a summoned enemy and
// its summoner. An entry whose root is the member itself takes the member
// out of any group; it is also how a lone object is marked a boss.
namespace object_group {
inline constexpr std::uint8_t boss = 1u << 0;  // the member is a boss: 60 s fight lock
// A boss part with a player of its own (design-boss-sync-adult1 SH5): the server's part_owner spreads such parts of
// one root over the fit players instead of making them follow the root's owner. Protocol 21: a protocol 20 reader
// refuses the bit and drops the whole OBJECT_GROUP, so the two never meet (HELLO refuses the mix).
inline constexpr std::uint8_t own_owner = 1u << 1;
}  // namespace object_group

struct ObjectGroupEntry {
  ObjectId member;
  ObjectId root;
  std::uint8_t flags = 0;  // object_group bits
  bool operator==(const ObjectGroupEntry&) const = default;
};

// FISH_LURE (client only, not relayed; issue 151, docs/objects.md "Fish and
// lures"): every fish the sender has loaded and how near the sender's own cast
// lure is to it. It replaces the sender's previous list. The server gives each
// fish to the game whose lure is nearest (a hooked fish stays with its owner),
// and a fish is never moved by the distance rule or held by a fight lock.
namespace fish_lure {
inline constexpr std::uint8_t hooked = 1u << 0;  // the sender owns it and it is on its lure
inline constexpr std::uint8_t drawn = 1u << 1;   // it swims at the sender's lure
}  // namespace fish_lure

// distance_cm when no lure of the sender's is in reach.
inline constexpr std::uint16_t kFishLureNone = 0xffff;
// Most fish in one FISH_LURE. 0 to this many, no fish twice.
inline constexpr std::size_t kMaxFishLures = 256;

struct FishLureEntry {
  ObjectId id;
  std::uint16_t distance_cm = kFishLureNone;  // fish to our nearest lure
  std::uint8_t flags = 0;                     // fish_lure bits
  bool operator==(const FishLureEntry&) const = default;
};

struct FishLure {
  std::uint8_t player_number = kPlayerSelf;
  std::vector<FishLureEntry> fish;
  bool operator==(const FishLure&) const = default;
};

// Most entries in one OBJECT_GROUP. 1 to this many, no member twice.
inline constexpr std::size_t kMaxGroupEntries = 256;

struct ObjectGroup {
  std::uint8_t player_number = kPlayerSelf;
  std::vector<ObjectGroupEntry> entries;
  bool operator==(const ObjectGroup&) const = default;
};

// GRASS_CUT (docs/world.md, "Field grass"): one cut of the field grass the
// game's foliage module draws (no actor), as the game queued it: a sphere at
// position with radius, and for a sword, three points of the swing (NaN when
// the cut is a sphere only). flags is the game's byte, passed on unread.
// Every game in the same scene makes the same cut. Relayed to everyone else.
inline constexpr float kMaxGrassCutRadius = 100.0f;
// Cuts the server keeps for one scene, for a player who enters it later.
inline constexpr std::size_t kMaxGrassCuts = 512;

struct GrassCut {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string scene;                         // the sender's scene, not empty
  Vec3 position{};
  float radius = 0.0f;                       // above 0, at most kMaxGrassCutRadius
  std::uint8_t flags = 0;
  std::array<Vec3, 3> sweep{};               // each value finite or NaN
  bool operator==(const GrassCut& o) const;  // NaN equals NaN here
};

// WORLD_BREAK (docs/world.md, "Broken for everyone"): the placed breakable
// with this placement hash was broken in the sender's scene (a pot, a crate,
// a rock, a grass tuft, a cracked wall). The server keeps each scene's
// breaks while anyone is in it and sends them to a player who enters, so a
// pot broken before a player came is gone for that player too. With
// `restored` the game put the object back (a pot that respawns): the break
// is forgotten. `kept` a break that lasts (a small-key door's lock, which the
// opener's game saves): the server keeps it for the session, also while
// nobody is in the scene, and passes on a second player's break of it too
// (both opened it: one key is given back, docs/dungeon.md "Locked doors").
namespace world_break {
inline constexpr std::uint8_t restored = 1u << 0;
inline constexpr std::uint8_t kept = 1u << 1;
}  // namespace world_break
inline constexpr std::size_t kMaxWorldKept = 256;        // kept breaks per scene
inline constexpr std::size_t kMaxWorldKeptTotal = 2048;  // and in all (the game has 98 locks)
inline constexpr std::size_t kMaxWorldBreaks = 1024;  // kept per scene

struct WorldBreak {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string scene;                         // the sender's scene, not empty
  std::uint64_t hash = 0;                    // placement hash, not 0 and not ~0
  Vec3 position{};                           // where it was (finite)
  std::uint8_t flags = 0;                    // world_break bits
  bool operator==(const WorldBreak&) const = default;
};

// WORLD_MOVE: where the sender's game has a placed object it is moving (a
// push block, a pot or rock in Link's hands or in flight), about 20 a
// second while it moves. Unreliable, relayed to the sender's scene, not kept.
namespace world_move {
inline constexpr std::uint8_t carried = 1u << 0;  // in the mover's hands
}  // namespace world_move

struct WorldMove {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  std::uint64_t time_us = 0;  // server time of the reading
  Vec3 position{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};  // unit
  std::uint8_t flags = 0;                  // world_move bits
  bool operator==(const WorldMove&) const = default;
};

// WORLD_PLACE: the object has come to rest here after a move. Reliable; the
// server keeps the latest one of each object per scene (while anyone is in
// the scene) for a player who enters later.
inline constexpr std::size_t kMaxWorldPlaces = 256;  // kept per scene

struct WorldPlace {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  Vec3 position{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
  bool operator==(const WorldPlace&) const = default;
};


// WORLD_HIT (docs/world.md, "Signs"): the sender's sword swing passed the
// placed object with this hash (a sign: its life never drops, the cut is
// made by the game's destruction of the pieces the sword met). Each other
// game gives its own copy the same hit, at the same place, through the
// game's own damage call. The server keeps the last kMaxWorldHitsPerObject
// of each object per scene for a player who enters later.
inline constexpr std::size_t kMaxWorldHitsPerObject = 4;
inline constexpr std::size_t kMaxWorldHitObjects = 128;  // per scene

struct WorldHit {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  Vec3 at{};    // where the sword was (finite)
  Vec3 from{};  // where the player who swung stood (finite)
  bool operator==(const WorldHit&) const = default;
};

// SIGN_CUT (docs/world.md, "Signs: the cut words"): the words of a sign's
// components that the sender's own sword cut changed (the sign probe saw
// them), with their new values. A replayed hit gives the others' sign the
// hit reaction but not the cut, which the blade's contact makes: so the
// cut itself is written. A key is (2 + component table entry) << 32 | byte
// offset in that component (as SignProbe::Where), an entry below
// kSignCutEntries and an offset below kSignCutBytes, a multiple of 8. The
// server keeps the latest of each sign per scene for a player who enters
// later.
inline constexpr std::size_t kMaxSignCutWords = 48;
inline constexpr std::uint64_t kSignCutEntries = 0x60;  // table +0..+0x300
inline constexpr std::uint64_t kSignCutBytes = 0x200;   // of each component

struct SignWord {
  std::uint64_t key = 0;
  std::uint64_t value = 0;
  bool operator==(const SignWord&) const = default;
};

struct SignCut {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  std::vector<SignWord> words;  // 1 to kMaxSignCutWords, keys as above
  bool operator==(const SignCut&) const = default;
};

// Shared drops (docs/objects.md, "Drops"): the rupees, hearts and ammo an
// enemy, a pot, grass or a rock leaves. Every game announces the drops its
// own game rolls with DROP_SPAWN; where two games rolled for the same thing
// (near in place and time) the one from the owner of what dropped it stays,
// then the one from the lower player number. Relayed to everyone else.
namespace drop_spawn {
inline constexpr std::uint8_t owned = 1u << 0;  // the sender owns what dropped it
inline constexpr std::uint8_t again = 1u << 1;  // told again for a player who came later
}  // namespace drop_spawn

struct DropSpawn {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  ObjectId id;             // kind made: the game that rolled it and its counter
  std::string scene;       // 1 to 64 characters
  std::string actor;       // the game's actor name, 1 to 64 characters
  Vec3 position{};
  std::uint64_t time_us = 0;  // server time when its maker first saw it
  std::uint8_t flags = 0;     // drop_spawn bits
  bool operator==(const DropSpawn&) const = default;
};

// DROP_TAKE: a drop is gone from the sender's game; every game removes it.
// The id is a made drop's, or (protocol 10) a placed one's: kind placed and
// the placement hash, for the loot a bush or grass tuft has in every game.
enum class DropTakeReason : std::uint8_t {
  picked_up = 0,  // the sender's Link collected it
  gone = 1,       // it blinked out
};

struct DropTake {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  DropTakeReason reason = DropTakeReason::picked_up;
  bool operator==(const DropTake&) const = default;
};

// DROP_ASK: the sender just came into this scene; every game there tells
// the drops it still has again (DROP_SPAWN with `again`).
struct DropAsk {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;  // 1 to 64 characters
  bool operator==(const DropAsk&) const = default;
};

// BOSS_ROOM (docs/dungeons-boss.md): where the sender stands with a dungeon's
// boss. `in_room` is sent on entering and every 2 s while there, so a game
// in the same dungeon (one that joined or respawned too) moves its player in;
// the intro's start and end let the others leave the intro together; `left`
// and `defeated` end the pull. Relayed to everyone else. `defeated` is no
// proof of a death (also sent on a guess): G2 takes BOSS_SCENE's outro.
enum class BossState : std::uint8_t {
  in_room = 1,
  intro_start = 2,
  intro_end = 3,
  left = 4,
  defeated = 5,
};
inline constexpr std::uint8_t kMaxBossRoom = 15;  // the room index in coop_boss.h's table

struct BossRoom {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;  // the dungeon, 1 to 64 characters
  std::uint8_t room = 0;  // 0 to kMaxBossRoom
  BossState state = BossState::in_room;
  bool operator==(const BossRoom&) const = default;
};

// PvP (protocol 10; docs/protocol.md, "PvP"). Off unless the host turns it
// on; the server's value (set by the host) is the whole session's.

// Most life one PvP hit may take, and most life a PVP_HURT may report:
// quarter hearts (20 hearts).
inline constexpr std::int32_t kMaxPvpLife = 80;

// PVP_MODE: whether players hurt each other in this session. From the server
// to each player when it joins and to everyone on a change: `set_by` is 0
// when the server's start decided it (coop_server --pvp), else the player
// (the host) who changed it. From a player: the host asks for a change
// (`set_by` 0; the server ignores it from anyone but the host).
struct PvpMode {
  std::uint8_t set_by = 0;  // 0 the server, 1 to 4 a player
  bool on = false;
  bool operator==(const PvpMode&) const = default;
};

// PARTY_WAIT_MODE (protocol 19; docs/party-wait.md): whether a player is told to wait for the party before a boss
// door, a locked combat room or a big chest. Off unless the host turns it on. The same rules as PVP_MODE: from the
// server to each player when it joins (only while on) and to everyone on a change, `set_by` 0 when the server's start
// decided it, else the host who changed it; from a player, the host asks for a change (others are ignored).
struct PartyWaitMode {
  std::uint8_t set_by = 0;  // 0 the server, else a player
  bool on = false;
  bool operator==(const PartyWaitMode&) const = default;
};

// DIFFICULTY (protocol 11): how hard the enemies are in this session
// (difficulty.hpp). From the server to each player when it joins and to
// everyone whenever the values in force change: `values` are in force, and
// `set_by` is 0 while nobody has chosen, else the host who chose. From a
// player: the host's choice (`set_by` 0; `custom` holds the sliders, read
// only with the custom level; `values` are not read); the server ignores it
// from anyone but the host and answers with what is in force.
struct Difficulty {
  std::uint8_t set_by = 0;  // 0 nobody, else a player
  bool auto_scale = true;   // the level is multiplied by the player-count factor
  DifficultyPreset preset = DifficultyPreset::normal;  // the level
  DifficultyValues values;  // in force, each within its ends
  DifficultyValues custom{};  // the host's Custom level, chosen or not
  bool operator==(const Difficulty&) const = default;
};

// BOSS_DIFFICULTY (protocol 22): a boss fight's values, fixed from the players
// in the boss room when the boss took its first hit. From the server to a
// player in that room: `players` counted (1 to 16) and the boss values to use
// instead of DIFFICULTY's; `players` 0: DIFFICULTY's again. From a player
// (all else at its default): a boss took a hit in its game.
struct BossDifficulty {
  std::uint8_t players = 0;
  std::uint16_t boss_hp_pct = 100;
  std::uint16_t boss_damage_pct = 100;
  bool operator==(const BossDifficulty&) const = default;
};

// PVP_HIT: the sender's attack reached another player's Link on the sender's
// screen. The server passes it to the victim only, and only while PvP is on;
// the victim's game decides whether it hurts (PVP_HURT).
struct PvpHit {
  std::uint8_t player_number = kPlayerSelf;  // the attacker
  std::uint8_t victim = 0;                   // 1 to 4, not the attacker
  std::uint8_t cause = 0;                    // DamageCause; others kept
  std::int32_t amount = 0;                   // quarter hearts, 1 to kMaxPvpLife
  Vec3 at{};    // where the blow landed
  Vec3 from{};  // where the attacker stood
  bool operator==(const PvpHit&) const = default;
};

// PVP_HURT flags.
namespace pvp_hurt {
inline constexpr std::uint8_t died = 1;     // the hit took the last of the life
inline constexpr std::uint8_t guarded = 2;  // not taken (amount 0): a cutscene, a menu, ...
inline constexpr std::uint8_t known = died | guarded;
}  // namespace pvp_hurt

// PVP_HURT: what a PVP_HIT did in the victim's game (the victim decides).
// Relayed to everyone else, so the attacker's screen shows it.
struct PvpHurt {
  std::uint8_t player_number = kPlayerSelf;  // the victim
  std::uint8_t attacker = 0;                 // 1 to 4, not the victim
  std::int32_t amount = 0;                   // taken: 0 to kMaxPvpLife
  std::int32_t life = 0;                     // left after it: 0 to kMaxPvpLife
  std::uint8_t flags = 0;                    // pvp_hurt; other bits refused
  bool operator==(const PvpHurt&) const = default;
};

// DUNGEON_EVENT (protocol 10, deku-dungeon-2, issues 176 and 196): a room
// gimmick's event (a switch's cutscene, as InsideTheDekuTree_Gimmick_RoomD_PlatformUp)
// started in the sender's game. The others in that scene start the same
// event at once, so its result (platforms up, a ladder down) runs at the same
// time in every game, not only after the sender's cutscene ended and its
// played flag came (docs/dungeon.md, "Live events"). Relayed to the scene,
// never kept.
inline constexpr std::size_t kMaxEventNameChars = 96;

// PLATFORM_CLOCK (protocol 10, branch platforms-b, issues 196 and 194): the
// clock word of each moving platform's driver the sender owns, read at
// `server_time_us` (server time). The others put value + rate x (their
// server time now - server_time_us) into their own word, looped by `cycle`
// when it is over 0 (docs/objects.md, "Moving platforms"). On channel 4 like
// WORLD_MOVE, unreliable: the next one comes a second later. Relayed to the
// sender's scene, never kept.
inline constexpr std::size_t kMaxPlatformTicks = 16;
inline constexpr std::uint64_t kPlatformAsFrameRegion = 0xffff;  // key region: the AS slot 0 frame
// #196: key regions of a mover's GroundControl node (lichii/hook/coop_platforms.h, GroundNode): the wave
// controller's and the rotate controller's, offset kPlatformNodeFrom .. kPlatformNodeTo in the node.
inline constexpr std::uint64_t kPlatformWaveNodeRegion = 0xfffe;
inline constexpr std::uint64_t kPlatformRotateNodeRegion = 0xfffd;
inline constexpr std::uint64_t kPlatformNodeFrom = 0xc0;
inline constexpr std::uint64_t kPlatformNodeTo = 0x140;
inline constexpr std::uint64_t kPlatformActorBytes = 0x600;
inline constexpr std::uint64_t kPlatformComponentBytes = 0x200;
inline constexpr std::uint64_t kPlatformComponents = 0x300 / 8;  // table entries
inline constexpr float kMaxPlatformRate = 10000.0f;
inline constexpr float kMaxPlatformValue = 1.0e7f;

struct PlatformTick {
  std::uint64_t hash = 0;  // the driver's placement hash
  // Where the word is: region << 32 | byte offset (a multiple of 4).
  // Region 0 the actor (offset under 0x600), 2 + n the component in table
  // entry n (under 0x200), kPlatformAsFrameRegion the AS slot 0 frame (offset 0), kPlatformWaveNodeRegion /
  // kPlatformRotateNodeRegion a word of the mover's GroundControl node (kPlatformNodeFrom .. kPlatformNodeTo).
  std::uint64_t key = 0;
  float value = 0.0f;
  float rate = 0.0f;   // per second, not 0
  float cycle = 0.0f;  // where it loops back; 0 when not seen
  bool operator==(const PlatformTick&) const = default;
};

struct PlatformClock {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t server_time_us = 0;
  std::vector<PlatformTick> ticks;  // 1 to kMaxPlatformTicks, no hash twice
  bool operator==(const PlatformClock&) const = default;
};

// PLATFORM_COUNTER (protocol 10, branch platforms-b2): the looping pause
// counters (AI ExecuteGenericCounter nodes) of the platforms near the
// sender, each with the time since its last pause began, read at
// `server_time_us`. A game that has seen fewer starts of the same key
// shifts its own pause once to be in phase (docs/objects.md, "Moving
// platforms: the pause counters"). Channel 4, unreliable, every 3 s;
// relayed to the sender's scene, never kept.
inline constexpr std::size_t kMaxPlatformCounters = 32;
inline constexpr std::uint32_t kMinCounterPeriodUs = 100'000;

struct CounterTick {
  std::uint64_t key = 0;        // hash of the actor's placement, the pause's length and its place in the graph
  std::uint32_t period_us = 0;  // between two starts; at least kMinCounterPeriodUs
  std::uint32_t since_us = 0;   // since the last start
  std::uint32_t starts = 0;     // starts the sender has seen, at least 1
  bool operator==(const CounterTick&) const = default;
};

struct PlatformCounter {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t server_time_us = 0;
  std::vector<CounterTick> ticks;  // 1 to kMaxPlatformCounters, no key twice
  bool operator==(const PlatformCounter&) const = default;
};

struct DungeonEvent {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::string name;  // the event's name, 1 to kMaxEventNameChars, no "HavePlayedEvent."
  bool operator==(const DungeonEvent&) const = default;
};

// DOOR_PLAY (design-door-open-seen-0142): a door the sender's Link opens or shuts now, by its placement hash and the
// AS command its door plays (the command name's hash, lichii/hook/coop_door_seen.h CommandHash). The other games in
// the sender's scene play that command on their own door of that placement, only over its rest. Relayed to the
// sender's scene by the server, never kept. No scene field: the server relays to the scene it has for the sender.
struct DoorPlay {
  std::uint8_t player_number = kPlayerSelf;
  std::uint64_t placement = 0;  // not 0 and not ~0 (a placed door)
  std::uint32_t command = 0;    // not 0
  bool operator==(const DoorPlay&) const = default;
};

// PICKUP_SHARE (595, design-shared-pickups-0143): the sender's Link really picked up a drop (a rupee, heart, magic jar
// or ammo) with the host rule "Item pickups: Shared" in force; every other game adds the drop's nominal amount to its
// own count of that kind, up to its own cap. Relayed to every other player by the server, never kept (a late joiner
// is owed nothing). Repeats are told apart by (sender, epoch, seq): the epoch is random per connection of the sender.
inline constexpr std::uint8_t kPickupShareKinds = 9;        // rupee, life, magic, arrow, seed, stick, nut, bomb, bombchu
inline constexpr std::uint16_t kMaxPickupShareAmount = 1000;  // the most one message gives (a wallet's worth)
struct PickupShare {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed (the taker)
  std::uint32_t epoch = 0;                    // the sender's connection; not 0
  std::uint32_t seq = 0;                      // + 1 per message of that connection
  std::uint8_t kind = 0;                      // below kPickupShareKinds (CoopPickupShare::Kind)
  std::uint16_t amount = 1;                   // 1 to kMaxPickupShareAmount
  bool operator==(const PickupShare&) const = default;
};

// STORY_END (365, design-story-skip-together-0142, no protocol bump): a shared
// story cutscene the sender's game started (and sent as DUNGEON_EVENT) is over
// in the sender's game, played out or skipped. A game that joined that
// cutscene from the sender and still runs it skips the rest of its own with
// the game's own skip (docs/scenes.md, "Skip together"). `name` is
// flag_hash of the name the start was sent by. Relayed to the others in the
// sender's scene, never kept. An older game or server skips the type.
namespace story_end {
inline constexpr std::uint8_t skipped = 1;  // the sender's game skipped it (not yet set: phase 1 sends 0)
}  // namespace story_end
struct StoryEnd {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t name = 0;                    // flag_hash of the story name or setting; not 0
  std::uint8_t bits = 0;                     // story_end::skipped; other bits refused
  bool operator==(const StoryEnd&) const = default;
};

// SWITCH_STATE (room-objects; docs/protocol.md, "Switch states"): one of the sender's room switches (a timed step, eye
// or hit switch whose output a room object reads) turned an output plug on or off by its own player's press. A game in
// the same scene holds the same plug on its own switch while the sender's is on, so its own timers, gates and movers
// run (lichii/hook/coop_switch_share.h). Reliable, relayed to the sender's scene, never kept; sent again every 2 s
// while on, so a player who comes in late gets it.
inline constexpr std::size_t kMaxSwitchNameChars = 64;

struct SwitchState {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::string name;        // the switch's actor name, 1 to kMaxSwitchNameChars
  Vec3 place{};            // its placement (the romfs's), finite
  std::uint32_t plug = 0;  // Murmur3 of the output plug's name (OnState, OffState, FirstOn, ...), not 0
  bool on = false;
  bool operator==(const SwitchState&) const = default;
};

// Down but not out (protocol 11; docs/protocol.md, "Down but not out"): a
// player whose hearts run out is downed, not dead, and a teammate can revive
// them. On unless the host turns it off.

// The host's rules, as DBNO_MODE carries them. The limits are the codec's.
inline constexpr std::uint8_t kDbnoMinBleedS = 10;       // bleed-out time, seconds
inline constexpr std::uint8_t kDbnoMaxBleedS = 240;
inline constexpr std::uint8_t kDbnoMinReviveTenths = 5;  // how long a revive is held, tenths of a second
inline constexpr std::uint8_t kDbnoMaxReviveTenths = 100;
inline constexpr std::uint8_t kDbnoMinReviveLife = 1;    // life a revived player gets, quarter hearts
inline constexpr std::uint8_t kDbnoMaxReviveLife = 80;
// Protocol 26 (design-dbno-boss-revive-grow-0142): in a boss fight each earlier down of the same player makes the
// revive hold this many percent longer (0 off; the server starts with kDbnoBossGrowDefault).
inline constexpr std::uint8_t kDbnoMaxBossGrow = 100;
inline constexpr std::uint8_t kDbnoBossGrowDefault = 25;

// DBNO_MODE: the session's rules. From the server to each player when it
// joins and to everyone on a change: `set_by` is 0 when the server's start
// decided them, else the player (the host) who changed them. From a player:
// the host asks for a change (`set_by` 0; the server takes it from nobody
// but the host).
struct DbnoMode {
  std::uint8_t set_by = 0;         // 0 the server, 1 to kMaxPlayers a player
  bool on = true;
  std::uint8_t bleed_s = 45;       // kDbnoMinBleedS to kDbnoMaxBleedS
  std::uint8_t revive_tenths = 50; // kDbnoMinReviveTenths to kDbnoMaxReviveTenths
  std::uint8_t revive_life = 12;   // kDbnoMinReviveLife to kDbnoMaxReviveLife
  std::uint8_t boss_grow = kDbnoBossGrowDefault;  // 0 to kDbnoMaxBossGrow (protocol 26)
  bool operator==(const DbnoMode&) const = default;
};

// DBNO_STATE states.
enum class DbnoState : std::uint8_t {
  up = 0,
  downed = 1,  // crawling, bleeding out, can be revived
  out = 2,     // nobody was left standing: the game's own death (Game Over) runs
  // Not revived in time: watches a player still up until no enemy is near
  // the players still up, then comes back beside the one watched.
  spectating = 3,
};

// Most bleed-out time a DBNO_STATE may carry, tenths of a second.
inline constexpr std::uint16_t kDbnoMaxLeftTenths = 10 * kDbnoMaxBleedS;

// DBNO_STATE: the sender's own state, as its game decided it. Relayed to
// everyone else; the server keeps the state for its own rules (a downed
// player's enemies go to a player still up) and nothing else.
struct DbnoStatus {
  std::uint8_t player_number = kPlayerSelf;
  DbnoState state = DbnoState::up;
  std::uint16_t left_tenths = 0;  // downed: bleed-out time left; else 0
  std::uint8_t reviver = 0;       // downed: who is reviving (1 to kMaxPlayers, not the player); 0 nobody
  std::uint8_t progress = 0;      // downed with a reviver: 0 to 255 of the revive; else 0
  // Protocol 26: downed: the revive hold the sender's game counts, tenths of a second (kDbnoMinReviveTenths to
  // kDbnoMaxReviveTenths; longer than DBNO_MODE's in a boss fight); else 0. The reviver's ring runs at this pace.
  std::uint8_t hold_tenths = 0;
  bool operator==(const DbnoStatus&) const = default;
};

// DBNO_REVIVE: the sender holds (or let go of) the revive button beside a
// downed player on the sender's screen. The server passes it to that player
// only, and only while the mode is on; the downed player's game decides.
struct DbnoRevive {
  std::uint8_t player_number = kPlayerSelf;  // the reviver
  std::uint8_t target = 0;                   // 1 to kMaxPlayers, not the reviver
  bool holding = false;
  bool operator==(const DbnoRevive&) const = default;
};

// DBNO_THREAT: whether an enemy is near the sender's Link, as the sender's
// own game sees its enemies. Sent by a player who is up, when it changes and
// again every few seconds; relayed to everyone else. A spectating player
// comes back when every player still up says "none near" (or the one it
// watches does, when the others are elsewhere).
struct DbnoThreat {
  std::uint8_t player_number = kPlayerSelf;
  bool enemy_near = false;
  bool operator==(const DbnoThreat&) const = default;
};

// BOSS_SCENE (boss-cutscenes, docs/dungeons-boss.md "Boss cutscenes"): the
// sender's game started or ended a boss's intro or death cutscene. Relayed to
// everyone else; each game decides whether it is in the boss's area (the
// boss room and its antechamber) and plays it too, or only says so in chat.
enum class BossSceneKind : std::uint8_t {
  intro_start = 1,  // the sender's game took the boss's intro event (it is its starter)
  intro_end = 2,    // the starter's intro ended (played out or skipped): every intro ends
  outro_start = 3,  // the sender's game took the boss's death event
  outro_end = 4,
};
inline constexpr std::uint8_t kMaxSceneBoss = 15;  // CoopBossScenes::Bosses() index

struct BossScene {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;      // the sender's scene, 1 to 64 characters
  std::uint8_t boss = 0;  // 0 to kMaxSceneBoss
  BossSceneKind kind = BossSceneKind::intro_start;
  Vec3 position{};        // the sender's Link when it sent (finite)
  bool operator==(const BossScene&) const = default;
};

// BOSS_HEART: one shared heart container per boss. A client sends a claim
// (given false) when its own game's maximum life rose in a beaten boss's
// area; `max_life` is that new maximum. The server takes the first claim of
// each boss as the winner and sends given true, player_number the winner,
// to everyone (the sender too); a later claim of that boss is answered to
// its sender alone with the same winner and value. Every game raises its
// maximum to max_life (never lowers it), so the container gives one +1 to all.
inline constexpr std::int32_t kMaxBossHeartLife = 80;  // 20 hearts of 4 quarters

struct BossHeart {
  std::uint8_t player_number = kPlayerSelf;  // claim: the claimer; given: the winner
  std::uint8_t boss = 0;                     // 0 to kMaxSceneBoss
  bool given = false;                        // false: a claim (client); true: the server's answer
  std::int32_t max_life = 0;                 // 1 to kMaxBossHeartLife
  bool operator==(const BossHeart&) const = default;
};

// BOSS_ALIVE (row 159): the host's save load said which bosses it holds alive. The host sends it once after
// its FLAG_RESET, on the same channel (so it comes after it), when its game reads the bosses' quests again. Bit
// N of `known` is boss index N (CoopBossBeaten::Sets(): 0 to 7 the dungeon bosses, 8 Ganondorf, 9 Ganon) whose
// quest the host read; bit N of `alive` (a subset of `known`): that quest is before the boss's death in the
// host's save. A guest rewinds a boss whose quest the host does not set for it (each game's own) and that its
// own game holds just beaten. The server takes it from the host only. Older games drop the unknown type.
inline constexpr std::uint16_t kBossAliveMask = 0x03ff;  // ten bosses

struct BossAlive {
  std::uint8_t player_number = kPlayerSelf;  // the host
  std::uint16_t known = 0;                   // within kBossAliveMask
  std::uint16_t alive = 0;                   // within known
  bool operator==(const BossAlive&) const = default;
};

// EMOTE (protocol 17, branch ai-emotes, 615): one emote or ping of the sender's Link (/wave, /yes, /no, /look, /here), by its
// number in the emote table (lichii/hook/coop_emote.h). A one-shot event, never kept: the others' games play the
// emote's animation on the sender's puppet for a moment and start its sound there. The id is any 1 to
// kMaxEmoteId; a game that does not know the id ignores it, so the table can grow with no version bump.
inline constexpr std::uint8_t kMaxEmoteId = 32;

struct Emote {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t id = 0;                       // 1 to kMaxEmoteId
  bool operator==(const Emote&) const = default;
};

// VOICE_FRAME (protocol 11, branch proximity-voip): 20 ms of the sender's
// microphone as one Opus packet (48 kHz mono), or an empty packet with
// voice::end that closes a talk spurt (the gate closed). Channel 5,
// unreliable. The server writes the sender's number and relays it to the
// players in the sender's scene whose Link is within the voice range of the
// sender's (docs/protocol.md, "Voice"); never kept.
// A ceiling, not the size: at 24 kbit/s a frame is about 60 bytes.
inline constexpr std::size_t kMaxVoiceBytes = 400;
namespace voice {
inline constexpr std::uint8_t end = 1u << 0;  // the talk spurt ends here; no audio
}  // namespace voice

struct VoiceFrame {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, the sender relayed
  std::uint16_t sequence = 0;                // +1 per 20 ms frame, wraps
  std::uint8_t flags = 0;                    // voice::end
  std::vector<std::uint8_t> opus;            // 1 to kMaxVoiceBytes; empty with voice::end
  bool operator==(const VoiceFrame&) const = default;
};

// Mods (protocol 11; docs/protocol.md "Mods", docs/mods.md). Every game
// tells the others which mods it runs, so a player with other mods than the
// host's is warned; the host's "shared" mod settings (a randomizer's seed)
// are everyone's.
// MOD_LIST: the mods a game runs that every player needs alike (mod.json
// "coop" not "own"), in its load order. Sent on each connection, its hashes
// zero until the game has hashed its mods, then again with them; the server writes the sender's number, keeps the
// last one of each player and gives a joiner everyone else's.
struct ModList {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the sender, 1 to 16 relayed
  std::vector<ModEntry> mods;                // 0 to kMaxModEntries, ids unique
  bool operator==(const ModList&) const = default;
};


// MOD_SETTINGS: the host's values of its mods' "shared" settings, all of them
// each time. Taken from the host only (anyone else's is dropped); the server
// keeps the last one, relays it to the others and gives it to each joiner.
// A new host's own values count from its first MOD_SETTINGS on.
struct ModSettings {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, its number relayed
  std::vector<ModSetting> settings;          // 0 to kMaxModSettingEntries
  bool operator==(const ModSettings&) const = default;
};

// MOD_DATA (protocol 18, issue 250; docs/protocol.md "Mods"): one small value a mod gives for its own player, by key.
// The server writes the sender's number, keeps the latest value per player, mod and key, relays it to the others,
// gives a joiner every value it keeps and forgets a player's values when the player leaves. It never reads the bytes.
// An empty value clears the key. A game hands a value only to the mod of the same id (co-op's own keys: mod id "coop").
inline constexpr std::size_t kMaxModDataBytes = 64;
inline constexpr std::size_t kMaxModDataKeysPerMod = 8;   // per player and mod; the server refuses a 9th key
inline constexpr std::size_t kMaxModDataMods = 16;        // per player; the server refuses a 17th mod id
inline constexpr unsigned kModDataSendsPerSecond = 4;     // the server's limit per player (a burst of 4, then 4 a second)
inline constexpr unsigned kModDataSendGapMs = 250;        // a game sends a changed key at most this often
struct ModData {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the sender, 1 to 16 relayed
  std::string mod_id;                        // as ModEntry::id
  std::string key;                           // as ModSetting::key: 1 to kMaxModSettingKeyChars, [a-z0-9_]
  std::vector<std::uint8_t> value;           // 0 to kMaxModDataBytes; empty clears the key
  bool operator==(const ModData&) const = default;
};

// The Lobby (protocol 11, docs/protocol.md "Lobby"): the host's moderation,
// all of it carried out by the server, which takes a LOBBY_ACTION from the
// host only. A player's own (local) mutes never reach the wire.
enum class LobbyActionKind : std::uint8_t {
  kick = 1,          // out now; may join again
  ban = 2,           // out, and the name and address refused until the session ends
  mute_voice = 3,    // the server stops relaying the player's VOICE_FRAME
  unmute_voice = 4,
  mute_chat = 5,     // the server drops the player's CHAT
  unmute_chat = 6,
};
inline constexpr std::uint8_t kMaxLobbyAction = 6;

// LOBBY_ACTION, the host to the server: do `action` to player `target`.
struct LobbyAction {
  LobbyActionKind action = LobbyActionKind::kick;
  std::uint8_t target = 1;  // 1 to kMaxPlayers
  bool operator==(const LobbyAction&) const = default;
};

// LOBBY_MUTES bits.
namespace lobby_mute {
inline constexpr std::uint8_t voice = 1u << 0;
inline constexpr std::uint8_t chat = 1u << 1;
}  // namespace lobby_mute

// LOBBY_MUTES, the server to everyone: what the host has muted of a player
// now (the Lobby shows it). Sent to all on each change and, for each muted
// player, to a joiner after WELCOME. Unknown bits are kept.
struct LobbyMutes {
  std::uint8_t player = 1;  // 1 to kMaxPlayers
  std::uint8_t flags = 0;   // lobby_mute bits
  bool operator==(const LobbyMutes&) const = default;
};

// What came of a LOBBY_ACTION. Raw value kept on decode.
enum class LobbyResultCode : std::uint8_t {
  done = 0,
  not_host = 1,    // only the host may do it
  no_player = 2,   // nobody has that number
  is_host = 3,     // the host cannot do it to itself
  unchanged = 4,   // it was so already (muted twice)
};

// LOBBY_RESULT, the server to the player who sent a LOBBY_ACTION.
struct LobbyResult {
  LobbyActionKind action = LobbyActionKind::kick;
  std::uint8_t target = 1;
  LobbyResultCode result = LobbyResultCode::done;
  bool operator==(const LobbyResult&) const = default;
};

// Host approval (protocol 13, docs/protocol.md "Host approval"): with the
// host's setting on, the server holds a joiner who gave the right join
// password until the host lets it in or says no, or its time runs out (60 s
// by default). A JOIN_KNOCK's wait is at most this.
inline constexpr std::uint16_t kMaxKnockWaitSeconds = 600;

// JOIN_KNOCK flag bits. Unknown bits are kept.
namespace join_knock {
// The host let this player key in before in this session.
inline constexpr std::uint8_t known = 1u << 0;
// Seed gate, to the joiner only: it waits for the host's randomizer seed check, not for the host's
// answer (SessionConfig::world_wait_us).
inline constexpr std::uint8_t world = 1u << 1;
}  // namespace join_knock

// JOIN_KNOCK, server only. To the host: `nickname` asks to join; answer with
// JOIN_ALLOW and `knock` within `wait_s` seconds. To the held joiner itself
// (before WELCOME, its own name): its join waits for the host for up to
// `wait_s` seconds. `wait_s` 0, to the host only: that knock is over (the
// joiner left, or the time ran out).
struct JoinKnock {
  std::uint32_t knock = 1;          // not 0
  std::uint16_t wait_s = 60;        // 0 to kMaxKnockWaitSeconds
  std::uint8_t flags = 0;           // join_knock bits
  std::string nickname;             // 1 to kMaxNicknameChars, as HELLO's
  bool operator==(const JoinKnock&) const = default;
};

// JOIN_ALLOW, the host to the server: its answer to the knock `knock`.
// remember: allowed, that player key gets in without asking from now on;
// not allowed, it is turned away without asking (as a ban). Both until the
// session ends.
struct JoinAllow {
  std::uint32_t knock = 1;  // not 0
  bool allow = false;
  bool remember = false;
  bool operator==(const JoinAllow&) const = default;
};

// Native puppets phase 2 (docs/native-puppets.md, "Lift a bomb, and stash
// it"; docs/protocol.md, "Bomb hand-over"). BOMB_TAKE (client only): our Link
// lifted the copy of another player's made bomb; give it to us. The server
// asks its owner (HANDOVER_ASK); a yes reaches us as HANDOVER_STATE (the fuse
// left in it), a no as BOMB_ANSWER.
struct BombTake {
  ObjectId id;
  std::uint16_t epoch = 0;  // the owner's epoch as we last had it
  bool operator==(const BombTake&) const = default;
};

// BOMB_ANSWER (server only): why a BOMB_TAKE was refused. Sent only to the
// asker.
enum class BombRefusal : std::uint8_t {
  busy = 1,        // another player's take (or a hand-over) is in flight
  not_a_bomb = 2,  // unknown, not a made Item_Bomb, another scene, or ours already
  stale = 3,       // the epoch is not the owner's now
  kept = 4,        // the owner did not answer (its game keeps the bomb)
};
inline constexpr std::uint8_t kBombRefusalMax = 4;
// BOMB_SHARE (client only): our game takes part in the bomb hand-over (its
// switch is on). Sent after WELCOME and every few seconds; the server asks an
// owner for its bomb, and hands on a bomb whose owner left, only with games
// that said so.
struct BombShare {
  bool on = true;
  bool operator==(const BombShare&) const = default;
};

struct BombAnswer {
  ObjectId id;
  std::uint16_t epoch = 0;  // the owner's epoch now
  BombRefusal refusal = BombRefusal::busy;
  bool operator==(const BombAnswer&) const = default;
};

// Native puppets phase 3 (docs/native-puppets.md, "Lifting another player";
// docs/protocol.md, "Player lift"). The lifted player's game decides; the
// server only passes each message to the one player it names, and only
// between games that sent LIFT_SHARE.
//
// LIFT_ASK: our Link lifted `lifted`'s copy (the game's own lift). To the
// lifted player only; it answers with LIFT_ANSWER.
//
// `lift` (lift-model, all three messages): the lift's number: each claim on a carried thing is
// numbered. The lifter's game counts its asks
// from 1 (0 is never sent); the lifted game echoes it in every LIFT_ANSWER and
// takes only the LIFT_PLACEs of the lift it took; the lifter takes only the
// answers of its last ask. A late `freed` or `landed` of an older lift (they go
// on two channels) never ends the next one. 0: not numbered (matches any).
struct LiftAsk {
  std::uint8_t player_number = kPlayerSelf;  // the lifter
  std::uint8_t lifted = 0;                   // 1 to 4, not the lifter
  std::uint16_t lift = 0;                    // the lift's number (above)
  bool operator==(const LiftAsk&) const = default;
};

// Why a lift was refused or ended (LIFT_ANSWER).
enum class LiftRefusal : std::uint8_t {
  none = 0,         // taken: the lifter's game drives our place from now on
  busy = 1,         // already lifted, or lifting someone ourselves
  event = 2,        // our Link is in an event (a talk, a cutscene), a load or a menu
  down = 3,         // dead, or down but not out
  not_sharing = 4,  // (the server) the lifted game did not say LIFT_SHARE
  freed = 5,        // (after a yes) the lifted game took its place back
  too_far = 6,      // the lifter's Link is not near ours
  // Owner rule: only a young (child) Link can be lifted. Our Link is adult (or its age not known); after a yes,
  // our Link grew up while lifted (freed the same way). The server says it too, from the last PLAYER_SAMPLE age.
  not_young = 7,
};
inline constexpr std::uint8_t kLiftRefusalMax = 7;

// LIFT_ANSWER: the lifted game's word on a LIFT_ASK (refusal none = yes), or
// `freed` when a lift it took ends on its side. To the lifter only.
// `player_number` is the lifted player (the server writes it, or names the
// asked player in its own not_sharing answer).
struct LiftAnswer {
  std::uint8_t player_number = kPlayerSelf;  // the lifted
  std::uint8_t lifter = 0;                   // 1 to 4, not the lifted
  LiftRefusal refusal = LiftRefusal::none;
  std::uint16_t lift = 0;                    // the asked lift's number (LiftAsk::lift)
  bool operator==(const LiftAnswer&) const = default;
};

// Where the lifter's game has the lifted player (LIFT_PLACE's phase).
enum class LiftPhase : std::uint8_t {
  held = 1,    // in the lifter's hands
  flying = 2,  // thrown (or set down), not at rest yet
  landed = 3,  // at rest: the lifted game owns its place again (a lift's last place)
};
inline constexpr std::uint8_t kLiftPhaseMax = 3;

// lift-view-0131 (row 382): where the lifter's game has the lifted copy in the
// lifter's own frame: `offset` from the lifter's Link along its right, up and
// forward (metres), and the copy's facing in that frame (flat: right, 0,
// forward; unit). Both read on the lifter's frame of the place.
struct LiftHold {
  Vec3 offset{};
  Vec3 facing{0.0f, 0.0f, 1.0f};
  bool operator==(const LiftHold&) const = default;
};

// LIFT_PLACE: the lifted player's place as the lifter's game shows it, each
// frame of a taken lift; to the lifted player only.
struct LiftPlace {
  std::uint8_t player_number = kPlayerSelf;  // the lifter
  std::uint8_t lifted = 0;                   // 1 to 4, not the lifter
  LiftPhase phase = LiftPhase::held;
  Vec3 position{};
  std::uint16_t lift = 0;                    // the taken lift's number (LiftAsk::lift)
  // lift-throw-0131-2 / row 419: a throw's first flying place carries this
  // field as the throw's MARK (sent as zero; its value is never used): the
  // lifted game's Link is thrown by the game's own throw (the carrier's real
  // Player copy's Lifter there) and flies by its own fall until it lands; no
  // more places follow. Nothing: a plain place. Sent only after `lift`.
  std::optional<Vec3> velocity;
  // lift-view-0131 (row 382): a held place in the lifter's own frame, so the
  // lifted game puts its Link in the hands of the lifter's copy as IT draws
  // that copy (its shown pose lags the lifter's own game by the show delay).
  // Only on a held place; nothing: put at `position` (as every game before).
  std::optional<LiftHold> hold;
  bool operator==(const LiftPlace&) const = default;
};

// LIFT_SHARE (client only): our game takes part in player lifts (its switch
// is on). Sent after WELCOME and every few seconds, as BOMB_SHARE.
struct LiftShare {
  bool on = true;
  bool operator==(const LiftShare&) const = default;
};

// PvP on real bodies (native puppets phase 4; docs/native-puppets.md section 5,
// docs/protocol.md "PvP on real bodies"). Sent only by games with
// LICHII_COOP_PVP_NATIVE=1 (off by default). The victim's game decides.
//
// The words of a hit's kind as the game keeps them in its incoming hit record
// (Life +0x250 up to +0x27c, CoopHitReplay::kRecKind..kRecKindEnd): plain
// values, never pointers. In PVP_STRIKE and PVP_RESULT the last word (the
// record's +0x278, 0 in the game's own records) carries the record's strength
// word (+0x2d0: the attack's intensity and knock-back; CoopPvpNative::
// kKindStrength), 0 when the sender had none.
inline constexpr std::size_t kPvpKindWords = 11;
using PvpKind = std::array<std::uint32_t, kPvpKindWords>;
static_assert(kStrikeKindWords == kPvpKindWords);  // the same words of a hit (row 230's ObjectStrike)

// What dealt a strike (PVP_STRIKE's source).
enum class PvpSource : std::uint8_t {
  sword = 1,  // a sword, a stick, the hammer, the body
  shot = 2,   // an arrow, a seed, the hookshot, the boomerang, a nut
  blast = 3,  // a bomb's or bombchu's blast, Din's Fire
  other = 4,
};
inline constexpr std::uint8_t kPvpSourceMax = 4;

// PVP_STRIKE: the sender's game took a hit of its own Link (or of a shot or
// blast it made) on `victim`'s copy, by the game's own collision. To the
// victim only, and only while PvP is on between two PVP_NATIVE games.
struct PvpStrike {
  std::uint8_t player_number = kPlayerSelf;  // the attacker
  std::uint8_t victim = 0;                   // 1 to 16, not the attacker
  std::uint32_t seq = 0;                     // the attacker's own count
  std::uint64_t seen_us = 0;                 // server time of the victim's sample the copy showed
  PvpKind kind{};
  std::int32_t amount = 0;                   // quarter hearts the attacker's game counted (compared, never used)
  PvpSource source = PvpSource::sword;
  ObjectId object{};  // a shot or blast: the attacker's made object; else all zero
  Vec3 at{};      // where the hit landed
  Vec3 copy_at{}; // where the attacker's game showed the victim
  Vec3 from{};    // where the attacker stood
  bool operator==(const PvpStrike&) const = default;
};

// HORSE_HIT (anim-sync-all P3, docs/protocol.md "Horse hits"): the sender's own game hit `owner`'s Epona as its
// copy (CoopRide_Epona, with her hit sensor and a Life its game never lets die). To the owner only; the owner's
// game replays the hit on its real Epona, and her reaction (rearing, running off, throwing her rider) is its own.
// record: the hit as the sender's game took it on the copy (as DAMAGE's protocol 14 tail: the attacker pointer,
// words 0 and 1, and the present word 3 are zero). amount: what the sender's game counted on the copy (Life
// +0x228), so the owner's damage step is given the same hit (as DAMAGE's amount).
struct HorseHit {
  std::uint8_t player_number = kPlayerSelf;  // the hitter: 0 from a client, 1 to 16 relayed
  std::uint8_t owner = 0;                    // the horse's player, 1 to 16, not the hitter
  std::uint32_t seq = 0;                     // the hitter's own count
  std::int32_t amount = 0;                   // 0 or more
  HitRecord record{};
  Vec3 at{};    // where the hit landed (finite)
  Vec3 from{};  // where the hitter stood (finite)
  bool operator==(const HorseHit&) const = default;
};

// The victim's word on a strike (PVP_RESULT's result).
enum class PvpOutcome : std::uint8_t {
  taken = 0,
  guarded = 1,
  guard_broken = 2,
  invincible = 3,     // the game's invincible frames refused it
  late = 4,           // seen_us too old
  out_of_reach = 5,   // not where the victim was at seen_us
  kept_off = 6,       // an event, a menu, a load, another scene, down or dead
};
inline constexpr std::uint8_t kPvpOutcomeMax = 6;

// PVP_RESULT: the victim's game's word on one strike. To every game in the
// victim's scene: the attacker plays a guard's recoil, the others replay the
// kind on their copy of the victim.
struct PvpResult {
  std::uint8_t player_number = kPlayerSelf;  // the victim
  std::uint8_t attacker = 0;                 // 1 to 16, not the victim
  std::uint32_t seq = 0;                     // the strike's
  PvpOutcome outcome = PvpOutcome::taken;
  std::int32_t amount = 0;                   // taken, 0 to kMaxPvpLife
  std::int32_t life = 0;                     // left, 0 to kMaxPvpLife
  PvpKind kind{};
  Vec3 at{};
  bool operator==(const PvpResult&) const = default;
};

// PVP_NATIVE: the sender's game runs PvP on real bodies. Sent after WELCOME
// and every few seconds; relayed to everyone.
struct PvpNative {
  std::uint8_t player_number = kPlayerSelf;
  bool on = true;
  bool operator==(const PvpNative&) const = default;
};

// PLAYER_FORM (row 342 P3, docs/enemy-forms.md "Co-op"): the sender's player is in an enemy form (its game's own
// CoopForm_* actor, its Link hidden on the form's place) or back to Link. `epoch` is the sender's form count, from
// 1, rising at each form start, so a late or repeated message never brings back an old form. On: `kind` is the
// game's enemy name (e.g. Enemy_Stalchild) and `scene` the scene the form is in, both 1 to 64 characters. Off: kind
// empty (scene may be empty). Sent on each change, every kPlayerFormRepeatMs while on, and after a player joins
// (channel 0, reliable). Same player field rules as PLAYER_STATUS. An older reader skips the type and keeps showing
// that player's Link copy at the form's place.
inline constexpr std::uint64_t kPlayerFormRepeatMs = 5000;
struct PlayerForm {
  std::uint8_t player_number = kPlayerSelf;
  std::uint32_t epoch = 0;  // 0 refused
  bool on = false;
  std::string kind;
  std::string scene;
  bool operator==(const PlayerForm&) const = default;
};

// FORM_MOVES (row 342 P3): the moves the sender's driver asked its form (the game's request action verb, as
// OBJECT_SAMPLE component 20's actions), so every other game asks them again on its copy of the form. `seq` counts
// the moves of this epoch, from 1 (0: none yet); `recent` holds the newest kMaxBossChanges, oldest first, seqs
// rising, none 0 and none above seq, every float finite. Sent at each new move and about five times a second while
// the form is on (channel 3, unreliable: a lost message loses no move). Same player field rules.
// design-form-actions-all P2: `variant` is the move's variation (the request's plug name: the game runs the command
// '<verb's name>:<variant>', as BossVariant::name), empty for the plain command; ValidVariantName (printable ASCII, at
// most kMaxBossVariantChars). Written after the action in every record (no per-record length, so an older decoder
// cannot skip it): changed inside protocol 20, which was never released (v0.13.x are protocol 19).
struct FormMove {
  std::uint32_t seq = 0;
  BossAction action;
  std::string variant;
  bool operator==(const FormMove&) const = default;
};
struct FormMoves {
  std::uint8_t player_number = kPlayerSelf;
  std::uint32_t epoch = 0;  // the PLAYER_FORM epoch these belong to; 0 refused
  std::uint32_t seq = 0;
  std::vector<FormMove> recent;
  bool operator==(const FormMoves&) const = default;
};

// KILL_CREDIT (row 342 P3, the kill gate's co-op half): the sender's game owns an enemy that another player's hit
// (their DAMAGE) took from life above 0 to 0, so the death ran in the sender's game and only its own kill record
// went up. `killer` (1 to kMaxPlayers, not the sender) gets the kill: their game raises its own record for `enemy`
// (the dead enemy's actor name, 1 to 64 characters; that game folds a variant to the kind it counts). Channel 0;
// relayed to everyone, read only by the killer's game. Same player field rules. An older reader skips the type.
struct KillCredit {
  std::uint8_t player_number = kPlayerSelf;
  std::uint8_t killer = 0;
  std::string enemy;
  bool operator==(const KillCredit&) const = default;
};

// GRAB_STATE (573, design-form-grab phase 2): the sender's Link is held by `holder`'s enemy form (their game's ReDead /
// Gibdo / Like Like, our game's Foe copy of it: the game's own grab, the sender's game owns the hold) or that hold ended.
// `epoch` is the holder's PLAYER_FORM epoch the hold belongs to (not 0); `seq` counts the sender's holds' changes (a
// later seq wins; the same seq again is a repeat). `flags` bit 0: on; bits 1 to 3: why it ended (GrabEnd, 0 while on);
// bits 4 to 7: 0. Sent at each change, every kGrabRepeatMs while on and once at off (channel 0); relayed to everyone
// else. A receiver that hears no repeat for kGrabLostMs takes the hold as over. An older reader skips the type.
inline constexpr std::uint64_t kGrabRepeatMs = 500;
inline constexpr std::uint64_t kGrabLostMs = 1500;
inline constexpr std::uint8_t kGrabOn = 0x01;
enum class GrabEnd : std::uint8_t {
  none = 0,         // (on)
  released = 1,     // the game's own end: the mash, its time, the throw
  holder_gone = 2,  // the holder's form or Foe copy went (swap, death, left, PvP off)
  ended_here = 3,   // our side ended it (event, downed, scene, no session)
};
struct GrabState {
  std::uint8_t player_number = kPlayerSelf;  // the held player (the sender)
  std::uint8_t holder = 0;                   // 1 to kMaxPlayers, not the held player
  std::uint32_t epoch = 0;
  std::uint16_t seq = 0;
  std::uint8_t flags = 0;
  bool On() const { return (flags & kGrabOn) != 0; }
  GrabEnd End() const { return static_cast<GrabEnd>((flags >> 1) & 0x7); }
  bool operator==(const GrabState&) const = default;
};

// Heroes vs Villains (docs/heroes-villains.md). Sides: 0 Hero, 1 Villain.
enum class HvSide : std::uint8_t { hero = 0, villain = 1 };
inline constexpr std::uint8_t kHvSideOther = 2;  // SIDE_PICK only: the side the player is not on

// SIDE_PICK (580): a player asks for a side (the Side row or /side): 0 Hero, 1 Villain, kHvSideOther. Channel 0,
// client only, never relayed; the server answers with SIDE_STATE.
struct SidePick {
  std::uint8_t side = 0;
  bool operator==(const SidePick&) const = default;
};

// Why a player is on the side SIDE_STATE gives.
enum class SideReason : std::uint8_t {
  taken = 0,          // asked for, or joined as a Hero
  villains_full = 1,  // asked for Villain past the host's number: still a Hero
  mode_off = 2,       // the mode is off: everyone a Hero
  downed = 3,         // a downed Hero asked: switches once up
  lowered = 4,        // the host lowered the number: the newest Villains became Heroes
  round_running = 5,  // asked while a round runs: switches when it ends
  host_picks = 6,     // asked while the host assigns the sides: refused
  infected = 7,       // Infection: a Hero taken out in a round, a Villain until it ends
};

struct ScoreEntry {
  std::uint8_t player = 1;     // 1 to kMaxPlayers
  std::uint8_t banished = 0;   // enemies a Villain was in that this player beat
  std::uint8_t taken_out = 0;  // times this player was taken out as a Hero
  bool operator==(const ScoreEntry&) const = default;
};

// HV_SCORE (588): a round's score, from the server to all after its end. Only the players with something to count.
struct HvScore {
  std::vector<ScoreEntry> players;
  bool operator==(const HvScore&) const = default;
};

// SIDE_SET (585): the host puts a player on a side (hv_sides "host"; /side <name> hero|villain, the host's player
// rows). Channel 0, from the host only, never relayed; the server answers with SIDE_STATE.
struct SideSet {
  std::uint8_t player = 1;  // whom: 1 to kMaxPlayers
  std::uint8_t side = 0;    // 0 Hero, 1 Villain, kHvSideOther
  bool operator==(const SideSet&) const = default;
};

// Heroes vs Villains setup (design-hv-setup-menu-0144, protocol 27): the host stages the mode (heroes_villains on),
// the server checks every player (HV_PREFLIGHT) and the host's Start (HV_SETUP) puts it in force.
enum class HvStage : std::uint8_t { off = 0, staged = 1, started = 2 };

// HV_READY (586): what this game's puppet pack holds for the mode (coop_puppet.json "hv"). Client only, channel 0, never
// relayed; after WELCOME and on change. bits: kHvReadySpirit, kHvReadyKinds (coop/protocol/heroes_villains.hpp).
struct HvReady {
  std::uint8_t bits = 0;
  std::uint8_t kinds_missing = 0;  // kHvKinds the pack has not made
  bool operator==(const HvReady&) const = default;
};

struct HvPlayerCheck {
  std::uint8_t player = 1;  // 1 to kMaxPlayers
  std::uint16_t bits = 0;   // kHvCheck* (heroes_villains.hpp): what fails for this player; 0 ready
  bool operator==(const HvPlayerCheck&) const = default;
};

// HV_PREFLIGHT (587): the server's check of a staged or started setup. Server only, channel 0, to all on a change and
// to a joiner. session: kHvSession* bits; at most kMaxPlayers players, each once.
struct HvPreflight {
  std::uint8_t session = 0;
  std::vector<HvPlayerCheck> players;
  bool operator==(const HvPreflight&) const = default;
};

// HV_SETUP (589), channel 0. From the host: stage started = Start, staged = Stop (the rest not read; from anyone else
// dropped). From the server to all on an accepted start or stop and to a joiner: the stage, the setup number, the flags
// of the start and its place (empty: the whole world; design Phase 2).
struct HvSetup {
  HvStage stage = HvStage::off;
  std::uint32_t number = 0;
  std::uint8_t flags = 0;  // kHvSetupTestAlone
  std::string scene;       // 0 to kMaxActorNameChars
  std::string start;       // 0 to kMaxActorNameChars
  bool operator==(const HvSetup&) const = default;
};

struct SideEntry {
  std::uint8_t player = 1;  // 1 to kMaxPlayers
  HvSide side = HvSide::hero;
  SideReason reason = SideReason::taken;
  bool operator==(const SideEntry&) const = default;
};

// SIDE_STATE (581): every player's side, the session's truth. Server only, channel 0, to all on each change and to a
// player at join. At most kMaxPlayers entries, each player once.
struct SideState {
  std::vector<SideEntry> players;
  bool operator==(const SideState&) const = default;
};

// POSSESS_ASK (582): a Villain's spirit touched an enemy and asks to take it. `kind` its actor name (1 to 64), `at` its
// place (finite), `life` its Life at the take. Client only, channel 0; the server answers with POSSESS_STATE.
struct PossessAsk {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::string kind;
  Vec3 at{};
  std::uint16_t life = 0;
  bool operator==(const PossessAsk&) const = default;
};

enum class PossessStatus : std::uint8_t { released = 0, possessed = 1, died = 2, refused = 3 };

// Why a take was refused or a possession released (0 when neither).
enum class PossessReason : std::uint8_t {
  none = 0,
  not_villain = 1,
  mode_off = 2,
  cooldown = 3,
  kind = 4,
  boss_or_group = 5,
  taken = 6,
  dead_or_gone = 7,
  range = 8,
  event_or_boss_room = 9,
  leash = 10,  // released: too far from the take place
  lives_spent = 11,  // refused: the Villain has no life left
  near_hero = 12,    // refused: the enemy is too near a Hero (hv_near_m)
  engaged = 13,      // refused: the enemy is in a fight or has noticed a Hero
  // Released, from the Villain's game: the game made it leave (a door, a loading zone, a ladder, a crawl, a talk,
  // deep water, a void out, an event). Taken at once, even just after a hit; `none` is the Villain's own press.
  forced = 14,
};
inline constexpr std::uint8_t kMaxPossessReason = 14;

// POSSESS_STATE (583): a possession began, ended or was refused. `player_number` is the Villain. From the server to
// all on a take (possessed) and to the asker on a refusal; from the Villain's game on a release or a death (killer: the
// Hero, 1 to kMaxPlayers; else 0), relayed to all. `epoch` the object's owner epoch after the take. `cooldown_tenths`
// the Villain's wait before the next take. `revealed` (possessed only): a hit has landed between this Villain and a
// Hero, either way; the server sends the state again when it first does. Channel 0.
struct PossessState {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  PossessStatus status = PossessStatus::released;
  PossessReason reason = PossessReason::none;
  std::uint8_t killer = 0;
  std::uint16_t cooldown_tenths = 0;
  bool revealed = false;
  bool operator==(const PossessState&) const = default;
};

enum class RoundPhase : std::uint8_t { none = 0, running = 1, ended = 2 };
enum class RoundWinner : std::uint8_t { none = 0, heroes = 1, villains = 2 };
enum class RoundGoal : std::uint8_t { survive = 0, banish = 1 };
inline constexpr std::uint16_t kMaxRoundSeconds = 3600;
inline constexpr std::uint8_t kRoundUnlimited = 255;  // RoundEntry::left: no limit

struct RoundEntry {
  std::uint8_t player = 1;               // 1 to kMaxPlayers
  std::uint8_t left = kRoundUnlimited;   // Hero respawns or Villain lives left
  bool operator==(const RoundEntry&) const = default;
};

// ROUND_STATE (584): the round. From the server to all on start, each count change, the end and every 10 s while it
// runs, and to a player at join. From a client (the host only; the server refuses others): phase running starts a
// round, none stops it; the rest is not read. Channel 0, never relayed as sent.
struct RoundState {
  RoundPhase phase = RoundPhase::none;
  RoundWinner winner = RoundWinner::none;
  RoundGoal goal = RoundGoal::survive;
  std::uint16_t seconds_left = 0;  // 0 to kMaxRoundSeconds
  std::vector<RoundEntry> players;
  bool operator==(const RoundState&) const = default;
};

// Split screen (docs/protocol.md, "Local players"): the extra players of one
// game, seats 1 to kMaxLocalSeats (seat 0 is the connection's own player).
inline constexpr std::uint8_t kMaxLocalSeats = 3;

// LOCAL_JOIN: the game asks for a player number for an extra local player.
struct LocalJoin {
  std::uint8_t seat = 1;
  std::string nickname;  // 1 to kMaxNicknameChars, as HELLO's
  bool operator==(const LocalJoin&) const = default;
};

// LOCAL_JOINED: the answer, to that game only: the seat's number, or 0 and
// why not (server_full, name_taken, bad_name).
struct LocalJoined {
  std::uint8_t seat = 1;
  std::uint8_t player_number = 0;
  RefuseReason reason = RefuseReason::server_full;  // when player_number is 0
  bool operator==(const LocalJoined&) const = default;
};

// LOCAL_LEAVE: the extra local player leaves (the others get PLAYER_LEFT).
struct LocalLeave {
  std::uint8_t seat = 1;
  bool operator==(const LocalLeave&) const = default;
};

// LOCAL_SAMPLE and LOCAL_MESSAGE: one of an extra local player's own
// messages, encoded whole, in an envelope naming its seat. The server takes
// it as that player's (writing its number in the player field). A sample
// carries PLAYER_SAMPLE, PLAYER_POSE or PLAYER_RIDE (on the samples channel);
// a message PLAYER_STATUS, PLAYER_EQUIP, PLAYER_LIFE or OCARINA_NOTE (on the
// session channel). Decoding checks the inner message.
struct LocalSample {
  std::uint8_t seat = 1;
  std::vector<std::uint8_t> inner;
  bool operator==(const LocalSample&) const = default;
};
struct LocalMessage {
  std::uint8_t seat = 1;
  std::vector<std::uint8_t> inner;
  bool operator==(const LocalMessage&) const = default;
};

using Message = std::variant<Hello, Welcome, Refused, PlayerJoined, PlayerLeft,
                             Ping, Pong, PlayerStatus, Chat, PlayerSample,
                             TestPayload, JoinPartner, FlagSet, FlagState,
                             FlagSnapshot, Host, PlayerEquip, ObjectPresent,
                             ObjectOwner, HandoverAsk, HandoverState, ObjectSpawn,
                             ObjectSample, ObjectRemove, Damage, PlayerPose,
                             TimeOfDay, GrassCut, ObjectGroup, WorldBreak, WorldMove,
                             WorldPlace, WorldHit, DropSpawn, DropTake,
                             DropAsk, BossRoom, SignCut, FlagReset, FlagOrigin,
                             JoinChallenge, JoinProof, SaveAsk, SavePart, PlayerLife,
                             PvpMode, PvpHit, PvpHurt, FishLure, RejoinToken, RejoinClaim, DungeonEvent, DoorPlay, PlayerRide,
                             OcarinaNote, PlatformClock, PlatformCounter,
                             DbnoMode, DbnoStatus, DbnoRevive, DbnoThreat, Difficulty, BossDifficulty, VoiceFrame,
                             ModList, ModSettings, ModData, LobbyAction, LobbyMutes, LobbyResult,
                             LocalJoin, LocalJoined, LocalLeave, LocalSample, LocalMessage, LinkSound, LinkEffect,
                             BossScene, BossHeart, PlayerLook, SwitchState, JoinKnock, JoinAllow,
                             BombTake, BombAnswer, BombShare, LiftAsk, LiftAnswer, LiftPlace,
                             LiftShare, PvpStrike, PvpResult, PvpNative, BossAlive, Emote, PartyWaitMode, NaviSample, NaviState,
                             PlayerInput, PlayerForm, FormMoves, KillCredit, HorseHit, PlayerName,
                             OcarinaSound, SidePick, SideState, PossessAsk, PossessState, RoundState, SideSet, HvScore,
                             OcarinaBend, StoryEnd, Whisper, FlagDigest, FlagDigestAsk, PickupShare, FlagLoad,
                             HvReady, HvPreflight, HvSetup, GrabState>;

MessageType type_of(const Message& message);
// A message type's name as docs/protocol.md writes it (PLAYER_POSE); "type N" for a number this build does not name.
// The one table of names: the game's 30 s net line (coop/net/traffic.hpp) and the server's rate-limit line use it.
std::string type_name(std::uint16_t type);

// What an envelope may carry (LOCAL_SAMPLE, LOCAL_MESSAGE).
bool local_sample_carries(MessageType type);
bool local_message_carries(MessageType type);
// An extra local player's message in its envelope (LOCAL_SAMPLE or
// LOCAL_MESSAGE by the inner type); nullopt when no envelope carries it.
std::optional<Message> local_envelope(std::uint8_t seat, const Message& inner);
// The message inside an envelope; nullopt when it is not a LOCAL_SAMPLE or
// LOCAL_MESSAGE, or what it holds does not decode.
std::optional<Message> local_inner(const Message& envelope);

// The channel a message is sent on. TEST_PAYLOAD may go on 0 or 3; this
// returns 3 and the test tool picks for itself.
std::uint8_t channel_of(const Message& message);
std::uint8_t channel_of(MessageType type);

// Whether a message of this type may arrive on this channel. False for a type
// this build does not know.
bool allowed_on_channel(MessageType type, std::uint8_t channel);

// The two ends of a connection.
enum class Sender : std::uint8_t {
  client,
  server,
};

// Whether this side may send this message type. HELLO is client only;
// WELCOME, REFUSED, PLAYER_JOINED, PLAYER_LEFT and HOST are server only; the rest go
// both ways. False for a type this build does not know.
bool may_send(Sender from, MessageType type);

}  // namespace coop::protocol
