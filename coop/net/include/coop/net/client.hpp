#pragma once

// The co-op client: one connection to the server over ENet, used by the test
// tool, Lichii and the recomp alike. No game code and no threads: the host
// loop calls service() every frame (or more often), and reads what happened
// with next_event(). It also keeps the list of players in the room and
// sends chat (send_chat, players()).
//
// What it does by itself, inside service():
// - connects, sends HELLO, waits for WELCOME or REFUSED;
// - sends PING every 250 ms once welcomed, answers the server's PINGs with
//   PONG, and keeps the round trip and clock offset (clock.hpp);
// - checks every received message with check_received(msg, Sender::server,
//   channel) and drops the ones that fail (counted in rejected_count());
// - after a drop, tries again with a growing delay and sends HELLO again.
//
// Against a hostile or broken server:
// - ENet refuses any packet longer than the longest message (4 + 65535
//   bytes) before assembling it;
// - one service() handles at most max_events_per_service ENet events, so a
//   flood cannot keep it from returning; the rest wait for the next call;
// - PINGs are answered at most 4 at once and then one per 125 ms; the others
//   are dropped and counted;
// - the retry delay goes back to the first one only after a connection that
//   lasted stable_after_ms, so a server that welcomes and drops at once is
//   retried ever more slowly;
// - a server that holds the join for the host's answer (JOIN_KNOCK, protocol
//   13) is waited for as long as it says, plus 5 s, instead of
//   handshake_timeout_ms; the server ends the wait itself (REFUSED);
// - the client retries for as long as it runs; the host decides when to give
//   up (failed_attempts(), then stop()). But with ClientConfig::link_loop, a
//   link welcomed and dropped over and over ends the tries (link_end.hpp
//   LinkLoopRule): `link_loop` after the last `disconnected`, state refused.
// The event queue grows only by what one service() handles, so a host that
// drains next_event() after every service() keeps it small.
//
// Shared flags (stage 1 step 4, docs/protocol.md):
// - set_flags() sends one FLAG_SET for the call (FLAG_STATE when this client
//   is the host, which is the truth). The game keeps its own change until a
//   FLAG_STATE says otherwise. Each flag sent in a FLAG_SET stays pending
//   until a FLAG_STATE or snapshot carries it (pending_flags()). When the
//   host changes, every pending flag is sent again: to the new host as a
//   FLAG_SET, or as FLAG_STATE when the new host is us. The server loses a
//   FLAG_SET in flight to a host that leaves; this is what keeps it.
// - Every FLAG_STATE from the host goes into flags() and gives a
//   `flag_state` event; the game applies those values, even over its own
//   change. As host we get FLAG_STATE too, with our own number: the
//   server's value where our snapshot clashed with its table.
// - FLAG_SNAPSHOT parts are collected; when the last one is in they replace
//   flags() and give one `flag_snapshot` event. Until then synced() is false,
//   so the game can hold. A part out of order is refused and the collection
//   waits for the next part 0.
// - The host answers each FLAG_SET it receives with a FLAG_STATE, through
//   set_flag_answer() (default: accept every value). That FLAG_STATE goes
//   into flags() too and gives a `flag_state` event for the host's game.
//   The server sends the host its own FLAG_SETs back (ones sent before we
//   knew we host). Those are answered with the table's value where it has
//   one (we have stated it since), else the asked value, and set_flag_answer()
//   is not asked: our own changes as host are the truth.
// - Count changes (FlagKind::count_delta, docs/protocol.md "Counts"): each one
//   a player's game made goes out as its own FLAG_DELTA and stays owed until
//   its FLAG_DELTA_ACK: sent again every kCountResendMs, after a reconnect to
//   the same room and to a new host, with the same numbers, so it is added
//   once. One change of a count at a time; later ones wait and add up. A drop
//   does not lose them: set_flags() takes them also while not connected.
//   What is owed is added to every total handed to our game (FLAG_STATE, the
//   snapshot, the ack), whose own count has it already (heart containers
//   excepted, set_max_count()); flags() has the host's totals as they came.
//   The host's save load (FLAG_RESET) and another room end what is owed.
// - As host, a player's FLAG_DELTA goes to our game once as a `message` event;
//   its watcher adds it and sends the FLAG_DELTA_ACK with the new total. One
//   made before our own last save load of that count is answered here, not
//   added. Our own count changes as host are owed the same way (our game
//   gives the change, then the total with it): what we owe goes to the server
//   at once, before any total or table, and the server adds it to its value.
//   A count total we state as host is without what we owe and have not sent
//   on this connection (take_unsent); an ack's total is not given to our game
//   while we host. A count_delta in a FLAG_SET from a player is added by our
//   game too, with no ack; set_flag_answer() is not asked for either.
// - Who hosts: the server's HOST message. host_number() and is_host() follow
//   it, and every change gives a `host_changed` event, the first HOST
//   included. A client that becomes host sends its table with
//   send_flag_snapshot().
// - Channels are not ordered against each other, so HOST and FLAG_* (channel
//   1) can come before WELCOME. Up to max_early_messages of them are kept
//   while waiting for WELCOME and handled right after it.
//
// Equipment: a PLAYER_EQUIP from another player updates its players() entry
// and gives `player_equip`. The last one we sent is sent again to the server
// whenever another player joins, so the newcomer's puppet of us is dressed.
//
// Join partner (stage 1 step 3): request_join() asks to warp to a player and
// returns the request id; its answer gives `join_accepted` or `join_refused`,
// and no answer in join_timeout_ms gives `join_timed_out`. Only the latest
// request is open: a newer one, a drop or stop() ends it, and an answer that
// is not for it is dropped (stale_join_answers()). A request from another
// player gives `join_request`; answer it with accept_join() or refuse_join()
// within join_timeout_ms (the asker gives up then).
//
// A drop (the `disconnected` event) clears the flags, synced(), snapshot
// parts and every join request, ours and theirs, with no further event.
//
// The host name is resolved by the first attempt that succeeds and kept for
// later ones. A DNS name makes that attempt block inside service() for as
// long as the lookup takes; pass an IP address to never block.

#include <cstddef>
#include <compare>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/net/clock.hpp"
#include "coop/net/clock_watch.hpp"
#include "coop/net/how_to_update.hpp"
#include "coop/net/path_pair.hpp"
#include "coop/net/peer_links.hpp"
#include "coop/net/path_mark.hpp"
#include "coop/net/traffic.hpp"
#include <bitset>
#include "coop/protocol/codec.hpp"  // protocol::Error (last_check_error)
#include "coop/protocol/messages.hpp"
#include "coop/protocol/player_id.hpp"
#include "coop/protocol/traffic_crypto.hpp"

struct _ENetHost;
struct _ENetPeer;

