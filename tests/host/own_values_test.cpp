// Row 249: a guest's own values (rupees, ammo, bottles, life, magic: ItemRule::per_player) outlive every join,
// return to the title, Resync and host change; the host's own saves and solo saves are never touched.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/save_transfer.hpp"
#include "../test_temp.h"

namespace save = coop::host::save;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {

constexpr std::uint32_t kRupee = 0xa77921d7;    // PlayerStatus.CurrentRupee (int32, per player)
constexpr std::uint32_t kBomb = 0xdb1bcd4f;     // PouchData.Item_Bomb.StockNum (int32, per player)
constexpr std::uint32_t kLife = 0x31ab5580;     // PlayerStatus.Life (int32, per player)
constexpr std::uint32_t kBottleA = 0x7d48df76;  // ...BottleA.BottleItem (uint32, per player)
constexpr std::uint32_t kWallet = 0x1d74617e;   // PouchData.Item_Wallet_Small.StockNum (shared, max)
constexpr std::uint32_t kMP = 0x76b18200;       // PlayerStatus.MP (int32, per player)
constexpr std::uint32_t kCapRupee = 0xe0010a50; // 0xf80f8077.Rupee: the wallet's capacity
constexpr std::uint32_t kCapBomb = 0xe753508b;  // 0xf80f8077.Bomb: the bomb bag's
const std::uint32_t kMaxLife = coop::host::flag_hash("PlayerStatus.MaxLife");
const std::uint32_t kMPMax = coop::host::flag_hash("PlayerStatus.MPMax");
const std::uint32_t kBottleAValid = coop::host::flag_hash("PlayerStatus.AssignableItem.BottleInfo.BottleA.IsValid");
const std::uint32_t kPick = coop::host::flag_hash("CharacterMenu_SelectedCharacter");
constexpr std::uint32_t kOption = 0x5eed0b01;   // (a Bool of Character Select's in these saves)

// Join with items: the other ammo, their capacities (0xf80f8077 members, save_transfer.cpp own_limits), bottle B,
// Bombchus and Magic Beans (all per player). Written only when set, so the saves above stay as they were.
const std::uint32_t kArrow = coop::host::flag_hash("PouchData.Item_Arrow_Normal.StockNum");
const std::uint32_t kSeed = coop::host::flag_hash("PouchData.Item_DekuSeed.StockNum");
const std::uint32_t kStick = coop::host::flag_hash("PouchData.Item_DekuStick.StockNum");
const std::uint32_t kNut = coop::host::flag_hash("PouchData.Item_DekuNut.StockNum");
constexpr std::uint32_t kBombchu = 0xdf7c517a;  // PouchData.Item_Bombchu.StockNum (game_items.cpp)
constexpr std::uint32_t kBean = 0xb003124d;     // PouchData.Item_MagicBean.StockNum (game_items.cpp)
constexpr std::uint32_t kCapArrow = 0x418db791, kCapSeed = 0xae8cc742, kCapStick = 0x457616b0, kCapNut = 0x735b00f7;
constexpr std::uint32_t kBottleB = 0x1edd164a;  // ...BottleB.BottleItem (game_items.hpp kBottles)
const std::uint32_t kBottleBValid = coop::host::flag_hash("PlayerStatus.AssignableItem.BottleInfo.BottleB.IsValid");

struct SaveValues {
  std::int32_t rupee = 0, bomb = 0, life = 12, max_life = 12, wallet = 1, mp = 0, mp_max = 240, rupee_cap = 999,
               bomb_cap = 40;
  std::uint32_t bottle = 0, bottle_valid = 1;
  std::optional<std::int32_t> arrow_cap, seed_cap, stick_cap, nut_cap;  // each with its count (0) when set
  std::int32_t arrow = 0, seed = 0, stick = 0, nut = 0;
  std::optional<std::uint32_t> bottle_b;  // bottle B's BottleItem, with its IsValid (bottle_b_valid)
  std::uint32_t bottle_b_valid = 0;
  bool chu_bean = false;  // Bombchu and Magic Bean counts (5 each)
  std::int32_t pick = 0;   // Character Select's CharacterMenu_SelectedCharacter (Int; row 519 3.5's extras)
  std::uint32_t option = 0;   // a Bool Character Select adds (kOption)
};

// A saved game in tools/autotest/save_flags.py's layout: Bool (type 0), Int (type 2), UInt (type 20), padding.
Bytes FakeSave(const SaveValues& v) {
  Bytes d(0x20, 0);
  // The header (the first 0x20 bytes) is written in place; the table after it only grows by appended bytes. (A put that
  // resized the buffer made gcc 15 -O2 see writes past the first 0x20 bytes: -Werror=stringop-overflow/array-bounds.)
  const auto put = [&](std::size_t at, std::uint32_t x) {
    for (std::size_t i = 0; i < 4; ++i) d.at(at + i) = static_cast<std::uint8_t>(x >> (8 * i));
  };
  const auto add = [&](std::uint32_t x) {
    for (std::size_t i = 0; i < 4; ++i) d.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
  };
  put(0, 0x01020304);
  const auto rec = [&](std::uint32_t a, std::uint32_t b) { add(a), add(b); };
  for (std::uint32_t type = 0; type < 0x20; ++type) {
    rec(0, type);
    if (type == 0) {
      rec(kRupee, 1);  // a Bool with a per-player value's hash: never taken for it
      rec(kBottleAValid, v.bottle_valid);
      rec(kOption, v.option);
      if (v.bottle_b) rec(kBottleBValid, v.bottle_b_valid);
    }
    if (type == 2) {
      rec(kRupee, static_cast<std::uint32_t>(v.rupee));
      rec(kBomb, static_cast<std::uint32_t>(v.bomb));
      rec(kLife, static_cast<std::uint32_t>(v.life));
      rec(kMaxLife, static_cast<std::uint32_t>(v.max_life));
      rec(kWallet, static_cast<std::uint32_t>(v.wallet));
      rec(kMP, static_cast<std::uint32_t>(v.mp));
      rec(kMPMax, static_cast<std::uint32_t>(v.mp_max));
      rec(kCapRupee, static_cast<std::uint32_t>(v.rupee_cap));
      rec(kCapBomb, static_cast<std::uint32_t>(v.bomb_cap));
      rec(kPick, static_cast<std::uint32_t>(v.pick));
      const auto ammo = [&](std::uint32_t cap_hash, const std::optional<std::int32_t>& cap, std::uint32_t count_hash,
                            std::int32_t count) {
        if (!cap) return;
        rec(cap_hash, static_cast<std::uint32_t>(*cap));
        rec(count_hash, static_cast<std::uint32_t>(count));
      };
      ammo(kCapArrow, v.arrow_cap, kArrow, v.arrow);
      ammo(kCapSeed, v.seed_cap, kSeed, v.seed);
      ammo(kCapStick, v.stick_cap, kStick, v.stick);
      ammo(kCapNut, v.nut_cap, kNut, v.nut);
      if (v.chu_bean) rec(kBombchu, 5), rec(kBean, 5);
    }
    if (type == 20) {
      rec(kBottleA, v.bottle);
      if (v.bottle_b) rec(kBottleB, *v.bottle_b);
    }
  }
  rec(0, 0x20);
  rec(0x12345678, 0);
  put(8, static_cast<std::uint32_t>(d.size()));  // where the table ends
  d.resize(d.size() + 64, 0xab);  // a pool after the table
  return d;
}

std::uint32_t At(const Bytes& d, std::uint32_t hash, std::optional<std::uint32_t> type = std::nullopt) {
  const auto at = save::save_value_at(d, hash, type);
  REQUIRE(at);
  std::uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = v << 8 | d[at->offset + static_cast<std::size_t>(i)];
  return v;
}

save::SaveSlot Slot(const SaveValues& v) { return {{{"progress.sav", FakeSave(v)}, {"caption.sav", Bytes(40, 7)}}}; }

struct TempDir {
  fs::path path;
  explicit TempDir(const char* name) : path(ModTestDir(name)) {  // (own per process: parallel runs)
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

Bytes ReadFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The guest's game saving into a slot of the folder it plays from (its own autosave), the newest by a second.
void GameSaves(const fs::path& dir, const char* slot, const SaveValues& v, int seconds_later) {
  fs::create_directories(dir / slot);
  const fs::path p = dir / slot / "progress.sav";
  {
    const Bytes b = FakeSave(v);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
  }
  fs::last_write_time(p, fs::file_time_type::clock::now() + std::chrono::seconds(seconds_later));
}

std::uint32_t RupeesIn(const fs::path& slot_dir) { return At(ReadFile(slot_dir / "progress.sav"), kRupee, 2); }

}  // namespace

TEST_CASE("own values: inline values are found by hash and type, a damaged table is refused") {
  const Bytes d = FakeSave({.rupee = 321, .bottle = 9});
  CHECK(At(d, kRupee) == 321);           // the Int, not the Bool with the same hash before it
  CHECK(At(d, kRupee, 2) == 321);
  CHECK(At(d, kBottleA) == 9);
  CHECK(save::save_value_at(d, kBottleA)->type == save::kSaveTypeUInt);
  CHECK_FALSE(save::save_value_at(d, kBottleA, save::kSaveTypeInt));
  CHECK_FALSE(save::save_value_at(d, 0x99999999));
  CHECK_FALSE(save::save_value_at(d, 0));
  Bytes bad = d;
  bad[0] = 0;
  CHECK_FALSE(save::save_value_at(bad, kRupee));
  CHECK_FALSE(save::save_value_at(Bytes(10, 0), kRupee));
  Bytes order = d;
  order[0x24] = 5;  // the first type is not 0
  CHECK_FALSE(save::save_value_at(order, kRupee));
}

TEST_CASE("own values: only the per-player values are read and written, in place") {
  const Bytes guest = FakeSave({.rupee = 250, .bomb = 17, .life = 10, .max_life = 16, .wallet = 1, .bottle = 4});
  const auto own = save::read_own_values(guest);
  REQUIRE(own.size() == 5);  // life, MP, bottle A, rupees, bombs; never the wallet (shared, max), MaxLife or a capacity
  Bytes host = FakeSave({.rupee = 5, .bomb = 0, .life = 16, .max_life = 16, .wallet = 2, .bottle = 0});
  const Bytes host_before = host;
  CHECK(save::put_own_values(host, own) == 5);
  CHECK(host.size() == host_before.size());
  CHECK(At(host, kRupee, 2) == 250);
  CHECK(At(host, kBomb) == 17);
  CHECK(At(host, kLife) == 10);
  CHECK(At(host, kBottleA) == 4);
  CHECK(At(host, kWallet) == 2);  // the shared wallet stays the host's
  CHECK(At(host, kMaxLife) == 16);
  // a value that is not a per-player one is never written, whatever a kept file says
  const std::vector<save::OwnValue> sneaky{{kWallet, 0}, {kMaxLife, 1}};
  CHECK(save::put_own_values(host, sneaky) == 0);
  CHECK(At(host, kWallet) == 2);
}

TEST_CASE("own values: life is kept only when alive, at most the host's save's hearts") {
  Bytes host = FakeSave({.life = 12, .max_life = 12});
  const std::vector<save::OwnValue> dead{{kLife, 0}};
  CHECK(save::put_own_values(host, dead) == 0);
  CHECK(At(host, kLife) == 12);
  const std::vector<save::OwnValue> more{{kLife, 20}};
  CHECK(save::put_own_values(host, more) == 1);
  CHECK(At(host, kLife) == 12);  // (the host's save's hearts)
  const std::vector<save::OwnValue> some{{kLife, 7}};
  CHECK(save::put_own_values(host, some) == 1);
  CHECK(At(host, kLife) == 7);
}

TEST_CASE("own values: never more than the host's save holds room for, a bottle only where it has one") {
  // The guest's 500 rupees, 30 bombs and 480 magic into a save with a 200 wallet, a 20 bomb bag and one meter.
  const std::vector<save::OwnValue> own{{kRupee, 500}, {kBomb, 30}, {kMP, 480}, {kBottleA, 4}};
  Bytes host = FakeSave({.rupee = 5, .bomb = 2, .mp = 100, .mp_max = 240, .rupee_cap = 200, .bomb_cap = 20});
  CHECK(save::put_own_values(host, own) == 4);
  CHECK(At(host, kRupee, 2) == 200);
  CHECK(At(host, kBomb) == 20);
  CHECK(At(host, kMP) == 240);
  CHECK(At(host, kBottleA) == 4);
  // No bomb bag in that save: no bombs. A negative count: 0. Within the room: as it was.
  Bytes no_bag = FakeSave({.bomb = 0, .bomb_cap = 0});
  const std::vector<save::OwnValue> some{{kBomb, 12}, {kRupee, static_cast<std::uint32_t>(-3)}, {kMP, 120}};
  CHECK(save::put_own_values(no_bag, some) == 3);
  CHECK(At(no_bag, kBomb) == 0);
  CHECK(At(no_bag, kRupee, 2) == 0);
  CHECK(At(no_bag, kMP) == 120);
  // A bottle that save does not have keeps its own (empty) content.
  Bytes no_bottle = FakeSave({.bottle = 0, .bottle_valid = 0});
  const std::vector<save::OwnValue> fairy{{kBottleA, 6}};
  CHECK(save::put_own_values(no_bottle, fairy) == 0);
  CHECK(At(no_bottle, kBottleA) == 0);
  CHECK(At(no_bottle, kBottleAValid, save::kSaveTypeBool) == 0);
}

TEST_CASE("own values: the kept file reads back, anything else is refused") {
  const std::vector<save::OwnValue> own{{kRupee, 250}, {kBottleA, 0xffffffffu}};
  const std::string text = save::own_values_text(own);
  CHECK(text == "coop-own-values 1\n0xa77921d7 250\n0x7d48df76 4294967295\n");
  CHECK(save::parse_own_values(text) == own);
  std::string crlf = "coop-own-values 1\r\n0xa77921d7 250\r\n";
  CHECK(save::parse_own_values(crlf) == std::vector<save::OwnValue>{{kRupee, 250}});
  CHECK(save::parse_own_values("coop-own-values 1\n") == std::vector<save::OwnValue>{});
  CHECK_FALSE(save::parse_own_values(""));
  CHECK_FALSE(save::parse_own_values("coop-own-values 3\n0xa77921d7 1\n"));   // (head 2: row 519, read below)
  CHECK_FALSE(save::parse_own_values("coop-own-values 1\na77921d7 1\n"));
  CHECK_FALSE(save::parse_own_values("coop-own-values 1\n0xa77921d7\n"));
  CHECK_FALSE(save::parse_own_values("coop-own-values 1\n0xa77921d7 1x\n"));
  CHECK_FALSE(save::parse_own_values("coop-own-values 1\n0x 1\n"));
}

TEST_CASE("own values: a guest keeps its rupees over rejoins, Resync and another host (row 249)") {
  TempDir base("coop-own-values-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  // The guest's own solo save, which co-op never touches.
  GameSaves(own, "slot_00", {.rupee = 99}, -100);
  const Bytes solo_before = ReadFile(own / "slot_00" / "progress.sav");

  // First join ever: nothing kept, the guest starts as a new player (row 328), never with the host's rupees.
  int kept = 0;
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .bomb = 3}), own, &kept) == save::WriteResult::written);
  CHECK(kept == -1);
  CHECK(RupeesIn(coop / "slot_00") == 0);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kBomb) == 0);

  // The guest plays: its game saves 250 rupees and 17 bombs into slot_03.
  GameSaves(coop, "slot_03", {.rupee = 250, .bomb = 17, .bottle = 4}, 5);

  // Back on the title / a rejoin: the slots go (the guest's values are kept first), then the host's save comes.
  CHECK(save::clear_coop_slots(coop) == 2);
  REQUIRE(fs::exists(coop / std::string(save::kOwnValuesFile)));
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .bomb = 3}), own, &kept) == save::WriteResult::written);
  CHECK(kept == 5);
  {
    const Bytes p = ReadFile(coop / "slot_00" / "progress.sav");
    CHECK(At(p, kRupee, 2) == 250);
    CHECK(At(p, kBomb) == 17);
    CHECK(At(p, kBottleA) == 4);
  }

  // The host's save again while the guest plays from the folder (the host loaded a save): no clear first; the
  // guest's newest slot is read then.
  GameSaves(coop, "slot_04", {.rupee = 300, .bomb = 1}, 10);
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5}), own, &kept) == save::WriteResult::written);
  CHECK(RupeesIn(coop / "slot_04") == 300);

  // Two clears in a row (a join, then Resync before the host's save came): the kept values are not lost.
  CHECK(save::clear_coop_slots(coop) > 0);
  CHECK(save::clear_coop_slots(coop) == 0);
  // Another host, with its own rupees: still the guest's.
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 777, .bomb = 40}), own, &kept) == save::WriteResult::written);
  CHECK(RupeesIn(coop / "slot_00") == 300);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kBomb) == 1);

  // The guest's own saves were never written, and never got the file.
  CHECK(ReadFile(own / "slot_00" / "progress.sav") == solo_before);
  CHECK_FALSE(fs::exists(own / std::string(save::kOwnValuesFile)));
  CHECK_FALSE(save::keep_own_values(own));  // never the player's own folder
}

