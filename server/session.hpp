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

#include "coop/protocol/codec.hpp"
#include "boss_parts.hpp"
#include "coop/protocol/messages.hpp"
#include "heroes_villains.hpp"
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
  // Bans the host made in earlier sessions, kept by their player key (lobby
  // ids "k:<hex>", the host's ban file): in force from the start and kept when
  // the session empties. Names are never kept (one is easy to change, and
  // someone else may have it).
  std::vector<std::string> kept_bans;
  // Players on the host's own network join without the password
  // (docs/protocol.md "Same network"): a proof with the same-network key
  // (protocol::kSameNetworkPassword) is taken from a private address only
  // (is_same_network). Off: everyone needs the join password, as before.
  bool same_network_open = false;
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
  std::uint64_t silence_timeout_us = 10'000'000;  // nothing heard from a player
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
  // again). For this long after a reset, a guest's change to a flag the reset set is refused, unless it is the
  // reset's own value or a count change. 0: off.
  std::uint64_t reset_fence_us = 2'000'000;
  // VOICE_FRAME (channel 5) has a budget of its own, so talking never takes
  // the poses' and samples' messages: 50 frames a second, bursts of twice.
  std::uint32_t voice_per_second = 60;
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

// Close the connection once what was queued for it has gone out.
struct DisconnectAction {
  ConnectionId who = 0;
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
  // The Lobby (docs/protocol.md "Lobby"): the host's kicks, bans and mutes.
  std::uint64_t lobby_done = 0;      // LOBBY_ACTIONs carried out
  std::uint64_t lobby_refused = 0;   // LOBBY_ACTION from a player who does not host
  std::uint64_t lobby_banned = 0;    // HELLOs and LOCAL_JOINs refused: a banned player
  std::uint64_t lobby_bad_key = 0;   // a sealed player key that did not open: the player is known by name
  std::uint64_t lobby_shared_key = 0;  // a player key another player in has too (a copied kit): by name
  std::uint64_t lobby_mutes_kept = 0;  // ... from the same address: it kept that player's mutes (a restart)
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
  std::uint64_t whispers_relayed = 0;  // WHISPER handed to its target's game
  std::uint64_t whisper_dropped = 0;   // WHISPER muted, to nobody, to the sender, or to a seat of the sender's game
  std::uint64_t voice_muted = 0;     // VOICE_FRAME from a player the host muted: dropped
  // Boss heart containers (docs/protocol.md, "Boss cutscenes").
  std::uint64_t boss_hearts_given = 0;     // first claims: one BOSS_HEART given to everyone
  std::uint64_t boss_hearts_late = 0;      // later claims of a decided boss, answered to their sender
  std::uint64_t boss_hearts_refused = 0;   // a "given" from a client
  std::uint64_t boss_alive_relayed = 0;    // BOSS_ALIVE from the host, to everyone else (row 159)
  std::uint64_t boss_alive_refused = 0;    // BOSS_ALIVE from a player who is not the host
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
  std::uint64_t host_resets = 0;   // FLAG_RESETs from the host (its save load)
  // The host's save (docs/protocol.md, "Save transfer"): SAVE_ASKs passed to
  // the host, SAVE_PARTs passed on (both in relayed too), and either refused
  // (an ask from the host or with no host, a part not from the host or for a
  // player not here).
  std::uint64_t save_asks = 0;
  std::uint64_t save_parts = 0;
  std::uint64_t save_refused = 0;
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
  std::uint64_t boss_kept_from_unready = 0;  // row 189: ticks a ready, unfit owner's boss was not asked to an unready game
  std::uint64_t boss_finish_kept = 0;  // row 215: hand-overs of a boss in its finish not made (asked or answered)
  std::uint64_t kept_by_logic = 0;      // row 212: a hand-over to a game whose logic did not make it, refused
  std::uint64_t back_to_logic = 0;      // row 212: asked back to a game whose logic made it
  std::uint64_t boss_to_ready = 0;       // a boss asked from a game that has not played its intro to one that has
  std::uint64_t boss_to_finder = 0;      // row 303: a boss in its pre-battle wait asked to the player whose copy claims it
  std::uint64_t boss_kept_after_event = 0;  // issue 150 (NEXT2-54): ticks a boss just out of its owner's event was kept (boss_after_event_hold_us)
  std::uint64_t boss_kept_in_event = 0;  // issue 150: ticks a boss playing its owner's event (its intro) was not asked away by a near player or a chase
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
  std::uint64_t lifts_not_young = 0;      // LIFT_ASK answered not_young / LIFT_PLACE dropped: not a child Link
  std::uint64_t pvp_strikes_relayed = 0;  // PVP_STRIKE passed on to its victim
  std::uint64_t pvp_strikes_dropped = 0;  // PvP off, not native, other scene, no fresh place, not its object
  std::uint64_t pvp_strikes_flood = 0;    // past kPvpStrikesPerSecond from one attacker
  // Heroes vs Villains (docs/heroes-villains.md).
  std::uint64_t hv_hits_dropped = 0;      // PVP_STRIKE / PVP_HIT between one side, or from or to a spirit
  std::uint64_t hv_dropped = 0;           // POSSESS_STATE not the sender's possession; ROUND_STATE not the host's
  std::uint64_t hv_takes = 0;
  std::uint64_t hv_take_refused = 0;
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
  std::uint64_t owners_refreshed = 0;     // OBJECT_OWNER repeated (owner_refresh_us)
  std::uint64_t owners_held = 0;          // objects given their first owner after owner_hold_us
  std::uint64_t stale_scenes = 0;
  // Interest (SessionConfig::near_distance): streamed messages not sent to a
  // player (far, another scene), poses held back by the upload cap, and the
  // stream bytes that were sent.
  std::uint64_t interest_skipped = 0;
  std::uint64_t upload_capped = 0;
  std::uint64_t stream_bytes = 0;         // a late message's old scene, not taken back
  std::uint64_t group_links = 0;          // OBJECT_GROUP entries taken
  std::uint64_t group_refused = 0;        // OBJECT_GROUP entries turned away
  std::uint64_t late_removes = 0;         // a kill from the owner before, taken
  std::uint64_t dead_told = 0;            // a placed enemy's kill told to a game that came later
  std::uint64_t dead_respawned = 0;       // a witness's game listed a killed enemy again
  std::uint64_t dead_unkept = 0;          // a kill not kept: the scene's list was full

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
  bool connected(ConnectionId id, std::uint64_t now_us,
                 std::optional<std::uint32_t> address = std::nullopt);

