// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-target-steer-0142 phase 1: the boss aim rules (coop_boss_aim.h).
#include "coop_boss_aim.h"

#include "coop_core_switches.h"
#include "coop_enemy_base.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace CoopBossAim {
namespace proto = coop::protocol;

bool Steered(std::string_view actor, bool all) {
    // docs/boss-multiplayer.md "Boss target steer", N4 per boss: only the clean rows (phase 1b: kSteeredAllBosses
    // too; the failed ones are kNotSteered). A custom enemy: its base's row.
    actor = CoopEnemyBase::Of(actor);
    for (const std::string_view steered : kSteeredBosses) {
        if (actor == steered) return true;
    }
    if (!all) return false;
    for (const std::string_view steered : kSteeredAllBosses) {
        if (actor == steered) return true;
    }
    return false;
}

bool Steered(std::string_view actor) {
    static const bool all = CoopCoreSwitches::BossSteerAll();  // read once, as every switch
    return Steered(actor, all);
}

std::optional<std::string_view> NotSteeredWhy(std::string_view actor) {
    actor = CoopEnemyBase::Of(actor);
    for (const NotSteered& n : kNotSteered) {
        if (actor == n.actor) return n.why;
    }
    return std::nullopt;
}

Keeper::Said Keeper::See(std::uint64_t boss, std::uint64_t now_us, const Seen& seen) {
    Said said;
    auto [it, fresh] = state_.try_emplace(boss);
    State& s = it->second;
    // fix-phantom-return-stall-0152: a boss whose wait is a flight does not act by moving (Seen::flies).
    const bool moved = !seen.flies && seen.at && (!s.moved_from || Distance(*seen.at, *s.moved_from) >= kMovedM);
    if (seen.aimed != s.aimed) {
        s.aimed = seen.aimed;
        s.aimed_at = now_us;
    }
    // G1: an act (not a walk) at the player of the last idle, once slot 0 has named them kAimSettledUs.
    if (!fresh && (seen.sign != s.sign || seen.hit) && s.idle_at && seen.aimed == s.idle_at &&
        now_us - s.aimed_at >= kAimSettledUs) {
        s.acted_at_idle = true;
    }
    if (fresh || seen.sign != s.sign || seen.hit || (seen.flies && seen.quiet)) {
        s.fly_pushed = false;  // fix-phantom-return-fall-r2-0152: it acted: the next flight has its whole wait
    }
    if (fresh || seen.sign != s.sign || seen.hit || moved) {
        s.sign = seen.sign;
        s.active_at = now_us;
        if (seen.at) s.moved_from = seen.at;
    }
    if (seen.flies && seen.quiet) {
        s.active_at = now_us;  // an event or its stun is no flight: no target is put back in one
    }
    if (seen.actor_target) {
        s.held = true;
        s.lost_at = 0;
        s.lost_said = false;
        s.refill_at = 0;
        const std::uint64_t idle_us = !seen.flies ? kIdleUs
                                      : s.fly_pushed ? kIdleFlyAgainUs
                                      : seen.aimed && *seen.aimed != 0 ? kIdleFlyCopyUs
                                      : kIdleFlyUs;
        if (now_us - s.active_at >= idle_us) {
            said.idle = true;
            said.idle_us = idle_us;
            s.fly_pushed = seen.flies;
            said.refill = seen.flies;  // its target put back whole, by the game's own SetTargetInfo (Refiller)
            said.avoided = seen.aimed;
            s.avoid = seen.aimed;
            // G1: the same copy twice with no act at it: the game's attack permission is likely not its (N2).
            const bool again = seen.aimed && *seen.aimed != 0 && s.idle_at == seen.aimed && !s.acted_at_idle;
            s.avoid_until = now_us + (again ? kIdleAvoidLongUs : kIdleAvoidUs);
            if (again && *seen.aimed < 32 && (s.long_said >> *seen.aimed & 1u) == 0) {
                s.long_said |= 1u << *seen.aimed;
                said.avoid_long = true;
            }
            s.idle_at = seen.aimed;
            s.acted_at_idle = false;
            s.force = true;
            s.active_at = now_us;  // the next idle is a whole kIdleUs later
        }
    } else if (s.held) {
        if (s.lost_at == 0 || seen.quiet) {
            s.lost_at = now_us;  // G1: an event or its stun is no loss; the clock starts again after it
            s.refill_at = 0;
        } else if (now_us - s.lost_at >= kLostUs) {
            if (!s.lost_said) {
                s.lost_said = true;
                said.lost = true;
                said.lost_us = now_us - s.lost_at;
            }
            // G1: refill now, then every kRefillUs while slot 0 holds no actor.
            if (s.refill_at == 0 || now_us - s.refill_at >= kRefillUs) {
                s.refill_at = now_us;
                said.refill = true;
            }
        }
    }
    return said;
}

