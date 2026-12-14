// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the level rules (coop_rogue_level.h).
#include "coop_rogue_level.h"

#include <algorithm>

#include "coop_rogue_arsenal.h"

namespace CoopRogueLevel {

std::uint32_t BaseFor(int level) {
    const std::uint32_t l = static_cast<std::uint32_t>(std::max(level, 1) - 1);
    return 6 + 5 * l + (l * l) / 2;
}

std::uint32_t NeedFor(int level, int party) {
    const std::uint32_t p = static_cast<std::uint32_t>(std::clamp(party, 1, kMaxParty));
    return BaseFor(level) * (10 + 6 * (p - 1)) / 10;
}

int AddXp(Progress& p, std::uint32_t xp, int party_now) {
    int gained = 0;
    if (p.level < 1) p.level = 1;
    p.party = std::clamp(p.party, 1, kMaxParty);
    std::uint64_t have = static_cast<std::uint64_t>(p.xp_into) + xp;
    for (;;) {
        const std::uint32_t need = NeedFor(p.level, p.party);
        if (have < need) break;
        have -= need;
        ++p.level;
        ++gained;
        p.party = std::clamp(party_now, 1, kMaxParty);
    }
    p.xp_into = static_cast<std::uint32_t>(have);
    return gained;
}

std::uint64_t SplitMix64(std::uint64_t& state) {
    std::uint64_t z = (state += kGolden);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

std::uint64_t Seed(std::uint64_t run_seed, std::uint32_t player, int level, std::uint32_t reroll) {
    return run_seed ^ (static_cast<std::uint64_t>(player) * kGolden) ^
           (static_cast<std::uint64_t>(static_cast<std::uint32_t>(level)) << 8) ^ reroll;
}

int Me::Owned(std::uint8_t id) const {
    for (const auto& [i, l] : owned) {
        if (i == id) return l;
    }
    return 0;
}

namespace {

const Row* RowOf(std::span<const Row> table, std::uint8_t id) {
    for (const Row& r : table) {
        if (r.id == id) return &r;
    }
    return nullptr;
}

int Used(const Me& me, std::span<const Row> table, Kind kind) {
    int n = 0;
    for (const auto& [id, level] : me.owned) {
        const Row* r = RowOf(table, id);
        if (r != nullptr && r->kind == kind && level > 0) ++n;
    }
    return n;
}

// Whether a combo row pairs `row` with another row I own.
bool PairsWithMine(const Row& row, const Me& me, std::span<const Row> table) {
    for (const Row& c : table) {
        if (c.kind != Kind::combo) continue;
        const std::uint8_t other = c.partner_a == row.id ? c.partner_b : c.partner_b == row.id ? c.partner_a : 0;
        if (other != 0 && other != row.id && me.Owned(other) > 0) return true;
    }
    return false;
}

}  // namespace

std::uint32_t Weight(const Row& row, const Me& me, std::span<const Row> table) {
    if (row.filler || (row.ages & me.age) == 0) return 0;
    const int have = me.Owned(row.id);
    if (row.kind == Kind::grant) {
        if (row.cap > 0 && have >= row.cap) return 0;
    } else if (have >= row.max_level) {
        return 0;
    }
    if (have == 0 && row.kind == Kind::weapon && Used(me, table, Kind::weapon) >= me.weapon_slots) return 0;
    if (have == 0 && row.kind == Kind::ability && Used(me, table, Kind::ability) >= me.ability_slots) return 0;
    if (row.kind == Kind::combo && (me.Owned(row.partner_a) == 0 || me.Owned(row.partner_b) == 0)) return 0;
    std::uint32_t w = 10;
    if (have > 0) w *= 2;
    if (PairsWithMine(row, me, table)) w *= 3;
    if (row.kind == Kind::grant && me.hearts_low) w *= 2;
    return w;
}

std::vector<Offer> Roll(std::uint64_t run_seed, std::uint32_t player, int level, std::uint32_t reroll, const Me& me,
                        std::span<const Row> table) {
    std::vector<Offer> pool;
    for (const Row& r : table) {
        if (const std::uint32_t w = Weight(r, me, table); w > 0) pool.push_back({r.id, w});
    }
    std::uint64_t state = Seed(run_seed, player, level, reroll);
    std::vector<Offer> out;
    while (static_cast<int>(out.size()) < kOffers && !pool.empty()) {
        std::uint64_t total = 0;
        for (const Offer& o : pool) total += o.weight;
        std::uint64_t at = SplitMix64(state) % total;
        std::size_t i = 0;
        for (; i + 1 < pool.size() && at >= pool[i].weight; ++i) at -= pool[i].weight;
        out.push_back(pool[i]);
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(i));
    }
    for (const Row& r : table) {
        if (static_cast<int>(out.size()) >= kOffers) break;
        if (r.filler && (r.ages & me.age) != 0) out.push_back({r.id, 0});
    }
    return out;
}

int AutoPick(std::span<const Offer> offers) {
    int best = -1;
    for (int i = 0; i < static_cast<int>(offers.size()); ++i) {
        if (best < 0 || offers[i].weight > offers[best].weight) best = i;
    }
    return best;
}

// ---- P1 ----

namespace {

namespace ar = CoopRogueArsenal;

Kind KindOf(ar::Kind k) {
    switch (k) {
    case ar::Kind::weapon: return Kind::weapon;
    case ar::Kind::ability: return Kind::ability;
    case ar::Kind::upgrade: return Kind::upgrade;
    case ar::Kind::combo: return Kind::combo;
    }
    return Kind::weapon;
}

std::uint8_t AgesOf(ar::Ages a) {
    return a == ar::Ages::child ? kAgeChild : a == ar::Ages::adult ? kAgeAdult : kAgesBoth;
}

std::uint8_t IdOf(std::string_view arsenal_id) {
    for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
        if (ar::kRows[i].id == arsenal_id) return static_cast<std::uint8_t>(i + 1);
    }
    return 0;
}

struct Built {
    std::vector<Row> rows;
    Built() {
        static_assert(ar::kRows.size() < kGrantHeart, "coop_rogue_level: the arsenal's ids run into the grants'");
        for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
            const ar::Row& a = ar::kRows[i];
            if (!a.live || a.trial) continue;
            Row r;
            r.id = static_cast<std::uint8_t>(i + 1);
            r.kind = KindOf(a.kind);
            r.max_level = a.max_level;
            r.ages = AgesOf(a.ages);
            r.partner_a = IdOf(a.partner_a);
            r.partner_b = IdOf(a.partner_b);
            r.name = a.name;
            rows.push_back(r);
        }
        // Phase 3's grant rows (design 4.5): {id, kind, max level, ages, cap = max level, -, -, filler, name}.
        rows.push_back(Row{kGrantHeart, Kind::grant, 17, kAgesBoth, 17, 0, 0, false, "Heart Container"});
        rows.push_back(Row{kGrantMagic, Kind::grant, 2, kAgesBoth, 2, 0, 0, false, "Great Fairy's Magic"});
        rows.push_back(Row{kGrantDefence, Kind::grant, 1, kAgesBoth, 1, 0, 0, false, "Great Fairy's Defence"});
        rows.push_back(Row{kGrantBow, Kind::grant, 3, kAgeAdult, 3, 0, 0, false, "Bow"});
        rows.push_back(Row{kGrantSlingshot, Kind::grant, 3, kAgeChild, 3, 0, 0, false, "Slingshot"});
        rows.push_back(Row{kGrantBombs, Kind::grant, 3, kAgesBoth, 3, 0, 0, false, "Bomb Bag"});
        rows.push_back(Row{kGrantDekuShield, Kind::grant, 1, kAgeChild, 1, 0, 0, false, "Deku Shield"});
        rows.push_back(Row{kGrantHylianShield, Kind::grant, 1, kAgesBoth, 1, 0, 0, false, "Hylian Shield"});
        rows.push_back(Row{kGrantMirrorShield, Kind::grant, 1, kAgeAdult, 1, 0, 0, false, "Mirror Shield"});
        rows.push_back(Row{kFillerHeart, Kind::grant, 1, kAgesBoth, 0, 0, 0, true, "Heart Refill"});
        rows.push_back(Row{kFillerMagic, Kind::grant, 1, kAgesBoth, 0, 0, 0, true, "Magic Refill"});
        rows.push_back(Row{kFillerAmmo, Kind::grant, 1, kAgesBoth, 0, 0, 0, true, "Ammo Refill"});
    }
};

