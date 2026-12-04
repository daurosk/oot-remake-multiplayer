// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_form_copies.h"

#include <algorithm>
#include <utility>

#include "coop_enemy_forms.h"

namespace CoopFormCopies {

std::optional<std::string> CopyActorFor(std::string_view kind) {
    if (!kind.starts_with(kEnemyPrefix) || kind.size() == kEnemyPrefix.size()) {
        return std::nullopt;
    }
    return std::string(kCopyPrefix) + std::string(kind.substr(kEnemyPrefix.size()));
}

std::optional<std::string> CopyActorFor(std::string_view kind, bool pvp_on, const std::set<std::string>& pack) {
    const auto plain = CopyActorFor(kind);
    if (!plain) {
        return std::nullopt;
    }
    if (pvp_on) {
        std::string foe = std::string(kFoePrefix) + std::string(kind.substr(kEnemyPrefix.size()));
        if (pack.contains(foe)) {
            return foe;
        }
    }
    if (pack.contains(*plain)) {
        return plain;
    }
    return std::nullopt;
}

bool IsFoeActor(std::string_view actor) {
    return actor.starts_with(kFoePrefix) && actor.size() > kFoePrefix.size();
}

HoldStep HoldDelete(Hold& h, bool delete_wanted, const RiderView& rider) {
    if (!delete_wanted) {
        h = Hold{};
        return HoldStep::none;
    }
    const bool landing = h.held && !rider.rides_any && !rider.idle;  // (released, the Rider not idle yet)
    if (rider.rides_this || landing) {
        if (!h.held) {
            h.held = true;
            h.frames = 0;
        }
        ++h.frames;
        if (!h.wait_asked) {
            h.wait_asked = true;
            return HoldStep::hold_wait;
        }
        return h.frames == kHoldLongFrames ? HoldStep::hold_long : HoldStep::hold;
    }
    // Free: the delete runs (h.frames still says how long it was held, for the caller's line); then a fresh hold.
    const std::uint32_t frames = h.frames;
    h = Hold{};
    h.frames = frames;
    return HoldStep::run;
}

std::set<std::string> PackCopiesIn(std::string_view manifest) {
    std::set<std::string> out;
    const std::size_t key = manifest.find("\"forms\"");
    if (key == std::string_view::npos) {
        return out;
    }
    const std::string_view rest = manifest.substr(key);
    for (const CoopEnemyForms::Form& f : CoopEnemyForms::kForms) {
        const auto copy = CopyActorFor(f.enemy);
        if (copy && rest.find("\"" + *copy + "\"") != std::string_view::npos) {
            out.insert(*copy);
        }
        // (A3m: its Foe, listed by phase A3p's build beside it; a kind with none shows its plain copy.)
        if (copy) {
            const std::string foe = std::string(kFoePrefix) + copy->substr(kCopyPrefix.size());
            if (rest.find("\"" + foe + "\"") != std::string_view::npos) {
                out.insert(foe);
            }
        }
    }
    return out;
}

std::vector<std::uint64_t> BodiesToClear(const std::vector<Body>& now) {
    std::vector<std::uint64_t> out;
    for (const Body& b : now) {
        if (b.body != 0 && b.mask != 0 && b.settled && std::find(out.begin(), out.end(), b.body) == out.end()) {
            out.push_back(b.body);
        }
    }
    return out;
}

std::optional<std::uint32_t> CreditFor(const proto::KillCredit& m, std::uint8_t self,
                                       const std::function<std::optional<std::uint32_t>(std::string_view)>& counter_of) {
    if (self == 0 || m.killer != self || m.player_number == self || !counter_of) {
        return std::nullopt;
    }
    return counter_of(m.enemy);
}

bool WorldVerb(std::int32_t verb) {
    return verb == 32 /* Land */ || verb == 33 /* Fall */ || verb == CoopEnemyForms::verb::kInterruptSmallHit ||
           verb == CoopEnemyForms::verb::kInterruptDie;
}

// ---- Sender ----

void Sender::Taken(std::uint32_t epoch, const proto::BossAction& action) {
    if (epoch == 0) {
        return;
    }
    if (epoch != moves_epoch_) {
        moves_epoch_ = epoch;
        moves_ = proto::FormMoves{};
        moves_.epoch = epoch;
        moves_sent_seq_ = 0;
        moves_sent_ms_ = 0;
    }
    ++moves_.seq;
    moves_.recent.push_back(proto::FormMove{moves_.seq, action});
    if (moves_.recent.size() > proto::kMaxBossChanges) {
        moves_.recent.erase(moves_.recent.begin());
    }
}

Sender::Out Sender::Tick(const Ours& ours, bool resend, std::uint64_t now_ms) {
    Out out;
    const bool on = ours.on && ours.epoch != 0 && !ours.kind.empty() && !ours.scene.empty();
    if (on) {
        proto::PlayerForm m;
        m.epoch = ours.epoch;
        m.on = true;
        m.kind = ours.kind;
        m.scene = ours.scene;
        if (!sent_ || *sent_ != m || resend || now_ms - sent_ms_ >= proto::kPlayerFormRepeatMs) {
            out.form = m;
            sent_ = m;
            sent_ms_ = now_ms;
        }
        if (moves_epoch_ == ours.epoch &&
            (moves_.seq != moves_sent_seq_ || now_ms - moves_sent_ms_ >= kMovesRepeatMs)) {
            out.moves = moves_;
            moves_sent_seq_ = moves_.seq;
            moves_sent_ms_ = now_ms;
        }
    } else if (sent_ && sent_->on) {
        // Back to Link: said once, with the form's epoch (a late on of it never brings it back).
        proto::PlayerForm m;
        m.epoch = sent_->epoch;
        m.on = false;
        out.form = m;
        sent_ = m;
        sent_ms_ = now_ms;
    }
    return out;
}

void Sender::Reset() {
    *this = Sender{};
}

// ---- Copies ----

void Copies::Form(const proto::PlayerForm& m, std::uint64_t now_ms) {
    if (m.player_number == proto::kPlayerSelf || m.epoch == 0) {
        return;
    }
    Player& p = players_[m.player_number];
    // (Channel 0 is reliable and in order: the newest message is the player's state now.)
    if (!p.form || p.form->epoch != m.epoch || p.form->scene != m.scene || p.form->on != m.on) {
        p.wanted = false;  // (a new epoch or scene: its own make time and its own give-up)
        p.live = false;
        if (!p.form || p.form->epoch != m.epoch || p.form->scene != m.scene) {
            p.given_up = 0;  // (tried again in a new scene)
        }
    }
    p.form = m;
    p.heard_ms = now_ms;
}

void Copies::Moves(const proto::FormMoves& m) {
    if (m.player_number == proto::kPlayerSelf || m.epoch == 0) {
        return;
    }
    Player& p = players_[m.player_number];
    if (p.moves && (m.epoch < p.moves->epoch || (m.epoch == p.moves->epoch && m.seq <= p.moves->seq))) {
        return;  // (unreliable: an older one that came late)
    }
    p.moves = m;
}

void Copies::HoldBack(std::uint8_t player, bool on) {
    const auto it = players_.find(player);
    if (it == players_.end() || it->second.held == on) {
        return;
    }
    Player& p = it->second;
    p.held = on;
    if (!on && p.moves) {
        p.held_newest = p.moves->recent.empty() ? 0 : p.moves->recent.back().seq;
        p.held_epoch = p.moves->epoch;
    }
}

bool Copies::Held(std::uint8_t player) const {
    const auto it = players_.find(player);
    return it != players_.end() && it->second.held;
}

void Copies::Forget(std::uint8_t player) {
    players_.erase(player);
}

void Copies::Clear() {
    players_.clear();
}

std::vector<Copies::Want> Copies::Plan(const std::optional<std::string>& scene, const std::set<std::string>& pack,
                                       std::uint64_t now_ms, std::vector<Want>* gave_up,
                                       const std::set<std::uint8_t>& pvp) {
    std::vector<Want> out;
    for (auto& [number, p] : players_) {
        std::optional<std::string> actor;
        if (p.form && p.form->on && scene && p.form->scene == *scene && now_ms - p.heard_ms < kStaleMs &&
            p.given_up != p.form->epoch) {
            // (none: an old pack, or a kind this pack has no copy of: their Link copy stays)
            actor = CopyActorFor(p.form->kind, pvp.contains(number), pack);
        }
        if (!actor) {
            p.wanted = false;
            p.live = false;
            continue;
        }
        if (!p.wanted || p.wanted_actor != *actor) {
            // (A3m: a PvP switch is a new copy, as a kind change is: its own make time, not live yet)
            p.wanted = true;
            p.wanted_actor = *actor;
            p.wanted_ms = now_ms;
            p.live = false;
        }
        Want w{number, p.form->epoch, *actor, IsFoeActor(*actor)};
        if (!p.live && now_ms - p.wanted_ms >= kMakeMs) {
            p.given_up = p.form->epoch;
            p.wanted = false;
            if (gave_up != nullptr) {
                gave_up->push_back(w);
            }
            continue;
        }
        out.push_back(std::move(w));
    }
    return out;
}

void Copies::Live(std::uint8_t player, std::uint32_t epoch, bool live) {
    const auto it = players_.find(player);
    if (it == players_.end() || !it->second.form || it->second.form->epoch != epoch || !it->second.wanted) {
        return;
    }
    it->second.live = live;
}

void Copies::Delay(std::uint8_t player, std::uint64_t now_ms) {
    const auto it = players_.find(player);
    if (it != players_.end() && it->second.wanted && !it->second.live) {
        it->second.wanted_ms = now_ms;
    }
}

std::set<std::uint8_t> Copies::HideLinkOf() const {
    std::set<std::uint8_t> out;
    for (const auto& [number, p] : players_) {
        if (p.wanted && p.live) {
            out.insert(number);
        }
    }
    return out;
}

std::optional<std::string> Copies::FormKindOf(std::uint8_t player) const {
    const auto it = players_.find(player);
    if (it == players_.end() || !it->second.form || !it->second.form->on || it->second.form->kind.empty()) {
        return std::nullopt;
    }
    return it->second.form->kind;
}

Copies::Next Copies::After(std::uint8_t player, std::uint32_t epoch, std::uint32_t done) const {
    Next next;
    const auto it = players_.find(player);
    if (it == players_.end() || !it->second.moves || it->second.moves->epoch != epoch) {
        return next;
    }
    if (it->second.held) {
        return next;  // design-form-grab phase 1: held back (kept, not asked)
    }
    const proto::FormMoves& m = *it->second.moves;
    if (m.recent.empty() || m.recent.back().seq <= done) {
        return next;
    }
    const bool after_hold = it->second.held_epoch == epoch && done < it->second.held_newest;
    if (done == 0 || after_hold || m.recent.front().seq > done + 1) {
        // A fresh copy, or it missed more than the message holds: the state now, the newest move only.
        next.restart = true;
        next.moves.push_back(m.recent.back());
        return next;
    }
    for (const proto::FormMove& move : m.recent) {
        if (move.seq > done) {
            next.moves.push_back(move);
        }
    }
    return next;
}

std::optional<proto::FormMove> Copies::ToAsk(const std::vector<proto::FormMove>& moves, std::uint32_t done) {
    // (The game's verb enum, coop_enemy_forms.h verb: Walk 1, Run 4, Wait 40: the stick's and the idle moves.)
    const auto plain = [](std::int32_t v) { return v == 1 || v == 4 || v == 40; };
    std::optional<proto::FormMove> pick;
    for (const proto::FormMove& m : moves) {
        if (m.seq <= done) {
            continue;
        }
        if (!pick) {
            pick = m;
        } else if (plain(pick->action.verb) && !plain(m.action.verb)) {
            pick = m;  // (the older walk / wait skipped: the newer move goes now)
        }
        if (!plain(pick->action.verb)) {
            break;  // (a move that plays: asked in order, the next ones after it)
        }
    }
    return pick;
}

std::optional<Copies::Ask> Copies::AskNow(bool live, const std::vector<proto::FormMove>& moves, std::uint32_t done) {
    if (!live) {
        return std::nullopt;
    }
    const auto pick = ToAsk(moves, done);
    if (!pick) {
        return std::nullopt;
    }
    return Ask{*pick, kCopyNode, pick->action.changed};
}

}  // namespace CoopFormCopies
