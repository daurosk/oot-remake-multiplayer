// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The hit replay (docs/objects.md, "Hit replay"): a hit to give an enemy copy, queued on the present thread and
// written into its Life component on the game thread before its Life step (CoopObjects' Mover runs it from its
// Step). Pure over CoopPuppet::Guest, so the tests run the same code with a fake guest.
//
// Locks (boss-intro run 080505: B's game ended with resource_deadlock_would_occur): the Mover's Step holds its
// own mutex while it runs the replay, so nothing here ever takes the Mover's lock. The queue and the replayed
// ids each have their own mutex, taken only around their own containers, and never while writing the guest.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "coop_hit_taken.h"  // kNoId, TakenCopy, Fingerprint, StepLook, MovesSince
#include "coop_puppet.h"

namespace CoopHitReplay {

// The Life component (offsets as in coop_objects.cpp's notes, live dump 2026-11-09).
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentLife = 0x2b8;
// B-OPEN: the Life component's flags (CoopBossNative::addr::kLifeFlags); bit 6 lets a hit through the game's own
// invincibility counts (CoopBossNative::HitGuard::TakesNoHit reads it so).
inline constexpr std::uint64_t kLifeFlags = 0x1d18;
inline constexpr std::uint32_t kLifeThroughGuard = 0x40;
inline constexpr std::uint64_t kHitHeader = 0x1f8;
inline constexpr std::uint64_t kHitAmount = 0x224;
inline constexpr std::uint64_t kHitRecord = 0x240;
// replay-handle-0122 (B #214): Life+0x1b18 is the Life's attacker LINK id (f_71002bc440 writes [actor+0x18] there;
// the Life step resets it to ~0 at L_710049e534 when a record names another attacker), never a hit id: nothing
// reads it as one. The game's "last hit taken" is Life+0x1b94: the step copies the record it takes (+0x240..) to
// +0x1b58.. (c_026.cpp L_710049db18), so +0x2c4, the attack's own id (also kept at +0x1324, where f_7100384a40
// checks "this attack hit already"), lands at +0x1b94. Our replay never writes an id of ours into any game word:
// +0x2c4 stays the record's own (kHitTemplate's), and the Replayer keeps its own ids (Write, StepRan, TakenId).
inline constexpr std::uint64_t kLifeAttackerId = 0x1b18;    // (doc only)
inline constexpr std::uint64_t kLifeLastRecordId = 0x1b94;  // u32: +0x2c4 of the record the Life step took last
// The step's copy of the WHOLE record it took last (TakenCopy, kTakenWords words): the take block L_710049db18
// (c_026.cpp 27125-27166) copies record +0x250..+0x2d7 to Life+0x1b20..+0x1ba7 and stores nothing else per take
// (no counter). Replayer::StepRan and every walker (MovesSince) tell a take by this copy.
inline constexpr std::uint64_t kLifeTakenCopy = 0x1b20;
inline constexpr std::uint64_t kHitLateMs = 200;  // under Sync::kHurtWaitUs: a hit that waited longer is dropped

// The Kokiri Sword hit a ReDead took (live dump, 2026-11-09): the incoming hit at +0x240..+0x2d8 (attacker
// handle +0x240 (ResolveAttacker), hit id +0x248, present +0x24c, attack kind +0x250, the hit's place +0x27c, the attacker's place
// +0x2a0). The list links from +0x2d8 on are left alone (their count: StepList). Words 0..2 (the dump's handle and its id) are never
// written as they are: Write puts the hit's own attacker handle there (AttackerHandle), or none.
inline constexpr std::array<std::uint32_t, 0x98 / 4> kHitTemplate{
    0x472d7288, 0x00000021, 0x000000b9, 0x00000001,  // +0x240 attacker, id, present
    0x00060001, 0x40040000, 0x00000014, 0x00000000,  // +0x250
    0x00220000, 0x00001000, 0x0000000a, 0x00000000,  // +0x260
    0x00000200, 0x00000000, 0x00000000, 0xc21085f6,  // +0x270, hit place from +0x27c
    0x42c63e88, 0x40501269, 0x3e76ed80, 0xb3c00000,  // +0x280
    0xbf787210, 0x40588db0, 0xc1129418, 0xc0cb90a0,  // +0x290
    0xc210600c, 0x42c45791, 0x409352f5, 0xbdcc4eb0,  // +0x2a0 attacker place
    0x3ecc555c, 0xc0d481b8, 0x000343ff, 0x00040000,  // +0x2b0
    0x00000004, 0x000000be, 0x00000002, 0x03000000,  // +0x2c0 (+0x2c4 id again)
    0x03010102, 0x00030000,                          // +0x2d0
};

using Record = std::array<std::uint32_t, 0x98 / 4>;  // the incoming hit, +0x240..+0x2d8 (protocol 14's HitRecord)

// Indexes into a Record.
inline constexpr std::size_t kRecHandleId = 2;  // +0x248: the id the attacker handle must still hold
inline constexpr std::size_t kRecPresent = 3;
inline constexpr std::size_t kRecKind = 0x250 / 4 - kHitRecord / 4;   // attack kind, two words (the header's too)
inline constexpr std::size_t kRecPlace = 0x27c / 4 - kHitRecord / 4;  // the hit's place, 3 floats
inline constexpr std::size_t kRecFrom = 0x2a0 / 4 - kHitRecord / 4;   // the attacker's place, 3 floats
inline constexpr std::size_t kRecIdAgain = 0x2c4 / 4 - kHitRecord / 4;
// The words taken from another game's record (review-pr-d crash guard): only its hit kind, +0x250 up to the
// hit's place (+0x27c): attack kind and its parameters, plain values. Every other word (pointers, list
// links, ids of the other process) stays kHitTemplate's; attacker, id, present and places are ours.
inline constexpr std::size_t kRecKindEnd = kRecPlace;
// pvp-knockdown (owner rc0130 f2ec4a382: "before some attacks would ragdoll the opponent but now it doesn't happen"):
// the record's STRENGTH word, +0x2d0: four enum bytes the game fills from the attack's AttackParam row. In the owner's
// game (offline/owner-rc0130-f2ec-snap-0410, "U2 record of our hit" lines, 27 counted records) the word was
// 0x03010102 for every plain slash (CutS1/2/4/5: DamageIntensity Weak, KnockbackIntensity Normal), 0x03010302 for the
// combo's finisher (CutS3: the row with DamageIntensity Strong and the GuardBreak attribute) and 0x03020302 for the
// spin (ChargeAttack: DamageIntensity Strong, KnockbackIntensity Strong), exactly as
// GameBalance/AttackParam/Player_Child names them: byte +0x2d1 is the intensity (1 Weak, 3 Strong), +0x2d2 the
// knock-back (1 Normal, 2 Strong), +0x2d0 the weapon's kind (2 a blade, 3 a seed). The Life step keeps the word with
// the record it takes (c_026.cpp L_710049db18: +0x2cc.. to Life+0x1b9c..) and the game reads +0x2d1 off the Life
// (c_027.cpp f_71004bf180). It lies past the kind words, so a replay always had kHitTemplate's 0x03010102: every
// replayed hit was a plain slash, and no finisher or spin ever knocked a player down.
inline constexpr std::size_t kRecStrength = 0x2d0 / 4 - kHitRecord / 4;
// The strength word a replay writes for another game's word `theirs`: each of its bytes that is an enum value (1 to
// kStrengthByteEnd - 1; the game's own were 0 to 3) is taken, any other keeps kHitTemplate's (a plain slash's). So
// 0 (none came: an older sender, the stand-in hit) is the template's word, and a record the game made with no attack
// in it (0x03010000 / 0x03020000: no intensity, only the knock-back) is a plain hit with that knock-back.
inline constexpr std::uint32_t kStrengthByteEnd = 16;  // (a guard on a foreign word, not a game value)
// guest-stun-2: the game's DamageType enum (its names are in the game's image, in this order): 1 Body, 2 SmallWeapon,
// 3 LargeWeapon, 4 ThrustWeapon, 5 Shield, 6 Arrow, 7 Bomb, 8 Impulse, 9 Shockwave, 10 Fire, 11 Durability, 12 Beam,
// 13 Spike, 14 SlingshotBullet, 15 Boomerang, 16 Hookshot, 17 Hammer, 18 Bottle. The strength word's low byte is one.
inline constexpr std::uint32_t kTypeBody = 1, kTypeArrow = 6, kTypeBomb = 7, kTypeSeed = 14, kTypeBoomerang = 15,
                               kTypeHookshot = 16, kTypeHammer = 17, kTypeEnd = 19;
inline std::uint32_t ReplayStrength(std::uint32_t theirs) {
    std::uint32_t out = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        const std::uint32_t b = (theirs >> shift) & 0xffu;
        const std::uint32_t ours = (kHitTemplate[kRecStrength] >> shift) & 0xffu;
        out |= (b != 0 && b < (shift == 0 ? kTypeEnd : kStrengthByteEnd) ? b : ours) << shift;
    }
    return out;
}

