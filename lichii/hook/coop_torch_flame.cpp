// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_torch_flame.h"

#include <cstdio>

#include "coop/protocol/codec.hpp"
#include "coop_fairy.h"
#include "coop_logic_set.h"

namespace CoopTorchFlame {

namespace {
constexpr std::size_t kMaxNotes = 64;  // waiting for the walk at most

template <typename T>
bool Get(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return guest.Read(at, &out, sizeof out);
}

bool BurnsAway(const CoopRoomObjects::SwitchPlug& line) { return line.plug == "isBurning"; }
}  // namespace

// The room's graph drives the torch: its input ForceControl is on (the AI then lights or puts it out by Burn itself).
bool RoomDrives(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto plug = CoopLogicSet::InputPlug(guest, actor, coop::protocol::flag_hash("ForceControl"));
    return plug && plug->value.value_or(0) != 0;
}

namespace {
// The elements of the actor's chemistry: false when it has none, the component is not this actor's, a read fails or
// `each` says stop (false).
template <typename Each>
bool ForElements(CoopPuppet::Guest& guest, std::uint64_t actor, Each&& each) {
    std::uint64_t parts = 0, chem = 0, owner = 0, node = 0;
    std::int32_t offset = 0;
    if (!Get(guest, actor + addr::kActorParts, parts) || parts == 0) return false;
    if (!Get(guest, parts + addr::kPartsChemistry, chem) || chem == 0) return false;
    if (!Get(guest, chem + addr::kChemActor, owner) || owner != actor) return false;
    const std::uint64_t head = chem + addr::kChemHead;
    if (!Get(guest, head + addr::kNodeNext, node) || !Get(guest, chem + addr::kChemNodeOffset, offset)) return false;
    for (std::size_t i = 0; i < kMaxElements && node != head; ++i) {
        std::uint64_t element = 0;
        if (node == 0 ||
            !Get(guest, node - static_cast<std::uint64_t>(static_cast<std::int64_t>(offset)) + addr::kHolderElement,
                 element) ||
            element == 0 || !each(element)) {
            return false;
        }
        if (!Get(guest, node + addr::kNodeNext, node)) return false;
    }
    return true;
}
}  // namespace

std::optional<bool> Burns(CoopPuppet::Guest& guest, std::uint64_t actor) {
    bool burns = false;
    const bool read = ForElements(guest, actor, [&](std::uint64_t element) {
        std::uint8_t flags = 0, state = 0;
        std::uint16_t word = 0;
        if (!Get(guest, element + addr::kElementFlags, flags) || !Get(guest, element + addr::kElementStateWord, word) ||
            !Get(guest, element + addr::kElementState, state)) {
            return false;
        }
        burns = (flags & 4) != 0 && (word & 0x14) == 0 && state == 1;
        return !burns;  // (the first that burns ends the walk)
    });
    if (burns) return true;
    return read ? std::optional<bool>(false) : std::nullopt;
}

std::size_t RefuseFire(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::size_t asked = 0;
    ForElements(guest, actor, [&](std::uint64_t element) {
        std::uint16_t word = 0;
        if (!Get(guest, element + addr::kElementStateWord, word)) return false;
        if ((word & addr::kElementInUse) == 0) return true;
        const std::uint8_t now = 0;
        if (guest.Write(element + addr::kElementExtinguish, &now, sizeof now)) ++asked;
        return true;
    });
    return asked;
}

void Flame::Want(const std::vector<Torch>& held, std::uint64_t main, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    main_ = main;
    wanted_ms_ = now_ms;
    for (auto& kv : torches_) {
        bool still = false;
        for (const Torch& t : held) still = still || (t.address == kv.first && t.line == kv.second.line);
        if (kv.second.held && !still) {
            kv.second.held = false;
            kv.second.release_ms = now_ms;
        }
    }
    for (const Torch& t : held) {
        if (t.address == 0 || t.line == nullptr) continue;
        State& s = torches_[t.address];
        if (s.held && s.line == t.line) continue;
        // A new hold. A fire of ours still going out from the last one is ours again, not our player's.
        const bool ours = s.line == t.line && s.ours;
        s = State{};
        s.line = t.line;
        s.held = true;
        s.ours = ours;
    }
}

std::vector<std::string> Flame::TakeNotes() {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    out.swap(notes_);
    return out;
}

void Flame::Note(const State& s, const char* what) {
    if (notes_.size() >= kMaxNotes) return;
    char text[200];
    std::snprintf(text, sizeof text, "sync: flame: %.*s at %.1f %.1f %.1f: %s", static_cast<int>(s.line->name.size()),
                  s.line->name.data(), s.line->place[0], s.line->place[1], s.line->place[2], what);
    notes_.emplace_back(text);
}

Flame::Act Flame::Decide(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, std::uint64_t now_ms) {
    if (!CoopFairy::ActorPresent(guest, actor)) return Act::forget;
    const auto burns = Burns(guest, actor);
    if (!burns) return s.held ? Act::none : Act::forget;
    if (!s.held) {
        // Let go: a fire of ours goes out. Our player's own, the room's and a spike board's stay.
        if (!s.ours || !*burns || BurnsAway(*s.line) || RoomDrives(guest, actor)) return Act::forget;
        if (now_ms > s.release_ms + kAskMs) {
            Note(s, "did not go out when asked");
            return Act::forget;
        }
        return Act::extinguish;
    }
    const bool first = !s.seen;
    s.seen = true;
    if (*burns) {
        if (s.ours && !s.burned) Note(s, "lit for another player");
        s.burned = true;
        s.out_since_ms = 0;
        s.asked_ms = 0;
        return Act::none;
    }
    if (s.gave_up || RoomDrives(guest, actor)) return Act::none;
    if (!first && s.burned) {
        // It burned under this hold and went out.
        if (BurnsAway(*s.line)) return Act::none;
        if (s.out_since_ms == 0) s.out_since_ms = now_ms;
        if (now_ms < s.out_since_ms + kRelightMs) return Act::none;
        s.burned = false;
    }
    if (s.asked_ms == 0) s.asked_ms = now_ms;
    if (now_ms > s.asked_ms + kAskMs) {
        s.gave_up = true;
        Note(s, "took no fire; left as it is while held");
        return Act::none;
    }
    s.ours = true;
    return Act::ignite;
}

std::optional<CoopPuppet::Call> Flame::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (after_call && asked_malloc_) {
        asked_malloc_ = false;
        if (result == 0) {
            failed_ = true;
            notes_.emplace_back("sync: flame: the game's malloc gave nothing; the others' torches show no flame");
            return std::nullopt;
        }
        block_ = result;
    }
    if (!after_call) {
        frame_.clear();
        for (auto& kv : torches_) {
            if (kv.second.held && now_ms > wanted_ms_ + kWantMs) {
                kv.second.held = false;
                kv.second.release_ms = now_ms;
            }
            frame_.push_back(kv.first);
        }
    }
    if (failed_ || main_ == 0 || frame_.empty()) return std::nullopt;
    if (block_ == 0) {
        if (after_call) return std::nullopt;  // the malloc is asked at the start of a frame only
        asked_malloc_ = true;
        return CoopLogicSet::Malloc(main_);
    }
    return Next(guest, now_ms);
}

std::optional<CoopPuppet::Call> Flame::Next(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    while (!frame_.empty()) {
        const std::uint64_t actor = frame_.front();
        frame_.pop_front();
        const auto it = torches_.find(actor);
        if (it == torches_.end()) continue;
        const Act act = Decide(guest, actor, it->second, now_ms);
        if (act == Act::forget) {
            // A torch gone while held (its room unloads) is wanted again by the next walk that sees it.
            torches_.erase(it);
            continue;
        }
        if (act == Act::none) continue;
        // The set-bool's node block: these two read only its actor (key and value are not theirs).
        if (!CoopLogicSet::WriteNode(guest, block_, main_, actor, 0)) continue;
        CoopPuppet::Call c;
        c.function = main_ + (act == Act::ignite ? addr::kIgnite : addr::kExtinguish);
        c.x[0] = block_;
        return c;
    }
    return std::nullopt;
}

Flame& TheFlame() {
    static Flame flame;
    return flame;
}

}  // namespace CoopTorchFlame
