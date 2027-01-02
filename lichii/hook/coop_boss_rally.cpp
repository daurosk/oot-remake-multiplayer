// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C (header).
#include "coop_boss_rally.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace CoopBossRally {

std::uint8_t NextPick(std::span<const std::uint8_t> fit, std::uint8_t returner, std::uint32_t random) {
    return fit.empty() ? returner : fit[random % fit.size()];
}

bool FinalVolleyOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_BOSS_FINAL_VOLLEY");
        return v != nullptr && std::string_view(v) == "1";
    }();
    return on;
}

void OurReturns::Note(std::uint64_t ball, bool by_owner, std::uint64_t now_ms) {
    std::erase_if(balls_, [now_ms](const auto& b) { return now_ms - b.second > kKeepMs; });
    std::erase_if(theirs_, [now_ms](const auto& b) { return now_ms - b.second > kTheirsGapMs; });
    if (ball == 0) {
        return;
    }
    const bool ours = balls_.contains(ball);
    if (!ours && (by_owner || theirs_.contains(ball))) {
        theirs_[ball] = now_ms;
        return;
    }
    balls_[ball] = now_ms;
}

bool OurReturns::Ours(std::uint64_t ball) const {
    return balls_.contains(ball);
}

bool OurReturns::Hit(std::uint64_t boss, std::uint64_t attacker, std::uint64_t now_ms) const {
    return std::any_of(balls_.begin(), balls_.end(), [&](const auto& b) {
        return now_ms - b.second <= kKeepMs && (attacker == 0 || attacker == boss || attacker == b.first);
    });
}

namespace {
std::atomic<bool> g_pass_holds{false};
}  // namespace

bool PassHolds() { return g_pass_holds.load(std::memory_order_relaxed); }

void BallPass::Balls(std::span<const std::array<float, 3>> shot, std::uint64_t now_ms) {
    if (!shot.empty()) {
        shot_.assign(shot.begin(), shot.end());
        ball_ms_ = now_ms;
    }
}

std::vector<std::pair<std::uint64_t, bool>> BallPass::Bodies(std::span<const Body> shown,
                                                            const std::function<bool(std::uint64_t)>& known,
                                                            std::uint64_t now_ms) {
    const bool flies = ball_ms_ != 0 && now_ms - ball_ms_ <= kKeepMs;
    std::erase_if(near_ms_, [&](const auto& e) { return !known(e.first) || now_ms - e.second > kListMs; });
    std::vector<std::pair<std::uint64_t, bool>> out;
    bool any = false;
    for (const Body& b : shown) {
        if (b.actor == 0 || !known(b.actor) ||
            std::any_of(out.begin(), out.end(), [&b](const auto& o) { return o.first == b.actor; })) {
            continue;
        }
        if (b.spare) {
            near_ms_.erase(b.actor);
            out.emplace_back(b.actor, false);
            continue;
        }
        if (flies && (!b.at || std::any_of(shot_.begin(), shot_.end(), [&b](const std::array<float, 3>& s) {
                          return std::hypot(s[0] - (*b.at)[0], s[1] - (*b.at)[1], s[2] - (*b.at)[2]) <= kNearM;
                      }))) {
            near_ms_[b.actor] = ball_ms_;  // (when the walk saw it there, not now: no longer than kKeepMs after it)
        }
        const auto near = near_ms_.find(b.actor);
        const bool hold = near != near_ms_.end() && now_ms - near->second <= kKeepMs;
        any = any || hold;
        out.emplace_back(b.actor, hold);
    }
    for (const auto& [actor, at_ms] : near_ms_) {
        const std::uint64_t a = actor;
        if (std::none_of(out.begin(), out.end(), [a](const auto& o) { return o.first == a; })) {
            out.emplace_back(a, false);  // (held once, shown no more: let go)
        }
    }
    g_pass_holds.store(any, std::memory_order_relaxed);
    return out;
}

void BallPass::Forget() {
    ball_ms_ = 0;
    shot_.clear();
    near_ms_.clear();
    g_pass_holds.store(false, std::memory_order_relaxed);
}

