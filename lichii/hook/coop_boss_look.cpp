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
// fix-twinrova-beam-guest-0152: the game makes 9 arbiter indexes for every body (main+0xa646e0). The limit was 8, so
// nothing was ever read of any boss. kMaxSets only tells a component from other memory; the wire holds index 0 to 7.
constexpr std::uint32_t kMaxSets = 32;
constexpr std::uint32_t kWireSets = 8;
constexpr std::uint32_t kMaxControllers = 16;
constexpr std::uint64_t kBlockSize = sizeof(Params);

std::uint64_t Component(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0, component = 0, owner = 0, model = 0, bones = 0;
    std::uint8_t enabled = 0;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kLookIk, &component, sizeof component) || component == 0 ||
        !guest.Read(component + addr::kEnabled, &enabled, sizeof enabled) || (enabled & 1) == 0 ||
        // The game's three calls follow these with no check of their own: not this actor's any more, or no model.
        !guest.Read(component + addr::kOwner, &owner, sizeof owner) || owner != actor ||
        !guest.Read(table + addr::kModel, &model, sizeof model) || model == 0 ||
        !guest.Read(model + addr::kModelBones, &bones, sizeof bones) || bones == 0) {
        return 0;
    }
    return component;
}

// The look controller of that name of an actor whose component was read above (0: none, or not made).
std::uint64_t Controller(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t name) {
    std::uint64_t table = 0, model = 0, set = 0, list = 0, items = 0;
    std::uint32_t count = 0;
    if (!guest.Read(actor + addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kModel, &model, sizeof model) || model == 0 ||
        !guest.Read(model + addr::kModelBones, &set, sizeof set) || set == 0 ||
        !guest.Read(set + addr::kControllers, &list, sizeof list) || list == 0 ||
        !guest.Read(list + addr::kListCount, &count, sizeof count) || count > kMaxControllers ||
        !guest.Read(list + addr::kListItems, &items, sizeof items) || items == 0) {
        return 0;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t item = 0, controller = 0;
        std::uint32_t its = 0;
        std::uint8_t flags = 0;
        if (guest.Read(items + 8ull * i, &item, sizeof item) && item != 0 &&
            guest.Read(item + addr::kItemName, &its, sizeof its) && its == name) {
            return guest.Read(item + addr::kItemController, &controller, sizeof controller) && controller != 0 &&
                           guest.Read(controller + addr::kControllerFlags, &flags, sizeof flags) && (flags & 0x40) != 0
                       ? controller
                       : 0;
        }
    }
    return 0;
}

std::string Line(const char* whose, const char* what, std::uint64_t actor, const proto::LookIkSlot& s) {
    char text[224];
    std::snprintf(text, sizeof text, "%s 0x%llx: controller %08x (index %u) %s at %.1f %.1f %.1f", whose,
                  static_cast<unsigned long long>(actor), s.controller, static_cast<unsigned>(s.index), what, static_cast<double>(s.at[0]),
                  static_cast<double>(s.at[1]), static_cast<double>(s.at[2]));
    return text;
}
}  // namespace

bool SendsLook(std::string_view name) {
    return name == "Enemy_DungeonBoss_Koume" || name == "Enemy_DungeonBoss_Kotake";
}