// guest-stun-2 (lane 12-23: a guest's boomerang on Barinade, replayed in her owner's game, stunned nothing): what the
// game's AI asks of the last hit beside its strength. The Life step copies the record's words on (+0x2bc, +0x2c0 and
// +0x2cc to Life+0x131c, +0x1320 and +0x132c) and the AI's queries test bits of them:
// - kRecTypes: a mask of 1 << DamageType (QueryGetLastDamageTypeFromExternalDamageCalculator, main+0x2a15d40). Barinade's
//   interrupt wants the boomerang's bit, four of Volvagia's the hammer's.
// - kRecPart, low half: bits 4, 5 and 6 name the arm of Barinade's that is cut (main+0x295d8a0).
// - kRecDirection, low half: bits by index (main+0x2a15ac0), most likely the attack's direction (Volvagia asks 4 and 5).
// A replay had kHitTemplate's in all three: a sword's hit on no part. All plain bits: no pointer, no id. The upper
// halves are not understood and stay the template's.
inline constexpr std::size_t kRecDirection = 0x2bc / 4 - kHitRecord / 4;
inline constexpr std::size_t kRecTypes = 0x2c0 / 4 - kHitRecord / 4;
inline constexpr std::size_t kRecPart = 0x2cc / 4 - kHitRecord / 4;