namespace {
// From `p` to the line that stands on `feet`, BallWait::kBodyM high.
float ToBody(const std::array<float, 3>& p, const std::array<float, 3>& feet) {
    const float up = std::clamp(p[1] - feet[1], 0.0f, BallWait::kBodyM);
    return std::hypot(p[0] - feet[0], p[1] - feet[1] - up, p[2] - feet[2]);
}
}  // namespace

std::vector<BallWait::Hold> BallWait::See(std::span<const Ball> balls, const Figure& figure_of,
                                          std::uint64_t now_ms) {
    std::vector<Hold> holds;
    std::erase_if(legs_, [balls](const auto& e) {  // sent back, ended, asleep: that leg is over
        return std::none_of(balls.begin(), balls.end(),
                            [&e](const Ball& b) { return b.actor == e.first && b.shot; });
    });
    for (const Ball& b : balls) {
        if (!b.shot || b.actor == 0) {
            continue;
        }
        const auto [it, fresh] = legs_.try_emplace(b.actor);
        Leg& leg = it->second;
        if (fresh) {
            leg.shot_ms = now_ms;
            leg.from = b.at;
        }
        if (leg.done) {
            continue;
        }
        if (!leg.player && b.player) {
            leg.player = b.player;
            leg.aim = figure_of(*b.player);
            leg.shown_ms = b.shown_ms;
        }
        const auto figure = leg.player ? figure_of(*leg.player) : std::nullopt;
        const std::uint64_t flew = (leg.held_ms != 0 ? leg.held_ms : now_ms) - leg.shot_ms;
        if (leg.held_ms != 0) {
            const std::uint64_t waited = now_ms - leg.held_ms;
            const char* why = leg.over         ? "their game says it is over there"
                              : !figure        ? "they are down or gone"
                              : waited > flew + leg.shown_ms ? "no word in as long as it flew"
                                               : nullptr;
            if (why != nullptr) {
                leg.done = true;
                spared_.erase(*leg.player);  // it flies through them now: BallPass holds the body
                notes_.push_back("the ball flies on after " + std::to_string(waited) + " ms at P" +
                                 std::to_string(*leg.player) + ": " + why);
                continue;
            }
            const float back = std::hypot(leg.from[0] - leg.place[0], leg.from[1] - leg.place[1],
                                          leg.from[2] - leg.place[2]);
            const std::array<float, 3> stood = leg.place;
            for (float m = kBackM; ToBody(leg.place, *figure) < kTouchM && m < back; m += kBackM) {
                for (std::size_t a = 0; a < 3; ++a) {
                    leg.place[a] = stood[a] + (leg.from[a] - stood[a]) * m / back;
                }
            }
            if (ToBody(leg.place, *figure) >= kTouchM) {
                spared_[*leg.player] = now_ms;
            } else {
                spared_.erase(*leg.player);  // (they stand where it was shot: it passes through them, as before)
            }
            holds.push_back({b.actor, leg.place});
            continue;
        }
        if (leg.over) {
            leg.done = true;  // (their ball was over first)
            if (leg.player) {
                spared_.erase(*leg.player);
            }
            continue;
        }
        if (!figure) {
            continue;
        }
        spared_[*leg.player] = now_ms;
        // Its way until our place is in the game: straight on, at the speed of this leg so far.
        const float ahead = flew != 0 ? kLeadS * 1000.0f / static_cast<float>(flew) : 0.0f;
        constexpr int kSteps = 8;
        for (int i = 0; i <= kSteps; ++i) {
            std::array<float, 3> p{};
            for (std::size_t a = 0; a < 3; ++a) {
                p[a] = b.at[a] + (b.at[a] - leg.from[a]) * ahead * static_cast<float>(i) / kSteps;
            }
            if (ToBody(p, *figure) <= kReachM || (leg.aim && ToBody(p, *leg.aim) <= kReachM)) {
                leg.held_ms = std::max<std::uint64_t>(now_ms, 1);
                leg.place = p;
                holds.push_back({b.actor, p});
                notes_.push_back("the ball waits at P" + std::to_string(*leg.player) +
                                 " for their game's word (it flew " + std::to_string(flew) + " ms)");
                break;
            }
        }
    }
    return holds;
}

bool BallWait::Spares(std::uint8_t player, std::uint64_t now_ms) const {
    const auto it = spared_.find(player);
    return it != spared_.end() && now_ms - it->second <= kSpareMs;
}

