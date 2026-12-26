// SPDX-License-Identifier: GPL-3.0-or-later
//
// Item upgrades' pure rules (coop_rogue_items.h, design-rogue-item-upgrades-0144 P1a).
#include "coop_rogue_items.h"

#include <algorithm>
#include <cmath>

#include "coop_rogue_effects.h"

namespace CoopRogueItems {

namespace ra = CoopRogueArsenal;

Item ItemOfCause(std::uint8_t cause) {
    switch (cause) {
    case 1: return Item::sword;
    case 2:
    case 3:
    case 4:
    case 5: return Item::bow;
    case 6: return Item::slingshot;
    case 7: return Item::bombs;
    case 8: return Item::nuts;
    case 9: return Item::boomerang;
    case 10: return Item::hookshot;
    case 11: return Item::hammer;
    case 12: return Item::dins_fire;
    default: return Item::none;
    }
}

std::optional<std::uint8_t> ShotCauseOfWord(std::uint32_t strength) {
    switch (static_cast<std::uint8_t>(strength & 0xffu)) {
    case kStrikeArrow: return std::uint8_t{2};
    case kStrikeSeed: return std::uint8_t{6};
    case kStrikeNut: return std::uint8_t{8};
    default: return std::nullopt;
    }
}

std::uint32_t CauseMaskOf(std::uint8_t cause) {
    const Item item = ItemOfCause(cause);
    std::uint32_t mask = 0;
    if (item == Item::none) return mask;
    for (std::uint8_t c = 1; c <= 12; ++c) {
        if (ItemOfCause(c) == item) mask |= 1u << c;
    }
    return mask;
}

Item ItemOfWeapon(std::uint32_t weapon) {
    if (weapon == kWeaponHammer) return Item::hammer;
    if (weapon == kWeaponStick) return Item::stick;
    if (weapon >= kWeaponKokiri && weapon <= kWeaponBroken) return Item::sword;
    return Item::none;  // (not known: the sword rows log and do nothing, design P1a fallback)
}

const char* NameOf(Item item) {
    switch (item) {
    case Item::none: return "none";
    case Item::sword: return "sword";
    case Item::hammer: return "hammer";
    case Item::stick: return "stick";
    case Item::boomerang: return "boomerang";
    case Item::hookshot: return "hookshot";
    case Item::bow: return "bow";
    case Item::slingshot: return "slingshot";
    case Item::bombs: return "bombs";
    case Item::nuts: return "nuts";
    case Item::shield: return "shield";
    case Item::dins_fire: return "dins_fire";
    case Item::nayrus_love: return "nayrus_love";
    case Item::kokiri_sword: return "kokiri_sword";
    case Item::master_sword: return "master_sword";
    case Item::great_sword: return "great_sword";
    case Item::effect: return "effect";
    }
    return "?";
}

Item Attribute(const Hit& h) {
    if (h.runner_made || !h.target_enemy) {
        return Item::none;
    }
    if (h.shot_cause) {
        return ItemOfCause(*h.shot_cause);
    }
    if (h.by_our_link) {
        return ItemOfWeapon(h.weapon);
    }
    return Item::none;
}

bool AnyZeroRow(std::span<const Owned> owned) {
    for (const Owned& o : owned) {
        if (o.row != nullptr && IsZeroItem(o.row->item)) return true;
    }
    return false;
}

bool ZeroTakes::Took(std::uint64_t life, std::uint64_t print, std::int32_t sum, bool replay) {
    if (life == 0 || print == 0) return false;
    const auto it = prints_.find(life);
    if (it == prints_.end()) {
        if (prints_.size() >= kMaxLives) prints_.clear();
        prints_.emplace(life, print);
        return false;
    }
    const bool moved = it->second != print;
    it->second = print;
    return moved && sum <= 0 && !replay;
}

Item AttributeZero(const ZeroHit& h) {
    if (h.on_our_link) {
        if (!h.attacker_enemy) return Item::none;
        return h.nayru_up ? Item::nayrus_love : Item::shield;
    }
    if (!h.target_enemy || !h.shot_cause) return Item::none;
    const Item item = ItemOfCause(*h.shot_cause);
    return item == Item::hookshot || item == Item::nuts ? item : Item::none;
}

namespace {
std::uint64_t Mix(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
}  // namespace

std::uint64_t Seed(std::uint64_t run_seed, std::uint32_t player, std::uint64_t life, std::uint64_t frame) {
    return Mix(Mix(Mix(run_seed) ^ player) ^ life) ^ Mix(frame);
}

bool Roll(std::uint64_t seed, std::uint64_t salt, std::uint32_t chance) {
    if (chance >= 100) return true;
    if (chance == 0) return false;
    return Mix(seed ^ Mix(salt)) % 100 < chance;
}

Loadout::Armed Loadout::Arm(std::string_view id, int level, bool dev) {
    const Row* row = ra::Find(id);
    if (row == nullptr) return Armed::unknown;
    if (row->kind != ra::Kind::item) return Armed::not_item;
    if (!row->live && !(dev && row->trial)) return Armed::not_live;
    const int l = ra::ClampLevel(*row, level);
    for (Owned& o : owned_) {
        if (o.row == row) {
            o.level = l;
            return Armed::ok;
        }
    }
    owned_.push_back(Owned{row, l});
    return Armed::ok;
}

int Loadout::Level(std::string_view id) const {
    for (const Owned& o : owned_) {
        if (o.row->id == id) return o.level;
    }
    return 0;
}

std::string Loadout::Show() const {
    std::string s;
    for (const Owned& o : owned_) {
        s += (s.empty() ? "" : ", ") + std::string(o.row->id) + " " + std::to_string(o.level);
    }
    return s;
}

bool Covered(const Row& row, Item item, std::uint32_t weapon, std::string_view of) {
    if (row.item == Item::effect || item == Item::effect) {
        return (row.item == item || (item == Item::effect && row.kit != 0)) && !of.empty() && row.of == of;
    }
    return ra::Covers(row.item, item, weapon);
}

bool Acts(const Row& row, Item item, Blow blow) {
    const auto& h = row.on_hit;
    return Covered(row, item, blow.weapon, blow.of) && (!h.spin_only || IsSpin(blow.word)) &&
           (!h.finisher_only || IsFinisher(blow.word));
}

std::vector<Owned> Effects(std::span<const Owned> owned, Item item, std::uint32_t weapon, std::string_view of) {
    std::vector<Owned> out;
    for (const HitBlock b : {HitBlock::scale, HitBlock::make, HitBlock::cond}) {
        for (const Owned& o : owned) {
            if (o.row != nullptr && item != Item::none && Covered(*o.row, item, weapon, of) &&
                o.row->on_hit.block == b) {
                out.push_back(o);
            }
        }
    }
    return out;
}

std::optional<SwordWave> WaveOf(std::span<const Owned> owned, std::uint32_t weapon) {
    for (const Owned& o : Effects(owned, Item::sword, weapon)) {
        const auto& h = o.row->on_hit;
        if (h.block == HitBlock::cond && !h.on_attacker && !h.spin_only && !h.finisher_only &&
            o.row->element != ra::Element::none) {
            return SwordWave{o.row, ra::At(*o.row, h.chance, o.level)};
        }
    }
    return std::nullopt;
}

std::int32_t Scale(std::span<const Owned> owned, Item item, std::int32_t sum, std::vector<const Row*>* said,
                   Blow blow, std::uint32_t* carry) {
    if (sum <= 0) return sum;
    for (const Owned& o : Effects(owned, item, blow.weapon, blow.of)) {
        if (o.row->on_hit.block != HitBlock::scale || !Acts(*o.row, item, blow)) continue;
        const std::int32_t was = sum;
        const std::uint32_t pct = ra::At(*o.row, o.row->on_hit.pct, o.level);
        if (o.row->kit != 0 && carry != nullptr) {
            const std::uint64_t total = std::uint64_t{static_cast<std::uint32_t>(sum)} * pct + *carry % 100;
            *carry = static_cast<std::uint32_t>(total % 100);
            sum = static_cast<std::int32_t>(std::min<std::uint64_t>(total / 100, 2147483647u));
        } else {
            sum = CoopRogueEffects::Scaled(sum, pct);
        }
        if (said != nullptr && sum != was) said->push_back(o.row);
    }
    return sum;
}

std::uint32_t OfPct(std::span<const Owned> owned, std::string_view of) {
    std::uint32_t pct = 100;
    if (of.empty()) return pct;
    const Blow blow{kWeaponNone, 0, of};
    for (const Owned& o : Effects(owned, Item::effect, kWeaponNone, of)) {
        if (o.row->on_hit.block != HitBlock::scale || !Acts(*o.row, Item::effect, blow)) continue;
        pct = pct * ra::At(*o.row, o.row->on_hit.pct, o.level) / 100;
    }
    return pct;
}

bool NeedsWord(std::span<const Owned> owned, Item item, std::uint32_t weapon) {
    for (const Owned& o : owned) {
        if (o.row != nullptr && item != Item::none && Covered(*o.row, item, weapon) &&
            (o.row->on_hit.spin_only || o.row->on_hit.finisher_only)) {
            return true;
        }
    }
    return false;
}

bool Strikes(std::span<const Owned> owned, Item item, std::uint32_t weapon, std::string_view of) {
    for (const Owned& o : owned) {
        if (o.row != nullptr && item != Item::none && Covered(*o.row, item, weapon, of) &&
            (o.row->on_hit.block == HitBlock::make || o.row->on_hit.block == HitBlock::cond)) {
            return true;
        }
    }
    return false;
}

Strike Plan(std::span<const Owned> owned, Item item, Blow blow, std::uint64_t seed) {
    Strike s;
    std::uint64_t salt = 0;
    for (const Owned& o : Effects(owned, item, blow.weapon, blow.of)) {
        const auto& h = o.row->on_hit;
        ++salt;
        if (h.block == HitBlock::scale || !Acts(*o.row, item, blow)) continue;
        if (!Roll(seed, salt, ra::At(*o.row, h.chance, o.level))) continue;
        if (h.block == HitBlock::make) {
            s.makes.push_back(Strike::Make{o.row, o.level, ra::At(*o.row, h.count, o.level)});
        } else if (h.block == HitBlock::cond) {
            s.conds.push_back(Strike::Cond{o.row, o.level, h.cond_type});
        }
    }
    return s;
}

std::vector<Vec3> Places(const Vec3& at, std::uint32_t count, std::uint32_t ring_dm) {
    std::vector<Vec3> out;
    if (ring_dm == 0) {
        out.assign(count, at);
        return out;
    }
    const float r = static_cast<float>(ring_dm) / 10.0f;
    constexpr float kTau = 6.28318530718f;
    for (std::uint32_t k = 0; k < count; ++k) {
        const float a = kTau * static_cast<float>(k) / static_cast<float>(count);
        out.push_back(Vec3{at[0] + r * std::cos(a), at[1], at[2] + r * std::sin(a)});
    }
    return out;
}

std::uint64_t Spins::Key(std::uint64_t now_ms) {
    if (last_ms_ == 0 || now_ms < last_ms_ || now_ms - last_ms_ > gap_ms_) {
        ++seq_;
    }
    last_ms_ = now_ms == 0 ? 1 : now_ms;
    return seq_;
}

bool Gate::Cond(std::uint64_t life, bool active, std::uint64_t now_ms) {
    if (active) return false;
    if (const auto it = cond_ms_.find(life); it != cond_ms_.end() && now_ms - it->second < kCondCooldownMs) {
        return false;
    }
    cond_ms_[life] = now_ms;
    return true;
}

bool Gate::Make(std::string_view row, std::uint64_t shot, std::uint32_t limit, std::uint32_t cooldown_ms,
                std::uint64_t now_ms) {
    for (auto it = shots_.begin(); it != shots_.end();) {
        it = now_ms - it->second.last_ms > kShotKeepMs ? shots_.erase(it) : std::next(it);
    }
    if (cooldown_ms != 0) {
        if (const auto it = made_ms_.find(row); it != made_ms_.end() && now_ms - it->second < cooldown_ms) {
            return false;
        }
    }
    Uses& u = shots_[{row, shot}];
    u.last_ms = now_ms;
    if (u.n >= (limit == 0 ? 1 : limit)) return false;
    ++u.n;
    made_ms_[row] = now_ms;
    return true;
}

void Gate::Clear() {
    cond_ms_.clear();
    shots_.clear();
    made_ms_.clear();
}

namespace {
std::vector<std::string_view> Words(std::string_view text) {
    std::vector<std::string_view> w;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') ++i;
        const std::size_t s = i;
        while (i < text.size() && text[i] != ' ') ++i;
        if (i > s) w.push_back(text.substr(s, i - s));
    }
    return w;
}
std::optional<int> Number(std::string_view s, int lo, int hi) {
    if (s.empty() || s.size() > 2) return std::nullopt;
    int v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + (c - '0');
    }
    if (v < lo || v > hi) return std::nullopt;
    return v;
}
}  // namespace

