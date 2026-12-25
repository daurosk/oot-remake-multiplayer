// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Forest Temple basement's turning floor (docs/dungeon.md, "The turning floor"): Obj_ForestTemple_PivotedFloor_A_01
// at 0 59.5 -3.5, room 27, a capstan a player grabs by one of its two bars and pushes; each push turns it an eighth of
// a lap. Its direction is the int flag ForestTemple_SageOfForest_PivotedFloor_A_01 (InitialDirIndexGameDataPath),
// which co-op shares, but the floor reads it only when the room loads: a turn in one game left the other games' floor
// where it was (run st-pivot, 2026-11-21: the flag set under a loaded floor did nothing). Run st-pivot3 measured a
// push: the actor's own 3x3 turns (yaw 0 to -45 in about 1.4 s, even steps) while the other game's stays at 0, and at
// the turn's end the flag reads 7 (0 before): the yaw is 45 x the direction.
//
// So each game turns its own floor to the shared direction: when the flag's direction and the floor's yaw differ and
// the floor has rested at a direction (a multiple of 45 degrees) for kOwnQuietMs (never during our own player's push,
// which starts slower than a look can tell from one look to the next), our floor is turned the shortest way at the game's own speed (45 degrees in
// 1.4 s) through the game's set-matrix call, which moves its collision too. A player standing on the ring is carried
// with it or shut in by its walls (the design: "blocking them in is better, since it's close and an easy unblock").
// Plain logic: tested in tests/lichii/pivot_test.cpp; coop_objects.cpp reads the floor and drives it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopPivot {

inline constexpr std::string_view kActor = "Obj_ForestTemple_PivotedFloor_A_01";
inline constexpr std::string_view kFlag = "ForestTemple_SageOfForest_PivotedFloor_A_01";
inline constexpr std::uint32_t kFlagHash = 0x4037fff8;
// Row 362: the floor's grab (its ForceControl input) is fed by OR(the basement step switch's focus camera, this saved
// flag) in Logic/ForestTemple_Level_Room_17_Prefab_60db; coop_dungeon.cpp shares the flag.
inline constexpr std::string_view kSwitchFlag = "ForestTemple_Room17_Switch_On_01";
inline constexpr std::uint32_t kSwitchFlagHash = 0x985d21fd;
inline constexpr std::string_view kGrabInput = "ForceControl";

// Row 362, read from the floor's AI (AI/Obj_ForestTemple_PivotedFloor_A_01.root.ainb, in its pack) and the shared
// AI/Capstan.module.ainb (AI.Global pack):
// - ForceControl and Burn only light the floor's torches (ForceControl and Burn: OneShotChemicalRequestIgnite;
//   ForceControl off: put out). They do not gate the grab.
// - The grab prompt is the Capstan module's attention: on while the module input IsSendAttention is on (the floor
//   passes 1) and its blackboard s32 CurrentRotateState is 0; off while it is 1 or 2 (a push turning it). The grab
//   itself (its saddle) is off while the floor's blackboard bool CanRidden is 0 (GrabObjectRidableChange...module).
// - A push counts from the blackboard s32 CurrentDirIndex: QueryObjCapstanCalcNextMoveAngle(CurrentDirIndex, the
//   hinge's angle) gives its TargetIndex; at its end the AI puts CurrentDirIndex and MovedDirIndex to it, snaps the
//   body to that direction's matrix (QueryCapstanCalcTargetDirIndexMtx) and the floor writes its DirIndex to kFlag.
//   CurrentDirIndex is set from kFlag only when the floor is made. So after a turn we drove, the floor's AI still
//   counted from its old direction: our player's next push snapped the floor to old +-1 (a jump) and wrote that
//   wrong direction to every game. The Mover now sets both keys, with the game's own setter, when our turn ends,
//   in the Capstan module graph's own board (FindAiKey below; not the actor's blackboard, which has neither key).
inline constexpr std::array<std::string_view, 2> kDirKeys{"CurrentDirIndex", "MovedDirIndex"};
inline constexpr std::string_view kRotateStateKey = "CurrentRotateState";
inline constexpr std::string_view kCanRiddenKey = "CanRidden";
inline constexpr int kPushPerLap = 8;  // CapstanParam PushPerLap

// `dir` as the floor's AI keeps it: 0..7.
int DirOf(int dir);

