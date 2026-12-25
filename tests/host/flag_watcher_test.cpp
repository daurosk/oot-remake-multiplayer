#include <doctest/doctest.h>
#include <algorithm>
#include <cstddef>

#include <map>
#include <memory>
#include <string_view>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/host/flag_watcher.hpp"
#include "coop/host/game_items.hpp"
#include "coop/host/lent_pouch.hpp"
#include "coop/protocol/codec.hpp"

using namespace coop::host;
namespace proto = coop::protocol;

namespace {

constexpr FlagKey kChest{0x1000u, 0};
constexpr FlagKey kDoor{0x2000u, 0};
constexpr FlagKey kKey0{0x3000u, 0};
constexpr FlagKey kKey1{0x3000u, 1};
constexpr FlagKey kHearts{0x4000u, 0};  // in the game, not shared

proto::FlagEntry entry(FlagKey key, std::uint32_t value,
                       proto::FlagKind kind = proto::FlagKind::boolean) {
  return {key, kind, value};
}

// The game's flags, as the emulator would give them.
class FakeStore : public FlagStore {
 public:
  std::map<FlagKey, proto::FlagEntry> values;
  std::set<FlagKey> unreadable;
  std::set<FlagKey> unwritable;
  std::set<FlagKey> no_room;  // refused for room in the game's queue (busy)
  std::set<FlagKey> not_in_table;  // row 1180: the game's table has no such flag (known: no)
  bool table_out = false;          // row 1180: the 64-bit key list is not in (known: not_yet)
  int writes = 0;
  int tries = 0;  // every write asked, refused or not

  void set(FlagKey key, std::uint32_t value) { values[key] = entry(key, value); }
  std::uint32_t get(FlagKey key) const { return values.at(key).value; }

  std::optional<proto::FlagEntry> read(FlagKey key) override {
    if (unreadable.contains(key)) return std::nullopt;
    const auto it = values.find(key);
    if (it == values.end()) return std::nullopt;
    return it->second;
  }
  bool write(const proto::FlagEntry& e) override {
    const FlagKey key = key_of(e);
    ++tries;
    if (unwritable.contains(key) || no_room.contains(key) || !values.contains(key)) return false;
    ++writes;
    values[key] = e;
    return true;
  }
  const char* refusal() override { return "the fake game"; }
  bool busy(FlagKey key) override { return no_room.contains(key); }
  Known known(FlagKey key) override {
    if (key.kind == FlagKeyKind::key64 && table_out) return Known::not_yet;
    return not_in_table.contains(key) ? Known::no : Known::yes;
  }
};

SharedFlags shared() { return SharedFlags({kChest, kDoor, kKey0, kKey1}); }

FakeStore game() {
  FakeStore store;
  for (FlagKey k : {kChest, kDoor, kKey0, kKey1, kHearts}) store.set(k, 0);
  return store;
}

std::vector<proto::Message> decode(const std::vector<Outgoing>& out) {
  std::vector<proto::Message> messages;
  for (const auto& o : out) {
    proto::Message m;
    REQUIRE(proto::decode(o.bytes, m) == proto::Error::none);
    CHECK(proto::check_received(m, proto::Sender::client, o.channel) == proto::Error::none);
    CHECK(o.channel == proto::kChannelProgress);
    messages.push_back(std::move(m));
  }
  return messages;
}

template <typename M>
std::vector<proto::FlagEntry> only(const std::vector<Outgoing>& out) {
  const auto messages = decode(out);
  REQUIRE(messages.size() == 1);
  const auto* m = std::get_if<M>(&messages[0]);
  REQUIRE(m);
  return m->flags;
}

proto::FlagState state(std::vector<proto::FlagEntry> flags) { return {1, std::move(flags)}; }

// design-progress-loss-0152: a write of ours (or our game's own spend) that lowered a value, recorded for `cause`.
bool dropped(const FlagWatcher& w, FlagKey key, std::uint32_t before, std::uint32_t after, DropCause cause) {
  return std::any_of(w.progress_drops().begin(), w.progress_drops().end(), [&](const ProgressDrop& d) {
    return d.key == key && d.before == before && d.after == after && d.why.cause == cause;
  });
}
bool no_drop_without_cause(const FlagWatcher& w) {
  return std::none_of(w.progress_drops().begin(), w.progress_drops().end(),
                      [](const ProgressDrop& d) { return d.why.cause == DropCause::none; });
}

}  // namespace

TEST_CASE("flag watcher: the first frame is the baseline and sends nothing") {
  FakeStore store = game();
  store.set(kChest, 1);
  FlagWatcher w(shared(), FlagRole::player);
  CHECK(w.frame(store).empty());
  CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher: the game's changes go out as one FLAG_SET") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.set(kChest, 1);
  store.set(kKey1, 1);
  store.set(kHearts, 3);  // not shared: never sent
  const auto flags = only<proto::FlagSet>(w.frame(store));
  CHECK(flags == std::vector{entry(kChest, 1), entry(kKey1, 1)});
  CHECK(w.pending() == 2);
  CHECK(w.frame(store).empty());  // no change, nothing more
  CHECK(w.stats().changes_sent == 2);

  // Any change of value or kind counts.
  store.values[kDoor] = entry(kDoor, 0, proto::FlagKind::int32);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kDoor, 0, proto::FlagKind::int32)});
}

TEST_CASE("flag watcher: more than kMaxFlagEntries changes are split into several messages") {
  std::vector<FlagKey> keys;
  FakeStore store;
  for (std::uint32_t i = 0; i < 5000; ++i) {
    keys.push_back({i, 0});
    store.set({i, 0}, 0);
  }
  FlagWatcher w(SharedFlags(keys), FlagRole::player);
  w.frame(store);
  for (FlagKey k : keys) store.set(k, 1);
  const auto messages = decode(w.frame(store));
  REQUIRE(messages.size() == 2);
  CHECK(std::get<proto::FlagSet>(messages[0]).flags.size() == proto::kMaxFlagEntries);
  CHECK(std::get<proto::FlagSet>(messages[1]).flags.size() == 5000 - proto::kMaxFlagEntries);
}

TEST_CASE("flag watcher: a FLAG_STATE is written and not sent back") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1), entry(kHearts, 9)})));
  CHECK(store.get(kDoor) == 0);  // nothing is written outside frame()
  CHECK(w.frame(store).empty());  // written, and no echo
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kHearts) == 0);  // not shared: left alone
  CHECK(w.stats().not_shared == 1);
  CHECK(w.frame(store).empty());

  // The same through the wire bytes.
  const auto bytes = proto::encode(state({entry(kDoor, 0)}));
  REQUIRE(bytes);
  CHECK(w.receive(*bytes));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);
}

TEST_CASE("flag watcher: a refused write names its key in the stats (events-next-a-11)") {
  FakeStore store = game();
  store.unwritable.insert(kDoor);
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.stats().top_write_failure_count == 0);
  CHECK(w.receive(state({entry(kDoor, 1), entry(kChest, 1)})));
  w.frame(store);
  w.frame(store);  // tried again
  CHECK(store.get(kChest) == 1);
  CHECK(w.stats().write_failures >= 1);
  CHECK(w.stats().top_write_failure == kDoor);
  CHECK(w.stats().top_write_failure_count == w.stats().write_failures);
  CHECK(std::string_view(w.stats().top_write_failure_site) == "write");
}

TEST_CASE("flag watcher: 64-bit keys go out, come in and fill a snapshot") {
  const FlagKey box_a = FlagKey::key64_flag(0x2fa4c1d09b7e6a35ull);
  const FlagKey box_b = FlagKey::key64_flag(0x1000u);  // same number as kChest
  const FlagKey pot = FlagKey::key64_flag(0x77u);       // in the game, not shared
  FakeStore store = game();
  for (FlagKey k : {box_a, box_b, pot}) store.set(k, 0);
  const SharedFlags list({kChest, box_a, box_b});
  FlagWatcher w(list, FlagRole::player);
  w.frame(store);

  store.set(box_a, 1);
  store.set(pot, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(box_a, 1)});
  CHECK(w.pending() == 1);

  // The host's answer over the wire, with box_b opened by someone else.
  const auto bytes = proto::encode(state({entry(box_a, 1), entry(box_b, 1), entry(pot, 0)}));
  REQUIRE(bytes);
  CHECK(w.receive(*bytes));
  CHECK(w.frame(store).empty());
  CHECK(w.pending() == 0);
  CHECK(store.get(box_b) == 1);
  CHECK(store.get(kChest) == 0);  // the named flag with the same number is untouched
  CHECK(store.get(pot) == 1);     // not shared: left alone

  // As host, the snapshot holds both kinds.
  FlagWatcher h(list, FlagRole::host);
  h.request_snapshot();
  const auto parts = decode(h.frame(store));
  REQUIRE(parts.size() == 1);
  CHECK(std::get<proto::FlagSnapshot>(parts[0]).flags ==
        std::vector{entry(kChest, 0), entry(box_b, 1), entry(box_a, 1)});
}

TEST_CASE("flag watcher: a local change is kept until the host answers") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.set(kChest, 1);
  w.frame(store);
  REQUIRE(w.pending() == 1);

  // A snapshot made before the host saw the change does not undo it.
  w.receive(proto::FlagSnapshot{0, 1, {entry(kChest, 0), entry(kDoor, 1)}});
  CHECK(w.frame(store).empty());
  CHECK(store.get(kChest) == 1);
  CHECK(store.get(kDoor) == 1);
  CHECK(w.stats().kept_local == 1);

  // The host's answer wins, even when it says no.
  w.receive(state({entry(kChest, 0)}));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kChest) == 0);
  CHECK(w.pending() == 0);
}

// design-reset-fence-seq-0144: the frame that applied a FLAG_RESET sends its FLAG_LOAD and nothing else.
static bool only_ack(const std::vector<Outgoing>& out) {
  const auto messages = decode(out);
  return messages.size() == 1 && std::holds_alternative<proto::FlagLoad>(messages[0]);
}

TEST_CASE("design-reset-fence-seq-0144: the frame that applies the host's save load acks it before its own changes") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.receive(proto::FlagLoad{0xabcdu, 3});  // the server's room and number at our join
  w.frame(store);
  store.set(kChest, 1);
  w.frame(store);  // sent, pending
  // Two parts of a host save load come in one frame, and the game changes a flag that same frame.
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 0)}, 4}));
  CHECK(w.receive(proto::FlagReset{1, {entry(kChest, 0)}, 5}));
  store.set(kKey0, 1);
  auto out = decode(w.frame(store));
  REQUIRE(out.size() == 2);
  // One ack, the highest number, FIRST; then the FLAG_SET made from the game with the load.
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 5});
  CHECK(std::holds_alternative<proto::FlagSet>(out[1]));
  CHECK(w.stats().load_acks_sent == 1);
  // The next frame's change goes with no ack (it is after it on the channel).
  store.set(kDoor, 1);
  out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::holds_alternative<proto::FlagSet>(out[0]));
  // A reset with no change of the game that frame is acked alone.
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 0)}, 6}));
  out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 6});
  CHECK(w.stats().load_acks_sent == 2);
}

TEST_CASE("design-reset-fence-seq-0144: after joining another room, the acks carry that room's numbers") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.receive(proto::FlagLoad{0xabcdu, 0});
  w.frame(store);
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 0)}, 7}));
  auto out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 7});
  // A reconnect to a server started again: a new room, its loads counted from 0. Its first load is 1, not 7.
  w.reset();
  w.receive(proto::FlagLoad{0x1234u, 0});
  w.frame(store);
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 1)}, 1}));
  out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0x1234u, 1});
  // A rejoin of the same room keeps the number it had (never above the server's).
  w.reset();
  w.receive(proto::FlagLoad{0x1234u, 1});
  w.frame(store);
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 0)}, 2}));
  out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0x1234u, 2});
}

TEST_CASE("design-reset-fence-seq-0144: a host's watcher never acks a save load") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.receive(proto::FlagLoad{0xabcdu, 0});
  w.frame(store);
  CHECK_FALSE(w.receive(proto::FlagReset{1, {entry(kDoor, 0)}, 1}));  // a host sent its own
  for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagLoad>(m));
  CHECK(w.stats().load_acks_sent == 0);
}

TEST_CASE("design-reset-fence-seq-0144 p2: a reconnect claims the old number, resends, then acks the join after its snapshot") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  // Our join: the room and number 3, then an empty table (the host had none): the snapshot applied, the join acked.
  w.receive(proto::FlagLoad{0xabcdu, 3});
  w.receive(proto::FlagSnapshot{0, 1, {}});
  CHECK(only_ack(w.frame(store)));
  CHECK(w.stats().load_acks_sent == 1);
  store.set(kChest, 1);
  w.frame(store);  // sent, never answered
  REQUIRE(w.pending() == 1);
  // The connection drops; the reconnect's welcome. The server's join (number 5) and its snapshot (two parts) come.
  w.reset();
  w.receive(proto::FlagLoad{0xabcdu, 5});
  w.receive(proto::FlagSnapshot{0, 2, {entry(kDoor, 1)}});
  auto out = decode(w.frame(store));
  // Held: the claim of the number our game had goes at once, nothing else yet.
  REQUIRE(out.size() == 1);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 3});
  CHECK(w.stats().load_claims_sent == 1);
  // The last part, and our game changes another flag that frame: the resend (made before the loads), then the join's
  // ack, then the new change.
  w.receive(proto::FlagSnapshot{1, 2, {entry(kKey1, 0)}});
  store.set(kKey0, 1);
  out = decode(w.frame(store));
  REQUIRE(out.size() == 3);
  REQUIRE(std::holds_alternative<proto::FlagSet>(out[0]));
  CHECK(std::get<proto::FlagSet>(out[0]).flags == std::vector{entry(kChest, 1)});
  CHECK(std::get<proto::FlagLoad>(out[1]) == proto::FlagLoad{0xabcdu, 5});
  REQUIRE(std::holds_alternative<proto::FlagSet>(out[2]));
  CHECK(std::get<proto::FlagSet>(out[2]).flags == std::vector{entry(kKey0, 1)});
  CHECK(w.stats().load_acks_sent == 2);
  CHECK(w.stats().load_claims_sent == 1);
}

TEST_CASE("design-reset-fence-seq-0144 p2: a drop while another room's join snapshot is held claims 0 there") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.receive(proto::FlagLoad{0xabcdu, 3});
  w.receive(proto::FlagSnapshot{0, 1, {}});
  w.frame(store);
  store.set(kChest, 1);
  w.frame(store);  // sent, never answered
  REQUIRE(w.pending() == 1);
  // Another server (room 0x1234, number 5): its snapshot is held when the connection drops again.
  w.reset();
  w.receive(proto::FlagLoad{0x1234u, 5});
  w.receive(proto::FlagSnapshot{0, 2, {entry(kDoor, 1)}});
  auto out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 3});
  // The rejoin of that room claims 0 there: our game never had its loads, so the resend is judged by none.
  w.reset();
  out = decode(w.frame(store));
  REQUIRE_FALSE(out.empty());
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0x1234u, 0});
}

TEST_CASE("design-reset-fence-seq-0144 p2: a resend in the frame that acks a host load goes before the ack") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.receive(proto::FlagLoad{0xabcdu, 0});
  w.receive(proto::FlagSnapshot{0, 1, {}});
  w.frame(store);
  store.set(kChest, 1);
  w.frame(store);
  REQUIRE(w.pending() == 1);
  w.reset();  // no join FLAG_LOAD yet; the host's save load (number 1) comes first
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 1)}, 1}));
  const auto out = decode(w.frame(store));
  REQUIRE(out.size() == 3);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 0});  // the claim
  REQUIRE(std::holds_alternative<proto::FlagSet>(out[1]));
  CHECK(std::get<proto::FlagSet>(out[1]).flags == std::vector{entry(kChest, 1)});
  CHECK(std::get<proto::FlagLoad>(out[2]) == proto::FlagLoad{0xabcdu, 1});  // the ack after it
}

TEST_CASE("design-reset-fence-seq-0144 p2: no claim when never told a room, none from a host's watcher") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.reset();
  CHECK(w.frame(store).empty());
  CHECK(w.stats().load_claims_sent == 0);
  FlagWatcher h(shared(), FlagRole::host);
  h.receive(proto::FlagLoad{0xabcdu, 2});
  h.frame(store);
  h.reset();
  for (const auto& m : decode(h.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagLoad>(m));
  CHECK(h.stats().load_claims_sent == 0);
  CHECK(h.stats().load_acks_sent == 0);
}

TEST_CASE("flag watcher: the server's answer to a change refused after the host's save load puts the value back") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  w.receive(proto::FlagReset{1, {entry(kDoor, 0)}});
  w.frame(store);
  REQUIRE(store.get(kDoor) == 0);
  // The room sets it again right after the reset: sent, and refused by the server's fence.
  store.set(kDoor, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kDoor, 1)});
  REQUIRE(w.pending() == 1);
  // The server's answer (the host's number, the group's value): written back, no longer pending, nothing resent.
  w.receive(state({entry(kDoor, 0)}));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);
  CHECK(w.pending() == 0);
}

TEST_CASE("flag watcher: a one-way change refused after the host's save load is sent again, not left pending") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  CHECK(w.share_one_way(kChest));  // a room's own switch state
  w.frame(store);
  w.receive(proto::FlagReset{1, {entry(kChest, 0)}});
  w.frame(store);
  // The room presses it again right after the reset: sent, and refused by the server's fence.
  store.set(kChest, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
  REQUIRE(w.pending() == 1);
  // The server's answer is a 0: never written over a one-way 1, and ours is sent again.
  w.receive(state({entry(kChest, 0)}));
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
  CHECK(store.get(kChest) == 1);
  // The host's answer once the fence is over clears it.
  w.receive(state({entry(kChest, 1)}));
  CHECK(w.frame(store).empty());
  CHECK(w.pending() == 0);
}

TEST_CASE("flag watcher: a pickup never becomes one way, and a one-way key is no pickup for the game to remove") {
  const FlagKey taken = FlagKey::key64_flag(0x71fd2ef100000001);
  const FlagKey state_key = FlagKey::key64_flag(0x71fd2ef100000002);
  FakeStore store = game();
  store.values[taken] = entry(taken, 0);
  store.values[state_key] = entry(state_key, 0);
  FlagWatcher w(shared(), FlagRole::player);
  CHECK(w.share_pickup(taken));
  CHECK_FALSE(w.share_one_way(taken));
  CHECK(w.share_one_way(state_key));
  w.frame(store);
  w.receive(state({entry(taken, 1), entry(state_key, 1)}));
  w.frame(store);
  CHECK(store.get(taken) == 1);
  CHECK(store.get(state_key) == 1);
  CHECK(w.take_written_for_others() == std::vector{taken});
}

TEST_CASE("flag watcher: a snapshot is held until its last part, then written") {
  FakeStore store = game();
  store.set(kKey1, 1);
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);

  w.receive(proto::FlagSnapshot{0, 3, {entry(kChest, 1)}});
  w.receive(proto::FlagSnapshot{1, 3, {entry(kDoor, 1)}});
  CHECK(w.frame(store).empty());
  CHECK(w.holding());
  CHECK(store.get(kChest) == 0);  // nothing written yet

  // The game's own changes while held wait too.
  store.set(kKey0, 1);
  CHECK(w.frame(store).empty());

  // A state after the snapshot is applied after it.
  w.receive(proto::FlagSnapshot{2, 3, {entry(kKey1, 0), entry(kHearts, 5)}});
  w.receive(state({entry(kDoor, 0)}));
  const auto out = w.frame(store);
  CHECK_FALSE(w.holding());
  CHECK(store.get(kChest) == 1);
  CHECK(store.get(kDoor) == 0);
  CHECK(store.get(kKey1) == 0);
  CHECK(store.get(kHearts) == 0);
  // Only the game's own change goes out, not the snapshot's writes.
  CHECK(only<proto::FlagSet>(out) == std::vector{entry(kKey0, 1)});
}

TEST_CASE("flag watcher: states that come while holding wait for the snapshot") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.receive(proto::FlagSnapshot{0, 2, {entry(kDoor, 1)}});
  w.frame(store);
  w.receive(state({entry(kDoor, 0)}));
  w.frame(store);
  CHECK(store.get(kDoor) == 0);
  w.receive(proto::FlagSnapshot{1, 2, {}});
  w.frame(store);
  CHECK(store.get(kDoor) == 0);  // the snapshot, then the newer state
}

TEST_CASE("flag watcher: a part out of order drops the snapshot") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.receive(proto::FlagSnapshot{0, 3, {entry(kChest, 1)}});
  w.receive(proto::FlagSnapshot{2, 3, {entry(kDoor, 1)}});
  w.frame(store);
  CHECK_FALSE(w.holding());
  CHECK(store.get(kChest) == 0);
  CHECK(w.stats().bad_snapshots == 1);

  // A part with no start is dropped too; a fresh start works.
  w.receive(proto::FlagSnapshot{1, 2, {entry(kChest, 1)}});
  w.receive(proto::FlagSnapshot{0, 1, {entry(kChest, 1)}});
  w.frame(store);
  CHECK(w.stats().bad_snapshots == 2);
  CHECK(store.get(kChest) == 1);
}

TEST_CASE("flag watcher: failed reads are skipped, failed writes tried again") {
  FakeStore store = game();
  store.unreadable.insert(kDoor);
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.set(kChest, 1);
  store.set(kDoor, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
  CHECK(w.stats().read_failures == 2);

  // Readable again: its first good read is a baseline, not a change.
  store.unreadable.clear();
  CHECK(w.frame(store).empty());

  store.unwritable.insert(kKey0);
  w.receive(state({entry(kKey0, 1)}));
  w.frame(store);
  CHECK(store.get(kKey0) == 0);
  CHECK(w.stats().write_failures == 1);
  store.unwritable.clear();
  CHECK(w.frame(store).empty());  // written now, and not sent back
  CHECK(store.get(kKey0) == 1);
}

TEST_CASE("flag watcher: the game's own change wins over a write still to retry") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.unwritable.insert(kKey0);
  w.receive(state({entry(kKey0, 1)}));
  w.frame(store);
  store.unwritable.clear();
  store.values[kKey0] = entry(kKey0, 7, proto::FlagKind::int32);
  // The game changed it by itself: the retry is dropped and the change sent.
  CHECK(only<proto::FlagSet>(w.frame(store)) ==
        std::vector{entry(kKey0, 7, proto::FlagKind::int32)});
  CHECK(store.get(kKey0) == 7);
  CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher: every entry that comes is counted, written or not (player reports 106-108)") {
  FakeStore store = game();
  FlagWatcher player(shared(), FlagRole::player);
  player.frame(store);
  player.receive(state({entry(kChest, 1), entry(kDoor, 0)}));  // the door is 0 already: nothing written
  player.receive(proto::FlagSnapshot{0, 1, {entry(kKey0, 1)}});
  player.frame(store);
  CHECK(player.stats().entries_in == 3);
  CHECK(player.stats().applied >= 1);
  FlagWatcher host(shared(), FlagRole::host);
  host.frame(store);
  host.receive(proto::FlagSet{2, {entry(kKey1, 1)}});
  host.frame(store);
  CHECK(host.stats().entries_in == 1);
}

TEST_CASE("flag watcher: a player ignores FLAG_SET, a host snapshots") {
  FlagWatcher player(shared(), FlagRole::player);
  CHECK_FALSE(player.receive(proto::FlagSet{2, {entry(kChest, 1)}}));
  CHECK_FALSE(player.receive(proto::Message{proto::Chat{1, "hi"}}));
  const std::vector<std::uint8_t> junk{1, 2, 3};
  CHECK_FALSE(player.receive(junk));
  FlagWatcher host(shared(), FlagRole::host);
  CHECK_FALSE(host.receive(proto::FlagSnapshot{0, 1, {}}));
  CHECK(host.stats().ignored_messages == 1);
}

TEST_CASE("flag watcher, host: own changes go out as FLAG_STATE") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  CHECK(only<proto::FlagState>(w.frame(store)) == std::vector{entry(kDoor, 1)});
  CHECK(w.pending() == 0);
}

TEST_CASE("flag watcher, host: a FLAG_SET is applied and answered with what came out") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.unwritable.insert(kKey1);
  CHECK(w.receive(proto::FlagSet{2, {entry(kChest, 1), entry(kKey1, 1), entry(kHearts, 1)}}));
  store.set(kDoor, 1);  // the host's own change, same frame
  const auto flags = only<proto::FlagState>(w.frame(store));
  // Chest written; key refused, so the answer is the game's 0; hearts not
  // shared; the door is the host's own change.
  CHECK(flags == std::vector{entry(kChest, 1), entry(kDoor, 1), entry(kKey1, 0)});
  CHECK(store.get(kChest) == 1);
  CHECK(store.get(kHearts) == 0);
  CHECK(w.stats().answers_sent == 2);
  CHECK(w.frame(store).empty());  // the write is not seen as a change
}

TEST_CASE("flag watcher, host: a FLAG_SET refused for queue room is answered as asked and written later (issue 175)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.no_room.insert(kChest);
  CHECK(w.receive(proto::FlagSet{2, {entry(kChest, 1)}}));
  // Not the game's old 0: that would turn the player's change back.
  CHECK(only<proto::FlagState>(w.frame(store)) == std::vector{entry(kChest, 1)});
  CHECK(store.get(kChest) == 0);
  CHECK(w.frame(store).empty());  // still no room: kept, nothing sent
  CHECK(store.get(kChest) == 0);
  store.no_room.clear();
  CHECK(w.frame(store).empty());  // written now, and not seen as a change of the host's
  CHECK(store.get(kChest) == 1);
  CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher, host: a FLAG_STATE is written into the host's game and not sent back") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  CHECK(w.receive(state({entry(kChest, 1), entry(kHearts, 1)})));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kChest) == 1);
  CHECK(store.get(kHearts) == 0);  // not shared
  CHECK(w.stats().not_shared == 1);
  CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher, host: the whole table as FLAG_SNAPSHOT when asked") {
  FakeStore store = game();
  store.set(kDoor, 1);
  store.unreadable.insert(kKey0);
  FlagWatcher w(shared(), FlagRole::host);
  w.request_snapshot();
  const auto messages = decode(w.frame(store));
  REQUIRE(messages.size() == 1);
  const auto& part = std::get<proto::FlagSnapshot>(messages[0]);
  CHECK(part.part == 0);
  CHECK(part.part_count == 1);
  CHECK(part.flags == std::vector{entry(kChest, 0), entry(kDoor, 1), entry(kKey1, 0)});
  CHECK(w.frame(store).empty());  // once only

  // A big table comes in several parts.
  std::vector<FlagKey> keys;
  FakeStore big;
  for (std::uint32_t i = 0; i < 9000; ++i) {
    keys.push_back({i, 0});
    big.set({i, 0}, i & 1);
  }
  FlagWatcher h(SharedFlags(keys), FlagRole::host);
  h.request_snapshot();
  const auto parts = decode(h.frame(big));
  REQUIRE(parts.size() == 3);
  CHECK(std::get<proto::FlagSnapshot>(parts[2]).part == 2);
  CHECK(std::get<proto::FlagSnapshot>(parts[2]).part_count == 3);
  CHECK(std::get<proto::FlagSnapshot>(parts[2]).flags.size() == 9000 - 2 * proto::kMaxFlagEntries);
}

TEST_CASE("flag watcher: a snapshot fills a player's game, which a new host then sends") {
  // Host and player wired by hand, with the server's relay in between.
  FakeStore host_game = game();
  FakeStore player_game = game();
  host_game.set(kChest, 1);
  FlagWatcher host(shared(), FlagRole::host);
  FlagWatcher player(shared(), FlagRole::player);
  host.request_snapshot();
  player.frame(player_game);
  for (const auto& o : host.frame(host_game)) player.receive(o.bytes);
  player.frame(player_game);
  CHECK(player_game.get(kChest) == 1);

  // The player opens the door; the host answers; the player keeps it.
  player_game.set(kDoor, 1);
  for (const auto& o : player.frame(player_game)) {
    proto::Message m;
    REQUIRE(proto::decode(o.bytes, m) == proto::Error::none);
    REQUIRE(proto::set_sender(m, 2));
    host.receive(m);
  }
  for (const auto& o : host.frame(host_game)) {
    proto::Message m;
    REQUIRE(proto::decode(o.bytes, m) == proto::Error::none);
    REQUIRE(proto::set_sender(m, 1));
    player.receive(m);
  }
  CHECK(host_game.get(kDoor) == 1);
  CHECK(player.frame(player_game).empty());
  CHECK(player_game.get(kDoor) == 1);
  CHECK(player.pending() == 0);

  // The host leaves; the player takes over and sends its table.
  player.set_role(FlagRole::host);
  player.request_snapshot();
  const auto messages = decode(player.frame(player_game));
  REQUIRE(messages.size() == 1);
  CHECK(std::get<proto::FlagSnapshot>(messages[0]).flags.size() == 4);
}

TEST_CASE("flag watcher: after a reconnect, unanswered changes are sent again") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.set(kChest, 1);
  w.frame(store);
  w.receive(proto::FlagSnapshot{0, 2, {}});
  w.frame(store);
  REQUIRE(w.holding());
  w.reset();
  CHECK_FALSE(w.holding());
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
  CHECK(w.frame(store).empty());
}

// ------------------------------------------------------- one-time pickups

TEST_CASE("flag watcher: a value our game's table has no flag for is parked, not tried each frame (row 1180)") {
  // Report 1180: a placed heart's key shared as a pickup, which this game's 64-bit key list did not hold: the write
  // was refused and tried again every frame ('keeps failing: 60 tries', 161 of 161 write failures).
  const FlagKey heart = FlagKey::key64_flag(0xa3cec9ac7c7e6ca0ull);
  FakeStore store = game();
  store.not_in_table.insert(heart);  // not in values either: the game refuses the write
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.share_pickup(heart));
  w.frame(store);
  w.receive(state({entry(heart, 1)}));  // another player took it
  for (int i = 0; i < 300; ++i) w.frame(store);
  CHECK(store.tries == 1);  // asked once, not 300 times
  CHECK(w.stats().write_failures == 0);
  CHECK(w.stats().top_write_failure_count == 0);
  CHECK(w.take_keeps_failing().empty());
  CHECK(w.stats().unknown_refused == 1);
  CHECK(w.unknown_parked() == 1);
  CHECK(w.take_unknown_keys() == std::vector{heart});  // said once
  CHECK(w.take_unknown_keys().empty());
  CHECK(w.frame(store).empty());  // nothing sent for it

  // A load window's end tries it once more; still unknown: parked again, not said again.
  const auto load = [&] {
    w.set_loading(true);
    w.frame(store);
    w.set_loading(false);
    for (int i = 0; i <= FlagWatcher::kSettleFrames + 5; ++i) w.frame(store);
  };
  load();
  CHECK(store.tries == 2);
  CHECK(w.stats().unknown_refused == 2);
  CHECK(w.unknown_parked() == 1);
  CHECK(w.take_unknown_keys().empty());
  CHECK(w.stats().write_failures == 0);

  // A table that has it after a load (another list served): the group's value lands.
  store.not_in_table.erase(heart);
  store.set(heart, 0);
  load();
  CHECK(store.get(heart) == 1);
  CHECK(w.unknown_parked() == 0);
  CHECK(w.stats().write_failures == 0);
}

TEST_CASE("flag watcher: a 64-bit key refused while the game's key list is not in waits, not a failure (row 1180)") {
  const FlagKey heart = FlagKey::key64_flag(0xa3cec9ac7c7e6ca0ull);
  FakeStore store = game();
  store.set(heart, 0);
  store.unwritable.insert(heart);  // refused while the list is out
  store.table_out = true;
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.share_pickup(heart));
  w.frame(store);
  w.receive(state({entry(heart, 1)}));
  for (int i = 0; i < 5; ++i) w.frame(store);
  CHECK(store.tries >= 5);  // tried each frame: the list comes back by itself
  CHECK(w.stats().write_failures == 0);
  CHECK(w.stats().held_retries >= 5);
  CHECK(w.stats().unknown_refused == 0);
  store.table_out = false;
  store.unwritable.clear();
  w.frame(store);
  CHECK(store.get(heart) == 1);
}

TEST_CASE("flag watcher: a pickup key shared at run time goes out once taken, never back to 0") {
  const FlagKey skull = FlagKey::key64_flag(0x8796851d6bbe37cull);
  FakeStore store = game();
  store.set(skull, 0);
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.share_pickup(skull));
  CHECK_FALSE(w.share_pickup(skull));
  CHECK_FALSE(w.share_pickup(kChest));  // a named flag is no pickup
  CHECK(w.shared().contains(skull));
  CHECK(w.pickups() == 1);
  CHECK(w.frame(store).empty());  // the first read is the baseline

  store.set(skull, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(skull, 1)});
  w.receive(state({entry(skull, 1)}));  // the host's answer
  CHECK(w.frame(store).empty());

  // The game resets the key when the scene is left: ours only.
  store.set(skull, 0);
  CHECK(w.frame(store).empty());
  CHECK(w.stats().pickup_resets == 1);
  // And a 0 that comes in is not written over a taken one.
  store.set(skull, 1);
  w.frame(store);
  w.receive(state({entry(skull, 0)}));
  w.frame(store);
  CHECK(store.get(skull) == 1);
}

TEST_CASE("flag watcher: another game's taken pickup is learned and written when learning is on") {
  const FlagKey skull = FlagKey::key64_flag(0x55u);
  const FlagKey pot = FlagKey::key64_flag(0x66u);
  FakeStore store = game();
  store.set(skull, 0);
  store.set(pot, 0);

  FlagWatcher off(shared(), FlagRole::player);
  off.frame(store);
  off.receive(state({entry(skull, 1)}));
  off.frame(store);
  CHECK(store.get(skull) == 0);  // off: not shared, left alone
  CHECK(off.stats().not_shared == 1);

  FlagWatcher w(shared(), FlagRole::player);
  w.set_learn_pickups(true);
  w.frame(store);
  w.receive(state({entry(skull, 1), entry(pot, 0)}));
  CHECK(w.frame(store).empty());
  CHECK(store.get(skull) == 1);
  CHECK(store.get(pot) == 0);  // a 0 teaches nothing
  CHECK(w.stats().pickups_learned == 1);
  CHECK(w.pickups() == 1);
  // It is a pickup now: our game resetting it is not sent.
  store.set(skull, 0);
  CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher, host: a player's taken pickup is learned, written and told to everyone") {
  const FlagKey skull = FlagKey::key64_flag(0x55u);
  FakeStore store = game();
  store.set(skull, 0);
  FlagWatcher h(shared(), FlagRole::host);
  h.set_learn_pickups(true);
  h.frame(store);
  proto::FlagSet set;
  set.player_number = 2;
  set.flags = {entry(skull, 1)};
  h.receive(set);
  CHECK(only<proto::FlagState>(h.frame(store)) == std::vector{entry(skull, 1)});
  CHECK(store.get(skull) == 1);
  // In the host's snapshot from then on, for a player who joins later.
  h.request_snapshot();
  const auto parts = decode(h.frame(store));
  REQUIRE(parts.size() == 1);
  const auto& flags = std::get<proto::FlagSnapshot>(parts[0]).flags;
  CHECK(std::find(flags.begin(), flags.end(), entry(skull, 1)) != flags.end());
  // A player's FLAG_SET of a pickup's 0 is not taken.
  set.flags = {entry(skull, 0)};
  h.receive(set);
  CHECK(h.frame(store).empty());
  CHECK(store.get(skull) == 1);
}

TEST_CASE("flag watcher: at most kMaxLearned pickups are learned from messages") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_learn_pickups(true);
  w.frame(store);
  std::vector<proto::FlagEntry> flags;
  for (std::uint64_t i = 0; i < FlagWatcher::kMaxLearned + 5; ++i) {
    flags.push_back(entry(FlagKey::key64_flag(0x10000 + i), 1));
  }
  for (std::size_t at = 0; at < flags.size(); at += proto::kMaxFlagEntries) {
    const auto end = std::min(flags.size(), at + proto::kMaxFlagEntries);
    w.receive(state(std::vector<proto::FlagEntry>(flags.begin() + static_cast<std::ptrdiff_t>(at),
                                                  flags.begin() + static_cast<std::ptrdiff_t>(end))));
  }
  w.frame(store);
  CHECK(w.stats().pickups_learned == FlagWatcher::kMaxLearned);
  CHECK(w.pickups() == FlagWatcher::kMaxLearned);
}
TEST_CASE("flag watcher: a guest's save load takes the group's values and sends nothing (issue 129, saves)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_loading(true);  // the title screen: no Link yet
  w.frame(store);
  // The group's table comes in before the save loads (a snapshot: the host's save; world-fails-0115: with no
  // group value known, a guest's save keeps its own).
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 1), entry(kKey0, 1), entry(kChest, 0), entry(kKey1, 0)}}));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);

  w.set_scene(false);  // the title screen and file select: no scene loaded
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  // The save loads: an older one, so two of them go back to 0 (with the
  // title screen before, the sign of a save load), and its own progress (the chest) comes in with it. Nothing
  // goes out: a guest's load never changes the group (docs/flags.md, "Saves").
  store.set(kDoor, 0);
  store.set(kKey0, 0);
  store.set(kChest, 1);
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);  // put back at once
  CHECK(store.get(kKey0) == 1);
  CHECK(w.stats().load_reverts == 2);

  // Link is there, but the load still runs a moment: the same again.
  w.set_scene(true);
  w.set_loading(false);
  CHECK(w.settling());
  store.set(kDoor, 0);
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);

  // The window ends: the save's own chest goes back to the group's 0.
  for (int i = 0; i < FlagWatcher::kSettleFrames; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.settling());
  CHECK(store.get(kChest) == 0);
  // After it the game's own changes go out as before.
  store.set(kDoor, 0);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kDoor, 0)});
}

namespace {

// A guest at Hookshot's title: joined, the group's table in, the title menu up.
void at_title_with_group(FlagWatcher& w, FlagStore& store, std::vector<proto::FlagEntry> group) {
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  w.frame(store);
  CHECK(w.receive(proto::FlagSnapshot{0, 1, std::move(group)}));
  CHECK(w.frame(store).empty());
}

// The save is in and Link comes: the load window runs to its end. Everything sent is returned.
std::vector<Outgoing> link_back(FlagWatcher& w, FlagStore& store) {
  w.set_title(false);
  w.set_scene(true);
  w.set_loading(false);
  std::vector<Outgoing> sent;
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) {
    for (auto& o : w.frame(store)) sent.push_back(std::move(o));
  }
  CHECK_FALSE(w.settling());
  return sent;
}

}  // namespace

