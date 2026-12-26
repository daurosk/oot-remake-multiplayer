#pragma once

// The relay server's rules, with no sockets in them. The ENet loop
// (enet_server.hpp) feeds a Session the connections, packets and clock, and
// carries out what it asks for (send these bytes, drop that connection).
// That keeps every rule here testable without a network.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "coop/net/link_end.hpp"
#include "coop/protocol/codec.hpp"
#include "boss_parts.hpp"
#include "coop/protocol/messages.hpp"
#include "coop/protocol/spawn_guard.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/path_probe.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "ban_list.hpp"
#include "known_players.hpp"
#include "heroes_villains.hpp"
#include "player_id.hpp"
#include "world.hpp"

namespace coop::protocol {
struct JoinCheck;  // coop/protocol/mod_world.hpp (kept out of this header: its World is not the server's)
}

namespace coop::server {

// The transport's own number for a connection, never reused while it lives.
using ConnectionId = std::uint32_t;
// Split screen's extra local players (docs/protocol.md, "Local players") are
// players of the session without a transport connection of their own; the
// session numbers them from here (a transport id this high is refused).
inline constexpr ConnectionId kLocalPlayerIds = 0xF000'0000u;

// MOD_DATA values by mod id and key, and the most keys of one player that can wait for its send budget: every key it
// keeps now plus every key the others still have of it (Session::on_mod_data).
using ModDataValues = std::map<std::string, std::map<std::string, std::vector<std::uint8_t>>>;
inline constexpr std::size_t kMaxModDataHeld = 2 * protocol::kMaxModDataMods * protocol::kMaxModDataKeysPerMod;

// An IPv4 address or a range of them ("25.1.2.3", "25.0.0.0/8"), as numbers
// with the first dotted part highest. For --allow.
struct AddressRange {
  std::uint32_t first = 0;
  std::uint8_t prefix = 32;  // 0 to 32 leading bits that must match
  bool contains(std::uint32_t ipv4) const;
  bool operator==(const AddressRange&) const = default;
};

// "a.b.c.d" or "a.b.c.d/N"; nothing for anything else (names, IPv6).
std::optional<AddressRange> parse_address_range(std::string_view text);

// ENet's address number (the four bytes as they came, in memory order) as a
// number with the first dotted part highest.
std::uint32_t ipv4_of(std::uint32_t enet_host);

// A private network address (first dotted part highest): 10/8, 172.16/12,
// 192.168/16 or link-local 169.254/16. Not 127/8: a relay's and a join
// helper's connections come from there, for players from anywhere.
bool is_same_network(std::uint32_t ipv4);
// The same rule for an IPv6 address (its 16 bytes in network order): unique
// local fc00::/7, link-local fe80::/10, and an IPv4-mapped one (::ffff:a.b.c.d)
// by is_same_network. Not ::1 or ::ffff:127.x.y.z (as 127/8 above), and not an
// IPv4-compatible or NAT64 one. ENet here speaks IPv4 only, so every peer goes
// through is_same_network today; this keeps the rule whole for an IPv6 path.
bool is_same_network_ipv6(const std::array<std::uint8_t, 16>& address);

// Players a server takes unless told otherwise (coop_server --max-players).
inline constexpr std::uint8_t kDefaultMaxPlayers = 16;

// design-perma-ban-0144 Phase 2: the official game's newcomers door (SessionConfig::newcomers; /newcomers on|off|auto).
enum class NewcomersDoor : std::uint8_t {
  open,         // everyone (who is not banned)
  closed,       // only regulars: kRegularMinutes played here on an earlier day
  auto_close,   // open, closed for a while after newcomers were banned (the default)
};

struct SessionConfig {
  // The game build every player must run. Empty: the first player to join
  // decides it, and it is forgotten again when the session empties.
  std::string game_build_id;
  std::uint16_t tick_rate = 60;
  std::uint64_t hello_timeout_us = 10'000'000;    // connect to HELLO
  // The join password (coop_server --password): a player must answer the
  // JOIN_CHALLENGE with HMAC-SHA256 of it over that connection's nonce and
  // both key shares; the traffic keys come from it too. Required: empty, every
  // HELLO is refused (there is no plain way in, docs/protocol.md).
  std::string join_password;
  // Most players at once (coop_server --max-players), 1 to protocol::kMaxPlayers;
  // one more is told the server is full. 4 until the game's side (puppets,
  // HUD, tables) takes 16; the protocol already does.
  std::uint8_t max_players = kDefaultMaxPlayers;
  // Interest (16 players, docs/protocol.md "Who gets which stream"): each
  // PLAYER_SAMPLE and PLAYER_POSE goes to a player by where the two are.
  // "Same scene" here is the same PLACE in either era (Graveyard_Child and
  // Graveyard_Adult: each draws the other's puppet; row 221).
  // Same scene within near_distance (game units), or either place unknown:
  // all of them. Same scene, farther: every far_pose_every-th pose (samples
  // all: they are small). Another scene: every other_scene_sample_every-th
  // sample (the player list, markers) and no poses (nothing to draw).
  float near_distance = 2000.0f;
  std::uint8_t far_pose_every = 3;
  std::uint8_t other_scene_sample_every = 6;
  // Steam guest links (design-steam-relay-0144 phase 5, design-direct-links-0142 r4): two guests who both joined
  // through the host's Steam link (set_steam_member named their 127.0.0.1 ports) and are in one place are offered a
  // link of their own for PLAYER_SAMPLE, PLAYER_POSE and NAVI_SAMPLE (PEER_OFFER: a Steam member id, never an
  // address). Nobody else is ever offered one; public and official games too (Addendum 0151). Off: no offer.
  bool steam_links = true;
  // Steam ways phase 2 (design-direct-connection-0144 4.4 "Reconnect"): a player with a Steam way whose connection was
  // LOST (timed out, not left, kicked or banned) stays EXPECTed by the host's helper this long, so its game can join
  // again over the Steam way (an ordinary join from the helper's port: password, bans). 0: FORGET at once.
  std::uint64_t steam_rejoin_hold_us = 60'000'000;
  // Most PLAYER_POSE bytes a second the server sends everyone together (the
  // host's upload), shared evenly by the players; past a player's share its
  // poses wait for the next one. 0: no cap.
  std::uint32_t pose_upload_bytes_per_second = 0;
  // PvP (coop_server --pvp): players hurt each other. The host may change it
  // in the session (PVP_MODE); every player gets the server's value.
  bool pvp = false;
  // Wait for the party (docs/party-wait.md): the host's setting at its start; the host may change it in the session
  // (PARTY_WAIT_MODE). Off by default.
  bool party_wait = false;
  // Down but not out (coop_server --dbno; docs/protocol.md "Down but not
  // out"): a player at no hearts is downed and can be revived. On unless the
  // server or the host turns it off; every player gets the value at join.
  protocol::DbnoMode dbno{};
  // Difficulty (coop_server --difficulty; the host's choice when it made the lobby, HosCoopHostOptions): in force
  // from the first player on, and again whenever the session empties. The host may change it in the session
  // (DIFFICULTY). Default: automatic, by the number of players.
  protocol::DifficultyChoice difficulty{};
  // Guessing the join password: an address that sends max_wrong_passwords
  // wrong proofs within wrong_password_window_us is closed at connect for
  // wrong_password_block_us (counted in password_blocked). 0: no limit.
  std::uint32_t max_wrong_passwords = 5;
  std::uint64_t wrong_password_window_us = 60'000'000;
  std::uint64_t wrong_password_block_us = 60'000'000;
  // Host approval (coop_server --approve-joins; docs/protocol.md "Host
  // approval"): a joiner who gave the right join password is held, not yet a
  // player, and the host is asked (JOIN_KNOCK) until it answers (JOIN_ALLOW)
  // or approve_wait_us pass. The first player in (the host) and a rejoin with
  // its token are never held, nor is a player key the host said to remember.
  // At most max_held_joins wait at once; one more is told the server is full.
  // Off: everyone with the password joins at once, as before.
  bool approve_joins = false;
  // An always-on server with no hosting game (coop_server --dedicated, docs/official-game.md): the player who hosts
  // the session's progress (the first in, then join order) gets no host powers: no kick, ban or mute, no join
  // answers, no PvP, down-but-not-out or difficulty change. Moderation is the console's (admin) alone; the session
  // keeps the server's settings. (MOD_SETTINGS stay the save host's: they belong to the save's mods.)
  bool dedicated = false;
  // A public game (HostServiceConfig::public_game: anyone joins from the room list, relay only;
  // fix-public-kick-ban-0144): a joiner without a player key is refused (no_player_key: nothing to ban it by), and a
  // kick holds that player's key, relay source and address out for kick_hold_us instead of letting it straight back.
  bool public_game = false;
  std::uint64_t kick_hold_us = 600'000'000;
  // fix-public-automod-0144, public and dedicated games only (nobody may be there to kick): a player whose game sends
  // auto_kick_refusals messages the server refuses as no honest game sends them (Session::note_refused: a spawn the
  // spawn guard refuses as impossible, a host-only message from a guest; never one only over its rate or live cap,
  // fix-autokick-honest-world-changes-0151) within auto_kick_window_us, or that changes its MOD_LIST
  // mid-game, is kicked by the server (held out as any public kick). 0: off.
  std::uint32_t auto_kick_refusals = 20;
  std::uint64_t auto_kick_window_us = 60'000'000;
  // design-bot-flood-0144, public and dedicated games only (Session::join_guard): the join guard for new players (not
  // known_players->known). Most games from one network source (relay tag, else address) in at once, and let in within
  // a minute; most new players let in within new_join_window_us; new players of flood_sources different sources
  // turned away by that pace within the window start slow mode for slow_mode_us (one new player a window, half the
  // seats at most). 0: that rule is off.
  std::uint32_t seats_per_source = 3;
  std::uint32_t new_joins_per_minute = 6;
  std::uint64_t new_join_window_us = 60'000'000;
  std::uint32_t flood_sources = 20;   // (a full server's 16 players coming back at once are no flood)
  std::uint64_t slow_mode_us = 600'000'000;
  // A /votekick voice counts once its game is known here or has been in this long (fresh bots cannot vote players out).
  std::uint64_t vote_min_in_us = 300'000'000;
  // Idle seats, public and dedicated games only: when the game is full and somebody could come in, the new player who
  // has done nothing the longest (Connection::active_at), at least this long, gives up the seat. 0: off.
  std::uint64_t idle_seat_us = 600'000'000;
  // design-perma-ban-0144: the host's id (coop-host-key.txt): HOST_ID goes to every joining game, which then proves
  // its player id (PLAYER_ID); the ban list's network and Steam ids are hashed with it. None: no HOST_ID (games join
  // with their raw key, as with an older host) and the list's hashes use a key for this run only.
  std::shared_ptr<const HostIdentity> host_identity;
  // The host's kept ban list (coop-banlist.txt; its owner writes it when version() moves), in force from the start
  // and kept when the session empties. None: one for this run only. Names are never kept (one is easy to change, and
  // someone else may have it).
  std::shared_ptr<BanList> ban_list;
  // design-perma-ban-0144 Phase 2: the players this host knows (coop-known.txt; its owner writes it when version()
  // moves). Every known_minute_us a joined player with a proven player id (not on the host's own PC) plays here counts
  // a minute. None: one for this run only.
  std::shared_ptr<KnownPlayers> known_players;
  std::uint64_t known_minute_us = 60'000'000;
  // 4.3 step 5: once the list holds a ban, a player the host does not know (kKnownMinutes played here, or let in
  // always) waits for the host's answer, as with approve_joins; an old game (no PLAYER_ID) is never known. The host's
  // "Ask about new players" row (coop_server --no-ask-new-players: off). Only with a host_identity (else no
  // game proves an id and nobody could be known); never on a dedicated server (nobody to ask: the newcomers door).
  bool ask_new_players = true;
  // A dedicated server's newcomers door (docs/official-game.md): closed lets in only regulars; auto_close closes it for
  // newcomers_close_us once newcomers_bans newcomers were banned from the console within newcomers_window_us (vote-
  // kicks and the server's own kicks never count: a cheater could make those), twice as long each time that day, at
  // most newcomers_close_max_us. With a ban kept, a dedicated server refuses an old game (it cannot prove who it is).
  NewcomersDoor newcomers = NewcomersDoor::auto_close;
  std::uint32_t newcomers_bans = 2;
  std::uint64_t newcomers_window_us = 3'600'000'000;
  std::uint64_t newcomers_close_us = 3'600'000'000;
  std::uint64_t newcomers_close_max_us = 28'800'000'000;
  // This PC's id parts under host_identity (coop::net::this_pc().parts_for): a game proving one of them is the host's
  // own (never matched or written down; review 12-17: never "the first in" or "from 127.0.0.1"). Empty: not known.
  std::vector<protocol::PcPart> own_pc;
  // Today in days since 1970 (ban dates, a network's 30 days). Unset: the system clock (UTC).
  std::function<std::int32_t()> today;
  // Players on the host's own network join without the password
  // (docs/protocol.md "Same network"): a proof with the same-network key
  // (protocol::kSameNetworkPassword) is taken from a private address only
  // (is_same_network). Off: everyone needs the join password, as before.
  bool same_network_open = false;
  // Most split-screen seats (LOCAL_JOIN) one game that does not host may add (HostService::start: 1 in a public
  // game, so a stranger cannot fill the room; audit-join-access-0144); on a dedicated server every game is such a
  // game. The host's own game adds as many as the room holds. Empty: no cap (a private game, as before).
  std::optional<std::uint8_t> max_guest_seats;
  // How long a held joiner waits for the host's answer: 10 min (kMaxKnockWaitSeconds), so a host in a cutscene, the
  // opening or a load still gets to answer (it was 60 s; design-host-approval-unanswered).
  std::uint64_t approve_wait_us = 600'000'000;
  std::size_t max_held_joins = 8;
  // Seed gate (docs/seed-gate.md): a joiner is let in only when the randomizer seeds its HELLO names
  // are the host's exactly (coop/protocol/mod_world.hpp join_check); any other is refused with wrong_world and what
  // the host plays. Checked after the password, before host approval; never for the first player in (it hosts).
  // While the host's own seed is not checked yet (its MOD_LIST has not come, or its hashes are still zero) the
  // joiner waits, not a player, up to world_wait_us; then it is refused with world_not_ready. Off: everyone with
  // the password joins whatever it plays (the tests that are not about mods).
  bool seed_gate = true;
  std::uint64_t world_wait_us = 30'000'000;
  // Mods gate (public games: HostService sets it with public_game; design-mods-match-host-0144): a player whose
  // needed-alike mods (MOD_LIST against the host's, coop/protocol/mod_world.hpp mod_diffs: a mod missing, more,
  // another version or other files) still differ mods_grace_us after they were first seen to differ is refused with
  // mods_differ and closed. The grace lets its game match the host by itself (coop_match_host.h: 5 s notice, restart,
  // join again). Never the host; a split-screen seat goes with its game. Off: players are only told (private games).
  bool mods_gate = false;
  std::uint64_t mods_grace_us = 20'000'000;
  std::uint64_t silence_timeout_us = 10'000'000;  // nothing heard from a player
  // design-player-left-hold-0153: a dropped player's number and Heroes vs Villains place wait this long for its rejoin
  // (as long as the others' chats wait with "X left"). 0: free at once.
  std::uint64_t seat_hold_us = net::kSeatHoldMs * 1000;
  // fix-net-stall-drop-0143: the same for a player whose game says it is loading (status::loading): a load may hold
  // its game's network thread, so it gets 30 s (the transport's time-out follows: transport_timeout_ms).
  std::uint64_t silence_loading_timeout_us = 30'000'000;
  // A scene whose last player dropped (timed out, or its connection replaced by a rejoin) keeps its breaks, cut grass
  // and kills this long: an auto-rejoin keeps the same game in the same room (5 tries over ~65 s after its own drop is
  // seen), so its rooms are not loaded anew. A plain Leave forgets at once. 0: forgotten at once, as a leave.
  std::uint64_t drop_keep_us = 120'000'000;
  std::uint64_t ping_interval_us = 250'000;
  // A refused connection the transport has not closed this long after the
  // REFUSED is dropped again, however much it still sends.
  std::uint64_t refused_grace_us = 10'000'000;
  // Most messages a player may send a second, with bursts of up to twice
  // that; the rest are dropped and counted, so one player cannot flood the
  // others through the relay. Reliable is channels 0 to 2 (PING included),
  // unreliable 3 and 4. The protocol's own rates (60 samples and a few other
  // messages a second) stay well under them.
  std::uint32_t reliable_per_second = 60;
  // A player's reliable messages (channels 0 to 2, not PING) over its rate wait in order and are handled as its
  // budget refills, at most this many; past that they are dropped and counted (rate_limited). Before, every one over
  // the rate was dropped: ENet had acknowledged it, so its sender never sent it again, and a flag, a kill, a break
  // or a hand-over answer was lost for good (report 138's host: 137 in one 4-player session).
  std::size_t reliable_queue_max = 4096;
  // And at most this many bytes of them (a message may be up to 64 KiB): past it, dropped and counted the same way.
  std::size_t reliable_queue_bytes_max = 1u << 20;
  // Row 405 (owner rc7: "the game gets desynced for a little bit then syncs back"; the server dropped 600 messages
  // over this rate): channels 3 and 4 had ONE budget of 240 a second, under the protocol's own need. A player's
  // stream (channel 3) alone sends up to ~430 a second: PLAYER_SAMPLE up to 71 (SamplerSettings::min_gap_us 14 ms),
  // PLAYER_POSE 30 sends x (the body, each held piece, our Navi: up to 8 messages a send, coop_pose.cpp
  // TakeOutgoing), PLAYER_INPUT ~60, NAVI_SAMPLE 30, NAVI_STATE 2 (30 while she is on a player), rides and lifts. The objects a game owns (channel 4) send 20
  // a second each while they change (Sync/WorldSync kSampleEveryUs/kMoveEveryUs 50 ms) and 1 a second when still:
  // a fight or a crowded village is several hundred. Over the shared budget the server dropped whichever came next,
  // the puppet's samples and poses included: a gap, then a catch-up jump. Now each channel has its own budget with
  // room over that need, so objects never take the player stream's and neither is cut at the protocol's rate. The
  // byte rate (bytes_per_second, below) stays the flood guard: a flood of messages is held there.
  std::uint32_t unreliable_per_second = 600;          // channel 3 (player samples, poses, input)
  std::uint32_t object_samples_per_second = 1200;     // channel 4 (object samples, world moves, platforms)
  // Report 138 (4): after the host's save load (FLAG_RESET) a guest's FLAG_SET still in flight, sent before that
  // guest's game had the reset, put its old values back (a guest's MaxLife 16 over the save's 12, a boss beaten
  // again). design-reset-fence-seq-0144: a guest's change to a flag the reset set is refused (unless it is the
  // reset's own value or a count change) until that guest's game sends the reset's load number back (FLAG_LOAD);
  // this is only the longest wait for a FLAG_LOAD that never comes (= silence_timeout_us: a guest silent that long is
  // dropped anyway). 0: off (no fence at all).
  std::uint64_t reset_fence_us = 10'000'000;
  // design-boss-copies-0152 P5: OBJECT_POSE (channel 4) has a budget of its own, so a boss's bones never take the
  // object samples': messages a second, and the bytes a second one owner's bones may take of this server's upload, all
  // receivers together (the owner's game sizes its stream by them: CoopBossBones::kRelayBytes). A pose over it is left
  // out whole.
  std::uint32_t object_poses_per_second = 400;
  std::uint32_t object_pose_relay_bytes_per_second = 180'000;
  // VOICE_FRAME (channel 5) has a budget of its own, so talking never takes
  // the poses' and samples' messages: 50 frames a second, bursts of twice.
  std::uint32_t voice_per_second = 60;
  // fix-scene-relay-order-0143: LINK_SOUND, LINK_EFFECT and EMOTE (channel 1, 20 a second each at most from a game,
  // coop_link_sound.h kSendPerSecond) have a budget of their own, with bursts of twice. They never wait in the
  // reliable queue (a late sound is not played: kHeardStaleMs) and never take the flags', kills' and hand-over answers'
  // budget: over theirs they are dropped and counted (rate_limited). Their bytes leave the reliable ones a quarter
  // second of the byte rate, as the unreliable channels do.
  std::uint32_t cosmetic_per_second = 60;
  // fix-scene-relay-order-0143: DUNGEON_EVENT and SWITCH_STATE are relayed to the players in their scene and never
  // kept. A player whose game was still loading that scene (its first PLAYER_SAMPLE there not in yet) is told the ones
  // relayed this long before it came, once. 0: off. At most scene_relay_kept_max are kept, all scenes together.
  std::uint64_t scene_relay_late_us = 1'000'000;
  std::size_t scene_relay_kept_max = 64;
  // Most message bytes a player may send a second, both kinds together, with
  // bursts of up to twice that. The message counts alone let a player relay
  // 300 messages of up to 64 KB a second (19 MB/s) to every other player; the
  // protocol's own traffic is a few tens of KB a second. FLAG_SNAPSHOT is not
  // counted: it goes to the server only and max_flags bounds it. The
  // unreliable channels leave a quarter second of it for the reliable ones.
  std::uint32_t bytes_per_second = 1u << 20;
  // Only addresses in these ranges may connect (coop_server --allow); empty:
  // any address. A connection from elsewhere is closed at once and counted
  // in not_allowed.
  std::vector<AddressRange> allowed;
  // Most connections one address may hold that have not sent HELLO yet, so
  // one machine cannot fill every transport slot with silent connections.
  // One more is refused at once (see connected). 0: no limit.
  std::size_t max_half_open_per_address = 4;
  // Most keys (named and key64) the server's flag table holds, so a host cannot
  // grow it without end. Values past it are still relayed but not kept (and
  // so not in a joiner's snapshot); each such entry is counted in
  // flag_table_full. 262,144 is 73 snapshot parts, far past OoT's flags.
  // 0 keeps nothing; more than 65535 parts' worth counts as 65535 parts.
  std::size_t max_flags = 262'144;
  // A HELLO whose name a player already holds takes that player's place
  // (rejoin after a drop or crash) only when its connection showed that
  // player's rejoin token (REJOIN_CLAIM), it comes from the same address and
  // the old player has sent nothing for this long; otherwise it is refused as
  // name taken. The server pings every 250 ms and a live build answers, so a
  // live player is never this quiet. Without the token nobody takes over, so
  // two players behind one address cannot push each other out by name.
  // 0: never take over.
  std::uint64_t rejoin_stale_us = 1'000'000;
  // A restarted game has lost its rejoin token. It takes its old place without
  // one when it shows the old player's player key, from the same address, and
  // the old one has been quiet this long (more than rejoin_stale_us: a second
  // game on the same PC with the same coop.ini shares key and address, but a
  // live game is never this quiet, while a restart takes far longer).
  // 0: only the token takes over.
  std::uint64_t rejoin_key_stale_us = 3'000'000;
  // Most shared objects (enemies, projectiles) the server keeps track of.
  // Objects past it are not owned by anyone and nothing about them is
  // relayed; each one turned away is counted in object_table_full.
  std::size_t max_objects = 4096;