// Row 362, the receiver's side. The bars' two attention clients (Obj_ForestTemple_PivotedFloor_A_01_Grab_01/_02) send
// ActionType Grab (murmur3 0x7527438e) with only an AreaFan and an AreaBox check (murmur3 0xaae56150, 0xaac1cced),
// 15 m: nothing co-op touches. The player's A press (its do action, coop_dbno_body.h kWorkDoAction) is the ActionType
// the receiver's pick takes: the first valid target of category 0 of its sorted list (patch 0051's note), so another
// target sorted first (a Talk, a Lift or LockOn copy of another player) takes A from the bars with the floor's own
// gate open. The enum, as its names follow in main ("None", "Talk", ..., "Crawl", "Grab", ...): Crawl 14 is the value
// issue 337 proved in a game, so Grab is 15.
inline constexpr std::int64_t kActionGrab = 15;
// The enum's name of an ActionType ("?" past the names read from main).
std::string_view ActionName(std::int64_t type);
// Beside the bars: the do action (-1: not read) when a Grab target is in our Link's attention list `types` (each
// entry's ActionType, -1 not valid); kNoGrabNear when none is (not at a bar, or the bars' attention is off).
inline constexpr int kNoGrabNear = -2;
int GrabPick(const std::vector<std::int64_t>& types, std::optional<std::uint32_t> action);

// fix-pivot-dir-keys (row 651: 7x "CurrentDirIndex, MovedDirIndex not found in its blackboard", and every grab note
// "nothing"): these keys are NOT in the actor's blackboard ([[[actor + 0x270]] + 0x10], coop_brain_state.h). That one
// holds only the keys of the actor's BlackboardParamTables (the floor's pack: GrabObject_MoveState,
// InitialDirIndexGameDataPath, IsSuccessSetSaddleOffset). CurrentDirIndex, MovedDirIndex and CurrentRotateState are
// AI/Capstan.module.ainb's own blackboard params and CanRidden the root .ainb's: each AI graph keeps its own board.
// Read from main (build e0f3ccfaf50065ae):
// - ExecuteBlackboardSetS32's update main+0x2642e20 picks its board by [node + 0x50]: 1 the actor's (the old path,
//   main+0x2642f14), 3 the AS's, 0 the graph's own [[node + 8] + 0x20] (main+0x2642e98): the game's s32 name lookup
//   is its vtable +0x2e8 (board, &name) -> index or -1 (main+0x2642ee0), its setter vtable +0x70 (board, w1 index,
//   w2 value) (main+0x2642eac). ExecuteBlackboardSetBool (main+0x7ac318) the same with +0x88.
// - The board's class (vtable main+0x4c26718, found by the bool setter main+0x37a83d0 that SetBool checks for): its s32
//   lookup main+0x37a7ca0 reads its AINB file [board + 0x110]: name table [file + 0x30] (u16 count +0x08 and first
//   +0x0a for the s32 group, +0x20 / +0x22 for the bools; entries of 8 bytes from +0x38, name = the low 22 bits, an
//   offset into the string pool of the file's bytes [file + 0x10] at s32 [bytes + 0x24]). Its s32 setter main+0xc5610:
//   a key bound elsewhere (16-byte entries [board + 0x98], count [board + 0x90]: s8 +0 or s16 +2 not negative) is
//   forwarded; else, with [board + 0x118] 0, the value is [[board + 0x28] + 4 i] (count [board + 0x20]). The bools:
//   binds [board + 0xc8] / [board + 0xc0], values [[board + 0x58] + i] (count [board + 0x50]) (main+0x37a83d0).
// - From the actor: the actor's update (main+0x2c23898) runs two AI components of its table [actor + 0x270], each a
//   list {u32 count, entries at +8} whose entry's runner is [entry + 0x18]:
//   . [table + 0x48] (fix-pivot-no-ai-boards, rows 1296/1304: the turning floor's, an object's root AI): its list at
//     [ai + 0x28], the entry run now at s32 [ai + 0x1c] (main+0x2c238ac..0x2c23cb8, runner update main+0xc7780);
//   . [table + 0x188], the BSA (an enemy's, coop_boss_native.h kComponentBsa): its list at [ai + 0x1b0], entries
//     6..8 run (main+0x2c2398c, 0x2c239a0, 0x2dcb8c0; runner update main+0xc2090). The floor has none: only walking
//     this one found no graph ("not found in its AI's boards (none)").
//   Both runner updates read the same state ([[runner + 0x20]], main+0xc20e8 / 0xc77f4); its state
//   [[runner + 0x20]] (main+0xc20e8) lists its graph's nodes at [state + 0x98] (16 bytes each, s32 count
//   [state + 0x90], main+0xc217c); a node's graph is [node + 8]; a graph's nodes [graph + 0x68] (u32 count +0x60,
//   main+0xc9a38). A module's graph: the calling node's +0x28 is the module's state (main+0xc8430), and the module
//   graph's +0xa8 is that calling node (Element_ModuleIF_Child, main+0xc8414 / 0x74e150), checked both ways.
namespace ai {
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentObjAi = 0x48;  // an object's AI (the floor's)
inline constexpr std::uint64_t kObjAiRunners = 0x28;
inline constexpr std::uint64_t kComponentAi = 0x188;    // the BSA (enemies)
inline constexpr std::uint64_t kAiRunners = 0x1b0;
inline constexpr std::uint64_t kRunnersEntries = 0x8;
inline constexpr std::uint64_t kEntryRunner = 0x18;
inline constexpr std::uint64_t kRunnerState = 0x20;
inline constexpr std::uint64_t kStateCount = 0x90;
inline constexpr std::uint64_t kStateNodes = 0x98;
inline constexpr std::uint64_t kStateNodeSize = 0x10;
inline constexpr std::uint64_t kNodeGraph = 0x8;
inline constexpr std::uint64_t kNodeModuleState = 0x28;
inline constexpr std::uint64_t kGraphFile = 0x10;
inline constexpr std::uint64_t kGraphBoard = 0x20;
inline constexpr std::uint64_t kGraphNodeCount = 0x60;
inline constexpr std::uint64_t kGraphNodes = 0x68;
inline constexpr std::uint64_t kGraphCaller = 0xa8;
inline constexpr std::uint64_t kFileBytes = 0x10;
inline constexpr std::uint64_t kFileNames = 0x30;
inline constexpr std::uint64_t kBytesName = 0x08;     // u32: the file's own name in the pool ("Capstan.module")
inline constexpr std::uint64_t kBytesStrings = 0x24;  // s32: the string pool
inline constexpr std::uint64_t kNamesS32 = 0x08;
inline constexpr std::uint64_t kNamesBool = 0x20;
inline constexpr std::uint64_t kNamesEntries = 0x38;
inline constexpr std::uint32_t kNameMask = 0x3fffff;
inline constexpr std::uint64_t kBoardFile = 0x110;
inline constexpr std::uint64_t kBoardS32Count = 0x20;
inline constexpr std::uint64_t kBoardS32Values = 0x28;
inline constexpr std::uint64_t kBoardBoolCount = 0x50;
inline constexpr std::uint64_t kBoardBoolValues = 0x58;
inline constexpr std::uint64_t kBoardS32BindCount = 0x90;
inline constexpr std::uint64_t kBoardS32Binds = 0x98;
inline constexpr std::uint64_t kBoardBoolBindCount = 0xc0;
inline constexpr std::uint64_t kBoardBoolBinds = 0xc8;
inline constexpr std::uint64_t kBoardBindSize = 0x10;
inline constexpr std::uint64_t kBoardShared = 0x118;
inline constexpr std::uint64_t kVtS32Set = 0x70;
inline constexpr std::uint64_t kVtBoolSet = 0x88;  // as ExecuteBlackboardSetBool calls it
inline constexpr std::size_t kMaxGraphs = 32;   // the floor has a root, a post-calc root and a few modules
inline constexpr std::uint32_t kMaxNodes = 4096;
inline constexpr std::int32_t kMaxStateNodes = 256;
inline constexpr std::uint32_t kMaxRunners = 16;
}  // namespace ai