void Keeper::Filter(std::uint64_t boss, std::uint64_t now_us, std::span<Candidate> candidates) const {
    const auto it = state_.find(boss);
    if (it == state_.end() || !it->second.avoid || now_us >= it->second.avoid_until) return;
    const std::uint8_t avoid = *it->second.avoid;
    const bool others = std::any_of(candidates.begin(), candidates.end(),
                                    [avoid](const Candidate& c) { return c.ok && c.player != avoid; });
    if (!others) return;
    for (Candidate& c : candidates) {
        if (c.player == avoid) c.ok = false;
    }
}

bool Keeper::TakeForce(std::uint64_t boss) {
    const auto it = state_.find(boss);
    return it != state_.end() && std::exchange(it->second.force, false);
}

void Keeper::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [&](const auto& e) { return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end(); });
}

TargetGate::Verdict TargetGate::Judge(std::uint64_t boss, std::uint64_t now_us, const Frame& f) {
    auto [it, fresh] = state_.try_emplace(boss);
    State& s = it->second;
    if (!fresh && f.current != s.seen) {
        // Slot 0 changed: our own Set landing (put), or the game's own node choosing (anything else).
        if (f.current != 0 && f.current != s.put) {
            ++game_choices_;
            s.put = 0;
            if (!f.held) s.changed_at = now_us;
            if (s.ours != 0 && f.current != s.ours) s.overwritten = true;  // T1b: over our pick
        }
        if (f.current == s.ours) s.overwritten = false;  // ours again (the game chose it back)
    }
    s.seen = f.current;
    if (f.own_target) return Verdict::none;  // fix-morpha-stuck-0153
    if (f.want == 0 || (f.want == f.current && !f.force)) return Verdict::none;
    // bongo-poison-idle: at once, but not again while our own Set of it may still be on its way to slot 0.
    if (f.drop && (f.want != s.put || now_us - s.changed_at >= kReassertUs)) return Verdict::set;
    if (f.held) {
        if (f.other) return Verdict::none;
        if (f.close && f.want != s.ours) return Verdict::set;
        if (f.attacking == true) return Verdict::held_attack;
        if (f.want == s.ours) {  // not in the slot: chosen over after the AI emptied it, or our Set is on its way
            return s.overwritten || now_us - s.changed_at >= kReassertUs ? Verdict::reassert : Verdict::held_dwell;
        }
        return s.changed_at != 0 && now_us - s.changed_at < kGateDwellUs ? Verdict::held_dwell : Verdict::set;
    }
    if (f.want == s.ours && s.overwritten) {
        // T1b (b): our pick again over the game's write, between attacks, once per kReassertUs.
        if (f.attacking == true) return Verdict::held_attack;
        if (s.reassert_at != 0 && now_us - s.reassert_at < kReassertUs) return Verdict::held_dwell;
        return Verdict::reassert;
    }
    if (f.close && f.want != s.ours) return Verdict::set;  // T1b (a): a new close pick at once
    if (f.attacking == true) return Verdict::held_attack;
    if (s.changed_at != 0 && now_us - s.changed_at < kGateDwellUs) return Verdict::held_dwell;
    return Verdict::set;
}

void TargetGate::Did(std::uint64_t boss, std::uint64_t actor, std::uint64_t now_us) {
    State& s = state_[boss];
    if (actor == s.ours && s.overwritten) {
        ++s.reasserts;
        s.reassert_at = now_us;
    }
    s.overwritten = false;
    s.ours = actor;
    s.put = actor;
    s.changed_at = now_us;
}

std::uint32_t TargetGate::Reasserts(std::uint64_t boss) const {
    const auto it = state_.find(boss);
    return it == state_.end() ? 0 : it->second.reasserts;
}

void TargetGate::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [&](const auto& e) { return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end(); });
}

std::string_view VerdictName(TargetGate::Verdict v) {
    switch (v) {
        case TargetGate::Verdict::none: return "none";
        case TargetGate::Verdict::set: return "set";
        case TargetGate::Verdict::held_attack: return "held: it attacks";
        case TargetGate::Verdict::held_dwell: return "held: slot 0 changed lately";
        case TargetGate::Verdict::reassert: return "reassert: the game wrote over our pick";
    }
    return "?";
}

std::optional<std::uint8_t> RefillWho(bool our_link_up, const std::optional<Pick>& pick) {
    if (our_link_up) return std::uint8_t{0};
    if (pick) return pick->player;
    return std::nullopt;
}

std::array<std::uint8_t, kScratchSize> ScratchImage(std::uint32_t actor_id, bool unseen) {
    std::array<std::uint8_t, kScratchSize> s{};
    const auto put32 = [&s](std::size_t at, std::uint32_t v) { std::memcpy(&s[at], &v, 4); };
    const float one = 1.0f;
    std::uint32_t one_bits = 0;
    std::memcpy(&one_bits, &one, 4);
    put32(0x00, actor_id);
    put32(0x18, 0xffffffffu);  // the link's generation: unbound (ActorLink::Set binds it)
    for (const std::size_t at : {0xa4u, 0xb4u, 0xc4u}) put32(at, one_bits);
    for (const std::size_t at : {0xd0u, 0xd4u}) put32(at, 0xffffffffu);
    put32(0xd8, actor_id);  // the id the game compares an actor with (main+0x30612e0), copied as is from here
    s[0xdd] = 2;
    s[0xde] = 1;
    s[0xdf] = 3;   // affiliation: Player
    s[0x12a] = 2;  // kind: an actor target
    // The set's own options, after the slot (kScratchOptions): keep the flags 0, follow the actor 1, unseen, sense 0.
    s[kScratchOptions + 1] = 1;
    s[kScratchOptions + 2] = unseen ? 1 : 0;
    return s;
}