  // Enemy ownership (docs/objects.md "Enemies"). Distances in metres, between
  // a player's last PLAYER_SAMPLE position and the object's last relayed one.
  // Out of a fight an object moves to a player who is within handover_near_m
  // of it and at least handover_margin_m nearer than its owner, when the
  // owner is over handover_owner_far_m away or that player is within
  // handover_chase_m (the enemy chases the near one, and only its owner's
  // game moves it right), for handover_hold_us in a row and not within
  // handover_cooldown_us of the last change.
  float handover_near_m = 30.0f;
  float handover_margin_m = 10.0f;
  float handover_owner_far_m = 40.0f;
  float handover_chase_m = 20.0f;
  std::uint64_t handover_hold_us = 3'000'000;
  std::uint64_t handover_cooldown_us = 5'000'000;
  // ai-stuns: a stun on a copy (DAMAGE of 0 for a plain enemy) waits only this long after the last change, not
  // handover_cooldown_us: the stun is the stunner's own act and is sent once, so one refused right after a turn or a
  // chase change left the stunner's copy stunned while the owner's enemy kept attacking (geno-polish-ai). A stun
  // cannot shuttle: a copy that shows its owner's stun never asks, so a new ask needs a new stun.
  std::uint64_t stun_handover_cooldown_us = 1'000'000;
  // fix-boss-sync-0144 (issues 150, 437): a boss stun by a copy that a passing term refused (this cooldown, another
  // ask still pending; not an unfit stunner's) is asked again once that term ends, for this long after the
  // stun. Before, it was dropped: the stunner's boss lay stunned (Gohma's eye open, King Dodongo 'Down' after his
  // bomb) while the owner's went on moving, and only the owner could hurt it. Not asked again once the owner's boss
  // shows a stun too (both games agree), in its finish, or when it is the stunner's already. Inside the copy's own
  // late window (CoopBossNative kHitLateSteps, 60 steps): its stun's asks are made late as ours. 0: off.
  std::uint64_t boss_stun_retry_us = 1'500'000;
  // design-boss-owner-model-0144 P3 (rule 4, fallback key): a stun by a copy (DAMAGE 0) on any boss or part stays with
  // its owner, whose game replays the stun's own hit record on its boss (the client's ReplayStuns: the game's own Life
  // step takes it, so its own AI runs the weak-point interrupt and chance time, every copy follows its verbs). No
  // stun hand-over, so nothing to retry (boss_stun_retry_us unused). False: the way back (the stunner gets the boss,
  // except rows with TurnRule::stun_stays).
  bool boss_stun_to_owner = true;
  // design-boss-sync-plus-0151 E1 (one fight owner, hits replayed): a steered boss (TurnRule::steered: Gohma, King
  // Dodongo, Barinade, Volvagia, Ganon) stays with the player who fights it first also for a stun by a copy WITHOUT a
  // hit record (an older game, a weak-point hit that moved no hit id). Its DAMAGE 0 still goes to the owner; there is
  // nothing to replay, so that one stun is lost, but the hand-over it used to make gave the stunner a boss mid-move in
  // another game's state (the owner's 'broken boss' of rc-0151-2). The leave, pause, down and death hand-overs and
  // Twinrova's and Bongo Bongo's turns are untouched.
  // design-boss-takeover-stuck-0153 P1: with boss_one_owner the same holds for EVERY boss and mini-boss once its fight
  // began (Object::one_owner_fight): a Lizalfos or a Flare Dancer no longer goes to whoever stuns its copy. Before its
  // fight began (or once it ended or stood still for the fight's hold) such a stun still hands an unsteered one over.
  // false (LICHII_COOP_BOSS_STUN_HANDOVER=1 in the host's environment): the way back for all of them (review-0144-ca:
  // such a stun hands the boss to the stunner).
  bool boss_steered_stun_stays = true;
  // Issue 101: a game that is not the owner says its copy chases its own
  // Link (OBJECT_PRESENT flag targeting). Its game is the only one whose
  // enemy moves right, so out of a fight the object goes to that player once
  // it has said so for handover_chased_us, wherever the owner's enemy
  // stands. The owner saying the same is a fight, which keeps it.
  std::uint64_t handover_chased_us = 500'000;
  // Player report 37 (Revirie's 0.11.0 log: an Octorok went P2, P3, P2, P3 ... 42 times, some
  // within 10 s): an object is not handed back to the player who just gave it up (a chase, the
  // near-player rule or a hit) until this long after the change. A frozen owner, a group's root,
  // a fish and a boss follow their own rules. 0: off.
  std::uint64_t handover_back_us = 15'000'000;
  // design-boss-softlocks-0144 4a: how long a boss row 303 gave to an unready finder stays there, its intro running
  // in that game, against the unready rule (which would hand her back to a ready game on the next tick). 0: off.
  std::uint64_t boss_finder_intro_us = 30'000'000;
  // Issue 151 (fishing-3): a fish (an object some game listed in FISH_LURE)
  // goes to the game whose lure is nearest it, not by the distance rule and
  // never held by a fight lock. Its owner keeps it while the fish is hooked,
  // and while no other lure is fish_lure_margin_m nearer (or drawn when the
  // owner's is not, and is not fish_lure_margin_m farther). A better lure
  // must stay better for fish_lure_hold_us, and not within
  // fish_lure_cooldown_us of the last change. A list older than
  // fish_lure_stale_us counts as no lure; the owner's hooked fish is kept on
  // its list for fish_hooked_stale_us, and while its game stands still.
  // Only the owner's hooked counts.
  float fish_lure_margin_m = 1.0f;
  std::uint64_t fish_lure_hold_us = 300'000;
  std::uint64_t fish_lure_cooldown_us = 1'000'000;
  std::uint64_t fish_lure_stale_us = 2'500'000;
  std::uint64_t fish_hooked_stale_us = 10'000'000;
  // How long the owner has to answer HANDOVER_ASK with its state before the
  // server moves the object with the last sample it relayed.
  std::uint64_t handover_answer_us = 500'000;
  // An object is in a fight this long after its life changed, its owner
  // said it is fighting or targeting, or a DAMAGE for it was passed on.
  std::uint64_t fight_lock_us = 12'000'000;
  std::uint64_t boss_fight_lock_us = 60'000'000;
  // Issue 150: a DAMAGE on a boss (or a part of one) from a player who does
  // not own it hands the boss to that player, at most this often. The hit's
  // effect (Gohma's stun when the eye is hit) happens in the hitter's game,
  // and only the owner's game runs the boss right (the other copies follow
  // its pose), and the boss then turns on that player. 0: off.
  std::uint64_t boss_hitter_cooldown_us = 8'000'000;
  // gohma-sync (issue 150, Alex's play-test 2026-11-12): only a stun (a
  // DAMAGE of 0: the stun is in the hitter's game alone) hands a boss over.
  // A hit that takes life is passed to the owner and the boss stays: every
  // hand-over ran the new owner's AI from a copy whose phase, eye guard and
  // height never matched the owner's, which is what the players saw. true:
  // a hit that takes life hands it over too, as before.
  bool boss_hit_handover = false;
  // ... and only when its owner has not hit it itself for this long (a life
  // drop in the owner's samples with no DAMAGE passed on just before), so
  // two players hitting in turn do not bounce it (each hand-over can jump a
  // phase: the state carries only place, turn, animation and life).
  std::uint64_t boss_owner_hit_hold_us = 6'000'000;
  // Issue 150: the boss's AI fights only its owner's Link. A fit player
  // within boss_near_m of a boss (its root) and boss_near_margin_m nearer it
  // than its owner, for boss_near_hold_us in a row, takes it while it is in
  // its fight (out of one the plain distance rule applies): then the boss
  // turns on the near one. Not while its owner hits it
  // (boss_owner_hit_hold_us) and not within boss_hitter_cooldown_us of the
  // last change. boss_near_hold_us 0: off, the default since gohma-sync
  // (issue 150: each move jumps the boss's phase; 4'000'000 was the old one).
  float boss_near_m = 15.0f;
  float boss_near_margin_m = 4.0f;
  std::uint64_t boss_near_hold_us = 0;
  // Issue 150 (lane-2 NEXT2-54): after a boss's event in its owner's game (Gohma's find, 'C01'..'C03') her fight
  // has begun there, but no hit marks it yet. For this long after the event no near player or chase asks her away
  // (another game's copy ran its own AI through the event and is still in her ceiling wait); her first attack's end
  // passes her on by a turn. 0: off.
  std::uint64_t boss_after_event_hold_us = 15'000'000;
  // Boss turns (every player fights the boss): its AI fights only its
  // owner's Link, so in a fight the boss takes turns. Once one owner has had
  // it boss_turn_us (from the fight's start or the last change of owner), it
  // goes to the next fit player by player number, round and round, who has it
  // loaded, has played its intro and stands within boss_turn_m of it. Only at
  // a calm moment: no hit on it for boss_turn_quiet_us (none passed on, and
  // not the owner's own, boss_owner_hit_hold_us), its life above 0, and its
  // owner's animation no death and no cutscene. 0: off.
  // Every attack (2026-11-21, "constantly changing its target between attacks"): the attack-end edge below
  // decides; boss_turn_us is only the least time with one owner, so a quick combo is not split.
  std::uint64_t boss_turn_us = 4'000'000;
  std::uint64_t boss_turn_quiet_us = 3'000'000;
  float boss_turn_m = 40.0f;
  // A plain enemy takes turns too (#308), among the players near it (enemy_turn_m): the same rule as a boss's, only
  // for the kinds the hook lists with object_presence::takes_turns (the big melee kinds: Moblin, Lizalfos, Dinolfos,
  // Stalfos, Like Like, Iron Knuckle; coop_objects_sync.h TurnsAsEnemy), so any other plain enemy keeps the player it
  // fights. Report 138's shuttle (a turn at each attack's end walked it to the other player and back) is held by
  // caps: at most one move per enemy per enemy_turn_gap_us (counted from its last change of owner or its fight's
  // start), never mid-attack, only when its owner and the next player are both up and within enemy_turn_m of it
  // (2 fit players near; solo and a lone player in range never turn), and a turn goes to the near player who owns
  // the fewest fighting enemies, only if that player owns fewer than the owner does (balance: a pack spreads, two
  // players with one Moblin each keep theirs). false: no plain enemy turns.
  bool enemy_turns = true;
  float enemy_turn_m = 12.0f;
  std::uint64_t enemy_turn_gap_us = 15'000'000;
  // ...and only right at the end of the boss's own attack (boss-turns-0119): its owner's samples say an attack
  // ran (object_state::attacking, the hook's addr::InAttackSequence: after a reaction it stays on until the
  // boss's own next attack ends) and the latest one says it ended, within boss_turn_edge_us. An owner whose
  // samples read no attacks (no attack_read: an older build) keeps its boss, as before the turns. A boss in a
  // phase with no attack (Phantom Ganon in his paintings, Gohma on the ceiling) is never handed over there.
  std::uint64_t boss_turn_edge_us = 1'000'000;
  // design-boss-part-targets S2: the per-boss turn table (boss_turns.hpp turn_rule). A boss root's turns (next_turn) and
  // an own part's rotation (boss_parts.hpp, its root's row) read it. false: the default row for every boss (one attack
  // end, boss_turn_us, no part edges): the way back if a row's number is wrong.
  bool boss_turn_table = true;
  // design-boss-owner-model-0144 P1a (rule 1): one owner per boss for the whole fight. A boss root takes no turns
  // (next_turn), an own part never rotates or evens out (boss_parts.hpp), and the grab, near, pre-battle finder,
  // unready and hitter rules act only before its fight began (the first pick: Object::one_owner_fight). It changes
  // hands only when its owner is unfit (down, dead, paused, in a cutscene of its own, loading) or gone, and an unfit
  // owner whose game still runs it keeps it through a busy window (an attack, a roll, a stun; capped by
  // attack_hold_max_us, boss_roll_hold_max_us, boss_stun_hold_max_us: keeps_busy). A stun by a copy still hands it
  // over until phase 3 (logged 'stun exception'). false (coop_server --boss-one-owner off): turns and rotations as
  // before.
  bool boss_one_owner = true;
  // design-boss-owner-model-0144 P4 (rule 5): a boss's own parts (object_group::own_owner: Morpha's tentacles, Bongo
  // Bongo's hands, Barinade's parts, Twinrova's sisters) follow their root's owner as its plain parts do, so one game
  // runs the whole boss; a part mid-attack (a grab, a slam) ends it first, and one the root's owner has not loaded
  // keeps part_owner's first pick and owner-unfit rules. false (coop_server --boss-parts-follow-root off): a player of
  // their own (part_owner), as before.
  bool boss_parts_follow_root = true;
  // Never mid-attack (enemy survey, 2026-11-21): while an enemy's owner says its attack runs, no rule but a turn
  // (which waits for the attack's end) and an unfit owner moves it: not a nearer player, not a chase, not the
  // near rule. A grab or hold (Like Like, Redead, Wallmaster, Floormaster, Dead Hand, a Bubble) stays on the
  // player it holds until it lets go. Capped at this long from the attack's start, so an enemy that keeps
  // saying "attacking" is not held for good. 0: off.
  std::uint64_t attack_hold_max_us = 8'000'000;
  // Row 361 (King Dodongo rolling forever in the lava pit, 3 players): a boss whose owner's samples show a roll
  // (anim::IsRoll) stays with an owner whose game still runs it (downed or dead; not loading, not paused, not held
  // in a cutscene of its own, not gone) until the roll ends, for at most this long from the roll's start. Handed over
  // mid-roll, the new owner's AI chose again from where he was (row 325's re-choice) and rolled toward its own Link,
  // across the pit; his roll downs Links, so an owner going down mid-roll was the common way in, and with more
  // players more often. An owner that cannot keep it (loading, paused, cutscene, gone) hands it over at once: the
  // new owner's roll goes on to the carried target place (hook: CoopBrainState, MadeOurs::roll_on). 0: off.
  std::uint64_t boss_roll_hold_max_us = 15'000'000;
  // fix-kd-down-stall-0144 (rows 1114 1116 1138 1139: King Dodongo 'Down' 25 s at one life, nobody's hit taking
  // any): the same for a boss whose owner's samples show its stun (anim::IsStun: his 'Down' after a bomb, Big Octo's
  // 'Stun_*'). Its stun and chance time are its owner's own AI's interrupt and end there on its own counter (King
  // Dodongo: 180 frames, 130 after the first hit, +120; DungeonBossCommonParam ChanceTimeParameters); handed over, the
  // new owner's AI never ran it: no chance time (no hit takes life), nothing ends it (the hook's re-choice does).
  // Kept with an owner whose game still runs it (downed or dead; not loading, not paused, not held in a cutscene of
  // its own, not gone) until the stun ends, for at most this long from its start. 0: off.
  std::uint64_t boss_stun_hold_max_us = 12'000'000;
  // Row 149 (King Dodongo rolling forever): a boss (a group's root) whose
  // owner's samples keep one animation, one action verb and one life this
  // long is stuck in that move. Its owner's game re-chooses after about 25 s
  // (CoopBossNative::Table::kStallSteps); if it still holds the move, the
  // fight lock is freed and not renewed by its samples until the move
  // changes, so the rules out of a fight (a copy chasing its Link, the near
  // player) can hand it to a game whose AI then chooses from its own body.
  // A hit that takes life is a change. 0: off.
  std::uint64_t boss_stall_us = 40'000'000;
  // Row 149: a group member first listed this recently takes its root's owner
  // at once when the group link comes (no hand-over ask): a boss's part made
  // in every game (King Dodongo's roll centre, made anew for each roll) was
  // first owned by whichever game listed it first, and ran in the boss
  // owner's game as that game's copy until the ask was answered. 0: off.
  std::uint64_t part_fresh_us = 3'000'000;
  // An owner paused or dead this long (or loading at all) loses its objects
  // to another player who has them, fight or not.
  std::uint64_t owner_paused_us = 6'000'000;
  std::uint64_t owner_dead_us = 10'000'000;
  // A boss, or any enemy in its fight, leaves an owner who died at once and one paused this long: its AI fights
  // only its owner's Link, and a dead or paused one is nobody to fight (it stood idle until owner_dead_us). It goes
  // to a player up and playing (best_other, fit only); a downed owner already loses it at once (dbno).
  std::uint64_t fight_owner_dead_us = 0;
  std::uint64_t fight_owner_paused_us = 2'000'000;
  // A boss leaves an owner in a cutscene of its own game this long (an item get, Navi's talk, a late intro of its
  // own): the boss's AI stands in the owner's event, so it stood still on every screen. Never while the boss itself
  // plays an event, its death or is at life 0 (its own intro, phase change or death: every game is in that one), and
  // only to a game up, playing and in no cutscene. 0: off.
  std::uint64_t fight_owner_cutscene_us = 3'000'000;
  // A player position older than this is not used for distances.
  std::uint64_t position_stale_us = 5'000'000;
  // Proximity voice (docs/protocol.md, "Voice"): VOICE_FRAME goes to the
  // players in the sender's scene whose Link is within this of the sender's,
  // in metres; 0: the whole scene. A player whose place is not known (or is
  // stale) hears the whole scene. The games fade a voice out to silence at
  // their own range (default 30 m), so this is a little larger.
  float voice_range_m = 35.0f;
  // At most this many voices reach one player at once (the first to start
  // talking keep it until they stop or are quiet voice_quiet_us); 0: no cap.
  // Bounds the host's upload with 16 players in one room.
  std::uint32_t voice_max_speakers = 4;
  std::uint64_t voice_quiet_us = 400'000;
  // How often tick runs the ownership rules.
  std::uint64_t ownership_check_us = 250'000;
  // Every this often a player's OBJECT_PRESENT is answered with OBJECT_OWNER
  // for all it lists, so a game that forgot its table (a reload of the same
  // scene) learns the owners again. 0: never.
  std::uint64_t owner_refresh_us = 10'000'000;
  // After a (re)start the games come back in whatever order they notice it,
  // and the first to list an object would own it: the others' live actors
  // that they owned before turn into copies all at once, and a game aborted
  // on that (stray, 2026-11-12). So objects first listed within this long
  // of the session's first listing get no owner yet; then each goes to the
  // lowest player number that lists it. With keep-number that gives player
  // 1 (who comes back as 1) back what it owned, which is what stray needed;
  // between other players the lowest number need not be the old owner.
  // 0: off (the first to list owns it at once).
  std::uint64_t owner_hold_us = 2'000'000;
  // A kill (OBJECT_REMOVE, dead) from the owner before the last change is
  // still taken this long after it: the kill was real.
  std::uint64_t late_remove_us = 2'000'000;
  // fix-lost-kill-split-0143: a kill (OBJECT_REMOVE, dead) from a player whose
  // DAMAGE on it was passed on this long before is taken from that game too:
  // its hit killed it there, the owner's game refused or lost it after the
  // resends (the copy's kill claim). Never a boss or a boss part.
  std::uint64_t kill_claim_us = 5'000'000;
  // DAMAGE passed on to the old owner this long before a hand-over is taken
  // off the state the new owner gets, when the old owner's answer lacks it.
  std::uint64_t hit_window_us = 1'000'000;
  // A made enemy its owner no longer lists, with no OBJECT_REMOVE, is let
  // go of after this long.
  std::uint64_t orphan_us = 1'000'000;
  // Called with one line for each join, leave and refusal. May be empty.
  std::function<void(const std::string&)> log;
};

struct SendAction {
  ConnectionId to = 0;
  std::uint8_t channel = 0;
  std::vector<std::uint8_t> bytes;
};

// Close the connection once what was queued for it has gone out. `now` (fix-progress-loss-count-drops-0152): at once
// instead, with nothing more sent to it (no notice either): a link its own game has left for a new one. Left open it
// would send its unacked messages again and again to the socket the new connection uses, and ENet's 2-bit session
// number does not keep more than a few old links apart, so one of them can take the place of a message of the new one.
struct DisconnectAction {
  ConnectionId who = 0;
  bool now = false;
};

// From now on, seal what goes to this connection and open what comes from
// it with these keys (docs/protocol.md "Encrypted traffic"). Comes right
// after the right JOIN_PROOF, before the answer to it.
struct EncryptAction {
  ConnectionId who = 0;
  protocol::TrafficKeys keys;
};

using Action = std::variant<SendAction, DisconnectAction, EncryptAction>;

// What the session refused or ignored, so a bad client shows in the numbers
// instead of in a crash.
// CHAT and WHISPER together, per player: at most kChatLines lines in any kChatWindowUs (design-chat-global-private-0143;
// the games refuse the next with a notice, the server drops one that comes anyway: Stats::chat_limited).
inline constexpr std::size_t kChatLines = 5;
inline constexpr std::uint64_t kChatWindowUs = 5'000'000;
// REPORT_OFFER, per player: one a minute. A game sends one report every 2 minutes at most, but the offer goes only once
// the upload is through, so two may come closer together than that.
inline constexpr std::uint64_t kReportOfferApartUs = 60'000'000;

struct Stats {
  // Packets refused by decode or check_received, by error. unknown_type is
  // here too: such a packet is ignored, as the protocol says.
  std::array<std::uint64_t, static_cast<std::size_t>(protocol::Error::wrong_sender) + 1>
      by_error{};
  std::uint64_t before_welcome = 0;  // anything but HELLO before WELCOME
  std::uint64_t repeated_hello = 0;  // HELLO from a player already in
  std::uint64_t after_refused = 0;   // packets from a connection being closed
  std::uint64_t rate_limited = 0;    // over a player's message rate, dropped
  // Row 405: the same, by player number and message type (HostService says the biggest ones with each 100th).
  std::map<std::pair<std::uint8_t, std::uint16_t>, std::uint64_t> rate_limited_by;
  std::uint64_t rate_deferred = 0;   // reliable ones over a player's rate, kept and handled later (in order)
  std::uint64_t relayed = 0;         // messages passed on (once per message)
  std::uint64_t reset_fenced = 0;    // a guest's flag change refused just after a host's save load (reset_fence_us)
  std::uint64_t reset_fence_answered = 0;  // of those, answered to the sender with the group's value (all of them)
  // design-reset-fence-seq-0144: guests' FLAG_LOAD acks taken; refused (another room's, or a number not given yet);
  // entries let through because the ack did not come within reset_fence_us (an ack lost: read the order, no tuning).
  std::uint64_t load_acks = 0;
  std::uint64_t load_ack_refused = 0;
  std::uint64_t reset_fence_timed_out = 0;
  // design-progress-loss-0152 phase 3: FLAG_DELTAs settled by the host's ack or by the server itself; sent again after
  // that (answered here, never added twice); made before a host save load that set the count (not added); not passed on
  // as the host's table was not in yet (sent again by their player).
  std::uint64_t count_acks = 0;
  std::uint64_t count_repeats = 0;
  std::uint64_t count_fenced = 0;
  std::uint64_t count_early = 0;
  // Proximity voice. Relayed ones count in relayed too.
  std::uint64_t voice_relayed = 0;      // VOICE_FRAME passed on (once per frame)
  std::uint64_t voice_out_of_range = 0; // a listener left out: too far from the speaker
  std::uint64_t voice_unplaced = 0;     // from a player whose scene is not known yet: dropped
  std::uint64_t voice_capped = 0;       // a listener left out: voice_max_speakers others were talking
  // Split screen: extra local players let in and refused, and envelopes
  // (LOCAL_SAMPLE, LOCAL_MESSAGE) for a seat that has no player.
  std::uint64_t local_joined = 0;
  std::uint64_t local_refused = 0;
  std::uint64_t local_no_seat = 0;
  // PvP (docs/protocol.md, "PvP"). Relayed ones count in relayed too.
  std::uint64_t pvp_hits_relayed = 0;   // PVP_HIT passed on to its victim
  std::uint64_t pvp_hits_dropped = 0;   // PVP_HIT while PvP is off, or to nobody
  std::uint64_t party_wait_mode_refused = 0;   // PARTY_WAIT_MODE from a player who does not host
  std::uint64_t pvp_mode_refused = 0;   // PVP_MODE from a player who does not host
  // Down but not out (docs/protocol.md, "Down but not out").
  std::uint64_t dbno_mode_refused = 0;  // DBNO_MODE from a player who does not host
  std::uint64_t dbno_revives_relayed = 0;
  std::uint64_t dbno_revives_dropped = 0;  // mode off, to nobody, or to themselves
  std::uint64_t difficulty_refused = 0;  // DIFFICULTY from a player who does not host
  std::uint64_t mod_settings_refused = 0;  // MOD_SETTINGS from a player who does not host
  std::uint64_t mod_data_relayed = 0;      // MOD_DATA kept and passed on (a change)
  std::uint64_t mod_data_refused = 0;      // MOD_DATA over its limits: a 9th key or a 17th mod (never answered: the game keeps the same limits)
  std::uint64_t mod_data_held = 0;         // MOD_DATA changes kept but relayed later (over the send budget)
  std::uint64_t mod_data_held_most = 0;    // the most keys one player ever had waiting (at most kMaxModDataHeld)
  std::uint64_t race_dropped = 0;          // race mode: world messages neither relayed nor sent
  // Seed gate (SessionConfig::seed_gate).
  std::uint64_t world_refused = 0;     // joiners refused: their randomizer seed is not the host's (wrong_world)
  std::uint64_t world_waited = 0;      // joiners who waited for the host's seed check
  std::uint64_t world_not_ready = 0;   // ... and were refused: it did not come in world_wait_us (world_not_ready)
  std::uint64_t mods_differ = 0;       // mods gate: players closed, their mods still differing after the grace
  // The Lobby (docs/protocol.md "Lobby"): the host's kicks, bans and mutes.
  std::uint64_t lobby_done = 0;      // LOBBY_ACTIONs carried out
  std::uint64_t lobby_refused = 0;   // LOBBY_ACTION from a player who does not host
  std::uint64_t lobby_banned = 0;    // HELLOs and LOCAL_JOINs refused: a banned player
  std::uint64_t lobby_bad_key = 0;   // a sealed player key that did not open: the player is known by name
  // design-perma-ban-0144: player ids and the kept ban list.
  std::uint64_t players_proved = 0;    // PLAYER_IDs that opened and checked (a per-host player id)
  std::uint64_t player_id_bad = 0;     // ... that did not open, read or check: no player id (as no key)
  std::uint64_t player_id_stray = 0;   // ... a second one, or one outside awaiting_proof: dropped
  std::uint64_t bans_asked = 0;        // joins held for the host: a network, a PC seen with a banned player, an old key
  std::uint64_t host_not_in = 0;       // joins refused: an empty server window with a ban list, the host not in yet
  // design-perma-ban-0144 Phase 2.
  std::uint64_t new_players_asked = 0;   // joins held for the host after a ban: a player it does not know
  std::uint64_t old_games_asked = 0;     // ... of them, an old game (no PLAYER_ID: never known)
  std::uint64_t joins_known = 0;         // let in without asking: a player the host knows (coop-known.txt)
  std::uint64_t version_refused_again = 0;  // refused for their version again: counted, not logged or told
  std::uint64_t old_games_refused = 0;   // a dedicated server with a ban: an old game refused (wrong_coop_version)
  std::uint64_t newcomers_refused = 0;   // a dedicated server's newcomers door closed: a newcomer refused
  std::uint64_t newcomers_closed = 0;    // times the door closed by itself (auto_close)
  // design-perma-ban-0144 Phase 3: the Banned players page.
  std::uint64_t ban_pages_sent = 0;      // LOBBY_BANS sent (to the host's game on this PC, or an admin)
  std::uint64_t ban_edits = 0;           // LOBBY_BAN_EDITs carried out (a ban lifted, a let-in taken back, Let in anyway)
  std::uint64_t ban_edits_refused = 0;   // LOBBY_BAN_EDITs from a game that may not (a guest, a hand-over host), or stale
  std::uint64_t lobby_admin_actions = 0;  // LOBBY_ACTIONs taken from an admin id on a server with no hosting game
  std::uint64_t lobby_shared_key = 0;  // a player key another player in has too (a copied kit): by name
  std::uint64_t lobby_mutes_kept = 0;  // ... from the same address: it kept that player's mutes (a restart)
  std::uint64_t kick_held = 0;       // HELLOs refused: kicked from this public game within kick_hold_us
  std::uint64_t auto_kicks = 0;      // players the server kicked: refused-message floods, a mid-game MOD_LIST change
  std::uint64_t votes_started = 0;   // /votekick: votes started
  std::uint64_t votes_passed = 0;    // ... that kicked their target
  std::uint64_t votes_refused = 0;   // /votekick not taken (a private game, no such player, the host, too soon ...)
  std::uint64_t keyless_refused = 0;  // HELLOs refused in a public game: no player key (no_player_key)
  // design-bot-flood-0144: the join guard (server_full to the joiner) and /kicknew.
  std::uint64_t joins_source_full = 0;  // refused: its network source has seats_per_source games in, or just let in
  std::uint64_t joins_paced = 0;        // refused: new players come in too fast (the pace, or slow mode)
  std::uint64_t slow_modes = 0;         // times slow mode started
  std::uint64_t kicked_new = 0;         // players /kicknew took out
  std::uint64_t idle_taken_out = 0;     // idle new players taken out of a full game for a joiner
  // Host approval (SessionConfig::approve_joins).
  std::uint64_t joins_held = 0;        // joiners held and the host asked (JOIN_KNOCK)
  std::uint64_t joins_allowed = 0;     // ... the host let in
  std::uint64_t joins_denied = 0;      // ... the host turned away
  std::uint64_t joins_unanswered = 0;  // ... turned away: no answer in approve_wait_us, or the host left
  std::uint64_t joins_remembered = 0;  // let in without asking: a player key the host said to remember
  std::uint64_t joins_let_in_before = 0;  // let in without asking: a player key the host let in before in this hosting
  std::uint64_t joins_replaced = 0;   // held joiners turned away: a new knock came from the same address
  std::uint64_t join_answers_stray = 0;  // JOIN_ALLOW not from the host, or for no open knock
  std::uint64_t chat_muted = 0;      // CHAT or WHISPER from a player the host muted: dropped
  std::uint64_t chat_limited = 0;    // CHAT or WHISPER past kChatLines in kChatWindowUs: dropped
  std::uint64_t report_offers_dropped = 0;  // REPORT_OFFER within kReportOfferApartUs of the last, or its sender's chat muted
  std::uint64_t whispers_relayed = 0;  // WHISPER handed to its target's game
  std::uint64_t whisper_dropped = 0;   // WHISPER muted, to nobody, to the sender, or to a seat of the sender's game
  std::uint64_t voice_muted = 0;     // VOICE_FRAME from a player the host muted: dropped
  // Boss heart containers (docs/protocol.md, "Boss cutscenes").
  std::uint64_t boss_hearts_given = 0;     // first claims: one BOSS_HEART given to everyone
  std::uint64_t boss_hearts_late = 0;      // later claims of a decided boss, answered to their sender
  std::uint64_t boss_hearts_refused = 0;   // a "given" from a client
  std::uint64_t boss_alive_relayed = 0;    // BOSS_ALIVE from the host, to everyone else (row 159)
  std::uint64_t boss_alive_refused = 0;    // BOSS_ALIVE from a player who is not the host
  // design-flag-heal-0142: FLAG_DIGEST from the host / FLAG_DIGEST_ASK from a guest, relayed; refused: the other
  // side's (a guest's digest, the host's ask, any with no host); limited: within 10 s of the sender's last one.
  std::uint64_t flag_digests_relayed = 0;
  std::uint64_t flag_digests_refused = 0;
  std::uint64_t flag_digests_limited = 0;
  // Connections refused at connect: their address already had
  // max_half_open_per_address waiting for HELLO. Not packets, so not in
  // dropped().
  std::uint64_t half_open_limited = 0;
  // Connections closed at connect: their address is not in config.allowed.
  // Not packets, so not in dropped().
  std::uint64_t not_allowed = 0;
  // HELLOs that took over a stale player of the same name (see
  // rejoin_stale_us).
  std::uint64_t rejoined = 0;
  // HELLOs for a quiet player's name from its address refused because the
  // connection showed no rejoin token, or a wrong one.
  std::uint64_t rejoin_no_token = 0;
  // ... of rejoined: took the place without the token, by the old player's key (rejoin_key_stale_us).
  std::uint64_t rejoined_by_key = 0;
  // REJOIN_CLAIMs after HELLO (a joined player's, or a second one): dropped.
  std::uint64_t stray_rejoin_claim = 0;
  // JOIN_PROOFs that did not match the join password (each one refused).
  std::uint64_t bad_password = 0;
  // JOIN_PROOFs that matched the password a rejoining player knew from before
  // the host changed it (shown with that player's rejoin token).
  std::uint64_t rejoin_old_password = 0;
  // ... that matched the same-network key from a private address instead
  // (SessionConfig::same_network_open): let in without the password.
  std::uint64_t same_network_joins = 0;
  // JOIN_PROOFs nobody asked for: no challenge open on that connection.
  std::uint64_t stray_proof = 0;
  // A HELLO without a key share to a server with a join password (refused
  // as the wrong version: an older game, or someone stripping it).
  std::uint64_t no_key_share = 0;
  // Connections closed at connect: their address made too many wrong
  // guesses at the join password lately (max_wrong_passwords). Not packets,
  // so not in dropped().
  std::uint64_t password_blocked = 0;

