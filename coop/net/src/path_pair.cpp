#include "coop/net/path_pair.hpp"

#include <algorithm>
#include <utility>

namespace coop::net {

namespace proto = coop::protocol;

PathPair::PathPair(std::uint32_t path, const proto::PathKey& key, std::string first_name, std::uint64_t now_us,
                   bool steam_first)
    : path_(path),
      key_(key),
      first_name_(std::move(first_name)),
      line_at_us_(now_us + kLineUs),
      using_since_us_(now_us),
      steam_first_(steam_first) {
  WayState& first = state(Way::first);
  first.open = true;
  first.opened_us = first.next_us = now_us;
}

void PathPair::set_steam(bool open, std::uint64_t now_us) {
  WayState& s = state(Way::steam);
  if (s.open == open) return;
  s = WayState{};
  s.open = open;
  s.opened_us = s.next_us = now_us;
  std::erase_if(out_, [](const auto& o) { return o.second.way == Way::steam; });
  better_since_us_.reset();
  if (open) return;
  if (moving_ && moving_->to == Way::steam) moving_.reset();
  if (using_ == Way::steam) {   // (its port is gone: the game sends on the first way now, and the server is told so)
    using_ = Way::first;
    using_since_us_ = now_us;
    changed_way(Way::first);
    start_move(Way::first, now_us);
  }
}

void PathPair::note(WayState& s, bool lost) {
  s.recent.push_back(lost);
  if (s.recent.size() > kKept) s.recent.pop_front();
}

std::optional<std::uint32_t> PathPair::median(Way way) const {
  if (state(way).rtt_ms.size() < kMinAnswers) return std::nullopt;
  return stats(way).median_ms;
}

const std::string& PathPair::name(Way way) const {
  static const std::string steam = "Steam";
  return way == Way::first ? first_name_ : steam;
}

void PathPair::changed_way(Way to) {
  if (!steam_first_) return;
  if (to == Way::first) {
    news_ = "coop: net: Steam way lost: back on " + first_name_;
  } else if (std::exchange(was_on_steam_, true)) {
    news_ = "coop: net: Steam way good again: using Steam";
  }
}

void PathPair::start_move(Way to, std::uint64_t now_us) {
  moving_ = Moving{to, now_us, now_us, {}};
}

bool PathPair::silent(Way way, std::uint64_t now_us) const {
  const WayState& s = state(way);
  const std::uint64_t heard = std::max({s.last_answer_us, s.opened_us, using_since_us_});
  if (now_us - heard < kSilentUs) return false;
  // Asks in a row with no answer: the newest lost ones, then the ones still out past their round trip.
  std::size_t missed = 0;
  for (auto it = s.recent.rbegin(); it != s.recent.rend() && *it; ++it) ++missed;
  const auto m = median(way);
  const std::uint64_t grace = std::max<std::uint64_t>(kSilentGraceUs, m ? std::uint64_t{*m} * 2'000 : 0);
  for (const auto& [serial, o] : out_) {
    if (o.way == way && now_us - o.sent_us >= grace) ++missed;
  }
  return missed >= kSilentMissed;
}

// The move rule (design 4.1); kMoveOn false: never called.
void PathPair::decide(std::uint64_t now_us) {
  if (moving_) return;
  const Way cur = using_, oth = other(using_);
  const WayState& c = state(cur);
  const WayState& o = state(oth);
  if (!o.open) {
    better_since_us_.reset();
    return;
  }
  // The way in use went silent while the other answers: at once, whenever the last move was.
  if (silent(cur, now_us) && o.last_answer_us != 0 && now_us - o.last_answer_us < kSilentUs) {
    start_move(oth, now_us);
    return;
  }
  if (steam_first_) {
    decide_steam_first(now_us);
    return;
  }
  const auto cm = median(cur), om = median(oth);
  const auto lost = [](const WayState& s) { return std::count(s.recent.begin(), s.recent.end(), true); };
  const bool better = cm && om && *cm >= *om + kBetterMs && (*cm - *om) * 10 >= *cm && lost(o) <= lost(c);
  if (!better) {
    better_since_us_.reset();
    return;
  }
  if (!better_since_us_) better_since_us_ = now_us;
  if (now_us - *better_since_us_ < kBetterForUs) return;
  if (last_move_us_ && now_us - *last_move_us_ < kMoveEveryUs) return;
  start_move(oth, now_us);
}

// Steam first (Addendum 0151; the silence rule above comes first): Steam whatever the ms, the room as the fallback.
void PathPair::decide_steam_first(std::uint64_t now_us) {
  const auto lost = [](const WayState& s) { return static_cast<std::size_t>(std::count(s.recent.begin(), s.recent.end(), true)); };
  const WayState& st = state(Way::steam);
  const WayState& fi = state(Way::first);
  if (using_ == Way::steam) {
    better_since_us_.reset();
    if (lost(st) >= kSteamLostBack && lost(fi) < lost(st)) start_move(Way::first, now_us);
    return;
  }
  if (st.rtt_ms.size() < kMinAnswers) {
    better_since_us_.reset();
    return;
  }
  if (!last_move_us_) {   // (never moved yet: Steam as soon as it answers, losing no more than the room)
    if (lost(st) <= lost(fi)) start_move(Way::steam, now_us);
    return;
  }
  const bool good = lost(st) <= kSteamGoodLost && st.last_answer_us != 0 && now_us - st.last_answer_us < kSilentUs;
  if (!good) {
    better_since_us_.reset();
    return;
  }
  if (!better_since_us_) better_since_us_ = now_us;
  if (now_us - *better_since_us_ < kBetterForUs) return;
  if (now_us - *last_move_us_ < kMoveEveryUs) return;
  start_move(Way::steam, now_us);
}

std::vector<PathPair::Probe> PathPair::tick(std::uint64_t now_us) {
  for (auto it = out_.begin(); it != out_.end();) {
    if (now_us - it->second.sent_us >= kLostUs) {
      ++state(it->second.way).lost;
      note(state(it->second.way), true);
      it = out_.erase(it);
    } else {
      ++it;
    }
  }
  std::vector<Probe> out;
  for (const Way way : {Way::first, Way::steam}) {
    WayState& s = state(way);
    if (!s.open || now_us < s.next_us) continue;
    s.next_us = now_us + (now_us - s.opened_us < kFastForUs ? kFastUs : kSlowUs);
    if (++serial_ == 0) ++serial_;
    proto::PathProbe p;
    p.kind = proto::ProbeKind::ask;
    p.path = path_;
    p.serial = serial_;
    p.time = now_us;
    out.push_back(Probe{way, proto::encode_probe(p, key_)});
    out_[serial_] = Out{way, now_us};
    ++s.sent;
  }
  if constexpr (kMoveOn) decide(now_us);
  if (moving_ && now_us - moving_->since_us >= kMoveWaitUs) {   // (the server never said "moved": stay; the rule may ask again)
    ++moves_given_up_;
    moving_.reset();
  }
  if (moving_ && now_us >= moving_->next_us && state(moving_->to).open) {
    moving_->next_us = now_us + kFastUs;   // (sent again until "moved": a move probe may be lost too)
    if (++serial_ == 0) ++serial_;
    proto::PathProbe p;
    p.kind = proto::ProbeKind::move;
    p.path = path_;
    p.serial = serial_;
    p.time = now_us;
    out.push_back(Probe{moving_->to, proto::encode_probe(p, key_)});
    moving_->serials.push_back(serial_);
    if (moving_->serials.size() > kKept) moving_->serials.pop_front();
  }
  return out;
}

bool PathPair::receive(Way way, std::span<const std::uint8_t> datagram, std::uint64_t now_us) {
  const auto p = proto::read_probe(datagram, key_);
  if (!p || p->path != path_) return false;
  if (p->kind == proto::ProbeKind::moved) {   // (the server sends on that way now)
    if (!moving_ || moving_->to != way || std::find(moving_->serials.begin(), moving_->serials.end(), p->serial) == moving_->serials.end()) {
      return false;
    }
    if (using_ != way) {
      using_since_us_ = now_us;
      changed_way(way);
    }
    using_ = way;
    last_move_us_ = now_us;
    moving_.reset();
    better_since_us_.reset();
    ++moves_;
    state(way).last_answer_us = now_us;
    return true;
  }
  if (p->kind != proto::ProbeKind::answer) return false;
  const auto it = out_.find(p->serial);
  // Only an ask of ours still waiting, answered on the way it went, with the time it carried.
  if (it == out_.end() || it->second.way != way || it->second.sent_us != p->time || now_us < p->time) return false;
  out_.erase(it);
  WayState& s = state(way);
  s.rtt_ms.push_back(static_cast<std::uint32_t>((now_us - p->time + 500) / 1000));
  if (s.rtt_ms.size() > kKept) s.rtt_ms.pop_front();
  ++s.answered;
  s.last_answer_us = now_us;
  note(s, false);
  return true;
}

PathPair::WayStats PathPair::stats(Way way) const {
  const WayState& s = state(way);
  WayStats w;
  w.open = s.open;
  w.sent = s.sent;
  w.answered = s.answered;
  w.lost = s.lost;
  w.recent_lost = static_cast<std::size_t>(std::count(s.recent.begin(), s.recent.end(), true));
  if (!s.rtt_ms.empty()) {
    std::vector<std::uint32_t> v(s.rtt_ms.begin(), s.rtt_ms.end());
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    w.median_ms = v[v.size() / 2];
  }
  return w;
}

std::string PathPair::text() const {
  const auto part = [this](Way way, const std::string& name) {
    const WayStats w = stats(way);
    std::string out = name + " ";
    if (!w.open) return out + "not open";
    out += w.median_ms ? std::to_string(*w.median_ms) + " ms" : std::string("no answer");
    if (w.lost > 0) out += " (" + std::to_string(w.lost) + " of " + std::to_string(w.sent) + " lost)";
    return out;
  };
  return "coop: net: ways: " + part(Way::first, first_name_) + ", " + part(Way::steam, "Steam") + ": using " + name(using_) +
         (steam_first_ && using_ == Way::steam ? " (Steam first)" : "");
}

std::optional<std::string> PathPair::line(std::uint64_t now_us) {
  if (now_us < line_at_us_) return std::nullopt;
  line_at_us_ = now_us + kLineUs;
  return text();
}

}  // namespace coop::net
