// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-trial-weapon-looks-0144 phases Q + 2 in the game (coop_weapon_look.h): our own Link's Deku Stick and sword, their
// users and states read here, the calls run by the Link-side rows' caller (coop_rogue_effects_link_game.cpp) in its block.
// Phase 2: the drawn sword (any of the five sword actors) plays one key a lane (element, Edge, Powder) on its own user.
// Phase 4: every held piece of design 4.5 (hammer, shield, boomerang, hookshot, slingshot, the stick's pack keys).
// Phase 5: our thrown and shot things and the Effect Runner's made actors (NoteShot): each key started once on the
// thing's own user as it is made (wl::ShotLooks), in the same block (one more handle, kShotHandle).
#include "coop_weapon_look.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>

#include "common/logging.h"
#include "coop_burn_look.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_puppet_sound.h"
#include "coop_pvp_native.h"

namespace CoopWeaponLookGame {
namespace {

namespace wl = CoopWeaponLook;
namespace sa = CoopPuppetSound::addr;

constexpr std::uint32_t kHandSlots = 8;          // the EquipmentUser's hand slots (coop_objects.cpp kHeldSlots)
constexpr std::uint32_t kActorStatePresent = 4;  // shown in the hand (a carried piece put away is 6: docs/puppet.md)
constexpr std::size_t kMaxNameBytes = 48;

// The looks, one a (piece, lane); their handles sit in this order in the block (two a look).
struct Slot {
    wl::Item item;
    wl::Lane lane;
};
constexpr std::array<Slot, kLooks> kSlots{{
    {wl::Item::stick, wl::Lane::element},  // (Q's flame or P4's frost)
    {wl::Item::sword, wl::Lane::element},
    {wl::Item::sword, wl::Lane::edge},
    {wl::Item::sword, wl::Lane::powder},
    {wl::Item::stick, wl::Lane::edge},
    {wl::Item::stick, wl::Lane::powder},
    {wl::Item::hammer, wl::Lane::element},
    {wl::Item::hammer, wl::Lane::edge},
    {wl::Item::hammer, wl::Lane::powder},
    {wl::Item::shield, wl::Lane::element},
    {wl::Item::boomerang, wl::Lane::element},
    {wl::Item::boomerang, wl::Lane::edge},
    {wl::Item::hookshot, wl::Lane::element},
    {wl::Item::hookshot, wl::Lane::powder},
    {wl::Item::slingshot, wl::Lane::element},
    {wl::Item::slingshot, wl::Lane::edge},
    {wl::Item::slingshot, wl::Lane::powder},
}};
// Every (piece, lane) a pack key can fill has its look (weapon_look_test checks PackKeys the same way).
constexpr bool SlotsCover() {
    for (const wl::Item family : {wl::Item::stick, wl::Item::sword, wl::Item::hammer, wl::Item::shield,
                                  wl::Item::boomerang, wl::Item::hookshot, wl::Item::slingshot}) {
        const std::uint8_t keys = wl::PackKeys(family);
        for (const wl::Lane lane : {wl::Lane::element, wl::Lane::edge, wl::Lane::powder}) {
            const std::uint8_t lane_keys = lane == wl::Lane::element ? (wl::kKeyFrost | wl::kKeyFlame | wl::kKeyStorm)
                                           : lane == wl::Lane::edge  ? wl::kKeyEdge
                                                                     : wl::kKeyPowder;
            const bool needed = (keys & lane_keys) != 0 || (family == wl::Item::stick && lane == wl::Lane::element);
            bool found = false;
            for (const Slot& s : kSlots) found = found || (s.item == family && s.lane == lane);
            if (needed != found) return false;
        }
    }
    return true;
}
static_assert(SlotsCover(), "kSlots: one look for each (piece, lane) a key can fill, and no other");

// The held pieces, in kPieces order.
constexpr std::array<wl::Item, 7> kPieces{wl::Item::stick,     wl::Item::sword,    wl::Item::hammer,   wl::Item::shield,
                                          wl::Item::boomerang, wl::Item::hookshot, wl::Item::slingshot};
constexpr std::size_t PieceIndex(wl::Item family) {
    for (std::size_t i = 0; i < kPieces.size(); ++i) {
        if (kPieces[i] == family) return i;
    }
    return kPieces.size();
}

// A piece read this frame with its effect user.
struct Held {
    wl::Piece piece;
    std::uint32_t weapon = CoopPvpNative::kWeaponNone;
    std::uint64_t user = 0;
    std::uint64_t accessor = 0;
};

struct State {
    std::array<wl::Look, kLooks> looks;
    wl::ShotLooks shots;         // phase 5
    bool shot = false;           // the pending call is the things' (else looks[at]'s)
    std::uint64_t shot_user = 0;  // the thing's user its search was made on (its emit checks it is still that one)
    std::size_t at = 0;          // the look of the pending call
    std::uint64_t base = 0;
    std::uint64_t main = 0;
    bool pending = false;
};
State g_state;  // (the calc thread only, under the Link-side caller's lock)
std::atomic<bool> g_busy{false};

// Phase 5: the things noted by any thread, taken in by Next; the Runner's made ones kept for the spawn sync.
struct Noted {
    std::uint64_t actor = 0;
    CoopProjectiles::Kind kind = CoopProjectiles::Kind::bomb;
    std::uint8_t bits = 0;
    std::uint64_t now_ms = 0;
};
std::mutex g_noted_mutex;
std::vector<Noted> g_noted;                                          // (g_noted_mutex)
std::map<std::uint64_t, std::pair<std::uint8_t, std::uint64_t>> g_made;  // actor -> bits, seen (g_noted_mutex)
std::atomic<bool> g_shots_wanted{false};  // a thing noted or a key of one still to start

void Say(const std::string& line) { LOG_INFO(Core, "coop: rogue: {}", line); }

template <typename T>
bool Read(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return at != 0 && guest.Read(at, &out, sizeof out);
}

std::string NameOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t name_at = 0;
    std::array<char, kMaxNameBytes> text{};
    if (!Read(guest, actor + CoopPuppet::addr::kActorName, name_at) || name_at == 0 ||
        !guest.Read(name_at, text.data(), text.size())) {
        return {};
    }
    const std::size_t length = static_cast<std::size_t>(std::find(text.begin(), text.end(), '\0') - text.begin());
    return length == text.size() ? std::string{} : std::string(text.data(), length);
}

bool IsSword(std::uint32_t weapon) {
    return weapon >= CoopPvpNative::kWeaponKokiri && weapon <= CoopPvpNative::kWeaponBroken;
}

// The item family of a hand-slot piece by its actor name (the game's names, docs/puppet.md "The other hand slots";
// their ELink users from ActorInfo: Weapon_Hammer -> Item_Hammer, Weapon_Boomerang -> Item_Boomerang,
// Weapon_Range_Longshot -> Weapon_Range_Hookshot). Our own copies keep the name in front (_Look, _Skin_, _Blade).
wl::Item FamilyOfPiece(std::string_view name, std::uint32_t weapon) {
    if (weapon == CoopPvpNative::kWeaponStick) return wl::Item::stick;
    if (IsSword(weapon)) return wl::Item::sword;
    if (weapon == CoopPvpNative::kWeaponHammer) return wl::Item::hammer;
    if (name.starts_with("Weapon_Shield_")) return wl::Item::shield;
    if (name.starts_with("Weapon_Boomerang")) return wl::Item::boomerang;
    if (name.starts_with("Weapon_Range_Hookshot") || name.starts_with("Weapon_Range_Longshot")) return wl::Item::hookshot;
    if (name.starts_with("Weapon_Range_SlingShot")) return wl::Item::slingshot;
    return wl::Item::none;
}

// An actor's ELink user and its resource accessor (0, 0: none now).
std::pair<std::uint64_t, std::uint64_t> UserOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0, xlink = 0, user = 0, resource = 0, accessor = 0;
    if (Read(guest, actor + sa::kActorParts, parts) && parts != 0 && Read(guest, parts + sa::kPartsXLink, xlink) &&
        xlink != 0 && Read(guest, xlink + sa::kXLinkEffectUser, user) && user != 0 &&
        Read(guest, user + sa::kUserResource, resource) && resource != 0 &&
        Read(guest, resource + sa::kResourceAccessor, accessor) && accessor != 0) {
        return {user, accessor};
    }
    return {0, 0};
}

