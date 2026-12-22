// SPDX-License-Identifier: GPL-3.0-or-later
// design-progress-loss-0152 phase 1: each way co-op lowers a protected value yields one record with its cause; a rise
// yields none. (The put-backs, the cap, the reset hold and the host's load: flag_watcher_test.cpp, at their own cases.)
#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "coop/host/flag_watcher.hpp"
#include "coop/host/game_items.hpp"
#include "coop/host/progress_drops.hpp"

using namespace coop::host;
namespace proto = coop::protocol;

namespace {

const FlagKey kKeys{flag_hash("DungeonInfo.WaterTemple.SmallKeyNum"), 0};
const FlagKey kMap{flag_hash("DungeonInfo.WaterTemple.IsGetMap"), 0};
const FlagKey kBoss{flag_hash("DungeonInfo.WaterTemple.IsGetBossKey"), 0};
const FlagKey kFloors{flag_hash("DungeonInfo.WaterTemple.EnteredFloorBit"), 0};
const FlagKey kRupees{flag_hash("PlayerStatus.RupeeNum"), 0};
constexpr FlagKey kChest = FlagKey::key64_flag(0x1234567890abcdefull);

class Game final : public FlagStore {
 public:
  std::map<FlagKey, proto::FlagEntry> values;
  std::set<FlagKey> full;  // no room now (busy)
  Game() {
    num(kKeys, 0);
    for (const FlagKey k : {kMap, kBoss, kChest}) flag(k, 0);
    values[kFloors] = {kFloors, proto::FlagKind::uint32, 0};
  }
  void num(FlagKey k, std::int32_t v) { values[k] = {k, proto::FlagKind::int32, static_cast<std::uint32_t>(v)}; }
  void flag(FlagKey k, std::uint32_t v) { values[k] = {k, proto::FlagKind::boolean, v}; }
  std::uint32_t get(FlagKey k) const { return values.at(k).value; }
  std::optional<proto::FlagEntry> read(FlagKey k) override {
    const auto it = values.find(k);
    return it == values.end() ? std::nullopt : std::optional(it->second);
  }
  bool write(const proto::FlagEntry& e) override {
    if (full.contains(e.key) || !values.contains(e.key)) return false;
    values[e.key] = e;
    return true;
  }
  bool busy(FlagKey k) override { return full.contains(k); }
};

proto::FlagEntry keys(std::int32_t n) { return {kKeys, proto::FlagKind::int32, static_cast<std::uint32_t>(n)}; }
proto::FlagEntry boolean(FlagKey k, std::uint32_t v) { return {k, proto::FlagKind::boolean, v}; }

SharedFlags shared() { return SharedFlags({kKeys, kMap, kBoss, kFloors}); }

bool any_has(const std::vector<std::string>& lines, std::string_view text) {
  return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
}

}  // namespace

TEST_CASE("progress drops: a line names the value, the numbers, the cause, the role and the window") {
  ProgressDrop d{kKeys, proto::FlagKind::int32, 3, 1, {DropCause::host_load, 4, 1, "the host's save load"}, false,
                 ProgressDrop::Window::no, true};
  CHECK(progress_line(d) ==
        "progress: WaterTemple.SmallKeyNum 3 -> 1 (host-load 4: the host's save load, player 1; we are a guest; "
        "load window: no)");
}

TEST_CASE("progress drops: only a lower of a protected value is recorded, one with no cause says so") {
  Game game;
  game.num(kRupees, 50);
  game.num(kKeys, 2);
  game.flag(kChest, 1);
  game.values[kFloors].value = 0b110;
  ProgressDrops drops;
  const std::set<FlagKey> pickups{kChest};
  ProgressStore store(game, drops, pickups);
  CHECK(store.write(keys(3)));                                                  // a rise
  CHECK(store.write({kFloors, proto::FlagKind::uint32, 0b111}));                // a rise
  CHECK(store.write({kRupees, proto::FlagKind::int32, 10}));                    // per player
  CHECK(drops.drops().empty());
  CHECK(store.write(keys(1)));
  {
    const ProgressCause join(DropCause::join, "outer");
    const ProgressCause because(DropCause::load_back, "inner");
    CHECK(store.write_exact(boolean(kChest, 0)));
  }
  CHECK(store.write_load_back({kFloors, proto::FlagKind::uint32, 0b1001}));     // a bit more, two gone
  REQUIRE(drops.drops().size() == 3);
  CHECK(drops.drops()[0].why.cause == DropCause::none);
  CHECK(drops.drops()[1].why.cause == DropCause::load_back);  // the innermost
  CHECK(drops.drops()[2].key == kFloors);
  CHECK(any_has(drops.take_lines(), "WaterTemple.SmallKeyNum 3 -> 1 (NO CAUSE"));
  CHECK(drops.drops().empty());
  CHECK(drops.take_lines().empty());
}

