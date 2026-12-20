// SPDX-License-Identifier: GPL-3.0-or-later
//
// PvP: a Deku Nut's stun of our Link, the game side (coop_pvp_stun_game.h; the rules: coop_pvp_stun.h).
#include "coop_pvp_stun_game.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <tuple>
#include <utility>

#include "common/logging.h"
#include "coop/protocol/messages/objects.hpp"
#include "coop_colors.h"
#include "coop_dbno_body.h"
#include "coop_objects.h"
#include "coop_pvp_stun.h"

namespace CoopPvpStunGame {
namespace {

namespace bn = CoopBossNative;

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

const char* Name(std::int32_t v) {
    switch (v) {
    case CoopPvpStun::kParalyze: return "Paralyze";
    case CoopPvpStun::kWait: return "Wait";
    case CoopPvpStun::kGuard: return "Guard";
    case 134: return "SmallHit";
    case 135: return "MediumHit";
    case 136: return "HugeHit";
    case 141: return "PreDie";
    case 144: return "GuardBreak";
    case CoopPvpStun::kCombust: return "Combust";
    case CoopPvpStun::kFrozen: return "Frozen";
    case CoopPvpStun::kSleepParalysis: return "SleepParalysis";
    case CoopPvpStun::kBreakFrozen: return "BreakFrozen";
    case 155: return "FallDamage";
    case 156: return "PreAbyss";
    case 159: return "PreEvent";
    case 165: return "Down";
    case 224: return "DownDamage";
    default: return "an Interrupt verb";
    }
}

enum class Pending : std::uint8_t { none, malloc, ask };

struct State {
    std::mutex mutex;
    CoopPvpStun::Round round;
    std::atomic<bool> on{false};          // round.On(), for the wrap's lock-free first check
    std::atomic<bool> form_held{false};   // round.FormHeld(), for the pad hook (phase 2)
    std::atomic<bool> looks_any{false};   // stuns.Any(): a stun look is on (or its 0 is due), phase 3
    CoopColors::PlayerStuns stuns;        // phase 3: whose body gets the stun look
    CoopColors::StunLooks looks;          // ... written (the calc thread, Next)
    std::atomic<std::uint64_t> bsa{0};    // our Link's BSA (learnt at the wrap)
    // Our Link's own asking node, slot and flags (the scheduler's Walk / Wait on its main slot), as the crawl learns
    // them (coop_dbno_body.cpp Crawl::Skip).
    std::uint64_t node = 0;
    std::int32_t slot = 0;
    std::uint32_t flags = 0;
    bool learnt = false;
    std::uint64_t block = 0;  // our request's guest memory (one malloc)
    Pending pending = Pending::none;
    std::int32_t want = 0;     // the verb this frame's ask is for
    std::int32_t asked = 0;    // the verb of the ask in flight
    int answer_lines = 0;      // "Paralyze asked -> <answer>" lines this round
    bool anim_noted = false;   // the "0.5 s in" line of this round
    bool unlearnt_noted = false;
    std::optional<std::string> scene;  // at the round's start
};

State& S() {
    static State s;
    return s;
}

// (the lock is held) The lock-free copies of the round's state.
void Sync(State& s) {
    s.on.store(s.round.On(), std::memory_order_release);
    s.form_held.store(s.round.FormHeld(), std::memory_order_release);
}

// (the lock is held)
void LogEnded(State& s) {
    Sync(s);
    if (const auto e = s.round.TakeEnded()) {
        const auto& c = s.round.counts();
        if (e->why == CoopPvpStun::End::verb) {
            LOG_INFO(Core, "coop: pvp stun: ended after {} ms ({} {} passed; P{}'s strike {}; asked {}, taken {}, busy "
                           "{}, refused {}, again {}, skipped {}, passed {})",
                     e->after_ms, Name(e->verb), e->verb, e->attacker, e->seq, c.asked, c.taken, c.busy, c.refused,
                     c.reasks, c.skipped, c.passed);
        } else {
            LOG_INFO(Core, "coop: pvp stun: ended after {} ms ({}; {} {} round; P{}'s strike {}; asked {}, taken {}, "
                           "busy {}, refused {}, again {}, skipped {}, passed {}, form gone {}, free flinch {})",
                     e->after_ms, CoopPvpStun::EndName(e->why), s.round.rule().name,
                     e->mode == CoopPvpStun::Mode::form ? "form" : "Link", e->attacker, e->seq, c.asked, c.taken,
                     c.busy, c.refused, c.reasks, c.skipped, c.passed, c.form_gone, c.free_reactions);
        }
    }
}

// (the lock is held; the calc thread) Phase 3: the stun look on our Link while our Link round is on and on our
// copies of stunned players, the 0 where it ends. A body is written only while it is our Link or one of the players'
// live _Pvp bodies (shown or parked): a deleted copy's memory is never written.
void ShowLooks(State& s, CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    // (fix-owner8-form-attacks: the blue stun look is the nut's Paralyze only; a scream, the ice and the fire are the
    // game's own reaction poses, no look of ours on them)
    if (CoopPvpStun::LinkStunLook(s.round)) {
        s.stuns.Keep(0);
    } else {
        s.stuns.End(0);
    }
    if (!s.stuns.Any()) {
        s.looks_any.store(false, std::memory_order_release);
        return;
    }
    const auto link = CoopObjects::OurLinkActor();
    const auto& director = CoopPuppet::TheDirector();
    const auto body_of = [&](std::uint8_t key) -> std::uint64_t {
        return key == 0 ? link.value_or(0) : director.LivePvpActor(key);
    };
    const auto alive = [&](std::uint64_t actor) {
        if (actor == 0) {
            return false;
        }
        if (link && *link == actor) {
            return true;
        }
        for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
            if (director.LivePvpActor(p) == actor) {
                return true;
            }
            for (const std::uint64_t parked : director.LivePvpParkedActors(p)) {
                if (parked == actor) {
                    return true;
                }
            }
        }
        return false;
    };
    // F1: a boomerang's look only while the player's SHOWN body (body_of: their own puppet, or their _Pvp donor while
    // their real Player is parked) plays the paralysis pose (the director's slots: this is the calc thread, where
    // Slots() is read).
    std::optional<std::vector<CoopPuppet::Director::SlotView>> slots;
    const auto shown_anim = [&](std::uint8_t key) -> const std::string* {
        if (!slots) {
            slots = director.Slots();
        }
        return CoopColors::ShownAnim(*slots, body_of(key));
    };
    const auto pose_ok = [&](std::uint8_t key) {
        const std::string* anim = shown_anim(key);
        return anim != nullptr && CoopColors::IsParalysisPose(*anim);
    };
    s.looks.Show(guest, s.stuns.Wants(now_ms, body_of, pose_ok), alive);
    for (const auto& note : s.stuns.TakePoseNotes()) {
        // F1: once per boomerang look, the pose the copy showed (owner5c symptom 5: the look waited for a pose
        // the copy never played)
        const std::string* shown = shown_anim(note.key);
        const std::string anim = shown != nullptr ? "'" + *shown + "'" : std::string("no shown body");
        if (note.seen) {
            LOG_INFO(Core, "coop: pvp stun: P{}'s copy shows the stun pose {}: boomerang stun look on", note.key, anim);
        } else {
            LOG_INFO(Core, "coop: pvp stun: P{}'s copy never showed the stun pose in {} ms (last {}): no boomerang "
                           "stun look (refused, or the shown body never played it)", note.key, CoopPvpStun::kStunMs, anim);
        }
    }
    if (const auto line = s.looks.Say(now_ms * 1000)) {
        LOG_INFO(Core, "coop: pvp stun: {}", *line);
    }
    s.looks_any.store(s.stuns.Any(), std::memory_order_release);
}

std::optional<CoopPuppet::Call> Ask(State& s, CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists) As Crawl::Ask: the scheduler's own node, slot and flags.
    coop::protocol::BossAction action;
    action.slot = s.slot;
    action.verb = s.want;
    action.flags = s.flags;
    action.changed = true;
    const bn::Request r = bn::RequestFromAction(action, s.node);
    if (!guest.Write(s.block, r.data(), r.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + bn::addr::kRequestActionVerb;
    c.x[0] = s.bsa.load(std::memory_order_acquire);
    c.x[1] = s.block;
    c.x[2] = 1;
    s.pending = Pending::ask;
    s.asked = s.want;
    return c;
}

}  // namespace

bool Start(std::uint8_t attacker, std::uint32_t seq, bool form, bool after_hit, CoopPvpStun::Reaction reaction) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    const std::uint64_t now = SteadyMs();
    if (!s.round.Start(now, attacker, seq, form ? CoopPvpStun::Mode::form : CoopPvpStun::Mode::link, after_hit,
                       reaction)) {
        return false;
    }
    Sync(s);
    s.answer_lines = 0;
    s.anim_noted = false;
    s.scene.reset();
    return true;
}