Refiller::Follow Refiller::FollowOf(std::uint64_t slot, const Read& read) {
    std::uint64_t at = slot - kSlotsBeforeFirst;
    for (const std::uint64_t next : {kOwnerActor, kActorComponents, kComponentPerception}) {
        std::uint64_t to = 0;
        if (!read(at + next, &to, sizeof to) || to == 0) return Follow::unseen;
        at = to;
    }
    std::array<std::uint64_t, 2> senses{};  // 0: the system sense, 1: sight
    if (!read(at + kPerceptionSenses, senses.data(), sizeof senses)) return Follow::unseen;
    return senses[1] != 0 ? Follow::sight : senses[0] != 0 ? Follow::system : Follow::unseen;
}

bool TakenWatch::See(std::uint64_t enemy, std::uint64_t now_us, Slot slot, bool link_near, bool taken, bool may_ask) {
    const bool unfit = slot == Slot::unfit;
    if (!taken && !unfit) {
        const auto known = state_.find(enemy);
        if (known == state_.end() || !known->second.body) return false;  // (its own AI's)
    }
    State& s = state_[enemy];
    if (unfit) {
        s.body = true;
        s.settled = false;
    }
    if (s.settled) return false;
    if (slot == Slot::good) {
        if (s.good_at == 0) s.good_at = now_us;
        s.lost_at = s.refill_at = 0;
        s.refills = 0;
        s.settled = now_us - s.good_at >= kTakenSettledUs;
        if (s.settled) s.body = false;
        return false;
    }
    s.good_at = 0;
    if (!link_near) {
        s.lost_at = 0;  // (counted while our Link is there to go at)
        return false;
    }
    if (s.lost_at == 0) s.lost_at = now_us;
    if (!may_ask || now_us - s.lost_at < kLostUs || (!unfit && s.refills >= kTakenRefills) ||
        (s.refill_at != 0 && now_us - s.refill_at < kRefillUs)) {
        return false;
    }
    s.refill_at = now_us;
    if (!unfit) ++s.refills;
    return true;
}

void TakenWatch::Keep(std::span<const std::uint64_t> enemies) {
    std::erase_if(state_, [&](const auto& e) {
        return std::find(enemies.begin(), enemies.end(), e.first) == enemies.end();
    });
}

void WokenBy::Hit(std::uint64_t enemy, std::uint8_t player, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    const auto s = state_.find(enemy);
    if (player == 0 || player >= 32 || s == state_.end() || !s->second.empty || s->second.hitter != 0) return;
    s->second.hitter = player;
    s->second.at = now_us;
}

std::optional<std::uint8_t> WokenBy::See(std::uint64_t enemy, std::uint64_t now_us, bool empty, std::uint8_t names,
                                         const std::function<bool(std::uint8_t player)>& may_ask) {
    std::lock_guard lock(mutex_);
    State& s = state_[enemy];
    s.empty = empty;
    if (s.hitter == 0) return std::nullopt;
    if ((!empty && names == s.hitter) || now_us - s.at >= kForgetUs) {
        s.hitter = 0;
        return std::nullopt;
    }
    if ((empty && now_us - s.at < kWaitUs) || !may_ask(s.hitter)) return std::nullopt;
    return std::exchange(s.hitter, std::uint8_t{0});
}

std::uint32_t WokenBy::Hitters() const {
    std::lock_guard lock(mutex_);
    std::uint32_t bits = 0;
    for (const auto& [enemy, s] : state_) {
        if (s.hitter != 0) bits |= std::uint32_t{1} << s.hitter;
    }
    return bits;
}

void WokenBy::Keep(std::span<const std::uint64_t> enemies) {
    std::lock_guard lock(mutex_);
    std::erase_if(state_, [&](const auto& e) {
        return std::find(enemies.begin(), enemies.end(), e.first) == enemies.end();
    });
}

void WokenBy::Forget() {
    std::lock_guard lock(mutex_);
    state_.clear();
}

WokenBy& TheWokenBy() {
    static WokenBy woken;
    return woken;
}

bool Refiller::Ask(std::uint64_t boss, std::uint64_t slot, std::uint8_t player, std::uint64_t actor,
                   std::uint64_t now_us) {
    if (slot == 0 || actor == 0) return false;
    if (ask_ && ask_->linked) return false;  // its Set is done: its target set goes first
    if (pending_ == Step::link || pending_ == Step::set) return false;  // that call's Done must not count for a new ask
    ask_ = AskOf{boss, slot, actor, now_us, player, false};
    return true;
}