  // JOIN_PARTNER (stage 1 step 3). Relayed ones count in relayed too.
  std::uint64_t join_relayed = 0;
  // Requests answered by the server itself with refuse / not_there.
  std::uint64_t join_not_there = 0;
  // Dropped: naming the sender itself, or an accept or refuse for a player
  // who is not in the session.
  std::uint64_t join_dropped = 0;
  // FLAG_SET and FLAG_STATE relayed (stage 1 step 4); in relayed too.
  std::uint64_t flag_relayed = 0;
  // Steam guest links: offers made, offers withdrawn, streams not relayed to a linked guest (it has them by the
  // link), and PEER_LINKs naming no offer of the sender's.
  std::uint64_t peer_offers = 0;
  std::uint64_t peer_ends = 0;
  std::uint64_t peer_link_skipped = 0;
  std::uint64_t peer_link_dropped = 0;
  // Steam ways (design-direct-connection-0144): STEAM_PATHs sent, STEAM_HEREs not taken (a seat, an id
  // another player or the host has), way probes answered and probes that got nothing (unknown path, bad MAC, old).
  std::uint64_t steam_paths = 0;
  std::uint64_t steam_here_ignored = 0;
  std::uint64_t path_probes = 0;
  std::uint64_t path_probes_refused = 0;
  std::uint64_t path_moves = 0;   // signed MOVEs taken (phase 2), resent copies included
  std::uint64_t host_resets = 0;   // FLAG_RESETs from the host (its save load)
  // A rejoin (its token shown) after a host's save load it missed: given the load (Session::resync_rejoiner).
  std::uint64_t rejoin_load_resyncs = 0;
  // The host's save (docs/protocol.md, "Save transfer"): SAVE_ASKs passed to
  // the host, SAVE_PARTs passed on (both in relayed too), and either refused
  // (an ask from the host or with no host, a part not from the host or for a
  // player not here).
  std::uint64_t save_asks = 0;
  std::uint64_t save_parts = 0;
  std::uint64_t save_refused = 0;
  // A guest's newer save (design-rehost-newer-save-0153): SAVE_OFFERs and the host's answers passed on, and the parts
  // of the saves it took. Refused ones (a third offer, no take, too late) count in save_refused.
  std::uint64_t save_offers = 0;
  std::uint64_t save_offer_answers = 0;
  std::uint64_t save_offer_parts = 0;
  std::uint64_t origins_sent = 0;  // FLAG_ORIGIN: who asked, to the others (chat notices)
  std::uint64_t flag_refused = 0;     // FLAG_STATE or FLAG_SNAPSHOT not from the host
  std::uint64_t snapshot_parts = 0;   // host snapshot parts merged in (not relayed)
  std::uint64_t flag_clashes = 0;     // host snapshot entries that differed (server kept)
  std::uint64_t flag_table_full = 0;  // entries not kept: max_flags reached
  // Objects (stage 5). Relayed ones count in relayed too.
  std::uint64_t object_relayed = 0;  // SPAWN, SAMPLE, REMOVE passed on
  // SPAWN, SAMPLE, REMOVE or HANDOVER_STATE not from the owner of the
  // object's current epoch, or for an object the server does not know.
  std::uint64_t object_refused = 0;
  std::uint64_t owner_changes = 0;      // owner set or moved (not first owner)
  std::uint64_t damage_relayed = 0;     // DAMAGE passed on to an owner
  std::uint64_t boss_to_hitter = 0;     // a boss asked over to the player who hurt it (issue 150)
  std::uint64_t stun_to_stunner = 0;    // a plain enemy asked over to the player who stunned it (ai-stuns)
  std::uint64_t boss_to_near = 0;       // a boss asked over to the player near it (issue 150)
  std::uint64_t boss_to_grabbed = 0;    // row 232: a boss asked over to a game whose Link its summoned piece holds
  std::uint64_t carried_to_holder = 0;  // row 306: a non-boss asked over to the game whose Link holds it
  std::uint64_t boss_turns = 0;          // a boss asked over to the next player's turn (boss_turn_us)
  std::uint64_t boss_part_moves = 0;     // design-boss-part-targets S1: an own part asked over (pick_part_owner)
  std::uint64_t keyed_dropped = 0;       // protocol 18: keyed values (components 25-28) not kept, list full
  std::uint64_t enemy_turns = 0;         // a plain enemy asked over to the next player's turn (enemy_turns)
  std::uint64_t boss_from_cutscene = 0;  // a boss asked away from an owner in a cutscene of its own
  std::uint64_t boss_kept_mid_roll = 0;  // row 361: ticks a rolling boss stayed with an unfit owner whose game runs it
  std::uint64_t boss_kept_mid_stun = 0;  // fix-kd-down-stall-0144: ticks a stunned boss stayed with such an owner
  std::uint64_t boss_kept_mid_attack = 0;  // boss_one_owner: ticks an attacking boss stayed with such an owner
  std::uint64_t boss_kept_from_unready = 0;  // row 189: ticks a ready, unfit owner's boss was not asked to an unready game
  std::uint64_t boss_finish_kept = 0;  // row 215: hand-overs of a boss in its finish not made (asked or answered)
  std::uint64_t kept_by_logic = 0;      // row 212: a hand-over to a game whose logic did not make it, refused
  std::uint64_t back_to_logic = 0;      // row 212: asked back to a game whose logic made it
  std::uint64_t boss_to_ready = 0;       // a boss asked from a game that has not played its intro to one that has
  std::uint64_t boss_to_finder = 0;      // row 303: a boss in its pre-battle wait asked to the player whose copy claims it
  std::uint64_t boss_kept_for_finder = 0;  // design-boss-softlocks-0144 4a: ticks a row 303 finder kept her through its intro
  std::uint64_t boss_kept_after_event = 0;  // issue 150 (NEXT2-54): ticks a boss just out of its owner's event was kept (boss_after_event_hold_us)
  std::uint64_t boss_kept_in_event = 0;  // issue 150: ticks a boss playing its owner's event (its intro) was not asked away by a near player or a chase
  std::uint64_t boss_stun_kept_unreplayed = 0;  // design-boss-sync-plus-0151 E1: of those, with no hit record
  std::uint64_t boss_stun_kept = 0;   // fix-dodongo-roll-0144: a stun by a copy kept with the owner (stun_stays)
  std::uint64_t boss_stalled = 0;       // row 149: a boss held one move boss_stall_us: its fight lock freed
  std::uint64_t parts_to_root = 0;      // row 149: a fresh group member given its root's owner at the link
  std::uint64_t damage_dropped = 0;     // DAMAGE with no owner, or from it
  // DAMAGE that crossed a hand-over to its own sender (sent as a copy, here
  // after the sender became the owner): given back to it, so its game takes
  // the hit off the life the hand-over gave it.
  std::uint64_t damage_returned = 0;
  std::uint64_t damage_held = 0;        // DAMAGE kept through the owner hold
  // Field grass (docs/world.md). Relayed ones count in relayed too.
  std::uint64_t grass_relayed = 0;   // GRASS_CUT kept and passed on to its scene
  std::uint64_t grass_repeated = 0;  // GRASS_CUT the scene already has: not passed on
  std::uint64_t grass_replayed = 0;  // kept cuts sent to a player who entered the scene
  // design-drop-owner-roll-0142 P1: a sourced DROP_SPAWN from a game that is not its source's first (roller): withheld.
  std::uint64_t drop_source_withheld = 0;
  // Shared world objects (docs/world.md). Relayed ones count in relayed too.
  std::uint64_t world_relayed = 0;   // WORLD_BREAK, WORLD_MOVE, WORLD_PLACE passed on
  std::uint64_t world_repeated = 0;  // WORLD_BREAK the scene already has: not passed on
  std::uint64_t world_replayed = 0;  // kept breaks and places sent to a player who entered
  std::uint64_t world_unkept = 0;    // GRASS_CUT or WORLD_* for a scene nobody is in: dropped
  std::uint64_t object_table_full = 0;  // objects turned away: max_objects
  std::uint64_t handover_asked = 0;       // HANDOVER_ASK sent to an owner
  std::uint64_t handover_unanswered = 0;  // moved with the last relayed sample
  std::uint64_t bomb_takes = 0;           // BOMB_TAKE asked of the owner
  std::uint64_t bomb_refused = 0;         // BOMB_TAKE answered with BOMB_ANSWER
  std::uint64_t bomb_handed_on = 0;       // a bomb whose owner left went on
  std::uint64_t lifts_relayed = 0;        // LIFT_ASK / LIFT_ANSWER / LIFT_PLACE passed to the player named
  std::uint64_t lifts_dropped = 0;        // to nobody, to the sender, or from a game not sharing
  std::uint64_t lifts_watched = 0;        // LIFT_PLACE / LIFT_ANSWER copies to a third sharing game in the scene
  std::uint64_t lifts_not_sharing = 0;    // LIFT_ASK answered not_sharing by the server
  std::uint64_t lifts_unplaced = 0;       // LIFT_ASK answered too_far: the lifter's place not known there
  std::uint64_t lifts_not_young = 0;      // LIFT_ASK answered not_young / LIFT_PLACE dropped: no age read yet
  std::uint64_t pvp_strikes_relayed = 0;  // PVP_STRIKE passed on to its victim
  std::uint64_t pvp_strikes_dropped = 0;  // PvP off, not native, other scene, no fresh place, not its object
  std::uint64_t pvp_strikes_flood = 0;    // past kPvpStrikesPerSecond from one attacker
  // Heroes vs Villains (docs/heroes-villains.md).
  std::uint64_t hv_hits_dropped = 0;      // PVP_STRIKE / PVP_HIT between one side, or from or to a spirit
  std::uint64_t hv_dropped = 0;           // POSSESS_STATE not the sender's possession; ROUND_STATE not the host's
  std::uint64_t hv_start_refused = 0;     // HV_SETUP Start while the preflight fails (design-hv-setup-menu-0144)
  std::uint64_t hv_takes = 0;
  std::uint64_t hv_take_refused = 0;
  std::uint64_t hv_raises = 0;            // RAISE_ASK allowed and paid
  std::uint64_t hv_raise_refused = 0;     // answered with a reason
  std::uint64_t hv_raise_dropped = 0;     // within a second of that player's last one: no answer
  std::uint64_t kept_by_possession = 0;   // a hand-over refused: a Villain holds the enemy
  std::uint64_t horse_hits_relayed = 0;   // HORSE_HIT passed on to the horse's player
  std::uint64_t horse_hits_dropped = 0;   // no fresh ride, other scene, ridden with PvP off, to itself
  std::uint64_t horse_hits_flood = 0;     // past kHorseHitsPerSecond from one hitter
  std::uint64_t pvp_results_relayed = 0;  // PVP_RESULT passed on to the victim's scene
  std::uint64_t pvp_results_dropped = 0;  // no strike in flight with that attacker and seq
  std::uint64_t handover_chased = 0;      // asked because a copy chased its player
  std::uint64_t handover_back_held = 0;    // not handed back so soon (handover_back_us)
  std::uint64_t fish_to_lure = 0;         // a fish asked over to the nearest lure (issue 151)
  std::uint64_t spawns_replayed = 0;      // OBJECT_SPAWN sent again to a player entering
  std::uint64_t samples_replayed = 0;     // an object's newest OBJECT_SAMPLE given to a player who came to it (P6)
  std::uint64_t same_scene_reloads = 0;   // a load that ended in the scene it began in: spawns replayed (0152)
  std::uint64_t owners_refreshed = 0;     // OBJECT_OWNER repeated (owner_refresh_us)
  std::uint64_t owners_held = 0;          // objects given their first owner after owner_hold_us
  std::uint64_t ownerless_taken = 0;      // an object left with no owner, given one again (adopt_ownerless)
  std::uint64_t spawn_held = 0;           // a placed OBJECT_SPAWN kept through the owner hold, relayed after it
  // fix-spawn-grief-0144 (coop/protocol/spawn_guard.hpp): OBJECT_SPAWNs refused, not relayed. actor: no actor a
  // player's game makes for the others (a boss, an NPC, any other name; a placed one's announce too); many: its
  // maker has the most of that kind alive already; fast: over its maker's spawn rate.
  std::uint64_t spawn_refused_actor = 0;
  std::uint64_t spawn_refused_many = 0;
  std::uint64_t spawn_refused_fast = 0;
  std::uint64_t spawn_refused_far = 0;  // review-0144-bj: its place over kSpawnReachM from the sender's Link
  // Item 3 (audit-join-access-0144): DROP_SPAWN of no shared pickup, for another scene, or over kDropBurst/refill;
  // room events over kRoomEventBurst/refill; a boss death (BOSS_SCENE outro_start) from a game not in that scene,
  // relayed but not kept for joiners.
  std::uint64_t drop_refused = 0;
  std::uint64_t room_event_flood = 0;
  std::uint64_t boss_death_unkept = 0;
  // WORLD_BREAK/PLACE/HIT/MOVE, SIGN_CUT, GRASS_CUT refused: for a scene that is not the sender's (nor the one it just
  // left), far from its Link (kWorldReachM), or over its rate (kWorldBurst; WORLD_MOVE per object, MoveBudget).
  std::uint64_t world_change_refused = 0;
  // fix-regress-hookshot-0144: world changes held for a scene the sender's samples had not reached yet (sent just after
  // a scene load, or by a joiner before its first sample); judged once they reach it, else dropped (world_change_refused).
  std::uint64_t world_held = 0;
  // A placed OBJECT_SPAWN (announce) refused: it renamed an object already named, or its owner's first announces were
  // over kPlacedAnnounceLive / the rate (review-0144-bj).
  std::uint64_t placed_announce_refused = 0;
  std::uint64_t dead_reset = 0;           // a respawn found the killed object still kept (a slower game's dying copy)
  std::uint64_t stale_scenes = 0;
  // design-sync-smoothness-0152 P2: an order-free PLAYER_SAMPLE or OBJECT_SAMPLE older than its stream's newest (late):
  // a player's relayed but not taken as where it is; an object's not taken nor relayed.
  std::uint64_t late_samples = 0;
  // design-boss-copies-0152 P5: OBJECT_POSEs passed on, and those left out over object_pose_relay_bytes_per_second.
  std::uint64_t object_poses_relayed = 0;
  std::uint64_t object_poses_capped = 0;
  // fix-scene-relay-order-0143: a DUNGEON_EVENT, SWITCH_STATE, PLATFORM_CLOCK or PLATFORM_COUNTER naming a scene its
  // sender had left when it came (late), so dropped; and one sent again to a player who came into its scene within
  // scene_relay_late_us of it.
  std::uint64_t scene_relay_late = 0;
  std::uint64_t scene_relay_replayed = 0;
  // Interest (SessionConfig::near_distance): streamed messages not sent to a
  // player (far, another scene), poses held back by the upload cap, and the
  // stream bytes that were sent.
  std::uint64_t interest_skipped = 0;
  std::uint64_t navi_replayed = 0;  // NAVI_STATEs given to a player who came into their place
  std::uint64_t upload_capped = 0;
  std::uint64_t stream_bytes = 0;         // a late message's old scene, not taken back
  std::uint64_t group_links = 0;          // OBJECT_GROUP entries taken
  std::uint64_t group_refused = 0;        // OBJECT_GROUP entries turned away
  std::uint64_t late_removes = 0;         // a kill from the owner before, taken
  std::uint64_t kill_claims = 0;          // a kill from a hitter's copy after its resends, taken
  std::uint64_t dead_told = 0;            // a placed enemy's kill told to a game that came later
  std::uint64_t dead_respawned = 0;       // a witness's game listed a killed enemy again
  std::uint64_t dead_unkept = 0;          // a kill not kept: the scene's list was full
  std::uint64_t drop_kept = 0;            // a scene kept after its last player dropped (drop_keep_us)
  std::uint64_t drop_kept_forgotten = 0;  // ... forgotten at the window's end (or pushed out), nobody back in it