TEST_CASE("flag watcher: a guest's own richer save loaded through the title sends nothing (#96)") {
  // Player report #96, the second way in: a guest joins on the title, then
  // loads its own file, which is only ahead of the host's new one (no flag
  // goes back, so the flags-back sign never came). Its items went to the host.
  constexpr FlagKey kHookshot{0x8573d2cdu, 0};  // max
  FakeStore game_store;
  for (FlagKey k : {kChest, kDoor, kKey0, kKey1}) game_store.set(k, 0);
  game_store.values[kHookshot] = entry(kHookshot, 0, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kChest, kDoor, kKey0, kKey1, kHookshot}), FlagRole::player);
  at_title_with_group(w, store, {entry(kDoor, 0), entry(kKey0, 0), entry(kHookshot, 0, proto::FlagKind::int32)});
  for (int i = 0; i < 5; ++i) CHECK(w.frame(store).empty());
  // The richer save loads: only progress forward.
  game_store.set(kDoor, 1);
  game_store.set(kKey0, 1);
  game_store.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  CHECK(w.frame(store).empty());
  CHECK(link_back(w, store).empty());
  CHECK(game_store.get(kDoor) == 0);  // the group's (the host's file)
  CHECK(game_store.get(kKey0) == 0);
  CHECK(game_store.get(kHookshot) == 0);
  CHECK(w.stats().title_loads == 1);
  const auto seen = w.take_save_load();  // reported with 0 flags back, so the hook resets its per-save state
  REQUIRE(seen);
  CHECK(seen->flags == 0);
  // Its own play after that goes out as always.
  game_store.set(kKey1, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kKey1, 1)});
}

TEST_CASE("flag watcher: a guest loading the host's save copy through the title sees no change, sends nothing (#96)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  at_title_with_group(w, store, {entry(kDoor, 1), entry(kKey0, 1), entry(kChest, 0), entry(kKey1, 0)});
  // The co-op folder's copy of the host's save: the group's values. The title's memory may have had others.
  store.set(kDoor, 1);
  store.set(kKey0, 1);
  CHECK(w.frame(store).empty());
  CHECK(link_back(w, store).empty());
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kKey0) == 1);
  CHECK(store.get(kChest) == 0);
  CHECK(w.stats().load_reverts == 0);
  store.set(kChest, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
}

TEST_CASE("flag watcher: the host's load through the title is a save load, also forward only (#96, forest-temple-a)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) w.frame(store);
  store.set(kDoor, 1);  // the host's save: forward only
  w.frame(store);
  const auto sent = link_back(w, store);
  bool door = false;
  for (const auto& m : decode(sent)) {
    if (const auto* r = std::get_if<proto::FlagReset>(&m)) {
      door = door || std::find(r->flags.begin(), r->flags.end(), entry(kDoor, 1)) != r->flags.end();
    }
  }
  CHECK(door);  // the group follows the host's save
  CHECK(w.stats().host_resets == 1);
  CHECK(w.stats().title_loads == 1);
  CHECK(w.take_save_load().has_value());
  CHECK(store.get(kDoor) == 1);
}

// world-fails-0115, the 'New Event' spam: a host on the title screen sent its table, the game's defaults (quests at
// 'Ready', no compass). A guest whose own save loaded first had them written back over its save, and the host's
// load raised them again, each quest step a 'New Event' notice.
TEST_CASE("flag watcher, host: a table asked for on the title waits for the save, then goes whole as FLAG_RESET") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  w.request_snapshot();  // the session starts on the title
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) CHECK(w.frame(store).empty());
  CHECK(w.stats().table_waits == 1);
  // The host's save: the chest and a key; the door stays 0, as on the title, and still goes out.
  store.set(kChest, 1);
  store.set(kKey0, 1);
  CHECK(w.frame(store).empty());
  const auto sent = decode(link_back(w, store));
  REQUIRE(sent.size() == 1);
  const auto* reset = std::get_if<proto::FlagReset>(&sent[0]);
  REQUIRE(reset);
  std::vector<proto::FlagEntry> flags = reset->flags;
  std::sort(flags.begin(), flags.end(), [](const auto& a, const auto& b) { return key_of(a) < key_of(b); });
  CHECK(flags == std::vector{entry(kChest, 1), entry(kDoor, 0), entry(kKey0, 1), entry(kKey1, 0)});
  CHECK(w.stats().table_resets == 1);
  CHECK(w.stats().host_resets == 1);
  CHECK(w.take_reset());
  // Asked once, sent once: no FLAG_SNAPSHOT after it; play goes on as FLAG_STATE.
  CHECK(w.frame(store).empty());
  store.set(kKey1, 1);
  CHECK(only<proto::FlagState>(w.frame(store)) == std::vector{entry(kKey1, 1)});
}

TEST_CASE("flag watcher, host: a table asked for in a door's load window goes as FLAG_SNAPSHOT when it ends") {
  FakeStore store = game();
  store.set(kChest, 1);
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);  // in play
  w.set_loading(true);  // a door: a scene stays loaded, nothing goes back
  w.request_snapshot();
  CHECK(w.frame(store).empty());
  w.set_loading(false);
  std::vector<Outgoing> sent;
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) {
    for (auto& o : w.frame(store)) sent.push_back(std::move(o));
  }
  const auto messages = decode(sent);
  REQUIRE(messages.size() == 1);
  const auto* part = std::get_if<proto::FlagSnapshot>(&messages[0]);
  REQUIRE(part);
  CHECK(part->flags.size() == 4);
  CHECK(w.stats().table_waits == 1);
  CHECK(w.stats().table_resets == 0);
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher, host: a table asked for in play goes at once (reconnect, host change)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  w.request_snapshot();
  const auto messages = decode(w.frame(store));
  REQUIRE(messages.size() == 1);
  CHECK(std::holds_alternative<proto::FlagSnapshot>(messages[0]));
  CHECK(w.stats().table_waits == 0);
}

TEST_CASE("flag watcher: a guest's save loaded before the host's table keeps its own values, sends nothing") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  // The host is on the title too: the server's table is empty.
  at_title_with_group(w, store, {});
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) CHECK(w.frame(store).empty());
  // The guest's own save: further on than the title's defaults.
  store.set(kChest, 1);
  store.set(kDoor, 1);
  CHECK(w.frame(store).empty());
  CHECK(link_back(w, store).empty());
  CHECK(store.get(kChest) == 1);  // not lowered to the title's 0
  CHECK(store.get(kDoor) == 1);
  CHECK(w.stats().load_reverts == 0);
  CHECK(w.stats().own_save_kept == 1);
  // The host's save load: its whole table as FLAG_RESET, written exactly. The same value: no change (no notice);
  // a lower one: the host's save is the truth.
  CHECK(w.receive(proto::FlagReset{1, {entry(kChest, 1), entry(kDoor, 0), entry(kKey0, 1), entry(kKey1, 0)}}));
  CHECK(only_ack(w.frame(store)));
  CHECK(store.get(kChest) == 1);
  CHECK(store.get(kDoor) == 0);
  CHECK(store.get(kKey0) == 1);
  const auto received = w.take_received();
  CHECK(std::none_of(received.begin(), received.end(), [](const auto& r) { return key_of(r.after) == kChest; }));
  // Its own play goes out as always.
  store.set(kKey1, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kKey1, 1)});
}

TEST_CASE("flag watcher: a guest that played puts the group's values back at its next save load (#96 kept)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);  // connected in play: the group's values and ours are the same
  CHECK(w.frame(store).empty());
  // To the title and another save, ahead of the group: still put back, as before.
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) w.frame(store);
  store.set(kChest, 1);
  CHECK(w.frame(store).empty());
  CHECK(link_back(w, store).empty());
  CHECK(store.get(kChest) == 0);
  CHECK(w.stats().own_save_kept == 0);
}

TEST_CASE("flag watcher: host and guest both start on the title, the guest's save first: nothing lowered") {
  // The run of world-fails-0115 end to end: no table from the title, the guest keeps its save, the host's table
  // after its load changes only what differs.
  constexpr FlagKey kQuest{0x5000u, 0};  // a quest's step (an Enum): 0 'Ready' on the title, 5 'Complete'
  const auto quest = [=](std::uint32_t v) { return entry(kQuest, v, proto::FlagKind::uint32); };
  const SharedFlags list({kChest, kQuest});
  FakeStore host_game;
  host_game.set(kChest, 0);
  host_game.values[kQuest] = quest(0);
  FakeStore guest_game = host_game;
  FlagWatcher host(list, FlagRole::host);
  FlagWatcher guest(list, FlagRole::player);
  host.set_loading(true);
  host.set_scene(false);
  host.set_title(true);
  host.request_snapshot();
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) CHECK(host.frame(host_game).empty());
  at_title_with_group(guest, guest_game, {});  // the server's table: empty
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) guest.frame(guest_game);
  guest_game.set(kChest, 1);
  guest_game.values[kQuest] = quest(5);
  guest.frame(guest_game);
  CHECK(link_back(guest, guest_game).empty());
  CHECK(guest_game.values[kQuest] == quest(5));
  // The host loads the same progress.
  host_game.set(kChest, 1);
  host_game.values[kQuest] = quest(5);
  host.frame(host_game);
  for (const auto& m : decode(link_back(host, host_game))) CHECK(guest.receive(m));
  guest.frame(guest_game);
  CHECK(guest_game.values[kQuest] == quest(5));
  CHECK(guest_game.get(kChest) == 1);
  const auto received = guest.take_received();
  CHECK(std::none_of(received.begin(), received.end(), [](const auto& r) { return r.before != r.after; }));
}

TEST_CASE("flag watcher: with no title (the emulator) a guest's forward-only load is still sent (#96)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_loading(true);
  w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  const auto sent = link_back(w, store);
  bool door = false;
  for (const auto& m : decode(sent)) {
    if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
      door = door || std::find(set->flags.begin(), set->flags.end(), entry(kDoor, 1)) != set->flags.end();
    }
  }
  CHECK(door);
  CHECK(w.stats().title_loads == 0);
}

TEST_CASE("flag watcher: the title while not connected: what the game changed meanwhile goes back (#96)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);  // in the game, connected: the baseline (the group's values)
  // The connection goes; the player goes to the title and loads another save.
  w.set_title(true);
  w.set_title(false);
  store.set(kDoor, 1);
  store.set(kKey0, 1);
  w.reset();  // connected again, Link in the game
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);
  CHECK(store.get(kKey0) == 0);
  CHECK(w.stats().offline_loads == 1);
  for (int i = 0; i < 5; ++i) CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher: a short drop with no title keeps the game's own change and sends it") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.set(kChest, 1);  // taken while the connection was away
  w.reset();
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
  CHECK(w.stats().offline_loads == 0);
}

// ---- fix-rejoin-undoes-drop-progress-0153: what a game gained in a drop survives the rejoin's join snapshot ----

namespace {
// A guest in room 7 with an item, a bag (max rule) and two story Bools, its connection gone after the first frames.
struct DropGame {
  static constexpr FlagKey kBag{0x8573d2cdu, 0};  // PouchData.Item_Hookshot.StockNum, max
  FakeStore fake = game();
  std::optional<ItemFlagStore> store;
  FlagWatcher w;

  explicit DropGame(FlagRole role = FlagRole::player) : w(SharedFlags({kChest, kDoor, kKey0, kKey1, kBag}), role) {
    fake.set(kKey1, 1);
    bag(0);
    store.emplace(fake);
    w.receive(proto::FlagLoad{7, 3});
    if (role == FlagRole::player) w.receive(table());
    for (int i = 0; i < 3; ++i) w.frame(*store);
  }
  void bag(int n) { fake.values[kBag] = entry(kBag, static_cast<std::uint32_t>(n), proto::FlagKind::int32); }
  std::uint32_t bag() const { return fake.get(kBag); }
  // The group's table as it was before the drop.
  static proto::FlagSnapshot table(std::uint32_t door = 0, std::uint32_t bags = 0) {
    return {0, 1, {entry(kChest, 0), entry(kDoor, door), entry(kKey0, 0), entry(kKey1, 1),
                   entry(kBag, bags, proto::FlagKind::int32)}};
  }
  void away(int frames, bool no_link = false) {
    for (int i = 0; i < frames; ++i) w.frame_away(*store, no_link);
  }
  void find() {
    fake.set(kDoor, 1);
    bag(1);
  }
  // The welcome, the join number and the whole snapshot reach the game in one frame, as from the server.
  std::vector<proto::Message> rejoin(proto::FlagSnapshot snapshot = table(), std::uint32_t room = 7) {
    w.reset();
    if (w.role() == FlagRole::host) w.set_role(FlagRole::player);
    w.receive(proto::FlagLoad{room, 3});
    w.receive(std::move(snapshot));
    return decode(w.frame(*store));
  }
  static std::vector<proto::FlagEntry> sent(const std::vector<proto::Message>& out) {
    std::vector<proto::FlagEntry> all;
    for (const auto& m : out) {
      if (const auto* s = std::get_if<proto::FlagSet>(&m)) all.insert(all.end(), s->flags.begin(), s->flags.end());
    }
    return all;
  }
  bool has_both() const { return fake.get(kDoor) == 1 && bag() == 1; }
  bool has_none() const { return fake.get(kDoor) == 0 && bag() == 0; }
};
}  // namespace

TEST_CASE("flag watcher: an item and a bag got in a drop are kept over the rejoin's snapshot and sent once") {
  DropGame g;
  g.away(5);
  g.find();
  g.away(5);
  const auto out = g.rejoin();
  CHECK(g.has_both());
  REQUIRE(out.size() == 3);  // the claim, both gains made before the join's number, its ack
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{7, 3});
  CHECK(DropGame::sent(out).size() == 2);
  CHECK(std::holds_alternative<proto::FlagSet>(out[1]));
  CHECK(g.w.pending() == 2);
  CHECK(g.w.stats().away_gains_kept == 2);
  CHECK(g.w.frame(*g.store).empty());
  // The host's answer settles them.
  g.w.receive(state({entry(kDoor, 1), entry(DropGame::kBag, 1, proto::FlagKind::int32)}));
  CHECK(g.w.frame(*g.store).empty());
  CHECK(g.w.pending() == 0);
  CHECK(g.has_both());
}

TEST_CASE("flag watcher: a gain in a drop survives a second drop, and one while the snapshot was held") {
  DropGame g;
  g.find();
  g.away(3);
  SUBCASE("before its answer came") {
    CHECK(DropGame::sent(g.rejoin()).size() == 2);
    g.away(3);
    CHECK(DropGame::sent(g.rejoin()).size() == 2);
  }
  SUBCASE("with the first rejoin's snapshot still in parts") {
    g.w.reset();
    g.w.receive(proto::FlagLoad{7, 3});
    g.w.receive(proto::FlagSnapshot{0, 2, {entry(kDoor, 0)}});
    g.w.frame(*g.store);
    REQUIRE(g.w.holding());
    g.fake.set(kKey0, 1);  // play goes on
    g.w.frame(*g.store);
    CHECK(DropGame::sent(g.rejoin()).size() == 3);
    CHECK(g.fake.get(kKey0) == 1);
  }
  CHECK(g.has_both());
}

TEST_CASE("flag watcher: only what the group lacks is kept, and a value going back in a drop is the group's") {
  DropGame g;
  g.find();
  g.fake.set(kKey1, 0);
  g.away(3);
  const auto out = g.rejoin(DropGame::table(1, 2));  // another player's door, and a bigger bag
  CHECK(DropGame::sent(out).empty());
  CHECK(g.bag() == 2);
  CHECK(g.fake.get(kDoor) == 1);
  CHECK(g.fake.get(kKey1) == 1);
  CHECK(g.w.pending() == 0);
}

TEST_CASE("flag watcher: another room, a room not known and a title in the drop take the snapshot exactly (#96)") {
  DropGame g;
  std::vector<proto::Message> out;
  SUBCASE("another room") {
    g.find();
    g.away(3);
    out = g.rejoin(DropGame::table(), 8);
  }
  SUBCASE("the title seen") {
    g.w.set_title(true);
    g.away(3, true);
    g.w.set_title(false);
    g.find();
    g.away(3);
    out = g.rejoin();
  }
  SUBCASE("a first join that never got its snapshot") {
    g.w.reset();
    g.w.receive(proto::FlagLoad{9, 0});
    g.w.receive(proto::FlagSnapshot{0, 2, {}});
    g.w.frame(*g.store);
    g.find();
    g.away(3);
    out = g.rejoin(DropGame::table(), 9);
  }
  CHECK(DropGame::sent(out).empty());
  CHECK(g.has_none());
}

TEST_CASE("flag watcher: a save the game loaded in the drop is no play, a door or a cutscene in it is") {
  DropGame g;
  g.fake.set(kKey0, 1);
  g.w.frame(*g.store);
  g.w.receive(state({entry(kKey0, 1)}));
  g.w.frame(*g.store);
  proto::FlagSnapshot group = DropGame::table();
  group.flags[2].value = 1;
  g.away(3);
  g.fake.set(kChest, 1);  // found in play, before the load
  g.away(20);
  g.away(3, true);
  SUBCASE("a save load: two flags gone back") {
    g.fake.set(kKey0, 0);
    g.fake.set(kKey1, 0);
    g.find();
    SUBCASE("over before the rejoin") { g.away(3); }
    SUBCASE("just over at the rejoin") {}
    CHECK(DropGame::sent(g.rejoin(group)) == std::vector{entry(kChest, 1)});
    CHECK(g.has_none());
    CHECK(g.fake.get(kKey0) == 1);
    CHECK(g.fake.get(kKey1) == 1);
  }
  SUBCASE("a door") {
    g.find();
    g.away(3);
    CHECK(DropGame::sent(g.rejoin(group)).size() == 3);
    CHECK(g.has_both());
  }
  SUBCASE("the game's own load node") {
    g.w.set_native_loads(true);
    g.w.note_save_load_start();
    g.w.note_save_loaded();
    g.find();
    g.away(3);
    CHECK(DropGame::sent(g.rejoin(group)) == std::vector{entry(kChest, 1)});
    CHECK(g.has_none());
  }
}

TEST_CASE("flag watcher: the host's save load after the rejoin's snapshot wins over what was kept") {
  DropGame g;
  g.find();
  g.away(3);
  g.w.reset();
  g.w.receive(proto::FlagLoad{7, 4});
  g.w.receive(DropGame::table());
  g.w.receive(proto::FlagReset{1, DropGame::table().flags, 4});
  const auto out = decode(g.w.frame(*g.store));
  CHECK(DropGame::sent(out).empty());
  CHECK(g.has_none());
  CHECK(g.w.pending() == 0);
}

TEST_CASE("flag watcher: a host back as a guest keeps what it stated on the dead link and what it got in the drop") {
  DropGame g(FlagRole::host);
  g.fake.set(kDoor, 1);
  g.w.frame(*g.store);  // stated once, the link silent already
  g.away(3);
  g.bag(1);
  g.away(3);
  const auto out = g.rejoin();
  CHECK(g.has_both());
  CHECK(DropGame::sent(out).size() == 2);
  // After the join's ack: it has no number of its own to claim.
  REQUIRE(out.size() == 2);
  CHECK(std::holds_alternative<proto::FlagLoad>(out[0]));
  CHECK(g.w.pending() == 2);
}

TEST_CASE("flag watcher: what a host stated long before its drop is the server's: a lower group value is written") {
  DropGame g(FlagRole::host);
  g.find();
  for (int i = 0; i < 41 * 60; ++i) g.w.frame(*g.store);
  g.away(3);
  CHECK(DropGame::sent(g.rejoin()).empty());
  CHECK(g.has_none());
}

// ---- fix-host-away-key-short-0152: what a host stated on a dead link ----

namespace {
const FlagKey kOpened = FlagKey::key64_flag(0x7700ull);  // a key's chest, a one-time pickup

struct ExHost {
  FakeStore store = game();
  FlagWatcher w{SharedFlags({kDoor, kKey0, kKey1}), FlagRole::host};
  ExHost() {
    store.set(kOpened, 0);
    CHECK(w.share_pickup(kOpened));
    w.receive(proto::FlagLoad{7, 0});
    frames(3);
    store.set(kDoor, 1);
    store.set(kOpened, 1);
    CHECK(only<proto::FlagState>(w.frame(store)).size() == 2);  // stated once, never delivered
  }
  void frames(int n) {
    for (int i = 0; i < n; ++i) w.frame(store);
  }
  // Back as the next host's guest: the welcome, the room and the snapshot in one frame.
  std::vector<proto::Message> rejoin(std::uint32_t room = 7, std::vector<proto::FlagEntry> flags = {entry(kDoor, 0),
                                                                                                    entry(kKey0, 0)}) {
    w.reset();
    w.set_role(FlagRole::player);
    w.receive(proto::FlagLoad{room, 2});
    w.receive(proto::FlagSnapshot{0, 1, std::move(flags)});
    return decode(w.frame(store));
  }
};
}  // namespace

TEST_CASE("flag watcher: an old host back as a guest sends what it stated on the dead link (door and chest)") {
  ExHost h;
  const auto out = h.rejoin();
  REQUIRE(out.size() == 2);
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{7, 2});  // after the join's ack
  CHECK(std::get<proto::FlagSet>(out[1]).flags == std::vector{entry(kDoor, 1), entry(kOpened, 1)});
  CHECK(h.store.get(kDoor) == 1);
  CHECK(h.w.pending() == 2);
  CHECK(h.w.stats().unsure_resent == 2);
  h.w.receive(state({entry(kDoor, 1), entry(kOpened, 1)}));
  for (int i = 0; i < 5; ++i) CHECK(h.w.frame(h.store).empty());
  CHECK(h.w.pending() == 0);
}

TEST_CASE("flag watcher: an old host's delivered, old, or replaced changes are not sent again") {
  ExHost h;
  std::vector<proto::Message> out;
  std::uint32_t door = 0;
  SUBCASE("the group has them") {
    out = h.rejoin(7, {entry(kDoor, 1), entry(kOpened, 1)});
    door = 1;
  }
  SUBCASE("another room") { out = h.rejoin(8); }
  SUBCASE("stated long before the drop") {
    h.frames(41 * 60);
    out = h.rejoin();
  }
  SUBCASE("a title in the drop") {
    h.w.set_title(true);
    h.w.set_title(false);
    out = h.rejoin();
  }
  for (const auto& m : out) CHECK_FALSE(std::holds_alternative<proto::FlagSet>(m));
  CHECK(h.store.get(kDoor) == door);
  CHECK(h.w.stats().unsure_resent == 0);
}

TEST_CASE("flag watcher: the next host's save load wins over what an old host stated on a dead link") {
  ExHost h;
  h.w.reset();
  h.w.set_role(FlagRole::player);
  h.w.receive(proto::FlagLoad{7, 2});
  h.w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 0)}});
  h.w.receive(proto::FlagReset{2, {entry(kDoor, 0), entry(kOpened, 0)}, 2});
  for (const auto& m : decode(h.w.frame(h.store))) CHECK_FALSE(std::holds_alternative<proto::FlagSet>(m));
  CHECK(h.store.get(kDoor) == 0);
  CHECK(h.store.get(kOpened) == 0);
}

TEST_CASE("flag watcher: a host that hosts again states what the server's answer to its table lacks") {
  ExHost h;
  h.w.reset();
  h.w.receive(proto::FlagLoad{7, 0});
  h.w.request_snapshot();
  h.frames(2);
  h.w.receive(state({entry(kDoor, 0), entry(kOpened, 0)}));  // Session::on_flag_snapshot: the server's value on a clash
  CHECK(only<proto::FlagState>(h.w.frame(h.store)) == std::vector{entry(kDoor, 1), entry(kOpened, 1)});
  CHECK(h.store.get(kDoor) == 1);
  CHECK(h.w.frame(h.store).empty());
}

// ---- fix-unsure-run-arm-0153: a host home from a run lost no link ----

TEST_CASE("flag watcher: a host home from a run takes the group's older value: no link was lost") {
  ExHost h;
  h.w.set_run(true);
  h.frames(5);
  h.w.set_run(false);
  h.frames(3);  // the baseline, the record
  h.w.receive(state({entry(kDoor, 0)}));
  for (const auto& m : decode(h.w.frame(h.store))) CHECK_FALSE(std::holds_alternative<proto::FlagState>(m));
  CHECK(h.store.get(kDoor) == 0);
  CHECK(h.w.stats().unsure_resent == 0);
}

TEST_CASE("flag watcher: a link lost in a run: what the old host stated before it is sent once home") {
  ExHost h;
  h.w.set_run(true);
  h.frames(5);
  h.w.reset();
  SUBCASE("a guest now") {
    h.w.set_role(FlagRole::player);
    h.w.receive(proto::FlagLoad{7, 2});
    h.w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 0), entry(kKey0, 0)}});
    h.frames(41 * 60);  // a long run: the age counts to the drop, not to the way home
    h.w.set_run(false);
    h.frames(1);
    std::vector<proto::FlagEntry> sent;
    for (const auto& m : decode(h.w.frame(h.store))) {
      if (const auto* s = std::get_if<proto::FlagSet>(&m)) sent.insert(sent.end(), s->flags.begin(), s->flags.end());
    }
    CHECK(std::ranges::find(sent, entry(kDoor, 1)) != sent.end());
  }
  SUBCASE("host again") {
    h.w.receive(proto::FlagLoad{7, 0});
    h.w.request_snapshot();
    h.w.receive(state({entry(kDoor, 0)}));
    h.frames(41 * 60);
    h.w.set_run(false);
    h.frames(3);
  }
  CHECK(h.store.get(kDoor) == 1);
  CHECK(h.w.stats().unsure_resent >= 1);
}

TEST_CASE("flag watcher: one flag back with no Link is no save load: the old rules hold for a guest") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  w.frame(store);
  // A cutscene or time travel with no Link: one flag back, one forward.
  w.set_loading(true);
  store.set(kDoor, 0);
  store.set(kChest, 1);
  CHECK(w.frame(store).empty());  // nothing goes out while there is no Link
  CHECK(store.get(kDoor) == 1);   // backwards(): the group's value back at once
  w.set_loading(false);
  // Link is back: the forward change is the game's own, sent as always.
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK(store.get(kChest) == 1);  // not put back: no save load
}

TEST_CASE("flag watcher: a load puts the group's Int back, a flag the game will not take is let be") {
  FakeStore store = game();
  store.values[kKey1] = entry(kKey1, 2, proto::FlagKind::int32);  // a water level
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kKey1, 3, proto::FlagKind::int32), entry(kChest, 1)})));
  w.frame(store);
  REQUIRE(store.get(kKey1) == 3);

  w.set_loading(true);
  store.values[kKey1] = entry(kKey1, 2, proto::FlagKind::int32);
  CHECK(w.frame(store).empty());
  CHECK(store.get(kKey1) == 3);

  // A per-player flag the game refuses to be written: nothing is sent during
  // the load; once it is over, its value is the game's own, sent as any change.
  store.unwritable.insert(kChest);
  store.set(kChest, 0);
  CHECK(w.frame(store).empty());
  w.set_loading(false);
  std::vector<proto::FlagEntry> sent;
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* set = std::get_if<proto::FlagSet>(&m)) sent.insert(sent.end(), set->flags.begin(), set->flags.end());
    }
  }
  CHECK(sent == std::vector{entry(kChest, 0)});
}

TEST_CASE("flag watcher, host: the host's save load resets the group to its save") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  store.set(kKey0, 1);
  w.frame(store);
  w.reset();  // row 360: a new connection, so this is the host's first save load of it (mid-session: kept)
  // The host goes to the title screen and loads an older save: the door is
  // shut and the key unused in it.
  w.set_loading(true);
  w.set_scene(false);  // the title screen and file select: no scene loaded
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  store.set(kDoor, 0);
  store.set(kKey0, 0);
  CHECK(w.frame(store).empty());  // nothing during the load
  CHECK(store.get(kDoor) == 0);   // the host's save is the truth: not put back
  w.set_scene(true);
  w.set_loading(false);
  std::vector<proto::FlagEntry> reset;
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      CHECK_FALSE(std::holds_alternative<proto::FlagState>(m));
      if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
    }
  }
  CHECK(reset == std::vector{entry(kDoor, 0), entry(kKey0, 0)});
  CHECK(w.stats().host_resets == 1);
  CHECK(w.take_reset());        // the game's hook clears its session-wide state once
  CHECK_FALSE(w.take_reset());
}

TEST_CASE("flag watcher, host: a cutscene, warp, time travel or death with no Link is no reset") {
  struct Case {
    const char* what;
    std::vector<std::pair<FlagKey, std::uint32_t>> during;  // what the game writes with no Link
  };
  const std::vector<Case> cases{
      {"a cutscene sets story flags", {{kChest, 1}, {kKey0, 1}}},
      {"a warp", {}},
      {"time travel: one flag back, others forward", {{kDoor, 0}, {kChest, 1}}},
      {"a death and respawn", {}},
  };
  for (const auto& c : cases) {
    CAPTURE(c.what);
    FakeStore store = game();
    FlagWatcher w(shared(), FlagRole::host);
    w.frame(store);
    store.set(kDoor, 1);
    w.frame(store);
    w.set_loading(true);
    for (const auto& [k, v] : c.during) store.set(k, v);
    CHECK(w.frame(store).empty());
    w.set_loading(false);
    for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
      for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
    }
    CHECK(w.stats().host_resets == 0);
  }
}

TEST_CASE("flag watcher, host: a door is no save load: no reset") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  w.set_loading(true);
  w.frame(store);
  w.set_loading(false);
  store.set(kDoor, 1);  // the host's own change right after the door
  std::vector<proto::Message> all;
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (auto& m : decode(w.frame(store))) all.push_back(std::move(m));
  }
  REQUIRE(all.size() == 1);
  CHECK(std::get<proto::FlagState>(all[0]).flags == std::vector{entry(kDoor, 1)});
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher: a guest's load with only progress forward is no save load: it is sent when Link is back") {
  FakeStore store = game();
  store.values[kKey1] = entry(kKey1, 2, proto::FlagKind::int32);
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kKey1, 3, proto::FlagKind::int32)})));
  w.frame(store);
  w.set_loading(true);
  store.values[kKey1] = entry(kKey1, 5, proto::FlagKind::int32);
  CHECK(w.frame(store).empty());  // nothing while there is no Link
  w.set_loading(false);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kKey1, 5, proto::FlagKind::int32)});
  CHECK(w.stats().load_reverts == 0);
}

TEST_CASE("flag watcher: trade and max items under a load, through the item store") {
  constexpr FlagKey kEgg{0x07f10aafu, 0};       // PouchData.Item_PocketEgg.StockNum, mirror
  constexpr FlagKey kHookshot{0x8573d2cdu, 0};  // PouchData.Item_Hookshot.StockNum, max
  FakeStore game_store;
  game_store.values[kEgg] = entry(kEgg, 0, proto::FlagKind::int32);
  game_store.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kEgg, kHookshot}), FlagRole::player);
  w.frame(store);
  // The group's egg (the game had none) and Hookshot 2.
  CHECK(w.receive(state({entry(kEgg, 1, proto::FlagKind::int32),
                         entry(kHookshot, 2, proto::FlagKind::int32)})));
  w.frame(store);
  REQUIRE(game_store.get(kEgg) == 1);
  REQUIRE(game_store.get(kHookshot) == 2);

  // A scene change, then Link is back: the egg hatches in the settle time.
  // Back to its value before the group's, but the game's own change: sent.
  w.set_loading(true);
  w.frame(store);
  w.set_loading(false);
  REQUIRE(w.settling());
  game_store.values[kEgg] = entry(kEgg, 0, proto::FlagKind::int32);
  CHECK(only<proto::FlagSet>(w.frame(store)) ==
        std::vector{entry(kEgg, 0, proto::FlagKind::int32)});
  CHECK(game_store.get(kEgg) == 0);

  // A load (no Link) puts the save's Hookshot back: the group's is written
  // once and stays, nothing is sent.
  w.set_loading(true);
  game_store.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  CHECK(w.frame(store).empty());
  CHECK(game_store.get(kHookshot) == 2);
  CHECK(w.frame(store).empty());
  CHECK(w.stats().load_reverts == 1);
}

TEST_CASE("flag watcher: a reconnect forgets the group's values") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  w.frame(store);
  w.reset();  // a new session: the server may not have it any more
  w.set_loading(true);
  store.set(kDoor, 0);
  CHECK(w.frame(store).empty());  // nothing while there is no Link
  w.set_loading(false);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kDoor, 0)});
  CHECK(w.stats().load_reverts == 0);
}

TEST_CASE("flag watcher: a FLAG_RESET is written exactly, 0s and one-way keys included (saves, #148)") {
  constexpr FlagKey kPickup = FlagKey::key64_flag(0x77);
  FakeStore store = game();
  store.set(kPickup, 0);
  FlagWatcher w(SharedFlags({kChest, kDoor, kKey0, kKey1}), FlagRole::player);
  CHECK(w.share_pickup(kPickup));
  w.frame(store);
  // The newer state: the boss door shut, a chest taken (#148).
  CHECK(w.receive(state({entry(kDoor, 1), entry(kPickup, 1)})));
  w.frame(store);
  REQUIRE(store.get(kDoor) == 1);
  REQUIRE(store.get(kPickup) == 1);
  // A 0 in a FLAG_STATE is not taken for the one-way key...
  CHECK(w.receive(state({entry(kPickup, 0)})));
  w.frame(store);
  CHECK(store.get(kPickup) == 1);
  // ...but the host's save load sets both back.
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 0), entry(kPickup, 0)}}}));
  CHECK(only_ack(w.frame(store)));  // only the load's ack: nothing is sent back
  CHECK(store.get(kDoor) == 0);
  CHECK(store.get(kPickup) == 0);
  CHECK(w.stats().reset_applied == 2);
  CHECK(w.take_reset());
  CHECK_FALSE(w.take_reset());
  CHECK(w.frame(store).empty());
}

TEST_CASE("flag watcher: a FLAG_RESET lowers an item through the item store (no max merge)") {
  constexpr FlagKey kHookshot{0x8573d2cdu, 0};  // PouchData.Item_Hookshot.StockNum, max
  FakeStore game_store;
  game_store.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kHookshot}), FlagRole::player);
  w.frame(store);
  // A FLAG_STATE 0 does not take it away (max)...
  CHECK(w.receive(state({entry(kHookshot, 0, proto::FlagKind::int32)})));
  w.frame(store);
  CHECK(game_store.get(kHookshot) == 1);
  // ...the host's save without it does.
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kHookshot, 0, proto::FlagKind::int32)}}}));
  w.frame(store);
  CHECK(game_store.get(kHookshot) == 0);
}

TEST_CASE("flag watcher: a guest's older save joining a host's new file takes the host's items, sends none (#96)") {
  // Player report #96: the host deleted its saves and started a new file; a
  // guest whose game still had the old group's save loaded joined, and its
  // items, songs and quests went into the host's new file at once. The join
  // snapshot was merged by the max rule, so the guest kept its items and its
  // next diff sent them. The host's save decides: the snapshot is exact.
  constexpr FlagKey kHookshot{0x8573d2cdu, 0};  // PouchData.Item_Hookshot.StockNum, max
  constexpr FlagKey kEmerald{0x1234u, 0};
  FakeStore guest_game;
  guest_game.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  guest_game.values[kEmerald] = entry(kEmerald, 1);
  ItemFlagStore store(guest_game);
  FlagWatcher w(SharedFlags({kHookshot, kEmerald}), FlagRole::player);
  CHECK(w.frame(store).empty());  // the baseline: the guest's old save
  w.reset();                      // a new connection
  CHECK(w.receive(proto::FlagSnapshot{
      0, 1, {entry(kHookshot, 0, proto::FlagKind::int32), entry(kEmerald, 0)}}));
  for (int i = 0; i < 10; ++i) CHECK(w.frame(store).empty());  // nothing goes to the group
  CHECK(guest_game.get(kHookshot) == 0);
  CHECK(guest_game.get(kEmerald) == 0);
  CHECK(w.stats().snapshot_exact == 2);
  // From now on the guest plays the host's file: its own new pickup goes out (row 238: after the join's hold on a
  // lowered max-rule value has ended, kResetQuietFrames of the game keeping it; no pickup comes in that second).
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  guest_game.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  CHECK(only<proto::FlagSet>(w.frame(store)) ==
        std::vector{entry(kHookshot, 1, proto::FlagKind::int32)});
}

TEST_CASE("flag watcher: a host's new file never gets a joining guest's old items (#96, both games)") {
  constexpr FlagKey kHookshot{0x8573d2cdu, 0};
  FakeStore host_game, guest_game;
  host_game.values[kHookshot] = entry(kHookshot, 0, proto::FlagKind::int32);
  guest_game.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);
  ItemFlagStore host_store(host_game), guest_store(guest_game);
  FlagWatcher h(SharedFlags({kHookshot}), FlagRole::host);
  FlagWatcher g(SharedFlags({kHookshot}), FlagRole::player);
  h.frame(host_store);
  g.frame(guest_store);
  // The join: the host's table reaches the guest (the server passes it on).
  h.request_snapshot();
  for (const auto& o : h.frame(host_store)) CHECK(g.receive(o.bytes));
  for (int i = 0; i < 60; ++i) {
    for (const auto& o : g.frame(guest_store)) CHECK(h.receive(o.bytes));
    for (const auto& o : h.frame(host_store)) CHECK(g.receive(o.bytes));
  }
  CHECK(host_game.get(kHookshot) == 0);
  CHECK(guest_game.get(kHookshot) == 0);
}

TEST_CASE("flag watcher: a guest's own change still on its way is kept over the join snapshot") {
  constexpr FlagKey kHookshot{0x8573d2cdu, 0};
  FakeStore guest_game;
  guest_game.values[kHookshot] = entry(kHookshot, 0, proto::FlagKind::int32);
  ItemFlagStore store(guest_game);
  FlagWatcher w(SharedFlags({kHookshot}), FlagRole::player);
  w.frame(store);
  guest_game.values[kHookshot] = entry(kHookshot, 1, proto::FlagKind::int32);  // taken just now
  CHECK(only<proto::FlagSet>(w.frame(store)) ==
        std::vector{entry(kHookshot, 1, proto::FlagKind::int32)});
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kHookshot, 0, proto::FlagKind::int32)}}));
  w.frame(store);
  CHECK(guest_game.get(kHookshot) == 1);  // the host's answer decides it
  CHECK(w.stats().kept_local == 1);
}

TEST_CASE("flag watcher: a host ignores a FLAG_RESET, and a new host does not reset") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  w.frame(store);
  w.set_role(FlagRole::host);  // the host left: we take over, no load
  for (int i = 0; i < 5; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  }
  CHECK(w.stats().host_resets == 0);
  CHECK_FALSE(w.take_reset());
  CHECK_FALSE(w.receive(proto::Message{proto::FlagReset{2, {entry(kDoor, 0)}}}));
  CHECK(store.get(kDoor) == 1);
}