// The damage types a record names, as its mask; 0: none, or a word that is no such mask.
inline std::uint32_t TypesOf(const Record& rec) {
    const std::uint32_t types = rec[kRecTypes];
    return types < (1u << kTypeEnd) ? types & ~1u : 0u;
}
inline bool HasType(const Record& rec, std::uint32_t type) { return (TypesOf(rec) >> type & 1u) != 0; }

// guest-stun-3: the game clears a record once it is done with it (main+0x49d100): direction, types, both ids, part and
// the strength's low half go to 0, the attacker with them. Its Life step then finds another attacker (none) and copies
// that emptied record as if it took it: a new copy, but no hit.
inline bool Emptied(const TakenCopy& copy) {
    for (std::size_t i = kRecDirection; i <= kRecPart; ++i) {
        if (copy[i - kRecKind] != 0) {
            return false;
        }
    }
    return (copy[kRecStrength - kRecKind] & 0xffffu) == 0;
}

// guest-stun-3 (lane 12-23: a guest's boomerang on Barinade reached her owner's game, type and arm right, and did
// nothing): the hits the game's damage calculator (Life+0x210) holds listed. At its end the Life step (main+0x49dd58)
// hands the record on, to the words the AI's queries read (kLifeAiTypes, kLifeAiPart) and to the Life's listener, only
// with a hit listed. The game's own add-hit (main+0x488750) lists one, a replay writes the record alone: the life fell,
// the AI heard of no hit. The game's clear (main+0x49d100) takes a count with no node (root 0) as it is.
inline constexpr std::uint64_t kLifeListRoot = 0x2d8;   // u64
inline constexpr std::uint64_t kLifeListCount = 0x2f0;  // s32
inline constexpr std::uint64_t kLifeAiTypes = 0x1320;   // u32
inline constexpr std::uint64_t kLifeAiPart = 0x132c;    // u32

static_assert(kRecKind + kTakenWords == std::tuple_size_v<Record>, "the step copies the record from +0x250 to its end");
static_assert(kLifeTakenCopy + 4 * (kRecIdAgain - kRecKind) == kLifeLastRecordId);

// What the step's copy holds once it took `rec` (TakenCopy): its words kRecKind.. to the end.
inline TakenCopy CopyOf(const Record& rec) {
    TakenCopy c{};
    for (std::size_t i = 0; i < kTakenWords; ++i) {
        c[i] = rec[kRecKind + i];
    }
    return c;
}

// The step's copy in a Life component now (`read(address, out, size)`; nullopt: not read).
template <typename Read>
std::optional<TakenCopy> ReadTakenCopy(std::uint64_t life, Read&& read) {
    TakenCopy c{};
    if (life == 0 || !read(life + kLifeTakenCopy, c.data(), sizeof c)) {
        return std::nullopt;
    }
    return c;
}

// The same words of the record waiting in a Life component (Life+0x250..): what the copy becomes when it is taken.
template <typename Read>
std::optional<TakenCopy> ReadWaitingCopy(std::uint64_t life, Read&& read) {
    TakenCopy c{};
    if (life == 0 || !read(life + kHitRecord + 4 * kRecKind, c.data(), sizeof c)) {
        return std::nullopt;
    }
    return c;
}