TEST_CASE("progress drops: what a store under the gate refuses for now, and why, is asked through it (row 2207)") {
  class Hall final : public FlagStore {  // as LentPouchStore in the Boss Rush hall: takes no write at all, a 0 neither
   public:
    std::optional<proto::FlagEntry> read(FlagKey k) override { return boolean(k, 1); }
    bool write(const proto::FlagEntry&) override { return false; }
    bool holds(FlagKey) override { return true; }
    bool holds_exact(const proto::FlagEntry&) override { return true; }
    const char* refusal() override { return "the hall"; }
  };
  Hall hall;
  ProgressDrops drops;
  const std::set<FlagKey> pickups;
  ProgressStore store(hall, drops, pickups);
  CHECK_FALSE(store.write_exact(boolean(kBoss, 0)));
  CHECK(store.holds_exact(boolean(kBoss, 0)));
  CHECK(std::string(store.refusal()) == "the hall");
  CHECK(drops.drops().empty());
}

TEST_CASE("progress drops: a write tried again later keeps the cause it was first made for") {
  Game game;
  ItemFlagStore store(game);
  FlagWatcher w(shared(), FlagRole::player);
  game.num(kKeys, 3);
  w.frame(store);
  game.full.insert(kKeys);
  REQUIRE(w.receive(proto::FlagReset{1, {keys(1)}, 7}));
  w.frame(store);
  CHECK(w.progress_drops().empty());  // not in our game yet
  game.full.clear();
  w.frame(store);
  CHECK(game.get(kKeys) == 1u);
  REQUIRE(w.progress_drops().size() == 1);
  CHECK(w.progress_drops()[0].why.cause == DropCause::host_load);
  CHECK(w.progress_drops()[0].why.load == 7);
}

TEST_CASE("progress drops: the join snapshot is recorded as the join, with every count before and after") {
  Game game;
  ItemFlagStore store(game);
  FlagWatcher w(shared(), FlagRole::player);
  game.num(kKeys, 3);
  game.flag(kBoss, 1);
  w.set_loading(true);  // the joiner's title: its own count is no play of ours
  w.frame(store);
  REQUIRE(w.receive(proto::FlagSnapshot{0, 1, {keys(1), boolean(kBoss, 0), boolean(kMap, 1)}}));
  w.frame(store);
  CHECK(game.get(kKeys) == 1u);
  REQUIRE(w.progress_drops().size() == 2);
  for (const ProgressDrop& d : w.progress_drops()) {
    CHECK(d.why.cause == DropCause::join);
    CHECK(d.host == false);
    CHECK(d.window == ProgressDrop::Window::open);
  }
  const auto lines = w.take_progress_lines();
  CHECK(any_has(lines, "the join snapshot has WaterTemple.SmallKeyNum 1; our game had WaterTemple.SmallKeyNum 3"));
  CHECK(any_has(lines, "WaterTemple.SmallKeyNum 3 -> 1 (join"));
  CHECK(any_has(lines, "WaterTemple.IsGetBossKey 1 -> 0 (join"));
}

TEST_CASE("progress drops: a spend names whose it was in every game, a found key records nothing") {
  Game host_game, guest_game;
  ItemFlagStore host_store(host_game), guest_store(guest_game);
  FlagWatcher host(shared(), FlagRole::host), guest(shared(), FlagRole::player);
  host_game.num(kKeys, 2);
  guest_game.num(kKeys, 2);
  host.frame(host_store);
  guest.frame(guest_store);

  // The guest finds one: up everywhere.
  REQUIRE(host.receive(proto::FlagSet{2, {{kKeys, proto::FlagKind::count_delta, 1}}}));
  host.frame(host_store);
  CHECK(host_game.get(kKeys) == 3u);
  CHECK(host.progress_drops().empty());

  // Player 2 uses one: a spend in the host's game, told once.
  REQUIRE(host.receive(proto::FlagSet{2, {{kKeys, proto::FlagKind::count_delta, static_cast<std::uint32_t>(-1)}}}));
  host.frame(host_store);
  host.frame(host_store);
  REQUIRE(host.progress_drops().size() == 1);
  CHECK(host.progress_drops()[0].why.cause == DropCause::spend);
  CHECK(host.progress_drops()[0].why.player == 2);

  // The host's own spend: its own game's, and the group's total in the guest's.
  host.take_progress_lines();
  host_game.num(kKeys, 1);
  host.frame(host_store);
  REQUIRE(host.progress_drops().size() == 1);
  CHECK(host.progress_drops()[0].why.cause == DropCause::spend);
  CHECK(host.progress_drops()[0].why.player == 0);
  REQUIRE(guest.receive(proto::FlagState{1, {keys(1)}}));
  guest.frame(guest_store);
  REQUIRE(guest.progress_drops().size() == 1);
  CHECK(guest.progress_drops()[0].why.cause == DropCause::group);
  CHECK(guest.progress_drops()[0].why.player == 1);
}