namespace coop::net {

class LateRound;  // enet_late_round.hpp
class LinkLoopRule;  // link_end.hpp

struct ClientConfig {
  std::string host = "127.0.0.1";  // an IP, or a name (see above)
  std::uint16_t port = protocol::kDefaultPort;
  protocol::Hello hello;  // sent as is on every connection
  // The player's own key (the Lobby, protocol 11): sent sealed in JOIN_PROOF
  // on every connection, so the host's mutes and bans follow this player.
  std::optional<protocol::PlayerKey> player_key;
  // fix-weak-stored-keys-0144: the key hosts knew this player by before player_key was made anew (game-key.txt); its
  // proof (PLAYER_ID old_key_tag) moves their old entries to the player id. Unset: player_key's. Never sent itself.
  std::optional<protocol::PlayerKey> old_player_key;
  // design-perma-ban-0144: the player's own secret (player-id.txt beside coop.ini). With it, a server that sends a
  // HOST_ID whose signature checks gets PLAYER_ID (this player's id for that host, signed for this join) and no raw
  // player_key; an old server (no HOST_ID) still gets the raw key. Unset: never a PLAYER_ID.
  std::optional<protocol::IdSeed> player_secret;
  // This PC's id parts for a host (coop::net::this_pc().parts_for), asked only when a PLAYER_ID is made (never in
  // Solo); unset or empty: none sent.
  std::function<std::vector<protocol::PcPart>(const protocol::IdPublicKey&)> pc_parts;
  // The join password, for the server's JOIN_CHALLENGE (every session has
  // one). Empty: the server refuses with bad_password.
  std::string join_password;
  // Seed gate (docs/seed-gate.md): the randomizer seeds this game plays, for HELLO's `seeds` (they replace hello's),
  // asked before each connection; nullopt: not known yet (the game still hashes its mods), and the attempt waits
  // (checking_seeds) and asks again every 250 ms, without counting as a failed attempt. Unset: hello's own.
  std::function<std::optional<std::vector<protocol::ModEntry>>()> seeds;

  std::uint32_t ping_interval_ms = 250;
  // ENet drops a peer after this long with nothing acknowledged.
  std::uint32_t timeout_ms = 10000;
  // fix-net-host-stall-guest-drop-0143 (rows 615 646 690 701): the limit once connected. A hosting game that stands
  // still (a load, a long frame, a busy or paging PC) holds its server thread with it, and from here its silence looks
  // the same as a host that is gone, whether or not its "loading" status got out first. So the link waits as long as
  // the server's own loading limit (SessionConfig::silence_loading_timeout_us); a host that leaves on purpose still
  // ends the link at once (LEAVE, ENet disconnect). timeout_ms stays the limit while connecting.
  std::uint32_t host_silence_timeout_ms = 30000;
  // ENet's datagram size (its MTU), see protocol::kDatagramBytes.
  std::uint32_t mtu = protocol::kDatagramBytes;
  // Most bytes ENet may hold for us between services (fragments of messages
  // not yet whole, and whole ones not yet taken); a server cannot make us
  // hold more. 8 MB is twice a whole flag snapshot at the server's max_flags.
  // The count is kept true after each service (enet_waiting.hpp).
  std::size_t max_waiting_bytes = std::size_t{8} << 20;
  // Give up on an attempt with no WELCOME or REFUSED by then.
  std::uint32_t handshake_timeout_ms = 10000;
  // Delay before the next attempt: doubles from the first to the most.
  // The first is at least 1 ms and the most at least the first.
  std::uint32_t retry_first_ms = 250;
  std::uint32_t retry_max_ms = 5000;
  // A welcomed connection that lasted this long sets the delay back to the
  // first one when it drops; a shorter one keeps doubling it.
  std::uint32_t stable_after_ms = 10000;
  // REFUSED "name taken" is tried again every name_taken_retry_ms for
  // name_taken_retry_for_ms before the client gives up and reports it, but
  // only by a client welcomed before or holding a rejoin token: its lost
  // connection finds its old self still in, until the server lets it take
  // that place (1 s of silence from the same address) or times the old one
  // out (10 s). A client never welcomed reports it at once (the holder is
  // someone else; a restarted game takes its place by its player key, server
  // rejoin_key_stale_us). Either one 0: no retry, the name taken
  // is reported at once. The interval is at least 100 ms. While it retries,
  // the state is waiting_retry, retrying_name_taken() is true and no refused
  // event is pushed. An attempt that ends another way (timeout, lost
  // connection) ends the retry window: the next name taken starts a new one.
  std::uint32_t name_taken_retry_ms = 1500;
  std::uint32_t name_taken_retry_for_ms = 12000;
  // ENet events handled in one service() at most (at least 1).
  std::uint32_t max_events_per_service = 256;
  // Our join request ends with `join_timed_out` after this long with no
  // answer; a request from another player can be answered for as long.
  std::uint32_t join_timeout_ms = 5000;
  // Progress-channel messages (HOST, FLAG_*) kept while waiting for WELCOME;
  // more are dropped and counted in rejected_count(). The server's largest
  // table (262,144 flags) is 73 snapshot parts.
  std::uint32_t max_early_messages = 1024;

  // The client's clock in microseconds. Empty means std::chrono::steady_clock.
  // It must not go backwards by much: a step back only pauses the timers.
  std::function<std::uint64_t()> now_us;

