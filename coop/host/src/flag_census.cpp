#include "coop/host/flag_census.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace coop::host {

namespace {

std::string hex(std::uint64_t v, int digits) {
  char b[24];
  std::snprintf(b, sizeof b, "0x%0*llx", digits, static_cast<unsigned long long>(v));
  return b;
}

}  // namespace

const char* FlagCensus::type_name(GameFlagType type) {
  switch (type) {
    case GameFlagType::boolean: return "Bool";
    case GameFlagType::int32: return "Int";
    case GameFlagType::float32: return "Float";
    case GameFlagType::enum32: return "Enum";
    case GameFlagType::string64: return "String64";
    case GameFlagType::uint32: return "UInt";
    case GameFlagType::key64: return "key64";
  }
  return "?";
}

std::string FlagCensus::describe(const Entry& e) {
  const GameFlagWrite& w = e.last;
  std::string s = w.type == GameFlagType::key64 ? hex(w.id, 16) : hex(w.id & 0xffffffffu, 8);
  s += ' ';
  s += type_name(w.type);
  s += ' ';
  switch (w.type) {
    case GameFlagType::int32: s += std::to_string(static_cast<std::int32_t>(w.value)); break;
    case GameFlagType::float32:
    case GameFlagType::enum32: s += hex(w.value, 8); break;  // (bits; an enum's value is a hash)
    default: s += std::to_string(w.value); break;
  }
  s += " in ";
  s += e.scene.empty() ? std::string("?") : e.scene;
  return s;
}

const FlagCensus::Entry* FlagCensus::find(FlagKey key) const {
  const auto it = table_.find(key);
  return it == table_.end() ? nullptr : &it->second;
}

void FlagCensus::note(const GameFlagWrite& write, bool listed, bool loading, std::string_view scene) {
  if (listed) return;
  if (loading) {
    ++in_loads_;
    return;
  }
  ++writes_;
  const FlagKey key = key_of(write);
  if (auto it = table_.find(key); it != table_.end()) {
    it->second.last = write;
    ++it->second.writes;
    return;
  }
  if (table_.size() >= kKeys) {
    // Full: the least written key goes (the oldest of a tie), so the most written stay.
    auto least = table_.begin();
    for (auto it = table_.begin(); it != table_.end(); ++it) {
      if (it->second.writes < least->second.writes ||
          (it->second.writes == least->second.writes && it->second.order < least->second.order)) {
        least = it;
      }
    }
    fresh_.erase(std::remove(fresh_.begin(), fresh_.end(), least->first), fresh_.end());
    table_.erase(least);
    ++evicted_;
  }
  table_.emplace(key, Entry{write, 1, std::string(scene), order_++});
  fresh_.push_back(key);
}

std::string FlagCensus::totals() const {
  std::array<std::size_t, 7> by_type{};  // Bool, Int, Float, Enum, String64, UInt, key64
  for (const auto& [key, e] : table_) {
    switch (e.last.type) {
      case GameFlagType::boolean: ++by_type[0]; break;
      case GameFlagType::int32: ++by_type[1]; break;
      case GameFlagType::float32: ++by_type[2]; break;
      case GameFlagType::enum32: ++by_type[3]; break;
      case GameFlagType::string64: ++by_type[4]; break;
      case GameFlagType::uint32: ++by_type[5]; break;
      case GameFlagType::key64: ++by_type[6]; break;
    }
  }
  std::string s = std::to_string(writes_) + " writes of " + std::to_string(table_.size()) + " flags on no list (Bool " +
                  std::to_string(by_type[0]) + ", Int " + std::to_string(by_type[1]) + ", Float " +
                  std::to_string(by_type[2]) + ", Enum " + std::to_string(by_type[3]) + ", String64 " +
                  std::to_string(by_type[4]) + ", UInt " + std::to_string(by_type[5]) + ", key64 " +
                  std::to_string(by_type[6]) + "; " + std::to_string(in_loads_) + " in loads not counted";
  if (evicted_ != 0) s += "; table full: " + std::to_string(evicted_) + " least written dropped";
  s += ")";
  return s;
}

std::optional<std::string> FlagCensus::take_line() {
  if (fresh_.empty()) return std::nullopt;
  std::string s = totals() + " (new:";
  const std::size_t n = std::min(fresh_.size(), kNewPerLine);
  for (std::size_t i = 0; i < n; ++i) {
    s += i == 0 ? " " : ", ";
    s += describe(table_.at(fresh_[i]));
  }
  if (fresh_.size() > n) s += ", +" + std::to_string(fresh_.size() - n) + " more next line";
  s += ")";
  fresh_.erase(fresh_.begin(), fresh_.begin() + static_cast<std::ptrdiff_t>(n));
  return s;
}

std::optional<std::string> FlagCensus::end_line() const {
  if (table_.empty()) return std::nullopt;
  std::vector<const Entry*> all;
  all.reserve(table_.size());
  for (const auto& [key, e] : table_) all.push_back(&e);
  const std::size_t n = std::min(all.size(), kTopAtEnd);
  std::partial_sort(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n), all.end(),
                    [](const Entry* a, const Entry* b) {
                      return a->writes != b->writes ? a->writes > b->writes : a->order < b->order;
                    });
  std::string s = "session end: " + totals() + " (most written:";
  for (std::size_t i = 0; i < n; ++i) {
    s += i == 0 ? " " : ", ";
    s += describe(*all[i]) + " x" + std::to_string(all[i]->writes);
  }
  s += ")";
  return s;
}

}  // namespace coop::host