TEST_CASE("progress drops: a guest's own load is one summary line, its counts a line each") {
  Game game;
  ItemFlagStore store(game);
  FlagWatcher w(shared(), FlagRole::player);
  w.set_native_loads(true);
  w.frame(store);
  REQUIRE(w.receive(proto::FlagState{1, {keys(1)}}));
  w.frame(store);
  w.take_progress_lines();
  w.note_save_load_start();
  w.set_loading(true);
  w.frame(store);
  game.num(kKeys, 3);  // the save has more
  game.flag(kBoss, 1);
  game.flag(kMap, 1);
  w.note_save_loaded();
  w.frame(store);
  w.set_loading(false);
  for (int i = 0; i < FlagWatcher::kSettleFrames + 3; ++i) w.frame(store);
  CHECK(game.get(kKeys) == 1u);
  CHECK(game.get(kBoss) == 0u);
  for (const ProgressDrop& d : w.progress_drops()) CHECK(d.why.cause == DropCause::load_back);
  const auto lines = w.take_progress_lines();
  CHECK(any_has(lines, "our own save load: it has WaterTemple.SmallKeyNum 3; our game had WaterTemple.SmallKeyNum 1"));
  CHECK(any_has(lines, "WaterTemple.SmallKeyNum 3 -> 1 (load-back"));
  CHECK(any_has(lines, "our own load: 2 values"));
  CHECK_FALSE(any_has(lines, "WaterTemple.IsGetBossKey 1 -> 0"));
}

TEST_CASE("progress drops: a reward given twice and taken back is a put-back (the game's own bottle flags)") {
  const FlagKey source{flag_hash("TestOnly.Reward"), 0};
  const auto units = rewards::units(rewards::Family::bottle);
  std::vector<FlagKey> all{source};
  Game game;
  game.flag(source, 0);
  for (const auto& unit : units) {
    for (const FlagKey k : unit) {
      const ItemFlag* item = find_item(k.hash);
      REQUIRE(item != nullptr);
      game.values[k] = {k, item->kind, 0};
      all.push_back(k);
    }
  }
  ItemFlagStore store(game);
  FlagWatcher w(SharedFlags(all), FlagRole::player);
  const FlagKey sources[] = {source};
  w.guard_reward(units, sources);
  w.frame(store);
  const auto on = [&](FlagKey k) { return proto::FlagEntry{k, game.values.at(k).kind, 1}; };
  REQUIRE(w.receive(proto::FlagState{1, {on(source), on(units[0][0]), on(units[0][1])}}));
  w.frame(store);
  for (const FlagKey k : units[1]) game.values[k].value = 1;  // our own copy, in the next slot
  w.frame(store);
  CHECK(game.get(units[1][1]) == 0u);
  REQUIRE(w.progress_drops().size() == 2);
  for (const ProgressDrop& d : w.progress_drops()) CHECK(d.why.cause == DropCause::put_back);
}

TEST_CASE("progress drops: one value going down for ever does not fill the log") {
  ProgressDrops drops;
  for (int i = 0; i < 500; ++i) {
    drops.record(kKeys, keys(2), keys(1), true, ProgressCause::Why{DropCause::group, 0, 1, "test"});
  }
  CHECK(drops.take_lines().size() == static_cast<std::size_t>(ProgressDrops::kMaxSame));
  drops.say("counts: a load");
  drops.record(kKeys, keys(2), keys(1), true, ProgressCause::Why{DropCause::group, 0, 1, "test"});
  CHECK(drops.take_lines().size() == 2);
}
