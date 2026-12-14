// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the grants that are not weapons (coop_rogue_grants.h; design-rogue-levelup P3).
#include "coop_rogue_grants.h"

#include <algorithm>
#include <deque>
#include <mutex>

#include "coop/host/game_items.hpp"
#include "coop_cheat_give.h"
#include "coop_rogue_level.h"

namespace CoopRogueGrants {
namespace {

namespace lv = CoopRogueLevel;
using coop::host::FlagKey;
using coop::protocol::FlagEntry;
using coop::protocol::FlagKind;

constexpr std::string_view kLife = "PlayerStatus.Life", kMaxLife = "PlayerStatus.MaxLife";
constexpr std::string_view kMP = "PlayerStatus.MP", kMPMax = "PlayerStatus.MPMax";
constexpr int kHeldEveryFrames = 30;   // the held view is read this often while a run is on

// One ammo of the ammo refill: its count, the flag that says it was got once, and its capacity's member name (the
// capacity struct's member, item_grants' "0xf80f8077.<member>").
struct Ammo {
    std::string_view count, got, member;
};
constexpr Ammo kAmmo[] = {
    {"PouchData.Item_Arrow_Normal.StockNum", "IsGet.Item_Arrow_Normal", "Arrow"},
    {"PouchData.Item_DekuSeed.StockNum", "IsGet.Item_DekuSeed", "DekuSeed"},
    {"PouchData.Item_Bomb.StockNum", "IsGet.Item_Bomb", "Bomb"},
    {"PouchData.Item_DekuNut.StockNum", "IsGet.Item_DekuNut", "DekuNut"},
    {"PouchData.Item_DekuStick.StockNum", "IsGet.Item_DekuStick", "DekuStick"},
};

std::string Add(const std::string& so_far, const std::string& what) {
    return so_far.empty() ? what : so_far + "; " + what;
}

std::optional<std::int32_t> ReadInt(coop::host::FlagStore& game, std::uint32_t hash) {
    const auto e = game.read(FlagKey(hash, 0));
    if (!e) return std::nullopt;
    return static_cast<std::int32_t>(e->value);
}
std::optional<std::int32_t> ReadInt(coop::host::FlagStore& game, std::string_view name) {
    return ReadInt(game, coop::host::flag_hash(name));
}
bool Has(coop::host::FlagStore& game, std::string_view name) { return ReadInt(game, name).value_or(0) > 0; }

// The capacity flag of an ammo (found in item_grants by its name; the struct's own name is not known).
std::optional<coop::host::ItemGrant> CapacityOf(std::string_view member) {
    const std::string want = "0xf80f8077." + std::string(member);
    for (const auto& g : coop::host::all_item_grants()) {
        if (g.name == want) return g;
    }
    return std::nullopt;
}

// Writes Int `name` = `value` (unless already) into `store`; adds "name was -> now" to `out`.
bool Set(coop::host::FlagStore& store, std::string_view name, std::int32_t value, Result& out) {
    const std::uint32_t hash = coop::host::flag_hash(name);
    const auto now = store.read(FlagKey(hash, 0));
    if (!now || now->kind != FlagKind::int32) {
        out.text = Add(out.text, std::string(name) + ": not readable");
        return false;
    }
    const auto was = static_cast<std::int32_t>(now->value);
    if (was == value) return true;
    if (!store.write(FlagEntry(FlagKey(hash, 0), FlagKind::int32, static_cast<std::uint32_t>(value)))) {
        out.text = Add(out.text, std::string(name) + ": write failed (no Link in play?)");
        return false;
    }
    out.changed = true;
    out.text = Add(out.text, std::string(name) + " " + std::to_string(was) + " -> " + std::to_string(value));
    return true;
}

// `to` = `from`'s value (Life = MaxLife, MP = MPMax).
bool Fill(coop::host::FlagStore& store, std::string_view to, std::string_view from, Result& out) {
    const auto most = ReadInt(store, from);
    if (!most) {
        out.text = Add(out.text, std::string(from) + ": not readable");
        return false;
    }
    return Set(store, to, *most, out);
}

void Gift(coop::host::FlagStore& store, std::string_view name, Result& out) {
    const auto r = CoopCheatGive::Give(store, name);
    out.ok = out.ok && r.ok;
    out.changed = out.changed || r.changed;
    out.text = Add(out.text, r.text);
}

std::string NameOf(std::uint8_t id) {
    const lv::Row* r = lv::Find(id);
    return r != nullptr ? std::string(r->name) : "row " + std::to_string(id);
}

struct Queued {
    std::uint8_t id = 0;
    int level = 0;
    int tries = 0;
};

struct State {
    std::mutex mutex;
    bool on = false;
    std::deque<Queued> queue;
    Held held;
    int frames = 0;
};
State& The() {
    static State s;
    return s;
}

}  // namespace

std::vector<std::string_view> FlagsOf(std::uint8_t id, int level) {
    switch (id) {
    case lv::kGrantHeart:
        return {kMaxLife, kLife};
    case lv::kGrantMagic:
        if (level == 1) return {"PouchData.Item_FairyBless_MP.StockNum"};
        if (level == 2) return {"PouchData.Item_FairyBless_MPDouble.StockNum"};
        return {};
    case lv::kGrantDefence:
        return {"PouchData.Item_FairyBless_DefenseDouble.StockNum", "PlayerStatus.IsDefenseUP"};
    case lv::kGrantBow:
        if (level == 1) return {"PouchData.Weapon_Range_Bow.StockNum"};
        if (level == 2) return {"PouchData.Item_Quiver_Medium.StockNum"};
        if (level == 3) return {"PouchData.Item_Quiver_Large.StockNum"};
        return {};
    case lv::kGrantSlingshot:
        if (level == 1) return {"PouchData.Weapon_Range_SlingShot.StockNum"};
        if (level == 2) return {"PouchData.Item_BulletBag_Medium.StockNum"};
        if (level == 3) return {"PouchData.Item_BulletBag_Large.StockNum"};
        return {};
    case lv::kGrantBombs:
        if (level == 1) return {"PouchData.Item_BombBag_Small.StockNum"};
        if (level == 2) return {"PouchData.Item_BombBag_Medium.StockNum"};
        if (level == 3) return {"PouchData.Item_BombBag_Large.StockNum"};
        return {};
    case lv::kGrantDekuShield:
        return {"PouchData.Weapon_Shield_Deku.StockNum"};
    case lv::kGrantHylianShield:
        return {"PouchData.Weapon_Shield_Hylian.StockNum"};
    case lv::kGrantMirrorShield:
        return {"PouchData.Weapon_Shield_Mirror.StockNum"};
    default:
        return {};
    }
}

Result Apply(coop::host::FlagStore& store, std::uint8_t id, int level) {
    Result out;
    out.ok = true;
    switch (id) {
    case lv::kGrantHeart:
        // One more heart (the gift's own +4 quarters, never past the game's most), then the hearts filled to it.
        Gift(store, kMaxLife, out);
        if (out.ok) out.ok = Fill(store, kLife, kMaxLife, out);
        return out;
    case lv::kFillerHeart:
        out.ok = Fill(store, kLife, kMaxLife, out);
        return out;
    case lv::kFillerMagic:
        // (no meter: nothing to fill, done)
        if (ReadInt(store, kMPMax).value_or(0) > 0) out.ok = Fill(store, kMP, kMPMax, out);
        return out;
    case lv::kFillerAmmo:
        for (const Ammo& a : kAmmo) {
            if (!Has(store, a.got)) continue;   // (an ammo never got has no room)
            const auto cap = CapacityOf(a.member);
            const auto most = cap ? ReadInt(store, cap->hash) : std::nullopt;
            if (!most || *most <= 0) continue;
            out.ok = Set(store, a.count, *most, out) && out.ok;
        }
        return out;
    default:
        break;
    }
    const auto flags = FlagsOf(id, level);
    if (flags.empty()) {
        out.ok = false;
        out.text = "no gift for " + NameOf(id) + " level " + std::to_string(level);
        return out;
    }
    for (const auto name : flags) Gift(store, name, out);
    return out;
}

int HeldLevel(coop::host::FlagStore& game, std::uint8_t id) {
    switch (id) {
    case lv::kGrantHeart: {
        const lv::Row* r = lv::Find(id);
        return ReadInt(game, kMaxLife).value_or(0) >= coop::host::kMostMaxLife && r != nullptr ? r->max_level : 0;
    }
    case lv::kGrantMagic:
        return Has(game, "PouchData.Item_FairyBless_MPDouble.StockNum") ? 2
               : Has(game, "PouchData.Item_FairyBless_MP.StockNum")    ? 1
                                                                        : 0;
    case lv::kGrantDefence:
        return Has(game, "PouchData.Item_FairyBless_DefenseDouble.StockNum") || Has(game, "PlayerStatus.IsDefenseUP")
                   ? 1
                   : 0;
    case lv::kGrantBow:
    case lv::kGrantSlingshot:
    case lv::kGrantBombs:
        for (int level = 3; level >= 1; --level) {
            const auto f = FlagsOf(id, level);
            if (!f.empty() && Has(game, f.front())) return level;
        }
        return 0;
    case lv::kGrantDekuShield:
    case lv::kGrantHylianShield:
    case lv::kGrantMirrorShield:
        return Has(game, FlagsOf(id, 1).front()) ? 1 : 0;
    default:
        return 0;
    }
}

bool HeartsLow(coop::host::FlagStore& game) {
    const auto life = ReadInt(game, kLife), most = ReadInt(game, kMaxLife);
    return life && most && *most > 0 && *life * 2 <= *most;
}

void SetOn(bool on) {
    State& s = The();
    std::lock_guard lock(s.mutex);
    if (s.on == on) return;
    s.on = on;
    s.queue.clear();
    s.held = Held{};
    s.frames = 0;
}

void Queue(std::uint8_t id, int level) {
    State& s = The();
    std::lock_guard lock(s.mutex);
    if (s.on) s.queue.push_back({id, level, 0});
}

Held Snapshot() {
    State& s = The();
    std::lock_guard lock(s.mutex);
    return s.held;
}

bool Wanted() {
    State& s = The();
    std::lock_guard lock(s.mutex);
    return s.on;
}

std::vector<std::string> Frame(coop::host::FlagStore& game, CoopCheatGive::LinkLife* link) {
    std::vector<std::string> lines;
    State& s = The();
    std::deque<Queued> todo;
    bool refresh = false;
    {
        std::lock_guard lock(s.mutex);
        if (!s.on) return lines;
        todo.swap(s.queue);
        refresh = !s.held.known || s.frames++ % kHeldEveryFrames == 0 || !todo.empty();
    }
    CoopCheatGive::LinkBackedFlags store(game, link);
    std::deque<Queued> again;
    for (Queued q : todo) {
        const Result r = Apply(store, q.id, q.level);
        const std::string what = "rogue: grant " + NameOf(q.id) + " lv " + std::to_string(q.level);
        if (r.ok || r.changed) {
            lines.push_back(what + ": " + (r.ok ? "" : "PARTLY given: ") + (r.text.empty() ? "no change" : r.text));
        } else if (++q.tries < kTries) {
            again.push_back(q);   // (nothing written: no Link yet, a load; a later frame)
        } else {
            lines.push_back(what + ": NOT given after " + std::to_string(kTries) + " frames: " + r.text);
        }
    }
    Held held;
    if (refresh) {
        held.known = true;
        held.hearts_low = HeartsLow(game);
        for (const lv::Row& row : lv::Table()) {
            if (row.kind != lv::Kind::grant || row.filler) continue;
            if (const int l = HeldLevel(game, row.id); l > 0) held.levels.emplace_back(row.id, l);
        }
    }
    std::lock_guard lock(s.mutex);
    if (!s.on) return lines;   // (the run ended meanwhile: nothing kept)
    for (auto it = again.rbegin(); it != again.rend(); ++it) s.queue.push_front(*it);
    if (refresh) s.held = std::move(held);
    return lines;
}

}  // namespace CoopRogueGrants
