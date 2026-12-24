// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-phantom-no-attack-r5-0152 (LOG BUILD, not a fix): what keeps a rally boss's attack closed, read from the game's
// own state each frame and logged when it changes and every 5 s. It writes nothing and answers nothing.
//
// Phantom Ganon and Ganondorf fly ('Fly' / 'Turn') and throw nothing while one of two game checks is closed
// (game data: Enemy_DungeonBoss_Ganondorf_FlyingBattle.actionseq.root, his ActionVerbContainerSelector):
// 1. His action sequence runs its flight branch (nodes 31 / 59 / 21 / 27: Fly when he faces his target, Turn when
//    not) while QueryTargetGetTargetInfoActor says isForbidAttackPermission, and asks the attack selector (node 22)
//    only when it does not (nodes 16 / 17). That output is bit 0 of the u8 at his Target slot + 0xdc (main+0x2aee848).
//    The game's slot update writes it (main+0x37ea88): the slot's actor's component [[actor+0x270]+0x248], its u16 at
//    +0x36, bits 1 and 2: one set = forbidden; no such component = not forbidden. Each frame the manager that walks
//    those components copies +0x34 (the frame's new flags) to +0x36 (main+0x36d094; in its other branch only bits 1
//    and 2, main+0x36d19c).
// 2. The selector picks [BasicAttack, Parry] only with PickConditionShootableRest(LightBall, 1), else [Fly] (60 s).
//    main+0x2eb4500: the key's entry needs bit 1 of its u8 at +0x36; of its first min(+0x8, +0x34) records it counts
//    one at rest (main+0x3036610: its bullet's handle holds an actor in state 3 or 6, the record's state +0xde is 0,
//    the actor's word +0x30 has none of 0x10000 and 0x280000) or, with the entry's s32 at +0x24 not negative, one
//    whose handle holds and whose state is 3.
// Which of the two is closed after his fall was not in the logs of 2026-12-24 (g445-pgA): this line says it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace CoopBossAttackGate {

namespace addr {
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentTarget = 0x418;  // CoopBossWatch::aim_addr
inline constexpr std::uint64_t kSlots = 0x28;
inline constexpr std::uint64_t kSlotPermission = 0xd8;    // u32 (read with the flag at main+0x2aee840; meaning not read)
inline constexpr std::uint64_t kSlotForbid = 0xdc;        // u8, bit 0: isForbidAttackPermission
inline constexpr std::uint64_t kSlotKind = 0x12a;         // u8: 2 an actor
inline constexpr std::uint64_t kComponentBalance = 0x248; // the slot's actor's component main+0x37ea50 reads
inline constexpr std::uint64_t kBalanceNew = 0x34;        // u16: this frame's flags
inline constexpr std::uint64_t kBalanceNow = 0x36;        // u16: the flags read
inline constexpr std::uint16_t kBalanceForbid = 0x6;      // bits 1 and 2
// The Shooter (coop_shot_reflect.h, coop_shooter_probe.h).
inline constexpr std::uint64_t kComponentShooter = 0x3d8;
inline constexpr std::uint64_t kShooterMap = 0x20;
inline constexpr std::uint64_t kShooterSlots = 0x2c;
inline constexpr std::uint64_t kEntrySize = 0x38;
inline constexpr std::uint64_t kEntryCount = 0x8;      // u32
inline constexpr std::uint64_t kEntryRecords = 0x10;   // u64
inline constexpr std::uint64_t kEntryReserve = 0x24;   // s32: not negative = a record in state 3 counts too
inline constexpr std::uint64_t kEntryMax = 0x34;       // u8
inline constexpr std::uint64_t kEntryFlags = 0x36;     // u8, bit 1 needed
inline constexpr std::uint64_t kRecordSize = 0xf8;
inline constexpr std::uint64_t kRecordHandle = 0x20;
inline constexpr std::uint64_t kRecordState = 0xde;    // u8, then the asked state and bit 0 "one is asked"
inline constexpr std::uint64_t kHandleHolder = 0x8;
inline constexpr std::uint64_t kHandleId = 0x10;       // u32, -1 none
inline constexpr std::uint64_t kHolderActor = 0x40;
inline constexpr std::uint64_t kHolderId = 0x48;
inline constexpr std::uint64_t kActorState = 0x2c;     // u32, then the request word +0x30
inline constexpr std::uint32_t kActorAsleepA = 3;
inline constexpr std::uint32_t kActorAsleepB = 6;
inline constexpr std::uint32_t kActorBusyBit = 0x10000;
inline constexpr std::uint32_t kActorBusyBits = 0x280000;
inline constexpr std::uint8_t kRecordReserved = 3;
}  // namespace addr