namespace {
constexpr FlagKey kDekuMap{0x89787395u, 0};      // DungeonInfo.InsideTheDekuTree.IsGetMap
constexpr FlagKey kDekuCompass{0x06c51ff2u, 0};  // DungeonInfo.InsideTheDekuTree.IsGetCompass
constexpr FlagKey kGotBomb{0x2bb00768u, 0};      // IsGet.Item_Bomb: OR too, not one-way
FakeStore dungeon_game() {
  FakeStore store;
  for (FlagKey k : {kDekuMap, kDekuCompass, kGotBomb}) store.set(k, 0);
  return store;
}
}  // namespace

TEST_CASE("flag watcher: floors the game writes with its own map get are kept, not ORed back (#63/#76)") {
  constexpr FlagKey kDekuFloors{0x5c6c21c1u, 0};  // DungeonInfo.InsideTheDekuTree.EnteredFloorBit
  CHECK(coop::host::map_of_floors(kDekuFloors) == std::optional<FlagKey>(kDekuMap));
  CHECK_FALSE(coop::host::map_of_floors(kDekuMap));
  const auto floors = [&](FakeStore& g, std::uint32_t v) { g.values[kDekuFloors] = entry(kDekuFloors, v, proto::FlagKind::uint32); };
  const SharedFlags flags({kDekuMap, kDekuFloors});
  SUBCASE("the map in the same frame") {
    FakeStore game_store = dungeon_game();
    floors(game_store, 0b10000);
    ItemFlagStore store(game_store);
    FlagWatcher w(flags, FlagRole::player);
    w.frame(store);
    floors(game_store, 0b01111);
    game_store.set(kDekuMap, 1);
    w.frame(store);
    CHECK(game_store.get(kDekuFloors) == 0b01111u);
    CHECK(w.stats().one_way_restores == 0);
    const auto told = w.take_one_way_restores();
    REQUIRE(told.size() == 1);
    CHECK(told[0].kept);
    CHECK(told[0].before == 0b10000u);
    CHECK(told[0].now == 0b01111u);
  }
  SUBCASE("the map a frame before, and long after a drop is put back as before") {
    FakeStore game_store = dungeon_game();
    floors(game_store, 0b10000);
    ItemFlagStore store(game_store);
    FlagWatcher w(flags, FlagRole::player);
    w.frame(store);
    game_store.set(kDekuMap, 1);
    w.frame(store);
    floors(game_store, 0b01111);
    w.frame(store);
    CHECK(game_store.get(kDekuFloors) == 0b01111u);
    for (int i = 0; i < 5; ++i) w.frame(store);
    floors(game_store, 0b00001);
    w.frame(store);
    CHECK(game_store.get(kDekuFloors) == 0b01111u);
    CHECK(w.stats().one_way_restores == 1);
  }
}

TEST_CASE("flag watcher: a dungeon map or compass the game drops to 0 is put back (issue 146)") {
  FakeStore game_store = dungeon_game();
  ItemFlagStore store(game_store);
  CHECK(store.is_one_way(kDekuMap));
  CHECK(store.is_one_way(kDekuCompass));
  CHECK_FALSE(store.is_one_way(kGotBomb));
  CHECK_FALSE(store.is_one_way(kChest));  // not an item
  FlagWatcher w(SharedFlags({kDekuMap, kDekuCompass, kGotBomb}), FlagRole::player);
  w.frame(store);
  game_store.set(kDekuMap, 1);
  game_store.set(kGotBomb, 1);
  w.frame(store);  // both go out
  // The game takes them back, with no load: the map is written back and
  // nothing is sent for it; any other OR item still goes out as it is.
  game_store.set(kDekuMap, 0);
  game_store.set(kGotBomb, 0);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kGotBomb, 0)});
  CHECK(game_store.get(kDekuMap) == 1);
  CHECK(w.stats().one_way_restores == 1);
  {
    const auto told = w.take_one_way_restores();
    REQUIRE(told.size() == 1);
    CHECK(told[0].key == kDekuMap);
    CHECK(told[0].before == 1);
    CHECK(told[0].now == 0);
    CHECK(told[0].put == 1);
    CHECK_FALSE(told[0].kept);
  }
  CHECK(w.take_one_way_restores().empty());
  CHECK(w.frame(store).empty());  // and it stays
  CHECK(game_store.get(kDekuMap) == 1);
  // Again: put back again, counted, but given for the log only the first time.
  game_store.set(kDekuMap, 0);
  CHECK(w.frame(store).empty());
  CHECK(game_store.get(kDekuMap) == 1);
  CHECK(w.stats().one_way_restores == 2);
  CHECK(w.take_one_way_restores().empty());
  // While loading the one-way rule stays out (the load revert has that window).
  w.set_loading(true);
  game_store.set(kDekuMap, 0);
  w.frame(store);
  CHECK(w.stats().one_way_restores == 2);
  CHECK(w.take_one_way_restores().empty());
}

TEST_CASE("flag watcher: a one-way value the game lowers again at once is left to the game, not fought (row 140)") {
  constexpr FlagKey kDekuFloors{0x5c6c21c1u, 0};  // DungeonInfo.InsideTheDekuTree.EnteredFloorBit
  FakeStore game_store = dungeon_game();
  const auto floors = [&](std::uint32_t v) { game_store.values[kDekuFloors] = entry(kDekuFloors, v, proto::FlagKind::uint32); };
  floors(0b01100);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap, kDekuFloors}), FlagRole::player);
  w.frame(store);
  // The game writes its own copy (a new floor, the group's floors gone) every frame, as in Revirie's host log.
  floors(0b10000);
  w.frame(store);
  CHECK(game_store.get(kDekuFloors) == 0b11100u);  // a first drop is put back (issue 146)
  CHECK(w.take_hud_refresh());                       // the HUD screen's copy asked to take it
  CHECK_FALSE(w.take_hud_refresh());
  floors(0b10000);
  w.frame(store);
  CHECK(game_store.get(kDekuFloors) == 0b11100u);  // undone once: put back once more
  CHECK_FALSE(w.take_hud_refresh());                 // row 183: the HUD had this value already: no redraw
  CHECK(w.stats().one_way_restores == 2);
  CHECK(w.take_one_way_left().empty());
  floors(0b10000);
  const auto out = w.frame(store);  // undone twice in a row: the game's own now
  CHECK(game_store.get(kDekuFloors) == 0b10000u);
  CHECK(w.stats().one_way_left == 1);
  CHECK(w.take_one_way_left() == std::vector{kDekuFloors});
  // Its new floor still goes out, ORed with ours: the group never loses a floor.
  CHECK(only<proto::FlagSet>(out) == std::vector{entry(kDekuFloors, 0b11100, proto::FlagKind::uint32)});
  const int writes = game_store.writes;
  for (int i = 0; i < 120; ++i) {
    floors(i % 2 == 0 ? 0b11100 : 0b10000);  // a write of ours from elsewhere, and the game's at once
    w.frame(store);
  }
  CHECK(game_store.writes == writes);  // no fight: two seconds, no put-back
  CHECK(w.stats().one_way_restores == 2);
  CHECK(w.take_one_way_left().empty());  // said once
  CHECK_FALSE(w.take_hud_refresh());
  // A room load window (it reads the game's copy in again): when it ends, the group's floors are put back once,
  // ORed with the game's, and the HUD refresh is asked, so the other player's floors reach the HUD screen's copy.
  w.set_loading(true);
  w.frame(store);
  floors(0b10010);  // the game's own write at the load: a new floor of ours
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 10; ++i) w.frame(store);  // past the settle
  CHECK(game_store.get(kDekuFloors) == 0b11110u);
  CHECK(w.stats().one_way_owed == 1);
  CHECK(w.stats().one_way_restores == 3);
  CHECK(w.take_hud_refresh());
  for (int i = 0; i < 10; ++i) w.frame(store);
  CHECK(w.stats().one_way_owed == 1);  // once per load
  // The refresh took it: the game writes the merged copy back, no fight. If it still lowers it at once, it is
  // left again after kMaxQuickUndos, and owed again for the next load.
  floors(0b10010);
  w.frame(store);
  CHECK(game_store.get(kDekuFloors) == 0b11110u);  // the first drop after the owed put-back: put back once more
  CHECK_FALSE(w.take_hud_refresh());                 // (the same value the window's refresh gave)
  floors(0b10010);
  w.frame(store);  // row 183: the owed put-back counts too: the second drop leaves it
  floors(0b10010);
  w.frame(store);
  CHECK(game_store.get(kDekuFloors) == 0b10010u);
  CHECK(w.stats().one_way_left == 2);
  CHECK(w.stats().one_way_restores == 4);
}

TEST_CASE("flag watcher: a floor another player enters after a key was left is owed too (row 140 review)") {
  constexpr FlagKey kDekuFloors{0x5c6c21c1u, 0};
  FakeStore game_store = dungeon_game();
  const auto floors = [&](std::uint32_t v) { game_store.values[kDekuFloors] = entry(kDekuFloors, v, proto::FlagKind::uint32); };
  floors(0b01100);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap, kDekuFloors}), FlagRole::player);
  w.frame(store);
  for (int n = 0; n < 3; ++n) {  // put back, undone, put back, undone: left
    floors(0b10000);
    w.frame(store);
  }
  CHECK(w.stats().one_way_left == 1);
  // The other player enters floor 0b00010: the group's floors come and are written here...
  CHECK(w.receive(state({entry(kDekuFloors, 0b11110, proto::FlagKind::uint32)})));
  w.frame(store);
  CHECK(game_store.get(kDekuFloors) == 0b11110u);
  // ...and the game lowers them again from its HUD copy: left, not fought.
  floors(0b10000);
  w.frame(store);
  CHECK(game_store.get(kDekuFloors) == 0b10000u);
  // A room load: the put-back after it has that floor too.
  w.set_loading(true);
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 10; ++i) w.frame(store);
  CHECK(w.stats().one_way_owed == 1);
  CHECK(game_store.get(kDekuFloors) == 0b11110u);
  CHECK(w.take_hud_refresh());
}

TEST_CASE("flag watcher: floors left to the game are not owed into another save after a save load (row 140)") {
  constexpr FlagKey kDekuFloors{0x5c6c21c1u, 0};
  FakeStore game_store = dungeon_game();
  const auto floors = [&](std::uint32_t v) { game_store.values[kDekuFloors] = entry(kDekuFloors, v, proto::FlagKind::uint32); };
  floors(0b01100);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap, kDekuFloors}), FlagRole::player);
  w.frame(store);
  for (int n = 0; n < 3; ++n) {  // put back, undone, put back, undone: left
    floors(0b10000);
    w.frame(store);
  }
  CHECK(w.stats().one_way_left == 1);
  // The title, another save (a save load window): nothing owed from the old one.
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  w.frame(store);
  floors(0b00001);
  w.frame(store);
  w.set_title(false);
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 10; ++i) w.frame(store);
  CHECK(w.stats().one_way_owed == 0);
}

TEST_CASE("flag watcher: a drop at each room load is put back in each room (row 140 keeps issue 146)") {
  FakeStore game_store = dungeon_game();
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap}), FlagRole::player);
  w.frame(store);
  game_store.set(kDekuMap, 1);
  w.frame(store);
  for (int n = 0; n < 5; ++n) {
    w.set_loading(true);  // the next room
    w.frame(store);
    w.set_loading(false);
    for (int i = 0; i < FlagWatcher::kSettleFrames + 10; ++i) w.frame(store);
    game_store.set(kDekuMap, 0);
    w.frame(store);
    CHECK(game_store.get(kDekuMap) == 1);
    CHECK(w.take_hud_refresh());  // once in each room
    for (int i = 0; i < 3; ++i) w.frame(store);
  }
  CHECK(w.stats().one_way_restores == 5);
  CHECK(w.stats().one_way_left == 0);
}

TEST_CASE("flag watcher: a map, compass or floors the game keeps lowering in one room stop flickering (row 183)") {
  // proyectskye: after the map was picked up it flickered "like equipping and unequipping". The game lowered the
  // map a few frames after each put-back, later than the old 2-pass window, so it was put back and the HUD redrawn
  // forever. Now every drop after a put-back counts until the next load: put back kMaxQuickUndos times, one HUD
  // refresh for the value, then the game's own until the next room, where it is owed back once.
  // (The boss key is not one-way: the game takes it at the boss door, so it is never put back; not a case here.)
  constexpr FlagKey kDekuBossKey{0xf6995ceeu, 0};  // DungeonInfo.InsideTheDekuTree.IsGetBossKey
  constexpr FlagKey kDekuFloors{0x5c6c21c1u, 0};   // DungeonInfo.InsideTheDekuTree.EnteredFloorBit
  {
    FakeStore game_store = dungeon_game();
    CHECK_FALSE(ItemFlagStore(game_store).is_one_way(kDekuBossKey));
  }
  for (const FlagKey key : {kDekuMap, kDekuCompass, kDekuFloors}) {
    CAPTURE(key.hash);
    const bool bits = key.hash == kDekuFloors.hash;
    const std::uint32_t got = bits ? 0b0110u : 1u, lowered = bits ? 0b0100u : 0u;
    FakeStore game_store = dungeon_game();
    const auto put = [&](std::uint32_t v) {
      game_store.values[key] = entry(key, v, bits ? proto::FlagKind::uint32 : proto::FlagKind::boolean);
    };
    put(bits ? 0b0100u : 0u);
    ItemFlagStore store(game_store);
    REQUIRE(store.is_one_way(key));
    FlagWatcher w(SharedFlags({key}), FlagRole::player);
    w.frame(store);
    put(got);
    w.frame(store);
    int refreshes = 0;
    for (int n = 0; n < 40; ++n) {  // lowered 6 frames after each put-back: well past the old window
      put(lowered);
      w.frame(store);
      if (w.take_hud_refresh()) ++refreshes;
      for (int i = 0; i < 5; ++i) w.frame(store);
    }
    CHECK(w.stats().one_way_restores == FlagWatcher::kMaxQuickUndos);
    CHECK(w.stats().one_way_left == 1);
    CHECK(refreshes == 1);
    CHECK(game_store.get(key) == lowered);
    // The next room: owed back once, with one refresh, and the count starts again.
    w.set_loading(true);
    w.frame(store);
    w.set_loading(false);
    for (int i = 0; i < FlagWatcher::kSettleFrames + 10; ++i) w.frame(store);
    CHECK(game_store.get(key) == got);
    CHECK(w.stats().one_way_owed == 1);
    CHECK(w.take_hud_refresh());
  }
}

TEST_CASE("flag watcher: the key of a write that keeps failing is counted and said once (row 140)") {
  FakeStore game_store = dungeon_game();
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap}), FlagRole::player);
  game_store.unwritable.insert(kDekuMap);
  w.frame(store);
  for (std::uint64_t n = 0; n < FlagWatcher::kFailureSayAt; ++n) {
    game_store.set(kDekuMap, 1);
    w.frame(store);
    game_store.set(kDekuMap, 0);  // a one-way drop whose put-back the game refuses
    w.frame(store);
  }
  CHECK(w.stats().write_failures == FlagWatcher::kFailureSayAt);
  CHECK(w.stats().top_write_failure == kDekuMap);
  CHECK(w.stats().top_write_failure_count == FlagWatcher::kFailureSayAt);
  CHECK(std::string_view(w.stats().top_write_failure_site) == "diff put back");  // g1-events' site name
  const auto said = w.take_keeps_failing();
  REQUIRE(said.size() == 1);
  CHECK(said[0].key == kDekuMap);
  CHECK(said[0].count == FlagWatcher::kFailureSayAt);
  CHECK(std::string_view(said[0].why) == "the fake game");  // row 2207: passed up by the item store
  CHECK(std::string_view(w.stats().top_write_failure_why) == "the fake game");
  game_store.set(kDekuMap, 1);
  w.frame(store);
  game_store.set(kDekuMap, 0);
  w.frame(store);
  CHECK(w.take_keeps_failing().empty());  // once per key
}

TEST_CASE("flag watcher: the host's save load through the title with a scene read is a save load (forest-temple-a)") {
  // A player's 0.11.2 host log: the host went to Hookshot's title mid-session and loaded a save without the Forest
  // Temple map; no save load was seen, and the old save's floors were put back into the new one, once a frame.
  FakeStore game_store = dungeon_game();
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap, kDekuCompass, kGotBomb}), FlagRole::host);
  w.set_scene(true);
  w.frame(store);
  game_store.set(kDekuMap, 1);
  game_store.set(kDekuCompass, 1);
  w.frame(store);  // in play: the old save's map and compass
  w.reset();       // row 360: a new connection: this load is its first and decides (mid-session it is kept)
  // The title menu: a scene is still read there, so only the title sign says it is a save load.
  w.set_loading(true);
  w.set_title(true);
  w.frame(store);
  game_store.set(kDekuMap, 0);  // the new save has no map: one flag back, fewer than kSaveLoadMin
  for (int i = 0; i < 5; ++i) w.frame(store);
  bool reset = false;
  for (const auto& m : decode(link_back(w, store))) {
    if (const auto* r = std::get_if<proto::FlagReset>(&m)) {
      reset = std::find(r->flags.begin(), r->flags.end(), entry(kDekuMap, 0)) != r->flags.end();
    }
  }
  CHECK(reset);  // the group follows the host's new save (#96)
  CHECK(w.stats().host_resets == 1);
  CHECK(w.stats().title_loads == 1);
  CHECK(w.stats().one_way_restores == 0);  // the old save's map is not put into the new save
  CHECK(game_store.get(kDekuMap) == 0);
  for (int i = 0; i < 10; ++i) w.frame(store);
  CHECK(game_store.get(kDekuMap) == 0);
  CHECK(w.stats().one_way_restores == 0);
}

TEST_CASE("flag watcher: the game's own load nodes make the save load, Link read or not (patch 0024)") {
  // The System menu's Load or Game Over's Try Again: the save is swapped while Link may still be read.
  FakeStore game_store = dungeon_game();
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kDekuMap, kDekuCompass, kGotBomb}), FlagRole::host);
  w.set_native_loads(true);
  w.set_scene(true);
  w.frame(store);
  game_store.set(kDekuMap, 1);
  w.frame(store);  // in play: the old save's map
  w.reset();       // row 360: a new connection: this load is its first and decides (mid-session it is kept)
  w.note_save_load_start();
  w.set_loading(false);  // Link still read
  game_store.set(kDekuMap, 0);  // the new save has no map
  for (int i = 0; i < 3; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagSet>(m));
    CHECK(w.settling());
  }
  CHECK(game_store.get(kDekuMap) == 0);  // never put back: no one-way restore while it loads
  w.note_save_loaded();
  bool reset = false;
  for (const auto& m : decode(link_back(w, store))) {
    if (const auto* r = std::get_if<proto::FlagReset>(&m)) {
      reset = std::find(r->flags.begin(), r->flags.end(), entry(kDekuMap, 0)) != r->flags.end();
    }
  }
  CHECK(reset);  // the group follows the host's save
  CHECK(w.stats().native_loads == 1);
  CHECK(w.stats().host_resets == 1);
  CHECK(w.stats().one_way_restores == 0);
  const auto seen = w.take_save_load();
  REQUIRE(seen.has_value());
  CHECK(seen->native);
  CHECK(game_store.get(kDekuMap) == 0);
}

TEST_CASE("flag watcher: with the game's own load nodes the old signs are only counted (patch 0024)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  // The title menu in a load window, no load node: the old sign would call it a save load.
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  w.set_title(false);  // no load node ever speaks: the wait for one is bounded (fix-rehost-small-keys-0152)
  for (std::uint64_t i = 0; i <= FlagWatcher::kNativeLoadMaxFrames + 1; ++i) w.frame(store);
  for (const auto& m : decode(link_back(w, store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  CHECK(w.stats().host_resets == 0);
  CHECK(w.stats().old_sign_loads == 1);
  CHECK(w.stats().native_loads == 0);
  CHECK_FALSE(w.take_save_load().has_value());
}

TEST_CASE("flag watcher: a guest's own load node puts the group's values back (patch 0024)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_native_loads(true);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  w.frame(store);
  REQUIRE(store.get(kDoor) == 1);
  w.note_save_load_start();
  store.set(kDoor, 0);  // the guest's own older file
  w.frame(store);
  w.note_save_loaded();
  bool door0 = false;
  for (const auto& m : decode(link_back(w, store))) {
    if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
      door0 = door0 || std::find(set->flags.begin(), set->flags.end(), entry(kDoor, 0)) != set->flags.end();
    }
  }
  CHECK_FALSE(door0);  // never sent as the guest's progress
  CHECK(store.get(kDoor) == 1);  // the group's value back
  CHECK(w.stats().native_loads == 1);
}

TEST_CASE("flag watcher: the host's Game Over Try Again keeps the group's progress, no FLAG_RESET (patch 0024)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  store.set(kDoor, 1);  // the group's progress since the last save
  w.frame(store);
  w.note_save_load_start();
  store.set(kDoor, 0);  // the last save, from before it
  w.frame(store);
  w.note_save_loaded(true);  // after Game Over's own save, no title between
  for (const auto& m : decode(link_back(w, store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  CHECK(store.get(kDoor) == 1);  // the group's value back in the host's game
  CHECK(w.stats().host_resets == 0);
  CHECK(w.stats().retry_loads == 1);
  CHECK(w.stats().native_loads == 1);
  CHECK_FALSE(w.take_reset());
}

TEST_CASE("flag watcher: the host's Try Again puts the group's values back at once, not after the settle") {
  // The room the host respawns in loads with the group's state, as a guest's (review of a8c86567).
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  w.note_save_load_start();
  store.set(kDoor, 0);  // the last save
  w.frame(store);
  w.note_save_loaded(true);
  w.frame(store);  // the frame the save is in: still loading
  CHECK(w.settling());
  CHECK(store.get(kDoor) == 1);  // back already
  store.set(kDoor, 0);           // the game's load writes the save's value again
  w.frame(store);
  CHECK(store.get(kDoor) == 1);
  for (const auto& m : decode(link_back(w, store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  CHECK(store.get(kDoor) == 1);
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher: a held flag's retries are counted as held, not as write failures (events-next-a-12)") {
  // The events-next-a-11 probe logged "top write failure: named 0xb3a4fe84[0]" ~60 times a second: a played-event
  // flag HoldFlagStore held (by design) while our Link stayed in the dungeon, retried every frame. A hold is waiting,
  // not a failure: write_failures stays for writes the game itself refused.
  FakeStore game_store = game();
  game_store.unwritable.insert(kChest);
  bool hold = true;
  HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kDoor; });
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1), entry(kChest, 1)})));
  for (int i = 0; i < 5; ++i) w.frame(store);
  CHECK(game_store.get(kDoor) == 0);           // still held
  CHECK(w.stats().held_retries >= 5);          // tried every frame, counted as held
  CHECK(w.stats().write_failures >= 5);        // the chest the game refuses: a real failure
  CHECK(w.stats().top_write_failure == kChest);  // the held door never names itself
  CHECK(w.stats().top_write_failure_count == w.stats().write_failures);
  hold = false;
  w.frame(store);
  CHECK(game_store.get(kDoor) == 1);  // written once the hold ends
}

TEST_CASE("flag watcher: a busy key's retries are counted as waiting, not as write failures (review-0116-e)") {
  // The same class as a hold: no room in the game's queue now (issue 175), kept and tried again each frame.
  FakeStore store = game();
  store.no_room.insert(kKey0);
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kKey0, 1)})));
  for (int i = 0; i < 3; ++i) w.frame(store);
  CHECK(store.get(kKey0) == 0);
  CHECK(w.stats().held_retries >= 3);
  CHECK(w.stats().write_failures == 0);
  CHECK(w.stats().top_write_failure_count == 0);
  store.no_room.clear();
  w.frame(store);
  CHECK(store.get(kKey0) == 1);  // written once there is room
}

TEST_CASE("flag watcher: a held key's 0 from a FLAG_RESET that the game refuses is a write failure (review-0116-e)") {
  // write_exact lets a held key's 0 through the hold (the host's save has not played it); if the game itself
  // refuses that 0, it is a real failure, not hidden as held.
  FakeStore game_store = game();
  game_store.set(kDoor, 1);
  HoldFlagStore store(game_store, [](FlagKey key) { return key == kDoor; });
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  game_store.unwritable.insert(kDoor);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 0)}}}));
  w.frame(store);
  CHECK(game_store.get(kDoor) == 1);
  CHECK(w.stats().write_failures >= 1);
  CHECK(w.stats().top_write_failure == kDoor);
  CHECK(std::string_view(w.stats().top_write_failure_site) == "write_exact");
}

TEST_CASE("flag watcher: the host's Try Again into a held flag writes the group's value once the hold ends") {
  // A held flag (issue 129, HoldFlagStore): kept in unwritten_ and written later, not dropped by the retry as if our
  // game had changed it (review of 159a4fd7).
  FakeStore game_store = game();
  bool hold = false;
  HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kDoor; });
  FlagWatcher w(shared(), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  game_store.set(kDoor, 1);
  w.frame(store);
  hold = true;
  w.note_save_load_start();
  game_store.set(kDoor, 0);  // the last save
  w.frame(store);
  w.note_save_loaded(true);
  for (int i = 0; i < 5; ++i) w.frame(store);
  CHECK(game_store.get(kDoor) == 0);  // held: not yet
  hold = false;
  for (const auto& m : decode(link_back(w, store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  CHECK(game_store.get(kDoor) == 1);  // the group's value, once the hold ended
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher: a guest's held load revert is written once the hold ends, not dropped") {
  // The same missed assignment in the loading branch (no save load seen): the group's value kept for a held flag.
  FakeStore game_store = game();
  bool hold = false;
  HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kDoor; });
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  w.frame(store);
  REQUIRE(game_store.get(kDoor) == 1);
  hold = true;
  w.set_loading(true);
  game_store.set(kDoor, 0);  // a load puts an older value back
  for (int i = 0; i < 5; ++i) w.frame(store);
  CHECK(game_store.get(kDoor) == 0);
  hold = false;
  w.frame(store);
  CHECK(game_store.get(kDoor) == 1);
}

TEST_CASE("flag watcher: a held flag the own save already has right is not put back to the cleared table's 0") {
  // The load clears the table (0), the hold keeps the group's 1 waiting, then our save comes in with the 1 itself:
  // the 0 seen on the way was written 'back' at the window's end (11 dungeon flags 1 on the host, 0 on the guest).
  FakeStore game_store = game();
  bool hold = false;
  HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kDoor; });
  bool retry = false;
  bool title = false;
  bool host = false;
  SUBCASE("a guest's Continue") {}
  SUBCASE("a guest's Try Again") { retry = true; }
  SUBCASE("a guest's load from the title") { title = true; }
  SUBCASE("the host's Try Again") { retry = host = true; }
  SUBCASE("the host's load of a save behind the group") { host = true; }
  FlagWatcher w(shared(), host ? FlagRole::host : FlagRole::player);
  w.set_native_loads(true);
  w.frame(store);
  if (host) {
    game_store.set(kDoor, 1);
  } else {
    CHECK(w.receive(state({entry(kDoor, 1)})));
  }
  w.frame(store);
  REQUIRE(game_store.get(kDoor) == 1);
  for (int load = 0; load < 2; ++load) {  // the second load has no hold: the first left nothing wrong behind
    CAPTURE(load);
    hold = load == 0;
    if (title) w.set_title(true);
    w.note_save_load_start();
    game_store.set(kDoor, 0);  // the table cleared for the load
    for (int i = 0; i < 3; ++i) w.frame(store);
    if (title) w.set_title(false);
    w.note_save_loaded(retry, true);
    if (host) {  // (the host's put-back starts once the save is in)
      for (int i = 0; i < 3; ++i) w.frame(store);
    }
    game_store.set(kDoor, 1);  // our own save has it
    for (const auto& m : decode(link_back(w, store))) {
      CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
      if (const auto* set = std::get_if<proto::FlagSet>(&m)) CHECK(set->flags.empty());
    }
    hold = false;
    for (int i = 0; i < 3; ++i) w.frame(store);
    CHECK(game_store.get(kDoor) == 1);
  }
}

TEST_CASE("flag watcher: a held value goes back after a load whose save has what our game had before it") {
  // Our game had 2, the group's 5 waited: the cleared 0 dropped the waiting write, and the save's 2 looked unmoved.
  bool host = false;
  bool retry = false;
  SUBCASE("a guest's Continue") {}
  SUBCASE("the host's Try Again") { host = retry = true; }
  SUBCASE("the host's load of a save behind the group") { host = true; }
  for (const auto& [had, group] : {std::pair{2u, 5u}, std::pair{5u, 2u}, std::pair{1u, 0u}, std::pair{0u, 1u}}) {
    for (const bool cleared_seen : {true, false}) {
      CAPTURE(had);
      CAPTURE(group);
      CAPTURE(cleared_seen);
      FakeStore game_store = game();
      const auto number = [](std::uint32_t v) { return entry(kDoor, v, proto::FlagKind::int32); };
      game_store.values[kDoor] = number(had);
      bool hold = false;
      HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kDoor; });
      FlagWatcher w(shared(), host ? FlagRole::host : FlagRole::player);
      w.set_native_loads(true);
      for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
      hold = true;
      if (host) {
        CHECK(w.receive(proto::Message{proto::FlagSet{2, {number(group)}}}));
      } else {
        CHECK(w.receive(state({number(group)})));
      }
      for (int i = 0; i < 3; ++i) w.frame(store);
      REQUIRE(game_store.get(kDoor) == had);
      w.note_save_load_start();
      game_store.values[kDoor] = number(0);
      if (cleared_seen) {
        for (int i = 0; i < 3; ++i) w.frame(store);
      }
      game_store.values[kDoor] = number(had);
      w.note_save_loaded(retry, true);
      link_back(w, store);
      hold = false;
      for (int i = 0; i < 3; ++i) w.frame(store);
      CHECK(game_store.get(kDoor) == group);
    }
  }
}

TEST_CASE("flag watcher: the host's Try Again keeps a held flag when the hold ends inside the load") {
  FakeStore game_store = game();
  bool hold = false;
  HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kDoor; });
  FlagWatcher w(shared(), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  game_store.set(kDoor, 1);
  w.frame(store);
  hold = true;
  w.note_save_load_start();
  game_store.set(kDoor, 0);
  for (int i = 0; i < 3; ++i) w.frame(store);
  w.note_save_loaded(true, true);
  for (int i = 0; i < 3; ++i) w.frame(store);
  game_store.set(kDoor, 1);
  w.frame(store);
  hold = false;  // the window is still open
  w.frame(store);
  CHECK(game_store.get(kDoor) == 1);
  link_back(w, store);
  for (int i = 0; i < 3; ++i) w.frame(store);
  CHECK(game_store.get(kDoor) == 1);
}

namespace {

// Row 275's guest: joined at the title (no join snapshot), its own save loads, the host's save load (FLAG_RESET)
// comes inside that load window while `hold` keeps kDoor (the Deku Scrub talk hold), then Link is back.
struct HeldResetGuest {
  FakeStore game_store = game();
  bool hold = true;
  HoldFlagStore store{game_store, [this](FlagKey key) { return hold && key == kDoor; }};
  FlagWatcher w{shared(), FlagRole::player};

  void load_own_save(std::uint32_t door, std::uint32_t chest) {
    w.set_native_loads(true);
    w.set_loading(true);
    w.set_scene(false);
    w.set_title(true);
    w.frame(store);  // the title's defaults: all 0
    w.note_save_load_start();
    game_store.set(kDoor, door);  // our own save
    game_store.set(kChest, chest);
    w.frame(store);
    w.note_save_loaded();
    w.frame(store);
  }
};

bool sends(const std::vector<Outgoing>& out, FlagKey key) {
  for (const auto& m : decode(out)) {
    if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
      for (const auto& e : set->flags) {
        if (key_of(e) == key) return true;
      }
    }
  }
  return false;
}

}  // namespace

TEST_CASE("flag watcher: a host's save value held in a guest's load window is not put back to the title's (row 275)") {
  // Geno's kit, lane 1: both games on the same save; the six Deku Scrub talk flags (1 in both saves) were held by
  // the event hold when the host's FLAG_RESET came, and the window's end wrote the title screen's 0 back as 'the
  // group's value from before the load': 1 on the host, 0 on the guest for the whole session.
  HeldResetGuest g;
  g.load_own_save(1, 1);
  CHECK(g.w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 1), entry(kChest, 1)}}}));
  g.w.frame(g.store);
  CHECK(g.w.stats().held_retries >= 1);  // kDoor waited
  const auto sent = link_back(g.w, g.store);
  CHECK(g.game_store.get(kDoor) == 1);  // our save's 1 stays: the host's value too
  CHECK(g.game_store.get(kChest) == 1);
  CHECK(g.w.stats().load_reverts == 0);
  CHECK_FALSE(sends(sent, kDoor));
  g.hold = false;
  for (int i = 0; i < 3; ++i) CHECK_FALSE(sends(g.w.frame(g.store), kDoor));
  CHECK(g.game_store.get(kDoor) == 1);
}

TEST_CASE("flag watcher: a host's save value our save lacks waits for the hold and then lands, not dropped (row 275)") {
  HeldResetGuest g;
  g.load_own_save(0, 0);
  CHECK(g.w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 1), entry(kChest, 1)}}}));
  g.w.frame(g.store);
  const auto sent = link_back(g.w, g.store);
  CHECK(g.game_store.get(kChest) == 1);
  CHECK(g.game_store.get(kDoor) == 0);  // held: not yet
  CHECK_FALSE(sends(sent, kDoor));
  for (int i = 0; i < 5; ++i) g.w.frame(g.store);  // the retry keeps it while the hold lasts
  CHECK(g.game_store.get(kDoor) == 0);
  g.hold = false;
  CHECK_FALSE(sends(g.w.frame(g.store), kDoor));
  CHECK(g.game_store.get(kDoor) == 1);  // the host's save value, once the hold ended
  for (int i = 0; i < 3; ++i) CHECK(g.w.frame(g.store).empty());
}

TEST_CASE("flag watcher: a host's save value held before our own save loads is put back after it (row 275)") {
  // The other order: the FLAG_RESET comes at the title, held; our own save then loads an older 0. The group's value
  // is known while it waits, so the load window keeps it waiting instead of losing it.
  HeldResetGuest g;
  g.w.set_native_loads(true);
  g.w.set_loading(true);
  g.w.set_scene(false);
  g.w.set_title(true);
  g.w.frame(g.store);
  CHECK(g.w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 1), entry(kChest, 1)}}}));
  g.w.frame(g.store);
  CHECK(g.game_store.get(kChest) == 1);
  CHECK(g.game_store.get(kDoor) == 0);  // held
  g.w.note_save_load_start();
  g.game_store.set(kChest, 0);  // our own, older save
  g.w.frame(g.store);
  g.w.note_save_loaded();
  const auto sent = link_back(g.w, g.store);
  CHECK(g.game_store.get(kChest) == 1);  // the group's value back
  CHECK_FALSE(sends(sent, kDoor));
  g.hold = false;
  for (int i = 0; i < 2; ++i) CHECK_FALSE(sends(g.w.frame(g.store), kDoor));
  CHECK(g.game_store.get(kDoor) == 1);
}

TEST_CASE("flag watcher: a save in with no load start (the title's New Game) is still the save load (patch 0024)") {
  // NormalTitle.module runs AfterLoadSaveData itself: the on-load node with no SeqExecuteLoadSaveData before it.
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  store.set(kDoor, 0);  // a new file
  w.note_save_loaded();
  bool reset = false;
  for (const auto& m : decode(link_back(w, store))) {
    if (const auto* r = std::get_if<proto::FlagReset>(&m)) {
      reset = reset || std::find(r->flags.begin(), r->flags.end(), entry(kDoor, 0)) != r->flags.end();
    }
  }
  CHECK(reset);  // the group follows the host's new file (host-save)
  CHECK(w.stats().native_loads == 1);
  CHECK(w.stats().retry_loads == 0);
  CHECK(w.stats().host_resets == 1);
  CHECK(store.get(kDoor) == 0);
}

TEST_CASE("flag watcher: a load node's start with no save in ends after kNativeLoadMaxFrames (patch 0024)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_native_loads(true);
  w.frame(store);
  w.note_save_load_start();
  w.set_loading(false);
  for (std::uint64_t i = 0; i <= FlagWatcher::kNativeLoadMaxFrames + FlagWatcher::kSettleFrames + 2; ++i) {
    w.set_loading(false);
    w.frame(store);
  }
  CHECK(w.stats().native_timeouts == 1);
  CHECK_FALSE(w.settling());
  store.set(kDoor, 1);  // play again: our change goes out
  bool sent = false;
  for (const auto& m : decode(w.frame(store))) {
    if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
      sent = sent || std::find(set->flags.begin(), set->flags.end(), entry(kDoor, 1)) != set->flags.end();
    }
  }
  CHECK(sent);
}

// Row 645 (fix-load-window-link-read-0141): a window whose hold ran almost a minute reaches the minute in its settle
// frames: Link is read, our change made in the hold is already sent, and window_hold() says so (the hook's line).
TEST_CASE("flag watcher: a change held by a long load window goes out once our Link is back (row 645)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_scene(true);
  w.frame(store);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::none);
  w.set_loading(true);  // no Link of ours read: a long cutscene that takes it away
  w.frame(store);
  store.set(kChest, 1);  // our game's own change inside the hold
  const std::uint64_t hold = 59 * 60;
  for (std::uint64_t i = 1; i < hold; ++i) {
    w.set_loading(true);
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagSet>(m));
  }
  CHECK(w.window_hold() == FlagWatcher::WindowHold::no_link);
  CHECK(w.window_held_by() == FlagWatcher::WindowHold::no_link);
  CHECK(w.window_held_for() == hold - 1);
  w.set_loading(false);  // Link back
  bool sent = false;
  for (const auto& m : decode(w.frame(store))) {
    if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
      sent = sent || std::find(set->flags.begin(), set->flags.end(), entry(kChest, 1)) != set->flags.end();
    }
  }
  CHECK(sent);  // held, not lost: sent on Link's first frame, before the window ends
  CHECK(w.window_hold() == FlagWatcher::WindowHold::settle);
  CHECK(w.window_held_by() == FlagWatcher::WindowHold::no_link);  // what held it, for the line
  CHECK(w.window_held_for() == hold - 1);
  for (int i = 0; i < 58 * 60 && w.settling(); ++i) {
    w.set_loading(false);
    w.frame(store);
  }
  CHECK_FALSE(w.settling());
  w.frame(store);  // the window closes on the frame after the settle's last
  CHECK(w.window_for() == 0);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::none);
  CHECK(w.window_held_for() == 0);
}