  std::uint64_t errors(protocol::Error e) const {
    return by_error[static_cast<std::size_t>(e)];
  }
  // Everything refused or ignored.
  std::uint64_t dropped() const;
};

// Row 405: what rate_limited_by holds, biggest first, at most `most` of them: "player 1 PLAYER_POSE 400, player 2
// OBJECT_SAMPLE 200" (a type with no name here by its number). Empty when nothing was dropped.
std::string rate_limited_text(const Stats& stats, std::size_t most = 4);

class Session {
 public:
  explicit Session(SessionConfig config = {});

  // A new connection from `address` (the transport's own number for the
  // peer's IP; none: not counted against any address). It has
  // hello_timeout_us to send HELLO. False when the address already has
  // max_half_open_per_address connections waiting for HELLO: the session
  // then keeps nothing of it, queues nothing for it, and the transport must
  // close it at once and not report it again.
  // `port`: the peer's port (host order). At this PC's own address (127.0.0.1) it names the relay flow whose source
  // tag (set_relay_source) the bans and the wrong-password count go by (fix-public-kick-ban-0144), or a Steam guest
  // (set_steam_member).
  bool connected(ConnectionId id, std::uint64_t now_us,
                 std::optional<std::uint32_t> address = std::nullopt,
                 std::optional<std::uint16_t> port = std::nullopt);

  // The host's Steam helper's map (design-steam-relay-0144 phase 5): the 127.0.0.1 port it gave a Steam player
  // toward this server, and that player's Steam member id; member 0 forgets the port. A connection from 127.0.0.1
  // and such a port is a Steam guest (SessionConfig::steam_links). Port 0: the helper is gone, every port is
  // forgotten (its freed ports may come back as a relay-room guest's). Never logged.
  void set_steam_member(std::uint16_t port, std::uint64_t member);

  // fix-public-kick-ban-0144: the relay link's source tag of the guest sending from 127.0.0.1:port (RelayLink::
  // source_of_port; none: not a relayed guest, or an old relay). With it a ban, a public game's kick hold and the
  // wrong-password count hold one relayed guest, not "this PC" (every relayed guest).
  using RelaySource = std::function<std::optional<std::array<std::uint8_t, 16>>(std::uint16_t port)>;
  void set_relay_source(RelaySource source) { relay_source_ = std::move(source); }
  // Steam ways (design-direct-connection-0144): the host's own Steam member id (its helper's "ME"; 0: its helper is
  // gone). With it, a joined player's STEAM_HERE gets a STEAM_PATH (the host's id, a path number, a fresh key) and the
  // host's helper is told to EXPECT that member, so the guest's helper dials it over Steam with no lobby. 0: every
  // STEAM_PATH is withdrawn (member 0). Never logged.
  void set_steam_host(std::uint64_t member);
  // What the host's helper must be told since the last call: EXPECT (expect) or FORGET a member. Never logged.
  struct SteamOrder {
    bool expect = false;
    std::uint64_t member = 0;
    bool operator==(const SteamOrder&) const = default;
  };
  std::vector<SteamOrder> take_steam_orders() { return std::exchange(steam_orders_, {}); }
  // A way probe ("OCM", coop/protocol/path_probe.hpp) that came on the game port, from whichever way: the answer to
  // send back to where it came from, or nullopt when it gets none (an unknown path, a bad MAC, an old serial, not an
  // ask). The transport's intercept calls it before ENet sees the datagram.
  std::optional<std::array<std::uint8_t, protocol::kPathProbeBytes>> answer_probe(std::span<const std::uint8_t> datagram);
  // Phase 2 (design 4.1): any way probe, and where it came from (ENet's form: host in network order, port in host
  // order). An ask: its answer, as answer_probe. A MOVE of a joined connection's path, signed with its key, a fresh
  // serial, from one of that connection's two ways (the address it connected from, or the host helper's 127.0.0.1
  // port of its Steam member): "moved" to send back, and that connection: its transport sends to where the MOVE came
  // from from now on. Bans, kicks and mutes keep the address it connected from (connected()): a move never changes it.
  struct ProbeTake {
    std::optional<std::array<std::uint8_t, protocol::kPathProbeBytes>> reply;
    std::optional<ConnectionId> moved;
  };
  ProbeTake take_probe(std::span<const std::uint8_t> datagram, std::uint32_t from_host, std::uint16_t from_port);
  // The joined connection whose Steam way (a STEAM_PATH, its member on that host helper port) is 127.0.0.1:port; none:
  // a Steam code guest's own port, a relay room's, nobody's.
  std::optional<ConnectionId> steam_way_of(std::uint16_t port) const;
  // That connection's Steam way port, while it has one.
  std::optional<std::uint16_t> steam_way_port(ConnectionId id) const;

  // One packet from a connection on a channel.
  void received(ConnectionId id, std::uint8_t channel,
                std::span<const std::uint8_t> bytes, std::uint64_t now_us);

  // The transport lost the connection. A player who was in is reported to
  // the others as left, or as timed out when nothing was heard from them for
  // half the silence timeout or more (ENet does not say which it was).
  // `link` (the transport's view: round trip, loss) goes into the log line.
  // `drop` (net::is_drop_code): the transport does know that it was no leave (the server dropped it, or its game said it
  // joins again by itself): timed out however recently it was heard, so all that waits for a lost connection's rejoin
  // (old password, a missed host load, its room, its Steam way) waits for this one too.
  void disconnected(ConnectionId id, std::uint64_t now_us, const std::string& link = {}, bool drop = false);

  // Timeouts and the server's own PINGs. Call often (every few ms).
  // stood_still_us (fix-net-stall-drop-0143): how late this round began (the server's thread stood still: a long load,
  // a busy PC). From kStoodStillUs on, that time does not count as the players' silence, and it is logged with
  // transport_kept, the players the transport kept for it (coop/net/enet_late_round.hpp).
  static constexpr std::uint64_t kStoodStillUs = 1'000'000;
  void tick(std::uint64_t now_us, std::uint64_t stood_still_us = 0, std::size_t transport_kept = 0);

  // The silence a joined player may keep before it is timed out: silence_timeout_us, or silence_loading_timeout_us
  // while its game says it is loading. transport_timeout_ms: the transport's time-out for it, base_ms or the loading
  // limit when that is longer.
  std::uint64_t silence_limit_us(ConnectionId id) const;
  std::uint64_t transport_timeout_ms(ConnectionId id, std::uint64_t base_ms) const;

  // What the transport must do, in order. Clears the list.
  std::vector<Action> take_actions();

  const Stats& stats() const { return stats_; }
  // Addresses with recent wrong join passwords (max_wrong_passwords).
  std::size_t wrong_guess_addresses() const { return wrong_guesses_.size(); }
  std::size_t player_count() const;
  // Row 281: the room list's tag for the host's world (coop/protocol/mod_world.hpp world_tag): its randomizer seed
  // and settings name; empty while the host plays none or its MOD_LIST is not in yet.
  std::string world_tag() const;
  // How much the session holds now (row 260: the host's memory line, every 30 s): each a count of entries, the
  // deferred one also in bytes. Each is bounded (its own cap); a number that only grows is the one to look at.
  struct Sizes {
    std::size_t connections = 0;
    std::size_t deferred = 0;        // reliable messages waiting for their sender's rate
    std::size_t deferred_bytes = 0;
    std::size_t present = 0;         // objects listed by the games, all told
    std::size_t objects = 0;
    std::size_t flags = 0;
    std::size_t dead = 0;            // placed enemies killed, all scenes
    std::size_t grass = 0;           // grass cuts, all scenes
    std::size_t world_scenes = 0;
    std::size_t world_entries = 0;
    std::size_t actions = 0;         // queued for the transport
  };
  Sizes sizes() const;
  // The host's player number; none while the session is empty.
  std::optional<std::uint8_t> host() const;
  // The host's kept ban list (design-perma-ban-0144; SessionConfig::ban_list, or this run's own).
  const BanList& ban_list() const { return *bans_; }
  // The players this host knows (Phase 2; SessionConfig::known_players, or this run's own).
  const KnownPlayers& known_players() const { return *known_; }
  // The server console's moderation (coop_server --dedicated, docs/official-game.md): "/players" (number, name, a
  // short key id, never an address), "/kick N", "/ban N", "/bans" (the kept list: number, date, name, never an id),
  // "/unban N" (a number /bans shows; or a this-session ban's key id, 8 or more hex digits), "/mute N voice|chat",
  // "/unmute N voice|chat". Returns what to print. Acts as the host would, on anyone (the session's host player too);
  // its bans are kept (ban_list()).
  std::string admin(std::string_view line, std::uint64_t now_us);
  // Whether players hurt each other now (config.pvp, then the host's PVP_MODE).
  bool pvp() const { return pvp_; }
  // Whether players are told to wait for the party now (config.party_wait, then the host's PARTY_WAIT_MODE).
  bool party_wait() const { return party_wait_; }
  // Down but not out now (config.dbno, then the host's DBNO_MODE).
  const protocol::DbnoMode& dbno() const { return dbno_; }
  // The difficulty in force now, as every player has been told (DIFFICULTY).
  protocol::Difficulty difficulty() const;
  // The session's choice now (the room list's listing shows it: protocol/difficulty.hpp with_listed_difficulty).
  const protocol::DifficultyChoice& difficulty_choice() const { return difficulty_; }
  // (Navi) New Game+: the host's level, its MOD_DATA "coop" "ngplus" (protocol/difficulty.hpp ngplus_difficulty), on
  // top of the difficulty in force. 0: none, no host, or a server with no hosting game (nobody holds a host's powers).
  std::uint8_t ngplus_now() const;
  // The join password from now on: a player who joins after this needs the new
  // one; players already in keep their keys and stay in. A player who was in at
  // the change and drops keeps a way back: its game still knows the password it
  // joined with, so a connection that shows that player's rejoin token
  // (REJOIN_CLAIM) may prove that one instead (old_passwords_). Not empty (the
  // host's own checks); on the session's thread.
  void set_join_password(std::string password);
  // How many players' old passwords are kept for their rejoin (tests).
  std::size_t old_password_count() const { return old_passwords_.size(); }
  const std::string& join_password() const { return config_.join_password; }
  // Flags in the server's table.
  std::size_t flag_count() const { return flags_.size(); }
  // Connections from `address` still waiting for HELLO.
  std::size_t half_open_count(std::uint32_t address) const;
  std::optional<std::uint8_t> player_number(ConnectionId id) const;
  // Shared objects the server keeps track of.
  std::size_t object_count() const { return objects_.size(); }
  // fix-spawn-grief-0144: the guard's refusals of the player with this number since it joined (0: no such player),
  // for moderation (an auto-kick on a flood: fix-public-automod-0144).
  std::uint64_t guard_refusals(std::uint8_t number) const;
  // An object's owner (0: nobody) and epoch; none when it is not known.
  std::optional<std::pair<std::uint8_t, std::uint16_t>> object_owner(
      const protocol::ObjectId& id) const;
  // The group number an OBJECT_OWNER for it carries (0: none); none when it
  // is not known.
  std::optional<std::uint32_t> object_group(const protocol::ObjectId& id) const;
  // Whether the object is in a fight at `now_us`; false when not known.
  bool object_in_fight(const protocol::ObjectId& id, std::uint64_t now_us) const;

 private:
  // awaiting_proof: HELLO came, JOIN_CHALLENGE sent, JOIN_PROOF not yet.
  // held: the proof was right and the host has not let it in yet
  // (SessionConfig::approve_joins); not a player, nothing is relayed to it.
  // world_wait: the proof was right, and the seed gate waits for the host's seed check (SessionConfig::seed_gate);
  // not a player, nothing is relayed to it.
  enum class State : std::uint8_t { awaiting_hello, awaiting_proof, held, joined, closing, world_wait };

