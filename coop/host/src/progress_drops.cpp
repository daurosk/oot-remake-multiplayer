// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/host/progress_drops.hpp"

#include <cstdio>

#include "coop/host/game_items.hpp"

namespace coop::host {
namespace {

using protocol::FlagEntry;
using protocol::FlagKind;

thread_local ProgressCause::Why t_cause;

std::int32_t as_int(std::uint32_t v) { return static_cast<std::int32_t>(v); }

std::string_view cause_name(DropCause cause) {
  switch (cause) {
    case DropCause::spend: return "spend";
    case DropCause::group: return "group";
    case DropCause::host_load: return "host-load";
    case DropCause::join: return "join";
    case DropCause::load_back: return "load-back";
    case DropCause::put_back: return "put-back";
    case DropCause::none: break;
  }
  return "NO CAUSE";
}

std::string cause_text(const ProgressCause::Why& why) {
  std::string text(cause_name(why.cause));
  if (why.cause == DropCause::host_load && why.load != 0) text += " " + std::to_string(why.load);
  text += std::string(": ") + why.what;
  if (why.player != 0) text += ", player " + std::to_string(why.player);
  return text;
}

std::string value_text(FlagKind kind, std::uint32_t value) {
  if (kind == FlagKind::int32) return std::to_string(as_int(value));
  if (kind == FlagKind::boolean) return std::to_string(value);
  char buf[16];
  std::snprintf(buf, sizeof buf, "%#x", static_cast<unsigned>(value));  // floors: bits
  return buf;
}

}  // namespace

ProgressCause::ProgressCause(const Why& why) : before_(t_cause), map_(why.what) { t_cause = why; }
ProgressCause::~ProgressCause() { t_cause = before_; }
ProgressCause::Why ProgressCause::now() { return t_cause; }

bool progress_lowered(const FlagEntry& before, const FlagEntry& after) {
  if (before.kind != after.kind) return false;
  switch (before.kind) {
    case FlagKind::boolean: return before.value != 0 && after.value == 0;
    case FlagKind::int32: return as_int(after.value) < as_int(before.value);
    case FlagKind::uint32: return (before.value & ~after.value) != 0;
    default: return false;
  }
}

std::string progress_name(const FlagKey& key) {
  char buf[40];
  if (key.kind == protocol::FlagKeyKind::key64) {
    std::snprintf(buf, sizeof buf, "pickup %#llx", static_cast<unsigned long long>(key.key));
    return buf;
  }
  if (const ItemFlag* item = find_item(key.hash)) {
    std::string_view name = item->name;
    for (const std::string_view head : {std::string_view("DungeonInfo."), std::string_view("PouchData.")}) {
      if (name.starts_with(head)) name.remove_prefix(head.size());
    }
    return std::string(name);
  }
  std::snprintf(buf, sizeof buf, "flag %#010x", static_cast<unsigned>(key.hash));
  std::string name = buf;
  if (key.index != 0) name += "[" + std::to_string(key.index) + "]";
  return name;
}

std::string progress_line(const ProgressDrop& d) {
  std::string line = "progress: " + progress_name(d.key) + " " + value_text(d.kind, d.before) + " -> " +
                     value_text(d.kind, d.after) + " (" + cause_text(d.why);
  if (d.host) line += *d.host ? "; we are the host" : "; we are a guest";
  if (d.window) {
    line += "; load window: ";
    line += *d.window == ProgressDrop::Window::no ? "no" : *d.window == ProgressDrop::Window::open ? "yes" : "its end";
  }
  return line + ")";
}

void ProgressDrops::record(FlagKey key, const FlagEntry& before, const FlagEntry& after, bool count) {
  record(key, before, after, count, ProgressCause::now());
}

void ProgressDrops::record(FlagKey key, const FlagEntry& before, const FlagEntry& after, bool count,
                           const ProgressCause::Why& why) {
  if (!progress_lowered(before, after)) return;
  if (drops_.size() >= kMaxKept) {
    ++lost_;
    return;
  }
  drops_.push_back(ProgressDrop{key, before.kind, before.value, after.value, why, host_, window_, count});
}

ProgressCause::Why ProgressDrops::waited(const FlagKey& key) const {
  const auto it = waiting_.find(key);
  return it != waiting_.end() ? it->second : ProgressCause::Why{DropCause::none, 0, 0, "a write tried again"};
}

void ProgressDrops::say(std::string line) {
  same_.clear();  // a load, a reset or a join: what goes down from here is told anew
  lines_.push_back("progress: " + std::move(line));
}

void ProgressDrops::note(std::string line) {
  if (notes_ >= kMaxNotes) return;
  if (++notes_ == kMaxNotes) line += " [the next ones are not logged]";
  lines_.push_back("progress: " + std::move(line));
}

std::vector<std::string> ProgressDrops::take_lines() {
  std::size_t told = 0;
  std::size_t untold = 0;
  for (const ProgressDrop& d : std::exchange(drops_, {})) {
    if (d.why.cause == DropCause::load_back && !d.count) {
      if (load_backs_++ < 5) load_back_names_ += (load_back_names_.empty() ? "" : ", ") + progress_name(d.key);
      continue;
    }
    const int same = ++same_[{d.key, d.why.cause}];
    if (same > kMaxSame) continue;
    if (!d.count && ++told > kMaxLines) {
      ++untold;
      continue;
    }
    lines_.push_back(progress_line(d) + (same == kMaxSame ? " [the next ones of this value are not logged]" : ""));
  }
  if (untold > 0) lines_.push_back("progress: " + std::to_string(untold) + " more values went down in the same frame");
  if (const std::size_t lost = std::exchange(lost_, 0); lost > 0) {
    lines_.push_back("progress: " + std::to_string(lost) + " drops not kept");
  }
  if (load_backs_ > 0 && window_ == ProgressDrop::Window::no) {
    lines_.push_back("progress: our own load: " + std::to_string(load_backs_) +
                     " values it had raised went back down to the group's (" + std::exchange(load_back_names_, {}) +
                     (load_backs_ > 5 ? ", ..." : "") + ")");
    load_backs_ = 0;
  }
  return std::exchange(lines_, {});
}

bool is_progress(FlagStore& store, const FlagKey& key, const std::set<FlagKey>& pickups) {
  if (pickups.contains(key)) return true;
  if (key.kind == protocol::FlagKeyKind::named && key.index == 0) {
    if (const ItemFlag* item = find_item(key.hash)) {
      return item_on(*item) && (item->rule == ItemRule::count || item->rule == ItemRule::max ||
                          item->rule == ItemRule::any || item->rule == ItemRule::bits);
    }
  }
  return store.is_count(key) || store.is_max(key);
}

template <typename Write>
bool ProgressStore::gate(const FlagEntry& entry, Write write) {
  const FlagKey key = key_of(entry);
  const std::optional<FlagEntry> before = is_progress(inner_, key, pickups_) ? inner_.read(key) : std::nullopt;
  if (!write()) {
    drops_.waits(key);
    return false;
  }
  drops_.landed(key);
  if (!before) return true;
  if (const std::optional<FlagEntry> after = inner_.read(key)) {
    drops_.record(key, *before, *after, inner_.is_count(key));
  }
  return true;
}

bool ProgressStore::write(const FlagEntry& entry) {
  return gate(entry, [&] { return inner_.write(entry); });
}
bool ProgressStore::write_exact(const FlagEntry& entry) {
  return gate(entry, [&] { return inner_.write_exact(entry); });
}
bool ProgressStore::write_load_back(const FlagEntry& entry) {
  return gate(entry, [&] { return inner_.write_load_back(entry); });
}

}  // namespace coop::host