TEST_CASE("own values: a co-op folder left by 0.11.8 to 0.11.10 (slots, no kept file) keeps the guest's values") {
  TempDir base("coop-own-values-old-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  fs::create_directories(own);
  GameSaves(coop, "slot_02", {.rupee = 120}, 0);
  int kept = 0;
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5}), own, &kept) == save::WriteResult::written);
  CHECK(kept >= 1);
  CHECK(RupeesIn(coop / "slot_00") == 120);
  CHECK(RupeesIn(coop / "slot_02") == 120);
}

TEST_CASE("own values: slots that are not saves this build can read leave what was kept alone") {
  TempDir base("coop-own-values-noise-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  fs::create_directories(own);
  GameSaves(coop, "slot_00", {.rupee = 42}, 0);
  CHECK(save::keep_own_values(coop));
  {
    std::ofstream out(coop / "slot_00" / "progress.sav", std::ios::binary | std::ios::trunc);
    out << "not a save";
  }
  fs::last_write_time(coop / "slot_00" / "progress.sav", fs::file_time_type::clock::now() + std::chrono::seconds(9));
  CHECK_FALSE(save::keep_own_values(coop));
  const auto kept = save::kept_own_values(coop);
  REQUIRE(kept);
  CHECK(*kept == std::vector<save::OwnValue>{{kLife, 12}, {kMP, 0}, {kBottleA, 0}, {kRupee, 42}, {kBomb, 0}});  // (item_flags order)
}

TEST_CASE("own values: a first join to a late-game host starts as a new player, not with its wallet and bags (row 328)") {
  TempDir base("coop-own-values-first-join-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  GameSaves(own, "slot_00", {.rupee = 99}, -100);  // the guest's solo save: never read for co-op, never written
  const Bytes solo_before = ReadFile(own / "slot_00" / "progress.sav");
  const SaveValues host{.rupee = 999, .bomb = 40, .life = 3, .max_life = 20, .wallet = 3, .mp = 0, .mp_max = 480,
                    .rupee_cap = 999, .bomb_cap = 40, .bottle = 6, .bottle_valid = 1};
  const save::SaveSlot host_slot = Slot(host);
  int kept = 0;
  REQUIRE(save::write_coop_save(coop, host_slot, own, &kept) == save::WriteResult::written);
  CHECK(kept == -1);
  const std::uint32_t empty = coop::host::flag_hash("Empty");
  CHECK(empty == 0xbe69de49u);
  for (const char* slot : {"slot_00"}) {
    const Bytes p = ReadFile(coop / slot / "progress.sav");
    CHECK(At(p, kRupee, 2) == 0);
    CHECK(At(p, kBomb) == 0);
    CHECK(At(p, kBottleA) == empty);
    CHECK(At(p, kLife) == 20);   // full: the save's MaxLife (shared)
    CHECK(At(p, kMP) == 480);    // full: the save's MPMax (shared)
    // What is shared stays the host's: the wallet, MaxLife, the capacities.
    CHECK(At(p, kWallet) == 3);
    CHECK(At(p, kMaxLife) == 20);
    CHECK(At(p, kCapBomb) == 40);
  }
  CHECK(host_slot.files[0].bytes == FakeSave(host));  // (the host's slot itself is not changed)

  // A rejoin before the guest's game ever saved: the start values were kept from the slot, not the host's.
  CHECK(save::clear_coop_slots(coop) == 1);
  REQUIRE(save::write_coop_save(coop, host_slot, own, &kept) == save::WriteResult::written);
  CHECK(kept >= 1);
  CHECK(RupeesIn(coop / "slot_00") == 0);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kBomb) == 0);

  // The guest plays and saves: from then on its own values, as row 249.
  GameSaves(coop, "slot_02", {.rupee = 37, .bomb = 5, .life = 9, .max_life = 20, .mp_max = 480}, 5);
  CHECK(save::clear_coop_slots(coop) == 2);
  REQUIRE(save::write_coop_save(coop, host_slot, own, &kept) == save::WriteResult::written);
  CHECK(RupeesIn(coop / "slot_00") == 37);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kBomb) == 5);

  CHECK(ReadFile(own / "slot_00" / "progress.sav") == solo_before);
}