const Built& TheTable() {
    static const Built b;
    return b;
}

}  // namespace

std::span<const Row> Table() { return TheTable().rows; }

const Row* Find(std::uint8_t id) {
    for (const Row& r : TheTable().rows) {
        if (r.id == id) return &r;
    }
    return nullptr;
}

std::string_view ArsenalId(std::uint8_t id) {
    if (id == 0 || static_cast<std::size_t>(id) > ar::kRows.size()) return {};
    return ar::kRows[static_cast<std::size_t>(id) - 1].id;
}

int Picks::Level(std::uint8_t id) const {
    for (const auto& [i, l] : rows) {
        if (i == id) return l;
    }
    return 0;
}

std::vector<std::uint8_t> PackPicks(const Picks& p) {
    std::vector<std::uint8_t> b;
    b.reserve(3 + 2 * kMaxPickRows);
    b.push_back(kPicksVersion);
    b.push_back(p.choosing ? kPicksChoosing : 0);
    b.push_back(static_cast<std::uint8_t>(std::clamp(p.answered, 1, 255)));
    for (std::size_t i = 0; i < p.rows.size() && i < kMaxPickRows; ++i) {
        b.push_back(p.rows[i].first);
        b.push_back(p.rows[i].second);
    }
    return b;
}

std::optional<Picks> UnpackPicks(std::span<const std::uint8_t> b) {
    if (b.size() < 3 || b[0] == 0 || (b.size() - 3) % 2 != 0 || b.size() > 3 + 2 * kMaxPickRows) return std::nullopt;
    Picks p;
    p.choosing = (b[1] & kPicksChoosing) != 0;
    p.answered = std::max<int>(b[2], 1);
    for (std::size_t at = 3; at + 1 < b.size(); at += 2) p.rows.emplace_back(b[at], b[at + 1]);
    return p;
}