std::optional<RefillCall> Refiller::Next(std::uint64_t main, std::uint64_t now_us, const Resolve& resolve,
                                         const Read& read, const Write& write, std::string* said) {
    if (pending_ != Step::none) {
        if (now_us - pending_at_ < kStepUs) return std::nullopt;
        pending_ = Step::none;  // its call never came back: the step is asked again
    }
    if (!ask_ || main == 0) return std::nullopt;
    if (now_us - ask_->at >= kRefillUs) {
        ask_.reset();  // the keeper asks again while the loss lasts
        return std::nullopt;
    }
    // fix-crash-gohma-fight-update-0152: the ask's addresses against this frame's.
    if (const Now now = resolve(ask_->boss, ask_->player); now.slot != ask_->slot || now.actor != ask_->actor) {
        if (said) {
            *said = std::string(now.slot != ask_->slot ? "the boss" : "the player") + " it was asked for is gone at step " +
                    (block_ == 0 ? "malloc" : ask_->linked ? "set" : "link") + ": dropped";
        }
        ask_.reset();
        return std::nullopt;
    }
    RefillCall c;
    if (block_ == 0) {
        c.function = main + kMalloc;
        c.x[0] = kScratchSize;
        pending_ = Step::malloc;
    } else if (!ask_->linked) {
        std::uint32_t id = 0;
        if (!read(ask_->actor + kActorId, &id, 4)) {
            ask_.reset();
            return std::nullopt;
        }
        follow_ = copies_ ? Follow::sight : FollowOf(ask_->slot, read);
        if (follow_ == Follow::unseen && said) *said = "the enemy has no sense: it follows the player unseen";
        const auto image = ScratchImage(id, follow_ == Follow::unseen);
        if (!write(block_, image.data(), image.size())) {
            ask_.reset();
            return std::nullopt;
        }
        c.function = main + kActorLinkSet;
        c.x = {block_ + kSlotLink, ask_->actor, 0};
        pending_ = Step::link;
    } else {
        std::uint32_t bound = 0, generation = 0;
        if (!read(block_ + 0x18, &bound, 4) || !read(ask_->actor + kActorGeneration, &generation, 4) ||
            bound != generation) {
            if (said) *said = "its link did not bind (the actor went): asked again";
            ask_.reset();
            return std::nullopt;
        }
        // fix-phantom-target-set-r7-0152: the game's set of an actor target, from our block's link (never the slot's own).
        if (copies_) {
            c.function = main + kSetFromTargetInfo;
            c.x = {ask_->slot, block_, 0};
        } else {
            c.function = main + kSetTargetActor;
            // With sight: the game's own options. Without: ours, or the place is never renewed (kPerceptionSenses).
            c.x = {ask_->slot, block_ + kSlotLink,
                   follow_ == Follow::sight ? main + kSetTargetOptions : block_ + kScratchOptions};
        }
        pending_ = Step::set;
        if (said) *said = "link bound, now put in slot 0";  // once per ask: the last word before a crash there
    }
    pending_at_ = now_us;
    return c;
}

void Refiller::Done(std::uint64_t result) {
    const Step was = std::exchange(pending_, Step::none);
    switch (was) {
        case Step::malloc:
            block_ = result;  // 0: none; the next ask tries again
            break;
        case Step::link:
            if (ask_) ask_->linked = true;
            break;
        case Step::set:
            ask_.reset();
            ++refilled_;
            break;
        case Step::none:
            break;
    }
}