TEST_CASE("own values: new_player_values: no bottle content where the save has no bottle, nothing it lacks") {
  Bytes host = FakeSave({.rupee = 500, .bomb = 20, .life = 4, .max_life = 12, .mp_max = 0, .bottle = 6,
                         .bottle_valid = 0});
  const auto start = save::new_player_values(host);
  CHECK(start.size() == 5);  // life, MP, bottle A, rupees, bombs: the per-player values this save has
  CHECK(save::put_own_values(host, start) == 4);  // bottle A is not valid: its content left alone
  CHECK(At(host, kBottleA) == 6);
  CHECK(At(host, kRupee, 2) == 0);
  CHECK(At(host, kLife) == 12);
  CHECK(At(host, kMP) == 0);  // no magic meter: none
  CHECK(save::new_player_values(Bytes(10, 0)).empty());
}

// --- Join with items (design-join-with-items-0142, phase 1): what a first join's level adds to row 328's start ---

namespace {
using save::StartSupplies;
const std::uint32_t kRed = coop::host::flag_hash("RedPotion");
// Three start saves: a child's (bullet bag, sticks, nuts, no quiver, no bomb bag), an adult's (quiver 50, bomb bag 40,
// bottle A not owned, bottle B owned) and a randomizer start (OOTRR starting items: every bag, Bombchus, beans).
const SaveValues kChild{.rupee = 80, .bomb = 0, .life = 12, .max_life = 12, .mp_max = 0, .bomb_cap = 0, .bottle = 0,
                    .bottle_valid = 0, .arrow_cap = 0, .seed_cap = 30, .stick_cap = 10, .nut_cap = 20, .seed = 7};
const SaveValues kAdult{.rupee = 300, .bomb = 3, .life = 40, .max_life = 60, .mp_max = 480, .rupee_cap = 500, .bomb_cap = 40,
                    .bottle = 6, .bottle_valid = 0, .arrow_cap = 50, .seed_cap = 40, .stick_cap = 20, .nut_cap = 30,
                    .arrow = 12, .bottle_b = 0xbe69de49u, .bottle_b_valid = 1};
const SaveValues kRando{.rupee = 99, .bomb = 20, .bomb_cap = 20, .bottle = 0xbe69de49u, .bottle_valid = 1, .arrow_cap = 30,
                    .seed_cap = 50, .stick_cap = 30, .nut_cap = 40, .bottle_b = 0xbe69de49u, .bottle_b_valid = 1,
                    .chu_bean = true};
Bytes Started(const SaveValues& v, StartSupplies level) {
  Bytes p = FakeSave(v);
  save::put_own_values(p, save::new_player_values(p, level));
  return p;
}
}  // namespace

