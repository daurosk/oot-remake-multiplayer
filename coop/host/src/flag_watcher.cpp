#include "coop/host/flag_watcher.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

#include "coop/host/game_items.hpp"
#include "coop/host/map_drop_log.hpp"
#include "coop/host/progress_drops.hpp"
#include "coop/protocol/codec.hpp"

namespace coop::host {
namespace {

// PlayerStatus.MaxLife: the one max-rule int with a live copy the object walk lowers (Link's Life component).
constexpr std::uint32_t kMaxLifeHash = 0xfbe01da1u;

using protocol::FlagEntry;

void push(std::vector<Outgoing>& out, const protocol::Message& message) {
  if (auto bytes = protocol::encode(message)) {
    out.push_back({protocol::channel_of(message), std::move(*bytes)});
  }
}

bool is_delta(const FlagEntry& e) { return e.kind == protocol::FlagKind::count_delta; }

// design-progress-loss-0152: a count our own game lowered in play (a key used on a lock).
constexpr ProgressCause::Why kOwnSpend{DropCause::spend, 0, 0, "our own game, in play"};
constexpr ProgressCause::Why kOwnLoad{DropCause::host_load, 0, 0, "our own save load, sent to everyone"};

// Saved progress going back: a Bool from set to 0, an Int lower.
bool went_back(const FlagEntry& before, const FlagEntry& now) {
  if (before.kind != now.kind) return false;
  if (now.kind == protocol::FlagKind::boolean) return before.value != 0 && now.value == 0;
  if (now.kind == protocol::FlagKind::int32) {
    return static_cast<std::int32_t>(now.value) < static_cast<std::int32_t>(before.value);
  }
  return false;
}

// The game's value `now` is older than the group's (FlagWatcher::set_loading):
// a Bool back from 1 to 0, or, while there is no Link at all (`loading`),
// an Int (not a count) back to exactly the value it held before the group's
// value came (`before`). Any other Int change is the game's own (a trade
// item handed on in the settle time, more progress in the save) and goes out.
bool backwards(const FlagEntry& group, const FlagEntry* before, const FlagEntry& now,
               bool loading) {
  if (group.kind == protocol::FlagKind::boolean) {
    return group.value != 0 && now.value == 0;
  }
  return loading && group.kind == protocol::FlagKind::int32 && before != nullptr &&
         now == *before && now != group;
}

std::int64_t as_int(std::uint32_t bits) { return static_cast<std::int32_t>(bits); }

// A max-rule value not written yet (held, or refused) that is above the
// game's own new value: the game's change does not replace it (issue 193).
bool held_is_higher(FlagStore& store, const protocol::FlagEntry& held, const protocol::FlagEntry& now) {
  return held.kind == protocol::FlagKind::int32 && now.kind == protocol::FlagKind::int32 &&
         store.is_max(held.key) && as_int(held.value) > as_int(now.value);
}

std::uint32_t as_bits(std::int64_t v) {
  v = std::clamp<std::int64_t>(v, std::numeric_limits<std::int32_t>::min(),
                               std::numeric_limits<std::int32_t>::max());
  return static_cast<std::uint32_t>(static_cast<std::int32_t>(v));
}

// Adds the count deltas of `from` to `into`, key by key; `from` is empty after it.
void sum_into(std::map<FlagKey, FlagEntry>& into, std::map<FlagKey, FlagEntry>& from) {
  for (const auto& [key, delta] : from) {
    const auto [it, fresh] = into.try_emplace(key, delta);
    if (!fresh) it->second.value = as_bits(as_int(it->second.value) + as_int(delta.value));
  }
  from.clear();
}

// FLAG_SET or FLAG_STATE messages for `table`, at most kMaxFlagEntries each.
// A message the codec refuses (an entry this kind cannot carry, such as a
// count delta in a FLAG_STATE) is sent again without the entries it refuses,
// so one bad entry never takes the others with it; `unsent` counts those.
template <typename M>
void push_list(std::vector<Outgoing>& out, const std::map<FlagKey, FlagEntry>& table,
               std::uint64_t& unsent) {
  auto it = table.begin();
  while (it != table.end()) {
    M message;
    message.player_number = protocol::kPlayerSelf;
    while (it != table.end() && message.flags.size() < protocol::kMaxFlagEntries) {
      message.flags.push_back(it->second);
      ++it;
    }
    if (protocol::encode(message)) {
      push(out, message);
      continue;
    }
    M good;
    good.player_number = message.player_number;
    for (const FlagEntry& e : message.flags) {
      M one;
      one.player_number = message.player_number;
      one.flags.push_back(e);
      if (protocol::encode(one)) {
        good.flags.push_back(e);
      } else {
        ++unsent;
      }
    }
    if (!good.flags.empty()) push(out, good);
  }
}

}  // namespace

bool FlagWatcher::receive(const protocol::Message& message) {
  if (const auto* set = std::get_if<protocol::FlagSet>(&message)) {
    if (role_ == FlagRole::host) {
      queue_.emplace_back(*set);
      return true;
    }
  } else if (const auto* delta = std::get_if<protocol::FlagDelta>(&message)) {
    if (role_ == FlagRole::host) {
      queue_.emplace_back(*delta);
      return true;
    }
  } else if (const auto* state = std::get_if<protocol::FlagState>(&message)) {
    // Both roles: a host gets FLAG_STATE for its own game too (its client's
    // answer to a FLAG_SET, the server's value on a clash).
    queue_.emplace_back(*state);
    return true;
  } else if (const auto* snapshot = std::get_if<protocol::FlagSnapshot>(&message)) {
    if (role_ == FlagRole::player) {
      queue_.emplace_back(*snapshot);
      return true;
    }
  } else if (const auto* reset = std::get_if<protocol::FlagReset>(&message)) {
    if (role_ == FlagRole::player) {  // a host sent its own
      queue_.emplace_back(*reset);
      return true;
    }
  } else if (const auto* origin = std::get_if<protocol::FlagOrigin>(&message)) {
    queue_.emplace_back(*origin);  // both roles: who asked for the next answer
    return true;
  } else if (const auto* load = std::get_if<protocol::FlagLoad>(&message)) {
    queue_.emplace_back(*load);  // both roles: the server's room (a host never acks, but may be a player later)
    return true;
  }
  ++stats_.ignored_messages;
  return false;
}

bool FlagWatcher::receive(std::span<const std::uint8_t> bytes) {
  protocol::Message message;
  if (protocol::decode(bytes, message) != protocol::Error::none) {
    ++stats_.ignored_messages;
    return false;
  }
  return receive(message);
}

std::size_t FlagWatcher::keep_local(std::span<const FlagKey> keys) {
  std::size_t was = 0;
  for (const FlagKey key : keys) {
    local_.insert(key);
    if (shared_.remove(key)) ++was;
    pickups_.erase(key);
    one_way_.erase(key);
    guard_source_.erase(key);
    guards_.erase(key);
    // (review-01112-h) No row 272 reward guard either: a reward kept in each game is each player's own, so its
    // own gain is never judged against another player's (a Not shared racer claims the Skulltula House's own).
    reward_source_.erase(key);
    reward_key_.erase(key);
    reward_received_.erase(key);
  }
  return was;
}

bool FlagWatcher::share_one_way(FlagKey key) {
  if (local_.contains(key) || pickups_.contains(key) || !one_way_.insert(key).second) return false;
  shared_.add(key);
  return true;
}

bool FlagWatcher::share_down_only(FlagKey key) {
  if (key.kind != FlagKeyKind::named || local_.contains(key) || up_only_.contains(key) ||
      !down_only_.insert(key).second) {
    return false;
  }
  shared_.add(key);
  return true;
}

bool FlagWatcher::share_up_only(FlagKey key) {
  if (key.kind != FlagKeyKind::named || local_.contains(key) || down_only_.contains(key) ||
      !up_only_.insert(key).second) {
    return false;
  }
  shared_.add(key);
  return true;
}

bool FlagWatcher::keeps_own(FlagStore& store, const FlagEntry& entry) {
  if (entry.kind != protocol::FlagKind::boolean) return false;
  const FlagKey key = key_of(entry);
  const bool down = entry.value != 0 && down_only_.contains(key);  // a 1 over our 0
  const bool up = entry.value == 0 && up_only_.contains(key);      // a 0 over our 1
  if (!down && !up) return false;
  std::optional<FlagEntry> now = store.read(key);
  if (!now || now->kind != protocol::FlagKind::boolean || (now->value != 0) != up) return false;
  now->key = key;
  ++(down ? stats_.down_only_kept : stats_.up_only_kept);
  note_group(*now, nullptr);  // a load's write-back puts our value back, not the group's
  return true;
}

FlagWatcher::DigestClass FlagWatcher::digest_class(FlagKey key) const {
  if (!shared_.contains(key) || one_way_.contains(key) || down_only_.contains(key)) return DigestClass::none;
  if (pickups_.contains(key)) return DigestClass::pickup;
  if (up_only_.contains(key)) return DigestClass::monotone;
  // The same item rules as our save load's "behind the group" walk (decide_keep).
  if (key.kind == FlagKeyKind::named) {
    if (const ItemFlag* item = find_item(key.hash);
        item != nullptr && item->on && (item->rule == ItemRule::any || item->rule == ItemRule::max)) {
      return DigestClass::monotone;
    }
  }
  return DigestClass::none;
}

bool FlagWatcher::share_containers(FlagKey key) {
  if (key.kind != FlagKeyKind::named || !shared_.contains(key)) return false;
  return containers_.insert(key).second;
}

std::optional<std::int32_t> FlagWatcher::group_int(FlagKey key) const {
  const auto g = group_.find(key);
  if (g == group_.end() || g->second.kind != protocol::FlagKind::int32) return std::nullopt;
  return static_cast<std::int32_t>(as_int(g->second.value));
}

void FlagWatcher::note_group_at_least(FlagKey key, std::int32_t value) {
  const auto known = group_int(key);
  if (known && *known >= value) return;
  note_group(FlagEntry{key, protocol::FlagKind::int32, as_bits(value)}, nullptr);
}

bool FlagWatcher::share_pickup(FlagKey key) {
  if (key.kind != FlagKeyKind::key64 || local_.contains(key) || !pickups_.insert(key).second) return false;
  shared_.add(key);
  return true;
}

void FlagWatcher::guard_count(FlagKey count, std::span<const FlagKey> sources) {
  if (local_.contains(count)) return;
  guards_.try_emplace(count);
  for (const FlagKey source : sources) {
    share_pickup(source);
    guard_source_[source] = count;
  }
}

void FlagWatcher::guard_reward(std::span<const std::vector<FlagKey>> units, std::span<const FlagKey> sources) {
  const std::size_t g = reward_guards_.size();
  RewardGuard& guard = reward_guards_.emplace_back();
  for (const std::vector<FlagKey>& keys : units) {
    if (keys.empty()) continue;
    const std::size_t u = guard.units.size();
    guard.units.push_back(keys);
    guard.got.push_back(false);
    for (const FlagKey key : keys) reward_key_[key] = RewardUnit{g, u, 0, false};
  }
  for (const FlagKey source : sources) {
    share_pickup_named(source);
    reward_source_[source] = {g, guard.sources.size()};
    guard.sources.push_back(source);
    guard.source_on.push_back(false);
  }
}

void FlagWatcher::prune_reward(RewardGuard& guard) const {
  while (!guard.events.empty() && frames_ > kRewardFrames && guard.events.front().at < frames_ - kRewardFrames) {
    guard.events.pop_front();
  }
  while (!guard.put_backs.empty() && frames_ > kRewardFrames && guard.put_backs.front().at < frames_ - kRewardFrames) {
    guard.put_backs.pop_front();
  }
}

void FlagWatcher::set_our_event(std::optional<bool> in) {
  if (!in) return;  // not read this frame: the last word stays
  if (*in && !our_event_) ++event_serial_;
  if (!*in && our_event_) event_end_ = frames_;
  our_event_ = *in;
  event_known_ = true;
}

bool FlagWatcher::reward_races(const RewardEvent& e) const {
  if (e.sender == kRewardSelf || !event_known_) return true;
  // Landed before our Link's current event (or in none): our flow's check saw it, so its give is no copy of it.
  if (e.event == 0 || e.event != event_serial_) return false;
  return our_event_ || frames_ <= event_end_ + kRewardAfterEventFrames;
}

void FlagWatcher::reward_give_again(FlagStore& store, RewardGuard& guard) {
  prune_reward(guard);
  while (!guard.put_backs.empty() && !reward_twice(guard)) {
    const RewardPutBack p = guard.put_backs.front();
    guard.put_backs.pop_front();
    bool ok = true;
    for (const FlagEntry& e : p.got) ok = store.write_exact(e) && ok;
    if (!ok) {
      for (const FlagEntry& e : p.got) note_write_failure(store, key_of(e), "reward given again", store.holds_exact(e));
      continue;
    }
    // Ours again: the next diff reads it as our own gain of a unit already counted (got), so it is sent.
    guard.events.push_back({frames_, kRewardSelf, true, FlagKey{}});
    guard.got[p.unit] = true;
    ++stats_.rewards_given_again;
  }
}

void FlagWatcher::note_reward_received(FlagStore&, const FlagEntry& entry) {
  const FlagKey key = key_of(entry);
  if (!reward_source_.contains(key) && !reward_key_.contains(key)) return;
  if (received_kind_ != ReceivedKind::live) reward_quiet_ = true;  // a join or a reset: no reward given now
  if (reward_self_ != 0 && from_ == reward_self_) return;  // the host's answer to our own write: counted as ours
  reward_received_[key] = from_;  // who made it (FLAG_ORIGIN's asker, else the sender)
}

bool FlagWatcher::reward_twice(RewardGuard& guard) const {
  // Each sender's units count only up to that sender's own Bools of this family: a gain with no reward of its
  // sender (a shop's bottle, a randomizer chest's, a scrub's bag) never uses another reward's allowance.
  std::set<FlagKey> allowed;
  std::map<std::uint8_t, std::set<FlagKey>> bools;
  std::map<std::uint8_t, std::size_t> gains;
  for (const RewardEvent& e : guard.events) {
    if (!reward_races(e)) continue;  // C2-5: there before our flow's check, no copy of ours
    if (e.gain) {
      ++gains[e.sender];
    } else {
      allowed.insert(e.source);
      bools[e.sender].insert(e.source);
    }
  }
  std::size_t used = 0;
  std::size_t others = 0;
  for (const auto& [sender, n] : gains) {
    const auto b = bools.find(sender);
    const std::size_t paired = (std::min)(n, b != bools.end() ? b->second.size() : std::size_t{0});
    used += paired;
    if (sender != kRewardSelf) others += paired;
  }
  // Ours is the same reward twice when another player's copy of one of the Bools on now came, and every Bool
  // on now is used up.
  return others > 0 && used >= allowed.size();
}

void FlagWatcher::judge_rewards() {
  const bool quiet = std::exchange(reward_quiet_, false);
  const std::map<FlagKey, std::uint8_t> received = std::exchange(reward_received_, {});
  const auto seen = [&](FlagKey k) -> std::optional<std::uint32_t> {
    const auto it = last_.find(k);
    if (it == last_.end()) return std::nullopt;
    return it->second.value;
  };
  for (RewardGuard& guard : reward_guards_) {
    prune_reward(guard);
    if (!guard.ready) {
      // The baseline: every key read once. What the save holds then is no reward given now.
      bool all = true;
      for (const FlagKey s : guard.sources) all = all && seen(s).has_value();
      for (const auto& unit : guard.units) {
        for (const FlagKey k : unit) all = all && seen(k).has_value();
      }
      if (!all) continue;
      guard.ready = true;
    }
    // Each source and each unit as a whole, after every write of this frame landed: the keys' order in the
    // messages, and how many messages they came in, do not matter.
    for (std::size_t i = 0; i < guard.sources.size(); ++i) {
      const bool on = seen(guard.sources[i]).value_or(0) != 0;
      const auto r = received.find(guard.sources[i]);
      // Another player's flow gave it: counted even when ours had set it already (both past their checks).
      if (on && r != received.end() && !quiet) {
        guard.events.push_back({frames_, r->second, false, guard.sources[i], our_event_ ? event_serial_ : 0});
      }
      guard.source_on[i] = on;
    }
    for (std::size_t u = 0; u < guard.units.size(); ++u) {
      bool got = false;
      std::optional<std::uint8_t> sender;
      for (const FlagKey k : guard.units[u]) {
        got = got || seen(k).value_or(0) != 0;
        if (const auto r = received.find(k); r != received.end()) sender = r->second;
      }
      if (got && !guard.got[u] && sender && !quiet) {
        guard.events.push_back({frames_, *sender, true, FlagKey{}, our_event_ ? event_serial_ : 0});  // another player's copy came
      }
      guard.got[u] = got;
    }
  }
}

bool FlagWatcher::reward_put_back(FlagStore& store, FlagKey key, const FlagEntry& before, const FlagEntry& now) {
  if (const auto source = reward_source_.find(key); source != reward_source_.end()) {
    RewardGuard& guard = reward_guards_[source->second.first];
    const bool ours = guard.ready && before.value == 0 && now.value != 0 && !guard.source_on[source->second.second];
    if (ours) guard.events.push_back({frames_, kRewardSelf, false, key});  // our own flow gave it
    guard.source_on[source->second.second] = now.value != 0;
    if (ours) reward_give_again(store, guard);  // C2-5: a sale's Bool set after its give pays for it
    return false;
  }
  const auto found = reward_key_.find(key);
  if (found == reward_key_.end()) return false;
  RewardUnit& u = found->second;
  RewardGuard& guard = reward_guards_[u.guard];
  if (!guard.ready) return false;
  bool put_back = false;
  if (u.pass == diff_pass_) {
    put_back = u.put_back;  // this pass decided for the unit already (its other key)
  } else if (before.value == 0 && now.value != 0 && !guard.got[u.unit]) {
    // Our own flow's source set in this same scan, read later in it: counted first.
    for (std::size_t i = 0; i < guard.sources.size(); ++i) {
      if (guard.source_on[i]) continue;
      const std::optional<FlagEntry> v = store.read(guard.sources[i]);
      if (v && v->value != 0) {
        guard.source_on[i] = true;
        guard.events.push_back({frames_, kRewardSelf, false, guard.sources[i]});
      }
    }
    prune_reward(guard);
    put_back = reward_twice(guard);
    if (!put_back) {
      guard.events.push_back({frames_, kRewardSelf, true, FlagKey{}});
      guard.got[u.unit] = true;
    }
    for (const FlagKey k : guard.units[u.unit]) {
      RewardUnit& other = reward_key_[k];
      other.pass = diff_pass_;
      other.put_back = put_back;
    }
    if (put_back) {
      ++stats_.rewards_guarded;
      rewards_guarded_.push_back(RewardGuarded{guard.units[u.unit].front()});
      RewardPutBack p{frames_, u.unit, {}};  // C2-5: as our game gave it, for reward_give_again
      for (const FlagKey k : guard.units[u.unit]) {
        if (k == key) {
          FlagEntry e = now;
          e.key = key;
          p.got.push_back(e);
        } else if (const std::optional<FlagEntry> v = store.read(k)) {
          p.got.push_back(*v);
        }
      }
      guard.put_backs.push_back(std::move(p));
    }
  }
  if (!put_back || now.value == 0) return false;
  FlagEntry back = before;
  back.key = key;
  const ProgressCause because(DropCause::put_back, "the same reward given twice (row 272)");
  if (!store.write_exact(back)) {  // exact: OR and max would keep ours
    note_write_failure(store, key, "reward put back", store.holds_exact(back));
    return false;  // sent as any gain: the share keeps it, as before row 272
  }
  ++stats_.applied;
  pending_.erase(key);
  return true;
}

void FlagWatcher::expect_doubled_gain() {
  if (doubled_ == 0 || frames_ > doubled_until_) doubled_ = 0;
  doubled_ = std::min(doubled_ + 1, kMaxDoubledGains);
  doubled_until_ = frames_ + kDoubledGainFrames;
}

bool FlagWatcher::share_pickup_named(FlagKey key) {
  if (key.kind != FlagKeyKind::named || local_.contains(key) || !pickups_.insert(key).second) return false;
  shared_.add(key);
  return true;
}

void FlagWatcher::note_for_others(FlagStore& store, const FlagEntry& entry) {
  note_reward_received(store, entry);  // row 272
  const FlagKey key = key_of(entry);
  // (a one-way key's object stays where it is: only its room state came, nothing was taken)
  const bool noted = (key.kind == FlagKeyKind::key64 && !one_way_.contains(key)) || pickups_.contains(key);
  if (!noted || entry.kind != protocol::FlagKind::boolean || entry.value == 0) return;
  const auto source = guard_source_.find(key);
  if (source == guard_source_.end() && written_for_others_.size() >= kMaxWrittenForOthers) return;
  const std::optional<FlagEntry> before = store.read(key);
  if (before && before->value != 0) return;  // the game has it already (set here)
  // Another player took it, live (a join snapshot is no take now): our game
  // counting its pickup again soon after is a second count (guard_count).
  if (source != guard_source_.end() && received_kind_ == ReceivedKind::live) {
    Guard& g = guards_[source->second];
    g.others.push_back(frames_ + 1);  // row 331: one put-back at most for this take
    while (g.others.size() > kMaxWrittenForOthers) g.others.pop_front();
  }
  if (written_for_others_.size() < kMaxWrittenForOthers) written_for_others_.push_back(key);
}

bool FlagWatcher::takes(const FlagEntry& entry) {
  const FlagKey key = key_of(entry);
  const bool one = entry.kind == protocol::FlagKind::boolean && entry.value != 0;
  if (!shared_.contains(key)) {
    if (!learn_ || !one || key.kind != FlagKeyKind::key64 || learned_ >= kMaxLearned || local_.contains(key)) {
      ++stats_.not_shared;
      return false;
    }
    ++learned_;
    ++stats_.pickups_learned;
    share_pickup(key);
    return true;
  }
  if (!one && (pickups_.contains(key) || one_way_.contains(key))) {
    ++stats_.pickup_resets;
    return false;
  }
  return true;
}

void FlagWatcher::set_role(FlagRole role) {
  role_ = role;
  if (role != FlagRole::host) table_reset_owed_ = false;  // row 669: only a host sends its save's table
  host_played_ = false;  // row 360: mid-session starts with play as this role
  if (role != FlagRole::host) {
    // Count changes no total of ours answered: their players' clients send them again to the new host (Client::on_host).
    // Kept, they went out as ours too and counted twice.
    unadded_.clear();
    after_save_.clear();
    dropped_counts_.clear();
    count_acks_.clear();
    reset_pickups_.clear();
    dropped_writes_.clear();
    give_before_save();
  }
  away_counts_.clear();
  away_load_ = false;
  holding_ = false;
  snapshot_.clear();
  held_states_.clear();
  if (role_ == FlagRole::host) {
    forget_away();
    // The host's game is the truth now: nothing waits for an answer.
    pending_.clear();
    resend_pending_ = false;
  }
}

bool FlagWatcher::listed(FlagKey key) const {
  return shared_.contains(key) || pickups_.contains(key) || local_.contains(key) || one_way_.contains(key) ||
         containers_.contains(key) || down_only_.contains(key) || up_only_.contains(key);
}

void FlagWatcher::set_loading(bool loading) {
  if (loading && !link_loading_) miss_since_ = frames_;
  link_loading_ = loading;
  if (native_forced_) return;  // a load node's load holds it (frame())
  if (loading) {
    loading_ = true;
    // Row 1716 (fix-flag-window-no-link-0144): a reader miss shorter than kReadMissFrames inside an open window's
    // settle (our Link read again) holds its own frames but does not start the settle over; one that lasts
    // kReadMissFrames is a load and does. Before, a miss every < 2 s kept one window open for the whole session.
    if (!window_ || settle_left_ == 0 || frames_ - miss_since_ >= kReadMissFrames) settle_left_ = kSettleFrames;
  } else {
    loading_ = false;
  }
}

void FlagWatcher::note_group(const FlagEntry& value, const FlagEntry* before) {
  const FlagKey key = key_of(value);
  group_[key] = value;
  if (const auto held = held_back_.find(key); held != held_back_.end()) held->second = value;  // a newer one came
  if (before != nullptr && *before != value) {
    group_before_[key] = *before;
  } else {
    group_before_.erase(key);
  }
}

void FlagWatcher::reset() {
  queue_.clear();
  // A join's snapshot still to come (join_ack_waiting_) and no rejoin: our game never had this room's values.
  rejoining_ = room_ != 0 && !last_.empty() && !run_ && (!join_ack_waiting_ || same_room_);
  same_room_ = false;
  kept_.clear();
  if (role_ == FlagRole::host) was_host_ = true;
  for (const auto& [key, entry] : group_) {
    if (entry.kind == protocol::FlagKind::int32) away_floor_[key] = static_cast<std::int32_t>(as_int(entry.value));
  }
  for (const auto& [key, hold] : reset_holds_) {
    std::int32_t& floor = away_floor_.try_emplace(key, hold.high).first->second;
    floor = (std::max)(floor, static_cast<std::int32_t>(hold.high));
  }
  // design-progress-loss-0152 phase 3: other players' count changes our game has not added were not acked: their games
  // send them again. Kept as well, they were added twice.
  unadded_.clear();
  after_save_.clear();
  dropped_counts_.clear();
  count_acks_.clear();
  away_ = {};  // a reconnect: its join snapshot is whole (set_run keeps it over its own reset)
  reset_holds_.clear();  // rows 136/137: the old session's host's save
  window_lowered_.clear();
  cap_holds_.clear();    // row 181: the old session's caps
  // Row 140: what was left to the game was the old session's group's.
  game_owned_.clear();
  put_back_.clear();
  hud_given_.clear();
  owed_.clear();
  owed_due_ = false;
  // Another session, or the same server started again: what the group had
  // comes again with the next snapshot.
  group_.clear();
  group_before_.clear();
  group_known_ = false;
  holding_ = false;
  snapshot_.clear();
  held_states_.clear();
  origin_.clear();
  received_.clear();
  // Guards: what others took and our unmatched sources belong to the old
  // session. A held gain stays held, so it is still sent or put back.
  for (auto& [key, g] : guards_) {
    g.credit = 0;
    g.others.clear();
    g.other_credit = 0;
    g.put_back = 0;
  }
  for (RewardGuard& g : reward_guards_) {  // row 272: a reward given now belongs to the old session
    g.events.clear();
  }
  raced_.clear();
  host_played_ = false;  // row 360: another session; its first save load is the host's to decide
  resend_pending_ = role_ == FlagRole::player && !pending_.empty();
  // design-reset-fence-seq-0144 phase 2: the number our game had goes back first (frame()), so the server judges the
  // resent pending changes by it: one on a key a host load set while we were away is refused and answered. An ack
  // still owed is in it (load_). The join's own number is acked after the snapshot (join_snapshot_done).
  ack_owed_ = false;
  join_ack_waiting_ = false;
  claim_owed_ = role_ == FlagRole::player && room_ != 0;
  claim_room_ = room_;
  claim_load_ = load_;
  check_offline_ = true;  // the title seen meanwhile (set_title) is looked at by the next frame()
  join_counts_ = role_ == FlagRole::player && !last_.empty();
  join_new_room_ = false;
  join_since_ = frames_;
  if (role_ == FlagRole::host) {
    std::erase_if(unsure_, [this](const auto& u) { return frames_ - u.second.at > kUnsureFrames; });
    unsure_due_ = !unsure_.empty();
  }
}

void FlagWatcher::hold_before_save(FlagStore& store) {
  for (const auto& [key, entry] : std::exchange(unwritten_, {})) {
    if (!store.is_count(key)) held_back_.insert_or_assign(key, entry);
    before_save_.insert_or_assign(key, std::pair{entry, unwritten_exact_.contains(key)});
  }
  unwritten_exact_.clear();
}

void FlagWatcher::drop_before_save(FlagStore& store) {
  // The old signs (the emulator) do not say when the save was in: all that waits, as the counts (H2).
  if (!native_loads_) hold_before_save(store);
  std::erase_if(before_save_, [this](const auto& held) {
    const FlagKey& key = held.first;
    if (one_way_.contains(key) || !shared_.contains(key)) return false;  // a room's own state: no save decides it
    dropped_writes_.insert(key);
    if (pickups_.contains(key)) reset_pickups_.insert(key);  // the whole table names its 0 too
    ++stats_.writes_dropped;
    return true;
  });
}

void FlagWatcher::give_before_save() {
  for (const auto& [key, held] : std::exchange(before_save_, {})) {
    if (!unwritten_.try_emplace(key, held.first).second) continue;  // a newer one waits
    if (held.second) unwritten_exact_.insert(key);
  }
}

void FlagWatcher::set_run(bool on) {
  if (on == run_) return;
  run_ = on;
  give_before_save();  // (a run's start: kept with what waits; its end clears it)
  if (on) {
    fold_live();  // a run again before the record was given: what came live since home is newer than its old values
    // design-progress-loss-0152 phase 2 (H3): what the group has and our game had not taken yet (a held or full flag, a
    // load) is the story save's: kept with the record. frame() cleared it in the run, and a key was lost.
    for (Table* waiting : {&unadded_, &after_save_, &dropped_counts_}) sum_into(away_.deltas, *waiting);
    for (const auto& [key, entry] : std::exchange(unwritten_, {})) {
      if (unwritten_exact_.contains(key) || away_.exact.contains(key)) {
        away_.states.erase(key);
        away_.exact[key] = entry;
      } else {
        away_.states[key] = entry;
      }
    }
    unwritten_exact_.clear();
    return;
  }
  // Back from a run: the story save is in again. What was held for the run's time is dropped, and what the game
  // has now is the new baseline (last_ empty: the next read takes it, sends nothing). What others stated meanwhile
  // (away_) is kept over the reset and given once the baseline is read (frame()). A snapshot still in parts never
  // finished: dropped, as a held one would be.
  Away away = std::move(away_);
  std::vector<protocol::FlagDeltaAck> acks = std::move(count_acks_);  // (of the counts in it: no reconnect)
  // fix-unsure-run-arm-0153: coming home is no lost link, so it neither arms nor ages what we stated as host. A link
  // lost in the run did (the Session's reset()): still due for the record's snapshot or states.
  std::map<FlagKey, Unsure> unsure = std::exchange(unsure_, {});
  const bool unsure_due = unsure_due_;
  reset();
  unsure_ = std::move(unsure);
  unsure_due_ = unsure_due;
  away_ = std::move(away);
  count_acks_ = std::move(acks);
  if (away_.part_count != 0) ++stats_.bad_snapshots;
  away_.parts.clear();
  away_.next_part = 0;
  away_.part_count = 0;
  away_.due = true;
  away_.read = false;
  last_.clear();
  // fix-trial-home-count-wait-0152: no reconnect, so no join snapshot is on its way: our counts are judged from the
  // new baseline on, as a first join's (reset() saw last_ still full and began the wait). A room joined in the run
  // too: last_ is this save's own count, not the old room's.
  join_counts_ = false;
  away_counts_.clear();
  away_load_ = false;
  forget_away();
  unwritten_.clear();
  unwritten_exact_.clear();
  unadded_.clear();
  baselined_ = false;
  window_ = false;
  held_back_.clear();
  moved_ = false;
  back_keys_.clear();
  seen_ = false;
  native_loading_ = false;
  native_loaded_ = false;
  native_retry_ = false;
  native_fresh_ = false;
  native_same_play_.reset();
  window_retry_ = false;
  window_keep_ = false;
  window_new_game_ = false;
  window_same_play_.reset();
  reset_seen_ = false;
  check_offline_ = false;  // (the run's title is not an offline load)
  if (!loading_) settle_left_ = 0;  // (the run's frames counted none down: no window left over from them)
}

void FlagWatcher::keep_away(Incoming& message) {
  if (std::holds_alternative<protocol::FlagOrigin>(message) || std::holds_alternative<protocol::FlagSet>(message)) {
    ++stats_.run_dropped;  // the notice names the sender; a FLAG_SET is answered by our client (net thread)
    return;
  }
  ++stats_.run_kept;
  if (const auto* delta = std::get_if<protocol::FlagDelta>(&message)) {
    // Acked once the story save has it (frame()): a host that leaves in the run has not taken it.
    if (role_ != FlagRole::host) return;
    away_.from = delta->player_number;
    if (listed(key_of(delta->entry))) {
      Table one{{key_of(delta->entry), delta->entry}};
      sum_into(away_.deltas, one);
    }
    count_acks_.push_back({delta->player_number, delta->stream, delta->seq, delta->entry});
    return;
  }
  if (const auto* load = std::get_if<protocol::FlagLoad>(&message)) {
    away_.load = *load;
    return;
  }
  if (const auto* reset = std::get_if<protocol::FlagReset>(&message)) {
    away_.from = reset->player_number;
    away_.reset_load = (std::max)(away_.reset_load, reset->load);
    for (const auto& entry : reset->flags) {
      const FlagKey key = key_of(entry);
      if (!listed(key) || is_delta(entry)) continue;
      away_.states.erase(key);
      away_.exact[key] = entry;
    }
    return;
  }
  if (const auto* state = std::get_if<protocol::FlagState>(&message)) {
    away_.from = state->player_number;
    for (const auto& entry : state->flags) {
      const FlagKey key = key_of(entry);
      if (!listed(key)) continue;
      if (is_delta(entry)) {
        if (role_ != FlagRole::host) continue;  // a player takes totals only (apply_state)
        const auto [sum, fresh] = away_.deltas.try_emplace(key, entry);
        if (!fresh) sum->second.value = as_bits(as_int(sum->second.value) + as_int(entry.value));
        if (as_int(sum->second.value) == 0) away_.deltas.erase(sum);
      } else if (const auto exact = away_.exact.find(key); exact != away_.exact.end()) {
        exact->second = entry;  // a reset's key stays exact, with its last value
      } else {
        away_.states[key] = entry;
      }
    }
    return;
  }
  const auto& part = std::get<protocol::FlagSnapshot>(message);
  if (part.part >= part.part_count) {
    ++stats_.bad_snapshots;
    return;
  }
  if (part.part == 0) {
    if (away_.part_count != 0) ++stats_.bad_snapshots;  // the earlier one never finished
    away_.parts.clear();
    away_.next_part = 0;
    away_.part_count = part.part_count;
  } else if (part.part != away_.next_part || part.part_count != away_.part_count) {
    ++stats_.bad_snapshots;  // a part missing or out of order: dropped (handle())
    away_.parts.clear();
    away_.next_part = 0;
    away_.part_count = 0;
    return;
  }
  for (const auto& entry : part.flags) {
    if (listed(key_of(entry))) away_.parts[key_of(entry)] = entry;
  }
  if (++away_.next_part < away_.part_count) return;
  // The server's whole table (a reconnect in the run): it holds everything kept before.
  away_.snapshot = std::move(away_.parts);
  away_.parts.clear();
  away_.next_part = 0;
  away_.part_count = 0;
  away_.exact.clear();
  away_.states.clear();
  away_.deltas.clear();
  away_.reset_load = 0;
}

void FlagWatcher::fold_live() {
  // Values that came live at home before the record was given are newer than its: given as they came (idempotent).
  for (const auto& [key, entry] : away_.live) {
    if (away_.snapshot) {
      if (const auto s = away_.snapshot->find(key); s != away_.snapshot->end()) s->second = entry;
    }
    if (const auto e = away_.exact.find(key); e != away_.exact.end()) e->second = entry;
    if (const auto s = away_.states.find(key); s != away_.states.end()) s->second = entry;
  }
  away_.live.clear();
}

void FlagWatcher::give_away(std::vector<Incoming>& queue) {
  const auto list = [](const Table& t) {
    std::vector<protocol::FlagEntry> v;
    v.reserve(t.size());
    for (const auto& [key, entry] : t) v.push_back(entry);
    return v;
  };
  fold_live();
  Away a = std::move(away_);
  away_ = {};
  if (role_ == FlagRole::host) {
    // Host since a change in the run: it takes no FLAG_SNAPSHOT or FLAG_RESET (handle()); their values come as
    // the group's states, the newest last.
    Table all = a.snapshot.value_or(Table{});
    for (const auto& [key, entry] : a.exact) all.insert_or_assign(key, entry);
    for (const auto& [key, entry] : a.states) all.insert_or_assign(key, entry);
    a.states = std::move(all);
    a.snapshot.reset();
    a.exact.clear();
  } else {
    a.deltas.clear();
  }
  // In the order they came live: the join number, the snapshot, the host's save load, the later states.
  std::vector<Incoming> first;
  if (a.load) first.emplace_back(*a.load);
  if (a.snapshot) first.emplace_back(protocol::FlagSnapshot{0, 1, list(*a.snapshot)});
  if (!a.exact.empty()) first.emplace_back(protocol::FlagReset{a.from, list(a.exact), a.reset_load});
  if (!a.states.empty()) first.emplace_back(protocol::FlagState{a.from, list(a.states)});
  if (!a.deltas.empty()) first.emplace_back(protocol::FlagState{a.from, list(a.deltas)});
  ++stats_.away_given;
  stats_.away_exact = a.exact.size();
  stats_.away_counts = a.deltas.size();
  stats_.away_entries = a.states.size() + a.exact.size() + a.deltas.size() + (a.snapshot ? a.snapshot->size() : 0);
  map_drop_log().note("back from a run: " + std::to_string(stats_.away_entries) + " group changes given to the story save");
  queue.insert(queue.begin(), std::make_move_iterator(first.begin()), std::make_move_iterator(first.end()));
}

std::vector<Outgoing> FlagWatcher::frame(FlagStore& game) {
  // (a write of ours in the drop log, minimap-b.) No cause: each site that may lower a value names its own.
  const ProgressCause because(DropCause::none, "the flag watcher");
  // design-progress-loss-0152: no write below reaches the game past it.
  ProgressStore store(game, progress_, pickups_);
  using Window = ProgressDrop::Window;
  const auto note_window = [this](Window window) { progress_.set_state(role_ == FlagRole::host, window); };
  note_window(window_ ? Window::open : Window::no);
  std::vector<Outgoing> out;
  const unsigned step = ticks_.step();  // 1/60 s that passed (issue 106)
  frames_ += step;
  if (run_) {
    // design-rogue-core P1d (set_run): flags stay local in a run. A table asked for (a joiner) waits for its end.
    // rca-trial-outsider-flags-0144: what others stated is kept for the story save (away_), never written here.
    stats_.run_frames += step;
    for (auto& message : queue_) keep_away(message);
    queue_.clear();
    unwritten_.clear();
    unwritten_exact_.clear();
    unadded_.clear();
    native_loading_ = false;
    native_loaded_ = false;
    return out;
  }

  // H4: a load that began in a drop and ended as we came back in: judged before the join snapshot reads last_.
  if (away_load_ && join_counts_ && !loading_) frame_away(store, false);

  // Writes that failed before go first, so newer incoming values win. One
  // whose flag the game has changed by itself since is dropped instead: the
  // game's change is newer, and the diff below sends it.
  std::erase_if(unwritten_exact_, [this](const FlagKey& key) { return !unwritten_.contains(key); });
  // What waited for our game as a save came in was the game's it replaces: not written until the load is judged.
  if (native_loaded_ && role_ == FlagRole::host) hold_before_save(store);
  const Table retry = unwritten_;
  for (const auto& [key, entry] : retry) {
    // A count total is written on top of the game's own change (write()),
    // so it is never dropped for one.
    if (const auto known = last_.find(key); known != last_.end() && !store.is_count(key)) {
      std::optional<FlagEntry> now = store.read(key);
      if (now) {
        now->key = key;
        // In a load the change may be the save's, not play: the put-back still needs the group's value (also when it is
        // the higher and waits on: the diff would take last_, the load's 0, over it). The load nodes' own signs too:
        // the table is cleared before the window opens, further down in this frame.
        if (*now != known->second && (window_ || settling() || native_loading_ || native_loaded_)) {
          held_back_.insert_or_assign(key, entry);
        }
        if (*now != known->second && !held_is_higher(store, entry, *now)) {
          unwritten_.erase(key);
          continue;
        }
      }
    }
    const ProgressCause again(progress_.waited(key));  // the reason it was first written for
    if (unwritten_exact_.contains(key)) {
      write_exact(store, entry);
    } else {
      if (role_ == FlagRole::player && window_ && moved_ && store.is_count(key)) {
        // A save load since the total was refused: what our game's count did is the load's, not play (as in
        // apply_snapshot).
        if (std::optional<FlagEntry> now = store.read(key); now && now->kind == protocol::FlagKind::int32) {
          now->key = key;
          last_[key] = *now;
        }
      }
      write(store, entry);
    }
  }
  const bool counts_waited = counts_wait();
  if (!counts_waited) add_waited(store, std::exchange(unadded_, {}));
  // Another save came in after the one these were made in (two loads in one window): they went with that game.
  if (native_loaded_) sum_into(unadded_, after_save_);

  Table answers;  // host: FLAG_STATE entries answering a FLAG_SET
  auto queue = std::move(queue_);
  queue_.clear();
  // rca-trial-outsider-flags-0144: home from a run, the baseline read (the frame before) and no load window, settle
  // frames or held snapshot: what others stated meanwhile goes first, as it would have come live.
  if (away_.due && away_.read && !window_ && !settling() && !holding_ && !native_loading_ && !native_loaded_) {
    give_away(queue);
  } else if (away_.due) {
    // Not given yet (the baseline frame, a load window or held snapshot): what comes live now is newer than the
    // record; given after it, the record's older value (a count total, an exact key) would turn it back.
    for (const auto& message : queue) {
      const std::vector<protocol::FlagEntry>* flags = nullptr;
      if (const auto* s = std::get_if<protocol::FlagState>(&message)) flags = &s->flags;
      if (const auto* rs = std::get_if<protocol::FlagReset>(&message)) flags = &rs->flags;
      if (flags == nullptr) continue;
      for (const auto& entry : *flags) {
        if (!is_delta(entry) && listed(key_of(entry))) away_.live[key_of(entry)] = entry;
      }
    }
  }
  if (!before_save_.empty()) {
    // Said again since the save came in: the newer one is judged as any value of the save's game.
    for (const auto& message : queue) {
      const std::vector<FlagEntry>* flags = nullptr;
      if (const auto* set = std::get_if<protocol::FlagSet>(&message)) flags = &set->flags;
      if (const auto* s = std::get_if<protocol::FlagState>(&message)) flags = &s->flags;
      if (flags == nullptr) continue;
      for (const auto& entry : *flags) before_save_.erase(key_of(entry));
    }
  }
  for (auto& message : queue) handle(store, message, answers);
  if (holding_) {
    stats_.holding_frames += step;
    if (frames_ - holding_since_ > kHoldMaxFrames) {
      // Rows 106/107: the snapshot's last part never came. Held, this game
      // would send none of its changes and write none of the group's for as
      // long as the connection lasts; dropped, play goes on (the hook says so
      // and points at Resync from host for the host's values).
      ++stats_.hold_timeouts;
      hold_timed_out_ = true;
      drop_snapshot(store);
    }
  }

  if (rejoining_ && !join_counts_ && !holding_ && frames_ - join_since_ > kHoldMaxFrames) forget_away();
  if (unsure_due_ && !holding_ && frames_ - join_since_ > kHoldMaxFrames) unsure_due_ = false;
  // No snapshot came (a host change on the way in): our counts are judged again.
  if (join_counts_ && (role_ != FlagRole::player || (!holding_ && frames_ - join_since_ > kHoldMaxFrames))) {
    join_counts_done(store);
  }

  std::vector<Outgoing> resets;
  if (std::exchange(check_offline_, false) && !loading_ && title_seen_ && role_ == FlagRole::player &&
      !window_ && !last_.empty()) {
    // A connection's first frame, Link in the game, and the title was up
    // while we were not connected (set_title): our game may have loaded
    // another save meanwhile, which no load window saw (frame() does not run
    // then). What it changed since our last frame goes back to that (the
    // group's then), as a guest's save load does: it is never sent as our
    // progress (player report #96). With no Link now the load window below
    // takes the title instead.
    ++stats_.offline_loads;
    moved_ = true;
    note_window(Window::ending);
    end_window(store, resets);
    note_window(Window::no);
    moved_ = false;
  }
  // The game's own load nodes (set_native_loads): from a start until the save is in, the game is loading.
  if (native_loading_ && frames_ - native_since_ > kNativeLoadMaxFrames) {
    native_loading_ = false;
    ++stats_.native_timeouts;
  }
  if (title_load_due_ && !title_up_ && frames_ - title_left_at_ > kNativeLoadMaxFrames) title_load_due_ = false;
  // The title is gone and the file's load has not started yet: the flags are being cleared for it (set_title).
  const bool title_load = native_loads_ && title_load_due_ && !title_up_;
  if (native_loading_ || native_loaded_ || title_load) {
    // Loading whatever Link does (set_loading's own value is kept for after it).
    native_forced_ = true;
    loading_ = true;
    settle_left_ = kSettleFrames;
  } else if (std::exchange(native_forced_, false)) {
    const bool link = link_loading_;
    set_loading(link);
  }
  if (settling() && !window_) {
    window_ = true;
    note_window(Window::open);
    // Row 140: a room or scene load (also the game's own load nodes) reads the game's own copies in again (the HUD
    // screen's floors): a value left to the game may take a put-back again (owed_, when the window ends).
    game_owned_.clear();
    put_back_.clear();
    hud_given_.clear();  // row 183: the load reads the HUD's copy in again
    window_since_ = frames_;
    window_held_at_ = frames_;
    window_held_by_ = WindowHold::none;
    window_held_frames_ = 0;
    window_stretches_ = 0;
    old_counted_ = false;
    window_retry_ = false;
    window_keep_ = false;
    keep_decided_ = false;
    window_new_game_ = false;
    window_same_play_.reset();
    moved_ = false;
    window_title_ = false;
    back_keys_.clear();
    no_scene_frames_ = 0;
  } else if (!settling() && window_) {
    window_ = false;
    // Rows 136/137: the game made Link (and its other live copies) again from the flags in this window. Only the
    // holds that began before the window did (row 238: a hold made inside it, by a reconnect's snapshot or a reset
    // that came mid-window, is for a value Link was not made from).
    std::erase_if(reset_holds_, [this](const auto& h) { return h.second.made_at < window_since_; });
    std::erase_if(cap_holds_, [this](const auto& h) { return h.second.made_at < window_since_; });  // row 181
    // Row 140: a save load (moved_) is another save: its floors are not owed the old one's.
    if (moved_) {
      owed_.clear();
    } else {
      owed_due_ = !owed_.empty();
    }
    note_window(Window::ending);
    if (moved_ && role_ == FlagRole::host && !window_retry_ && !window_keep_) {
      // H2: our save decides. What came before it goes with the game it replaced; what came after it is in the save's
      // game, before its values go out.
      sum_into(dropped_counts_, unadded_);
      add_waited(store, std::exchange(after_save_, {}));
      drop_before_save(store);
    }
    give_before_save();
    end_window(store, resets);
    held_back_.clear();
    // What add_waited() put in above is in last_ and in the FLAG_RESET now: no part of a guarded count's next change.
    if (moved_) added_.clear();
    note_window(Window::no);
  }
  // Row 645: what holds this window's changes, for the hook's long-window line (window_held_for / window_held_by).
  if (window_ && loading_) {
    window_held_at_ = frames_;
    window_held_by_ = window_hold();
    window_held_frames_ += step;  // row 1716: the frames that truly held our changes, and in how many stretches
    if (!frame_loading_) ++window_stretches_;
  }
  frame_loading_ = loading_;
  // Out of every load window with Link: what last_ holds from here is a save's (world-fails-0115).
  if (!window_ && !settling()) {
    played_ = true;
    if (role_ == FlagRole::host) host_played_ = true;
  }
  if (window_ && loading_ && !scene_readable_) no_scene_frames_ += static_cast<int>(step);
  if (window_) stats_.window_frames += step;
  if (window_ && title_seen_) window_title_ = true;
  see_save_load();
  if (std::exchange(native_loaded_, false)) {
    // The save is in: the save load, said by the game itself (the window is open: set_loading above).
    native_loading_ = false;
    ++stats_.native_loads;
    window_new_game_ = std::exchange(native_fresh_, false);
    window_same_play_ = std::exchange(native_same_play_, std::nullopt);
    if (std::exchange(native_retry_, false)) {
      window_retry_ = true;
      ++stats_.retry_loads;
    }
    if (window_ && !moved_) {
      moved_ = true;
      seen_ = true;
      seen_flags_ = static_cast<int>(back_keys_.size());
      seen_frames_ = no_scene_frames_;
    }
  }
  if (window_ && moved_) decide_keep(store);  // the save is in: before diff() puts anything back
  if (counts_waited && !counts_wait()) {
    // H2: the load is over and the group's counts are back in our game: what came meanwhile is added on top, before
    // diff() states the totals.
    sum_into(unadded_, after_save_);
    add_waited(store, std::exchange(unadded_, {}));
  }
  title_seen_ = title_up_;  // taken: what comes before the next frame() counts again

  Table changes;
  Table resend;  // made from the game before this connection's load numbers: goes out before any ack
  if (!holding_) {
    if (resend_pending_) {
      resend = pending_;
      resend_pending_ = false;
    }
    judge_rewards();  // row 272: what other players' writes of this frame gave, before our own changes
    diff(store, changes);
    // What we gained in the drop: judged by the number our game had, as a resent change is. An old host has none.
    for (const auto& [key, entry] : std::exchange(kept_, {})) {
      (was_host_ ? changes : resend).try_emplace(key, entry);
    }
    if (!rejoining_) was_host_ = false;
    if (away_.due) away_.read = true;  // the story save's baseline (last_ was empty: nothing sent)
    age_reset_holds(store, static_cast<std::uint32_t>(step));
    age_cap_holds(store, static_cast<std::uint32_t>(step));
    // Row 140: after this pass, so its own read of the key does not see a write still on its way (Hookshot's setter).
    if (!loading_ && std::exchange(owed_due_, false)) put_owed(store);
  }
  if (!loading_ && settle_left_ > 0) settle_left_ -= (std::min)(settle_left_, static_cast<int>(step));
  restate_.clear();
  added_.clear();
  Table own_counts = std::exchange(own_counts_, {});  // host: our game's own count changes of this frame
  stats_.pending_now = pending_.size();

  if (role_ == FlagRole::player) {
    // design-reset-fence-seq-0144: the FLAG_RESETs handled this frame (above, before the diff) were applied, so every
    // change from here on is made from the game with them: their number goes back to the server FIRST, on the same
    // channel as the FLAG_SET below. One ack for all parts of the frame, with the highest number.
    // Phase 2 order (a reconnect): the claim of the number we had, the resent pending changes (made before the
    // load), the ack (a reset's, or the join's once its snapshot is in), then the diff's changes (made after it).
    // No ack while a join snapshot is held: the resend waits for the hold too, and must not follow an ack.
    if (std::exchange(claim_owed_, false)) {
      push(out, protocol::FlagLoad{claim_room_, claim_load_});
      ++stats_.load_claims_sent;
    }
    if (!holding_ && std::exchange(ack_owed_, false)) {
      push_list<protocol::FlagSet>(out, resend, stats_.entries_unsent);
      push(out, protocol::FlagLoad{room_, load_});
      ++stats_.load_acks_sent;
      push_list<protocol::FlagSet>(out, changes, stats_.entries_unsent);
    } else {
      for (auto& [key, entry] : changes) resend.insert_or_assign(key, entry);  // as before: one list, the diff's last
      push_list<protocol::FlagSet>(out, resend, stats_.entries_unsent);
    }
  } else {
    // Our own count changes first: the totals below have them (diff()).
    push_list<protocol::FlagSet>(out, own_counts, stats_.entries_unsent);
    // Answers already updated last_, so the two never hold the same flag.
    answers.merge(changes);
    ack_counts(store, answers, out);  // before the totals: a player's game adds what it is still owed to a total
    push_list<protocol::FlagState>(out, answers, stats_.entries_unsent);
    out.insert(out.end(), resets.begin(), resets.end());
    if (snapshot_requested_ && (window_ || away_.due)) {  // (also until the away record is in: it holds them)
      // The title screen, a save loading or a door: no save's table to send yet (request_snapshot). end_window
      // sends it after a save load, the next frame out of the window otherwise.
      if (!std::exchange(table_waiting_, true)) ++stats_.table_waits;
    } else if (table_reset_owed_) {
      send_table_reset(store, out, /*again=*/true);  // row 669: the refused save load's FLAG_RESET
    } else if (snapshot_requested_) {
      send_snapshot(store, out);
      snapshot_requested_ = false;
      table_waiting_ = false;
    }
  }
  return out;
}

void FlagWatcher::handle(FlagStore& store, Incoming& message, Table& answers) {
  if (auto* origin = std::get_if<protocol::FlagOrigin>(&message)) {
    // An asker whose answer never came (a send failed) is not kept past its
    // frames, so it never names a later change to the same flag.
    std::erase_if(origin_, [&](const auto& o) { return frames_ - o.second.second > kOriginFrames; });
    if (origin_.size() > 4 * kMaxReceived) origin_.clear();
    for (const auto& entry : origin->flags) origin_[key_of(entry)] = {origin->player_number, frames_};
    return;
  }
  if (auto* delta = std::get_if<protocol::FlagDelta>(&message)) {
    if (role_ != FlagRole::host) {
      ++stats_.ignored_messages;
      return;
    }
    ++stats_.entries_in;
    from_ = delta->player_number;
    received_kind_ = ReceivedKind::live;
    recording_ = true;
    apply_state(store, {delta->entry});
    recording_ = false;
    count_acks_.push_back({delta->player_number, delta->stream, delta->seq, delta->entry});
    return;
  }
  if (auto* set = std::get_if<protocol::FlagSet>(&message)) {
    if (role_ != FlagRole::host) {
      ++stats_.ignored_messages;
      return;
    }
    stats_.entries_in += set->flags.size();
    from_ = set->player_number;
    received_kind_ = ReceivedKind::live;
    recording_ = true;
    answer_set(store, *set, answers);
    recording_ = false;
    return;
  }
  if (auto* reset = std::get_if<protocol::FlagReset>(&message)) {
    if (role_ != FlagRole::player) {
      ++stats_.ignored_messages;
      return;
    }
    stats_.entries_in += reset->flags.size();
    from_ = reset->player_number;
    received_kind_ = ReceivedKind::reset;
    recording_ = true;
    map_drop_log().note("FLAG_RESET from the host (its save load), " + std::to_string(reset->flags.size()) + " flags");
    const ProgressCause because(
        ProgressCause::Why{DropCause::host_load, reset->load, reset->player_number, "the host's save load"});
    if (const std::string counts = counts_change_text(store, reset->flags); !counts.empty()) {
      progress_.say("counts: the host's save load " + std::to_string(reset->load) + " sets " + counts);
    }
    apply_reset(store, reset->flags);
    recording_ = false;
    reset_seen_ = true;
    load_ = (std::max)(load_, reset->load);
    ack_owed_ = true;
    return;
  }
  if (auto* load = std::get_if<protocol::FlagLoad>(&message)) {
    // The server's join number is our snapshot's. Another room (a server started again) counts its loads from 0, so
    // a number of the old room's would be above everything it has given and every ack refused until the 10 s bound:
    // start that room at 0; the join number is ours once its snapshot is in (join_snapshot_done). Not before: a drop
    // while the snapshot is held would else claim loads our game never had. The same room (a rejoin) keeps ours
    // (phase 2 claims with it; it is never above the server's).
    if (load->room != room_) {
      load_ = 0;
      unsure_.clear();  // another room: its host decides
      unsure_due_ = false;
      forget_away();
    } else {
      same_room_ = rejoining_;
    }
    if (join_counts_ && room_ != 0 && load->room != room_) {
      // Hosted again: the count changes the old room still owed us or we owed it are not this room's.
      join_new_room_ = true;
      unadded_.clear();
      std::erase_if(unwritten_, [&store](const auto& u) { return store.is_count(u.first); });
    }
    room_ = load->room;
    // Phase 2: the server's join number; our game has those loads once the snapshot after it is in.
    if (role_ == FlagRole::player) {
      join_ack_waiting_ = true;
      join_load_ = load->load;
    }
    return;
  }
  if (auto* state = std::get_if<protocol::FlagState>(&message)) {
    stats_.entries_in += state->flags.size();
    if (holding_ && held_states_.size() >= kHeldStatesMax) {
      // Rows 106/107: no snapshot takes this long; play goes on without it.
      ++stats_.hold_timeouts;
      hold_timed_out_ = true;
      drop_snapshot(store);
    }
    if (holding_) {
      held_states_.push_back(std::move(*state));
    } else {
      from_ = state->player_number;
      received_kind_ = ReceivedKind::live;
      recording_ = true;
      apply_state(store, state->flags);
      recording_ = false;
    }
    return;
  }
  if (role_ != FlagRole::player) {
    ++stats_.ignored_messages;
    return;
  }

  auto& part = std::get<protocol::FlagSnapshot>(message);
  stats_.entries_in += part.flags.size();
  if (part.part >= part.part_count) {
    ++stats_.bad_snapshots;
    return;
  }
  if (part.part == 0) {
    if (holding_) ++stats_.bad_snapshots;  // the earlier one never finished
    holding_ = true;
    holding_since_ = frames_;
    snapshot_.clear();
    snapshot_next_part_ = 0;
    snapshot_part_count_ = part.part_count;
  } else if (!holding_ || part.part != snapshot_next_part_ ||
             part.part_count != snapshot_part_count_) {
    // A part missing or out of order: drop the snapshot, stop holding the
    // game, and apply what came after it.
    drop_snapshot(store);
    return;
  }
  for (const auto& entry : part.flags) snapshot_[key_of(entry)] = entry;
  ++snapshot_next_part_;
  if (snapshot_next_part_ == snapshot_part_count_) {
    from_ = 0;
    received_kind_ = ReceivedKind::join;
    recording_ = true;
    apply_snapshot(store);
    recording_ = false;
  }
}

void FlagWatcher::apply_state(FlagStore& store, const std::vector<FlagEntry>& flags) {
  for (const auto& entry : flags) {
    const FlagKey key = key_of(entry);
    // Host again: the server's value where our table differs (on_flag_snapshot).
    if (role_ == FlagRole::host && keep_unsure(store, entry)) continue;
    if (!takes(entry)) {
      // A 0 for a one-way key (a room's switch, an opened chest) our game still holds, answering a change of ours
      // still pending (the server's answer to one refused just after the host's save load, report 138 (4)): never
      // written, so ours stays; seen as the group's value, so the next diff sends ours again and it goes through once
      // the server's fence is over. Kept pending, nothing sent it again: the games stayed apart.
      if (role_ == FlagRole::player && entry.kind == protocol::FlagKind::boolean && shared_.contains(key) &&
          pending_.contains(key)) {
        const std::optional<FlagEntry> now = store.read(key);
        if (now && now->value != 0) {
          pending_.erase(key);
          last_[key] = entry;
        }
      }
      continue;
    }
    if (is_delta(entry)) {
      // A player's count change, handed over by the host's client: the host
      // adds it, and diff() sends the total. A player takes totals only.
      if (role_ == FlagRole::host) {
        const std::uint8_t sender = from_;
        take_origin(key);
        const ProgressCause because(ProgressCause::Why{DropCause::spend, 0, from_, "another player's game, in play"});
        if (counts_wait()) {
          wait_count(entry);
        } else {
          add(store, entry);
        }
        from_ = sender;
      } else {
        ++stats_.ignored_messages;
      }
      continue;
    }
    // This is the host's answer: it wins over the local change.
    pending_.erase(key);
    // Who made it: the asker FLAG_ORIGIN named, else the sender.
    const std::uint8_t sender = from_;
    take_origin(key);
    const ProgressCause because(ProgressCause::Why{DropCause::group, 0, from_, "the group's value"});
    write(store, entry);
    from_ = sender;
  }
}

void FlagWatcher::take_origin(const FlagKey& key) {
  const auto o = origin_.find(key);
  if (o == origin_.end()) return;
  if (frames_ - o->second.second <= kOriginFrames) from_ = o->second.first;
  origin_.erase(o);
}

void FlagWatcher::hold_lowered(const FlagKey& key, std::int32_t low, std::int32_t had) {
  ResetHold h{low, had};
  h.made_at = frames_;
  // Row 238: MaxLife's live copy (Link's Life component) is lowered by the object walk: wait for its word.
  h.awaiting_walk = key.kind == protocol::FlagKeyKind::named && key.hash == kMaxLifeHash;
  reset_holds_[key] = h;
}

void FlagWatcher::apply_reset(FlagStore& store, const std::vector<FlagEntry>& flags) {
  if (!flags.empty()) group_known_ = true;
  for (const auto& entry : flags) {
    const FlagKey key = key_of(entry);
    if (!shared_.contains(key) || is_delta(entry)) continue;  // no one-way rule here
    pending_.erase(key);  // the host's save wins over a change of ours
    kept_.erase(key);
    // Rows 136/137: what our game had before, for a max-rule int the save lowers (ResetHold).
    const std::optional<FlagEntry> had = entry.kind == protocol::FlagKind::int32 && store.is_max(key)
                                             ? store.read(key)
                                             : std::nullopt;
    const bool written = write_exact(store, entry);
    if (written) ++stats_.reset_applied;
    // Also when the write waits (unwritten_exact_, row 159): the lowered value lands later, and our game's write-back
    // of its higher one after that is still not progress.
    if (written || unwritten_.contains(key)) {
      if (had && had->kind == protocol::FlagKind::int32 && as_int(had->value) > as_int(entry.value)) {
        hold_lowered(key, static_cast<std::int32_t>(as_int(entry.value)), static_cast<std::int32_t>(as_int(had->value)));
      } else if (had) {
        reset_holds_.erase(key);
      }
    }
  }
}

void FlagWatcher::note_write_failure(FlagStore& store, const FlagKey& key, const char* site, bool hold_applies) {
  // Waiting on purpose, not a failure (FlagStats::held_retries): the store holds the key (HoldFlagStore), or the
  // game's queue has no room for it now (busy, issue 175); the same pair answer_set() keeps for later. A hold
  // applies only where it refuses the write: write_exact() lets a held key's 0 through (hold_applies false,
  // FlagStore::holds_exact), so a refused 0 there is the game's own refusal and stays a write failure.
  // Row 1180: the game's table is not in now (a boot, a load): the write waits for it, as for busy().
  if (store.busy(key) || (hold_applies && store.holds(key)) || store.known(key) == FlagStore::Known::not_yet) {
    ++stats_.held_retries;
    return;
  }
  ++stats_.write_failures;
  auto it = write_failure_keys_.find(key);
  if (it == write_failure_keys_.end()) {
    if (write_failure_keys_.size() >= kWriteFailureKeys) return;
    it = write_failure_keys_.emplace(key, 0).first;
  }
  // Row 140: a key failing kFailureSayAt times is said once (key, site), for the log.
  if (++it->second == kFailureSayAt) keeps_failing_.push_back({key, site, it->second, store.refusal()});
  if (it->second > stats_.top_write_failure_count || stats_.top_write_failure == key) {
    stats_.top_write_failure = key;
    stats_.top_write_failure_count = it->second;
    stats_.top_write_failure_site = site;
    stats_.top_write_failure_why = store.refusal();
  }
}

bool FlagWatcher::park_unknown(FlagStore& store, const FlagEntry& entry, bool exact) {
  // Row 1180 (fix-pickup-key-write-loop-0144): a value our game's table has no flag for (a 64-bit key its list never
  // had: report 1180's placed heart, refused 161 times in a row at 60 tries a second) can never land; tried each
  // frame it only filled the failure counts and the log. Parked instead; a load window's end tries it once more
  // (unpark_unknown). The group's value stays the group's (group_ is not touched), and nothing is sent.
  const FlagKey key = key_of(entry);
  if (store.known(key) != FlagStore::Known::no) return false;
  ++stats_.unknown_refused;
  unwritten_.erase(key);
  unwritten_exact_.erase(key);
  if (unknown_.size() < kMaxUnknown || unknown_.contains(key)) unknown_[key] = {entry, exact};
  if (unknown_said_.size() < kMaxUnknown && unknown_said_.insert(key).second) unknown_new_.push_back(key);
  return true;
}

std::string FlagWatcher::counts_text(FlagStore& store, const Table* table) const {
  std::string text;
  const auto add = [&text](const FlagKey& key, const FlagEntry& e) {
    if (e.kind != protocol::FlagKind::int32 || e.value == 0) return;
    text += (text.empty() ? "" : ", ") + progress_name(key) + " " + std::to_string(as_int(e.value));
  };
  for (const FlagKey& key : shared_.keys()) {
    if (!store.is_count(key)) continue;
    if (table == nullptr) {
      if (const std::optional<FlagEntry> now = store.read(key)) add(key, *now);
    } else if (const auto it = table->find(key); it != table->end()) {
      add(key, it->second);
    }
  }
  return text.empty() ? "no counts" : text;
}

std::string FlagWatcher::counts_change_text(FlagStore& store, const std::vector<FlagEntry>& flags) const {
  std::string text;
  for (const FlagEntry& e : flags) {
    const FlagKey key = key_of(e);
    if (e.kind != protocol::FlagKind::int32 || !store.is_count(key)) continue;
    const std::optional<FlagEntry> now = store.read(key);
    if (now && now->value == 0 && e.value == 0) continue;
    text += (text.empty() ? "" : ", ") + progress_name(key) + " " +
            (now ? std::to_string(as_int(now->value)) : std::string("?")) + " -> " + std::to_string(as_int(e.value));
  }
  return text;
}

void FlagWatcher::unpark_unknown() {
  // A load may bring another table (another save, a mod's list served since): each parked value is tried once
  // more on the next frame (frame()'s retry), and parked again if the game still has no such flag.
  for (const auto& [key, value] : unknown_) {
    if (unwritten_.contains(key)) continue;  // a newer value came meanwhile
    unwritten_[key] = value.first;
    if (value.second) unwritten_exact_.insert(key);
  }
  unknown_.clear();
}

void FlagWatcher::say_gain(const FlagKey& key, std::int64_t had, std::int64_t now, std::uint8_t player) {
  if (now <= had) return;  // down: the drop's own line
  progress_.note("counts: " + (player == 0 ? std::string("our game") : "player " + std::to_string(player)) + " got " +
                 progress_name(key) + " " + std::to_string(had) + " -> " + std::to_string(now));
}

void FlagWatcher::put_back_later(FlagStore& store, FlagKey key, const FlagEntry& value) {
  // fix-rehost-small-keys-0152: a load window's end could not put the group's value back (the store holds the key, or
  // has no room). Left there, last_ was the group's and our game had the save's: the next diff sent the save's value
  // (a count: the difference, so the group lost the keys our save did not have). It waits in unwritten_ instead, and
  // what our game has now is seen.
  // Not for a flag the game takes no write of at all (a player's own item): that one is not the group's to put back.
  if (!store.is_count(key) && !store.busy(key) && !store.holds(key)) return;
  std::optional<FlagEntry> now = store.read(key);
  if (!now) return;
  now->key = key;
  unwritten_[key] = value;
  if (store.is_count(key)) {
    unwritten_exact_.erase(key);  // a total: a key used meanwhile is kept on top of it (write())
  } else {
    unwritten_exact_.insert(key);
  }
  last_[key] = *now;
}

void FlagWatcher::join_counts_done(FlagStore& store) {
  if (std::exchange(join_new_room_, false)) {
    for (const FlagKey key : shared_.keys()) {
      if (!store.is_count(key) || snapshot_.contains(key)) continue;  // (in the snapshot: taken as it is there)
      if (std::optional<FlagEntry> now = store.read(key)) {
        now->key = key;
        last_[key] = *now;
      }
    }
  }
  join_counts_ = false;
  away_counts_.clear();
  away_load_ = false;
  forget_away();
}

bool FlagWatcher::write_exact(FlagStore& store, const FlagEntry& entry) {
  const FlagKey key = key_of(entry);
  if (keeps_own(store, entry)) {
    unwritten_.erase(key);
    last_[key] = entry;  // the next diff sends our own value
    return false;
  }
  note_for_others(store, entry);
  const auto seen = last_.find(key);
  const std::optional<FlagEntry> before =
      seen != last_.end() ? std::optional<FlagEntry>(seen->second) : std::nullopt;
  if (!store.write_exact(entry)) {
    if (park_unknown(store, entry, true)) {
      if (!written_for_others_.empty() && written_for_others_.back() == key) written_for_others_.pop_back();
      return false;
    }
    const bool held = store.holds_exact(entry);
    note_write_failure(store, key, "write_exact", held);
    unwritten_[key] = entry;
    unwritten_exact_.insert(key);
    if (store.busy(key) || held) note_waiting(store, entry);
    if (!written_for_others_.empty() && written_for_others_.back() == key) {
      written_for_others_.pop_back();
    }
    return false;
  }
  ++stats_.applied;
  unwritten_.erase(key);
  if (!store.is_count(key)) note_group(entry, nullptr);
  last_[key] = entry;
  if (before) note_received(key, *before, entry);
  return true;
}

void FlagWatcher::note_waiting(FlagStore& store, const FlagEntry& entry) {
  // Row 275: a host's save (FLAG_RESET) or join snapshot value the store holds or has no room for yet (HoldFlagStore:
  // the Deku Scrub talk hold, a shop's sale, a gift; issue 175's full queue). It waits in unwritten_ and lands when
  // the hold ends. Two things must know it meanwhile, as the diff's own hold sites do (it->second = *now there):
  // - group_: the group's value, so a later load of ours in this window puts this one back (not an older one);
  // - last_: what our game has now. Left at the title screen's value, our save's own value (loaded before the host's
  //   came) looked like our game's newer change: the retry dropped the waiting value, and end_window wrote the title's
  //   0 back as 'the group's value from before the load' (six Deku Tree flags 1 on the host, 0 on the guest).
  const FlagKey key = key_of(entry);
  if (!store.is_count(key)) note_group(entry, nullptr);
  std::optional<FlagEntry> now = store.read(key);
  if (!now) return;
  now->key = key;
  last_[key] = *now;
}

void FlagWatcher::see_save_load() {
  if (!window_ || !loading_ || moved_) return;
  const bool flags_back = static_cast<int>(back_keys_.size()) >= kSaveLoadMin && no_scene_frames_ >= kTitleFrames;
  // A load through Hookshot's title menu (set_title) is a save load even when
  // its save only goes forward of the group's (player report #96: a guest's
  // own richer save), and for the host too (forest-temple-a: a host's load
  // mid-session through the title was never seen, so no FLAG_RESET went out
  // and the old save's maps and floors were put into the new save).
  const bool title = window_title_;
  if (!flags_back && !title) return;
  if (native_loads_) {
    // The game's own load nodes decide (set_native_loads): the old signs are only counted, for the log.
    if (!std::exchange(old_counted_, true)) ++stats_.old_sign_loads;
    return;
  }
  if (!flags_back) ++stats_.title_loads;
  moved_ = true;
  seen_ = true;  // also with 0 flags back (the title sign): take_save_load reports it
  seen_flags_ = static_cast<int>(back_keys_.size());
  seen_frames_ = no_scene_frames_;
}

void FlagWatcher::end_window(FlagStore& store, std::vector<Outgoing>& out) {
  unpark_unknown();  // row 1180: a load ended: the values our game refused as unknown are tried once more
  if (!moved_) return;  // a door: the next diff sends what changed, as always
  progress_.say("counts: our own save load: it has " + counts_text(store) + "; our game had " +
                counts_text(store, &last_) + " before it" +
                (role_ != FlagRole::host ? "" : window_retry_ ? " (Try Again: the group's stay)"
                                            : window_keep_    ? " (a save behind the group: the group's stay)"
                                                              : " (host: the save's go to everyone)"));
  // H2: only a load of ours that decides has any (frame()).
  const Table dropped = std::exchange(dropped_counts_, {});
  const std::set<FlagKey> dropped_writes = std::exchange(dropped_writes_, {});
  if (!dropped_writes.empty()) {
    progress_.say("flags: " + std::to_string(dropped_writes.size()) +
                  " that waited for our game before our save was in go with the old game");
  }
  if (!dropped.empty()) {
    std::string text;
    for (const auto& [key, delta] : dropped) {
      const std::int64_t n = as_int(delta.value);
      text += (text.empty() ? "" : ", ") + progress_name(key) + (n > 0 ? " +" : " ") + std::to_string(n);
    }
    stats_.counts_dropped += dropped.size();
    progress_.say("counts: changes other players made before our save was in go with the old game: " + text);
  }
  // Row 360: a kept load (window_keep_) changes nothing of the group: a table asked for meanwhile goes as
  // FLAG_SNAPSHOT from frame(), after the group's values are back in our game.
  if (role_ == FlagRole::host && !window_retry_ && !window_keep_ && snapshot_requested_) {
    send_table_reset(store, out);
    return;
  }
  // Player: no group value known and our game never played since this watcher started: last_ is what the title
  // screen read (the game's defaults), not the group's. Putting it back lowered our save to the defaults (quests
  // to 'Ready', the compass gone), and the host's load raised them again, a 'New Event' notice for each
  // (world-fails-0115). Our save's own values are kept, nothing sent; the host's save load brings the group's.
  const bool own_save = role_ == FlagRole::player && !played_ && !group_known_;
  const ProgressCause because(DropCause::load_back, "back to what the group had before our own load");
  int kept = 0;
  Table changed;
  Table raised;  // row 360: a kept load's values ahead of the group: sent as play is (FLAG_STATE)
  for (const FlagKey key : shared_.keys()) {
    std::optional<FlagEntry> now = store.read(key);
    if (!now) continue;
    now->key = key;
    const auto it = last_.find(key);
    if (it == last_.end()) continue;
    // Not moved by the load, unless a value waited: the cleared table dropped that write, and a save with what our game
    // had before it looks unmoved.
    const auto held = own_save ? held_back_.end() : held_back_.find(key);
    if (it->second == *now && (held == held_back_.end() || held->second == *now)) continue;
    // A room's own switch state the game resets itself (one way) is the
    // room's: never reset for the group, never put back.
    if (one_way_.contains(key)) continue;
    // last_ may be what the load showed on the way, not the group's: a held flag read 0 in the cleared table while the
    // group's 1 waited, then our save came in with the 1 itself and the waiting write was dropped. That 0 put 'back'
    // left our game without a flag the group has, again on every later load. The group's value is group_.
    if (const auto group = group_.find(key); group != group_.end() && !store.is_count(key)) {
      if (role_ == FlagRole::player && !own_save) {
        it->second = group->second;
        if (it->second == *now) continue;
      }
    }
    // The host's Try Again and kept load the same, by the value that waited (held_back_; group_ is no measure here: it
    // still has a pickup the game reset by itself).
    if (held != held_back_.end() && role_ == FlagRole::host && (window_retry_ || window_keep_)) {
      it->second = held->second;
      if (it->second == *now) {
        if (!pickups_.contains(key)) raised[key] = *now;  // it may have waited here unsaid: no diff sees it now
        continue;
      }
    }
    if (role_ == FlagRole::host && window_retry_) {
      // Game Over's Try Again: not a save the host chose. The group's values (last_: the host's game had them
      // before the load) go back into our game, as a guest's load does; nothing goes out.
      if (keeps_own(store, it->second)) continue;
      if (store.write_exact(it->second)) {
        ++stats_.load_reverts;
        ++stats_.applied;
      } else {
        put_back_later(store, key, FlagEntry(it->second));
      }
    } else if (role_ == FlagRole::host && window_keep_) {
      // Row 360: the host loaded a save behind the group mid-session. Nothing of the group's progress is lost:
      // it goes back into our game as a guest's load does (floors ORed: write_load_back); only what the save is
      // ahead in goes out, as our play would. Before, every value it lowered went to everyone as FLAG_RESET:
      // story scenes, dungeon state and quests went back for the whole group while items came back later, and
      // Sheik's Minuet played again in a game that had the Bow and the Forest Temple's Boss Key.
      if (keeps_own(store, it->second)) continue;  // our down-only 0 / up-only 1: the next diff sends it
      if (progress_raise(store, key, it->second, *now)) {
        FlagEntry ahead = *now;
        if (ahead.kind == protocol::FlagKind::uint32) {
          ahead.value |= it->second.value;  // a bits value keeps the group's bits too
          if (ahead != *now) store.write_load_back(ahead);
        }
        raised[key] = ahead;
        last_[key] = ahead;
        if (!store.is_count(key)) note_group(ahead, nullptr);
      } else if (store.write_load_back(it->second)) {
        ++stats_.load_reverts;
        ++stats_.applied;
      } else {
        put_back_later(store, key, FlagEntry(it->second));
      }
    } else if (role_ == FlagRole::host) {
      changed[key] = *now;  // the save's value goes to everyone
      if (pickups_.contains(key) && it->second.value != 0 && now->value == 0) reset_pickups_.insert(key);
      if (is_progress(store, key, pickups_)) progress_.record(key, it->second, *now, store.is_count(key), kOwnLoad);
      last_[key] = *now;
      if (!store.is_count(key)) note_group(*now, nullptr);
    } else if (own_save) {
      it->second = *now;  // ours now: not sent, not put back
      ++kept;
    } else if (keeps_own(store, it->second)) {
      continue;  // our value stays; last_ still holds the group's, so the next diff sends ours
    } else if (store.write_load_back(it->second)) {
      ++stats_.load_reverts;  // back to the group's value from before the load
      ++stats_.applied;
      // Row 238: our own save has more of a max-rule value than the group (the host loaded an older one; a Game
      // Over's Try Again): the game made Link from the save's higher max and writes it back; held as a host's save is.
      if (now->kind == protocol::FlagKind::int32 && it->second.kind == protocol::FlagKind::int32 && store.is_max(key) &&
          as_int(now->value) > as_int(it->second.value)) {
        hold_lowered(key, static_cast<std::int32_t>(as_int(it->second.value)),
                     static_cast<std::int32_t>(as_int(now->value)));
      }
    } else if (const auto waits = unwritten_.find(key); waits != unwritten_.end()) {
      put_back_later(store, key, FlagEntry(waits->second));  // the group's newer value waits already
    } else {
      put_back_later(store, key, FlagEntry(it->second));
    }
  }
  // H2: a dropped change's player waits for an answer, and its game has the change: told the save's count, also one
  // the load did not move.
  for (const auto& [key, delta] : dropped) {
    if (changed.contains(key)) continue;
    if (std::optional<FlagEntry> now = store.read(key)) {
      now->key = key;
      last_[key] = *now;
      changed[key] = *now;
    }
  }
  // And a flag that waited: our game never had it, so the loop above saw no change, but everyone else has it.
  for (const FlagKey& key : dropped_writes) {
    if (changed.contains(key)) continue;
    if (std::optional<FlagEntry> now = store.read(key)) {
      now->key = key;
      last_[key] = *now;
      if (!store.is_count(key)) note_group(*now, nullptr);
      changed[key] = *now;
    }
  }
  // The same for what was put back during the window (the diff's early write-back): the window has ended, so the
  // holds made now outlive it.
  for (const auto& [key, had] : window_lowered_) {
    const auto g = group_.find(key);
    if (g != group_.end() && g->second.kind == protocol::FlagKind::int32) {
      hold_lowered(key, static_cast<std::int32_t>(as_int(g->second.value)), had);
    }
  }
  window_lowered_.clear();
  if (!raised.empty()) push_list<protocol::FlagState>(out, raised, stats_.entries_unsent);
  if (role_ == FlagRole::host && !changed.empty()) {
    ++stats_.host_resets;
    unsure_.clear();  // the save's values are the group's now
    reset_seen_ = true;
    map_drop_log().note("our save load: FLAG_RESET sent, " + std::to_string(changed.size()) + " flags");
    push_list<protocol::FlagReset>(out, changed, stats_.entries_unsent);
  }
  if (kept > 0) {
    ++stats_.own_save_kept;
    map_drop_log().note("our save load before the group's values came: our save's own values kept, " +
                        std::to_string(kept) + " flags");
  }
}

bool FlagWatcher::progress_raise(FlagStore& store, FlagKey key, const FlagEntry& before, const FlagEntry& now) const {
  if (before.kind != now.kind) return false;
  switch (now.kind) {
    case protocol::FlagKind::boolean:
      return down_only_.contains(key) ? before.value != 0 && now.value == 0 : before.value == 0 && now.value != 0;
    case protocol::FlagKind::int32:
      return store.is_max(key) && as_int(now.value) > as_int(before.value);
    case protocol::FlagKind::uint32:
      return store.is_one_way(key) && (now.value & ~before.value) != 0;
    default:
      return false;
  }
}

void FlagWatcher::decide_keep(FlagStore& store) {
  if (keep_decided_) return;
  keep_decided_ = true;
  window_keep_ = false;
  // Row 360. Only the host's own pick (not Game Over's Try Again: the group's values go back anyway), and only
  // mid-session: the host's first load of a session (on the title, or before any play as host) still decides.
  // A new file (the title's New Game) is the host's to start: it decides too.
  if (role_ != FlagRole::host || window_retry_ || window_new_game_ || !host_played_) return;
  // The hook knows the slot's playthrough (CoopGoldMode::Playthroughs: an id per slot that follows the game's saves,
  // a fresh one for a New Game): a save of another play decides, one of this play is kept. A file merely behind the
  // group is no proof of the same play (review-a105-2: another file behind it would take the group's progress).
  if (window_same_play_.has_value()) {
    if (!*window_same_play_) {
      ++stats_.other_play_loads;
      map_drop_log().note("our save load mid-session: a save of another playthrough: it decides (FLAG_RESET)");
      return;
    }
    window_keep_ = true;
    ++stats_.kept_loads;
    map_drop_log().note("our save load mid-session: a save of our playthrough: the group's progress kept (row 360)");
    return;
  }
  // Not known (the slot not read in the load, the emulator): a save of this play from before now is behind the group
  // in every value that only goes up for the group: an item (the any and max rules) and an up-only story gate. One
  // ahead in any of them is another save (another file, or one made in another session): the host's save decides, as
  // before (FLAG_RESET).
  for (const FlagKey key : shared_.keys()) {
    if (one_way_.contains(key)) continue;
    bool monotone = up_only_.contains(key);
    if (!monotone && key.kind == FlagKeyKind::named) {
      if (const ItemFlag* item = find_item(key.hash)) {
        monotone = item->on && (item->rule == ItemRule::any || item->rule == ItemRule::max);
      }
    }
    if (!monotone) continue;
    const auto group = last_.find(key);
    if (group == last_.end()) continue;
    std::optional<FlagEntry> now = store.read(key);
    if (!now || now->kind != group->second.kind) continue;
    now->key = key;
    const bool ahead = now->kind == protocol::FlagKind::boolean
                           ? group->second.value == 0 && now->value != 0
                           : now->kind == protocol::FlagKind::int32 && as_int(now->value) > as_int(group->second.value);
    if (ahead) {
      ++stats_.other_play_loads;
      map_drop_log().note("our save load mid-session: the save is ahead of the group: it decides (FLAG_RESET)");
      return;
    }
  }
  window_keep_ = true;
  ++stats_.kept_loads;
  map_drop_log().note("our save load mid-session: the save is behind the group: the group's progress kept (row 360)");
}

void FlagWatcher::send_table_reset(FlagStore& store, std::vector<Outgoing>& out, bool again) {
  // The host's first save load after a table was asked for (request_snapshot): the whole table, not only what the
  // load changed from the title's defaults, so a guest whose own save loaded first takes the host's save exactly.
  Table table;
  for (const FlagKey key : shared_.keys()) {
    std::optional<FlagEntry> now = store.read(key);
    if (!now) {
      ++stats_.read_failures;
      continue;
    }
    now->key = key;
    if (one_way_.contains(key)) continue;  // a room's own switch state: never reset for the group (as below)
    // A pickup at 0 is never sent (takes(): a join snapshot does not take it either).
    // But one the group had taken goes back with the counts of this load (H5): left out, a game that plays on kept it
    // taken while the key it gave went.
    if (pickups_.contains(key)) {
      const auto taken = [&key](const Table& table) {
        const auto it = table.find(key);
        return it != table.end() && it->second.value != 0;
      };
      if (now->value != 0) {
        reset_pickups_.erase(key);
      } else if (!again && (taken(last_) || taken(group_))) {  // (again, in play: a taken one may only wait for room)
        reset_pickups_.insert(key);
      } else if (!reset_pickups_.contains(key)) {
        continue;
      }
    }
    if (const auto g = guards_.find(key); g != guards_.end() && g->second.held != 0 &&
        now->kind == protocol::FlagKind::int32) {
      now->value = as_bits(as_int(now->value) - g->second.held);  // as send_snapshot
    }
    if (const auto had = last_.find(key); had != last_.end() && is_progress(store, key, pickups_)) {
      progress_.record(key, had->second, *now, store.is_count(key), kOwnLoad);
    }
    last_[key] = *now;
    if (!store.is_count(key)) note_group(*now, nullptr);
    table[key] = *now;
  }
  progress_.say("counts: the whole table goes out as our save's (FLAG_RESET): " + counts_text(store, &table));
  snapshot_requested_ = false;
  table_waiting_ = false;
  table_reset_owed_ = false;  // a save load's own table reset is the newest
  ++stats_.table_resets;
  if (again) {
    map_drop_log().note("our save load's FLAG_RESET was refused in a drop: the whole table sent again as FLAG_RESET, " +
                        std::to_string(table.size()) + " flags");
  } else {
    ++stats_.host_resets;
    unsure_.clear();  // the save's values are the group's now
    reset_seen_ = true;
    map_drop_log().note("our save load: the whole table sent as FLAG_RESET (asked for before the save was in), " +
                        std::to_string(table.size()) + " flags");
  }
  push_list<protocol::FlagReset>(out, table, stats_.entries_unsent);
}

void FlagWatcher::apply_snapshot(FlagStore& store) {
  holding_ = false;
  // An empty table: the host has none yet (its save not loaded, request_snapshot); nothing of the group known.
  if (!snapshot_.empty()) group_known_ = true;
  map_drop_log().note("join snapshot applied, " + std::to_string(snapshot_.size()) + " flags");
  const ProgressCause because(DropCause::join, "the join snapshot");
  progress_.say("counts: the join snapshot has " + counts_text(store, &snapshot_) + "; our game had " +
                counts_text(store) + (join_new_room_ ? " (a new room: the host's counts as they are)" : ""));
  keep_away_gains(store);
  for (const auto& [key, entry] : snapshot_) {
    if (keep_unsure(store, entry)) {
      // stated as host on a dead link: ours, the diff sends it
    } else if (!takes(entry)) {
      // not shared here, or a pickup's 0
    } else if (pending_.contains(key) || (kept_.contains(key) && as_int(entry.value) <= as_int(last_[key].value))) {
      ++stats_.kept_local;  // the host's answer to it is still to come (kept_: a heart container's rise)
    } else if (is_delta(entry) || store.is_count(key)) {
      // fix-small-keys-join-0151: in a load window (a room or save load, the title) the diff leaves a count's last_
      // as it was: what our game's count did since is the load's, never judged as play. write() takes (game now -
      // last_) as our change not sent yet: the joiner's own-save count moving in the window went into the group's
      // total and, once the window ended, out as a count delta, and the host and every guest lost those keys (or got
      // more). There the group's count is taken as it is, as every other flag of the snapshot; out of a window a
      // change of ours not sent yet (made while the snapshot was held) is still added.
      // fix-rehost-small-keys-0152: the same for a watcher kept from another room (join_new_room_).
      // (Loading with no window yet: a rejoin's first frame, as the window opens after the messages: H4.)
      if (loading_ || (window_ && moved_) || join_new_room_) {
        if (std::optional<FlagEntry> now = store.read(key); now && now->kind == protocol::FlagKind::int32) {
          now->key = key;
          if (!title_seen_ && !join_new_room_ && away_counts_.contains(key) && last_.contains(key)) {
            shift_away(key, *now);  // after a drop: what our game did in it, before this load, is still ours to send
          } else {
            last_[key] = *now;
          }
          ++stats_.snapshot_counts_rebased;
        }
      }
      write(store, entry);  // a count's total, plus our change not sent yet
    } else {
      // Row 238: what our game had before, for a max-rule int the join lowers (the same ResetHold as a host's save
      // load, apply_reset): a guest on its own save (4 hearts) joining a host with 3 wrote the 3, its Link's Life
      // component wrote its own 4 back, and the max rule sent that rise as progress: the host's game rose to 4.
      const std::optional<FlagEntry> had = entry.kind == protocol::FlagKind::int32 && store.is_max(key)
                                               ? store.read(key)
                                               : std::nullopt;
      const bool written = write_exact(store, entry);
      if (written) {
        // The host's save decides (docs/flags.md, "Saves"): a game that joins
        // takes the group's value as it is, a lower one too. Merged (OR, max),
        // a guest's older save filled the host's new file with that save's
        // items and quests at once (player report #96).
        ++stats_.snapshot_exact;
      }
      // Also when the write waits (unwritten_exact_, as apply_reset): the lowered value lands later, and our game's
      // own higher value written back after that is still not progress.
      if ((written || unwritten_.contains(key)) && had && had->kind == protocol::FlagKind::int32 &&
          entry.kind == protocol::FlagKind::int32 && as_int(had->value) > as_int(entry.value)) {
        hold_lowered(key, static_cast<std::int32_t>(as_int(entry.value)),
                     static_cast<std::int32_t>(as_int(had->value)));
      }
    }
  }
  for (const auto& [key, u] : unsure_) {
    if (!snapshot_.contains(key)) keep_unsure(store, u.before);  // the group never had it
  }
  unsure_.clear();
  unsure_due_ = false;
  join_counts_done(store);
  snapshot_.clear();
  auto held = std::move(held_states_);
  held_states_.clear();
  for (const auto& state : held) apply_state(store, state.flags);
  join_snapshot_done();
}

bool FlagWatcher::keep_unsure(FlagStore& store, const FlagEntry& group) {
  // Not over a load: what our game has then is a save's.
  if (!unsure_due_ || title_seen_ || title_up_ || native_loading_ || native_loaded_ || (window_ && moved_)) return false;
  const FlagKey key = key_of(group);
  const auto u = unsure_.find(key);
  if (u == unsure_.end() || pending_.contains(key) || kept_.contains(key)) return false;
  std::optional<FlagEntry> now = store.read(key);
  if (!now) return false;
  now->key = key;
  if (!progress_raise(store, key, u->second.before, *now) || !progress_raise(store, key, group, *now)) return false;
  last_[key] = group;  // as if our game made the change now: the diff sends it by every rule of play
  last_[key].key = key;
  wrote_.insert(key);
  ++stats_.unsure_resent;
  return true;
}

// design-reset-fence-seq-0144 phase 2: the join snapshot is in (or dropped): our game is acked at the join number from
// here; the frame sends it after the resend and before the diff's changes.
void FlagWatcher::join_snapshot_done() {
  if (!std::exchange(join_ack_waiting_, false)) return;
  load_ = (std::max)(load_, join_load_);
  ack_owed_ = true;
}

void FlagWatcher::drop_snapshot(FlagStore& store) {
  ++stats_.bad_snapshots;
  holding_ = false;
  snapshot_.clear();
  join_counts_done(store);
  snapshot_next_part_ = 0;
  snapshot_part_count_ = 0;
  auto held = std::move(held_states_);
  held_states_.clear();
  for (const auto& state : held) apply_state(store, state.flags);
  join_snapshot_done();
}

void FlagWatcher::note_raced(FlagStore& store, const protocol::FlagSet& set) {
  std::erase_if(raced_, [&](const auto& r) { return frames_ - r.second.at > kRaceFrames; });
  for (const auto& entry : set.flags) {
    if (entry.kind != protocol::FlagKind::boolean || entry.value == 0) continue;
    const auto source = guard_source_.find(key_of(entry));
    if (source == guard_source_.end()) continue;
    const auto held = unwritten_.find(source->first);  // the group's, not in our game yet
    const std::optional<FlagEntry> group =
        held != unwritten_.end() ? std::optional<FlagEntry>(held->second) : store.read(source->first);
    if (!group || group->value == 0) continue;  // new to the group: its gain counts
    Raced& r = raced_[{source->second, set.player_number}];
    ++r.gains;
    r.at = frames_;
  }
}

std::int32_t FlagWatcher::unraced(const FlagEntry& entry) {
  const std::int32_t gain = as_int(entry.value);
  if (gain <= 0) return gain;
  const auto r = raced_.find({key_of(entry), from_});
  if (r == raced_.end() || frames_ - r->second.at > kRaceFrames) return gain;
  const std::int32_t dropped = std::min(gain, r->second.gains);
  r->second.gains -= dropped;
  if (r->second.gains == 0) raced_.erase(r);
  stats_.raced_gains += static_cast<std::uint64_t>(dropped);
  counts_guarded_.push_back(CountGuarded{key_of(entry), dropped});
  restate_.insert(key_of(entry));  // the player's game counted it: our total puts it right
  return gain - dropped;
}

void FlagWatcher::answer_set(FlagStore& store, const protocol::FlagSet& set, Table& answers) {
  const ProgressCause because_state(
      ProgressCause::Why{DropCause::group, 0, set.player_number, "a player's own value"});
  // Before any entry is written: a source this set brings is the group's then.
  note_raced(store, set);
  for (const auto& original : set.flags) {
    FlagEntry entry = original;
    const FlagKey key = key_of(entry);
    if (!takes(entry)) continue;
    if (keeps_own(store, entry)) {
      FlagEntry ours = entry;
      ours.value = entry.value == 0 ? 1 : 0;  // keeps_own: the host holds the other value
      last_[key] = ours;
      answers[key] = ours;  // the host's value is the group's
      ++stats_.answers_sent;
      continue;
    }
    if (is_delta(entry) && guards_.contains(key)) {
      entry.value = as_bits(unraced(entry));
      if (as_int(entry.value) == 0) continue;  // all of it raced
    }
    const ProgressCause because(is_delta(entry) ? ProgressCause::Why{DropCause::spend, 0, set.player_number,
                                                                     "another player's game, in play"}
                                                : ProgressCause::now());
    if (is_delta(entry) && counts_wait()) {
      wait_count(entry);  // no answer now: the total goes out once it is added
      continue;
    }
    note_for_others(store, entry);
    const std::optional<FlagEntry> had = is_delta(entry) ? store.read(key) : std::nullopt;
    const bool written = store.write(entry);
    if (written && had) say_gain(key, as_int(had->value), as_int(had->value) + as_int(entry.value), set.player_number);
    if (!written && is_delta(entry) && (store.holds(key) || store.busy(key))) {
      // A count change (rupees, keys) refused for now: summed with any other
      // for the same count and added on a later frame (add()), which then
      // states the new total. No answer now: a FLAG_STATE carries no delta.
      note_write_failure(store, key, "answer_set count");
      if (!written_for_others_.empty() && written_for_others_.back() == key) {
        written_for_others_.pop_back();
      }
      auto [it, fresh] = unadded_.try_emplace(key, entry);
      if (!fresh) it->second.value = as_bits(as_int(it->second.value) + as_int(entry.value));
      continue;
    }
    // Held, or refused only for room in the game's queue (issue 175): kept and
    // written on a later frame, and answered with the value asked. Answering
    // with the game's old value would turn the player's change back.
    const bool held = !written && (store.holds(key) || store.busy(key));
    if (written) {
      ++stats_.applied;
    } else {
      note_write_failure(store, key, "answer_set");
      if (!written_for_others_.empty() && written_for_others_.back() == key) {
        written_for_others_.pop_back();
      }
      if (held) unwritten_[key] = entry;  // our game takes it later (HoldFlagStore)
    }
    // Answer with what the game holds now, which may not be what was asked;
    // a held value is the group's already, only not in our game yet.
    std::optional<FlagEntry> now = held ? std::optional<FlagEntry>(entry) : store.read(key);
    if (now) {
      now->key = key;
    } else {
      ++stats_.read_failures;
      if (written && !is_delta(entry)) now = entry;
    }
    if (!now) continue;  // no answer: neither written nor readable
    if (const auto g = guards_.find(key); g != guards_.end() && g->second.held != 0 &&
                                          now->kind == protocol::FlagKind::int32) {
      // Our own gain still held (guard_count): not the group's yet. last_
      // keeps the game's value, so diff() does not see it again.
      const FlagEntry game = *now;
      now->value = as_bits(as_int(now->value) - g->second.held);
      if (!held) {
        const auto seen = last_.find(key);
        if (seen != last_.end()) note_received(key, seen->second, *now);
        last_[key] = game;
      }
      answers[key] = *now;
      ++stats_.answers_sent;
      continue;
    }
    if (!is_delta(*now) && !store.is_count(key)) {
      const auto known = last_.find(key);
      note_group(*now, known != last_.end() ? &known->second : nullptr);
    }
    if (!held) {
      const auto seen = last_.find(key);
      if (seen != last_.end() && !is_delta(*now)) note_received(key, seen->second, *now);
      last_[key] = *now;  // held: the game still has its own value
    }
    answers[key] = *now;
    ++stats_.answers_sent;
  }
}

bool FlagWatcher::write(FlagStore& store, const FlagEntry& entry) {
  const FlagKey key = key_of(entry);
  if (keeps_own(store, entry)) {
    pending_.erase(key);
    unwritten_.erase(key);
    last_[key] = entry;  // ours differs from it: the next diff sends ours
    return true;
  }
  const auto seen = last_.find(key);
  const std::optional<FlagEntry> before =
      seen != last_.end() ? std::optional<FlagEntry>(seen->second) : std::nullopt;
  FlagEntry to_write = entry;
  if (entry.kind == protocol::FlagKind::int32 && store.is_count(key)) {
    // A count total from the host. A change the game made since last frame
    // is not in it (diff() has not sent it yet): write the total plus that
    // change, and keep the total as last seen, so diff() still sends it.
    const auto known = last_.find(key);
    const std::optional<FlagEntry> now = store.read(key);
    if (known != last_.end() && now && known->second.kind == protocol::FlagKind::int32 &&
        now->kind == protocol::FlagKind::int32) {
      to_write.value = as_bits(as_int(entry.value) + as_int(now->value) -
                               as_int(known->second.value));
    }
  }
  // A gain guard_count holds is in the game but not in the total yet.
  const auto guard = guards_.find(key);
  const std::int32_t held = guard != guards_.end() && entry.kind == protocol::FlagKind::int32
                                ? guard->second.held
                                : 0;
  to_write.value = as_bits(as_int(to_write.value) + held);
  note_for_others(store, to_write);
  if (!store.write(to_write)) {
    if (park_unknown(store, entry, false)) {
      if (!written_for_others_.empty() && written_for_others_.back() == key) written_for_others_.pop_back();
      return false;
    }
    note_write_failure(store, key, "write");
    unwritten_[key] = entry;
    unwritten_exact_.erase(key);
    // Row 275: the group's value is known while it waits (only last_ stays our game's: a change of ours since the
    // last diff is still sent, and the retry's 'our game changed it' rule stays).
    if ((store.busy(key) || store.holds(key)) && !is_delta(entry) && !store.is_count(key)) note_group(entry, nullptr);
    if (!written_for_others_.empty() && written_for_others_.back() == key) {
      written_for_others_.pop_back();  // not written: tried again later
    }
    return false;
  }
  ++stats_.applied;
  unwritten_.erase(key);
  if (!is_delta(entry) && !store.is_count(key)) {
    const auto known = last_.find(key);
    note_group(entry, known != last_.end() ? &known->second : nullptr);
  }
  last_[key] = entry;  // so the next diff does not send it back
  if (held != 0) last_[key].value = as_bits(as_int(entry.value) + held);
  if (role_ == FlagRole::player && containers_.contains(key) && !max_caps_.contains(key) && before &&
      before->kind == protocol::FlagKind::int32 && entry.kind == protocol::FlagKind::int32 &&
      as_int(before->value) > as_int(entry.value)) {
    // A total from before our last heart container was added (two on their way, the first one's answer): our game keeps
    // its higher maximum (the max rule), and all of it was sent. Seen as the total's, the diff sent the second again.
    last_[key] = *before;
  }
  if (before) note_received(key, *before, last_[key]);
  return true;
}

void FlagWatcher::note_received(const FlagKey& key, const FlagEntry& before, const FlagEntry& after) {
  if (!recording_ || received_.size() >= kMaxReceived) return;
  if (before.kind == after.kind && before.value == after.value) return;
  received_.push_back(Received{key, before, after, from_, received_kind_});
}

void FlagWatcher::ack_counts(FlagStore& store, const Table& totals, std::vector<Outgoing>& out) {
  if (count_acks_.empty() || holding_ || away_.due) return;  // (home from a run: once the record is given)
  std::erase_if(count_acks_, [&](protocol::FlagDeltaAck& ack) {
    const FlagKey key = key_of(ack.entry);
    // Not in our game yet (a load, a held write), or dropped by a load whose reset is still to come.
    if (unadded_.contains(key) || after_save_.contains(key) || dropped_counts_.contains(key)) return false;
    ack.entry = FlagEntry{key, protocol::FlagKind::count_delta, 0};
    if (const auto stated = totals.find(key); stated != totals.end()) {
      if (stated->second.kind == protocol::FlagKind::int32) ack.entry = stated->second;
    } else if (std::optional<FlagEntry> now = store.read(key); now && now->kind == protocol::FlagKind::int32) {
      now->key = key;
      if (const auto g = guards_.find(key); g != guards_.end()) now->value = as_bits(as_int(now->value) - g->second.held);
      ack.entry = *now;
    }
    push(out, ack);
    ++stats_.counts_acked;
    return true;
  });
}

void FlagWatcher::frame_away(FlagStore& store, bool no_link) {
  // H4: only a player's counts are judged at the join snapshot by what our game did since the last frame. With the
  // title seen, frame() puts back everything the loaded save changed (check_offline_).
  follow_away(store, no_link);
  if (run_ || role_ != FlagRole::player || last_.empty()) return;
  if (no_link || title_up_) {
    away_load_ = away_load_ || !away_counts_.empty();
    return;
  }
  const bool loaded = std::exchange(away_load_, false) && !title_seen_;
  for (const FlagKey key : shared_.keys()) {
    if (!store.is_count(key)) continue;
    std::optional<FlagEntry> now = store.read(key);
    if (!now || now->kind != protocol::FlagKind::int32) continue;
    now->key = key;
    if (loaded) shift_away(key, *now);
    away_counts_[key] = *now;
  }
}

void FlagWatcher::follow_away(FlagStore& store, bool no_link) {
  if (run_ || room_ == 0 || last_.empty()) return;
  if (no_link || title_up_) {
    away_flags_load_ = true;
    return;
  }
  if (std::exchange(away_flags_load_, false)) {
    judge_away_load(store);
    away_read_in_ = 0;
  }
  if (away_read_in_ > 0) {
    --away_read_in_;
    return;
  }
  away_read_in_ = kAwayReadEvery;
  for (const FlagKey key : shared_.keys()) {
    if (store.is_count(key)) continue;
    std::optional<FlagEntry> now = store.read(key);
    if (!now) continue;
    now->key = key;
    away_flags_[key] = *now;
  }
}

void FlagWatcher::judge_away_load(FlagStore& store) {
  // The signs of a save load in play: the game's own load nodes, or kSaveLoadMin named flags gone back. A door or a
  // cutscene has neither: what it changed is play (a boss beaten).
  Table changed;
  int back = 0;
  for (const FlagKey key : shared_.keys()) {
    if (store.is_count(key) || one_way_.contains(key)) continue;
    const auto read = away_flags_.find(key);
    const auto known = last_.find(key);
    if (read == away_flags_.end() && known == last_.end()) continue;
    const FlagEntry& before = read != away_flags_.end() ? read->second : known->second;
    std::optional<FlagEntry> now = store.read(key);
    if (!now) continue;
    now->key = key;
    if (*now == before) continue;
    if (key.kind == FlagKeyKind::named && went_back(before, *now)) ++back;
    changed[key] = *now;
  }
  if (native_loads_ ? !native_loading_ && !native_loaded_ : back < kSaveLoadMin) return;
  for (const auto& [key, entry] : changed) away_loaded_[key] = entry;
}

void FlagWatcher::keep_away_gains(FlagStore& store) {
  // Only a rejoin of the same room, and no title since: the first join, another room and a save loaded through the
  // title take the group's values as they are (player report #96).
  if (!same_room_ || title_seen_ || title_up_ || (window_ && (moved_ || window_title_))) return;
  if (std::exchange(away_flags_load_, false)) judge_away_load(store);
  std::size_t gained = 0;
  for (const auto& [key, group] : snapshot_) {
    // A pickup's, a one-way flag's and a gate's own value stays and goes out with the next diff, as always.
    if (!shared_.contains(key) || store.is_count(key) || pending_.contains(key) || pickups_.contains(key) ||
        one_way_.contains(key) || down_only_.contains(key) || up_only_.contains(key)) {
      continue;
    }
    const auto known = last_.find(key);
    std::optional<FlagEntry> now = store.read(key);
    if (known == last_.end() || !now) continue;
    now->key = key;
    const auto loaded = away_loaded_.find(key);
    FlagEntry before = loaded != away_loaded_.end() ? loaded->second : known->second;
    std::int64_t floor = std::numeric_limits<std::int32_t>::min();
    if (const auto f = away_floor_.find(key); f != away_floor_.end()) floor = f->second;
    if (!progress_raise(store, key, before, *now)) continue;
    if (now->kind == protocol::FlagKind::int32) {
      if (as_int(now->value) <= floor) continue;  // only back to what it had: no pickup
      if (const auto cap = max_caps_.find(key); cap != max_caps_.end() && as_int(now->value) > cap->second) continue;
    }
    if (containers_.contains(key) && !max_caps_.contains(key) && doubled_ == 0) {
      // A heart container adds up (row 218): only our rise goes, also when another player's brought the group to the
      // same maximum. What our client still owes from before the drop is in last_, so it is not in this rise.
      const std::int64_t from = (std::max)(std::int64_t{as_int(before.value)}, floor);
      // Stated as host on the dead link and not there: keep_unsure sends that and this in one.
      if (unsure_due_ && unsure_.contains(key) && progress_raise(store, key, group, known->second)) continue;
      kept_[key] = FlagEntry{key, protocol::FlagKind::count_delta, as_bits(as_int(now->value) - from)};
      last_[key] = *now;
      note_group(*now, &before);  // as in play: the group has it once the host adds it
      ++stats_.container_deltas;
      ++gained;
      continue;
    }
    if (!progress_raise(store, key, group, *now)) continue;  // the group has it (or more)
    pending_[key] = *now;
    kept_[key] = *now;
    last_[key] = *now;
    note_group(*now, &before);
    ++gained;
  }
  if (gained == 0) return;
  stats_.away_gains_kept += gained;
  progress_.say("flags: " + std::to_string(gained) + " gained while not connected: kept and sent to the group");
}

void FlagWatcher::forget_away() {
  rejoining_ = false;
  same_room_ = false;
  away_flags_load_ = false;
  away_read_in_ = 0;
  away_flags_.clear();
  away_loaded_.clear();
  away_floor_.clear();
}

void FlagWatcher::shift_away(const FlagKey& key, const FlagEntry& now) {
  const auto was = away_counts_.find(key);
  const auto known = last_.find(key);
  if (was == away_counts_.end() || known == last_.end() || known->second.kind != protocol::FlagKind::int32) return;
  const std::int32_t by = as_int(now.value) - as_int(was->second.value);
  if (by == 0) return;
  known->second.value = as_bits(as_int(known->second.value) + by);
  ++stats_.away_loads_shifted;
}

void FlagWatcher::wait_count(const FlagEntry& delta) {
  const FlagKey key = key_of(delta);
  progress_.waits(key);  // its player and cause, for add_waited
  const bool save_in = native_loads_ && (native_loaded_ || (window_ && moved_ && !native_loading_));
  Table one{{key, delta}};
  sum_into(save_in ? after_save_ : unadded_, one);
  ++stats_.counts_waited;
}

void FlagWatcher::add_waited(FlagStore& store, Table deltas) {
  for (const auto& [key, entry] : deltas) {
    if (as_int(entry.value) == 0) {  // got and used meanwhile: nothing to add, the total still answers both
      restate_.insert(key);
      continue;
    }
    const ProgressCause::Why why = progress_.waited(key);
    const ProgressCause again(why);
    from_ = why.player;
    received_kind_ = ReceivedKind::live;
    recording_ = why.player != 0;
    add(store, entry);
    recording_ = false;
  }
}

void FlagWatcher::add(FlagStore& store, const FlagEntry& delta) {
  const FlagKey key = key_of(delta);
  if (!store.is_count(key) && !containers_.contains(key)) {
    ++stats_.not_shared;
    return;
  }
  // The count before, for the chat notices ("the group has N").
  std::optional<FlagEntry> was = store.read(key);
  if (!store.write(delta)) {
    note_write_failure(store, key, "add");
    // Tried again next frame, with any other change to the same count.
    auto [it, fresh] = unadded_.try_emplace(key, delta);
    if (!fresh) it->second.value = as_bits(as_int(it->second.value) + as_int(delta.value));
    return;
  }
  ++stats_.applied;
  ++stats_.deltas_added;
  if (was) say_gain(key, as_int(was->value), as_int(was->value) + as_int(delta.value), from_);
  {  // every count: the host's diff takes it off the change it sees, the rest is our game's own (own_counts_)
    auto [a, fresh] = added_.try_emplace(key, delta);
    if (!fresh) a->second.value = as_bits(as_int(a->second.value) + as_int(delta.value));
  }
  if (was && was->kind == protocol::FlagKind::int32) {
    was->key = key;
    FlagEntry now = *was;
    now.value = as_bits(as_int(was->value) + as_int(delta.value));
    note_received(key, *was, now);
  }
  // last_ is left as it was, so diff() sees the new total and sends it; and
  // sends it even when it did not change (the host spent what the player
  // got), as the player waits for it.
  restate_.insert(key);
}

const std::vector<FlagKey>& FlagWatcher::diff_keys() {
  audit_from_ = static_cast<std::size_t>(-1);
  const std::vector<FlagKey>& list = shared_.keys();
  if (!events_) return list;
  // The whole list: the first time (the baseline), when a flag joined the
  // list, in a load window (a save load or a room load moves many flags, and
  // the rules of the window look at each), and when events were lost.
  if (!baselined_ || wrote_all_ || listed_ != list.size() || window_ || settling()) {
    baselined_ = true;
    wrote_all_ = false;
    listed_ = list.size();
    wrote_.clear();
    ++stats_.full_reads;
    return list;
  }
  visit_.clear();
  for (const FlagKey& key : wrote_) {
    if (shared_.contains(key)) visit_.push_back(key);
  }
  stats_.event_reads += visit_.size();
  for (const FlagKey& key : restate_) {
    if (!wrote_.contains(key) && shared_.contains(key)) visit_.push_back(key);
  }
  wrote_.clear();
  audit_from_ = visit_.size();
  if (!list.empty()) {
    const std::size_t slice = (list.size() + kAuditFrames - 1) / kAuditFrames;
    for (std::size_t i = 0; i < slice; ++i) {
      audit_next_ = audit_next_ >= list.size() ? 0 : audit_next_;
      visit_.push_back(list[audit_next_++]);
    }
  }
  return visit_;
}

void FlagWatcher::put_owed(FlagStore& store) {
  const ProgressCause because(DropCause::none, "one-way value owed after a room load (row 140)");
  for (const auto& [key, owed] : std::exchange(owed_, {})) {
    std::optional<FlagEntry> now = store.read(key);
    if (!now || now->kind != owed.kind) continue;
    now->key = key;
    FlagEntry back = owed;
    back.key = key;
    if (back.kind == protocol::FlagKind::uint32) {
      back.value |= now->value;  // the game's floors too
      // And the group's: every floor another player entered, also one that never reached our game's flag.
      if (const auto group = group_.find(key); group != group_.end() && group->second.kind == back.kind) {
        back.value |= group->second.value;
      }
    }
    if (back == *now) continue;  // the load read it in already
    if (!store.write(back)) {
      note_write_failure(store, key, "one-way owed put-back");
      continue;
    }
    put_back_[key].pass = diff_pass_;  // lowered again at once: left again (kMaxQuickUndos), owed again
    last_[key] = back;
    ++stats_.one_way_restores;
    ++stats_.one_way_owed;
    ++stats_.applied;
    ask_hud(key, back.value);
  }
}

void FlagWatcher::ask_hud(FlagKey key, std::uint32_t value) {
  if (!is_hud_dungeon_item(key)) return;
  const auto [it, fresh] = hud_given_.try_emplace(key, value);
  if (!fresh && it->second == value) return;  // row 183: given this value already in this window
  it->second = value;
  hud_refresh_ = true;
}

void FlagWatcher::diff(FlagStore& store, Table& changes) {
  const std::vector<FlagKey>& keys = diff_keys();
  ++diff_pass_;
  for (std::size_t n = 0; n < keys.size(); ++n) {
    const FlagKey key = keys[n];
    std::optional<FlagEntry> now = store.read(key);
    if (!now) {
      ++stats_.read_failures;
      continue;
    }
    now->key = key;
    const auto [it, first] = last_.try_emplace(key, *now);
    if (first) continue;  // the first read is the baseline
    if (it->second == *now && !restate_.contains(key)) continue;
    if (join_counts_ && role_ == FlagRole::player && store.is_count(key)) continue;  // the join snapshot first
    // The audit's read of a flag found a change that no event had named.
    if (n >= audit_from_ && it->second != *now) ++stats_.event_misses;
    if (window_ && loading_ && !moved_ && key.kind == FlagKeyKind::named && !one_way_.contains(key) &&
        went_back(it->second, *now)) {
      // The title screen (no scene) and saved progress going back: a save
      // was loaded. A door, warp, cutscene, time travel or death keeps a
      // scene, and its flags going back are the room's or the story's.
      // Distinct flags: one held at 0 for many frames counts once.
      back_keys_.insert(key);
      see_save_load();
      if (moved_) decide_keep(store);  // the old signs: the save is in (kSaveLoadMin flags back)
    }
    if (window_ && moved_) {
      if (role_ == FlagRole::player && !store.is_count(key) && !one_way_.contains(key)) {
        // The group's value back at once, so a room loading now has it.
        const auto group = group_.find(key);
        if (group != group_.end() && group->second != *now && !keeps_own(store, group->second)) {
          const ProgressCause because(DropCause::load_back, "back to the group's value in our own load");
          if (store.holds(key)) {
            unwritten_[key] = group->second;
            progress_.waits(key);
            it->second = *now;
            continue;
          }
          if (store.write_load_back(group->second)) {
            ++stats_.load_reverts;
            ++stats_.applied;
            if (now->kind == protocol::FlagKind::int32 && group->second.kind == protocol::FlagKind::int32 &&
                store.is_max(key) && as_int(now->value) > as_int(group->second.value)) {
              window_lowered_[key] = static_cast<std::int32_t>(as_int(now->value));  // row 238: held at the window's end
            }
            it->second = group->second;
            continue;
          }
        }
      }
      // What the group had: last_, or for a held flag the value that waited (last_ is then what the load showed).
      const auto held = held_back_.find(key);
      const FlagEntry had = held != held_back_.end() ? held->second : it->second;
      if (role_ == FlagRole::host && (window_retry_ || window_keep_) && !store.is_count(key) &&
          !one_way_.contains(key) && had != *now &&
          !(window_keep_ && progress_raise(store, key, had, *now)) && !keeps_own(store, had)) {
        // The host's Game Over Try Again: the group's value (last_, not moved in this window) back at once, as a
        // guest's load does above, so the room the host respawns in has it. Counts: end_window. Row 360: the
        // same for the host's own load of a save behind the group (window_keep_), but what the save is ahead in
        // stays (end_window sends it).
        const ProgressCause because(DropCause::load_back, "back to what the group had before our own load");
        if (store.holds(key)) {
          unwritten_[key] = had;
          progress_.waits(key);
          it->second = *now;  // (the game's value seen: else the retry takes our game's own as newer and drops it)
          continue;
        }
        if (window_keep_ ? store.write_load_back(had) : store.write_exact(had)) {
          it->second = had;
          ++stats_.load_reverts;
          ++stats_.applied;
          continue;
        }
      }
      continue;  // a save load sends nothing; end_window decides
    }
    if (window_ && loading_) {
      // No Link, no sign of a save load yet: a guest puts the group's value
      // back at once as before (backwards(), issue 129); nothing goes out
      // until Link is back, when the rules below take what is left.
      if (role_ == FlagRole::player && !store.is_count(key) && !one_way_.contains(key)) {
        const auto group = group_.find(key);
        const auto older = group_before_.find(key);
        if (group != group_.end() && !keeps_own(store, group->second) &&
            backwards(group->second, older != group_before_.end() ? &older->second : nullptr, *now, true)) {
          const ProgressCause because(DropCause::load_back, "back to the group's value in a load");
          if (store.holds(key)) {
            ++stats_.load_reverts;
            unwritten_[key] = group->second;
            progress_.waits(key);
            it->second = *now;  // (as above: the retry must not take the load's value as our game's newer one)
            continue;
          }
          if (store.write(group->second)) {
            ++stats_.load_reverts;
            ++stats_.applied;
            it->second = group->second;
            unwritten_.erase(key);
            continue;
          }
        }
      }
      continue;
    }
    const FlagEntry before = it->second;
    it->second = *now;
    if (!restate_.contains(key) && reward_put_back(store, key, before, *now)) {
      it->second = before;  // row 272: the same reward twice, put back, never sent
      it->second.key = key;
      continue;
    }
    // Not while loading: a load putting the save's 0 back is the load
    // revert's (below, the group's value), not a drop of the game's own.
    // A one-way UInt (a dungeon's floors, ItemRule::bits) loses no bit: the
    // floors it had are put back with any new one.
    const bool bool_drop = before.kind == protocol::FlagKind::boolean && before.value != 0 && now->value == 0;
    const bool bits_drop = before.kind == protocol::FlagKind::uint32 && now->kind == protocol::FlagKind::uint32 &&
                           (before.value & ~now->value) != 0;
    if (before.kind == protocol::FlagKind::boolean && before.value == 0 && now->value != 0 && is_one_way_item(key)) {
      map_on_pass_[key] = diff_pass_;  // a map (or compass) got here: its floors may follow
    }
    bool game_floors = false;  // the game's own map get wrote these floors: kept
    if (!loading_ && bits_drop && store.is_one_way(key)) {
      // dungeon-sync-b (#63/#76): the game's own map get writes the dungeon's floors as it wants them. When the
      // same dungeon's map turned on this frame or the one before (or is on now and was off at our last read),
      // that write is the game's: kept, not ORed with our older bits.
      bool map_get = false;
      if (const auto map = map_of_floors(key)) {
        const auto on = map_on_pass_.find(*map);
        if (on != map_on_pass_.end() && diff_pass_ - on->second <= 1) {
          map_get = true;
        } else if (const auto seen = last_.find(*map); seen != last_.end() && seen->second.value == 0) {
          const auto map_now = store.read(*map);
          map_get = map_now && map_now->value != 0;
        }
      }
      if (map_get) {
        if (one_way_told_.insert(key).second) {
          one_way_restored_.push_back({key, static_cast<std::uint32_t>(before.value),
                                       static_cast<std::uint32_t>(now->value), static_cast<std::uint32_t>(now->value),
                                       true});
        }
        game_floors = true;
      }
    }
    if (!loading_ && !game_floors && (bool_drop || bits_drop) && store.is_one_way(key)) {
      // A map or compass the game took back (issue 146: both players opened
      // the Deku Tree's map chest and neither kept the map). Never right for
      // a one-way Bool: put it back, send nothing.
      // Row 140: left to the game, nothing is put back and the drop is not sent (the group keeps its value). A
      // floor new to us in the game's value still goes out, ORed with what we had (the bits rule never lowers).
      const auto leave = [&] {
        FlagEntry& owed = owed_.try_emplace(key, before).first->second;  // the group keeps it: owed after a load
        // Every floor since: the other player's that came after it was left (the game lowers them too) and ours.
        if (bits_drop) owed.value |= before.value | now->value;
        if (!bits_drop || (now->value & ~before.value) == 0) return;
        FlagEntry both = *now;
        both.value = before.value | now->value;
        changes[key] = both;
        note_group(both, &before);
        if (role_ == FlagRole::player) pending_[key] = both;
      };
      if (game_owned_.contains(key)) {
        leave();
        continue;
      }
      if (auto& pb = put_back_[key]; pb.pass != 0) {  // row 183: every drop after a put-back, however long after
        if (++pb.undone >= kMaxQuickUndos) {
          // Row 140: the game lowers it again at once from its own copy: putting it back every frame never sticks.
          game_owned_.insert(key);
          put_back_.erase(key);
          ++stats_.one_way_left;
          one_way_left_.push_back(key);
          leave();
          continue;
        }
      }
      const ProgressCause because(DropCause::none, "one-way restore (issue 146)");
      FlagEntry back = before;
      if (bits_drop) back.value = before.value | now->value;
      if (store.write(back)) {
        put_back_[key].pass = diff_pass_;
        ask_hud(key, back.value);  // row 140: so the HUD copy takes it (row 183: a value it has not had yet)
        ++stats_.one_way_restores;
        ++stats_.applied;
        it->second = before;  // a new floor in `back` goes out next frame as a change
        if (one_way_told_.insert(key).second) {
          one_way_restored_.push_back({key, static_cast<std::uint32_t>(before.value),
                                       static_cast<std::uint32_t>(now->value), static_cast<std::uint32_t>(back.value),
                                       false});
        }
        continue;
      }
      note_write_failure(store, key, "diff put back");
    }
    if (settling() && !store.is_count(key) && !restate_.contains(key) && !one_way_.contains(key)) {
      // A load putting back an older value than the group's: not sent, and
      // the group's value goes back in (set_loading).
      const auto group = group_.find(key);
      const auto older = group_before_.find(key);
      if (group != group_.end() && !keeps_own(store, group->second) &&
          backwards(group->second, older != group_before_.end() ? &older->second : nullptr,
                    *now, loading_)) {
        const ProgressCause because(DropCause::load_back, "back to the group's value in a load");
        if (store.holds(key)) {
          progress_.waits(key);
          // Our game takes the group's value later (HoldFlagStore): kept to
          // write then; the load's older value is ours alone, never sent.
          ++stats_.load_reverts;
          unwritten_[key] = group->second;
          continue;
        }
        if (store.write(group->second)) {
          ++stats_.load_reverts;
          ++stats_.applied;
          it->second = group->second;
          unwritten_.erase(key);
          continue;
        }
        // The game takes no write of it (a player's own item): it is not
        // the group's to put back.
        note_write_failure(store, key, "diff own item");
        group_.erase(group);
        group_before_.erase(key);
      }
    }
    if (now->value == 0 && (pickups_.contains(key) || one_way_.contains(key)) && !restate_.contains(key)) {
      ++stats_.pickup_resets;  // the game reset it (a scene change): ours only
      continue;
    }
    if (!restate_.contains(key) && hold_reset(store, key, before, *now, it->second)) {
      continue;  // rows 136/137: the replaced save's value, written back by the game itself
    }
    if (const auto cap = max_caps_.find(key);
        cap != max_caps_.end() && !restate_.contains(key) && before.kind == protocol::FlagKind::int32 &&
        now->kind == protocol::FlagKind::int32 && as_int(now->value) > as_int(before.value) &&
        as_int(now->value) > cap->second && store.is_max(key)) {
      // Past the cap (cap_max: a second pickup of a boss's one heart
      // container): put back, never sent. Row 181: the put-back starts (or
      // goes on with) a cap hold, so the object walk lowers the game's live
      // copy (Link's Life component) to it; else the game writes its higher
      // max back at once and the two fight for ever.
      FlagEntry back = before;
      back.key = key;
      back.value = as_bits((std::max)(as_int(before.value), std::int64_t{cap->second}));
      CapHold& hold = cap_holds_[key];
      if (hold.made_at == 0) hold.made_at = frames_ != 0 ? frames_ : 1;
      hold.low = static_cast<std::int32_t>(as_int(back.value));
      hold.quiet = 0;
      hold.put_at = frames_;
      if (hold.tries >= kMaxCapTries) {
        // Rows 140/181: refused or undone kMaxCapTries times: left to the game (still never sent) until the value
        // changes again; the hold ends, so the walk does not fight the game either.
        cap_holds_.erase(key);
        ++stats_.max_caps_left;
        pending_.erase(key);
        continue;  // it->second is the game's value now
      }
      ++hold.tries;
      const ProgressCause because(DropCause::put_back, "past the most a player may have (cap)");
      if (store.write_exact(back)) {  // exact: the max rule would keep the higher
        ++stats_.max_caps_kept;
        ++stats_.applied;
        it->second = back;
        pending_.erase(key);
        continue;
      }
      // Not put back now: still never sent. The value before stays the one
      // seen, so the next frame sees the rise again and tries again.
      note_write_failure(store, key, "diff rise", store.holds_exact(back));
      it->second = before;
      continue;
    }
    if (!restate_.contains(key) && before.kind == protocol::FlagKind::int32 &&
        now->kind == protocol::FlagKind::int32 && as_int(now->value) < as_int(before.value) &&
        store.is_max(key)) {
      // A max-rule value our game lowered (MaxLife: the game writes its own
      // hearts back when nothing raised Link's). Every store keeps the higher
      // value, so sending it only brings the higher one back, the game lowers
      // it again, and so on for ever, with a notice and the heal sound each
      // time. Ours alone: not sent, not put back.
      ++stats_.max_drops_kept;
      pending_.erase(key);
      continue;
    }
    if (doubled_ > 0 && frames_ > doubled_until_) doubled_ = 0;  // lapsed
    if (doubled_ > 0 && !restate_.contains(key) && store.is_count(key) && !guards_.contains(key) &&
        before.kind == protocol::FlagKind::int32 && now->kind == protocol::FlagKind::int32 &&
        as_int(now->value) > as_int(before.value)) {
      // A chest another player had opened, opened again here (issue 195):
      // its content counts once for the group. Put back, not sent.
      FlagEntry back = before;
      back.key = key;
      const ProgressCause because(DropCause::put_back, "a chest opened again: its gain counted already (issue 195)");
      if (store.write(back)) {
        --doubled_;
        ++stats_.doubled_gains;
        ++stats_.applied;
        counts_guarded_.push_back(
            CountGuarded{key, static_cast<std::int32_t>(as_int(now->value) - as_int(before.value))});
        it->second = back;
        continue;
      }
      note_write_failure(store, key, "diff gain");  // sent as any gain
    }
    if (const auto g = guards_.find(key); g != guards_.end() &&
                                          before.kind == protocol::FlagKind::int32 &&
                                          now->kind == protocol::FlagKind::int32) {
      // settle_guards() decides what is sent, after every source was seen.
      std::int64_t own = std::int64_t{as_int(now->value)} - as_int(before.value);
      if (const auto a = added_.find(key); a != added_.end()) own -= as_int(a->second.value);
      g->second.own += static_cast<std::int32_t>(own);
      continue;
    }
    if (const auto s = guard_source_.find(key);
        s != guard_source_.end() && before.value == 0 && now->value != 0) {
      Guard& guard = guards_[s->second];
      if (guard.credit == 0) guard.credit_since = frames_;
      ++guard.credit;  // taken in our own game: a gain of its count is real
    } else if (!guards_.empty() && before.value == 0 && now->value != 0 && pickups_.contains(key)) {
      // Row 331: another one-time pickup of ours (a randomizer's chest, pot or freestanding spot may hold a token).
      for (auto& [count, g] : guards_) {
        g.other_credit = std::min(g.other_credit + 1, 64);
        g.other_credit_since = frames_;
      }
    }
    if (role_ == FlagRole::player && containers_.contains(key) && !restate_.contains(key) &&
        !max_caps_.contains(key) && doubled_ == 0 && before.kind == protocol::FlagKind::int32 &&
        now->kind == protocol::FlagKind::int32 && as_int(now->value) > as_int(before.value)) {
      // Row 218 (share_containers): a heart container adds up as a heart piece does. Only the part above the
      // group's maximum is ours: up to it, our game got the group's hearts back (the object walk raised its live
      // copy after the game had written its own lower max back), which is no pickup.
      const std::int64_t floor = (std::max)(std::int64_t{as_int(before.value)},
                                            std::int64_t{group_int(key).value_or(static_cast<std::int32_t>(
                                                as_int(before.value)))});
      if (as_int(now->value) <= floor) {
        ++stats_.container_catch_ups;
        pending_.erase(key);
        continue;
      }
      ++stats_.changes_sent;
      ++stats_.container_deltas;
      changes[key] = FlagEntry{key, protocol::FlagKind::count_delta, as_bits(as_int(now->value) - floor)};
      note_group(*now, &before);  // the group has it once the host adds it: a later catch-up to it is no pickup
      pending_.erase(key);
      continue;
    }
    ++stats_.changes_sent;
    if (store.is_count(key) && !restate_.contains(key)) progress_.record(key, before, *now, true, kOwnSpend);
    if (store.is_count(key) && before.kind == protocol::FlagKind::int32 &&
        now->kind == protocol::FlagKind::int32 && as_int(now->value) < as_int(before.value) &&
        own_count_drops_.size() < kMaxOwnCountDrops) {
      own_count_drops_.push_back(key);  // our game spent one (a key on a door)
    }
    if (role_ == FlagRole::player && store.is_count(key) &&
        before.kind == protocol::FlagKind::int32 && now->kind == protocol::FlagKind::int32) {
      // A count: the change, so a gain here and one elsewhere both count.
      // Not pending: the host's total answers it, and a total written later
      // keeps any change not sent yet (write()).
      changes[key] = FlagEntry{key, protocol::FlagKind::count_delta,
                               as_bits(as_int(now->value) - as_int(before.value))};
      say_gain(key, as_int(before.value), as_int(now->value), 0);
      continue;
    }
    if (role_ == FlagRole::host && store.is_count(key) && before.kind == protocol::FlagKind::int32 &&
        now->kind == protocol::FlagKind::int32) {
      // fix-progress-loss-count-drops-0152: our own change of a count goes as a change too, before the total it is
      // in: numbered and kept by our client until the server has it, as a player's is. The total alone was sent
      // once: lost with a dropped connection, the rejoin took the server's count and our key or its use was gone.
      std::int64_t own = std::int64_t{as_int(now->value)} - as_int(before.value);
      if (const auto a = added_.find(key); a != added_.end()) own -= as_int(a->second.value);
      if (own != 0) {
        own_counts_[key] = FlagEntry{key, protocol::FlagKind::count_delta, as_bits(static_cast<std::int32_t>(own))};
      }
    }
    changes[key] = *now;
    if (role_ == FlagRole::host && !store.is_count(key) && progress_raise(store, key, before, *now)) {
      const auto [u, fresh] = unsure_.try_emplace(key, Unsure{before, frames_});
      if (!fresh && frames_ - u->second.at > kUnsureFrames) u->second.before = before;
      u->second.at = frames_;
    }
    if (store.is_count(key) && !restate_.contains(key)) say_gain(key, as_int(before.value), as_int(now->value), 0);
    if (!store.is_count(key)) note_group(*now, &before);  // sent: the group's value now
    // The game's own change is newer, except a max-rule value it is still
    // below (issue 193: a quest step held in a dungeon while our game takes
    // a lower step of its own): that one is still written later.
    if (const auto u = unwritten_.find(key); u != unwritten_.end() && !held_is_higher(store, u->second, *now)) {
      unwritten_.erase(u);
    }
    if (role_ == FlagRole::player) pending_[key] = *now;
  }
  settle_guards(store, changes);
}

bool FlagWatcher::hold_reset(FlagStore& store, FlagKey key, const FlagEntry& before, const FlagEntry& now,
                             FlagEntry& seen) {
  const auto h = reset_holds_.find(key);
  if (h == reset_holds_.end() || now.kind != protocol::FlagKind::int32 || before.kind != protocol::FlagKind::int32 ||
      as_int(now.value) <= as_int(before.value)) {
    return false;
  }
  if (as_int(now.value) > h->second.high) {
    reset_holds_.erase(h);  // past what our game had: real progress, sent as any rise
    return false;
  }
  h->second.quiet = 0;
  h->second.put_at = frames_;
  pending_.erase(key);
  ++stats_.reset_holds_kept;
  if (h->second.tries >= kMaxCapTries) {
    seen = now;  // row 140: the game refused it a second long: left to it, still never sent
    return true;
  }
  FlagEntry back = now;
  back.key = key;
  back.value = as_bits(h->second.low);
  const ProgressCause because(DropCause::put_back, "our game wrote back what it had before a save load or join");
  if (store.write_exact(back)) {  // exact: the max rule would keep the higher
    ++stats_.applied;
    ++h->second.tries;  // undone again by the game: kMaxCapTries in all, then left to it (still never sent)
    seen = back;
    return true;
  }
  note_write_failure(store, key, "reset hold", store.holds_exact(back));
  ++h->second.tries;
  seen = now;
  return true;
}

void FlagWatcher::age_reset_holds(FlagStore& store, std::uint32_t step) {
  for (auto it = reset_holds_.begin(); it != reset_holds_.end();) {
    const std::optional<FlagEntry> now = store.read(it->first);
    if (it->second.put_at == frames_) {
      ++it;  // put back in this pass: the game has not had a frame to keep or undo it
      continue;
    }
    if (now && now->kind == protocol::FlagKind::int32 && as_int(now->value) == it->second.low) {
      it->second.quiet += static_cast<int>(step);
      if (it->second.quiet >= kResetQuietFrames) {
        if (it->second.awaiting_walk && it->second.waited < kLowerWaitFrames) {
          it->second.waited += static_cast<int>(step);  // row 238: Link's own max not seen lowered yet
        } else {
          it = reset_holds_.erase(it);  // the game keeps the host's save's value: a rise from here is progress
          continue;
        }
      }
    } else {
      it->second.quiet = 0;
    }
    ++it;
  }
}

void FlagWatcher::age_cap_holds(FlagStore& store, std::uint32_t step) {
  for (auto it = cap_holds_.begin(); it != cap_holds_.end();) {
    if (it->second.put_at == frames_) {
      ++it;  // put back in this pass: the game has not had a frame to keep or undo it
      continue;
    }
    const std::optional<FlagEntry> now = store.read(it->first);
    if (!now || now->kind != protocol::FlagKind::int32) {
      ++it;  // not readable now (a load): kept, the window's end clears it
      continue;
    }
    if (as_int(now->value) != it->second.low) {
      const auto seen = last_.find(it->first);
      if (seen != last_.end() && seen->second.kind == protocol::FlagKind::int32 &&
          as_int(seen->second.value) == as_int(now->value)) {
        // Moved, and the watcher has that value (it wrote the group's raise from elsewhere, which the walk must
        // not lower, or the host's save with its own reset hold): the cap hold is over.
        it = cap_holds_.erase(it);
        continue;
      }
      it->second.quiet = 0;  // the game's own write since the diff read: the next pass puts it back
      ++it;
      continue;
    }
    it->second.quiet += static_cast<int>(step);
    if (it->second.quiet >= kResetQuietFrames) {
      it = cap_holds_.erase(it);  // the game keeps the capped value: its live copy follows MaxLife again
      continue;
    }
    ++it;
  }
}

void FlagWatcher::settle_guards(FlagStore& store, Table& changes) {
  const ProgressCause because(DropCause::put_back, "a token another player's take counted already");
  for (auto& [key, g] : guards_) {
    const std::int32_t own = std::exchange(g.own, 0);
    std::int64_t send = 0;  // our own change that goes out
    const auto shift = [&](std::int32_t by) {  // our game's count, not sent
      std::optional<FlagEntry> now = store.read(key);
      if (!now || now->kind != protocol::FlagKind::int32) return false;
      now->key = key;
      now->value = as_bits(std::max<std::int64_t>(std::int64_t{as_int(now->value)} + by, 0));
      if (!store.write(*now)) {
        note_write_failure(store, key, "settle_guards");
        return false;
      }
      last_[key] = *now;
      return true;
    };
    if (own > 0) {
      if (g.held == 0) g.held_since = frames_;
      g.held += own;
    } else if (own < 0) {
      std::int32_t drop = -own;
      const std::int32_t back = std::min(drop, g.held);  // a held gain given back
      g.held -= back;
      drop -= back;
      if (drop > 0 && g.put_back > 0 && frames_ - g.put_back_at <= kGuardHoldFrames) {
        // Given back after we had put it back already: up again, once.
        const std::int32_t up = std::min(drop, g.put_back);
        if (shift(up)) {
          g.put_back -= up;
          drop -= up;
        }
      }
      send -= drop;  // a drop of our own
      if (const std::optional<FlagEntry> now = drop > 0 ? store.read(key) : std::nullopt) {
        FlagEntry had = *now;
        had.value = as_bits(as_int(now->value) + drop);
        progress_.record(key, had, *now, true, kOwnSpend);
      }
    }
    if (g.credit > 0 && g.held == 0 && frames_ - g.credit_since > kGuardHoldFrames) g.credit = 0;
    const std::int32_t matched = std::min(g.held, g.credit);
    g.held -= matched;
    g.credit -= matched;
    send += matched;
    // Row 331: our own other one-time pickup just before (or within the hold) pays for a gain too: any gain when
    // the seed places tokens elsewhere, else only the gains beyond the takes still pending (those are put back).
    if (g.other_credit > 0 && frames_ - g.other_credit_since > kOtherPickupFrames + kGuardHoldFrames) g.other_credit = 0;
    while (!g.others.empty() && frames_ + 1 - g.others.front() > kGuardRecentFrames) g.others.pop_front();
    const std::int32_t payable =
        tokens_anywhere_ ? g.held
                         : std::max<std::int32_t>(0, g.held - static_cast<std::int32_t>(g.others.size()));
    if (payable > 0 && g.other_credit > 0 && g.held_since + kOtherPickupFrames >= g.other_credit_since) {
      const std::int32_t paid = std::min(payable, g.other_credit);
      g.held -= paid;
      g.other_credit -= paid;
      send += paid;
    }
    if (g.held > 0 && frames_ - g.held_since >= kGuardHoldFrames) {
      // Row 331: one put-back per take written here for another player (the one copy of that token that stayed).
      const std::int32_t gain = g.held;
      const std::int32_t back = std::min<std::int32_t>(gain, static_cast<std::int32_t>(g.others.size()));
      g.held = 0;  // before shift(): the write is ours, not a held gain
      if (back > 0 && shift(-back)) {
        for (std::int32_t i = 0; i < back; ++i) g.others.pop_front();
        ++stats_.counts_guarded;
        counts_guarded_.push_back(CountGuarded{key, back});
        g.put_back = back;
        g.put_back_at = frames_;
        send += gain - back;  // more gains than takes: the rest are real
      } else {
        send += gain;  // no take we know of: as any count
      }
    }
    if (send > 0) {
      if (const std::optional<FlagEntry> now = store.read(key)) {
        say_gain(key, as_int(now->value) - g.held - send, as_int(now->value) - g.held, 0);
      }
    }
    if (role_ == FlagRole::player) {
      if (send != 0) {
        changes[key] = FlagEntry{key, protocol::FlagKind::count_delta, as_bits(send)};
        ++stats_.changes_sent;
      }
      continue;
    }
    // The host sends its total, without a gain still held, when the group's
    // changed: our own change sent, or a player's delta added (restate_).
    if (send == 0 && !restate_.contains(key)) continue;
    if (send != 0) {  // our own part as a change, before that total (diff())
      own_counts_[key] = FlagEntry{key, protocol::FlagKind::count_delta, as_bits(static_cast<std::int32_t>(send))};
    }
    std::optional<FlagEntry> now = store.read(key);
    if (!now || now->kind != protocol::FlagKind::int32) continue;
    now->key = key;
    now->value = as_bits(as_int(now->value) - g.held);
    changes[key] = *now;
    ++stats_.changes_sent;
  }
}

void FlagWatcher::send_snapshot(FlagStore& store, std::vector<Outgoing>& out) {
  std::vector<FlagEntry> table;
  table.reserve(shared_.size());
  for (const FlagKey key : shared_.keys()) {
    std::optional<FlagEntry> now = store.read(key);
    if (!now) {
      ++stats_.read_failures;
      continue;
    }
    now->key = key;
    // A gain still held (guard_count) is not the group's yet, as in
    // answer_set: a joiner must not get a count the host may put back.
    if (const auto g = guards_.find(key); g != guards_.end() && g->second.held != 0 &&
        now->kind == protocol::FlagKind::int32) {
      now->value = as_bits(as_int(now->value) - g->second.held);
    }
    table.push_back(*now);
  }
  if (auto parts = protocol::split_snapshot(table)) {
    for (const auto& part : *parts) push(out, part);
  }
}

}  // namespace coop::host