// Our Link's piece 'actor': drawn, its effect user, a real fire on it (the stick's chemistry only).
void ReadPiece(CoopPuppet::Guest& guest, std::uint64_t main, Held& r, bool stick) {
    wl::Piece& p = r.piece;
    std::uint32_t state = 0;
    p.drawn = Read(guest, p.actor + CoopPuppet::addr::kActorState, state) && state == kActorStatePresent;
    std::uint64_t parts = 0, xlink = 0, resource = 0;
    if (Read(guest, p.actor + sa::kActorParts, parts) && parts != 0 && Read(guest, parts + sa::kPartsXLink, xlink) &&
        xlink != 0 && Read(guest, xlink + sa::kXLinkEffectUser, r.user) && r.user != 0 &&
        Read(guest, r.user + sa::kUserResource, resource) && resource != 0 &&
        Read(guest, resource + sa::kResourceAccessor, r.accessor) && r.accessor != 0) {
        p.user = true;
    }
    p.real_fire = stick && CoopBurnLook::RealFire(guest, p.actor, main);
}

// Our Link's held pieces (by name, as the item rows' read: CoopPvpNative::WeaponOf), in whichever hand slot; only
// the pieces 'wanted' (bit per kPieces index) are read further.
using Pieces = std::array<Held, kPieces.size()>;
using Hands = std::array<std::uint64_t, kHandSlots>;
void ReadPieces(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, unsigned wanted, Pieces& out,
                Hands& hands) {
    out = Pieces{};
    hands = Hands{};
    for (std::uint32_t slot = 0; slot < kHandSlots; ++slot) {
        const std::uint64_t piece = CoopObjects::HeldPiece(guest, link, slot);
        hands[slot] = piece;
        if (piece == 0) continue;
        const std::string name = NameOf(guest, piece);
        const std::uint32_t weapon = CoopPvpNative::WeaponOf(name);
        const std::size_t i = PieceIndex(FamilyOfPiece(name, weapon));
        if (i >= out.size() || out[i].piece.actor != 0) continue;
        out[i].piece.actor = piece;
        out[i].weapon = weapon;
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i].piece.actor == 0) continue;
        if ((wanted >> i & 1u) == 0) {
            out[i] = Held{};  // (nothing wanted or playing on it: not read; a look left on it sees the piece gone)
            continue;
        }
        ReadPiece(guest, main, out[i], kPieces[i] == wl::Item::stick);
    }
}

