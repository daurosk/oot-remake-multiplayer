// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains step 3 (docs/heroes-villains.md "Possession"), shaped after the step 0 probe
// (coop_hv_probe.cpp): the same hide, carry, place and resume calls, with the server's POSSESS_ASK and POSSESS_STATE.
#include "coop_heroes_villains_game.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <variant>

#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "common/logging.h"
#include "coop_boss_native.h"
#include "coop_caller_orders.h"
#include "coop_difficulty.h"
#include "coop_enemy_forms_game.h"
#include "coop_enemy_forms_kinds.h"
#include "coop_fairy.h"
#include "coop_form_copies.h"
#include "coop_heroes_villains.h"
#include "coop_hv_life.h"
#include "coop_hv_malice.h"
#include "coop_hv_mode.h"
#include "coop_hv_possess.h"
#include "coop_hv_raise.h"
#include "coop_hv_side_game.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_svc.h"

namespace CoopHvGame {
namespace {

namespace bn = CoopBossNative;
namespace ef = CoopEnemyForms;
namespace fc = CoopFormCopies;
namespace hv = CoopHeroesVillains;
namespace hp = CoopHvPossess;
namespace proto = coop::protocol;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;  // 0x270
constexpr std::uint64_t kComponentBsa = bn::addr::kComponentBsa;        // 0x188
constexpr std::uint64_t kBsaBrainVerb = bn::addr::kBsaBrainVerb;        // 0x28
constexpr std::uint64_t kComponentLife = bn::addr::kComponentLife;      // 0x2b8
constexpr std::uint64_t kLifeValue = 0x1c10;  // its value entry, the life at its +8 (coop_objects.cpp kLifeValue)
constexpr std::uint64_t kLifeMax = 0x1c18;    // its max entry, the max at its +8 (coop_objects.cpp kLifeMax)
constexpr std::uint64_t kAskWaitMs = 3000;    // no answer to our POSSESS_ASK this long: asked again on the next touch
constexpr std::uint64_t kAfterMs = 1000;      // after a refusal or an end: no touch counted
constexpr std::uint64_t kFormWaitMs = 5000;   // the form not on this long after "possessed": the enemy put back

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: hv: {}", text);
}

std::string At(const std::array<float, 3>& p) {
    char b[64];
    std::snprintf(b, sizeof b, "(%.1f, %.1f, %.1f)", p[0], p[1], p[2]);
    return b;
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// Shared between the walk (present thread), the network thread, the frame and the game's caller.
struct Shared {
    std::mutex mutex;
    std::vector<Seen> enemies;
    std::optional<std::array<float, 3>> link;
    std::uint64_t main = 0;
    std::uint8_t self = 0;
    std::deque<proto::PossessState> in;                            // POSSESS_STATEs for the caller
    std::deque<std::variant<proto::PossessAsk, proto::PossessState, proto::RaiseAsk>> out;  // for the frame to send
    hp::LastHit last_hit;
    std::vector<std::string> lines;  // -> our chat
    CoopHvMalice::Meter malice;      // our Malice, as the server last said
    CoopHvRaise::List raise;                 // our raises: the open ask, the enemies made
    std::vector<std::uint64_t> risen;        // newly made ones, for the caller (CoopHvRaise::Risen)
    std::set<proto::ObjectId> possessed;     // the enemies other Villains are in: no model of a raise
};

Shared& TheShared() {
    static Shared s;
    return s;
}

std::atomic<std::uint64_t>& HeldStore() {
    static std::atomic<std::uint64_t> a{0};
    return a;
}

// A line for our chat (the Villain's own; read by TakeLines).
void Chat(std::string line) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    if (s.lines.size() < 8) s.lines.push_back(std::move(line));
}

void Send(std::variant<proto::PossessAsk, proto::PossessState, proto::RaiseAsk> m) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.out.push_back(std::move(m));
}

