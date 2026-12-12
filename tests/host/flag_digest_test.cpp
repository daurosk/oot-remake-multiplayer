// design-flag-heal-0142 phase 1: the flag digest (coop/host/flag_digest.hpp) and its compare.
#include <doctest/doctest.h>

#include <map>
#include <string>
#include <vector>

#include "coop/host/flag_digest.hpp"
#include "coop/host/flag_watcher.hpp"

using namespace coop::host;
namespace proto = coop::protocol;

namespace {

constexpr FlagKey kNayru{0x00b44241u, 0};   // IsGet.Item_NayruLove: an item of the any rule
constexpr FlagKey kGauntlet{0x0012b8c0u, 0};  // PouchData.Armor_Adult_Gauntlet_Silver.StockNum: max rule
constexpr FlagKey kGate{0x5000u, 0};        // shared up-only (share_up_only)
constexpr FlagKey kSwitch{0x6000u, 0};      // shared, no digest class (it may go down)
constexpr FlagKey kDown{0x7000u, 0};        // down-only
const FlagKey kSkull = FlagKey::key64_flag(0x2fa4c1d09b7e6a35ull);  // a one-time pickup

class Store : public FlagStore {
 public:
  std::map<FlagKey, proto::FlagEntry> values;
  std::optional<proto::FlagEntry> read(FlagKey key) override {
    const auto it = values.find(key);
    if (it == values.end()) return std::nullopt;
    return it->second;
  }
  bool write(const proto::FlagEntry& e) override {
    values[e.key] = e;
    return true;
  }
  void set(FlagKey key, std::uint32_t v, proto::FlagKind kind = proto::FlagKind::boolean) { values[key] = {key, kind, v}; }
};

FlagWatcher watcher(FlagRole role = FlagRole::player) {
  FlagWatcher w(SharedFlags({kNayru, kGauntlet, kSwitch}), role);
  w.share_up_only(kGate);
  w.share_down_only(kDown);
  w.share_pickup(kSkull);
  return w;
}

Store game() {
  Store s;
  s.set(kNayru, 1);
  s.set(kGauntlet, 2, proto::FlagKind::int32);
  s.set(kGate, 1);
  s.set(kSwitch, 1);
  s.set(kDown, 0);
  s.set(kSkull, 1);
  return s;
}

// fold_digest reads through a FlagStore&: a fresh game() is kept for the call.
DigestFold fold(const FlagWatcher& w, Store s) { return fold_digest(w, s); }

std::uint64_t bit(const FlagKey& k) { return std::uint64_t{1} << digest_bucket(k); }

}  // namespace

TEST_CASE("flag digest: the classes are the values that only go up for the group") {
  const FlagWatcher w = watcher();
  CHECK(w.digest_class(kNayru) == FlagWatcher::DigestClass::monotone);
  CHECK(w.digest_class(kGauntlet) == FlagWatcher::DigestClass::monotone);
  CHECK(w.digest_class(kGate) == FlagWatcher::DigestClass::monotone);
  CHECK(w.digest_class(kSkull) == FlagWatcher::DigestClass::pickup);
  CHECK(w.digest_class(kSwitch) == FlagWatcher::DigestClass::none);
  CHECK(w.digest_class(kDown) == FlagWatcher::DigestClass::none);
  CHECK(w.digest_class(FlagKey{0x00c2ee37u, 0}) == FlagWatcher::DigestClass::none);  // an item not shared here
  CHECK_FALSE(w.digest_held(kGauntlet));
}