  // One packet from a connection on a channel.
  void received(ConnectionId id, std::uint8_t channel,
                std::span<const std::uint8_t> bytes, std::uint64_t now_us);

  // The transport lost the connection. A player who was in is reported to
  // the others as left, or as timed out when nothing was heard from them for
  // half the silence timeout or more (ENet does not say which it was).
  // `link` (the transport's view: round trip, loss) goes into the log line.
  void disconnected(ConnectionId id, std::uint64_t now_us, const std::string& link = {});

  // Timeouts and the server's own PINGs. Call often (every few ms).
  void tick(std::uint64_t now_us);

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
  // The bans by player key now (the kept ones and this session's), for the
  // host's ban file; sorted.
  std::vector<std::string> key_bans() const;
  // The server console's moderation (coop_server --dedicated, docs/official-game.md): "/players" (number, name, a
  // short key id, never an address), "/kick N", "/ban N", "/unban KEYID" (its first 8 or more hex digits),
  // "/mute N voice|chat", "/unmute N voice|chat". Returns what to print. Acts as the host would, on anyone (the
  // session's host player too); a ban by key is kept as the host's (key_bans()).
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
  // (Navi) New Game+: the hosting game's level (protocol/difficulty.hpp
  // ngplus_difficulty), on top of the difficulty in force; a change is told
  // to everyone at once. 0: none. Only the in-game host's server sets it.
  void set_ngplus(std::uint8_t level);
  std::uint8_t ngplus() const { return ngplus_; }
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
    };
    std::deque<Deferred> deferred;
    std::size_t deferred_bytes = 0;  // the raw_bytes of deferred, all told
    double unreliable_budget = 0;
    double object_budget = 0;  // row 405: channel 4's own (object_samples_per_second)
    double voice_budget = 0;
    // Proximity voice: the speakers this player hears now, by number, and
    // when each one's last frame was passed on (voice_max_speakers).
    std::map<std::uint8_t, std::uint64_t> voices_heard;
    double byte_budget = 0;
    std::uint64_t budget_time = 0;
    std::optional<std::uint32_t> address;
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
    // Once joined: the join password its game proved (the session's, or an old
    // one on a rejoin): what that game tries again when it drops.
    std::string proved_password;
    std::uint8_t number = 0;  // 1 to max_players once joined
    // When it joined, in order (Session::joins_): the host passes to the
    // earliest joiner still in (a number can be a newer player's, freed).
    std::uint64_t joined_order = 0;
    std::string nickname;
    // Its last MOD_LIST, with its number (docs/protocol.md, "Mods").
    std::optional<protocol::ModList> mods;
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
    std::deque<std::pair<std::string, std::string>> mod_data_held;
    // The scene the player is in, from its latest OBJECT_PRESENT or
    // PLAYER_SAMPLE scene; empty while not known.
    std::string scene;
    // The scene each of its two streams said last (see stale_scene).
    std::string sample_scene;
    std::string present_scene;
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
    // As a hitter: when its last HORSE_HITs came (the last second).
    std::deque<std::uint64_t> horse_hit_times;
    // CHAT and WHISPER: when its last lines came (the last kChatWindowUs).
    std::deque<std::uint64_t> chat_times;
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
    // Games that take boss turns (object_presence::takes_turns): an older build is never given a turn.
    std::set<ConnectionId> takes_turns;
    // Row 212: games whose own level logic made it (object_presence::own_logic). Not empty: it is owned only by
    // one of them (ask_handover refuses the others; run_ownership asks it back; its owner leaving gives it to
    // another of them, or removes it when none is left).
    std::set<ConnectionId> own_logic;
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
    // DAMAGE passed on lately: the life before the first, and their sum.
    std::optional<std::int32_t> hit_base;
    std::int64_t hit_sum = 0;
    std::uint64_t hit_at = 0;
    std::uint64_t hero_hit_at = 0;  // a Hero's DAMAGE on it while a Villain is in it; 0: none
    std::uint64_t owner_hit_at = 0;  // the owner's own hit (its samples' life fell); 0: none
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
    // Boss turns (boss_turn_us): when its current fight began; 0: not in one.
    std::uint64_t fight_began = 0;
    // fix-528 phase 1: a boss root's fight, for its `boss fight:` line (every boss_fight_line_us while it changes, and
    // once at its end: its finish or forget). Owner changes by the rule that asked; stuns by a copy given or refused
    // by the first term that failed (stunner unfit, finish, ask pending, owner hit, cooldown).
    struct FightLog {
      std::uint32_t turn = 0, stun = 0, finder = 0, unready = 0, other = 0;
      std::uint32_t stuns_asked = 0, stuns_given = 0;
      std::uint32_t refused_cooldown = 0, refused_owner_hit = 0, refused_pending = 0, refused_unfit = 0,
                    refused_finish = 0;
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
  void dispatch_player_message(ConnectionId id, Connection& c, std::uint8_t channel, protocol::Message& message,
                               std::uint64_t now_us, std::uint64_t received_us);
  // Handles a player's deferred reliable messages while its budget allows (tick).
  void run_deferred(std::uint64_t now_us);
  void on_player_message(ConnectionId id, Connection& c, std::uint8_t channel,
                         protocol::Message& message, std::size_t bytes, std::uint64_t now_us);
  void on_join_partner(ConnectionId id, Connection& c, protocol::JoinPartner& j);
  void on_flag_set(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t received_us);
  void on_flag_state(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  void on_flag_snapshot(ConnectionId id, Connection& c, const protocol::FlagSnapshot& part);
  // The host loaded a save (its FLAG_RESET; docs/flags.md, "Saves"). Every
  // session-wide state kept outside the flag table that the host's save
  // undoes is dropped here: add each owner's clear (locked doors' kept
  // breaks, the kills-late dead list, ...). Called once per FLAG_RESET.
  void on_host_reset(const std::vector<protocol::FlagEntry>& flags, std::uint64_t now_us);
  void on_save(ConnectionId id, Connection& c, protocol::Message& message);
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
  void on_mods(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  // Seed gate (SessionConfig::seed_gate): the gate for a joiner against the host now; what REFUSED wrong_world says of
  // the host; the joiners who wait for the host's seed check, admitted or refused again (after the host's MOD_LIST,
  // a host change or a tick).
  protocol::JoinCheck world_check(const protocol::Hello& hello) const;
  protocol::JoinWorld host_world(protocol::WorldMismatch mismatch) const;
  void recheck_world_waits(std::uint64_t now_us);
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
  // A ban of a player known by name (no key, or a key another player had)
  // holds for that name whatever key comes with it.
  bool lobby_banned(const std::string& id, const std::string& nickname,
                    std::optional<std::uint32_t> address) const;
  void on_pvp_hit(ConnectionId id, Connection& c, protocol::Message& message, std::uint64_t now_us);
  // Heroes vs Villains (docs/heroes-villains.md): sides, takes and rounds in hv_.
  void on_possess_ask(ConnectionId id, Connection& c, const protocol::PossessAsk& m, std::uint64_t now_us);
  void hv_send(const HvResult& r);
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
  // The same for the owner of a boss or of an enemy in its fight, sooner (fight_owner_dead_us, fight_owner_paused_us).
  // Row 222 (option C): a boss group's root that a game says is a battle manager (object_presence::battle_manager:
  // Twinrova's KotakeKoumeBattleManager), with no root of its own. It changes owner only when its owner is
  // unfit (paused, dead, loading, gone) or unready, never by distance, a nearer player, a chase or a stun hit.
  bool orders_root(const Object& o) const;
  // Row 232: a game whose own Link a summoned piece of this boss holds (object_presence::grabbed_here) while its
  // owner's game is not held: the boss's AI answers that grab only there. None while its owner is held too.
  std::optional<ConnectionId> grab_owner(const Object& o, ConnectionId owner, std::uint64_t now_us) const;
  // Row 306: a game whose own Link holds this non-boss object (object_presence::grabbed_here on it: a carried Cucco
  // or child Ruto) while its owner's does not. None while its owner holds it too.
  std::optional<ConnectionId> carry_owner(const Object& o, ConnectionId owner) const;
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
  std::optional<ConnectionId> chased_by(const Object& o, ConnectionId owner,
                                        std::uint64_t now_us) const;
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
  bool within_rate(Connection& c, std::uint8_t channel, std::size_t bytes, std::uint64_t now_us);
  void count_rate_limited(const Connection& c, const protocol::Message& message);  // row 405: stats_.rate_limited(_by)
  // why: more for the server's log (which version is older), or empty.
  void refuse(ConnectionId id, Connection& c, protocol::RefuseReason reason,
              std::uint64_t now_us, const std::string& why = {},
              std::optional<protocol::JoinWorld> world = std::nullopt);
  // `why` goes into the log line: every drop says its reason.
  void remove_player(ConnectionId id, protocol::LeaveReason reason, std::uint64_t now_us,
                     const std::string& why = {});
  std::optional<ConnectionId> holder_of(const std::string& nickname) const;
  std::uint8_t free_number(std::uint8_t preferred = 0) const;
  std::uint8_t max_players() const;  // config_.max_players, 1 to kMaxPlayers

  bool race_held(const protocol::Message& m);  // race mode drops it (counted)
  void send(ConnectionId to, std::uint8_t channel, const protocol::Message& m);
  void send_to_others(ConnectionId except, std::uint8_t channel,
                      const protocol::Message& m);
  // PLAYER_SAMPLE and PLAYER_POSE: to each other player by interest.
  void send_streamed(ConnectionId from, const Connection& sender, std::uint8_t channel,
                     const protocol::Message& m, std::uint64_t now_us);
  void log(const std::string& line) const;
 public:
  // The client a joiner runs, for the server's log (docs/crossplay.md): its HELLO's build_id, printable ASCII only, at
  // most 48 characters; "unnamed" when none.
  static std::string client_label(const std::string& build_id);

 private:
  SessionConfig config_;
  std::string session_game_build_;  // set while players are in
  std::string session_release_;     // the first player's co-op release (coop_release), "" none; while players are in
  std::map<ConnectionId, Connection> connections_;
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
  std::set<std::string> banned_ids_;
  std::set<std::uint32_t> banned_addresses_;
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
  struct BossLedger {
    struct Mark {
      bool intro = false, outro = false, beaten = false;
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
  std::uint8_t ngplus_ = 0;  // (Navi) New Game+ level (set_ngplus)
  // The host's last MOD_SETTINGS (docs/protocol.md, "Mods"): kept when the
  // host leaves until the new host sends its own; forgotten when the session
  // empties.
  std::optional<protocol::ModSettings> mod_settings_;
  bool race_ = false;  // race mode (coop/protocol/race.hpp): on until the session empties
  HeroesVillains hv_;  // Heroes vs Villains: the host's settings from MOD_SETTINGS; reset when the session empties
  std::size_t hv_villains_ = 0;  // the Villains the difficulty was last counted without
  // Every shared flag value the host has sent, by key. Kept when
  // the host leaves; forgotten when the session empties.
  std::map<protocol::FlagKey, protocol::FlagEntry> flags_;
  // The last host save load's values, refused from guests until reset_fence_until_ (reset_fence_us).
  std::map<protocol::FlagKey, std::uint32_t> reset_fence_;
  std::uint64_t reset_fence_until_ = 0;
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
  std::map<std::uint32_t, WrongGuesses> wrong_guesses_;
  // The host changed the join password (set_join_password): for each player in
  // then (by its rejoin token), the password its game knows. Taken only with
  // that token; a player that left or was kicked loses it; at most
  // kMaxOldPasswords, the oldest go first.
  struct OldPassword {
    protocol::RejoinTokenBytes token{};
    std::string password;
  };
  std::vector<OldPassword> old_passwords_;
  static constexpr std::size_t kMaxOldPasswords = 64;
  void forget_old_password(const protocol::RejoinTokenBytes& token);
  static constexpr std::size_t kMaxWrongGuessAddresses = 4096;
  // Counts a wrong proof from `address`; blocks it at the limit.
  void note_wrong_password(std::optional<std::uint32_t> address, std::uint64_t now_us);
};

}  // namespace coop::server
