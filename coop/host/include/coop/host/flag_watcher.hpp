#pragma once

// Watches the shared flags in the running game, once per emulated frame, and
// moves them as docs/protocol.md ("Shared flags") asks:
//
// - A player's own changes go out as FLAG_SET (host: as FLAG_STATE).
// - FLAG_STATE and FLAG_SNAPSHOT from the server are written into the game,
//   and those writes are not seen as changes, so they are never sent back.
// - A FLAG_SNAPSHOT is held until its last part has come, then written all at
//   once; holding() says so, so the emulator can hold the game meanwhile.
// - A local change is kept until the host's answer for that flag comes: a
//   snapshot does not overwrite it, a FLAG_STATE does.
// - The host answers each FLAG_SET with FLAG_STATE of what came out, and sends
//   its whole table as FLAG_SNAPSHOT when asked.
// - Counts (FlagStore::is_count: small keys, Gold Skulltula tokens, heart
//   pieces) add up: a player sends its change as a count delta; the host's
//   game adds a delta (handed over in a FLAG_STATE event by its client, or
//   in a FLAG_SET) and sends the total as FLAG_STATE. A total is written on
//   top of any change the game made that is not sent yet, so two players
//   gaining at once both count (docs/protocol.md, "Counts").
//
// No sockets: messages come in already received (decoded or as bytes) and go
// out encoded. receive() only queues; every read and write of the game happens
// inside frame(), on the game's thread. Not thread-safe: call both from one
// thread, or lock around them.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <variant>
#include <utility>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/outgoing.hpp"
#include "coop/host/progress_drops.hpp"
#include "coop/host/ticks.hpp"
#include "coop/protocol/messages.hpp"

namespace coop::host {

enum class FlagRole : std::uint8_t {
  player,  // sends FLAG_SET, applies FLAG_STATE and FLAG_SNAPSHOT
  host,    // its game is the truth: sends FLAG_STATE, answers FLAG_SET
};

struct FlagStats {
  std::uint64_t changes_sent = 0;      // entries in FLAG_SET or own FLAG_STATE
  std::uint64_t entries_in = 0;        // entries of every flag message that came (forest-temple-b log)
  std::uint64_t answers_sent = 0;      // host: entries answering a FLAG_SET
  std::uint64_t applied = 0;           // entries written into the game
  std::uint64_t deltas_added = 0;      // host: count deltas added to the game (in applied too)
  std::uint64_t kept_local = 0;        // snapshot entries skipped over a pending change
  std::uint64_t snapshot_exact = 0;    // player: join snapshot values written as they are (#96)
  std::uint64_t snapshot_counts_rebased = 0;  // player: a snapshot count taken as it is in a load window (0151)
  std::uint64_t not_shared = 0;        // incoming entries not in the shared list
  std::uint64_t pickups_learned = 0;   // 64-bit keys taken as pickups from a message
  std::uint64_t pickup_resets = 0;     // a pickup's 0, ours or incoming: not passed on
  std::uint64_t max_drops_kept = 0;    // a max-rule value our game lowered: ours, not sent
  std::uint64_t max_caps_kept = 0;     // a rise of our own past cap_max's cap: put back, not sent
  std::uint64_t container_deltas = 0;  // row 218: a heart container rise of our own sent as a change (share_containers)
  std::uint64_t container_catch_ups = 0;  // row 218: a rise back up to the group's maximum (not a pickup): not sent
  std::uint64_t max_caps_left = 0;     // row 181: a capped rise left to the game after kMaxCapTries put-backs (not sent)
  std::uint64_t reset_holds_kept = 0;  // rows 136/137: the game's write-back of a value the host's save lowered
  std::uint64_t read_failures = 0;
  std::uint64_t write_failures = 0;    // each failed try; it is tried again next frame
  // A write the store refused because it holds that key for now (HoldFlagStore: a room gimmick flag held until
  // our game played its event or we leave the dungeon) or has no room for it in the game's queue now (busy, issue
  // 175). Waiting by design, so not a write failure: tried again
  // every frame until the hold lets it, which counted ~60 failures a second (events-next-a-11 probe: named
  // 0xb3a4fe84 = HavePlayedEvent.InsideTheDekuTree_Gimmick_FallingLadder, 5561 of 9235 in 90 s).
  std::uint64_t held_retries = 0;
  // Row 1180 (fix-pickup-key-write-loop-0144): writes our game refused because its table has no such flag at all
  // (FlagStore::known no: a 64-bit key its list never had). Parked, not tried each frame, not a write failure; tried
  // again when a load window ends. The first refusal of each key is said once (take_unknown_keys).
  std::uint64_t unknown_refused = 0;
  // The key with the most write failures so far, how many, and where (events-next-a-11: a log said ~60
  // failures a second after an event without saying which flag). Count 0 = none yet.
  FlagKey top_write_failure{};
  std::uint64_t top_write_failure_count = 0;
  const char* top_write_failure_site = "";
  const char* top_write_failure_why = "";  // row 2207: which layer refused it last (FlagStore::refusal)
  std::uint64_t bad_snapshots = 0;     // parts out of order: the snapshot is dropped
  std::uint64_t ignored_messages = 0;  // not a flag message, or not for this role
  std::uint64_t load_reverts = 0;      // the game's load undid a group value: written back
  std::uint64_t title_loads = 0;       // player: a load through the title, fewer flags back than kSaveLoadMin (#96)
  std::uint64_t native_loads = 0;      // save loads the game's own load nodes said (set_native_loads, patch 0024)
  std::uint64_t old_sign_loads = 0;    // with native loads on: windows the old signs called a save load (cross-check)
  std::uint64_t native_timeouts = 0;   // a load node's start with no save in after kNativeLoadMaxFrames
  std::uint64_t retry_loads = 0;       // of native_loads: Game Over's Try Again (the group's values back, no reset)
  std::uint64_t kept_loads = 0;        // host: a save behind the group loaded mid-session, the group's progress kept (row 360)
  std::uint64_t other_play_loads = 0;  // host: a save loaded mid-session of another play: it decides (row 360)
  std::uint64_t offline_loads = 0;     // player: the title was up while not connected, our changes put back (#96)
  std::uint64_t one_way_restores = 0;  // a one-way Bool (map, compass) back to 0: written back
  std::uint64_t down_only_kept = 0;    // a group's 1 not written over our 0 (share_down_only)
  std::uint64_t up_only_kept = 0;      // a group's 0 not written over our 1 (share_up_only)
  std::uint64_t host_resets = 0;       // host: FLAG_RESETs sent after its save load
  std::uint64_t load_acks_sent = 0;    // player: FLAG_LOADs sent (design-reset-fence-seq-0144)
  std::uint64_t load_claims_sent = 0;  // player: FLAG_LOADs claiming our number after a reconnect (phase 2)
  std::uint64_t reset_applied = 0;     // player: values written from a FLAG_RESET
  std::uint64_t counts_guarded = 0;    // a guarded count's gain taken back (guard_count)
  std::uint64_t rewards_guarded = 0;   // row 272: a once-per-save reward got twice, put back (guard_reward)
  std::uint64_t rewards_given_again = 0;  // C2-5: a put-back gain a Bool of our own then paid for, given again
  std::uint64_t doubled_gains = 0;     // a chest opened again here: its gain taken back (expect_doubled_gain)
  std::uint64_t raced_gains = 0;       // host: a player's guarded gain for a source the group had: not added
  std::uint64_t entries_unsent = 0;    // entries a message kind cannot carry: left out, the rest sent
  std::uint64_t event_reads = 0;       // use_events: flags read because the game wrote them
  std::uint64_t event_misses = 0;      // use_events: a change the audit found that no event had named
  // Rows 106/107: the two states in which a player sends none of its own changes (dungeon-items-next).
  std::uint64_t holding_frames = 0;    // 1/60 s held for a join snapshot's last part: diff() off, FLAG_STATE held
  std::uint64_t window_frames = 0;     // 1/60 s in a load window: our own changes not sent (docs/flags.md "Saves")
  std::uint64_t hold_timeouts = 0;     // a snapshot whose last part never came (kHoldMaxFrames): dropped
  std::uint64_t pending_now = 0;       // player: own changes sent and not answered yet (now, not a count)
  std::uint64_t full_reads = 0;        // use_events: frames that read the whole list (a load window, the first)
  // Row 140: a one-way value (a dungeon's floors, a map, a compass) the game lowered again right after our put-back:
  // the game's own value from then on, until the next load window (kMaxQuickUndos).
  std::uint64_t one_way_left = 0;
  // Row 140: of one_way_restores, the values left to the game put back once after a room or scene load (owed_).
  std::uint64_t one_way_owed = 0;
  // New Event spam (world-fails-0115): the table is the host's save's, never its title screen's defaults.
  std::uint64_t table_waits = 0;       // host: a table asked for inside a load window (the title): sent when it ends
  std::uint64_t table_resets = 0;      // host: of those, sent as the whole table in FLAG_RESET after its save load
  std::uint64_t own_save_kept = 0;     // player: a save load with no group values known yet: our save's values kept
  std::uint64_t run_frames = 0;        // 1/60 s in a Trial of Courage run (set_run): nothing sent or written
  std::uint64_t run_dropped = 0;       // flag messages received in a run: dropped (FLAG_ORIGIN, FLAG_SET)
  // rca-trial-outsider-flags-0144: what others stated meanwhile, kept for the story save (away_) and given to it
  // once at home through the live paths.
  std::uint64_t run_kept = 0;          // flag messages received in a run: kept in the away record
  std::uint64_t away_given = 0;        // ways home that gave the record (also an empty one)
  std::uint64_t away_entries = 0;      // the last way home: group changes given
  std::uint64_t away_exact = 0;        // of those: keys a FLAG_RESET named (written exactly)
  std::uint64_t away_counts = 0;       // of those: count changes the host added
  // design-progress-loss-0152 phase 2: count changes that came while our game loaded, and those a save load dropped.
  std::uint64_t counts_waited = 0;
  std::uint64_t counts_dropped = 0;
  std::uint64_t writes_dropped = 0;  // values that waited for our game before a save of ours that decides was in
  // Phase 3: count changes acked to their player (FLAG_DELTA_ACK); counts whose last value moved with a save load made
  // while not connected (H4).
  std::uint64_t counts_acked = 0;
  std::uint64_t away_loads_shifted = 0;
  std::uint64_t away_gains_kept = 0;  // player: gained while not connected, kept over the join snapshot and sent
  std::uint64_t unsure_resent = 0;  // a host's changes lost with its connection, sent again once back in the room
};

class FlagWatcher {
 public:
  FlagWatcher(SharedFlags shared, FlagRole role) : shared_(std::move(shared)), role_(role) {}

