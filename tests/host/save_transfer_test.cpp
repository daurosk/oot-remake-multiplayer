#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "coop/host/save_transfer.hpp"
#include "coop/protocol/codec.hpp"
#include "../test_temp.h"

namespace save = coop::host::save;
namespace proto = coop::protocol;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {

Bytes Noise(std::size_t n, std::uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes b(n);
  for (auto& x : b) x = static_cast<std::uint8_t>(rng());
  return b;
}

save::SaveSlot Slot(std::uint32_t seed) {
  return {{{"progress.sav", Noise(133616, seed)}, {"caption.sav", Noise(38573, seed + 1)}}};
}

// A fresh folder under the temp folder, removed at the end of the test.
struct TempDir {
  fs::path path;
  explicit TempDir(const char* name) : path(ModTestDir(name)) {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void WriteFile(const fs::path& p, const Bytes& b) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

Bytes ReadFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// What the server does to a part on its way: the host's number in.
proto::SavePart Relayed(proto::SavePart p, std::uint8_t host) {
  p.player_number = host;
  return p;
}

}  // namespace

TEST_CASE("save transfer: CRC-32 is zlib's") {
  const std::string s = "123456789";
  CHECK(save::crc32(Bytes(s.begin(), s.end())) == 0xCBF43926u);
  CHECK(save::crc32(Bytes{}) == 0u);
}

TEST_CASE("save transfer: a slot packs and unpacks, anything else is refused") {
  const auto slot = Slot(1);
  const Bytes packed = save::pack(slot);
  REQUIRE_FALSE(packed.empty());
  auto back = save::unpack(packed);
  REQUIRE(back.has_value());
  CHECK(*back == slot);

  CHECK(save::pack({{{"option.sav", {1}}}}).empty());                       // not a slot file
  CHECK(save::pack({{{"../progress.sav", {1}}}}).empty());                  // no paths
  CHECK(save::pack({{{"caption.sav", {1}}}}).empty());                      // no progress.sav
  CHECK(save::pack({{{"progress.sav", {1}}, {"progress.sav", {2}}}}).empty());  // twice
  CHECK(save::pack({{{"progress.sav", Bytes(proto::kMaxSaveBytes, 0)}}}).empty());  // too large

  Bytes bad = packed;
  bad[0] = 'X';
  CHECK_FALSE(save::unpack(bad));
  bad = packed;
  bad.push_back(0);
  CHECK_FALSE(save::unpack(bad));
  bad = packed;
  bad.pop_back();
  CHECK_FALSE(save::unpack(bad));
}

TEST_CASE("save transfer: a slot goes in parts, each of which encodes, and comes back whole") {
  const Bytes packed = save::pack(Slot(2));
  auto parts = save::split(packed, 9, proto::SaveReason::join, 2);
  REQUIRE(parts.size() == proto::save_part_count(static_cast<std::uint32_t>(packed.size())));
  CHECK(parts.size() == 11);  // about 170 KB in 16 KB parts
  for (const auto& p : parts) {
    Bytes out;
    CHECK(proto::encode(proto::Message{p}, out) == proto::Error::none);
    CHECK(out.size() <= 0xFFFF + proto::kHeaderSize);
  }

  // Out of order and twice: still one complete slot, with the right CRC.
  save::Assembler a;
  std::size_t completes = 0;
  for (std::size_t i = parts.size(); i-- > 0;) {
    const auto r = a.add(Relayed(parts[i], 1), 1);
    CHECK(r != save::Assembler::Result::refused);
    if (i == parts.size() - 1) CHECK(a.add(Relayed(parts[i], 1), 1) == save::Assembler::Result::partial);
    if (r == save::Assembler::Result::complete) ++completes;
  }
  CHECK(completes == 1);
  CHECK(a.reason() == proto::SaveReason::join);
  CHECK(a.take() == packed);
  CHECK(a.take().empty());  // once
}

TEST_CASE("save transfer: parts not from the host, mixed headers and a bad CRC are refused") {
  const Bytes packed = save::pack(Slot(3));
  auto parts = save::split(packed, 4, proto::SaveReason::host_load, 0);
  save::Assembler a;
  CHECK(a.add(Relayed(parts[0], 2), 1) == save::Assembler::Result::refused);  // not the host
  CHECK(a.add(Relayed(parts[0], 1), 0) == save::Assembler::Result::refused);  // no host known
  CHECK(a.add(Relayed(parts[0], 1), 1) == save::Assembler::Result::partial);
  auto mixed = Relayed(parts[1], 1);
  mixed.crc32 ^= 1;
  CHECK(a.add(mixed, 1) == save::Assembler::Result::refused);

  // A newer transfer from the host starts again (the host loaded another save).
  const Bytes newer = save::pack(Slot(4));
  auto parts2 = save::split(newer, 5, proto::SaveReason::host_load, 0);
  save::Assembler::Result last{};
  for (const auto& p : parts2) last = a.add(Relayed(p, 1), 1);
  CHECK(last == save::Assembler::Result::complete);
  CHECK(a.transfer_id() == 5);
  CHECK(a.take() == newer);

  // Bytes changed on the way: every part in, but the CRC differs.
  save::Assembler b;
  auto broken = save::split(packed, 6, proto::SaveReason::join, 3);
  broken[2].data[10] ^= 0xFF;
  for (const auto& p : broken) last = b.add(Relayed(p, 1), 1);
  CHECK(last == save::Assembler::Result::bad_crc);
  CHECK(b.take().empty());
}

TEST_CASE("save transfer: the host answers asks at once with its newest save, also right after its own load") {
  using Send = save::Planner::Send;
  const auto t0 = fs::file_time_type::clock::now();
  const auto later = t0 + std::chrono::seconds(30);
  save::Planner p;
  CHECK(p.due(t0).empty());  // nobody asked

  p.on_ask(2, 0);
  CHECK(p.due(t0) == std::vector<Send>{{2, proto::SaveReason::join}});
  CHECK(p.due(t0).empty());  // once

  // hostsave-fix: the host loaded a save, then a guest asks. The ask is answered at once with the save on disk
  // (it used to wait for the game's next save, and the guest got nothing); every guest gets the next save after it.
  p.on_host_load(later);
  p.on_ask(3, 0);
  CHECK(p.waiting());
  CHECK(p.due(t0) == std::vector<Send>{{3, proto::SaveReason::join}});  // at once, from before the load
  CHECK(p.waiting());
  CHECK(p.due(later).empty());  // nothing new on disk
  CHECK(p.due(later + std::chrono::seconds(1)) == std::vector<Send>{{0, proto::SaveReason::host_load}});
  CHECK_FALSE(p.waiting());
  CHECK(p.idle());
  CHECK(p.due(later + std::chrono::seconds(2)).empty());

  // An ask on the same look as the reload: the reload goes to everyone, once.
  p.on_host_load(later + std::chrono::seconds(5));
  p.on_ask(4, 0);
  CHECK(p.due(later + std::chrono::seconds(6)) == std::vector<Send>{{0, proto::SaveReason::host_load}});
  CHECK(p.idle());
  p.forget(4);

  // A player who left is not answered.
  CHECK(p.on_ask(4, 0));
  p.forget(4);
  CHECK(p.due(later + std::chrono::seconds(3)).empty());
}

TEST_CASE("save transfer: a host with no save tells the asker at once (hostsave-fix)") {
  using Send = save::Planner::Send;
  save::Planner p;
  CHECK(p.on_ask(2, 0));
  CHECK(p.due(std::nullopt) == std::vector<Send>{{2, proto::SaveReason::join, true}});
  CHECK(p.idle());
  CHECK(p.due(std::nullopt).empty());  // once

  // "No save" goes as an ordinary transfer and comes back as no slot, but as "no save".
  const auto none = save::pack_no_save();
  CHECK(save::is_no_save(none));
  CHECK_FALSE(save::unpack(none));
  CHECK_FALSE(save::is_no_save(save::pack(Slot(3))));
  CHECK_FALSE(save::is_no_save(Bytes{}));
  const auto parts = save::split(none, 77, proto::SaveReason::join, 2);
  REQUIRE(parts.size() == 1);
  Bytes wire;
  CHECK(proto::encode(proto::Message{parts[0]}, wire) == proto::Error::none);
  save::Assembler a;
  CHECK(a.add(Relayed(parts[0], 1), 1) == save::Assembler::Result::complete);
  CHECK(save::is_no_save(a.take()));
}

TEST_CASE("save transfer: a half-received save is never written, a slot is written whole (hostsave-fix)") {
  TempDir dir("coop_tests_save_partial");
  const fs::path own = dir.path / "0400486024DEC000";
  const fs::path coop = save::coop_dir_of(own);
  WriteFile(own / "slot_02" / "progress.sav", {7});
  const auto packed = save::pack(Slot(9));
  const auto parts = save::split(packed, 5, proto::SaveReason::join, 2);
  REQUIRE(parts.size() > 2);
  save::Assembler a;
  for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
    CHECK(a.add(Relayed(parts[i], 1), 1) == save::Assembler::Result::partial);
  }
  CHECK(a.take().empty());          // nothing to write until the last part
  CHECK_FALSE(fs::exists(coop));    // and nothing was
  CHECK(a.add(Relayed(parts.back(), 1), 1) == save::Assembler::Result::complete);
  const auto slot = save::unpack(a.take());
  REQUIRE(slot);