// Row 1716 (fix-flag-window-no-link-0144): our Link read, with the reader missing one frame every second. Each
// miss restarted the 2 s settle, so one window stayed open the whole session (37 minutes in the report). A short
// miss holds only its own frame now: the window ends kSettleFrames of read frames after the load; a miss that
// lasts kReadMissFrames is a load again and starts the settle over.
TEST_CASE("flag watcher: short reader misses after a load do not keep its window open (row 1716)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_scene(true);
  w.frame(store);
  for (int i = 0; i < 90; ++i) {  // a load: 1.5 s without Link
    w.set_loading(true);
    w.frame(store);
  }
  REQUIRE(w.window_hold() == FlagWatcher::WindowHold::no_link);
  bool chest_sent = false;
  int frames = 0;
  for (; frames < 10 * 60 && w.window_for() != 0; ++frames) {
    w.set_loading(frames % 60 == 59);  // Link read, one frame a second missed
    if (frames == 70) store.set(kChest, 1);  // our game's own change between two misses
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
        chest_sent = chest_sent || std::find(set->flags.begin(), set->flags.end(), entry(kChest, 1)) != set->flags.end();
      }
    }
  }
  CHECK(w.window_for() == 0);  // ended: the misses did not keep it open
  CHECK(frames <= FlagWatcher::kSettleFrames + 4);
  CHECK(chest_sent);

  // The same misses with no window open: each opens one that ends 2 s of read frames later, never one minute long.
  std::uint64_t longest = 0;
  for (int i = 0; i < 5 * 60 * 60; ++i) {
    w.set_loading(i % 60 == 59);
    w.frame(store);
    longest = (std::max)(longest, w.window_for());
  }
  CHECK(longest < 3 * 60);
  for (int i = 0; i < 10 * 60 && w.window_for() != 0; ++i) {
    w.set_loading(false);
    w.frame(store);
  }
  REQUIRE(w.window_for() == 0);

  // A miss of kReadMissFrames inside a settle is a load: the settle starts over, its window's counters count it.
  w.set_loading(true);
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i < 60; ++i) w.frame(store);
  for (std::uint64_t i = 0; i <= FlagWatcher::kReadMissFrames; ++i) {
    w.set_loading(true);
    w.frame(store);
  }
  w.set_loading(false);
  int settle = 0;
  for (; settle < 10 * 60 && w.window_for() != 0; ++settle) {
    w.set_loading(false);
    w.frame(store);
    if (settle == 0) {
      CHECK(w.window_stretches() == 2);
      CHECK(w.window_held_frames() == FlagWatcher::kReadMissFrames + 2);
    }
  }
  CHECK(settle >= FlagWatcher::kSettleFrames);
}

TEST_CASE("flag watcher: window_hold names the title menu and the game's own load node (row 645)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.set_native_loads(true);
  w.frame(store);
  w.set_title(true);
  w.set_loading(true);  // the session's set_loading(no Link || title up)
  w.frame(store);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::title);
  w.set_title(false);
  w.set_loading(false);  // the title is gone, its file's load still to start (fix-rehost-small-keys-0152)
  w.frame(store);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::save_load);
  w.note_save_load_start();
  w.frame(store);
  w.note_save_loaded();
  link_back(w, store);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::none);
  w.note_save_load_start();
  w.set_loading(false);  // Link still read: the System menu's Load
  w.frame(store);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::save_load);
  for (std::uint64_t i = 0; i <= FlagWatcher::kNativeLoadMaxFrames; ++i) {
    w.set_loading(false);
    w.frame(store);
  }
  CHECK(w.stats().native_timeouts == 1);
  CHECK(w.window_hold() == FlagWatcher::WindowHold::settle);  // the node's limit: held no more
  CHECK(w.window_held_by() == FlagWatcher::WindowHold::save_load);
  CHECK(w.window_held_for() >= FlagWatcher::kNativeLoadMaxFrames - 1);  // (the window opens a frame after the start)
  CHECK(w.window_held_for() < FlagWatcher::kNativeLoadMaxFrames + 4);
}

TEST_CASE("flag watcher: both players open the map chest at the same time and both keep the map (issue 146)") {
  FakeStore host_game = dungeon_game();
  FakeStore player_game = dungeon_game();
  ItemFlagStore host_store(host_game);
  ItemFlagStore player_store(player_game);
  const SharedFlags flags({kDekuMap, kDekuCompass, kGotBomb});
  FlagWatcher host(flags, FlagRole::host);
  FlagWatcher player(flags, FlagRole::player);
  host.frame(host_store);
  player.frame(player_store);

  // The same frame: each game's own chest sets the map.
  host_game.set(kDekuMap, 1);
  player_game.set(kDekuMap, 1);
  const auto from_host = host.frame(host_store);
  const auto from_player = player.frame(player_store);
  for (const auto& m : decode(from_player)) CHECK(host.receive(m));
  const auto answer = host.frame(host_store);
  for (const auto& m : decode(from_host)) CHECK(player.receive(m));
  for (const auto& m : decode(answer)) CHECK(player.receive(m));
  for (int i = 0; i < 5; ++i) {
    for (const auto& m : decode(player.frame(player_store))) CHECK(host.receive(m));
    for (const auto& m : decode(host.frame(host_store))) CHECK(player.receive(m));
    CHECK(host_game.get(kDekuMap) == 1);
    CHECK(player_game.get(kDekuMap) == 1);
  }

  // One game's own chest flow then drops it (the second chest's get): it
  // comes back there, and the other game is not touched.
  player_game.set(kDekuMap, 0);
  CHECK(player.frame(player_store).empty());
  CHECK(player_game.get(kDekuMap) == 1);
  CHECK(host_game.get(kDekuMap) == 1);
  host_game.set(kDekuMap, 0);
  CHECK(host.frame(host_store).empty());
  CHECK(host_game.get(kDekuMap) == 1);
}

TEST_CASE("flag watcher: a named Bool shared one way (a chest's opened flag) is noted and never closed again") {
  FakeStore store = game();
  FlagWatcher w(SharedFlags({kKey0}), FlagRole::player);
  CHECK(w.share_pickup_named(kChest));
  CHECK_FALSE(w.share_pickup_named(kChest));                          // once
  CHECK_FALSE(w.share_pickup_named(FlagKey::key64_flag(0x1234)));      // 64-bit keys: share_pickup
  CHECK(w.shared().contains(kChest));
  w.frame(store);

  // Opened in another game: written here and noted for the hook.
  CHECK(w.receive(state({entry(kChest, 1)})));
  w.frame(store);
  CHECK(store.get(kChest) == 1);
  CHECK(w.take_written_for_others() == std::vector<FlagKey>{kChest});
  // A 0 coming in is not taken, and the game's own 0 is not sent.
  CHECK(w.receive(state({entry(kChest, 0)})));
  w.frame(store);
  CHECK(store.get(kChest) == 1);
  store.set(kChest, 0);
  CHECK(w.frame(store).empty());
  // A plain shared named flag is not noted.
  FakeStore other = game();
  FlagWatcher plain(SharedFlags({kDoor}), FlagRole::player);
  plain.frame(other);
  CHECK(plain.receive(state({entry(kDoor, 1)})));
  plain.frame(other);
  CHECK(plain.take_written_for_others().empty());
}

TEST_CASE("flag watcher: a one-way room flag the game resets is no save load and no part of a reset") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  CHECK(w.share_one_way(kChest));  // a room's own switch state
  w.frame(store);
  store.set(kChest, 1);
  w.frame(store);
  // A door out of that room: the game sets it back to 0 itself, and one
  // more flag goes back (time travel, say): no save load.
  w.set_loading(true);
  store.set(kChest, 0);
  store.set(kDoor, 0);
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  }
  CHECK(w.stats().host_resets == 0);

  // A real save load (two saved flags back) leaves the one-way flag out (row 360: the first of a new connection).
  store.set(kDoor, 1);
  store.set(kKey0, 1);
  store.set(kChest, 1);
  w.frame(store);
  w.reset();
  w.set_loading(true);
  w.set_scene(false);  // the title screen and file select: no scene loaded
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  store.set(kDoor, 0);
  store.set(kKey0, 0);
  store.set(kChest, 0);
  w.frame(store);
  w.set_scene(true);
  w.set_loading(false);
  std::vector<proto::FlagEntry> reset;
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
    }
  }
  CHECK(reset == std::vector{entry(kDoor, 0), entry(kKey0, 0)});
}

TEST_CASE("flag watcher: a max-rule value our game lowers is ours: not sent, no echo (MaxLife loop)") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};  // PlayerStatus.MaxLife, max
  FakeStore game_store;
  game_store.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  CHECK(store.is_max(kMaxLife));
  CHECK_FALSE(store.is_count(kMaxLife));
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  w.frame(store);
  // The group's 16 comes in; our game writes its own 12 back (no object
  // walk raised Link's hearts). Nothing goes out, every time.
  for (int round = 0; round < 5; ++round) {
    CHECK(w.receive(state({entry(kMaxLife, 16, proto::FlagKind::int32)})));
    CHECK(w.frame(store).empty());
    CHECK(game_store.get(kMaxLife) == 16u);
    game_store.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
    CHECK(w.frame(store).empty());
    CHECK(w.frame(store).empty());
  }
  CHECK(w.stats().max_drops_kept == 5);
  // A rise of our own still goes out.
  game_store.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kMaxLife, 20, proto::FlagKind::int32)});
  // A host's game lowering it sends no FLAG_STATE either.
  FakeStore host_game;
  host_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore host_store(host_game);
  FlagWatcher h(SharedFlags({kMaxLife}), FlagRole::host);
  h.frame(host_store);
  host_game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  CHECK(h.frame(host_store).empty());
}

TEST_CASE("flag watcher: host and player settle a MaxLife the player's game keeps lowering") {
  // The run that found it: after the host's save load, B's game wrote its own
  // max life back every frame; B sent it, the host answered with its higher
  // one, and the two went round for ever with a notice each time.
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore host_game, player_game;
  host_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  player_game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  ItemFlagStore host_store(host_game), player_store(player_game);
  FlagWatcher h(SharedFlags({kMaxLife}), FlagRole::host);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  h.frame(host_store);
  p.frame(player_store);
  CHECK(p.receive(state({entry(kMaxLife, 16, proto::FlagKind::int32)})));  // the host's value arrives
  int sent = 0;
  int raised = 0;
  for (int frame = 0; frame < 300; ++frame) {
    for (const auto& o : p.frame(player_store)) {
      ++sent;
      CHECK(h.receive(o.bytes));
    }
    for (const auto& o : h.frame(host_store)) CHECK(p.receive(o.bytes));
    for (const auto& r : p.take_received()) {
      if (r.key == kMaxLife && r.after.value > r.before.value) ++raised;
    }
    // The player's game puts its own hearts back each frame.
    player_game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  }
  CHECK(sent == 0);
  CHECK(raised == 1);  // the host's value, once
  CHECK(host_game.get(kMaxLife) == 16);
}

TEST_CASE("item store: a reset that lowers the hearts holds life to the new maximum") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  constexpr FlagKey kLife{0x31ab5580u, 0};
  FakeStore game_store;
  game_store.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  game_store.values[kLife] = entry(kLife, 18, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  CHECK(store.write_exact(entry(kMaxLife, 12, proto::FlagKind::int32)));
  CHECK(game_store.get(kMaxLife) == 12);
  CHECK(game_store.get(kLife) == 12);
  // Life under the new maximum is left alone.
  game_store.values[kLife] = entry(kLife, 8, proto::FlagKind::int32);
  CHECK(store.write_exact(entry(kMaxLife, 10, proto::FlagKind::int32)));
  CHECK(game_store.get(kLife) == 8);
}

TEST_CASE("item store: a guest's load write-back never takes a floor off, the host's reset decides (#63/#76)") {
  constexpr FlagKey kFloors{0x46913e20u, 0};  // DungeonInfo.DodongoCavern.EnteredFloorBit
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game_store;
  game_store.values[kFloors] = entry(kFloors, 0b0110, proto::FlagKind::uint32);
  game_store.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  // The guest's own load, the group's floors written back: the floors it entered stay, the group's are added.
  CHECK(store.write_load_back(entry(kFloors, 0b0001, proto::FlagKind::uint32)));
  CHECK(game_store.get(kFloors) == 0b0111);
  CHECK(store.write_load_back(entry(kFloors, 0, proto::FlagKind::uint32)));
  CHECK(game_store.get(kFloors) == 0b0111);
  // Any other item still takes the exact value on a load write-back.
  CHECK(store.write_load_back(entry(kMaxLife, 12, proto::FlagKind::int32)));
  CHECK(game_store.get(kMaxLife) == 12);
  // The host's FLAG_RESET or the join snapshot: the host's save decides, floors too (docs/flags.md, "Saves").
  CHECK(store.write_exact(entry(kFloors, 0b0001, proto::FlagKind::uint32)));
  CHECK(game_store.get(kFloors) == 0b0001);
  // And the next plain write merges again (the bits rule's union).
  CHECK(store.write(entry(kFloors, 0b0100, proto::FlagKind::uint32)));
  CHECK(game_store.get(kFloors) == 0b0101);
}

TEST_CASE("flag watcher, host: two flags back with a scene loaded is no save load (doors, enter flags, death)") {
  // A door out of a room whose "enter" flags reset, a Game Over continue in
  // the same scene, a warp: Link is gone a moment, the scene stays loaded.
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  store.set(kKey0, 1);
  w.frame(store);
  w.set_loading(true);
  store.set(kDoor, 0);
  store.set(kKey0, 0);
  for (int i = 0; i < FlagWatcher::kTitleFrames + 5; ++i) w.frame(store);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  }
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher, host: the title screen with only one flag back is no save load") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  w.set_loading(true);
  w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  store.set(kDoor, 0);
  w.frame(store);
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  }
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher, host: one flag held at 0 for many frames counts once") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  w.set_loading(true);
  w.set_scene(false);
  store.set(kDoor, 0);  // one flag back, seen again every frame of the title
  for (int i = 0; i < FlagWatcher::kTitleFrames + 10; ++i) w.frame(store);
  CHECK_FALSE(w.take_save_load().has_value());
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  }
  CHECK(w.stats().host_resets == 0);
}

TEST_CASE("flag watcher, host: flags back early in the title, the title long enough later: a save load") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  store.set(kKey0, 1);
  w.frame(store);
  w.reset();  // row 360: the first load of a new connection decides (mid-session a save behind the group is kept)
  w.set_loading(true);
  w.set_scene(false);
  w.frame(store);
  store.set(kDoor, 0);  // the save is read early...
  store.set(kKey0, 0);
  w.frame(store);
  CHECK_FALSE(w.take_save_load().has_value());  // ...the title has not lasted yet
  // Nothing changes any more; the title goes on until it has lasted.
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  const auto seen = w.take_save_load();
  REQUIRE(seen.has_value());
  CHECK(seen->flags == 2);
  CHECK(seen->frames >= FlagWatcher::kTitleFrames);
  CHECK_FALSE(w.take_save_load().has_value());  // once
  w.set_scene(true);
  w.set_loading(false);
  std::vector<proto::FlagEntry> reset;
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
    }
  }
  CHECK(reset == std::vector{entry(kDoor, 0), entry(kKey0, 0)});
}

// Issue 89: a Gold Skulltula's token stayed in the other game, which counted
// it again. The token count is guarded by the Skulltulas' keys (guard_count).
namespace {

constexpr FlagKey kTokens{0x04735978u, 0};
const FlagKey kSkull = FlagKey::key64_flag(0x032f42f523be6425ull);
const FlagKey kSkull2 = FlagKey::key64_flag(0x6a8d9b2373d08fcbull);

// The game's flags with the token count, a count as ItemFlagStore makes it.
class TokenStore : public FakeStore {
 public:
  bool is_count(FlagKey key) override { return key == kTokens; }
  bool write(const proto::FlagEntry& e) override {
    if (e.kind != proto::FlagKind::count_delta) return FakeStore::write(e);
    const FlagKey key = key_of(e);
    if (!values.contains(key)) return false;
    proto::FlagEntry now = values[key];
    now.value = static_cast<std::uint32_t>(static_cast<std::int32_t>(now.value) +
                                           static_cast<std::int32_t>(e.value));
    return FakeStore::write(now);
  }
  void tokens(std::int32_t n) {
    values[kTokens] = proto::FlagEntry{kTokens, proto::FlagKind::int32, static_cast<std::uint32_t>(n)};
  }
  std::int32_t tokens() const { return static_cast<std::int32_t>(values.at(kTokens).value); }
};

TokenStore token_game() {
  TokenStore store;
  for (FlagKey k : {kChest, kDoor, kKey0, kKey1, kHearts}) store.set(k, 0);
  store.set(kSkull, 0);
  store.set(kSkull2, 0);
  store.tokens(5);
  return store;
}

SharedFlags token_shared() { return SharedFlags({kChest, kTokens}); }

proto::FlagEntry token_delta(std::int32_t n) {
  return {kTokens, proto::FlagKind::count_delta, static_cast<std::uint32_t>(n)};
}
proto::FlagEntry token_total(std::int32_t n) {
  return {kTokens, proto::FlagKind::int32, static_cast<std::uint32_t>(n)};
}

void guard(FlagWatcher& w) {
  const FlagKey sources[] = {kSkull, kSkull2};
  w.guard_count(kTokens, sources);
}

// Every entry of a frame's messages, in order.
std::vector<proto::FlagEntry> entries(const std::vector<Outgoing>& out) {
  std::vector<proto::FlagEntry> all;
  for (const auto& m : decode(out)) {
    if (const auto* s = std::get_if<proto::FlagSet>(&m)) all.insert(all.end(), s->flags.begin(), s->flags.end());
    if (const auto* s = std::get_if<proto::FlagState>(&m)) all.insert(all.end(), s->flags.begin(), s->flags.end());
  }
  return all;
}

bool has(const std::vector<proto::FlagEntry>& all, const proto::FlagEntry& e) {
  return std::find(all.begin(), all.end(), e) != all.end();
}

// Frames until the hold is over; what they sent.
std::vector<proto::FlagEntry> run_hold(FlagWatcher& w, FlagStore& store) {
  std::vector<proto::FlagEntry> all;
  for (std::uint64_t f = 0; f <= FlagWatcher::kGuardHoldFrames; ++f) {
    const auto e = entries(w.frame(store));
    all.insert(all.end(), e.begin(), e.end());
  }
  return all;
}

}  // namespace

TEST_CASE("token guard: the Skulltulas' keys are shared from the start") {
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  CHECK(w.shared().contains(kSkull));
  CHECK(w.shared().contains(kSkull2));
  CHECK(w.pickups() == 2);
}

TEST_CASE("token guard: a token taken here counts at once") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  // The pickup: the Skulltula's key and the count in the same scan.
  store.set(kSkull, 1);
  store.tokens(6);
  const auto sent = entries(w.frame(store));
  CHECK(has(sent, entry(kSkull, 1)));
  CHECK(has(sent, token_delta(1)));
  CHECK(run_hold(w, store).empty());
  CHECK(store.tokens() == 6);
  CHECK(w.stats().counts_guarded == 0);
}

TEST_CASE("token guard: the key a little after the count still counts") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  store.tokens(6);
  CHECK(w.frame(store).empty());  // held
  CHECK(w.frame(store).empty());
  store.set(kSkull, 1);
  CHECK(has(entries(w.frame(store)), token_delta(1)));
  CHECK(run_hold(w, store).empty());
  CHECK(store.tokens() == 6);
}

TEST_CASE("token guard: a token another player took, counted again here, is put back") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  // Another player took the Skulltula: its key, and the group's count 6.
  w.receive(state({entry(kSkull, 1), token_total(6)}));
  w.frame(store);
  CHECK(store.get(kSkull) == 1);
  CHECK(store.tokens() == 6);
  CHECK(w.take_written_for_others() == std::vector{kSkull});
  // The token stayed here and our Link takes it: the game counts it again
  // and sets the key it has already.
  store.tokens(7);
  CHECK(run_hold(w, store).empty());  // nothing goes out
  CHECK(store.tokens() == 6);         // and the count is the group's again
  CHECK(dropped(w, kTokens, 7, 6, DropCause::put_back));
  CHECK(w.stats().counts_guarded == 1);
  const auto told = w.take_counts_guarded();
  REQUIRE(told.size() == 1);
  CHECK(told[0].count == kTokens);
  CHECK(told[0].amount == 1);
  // Then the world sync gives the same token back (both took it): our game
  // goes to 5; that is put back up once, and nothing is sent.
  store.tokens(5);
  CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 6);
  // A real token later still counts.
  store.set(kSkull2, 1);
  store.tokens(7);
  CHECK(has(entries(w.frame(store)), token_delta(1)));
}

// Row 331 (local co-op randomizer: a Gold Skulltula token did not raise the count): a seed puts tokens in
// chests and pots, so a token comes with no Skulltula key, and the guard put it back for 5 minutes after
// another player's Skulltula.
TEST_CASE("token guard: a randomizer token from a chest after another player's Skulltula counts") {
  TokenStore store = token_game();
  const FlagKey chest = FlagKey::key64_flag(0x11223344aabbccddull);
  store.set(chest, 0);
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.set_tokens_anywhere(true);  // the seed places tokens off the Skulltulas
  CHECK(w.share_pickup(chest));
  w.frame(store);
  w.receive(state({entry(kSkull, 1), token_total(6)}));  // another player's Skulltula
  w.frame(store);
  CHECK(store.tokens() == 6);
  // Our Link opens a chest; the token comes out a few seconds later.
  store.set(chest, 1);
  CHECK(has(entries(w.frame(store)), entry(chest, 1)));
  for (int f = 0; f < 4 * 60; ++f) w.frame(store);
  store.tokens(7);
  const auto sent = run_hold(w, store);
  CHECK(sent == std::vector{token_delta(1)});
  CHECK(store.tokens() == 7);
  CHECK(w.stats().counts_guarded == 0);
}

TEST_CASE("token guard: tokens only on Skulltulas: the copy taken again after a chest is still put back") {
  // Review of 5496c12d5: with no seed (or the Skulltulas vanilla) a token comes only from a Skulltula, so a
  // pickup of ours just before does not pay a gain while another player's take is pending.
  TokenStore store = token_game();
  const FlagKey chest = FlagKey::key64_flag(0x11223344aabbccddull);
  store.set(chest, 0);
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  CHECK(w.share_pickup(chest));
  w.frame(store);
  w.receive(state({entry(kSkull, 1), token_total(6)}));  // another player's Skulltula
  w.frame(store);
  store.set(chest, 1);  // our chest (rupees)
  w.frame(store);
  for (int f = 0; f < 2 * 60; ++f) w.frame(store);
  store.tokens(7);  // the token copy that stayed here, taken again
  const auto sent = run_hold(w, store);
  CHECK_FALSE(has(sent, token_delta(1)));
  CHECK(store.tokens() == 6);
  CHECK(w.stats().counts_guarded == 1);
  // Two gains after one take and a chest: one put back, the other paid by the chest.
  store.set(kSkull2, 0);
  w.receive(state({entry(kSkull2, 1), token_total(6)}));
  w.frame(store);
  const FlagKey pot = FlagKey::key64_flag(0x5566778899aabbccull);
  store.set(pot, 0);
  CHECK(w.share_pickup(pot));
  w.frame(store);
  store.set(pot, 1);
  w.frame(store);
  store.tokens(8);
  CHECK(run_hold(w, store) == std::vector{token_delta(1)});
  CHECK(store.tokens() == 7);
  CHECK(w.stats().counts_guarded == 2);
}

TEST_CASE("token guard: one take elsewhere puts back one gain only") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  w.receive(state({entry(kSkull, 1), token_total(6)}));
  w.frame(store);
  // The copy of that token stayed here and our Link takes it: put back.
  store.tokens(7);
  CHECK(run_hold(w, store).empty());
  CHECK(store.tokens() == 6);
  CHECK(w.stats().counts_guarded == 1);
  // A minute later a token with no key we know of (a randomizer's reward): that take is used up, it counts.
  for (int f = 0; f < 60 * 60; ++f) w.frame(store);
  store.tokens(7);
  CHECK(run_hold(w, store) == std::vector{token_delta(1)});
  CHECK(store.tokens() == 7);
  CHECK(w.stats().counts_guarded == 1);
}

TEST_CASE("token guard: two gains at once after one take: one is put back, one counts") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  w.receive(state({entry(kSkull, 1), token_total(6)}));
  w.frame(store);
  store.tokens(8);
  CHECK(run_hold(w, store) == std::vector{token_delta(1)});
  CHECK(store.tokens() == 7);
  const auto told = w.take_counts_guarded();
  REQUIRE(told.size() == 1);
  CHECK(told[0].amount == 1);
}

TEST_CASE("token guard: a give-back while the gain is held cancels it") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  w.receive(state({entry(kSkull, 1), token_total(6)}));
  w.frame(store);
  store.tokens(7);
  CHECK(w.frame(store).empty());
  store.tokens(6);  // the world sync's give-back
  CHECK(run_hold(w, store).empty());
  CHECK(store.tokens() == 6);
  CHECK(w.stats().counts_guarded == 0);
}

TEST_CASE("token guard: a gain with no take anywhere is sent after the hold") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  store.tokens(6);  // the cheat window's give
  CHECK(w.frame(store).empty());
  CHECK(run_hold(w, store) == std::vector{token_delta(1)});
  CHECK(store.tokens() == 6);
}

TEST_CASE("token guard: a join snapshot's keys are no take now") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  proto::FlagSnapshot part;
  part.part = 0;
  part.part_count = 1;
  part.flags = {entry(kSkull, 1), token_total(6)};
  w.receive(part);
  w.frame(store);
  CHECK(store.get(kSkull) == 1);
  store.tokens(7);
  CHECK(run_hold(w, store) == std::vector{token_delta(1)});
}

TEST_CASE("token guard: the host's total keeps a held gain in our game") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  store.tokens(6);  // ours, held
  CHECK(w.frame(store).empty());
  w.receive(state({token_total(8)}));  // two tokens from others
  w.frame(store);
  CHECK(store.tokens() == 9);
  store.set(kSkull, 1);  // our key comes: ours counts
  CHECK(has(entries(w.frame(store)), token_delta(1)));
  CHECK(store.tokens() == 9);
}

TEST_CASE("token guard, host: a player's take, counted again by the host, is put back") {
  TokenStore store = token_game();
  FlagWatcher h(token_shared(), FlagRole::host);
  guard(h);
  h.frame(store);
  proto::FlagSet set;
  set.player_number = 2;
  set.flags = {entry(kSkull, 1), token_delta(1)};
  h.receive(set);
  CHECK(has(entries(h.frame(store)), token_total(6)));
  CHECK(store.tokens() == 6);
  // The token stayed in the host's game and its Link takes it.
  store.tokens(7);
  CHECK(h.frame(store).empty());
  // A player's own token meanwhile: the host's answer leaves the held gain out.
  set.flags = {entry(kSkull2, 1), token_delta(1)};
  h.receive(set);
  CHECK(has(entries(h.frame(store)), token_total(7)));
  CHECK(store.tokens() == 8);
  CHECK_FALSE(has(run_hold(h, store), token_total(8)));
  CHECK(store.tokens() == 7);
  CHECK(h.stats().counts_guarded == 1);
}

// Player report 33: two players took the same token at the same time, each
// game set its Skulltula's key 0 to 1 and counted it, and the group's count
// went up by 2. The host counts a token once: a player's gain for a key the
// group had already is not added, and the total is stated again.
TEST_CASE("token race, host: two players take the same token at once: counted once") {
  TokenStore store = token_game();  // 5 tokens
  FlagWatcher h(token_shared(), FlagRole::host);
  guard(h);
  h.frame(store);
  h.receive(proto::FlagSet{2, {entry(kSkull, 1), token_delta(1)}});
  CHECK(has(entries(h.frame(store)), token_total(6)));
  // Player 3 took it too, before it heard of player 2's take.
  h.receive(proto::FlagSet{3, {entry(kSkull, 1), token_delta(1)}});
  CHECK(has(entries(h.frame(store)), token_total(6)));  // stated again: 3 puts its count right
  CHECK(store.tokens() == 6);
  CHECK(h.stats().raced_gains == 1);
  const auto told = h.take_counts_guarded();
  REQUIRE(told.size() == 1);
  CHECK(told[0].amount == 1);
  // A real token of player 3's later still counts.
  h.receive(proto::FlagSet{3, {entry(kSkull2, 1), token_delta(1)}});
  CHECK(has(entries(h.frame(store)), token_total(7)));
  CHECK(store.tokens() == 7);
}

TEST_CASE("token race, host: the host and a player take the same token at once: counted once") {
  TokenStore store = token_game();
  FlagWatcher h(token_shared(), FlagRole::host);
  guard(h);
  h.frame(store);
  // The host's Link takes it: key and count in the same scan.
  store.set(kSkull, 1);
  store.tokens(6);
  CHECK(has(entries(h.frame(store)), token_total(6)));
  // The player's take of the same token comes after; the delta before the key
  // in the set, as a set may hold them.
  h.receive(proto::FlagSet{2, {token_delta(1), entry(kSkull, 1)}});
  CHECK(has(entries(h.frame(store)), token_total(6)));
  CHECK(store.tokens() == 6);
  CHECK(h.stats().raced_gains == 1);
}

TEST_CASE("token race, host: the player's key a frame before its gain still counts once") {
  TokenStore store = token_game();
  FlagWatcher h(token_shared(), FlagRole::host);
  guard(h);
  h.frame(store);
  h.receive(proto::FlagSet{2, {entry(kSkull, 1), token_delta(1)}});
  h.frame(store);
  h.receive(proto::FlagSet{3, {entry(kSkull, 1)}});
  h.frame(store);
  h.receive(proto::FlagSet{3, {token_delta(1)}});
  h.frame(store);
  CHECK(store.tokens() == 6);
  // A raced key drops one gain only, and only for a while: a later gain of
  // player 3's with no key (a randomizer's token from a chest) counts.
  h.receive(proto::FlagSet{3, {entry(kSkull, 1)}});
  for (std::uint64_t f = 0; f <= FlagWatcher::kRaceFrames; ++f) h.frame(store);
  h.receive(proto::FlagSet{3, {token_delta(1)}});
  h.frame(store);
  CHECK(store.tokens() == 7);
  CHECK(h.stats().raced_gains == 1);
}

TEST_CASE("game ticks: calls become 1/60 s of the clock (issue 106)") {
  coop::host::GameTicks none;
  CHECK(none.step() == 1);  // no clock: one call is one frame
  CHECK(none.step() == 1);

  std::uint64_t now = 1'000'000;
  // `calls` intervals: calls + 1 calls span one second; the first is 1 tick.
  auto run = [&](std::uint64_t every_us, int calls) {
    coop::host::GameTicks t;
    t.set_clock([&] { return now; });
    unsigned sum = 0;
    for (int i = 0; i <= calls; ++i) {
      sum += t.step();
      now += every_us;
    }
    return sum;
  };
  const unsigned at165 = run(6'061, 165);  // one second of high refresh
  CHECK(at165 >= 59);
  CHECK(at165 <= 62);
  const unsigned at60 = run(16'667, 60);
  CHECK(at60 >= 59);
  CHECK(at60 <= 62);
  const unsigned at30 = run(33'333, 30);
  CHECK(at30 >= 59);
  CHECK(at30 <= 62);

  coop::host::GameTicks t;
  t.set_clock([&] { return now; });
  t.step();
  now += 3'000'000;  // a 3 s stall counts as a few frames, as one call did
  CHECK(t.step() == coop::host::GameTicks::kMaxStep);
}

TEST_CASE("flag watcher: the settle lasts 2 s at 165 presents a second, not 0.73 s (issue 106)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  std::uint64_t now = 5'000'000;
  w.set_clock([&] { return now; });
  w.set_loading(true);
  w.frame(store);
  now += 6'061;
  w.set_loading(false);
  const std::uint64_t loaded = now;
  while (w.settling() && now - loaded < 5'000'000) {
    w.frame(store);
    now += 6'061;
  }
  const std::uint64_t settle = now - loaded;
  CHECK(settle >= 1'950'000);
  CHECK(settle <= 2'100'000);
}

// Issue 195: our Link opened again a chest another player had opened (it is
// shown open here, but its AI lets it open). Its content counted once for the
// group already, so this game's next count gain is put back, not sent.
TEST_CASE("doubled chest: the next count gain is put back, not sent") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.frame(store);
  w.expect_doubled_gain();
  store.tokens(6);
  const auto sent = entries(w.frame(store));
  CHECK_FALSE(has(sent, token_delta(1)));
  CHECK(store.tokens() == 5);
  CHECK(dropped(w, kTokens, 6, 5, DropCause::put_back));
  CHECK(w.stats().doubled_gains == 1);
  const auto guarded = w.take_counts_guarded();
  REQUIRE(guarded.size() == 1);
  CHECK(guarded[0].count == kTokens);
  CHECK(guarded[0].amount == 1);
  // Only one: the next gain is ours and counts.
  CHECK(entries(w.frame(store)).empty());
  store.tokens(6);
  CHECK(has(entries(w.frame(store)), token_delta(1)));
  CHECK(store.tokens() == 6);
}

TEST_CASE("doubled chest: unused, it lapses, and a drop is never taken back") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.frame(store);
  w.expect_doubled_gain();
  store.tokens(4);  // spent one: sent as ever
  CHECK(has(entries(w.frame(store)), token_delta(-1)));
  CHECK(dropped(w, kTokens, 5, 4, DropCause::spend));
  for (std::uint64_t f = 0; f <= FlagWatcher::kDoubledGainFrames; ++f) w.frame(store);
  store.tokens(5);  // a gain after the window: counts
  CHECK(has(entries(w.frame(store)), token_delta(1)));
  CHECK(store.tokens() == 5);
  CHECK(w.stats().doubled_gains == 0);
}

TEST_CASE("doubled chest: the host takes it back too and sends no total") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  w.frame(store);
  w.expect_doubled_gain();
  store.tokens(6);
  CHECK_FALSE(has(entries(w.frame(store)), token_total(6)));
  CHECK(store.tokens() == 5);
  CHECK(w.stats().doubled_gains == 1);
}

TEST_CASE("doubled chest: a guarded count (tokens, never in a chest) is left to its guard") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  guard(w);
  w.frame(store);
  w.expect_doubled_gain();
  store.set(kSkull, 1);  // a token taken here: its own key and the count
  store.tokens(6);
  CHECK(has(entries(w.frame(store)), token_delta(1)));
  CHECK(store.tokens() == 6);
  CHECK(w.stats().doubled_gains == 0);
}

TEST_CASE("doubled chest: once its get scene ends, a key counts again") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.frame(store);
  w.expect_doubled_gain();
  w.frame(store);
  w.end_doubled_gain();  // a map chest: no count in its scene
  store.tokens(6);       // a real key just after
  CHECK(has(entries(w.frame(store)), token_delta(1)));
  CHECK(store.tokens() == 6);
  CHECK(w.stats().doubled_gains == 0);
}

TEST_CASE("flag watcher, host: a busy count delta is added later, summed, and the other answers still go") {
  TokenStore store = token_game();  // 5 tokens
  FlagWatcher w(token_shared(), FlagRole::host);
  w.frame(store);
  store.no_room.insert(kTokens);
  CHECK(w.receive(proto::FlagSet{2, {entry(kChest, 1), token_delta(2)}}));
  // The Bool's answer goes out; no delta in it (a FLAG_STATE cannot carry one).
  CHECK(entries(w.frame(store)) == std::vector{entry(kChest, 1)});
  CHECK(w.receive(proto::FlagSet{3, {token_delta(3)}}));
  CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 5);
  store.no_room.clear();
  // Both gains, added once, and the new total stated.
  CHECK(entries(w.frame(store)) == std::vector{token_total(10)});
  CHECK(store.tokens() == 10);
  CHECK(w.frame(store).empty());
  CHECK(w.stats().entries_unsent == 0);
}

// Boss cutscenes (one heart container for all): A (the host here) takes the
// container, 12 -> 16; B's game then picks up the same container, still on
// its screen, before it went away there. B's rise past the cap is put back
// and never sent: the host and A stay at 16, B too.
TEST_CASE("flag watcher: a second pickup of a boss's heart container never raises the group (cap_max)") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore host_game, player_game;
  host_game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  player_game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  ItemFlagStore host_store(host_game), player_store(player_game);
  FlagWatcher h(SharedFlags({kMaxLife}), FlagRole::host);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  h.frame(host_store);
  p.frame(player_store);
  auto exchange = [&](int frames) {
    for (int i = 0; i < frames; ++i) {
      for (const auto& o : p.frame(player_store)) CHECK(h.receive(o.bytes));
      for (const auto& o : h.frame(host_store)) CHECK(p.receive(o.bytes));
    }
  };
  // Both games cap at "the max when the boss died + one container".
  h.cap_max(kMaxLife, 16);
  p.cap_max(kMaxLife, 16);
  SUBCASE("B's pickup after A's value came") {
    host_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);  // A's pickup
    exchange(3);
    CHECK(player_game.get(kMaxLife) == 16u);
    player_game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // B's late pickup
    exchange(5);
    CHECK(dropped(p, kMaxLife, 20, 16, DropCause::put_back));
  }
  SUBCASE("B's pickup before A's value came") {
    host_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
    player_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);  // the race: both +1
    exchange(1);
    player_game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // and once more
    exchange(5);
  }
  CHECK(host_game.get(kMaxLife) == 16u);
  CHECK(player_game.get(kMaxLife) == 16u);
  CHECK(p.stats().max_caps_kept == 1);
  // Without the cap (we left the boss's area) a rise of our own goes out again.
  p.clear_max_cap(kMaxLife);
  player_game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  exchange(3);
  CHECK(host_game.get(kMaxLife) == 20u);
}

TEST_CASE("flag watcher: a capped rise whose put-back fails is still never sent, and is tried again") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore host_game, player_game;
  host_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  player_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore host_store(host_game), player_store(player_game);
  FlagWatcher h(SharedFlags({kMaxLife}), FlagRole::host);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  h.frame(host_store);
  p.frame(player_store);
  p.cap_max(kMaxLife, 16);
  player_game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // a second pickup
  player_game.unwritable.insert(kMaxLife);                                     // and the game takes no write
  for (int i = 0; i < 3; ++i) {
    for (const auto& o : p.frame(player_store)) CHECK(h.receive(o.bytes));
    for (const auto& o : h.frame(host_store)) CHECK(p.receive(o.bytes));
  }
  CHECK(host_game.get(kMaxLife) == 16u);
  CHECK(p.stats().write_failures >= 3);
  CHECK(p.stats().max_caps_kept == 0);
  // The game takes writes again: put back on the next frame, still nothing sent.
  player_game.unwritable.clear();
  CHECK(p.frame(player_store).empty());
  CHECK(player_game.get(kMaxLife) == 16u);
  CHECK(p.stats().max_caps_kept == 1);
  CHECK(host_game.get(kMaxLife) == 16u);
}