// review-b213-1 nit a: a write whose copy equals the copy the step holds already could not be told taken (the take
// leaves the copy as it was). Only then the attacker's place z (kRecFrom + 2, a value of ours: Hit::from, the
// hitter's puppet place as last heard, or the hit place) gets its lowest bit flipped: one ulp (|dz| <= 2^-23 |z|,
// under a millionth of a unit for places in a scene), far below how far that place is off already (puppet places
// come over the network, frames late). So our write's copy never equals the step's copy when written, and the copy
// becoming ours means the step took this write. Returns whether it flipped. A non-finite z is never flipped (the
// LSB of inf is NaN's): left as it is, such a write can only be told taken as before (B #214).
inline bool Distinguish(Record& rec, const std::optional<TakenCopy>& step_copy) {
    float z = 0.0f;
    std::memcpy(&z, &rec[kRecFrom + 2], sizeof z);
    if (!step_copy || !std::isfinite(z) || CopyOf(rec) != *step_copy) {
        return false;
    }
    rec[kRecFrom + 2] ^= 1u;
    return true;
}

// kHitTemplate with another game's hit kind in it (words kRecKind up to kRecKindEnd), its strength word (kRecStrength,
// through ReplayStrength: enum bytes only) and its type, part and direction bits (guest-stun-2), nothing else of it. pvp-knockdown: protocol 14's record is
// the other game's whole record, so an enemy's copy takes a finisher or a spin as strongly as the owner's enemy did;
// before, every replay on a copy was a plain slash.
inline Record WithHitKind(const Record& other) {
    Record rec = kHitTemplate;
    for (std::size_t i = kRecKind; i < kRecKindEnd; ++i) {
        rec[i] = other[i];
    }
    std::uint32_t strength = other[kRecStrength];
    if (const std::uint32_t types = TypesOf(other); types != 0) {
        rec[kRecTypes] = types;
        // A stunning item's strength word may name no type (0x03010000): its own then, never a blade's.
        for (const std::uint32_t type : {kTypeBoomerang, kTypeHookshot, kTypeHammer}) {
            if ((strength & 0xffu) == 0 && HasType(other, type)) strength |= type;
        }
    }
    rec[kRecStrength] = ReplayStrength(strength);
    for (const std::size_t i : {kRecDirection, kRecPart}) {
        rec[i] = (rec[i] & 0xffff0000u) | (other[i] & 0xffffu);
    }
    return rec;
}

// pvp-attacker-handle (B #213): the record's first word (Life +0x240) is a HANDLE to the hit's attacker, never the
// actor. The game's own Life step (f_710049d8c0, c_026.cpp L_710049de68) takes h = [Life+0x240], id = [Life+0x248]
// (u32); only when id != ~0 and [h+0x48] (u32) == id is the attacker the actor [h+0x40], and then only while that
// actor's state [actor+0x2c] is not 7..11 (going away); else the hit has no attacker. Every co-op read of the
// attacker goes through ResolveAttacker, so it names the same actor the game does (0: none). `read(address, out,
// size)` reads guest memory and returns false when it cannot.
inline constexpr std::uint64_t kHandleActor = 0x40;
inline constexpr std::uint64_t kHandleId = 0x48;
inline constexpr std::uint32_t kNoHandleId = 0xffffffffu;
inline constexpr std::uint64_t kAttackerState = 0x2c;
inline constexpr std::uint32_t kAttackerGoneFirst = 7;  // states 7..11: the game names no attacker
inline constexpr std::uint32_t kAttackerGoneCount = 5;

// replay-handle-0122: the game's own way to name an actor in a hit (its ActorLink set, f_71002bc440: the Life step
// calls it at L_710049de98 with the attacker it resolved, into Life+0x1b08): the actor's handle is [actor+0x1b0]
// (u64, read with acquire), its id [actor+0x18] (u32), and no handle is taken while [actor+0x1b0] is 0 or the
// actor's state [actor+0x2c] is 7..11. The handle is the game's own lockable object (the Life step calls host
// imports 137/138 on it around its id read, L_710049e65c), never an actor: an actor in that word had the game
// treat the actor's first words as that object.
inline constexpr std::uint64_t kActorHandle = 0x1b0;
inline constexpr std::uint64_t kActorHandleId = 0x18;

template <typename Read>
std::uint64_t ResolveAttacker(std::uint64_t handle, std::uint32_t id, Read&& read);

// The handle and id that name `actor` as a hit's attacker, the game's own way, checked by resolving them back to
// `actor` (ResolveAttacker). None (handle 0, id kNoHandleId) for actor 0, an unreadable or unset handle, or an
// actor going away: the Life step then names no attacker (h == 0: L_710049dda0 skips the handle; id ~0: the
// id check at L_710049de68 fails), so nothing it reads can match.
struct Handle {
    std::uint64_t handle = 0;
    std::uint32_t id = kNoHandleId;
};
template <typename Read>
Handle AttackerHandle(std::uint64_t actor, Read&& read) {
    Handle h;
    if (actor == 0 || !read(actor + kActorHandle, &h.handle, sizeof h.handle) ||
        !read(actor + kActorHandleId, &h.id, sizeof h.id) || ResolveAttacker(h.handle, h.id, read) != actor) {
        return Handle{};
    }
    return h;
}

