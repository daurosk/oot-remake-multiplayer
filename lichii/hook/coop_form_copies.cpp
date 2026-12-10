// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_form_copies.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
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
    if (auto spirit = SpiritActorFor(kind)) {
        // (a Heroes vs Villains spirit: the fairy, never a Foe; only when the pack has it: hv-night rows 1/16/R1, a
        // pack without it timed the create out and the Villain's Link stayed shown)
        if (pack.contains(*spirit)) {
            return spirit;
        }
        return std::nullopt;
    }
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
    if (rest.find("\"" + std::string(kSpiritActor) + "\"") != std::string_view::npos) {
        out.insert(std::string(kSpiritActor));  // (Heroes vs Villains: the spirit's fairy, listed with the forms)
    }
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

bool RowsUsable(const std::optional<Rows>& rows) {
    return rows && std::all_of(rows->begin(), rows->end(), [](float v) { return std::isfinite(v); });
}

std::optional<SnapPlan> SnapNow(const Place& at, const std::optional<Rows>& rows_at, const Place& target,
                                const std::optional<Rows>& rows_want) {
    const float dx = at[0] - target[0], dy = at[1] - target[1], dz = at[2] - target[2];
    SnapPlan plan;
    plan.place = std::sqrt(dx * dx + dy * dy + dz * dz) > kSnapPlaceM;
    if (RowsUsable(rows_want)) {
        bool differ = !rows_at;
        for (std::size_t i = 0; !differ && i < rows_want->size(); ++i) {
            // (a NaN read of its own rows differs too: !(d <= eps))
            differ = !(std::fabs((*rows_at)[i] - (*rows_want)[i]) <= kSnapRowEps);
        }
        plan.rows = differ || plan.place;
        // The setter applies the whole +0x31c..+0x34b transform: a turn on the spot writes the place as well.
        plan.place = plan.place || plan.rows;
    }
    if (!plan.place && !plan.rows) {
        return std::nullopt;
    }
    return plan;
}

void WritePendingTransform(const WriteFn& write, std::uint64_t actor, const Place& target, const Rows& rows) {
    write(actor + kSnapPositionPending, target.data(), sizeof target);
    write(actor + kSnapRotationPending, rows.data(), sizeof rows);
}

bool WriteSnap(const WriteFn& write, std::uint64_t actor, const SnapPlan& plan, const Place& target,
               const std::optional<Rows>& rows_want) {
    if (!write || actor == 0 || !plan.place || !write(actor + kSnapPosition, target.data(), sizeof target)) {
        return false;
    }
    if (plan.rows && RowsUsable(rows_want) && write(actor + kSnapRotation, rows_want->data(), sizeof *rows_want)) {
        WritePendingTransform(write, actor, target, *rows_want);
    }
    return true;
}

float YawDegrees(const Rows& rows) {
    return static_cast<float>(std::atan2(rows[2], rows[8]) * 180.0 / 3.14159265358979323846);
}

FoeMiss FoeMissWhy(std::optional<std::int32_t> life_before, bool guard_on) {
    if (life_before && *life_before <= 0) {
        return FoeMiss::downed;
    }
    return guard_on ? FoeMiss::guard : FoeMiss::no_damage;
}

std::optional<proto::PvpHurt> HurtOf(const FoeHit& h) {
    if (h.player == 0 || h.player > proto::kMaxPlayers) {
        return std::nullopt;
    }
    if (h.miss) {
        if (*h.miss != FoeMiss::guard) {
            return std::nullopt;
        }
        proto::PvpHurt guarded;
        guarded.attacker = h.player;
        guarded.amount = 0;
        guarded.life = std::clamp<std::int32_t>(h.life_after.value_or(0), 0, proto::kMaxPvpLife);
        guarded.flags = proto::pvp_hurt::guarded;
        return guarded;
    }
    if (h.amount <= 0) {
        return std::nullopt;
    }
    proto::PvpHurt hurt;
    hurt.attacker = h.player;
    hurt.amount = std::clamp<std::int32_t>(h.amount, 0, proto::kMaxPvpLife);
    hurt.life = std::clamp<std::int32_t>(h.life_after.value_or(0), 0, proto::kMaxPvpLife);
    hurt.flags = h.life_after && *h.life_after <= 0 ? proto::pvp_hurt::died : 0;
    return hurt;
}