// map-get review (822e9828): a rise past the cap from below it is put back to the CAP, and that put-back
// value is what the watcher has seen: the next frame sends nothing (seeing the old value made it send
// the rise to the cap).
TEST_CASE("flag watcher: a capped rise from below the cap puts the cap back and sends nothing after") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  p.frame(store);
  p.cap_max(kMaxLife, 16);
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // two containers at once
  CHECK(entries(p.frame(store)).empty());
  CHECK(game.get(kMaxLife) == 16u);
  CHECK(p.stats().max_caps_kept == 1);
  for (int i = 0; i < 3; ++i) CHECK(entries(p.frame(store)).empty());  // the cap is not a rise of ours
  CHECK(p.stats().max_caps_kept == 1);
}

// Row 181 (Geno, Phantom Ganon): player 2 took the boss's container again after player 1's had raised everyone.
// Link's Life component kept the higher max and wrote it back into MaxLife on every frame; each put-back was undone
// at once and put back again, with no end (a successful put-back reset the tries), so the item get waited on the
// hearts with the heart-increase sound playing every pass. Now the put-back is a cap hold the object walk lowers
// the component to (held_lower), and the game keeps it.
TEST_CASE("flag watcher: a capped rise the game writes back is a cap hold its live copy is lowered to (row 181)") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);  // player 1's container came: 16
  ItemFlagStore store(game);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  p.frame(store);
  CHECK_FALSE(p.held_lower(kMaxLife));  // no cap, no hold: co-op idle and plain play never lower anything
  p.cap_max(kMaxLife, 16);
  CHECK_FALSE(p.held_lower(kMaxLife));  // a cap alone holds nothing
  // The second pickup: the Life component writes 20 back for a few frames before the walk lowers it.
  for (int i = 0; i < 5; ++i) {
    game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
    CHECK(entries(p.frame(store)).empty());
    CHECK(game.get(kMaxLife) == 16u);
    CHECK(p.held_lower(kMaxLife) == 16);
  }
  CHECK(p.stats().max_caps_kept == 5);
  // The walk lowered the component: the game keeps 16, and the hold ends after kResetQuietFrames.
  for (int i = 0; i < FlagWatcher::kResetQuietFrames; ++i) {
    CHECK(p.held_lower(kMaxLife) == 16);
    CHECK(entries(p.frame(store)).empty());
  }
  CHECK_FALSE(p.held_lower(kMaxLife));
  CHECK(p.stats().max_caps_kept == 5);
  CHECK(p.stats().max_caps_left == 0);
  CHECK(game.get(kMaxLife) == 16u);
}

TEST_CASE("flag watcher: a capped rise undone kMaxCapTries times is left to the game, never sent, nothing fought") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  p.frame(store);
  p.cap_max(kMaxLife, 16);
  // No walk lowers the component (its life not read): the game writes 20 back on every frame.
  for (int i = 0; i < FlagWatcher::kMaxCapTries; ++i) {
    game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
    CHECK(entries(p.frame(store)).empty());
    CHECK(game.get(kMaxLife) == 16u);
  }
  CHECK(p.stats().max_caps_kept == static_cast<std::uint64_t>(FlagWatcher::kMaxCapTries));
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  CHECK(entries(p.frame(store)).empty());  // left: not put back, not sent
  CHECK(game.get(kMaxLife) == 20u);
  CHECK(p.stats().max_caps_left == 1);
  CHECK_FALSE(p.held_lower(kMaxLife));  // the walk does not fight the game either
  for (int i = 0; i < 5; ++i) CHECK(entries(p.frame(store)).empty());
  CHECK(game.get(kMaxLife) == 20u);
  CHECK(p.stats().max_caps_kept == static_cast<std::uint64_t>(FlagWatcher::kMaxCapTries));
}

TEST_CASE("flag watcher: a cap hold ends when the group's raise comes, the cap rises past it or goes") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore host_game, player_game;
  host_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  player_game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore host_store(host_game), player_store(player_game);
  FlagWatcher h(SharedFlags({kMaxLife}), FlagRole::host);
  FlagWatcher p(SharedFlags({kMaxLife}), FlagRole::player);
  h.frame(host_store);
  p.frame(player_store);
  auto exchange = [&](int frames) {
    for (int i = 0; i < frames; ++i) {
      for (const auto& o : p.frame(player_store)) CHECK(h.receive(o.bytes));
      for (const auto& o : h.frame(host_store)) CHECK(p.receive(o.bytes));
    }
  };
  auto second_pickup = [&] {
    p.cap_max(kMaxLife, 16);
    player_game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
    exchange(1);
    REQUIRE(player_game.get(kMaxLife) == 16u);
    REQUIRE(p.held_lower(kMaxLife) == 16);
  };
  SUBCASE("the group's raise (a heart piece's container elsewhere) is written and not lowered") {
    second_pickup();
    host_game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // the host's own, outside the area
    exchange(2);
    CHECK(player_game.get(kMaxLife) == 20u);
    CHECK_FALSE(p.held_lower(kMaxLife));
  }
  SUBCASE("the server's answer raises the cap past the hold") {
    second_pickup();
    p.cap_max(kMaxLife, 16);  // the same cap again (every tick): the hold stays
    CHECK(p.held_lower(kMaxLife) == 16);
    p.cap_max(kMaxLife, 20);
    CHECK_FALSE(p.held_lower(kMaxLife));
  }
  SUBCASE("we left the boss's area") {
    second_pickup();
    p.clear_max_cap(kMaxLife);
    CHECK_FALSE(p.held_lower(kMaxLife));
  }
  SUBCASE("the host's older save: its reset hold is the one named") {
    second_pickup();
    CHECK(p.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 12, proto::FlagKind::int32)}}}));
    p.frame(player_store);
    CHECK(player_game.get(kMaxLife) == 12u);
    CHECK(p.held_lower(kMaxLife) == 12);
  }
  SUBCASE("the session ends") {
    second_pickup();
    p.reset();
    CHECK_FALSE(p.held_lower(kMaxLife));
  }
}

// map-get review (822e9828): after a doubled chest's gain is put back, the watcher has seen the put-back
// value, so the frames after send nothing and take nothing back again.
TEST_CASE("doubled chest: after the put-back, the next frames send nothing") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.frame(store);
  w.expect_doubled_gain();
  store.tokens(7);  // +2 in one frame
  CHECK(entries(w.frame(store)).empty());
  CHECK(store.tokens() == 5);
  for (int i = 0; i < 3; ++i) CHECK(entries(w.frame(store)).empty());
  CHECK(w.stats().doubled_gains == 1);
  CHECK(store.tokens() == 5);
}

namespace {

// Every FLAG_SET and FLAG_STATE entry the next `frames` frames send.
std::vector<proto::FlagEntry> sent(FlagWatcher& w, FakeStore& store, int frames) {
  std::vector<proto::FlagEntry> out;
  for (int i = 0; i < frames; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* s = std::get_if<proto::FlagSet>(&m)) out.insert(out.end(), s->flags.begin(), s->flags.end());
      if (const auto* s = std::get_if<proto::FlagState>(&m)) out.insert(out.end(), s->flags.begin(), s->flags.end());
    }
  }
  return out;
}

}  // namespace

TEST_CASE("flag watcher: a down-only Bool at 0 here takes no 1 from the group, and our 0 goes out (issue 84)") {
  // Mido's blocker: the game only ever lowers it. A group's 1 (host's state,
  // its save load, a join snapshot) must not shut the path again here.
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  CHECK(w.share_down_only(kDoor));
  CHECK_FALSE(w.share_down_only(kDoor));
  w.frame(store);

  CHECK(w.receive(state({entry(kDoor, 1), entry(kChest, 1)})));
  auto out = sent(w, store, 3);
  CHECK(store.get(kDoor) == 0);
  CHECK(store.get(kChest) == 1);  // other flags as before
  CHECK(has(out, entry(kDoor, 0)));
  CHECK(w.stats().down_only_kept >= 1);

  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 1)}}}));
  sent(w, store, 3);
  CHECK(store.get(kDoor) == 0);

  w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 1)}});
  sent(w, store, 3);
  CHECK(store.get(kDoor) == 0);
}

TEST_CASE("flag watcher: a down-only Bool still goes down from the group (issue 84)") {
  FakeStore store = game();
  store.set(kDoor, 1);
  FlagWatcher w(shared(), FlagRole::player);
  w.share_down_only(kDoor);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 0)})));
  sent(w, store, 2);
  CHECK(store.get(kDoor) == 0);
  CHECK(w.stats().down_only_kept == 0);
}

TEST_CASE("flag watcher: a host at 0 answers a player's 1 of a down-only Bool with 0 (issue 84)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.share_down_only(kDoor);
  w.frame(store);
  CHECK(w.receive(proto::FlagSet{2, {entry(kDoor, 1)}}));
  const auto out = sent(w, store, 2);
  CHECK(store.get(kDoor) == 0);
  CHECK(has(out, entry(kDoor, 0)));
  CHECK_FALSE(has(out, entry(kDoor, 1)));
}

TEST_CASE("flag watcher: an up-only Bool at 1 here takes no 0 from the group, and our 1 goes out (issue 84)") {
  // The Deku Tree's mouth: the game only ever opens it. A group's 0 (host's
  // state, its save load, a join snapshot) must not shut it again here.
  FakeStore store = game();
  store.set(kDoor, 1);
  FlagWatcher w(shared(), FlagRole::player);
  CHECK(w.share_up_only(kDoor));
  CHECK_FALSE(w.share_up_only(kDoor));
  CHECK_FALSE(w.share_down_only(kDoor));  // one way only
  w.frame(store);

  CHECK(w.receive(state({entry(kDoor, 0), entry(kChest, 1)})));
  auto out = sent(w, store, 3);
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kChest) == 1);  // other flags as before
  CHECK(has(out, entry(kDoor, 1)));
  CHECK(w.stats().up_only_kept >= 1);
  CHECK(w.stats().down_only_kept == 0);

  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 0)}}}));
  sent(w, store, 3);
  CHECK(store.get(kDoor) == 1);

  w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 0)}});
  sent(w, store, 3);
  CHECK(store.get(kDoor) == 1);
}

TEST_CASE("flag watcher: an up-only Bool still goes up from the group (issue 84)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.share_up_only(kDoor);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  sent(w, store, 2);
  CHECK(store.get(kDoor) == 1);
  CHECK(w.stats().up_only_kept == 0);
}

TEST_CASE("flag watcher: an up-only gate from the host's save load reaches a guest at the title and stays through its own load (issue 61)") {
  // The final 0.11.2 smoke's order (quest-flags, 20261115-143129): the guest joins at the
  // title (the join snapshot has the host's title 0), the host loads a save with Zora's
  // waterfall open (FLAG_RESET 1), then the guest loads its own save, which has it shut.
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  REQUIRE(w.share_up_only(kDoor));
  w.set_loading(true);
  w.set_scene(false);
  w.frame(store);
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 0), entry(kChest, 0), entry(kKey0, 0)}}));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);

  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kDoor, 1), entry(kChest, 1), entry(kKey0, 1)}}}));
  CHECK(only_ack(w.frame(store)));
  CHECK(store.get(kDoor) == 1);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) CHECK(w.frame(store).empty());

  // The guest's own save (a test's own-save guest): none of the three.
  store.set(kDoor, 0);
  store.set(kChest, 0);
  store.set(kKey0, 0);
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);  // the group's 1 back at once
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kChest) == 1);
  CHECK(w.stats().up_only_kept == 0);
  // Later frames leave it open and send nothing.
  for (int i = 0; i < 10; ++i) CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);
}

TEST_CASE("flag watcher: an up-only gate the guest's load alone shuts again is put back (issue 61)") {
  // Only the gate goes back to 0 (one flag back: no sign of a save load): the
  // load's older value is still not the group's.
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.share_up_only(kDoor);
  w.frame(store);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  w.frame(store);
  REQUIRE(store.get(kDoor) == 1);
  w.set_loading(true);
  w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  store.set(kDoor, 0);
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);
}

TEST_CASE("flag watcher, host: an up-only gate goes out live and in the host's save-load reset (issue 61)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.share_up_only(kDoor);
  w.frame(store);
  // Zelda's Lullaby at the falls: the game sets the gate.
  store.set(kDoor, 1);
  CHECK(only<proto::FlagState>(w.frame(store)) == std::vector{entry(kDoor, 1)});

  // Back to the title, then a save with the gate open loads (the title's
  // defaults had it 0; two other flags going back are the sign of a load).
  store.set(kDoor, 0);
  store.set(kChest, 1);
  store.set(kKey0, 1);
  w.frame(store);
  w.set_loading(true);
  w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  store.set(kChest, 0);
  store.set(kKey0, 0);
  store.set(kDoor, 1);
  CHECK(w.frame(store).empty());
  w.set_scene(true);
  w.set_loading(false);
  std::vector<proto::FlagEntry> reset;
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
    }
  }
  CHECK(std::find(reset.begin(), reset.end(), entry(kDoor, 1)) != reset.end());
  CHECK(w.stats().host_resets == 1);
}

TEST_CASE("flag watcher: a host at 1 answers a player's 0 of an up-only Bool with 1 (issue 84)") {
  FakeStore store = game();
  store.set(kDoor, 1);
  FlagWatcher w(shared(), FlagRole::host);
  w.share_up_only(kDoor);
  w.frame(store);
  CHECK(w.receive(proto::FlagSet{2, {entry(kDoor, 0)}}));
  const auto out = sent(w, store, 2);
  CHECK(store.get(kDoor) == 1);
  CHECK(has(out, entry(kDoor, 1)));
  CHECK_FALSE(has(out, entry(kDoor, 0)));
}

TEST_CASE("flag watcher: a down-only Bool cannot also be up-only (issue 84)") {
  FlagWatcher w(shared(), FlagRole::player);
  CHECK(w.share_down_only(kDoor));
  CHECK_FALSE(w.share_up_only(kDoor));
}

namespace {

// One dungeon's rows of the item list (docs/items.md, "Dungeon items").
struct DungeonRow {
  std::string name;  // "DungeonInfo.ForestTemple"
  FlagKey keys, boss_key, map, compass;
};

std::vector<DungeonRow> dungeon_rows() {
  constexpr std::string_view kStart = "DungeonInfo.", kKeys = ".SmallKeyNum";
  const auto row = [](const std::string& name) {
    for (const ItemFlag& item : item_flags()) {
      if (item.name == name) return FlagKey{item.hash, 0};
    }
    FAIL("no item " << name);
    return FlagKey{0u, 0};
  };
  std::vector<DungeonRow> rows;
  for (const ItemFlag& item : item_flags()) {
    if (!item.name.starts_with(kStart) || !item.name.ends_with(kKeys)) continue;
    const std::string d(item.name.substr(0, item.name.size() - kKeys.size()));
    rows.push_back({d, FlagKey{item.hash, 0}, row(d + ".IsGetBossKey"), row(d + ".IsGetMap"), row(d + ".IsGetCompass")});
  }
  return rows;
}

// A host's game and a guest's, each with the item rules, in one session.
struct TwoGames {
  FakeStore host_game, guest_game;
  ItemFlagStore host_store{host_game}, guest_store{guest_game};
  FlagWatcher host, guest;
  DungeonRow r;

  explicit TwoGames(const DungeonRow& row)
      : host(SharedFlags({row.keys, row.boss_key, row.map, row.compass}), FlagRole::host),
        guest(SharedFlags({row.keys, row.boss_key, row.map, row.compass}), FlagRole::player),
        r(row) {
    for (FakeStore* s : {&host_game, &guest_game}) {
      s->values[r.keys] = entry(r.keys, 0, proto::FlagKind::int32);
      for (FlagKey k : {r.boss_key, r.map, r.compass}) s->set(k, 0);
    }
    host.set_native_loads(true);
    guest.set_native_loads(true);
    host.frame(host_store);
    guest.frame(guest_store);
  }
  void keys(FakeStore& game, int n) {
    game.values[r.keys] = entry(r.keys, static_cast<std::uint32_t>(n), proto::FlagKind::int32);
  }
  int keys(const FakeStore& game) const { return static_cast<int>(game.get(r.keys)); }
  // Frames of both games, every message handed to the other one.
  void run(int frames = 4) {
    for (int i = 0; i < frames; ++i) {
      for (const auto& o : guest.frame(guest_store)) CHECK(host.receive(o.bytes));
      for (const auto& o : host.frame(host_store)) {
        if (own_change(o)) continue;
        CHECK(guest.receive(o.bytes));
      }
    }
  }
  // The host's own count change (a FLAG_SET): for its client, which numbers it for the server; never a guest's.
  static bool own_change(const coop::host::Outgoing& o) {
    proto::Message m;
    REQUIRE(proto::decode(o.bytes, m) == proto::Error::none);
    return std::holds_alternative<proto::FlagSet>(m);
  }
};

}  // namespace

TEST_CASE("dungeon items: every dungeon's rows are shared: keys as a count, boss key, map and compass owned once") {
  const auto rows = dungeon_rows();
  CHECK(rows.size() == 14);
  for (const DungeonRow& r : rows) {
    CAPTURE(r.name);
    const ItemFlag* keys = find_item(r.keys.hash);
    REQUIRE(keys != nullptr);
    CHECK(keys->on);
    CHECK(keys->rule == ItemRule::count);
    CHECK(keys->kind == proto::FlagKind::int32);
    for (FlagKey k : {r.boss_key, r.map, r.compass}) {
      const ItemFlag* item = find_item(k.hash);
      REQUIRE(item != nullptr);
      CHECK(item->on);
      CHECK(item->rule == ItemRule::any);
      CHECK(item->kind == proto::FlagKind::boolean);
    }
  }
}

TEST_CASE("dungeon items: a key found or used in one game is found or used in every game, in every dungeon (row 106)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.guest_game, 1);  // the guest opens a key chest
    t.run();
    CHECK(t.keys(t.host_game) == 1);
    CHECK(t.keys(t.guest_game) == 1);
    t.keys(t.host_game, 3);  // the host finds two
    t.run();
    CHECK(t.keys(t.guest_game) == 3);
    t.keys(t.guest_game, 2);  // the guest uses one on a door
    t.run();
    CHECK(t.keys(t.host_game) == 2);
    t.keys(t.host_game, 1);  // the host uses one
    t.run();
    CHECK(t.keys(t.guest_game) == 1);
    // In the same frame: the guest finds one, the host uses one. One group count, no key lost or made.
    t.keys(t.guest_game, 2);
    t.keys(t.host_game, 0);
    t.run();
    CHECK(t.keys(t.host_game) == 1);
    CHECK(t.keys(t.guest_game) == 1);
    // The boss key, map and compass: owned by all once one game has them, either way.
    t.guest_game.set(r.boss_key, 1);
    t.host_game.set(r.map, 1);
    t.guest_game.set(r.compass, 1);
    t.run();
    for (FlagKey k : {r.boss_key, r.map, r.compass}) {
      CHECK(t.host_game.get(k) == 1);
      CHECK(t.guest_game.get(k) == 1);
    }
    CHECK(t.keys(t.host_game) == 1);  // nothing of it touched the count
    CHECK(t.keys(t.guest_game) == 1);
  }
}

TEST_CASE("dungeon items: a guest's own save load takes the group's keys and dungeon items, then its play counts again (rows 106/107)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 2);
    t.host_game.set(r.boss_key, 1);
    t.host_game.set(r.map, 1);
    t.host_game.set(r.compass, 1);
    t.run();
    REQUIRE(t.keys(t.guest_game) == 2);
    REQUIRE(t.guest_game.get(r.boss_key) == 1);
    // The guest loads a file of its own: other key count, no dungeon items (the game's load nodes say so).
    t.guest.note_save_load_start();
    t.keys(t.guest_game, 5);
    for (FlagKey k : {r.boss_key, r.map, r.compass}) t.guest_game.set(k, 0);
    t.run(1);
    t.guest.note_save_loaded();
    t.run(FlagWatcher::kSettleFrames + 4);
    CHECK_FALSE(t.guest.settling());
    CHECK(t.keys(t.guest_game) == 2);  // the group's count, not the file's
    CHECK(t.keys(t.host_game) == 2);   // and the file's never reached the group
    for (FlagKey k : {r.boss_key, r.map, r.compass}) {
      CHECK(t.guest_game.get(k) == 1);
      CHECK(t.host_game.get(k) == 1);
    }
    // After the load the guest's play counts as before: a key found, then used.
    t.keys(t.guest_game, 3);
    t.run();
    CHECK(t.keys(t.host_game) == 3);
    t.keys(t.guest_game, 2);
    t.run();
    CHECK(t.keys(t.host_game) == 2);
    CHECK(t.keys(t.guest_game) == 2);
  }
}

TEST_CASE("dungeon items: the host's save load gives every game that save's keys and dungeon items, lower too (row 107)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 3);
    for (FlagKey k : {r.boss_key, r.map, r.compass}) t.host_game.set(k, 1);
    t.run();
    REQUIRE(t.keys(t.guest_game) == 3);
    REQUIRE(t.guest_game.get(r.compass) == 1);
    // The host loads another file: one key, the map only (row 360: the first load of a new connection, so the
    // host's file decides; mid-session a save behind the group keeps the group's progress).
    t.host.reset();
    t.host.note_save_load_start();
    t.keys(t.host_game, 1);
    t.host_game.set(r.boss_key, 0);
    t.host_game.set(r.compass, 0);
    t.run(1);
    t.host.note_save_loaded();
    t.run(FlagWatcher::kSettleFrames + 4);
    CHECK_FALSE(t.host.settling());
    CHECK(t.host.stats().host_resets == 1);
    CHECK(t.keys(t.host_game) == 1);  // the host's file is the truth: nothing of the old one put back
    CHECK(t.host_game.get(r.boss_key) == 0);
    CHECK(t.host_game.get(r.compass) == 0);
    CHECK(t.keys(t.guest_game) == 1);
    CHECK(t.guest_game.get(r.boss_key) == 0);
    CHECK(t.guest_game.get(r.compass) == 0);
    CHECK(t.guest_game.get(r.map) == 1);
    for (const FlagWatcher* w : {&t.host, &t.guest}) {
      CHECK(dropped(*w, r.keys, 3, 1, DropCause::host_load));
      CHECK(dropped(*w, r.boss_key, 1, 0, DropCause::host_load));
      CHECK(dropped(*w, r.compass, 1, 0, DropCause::host_load));
      CHECK_FALSE(dropped(*w, r.map, 1, 0, DropCause::host_load));
    }
    // Play goes on from that file in both games.
    t.keys(t.guest_game, 0);  // the guest uses the key
    t.guest_game.set(r.boss_key, 1);
    t.run();
    CHECK(t.keys(t.host_game) == 0);
    CHECK(dropped(t.host, r.keys, 1, 0, DropCause::spend));
    CHECK(dropped(t.guest, r.keys, 1, 0, DropCause::spend));
    CHECK(no_drop_without_cause(t.host));
    CHECK(no_drop_without_cause(t.guest));
    CHECK(t.host_game.get(r.boss_key) == 1);
  }
}

// Rows 106/107 (dungeon-items-next): a join snapshot whose last part never comes held a guest's game for as long
// as the connection lasted: none of its own changes sent, no FLAG_STATE written, nothing logged.
TEST_CASE("flag watcher: a join snapshot whose last part never comes is dropped after kHoldMaxFrames") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.receive(proto::FlagSnapshot{0, 2, {entry(kChest, 1)}});
  CHECK(w.frame(store).empty());
  CHECK(w.holding());
  store.set(kKey0, 1);              // our own change while held
  w.receive(state({entry(kDoor, 1)}));  // another game's change while held
  for (std::uint64_t i = 1; i < FlagWatcher::kHoldMaxFrames; ++i) {
    CHECK(w.frame(store).empty());
  }
  CHECK(w.holding());
  CHECK(w.stats().holding_frames >= FlagWatcher::kHoldMaxFrames - 1);
  CHECK(w.holding_for() >= FlagWatcher::kHoldMaxFrames - 1);
  CHECK(store.get(kDoor) == 0);     // held, not written
  CHECK(w.stats().hold_timeouts == 0);

  // Past the limit: dropped, the state written, our change sent; the unfinished snapshot is not written.
  std::vector<Outgoing> out;
  for (int i = 0; i < 3 && out.empty(); ++i) out = w.frame(store);
  CHECK_FALSE(w.holding());
  CHECK(w.holding_for() == 0);
  CHECK(w.stats().hold_timeouts == 1);
  CHECK(w.stats().bad_snapshots == 1);
  CHECK(w.take_hold_timeout());
  CHECK_FALSE(w.take_hold_timeout());
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kChest) == 0);
  CHECK(only<proto::FlagSet>(out) == std::vector{entry(kKey0, 1)});

  // A whole snapshot after it is taken as usual.
  w.receive(proto::FlagSnapshot{0, 1, {entry(kChest, 1)}});
  w.frame(store);
  CHECK_FALSE(w.holding());
  CHECK(store.get(kChest) == 1);
  CHECK(w.stats().hold_timeouts == 1);
}

TEST_CASE("flag watcher: a snapshot that finishes in time is not dropped") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.receive(proto::FlagSnapshot{0, 2, {entry(kChest, 1)}});
  for (std::uint64_t i = 0; i + 2 < FlagWatcher::kHoldMaxFrames; ++i) w.frame(store);
  CHECK(w.holding());
  w.receive(proto::FlagSnapshot{1, 2, {entry(kDoor, 1)}});
  w.frame(store);
  CHECK_FALSE(w.holding());
  CHECK(store.get(kChest) == 1);
  CHECK(store.get(kDoor) == 1);
  CHECK(w.stats().hold_timeouts == 0);
  CHECK(w.stats().bad_snapshots == 0);
  CHECK_FALSE(w.take_hold_timeout());
}

TEST_CASE("flag watcher: more FLAG_STATEs than kHeldStatesMax while holding drop the snapshot at once") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.receive(proto::FlagSnapshot{0, 2, {}});
  w.frame(store);
  for (std::size_t i = 0; i < FlagWatcher::kHeldStatesMax; ++i) {
    w.receive(state({entry(kDoor, static_cast<std::uint32_t>(i % 2))}));
  }
  w.frame(store);
  CHECK(w.holding());  // full, not past it
  CHECK(store.get(kDoor) == 0);
  w.receive(state({entry(kDoor, 1)}));
  w.frame(store);
  CHECK_FALSE(w.holding());
  CHECK(w.stats().hold_timeouts == 1);
  CHECK(store.get(kDoor) == 1);  // every held state, in order, then the newest
}

TEST_CASE("flag watcher: time in a load window is counted, and how long the open one has lasted") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  CHECK(w.window_for() == 0);
  w.set_loading(true);
  for (int i = 0; i < 10; ++i) w.frame(store);
  CHECK(w.window_for() >= 9);
  CHECK(w.stats().window_frames >= 10);
  w.set_loading(false);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) w.frame(store);
  CHECK(w.window_for() == 0);
}

TEST_CASE("dungeon items: a guest held by an unfinished join snapshot sends its key after the limit, every dungeon (rows 106/107)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 2);
    t.run();
    REQUIRE(t.keys(t.guest_game) == 2);
    t.guest.receive(proto::FlagSnapshot{0, 2, {}});
    t.keys(t.guest_game, 3);   // the guest opens a key chest while held
    t.keys(t.host_game, 1);    // the host uses a key meanwhile
    t.run(2);
    CHECK(t.keys(t.host_game) == 1);   // nothing of the guest's arrived
    CHECK(t.guest.holding());
    t.run(static_cast<int>(FlagWatcher::kHoldMaxFrames) + 4);
    CHECK_FALSE(t.guest.holding());
    // One group count: 2, the guest's +1 and the host's -1, in both games.
    CHECK(t.keys(t.host_game) == 2);
    CHECK(t.keys(t.guest_game) == 2);
    CHECK(t.guest.stats().hold_timeouts == 1);
  }
}

TEST_CASE("flag watcher: the host's older save lowers MaxLife, our game's write-back of the old hearts is not sent (rows 136/137)") {
  // Navi's #137: the heart container taken (16), the host loads a save from before the boss (12). Our Link's Life
  // component kept 16 and wrote it back; the max rule sent it and the host's game rose to 16 again, while the
  // container's own Heart_Container_Obtained went back to 0: take it again, repeat to the most hearts.
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};  // PlayerStatus.MaxLife, max
  constexpr FlagKey kMagic{0x12d63a97u, 0};    // PlayerStatus.MPMax, max: the same rule for every max-rule int
  FakeStore game_store;
  game_store.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  game_store.values[kMagic] = entry(kMagic, 96, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  REQUIRE(store.is_max(kMaxLife));
  REQUIRE(store.is_max(kMagic));
  FlagWatcher w(SharedFlags({kMaxLife, kMagic}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK_FALSE(w.reset_lowered(kMaxLife));  // co-op idle and plain play: no hold
  CHECK(w.receive(proto::Message{proto::FlagReset{
      1, {entry(kMaxLife, 12, proto::FlagKind::int32), entry(kMagic, 48, proto::FlagKind::int32)}}}));
  CHECK(only_ack(w.frame(store)));
  CHECK(game_store.get(kMaxLife) == 12u);
  CHECK(w.reset_lowered(kMaxLife) == 12);
  CHECK(w.reset_lowered(kMagic) == 48);
  // The game writes its own old values back: put back to the host's save's, never sent.
  for (int round = 0; round < 5; ++round) {
    game_store.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
    game_store.values[kMagic] = entry(kMagic, 96, proto::FlagKind::int32);
    CHECK(w.frame(store).empty());
    CHECK(game_store.get(kMaxLife) == 12u);
    CHECK(game_store.get(kMagic) == 48u);
  }
  CHECK(w.stats().reset_holds_kept == 10);
  // The object walk lowered Link's own max: the game keeps 12. Once it has kept it a while the hold ends...
  w.lowered_done(kMaxLife, 12);  // (row 238: MaxLife's hold waits for the walk's word)
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.reset_lowered(kMaxLife));
  CHECK_FALSE(w.reset_lowered(kMagic));
  // ...and the refight's container (12 -> 16, no higher than before the load) is real progress again.
  game_store.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kMaxLife, 16, proto::FlagKind::int32)});
}

TEST_CASE("flag watcher: a guest with more hearts joining a host with fewer follows the host, its write-back is not sent (row 238)") {
  // corgidad's Mac guest (own save, 4 hearts) joined a host with 3: the snapshot wrote 3, the game's Life component
  // wrote its 4 back, the max rule sent it and the host rose to 4. The join now holds the value as a host's save load
  // does (rows 136/137): put back, never sent, until the game keeps it; a rise past 4 is real progress.
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};  // PlayerStatus.MaxLife, max (quarter hearts: 12 = 3, 16 = 4)
  constexpr FlagKey kMagic{0x12d63a97u, 0};    // PlayerStatus.MPMax, max: every max-rule capacity the same way
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  game.values[kMagic] = entry(kMagic, 96, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife, kMagic}), FlagRole::player);
  CHECK(w.frame(store).empty());  // the baseline: the guest's own save
  w.reset();                      // a new connection
  CHECK(w.receive(proto::FlagSnapshot{
      0, 1, {entry(kMaxLife, 12, proto::FlagKind::int32), entry(kMagic, 48, proto::FlagKind::int32)}}));
  CHECK(w.frame(store).empty());
  CHECK(game.get(kMaxLife) == 12u);
  CHECK(w.reset_lowered(kMaxLife) == 12);
  CHECK(w.reset_lowered(kMagic) == 48);
  for (int round = 0; round < 5; ++round) {
    game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);   // the game's write-back of its own
    game.values[kMagic] = entry(kMagic, 96, proto::FlagKind::int32);
    CHECK(w.frame(store).empty());
    CHECK(game.get(kMaxLife) == 12u);
    CHECK(game.get(kMagic) == 48u);
  }
  CHECK(dropped(w, kMaxLife, 16, 12, DropCause::join));
  CHECK(dropped(w, kMagic, 96, 48, DropCause::put_back));
  CHECK(no_drop_without_cause(w));
  w.lowered_done(kMaxLife, 12);  // the walk saw Link's own max lowered
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

TEST_CASE("flag watcher: a join's lower MaxLife stays held until the object walk lowered Link's own max (row 238)") {
  // The run on the real game (lane 1, 083706): B (5 hearts) rejoined a host with 4; the flag went to 16 but B's Link
  // component never wrote its 20 back, so nothing refreshed the hold, it ended after one quiet second, before the
  // walk lowered the component: B kept showing 5 hearts. The hold now waits for the walk (lowered_done), bounded.
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  constexpr FlagKey kMagic{0x12d63a97u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  game.values[kMagic] = entry(kMagic, 96, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife, kMagic}), FlagRole::player);
  CHECK(w.frame(store).empty());
  w.reset();
  CHECK(w.receive(proto::FlagSnapshot{
      0, 1, {entry(kMaxLife, 16, proto::FlagKind::int32), entry(kMagic, 48, proto::FlagKind::int32)}}));
  // The game never writes its higher values back: well past the quiet time, MaxLife is still held (the walk has not
  // said it lowered Link), MPMax (no live copy the walk lowers) has ended.
  for (int i = 0; i < 3 * FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK(w.reset_lowered(kMaxLife) == 16);
  CHECK_FALSE(w.reset_lowered(kMagic));
  // The walk lowered Link: the hold ends by its quiet time, the value stays the host's.
  w.lowered_done(kMaxLife, 16);
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.reset_lowered(kMaxLife));
  CHECK(game.get(kMaxLife) == 16u);
}

TEST_CASE("flag watcher: a MaxLife hold the walk never answers ends after kLowerWaitFrames (row 238)") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  CHECK(w.frame(store).empty());
  w.reset();
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kMaxLife, 16, proto::FlagKind::int32)}}));
  for (int i = 0; i < FlagWatcher::kResetQuietFrames + FlagWatcher::kLowerWaitFrames + 5; ++i) w.frame(store);
  CHECK_FALSE(w.reset_lowered(kMaxLife));  // no Link in the scene (the title): not held for good
}

TEST_CASE("flag watcher: the walk's answer for an earlier, higher hold does not end a later hold's wait (row 238)") {
  // A hold at 16 was answered (Link at or under 16); a host save load with 12 replaces it. The old answer (16) says
  // nothing about the new hold: only Link seen at or under 12 ends its wait.
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 16, proto::FlagKind::int32)}}}));
  CHECK(only_ack(w.frame(store)));
  CHECK(w.reset_lowered(kMaxLife) == 16);
  CHECK(w.receive(proto::Message{proto::FlagReset{2, {entry(kMaxLife, 12, proto::FlagKind::int32)}}}));
  CHECK(only_ack(w.frame(store)));
  CHECK(w.reset_lowered(kMaxLife) == 12);
  w.lowered_done(kMaxLife, 16);  // the answer for the 16 hold: Link at 16 is still above 12
  for (int i = 0; i < 3 * FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK(w.reset_lowered(kMaxLife) == 12);  // still waiting for the walk
  w.lowered_done(kMaxLife, 12);
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

TEST_CASE("flag watcher: a guest's own save load with more hearts than the group is held, its write-back never sent (row 238)") {
  // The host loaded an older save (the group has 16); a guest's Game Over Try Again loads its co-op copy of the newer
  // one (20). The load window puts the group's 16 back; the game made Link from the save's 20 and writes it back.
  // Held as a host's save load is (rows 136/137): put back, never sent, until the walk lowered Link.
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kDoor] = entry(kDoor, 1);
  game.values[kKey0] = entry(kKey0, 1);
  game.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kDoor, kKey0, kMaxLife}), FlagRole::player);
  w.set_loading(true);
  w.frame(store);
  CHECK(w.receive(proto::FlagSnapshot{
      0, 1, {entry(kDoor, 1), entry(kKey0, 1), entry(kMaxLife, 16, proto::FlagKind::int32)}}));
  CHECK(w.frame(store).empty());
  w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  game.values[kDoor] = entry(kDoor, 0);  // the save: older door and key states (the sign of a load: two go back) ...
  game.values[kKey0] = entry(kKey0, 0);
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // ... and more hearts than the group
  CHECK(w.frame(store).empty());
  CHECK(game.get(kMaxLife) == 16u);  // the group's value back at once
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.settling());
  CHECK(w.reset_lowered(kMaxLife) == 16);  // held after the window
  for (int round = 0; round < 5; ++round) {
    game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);  // Link's Life component writes its max back
    CHECK(w.frame(store).empty());  // never sent
    CHECK(game.get(kMaxLife) == 16u);
  }
  w.lowered_done(kMaxLife, 16);
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(store).empty());
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

TEST_CASE("flag watcher: a hold made inside a load window outlives its end, one made before it does not (row 238)") {
  // Lane 1 run 122412: B rejoined; its Link was not made again (a reconnect rebuilds nothing), but the snapshot came
  // inside a load window, and the window's end cleared the hold, so Link's own max stayed 20 over the group's 16.
  // A window's end clears only the holds that began before the window (the game made Link from the flags in it).
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  w.reset();  // the reconnect
  w.set_loading(true);
  w.frame(store);  // the window opens
  CHECK(w.settling());
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kMaxLife, 16, proto::FlagKind::int32)}}));
  w.frame(store);
  CHECK(w.reset_lowered(kMaxLife) == 16);  // made inside the window
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) w.frame(store);
  CHECK_FALSE(w.settling());
  CHECK(w.reset_lowered(kMaxLife) == 16);  // the window's end did not clear it
  w.lowered_done(kMaxLife, 16);            // the walk lowered Link
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) w.frame(store);
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

TEST_CASE("flag watcher: a hold made before a load window is cleared at its end, Link was made again (rows 136/137)") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 16, proto::FlagKind::int32)}}}));
  w.frame(store);
  CHECK(w.reset_lowered(kMaxLife) == 16);
  w.set_loading(true);  // a scene load: Link is made again from the flags
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) w.frame(store);
  CHECK_FALSE(w.settling());
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

TEST_CASE("flag watcher: a guest with fewer hearts joining a host with more gets the host's value, a join with no lower value holds nothing (row 238)") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game;
  game.values[kMaxLife] = entry(kMaxLife, 12, proto::FlagKind::int32);
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  CHECK(w.frame(store).empty());
  w.reset();
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kMaxLife, 16, proto::FlagKind::int32)}}));
  CHECK(w.frame(store).empty());
  CHECK(game.get(kMaxLife) == 16u);   // the host's 4 hearts, nothing sent
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