// The actor a handle and id name, also while it is going away (0: none, or the handle holds another id now).
template <typename Read>
std::uint64_t NamedActor(std::uint64_t handle, std::uint32_t id, Read&& read) {
    if (handle == 0 || id == kNoHandleId) {
        return 0;
    }
    std::uint32_t held = 0;
    if (!read(handle + kHandleId, &held, sizeof held) || held != id) {
        return 0;
    }
    std::uint64_t actor = 0;
    return read(handle + kHandleActor, &actor, sizeof actor) ? actor : 0;
}

template <typename Read>
std::uint64_t ResolveAttacker(std::uint64_t handle, std::uint32_t id, Read&& read) {
    const std::uint64_t actor = NamedActor(handle, id, read);
    std::uint32_t state = 0;
    if (actor == 0 || !read(actor + kAttackerState, &state, sizeof state) || state - kAttackerGoneFirst < kAttackerGoneCount) {
        return 0;
    }
    return actor;
}

// The same from a record copy (its words 0..1 the handle, word 2 the id).
template <typename Read>
std::uint64_t ResolveAttacker(const Record& rec, Read&& read) {
    std::uint64_t handle = 0;
    std::memcpy(&handle, rec.data(), sizeof handle);
    return ResolveAttacker(handle, rec[kRecHandleId], read);
}

// The same from a Life component in guest memory.
template <typename Read>
std::uint64_t ResolveLifeAttacker(std::uint64_t life, Read&& read) {
    std::uint64_t handle = 0;
    std::uint32_t id = kNoHandleId;
    if (life == 0 || !read(life + kHitRecord, &handle, sizeof handle) ||
        !read(life + kHitRecord + 4 * kRecHandleId, &id, sizeof id)) {
        return 0;
    }
    return ResolveAttacker(handle, id, read);
}

// The same, also when that actor is going away: an arrow goes as it hits, so the walk, which reads the record after the
// step, finds it in states 7..11. Only to tell whose hit it was; what the game is given goes through ResolveAttacker.
template <typename Read>
std::uint64_t NamedLifeAttacker(std::uint64_t life, Read&& read) {
    std::uint64_t handle = 0;
    std::uint32_t id = kNoHandleId;
    if (life == 0 || !read(life + kHitRecord, &handle, sizeof handle) ||
        !read(life + kHitRecord + 4 * kRecHandleId, &id, sizeof id)) {
        return 0;
    }
    return NamedActor(handle, id, read);
}

struct Hit {
    std::uint64_t actor = 0;      // the copy
    // The actor the game names as the hit's attacker (written as its handle, AttackerHandle): the hitter's puppet
    // (ReplayAttacker), or 0: none. Never our own Link: a replay naming it would resolve as our own hit
    // (HitAttacker, CoopProjectiles::HitIsOurs) and be sent back as one.
    std::uint64_t attacker = 0;
    std::int32_t amount = 0;
    std::array<float, 3> at{};    // the copy's place
    std::array<float, 3> from{};  // the hitter's place (ours when not known)
    std::uint64_t asked_ms = 0;   // set by Add
    bool exact = false;           // `at` is where the hit landed, not the actor's foot
    // Protocol 14 (every hit shows on every screen): the hit that happened in the other game. Only its hit kind
    // (weapon, element: WithHitKind) goes into this game's damage step; the rest is kHitTemplate's and ours.
    std::optional<Record> record;
    // pvp-knockdown: the other game's strength word of this hit (the record's +0x2d0: kRecStrength), written through
    // ReplayStrength; 0: none, the record's own (WithHitKind) or the template's (a plain slash). Set for a PvP
    // strike's replay (our Link, a copy of the victim), so a finisher or a spin knocks down as in the attacker's game.
    std::uint32_t strength = 0;
    // B-OPEN: another player's hit on our boss, which their copy took while our boss was open (Sync::OpenLately),
    // its guard closed now: the Life's bit 6 (kLifeThroughGuard) is set with the write and cleared at the next Run
    // (one game frame on: its Life step has run), so the step takes it through the invincibility. A bit the game
    // set itself is left alone.
    bool through_guard = false;
    // guest-stun-3: the step that takes it counts it as a listed hit (kLifeListCount), so the game's AI hears of its
    // type and part: a stun's and a boss's replay. The rest (a plain enemy's, PvP) stay as they were.
    bool listed = false;
};