TEST_CASE("join with items: RedPotion is a value of the game's BottleItem Enum, the levels have their log words") {
  // tools/autotest/ingame/flag_table.json, BottleB.BottleItem (0x1edd164a) from GameDataList.Product.110: its value
  // list is Empty 0xbe69de49, RedPotion 0xeaba6067, ... (docs/items.md:26's order).
  CHECK(kRed == 0xeaba6067u);
  CHECK(save::supplies_text(StartSupplies::off) == "off");
  CHECK(save::supplies_text(StartSupplies::ammo) == "ammo");
  CHECK(save::supplies_text(StartSupplies::ammo_potion) == "ammo+potion");
  CHECK(save::supplies_text(static_cast<StartSupplies>(7)) == "?");
}

TEST_CASE("join with items: off is row 328's start exactly") {
  for (const SaveValues& v : {kChild, kAdult, kRando}) {
    const Bytes p = FakeSave(v);
    const auto a = save::new_player_values(p), b = save::new_player_values(p, StartSupplies::off);
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) CHECK((a[i].hash == b[i].hash && a[i].value == b[i].value));
    CHECK(Started(v, StartSupplies::off) == Started(v, StartSupplies{}));
    const Bytes s = Started(v, StartSupplies::off);
    for (std::uint32_t h : {kArrow, kSeed, kStick, kNut}) {
      if (save::save_value_at(s, h)) CHECK(At(s, h) == 0);
    }
  }
}