TEST_CASE("flag watcher: a reset hold lets a rise past the old value through, ends at a load, a higher reset holds nothing") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};
  FakeStore game_store;
  game_store.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 12, proto::FlagKind::int32)}}}));
  w.frame(store);
  REQUIRE(w.reset_lowered(kMaxLife) == 12);
  // Past what our game had: a new container, sent; the hold is over.
  game_store.values[kMaxLife] = entry(kMaxLife, 20, proto::FlagKind::int32);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kMaxLife, 20, proto::FlagKind::int32)});
  CHECK_FALSE(w.reset_lowered(kMaxLife));
  // A load window (a door, a save load: the game makes Link from the flags) ends a hold too.
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 12, proto::FlagKind::int32)}}}));
  w.frame(store);
  REQUIRE(w.reset_lowered(kMaxLife) == 12);
  w.set_loading(true);
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) w.frame(store);
  CHECK_FALSE(w.reset_lowered(kMaxLife));
  // A host's save with more hearts than ours: no hold (nothing of ours to keep out).
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 24, proto::FlagKind::int32)}}}));
  w.frame(store);
  CHECK(game_store.get(kMaxLife) == 24u);
  CHECK_FALSE(w.reset_lowered(kMaxLife));
  // The session ends: no hold carries into the next.
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kMaxLife, 12, proto::FlagKind::int32)}}}));
  w.frame(store);
  REQUIRE(w.reset_lowered(kMaxLife) == 12);
  w.reset();
  CHECK_FALSE(w.reset_lowered(kMaxLife));
}

namespace {

// Row 159: a shared quest step as CoopQuests::Store shows it, an Int by the max rule (write keeps the higher,
// write_exact sets it as it is).
constexpr FlagKey kQuestStep{0x7d776b61u, 0};  // Get_StoneOfForest

class QuestStore : public FakeStore {
 public:
  bool is_max(FlagKey key) override { return key == kQuestStep; }
  bool write(const proto::FlagEntry& e) override {
    const FlagKey key = key_of(e);
    if (key == kQuestStep && values.contains(key) && values.at(key).value >= e.value) {
      return !no_room.contains(key) && !unwritable.contains(key);  // ours as far or further: kept
    }
    return FakeStore::write(e);
  }
  bool write_exact(const proto::FlagEntry& e) override { return FakeStore::write(e); }
};

QuestStore quest_game(std::uint32_t step) {
  QuestStore store;
  store.values[kQuestStep] = entry(kQuestStep, step, proto::FlagKind::int32);
  return store;
}

}  // namespace

TEST_CASE("flag watcher: the host's save lowers a quest step a guest holds in a dungeon, at once (row 159)") {
  // Run 042436: B killed Gohma (quest at GoToWarpPoint), the host loaded a save at GoToBossRoom. B was in the Deku
  // Tree, where HoldFlagStore holds every quest step; write_exact let only a 0 through, the retry went through the
  // max rule, and B kept GoToWarpPoint for good: its warp stayed while the shared quest made Gohma again.
  QuestStore game_store = quest_game(9);
  bool in_dungeon = true;
  HoldFlagStore store(game_store, [&in_dungeon](FlagKey key) { return in_dungeon && key == kQuestStep; });
  FlagWatcher w(SharedFlags({kQuestStep}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kQuestStep, 6, proto::FlagKind::int32)}}}));
  CHECK(only_ack(w.frame(store)));
  CHECK(game_store.get(kQuestStep) == 6u);  // lowered in the dungeon, no wait
  CHECK(w.stats().reset_applied == 1);
  CHECK(w.reset_lowered(kQuestStep) == 6);
  // Our game writes its old step back: put back, never sent (rows 136/137's hold).
  game_store.values[kQuestStep] = entry(kQuestStep, 9, proto::FlagKind::int32);
  CHECK(w.frame(store).empty());
  CHECK(game_store.get(kQuestStep) == 6u);
}

TEST_CASE("flag watcher: the host's load puts a held number back to the group's, not to the cleared table's 0") {
  bool retry = false;
  SUBCASE("Try Again") { retry = true; }
  SUBCASE("a save behind the group") {}
  QuestStore game_store = quest_game(2);
  bool hold = false;
  HoldFlagStore store(game_store, [&hold](FlagKey key) { return hold && key == kQuestStep; });
  FlagWatcher w(SharedFlags({kQuestStep}), FlagRole::host);
  w.set_native_loads(true);
  w.frame(store);
  const auto set = [&](std::uint32_t v) { game_store.values[kQuestStep] = entry(kQuestStep, v, proto::FlagKind::int32); };
  set(5);
  w.frame(store);
  hold = true;
  w.note_save_load_start();
  set(0);  // the table cleared for the load
  for (int i = 0; i < 3; ++i) w.frame(store);
  w.note_save_loaded(retry, true);
  for (int i = 0; i < 3; ++i) w.frame(store);
  set(3);  // the save's
  for (const auto& m : decode(link_back(w, store))) {  // the save's 3 is not ahead of the group's 5: not said
    CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
    if (const auto* state = std::get_if<proto::FlagState>(&m)) {
      for (const auto& e : state->flags) CHECK(e.value != 3u);
    }
  }
  hold = false;
  for (int i = 0; i < 3; ++i) w.frame(store);
  CHECK(game_store.get(kQuestStep) == 5u);
}

TEST_CASE("flag watcher: the host's save raising a held quest step still waits, then lands exactly (row 159)") {
  QuestStore game_store = quest_game(2);
  bool in_dungeon = true;
  HoldFlagStore store(game_store, [&in_dungeon](FlagKey key) { return in_dungeon && key == kQuestStep; });
  FlagWatcher w(SharedFlags({kQuestStep}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(store);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kQuestStep, 6, proto::FlagKind::int32)}}}));
  CHECK(only_ack(w.frame(store)));  // the load's FLAG_LOAD (design-reset-fence-seq-0144), nothing else
  for (int i = 1; i < 3; ++i) CHECK(w.frame(store).empty());
  CHECK(game_store.get(kQuestStep) == 2u);  // a step another game reached waits outside the dungeon, as before
  CHECK(w.stats().write_failures == 0);
  in_dungeon = false;
  CHECK(w.frame(store).empty());
  CHECK(game_store.get(kQuestStep) == 6u);
}

TEST_CASE("flag watcher: a FLAG_RESET's lower step refused for room is tried again exact, not by the max rule (row 159)") {
  // The retry went through write(): the max rule kept our higher step and took the lower one as written.
  QuestStore game_store = quest_game(9);
  FlagWatcher w(SharedFlags({kQuestStep}), FlagRole::player);
  for (int i = 0; i <= FlagWatcher::kSettleFrames; ++i) w.frame(game_store);
  game_store.no_room.insert(kQuestStep);
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kQuestStep, 6, proto::FlagKind::int32)}}}));
  CHECK(only_ack(w.frame(game_store)));  // the load's FLAG_LOAD (design-reset-fence-seq-0144), nothing else
  for (int i = 1; i < 3; ++i) CHECK(w.frame(game_store).empty());
  CHECK(game_store.get(kQuestStep) == 9u);
  CHECK(w.reset_lowered(kQuestStep) == 6);  // the hold is armed while the step waits
  game_store.no_room.clear();
  CHECK(w.frame(game_store).empty());
  CHECK(game_store.get(kQuestStep) == 6u);
  CHECK(w.stats().write_failures == 0);
  // Co-op idle / plain play: a later step of our own is progress again once the game kept the save's step.
  for (int i = 0; i <= FlagWatcher::kResetQuietFrames; ++i) CHECK(w.frame(game_store).empty());
  CHECK_FALSE(w.reset_lowered(kQuestStep));
}

// Row 218 (Bean, randomizer: heart containers given to only some players). PlayerStatus.MaxLife used to cross only
// as an absolute maximum: two containers taken at about the same time in two games kept one, and a game that wrote
// its own lower max back before its Link was raised lost the container for good. share_containers makes a rise add
// up as a heart piece does (docs/items.md, "Heart containers add up").
namespace {
constexpr FlagKey kHeartMax{0xfbe01da1u, 0};  // PlayerStatus.MaxLife, max

proto::FlagEntry hearts(std::int32_t quarters) {
  return entry(kHeartMax, static_cast<std::uint32_t>(quarters), proto::FlagKind::int32);
}
proto::FlagEntry hearts_delta(std::int32_t quarters) {
  return entry(kHeartMax, static_cast<std::uint32_t>(quarters), proto::FlagKind::count_delta);
}
}  // namespace

TEST_CASE("heart containers: two players' containers at once both count for everyone (row 218)") {
  FakeStore host_game, a_game, b_game;
  host_game.values[kHeartMax] = hearts(12);
  a_game.values[kHeartMax] = hearts(12);
  b_game.values[kHeartMax] = hearts(12);
  ItemFlagStore host_store(host_game), a_store(a_game), b_store(b_game);
  FlagWatcher h(SharedFlags({kHeartMax}), FlagRole::host);
  FlagWatcher a(SharedFlags({kHeartMax}), FlagRole::player);
  FlagWatcher b(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(h.share_containers(kHeartMax));
  CHECK(a.share_containers(kHeartMax));
  CHECK(b.share_containers(kHeartMax));
  h.frame(host_store);
  a.frame(a_store);
  b.frame(b_store);
  // Two randomizer chests, two Heart Containers, the same frame in A and B.
  a_game.values[kHeartMax] = hearts(16);
  b_game.values[kHeartMax] = hearts(16);
  const auto from_a = a.frame(a_store);
  const auto from_b = b.frame(b_store);
  CHECK(only<proto::FlagSet>(from_a) == std::vector{hearts_delta(4)});
  CHECK(only<proto::FlagSet>(from_b) == std::vector{hearts_delta(4)});
  for (const auto& o : from_a) CHECK(h.receive(o.bytes));
  for (const auto& o : from_b) CHECK(h.receive(o.bytes));
  for (int i = 0; i < 5; ++i) {
    for (const auto& o : h.frame(host_store)) {
      CHECK(a.receive(o.bytes));
      CHECK(b.receive(o.bytes));
    }
    for (const auto& o : a.frame(a_store)) CHECK(h.receive(o.bytes));
    for (const auto& o : b.frame(b_store)) CHECK(h.receive(o.bytes));
  }
  CHECK(host_game.get(kHeartMax) == 20u);  // was 16 for everyone: the max kept one of the two
  CHECK(a_game.get(kHeartMax) == 20u);
  CHECK(b_game.get(kHeartMax) == 20u);
  CHECK(a.stats().container_deltas == 1);
  CHECK(b.stats().container_deltas == 1);
}

TEST_CASE("heart containers: a second one got before the first one's answer is sent once (fix-heart-container-link-down-0153)") {
  FakeStore fake;
  fake.values[kHeartMax] = hearts(12);
  ItemFlagStore store(fake);
  FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(w.share_containers(kHeartMax));
  w.frame(store);
  for (const int n : {16, 20}) {
    fake.values[kHeartMax] = hearts(n);
    CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{hearts_delta(4)});
  }
  for (const int total : {16, 20}) {
    w.receive(state({hearts(total)}));
    CHECK(w.frame(store).empty());  // was a third +4 after the 16
    CHECK(fake.get(kHeartMax) == 20u);
  }
  w.receive(state({hearts(24)}));  // another player's
  CHECK(w.frame(store).empty());
  fake.values[kHeartMax] = hearts(28);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{hearts_delta(4)});
}

TEST_CASE("heart containers: a rejoin sends only a container's rise, not hearts our game got back (fix-heart-container-link-down-0153)") {
  for (const bool found : {false, true}) {
    CAPTURE(found);
    FakeStore fake;
    fake.values[kHeartMax] = hearts(16);
    ItemFlagStore store(fake);
    FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
    CHECK(w.share_containers(kHeartMax));
    w.receive(proto::FlagLoad{7, 0});
    w.receive(proto::FlagSnapshot{0, 1, {hearts(16)}});
    w.frame(store);
    w.frame(store);
    fake.values[kHeartMax] = hearts(12);  // the game wrote its own lower maximum back
    CHECK(w.frame(store).empty());
    fake.values[kHeartMax] = hearts(found ? 20 : 16);  // in the drop: the group's hearts back, or those and a new one
    for (int i = 0; i < 3; ++i) w.frame_away(store, false);
    w.reset();
    w.receive(proto::FlagLoad{7, 0});
    w.receive(proto::FlagSnapshot{0, 1, {hearts(16)}});
    std::vector<proto::FlagEntry> sent;
    for (const auto& m : decode(w.frame(store))) {
      if (const auto* s = std::get_if<proto::FlagSet>(&m)) sent.insert(sent.end(), s->flags.begin(), s->flags.end());
    }
    CHECK(sent == (found ? std::vector{hearts_delta(4)} : std::vector<proto::FlagEntry>{}));
    CHECK(fake.get(kHeartMax) == (found ? 20u : 16u));
  }
}

TEST_CASE("heart containers: the host's own and a player's container at once both count (row 218)") {
  FakeStore host_game, player_game;
  host_game.values[kHeartMax] = hearts(12);
  player_game.values[kHeartMax] = hearts(12);
  ItemFlagStore host_store(host_game), player_store(player_game);
  FlagWatcher h(SharedFlags({kHeartMax}), FlagRole::host);
  FlagWatcher p(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(h.share_containers(kHeartMax));
  CHECK(p.share_containers(kHeartMax));
  h.frame(host_store);
  p.frame(player_store);
  host_game.values[kHeartMax] = hearts(16);
  player_game.values[kHeartMax] = hearts(16);
  for (int i = 0; i < 5; ++i) {
    for (const auto& o : p.frame(player_store)) CHECK(h.receive(o.bytes));
    for (const auto& o : h.frame(host_store)) CHECK(p.receive(o.bytes));
  }
  CHECK(host_game.get(kHeartMax) == 20u);
  CHECK(player_game.get(kHeartMax) == 20u);
}

TEST_CASE("heart containers: a game that wrote its own lower max back catches up without a second container") {
  // The other half of row 218: the group's 16 came, our game wrote its 12 back before the object walk raised our
  // Link (kept here, never sent), and the walk then raised Link to the group's 16 (group_int): that rise is no pickup.
  FakeStore game_store;
  game_store.values[kHeartMax] = hearts(12);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(w.share_containers(kHeartMax));
  w.frame(store);
  CHECK(w.receive(state({hearts(16)})));
  CHECK(w.frame(store).empty());
  CHECK(game_store.get(kHeartMax) == 16u);
  game_store.values[kHeartMax] = hearts(12);  // the game's own write-back
  CHECK(w.frame(store).empty());
  CHECK(w.stats().max_drops_kept == 1);
  CHECK(w.group_int(kHeartMax) == std::optional<std::int32_t>(16));  // what the hook raises our Link to
  game_store.values[kHeartMax] = hearts(16);  // the walk raised Link, the game wrote it back
  CHECK(w.frame(store).empty());
  CHECK(w.stats().container_catch_ups == 1);
  // A real container after that is ours: only its own part goes out.
  game_store.values[kHeartMax] = hearts(20);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{hearts_delta(4)});
  // From below the group's maximum, only the part above it is ours.
  CHECK(w.receive(state({hearts(24)})));
  w.frame(store);
  game_store.values[kHeartMax] = hearts(20);  // written back again
  w.frame(store);
  game_store.values[kHeartMax] = hearts(28);  // raised to the group's 24 and a container of ours in one step
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{hearts_delta(4)});
}

TEST_CASE("heart containers: a boss's one container still gives one when two players take it (cap set)") {
  // In a beaten boss's area the container is the BOSS_HEART claim's (coop_boss_scenes.h): a rise there goes out as
  // its value, so the max rule makes two pickups of the same container one (the double grant guard).
  FakeStore host_game, player_game;
  host_game.values[kHeartMax] = hearts(12);
  player_game.values[kHeartMax] = hearts(12);
  ItemFlagStore host_store(host_game), player_store(player_game);
  FlagWatcher h(SharedFlags({kHeartMax}), FlagRole::host);
  FlagWatcher p(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(h.share_containers(kHeartMax));
  CHECK(p.share_containers(kHeartMax));
  h.frame(host_store);
  p.frame(player_store);
  h.cap_max(kHeartMax, 16);
  p.cap_max(kHeartMax, 16);
  host_game.values[kHeartMax] = hearts(16);
  player_game.values[kHeartMax] = hearts(16);  // the race: both took it
  const auto out = p.frame(player_store);
  CHECK(only<proto::FlagSet>(out) == std::vector{hearts(16)});  // its value, not a change
  for (const auto& o : out) CHECK(h.receive(o.bytes));
  for (int i = 0; i < 5; ++i) {
    for (const auto& o : h.frame(host_store)) CHECK(p.receive(o.bytes));
    for (const auto& o : p.frame(player_store)) CHECK(h.receive(o.bytes));
  }
  CHECK(host_game.get(kHeartMax) == 16u);
  CHECK(player_game.get(kHeartMax) == 16u);
  CHECK(p.stats().container_deltas == 0);
}

TEST_CASE("heart containers: the boss answer written by the hook is no change of ours (note_group_at_least)") {
  FakeStore game_store;
  game_store.values[kHeartMax] = hearts(12);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(w.share_containers(kHeartMax));
  w.frame(store);
  // Outside the boss's area (no cap): the server's BOSS_HEART answer, 16, written into our game by the hook.
  w.note_group_at_least(kHeartMax, 16);
  w.note_group_at_least(kHeartMax, 14);  // never lowers it
  CHECK(w.group_int(kHeartMax) == std::optional<std::int32_t>(16));
  game_store.values[kHeartMax] = hearts(16);
  CHECK(w.frame(store).empty());
  CHECK(w.stats().container_catch_ups == 1);
}

TEST_CASE("heart containers: a reopened chest's gain goes out as its value, so it counts once") {
  FakeStore game_store;
  game_store.values[kHeartMax] = hearts(12);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(w.share_containers(kHeartMax));
  w.frame(store);
  w.expect_doubled_gain();  // a chest another player opened, opened again here (issue 195)
  game_store.values[kHeartMax] = hearts(16);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{hearts(16)});
  CHECK(w.stats().container_deltas == 0);
}

TEST_CASE("heart containers: the host's save and the join snapshot set the group's maximum, lower too") {
  FakeStore game_store;
  game_store.values[kHeartMax] = hearts(20);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(w.share_containers(kHeartMax));
  w.frame(store);
  CHECK(w.receive(state({hearts(24)})));
  w.frame(store);
  CHECK(w.group_int(kHeartMax) == std::optional<std::int32_t>(24));
  // The host loads a save with fewer hearts: the hook must not raise our Link back to the old 24.
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {hearts(16)}}}));
  w.frame(store);
  CHECK(game_store.get(kHeartMax) == 16u);
  CHECK(w.group_int(kHeartMax) == std::optional<std::int32_t>(16));
  // A rejoin: the group is forgotten with the connection, then the snapshot names it.
  w.reset();
  CHECK_FALSE(w.group_int(kHeartMax).has_value());
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {hearts(20)}}));
  w.frame(store);
  CHECK(game_store.get(kHeartMax) == 20u);
  CHECK(w.group_int(kHeartMax) == std::optional<std::int32_t>(20));
}

TEST_CASE("heart containers: only a shared named flag, and the item store takes a gain only") {
  FlagWatcher w(SharedFlags({kHeartMax}), FlagRole::player);
  CHECK(w.share_containers(kHeartMax));
  CHECK_FALSE(w.share_containers(kHeartMax));                // already
  CHECK_FALSE(w.share_containers(FlagKey{0x8573d2cdu, 0}));  // not shared here
  FakeStore game_store;
  game_store.values[kHeartMax] = hearts(12);
  ItemFlagStore store(game_store);
  CHECK(store.write(hearts_delta(4)));
  CHECK(game_store.get(kHeartMax) == 16u);
  CHECK_FALSE(store.write(hearts_delta(-4)));  // a maximum never goes down by a change
  CHECK(game_store.get(kHeartMax) == 16u);
}

// Row 63, Gold Skulltulas Not shared (coop_gold_mode.h): the keys, the count and its IsGet stay in each game.
TEST_CASE("keep local: a Skulltula's key and the token count are never sent, nor written from a message") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.set_learn_pickups(true);
  guard(w);
  const FlagKey local[] = {kSkull, kSkull2, kTokens};
  CHECK(w.keep_local(local) == 3);
  CHECK_FALSE(w.shared().contains(kSkull));
  CHECK_FALSE(w.shared().contains(kTokens));
  CHECK(w.shared().contains(kChest));  // the rest is shared as before
  CHECK(w.kept_local(kSkull));
  w.frame(store);

  // Our pickup: nothing about it goes out, and our count stays ours.
  store.set(kSkull, 1);
  store.tokens(6);
  CHECK(entries(w.frame(store)).empty());
  CHECK(run_hold(w, store).empty());
  CHECK(store.tokens() == 6);

  // Another game's pickup (a host from before, or a message on its way): not written here.
  w.receive(state({entry(kSkull2, 1), token_total(9)}));
  w.frame(store);
  CHECK(store.values.at(kSkull2).value == 0);
  CHECK(store.tokens() == 6);

  // Never shared again: not by the guard, a pickup note, or learning.
  guard(w);
  CHECK_FALSE(w.share_pickup(kSkull));
  CHECK_FALSE(w.shared().contains(kSkull));
  CHECK_FALSE(w.shared().contains(kSkull2));
  CHECK(w.pickups() == 0);
}

// Row 272: a once-per-save reward (a bottle) got in two games at once.
namespace {

constexpr FlagKey kAnju{0x7001u, 0};    // a bottle reward's own Bool (Anju's MiniGame_CatchCucco_IsCompleted)
constexpr FlagKey kTalon{0x7002u, 0};   // another bottle reward's
constexpr FlagKey kStockA{0x7100u, 0};  // bottle slot A: StockNum
constexpr FlagKey kValidA{0x7101u, 0};  //                IsValid
constexpr FlagKey kStockB{0x7200u, 0};
constexpr FlagKey kValidB{0x7201u, 0};
constexpr FlagKey kStockC{0x0100u, 0};  // a slot whose keys sort before the rewards' Bools (as slot B's IsValid does)
constexpr FlagKey kValidC{0x0101u, 0};

FakeStore bottle_game() {
  FakeStore store;
  for (FlagKey k : {kAnju, kTalon, kStockA, kValidA, kStockB, kValidB, kStockC, kValidC}) store.set(k, 0);
  return store;
}

SharedFlags bottle_shared() { return SharedFlags({kStockA, kValidA, kStockB, kValidB, kStockC, kValidC}); }

void bottle_guard(FlagWatcher& w) {
  const std::vector<std::vector<FlagKey>> units{{kStockA, kValidA}, {kStockB, kValidB}, {kStockC, kValidC}};
  const FlagKey sources[] = {kAnju, kTalon};
  w.guard_reward(units, sources);
}

void give(FakeStore& store, FlagKey stock, FlagKey valid) {
  store.set(stock, 1);
  store.set(valid, 1);
}

}  // namespace

TEST_CASE("reward guard: the rewards' own Bools are shared (row 272)") {
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  CHECK(w.shared().contains(kAnju));
  CHECK(w.shared().contains(kTalon));
}

TEST_CASE("reward guard: our own bottle reward alone is sent (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  store.set(kAnju, 1);  // the flow sets its Bool, then gives the bottle
  w.frame(store);
  give(store, kStockA, kValidA);
  const auto sent = entries(w.frame(store));
  CHECK(has(sent, entry(kStockA, 1)));
  CHECK(has(sent, entry(kValidA, 1)));
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: the same bottle reward got here after another player's copy came is put back (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  // Another player finished Anju's cuccos first: her Bool, then the bottle in their slot A.
  w.receive(state({entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)}));
  w.frame(store);
  CHECK(store.get(kValidA) == 1);
  // Our game was past its flow's check (the same cutscene at the same time): it gives its own copy, into
  // the first empty slot, B.
  give(store, kStockB, kValidB);
  const auto sent = entries(w.frame(store));
  CHECK_FALSE(has(sent, entry(kStockB, 1)));
  CHECK_FALSE(has(sent, entry(kValidB, 1)));
  CHECK(store.get(kStockB) == 0);  // one bottle, as in every other game
  CHECK(store.get(kValidB) == 0);
  CHECK(store.get(kValidA) == 1);
  CHECK(w.stats().rewards_guarded == 1);
  const auto told = w.take_rewards_guarded();
  REQUIRE(told.size() == 1);
  CHECK(told[0].key == kStockB);
  // Nothing goes out later either.
  for (int f = 0; f < 5; ++f) CHECK(entries(w.frame(store)).empty());
}

TEST_CASE("reward guard: two players get the same bottle reward in the same tick: one bottle (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  // Our flow sets its Bool and gives into slot B in the same scan that another player's Bool and slot A
  // land (both games' writes before either heard of the other).
  store.set(kAnju, 1);
  give(store, kStockB, kValidB);
  w.receive(state({entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)}));
  const auto sent = entries(w.frame(store));
  CHECK_FALSE(has(sent, entry(kValidB, 1)));
  CHECK(store.get(kValidB) == 0);
  CHECK(store.get(kValidA) == 1);
  CHECK(w.stats().rewards_guarded == 1);
}

TEST_CASE("reward guard: two different bottle rewards at once are two bottles (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.receive(state({entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)}));  // Anju's, from another player
  w.frame(store);
  store.set(kTalon, 1);  // ours is Talon's: its own Bool, in the same scan as the bottle
  give(store, kStockB, kValidB);
  const auto sent = entries(w.frame(store));
  CHECK(has(sent, entry(kValidB, 1)));
  CHECK(has(sent, entry(kTalon, 1)));
  CHECK(store.get(kValidB) == 1);
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: a bottle with no reward given now (a shop, a randomizer chest) is kept (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.receive(state({entry(kStockA, 1), entry(kValidA, 1)}));  // another player's bottle, from no known reward
  w.frame(store);
  give(store, kStockB, kValidB);
  CHECK(has(entries(w.frame(store)), entry(kValidB, 1)));
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: after the reward's time a bottle is not guarded (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.receive(state({entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)}));
  w.frame(store);
  for (std::uint64_t f = 0; f <= FlagWatcher::kRewardFrames; ++f) w.frame(store);
  give(store, kStockB, kValidB);
  CHECK(has(entries(w.frame(store)), entry(kValidB, 1)));
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: the host puts back its own second copy too (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher h(bottle_shared(), FlagRole::host);
  bottle_guard(h);
  h.frame(store);
  proto::FlagSet set{2, {entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)}};
  h.receive(proto::Message{set});
  h.frame(store);
  CHECK(store.get(kValidA) == 1);
  give(store, kStockB, kValidB);
  h.frame(store);
  CHECK(store.get(kValidB) == 0);
  CHECK(h.stats().rewards_guarded == 1);
}

TEST_CASE("reward guard: another player's bottle whose keys sort before the reward's Bool still counts (row 272)") {
  // Review of 6b3fb1d7: entries land in key order, so a slot key below the Bool came before it and was lost.
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.frame(store);
  w.receive(state({entry(kStockC, 1), entry(kValidC, 1), entry(kAnju, 1)}));
  w.frame(store);
  CHECK(store.get(kValidC) == 1);
  give(store, kStockB, kValidB);  // ours, into the next empty slot
  w.frame(store);
  CHECK(store.get(kValidB) == 0);
  CHECK(w.stats().rewards_guarded == 1);
}

TEST_CASE("reward guard: another player's bottle in an earlier message than its Bool still counts (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.frame(store);
  w.receive(state({entry(kStockA, 1), entry(kValidA, 1)}));  // the bottle a frame before its flow's Bool
  w.frame(store);
  w.receive(state({entry(kAnju, 1)}));
  w.frame(store);
  give(store, kStockB, kValidB);
  w.frame(store);
  CHECK(store.get(kValidB) == 0);
  CHECK(w.stats().rewards_guarded == 1);
}

TEST_CASE("reward guard: the review's three-bottle case gives the group two (row 272)") {
  // Both hold slot A; another player gets Anju's bottle in slot C; our game, mid-cutscene, gets theirs and
  // then its own flow gives the next empty slot, B.
  FakeStore store = bottle_game();
  store.set(kStockA, 1);
  store.set(kValidA, 1);
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.frame(store);
  w.receive(state({entry(kAnju, 1), entry(kStockC, 1), entry(kValidC, 1)}));
  w.frame(store);
  give(store, kStockB, kValidB);
  const auto sent = entries(w.frame(store));
  CHECK_FALSE(has(sent, entry(kValidB, 1)));
  CHECK(store.get(kValidA) + store.get(kValidB) + store.get(kValidC) == 2);
}

TEST_CASE("reward guard: what a join brings is no reward given now (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.frame(store);
  // The join snapshot: Anju's Bool and her bottle, got long ago in the host's save.
  proto::FlagSnapshot part;
  part.part = 0;
  part.part_count = 1;
  part.flags = {entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)};
  w.receive(part);
  w.frame(store);
  CHECK(store.get(kValidA) == 1);
  // A bottle got here now (a shop's, say): not the same reward.
  give(store, kStockB, kValidB);
  CHECK(has(entries(w.frame(store)), entry(kValidB, 1)));
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: another player's bottle with no reward and our own Anju bottle are both kept (row 272)") {
  // Review of 26dbfa8d: a gain with no reward of its sender (a randomizer chest's bottle) used Anju's allowance.
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.frame(store);
  w.receive(state({entry(kStockA, 1), entry(kValidA, 1)}));  // player 1: a chest's bottle
  w.frame(store);
  store.set(kAnju, 1);  // ours: Anju's reward
  give(store, kStockB, kValidB);
  CHECK(has(entries(w.frame(store)), entry(kValidB, 1)));
  CHECK(store.get(kValidA) + store.get(kValidB) == 2);
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: one player's chest bottle and another's Anju bottle: our own Anju copy is put back (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.frame(store);
  w.frame(store);
  w.receive(proto::FlagState{1, {entry(kStockA, 1), entry(kValidA, 1)}});                  // player 1: a chest's
  w.receive(proto::FlagState{2, {entry(kAnju, 1), entry(kStockC, 1), entry(kValidC, 1)}});  // player 2: Anju's
  w.frame(store);
  give(store, kStockB, kValidB);  // ours: the same Anju reward, its flow past the check
  w.frame(store);
  CHECK(store.get(kValidB) == 0);
  CHECK(store.get(kValidA) + store.get(kValidC) == 2);
  CHECK(w.stats().rewards_guarded == 1);
}

TEST_CASE("reward guard: our own Bool coming back in the host's answer is ours, not another player's (row 272)") {
  FakeStore store = bottle_game();
  FlagWatcher w(bottle_shared(), FlagRole::player);
  bottle_guard(w);
  w.set_reward_self(3);
  w.frame(store);
  w.frame(store);
  store.set(kAnju, 1);
  w.frame(store);
  give(store, kStockA, kValidA);
  w.frame(store);
  w.receive(proto::FlagState{3, {entry(kAnju, 1), entry(kStockA, 1), entry(kValidA, 1)}});  // the host's answer
  w.frame(store);
  w.receive(proto::FlagState{1, {entry(kStockB, 1), entry(kValidB, 1)}});  // player 1: a shop's bottle
  w.frame(store);
  store.set(kStockC, 1);  // ours: a shop's bottle too
  store.set(kValidC, 1);
  CHECK(has(entries(w.frame(store)), entry(kValidC, 1)));
  CHECK(w.stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: a scrub's stick upgrade and a Skulltula wallet at once are both kept (row 272)") {
  // Review of 26dbfa8d: one guard held every tier, so another family's gain used the wallet's allowance.
  constexpr FlagKey kReward10{0x8001u, 0};  // KakarikoVillage_GatheringTokenGold_GetReward10
  constexpr FlagKey kTheater{0x8002u, 0};   // the Deku Theater's stick prize
  constexpr FlagKey kStickM{0x8100u, 0}, kStickMGot{0x8101u, 0};
  constexpr FlagKey kWalletM{0x8200u, 0}, kWalletMGot{0x8201u, 0};
  FakeStore store;
  for (FlagKey k : {kReward10, kTheater, kStickM, kStickMGot, kWalletM, kWalletMGot}) store.set(k, 0);
  FlagWatcher w(SharedFlags({kStickM, kStickMGot, kWalletM, kWalletMGot}), FlagRole::player);
  const std::vector<std::vector<FlagKey>> sticks{{kStickM, kStickMGot}};
  const std::vector<std::vector<FlagKey>> wallets{{kWalletM, kWalletMGot}};
  const FlagKey stick_bools[] = {kTheater};
  const FlagKey wallet_bools[] = {kReward10};
  w.guard_reward(sticks, stick_bools);
  w.guard_reward(wallets, wallet_bools);
  w.frame(store);
  w.frame(store);
  w.receive(state({entry(kStickM, 1), entry(kStickMGot, 1)}));  // player 1 buys a scrub's stick upgrade
  w.frame(store);
  store.set(kReward10, 1);  // ours: the 10-token wallet
  store.set(kWalletM, 1);
  store.set(kWalletMGot, 1);
  const auto sent = entries(w.frame(store));
  CHECK(has(sent, entry(kWalletM, 1)));
  CHECK(store.get(kWalletM) == 1);
  CHECK(w.stats().rewards_guarded == 0);
}

namespace {
// C2-5 (0.12.0): one game with a reward family's real units and Bools (rewards::units/sources/sales), every
// unit empty but the first (held: the small bag, bottle slot A), our Link's event told as the hook does.
struct FamilyGame {
  std::vector<std::vector<FlagKey>> units;
  std::vector<FlagKey> sources;
  std::vector<FlagKey> sales;
  FakeStore store;
  std::unique_ptr<FlagWatcher> w;
  explicit FamilyGame(rewards::Family family)
      : units(rewards::units(family)), sources(rewards::sources(family)), sales(rewards::sales(family)) {
    std::vector<FlagKey> keys;
    for (const auto& u : units) keys.insert(keys.end(), u.begin(), u.end());
    w = std::make_unique<FlagWatcher>(SharedFlags(keys), FlagRole::player);
    for (const FlagKey k : keys) store.set(k, 0);
    for (const FlagKey k : units[0]) store.set(k, 1);
    for (const FlagKey k : sources) store.set(k, 0);
    for (const FlagKey k : sales) store.set(k, 0);
    std::vector<FlagKey> paid = sources;
    paid.insert(paid.end(), sales.begin(), sales.end());
    w->guard_reward(units, paid);
    event(false);
    frame();
    frame();
  }
  void event(bool in) { w->set_our_event(in); }
  std::vector<proto::FlagEntry> frame() { return entries(w->frame(store)); }
  void give(std::size_t u) {
    for (const FlagKey k : units[u]) store.set(k, 1);
  }
  bool got(std::size_t u) const { return store.get(units[u].front()) != 0; }
  // Another player's reward `s` with its unit `u`.
  void theirs(FlagKey s, std::size_t u) {
    std::vector<proto::FlagEntry> in{entry(s, 1)};
    for (const FlagKey k : units[u]) in.push_back(entry(k, 1));
    w->receive(state(in));
  }
};
}  // namespace

TEST_CASE("reward guard: another player's reward before our event, our own Bool-less gain in it: kept, every family (C2-5)") {
  for (const rewards::Family family : rewards::kFamilies) {
    FamilyGame g(family);
    INFO(static_cast<int>(family));
    REQUIRE(g.units.size() >= 3);
    REQUIRE_FALSE(g.sources.empty());
    g.theirs(g.sources[0], 1);  // another player's reward: its Bool and the next unit, while we walk
    g.frame();
    REQUIRE(g.got(1));
    for (int f = 0; f < 120; ++f) g.frame();
    g.event(true);  // our talk: a scrub's sale, a shop, a randomizer chest's get (no reward Bool of ours seen)
    g.frame();
    g.give(2);
    const auto sent = g.frame();
    CHECK(g.got(2));  // 0.11.12 kept it
    CHECK(has(sent, entry(g.units[2].front(), 1)));
    g.event(false);
    for (int f = 0; f < 5; ++f) g.frame();
    CHECK(g.got(2));
    CHECK(g.w->stats().rewards_guarded == 0);
  }
}

TEST_CASE("reward guard: our gain first, another player's reward after: both kept, every family (C2-5)") {
  for (const rewards::Family family : rewards::kFamilies) {
    FamilyGame g(family);
    INFO(static_cast<int>(family));
    g.event(true);
    g.frame();
    g.give(1);  // ours: the next unit
    CHECK(has(g.frame(), entry(g.units[1].front(), 1)));
    g.event(false);
    g.frame();
    g.theirs(g.sources[0], 2);  // theirs came later: the unit after ours
    for (int f = 0; f < 5; ++f) g.frame();
    CHECK(g.got(1));
    CHECK(g.got(2));
    CHECK(g.w->stats().rewards_guarded == 0);
  }
}

TEST_CASE("reward guard: another player's copy landing in our own reward event is still the same reward twice (row 272 kept, C2-5)") {
  for (const rewards::Family family : rewards::kFamilies) {
    FamilyGame g(family);
    INFO(static_cast<int>(family));
    g.event(true);  // our flow past its check (its Bool was 0)
    g.frame();
    g.theirs(g.sources[0], 1);  // the other player's copy of the same reward lands now
    g.frame();
    g.give(2);  // our flow gives the unit after the one it holds now
    const auto sent = g.frame();
    CHECK_FALSE(g.got(2));
    CHECK_FALSE(has(sent, entry(g.units[2].front(), 1)));
    CHECK(g.w->stats().rewards_guarded == 1);
    g.event(false);
    for (int f = 0; f < 200; ++f) CHECK_FALSE(has(g.frame(), entry(g.units[2].front(), 1)));
    CHECK(g.got(1));  // the group's one copy
  }
}

TEST_CASE("reward guard: another player's theatre stick tier landing in our scrub talk, then our sale's Bool: our tier comes back (C2-5)") {
  for (const rewards::Family family : {rewards::Family::stick_bag, rewards::Family::nut_bag}) {
    FamilyGame g(family);
    INFO(static_cast<int>(family));
    REQUIRE(g.sales.size() == 1);
    g.event(true);  // our Business Scrub's sale talk
    g.frame();
    g.theirs(g.sources[0], 1);  // the theatre prize of another player lands in it
    g.frame();
    g.give(2);  // our scrub gives the next tier
    g.frame();
    CHECK(g.w->stats().rewards_guarded == 1);  // looks like the same reward twice for now
    for (int f = 0; f < 30; ++f) g.frame();
    g.store.set(g.sales[0], 1);  // the sale's Bool, set after the buy
    auto sent = g.frame();
    CHECK(g.got(2));
    CHECK(g.w->stats().rewards_given_again == 1);
    const auto next = g.frame();  // the unit's keys go out in this scan or the next (key order)
    sent.insert(sent.end(), next.begin(), next.end());
    CHECK(has(sent, entry(g.units[2].front(), 1)));  // and the group gets it
    CHECK(g.frame().empty());
    g.event(false);
    for (int f = 0; f < 5; ++f) g.frame();
    CHECK(g.got(2));
  }
}

TEST_CASE("reward guard: another player's scrub sale and our own theatre prize in our event: both kept (C2-5)") {
  FamilyGame g(rewards::Family::stick_bag);
  g.event(true);  // our theatre talk
  g.frame();
  g.theirs(g.sales[0], 1);  // another player's scrub bag lands in it
  g.frame();
  g.store.set(g.sources[0], 1);  // our flow's own Bool (0 here before)
  g.give(2);
  g.frame();
  for (int f = 0; f < 5; ++f) g.frame();
  CHECK(g.got(2));
  CHECK(g.w->stats().rewards_guarded == 0);
}

TEST_CASE("reward guard: never told of our Link's events (the emulator), the 60 s rule holds as before (C2-5)") {
  FakeStore store;
  constexpr FlagKey kT{0x5db0e8edu, 0}, kM{0x41db7ab5u, 0}, kMG{0xcbf00480u, 0}, kL{0x48e53698u, 0}, kLG{0xa10f2dcfu, 0};
  for (FlagKey k : {kT, kM, kMG, kL, kLG}) store.set(k, 0);
  FlagWatcher w(SharedFlags({kM, kMG, kL, kLG}), FlagRole::player);
  const std::vector<std::vector<FlagKey>> units{{kM, kMG}, {kL, kLG}};
  const FlagKey sources[] = {kT};
  w.guard_reward(units, sources);
  w.frame(store);
  w.frame(store);
  w.receive(state({entry(kT, 1), entry(kM, 1), entry(kMG, 1)}));
  w.frame(store);
  store.set(kL, 1);
  store.set(kLG, 1);
  w.frame(store);
  CHECK(store.get(kLG) == 0);
  CHECK(w.stats().rewards_guarded == 1);
}

TEST_CASE("keep local: two Not shared racers each reach 10 tokens: each claims its own reward and wallet (review-01112-h)") {
  // The Skulltula House's 10-token reward and the wallet tier it gives, guarded for the group (row 272) while
  // Shared; Not shared keeps both in each game (coop::host::gold_race_flags), so the guard never judges them.
  constexpr FlagKey kReward10{0x9001u, 0};  // KakarikoVillage_GatheringTokenGold_GetReward10
  constexpr FlagKey kReward30{0x9002u, 0};  // ..._GetReward30
  constexpr FlagKey kWalletS{0x9100u, 0}, kWalletSGot{0x9101u, 0};
  constexpr FlagKey kWalletM{0x9200u, 0}, kWalletMGot{0x9201u, 0};
  const auto racer = [&] {
    FakeStore store;
    for (FlagKey k : {kReward10, kReward30, kWalletS, kWalletSGot, kWalletM, kWalletMGot}) store.set(k, 0);
    return store;
  };
  const auto watcher = [&](FlagRole role) {
    auto w = std::make_unique<FlagWatcher>(SharedFlags({kWalletS, kWalletSGot, kWalletM, kWalletMGot}), role);
    const std::vector<std::vector<FlagKey>> wallets{{kWalletS, kWalletSGot}, {kWalletM, kWalletMGot}};
    const FlagKey sources[] = {kReward10, kReward30};
    w->guard_reward(wallets, sources);
    const FlagKey local[] = {kReward10, kReward30, kWalletS, kWalletSGot, kWalletM, kWalletMGot};
    CHECK(w->keep_local(local) == 6);   // the four wallet keys and the two Bools the guard shared
    return w;
  };
  FakeStore a = racer(), b = racer();
  auto wa = watcher(FlagRole::host);
  auto wb = watcher(FlagRole::player);
  for (FlagKey k : {kReward10, kReward30, kWalletS, kWalletSGot, kWalletM, kWalletMGot}) {
    CHECK(wa->kept_local(k));
    CHECK_FALSE(wa->shared().contains(k));
  }
  for (int f = 0; f < 2; ++f) {
    wa->frame(a);
    wb->frame(b);
  }
  // A reaches 10 first: its own reward and its own wallet, nothing of it sent.
  a.set(kReward10, 1);
  a.set(kWalletS, 1);
  a.set(kWalletSGot, 1);
  CHECK(entries(wa->frame(a)).empty());
  // B reaches 10 a moment later (inside the guard's time): its own, never put back as a second copy.
  b.set(kReward10, 1);
  b.set(kWalletS, 1);
  b.set(kWalletSGot, 1);
  CHECK(entries(wb->frame(b)).empty());
  CHECK(b.get(kWalletS) == 1);
  CHECK(b.get(kReward10) == 1);
  CHECK(wb->stats().rewards_guarded == 0);
  // A host from before that still sends them: not written here (B's reward 30 stays B's to claim).
  wb->receive(proto::FlagState{1, {entry(kReward30, 1), entry(kWalletM, 1), entry(kWalletMGot, 1)}});
  wb->frame(b);
  CHECK(b.get(kReward30) == 0);
  CHECK(b.get(kWalletM) == 0);
  // Each wallet is its racer's: A's next tier is not B's.
  a.set(kReward30, 1);
  a.set(kWalletM, 1);
  a.set(kWalletMGot, 1);
  CHECK(entries(wa->frame(a)).empty());
  CHECK(b.get(kWalletM) == 0);
  CHECK(wa->stats().rewards_guarded == 0);
  CHECK(wb->take_rewards_guarded().empty());
}

// Row 360 (meeshmouse, host, 3 players): the host loaded an older save mid-session with the guests still in; hours
// later Sheik's Minuet played again in Sacred Forest Meadow in a game that had the Bow, the Boss Key and half the
// Forest Temple. The host's load sent its older save as FLAG_RESET: every shared value it lowered (story scenes,
// dungeon state, quests) went back for the whole group, items came back later. A save behind the group loaded
// mid-session now keeps the group's progress: it goes back into the host's game, nothing is reset.
namespace {

constexpr FlagKey kR360Hookshot{0x8573d2cdu, 0};  // PouchData.Item_Hookshot.StockNum (item, max)
constexpr FlagKey kR360Song{0xdc0a0b54u, 0};      // IsGet.Item_Melody_ForestMinuet (item, any)
constexpr FlagKey kR360Scene{0x5a4adf3fu, 0};     // HavePlayedEvent.Dm_MelodyGet_Forest (story scene)
constexpr FlagKey kR360Room{0x7a5e0001u, 0};      // a dungeon's shared state (plain shared Bool)
constexpr FlagKey kR360Blocker{0x3b320c55u, 0};   // KokiriForest_Npc_Kokiri_Mido_Adult_Blocker (down-only)
constexpr FlagKey kR360Other{0x7a5e0002u, 0};     // a plain shared Bool the old save has and the group not

struct R360 {
  FakeStore game;
  FakeStore& store = game;
  FlagWatcher w{SharedFlags({kR360Hookshot, kR360Song, kR360Scene, kR360Room, kR360Blocker, kR360Other}),
                FlagRole::host};
  R360() {
    game.values[kR360Hookshot] = entry(kR360Hookshot, 1, proto::FlagKind::int32);
    game.set(kR360Song, 1);
    game.set(kR360Scene, 1);
    game.set(kR360Room, 1);
    game.set(kR360Blocker, 0);  // Mido stepped aside
    game.set(kR360Other, 0);
    w.share_down_only(kR360Blocker);
  }
  // The host plays, then goes to the title and loads a save: `older` is what that save has.
  std::vector<proto::Message> load(const std::vector<std::pair<FlagKey, proto::FlagEntry>>& older,
                                   std::optional<FlagWatcher::SaveLoadSeen>* seen = nullptr) {
    for (int i = 0; i < 3; ++i) w.frame(store);  // play as host
    w.set_loading(true);
    w.set_scene(false);
    for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) CHECK(w.frame(store).empty());
    for (const auto& [k, v] : older) game.values[k] = v;
    std::vector<proto::Message> all;
    for (auto& m : decode(w.frame(store))) all.push_back(std::move(m));
    if (seen) *seen = w.take_save_load();
    w.set_scene(true);
    w.set_loading(false);
    for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) {
      for (auto& m : decode(w.frame(store))) all.push_back(std::move(m));
    }
    return all;
  }
};

const std::vector<std::pair<FlagKey, proto::FlagEntry>> kR360Older{
    {kR360Hookshot, entry(kR360Hookshot, 0, proto::FlagKind::int32)},
    {kR360Song, entry(kR360Song, 0)},
    {kR360Scene, entry(kR360Scene, 0)},
    {kR360Room, entry(kR360Room, 0)},
    {kR360Blocker, entry(kR360Blocker, 1)},
};

}  // namespace