class Possession {
public:
    // The enemy we hold hidden under our form (0: none, or its form died and it is to be killed).
    std::uint64_t HeldActor() const {
        const bool holding = state_ == State::hiding || state_ == State::possessing || state_ == State::carrying ||
                             state_ == State::placing;
        return taken_ && holding && !taken_->died && !release_sent_ ? taken_->actor : 0;
    }

    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main) {
        if (after_call) {
            return Answer(guest, result, main);
        }
        std::vector<Seen> enemies;
        std::optional<std::array<float, 3>> link;
        std::deque<proto::PossessState> in;
        std::uint8_t self = 0;
        {
            Shared& s = TheShared();
            std::lock_guard lock(s.mutex);
            enemies = s.enemies;
            link = s.link;
            self = s.self;
            in.swap(s.in);
            for (const std::uint64_t a : s.risen) risen_.Add(a);
            s.risen.clear();
        }
        const std::uint64_t now = NowMs();
        for (const proto::PossessState& m : in) {
            OnState(m, self, now);
        }
        if (self == 0) OutOfSession();
        if (auto c = Copies(guest, enemies, main, self)) {
            return c;
        }
        switch (state_) {
        case State::idle:
            return Idle(guest, enemies, link, now, main);
        case State::possessing:
            return Possessing(guest, enemies, link, now, main);
        case State::layering:  // (a chain cut short by the call cap)
            // Always through Possessing: its ActorPresent check runs first (an enemy that unloaded in between resets
            // the chain: no setter call on freed bodies), then Layers resumes a cut give-back (BackPending) or asks
            // an Off chain again from the bodies read.
            carried_.FrameCut();
            state_ = State::possessing;
            return Possessing(guest, enemies, link, now, main);
        default:
            return std::nullopt;
        }
    }