  // build-sync-net-lanes-0144 P1 (coop/net/lanes.hpp): all this game sends, at most this many bytes a second, the
  // least needed lanes skipped first; 0: no cap. The kit's LICHII_COOP_NET_SEND_KBS.
  std::uint32_t send_cap_bytes_per_second = 0;
  // How often EVENT_RING goes while a ring count moved.
  std::uint32_t ring_interval_ms = 1000;
  // build-sync-net-lanes-0144 P2 (sync_switches.hpp): the types a switched-off sync feature neither sends nor takes.
  std::vector<std::uint16_t> off_types;
  // Steam guest links (design-steam-relay-0144 phase 5): joined through the Steam link, the guest helper's link port
  // on 127.0.0.1 (its "OPEN <game port> <link port>"); 0: none, and PEER_OFFERs are ignored.
  std::uint16_t steam_link_port = 0;
  // Steam ways (design-direct-connection-0144): how the way this game joined by is called in the "ways" line
  // ("straight", "room", "LAN"; path_pair.hpp).
  std::string first_way = "server";
  // fix-reconnect-loop-breaker-0152: when a link that keeps dropping is no longer joined again (link_end.hpp; shared by
  // every client of the game run). Unset: the client tries for as long as it runs. Never counts for a game that hosts
  // on this PC (HOST names us, over 127.0.0.1).
  std::shared_ptr<LinkLoopRule> link_loop;
  // The player joined (or hosted) in the game's own menu, not with the game's start (Join.bat, coop.ini): only the
  // words of a refusal follow it (Event::from_menu, refuse_text).
  bool from_menu = false;
  // The game's log for the links' lines ("coop: net: Steam link with P3 up"); empty: none.
  std::function<void(const std::string&)> log;
};

// ENet flags for a packet on `channel`: 0 to 2 reliable and ordered, 3 and 4
// unreliable and sequenced. A packet on 3 or 4 longer than one datagram
// (protocol::kDatagramBytes) is sent as unreliable fragments: without the
// flag ENet sends it reliably, and on a lossy VPN one lost fragment held
// the channel until the timeout (issue 143).
std::uint32_t packet_flags(std::uint8_t channel);
// design-sync-smoothness-0152 P2: the same, plus ENet's unsequenced flag for a message type sent order-free
// (protocol::order_free): a late packet is handed over, not dropped. One longer than a datagram is still sent as
// unreliable fragments (ENet only sends a packet that fits one datagram unsequenced).
std::uint32_t packet_flags(std::uint8_t channel, std::uint16_t type);

// Row 544: the calling thread, a network pump (this game's client, or the server a hosting game runs), raised to the
// game's own highest thread priority. Longshot runs its process ABOVE_NORMAL and its game threads at ABOVE_NORMAL and
// HIGHEST, pinned to cores; a pump left at NORMAL waits behind them while a long load keeps every core busy, and ten
// seconds of that is a timeout on both ends of a link on this very PC. A pump sleeps between its rounds, so it takes
// almost no time at this priority. Windows: THREAD_PRIORITY_HIGHEST, true when set; elsewhere nothing, false.
bool raise_network_thread_priority();

enum class State : std::uint8_t {
  idle,           // start() not called yet
  connecting,     // ENet connecting
  handshaking,    // HELLO sent, waiting for the answer
  connected,      // WELCOME received
  waiting_retry,  // between attempts
  refused,        // the server sent REFUSED; the client does not retry (name taken: see name_taken_retry_ms), or the
                  // link kept dropping (ClientConfig::link_loop)
  stopped,        // stop() was called
};

std::string_view to_string(State state);

// Why the last send() / send_on() said false (fix-event-start-not-kept-0144); none after one that went out.
enum class SendRefusal : std::uint8_t {
  none,
  not_connected,  // state() was not connected
  check,          // the protocol's own check refused it: type/channel/sender, or its body in encode (last_check_error())
  switched_off,   // its sync switch is off (build-sync-net-lanes-0144 P2)
  over_budget,    // over the send cap, a sheddable lane waits (P1)
  clock,          // a stream placed by its stamp alone, stamped ahead of our server time (protocol::stamp_only)
  link,           // the encoded send itself failed
};

enum class EventKind : std::uint8_t {
  welcomed,        // the first WELCOME: `welcome` is set
  refused,         // REFUSED: `refuse_reason` is set; the client stops
  connect_failed,  // an attempt failed before WELCOME; it will try again
  disconnected,    // a welcomed connection was lost; reconnecting starts
  reconnected,     // WELCOME again after a disconnected: `welcome` is set
  message,         // anything else from the server: `message`, `channel`
  // These four follow the `message` event of the same CHAT, PLAYER_JOINED,
  // PLAYER_LEFT or PLAYER_STATUS, with players() already updated. A host
  // that feeds every `message` to coop/presence can ignore them.
  chat,            // `player`, `text`
  // WHISPER (protocol 26), after its `message` event: `player` the sender, `whisper_to` whom it is for (our own
  // number, or a split-screen seat of our game), `text`.
  whisper,
  player_joined,   // `player`, `nickname`
  player_left,     // `player`, `nickname` (as it was), `leave_reason`
  player_status,   // `player`, `status_flags`
  // PLAYER_NAME, after its `message` event: `nickname` is the player's name now, `text` the one before.
  // With `player` our own number and `rename_refused`, the server kept our old name (`nickname`).
  player_renamed,
  // Shared flags. flag_state follows the `message` event of a FLAG_STATE
  // (`player` = the host), or of a FLAG_SET this host answered (`player` =
  // our own number); `flags` holds the values to apply, flags() is updated.
  flag_state,      // `player`, `flags`
  flag_snapshot,   // the last FLAG_SNAPSHOT part is in: `flags` = the table
  flag_reset,      // the host loaded a save: `player` = the host, `flags` to write exactly
  // Join partner. The first three follow the `message` event of their
  // JOIN_PARTNER; join_timed_out has none.
  join_request,    // `player` asks to join us: `request_id`
  join_accepted,   // `player` accepted our `request_id`: `join_target`
  join_refused,    // `player` refused our `request_id`: `join_reason`
  join_timed_out,  // no answer from `player` to our `request_id` in time
  // HOST named a new host, `player`. Follows HOST's `message` event, after
  // our pending flags went out again.
  host_changed,
  // PLAYER_EQUIP from `player`: `equipment` is what that player now wears,
  // the fields the message left out kept from before (also in players()).
  player_equip,
  // Host approval (protocol 13): the server holds our join until the host
  // lets us in; `message` is its JOIN_KNOCK (our name, `wait_s` seconds). The
  // attempt waits that long (and a little more) for WELCOME or REFUSED. A
  // host gets the others' JOIN_KNOCKs as plain `message` events.
  waiting_for_host,
  // Seed gate (docs/seed-gate.md): ClientConfig::seeds is not ready yet (the game still hashes its mods), so the
  // attempt waits to connect; said once per wait. A JOIN_KNOCK with join_knock::world (the server waits for the
  // host's seed check) comes as waiting_for_host.
  checking_seeds,
  // The link was welcomed and dropped again and again (ClientConfig::link_loop): right after the last
  // `disconnected` (its `last_try`), with that one's drop_reason, silent, link and way; `tries` the drops counted,
  // `loop_ms` the time they took. The client stops (State::refused).
  link_loop,
};

std::string_view to_string(EventKind kind);

// Why an attempt or a connection ended.
enum class DropReason : std::uint8_t {
  none,
  connection_lost,    // ENet disconnect or timeout
  handshake_timeout,  // no answer to HELLO in time
  no_route,           // the address could not be resolved or used
  // Full datagrams did not get through while small ones did (we saw it, or
  // the server said so): connecting again with small ones (enet_path.hpp).
  small_path,
  // Too much waited to go between us and the server (enet_waiting.hpp kMaxOutgoingBytes): the server dropped us
  // (kDisconnectBacklog) or we stopped (our own send backlog). Reconnecting as for connection_lost (row 260).
  backlog,
  // The server could not send us a reliable message (kDisconnectSendRefused): what we hold misses it. Reconnecting as
  // for connection_lost; the rejoin brings the whole state (fix-net-silent-drops-0143).
  send_refused,
};

// fix-owner-online-kick-rejoin-loop-0152: a DropReason in words, for the log's "connection lost" line.
std::string_view to_string(DropReason reason);

// How the link to the server looked (issue 143), for the log. Read from
// ENet while a connection is up; a lost connection reports the last values.
struct LinkInfo {
  std::uint32_t quiet_ms = 0;       // since the last packet from the server
  std::uint32_t round_trip_ms = 0;  // ENet's own estimate
  std::uint32_t loss_percent = 0;   // ENet's packet loss estimate
  std::uint32_t mtu = 0;            // the datagram size both sides agreed
  std::uint32_t largest_sent = 0;   // our largest message on this connection, bytes
  std::uint32_t waiting_bytes = 0;  // what ENet holds for us now (enet_waiting.hpp)
  // What ENet holds to send to the server (enet_waiting.hpp outgoing_bytes, row 260), as of the last service() and
  // what was queued since; unreliable messages not queued while it was over kSlowPeerBytes, on this connection.
  std::uint32_t outgoing_bytes = 0;
  std::uint64_t unreliable_skipped = 0;
  // What ENet counted for unassembled messages it threw away and we took off
  // again on this connection (lost fragments; issue 175).
  std::uint64_t mended_bytes = 0;
  // fix-owner-online-kick-rejoin-loop-0152: the connection was on its Steam way when it ended (a disconnected event).
  bool on_steam_way = false;
};

struct Event {
  EventKind kind = EventKind::message;
  protocol::Welcome welcome;          // welcomed, reconnected
  protocol::RefuseReason refuse_reason{};  // refused; raw value kept
  // refused: during an automatic reconnect (this client was welcomed before),
  // not on the join the player started.
  bool reconnecting = false;
  // refused: the server took this game out of a session it was in (REFUSED after WELCOME: kicked, banned, its mods
  // differ in a public game), not a join turned away.
  bool taken_out = false;
  // refused: this client answered with the same-network key
  // (protocol::kSameNetworkPassword: a host on this network, no password
  // typed), so a wrong password means that host asks for its password on its
  // own network too (docs/protocol.md "Same network").
  bool same_network_key = false;
  // refused: ClientConfig::from_menu, so refuse_text says what to do in the way this player joined.
  bool from_menu = false;
  // refused wrong_world (seed gate, docs/seed-gate.md): what the host plays (its seeds, its randomizer settings).
  std::optional<protocol::JoinWorld> world;
  DropReason drop_reason = DropReason::none;  // connect_failed, disconnected
  protocol::Message message;          // message
  std::uint8_t channel = 0;           // message, and the four after it
  std::uint8_t player = 0;            // chat, player_*: 1 to 4
  std::string text;                   // chat, whisper
  std::uint8_t whisper_to = 0;        // whisper: our number or one of our seats'
  std::string nickname;               // player_joined, player_left, player_renamed
  bool rename_refused = false;        // player_renamed (our own)
  protocol::LeaveReason leave_reason{};  // player_left; raw value kept
  std::uint8_t status_flags = 0;      // player_status; unknown bits kept
  std::vector<protocol::FlagEntry> flags;    // flag_state, flag_snapshot
  std::uint32_t load = 0;                    // flag_reset: the server's load number (FLAG_LOAD, design-reset-fence-seq-0144)
  std::uint16_t request_id = 0;              // join_*
  protocol::JoinTarget join_target;          // join_accepted
  protocol::JoinRefuseReason join_reason{};  // join_refused; raw value kept
  protocol::Equipment equipment;             // player_equip
  LinkInfo link;  // disconnected, connect_failed: the link just before
  // fix-client-disconnect-why-0152, for the "coop: link ended:" line (link_end.hpp). disconnected, connect_failed,
  // refused: how long the connection was up (0: it never was), the way in use (ClientConfig::first_way, or "Steam"),
  // and whether nothing came from the server for half the link's time-out or more (ENet's time-out: the server did
  // not close it). connect_failed, reconnected: this try's number since the last WELCOME, from 1.
  // refused kicked or banned: the server's own chat line just before it (its why: a host, a vote, a guard), if any.
  std::uint32_t up_ms = 0;
  std::string way;
  bool silent = false;
  std::uint32_t tries = 0;
  // fix-reconnect-loop-breaker-0152. link_loop: from the first drop counted to the last. disconnected: `last_try`, no
  // reconnecting starts (link_loop follows).
  std::uint32_t loop_ms = 0;
  bool last_try = false;
};

// A shared flag's place in the table: a name's hash and array index, or a
// 64-bit key (protocol::FlagKey).
using FlagKey = protocol::FlagKey;

// The host's answer to one flag of a FLAG_SET from `player`: the value to
// keep (as asked or changed; the key stays as asked), or nothing to
// refuse it. A refused flag already in flags() is sent back with that value,
// so the asker's game goes back to it.
using FlagAnswer = std::function<std::optional<protocol::FlagEntry>(
    std::uint8_t player, const protocol::FlagEntry& asked)>;

// One player in the room, this client included.
struct Player {
  std::uint8_t number = 1;  // 1 to 4
  std::string nickname;     // our own is the one from our HELLO
  // The last PLAYER_STATUS flags: the ones received for the others, the ones
  // sent for ourselves. Nothing until the first.
  std::optional<std::uint8_t> status;
  bool self = false;
  // What the player wears: the last PLAYER_EQUIP, received or (ours) sent,
  // each field kept until a message carries it again. Nothing until the
  // first. Ours is sent again to every player who joins, so they see it.
  std::optional<protocol::Equipment> equipment;
  bool operator==(const Player&) const = default;
};

// fix-net-host-stall-guest-drop-0143: the time-out ENet gives the connected link to the server: config.timeout_ms, or
// config.host_silence_timeout_ms when longer.
std::uint32_t link_timeout_ms(const ClientConfig& config);

// Longest chat text in characters (code points), as in the protocol.
inline constexpr std::size_t kMaxChatChars = protocol::kMaxChatChars;

// Text to show for a refusal, "unknown reason" for one this build does not know. The Windows launcher's words;
// a game shows refuse_text.
std::string_view refuse_reason_text(protocol::RefuseReason reason);

// Text to show for a `refused` event. A wrong join password on an automatic
// reconnect means the host started its server again (each start makes a new
// password and invite; issue 85), so it says that; a wrong password for the
// same-network key means the host on this network asks for its password
// (row 251), so it says that; else refuse_reason_text. The part after the
// first ':' says what to do in the way the player joined (Event::from_menu:
// the menu's rows, else the launcher's files) on this system; the part before
// it is the same for all (the menus' rows, the problem report's filters).
std::string refuse_text(const Event& event, bool on_linux = kOnLinux);

// What the player does next after a `refused` event, one sentence for the menus' row under the reason; "" for none of
// its own (the caller's plain "join again" words). From the menu nearly every reason has one; from the launcher only
// those that joining again cannot help.
std::string refuse_next_step(const Event& event, bool on_linux = kOnLinux);

class Client {
 public:
  explicit Client(ClientConfig config);
  ~Client();
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  // Starts the first attempt. False when ENet could not start.
  bool start();
  // The join password from the next connection on (the host changed it while
  // this game is in: a reconnect proves the new one). Same thread as service().
  void set_join_password(std::string password) { config_.join_password = std::move(password); }
  const std::string& join_password() const { return config_.join_password; }
  // A new nickname: every HELLO from now on carries it, and a running session is told (PLAYER_NAME). players()
  // changes when the server's answer is in. False, with nothing changed, for a name no message can carry. A
  // server that does not know PLAYER_NAME says nothing: the others see the new name from the next join.
  // Same thread as service().
  bool set_nickname(const std::string& nickname);
  const std::string& nickname() const { return config_.hello.nickname; }
  // Steam ways (design-direct-connection-0144 phase 1). This game's Steam member id (its Steam helper's "ME"; 0: its
  // Steam link is gone): told to the server (STEAM_HERE, sealed) once per change and connection, after the HOST that
  // follows each WELCOME; on a server with no hosting game (LOBBY_BANS no_host, the official game) only once the
  // helper has a guest link port, so no Steam id goes out where no link can come up (Addendum 0151). Same thread as
  // service().
  void set_steam_here(std::uint64_t member);
  // The host's Steam member id of the newest STEAM_PATH since the last call (0: withdrawn); nullopt: none came.
  // Same thread as service().
  std::optional<std::uint64_t> take_steam_host();
  // The guest helper's "OPEN <game port> <link port>" after its DIAL; 0, 0: that way ended ("NO WAY"). Way probes go
  // to the game port, Steam guest links to the link port. Same thread as service().
  void set_steam_way(std::uint16_t game_port, std::uint16_t link_port);
  // Addendum 0151 (the official game): the guest helper's "LINK <port>", guest links with no host way (0: gone).
  // Same thread as service().
  void set_steam_link_port(std::uint16_t link_port);
  // The two ways as the "ways" line says them now; nullopt without a STEAM_PATH.
  std::optional<std::string> ways_text() const;
  // ENet's intercept: a datagram on this client's socket from that address (network order); true when it was a way
  // probe (taken or not), which ENet must never see.
  bool on_raw(std::uint32_t from_host, std::uint16_t from_port, std::span<const std::uint8_t> data);
  // ENet's intercept, for any other datagram (phase 2): one from the way the session does not use now (the first way's
  // address, or the Steam way's port) is ENet's too: the address is set to the peer's, so ENet takes it. Nothing else
  // changes.
  void take_other_way(std::uint32_t& from_host, std::uint16_t& from_port, std::span<const std::uint8_t> data) const;
  // The way the session uses now ("Steam", or the first way's name); empty without a STEAM_PATH. Same thread as service().
  std::string way_in_use() const;
  // Says goodbye to the server if connected and stops for good.
  void stop();