TEST_CASE("join with items: ammo fills each bag the save has to its capacity, nothing else") {
  const Bytes child = Started(kChild, StartSupplies::ammo);
  CHECK(At(child, kSeed) == 30);
  CHECK(At(child, kStick) == 10);
  CHECK(At(child, kNut) == 20);
  CHECK(At(child, kArrow) == 0);  // no quiver: none
  CHECK(At(child, kBomb) == 0);   // no bomb bag: none
  CHECK(At(child, kRupee, 2) == 0);
  CHECK(At(child, kLife) == 12);
  const Bytes adult = Started(kAdult, StartSupplies::ammo);
  CHECK(At(adult, kArrow) == 50);  // a large quiver: its 50, not the Bow's 30
  CHECK(At(adult, kBomb) == 40);
  CHECK(At(adult, kSeed) == 40);
  CHECK(At(adult, kStick) == 20);
  CHECK(At(adult, kNut) == 30);
  CHECK(At(adult, kRupee, 2) == 0);
  CHECK(At(adult, kBottleB) == 0xbe69de49u);  // no potion at this level
  CHECK(At(adult, kMP) == 480);
  const Bytes rando = Started(kRando, StartSupplies::ammo);
  CHECK(At(rando, kArrow) == 30);
  CHECK(At(rando, kBomb) == 20);
  CHECK(At(rando, kSeed) == 50);
  CHECK(At(rando, kStick) == 30);
  CHECK(At(rando, kNut) == 40);
  CHECK(At(rando, kBombchu) == 0);  // never Bombchus or Magic Beans
  CHECK(At(rando, kBean) == 0);
  CHECK(At(rando, kRupee, 2) == 0);
  // Never above capacity, a capacity below 0 is none.
  SaveValues odd = kChild;
  odd.nut_cap = -4;
  CHECK(At(Started(odd, StartSupplies::ammo), kNut) == 0);
}

