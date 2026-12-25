// SPDX-License-Identifier: GPL-3.0-or-later
//
// COND in the enemy owner's game (coop_rogue_items_owner.h, design-rogue-item-upgrades-0144 P2).
#include "coop_rogue_items_owner.h"

#include <chrono>
#include <deque>
#include <mutex>

#include "coop_cond_proofs.h"
#include "coop_rogue_combos.h"

namespace CoopRogueItemsOwner {
namespace {

namespace ri = CoopRogueItems;
namespace ra = CoopRogueArsenal;

constexpr std::uint8_t kCauseSword = 1, kCauseHammer = 11, kCauseMagic = 12;

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

struct Queue {
    std::mutex mutex;
    std::deque<Due> due;
};
Queue& TheQueue() {
    static Queue q;
    return q;
}

// (q.mutex taken here) The newest kMaxDue stay.
void Push(const Due& d) {
    Queue& q = TheQueue();
    std::lock_guard lock(q.mutex);
    if (q.due.size() >= kMaxDue) q.due.pop_front();
    q.due.push_back(d);
    detail::g_due.store(q.due.size(), std::memory_order_release);
}

std::vector<ri::Owned> RowsOf(const CoopRogueLevel::Picks& picks, bool items_only) {
    std::vector<ri::Owned> out;
    for (const auto& [id, level] : picks.rows) {
        const std::string_view name = CoopRogueLevel::ArsenalId(id);
        const ra::Row* row = name.empty() ? nullptr : ra::Find(name);
        if (row == nullptr || (items_only && row->kind != ra::Kind::item) || !row->live) continue;
        out.push_back(ri::Owned{row, ra::ClampLevel(*row, level)});
    }
    return out;
}

}  // namespace

void Note(std::uint8_t player, std::uint8_t cause, std::uint64_t actor, bool ours, std::string_view of) {
    const ra::Row* made = of.empty() ? nullptr : ra::Find(of);
    const bool item = cause != 0 && cause <= kCauseMagic && ri::ItemOfCause(cause) != ri::Item::none;
    if (actor == 0 || (made != nullptr ? !ours || cause != 0 : !item)) return;
    Push(Due{player, cause, actor, SteadyMs(), ours, made != nullptr ? made->id : std::string_view{}});
}

void NoteArea(std::uint8_t player, int type, std::uint64_t actor) {
    if (actor == 0 || (type != CoopCondProofs::kBurning && type != CoopCondProofs::kFrozen &&
                       type != CoopCondProofs::kStun)) {
        return;
    }
    Due d;
    d.player = player;
    d.actor = actor;
    d.at_ms = SteadyMs();
    d.area = static_cast<std::int8_t>(type);
    Push(d);
}

std::vector<Due> Take(std::uint64_t now_ms) {
    Queue& q = TheQueue();
    std::lock_guard lock(q.mutex);
    std::vector<Due> out;
    for (const Due& d : q.due) {
        if (now_ms < d.at_ms || now_ms - d.at_ms <= kDueKeepMs) out.push_back(d);
    }
    q.due.clear();
    detail::g_due.store(0, std::memory_order_release);
    return out;
}

void Expire(std::uint64_t now_ms) {
    Queue& q = TheQueue();
    std::lock_guard lock(q.mutex);
    std::erase_if(q.due, [&](const Due& d) { return now_ms >= d.at_ms && now_ms - d.at_ms > kDueKeepMs; });
    detail::g_due.store(q.due.size(), std::memory_order_release);
}

void Clear() {
    Queue& q = TheQueue();
    std::lock_guard lock(q.mutex);
    q.due.clear();
    detail::g_due.store(0, std::memory_order_release);
}

std::uint8_t WireCause(const ri::Hit& h, ri::Item item) {
    if (item == ri::Item::none) return 0;
    if (h.shot_cause) return *h.shot_cause;
    if (!h.by_our_link) return 0;
    if (item == ri::Item::sword) return kCauseSword;
    if (item == ri::Item::hammer) return kCauseHammer;
    return 0;   // (the stick: no DamageCause of its own)
}

bool HasCond(std::span<const ri::Owned> owned, ri::Item item, std::uint32_t weapon, std::string_view of) {
    for (const ri::Owned& o : ri::Effects(owned, item, weapon, of)) {
        if (o.row->on_hit.block == ra::HitBlock::cond && !o.row->on_hit.on_attacker) return true;
    }
    return false;
}

std::vector<ri::Owned> OwnedOf(const CoopRogueLevel::Picks& picks) {
    return RowsOf(picks, true);
}

std::vector<ri::Owned> AllOwnedOf(const CoopRogueLevel::Picks& picks) { return RowsOf(picks, false); }

const ra::Row* AreaCondRow(std::span<const ri::Owned> owned, int type) {
    for (const ri::Owned& o : owned) {
        if (o.row == nullptr || type < 0) continue;
        if (o.row->kind == ra::Kind::item) {
            const ra::OnHit& h = o.row->on_hit;
            if (h.block == ra::HitBlock::make && ra::CarrierOf(h.thing, h.set_off).cond == type) return o.row;
            if (h.block == ra::HitBlock::cond && !h.on_attacker && h.cond_type == type &&
                HitterStarts(o.row->item, true)) {
                return o.row;
            }
            continue;
        }
        if (o.row->touch_dm != 0 && o.row->area_cond == type) return o.row;   // (what boomerang_orbit's copies or a roll touch)
        if (o.row->block != ra::Block::make && o.row->block != ra::Block::area) continue;
        for (const CoopRogueCombos::Area& a : CoopRogueCombos::Areas(*o.row, o.level)) {
            if (a.cond == type) return o.row;
        }
    }
    return nullptr;
}

std::vector<CondRoll> CondRolls(std::span<const ri::Owned> owned, std::uint8_t cause, std::uint64_t seed,
                                std::string_view of) {
    const ri::Item item = !of.empty() ? ri::Item::effect : ri::ItemOfCause(cause);
    std::vector<CondRoll> out;
    if (item == ri::Item::none) return out;
    const std::uint32_t weapon = item == ri::Item::hammer ? ri::kWeaponHammer : ri::kWeaponNone;
    const ri::Blow blow{weapon, 0, of};
    // (Plan's walk: every covering row counts a salt, so each row rolls as it does there)
    std::uint64_t salt = 0;
    for (const ri::Owned& o : ri::Effects(owned, item, weapon, of)) {
        const auto& h = o.row->on_hit;
        ++salt;
        if (h.block != ra::HitBlock::cond || h.on_attacker || !ri::Acts(*o.row, item, blow)) continue;
        const std::uint32_t chance = ra::At(*o.row, h.chance, o.level);
        out.push_back(CondRoll{ri::Strike::Cond{o.row, o.level, h.cond_type}, chance, ri::Roll(seed, salt, chance)});
    }
    return out;
}

std::vector<ri::Strike::Cond> Conds(std::span<const ri::Owned> owned, std::uint8_t cause, std::uint64_t seed,
                                    std::string_view of) {
    std::vector<ri::Strike::Cond> out;
    for (const CondRoll& r : CondRolls(owned, cause, seed, of)) {
        if (r.hit) out.push_back(r.cond);
    }
    return out;
}

const char* OutcomeWord(Outcome o) {
    switch (o) {
    case Outcome::started: return "started";
    case Outcome::miss: return "miss";
    case Outcome::not_living: return "not living (killed by the hit?)";
    case Outcome::takes_neither: return "takes neither";
    case Outcome::already_on: return "already on";
    case Outcome::cooldown: return "cooldown";
    case Outcome::no_component: return "no component";
    case Outcome::no_picks: return "no picks";
    case Outcome::no_row: return "no cond row of theirs";
    }
    return "?";
}

}  // namespace CoopRogueItemsOwner