bool PutKey(CoopPuppet::Guest& guest, std::uint64_t base, std::string_view key) {
    std::array<char, kTextMax> text{};
    std::memcpy(text.data(), key.data(), std::min(key.size(), text.size() - 1));
    return guest.Write(base + kText, text.data(), text.size());
}

bool FreshHandle(CoopPuppet::Guest& guest, std::uint64_t at) {
    // As the AI nodes start theirs (coop_puppet_flame.cpp): u8 0xff, u16 0xffff at +2, the rest 0.
    std::array<std::uint8_t, kHandleSize> h{};
    h[0] = 0xff;
    h[2] = 0xff;
    h[3] = 0xff;
    return guest.Write(at, h.data(), h.size());
}

}  // namespace

bool Busy() { return g_busy.load(std::memory_order_acquire) || g_shots_wanted.load(std::memory_order_acquire); }

void NoteShot(std::uint64_t actor, CoopProjectiles::Kind kind, std::uint8_t bits, std::uint64_t now_ms, bool made) {
    if (actor == 0) return;
    std::lock_guard lock(g_noted_mutex);
    if (made) {
        g_made[actor] = {bits, now_ms};
        for (auto it = g_made.begin(); it != g_made.end();) {
            it = now_ms > it->second.second + wl::ShotLooks::kForgetMs ? g_made.erase(it) : std::next(it);
        }
    }
    if (bits == 0 && !g_shots_wanted.load(std::memory_order_acquire)) return;  // (nothing to dress, none under way)
    if (g_noted.size() < 4 * wl::ShotLooks::kMax) g_noted.push_back({actor, kind, bits, now_ms});
    g_shots_wanted.store(true, std::memory_order_release);
}

std::vector<std::pair<std::uint64_t, std::uint8_t>> MadeBits() {
    std::lock_guard lock(g_noted_mutex);
    std::vector<std::pair<std::uint64_t, std::uint8_t>> out;
    out.reserve(g_made.size());
    for (const auto& [actor, m] : g_made) out.emplace_back(actor, m.first);
    return out;
}

bool Wanted(const wl::Wants& w) {
    for (const Slot& slot : kSlots) {
        if (!wl::KeysFor(slot.item, slot.lane, wl::PieceBits(w, slot.item, 0)).loop.empty()) return true;
    }
    return Busy();  // (also a thing noted: phase 5)
}