// Row 177 (every boss, every enemy): the actor a replayed hit names as its attacker (the record's +0x240). The
// game's own battle AI draws its target from that hit (EnemyCommon.BattleCommon's ExecuteMemoryPushLastAttacker):
// with our Link standing in for every other player's hit, the owner's enemy turned on the owner's Link after each
// of them (Phantom Ganon's light balls always at player 1). The hitter's puppet when it is one enemies see here
// (Director::LiveSeenActor) and they can fight now (not unseen: downed, spectating, away); else our Link, as before.
// A killing hit (lethal: it takes the last of the life) keeps our Link: the game's death consequences (room clear
// counters, drops, kill flags of Gold Skulltulas, Big Poes, mid-bosses) may check that the killer is the Player,
// and a dead enemy's target memory no longer matters.
// A boss (row 178, `boss`: CoopBossNative::Table::KeepsLinkAsAttacker) keeps our Link too: its attacks wait on the
// game's attack permission for its target (target info isForbidAttackPermission), given to the Player only, so a
// puppet in its target memory held Phantom Ganon's phase 2 Fly with no throw (~22 s, until our stall check). Its
// own perception still picks every player's puppet it sees (Gohma's turn to player 2, issue 150).
// replay-handle-0122: `our_link` back means the caller names no attacker (Hit::attacker 0): a handle of our Link
// would resolve the replay as our own hit. Before, the actor word never resolved, so the game named none either.
inline std::uint64_t ReplayAttacker(std::uint64_t our_link, std::uint8_t hitter, std::uint64_t hitter_puppet,
                                    bool hitter_unseen, bool lethal = false, bool boss = false) {
    return !lethal && !boss && hitter != 0 && hitter_puppet != 0 && !hitter_unseen ? hitter_puppet : our_link;
}

// The replayed hit takes the last of the life: a hurt that is at least our life now (when read), or the owner's
// life after it is 0 or less (the hitter's game killed it).
inline bool LethalHit(std::int64_t life_now, std::int64_t hurt, std::int64_t life_after) {
    return hurt > 0 && ((life_now >= 0 && hurt >= life_now) || life_after <= 0);
}

// One hit written: for the caller's log and the difficulty's pass.
struct Written {
    std::uint64_t actor = 0;
    std::uint64_t life = 0;  // its Life component
    std::int32_t amount = 0;
    std::uint32_t id = 0;  // the Replayer's own id of this write (never in the game)
    bool exact = false;
    bool real = false;  // the other game's own hit record (protocol 14), not the stand-in
};

class Replayer {
public:
    static constexpr std::size_t kQueued = 64;

    // Present thread: a hit to replay at the next game frame (at most kQueued wait).
    void Add(Hit hit, std::uint64_t now_ms) {
        std::lock_guard lock(hits_mutex_);
        if (hits_.size() < kQueued) {
            hit.asked_ms = now_ms;
            hits_.push_back(hit);
        }
    }