  // Runs ENet and the timers. Waits at most `wait_ms` for network traffic;
  // 0 does not wait.
  void service(std::uint32_t wait_ms = 0);

  // The next thing that happened, oldest first.
  std::optional<Event> next_event();

  // Sends on the message's own channel (channel_of). Only while connected,
  // and only messages a client may send; false otherwise.
  bool send(const protocol::Message& message);
  // Same, on a channel the message type allows (TEST_PAYLOAD on 0 or 3).
  bool send_on(const protocol::Message& message, std::uint8_t channel);
  // Why the last send() / send_on() said false (none after one that went out), and the check's error for check.
  SendRefusal last_send_refusal() const { return last_refusal_; }
  protocol::Error last_check_error() const { return last_check_error_; }

  // Sends CHAT. False for empty text, more than kMaxChatChars characters,
  // text the protocol refuses (bad UTF-8, control characters), or when not
  // connected. The server does not echo it back; show it locally.
  bool send_chat(std::string_view text);
  // Sends WHISPER to player `number` (protocol 26). False as send_chat, and for a number that is not another
  // player of the session (none, or our own). The server hands it to that player's game only and does not echo it.
  bool send_whisper(std::uint8_t number, std::string_view text);

  // Sends the flags our game changed: FLAG_SET for the call (one message per
  // kMaxFlagEntries), or FLAG_STATE as the host, which also goes into
  // flags() with no event (our game already has it). A flag given twice
  // keeps its last value. False when not connected, for none, or for a value
  // the protocol refuses (a bool not 0 or 1, a non-finite float, a bad kind);
  // then nothing is sent.
  bool set_flags(std::span<const protocol::FlagEntry> flags);
  bool set_flag(const protocol::FlagEntry& flag) { return set_flags({&flag, 1}); }
  // The host's whole table to the server, as FLAG_SNAPSHOT parts, when it
  // starts a session or takes over. flags() is not changed. False when not
  // connected, not the host, or the table cannot be split or sent.
  bool send_flag_snapshot(std::span<const protocol::FlagEntry> flags);
  // The host loaded a save: the flags its load changed, as FLAG_RESET
  // messages (kMaxFlagEntries each). flags() takes them. False when not
  // connected, not the host, or a part cannot be sent.
  bool send_flag_reset(std::span<const protocol::FlagEntry> flags);
  // How the host answers a FLAG_SET; empty means accept every value.
  void set_flag_answer(FlagAnswer answer) { flag_answer_ = std::move(answer); }

