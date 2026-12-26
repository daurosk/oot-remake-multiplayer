// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix/barinade-arm-return-0153 (NEXT2-215): Barinade's arm that is off in its owner's game is cut here by her own cut.
//
// Her cut (OneshotBarinadeCutArm, main+0x295d8a0) does more than the arm's 'Break': it unbinds the Arm actor from her bone
// (its ModelBind), throws it, and turns that arm's two targets and its hit off. A copy has none of that from the owner: the
// cut verb the owner's game sends does run on it, but it cuts the arm that bits 4-6 of HER damage component's +0x132c
// name (read from main). With none of them set it cuts nothing. That a copy has none, because the hit was in the owner's
// game, is inferred, the writer of that word was not found: the cut's log line gives it (NEXT303, a player who was there), and one who comes back later never gets the verb at all. Only the
// sampled 'Break' plays: the arm stays tied to her. So an arm whose owner shows 'Break' while ours is still bound gets
// what her cut does for one arm:
//   - main+0x295e4e0 (Barinade, node, part 4/5/6, item 0/1/2, &bone name): the arm's Break, unbind and throw. The node only
//     goes into the play request (0 in ours, as in every play the Mover asks for);
//   - main+0x295e7b0 (node, &upper target, &target, item): the targets and the hit off. It reads only the actor of the
//     node ([[[node + 8] + 8] + 0x1f0]); the node block is ours;
//   - 'Break_Tentacle_Back' / '_Left' / '_Right' played on HER (main+0x2022a0), on the slot of the same name, asked by
//     name as her cut asks it (main+0xacd6d0: 9, 10, 11 of her 13). It runs the bone visibility animation Uparm_A / _B /
//     _C: her own model's upper arm goes, the stump shows. Without it the arm still hung there (NEXT2-223): that piece is
//     hers, not the Arm actor's. A sample carries slots 1 to 8 only (protocol::kMaxObjectSlots), so it never has these.
//     On slot 0 (NEXT303) her body's animation, put back the next frame, took it off again.
//
// NEXT2-353: a player who comes back sees her intro after that. It plays its own moves on her slots 9 to 11 and ends each
// on 'NotBreak_Tentacle_*', which shows the upper arm again (B's log and pictures; Break_Tentacle_* played once more took
// it away). So each arm cut here is watched while it is here and off: a NotBreak_Tentacle_* on its slot, or, with no event
// running, anything that is not its Break_Tentacle_*, gets the Break_Tentacle_* again. The intro's own moves are left alone
// while it runs. The watch needs no walk and no session (then for NotBreak_Tentacle_* only): her intro may outlast ours,
// and a held or slow game must not forget the arm, which is unbound by then and never cut again.
// Which of the three an Arm actor is comes from her own ActorHolder "Arm", asked as the cut asks it (the entry's slot
// 0xa8). Her tentacle's moves ('Down_Tentacle_Lp') are her other slots' animations, shared as before.
//
// Where our own hit named the arm, the owner's verb does cut it here: ours lets it go first (kVerbFrames of the owner's
// 'Break', its frames, not our clock) and does nothing on an arm that is unbound by then. A verb later than that, with
// our own hit's bits set, may cut the arm again: patches-v4 0096 stops only an arm with no ModelBind at all. Solo: no copies, nothing asked. LICHII_COOP_ARM_CUT=0 asks
// nothing. Read from main 1.1.1; tests/lichii/arm_cut_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_puppet.h"