  // A message from the server. Flag messages are queued for the next frame();
  // anything else, or a message this role does not take (a host takes no
  // FLAG_SNAPSHOT, a player no FLAG_SET), is ignored. Both take FLAG_STATE:
  // a host's client answers FLAG_SETs itself, and its game takes the answer. False when ignored or the
  // bytes do not decode.
  bool receive(const protocol::Message& message);
  bool receive(std::span<const std::uint8_t> bytes);

  // Host: send the whole table as FLAG_SNAPSHOT at the next frame (starting
  // a session, taking over as host). Only the game's own save is a table:
  // inside a load window (the title screen, file select, a save loading, a
  // door) the request waits until the window ends. When a save load ended
  // it, the whole table goes out as FLAG_RESET, so every player takes the
  // host's save exactly; else (a door) as FLAG_SNAPSHOT. A table sent from
  // the title held the game's defaults (quests at 'Ready', no compass): a
  // guest whose save loaded first had them written back over its own, and
  // the host's load raised them again, each quest step showing the game's
  // 'New Event' notice (world-fails-0115).
  void request_snapshot() { snapshot_requested_ = true; }
  // Row 669: our save load's FLAG_RESET was refused (the connection dropped before it went out). The table asked
  // for at the reconnect goes out as FLAG_RESET, so the guests still take that save. Not a new load: take_reset()
  // stays false for it (this game cleared what the load undoes when it was made).
  void request_table_reset() {
    snapshot_requested_ = true;
    table_reset_owed_ = true;
  }
  // Row 669: a table asked for is still to go out (what must follow it waits).
  bool table_owed() const { return snapshot_requested_; }

  // One emulated frame: writes what came in, then compares the shared flags
  // with last frame, and returns the messages to send, in order.
  std::vector<Outgoing> frame(FlagStore& store);
  // design-progress-loss-0152 phase 3 (H4): instead of frame() while not connected, set_title() before it. no_link: no Link
  // to read (a load). Reads our counts, writes nothing: a save loaded in the drop is then not taken as play at the rejoin.
  void frame_away(FlagStore& store, bool no_link);

  // One-time pickups (docs/items.md, "One-time pickups"): a Gold Skulltula,
  // its token, a heart container or piece is a 64-bit-key flag keyed by the
  // actor's placement hash, and no list names those keys. The game's hook
  // calls this for each such actor it sees loaded; the key is shared from
  // then on, one way only: 0 to 1 is sent and written, a 1 never goes back
  // to 0 through the session (a key that the game resets on a scene change
  // must not put the pickup back for the others). False: already a pickup.
  bool share_pickup(FlagKey key);
  // These keys stay in this game for the rest of the session: off the shared
  // list, the pickups and the count guards, never sent, never written from a
  // message, and never shared again by a later share_* call or by learning
  // (Gold Skulltulas Not shared, docs/world.md; the mode holds for a whole
  // session, so there is no way back). Returns how many were shared before.
  std::size_t keep_local(std::span<const FlagKey> keys);
  bool kept_local(FlagKey key) const { return local_.contains(key); }
  // Row 218 (heart containers given to only some players): a max-rule int32
  // (PlayerStatus.MaxLife) whose rises add up across players as a heart
  // piece's count does, while the store still merges it by the highest value
  // (so drops, caps and reset holds stay as they are). A player sends a rise
  // of its own game past the group's maximum (group_int) as a count delta of
  // the part above it; the host adds it (add(), ItemFlagStore) and sends its
  // total. So two containers taken at once in two games give two, not one (an
  // absolute maximum kept only the higher). A rise up to the group's maximum
  // is our game catching up (its live copy given the group's hearts again),
  // not a pickup: not sent. While a cap is set (a beaten boss's area: the
  // boss's one container is a BOSS_HEART claim) or a reopened chest's gain is
  // expected (expect_doubled_gain), a rise goes out as its value, as before,
  // so the max rule makes two pickups of the same container one. A host's own
  // rise goes out as its total. Must be shared already; false otherwise.
  bool share_containers(FlagKey key);
  // The group's maximum of a max-rule int as this game last knew it (written
  // from the group, sent by us, or the host's save/snapshot), or nothing.
  std::optional<std::int32_t> group_int(FlagKey key) const;
  // The boss's one heart container (BOSS_HEART answer, coop_boss_scenes.h):
  // the hook writes the server's value into our game itself; the group has it,
  // so our game's rise to it is a catch-up, never a change of ours.
  void note_group_at_least(FlagKey key, std::int32_t value);
  // A named Bool that the game itself sets back to 0 (a room's own switch
  // state, reset when the room is left: docs/dungeon.md "Live dungeon
  // actions"): shared one way like a pickup (a 1 is sent and written, a 0 is
  // never sent and never written over a 1), and never written back after a
  // load (the room must be able to reset). Also a 64-bit key the game resets
  // per visit (ResetTypeValue 88) when its object stays and only its state is
  // the group's (a cow bone that gave its rupee): never noted in
  // take_written_for_others, which would take the object away. False: already
  // one way, or a pickup.
  bool share_one_way(FlagKey key);
  // A named Bool the game only ever lowers (issue 84: Mido's blocker, 1 until
  // he lets Link by, never set back to 1 by the game): a 1 from the group
  // (a host's save load, a join snapshot, an answer, a load's write-back) is
  // never written over our game's 0; our 0 goes to the group instead.
  // False: already down-only.
  bool share_down_only(FlagKey key);
  // The same rule the other way: a named Bool the game only ever raises (a
  // gate a story scene opens: the Deku Tree's mouth, the royal tomb, the
  // drained well): a 0 from the group is never written over our game's 1;
  // our 1 goes to the group instead. False: already up-only (or down-only).
  bool share_up_only(FlagKey key);
  // The pickup rule for a named Bool (a chest's opened flag,
  // issue 87: the game records a chest opened in a named Bool of its own,
  // not in the placement's 64-bit key). It is also noted in
  // take_written_for_others when written 0 to 1 for another player. False:
  // already shared one way.
  // (chest-live's; a load's 0 is still written back, unlike share_one_way.)
  bool share_pickup_named(FlagKey key);
  // With learning on, an incoming 64-bit key set to 1 that this game does not
  // share yet is taken as a pickup too (the player who took it was in a scene
  // this game has not loaded). At most kMaxLearned keys. Off by default here;
  // coop_hook.cpp turns it on whenever flags are shared (LICHII_COOP_PICKUPS=0
  // turns it off).
  void set_learn_pickups(bool on) { learn_ = on; }
  static constexpr std::size_t kMaxLearned = 4096;
  std::size_t pickups() const { return pickups_.size(); }