TEST_CASE("flag digest: equal games give equal digests, one flag off changes one bucket") {
  const FlagWatcher host = watcher(FlagRole::host);
  const FlagWatcher guest = watcher();
  Store a = game();
  Store b = game();
  b.set(kSwitch, 0);  // not in the digest: may differ
  const DigestFold fa = fold_digest(host, a);
  const DigestFold fb = fold_digest(guest, b);
  CHECK(fa.digest == fb.digest);
  CHECK(fa.digest.count == 3);  // Nayru, the gauntlet, the gate; the pickup not in the list id
  CHECK(fa.digest.held == 0);

  // A pickup the other game has seen (shared) but not taken: the same digest and list id.
  FlagWatcher seen = watcher();
  seen.share_pickup(FlagKey::key64_flag(0x1234ull));
  b.set(FlagKey::key64_flag(0x1234ull), 0);
  CHECK(fold_digest(seen, b).digest == fa.digest);

  for (const FlagKey k : {kNayru, kGate, kSkull}) {
    Store c = game();
    c.set(k, 0);
    const DigestFold fc = fold_digest(guest, c);
    std::uint64_t differ = 0;
    for (std::size_t i = 0; i < kDigestBuckets; ++i) {
      if (fc.digest.buckets[i] != fa.digest.buckets[i]) differ |= std::uint64_t{1} << i;
    }
    CHECK(differ == bit(k));
  }
  Store d = game();
  d.set(kGauntlet, 3, proto::FlagKind::int32);  // an upgrade tier further
  CHECK(fold_digest(guest, d).digest.buckets[digest_bucket(kGauntlet)] !=
        fa.digest.buckets[digest_bucket(kGauntlet)]);
}

TEST_CASE("flag digest: a bucket is a finding only after two digests in a row with neither side changed") {
  const FlagWatcher host = watcher(FlagRole::host);
  const FlagWatcher guest = watcher();
  Store h = game();
  Store g = game();
  g.set(kNayru, 0);  // the guest lacks an item
  FlagHeal heal;
  std::vector<std::string> lines;
  auto r = heal.compare(fold_digest(host, h).digest, fold_digest(guest, g), 1'000'000, lines);
  CHECK(r.differ == bit(kNayru));
  CHECK(r.twice == 0);
  CHECK(lines.empty());
  r = heal.compare(fold_digest(host, h).digest, fold_digest(guest, g), 16'000'000, lines);
  CHECK(r.twice == bit(kNayru));
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].find("coop: flags: heal: 1 bucket differ (keys b" + std::to_string(digest_bucket(kNayru))) == 0);
  r = heal.compare(fold_digest(host, h).digest, fold_digest(guest, g), 31'000'000, lines);
  CHECK(r.twice == bit(kNayru));
  CHECK(lines.size() == 1);  // said once while it stays the same

  // In flight: the host's value moves between digests (a change not here yet): never twice.
  FlagHeal moving;
  lines.clear();
  Store h2 = game();
  h2.set(kGauntlet, 3, proto::FlagKind::int32);
  CHECK(moving.compare(fold_digest(host, h2).digest, fold(guest, game()), 1, lines).twice == 0);
  h2.set(kGauntlet, 4, proto::FlagKind::int32);
  CHECK(moving.compare(fold_digest(host, h2).digest, fold(guest, game()), 2, lines).twice == 0);
  // ... or ours moves (the answer is being written): never twice either.
  Store g2 = game();
  g2.set(kGauntlet, 3, proto::FlagKind::int32);
  CHECK(moving.compare(fold_digest(host, h2).digest, fold_digest(guest, g2), 3, lines).twice == 0);
  CHECK(lines.empty());
  // The change arrives: equal again, and said so.
  CHECK(moving.compare(fold_digest(host, h2).digest, fold_digest(guest, h2), 4, lines).differ == 0);
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].find("coop: flags: heal: digests equal (3 flags, 0 buckets held)") == 0);
}

TEST_CASE("flag digest: a held bucket (either side) is not compared and its mark is cleared") {
  const FlagWatcher host = watcher(FlagRole::host);
  const FlagWatcher guest = watcher();
  Store g = game();
  g.set(kGate, 0);
  FlagHeal heal;
  std::vector<std::string> lines;
  proto::FlagDigest d = fold(host, game()).digest;
  CHECK(heal.compare(d, fold_digest(guest, g), 1, lines).differ == bit(kGate));
  d.held = bit(kGate);  // the host keeps a key of that bucket lower on purpose now
  const auto r = heal.compare(d, fold_digest(guest, g), 2, lines);
  CHECK(r.differ == 0);
  CHECK(r.held == bit(kGate));
  d.held = 0;
  CHECK(heal.compare(d, fold_digest(guest, g), 3, lines).twice == 0);  // the mark was cleared: starts again
  // A key we cannot read holds its bucket on our side.
  Store u = game();
  u.values.erase(kGate);
  CHECK(fold_digest(guest, u).digest.held == bit(kGate));
}