    // Present thread (fix-pvp-gate-closed-hits-0142): the newest queued hit of `amount` on `actor` is dropped
    // before it is written; false: none waits.
    bool DropQueued(std::uint64_t actor, std::int32_t amount) {
        std::lock_guard lock(hits_mutex_);
        for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
            if (it->actor == actor && it->amount == amount) {
                hits_.erase(std::next(it).base());
                return true;
            }
        }
        return false;
    }

    // Game thread (the Mover's Step, under the Mover's own lock): writes every queued hit not older than
    // kHitLateMs into its copy's Life component. `alive(actor)` says whether the actor is still one to hit.
    std::vector<Written> Run(CoopPuppet::Guest& guest, std::uint64_t now_ms,
                             const std::function<bool(std::uint64_t)>& alive) {
        std::vector<Hit> hits;
        {
            std::lock_guard lock(hits_mutex_);
            hits.swap(hits_);
        }
        CloseOpened(guest, alive);
        std::vector<Written> out;
        for (const Hit& h : hits) {
            // A hit that waited too long (no game frame ran) is dropped.
            if (now_ms >= h.asked_ms + kHitLateMs || !alive(h.actor)) {
                continue;
            }
            if (const auto w = Write(guest, h)) {
                out.push_back(*w);
            }
        }
        return out;
    }

    // Any thread: the Replayer's own id of the hit we last wrote into this Life component (kNoId: none). Our ids
    // only grow (one counter for every Life, compared as a wrapping difference: CoopActorEvents::HitIdReached);
    // none is ever written into the game.
    std::uint32_t ReplayedId(std::uint64_t life) {
        std::lock_guard lock(ids_mutex_);
        const auto it = lives_.find(life);
        return it == lives_.end() ? kNoId : it->second.written;
    }

    // Any thread: our id of the last replay this Life's step took (kNoId: none taken yet), set by StepRan.
    std::uint32_t TakenId(std::uint64_t life) {
        std::lock_guard lock(ids_mutex_);
        const auto it = lives_.find(life);
        return it == lives_.end() ? kNoId : it->second.taken;
    }

    // Any thread: the Fingerprint of the copy the step keeps once it took the replay we last wrote into this Life
    // (kNoPrint: none written): StepLook::print after that take.
    std::uint64_t Print(std::uint64_t life) {
        std::lock_guard lock(ids_mutex_);
        const auto it = lives_.find(life);
        return it == lives_.end() ? kNoPrint : it->second.print;
    }

    // Game thread, the LIFE_STEP hook (every Life step, after its damage step, before anything there reads
    // TakenId). A record can wait across steps (the step skips it while its actor takes no hit, c_026.cpp
    // L_710049dac4), so a step running is not our record taken: the step copies the record it takes to Life+0x1b58..
    // (block L_710049db18), and `taken_copy` is that whole copy read now (ReadTakenCopy). Ours is taken when that
    // copy is our last write's: Write made sure it was not that before (Distinguish). Returns our id newly taken,
    // else kNoId.
    std::uint32_t StepRan(std::uint64_t life, const TakenCopy& taken_copy) {
        std::lock_guard lock(ids_mutex_);
        const auto it = lives_.find(life);
        if (it == lives_.end() || it->second.taken == it->second.written || !(taken_copy == it->second.copy)) {
            return kNoId;
        }
        it->second.taken = it->second.written;
        return it->second.taken;
    }

    // guest-stun-3. Game thread, the LIFE_STEP hook, right after StepRan (`taken`: what it returned): the hook runs after
    // the step copied the record and before it looks at the list. A listed replay just taken: the count goes 0 to 1 (a
    // hit of the game's own there: left alone). The next step: down again, unless the game cleared or used the list, and
    // `heard` says what the AI's words became.
    struct Listing {
        bool raised = false;
        bool heard = false;
        std::uint32_t types = 0;
        std::uint32_t part = 0;
    };
    template <typename Read, typename Write>
    Listing StepList(std::uint64_t life, std::uint32_t taken, Read&& read, Write&& write) {
        Listing out;
        std::lock_guard lock(ids_mutex_);
        const auto it = lives_.find(life);
        if (it == lives_.end() || (!it->second.raised && (taken == kNoId || !it->second.listed))) {
            return out;
        }
        std::int32_t count = 0;
        std::uint64_t root = 0;
        if (!read(life + kLifeListCount, &count, sizeof count) || !read(life + kLifeListRoot, &root, sizeof root)) {
            return out;
        }
        if (std::exchange(it->second.raised, false)) {
            out.heard = read(life + kLifeAiTypes, &out.types, sizeof out.types) &&
                        read(life + kLifeAiPart, &out.part, sizeof out.part);
            if (count == 1 && root == 0) {
                count = 0;
                write(life + kLifeListCount, &count, sizeof count);
            }
        }
        if (taken != kNoId && it->second.listed && count == 0) {
            const std::int32_t one = 1;
            out.raised = it->second.raised = write(life + kLifeListCount, &one, sizeof one);
        }
        return out;
    }

    // Any thread: how many hits we have written into this Life component (row 371: GivePvp tells a replay's fall
    // from harm by this count).
    std::uint32_t Writes(std::uint64_t life) {
        std::lock_guard lock(ids_mutex_);
        const auto it = lives_.find(life);
        return it == lives_.end() ? 0u : it->second.writes;
    }

    // A new scene: its Life components may sit where the old ones were.
    void Forget() {
        std::lock_guard lock(ids_mutex_);
        lives_.clear();
        opened_.clear();  // (that scene's actors are gone: never written to)
    }

    // B-OPEN: whether `life`'s bit 6 is ours now (set by a write, cleared at the next Run): a guard read then is
    // not the game's own "open".
    bool IsOpened(std::uint64_t life) {
        std::lock_guard lock(ids_mutex_);
        for (const auto& [actor, l] : opened_) {
            if (l == life) {
                return true;
            }
        }
        return false;
    }

    // B-OPEN: Life components whose bit 6 we set and have not cleared yet.
    std::size_t Opened() {
        std::lock_guard lock(ids_mutex_);
        return opened_.size();
    }

    std::size_t Waiting() {
        std::lock_guard lock(hits_mutex_);
        return hits_.size();
    }