  // A stale .part folder (a write cut off earlier) is not loadable, and is replaced.
  WriteFile(coop / "slot_00.part" / "progress.sav", {1});
  CHECK_FALSE(save::newest_slot(coop).has_value());
  CHECK(save::write_coop_save(coop, *slot, own, save::OwnSource{}) == save::WriteResult::written);
  CHECK(ReadFile(coop / "slot_00" / "progress.sav") == slot->files[0].bytes);
  CHECK(ReadFile(coop / "slot_02" / "progress.sav") == slot->files[0].bytes);  // the own folder's slot name too
  CHECK_FALSE(fs::exists(coop / "slot_00.part"));
  CHECK_FALSE(fs::exists(coop / "slot_02.part"));
  CHECK(ReadFile(own / "slot_02" / "progress.sav") == Bytes{7});  // own save untouched
}

TEST_CASE("save transfer: a guest's switch to the host's save goes only on the title, never during a load") {
  using save::PendingStep;
  using save::pending_step;
  CHECK(pending_step(false, true, false) == PendingStep::keep);  // nothing in yet
  CHECK(pending_step(true, true, false) == PendingStep::go);     // in, on the title's menu
  CHECK(pending_step(true, false, false) == PendingStep::keep);  // in, but the title is not up (booting, or a
                                                                 // file loading): never a re-mount under a load
  // Link is in the game (the player's own file or a new game, maybe loaded too early): kept, never switched under it;
  // switched once they are back on the title's menu with no file loaded
  CHECK(pending_step(true, true, true) == PendingStep::keep);
  CHECK(pending_step(false, false, true) == PendingStep::keep);
  CHECK(pending_step(true, false, true) == PendingStep::keep);
}

TEST_CASE("save transfer: a send the full outbox could not take is owed again") {
  using Send = save::Planner::Send;
  const auto t0 = fs::file_time_type::clock::now();
  save::Planner p;
  CHECK(p.on_ask(2, 0));
  const auto first = p.due(t0);
  REQUIRE(first == std::vector<Send>{{2, proto::SaveReason::join}});
  p.retry(first[0]);
  CHECK(p.due(t0) == first);
  // A player who left meanwhile is not sent to.
  p.retry(first[0]);
  p.forget(2);
  p.retry(first[0]);
  CHECK(p.due(t0).empty());
  // The send to everyone after a load comes back too.
  p.on_host_load(t0);
  const auto reload = p.due(t0 + std::chrono::seconds(1));
  REQUIRE(reload == std::vector<Send>{{0, proto::SaveReason::host_load}});
  p.retry(reload[0]);
  CHECK(p.due(t0 + std::chrono::seconds(1)) == reload);
}

TEST_CASE("save transfer: a host's save sent again replaces the co-op slot whole, nothing left beside it") {
  TempDir dir("coop_tests_save_resend");
  const fs::path own = dir.path / "0400486024DEC000";
  const fs::path coop = save::coop_dir_of(own);
  const auto first = Slot(20), second = Slot(30);
  CHECK(save::write_coop_save(coop, first, own, save::OwnSource{}) == save::WriteResult::written);
  CHECK(save::write_coop_save(coop, second, own, save::OwnSource{}) == save::WriteResult::written);
  CHECK(ReadFile(coop / "slot_00" / "progress.sav") == second.files[0].bytes);
  CHECK(ReadFile(coop / "slot_00" / "caption.sav") == second.files[1].bytes);
  CHECK_FALSE(fs::exists(coop / "slot_00.old"));
  CHECK_FALSE(fs::exists(coop / "slot_00.part"));
  // A stale .old from a cut-off write is never loadable and is replaced.
  WriteFile(coop / "slot_00.old" / "progress.sav", {1});
  CHECK(save::newest_slot(coop) == coop / "slot_00");
  CHECK(save::write_coop_save(coop, first, own, save::OwnSource{}) == save::WriteResult::written);
  CHECK(ReadFile(coop / "slot_00" / "progress.sav") == first.files[0].bytes);
  CHECK_FALSE(fs::exists(coop / "slot_00.old"));
}

TEST_CASE("save transfer: a guest that asks again and again gets the save once") {
  using Send = save::Planner::Send;
  const auto t0 = fs::file_time_type::clock::now();
  save::Planner p;
  CHECK(p.on_ask(2, 0));
  for (int i = 0; i < 100; ++i) CHECK_FALSE(p.on_ask(2, 1000 * static_cast<std::uint64_t>(i)));
  CHECK(p.due(t0) == std::vector<Send>{{2, proto::SaveReason::join}});
  for (int i = 0; i < 100; ++i) CHECK_FALSE(p.on_ask(2, 0));
  CHECK(p.idle());
  CHECK(p.due(t0).empty());
  // It left and a player with its number joined: that one may ask.
  p.forget(2);
  CHECK(p.on_ask(2, 0));
  CHECK(p.due(t0) == std::vector<Send>{{2, proto::SaveReason::join}});
}

TEST_CASE("save transfer: an ask again after 10 s is answered again (a lost answer, a rejoin before PLAYER_LEFT)") {
  // Revirie 0.10.1: the guest closed the game and joined again; the host still held its first ask as answered
  // ("once a player") and sent nothing, so the guest's title never got a Continue.
  using Send = save::Planner::Send;
  const auto t0 = fs::file_time_type::clock::now();
  const std::uint64_t s = 1'000'000;
  save::Planner p;
  CHECK(p.on_ask(2, 5 * s));
  CHECK(p.due(t0) == std::vector<Send>{{2, proto::SaveReason::join}});
  CHECK_FALSE(p.on_ask(2, 5 * s + save::Planner::kReaskUs - 1));
  CHECK(p.on_ask(2, 5 * s + save::Planner::kReaskUs));
  CHECK(p.due(t0) == std::vector<Send>{{2, proto::SaveReason::join}});
  // and the 10 s start over from that one
  CHECK_FALSE(p.on_ask(2, 5 * s + save::Planner::kReaskUs + 3 * s));
  // another player is never held up by it
  CHECK(p.on_ask(3, 5 * s + save::Planner::kReaskUs + 3 * s));
}

TEST_CASE("save transfer: a guest asks again when nothing at all came, or the transfer stopped part way") {
  const std::uint64_t s = 1'000'000;
  save::GuestSession g;
  CHECK_FALSE(save::reask_due(g, 100 * s));   // never asked: the first ask is not a re-ask
  g.asked = true;
  g.asked_us = 10 * s;
  g.asks = 1;
  CHECK_FALSE(save::reask_due(g, 10 * s + save::kGuestReaskUs - 1));
  CHECK(save::reask_due(g, 10 * s + save::kGuestReaskUs));
  // parts came after the ask, none kept yet: nothing to ask for
  save::GuestSession part = g;
  part.last_part_us = 11 * s;
  CHECK_FALSE(save::reask_due(part, 100 * s));
  // a transfer under way (a part came just now), then stopped part way: asked again once it is quiet
  save::GuestSession stalled = g;
  const auto parts = save::split(save::pack(Slot(5)), 3, proto::SaveReason::join, 2);
  REQUIRE(parts.size() > 2);
  REQUIRE(stalled.assembler.add(Relayed(parts[0], 1), 1) == save::Assembler::Result::partial);
  stalled.last_part_us = 12 * s;
  CHECK_FALSE(save::reask_due(stalled, 12 * s + save::kGuestReaskUs - 1));   // still coming
  CHECK(save::reask_due(stalled, 12 * s + save::kGuestReaskUs));
  // just asked again: not again before kGuestReaskUs (the old parts are still kept)
  stalled.asked_us = 12 * s + save::kGuestReaskUs;
  stalled.asks = 2;
  CHECK_FALSE(save::reask_due(stalled, stalled.asked_us + save::kGuestReaskUs - 1));
  CHECK(save::reask_due(stalled, stalled.asked_us + save::kGuestReaskUs));
  // the new transfer's parts come in: not while they come
  stalled.last_part_us = stalled.asked_us + 2 * s;
  CHECK_FALSE(save::reask_due(stalled, stalled.asked_us + save::kGuestReaskUs));
  // the save is in, written, or the host said it has none
  save::GuestSession in = g;
  in.unwritten = save::SaveSlot{};
  CHECK_FALSE(save::reask_due(in, 100 * s));
  save::GuestSession ready = g;
  ready.ready = true;
  CHECK_FALSE(save::reask_due(ready, 100 * s));
  save::GuestSession none = g;
  none.no_save = true;
  CHECK_FALSE(save::reask_due(none, 100 * s));
  // at most kGuestMaxAsks a session
  save::GuestSession many = g;
  many.asks = save::kGuestMaxAsks;
  CHECK_FALSE(save::reask_due(many, 100 * s));
}

TEST_CASE("save transfer: a guest gives up once after its last ask, and Loading ends") {
  using N = save::GuestNotices;
  const std::uint64_t s = 1'000'000;
  save::GuestSession g;
  g.asked = true;
  g.asked_us = 10 * s;
  g.asks = save::kGuestMaxAsks - 1;
  CHECK_FALSE(save::give_up_due(g, 100 * s));   // asks left: it asks again instead
  CHECK(save::reask_due(g, 100 * s));
  // the last ask: a transfer starts, then stops part way
  N n;
  n.on_in_game(false);
  g.asks = save::kGuestMaxAsks;
  const auto parts = save::split(save::pack(Slot(5)), 3, proto::SaveReason::join, 2);
  REQUIRE(parts.size() > 2);
  REQUIRE(g.assembler.add(Relayed(parts[0], 1), 1) == save::Assembler::Result::partial);
  g.last_part_us = 12 * s;
  CHECK(n.on_part(parts[0].transfer_id, parts.size()) == N::kLoading);
  CHECK_FALSE(save::give_up_due(g, 12 * s + save::kGuestReaskUs - 1));   // still coming
  CHECK_FALSE(save::reask_due(g, 12 * s + save::kGuestReaskUs));         // no asks left
  REQUIRE(save::give_up_due(g, 12 * s + save::kGuestReaskUs));
  CHECK(n.on_gave_up() == N::kGaveUp);
  g.gave_up = true;
  CHECK_FALSE(n.loading());
  CHECK_FALSE(save::give_up_due(g, 100 * s));   // said once
  // the player loads their own save later: not "too early"
  CHECK(n.on_in_game(true).empty());
  // nothing at all came after the last ask: gives up too; never once the save is in
  save::GuestSession quiet;
  quiet.asked = true;
  quiet.asked_us = 10 * s;
  quiet.asks = save::kGuestMaxAsks;
  CHECK(save::give_up_due(quiet, 10 * s + save::kGuestReaskUs));
  save::GuestSession ready = quiet;
  ready.ready = true;
  CHECK_FALSE(save::give_up_due(ready, 100 * s));
  CHECK(N::kGaveUp == "The host's save did not come: play on, or join again to get it.");
}

namespace {
// What coop_save.cpp OnEvent does with each part: note_part, then add, then note_dropped when nothing was kept.
save::Assembler::Result Feed(save::GuestSession& g, const std::vector<proto::SavePart>& parts, std::uint8_t from,
                             std::uint64_t now_us) {
  save::Assembler::Result last{};
  for (const auto& p : parts) {
    save::note_part(g, p.transfer_id, now_us);
    last = g.assembler.add(Relayed(p, from), 1);
    if (last == save::Assembler::Result::bad_crc || last == save::Assembler::Result::refused) save::note_dropped(g);
  }
  return last;
}

std::vector<proto::SavePart> Damaged(std::uint32_t transfer_id, std::uint32_t seed) {
  auto parts = save::split(save::pack(Slot(seed)), transfer_id, proto::SaveReason::join, 2);
  parts[1].data[10] ^= 0xFF;
  return parts;
}
}  // namespace

TEST_CASE("save transfer: a guest whose save came damaged asks again by itself and gets in (fix-save-damaged-stuck)") {
  // Before: note_part moved last_part_us past asked_us and the bad CRC left nothing in the assembler, so neither
  // "nothing came" nor "stopped part way" held: no re-ask, no give-up, save_coming true for ever (Resync: "already
  // on its way"), the guest at the title for ever.
  const std::uint64_t s = 1'000'000;
  save::GuestSession g;
  g.asked = true;
  g.asked_us = 10 * s;
  g.asks = 1;
  REQUIRE(Feed(g, Damaged(3, 5), 1, 11 * s) == save::Assembler::Result::bad_crc);
  CHECK(g.assembler.received() == 0);
  CHECK(g.dropped);
  CHECK(save::save_coming(g, 11 * s, 10 * s));   // asked again soon: still coming
  CHECK_FALSE(save::reask_due(g, 10 * s + save::kGuestReaskUs - 1));
  REQUIRE(save::reask_due(g, 10 * s + save::kGuestReaskUs));
  // the ask goes out (coop_save.cpp OnFrame), the host sends the save again, whole
  g.asked_us = 10 * s + save::kGuestReaskUs;
  g.asks = 2;
  g.dropped = false;
  const Bytes packed = save::pack(Slot(5));
  const auto good = save::split(packed, 4, proto::SaveReason::join, 2);
  REQUIRE(Feed(g, good, 1, g.asked_us + s) == save::Assembler::Result::complete);
  CHECK(g.assembler.take() == packed);
}

TEST_CASE("save transfer: a save damaged on every ask ends in the give-up, and Resync can ask again") {
  const std::uint64_t s = 1'000'000;
  save::GuestSession g;
  std::uint64_t now = 10 * s;
  g.asked = true;
  g.asked_us = now;
  g.asks = 1;
  for (std::uint32_t t = 1;; ++t) {
    REQUIRE(Feed(g, Damaged(t, 5), 1, now + s) == save::Assembler::Result::bad_crc);
    CHECK_FALSE(save::give_up_due(g, now + save::kGuestReaskUs - 1));
    CHECK_FALSE(save::reask_due(g, now + save::kGuestReaskUs - 1));
    now += save::kGuestReaskUs;
    if (g.asks == save::kGuestMaxAsks) break;
    REQUIRE(save::reask_due(g, now));
    CHECK_FALSE(save::give_up_due(g, now));
    g.asked_us = now;
    ++g.asks;
    g.dropped = false;
  }
  CHECK_FALSE(save::reask_due(g, now));   // no asks left
  REQUIRE(save::give_up_due(g, now));     // GuestNotices::on_gave_up: kGaveUp in the chat
  g.gave_up = true;
  CHECK_FALSE(save::give_up_due(g, now + 100 * s));   // said once
  CHECK_FALSE(save::save_coming(g, now, 10 * s));      // nothing on its way: the Resync row asks again
  CHECK(save::resync_check(true, true, save::save_coming(g, now, 10 * s)) == save::ResyncCheck::go);
}

TEST_CASE("save transfer: a refused first part (the old host just after a host change) is asked again") {
  const std::uint64_t s = 1'000'000;
  save::GuestSession g;
  g.asked = true;
  g.asked_us = 10 * s;
  g.asks = 1;
  const auto parts = save::split(save::pack(Slot(5)), 3, proto::SaveReason::join, 2);
  REQUIRE(Feed(g, {parts[0]}, 2, 11 * s) == save::Assembler::Result::refused);   // from player 2, not the host 1
  CHECK(g.dropped);
  REQUIRE(save::reask_due(g, 10 * s + save::kGuestReaskUs));
  // a refused part while the host's own transfer comes in is no drop: the transfer goes on
  save::GuestSession mid;
  mid.asked = true;
  mid.asked_us = 10 * s;
  mid.asks = 1;
  REQUIRE(Feed(mid, {parts[0]}, 1, 11 * s) == save::Assembler::Result::partial);
  REQUIRE(Feed(mid, {parts[1]}, 2, 12 * s) == save::Assembler::Result::refused);
  CHECK_FALSE(mid.dropped);
  CHECK_FALSE(save::reask_due(mid, 12 * s + save::kGuestReaskUs - 1));
  CHECK(save::reask_due(mid, 12 * s + save::kGuestReaskUs));   // (it stalled: the old rule)
}

TEST_CASE("save transfer: a guest keeping its own saves is never told its load came too early once the save is in") {
  // smoke-load-0130: race mode / LICHII_COOP_TEST_OWN_SAVE: the host's save comes whole but is not written
  // (coop_save.cpp WriteSlot); the guest then loads its own file: no kTooEarly.
  using N = save::GuestNotices;
  N n;
  CHECK(n.on_in_game(false).empty());
  const auto parts = save::split(save::pack(Slot(5)), 3, proto::SaveReason::join, 2);
  REQUIRE(parts.size() > 1);
  CHECK(n.on_part(parts[0].transfer_id, parts.size()) == N::kLoading);
  CHECK(n.loading());
  n.on_kept_own();
  CHECK_FALSE(n.loading());
  CHECK(n.on_in_game(true).empty());
  // before it is in, a load is still too early
  N early;
  CHECK(early.on_in_game(false).empty());
  CHECK(early.on_part(parts[0].transfer_id, parts.size()) == N::kLoading);
  CHECK(early.on_in_game(true) == N::kTooEarly);
}

TEST_CASE("save transfer: after giving up, a new transfer from the host can give up again") {
  using N = save::GuestNotices;
  const std::uint64_t s = 1'000'000;
  save::GuestSession g;
  N n;
  n.on_in_game(false);
  g.asked = true;
  g.asked_us = 10 * s;
  g.asks = save::kGuestMaxAsks;
  const auto first = save::split(save::pack(Slot(5)), 3, proto::SaveReason::join, 2);
  REQUIRE(g.assembler.add(Relayed(first[0], 1), 1) == save::Assembler::Result::partial);
  save::note_part(g, 3, 12 * s);
  CHECK(n.on_part(3, first.size()) == N::kLoading);
  REQUIRE(save::give_up_due(g, 12 * s + save::kGuestReaskUs));
  CHECK(n.on_gave_up() == N::kGaveUp);
  g.gave_up = true;
  // more parts of the same transfer: still given up
  save::note_part(g, 3, 40 * s);
  CHECK(g.gave_up);
  CHECK_FALSE(save::give_up_due(g, 40 * s + save::kGuestReaskUs));
  // the host loads another save: a new transfer starts, Loading again, and it stalls too
  const auto second = save::split(save::pack(Slot(6)), 4, proto::SaveReason::host_load, 2);
  REQUIRE(g.assembler.add(Relayed(second[0], 1), 1) == save::Assembler::Result::partial);
  save::note_part(g, 4, 50 * s);
  CHECK_FALSE(g.gave_up);
  CHECK(n.on_part(4, second.size()) == N::kLoading);
  CHECK(n.loading());
  CHECK_FALSE(save::give_up_due(g, 50 * s + save::kGuestReaskUs - 1));
  REQUIRE(save::give_up_due(g, 50 * s + save::kGuestReaskUs));
  CHECK(n.on_gave_up() == N::kGaveUp);
  CHECK_FALSE(n.loading());
}

TEST_CASE("save transfer: the newest slot is found and read") {
  TempDir dir("coop_tests_save_newest");
  const fs::path game = dir.path / "0400486024DEC000";
  WriteFile(game / "slot_00" / "progress.sav", {1});
  WriteFile(game / "slot_03" / "progress.sav", {3, 3});
  WriteFile(game / "slot_03" / "caption.sav", {4});
  WriteFile(game / "slot_05" / "caption.sav", {5});  // no progress: not a save
  WriteFile(game / "option.sav", {9});
  const auto now = fs::file_time_type::clock::now();
  fs::last_write_time(game / "slot_00" / "progress.sav", now - std::chrono::hours(1));
  fs::last_write_time(game / "slot_03" / "progress.sav", now);

  const auto newest = save::newest_slot(game);
  REQUIRE(newest.has_value());
  CHECK(newest->filename() == "slot_03");
  CHECK(save::newest_write(game) == now);
  const auto slot = save::read_slot(*newest);
  REQUIRE(slot.has_value());
  CHECK(*slot == save::SaveSlot{{{"progress.sav", {3, 3}}, {"caption.sav", {4}}}});
  CHECK_FALSE(save::read_slot(game / "slot_05"));
  CHECK_FALSE(save::newest_slot(dir.path / "missing"));
}

TEST_CASE("save transfer: the host's slot goes only into the co-op folder, never over the player's own saves") {
  TempDir dir("coop_tests_save_write");
  const fs::path own = dir.path / "0400486024DEC000";
  const fs::path coop = save::coop_dir_of(own);
  CHECK(coop.filename() == "0400486024DEC000-coop");
  CHECK(save::own_dir_of(coop) == own);
  CHECK(save::coop_dir_of(coop) == coop);
  CHECK(save::is_coop_dir(coop));
  CHECK_FALSE(save::is_coop_dir(own));
  CHECK_FALSE(save::is_coop_dir(dir.path / "-coop"));

  const Bytes own_progress{7, 7, 7};
  WriteFile(own / "slot_00" / "progress.sav", own_progress);
  WriteFile(own / "slot_01" / "progress.sav", own_progress);
  WriteFile(own / "option.sav", {1, 2});
  WriteFile(own / "account.sav", {3});
  const save::SaveSlot host{{{"progress.sav", {9, 9}}, {"caption.sav", {8}}}};

  // Refused: the player's own folder, or the two swapped.
  CHECK(save::write_coop_save(own, host, own, save::OwnSource{}) == save::WriteResult::not_coop);
  CHECK(save::write_coop_save(own, host, coop, save::OwnSource{}) == save::WriteResult::not_coop);
  CHECK(ReadFile(own / "slot_00" / "progress.sav") == own_progress);
  CHECK_FALSE(fs::exists(own / "slot_00" / "caption.sav"));

  // Written: slot_00 of the co-op folder, the player's settings copied in.
  WriteFile(coop / "slot_04" / "progress.sav", {1});  // the guest's own co-op autosave
  WriteFile(coop / "option.sav", {5});                // the co-op folder's settings stay
  CHECK(save::write_coop_save(coop, host, own, save::OwnSource{}) == save::WriteResult::written);
  CHECK(ReadFile(coop / "slot_00" / "progress.sav") == Bytes{9, 9});
  CHECK(ReadFile(coop / "slot_00" / "caption.sav") == Bytes{8});
  CHECK(ReadFile(coop / "slot_04" / "progress.sav") == Bytes{9, 9});  // every co-op slot is the host's
  CHECK(ReadFile(coop / "slot_01" / "progress.sav") == Bytes{9, 9});  // and every slot name of the own folder
  CHECK(ReadFile(coop / "option.sav") == Bytes{5});
  CHECK(ReadFile(coop / "account.sav") == Bytes{3});
  CHECK_FALSE(fs::exists(coop / "slot_00" / "progress.sav.tmp"));

  // The player's own saves are as they were.
  CHECK(ReadFile(own / "slot_00" / "progress.sav") == own_progress);
  CHECK(ReadFile(own / "slot_01" / "progress.sav") == own_progress);
  CHECK(ReadFile(own / "option.sav") == Bytes{1, 2});
  CHECK(ReadFile(own / "account.sav") == Bytes{3});
  CHECK(fs::exists(own / "account.sav"));  // copied, not moved
}

TEST_CASE("save transfer: which save folder a game plays from (issue 167)") {
  using coop::host::save::folder_choice;
  using coop::host::save::FolderChoice;
  // a fixed folder (the emulator): LICHII_COOP_HOST_SAVE (play.ps1: 1 for a join by address or invite code, 0 for
  // a host) decides
  CHECK(folder_choice(true, false, false, false, false) == FolderChoice::coop);
  CHECK(folder_choice(false, false, true, false, false) == FolderChoice::own);
  // switchable (Hookshot): the session's role, never the variable (the title menu may Host or Join after any start)
  CHECK(folder_choice(true, true, true, true, false) == FolderChoice::own);    // started as a join, then hosted
  CHECK(folder_choice(false, true, true, false, false) == FolderChoice::coop); // started as a host, then joined
  CHECK(folder_choice(true, true, false, false, false) == FolderChoice::wait);
  // a fixed folder (the emulator) without it: the player's own saves, whatever coop.ini says
  CHECK(folder_choice(std::nullopt, false, true, false, false) == FolderChoice::own);
  // switchable (Hookshot): the session decides, once connected to a host
  CHECK(folder_choice(std::nullopt, true, false, false, false) == FolderChoice::wait);
  CHECK(folder_choice(std::nullopt, true, true, false, false) == FolderChoice::coop);   // a title-menu Join or an invite
  CHECK(folder_choice(std::nullopt, true, true, true, false) == FolderChoice::own);     // the host, even with an old
                                                                                         // friend's address in coop.ini
  // a guest that joins with a save loaded (the pause menu's Join) asks for the host's save too: before, it kept its
  // own saves and never asked, so nothing of the host's unshared state reached it (player reports 107, 120)
  CHECK(folder_choice(std::nullopt, true, true, false, true) == FolderChoice::coop_later);
  CHECK(folder_choice(std::nullopt, true, true, true, true) == FolderChoice::own);      // the host, a save loaded
  CHECK(folder_choice(std::nullopt, true, false, false, true) == FolderChoice::wait);
  // the emulator's fixed folder never changes under a game: the variable only
  CHECK(folder_choice(std::nullopt, false, true, false, true) == FolderChoice::own);
  CHECK(folder_choice(true, false, true, false, true) == FolderChoice::coop);
}

TEST_CASE("save transfer: a guest that joins with a file loaded asks and gets the save on the title (reports 107, 120)") {
  using N = save::GuestNotices;
  // The folder played from is not touched: the slot that came waits (pending_step) until the title's menu is up.
  const Bytes packed = save::pack(Slot(4));
  save::GuestSession s;
  N n{true};   // (Link is in the game when the session starts)
  CHECK(n.on_in_game(true).empty());            // the file played was loaded before the ask: never "too early"
  s.asked = true;
  const auto parts = save::split(packed, 31, proto::SaveReason::join, 2);
  REQUIRE(parts.size() > 1);
  CHECK(n.on_part(31, parts.size()) == N::kLoading);
  CHECK(n.on_in_game(true).empty());
  for (const auto& part : parts) {
    save::note_part(s, part.transfer_id, 1);
    if (s.assembler.add(Relayed(part, 1), 1) == save::Assembler::Result::complete) s.unwritten = save::unpack(s.assembler.take());
  }
  REQUIRE(s.unwritten);
  CHECK_FALSE(save::reask_due(s, 1 + save::kGuestReaskUs));   // the save is in: no more asks while it waits
  using save::PendingStep;
  CHECK(save::pending_step(true, false, true) == PendingStep::keep);   // in the game: nothing changes
  CHECK(save::pending_step(true, true, true) == PendingStep::keep);    // (the title's mark with Link still there)
  CHECK(save::pending_step(true, true, false) == PendingStep::go);     // back on the title: written and switched to
  CHECK(n.on_in_game(false).empty());
  CHECK(n.on_ready(false) == N::kSuccessTitle);
  CHECK(n.on_in_game(true).empty());            // loading the host's save after Success
  // The line the guest reads when it joins says where the save is taken.
  CHECK(N::kJoinedPlaying.find("go back to the title") != std::string_view::npos);
  CHECK(N::kJoinedPlaying.find("Success") != std::string_view::npos);
  CHECK(N::kTitleAsked.find("Success") != std::string_view::npos);  // the title's own ask (review of #278)
}

TEST_CASE("save transfer: a new session with a file still loaded chooses again without the title") {
  using save::rejoined_in_game;
  // The last session ended during play (decide_again keeps its choice: no switch under a game being played); the
  // player joins or hosts again from the pause menu. Before, the old choice stayed and the new session had none: a
  // guest did not ask, and Resync from host said "not a guest in a session".
  CHECK_FALSE(save::decide_again(true, true, true));
  CHECK(rejoined_in_game(true, true, true, true));
  CHECK_FALSE(rejoined_in_game(true, false, true, true));   // the same session (a reconnect is not an end)
  CHECK_FALSE(rejoined_in_game(true, true, false, true));   // not connected to a host yet
  CHECK_FALSE(rejoined_in_game(true, true, true, false));   // on the title: decide_again's reset decides
  CHECK_FALSE(rejoined_in_game(false, true, true, true));   // nothing chosen yet: the first choice decides
}

TEST_CASE("save transfer: a role change in the same client ends the choice (row 273)") {
  using save::role_changed;
  CHECK(role_changed(true, true, false, true));         // a guest hosts now (host migration, or first back)
  CHECK(role_changed(true, true, true, false));         // the old host came back after another game: a guest now
  CHECK_FALSE(role_changed(true, true, false, false));  // a reconnect that keeps the role is no end
  CHECK_FALSE(role_changed(true, true, true, true));
  CHECK_FALSE(role_changed(true, false, false, true));  // reconnecting (no host known yet): nothing read
  CHECK_FALSE(role_changed(false, true, false, true));  // nothing chosen yet: the first choice decides
}

TEST_CASE("save transfer: back on the own folder on the title unless a live session holds it (row 273)") {
  using save::home_due;
  CHECK(home_due(true, true, false, false));         // a lone host, or the session ended (Leave, solo)
  CHECK_FALSE(home_due(true, true, false, true));    // a live guest, or a new host whose group stayed: kept
  CHECK_FALSE(home_due(true, true, true, false));    // never under a game being played
  CHECK_FALSE(home_due(true, false, false, false));  // the title's menu not up (a file being picked or loaded)
  CHECK_FALSE(home_due(false, true, false, false));  // already on its own folder
}

TEST_CASE("save transfer: a new host keeps the group's save only with others staying (row 273)") {
  using save::keeps_group_save;
  CHECK(keeps_group_save(true, true));          // host migration, a guest stays: the group's game goes on
  CHECK_FALSE(keeps_group_save(true, false));   // alone (a lone rejoiner): its own saves
  CHECK_FALSE(keeps_group_save(false, true));   // not on the co-op folder: nothing to keep
}

TEST_CASE("save transfer: row 273's cases end on the folder of the role the game has") {
  using save::FolderChoice;
  // What CoopSave's SwitchFrame holds after its choice: a guest of the session (g_use) or a new host that kept the
  // group's save (g_group_save).
  const auto held = [](bool decided, bool use, bool group) { return decided && (use || group); };
  // NS-leave-solo: a guest on the title (co-op folder), the host's game killed and the server restarted; the guest
  // reconnects ALONE with the same client and is the first back, so it hosts (keeping its number 2). Before, a
  // reconnect was never an end: it stayed on the co-op folder as a host until the game restarted.
  bool over = save::role_changed(true, true, false, true);
  CHECK(over);
  CHECK(save::decide_again(true, over, false));
  CHECK(save::folder_choice(std::nullopt, true, true, true, false) == FolderChoice::own);
  bool group = save::keeps_group_save(true, false);
  CHECK_FALSE(group);
  CHECK(save::home_due(true, true, false, held(true, false, group)));   // own saves
  // Host migration on the title, a guest staying: chosen again as the host, but the folder is unchanged (the group's
  // save), also across later titles in the session.
  over = save::role_changed(true, true, false, true);
  CHECK(save::decide_again(true, over, false));
  group = save::keeps_group_save(true, true);
  CHECK(group);
  CHECK_FALSE(save::home_due(true, true, false, held(true, false, group)));
  // Host migration while the guest plays the host's save, a guest staying: no switch under the game, the session
  // chooses again at once (DecideInGame), and on the next title the group's save stays.
  over = save::role_changed(true, true, false, true);
  CHECK_FALSE(save::decide_again(true, over, true));
  CHECK(save::rejoined_in_game(true, over, true, true));
  CHECK_FALSE(save::home_due(true, true, false, held(true, false, save::keeps_group_save(true, true))));
  // The same with nobody staying: home on the next title.
  CHECK(save::home_due(true, true, false, held(true, false, save::keeps_group_save(true, false))));
  // The session ended (Leave, the server gone) on the co-op folder: nothing decided, home on the title (solo).
  CHECK(save::home_due(true, true, false, held(false, false, false)));
  // A server restart where another game came back first: the old host is a guest now, on the title it asks for
  // the new host's save (folder_choice's coop), in the game it asks and switches on the title (coop_later).
  over = save::role_changed(true, true, true, false);
  CHECK(save::decide_again(true, over, false));
  CHECK(save::folder_choice(std::nullopt, true, true, false, false) == FolderChoice::coop);
  CHECK(save::folder_choice(std::nullopt, true, true, false, true) == FolderChoice::coop_later);
  // A reconnect to the same server (a timeout) with the same role: the guest keeps the host's save.
  over = save::role_changed(true, true, false, false);
  CHECK_FALSE(save::decide_again(true, over, false));
  CHECK_FALSE(save::home_due(true, true, false, held(true, true, false)));
}

TEST_CASE("save transfer: a co-op folder is emptied of slots before the host's save comes (issue 167)") {
  namespace fs = std::filesystem;
  const fs::path base = ModTestDir("coop-clear-slots-test");
  std::error_code ec;
  fs::remove_all(base, ec);
  const fs::path coop = base / "0123-coop", own = base / "0123";
  for (const char* d : {"slot_00", "slot_03", "other"}) fs::create_directories(coop / d);
  std::ofstream(coop / "slot_00" / "progress.sav") << "an older host's save";
  std::ofstream(coop / "option.sav") << "settings";
  fs::create_directories(own / "slot_00");
  CHECK(coop::host::save::clear_coop_slots(coop) == 2);
  CHECK_FALSE(fs::exists(coop / "slot_00"));
  CHECK_FALSE(fs::exists(coop / "slot_03"));
  CHECK(fs::exists(coop / "other"));       // not a slot: left
  CHECK(fs::exists(coop / "option.sav"));  // the player's settings stay
  CHECK(coop::host::save::clear_coop_slots(own) == -1);   // never the player's own folder
  CHECK(fs::exists(own / "slot_00"));
  CHECK(coop::host::save::clear_coop_slots(base / "none-coop") == 0);
  fs::remove_all(base, ec);
}

TEST_CASE("save transfer: the folder is chosen again for each session, never with a save loaded") {
  using coop::host::save::decide_again;
  CHECK(decide_again(true, true, false));     // Join, back to the title, then Host: chosen again
  CHECK_FALSE(decide_again(true, false, false));  // the same session (or a reconnect): kept
  CHECK_FALSE(decide_again(true, true, true));    // Link in the game: no switch
  CHECK_FALSE(decide_again(false, true, false));  // nothing chosen yet
}

TEST_CASE("save transfer: two Join sessions in one run each ask once and get the save") {
  const Bytes packed = save::pack(Slot(2));
  save::GuestSession s;
  for (int session = 0; session < 2; ++session) {
    if (session == 1) {
      CHECK(coop::host::save::decide_again(true, true, false));
      s = save::GuestSession{};   // (CoopSave: what decide_again resets)
    }
    CHECK_FALSE(s.asked);   // this session's ask has not gone out: it will
    CHECK_FALSE(s.ready);
    s.asked = true;         // the ask goes out once
    const auto parts = save::split(packed, 20 + static_cast<std::uint32_t>(session), proto::SaveReason::join, 1);
    std::size_t completes = 0;
    for (const auto& p : parts) {
      if (s.assembler.add(Relayed(p, 1), 1) == save::Assembler::Result::complete) ++completes;
    }
    CHECK(completes == 1);
    CHECK(s.assembler.take() == packed);
    s.ready = true;
  }
}

TEST_CASE("save transfer: the guest's lines come in order: loading, (too early), success") {
  using N = save::GuestNotices;
  // at the title: loading once per transfer, then success at the title
  N n;
  CHECK(n.on_in_game(false).empty());
  CHECK(n.on_part(7, 11) == N::kLoading);
  CHECK(n.on_part(7, 11).empty());   // (the same transfer's other parts)
  CHECK(n.loading());
  CHECK(n.on_in_game(false).empty());
  CHECK(n.on_ready(false) == N::kSuccessTitle);
  CHECK_FALSE(n.loading());
  CHECK(n.on_in_game(true).empty());   // (loading a save after Success: nothing to say)
  // the player loads a save while it loads: told once to load again after Success
  N early;
  early.on_in_game(false);
  CHECK(early.on_part(3, 11) == N::kLoading);
  CHECK(early.on_in_game(true) == N::kTooEarly);
  CHECK(early.on_in_game(true).empty());
  early.on_in_game(false);
  CHECK(early.on_in_game(true).empty());   // (once a transfer)
  CHECK(early.on_ready(true) == N::kSuccessPlaying);
  // during play (a join in the game, or the host loaded another save): no "too early" for being in the game,
  // success says the changes need a load
  N playing;
  playing.on_in_game(true);
  CHECK(playing.on_part(9, 11) == N::kLoading);
  CHECK(playing.on_in_game(true).empty());
  CHECK(playing.on_ready(true) == N::kSuccessPlaying);
  // the host loads another save later: a new transfer says loading again
  CHECK(playing.on_part(10, 11) == N::kLoading);
  CHECK(playing.on_ready(true) == N::kSuccessPlaying);
  // the owner's exact wording
  CHECK(N::kLoading == "Host save loading, don't load a save.");
  CHECK(N::kSuccessTitle == "Success, load any save.");
  CHECK(N::kSuccessPlaying == "Success, load any save for changes to occur.");
}

TEST_CASE("save transfer: no Loading for a no-save answer, a failed transfer ends Loading") {
  using N = save::GuestNotices;
  // the host has no save: its answer is one part; no Loading, and loading a save then is not "too early"
  N none;
  none.on_in_game(false);
  CHECK(none.on_part(4, 1).empty());
  CHECK_FALSE(none.loading());
  none.on_no_save();
  CHECK(none.on_in_game(true).empty());
  // a save that came damaged (or could not be read, written or switched to): Loading ends, no "too early" after
  N failed;
  failed.on_in_game(false);
  CHECK(failed.on_part(5, 11) == N::kLoading);
  failed.on_failed();
  CHECK_FALSE(failed.loading());
  CHECK(failed.on_in_game(true).empty());
  // the host's next send is a new transfer: Loading again
  failed.on_in_game(false);
  CHECK(failed.on_part(6, 11) == N::kLoading);
  CHECK(failed.loading());
}

TEST_CASE("save transfer: loaded too early, the save still comes and is switched to back on the title") {
  using N = save::GuestNotices;
  using save::PendingStep;
  using save::pending_step;
  N n;
  bool slot_in = false, in_game = false, title = true;
  n.on_in_game(in_game);
  CHECK(n.on_part(8, 11) == N::kLoading);
  // the player loads their own file while it comes: told to go back to the title after Success
  title = false;
  in_game = true;
  CHECK(n.on_in_game(in_game) == N::kTooEarly);
  // the rest comes in while they play: kept, never switched under the game
  slot_in = true;
  CHECK(pending_step(slot_in, title, in_game) == PendingStep::keep);
  // back on the title's menu with no file loaded: switched, then Success (at the title)
  in_game = false;
  title = true;
  CHECK(n.on_in_game(in_game).empty());
  CHECK(pending_step(slot_in, title, in_game) == PendingStep::go);
  CHECK(n.on_ready(in_game) == N::kSuccessTitle);
}

// Player report 120: the host answered joins with its newest slot on disk by write time, not the slot its game
// plays. A player who loads an older slot (or saved another one earlier) gave the guests the wrong save
// (roxas7833's host log: "sending slot_02 ... to player 2", then its game played slot_01).
TEST_CASE("save transfer: the slot sent is the one the host's game plays, not the newest on disk (report 120)") {
  TempDir dir("coop_tests_save_played");
  const fs::path game = dir.path / "5a3c";
  WriteFile(game / "slot_01" / "progress.sav", {1});
  WriteFile(game / "slot_02" / "progress.sav", {2});
  const auto t = fs::last_write_time(game / "slot_01" / "progress.sav");
  fs::last_write_time(game / "slot_02" / "progress.sav", t + std::chrono::hours(1));  // slot_02 saved last
  REQUIRE(save::newest_slot(game) == game / "slot_02");

  bool used = true;
  CHECK(save::slot_to_send(game, std::nullopt, &used) == game / "slot_02");  // not known: the newest, as before
  CHECK_FALSE(used);
  CHECK(save::slot_to_send(game, game / "slot_01", &used) == game / "slot_01");  // the played one
  CHECK(used);
  // Never a folder that is not one of this game's slots, or a slot with no progress.sav: the newest then.
  CHECK(save::slot_to_send(game, dir.path / "other" / "slot_01", &used) == game / "slot_02");
  CHECK_FALSE(used);
  CHECK(save::slot_to_send(game, game / "slot_04", &used) == game / "slot_02");
  CHECK_FALSE(used);
  CHECK(save::slot_to_send(game, game / "slot_01.part", &used) == game / "slot_02");
  CHECK_FALSE(used);
}

// design-progress-loss-0152 H9: the host loaded an older save of a play than its newest one.
TEST_CASE("save transfer: a newer save of the same play is found for the host's notice, never another play's") {
  TempDir dir("coop_tests_save_newer");
  const fs::path game = dir.path / "5a3c";
  const auto t = fs::file_time_type::clock::now() - std::chrono::hours(100);
  const auto slot = [&](const char* name, std::chrono::seconds after) {
    WriteFile(game / name / "progress.sav", {1});
    fs::last_write_time(game / name / "progress.sav", t + after);
  };
  using std::chrono::minutes;
  slot("slot_12", minutes(0));    // the manual save loaded
  slot("slot_01", minutes(10));
  slot("slot_02", minutes(25));   // the last autosave of that play
  slot("slot_03", minutes(-5));
  slot("slot_04", minutes(90));   // another play
  slot("slot_05", minutes(95));   // no id: saved in solo play
  const std::map<std::string, std::string> ids{
      {"slot_12", "a"}, {"slot_01", "a"}, {"slot_02", "a"}, {"slot_03", "a"}, {"slot_04", "b"}, {"slot_06", "a"}};

  const auto newer = save::newer_slot_of_play(game / "slot_12", ids);
  REQUIRE(newer.has_value());
  CHECK(newer->slot == game / "slot_02");
  CHECK(newer->after == minutes(25));
  CHECK(save::newer_save_line(*newer) ==
        "A newer save of this game is in slot 2 (saved 25 minutes after this one). The group follows the one you "
        "loaded.");
  CHECK_FALSE(save::newer_slot_of_play(game / "slot_02", ids));   // the newest of its play
  CHECK_FALSE(save::newer_slot_of_play(game / "slot_04", ids));   // the only one of its play
  CHECK_FALSE(save::newer_slot_of_play(game / "slot_05", ids));   // no id: not known
  CHECK_FALSE(save::newer_slot_of_play(game / "slot_06", ids));   // an id, no file
  // Copies of one save with one time: none is newer.
  slot("slot_01", minutes(0));
  slot("slot_02", minutes(0));
  CHECK_FALSE(save::newer_slot_of_play(game / "slot_12", ids));

  const auto line = [&](std::chrono::seconds after) { return save::newer_save_line({game / "slot_12", after}); };
  CHECK(line(std::chrono::seconds(20)).find("slot 12 (saved less than a minute after") != std::string::npos);
  CHECK(line(minutes(1)).find("(saved 1 minute after") != std::string::npos);
  CHECK(line(std::chrono::hours(3)).find("(saved 3 hours after") != std::string::npos);
  CHECK(line(std::chrono::hours(72)).find("(saved 3 days after") != std::string::npos);
}

// design-progress-loss-0152 H10: the host plays a file and its slot is not known.
TEST_CASE("save transfer: no guessed slot goes to a guest while the host's game can still save") {
  using Send = save::Planner::Send;
  const auto loaded = fs::file_time_type::clock::now();
  const auto old = loaded - std::chrono::hours(1);
  const auto saved = loaded + std::chrono::minutes(3);
  SUBCASE("a plain ask waits for the first save and goes once") {
    save::Planner p;
    CHECK_FALSE(p.guess_held(old, loaded, 1'000));   // nobody asked
    CHECK(p.on_ask(2, 1'000));
    CHECK(p.guess_held(old, loaded, 1'000));
    CHECK(p.due(old, 2'000, loaded).empty());
    CHECK(p.due(old, save::Planner::kFreshSaveCapUs, loaded).empty());   // (1 ms before the limit)
    CHECK_FALSE(p.idle());
    CHECK(p.due(saved, 1'000 + save::Planner::kFreshSaveCapUs, loaded) == std::vector<Send>{{2, proto::SaveReason::join}});
    CHECK(p.idle());
  }
  SUBCASE("no save in the limit: the newest on disk goes as a guess, before the guest gives up") {
    // (audit-regressions-0152 finding 1: the guest's re-asks every 15 s never start the wait over)
    static_assert(save::Planner::kFreshSaveCapUs < save::kGuestMaxAsks * save::kGuestReaskUs);
    save::Planner p;
    CHECK(p.on_ask(2, 1'000));
    CHECK(p.on_ask(2, 1'000 + save::kGuestReaskUs));
    CHECK(p.due(old, save::Planner::kFreshSaveCapUs, loaded).empty());
    const std::vector<Send> guess{{2, proto::SaveReason::join, false, false, true}};
    CHECK(p.due(old, 1'000 + save::Planner::kFreshSaveCapUs, loaded) == guess);
    CHECK(p.idle());
    // Another guest later has its own wait.
    CHECK(p.on_ask(3, 100'000'000));
    CHECK(p.due(old, 100'001'000, loaded).empty());
  }
  SUBCASE("an open round holds the guess for as long as it waits, then sends it, never as the game now") {
    const auto asked = loaded + std::chrono::minutes(1);
    const std::vector<Send> guess{{2, proto::SaveReason::join, false, false, true}};
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, asked));
    CHECK(p.due(old, save::Planner::kFreshSaveUs, loaded).empty());
    CHECK(p.round_open());
    CHECK(p.due(old, 1'000 + save::Planner::kFreshSaveUs, loaded) == guess);
    CHECK(p.last_round_ended() == save::Planner::RoundEnd::limit);
    save::Planner soon;   // (the game took the ask: up to the cap, and its save goes as the game now)
    CHECK(soon.on_ask(2, 1'000, asked));
    soon.extend_round();
    CHECK(soon.due(old, save::Planner::kFreshSaveCapUs, loaded).empty());
    CHECK(soon.due(saved, 1'000 + save::Planner::kFreshSaveCapUs, loaded) ==
          std::vector<Send>{{2, proto::SaveReason::join, false, true}});
    save::Planner off;   // (the game's autosave is off: waiting gives nothing)
    CHECK(off.on_ask(2, 1'000, asked));
    off.end_round_off();
    CHECK(off.due(old, 2'000, loaded) == guess);
    save::Planner cooled;   // (saved seconds before the load: recent, but not known to be the game played)
    CHECK(cooled.on_ask(2, 1'000, asked));
    cooled.end_round_cooldown(loaded + std::chrono::seconds(5));
    CHECK(cooled.due(loaded - std::chrono::seconds(5), 2'000, loaded) == guess);
  }
  SUBCASE("the slot known (or the title): the save on disk at once, as before") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000));
    CHECK_FALSE(p.guess_held(old, std::nullopt, 1'000));
    CHECK(p.due(old, 2'000) == std::vector<Send>{{2, proto::SaveReason::join}});
  }
  SUBCASE("since when: the slot not known in play, and a slot known by its write waits for that write") {
    using Played = save::PlayedSlot;
    const auto later = loaded + std::chrono::seconds(30);
    const auto since = [&](std::optional<fs::file_time_type> was, const Played& played, bool in_game = true,
                           bool load = false, bool nothing = false) {
      return save::slot_unknown_since(was, played, nothing, in_game, load, later);
    };
    Played played;
    CHECK_FALSE(since(std::nullopt, played, false));   // the title
    CHECK(since(std::nullopt, played) == later);
    CHECK(since(loaded, played) == loaded);
    CHECK(since(loaded, played, true, true) == later);   // another load
    CHECK_FALSE(since(loaded, played, true, false, true));   // a new game, a run
    // The rotated autosave slot is opened: its file still holds an older save, the asks keep waiting.
    played.on_open("save/slot_03", true, 1);
    CHECK(since(loaded, played) == loaded);
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, loaded));
    CHECK(p.due(old, 5'000'000, since(loaded, played)).empty());
    CHECK(p.due(saved, 5'500'000, since(loaded, played)) ==
          std::vector<Send>{{2, proto::SaveReason::join, false, true}});
    CHECK_FALSE(since(std::nullopt, played));   // known by a write from the start: nothing waits
    played.on_load_window(true, 1, "save/slot_03", true);
    played.on_load_window(false, 2, "save/slot_12", false);
    CHECK_FALSE(since(loaded, played));   // a load that was read: known
  }
  SUBCASE("a new game with nothing on disk still says so at once") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000));
    CHECK(p.due(std::nullopt, 2'000, loaded) == std::vector<Send>{{2, proto::SaveReason::join, true}});
  }
}

namespace {
// Patch 0025's export as the module sees it: a count of opens and the last one. Marks (the game thread's load
// window) and polls (once a frame) each read it at their own moment.
struct Opens {
  unsigned n = 0;
  fs::path dir;
  bool write = false;
  void open(const fs::path& d, bool w) {
    ++n;
    dir = d;
    write = w;
  }
  void mark(save::PlayedSlot& p, bool start) const { p.on_load_window(start, n, dir, write); }
  void poll(save::PlayedSlot& p, unsigned& seen) const {
    if (n != seen && !dir.empty()) {
      seen = n;
      p.on_open(dir, write, n);
    }
  }
};
}  // namespace

TEST_CASE("save transfer: the played slot comes only from definite signs (writes, reads in a load window)") {
  using S = save::PlayedSlot::Source;
  const fs::path a = "save/slot_00", b = "save/slot_01", c = "save/slot_02";
  Opens fs_;
  unsigned seen = 0;

  SUBCASE("a runtime with load windows (patch 0024): the title's reads never count, the load's read does") {
    save::PlayedSlot p;
    p.on_title();
    fs_.open(a, false);  // the title's list may read every slot
    fs_.poll(p, seen);
    fs_.open(b, false);
    fs_.open(c, false);
    fs_.poll(p, seen);
    CHECK_FALSE(p.slot());
    fs_.mark(p, true);   // Continue on slot_01
    fs_.open(b, false);
    fs_.poll(p, seen);
    CHECK_FALSE(p.slot());  // (only once the save is in)
    fs_.mark(p, false);
    CHECK(p.slot() == b);
    CHECK(p.source() == S::load_read);
    p.on_load_seen();       // the flag watcher's sight of the same load changes nothing
    CHECK(p.slot() == b);
    fs_.open(c, false);     // a read outside a load (the System menu's list): not the played slot
    fs_.poll(p, seen);
    CHECK(p.slot() == b);
  }
  SUBCASE("review: start, the read and the save in all before one poll: the read is not lost") {
    save::PlayedSlot p;
    p.on_title();
    fs_.open(c, false);
    fs_.poll(p, seen);
    fs_.mark(p, true);
    fs_.open(b, false);
    fs_.mark(p, false);   // (the marks are applied first at the poll, each with its own count)
    fs_.poll(p, seen);
    CHECK(p.slot() == b);
    CHECK(p.source() == S::load_read);
  }
  SUBCASE("review: a read just before the load's start, polled after it, is not taken as the load's") {
    save::PlayedSlot p;
    p.on_title();
    fs_.open(c, false);   // the title list's last read, not polled yet
    fs_.mark(p, true);    // the start, applied before the poll's open
    fs_.poll(p, seen);    // count unchanged since the start: before the window
    fs_.mark(p, false);   // a load with no read in it
    CHECK_FALSE(p.slot());
  }
  SUBCASE("the game's own start (a load start with no save in) does not make the title's reads a load") {
    save::PlayedSlot p;
    fs_.mark(p, true);   // BeforeInitializeCommon's load start
    p.on_title();
    fs_.open(c, false);
    fs_.poll(p, seen);
    p.on_load_seen();
    CHECK_FALSE(p.slot());
  }
  SUBCASE("a save into a slot is the slot played (a new game's first save, a save point, a door's autosave)") {
    save::PlayedSlot p;
    p.on_title();
    CHECK_FALSE(p.new_game(false, true));
    CHECK_FALSE(p.new_game(true, true));   // no windows on this runtime yet: never guessed
    fs_.mark(p, true);                     // (a runtime with windows)
    fs_.mark(p, false);                    // a load with no read in it (a temporary one): slot not known
    CHECK_FALSE(p.slot());
    p.on_title();
    CHECK(p.new_game(true, true));         // New Game: in the game with no load since the title
    CHECK_FALSE(p.new_game(true, false));  // (the title never seen this run: a load may have come before)
    fs_.open(c, true);
    fs_.poll(p, seen);
    CHECK(p.slot() == c);
    CHECK(p.source() == S::write);
    CHECK_FALSE(p.new_game(true, true));
  }
  SUBCASE("System > Load, Try Again: a new load's read replaces the slot, a temporary load keeps it") {
    save::PlayedSlot p;
    fs_.mark(p, true);
    fs_.open(a, false);
    fs_.mark(p, false);
    CHECK(p.slot() == a);
    fs_.mark(p, true);   // System > Load of slot_02
    fs_.open(c, false);
    fs_.mark(p, false);
    CHECK(p.slot() == c);
    fs_.mark(p, true);   // Game Over's Try Again from temporary storage: no slot read
    fs_.mark(p, false);
    CHECK(p.slot() == c);
  }
  SUBCASE("no load windows (no patch 0024): the last read when the load is seen") {
    save::PlayedSlot p;
    fs_.open(a, false);
    fs_.poll(p, seen);
    fs_.open(b, false);
    fs_.poll(p, seen);
    CHECK_FALSE(p.slot());
    p.on_load_seen();
    CHECK(p.slot() == b);
    CHECK(p.source() == S::last_read);
  }
  SUBCASE("the title's menu forgets the slot (a new pick follows)") {
    save::PlayedSlot p;
    fs_.open(a, true);
    fs_.poll(p, seen);
    CHECK(p.slot() == a);
    p.on_title();
    CHECK_FALSE(p.slot());
    p.on_load_seen();  // no read since the title: still not known (never the read from before it)
    CHECK_FALSE(p.slot());
  }
}

TEST_CASE("save transfer: a host load of a known slot goes to every guest at once, not after the next save") {
  using Send = save::Planner::Send;
  const auto t0 = fs::file_time_type::clock::now();
  save::Planner p;
  p.on_host_load(t0 + std::chrono::seconds(30), true);
  CHECK_FALSE(p.waiting());
  CHECK(p.due(t0) == std::vector<Send>{{0, proto::SaveReason::host_load}});  // the slot on disk is the one loaded
  CHECK(p.idle());
  // Not known: waits for the next save, as before.
  p.on_host_load(t0 + std::chrono::seconds(30), false);
  CHECK(p.waiting());
  CHECK(p.due(t0).empty());
}

TEST_CASE("save transfer: a guest back on the title after playing asks for the host's save again, only then") {
  const save::TitleResync go{.title_came = true, .connected_guest = true, .played_in_session = true, .on = true,
                             .can_switch = true, .plays_hosts_save = true, .ask_waiting = false};
  CHECK(save::title_resync_due(go));
  auto t = go;
  t.title_came = false;  // not a return to the title
  CHECK_FALSE(save::title_resync_due(t));
  t = go;
  t.connected_guest = false;  // the host, a game alone, or a session that just ended
  CHECK_FALSE(save::title_resync_due(t));
  t = go;
  t.played_in_session = false;  // nothing played since joining (asked on joining)
  CHECK_FALSE(save::title_resync_due(t));
  t = go;
  t.on = false;  // LICHII_COOP_TITLE_RESYNC=0
  CHECK_FALSE(save::title_resync_due(t));
  t = go;
  t.can_switch = false;  // the emulator's fixed folder: no line at every title
  CHECK_FALSE(save::title_resync_due(t));
  t = go;
  t.plays_hosts_save = false;  // LICHII_COOP_TEST_OWN_SAVE=1, or a failed folder switch: keeps its own saves
  CHECK_FALSE(save::title_resync_due(t));
  t = go;
  t.ask_waiting = true;  // joined with a file loaded (its ask waits for the title), or a save on its way
  CHECK_FALSE(save::title_resync_due(t));
}

TEST_CASE("save transfer: Resync from host goes only for a guest that can switch, and not twice at once") {
  using save::ResyncCheck;
  CHECK(save::resync_check(true, true, false) == ResyncCheck::go);
  CHECK(save::resync_check(false, true, false) == ResyncCheck::not_guest);  // the host, solo, not connected
  CHECK(save::resync_check(true, false, false) == ResyncCheck::no_switch);  // the emulator's fixed folder
  CHECK(save::resync_check(true, true, true) == ResyncCheck::coming);       // a transfer on its way
  // row 620: a fixed folder is the reason even when the game is not a live guest (it never decides a session)
  CHECK(save::resync_check(false, false, false) == ResyncCheck::no_switch);
  // After a go, the guest's session starts again as on joining: it asks at once and the save waits for the title.
  save::GuestSession g;
  CHECK_FALSE(g.asked);
  CHECK(save::pending_step(true, false, true) == save::PendingStep::keep);  // playing: never switched under the game
  CHECK(save::pending_step(true, true, false) == save::PendingStep::go);     // the title's menu: switched
}

TEST_CASE("save transfer: the first multiplayer saves are a whole copy, never a half folder") {
  TempDir t("coop_copy_dir_whole_test");
  const fs::path solo = t.path / "account";
  const fs::path mp = t.path / "account-mp";
  fs::create_directories(solo / "slot_00");
  { std::ofstream(solo / "slot_00" / "progress.sav", std::ios::binary) << "save"; }
  { std::ofstream(solo / "option.sav", std::ios::binary) << "opt"; }
  // A half copy an earlier try left behind is thrown away, not used.
  fs::create_directories(t.path / "account-mp.part" / "junk");
  std::string why;
  REQUIRE(save::copy_dir_whole(solo, mp, &why));
  CHECK(fs::exists(mp / "slot_00" / "progress.sav"));
  CHECK(fs::exists(mp / "option.sav"));
  CHECK_FALSE(fs::exists(mp / "junk"));
  CHECK_FALSE(fs::exists(t.path / "account-mp.part"));
  CHECK(fs::exists(solo / "slot_00" / "progress.sav"));  // the solo saves are only read
  // Once there it is never made again (nothing touched).
  { std::ofstream(mp / "option.sav", std::ios::binary) << "played"; }
  CHECK_FALSE(save::copy_dir_whole(solo, mp, &why));
  std::ifstream kept(mp / "option.sav", std::ios::binary);
  CHECK(std::string(std::istreambuf_iterator<char>(kept), {}) == "played");
}

TEST_CASE("save transfer: no solo saves yet starts empty multiplayer saves (row 433)") {
  TempDir t("coop_copy_dir_whole_missing_test");
  std::string why;
  std::error_code code;
  REQUIRE(save::copy_dir_whole(t.path / "none", t.path / "none-mp", &why, &code));
  CHECK(fs::is_directory(t.path / "none-mp"));
  CHECK(fs::is_empty(t.path / "none-mp"));
  CHECK_FALSE(fs::exists(t.path / "none-mp.part"));
  CHECK_FALSE(fs::exists(t.path / "none"));  // nothing made in the solo place
  // A wrong path (its save root missing too) is a failure naming it, never an empty set that would stick.
  why.clear();
  CHECK_FALSE(save::copy_dir_whole(t.path / "noroot" / "none", t.path / "noroot" / "none-mp", &why, &code));
  CHECK(why.find("noroot") != std::string::npos);
  CHECK(code == std::errc::no_such_file_or_directory);
  CHECK_FALSE(fs::exists(t.path / "noroot"));
}

TEST_CASE("save transfer: a file where the solo folder should be is not copied, and says so (row 433)") {
  TempDir t("coop_copy_dir_whole_file_test");
  { std::ofstream(t.path / "account", std::ios::binary) << "not a folder"; }
  std::string why;
  std::error_code code;
  CHECK_FALSE(save::copy_dir_whole(t.path / "account", t.path / "account-mp", &why, &code));
  CHECK(why.find("account") != std::string::npos);  // the path named
  CHECK(code == std::errc::not_a_directory);
  CHECK_FALSE(fs::exists(t.path / "account-mp"));
  CHECK_FALSE(fs::exists(t.path / "account-mp.part"));
}

TEST_CASE("save transfer: a copy into an earlier try's .part file, nested folders and an empty folder (row 433)") {
  TempDir t("coop_copy_dir_whole_part_test");
  const fs::path solo = t.path / "account";
  fs::create_directories(solo / "slot_01" / "deep");
  fs::create_directories(solo / "empty");
  { std::ofstream(solo / "slot_01" / "deep" / "a.bin", std::ios::binary) << std::string("\0\1\2x", 4); }
  { std::ofstream(solo / "slot_01" / "empty.sav", std::ios::binary); }  // a 0-byte file (review: inserts nothing)
  { std::ofstream(t.path / "account-mp.part", std::ios::binary) << "a file, not a folder"; }  // an earlier try's
  std::string why;
  REQUIRE(save::copy_dir_whole(solo, t.path / "account-mp", &why));
  CHECK(fs::is_directory(t.path / "account-mp" / "empty"));
  CHECK(fs::is_regular_file(t.path / "account-mp" / "slot_01" / "empty.sav"));
  CHECK(fs::file_size(t.path / "account-mp" / "slot_01" / "empty.sav") == 0);
  std::ifstream in(t.path / "account-mp" / "slot_01" / "deep" / "a.bin", std::ios::binary);
  CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == std::string("\0\1\2x", 4));
  CHECK_FALSE(fs::exists(t.path / "account-mp.part"));
}

#ifndef _WIN32
TEST_CASE("save transfer: links are copied as what they point to, a broken one left out (row 433)") {
  TempDir t("coop_copy_dir_whole_link_test");
  const fs::path solo = t.path / "account";
  fs::create_directories(solo);
  { std::ofstream(t.path / "elsewhere.sav", std::ios::binary) << "linked"; }
  fs::create_symlink(t.path / "elsewhere.sav", solo / "option.sav");
  fs::create_symlink(t.path / "gone", solo / "broken");
  fs::create_directory_symlink(solo, solo / "loop");  // a folder link (to itself): left out, never followed
  std::string why;
  REQUIRE(save::copy_dir_whole(solo, t.path / "account-mp", &why));
  CHECK(fs::is_regular_file(fs::symlink_status(t.path / "account-mp" / "option.sav")));
  std::ifstream in(t.path / "account-mp" / "option.sav", std::ios::binary);
  CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "linked");
  CHECK_FALSE(fs::exists(fs::symlink_status(t.path / "account-mp" / "broken")));
  CHECK_FALSE(fs::exists(fs::symlink_status(t.path / "account-mp" / "loop")));
}

TEST_CASE("save transfer: a source file that cannot be read fails with its path, leaving no half folder (row 433)") {
  if (::geteuid() == 0) return;  // (root reads everything)
  TempDir t("coop_copy_dir_whole_unreadable_test");
  const fs::path solo = t.path / "account";
  fs::create_directories(solo);
  { std::ofstream(solo / "progress.sav", std::ios::binary) << "x"; }
  fs::permissions(solo / "progress.sav", fs::perms::none);
  std::string why;
  std::error_code code;
  CHECK_FALSE(save::copy_dir_whole(solo, t.path / "account-mp", &why, &code));
  CHECK(why.find("progress.sav") != std::string::npos);
  CHECK(static_cast<bool>(code));  // (the system's error, EACCES here)
  CHECK_FALSE(fs::exists(t.path / "account-mp"));
  CHECK_FALSE(fs::exists(t.path / "account-mp.part"));
  fs::permissions(solo / "progress.sav", fs::perms::owner_all);
}
#endif

TEST_CASE("save transfer: Longshot's save paths are this system's paths (row 433)") {
#ifdef _WIN32
  CHECK(save::longshot_path("C:\\kit\\user\\save\\0001") == fs::path("C:\\kit\\user\\save\\0001"));
#else
  // Longshot's nn_fs.c makes "<user dir>\save\<uid>" on Linux too: one name for std::filesystem until turned.
  const fs::path p = save::longshot_path("/home/p/.local/share/longshot\\save\\0000000000000001");
  CHECK(p == fs::path("/home/p/.local/share/longshot/save/0000000000000001"));
  CHECK(p.filename() == "0000000000000001");
  CHECK(save::coop_dir_of(p) == fs::path("/home/p/.local/share/longshot/save/0000000000000001-coop"));
  CHECK(save::longshot_path("/run/media/p/Quickie/OoTR Rando/kit/data/game/user\\save\\1") ==
        fs::path("/run/media/p/Quickie/OoTR Rando/kit/data/game/user/save/1"));
#endif
}

TEST_CASE("save transfer: an ask while the host plays a file waits for the save its game is asked for (case 1)") {
  using Send = save::Planner::Send;
  constexpr std::uint64_t kLimit = save::Planner::kFreshSaveUs;
  static_assert(kLimit < save::kGuestReaskUs);   // the guest does not ask again while the host waits
  const auto t0 = fs::file_time_type::clock::now();
  const auto ask = t0 + std::chrono::seconds(60);   // the host's last door was a minute before the ask
  const auto saved = ask + std::chrono::seconds(1);

  SUBCASE("asked and saved in time: the guest gets the save written after the ask") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    CHECK(p.round_open());
    CHECK(p.take_save_request());
    CHECK_FALSE(p.take_save_request());   // once a round
    CHECK(p.due(t0, 2'000).empty());       // only the older save on disk: it waits
    CHECK(p.due(saved, 3'000) == std::vector<Send>{{2, proto::SaveReason::join, false, true}});
    CHECK_FALSE(p.round_open());
    CHECK(p.idle());
  }
  SUBCASE("asked and the game refused (a cutscene, a boss room, its cooldown): the last save after the limit") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    CHECK(p.take_save_request());
    CHECK(p.due(t0, 1'000 + kLimit - 1).empty());
    CHECK(p.due(t0, 1'000 + kLimit) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.idle());
    CHECK_FALSE(p.take_save_request());
  }
  SUBCASE("asked on the title or in a new game never saved: at once, as before (no round, no request)") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000));   // (the hook gives no fresh_after there)
    CHECK_FALSE(p.round_open());
    CHECK_FALSE(p.take_save_request());
    CHECK(p.due(t0, 1'000) == std::vector<Send>{{2, proto::SaveReason::join}});
    // a new game never saved: the hook passes no newest write, so "no save yet" (player report 120), round or not
    CHECK(p.on_ask(3, 2'000, ask));
    CHECK(p.due(std::nullopt, 2'000) == std::vector<Send>{{3, proto::SaveReason::join, true}});
    CHECK_FALSE(p.round_open());
  }
  SUBCASE("two guests asking close together: one request, two sends of the same save") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    CHECK(p.take_save_request());
    CHECK(p.on_ask(3, 500'000, ask + std::chrono::milliseconds(500)));   // joins the open round
    CHECK_FALSE(p.take_save_request());
    CHECK(p.due(saved, 600'000) == std::vector<Send>{{2, proto::SaveReason::join, false, true},
                                                     {3, proto::SaveReason::join, false, true}});
    // a later ask opens a new round of its own
    CHECK(p.on_ask(4, 20'000'000, saved + std::chrono::seconds(20)));
    CHECK(p.take_save_request());
  }
  SUBCASE("the host alone: no ask, no round, no request") {
    save::Planner p;
    CHECK(p.idle());
    CHECK_FALSE(p.take_save_request());
    CHECK(p.due(saved, 1'000).empty());
  }
  SUBCASE("the asker left during the round: the round ends with it") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    p.forget(2);
    CHECK_FALSE(p.round_open());
    CHECK(p.due(saved, 2'000).empty());
  }
  SUBCASE("a fresh send that could not go out stays fresh at its retry") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    const auto sends = p.due(saved, 2'000);
    REQUIRE(sends.size() == 1);
    p.retry(sends.front());
    CHECK(p.due(saved, 3'000) == std::vector<Send>{{2, proto::SaveReason::join, false, true}});
  }
  SUBCASE("row 583: refused for the cooldown after its own save, past the window: that save at once, as fresh") {
    save::Planner p;
    const auto door = ask - std::chrono::seconds(2);   // the game saved at a door 2 s before the ask
    CHECK(p.on_ask(2, 1'000, ask));
    CHECK(p.take_save_request());
    CHECK(p.due(door, 2'000).empty());                 // (no word from the hook yet: it waits)
    p.end_round_cooldown(ask + std::chrono::milliseconds(250));
    CHECK(p.due(door, 260'000) == std::vector<Send>{{2, proto::SaveReason::join, false, true}});
    CHECK(p.last_round_ended() == save::Planner::RoundEnd::cooled);
    CHECK_FALSE(p.round_open());
    CHECK(p.idle());
  }
  SUBCASE("row 583: the cooldown outlasts the window but the save on disk is old: at once, not fresh") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    p.end_round_cooldown(ask);
    CHECK(p.due(t0, 2'000) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.last_round_ended() == save::Planner::RoundEnd::cooled);
  }
  SUBCASE("row 583: a cooldown word with no round open does nothing, a round after it waits again") {
    save::Planner p;
    p.end_round_cooldown(ask);
    CHECK_FALSE(p.round_open());
    CHECK(p.on_ask(2, 1'000, ask));
    CHECK(p.due(t0, 2'000).empty());
    CHECK(p.due(t0, 1'000 + kLimit) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.last_round_ended() == save::Planner::RoundEnd::limit);   // (the plain limit: the host's warning stays)
  }
  SUBCASE("the host loads a save during the round: the save after the load goes to everyone") {
    save::Planner p;
    CHECK(p.on_ask(2, 1'000, ask));
    p.on_host_load(ask);
    CHECK(p.due(saved, 2'000) == std::vector<Send>{{0, proto::SaveReason::host_load}});
    CHECK_FALSE(p.round_open());
    CHECK(p.idle());
  }
}

TEST_CASE("save transfer: the round waits on the host game's own save while it will save soon (rows 600, 620)") {
  using Send = save::Planner::Send;
  using End = save::Planner::RoundEnd;
  constexpr std::uint64_t kLimit = save::Planner::kFreshSaveUs;
  constexpr std::uint64_t kCap = save::Planner::kFreshSaveCapUs;
  static_assert(kCap == 25'000'000);
  static_assert(kCap < 2 * save::kGuestReaskUs);   // the guest's 2nd re-ask (30 s) comes after the cap's send
  static_assert(kCap < save::kGuestMaxAsks * save::kGuestReaskUs);   // under the guest's give-up
  const auto t0 = fs::file_time_type::clock::now();
  const auto ask = t0 + std::chrono::seconds(60);
  const auto saved = ask + std::chrono::seconds(20);
  constexpr std::uint64_t kAsk = 1'000;

  SUBCASE("extended (the gate took the ask): the save written at 20 s goes, fresh") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    CHECK(p.take_save_request());
    p.extend_round();
    CHECK(p.due(t0, kAsk + kLimit).empty());          // past the first 6 s: still waits
    CHECK(p.due(t0, kAsk + 19'000'000).empty());
    CHECK(p.due(saved, kAsk + 20'000'000) == std::vector<Send>{{2, proto::SaveReason::join, false, true}});
    CHECK(p.last_round_ended() == End::saved);
    CHECK(p.last_round_waited_us() == 20'000'000);
    CHECK(p.idle());
  }
  SUBCASE("extended and no save: the disk save at the cap, not before") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    p.extend_round();
    CHECK(p.due(t0, kAsk + kCap - 1).empty());
    CHECK(p.due(t0, kAsk + kCap) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.last_round_ended() == End::cap);
  }
  SUBCASE("not extended (off bits, a plain refusal): 6 s as before") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    CHECK(p.due(t0, kAsk + kLimit - 1).empty());
    CHECK(p.due(t0, kAsk + kLimit) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.last_round_ended() == End::limit);
  }
  SUBCASE("the game's autosave-off Bool: at once, the disk save (not fresh), even if extended before") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    p.extend_round();
    p.end_round_off();
    CHECK(p.due(t0, kAsk + 250'000) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.last_round_ended() == End::off);
    CHECK_FALSE(p.round_open());
  }
  SUBCASE("notes with no round open do nothing, the next round is a plain 6 s one") {
    save::Planner p;
    p.extend_round();
    p.end_round_off();
    CHECK(p.on_ask(2, kAsk, ask));
    CHECK(p.due(t0, kAsk + 1'000).empty());
    CHECK(p.due(t0, kAsk + kLimit) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
    CHECK(p.last_round_ended() == End::limit);
  }
  SUBCASE("the asker left: forget clears the extended round") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    p.extend_round();
    p.forget(2);
    CHECK_FALSE(p.round_open());
    CHECK(p.due(saved, kAsk + 20'000'000).empty());
    CHECK(p.on_ask(2, kAsk + 21'000'000, saved));   // a new round: not extended
    CHECK(p.due(t0, kAsk + 21'000'000 + kLimit) == std::vector<Send>{{2, proto::SaveReason::join, false, false}});
  }
  SUBCASE("the guest's re-ask at 15 s joins the open extended round: one send") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    CHECK(p.take_save_request());
    p.extend_round();
    CHECK(p.due(t0, kAsk + 14'000'000).empty());
    CHECK(p.on_ask(2, kAsk + save::kGuestReaskUs, ask + std::chrono::seconds(15)));   // (taken: > kReaskUs)
    CHECK(p.round_open());
    CHECK_FALSE(p.take_save_request());   // (no second request)
    CHECK(p.due(saved, kAsk + 20'000'000) == std::vector<Send>{{2, proto::SaveReason::join, false, true}});
    CHECK(p.idle());
  }
  SUBCASE("a cap send at 25 s: the guest's parts are in, so its 30 s re-ask never comes (no second send)") {
    save::Planner p;
    CHECK(p.on_ask(2, kAsk, ask));
    p.extend_round();
    save::GuestSession g;
    g.asked = true;
    g.asked_us = kAsk;
    g.asks = 1;
    CHECK(p.on_ask(2, kAsk + save::kGuestReaskUs, ask + std::chrono::seconds(15)));   // the guest's 1st re-ask
    g.asked_us = kAsk + save::kGuestReaskUs;
    g.asks = 2;
    REQUIRE(p.due(t0, kAsk + kCap).size() == 1);   // the cap's send
    save::note_part(g, 7, kAsk + kCap + 100'000);  // its first part comes
    CHECK_FALSE(save::reask_due(g, kAsk + 2 * save::kGuestReaskUs));   // 30 s: no re-ask, no new round
    CHECK_FALSE(save::give_up_due(g, kAsk + 2 * save::kGuestReaskUs));
  }
}

TEST_CASE("save transfer: which gate step refused the host game's autosave, in the gate's order (row 620)") {
  using R = save::Planner::Refusal;
  CHECK(save::Planner::refusal(0x4, true, 1.0f) == R::off_bits);
  CHECK(save::Planner::refusal(0x8, false, 0.0f) == R::off_bits);
  CHECK(save::Planner::refusal(0x2, true, 1.0f) == R::off);          // (bit 1 is not the gate's: row 620's 0x2)
  CHECK(save::Planner::refusal(0x2, false, 1.0f) == R::cooldown);
  CHECK(save::Planner::refusal(0x2, false, 0.0f) == R::player);
  CHECK(save::Planner::refusal(0, false, std::numeric_limits<float>::epsilon()) == R::player);   // (above epsilon only)
}

// Review note 3 (review-build-save-ask-wait-0141): the guest's line comes the same way whether the host's round was
// extended for a talk or a cutscene (Planner::extend_round, up to kFreshSaveCapUs) or not (off bits, the 6 s limit with
// a slow first part, a host still loading): the guest's notices hear neither, so the words must be true for both.
TEST_CASE("save transfer: the guest's waiting line is true whether or not the host's round was extended") {
  using N = save::GuestNotices;
  const std::string words(N::kWaiting);
  CHECK(words.find("talk") == std::string::npos);       // (an extended round's cause only)
  CHECK(words.find("cutscene") == std::string::npos);
  CHECK(words.find("host's save") != std::string::npos);
  for (const std::uint64_t first_part_after : {N::kWaitingUs + 1, save::Planner::kFreshSaveCapUs}) {
    N n;   // (the 6 s limit with a slow first part, then a round extended to its cap: one line each, the same)
    n.on_asked(0);
    CHECK(n.on_wait(N::kWaitingUs) == N::kWaiting);
    CHECK(n.on_part(9, 40) == N::kLoading);
    CHECK(n.on_wait(first_part_after).empty());
  }
}

TEST_CASE("save transfer: the guest's waiting line comes once, 7 s after the first ask with nothing in (rows 600, 620)") {
  using N = save::GuestNotices;
  constexpr std::uint64_t kAsk = 1'000;
  SUBCASE("once, 7 s after the first ask, a re-ask does not start it again") {
    N n;
    CHECK(n.on_wait(kAsk + N::kWaitingUs).empty());   // (not asked yet)
    n.on_asked(kAsk);
    CHECK(n.on_wait(kAsk + N::kWaitingUs - 1).empty());
    CHECK(n.on_wait(kAsk + N::kWaitingUs) == N::kWaiting);
    CHECK(n.on_wait(kAsk + N::kWaitingUs + 1).empty());
    n.on_asked(kAsk + 15'000'000);
    CHECK(n.on_wait(kAsk + 30'000'000).empty());
  }
  SUBCASE("a re-ask keeps the first ask's clock") {
    N n;
    n.on_asked(kAsk);
    n.on_asked(kAsk + 5'000'000);
    CHECK(n.on_wait(kAsk + N::kWaitingUs) == N::kWaiting);
  }
  SUBCASE("never after a part came") {
    N n;
    n.on_asked(kAsk);
    CHECK(n.on_part(7, 40) == N::kLoading);
    CHECK(n.on_wait(kAsk + N::kWaitingUs).empty());
  }
  SUBCASE("never after no save, a failed transfer, a kept own save, giving up or Success") {
    for (int i = 0; i < 5; ++i) {
      N n;
      n.on_asked(kAsk);
      if (i == 0) n.on_no_save();
      if (i == 1) n.on_failed();
      if (i == 2) n.on_kept_own();
      if (i == 3) CHECK(n.on_gave_up() == N::kGaveUp);
      if (i == 4) CHECK(n.on_ready(false) == N::kSuccessTitle);
      CHECK(n.on_wait(kAsk + N::kWaitingUs).empty());
    }
  }
  SUBCASE("quiet where another line already says the save is coming (joined playing, the title's ask, Resync)") {
    N n{true};
    n.quiet_wait();
    n.on_asked(kAsk);
    CHECK(n.on_wait(kAsk + N::kWaitingUs).empty());
  }
}

TEST_CASE("save transfer: how long the host game's autosave cooldown still lasts, from two reads (row 583)") {
  using save::Planner;
  // 400 read, then 392.5 250 ms later (30 a second): 392.5 / 30 = 13.08 s more
  const auto left = Planner::cooldown_left_us(400.0f, 1'000'000, 392.5f, 1'250'000);
  REQUIRE(left.has_value());
  CHECK(*left > 13'083'333 - 1'000);
  CHECK(*left < 13'083'333 + 1'000);
  // counting in seconds: 0.25 fell in 250 ms, 3.75 more
  const auto secs = Planner::cooldown_left_us(4.0f, 0, 3.75f, 250'000);
  REQUIRE(secs.has_value());
  CHECK(*secs > 3'749'000);
  CHECK(*secs < 3'751'000);
  CHECK_FALSE(Planner::cooldown_left_us(400.0f, 0, 400.0f, 250'000));   // did not fall (the game paused)
  CHECK_FALSE(Planner::cooldown_left_us(400.0f, 0, 410.0f, 250'000));   // set again (a new save): read again
  CHECK_FALSE(Planner::cooldown_left_us(400.0f, 250'000, 390.0f, 250'000));   // the same moment
  CHECK_FALSE(Planner::cooldown_left_us(1.0f, 0, 0.0f, 250'000));         // over
}

TEST_CASE("save transfer: a rejoin with the game on an earlier host's save goes back to its own folder on the title") {
  // (AskAtTitle while the co-op folder holds the OLDER host's save: never offered by the title)
  CHECK(save::old_coop_first(true, true, false, true));
  CHECK_FALSE(save::old_coop_first(true, false, true, true));   // a file played: nothing under it
  CHECK_FALSE(save::old_coop_first(true, true, false, false));  // on its own folder already (a first join)
  CHECK_FALSE(save::old_coop_first(false, true, false, true));  // nothing asked (solo, the host)
  CHECK_FALSE(save::old_coop_first(true, false, false, true));  // a pick loading (suspended): after it
}

TEST_CASE("save transfer: a guest's title waits for the host's save however it was asked (A303)") {
  save::AwaitedSave a;
  a.pending = a.live = true;
  CHECK(save::host_save_awaited(a));   // back on the title, asked again, nothing in yet
  const auto with = [&](bool save::AwaitedSave::* field, bool v) {
    save::AwaitedSave b = a;
    b.*field = v;
    return save::host_save_awaited(b);
  };
  CHECK_FALSE(with(&save::AwaitedSave::pending, false));    // solo, the host, or already switched
  CHECK_FALSE(with(&save::AwaitedSave::live, false));       // the session is over
  CHECK_FALSE(with(&save::AwaitedSave::suspended, true));   // the player's own pick loads
  CHECK_FALSE(with(&save::AwaitedSave::in_game, true));
  CHECK_FALSE(with(&save::AwaitedSave::save_in, true));
  CHECK_FALSE(with(&save::AwaitedSave::no_save, true));
}

TEST_CASE("save transfer: a new host's save for the co-op folder already mounted leaves it first (Longshot 3.1)") {
  // rejoin-host-273-2: Longshot 3.1 stages the mounted folder in a work copy; a remount of the same folder copies
  // nothing again. So with the new save in, a guest on the co-op folder still goes to its own folder first, and the
  // switch back to the co-op folder copies the save just written (the host loaded a save, Resync during play).
  CHECK(save::old_coop_first(true, true, false, true));
  // ... and still never under a file played, nor during a pick's load: on the title's menu after it
  CHECK_FALSE(save::old_coop_first(true, false, true, true));
  CHECK_FALSE(save::old_coop_first(true, false, false, true));
}

TEST_CASE("save transfer: a failed write or switch ends the ask, so Resync is not 'already on its way' for good") {
  constexpr std::uint64_t s = 1'000'000;
  save::GuestSession g;
  g.asked = true;
  CHECK(save::save_coming(g, 5 * s, 10 * s));   // asked, nothing yet: coming
  g.unwritten = Slot(5);
  CHECK(save::save_coming(g, 5 * s, 10 * s));   // waiting for the title
  save::note_write_failed(g);                   // the write or the switch failed
  CHECK_FALSE(g.unwritten.has_value());
  CHECK_FALSE(g.ready);
  CHECK_FALSE(save::save_coming(g, 6 * s, 10 * s));
  CHECK(save::resync_check(true, true, save::save_coming(g, 6 * s, 10 * s)) == save::ResyncCheck::go);
  // a fresh session (Resync's go) asks again
  g = save::GuestSession{};
  CHECK_FALSE(g.asked);
}

TEST_CASE("save transfer: every state that ends the ask also ends 'coming'") {
  constexpr std::uint64_t s = 1'000'000;
  save::GuestSession g;
  g.asked = true;
  g.no_save = true;   // the host has no save: nothing coming
  CHECK_FALSE(save::save_coming(g, 5 * s, 10 * s));
  g = save::GuestSession{};
  g.asked = true;
  g.gave_up = true;   // gave up after the asks
  CHECK_FALSE(save::save_coming(g, 5 * s, 10 * s));
  g = save::GuestSession{};
  g.asked = true;
  save::note_write_failed(g);   // unreadable slot / failed write / failed switch
  CHECK_FALSE(save::save_coming(g, 5 * s, 10 * s));
  save::note_part(g, 7, 6 * s);   // a new transfer clears gave_up again
  CHECK_FALSE(g.gave_up);
}

TEST_CASE("save transfer: the slot last played is kept through the title (the host asked there sends it)") {
  save::PlayedSlot p;
  const fs::path a = "save/slot_00";
  p.on_open(a, true, 1);   // the game saved into slot_00
  p.on_title();
  CHECK_FALSE(p.slot());
  CHECK(p.last() == a);
}

TEST_CASE("save transfer: a guest that leaves is back on its own saves at once, never under a game played") {
  // remount-leave (owner 2026-11-25): every way a guest's session ends. A guest frame as CoopSave runs it: a session
  // that is over ends the choice on the title (decide_again) or keeps it with a file loaded (g_ended); then HomeFrame
  // remounts the own folder (RemountLocked: the title re-reads its list) when home_due says so. With no session at all
  // (the menu's Leave: CoopSave::SoloFrame) every frame is `over`.
  struct Guest {
    bool decided = true, use = true, ended = false, on_coop = true;
    int remounts = 0;
    void frame(bool over, bool title_menu, bool in_game) {
      if (over) {
        if (save::decide_again(decided, true, in_game)) {
          decided = use = ended = false;
        } else if (decided) {
          ended = true;
        }
      }
      if (save::home_due(on_coop, title_menu, in_game, decided && use)) {
        on_coop = false;
        ++remounts;
      }
    }
  };
  // Leave from the menu on the title (and a leave with the title's load list open, which the title re-reads quietly).
  Guest g;
  g.frame(true, true, false);
  CHECK_FALSE(g.on_coop);
  CHECK(g.remounts == 1);
  g.frame(true, true, false);
  CHECK(g.remounts == 1);   // once
  // Leave while a file is picked or loading (the title's menu not up): home when the menu is back, not before.
  g = Guest{};
  g.frame(true, false, false);
  CHECK(g.on_coop);
  g.frame(true, true, false);
  CHECK_FALSE(g.on_coop);
  // Leave IN GAME: the choice is kept and the folder untouched for every frame of play (the autosave, the save prompt,
  // Game Over's save go to the co-op folder it plays from, never its own slots); home on the next title (Save and
  // quit, a soft reset, Game Over's Quit). Before, with no session the frame never ran again: the co-op folder stayed
  // until the next session.
  g = Guest{};
  for (int i = 0; i < 3; ++i) g.frame(true, false, true);
  CHECK(g.on_coop);
  CHECK(g.ended);
  CHECK(g.decided);
  g.frame(true, true, false);
  CHECK_FALSE(g.on_coop);
  CHECK_FALSE(g.decided);
  // Kicked or banned (the client's refused state), a join refused after the co-op folder was mounted (a later
  // REFUSED), the client stopped: `over` in SwitchFrame, the same steps.
  CHECK(save::decide_again(true, true, false));
  // A drop or a timeout: the client retries (a reconnect is no end, the server may be restarting): kept, as is a
  // live guest.
  g = Guest{};
  g.frame(false, true, false);
  CHECK(g.on_coop);
  // The host quits and this guest hosts now: alone it goes home, with others staying it keeps the group's save
  // (row 273, rejoin-host-273-3).
  CHECK(save::role_changed(true, true, false, true));
  CHECK(save::home_due(true, true, false, save::keeps_group_save(true, false)));     // (decided as host: held = group)
  CHECK_FALSE(save::home_due(true, true, false, save::keeps_group_save(true, true)));
  // Already on its own folder (a guest that left before the host's save came in): nothing to remount.
  g = Guest{};
  g.on_coop = false;
  g.frame(true, true, false);
  CHECK(g.remounts == 0);
}

TEST_CASE("save transfer: a guest's place record (design-join-load-place-0142 phase 3) is written whole and read back") {
  save::PlaceRecord r;
  r.scene = "DeathMountainCrater_Adult";
  r.start = "Crater_GoronCitySide";
  r.x = -50.25f, r.y = 121.5f, r.z = -18.0f;
  r.age = 1;
  r.written_ms = 1'800'000'000'123;
  const std::string text = save::place_record_text(r);
  CHECK(text.rfind("coop-own-place 1\n", 0) == 0);
  const auto back = save::parse_place_record(text);
  REQUIRE(back);
  CHECK(*back == r);
  // CRLF and no age read
  save::PlaceRecord n = r;
  n.age.reset();
  std::string crlf;
  for (const char c : save::place_record_text(n)) {
    if (c == '\n') crlf += '\r';
    crlf += c;
  }
  CHECK(save::parse_place_record(crlf) == std::optional<save::PlaceRecord>(n));
  // refused: another head, a line missing, a damaged number, a name with a space, an unknown age
  CHECK_FALSE(save::parse_place_record("coop-own-place 2\n" + text.substr(text.find('\n') + 1)));
  CHECK_FALSE(save::parse_place_record(text.substr(0, text.rfind("written"))));
  std::string bad = text;
  bad.replace(bad.find("-50.25"), 6, "-5x.25");
  CHECK_FALSE(save::parse_place_record(bad));
  bad = text;
  bad.replace(bad.find("Crater_GoronCitySide"), 6, "Crater Goron");
  CHECK_FALSE(save::parse_place_record(bad));
  bad = text;
  bad.replace(bad.find("age adult"), 9, "age elder");
  CHECK_FALSE(save::parse_place_record(bad));
  CHECK_FALSE(save::parse_place_record(""));
  // files: per game id beside the own values, refused ids, a name that cannot be written
  const fs::path dir = ModTestDir("coop_tests_place_record") / "own-values";
  std::error_code ec;
  fs::remove_all(dir, ec);
  CHECK(save::place_record_path(dir, "0123456789abcdef") == dir / "0123456789abcdef.place.txt");
  CHECK(save::place_record_path(dir, "") == dir / "host-unknown.place.txt");
  CHECK_FALSE(save::place_record_path(dir, "../evil"));
  CHECK_FALSE(save::load_place_record(dir, "0123456789abcdef"));
  REQUIRE(save::save_place_record(dir, "0123456789abcdef", r));
  CHECK(save::load_place_record(dir, "0123456789abcdef") == std::optional<save::PlaceRecord>(r));
  CHECK_FALSE(save::load_place_record(dir, "fedcba9876543210"));  // another host's game: its own record
  CHECK_FALSE(save::save_place_record(dir, "nothex", r));
  save::PlaceRecord empty = r;
  empty.start.clear();
  CHECK_FALSE(save::save_place_record(dir, "0123456789abcdef", empty));
  CHECK(save::load_place_record(dir, "0123456789abcdef") == std::optional<save::PlaceRecord>(r));  // kept as it was
  fs::remove_all(dir, ec);
}

// design-rehost-newer-save-0153 phase 1
namespace {
constexpr const char* kGroupGame = "0123456789abcdef";

struct GroupFolders {
  TempDir base{"coop_tests_group_saves"};
  fs::path own = base.path / "0123", coop = base.path / "0123-coop", store = base.path / "gold-race" / "group-saves";
  // The host's save written into the co-op folder and tagged, as the hook does.
  void Written(std::uint32_t seed, const std::string& game = kGroupGame) {
    save::drop_group_tag(coop);
    REQUIRE(save::write_coop_save(coop, Slot(seed), own, save::OwnSource{}) == save::WriteResult::written);
    save::GroupTag tag;
    tag.game = game;
    tag.base = save::crc32(save::pack(Slot(seed)));
    REQUIRE(save::write_group_tag(coop, tag));
  }
  // Our game saves into a slot, `after` the host's file was written here.
  void Saved(const char* name, std::uint32_t seed, std::chrono::minutes after) {
    // (a few seconds' room: the tag has the time of the slot written last)
    if (!at) at = fs::last_write_time(coop / "slot_00" / "progress.sav") + std::chrono::seconds(5);
    fs::create_directories(coop / name);
    for (const auto& f : Slot(seed).files) {
      std::ofstream(coop / name / f.name, std::ios::binary | std::ios::trunc)
          .write(reinterpret_cast<const char*>(f.bytes.data()), static_cast<std::streamsize>(f.bytes.size()));
    }
    fs::last_write_time(coop / name / "progress.sav", *at + after);
  }
  std::optional<fs::file_time_type> at;
};
using What = save::KeepResult::What;
}  // namespace

TEST_CASE("group saves: the tag's text, and a damaged one is no tag") {
  save::GroupTag tag;
  tag.game = kGroupGame;
  tag.base = 0x12ab;
  tag.wrote = 0xffffffffu;
  tag.written_ms = 1'766'000'000'123;
  tag.seeds = "randomizer-1:00ff";
  tag.saved_ms = 1'766'000'500'000;
  const std::string text = save::group_tag_text(tag);
  CHECK(save::parse_group_tag(text) == std::optional<save::GroupTag>(tag));
  CHECK_FALSE(tag.led());
  tag.led_ms = 1'766'000'400'000;
  tag.gold_own = true;
  CHECK(tag.led());
  CHECK(save::parse_group_tag(save::group_tag_text(tag)) == std::optional<save::GroupTag>(tag));
  tag.gold_mixed = true;
  CHECK(save::parse_group_tag(save::group_tag_text(tag)) == std::optional<save::GroupTag>(tag));
  tag.led_ms = tag.saved_ms;
  CHECK_FALSE(tag.led());   // (nothing saved since)
  for (std::size_t cut = 0; cut < text.size(); ++cut) CHECK_FALSE(save::parse_group_tag(text.substr(0, cut)));
  CHECK_FALSE(save::parse_group_tag(text + "more"));
  std::string bad = text;
  bad.replace(bad.find(kGroupGame), 16, "../../../../evil");
  CHECK_FALSE(save::parse_group_tag(bad));
}

TEST_CASE("group saves: a copy our game saved into is kept whole with its tag, an untouched one is not") {
  GroupFolders f;
  CHECK(save::keep_group_save(f.coop, f.store).what == What::nothing);   // no folder at all
  f.Written(1);
  CHECK(save::keep_group_save(f.coop, f.store).what == What::nothing);
  CHECK_FALSE(fs::exists(f.store));
  f.Saved("slot_03", 1, std::chrono::minutes(5));   // newer files, the same save (a folder copied or restored)
  CHECK(save::keep_group_save(f.coop, f.store).what == What::nothing);
  f.Saved("slot_02", 7, std::chrono::minutes(12));
  f.Saved("slot_04", 8, std::chrono::minutes(9));
  const auto kept = save::keep_group_save(f.coop, f.store);
  REQUIRE(kept.what == What::kept);
  CHECK_FALSE(kept.led);
  CHECK(save::kept_save_line(kept) ==
        "Your save of this game, saved 12 minutes after the host's, is kept on this PC.");
  const auto in = save::kept_saves(f.store, kGroupGame);
  REQUIRE(in.size() == 1);
  CHECK(save::read_slot(in[0].dir) == std::optional<save::SaveSlot>(Slot(7)));   // the newest slot
  CHECK(in[0].tag.base == save::crc32(save::pack(Slot(1))));
  CHECK(fs::exists(f.coop / "slot_02"));   // (only read)
  CHECK(save::keep_group_save(f.coop, f.store).what == What::already);
  CHECK(save::kept_saves(f.store, kGroupGame).size() == 1);
  // A folder that is not a co-op one, or no store: nothing.
  CHECK(save::keep_group_save(f.own, f.store).what == What::nothing);
  CHECK(save::keep_group_save(f.coop, {}).what == What::nothing);
  // The tag goes with the slots; slots with no tag are no game's.
  CHECK(save::clear_coop_slots(f.coop) > 0);
  CHECK_FALSE(save::load_group_tag(f.coop));
  f.Saved("slot_00", 1, std::chrono::minutes(0));
  CHECK(save::keep_group_save(f.coop, f.store).what == What::nothing);
}

TEST_CASE("group saves: an ordinary copy never takes a led one's place, three led ones and one other are held (R2)") {
  GroupFolders f;
  const auto now_ms = [] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
  };
  const auto seeds_in = [&](bool led) {
    std::vector<std::uint32_t> out;
    for (const auto& k : save::kept_saves(f.store, kGroupGame)) {
      if (k.tag.led() != led) continue;
      for (std::uint32_t s = 1; s < 100; ++s) {
        if (save::read_slot(k.dir) == std::optional<save::SaveSlot>(Slot(s))) out.push_back(s);
      }
    }
    return out;
  };
  for (const std::uint32_t s : {10u, 11u, 12u, 13u}) {
    f.Written(1);
    CHECK(save::mark_group_led(f.coop, now_ms()));
    CHECK_FALSE(save::mark_group_led(f.coop, now_ms() + 1'000'000));   // (from the first time on)
    f.Saved("slot_00", s, std::chrono::minutes(s));
    const auto kept = save::keep_group_save(f.coop, f.store);
    CHECK(kept.what == What::kept);
    CHECK(kept.led);
  }
  CHECK(seeds_in(true) == std::vector<std::uint32_t>{13, 12, 11});   // the oldest of four went
  for (const std::uint32_t s : {30u, 31u}) {   // later by the clock, older in progress: the host's old save again
    f.Written(1);
    f.Saved("slot_00", s, std::chrono::minutes(s));
    CHECK(save::keep_group_save(f.coop, f.store).what == What::kept);
  }
  CHECK(seeds_in(true) == std::vector<std::uint32_t>{13, 12, 11});
  CHECK(seeds_in(false) == std::vector<std::uint32_t>{31});
  // Led, but nothing saved since: an ordinary copy.
  f.Written(1);
  f.Saved("slot_00", 32, std::chrono::minutes(32));
  CHECK(save::mark_group_led(f.coop, now_ms() + 86'400'000));
  CHECK_FALSE(save::keep_group_save(f.coop, f.store).led);
}

TEST_CASE("group saves: eight games are held, the oldest goes, a damaged copy is left out and left there") {
  GroupFolders f;
  const auto id = [](int i) { return std::string("000000000000000") + static_cast<char>('0' + i); };
  for (int i = 0; i < 9; ++i) {
    f.Written(1, id(i));
    f.Saved("slot_00", static_cast<std::uint32_t>(20 + i), std::chrono::minutes(10 + i));
    REQUIRE(save::keep_group_save(f.coop, f.store).what == What::kept);
  }
  CHECK_FALSE(fs::exists(f.store / id(0)));
  for (int i = 1; i < 9; ++i) CHECK(save::kept_saves(f.store, id(i)).size() == 1);
  const auto damaged = save::kept_saves(f.store, id(8)).front().dir;
  std::ofstream(damaged / std::string(save::kGroupTagFile), std::ios::trunc) << "coop-group-save 1\ngame ";
  CHECK(save::kept_saves(f.store, id(8)).empty());
  CHECK(fs::exists(damaged / "progress.sav"));
  // The same save kept again puts it right; what a cut left half written is never listed.
  fs::create_directories(f.store / id(8) / "01234567.part");
  CHECK(save::keep_group_save(f.coop, f.store).what == What::kept);
  CHECK(save::kept_saves(f.store, id(8)).size() == 1);
  // A store that cannot be made: said, and the co-op folder is as it was.
  std::ofstream(f.base.path / "a-file") << "x";
  const auto failed = save::keep_group_save(f.coop, f.base.path / "a-file" / "group-saves");
  CHECK(failed.what == What::failed);
  CHECK_FALSE(failed.why.empty());
  CHECK(save::load_group_tag(f.coop));
}

// design-rehost-newer-save-0153 phase 2: what the host is offered, and where a save it takes goes.
TEST_CASE("group saves p2: the game's slot folders by quest") {
  using Q = save::QuestSlot;
  CHECK(save::quest_slot("slot_00") == std::optional<Q>(Q{false, 0}));
  CHECK(save::quest_slot("slot_05") == std::optional<Q>(Q{false, 5}));
  CHECK(save::quest_slot("slot_06") == std::optional<Q>(Q{true, 0}));
  CHECK(save::quest_slot("slot_11") == std::optional<Q>(Q{true, 5}));
  CHECK(save::quest_slot("slot_12") == std::optional<Q>(Q{false, 6}));
  CHECK(save::quest_slot("slot_13") == std::optional<Q>(Q{true, 6}));
  CHECK(save::quest_slot("slot_98") == std::optional<Q>(Q{false, 49}));
  CHECK(save::quest_slot("slot_99") == std::optional<Q>(Q{true, 49}));
  for (const char* bad : {"slot_1", "slot_0a", "slot_00.part", "option.sav", ""}) CHECK_FALSE(save::quest_slot(bad));
  for (int n = 0; n < 100; ++n) {   // every folder is one place, both ways
    const std::string name = (n < 10 ? "slot_0" : "slot_") + std::to_string(n);
    const auto q = save::quest_slot(name);
    REQUIRE(q);
    CHECK(save::slot_folder(*q) == name);
  }
  CHECK(save::slot_folder({false, 50}).empty());
  CHECK(save::slot_folder({true, -1}).empty());
}

TEST_CASE("group saves p2: a free slot is of the played save's quest, listed by the game, and not there") {
  GroupFolders f;
  for (int n = 0; n < 12; ++n) {
    if (n != 8) fs::create_directories(f.own / ((n < 10 ? "slot_0" : "slot_") + std::to_string(n)));
  }
  const save::SlotPlaces mod{50, 50}, plain{6, 6};
  CHECK(save::free_slot(f.own, f.own / "slot_02", mod) == std::optional(f.own / "slot_12"));
  CHECK(save::free_slot(f.own, f.own / "slot_07", mod) == std::optional(f.own / "slot_08"));
  CHECK_FALSE(save::free_slot(f.own, f.own / "slot_02", plain));   // (six places, all taken)
  CHECK_FALSE(save::free_slot(f.own, f.own / "slot_02", {}));      // (the list not read)
  CHECK_FALSE(save::free_slot(f.own, f.own / "elsewhere", mod));
  fs::create_directories(f.own / "slot_12");
  fs::create_directories(f.own / "slot_13");
  CHECK(save::free_slot(f.own, f.own / "slot_02", mod) == std::optional(f.own / "slot_14"));
}

TEST_CASE("group saves p2: offered only when newer than the save loaded, of the same game and seed") {
  GroupFolders f;
  f.Written(1);
  f.Saved("slot_02", 7, std::chrono::minutes(12));
  REQUIRE(save::keep_group_save(f.coop, f.store).what == What::kept);
  const auto kept = save::kept_saves(f.store, kGroupGame);
  REQUIRE(kept.size() == 1);
  const std::int64_t at = kept[0].tag.saved_ms;
  const std::string seeds = kept[0].tag.seeds;
  const auto look = [&](std::int64_t base_ms, std::optional<std::uint32_t> crc = std::nullopt) {
    return save::offers_here(f.store, kGroupGame, {f.own / "slot_00", base_ms, crc}, seeds);
  };
  auto o = look(at - 60'000);
  REQUIRE(o.size() == 1);
  CHECK(o[0].id() == kept[0].dir.filename().string());
  CHECK_FALSE(o[0].continues);
  CHECK(o[0].after == std::chrono::seconds(60));
  CHECK_FALSE(save::offer_line_due(o[0]));
  CHECK(save::offer_line_due(look(at - 600'000).at(0)));
  CHECK(look(at - 59'000).empty());
  CHECK(look(at + 600'000).empty());
  // Played on from the very file loaded: whatever the clocks say.
  o = look(at + 600'000, save::crc32(save::pack(Slot(1))));
  REQUIRE(o.size() == 1);
  CHECK(o[0].continues);
  // Another game's, another seed's.
  CHECK(save::offers_here(f.store, "fedcba9876543210", {f.own / "slot_00", 0, {}}, seeds).empty());
  int left_out = 0;
  CHECK(save::offers_here(f.store, kGroupGame, {f.own / "slot_00", 0, {}}, "other:00ff", &left_out).empty());
  CHECK(left_out == 1);
  // The texts fit where they are shown.
  for (const auto& offer : {look(0).at(0), look(at - 600'000).at(0), o[0]}) {
    CHECK(save::offer_help(offer).size() <= 160u);
    CHECK(save::offer_line(offer).find("Take or Keep") != std::string::npos);
  }
  CHECK(save::tag_word("") == "-");
  CHECK(save::tag_word("a b\nc") == "a_b_c");
}

TEST_CASE("group saves p2: a save that cannot be taken changes no slot") {
  GroupFolders f;
  f.Written(1);
  f.Saved("slot_02", 7, std::chrono::minutes(12));
  REQUIRE(save::keep_group_save(f.coop, f.store).what == What::kept);
  const auto copy = save::kept_saves(f.store, kGroupGame).at(0);
  fs::create_directories(f.own / "slot_00");
  int adopted = 0;
  const auto adopt = [&](const std::string&) { return ++adopted > 0; };
  using R = save::ImportResult::What;
  // (these files are no saves this build can read: the player's own values are not known, so nothing is written)
  CHECK(save::import_group_save(f.own, copy, {}, f.own / "slot_00", {50, 50}, adopt).what == R::failed);
  CHECK(save::import_group_save(f.coop, copy, {}, f.coop / "slot_00", {50, 50}, adopt).what == R::failed);
  CHECK(adopted == 0);
  CHECK(std::distance(fs::directory_iterator(f.own), fs::directory_iterator()) == 1);
  CHECK(fs::exists(copy.dir));
}

TEST_CASE("group saves p2: no room for a copy: the slot is moved, or everything stays") {
  GroupFolders f;
  f.Written(1);
  f.Saved("slot_02", 7, std::chrono::minutes(12));
  SUBCASE("moved") {
    struct NoRoom {
      NoRoom() { save::fail_store_copies_for_test(true); }
      ~NoRoom() { save::fail_store_copies_for_test(false); }
    } no_room;
    const auto at = save::slot_saved_ms(f.coop / "slot_02");
    auto kept = save::keep_group_save(f.coop, f.store);
    CHECK(kept.what == What::failed);   // (played from: only a copy will do)
    CHECK(kept.held);
    CHECK(fs::exists(f.coop / "slot_02"));
    kept = save::keep_group_save(f.coop, f.store, true);
    REQUIRE(kept.what == What::kept);
    CHECK(kept.moved);
    const auto in = save::kept_saves(f.store, kGroupGame);
    REQUIRE(in.size() == 1);
    CHECK(save::read_slot(in[0].dir) == std::optional<save::SaveSlot>(Slot(7)));
    CHECK(in[0].tag.base == save::crc32(save::pack(Slot(1))));
    REQUIRE(at);
    CHECK(std::abs(in[0].tag.saved_ms - *at) < 1000);   // (its file's time; the two clocks are read at two moments)
    CHECK_FALSE(fs::exists(f.coop / "slot_02"));
    CHECK_FALSE(save::load_group_tag(f.coop));
  }
#ifdef __linux__
  SUBCASE("a full disk that shows only when the file is closed: the tag is never cut") {
    // (the temp file is /dev/full: every write to it fails, and a short text's only at the close)
    const auto tmp = std::string(save::kGroupTagFile) + "." + std::to_string(getpid()) + ".tmp";
    const auto before = save::load_group_tag(f.coop);
    REQUIRE(before);
    fs::create_symlink("/dev/full", f.coop / tmp);
    CHECK_FALSE(save::mark_group_led(f.coop, 1));
    CHECK(save::load_group_tag(f.coop) == before);
  }
#endif
  SUBCASE("not even moved: held, nothing changed") {
    fs::create_directories(f.store.parent_path());
    { std::ofstream(f.store) << "x"; }   // (a file where the store's folder goes)
    const auto kept = save::keep_group_save(f.coop, f.store, true);
    CHECK(kept.what == What::failed);
    CHECK(kept.held);
    CHECK(save::read_slot(f.coop / "slot_02") == std::optional<save::SaveSlot>(Slot(7)));
    CHECK(save::load_group_tag(f.coop));
    CHECK_FALSE(fs::exists(f.coop / "slot_02" / std::string(save::kGroupTagFile)));
  }
}

// design-rehost-newer-save-0153 phase 3: the offers of guests.
namespace {
using Got = save::OfferBook::Got;
constexpr const char* kGame = "0123456789abcdef";
constexpr std::uint64_t kGameNumber = 0x0123456789abcdefull;
constexpr std::int64_t kNow = 1'000'000'000;
std::vector<std::uint8_t> OfferedBytes(int n) { return save::pack(Slot(n)); }
proto::SaveOffer OfferFrom(std::uint8_t player, std::uint32_t id, int n, std::uint32_t age_s) {
  const auto bytes = OfferedBytes(n);
  proto::SaveOffer o;
  o.player_number = player;
  o.offer_id = id;
  o.game_id = kGameNumber;
  o.age_s = age_s;
  o.total_size = static_cast<std::uint32_t>(bytes.size());
  o.crc32 = save::crc32(bytes);
  o.base_crc32 = 1;
  return o;
}
Got SendAll(save::OfferBook& book, std::uint8_t player, int n, std::uint32_t transfer, std::uint64_t now,
            proto::SaveOfferAnswer& answer, bool damaged = false) {
  Got last = Got::nothing;
  for (auto& p : save::split(OfferedBytes(n), transfer, proto::SaveReason::offered, 1)) {
    p.player_number = player;
    if (damaged) p.data.front() ^= 1;
    last = book.part(p, now, answer);
  }
  return last;
}
}  // namespace

TEST_CASE("group saves p3: the host's book: one row per save, against the save the group follows") {
  CHECK(save::game_number(kGame) == kGameNumber);
  CHECK(save::game_number("") == 0);
  CHECK(save::game_number("0123") == 0);
  save::OfferBook book;
  const fs::path store = "store";
  const save::PlayedBase base{"own/slot_00", kNow - 7200'000, 5};   // (loaded: saved 2 hours ago)
  const auto rows = [&](const save::PlayedBase& b, const char* game = kGame, std::int64_t hosting = kNow) {
    return book.rows(store, game, b, "-", hosting);
  };
  CHECK(book.hear(OfferFrom(2, 1, 7, 3600), kNow));
  CHECK(book.hear(OfferFrom(3, 1, 7, 3600), kNow));   // the same save, of another guest
  CHECK(book.hear(OfferFrom(3, 2, 8, 1800), kNow));
  CHECK_FALSE(book.hear(OfferFrom(2, 4, 7, 3600), kNow));   // (back in: its new number counts)
  auto r = rows(base);
  REQUIRE(r.size() == 2);
  CHECK(r[0].from == std::vector<std::uint8_t>{3});   // the newest first
  CHECK(r[0].after == std::chrono::minutes(90));
  CHECK(r[1].from == std::vector<std::uint8_t>{2, 3});
  CHECK(r[1].save.tag.saved_ms == kNow - 3600'000);
  CHECK_FALSE(r[1].save.tag.led());
  CHECK(save::offer_line(r[1], "Zelda and Saria").starts_with("Zelda and Saria have a newer save"));
  CHECK(save::offer_line(r[0], "Saria").starts_with("Saria has a newer save"));
  CHECK(rows({base.slot, kNow - 1800'000, 5}).empty());                       // not newer than what was loaded
  CHECK(rows({base.slot, kNow, 1}).size() == 2);                              // played on from the very file loaded
  CHECK(rows(base, "fedcba9876543210").empty());                              // another game
  CHECK(rows(base, kGame, kNow - 2700'000).size() == 1);                      // saved while we hosted: no newer progress
  // Saved in a session we hosted before with the same file played, up to a minute after its end: neither.
  const auto after = [&](std::int64_t from, std::int64_t to) {
    const save::HostedSpan span{kNow - from, kNow - to};
    return book.rows(store, kGame, base, "-", kNow, std::span(&span, 1)).size();
  };
  CHECK(after(5400'000, 600'000) == 0);
  CHECK(after(2400'000, 1830'000) == 1);
  CHECK(after(2400'000, 1900'000) == 2);
  CHECK(after(3000'000, 2400'000) == 2);
  book.left(3);
  REQUIRE(rows(base).size() == 1);
  CHECK(rows(base)[0].from == std::vector<std::uint8_t>{2});

  SUBCASE("Keep: the answer") {
    const auto answers = book.keep(rows(base)[0]);
    REQUIRE(answers.size() == 1);
    CHECK(answers[0] == proto::SaveOfferAnswer{2, 4, proto::SaveAnswer::keep});
    // (known on: the player may ask for it again, and take it then)
    REQUIRE(rows(base).size() == 1);
    CHECK(book.take(rows(base)[0], 10) == std::optional(proto::SaveOfferAnswer{2, 4, proto::SaveAnswer::take}));
  }
  SUBCASE("Take: whole, with its CRC") {
    proto::SaveOfferAnswer answer;
    CHECK(SendAll(book, 2, 7, 1, 0, answer) == Got::nothing);   // (not taken)
    CHECK(book.take(rows(base)[0], 10) == std::optional(proto::SaveOfferAnswer{2, 4, proto::SaveAnswer::take}));
    CHECK(SendAll(book, 3, 7, 1, 20, answer) == Got::nothing);   // another player's
    CHECK(SendAll(book, 2, 8, 1, 20, answer) == Got::nothing);   // another save
    CHECK(SendAll(book, 2, 7, 1, 20, answer) == Got::whole);
    CHECK(book.bytes() == OfferedBytes(7));
    CHECK_FALSE(book.getting());
    CHECK(rows(base).empty());
  }
  SUBCASE("damaged: asked for once more, then it is over") {
    proto::SaveOfferAnswer answer;
    REQUIRE(book.take(rows(base)[0], 10));
    CHECK(SendAll(book, 2, 7, 1, 20, answer, true) == Got::again);
    CHECK(answer == proto::SaveOfferAnswer{2, 4, proto::SaveAnswer::take});
    CHECK(SendAll(book, 2, 7, 2, 30, answer, true) == Got::failed);
    CHECK_FALSE(book.getting());
    CHECK(rows(base).empty());
  }
  SUBCASE("nothing comes: once more after 15 s, then it is over") {
    proto::SaveOfferAnswer answer;
    REQUIRE(book.take(rows(base)[0], 0));
    CHECK(book.wait(14'999'999, answer) == Got::nothing);
    CHECK(book.wait(15'000'000, answer) == Got::again);
    CHECK(book.wait(15'000'001, answer) == Got::nothing);
    CHECK(book.wait(30'000'000, answer) == Got::failed);
  }
  SUBCASE("its player leaves while it comes") {
    REQUIRE(book.take(rows(base)[0], 0));
    CHECK(book.left(2) == Got::failed);
    CHECK_FALSE(book.getting());
    CHECK(book.left(2) == Got::nothing);
  }
}

TEST_CASE("group saves p4: a Keep is remembered on disk, the newest 64") {
  GroupFolders f;
  CHECK(save::load_kept_older(f.store).empty());
  CHECK(save::load_kept_older({}).empty());
  CHECK_FALSE(save::save_kept_older({}, std::vector<std::string>{"0000000a"}));
  std::vector<std::string> ids{"0000000a", "12ab34cd"};
  REQUIRE(save::save_kept_older(f.store, ids));
  CHECK(save::load_kept_older(f.store) == ids);
  CHECK(save::kept_saves(f.store, kGroupGame).empty());   // (no copy, no game)
  const fs::path at = f.store / std::string(save::kKeptOlderFile);
  std::ofstream(at, std::ios::binary) << "coop-kept-older 1\r\n0000000a\r\nnot one\n12AB34CD\n12ab34cd";
  CHECK(save::load_kept_older(f.store) == ids);
  std::ofstream(at, std::ios::binary) << "something else\n0000000a\n";
  CHECK(save::load_kept_older(f.store).empty());
  ids.clear();
  for (int i = 0; i < 70; ++i) ids.push_back("000000" + std::to_string(10 + i));
  REQUIRE(save::save_kept_older(f.store, ids));
  CHECK(save::load_kept_older(f.store) == std::vector<std::string>(ids.begin() + 6, ids.end()));
  REQUIRE(save::save_kept_older(f.store, {}));
  CHECK(save::load_kept_older(f.store).empty());
}

TEST_CASE("group saves p4: a copy with Gold Skulltulas Not shared is offered, and says so") {
  GroupFolders f;
  f.Written(1);
  auto tag = *save::load_group_tag(f.coop);
  tag.gold_own = true;
  REQUIRE(save::put_group_tag(f.coop, tag));
  f.Saved("slot_02", 7, std::chrono::minutes(12));
  const auto r = save::keep_group_save(f.coop, f.store);
  REQUIRE(r.what == What::kept);
  CHECK(r.save.tag.gold_own);
  const auto kept = save::kept_saves(f.store, kGroupGame).at(0);
  CHECK(r.save.dir == kept.dir);
  CHECK(save::offers_here(f.store, kGroupGame, {f.own / "slot_00", 0, {}}, kept.tag.seeds).size() == 1);
  REQUIRE(save::saves_to_offer(f.store, kGroupGame, kept.tag.seeds).size() == 1);
  auto offer = save::make_offer(kept, 3, kept.tag.saved_ms);
  REQUIRE(offer);
  CHECK(offer->gold_own);
  offer->player_number = 2;
  save::OfferBook book;
  REQUIRE(book.hear(*offer, kept.tag.saved_ms));
  const auto rows = book.rows(f.store, kGroupGame, {f.own / "slot_00", 0, {}}, "-", kept.tag.saved_ms + 1);
  REQUIRE(rows.size() == 1);
  CHECK(rows[0].save.tag.gold_own);
}

TEST_CASE("group saves p3: a guest offers its newest led copy and its newest other one, and it goes whole into the store") {
  GroupFolders f;
  f.Written(1);
  f.Saved("slot_02", 7, std::chrono::minutes(12));
  REQUIRE(save::keep_group_save(f.coop, f.store).what == What::kept);
  const auto kept = save::kept_saves(f.store, kGroupGame).at(0);
  const std::string seeds = kept.tag.seeds;
  REQUIRE(save::saves_to_offer(f.store, kGroupGame, seeds).size() == 1);
  CHECK(save::saves_to_offer(f.store, kGroupGame, "other:00ff").empty());
  CHECK(save::saves_to_offer(f.store, "fedcba9876543210", seeds).empty());
  const auto offer = save::make_offer(kept, 3, kept.tag.saved_ms + 90'500);
  REQUIRE(offer);
  CHECK(offer->offer_id == 3);
  CHECK(offer->age_s == 90);
  CHECK(offer->base_crc32 == kept.tag.base);
  CHECK(offer->led == kept.tag.led());
  CHECK(save::make_offer(kept, 3, kept.tag.saved_ms - 5000)->age_s == 0);   // (a clock set back)
  const auto bytes = save::packed_kept(kept);
  CHECK(offer->crc32 == save::crc32(bytes));
  CHECK(offer->total_size == bytes.size());

  // On the host's PC.
  save::OfferBook book;
  auto heard = *offer;
  heard.player_number = 2;
  heard.led = true;
  const std::int64_t now = kept.tag.saved_ms + 90'500;
  REQUIRE(book.hear(heard, now));
  const fs::path theirs = f.store.parent_path() / "host-store";
  const auto rows = book.rows(theirs, kGroupGame, {f.own / "slot_00", 0, {}}, seeds, now);
  REQUIRE(rows.size() == 1);
  std::string why;
  CHECK_FALSE(save::store_offered(rows[0], OfferedBytes(8), why));   // not the one offered
  CHECK_FALSE(why.empty());
  CHECK_FALSE(save::store_offered(rows[0], std::vector<std::uint8_t>(20, 1), why));
  CHECK(save::kept_saves(theirs, kGroupGame).empty());
  REQUIRE(save::store_offered(rows[0], bytes, why));
  const auto there = save::kept_saves(theirs, kGroupGame);
  REQUIRE(there.size() == 1);
  CHECK(there[0].tag == rows[0].save.tag);
  CHECK(there[0].tag.led());
  CHECK(save::packed_kept(there[0]) == bytes);
  auto again = rows[0];   // the same save there already: it stays, with its tag
  again.save.tag.led_ms.reset();
  REQUIRE(save::store_offered(again, bytes, why));
  CHECK(save::kept_saves(theirs, kGroupGame).at(0).tag == rows[0].save.tag);
  // Its files changed on disk: nothing is offered or sent.
  fs::remove(kept.dir / "caption.sav");
  CHECK(save::packed_kept(kept).empty());
  CHECK_FALSE(save::make_offer(kept, 4, now).has_value());
}
