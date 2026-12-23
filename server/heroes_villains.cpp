// SPDX-License-Identifier: GPL-3.0-or-later
#include "heroes_villains.hpp"

#include <algorithm>
#include <utility>

namespace coop::server {

using namespace coop::protocol;

namespace {
constexpr std::uint64_t kSecondUs = 1'000'000;
HvSide other(HvSide s) { return s == HvSide::hero ? HvSide::villain : HvSide::hero; }
}  // namespace

const HvSettings& HeroesVillains::rules() const {
  return phase_ == RoundPhase::running ? round_settings_ : settings_;
}

HvSide HeroesVillains::side(std::uint8_t player) const { return on() ? staged_side(player) : HvSide::hero; }

HvSide HeroesVillains::staged_side(std::uint8_t player) const {
  auto it = players_.find(player);
  return !wanted_ || it == players_.end() ? HvSide::hero : it->second.side;
}

bool HeroesVillains::possessing(std::uint8_t player) const { return possession(player).has_value(); }

std::optional<ObjectId> HeroesVillains::possession(std::uint8_t player) const {
  auto it = players_.find(player);
  return it == players_.end() ? std::nullopt : it->second.taken;
}

std::uint8_t HeroesVillains::left(std::uint8_t player) const {
  auto it = players_.find(player);
  if (it == players_.end()) return kHvUnlimited;
  return it->second.side == HvSide::hero ? it->second.hero_left : it->second.villain_left;
}

void HeroesVillains::place(std::uint8_t player, const std::string& scene) {
  auto it = players_.find(player);
  if (it != players_.end()) it->second.scene = scene;
}

bool HeroesVillains::swap_sides(std::uint64_t now_us) {
  std::size_t places = villains();
  std::vector<std::pair<std::uint64_t, std::uint8_t>> order;
  for (const auto& [n, p] : players_) order.emplace_back(p.villain_since, n);  // 0: never a Villain
  std::sort(order.begin(), order.end());
  bool changed = false;
  for (const auto& [since, n] : order) {
    const HvSide to = places > 0 ? HvSide::villain : HvSide::hero;
    if (places > 0) --places;
    players_[n].wants.reset();
    if (players_[n].side == to) continue;
    become(n, to, SideReason::taken, now_us);
    changed = true;
  }
  return changed;
}

std::size_t HeroesVillains::villain_cap() const {
  if (settings_.villains != 0) return settings_.villains;
  return std::max<std::size_t>(1, players_.size() / 3);
}

std::uint8_t HeroesVillains::villains() const {
  return static_cast<std::uint8_t>(
      std::count_if(players_.begin(), players_.end(), [](const auto& e) { return e.second.side == HvSide::villain; }));
}

std::size_t HeroesVillains::here(HvSide side) const {
  return static_cast<std::size_t>(std::count_if(players_.begin(), players_.end(), [side](const auto& e) {
    return e.second.side == side && !e.second.dropped_at;
  }));
}

std::uint16_t HeroesVillains::cooldown_tenths(const Player& p, std::uint64_t now_us) const {
  if (now_us >= p.cooldown_until) return 0;
  return static_cast<std::uint16_t>(std::min<std::uint64_t>(65535, (p.cooldown_until - now_us + 99'999) / 100'000));
}

SideState HeroesVillains::side_state() const {
  SideState s;
  for (const auto& [n, p] : players_) s.players.push_back({n, p.side, p.reason});
  return s;
}

RoundState HeroesVillains::round_state(std::uint64_t now_us) const {
  RoundState s;
  s.phase = phase_;
  s.winner = phase_ == RoundPhase::ended ? winner_ : RoundWinner::none;
  s.goal = rules().goal;
  if (phase_ == RoundPhase::running && round_end_us_ > now_us) {
    s.seconds_left = static_cast<std::uint16_t>(
        std::min<std::uint64_t>(kMaxRoundSeconds, (round_end_us_ - now_us + kSecondUs - 1) / kSecondUs));
  }
  for (const auto& [n, p] : players_) s.players.push_back({n, left(n)});
  return s;
}

void HeroesVillains::tell_sides(HvResult& r) const { r.out.push_back({0, side_state()}); }

void HeroesVillains::tell_round(HvResult& r, std::uint64_t now_us) {
  round_told_us_ = now_us;
  r.out.push_back({0, round_state(now_us)});
}

void HeroesVillains::refill() {
  const std::uint8_t respawns = hv_hero_respawns(rules());
  for (auto& [n, p] : players_) {
    p.hero_left = respawns;
    p.villain_left = rules().villain_lives;
    p.out = p.dropped_out = false;
    p.forfeit = false;
    p.away_since.reset();
  }
  for (Gone& g : gone_) g.player.villain_left = rules().villain_lives;
}

double HeroesVillains::malice_points(const Player& p, std::uint64_t now_us) const {
  double m = p.malice;
  if (!p.dropped_at && rules().malice_s > 0 && now_us > p.malice_at) {
    m += static_cast<double>(now_us - p.malice_at) * kHvMaliceRaise / (rules().malice_s * double(kSecondUs));
  }
  return std::min<double>(m, kHvMaliceMax);
}

void HeroesVillains::add_malice(Player& p, double points, std::uint64_t now_us) {
  p.malice = std::min<double>(malice_points(p, now_us) + points, kHvMaliceMax);
  p.malice_at = now_us;
}

void HeroesVillains::start_malice(Player& p, std::uint64_t now_us) const {
  p.malice = rules().malice_start * double(kHvMaliceRaise);
  p.malice_at = now_us;
  p.malice_told.reset();  // (a new meter is told though the number of raises is the old one's)
}

void HeroesVillains::tell_malice(HvResult& r, std::uint64_t now_us) {
  for (auto& [n, p] : players_) {
    if (p.dropped_at) continue;  // (told once back)
    if (!on() || !rules().malice || p.side != HvSide::villain) {
      p.malice_told.reset();
      continue;
    }
    const std::uint16_t points = malice(n, now_us);
    const std::uint16_t raises = points / kHvMaliceRaise;
    if (p.malice_told == raises) continue;
    p.malice_told = raises;
    r.out.push_back({n, MaliceState{n, points, 0, PossessReason::none}});
  }
}

std::uint16_t HeroesVillains::malice(std::uint8_t player, std::uint64_t now_us) const {
  auto it = players_.find(player);
  if (!on() || !rules().malice || it == players_.end() || it->second.side != HvSide::villain) return 0;
  return static_cast<std::uint16_t>(malice_points(it->second, now_us));
}

void HeroesVillains::hurt(std::uint8_t attacker, std::uint8_t victim, std::uint64_t now_us) {
  auto it = players_.find(attacker);
  if (!on() || it == players_.end() || it->second.side != HvSide::villain || side(victim) != HvSide::hero) return;
  Player& p = it->second;
  if (p.hurt_at && now_us < *p.hurt_at + kSecondUs) return;
  p.hurt_at = now_us;
  add_malice(p, rules().malice_hit_pct, now_us);
}

bool HeroesVillains::spend_malice(std::uint8_t player, std::uint64_t now_us) {
  if (malice(player, now_us) < kHvMaliceRaise) return false;
  add_malice(players_[player], -double(kHvMaliceRaise), now_us);
  return true;
}

bool HeroesVillains::raise_due(std::uint8_t player, std::uint64_t now_us) {
  auto it = players_.find(player);
  if (it == players_.end()) return false;
  Player& p = it->second;
  if (p.raise_at && now_us < *p.raise_at + kRaiseGapUs) return false;
  p.raise_at = now_us;
  return true;
}

PossessReason HeroesVillains::check_raise(std::uint8_t player, std::string_view kind, const HvTarget& t,
                                          std::uint64_t now_us) const {
  if (!on() || !rules().malice) return PossessReason::mode_off;
  auto it = players_.find(player);
  if (it == players_.end() || it->second.side != HvSide::villain) return PossessReason::not_villain;
  const Player& p = it->second;
  if (p.villain_left == 0) return PossessReason::lives_spent;
  if (p.taken) return PossessReason::taken;
  if (t.outside || t.boss_room || t.busy) return PossessReason::event_or_boss_room;
  if (!hv_kind(kind)) return PossessReason::kind;
  if (!t.in_reach) return PossessReason::range;
  if (near_hero(t)) return PossessReason::near_hero;
  if (malice(player, now_us) < kHvMaliceRaise) return PossessReason::no_malice;
  return PossessReason::none;
}

HvResult HeroesVillains::raise_answer(std::uint8_t player, std::uint8_t ask, PossessReason why, std::uint64_t now_us) {
  HvResult r;
  if (why == PossessReason::none && !spend_malice(player, now_us)) why = PossessReason::no_malice;
  const std::uint16_t points = malice(player, now_us);
  if (why == PossessReason::none) players_[player].malice_told = points / kHvMaliceRaise;  // (the answer tells it)
  r.out.push_back({player, MaliceState{player, points, ask, why}});
  return r;
}

bool HeroesVillains::near_hero(const HvTarget& t) const {
  return (settings_.near_m > 0 && t.hero_m && *t.hero_m <= settings_.near_m) ||
         (t.shielded_m && *t.shielded_m <= std::max<double>(settings_.near_m, kShieldTakeM));
}

void HeroesVillains::become(std::uint8_t player, HvSide side, SideReason why, std::uint64_t now_us) {
  Player& p = players_[player];
  if (side == HvSide::villain && p.side != HvSide::villain) {
    p.villain_since = ++order_;
    start_malice(p, now_us);
  }
  if (side != p.side) p.out = p.dropped_out = false;  // taken out as the other side says nothing now
  p.side = side;
  p.reason = why;
  p.wants.reset();
  p.infected = false;
}

void HeroesVillains::release(std::uint8_t player, PossessReason why, std::uint8_t cooldown_s, std::uint64_t now_us,
                             HvResult& r) {
  auto it = players_.find(player);
  if (it == players_.end() || !it->second.taken) return;
  Player& p = it->second;
  p.cooldown_until = std::max(p.cooldown_until, now_us + cooldown_s * kSecondUs);
  PossessState m{player, *p.taken, p.epoch, PossessStatus::released, why, 0, cooldown_tenths(p, now_us)};
  r.unlock.push_back(*p.taken);
  p.taken.reset();
  r.out.push_back({0, m});
}

HvResult HeroesVillains::set_settings(const HvSettings& wanted, std::uint64_t now_us) {
  HvResult r;
  const HvSettings was = settings_;
  const bool was_wanted = wanted_;
  if (phase_ != RoundPhase::running) {
    for (auto& [n, p] : players_) add_malice(p, 0, now_us);  // the time so far counts at the old rate
  }
  // design-hv-setup-menu-0144: "on" stages the mode; it is in force only once the host's Start passed (start()).
  wanted_ = wanted.on;
  if (!wanted_) {
    started_ = false;
    place_.clear();
    gone_.clear();
  }
  HvSettings s = wanted;
  s.on = wanted_ && started_;
  settings_ = s;
  if (!wanted_) {
    if (!was_wanted) return r;
    for (auto& [n, p] : players_) {
      release(n, PossessReason::mode_off, 0, now_us, r);
      become(n, HvSide::hero, SideReason::mode_off, now_us);
    }
    phase_ = RoundPhase::none;
    winner_ = RoundWinner::none;
    tell_sides(r);
    tell_round(r, now_us);
    return r;
  }
  if (!was_wanted) {  // staged: everyone starts a Hero, with full counts
    for (auto& [n, p] : players_) {
      become(n, HvSide::hero, SideReason::taken, now_us);
      p.cooldown_until = 0;
    }
    phase_ = RoundPhase::none;
    winner_ = RoundWinner::none;
    refill();
    tell_sides(r);
    tell_round(r, now_us);
    return r;
  }
  // Who picks changed: switches still waiting were asked under the other rule.
  if (was.host_sides != s.host_sides) {
    for (auto& [n, p] : players_) p.wants.reset();
  }
  // Rounds turned off: a running round is over, no winner (nothing else could end it).
  if (!s.rounds && phase_ == RoundPhase::running) end_round(RoundWinner::none, now_us, r);
  // The host lowered the number: the newest Villains become Heroes (in a running round, at its end).
  const bool lowered = phase_ != RoundPhase::running && lower_villains(now_us, r);
  if (lowered) tell_sides(r);
  // New counts take effect at once in free play, at the next round in a running one.
  const bool counts = was.villain_lives != s.villain_lives || hv_hero_respawns(was) != hv_hero_respawns(s);
  if (phase_ != RoundPhase::running && (counts || lowered)) {
    if (counts) refill();
    tell_round(r, now_us);
  }
  if (phase_ == RoundPhase::running) check_end(now_us, r);
  return r;
}

HvResult HeroesVillains::start(std::uint8_t flags, std::uint64_t now_us) {
  HvResult r;
  if (!wanted_ || started_) return r;
  started_ = true;
  settings_.on = true;
  ++setup_number_;
  setup_flags_ = flags;
  place_ = protocol::hv_place_ok(settings_.place) ? settings_.place : std::string();  // (the Session refused a bad one)
  for (auto& [n, p] : players_) {
    p.cooldown_until = 0;
    p.wants.reset();
    if (p.side == HvSide::villain) start_malice(p, now_us);  // (the time staged earned nothing)
  }
  phase_ = RoundPhase::none;
  winner_ = RoundWinner::none;
  refill();
  tell_sides(r);
  tell_round(r, now_us);
  return r;
}

HvResult HeroesVillains::stop(std::uint64_t now_us) {
  HvResult r;
  if (!started_) return r;
  for (auto& [n, p] : players_) release(n, PossessReason::mode_off, 0, now_us, r);
  started_ = false;
  settings_.on = false;
  place_.clear();
  gone_.clear();
  phase_ = RoundPhase::none;
  winner_ = RoundWinner::none;
  tell_sides(r);
  tell_round(r, now_us);
  return r;
}

std::optional<HeroesVillains::Gone> HeroesVillains::take_gone(const HvWho& who) {
  const auto it = std::find_if(gone_.begin(), gone_.end(), [&](const Gone& g) {
    return std::find_first_of(g.who.begin(), g.who.end(), who.begin(), who.end()) != g.who.end();
  });
  if (it == gone_.end()) return std::nullopt;
  Gone g = std::move(*it);
  gone_.erase(it);
  return g;
}

// The place of one who left may have gone meanwhile: to a newer Villain, or with a number the host lowered. The
// automatic number falling as players leave puts nobody out (villain_cap). `taken`: the places in use.
bool HeroesVillains::place_gone(const Gone& g, std::size_t taken) const {
  if (settings_.host_sides || taken < villain_cap()) return false;
  return settings_.villains != 0 || std::any_of(players_.begin(), players_.end(), [&](const auto& e) {
           return e.second.side == HvSide::villain && e.second.villain_since > g.order;
         });
}

HvResult HeroesVillains::join(std::uint8_t player, std::uint64_t now_us, const HvWho& who) {
  HvResult r;
  Player p;
  p.hero_left = hv_hero_respawns(rules());
  p.villain_left = rules().villain_lives;
  if (const auto gone = take_gone(who); gone && on()) {
    // In a round no side is picked: whose place had gone was dropped as it started (round_from).
    const Player& was = gone->player;
    if (phase_ != RoundPhase::running && place_gone(*gone, villains())) {
      p.reason = SideReason::villains_full;
    } else {
      p.side = HvSide::villain;
      p.reason = was.reason;
      p.villain_since = was.villain_since;
      p.wants = was.wants;
      p.infected = was.infected;
      p.villain_left = was.villain_left;
      p.cooldown_until = was.cooldown_until;
      p.malice = was.malice;
      p.malice_at = now_us;  // (the time away earned nothing)
      p.banished = was.banished;
      p.taken_out = was.taken_out;
    }
  }
  players_[player] = p;
  if (wanted_) tell_in(player, now_us, r);
  return r;
}

void HeroesVillains::tell_in(std::uint8_t player, std::uint64_t now_us, HvResult& r) {
  tell_sides(r);
  tell_round(r, now_us);
  for (const auto& [n, other] : players_) {  // takes already running: who is in which enemy
    if (!other.taken) continue;
    r.out.push_back(
        {player, PossessState{n, *other.taken, other.epoch, PossessStatus::possessed, PossessReason::none, 0, 0,
                              other.revealed}});
  }
}

HvResult HeroesVillains::away(std::uint8_t player, std::uint64_t now_us) {
  HvResult r;
  auto it = players_.find(player);
  if (it == players_.end() || it->second.dropped_at) return r;
  release(player, PossessReason::none, 0, now_us, r);
  Player& p = it->second;
  add_malice(p, 0, now_us);  // the time up to the drop
  p.dropped_at = now_us;
  if (p.dropped_as) {  // (dropped again before its game told its state: still the first drop's)
    p.dbno = *p.dropped_as;
    p.out = p.dropped_out;
    p.dropped_as.reset();
  }
  check_end(now_us, r);  // a Villain on no life that was still in its last enemy
  return r;
}

HvResult HeroesVillains::back(std::uint8_t player, std::uint64_t now_us, const HvWho& who) {
  auto it = players_.find(player);
  if (it == players_.end() || !it->second.dropped_at) return join(player, now_us, who);
  HvResult r;
  Player& p = it->second;
  const std::uint64_t gone = now_us - *p.dropped_at;
  p.dropped_at.reset();
  p.malice_at = now_us;
  p.malice_told.reset();
  if (p.away_since) *p.away_since += gone;
  p.status = 0;
  p.revealed = false;
  if (p.dbno != DbnoState::up) {
    p.dropped_as = p.dbno;
    p.dropped_out = p.out;
    p.dbno = DbnoState::up;
    p.out = false;
    if (phase_ != RoundPhase::running) p.wants.reset();  // (waited for a word that it is up, which may never come)
  }
  if (wanted_) tell_in(player, now_us, r);
  return r;
}

HvResult HeroesVillains::leave(std::uint8_t player, std::uint64_t now_us, const HvWho& who) {
  HvResult r;
  if (!players_.contains(player)) return r;
  release(player, PossessReason::none, 0, now_us, r);
  if (Player& p = players_[player]; on() && p.side == HvSide::villain && !who.empty()) {
    add_malice(p, 0, now_us);  // (settles the time so far)
    take_gone(who);
    if (gone_.size() >= kMaxGone) gone_.erase(gone_.begin());
    gone_.push_back({who, p, order_});
  }
  players_.erase(player);
  if (!wanted_) return r;
  tell_sides(r);
  const RoundPhase before = phase_;
  check_end(now_us, r);
  // The last Villain left: nobody can join the Villains until the round ends, so it ends, no winner.
  if (phase_ == RoundPhase::running && villains() == 0) end_round(RoundWinner::none, now_us, r);
  if (phase_ == before) tell_round(r, now_us);  // (an end told it)
  return r;
}

HvResult HeroesVillains::pick(std::uint8_t player, std::uint8_t side, std::uint64_t now_us) {
  HvResult r;
  auto it = players_.find(player);
  if (it == players_.end()) return r;
  Player& p = it->second;
  auto answer = [&](SideReason why) {
    SideState s = side_state();
    for (SideEntry& e : s.players) {
      if (e.player == player) e.reason = why;
    }
    r.out.push_back({player, s});
  };
  if (!wanted_) {
    answer(SideReason::mode_off);
    return r;
  }
  if (settings_.host_sides) {
    answer(SideReason::host_picks);
    return r;
  }
  const HvSide want = side == kHvSideOther ? other(p.side) : static_cast<HvSide>(side);
  if (want == p.side) {
    p.wants.reset();
    answer(p.reason);
    return r;
  }
  const auto infected = std::count_if(players_.begin(), players_.end(), [](const auto& e) { return e.second.infected; });
  if (want == HvSide::villain && static_cast<std::size_t>(villains() - infected) >= villain_cap()) {  // (the infected take no place)
    answer(SideReason::villains_full);
    return r;
  }
  if (phase_ == RoundPhase::running) {  // a switch would break the round's goal: at its end
    p.wants = want;
    answer(SideReason::round_running);
    return r;
  }
  if (p.side == HvSide::hero && p.dbno != DbnoState::up) {  // a downed Hero switches once up
    p.wants = want;
    answer(SideReason::downed);
    return r;
  }
  release(player, PossessReason::none, 0, now_us, r);
  become(player, want, SideReason::taken, now_us);
  tell_sides(r);
  tell_round(r, now_us);
  check_end(now_us, r);
  return r;
}

HvResult HeroesVillains::assign(std::uint8_t player, std::uint8_t side, std::uint64_t now_us) {
  HvResult r;
  auto it = players_.find(player);
  if (it == players_.end() || !wanted_ || !settings_.host_sides) return r;
  Player& p = it->second;
  const HvSide want = side == kHvSideOther ? other(p.side) : static_cast<HvSide>(side);
  if (want == p.side) {
    p.wants.reset();
    return r;
  }
  if (p.side == HvSide::hero && p.dbno != DbnoState::up) {
    p.wants = want;
    SideState s = side_state();
    for (SideEntry& e : s.players) {
      if (e.player == player) e.reason = SideReason::downed;
    }
    r.out.push_back({player, s});
    return r;
  }
  release(player, PossessReason::none, 0, now_us, r);
  become(player, want, SideReason::taken, now_us);
  tell_sides(r);
  tell_round(r, now_us);
  check_end(now_us, r);
  return r;
}

HvResult HeroesVillains::dbno(std::uint8_t player, DbnoState state, std::uint64_t now_us) {
  HvResult r;
  auto it = players_.find(player);
  if (it == players_.end()) return r;
  Player& p = it->second;
  const DbnoState before = p.dbno;
  p.dbno = state;
  if (const auto old = std::exchange(p.dropped_as, std::nullopt); old && *old == state) {  // back(): nothing new
    p.out = p.dropped_out;
    check_end(now_us, r);
    return r;
  }
  if (before != DbnoState::up && state == DbnoState::up) p.grace_until = now_us + rules().grace_s * 1'000'000ull;
  if (!on() || p.side != HvSide::hero || before == state) return r;
  if (phase_ == RoundPhase::running && state == DbnoState::spectating && p.taken_out < 255) ++p.taken_out;
  if (state == DbnoState::spectating && p.hero_left != kHvUnlimited) {
    if (p.hero_left == 0) {
      p.out = true;  // spectates with no respawn
    } else {
      --p.hero_left;
    }
    tell_round(r, now_us);
  }
  // Infection: taken out (no respawn left; with none to start with, any downing) joins the Villains.
  if (phase_ == RoundPhase::running && rules().infection &&
      (p.out || (state != DbnoState::up && hv_hero_respawns(rules()) == 0))) {
    const bool asked = p.wants == HvSide::villain;  // (asked for Villain after this round: stays one)
    become(player, HvSide::villain, SideReason::infected, now_us);
    p.infected = !asked;
    tell_sides(r);
    tell_round(r, now_us);
    check_end(now_us, r);
    return r;
  }
  if (state == DbnoState::up) {
    p.out = false;
    if (p.wants && (phase_ != RoundPhase::running || settings_.host_sides)) {
      const HvSide want = *p.wants;
      p.wants.reset();
      if (want != HvSide::villain || settings_.host_sides || villains() < villain_cap()) {
        become(player, want, SideReason::taken, now_us);
        tell_sides(r);
        tell_round(r, now_us);
      }
    }
  }
  check_end(now_us, r);
  return r;
}

PossessReason HeroesVillains::check_take(std::uint8_t player, const ObjectId& id, std::string_view kind,
                                         const HvTarget& t, std::uint64_t now_us) const {
  if (!on()) return PossessReason::mode_off;
  auto it = players_.find(player);
  if (it == players_.end() || it->second.side != HvSide::villain) return PossessReason::not_villain;
  const Player& p = it->second;
  if (p.villain_left == 0) return PossessReason::lives_spent;
  if (now_us < p.cooldown_until) return PossessReason::cooldown;
  if (p.taken) return PossessReason::taken;
  if (t.outside) return PossessReason::event_or_boss_room;
  if (t.boss_room) return PossessReason::event_or_boss_room;  // nothing there, the boss's minions later
  if (!hv_kind(kind)) return PossessReason::kind;
  if (!t.known || t.dead) return PossessReason::dead_or_gone;
  if (t.boss_or_group) return PossessReason::boss_or_group;
  for (const auto& [n, other] : players_) {
    if (other.taken == id) return PossessReason::taken;
  }
  if (!t.in_reach) return PossessReason::range;
  if (t.busy) return PossessReason::event_or_boss_room;
  if (near_hero(t)) return PossessReason::near_hero;
  if (t.engaged) return PossessReason::engaged;
  return PossessReason::none;
}

HvResult HeroesVillains::took(std::uint8_t player, const ObjectId& id, std::uint16_t epoch, std::uint64_t /*now_us*/) {
  HvResult r;
  Player& p = players_[player];
  p.taken = id;
  p.epoch = epoch;
  p.revealed = false;
  p.hit_until = 0;
  for (auto& [n, other] : players_) {
    if (other.left == id) other.left.reset();  // someone's again
  }
  r.out.push_back({0, PossessState{player, id, epoch, PossessStatus::possessed, PossessReason::none, 0, 0}});
  return r;
}

HvResult HeroesVillains::refused(std::uint8_t player, const ObjectId& id, PossessReason why,
                                 std::uint64_t now_us) const {
  HvResult r;
  std::uint16_t tenths = 0;
  if (auto it = players_.find(player); it != players_.end()) tenths = cooldown_tenths(it->second, now_us);
  r.out.push_back({player, PossessState{player, id, 0, PossessStatus::refused, why, 0, tenths}});
  return r;
}

bool HeroesVillains::from_owner(std::uint8_t player, const PossessState& m, std::uint64_t now_us, HvResult& r) {
  auto it = players_.find(player);
  if (!on() || it == players_.end() || !it->second.taken || *it->second.taken != m.id) return false;
  if (m.status != PossessStatus::released && m.status != PossessStatus::died) return false;
  Player& p = it->second;
  // Its own press (reason none) just after a hit: it stays in. Told so, to that game alone.
  if (m.status == PossessStatus::released && m.reason == PossessReason::none && now_us < p.hit_until) {
    r.out.push_back(
        {player, PossessState{player, m.id, p.epoch, PossessStatus::possessed, PossessReason::none, 0, 0, p.revealed}});
    return true;
  }
  PossessState out = m;
  out.player_number = player;
  out.epoch = p.epoch;
  std::uint8_t cooldown_s = rules().leave_s;
  if (m.status == PossessStatus::died) {
    cooldown_s = rules().eject_s;
    // The kill is a Hero's: anyone else is nobody.
    auto killer = players_.find(m.killer);
    if (killer == players_.end() || killer->second.side != HvSide::hero) out.killer = 0;
    add_malice(p, rules().malice_loss_pct, now_us);
    if (phase_ == RoundPhase::running && out.killer != 0 && players_[out.killer].banished < 255) {
      ++players_[out.killer].banished;
    }
    if (p.villain_left != kHvUnlimited && p.villain_left > 0) --p.villain_left;
  } else {
    out.killer = 0;
    p.left = m.id;
    p.left_at = now_us;
  }
  p.cooldown_until = std::max(p.cooldown_until, now_us + cooldown_s * kSecondUs);
  out.cooldown_tenths = cooldown_tenths(p, now_us);
  r.unlock.push_back(*p.taken);
  p.taken.reset();
  r.out.push_back({0, out});
  if (m.status == PossessStatus::died && p.villain_left != kHvUnlimited) tell_round(r, now_us);
  check_end(now_us, r);
  return true;
}

HvResult HeroesVillains::gone(std::uint8_t player, std::uint64_t now_us) {
  HvResult r;
  release(player, PossessReason::dead_or_gone, rules().leave_s, now_us, r);
  return r;
}

bool HeroesVillains::lower_villains(std::uint64_t now_us, HvResult& r) {
  bool lowered = false;
  while (!settings_.host_sides && villains() > villain_cap()) {   // (the host's picks override the number)
    auto newest = players_.end();
    for (auto it = players_.begin(); it != players_.end(); ++it) {
      if (it->second.side == HvSide::villain &&
          (newest == players_.end() || it->second.villain_since > newest->second.villain_since)) {
        newest = it;
      }
    }
    release(newest->first, PossessReason::none, 0, now_us, r);
    become(newest->first, HvSide::hero, SideReason::lowered, now_us);
    lowered = true;
  }
  return lowered;
}

bool HeroesVillains::apply_wants(std::uint64_t now_us) {
  bool changed = false;
  for (const HvSide pass : {HvSide::hero, HvSide::villain}) {  // Villains leaving free their places first
    for (auto& [n, p] : players_) {
      if (p.wants != pass || (p.side == HvSide::hero && p.dbno != DbnoState::up)) continue;
      if (pass == HvSide::villain && !settings_.host_sides && villains() >= villain_cap()) {
        p.wants.reset();
        continue;
      }
      become(n, pass, SideReason::taken, now_us);
      changed = true;
    }
  }
  return changed;
}

void HeroesVillains::end_round(RoundWinner w, std::uint64_t now_us, HvResult& r) {
  for (auto& [n, p] : players_) add_malice(p, 0, now_us);  // the round's rate, up to its end
  phase_ = RoundPhase::ended;
  winner_ = w;
  for (auto& [n, p] : players_) release(n, PossessReason::none, 0, now_us, r);
  bool back = false;
  for (auto& [n, p] : players_) {  // the infected are Heroes again
    if (!p.infected) continue;
    become(n, HvSide::hero, SideReason::taken, now_us);
    back = true;
  }
  // Of those away: the infected, and a Villain who asked out, come back as Heroes.
  std::erase_if(gone_, [](const Gone& g) { return g.player.infected || g.player.wants == HvSide::hero; });
  area_.clear();
  const bool swap = round_settings_.swap_sides && !settings_.host_sides && w != RoundWinner::none;
  // Else first: a Villain who asked out counts toward a lowered number.
  const bool switched = swap ? swap_sides(now_us) : apply_wants(now_us);
  if (lower_villains(now_us, r) || switched || back) tell_sides(r);
  refill();
  tell_round(r, now_us);
  if (round_settings_.score && on()) {  // (after the end's ROUND_STATE: the score follows the winner)
    HvScore s;
    for (const auto& [n, p] : players_) {
      if (p.banished != 0 || p.taken_out != 0) s.players.push_back({n, p.banished, p.taken_out});
    }
    if (!s.players.empty()) r.out.push_back({0, s});
  }
}

void HeroesVillains::check_end(std::uint64_t now_us, HvResult& r) {
  if (phase_ != RoundPhase::running) return;
  bool heroes = false;
  bool heroes_lost = true;
  bool villains_any = false;
  bool villains_banished = true;
  for (const auto& [n, p] : players_) {
    if (p.side == HvSide::hero) {
      heroes = true;
      const bool down = p.dbno == DbnoState::downed || p.dbno == DbnoState::out;
      if (!(p.out || p.forfeit || (down && p.hero_left == 0))) heroes_lost = false;
    } else {
      villains_any = true;
      if (p.villain_left != 0 || p.taken) villains_banished = false;
    }
  }
  if (heroes ? heroes_lost : rules().infection && villains_any) {  // Infection: no Hero is left
    end_round(RoundWinner::villains, now_us, r);
  } else if (rules().goal == RoundGoal::banish && villains_any && villains_banished) {
    end_round(RoundWinner::heroes, now_us, r);
  }
}

bool HeroesVillains::round_from(bool host, std::uint8_t phase, std::uint64_t now_us, HvResult& r,
                                const std::string& scene) {
  if (!host || !on()) return false;
  if (phase == static_cast<std::uint8_t>(RoundPhase::running)) {
    if (!settings_.rounds) return false;
    if (phase_ == RoundPhase::running) return true;
    if (here(HvSide::villain) == 0) return false;  // none could join once it runs
    if (settings_.infection && here(HvSide::hero) == 0) return false;  // no Hero to take out
    if (!place_.empty() && scene != place_) return false;  // a setup's place: its rounds are played there only
    std::size_t taken = villains();  // with those away who keep their place, the first to leave first
    std::erase_if(gone_, [&](const Gone& g) {
      if (place_gone(g, taken)) return true;
      ++taken;
      return false;
    });
    round_settings_ = settings_;
    area_ = !place_.empty() ? place_ : settings_.round_area ? scene : std::string();
    phase_ = RoundPhase::running;
    winner_ = RoundWinner::none;
    round_end_us_ = now_us + std::uint64_t{settings_.round_min} * 60 * kSecondUs;
    refill();
    for (auto& [n, p] : players_) {
      start_malice(p, now_us);
      p.banished = p.taken_out = 0;
    }
    for (Gone& g : gone_) {
      start_malice(g.player, now_us);
      g.player.banished = g.player.taken_out = 0;
    }
    tell_round(r, now_us);
    return true;
  }
  if (phase == static_cast<std::uint8_t>(RoundPhase::none)) {
    if (phase_ == RoundPhase::running) end_round(RoundWinner::none, now_us, r);
    return true;
  }
  return false;
}

HvResult HeroesVillains::tick(std::uint64_t now_us) {
  HvResult r;
  tell_malice(r, now_us);
  if (!on() || phase_ != RoundPhase::running) return r;
  bool forfeited = false;
  for (auto& [n, p] : players_) {
    if (p.dropped_at) continue;
    if (area_.empty() || p.side != HvSide::hero || p.scene.empty() || p.scene == area_) {
      p.away_since.reset();
    } else if (!p.away_since) {
      p.away_since = now_us;
    } else if (!p.forfeit && now_us - *p.away_since >= kAwayUs) {
      p.forfeit = forfeited = true;
    }
  }
  if (forfeited) check_end(now_us, r);
  if (phase_ != RoundPhase::running) return r;
  if (now_us >= round_end_us_) {
    bool hero_up = false;
    for (const auto& [n, p] : players_) {
      if (p.side == HvSide::hero && p.dbno == DbnoState::up && !p.forfeit && !p.dropped_at) hero_up = true;
    }
    // Survive: a Hero up when the time runs out; Banish: the Villains were not all banished in time.
    const bool heroes = rules().goal == RoundGoal::survive && hero_up;
    end_round(heroes ? RoundWinner::heroes : RoundWinner::villains, now_us, r);
  } else if (now_us - round_told_us_ >= kRoundTellUs) {
    tell_round(r, now_us);
  }
  return r;
}

void HeroesVillains::status(std::uint8_t player, std::uint8_t bits, std::uint64_t now_us) {
  auto it = players_.find(player);
  if (it == players_.end()) return;
  Player& p = it->second;
  if ((p.status & protocol::status::dead) && !(bits & protocol::status::dead)) p.grace_until = now_us + rules().grace_s * 1'000'000ull;
  p.status = bits;
}

bool HeroesVillains::shielded(std::uint8_t player, std::uint64_t now_us) const {
  auto it = players_.find(player);
  if (it == players_.end()) return false;
  const Player& p = it->second;
  return p.dbno != DbnoState::up || (p.status & protocol::status::away) != 0 || now_us < p.grace_until;
}

void HeroesVillains::hit(std::uint8_t player, std::uint64_t now_us) {
  auto it = players_.find(player);
  if (it != players_.end() && it->second.taken) it->second.hit_until = now_us + kLeaveHitUs;
}

HvResult HeroesVillains::reveal(std::uint8_t player) {
  HvResult r;
  auto it = players_.find(player);
  if (it == players_.end() || !it->second.taken || it->second.revealed) return r;
  Player& p = it->second;
  p.revealed = true;
  r.out.push_back({0, PossessState{player, *p.taken, p.epoch, PossessStatus::possessed, PossessReason::none, 0, 0, true}});
  return r;
}

HvResult HeroesVillains::removed(const ObjectId& id, std::uint64_t now_us) {
  HvResult r;
  bool spent = false;
  for (auto& [n, p] : players_) {
    if (p.left != id) continue;
    p.left.reset();
    if (!on() || now_us - p.left_at > kLeftDeathUs) continue;
    add_malice(p, rules().malice_loss_pct, now_us);  // as if they had been in it
    if (p.villain_left == kHvUnlimited || p.villain_left == 0) continue;
    --p.villain_left;
    spent = true;
  }
  if (spent) {
    tell_round(r, now_us);
    check_end(now_us, r);
  }
  return r;
}

bool HeroesVillains::hit_allowed(std::uint8_t attacker, std::uint8_t victim, std::uint64_t now_us) const {
  if (!on()) return true;
  const HvSide a = side(attacker);
  const HvSide v = side(victim);
  if ((a == HvSide::villain && !possessing(attacker)) || (v == HvSide::villain && !possessing(victim))) {
    return false;  // a spirit gives and takes no hit
  }
  if (a == HvSide::villain && v == HvSide::hero && shielded(victim, now_us)) return false;
  if (a != v) return true;
  return a == HvSide::hero && rules().friendly_fire;
}

}  // namespace coop::server