float Distance(const proto::Vec3& a, const proto::Vec3& b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::string_view WhyName(Why why) {
    switch (why) {
        case Why::hitter: return "last hitter";
        case Why::stunned: return "stunned: nearest";
        case Why::volley: return "random, for its ball";
        case Why::nearest: break;
    }
    return "nearest";
}

std::optional<Pick> Policy::Choose(std::uint64_t boss, const proto::Vec3& boss_at, std::span<const Candidate> candidates,
                                   const Mood& mood, bool hold, float margin) {
    struct Seen {
        const Candidate* who = nullptr;
        float m = 0.0f;
        void Nearer(const Candidate& c, float metres) {
            if (who == nullptr || metres < m) *this = {&c, metres};
        }
    };
    Seen nearest, kept, hitter, volley;
    Seen near, came;  // the nearest within kCloseM; the nearest of those who came that near this frame
    State& s = state_[boss];
    std::uint32_t close = 0;
    // The final volley: a player it does not wait for (Mood::not_close) is never close, so its ball goes at `volley`.
    const bool volley_here = !mood.stunned && mood.volley &&
                             std::any_of(candidates.begin(), candidates.end(), [&](const Candidate& c) {
                                 return c.ok && c.player == *mood.volley && Distance(c.at, boss_at) <= kAreaM;
                             });
    const std::uint32_t not_close = volley_here ? mood.not_close : 0;
    for (const Candidate& c : candidates) {
        if (!c.ok || c.player >= 32) continue;
        const float m = Distance(c.at, boss_at);
        if (!std::isfinite(m) || m > kAreaM) continue;
        const std::uint32_t bit = 1u << c.player;
        const bool was_close = (s.close & bit) != 0;
        const bool may_close = (not_close & bit) == 0;
        if (may_close && m <= kCloseM) {
            near.Nearer(c, m);
            if (!was_close) came.Nearer(c, m);
        }
        if (may_close && (m <= kCloseM || (was_close && m <= kCloseM + kHysteresisM))) close |= bit;
        nearest.Nearer(c, m);
        if (s.player == c.player) kept = {&c, m};
        if (!mood.stunned && mood.volley == c.player) volley = {&c, m};
        if (!mood.stunned && mood.hitter == c.player) hitter = {&c, m};
    }
    if (nearest.who == nullptr) {
        state_.erase(boss);
        return std::nullopt;
    }
    if (volley.who != nullptr) hitter = {};  // a volley's pick comes before the hitter
    const auto is_close = [close](const Seen& p) { return p.who != nullptr && (close >> p.who->player & 1u) != 0; };
    const bool kept_came = is_close(kept) && (s.close >> kept.who->player & 1u) == 0;
    s.close = close;
    // A new hit leads until a player comes close after it; the same hit seen again changes nothing.
    if (!mood.hitter) {
        s.hit.reset();
        s.hit_leads = false;
    } else if (const std::pair hit(*mood.hitter, mood.hit_at); s.hit != hit) {
        s.hit = hit;
        // A hit that waited for its turn (Board::HitBy) while somebody came close is older than that.
        s.hit_leads = s.came_after == 0 || mood.hit_at > s.came_after;
    }
    if (kept_came) {  // the kept one (an attack holds it) came close after the hit
        s.hit_leads = false;
        s.came_after = mood.newest_at;
    }
    const Why why = mood.stunned ? Why::stunned : Why::nearest;
    // at_once: only the close rule's own pick (the gate lets it in at once); every other pick waits for the gate.
    const auto take = [&s](const Seen& p, Why w, bool at_once = false) {
        const bool changed = s.player != p.who->player;
        s.player = p.who->player;
        return Pick{p.who->player, p.m, changed, w, at_once};
    };
    // fix-boss-target-t1b-0151: a close player beats the attack hold, the hitter and the hysteresis. While a hit leads,
    // only one who came close this frame: those who were there already lost the pick to that hit.
    const Seen& closest = hitter.who != nullptr && s.hit_leads ? came : near;
    if (closest.who != nullptr && !is_close(kept)) {
        s.hit_leads = false;
        if (closest.who == came.who) s.came_after = mood.newest_at;
        return take(closest, why, true);
    }
    if (hold && kept.who != nullptr) return take(kept, why);  // C1: within an attack
    if (volley.who != nullptr && (!is_close(kept) || is_close(volley))) return take(volley, Why::volley);
    if (hitter.who != nullptr && (!is_close(kept) || s.hit_leads)) return take(hitter, Why::hitter);
    if (kept.who != nullptr && kept.m <= nearest.m + margin) return take(kept, why);
    return take(nearest, why);
}

PickTurns::Now PickTurns::See(std::uint64_t boss, std::uint64_t now_us, std::optional<bool> attacking, const Wait& wait) {
    if (!attacking) {
        state_.erase(boss);
        return {};
    }
    auto [it, fresh] = state_.try_emplace(boss);
    State& s = it->second;
    if (fresh || (s.attacking && !*attacking)) {
        s.open_at = now_us;
        s.changed = false;
    }
    s.attacking = *attacking;
    // A frame counts for a tenth of a second at most (the game stood still).
    const std::uint64_t step = fresh ? 0 : std::min<std::uint64_t>(now_us - s.seen_at, 100'000);
    s.seen_at = now_us;
    const auto others = [&wait](std::uint8_t p) { return p < 32 ? wait.fit & ~(1u << p) : wait.fit; };
    if (wait.own_attack || (wait.held && others(*wait.held) == 0)) {
        s.waited = 0;
    } else if (wait.waiting && wait.held) {
        s.waited += step;
    }
    if (wait.own_attack || (wait.fit & ~s.out) == 0) s.out = 0;
    if (s.waited >= kNoAttackUs) {
        s.waited = 0;
        const std::uint32_t bit = *wait.held < 32 ? 1u << *wait.held : 0;
        s.out |= bit;
        if ((wait.fit & ~s.out) == 0) s.out = bit;
        s.changed = false;
    }
    if (wait.held && *wait.held < 32 && (s.out >> *wait.held & 1u) != 0) return {false, false, s.out};
    const bool settled = s.attacking || now_us - s.open_at >= kTurnUs;
    return {settled || s.changed, settled, s.out};
}

void PickTurns::Changed(std::uint64_t boss) {
    if (const auto it = state_.find(boss); it != state_.end()) it->second.changed = true;
}

void PickTurns::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [bosses](const auto& e) {
        return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end();
    });
}

void Policy::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [bosses](const auto& e) {
        return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end();
    });
}

bool SharedHelper(std::string_view actor) {
    return std::find(std::begin(kSharedHelpers), std::end(kSharedHelpers), actor) != std::end(kSharedHelpers);
}