  // The shared flags as the host last gave them: snapshot, then FLAG_STATEs.
  const std::map<FlagKey, protocol::FlagEntry>& flags() const { return flags_; }
  std::optional<protocol::FlagEntry> find_flag(const FlagKey& key) const;
  std::optional<protocol::FlagEntry> find_flag(std::uint32_t hash,
                                               std::uint16_t index = 0) const {
    return find_flag(FlagKey{hash, index});
  }
  // True once the last FLAG_SNAPSHOT part of this connection is in.
  bool synced() const { return synced_; }
  // Whether this client hosts: connected and named by the last HOST.
  bool is_host() const;
  // design-official-game-host-rows-0145: the server has no hosting game (LOBBY_BANS lobby_bans::no_host, a dedicated
  // server): whoever HOST names still holds the session's save (is_host keeps that meaning: saves, flags, time, mod
  // settings) but no host's powers. Cleared with the session (clear_shared) and on each WELCOME.
  bool no_host() const { return no_host_; }
  // Whether this client may use the host's powers (game rules, difficulty, Lobby moderation, Trial): is_host() on a
  // server that has a hosting game. The one rule every power user asks.
  bool hosts_rules() const { return is_host() && !no_host_; }
  // The player named by the last HOST; 0 before one (and after a drop).
  std::uint8_t host_number() const { return host_number_; }
  // Flags sent in a FLAG_SET that no FLAG_STATE or snapshot has carried yet.
  const std::map<FlagKey, protocol::FlagEntry>& pending_flags() const { return pending_; }
  // What our game changed a count by that no ack has settled yet (see "Count
  // changes" above); 0 for none. counts_owed(): how many counts have some.
  std::int32_t count_owed(const FlagKey& key) const;
  std::size_t counts_owed() const { return owed_.size(); }
  // A max-rule int whose rises are sent as changes (heart containers): what is owed is not added to its totals. A game
  // never lowers it for a total, so one that already had our change (its ack lost in a drop) would count it twice.
  void set_max_count(const FlagKey& key) { max_counts_.insert(key); }
  static constexpr std::uint32_t kCountResendMs = 2000;

