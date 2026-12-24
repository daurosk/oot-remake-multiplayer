// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_guard.h"

#include <algorithm>
#include <utility>

namespace CoopBossGuard {

namespace {
std::string Hex(std::uint64_t v) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    do {
        s.insert(s.begin(), kDigits[v & 0xf]);
        v >>= 4;
    } while (v != 0);
    return "0x" + s;
}
}  // namespace

void Table::Set(std::vector<Want> wants) {
    std::lock_guard lock(mutex_);
    wants_ = std::move(wants);
}

void Table::SetOn(bool on) {
    std::lock_guard lock(mutex_);
    on_ = on;
}

bool Table::On() const {
    std::lock_guard lock(mutex_);
    return on_;
}

std::vector<Table::Slot> Table::SlotsOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::vector<Slot> out;
    std::uint64_t table = 0, map = 0, keys = 0, values = 0;
    std::int32_t slots = 0;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentNoHit, &map, sizeof map) || map == 0 ||
        !guest.Read(map + addr::kNoHitKeys, &keys, sizeof keys) || keys == 0 ||
        !guest.Read(map + addr::kNoHitValues, &values, sizeof values) || values == 0 ||
        !guest.Read(map + addr::kNoHitSlots, &slots, sizeof slots) || slots <= 0 || slots > addr::kNoHitMaxSlots) {
        return out;
    }
    for (std::int32_t i = 0; i < slots; ++i) {
        std::uint64_t key = 0;
        if (guest.Read(keys + 8 * static_cast<std::uint64_t>(i), &key, sizeof key) && key != 0) {
            out.push_back({key, values + 4 * static_cast<std::uint64_t>(i)});
        }
    }
    return out;
}

std::uint64_t Table::ControllerBody(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t at = actor;
    for (const std::uint64_t step : {addr::kActorComponents, addr::kComponentPhysics, addr::kPhysicsBodies,
                                     addr::kBodiesCct, addr::kCctController, addr::kControllerBody}) {
        std::uint64_t next = 0;
        if (at == 0 || !guest.Read(at + step, &next, sizeof next)) {
            return 0;
        }
        at = next;
    }
    return at;
}

void Table::Frame(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    std::uint64_t actor = 0;  // (whose call: one left from an earlier frame goes only while its actor is known)
    const auto call = [&](std::uint64_t body, std::uint64_t flag) {
        CoopPuppet::Call c;
        c.function = main_base + addr::kNoHitSetter;
        c.x[0] = body;
        c.x[1] = flag;
        calls_.emplace_back(actor, c);
    };
    // Gone from the walk: forgotten, never read again (its memory may be another actor's now).
    for (auto it = ours_.begin(); it != ours_.end();) {
        const bool known = std::any_of(wants_.begin(), wants_.end(), [&](const Want& w) { return w.actor == it->first; });
        if (!known) {
            closed_.erase(it->first);
            it = ours_.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(calls_, [&](const auto& c) {
        return std::none_of(wants_.begin(), wants_.end(), [&](const Want& w) { return w.actor == c.first; });
    });
    for (const Want& w : wants_) {
        actor = w.actor;
        if (w.floor && main_base != 0) {
            const std::uint64_t body = ControllerBody(guest, w.actor);
            for (const Slot& s : body != 0 ? SlotsOf(guest, w.actor) : std::vector<Slot>{}) {
                std::uint32_t was = 0;
                if (s.body != body || !guest.Read(s.value_at, &was, sizeof was) || (was & addr::kGameNoHit) == 0 ||
                    !guest.Fetch32(s.value_at, 0, addr::kGameNoHit, &was) || (was & addr::kGameNoHit) == 0) {
                    continue;
                }
                if ((was & ~addr::kGameNoHit) == 0) {
                    call(body, 0);  // (no other requester: contact on again)
                }
                ++counts_.floors;
                notes_.push_back("boss " + Hex(w.actor) + ": his controller body " + Hex(body) + " still had no contact "
                                 "from his hurt move (requests " + Hex(was) + "): given back, the floor holds him");
            }
        }
        const bool close = on_ && w.closed && main_base != 0;
        auto mine = ours_.find(w.actor);
        if (!close && mine == ours_.end()) {
            continue;
        }
        const std::vector<Slot> slots = SlotsOf(guest, w.actor);
        if (close) {
            auto& marked = ours_[w.actor];
            for (const Slot& s : slots) {
                if (marked.contains(s.body)) {
                    continue;
                }
                std::uint32_t was = 0;
                if (!guest.Fetch32(s.value_at, kOurBit, 0, &was)) {
                    continue;
                }
                marked.insert(s.body);
                if (was == 0) {
                    call(s.body, 1);  // (the value left 0: the game's setter, as its own requesters do)
                }
            }
            if (!closed_[w.actor] && !marked.empty()) {
                closed_[w.actor] = true;
                ++counts_.closes;
                notes_.push_back((w.player ? "another player's body " + Hex(w.actor) + ": a rally ball flies: it passes "
                                             "through ("
                                           : "copy " + Hex(w.actor) + ": its owner's boss takes no hit now: held "
                                             "unhittable (") + std::to_string(marked.size()) + " bodies)");
            }
            continue;
        }
        // Open (its owner's takes hits, it became ours, or the key is off): our bit off, the game's left alone.
        for (const Slot& s : slots) {
            if (!mine->second.contains(s.body)) {
                continue;
            }
            std::uint32_t before = 0;
            if (!guest.Fetch32(s.value_at, 0, kOurBit, &before)) {
                continue;
            }
            if ((before & ~kOurBit) == 0 && (before & kOurBit) != 0 && main_base != 0) {
                call(s.body, 0);  // (only ours held it: back to 0)
            }
        }
        if (closed_[w.actor]) {
            ++counts_.opens;
            notes_.push_back(w.player ? "another player's body " + Hex(w.actor) + ": no rally ball any more: let go"
                                      : "copy " + Hex(w.actor) + ": its owner's boss takes hits again: let go");
        }
        closed_.erase(w.actor);
        ours_.erase(mine);
    }
}

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t,
                                            std::uint64_t main_base) {
    std::lock_guard lock(mutex_);
    if (!after_call) {
        Frame(guest, main_base);  // (a call the runtime could not make last frame is still queued: made first)
    }
    if (calls_.empty()) {
        return std::nullopt;
    }
    CoopPuppet::Call c = calls_.front().second;
    calls_.pop_front();
    ++counts_.calls;
    return c;
}

std::vector<std::string> Table::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

Table::Counts Table::Totals() const {
    std::lock_guard lock(mutex_);
    return counts_;
}

void Table::Reset() {
    std::lock_guard lock(mutex_);
    wants_.clear();
    ours_.clear();
    closed_.clear();
    calls_.clear();
    notes_.clear();
    counts_ = {};
}

Table& TheTable() {
    static Table t;
    return t;
}

}  // namespace CoopBossGuard