std::vector<BallAge::Old> BallAge::See(std::span<const Ball> balls, std::uint64_t now_ms) {
    std::erase_if(balls_, [balls](const auto& e) {
        return std::none_of(balls.begin(), balls.end(),
                            [&e](const Ball& b) { return b.actor == e.first && b.state == e.second.state; });
    });
    std::vector<Old> old;
    for (const Ball& b : balls) {
        if (b.actor == 0 || b.state <= 0) {
            continue;
        }
        const auto [it, fresh] = balls_.try_emplace(b.actor);
        Since& s = it->second;
        if (fresh) {
            s.state = b.state;
            s.at_ms = now_ms;
            s.from = b.at;
        }
        if (!s.said && now_ms - s.at_ms >= kOldMs) {
            s.said = true;
            old.push_back({b.actor, b.state, now_ms - s.at_ms,
                           std::hypot(b.at[0] - s.from[0], b.at[1] - s.from[1], b.at[2] - s.from[2])});
        }
    }
    return old;
}

void BallWait::Over(std::uint64_t ball) {
    if (const auto it = legs_.find(ball); it != legs_.end()) {
        it->second.over = true;
    }
}

void ReturnWatch::Applied(std::uint64_t boss, std::uint8_t from, std::uint64_t ball, std::uint64_t now_ms) {
    std::erase_if(open_, [boss](const Open& o) { return o.boss == boss; });  // (one ball, its newest return)
    Open o;
    o.boss = boss;
    o.from = from;
    o.ball = ball;
    o.at_ms = now_ms;
    open_.push_back(o);
}

std::vector<ReturnWatch::Lost> ReturnWatch::See(
    std::span<const Ball> balls, const std::function<std::optional<std::array<float, 3>>(std::uint64_t)>& place,
    std::uint64_t now_ms) {
    std::vector<Lost> due;
    std::erase_if(open_, [&](Open& o) {
        const auto say = [&](const std::string& what) {
            char m[96];
            std::snprintf(m, sizeof m, "%llu ms after it, first %.1f m, last %.1f m from him",
                          static_cast<unsigned long long>(now_ms - o.at_ms), static_cast<double>(o.first),
                          static_cast<double>(o.last));
            notes_.push_back("P" + std::to_string(o.from) + "'s return: " + what + " (" + m + ")");
        };
        const auto him = place(o.boss);
        if (!him) {
            return true;
        }
        if (!o.lost) {
            const auto ball = std::find_if(balls.begin(), balls.end(),
                                           [&o](const Ball& b) { return o.ball != 0 && b.actor == o.ball; });
            if (ball != balls.end()) {
                o.last = std::hypot(ball->at[0] - (*him)[0], ball->at[1] - (*him)[1], ball->at[2] - (*him)[2]);
                if (o.first < 0.0f) {
                    o.first = o.last;
                }
                if (o.nearest < 0.0f) {
                    o.nearest = o.last;
                } else if (o.last < o.nearest - kNearerM) {
                    o.nearest = o.last;
                    o.nearer_ms = now_ms;
                }
                if (o.last <= kReachM) {
                    say("the ball reached him: his own parry or fall");
                    due.push_back({o.boss, o.from, true});
                    return true;
                }
                if (now_ms - std::max(o.at_ms, o.nearer_ms) > kGiveUpMs) {
                    say("the ball still flies and came no nearer to him: his fall is asked");
                    due.push_back({o.boss, o.from, false});
                    return true;
                }
                return false;
            }
            say(o.first < 0.0f ? "the ball was gone already when it came: his fall is asked when it would reach him"
                               : "the ball ended before it reached him: his fall is asked when it would reach him");
            o.lost = true;
        }
        if (now_ms - o.at_ms < kFlightMs) {
            return false;
        }
        due.push_back({o.boss, o.from, false});
        return true;
    });
    return due;
}

bool Rally::BallHit(std::string_view boss, float metres, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    return it != bosses_.end() && it->second.ball_ms != 0 && now_ms - it->second.ball_ms <= kBallHitMs &&
           metres > kBallHitM;
}

void FirstPick::Ball(std::uint64_t boss) { state_[boss] = {}; }

