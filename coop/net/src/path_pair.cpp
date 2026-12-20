#include "coop/net/path_pair.hpp"

#include <algorithm>
#include <utility>

namespace coop::net {

namespace proto = coop::protocol;

PathPair::PathPair(std::uint32_t path, const proto::PathKey& key, std::string first_name, std::uint64_t now_us)
    : path_(path), key_(key), first_name_(std::move(first_name)), line_at_us_(now_us + kLineUs), using_since_us_(now_us) {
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

void PathPair::start_move(Way to, std::uint64_t now_us) {
  moving_ = Moving{to, now_us, now_us, {}};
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
  const std::uint64_t heard = std::max({c.last_answer_us, c.opened_us, using_since_us_});
  if (now_us - heard >= kSilentUs && o.last_answer_us != 0 && now_us - o.last_answer_us < kSilentUs) {
    start_move(oth, now_us);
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
    if (using_ != way) using_since_us_ = now_us;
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
  return "coop: net: ways: " + part(Way::first, first_name_) + ", " + part(Way::steam, "Steam") + ": using " + name(using_);
}

std::optional<std::string> PathPair::line(std::uint64_t now_us) {
  if (now_us < line_at_us_) return std::nullopt;
  line_at_us_ = now_us + kLineUs;
  return text();
}

}  // namespace coop::net