private:
    enum class State : std::uint8_t { idle, hiding, possessing, carrying, layering, placing, resuming, copy };
    struct Taken {
        proto::ObjectId id;
        std::uint64_t actor = 0;
        std::uint64_t bsa = 0;
        std::string name;
        std::int32_t old_verb = 0;
        std::array<float, 3> form_at{};
        std::int32_t life = 0;
        std::optional<CoopHvLife::HandOver> over;  // bonus life L1: read once it is hidden (none: not read)
        bool form_seen = false;
        bool died = false;
        bool server_ended = false;  // the server ended it (leash, round) or we left the session: no message back
        bool by_press = false;      // the player's own forms-button end (reason none; any other end is forced)
        bool life_back = false;     // a lower life was written back into it (hp::Ended: the leave is then forced)
        std::uint64_t since_ms = 0;
    };
    struct Copy {  // another player's possession: our copy of the enemy hidden
        std::uint64_t actor = 0;
        std::uint64_t bsa = 0;
        std::int32_t old_verb = 0;
        bool hidden = false;  // the hide call answered
        bool show = false;    // the possession ended: its old verb back
    };

    void OnState(const proto::PossessState& m, std::uint8_t self, std::uint64_t now) {
        const std::optional<proto::ObjectId> asked = asked_ ? std::optional(asked_->id) : std::nullopt;
        const std::optional<proto::ObjectId> taken = taken_ ? std::optional(taken_->id) : std::nullopt;
        switch (hp::ActFor(m, self, asked, taken)) {
        case hp::Act::take:
            go_ = true;  // (Idle hides it)
            break;
        case hp::Act::refused: {
            const std::string name = asked_ ? asked_->name : std::string("?");
            Say("take of " + name + " refused (reason " + std::to_string(static_cast<int>(m.reason)) + ": " +
                hp::ReasonText(m.reason) + ")");
            {
                Shared& s = TheShared();
                std::lock_guard lock(s.mutex);
                if (s.lines.size() < 8) s.lines.push_back(hp::RefusedLine(name, m.reason, m.cooldown_tenths));
            }
            asked_.reset();
            state_ = State::idle;
            quiet_until_ms_ = now + std::max<std::uint64_t>(kAfterMs, m.cooldown_tenths * 100ull);
            touch_.Reset();
            break;
        }
        case hp::Act::end:
            if (release_sent_) {  // our own end, confirmed
                release_sent_ = false;
                taken_.reset();
                break;
            }
            Say("the server ended our possession (reason " + std::to_string(static_cast<int>(m.reason)) + ": " +
                hp::ReasonText(m.reason) + ")");
            taken_->server_ended = true;
            CoopEnemyFormsGame::EndForm();
            break;
        case hp::Act::hide_copy:
            copies_[m.id].show = false;
            break;
        case hp::Act::show_copy:
        case hp::Act::dead_copy:
            if (auto it = copies_.find(m.id); it != copies_.end()) it->second.show = true;
            break;
        case hp::Act::stale:
            // A take we no longer wait for (after our ask's timeout): the server holds it, the others hide the enemy.
            Say("late take of " + std::to_string(m.id.value) + ": released");
            Send(hp::Ended(m.id, false, 0, false));
            break;
        case hp::Act::none:
            // Our own release turned down (hit just before it): asked again a little later.
            if (m.player_number == self && m.status == proto::PossessStatus::possessed && release_sent_) {
                release_again_ms_ = now + hp::kReleaseAgainMs;
                release_at_ms_ = now;
            }
            break;
        }
    }

    // Out of the session: no more ends come. Our copies shown again (Copies), our own possession ended here.
    void OutOfSession() {
        asked_.reset();
        go_ = false;
        if (!taken_) return;
        if (release_sent_ && state_ == State::idle) {
            release_sent_ = false;
            taken_.reset();
        } else if (!taken_->server_ended) {
            taken_->server_ended = true;
            CoopEnemyFormsGame::EndForm();
        }
    }

    // Other players' possessions: our copy's brain verb 62 while possessed, its old verb after.
    std::optional<CoopPuppet::Call> Copies(CoopPuppet::Guest& guest, const std::vector<Seen>& enemies,
                                           std::uint64_t main, std::uint8_t self) {
        if (state_ != State::idle && state_ != State::possessing) return std::nullopt;
        for (auto it = copies_.begin(); it != copies_.end();) {
            Copy& c = it->second;
            c.show = hp::ShowCopy(c.show, self);
            if (c.actor == 0) {
                for (const Seen& e : enemies) {
                    if (e.id && *e.id == it->first) c.actor = e.actor;
                }
                if (c.actor == 0) {  // not loaded here: nothing to hide (it may load later, still hidden)
                    if (c.show) it = copies_.erase(it); else ++it;
                    continue;
                }
            }
            if (!CoopFairy::ActorPresent(guest, c.actor)) {
                it = copies_.erase(it);
                continue;
            }
            if (!c.hidden && !c.show) {
                std::uint64_t table = 0;
                if (!guest.Read(c.actor + kActorComponents, &table, sizeof table) || table == 0 ||
                    !guest.Read(table + kComponentBsa, &c.bsa, sizeof c.bsa) || c.bsa == 0 ||
                    !guest.Read(c.bsa + kBsaBrainVerb, &c.old_verb, sizeof c.old_verb)) {
                    it = copies_.erase(it);
                    continue;
                }
                if (!bn::addr::BrainVerbSettable(c.old_verb)) {
                    // rca-brain-root-null-c9a58-0144: its brain not started yet (verb 0): no verb to give back at the
                    // show (a set of 0 walks its root into a node the game never built). Hidden once it has one.
                    ++it;
                    continue;
                }
                c.hidden = true;
                return Verb(c.bsa, hv::kHiddenBrainVerb, main, it->first);
            }
            if (c.hidden && c.show) {
                const std::uint64_t bsa = c.bsa;
                const std::int32_t verb = c.old_verb;
                const proto::ObjectId id = it->first;
                copies_.erase(it);
                return Verb(bsa, verb, main, id);
            }
            ++it;
        }
        return std::nullopt;
    }

    std::optional<CoopPuppet::Call> Verb(std::uint64_t bsa, std::int32_t verb, std::uint64_t main,
                                         const proto::ObjectId& id) {
        copy_return_ = state_;
        state_ = State::copy;
        Say("copy " + std::to_string(id.value) + ": brain verb " + std::to_string(verb));
        CoopPuppet::Call c;
        c.function = main + bn::addr::kSetBrainVerb;
        c.x[0] = bsa;
        c.x[1] = static_cast<std::uint32_t>(verb);
        c.x[2] = 1;  // force
        c.x[3] = 0;
        return c;
    }

    std::optional<CoopPuppet::Call> Idle(CoopPuppet::Guest& guest, const std::vector<Seen>& enemies,
                                         const std::optional<std::array<float, 3>>& link, std::uint64_t now,
                                         std::uint64_t main) {
        if (release_sent_ && release_again_ms_ != 0 && now >= release_again_ms_) {
            release_again_ms_ = 0;
            Send(hp::Ended(taken_->id, taken_->died, 0, taken_->by_press, taken_->life_back));
        }
        if (release_sent_ && now - release_at_ms_ > hp::kReleaseWaitMs) {  // no answer: given up
            release_sent_ = false;
            taken_.reset();
        }
        if (go_ && asked_) {  // "possessed": hide it, then the form
            go_ = false;
            taken_ = std::move(asked_);
            asked_.reset();
            taken_->since_ms = now;
            state_ = State::hiding;
            Say("take " + taken_->name + " at " + At(taken_->form_at) + ": hidden, the Villain form asked");
            return Verb2(taken_->bsa, hv::kHiddenBrainVerb, main);
        }
        go_ = false;
        if (CoopHvSideGame::MySide() != proto::HvSide::villain || release_sent_ || !link || now < quiet_until_ms_ ||
            CoopEnemyFormsGame::OurFormStarted()) {
            touch_.Reset();
            return std::nullopt;
        }
        if (asked_ && now - asked_->since_ms > kAskWaitMs) asked_.reset();
        if (asked_) return std::nullopt;
        // fix-hv-kinds-0143 (design-hv-villain-world-0143 V3): only a kind the server takes (proto::kHvKinds) is asked;
        // a touched live enemy that is not one says so in our chat (hp::UntakeableNote: once per actor per 5 s), as the
        // server's refusal would (PossessReason::kind), instead of nothing.
        const auto kind_of = [](const Seen& e) -> const ef::Kind* {
            for (const ef::Kind& k : ef::kKinds) {
                if (k.enemy == e.name) return &k;
            }
            return nullptr;
        };
        const auto touched = [&](const Seen& e) {
            const ef::Kind* kind = proto::hv_kind(e.name) ? kind_of(e) : nullptr;
            return kind != nullptr && e.id && e.life > 0 && hv::Touching(*link, e.at, kind->camera_radius_m);
        };
        risen_.Step(enemies, touched);  // (one we raised is not taken as it rises, but once the spirit was off it)
        for (const Seen& e : enemies) {
            if (e.life <= 0 || proto::hv_kind(e.name)) continue;
            const ef::Kind* kind = kind_of(e);
            if (hv::Touching(*link, e.at, kind ? kind->camera_radius_m : hp::kUntakeableReachM) &&
                untakeable_.Due(e.actor, now)) {
                Say("touched " + e.name + " at " + At(e.at) + ": not a kind a Villain takes (" +
                    (kind ? "a forms kind left out" : "no forms row") + "), not asked");
                Chat(hp::RefusedLine(e.name, proto::PossessReason::kind, 0));
            }
        }
        // (fix-pr-433-on-top: another touched enemy goes before the one a form just gave back, hv::PickTouched)
        bool spared_touched = false;
        const Seen* touching = hv::PickTouched(
            enemies, touch_.Spared(),
            [&](const Seen& e) { return !risen_.Holds(e.actor) && touched(e); },
            [](const Seen& e) { return e.actor; }, &spared_touched);
        const auto fired = touch_.Step(touching ? std::optional<std::uint64_t>(touching->actor) : std::nullopt, now,
                                       spared_touched);
        if (!fired) {
            return std::nullopt;
        }
        Taken t;
        t.id = *touching->id;
        t.actor = touching->actor;
        t.name = touching->name;
        t.form_at = touching->at;
        t.life = touching->life;
        t.since_ms = now;
        std::uint64_t table = 0;
        if (!guest.Read(t.actor + kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + kComponentBsa, &t.bsa, sizeof t.bsa) || t.bsa == 0 ||
            !guest.Read(t.bsa + kBsaBrainVerb, &t.old_verb, sizeof t.old_verb) ||
            !bn::addr::BrainVerbSettable(t.old_verb)) {  // rca-brain-root-null-c9a58-0144: Resume puts it back
            quiet_until_ms_ = now + kAfterMs;
            return std::nullopt;
        }
        Send(hp::Ask(t.id, t.name, t.form_at, t.life));
        Say("ask " + t.name + " at " + At(t.form_at));
        asked_ = std::move(t);  // (the answer comes through OnState; no other touch meanwhile)
        return std::nullopt;
    }

    std::optional<CoopPuppet::Call> Verb2(std::uint64_t bsa, std::int32_t verb, std::uint64_t main) {
        CoopPuppet::Call c;
        c.function = main + bn::addr::kSetBrainVerb;
        c.x[0] = bsa;
        c.x[1] = static_cast<std::uint32_t>(verb);
        c.x[2] = 1;
        c.x[3] = 0;
        return c;
    }

    std::optional<CoopPuppet::Call> Place(CoopPuppet::Guest& guest, std::uint64_t actor,
                                          const std::array<float, 3>& from, const std::array<float, 3>& to,
                                          std::uint64_t main) {
        const auto plan = fc::SnapNow(from, std::nullopt, to, std::nullopt);
        const fc::WriteFn write = [&guest](std::uint64_t at, const void* data, std::size_t size) {
            return guest.Write(at, data, size);
        };
        if (!plan || !fc::WriteSnap(write, actor, *plan, to, std::nullopt)) return std::nullopt;
        CoopPuppet::Call c;
        c.function = main + CoopPuppet::addr::kSetMatrix;
        c.x[0] = actor;
        c.x[1] = 0;
        return c;
    }

    std::optional<CoopPuppet::Call> Possessing(CoopPuppet::Guest& guest, const std::vector<Seen>& enemies,
                                               const std::optional<std::array<float, 3>>& link, std::uint64_t now,
                                               std::uint64_t main) {
        Taken& t = *taken_;
        const bool started = CoopEnemyFormsGame::OurFormStarted();
        if (started) t.form_seen = true;
        t.form_at = hp::FormPlace(t.form_at, link, t.form_seen);
        // fix-hv-kinds-0143 L1 (design-hv-villain-world-0143 V3, settles V5): the form held where the stick asks it on
        // (stairs, a ledge), with the way asked, the way made and the slope under it. Log only.
        if (started && CoopEnemyFormsGame::OurFormOn()) {
            if (const auto h = form_held_.Step(now, t.form_at, CoopEnemyFormsGame::OurFormAsk())) {
                const auto ask = CoopEnemyFormsGame::OurFormAsk();
                const auto slope = CoopEnemyFormsGame::OurFormSlope();
                char sl[24] = "n/a";
                if (slope) std::snprintf(sl, sizeof sl, "%.2f", static_cast<double>(*slope));
                char b[200];
                std::snprintf(b, sizeof b, "hv form: held at %s %llu ms: asks (%.2f %.2f), made %.2f m, slope %s (%s)",
                              At(t.form_at).c_str(), static_cast<unsigned long long>(h->ms),
                              static_cast<double>(ask ? (*ask)[0] : 0.0f), static_cast<double>(ask ? (*ask)[1] : 0.0f),
                              static_cast<double>(h->made_m), sl, t.name.c_str());
                Say(b);
            }
        } else {
            form_held_.Reset();
        }
        if (started && CoopEnemyFormsGame::OurFormDied() && !t.died) {
            t.died = true;
            Say("form died: " + t.name + " is killed where the form stood");
        }
        if (!CoopFairy::ActorPresent(guest, t.actor)) {
            Say(t.name + " is gone (unloaded or deleted): the possession ends");
            carried_.Reset();  // (its bodies went with it)
            CoopEnemyFormsGame::EndForm();
            Finish(now);
            return std::nullopt;
        }
        std::optional<Seen> seen;
        for (const Seen& e : enemies) {
            if (e.actor == t.actor) seen = e;
        }
        // fix-form-floor (hp::CarriedBodies): while the form is on, the enemy carried inside it touches neither the
        // form nor our hidden Link; at the end its masks go back (the frame before the put-back).
        if (started || carried_.Kept() || carried_.BackPending()) {
            if (auto c = Layers(guest, t.actor, started, main)) {
                return c;
            }
        }
        // (held above the form, out of its attacks' reach: hv::HeldPlace)
        if (started && seen && hv::NeedsCarry(seen->at, hv::HeldPlace(t.form_at))) {
            if (auto c = Place(guest, t.actor, seen->at, hv::HeldPlace(t.form_at), main)) {
                state_ = State::carrying;
                return c;
            }
        }
        if (!t.form_seen && now - t.since_ms > kFormWaitMs) {
            Say("the Villain form did not start in 5 s: " + t.name + " is put back");
            CoopEnemyFormsGame::EndForm();  // (its start ask taken back: no late form after the put-back)
        } else if (started || !t.form_seen) {
            return std::nullopt;
        } else {
            t.by_press = !t.died && CoopEnemyFormsGame::LastLeave() == ef::Leave::button;
        }
        if (seen) {
            if (auto c = Place(guest, t.actor, seen->at, t.form_at, main)) {
                state_ = State::placing;
                return c;
            }
        }
        return Resume(guest, main);
    }

    // The enemy's entity layer calls this frame (hp::CarriedBodies), chained through Answer (State::layering).
    std::optional<CoopPuppet::Call> Layers(CoopPuppet::Guest& guest, std::uint64_t actor, bool carried,
                                           std::uint64_t main) {
        const bool resumed = carried_.BackPending();
        std::size_t entities = 0;
        bool controller = false;
        const auto bodies = CoopFormAnchor::Anchor::BodiesWithControllerOf(guest, actor, &entities, &controller);
        if (carried && !diag_said_) {  // (once a possession: what was read, even when nothing is to be turned off)
            diag_said_ = true;
            std::string masks;
            for (const auto& b : bodies) {
                char buf[40];
                std::snprintf(buf, sizeof buf, " %llx%s", static_cast<unsigned long long>(b.mask),
                              b.settled ? "" : "(pending)");
                masks += buf;
            }
            Say("the carried enemy's bodies read: " + std::to_string(entities) + " entity, controller " +
                (controller ? "yes" : "no or listed") + ", masks" + (masks.empty() ? " none" : masks));
        }
        const std::size_t n = carried_.Begin(carried, bodies);
        if (n == 0) return std::nullopt;
        if (!resumed && layers_said_ != carried) {  // (once each way a possession)
            layers_said_ = carried;
            Say(std::string(carried ? "the carried enemy's bodies off the form's layers (" : "its layers back (") +
                std::to_string(n) + " bodies)");
        }
        state_ = State::layering;
        return NextLayer(main);
    }

    // The next call of the chain; it is popped in Answer, once made (a call the cap cut off is still there).
    std::optional<CoopPuppet::Call> NextLayer(std::uint64_t main) {
        const auto set = carried_.Next();
        if (!set) {
            state_ = State::possessing;
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main + CoopFormAnchor::addr::kLayerMaskSetter;
        c.x[0] = set->first;
        c.x[1] = set->second;
        return c;
    }

    // The enemy's Life component's value and max words (0: not read).
    struct LifeAt {
        std::uint64_t component = 0, value = 0, max = 0;
        CoopHvLife::Pair now;
    };
    static std::optional<LifeAt> ReadLife(CoopPuppet::Guest& guest, std::uint64_t actor) {
        LifeAt l;
        std::uint64_t table = 0;
        if (!guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + kComponentLife, &l.component, sizeof l.component) || l.component == 0 ||
            !guest.Read(l.component + kLifeValue, &l.value, sizeof l.value) || l.value == 0 ||
            !guest.Read(l.component + kLifeMax, &l.max, sizeof l.max) || l.max == 0 ||
            !guest.Read(l.value + 8, &l.now.life, sizeof l.now.life) ||
            !guest.Read(l.max + 8, &l.now.max, sizeof l.now.max)) {
            return std::nullopt;
        }
        return l;
    }

    // Bonus life L1 (design-hv-open-options-0152): the hidden enemy's life in force plus the host's bonus, for the form.
    void TakeLife(CoopPuppet::Guest& guest, Taken& t) {
        const auto l = ReadLife(guest, t.actor);
        if (l) {
            t.over = CoopHvLife::HandOver::Of(
                l->now, CoopHvMode::InForce().bonus_pct,
                CoopDifficulty::TheKinds().PctFor(l->component, CoopDifficulty::Now()));
        }
        if (!t.over) {
            Say("hv life: " + t.name + "'s life not read: the form keeps its actor's own");
            return;
        }
        t.life = t.over->enemy.life;
        const CoopHvLife::Pair form = t.over->Form();
        Say("hv life: form takes " + std::to_string(form.life) + " of " + std::to_string(form.max) + " (enemy " +
            std::to_string(t.over->enemy.life) + " of " + std::to_string(t.over->enemy.max) + ", bonus " +
            std::to_string(t.over->bonus_pct) + " %, difficulty " + std::to_string(t.over->pct) + " %)");
    }

    // The enemy let go alive: what the form has left, the bonus spent first, into its Life before its brain verb.
    void GiveLifeBack(CoopPuppet::Guest& guest, Taken& t) {
        if (t.died || !t.form_seen || !t.over) return;
        const auto left = CoopEnemyFormsGame::PossessedLife();
        const auto l = ReadLife(guest, t.actor);
        if (!left || !l) {
            Say(std::string("hv life: no hand-back (") + (left ? "the enemy's life not read" : "the form never held it") +
                ")");
            return;
        }
        const auto back = t.over->Back(left, l->now.life);
        std::int32_t held = l->now.life;
        if (back && (!guest.Write(l->value + 8, &*back, sizeof *back) ||
                     !guest.Read(l->value + 8, &held, sizeof held) || held != *back)) {
            Say("hv life: the enemy's Life did not take " + std::to_string(*back) + " (read back " +
                std::to_string(held) + ")");
            return;
        }
        t.life_back = back.has_value();
        Say("hv life: handed back " + std::to_string(held) + " of " + std::to_string(l->now.max) + " (the form had " +
            std::to_string(*left) + " left)");
    }

    std::optional<CoopPuppet::Call> Resume(CoopPuppet::Guest& guest, std::uint64_t main) {
        GiveLifeBack(guest, *taken_);
        state_ = State::resuming;
        return Verb2(taken_->bsa, taken_->old_verb, main);
    }

    std::optional<CoopPuppet::Call> Answer(CoopPuppet::Guest& guest, std::uint64_t /*result*/,
                                           std::uint64_t main) {
        const std::uint64_t now = NowMs();
        switch (state_) {
        case State::copy:
            state_ = copy_return_;
            return std::nullopt;
        case State::hiding: {
            if (taken_->server_ended) {  // ended while it was being hidden: no form, the enemy back
                Say("the possession ended before the form: " + taken_->name + " is put back");
                return Resume(guest, main);
            }
            const std::array<float, 3> at = taken_->form_at;
            TakeLife(guest, *taken_);
            if (!CoopEnemyFormsGame::StartFor(taken_->name, true, &at,
                                              taken_->over ? std::optional(taken_->over->Form()) : std::nullopt)) {
                Say("the Villain form was refused at once: " + taken_->name + " is put back");
            }
            taken_->since_ms = now;
            state_ = State::possessing;
            return std::nullopt;
        }
        case State::carrying:
            state_ = State::possessing;
            return std::nullopt;
        case State::layering:
            carried_.Done();
            return NextLayer(main);
        case State::placing:
            return Resume(guest, main);
        case State::resuming: {
            Taken& t = *taken_;
            if (t.died) {
                std::array<std::uint32_t, CoopObjects::kPvpKindWords> kind{};
                std::array<float, 3> from = t.form_at;
                from[2] += 1.0f;
                CoopObjects::HurtOurForm(t.actor, t.life > 0 ? t.life : 1, t.form_at, from, kind);
            }
            Finish(now);
            return std::nullopt;
        }
        default:
            return std::nullopt;
        }
    }

    void Finish(std::uint64_t now) {
        Taken& t = *taken_;
        const std::uint64_t given_back = t.actor;  // (t goes with taken_ below)
        if (!t.server_ended) {
            std::uint8_t killer = 0;
            {
                Shared& s = TheShared();
                std::lock_guard lock(s.mutex);
                killer = s.last_hit.Killer(now);
                s.last_hit.Reset();
            }
            Send(hp::Ended(t.id, t.died, killer, t.by_press, t.life_back));
            Say(std::string(t.died ? "died" : "released") + ": " + t.name + " at " + At(t.form_at) +
                (t.died ? ", killer P" + std::to_string(killer) : std::string()));
            release_sent_ = true;
            release_at_ms_ = now;
            release_again_ms_ = 0;
        } else {
            taken_.reset();
        }
        state_ = State::idle;
        carried_.Reset();
        layers_said_.reset();
        diag_said_ = false;
        quiet_until_ms_ = now + kAfterMs;
        touch_.Spare(given_back);  // (fix-spirit-flight: not taken again until the spirit has left it once)
    }

    State state_ = State::idle;
    hp::CarriedBodies carried_;  // fix-form-floor: the possessed enemy's entity layers while carried in the form
    std::optional<bool> layers_said_;
    bool diag_said_ = false;
    State copy_return_ = State::idle;
    std::optional<Taken> asked_;
    std::optional<Taken> taken_;
    bool go_ = false;
    bool release_sent_ = false;
    std::uint64_t release_again_ms_ = 0;
    std::uint64_t release_at_ms_ = 0;
    std::map<proto::ObjectId, Copy> copies_;
    hv::TouchHold touch_;
    CoopHvRaise::Risen risen_;
    hp::UntakeableNote untakeable_;  // fix-hv-kinds-0143: the "not a kind a Villain takes" chat line's rate
    hp::FormHeld form_held_;         // fix-hv-kinds-0143 L1: "hv form: held at"
    std::uint64_t quiet_until_ms_ = 0;
};