  // Asks to warp to `player`'s scene. The request id, or nothing when not
  // connected, `player` is not in the room or is us, or it could not be sent.
  // Ends any request still open, whose answer is then stale.
  std::optional<std::uint16_t> request_join(std::uint8_t player);
  // Our open request's id, if any.
  std::optional<std::uint16_t> join_request_id() const;
  // Answers the latest request from `player` (a `join_request` event) with
  // its id: accept with where we stand, or refuse. False when no such
  // request is open, the target is one the protocol refuses (a scene of 0 or
  // more than 64 characters, non-finite numbers), or it could not be sent.
  bool accept_join(std::uint8_t player, std::uint16_t request_id,
                   const protocol::JoinTarget& target);
  bool refuse_join(std::uint8_t player, std::uint16_t request_id,
                   protocol::JoinRefuseReason reason);
  // Answers dropped because they were not for our open request.
  std::size_t stale_join_answers() const { return stale_join_; }

  // Who is in the room, this client included, by player number. Built from
  // WELCOME and kept current by PLAYER_JOINED, PLAYER_LEFT and
  // PLAYER_STATUS. Empty until WELCOME and again after a drop (the
  // `disconnected` event); the next WELCOME rebuilds it, with no status for
  // anyone, so a host resends its own PLAYER_STATUS after `reconnected`.
  // From the server, these are refused and counted in rejected_count(): a
  // PLAYER_LEFT, PLAYER_STATUS or CHAT for a number not in the list or for
  // our own, and a PLAYER_JOINED for our own. A PLAYER_JOINED for a number
  // already in the list replaces that player.
  const std::vector<Player>& players() const { return players_; }
  // The room this connection is in (FLAG_LOAD), the same over a rejoin; 0 before the server named it.
  std::uint32_t room() const { return room_in_ ? count_room_ : 0; }
  // The player with this number, or null.
  const Player* find_player(std::uint8_t number) const;

  State state() const { return state_; }
  // The player number from the last WELCOME, 0 before.
  std::uint8_t player_number() const { return player_number_; }
  // The server's time in that same WELCOME, 0 before: made object ids count on from it (docs/objects.md).
  std::uint64_t welcome_server_time_us() const { return welcome_server_us_; }
  // From the PINGs since the last WELCOME; nothing before the first sample.
  std::optional<std::uint64_t> round_trip_us() const { return clock_.round_trip_us(); }
  std::optional<std::int64_t> clock_offset_us() const { return clock_.offset_us(); }
  // design-sync-smoothness-0152 P0: how the shared clock moved (clock_watch.hpp): since the last take, and in all.
  ClockMoves take_clock_moves() { return clock_watch_.take(); }
  ClockMoves clock_moves() const { return clock_watch_.total(); }

  std::uint64_t now_us() const;
  // The server's clock now, estimated; the client's clock before any sample. Its offset is slewed toward the
  // estimator's (clock.hpp SlewedTime: at most 2 % of the time passed, 20 % just after a WELCOME), so it runs on evenly, never stands still and
  // never goes back; only a difference over SlewedTime::kMaxSlewUs (a held join's rough first sample) steps once.
  // clock_offset_us() above is the estimator's own, unslewed.
  std::uint64_t server_now_us() const;
  // Steps of the used offset since the last WELCOME (the first estimate included) and the largest (us).
  std::uint64_t clock_steps() const { return used_offset_.steps(); }
  std::uint64_t clock_largest_step_us() const { return used_offset_.largest_step_us(); }
  std::uint64_t to_server_time(std::uint64_t client_time_us) const;
  std::uint64_t to_client_time(std::uint64_t server_time_us) const;

  // Messages dropped: not decodable, unknown type, or refused by
  // check_received, or not expected in the current state.
  std::size_t rejected_count() const { return rejected_; }
  // This connection's traffic is encrypted (docs/protocol.md "Encrypted
  // traffic"). False only before the JOIN_CHALLENGE: the client never joins
  // a server that does not encrypt.
  bool encrypted() const { return cipher_ != nullptr; }
  // Attempts since the last WELCOME.
  std::uint32_t failed_attempts() const { return failed_attempts_; }
  // REFUSED "name taken" answers that were tried again (name_taken_retry_ms).
  std::uint32_t name_taken_retries() const { return name_taken_retries_; }
  // True while a REFUSED "name taken" is being asked again (state
  // waiting_retry, connecting or handshaking within name_taken_retry_for_ms).
  bool retrying_name_taken() const { return name_taken_since_us_ != 0; }
  // Whether the server gave this client a rejoin token (REJOIN_TOKEN).
  bool has_rejoin_token() const { return rejoin_token_.has_value(); }
  // The link now (issue 143). quiet_ms counts while connecting, handshaking
  // or connected; the server PINGs every 250 ms, so a few seconds of quiet
  // means its packets do not reach us.
  LinkInfo link() const;
  // fix-net-stall-drop-0143 (enet_late_round.hpp): a service() that began a second or more after the last one reads
  // the server's packets before ENet judges the link. How many times that kept the link, and the last late round's ms.
  std::uint64_t late_rounds_kept() const;
  std::uint32_t last_late_round_ms() const;
  // True once the path to the server lost full datagrams (DropReason
  // small_path): every connection from then on uses ENet's smallest, 576.
  bool small_datagrams() const { return small_datagrams_; }
  // Race mode (coop/protocol/race.hpp): on while the session's host says so (its MOD_SETTINGS, sent or
  // received). While on, no world message is sent or taken in; race_dropped() counts them.
  bool race() const { return race_; }
  std::size_t race_dropped() const { return race_dropped_; }
  // fix-own-save-host-flags-0153: this guest still plays its own file, not the session's (the hook says when it
  // changes): the live world is neither sent nor taken in (coop::protocol::own_file_private). Kept over a reconnect.
  void set_own_file(bool on) { own_file_ = on; }
  bool own_file() const { return own_file_; }
  std::size_t own_file_dropped() const { return own_file_dropped_; }
  // A Trial of Courage run is its own world (coop/protocol/scene_world.hpp, rca-trial-bystander-0144 fix 5): the hook
  // sets it every frame (its game plays its run file). Scenes go out as the wire has them and come in as this game
  // holds them (the other world's "~" + name). A TIME_OF_DAY from a player whose newest sample is in the other world
  // is not taken (fix 5.3); other_world_time_dropped() counts them. Off: every byte and path as before.
  void set_run_world(bool in_run) { run_world_ = in_run; }
  bool run_world() const { return run_world_; }
  std::size_t other_world_time_dropped() const { return other_world_time_dropped_; }
  // What was sent and received by message type, and refused and skipped, since the last call; clears it
  // (design-net-stats-line: the hook layer's 30 s line). Counted in send_packet and on_receive, plain bytes.
  Traffic traffic();

