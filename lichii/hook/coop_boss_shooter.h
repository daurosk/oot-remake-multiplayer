// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rows 222 and 286 (the others do not see a boss's shots): the owner's game decides every shot of a boss's Shooter
// component, a copy's game makes the same ones with the game's own functions.
//
// The game's three verbs (hos_coop_boss_shooter.h, patch 0045; build e0f3ccfa):
// - main+0x2eb1ed0 prepare(shooter, prepare params) -> record index, < 0 refused: wakes a kept bullet;
// - main+0x2eb2a40 shoot(shooter, shoot params) -> bool;
// - main+0x2eb26b0 sleep(shooter, u32 key, s32 index) -> bool.
// A boss's AI nodes call them, each game its own, so a copy shot only when its own AI happened to reach the node.
// Now: the owner's calls that the game took are sent with the boss's samples (Shot); a copy's own AI calls are
// answered as the game answers "nothing free" (-1, false) and not run; the owner's are run on the copy by our caller.
//
// The two params are large objects the nodes build inline (no constructor to call: main+0x284ffb0 to 0x28500cc,
// main+0x3023520 to 0x302361c). A copy therefore keeps the bytes of its own node's params (Template) when it refuses
// the call, and runs the owner's shot with a copy of them in our guest block: pointers into the old block moved to
// the new one (Rebased), key, index and place from the owner (PatchPrepare, PatchShoot). No template yet for a key
// (this game's AI never reached that node): the shot is counted as missed, nothing is guessed.
//
// design-ganon-copy-shots-0144 (Ganon's shockwaves and ground shots not seen on a copy; its shots' own aim): almost all
// of a block is constant, so the owner also sends what differs (Body, component 39) and a copy builds the block itself
// (BuildPrepare, BuildShoot): no template needed, and the shot's vector (+0x1964, which the game copies over +0x1948
// when the shoot starts: main+0x263eb10) is the owner's. No Body (an older owner, another class): the template, as before.
//
// This file is the part without game memory (tested: tests/lichii/boss_shooter_test.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/messages/objects.hpp"

