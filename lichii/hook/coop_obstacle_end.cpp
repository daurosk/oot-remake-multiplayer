// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_obstacle_end.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "coop_fairy.h"
#include "coop_logic_set.h"
#include "coop_torch_flame.h"

namespace CoopObstacleEnd {

namespace {
template <typename T>
bool Get(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return guest.Read(at, &out, sizeof out);
}
template <typename T>
bool Put(CoopPuppet::Guest& guest, std::uint64_t at, const T& v) {
    return guest.Write(at, &v, sizeof v);
}
}  // namespace

End EndOf(std::string_view name) {
    const auto has = [name](std::string_view part) { return name.find(part) != std::string_view::npos; };
    if (name.starts_with("WallCrack")) return End::burst;
    if (!name.starts_with("Obj_")) return End::none;
    if (has("SpiderWebParts_")) return End::part;
    if (has("SpiderWeb")) return End::burn;
    if (has("_CrackWall_") || has("_CrackFloor_") || name.starts_with("Obj_BrokenRock_")) return End::burst;
    if (name.starts_with("Obj_RedIce_") && !has("RedIce_A_03")) return End::melt;  // (_A_03's pack has no AI)
    if (name.starts_with("Obj_Ice_")) return End::thaw;
    if (name.starts_with("Obj_InsideTheDekuTree_FallingFloor_") && !has("FallingFloor_A_03")) {
        return End::fall;  // (_A_03's pack has no AI)
    }
    return End::none;
}

const char* EndName(End end) {
    switch (end) {
    case End::burn: return "burn";
    case End::burst: return "break";
    case End::melt:
    case End::thaw: return "melt";
    case End::fall: return "fall";
    case End::part: return "burn with its web";
    case End::none: break;
    }
    return "none";
}

void Ender::Want(const std::vector<Ask>& asks, std::uint64_t main, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    main_ = main;
    wanted_ms_ = now_ms;
    asks_ = asks;
    std::erase_if(asked_ms_, [&asks](const auto& e) {
        return std::none_of(asks.begin(), asks.end(), [&e](const Ask& a) { return a.address == e.first; });
    });
    std::erase_if(said_, [&asks](const auto& e) {
        return std::none_of(asks.begin(), asks.end(), [&e](const Ask& a) { return a.address == e.first; });
    });
}

std::optional<CoopPuppet::Call> Ender::Make(CoopPuppet::Guest& guest, const Ask& ask) const {
    if (!CoopFairy::ActorPresent(guest, ask.address)) return std::nullopt;
    const std::uint64_t node = block_, owner = block_ + addr::kOwner, holder = block_ + addr::kHolder;
    const std::uint64_t values = block_ + addr::kValues;
    std::uint64_t function = 0, vtable = 0;
    std::uint8_t flags = 2;
    bool ok = true;
    switch (ask.end) {
    case End::burn:
        // No chemistry read, or it burns already (our own player lit it too): nothing to ask.
        if (CoopTorchFlame::Burns(guest, ask.address).value_or(true)) return std::nullopt;
        function = CoopTorchFlame::addr::kIgnite;
        vtable = addr::kIgniteVtable;
        break;
    case End::burst:
    case End::thaw:
        function = addr::kDeath;
        vtable = addr::kDeathVtable;
        ok = Put(guest, values, kLifeDepleted) && Put(guest, node + addr::kNodeInputs, values);
        break;
    case End::fall: {
        std::uint32_t id = ~0u;
        if (!Get(guest, ask.address + addr::kActorTransceiver, id) || id == ~0u) return std::nullopt;
        function = addr::kFall;
        vtable = addr::kFallVtable;
        flags |= 1;  // the receiver is given: the execute does not look for the actor's linked piece
        ok = Put(guest, node + addr::kNodeInputs, id);
        break;
    }
    case End::melt: {
        std::uint32_t id = ~0u;
        std::uint64_t placement = 0, name = 0;
        if (!Get(guest, ask.address + addr::kActorTransceiver, id) || id == ~0u) return std::nullopt;
        // Its own instance name: the ice melts on a message that names it (another name is passed on by it). Most red
        // ice is placed with no name, which its AI reads as "" (main+0x3ad06d0): then "" is what names it. The
        // receiver keeps the pointer, so ours stays in the block and nothing else is written there.
        if (!Get(guest, ask.address + addr::kActorPlacement, placement) || placement == 0) return std::nullopt;
        if (!Get(guest, placement + addr::kPlacementName, name)) return std::nullopt;
        if (name == 0) {
            name = block_ + addr::kEmptyName;
            if (!Put(guest, name, std::uint8_t{0})) return std::nullopt;
        }
        function = addr::kBlueFire;
        vtable = addr::kBlueFireVtable;
        // Not a fixed target: a fixed one with an empty name is refused before the AI sees it (main+0x2a5d0a0).
        const std::uint8_t fixed = 0;
        const float priority = -1.0f;
        // values: +0 type, +4 receiver id, +8 -> receiver id, +0x10 -> name, +0x18 place, +0x24 priority, +0x28 fixed.
        ok = Put(guest, values, kBlueFireMessage) && Put(guest, values + 4, id) && Put(guest, values + 8, values + 4) &&
             Put(guest, values + 0x10, name) && Put(guest, values + 0x18, ask.at) &&
             Put(guest, values + 0x24, priority) && Put(guest, values + 0x28, fixed) &&
             Put(guest, node + addr::kNodeInputs, values) && Put(guest, node + addr::kNodeInputs + 8, values + 8) &&
             Put(guest, node + addr::kNodeInputs + 0x10, values + 0x18) &&
             Put(guest, node + addr::kNodeInputs + 0x18, values + 0x10) &&
             Put(guest, node + addr::kNodeFixed, values + 0x28) &&
             Put(guest, node + addr::kNodePriority, values + 0x24);
        break;
    }
    case End::part:
    case End::none: return std::nullopt;
    }
    vtable += main_;
    ok = ok && Put(guest, node, vtable) && Put(guest, node + addr::kNodeOwner, owner) &&
         Put(guest, node + addr::kNodeFlags, static_cast<std::uint32_t>(flags)) && Put(guest, owner + 8, holder) &&
         Put(guest, holder + addr::kHolderActor, ask.address);
    if (!ok) return std::nullopt;
    CoopPuppet::Call c;
    c.function = main_ + function;
    c.x[0] = node;
    return c;
}

void Ender::Say(const Ask& ask, bool sent) {
    // Once each: the first ask that went out, and the first that could not be made. A web that burns already is asked
    // no more, which is no fault.
    std::uint8_t& said = said_[ask.address];
    const std::uint8_t bit = sent ? 1 : 2;
    if ((said & bit) != 0 || (!sent && said != 0)) return;
    said |= bit;
    char text[96];
    std::snprintf(text, sizeof text, "obstacle %#llx: %s %s", static_cast<unsigned long long>(ask.hash),
                  sent ? "asked to" : "could not be asked to", EndName(ask.end));
    notes_.emplace_back(text);
}

std::vector<std::string> Ender::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

std::optional<CoopPuppet::Call> Ender::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (after_call && asked_malloc_) {
        asked_malloc_ = false;
        failed_ = result == 0;  // (the objects sync's delete then ends them, as before)
        block_ = result;
    }
    if (!after_call) {
        frame_.clear();
        if (now_ms <= wanted_ms_ + kWantMs) frame_.assign(asks_.begin(), asks_.end());
    }
    if (failed_ || main_ == 0 || frame_.empty()) return std::nullopt;
    if (block_ == 0) {
        if (after_call) return std::nullopt;  // the malloc is asked at the start of a frame only
        asked_malloc_ = true;
        CoopPuppet::Call c;
        c.function = main_ + CoopLogicSet::addr::kMalloc;
        c.x[0] = addr::kBlockSize;
        return c;
    }
    while (!frame_.empty()) {
        const Ask ask = frame_.front();
        frame_.pop_front();
        if (const auto it = asked_ms_.find(ask.address); it != asked_ms_.end() && now_ms < it->second + kAskEveryMs) {
            continue;
        }
        auto call = Make(guest, ask);
        Say(ask, call.has_value());
        if (call) {
            asked_ms_[ask.address] = now_ms;
            return call;
        }
    }
    return std::nullopt;
}

Ender& TheEnder() {
    static Ender ender;
    return ender;
}

}  // namespace CoopObstacleEnd