TEST_CASE("join with items: the potion goes in the first bottle the save owns, none when it owns none") {
  const Bytes adult = Started(kAdult, StartSupplies::ammo_potion);
  CHECK(At(adult, kBottleA) == 6);     // bottle A not owned: left as it was
  CHECK(At(adult, kBottleB) == kRed);  // the first owned
  CHECK(At(adult, kArrow) == 50);      // and the ammo
  const Bytes rando = Started(kRando, StartSupplies::ammo_potion);
  CHECK(At(rando, kBottleA) == kRed);
  CHECK(At(rando, kBottleB) == 0xbe69de49u);  // one potion only
  const Bytes child = Started(kChild, StartSupplies::ammo_potion);
  CHECK(At(child, kBottleA) == 0);  // no bottle: nothing
  CHECK(At(child, kSeed) == 30);
}

TEST_CASE("join with items: only a first join gets it, kept values win at every level, never raised or lowered") {
  TempDir base("coop-own-values-supplies-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  const save::SaveSlot host_slot = Slot(kAdult);
  int kept = 0;
  std::vector<save::OwnValue> given{{1, 2}};
  REQUIRE(save::write_coop_save(coop, host_slot, own, &kept, {}, StartSupplies::ammo_potion, &given) ==
          save::WriteResult::written);
  CHECK(kept == -1);
  Bytes p = ReadFile(coop / "slot_00" / "progress.sav");
  CHECK(At(p, kArrow) == 50);
  CHECK(At(p, kBottleB) == kRed);
  // given: each value raised and taken (bottle A is not owned: not in it), with its count
  const auto has = [&](std::uint32_t h, std::uint32_t value) {
    return std::any_of(given.begin(), given.end(), [&](const save::OwnValue& g) { return g.hash == h && g.value == value; });
  };
  CHECK(given.size() == 6);
  CHECK(has(kArrow, 50));
  CHECK(has(kBomb, 40));
  CHECK(has(kSeed, 40));
  CHECK(has(kStick, 20));
  CHECK(has(kNut, 30));
  CHECK(has(kBottleB, kRed));
  CHECK(save::new_player_values(host_slot.files[0].bytes).size() > 0);
  CHECK(host_slot.files[0].bytes == FakeSave(kAdult));  // (the host's slot itself is not changed)

  // A rejoin (kept values from the slot), whatever the level now: nothing raised, nothing lowered.
  CHECK(save::clear_coop_slots(coop) == 1);
  REQUIRE(save::write_coop_save(coop, host_slot, own, &kept, {}, StartSupplies::off, &given) ==
          save::WriteResult::written);
  CHECK(kept >= 1);
  CHECK(given.empty());
  p = ReadFile(coop / "slot_00" / "progress.sav");
  CHECK(At(p, kArrow) == 50);
  CHECK(At(p, kBottleB) == kRed);

  // The guest shoots and drinks, saves: kept as played, a higher level gives nothing more.
  SaveValues played = kAdult;
  played.arrow = 3;
  played.bottle_b = 0xbe69de49u;
  GameSaves(coop, "slot_02", played, 5);
  CHECK(save::clear_coop_slots(coop) == 2);
  REQUIRE(save::write_coop_save(coop, host_slot, own, &kept, {}, StartSupplies::ammo_potion, &given) ==
          save::WriteResult::written);
  CHECK(given.empty());
  p = ReadFile(coop / "slot_00" / "progress.sav");
  CHECK(At(p, kArrow) == 3);
  CHECK(At(p, kBottleB) == 0xbe69de49u);
}

TEST_CASE("join with items: a first join at off reports nothing given") {
  TempDir base("coop-own-values-supplies-off-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  std::vector<save::OwnValue> given{{1, 2}};
  REQUIRE(save::write_coop_save(coop, Slot(kRando), own, nullptr, {}, StartSupplies::off, &given) ==
          save::WriteResult::written);
  CHECK(given.empty());
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kArrow) == 0);
}

