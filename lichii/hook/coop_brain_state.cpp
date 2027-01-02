// SPDX-License-Identifier: GPL-3.0-or-later
//
// A boss's move state goes with the boss (row 149): coop_brain_state.h.
#include "coop_brain_state.h"

#include "coop_cct_gate.h"
#include "coop_enemy_base.h"
#include "coop_ganon_parts.h"
#include "coop_move_probe.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <tuple>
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

// design-boss-sync-adult1 r7 (L1): a carried key in a note, by its name when the entry has it, and its number.
template <typename Slots>
std::string KeyText(const Slots& slots, std::uint32_t id) {
    for (const auto& s : slots) {
        if (s.key.id == id) {
            return std::string(s.key.name) + " (" + Hex(id) + ")";
        }
    }
    return Hex(id);
}

// A value as CopyPlan compares it: a bool as 0 or 1.
template <typename Slots>
std::int32_t Compared(const Slots& slots, std::uint32_t id, std::int32_t value) {
    const bool boolean =
        std::any_of(slots.begin(), slots.end(), [id](const auto& s) { return s.key.id == id && s.key.kind == Kind::boolean; });
    return boolean ? (value != 0 ? 1 : 0) : value;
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
    boss = CoopEnemyBase::Of(boss);  // (a custom enemy runs its base's AI: the state its hand-over carries)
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

std::vector<Key> WatchKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kWatchKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

std::vector<Key> AskKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kAskKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

std::vector<Key> MergeKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kMergeKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

std::vector<Key> LockKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kLockKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

std::vector<Key> SisterStateKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kSisterStateKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

std::vector<Key> BlastKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kBlastKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

std::vector<Key> ReadKeysOf(std::string_view boss) {
    std::vector<Key> out;
    for (const Key& k : kReadKeys) {
        if (k.boss == boss) {
            out.push_back(k);
        }
    }
    return out;
}

bool TwoHandOrderOut(std::string_view actor, const BrainState& carried, const BrainState& read) {
    if (actor != "Enemy_DungeonBoss_BongoBongo") {
        return false;
    }
    const BrainValue* left = ValueOf(carried, KeyId("Enemy_DungeonBoss_BongoBongo_LeftHandState"));
    const BrainValue* right = ValueOf(carried, KeyId("Enemy_DungeonBoss_BongoBongo_RightHandState"));
    const BrainValue* ended = ValueOf(read, KeyId("Enemy_DungeonBoss_BongoBongo_ActionEnd"));
    return left && right && ended && left->value == kBongoClapState && right->value == kBongoClapState &&
           ended->value == 0;
}

std::string FightLine(const Member& m, std::span<const Key> keys, const BrainState& values,
                      std::span<const Key> watch, const BrainState& watched,
                      const std::map<std::uint32_t, std::uint64_t>& back) {
    std::string out = m.name + (m.role == Role::owner ? " owner" : " copy") + " p" + std::to_string(m.owner) + ":";
    const auto list = [&out](const char* what, std::span<const Key> ks, const auto& value_of) {
        out += what;
        bool any = false;
        for (const Key& k : ks) {
            if (const std::optional<std::int64_t> v = value_of(k)) {
                out += " " + std::string(k.name) + "=" + std::to_string(*v);
                any = true;
            }
        }
        if (!any) {
            out += " -";
        }
    };
    const auto in = [](const BrainState& board) {
        return [&board](const Key& k) -> std::optional<std::int64_t> {
            const BrainValue* v = ValueOf(board, k.id);
            return v != nullptr ? std::optional<std::int64_t>(v->value) : std::nullopt;
        };
    };
    list(" rows", keys, in(values));
    list("; watch", watch, in(watched));
    list("; back", keys, [&back](const Key& k) -> std::optional<std::int64_t> {
        const auto it = back.find(k.id);
        return it != back.end() ? std::optional<std::int64_t>(static_cast<std::int64_t>(it->second)) : std::nullopt;
    });
    return out;
}

std::vector<BrainValue> Plan(std::span<const Key> keys, const BrainState& theirs, const BrainState& ours, bool anew) {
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
        if (!HandedOver(k.id)) {
            continue;  // (kGuards: a copy's only)
        }
        const std::int32_t value = k.kind == Kind::boolean ? (want->value != 0 ? 1 : 0) : want->value;
        if (value != have->value && MayPut(k, value, have->value, anew)) {
            out.push_back({k.id, value});
        }
    }
    return out;
}