HitStatus HitStatusOf(std::string_view enemy, std::int32_t verb) {
    constexpr std::int32_t kBasicAttack = 112;  // (the breath of the Freezard and the Dodongo)
    if (enemy == "Enemy_Wolfos_White" || (enemy == "Enemy_Freezard" && verb == kBasicAttack)) {
        return HitStatus::frozen;
    }
    if (enemy == "Enemy_TorchSlug" || (enemy == "Enemy_Dodongo" && verb == kBasicAttack)) {
        return HitStatus::burning;
    }
    return HitStatus::none;
}

std::string_view HitStatusName(HitStatus s) {
    switch (s) {
    case HitStatus::none: return "none";
    case HitStatus::frozen: return "frozen";
    case HitStatus::burning: return "burning";
    }
    return "?";
}

std::string FoeHitLine(const FoeHit& h, std::string_view kind) {
    char strength[16];
    std::snprintf(strength, sizeof strength, "%#x", h.strength);
    return "form foe: P" + std::to_string(h.player) + "'s " + (kind.empty() ? std::string("form") : std::string(kind)) +
           " hit our " + (h.on_form ? "form" : "Link") + ": " + std::to_string(h.amount) + " quarters, strength " +
           strength + ", life " + (h.life_after ? std::to_string(*h.life_after) : std::string("not read"));
}