// murmur3 of the selector's keys (Phantom Ganon's and Ganondorf's PickConditionShootableRest).
inline constexpr std::uint32_t kKeyLightBall = 0x22c6d8cd;        // "LightBall"
inline constexpr std::uint32_t kKeyChargeLightBall = 0xee883738;  // "ChargeLightBall" (Ganondorf)
inline constexpr std::uint32_t kMaxSlots = 1024;
inline constexpr std::uint32_t kMaxRecords = 8;
inline constexpr std::uint64_t kSayEveryUs = 5'000'000;
inline constexpr std::uint64_t kSayGapUs = 250'000;  // a value that flips every frame: 4 lines a second at most

// Guest memory; false: not read.
using Reader = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;

struct Record {
    std::uint8_t state = 0;
    std::uint8_t asked = 0;
    std::uint8_t is_asked = 0;
    bool handle = false;             // its bullet's handle holds an actor
    std::uint32_t actor_state = 0;   // the bullet's (+0x2c)
    std::uint32_t requests = 0;      // the bullet's (+0x30)
};
// The game's rule for one record (main+0x3036610, then main+0x2eb45d8 with the entry's +0x24).
bool AtRest(const Record& r, std::int32_t entry_reserve);

struct Ball {
    std::uint32_t key = 0;
    std::uint8_t flags = 0;
    std::int32_t reserve = -1;
    std::uint32_t count = 0;  // min(+0x8, +0x34): the records the game looks at
    std::vector<Record> records;
};
// PickConditionShootableRest(key, 1) as the game answers it.
bool AtRest(const Ball& b);

struct Gate {
    bool slot = false;           // his Target slot 0 was read
    std::uint8_t kind = 0;
    std::uint8_t forbid = 0;     // the whole u8; bit 0 is what his node reads
    std::uint32_t permission = 0;
    std::uint64_t target = 0;    // the slot's actor (0 none)
    bool balance = false;        // the target has the component
    std::uint16_t balance_new = 0;
    std::uint16_t balance_now = 0;
    std::vector<Ball> balls;     // the keys found in his Shooter
};
// Reads the gate of `boss`; `target` is his slot 0's actor as the caller resolved it (0 none).
Gate ReadGate(const Reader& read, std::uint64_t boss, std::uint64_t target, std::span<const std::uint32_t> keys);

enum class Closed : std::uint8_t { unread, open, permission, ball, both };
const char* ClosedText(Closed c);
// Which check is closed. The ball counts for kKeyLightBall only (the pick of his basic attack).
Closed Verdict(const Gate& g);
// The values, no time in it (the watch compares it).
std::string Text(const Gate& g, std::string_view who);

// One line when a boss's text changes (kSayGapUs apart at least, a new verdict at once) and every kSayEveryUs.
class Watch {
public:
    std::optional<std::string> Step(std::uint64_t now_us, std::uint64_t key, const std::string& name, const Gate& g,
                                    std::string_view who);
    void Forget(std::span<const std::uint64_t> alive);

private:
    struct Seen {
        std::string text;
        Closed closed = Closed::unread;
        std::uint64_t said_us = 0;
        bool said = false;
    };
    std::map<std::uint64_t, Seen> seen_;
};

}  // namespace CoopBossAttackGate