int Take(Picks& p, std::uint8_t id, int held) {
    const Row* row = Find(id);
    if (row == nullptr || row->filler) return 1;
    held = std::clamp(held, 0, 254);
    for (auto& [i, l] : p.rows) {
        if (i == id) {
            l = static_cast<std::uint8_t>(std::min({std::max<int>(l, held) + 1, row->max_level, 255}));
            return l;
        }
    }
    const int level = std::max(std::min(held + 1, row->max_level), 1);
    if (p.rows.size() < kMaxPickRows) p.rows.emplace_back(id, static_cast<std::uint8_t>(level));
    return level;
}

std::vector<std::pair<std::uint8_t, std::uint8_t>> Gained(const Picks& was, const Picks& now) {
    std::vector<std::pair<std::uint8_t, std::uint8_t>> out;
    for (const auto& [id, l] : now.rows) {
        if (l > was.Level(id)) out.emplace_back(id, l);
    }
    return out;
}

Me MeOf(const Picks& p, std::uint8_t age, bool hearts_low, std::span<const std::pair<std::uint8_t, int>> held) {
    Me me;
    me.age = age;
    me.hearts_low = hearts_low;
    for (const auto& [id, l] : p.rows) me.owned.emplace_back(id, static_cast<int>(l));
    for (const auto& [id, l] : held) {
        if (l <= 0) continue;
        auto it = std::find_if(me.owned.begin(), me.owned.end(), [&](const auto& o) { return o.first == id; });
        if (it == me.owned.end()) me.owned.emplace_back(id, l);
        else it->second = std::max(it->second, l);
    }
    return me;
}

std::vector<int> Ledger::Due(int party_level) {
    std::vector<int> out;
    if (!seen_) {
        seen_ = true;
        if (party_level - 1 > kJoinMostPicks) {
            dropped_ = party_level - 1 - kJoinMostPicks;
            queued_ = party_level - kJoinMostPicks;
        }
    }
    for (int l = queued_ + 1; l <= party_level; ++l) out.push_back(l);
    queued_ = std::max(queued_, party_level);
    return out;
}

}  // namespace CoopRogueLevel