std::string FoeMissLine(const FoeHit& h, std::string_view kind) {
    const char* why = !h.miss                         ? "no damage"
                      : *h.miss == FoeMiss::downed    ? "downed"
                      : *h.miss == FoeMiss::guard     ? "guard"
                                                      : "no damage";
    return "form foe: P" + std::to_string(h.player) + "'s " + (kind.empty() ? std::string("form") : std::string(kind)) +
           " touched our " + (h.on_form ? "form" : "Link") + ": sum " + std::to_string(std::min(h.amount, 0)) + " (" +
           why + ")";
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

void Sender::Taken(std::uint32_t epoch, const proto::BossAction& action, std::string_view variant) {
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
    moves_.recent.push_back(proto::FormMove{moves_.seq, action, std::string(variant)});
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

void Copies::Form(const proto::PlayerForm& m, std::uint64_t now_ms, std::uint64_t off_hold_ms) {
    if (m.player_number == proto::kPlayerSelf || m.epoch == 0) {
        return;
    }
    Player& p = players_[m.player_number];
    // (Channel 0 is reliable and in order: the newest message is the player's state now.)
    if (!p.form || p.form->epoch != m.epoch || p.form->scene != m.scene || p.form->on != m.on) {
        // hv-night R4: a shown form followed at once by another in the same scene (a Villain's form dies into its
        // spirit) keeps the Link copy hidden until the new copy is live or given up, never shown in between.
        // The Villain's game says "back to Link" a frame before its spirit's form (NEXT2-13 R4): a shown form's off
        // keeps the Link hidden for kBridgeOffMs, and a form within it carries the bridge on (an off names no scene;
        // a form in another scene is not planned here, which ends the bridge in Plan).
        const bool shown = p.wanted && p.live && p.form && p.form->on;
        const bool same = p.form && p.form->scene == m.scene;
        // NEXT2-15 R4: a live copy lost here (killed on our screen) holds the same window (Live) until the off
        // and the spirit's form come.
        const bool waiting = p.bridge && now_ms < p.bridge_until;
        if (((shown && same) || waiting) && m.on) {
            p.bridge = true;
            p.bridge_until = UINT64_MAX;  // (until the new copy is live or given up)
        } else if ((shown || waiting) && !m.on) {
            // (R4, 2026-12-09: the off came during a lost copy's hold and cut it to kBridgeOffMs; never shorter now)
            const std::uint64_t until = now_ms + off_hold_ms;
            p.bridge_until = waiting ? std::max(p.bridge_until, until) : until;
            p.bridge = true;
        } else {
            p.bridge = false;
        }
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
        if (p.bridge && p.bridge_until != UINT64_MAX && now_ms >= p.bridge_until) {
            p.bridge = false;  // (a timed hold ends on every path: no next form came)
        }
        std::optional<std::string> actor;
        if (p.form && p.form->on && scene && p.form->scene == *scene && now_ms - p.heard_ms < kStaleMs &&
            p.given_up != p.form->epoch) {
            // (none: an old pack, or a kind this pack has no copy of: their Link copy stays)
            actor = CopyActorFor(p.form->kind, pvp.contains(number), pack);
        }
        if (!actor) {
            p.wanted = false;
            p.live = false;
            if (now_ms >= p.bridge_until || (p.form && p.form->on && p.bridge_until == UINT64_MAX)) {
                p.bridge = false;  // (an off's bridge waits out kBridgeOffMs for the next form)
            }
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
            if (p.bridge_until == UINT64_MAX || now_ms >= p.bridge_until) {
                p.bridge = false;  // (a lost copy's window still waits for the off and the next form)
            }
            if (gave_up != nullptr) {
                gave_up->push_back(w);
            }
            continue;
        }
        out.push_back(std::move(w));
    }
    return out;
}

void Copies::Live(std::uint8_t player, std::uint32_t epoch, bool live, std::uint64_t now_ms) {
    const auto it = players_.find(player);
    if (it == players_.end() || !it->second.form || it->second.form->epoch != epoch || !it->second.wanted) {
        return;
    }
    if (it->second.live && !live && it->second.form->on) {
        // NEXT2-15 R4: the live copy is gone here before its player says so (killed on our screen): the Link
        // stays hidden for kLostHoldMs, for the off (after the owner's whole death) and the spirit's form to come.
        it->second.bridge = true;
        it->second.bridge_until = now_ms + kLostHoldMs;
    }
    it->second.live = live;
    if (live) {
        it->second.bridge = false;  // (the new copy is there: the plain rule again)
    }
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
        if ((p.wanted && p.live) || p.bridge) {
            out.insert(number);
        }
    }
    return out;
}

std::string Copies::Explain(std::uint8_t player, std::uint64_t now_ms) const {
    const auto it = players_.find(player);
    if (it == players_.end()) {
        return "no form heard (forgotten)";
    }
    const Player& p = it->second;
    std::string out = p.form ? ("form " + std::string(p.form->on ? "on" : "off") + " epoch " +
                                std::to_string(p.form->epoch) + " kind " + p.form->kind + " scene " + p.form->scene)
                             : std::string("no form");
    out += std::string(", copy ") + (p.wanted ? (p.live ? "live" : "wanted, not live") : "not wanted");
    if (p.form && p.given_up == p.form->epoch) out += " (given up)";
    if (p.form && now_ms - p.heard_ms >= kStaleMs) out += " (stale)";
    if (!p.bridge) {
        out += ", no hold";
    } else if (p.bridge_until == UINT64_MAX) {
        out += ", hold until the new copy is live";
    } else {
        out += ", hold " + std::to_string(p.bridge_until > now_ms ? p.bridge_until - now_ms : 0) + " ms left";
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
    // (The game's verb enum, coop_enemy_forms.h verb: Walk 1, Run 4, Wait 40: the stick's and the idle moves; a
    // variation of one, the ReDead's scream Walk:Paralysis, is a move that plays: design-form-actions-all P2.)
    const auto plain = [](const proto::FormMove& m) {
        const std::int32_t v = m.action.verb;
        return m.variant.empty() && (v == 1 || v == 4 || v == 40);
    };
    std::optional<proto::FormMove> pick;
    for (const proto::FormMove& m : moves) {
        if (m.seq <= done) {
            continue;
        }
        if (!pick) {
            pick = m;
        } else if (plain(*pick) && !plain(m)) {
            pick = m;  // (the older walk / wait skipped: the newer move goes now)
        }
        if (!plain(*pick)) {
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

float GapBoundM(float native_mps) {
    return 1.5f * native_mps * kGapFrameS;
}

bool RepeatsEachFrame(std::int32_t verb, const Loco& kind, std::string_view variant) {
    return variant.empty() && !kind.hop && verb != 0 && (verb == kind.walk || verb == kind.run);
}

bool IsScreamAsk(std::string_view enemy, const proto::FormMove& move) {
    const bool screamer = (enemy.starts_with("Enemy_ReDead") || enemy.starts_with("Enemy_Gibdo")) &&
                          enemy.find("_Dictionary") == std::string_view::npos;
    return screamer && move.variant == kScreamVariant;
}

ScreamReach ScreamReaches(const Place& copy, const std::optional<Rows>& rows, const Place& link) {
    const float dx = link[0] - copy[0], dy = link[1] - copy[1], dz = link[2] - copy[2];
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)) {
        return ScreamReach::unknown;
    }
    const float flat = std::sqrt(dx * dx + dz * dz);
    if (flat > kScreamReachM) {
        return ScreamReach::far;
    }
    if (std::fabs(dy) > kScreamHighM) {
        return ScreamReach::other_floor;
    }
    if (!RowsUsable(rows) || flat < 0.01f) {
        return ScreamReach::in;
    }
    const float fx = (*rows)[2], fz = (*rows)[8];
    const float fl = std::sqrt(fx * fx + fz * fz);
    if (!(fl > 1e-4f)) {
        return ScreamReach::in;
    }
    const float cosine = (fx * dx + fz * dz) / (fl * flat);
    return cosine >= std::cos(kScreamAngleDeg * 3.14159265f / 180.0f) ? ScreamReach::in : ScreamReach::behind;
}

std::string_view ScreamReachName(ScreamReach r) {
    switch (r) {
    case ScreamReach::in: return "in its reach";
    case ScreamReach::far: return "too far (over 5.5 m)";
    case ScreamReach::other_floor: return "on another floor (over 2.5 m up or down)";
    case ScreamReach::behind: return "outside its front (over 45 degrees)";
    case ScreamReach::unknown: return "place unknown";
    }
    return "?";
}

Place LeadPlace(const Place& at, const std::optional<Rows>& rows, float m) {
    if (!RowsUsable(rows) || ((*rows)[2] == 0.0f && (*rows)[8] == 0.0f)) {
        return at;
    }
    const float yaw = std::atan2((*rows)[2], (*rows)[8]);
    return {at[0] + m * std::sin(yaw), at[1], at[2] + m * std::cos(yaw)};
}

std::optional<Copies::Ask> Copies::RepeatNow(bool live, const std::optional<proto::FormMove>& repeat,
                                             std::optional<std::int32_t> slot, const Place& at,
                                             const std::optional<Rows>& rows, bool lead) {
    if (!live || !repeat || (slot && WorldVerb(*slot))) {
        return std::nullopt;
    }
    Ask a{*repeat, kCopyNode, false};
    a.move.action.flags = 0;  // (no start-over: a repeat only updates the place, fact 2)
    a.move.action.changed = false;
    if (lead) {
        const Place p = LeadPlace(at, rows, kRepeatLeadM);
        a.move.action.places[0] = proto::Vec3{p[0], p[1], p[2]};
    }
    return a;
}

}  // namespace CoopFormCopies