// --- Row 519 (3.5): Character Select's saved values (the pick, its options) are each player's own too ---

namespace {
// The module's list, set for one test and taken away after it (process-wide).
struct Extras {
  Extras() { save::set_extra_own_values({kPick, kOption}); }
  ~Extras() { save::set_extra_own_values({}); }
};
std::uint32_t PickIn(const fs::path& slot_dir) { return At(ReadFile(slot_dir / "progress.sav"), kPick); }
std::string KeptText(const fs::path& coop) {
  const Bytes b = ReadFile(coop / std::string(save::kOwnValuesFile));
  return std::string(b.begin(), b.end());
}
}  // namespace

TEST_CASE("own values 519: the extras list leaves out items, 0 and repeats, and is empty by default") {
  CHECK(save::extra_own_values().empty());
  save::set_extra_own_values({kPick, 0, kRupee, kPick, kOption});
  CHECK(save::extra_own_values() == std::vector<std::uint32_t>{kPick, kOption});
  save::set_extra_own_values({});
  CHECK(save::extra_own_values().empty());
}

TEST_CASE("own values 519: a guest's own pick survives the host's saves, rejoins, Resync and another host") {
  Extras extras;
  TempDir base("coop-own-values-519-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  GameSaves(own, "slot_00", {.rupee = 99, .pick = 5, .option = 1}, -100);   // (the pick made in its own game)
  const Bytes solo_before = ReadFile(own / "slot_00" / "progress.sav");

  // First join: nothing kept here: the pick from its own solo save, never the host's 0.
  int kept = 0;
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 0}), own, &kept) == save::WriteResult::written);
  CHECK(kept == -1);
  CHECK(PickIn(coop / "slot_00") == 5);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kOption, save::kSaveTypeBool) == 1);
  CHECK(RupeesIn(coop / "slot_00") == 0);   // (row 328 unchanged)
  CHECK(KeptText(coop).rfind("coop-own-values 2\n", 0) == 0);

  // It changes its character while playing co-op: the game saves pick 6.
  GameSaves(coop, "slot_03", {.rupee = 250, .pick = 6}, 5);
  CHECK(save::clear_coop_slots(coop) == 2);
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 0, .option = 1}), own, &kept) ==
          save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 6);
  CHECK(RupeesIn(coop / "slot_00") == 250);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kOption, save::kSaveTypeBool) == 0);
  CHECK(kept == 5 + 2);   // (the item values and the two extras)

  // The host's save again while it plays from the folder, then two clears, then another host with pick 7.
  GameSaves(coop, "slot_04", {.rupee = 300, .pick = 8}, 10);
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 7}), own, &kept) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_04") == 8);
  CHECK(save::clear_coop_slots(coop) > 0);
  CHECK(save::clear_coop_slots(coop) == 0);
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 777, .pick = 7}), own, &kept) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 8);

  CHECK(ReadFile(own / "slot_00" / "progress.sav") == solo_before);   // (its own save never written)
}

TEST_CASE("own values 519: no own pick anywhere: Link (0), never the host's") {
  Extras extras;
  TempDir base("coop-own-values-519-none-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  fs::create_directories(own);   // (no solo save)
  REQUIRE(save::write_coop_save(coop, Slot({.pick = 7, .option = 1}), own) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 0);
  CHECK(At(ReadFile(coop / "slot_00" / "progress.sav"), kOption, save::kSaveTypeBool) == 1);   // (only the pick has a floor)
}

TEST_CASE("own values 519: a co-op slot from before the fix (the host's pick) is not trusted, the solo save's pick is") {
  TempDir base("coop-own-values-519-old-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  GameSaves(own, "slot_00", {.pick = 5}, -100);
  // An older build: the host's pick 7 written into the co-op slot, saved by the game, kept with head 1.
  GameSaves(coop, "slot_01", {.rupee = 50, .pick = 7}, 5);
  REQUIRE(save::keep_own_values(coop));
  REQUIRE(KeptText(coop).rfind("coop-own-values 1\n", 0) == 0);
  {
    const auto kept = save::kept_values(coop);
    REQUIRE(kept);
    CHECK_FALSE(kept->trusted);
  }

  Extras extras;
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 7}), own) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 5);
  CHECK(RupeesIn(coop / "slot_00") == 50);
  CHECK(KeptText(coop).rfind("coop-own-values 2\n", 0) == 0);

  // From then on the co-op slot is trusted: a pick of 9 saved in co-op is read back.
  GameSaves(coop, "slot_02", {.rupee = 60, .pick = 9}, 10);
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 7}), own) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 9);
  // A clear keeps head 2 (and the pick) only because the old file had it.
  CHECK(save::clear_coop_slots(coop) > 0);
  {
    const auto kept = save::kept_values(coop);
    REQUIRE(kept);
    CHECK(kept->trusted);
    CHECK(std::find(kept->values.begin(), kept->values.end(), save::OwnValue{kPick, 9}) != kept->values.end());
  }
}

