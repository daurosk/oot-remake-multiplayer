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
//
// fix-phantom-no-attack-r6-0152 (still a LOG BUILD): gate run 1 and 2 had both checks open and no attack. Read again
// from the same file, with each node's inputs: node 16 (and so 17, the ask of the selector) takes output 0 of node 4,
// isForbidAttackPermission; node 59, which holds the flight branch (ForcedResult 0 = busy), takes output 1,
// IsTargetInfoUpToDate, through the file's expression 0 (a logical NOT). So there is a THIRD wait, asked first:
// 0. He flies on while his target info is NOT up to date. The query (main+0x2aee698) answers "up to date" when the
//    slot's f32 at +0xc8 is 0.0. Only the game's slot update writes 0 there (main+0x37eac0), on the same path that
//    stores the attack place and sets bit 1 of +0xdc a little later (main+0x37f018); every frame it does not get
//    there adds the frame's time (main+0x37b350, 0x37f3a0). Bit 1 clear for good = that path is not run.
//    The update's checks before it, in order: the slot's link holds an actor whose +0x458 equals the slot's +0x00 and
//    whose state is 2 to 5 (main+0x37a9e0); its +0xd8 equals the actor's (else the game sets the slot anew,
//    main+0x88efe0); the actor's team [[actor+0x270]+0x130]+0x28 equals the slot's +0xdf; the slot's +0x12d is not
//    (b & 5) == 4. The line names the first that fails.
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
// fix-phantom-no-attack-r6-0152: what the game's update of a Target slot reads before it calls the slot up to date
// (main+0x37b2c0 -> 0x37a9e0 -> 0x37e980; the query's IsTargetInfoUpToDate is slot+0xc8 == 0.0, main+0x2aee698).
inline constexpr std::uint64_t kSlotActorId = 0x00;       // u32: must equal its actor's +0x458 (main+0x37ac08)
inline constexpr std::uint64_t kSlotPos = 0x20;           // 3 x f32
inline constexpr std::uint64_t kSlotAttackPos = 0x74;     // 3 x f32, stored with bit 1 of +0xdc (main+0x37f018)
inline constexpr std::uint64_t kSlotSinceUpdate = 0xc8;   // f32: set 0 by the update (main+0x37eac0), else += dt
inline constexpr std::uint64_t kSlotAffiliation = 0xdf;   // u8: must equal its actor's team (main+0x37ea2c)
inline constexpr std::uint64_t kSlotSinceSet = 0x124;     // f32
inline constexpr std::uint64_t kSlotModes = 0x12c;        // u8 x 3: +0x12c, +0x12d ((b & 5) == 4: no update, main+0x37eaa4), +0x12e
inline constexpr std::uint64_t kActorId = 0x458;          // u32
inline constexpr std::uint64_t kComponentTeam = 0x130;    // its +0x28 u32: the team (6: none)
inline constexpr std::uint64_t kTeamValue = 0x28;
inline constexpr std::uint64_t kComponentSense = 0x1c0;   // its +0x20 u32: main+0x37b2e0 sets bits 5|6 of +0xdc from it
inline constexpr std::uint64_t kSenseFlags = 0x20;
inline constexpr std::uint64_t kComponentPlaces = 0x128;  // the attack place's lookup (main+0x78d930)
inline constexpr std::uint64_t kPlacesOff = 0x848;        // u32: a set bit 0 = no place 0
inline constexpr std::uint64_t kPlacesSkip = 0x858;       // u32
inline constexpr std::uint64_t kPlacesCount = 0x868;      // u32: 0 = no place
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

// fix-phantom-no-attack-r6-0152: the third wait of his action sequence (node 59: Fly / Turn go on while NOT
// IsTargetInfoUpToDate) and each value the game's slot update checks on its way to "up to date".
struct Info {
    bool read = false;            // the slot's part was read
    std::uint32_t slot_id = 0;    // slot+0x00
    float since_update = 0.0f;    // slot+0xc8 (0 = up to date)
    float since_set = 0.0f;
    std::uint8_t affiliation = 0;
    std::uint8_t modes[3]{};      // +0x12c, +0x12d, +0x12e
    float pos[3]{};
    float attack_pos[3]{};
    bool actor = false;           // the target's part was read
    std::uint32_t actor_id = 0;   // target+0x458
    std::uint32_t actor_state = 0;
    bool team_read = false;
    std::uint32_t team = 0;
    bool sense_read = false;
    std::uint32_t sense = 0;
    bool places_read = false;
    std::uint32_t places = 0, places_off = 0, places_skip = 0;
};
// The first of the game's checks that keeps the slot from being updated, in the game's order; "" when none of the
// read ones does.
std::string StaleWhy(const Info& i, std::uint8_t kind, std::uint8_t forbid);

struct Gate {
    Info info;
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

enum class Closed : std::uint8_t { unread, open, permission, ball, both, stale };
const char* ClosedText(Closed c);
// Which check is closed. The ball counts for kKeyLightBall only (the pick of his basic attack).
Closed Verdict(const Gate& g);
// The values, no time in it (the watch compares it).
std::string Text(const Gate& g, std::string_view who);
// The values that move every frame (times, places): said with a line, never a reason for one.
std::string Moving(const Gate& g);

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