TEST_CASE("flag watcher, host: an older save loaded mid-session keeps the group's progress (row 360)") {
  R360 t;
  std::optional<FlagWatcher::SaveLoadSeen> seen;
  const auto all = t.load(kR360Older, &seen);
  for (const auto& m : all) CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
  // The group's progress is back in the host's game: Sheik's Minuet scene stays played, the song and the
  // Hookshot stay got, the dungeon's state stays, Mido stays out of the way.
  CHECK(t.game.get(kR360Scene) == 1);
  CHECK(t.game.get(kR360Song) == 1);
  CHECK(t.game.get(kR360Hookshot) == 1);
  CHECK(t.game.get(kR360Room) == 1);
  CHECK(t.game.get(kR360Blocker) == 0);
  CHECK(t.w.stats().kept_loads == 1);
  CHECK(t.w.stats().other_play_loads == 0);
  CHECK(t.w.stats().host_resets == 0);
  CHECK_FALSE(t.w.take_reset());  // the hook keeps its session-wide state (bosses, kept breaks, the save planner)
  REQUIRE(seen.has_value());
  CHECK(seen->kept);
  CHECK_FALSE(seen->retry);
  // Nothing goes out for the put-back values: the group never had them lower.
  for (const auto& m : all) {
    if (const auto* s = std::get_if<proto::FlagState>(&m)) CHECK(s->flags.empty());
  }
}

TEST_CASE("flag watcher, host: a kept load still sends what the save is ahead in (row 360)") {
  R360 t;
  auto older = kR360Older;
  older.emplace_back(kR360Other, entry(kR360Other, 1));  // a plain shared Bool the group lacks
  const auto all = t.load(older);
  std::vector<proto::FlagEntry> sent;
  for (const auto& m : all) {
    CHECK_FALSE(std::holds_alternative<proto::FlagReset>(m));
    if (const auto* s = std::get_if<proto::FlagState>(&m)) sent.insert(sent.end(), s->flags.begin(), s->flags.end());
  }
  CHECK(sent == std::vector{entry(kR360Other, 1)});
  CHECK(t.game.get(kR360Other) == 1);
  CHECK(t.game.get(kR360Scene) == 1);
  CHECK(t.w.stats().kept_loads == 1);
}

TEST_CASE("flag watcher, host: a save ahead of the group in an item still decides (another file, row 360)") {
  R360 t;
  t.game.values[kR360Hookshot] = entry(kR360Hookshot, 0, proto::FlagKind::int32);  // the group has no Hookshot
  auto older = kR360Older;
  older.erase(older.begin());
  older.emplace_back(kR360Hookshot, entry(kR360Hookshot, 1, proto::FlagKind::int32));  // this file has it
  std::optional<FlagWatcher::SaveLoadSeen> seen;
  const auto all = t.load(older, &seen);
  std::vector<proto::FlagEntry> reset;
  for (const auto& m : all) {
    if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
  }
  CHECK_FALSE(reset.empty());
  CHECK(std::ranges::find(reset, entry(kR360Scene, 0)) != reset.end());
  CHECK(t.game.get(kR360Scene) == 0);  // the host's save is the truth, as before
  CHECK(t.w.stats().other_play_loads == 1);
  CHECK(t.w.stats().kept_loads == 0);
  CHECK(t.w.take_reset());
  REQUIRE(seen.has_value());
  CHECK_FALSE(seen->kept);
}

TEST_CASE("flag watcher, host: the first save load of a session still decides (row 360)") {
  // Hosting from the title: no play as host before the load, so the group starts from the host's save.
  R360 t;
  t.w.set_loading(true);
  t.w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) CHECK(t.w.frame(t.store).empty());
  for (const auto& [k, v] : kR360Older) t.game.values[k] = v;
  t.w.frame(t.store);  // the save is in, still on the title
  t.w.set_scene(true);
  t.w.set_loading(false);
  std::vector<proto::FlagEntry> reset;
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) {
    for (const auto& m : decode(t.w.frame(t.store))) {
      if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
    }
  }
  CHECK_FALSE(reset.empty());
  CHECK(t.game.get(kR360Scene) == 0);
  CHECK(t.w.stats().kept_loads == 0);
}

TEST_CASE("flag watcher, host: after a new connection the first load decides again (row 360)") {
  R360 t;
  for (int i = 0; i < 3; ++i) t.w.frame(t.store);  // played in the old session
  t.w.reset();                                     // another session
  t.w.set_loading(true);
  t.w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) t.w.frame(t.store);
  for (const auto& [k, v] : kR360Older) t.game.values[k] = v;
  t.w.frame(t.store);  // the save is in, still on the title
  t.w.set_scene(true);
  t.w.set_loading(false);
  bool reset = false;
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) {
    for (const auto& m : decode(t.w.frame(t.store))) reset = reset || std::holds_alternative<proto::FlagReset>(m);
  }
  CHECK(reset);
  CHECK(t.w.stats().kept_loads == 0);
}

TEST_CASE("flag watcher, player: a guest's older save mid-session takes the group's progress back (row 360)") {
  FakeStore game;
  FakeStore& store = game;
  game.set(kR360Scene, 1);
  game.set(kR360Room, 1);
  FlagWatcher w(SharedFlags({kR360Scene, kR360Room}), FlagRole::player);
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kR360Scene, 1), entry(kR360Room, 1)}}));
  for (int i = 0; i < 3; ++i) w.frame(store);
  w.set_loading(true);
  w.set_scene(false);
  for (int i = 0; i < FlagWatcher::kTitleFrames; ++i) w.frame(store);
  game.set(kR360Scene, 0);
  game.set(kR360Room, 0);
  std::vector<proto::Message> all;
  for (auto& m : decode(w.frame(store))) all.push_back(std::move(m));
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 1; ++i) {
    for (auto& m : decode(w.frame(store))) all.push_back(std::move(m));
  }
  CHECK(game.get(kR360Scene) == 1);
  CHECK(game.get(kR360Room) == 1);
  for (const auto& m : all) {
    if (const auto* s = std::get_if<proto::FlagSet>(&m)) CHECK(s->flags.empty());
  }
}

TEST_CASE("flag watcher, host: the game's own load nodes: an older save mid-session is kept, a New Game decides (row 360)") {
  for (const bool new_game : {false, true}) {
    CAPTURE(new_game);
    R360 t;
    t.w.set_native_loads(true);
    for (int i = 0; i < 3; ++i) t.w.frame(t.store);  // play as host
    if (!new_game) t.w.note_save_load_start();       // the System menu's Load (a New Game has no load start)
    for (const auto& [k, v] : kR360Older) t.game.values[k] = v;
    t.w.note_save_loaded();
    bool reset = false;
    for (int i = 0; i <= FlagWatcher::kSettleFrames + 4; ++i) {
      for (const auto& m : decode(t.w.frame(t.store))) reset = reset || std::holds_alternative<proto::FlagReset>(m);
    }
    CHECK(reset == new_game);
    CHECK(t.game.get(kR360Scene) == (new_game ? 0u : 1u));
    CHECK(t.w.stats().kept_loads == (new_game ? 0u : 1u));
  }
}

TEST_CASE("flag watcher, host: the loaded slot's playthrough decides over the group check (row 360, review-a105-2)") {
  struct Case {
    const char* what;
    std::optional<bool> same_play;
    bool ahead;  // the save has the Hookshot the group lacks
    bool kept;
  };
  const std::vector<Case> cases{
      {"another file behind the group: it decides, not merged", false, false, false},
      {"our play's save with something new: kept, the new value sent", true, true, true},
      {"our play's save behind the group: kept", true, false, true},
      {"not known, behind the group: the group check keeps it", std::nullopt, false, true},
      {"not known, ahead in an item: the group check lets it decide", std::nullopt, true, false},
  };
  for (const Case& c : cases) {
    CAPTURE(c.what);
    R360 t;
    t.w.set_native_loads(true);
    if (c.ahead) t.game.values[kR360Hookshot] = entry(kR360Hookshot, 0, proto::FlagKind::int32);
    for (int i = 0; i < 3; ++i) t.w.frame(t.store);  // play as host
    t.w.note_save_load_start();
    auto older = kR360Older;
    if (c.ahead) {
      older.erase(older.begin());
      older.emplace_back(kR360Hookshot, entry(kR360Hookshot, 1, proto::FlagKind::int32));
      older.emplace_back(kR360Other, entry(kR360Other, 1));  // and a plain shared Bool the group lacks
    }
    for (const auto& [k, v] : older) t.game.values[k] = v;
    t.w.note_save_loaded(false, c.same_play);
    bool reset = false;
    std::vector<proto::FlagEntry> sent;
    for (int i = 0; i <= FlagWatcher::kSettleFrames + 4; ++i) {
      for (const auto& m : decode(t.w.frame(t.store))) {
        reset = reset || std::holds_alternative<proto::FlagReset>(m);
        if (const auto* s = std::get_if<proto::FlagState>(&m)) sent.insert(sent.end(), s->flags.begin(), s->flags.end());
      }
    }
    CHECK(reset == !c.kept);
    CHECK(t.w.stats().kept_loads == (c.kept ? 1u : 0u));
    CHECK(t.game.get(kR360Scene) == (c.kept ? 1u : 0u));
    if (c.kept && c.ahead) {
      CHECK(std::ranges::find(sent, entry(kR360Other, 1)) != sent.end());
    }
  }
}

// Row 669 (fix-boss-alive-send-lost-0141): the host's save load's FLAG_RESET refused in a drop. The reconnect's table
// goes as FLAG_RESET (a FLAG_SNAPSHOT only adds what the server lacks), and it is no new load for this game.
TEST_CASE("flag watcher, host: a refused save load's FLAG_RESET goes again as FLAG_RESET at the reconnect") {
  FakeStore store = game();
  store.set(kChest, 1);
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);  // in play
  w.request_table_reset();
  CHECK(w.table_owed());
  const auto sent = decode(w.frame(store));
  REQUIRE(sent.size() == 1);
  const auto* reset = std::get_if<proto::FlagReset>(&sent[0]);
  REQUIRE(reset);
  CHECK(reset->flags.size() == 4);
  CHECK_FALSE(w.table_owed());
  CHECK(w.stats().table_resets == 1);
  CHECK(w.stats().host_resets == 0);  // the load was counted when it was made
  CHECK_FALSE(w.take_reset());         // nothing for this game to clear again
  CHECK(w.frame(store).empty());       // sent once
}

TEST_CASE("flag watcher: a refused FLAG_RESET is dropped when we stop hosting") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  w.request_table_reset();
  w.set_role(FlagRole::player);
  w.set_role(FlagRole::host);
  w.request_snapshot();  // the next host change: a plain table again
  const auto sent = decode(w.frame(store));
  REQUIRE(sent.size() == 1);
  CHECK(std::holds_alternative<proto::FlagSnapshot>(sent[0]));
  CHECK(w.stats().table_resets == 0);
}

// ---- design-rogue-core P1d: a Trial of Courage run keeps flags local (set_run) ----

TEST_CASE("flag watcher: in a run nothing is sent and nothing received is written, after it a re-base sends nothing") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.set_run(true);
  CHECK(w.run());
  // The run file's values (the kit, picks) are the game's own: not sent.
  store.set(kChest, 1);
  store.set(kKey0, 1);
  CHECK(w.frame(store).empty());
  // A group value that comes meanwhile is not written into the run file.
  CHECK(w.receive(state({entry(kDoor, 1)})));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);
  CHECK(w.stats().run_kept == 1);  // rca-trial-outsider-flags-0144: kept for the story save
  CHECK(w.stats().run_dropped == 0);
  // Back in the story save (its values differ from the run file's): the re-base, nothing sent.
  store.set(kChest, 0);
  store.set(kKey0, 0);
  store.set(kKey1, 1);
  w.set_run(false);
  CHECK_FALSE(w.run());
  CHECK(w.frame(store).empty());
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 1);  // the group's door, given to the story save once home (nothing sent)
  // A change after it goes out as ever.
  store.set(kChest, 1);
  CHECK(only<proto::FlagSet>(w.frame(store)) == std::vector{entry(kChest, 1)});
}

// ---- rca-trial-outsider-flags-0144: what others stated in a run reaches the story save at home ----

TEST_CASE("rca-trial-outsider-flags-0144: a player's group value from the run is written once home, nothing sent") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);  // never into the run file
  w.set_run(false);
  CHECK(w.frame(store).empty());  // the story save's baseline
  CHECK(store.get(kDoor) == 0);
  CHECK(w.frame(store).empty());  // the away record, through apply_state
  CHECK(store.get(kDoor) == 1);
  CHECK(w.stats().away_given == 1);
  CHECK(w.stats().away_entries == 1);
  for (int i = 0; i < 5; ++i) CHECK(w.frame(store).empty());  // given once, never sent back
  CHECK(w.stats().away_given == 1);
}

TEST_CASE("review-0144-gl: a value that came live at home before the give is not turned back by the record") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(state({token_total(6)})));  // the group's total while we were in the run
  CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 5);
  w.set_run(false);
  CHECK(w.receive(state({token_total(4)})));  // newer, live: one spent since
  CHECK(w.frame(store).empty());              // handled live, then the baseline
  CHECK(store.tokens() == 4);
  CHECK(w.frame(store).empty());              // the record: 6 is older
  CHECK(w.stats().away_given == 1);
  CHECK(store.tokens() == 4);
  for (int i = 0; i < 3; ++i) CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 4);
}

TEST_CASE("review-0144-gl: a second run before the give: its newer value wins over one that came live between") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::player);
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(state({token_total(6)})));
  CHECK(w.frame(store).empty());
  w.set_run(false);
  CHECK(w.receive(state({token_total(4)})));  // live at home
  CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 4);
  w.set_run(true);                            // a run again before the record was given
  CHECK(w.receive(state({token_total(7)})));  // newer than both
  CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 4);
  w.set_run(false);
  CHECK(w.frame(store).empty());  // baseline
  CHECK(w.frame(store).empty());  // the record
  CHECK(store.tokens() == 7);
  CHECK(w.stats().away_given == 1);
}

TEST_CASE("rca-trial-outsider-flags-0144: host home from a run takes its client's value and adds a guest's count once") {
  TokenStore store = token_game();
  FlagWatcher w(SharedFlags({kChest, kDoor, kTokens}), FlagRole::host);
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(proto::FlagState{0, {entry(kDoor, 1)}}));  // our client's answer to an outsider's FLAG_SET
  CHECK(w.receive(proto::FlagState{2, {token_delta(1)}}));   // an outsider's count change, handed to our game
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);
  CHECK(store.tokens() == 5);
  w.set_run(false);
  CHECK(w.frame(store).empty());  // baseline
  const auto out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  const auto* st = std::get_if<proto::FlagState>(&out[0]);
  REQUIRE(st);
  CHECK(st->flags == std::vector{token_total(6)});  // the total, once; the door is the group's already
  CHECK(store.get(kDoor) == 1);
  CHECK(store.tokens() == 6);
  CHECK(w.stats().away_counts == 1);
  for (int i = 0; i < 5; ++i) CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 6);
}

TEST_CASE("rca-trial-outsider-flags-0144: the host's save load in our run is written exact at home and acked first") {
  constexpr FlagKey kMaxLife{0xfbe01da1u, 0};  // PlayerStatus.MaxLife, max
  FakeStore game_store;
  game_store.values[kMaxLife] = entry(kMaxLife, 16, proto::FlagKind::int32);
  ItemFlagStore store(game_store);
  FlagWatcher w(SharedFlags({kMaxLife}), FlagRole::player);
  w.receive(proto::FlagLoad{0xabcdu, 3});
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(proto::FlagReset{1, {entry(kMaxLife, 12, proto::FlagKind::int32)}, 7}));
  CHECK(w.frame(store).empty());
  CHECK(game_store.get(kMaxLife) == 16u);
  w.set_run(false);
  for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagSet>(m));  // baseline
  const auto out = decode(w.frame(store));
  REQUIRE_FALSE(out.empty());
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 7});  // before any FLAG_SET
  CHECK(game_store.get(kMaxLife) == 12u);  // exact: lowered
  CHECK(w.stats().away_exact == 1);
  // Our game's own 16 is not progress (the reset hold): nothing sent.
  for (int i = 0; i < 5; ++i) {
    for (const auto& m : decode(w.frame(store))) CHECK_FALSE(std::holds_alternative<proto::FlagSet>(m));
  }
}

TEST_CASE("rca-trial-outsider-flags-0144: the run file's flags never leave with the record") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.set_run(true);
  store.set(kChest, 1);  // the run file's chest
  CHECK(w.receive(state({entry(kDoor, 1)})));
  CHECK(w.frame(store).empty());
  store.set(kChest, 0);  // the story save
  w.set_run(false);
  std::vector<proto::FlagEntry> sent;
  for (int i = 0; i < 6; ++i) {
    const auto e = entries(w.frame(store));
    sent.insert(sent.end(), e.begin(), e.end());
  }
  CHECK(sent.empty());
  CHECK(store.get(kChest) == 0);
  CHECK(store.get(kDoor) == 1);
}

TEST_CASE("rca-trial-outsider-flags-0144: host since a change in the run: its owed table holds the record") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(state({entry(kDoor, 1)})));
  CHECK(w.frame(store).empty());
  w.set_role(FlagRole::host);  // the host left in our run
  w.request_snapshot();        // the server asks for our table
  CHECK(w.frame(store).empty());
  w.set_run(false);
  std::vector<proto::FlagSnapshot> tables;
  for (int i = 0; i < 4; ++i) {
    for (auto& m : decode(w.frame(store))) {
      if (auto* s = std::get_if<proto::FlagSnapshot>(&m)) tables.push_back(*s);
    }
  }
  REQUIRE(tables.size() == 1);
  CHECK(has(tables[0].flags, entry(kDoor, 1)));
}

TEST_CASE("rca-trial-outsider-flags-0144: a reconnect in the run: its join snapshot is applied at home, then acked") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.receive(proto::FlagLoad{0xabcdu, 2});
  w.frame(store);
  w.set_run(true);
  CHECK(w.receive(state({entry(kChest, 1)})));  // before the drop: the snapshot replaces it
  w.frame(store);
  w.reset();  // the reconnect
  CHECK(w.receive(proto::FlagLoad{0xabcdu, 5}));
  CHECK(w.receive(proto::FlagSnapshot{0, 1, {entry(kDoor, 1), entry(kChest, 1)}}));
  CHECK(w.frame(store).empty());
  CHECK(store.get(kDoor) == 0);
  w.set_run(false);
  w.frame(store);  // baseline (the claim of our number goes here)
  const auto out = decode(w.frame(store));
  REQUIRE_FALSE(out.empty());
  CHECK(std::get<proto::FlagLoad>(out[0]) == proto::FlagLoad{0xabcdu, 5});
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kChest) == 1);
  CHECK_FALSE(w.holding());
}

TEST_CASE("rca-trial-outsider-flags-0144: no run, no record: set_run(false) alone changes nothing") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  w.set_run(false);
  w.request_snapshot();
  const auto out = decode(w.frame(store));
  REQUIRE(out.size() == 1);
  CHECK(std::holds_alternative<proto::FlagSnapshot>(out[0]));  // not held back a frame
  CHECK(w.stats().away_given == 0);
  CHECK(w.stats().run_kept == 0);
}

TEST_CASE("flag watcher, host: the run file's load and the story save's load send no FLAG_RESET") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::host);
  w.frame(store);
  store.set(kDoor, 1);
  w.frame(store);
  w.set_run(true);   // (before the trip to the title)
  // The title, the run file loads (the door shut in it, a key given by the kit).
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  w.note_save_load_start();
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) CHECK(w.frame(store).empty());
  store.set(kDoor, 0);
  store.set(kKey0, 1);
  w.note_save_loaded();
  w.set_title(false);
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 2; ++i) CHECK(w.frame(store).empty());
  // The arena; then home: the title, the story save (door open, no key).
  w.set_loading(true);
  w.set_scene(false);
  w.set_title(true);
  w.note_save_load_start();
  for (int i = 0; i < FlagWatcher::kTitleFrames + 2; ++i) CHECK(w.frame(store).empty());
  store.set(kDoor, 1);
  store.set(kKey0, 0);
  w.note_save_loaded();
  w.set_title(false);
  w.set_scene(true);
  w.set_loading(false);
  for (int i = 0; i <= FlagWatcher::kSettleFrames + 2; ++i) CHECK(w.frame(store).empty());
  w.set_run(false);   // (after the story save's load window)
  for (int i = 0; i < 3; ++i) CHECK(w.frame(store).empty());
  CHECK(w.stats().host_resets == 0);
  CHECK_FALSE(w.take_reset());
}

// design-rush-no-end-0144 P2: the Boss Rush hall's lent pouch (lent_pouch.hpp), through the item store as in the hook.
namespace {

constexpr FlagKey kRpHoverGet{0x1109c920u, 0};     // IsGet.Armor_Adult_HoverBoot, any
constexpr FlagKey kRpSilverGlove{0x0012b8c0u, 0};  // PouchData.Armor_Adult_Gauntlet_Silver.StockNum, max
constexpr FlagKey kRpQuiverMid{0x3bb370e1u, 0};    // PouchData.Item_Quiver_Medium.StockNum, max
constexpr FlagKey kRpSmallQuiverGet{0x0a550531u, 0};  // IsGet.Item_Quiver_Small, any
constexpr FlagKey kRpMaxLife{0xfbe01da1u, 0};      // PlayerStatus.MaxLife, max
constexpr FlagKey kRpTokens{0x04735978u, 0};       // PouchData.Item_Token_Gold.StockNum, count

struct RushHall {
  FakeStore game;
  ItemFlagStore items{game};
  LentPouch pouch;
  RushHall() {
    for (FlagKey k : {kRpSilverGlove, kRpQuiverMid, kRpTokens}) game.values[k] = entry(k, 0, proto::FlagKind::int32);
    for (FlagKey k : {kRpHoverGet, kRpSmallQuiverGet}) game.values[k] = entry(k, 0);
    game.values[kRpMaxLife] = entry(kRpMaxLife, 12, proto::FlagKind::int32);
    game.set(kDoor, 0);
  }
  RushHall(const RushHall&) = delete;
  // One frame as the hook runs it: the pouch first, then the watcher through the view.
  std::vector<Outgoing> frame(FlagWatcher& w, std::optional<bool> hall) {
    (void)pouch.frame(items, hall);
    LentPouchStore view(items, pouch);
    return w.frame(view);
  }
  // The rush's swap: its lent pouch in (Hover Boots, Silver Gauntlets, a Medium Quiver, 32 life) or our own back.
  void lend() {
    game.set(kRpHoverGet, 1);
    game.values[kRpSilverGlove] = entry(kRpSilverGlove, 2, proto::FlagKind::int32);
    game.values[kRpQuiverMid] = entry(kRpQuiverMid, 1, proto::FlagKind::int32);
    game.values[kRpMaxLife] = entry(kRpMaxLife, 32, proto::FlagKind::int32);
  }
  void give_back(std::uint32_t own_glove = 0) {
    game.set(kRpHoverGet, 0);
    game.values[kRpSilverGlove] = entry(kRpSilverGlove, own_glove, proto::FlagKind::int32);
    game.values[kRpQuiverMid] = entry(kRpQuiverMid, 0, proto::FlagKind::int32);
    game.values[kRpMaxLife] = entry(kRpMaxLife, 12, proto::FlagKind::int32);
  }
};

SharedFlags rush_shared() { return SharedFlags({kRpHoverGet, kRpSilverGlove, kRpQuiverMid, kRpSmallQuiverGet, kRpMaxLife, kRpTokens, kDoor}); }

}  // namespace

TEST_CASE("rush pouch (i, k): the lent items are never sent, and our own pouch comes back with none of them") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::player);
  CHECK(h.frame(w, false).empty());  // outside: the baseline
  CHECK(h.frame(w, true).empty());   // EnemyMuseum: our own values taken
  CHECK(h.pouch.known());
  h.lend();
  for (int i = 0; i < 5; ++i) CHECK(h.frame(w, true).empty());
  CHECK(h.frame(w, std::nullopt).empty());  // a load: still in
  h.game.set(kDoor, 1);                     // not an item: shared as today
  CHECK(only<proto::FlagSet>(h.frame(w, true)) == std::vector{entry(kDoor, 1)});
  h.give_back();  // the game's own pouch back, just before the map load out
  CHECK(h.frame(w, true).empty());
  CHECK(h.frame(w, false).empty());
  CHECK_FALSE(h.pouch.on());
  for (int i = 0; i < 3; ++i) CHECK(h.frame(w, false).empty());
  CHECK(h.game.get(kRpHoverGet) == 0);
  CHECK(h.game.get(kRpSilverGlove) == 0);
  CHECK(h.game.get(kRpQuiverMid) == 0);
  CHECK(h.game.get(kRpMaxLife) == 12);
  CHECK(w.stats().changes_sent == 1);  // the door only
}

TEST_CASE("rush pouch (i): without the view the lent items go out (the bug it closes)") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::player);
  CHECK(w.frame(h.items).empty());
  h.lend();
  CHECK_FALSE(w.frame(h.items).empty());
}

TEST_CASE("rush pouch (j): a friend's real find while we are in the hall is ours once we are out") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::player);
  h.game.values[kRpTokens] = entry(kRpTokens, 3, proto::FlagKind::int32);
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, true).empty());
  h.lend();
  CHECK(h.frame(w, true).empty());
  CHECK(w.receive(state({entry(kRpSmallQuiverGet, 1), entry(kRpSilverGlove, 1, proto::FlagKind::int32),
                         entry(kRpTokens, 4, proto::FlagKind::int32)})));
  CHECK(h.frame(w, true).empty());
  CHECK(h.game.get(kRpSmallQuiverGet) == 0);  // not into the lent pouch
  CHECK(h.game.get(kRpSilverGlove) == 2);
  CHECK(h.game.get(kRpTokens) == 3);
  for (int i = 0; i < 3; ++i) CHECK(h.frame(w, true).empty());
  h.give_back();
  CHECK(h.frame(w, true).empty());
  CHECK(h.frame(w, false).empty());  // out: written now, not sent back
  CHECK(h.frame(w, false).empty());
  CHECK(h.game.get(kRpSmallQuiverGet) == 1);
  CHECK(h.game.get(kRpSilverGlove) == 1);
  CHECK(h.game.get(kRpTokens) == 4);
  CHECK(h.game.get(kRpHoverGet) == 0);
  CHECK(w.stats().changes_sent == 0);
}

TEST_CASE("rush pouch (l): a host in the museum still passes a guest's get on, and takes it once out") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::host);
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, true).empty());
  h.lend();
  CHECK(h.frame(w, true).empty());  // the host's lent items: no FLAG_STATE
  CHECK(w.receive(proto::FlagSet{2, {entry(kRpSmallQuiverGet, 1)}}));
  CHECK(only<proto::FlagState>(h.frame(w, true)) == std::vector{entry(kRpSmallQuiverGet, 1)});
  CHECK(h.game.get(kRpSmallQuiverGet) == 0);
  CHECK(h.frame(w, true).empty());
  h.give_back();
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, false).empty());
  CHECK(h.game.get(kRpSmallQuiverGet) == 1);
  CHECK(h.game.get(kRpHoverGet) == 0);
}

TEST_CASE("rush pouch: under the hook's hold store a waiting item is held, not a write failure (row 2207)") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::player);
  h.frame(w, false);
  h.game.set(kRpHoverGet, 1);
  h.frame(w, false);
  h.frame(w, true);
  LentPouchStore view(h.items, h.pouch);
  HoldFlagStore hold(view, [](FlagKey key) { return key == kDoor; });
  CHECK(hold.holds(kRpSmallQuiverGet));
  CHECK(hold.holds(kDoor));
  CHECK_FALSE(hold.holds(kChest));
  CHECK(hold.holds_exact(entry(kRpHoverGet, 0)));  // the hall takes no 0 either
  CHECK_FALSE(hold.holds_exact(entry(kDoor, 0)));  // the hold lets it through
  CHECK(hold.holds_exact(entry(kDoor, 1)));
  CHECK(w.receive(state({entry(kRpSmallQuiverGet, 1)})));
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kRpHoverGet, 0)}}}));
  const int frames = static_cast<int>(FlagWatcher::kFailureSayAt) + 10;
  for (int i = 0; i < frames; ++i) w.frame(hold);
  CHECK(h.game.get(kRpSmallQuiverGet) == 0);
  CHECK(h.game.get(kRpHoverGet) == 1);
  CHECK(w.stats().write_failures == 0);
  CHECK(w.stats().held_retries >= static_cast<std::uint64_t>(frames));
  CHECK(w.take_keeps_failing().empty());
  CHECK(hold.held() == 0);  // not this hold's: the dungeon log lines name its own only
  CHECK_FALSE(hold.write(entry(kRpSmallQuiverGet, 1)));
  CHECK(std::string_view(hold.refusal()).starts_with("LentPouchStore"));
  CHECK_FALSE(hold.write(entry(kDoor, 1)));
  CHECK(std::string_view(hold.refusal()).starts_with("HoldFlagStore"));
  h.frame(w, false);  // out
  CHECK(h.game.get(kRpSmallQuiverGet) == 1);
  CHECK(h.game.get(kRpHoverGet) == 0);
}

TEST_CASE("rush pouch: a host in the hall answers a guest's find with it under the hold store (row 2207)") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::host);
  h.frame(w, false);
  h.frame(w, true);
  LentPouchStore view(h.items, h.pouch);
  HoldFlagStore hold(view, nullptr);
  CHECK(w.receive(proto::FlagSet{2, {entry(kRpSmallQuiverGet, 1)}}));
  // Before, the hall's hold was hidden: answered with the host's old 0, and the find was dropped here.
  CHECK(only<proto::FlagState>(w.frame(hold)) == std::vector{entry(kRpSmallQuiverGet, 1)});
  CHECK(h.game.get(kRpSmallQuiverGet) == 0);
  h.frame(w, false);
  CHECK(h.game.get(kRpSmallQuiverGet) == 1);
}

