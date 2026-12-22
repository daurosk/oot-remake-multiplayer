// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_look.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace CoopBossLook {

namespace proto = coop::protocol;

namespace {
constexpr std::uint32_t kMaxSets = 8;
constexpr std::uint32_t kMaxControllers = 16;
constexpr std::uint64_t kBlockSize = sizeof(Params);

std::uint64_t Component(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0, component = 0;
    std::uint8_t enabled = 0;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kLookIk, &component, sizeof component) || component == 0 ||
        !guest.Read(component + addr::kEnabled, &enabled, sizeof enabled) || (enabled & 1) == 0) {
        return 0;
    }
    return component;
}

std::string Line(const char* what, std::uint64_t actor, const proto::LookIkSlot& s) {
    char text[160];
    std::snprintf(text, sizeof text, "copy 0x%llx: controller %08x %s at %.1f %.1f %.1f",
                  static_cast<unsigned long long>(actor), s.controller, what, static_cast<double>(s.at[0]),
                  static_cast<double>(s.at[1]), static_cast<double>(s.at[2]));
    return text;
}
}  // namespace

std::optional<proto::BossLookIk> ReadSlots(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t component = Component(guest, actor);
    std::uint32_t sets = 0;
    std::uint64_t at = 0;
    if (component == 0 || !guest.Read(component + addr::kSetCount, &sets, sizeof sets) || sets == 0 ||
        sets > kMaxSets || !guest.Read(component + addr::kSets, &at, sizeof at) || at == 0) {
        return std::nullopt;
    }
    proto::BossLookIk out;
    for (std::uint32_t set = 0; set < sets; ++set) {
        std::uint32_t count = 0;
        std::uint64_t slots = 0;
        if (!guest.Read(at + set * addr::kSetSize, &count, sizeof count) || count > kMaxControllers ||
            !guest.Read(at + set * addr::kSetSize + addr::kSetSlots, &slots, sizeof slots) || slots == 0) {
            continue;
        }
        for (std::uint32_t i = 0; i < count && out.slots.size() < proto::kMaxLookIkSlots; ++i) {
            std::array<std::uint8_t, addr::kSlotSize> bytes{};
            if (!guest.Read(slots + i * addr::kSlotSize, bytes.data(), bytes.size())) {
                continue;
            }
            Params p;
            std::uint32_t mode = 0;
            std::memcpy(&p, bytes.data(), sizeof p);
            std::memcpy(&mode, bytes.data() + sizeof p, sizeof mode);
            proto::LookIkSlot s;
            s.controller = p.controller;
            s.variation = p.variation;
            s.word = p.word;
            s.at = p.at;
            s.offset = p.offset;
            s.index = static_cast<std::uint8_t>(set);
            s.active = (bytes[addr::kSlotFlags] & 2) != 0;
            s.mode = static_cast<std::uint8_t>(mode);
            if (p.kind == kKindPlace && mode <= 0xff && proto::ValidLookIkSlot(s)) {
                out.slots.push_back(s);
            }
        }
    }
    return out.slots.empty() ? std::nullopt : std::optional(std::move(out));
}

std::array<float, 3> Table::Place(const Aim& a, std::uint64_t now_ms) {
    const float t = now_ms <= a.since ? 0.0f
                                      : std::min(1.0f, static_cast<float>(now_ms - a.since) / static_cast<float>(kEaseMs));
    std::array<float, 3> out{};
    for (std::size_t i = 0; i < 3; ++i) {
        out[i] = a.from[i] + (a.slot.at[i] - a.from[i]) * t;
    }
    return out;
}

void Table::Set(const std::vector<Want>& wants, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    std::erase_if(actors_, [&](const auto& a) {
        return std::none_of(wants.begin(), wants.end(), [&](const Want& w) { return w.actor == a.first; });
    });
    for (const Want& w : wants) {
        const auto it = actors_.find(w.actor);
        if (it != actors_.end()) {
            for (auto& [key, aim] : it->second) {
                aim.wanted = false;  // (until its owner's list below says so)
            }
        }
        if (!w.look) {
            continue;
        }
        for (const proto::LookIkSlot& s : w.look->slots) {
            const Key key{s.controller, s.index};
            if (!s.active && (it == actors_.end() || !it->second.contains(key))) {
                continue;  // (ended before we knew it)
            }
            Aim& a = actors_[w.actor][key];
            if (!a.held) {
                a.from = s.at;  // starts there, as the node does
                a.since = now_ms;
            } else if (a.slot.at != s.at) {
                a.from = Place(a, now_ms);
                a.since = now_ms;
            }
            a.slot = s;
            a.wanted = s.active;
        }
    }
}

void Table::SetOn(bool on) {
    std::lock_guard lock(mutex_);
    on_ = on;
}

bool Table::On() const {
    std::lock_guard lock(mutex_);
    return on_;
}

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t main_base, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (main_base != main_base_) {
        if (main_base_ != 0) {
            actors_.clear();  // a new game: its memory is not the old one's (the first game's looks stay)
        }
        block_ = 0;
        allocating_ = false;
        main_base_ = main_base;
        after_call = false;
    }
    if (!after_call) {
        ++frame_;
        allocating_ = false;
        no_block_ = false;
    } else if (std::exchange(allocating_, false)) {
        block_ = result;
        no_block_ = result == 0;
    }
    if (main_base == 0 || no_block_) {
        return std::nullopt;
    }
    for (auto& [actor, aims] : actors_) {
        for (auto it = aims.begin(); it != aims.end();) {
            Aim& a = it->second;
            const bool want = on_ && a.wanted;
            if (!want && !a.held) {
                it = aims.erase(it);
                continue;
            }
            if (a.frame == frame_) {
                ++it;
                continue;
            }
            const std::uint64_t component = Component(guest, actor);
            if (component == 0) {
                a.held = false;  // (not made yet, or off: tried again next frame)
                a.frame = frame_;
                ++it;
                continue;
            }
            if (block_ == 0) {
                CoopPuppet::Call m;
                m.function = main_base + addr::kMalloc;
                m.x[0] = kBlockSize;
                allocating_ = true;
                return m;
            }
            CoopPuppet::Call c;
            c.x[0] = component;
            c.x[1] = block_;
            a.frame = frame_;
            bool written = false;
            if (want) {
                Params p;
                p.controller = a.slot.controller;
                p.variation = a.held ? 0 : a.slot.variation;  // (the node: at its start only)
                p.word = a.slot.word;
                p.at = Place(a, now_ms);
                p.offset = a.slot.offset;
                p.index = a.slot.index;
                written = guest.Write(block_, &p, sizeof p);
                c.function = main_base + (a.held ? addr::kSetTarget : addr::kActivate);
            } else {
                const std::array<std::uint32_t, 3> leave{a.slot.controller, a.slot.mode, a.slot.index};
                written = guest.Write(block_, leave.data(), sizeof leave);
                c.function = main_base + addr::kDeactivate;
            }
            if (!written) {
                ++it;
                continue;
            }
            if (want != a.held) {
                a.held = want;
                ++(want ? counts_.starts : counts_.ends);
                notes_.push_back(Line(want ? "looks" : "lets go", actor, a.slot));
            }
            ++counts_.calls;
            return c;
        }
    }
    return std::nullopt;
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
    actors_.clear();
    main_base_ = 0;
    block_ = 0;
    allocating_ = false;
    no_block_ = false;
    notes_.clear();
    counts_ = {};
}

Table& TheTable() {
    static Table t;
    return t;
}

}  // namespace CoopBossLook