  struct Connection {
    State state = State::awaiting_hello;
    std::uint64_t connected_at = 0;
    std::uint64_t last_heard = 0;
    std::uint64_t last_ping = 0;
    std::uint64_t refused_at = 0;
    // Message budgets for the rate limits, in messages, refilled with time.
    double reliable_budget = 0;
    // Reliable messages over the rate, in the order they came (reliable_queue_max).
    struct Deferred {
      std::uint8_t channel = 0;
      protocol::Message message;
      std::size_t bytes = 0;         // as the rate counts it
      std::size_t raw_bytes = 0;     // as it came (reliable_queue_bytes_max)
      std::uint64_t received_us = 0;  // when it came (on_flag_set's reset fence)
      bool scene_ok = true;           // its scene judged as it came (arrival_scene_ok)
    };
    std::deque<Deferred> deferred;
    std::size_t deferred_bytes = 0;  // the raw_bytes of deferred, all told
    double unreliable_budget = 0;
    double object_budget = 0;  // row 405: channel 4's own (object_samples_per_second)
    double voice_budget = 0;
    double cosmetic_budget = 0;  // LINK_SOUND, LINK_EFFECT, EMOTE (cosmetic_per_second)
    double object_pose_budget = 0;        // OBJECT_POSE messages (object_poses_per_second)
    double object_pose_relay_budget = 0;  // the bytes its OBJECT_POSEs may still take of our upload
    std::uint64_t object_pose_relay_us = 0;
    // Proximity voice: the speakers this player hears now, by number, and
    // when each one's last frame was passed on (voice_max_speakers).
    std::map<std::uint8_t, std::uint64_t> voices_heard;
    double byte_budget = 0;
    std::uint64_t budget_time = 0;
    std::optional<std::uint32_t> address;
    std::optional<std::uint16_t> port;   // the transport's port of it (none: not told); see set_steam_member
    // A relayed guest's source tag ("s:" + hex, Session::source_of; empty: none): its bans, kick hold and
    // wrong-password count go by it, as a direct guest's go by its address.
    std::string source;
    // fix-public-automod-0144: refused messages in the window that began at refusals_since (note_refused), and why
    // the server kicks it at the next tick (empty: it does not).
    std::uint32_t refusals = 0;
    std::uint64_t refusals_since = 0;
    std::string auto_kick_why;
    // Steam ways (design-direct-connection-0144): the member id its STEAM_HERE named (0 none), whether the host's
    // helper was told to EXPECT it, and its STEAM_PATH's number (0 none), key and the probe serials taken.
    std::uint64_t steam_claim = 0;
    bool steam_expected = false;
    std::uint32_t path = 0;
    protocol::PathKey path_key{};
    protocol::ProbeWindow path_serials;
    bool path_on_steam = false;   // its last MOVE was to its Steam way (the log says each change once)
    // design-perma-ban-0144: its PLAYER_ID while awaiting_proof (the first one, sealed until the proof gives the keys);
    // then what it proved: its player id tag (hex, the list's "p:"), its PC parts for this host (hex), its old key's
    // proof and the join it is bound to (nonce and both shares); own_pc: one of its PC parts is the server's own.
    std::optional<std::vector<std::uint8_t>> sealed_player_id;
    std::string id_p;
    std::vector<std::string> id_pcs;
    std::optional<protocol::OldKeyTag> old_key_proof;
    protocol::JoinNonce id_nonce{};
    protocol::KeyShare id_client_share{};
    protocol::KeyShare id_server_share{};
    bool own_pc = false;
    // Phase 2: held as a player the host does not know (its knocks say so), and whether the host was reminded once.
    bool asked_as_new = false;
    bool reminded = false;
    // Phase 3: the Banned players page (LOBBY_BANS): the window this game asked for last (0-based), and what it was
    // sent last (the list's version, the turned-away rows' version, its flags), so each change goes out once.
    std::uint16_t ban_page_first = 0;
    std::uint64_t bans_sent_list = 0;
    std::uint64_t bans_sent_turned = 0;
    std::uint8_t bans_sent_flags = 0;
    // A kept ban found it after it joined (its proven Steam way): taken out at the next tick (run_auto_kicks).
    bool ban_out = false;
    // design-rehost-newer-save-0153: the saves it offered the host (SAVE_OFFER, kMaxSaveOffers), and for each what the
    // host's Take lets it send (on_offered_part): that save's parts, in order, until `open_until`.
    struct SaveOffered {
      std::uint32_t id = 0;
      std::uint32_t size = 0;
      std::uint32_t crc = 0;
      std::uint8_t takes = 0;         // the host's takes so far (kMaxSaveTakes)
      std::uint64_t open_until = 0;   // 0: nothing may be sent
      std::uint16_t next = 0;         // the part that comes next
    };
    std::vector<SaveOffered> save_offers;
    // While awaiting_proof or held: the HELLO to admit; the nonce it was sent.
    std::optional<protocol::Hello> pending_hello;
    // While held: its knock (JOIN_KNOCK) and since when it waits.
    std::uint32_t knock = 0;
    std::uint64_t held_at = 0;
    // While world_wait (the HELLO in pending_hello, the key in player_key): since when it waits, and whether the host
    // let it in already (admit's `approved`).
    std::uint64_t world_wait_at = 0;
    bool world_approved = false;
    protocol::JoinNonce nonce{};
    // While awaiting_proof: the HELLO and JOIN_CHALLENGE packets as on the
    // wire and our key pair, for the traffic keys.
    std::vector<std::uint8_t> hello_packet;
    std::vector<std::uint8_t> challenge_packet;
    std::shared_ptr<const protocol::KeyPair> key_pair;
    // Once joined: the token sent with its WELCOME (REJOIN_TOKEN). Before
    // HELLO: the token its REJOIN_CLAIM showed, if any.
    protocol::RejoinTokenBytes rejoin_token{};
    std::optional<protocol::RejoinTokenBytes> rejoin_claim;
    // fix-rejoin-token-half-join-0153: the token this rejoin showed. Its game may never get the WELCOME and REJOIN_TOKEN
    // sent to it and then shows this one again, so both stand for this player until the game is known to have them
    // (note_got_in): its own PING (sent only after its WELCOME) and a PONG (our PINGs start after the token, on the same
    // ordered channel). Either alone is no proof. None: a first join, or known.
    std::optional<protocol::RejoinTokenBytes> shown_token;
    bool ping_seen = false;
    bool pong_seen = false;
    // While shown_token is set: since when its game may have missed the group's state, and the last host load it had
    // then (what the rejoin before this one, or this one, found).
    std::uint64_t missing_since = 0;
    std::uint32_t missing_acked = 0;
    // Once joined: the join password its game proved (the session's, or an old
    // one on a rejoin): what that game tries again when it drops.
    std::string proved_password;
    std::uint8_t number = 0;  // 1 to max_players once joined
    // When it joined, in order (Session::joins_): the host passes to the
    // earliest joiner still in (a number can be a newer player's, freed).
    std::uint64_t joined_order = 0;
    // When this player came in (design-bot-flood-0144: votes, /kicknew); a rejoin that proved its old place keeps it.
    std::uint64_t in_since = 0;
    // design-bot-flood-0144: when this player last did something (came in, changed scene, got a metre away from
    // active_place, chatted or spoke), for the known players' minutes and the idle seats. Jitter in place is nothing.
    std::uint64_t active_at = 0;
    std::optional<protocol::Vec3> active_place;
    std::string nickname;
    // The enemy files its HELLO named (protocol 31); the host's are what a joiner's are checked against.
    std::optional<protocol::EnemyFiles> enemies{};
    // Its last MOD_LIST, with its number (docs/protocol.md, "Mods").
    std::optional<protocol::ModList> mods;
    std::uint64_t mods_differ_since = 0;  // mods gate: when its list was first seen to differ from the host's; 0 none
    // Its co-op release (coop_release of its HELLO; "" not known) and its game's HV_READY: the Heroes vs Villains
    // preflight (design-hv-setup-menu-0144; a seat reads its game's).
    std::string release;
    std::optional<protocol::HvReady> hv_ready;
    // Its MOD_DATA values (protocol 18, issue 250), by mod id and key; forgotten with the connection. And its send
    // budget: the theoretical arrival time of its next MOD_DATA (a burst of kModDataSendsPerSecond, then one each
    // 1/kModDataSendsPerSecond of a second). A change over the budget is kept all the same and its key waits in
    // mod_data_held (mod id, key; first come, first served) until the budget lets it go: the others then get the value
    // it has by then, so a bunch of sends after a stall is never lost (the game marks a sent value as the server's and
    // does not resend it). mod_data_shown is what the others have; mod_data_held is exactly the keys whose kept value
    // is not the shown one, so it is never more than the keys of both (kMaxModDataHeld).
    ModDataValues mod_data;
    ModDataValues mod_data_shown;
    std::uint64_t mod_data_due_us = 0;
    // fix-spawn-grief-0144: its made spawns' budget (coop/protocol/spawn_guard.hpp), and its refusals since its last
    // 'spawn guard:' log line (one a minute at most, naming the player and the actor).
    protocol::spawn_guard::Budget spawn_budget;
    std::uint64_t spawn_refused_logged_us = 0;
    std::uint64_t spawn_refused_unlogged = 0;
    std::uint64_t made_clash_logged_us = 0;  // its last 'made spawn refused:' line (note_made_clash)
    // Item 3: its DROP_SPAWNs' and its room events' (DUNGEON_EVENT, SWITCH_STATE, STORY_END, STORY_RUNS) rates, and every refusal
    // of the guard it took (spawns, drops, floods, unkept boss deaths), for moderation (guard_refusals).
    protocol::spawn_guard::Rate drop_rate;
    protocol::spawn_guard::Rate room_event_rate;
    protocol::spawn_guard::Rate world_rate;
    protocol::spawn_guard::MoveBudget world_moves;  // fix-regress-hookshot-0144: per moving object
    protocol::spawn_guard::Rate placed_announce_rate;
    std::uint64_t guard_refused = 0;
    std::deque<std::pair<std::string, std::string>> mod_data_held;
    // The scene the player is in, from its latest OBJECT_PRESENT or
    // PLAYER_SAMPLE scene; empty while not known.
    std::string scene;
    // The scene each of its two streams said last (see stale_scene).
    std::string sample_scene;
    // design-sync-smoothness-0152 P2: its newest PLAYER_SAMPLE taken (protocol::late_stamp).
    protocol::SampleTime newest_sample;
    // fix-late-stamp-title-0152: when its game last said it is on the title (an empty OBJECT_PRESENT; 0: never).
    std::uint64_t title_us = 0;
    std::string present_scene;
    // fix-scene-relay-order-0143: the newest scene it has named in any message (a sample, OBJECT_PRESENT, a scene
    // relay), as they came, and the one before it. A scene relay naming the newest is its own even before the first
    // sample there; one naming the one before is late (see arrival_scene_ok).
    std::string named_scene;
    std::string named_before;
    // fix-regress-hookshot-0144: its world changes (WORLD_BREAK/PLACE/HIT/MOVE, SIGN_CUT, GRASS_CUT, with their channel)
    // for a scene its own stream has not reached (world_held_scene, first held at world_held_since): sent just after a
    // scene load or by a joiner before its first sample. Judged as its own once set_scene reaches that scene; dropped,
    // never relayed and never counted toward the auto-kick, once it reaches another or kWorldHeldUs has passed.
    std::string world_held_scene;
    std::uint64_t world_held_since = 0;
    std::vector<std::pair<std::uint8_t, protocol::Message>> world_held;
    // The objects it has loaded in that scene: placed ones, and made enemies
    // it listed. Projectiles are not listed here: they are found by owner.
    std::set<protocol::ObjectId> present;
    // Where its Link is, from PLAYER_SAMPLE; forgotten at a scene change.
    std::optional<protocol::Vec3> position;
    std::uint64_t position_at = 0;
    // Its Link's age, from the last PLAYER_SAMPLE that had one (kept over scene changes); unset: not known.
    // Only a child is ever lifted (on_lift).
    std::optional<protocol::Age> age;
    // BOMB_SHARE (native puppets phase 2): its game takes part in the bomb
    // hand-over. Off until it says so.
    bool bomb_share = false;
    // LIFT_SHARE (native puppets phase 3): its game takes part in player
    // lifts. Off until it says so.
    bool lift_share = false;
    // PVP_NATIVE (native puppets phase 4): its game runs PvP on real
    // bodies. Off until it says so.
    bool pvp_native = false;
    // As an attacker: when its last PVP_STRIKEs came (the last second).
    std::deque<std::uint64_t> pvp_strike_times;
    // PLAYER_RIDE (anim-sync-all P3): when its last came and its flags (kRideRiding, kRideFree; 0 off), so a
    // HORSE_HIT reaches it only while its horse is out.
    std::uint64_t ride_us = 0;
    std::uint8_t ride_flags = 0;
    // design-flag-heal-0142: when its last FLAG_DIGEST / FLAG_DIGEST_ASK was relayed (0: none yet).
    std::uint64_t flag_digest_us = 0;
    std::uint64_t flag_digest_ask_us = 0;
    // As a hitter: when its last HORSE_HITs came (the last second).
    std::deque<std::uint64_t> horse_hit_times;
    // CHAT and WHISPER: when its last lines came (the last kChatWindowUs).
    std::deque<std::uint64_t> chat_times;
    std::optional<std::uint64_t> report_offer_us{};  // when its last REPORT_OFFER was relayed
    // As a victim: strikes relayed to it and not answered yet. A PVP_RESULT
    // is relayed only for one of these, once.
    struct PvpPending {
      std::uint8_t attacker = 0;
      std::uint32_t seq = 0;
      std::uint64_t at_us = 0;
    };
    std::deque<PvpPending> pvp_pending;
    // As a receiver: how many samples and poses of each sender it was due
    // (interest counts every n-th), and its share of the pose upload cap.
    std::array<std::uint32_t, protocol::kMaxPlayers + 1> samples_due{};
    std::array<std::uint32_t, protocol::kMaxPlayers + 1> poses_due{};
    // build-sync-net-lanes-0144 P1: as a sender, its ring-lane messages this server dropped on purpose (EVENT_RING
    // counts go out less these), and its newest NAVI_STATE (for a player who comes into its place).
    std::array<std::uint32_t, protocol::kRingLanes> ring_withheld{};
    std::optional<protocol::NaviState> navi_state;
    double upload_budget = 0;
    std::uint64_t upload_time = 0;
    // PLAYER_STATUS bits, and since when it is paused or dead (0: it is not).
    std::uint8_t status = 0;
    std::uint64_t paused_since = 0;
    std::uint64_t dead_since = 0;
    std::uint64_t cutscene_since = 0;  // in_cutscene since (0: not)
    std::string boss_room_scene;       // Heroes vs Villains: its last BOSS_ROOM's dungeon ("": left or beaten)
    std::uint64_t boss_room_us = 0;
    // DBNO_STATE as the player last said it: a downed player owns no enemy.
    protocol::DbnoState dbno = protocol::DbnoState::up;
    // It entered a scene and has not been sent that scene's spawns yet.
    bool replay_due = false;
    // design-sync-smoothness-0152 P6 (replay_sample): when its current window began (0: none) and the samples in it.
    std::uint64_t replay_window_at = 0;
    std::size_t replay_window_sent = 0;
    // fix-trial-down-adult-0152: the scene it was in when its PLAYER_STATUS loading began ("" while not loading). A
    // load that ends in that same scene (a reload: the Trial's Adult Link pick, Character Select, a save load) made
    // its game forget every copy, but no scene change tells the server: its spawns are replayed as for an entry.
    std::string load_scene;
    bool loading_seen = false;
    bool reload_pending = false;  // its load ended; set_scene judges the first scene it names after it
    std::uint64_t owners_told_at = 0;
    // Its latest FISH_LURE (issue 151): each fish it has loaded and how near
    // its own lure is; lures_at 0: none yet.
    std::map<protocol::ObjectId, protocol::FishLureEntry> lures;
    std::uint64_t lures_at = 0;
    // An extra local player (split screen): the connection whose game it
    // plays in, and its seat there. Nothing is ever sent to it (its game
    // gets everything through that connection), and nothing from that game
    // comes back to it or to its siblings.
    std::optional<ConnectionId> parent;
    std::uint8_t seat = 0;
    // design-reset-fence-seq-0144: the highest FLAG_RESET load number this game has applied (its FLAG_LOAD), or the
    // server's load_seq_ when it joined (its snapshot has every load before). Kept on the game's own connection.
    // Phase 2: 0 at join, raised by its claim (the number its game had in this room) and its ack after the snapshot;
    // joined_us: when it joined, the start of reset_fence_us for loads made before (a guest's game only acks then).
    std::uint32_t load_acked = 0;
    bool room_wait = false;  // its FLAG_LOAD and snapshot wait for the host's game id (Session::judge_game)
    bool load_resent = false;  // given a load it missed (resync_rejoiner), under a number its snapshot's ack covers too
    std::uint64_t joined_us = 0;
    std::uint32_t resets_in = 0;  // as host: its FLAG_RESETs the server took on this connection (FlagDelta::load)
    // The boss room its game says it is in (BOSS_ROOM; coop_boss.h's index),
    // and the BOSS_DIFFICULTY it was last told. boss_room_of: that room's scene (BOSS_ROOM's), so a scene change
    // into it keeps the room (issue 402: a load into the boss room sends BOSS_ROOM before the first sample).
    std::optional<std::uint8_t> boss_room;
    std::string boss_room_of;
    protocol::BossDifficulty boss_told;
    // The Lobby: the player key its HELLO had (none: an old build). While
    // held: the one it came with.
    std::optional<protocol::PlayerKey> player_key;
  };

  // One shared object (docs/objects.md "Server").
  struct Object {
    std::string scene;
    std::set<ConnectionId> present;     // games that have it loaded
    std::optional<ConnectionId> owner;  // none: nobody, or removed
    std::uint16_t epoch = 0;
    bool made = false;        // made by a player (OBJECT_SPAWN)
    bool held = false;        // listed in the owner hold after a start: no owner yet (owner_hold_us)
    bool projectile = false;  // a made projectile: never handed over
    bool removed = false;     // its owner removed it; kept until nobody has it
    bool boss = false;        // OBJECT_GROUP said so: the long fight lock
    bool own_owner = false;   // OBJECT_GROUP object_group::own_owner: a boss part with its own player (part_owner)
    bool fish = false;        // FISH_LURE listed it: owned by the nearest lure
    std::uint8_t last_owner = 0;  // the player who owned it before, 0: none
    // The owner before the last change, for a kill that crossed it.
    std::optional<ConnectionId> previous_owner;
    // Every player who gave it up, and when (report 138: with 3 or 4 players
    // an enemy went round P2, P3, P4, P2 ... when only the last one was kept).
    std::map<ConnectionId, std::uint64_t> gave_up;
    // fix-lost-kill-split-0143: the last DAMAGE each player sent on it, passed on to its owner (kill_claim_us).
    std::map<ConnectionId, std::uint64_t> hit_by;
    std::uint64_t changed_at = 0;  // the last change of owner; 0: never
    // The last change of owner that was no boss turn (next_turn), for boss_hitter_cooldown_us: a turn passes at
    // every attack's end (4 s), so a cooldown from changed_at would refuse nearly every stun from another player
    // (Gohma's eye, a ball sent back into a copy Phantom Ganon or Ganondorf). 0: never.
    std::uint64_t hitter_changed_at = 0;
    // The last state relayed from its owner, for a hand-over with no answer
    // and for a player who enters the scene later.
    std::optional<protocol::ObjectState> last_state;
    // From OBJECT_SPAWN: the actor, to send the spawn again to a player who
    // enters the scene later. Empty for a placed object nobody announced.
    std::string actor;
    std::uint8_t spawn_flags = 0;
    // fix-spawn-grief-0144: a made one's class (spawn_guard::Kind), for its maker's live count.
    protocol::spawn_guard::Kind spawn_kind = protocol::spawn_guard::Kind::refused;
    std::uint32_t serial = 0;  // the group number when it is a group's root
    std::optional<protocol::ObjectId> root;  // the group it follows
    std::set<protocol::ObjectId> members;    // the objects that follow it
    std::uint64_t fight_until = 0;           // kept on the root for a group
    // Ambush protection (Heroes vs Villains), timed by the host's own seconds: the last fight, the last time it
    // chased a Hero, and the owner that last said its enemy targets its Link.
    std::uint64_t fought_at = 0;
    std::uint64_t hero_chase_at = 0;
    std::optional<ConnectionId> owner_targets;
    std::uint64_t event_hold_until = 0;      // issue 150: a boss just out of its owner's event stays until then
    // The player the distance rule would give it to, and since when.
    std::optional<ConnectionId> candidate;
    std::uint64_t candidate_since = 0;
    // Games other than the owner whose copy chases their Link, and since when.
    std::map<ConnectionId, std::uint64_t> chased_by;
    // Games whose boss is not ready to be owned (object_presence::unready).
    std::set<ConnectionId> unready;
    // design-boss-softlocks-0144 4a: the player row 303 last gave it to out of its pre-battle wait, and when. While it
    // owns it and its own intro (the scene its find starts) has not ended, the unready rule does not take it back,
    // at most boss_finder_intro_us.
    std::optional<ConnectionId> finder;
    std::uint64_t finder_at = 0;
    // Games that take boss turns (object_presence::takes_turns): an older build is never given a turn.
    std::set<ConnectionId> takes_turns;
    // Row 212: games whose own level logic made it (object_presence::own_logic). Not empty: it is owned only by
    // one of them (ask_handover refuses the others; run_ownership asks it back; its owner leaving gives it to
    // another of them, or removes it when none is left).
    std::set<ConnectionId> own_logic;
    // Row 212 too: some game's own logic made it once (own_logic was ever filled). Left with no owner, it goes only
    // to such a game when one lists it again (adopt_ownerless), never to a copy.
    bool logic_made = false;
    // Heroes vs Villains: the Villain's game that took it. Owned only by that game until it is released
    // (ask_handover refuses every other; run_ownership leaves it alone).
    std::optional<ConnectionId> possessed_by;
    // A HANDOVER_ASK the owner has not answered yet.
    struct Ask {
      ConnectionId to = 0;
      std::uint64_t at = 0;
      // DAMAGE passed on to the owner after the ask went out. The channel
      // keeps the order, so the owner's answer was read before any of it:
      // finish_handover takes exactly this much off the answer's life.
      std::int64_t hits = 0;
      // A BOMB_TAKE (native puppets phase 2): no answer means the owner's
      // game keeps the bomb (BOMB_ANSWER kept), not a move.
      bool bomb = false;
      // A boss turn (next_turn): its change does not start boss_hitter_cooldown_us (hitter_changed_at).
      bool turn = false;
      // Which rule asked (the 'hand-over:' log line, review-01111-b 17).
      std::string why{};
    };
    std::optional<Ask> ask;
    // DAMAGE that came while the owner hold had not chosen its owner yet
    // (Object::held), with who sent it: passed on when the hold ends.
    std::vector<std::pair<ConnectionId, protocol::Damage>> held_hits;
    // Its owner-to-be's OBJECT_SPAWN sent in the owner hold (a late encounter, a Gold Skulltula): kept, and its
    // sender owns it when the hold ends (end_owner_hold), so the announce is relayed then, not lost.
    std::optional<std::pair<ConnectionId, protocol::ObjectSpawn>> held_spawn;
    // DAMAGE passed on lately: the life before the first, and their sum.
    std::optional<std::int32_t> hit_base;
    std::int64_t hit_sum = 0;
    std::uint64_t hit_at = 0;
    std::uint64_t hero_hit_at = 0;  // a Hero's DAMAGE on it while a Villain is in it; 0: none
    std::uint64_t owner_hit_at = 0;  // the owner's own hit (its samples' life fell); 0: none
    // design-sync-smoothness-0152 P2: the newest OBJECT_SAMPLE taken, its epoch and stamp (protocol::late_stamp).
    std::uint16_t sample_epoch = 0;
    std::uint64_t sample_us = 0;
    // The same for its newest OBJECT_POSE.
    std::uint16_t pose_epoch = 0;
    std::uint64_t pose_us = 0;
    std::uint64_t orphan_since = 0;  // a made enemy its owner stopped listing
    std::uint64_t first_at = 0;      // when it was first listed or spawned (part_fresh_us)
    // Row 149 (boss_stall_us): the owner's move in its samples (animation,
    // action verb, life), since when, and whether its fight lock is freed.
    std::string hold_key;
    std::uint64_t hold_since = 0;
    bool stalled = false;
    // Row 361 (boss_roll_hold_max_us): since when its owner's samples show a roll (anim::IsRoll); 0: none. And
    // whether this roll's hold was logged.
    std::uint64_t roll_since = 0;
    bool roll_hold_said = false;
    // fix-kd-down-stall-0144 (boss_stun_hold_max_us): the same for its stun (anim::IsStun).
    std::uint64_t stun_since = 0;
    bool stun_hold_said = false;
    // boss_one_owner: when its fight began under one owner (in a fight, out of its pre-battle wait and its event, its
    // owner's game ready); 0: not yet (the first-pick rules may still move it). And the attack whose hold was logged.
    std::uint64_t one_owner_fight = 0;
    std::uint64_t busy_said_at = 0;
    // fix-boss-sync-0144 (boss_stun_retry_us): a boss root's stun by a copy that a passing term refused, asked again
    // by run_ownership (retry_boss_stun) once the term ends. `why`: the last term that held it.
    struct StunRetry {
      ConnectionId stunner = 0;
      std::uint64_t at = 0;
      std::string why;
    };
    std::optional<StunRetry> stun_retry;
    // Boss turns (boss_turn_us): when its current fight began; 0: not in one.
    std::uint64_t fight_began = 0;
    // fix-528 phase 1: a boss root's fight, for its `boss fight:` line (every boss_fight_line_us while it changes, and
    // once at its end: its finish or forget). Owner changes by the rule that asked; stuns by a copy given or refused
    // by the first term that failed (stunner unfit, finish, ask pending, owner hit, cooldown).
    struct FightLog {
      std::uint32_t turn = 0, stun = 0, finder = 0, unready = 0, other = 0;
      // boss_one_owner: of 'other', the hand-overs from an unfit owner and from one that left (its one-owner line).
      std::uint32_t unfit = 0, gone = 0;
      std::uint32_t stuns_asked = 0, stuns_given = 0;
      std::uint32_t refused_cooldown = 0, refused_owner_hit = 0, refused_pending = 0, refused_unfit = 0,
                    refused_finish = 0;
      // fix-boss-sync-0144: refused stuns asked again (boss_stun_retry_us): given, met by the owner's own stun, lapsed.
      std::uint32_t again_given = 0, again_met = 0, again_lapsed = 0;
      // fix-dodongo-roll-0144: stuns by a copy kept with the owner by its row (TurnRule::stun_stays): the owner's game
      // replays them. one_owner_said: its log line said this fight.
      std::uint32_t kept_one_owner = 0;
      std::uint32_t kept_unreplayed = 0;  // of those, with no hit record: nothing to replay, that stun is lost
      bool one_owner_said = false;
      std::uint64_t said_at = 0;
      bool changed = false;  // since its last line
      bool ended = false;    // its end line said (until it is alive again)
    };
    FightLog fight_log{};
    // Boss turns, the attack edge (boss_turn_edge_us): as of its owner's latest sample of this epoch.
    bool attack_read = false;         // the owner reads its attacks (object_state::attack_read)
    bool battle_manager = false;      // row 222: a game said it is a battle manager (object_presence::battle_manager)
    std::set<ConnectionId> grabbed;   // row 232: games whose own Link a summoned piece of it holds (grabbed_here)
    bool attacking = false;           // in its attack sequence
    std::uint16_t attack_epoch = 0;   // the epoch those two are of
    std::uint64_t attack_ended_at = 0;  // its newest attack's end in that epoch; 0: none
    // design-boss-part-targets S1: its attack ends since its last change of owner (reset by change_owner and by a
    // new epoch in its samples), for an own part's rotation (the root's turn_rule count).
    std::uint32_t attack_ends = 0;
    // design-boss-part-targets 6a: a group root's owner says a joined order is out to its parts (object_state::
    // parts_join, its latest sample of this epoch; a new owner's first sample says it again). join_hold: set with it,
    // cleared once the bit is gone and no own part of the root is mid-attack (the parts' rotation waits for that).
    bool parts_join = false;
    bool join_hold = false;
    // Row 215: its finish was logged (a boss root at life 0 or in its death, kept by its owner's game); cleared
    // when it is no longer in one (a refill for its next phase), so the next finish logs again.
    bool finish_noted = false;
    std::uint64_t attack_began_at = 0;  // when its running attack began (attack_hold_max_us); 0: none
  };
  using Objects = std::map<protocol::ObjectId, Object>;