 private:
  void use_small_datagrams();
  void begin_attempt();
  void end_attempt(DropReason reason);
  // fix-client-disconnect-why-0152: an end event's up_ms and way (state_ still the one that ended).
  void note_end(Event& event) const;
 public:
  // The way in use now ("Steam", or ClientConfig::first_way), for this game's own end's line (link_end.hpp).
  std::string way() const {
    Event event;
    note_end(event);
    return event.way;
  }
 private:
  void on_receive(const std::uint8_t* data, std::size_t size, std::uint8_t channel);
  void on_welcome(const protocol::Welcome& welcome);
  void on_connected_message(protocol::Message message, std::uint8_t channel);
  bool on_host(std::uint8_t number);  // false when it names the same host
  void settle_pending(std::span<const protocol::FlagEntry> flags);
  bool send_raw(const protocol::Message& message, std::uint8_t channel);
  // One encoded message to the server, sealed once the keys are known.
  bool send_packet(std::span<const std::uint8_t> bytes, std::uint8_t channel);
  // A JOIN_CHALLENGE: checks it offers a key share, answers it, and makes
  // this connection's keys from it. False when it did not work out.
  bool answer_challenge(const protocol::JoinChallenge& challenge,
                        std::span<const std::uint8_t> packet);
  // Stops for good: the server did not encrypt (every session must; REFUSED
  // not_encrypted, shown like a server's refusal).
  void refuse_unencrypted();
  // Stops for good with `reason` as a refusal the game itself makes (not_encrypted; host_ended: the server's
  // kDisconnectHostEnded). No retry follows.
  void refuse_for_good(protocol::RefuseReason reason);
  void push(Event event);
  // Checks a room message against players_ and updates it; sets `out` to
  // the event that follows its `message` event, if any. False to refuse.
  bool apply_room(const protocol::Message& message, std::uint8_t channel,
                  std::optional<Event>& out);
  Player* player_entry(std::uint8_t number);
  // FLAG_* and JOIN_PARTNER: checks and updates, as apply_room.
  bool apply_shared(const protocol::Message& message, std::uint8_t channel,
                    std::optional<Event>& out);
  bool is_other_player(std::uint8_t number) const;
  void store_flags(std::span<const protocol::FlagEntry> flags);
  bool send_flags(std::span<const protocol::FlagEntry> flags, bool as_state);
  bool answer_join(protocol::JoinPartner answer);
  void clear_shared();
  void check_join_timeouts(std::uint64_t now);

  ClientConfig config_;
  bool enet_started_ = false;
  _ENetHost* host_ = nullptr;
  _ENetPeer* peer_ = nullptr;
  State state_ = State::idle;
  SendRefusal last_refusal_ = SendRefusal::none;
  protocol::Error last_check_error_ = protocol::Error::none;
  bool ever_welcomed_ = false;
  std::uint8_t player_number_ = 0;
  std::uint64_t welcome_server_us_ = 0;  // set with player_number_

  bool address_known_ = false;
  std::uint32_t address_host_ = 0;  // ENet's form, network byte order
  bool used_same_network_key_ = false;
  std::optional<std::vector<protocol::ModEntry>> hello_seeds_;  // ClientConfig::seeds for this attempt
  bool seed_wait_said_ = false;  // checking_seeds pushed for this wait  // the last JOIN_PROOF was the same-network key's

  std::uint64_t attempt_started_us_ = 0;
  // Held for the host's answer (JOIN_KNOCK): the attempt waits until then; 0: not held.
  std::uint64_t held_until_us_ = 0;
  std::uint64_t hello_sent_us_ = 0;
  // This attempt has answered its JOIN_CHALLENGE: a second one is refused.
  bool challenge_answered_ = false;
  // This attempt's HOST_ID (design-perma-ban-0144): the first one before the JOIN_CHALLENGE only; checked in
  // answer_challenge against the shares really sent and got.
  std::optional<protocol::HostId> host_id_;
  // This attempt's X25519 key pair and HELLO as sent, until the challenge;
  // then the keys (traffic_crypto.hpp) for the rest of the connection.
  std::optional<protocol::KeyPair> key_pair_;
  std::vector<std::uint8_t> hello_packet_;
  std::unique_ptr<protocol::TrafficCipher> cipher_;
  // From REJOIN_TOKEN after our last WELCOME; shown (REJOIN_CLAIM) before
  // each later HELLO to this server.
  std::optional<protocol::RejoinTokenBytes> rejoin_token_;
  std::uint64_t welcomed_us_ = 0;
  // fix-client-disconnect-why-0152: the server's last own chat line (player 0) and when; a kick's why rides on it.
  std::string server_said_;
  std::uint64_t server_said_us_ = 0;
  std::uint64_t pong_due_us_ = 0;  // PONG budget: the next free slot's time
  std::uint64_t next_ping_us_ = 0;
  std::uint64_t retry_at_us_ = 0;
  std::uint32_t retry_delay_ms_ = 0;
  std::uint32_t failed_attempts_ = 0;
  std::uint64_t name_taken_since_us_ = 0;  // the first "name taken" in a row, 0: none
  std::uint64_t last_receive_us_ = 0;  // last packet from the server, 0: none this attempt
  LinkInfo link_;  // ENet's values, read after each service() with a peer
  // Steam guest links: the links and our loopback socket to the guest helper (an ENetSocket; -1 none).
  std::unique_ptr<PeerLinks> peer_links_;
  std::intptr_t link_socket_ = -1;
  void open_peer_links();
  void service_peer_links();
  // Steam ways: the member to tell the server, the host member news for the module, the helper's game port (0 none)
  // and the two ways measured (none without a STEAM_PATH of this connection).
  std::uint64_t steam_here_ = 0;
  std::uint64_t steam_here_sent_ = 0;   // (what this connection's server was last told)
  void flush_steam_here();
  std::optional<std::uint64_t> steam_host_news_;
  std::uint16_t steam_way_port_ = 0;
  std::unique_ptr<PathPair> path_pair_;
  // The address this connection was made to (ENet's form): the first way, where the session goes back to. And whether
  // the next attempt goes over the Steam way (a rejoin after a drop alternates first way, Steam way: design 4.4).
  std::uint32_t first_host_ = 0;
  std::uint16_t first_port_ = 0;
  bool steam_attempt_ = false;
  // fix-owner-online-kick-rejoin-loop-0152: a welcomed connection of this session ended while it was on its Steam way.
  // From then on every rejoin goes over the first way first, and a Steam way the server offers is not moved onto again:
  // v0.15.1 rejoined over the Steam way the drop happened on, and a connection made over it had that way as its
  // "first", with no room to fall back to, so a Steam way that carries a join but not the game could drop it again and
  // again. (A possible loop, from the code: the one in the players' logs is REFUSED mods_differ, on_connected_message.)
  bool steam_way_failed_ = false;
  void on_steam_path(const protocol::SteamPath& path);
  void service_path_pair(std::uint64_t now);
  // ENet's peer sends on the way the path pair uses (none: the first way); in-flight reliable data goes again at once.
  void follow_way();
  std::unique_ptr<LateRound> late_round_;  // service(): a late round reads before ENet judges (enet_late_round.hpp)
  std::uint32_t name_taken_retries_ = 0;
  bool small_datagrams_ = false;
  PathMark path_mark_;  // enet_path.hpp