  // The 64-bit keys, and the named Bools shared by the pickup rule (share_pickup_named),
  // this watcher wrote 0 to 1 into the game for another
  // player (a chest opened, a pickup taken elsewhere), oldest first, since
  // the last call; at most kMaxWrittenForOthers are kept. A key the game
  // already had at 1 (opened here, the host's echo of it) is not in it. The
  // hook removes what is loaded of these (docs/items.md, "Chests").
  std::vector<FlagKey> take_written_for_others() { return std::exchange(written_for_others_, {}); }
  // One-way Bools (FlagStore::is_one_way) the game dropped to 0 and diff()
  // wrote back to 1 since the last call, for the log (issue 146). Each key
  // only the first time it is put back; stats().one_way_restores counts all.
  // dungeon-sync-b (#63/#76): with the values (a UInt's floors: before, the game's now, what was written), and
  // `kept` when the game's own value was kept instead: its dungeon's map (game_items map_of_floors) turned on
  // this frame or the one before, so the drop is the game's own map get writing its floors.
  struct OneWayRestore {
    FlagKey key;
    std::uint32_t before = 0;
    std::uint32_t now = 0;
    std::uint32_t put = 0;
    bool kept = false;
  };
  std::vector<OneWayRestore> take_one_way_restores() { return std::exchange(one_way_restored_, {}); }
  // Row 140 (flag-oneway-c): the game itself writes some one-way values from its own copy (the HUD screen's floors,
  // written back to EnteredFloorBit while Link is in the dungeon), so a put-back the game lowers again on the next
  // read is a fight we never win (49,223 put-backs in one host's session). Row 183 (a map that flickered "like
  // equipping and unequipping" after it was picked up): counting only drops within 2 diff passes let a game that
  // lowers the value a little later than that win forever, each put-back with a HUD refresh. So every drop of a
  // value we put back counts, however long after, until the next load window (a room or scene load clears the
  // count: issue 146's drop at a room change is still put back in each room); after kMaxQuickUndos the key is the
  // game's own until that window (set_loading): not put back, not sent (the group keeps its value), owed after it.
  static constexpr int kMaxQuickUndos = 2;
  std::vector<FlagKey> take_one_way_left() { return std::exchange(one_way_left_, {}); }
  // Row 140 (review of flag-oneway-c): the game lowers these from the HUD screen's own copy, which reads the flag in
  // only at its init and refresh, so a put-back must reach that copy or it is lowered again. True when a one-way
  // dungeon value was put back since the last call with a value the HUD was not given yet in this load window (row
  // 183: the same value again changes nothing for the HUD, and each refresh redraws it: the flicker): the hook asks the
  // game's own HUD refresh on the same frame (CoopMapRefresh WantNow). A value left to the game is put back once more
  // when the next room or scene load window ends (not after a save load: another save's floors are not this one's),
  // with that refresh, so the other player's floors reach the copy after a room load at the latest.
  bool take_hud_refresh() { return std::exchange(hud_refresh_, false); }
  // Row 140: a key whose write failed kFailureSayAt times this session (note_write_failure; once per key, for the log).
  struct KeepsFailing {
    FlagKey key;
    const char* site = "";
    std::uint64_t count = 0;
    const char* why = "";  // row 2207: which layer refused it (FlagStore::refusal)
  };
  static constexpr std::uint64_t kFailureSayAt = 60;
  std::vector<KeepsFailing> take_keeps_failing() { return std::exchange(keeps_failing_, {}); }
  // Row 1180: the keys our game refused as unknown since the last call (FlagStore::known no), each once a session,
  // for the log. unknown_parked(): how many such values wait now (tried again when a load window ends).
  std::vector<FlagKey> take_unknown_keys() { return std::exchange(unknown_new_, {}); }
  std::size_t unknown_parked() const { return unknown_.size(); }
  static constexpr std::size_t kMaxUnknown = 256;
  // Row 140: a max-rule rise past its cap whose put-back the game refused this often in a row is left (not sent,
  // not fought every frame) until the value changes again. Row 181: put-backs the game undid count too (cap_max).
  static constexpr int kMaxCapTries = 60;
  static constexpr std::size_t kMaxWrittenForOthers = 1024;

  // The counts (small keys, ...) our game itself lowered since the last call,
  // one entry per drop, oldest first: what the game did, never a total this
  // watcher wrote in (another player's spend). The hook gives a lock's second
  // key back only against one of these (docs/dungeon.md, "Locked doors").
  std::vector<FlagKey> take_own_count_drops() { return std::exchange(own_count_drops_, {}); }
  static constexpr std::size_t kMaxOwnCountDrops = 64;

  // A count that only one-time pickups raise (issue 89: the Gold Skulltula
  // tokens, raised only by a Skulltula's token, whose taking sets that
  // Skulltula's 64-bit key in the same scan). `sources` are shared as pickups
  // (share_pickup). Then a gain of `count` in our own game is sent only
  // against one of `sources` going 0 to 1 in our own game within
  // kGuardHoldFrames before or after it. A gain with none, while one of
  // `sources` was written 0 to 1 here for another player within the last
  // kGuardRecentFrames, is our game counting again what another player took
  // (the token stayed here): it is put back and not sent. A gain with none and
  // no such take (a cheat, or a source we do not know) is sent as before, once
  // the hold is over. A drop of our own while a gain is held, or just after
  // one was put back, cancels against it: the world sync gave that same token
  // back (docs/world.md, "both at once"). docs/items.md, "Gold Skulltulas".
  // As host: a player's FLAG_SET with one of `sources` at 1 that our game
  // (the group) had at 1 already is a token taken twice (both games took it
  // before either heard of the other): that player's next gain of `count`
  // within kRaceFrames is not added (one per such source), and our total is
  // stated again, so every game counts the token once.
  void guard_count(FlagKey count, std::span<const FlagKey> sources);
  static constexpr std::uint64_t kGuardHoldFrames = 90;
  static constexpr std::uint64_t kRaceFrames = 2 * kGuardHoldFrames;
  static constexpr std::uint64_t kGuardRecentFrames = 5 * 60 * 60;
  // Row 331 (a randomizer's Gold Skulltula token not counted): a seed puts tokens in chests, pots, freestanding
  // spots and rewards (OOTRR shuffle_skulltulas, on in its open_world preset), so a token can come with no
  // Skulltula key at all. Two rules keep such a token: (1) another one-time pickup of ours (a pickup key or named
  // pickup going 0 to 1 in our own game, not one of `sources`) within kOtherPickupFrames before the gain pays for
  // it like a source does (a chest's key is set when it opens, the item a few seconds later); (2) each source
  // written here for another player puts back at most ONE gain (the one token copy that stayed here), not every
  // unmatched gain for kGuardRecentFrames. Rule (1) pays a gain before the put-back only when tokens can lie
  // elsewhere (set_tokens_anywhere: the seed places a token off a Skulltula); otherwise (no seed, or a seed with
  // the Skulltulas vanilla) a token comes only from a Skulltula, so a pending take is used first and (1) pays only
  // the gains beyond the pending takes: the copy taken again right after a chest is still put back, as before.
  static constexpr std::uint64_t kOtherPickupFrames = 10 * 60;
  void set_tokens_anywhere(bool on) { tokens_anywhere_ = on; }
  struct CountGuarded {
    FlagKey count;
    std::int32_t amount = 0;  // the gain put back
  };
  // The gains guard_count put back since the last call, for the log.
  std::vector<CountGuarded> take_counts_guarded() { return std::exchange(counts_guarded_, {}); }

  // Row 272: a reward the game gives once per save (a bottle, an upgrade's next tier), got in two games at
  // once. Each game gives it relative to what it holds (the first empty bottle slot, the tier after the one
  // it has), so a game that already holds the other player's copy gives a second one somewhere else, and
  // the share (OR per slot, max per tier) keeps both. `units` are the reward's places, each one or more keys
  // that are got together (a bottle slot: its StockNum and its IsValid); `sources` are the once-per-save
  // Bools the reward's own flow sets as it gives it (Anju's MiniGame_CatchCucco_IsCompleted, ...), shared
  // from now on (share_pickup_named), so a game that hears of one first does not give it at all.
  // One guard per reward family (bottles; wallets; seed bags; quivers; bomb bags; stick and nut capacity):
  // each family's sources only ever pay for that family's units. Within it, every sender (each player, and
  // our own game) is counted apart over the last kRewardFrames: a Bool its flow set (or sent, even when ours
  // had it already) and a unit that went from empty to got. A sender's units count only up to its own Bools,
  // so a unit with no reward of its sender (a shop's bottle, a randomizer chest's) never uses another
  // reward's allowance. Our own gain is the same reward twice when another player's paired copy came and
  // every Bool on in that time is used up: put back in the same frame (each of its keys, exactly), never
  // sent. Other players' writes are judged once a frame, each unit and Bool as a whole (judge_rewards), so
  // the keys' order and a unit that comes a message before its Bool do not change the count; a join or reset
  // counts nothing. The flow's own give cannot be stopped from here (it read the Bool before the other
  // player's came, and our hook has no part in the game's pouch write). Co-op idle runs none of this.
  void guard_reward(std::span<const std::vector<FlagKey>> units, std::span<const FlagKey> sources);
  static constexpr std::uint64_t kRewardFrames = 60 * 60;  // a get scene's whole length, with room
  struct RewardGuarded {
    FlagKey key;  // the unit's first key
  };
  // The own gains guard_reward put back since the last call, for the log.
  std::vector<RewardGuarded> take_rewards_guarded() { return std::exchange(rewards_guarded_, {}); }
  // Our own player number, so the host's answer to our own reward Bool is not taken for another player's.
  void set_reward_self(std::uint8_t number) { reward_self_ = number; }
  // C2-5 (0.12.0): whether our Link is in an event now (our_link_in_event), before frame(); nullopt: not read
  // this frame (a load), the last word stays. Our own reward flow can give its copy only inside an event of our
  // Link (its check and its give are one talk or cutscene), so another player's copy counts against our gain
  // only when it landed in our Link's current event (or kRewardAfterEventFrames after it ended): one that came
  // before it (a theatre prize, then our Business Scrub's bag tier bought later) was there at our flow's check.
  // Never told (the emulator, a reader without the event word): every copy in kRewardFrames counts, as before.
  void set_our_event(std::optional<bool> in);
  static constexpr std::uint64_t kRewardAfterEventFrames = 2 * 60;  // the gain read a little after the event

  // Issue 195: our Link opened a chest that another player had opened
  // already (the hook shows it open, but its AI still lets it open again).
  // Its content was given in the other game and counted for the group, so
  // the next gain of a count (a small key, a heart piece; never a guarded
  // count, guard_count: no chest holds a token) in our own game within
  // kDoubledGainFrames is put back and not sent (take_counts_guarded reports
  // it). One call drops one gain. There is no table of what a chest holds,
  // so the caller bounds it to that chest's own get scene: the hook calls
  // end_doubled_gain() when our Link's event ends (or never started), and
  // kDoubledGainFrames is only a cap. Inside the scene our Link is held, so
  // the only count gain there is the chest's own (none for a map, compass
  // or rupees, and then nothing is taken).
  void expect_doubled_gain();
  // The reopened chest's get scene is over: nothing more is taken back.
  void end_doubled_gain() { doubled_ = 0; }