Possession& ThePossession() {
    static Possession p;
    return p;
}

}  // namespace

bool On() noexcept {
    return CoopHvMode::InForce().on;
}

void NoteEnemies(std::uint64_t main, std::vector<Seen> enemies, const std::array<float, 3>* link) {
    static const bool registered = [] {
        CoopSvc::AddCaller(CoopCallerOrders::kHvGame, [](CoopPuppet::Guest& guest, bool after_call,
                                                         std::uint64_t result, std::uint64_t /*now_ms*/) {
            std::uint64_t main = 0;
            {
                Shared& s = TheShared();
                std::lock_guard lock(s.mutex);
                main = s.main;
            }
            if (main == 0) return std::optional<CoopPuppet::Call>{};
            auto call = ThePossession().Next(guest, after_call, result, main);
            HeldStore().store(ThePossession().HeldActor(), std::memory_order_relaxed);
            return call;
        });
        return true;
    }();
    (void)registered;
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.main = main;
    s.enemies = std::move(enemies);
    if (link) {
        s.link = *link;
    } else {
        s.link.reset();
    }
}

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.self = event.kind == coop::net::EventKind::disconnected ? 0 : client.player_number();
    if (const auto* m = std::get_if<proto::PossessState>(&event.message)) {
        s.in.push_back(*m);
        if (m->status == proto::PossessStatus::possessed && m->player_number != s.self) {
            s.possessed.insert(m->id);
        } else if (m->status == proto::PossessStatus::released || m->status == proto::PossessStatus::died) {
            s.possessed.erase(m->id);
        }
    } else if (const auto* ms = std::get_if<proto::MaliceState>(&event.message)) {
        if (auto line = s.malice.On(*ms, s.self)) {
            Say("malice: " + std::to_string(ms->points) + " points, ask " + std::to_string(ms->ask) + ", reason " +
                std::to_string(static_cast<int>(ms->reason)));
            if (s.lines.size() < 8) s.lines.push_back(std::move(*line));
        }
        if (s.self != 0 && ms->player_number == s.self) {
            using A = CoopHvRaise::List::Answered;
            const A a = s.raise.Answer(ms->ask, ms->reason == proto::PossessReason::none, NowMs());
            if (a == A::allowed) {
                const CoopHvRaise::Made& m = s.raise.All().back();
                Say("hv raise: allowed, " + m.name + " to rise at " + At(m.at));
            } else if (a == A::late) {
                Say("hv raise: answer late, nothing made (the Malice is spent)");
            }
        }
    }
    using coop::net::EventKind;
    if (event.kind == EventKind::welcomed || event.kind == EventKind::reconnected ||
        event.kind == EventKind::disconnected) {
        s.malice.Reset();  // (a new connection has a new meter)
        s.raise.DropAsk();
        s.possessed.clear();
    }
}

