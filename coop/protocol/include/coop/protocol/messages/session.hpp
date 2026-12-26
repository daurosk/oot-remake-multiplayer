#pragma once

// Session messages: the protocol version, HELLO to PONG, joining, chat, mods, the Lobby and local seats.
// One area of messages.hpp (docs/protocol.md): include the areas a file reads; messages.hpp holds them all
// plus MessageType and the Message variant, so a new message rebuilds only its area's readers and the codec's.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/base.hpp"
#include "coop/protocol/key_bytes.hpp"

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
// 27 (0.15.0, on top of 26): design-reset-fence-seq-0144 phase 1, FLAG_RESET's load number and FLAG_LOAD (136), the
// guest's ack of a host save load on channel 1 (docs/protocol.md, "Saves"). A 26 game or server refuses type 136 and
// would read the load number as flags, so mixed versions are refused at HELLO. Rides 27 too: Heroes vs Villains setup
// (design-hv-setup-menu-0144 P1), HV_READY 586, HV_PREFLIGHT 587, HV_SETUP 589; and EVENT_RING 660 (build-sync-net-lanes-0144 P1);
// object component 35, aim (design-boss-target-steer-0142 P1: a 26 server would drop it when it re-encodes samples);
// object component 36, ask (design-boss-event-flag-0142 P1).
// Also rides 27: design-enemy-status-looks P1, OBJECT_SAMPLE component 34 and PLAYER_SAMPLE component 13 (StatusLook,
// a body's bad condition): a 26 server re-encodes what it relays and keeps no 34 in an object's last state. And
// DROP_SPAWN flag bit 2 sourced + the source's object id (design-drop-owner-roll-0142 P1: a 26 reader refuses the bit);
// OBJECT_SPAWN component 37 slot (design-child-ids-0142 P1, skipped by older builds).
// 28 (0.15.1, on top of 27): design-boss-copy-smooth-0151 P1, a boss's and its parts' OBJECT_SAMPLE animation and
// slot frames are their playing frame (AS slot +0x10c), no longer +0xe8 (same fields). A 27 game would read them as
// +0xe8 frames and seek its copy every sample, so mixed versions are refused at HELLO.
// 29: BOSS_SCENE start_in_ms (design-boss-rally-0151 P-D). A 28 game refuses a shared start's longer body
// (trailing bytes), so it would miss the shared boss intro start: it is refused at HELLO instead.
// Also 29 (0.15.1 shipped on 28 without them): design-boss-rally-0151 P-A, component 30 kind 4 (reflect) and
// DAMAGE cause 15 (rally_return) with its 16-byte rally tail.
// 30 (test builds before 0.15.2, on top of 29; docs/protocol.md "Protocol 30" lists all it adds): the Malice raise
// (design-hv-open-options-0152 M1), MALICE_STATE 600 and RAISE_ASK 601. A 29 game would skip its meter and a 29 server
// never answers an ask, so the host's Malice spawns option would do nothing there: refused at HELLO instead.
// 31 (0.15.2, on top of 30; docs/protocol.md "Protocol 31"): HELLO and REFUSED wrong_world carry the enemy files a game
// plays with (EnemyFiles, design-enhanced-enemies-squadala-side-0153). A 30 reader would take the block for a key share
// or trailing bytes, so mixed versions are refused at HELLO.
// 32 (0.15.2, on top of 31; docs/protocol.md "Protocol 32"): OBJECT_POSE 30, a boss's bones from its owner's game
// (design-boss-copies-0152 P5). A 31 server drops it as unknown and a 31 game would show the boss by its animation only
// while its owner spends the bandwidth: refused at HELLO instead.
inline constexpr std::uint16_t kProtocolVersion = 32;
// A public game (anyone joins without typing a password) lists itself on the relay's room list with this bit
// on top of kProtocolVersion; the relay repeats the version as given. A listing without it is a private game
// (or an older kit's): the joiner asks for the host's password and never tries the public one on it.
inline constexpr std::uint16_t kPublicListingBit = 0x8000;
constexpr std::uint16_t public_listing_version() { return kPublicListingBit | kProtocolVersion; }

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