namespace CoopArmCut {

inline constexpr std::string_view kBoss = "Enemy_DungeonBoss_Barinade";
inline constexpr std::string_view kArm = "Enemy_DungeonBoss_Barinade_Arm";
inline constexpr std::string_view kBreak = "Break";

namespace addr {
inline constexpr std::uint64_t kCut = 0x295e4e0;      // one arm's Break, unbind and throw
inline constexpr std::uint64_t kTargets = 0x295e7b0;  // its targets and its hit off
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kModelBind = 0x18;     // components: the ModelBind (main+0xf55ee0), 0 none
inline constexpr std::uint64_t kHolder = 0x110;       // components: the ActorHolder (main+0x93f170)
inline constexpr std::uint64_t kPhysics = 0x50;       // components: -> +0x20 the part list the cut looks in
inline constexpr std::uint64_t kPhysicsParts = 0x20;
inline constexpr std::uint64_t kPartCount = 0x148;    // part list (main+0x380b5f0): s32
inline constexpr std::uint64_t kPartRows = 0x150;     // -> rows of 0x10, +0 the part
inline constexpr std::uint64_t kPartIndex = 0x15f;    // u8 by part: its row
// ActorHolder (main+0x942c00): a table of 0x20 rows by name hash: +0 hash, +0x10 items, +0x18 -> their entries.
inline constexpr std::uint64_t kHolderRows = 0x28;
inline constexpr std::uint64_t kHolderSize = 0x34;
inline constexpr std::uint64_t kRowStride = 0x20;
inline constexpr std::uint64_t kRowCount = 0x10;
inline constexpr std::uint64_t kRowEntries = 0x18;
inline constexpr std::uint64_t kEntryActor = 0xa8;    // an entry's vtable: (entry, holder's actor) -> the held actor
inline constexpr std::uint64_t kDamage = 0x2b8;       // components: the damage component (main+0x833e00)
inline constexpr std::uint64_t kHitParts = 0x132c;    // its u16: bits 4, 5, 6 the arm our last hit on her named
inline constexpr std::uint64_t kAnimation = 0x40;     // components: her animation, asked by main+0xacd6d0
// The play request (main+0x2022a0): +0 actor, +8 name, +0x10 slot (s32), +0x14 rate, +0x18 and +0x1c -1 (unset),
// +0x20 skip if it plays already, +0x28 the asking node: both 0, as in every play the Mover asks for.
inline constexpr std::uint64_t kRequestSize = 0x30;
inline constexpr std::uint64_t kSlotOf = 0xacd6d0;    // (actor, &name) -> the slot of that name, 0 none, -1 no animation
// ModelBind: bound to something, as its unbind asks (main+0x960340).
inline constexpr std::uint64_t kBindActorBone = 0x80;  // s32, -1 none
inline constexpr std::uint64_t kBindLink = 0x20;
inline constexpr std::uint64_t kBindIdA = 0x38;        // u16, 0xffff none
inline constexpr std::uint64_t kBindIdB = 0x3a;
// Our block: the node, its owner and holder, and the name pointers.
inline constexpr std::uint64_t kNodeOwner = 0x08;
inline constexpr std::uint64_t kRequest = 0x40;
inline constexpr std::uint64_t kNames = 0x80;
inline constexpr std::uint64_t kSlotName = 0x90;  // after the two target names
inline constexpr std::uint64_t kOwner = 0xc0;
inline constexpr std::uint64_t kNodeHolder = 0x100;
inline constexpr std::uint64_t kNodeHolderActor = 0x1f0;
inline constexpr std::uint64_t kBlockSize = kNodeHolder + kNodeHolderActor + 0x10;
}  // namespace addr

inline constexpr std::uint32_t kArmHolder = 0xb0aee05f;  // Murmur3("Arm"), coop_holders.inc
struct Item {
    std::uint32_t part;           // the damage component's bit, the part list's name
    std::uint64_t bone;           // main+: 'Up_Arm_7_C' / '_L' / '_R'
    std::uint64_t upper, target;  // main+: 'TgtUpperArm1'.., 'TgtArm1'..
    std::uint64_t stump;          // main+: 'Break_Tentacle_Back' / '_Left' / '_Right'
};
inline constexpr std::array<Item, 3> kItems{Item{4, 0x3d0a511, 0x3cfd1f6, 0x3d714b5, 0x3ca6aaa},
                                            Item{5, 0x3ce450f, 0x3d579e4, 0x3cfd203, 0x3cd8963},
                                            Item{6, 0x3dcb450, 0x3d4a6dd, 0x3dbec26, 0x3df2f59}};

inline constexpr float kVerbFrames = 3.0f;        // the owner's Break this far in: its verb, if it cuts here, has run
inline constexpr std::uint64_t kStaleMs = 2000;   // no walk this long (a load): nothing is asked

inline constexpr std::uint32_t kAgainFrames = 30;  // game frames between two plays of an arm's Break_Tentacle_*
inline constexpr std::uint32_t kAgainMost = 10;    // and no more of them than this for one arm

inline constexpr std::uint64_t kUnnamedMs = 5000;  // a part in no holder place this long is said once

struct Off {
    std::uint64_t arm = 0;
    std::uint64_t boss = 0;
    float frame = 0.0f;  // of the owner's Break
};

class Cutter {
public:
    // Present thread, each objects walk: the arm copies whose owner shows them off, and whether an event runs here (her
    // intro).
    void Want(std::vector<Off> arms, bool event, std::uint64_t main, std::uint64_t now_ms);
    // Present thread, no scene (a load, the title), in a session or not: an arm made later is another one.
    void Forget();
    // The svc caller (CoopCallers contract, as CoopObstacleEnd::Ender).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);

private:
    enum class Asked : std::uint8_t { none, block, item, cut, targets, slot };
    std::optional<CoopPuppet::Call> NextArm(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> AskItem(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> Cut(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> Targets(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> AskSlot(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> Stump(CoopPuppet::Guest& guest, std::int32_t slot);
    std::optional<CoopPuppet::Call> Again(CoopPuppet::Guest& guest, bool only_not_break);
    std::optional<CoopPuppet::Call> Play(CoopPuppet::Guest& guest, std::uint64_t boss, std::uint32_t item, std::int32_t slot);

    struct Hidden {  // an arm cut here, her upper arm hidden with it
        std::uint64_t boss = 0;
        std::uint32_t item = 0;
        std::int32_t slot = 0;
        std::uint32_t frames = 0;  // since its Break_Tentacle_* was last played
        std::uint32_t again = 0;
    };

    std::mutex mutex_;  // everything
    std::vector<Off> arms_;
    std::set<std::uint64_t> done_;  // cut here, or not to be (said once)
    std::map<std::uint64_t, Hidden> hidden_;  // by Arm actor
    bool event_ = false;
    std::uint64_t main_ = 0;
    std::uint64_t wanted_ms_ = 0;
    std::uint64_t block_ = 0;
    Asked asked_ = Asked::none;
    bool failed_ = false;
    Off now_{};              // the arm looked at
    std::uint32_t item_ = 0;  // the holder item asked for it
};

Cutter& TheCutter();

// NEXT2-342: which of her arms or jellyfish an actor is. Every game's own Barinade makes them, and a player who comes back
// sees all of them at one point first, so neither their place nor their order names them. Her holder does: item 0, 1, 2 of
// "Arm" is the back, left and right arm for her cut (kItems) in every game. Asked as her cut asks it, the entry's slot 0xa8
// (0 while the item is empty, which the game tests for itself: main+0x942d74), until it answers.
struct PartHolder {
    std::uint32_t hash;  // coop_holders.inc
    std::uint32_t items;
    std::string_view name, child;
};
inline constexpr std::string_view kJellyfish = "Enemy_DungeonBoss_Barinade_Jellyfish";
inline constexpr std::array<PartHolder, 3> kPartHolders{PartHolder{kArmHolder, 3, "Arm", kArm},
                                                        PartHolder{0xa69f912d, 5, "JellyfishFirst", kJellyfish},
                                                        PartHolder{0x768dd3bd, 5, "JellyfishSecond", kJellyfish}};
// Named by its holder's item, and by nothing else: until that is known it has no id.
constexpr bool IsHeldPart(std::string_view name) { return name == kArm || name == kJellyfish; }

struct PartItem {
    std::uint64_t boss = 0;
    std::uint32_t holder = 0;  // the name's hash
    std::uint32_t item = 0;
};
struct Part {
    std::uint64_t actor = 0;
    std::string_view name;  // kArm or kJellyfish
};

class Namer {
public:
    // Present thread, each objects walk: every held part and every Barinade in it. The items known so far, by actor.
    std::map<std::uint64_t, PartItem> Want(const std::vector<Part>& parts, const std::vector<std::uint64_t>& bosses,
                                           std::uint64_t now_ms);
    // The svc caller: each item of the wanted parts' holders, once a frame until all are known.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);

private:
    struct Query {
        std::uint64_t entry_call = 0, entry = 0;
        PartItem item;
    };
    std::optional<CoopPuppet::Call> Ask();

    std::mutex mutex_;  // everything
    std::map<std::uint64_t, std::string> parts_;
    std::vector<std::uint64_t> bosses_;
    std::map<std::uint64_t, PartItem> known_;
    std::vector<Query> queries_;
    std::uint64_t wanted_ms_ = 0;
    std::uint64_t since_ms_ = 0;  // a part without an item since
    bool said_ = false;
};

Namer& TheNamer();

}  // namespace CoopArmCut