TEST_CASE("flag digest: another list is not compared, said once") {
  const FlagWatcher host = watcher(FlagRole::host);
  FlagWatcher guest = watcher();
  guest.share_up_only(FlagKey{0x5001u, 0});
  FlagHeal heal;
  std::vector<std::string> lines;
  Store g = game();
  g.set(kNayru, 0);
  for (int i = 0; i < 3; ++i) {
    const auto r = heal.compare(fold(host, game()).digest, fold_digest(guest, g), 1 + i, lines);
    CHECK(r.list_differs);
    CHECK(r.twice == 0);
  }
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].find("the host's flag list is not ours") != std::string::npos);
}

TEST_CASE("flag heal frame: the host sends every 15 s once settled 3 s, a guest compares only while settled") {
  const FlagWatcher host = watcher(FlagRole::host);
  const FlagWatcher guest = watcher();
  Store h = game();
  Store g = game();
  std::vector<std::string> lines;
  FlagHeal sender;
  CHECK_FALSE(sender.frame(host, h, true, true, 1'000'000, lines));
  CHECK_FALSE(sender.frame(host, h, true, true, 3'900'000, lines));
  const auto first = sender.frame(host, h, true, true, 4'000'000, lines);
  REQUIRE(first);
  CHECK(*first == fold_digest(host, h).digest);
  REQUIRE(lines.size() == 1);  // "sending the flag digest every 15 s"
  CHECK_FALSE(sender.frame(host, h, true, true, 18'000'000, lines));
  CHECK(sender.frame(host, h, true, true, 19'000'000, lines));
  CHECK_FALSE(sender.frame(host, h, true, false, 40'000'000, lines));  // a load window
  CHECK_FALSE(sender.frame(host, h, true, true, 41'000'000, lines));   // settled again: 3 s first
  CHECK(sender.frame(host, h, true, true, 44'000'000, lines));
  CHECK(lines.size() == 1);

  FlagHeal off(flag_heal_mode("0"));
  CHECK(off.mode() == FlagHealMode::off);
  CHECK_FALSE(off.frame(host, h, true, true, 100'000'000, lines));
  CHECK(flag_heal_mode(nullptr) == FlagHealMode::probe);
  CHECK(flag_heal_mode("probe") == FlagHealMode::probe);

  // The guest: lacks the gate. A digest that came before 3 s settled is dropped; marks clear outside settled.
  g.set(kGate, 0);
  FlagHeal cmp;
  lines.clear();
  const proto::FlagDigest d = fold_digest(host, h).digest;
  cmp.frame(guest, g, false, true, 1'000'000, lines);
  cmp.receive(d);
  cmp.frame(guest, g, false, true, 2'000'000, lines);  // dropped: not settled 3 s yet
  cmp.receive(d);
  cmp.frame(guest, g, false, true, 5'000'000, lines);  // first: marked
  cmp.receive(d);
  cmp.frame(guest, g, false, false, 6'000'000, lines);  // a load: marks cleared, the digest dropped
  cmp.frame(guest, g, false, true, 7'000'000, lines);
  cmp.receive(d);
  cmp.frame(guest, g, false, true, 10'000'000, lines);  // first again
  CHECK(lines.empty());
  cmp.frame(guest, g, false, true, 11'000'000, lines);  // nothing new came: nothing compared
  CHECK(lines.empty());
  cmp.receive(d);
  cmp.frame(guest, g, false, true, 25'000'000, lines);  // second in a row: logged
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].find("1 bucket differ") != std::string::npos);
  CHECK(lines[0].find("(probe: not asked)") != std::string::npos);
  cmp.reset();  // a host change
  lines.clear();
  cmp.receive(d);
  cmp.frame(guest, g, false, true, 30'000'000, lines);  // settled again from 30 s: too soon
  cmp.receive(d);
  cmp.frame(guest, g, false, true, 33'000'000, lines);
  CHECK(lines.empty());
}
