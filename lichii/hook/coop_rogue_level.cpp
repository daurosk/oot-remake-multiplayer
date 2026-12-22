// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the level rules (coop_rogue_level.h).
#include "coop_rogue_level.h"

#include <algorithm>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_combos.h"

namespace CoopRogueLevel {

std::uint32_t BaseFor(int level) {
    const std::uint32_t l = static_cast<std::uint32_t>(std::max(level, 1) - 1);
    return 6 + 5 * l + (l * l) / 2;
}

std::uint32_t NeedFor(int level, int party) {
    const std::uint32_t p = static_cast<std::uint32_t>(std::clamp(party, 1, kMaxParty));
    return BaseFor(level) * (10 + 6 * (p - 1)) / 10 * NeedTenthsFor(level) / 10;
}

std::uint32_t NeedTenthsFor(int level) {
    const std::size_t i = static_cast<std::size_t>(std::clamp(level, 1, static_cast<int>(kXpNeedTenths.size())) - 1);
    return kXpNeedTenths[i];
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

// Appendix A4 (design-rogue-arsenal): a combo I own replaced both its partners. Such a partner is offered no more
// (its next level would arm it again beside the combo) and holds no slot.
bool ReplacedByMine(std::uint8_t id, const Me& me, std::span<const Row> table) {
    for (const Row& c : table) {
        if (c.kind == Kind::combo && (c.partner_a == id || c.partner_b == id) && me.Owned(c.id) > 0) return true;
    }
    return false;
}

// Appendix A4: a partner at its max level (an unknown partner never is).
bool AtMax(std::uint8_t id, const Me& me, std::span<const Row> table) {
    const Row* r = RowOf(table, id);
    return r != nullptr && me.Owned(id) >= r->max_level;
}

int Used(const Me& me, std::span<const Row> table, Kind kind) {
    int n = 0;
    for (const auto& [id, level] : me.owned) {
        const Row* r = RowOf(table, id);
        if (r != nullptr && r->kind == kind && level > 0 && !ReplacedByMine(id, me, table)) ++n;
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

// The family of an item's number (the named swords: sword; kNoItem stays itself).
CoopRogueArsenal::Item Family(std::uint8_t item) {
    return CoopRogueArsenal::FamilyOf(static_cast<CoopRogueArsenal::Item>(item));
}

// Item upgrades: I own another row of `row`'s item family (`element_only`: another ELEMENT row of it). Effect rows
// (W2) are one family per .of: Bomb Bloom's rows build on each other, not on Din's Ember's.
bool OwnsOtherOfFamily(const Row& row, const Me& me, std::span<const Row> table, bool element_only) {
    for (const auto& [id, level] : me.owned) {
        if (id == row.id || level <= 0) continue;
        const Row* r = RowOf(table, id);
        if (r != nullptr && r->kind == Kind::item && Family(r->item) == Family(row.item) && r->of == row.of &&
            (!element_only || r->element != kNoElement)) {
            return true;
        }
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
    // (it would arm but never be stored; a held_only row is given and leveled by what I hold, not by its stored row)
    if (have == 0 && me.rows_full && !row.held_only) return 0;
    if (have == 0 && row.kind == Kind::weapon && Used(me, table, Kind::weapon) >= me.weapon_slots) return 0;
    if (have == 0 && row.kind == Kind::ability && Used(me, table, Kind::ability) >= me.ability_slots) return 0;
    if (row.kind == Kind::combo && (!AtMax(row.partner_a, me, table) || !AtMax(row.partner_b, me, table))) return 0;
    if (row.kind != Kind::combo && ReplacedByMine(row.id, me, table)) return 0;
    if (row.kind == Kind::item) {
        if (row.of != 0) {   // (W2 effect row: its weapon row owned, and not replaced by a combo of mine)
            if (me.Owned(row.of) <= 0 || ReplacedByMine(row.of, me, table)) return 0;
        } else if (!me.HasItem(row.item)) {
            return 0;   // (an item I do not have: never offered)
        }
        if (row.element != kNoElement && OwnsOtherOfFamily(row, me, table, true)) return 0;   // (one each)
    }
    std::uint32_t w = row.base_weight;
    if (have > 0) w *= 2;
    if (row.kind == Kind::item && OwnsOtherOfFamily(row, me, table, false)) w *= 2;   // (build into one item)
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

std::string ForceFirst(std::vector<Offer>& offers, std::uint8_t id, const Me& me, std::span<const Row> table) {
    const Row* row = RowOf(table, id);
    if (row == nullptr || row->filler) return "no card row of the roll with that id";
    const std::uint32_t w = Weight(*row, me, table);
    if (w == 0) {
        if ((row->ages & me.age) == 0) return "not for this age";
        const int have = me.Owned(id);
        if (row->kind == Kind::grant ? (row->cap > 0 && have >= row->cap) : have >= row->max_level) {
            return row->held_only ? "held now (the roll offers it only while none is held)" : "at its most";
        }
        return "the roll leaves it out now (slots, items or combos)";
    }
    std::erase_if(offers, [id](const Offer& o) { return o.id == id; });
    offers.insert(offers.begin(), Offer{id, w});
    if (static_cast<int>(offers.size()) > kOffers) offers.resize(kOffers);
    return {};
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
    case ar::Kind::item: return Kind::item;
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
            r.caption = a.caption;
            if (a.kind == ar::Kind::item) {   // (item upgrades P1b: the item it acts on, its element)
                static_assert(static_cast<int>(ar::Item::effect) < kMostItems, "coop_rogue_level: Me::items");
                r.item = static_cast<std::uint8_t>(a.item);
                r.element = a.element == ar::Element::none ? kNoElement : static_cast<std::uint8_t>(1 + static_cast<int>(a.element));
                r.of = IdOf(a.of);   // (W2: an effect row's weapon row; 0 for every other row)
            }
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
        // design-rogue-weapon-upgrades-0144: the arms whose upgrades need them.
        const auto arm = [this](std::uint8_t id, std::uint8_t ages, std::string_view name) {
            Row r{id, Kind::grant, 1, ages, 1, 0, 0, false, name};
            r.base_weight = kArmWeight;
            rows.push_back(r);
        };
        arm(kGrantBiggoron, kAgeAdult, "Biggoron's Sword");
        arm(kGrantHammer, kAgeAdult, "Megaton Hammer");
        arm(kGrantSticks, kAgeChild, "Deku Sticks");
        arm(kGrantBoomerang, kAgeChild, "Boomerang");
        // design-rogue-core-p2-rows-0145 A: the Bottled Fairy (its level: a fairy in a bottle of mine now).
        Row fairy{kGrantFairy, Kind::grant, 1, kAgesBoth, 1, 0, 0, false, "Bottled Fairy"};
        fairy.held_only = true;
        rows.push_back(fairy);
        // build-trial-child-start-0144: Adult Link (child only, once; weight as an arm so it comes up in a run).
        Row adult{kGrantAdult, Kind::grant, 1, kAgeChild, 1, 0, 0, false, "Adult Link"};
        adult.base_weight = kArmWeight;
        adult.caption = "Grow up: adult Link with the Master Sword and the Hylian Shield";
        rows.push_back(adult);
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

Me MeOf(const Picks& p, std::uint8_t age, bool hearts_low, std::span<const std::pair<std::uint8_t, int>> held,
        std::uint32_t items) {
    Me me;
    me.age = age;
    me.items = items;
    me.hearts_low = hearts_low;
    me.rows_full = p.rows.size() >= kMaxPickRows;
    for (const auto& [id, l] : p.rows) {
        if (const Row* r = Find(id); r != nullptr && r->held_only) continue;   // (the fairy: what I hold, not my takes)
        me.owned.emplace_back(id, static_cast<int>(l));
    }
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
        if (party_level - queued_ > kJoinMostPicks) {
            dropped_ = party_level - queued_ - kJoinMostPicks;
            queued_ = party_level - kJoinMostPicks;
        }
    }
    for (int l = queued_ + 1; l <= party_level; ++l) out.push_back(l);
    queued_ = std::max(queued_, party_level);
    return out;
}

std::vector<std::pair<std::uint8_t, int>> GiftsOf(const Picks& p) {
    std::vector<std::pair<std::uint8_t, int>> out;
    for (const auto& [id, level] : p.rows) {
        if (ArsenalId(id) == "ice_arrow") out.emplace_back(kGrantIceArrow, 1);
        const Row* row = Find(id);
        if (row == nullptr || row->kind != Kind::grant || row->filler) continue;
        for (int l = 1; l <= level; ++l) out.emplace_back(id, l);
    }
    return out;
}

// ---- build-trial-ability-abouts-0152: the pick card's line ----

namespace {

// Thousandths as a plain number: 4750 -> "4.75", 3500 -> "3.5", 5000 -> "5".
std::string Thousandths(std::uint32_t v) {
    std::string s = std::to_string(v / 1000);
    if (const std::uint32_t f = v % 1000; f != 0) {
        std::string d = std::to_string(1000 + f).substr(1);
        while (!d.empty() && d.back() == '0') d.pop_back();
        s += "." + d;
    }
    return s;
}

std::string Signed(std::int64_t v) { return (v < 0 ? "-" : "+") + std::to_string(v < 0 ? -v : v) + "%"; }

std::string Hearts(std::uint32_t n) { return std::to_string(n) + (n == 1 ? " heart" : " hearts"); }

// Quarter hearts: 1 -> "1/4 heart", 4 -> "1 heart", 6 -> "1 1/2 hearts".
std::string Quarters(std::uint32_t q) {
    static constexpr std::array<std::string_view, 4> kPart{"", "1/4", "1/2", "3/4"};
    const std::uint32_t whole = q / 4, part = q % 4;
    if (part == 0) return Hearts(whole);
    if (whole == 0) return std::string(kPart[part]) + " heart";
    return std::to_string(whole) + " " + std::string(kPart[part]) + " hearts";
}

// A non-item row's caption with the level's numbers in its {tokens} (coop_rogue_arsenal.h Row::caption). An unknown
// token stays as written (the test finds it).
std::string Fill(std::string_view text, const ar::Row& r, int level) {
    const auto at = [&](const ar::Levels& l) { return ar::At(r, l, level); };
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t close = text[i] == '{' ? text.find('}', i) : std::string_view::npos;
        if (close == std::string_view::npos) {
            out += text[i++];
            continue;
        }
        const std::string_view t = text.substr(i + 1, close - i - 1);
        const std::uint32_t amount = at(r.amount), ward = at(r.ward_ms);
        const std::uint32_t cut = amount < 1000 ? (1000 - amount) / 10 : 0;
        if (t == "cd") out += Thousandths(at(r.cooldown_ms)) + " s";
        else if (t == "n") out += std::to_string(at(r.count));
        else if (t == "s") out += at(r.count) == 1 ? "" : "s";
        else if (t == "pct") out += std::to_string(at(r.pct)) + "%";
        else if (t == "+pct") out += Signed(static_cast<std::int64_t>(at(r.pct)) - 100);
        else if (t == "amt") out += std::to_string(amount);
        else if (t == "amt_s") out += Thousandths(amount) + " s";
        else if (t == "+amt") out += Signed(static_cast<std::int64_t>(amount) - 100);
        else if (t == "less") out += std::to_string(amount < 100 ? 100 - amount : 0) + "%";
        else if (t == "cut") out += std::to_string(cut) + "%";
        else if (t == "cut_opt") out += cut == 0 ? std::string() : ", their timers -" + std::to_string(cut) + "%";
        else if (t == "qh") out += Quarters(amount);
        else if (t == "hearts") out += Hearts(amount);
        else if (t == "reach") out += Thousandths(amount * 100) + " m";
        else if (t == "ward") out += Thousandths(ward) + " s";
        else if (t == "ward_opt") out += ward == 0 ? std::string() : ", then a " + Thousandths(ward) + " s ward";
        else if (t == "every") out += Thousandths(at(r.ward_every_ms)) + " s";
        else if (t == "frozen") out += std::to_string(r.frozen_pct) + "%";
        else if (t == "stunned") out += std::to_string(at(r.pct) * r.stunned_pct / 100) + "%";
        else if (t == "nth") out += std::to_string(r.every_nth);
        else if (t == "foes" || t == "area") {
            std::uint32_t foes = 0, radius_dm = 0;
            for (const CoopRogueCombos::Area& a : CoopRogueCombos::Areas(r, level)) {
                foes = std::max(foes, a.most);
                radius_dm = std::max(radius_dm, a.radius_dm);
            }
            out += t == "foes" ? std::to_string(foes) : Thousandths(radius_dm * 100) + " m";
        }
        else {
            out += text.substr(i, close - i + 1);
        }
        i = close + 1;
    }
    return out;
}

// An item row's on-hit numbers at `level` (its caption is plain words): ": +150%" for a scale row, then in brackets
// how often it acts, how many it makes and its least gap.
std::string HitNumbers(const ar::Row& r, int level) {
    const ar::OnHit& h = r.on_hit;
    const auto at = [&](const ar::Levels& l) { return ar::At(r, l, level); };
    std::string out;
    if (h.block == ar::HitBlock::scale) out += ": " + Signed(static_cast<std::int64_t>(at(h.pct)) - 100);
    std::vector<std::string> parts;
    if (at(h.chance) < 100) parts.push_back(std::to_string(at(h.chance)) + "% of hits");
    else if (ar::At(r, h.chance, 1) < 100) parts.emplace_back("every hit");
    if (h.block == ar::HitBlock::make && at(h.count) > 1) parts.push_back("x" + std::to_string(at(h.count)));
    if (h.block == ar::HitBlock::make && at(h.cooldown_ms) > 0) {
        parts.push_back("at most every " + Thousandths(at(h.cooldown_ms)) + " s");
    }
    for (std::size_t i = 0; i < parts.size(); ++i) out += (i == 0 ? " (" : ", ") + parts[i];
    return parts.empty() ? out : out + ")";
}

std::string Leveled(std::string text, int level, int max_level) {
    return max_level > 1 ? "Lv " + std::to_string(level) + ": " + text : text;
}

std::string_view ArsenalName(std::string_view id) {
    const ar::Row* r = ar::Find(id);
    return r != nullptr ? r->name : id;
}

// A grant's or filler's line at `level` ("" none: its Row::caption or name then).
std::string_view GrantWords(std::uint8_t id, int level) {
    switch (id) {
    case kGrantHeart: return "Max life +1 heart, then your life filled";
    case kGrantMagic: return level <= 1 ? "Gives the magic meter" : "Doubles the magic meter";
    case kGrantDefence: return "Link takes half from enemy hits";
    case kGrantBow: return level <= 1 ? "The Fairy Bow and its arrows" : level == 2 ? "A bigger quiver" : "The biggest quiver";
    case kGrantSlingshot:
        return level <= 1 ? "The Fairy Slingshot and its seeds" : level == 2 ? "A bigger bullet bag" : "The biggest bullet bag";
    case kGrantBombs: return level <= 1 ? "A bomb bag and its bombs" : level == 2 ? "A bigger bomb bag" : "The biggest bomb bag";
    case kGrantDekuShield: return "The Deku Shield to block with";
    case kGrantHylianShield: return "The Hylian Shield to block with";
    case kGrantMirrorShield: return "The Mirror Shield: it blocks and casts back magic";
    case kGrantBiggoron: return "Biggoron's Sword: a two-handed blade that hits hard";
    case kGrantHammer: return "The Megaton Hammer: heavy blows that break rock";
    case kGrantSticks: return "Deku Sticks, as many as you can carry";
    case kGrantBoomerang: return "The Boomerang: it stuns what it strikes";
    case kGrantFairy: return "A fairy in a bottle: it revives Link once";
    case kFillerHeart: return "Fills your life";
    case kFillerMagic: return "Fills your magic";
    case kFillerAmmo: return "Fills all your ammo";
    default: return {};
    }
}

}  // namespace

std::string ArsenalAbout(std::size_t index, int level) {
    if (index >= ar::kRows.size()) return {};
    const ar::Row& r = ar::kRows[index];
    level = ar::ClampLevel(r, level);
    std::string text = r.kind == ar::Kind::item ? std::string(r.caption) + HitNumbers(r, level) : Fill(r.caption, r, level);
    if (text.empty()) text = std::string(r.name);
    if (r.kind == ar::Kind::combo) {
        text += " (replaces " + std::string(ArsenalName(r.partner_a)) + " + " + std::string(ArsenalName(r.partner_b)) + ")";
    }
    return Leveled(std::move(text), level, r.max_level);
}

std::string AboutOf(const Row& row, int level) {
    if (row.kind != Kind::grant && row.id >= 1 && row.id <= ar::kRows.size()) {
        return ArsenalAbout(static_cast<std::size_t>(row.id - 1), level);
    }
    level = std::clamp(level, 1, std::max(row.max_level, 1));
    std::string_view words = GrantWords(row.id, level);
    if (words.empty()) words = !row.caption.empty() ? row.caption : row.name;
    return Leveled(std::string(words), level, row.max_level);
}

}  // namespace CoopRogueLevel
