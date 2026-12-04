// SPDX-License-Identifier: GPL-3.0-or-later
//
// A boss's move state goes with the boss (row 149): coop_brain_state.h.
#include "coop_brain_state.h"

#include "coop_move_probe.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace CoopBrainState {

namespace {

std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(v));
    return text;
}

const BrainValue* ValueOf(const BrainState& board, std::uint32_t id) {
    for (const BrainValue& v : board.values) {
        if (v.key == id) {
            return &v;
        }
    }
    return nullptr;
}

std::string Text(std::span<const Key> keys, const std::vector<BrainValue>& values) {
    std::string out;
    for (const BrainValue& v : values) {
        for (const Key& k : keys) {
            if (k.id == v.key) {
                out += (out.empty() ? "" : ", ") + std::string(k.name) + "=" + std::to_string(v.value);
            }
        }
    }
    return out;
}

}  // namespace

coop::protocol::KeyedValues ToKeyed(const BrainState& state) {
    coop::protocol::KeyedValues out;
    out.full = true;
    for (const BrainValue& v : state.values) {
        out.values.push_back(coop::protocol::KeyedValue{0, v.key, v.value});
    }
    // (the wire's order: owner, then name; ours are by rising key already, sorted again for a caller's own list)
    std::sort(out.values.begin(), out.values.end(),
              [](const coop::protocol::KeyedValue& a, const coop::protocol::KeyedValue& b) { return a.name < b.name; });
    return out;
}

BrainState FromKeyed(const coop::protocol::KeyedValues& keyed) {
    BrainState out;
    for (const coop::protocol::KeyedValue& v : keyed.values) {
        if (v.owner != 0) {
            continue;  // (a part's)
        }
        if (const std::int32_t* value = std::get_if<std::int32_t>(&v.value)) {
            out.values.push_back({v.name, *value});
        }
    }
    std::sort(out.values.begin(), out.values.end(),
              [](const BrainValue& a, const BrainValue& b) { return a.key < b.key; });
    return out;
}

std::vector<Key> KeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    out.push_back(kCctMoveKey);  // row 287: every actor's
    std::sort(out.begin(), out.end(), [](const Key& a, const Key& b) { return a.id < b.id; });
    return out;
}

std::vector<BrainValue> Plan(std::span<const Key> keys, const BrainState& theirs, const BrainState& ours) {
    std::vector<BrainValue> out;
    for (const Key& k : keys) {
        const BrainValue* want = ValueOf(theirs, k.id);
        const BrainValue* have = ValueOf(ours, k.id);
        if (want == nullptr || have == nullptr) {
            continue;  // (not sent by that owner's build, or not read here)
        }
        if (k.kind == Kind::cct_move) {
            // Row 287: only a state the game has a slot for, and only when our body is in another one.
            if (have->value >= 0 && CoopMoveState::AtMadeOurs(static_cast<std::uint32_t>(have->value),
                                                              static_cast<std::uint32_t>(want->value))) {
                out.push_back({k.id, want->value});
            }
            continue;
        }
        const std::int32_t value = k.kind == Kind::boolean ? (want->value != 0 ? 1 : 0) : want->value;
        if (value != have->value) {
            out.push_back({k.id, value});
        }
    }
    return out;
}

std::vector<BrainValue> CopyPlan(std::span<const Key> keys, const BrainState& theirs, const BrainState& ours,
                                 std::map<std::uint32_t, std::uint64_t>& differ, std::uint64_t frame) {
    std::vector<BrainValue> out;
    std::map<std::uint32_t, std::uint64_t> still;
    for (const Key& k : keys) {
        if (k.kind != Kind::s32 && k.kind != Kind::boolean) {
            continue;  // (the CCT move state and the target place follow the owner's motion, not put back here)
        }
        const BrainValue* want = ValueOf(theirs, k.id);
        const BrainValue* have = ValueOf(ours, k.id);
        if (want == nullptr || have == nullptr) {
            continue;
        }
        const std::int32_t value = k.kind == Kind::boolean ? (want->value != 0 ? 1 : 0) : want->value;
        const std::int32_t now = k.kind == Kind::boolean ? (have->value != 0 ? 1 : 0) : have->value;
        if (value == now) {
            continue;
        }
        const auto seen = differ.find(k.id);
        const std::uint64_t since = seen != differ.end() ? seen->second : frame;
        still.emplace(k.id, since);
        if (frame - since >= kCopyBackFrames) {
            out.push_back({k.id, value});
        }
    }
    differ = std::move(still);
    return out;
}