  // Boss cutscenes (lichii/hook/coop_boss_scenes.h, one heart container for
  // all): while a cap is set for a max-rule int, a rise of our own game's
  // value past `cap` is put back (to the higher of the value before and the
  // cap) and never sent, so a second pickup of the boss's one container
  // cannot raise the group through the max rule. Values from the group are
  // written as before, and a rise up to the cap is sent as any change. One
  // cap per key; a new call replaces it.
  // Row 181: MaxLife has a live copy (Link's Life component writes its own
  // max back into MaxLife), so a put-back alone was undone by the game at
  // once, put back again, and so on for ever: the container's item get waited
  // on the hearts and the heart-increase sound played on every pass (a
  // soft-lock). A put-back now starts a cap hold: held_lower() names the
  // value, the object walk lowers the live copy to it, and the game keeps it.
  // Every put-back counts (also one the game undid): after kMaxCapTries in
  // one hold the rise is left to the game (still never sent). The hold ends
  // once the game has kept the value for kResetQuietFrames, when the value
  // moves with no put-back (the group's value came), when the cap goes or
  // rises past it, and at the end of a load window or the session.
  void cap_max(FlagKey key, std::int32_t cap) {
    max_caps_[key] = cap;
    if (const auto h = cap_holds_.find(key); h != cap_holds_.end() && cap > h->second.low) cap_holds_.erase(h);
  }
  void clear_max_cap(FlagKey key) {
    max_caps_.erase(key);
    cap_holds_.erase(key);
  }

  // Rows 136/137 (boss-away-0115): the host's save load (FLAG_RESET) lowered a
  // max-rule int in our game (PlayerStatus.MaxLife after a boss's heart
  // container, a magic meter, a bag...). Some of them the game keeps a live
  // copy of and writes back (Link's Life component writes its own max into
  // MaxLife while he is in the scene): that rise is the replaced save's, not
  // progress. While the hold lasts, a rise of our game's value up to what it
  // had before the reset is put back to the reset value and never sent (else
  // the max rule raised the whole group again while the container's own
  // Heart_Container_Obtained went back to 0: the container repeats). A rise
  // past that is real progress: sent, the hold ends. The hold ends once the
  // value has stayed at the reset value for kResetQuietFrames (the game took
  // it), or when a load window ends (the game makes Link from the flags), or
  // when the session ends. The reset value while a hold lasts, else nothing
  // (the object walk lowers Link's own max to it).
  std::optional<std::int32_t> reset_lowered(FlagKey key) const {
    const auto it = reset_holds_.find(key);
    return it == reset_holds_.end() ? std::nullopt : std::optional<std::int32_t>(it->second.low);
  }
  // What a max-rule int's live copy is to be lowered to now: a reset hold's
  // value (reset_lowered), else a cap hold's (cap_max, row 181), else nothing
  // (the usual case, and always with co-op idle: no session, no watcher).
  std::optional<std::int32_t> held_lower(FlagKey key) const {
    if (const auto r = reset_lowered(key)) return r;
    const auto it = cap_holds_.find(key);
    return it == cap_holds_.end() ? std::nullopt : std::optional<std::int32_t>(it->second.low);
  }
  static constexpr int kResetQuietFrames = 60;
  static constexpr int kLowerWaitFrames = 30 * 60;  // row 238: how long a hold waits for the object walk
  // Row 238: the object walk saw our Link's own max at or under the hold's value (it lowered it, or it was):
  // the hold may end by its quiet time now. Emulator thread.
  // `seen` is Link's own max the walk saw (or lowered it to): only a value at or under THIS hold's counts, so an
  // answer for an earlier, higher hold (replaced since) does not end the wait of the new one.
  void lowered_done(FlagKey key, std::int32_t seen) {
    if (const auto it = reset_holds_.find(key); it != reset_holds_.end() && seen <= it->second.low) {
      it->second.awaiting_walk = false;
    }
  }
  static constexpr std::uint64_t kDoubledGainFrames = 5 * 60;
  static constexpr std::int32_t kMaxDoubledGains = 4;

  // The host left and this player takes over, or the other way round. Keeps
  // what is known of the game; drops a snapshot being held.
  void set_role(FlagRole role);
  FlagRole role() const { return role_; }

  // The game is loading (no Link to read: the title screen, a save being
  // loaded, a scene change). A load writes the save's own values over the
  // flags, also over ones the group set just before (issue 129: a switch
  // shared by the snapshot was reset by the joiner's save load, sent back as
  // 0, and the group's later 1 was written while the load ran and lost).
  // Saves (Alex, 2026-11-11, docs/flags.md "Saves"): the host's save is the
  // truth. While there is no Link nothing is sent. A save was loaded when,
  // in one window, no scene was loaded for kTitleFrames (the title screen
  // or file select) and kSaveLoadMin named flags went back (a Bool to 0, an
  // Int lower) with no Link. A door, warp, cutscene, time travel or death
  // keeps a scene loaded, and its room "enter" flags do not count then. Then nothing is sent until the window ends, when
  // the host sends what its load changed as FLAG_RESET, which replaces the
  // group's values, and a player's game takes the group's values back for
  // what its load changed (the group is not changed). One-way room flags
  // the game resets itself are never part of it. Without that sign, the
  // rules below hold as before.
  // Also, for a player, while loading and kSettleFrames after, a shared flag that the game moves
  // away from the group's value backwards (a Bool from 1 to 0; while
  // loading only, not in the settle time, an Int back to exactly the value
  // it had before the group's value came; counts are left to their delta
  // rule) is not sent: the group's value is written back. A Bool going to 1,
  // or an Int to any other value, is the game's own change and is sent.
  void set_loading(bool loading);

  // A shared value another game's change wrote into ours (the chat notices,
  // coop/host/notify.hpp): the flag, its value before and after, who made
  // the change (the asker named by FLAG_ORIGIN, else the host that sent it;
  // 0 when not known) and how it came.
  enum class ReceivedKind { live, join, reset };
  struct Received {
    FlagKey key;
    protocol::FlagEntry before;
    protocol::FlagEntry after;
    std::uint8_t from = 0;
    ReceivedKind kind = ReceivedKind::live;
  };
  // What was received since the last call (at most kMaxReceived kept).
  std::vector<Received> take_received() { return std::exchange(received_, {}); }

  // design-progress-loss-0152 phase 1: every write of ours that lowered a protected value of our game, and every count
  // our own game lowered in play, with its numbers and cause; and all counts at a save load, a FLAG_RESET and a join.
  const std::vector<ProgressDrop>& progress_drops() const { return progress_.drops(); }
  std::vector<std::string> take_progress_lines() { return progress_.take_lines(); }
  static constexpr std::size_t kMaxReceived = 4096;
  // A FLAG_ORIGIN names its asker for this many frames.
  static constexpr std::uint64_t kOriginFrames = 600;
  // Whether a scene (Banc) is loaded this frame. None for kTitleFrames in a
  // load window means the title screen or file select: the only way to a
  // save load (docs/flags.md, "Saves"). Default: loaded.
  void set_scene(bool readable) { scene_readable_ = readable; }
  // Hookshot's title menu is up (coop_title.cpp TitleUp), every frame, also
  // while not connected (frame() does not run then). A player's load window
  // with the title in it is a save load even with no flag back: a guest's own
  // richer save no longer sends its items into the host's file (player report
  // #96). A title while not connected puts back, at the next connection's
  // first frame with Link, what our game changed meanwhile. Never set on the
  // emulator (the old rule holds there). A host's load window with the title
  // in it is a save load too (forest-temple-a): its FLAG_RESET goes out.
  //
  // fix-rehost-small-keys-0152: the title screen goes away some frames before the game's load node starts, and the game
  // clears its flags in between while the Link of the play before may still read. That is no play (the small keys went
  // out as used): with set_native_loads, from the title's going until a load node speaks the game is loading.
  void set_title(bool up) {
    if (up && !title_up_) title_load_due_ = true;
    if (!up && title_up_) title_left_at_ = frames_;
    title_up_ = up;
    if (up) title_seen_ = true;
  }
  // Hookshot's save-load wraps (patch 0024, hos_coop_save_load.h): the game's own sequence nodes that load a save
  // (SeqExecuteLoadSaveData / SeqExecuteLoadTemporarySave's Enter) and say it is in
  // (SeqOneShotOnloadGameSaveDataWorldMgr): every save the game loads, from the title, the System menu's Load and
  // Game Over's Try Again. With them on, a save load is what they say and nothing else: from a start until the
  // save is in, the game is loading (Link read or not), and the save in is the save load (moved_: a host's
  // FLAG_RESET, a player's group values back). The old signs (no scene and flags back, the title menu) are only
  // counted then (stats().old_sign_loads), as a cross-check in the log. Off (the emulator, an older Hookshot): the
  // old signs decide, as before.
  void set_native_loads(bool on) { native_loads_ = on; }
  bool native_loads() const { return native_loads_; }
  void note_save_load_start() {
    native_loading_ = true;
    native_since_ = frames_;
    title_load_due_ = false;
  }
  // `retry`: Game Over's Try Again (patch 0024's Game Over mark, no title since). Not a save the player chose: as
  // host too, the group's values go back into our game and no FLAG_RESET goes out, so a host's death never takes
  // the group's unsaved progress (coordinator A's decision, 2026-11-16). A guest's load does that anyway.
  // `same_play` (row 360, the host): whether the slot loaded is a save of the playthrough the host played until now
  // (CoopGoldMode::Playthroughs, the slot's id against the one in force); nullopt: not known (decide_keep's own check).
  void note_save_loaded(bool retry = false, std::optional<bool> same_play = std::nullopt) {
    if (!native_loading_) native_fresh_ = true;  // row 360: no load start before it: the title's New Game
    native_same_play_ = same_play;
    native_loaded_ = true;
    title_load_due_ = false;
    native_retry_ = native_retry_ || retry;
  }
  // A start with no save in after this long (a load the game gave up): loading no more.
  static constexpr std::uint64_t kNativeLoadMaxFrames = 30 * 60;
  // A join snapshot whose last part has not come after this long is dropped as an out-of-order part is
  // (rows 106/107): held, a player sends none of its own changes and writes no FLAG_STATE. The server sends
  // every part at once on the reliable progress channel, so a whole snapshot takes well under a second.
  static constexpr std::uint64_t kHoldMaxFrames = 10 * 60;
  // FLAG_STATE messages kept while holding; one more drops the snapshot at once.
  static constexpr std::size_t kHeldStatesMax = 512;
  static constexpr int kTitleFrames = 30;
  static constexpr int kSaveLoadMin = 2;
  static constexpr int kSettleFrames = 120;
  // Row 1716: a no-Link stretch this long (1/60 s) inside a window's settle is a load and starts the settle over;
  // a shorter one (a frame the reader missed) only holds its own frames (set_loading).
  static constexpr std::uint64_t kReadMissFrames = 30;
  bool settling() const { return loading_ || settle_left_ > 0; }
  // The frames above (and kOriginFrames) are 1/60 s of this clock, not
  // calls to frame() (issue 106: high refresh calls it up to 165 a second).
  // Without a clock each call is one frame.
  void set_clock(GameTicks::Clock clock) { ticks_.set_clock(std::move(clock)); }