std::optional<std::uint8_t> FirstPick::Of(std::uint64_t boss, std::span<const std::uint8_t> fit,
                                          std::optional<bool> attacking, std::uint32_t random) {
    State& s = state_[boss];
    const bool ended = s.attacked && attacking == false;
    if (attacking) {
        s.attacked = *attacking;
    }
    if (ended || !s.player || std::find(fit.begin(), fit.end(), *s.player) == fit.end()) {
        s.player = fit.empty() ? std::nullopt : std::optional(fit[random % fit.size()]);
    }
    return s.player;
}

void FirstPick::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [bosses](const auto& e) {
        return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end();
    });
}

bool Rally::Locked(const State& s, std::uint64_t now_ms) {
    return s.ball_ms != 0 && now_ms - s.ball_ms < kLockKeepMs;
}

bool Rally::Done(const State& s, std::uint8_t player) {
    return std::find(s.done.begin(), s.done.end(), player) != s.done.end();
}

bool Rally::Waits(const State& s, std::uint64_t now_ms) {
    return s.final_volley && (s.done.empty() || now_ms <= s.counted_ms + kWaitForOthersMs);
}

void Rally::Balls(std::span<const std::string_view> makers, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    for (auto& entry : bosses_) {  // (only bosses Steer has seen: ours)
        const std::string_view name = entry.first;
        if (std::any_of(makers.begin(), makers.end(), [name](std::string_view m) { return name.starts_with(m); })) {
            entry.second.ball_ms = now_ms;
        }
    }
}

bool Rally::Returned(std::string_view boss, std::uint8_t player, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    bool any = false;
    for (auto& [name, s] : bosses_) {
        if (!std::string_view(name).starts_with(boss) || now_ms - s.steered_ms > kSteeredKeepMs) {
            continue;
        }
        s.ball_ms = now_ms;  // (the ball flies on: the lock holds through the parry)
        s.returner = player;
        if (s.final_volley) {
            if (!Done(s, player)) {
                s.counted_ms = now_ms;  // (the same player again does not renew the wait)
            }
            s.done.push_back(player);
        }
        any = true;
    }
    return any;
}

void Rally::Flight(std::string_view maker, bool back, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    for (auto& [name, s] : bosses_) {
        if (!std::string_view(name).starts_with(maker)) {
            continue;
        }
        if (s.back && !back) {
            s.returner.reset();  // (shot again: at the player slot 0 held, so the target stays)
            s.leg_ms = now_ms;
        }
        s.back = back;
    }
}

void Rally::NotHeld(std::string_view boss, std::uint8_t player) {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        return;
    }
    std::vector<std::uint8_t>& done = it->second.done;
    if (const auto one = std::find(done.begin(), done.end(), player); one != done.end()) {
        done.erase(one);  // (one ball's: another of theirs that was ended still counts)
    }
}

bool PutsBack(const Rally::Frame& rally, std::span<const std::uint8_t> fit, bool holds) {
    return rally.locked && !rally.returner && rally.target && !holds &&
           std::find(fit.begin(), fit.end(), *rally.target) != fit.end();
}

Rally::Frame Rally::See(std::string_view boss, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        it = bosses_.emplace(std::string(boss), State{}).first;
    }
    State& s = it->second;
    s.steered_ms = now_ms;
    Frame f;
    f.locked = Locked(s, now_ms);
    if (!f.locked) {
        s.flying = false;
        s.back = false;
        s.returner.reset();
        return f;
    }
    if (!s.flying) {
        s.flying = true;
        s.leg_ms = now_ms;
        f.fresh = true;
    }
    f.target = s.target;
    if (s.back || now_ms - s.ball_ms > kBallGoneMs) {
        f.returner = s.returner;
    }
    f.leg_ms = s.leg_ms;
    return f;
}

void Rally::Aimed(std::string_view boss, std::uint8_t player, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        return;
    }
    State& s = it->second;
    s.target = player;
    if (s.flying && s.returner) {
        s.returner.reset();
        s.leg_ms = now_ms;
    }
}

void Rally::Life(std::string_view boss, std::int32_t life, std::int32_t max) {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        return;
    }
    State& s = it->second;
    s.final_volley = life > 0 && max > 0 && life * kFinalLifePart <= max;
    if (!s.final_volley) {
        s.done.clear();
    }
}

