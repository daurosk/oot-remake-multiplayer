#include "coop/host/lent_pouch.hpp"

#include "coop/host/game_items.hpp"

namespace coop::host {

bool LentPouch::is_item(FlagKey key) {
  return key.kind == protocol::FlagKeyKind::named && key.index == 0 && find_item(key.hash) != nullptr;
}

std::vector<std::string> LentPouch::frame(FlagStore& game, std::optional<bool> hall) {
  std::vector<std::string> lines;
  if (!hall) return lines;  // a load: the last answer stays
  if (!*hall) {
    outside_seen_ = true;
    if (on_) {
      on_ = false;
      known_ = false;
      before_.clear();
      lines.push_back("rush pouch: out of the hall: our own items are shared again");
    }
    return lines;
  }
  if (on_) return lines;
  on_ = true;
  known_ = outside_seen_;
  before_.clear();
  if (known_) {
    for (const ItemFlag& item : item_flags()) {
      const FlagKey key{item.hash, 0};
      if (auto now = game.read(key)) {
        now->key = key;
        before_.emplace(key, *now);
      }
    }
    lines.push_back("rush pouch: into the hall: the lent items are not shared, our own " +
                    std::to_string(before_.size()) + " item values are kept for the watcher");
  } else {
    lines.push_back("rush pouch: in the hall with no own values known (joined, relaunched or loaded here): "
                    "item flags are neither sent nor taken until we leave");
  }
  return lines;
}

void LentPouch::forget() {
  outside_seen_ = false;
  if (on_) {
    known_ = false;
    before_.clear();
  }
}

std::optional<protocol::FlagEntry> LentPouch::own(FlagKey key) const {
  if (!on_ || !known_) return std::nullopt;
  const auto it = before_.find(key);
  if (it == before_.end()) return std::nullopt;
  return it->second;
}

std::optional<protocol::FlagEntry> LentPouchStore::read(FlagKey key) {
  if (!lends(key)) return inner_.read(key);
  return pouch_.own(key);  // nothing when not known: neither sent nor taken
}

bool LentPouchStore::write(const protocol::FlagEntry& entry) {
  ours_ = lends(key_of(entry));
  if (ours_) return false;  // holds(): the watcher keeps it until we leave
  return inner_.write(entry);
}

bool LentPouchStore::write_exact(const protocol::FlagEntry& entry) {
  ours_ = lends(key_of(entry));
  if (ours_) return false;
  return inner_.write_exact(entry);
}

bool LentPouchStore::write_load_back(const protocol::FlagEntry& entry) {
  ours_ = lends(key_of(entry));
  if (ours_) return false;
  return inner_.write_load_back(entry);
}

}  // namespace coop::host