std::optional<Command> ParseCommand(std::string_view text) {
    const auto w = Words(text);
    if (w.size() < 2 || w[0] != "/rogue" || (w[1] != "item" && w[1] != "cond")) return std::nullopt;
    Command c;
    if (w[1] == "cond") {
        const auto t = w.size() == 3 ? Number(w[2], 0, 16) : std::nullopt;
        if (t) {
            c.kind = Command::Kind::cond;
            c.type = *t;
        }
        return c;
    }
    if (w.size() == 3 && w[2] == "off") {
        c.kind = Command::Kind::off;
        return c;
    }
    if (w.size() < 3 || w.size() > 4) return c;
    c.id = std::string(w[2]);
    if (w.size() == 4) {
        const auto l = Number(w[3], 1, 3);
        if (!l) return c;
        c.level = *l;
    }
    c.kind = Command::Kind::item;
    return c;
}

std::string Usage() {
    std::string ids;
    for (const Row& r : ra::kRows) {
        if (r.kind == ra::Kind::item) ids += (ids.empty() ? "" : ", ") + std::string(r.id) + (r.trial ? " (trial)" : "");
    }
    return "rogue: /rogue item <id> [1-3], /rogue item off, /rogue cond <0-16> (the nearest enemy); items: " + ids;
}

}  // namespace CoopRogueItems