void Rally::Down(std::string_view boss) {
    std::lock_guard lock(mutex_);
    if (const auto it = bosses_.find(boss); it != bosses_.end()) {
        it->second.done.clear();
    }
}

std::vector<std::uint8_t> Rally::StillToReturn(std::string_view boss, std::span<const std::uint8_t> fit,
                                               std::uint64_t now_ms) const {
    std::vector<std::uint8_t> all(fit.begin(), fit.end());
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end() || !Waits(it->second, now_ms)) {
        return all;
    }
    std::vector<std::uint8_t> left;
    for (const std::uint8_t player : all) {
        if (!Done(it->second, player)) {
            left.push_back(player);
        }
    }
    if (left.size() > 1) {
        std::erase(left, std::uint8_t{0});
    }
    return left.empty() ? all : left;
}

std::vector<std::uint8_t> WaitedFor(std::span<const std::uint8_t> fit, std::uint16_t up, std::uint8_t self) {
    std::vector<std::uint8_t> waited(fit.begin(), fit.end());
    for (std::uint8_t n = 1; n <= 16; ++n) {
        const std::uint8_t player = n == self ? std::uint8_t{0} : n;
        if ((up >> (n - 1) & 1u) != 0 && std::find(waited.begin(), waited.end(), player) == waited.end()) {
            waited.push_back(player);
        }
    }
    return waited;
}

void Rally::Fit(std::string_view boss, std::vector<std::uint8_t> fit, std::optional<std::vector<std::uint8_t>> waited) {
    std::lock_guard lock(mutex_);
    if (const auto it = bosses_.find(boss); it != bosses_.end()) {
        it->second.waited = waited ? std::move(*waited) : fit;
        it->second.fit = std::move(fit);
    }
}

bool Rally::StillFit(std::string_view boss, std::uint8_t player) const {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    return player != 0 && it != bosses_.end() &&
           std::find(it->second.fit.begin(), it->second.fit.end(), player) != it->second.fit.end();
}

bool Rally::Hold(std::string_view boss, std::uint8_t from, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    return std::any_of(bosses_.begin(), bosses_.end(), [&](const auto& entry) {
        const State& s = entry.second;
        return std::string_view(entry.first).starts_with(boss) && now_ms - s.steered_ms <= kSteeredKeepMs &&
               Waits(s, now_ms) && std::any_of(s.waited.begin(), s.waited.end(), [&s, from](std::uint8_t player) {
                   return player != from && !Done(s, player);
               });
    });
}

std::optional<std::uint16_t> Rally::DoneMask(std::string_view boss, std::uint8_t self) const {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    std::uint16_t mask = 0;
    if (it != bosses_.end() && it->second.final_volley) {
        for (const std::uint8_t local : it->second.done) {
            const std::uint8_t player = local == 0 ? self : local;
            if (player >= 1 && player <= 16) {
                mask = static_cast<std::uint16_t>(mask | (1u << (player - 1)));
            }
        }
    }
    return mask == 0 ? std::nullopt : std::optional(mask);
}

void Rally::Handed(std::string_view boss, std::uint16_t mask, std::uint8_t self, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        if (mask == 0) {
            return;
        }
        it = bosses_.emplace(std::string(boss), State{}).first;
    }
    std::vector<std::uint8_t> done;
    bool added = false;
    for (std::uint8_t player = 1; player <= 16; ++player) {
        if ((mask >> (player - 1)) & 1) {
            done.push_back(player == self ? std::uint8_t{0} : player);
            added = added || !Done(it->second, done.back());
        }
    }
    it->second.done = std::move(done);
    if (added) {
        it->second.counted_ms = now_ms;  // (said again on every sample: the wait goes on from the last new one)
    }
}

std::optional<std::uint8_t> Rally::Target(std::string_view boss, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end() || !Locked(it->second, now_ms)) {
        return std::nullopt;
    }
    return it->second.target;
}

void Rally::Forget() {
    std::lock_guard lock(mutex_);
    bosses_.clear();
}

Rally& TheRally() {
    static Rally rally;
    return rally;
}

}  // namespace CoopBossRally