void AskRaise(bool said) {
    const proto::HvSettings hv = CoopHvMode::InForce();
    if (!said && (!hv.on || !hv.malice)) return;  // (Y with the option off: nothing, as before it)
    const auto refuse = [](proto::PossessReason why) { Chat(CoopHvMalice::RefusedLine(why)); };
    if (!hv.on) {
        Chat("No raise: Heroes vs Villains is off");
        return;
    }
    if (!hv.malice) return refuse(proto::PossessReason::mode_off);
    if (CoopHvSideGame::MySide() != proto::HvSide::villain) return refuse(proto::PossessReason::not_villain);
    if (CoopEnemyFormsGame::OurFormStarted() || HeldActor() != 0) return refuse(proto::PossessReason::taken);
    const std::uint64_t now = NowMs();
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    const Seen* model = s.link ? CoopHvRaise::PickModel(s.enemies, *s.link,
                                                        [&s](const Seen& e) { return s.possessed.contains(*e.id); })
                               : nullptr;
    if (model == nullptr) {
        if (s.lines.size() < 8) s.lines.emplace_back("No raise: no enemy near enough to raise another of");
        return;
    }
    const CoopHvRaise::Point at = CoopHvRaise::SpotBeside(model->at, *s.link);
    const auto number = s.raise.Ask(model->name, at, now);
    if (!number) return;  // (one is open, or just was)
    proto::RaiseAsk ask;
    ask.ask = *number;
    ask.kind = model->name;
    ask.at = {at[0], at[1], at[2]};
    s.out.push_back(std::move(ask));
    Say("hv raise: ask " + std::to_string(*number) + ", " + model->name + " at " + At(at) + " beside the one at " +
        At(model->at));
}

