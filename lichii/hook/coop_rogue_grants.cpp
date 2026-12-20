// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the grants that are not weapons (coop_rogue_grants.h; design-rogue-levelup P3).
#include "coop_rogue_grants.h"

#include <algorithm>
#include <deque>
#include <iterator>
#include <mutex>
#include <utility>

#include "coop/host/game_items.hpp"
#include "coop_cheat_give.h"
#include "coop_rogue_arsenal.h"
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
constexpr Ammo kSticks{"PouchData.Item_DekuStick.StockNum", "IsGet.Item_DekuStick", "DekuStick"};
constexpr Ammo kAmmo[] = {
    {"PouchData.Item_Arrow_Normal.StockNum", "IsGet.Item_Arrow_Normal", "Arrow"},
    {"PouchData.Item_DekuSeed.StockNum", "IsGet.Item_DekuSeed", "DekuSeed"},
    {"PouchData.Item_Bomb.StockNum", "IsGet.Item_Bomb", "Bomb"},
    {"PouchData.Item_DekuNut.StockNum", "IsGet.Item_DekuNut", "DekuNut"},
    kSticks,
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

// An ammo to its capacity; one never got has no room (nothing to do, true).
bool FillAmmo(coop::host::FlagStore& store, const Ammo& a, Result& out) {
    if (!Has(store, a.got)) return true;
    const auto cap = CapacityOf(a.member);
    const auto most = cap ? ReadInt(store, cap->hash) : std::nullopt;
    if (!most || *most <= 0) return true;
    return Set(store, a.count, *most, out);
}

// Writes flag `hash` (`name` for the log) of `kind` = `value` (unless already) into `store`.
bool SetKind(coop::host::FlagStore& store, const std::string& name, std::uint32_t hash, FlagKind kind,
             std::uint32_t value, Result& out) {
    const auto now = store.read(FlagKey(hash, 0));
    if (!now || now->kind != kind) {
        out.text = Add(out.text, name + ": not readable");
        return false;
    }
    if (now->value == value) return true;
    if (!store.write(FlagEntry(FlagKey(hash, 0), kind, value))) {
        out.text = Add(out.text, name + ": write failed");
        return false;
    }
    out.changed = true;
    out.text = Add(out.text, name + " set");
    return true;
}

void Gift(coop::host::FlagStore& store, std::string_view name, Result& out);

// The Bottled Fairy (design-rogue-core-p2-rows-0145 A), into the game's own bottle flags (game_items letters::kBottles).
// A bottle of mine holding a fairy already: nothing. Else my first owned empty bottle gets it; else my first slot not
// owned becomes a bottle as the game's slot unit (rewards::units(bottle): PouchData.Bottle<X>.StockNum + IsValid) and
// gets it. A bottle holding anything else is never touched; every slot owned and full: not given.
constexpr std::string_view kBottleStock[] = {"PouchData.BottleA.StockNum", "PouchData.BottleB.StockNum",
                                             "PouchData.BottleC.StockNum", "PouchData.BottleD.StockNum",
                                             "PouchData.BottleE.StockNum"};
static_assert(std::size(kBottleStock) == coop::host::letters::kBottles.size());

std::string SlotName(std::size_t i) { return "Bottle" + std::string(1, static_cast<char>('A' + i)); }

// Where a fairy can go (rca-fairy-grant-not-readable-0144): the ONLY reader of the bottles for the Bottled Fairy row, so
// the offer (HeldLevel) and the grant (GiveFairy) answer the same. held: an owned bottle holds a fairy. room: my first
// owned empty bottle, else my first slot not owned (new_bottle). full: every slot owned, none empty. unreadable: a
// bottle's IsValid or contents could not be read (then nothing is offered and nothing written).
struct Room {
    enum class Is { held, room, full, unreadable } is = Is::unreadable;
    std::size_t slot = 0;
    bool new_bottle = false;
    std::string why;   // (unreadable: which; held: which)
};
Room FairyRoom(coop::host::FlagStore& store) {
    namespace lt = coop::host::letters;
    int empty = -1, free_slot = -1;
    for (std::size_t i = 0; i < lt::kBottles.size(); ++i) {
        const auto valid = store.read(FlagKey(lt::kBottles[i].valid, 0));
        const auto item = store.read(FlagKey(lt::kBottles[i].item, 0));
        if (!valid || valid->kind != FlagKind::boolean || !item || item->kind != FlagKind::uint32) {
            return {Room::Is::unreadable, i, false, SlotName(i) + ": not readable"};
        }
        const bool owned = valid->value != 0;
        if (owned && item->value == coop::host::kBottledFairy) {
            return {Room::Is::held, i, false, SlotName(i) + " already holds a fairy"};
        }
        if (owned && item->value == lt::kEmpty && empty < 0) empty = static_cast<int>(i);
        if (!owned && free_slot < 0) free_slot = static_cast<int>(i);
    }
    if (empty >= 0) return {Room::Is::room, static_cast<std::size_t>(empty), false, {}};
    if (free_slot >= 0) return {Room::Is::room, static_cast<std::size_t>(free_slot), true, {}};
    return {Room::Is::full, 0, false, "every bottle holds something: no room for a fairy"};
}

// The write order of a new bottle: its contents first (an unowned slot's contents is seen by nobody: the game and
// bottled_fairy need IsValid), then the slot unit's StockNum, then IsValid. A step that fails leaves no empty bottle the
// next try would skip: FairyRoom finds the same slot again and the done writes are already at their values.
bool GiveFairy(coop::host::FlagStore& store, Result& out) {
    namespace lt = coop::host::letters;
    const Room room = FairyRoom(store);
    switch (room.is) {
    case Room::Is::held:
        out.text = Add(out.text, room.why);
        return true;
    case Room::Is::full:
    case Room::Is::unreadable:
        out.text = Add(out.text, room.why);
        return false;
    case Room::Is::room:
        break;
    }
    const auto& b = lt::kBottles[room.slot];
    const std::string at = SlotName(room.slot);
    if (!SetKind(store, at + ".BottleItem = Fairy", b.item, FlagKind::uint32, coop::host::kBottledFairy, out)) {
        return false;
    }
    if (!room.new_bottle) return true;   // (an owned empty bottle: its contents only)
    Gift(store, kBottleStock[room.slot], out);   // (the slot unit, as the game's own bottle get)
    if (!out.ok) return false;
    return SetKind(store, at + ".IsValid", b.valid, FlagKind::boolean, 1, out);
}

void Gift(coop::host::FlagStore& store, std::string_view name, Result& out) {
    const auto r = CoopCheatGive::Give(store, name);
    out.ok = out.ok && r.ok;
    out.changed = out.changed || r.changed;
    out.text = Add(out.text, r.text);
}

std::string NameOf(std::uint8_t id) {
    if (id == lv::kGrantIceArrow) return "Ice Arrows";   // (a gift id, no row of the roll's table)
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
    bool age_up = false;   // build-trial-child-start-0144: Adult Link given, the age change not taken yet (TakeAgeUp)
};
State& The() {
    static State s;
    return s;
}

}  // namespace