  void on_player_name(ConnectionId id, Connection& c, const std::string& nickname);  // PLAYER_NAME
  void on_whisper(ConnectionId id, Connection& c, protocol::Message& message);  // WHISPER
  void on_hello(ConnectionId id, Connection& c, const protocol::Hello& hello,
                std::uint64_t now_us);
  void on_join_proof(ConnectionId id, Connection& c, const protocol::JoinProof& proof,
                     std::uint64_t now_us);
  // The checks after the password, then WELCOME (or, with approve_joins,
  // the hold; `approved`: the host has let it in).
  void admit(ConnectionId id, Connection& c, const protocol::Hello& hello,
             std::uint64_t now_us, const std::optional<protocol::PlayerKey>& player_key,
             bool approved = false);
  // Host approval (docs/protocol.md "Host approval"): holds the joiner and
  // asks the host; the host's answer; the knock over (left or no answer);
  // every held joiner turned away when the host leaves.
  void hold(ConnectionId id, Connection& c, const protocol::Hello& hello,
            const std::optional<protocol::PlayerKey>& player_key, std::uint64_t now_us);
  void on_join_allow(ConnectionId id, const protocol::JoinAllow& a, std::uint64_t now_us);
  void knock_over(const Connection& c);
  void refuse_held(std::uint64_t now_us, const std::string& why);
  std::uint16_t knock_wait_s() const;
  // A player in has this key (a copied kit): not the player the host let in.
  bool key_in_use(const std::optional<protocol::PlayerKey>& key) const;
  // Split screen (docs/protocol.md, "Local players").
  void on_local(ConnectionId id, Connection& c, const protocol::Message& message, std::uint64_t now_us);
  void local_join(ConnectionId id, Connection& c, const protocol::LocalJoin& j, std::uint64_t now_us);
  std::optional<ConnectionId> local_player(ConnectionId parent, std::uint8_t seat) const;
  std::vector<ConnectionId> local_players(ConnectionId parent) const;
  // Whether a and b are one game's (the same connection, or its local players).
  bool same_game(ConnectionId a, ConnectionId b) const;
  // After the rate check (on_player_message, or a deferred one from tick).
  // received_us: when it reached us (now_us, or a deferred one's arrival).
  // scene_ok: a scene relay's scene was the sender's as it came (arrival_scene_ok).
  void dispatch_player_message(ConnectionId id, Connection& c, std::uint8_t channel, protocol::Message& message,
                               std::uint64_t now_us, std::uint64_t received_us, bool scene_ok = true);
  // fix-scene-relay-order-0143: as a message comes (before it may wait), whether a scene relay (DUNGEON_EVENT,
  // SWITCH_STATE, PLATFORM_CLOCK, PLATFORM_COUNTER) names the newest scene its sender has named; true for any other.
  bool arrival_scene_ok(Connection& c, const protocol::Message& message);
  // Notes a scene the player named (named_scene); false when it is the one it left before the newest (late).
  static bool name_scene(Connection& c, const std::string& scene);
  // Relays a scene relay to the others in scene, and keeps it scene_relay_late_us for players still coming in.
  void relay_to_scene(const std::string& scene, ConnectionId from, std::uint8_t channel, const protocol::Message& m,
                      std::uint64_t now_us);
  // A player who has just come into scene gets the kept relays it missed.
  void replay_scene_relays(ConnectionId id, const std::string& scene, std::uint64_t now_us);
  // Handles a player's deferred reliable messages while its budget allows (tick).
  void run_deferred(std::uint64_t now_us);
  void on_player_message(ConnectionId id, Connection& c, std::uint8_t channel,
                         protocol::Message& message, std::size_t bytes, std::uint64_t now_us);
  void on_join_partner(ConnectionId id, Connection& c, protocol::JoinPartner& j);
  void on_flag_set(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t received_us);
  void on_flag_state(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  void on_flag_load(Connection& c, const protocol::FlagLoad& load);
  void on_flag_delta(ConnectionId id, Connection& c, protocol::FlagDelta delta);
  void on_flag_delta_ack(ConnectionId id, protocol::FlagDeltaAck ack);
  void on_flag_snapshot(ConnectionId id, Connection& c, const protocol::FlagSnapshot& part);
  // The host loaded a save (its FLAG_RESET; docs/flags.md, "Saves"). Every
  // session-wide state kept outside the flag table that the host's save
  // undoes is dropped here: add each owner's clear (locked doors' kept
  // breaks, the kills-late dead list, ...). Called once per FLAG_RESET.
  void on_host_reset(const std::vector<protocol::FlagEntry>& flags, std::uint32_t load, std::uint64_t now_us);
  void on_save(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  // A guest's newer save (design-rehost-newer-save-0153): what one connection may offer, and send once it is taken.
  static constexpr std::size_t kMaxSaveOffers = 2;
  static constexpr std::uint8_t kMaxSaveTakes = 2;   // (the second: the first did not arrive whole)
  static constexpr std::uint64_t kSaveTakeWindowUs = 60'000'000;
  void on_save_offer(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  Connection::SaveOffered* offered_part(Connection& c, const protocol::SavePart& part, std::uint64_t now_us);
  // Keeps an entry in the table; false when it is new and the table is full.
  bool keep_flag(const protocol::FlagEntry& e);
  void send_snapshot(ConnectionId to);
  void on_object_present(ConnectionId id, Connection& c, const protocol::ObjectPresent& p,
                         std::uint64_t now_us);
  void on_object_message(ConnectionId id, Connection& c, std::uint8_t channel,
                         protocol::Message& message, std::uint64_t now_us);
  void on_damage(ConnectionId id, Connection& c, protocol::Damage& d, std::uint64_t now_us);
  void on_pvp_mode(ConnectionId id, Connection& c, const protocol::PvpMode& m);
  void on_party_wait_mode(ConnectionId id, Connection& c, const protocol::PartyWaitMode& m);
  void on_difficulty(ConnectionId id, Connection& c, const protocol::Difficulty& m);
  // After a join or a leave: the automatic scaler's new values, to everyone
  // but `except` (the joiner, told already; the leaver). Nothing when the
  // values in force are the ones told before, as with the host's own choice.
  void tell_difficulty_change(ConnectionId except);
  void tell_difficulty_all();  // the same to every player
  // The players the automatic difficulty counts: in Heroes vs Villains the Heroes only (at least 1).
  std::size_t scaled_players() const;
  // SessionConfig::difficulty with its custom values kept within the sliders' ends.
  protocol::DifficultyChoice lobby_difficulty() const;
  // Boss values fixed at fight start (docs/protocol.md, "Difficulty").
  bool in_boss_room(const Connection& c, std::uint8_t boss_room) const;  // its game's, for a split-screen player
  std::size_t counted_players(std::uint8_t boss_room) const;
  void on_boss_hit(const Connection& c);
  void tell_boss_difficulty();
  // A scene's enemy count, one for every game in it (docs/protocol.md, "Difficulty", SCENE_ENEMIES).
  bool fix_scene_enemies(const std::string& scene);
  void fix_all_scene_enemies();
  void tell_scene_enemies(ConnectionId id, const Connection& c);
  void on_mods(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  // Seed gate (SessionConfig::seed_gate): the gate for a joiner against the host now; what REFUSED wrong_world says of
  // the host; the joiners who wait for the host's seed check, admitted or refused again (after the host's MOD_LIST,
  // a host change or a tick).
  protocol::JoinCheck world_check(const protocol::Hello& hello) const;
  protocol::JoinWorld host_world(protocol::WorldMismatch mismatch) const;
  void recheck_world_waits(std::uint64_t now_us);
  // Mods gate (SessionConfig::mods_gate): each joined player's list against the host's now; one still differing after
  // the grace is refused with mods_differ and closed. After every MOD_LIST and at each tick.
  void mods_gate_check(std::uint64_t now_us);
  void on_mod_data(ConnectionId id, Connection& c, protocol::ModData& data, std::uint64_t now_us);
  bool take_mod_data_slot(Connection& c, std::uint64_t now_us);
  void relay_mod_data(ConnectionId id, Connection& c, const std::string& mod_id, const std::string& key);
  void run_held_mod_data(std::uint64_t now_us);
  // The Lobby: the host's kick, ban and mutes (docs/protocol.md "Lobby").
  void on_lobby(ConnectionId id, const protocol::LobbyAction& a, std::uint64_t now_us);
  // A kick, ban or mute on player a.target, by the host (`actor`: its connection, which may not be its own target)
  // or by the server's console (no actor); `by` names who in the log. Empty: nothing to answer.
  std::optional<protocol::LobbyResultCode> apply_lobby(const protocol::LobbyAction& a,
                                                       std::optional<ConnectionId> actor, std::uint64_t now_us,
                                                       const char* by);
  std::uint8_t lobby_mutes_of(const Connection& c) const;
  // Who a player is to the Lobby: its player key (sealed in JOIN_PROOF, protocol 11) when it
  // sent one, a split-screen seat by its game's key and seat; the name only
  // without a key. Mutes and bans follow this, so a new name escapes nothing.
  std::string lobby_id(const std::string& nickname, const std::optional<protocol::PlayerKey>& key,
                       std::optional<ConnectionId> parent, std::uint8_t seat) const;
  std::string lobby_id(const Connection& c) const;
  // Whether this player may use the host's powers over the session (SessionConfig::dedicated: nobody may).
  bool hosts_rules(ConnectionId id) const { return !config_.dedicated && host_ && *host_ == id; }
  // fix-public-automod-0144: whether the server moderates by itself (auto-kick, /votekick): a public or dedicated game.
  bool self_moderated() const { return config_.public_game || config_.dedicated; }
  // A message refused that no honest game sends (what: "spawns", "host-only messages" ...): counted against the
  // player; at auto_kick_refusals in auto_kick_window_us the next tick kicks its game.
  void note_refused(Connection& c, const char* what, std::uint64_t now_us);
  // The kicks note_refused and on_mods asked for, by the server; and the votes whose time ran out.
  void run_auto_kicks(std::uint64_t now_us);
  void run_votes(std::uint64_t now_us);
  // A line from the server to every game in (CHAT with player 0: a game before 0.15.0 drops it), and the log.
  void say_to_all(const std::string& text);
  void say_to(ConnectionId id, const std::string& text);
  // /votekick N (or a name), a CHAT line the server takes (fix-public-automod-0144); never relayed.
  void on_vote_kick(ConnectionId id, Connection& c, const std::string& text, std::uint64_t now_us);
  // design-bot-flood-0144: the join guard (SessionConfig::seats_per_source ...): true: `c` may come in (and, when the
  // rules are for it, is counted); false: refused. And what it goes by: a game's network source ("": not known: this
  // PC's own address without a tag), whether a game in is a known player's (never a copied id: known by name only),
  // whether slow mode is on, its end, and "/kicknew N" (the console: no actor).
  bool join_guard(ConnectionId id, Connection& c, const std::string& nickname,
                  const std::optional<protocol::PlayerKey>& key, std::uint64_t now_us);
  std::string seat_source(const Connection& c) const;
  bool known_game(const Connection& c) const;
  bool slow_mode(std::uint64_t now_us) const { return now_us < slow_until_; }
  void end_slow_mode(const char* why);
  // A new player's game: never the host's of a hosted game, one on the host's PC, an admin's or a known player's.
  bool new_player_game(ConnectionId id) const;
  // The game whose seat a joiner may have (SessionConfig::idle_seat_us), none: nobody is idle that long.
  std::optional<ConnectionId> idle_new_game(std::uint64_t now_us) const;
  // When a game's player, or one of its split-screen players, last did something (Connection::active_at); a sample's
  // place, taken as a move when it is far enough from the last one.
  std::uint64_t game_active_at(ConnectionId game) const;
  static void note_place(Connection& c, const protocol::Vec3& at, std::uint64_t now_us);
  static constexpr double kActiveMoveM = 1.0;
  std::string kick_new(const std::vector<std::string>& w, std::optional<ConnectionId> actor, std::uint64_t now_us,
                       const char* by);
  // The game a connection belongs to (its parent for a split-screen seat).
  ConnectionId game_of(ConnectionId id) const;
  // A ban of a player known by name (no key, or a key another player had)
  // holds for that name whatever key comes with it.
  // design-perma-ban-0144: what the list knows c by (its proven ids, its old key, Steam, network; the server's own PC
  // parts taken out), the gate in admit() (true: it may go on; false: refused or held), today, whether a ban by
  // `actor` is kept (the console, or a game on the server's own PC), and the line the host sees once per ban and day.
  BanCandidate ban_candidate(const Connection& c, const std::optional<protocol::PlayerKey>& key) const;
  bool ban_gate(ConnectionId id, Connection& c, const protocol::Hello& hello,
                const std::optional<protocol::PlayerKey>& key, bool approved, std::uint64_t now_us);
  std::int32_t today() const;
  bool ban_kept_by(std::optional<ConnectionId> actor) const;
  void tell_turned_away(const std::string& nickname, const BanMatch& m);
  std::string ban_admin(const std::vector<std::string>& w);
  // Phase 3: an admin id's game (a server with no hosting game: the official game; its "admin" line, console /admin);
  // what this game may do with the list (lobby_bans bits: the host's game on the server's own PC, or an admin; 0: no
  // page); the page for it; the pushes due (each tick); the page's Unban / Let in anyway; a player turned away today
  // (the page's row, kept for Let in anyway: its player id never leaves the server); the console's /admin, /admins,
  // /unadmin.
  bool is_admin_game(ConnectionId id) const;
  std::uint8_t bans_flags(ConnectionId id) const;
  protocol::LobbyBans bans_page(const Connection& c, std::uint8_t flags) const;
  void send_bans(ConnectionId id, Connection& c, std::uint8_t flags);
  void push_bans();
  void on_lobby_ban_edit(ConnectionId id, Connection& c, const protocol::LobbyBanEdit& e);
  void note_turned_away(const Connection& c, const std::string& nickname, const BanMatch& m);
  std::string admins_admin(const std::vector<std::string>& w);
  // Phase 2: 4.3 step 5 is on (a ban kept, a host id, not dedicated, the host's row on); why a player is asked about;
  // a minute played; the newcomers door (open now?, a newcomer banned from the console, /newcomers).
  bool asks_new_players() const;
  std::string new_player_reason(const Connection& c) const;
  void count_known_minutes(std::uint64_t now_us);
  void remind_held_new_players(std::uint64_t now_us);
  bool newcomers_open(std::uint64_t now_us) const;
  void note_newcomer_ban(const Connection& t, std::uint64_t now_us);
  std::string newcomers_admin(const std::vector<std::string>& w, std::uint64_t now_us);
  bool lobby_banned(const std::string& id, const std::string& nickname,
                    std::optional<std::uint32_t> address, const std::string& source = {}) const;
  // design-lobby-sections-0144 phase 2: a Steam guest's ("m:" + 16 hex, its member id hashed with steam_salt_) first.
  // fix-public-kick-ban-0144: a relayed guest's source tag ("s:" + hex), or empty (not this PC's address, no port,
  // no relay link, or an old relay that sends none).
  std::string source_of(std::optional<std::uint32_t> address, std::optional<std::uint16_t> port) const;
  // Whether a public game's kick still holds this key, source or address out (kick_holds_).
  bool kick_held(const std::string& id, const std::string& source, std::optional<std::uint32_t> address,
                 std::uint64_t now_us) const;
  // What the wrong-password count goes by: the relay source, else "a:" + the address; empty: nothing.
  static std::string guess_key(std::optional<std::uint32_t> address, const std::string& source);
  void on_pvp_hit(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  // Heroes vs Villains (docs/heroes-villains.md): sides, takes and rounds in hv_.
  void on_possess_ask(ConnectionId id, Connection& c, const protocol::PossessAsk& m, std::uint64_t now_us);
  void on_raise_ask(Connection& c, const protocol::RaiseAsk& m, std::uint64_t now_us);
  // Its own game's BOSS_ROOM says it is in a boss room of its scene now.
  static bool in_boss_room(const Connection& c, std::uint64_t now_us);
  void hv_send(const HvResult& r);
  // Heroes vs Villains setup (design-hv-setup-menu-0144): the preflight from what the server holds, sent to all on a
  // change while staged or started (at most once a second); the stage to all when it changed; the host's HV_SETUP.
  protocol::HvPreflight hv_check() const;
  void hv_recheck(std::uint64_t now_us);
  void hv_tell_stage();
  protocol::HvSetup hv_setup_message() const;
  static constexpr std::uint64_t kHvPreflightGapUs = 1'000'000;  // HV_PREFLIGHT at most once a second
  void on_hv_setup(ConnectionId id, const protocol::HvSetup& m, std::uint64_t now_us);
  // PvP between two players: the side rules with the mode on, else PvP on.
  bool pvp_between(std::uint8_t attacker, std::uint8_t victim, std::uint64_t now_us) const;
  void on_dbno_mode(ConnectionId id, Connection& c, const protocol::DbnoMode& m);
  void on_dbno_revive(ConnectionId id, Connection& c, protocol::Message& message);
  void on_boss_heart(ConnectionId id, Connection& c, const protocol::BossHeart& m);
  // A player who can be given an object: not loading, paused, dead or downed.
  static bool busy(const Connection& c);
  void on_object_group(ConnectionId id, Connection& c, const protocol::ObjectGroup& g,
                       std::uint64_t now_us);
  // Row 149 (boss_stall_us): a boss root's owner sample, for the stall check.
  void note_hold(Object& o, const protocol::ObjectState& sample, std::uint64_t now_us);
  void on_fish_lure(Connection& c, const protocol::FishLure& m, std::uint64_t now_us);
  // Proximity voice: to the others in the speaker's scene within voice_range_m.
  void on_voice(ConnectionId id, const Connection& c, protocol::VoiceFrame& m, std::uint64_t now_us);
  // A fish's owner by the lures (issue 151): asks it over when another game's
  // lure is clearly better than its owner's.
  // unfit: its owner's game stands still (unfit_owner).
  void fish_owner(const protocol::ObjectId& oid, Object& o, ConnectionId owner, bool unfit,
                  std::uint64_t now_us);
  void on_status(Connection& c, std::uint8_t flags, std::uint64_t now_us);
  std::uint64_t silence_limit(const Connection& c) const;  // silence_limit_us
  // tick: a round that began stood_still_us late (fix-net-stall-drop-0143).
  void forgive_stood_still(std::uint64_t now_us, std::uint64_t stood_still_us, std::size_t transport_kept);
  void on_grass_cut(ConnectionId id, Connection& c, protocol::GrassCut& cut,
                    std::uint64_t now_us);
  // Forgets the cuts of a scene no joined player is in: the grass grows back
  // in a game that loads the scene again, so the cuts end with the last game
  // that still shows them.
  void forget_empty_grass(const std::string& scene);
  // WORLD_BREAK, WORLD_MOVE, WORLD_PLACE, WORLD_HIT (world.hpp keeps what is kept).
  void on_world(ConnectionId id, Connection& c, std::uint8_t channel, protocol::Message& message,
                std::uint64_t now_us);
  void forget_empty_world(const std::string& scene);
  void forget_empty_dead(const std::string& scene);
  void forget_empty_enemies(const std::string& scene);
  // A scene a player dropped from: kept until drop_kept_ says (scene_kept), even if the others walk out.
  void keep_dropped_scene(const std::string& scene, std::uint64_t now_us);
  void forget_dropped_scene(const std::string& scene);
  bool scene_kept(const std::string& scene) const;
  // A placed enemy listed by game `id`: true when it is dead for that game
  // (told now, or still its dying copy); false when it is alive for it.
  bool dead_for(ConnectionId id, Connection& c, const std::string& scene,
                const protocol::ObjectId& oid);
  // Whether a joined player is in this scene now.
  bool scene_has_player(const std::string& scene) const;
  // The player is in `scene` now; leaving another scene lets go of its
  // objects. Always true.
  // (Callers first ask stale_scene whether the message is a late one.)
  bool stale_scene(std::string& said, const Connection& c, const std::string& scene);
  bool set_scene(ConnectionId id, Connection& c, const std::string& scene,
                 std::uint64_t now_us);
  // Sends a player who entered a scene the OBJECT_SPAWNs still alive in it.
  void replay_spawns(ConnectionId id, const Connection& c);
  // Sends a player whose game just listed `oid` its owner's newest sample (design-sync-smoothness-0152 P6).
  void replay_sample(ConnectionId id, Connection& c, const protocol::ObjectId& oid, const Object& o,
                     std::uint64_t now_us);
  // The player no longer has the object loaded (unload, scene change, leave):
  // what it owns goes to another player who has it; a made object nobody
  // else has is removed, a placed one forgotten.
  void drop_presence(ConnectionId id, std::uint8_t number, const protocol::ObjectId& oid,
                     std::uint64_t now_us);
  // Lets go of everything the player has loaded or made.
  void drop_all_objects(ConnectionId id, std::uint8_t number,
                        const std::set<protocol::ObjectId>& present, std::uint64_t now_us);
  // The rules that run on the clock: answers that never came, groups,
  // owners that cannot play, the distance rule.
  void run_ownership(std::uint64_t now_us);
  // The end of the owner hold: each held object to the lowest player number
  // that lists it, announced to its scene.
  void end_owner_hold(std::uint64_t now_us);
  // Asks the owner to let go of it to `to`; finish_handover follows. False: not asked (no owner, `to` gone, or a
  // boss in its finish, keeps_finish).
  // `why`: the rule that asks, for the 'hand-over:' log line (change_owner).
  bool ask_handover(const protocol::ObjectId& oid, Object& o, ConnectionId to,
                    std::uint64_t now_us, std::string why);
  // SH5 (design-boss-sync-adult1) + design-boss-part-targets S1: the player a boss part with object_group::own_owner
  // should have, and why. Fills boss_parts::View (fit = not unfit, not unfit for a fight, loaded, ready for the root's
  // fight; held counts this root's own parts, an asked one for the player it goes to) and asks pick_part_owner: the
  // owner is kept while fit (even out: not with 2+ while a fit player holds none); at the part's own attack end,
  // after its root's turn_rule count and time, it goes round; unfit or no owner: the fewest held, nearest, lowest
  // number; nobody fit: the root's owner. Never tied to the root's owner otherwise. to: none when no root.
  boss_parts::Pick part_owner(const Object& o, ConnectionId owner, std::uint64_t now_us) const;
  // Its probe line: `boss part: <root actor> part <member actor> -> player <n> (<why>)`, one per hand-over asked.
  void log_part_move(const Object& o, ConnectionId to, const std::string& why);
  // Row 215: a boss root whose owner's last state says it is at life 0 or plays its death (anim::IsDeath).
  static bool boss_finishing(const Object& o);
  // Row 303: a boss whose owner's last state plays its wait before the fight (anim::IsPreBattle: Gohma's
  // 'Pre_Battle_*' on the ceiling, her 'Sleep'), at a life above 0.
  static bool pre_battle(const Object& o);
  // Issue 150: a boss whose owner's last state plays an event's animation (anim::IsEvent: Gohma's intro
  // 'C01-Enemy_DungeonBoss_Gohma-A-0'), at a life above 0: its owner's game runs that event's boss now.
  static bool plays_event(const Object& o);
  // Row 215: no boss changes owner in its finish (at life 0 or in its death): the game that runs the finish keeps
  // it to the end, whatever rule asks (hitter, turns, near, chase, unfit owner, unready). True: `o` (a boss or a
  // boss's part) stays. A part may still go to its boss's own owner (the group together). Only an owner that
  // leaves or unloads it gives it on (drop_presence: nobody else could run it).
  bool keeps_finish(Object& o, ConnectionId to);
  // fix-528 phase 1: the `boss fight:` line of a boss root (end: its finish or forget; else only every 30 s).
  static constexpr std::uint64_t kBossFightLineUs = 30'000'000;
  // design-flag-heal-0142: at most one FLAG_DIGEST (the host sends one every 15 s) or FLAG_DIGEST_ASK a player per 10 s.
  static constexpr std::uint64_t kFlagDigestEveryUs = 10'000'000;
  void log_boss_fight(Object& o, std::uint64_t now_us, bool end);
  // The owner answered (or never did: answer null) and the object moves.
  void finish_handover(const protocol::ObjectId& oid, Object& o,
                       const protocol::ObjectState* answer, std::uint64_t now_us);
  // Native puppets phase 2 (docs/native-puppets.md, docs/protocol.md "Bomb
  // hand-over").
  void on_bomb_take(ConnectionId id, Connection& c, const protocol::BombTake& m,
                    std::uint64_t now_us);
  // Native puppets phase 3 (docs/protocol.md "Player lift"): LIFT_ASK,
  // LIFT_ANSWER and LIFT_PLACE to the one player each names.
  void on_lift(ConnectionId id, Connection& c, protocol::Message& message,
               std::uint64_t now_us);
  // Native puppets phase 4 (docs/protocol.md "PvP on real bodies"):
  // PVP_STRIKE to its victim, PVP_RESULT to the victim's scene.
  void on_horse_hit(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  void on_pvp_strike(ConnectionId id, Connection& c, protocol::Message& message,
                     std::uint64_t now_us);
  void on_pvp_result(ConnectionId id, Connection& c, protocol::Message& message,
                     std::uint64_t now_us);
  void refuse_bomb(ConnectionId to, const protocol::ObjectId& oid, const Object* o,
                   protocol::BombRefusal why);
  // A made bomb whose owner lets go of it (left, changed scene): the
  // sharing game in its scene that goes on with it, if any.
  std::optional<ConnectionId> bomb_heir(const Object& o, ConnectionId except) const;
  // Gives the object to `next` (or nobody) with epoch + 1: HANDOVER_STATE to
  // the new owner, then OBJECT_OWNER to the scene.
  // Every owner change goes through here. A boss (or a boss group's root) or a battle manager logs
  // 'hand-over: ... why'.
  void change_owner(const protocol::ObjectId& oid, Object& o, std::optional<ConnectionId> next,
                    std::uint8_t old_owner, std::uint64_t now_us, const std::string& why);
  // Why unfit_owner / unfit_fight_owner holds (loading, downed, dead N s, paused N s), for the log.
  std::string unfit_why(const Connection& c, std::uint64_t now_us) const;
  // The best other player who has it loaded: the nearest when places are
  // known, then the lowest number. fit_only: none who is loading, paused or
  // dead.
  std::optional<ConnectionId> best_other(const Object& o, std::optional<ConnectionId> except,
                                         bool fit_only, std::uint64_t now_us) const;
  // An object left with no owner (not removed, not held, not made) that a game lists: to a game whose logic made it
  // (logic_owner) when one has it loaded, else, unless such a game's logic made it once (row 212: never to a copy),
  // to the best player who has it (best_other). True when it got one; the scene is told (change_owner).
  bool adopt_ownerless(const protocol::ObjectId& oid, Object& o, std::uint64_t now_us);
  // Who takes `o` when its owner `except` lets go: best_other, a fit player
  // first (report 138).
  std::optional<ConnectionId> next_owner(const Object& o, ConnectionId except,
                                         std::uint64_t now_us) const;
  // Row 212: of the games whose own logic made `o` (Object::own_logic), one that has it loaded, other than
  // `except`: a fit one first, then the lowest player number. None: no such game has it.
  std::optional<ConnectionId> logic_owner(const Object& o, std::optional<ConnectionId> except,
                                          std::uint64_t now_us) const;
  // Joined, in the object's scene and with it loaded.
  bool has_loaded(ConnectionId id, const Object& o) const;
  // Metres from the player's Link to the object; none when either place is
  // not known or the player's is stale.
  std::optional<double> distance_to(const Connection& c, const Object& o,
                                    std::uint64_t now_us) const;
  // The player's Link is known in `scene` (non-empty): its scene is that
  // one and its PLAYER_SAMPLE position is fresh.
  bool place_known_in(const Connection& c, const std::string& scene,
                      std::uint64_t now_us) const;
  // The same for a place between two PLAYERS (lifting, PvP): `scene` in either era counts, as both games draw
  // the other's puppet there (coop/protocol/scene_place.hpp). Objects keep place_known_in's exact scene.
  bool place_known_near(const Connection& c, const std::string& scene,
                        std::uint64_t now_us) const;
  bool unfit_owner(const Connection& c, std::uint64_t now_us) const;
  // Row 361: a rolling boss (anim::IsRoll in its owner's samples) stays with an unfit owner whose game still runs
  // the roll (not loading, not paused, not in a cutscene of its own: owner_cut), up to boss_roll_hold_max_us from the
  // roll's start; logs the hold once a roll.
  bool keeps_roll(Object& o, const Connection& owner, bool owner_cut, std::uint64_t now_us);
  // fix-kd-down-stall-0144: the same for a boss in its stun (anim::IsStun), up to boss_stun_hold_max_us.
  bool keeps_stun(Object& o, const Connection& owner, bool owner_cut, std::uint64_t now_us);
  // boss_one_owner: one busy test for a boss root with an unfit owner whose game still runs it: its roll or stun (as
  // above), or its attack (mid_attack, attack_hold_max_us); never for a loading, paused or cutscene-held owner.
  bool keeps_busy(Object& o, const Connection& owner, bool owner_cut, std::uint64_t now_us);
  // boss_one_owner: whether a boss root's fight began (marks Object::one_owner_fight); false with the key off.
  bool one_owner_fight(Object& o, ConnectionId owner, std::uint64_t now_us);
  // The same as the last tick left it, marking nothing: a boss root in a begun fight keeps its owner through a stun.
  bool begun_fight(const Object& root) const;
  // fix-boss-sync-0144: a refused boss stun asked again (Object::stun_retry, boss_stun_retry_us); true: asked now.
  bool retry_boss_stun(const protocol::ObjectId& oid, Object& o, std::uint64_t now_us);
  // The same for the owner of a boss or of an enemy in its fight, sooner (fight_owner_dead_us, fight_owner_paused_us).
  // Row 222 (option C): a boss group's root that a game says is a battle manager (object_presence::battle_manager:
  // Twinrova's KotakeKoumeBattleManager), with no root of its own. It changes owner only when its owner is
  // unfit (paused, dead, loading, gone) or unready, never by distance, a nearer player, a chase or a stun hit.
  bool orders_root(const Object& o) const;
  // design-deku-scrubs-231-0144: a NON-boss root a game flags battle_manager (the Scrub Brothers' group; no client
  // sends the bit on a non-boss otherwise). It moves only from an unfit owner, or from an unready owner (its Link
  // not in the fight) to a ready game; never by distance, a chase, a turn or a stun (DAMAGE 0).
  bool puzzle_root(const Object& o) const;
  // Row 232: a game whose own Link a summoned piece of this boss holds (object_presence::grabbed_here) while its
  // owner's game is not held: the boss's AI answers that grab only there. None while its owner is held too.
  std::optional<ConnectionId> grab_owner(const Object& o, ConnectionId owner, std::uint64_t now_us) const;
  // Row 306: a game whose own Link holds this non-boss object (object_presence::grabbed_here on it: a carried Cucco
  // or child Ruto) while its owner's does not. None while its owner holds it too.
  std::optional<ConnectionId> carry_owner(const Object& o, ConnectionId owner) const;
  // fix-trial-props-host-reload-0152: the player a Trial run's chest or pot belongs to: the host, whose run it is (a
  // new host takes the run over with it). None: no such prop, or no host is in.
  std::optional<ConnectionId> prop_keeper(const Object& o) const;
  bool unfit_fight_owner(const Connection& c, std::uint64_t now_us) const;
  // A boss's owner in a cutscene of its own for fight_owner_cutscene_us while the boss plays none of its own, is in
  // no attack, holds no Link of that game and has held one move that long (its AI stands in that event).
  bool owner_in_own_cutscene(ConnectionId owner, const Connection& c, const Object& o, std::uint64_t now_us) const;
  void mark_fight(Object& o, std::uint64_t now_us);
  bool in_fight(const Object& o, std::uint64_t now_us) const;
  // The owner hit it itself within boss_owner_hit_hold_us (issue 150).
  bool owner_hit_lately(const Object& o, std::uint64_t now_us) const;
  // attack_hold_max_us: its owner's attack runs (never moved but by a turn or an unfit owner).
  bool mid_attack(const Object& o, std::uint64_t now_us) const;
  // ai-turns: how many plain enemies in a fight this game owns (a turn goes to the near player with the fewest).
  std::size_t fighting_enemies(ConnectionId owner, std::uint64_t now_us) const;
  // Boss turns (boss_turn_us): the player whose turn it is now, if a boss
  // root in its fight is due for one at a calm moment.
  // design-boss-part-targets S2/S3: what a turn was due to, for its log line.
  struct TurnNote {
    bool part_edge = false;          // S3: a plain part's attack end (Bongo Bongo's hands), not the root's own
    std::uint32_t attack_ends = 0;   // attack ends with this owner (the root's, plus its plain parts' under S3)
    std::uint32_t per_turn = 1;      // the row's attack_ends_per_turn
  };
  std::optional<ConnectionId> next_turn(Object& o, ConnectionId owner, std::uint64_t now_us, TurnNote* note = nullptr);
  // Boss turns: the owner's attack edge from a sample of `epoch` (Object::attack_*).
  void note_attack(Object& o, std::uint16_t epoch, const protocol::ObjectState& sample, std::uint64_t now_us);
  // Not handed to `to` yet (counted): `to` gave `o` up less than
  // handover_back_us ago (any player who did, report 138), or `o` changed
  // owner that lately and its owner still stands within handover_chase_m of
  // it (the sticky target, report 138 / row 71).
  bool hands_back_soon(const Object& o, ConnectionId to, std::uint64_t now_us);
  // The game that has said longest (at least handover_chased_us) that its
  // copy of `o`, or of one of its members, chases its Link; not the owner.
  // with_unready: a game whose intro has not played counts too (row 303's pre-battle wait only).
  std::optional<ConnectionId> chased_by(const Object& o, ConnectionId owner,
                                        std::uint64_t now_us, bool with_unready = false) const;
  std::uint32_t group_of(const Object& o) const;
  protocol::ObjectOwner owner_message(const protocol::ObjectId& oid, const Object& o) const;
  // Takes it out of its group (its own members go free) and forgets it.
  void forget(Objects::iterator it);
  void unlink(const protocol::ObjectId& oid, Object& o);
  void announce_owner(const protocol::ObjectId& oid, const Object& o);
  // To the joined players in `scene`'s place, either era (none when it is empty): for what is between players.
  void send_to_place(const std::string& scene, std::optional<ConnectionId> except,
                     std::uint8_t channel, const protocol::Message& m);
  // To every joined player in `scene` but `except`; empty scene: everyone.
  void send_to_scene(const std::string& scene, std::optional<ConnectionId> except,
                     std::uint8_t channel, const protocol::Message& m);
  std::optional<ConnectionId> connection_of(std::uint8_t number) const;
  // cosmetic: LINK_SOUND, LINK_EFFECT, EMOTE (cosmetic_per_second's budget).
  bool within_rate(Connection& c, std::uint8_t channel, std::size_t bytes, std::uint64_t now_us, bool cosmetic = false,
                   bool object_pose = false);
  void on_object_pose(ConnectionId id, Connection& c, std::uint8_t channel, protocol::ObjectPose& pose,
                      std::uint64_t now_us);
  void count_rate_limited(const Connection& c, const protocol::Message& message);  // row 405: stats_.rate_limited(_by)
  // why: more for the server's log (which version is older), or empty.
  void refuse(ConnectionId id, Connection& c, protocol::RefuseReason reason,
              std::uint64_t now_us, const std::string& why = {},
              std::optional<protocol::JoinWorld> world = std::nullopt, bool logged = true);
  // fix-version-mismatch-told-0152: a game refused for its version (or its game build) may knock again and again, and
  // joining again cannot help. The log says it once per player name and version, with a count of the rest; the hosting
  // player's chat says `line` ("" nothing) once. A dedicated server has no host to tell: its log, once per
  // kVersionToldUs. `name` came before any password: checked, and the chat lines are capped.
  struct VersionTold {
    std::uint64_t since = 0;
    std::uint32_t again = 0;  // refusals since the last log line
    bool said = false;        // the host's chat has it
    protocol::RefuseReason reason{};
  };
  // True the first time (the log line is due).
  bool tell_version_once(protocol::RefuseReason reason, const std::string& name, const std::string& version,
                         const std::string& line, std::uint64_t now_us);
  void refuse_version(ConnectionId id, Connection& c, protocol::RefuseReason reason, std::uint64_t now_us,
                      const std::string& why, const protocol::Hello& hello);
  // The counts due (`all`: every one now, the session is empty).
  void count_version_refusals(std::uint64_t now_us, bool all = false);
  std::map<std::string, VersionTold> version_told_;
  std::uint64_t version_chats_since_ = 0;
  std::uint32_t version_chats_ = 0;
  // `why` goes into the log line: every drop says its reason.
  void remove_player(ConnectionId id, protocol::LeaveReason reason, std::uint64_t now_us,
                     const std::string& why = {});
  std::optional<ConnectionId> holder_of(const std::string& nickname) const;
  // `preferred` when free, else the lowest; a held seat's number only when no other is free (the caller ends the hold).
  std::uint8_t free_number(std::uint8_t preferred = 0) const;
  std::uint8_t max_players() const;  // config_.max_players, 1 to kMaxPlayers

  bool race_held(const protocol::Message& m);  // race mode drops it (counted)
  void send(ConnectionId to, std::uint8_t channel, const protocol::Message& m);
  static bool place_only(const protocol::Message& m);
  void send_to_place(ConnectionId from, const Connection& sender, std::uint8_t channel, const protocol::Message& m);
  void withhold(Connection& c, protocol::MessageType type);
  void send_to_others(ConnectionId except, std::uint8_t channel,
                      const protocol::Message& m);
  // PLAYER_SAMPLE and PLAYER_POSE: to each other player by interest.
  void send_streamed(ConnectionId from, const Connection& sender, std::uint8_t channel,
                     const protocol::Message& m, std::uint64_t now_us);
  void log(const std::string& line) const;
  // fix-spawn-grief-0144: whether the host's Trial of Courage run is on (its MOD_DATA "coop" "trial_run").
  bool trial_run_on() const;
  void log_ngplus();   // (Navi) New Game+: a log line when ngplus_now() moved
  // fix-spawn-grief-0144: a made OBJECT_SPAWN's check (spawn_guard): false = refused, counted, logged once a minute.
  void note_made_clash(Connection& c, const protocol::ObjectSpawn& spawn, const std::string& scene, std::uint64_t now_us);
  bool spawn_allowed(Connection& c, const protocol::ObjectSpawn& spawn, protocol::spawn_guard::Kind kind,
                     std::uint64_t now_us);
  // One refusal of the guard: counted on the player (guard_refusals) and logged once a minute per player.
  // toward_kick false: logged and counted, never toward the auto-kick (note_refused). fix-autokick-honest-world-changes-0151:
  // every refusal over a rate or a live cap (too fast, too many alive) passes false: an honest game reaches them.
  void guard_refused(Connection& c, const std::string& what, std::uint64_t now_us, bool toward_kick = true);
  // fix-spawn-grief-0144 (coordinator 19:40): a change to the world of the sender's scene, from that scene (or the one
  // it just left), near its Link (at: the place it names, none: not judged), at a game's rate. False = refused, or
  // (fix-regress-hookshot-0144) held: one for a scene its stream has not reached yet is kept in c.world_held.
  bool world_allowed(Connection& c, const std::string& scene, const protocol::Vec3* at, bool move, const char* what,
                     std::uint64_t now_us, const protocol::Message& message, std::uint8_t channel);
  // fix-regress-hookshot-0144: set_scene reached `scene`: the world changes held for it are judged now, as its own;
  // held ones for any other scene (or older than kWorldHeldUs) are dropped.
  void release_world_held(ConnectionId id, Connection& c, std::uint64_t now_us);
  void drop_world_held(Connection& c, const char* why, std::uint64_t now_us);
  // review-0144-bj: a placed announce from its owner: never a rename; a first one within its owner's cap and rate.
  bool placed_announce_allowed(ConnectionId id, Connection& c, const Object& o, const protocol::ObjectSpawn& spawn,
                               std::uint64_t now_us);
  // review-0144-bj: whether a spawn's place is too far from the sender's fresh Link place (kSpawnReachM) or not finite.
  bool spawn_far(const Connection& c, const protocol::ObjectSpawn& spawn, std::uint64_t now_us) const;
  static bool spawn_place_finite(const protocol::ObjectSpawn& spawn);
 public:
  // The client a joiner runs, for the server's log (docs/crossplay.md): its HELLO's build_id, printable ASCII only, at
  // most 48 characters; "unnamed" when none.
  static std::string client_label(const std::string& build_id);
  // Version refusals (tell_version_once):
  static constexpr std::uint64_t kVersionToldUs = 600'000'000;  // 10 minutes
  static constexpr std::size_t kMaxVersionTold = 32;            // names kept; those past it share one entry, untold
  static constexpr std::uint32_t kMaxVersionChats = 4;          // host chat lines per kVersionToldUs

 private:
  SessionConfig config_;
  std::string session_game_build_;  // set while players are in
  std::string session_release_;     // the first player's co-op release (coop_release), "" none; while players are in
  std::map<ConnectionId, Connection> connections_;
  // Steam guest links (SessionConfig::steam_links): the host helper's ports -> Steam members, and each offered pair
  // (a < b by id) with its link number, the players' numbers as offered, and which side said up.
  struct PeerPair {
    ConnectionId a = 0, b = 0;
    std::uint8_t number_a = 0, number_b = 0;
    std::uint16_t link = 0;
    bool up_a = false, up_b = false;
    bool poses_server_a = false, poses_server_b = false;   // PEER_LINK poses_by_server, by its sender
    bool put_down = false;   // a game saw the link later than the server path: ended, no new offer in this place
  };
  std::map<std::uint16_t, std::uint64_t> steam_members_;
  // design-lobby-sections-0144 phase 2: this session's random salt for a Steam guest's source tag ("m:" + a salted hash
  // of its member id, source_of): its bans and wrong-password count follow the Steam player, no id is ever kept or logged.
  std::uint64_t steam_salt_ = 0;
  std::vector<PeerPair> peer_pairs_;
  std::uint16_t next_peer_link_ = 0;
  std::uint64_t steam_member_of(const Connection& c) const;
  bool may_peer_link(ConnectionId a, const Connection& ca, ConnectionId b, const Connection& cb) const;
  bool peer_linked(ConnectionId from, ConnectionId to) const;
  bool peer_poses_by_server(ConnectionId from, ConnectionId to) const;
  // Steam ways
  std::uint64_t steam_host_ = 0;
  std::uint32_t next_path_ = 0;
  std::vector<SteamOrder> steam_orders_;
  std::map<std::uint64_t, std::uint64_t> steam_holds_;   // member -> until (steam_rejoin_hold_us)
  std::optional<std::uint16_t> steam_way_port_of(const Connection& c) const;
  void on_steam_here(ConnectionId id, Connection& c, const protocol::SteamHere& m);
  void offer_steam_path(ConnectionId id, Connection& c);
  void review_peer_links();
  void end_peer_link(std::size_t index, const char* why);
  void on_peer_link(ConnectionId id, const Connection& c, const protocol::PeerLink& m);
  ConnectionId next_local_id_ = kLocalPlayerIds;
  std::uint64_t joins_ = 0;   // players joined so far (Connection::joined_order)
  // The host's connection; set while players are in.
  std::optional<ConnectionId> host_;
  // The Lobby, by lobby_id (the player key; the name only without one), so a
  // muted or banned player who comes back, renamed or not, is still so;
  // cleared when the session empties. A ban keeps the address only for a
  // player without a key (a last resort: it keeps out everyone behind that
  // router), and never this PC's own (127.x: every relayed player).
  std::map<std::string, std::uint8_t> lobby_mutes_;
  // design-perma-ban-0144: the kept list (config_.ban_list or this run's), the id it hashes with, whether HOST_ID goes
  // out, and the "turned away" lines the host was told today (ban number, day: once per ban and day).
  std::shared_ptr<BanList> bans_;
  std::shared_ptr<const HostIdentity> ids_;
  std::set<std::pair<std::size_t, std::int32_t>> told_turned_away_;
  // Phase 3: today's turned-away players (newest last, at most protocol::kMaxTurnedAwayRows), the page's rows with Let
  // in anyway; their numbers; a version bumped on each change (the pushes).
  struct TurnedAway {
    std::uint16_t number = 0;
    std::int32_t day = 0;
    std::string name;
    std::string p;                      // its player id tag ("" an old game: it cannot be let in past a ban)
    protocol::BanWhy why = protocol::BanWhy::none;
    std::string other;                  // the banned player it matched
  };
  std::vector<TurnedAway> turned_away_;
  std::uint16_t turned_serial_ = 0;
  std::uint64_t turned_version_ = 0;
  // Phase 2: the players this host knows; when the last minute was counted and who was in then (a minute counts for a
  // player in at both ends); the newcomers door, closed until, the recent newcomer bans, and today's closings.
  std::shared_ptr<KnownPlayers> known_;
  std::uint64_t known_minute_at_ = 0;
  std::set<ConnectionId> minute_seen_;
  NewcomersDoor newcomers_ = NewcomersDoor::auto_close;
  std::uint64_t newcomers_closed_until_ = 0;
  std::vector<std::uint64_t> newcomer_bans_;
  std::uint32_t newcomers_closings_ = 0;
  std::int32_t newcomers_closings_day_ = 0;
  // This session's own bans (seats, a hand-over host's, a player a ban list could not take): gone when it empties.
  std::set<std::string> banned_ids_;
  std::set<std::uint32_t> banned_addresses_;
  // fix-public-kick-ban-0144: banned relayed guests by source tag (cleared with the bans), and a public game's kick
  // holds: lobby id, "s:" source or "a:" address -> until when (kept when the session empties; they run out).
  std::set<std::string> banned_sources_;
  std::map<std::string, std::uint64_t> kick_holds_;
  // fix-public-automod-0144: running /votekick votes, by the target's game; one each.
  struct KickVote {
    std::uint8_t number = 0;        // the target game's player number, as voted
    std::set<ConnectionId> voters;  // the voters' games
    std::uint64_t until = 0;
  };
  std::map<ConnectionId, KickVote> votes_;
  std::map<std::string, std::uint64_t> vote_starts_;  // a voter's source (relay tag, address) -> its last start
  static constexpr std::uint64_t kVoteWindowUs = 60'000'000;
  static constexpr std::uint64_t kVoteStartEveryUs = 120'000'000;
  static constexpr std::size_t kMaxKickHolds = 1024;
  // design-bot-flood-0144: the new players let in within new_join_window_us (when, and their source), the sources
  // turned away by the pace (when last), and until when slow mode is on (0: off). Kept when the session empties.
  struct NewJoin {
    std::uint64_t at = 0;
    std::string source;
  };
  std::vector<NewJoin> new_joins_;
  std::map<std::string, std::uint64_t> paced_sources_;
  std::uint64_t slow_until_ = 0;
  static constexpr std::size_t kMaxPacedSources = 256;
  RelaySource relay_source_;
  // Host approval, by lobby_id of a player key (never a name: a name is easy
  // to take): the keys the host let in (JOIN_KNOCK's known), and those it
  // said to remember, which get in without asking. Kept when the host
  // changes; forgotten when the session empties, as the bans.
  std::set<std::string> allowed_ids_;
  std::set<std::string> remembered_ids_;
  std::uint32_t next_knock_ = 1;
  // PvP now: config_.pvp until the host changes it; back to config_.pvp when
  // the session empties. `pvp_set_by_` is PVP_MODE's set_by (0: the server).
  bool pvp_ = false;
  std::uint8_t pvp_set_by_ = 0;
  // Wait for the party now, as pvp_ (docs/party-wait.md).
  bool party_wait_ = false;
  std::uint8_t party_wait_set_by_ = 0;
  // Down but not out now: config_.dbno until the host changes it; back to
  // it when the session empties.
  protocol::DbnoMode dbno_;
  // Each boss's one heart container (BOSS_HEART): the first claim the server
  // got, by boss. Kept while anyone is in (as the flags), so a claim that
  // comes late, or after the winner left, gets the same answer; forgotten
  // when the session empties.
  std::map<std::uint8_t, protocol::BossHeart> boss_hearts_;
  // The bosses whose death a game took (BOSS_SCENE outro_start), by boss and scene, as the outro_end a joiner is
  // told, so its game gets their beaten sets (G2, #241). Forgotten when the host loads a save and when the session
  // empties.
  std::map<std::pair<std::uint8_t, std::string>, protocol::BossScene> boss_beaten_;
  // bsc-scenes-ledger (design-boss-sync-complete phase 2): per boss fight (BOSS_SCENE's boss index; BOSS_ROOM's room
  // is the same index for the eight dungeon bosses), which games got its intro, its death (outro) and its end, from
  // the messages the games already send: BOSS_ROOM (every game in the room: in_room, intro_start/intro_end while the
  // intro or fight is on there, defeated) and BOSS_SCENE (intro_start/intro_end from the intro's starter, outro_start
  // from the death's, outro_end from every game whose own death event ended). After a proven death (outro_start) the
  // fight closes kLedgerAfterEndUs after the first outro_end (at most kLedgerOutroMaxUs after the death) with one
  // "boss end:" line and a "missing" line per player that lacks one, when 2+ players were in it. Intro and beaten are
  // judged only where a BOSS_ROOM of it came (Ganondorf and Ganon have no room: their death alone). A player who
  // leaves is dropped from it. Closed bosses take nothing more until the host loads a save or the session empties.
  // bsc-scenes-fix-close-0144: in a fight with a room, a player is judged only when in the fight at its death: its
  // last BOSS_ROOM before the death was not "left" (it walked out, died out of it, or never came past the dungeon's
  // other rooms), or its game ran the death (outro). The others are counted "away" on the end line, no missing line
  // (reports 973/999: "missing intro, outro, beaten" from a player who was not in the room at the kill).
  struct BossLedger {
    struct Mark {
      bool intro = false, outro = false, beaten = false;
      bool room = false;  // a BOSS_ROOM of it came from this player
      bool away = false;  // its last BOSS_ROOM before the death was "left"
    };
    std::string scene;          // BOSS_ROOM's dungeon, else BOSS_SCENE's scene
    bool room = false;          // a BOSS_ROOM of it came
    std::uint64_t close_at = 0;  // 0: no proven death yet
    std::map<std::uint8_t, Mark> players;  // by player number
  };
  static constexpr std::uint64_t kLedgerAfterEndUs = 30'000'000;
  static constexpr std::uint64_t kLedgerOutroMaxUs = 120'000'000;
  static constexpr std::size_t kMaxLedgers = 16;
  static constexpr std::uint8_t kLedgerRooms = 8;  // BOSS_ROOM rooms that are BOSS_SCENE's boss index
  void ledger_take(const Connection& c, const protocol::Message& message, std::uint64_t now_us);
  void ledger_close(std::uint64_t now_us);
  void ledger_forget();
  std::map<std::uint8_t, BossLedger> boss_ledger_;
  std::set<std::uint8_t> boss_ledger_closed_;
  // Difficulty (protocol/difficulty.hpp): the lobby's (SessionConfig::difficulty, automatic by default) until the
  // host chooses; the host's choice then stays whoever joins or leaves, a new host included. The lobby's again
  // when the session empties (lobby_difficulty). `difficulty_set_by_` is DIFFICULTY's set_by; `difficulty_told_`
  // the values the players in the session were last told.
  protocol::DifficultyChoice difficulty_;
  std::uint8_t difficulty_set_by_ = 0;
  protocol::DifficultyValues difficulty_told_;
  // The boss fights on now: boss room -> the players counted at its first hit.
  std::map<std::uint8_t, std::size_t> boss_fights_;
  std::uint8_t ngplus_logged_ = 0;  // (Navi) the New Game+ level the log said last (log_ngplus)
  // The host's last MOD_SETTINGS (docs/protocol.md, "Mods"): kept when the
  // host leaves until the new host sends its own; forgotten when the session
  // empties.
  std::optional<protocol::ModSettings> mod_settings_;
  bool race_ = false;  // race mode (coop/protocol/race.hpp): on until the session empties
  HeroesVillains hv_;  // Heroes vs Villains: the host's settings from MOD_SETTINGS; reset when the session empties
  std::optional<protocol::HvPreflight> hv_told_;  // the last HV_PREFLIGHT sent (none: not staged)
  std::uint64_t hv_told_us_ = 0;
  bool hv_pending_ = false;                       // a change waits for the once-a-second limit
  protocol::HvStage hv_stage_told_ = protocol::HvStage::off;
  std::size_t hv_villains_ = 0;  // the Villains the difficulty was last counted without
  // Every shared flag value the host has sent, by key. Kept when
  // the host leaves; forgotten when the session empties.
  std::map<protocol::FlagKey, protocol::FlagEntry> flags_;
  // design-reset-fence-seq-0144: each key a host save load set, with the load number of the FLAG_RESET part that
  // last set it, its value and when. A guest's change to it is refused while that guest's game has not acked the
  // number (Connection::load_acked), for at most reset_fence_us. Kept for the session: never more keys than flags_.
  struct ResetFence {
    std::uint32_t load = 0;
    std::uint32_t value = 0;
    std::uint64_t at_us = 0;
  };
  std::map<protocol::FlagKey, ResetFence> reset_fence_;
  std::uint32_t room_id_ = 0;   // this session's random id (FLAG_LOAD's room), never 0
  std::uint32_t load_seq_ = 0;  // the last load number given (one per relayed FLAG_RESET message)
  // fix-owed-counts-next-group-0152: the game id the last host named (MOD_SETTINGS, coop / game), "" none; kept over an
  // emptied session. game_wait_: the first host after one has not named its game yet. Another id than last_game_: a new
  // room, with the load numbers, the fence and count_seen_ started again (new_room).
  std::string last_game_;
  bool game_wait_ = false;
  static constexpr std::uint64_t kRoomWaitUs = 5'000'000;  // a guest waits at most this long for it
  void judge_game(const std::string& game);
  void new_room();
  void send_room(ConnectionId id);  // FLAG_LOAD (not to a split-screen player) and the join snapshot
  // design-progress-loss-0152 phase 3: each game's changes of each count (FlagDelta stream, key): the last one settled,
  // and the last one the others were told of (FLAG_ORIGIN). Kept over a host change and an emptied session, so a change
  // sent again is never added twice; the oldest go past kMaxCountStreams.
  struct CountSeen {
    std::uint32_t settled = 0;
    std::uint32_t told = 0;
  };
  using CountStream = std::pair<std::uint64_t, protocol::FlagKey>;
  static constexpr std::size_t kMaxCountStreams = 4096;
  std::map<CountStream, CountSeen> count_seen_;
  std::deque<CountStream> count_order_;
  CountSeen& count_seen(std::uint64_t stream, const protocol::FlagKey& key);
  // The host's whole table is in (its snapshot or a FLAG_RESET since it hosts): only then is a player's count change
  // passed to it. One that came before would be overwritten by the server's answer to that table.
  bool host_table_in_ = false;
  void set_host(std::optional<ConnectionId> id);
  // The count's total as the server has it, as an ack's entry.
  protocol::FlagEntry count_total(const protocol::FlagKey& key) const;
  std::set<std::uint8_t> reset_fence_logged_;  // players whose refusal was logged since the last reset
  std::set<std::uint8_t> reset_fence_timeout_logged_;  // players whose timed-out fence was logged since then
  // Shared objects, by id. Forgotten when no game has them loaded.
  Objects objects_;
  std::uint32_t next_serial_ = 1;
  std::uint64_t ownership_checked_at_ = 0;
  // The owner hold (owner_hold_us): until when, from the session's first
  // object listing (0: not started), and whether its objects got owners.
  std::uint64_t owner_hold_until_ = 0;
  bool owner_hold_done_ = false;
  // The field grass cut in each scene (GRASS_CUT), oldest first, at most
  // kMaxGrassCuts a scene; sent to a player who enters the scene. Forgotten
  // when no player is in the scene.
  std::map<std::string, std::deque<protocol::GrassCut>> grass_;
  // design-drop-owner-roll-0142 P1: per scene, each drop source and the player number of the game that sent its first
  // sourced DROP_SPAWN (its roller); forgotten with the grass (forget_empty_grass), at most kMaxDropSources a scene.
  std::map<std::string, std::map<protocol::ObjectId, std::uint8_t>> drop_sources_;
  static constexpr std::size_t kMaxDropSources = 1024;
  // fix-scene-relay-order-0143: DUNGEON_EVENT, SWITCH_STATE and STORY_RUNS relayed in the last scene_relay_late_us, oldest first,
  // with the players that had them (relay_to_scene, replay_scene_relays).
  struct SceneRelay {
    std::string scene;
    ConnectionId from = 0;
    std::uint8_t channel = 0;
    std::vector<std::uint8_t> bytes;
    std::uint64_t at = 0;
    std::vector<ConnectionId> had;
  };
  std::deque<SceneRelay> scene_relays_;
  // Placed enemies killed in a scene (issue 133, docs/objects.md "Kills for
  // late entrants"): who saw it die (the games that had it loaded, and
  // whether each still lists its dying copy) and where. A game that did not
  // see it die gets OBJECT_REMOVE dead when it lists it. A witness that lists
  // it again after it left its list respawned it (a room loaded again): the
  // record goes. Forgotten when no player is in the scene.
  struct Dead {
    std::map<ConnectionId, bool> witnesses;  // true: still lists it
    protocol::Vec3 position{};
    std::uint8_t by = 1;  // the player whose game said it died (the sender field)
  };
  std::map<std::string, std::map<protocol::ObjectId, Dead>> dead_;
  static constexpr std::size_t kMaxDeadPerScene = 1024;
  // The enemy count every game in a scene plans its extra enemies with (fix_scene_enemies). Kept as dead_: until
  // nobody is in the scene. Not save state: a host's save load leaves it.
  std::map<std::string, std::uint16_t> scene_enemies_;
  // Scenes whose last player dropped, and until when their breaks, grass and kills are kept for its rejoin
  // (drop_keep_us). At most kMaxDropKept: the one ending first goes.
  std::map<std::string, std::uint64_t> drop_kept_;
  static constexpr std::size_t kMaxDropKept = 32;
  // P6: at most this many samples replayed to one player in a window (a full room is under 100 objects).
  static constexpr std::size_t kSampleReplaysMax = 256;
  static constexpr std::uint64_t kSampleReplayWindowUs = 1'000'000;
  static constexpr std::size_t kHeldHitsMax = 16;  // per object, through the owner hold
  WorldStore world_;
  std::vector<Action> actions_;
  Stats stats_;
  // Wrong join passwords by address (max_wrong_passwords). An entry goes
  // when its window and its block are both over (tick sweeps them), so the
  // map holds only addresses that guessed wrong in the last minute or two.
  struct WrongGuesses {
    std::uint32_t count = 0;
    std::uint64_t first_at = 0;       // the first wrong guess of this window
    std::uint64_t blocked_until = 0;  // 0: not blocked
  };
  std::map<std::string, WrongGuesses> wrong_guesses_;  // by guess_key
  // The host changed the join password (set_join_password): for each player in
  // then, or dropped and not back yet (departed_), by its rejoin token (both,
  // Connection::shown_token), the password its game knows. Taken only with
  // that token; a player that left or was kicked loses it; at most
  // kMaxOldPasswords, the oldest go first.
  struct OldPassword {
    protocol::RejoinTokenBytes token{};
    std::string password;
  };
  std::vector<OldPassword> old_passwords_;
  static constexpr std::size_t kMaxOldPasswords = 64;
  // A stay-rejoin after a host's save load (fix-rejoin-stale-save-0143): a game that drops and comes back by itself
  // keeps playing (its join is a stay, coop_auto_rejoin.h AfterJoined), so it never takes the host's save at its join.
  // A load the host made while it was away (its FLAG_RESET, BOSS_ALIVE and save went to the others, or into its dead
  // connection) is made up to it when it shows its rejoin token: the table as the host's FLAG_RESET, the host's last
  // BOSS_ALIVE and a SAVE_ASK in its name (resync_rejoiner). Kept by rejoin token for a lost connection (timed out),
  // when it was last heard; at most kMaxDeparted, the oldest go first; forgotten when the session empties.
  struct Departed {
    protocol::RejoinTokenBytes token{};
    std::optional<protocol::RejoinTokenBytes> shown_token{};  // as Connection's: its game may still hold this one
    std::string proved_password{};                            // as Connection's, for set_join_password
    std::uint64_t last_heard = 0;   // (dropped with shown_token set: its missing_since)
    std::uint64_t in_since = 0;
    std::uint32_t load_acked = 0;  // the last host load its game said it has; 0: not known
    // design-player-left-hold-0153: its seat waits for it until then. number 0: no more (back, given away, time over);
    // the rest of the record stays for a later return. A restarted game has no token: it is known by name, key and
    // address together (as in admit), and gets the seat only.
    std::uint8_t number = 0;
    std::uint64_t until = 0;
    std::string nickname{};
    std::optional<protocol::PlayerKey> player_key{};
    std::optional<std::uint32_t> address{};
    std::string source{};   // as Connection's
  };
  // The seat kept for this joiner, taken out of its record; 0: none.
  std::uint8_t take_seat(const Connection& c, const std::string& nickname,
                         const std::optional<protocol::PlayerKey>& player_key);
  bool seat_held(std::uint8_t number) const;
  // The hold on `number` ends without its player: the Heroes vs Villains place goes. Nothing when it is not held.
  void end_seat_hold(std::uint8_t number, std::uint64_t now_us, const char* why);
  void end_seat_holds(std::uint64_t now_us);  // the times that are over
  std::vector<Departed> departed_;
  static constexpr std::size_t kMaxDeparted = 64;
  // The host's last save load (its last FLAG_RESET), 0: none this session; and the BOSS_ALIVE that followed it.
  std::uint64_t last_host_load_us_ = 0;
  std::optional<protocol::BossAlive> last_boss_alive_;
  // The host's last save sent to every guest for its load (SAVE_PART host_load), a kept load's too (row 360).
  std::uint64_t last_host_save_us_ = 0;
  // A load this close before the player was last heard may still have been lost with its connection: made up too, unless
  // its game said it has it (resync_rejoiner, `acked`). All of it is the group's present state.
  static constexpr std::uint64_t kLoadMissedMarginUs = 2'000'000;
  // `acked`: the last load its old connection said it has; that load is not reset a second time (a reset drops the
  // count changes its game still owes), the rest of it is still sent.
  void resync_rejoiner(ConnectionId id, Connection& c, std::uint64_t away_since, std::uint32_t acked);
  void forget_old_password(const protocol::RejoinTokenBytes& token);
  void keep_old_password(const protocol::RejoinTokenBytes& token, const std::string& password);
  // `c` left or was kicked: what it left behind at an earlier drop (it came back without that token) is no way back with
  // an old password either. Known by its player key, or by address and name; for a kick by the address alone (a new name
  // and key cost nothing), so someone else who dropped from there needs the new password too.
  void forget_dropped_passwords(const Connection& c, bool kicked);
  void note_got_in(Connection& c);  // its PING or PONG came: with both, the token it showed is spent
  static constexpr std::size_t kMaxWrongGuessAddresses = 4096;
  // Counts a wrong proof from `address`; blocks it at the limit.
  void note_wrong_password(const Connection& c, std::uint64_t now_us);
};

}  // namespace coop::server