void CopyLook(std::uint8_t player, bool on, bool on_pose) {
    if (player == 0) {
        return;
    }
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (on) {
        s.stuns.Start(player, SteadyMs(), CoopPvpStun::kStunMs, on_pose);
    } else {
        s.stuns.End(player);
    }
    s.looks_any.store(s.stuns.Any(), std::memory_order_release);
}

bool Refuses() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return s.round.Refuses(SteadyMs());
}

bool On() {
    return S().on.load(std::memory_order_acquire);
}

bool FormHeld() {
    return S().form_held.load(std::memory_order_acquire);
}

bool Struck() {
    State& s = S();
    if (!s.form_held.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard lock(s.mutex);
    const bool ended = s.round.Struck(SteadyMs());
    LogEnded(s);
    return ended;
}

void Frame(bool pvp_on, const std::optional<std::string>& scene, bool downed, bool form_on, bool carried,
           std::optional<std::string_view> anim) {
    State& s = S();
    if (!s.on.load(std::memory_order_acquire) && !s.looks_any.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard lock(s.mutex);
    const std::uint64_t now = SteadyMs();
    if (!pvp_on) {
        s.stuns.EndAll();  // phase 3: no stun look on anyone's copy with PvP off (each gets its 0 at the next Next)
    }
    if (s.round.On()) {
        if (!s.scene) {
            s.scene = scene;  // the round's scene: the first frame after its start
        }
        if (!pvp_on) {
            s.round.Stop(CoopPvpStun::End::pvp_off, now);
        } else if (downed) {
            s.round.Stop(CoopPvpStun::End::down, now);
        } else if (carried) {
            s.round.Stop(CoopPvpStun::End::lifted, now);  // gate S1: the carry holds him (its own pose and input off)
        } else if (s.round.mode() == CoopPvpStun::Mode::form && !form_on) {
            // phase 2: the form went off (a swap back to Link) while time is left: our Link is held for the rest
            s.round.FormGone();
            LOG_INFO(Core, "coop: pvp stun: our form went off {} ms in: our Link is held for the time left",
                     now - s.round.StartMs());
            Sync(s);
        } else if (s.round.mode() == CoopPvpStun::Mode::link && form_on) {
            // (a Link round: a form cannot start while stunned (S2: the left-stick hold is refused, NoStart::stunned);
            // this stays as a guard)
            s.round.Stop(CoopPvpStun::End::form, now);
        } else if (scene != s.scene) {
            s.round.Stop(CoopPvpStun::End::scene, now);
        }
    }
    if (s.round.On() && s.round.mode() == CoopPvpStun::Mode::link && !s.anim_noted &&
        now >= s.round.StartMs() + 500) {
        s.anim_noted = true;
        LOG_INFO(Core, "coop: pvp stun: our Link plays '{}' 0.5 s in ({} {})",
                 anim ? std::string(*anim) : std::string("not read"), s.round.rule().name,
                 s.round.Held() ? "held" : "not taken yet");
    }
    if (s.round.TakeInputNote()) {
        LOG_INFO(Core, "coop: pvp stun: our Link's button verb {} (Guard) skipped, not passed: the stun goes on",
                 CoopPvpStun::kGuard);
    }
    LogEnded(s);
}

bool Skip(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, bool our_link) {
    if (bsa == 0 || own || !our_link) {
        return false;
    }
    State& s = S();
    s.bsa.store(bsa, std::memory_order_release);
    const auto a = bn::ActionFromRequest(request);
    if (!a) {
        return false;
    }
    const bool ground = a->verb == CoopDbno::Body::verb::kWalk || a->verb == CoopDbno::Body::verb::kWait;
    std::uint64_t node = 0;
    std::memcpy(&node, request.data() + bn::addr::kReqNode, sizeof node);
    if (!ground && !s.on.load(std::memory_order_acquire)) {
        return false;  // (no round: only the ground asks are read, to learn the node)
    }
    std::lock_guard lock(s.mutex);
    if (ground && node != 0) {
        s.node = node;  // the scheduler's own node, on its main slot
        s.slot = a->slot;
        s.flags = a->flags;
        s.learnt = true;
    }
    const bool our_slot = s.learnt && a->slot == s.slot;
    const auto gate = s.round.OnGame(a->verb, our_slot, ground, SteadyMs());
    return gate == CoopPvpStun::Gate::skip;
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                     std::uint64_t /*now_ms*/, std::uint64_t main_base) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    const std::uint64_t now = SteadyMs();
    if (!after_call) {
        s.pending = Pending::none;
        const auto want = s.round.Frame(now);
        LogEnded(s);  // (time)
        if (s.looks_any.load(std::memory_order_acquire) || s.round.On() || s.stuns.Any()) {
            ShowLooks(s, guest, now);  // phase 3 (plain stores, as the row 344 copies' looks)
        }
        if (!want || main_base == 0) {
            return std::nullopt;
        }
        if (!s.learnt || s.bsa.load(std::memory_order_acquire) == 0) {
            if (!std::exchange(s.unlearnt_noted, true)) {
                LOG_INFO(Core, "coop: pvp stun: {} not asked: our Link's own asking node is not known yet", Name(*want));
            }
            return std::nullopt;
        }
        s.want = *want;
        if (s.block == 0) {
            CoopPuppet::Call c;
            c.function = main_base + bn::addr::kMalloc;
            c.x[0] = std::tuple_size_v<bn::Request>;
            s.pending = Pending::malloc;
            return c;
        }
        return Ask(s, guest, main_base);
    }
    const Pending was = std::exchange(s.pending, Pending::none);
    if (was == Pending::malloc) {
        s.block = result;
        return s.block != 0 ? Ask(s, guest, main_base) : std::nullopt;
    }
    if (was == Pending::ask) {
        s.round.Answer(s.asked, result, now);
        if (s.answer_lines < 4 || s.asked == CoopPvpStun::kWait || s.asked == CoopPvpStun::kBreakFrozen) {
            ++s.answer_lines;
            LOG_INFO(Core, "coop: pvp stun: {} asked -> {} ({})", Name(s.asked), result,
                     result == CoopPvpStun::kAnswerTaken  ? "taken"
                     : result == CoopPvpStun::kAnswerBusy ? "slot busy: again next frame"
                                                          : "refused");
        }
        LogEnded(s);  // (refused)
    }
    return std::nullopt;
}

}  // namespace CoopPvpStunGame