namespace CoopBossShooter {

namespace addr {
inline constexpr std::uint64_t kPrepare = 0x2eb1ed0;  // main+
inline constexpr std::uint64_t kShoot = 0x2eb2a40;
inline constexpr std::uint64_t kSleep = 0x2eb26b0;
// Prepare params (main+0x284ffe8 to 0x28500cc, the node's own build; main+0x2eb1ed0's reads).
inline constexpr std::size_t kPrepareSize = 0x1978;
inline constexpr std::uint64_t kPrepareKey = 0x0;     // u32
inline constexpr std::uint64_t kPrepareIndex = 0x14;  // s32, -1: the first free record
inline constexpr std::uint64_t kPrepareTail = 0x1930; // place (3 f32, NaN: the maker's), 3x3, scale, flags: to the end
// Shoot params. Size: at most 0x1998, the room the caller at main+0x3023608 leaves between the shoot params
// (sp+0x1930) and the prepare params after them (sp+0x32c8).
inline constexpr std::size_t kShootSize = 0x1998;
inline constexpr std::uint64_t kShootKey = 0x1928;    // u32
inline constexpr std::uint64_t kShootIndex = 0x192c;  // s32
inline constexpr std::uint64_t kShootTail = 0x1938;   // +0 u8, +1 u8 "that index", +0x10 3 f32, +0x1c f32 (NaN: none)
// What a block is besides its plain words (read from main for design-ganon-copy-shots-0144: the prepare built at
// main+0x284fc80 to 0x28500cc, the shoots at main+0x294090c to 0x2940da4 and main+0x29416a4 to 0x2941b9c).
inline constexpr std::uint64_t kPrepareName = 0x8;     // char*: the bone or socket ("": the tail's place); kept by the record
inline constexpr std::uint64_t kPrepareList = 0x18;    // the overwrite list
inline constexpr std::uint64_t kEmptyName = 0x3ee4f8c; // main+: the "" the nodes start with (main+0x284fc94)
inline constexpr std::uint64_t kShootList = 0x8;       // the overwrite list, after the vtable pointer
inline constexpr std::uint64_t kShootPlain = 0x1920;   // plain words from here to the class's end
inline constexpr std::uint64_t kShootTableA = 0x4981588;  // main+: class 1, 0x1980 bytes (OneShotShooterShoot, main+0x2940c9c)
inline constexpr std::uint64_t kShootTableB = 0x49df468;  // main+: class 2, 0x1998 bytes (the ground shots, main+0x2941a28)
// The overwrite list (main+0xc218a0 appends one to another): u32 capacity, entries pointer, u32 count, entries inline.
inline constexpr std::uint64_t kListEntries = 0x8;
inline constexpr std::uint64_t kListCount = 0x10;
inline constexpr std::uint64_t kListFirst = 0x18;
inline constexpr std::uint32_t kListCapacity = 0x20;
inline constexpr std::uint64_t kEntrySize = 0xc8;      // +0 u32 type, +8 its name's pointer (to +0x14), +0x10 u32 0x80
inline constexpr std::uint64_t kEntryName = 0x8;
inline constexpr std::uint64_t kEntryNameRoom = 0x10;
inline constexpr std::uint64_t kEntryText = 0x14;
inline constexpr std::uint32_t kEntryTextRoom = 0x80;
inline constexpr std::uint64_t kEntryValue = 0x98;
}  // namespace addr
static_assert(addr::kPrepareList + addr::kListFirst + addr::kListCapacity * addr::kEntrySize == addr::kPrepareTail);
static_assert(addr::kShootList + addr::kListFirst + addr::kListCapacity * addr::kEntrySize == addr::kShootPlain);

inline constexpr std::size_t kPrepareTailSize = addr::kPrepareSize - addr::kPrepareTail;  // 0x48
inline constexpr std::size_t kShootTailSize = 0x20;                                       // to +0x1958
inline constexpr std::size_t kTailSize = kPrepareTailSize;
inline constexpr std::size_t kMaxShots = 8;  // in one sample

using Kind = coop::protocol::BossShooterKind;
constexpr bool ValidKind(std::uint8_t k) { return k >= 1 && k <= 4; }  // 4: reflect (protocol 28)

// One call the owner's game took, and the owner's list (OBJECT_SAMPLE component 30, coop::protocol: `asked`, `index`,
// `tail` and `seq` as there).
using Shot = coop::protocol::BossShooterCall;
using Shots = coop::protocol::BossShooterCalls;
static_assert(kTailSize == coop::protocol::kBossShooterTail);
static_assert(kShootTailSize == coop::protocol::kBossShooterShootTail);
static_assert(kMaxShots == coop::protocol::kMaxBossShooterCalls);

// The owner's list after one more call (seq + 1, the oldest dropped past kMaxShots).
void Add(Shots& mine, Kind kind, std::uint32_t key, std::int32_t asked, std::int32_t index,
         const std::uint8_t* tail, std::size_t tail_size);

// Which of the owner's shots a copy makes next. `delivered`: the newest seq already made; `started`: false until
// this copy took a first sample from this owner. Started: every shot newer than `delivered`, in order. A first
// sample or an owner whose count is behind ours (a new owner): its count from 1, all of it when the list still holds
// its first shot (a new owner's first shots, twinrova-286). Not covered (shots from before we came, or a gap the
// list no longer covers): no old moment is made (bullets in flight end in their own game), only the owner's open
// prepares (OpenPrepares: a bullet it holds awake now is state, and its shoot follows), and the copy goes on from
// the owner's newest (`delivered` set to it).
struct Planned {
    std::vector<Shot> make;
    std::uint32_t delivered = 0;
    bool restarted = false;
    std::size_t open = 0;  // of `make`: the owner's open prepares of a list that did not cover (OpenPrepares)
};
Planned Plan(const Shots& owner, std::uint32_t delivered, bool started);
// The prepares of the list's newest whole run that no later shoot or sleep (or prepare of the same record) ended,
// in order. A shoot or sleep that asked < 0 ends the key's lowest record (as IndexMap::Local's "first").
std::vector<Shot> OpenPrepares(const std::vector<Shot>& recent);

// What the wrap answers a game's own call (phase 0). A copy's own AI call is not run: prepare answers -1 (what the
// game answers when no record is free; the node at main+0x28500d0 then fails), shoot and sleep answer false. Our
// caller's own call, an owner's and an unsynced boss's run.
enum class Role : std::uint8_t { none, owner, copy };
struct Answer {
    bool skip = false;
    std::uint64_t x0 = 0;
};
Answer OwnCall(Role role, Kind kind, bool our_call);

// A params block as this game's own node built it: its bytes and where they were.
struct Template {
    std::uint64_t at = 0;
    std::vector<std::uint8_t> bytes;
};
// The bytes for a copy at `to`: every aligned 8-byte word that points into the old block points into the new one.
std::vector<std::uint8_t> Rebased(const Template& t, std::uint64_t to);
// What a copy needs to build the block of one of the owner's calls (component 39).
using Body = coop::protocol::BossShooterBody;
using Bodies = coop::protocol::BossShooterBodies;
static_assert(coop::protocol::ShooterPlainBytes(Kind::shoot, 2) == addr::kShootSize - addr::kShootPlain);
// A shoot class's vtable (main+; 0: no such class) and the class of a block's vtable pointer (0: none we know).
std::uint64_t ShootTable(std::uint8_t cls);
std::uint8_t ShootClass(std::uint64_t vtable, std::uint64_t main_base);
// The Body of a node's own block (its bytes, read at `at`; `name`: a prepare's string at +8). Nothing when anything is
// not exactly as above or over the wire's limits (*why says what). Its seq is 0: the caller sets it.
std::optional<Body> ReadBody(Kind kind, const std::vector<std::uint8_t>& bytes, std::uint64_t at,
                             const std::string& name, std::uint64_t main_base, std::string* why);
// The whole params block for our memory at `to`: the constants, the owner's values, our record. `name_at`: where the
// prepare's name lies (never moved or changed: the game's record keeps the pointer). Empty: the shot and the Body do not
// belong together.
std::vector<std::uint8_t> BuildPrepare(const Shot& shot, const Body& body, std::uint64_t to, std::uint64_t name_at);
std::vector<std::uint8_t> BuildShoot(const Shot& shot, const Body& body, std::uint64_t to, std::uint64_t main_base,
                                     std::int32_t local_index);
// The owner's bodies that fit one sample: the newest first, each whole, then in order again.
Bodies FitBodies(const std::vector<Body>& bodies);

// The owner's shot written over a rebased block. False: the block is too small or the shot is of another kind.
// PatchPrepare asks the record the owner's caller asked (`asked`), never the owner's answer: each game numbers its
// own records. PatchShoot takes the record this game's prepare gave (`local_index`).
bool PatchPrepare(std::vector<std::uint8_t>& block, const Shot& shot);
bool PatchShoot(std::vector<std::uint8_t>& block, const Shot& shot, std::int32_t local_index);

// fix-rally-ball-origin-0152: a prepare's place (the tail's first 3 f32). The game wakes a bullet asleep at that place
// when the prepare names no bone or socket (main+0x2eb50a8: the params' place for "", else the maker's), and takes no
// place at all for a bullet that is awake (main+0x2eb5100: only actor states 6 and 3 get the wake request). So a node
// that prepares a ball in flight (a boss's parry of a returned rally ball) leaves it 0 0 0: unset.
bool PlaceUnset(const Shot& shot);
void SetPlace(Shot& shot, const std::array<float, 3>& place);

// A copy's record for each of the owner's: (key, the owner's index) -> ours, from the prepares we ran.
class IndexMap {
public:
    void Took(std::uint32_t key, std::int32_t owner_index, std::int32_t local_index);
    // A shoot or sleep the owner asked for `owner_index` (< 0: the node's "first prepared one", passed on as is).
    // Nothing: we never prepared it (it was before we came, or our prepare was refused): the call is not made.
    std::optional<std::int32_t> Local(std::uint32_t key, std::int32_t owner_index) const;
    void Slept(std::uint32_t key, std::int32_t owner_index);
    // The other way: the owner's index of our record `local_index` of `key` (nothing: not the owner's).
    std::optional<std::int32_t> Owner(std::uint32_t key, std::int32_t local_index) const;
    void Clear();
    std::size_t Size() const { return map_.size(); }

private:
    std::map<std::pair<std::uint32_t, std::int32_t>, std::int32_t> map_;
};

}  // namespace CoopBossShooter