void RaiseScene(std::string_view scene) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.raise.Scene(scene);
}

RaiseWalk OnRaiseWalk(const std::vector<std::uint64_t>& actors, const std::map<std::uint64_t, std::uint64_t>& live) {
    RaiseWalk out;
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    if (s.raise.All().empty()) return out;
    out.bound = s.raise.Bind(live);
    for (const CoopHvRaise::Made& m : out.bound) {
        s.risen.push_back(m.address);
        Say("hv raise: " + m.name + " made at " + At(m.at));
    }
    for (const CoopHvRaise::Made& m : s.raise.Keep(actors, NowMs())) {
        Say("hv raise: " + m.name + " not made (the Malice is spent)");
        if (s.lines.size() < 8) s.lines.emplace_back("No raise: the game did not make the enemy");
    }
    for (const CoopHvRaise::Made& m : s.raise.All()) {
        if (m.address == 0) out.waiting.push_back(m.name);
    }
    return out;
}

std::vector<CoopHvRaise::Made> Raised() {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    return s.raise.All();
}

void ForgetRaised() {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.raise.Forget();
    s.risen.clear();
}

bool OnChat(std::string_view text) {
    if (CoopHvMalice::IsCommand(text, CoopHvMalice::kRaiseWord)) {
        AskRaise(true);
        return true;
    }
    if (!CoopHvMalice::IsCommand(text)) return false;
    const proto::HvSettings hv = CoopHvMode::InForce();
    const bool villain = CoopHvSideGame::MySide() == proto::HvSide::villain;
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    if (s.lines.size() < 8) s.lines.push_back(s.malice.Line(hv, villain));
    return true;
}

void Frame(coop::host::Session* session) {
    std::deque<std::variant<proto::PossessAsk, proto::PossessState, proto::RaiseAsk>> out;
    {
        Shared& s = TheShared();
        std::lock_guard lock(s.mutex);
        out.swap(s.out);
    }
    if (session == nullptr) return;
    for (const auto& m : out) {
        session->with_client([&m](coop::net::Client& client) {
            return std::visit([&client](const auto& v) { return client.send(v); }, m);
        });
    }
}

std::vector<std::string> TakeLines() {
    std::vector<std::string> out;
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    out.swap(s.lines);
    return out;
}

std::uint64_t HeldActor() noexcept {
    return HeldStore().load(std::memory_order_relaxed);
}

void NoteFormHit(std::uint8_t player) noexcept {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.last_hit.Note(player, NowMs());
    CoopEnemyFormsGame::HoldPress();  // (held only while a possession's form is on)
}

}  // namespace CoopHvGame
