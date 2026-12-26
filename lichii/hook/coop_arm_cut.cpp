// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_arm_cut.h"

#include <algorithm>
#include <utility>

#ifdef LICHII_COOP
#include "common/logging.h"
#endif
#include "coop_fairy.h"
#include "coop_logic_set.h"

namespace CoopArmCut {

namespace {
template <typename T>
T Get(CoopPuppet::Guest& guest, std::uint64_t at) {
    T v{};
    return guest.Read(at, &v, sizeof v) ? v : T{};
}
template <typename T>
bool Put(CoopPuppet::Guest& guest, std::uint64_t at, const T& v) {
    return guest.Write(at, &v, sizeof v);
}
std::uint64_t Component(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t offset) {
    const auto table = Get<std::uint64_t>(guest, actor + addr::kActorComponents);
    return table != 0 ? Get<std::uint64_t>(guest, table + offset) : 0;
}
// The ModelBind holds the arm to something (the test its own unbind makes).
bool Bound(CoopPuppet::Guest& guest, std::uint64_t arm) {
    const std::uint64_t bind = Component(guest, arm, addr::kModelBind);
    if (bind == 0) return false;
    if (Get<std::int32_t>(guest, bind + addr::kBindActorBone) != -1) return true;
    if (Get<std::uint64_t>(guest, bind + addr::kBindLink) != 0) return true;
    return Get<std::uint16_t>(guest, bind + addr::kBindIdA) != 0xffff &&
           Get<std::uint16_t>(guest, bind + addr::kBindIdB) != 0xffff;
}
// The animation on one of an actor's slots; empty when it has none.
std::string SlotShows(CoopPuppet::Guest& guest, std::uint64_t actor, std::int32_t slot) {
    std::uint64_t at = actor;
    for (const std::uint64_t step : CoopPuppet::addr::kControllerPath) at = at != 0 ? Get<std::uint64_t>(guest, at + step) : 0;
    if (at == 0 || slot < 0 || static_cast<std::uint32_t>(slot) >= Get<std::uint32_t>(guest, at + CoopPuppet::addr::kSlotCount)) {
        return {};
    }
    const auto slots = Get<std::uint64_t>(guest, at + CoopPuppet::addr::kSlots);
    const auto body = slots != 0 ? Get<std::uint64_t>(guest, slots + 0x48 * static_cast<std::uint64_t>(slot)) : 0;
    const auto text = body != 0 ? Get<std::uint64_t>(guest, body + CoopPuppet::addr::kSlotName) : 0;
    std::string name;
    for (std::uint64_t i = 0; text != 0 && i < 64; ++i) {
        const char ch = Get<char>(guest, text + i);
        if (ch == 0) break;
        name.push_back(ch);
    }
    return name;
}
// Item `item` of the boss's holder of that name (main+0x942c00's own walk), 0 none.
std::uint64_t Entry(CoopPuppet::Guest& guest, std::uint64_t boss, std::uint32_t item, std::uint32_t name = kArmHolder) {
    const std::uint64_t holder = Component(guest, boss, addr::kHolder);
    if (holder == 0) return 0;
    const auto rows = Get<std::uint64_t>(guest, holder + addr::kHolderRows);
    const auto size = Get<std::uint32_t>(guest, holder + addr::kHolderSize);
    if (rows == 0 || size == 0 || size > 0x100) return 0;
    for (std::uint32_t i = 0; i < size; ++i) {
        const std::uint64_t row = rows + addr::kRowStride * ((name + std::uint64_t{i}) % size);
        const auto hash = Get<std::uint32_t>(guest, row);
        if (hash == 0) return 0;
        if (hash != name) continue;
        const auto entries = Get<std::uint64_t>(guest, row + addr::kRowEntries);
        if (entries == 0 || item >= Get<std::uint32_t>(guest, row + addr::kRowCount)) return 0;
        return Get<std::uint64_t>(guest, entries + 8u * item);
    }
    return 0;
}
// The part the cut switches in her physics is there (the cut takes it unchecked).
bool HasPart(CoopPuppet::Guest& guest, std::uint64_t boss, std::uint32_t part) {
    const std::uint64_t physics = Component(guest, boss, addr::kPhysics);
    const auto parts = physics != 0 ? Get<std::uint64_t>(guest, physics + addr::kPhysicsParts) : 0;
    if (parts == 0) return false;
    const auto row = Get<std::uint8_t>(guest, parts + addr::kPartIndex + part);
    const auto rows = Get<std::uint64_t>(guest, parts + addr::kPartRows);
    return rows != 0 && Get<std::int32_t>(guest, parts + addr::kPartCount) > row &&
           Get<std::uint32_t>(guest, rows + 0x10u * row) == part;
}
void Say([[maybe_unused]] const Off& o, [[maybe_unused]] std::uint32_t item, [[maybe_unused]] const char* what) {
#ifdef LICHII_COOP
    LOG_INFO(Core, "coop: bosses: Barinade's arm {} {:#x}, off in its owner's game (Break at {:.1f}) and still bound here, {}",
             item, o.arm, o.frame, what);
#endif
}
}  // namespace

void Cutter::Want(std::vector<Off> arms, bool event, std::uint64_t main, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    event_ = event;
    main_ = main;
    wanted_ms_ = now_ms;
    arms_ = std::move(arms);
    const auto gone = [this](std::uint64_t arm) {
        return std::none_of(arms_.begin(), arms_.end(), [arm](const Off& o) { return o.arm == arm; });
    };
    std::erase_if(done_, gone);
}

void Cutter::Forget() {
    std::lock_guard lock(mutex_);
    hidden_.clear();
}

std::optional<CoopPuppet::Call> Cutter::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                             std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    const Asked asked = std::exchange(asked_, Asked::none);
    if (!after_call) {
        const bool walked = now_ms <= wanted_ms_ + kStaleMs;
        if (auto call = Again(guest, event_ || !walked)) return call;
        if (failed_ || main_ == 0 || !walked) return std::nullopt;
        return NextArm(guest);
    }
    switch (asked) {
    case Asked::block:
        failed_ = result == 0;
        block_ = result;
        return std::nullopt;  // the next frame goes on
    case Asked::item:
        if (result == now_.arm) return Cut(guest);
        ++item_;
        return AskItem(guest);
    case Asked::cut: return Targets(guest);
    case Asked::targets: return AskSlot(guest);
    case Asked::slot: return Stump(guest, static_cast<std::int32_t>(result));
    case Asked::none: break;
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Cutter::NextArm(CoopPuppet::Guest& guest) {
    for (const Off& o : arms_) {
        if (done_.contains(o.arm)) continue;
        if (o.frame < kVerbFrames) continue;  // the owner's verb goes first
        if (!CoopFairy::ActorPresent(guest, o.arm) || !CoopFairy::ActorPresent(guest, o.boss) || !Bound(guest, o.arm)) {
            continue;  // not loaded yet, or off already
        }
        if (block_ == 0) {
            asked_ = Asked::block;
            CoopPuppet::Call c;
            c.function = main_ + CoopLogicSet::addr::kMalloc;
            c.x[0] = addr::kBlockSize;
            return c;
        }
        now_ = o;
        item_ = 0;
        if (auto call = AskItem(guest)) return call;
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Cutter::AskItem(CoopPuppet::Guest& guest) {
    for (; item_ < kItems.size(); ++item_) {
        const std::uint64_t entry = Entry(guest, now_.boss, item_);
        const auto vtable = entry != 0 ? Get<std::uint64_t>(guest, entry) : 0;
        const auto function = vtable != 0 ? Get<std::uint64_t>(guest, vtable + addr::kEntryActor) : 0;
        if (function == 0) continue;
        asked_ = Asked::item;
        CoopPuppet::Call c;
        c.function = function;
        c.x[0] = entry;
        c.x[1] = now_.boss;
        return c;
    }
    done_.insert(now_.arm);
    Say(now_, item_, "is in none of her holder's places: left");
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Cutter::Cut(CoopPuppet::Guest& guest) {
    const Item& item = kItems[item_];
    done_.insert(now_.arm);
    if (!HasPart(guest, now_.boss, item.part) || !Put(guest, block_ + addr::kNames, main_ + item.bone)) {
        Say(now_, item_, "has no part in her physics: left");
        return std::nullopt;
    }
    Say(now_, item_, "is cut by her own cut");
#ifdef LICHII_COOP
    const std::uint64_t damage = Component(guest, now_.boss, addr::kDamage);
    LOG_INFO(Core, "coop: bosses: Barinade's arm {}: the arms our own last hit named: {:#x} (bits 4 to 6, none: the owner's "
             "cut verb cuts nothing here)", item_,
             damage != 0 ? Get<std::uint16_t>(guest, damage + addr::kHitParts) & 0x70 : 0);
#endif
    asked_ = Asked::cut;
    CoopPuppet::Call c;
    c.function = main_ + addr::kCut;
    c.x[0] = now_.boss;
    c.x[1] = 0;
    c.x[2] = item.part;
    c.x[3] = item_;
    c.x[4] = block_ + addr::kNames;
    return c;
}

std::optional<CoopPuppet::Call> Cutter::Targets(CoopPuppet::Guest& guest) {
    const Item& item = kItems[item_];
    const std::uint64_t owner = block_ + addr::kOwner, holder = block_ + addr::kNodeHolder;
    if (!Put(guest, block_ + addr::kNodeOwner, owner) || !Put(guest, owner + 8, holder) ||
        !Put(guest, holder + addr::kNodeHolderActor, now_.boss) ||
        !Put(guest, block_ + addr::kNames, main_ + item.upper) ||
        !Put(guest, block_ + addr::kNames + 8, main_ + item.target)) {
        return std::nullopt;
    }
    asked_ = Asked::targets;
    CoopPuppet::Call c;
    c.function = main_ + addr::kTargets;
    c.x[0] = block_;
    c.x[1] = block_ + addr::kNames;
    c.x[2] = block_ + addr::kNames + 8;
    c.x[3] = item_;
    return c;
}

std::optional<CoopPuppet::Call> Cutter::AskSlot(CoopPuppet::Guest& guest) {
    if (Component(guest, now_.boss, addr::kAnimation) == 0 ||
        !Put(guest, block_ + addr::kSlotName, main_ + kItems[item_].stump)) {
        Say(now_, item_, "has no animation of hers to play: her upper arm stays shown");
        return std::nullopt;
    }
    asked_ = Asked::slot;
    CoopPuppet::Call c;
    c.function = main_ + addr::kSlotOf;
    c.x[0] = now_.boss;
    c.x[1] = block_ + addr::kSlotName;
    return c;
}

std::optional<CoopPuppet::Call> Cutter::Stump(CoopPuppet::Guest& guest, std::int32_t slot) {
    if (slot <= 0) {  // 0: her body's, which would take it off again
        Say(now_, item_, "has no Break_Tentacle slot on her: her upper arm stays shown");
        return std::nullopt;
    }
    Say(now_, item_, "and her upper arm is hidden by her own Break_Tentacle");
    hidden_[now_.arm] = Hidden{now_.boss, item_, slot, 0, 0};
    return Play(guest, now_.boss, item_, slot);
}

// Each game frame: an arm cut here whose upper arm something else on that slot shows again (her intro's end).
std::optional<CoopPuppet::Call> Cutter::Again(CoopPuppet::Guest& guest, bool only_not_break) {
    std::optional<CoopPuppet::Call> call;
    for (auto it = hidden_.begin(); it != hidden_.end();) {
        Hidden& h = it->second;
        if (!CoopFairy::ActorPresent(guest, it->first) || !CoopFairy::ActorPresent(guest, h.boss) || Bound(guest, it->first)) {
            it = hidden_.erase(it);  // gone, or hers again
            continue;
        }
        const std::uint64_t arm = it->first;
        ++it;
        if (h.frames < kAgainFrames) ++h.frames;
        if (call || h.frames < kAgainFrames || h.again >= kAgainMost) continue;
        constexpr std::array<std::string_view, 3> kBroken{"Break_Tentacle_Back", "Break_Tentacle_Left", "Break_Tentacle_Right"};
        const std::string shows = SlotShows(guest, h.boss, h.slot);
        if (shows.empty() || shows == kBroken[h.item] || (only_not_break && !shows.starts_with("NotBreak_Tentacle_"))) continue;
        h.frames = 0;
        ++h.again;
#ifdef LICHII_COOP
        LOG_INFO(Core, "coop: bosses: Barinade's arm {} {:#x}, cut here, showed her upper arm again ('{}' on her slot {}): "
                 "hidden again by her own Break_Tentacle ({} of at most {})", h.item, arm, shows, h.slot, h.again, kAgainMost);
#else
        static_cast<void>(arm);
#endif
        call = Play(guest, h.boss, h.item, h.slot);
    }
    return call;
}

std::optional<CoopPuppet::Call> Cutter::Play(CoopPuppet::Guest& guest, std::uint64_t boss, std::uint32_t item,
                                             std::int32_t slot) {
    struct Request {
        std::uint64_t actor, name;
        std::int32_t slot;
        float rate, unset[2];
        std::uint64_t skip_if_same, node;
    };
    static_assert(sizeof(Request) == addr::kRequestSize && addr::kRequest + sizeof(Request) <= addr::kNames);
    const Request request{boss, main_ + kItems[item].stump, slot, 1.0f, {-1.0f, -1.0f}, 0, 0};
    if (!Put(guest, block_ + addr::kRequest, request)) return std::nullopt;
    CoopPuppet::Call c;
    c.function = main_ + CoopPuppet::addr::kPlayAs;
    c.x[0] = block_ + addr::kRequest;
    return c;
}

std::map<std::uint64_t, PartItem> Namer::Want(const std::vector<Part>& parts, const std::vector<std::uint64_t>& bosses,
                                              std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    parts_.clear();
    for (const Part& p : parts) parts_.emplace(p.actor, p.name);
    bosses_ = bosses;
    wanted_ms_ = now_ms;
    // Off the walk, or her holder's of a Barinade that is gone: an actor made at that address later is asked anew.
    std::erase_if(known_, [this](const auto& k) {
        return !parts_.contains(k.first) || std::find(bosses_.begin(), bosses_.end(), k.second.boss) == bosses_.end();
    });
    if (known_.size() == parts_.size()) {
        since_ms_ = 0;
        said_ = false;
    } else if (since_ms_ == 0) {
        since_ms_ = now_ms;
    } else if (!said_ && now_ms > since_ms_ + kUnnamedMs) {
        said_ = true;
#ifdef LICHII_COOP
        LOG_INFO(Core, "coop: bosses: {} of Barinade's {} arms and jellyfish are in none of her holders' places after {} ms: "
                 "they are not shared until they are", parts_.size() - known_.size(), parts_.size(), kUnnamedMs);
#endif
    }
    return known_;
}

std::optional<CoopPuppet::Call> Namer::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (after_call) {
        if (queries_.empty()) return std::nullopt;
        const PartItem item = queries_.back().item;
        queries_.pop_back();
        const auto part = result != 0 ? parts_.find(result) : parts_.end();
        const auto holder = std::find_if(kPartHolders.begin(), kPartHolders.end(),
                                         [&](const PartHolder& h) { return h.hash == item.holder; });
        if (part != parts_.end() && part->second == holder->child && known_.emplace(result, item).second) {
#ifdef LICHII_COOP
            LOG_INFO(Core, "coop: bosses: Barinade's part {} {:#x} is item {} of her holder {}: shared by that, not by its place",
                     part->second, result, item.item, holder->name);
#endif
        }
        return Ask();
    }
    queries_.clear();
    if (now_ms > wanted_ms_ + kStaleMs || known_.size() == parts_.size()) return std::nullopt;
    for (const std::uint64_t boss : bosses_) {
        if (!CoopFairy::ActorPresent(guest, boss)) continue;
        for (const PartHolder& h : kPartHolders) {
            if (std::none_of(parts_.begin(), parts_.end(),
                             [&](const auto& p) { return p.second == h.child && !known_.contains(p.first); })) {
                continue;
            }
            for (std::uint32_t i = 0; i < h.items; ++i) {
                if (std::any_of(known_.begin(), known_.end(), [&](const auto& k) {
                        return k.second.boss == boss && k.second.holder == h.hash && k.second.item == i;
                    })) {
                    continue;
                }
                const std::uint64_t entry = Entry(guest, boss, i, h.hash);
                const auto vtable = entry != 0 ? Get<std::uint64_t>(guest, entry) : 0;
                const auto function = vtable != 0 ? Get<std::uint64_t>(guest, vtable + addr::kEntryActor) : 0;
                if (function != 0) queries_.push_back({function, entry, {boss, h.hash, i}});
            }
        }
    }
    return Ask();
}

std::optional<CoopPuppet::Call> Namer::Ask() {
    if (queries_.empty()) return std::nullopt;
    CoopPuppet::Call c;
    c.function = queries_.back().entry_call;
    c.x[0] = queries_.back().entry;
    c.x[1] = queries_.back().item.boss;
    return c;
}

Namer& TheNamer() {
    static Namer namer;
    return namer;
}

Cutter& TheCutter() {
    static Cutter cutter;
    return cutter;
}

}  // namespace CoopArmCut