using ReadFn = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;
// One AI graph of an actor: its own board and its AINB file's name.
struct AiGraph {
    std::uint64_t graph = 0;
    std::uint64_t board = 0;
    std::string file;
};
// Every AI graph of `actor` (its runners' graphs and, through each module call, the module's), at most ai::kMaxGraphs;
// none when a read fails.
std::vector<AiGraph> AiGraphsOf(const ReadFn& read, std::uint64_t actor);
// The index of the key `name` in `board`'s s32 (is_s32) or bool group, by the game's own lookup (whole name); none
// when the board does not name it or a read fails.
std::optional<std::int32_t> BoardIndex(const ReadFn& read, std::uint64_t board, std::string_view name, bool is_s32);
// The value the board keeps itself at `index`; none when the key is bound to another board or a read fails.
std::optional<std::int32_t> BoardValue(const ReadFn& read, std::uint64_t board, std::int32_t index, bool is_s32);
// A key found in one of the actor's AI graphs.
struct AiKey {
    std::uint64_t board = 0;
    std::int32_t index = -1;
    std::string file;
};
// The first of the actor's AI graphs whose board names `name`; none when no graph does.
std::optional<AiKey> FindAiKey(const ReadFn& read, std::uint64_t actor, std::string_view name, bool is_s32);
// The names of `graphs`' files, for a log line ("Obj_..._A_01.root, Capstan.module").
std::string GraphFiles(const std::vector<AiGraph>& graphs);