TEST_CASE("own values 519: an old slot with no solo save to read: Link (0), and a head-1 clear drops the slot's extras") {
  TempDir base("coop-own-values-519-old2-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  fs::create_directories(own);
  GameSaves(coop, "slot_01", {.rupee = 50, .pick = 7}, 5);
  REQUIRE(save::keep_own_values(coop));   // (head 1, an older build)
  Extras extras;
  CHECK(save::clear_coop_slots(coop) == 1);   // (old head 1: the slot's pick 7 is not kept)
  {
    const auto kept = save::kept_values(coop);
    REQUIRE(kept);
    CHECK_FALSE(kept->trusted);
    for (const auto& v : kept->values) CHECK(v.hash != kPick);
  }
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 7}), own) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 0);
  CHECK(RupeesIn(coop / "slot_00") == 50);
}

TEST_CASE("own values 519: a failed slot write leaves the kept file untrusted (the old slot is not vouched for)") {
  TempDir base("coop-own-values-519-fail-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  GameSaves(own, "slot_00", {.pick = 5}, -100);
  GameSaves(coop, "slot_01", {.rupee = 50, .pick = 7}, 5);   // (an older build: the host's pick 7 in the co-op slot)
  REQUIRE(save::keep_own_values(coop));   // (head 1)
  Extras extras;
  save::SaveSlot bad = Slot({.rupee = 5, .pick = 7});
  bad.files.push_back({"not-a-slot-file.sav", Bytes(8, 1)});   // (a slot that cannot be written whole)
  CHECK(save::write_coop_save(coop, bad, own) == save::WriteResult::failed);
  CHECK(PickIn(coop / "slot_01") == 7);   // (the old slot is still there)
  {
    const auto kept = save::kept_values(coop);
    REQUIRE(kept);
    CHECK_FALSE(kept->trusted);
  }
  // The next join still takes the pick from the solo save, never the old slot's host pick.
  REQUIRE(save::write_coop_save(coop, Slot({.rupee = 5, .pick = 7}), own) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 5);
  CHECK(save::kept_values(coop)->trusted);
}

TEST_CASE("own values 519: the save fix runs after our own values (a kept pick with no model is Link)") {
  Extras extras;
  TempDir base("coop-own-values-519-fix-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  GameSaves(own, "slot_00", {.pick = 9}, -100);
  int ran = 0;
  const auto fix = [&](Bytes& progress) {
    ++ran;
    const auto at = save::save_value_at(progress, kPick);
    REQUIRE(at);
    if (progress[at->offset] == 9) progress[at->offset] = 0;   // (pick 9 has no model here)
  };
  REQUIRE(save::write_coop_save(coop, Slot({.pick = 3}), own, nullptr, fix) == save::WriteResult::written);
  CHECK(ran == 1);
  CHECK(PickIn(coop / "slot_00") == 0);
}

TEST_CASE("own values 519: no extras set: the kept file has head 1 and the host's pick is left as it is") {
  TempDir base("coop-own-values-519-off-test");
  const fs::path own = base.path / "5a3c", coop = base.path / "5a3c-coop";
  GameSaves(own, "slot_00", {.pick = 5}, -100);
  GameSaves(coop, "slot_01", {.rupee = 50, .pick = 6}, 5);
  REQUIRE(save::write_coop_save(coop, Slot({.pick = 7}), own) == save::WriteResult::written);
  CHECK(PickIn(coop / "slot_00") == 7);
  CHECK(KeptText(coop) == save::own_values_text(save::read_own_values(FakeSave({.rupee = 50, .pick = 6}))));
  CHECK(KeptText(coop).rfind("coop-own-values 1\n", 0) == 0);
}

TEST_CASE("own values 519: both heads parse, head 2 is trusted") {
  const std::vector<save::OwnValue> v{{kRupee, 5}, {kPick, 3}};
  const auto one = save::parse_kept_values(save::own_values_text(v));
  const auto two = save::parse_kept_values(save::own_values_text(v, true));
  REQUIRE(one);
  REQUIRE(two);
  CHECK_FALSE(one->trusted);
  CHECK(two->trusted);
  CHECK(one->values == v);
  CHECK(two->values == v);
  CHECK(save::parse_own_values(save::own_values_text(v, true)) == v);
  CHECK_FALSE(save::parse_kept_values("coop-own-values 3\n0x1 2\n"));
}