std::vector<BrainValue> CopyPlan(std::span<const Key> keys, const BrainState& theirs, const BrainState& ours,
                                 std::map<std::uint32_t, std::uint64_t>& differ, std::uint64_t frame,
                                 bool follow_move, bool anew) {
    std::vector<BrainValue> out;
    std::map<std::uint32_t, std::uint64_t> still;
    for (const Key& k : keys) {
        const bool move = k.kind == Kind::cct_move && follow_move;
        if (k.kind != Kind::s32 && k.kind != Kind::boolean && !move) {
            // (the target place follows the owner's motion; the CCT move state too, unless follow_move: a boss whose
            // brain alone changes it, fix-gohma-walls-0144)
            continue;
        }
        const BrainValue* want = ValueOf(theirs, k.id);
        const BrainValue* have = ValueOf(ours, k.id);
        if (want == nullptr || have == nullptr) {
            continue;
        }
        if (move && (have->value < 0 || !CoopMoveState::AtMadeOurs(static_cast<std::uint32_t>(have->value),
                                                                   static_cast<std::uint32_t>(want->value)))) {
            continue;  // (the same state, or one the game has no slot for: never asked)
        }
        const std::int32_t value = k.kind == Kind::boolean ? (want->value != 0 ? 1 : 0) : want->value;
        const std::int32_t now = k.kind == Kind::boolean ? (have->value != 0 ? 1 : 0) : have->value;
        if (value == now || !MayPut(k, value, now, anew)) {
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

std::uint32_t BrokenHere(std::string_view actor, const BrainState& theirs, const BrainState& ours) {
    if (actor != CoopGanonParts::kBody) {
        return 0;
    }
    // (Only while its owner is in that part's phase: later the lives mean nothing.)
    const BrainValue* sequence = ValueOf(theirs, KeyId("CurrentSequenceType"));
    if (sequence == nullptr) {
        return 0;
    }
    const auto life = [&theirs, &ours](std::string_view key) {
        const BrainValue* want = ValueOf(theirs, KeyId(key));
        const BrainValue* have = ValueOf(ours, KeyId(key));
        return want != nullptr && have != nullptr && have->value <= 0 && want->value > 0;
    };
    std::uint32_t parts = 0;
    if (sequence->value == CoopGanonParts::kArmSequence) {
        if (life("DungeonBossGanon_LeftHandWeakPointLife")) parts |= CoopGanonParts::kLeftHand;
        if (life("DungeonBossGanon_RightHandWeakPointLife")) parts |= CoopGanonParts::kRightHand;
        return parts;
    }
    if (sequence->value != CoopGanonParts::kEyeSequence) {
        return 0;
    }
    const std::uint32_t eye = KeyId("DungeonBossGanon_IsBrokenThirdEyeWeakPoint");
    const BrainValue* want = ValueOf(theirs, eye);
    const BrainValue* have = ValueOf(ours, eye);
    if (want != nullptr && have != nullptr && have->value != 0 && want->value == 0) parts |= CoopGanonParts::kThirdEye;
    return parts;
}

void StepParts(PartsMemory& m, bool owner, std::uint64_t blackboard, const BrainState& ours, const BrainState& theirs,
               std::uint64_t frame) {
    namespace P = CoopGanonParts;
    if (m.blackboard != blackboard) {
        m = {};
        m.blackboard = blackboard;
        m.owner = owner;
    }
    if (m.owner != owner) {
        m.owner = owner;
        m.theirs.reset();
        m.back_since = 0;
        m.lost = {};
        m.hurt_at = {};
        m.refilled = {};
        if (owner) {
            m.entered = false;  // (a body that only now runs its own brain may run that Enter now)
            for (const std::uint32_t part : P::kParts) {  // (an arm healed before, broken again: never read whole here)
                while (P::HealedOf(m.healed, part) < P::HealedOf(m.healed_there, part)) {
                    m.healed = P::HealedOnce(m.healed, part);
                }
            }
        }
        if (!owner) {
            m.anew = false;  // (made ours: the hand-over's plan takes it)
        }
    }
    struct Read {
        std::optional<std::int32_t> sequence, left, right, eye;
        bool eye_broken = false;
    };
    const auto read = [](const BrainState& s) {
        const auto of = [&s](std::string_view key) {
            const BrainValue* v = ValueOf(s, KeyId(key));
            return v == nullptr ? std::nullopt : std::optional<std::int32_t>(v->value);
        };
        Read r;
        r.sequence = of("CurrentSequenceType");
        r.left = of("DungeonBossGanon_LeftHandWeakPointLife");
        r.right = of("DungeonBossGanon_RightHandWeakPointLife");
        r.eye = of("DungeonBossGanon_ThirdEyeWeakPointLife");
        r.eye_broken = of("DungeonBossGanon_IsBrokenThirdEyeWeakPoint").value_or(0) != 0;
        return r;
    };
    const Read mine = read(ours);
    if (!mine.sequence) {
        return;
    }
    if (m.sequence && *mine.sequence < *m.sequence) {
        m.whole = 0;  // (the fight began again on this body)
        m.known = 0;
        m.healed = m.heal = m.healed_there = 0;
        m.last = m.put = {};
        m.lost = {};
        m.entered = false;
        m.refilled = {};
    }
    m.sequence = mine.sequence;
    const std::array<std::optional<std::int32_t>, 2> arm{mine.left, mine.right};
    const bool raised = P::HealedOf(m.healed, P::kLeftHand) != 0 || P::HealedOf(m.healed, P::kRightHand) != 0;
    // The arm phase's own start: both arms read its number now, and one of them had another life. An arm may have stood
    // at just that number before (healed to half), and a body may have read 0 until now. 0 to it alone is not taken for
    // that start: the body may only be getting its first values.
    bool refill = raised && !m.entered && *mine.sequence == P::kArmSequence;
    bool other = false;
    for (std::size_t i = 0; i < arm.size(); ++i) {
        refill = refill && m.last[i] && arm[i] == P::kArmLife;
        const std::int32_t before = m.put[i].value_or(m.last[i].value_or(0));
        other = other || (before > 0 && before != P::kArmLife);
    }
    refill = refill && other;
    if (refill) m.entered = true;
    for (std::size_t i = 0; i < arm.size(); ++i) {  // our own player's hits on the arms (the game's own damage code)
        const std::optional<std::int32_t> life = arm[i];
        const std::optional<std::int32_t> put = std::exchange(m.put[i], std::nullopt);
        if (*mine.sequence != P::kArmSequence || !life) {
            m.last[i].reset();
            continue;
        }
        if (refill) {
            if (owner) m.refilled[i] = std::max(put.value_or(*m.last[i]), 0);
        } else if (m.last[i] && *life < *m.last[i]) {
            if (const std::int32_t loss = put.value_or(*m.last[i]) - std::max(*life, 0); loss > 0) {
                m.entered = true;
                if (!owner) {
                    m.lost[i] += loss;
                    m.hurt_at[i] = std::max<std::uint64_t>(frame, 1);
                }
            }
        }
        m.last[i] = life;
    }
    if (*mine.sequence == P::kArmSequence) {
        if (mine.left.value_or(0) > 0) m.whole |= P::kLeftHand;
        if (mine.right.value_or(0) > 0) m.whole |= P::kRightHand;
    } else if (*mine.sequence == P::kEyeSequence && !mine.eye_broken && mine.eye.value_or(0) > 0) {
        m.whole |= P::kThirdEye;
    }
    for (const auto& [part, life] : {std::pair{P::kLeftHand, mine.left}, std::pair{P::kRightHand, mine.right},
                                     std::pair{P::kThirdEye, mine.eye}}) {
        if (*mine.sequence == P::SequenceOf(part) && life) {
            m.full[P::IndexOf(part)] = std::max(m.full[P::IndexOf(part)], *life);
        }
    }
    if (owner) {
        return;
    }
    const Read his = read(theirs);
    if (!his.sequence) {
        return;
    }
    const bool arms = *his.sequence == P::kArmSequence;
    // Made whole again there: here too, once his life for it is there (not sent while it is still 0).
    if (const BrainValue* v = ValueOf(theirs, kHealedKey)) {
        const auto healed = static_cast<std::uint32_t>(v->value);
        m.healed_there = healed;
        for (const auto& [part, life] : {std::pair{P::kLeftHand, his.left}, std::pair{P::kRightHand, his.right},
                                         std::pair{P::kThirdEye, his.eye}}) {
            if (*his.sequence != P::SequenceOf(part) || life.value_or(0) <= 0 ||
                (part == P::kThirdEye && his.eye_broken) || P::HealedOf(healed, part) <= P::HealedOf(m.healed, part)) {
                continue;
            }
            const unsigned at = 8 * static_cast<unsigned>(P::IndexOf(part));
            m.healed = (m.healed & ~(0xffu << at)) | P::HealedOf(healed, part) << at;
            m.known &= ~part;
            m.whole &= ~part;  // (our own 0 is no break until it was read whole again)
            m.heal |= part;
            if (part != P::kThirdEye) m.lost[P::IndexOf(part)] = 0;
        }
    }
    // Raid: his owner's game has everybody's hits on an arm, so its value is the right one once ours had time to get there.
    if (m.together && arms && *mine.sequence == P::kArmSequence) {
        for (const auto& [part, own, there] : {std::tuple{P::kLeftHand, mine.left, his.left},
                                               std::tuple{P::kRightHand, mine.right, his.right}}) {
            const std::uint64_t hurt = m.hurt_at[P::IndexOf(part)];
            if (P::HealedOf(m.healed, part) != 0 && (m.known & part) == 0 && own && there && *there > std::max(*own, 0) &&
                (hurt == 0 || frame >= hurt + kArmFollowFrames)) {
                m.heal |= part;
            }
        }
    }
    // Behind what it was: his owner's body is another one, in a new fight. Not at once: a hand-over's values may cross.
    const bool back = (m.theirs && *his.sequence < *m.theirs) ||
                      (arms && (((m.known & P::kLeftHand) != 0 && his.left.value_or(0) > 0) ||
                                ((m.known & P::kRightHand) != 0 && his.right.value_or(0) > 0)));
    if (back && m.back_since == 0) {
        m.back_since = std::max<std::uint64_t>(frame, 1);
    }
    if (back && frame >= m.back_since + kAnewFrames) {
        m.whole = 0;
        m.known = 0;
        m.healed = m.heal = m.healed_there = 0;
        m.lost = {};
        m.theirs = his.sequence;
        m.back_since = 0;
        m.anew = true;
    } else if (!back) {
        m.back_since = 0;
        m.theirs = his.sequence;
        if (arms && his.left && *his.left <= 0) m.known |= P::kLeftHand;
        if (arms && his.right && *his.right <= 0) m.known |= P::kRightHand;
        if (*his.sequence == P::kEyeSequence && his.eye_broken) m.known |= P::kThirdEye;
    }
    if (m.anew && *mine.sequence == *his.sequence && mine.eye_broken == his.eye_broken &&
        !(mine.left.value_or(1) <= 0 && his.left.value_or(0) > 0) &&
        !(mine.right.value_or(1) <= 0 && his.right.value_or(0) > 0)) {
        m.anew = false;
    }
}

std::uint32_t PartsToSay(const PartsMemory& m, std::string_view actor, const BrainState& theirs, const BrainState& ours) {
    if (m.back_since != 0 || m.anew) {
        return 0;
    }
    std::uint32_t parts = BrokenHere(actor, theirs, ours) & m.whole & ~m.known;
    for (const std::uint32_t arm : {CoopGanonParts::kLeftHand, CoopGanonParts::kRightHand}) {
        if (CoopGanonParts::HealedOf(m.healed, arm) != 0) parts &= ~arm;  // (raid: each hit was said, his owner counts them)
    }
    return parts;
}

void NotePartPut(PartsMemory& m, std::uint32_t key, std::int32_t value) {
    for (const std::uint32_t arm : {CoopGanonParts::kLeftHand, CoopGanonParts::kRightHand}) {
        if (key == KeyId(CoopGanonParts::LifeKeyOf(arm))) m.put[CoopGanonParts::IndexOf(arm)] = value;
    }
}

void PutExtra(BrainState& state, std::uint32_t key, std::int32_t value) {
    std::erase_if(state.values, [key](const BrainValue& v) { return v.key == key; });
    if (state.values.size() >= kMaxBrainValues) {
        return;  // (a full state: its own values come first)
    }
    const auto at = std::lower_bound(state.values.begin(), state.values.end(), key,
                                     [](const BrainValue& v, std::uint32_t k) { return v.key < k; });
    state.values.insert(at, {key, value});
}

BrainState PartsOut(const PartsMemory& m, BrainState mine) {
    namespace P = CoopGanonParts;
    const BrainValue* sequence = ValueOf(mine, KeyId("CurrentSequenceType"));
    const bool arms = sequence != nullptr && sequence->value == P::kArmSequence;
    const auto part_of = [](std::uint32_t key) -> std::uint32_t {
        if (key == KeyId("DungeonBossGanon_LeftHandWeakPointLife")) return P::kLeftHand;
        if (key == KeyId("DungeonBossGanon_RightHandWeakPointLife")) return P::kRightHand;
        if (key == KeyId("DungeonBossGanon_ThirdEyeWeakPointLife")) return P::kThirdEye;
        return 0;
    };
    for (BrainValue& v : mine.values) {
        const std::uint32_t part = part_of(v.key);
        if (arms && part != P::kThirdEye && (m.known & part) != 0 && v.value > 0) {
            v.value = 0;  // (our Enter filled it again: put back to 0 at the next Step)
        }
    }
    std::erase_if(mine.values, [&m, &part_of](const BrainValue& v) {
        const std::uint32_t part = part_of(v.key);
        return part != 0 && v.value <= 0 && ((m.whole | m.known) & part) == 0;
    });
    if (m.healed != 0) {
        PutExtra(mine, kHealedKey, static_cast<std::int32_t>(m.healed));
    }
    return mine;
}

std::string TestVarProblem(std::string_view actor, std::string_view key, std::int32_t value) {
    for (const Key& k : KeysOf(actor)) {
        if (k.name != key || (k.kind != Kind::s32 && k.kind != Kind::boolean)) {
            continue;
        }
        if (k.kind == Kind::boolean && value != 0 && value != 1) {
            return "a bool key takes 0 or 1";
        }
        return {};
    }
    return "not a carried blackboard key (kKeys) of that actor";
}

std::string Table::ForceVar(std::string_view name, std::string_view key, std::int32_t value, std::uint32_t frames) {
    if (std::string why = TestVarProblem(name, key, value); !why.empty()) {
        return why;
    }
    std::lock_guard lock(mutex_);
    for (auto& [actor, e] : entries_) {
        if (e.lock_only || e.member.role != Role::owner || e.member.name != name) {
            continue;
        }
        for (const Slot& s : e.slots) {
            if (s.key.name == key) {
                e.var = TestVar{s.key, value, std::clamp<std::uint32_t>(frames, 1, kTestVarMaxFrames)};
                return {};
            }
        }
    }
    return "no listed boss of that name that is ours";
}

std::optional<CoopPuppet::Call> Table::HoldVar(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                               std::uint64_t main_base) {
    TestVar& t = *e.var;
    const std::string head = "test bossvar " + e.member.name + " " + std::string(t.key.name) + " " +
                             std::to_string(t.value) + ": ";
    (void)FindBoard(guest, e);
    const auto slot = std::find_if(e.slots.begin(), e.slots.end(),
                                   [&t](const Slot& s) { return s.key.id == t.key.id && s.name_at != 0; });
    if (e.blackboard == 0 || slot == e.slots.end()) {
        Note(head + "not found in its blackboard: " + (t.written ? "hold ended" : "not written"));
        e.var.reset();
        return std::nullopt;
    }
    const std::optional<BrainState> now = ReadValues(guest, e);
    const BrainValue* have = now ? ValueOf(*now, t.key.id) : nullptr;
    const std::string reads = have != nullptr ? std::to_string(have->value) : std::string("not read");
    if (t.written) {
        // A "_Next..." key: say when the matching "_Now..." key takes the value.
        std::string now_name(t.key.name);
        if (const auto at = now_name.find("_Next"); !t.now_said && now && at != std::string::npos) {
            now_name.replace(at, 5, "_Now");
            const BrainValue* v = ValueOf(*now, KeyId(now_name));
            if (v != nullptr && v->value == t.value) {
                t.now_said = true;
                Note(head + now_name + " is " + std::to_string(v->value) + " (frame " +
                     std::to_string(frame_ - t.start) + " of the hold)");
            }
        }
        if (frame_ - t.start >= t.frames) {
            Note(head + "hold ended after " + std::to_string(frame_ - t.start) + " frames: reads " + reads);
            e.var.reset();
            return std::nullopt;
        }
    }
    if (block_ == 0 || t.wrote == frame_ || (t.written && have != nullptr && have->value == t.value)) {
        return std::nullopt;
    }
    std::array<std::uint8_t, addr::kValueBytes> block{};
    std::memcpy(block.data(), &t.value, sizeof t.value);
    if (!guest.Write(block_, block.data(), block.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + (t.key.kind == Kind::s32 ? addr::kSetS32 : addr::kSetBool);
    c.x[0] = e.blackboard;
    c.x[1] = slot->name_at;
    c.x[2] = block_;
    t.wrote = frame_;
    pending_ = Pending::var;
    pending_actor_ = actor;
    return c;
}

void Table::Note(std::string text) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(text));
    }
}

void Table::SetWaiting(std::vector<std::uint64_t> actors) {
    std::lock_guard lock(mutex_);
    waiting_ = std::move(actors);
}

void Table::Publish(std::span<const Member> members) {
    std::lock_guard lock(mutex_);
    std::map<std::uint64_t, Entry> next;
    for (const Member& m : members) {
        auto it = entries_.find(m.actor);
        bool owed = false;  // boss-prebattle-0153: the start step's calls, still open in an entry kept alone
        if (it != entries_.end() && it->second.lock_only) {
            owed = it->second.alone && it->second.member.name == m.name;
            entries_.erase(it);  // (fix-boss-takeover-edges-0145: kept past a session's end for a lock clear: none
            it = entries_.end(); //  of it carries into this listing)
        }
        const bool seen = it != entries_.end();
        Entry e = seen ? std::move(it->second) : Entry{};
        e.waits = std::find(waiting_.begin(), waiting_.end(), m.actor) != waiting_.end();
        if (!seen) {
            for (const Key& k : KeysOf(m.name)) {
                e.slots.push_back(Slot{k, 0, 0});
            }
            for (const Key& k : WatchKeysOf(m.name)) {
                e.watch.push_back(Slot{k, 0, 0});  // design-boss-sync-adult2 P0
            }
            for (const Key& k : ReadKeysOf(m.name)) {
                e.reads.push_back(Slot{k, 0, 0});  // design-boss-part-targets 6a
            }
            for (const Key& k : AskKeysOf(m.name)) {
                e.asks.push_back(Slot{k, 0, 0});  // design-boss-event-flag-0142 P0
            }
            for (const Key& k : MergeKeysOf(m.name)) {
                e.merges.push_back(Slot{k, 0, 0});  // fix-twinrova-merge-0144
            }
            for (const Key& k : LockKeysOf(m.name)) {
                e.locks.push_back(Slot{k, 0, 0});  // build-twinrova-sisters-idle-0144
            }
            for (const Key& k : SisterStateKeysOf(m.name)) {
                e.states.push_back(Slot{k, 0, 0});  // build-twinrova-idle-2-0144 B2
            }
            for (const Key& k : BlastKeysOf(m.name)) {
                e.blast.push_back(Slot{k, 0, 0});  // twinrova-blast-twice
            }
        } else if (e.member.role != m.role) {
            if (e.var) {
                Note("test bossvar " + e.member.name + ": hold ended: its owner changed");
                e.var.reset();
            }
            e.todo.clear();
            e.after.clear();
            e.cut = {};
            e.planned = false;
            e.mine.reset();
            e.read_mine.reset();  // 6a
            // (row 287: a put-back asked under the old role is not this one's: the new owner's game guards its own)
            e.back.reset();
            e.put_back = false;
            e.back_asked = false;
            e.copy_todo = false;  // (boss-copy-sync: a copy's put-back is not the new role's)
            e.differ.clear();
            e.left.clear();
            e.left_own.clear();
            e.cct_tries = 0;  // fix-owner-gohma-stuck-air-0152
            e.cct_differ_since = 0;
            e.cct_stuck_said = false;
            // Made ours: the old owner's last values go in before our brain decides (Step). Made a copy: the new
            // owner's come.
            // fix-gohma-retry-freeze-0152: never into a body that still waits for its fight (SetWaiting).
            const bool came = m.role == Role::owner && !e.in.values.empty();
            e.due = came && !e.waits && !m.keeps_own;
            e.start_open = m.role == Role::owner && WaitName(m.name).has_value();
            e.start_missing_since = 0;
            e.start_asked_at = 0;
            e.start_tries = 0;
            if (m.role == Role::owner) {
                ++counts_.made_ours;  // fix-528 phase 1
                if (e.due) {
                    ++counts_.made_ours_state;
                }
                Note(m.name + ": blackboard: ours now: " +
                     (e.due  ? "player " + std::to_string(e.member.owner) + "'s move state is put in first"
                      : came && m.keeps_own
                          ? std::string("its own AI already answers our hit: our own stays (fix-shield-nut-r3-0152)")
                      : came ? "it waits for its fight here: player " + std::to_string(e.member.owner) +
                                   "'s move state is another fight's, our own stays (fix-gohma-retry-freeze-0152)"
                             : std::string("no move state came from its old owner: our own stays")));
            }
        }
        if (owed && m.role == Role::owner) {
            e.start_open = true;  // (no change of role to open it: listed as ours at once)
        }
        e.member = m;
        next.emplace(m.actor, std::move(e));
    }
    // design-boss-sync-adult1 r8 (L4): a boss no longer listed (its fight is over): its copy put-backs' summary. (A
    // listed one's entry was moved into `next`.)
    for (auto& [actor, e] : entries_) {
        if (next.count(actor) == 0) {
            if (e.var) {
                Note("test bossvar " + e.member.name + ": hold ended: the boss is no longer listed");
                e.var.reset();
            }
            if (!e.lock_only) {
                SayCounts(e);
            }
            if ((e.clear_lock || !e.after.empty()) && !e.lock_only) {  // (kept once: the next session's first listing drops it)
                // fix-boss-takeover-edges-0145 (1): the session ended with a sister's lock clear still to make (her
                // re-choice as ours waits for it): kept for that one write.
                e.lock_only = true;
                next.emplace(actor, std::move(e));
            } else if (e.alone && members.empty()) {  // boss-prebattle-0153: EndSession's, kept while no session lists any
                e.lock_only = true;
                next.emplace(actor, std::move(e));
            }
        }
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
    // design-boss-sync-adult1 r9 (C): the owner's value of a watched key changed: the copy may not have chosen yet and
    // still hold the previous one; its next put-back is then a catch-up (Step). Not on the first sample (no previous).
    for (const std::uint32_t key : kCopyWatchKeys) {
        const BrainValue* was = ValueOf(e.in, key);
        const BrainValue* now = ValueOf(board, key);
        if (was == nullptr || now == nullptr) {
            continue;
        }
        const std::int32_t before = Compared(e.slots, key, was->value);
        if (before != Compared(e.slots, key, now->value)) {
            e.owner_prev[key] = before;
            e.catch_up_armed[key] = true;
        }
    }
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
        const bool changed = (boolean ? (want->value != 0 ? 1 : 0) : want->value) != v.value;  // (as CopyPlan asked it)
        if (changed && v.key == kCctMoveKey.id) {
            e.cct_tries = 0;  // (another state asked: its first refusal is noted, fix-owner-gohma-stuck-air-0152)
        }
        return changed;
    });
    if (e.member.role == Role::owner && !board.values.empty()) {
        if (e.waits) {
            // fix-gohma-retry-freeze-0152: our body still waits for its fight: that state is another fight's.
            if (!std::exchange(e.waits_said, true)) {
                Note(e.member.name + ": blackboard: its old owner's move state came after it was ours, but it waits "
                                     "for its fight here: another fight's, not put in (fix-gohma-retry-freeze-0152)");
            }
            return;
        }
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

bool Table::PartsJoin(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.member.role != Role::owner) {
        return false;
    }
    const Entry& e = it->second;
    return !e.due && e.mine && e.read_mine && TwoHandOrderOut(e.member.name, *e.mine, *e.read_mine);
}

std::optional<BrainState> Table::OwnerBoard(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.member.role != Role::owner) {
        return std::nullopt;
    }
    const Entry& e = it->second;
    if (!e.due) {
        if (e.mine && e.member.name == CoopGanonParts::kBody) {
            return PartsOut(e.parts, *e.mine);
        }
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

std::optional<std::uint32_t> WaitName(std::string_view boss) {
    if (boss == "Enemy_DungeonBoss_Gohma") {
        return KeyId("PreBattle");
    }
    return std::nullopt;
}

bool FightVerb(std::string_view boss, std::int32_t brain_verb) {
    return boss == "Enemy_DungeonBoss_Gohma" && (brain_verb == 12 || brain_verb == 15);
}

bool StillNamed(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name) {
    std::uint64_t at = 0;
    std::array<char, 64> text{};
    return name.size() < text.size() && guest.Read(actor + CoopPuppet::addr::kActorName, &at, sizeof at) && at != 0 &&
           guest.Read(at, text.data(), name.size() + 1) && text[name.size()] == '\0' &&
           std::string_view(text.data(), name.size()) == name;
}

std::optional<CoopPuppet::Call> Table::StartCall(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                                 std::uint64_t main_base) {
    const auto pointer = [&guest](std::uint64_t at) {
        std::uint64_t p = 0;
        return guest.Read(at, &p, sizeof p) && p != ~std::uint64_t{0} ? p : 0;
    };
    const auto name = WaitName(e.member.name);
    const std::uint64_t components = pointer(actor + addr::kActorComponents);
    const std::uint64_t bsa = components != 0 ? pointer(components + start::kComponentBsa) : 0;
    const std::uint64_t life = components != 0 ? pointer(components + start::kComponentLife) : 0;
    const std::uint64_t sender = components != 0 ? pointer(components + start::kComponentSender) : 0;
    std::int32_t verb = 0;
    if (!name || bsa == 0 || life == 0 || !guest.Read(bsa + start::kBrainVerb, &verb, sizeof verb) ||
        !FightVerb(e.member.name, verb)) {
        e.start_missing_since = 0;  // (she still waits: the start step is her own AI's here)
        return std::nullopt;
    }
    std::int32_t count = 0;
    std::uint32_t reasons = 0;
    if (!guest.Read(life + start::kNamesCount, &count, sizeof count) ||
        (sender != 0 && !guest.Read(sender + start::kSenderReasons, &reasons, sizeof reasons))) {
        return std::nullopt;
    }
    bool held = false;
    if (count == 1) {
        const std::uint64_t names = pointer(life + start::kNames);
        std::int32_t head = 0;
        std::int32_t room = 0;
        std::uint32_t first = 0;
        if (names == 0 || !guest.Read(life + start::kNamesHead, &head, sizeof head) ||
            !guest.Read(life + start::kNamesRoom, &room, sizeof room) || head < 0 || head >= room ||
            !guest.Read(names + 4 * static_cast<std::uint64_t>(head), &first, sizeof first)) {
            return std::nullopt;
        }
        held = first == *name;
    }
    const bool unseen = (reasons & 1u) != 0;
    if (!held && !unseen) {
        e.start_missing_since = 0;
        e.start_open = count > 1;  // (more names at once: looked at again when one is left)
        return std::nullopt;
    }
    if (e.start_missing_since == 0) {
        e.start_missing_since = frame_;
    }
    if (frame_ - e.start_missing_since < kCopyBackFrames ||
        (e.start_asked_at != 0 && frame_ - e.start_asked_at < kCctRetryFrames)) {
        return std::nullopt;
    }
    if (e.start_tries >= kStartTries) {
        Note(e.member.name + ": made ours in her fight: her start step's calls were not taken: given up "
                             "(boss-prebattle-0153)");
        e.start_open = false;
        return std::nullopt;
    }
    CoopPuppet::Call c;
    if (held) {
        if (!guest.Write(block_, &*name, sizeof *name)) {
            return std::nullopt;
        }
        e.start_asked_at = frame_;
        c.function = main_base + start::kSetInvincible;
        c.x[0] = life;
        c.x[1] = 0;
        c.x[2] = block_;
    } else {
        e.start_asked_at = frame_;
        c.function = main_base + start::kSetAttention;
        c.x[0] = sender;
        c.x[1] = 0;
        c.x[2] = 1;
    }
    ++e.start_tries;
    Note(e.member.name + ": made ours in her fight: her start step never ran here: " +
         (held ? "'PreBattle' invincibility taken out" : "lock-on put back") + " (boss-prebattle-0153)");
    pending_ = Pending::start;
    pending_actor_ = actor;
    return c;
}

std::uint64_t Table::TargetPosAt(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t slot_index) {
    std::uint64_t components = 0;
    std::uint64_t target = 0;
    if (!guest.Read(actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        components == ~std::uint64_t{0} ||
        !guest.Read(components + addr::kComponentTarget, &target, sizeof target) || target == 0 ||
        target == ~std::uint64_t{0}) {
        return 0;
    }
    if (slot_index >= addr::kTargetSlotCount) {
        return 0;
    }
    const std::uint64_t slot = target + addr::kTargetSlots + slot_index * addr::kTargetSlotSize;
    std::uint32_t flags = 0;
    if (!guest.Read(slot + addr::kTargetSlotFlags, &flags, sizeof flags) || (flags & addr::kTargetHasPos) == 0) {
        return 0;  // (no place set in it: nothing to send, and nothing of ours to replace)
    }
    return slot + addr::kTargetSlotPos;
}

void Table::Aim(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e) {
    for (const AimSlot& row : kAimSlots) {
        if (row.actor != e.member.name) {
            continue;
        }
        std::array<std::int32_t, 3> want{};
        bool all = true;
        for (std::size_t i = 0; i < want.size(); ++i) {
            const BrainValue* v = ValueOf(e.in, row.keys[i]);
            all = all && v != nullptr;
            want[i] = v != nullptr ? v->value : 0;
        }
        if (!all) {
            continue;  // (the owner's slot holds no place: nothing to aim at)
        }
        const std::uint64_t at = TargetPosAt(guest, actor, row.slot);
        std::array<std::int32_t, 3> have{};
        const bool placed = at != 0 && guest.Read(at, have.data(), sizeof have);
        // N1/N2 proof: one line per new place of the owner's (each aim it sets), with what our slot held then.
        const auto said = e.aim_said.find(row.slot);
        const bool fresh = said == e.aim_said.end() || said->second != want;
        const char* outcome = nullptr;
        if (!placed) {
            counts_.aims_unplaced += fresh ? 1 : 0;
            outcome = "ours: no place: not written (it aims as its own)";
        } else if (have == want) {
            outcome = "ours: the same";
        } else if (guest.Write(at, want.data(), sizeof want)) {
            ++counts_.aims;
            outcome = "written";
        } else {
            ++counts_.refused;
            outcome = "write failed";
        }
        if (fresh) {
            e.aim_said[row.slot] = want;
            if (e.aim_notes < 120 || e.aim_notes % 50 == 0) {
                const auto f = [](std::int32_t bits) { return static_cast<double>(std::bit_cast<float>(bits)); };
                char text[256];
                std::snprintf(text, sizeof text,
                              ": aim slot %u: owner (%.1f, %.1f, %.1f), ours before (%.1f, %.1f, %.1f): %s", row.slot,
                              f(want[0]), f(want[1]), f(want[2]), placed ? f(have[0]) : 0.0, placed ? f(have[1]) : 0.0,
                              placed ? f(have[2]) : 0.0, outcome);
                Note(e.member.name + text);
            }
            ++e.aim_notes;
        }
    }
}

std::optional<bool> ActorBool(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view key) {
    std::uint64_t components = 0;
    std::uint64_t holder = 0;
    std::uint64_t blackboard = 0;
    std::int32_t names = 0;
    std::int32_t values = 0;
    std::uint64_t names_at = 0;
    std::uint64_t values_at = 0;
    if (!guest.Read(actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        !guest.Read(components, &holder, sizeof holder) || holder == 0 ||
        !guest.Read(holder + addr::kHolderBlackboard, &blackboard, sizeof blackboard) || blackboard == 0 ||
        blackboard == ~std::uint64_t{0} ||
        !guest.Read(blackboard + addr::kBoolNameCount, &names, sizeof names) ||
        !guest.Read(blackboard + addr::kBoolNames, &names_at, sizeof names_at) ||
        !guest.Read(blackboard + addr::kBoolValueCount, &values, sizeof values) ||
        !guest.Read(blackboard + addr::kBoolValues, &values_at, sizeof values_at) || names <= 0 ||
        names > addr::kMaxNames || names_at == 0 || values_at == 0) {
        return std::nullopt;
    }
    std::vector<std::uint64_t> at(static_cast<std::size_t>(names));
    if (!guest.Read(names_at, at.data(), at.size() * sizeof(std::uint64_t))) {
        return std::nullopt;
    }
    std::string text(key.size() + 1, '\1');  // (the name and its end)
    for (std::size_t i = 0; i < at.size() && static_cast<std::int64_t>(i) < values; ++i) {
        if (at[i] != 0 && guest.Read(at[i], text.data(), text.size()) && text.back() == '\0' &&
            std::memcmp(text.data(), key.data(), key.size()) == 0) {
            std::uint8_t value = 0;
            if (!guest.Read(values_at + i, &value, sizeof value)) {
                return std::nullopt;
            }
            return value != 0;
        }
    }
    return std::nullopt;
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
    for (Slot& s : e.watch) {
        s.name_at = 0;
    }
    for (Slot& s : e.reads) {
        s.name_at = 0;
    }
    for (Slot& s : e.asks) {
        s.name_at = 0;
    }
    for (Slot& s : e.merges) {
        s.name_at = 0;
    }
    for (Slot& s : e.locks) {
        s.name_at = 0;
    }
    for (Slot& s : e.states) {
        s.name_at = 0;
    }
    for (Slot& s : e.blast) {
        s.name_at = 0;
    }
    e.blast_asked = false;  // (another body's store)
    e.blast_read = false;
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
        for (std::vector<Slot>* list : {&e.slots, &e.watch, &e.reads, &e.asks, &e.merges, &e.locks,
                                        &e.states, &e.blast}) {  // (adult2 P0: watched; 6a: read; asks; merge; lock; ...)
            for (Slot& s : *list) {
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
    }
    return found();
}

std::optional<BrainState> Table::ReadValues(CoopPuppet::Guest& guest, const Entry& e) {
    return ReadValues(guest, e, e.slots);
}

std::optional<BrainState> Table::ReadValues(CoopPuppet::Guest& guest, const Entry& e, std::span<const Slot> slots) {
    std::uint64_t s32_at = 0;
    std::uint64_t bool_at = 0;
    if (e.blackboard != 0 && (!guest.Read(e.blackboard + addr::kS32Values, &s32_at, sizeof s32_at) ||
                              !guest.Read(e.blackboard + addr::kBoolValues, &bool_at, sizeof bool_at))) {
        return std::nullopt;
    }
    BrainState out;
    for (const Slot& s : slots) {
        if (s.key.kind == Kind::cct_move) {
            if (const auto move = MoveOf(guest, e.member.actor)) {
                out.values.push_back({s.key.id, *move});  // row 287
            }
            continue;
        }
        if (IsTarget(s.key.kind)) {
            // Row 361 / SH2: one axis of the place in its row's Target slot (kAimSlots), as float bits.
            const auto aim = AimAxisOf(e.member.name, s.key.id);
            const std::uint64_t at = aim ? TargetPosAt(guest, e.member.actor, aim->slot) : 0;
            std::int32_t bits = 0;
            if (at != 0 && guest.Read(at + aim->axis * sizeof bits, &bits, sizeof bits)) {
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
        // fix-boss-takeover-edges-0145 (1): one kept past the session's end for its lock clear goes once it is made.
        std::erase_if(entries_, [](const auto& listed) { return listed.second.lock_only && !listed.second.clear_lock &&
                                                                 listed.second.after.empty() && !listed.second.alone; });
        GateCopies();  // design-boss-rally-0151 P-B: the copies whose own CCT asks are refused this frame
        for (auto& [actor, e] : entries_) {
            SpendBlast(guest, e);  // twinrova-blast-twice: after the Life step that made the hit, before the next one
            FollowGuards(guest, e);  // fix-boss-guards-follow-owner-0152: before the AI's own tick reads them
            AskOf(guest, e);  // design-boss-event-flag-0142 P0: one bool per boss with an ask key
            LockOf(guest, e);  // build-twinrova-sisters-idle-0144: one bool per sister
        }
        if (fight_every_.Due(clock_())) {
            for (auto& [actor, e] : entries_) {
                if (!e.lock_only) {
                    FightLineOf(guest, e);
                }
            }
        }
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
                if (e.copy_todo && asked.key == kCctMoveKey.id) {
                    // fix-gohma-walls-0144: a copy's body put in its owner's move state (her surface: ceiling, climb,
                    // ground), by the game's own change.
                    const bool in = have != nullptr && have->value == asked.value;
                    const std::uint32_t tries = in ? std::exchange(e.cct_tries, 0) + 1 : ++e.cct_tries;  // (this one in)
                    if (in) {
                        ++counts_.copy_back;
                        ++counts_.moves;
                        ++e.back_by_key[asked.key];
                        ++counts_.per_key[asked.key].back;
                        ++e.key_counts[asked.key].back;
                    } else {
                        ++counts_.copy_refused;
                        ++counts_.per_key[asked.key].refused;
                        ++e.key_counts[asked.key].refused;
                        // (asked again once the owner's state changes, Receive, or kCctRetryFrames on: Step)
                        e.left.push_back(asked);
                        e.cct_left_at = frame_;
                        if (have != nullptr) {
                            e.left_own[asked.key] = have->value;
                        }
                    }
                    // fix-owner-gohma-stuck-air-0152: every taken put, a refusal's first and kCctRetrySaid-th try
                    // (asked again every kCctRetryFrames), with the game's own result word.
                    if (in || tries == 1 || tries == kCctRetrySaid) {
                        std::uint32_t word = 0;
                        const bool read = block_ != 0 && guest.Read(block_ + addr::kNodeAt +
                                                                        CoopMoveState::block::kResult,
                                                                    &word, sizeof word);
                        Note(e.member.name + ": a copy: CCT move state " +
                             (e.copy_own.count(asked.key) != 0 ? std::to_string(e.copy_own[asked.key])
                                                               : std::string("?")) +
                             " -> its owner's " + std::to_string(asked.value) + ": " + (in ? "in" : "NOT in") +
                             (in ? (tries > 1 ? " at try " + std::to_string(tries) : std::string())
                                 : " (try " + std::to_string(tries) + ", asked again every " +
                                       std::to_string(kCctRetryFrames) + " frames; result " +
                                       (read ? Hex(word) : std::string("not read")) +
                                       (read && !CoopMoveState::Done(word) ? ", not done" : "") +
                                       ", body now " + (have != nullptr ? std::to_string(have->value) : std::string("?")) +
                                       ")") +
                             " (fix-gohma-walls-0144)");
                    }
                    e.differ.erase(asked.key);
                } else if (e.copy_todo) {
                    // boss-copy-sync: a copy's own write put back to its owner's value.
                    const auto own_at = e.copy_own.find(asked.key);
                    const std::optional<std::int32_t> own =
                        own_at != e.copy_own.end() ? std::optional(own_at->second) : std::nullopt;
                    // design-boss-sync-adult1 r7 (L2): a watched key's note, with its values (a put-back's numbered).
                    const auto watched = [&](const std::string& number) {
                        return e.member.name + ": blackboard: a copy: watched key " + KeyText(e.slots, asked.key) +
                               number + " own " + (own ? std::to_string(*own) : std::string("?")) + " -> owner's " +
                               std::to_string(asked.value) + " (frame " + std::to_string(frame_) + ")";
                    };
                    if (have != nullptr && have->value == asked.value) {
                        ++counts_.copy_back;
                        ++e.back_by_key[asked.key];  // (design-boss-sync-adult2 P0: its fight line)
                        ++counts_.per_key[asked.key].back;
                        ++e.key_counts[asked.key].back;
                        if (CopyWatched(asked.key)) {
                            // design-boss-sync-adult1 r8 (L3) + r9 (C): the lag test first (the second half of a
                            // lag pair also holds the owner's previous value: our own put-back), then a catch-up.
                            Entry::CopyWatch w{++e.watch_n, own.value_or(0), asked.value, frame_, false};
                            std::string tail;
                            const auto last = e.last_watch.find(asked.key);
                            const auto prev = e.owner_prev.find(asked.key);
                            if (own && last != e.last_watch.end() && !last->second.paired &&
                                frame_ - last->second.frame <= kCopyLagFrames && *own == last->second.owner &&
                                asked.value == last->second.own) {
                                last->second.paired = true;
                                w.paired = true;
                                ++counts_.per_key[asked.key].lag;
                                ++e.key_counts[asked.key].lag;
                                tail = " (lag: cancels #" + std::to_string(last->second.n) + " at frame " +
                                       std::to_string(last->second.frame) + ")";
                            } else if (own && e.catch_up_armed[asked.key] && prev != e.owner_prev.end() &&
                                       *own == prev->second) {
                                w.paired = true;
                                ++counts_.per_key[asked.key].catch_up;
                                ++e.key_counts[asked.key].catch_up;
                                tail = " (catch-up: the copy had not chosen yet; owner's previous " +
                                       std::to_string(prev->second) + ")";
                            }
                            e.catch_up_armed[asked.key] = false;  // (only the first put-back after a change)
                            e.last_watch[asked.key] = w;
                            Note(watched(" #" + std::to_string(w.n)) + tail);
                        } else if (e.copy_said.insert(asked.key).second) {
                            Note(e.member.name + ": blackboard: a copy: its own AI's write of key " +
                                 KeyText(e.slots, asked.key) +
                                 " put back to its owner's value (a copy runs on its owner's move state)");
                        }
                    } else {
                        ++counts_.copy_refused;
                        ++counts_.per_key[asked.key].refused;
                        ++e.key_counts[asked.key].refused;
                        // (a refusal wrote nothing: a catch-up stays armed for the next try)
                        if (CopyWatched(asked.key)) {
                            Note(watched("") + ": left alone, a locked key");
                        } else if (e.refused_said.insert(asked.key).second) {
                            Note(e.member.name + ": blackboard: a copy: its own AI's write of key " +
                                 KeyText(e.slots, asked.key) + " left alone: a locked key");
                        }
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
        case Pending::ask:
            // design-boss-event-flag-0142 P1: ForceAsk's write; its effect shows as a rise (AskOf) next frame.
            if (const auto it = entries_.find(pending_actor_); it != entries_.end()) {
                const std::optional<BrainState> now = ReadValues(guest, it->second, it->second.asks);
                const BrainValue* v = now && !it->second.asks.empty() ? ValueOf(*now, it->second.asks.front().key.id)
                                                                     : nullptr;
                Note(it->second.member.name + ": boss ask: IsRequestEvent set by us: now " +
                     (v != nullptr ? std::to_string(v->value) : std::string("not read")));
            }
            break;
        case Pending::merge:
            // fix-twinrova-merge-0144 P1: ForceMerge's write; the merge ask shows as the game's own request.
            if (const auto it = entries_.find(pending_actor_); it != entries_.end()) {
                const std::optional<BrainState> now = ReadValues(guest, it->second, it->second.merges);
                const BrainValue* v = now && !it->second.merges.empty()
                                          ? ValueOf(*now, it->second.merges.front().key.id)
                                          : nullptr;
                Note(it->second.member.name + ": boss merge: DungeonBossKotake_IsDamagedDie set by us: now " +
                     (v != nullptr ? std::to_string(v->value) : std::string("not read")));
            }
            break;
        case Pending::lock:
            // build-twinrova-sisters-idle-0144: ClearLock's write.
            if (const auto it = entries_.find(pending_actor_); it != entries_.end()) {
                it->second.clear_lock = false;
                LockOf(guest, it->second);
                const std::optional<bool> now = it->second.lock_last;
                Note(it->second.member.name + ": blackboard: IsStateChangeLockedByAnime was 1, cleared by us: now " +
                     (now ? std::to_string(*now ? 1 : 0) : std::string("not read")));
            }
            break;
        case Pending::after:
            // fix-king-dodongo-roll-hits-0152: PutAfter's write (one try: a locked key is the game's own rule).
            if (const auto it = entries_.find(pending_actor_); it != entries_.end() && !it->second.after.empty()) {
                const BrainValue asked = it->second.after.front();
                it->second.after.erase(it->second.after.begin());
                const std::optional<BrainState> now = ReadValues(guest, it->second);
                const BrainValue* v = now ? ValueOf(*now, asked.key) : nullptr;
                Note(it->second.member.name + ": blackboard: made ours: key " + KeyText(it->second.slots, asked.key) +
                     " set to " + std::to_string(asked.value) + ": now " +
                     (v != nullptr ? std::to_string(v->value) : std::string("not read")));
            }
            break;
        case Pending::var:
            // ForceVar's write: the first one is noted with what the key reads now.
            if (const auto it = entries_.find(pending_actor_); it != entries_.end() && it->second.var) {
                TestVar& t = *it->second.var;
                if (!t.written) {
                    t.written = true;
                    t.start = frame_;
                    const std::optional<BrainState> now = ReadValues(guest, it->second);
                    const BrainValue* v = now ? ValueOf(*now, t.key.id) : nullptr;
                    Note("test bossvar " + it->second.member.name + " " + std::string(t.key.name) + " " +
                         std::to_string(t.value) + ": written, held " + std::to_string(t.frames) + " frames: reads " +
                         (v != nullptr ? std::to_string(v->value) : std::string("not read")));
                }
            }
            break;
        case Pending::start:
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
            return listed.second.slots.size() > 1 || listed.second.force_ask || listed.second.force_merge ||
                   listed.second.clear_lock || !listed.second.after.empty() || listed.second.var.has_value() ||
                   MoveOf(guest, listed.first).has_value();
        })) {
        // Made while the boss is still a copy, so the values go in the frame it is made ours.
        CoopPuppet::Call c;
        c.function = main_base + addr::kMalloc;
        c.x[0] = addr::kBlockSize;
        allocating_ = true;
        pending_ = Pending::malloc;
        return c;
    }
    // design-boss-event-flag-0142 P1: a forced ask first (one bool through the game's own setter, as a put-back's).
    if (block_ != 0) {
        for (auto& [actor, e] : entries_) {
            if (!std::exchange(e.force_ask, false) || e.lock_only) continue;
            (void)FindBoard(guest, e);
            if (e.blackboard == 0 || e.asks.empty() || e.asks.front().name_at == 0) {
                Note(e.member.name + ": boss ask: IsRequestEvent not found: not set");
                continue;
            }
            std::array<std::uint8_t, addr::kValueBytes> block{};
            block[0] = 1;
            if (!guest.Write(block_, block.data(), block.size())) {
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = main_base + addr::kSetBool;
            c.x[0] = e.blackboard;
            c.x[1] = e.asks.front().name_at;
            c.x[2] = block_;
            pending_ = Pending::ask;
            pending_actor_ = actor;
            return c;
        }
        // fix-twinrova-merge-0144 P1: a forced merge flag the same way (its key looked up again: a sister whose brain
        // is gone or loading, or has no such key, is not set; one note).
        for (auto& [actor, e] : entries_) {
            if (!std::exchange(e.force_merge, false) || e.lock_only) continue;
            (void)FindBoard(guest, e);
            if (e.blackboard == 0 || e.merges.empty() || e.merges.front().name_at == 0) {
                Note(e.member.name + ": boss merge: DungeonBossKotake_IsDamagedDie not found: not set");
                continue;
            }
            std::array<std::uint8_t, addr::kValueBytes> block{};
            block[0] = 1;
            if (!guest.Write(block_, block.data(), block.size())) {
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = main_base + addr::kSetBool;
            c.x[0] = e.blackboard;
            c.x[1] = e.merges.front().name_at;
            c.x[2] = block_;
            pending_ = Pending::merge;
            pending_actor_ = actor;
            return c;
        }
        // build-twinrova-sisters-idle-0144: a sister's lock flag cleared the same way. Asked again next frame when this
        // frame could not make the call.
        for (auto& [actor, e] : entries_) {
            if (!e.clear_lock) continue;
            LockOf(guest, e);
            if (!e.lock_last || !*e.lock_last) {
                e.clear_lock = false;
                Note(e.member.name + ": blackboard: IsStateChangeLockedByAnime " +
                     (e.lock_last ? "is 0: nothing to clear" : "not found: not cleared"));
                continue;
            }
            std::array<std::uint8_t, addr::kValueBytes> block{};
            if (!guest.Write(block_, block.data(), block.size())) {
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = main_base + addr::kSetBool;
            c.x[0] = e.blackboard;
            c.x[1] = e.locks.front().name_at;
            c.x[2] = block_;
            pending_ = Pending::lock;
            pending_actor_ = actor;
            return c;
        }
        // fix-king-dodongo-roll-hits-0152: PutAfter's values, through the same setters (a target place is written into its
        // slot, as a hand-over's). After the hand-over's own plan; a guard's rest before it (no guard is in that plan): it is in
        // before the boss table starts a move of ours in this same frame, whose own write (a hand's shield, once) stays.
        for (auto& [actor, e] : entries_) {
            const bool cut = e.cut[0] > 0 || e.cut[1] > 0;
            if (e.after.empty() && !cut) continue;
            (void)FindBoard(guest, e);
            const std::optional<BrainState> now = ReadValues(guest, e);
            if (now && e.member.name == CoopGanonParts::kBody) {
                PutCuts(e, *now);
            }
            while (!e.after.empty()) {
                const BrainValue v = e.after.front();
                if (e.due && HandedOver(v.key)) break;
                const auto slot = std::find_if(e.slots.begin(), e.slots.end(),
                                               [&v](const Slot& s) { return s.key.id == v.key; });
                const BrainValue* have = now ? ValueOf(*now, v.key) : nullptr;
                if (slot == e.slots.end() || have == nullptr || have->value == v.value) {
                    e.after.erase(e.after.begin());  // (gone, or in already)
                    continue;
                }
                if (IsTarget(slot->key.kind)) {
                    const auto aim = AimAxisOf(e.member.name, v.key);
                    const std::uint64_t at = aim ? TargetPosAt(guest, actor, aim->slot) : 0;
                    if (at != 0) {
                        (void)guest.Write(at + aim->axis * sizeof v.value, &v.value, sizeof v.value);
                    }
                    e.after.erase(e.after.begin());
                    continue;
                }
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
                NotePartPut(e.parts, v.key, v.value);
                pending_ = Pending::after;
                pending_actor_ = actor;
                return c;
            }
        }
    }
    for (auto& [actor, e] : entries_) {
        if (!e.var || e.lock_only) continue;
        if (auto call = HoldVar(guest, actor, e, main_base)) return call;
    }
    for (auto& [actor, e] : entries_) {
        if (e.lock_only) {  // (fix-boss-takeover-edges-0145: its lock clear only, above)
            if (e.alone && !StillNamed(guest, actor, e.member.name)) {
                e.alone = false;  // boss-prebattle-0153: no session walks the actors now: her body may be gone (a load)
            }
            if (e.alone && block_ != 0) {  // boss-prebattle-0153: and her start step's calls
                if (auto call = StartCall(guest, actor, e, main_base)) {
                    return call;
                }
                e.alone = e.start_open;
            }
            continue;
        }
        WatchParts(guest, e);
        if (e.member.role != Role::owner) {
            // boss-copy-sync (rows 222, 286, 287): a copy runs on its owner's move state. Its own AI's writes are put
            // back to the owner's newest values (CopyPlan), except while it runs its own changes (runs_own) or
            // before any value of the owner's came.
            if (e.in.values.empty() || e.member.runs_own) {
                e.todo.clear();
                e.copy_todo = false;
                e.differ.clear();
                e.broke = 0;
                continue;
            }
            if (!Find(guest, e)) {
                continue;
            }
            Aim(guest, actor, e);  // SH2: no call, before the put-back's
            if (e.todo.empty()) {
                const std::optional<BrainState> ours = ReadValues(guest, e);
                if (!ours) {
                    continue;
                }
                // fix-ganon-tail-arm-phase-0153 r2: a second half that still waits here takes nothing of a fight that may
                // be the last one (SetWaiting): its one-way rows would not come back.
                const bool parts_wait = e.waits && e.member.name == CoopGanonParts::kBody;
                std::vector<Key> keys;
                for (const Slot& s : e.slots) {
                    if (!parts_wait || s.key.kind == Kind::cct_move) {
                        keys.push_back(s.key);
                    }
                }
                // review-b213-2: a refused key whose own value changed since (a write of the game's: its lock may have
                // ended) is asked again; the owner's value may never change.
                std::erase_if(e.left, [this, &e, &ours](const BrainValue& v) {
                    const auto then = e.left_own.find(v.key);
                    const BrainValue* now = ValueOf(*ours, v.key);
                    // fix-owner-gohma-stuck-air-0152: a CCT move state put not taken is asked again after a while
                    // (the copy's own state never changes by itself: it would wait for its owner's next state).
                    return then == e.left_own.end() || now == nullptr || now->value != then->second ||
                           (v.key == kCctMoveKey.id && frame_ - e.cct_left_at >= kCctRetryFrames);
                });
                CctStuckWatch(e, *ours);
                std::erase_if(e.left_own, [&e](const auto& kv) {
                    return std::none_of(e.left.begin(), e.left.end(),
                                        [&kv](const BrainValue& v) { return v.key == kv.first; });
                });
                e.todo = CopyPlan(keys, e.in, *ours, e.differ, frame_, CoopMoveState::CopyFollowsOwner(e.member.name),
                                  e.parts.anew);
                std::erase_if(e.todo, [&e](const BrainValue& v) {
                    return std::find(e.left.begin(), e.left.end(), v) != e.left.end();
                });
                // design-boss-sync-adult1 r8 (L3): a watched key's own value as planned, for its note. Review r9
                // CHANGES 1: a catch-up needs the copy to have held the owner's previous value ever since the owner's
                // change; a plan that reads anything else (the owner's new value: no put-back; or another) disarms it.
                for (const std::uint32_t key : kCopyWatchKeys) {
                    const BrainValue* mine = ValueOf(*ours, key);
                    if (mine == nullptr) {
                        continue;
                    }
                    const std::int32_t value = Compared(e.slots, key, mine->value);
                    if (const auto armed = e.catch_up_armed.find(key); armed != e.catch_up_armed.end() && armed->second) {
                        const auto prev = e.owner_prev.find(key);
                        armed->second = prev != e.owner_prev.end() && prev->second == value;
                    }
                    if (std::any_of(e.todo.begin(), e.todo.end(), [key](const BrainValue& v) { return v.key == key; })) {
                        e.copy_own[key] = value;
                    }
                }
                if (const BrainValue* own = ValueOf(*ours, kCctMoveKey.id);
                    own != nullptr && std::any_of(e.todo.begin(), e.todo.end(),
                                                  [](const BrainValue& v) { return v.key == kCctMoveKey.id; })) {
                    e.copy_own[kCctMoveKey.id] = own->value;  // (fix-gohma-walls-0144: its note's own state)
                }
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
                e.todo = Plan(keys, e.in, *ours, std::exchange(e.parts.anew, false));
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
                const auto aim = AimAxisOf(e.member.name, key->id);
                const std::uint64_t at = aim ? TargetPosAt(guest, actor, aim->slot) : 0;
                if (at != 0 && guest.Write(at + aim->axis * sizeof v->value, &v->value, sizeof v->value)) {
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
                NotePartPut(e.parts, v.key, v.value);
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
        if (e.start_open && block_ != 0 && !e.member.runs_own) {  // boss-prebattle-0153
            if (auto call = StartCall(guest, actor, e, main_base)) {
                return call;
            }
        }
        e.mine = ReadValues(guest, e);
        e.read_mine = e.reads.empty() ? std::nullopt : ReadValues(guest, e, e.reads);  // 6a
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Table::SetCall(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                               std::uint64_t main_base) {
    const BrainValue v = e.todo.front();
    if (v.key == kCctMoveKey.id) {
        // fix-gohma-walls-0144: a copy's move state, through the game's own change with a node block of ours (as a
        // hand-over's, row 287).
        const std::uint64_t node = block_ + addr::kNodeAt;
        const auto bytes = CoopMoveState::Block(node, actor, static_cast<std::uint32_t>(v.value));
        if (!bytes || !guest.Write(node, bytes->data(), bytes->size())) {
            e.todo.erase(e.todo.begin());
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main_base + CoopMoveState::kChangeExecute;
        c.x[0] = node;
        pending_ = Pending::set;
        pending_actor_ = actor;
        return c;
    }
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
    NotePartPut(e.parts, v.key, v.value);
    pending_ = Pending::set;
    pending_actor_ = actor;
    return c;
}

void Table::SayCounts(const Entry& e) {
    for (const auto& [key, c] : e.key_counts) {
        if (c.back == 0 && c.refused == 0) {
            continue;
        }
        std::string line = e.member.name + ": copy key " + KeyText(e.slots, key) + ": " + std::to_string(c.back) +
                           " put back";
        if (CopyWatched(key)) {
            // design-boss-sync-adult1 r9 pass rule: U = N - 2L - C (a note unpaired when this is taken stays in U).
            const auto u = static_cast<long long>(c.back) - 2 * static_cast<long long>(c.lag) -
                           static_cast<long long>(c.catch_up);
            line += ", " + std::to_string(c.lag) + " lag pairs, " + std::to_string(c.catch_up) + " catch-ups, " +
                    std::to_string(u) + " uncancelled";
        }
        Note(line + ", " + std::to_string(c.refused) + " refused");
    }
}

void Table::DropGame() {
    for (const auto& [actor, e] : entries_) {
        SayCounts(e);  // (design-boss-sync-adult1 r8 L4)
    }
    entries_.clear();
    GateCopies();  // (design-boss-rally-0151 P-B: none gated; each copy's refused total said)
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
    fight_lines_.clear();
    fight_every_.Reset();
}

Counts Table::GetCounts() const {
    std::lock_guard lock(mutex_);
    return counts_;
}

std::vector<std::string> Table::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

std::vector<std::string> Table::TakeFightLines() {
    std::lock_guard lock(mutex_);
    return std::exchange(fight_lines_, {});
}

// fix-owner-gohma-stuck-air-0152: a copy's body in another CCT move state than its owner's newest (one the game has a
// slot for) kCctStuckFrames on end is noted once per stretch, with why no put took it there (refused: its tries; none
// asked). The line a player's log needs to show a copy held on its old surface (Gohma in the air at her fight start).
void Table::CctStuckWatch(Entry& e, const BrainState& ours) {
    const BrainValue* want = ValueOf(e.in, kCctMoveKey.id);
    const BrainValue* have = ValueOf(ours, kCctMoveKey.id);
    if (want == nullptr || have == nullptr || want->value < 0 || want->value >= 3 || have->value == want->value ||
        !CoopMoveState::CopyFollowsOwner(e.member.name)) {
        e.cct_differ_since = 0;
        e.cct_stuck_said = false;
        e.cct_tries = 0;  // (in step without a put of ours: the next refusal is a first try, noted)
        return;
    }
    if (e.cct_differ_since == 0) {
        e.cct_differ_since = frame_;
        return;
    }
    if (e.cct_stuck_said || frame_ - e.cct_differ_since < kCctStuckFrames) {
        return;
    }
    e.cct_stuck_said = true;
    Note(e.member.name + ": a copy: its body in CCT move state " + std::to_string(have->value) + ", its owner's " +
         std::to_string(want->value) + ", for " + std::to_string(frame_ - e.cct_differ_since) + " frames (" +
         (e.cct_tries != 0 ? "puts not taken: " + std::to_string(e.cct_tries) : std::string("no put taken yet")) +
         ") (fix-owner-gohma-stuck-air-0152)");
}

// design-boss-rally-0151 P-B (coop_cct_gate.h): the boss and part copies that follow their owner's CCT move state
// (CopyFollowsOwner), not running their own changes, with an owner's state come: their own asks of the game's change for
// another state are refused from now on. Our put (CopyPlan) is then asked when the owner's state changes (one not taken:
// every kCctRetryFrames): the copy's own knock-down no longer flips it back every frame. Notes: a copy's first refusal
// (its own ask and its owner's state: the N2 check of the design), and its total when it leaves the table (the fight's end,
// made ours, gone).
void Table::GateCopies() {
    std::vector<CoopCctGate::Entry> gated;
    for (const auto& [actor, e] : entries_) {
        if (e.lock_only || e.member.role == Role::owner || e.member.runs_own ||
            !CoopMoveState::CopyFollowsOwner(e.member.name)) {
            continue;
        }
        const BrainValue* v = ValueOf(e.in, kCctMoveKey.id);
        if (v == nullptr || v->value < 0 || v->value >= 3) {
            continue;
        }
        gated.push_back({actor, static_cast<std::uint32_t>(v->value)});
    }
    CoopCctGate::Table& gate = CoopCctGate::TheTable();
    if (gated.empty() && gate.Count() == 0 && cct_refused_.empty()) {
        return;
    }
    gate.Update(gated);
    const std::vector<CoopCctGate::Refused> counts = gate.Counts();
    for (const CoopCctGate::Refused& r : counts) {
        CctRefused& was = cct_refused_[r.actor];
        if (const auto it = entries_.find(r.actor); it != entries_.end()) {
            was.name = it->second.member.name;
            if (const BrainValue* v = ValueOf(it->second.in, kCctMoveKey.id)) {
                was.owners = v->value;
            }
        }
        if (was.count == 0 && r.count != 0) {
            Note("boss copy CCT: " + was.name + ": its own ask for move state " + std::to_string(r.last) +
                 " refused (its owner's " + std::to_string(was.owners) +
                 "): one writer, the body stays in its owner's state (design-boss-rally-0151 P-B)");
        }
        was.count = r.count;
    }
    for (auto it = cct_refused_.begin(); it != cct_refused_.end();) {
        const bool here = std::any_of(counts.begin(), counts.end(),
                                      [&it](const CoopCctGate::Refused& r) { return r.actor == it->first; });
        if (here) {
            ++it;
            continue;
        }
        if (it->second.count != 0) {
            Note("boss copy CCT: " + it->second.name + ": own asks refused " + std::to_string(it->second.count) +
                 " while a copy (design-boss-rally-0151 P-B)");
        }
        it = cct_refused_.erase(it);
    }
}

void Table::FightLineOf(CoopPuppet::Guest& guest, Entry& e) {
    (void)FindBoard(guest, e);
    const auto found = [](const std::vector<Slot>& slots) {
        return std::any_of(slots.begin(), slots.end(), [](const Slot& s) { return s.name_at != 0; });
    };
    if (e.blackboard == 0 || (!found(e.slots) && !found(e.watch))) {
        return;  // (an actor of the walk with no row and no watched key: no line)
    }
    const std::optional<BrainState> values = ReadValues(guest, e);
    const std::optional<BrainState> watched = ReadValues(guest, e, e.watch);
    if (!values || !watched || fight_lines_.size() >= 64) {
        return;
    }
    std::vector<Key> keys;
    std::vector<Key> watch;
    for (const Slot& s : e.slots) {
        keys.push_back(s.key);
    }
    for (const Slot& s : e.watch) {
        watch.push_back(s.key);
    }
    fight_lines_.push_back(FightLine(e.member, keys, *values, watch, *watched, e.back_by_key));
}

std::vector<AskChange> Table::TakeAskRises() {
    std::lock_guard lock(mutex_);
    return std::exchange(ask_changes_, {});
}

void Table::AskOf(CoopPuppet::Guest& guest, Entry& e) {
    if (e.asks.empty()) {
        return;
    }
    (void)FindBoard(guest, e);
    if (e.blackboard == 0 || e.asks.front().name_at == 0) {
        return;
    }
    const std::optional<BrainState> read = ReadValues(guest, e, e.asks);
    const BrainValue* v = read ? ValueOf(*read, e.asks.front().key.id) : nullptr;
    if (v == nullptr) {
        return;
    }
    if (e.ask_last >= 0 && v->value != e.ask_last && ask_changes_.size() < 64) {
        ask_changes_.push_back(AskChange{e.member.actor, e.member.name, e.member.role == Role::copy, e.member.owner,
                                         v->value != 0});
    }
    e.ask_last = v->value;
}

bool Table::ForceAsk(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.asks.empty()) return false;
    it->second.force_ask = true;
    return true;
}

std::uint64_t Table::ForceMerge(std::string_view name) {
    std::lock_guard lock(mutex_);
    Entry* pick = nullptr;
    std::uint64_t at = 0;
    for (auto& [actor, e] : entries_) {
        if (e.member.name != name || e.merges.empty()) continue;
        if (pick == nullptr || (e.member.role == Role::owner && pick->member.role != Role::owner)) {
            pick = &e;
            at = actor;
        }
    }
    if (pick == nullptr) return 0;
    pick->force_merge = true;
    return at;
}

void Table::LockOf(CoopPuppet::Guest& guest, Entry& e) {
    e.lock_last.reset();
    e.state_last.assign(e.states.size(), std::nullopt);
    if (e.locks.empty()) {
        return;
    }
    (void)FindBoard(guest, e);
    if (e.blackboard == 0) {
        return;
    }
    if (e.locks.front().name_at != 0) {
        const std::optional<BrainState> read = ReadValues(guest, e, e.locks);
        if (const BrainValue* v = read ? ValueOf(*read, e.locks.front().key.id) : nullptr; v != nullptr) {
            e.lock_last = v->value != 0;
        }
    }
    // build-twinrova-idle-2-0144 B2: her state bools, read with the flag (only keys found: one not found stays ?).
    std::vector<Slot> found;
    for (const Slot& s : e.states) {
        if (s.name_at != 0) found.push_back(s);
    }
    if (found.empty()) {
        return;
    }
    const std::optional<BrainState> read = ReadValues(guest, e, found);
    for (std::size_t i = 0; read && i < e.states.size(); ++i) {
        if (const BrainValue* v = e.states[i].name_at != 0 ? ValueOf(*read, e.states[i].key.id) : nullptr) {
            e.state_last[i] = v->value != 0;
        }
    }
}

std::string Table::SisterStateRead(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end()) {
        return "not listed";
    }
    const Entry& e = it->second;
    const auto bit = [](const std::optional<bool>& v) { return std::string(!v ? "?" : *v ? "1" : "0"); };
    static constexpr std::array<const char*, 4> kNames{"main", "pre", "interval", "start-anime"};
    std::string out;
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        out += std::string(kNames[i]) + "=" + bit(i < e.state_last.size() ? e.state_last[i] : std::nullopt) + " ";
    }
    return out + "lock=" + bit(e.lock_last);
}

void Table::EndSession() {
    std::lock_guard lock(mutex_);
    for (auto& [actor, e] : entries_) {
        if (e.lock_only || !WaitName(e.member.name)) {
            continue;
        }
        if (e.member.role != Role::owner) {  // (as made ours: Publish)
            e.start_open = true;
            e.start_missing_since = 0;
            e.start_asked_at = 0;
            e.start_tries = 0;
        }
        e.alone = e.start_open;
    }
}

void Table::KeepAlone(const std::function<bool(std::uint64_t, std::string_view)>& here) {
    std::lock_guard lock(mutex_);
    std::erase_if(entries_, [&here](const auto& listed) {
        return listed.second.lock_only && listed.second.alone && !here(listed.first, listed.second.member.name);
    });
}

bool Table::ClearLock(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.locks.empty()) return false;
    it->second.clear_lock = true;
    return true;
}

bool Table::PutAfter(std::uint64_t actor, bool close, bool corner) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end()) return false;
    Entry& e = it->second;
    for (const Guard& g : kGuards) {
        if (close && g.actor == e.member.name) {
            e.after.push_back({g.key, g.rest});
        }
    }
    if (corner) {
        for (const BrainValue& v : e.in.values) {
            if (v.key == kKingCorner || AimAxisOf(e.member.name, v.key)) {
                e.after.push_back(v);
            }
        }
    }
    return !e.after.empty();
}

std::vector<std::pair<std::uint64_t, std::uint32_t>> Table::Broken() const {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<std::uint64_t, std::uint32_t>> out;
    for (const auto& [actor, e] : entries_) {
        if (e.broke != 0 && !e.lock_only && e.member.role != Role::owner) {
            out.emplace_back(actor, e.broke);
        }
    }
    return out;
}

bool Table::TakeBroken(std::uint64_t actor, std::uint32_t part, std::uint8_t from) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.lock_only || it->second.member.role != Role::owner ||
        it->second.member.name != CoopGanonParts::kBody) {
        return false;
    }
    Entry& e = it->second;
    const std::string_view life = CoopGanonParts::LifeKeyOf(part);
    if (life.empty() || !e.mine) {
        return false;
    }
    const BrainValue* have = ValueOf(*e.mine, KeyId(life));
    const BrainValue* sequence = ValueOf(*e.mine, KeyId("CurrentSequenceType"));
    if (have == nullptr || have->value <= 0 || sequence == nullptr ||
        sequence->value != CoopGanonParts::SequenceOf(part) ||
        (part != CoopGanonParts::kThirdEye && CoopGanonParts::HealedOf(e.parts.healed, part) != 0)) {  // (raid: TakeCut)
        return false;
    }
    e.parts.known |= part;
    e.after.push_back({KeyId(life), 0});
    if (part == CoopGanonParts::kThirdEye) {  // as the game's damage code does as the eye breaks (main+0x2f79790)
        e.after.push_back({KeyId("DungeonBossGanon_IsBrokenThirdEyeWeakPoint"), 1});
        e.after.push_back({KeyId("DungeonBossGaonon_IsDamageTriggerForChanceTime"), 1});
    }
    Note(e.member.name + ": his " + std::string(CoopGanonParts::NameOf(part)) + " broke in P" + std::to_string(from) +
         "'s game: broken here too, for everyone");
    return true;
}

bool Table::Heal(std::uint64_t actor, std::uint32_t part, unsigned percent) {
    namespace P = CoopGanonParts;
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.lock_only || it->second.member.role != Role::owner ||
        it->second.member.name != P::kBody || !it->second.mine) {
        return false;
    }
    Entry& e = it->second;
    const BrainValue* have = ValueOf(*e.mine, KeyId(P::LifeKeyOf(part)));
    const BrainValue* sequence = ValueOf(*e.mine, KeyId("CurrentSequenceType"));
    // (Never read whole here: we joined after it broke. One life, so it can be hit again at least.)
    const std::int32_t full = std::max(e.parts.full[P::IndexOf(part)], 1);
    if (have == nullptr || have->value > 0 || sequence == nullptr || sequence->value != P::SequenceOf(part)) {
        return false;
    }
    const std::int32_t life = std::clamp<std::int32_t>(full * static_cast<std::int32_t>(percent) / 100, 1, full);
    e.parts.known &= ~part;
    e.parts.whole &= ~part;
    e.parts.healed = P::HealedOnce(e.parts.healed, part);
    PutWhole(e, part, life);
    if (part != P::kThirdEye) e.arm_healed_at[P::IndexOf(part)] = std::max<std::uint64_t>(frame_, 1);
    Note(e.member.name + ": his " + std::string(P::NameOf(part)) + " is whole again with " + std::to_string(life) +
         " of " + std::to_string(full) + " life, in every game");
    return true;
}

bool Table::EndureOver(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.lock_only || it->second.member.role != Role::owner ||
        it->second.member.name != CoopGanonParts::kBody || !it->second.mine) {
        return false;
    }
    Entry& e = it->second;
    const std::uint32_t key = KeyId("CurrentSequenceType");
    const BrainValue* sequence = ValueOf(*e.mine, key);
    if (sequence == nullptr || sequence->value != CoopGanonParts::kArmSequence + 1 ||
        std::any_of(e.after.begin(), e.after.end(), [&](const BrainValue& v) { return v.key == key; })) {
        return false;
    }
    e.after.push_back({key, sequence->value + 1});
    return true;
}

bool Table::RaiseArms(std::uint64_t actor, unsigned percent) {
    namespace P = CoopGanonParts;
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.lock_only || it->second.member.role != Role::owner ||
        it->second.member.name != P::kBody || !it->second.mine || it->second.due || percent <= 100) {
        return false;
    }
    Entry& e = it->second;
    const BrainValue* sequence = ValueOf(*e.mine, KeyId("CurrentSequenceType"));
    if (sequence == nullptr || sequence->value != P::kArmSequence ||
        (e.parts.whole & (P::kLeftHand | P::kRightHand)) != (P::kLeftHand | P::kRightHand) ||
        P::HealedOf(e.parts.healed, P::kLeftHand) != 0 || P::HealedOf(e.parts.healed, P::kRightHand) != 0) {
        return false;
    }
    std::string lives;
    for (const std::uint32_t part : {P::kLeftHand, P::kRightHand}) {
        const BrainValue* have = ValueOf(*e.mine, KeyId(P::LifeKeyOf(part)));
        if (have == nullptr || have->value <= 0) continue;  // (broken before: it heals by its own full life)
        const std::int32_t life = have->value * static_cast<std::int32_t>(percent) / 100;
        e.parts.full[P::IndexOf(part)] = e.parts.full[P::IndexOf(part)] * static_cast<std::int32_t>(percent) / 100;
        e.parts.healed = P::HealedOnce(e.parts.healed, part);
        PutWhole(e, part, life);
        lives += (lives.empty() ? "" : ", ") + std::string(P::NameOf(part)) + " " + std::to_string(life);
    }
    Note(e.member.name + ": his arms at " + std::to_string(percent) + "% of the game's life: " + lives);
    return !lives.empty();
}

void Table::SetArmsTogether(bool on) {
    std::lock_guard lock(mutex_);
    arms_together_ = on;
}

std::vector<Table::ArmCut> Table::TakeArmCuts() {
    namespace P = CoopGanonParts;
    std::lock_guard lock(mutex_);
    std::vector<ArmCut> out;
    for (auto& [actor, e] : entries_) {
        if (e.lock_only || e.member.role == Role::owner || e.member.name != P::kBody) continue;
        for (const std::uint32_t part : {P::kLeftHand, P::kRightHand}) {
            if (const std::int32_t loss = std::exchange(e.parts.lost[P::IndexOf(part)], 0); loss > 0 && arms_together_) {
                out.push_back({actor, {part, std::min(loss, P::kMaxCut), P::HealedOf(e.parts.healed, part)}});
            }
        }
    }
    return out;
}

Table::CutTaken Table::TakeCut(std::uint64_t actor, const CoopGanonParts::Cut& cut, std::uint8_t from) {
    namespace P = CoopGanonParts;
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.lock_only || it->second.member.role != Role::owner ||
        it->second.member.name != P::kBody || !it->second.mine || cut.loss <= 0 || !arms_together_ ||
        (cut.part != P::kLeftHand && cut.part != P::kRightHand)) {
        return CutTaken::no;
    }
    Entry& e = it->second;
    const std::uint32_t key = KeyId(P::LifeKeyOf(cut.part));
    const BrainValue* have = ValueOf(*e.mine, key);
    const BrainValue* sequence = ValueOf(*e.mine, KeyId("CurrentSequenceType"));
    if (have == nullptr || sequence == nullptr || sequence->value != P::kArmSequence ||
        cut.heals != P::HealedOf(e.parts.healed, cut.part)) {
        return CutTaken::no;  // (made before it was healed, or his arm phase is over)
    }
    std::int32_t life = have->value;
    for (const BrainValue& v : e.after) {
        if (v.key == key) life = v.value;
    }
    std::int32_t& waits = e.cut[P::IndexOf(cut.part)];
    if (life <= waits) {
        return CutTaken::no;  // (broken already)
    }
    waits += cut.loss;
    const std::int32_t left = life - waits;
    Note(e.member.name + ": P" + std::to_string(from) + "'s hits took " + std::to_string(cut.loss) + " off his " +
         std::string(P::NameOf(cut.part)) + (left > 0 ? ": " + std::to_string(left) + " left" : ": broken, for everyone"));
    if (left > 0) {
        return CutTaken::taken;
    }
    const std::uint32_t other = cut.part == P::kLeftHand ? P::kRightHand : P::kLeftHand;
    if (const std::uint64_t at = e.arm_healed_at[P::IndexOf(other)]; at != 0 && frame_ <= at + kHealBackFrames) {
        e.cut[P::IndexOf(other)] = P::kMaxCut;
        Note(e.member.name + ": ... just as his " + std::string(P::NameOf(other)) + " healed: both arms are broken");
    }
    return CutTaken::broke;
}

void Table::PutCuts(Entry& e, const BrainState& now) {
    namespace P = CoopGanonParts;
    const auto of = [&now](std::string_view key) {
        const BrainValue* v = ValueOf(now, KeyId(key));
        return v == nullptr ? 0 : v->value;
    };
    const BrainValue* sequence = ValueOf(now, KeyId("CurrentSequenceType"));
    const bool arms = sequence != nullptr && sequence->value == P::kArmSequence;
    for (const std::uint32_t part : {P::kLeftHand, P::kRightHand}) {
        const std::int32_t cut = std::exchange(e.cut[P::IndexOf(part)], 0);
        const std::uint32_t key = KeyId(P::LifeKeyOf(part));
        const auto waits = std::find_if(e.after.begin(), e.after.end(), [key](const BrainValue& v) { return v.key == key; });
        if (cut > 0 && arms) {
            const std::int32_t life = waits != e.after.end() ? waits->value : of(P::LifeKeyOf(part));
            const std::int32_t left = std::max(life - cut, 0);
            if (waits != e.after.end()) {
                waits->value = left;
            } else if (life > 0) {
                e.after.push_back({key, left});
            }
        }
    }
    // The second arm broke in the very moment the first one was to heal: the players have it. Not healed.
    // (Not on a body that never had life in either arm: one that came late and reads 0 until his arm phase begins.)
    if ((e.parts.whole & (P::kLeftHand | P::kRightHand)) == 0) return;
    const auto left_to = [&](std::uint32_t part) {
        for (const BrainValue& v : e.after) {
            if (v.key == KeyId(P::LifeKeyOf(part))) return std::min(v.value, of(P::LifeKeyOf(part)));
        }
        return of(P::LifeKeyOf(part));
    };
    if (arms && left_to(P::kLeftHand) > 0) return;
    if (arms && left_to(P::kRightHand) > 0) return;
    for (const std::uint32_t part : {P::kLeftHand, P::kRightHand}) {
        if (std::erase_if(e.after, [&](const BrainValue& v) { return v.key == KeyId(P::LifeKeyOf(part)) && v.value > 0; }) != 0) {
            e.parts.whole |= part;
            Note(e.member.name + ": his " + std::string(P::NameOf(part)) + " does not heal: both arms are broken");
        }
    }
}

void Table::PutWhole(Entry& e, std::uint32_t part, std::int32_t life) {
    const std::uint32_t key = KeyId(CoopGanonParts::LifeKeyOf(part));
    std::erase_if(e.after, [key](const BrainValue& v) { return v.key == key; });
    e.after.push_back({key, life});
    if (part == CoopGanonParts::kThirdEye) {
        e.after.push_back({KeyId("DungeonBossGanon_IsBrokenThirdEyeWeakPoint"), 0});
    }
}

void Table::WatchParts(CoopPuppet::Guest& guest, Entry& e) {
    if (e.member.name != CoopGanonParts::kBody) {
        return;
    }
    e.broke = 0;
    e.parts_read.reset();
    if (e.waits) {
        e.parts = {};
        return;
    }
    if (!FindBoard(guest, e)) {
        return;
    }
    const std::optional<BrainState> ours = ReadValues(guest, e);
    if (!ours) {
        return;
    }
    const bool owner = e.member.role == Role::owner;
    const bool anew = e.parts.anew;
    if (!owner) e.parts_read = ours;
    e.parts.together = arms_together_;
    StepParts(e.parts, owner, e.blackboard, *ours, owner ? BrainState{} : e.in, frame_);
    if (!owner) {
        if (e.parts.anew && !anew) {
            Note(e.member.name + ": his fight began again in player " + std::to_string(e.member.owner) +
                 "'s game: ours follows, both arms whole");
        }
        for (const std::uint32_t part : CoopGanonParts::kParts) {
            const BrainValue* his = ValueOf(e.in, KeyId(CoopGanonParts::LifeKeyOf(part)));
            if ((e.parts.heal & part) != 0 && his != nullptr) {
                PutWhole(e, part, his->value);
                Note(e.member.name + ": his " + std::string(CoopGanonParts::NameOf(part)) + " is whole again in player " +
                     std::to_string(e.member.owner) + "'s game: here too");
            }
        }
        e.parts.heal = 0;
        e.broke = PartsToSay(e.parts, e.member.name, e.in, *ours);
        return;
    }
    if (e.due || !e.parts.sequence || *e.parts.sequence != CoopGanonParts::kArmSequence) {
        return;
    }
    std::string back;
    for (const std::uint32_t part : {CoopGanonParts::kLeftHand, CoopGanonParts::kRightHand}) {
        const std::int32_t life = std::exchange(e.parts.refilled[CoopGanonParts::IndexOf(part)], 0);
        if (life <= 0 || (e.parts.known & part) != 0) continue;  // (a broken one: below)
        PutWhole(e, part, life);
        back += (back.empty() ? "" : ", ") + std::string(CoopGanonParts::NameOf(part)) + " " + std::to_string(life);
    }
    if (!back.empty()) {
        Note(e.member.name + ": the game filled both arms anew as his arm phase began: put back to " + back);
    }
    // An arm another game broke, whole again here: our Enter ran after it. (Never one only our own game broke.)
    for (const auto& [part, name] : {std::pair{CoopGanonParts::kLeftHand, "DungeonBossGanon_LeftHandWeakPointLife"},
                                     std::pair{CoopGanonParts::kRightHand, "DungeonBossGanon_RightHandWeakPointLife"}}) {
        const std::uint32_t key = KeyId(name);
        const BrainValue* life = ValueOf(*ours, key);
        if ((e.parts.known & part) != 0 && life != nullptr && life->value > 0 &&
            std::none_of(e.after.begin(), e.after.end(), [key](const BrainValue& v) { return v.key == key; })) {
            e.after.push_back({key, 0});
        }
    }
}

void Table::SpendBlast(CoopPuppet::Guest& guest, Entry& e) {
    if (e.lock_only || e.blast.size() != kBlastKeys.size()) {
        return;  // (not fused Twinrova)
    }
    (void)FindBoard(guest, e);
    const Slot& ask = e.blast[0];
    const Slot& type = e.blast[1];
    std::uint64_t bools = 0;
    std::uint64_t s32s = 0;
    std::uint8_t asked = 0;
    std::int32_t stored = 0;
    if (e.blackboard == 0 || ask.name_at == 0 || type.name_at == 0 ||
        !guest.Read(e.blackboard + addr::kBoolValues, &bools, sizeof bools) || bools == 0 ||
        !guest.Read(e.blackboard + addr::kS32Values, &s32s, sizeof s32s) || s32s == 0 ||
        !guest.Read(bools + ask.index, &asked, sizeof asked) ||
        !guest.Read(s32s + type.index * sizeof stored, &stored, sizeof stored)) {
        return;
    }
    const bool was = std::exchange(e.blast_asked, asked != 0);
    const bool first = !std::exchange(e.blast_read, true);
    // As the game's setter: the change is counted.
    const auto count = [&](std::uint64_t counters_at, std::uint64_t changes_at, std::uint32_t index) {
        std::int32_t counters = 0;
        std::uint64_t changes = 0;
        std::uint8_t n = 0;
        if (guest.Read(e.blackboard + counters_at, &counters, sizeof counters) &&
            static_cast<std::int64_t>(index) < counters &&
            guest.Read(e.blackboard + changes_at, &changes, sizeof changes) && changes != 0 &&
            guest.Read(changes + index, &n, sizeof n)) {
            ++n;
            (void)guest.Write(changes + index, &n, sizeof n);
        }
    };
    if (asked != 0 && stored == 0) {
        // Another player's blast: nothing is stored here, its damage comes from that player's game. Left on, the ask
        // would make a hit of this player's next blast at every step from the moment it lands on her guard.
        const std::uint8_t off = 0;
        if (guest.Write(bools + ask.index, &off, sizeof off)) {
            e.blast_asked = false;
            count(addr::kBoolChangeCount, addr::kBoolChanges, ask.index);
            Note(e.member.name + ": blast: another player's brought her down, none stored here: her own ask for its "
                                 "damage taken back");
        }
        return;
    }
    if ((was || first) && asked == 0 && stored != 0) {
        // Her AI takes the ask back once the hit was made: that blast is paid. One found at the first read is from
        // before the session (a player who joins in the middle of the fight): paid long ago.
        const std::int32_t none = 0;
        if (guest.Write(s32s + type.index * sizeof none, &none, sizeof none)) {
            count(addr::kS32ChangeCount, addr::kS32Changes, type.index);
            Note(e.member.name + ": blast: stored one spent (type " + std::to_string(stored) +
                 " -> 0): the next blast of another player makes no hit of it here");
        }
    }
}

void Table::FollowGuards(CoopPuppet::Guest& guest, Entry& e) {
    if (e.lock_only || e.member.role != Role::copy || e.member.runs_own || e.in.values.empty() ||
        std::none_of(kGuards.begin(), kGuards.end(),
                     [&e](const Guard& g) { return g.each_frame && g.actor == e.member.name; })) {
        return;
    }
    (void)FindBoard(guest, e);
    std::uint64_t values = 0;
    if (e.blackboard == 0 || !guest.Read(e.blackboard + addr::kBoolValues, &values, sizeof values) || values == 0) {
        return;
    }
    for (const Guard& g : kGuards) {
        const BrainValue* want = g.each_frame && g.actor == e.member.name ? ValueOf(e.in, g.key) : nullptr;
        const auto slot = std::find_if(e.slots.begin(), e.slots.end(),
                                       [&g](const Slot& s) { return s.key.id == g.key && s.name_at != 0; });
        if (want == nullptr || slot == e.slots.end()) {
            continue;  // (another boss's, not sent by that owner's build, or not in this blackboard)
        }
        const std::uint8_t value = want->value != 0 ? 1 : 0;
        std::uint8_t now = 0;
        if (!guest.Read(values + slot->index, &now, sizeof now) || (now != 0) == (value != 0) ||
            !guest.Write(values + slot->index, &value, sizeof value)) {
            continue;
        }
        // As the game's setter: the change is counted.
        std::int32_t counters = 0;
        std::uint64_t changes = 0;
        std::uint8_t count = 0;
        if (guest.Read(e.blackboard + addr::kBoolChangeCount, &counters, sizeof counters) &&
            static_cast<std::int64_t>(slot->index) < counters &&
            guest.Read(e.blackboard + addr::kBoolChanges, &changes, sizeof changes) && changes != 0 &&
            guest.Read(changes + slot->index, &count, sizeof count)) {
            ++count;
            (void)guest.Write(changes + slot->index, &count, sizeof count);
        }
        ++counts_.guard_puts;
        ++e.back_by_key[g.key];  // (its fight line: a count near the frame rate: the copy's own AI writes it each frame)
        if (e.copy_said.insert(g.key).second) {
            Note(e.member.name + ": blackboard: a copy: guard " + KeyText(e.slots, g.key) + " set to its owner's " +
                 std::to_string(value) + " (held to its owner's at every frame's start)");
        }
    }
}

std::optional<bool> Table::LockRead(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    return it == entries_.end() ? std::nullopt : it->second.lock_last;
}

std::optional<std::int32_t> Table::OwnValue(std::uint64_t actor, std::string_view key) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    const auto& read = it->second.member.role == Role::owner ? it->second.mine : it->second.parts_read;
    const BrainValue* v = read ? ValueOf(*read, KeyId(key)) : nullptr;
    return v == nullptr ? std::nullopt : std::optional<std::int32_t>(v->value);
}

std::optional<std::int32_t> Table::CameValue(std::uint64_t actor, std::uint32_t key) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    const BrainValue* v = it == entries_.end() ? nullptr : ValueOf(it->second.in, key);
    return v == nullptr ? std::nullopt : std::optional<std::int32_t>(v->value);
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