TEST_CASE("rush pouch: inside the hall with no own values known (join, relaunch, save load), nothing is sent or taken") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::player);
  h.lend();                          // the first scene we ever read is a rush stage, lent pouch in
  CHECK(h.frame(w, true).empty());
  CHECK(h.pouch.on());
  CHECK_FALSE(h.pouch.known());
  CHECK(w.receive(state({entry(kRpSmallQuiverGet, 1)})));
  CHECK(h.frame(w, true).empty());
  CHECK(h.game.get(kRpSmallQuiverGet) == 0);
  h.game.values[kRpSilverGlove] = entry(kRpSilverGlove, 3, proto::FlagKind::int32);  // anything: never read
  CHECK(h.frame(w, true).empty());
  h.give_back(1);  // our own: Silver Gauntlets 1
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, false).empty());
  CHECK(h.game.get(kRpSmallQuiverGet) == 1);
  CHECK(h.game.get(kRpSilverGlove) == 1);  // our own, not lowered
  CHECK(h.game.get(kRpHoverGet) == 0);
  CHECK(w.stats().changes_sent == 0);
}

TEST_CASE("rush pouch: a save load inside the hall forgets our own values, outside they are known again") {
  RushHall h;
  FlagWatcher w(rush_shared(), FlagRole::player);
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, true).empty());
  REQUIRE(h.pouch.known());
  h.lend();
  h.pouch.forget();  // Try Again, or quit and load inside
  CHECK(h.frame(w, std::nullopt).empty());
  CHECK(h.pouch.on());
  CHECK_FALSE(h.pouch.known());
  CHECK(h.frame(w, true).empty());
  h.give_back();
  CHECK(h.frame(w, false).empty());
  CHECK_FALSE(h.pouch.on());
  h.pouch.forget();  // a save load outside: the next outside scene knows them again
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, true).empty());
  CHECK(h.pouch.known());
  h.lend();
  CHECK(h.frame(w, true).empty());
  CHECK(w.stats().changes_sent == 0);
}

TEST_CASE("rush pouch: the host's save load inside the hall lands exactly once we are out") {
  RushHall h;
  h.game.values[kRpSilverGlove] = entry(kRpSilverGlove, 1, proto::FlagKind::int32);
  FlagWatcher w(rush_shared(), FlagRole::player);
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, true).empty());
  h.lend();
  CHECK(h.frame(w, true).empty());
  CHECK(w.receive(proto::Message{proto::FlagReset{1, {entry(kRpSmallQuiverGet, 1), entry(kRpSilverGlove, 1, proto::FlagKind::int32)}}}));
  (void)h.frame(w, true);  // the load's ack only
  CHECK(h.game.get(kRpSmallQuiverGet) == 0);
  CHECK(h.game.get(kRpSilverGlove) == 2);  // the lent pouch is not touched
  h.give_back(1);
  CHECK(h.frame(w, false).empty());
  CHECK(h.frame(w, false).empty());
  CHECK(h.game.get(kRpSmallQuiverGet) == 1);
  CHECK(h.game.get(kRpSilverGlove) == 1);
  CHECK(h.game.get(kRpHoverGet) == 0);
  CHECK(w.stats().changes_sent == 0);
}


// fix-small-keys-join-0151 (owner 12-20: "small keys disappear when another player joins"): a game that joins while
// its own game is in a load window. Its join snapshot's count total was written plus (game now - last_) as "our
// change not sent yet", but in a load window the diff leaves a count's last_ unjudged: the joiner's own-save change
// went into the total and, once the window ended, out as a count delta: the host and every guest lost those keys.
namespace {
struct Joiner {
  FakeStore game;
  ItemFlagStore store{game};
  FlagWatcher w;
  DungeonRow r;
  Joiner(const DungeonRow& row, int own_keys)
      : w(SharedFlags({row.keys, row.boss_key, row.map, row.compass}), FlagRole::player), r(row) {
    keys(own_keys);
    for (FlagKey k : {r.boss_key, r.map, r.compass}) game.set(k, 0);
    w.set_native_loads(true);
  }
  void keys(int n) { game.values[r.keys] = entry(r.keys, static_cast<std::uint32_t>(n), proto::FlagKind::int32); }
  int keys() const { return static_cast<int>(game.get(r.keys)); }
  // The server's table: the group's count, no boss key, map or compass.
  std::vector<proto::FlagEntry> table(int n) const {
    return {entry(r.keys, static_cast<std::uint32_t>(n), proto::FlagKind::int32), entry(r.boss_key, 0),
            entry(r.map, 0), entry(r.compass, 0)};
  }
};
// The host, a guest already in, and the joiner: each one's messages handed to the others as the server would.
void run3(TwoGames& t, Joiner& j, int frames = 4) {
  for (int i = 0; i < frames; ++i) {
    for (const auto& o : t.guest.frame(t.guest_store)) CHECK(t.host.receive(o.bytes));
    for (const auto& o : j.w.frame(j.store)) CHECK(t.host.receive(o.bytes));
    for (const auto& o : t.host.frame(t.host_store)) {
      CHECK(t.guest.receive(o.bytes));
      CHECK(j.w.receive(o.bytes));
    }
  }
}
}  // namespace

TEST_CASE("dungeon items: a join snapshot that lands in the joiner's load window takes no key from the group, every dungeon (fix-small-keys-join-0151)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 2);
    t.run();
    REQUIRE(t.keys(t.guest_game) == 2);
    Joiner j(r, 3);  // its own save: 3 keys in this dungeon
    for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) j.w.frame(j.store);
    j.w.set_loading(true);  // a load (no Link read): its count moves, unjudged
    run3(t, j, 1);
    j.keys(1);
    run3(t, j, 1);
    j.w.receive(proto::FlagSnapshot{0, 1, j.table(2)});  // the join snapshot, in the window
    run3(t, j, 2);
    j.w.set_loading(false);
    run3(t, j, FlagWatcher::kSettleFrames + 6);
    CHECK(t.keys(t.host_game) == 2);  // before: 0 (the joiner's 3 -> 1 sent as -2)
    CHECK(t.keys(t.guest_game) == 2);
    CHECK(j.keys() == 2);  // the joiner takes the group's count
    CHECK(j.w.stats().snapshot_counts_rebased == 1);
    // From there the joiner's play counts as anyone's: a key used on a door.
    j.keys(1);
    run3(t, j);
    CHECK(t.keys(t.host_game) == 1);
    CHECK(t.keys(t.guest_game) == 1);
  }
}

TEST_CASE("dungeon items: a key the joiner uses while its join snapshot is held still counts (fix-small-keys-join-0151)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 2);
    t.run();
    Joiner j(r, 2);
    for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) j.w.frame(j.store);
    const auto table = j.table(2);
    j.w.receive(proto::FlagSnapshot{0, 2, {table[0], table[1]}});
    run3(t, j, 1);
    REQUIRE(j.w.holding());
    j.keys(1);  // out of any load window: our play, not sent yet
    run3(t, j, 1);
    j.w.receive(proto::FlagSnapshot{1, 2, {table[2], table[3]}});
    run3(t, j, 6);
    CHECK(t.keys(t.host_game) == 1);
    CHECK(t.keys(t.guest_game) == 1);
    CHECK(j.keys() == 1);
  }
}


// fix-rehost-small-keys-0152 (rows 2176, 2177: "deleted all of our small keys when rehosting"): a guest whose watcher
// is kept over the reconnect judged its counts against the old session's.
TEST_CASE("dungeon items: a guest back in a room hosted again takes the host's keys, and sends none of the old room's (fix-rehost-small-keys-0152)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 4);
    t.run();
    Joiner j(r, 4);
    j.w.receive(proto::FlagLoad{1, 0});  // the first room
    j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
    run3(t, j, 4);
    REQUIRE(j.keys() == 4);
    // The host is gone; our game's count moves meanwhile. Then the host hosts again from its save (4 keys).
    j.keys(1);
    j.w.reset();
    run3(t, j, 2);  // connected, the room and its snapshot not in yet
    CHECK(t.keys(t.host_game) == 4);  // before: 1
    j.w.receive(proto::FlagLoad{2, 0});
    run3(t, j, 2);
    j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
    run3(t, j, 6);
    CHECK(t.keys(t.host_game) == 4);
    CHECK(t.keys(t.guest_game) == 4);
    CHECK(j.keys() == 4);
    j.keys(3);  // from there our play counts
    run3(t, j);
    CHECK(t.keys(t.host_game) == 3);
    CHECK(t.keys(t.guest_game) == 3);
  }
}

TEST_CASE("dungeon items: a key used in a short drop of the same room still counts (fix-rehost-small-keys-0152)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 4);
    t.run();
    Joiner j(r, 4);
    j.w.receive(proto::FlagLoad{1, 0});
    j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
    run3(t, j, 4);
    j.keys(3);
    j.w.reset();
    run3(t, j, 2);
    j.w.receive(proto::FlagLoad{1, 0});
    j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
    run3(t, j, 6);
    CHECK(t.keys(t.host_game) == 3);
    CHECK(t.keys(t.guest_game) == 3);
    CHECK(j.keys() == 3);
  }
}

TEST_CASE("dungeon items: a kept watcher that gets no join snapshot judges its counts again (fix-rehost-small-keys-0152)") {
  const DungeonRow r = dungeon_rows()[0];
  TwoGames t(r);
  t.keys(t.host_game, 4);
  t.run();
  Joiner j(r, 4);
  for (int i = 0; i < 4; ++i) j.w.frame(j.store);
  j.w.reset();
  for (int i = 0; i < static_cast<int>(FlagWatcher::kHoldMaxFrames) + 2; ++i) j.w.frame(j.store);
  j.keys(3);
  run3(t, j);
  CHECK(t.keys(t.host_game) == 3);
}

// fix-trial-home-count-wait-0152: home from a Trial of Courage run is no reconnect: no join snapshot comes, so no wait.
TEST_CASE("dungeon items: a key used just after a run is sent at once (fix-trial-home-count-wait-0152)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 4);
    t.run();
    Joiner j(r, 4);
    run3(t, j, FlagWatcher::kSettleFrames + 4);
    j.w.set_run(true);
    j.keys(0);  // the run file's
    run3(t, j, 3);
    j.keys(4);  // the story save
    j.w.set_run(false);
    run3(t, j, 1);  // the baseline
    CHECK(t.keys(t.host_game) == 4);
    j.keys(3);
    const auto sent = entries(j.w.frame(j.store));
    CHECK(std::ranges::count_if(sent, [&](const proto::FlagEntry& e) { return e.key == r.keys; }) == 1);
  }
}

TEST_CASE("dungeon items: a reconnect in a run: the room's keys are taken at home, then our play counts at once (fix-trial-home-count-wait-0152)") {
  for (const std::uint32_t room : {1u, 2u}) {  // the same room; one hosted again
    for (const bool in_run : {true, false}) {  // the join snapshot in the run; live at home
      CAPTURE(room);
      CAPTURE(in_run);
      const DungeonRow r = dungeon_rows()[0];
      TwoGames t(r);
      t.keys(t.host_game, 4);
      t.run();
      Joiner j(r, 4);
      j.w.receive(proto::FlagLoad{1, 0});
      j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
      run3(t, j, FlagWatcher::kSettleFrames + 4);
      REQUIRE(j.keys() == 4);
      j.w.set_run(true);
      j.keys(0);
      run3(t, j, 2);
      j.w.reset();
      t.keys(t.host_game, 3);  // meanwhile the group used one
      t.run();
      j.w.receive(proto::FlagLoad{room, 0});
      if (in_run) j.w.receive(proto::FlagSnapshot{0, 1, j.table(3)});
      run3(t, j, 2);
      j.keys(4);  // the story save
      j.w.set_run(false);
      run3(t, j, 1);
      if (!in_run) j.w.receive(proto::FlagSnapshot{0, 1, j.table(3)});
      run3(t, j, 3);
      CHECK(t.keys(t.host_game) == 3);
      CHECK(j.keys() == 3);
      j.keys(2);
      run3(t, j, 2);
      CHECK(t.keys(t.host_game) == 2);
      CHECK(t.keys(t.guest_game) == 2);
      CHECK(j.keys() == 2);
    }
  }
}

TEST_CASE("dungeon items: a load in a drop before a run is not judged at a later drop (fix-trial-home-count-wait-0152)") {
  const DungeonRow r = dungeon_rows()[0];
  TwoGames t(r);
  t.keys(t.host_game, 4);
  t.run();
  Joiner j(r, 4);
  j.w.receive(proto::FlagLoad{1, 0});
  j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
  run3(t, j, FlagWatcher::kSettleFrames + 4);
  j.w.frame_away(j.store, false);
  j.w.frame_away(j.store, true);  // a load began in the drop
  j.w.reset();
  j.w.set_run(true);  // the run starts before the join snapshot
  run3(t, j, 2);
  j.keys(2);  // the story save
  t.keys(t.host_game, 2);
  t.run();
  j.w.set_run(false);
  run3(t, j, 4);
  REQUIRE(t.keys(t.host_game) == 2);
  j.w.reset();  // a short drop, a key used in it
  j.keys(1);
  run3(t, j, 1);
  j.w.receive(proto::FlagLoad{1, 0});
  j.w.receive(proto::FlagSnapshot{0, 1, j.table(2)});
  run3(t, j, 4);
  CHECK(t.keys(t.host_game) == 1);
  CHECK(j.keys() == 1);
}

TEST_CASE("dungeon items: the group's keys refused at the end of a guest's save load wait, the save's are not sent (fix-rehost-small-keys-0152)") {
  for (const DungeonRow& r : dungeon_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 4);
    t.run();
    Joiner j(r, 4);
    for (int i = 0; i < 4; ++i) j.w.frame(j.store);
    j.w.note_save_load_start();
    run3(t, j, 1);
    j.keys(1);  // an older save
    j.w.note_save_loaded();
    run3(t, j, 1);
    j.game.no_room.insert(r.keys);
    run3(t, j, FlagWatcher::kSettleFrames + 6);
    CHECK(t.keys(t.host_game) == 4);  // before: 1
    j.game.no_room.clear();
    run3(t, j, 4);
    CHECK(j.keys() == 4);
    CHECK(t.keys(t.host_game) == 4);
    CHECK(t.keys(t.guest_game) == 4);
  }
}

TEST_CASE("dungeon items: the counts are said at a join, a save load and a change (fix-rehost-small-keys-0152)") {
  const DungeonRow r = dungeon_rows()[0];
  const std::string dungeon = r.name.substr(std::string_view("DungeonInfo.").size());
  TwoGames t(r);
  t.keys(t.host_game, 4);
  t.run();
  Joiner j(r, 2);
  j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
  j.w.frame(j.store);
  const auto said = [&](FlagWatcher& w, const std::string& text) {
    const auto lines = w.take_progress_lines();
    return std::count_if(lines.begin(), lines.end(),
                         [&](const std::string& l) { return l.find(text) != std::string::npos; });
  };
  const std::string keys = dungeon + ".SmallKeyNum ";
  CHECK(said(j.w, "the join snapshot has " + keys + "4; our game had " + keys + "2") == 1);
  t.host.take_progress_lines();
  j.keys(3);
  run3(t, j);
  CHECK(said(j.w, keys + "4 -> 3 (spend: our own game") == 1);
  CHECK(said(t.host, keys + "4 -> 3 (spend: another player's game") == 1);
  j.keys(4);
  run3(t, j);
  CHECK(said(j.w, "our game got " + keys + "3 -> 4") == 1);
  CHECK(said(t.host, "got " + keys + "3 -> 4") == 1);
}

// Every shared count: the 14 dungeons' keys, the gold Skulltula tokens and the heart pieces (the other items of a row
// are the first dungeon's).
std::vector<DungeonRow> count_rows() {
  std::vector<DungeonRow> rows = dungeon_rows();
  for (const std::string_view name : {"PouchData.Item_Token_Gold.StockNum", "PouchData.Obj_Heart_Piece.StockNum"}) {
    DungeonRow row = rows.front();
    row.name = std::string(name);
    bool found = false;
    for (const ItemFlag& item : item_flags()) {
      if (item.name != name) continue;
      row.keys = FlagKey{item.hash, 0};
      found = true;
    }
    REQUIRE(found);
    rows.push_back(row);
  }
  return rows;
}

// Player log (rows 2176, 2177): on a second join of one run the title screen went, the game cleared its flags (maps and
// floors "went back here ... put back") and only then its load node started, the old Link still read.
TEST_CASE("dungeon items: the flags cleared between the title's going and the save load send no key as used (fix-rehost-small-keys-0152)") {
  for (const DungeonRow& r : count_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.keys(t.host_game, 4);
    t.run();
    Joiner j(r, 0);
    j.w.set_native_loads(true);
    const auto frames = [&](bool title, int n) {
      for (int i = 0; i < n; ++i) {
        j.w.set_title(title);
        j.w.set_loading(title);  // Link reads as soon as the title is gone
        run3(t, j, 1);
      }
    };
    frames(true, 20);
    j.w.receive(proto::FlagLoad{1, 0});
    j.w.receive(proto::FlagSnapshot{0, 1, j.table(4)});
    frames(true, 30);
    REQUIRE(j.keys() == 4);
    frames(false, FlagWatcher::kSettleFrames + 5);
    j.keys(0);
    frames(false, 10);
    CHECK(t.keys(t.host_game) == 4);  // before: 0
    j.w.note_save_load_start();
    frames(false, 5);
    j.keys(4);  // the host's save
    j.w.note_save_loaded();
    frames(false, FlagWatcher::kSettleFrames + 30);
    CHECK(t.keys(t.host_game) == 4);
    CHECK(t.keys(t.guest_game) == 4);
    CHECK(j.keys() == 4);
    j.keys(3);  // play counts again
    frames(false, 5);
    CHECK(t.keys(t.host_game) == 3);
  }
}

TEST_CASE("dungeon items: the host's own flags cleared before its save load take no key from the guests (fix-rehost-small-keys-0152)") {
  for (const DungeonRow& r : count_rows()) {
    CAPTURE(r.name);
    TwoGames t(r);
    t.host.set_native_loads(true);
    t.keys(t.host_game, 4);
    t.run();
    REQUIRE(t.keys(t.guest_game) == 4);
    const auto frames = [&](bool title, int n) {
      for (int i = 0; i < n; ++i) {
        t.host.set_title(title);
        t.host.set_loading(title);
        t.run(1);
      }
    };
    frames(true, 20);
    frames(false, FlagWatcher::kSettleFrames + 5);
    t.keys(t.host_game, 0);
    frames(false, 10);
    CHECK(t.keys(t.guest_game) == 4);  // before: 0
    t.host.note_save_load_start();
    frames(false, 5);
    t.keys(t.host_game, 4);
    t.host.note_save_loaded();
    frames(false, FlagWatcher::kSettleFrames + 30);
    CHECK(t.keys(t.host_game) == 4);
    CHECK(t.keys(t.guest_game) == 4);
  }
}

TEST_CASE("dungeon items: a title that ends in no load holds our counts for a bounded time (fix-rehost-small-keys-0152)") {
  const DungeonRow r = dungeon_rows()[0];
  TwoGames t(r);
  t.keys(t.host_game, 4);
  t.run();
  Joiner j(r, 4);
  j.w.set_native_loads(true);
  j.w.set_title(true);
  j.w.set_loading(true);
  for (int i = 0; i < 5; ++i) j.w.frame(j.store);
  j.w.set_title(false);
  j.w.set_loading(false);
  for (std::uint64_t i = 0; i < FlagWatcher::kNativeLoadMaxFrames + FlagWatcher::kSettleFrames + 5; ++i) j.w.frame(j.store);
  j.keys(3);
  run3(t, j);
  CHECK(t.keys(t.host_game) == 3);
}

// ---- design-progress-loss-0152 phase 2: count changes in a load window (H2) and at a run's start (H3), a pickup's 0 in
// the whole-table reset (H5) ----

namespace {
// The host's game loads a save; a guest finds one key of the 3 (the group had 2) while it does.
struct KeyInLoad {
  TwoGames t{dungeon_rows()[0]};
  // As the session gives them: a guest's FLAG_SET as it is, or its count changes handed over by our client.
  bool by_client = false;

  explicit KeyInLoad(bool client) : by_client(client) {
    t.keys(t.host_game, 2);
    frames(6);
    REQUIRE(t.keys(t.guest_game) == 2);
  }
  void frames(int n) {
    for (int i = 0; i < n; ++i) {
      for (const auto& m : decode(t.guest.frame(t.guest_store))) {
        const auto* set = std::get_if<proto::FlagSet>(&m);
        if (by_client && set != nullptr) {
          CHECK(t.host.receive(proto::FlagState{2, set->flags}));
        } else {
          CHECK(t.host.receive(m));
        }
      }
      for (const auto& o : t.host.frame(t.host_store)) {
        if (TwoGames::own_change(o)) continue;
        CHECK(t.guest.receive(o.bytes));
      }
    }
  }
  void guest_finds() { t.keys(t.guest_game, t.keys(t.guest_game) + 1); }
  void load(int saved, bool late, bool retry, std::optional<bool> same_play) {
    t.host.note_save_load_start();
    frames(3);
    if (!late) guest_finds();
    frames(3);
    t.keys(t.host_game, saved);
    t.host.note_save_loaded(retry, same_play);
    if (late) guest_finds();  // (it comes in the frame the save is in)
    frames(FlagWatcher::kSettleFrames + 10);
  }
};
}  // namespace

TEST_CASE("dungeon items: a key found while the host loads by Try Again or a kept save is there for both (H2)") {
  for (const bool client : {false, true}) {
    for (const bool late : {false, true}) {
      for (const bool retry : {false, true}) {
        CAPTURE(client);
        CAPTURE(late);
        CAPTURE(retry);
        KeyInLoad k(client);
        k.load(0, late, retry, true);
        CHECK(k.t.host.stats().host_resets == 0);
        CHECK(k.t.keys(k.t.host_game) == 3);
        CHECK(k.t.keys(k.t.guest_game) == 3);
        CHECK(k.t.host.stats().counts_waited == 1);
        CHECK(k.t.host.stats().counts_dropped == 0);
        // Play goes on from there: a key used counts once.
        k.t.keys(k.t.guest_game, 2);
        k.frames(4);
        CHECK(k.t.keys(k.t.host_game) == 2);
        CHECK(k.t.keys(k.t.guest_game) == 2);
      }
    }
  }
}

TEST_CASE("dungeon items: a key found before the host's deciding save was in goes, and its finder is told the count (H2)") {
  for (const bool client : {false, true}) {
    for (const int saved : {0, 2}) {  // 2: the count the group had, which the load does not move
      CAPTURE(client);
      CAPTURE(saved);
      KeyInLoad k(client);
      k.load(saved, /*late=*/false, false, false);
      CHECK(k.t.keys(k.t.host_game) == saved);
      CHECK(k.t.keys(k.t.guest_game) == saved);
      CHECK(k.t.host.stats().counts_dropped == 1);
    }
  }
}

TEST_CASE("dungeon items: a key found once the host's deciding save was in counts on top of it (H2)") {
  // Its chest's Bool is written into the loaded game and stays: the key must too.
  for (const bool client : {false, true}) {
    CAPTURE(client);
    KeyInLoad k(client);
    k.load(1, /*late=*/true, false, false);
    CHECK(k.t.keys(k.t.host_game) == 2);
    CHECK(k.t.keys(k.t.guest_game) == 2);
    CHECK(k.t.host.stats().counts_dropped == 0);
  }
}

TEST_CASE("dungeon items: a key found while the host goes through a door is added once its Link is back (H2)") {
  KeyInLoad k(true);
  k.t.host.set_loading(true);
  k.frames(3);
  k.guest_finds();
  k.frames(20);
  CHECK(k.t.keys(k.t.host_game) == 2);  // no sign yet whether a save load comes in this window
  CHECK(k.t.keys(k.t.guest_game) == 3);  // its own game keeps it meanwhile
  k.t.host.set_loading(false);
  k.frames(2);
  CHECK(k.t.keys(k.t.host_game) == 3);  // not after the settle: at once
  CHECK(k.t.keys(k.t.guest_game) == 3);
  const auto got = k.t.host.take_received();  // still named to the player who found it
  CHECK(std::ranges::any_of(got, [&](const auto& r) { return r.key == k.t.r.keys && r.from == 2; }));
}

TEST_CASE("dungeon items: a key found and used in the host's load leaves the count, both ways of getting it (H2)") {
  for (const bool client : {false, true}) {
    KeyInLoad k(client);
    k.t.host.set_loading(true);
    k.frames(2);
    k.guest_finds();
    k.frames(2);
    k.t.keys(k.t.guest_game, 2);
    k.frames(2);
    k.t.host.set_loading(false);
    k.frames(FlagWatcher::kSettleFrames + 4);
    CHECK(k.t.keys(k.t.host_game) == 2);
    CHECK(k.t.keys(k.t.guest_game) == 2);
  }
}

TEST_CASE("flag watcher: a host's waiting count change is not kept when it stops hosting (H2)") {
  // Its player's client sends it again to the new host (Client::on_host): ours too would count it twice.
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  w.frame(store);
  w.set_loading(true);
  w.frame(store);
  CHECK(w.receive(proto::FlagState{2, {token_delta(1)}}));
  w.frame(store);
  CHECK(store.tokens() == 5);
  w.set_role(FlagRole::player);
  w.set_loading(false);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 5);
}

TEST_CASE("flag watcher, host: what waited for our game at a run's start reaches the story save (H3)") {
  TokenStore store = token_game();
  FlagWatcher w(SharedFlags({kChest, kDoor, kTokens}), FlagRole::host);
  w.frame(store);
  SUBCASE("refused writes: a count change and a door") {
    store.no_room.insert(kTokens);
    store.no_room.insert(kDoor);
    CHECK(w.receive(proto::FlagSet{2, {entry(kDoor, 1), token_delta(1)}}));
    w.frame(store);
  }
  SUBCASE("a count change that came in the load the run starts with") {
    w.set_loading(true);
    w.frame(store);
    CHECK(w.receive(proto::FlagState{2, {entry(kDoor, 1), token_delta(1)}}));
    w.frame(store);
    store.set(kDoor, 0);  // (the story save has it from the group again below)
    w.set_loading(false);
    CHECK(store.tokens() == 5);
  }
  w.set_run(true);
  store.no_room.clear();
  for (int i = 0; i < 5; ++i) CHECK(w.frame(store).empty());
  CHECK(store.tokens() == 5);  // the run file's: untouched
  CHECK(w.receive(proto::FlagState{3, {token_delta(1)}}));  // and one more while in it
  CHECK(w.frame(store).empty());
  w.set_run(false);
  std::vector<proto::FlagEntry> sent;
  for (int i = 0; i < FlagWatcher::kSettleFrames + 6; ++i) {
    for (const auto& m : decode(w.frame(store))) {
      const auto* st = std::get_if<proto::FlagState>(&m);
      REQUIRE(st);
      sent.insert(sent.end(), st->flags.begin(), st->flags.end());
    }
  }
  CHECK(store.tokens() == 7);
  CHECK(std::ranges::count(sent, token_total(7)) == 1);
  CHECK(w.stats().away_counts == 1);  // one count, both changes in it
}

TEST_CASE("flag watcher, player: a held group value at a run's start is written once home (H3)") {
  FakeStore store = game();
  FlagWatcher w(shared(), FlagRole::player);
  w.frame(store);
  store.no_room.insert(kDoor);
  store.no_room.insert(kKey0);
  CHECK(w.receive(proto::FlagReset{1, {entry(kDoor, 1)}}));
  CHECK(w.receive(state({entry(kKey0, 1)})));
  w.frame(store);
  w.set_run(true);
  store.no_room.clear();
  for (int i = 0; i < 3; ++i) w.frame(store);
  CHECK(store.get(kDoor) == 0);
  w.set_run(false);
  for (int i = 0; i < 4; ++i) w.frame(store);
  CHECK(store.get(kDoor) == 1);
  CHECK(store.get(kKey0) == 1);
}

TEST_CASE("flag watcher, host: the whole-table reset takes back a pickup the group had, not one it never had (H5)") {
  constexpr FlagKey had = FlagKey::key64_flag(0x5151ull);
  constexpr FlagKey never = FlagKey::key64_flag(0x5252ull);
  constexpr FlagKey saved = FlagKey::key64_flag(0x5353ull);
  FakeStore store = game();
  store.set(had, 1);
  store.set(never, 0);
  store.set(saved, 1);
  FlagWatcher w(shared(), FlagRole::host);
  for (const FlagKey k : {had, never, saved}) CHECK(w.share_pickup(k));
  w.set_native_loads(true);
  for (int i = 0; i < 3; ++i) w.frame(store);
  w.reset();  // hosted again: the table is asked for on the title
  w.set_title(true);
  w.set_loading(true);
  w.request_snapshot();
  for (int i = 0; i < 5; ++i) w.frame(store);
  w.set_title(false);
  w.note_save_load_start();
  w.frame(store);
  store.set(had, 0);  // the older save
  w.note_save_loaded();
  const auto reset_of = [](const std::vector<proto::Message>& all) {
    std::vector<proto::FlagEntry> flags;
    for (const auto& m : all) {
      if (const auto* r = std::get_if<proto::FlagReset>(&m)) flags.insert(flags.end(), r->flags.begin(), r->flags.end());
    }
    return flags;
  };
  const auto check = [&](const std::vector<proto::FlagEntry>& flags) {
    CHECK(std::ranges::find(flags, entry(had, 0)) != flags.end());
    CHECK(std::ranges::find(flags, entry(saved, 1)) != flags.end());
    CHECK(std::ranges::none_of(flags, [&](const auto& e) { return e.key == never; }));
  };
  const auto first = reset_of(decode(link_back(w, store)));
  check(first);
  // Refused in a drop: sent again whole, that 0 still in it.
  w.request_table_reset();
  check(reset_of(decode(w.frame(store))));

  // A guest that plays on has the pickup back to take.
  FakeStore theirs = game();
  for (const FlagKey k : {had, never, saved}) theirs.set(k, k == had ? 1 : 0);
  FlagWatcher g(shared(), FlagRole::player);
  for (const FlagKey k : {had, never, saved}) CHECK(g.share_pickup(k));
  g.frame(theirs);
  CHECK(g.receive(proto::FlagReset{1, first}));
  g.frame(theirs);
  CHECK(theirs.get(had) == 0);
  CHECK(theirs.get(saved) == 1);
}

// ---- design-progress-loss-0152 phase 3: the host acks a count change once its game has it (FLAG_DELTA) ----

namespace {
proto::FlagDelta token_change(std::uint32_t seq, std::int32_t by) { return {2, 0xabcdu, seq, 0, token_delta(by)}; }

// The acks and the tokens' totals of one frame's messages, in order: an ack as {seq, total}, a total as {0, total}.
std::vector<std::pair<std::uint32_t, std::int32_t>> settled(const std::vector<Outgoing>& out) {
  std::vector<std::pair<std::uint32_t, std::int32_t>> list;
  for (const auto& m : decode(out)) {
    if (const auto* ack = std::get_if<proto::FlagDeltaAck>(&m)) {
      CHECK(ack->to_player == 2);
      CHECK(ack->stream == 0xabcdu);
      CHECK(ack->entry.kind == proto::FlagKind::int32);
      list.emplace_back(ack->seq, static_cast<std::int32_t>(ack->entry.value));
    } else if (const auto* state = std::get_if<proto::FlagState>(&m)) {
      for (const auto& e : state->flags) {
        if (e.key == kTokens) list.emplace_back(0, static_cast<std::int32_t>(e.value));
      }
    }
  }
  return list;
}
using Settled = std::vector<std::pair<std::uint32_t, std::int32_t>>;
}  // namespace

TEST_CASE("count acks: with the new total, before the FLAG_STATE of it") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  w.frame(store);
  CHECK(w.receive(token_change(1, 1)));
  CHECK(settled(w.frame(store)) == Settled{{1, 6}, {0, 6}});
  store.tokens(5);  // our game used one as another came: the total does not move, the answer still goes
  CHECK(w.receive(token_change(2, 1)));
  CHECK(settled(w.frame(store)) == Settled{{2, 6}, {0, 6}});
  CHECK(w.frame(store).empty());
  FlagWatcher player(token_shared(), FlagRole::player);
  CHECK_FALSE(player.receive(token_change(3, 1)));
}

TEST_CASE("count acks: not while the change waits for a held write, a load or a run") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  w.frame(store);
  Settled got;
  const auto frames = [&](int n) {
    for (int i = 0; i < n; ++i) {
      for (const auto& s : settled(w.frame(store))) got.push_back(s);
    }
  };
  SUBCASE("a held write") {
    store.no_room.insert(kTokens);
    CHECK(w.receive(token_change(1, 1)));
    frames(5);
    CHECK(got.empty());
    store.no_room.clear();
    frames(2);
  }
  SUBCASE("a load") {
    w.set_loading(true);
    frames(2);
    CHECK(w.receive(token_change(1, 1)));
    frames(5);
    CHECK(got.empty());
    w.set_loading(false);
    frames(FlagWatcher::kSettleFrames + 4);
  }
  SUBCASE("a run") {
    w.set_run(true);
    CHECK(w.receive(token_change(1, 1)));
    frames(5);
    CHECK(got.empty());
    w.set_run(false);
    frames(FlagWatcher::kSettleFrames + 4);
  }
  CHECK(store.tokens() == 6);
  CHECK(got == Settled{{1, 6}, {0, 6}});
}

TEST_CASE("count acks: a change not added at a reconnect is forgotten, as its player sends it again") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  w.frame(store);
  w.set_loading(true);
  w.frame(store);
  CHECK(w.receive(token_change(1, 1)));
  w.frame(store);
  w.reset();
  w.set_loading(false);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) CHECK(settled(w.frame(store)).empty());
  CHECK(store.tokens() == 5);
  CHECK(w.receive(token_change(1, 1)));
  CHECK(settled(w.frame(store)) == Settled{{1, 6}, {0, 6}});
}

TEST_CASE("count acks: a load that decides answers what it dropped with the save's count") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  w.set_native_loads(true);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) w.frame(store);
  w.note_save_load_start();
  w.frame(store);
  CHECK(w.receive(token_change(1, 1)));
  w.frame(store);
  store.tokens(2);
  w.note_save_loaded(false, false);
  Settled got;
  for (int i = 0; i < FlagWatcher::kSettleFrames + 10; ++i) {
    for (const auto& s : settled(w.frame(store))) got.push_back(s);
  }
  CHECK(store.tokens() == 2);
  REQUIRE(!got.empty());
  CHECK(got.front() == std::pair<std::uint32_t, std::int32_t>{1, 2});
}

TEST_CASE("dungeon items: a key found between two loads in one window goes with the first save's game (H2)") {
  // Its chest's Bool went with that game too: added to the second save, the key could be found twice.
  KeyInLoad k(true);
  k.t.host.note_save_load_start();
  k.frames(3);
  k.t.host.note_save_loaded(false, false);
  k.guest_finds();
  k.frames(5);
  k.t.host.note_save_load_start();
  k.frames(3);
  k.t.keys(k.t.host_game, 1);
  k.t.host.note_save_loaded(false, false);
  k.frames(FlagWatcher::kSettleFrames + 10);
  CHECK(k.t.keys(k.t.host_game) == 1);
  CHECK(k.t.keys(k.t.guest_game) == 1);
  CHECK(k.t.host.stats().counts_dropped == 1);
}

TEST_CASE("flag watcher: a token that came after the host's deciding save was in is no spend of the host's (H2)") {
  TokenStore store = token_game();
  FlagWatcher w(token_shared(), FlagRole::host);
  guard(w);
  w.set_native_loads(true);
  w.frame(store);
  w.note_save_load_start();
  w.frame(store);
  store.tokens(7);
  w.note_save_loaded(false, false);
  CHECK(w.receive(proto::FlagState{2, {token_delta(1)}}));
  w.frame(store);
  w.take_progress_lines();
  for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) w.frame(store);
  CHECK(store.tokens() == 8);
  for (const std::string& line : w.take_progress_lines()) {
    CAPTURE(line);
    CHECK(line.find("9 -> 8") == std::string::npos);
  }
}

TEST_CASE("flag watcher, host: a flag with no room before our deciding save was in goes with its key (H2)") {
  TokenStore store = token_game();
  FlagWatcher w(SharedFlags({kDoor, kTokens}), FlagRole::host);
  const FlagKey chest = FlagKey::key64_flag(0x6161ull);
  store.set(chest, 0);
  w.share_pickup(chest);
  w.set_native_loads(true);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 4; ++i) w.frame(store);
  store.no_room = {kDoor, chest};
  w.note_save_load_start();
  w.frame(store);
  bool goes = false;  // the flags and the token are gone after the load
  bool late = false;
  std::vector<proto::FlagEntry> reset;
  const auto frames = [&](int n) {
    for (int i = 0; i < n; ++i) {
      for (const auto& m : decode(w.frame(store))) {
        if (const auto* r = std::get_if<proto::FlagReset>(&m)) reset.insert(reset.end(), r->flags.begin(), r->flags.end());
      }
    }
  };
  const auto opens = [&] {
    CHECK(w.receive(proto::FlagSet{2, {entry(kDoor, 1), entry(chest, 1)}}));
    CHECK(w.receive(token_change(1, 1)));
  };
  SUBCASE("before it: gone, and everyone told") {
    opens();
    frames(2);
    w.note_save_loaded(false, false);
    goes = true;
  }
  SUBCASE("before it, the table asked for") {
    opens();
    frames(2);
    w.request_snapshot();
    w.note_save_loaded(false, false);
    goes = true;
  }
  SUBCASE("before it, and set again after it: the later one stays") {
    opens();
    frames(2);
    w.note_save_loaded(false, false);
    frames(1);
    CHECK(w.receive(proto::FlagSet{3, {entry(kDoor, 1), entry(chest, 1)}}));
    late = true;
  }
  SUBCASE("a kept save: they are the group's") {
    opens();
    frames(2);
    w.note_save_loaded(false, true);
  }
  SUBCASE("Try Again") {
    opens();
    frames(2);
    w.note_save_loaded(true, std::nullopt);
  }
  frames(2);
  store.no_room.clear();  // room again while the window is still open
  frames(FlagWatcher::kSettleFrames + 10);
  CHECK(store.get(kDoor) == (goes ? 0 : 1));
  CHECK(store.get(chest) == (goes ? 0 : 1));
  CHECK(store.tokens() == (goes || late ? 5 : 6));
  CHECK(has(reset, entry(kDoor, 0)) == goes);
  CHECK(has(reset, entry(chest, 0)) == goes);
  CHECK(w.stats().writes_dropped == (goes ? 2 : 0));
}