  ClockEstimator clock_;
  bool stamp_is_sure(std::uint64_t stamp_us) const;
  mutable SlewedTime used_offset_;  // server_now_us(), to_server_time, to_client_time; reset with clock_ at a WELCOME
  std::int64_t used_offset_us(std::uint64_t local_now_us) const;
  mutable ClockWatch clock_watch_;  // design-sync-smoothness-0152 P0: server_now_us() reads, offset moves
  std::vector<Player> players_;  // sorted by number
  std::string hello_name_;              // the nickname the last HELLO carried
  std::deque<std::string> names_asked_;  // PLAYER_NAMEs sent and not yet answered
  std::deque<Event> events_;
  std::size_t rejected_ = 0;
  TrafficTable sent_by_type_;      // traffic(): what send_packet queued
  TrafficTable received_by_type_;  // traffic(): what reached on_receive
  std::size_t rejected_taken_ = 0;  // rejected_ at the last traffic()
  std::uint64_t skipped_untaken_ = 0;  // unreliable messages skipped since the last traffic()
  SendBudget budget_;   // lanes.hpp: the send cap
  std::bitset<TrafficTable::kTypes> off_types_;  // config_.off_types
  bool switched_off(protocol::MessageType type) const;
  LaneTable lanes_;     // traffic(): by lane
  RingCheck rings_;     // the others' EVENT_RINGs against what came
  std::array<std::uint32_t, protocol::kRingLanes> ring_sent_{};  // ours, since this connection's WELCOME
  bool ring_moved_ = false;
  std::uint64_t next_ring_us_ = 0;
  void send_ring(std::uint64_t now);
  bool race_ = false;
  std::size_t race_dropped_ = 0;
  bool own_file_ = false;
  std::size_t own_file_dropped_ = 0;
  bool run_world_ = false;
  // Each player's world as its newest sample named it on the wire: 0 not known, 1 the story, 2 a run.
  std::array<std::uint8_t, protocol::kMaxPlayers + 1> world_of_{};
  // design-sync-smoothness-0152 P2: the newest PLAYER_SAMPLE taken from each player (protocol::late_stamp).
  std::array<protocol::SampleTime, protocol::kMaxPlayers + 1> newest_sample_{};
  std::size_t other_world_time_dropped_ = 0;

  std::map<FlagKey, protocol::FlagEntry> flags_;
  std::map<FlagKey, protocol::FlagEntry> pending_;  // our unanswered FLAG_SETs
  // design-progress-loss-0152 phase 3: our count changes not settled yet, by count. seq 0: none on its way.
  struct OwedCount {
    std::uint32_t seq = 0;
    std::uint32_t load = 0;
    std::uint32_t change = 0;  // as FlagEntry::value
    bool sent = false;         // on this connection
    std::uint64_t sent_us = 0;
    struct Later {
      std::uint32_t load = 0;
      std::uint32_t change = 0;
    };
    std::deque<Later> later{};  // made since; one for each save load of the host they were made after
  };
  std::map<FlagKey, OwedCount> owed_;
  std::set<FlagKey> max_counts_{};  // set_max_count
  std::uint64_t count_stream_ = 0;  // ours (FlagDelta::stream), drawn at the first change
  std::uint32_t count_seq_ = 0;
  std::uint32_t count_room_ = 0;  // the room (FLAG_LOAD) what is owed belongs to
  bool room_in_ = false;          // this connection's FLAG_LOAD is in: it is that room
  std::uint32_t made_load_ = 0;   // the last host save load our game has (its own FLAG_LOAD)
  void owe_count(const protocol::FlagEntry& delta);
  void next_count(OwedCount& owed, std::uint32_t load, std::uint32_t change);
  void send_counts(bool again);  // the ones not sent yet, and the ones due (again: all)
  // As host: a count total our game states, without what we owe that has not been sent on this connection.
  void take_unsent(protocol::FlagEntry& flag) const;
  void on_room(std::uint32_t room);
  void on_count_ack(const protocol::FlagDeltaAck& ack, std::uint8_t channel);
  void add_owed(std::vector<protocol::FlagEntry>& flags) const;
  // As host: the last change taken of each player's count, and whether our game added it. Kept over a drop for the
  // same room: our game still has it then, unless the server's value replaces ours.
  struct CountTaken {
    std::uint32_t seq = 0;
    bool added = false;
  };
  std::map<std::pair<std::uint64_t, FlagKey>, CountTaken> taken_;
  // Our FLAG_RESETs on this connection, and the last one that set each count (FlagDelta::load).
  std::uint32_t resets_sent_ = 0;
  std::map<FlagKey, std::uint32_t> reset_counts_;
  bool take_count(const protocol::FlagDelta& delta);  // true: for our game
  // HOST named us while we owed count changes and the room (FLAG_LOAD) was not in: taken when it is (apply_shared).
  bool held_host_ = false;
  void take_held_host(std::uint8_t channel);
  std::uint8_t host_number_ = 0;
  bool no_host_ = false;   // the last LOBBY_BANS carried lobby_bans::no_host (this connection)
  struct EarlyMessage {
    protocol::Message message;
    std::uint8_t channel = 0;
  };
  std::vector<EarlyMessage> early_;  // progress channel before WELCOME
  bool synced_ = false;
  std::vector<protocol::FlagEntry> snapshot_flags_;  // parts collected so far
  std::uint16_t snapshot_next_ = 0;   // the part expected next
  std::uint16_t snapshot_count_ = 0;  // 0 while no collection is open
  FlagAnswer flag_answer_;

  struct OpenJoin {
    std::uint8_t player = 0;
    std::uint16_t request_id = 0;
    std::uint64_t at_us = 0;
  };
  std::optional<OpenJoin> our_join_;
  std::vector<OpenJoin> their_joins_;  // at most one per asker
  std::uint16_t next_request_id_ = 1;
  std::size_t stale_join_ = 0;
};

}  // namespace coop::net