bool EnumBackedFlags::IsBottleItem(FlagKey key) {
    if (key.kind != coop::protocol::FlagKeyKind::named || key.index != 0) return false;
    for (const auto& b : coop::host::letters::kBottles) {
        if (b.item == key.hash) return true;
    }
    return false;
}

std::optional<FlagEntry> EnumBackedFlags::read(FlagKey key) {
    if (!IsBottleItem(key)) return inner_.read(key);
    const auto v = get_ ? get_(key.hash) : std::nullopt;
    if (!v) return std::nullopt;
    return FlagEntry(key, FlagKind::uint32, *v);
}

bool EnumBackedFlags::write(const FlagEntry& entry) {
    if (!IsBottleItem(entry.key)) return inner_.write(entry);
    if (entry.kind != FlagKind::uint32 || !set_) return false;
    if (get_ && get_(entry.key.hash) == std::optional<std::uint32_t>{entry.value}) return true;
    return set_(entry.key.hash, entry.value);
}

bool EnumBackedFlags::write_exact(const FlagEntry& entry) {
    return IsBottleItem(entry.key) ? write(entry) : inner_.write_exact(entry);
}

bool EnumBackedFlags::write_load_back(const FlagEntry& entry) {
    return IsBottleItem(entry.key) ? write(entry) : inner_.write_load_back(entry);
}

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
    case lv::kGrantIceArrow:   // (P2c: the arsenal row ice_arrow's pick; the item the bow fires them with)
        return {"PouchData.Item_Arrow_Ice.StockNum"};
    case lv::kGrantBiggoron:
        return {"PouchData.Weapon_Sword_Biggoron.StockNum"};
    case lv::kGrantHammer:
        return {"PouchData.Item_Hammer.StockNum"};
    case lv::kGrantSticks:   // (held = got once: sticks used up do not bring the row back)
        if (level == 1) return {kSticks.got, kSticks.count};
        return {};
    case lv::kGrantBoomerang:
        return {"PouchData.Item_Boomerang.StockNum"};
    case lv::kGrantAdult:   // (build-trial-child-start-0144: the adult kit's sword and shield; the age: TakeAgeUp)
        if (level == 1) return {"PouchData.Weapon_Sword_Master.StockNum", "PouchData.Weapon_Shield_Hylian.StockNum"};
        return {};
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
        for (const Ammo& a : kAmmo) out.ok = FillAmmo(store, a, out) && out.ok;
        return out;
    case lv::kGrantFairy:
        out.ok = GiveFairy(store, out) && out.ok;
        return out;
    case lv::kGrantSticks:
        // The first stick's flag brings the capacity (item_grants: 10); then the sticks to it.
        if (level == 1) {
            Gift(store, kSticks.got, out);
            if (out.ok) out.ok = FillAmmo(store, kSticks, out);
            return out;
        }
        break;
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
    case lv::kGrantFairy:   // (offered only while the grant has room: held, full or unreadable is not offered)
        return FairyRoom(game).is == Room::Is::room ? 0 : 1;
    case lv::kGrantDekuShield:
    case lv::kGrantHylianShield:
    case lv::kGrantMirrorShield:
    case lv::kGrantBiggoron:
    case lv::kGrantHammer:
    case lv::kGrantSticks:
    case lv::kGrantBoomerang:
        return Has(game, FlagsOf(id, 1).front()) ? 1 : 0;
    default:
        return 0;
    }
}

