// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/host/flag_digest.hpp"

#include <bit>
#include <cstdio>
#include <string_view>

namespace coop::host {

namespace {

constexpr std::uint64_t mix64(std::uint64_t x) {  // splitmix64's finalizer
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ull;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebull;
  x ^= x >> 31;
  return x;
}

std::uint64_t key_word(const FlagKey& key) {
  if (key.kind == FlagKeyKind::named) return mix64((std::uint64_t{key.hash} << 16) | key.index);
  return mix64(key.key ^ mix64(0x100000000ull + key.table));
}

std::string key_text(const protocol::FlagEntry& e) {
  char buf[64];
  if (e.key.kind == FlagKeyKind::named) {
    std::snprintf(buf, sizeof buf, "0x%08x[%u]=%d", static_cast<unsigned>(e.key.hash),
                  static_cast<unsigned>(e.key.index), static_cast<int>(static_cast<std::int32_t>(e.value)));
  } else {
    std::snprintf(buf, sizeof buf, "key64:0x%llx=%u", static_cast<unsigned long long>(e.key.key),
                  static_cast<unsigned>(e.value));
  }
  return buf;
}

}  // namespace

std::uint8_t digest_bucket(const FlagKey& key) { return static_cast<std::uint8_t>(key_word(key) >> 58); }

std::uint32_t digest_entry(const protocol::FlagEntry& entry) {
  if (entry.value == 0) return 0;
  const std::uint64_t x =
      mix64(key_word(entry.key) ^ mix64((std::uint64_t{static_cast<std::uint8_t>(entry.kind)} << 32) | entry.value));
  return static_cast<std::uint32_t>(x ^ (x >> 32));
}

void DigestBuilder::add(const FlagKey& key, FlagWatcher::DigestClass cls, bool held,
                        const std::optional<protocol::FlagEntry>& value) {
  if (cls == FlagWatcher::DigestClass::none) return;
  if (cls == FlagWatcher::DigestClass::monotone) {
    list_ = mix64(list_ ^ key_word(key));
    ++count_;
  }
  const std::uint8_t b = digest_bucket(key);
  if (held || !value) fold_.digest.held |= std::uint64_t{1} << b;
  if (!value || value->value == 0) return;
  protocol::FlagEntry e = *value;
  e.key = key;
  fold_.digest.buckets[b] ^= digest_entry(e);
  ++fold_.set[b];
  if (fold_.shown[b].size() < kDigestKeysShown) fold_.shown[b].push_back(e);
}

DigestFold DigestBuilder::done() const {
  DigestFold out = fold_;
  out.digest.list_id = static_cast<std::uint32_t>(list_ ^ (list_ >> 32));
  out.digest.count = static_cast<std::uint16_t>(count_ > 0xffffu ? 0xffffu : count_);
  return out;
}

DigestFold fold_digest(const FlagWatcher& watcher, FlagStore& store) {
  DigestBuilder builder;
  for (const FlagKey key : watcher.shared().keys()) {
    const FlagWatcher::DigestClass cls = watcher.digest_class(key);
    if (cls == FlagWatcher::DigestClass::none) continue;
    builder.add(key, cls, watcher.digest_held(key), store.read(key));
  }
  return builder.done();
}

FlagHealMode flag_heal_mode(const char* env) {
  if (env != nullptr && std::string_view(env) == "0") return FlagHealMode::off;
  return FlagHealMode::probe;
}

void FlagHeal::reset() {
  clear_marks();
  waiting_.reset();
  settled_since_us_ = 0;
  sent_us_ = 0;
}

void FlagHeal::receive(const protocol::FlagDigest& digest) {
  if (mode_ != FlagHealMode::off) waiting_ = digest;
}

std::optional<protocol::FlagDigest> FlagHeal::frame(const FlagWatcher& watcher, FlagStore& store, bool hosting,
                                                    bool settled, std::uint64_t now_us,
                                                    std::vector<std::string>& lines) {
  if (mode_ == FlagHealMode::off) return std::nullopt;
  if (!settled) {
    clear_marks();
    waiting_.reset();
    settled_since_us_ = 0;
    return std::nullopt;
  }
  if (settled_since_us_ == 0) settled_since_us_ = now_us == 0 ? 1 : now_us;
  if (now_us - settled_since_us_ < kSettledUs) {
    if (!hosting) waiting_.reset();  // a digest from before we settled: the next one is compared
    return std::nullopt;
  }
  if (hosting) {
    waiting_.reset();
    clear_marks();
    if (sent_us_ != 0 && now_us - sent_us_ < kEveryUs) return std::nullopt;
    sent_us_ = now_us;
    if (!sending_told_) {
      sending_told_ = true;
      lines.push_back("coop: flags: heal: sending the flag digest every 15 s (probe: guests compare and log only; "
                      "off with LICHII_COOP_FLAG_HEAL=0)");
    }
    return fold_digest(watcher, store).digest;
  }
  if (!waiting_) return std::nullopt;
  const protocol::FlagDigest host = *waiting_;
  waiting_.reset();
  compare(host, fold_digest(watcher, store), now_us, lines);
  return std::nullopt;
}

FlagHeal::Result FlagHeal::compare(const protocol::FlagDigest& host, const DigestFold& ours, std::uint64_t now_us,
                                   std::vector<std::string>& lines) {
  Result r;
  if (host.list_id != ours.digest.list_id || host.count != ours.digest.count) {
    r.list_differs = true;
    clear_marks();
    const std::pair<std::uint32_t, std::uint32_t> ids{host.list_id, ours.digest.list_id};
    if (list_told_ != ids) {
      list_told_ = ids;
      char buf[200];
      std::snprintf(buf, sizeof buf,
                    "coop: flags: heal: the host's flag list is not ours (id %08x, %u flags; ours %08x, %u flags): "
                    "not compared",
                    static_cast<unsigned>(host.list_id), static_cast<unsigned>(host.count),
                    static_cast<unsigned>(ours.digest.list_id), static_cast<unsigned>(ours.digest.count));
      lines.emplace_back(buf);
    }
    return r;
  }
  r.held = host.held | ours.digest.held;
  std::vector<std::uint8_t> told;
  for (std::uint8_t b = 0; b < kDigestBuckets; ++b) {
    const std::uint64_t bit = std::uint64_t{1} << b;
    const std::uint32_t h = host.buckets[b];
    const std::uint32_t o = ours.digest.buckets[b];
    if ((r.held & bit) != 0 || h == o) {
      marks_[b].reset();
      continue;
    }
    r.differ |= bit;
    auto& mark = marks_[b];
    if (mark && mark->host == h && mark->ours == o) {
      r.twice |= bit;
      if (!mark->told) {
        mark->told = true;
        told.push_back(b);
      }
    } else {
      mark = Mark{h, o, false};
    }
  }
  if (!told.empty()) {
    std::string line = "coop: flags: heal: " + std::to_string(told.size()) + " bucket" +
                       (told.size() == 1 ? "" : "s") + " differ (keys";
    for (std::size_t i = 0; i < told.size(); ++i) {
      const std::uint8_t b = told[i];
      line += (i == 0 ? " b" : "; b") + std::to_string(b) + ":";
      if (ours.set[b] == 0) line += " none set here";
      for (const protocol::FlagEntry& e : ours.shown[b]) line += " " + key_text(e);
      if (ours.set[b] > ours.shown[b].size()) line += " +" + std::to_string(ours.set[b] - ours.shown[b].size()) + " more";
    }
    line += ") (probe: not asked)";
    lines.push_back(std::move(line));
  }
  if (r.differ == 0 && (equal_told_us_ == 0 || now_us - equal_told_us_ >= kEqualLineUs)) {
    equal_told_us_ = now_us == 0 ? 1 : now_us;
    lines.push_back("coop: flags: heal: digests equal (" + std::to_string(host.count) + " flags, " +
                    std::to_string(std::popcount(r.held)) + " buckets held)");
  }
  return r;
}

}  // namespace coop::host