  // After a reconnect: drops anything queued or held, and the group values
  // of set_loading (the next snapshot brings them again). Local changes still
  // waiting for an answer are sent again at the next frame, since the answer
  // may have been lost with the connection.
  void reset();

  // True once after the host's save load reached this game: as host, its
  // FLAG_RESET went out; as player, one was applied. The game then drops its
  // own session-wide state the save undoes (docs/flags.md, "Saves").
  bool take_reset() { return std::exchange(reset_seen_, false); }

  // Once, when a save load was seen in a load window: how many distinct
  // flags went back, and how many frames had no scene (for the log line).
  struct SaveLoadSeen {
    int flags = 0;
    int frames = 0;
    bool native = false;  // the game's own load nodes said it (set_native_loads), not the old signs
    bool retry = false;   // Game Over's Try Again (the game's own load nodes said so): not a save chosen
    bool kept = false;    // host (row 360): a save behind the group mid-session; the group's progress goes back in
  };
  std::optional<SaveLoadSeen> take_save_load() {
    if (!seen_) return std::nullopt;
    seen_ = false;
    SaveLoadSeen s{seen_flags_, seen_frames_, native_loads_, window_retry_, window_keep_};
    seen_flags_ = 0;
    seen_frames_ = 0;
    return s;
  }

  // The game's own flag writes come as events (game_flag_events.hpp: the
  // game's write queues, read as its applier is about to take them). Once
  // on, a frame while playing reads only the flags the game wrote
  // (game_wrote) and those a rule here asks for, not the whole list. The
  // whole list is still read on the first frame, in every load window (a
  // save load changes most of it) and after game_wrote_all(). As an audit, a
  // small slice of the list is read each frame too (the whole list about
  // every kAuditFrames frames): a change found there that no event named
  // is handled as any other and counted in stats().event_misses, so a
  // missing event shows and costs a few seconds, never the change.
  void use_events(bool on) {
    if (on && !events_) baselined_ = false;  // the whole list first
    events_ = on;
  }
  bool uses_events() const { return events_; }
  // The game wrote this flag (any value; a flag not in the list is ignored).
  void game_wrote(FlagKey key) {
    if (!events_) return;
    if (wrote_.size() >= kMaxWrote) wrote_all_ = true; else wrote_.insert(key);
  }
  // Events were lost: the next frame reads the whole list.
  void game_wrote_all() { wrote_all_ = true; }
  // The flag census (flag_census.hpp): a list of ours has this key (shared, pickups, one-way, containers, down-only,
  // up-only, or kept local: one player's own on purpose). A key on none is what game_wrote ignores.
  bool listed(FlagKey key) const;
  // The census counts no write while a load window is open or a join snapshot is held (a load writes thousands).
  bool in_load_window() const { return window_ || holding_; }
  static constexpr std::size_t kAuditFrames = 240;
  static constexpr std::size_t kMaxWrote = 1u << 16;

  // A FLAG_SNAPSHOT has started and its last part has not come yet.
  bool holding() const { return holding_; }

  // design-rogue-core P1d: a Trial of Courage run, each game on its own run file. While on, frame() sends nothing
  // and writes nothing received (a load window without its one-minute line): the host's FLAG_RESET after its run
  // file's load included. Off again (after the story save's load window): a re-base, the next read is the
  // baseline, nothing sent for what the run file and the story save differ in. Every game sets it before its trip
  // to the title (the hook: CoopRogue::FlagsLocal). What other games stated while on is kept (away_), not
  // written: the first frame home after the baseline (no load window, no held snapshot) hands it to the story save
  // through the live paths, once (rca-trial-outsider-flags-0144).
  void set_run(bool on);
  bool run() const { return run_; }
  // How long (1/60 s) the snapshot has been held, and the load window open; 0 when not.
  std::uint64_t holding_for() const { return holding_ ? frames_ - holding_since_ : 0; }
  std::uint64_t window_for() const { return window_ ? frames_ - window_since_ : 0; }
  // Row 645 (fix-load-window-link-read-0141): why the load window is open now. Only the first three hold our own
  // changes (diff()'s window_ && loading_); in `settle` our Link is back, the changes go out again and the window
  // ends within kSettleFrames. The hook's "load window open" line names this, not the frame's Link read.
  enum class WindowHold {
    none,       // no window
    no_link,    // set_loading: no Link of ours read (a scene or room load, a cutscene that takes our Link away)
    title,      // set_loading: the title menu up (Hookshot), Link read or not
    save_load,  // the game's own load node started (or the title went, its load to come) and the save is not in yet
                // (native_forced_, kNativeLoadMaxFrames)
    settle,     // Link back: the settle frames after the hold, our changes sent
  };
  WindowHold window_hold() const {
    if (!window_) return WindowHold::none;
    if (!loading_) return WindowHold::settle;
    if (native_forced_) return WindowHold::save_load;
    return title_up_ ? WindowHold::title : WindowHold::no_link;
  }
  // How long (1/60 s) this window held our changes (its loading frames, from its start to its last loading frame),
  // and what held them last (never `settle`); 0 / none when no window.
  std::uint64_t window_held_for() const { return window_ ? window_held_at_ - window_since_ : 0; }
  WindowHold window_held_by() const { return window_ ? window_held_by_ : WindowHold::none; }
  // Row 1716: of this window, the frames (1/60 s) that held our changes (loading) and the stretches they came in;
  // 0 when no window. A long window with few held frames in many stretches is our Link read with short misses.
  std::uint64_t window_held_frames() const { return window_ ? window_held_frames_ : 0; }
  std::uint64_t window_stretches() const { return window_ ? window_stretches_ : 0; }
  // A held snapshot was dropped by kHoldMaxFrames or kHeldStatesMax since the last call (the hook's notice).
  bool take_hold_timeout() { return std::exchange(hold_timed_out_, false); }
  // Local changes sent and not answered yet.
  std::size_t pending() const { return pending_.size(); }
  const FlagStats& stats() const { return stats_; }
  const SharedFlags& shared() const { return shared_; }

  // design-flag-heal-0142 (flag_digest.hpp), read only: how the heal digest takes a shared key. monotone: a value
  // that only ever goes up for the group (an up-only gate, an item of the any or max rule); pickup: a one-time
  // pickup, as monotone, but shared as the object walk sees it, so left out of the digest's list id; none: not in
  // the digest (counts, mirror and per-player values, one-way room flags, down-only gates, unshared keys).
  enum class DigestClass : std::uint8_t { none, monotone, pickup };
  DigestClass digest_class(FlagKey key) const;
  // A key this game keeps lower than the group on purpose now: a reset or cap hold (held_lower), or a load
  // window's put-back over a higher value of ours (window_lowered_). Its digest bucket is not compared.
  bool digest_held(FlagKey key) const { return held_lower(key).has_value() || window_lowered_.contains(key); }

 private:
  using Incoming = std::variant<protocol::FlagSet, protocol::FlagState, protocol::FlagSnapshot,
                                protocol::FlagReset, protocol::FlagOrigin, protocol::FlagLoad, protocol::FlagDelta>;
  using Table = std::map<FlagKey, protocol::FlagEntry>;