private:
    std::optional<Written> Write(CoopPuppet::Guest& guest, const Hit& h) {
        std::uint64_t table = 0;
        std::uint64_t life = 0;
        if (!guest.Read(h.actor + kActorComponents, &table, 8) || table == 0 ||
            !guest.Read(table + kComponentLife, &life, 8) || life == 0) {
            return std::nullopt;
        }
        const bool real = h.record.has_value();
        Record rec = real ? WithHitKind(*h.record) : kHitTemplate;
        if (h.strength != 0) {
            rec[kRecStrength] = ReplayStrength(h.strength);  // a PvP strike's; else the record's own (WithHitKind)
        }
        // The attacker word is the game's handle (+0x240) with its id (+0x248), never an actor. The record's own
        // attack id (+0x2c4, kRecIdAgain; the step keeps it at Life+0x1b94 and +0x1324) stays the record's, and the
        // header names that same id (review-b213-1: no id of ours in any game word).
        const Handle named = AttackerHandle(h.attacker, [&guest](std::uint64_t a, void* out, std::size_t size) {
            return guest.Read(a, out, size);
        });
        std::memcpy(&rec[0], &named.handle, 8);
        rec[kRecHandleId] = named.id;
        const std::array<float, 3> at{h.at[0], h.at[1] + (h.exact ? 0.0f : 1.0f), h.at[2]};
        std::memcpy(&rec[kRecPlace], at.data(), 12);
        std::memcpy(&rec[kRecFrom], h.from.data(), 12);
        rec[kRecPresent] = 0;  // present last, below
        // The attack header names the same attack kind as the record (the template's: a sword).
        const std::array<std::uint32_t, 4> header{rec[kRecKind], rec[kRecKind + 1], rec[kRecIdAgain], 2};
        const std::array<std::int32_t, 2> amount{4, h.amount};
        // The step's copy now (the game thread, before this Life's step): ours must differ from it (Distinguish).
        Distinguish(rec, ReadTakenCopy(life, [&guest](std::uint64_t a, void* out, std::size_t size) {
            return guest.Read(a, out, size);
        }));
        std::uint32_t id = kNoId;
        {
            std::lock_guard lock(ids_mutex_);
            id = NextId();
            Life& l = lives_[life];
            l.written = id;
            l.copy = CopyOf(rec);
            l.print = Fingerprint(l.copy);
            ++l.writes;
            l.listed = h.listed;
        }
        guest.Write(life + kHitHeader, header.data(), sizeof(header));
        guest.Write(life + kHitAmount, amount.data(), sizeof(amount));
        guest.Write(life + kHitRecord, rec.data(), sizeof(rec));
        if (h.through_guard) {
            std::uint32_t before = 0;
            if (guest.Fetch32(life + kLifeFlags, kLifeThroughGuard, 0, &before) && (before & kLifeThroughGuard) == 0) {
                std::lock_guard lock(ids_mutex_);
                opened_.emplace_back(h.actor, life);
            }
        }
        const std::uint32_t present = 1;
        guest.Write(life + kHitRecord + 0xc, &present, 4);
        return Written{h.actor, life, h.amount, id, h.exact, real};
    }

    // B-OPEN: bit 6 cleared again where we set it, the actor still there with that same Life component.
    void CloseOpened(CoopPuppet::Guest& guest, const std::function<bool(std::uint64_t)>& alive) {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> opened;
        {
            std::lock_guard lock(ids_mutex_);
            opened.swap(opened_);
        }
        for (const auto& [actor, life] : opened) {
            std::uint64_t table = 0;
            std::uint64_t now = 0;
            if (alive(actor) && guest.Read(actor + kActorComponents, &table, 8) && table != 0 &&
                guest.Read(table + kComponentLife, &now, 8) && now == life) {
                guest.Fetch32(life + kLifeFlags, 0, kLifeThroughGuard, nullptr);
            }
        }
    }

    std::mutex hits_mutex_;
    std::vector<Hit> hits_;  // under hits_mutex_
    // Our own ids (under ids_mutex_): never kNoId, never written into the game.
    std::uint32_t NextId() {
        seq_ = seq_ + 1u == kNoId ? 0u : seq_ + 1u;
        return seq_;
    }
    struct Life {
        std::uint32_t written = kNoId;  // our id of the last write (ReplayedId)
        std::uint32_t taken = kNoId;    // our id of the last write its step took (TakenId, StepRan)
        TakenCopy copy{};               // the step's copy once it took that write (StepRan)
        std::uint64_t print = kNoPrint;  // its Fingerprint (Print)
        std::uint32_t writes = 0;       // writes so far (Writes)
        bool listed = false;            // the last write's Hit::listed
        bool raised = false;            // we raised its list count at its last step (StepList)
    };
    std::mutex ids_mutex_;
    std::uint32_t seq_ = 0x0fffu;  // (the first id 0x1000)
    std::unordered_map<std::uint64_t, Life> lives_;  // Life component: our writes into it
    std::vector<std::pair<std::uint64_t, std::uint64_t>> opened_;  // (actor, Life) under ids_mutex_ (B-OPEN)
};

} // namespace CoopHitReplay