std::vector<std::optional<Pick>> HelperShare::Choose(std::span<const Helper> helpers) {
    const auto metres = [](const Helper& h, std::uint8_t player) -> std::optional<float> {
        for (const Candidate& c : h.candidates) {
            if (c.player != player || !c.ok) continue;
            const float d = Distance(h.at, c.at);
            if (d <= kAreaM) return d;
        }
        return std::nullopt;
    };
    std::vector<std::optional<Pick>> picks(helpers.size());
    std::map<std::uint8_t, int> load;
    using Moved = Pick::Moved;
    const auto give = [&](std::size_t i, std::uint8_t player, Why why, Moved moved) {
        if (picks[i]) --load[picks[i]->player];
        const auto was = last_.find(helpers[i].key);
        picks[i] = Pick{player, metres(helpers[i], player).value_or(0.0f), was == last_.end() || was->second != player, why,
                        why == Why::hitter};
        if (picks[i]->changed) picks[i]->moved = was == last_.end() && moved != Moved::hit ? Moved::first : moved;
        ++load[player];
    };
    for (std::size_t i = 0; i < helpers.size(); ++i) {
        const Helper& h = helpers[i];
        const auto was = last_.find(h.key);
        if (h.hitter && metres(h, *h.hitter)) {
            give(i, *h.hitter, Why::hitter, Moved::hit);
        } else if (was != last_.end() && metres(h, was->second)) {
            give(i, was->second, Why::nearest, Moved::none);
        }
    }
    for (std::size_t i = 0; i < helpers.size(); ++i) {
        if (picks[i]) continue;
        std::optional<std::uint8_t> best;
        float best_m = 0.0f;
        for (const Candidate& c : helpers[i].candidates) {
            const auto d = metres(helpers[i], c.player);
            if (!d) continue;
            if (!best || load[c.player] < load[*best] || (load[c.player] == load[*best] && *d < best_m)) {
                best = c.player;
                best_m = *d;
            }
        }
        if (!best) continue;
        const auto was = last_.find(helpers[i].key);
        const bool here = was != last_.end() &&
                          std::any_of(helpers[i].candidates.begin(), helpers[i].candidates.end(),
                                      [&](const Candidate& c) { return c.ok && c.player == was->second; });
        give(i, *best, Why::nearest, here ? Moved::far : Moved::out);
    }
    // One move: the widest difference, the helper nearest to its new player.
    std::optional<std::size_t> from;
    std::uint8_t to = 0;
    int widest = 1;
    float nearest = 0.0f;
    for (std::size_t i = 0; i < helpers.size(); ++i) {
        if (!picks[i] || picks[i]->why == Why::hitter) continue;
        for (const Candidate& c : helpers[i].candidates) {
            const auto d = metres(helpers[i], c.player);
            const int more = load[picks[i]->player] - load[c.player];
            if (!d || more < 2 || more < widest || (more == widest && from && *d >= nearest)) continue;
            from = i;
            to = c.player;
            widest = more;
            nearest = *d;
        }
    }
    if (from) give(*from, to, Why::nearest, Moved::even);
    last_.clear();
    const auto hit_before = std::exchange(hit_, {});
    for (std::size_t i = 0; i < helpers.size(); ++i) {
        if (!picks[i]) continue;
        last_[helpers[i].key] = picks[i]->player;
        if (picks[i]->why != Why::hitter) continue;
        hit_[helpers[i].key] = picks[i]->player;
        const auto was = hit_before.find(helpers[i].key);
        picks[i]->hit_new = was == hit_before.end() || was->second != picks[i]->player;
    }
    return picks;
}

std::string_view MovedName(Pick::Moved moved) {
    switch (moved) {
        case Pick::Moved::none: return "the same";
        case Pick::Moved::first: return "its first";
        case Pick::Moved::hit: return "hit it";
        case Pick::Moved::out: return "the player it had is out: event, loading, down, away or no body here";
        case Pick::Moved::far: return "the player it had is too far";
        case Pick::Moved::even: return "that player had fewer";
    }
    return "?";
}

bool LandOnly(std::string_view actor) { return actor == kMorpha; }

std::optional<std::string_view> FollowsRoot(std::string_view actor) {
    if (actor == kBongoLeftHand || actor == kBongoRightHand) return kBongo;
    return std::nullopt;
}

std::vector<std::size_t> RootsFirst(std::span<const std::string_view> actors) {
    std::vector<std::size_t> order;
    order.reserve(actors.size());
    for (const bool parts : {false, true}) {
        for (std::size_t i = 0; i < actors.size(); ++i) {
            if (FollowsRoot(actors[i]).has_value() == parts) order.push_back(i);
        }
    }
    return order;
}

bool KeepsOwnTarget(std::string_view actor) { return actor == kMorphaTentacle || HoldsTargetBody(actor); }

bool HoldsTargetBody(std::string_view actor) { return CoopEnemyBase::Of(actor) == kMeg; }