inline constexpr float kStepDeg = 45.0f;             // yaw = 45 x direction (st-pivot3: a push to yaw -45, flag 7)
inline constexpr std::uint64_t kStepMs = 1400;        // one push's turn
inline constexpr std::uint64_t kOwnQuietMs = 600;     // turned only once it has rested this long
inline constexpr float kSameDeg = 1.5f;               // closer than this: at the direction (or a resting place)
inline constexpr float kStillDeg = 0.05f;             // a look to look change bigger than this: it is moving

// The yaw (degrees, -180..180) of direction `dir` (any whole number; 8 a lap).
float YawOfDir(int dir);
// b - a the short way round (degrees, -180..180).
float Short(float a, float b);

// A turn we drive: from `from` to `to` (the short way), started at `start_ms`, `ms` long.
struct Turn {
    float from = 0.0f;
    float to = 0.0f;
    std::uint64_t start_ms = 0;
    std::uint64_t ms = 0;
    // The yaw at `now_ms` (the end's once done).
    float At(std::uint64_t now_ms) const;
    bool Done(std::uint64_t now_ms) const { return now_ms >= start_ms + ms; }
};

// One floor's follower: Look() each scan with our floor's yaw and the shared direction; a turn to drive comes back
// when one starts. The driver writes Turn::At every game frame until Done.
class Follower {
public:
    // `yaw`: our floor's yaw now; `dir`: the shared flag (none: not known yet). Returns a new turn to drive.
    std::optional<Turn> Look(std::uint64_t now_ms, float yaw, std::optional<int> dir);
    // The turn being driven (none: idle or our game's own).
    const std::optional<Turn>& Driving() const { return driving_; }
    // A new floor (the room loaded again): what was seen is forgotten.
    void Reset();

private:
    std::optional<float> last_yaw_;
    std::uint64_t still_ms_ = 0;  // since when our floor has not moved (0: not seen still yet)
    std::optional<Turn> driving_;
};

// fix-mirror-push-after-turn-0153: the other two capstans (coop_world.cpp IsCapstan) keep the same two keys
// (kDirKeys) and CurrentRotateState on an AI graph's own board, set from the outside only when the actor is made, so
// our player's push after another player's turn started from the old direction. Read from the romfs (their packs):
// - Obj_SpiritTemple_CapstanMirror_A_01: its own _LocalModule_9857d2bf03d8.module, not Capstan.module. Its turn is an
//   animation of its bones, not the actor's 3x3 (no matrix node; AS commands Wait_RotationIndex<n> and
//   RotationNormal/Reverse_RotationIndex<n>to<m>), so the shifter wire has no turn to carry. At rest and not pushed
//   the module plays Wait_RotationIndex<CurrentDirIndex> each update: setting the keys turns the mirror too, natively.
//   The push's end writes the direction to its saved Int (coop_dungeon.h CapstanDir), which co-op shares: that Int is
//   the direction it must have. Room 19's ResetRotate zeroes the Int and makes the mirror again (RespawnTrigger, the
//   same input), so there too the mirror shown is the Int's.
// - Obj_ShadowTemple_Statue_A_01: Capstan.module with PushPerLap 6 (60 degrees a push, not 45), made at direction 0.
//   Its turn is the actor's 3x3, which the shifter wire puts here: its direction is its yaw at rest. The game's
//   matrix of a direction (QueryCapstanCalcTargetDirIndexMtx, main+0x29d8260): 2 pi x dir / PushPerLap about y, on the
//   placed rotation (actor +0x2f8), which the one placed statue has none of.
struct CapstanKind {
    std::string_view actor;
    std::string_view scene;
    int per_lap = 0;
    bool by_int = false;  // its direction is its saved Int (else its yaw)
};
inline constexpr std::array<CapstanKind, 2> kCapstans{{
    {"Obj_SpiritTemple_CapstanMirror_A_01", "SpiritTemple", 8, true},
    {"Obj_ShadowTemple_Statue_A_01", "ShadowTemple", 6, false},
}};
// The kind of the actor `name`; null when it is neither.
const CapstanKind* CapstanOf(std::string_view name);
// The direction (0..per_lap-1) a capstan resting at `yaw` degrees has; none part way between two.
std::optional<int> DirOfYaw(float yaw, int per_lap);

// One capstan's keys: Look() with the direction it must have, its AI's CurrentDirIndex and its CurrentRotateState (none:
// not read). Returns the direction to set once the two have differed, the same two, at rest for kOwnQuietMs: our own
// push ends by setting the key first and the Int just after. Asked at most kDirAsks times for the same two.
inline constexpr int kDirAsks = 3;
class DirFollower {
public:
    std::optional<int> Look(std::uint64_t now_ms, std::optional<int> want, std::optional<int> current,
                            std::optional<int> rotate_state);

private:
    std::optional<std::uint64_t> since_;
    int want_ = -1;
    int current_ = -1;
    int asks_ = 0;
};

} // namespace CoopPivot