// Which enemy files a game plays with (design-enhanced-enemies-squadala-side-0153 4.2): the two hashes of the enemy
// builder's manifest. A game with no such files (the base game, a seed with no manifest) has none at all.
// On the wire: u8 has (0 or 1), then only with 1: built (32), extra (32), u8 bits.
struct EnemyFiles {
  using Digest = std::array<std::uint8_t, 32>;  // a SHA-256
  static constexpr std::uint8_t kCustom = 1, kEnhanced = 2, kExtra = 4;
  Digest built{};         // the enemy files' own, the same for every host platform
  Digest extra{};         // the extra enemy folder's; zeros without kExtra
  std::uint8_t bits = 0;  // kCustom | kEnhanced | kExtra: only said, the two hashes decide
  bool operator==(const EnemyFiles&) const = default;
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
  // The enemy files this game plays with (protocol 31), written after the seeds; none: no such files. A joiner gets in
  // only with the host's (join_check).
  std::optional<EnemyFiles> enemies{};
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
  // Mods gate (public games, design-mods-match-host-0144): the game's needed-alike mods (MOD_LIST) still differ from
  // the host's after its grace to match them (SessionConfig::mods_grace_us). Sent after WELCOME, right before the
  // close. MOD_LIST is the game's own word (a changed game can lie): this stops ordinary mods, the server's own checks
  // stay the guard. Older games show it as an unknown reason.
  mods_differ = 13,
  // A public game (fix-public-kick-ban-0144): the game sent no player key (player-key.txt), so the host could not
  // keep it out once kicked or banned. Older games show it as an unknown reason; the raw value is kept on decode.
  no_player_key = 14,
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
  enemies = 4,      // the seeds are the host's (or neither has one), the enemy files are not (protocol 31)
};
struct JoinWorld {
  WorldMismatch mismatch = WorldMismatch::missing;
  std::string host_name;                // the host's nickname, 1 to kMaxNicknameChars
  std::string host_release;             // the host's co-op release (coop_release of its build_id); may be empty
  std::vector<ModEntry> host_seeds;     // the host's seed entries (id + hash), 0 to kMaxHelloSeeds; empty: base game
  // The host's MOD_SETTINGS values of the randomizer (mod id "oot-remake-randomizer": on, seed, preset, settings,
  // hand_seed, ...), as it sent them; empty when it sent none. At most kMaxModSettingEntries.
  std::vector<ModSetting> rando;
  // The host's enemy files (its HELLO's), whatever differs; none: it has none. Written last.
  std::optional<EnemyFiles> host_enemies{};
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

struct Chat {
  // 0 from a client, 1 to 16 relayed; 0 from the server: the server's own line (fix-public-automod-0144: votes and
  // kicks; a game before 0.15.0 drops it)
  std::uint8_t player_number = kPlayerSelf;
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

// REPORT_OFFER (675, protocol 31, design-ingame-bug-report-0153 phase 2A): the sender's own problem report went to the
// team; the others may add theirs to it. Its random id only: nothing of what the report says.
struct ReportOffer {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::array<std::uint8_t, 16> id{};         // the report's id, never all zero
  bool operator==(const ReportOffer&) const = default;
};

// EVENT_RING (660, protocol 27, build-sync-net-lanes-0144 P1): how many messages of each ring lane (ring_lane_of) a
// game has sent since it joined, so the others see the ones that never reached them. Sent on channel 0 about once a
// second while a count moved. The server takes its own deliberate drops off each count (a repeated world break, a
// late dungeon event: never meant to arrive), writes the sender's number and relays it to the others in the sender's
// scene, never kept. A receiver compares a count's growth with what came of that lane from that player while both
// were in one scene: the rest is LOST (the 30 s lane lines). Counts wrap at 2^32. Same player field rules as CHAT.
inline constexpr std::size_t kMaxRingEntries = 8;  // lanes 0 to 7, each at most once
struct RingCount {
  std::uint8_t lane = 0;   // RingLane, 0 to kMaxRingEntries - 1
  std::uint32_t sent = 0;  // since the sender joined, minus the server's deliberate drops once relayed
  bool operator==(const RingCount&) const = default;
};
struct EventRing {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::vector<RingCount> lanes;              // 1 to kMaxRingEntries, each lane once
  bool operator==(const EventRing&) const = default;
};

// Steam guest links (design-steam-relay-0144 phase 5, design-direct-links-0142 r4; protocol 27, older games ignore
// the types). Only between two guests who both joined through the Steam link (the host's Steam helper named their
// 127.0.0.1 ports): the server offers, the two guests' Steam helpers carry PLAYER_SAMPLE, PLAYER_POSE and NAVI_SAMPLE
// between them, sealed with the pair key; nothing else, and never an address (there is no address field).
// PEER_OFFER (server -> both games of the pair, session channel): the other player, the link's number (never 0), the
// other's Steam member id (lobby members see each other in a Steam lobby; never 0), a fresh pair key, and the
// server's own stream tiers (near distance, far pose step) for the sender.
struct PeerOffer {
  std::uint8_t other = 0;  // 1 to 16
  std::uint16_t link = 0;  // 1 to 65535
  std::uint64_t member = 0;
  std::array<std::uint8_t, 32> pair_key{};
  float near_distance = 0.0f;   // finite, >= 0
  std::uint8_t far_pose_every = 1;  // 1 to 255
  bool operator==(const PeerOffer&) const = default;
};
// PEER_LINK (client -> server, session channel): this game's side of the link is up (8 streams came over it) or
// down (1 s without one). The server stops relaying the three streams between the pair once both said up.
// A trailing flags byte (bit 0 poses_by_server, bit 1 worse; absent = both false):
// - poses_by_server: this game's pose upload over its links went over its cap, so its own PLAYER_POSE goes by the
//   server again (samples and Navi stay on the link); the server relays this game's poses to the other.
// - worse (with up false): this game saw the link later than the server path for 5 s and put it down; the server
//   ends the offer (PEER_END to both) and offers that pair no new link until the place changes.
struct PeerLink {
  std::uint8_t other = 0;  // 1 to 16
  std::uint16_t link = 0;
  bool up = false;
  bool poses_by_server = false;
  bool worse = false;
  bool operator==(const PeerLink&) const = default;
};
// PEER_END (server -> the games of the pair): the offer is withdrawn (another place, one left, a rule changed).
struct PeerEnd {
  std::uint8_t other = 0;  // 1 to 16
  std::uint16_t link = 0;
  bool operator==(const PeerEnd&) const = default;
};

// Steam ways (design-direct-connection-0144; protocol 27, older games and servers ignore the types). A joined game
// with Steam open beside any way in tells the server its own Steam member id; the server answers with the host's, so
// the guest's helper dials the host's helper over Steam's relays: a second way to the same server, no address on it.
// STEAM_HERE (client -> server, session channel, sealed): this game's Steam member id; 0 = its Steam link is gone.
struct SteamHere {
  std::uint64_t member = 0;
  bool operator==(const SteamHere&) const = default;
};
// STEAM_PATH (server -> one game, session channel, sealed): the host's Steam member id (0 = withdrawn: the host's
// helper went away), the path's number and a fresh 32-byte key that signs this game's way probes ("OCM",
// coop/protocol/path_probe.hpp). Path 0 only with member 0.
struct SteamPath {
  std::uint64_t member = 0;
  std::uint32_t path = 0;
  std::array<std::uint8_t, 32> key{};
  bool operator==(const SteamPath&) const = default;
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

// HOST: who hosts the session, the player whose game is the truth for
// shared flags. Sent by the server on the progress channel to a player who
// joins (before its FLAG_SNAPSHOT) and to everyone when the host changes. The
// first player in hosts; when the host leaves, the remaining player with the
// lowest number takes over.
struct Host {
  std::uint8_t player_number = 1;  // 1 to 4
  bool operator==(const Host&) const = default;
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

// Banned players (design-perma-ban-0144 Phase 3, docs/protocol.md "Banned players"): the host's kept ban list as the
// Lobby tab's page shows it, names, days and why, never an id or an address. Sent only to the game that hosts and, on a
// server with no hosting game (the official game), to a game with an admin id. Older games and servers drop both
// messages (unknown types): no protocol bump.
inline constexpr std::size_t kMaxBanPageRows = 16;     // list entries one LOBBY_BANS carries
inline constexpr std::size_t kMaxTurnedAwayRows = 8;   // turned-away players one LOBBY_BANS carries
inline constexpr std::size_t kMaxBanRowNameChars = 32;  // (= server/ban_list.hpp kMaxBanName, in bytes there)

// A LOBBY_BANS row. Raw values kept on decode; a game shows only the kinds it knows.
enum class BanRowKind : std::uint8_t {
  ban = 1,          // a kept ban
  let_in = 2,       // an "ok" line: let in although a PC or network matches (Let in anyway)
  turned_away = 3,  // a player the list turned away today (the host may let them in anyway)
};
// What matched a turned-away player (never which id: 4.5).
enum class BanWhy : std::uint8_t {
  none = 0,
  same_player = 1,
  same_pc = 2,
  same_steam = 3,
  same_key = 4,
  same_network = 5,
  pc_seen_with = 6,
  same_old_key = 7,
};
// LOBBY_BANS row flag bits. Unknown bits are kept.
namespace ban_row {
// turned_away: it proved a player id, so Let in anyway can take it (an older game cannot be let in past a ban).
inline constexpr std::uint8_t can_let_in = 1u << 0;
}  // namespace ban_row
struct LobbyBanRow {
  BanRowKind kind = BanRowKind::ban;
  std::uint16_t number = 1;   // ban, let_in: the entry's number (1-based, as /bans); turned_away: its own (not 0)
  std::int32_t day = 0;       // days since 1970-01-01 it was banned, let in or turned away; 0: not known
  BanWhy why = BanWhy::none;  // turned_away: what matched
  std::uint8_t ids = 0;       // ban: how many ids and networks it holds
  std::uint8_t flags = 0;     // ban_row bits
  std::string name;           // 1 to kMaxBanRowNameChars
  std::string other;          // turned_away: the banned player it matched ("" none); 0 to kMaxBanRowNameChars
  bool operator==(const LobbyBanRow&) const = default;
};
// LOBBY_BANS flag bits. Unknown bits are kept.
namespace lobby_bans {
// The receiver may change the list (LOBBY_BAN_EDIT); without it the page is gone (no longer the host or an admin).
inline constexpr std::uint8_t rules = 1u << 0;
// ... as an admin id on a server with no hosting game, not as the host.
inline constexpr std::uint8_t admin = 1u << 1;
// The server has no hosting game (coop_server --dedicated): whoever the HOST number names holds no host's powers
// (rules, Lobby moderation, Trial). Sent to every game at join on such a server (flags may be just this bit: no
// page); an older game keeps it as an unknown bit and shows "no page", as before. Never a "may use the list" bit.
inline constexpr std::uint8_t no_host = 1u << 2;
}  // namespace lobby_bans
// LOBBY_BANS (513), the server to the host (or an admin): the list now. Sent after WELCOME, when the list or the
// turned-away players change, and as the answer to a LOBBY_BAN_EDIT. rows: the entries from 'first' on (at most
// kMaxBanPageRows, the window the game asked for last), then today's turned-away players (at most kMaxTurnedAwayRows).
struct LobbyBans {
  std::uint8_t flags = 0;    // lobby_bans bits
  std::uint16_t total = 0;   // entries in the list (bans and let-ins)
  std::uint16_t first = 0;   // the first entry row's index (0-based)
  std::vector<LobbyBanRow> rows;
  bool operator==(const LobbyBans&) const = default;
};
// What a LOBBY_BAN_EDIT asks. Raw value kept on decode; the server ignores one it does not know.
enum class LobbyBanOp : std::uint8_t {
  show = 1,     // the entries from 'number' (0-based) on
  unban = 2,    // entry 'number' (1-based) goes: a ban is lifted, a let-in taken back
  let_in = 3,   // turned-away row 'number': an "ok" line for that player (Let in anyway)
};
// LOBBY_BAN_EDIT (514), the host (or an admin) to the server. 'name': the row's name for unban and let_in, so a list
// changed meanwhile is never edited by a stale number (the server then sends the list again).
struct LobbyBanEdit {
  LobbyBanOp op = LobbyBanOp::show;
  std::uint16_t number = 0;
  std::string name;           // 0 to kMaxBanRowNameChars
  bool operator==(const LobbyBanEdit&) const = default;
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
// design-perma-ban-0144 Phase 2, to the host and the joiner: the host has a ban and does not know this player (not
// played with it for 10 minutes, or an older game that cannot prove who it is), so it is asked about. Older games
// keep the bit and show their usual line.
inline constexpr std::uint8_t new_player = 1u << 2;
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

// HOST_ID (527), server to client, right before JOIN_CHALLENGE (design-perma-ban-0144, docs/protocol.md "Player ids"):
// the host's public id and its signature over (label, nonce, the game's share, the server's share) of this join
// (player_id.hpp host_join_signed). A game checks it against the JOIN_CHALLENGE that follows; one that checks makes its
// player id for this host. Older games drop it (an unknown type).
struct HostId {
  IdPublicKey host_key{};
  IdSignature signature{};
  bool operator==(const HostId&) const = default;
};

// PLAYER_ID (528), client to server, right before JOIN_PROOF, only after a HOST_ID that checked: the player id body
// (player_id.hpp player_id_bytes) sealed with seal_player_id: kMinSealedPlayerIdBytes plus 16 a PC part, at most
// kMaxSealedPlayerIdBytes. The server keeps it until the proof gives the keys, then opens it. Older servers drop it.
struct PlayerId {
  std::vector<std::uint8_t> sealed;
  bool operator==(const PlayerId&) const = default;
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

}  // namespace coop::protocol
