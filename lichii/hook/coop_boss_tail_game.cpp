// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_tail_game.h"

#include <utility>
#include <vector>

#include "common/logging.h"

#include "coop_actor_live.h"
#include "coop_boss_native.h"
#include "coop_boss_tail.h"
#include "coop_every.h"
#include "coop_ganon_final.h"
#include "coop_lift_player.h"
#include "coop_pvp_native.h"

namespace CoopBossTail {
namespace {

namespace bn = CoopBossNative;

enum class Pending : std::uint8_t { none, malloc, aim, attack };

struct Side {
    Pending pending = Pending::none;
    std::uint64_t block = 0;  // one request of the game's (kept: the slot may name it past the call)
    CoopPvpNative::CopyAim aim;  // the game's own valid switch, with our reason bit
    std::uint64_t held_point = 0;
    bool final_ask = false;  // the ask under way is for his last stage's down
};

// The component of a live actor (0: none).
std::uint64_t Component(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t which) {
    std::uint64_t table = 0, component = 0;
    if (actor == 0 || !CoopActorLive::LiveIn(guest, actor) ||
        !guest.Read(actor + bn::addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + which, &component, sizeof component)) {
        return 0;
    }
    return component;
}

std::optional<CoopPuppet::Call> NextAim(CoopPuppet::Guest& guest, Side& s, std::uint64_t now_ms,
                                        std::uint64_t main_base) {
    const Tail::Bodies seen = TheTail().Seen(now_ms);
    if (seen.attention != 0) {
        s.held_point = seen.attention;
    }
    if (s.held_point == 0) return std::nullopt;
    CoopPvpNative::CopyAim::Body b;
    b.actor = s.held_point;
    b.aim = TheTail().Now(now_ms) != State::closed;
    b.sender = Component(guest, s.held_point, CoopPvpNative::kComponentAttentionSender);
    if (b.sender == 0 || !guest.Read(b.sender + CoopPvpNative::kSenderReasons, &b.reasons, sizeof b.reasons)) {
        s.held_point = 0;  // (gone)
        return std::nullopt;
    }
    const auto next = s.aim.Next({b});
    if (!next) return std::nullopt;
    s.aim.Called(*next);
    LOG_INFO(Core, "coop: boss tail: Ganon's lock-on point {} (reasons {:#x})", b.aim ? "is there again" : "is taken away",
             b.reasons);
    CoopPuppet::Call c;
    c.function = main_base + CoopPvpNative::kSenderChangeValid;
    c.x[0] = next->sender;
    c.x[1] = CoopPvpNative::kAimReason;
    c.x[2] = CoopPvpNative::CopyAim::Flag(*next);
    s.pending = Pending::aim;
    return c;
}

std::optional<CoopPuppet::Call> NextAttack(CoopPuppet::Guest& guest, Side& s, std::uint64_t now_ms,
                                           std::uint64_t main_base) {
    // His last stage's down is over (coop_ganon_final.h), or his tail's opening (coop_boss_tail.h): the same attack.
    const std::uint64_t lies = CoopGanonFinal::TheDowns().UpDue(now_ms);
    if (lies == 0 && !TheTail().AttackDue(now_ms)) return std::nullopt;
    CoopPuppet::Call c;
    if (s.block == 0) {
        c.function = main_base + bn::addr::kMalloc;
        c.x[0] = bn::addr::kRequestSize;
        s.pending = Pending::malloc;
        return c;
    }
    const std::uint64_t bsa = Component(guest, lies != 0 ? lies : TheTail().Seen(now_ms).boss, bn::addr::kComponentBsa);
    if (bsa == 0) return std::nullopt;
    // As the game's own node-less ask: his plain jump attack, in his main slot.
    coop::protocol::BossAction action;
    action.slot = 0;
    action.verb = CoopLiftPlayer::verb::kJumpAttack;
    action.changed = true;
    const bn::Request r = bn::RequestFromAction(action, bn::addr::kNoNode);
    if (!guest.Write(s.block, r.data(), r.size())) return std::nullopt;
    s.final_ask = lies != 0;
    if (s.final_ask) {
        CoopGanonFinal::TheDowns().Asked(now_ms);
    } else {
        TheTail().AttackAsked(now_ms);
    }
    c.function = main_base + bn::addr::kRequestActionVerb;
    c.x[0] = bsa;
    c.x[1] = s.block;
    c.x[2] = 1;
    s.pending = Pending::attack;
    return c;
}

}  // namespace

std::optional<CoopPuppet::Call> Frame(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t main_base) {
    static Side s;  // (the calc thread only)
    if (main_base == 0) return std::nullopt;
    const std::uint64_t now_ms = CoopEvery::NowUs() / 1000;
    if (!after_call) {
        s.pending = Pending::none;
        if (auto c = NextAim(guest, s, now_ms, main_base)) return c;
        return NextAttack(guest, s, now_ms, main_base);
    }
    switch (std::exchange(s.pending, Pending::none)) {
    case Pending::malloc:
        s.block = result;
        return result != 0 ? NextAttack(guest, s, now_ms, main_base) : std::nullopt;
    case Pending::attack:
        LOG_INFO(Core, "coop: boss tail: asked Ganon's jump attack after the {}: answer {} ({})",
                 s.final_ask ? "down of his last stage" : "opening", result,
                 result == bn::addr::kActionTaken ? "taken" : "not taken");
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

}  // namespace CoopBossTail