  void handle(FlagStore& store, Incoming& message, Table& answers);
  void apply_state(FlagStore& store, const std::vector<protocol::FlagEntry>& flags);
  void apply_snapshot(FlagStore& store);
  // A snapshot that cannot finish: dropped, the game no longer held, what came meanwhile applied.
  void drop_snapshot(FlagStore& store);
  // The host's save load (FLAG_RESET): every value written exactly.
  void apply_reset(FlagStore& store, const std::vector<protocol::FlagEntry>& flags);
  // The group's value written as it is (no OR, max or mirror rule), except a
  // one-way flag that keeps our own value (keeps_own). True when written.
  bool write_exact(FlagStore& store, const protocol::FlagEntry& entry);
  // A load window (settling()) ends. Host: when its save load moved named
  // flags, the flags that moved go out as FLAG_RESET. Player: when its own
  // save load moved them, they go back to what the group had before.
  void end_window(FlagStore& store, std::vector<Outgoing>& out);
  // Takes the save-load sign when both parts are in (kSaveLoadMin distinct
  // flags back, kTitleFrames with no scene); from frame() and from diff().
  void see_save_load();
  // Row 360: on the host's own save load (not Try Again) whether the group's progress is kept (window_keep_).
  void decide_keep(FlagStore& store);
  // Row 360: `now` (the loaded save) is ahead of `before` (the group) by the key's own rule: a Bool raised (a
  // down-only one lowered), a max-rule Int higher, a bits UInt with a new bit.
  bool progress_raise(FlagStore& store, FlagKey key, const protocol::FlagEntry& before,
                      const protocol::FlagEntry& now) const;
  void answer_set(FlagStore& store, const protocol::FlagSet& set, Table& answers);
  bool write(FlagStore& store, const protocol::FlagEntry& entry);
  void add(FlagStore& store, const protocol::FlagEntry& delta);
  void diff(FlagStore& store, Table& changes);
  void send_snapshot(FlagStore& store, std::vector<Outgoing>& out);
  // Host: the whole table as FLAG_RESET at the end of a save load a table was asked for in (request_snapshot).
  void send_table_reset(FlagStore& store, std::vector<Outgoing>& out, bool again = false);

  // True when the entry is for a shared flag and may be applied: a pickup's
  // 0 is not, and an unknown 64-bit key set to 1 is learned first.
  bool takes(const protocol::FlagEntry& entry);
  // Records `value` as the group's, with the game's value before it.
  void note_group(const protocol::FlagEntry& value, const protocol::FlagEntry* before);