std::optional<proto::BossLookIk> ReadSlots(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t component = Component(guest, actor);
    std::uint32_t sets = 0;
    std::uint64_t at = 0;
    if (component == 0 || !guest.Read(component + addr::kSetCount, &sets, sizeof sets) || sets == 0 ||
        sets > kMaxSets || !guest.Read(component + addr::kSets, &at, sizeof at) || at == 0) {
        return std::nullopt;
    }
    proto::BossLookIk out;
    for (std::uint32_t set = 0; set < std::min(sets, kWireSets); ++set) {
        std::uint32_t count = 0;
        std::uint64_t slots = 0;
        if (!guest.Read(at + set * addr::kSetSize, &count, sizeof count) || count > kMaxControllers ||
            !guest.Read(at + set * addr::kSetSize + addr::kSetSlots, &slots, sizeof slots) || slots == 0) {
            continue;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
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
            s.active = (bytes[addr::kSlotFlags] & addr::kSlotOn) != 0;
            s.mode = static_cast<std::uint8_t>(mode);
            if (p.kind == kKindPlace && mode <= 0xff && proto::ValidLookIkSlot(s)) {
                out.slots.push_back(s);
            }
        }
    }
    if (out.slots.size() > proto::kMaxLookIkSlots) {
        std::stable_partition(out.slots.begin(), out.slots.end(), [](const proto::LookIkSlot& s) { return s.active; });
        out.slots.resize(proto::kMaxLookIkSlots);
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

void Table::Turn(CoopPuppet::Guest& guest, std::uint64_t actor, Aim& a, const std::array<float, 3>& at) {
    const bool say = ++a.frames == kSayFrames;
    const std::uint64_t controller = Controller(guest, actor, a.slot.controller);
    std::uint32_t entries = 0, stops = 0;
    std::uint64_t first = 0, no_name = 0;
    if (controller == 0 || !guest.Read(controller + addr::kEntryCount, &entries, sizeof entries) ||
        a.slot.index >= entries || entries > kMaxSets ||
        !guest.Read(controller + addr::kEntries, &first, sizeof first) || first == 0 ||
        // (an entry the update never wrote may hold no name at all, which the solver would read)
        !guest.Read(main_base_ + addr::kNoName, &no_name, sizeof no_name) || no_name == 0) {
        if (say) {
            notes_.push_back(Line("copy", "cannot turn (no controller entry)", actor, a.slot));
        }
        return;
    }
    guest.Read(controller + addr::kStopCount, &stops, sizeof stops);
    if (a.frames == 1) {
        a.unstop = stops != 0;
    }
    // The update turns the offset by the way from the boss to the place. The sisters' node gives a height only (and it is 0).
    const std::array<float, 3> place{at[0], at[1] + a.slot.offset[1], at[2]};
    const std::uint64_t entry = first + a.slot.index * addr::kEntrySize;
    const std::array<std::uint8_t, 3> keep{0, 0, 1};
    const std::uint8_t on = 1;
    guest.Write(entry + addr::kEntryWord, &a.slot.word, sizeof a.slot.word);
    guest.Write(entry + addr::kEntryPlace, place.data(), sizeof place);
    guest.Write(entry + addr::kEntryVariation, &a.slot.variation, sizeof a.slot.variation);
    guest.Write(entry + addr::kEntryName, &no_name, sizeof no_name);
    guest.Write(entry + addr::kEntryKeep, keep.data(), sizeof keep);
    guest.Write(entry + addr::kEntryOn, &on, sizeof on);  // (last: its solver reads the rest only when it is on)
    if (say) {
        std::array<float, 3> solved{};
        guest.Read(controller + addr::kSolverPlace, solved.data(), sizeof solved);
        char text[160];
        std::snprintf(text, sizeof text, "turned by the game to %.1f %.1f %.1f (stops %u), asked", static_cast<double>(solved[0]),
                      static_cast<double>(solved[1]), static_cast<double>(solved[2]), stops);
        notes_.push_back(Line("copy", text, actor, a.slot));
    }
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
                if (s.active && !a.wanted && !a.heard) {
                    a.heard = true;
                    notes_.push_back(Line("copy", "hears its owner's look", w.actor, s));
                }
            } else if (a.slot.at != s.at) {
                a.from = Place(a, now_ms);
                a.since = now_ms;
            }
            a.slot = s;
            a.wanted = s.active;
        }
    }
}

void Table::EndSession() {
    std::lock_guard lock(mutex_);
    for (auto& [actor, aims] : actors_) {
        for (auto& [key, aim] : aims) {
            aim.wanted = false;  // (Step makes the game's end call, then forgets it)
        }
    }
}

void Table::NoteOurs(std::uint64_t actor, std::string_view name, const std::optional<proto::BossLookIk>& look) {
    std::lock_guard lock(mutex_);
    const auto known = ours_on_.find(actor);
    const bool any = look && std::any_of(look->slots.begin(), look->slots.end(), [](const auto& s) { return s.active; });
    if (!any && known == ours_on_.end()) {
        return;
    }
    if (ours_on_.size() >= 64 && known == ours_on_.end()) {
        ours_on_.clear();  // (actors long gone)
    }
    std::set<Key>& on = ours_on_[actor];
    std::set<Key> now;
    if (look) {
        for (const proto::LookIkSlot& s : look->slots) {
            const Key key{s.controller, s.index};
            if (s.active) {
                now.insert(key);
            }
            if (s.active != on.contains(key)) {
                notes_.push_back(Line(("our " + std::string(name)).c_str(), s.active ? "looks" : "lets go", actor, s));
            }
        }
    }
    on = std::move(now);
    if (on.empty()) {
        ours_on_.erase(actor);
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
            if (want && a.held && std::exchange(a.unstop, false)) {
                // A stop of the class that lasts a frame, left on because the update that drops it is left out.
                const std::array<std::uint32_t, 3> stop{0, addr::kFrameStop, a.slot.controller};
                written = guest.Write(block_, stop.data(), sizeof stop);
                c.function = main_base + addr::kStop;
                c.x[1] = 0;
                c.x[2] = block_;
                Turn(guest, actor, a, Place(a, now_ms));
            } else if (want) {
                Params p;
                p.controller = a.slot.controller;
                p.variation = a.held ? 0 : a.slot.variation;  // (the node: at its start only)
                p.word = a.slot.word;
                p.at = Place(a, now_ms);
                p.offset = a.slot.offset;
                p.index = a.slot.index;
                written = guest.Write(block_, &p, sizeof p);
                c.function = main_base + (a.held ? addr::kSetTarget : addr::kActivate);
                if (!a.held) {
                    a.frames = 0;
                    a.unstop = false;
                }
                Turn(guest, actor, a, p.at);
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
                notes_.push_back(Line("copy", want ? "looks" : "lets go", actor, a.slot));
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
    ours_on_.clear();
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