void Table::Note(std::string text) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(text));
    }
}

void Table::Publish(std::span<const Member> members) {
    std::lock_guard lock(mutex_);
    std::map<std::uint64_t, Entry> next;
    for (const Member& m : members) {
        auto it = entries_.find(m.actor);
        const bool seen = it != entries_.end();
        Entry e = seen ? std::move(it->second) : Entry{};
        if (!seen) {
            for (const Key& k : KeysOf(m.name)) {
                e.slots.push_back(Slot{k, 0, 0});
            }
        } else if (e.member.role != m.role) {
            e.todo.clear();
            e.planned = false;
            e.mine.reset();
            // (row 287: a put-back asked under the old role is not this one's: the new owner's game guards its own)
            e.back.reset();
            e.put_back = false;
            e.back_asked = false;
            e.copy_todo = false;  // (boss-copy-sync: a copy's put-back is not the new role's)
            e.differ.clear();
            e.left.clear();
            e.left_own.clear();
            // Made ours: the old owner's last values go in before our brain decides (Step). Made a copy: the new
            // owner's come.
            e.due = m.role == Role::owner && !e.in.values.empty();
            if (m.role == Role::owner) {
                Note(m.name + ": blackboard: ours now: " +
                     (e.due ? "player " + std::to_string(e.member.owner) + "'s move state is put in first"
                            : std::string("no move state came from its old owner: our own stays")));
            }
        }
        e.member = m;
        next.emplace(m.actor, std::move(e));
    }
    entries_ = std::move(next);
}

void Table::Receive(std::uint64_t actor, const BrainState& board) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || board == it->second.in) {
        return;
    }
    Entry& e = it->second;
    e.in = board;
    // boss-copy-sync (review-b213-1): a value the game refused is asked again only when the owner's value of THAT key
    // changed. The board changes much more often (its CCT move state, its target place): a locked key is not asked
    // again for those.
    std::erase_if(e.left, [&board, &e](const BrainValue& v) {
        const BrainValue* want = ValueOf(board, v.key);
        if (want == nullptr) {
            return true;
        }
        const bool boolean = std::any_of(e.slots.begin(), e.slots.end(), [&v](const Slot& s) {
            return s.key.id == v.key && s.key.kind == Kind::boolean;
        });
        return (boolean ? (want->value != 0 ? 1 : 0) : want->value) != v.value;  // (left: as CopyPlan asked it)
    });
    if (e.member.role == Role::owner && !board.values.empty()) {
        // The hand-over state came after the news: put in as well.
        Note(e.member.name + ": blackboard: its old owner's move state came after it was ours: put in now");
        if (e.back_asked && !e.back) {
            // Row 287: a fall guard's put-back while ours (still to go in, or in already) is newer than any old
            // owner's state: it goes in again in place of the old owner's (a knock-down's 1 would make him fall).
            e.back = CoopMoveState::BattleState(e.member.name);
        }
        e.put_back = false;
        e.due = true;
        e.planned = false;
        e.todo.clear();
    }
}