  SharedFlags shared_;
  FlagRole role_;
  ProgressDrops progress_;
  // Every count that is not 0, in our game now or in `table`: "ForestTemple.SmallKeyNum 2, ...".
  std::string counts_text(FlagStore& store, const Table* table = nullptr) const;
  // The entries of a FLAG_RESET that are counts, our game's value -> theirs; empty when none is.
  std::string counts_change_text(FlagStore& store, const std::vector<protocol::FlagEntry>& flags) const;
  // design-reset-fence-seq-0144: the server's room (its FLAG_LOAD at our join), the highest load number of the host's
  // FLAG_RESETs our game applied, and whether this frame owes the server that number back (FLAG_LOAD, sent before
  // the frame's FLAG_SET). Not cleared by reset(): phase 2 sends them again after a reconnect.
  std::uint32_t room_ = 0;
  std::uint32_t load_ = 0;
  bool ack_owed_ = false;
  // Phase 2: reset() (a welcome, a reconnect) owes the server the room and number our game had, sent FIRST in the next
  // frame, before the pending changes it resends (made from the game as it was then). claim_room_ 0: never told, none.
  bool claim_owed_ = false;
  std::uint32_t claim_room_ = 0;
  std::uint32_t claim_load_ = 0;
  // The server's FLAG_LOAD at our join: its number is acked once the snapshot after it is applied or dropped.
  bool join_ack_waiting_ = false;
  std::uint32_t join_load_ = 0;
  void join_snapshot_done();
  std::set<FlagKey> pickups_;  // one-way 64-bit keys
  std::set<FlagKey> local_;    // keep_local: never shared again
  std::set<FlagKey> containers_;  // row 218: max-rule ints whose rises add up (share_containers)
  std::set<FlagKey> one_way_;  // one-way named flags, no load write-back (share_one_way)
  std::set<FlagKey> down_only_;  // share_down_only
  std::set<FlagKey> up_only_;    // share_up_only
  // True (and counted) when `entry` would raise a down-only Bool our game
  // holds at 0, or lower an up-only Bool it holds at 1; the group's value
  // here becomes ours.
  bool keeps_own(FlagStore& store, const protocol::FlagEntry& entry);
  std::vector<FlagKey> written_for_others_;  // take_written_for_others
  std::vector<OneWayRestore> one_way_restored_;  // take_one_way_restores
  std::map<FlagKey, std::uint64_t> map_on_pass_;  // a one-way map Bool's 0 -> 1, by diff pass
  std::uint64_t diff_pass_ = 0;
  std::set<FlagKey> one_way_told_;           // keys take_one_way_restores gave once
  struct PutBack {
    std::uint64_t pass = 0;  // diff pass of our last put-back
    int undone = 0;          // drops after it since the load window began (row 183: however long after)
  };
  std::map<FlagKey, PutBack> put_back_;   // row 140: one-way put-backs
  std::set<FlagKey> game_owned_;          // row 140: left to the game until the next load window
  std::vector<FlagKey> one_way_left_;     // take_one_way_left
  std::map<FlagKey, protocol::FlagEntry> owed_;     // row 140: left to the game: the group's value, put back after a room load
  bool owed_due_ = false;                 // a room or scene load window ended (no save load): put owed_ back
  bool hud_refresh_ = false;              // take_hud_refresh
  std::map<FlagKey, std::uint32_t> hud_given_;  // row 183: the value each HUD item's refresh was asked for, this window
  void ask_hud(FlagKey key, std::uint32_t value);
  // Row 140: puts owed_ back (ORed with the game's floors), each once, after a room or scene load window.
  void put_owed(FlagStore& store);
  std::vector<KeepsFailing> keeps_failing_;  // row 140: note_write_failure, kFailureSayAt
  std::vector<FlagKey> own_count_drops_;     // take_own_count_drops
  struct Guard {
    std::int32_t held = 0;          // own gain not sent yet
    std::uint64_t held_since = 0;   // frame the oldest held gain was seen
    std::int32_t credit = 0;        // own source 0 to 1 not matched yet
    std::uint64_t credit_since = 0;
    std::deque<std::uint64_t> others;  // frames a source was written 0 to 1 for another player, not used by a put-back yet (row 331)
    std::int32_t other_credit = 0;  // row 331: own other one-time pickups 0 to 1 not matched yet
    std::uint64_t other_credit_since = 0;
    std::int32_t put_back = 0;      // gain just put back: an own drop cancels against it
    std::uint64_t put_back_at = 0;
    std::int32_t own = 0;           // that change, ours only
  };
  std::map<FlagKey, Guard> guards_;          // guard_count, by count
  bool tokens_anywhere_ = false;             // row 331: set_tokens_anywhere
  struct Raced {
    std::int32_t gains = 0;  // a player's gains of the count still to drop
    std::uint64_t at = 0;    // the frame the last raced source came
  };
  std::map<std::pair<FlagKey, std::uint8_t>, Raced> raced_;  // host: by count and player
  // Host: the sources in `set` the group had already, as gains to drop.
  void note_raced(FlagStore& store, const protocol::FlagSet& set);
  // Host: what of a player's delta for a guarded count is added (a raced gain
  // dropped); the rest of `entry`'s value.
  std::int32_t unraced(const protocol::FlagEntry& entry);
  std::map<FlagKey, std::int32_t> max_caps_;  // cap_max
  struct CapHold {
    std::int32_t low = 0;      // the value put back (the cap, or our value before when higher)
    int tries = 0;             // put-backs in this hold (refused or undone by the game)
    int quiet = 0;             // frames the game has kept `low`
    std::uint64_t put_at = 0;  // the frame of the last put-back
    std::uint64_t made_at = 0;  // row 238: the frame the hold began (a load window's end only clears older ones)
  };
  std::map<FlagKey, CapHold> cap_holds_;  // cap_max, held_lower (row 181)
  struct ResetHold {
    std::int32_t low = 0;    // the host's save's value (FLAG_RESET)
    std::int32_t high = 0;   // our game's value before it
    int quiet = 0;           // frames the game has kept `low`
    int tries = 0;           // put-backs the game refused or undid
    std::uint64_t put_at = 0;  // the frame of the last put-back
    // Row 238: a join or a host's save lowered MaxLife and Link's own Life component (the live copy the hearts are
    // drawn from) has not been seen lowered yet: the hold outlives its quiet time until the object walk says it
    // saw Link at or under `low` (lowered_done), at most kLowerWaitFrames. Else a game that never wrote its higher
    // max back (so nothing refreshed the hold) lost it before the walk ran, and showed more hearts than the group.
    bool awaiting_walk = false;
    int waited = 0;
    // Row 238: the frame the hold began. A load window's end clears the holds made BEFORE the window began (the game
    // made Link again from the flags in it); one made inside it (a reconnect's snapshot, a host's reset arriving
    // mid-window) came after Link was made, so Link still has the higher max: the hold must outlive the window.
    std::uint64_t made_at = 0;
  };
  // Row 238: a max-rule int the group's value was put back over in a load window (a guest's own save with more than the
  // group has): the value our game had, made a ResetHold when the window has ended (a window's start clears holds).
  std::map<FlagKey, std::int32_t> window_lowered_;
  // The one place that arms the hold for a value lowered from `had` to `low` (join, host save, guest's own load).
  void hold_lowered(const FlagKey& key, std::int32_t low, std::int32_t had);
  std::map<FlagKey, ResetHold> reset_holds_;  // reset_lowered
  // Rows 136/137: a rise of a held key (diff); true when handled (not sent).
  bool hold_reset(FlagStore& store, FlagKey key, const protocol::FlagEntry& before, const protocol::FlagEntry& now,
                  protocol::FlagEntry& seen);
  void age_reset_holds(FlagStore& store, std::uint32_t step);
  void age_cap_holds(FlagStore& store, std::uint32_t step);
  std::map<FlagKey, FlagKey> guard_source_;  // a source: its count
  Table added_;                              // count deltas add() put in this frame
  Table own_counts_;                         // host: our game's own count changes this frame, as changes (diff())
  std::vector<CountGuarded> counts_guarded_;  // take_counts_guarded
  // guard_reward (row 272).
  static constexpr std::uint8_t kRewardSelf = 0xff;  // our own game, as a sender
  struct RewardEvent {
    std::uint64_t at = 0;      // the frame
    std::uint8_t sender = 0;   // who: a player number, or kRewardSelf
    bool gain = false;         // a unit got; else `source` went on (or came, from another player's flow)
    FlagKey source{};
    std::uint64_t event = 0;   // another player's: the serial of our Link's event it landed in, 0 none
  };
  struct RewardPutBack {
    std::uint64_t at = 0;      // the frame
    std::size_t unit = 0;
    std::vector<protocol::FlagEntry> got;  // the unit's keys as our game gave them
  };
  struct RewardGuard {
    std::vector<std::vector<FlagKey>> units;
    std::vector<bool> got;             // each unit as last judged (any key not 0)
    std::vector<FlagKey> sources;
    std::vector<bool> source_on;       // each source as last judged
    std::deque<RewardEvent> events;    // the last kRewardFrames
    bool ready = false;                // every key read once: the save's own is no reward given now
    std::deque<RewardPutBack> put_backs;     // our gains put back in the last kRewardFrames (given again when a
                                       // Bool of our own then pays for them: a sale's Bool set after its give)
  };
  struct RewardUnit {
    std::size_t guard = 0;
    std::size_t unit = 0;
    std::uint64_t pass = 0;     // the diff pass that decided `put_back`
    bool put_back = false;
  };
  std::vector<RewardGuard> reward_guards_;
  std::map<FlagKey, std::pair<std::size_t, std::size_t>> reward_source_;  // source -> guard, its index
  std::map<FlagKey, RewardUnit> reward_key_;      // unit key -> its guard and unit
  std::map<FlagKey, std::uint8_t> reward_received_;  // unit and source keys other players wrote, by whom
  bool reward_quiet_ = false;                     // a join or reset state came: judged without counting
  std::uint8_t reward_self_ = 0;                  // set_reward_self: our player number (0: not known)
  std::vector<RewardGuarded> rewards_guarded_;    // take_rewards_guarded
  bool event_known_ = false;                      // set_our_event was ever told
  bool our_event_ = false;                        // our Link in an event now
  std::uint64_t event_serial_ = 0;                // counts our Link's events
  std::uint64_t event_end_ = 0;                   // the frame our Link's last event ended
  // Whether another player's event `e` may be the same reward our flow gives now (set_our_event).
  bool reward_races(const RewardEvent& e) const;
  // A Bool of our own just went on: our put-back gains it now pays for are given again (and sent).
  void reward_give_again(FlagStore& store, RewardGuard& guard);
  // Drops what is older than kRewardFrames.
  void prune_reward(RewardGuard& guard) const;
  // Whether our own gain of a unit now is a reward got twice (guard_reward).
  bool reward_twice(RewardGuard& guard) const;
  // Another player's write of `entry` landed (or is about to): judged at judge_rewards().
  void note_reward_received(FlagStore& store, const protocol::FlagEntry& entry);
  // Once a frame, after every received write and before our own changes are read: each source and unit as a
  // whole, so what other players' writes turned on counts whatever the keys' order or messages.
  void judge_rewards();
  // Our own change `before` -> `now` of `key`: true when it was put back (the reward got twice).
  bool reward_put_back(FlagStore& store, FlagKey key, const protocol::FlagEntry& before,
                       const protocol::FlagEntry& now);
  std::int32_t doubled_ = 0;                  // expect_doubled_gain: gains still to drop
  std::uint64_t doubled_until_ = 0;           // the frame they lapse
  void settle_guards(FlagStore& store, Table& changes);
  // Notes a 64-bit key about to be written to 1 when the game has it at 0.
  void note_for_others(FlagStore& store, const protocol::FlagEntry& entry);
  std::size_t learned_ = 0;
  bool learn_ = false;
  std::vector<Incoming> queue_;
  // rca-trial-outsider-flags-0144: the away record. Order-free, one entry per key: the last value of each; a key a
  // FLAG_RESET named stays exact with its last value; the host's count deltas summed; a whole join snapshot (a
  // reconnect in the run) replaces it. Kept over set_run(false)'s reset(), cleared by a reconnect's reset().
  struct Away {
    bool due = false;                           // home: given by the first frame that may (frame())
    bool read = false;                          // home: the story save's baseline read (a diff() since)
    std::optional<protocol::FlagLoad> load;     // the server's join number before the snapshot
    std::optional<Table> snapshot;              // a whole join snapshot
    Table parts;                                // one coming in parts
    std::uint16_t next_part = 0;
    std::uint16_t part_count = 0;
    Table exact;                                // FLAG_RESET keys
    std::uint32_t reset_load = 0;               // the highest FLAG_RESET load number
    Table states;                               // FLAG_STATE values (not exact)
    Table deltas;                               // host: count deltas, summed
    std::uint8_t from = 0;                      // the sender of the last kept FLAG_STATE/FLAG_RESET
    Table live;                                 // home, before the give: values that came live (newer: they win)
  };
  Away away_;
  void keep_away(Incoming& message);              // in a run: folds one message into away_
  void give_away(std::vector<Incoming>& queue);   // home: away_ as messages, first in the frame's queue
  void fold_live();                               // away_.live over the record's older values, then cleared
  // The chat notices (take_received).
  void note_received(const FlagKey& key, const protocol::FlagEntry& before, const protocol::FlagEntry& after);
  std::uint8_t from_ = 0;  // who sent the message being applied
  ReceivedKind received_kind_ = ReceivedKind::live;
  bool recording_ = false;  // applying another game's message
  std::vector<Received> received_;
  std::map<FlagKey, std::pair<std::uint8_t, std::uint64_t>> origin_;  // asker, frame
  // from_ becomes the asker FLAG_ORIGIN named for key (if fresh); used once.
  void take_origin(const FlagKey& key);
  std::uint64_t frames_ = 0;
  GameTicks ticks_;   // set_clock
  Table last_;        // each shared flag as the game last had it
  Table pending_;     // player: own changes waiting for the host's answer
  Table unwritten_;   // incoming values whose write failed; tried again
  // Row 159: the unwritten_ keys from an exact write (the host's save load, the join snapshot), tried again exact;
  // through write() the max rule kept our higher value, and the lower one was taken as written.
  std::set<FlagKey> unwritten_exact_;
  // Row 1180: values our game refused as unknown (FlagStore::known no), with whether the write was exact: out of
  // unwritten_ (no try each frame) until a load window ends (unpark_unknown); unknown_said_ keys are said once.
  std::map<FlagKey, std::pair<protocol::FlagEntry, bool>> unknown_;
  std::set<FlagKey> unknown_said_;
  std::vector<FlagKey> unknown_new_;
  bool park_unknown(FlagStore& store, const protocol::FlagEntry& entry, bool exact);
  void unpark_unknown();
  Table unadded_;     // host: count deltas not in our game yet: a failed write, or a load (counts_wait); tried again
  // design-progress-loss-0152 phase 2 (H2): a count delta that came while our game loads. Added at once, it was read
  // and written in a game about to be replaced: the save load took it away, and the group's count from before it was
  // put back (Try Again, a kept load) or stated without it. It waits: in unadded_, or in after_save_ when the window's
  // save was in already (the native load sign). A load that decides drops unadded_ (made in the game it replaces; its
  // chest's Bool goes back too) and states those counts; after_save_ is added, as such a Bool is written and stays.
  Table after_save_;
  // The same for other players' values our game had no room for (unwritten_) as the save came in: an opened chest
  // written into the save would stay open with its key dropped. Held from the save's coming in to the window's end: a
  // load that decides drops them and states the save's values; else they wait on as before.
  std::map<FlagKey, std::pair<protocol::FlagEntry, bool>> before_save_;  // with whether the write is exact
  // In a load window: what waited for our game (a held flag) as the load showed another value. The host's Try Again
  // and kept load put this back, not last_ (the load's own value on the way); a guest's load puts group_ back, also
  // for a flag in here whose save has what our game had before the load. Until the window ends.
  Table held_back_;
  std::set<FlagKey> dropped_writes_;
  void hold_before_save(FlagStore& store);
  void drop_before_save(FlagStore& store);
  void give_before_save();
  Table dropped_counts_;  // end_window: the deltas a deciding load dropped, their counts still to be stated
  bool counts_wait() const {
    return loading_ || title_up_ || native_loading_ || native_loaded_ || (window_ && moved_) ||
           (native_loads_ && title_load_due_);
  }
  void wait_count(const protocol::FlagEntry& delta);
  // design-progress-loss-0152 phase 3: other players' count changes (FLAG_DELTA) taken and not acked yet: acked by the
  // frame our game has them, with the new total. Forgotten with the counts that wait (reset(), set_role()).
  std::vector<protocol::FlagDeltaAck> count_acks_;
  void ack_counts(FlagStore& store, const Table& totals, std::vector<Outgoing>& out);
  // H4 (frame_away): our counts as last read in play while not connected; a load began since.
  Table away_counts_;
  bool away_load_ = false;
  // fix-rejoin-undoes-drop-progress-0153: what our game gained in a drop (an item, a song, a story Bool, a bigger
  // bag; not a count) reaches the group at the rejoin of the same room. The join snapshot wrote the group's older
  // value over it: last_ was not moved in the drop, so nothing was pending and nobody ever got it.
  void follow_away(FlagStore& store, bool no_link);  // frame_away: the flags that are no counts
  void judge_away_load(FlagStore& store);            // a load in the drop: a save's (its values are no play) or a room's
  void keep_away_gains(FlagStore& store);            // before the snapshot is written: our gains become pending
  void forget_away();
  static constexpr int kAwayReadEvery = 15;               // frames between two reads of the whole list in a drop
  bool rejoining_ = false;   // reset(): our game had this room's values when the connection went
  bool same_room_ = false;   // and the server's FLAG_LOAD named that room again
  bool was_host_ = false;    // we hosted when it went: no load number to claim, our gains go after the join's ack
  bool away_flags_load_ = false;  // a load began since away_flags_ was read
  int away_read_in_ = 0;
  Table away_flags_;   // as last read in play in the drop
  Table away_loaded_;  // what a save load in the drop put in: a gain counts from there
  std::map<FlagKey, std::int32_t> away_floor_;  // max-rule ints: up to this our game only got back what it had
  Table kept_;         // to send once the snapshot is in
  // fix-host-away-key-short-0152: a host's own changes go out once, with no answer. On a link that is dead and not yet
  // known to be, they are lost, but its counts are not (its client keeps those until the server has them): a key's use
  // reached the group and the door it opened did not. So the raises of the last kUnsureFrames are kept with the value
  // before each; back in the same room, one the group still lacks is sent as a change made now (keep_unsure).
  static constexpr std::uint64_t kUnsureFrames = 40 * 60;  // longer than a client waits on a silent server (30 s)
  struct Unsure {
    protocol::FlagEntry before;
    std::uint64_t at = 0;
  };
  std::map<FlagKey, Unsure> unsure_;
  bool unsure_due_ = false;  // reset() while host: judged by the join snapshot, or as host again by the server's answer
  bool keep_unsure(FlagStore& store, const protocol::FlagEntry& group);
  // What a load in the drop changed a count by is the load's: last_ moves with it, so (game now - last_) stays what
  // our game did in play.
  void shift_away(const FlagKey& key, const protocol::FlagEntry& now);
  // Deltas that waited, now added; each named to the player it came from (the chat notices, the log).
  void add_waited(FlagStore& store, Table deltas);
  // H5: pickups a save load of ours took back (1 -> 0). The whole-table FLAG_RESET names these 0s, also the
  // one sent again after a refused one; a pickup the group never had is still left out.
  std::set<FlagKey> reset_pickups_;
  // fix-rehost-small-keys-0152: a watcher kept over a reconnect (reset()). Until the join snapshot is in, a count's
  // change is not judged: whether what our game did while away counts depends on the room. The same room: our play,
  // added to the group's total (write()). Another room (the host hosted again: join_new_room_): its save decides, and
  // last_ is another session's count, so nothing of the difference is a change of ours.
  bool join_counts_ = false;
  bool join_new_room_ = false;
  std::uint64_t join_since_ = 0;                    // frames_ at reset()
  void join_counts_done(FlagStore& store);          // the snapshot is in (or never came): counts are judged again
  void put_back_later(FlagStore& store, FlagKey key, const protocol::FlagEntry& value);
  // A count that went up in play (a key found): the other half of the log's story.
  void say_gain(const FlagKey& key, std::int64_t had, std::int64_t now, std::uint8_t player);
  Table group_;         // each shared flag as the group last had it (set_loading)
  Table group_before_;  // an Int's value in our game just before group_ took it
  bool loading_ = false;
  int settle_left_ = 0;
  // A load window (docs/flags.md, "Saves"): from the first loading frame to
  // the end of the settle frames. Nothing is sent from inside it.
  bool window_ = false;
  bool moved_ = false;  // a save was loaded in it (the title seen, kSaveLoadMin flags back)
  std::set<FlagKey> back_keys_;  // distinct named flags gone back with no Link in this window
  bool seen_ = false;            // take_save_load: a save load was seen, not taken yet
  int seen_flags_ = 0;           // take_save_load: the sign was taken with these
  int seen_frames_ = 0;
  int no_scene_frames_ = 0;  // frames in this window with no scene loaded
  bool run_ = false;            // set_run
  bool native_loads_ = false;    // set_native_loads
  bool native_loading_ = false;  // note_save_load_start, until the save is in (or kNativeLoadMaxFrames)
  std::uint64_t native_since_ = 0;
  bool native_loaded_ = false;   // note_save_loaded, taken by the next frame()
  bool native_forced_ = false;   // loading_ held true by a load node's load (frame())
  bool native_retry_ = false;    // note_save_loaded(true), taken with it
  bool native_fresh_ = false;    // note_save_loaded with no note_save_load_start (New Game), taken with it
  bool window_new_game_ = false;  // row 360: this window's save is a new file: the host's, not kept
  std::optional<bool> native_same_play_;  // note_save_loaded's same_play, taken with it
  std::optional<bool> window_same_play_;  // row 360: this window's save is of the host's play (or another), if known
  bool window_retry_ = false;    // this window's save load is Game Over's Try Again
  // Row 360: host, this window's save load is behind the group (no item or up-only gate ahead of it) after the
  // host played in this session: the group's progress goes back into our game, only what the save is ahead in
  // goes out (FLAG_STATE), no FLAG_RESET. keep_decided_: decide_keep ran for this window.
  bool window_keep_ = false;
  bool keep_decided_ = false;
  bool host_played_ = false;  // host: Link in play (no load window) since we became host or the last reset()
  bool link_loading_ = false;    // set_loading's last value (no Link), for when that ends
  bool old_counted_ = false;     // this window's old sign counted in old_sign_loads
  bool scene_readable_ = true;  // set_scene
  bool title_up_ = false;       // set_title: up now
  bool title_load_due_ = false;       // set_title: it came up, and no load node has spoken since
  std::uint64_t title_left_at_ = 0;   // set_title: the frame it went (kNativeLoadMaxFrames bounds the wait)
  bool title_seen_ = false;     // set_title: up since the last frame() (also while not connected)
  bool window_title_ = false;   // the title was up in this load window
  bool check_offline_ = false;  // reset(): a connection's first frame with Link looks at title_seen_
  bool reset_seen_ = false;  // take_reset
  // Player: what last_ holds is worth putting back after our save load: our game played (Link, no load window)
  // since this watcher started, or the group's values came (a snapshot or a reset with flags). Neither: last_ is
  // what our title screen read (the game's defaults), and our save's own values are kept (world-fails-0115).
  bool played_ = false;
  bool group_known_ = false;
  bool table_waiting_ = false;  // host: request_snapshot is waiting for a load window to end (counted once)
  std::set<FlagKey> restate_;  // host: counts a delta was added to this frame
  bool resend_pending_ = false;
  bool snapshot_requested_ = false;
  bool table_reset_owed_ = false;  // row 669: request_table_reset
  bool holding_ = false;
  std::uint64_t holding_since_ = 0;  // frames_ at part 0
  bool hold_timed_out_ = false;      // take_hold_timeout
  std::uint64_t window_since_ = 0;   // frames_ when window_ opened
  std::uint64_t window_held_at_ = 0;           // frames_ at this window's last loading frame (window_held_for)
  WindowHold window_held_by_ = WindowHold::none;  // window_hold() then
  std::uint64_t window_held_frames_ = 0;          // row 1716: loading frames in this window (window_held_frames)
  std::uint64_t window_stretches_ = 0;            // row 1716: loading stretches in this window (window_stretches)
  bool frame_loading_ = false;                    // loading_ at the last frame() (a stretch's start)
  std::uint64_t miss_since_ = 0;                  // frames_ when set_loading's no-Link stretch began
  std::uint16_t snapshot_next_part_ = 0;
  std::uint16_t snapshot_part_count_ = 0;
  Table snapshot_;                        // parts so far
  std::vector<protocol::FlagState> held_states_;  // came while holding
  FlagStats stats_;
  // write_failures per key, for FlagStats::top_write_failure; at most kWriteFailureKeys keys (a new key past
  // that is counted in write_failures only).
  static constexpr std::size_t kWriteFailureKeys = 256;
  std::map<FlagKey, std::uint64_t> write_failure_keys_;
  // A refused write: held_retries when the store holds the key (and the hold refuses this write: hold_applies) or
  // is busy, else a write failure named by key, site and the layer that refused it (FlagStore::refusal). After a
  // write_exact: hold_applies = FlagStore::holds_exact of what was written.
  void note_write_failure(FlagStore& store, const FlagKey& key, const char* site, bool hold_applies = true);
  // Row 275: an exact (host's save / join snapshot) value that waits for a hold: group_ and last_ (see the .cpp).
  void note_waiting(FlagStore& store, const protocol::FlagEntry& entry);
  // use_events
  const std::vector<FlagKey>& diff_keys();
  bool events_ = false;
  bool baselined_ = false;       // a whole-list read was made since events came on
  bool wrote_all_ = false;       // game_wrote_all, or too many game_wrote
  std::set<FlagKey> wrote_;      // game_wrote since the last diff
  std::vector<FlagKey> visit_;   // this frame's flags: written, restated, then the audit's
  std::size_t audit_from_ = 0;   // where the audit's begin in visit_ (past the end: none)
  std::size_t audit_next_ = 0;   // the audit's place in the list
  std::size_t listed_ = 0;       // the list's size at the last whole read
};

}  // namespace coop::host