namespace {
bool AnyBusy(const State& s) {
    return std::any_of(s.looks.begin(), s.looks.end(), [](const wl::Look& l) { return l.Busy(); });
}
}  // namespace

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t base,
                                     const wl::Wants& wants, std::uint64_t now_ms) {
    State& s = g_state;
    if (main == 0 || link == 0 || base == 0 || s.pending) return std::nullopt;
    s.main = main;
    s.base = base;
    unsigned wanted = 0;  // the pieces a look may want or still plays on (the others are not read)
    for (std::size_t i = 0; i < kLooks; ++i) {
        const Slot& slot = kSlots[i];
        if (s.looks[i].Busy() || !wl::KeysFor(slot.item, slot.lane, wl::PieceBits(wants, slot.item, 0)).loop.empty()) {
            wanted |= 1u << PieceIndex(slot.item);
        }
    }
    Pieces pieces;
    Hands hands;
    ReadPieces(guest, main, link, wanted, pieces, hands);
    {
        std::vector<Noted> noted;
        {
            std::lock_guard lock(g_noted_mutex);
            noted.swap(g_noted);
        }
        for (const Noted& n : noted) s.shots.Note(n.actor, n.kind, n.bits, n.now_ms);
    }
    std::optional<wl::Ask> ask;
    const Held* r = nullptr;
    // A search's asset waits in the one room (kAsset) for its emit: that emit goes first, a look's or a thing's.
    for (std::size_t i = 0; i < kLooks && !ask && !s.shots.Emitting(); ++i) {
        if (!s.looks[i].Emitting()) continue;
        const Slot& slot = kSlots[i];
        r = &pieces[PieceIndex(slot.item)];
        ask = s.looks[i].Next(slot.item, slot.lane, wl::PieceBits(wants, slot.item, r->weapon), r->piece, now_ms, Say);
        if (ask) s.at = i;
    }
    for (std::size_t i = 0; i < kLooks && !ask && !s.shots.Emitting(); ++i) {
        const Slot& slot = kSlots[i];
        r = &pieces[PieceIndex(slot.item)];
        const std::uint8_t bits = wl::PieceBits(wants, slot.item, r->weapon);
        ask = s.looks[i].Next(slot.item, slot.lane, bits, r->piece, now_ms, Say);
        if (ask) s.at = i;
    }
    s.shot = false;
    std::uint64_t user = 0, accessor = 0;
    if (ask) {
        user = r->user;
        accessor = r->accessor;
    } else if ((ask = s.shots.Next(now_ms, hands, Say))) {
        s.shot = true;
        // Still that thing: present (state 4) and of its kind by name (a gone one's place may hold another actor).
        std::uint32_t state = 0;
        const auto* info = CoopProjectiles::Find(NameOf(guest, ask->actor));
        const bool same = Read(guest, ask->actor + CoopPuppet::addr::kActorState, state) &&
                          state == kActorStatePresent && info != nullptr &&
                          s.shots.KindOf(ask->actor) == std::optional<wl::ShotKind>(info->kind);
        if (same) std::tie(user, accessor) = UserOf(guest, ask->actor);
        if (ask->op == wl::Op::emit && user != s.shot_user) user = 0;  // (gone or made again since its search)
        if (user == 0) {
            s.shots.Unreadable();  // (no user now: this key is not asked again for it)
            ask.reset();
        } else {
            s.shot_user = user;
        }
    }
    {
        std::lock_guard lock(g_noted_mutex);
        g_shots_wanted.store(s.shots.Busy() || !g_noted.empty(), std::memory_order_release);
    }
    g_busy.store(AnyBusy(s), std::memory_order_release);
    if (!ask) return std::nullopt;
    const std::uint64_t handle =
        s.shot ? base + kShotHandle
               : base + kHandles +
                     kHandleSize * (2 * static_cast<std::uint64_t>(s.at) + static_cast<std::uint64_t>(ask->handle));
    CoopPuppet::Call c;
    switch (ask->op) {
    case wl::Op::find:
        if (!PutKey(guest, base, ask->key) || !FreshHandle(guest, handle)) break;
        c.function = main + wl::addr::kFindPlaying;
        c.x[0] = user;
        c.x[1] = handle;
        c.x[2] = base + kText;
        break;
    case wl::Op::search: {
        const std::uint64_t zero = 0;
        if (!PutKey(guest, base, ask->key) || !guest.Write(base + kAsset, &zero, sizeof zero)) break;
        c.function = main + wl::addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = base + kAsset;
        c.x[2] = base + kText;
        break;
    }
    case wl::Op::emit:
        if (!FreshHandle(guest, handle)) break;
        c.function = main + wl::addr::kEmit;
        c.x[0] = user;
        c.x[1] = base + kAsset;
        c.x[2] = handle;
        c.x[3] = 0;
        break;
    case wl::Op::kill:
        c.function = main + wl::addr::kKill;  // (our own emit's handle: never the game's own event)
        c.x[0] = handle;
        break;
    case wl::Op::none: break;
    }
    if (c.function == 0 || (ask->op != wl::Op::kill && user == 0)) {
        if (s.shot) {
            s.shots.Dropped();
        } else {
            s.looks[s.at].Dropped();  // (a write failed or no user now: asked again next frame)
        }
        return std::nullopt;
    }
    s.pending = true;
    return c;
}

void Finish(std::uint64_t result) {
    State& s = g_state;
    if (!s.pending) return;
    s.pending = false;
    if (s.shot) {
        s.shots.Finish((result & 1) != 0, Say);
        g_shots_wanted.store(true, std::memory_order_release);  // (Next settles it)
    } else {
        s.looks[s.at].Finish((result & 1) != 0, kSlots[s.at].item, Say);
    }
    g_busy.store(AnyBusy(s), std::memory_order_release);
}

void Dropped() {
    State& s = g_state;
    if (!s.pending) return;
    s.pending = false;
    if (s.shot) {
        s.shots.Dropped();
    } else {
        s.looks[s.at].Dropped();
    }
}

}  // namespace CoopWeaponLookGame