bool Table::PutBack(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.member.role != Role::owner) {
        return false;
    }
    Entry& e = it->second;
    const std::optional<std::uint32_t> state = CoopMoveState::BattleState(e.member.name);
    const bool has_cct = std::any_of(e.slots.begin(), e.slots.end(),
                                     [](const Slot& s) { return s.key.kind == Kind::cct_move; });
    if (!state || !has_cct) {
        return false;
    }
    const BrainValue v{kCctMoveKey.id, static_cast<std::int32_t>(*state)};
    e.back_asked = true;  // (until a role change: a later old owner's board keeps it last, Receive)
    if (e.due && !e.planned) {
        e.back = *state;  // (the hand-over's plan is made first; this goes after it)
    } else if (e.due) {
        e.todo.push_back(v);
    } else {
        e.due = true;
        e.planned = true;  // (no plan of the old owner's values: they are not a hand-over's now)
        e.todo = {v};
        e.put = 0;
        e.same = 0;
        e.board_put = false;
        e.put_back = true;
    }
    Note(e.member.name + ": put back at its fight start: CCT move state " + std::to_string(*state) +
         " (its battle state) asked too");
    return true;
}

std::optional<BrainState> Table::OwnerBoard(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.member.role != Role::owner) {
        return std::nullopt;
    }
    const Entry& e = it->second;
    if (!e.due) {
        return e.mine;
    }
    // Still to put in: the old owner's, as they came (our keys only), never our stale own.
    BrainState out;
    for (const Slot& s : e.slots) {
        if (const BrainValue* v = ValueOf(e.in, s.key.id)) {
            out.values.push_back(*v);
        }
    }
    return out;
}

std::optional<std::int32_t> Table::MoveOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto move = CoopMoveProbe::Read(
        [&guest](std::uint64_t at) -> std::optional<std::uint64_t> {
            std::uint64_t word = 0;
            return guest.Read(at, &word, sizeof word) ? std::optional<std::uint64_t>(word) : std::nullopt;
        },
        actor);
    if (!move || move->current > 0x7fffffffu) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(move->current);
}