std::vector<std::string_view> ItemFlagsOf(std::uint8_t item) {
    using I = CoopRogueArsenal::Item;
    switch (static_cast<I>(item)) {
    case I::sword:
        return {"PouchData.Weapon_Sword_Kokiri.StockNum", "PouchData.Weapon_Sword_Master.StockNum",
                "PouchData.Weapon_Sword_Biggoron.StockNum", "PouchData.Weapon_Sword_Giant.StockNum"};
    case I::hammer: return {"PouchData.Item_Hammer.StockNum"};
    case I::stick: return {"PouchData.Item_DekuStick.StockNum"};
    case I::boomerang: return {"PouchData.Item_Boomerang.StockNum"};
    case I::hookshot: return {"PouchData.Item_Hookshot.StockNum", "PouchData.Item_Longshot.StockNum"};
    case I::bow: return {"PouchData.Weapon_Range_Bow.StockNum"};
    case I::slingshot: return {"PouchData.Weapon_Range_SlingShot.StockNum"};
    case I::bombs:   // (a bag holds the bombs; bombchus are their own)
        return {"PouchData.Item_BombBag_Small.StockNum", "PouchData.Item_BombBag_Medium.StockNum",
                "PouchData.Item_BombBag_Large.StockNum", "PouchData.Item_Bombchu.StockNum"};
    case I::nuts: return {"PouchData.Item_DekuNut.StockNum"};
    case I::shield:
        return {"PouchData.Weapon_Shield_Deku.StockNum", "PouchData.Weapon_Shield_Hylian.StockNum",
                "PouchData.Weapon_Shield_Mirror.StockNum"};
    case I::dins_fire: return {"PouchData.Item_DinFire.StockNum"};
    case I::nayrus_love: return {"PouchData.Item_NayruLove.StockNum"};
    // design-rogue-weapon-upgrades-0144 section 3: the named swords, by their own StockNum.
    case I::kokiri_sword: return {"PouchData.Weapon_Sword_Kokiri.StockNum"};
    case I::master_sword: return {"PouchData.Weapon_Sword_Master.StockNum"};
    case I::great_sword: return {"PouchData.Weapon_Sword_Biggoron.StockNum", "PouchData.Weapon_Sword_Giant.StockNum"};
    case I::none:
    case I::effect: break;
    }
    return {};
}

std::uint32_t ItemsHeld(coop::host::FlagStore& game) {
    std::uint32_t items = 0;
    for (int item = 0; item < lv::kMostItems; ++item) {
        for (const auto name : ItemFlagsOf(static_cast<std::uint8_t>(item))) {
            if (Has(game, name)) {
                items |= 1u << item;
                break;
            }
        }
    }
    return items;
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
    s.age_up = false;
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
    bool age_up = false;
    for (Queued q : todo) {
        const Result r = Apply(store, q.id, q.level);
        const std::string what = "rogue: grant " + NameOf(q.id) + " lv " + std::to_string(q.level);
        // (a fairy part given is asked again: FairyRoom finds the same slot, the done writes stand)
        const bool retry = !r.ok && (!r.changed || q.id == lv::kGrantFairy);
        if (!retry) {
            lines.push_back(what + ": " + (r.ok ? "" : "PARTLY given: ") + (r.text.empty() ? "no change" : r.text));
            if (q.id == lv::kGrantAdult) age_up = true;   // (the sword and shield in: the age change next)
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
        held.items = ItemsHeld(game);
        for (const lv::Row& row : lv::Table()) {
            if (row.kind != lv::Kind::grant || row.filler) continue;
            if (const int l = HeldLevel(game, row.id); l > 0) held.levels.emplace_back(row.id, l);
        }
    }
    std::lock_guard lock(s.mutex);
    if (!s.on) return lines;   // (the run ended meanwhile: nothing kept)
    for (auto it = again.rbegin(); it != again.rend(); ++it) s.queue.push_front(*it);
    if (refresh) s.held = std::move(held);
    if (age_up) s.age_up = true;
    return lines;
}

bool TakeAgeUp() {
    State& s = The();
    std::lock_guard lock(s.mutex);
    return std::exchange(s.age_up, false);
}

}  // namespace CoopRogueGrants