std::optional<std::string_view> PartOrderKey(std::string_view part) {
    if (part == kBongoLeftHand) return "Enemy_DungeonBoss_BongoBongo_LeftHandState";
    if (part == kBongoRightHand) return "Enemy_DungeonBoss_BongoBongo_RightHandState";
    return std::nullopt;
}

bool HandKeepsOurLink(std::int32_t order, std::optional<bool> attacking, bool clap_any) {
    if (attacking == false) return false;  // the order is over (nothing resets it)
    return order == kHandClench || (order == kHandClap && !clap_any);
}

bool PartPickAtOnce(bool our_link, std::optional<bool> attacking) { return our_link || attacking == false; }

bool KeepsOurLink(std::string_view actor, std::optional<std::int32_t> now_attack) {
    return (actor == kMorpha || actor == kMorphaTentacle) && now_attack == kMorphaSpin;
}

void FilterLand(std::span<Candidate> candidates, std::uint32_t in_water) {
    for (Candidate& c : candidates) {
        if (c.player != 0 && c.player < 32 && (in_water >> c.player & 1u) != 0) c.ok = false;
    }
}

std::optional<Stage> StageOf(std::string_view actor) {
    // The drum's middle (docs/dungeons-boss.md) and BongoBongoParam's DamageStageRadius.
    if (actor == kBongo) return Stage{{-138.3f, -11.5f, 22.0f}, 12.0f, 1.0f};
    return std::nullopt;
}

bool OnStage(const Stage& stage, const coop::protocol::Vec3& at) {
    const float dx = at[0] - stage.centre[0], dz = at[2] - stage.centre[2];
    return dx * dx + dz * dz <= stage.radius * stage.radius && at[1] >= stage.centre[1] - stage.below;
}

std::uint32_t FilterStage(std::span<Candidate> candidates, const Stage& stage, bool our_link_up) {
    std::uint32_t on = 0;
    for (const Candidate& c : candidates) {
        if (c.ok && c.player < 32 && (c.player != 0 || our_link_up) && OnStage(stage, c.at)) on |= 1u << c.player;
    }
    if (on == 0) return 0;
    for (Candidate& c : candidates) {
        if (!StageAllows(on, c.player)) c.ok = false;
    }
    return on;
}

bool StageAllows(std::uint32_t on, std::uint8_t player) {
    return on == 0 || (player < 32 && (on >> player & 1u) != 0);
}

bool StageDrops(std::uint32_t on, std::optional<std::uint8_t> held) { return held && !StageAllows(on, *held); }

void FilterOurLink(std::span<Candidate> candidates) {
    for (Candidate& c : candidates) {
        if (c.player != 0) c.ok = false;
    }
}

void FilterGrab(std::span<Candidate> candidates, std::uint32_t runners) {
    for (Candidate& c : candidates) {
        if (c.player != 0 && (c.player >= 32 || (runners >> c.player & 1u) == 0)) c.ok = false;
    }
}

void FilterVillains(std::span<Candidate> candidates, std::uint32_t villains) {
    for (Candidate& c : candidates) {
        if (c.player < 32 && (villains >> c.player & 1u) != 0) c.ok = false;
    }
}

bool InWaterBits(std::uint32_t as_move_bits) {
    constexpr auto at = [] {
        for (std::size_t i = 0; i < proto::kAsVarMoveBools.size(); ++i) {
            if (proto::kAsVarMoveBools[i] == "InWater") return i;
        }
        return proto::kAsVarMoveBools.size();
    }();
    static_assert(at < proto::kAsVarMoveBools.size());
    return (as_move_bits >> at & 1u) != 0;
}

bool AttackHold::Held(std::uint64_t boss, std::uint64_t now_us, std::optional<std::uint64_t> sign) {
    if (!sign) {
        state_.erase(boss);
        return false;
    }
    auto [it, fresh] = state_.try_emplace(boss);
    State& s = it->second;
    if (fresh || s.sign != *sign) {
        s.sign = *sign;
        s.since = now_us;
        return false;
    }
    const std::uint64_t age = now_us - s.since;
    return age >= kAttackWindowUs && age < kAttackHoldMaxUs;
}

void AttackHold::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [&](const auto& e) { return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end(); });
}

void Board::SetSelf(std::uint8_t self) {
    std::lock_guard lock(mutex_);
    self_ = self;
}

std::uint8_t Board::Self() const {
    std::lock_guard lock(mutex_);
    return self_;
}

void Board::Own(std::uint64_t boss, std::optional<std::uint8_t> player) {
    std::lock_guard lock(mutex_);
    owned_[boss].player = player;
}

std::uint32_t Board::Hit(std::uint64_t boss, std::uint8_t player, std::int32_t quarters, const proto::Vec3& at,
                         std::uint64_t now_us,
                         const std::optional<std::array<std::uint32_t, proto::kStrikeKindWords>>& kind) {
    std::lock_guard lock(mutex_);
    Owned& o = owned_[boss];
    proto::BossAimHit h;
    h.seq = ++next_seq_;
    o.seq = h.seq;
    h.player = player;
    h.quarters = std::clamp<std::int32_t>(quarters, 0, proto::kMaxBossAimQuarters);
    h.at = at;
    h.kind = kind;
    o.hits.emplace_back(now_us + kHitShowUs, h);
    while (o.hits.size() > proto::kMaxBossAimHits) o.hits.erase(o.hits.begin());
    return h.seq;
}

std::optional<proto::BossAim> Board::Out(std::uint64_t boss, std::uint64_t now_us, bool* fresh) {
    std::lock_guard lock(mutex_);
    if (fresh != nullptr) *fresh = false;
    const auto it = owned_.find(boss);
    if (it == owned_.end() || self_ == 0) return std::nullopt;
    Owned& o = it->second;
    std::erase_if(o.hits, [now_us](const auto& h) { return h.first <= now_us; });
    if (!o.player && o.hits.empty()) return std::nullopt;
    proto::BossAim aim;
    aim.player = o.player ? (*o.player == 0 ? self_ : *o.player) : 0;
    for (const auto& [until, h] : o.hits) aim.hits.push_back(h);
    const std::uint64_t key = (std::uint64_t{aim.player} << 32) | (aim.hits.empty() ? 0 : aim.hits.back().seq);
    if (key != o.sent_key) {
        o.sent_key = key;
        if (fresh != nullptr) *fresh = true;
    }
    return aim;
}

void Board::KeepOwned(std::span<const std::uint64_t> bosses) {
    std::lock_guard lock(mutex_);
    const auto gone = [bosses](const auto& e) {
        return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end();
    };
    std::erase_if(owned_, gone);
    std::erase_if(marks_, gone);
}

void Board::HitBy(std::uint64_t boss, std::uint8_t player, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    Marks& m = marks_[boss];
    now_us = std::max<std::uint64_t>(now_us, 1);
    if (m.hitter == player && HasTurn(m, now_us)) {
        m.hit_at = now_us;
    } else {
        m.next = player;
        m.next_at = now_us;
    }
    TakeOver(m, now_us);
}

bool Board::Counts(std::uint64_t at, std::uint64_t now_us) {
    return at != 0 && now_us >= at && now_us - at < kHitterUs;
}

void Board::TakeOver(Marks& m, std::uint64_t now_us) {
    if (m.next_at == 0 || (HasTurn(m, now_us) && now_us - m.since < kHitterUs)) return;
    if (Counts(m.next_at, now_us)) {
        m.hitter = m.next;
        m.hit_at = m.next_at;  // (its own time: a player who came close after it keeps the boss, Policy)
        m.since = now_us;
    }
    m.next_at = 0;
}

void Board::Stunned(std::uint64_t boss, bool stunned) {
    std::lock_guard lock(mutex_);
    if (!stunned && marks_.find(boss) == marks_.end()) return;
    marks_[boss].stunned = stunned;
}

Mood Board::MoodOf(std::uint64_t boss, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    Mood mood;
    const auto it = marks_.find(boss);
    if (it == marks_.end()) return mood;
    mood.stunned = it->second.stunned;
    TakeOver(it->second, now_us);
    if (HasTurn(it->second, now_us)) {
        mood.hitter = it->second.hitter;
        mood.hit_at = it->second.hit_at;
        mood.newest_at = std::max(it->second.hit_at, it->second.next_at);
    }
    return mood;
}

std::optional<std::array<std::uint32_t, proto::kStrikeKindWords>> Board::NativeKind(const Given& given) {
    if (!given.kind || ((*given.kind)[0] == 0 && (*given.kind)[1] == 0)) return std::nullopt;
    return given.kind;
}

void Board::In(std::uint64_t copy, const proto::BossAim& aim, std::uint8_t self, const proto::Vec3& from,
              std::uint8_t owner) {
    std::lock_guard lock(mutex_);
    self_ = self;
    Copy& c = copies_[copy];
    if (c.owner != owner) {  // a hand-over: the new owner's seqs are its own count
        c.owner = owner;
        c.seq_in = 0;
    }
    c.player = aim.player;
    for (const proto::BossAimHit& h : aim.hits) {
        if (h.seq <= c.seq_in) continue;
        c.seq_in = h.seq;
        if (self != 0 && h.player == self && h.quarters > 0 && ours_.size() < 16) {
            ours_.push_back(Given{h.seq, h.quarters, h.at, from, h.kind});
        }
    }
}

std::optional<std::uint8_t> Board::AimedAt(std::uint64_t copy) const {
    std::lock_guard lock(mutex_);
    const auto it = copies_.find(copy);
    if (it == copies_.end() || it->second.player == 0) return std::nullopt;
    return it->second.player;
}

std::vector<Board::Given> Board::TakeOurs() {
    std::lock_guard lock(mutex_);
    return std::exchange(ours_, {});
}

void Board::Forget() {
    std::lock_guard lock(mutex_);
    owned_.clear();
    copies_.clear();
    ours_.clear();
    marks_.clear();
}

Board& TheBoard() {
    static Board board;
    return board;
}

}  // namespace CoopBossAim