std::uint64_t Table::TargetPosAt(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t components = 0;
    std::uint64_t target = 0;
    if (!guest.Read(actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        components == ~std::uint64_t{0} ||
        !guest.Read(components + addr::kComponentTarget, &target, sizeof target) || target == 0 ||
        target == ~std::uint64_t{0}) {
        return 0;
    }
    static_assert(kRollTargetSlot < addr::kTargetSlotCount);
    const std::uint64_t slot = target + addr::kTargetSlots + kRollTargetSlot * addr::kTargetSlotSize;
    std::uint32_t flags = 0;
    if (!guest.Read(slot + addr::kTargetSlotFlags, &flags, sizeof flags) || (flags & addr::kTargetHasPos) == 0) {
        return 0;  // (no place set in it: nothing to send, and nothing of ours to replace)
    }
    return slot + addr::kTargetSlotPos;
}

bool Table::Find(CoopPuppet::Guest& guest, Entry& e) {
    const bool board = FindBoard(guest, e);
    return MoveOf(guest, e.member.actor).has_value() || board;
}

bool Table::FindBoard(CoopPuppet::Guest& guest, Entry& e) {
    std::uint64_t components = 0;
    std::uint64_t holder = 0;
    std::uint64_t blackboard = 0;
    if (!guest.Read(e.member.actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        !guest.Read(components, &holder, sizeof holder) || holder == 0 ||
        !guest.Read(holder + addr::kHolderBlackboard, &blackboard, sizeof blackboard) || blackboard == 0 ||
        blackboard == ~std::uint64_t{0}) {
        e.blackboard = 0;
        return false;
    }
    const auto found = [&e] {
        return std::any_of(e.slots.begin(), e.slots.end(), [](const Slot& s) { return s.name_at != 0; });
    };
    if (blackboard == e.blackboard) {
        return found();
    }
    e.blackboard = blackboard;
    for (Slot& s : e.slots) {
        s.name_at = 0;
    }
    for (const Kind kind : {Kind::s32, Kind::boolean}) {
        const bool is_s32 = kind == Kind::s32;
        std::int32_t names = 0;
        std::int32_t values = 0;
        std::uint64_t names_at = 0;
        if (!guest.Read(blackboard + (is_s32 ? addr::kS32NameCount : addr::kBoolNameCount), &names, sizeof names) ||
            !guest.Read(blackboard + (is_s32 ? addr::kS32ValueCount : addr::kBoolValueCount), &values,
                        sizeof values) ||
            !guest.Read(blackboard + (is_s32 ? addr::kS32Names : addr::kBoolNames), &names_at, sizeof names_at) ||
            names <= 0 || names > addr::kMaxNames || names_at == 0) {
            continue;
        }
        std::vector<std::uint64_t> at(static_cast<std::size_t>(names));
        if (!guest.Read(names_at, at.data(), at.size() * sizeof(std::uint64_t))) {
            continue;
        }
        for (Slot& s : e.slots) {
            if (s.key.kind != kind) {
                continue;
            }
            std::string text(s.key.name.size() + 1, '\1');
            for (std::size_t i = 0; i < at.size(); ++i) {
                // The name and its end, so a longer key that starts the same is not taken for it.
                if (at[i] != 0 && guest.Read(at[i], text.data(), text.size()) &&
                    std::memcmp(text.data(), s.key.name.data(), s.key.name.size()) == 0 && text.back() == '\0') {
                    if (static_cast<std::int64_t>(i) < values) {
                        s.name_at = names_at + i * sizeof(std::uint64_t);
                        s.index = static_cast<std::uint32_t>(i);
                    }
                    break;
                }
            }
        }
    }
    return found();
}

std::optional<BrainState> Table::ReadValues(CoopPuppet::Guest& guest, const Entry& e) {
    std::uint64_t s32_at = 0;
    std::uint64_t bool_at = 0;
    if (e.blackboard != 0 && (!guest.Read(e.blackboard + addr::kS32Values, &s32_at, sizeof s32_at) ||
                              !guest.Read(e.blackboard + addr::kBoolValues, &bool_at, sizeof bool_at))) {
        return std::nullopt;
    }
    BrainState out;
    for (const Slot& s : e.slots) {
        if (s.key.kind == Kind::cct_move) {
            if (const auto move = MoveOf(guest, e.member.actor)) {
                out.values.push_back({s.key.id, *move});  // row 287
            }
            continue;
        }
        if (IsTarget(s.key.kind)) {
            // Row 361: one axis of the place in its Target slot, as float bits.
            const std::uint64_t at = TargetPosAt(guest, e.member.actor);
            const std::uint64_t axis = s.key.kind == Kind::target_x ? 0 : s.key.kind == Kind::target_y ? 1 : 2;
            std::int32_t bits = 0;
            if (at != 0 && guest.Read(at + axis * sizeof bits, &bits, sizeof bits)) {
                out.values.push_back({s.key.id, bits});
            }
            continue;
        }
        if (s.name_at == 0) {
            continue;
        }
        if (s.key.kind == Kind::s32) {
            std::int32_t value = 0;
            if (s32_at != 0 && guest.Read(s32_at + s.index * sizeof value, &value, sizeof value)) {
                out.values.push_back({s.key.id, value});
            }
        } else {
            std::uint8_t value = 0;
            if (bool_at != 0 && guest.Read(bool_at + s.index, &value, sizeof value)) {
                out.values.push_back({s.key.id, value != 0 ? 1 : 0});
            }
        }
    }
    return out;
}

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t main_base) {
    std::lock_guard lock(mutex_);
    if (main_base != main_base_) {
        // A new game (or none): our block was its heap's and every blackboard its; a call in flight is not ours to
        // finish (as coop_boss_orders').
        if (main_base_ != 0) {
            Note("blackboard: a new game: block, bosses and call in flight dropped");
            DropGame();
        }
        main_base_ = main_base;
        after_call = false;
    }
    if (!after_call) {
        ++frame_;
        malloc_failed_ = false;
        if (pending_ == Pending::malloc) {
            allocating_ = false;  // last frame's call was not made: asked again
        }
        pending_ = Pending::none;  // (a value not put in stays first in its plan)
    } else {
        switch (std::exchange(pending_, Pending::none)) {
        case Pending::malloc:
            allocating_ = false;
            if (result != 0) {
                block_ = result;
                Note("blackboard: value block at " + Hex(result));
            } else {
                malloc_failed_ = true;
            }
            break;
        case Pending::set:
            if (const auto it = entries_.find(pending_actor_); it != entries_.end() && !it->second.todo.empty()) {
                Entry& e = it->second;
                const BrainValue asked = e.todo.front();
                e.todo.erase(e.todo.begin());
                const std::optional<BrainState> now = ReadValues(guest, e);
                const BrainValue* have = now ? ValueOf(*now, asked.key) : nullptr;
                if (e.copy_todo) {
                    // boss-copy-sync: a copy's own write put back to its owner's value.
                    if (have != nullptr && have->value == asked.value) {
                        ++counts_.copy_back;
                        if (!std::exchange(e.copy_said, true)) {
                            Note(e.member.name + ": blackboard: a copy: its own AI's write of key " + Hex(asked.key) +
                                 " put back to its owner's value (a copy runs on its owner's move state)");
                        }
                    } else {
                        ++counts_.copy_refused;
                        e.left.push_back(asked);  // (a locked key: the game's own rule; not asked again for it)
                        if (have != nullptr) {
                            e.left_own[asked.key] = have->value;  // (our value then: its change ends the entry)
                        }
                    }
                    e.differ.erase(asked.key);
                } else if (asked.key == kCctMoveKey.id) {
                    // Row 287: the game's own result word, and the state its body is in now.
                    std::uint32_t word = 0;
                    const bool read = block_ != 0 && guest.Read(block_ + addr::kNodeAt + CoopMoveState::block::kResult,
                                                                 &word, sizeof word);
                    const bool in = have != nullptr && have->value == asked.value;
                    if (in) {
                        ++counts_.put;
                        ++counts_.moves;
                        ++e.put;
                    } else {
                        ++counts_.refused;
                    }
                    Note(e.member.name + ": CCT move state " + std::to_string(asked.value) + " asked of the game: " +
                         (in ? "in" : "NOT in") + " (result " + (read ? Hex(word) : std::string("not read")) +
                         (read && !CoopMoveState::Done(word) ? ", not done" : "") + ")");
                } else if (have != nullptr && have->value == asked.value) {
                    ++counts_.put;
                    ++e.put;
                    e.board_put = true;
                } else {
                    ++counts_.refused;  // (a locked key: the game's own rule; ours stays)
                    Note(e.member.name + ": blackboard: the game left key " + Hex(asked.key) + " alone");
                }
            }
            break;
        case Pending::none:
            break;
        }
    }
    if (main_base == 0 || entries_.empty()) {
        return std::nullopt;
    }
    if (block_ == 0 && !allocating_ && !malloc_failed_ &&
        std::any_of(entries_.begin(), entries_.end(), [&guest](const auto& listed) {
            // (an actor with a blackboard key of ours, or a CCT: the others carry nothing, so no block for them)
            return listed.second.slots.size() > 1 || MoveOf(guest, listed.first).has_value();
        })) {
        // Made while the boss is still a copy, so the values go in the frame it is made ours.
        CoopPuppet::Call c;
        c.function = main_base + addr::kMalloc;
        c.x[0] = addr::kBlockSize;
        allocating_ = true;
        pending_ = Pending::malloc;
        return c;
    }
    for (auto& [actor, e] : entries_) {
        if (e.member.role != Role::owner) {
            // boss-copy-sync (rows 222, 286, 287): a copy runs on its owner's move state. Its own AI's writes are put
            // back to the owner's newest values (CopyPlan), except while it runs its own changes (runs_own) or
            // before any value of the owner's came.
            if (e.in.values.empty() || e.member.runs_own) {
                e.todo.clear();
                e.copy_todo = false;
                e.differ.clear();
                continue;
            }
            if (!Find(guest, e)) {
                continue;
            }
            if (e.todo.empty()) {
                const std::optional<BrainState> ours = ReadValues(guest, e);
                if (!ours) {
                    continue;
                }
                std::vector<Key> keys;
                for (const Slot& s : e.slots) {
                    keys.push_back(s.key);
                }
                // review-b213-2: a refused key whose own value changed since (a write of the game's: its lock may have
                // ended) is asked again; the owner's value may never change.
                std::erase_if(e.left, [&e, &ours](const BrainValue& v) {
                    const auto then = e.left_own.find(v.key);
                    const BrainValue* now = ValueOf(*ours, v.key);
                    return then == e.left_own.end() || now == nullptr || now->value != then->second;
                });
                std::erase_if(e.left_own, [&e](const auto& kv) {
                    return std::none_of(e.left.begin(), e.left.end(),
                                        [&kv](const BrainValue& v) { return v.key == kv.first; });
                });
                e.todo = CopyPlan(keys, e.in, *ours, e.differ, frame_);
                std::erase_if(e.todo, [&e](const BrainValue& v) {
                    return std::find(e.left.begin(), e.left.end(), v) != e.left.end();
                });
                e.copy_todo = !e.todo.empty();
            }
            if (e.todo.empty() || block_ == 0) {
                continue;  // (no block yet: asked again next frame)
            }
            if (auto call = SetCall(guest, actor, e, main_base)) {
                return call;
            }
            continue;
        }
        if (!Find(guest, e)) {
            if (!e.unread_said && e.slots.size() > 1) {  // (an actor with no blackboard key and no CCT: silent)
                e.unread_said = true;
                ++counts_.unread;
                Note(e.member.name + ": blackboard: not found, or none of its keys in it: nothing carried");
            }
            continue;  // (asked again next frame: its blackboard may not be made yet)
        }
        std::vector<Key> keys;
        for (const Slot& s : e.slots) {
            keys.push_back(s.key);
        }
        if (e.due) {
            const std::optional<BrainState> ours = ReadValues(guest, e);
            if (!ours) {
                continue;
            }
            if (!e.planned) {
                e.todo = Plan(keys, e.in, *ours);
                if (e.back) {
                    // Row 287: put back by the fall guard while ours: its battle state is the newer one; the old
                    // owner's (a knock-down's 1) is not put in before it.
                    std::erase_if(e.todo, [](const BrainValue& v) { return v.key == kCctMoveKey.id; });
                    e.todo.push_back({kCctMoveKey.id, static_cast<std::int32_t>(*std::exchange(e.back, std::nullopt))});
                }
                e.planned = true;
                e.put = 0;
                e.same = 0;
                e.board_put = false;
                for (const BrainValue& v : e.in.values) {
                    if (ValueOf(*ours, v.key) != nullptr) {
                        ++e.same;
                    }
                }
                // (of the old owner's values: a put-back's battle state is none of them)
                e.same -= std::min(e.same, static_cast<std::uint32_t>(e.todo.size()));
                ++counts_.handed;
                counts_.same += e.same;
                if (!e.todo.empty()) {
                    Note(e.member.name + ": blackboard: put in: " + Text(keys, e.todo));
                }
            }
            // Row 361: the old owner's target place is written into our slot as it is (no call, no setter: the
            // game's slot set has no callable form); its move, made ours mid-roll, goes on to it. Only a slot that
            // holds a place already (ours read one: Plan), so no slot is turned on.
            for (auto v = e.todo.begin(); v != e.todo.end();) {
                const auto key = std::find_if(keys.begin(), keys.end(), [&v](const Key& k) { return k.id == v->key; });
                if (key == keys.end() || !IsTarget(key->kind)) {
                    ++v;
                    continue;
                }
                const std::uint64_t at = TargetPosAt(guest, actor);
                const std::uint64_t axis = key->kind == Kind::target_x ? 0 : key->kind == Kind::target_y ? 1 : 2;
                if (at != 0 && guest.Write(at + axis * sizeof v->value, &v->value, sizeof v->value)) {
                    ++counts_.put;
                    ++counts_.targets;
                    ++e.put;
                } else {
                    ++counts_.refused;
                }
                v = e.todo.erase(v);
            }
            if (!e.todo.empty() && block_ == 0) {
                continue;  // (no block this frame: asked again; our stale values are not sent meanwhile)
            }
            if (!e.todo.empty()) {
                const BrainValue& v = e.todo.front();
                const auto slot = std::find_if(e.slots.begin(), e.slots.end(),
                                               [&v](const Slot& s) {
                                                   return s.key.id == v.key &&
                                                          (s.name_at != 0 || s.key.kind == Kind::cct_move);
                                               });
                if (slot == e.slots.end()) {
                    e.todo.erase(e.todo.begin());  // (its key is gone with a new blackboard)
                    return std::nullopt;
                }
                if (slot->key.kind == Kind::cct_move) {
                    // Row 287: the game's own change of the move state, with a node block of ours (behind the value).
                    const std::uint64_t node = block_ + addr::kNodeAt;
                    const auto bytes = CoopMoveState::Block(node, actor, static_cast<std::uint32_t>(v.value));
                    if (!bytes || !guest.Write(node, bytes->data(), bytes->size())) {
                        e.todo.erase(e.todo.begin());  // (never: the block is the game's own heap's)
                        return std::nullopt;
                    }
                    CoopPuppet::Call c;
                    c.function = main_base + CoopMoveState::kChangeExecute;
                    c.x[0] = node;
                    pending_ = Pending::set;
                    pending_actor_ = actor;
                    return c;
                }
                // The value: an s32, or a bool in its first byte.
                std::array<std::uint8_t, addr::kValueBytes> block{};
                std::memcpy(block.data(), &v.value, sizeof v.value);
                if (!guest.Write(block_, block.data(), block.size())) {
                    return std::nullopt;
                }
                CoopPuppet::Call c;
                c.function = main_base + (slot->key.kind == Kind::s32 ? addr::kSetS32 : addr::kSetBool);
                c.x[0] = e.blackboard;
                c.x[1] = slot->name_at;
                c.x[2] = block_;
                pending_ = Pending::set;
                pending_actor_ = actor;
                return c;
            }
            if (std::exchange(e.put_back, false)) {
                Note(e.member.name + ": put back: " + std::to_string(e.put) + " move state put in");
            } else {
                Note(e.member.name + ": blackboard: its old owner's move state is ours: " + std::to_string(e.put) +
                     " put in, " + std::to_string(e.same) + " the same");
            }
            e.due = false;
            if (e.board_put) {  // (row 287: its body's move state alone changes no choice of its AI)
                changed_.push_back(actor);
            }
            e.planned = false;
        }
        e.mine = ReadValues(guest, e);
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Table::SetCall(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                               std::uint64_t main_base) {
    const BrainValue v = e.todo.front();
    const auto slot = std::find_if(e.slots.begin(), e.slots.end(), [&v](const Slot& s) {
        return s.key.id == v.key && s.name_at != 0 && (s.key.kind == Kind::s32 || s.key.kind == Kind::boolean);
    });
    if (slot == e.slots.end()) {
        e.todo.erase(e.todo.begin());  // (its key is gone with a new blackboard)
        return std::nullopt;
    }
    // The value: an s32, or a bool in its first byte (as a hand-over's).
    std::array<std::uint8_t, addr::kValueBytes> block{};
    std::memcpy(block.data(), &v.value, sizeof v.value);
    if (!guest.Write(block_, block.data(), block.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + (slot->key.kind == Kind::s32 ? addr::kSetS32 : addr::kSetBool);
    c.x[0] = e.blackboard;
    c.x[1] = slot->name_at;
    c.x[2] = block_;
    pending_ = Pending::set;
    pending_actor_ = actor;
    return c;
}

void Table::DropGame() {
    entries_.clear();
    block_ = 0;
    allocating_ = false;
    malloc_failed_ = false;
    pending_ = Pending::none;
    pending_actor_ = 0;
    changed_.clear();
}

void Table::Reset() {
    std::lock_guard lock(mutex_);
    DropGame();
    main_base_ = 0;
    counts_ = {};
    notes_.clear();
}

Counts Table::GetCounts() const {
    std::lock_guard lock(mutex_);
    return counts_;
}

std::vector<std::string> Table::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

std::vector<std::uint64_t> Table::TakeChanged() {
    std::lock_guard lock(mutex_);
    return std::exchange(changed_, {});
}

Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopBrainState
