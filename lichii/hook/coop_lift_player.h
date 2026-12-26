// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: one player lifts, carries, throws or sets down another (docs/native-puppets.md,
// "Lifting another player"; docs/protocol.md, "Player lift"). The rules only, without any game or network
// code (tests/lichii/lift_player_test.cpp); coop_lift_player_game.cpp is the glue.
//
// - Owner rule (2026-12-14, build-carry-any-age-0144; was young-only since 2026-11-19): every player carries every
//   other player, whatever either age: young carries adult, adult carries young, adult carries adult, young carries
//   young, each as Link carries Ruto in Jabu-Jabu. No age code decides a pair: the pack gives every copy, child
//   and adult (CoopPuppet_Child*, CoopPuppet_Adult*), and the real Player_Child and Player_Adult the same
//   LiftableRef, the Lifter asks for a copy whose player's age is known (CopyView::aged, re-read every frame), and
//   the lifted game refuses only while its own age is not read (Local::aged; not_young on the wire, kept for older
//   builds, now means 'age not read') and frees itself once it is not read for a frame (its Link falls by its own
//   character controller, the game's own drop). The carried Link sits where the game's own Lifter puts the
//   Liftable: Ruto's LiftPosOffset from the lifter's own hand bone, so a carried player's feet are in the
//   carrier's raised hands and its body over the carrier's head for every pair of sizes (the bone moves with the
//   carrier's size; the carried size only adds height above it).
// - The lift itself is the game's own: the child copy built with the pack switch --puppet-liftable has a
//   LiftableRef, Ruto's (Npc_Zora_Ruto_Child_001's LiftableParam: her LiftableType, offsets and weight), so our
//   Link's own lifter picks it up, carries it and throws or sets it down with the game's Ruto set (Player AS:
//   Lift_Ready_Ruto, Lift_Up_Ruto, Pose_Ruto / _Run / _Caution, Lift_Put_Ruto, Lift_Throw_Ruto).
// - The carried Link's pose: Ruto's own carried pose (her clip Act_LiftRest_Wait). While lifted, the lifted game
//   sent kCarriedPose ("Eaten") as its Link's animation, so every copy of it played that command (on a young copy
//   built with --puppet-liftable, Ruto's clip retargeted on Link's skeleton: tools/puppet_pack/asb_carry.py).
//   design-carry-free-actions P2/P3: no more. Held in the hands our Link stays in the game's own Wait (HeldVerb) and
//   uses its items, sword and shield; its samples carry what it really plays, and every game knows it is carried by
//   the lift state (CoopPuppet::PlayerLifted). Older builds still send "Eaten" (ShownCommand shows it as the stand).
//   Solo play is untouched; CarriedPose logs what slot 0 shows (UNKNOWN 7).
// - The lifter's game sees the lift on the copy: the game raised it kRiseM over the place the director drew
//   it, within kReachM of our Link, kRiseFrames frames running, while our own Link's main animation slot plays a
//   lift (OurLinkLifts: a copy raised by anything else, a rising platform under a --puppet-body copy, a step, our
//   Link pushing under it, is not our lift; our Link's animation not read is no lift either). It sends LIFT_ASK and stops placing the copy
//   (the director leaves it to the game: CoopPuppet::SetGameHolds) while it waits for the answer.
// - The lifted player's game decides (Victim::Ask): no while its Link is in an event, a load or a menu, dead,
//   already lifted, lifting someone itself, or not near the lifter (the lifter's place not known, or in another
//   scene, is "not near": a stray ask never takes a player's input away).
// - Taken: the lifter's game sends the copy's place as the game has it, each frame (LIFT_PLACE held); when the
//   copy leaves our Link's hands (thrown or set down: it is kReleaseM further out or lower than it was carried)
//   the places go on as flying until the copy is at rest (kRestFrames still frames, or kFlightMaxUs), then one
//   landed place ends the lift. The lifted game puts its real Link on each place with the game's own
//   physics-aware setter and answers "input off" to its Link's own input check meanwhile; after the landed
//   place its Link is its own again (it falls and lands by its own character controller).
// - The lifted game ends a lift by itself (LIFT_ANSWER freed) when its Link goes into an event or dies, when
//   the places stop for kPlaceWaitUs (the lifter left or lost the copy). No time limit (row 419: never dropped for no reason).
// - Break free (owner 2026-11-27: "players should be able to break free from being grabbed"): the lifted player
//   struggles as when an enemy holds Link (a Like Like, a ReDead): every new press of a face button and every new
//   push of the stick in a direction while lifted fills a meter (Struggle), which drains kStruggleDrainPerS a
//   second; at kStruggleFull the lifted game frees itself (LIFT_ANSWER freed, as every other free), its Link falls
//   by its own character controller, and for kFreeGraceUs a new ask from anyone is refused (busy), so a freed
//   player is not caught again the next frame. The counts are ours (the game's own grab escape count is not
//   read): about 1.5 s of mashing, which a held stick or a held button never fills.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages/player.hpp"

namespace CoopLiftPlayer {

namespace proto = coop::protocol;
using Vec3 = std::array<float, 3>;

inline constexpr float kRiseM = 0.30f;     // (row 312 r4; now kMovedM, kept for the old probe's numbers)
// Row 312 round 5: the game MOVED the copy this far from where we drew it (any way: rc17o's standing press moved it
// 1.136 m, mostly across into the hands, the downed one raised it 0.32 m; between presses the copy is 0.000-0.032 m
// from our place, A's 'body:' lines) ...
inline constexpr float kMovedM = 0.25f;
inline constexpr float kReachM = 1.6f;     // ... within this of our Link ...
inline constexpr int kRiseFrames = 2;      // ... this many frames running, while our Link lifts (OurLift): our lift

// Row 312 round 5: our Link's own lift, as the game itself runs it: the Player's BSA action verbs (CoopBossNative
// addr::ActionVerbAt: five s32 at +0x54, slot 0 main, slot 1 sub). The values are the game's ActionVerb enum: its
// 282 names in order in main's rodata (None 0, Walk 1, ... from file offset 0x3eea560 of dump/main.plain), and they
// agree with every verb proven before (Walk 1, Wait 40, Land 32, Fall 33, Swim 84, Crawl 234: coop_dbno_body.h) and
// with the Player AI (Player_Base/_Child/_Adult.pack: Player.scheduler.prelift / throwobject / putobject set 42 / 46
// / 49, Player.sub.scheduler.liftdrop 26, putaway 56, debugmove 62; Player.sub.scheduler.module's SelectorPlayerSub
// SchedulerMain has the case 'Lift'). Child and adult run the same modules with the same values.
// The lift is the SUB slot's: Player.sub.scheduler.lift / sub.action.lift (ExecutePlayerLift). The main slot stays
// Wait / Walk while Link carries, which is why rc17n/rc17o's main animation read 'Wait' ("... animation 'Wait' is
// no lift") and the old animation-name gate never saw a lift.
namespace verb {
inline constexpr std::int32_t kLiftDrop = 26;  // sub: the carried thing dropped (a hit, a fall)
inline constexpr std::int32_t kPreLift = 42;   // main: the pick-up
inline constexpr std::int32_t kLift = 43;      // sub: carrying
inline constexpr std::int32_t kThrow = 46;     // main: the throw (ThrowObject)
inline constexpr std::int32_t kPut = 49;       // main: the set-down (PutObject)
inline constexpr std::int32_t kFall = 33;      // main: Fall (coop_dbno_body.h verb::kFall; lift-throw-0131-2)
// throw-fable-2 (owner 12-03: "when he's thrown he can do an attack and it'll do a jump slash"): main: JumpAttack, the
// game's own air attack (clips CutJumpSt / CutJumpEd / CutJumpLand). The Player's own Fall scheduler has it as a child
// (romfs Pack/Actor/Player_Base + Player_Child, AI/Player.scheduler.fall.module.ainb: ExecuteBSASetActionVerb children
// Land 32, Fall 33, Climb 70, Swim 84, JumpAttack 114, ClimbLadder 71, Ride 24, AnimalGlide 82, Clamber 68,
// CliffHold 25, Rolling 99; the Jump and BackFlip schedulers have it too), so a falling Link whose buttons reach it
// starts it by the game's own rule. Nothing of ours asks the verb.
inline constexpr std::int32_t kJumpAttack = 114;
// Row 461 (design-fix-460-461): main: PreAbyss (coop_dbno_body.h:199 verb::kPreAbyss), the game's void-out reaction
// (AI node ExecutePlayerReactionPreAbyss: it asks the DmF_SY_FallDown event within 180 timer units).
inline constexpr std::int32_t kPreAbyss = 156;
// design-carry-free-actions P1 (owner 12-07: "let them do free actions like shooting their slingshot or boomerang or any
// equipment while being carried, they just can't move"): the main-slot verbs a held Link's own AI may ask (romfs
// Player_Base AI/Player.scheduler.*; dump/main.plain ActionVerb enum at 0x3eea566, empty entries skipped).
inline constexpr std::int32_t kHookshotShoot = 5;
inline constexpr std::int32_t kCrouch = 12;     // the shield (R / ZR)
inline constexpr std::int32_t kLand = 32;
inline constexpr std::int32_t kWait = 40;
inline constexpr std::int32_t kLockOnWait = 65;
inline constexpr std::int32_t kLockOnMove = 66;
inline constexpr std::int32_t kBasicAttack = 112;
inline constexpr std::int32_t kChargeAttack = 119;
inline constexpr std::int32_t kRangedAttack = 121;  // slingshot, boomerang, nut, first-person aim
inline constexpr std::int32_t kPlayMusic = 235;
inline constexpr std::int32_t kUseItem = 238;
}  // namespace verb
inline constexpr std::size_t kMainSlot = 0;
inline constexpr std::size_t kSubSlot = 1;

// fix-carry-hookshot-pull (design-carry-free-actions N6, option b): the hook's state, read with the game's own query.
// The pull is inside HookshotShoot 5 (romfs Player_Base/Child AI/Player.action.hookshotshoot.module.ainb): node 19
// QueryEquipmentUserTryGetHookshotHookState gives State, and the S32 selector node 4 runs case 3 as ExecutePlayerClimb
// (ClimbType 3, MainActionStatus 148): Link is pulled to where the hook bit. Read from the game's code (build
// e0f3ccfaf50065ae; reports/main.flat, the same text words as dump/main.plain): the query's getName main+0x29f3250 sits
// in vtable main+0x4a81fa0 at the place QueryEquipmentUserIsEquipStateDrawnAny's has 0x29f20c0; slot 34 of that
// vtable (QueryEquipmentUserIsEquipStateDrawnAny's calc 0x29f1f90) is main+0x29f3180: EquipmentUser = main+0x7f7690
// ([[actor+0x270]+0x200]), then main+0x2e00b00(EquipmentUser, s32* state) answers bool (w0 bit 0) and writes the state
// (byte +0xde of the hook's record, found by the equipped hookshot's name).
namespace hook_state {
inline constexpr std::uint64_t kTryGet = 0x2e00b00;          // main+: bool (EquipmentUser*, s32* out)
inline constexpr std::uint64_t kActorComponents = 0x270;     // actor+: the component table (main+0x7f7690)
inline constexpr std::uint64_t kComponentEquipmentUser = 0x200;  // table+: EquipmentUser (main+0x7f7698)
inline constexpr std::int32_t kDone = 0;       // node 4 case 0: the shot is over (result success)
inline constexpr std::int32_t kFlying = 2;     // case 2: the hook out, the aim/shoot animations
inline constexpr std::int32_t kPull = 3;       // case 3: bit a target: ExecutePlayerClimb pulls Link to it
inline constexpr std::int32_t kHitThing = 4;   // case 4: hit a thing (QueryHookshotIsHitEntity: drawn to Link)
}  // namespace hook_state
// Read the hook state this frame: only while carried (in the hands, not thrown) and our Link's main verb is the shot.
inline constexpr bool HookStateWanted(bool carried, std::optional<std::int32_t> main_verb) {
    return carried && main_verb.has_value() && *main_verb == verb::kHookshotShoot;
}
// Our hookshot pulls our Link now: its own verb is the shot and the hook bit a target (state 3).
inline constexpr bool HookPulls(std::optional<std::int32_t> main_verb, std::optional<std::int32_t> state) {
    return main_verb.has_value() && *main_verb == verb::kHookshotShoot && state.has_value() &&
           *state == hook_state::kPull;
}
inline const char* HookStateText(std::int32_t state) {
    switch (state) {
    case hook_state::kDone: return "the shot is over";
    case hook_state::kFlying: return "the hook flies";
    case hook_state::kPull: return "the hook bit a target: the game pulls our Link to it (the carry is freed)";
    case hook_state::kHitThing: return "the hook hit a thing (drawn to our Link; the carry stays)";
    default: return "other (the game's failure branch)";
    }
}

// What our Link's own lift is doing, from its action verbs.
enum class OurLift : std::uint8_t {
    none,       // no lift
    picking,    // main PreLift: the game is taking something into the hands
    carrying,   // sub Lift: in the hands
    releasing,  // main Throw / Put, or sub LiftDrop: leaving the hands
};
inline OurLift LiftOfVerbs(std::int32_t main, std::int32_t sub) {
    if (main == verb::kThrow || main == verb::kPut || sub == verb::kLiftDrop) return OurLift::releasing;
    if (main == verb::kPreLift) return OurLift::picking;
    if (sub == verb::kLift) return OurLift::carrying;
    return OurLift::none;
}
// The game's lift is taking or holding something (an ask may start): picking or carrying.
inline bool Lifts(OurLift l) { return l == OurLift::picking || l == OurLift::carrying; }
inline const char* LiftText(OurLift l) {
    switch (l) {
    case OurLift::picking: return "picking up";
    case OurLift::carrying: return "carrying";
    case OurLift::releasing: return "letting go";
    case OurLift::none: break;
    }
    return "no lift";
}
// Whether a copy's actor can be lifted by the game at all: the pack gives Ruto's LiftableRef to every puppet copy,
// young and adult (CoopPuppet_Child*, CoopPuppet_Adult*; build-carry-any-age-0144), never to their no-lift twins
// (build.py nolift_name: "_NoLift") nor to a real Player stand-in. Only those are left to the game's lift
// (LiftYield); any other copy is placed as always.
inline bool LiftableCopy(std::string_view actor) {
    return (actor.starts_with("CoopPuppet_Child") || actor.starts_with("CoopPuppet_Adult")) &&
           actor.find("_NoLift") == std::string_view::npos;
}
// Row 312 round 8 (rc17q: standing lift overhead ~0.4 s then dropped, NO 'asking' line in any try): the place
// record the Lifter reads (CoopPuppet::GamePlaces, one per player) and the hold (SetGameHolds, by player) belong
// ONLY to the slot that draws that player's liftable copy. Every CoopPuppet::Director wrote them for every slot it
// drew, keyed by PlayerOf(number): the fairy's own Director (coop_fairy.cpp) draws P2's Navi as slot 2 and the
// main one draws P2's look donor as 0x42, so each frame the fairy's write (not left, nothing held, the fairy's
// place) replaced the donor's (left to the game, held by our Lifter): the Lifter never saw the lift, never asked,
// B kept sending its standing place and LiftYield's frame cap put the copy back. Same for a real Player
// (native) of that player. `slot_number` 0 is our own Link.
inline bool LiftKeyed(std::uint8_t slot_number, bool native, std::string_view actor) {
    return slot_number != 0 && !native && LiftableCopy(actor);
}
inline constexpr std::uint64_t kAnswerWaitUs = 1'500'000;  // no answer: let go
inline constexpr float kReleaseM = 0.6f;   // further out or lower than carried by this: thrown or set down
inline constexpr float kRestM = 0.02f;     // a flying copy moving less than this a frame ...
inline constexpr int kRestFrames = 8;      // ... this many frames running is at rest
inline constexpr std::uint64_t kFlightMaxUs = 2'000'000;   // a flight ends by this anyway
inline constexpr std::uint64_t kPlaceWaitUs = 1'000'000;   // lifted, no place this long: free
// Row 419 (owner rc10: "the player getting held just gets dropped for no reason"): no hold time limit (was kMaxHeldUs 15 s).
inline constexpr std::uint64_t kLongHoldUs = 60'000'000;   // tests only: a hold this long is still held
// Row 402: the carried copy (or our reading of it) missing this long running ends a carry; one missed frame does not.
inline constexpr std::uint64_t kLostUs = 500'000;
inline constexpr std::uint64_t kThrownNoFallUs = 700'000;  // carry-fable S2: thrown, off the seat, never in Fall
inline constexpr std::uint64_t kThrownMaxUs = 4'000'000;  // row 419: a guard only: a throw ends on the game's own landing (Victim)
// Row 460 (owner owner-0140b: "Throwing sometimes just sends straight up"; P2 log 11504-11547 / 13574-13615): in the first
// <= 6 frames of the game's own throw our Link's main verb blips Land 32 while it still RISES (+0.11 m a frame) and its
// Liftable is still in the game's thrown state 6. A landing (design-fix-460-461) is the verb off Fall AND the game's own
// thrown state over (ThrownState::over), or off Fall kLandHoldUs in a row (state never seen, or still 6 after a real
// landing: water, standing on something). kLandHoldUs = 3x the longest blip seen, < kThrownNoFallUs.
inline constexpr std::uint64_t kLandHoldUs = 300'000;
// Row 460: our thrown Link's Liftable state, as the director reads it each frame (CoopPuppet::OurLinkThrownState):
// unseen (not read yet this throw), on (6, thrown), over (6 seen, then another: the game's throw is over).
enum class ThrownState : std::uint8_t { unseen = 0, on = 1, over = 2 };
// Row 460 (review A1): the next ThrownState from one director read of the Liftable state. A failed read (read_ok false)
// changes nothing, so it never counts as 'over'; `thrown` is the game's thrown state value (thrown_fly::kStateThrown).
inline ThrownState NextThrownState(ThrownState now, bool read_ok, std::uint32_t state, std::uint32_t thrown) {
    if (!read_ok) return now;
    if (state == thrown) return ThrownState::on;
    return now == ThrownState::on ? ThrownState::over : now;
}
inline constexpr float kStruggleFull = 10.0f;              // break free: this many presses/pushes ...
inline constexpr float kStruggleDrainPerS = 2.0f;          // ... less this much a second of the hold
inline constexpr std::uint64_t kFreeGraceUs = 2'000'000;   // struggled free: no new lift this long

// The new presses in a pad read: bits of `now` that were not set in `before` (the caller gives only the
// struggle bits: face buttons and the stick's four directions).
inline int NewPresses(std::uint64_t before, std::uint64_t now) {
    std::uint64_t edges = now & ~before;
    int n = 0;
    for (; edges != 0; edges &= edges - 1) ++n;
    return n;
}
inline constexpr float kFarM = 3.0f;       // the lifter's Link must be this near ours
// The input-off answer holds only while the lift's frame keeps renewing it: a stamp older than this is "on"
// (the hook's frame stopped being called while lifted: our Link's input comes back by itself).
inline constexpr std::uint64_t kInputOffStaleUs = 500'000;

// Whether our Link's own main animation (AS slot 0, PlayerReading::animation) is a lift or a carry: the
// lifter's own state, so only our Link's own lift can start an ask. Unset (not read): no. The game's exact
// command names are UNKNOWN (docs/native-puppets.md, phase 3 probes): every name with "lift" or "carry" in it,
// any case; the glue logs the name it saw whenever a copy rose without it, so the proof run settles the list.
inline bool OurLinkLifts(const std::optional<std::string_view>& animation) {
    if (!animation) return false;
    auto has = [&](std::string_view word) {
        const std::string_view n = *animation;
        for (std::size_t i = 0; i + word.size() <= n.size(); ++i) {
            bool same = true;
            for (std::size_t k = 0; k < word.size() && same; ++k) {
                char c = n[i + k];
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                same = c == word[k];
            }
            if (same) return true;
        }
        return false;
    };
    return has("lift") || has("carry") || has("pose_ruto");  // Pose_Ruto: Link's own carry of Ruto
}

// The carried mark older builds send as a carried Link's animation (see the top). design-carry-free-actions P3: this
// build never sends it (the P2 rule SendsCarriedMark and CarriedAnimation are gone): held, thrown or landed, our
// Link's samples carry what it really plays, and every game knows a carried player by the lift state
// (CoopPuppet::PlayerLifted). Kept only so an older build's mark is shown as the game's stand (ShownCommand).
inline constexpr std::string_view kCarriedPose = "Eaten";

// The input-off answer at `now_us` for the stamp the lift's frame left (0: off).
inline bool InputOffFresh(std::uint64_t stamp_us, std::uint64_t now_us) {
    return stamp_us != 0 && (now_us < stamp_us || now_us - stamp_us <= kInputOffStaleUs);
}

inline float Distance(const Vec3& a, const Vec3& b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
inline float Flat(const Vec3& a, const Vec3& b) {
    return std::hypot(a[0] - b[0], a[2] - b[2]);
}

// Row 312 round 6: is it THIS copy the game lifts? The game's own record of what our Link holds (the Lifter's lifted
// actor, the copy's Liftable bind state) is not readable yet (no source for it in the dump: reports/lift-child-312-6),
// so three checks from the game's own rules stand in for it, each one a lift cannot fail:
// - A pick-up's START only: the game's Lifter holds one thing at a time (sub verb Lift 43 is one slot), so a copy
//   moved while our Link was ALREADY carrying (or letting go) on the frame before is not taken by this lift: our
//   Link carries something else (a pot, a Cucco). The pick-up runs main PreLift 42, then sub Lift 43; a copy the
//   game takes moves while our Link picks up or on the first carry frame, when the frame before was not a carry.
//   `before`: our Link's lift on the director frame before (nothing: not read, so no start).
inline bool PickUpStarts(std::optional<OurLift> before) {
    return before && *before != OurLift::carrying && *before != OurLift::releasing;
}
// - Toward our Link: the lift draws its thing into our Link's hands (rc17o: standing, 1.136 m across into the
//   hands; downed, 0.32 m straight up), never away from him. Across the ground, the copy did not move further from
//   our Link than kMovedM / 2 (the bound under which a copy counts as not moved, as a copy down again).
inline bool MovedTowardUs(const Vec3& game, const Vec3& drawn, const Vec3& our_link) {
    return Flat(game, our_link) <= Flat(drawn, our_link) + kMovedM / 2;
}
// Row 312 round 7 (lift-0130's finding 1, each site read again in our dump): the game's own record of what our
// Link holds, the ground truth the three checks above only start. Our Player's Lifter component is
// [[player+0x270]+0x2c8] (main+0x7fa908 and main+0x2e4c8ac read [[x+0x270]+0x2c8]+0x2b0); its state word +0x2b0 is 0
// when it holds nothing (its SetState main+0xff10f0: state 0 clears the link at +0x1b0 through main+0x20b6f0 and
// writes -1 to +0x1a8); the held actor's link starts at +0x1a8 with the actor's id (the game's link resolver
// main+0x5f0920, called on Lifter+0x1a8 by the throw code main+0x2e515c0, takes an actor only when its +0x458 equals
// that id; record +0x1b8, generation +0x1c0, -1 none).
namespace held {
inline constexpr std::uint64_t kComponentLifter = 0x2c8;  // [actor+0x270]+0x2c8: the Lifter (main+0x7fa908 reads it)
inline constexpr std::uint64_t kLifterState = 0x2b0;      // u32, 0: holds nothing (SetState main+0xff10f0)
inline constexpr std::uint64_t kLifterHeldId = 0x1a8;     // u32: the held actor's id, -1 none (main+0x5f0920)
inline constexpr std::uint64_t kActorId = 0x458;          // u32: an actor's id, as the link resolver compares it
inline constexpr std::uint32_t kNoId = 0xffffffffu;       // SetState's state 0 writes it
}  // namespace held
struct GameHeld {
    std::uint32_t state = 0;
    std::uint32_t id = held::kNoId;
};
enum class HeldBy : std::uint8_t {
    nothing,    // our Link's Lifter holds nothing (state 0 or no id)
    this_copy,  // it holds THIS copy (its id)
    other,      // it holds another thing (a pot, a Cucco, another copy)
};
inline HeldBy HeldOf(const GameHeld& g, std::uint32_t copy_id) {
    if (g.state == 0 || g.id == held::kNoId) return HeldBy::nothing;
    return g.id == copy_id && copy_id != held::kNoId ? HeldBy::this_copy : HeldBy::other;
}

// lift-model (a replica leaves a puppet's hands only by the game's own drop): the
// game lets go of a copy only by its own drop, never by our moving the copy out of its hands (rc17n-q: placed again,
// parked or deleted while our Link's Lifter still held it; the game's Lifter kept a link to a copy that was gone or
// elsewhere). main+0x2e50d00 (Lifter*, bool drop), dump/main.plain: in state 2 (the pick-up) with its held link alive
// it sets state 3 (the carry: SetState main+0xff10f0; the game's own callers main+0xd3b28, +0x268fed0, +0x26b529c,
// +0x2794df0 call it with 0 for that); else with drop 1 it calls the drop main+0x2e50db0 (Lifter, 1, 1.0f, 0.0f),
// the arguments every game caller of the drop gives (main+0x26b11d8, +0x2794d20, +0x28e872c, +0x2e0af54); no float
// of ours (the call cave passes s0 only). The drop runs only while the held actor's link resolves (main+0x37a9e0 on
// Lifter+0x1a8) and the state is 2 or 3: so it is called while the copy still lives, before the director places,
// parks or deletes a copy our Link's Lifter holds. The game's own GetLifter main+0x973230 reads
// [[actor+0x270]+0x2c8]: held::kComponentLifter.
namespace release {
inline constexpr std::uint64_t kLetGo = 0x2e50d00;      // (Lifter*, bool drop)
inline constexpr std::uint64_t kGetLifter = 0x973230;   // (actor) -> its Lifter (the path we read, for the record)
inline constexpr int kTries = 8;  // a pick-up takes two calls (carry, then drop); after these the copy is placed anyway
// Row 448 (owner-0140 crash 12-03, longshot.exe+0x10fe6fc0): the owner carried a player into the Market loading
// zone; its event hid the held copy and our kLetGo(lifter, 1) ran inside the scene exit. The next guest frame on
// BaseProcExecutor5 asked a new heap (main+0x9c00b0 via +0x9c0a80) that came back null and wrote null+0xa8. While
// our own event holds our Link (a loading zone, door, song warp, Farore's Wind, a void-out), the game's event
// owns what its Lifter carries: it carries it through or ends it itself. No let-go call, no park, no delete under
// it: the copy stays where the game has it until the event ends (or the scene goes and the Lifter is new).
inline constexpr bool WaitsForEvent(bool held, bool our_event) { return held && our_event; }
}  // namespace release
class LetGo {
public:
    enum class Do : std::uint8_t {
        nothing,  // not held, or kept by the lift: as before
        let_go,   // call release::kLetGo(lifter, 1); leave the copy where the game has it this frame
        gave_up,  // kTries calls and the game still holds it: placed, parked or deleted anyway (say it once)
    };
    // One director frame of one copy: `held`: our Link's Lifter holds THIS copy (HeldOf this_copy); `kept`: the lift
    // keeps it the game's this frame (the Lifter's hold, SetGameHolds, or LiftYield).
    Do Frame(bool held, bool kept) {
        if (!held || kept) {
            tries_ = 0;
            return Do::nothing;
        }
        if (tries_ < release::kTries) {
            ++tries_;
            return Do::let_go;
        }
        if (tries_ == release::kTries) {
            ++tries_;
            return Do::gave_up;
        }
        return Do::nothing;
    }
    int Tries() const { return tries_; }

private:
    int tries_ = 0;
};

// lift-model-b step 2 (third games): while another pair's carry is held, the carrier's real Player's own Lifter
// holds the carried player's liftable donor, as the game holds any carried thing (no place of ours). The game's own
// way into a carry (dump/main.plain, the caller main+0xdd920..0xdd99c): an actor link (0x18 bytes) made on its stack
// by main+0x8954a0: +0 vtable [GOT main+0x4c7db48]+0x10, +8 record 0, +0x10 u32 generation -1, +0x14 u8 1, +0x15 u8 0,
// +0x16 u16 0 (the one 64-bit store 0x1ffffffff at +0x10), bound to the actor by main+0xbc960 (link, actor, 0: it takes
// the actor's record [actor+0x1b0] and generation [actor+0x18]); then main+0x2e50e40 (Lifter, link*, const char**
// name, 1): its try step main+0x2e50570 takes the link, and on success SetState main+0xff10f0 puts the Lifter in state
// 3, the carry; the name is the empty string main+0x3cddd43 (the NUL ending the string before it). Then the link is
// put back to its base vtable [GOT main+0x4c7db50]+0x10 and main+0x20b6f0 lets it go (with +0x15 0 and +0x16 0 it
// only writes generation -1: a weak link, no count kept). The end is the game's own drop (release::kLetGo).
namespace third_hold {
inline constexpr std::uint64_t kLift = 0x2e50e40;          // (Lifter*, link*, const char** name, bool 1)
inline constexpr std::uint64_t kBind = 0xbc960;            // (link*, actor*, u16 0)
inline constexpr std::uint64_t kUnbind = 0x20b6f0;         // (link*)
inline constexpr std::uint64_t kLinkVtableGot = 0x4c7db48;  // GOT cell: the bound link's vtable - 0x10
inline constexpr std::uint64_t kLinkBaseVtableGot = 0x4c7db50;  // GOT cell: the base vtable - 0x10 (before unbind)
inline constexpr std::uint64_t kVtableOffset = 0x10;
inline constexpr std::uint64_t kEmptyName = 0x3cddd43;     // "" (rodata)
inline constexpr std::uint64_t kLinkBytes = 0x18;
inline constexpr std::uint64_t kLinkGeneration = 0xffffffffu | (std::uint64_t{1} << 32);  // +0x10 u32 -1, +0x14 u8 1
// The bind's own source of the actor (main+0xbc960 reads [actor+0x1b0] and [actor+0x18]); the try step's resolver
// main+0x379ca0 takes the link only when [record+0x48] == generation and [record+0x40] == actor. Not read for a
// donor in a dump: checked live before each try (Director::ThirdHoldCall), never assumed.
inline constexpr std::uint64_t kActorRecord = 0x1b0;
inline constexpr std::uint64_t kActorGeneration = 0x18;
inline constexpr std::uint64_t kRecordActor = 0x40;
inline constexpr std::uint64_t kRecordGeneration = 0x48;
inline constexpr int kLiftTries = 4;  // a try is three frames (bind, lift, unbind); after these: not held (said once)
// Row 419: the game's own throw of what a Lifter carries, as the Player's throw step calls it (main+0x2811360:
// x0 = GetLifter(Player) main+0x973230, x1 = main+0x3ee4f90 (adrp/add at main+0x2811358), bl main+0x2e51540; read in
// dump/main.plain, file offset = module offset + 0x100). It checks the Lifter carries (state 3) and the held Liftable,
// then 0x2e510a0(Lifter, 3, kind, x1, 0): the arc from the carrier's own facing and throw params. Returns true if thrown.
inline constexpr std::uint64_t kThrow = 0x2e51540;     // (Lifter*, const void* tag) -> bool
inline constexpr std::uint64_t kThrowTag = 0x3ee4f90;  // the Player's own x1 for it (rodata)
inline constexpr std::uint8_t kSelf = 0xff;            // ThirdHoldCall's `carried` for OUR real Link (row 419)
// carry-fable-5 (owner 7c3cbe93f: "throwing doesn't work 90 percent of the time"; B: every 'throws our Link' is followed
// by 'lets go' in the same frame = kThrow answered false and the Lifter still carried, so our drop ran: a 1 m toss).
// kThrow is: can-throw main+0x2e51490 (Lifter state 3, the held actor resolved, its Liftable's type and state 3), then
//   kind = *main+0x2e52700([Lifter+0x250])           the Lifter's own throw kind (its params)
//   main+0x2e510a0(Lifter, 3, kind, tag, 0; s0 1.0)  the release set-up: mode 3 (a throw), speeds from its params
//   main+0x2e515c0(Lifter)                           the throw's note to the held actor
//   main+0xff1660(Lifter)                            the Lifter's reset: the held thing is released as thrown
// (the game's drop main+0x2e50db0 is the same two calls with mode 4). When kThrow says no for our real Link, these
// same calls of the game are made one by one: its own throw without the can-throw answer.
inline constexpr std::uint64_t kLifterParams = 0x250;      // Lifter+: its params (0: none, no throw)
inline constexpr std::uint64_t kThrowKind = 0x2e52700;     // (params*) -> const u32* kind
inline constexpr std::uint64_t kThrowSet = 0x2e510a0;      // (Lifter*, mode, kind, tag, 0; s0)
inline constexpr std::uint64_t kThrowNote = 0x2e515c0;     // (Lifter*)
inline constexpr std::uint64_t kLifterReset = 0xff1660;    // (Lifter*)
inline constexpr std::uint32_t kThrowMode = 3;
// throw-fable (owner rc0130-cand 897ffd877: "sometimes it doesn't throw in the direction I'm facing, sometimes it just
// throws straight up"; A: 4 of 11 throws flew 5.6-7.2 m, 7 landed 0.05-0.47 m from the hands). The set-up kThrowSet
// writes the throw's velocity to Lifter+0x258 (3 x f32) from the Lifter OWNER's body (dump main+0x2e51278..0x2e5135c,
// kind 2: the z column +0x88/+0x98/+0xa8 of [[[owner+0x270]+0x50]+0x20]+0x190, times its forward speed, plus its up
// speed on y; no body: nothing written). On the held game the owner is the carrier's real Player: it stands where and
// as it was at the pick-up (no put of ours in a player carry), so that vector is not the way its player faces on its
// own game. The carrier's game threw its copy of us by its own throw from its own Link, and its measured velocity
// comes with the throw (LiftPlace.velocity): that vector replaces the set-up's (before the note and the reset), and
// our Link is given it once through its controller's own SetLinearVelocity the frame the Lifter let go (the same
// vector whether or not the release hands a Player its Lifter's velocity).
inline constexpr std::uint64_t kLifterThrowVelocity = 0x258;  // Lifter+: 3 x f32, written by kThrowSet
inline constexpr float kThrowMinSpeed = 0.5f;   // m/s: under it the carrier's measure is no throw (kept: the game's)
inline constexpr float kThrowMaxSpeed = 40.0f;  // m/s: over it the measure is a teleport of the copy, not a throw
inline bool ThrowVelocityUsable(const Vec3& v) {
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
    const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return speed >= kThrowMinSpeed && speed <= kThrowMaxSpeed;
}
// throw-dist-fable (owner rc0130-cand 3d547c248: "Throwing doesnt have any distance at all"; B: all 4 throws landed
// 0.2-0.5 m from the hands). The set-up's vector at Lifter+0x258 is in the GAME's throw units, straight from its throw
// params (dump main+0x2e512fc..0x2e5135c: the owner body's forward column x *main+0x2e52fd0(params), y +
// *main+0x2e53030(params)): B 16854 `(118.78, 170.00, -17.08)` = 120 forward, 170 up, every throw. The carrier game's
// measure is metres a second from two places of its copy 30 ms apart: `(3.37, 9.00, -0.48)` for the same throw, 35x
// less forward and 19x less up. ca4010868 wrote that measure over the set-up's vector, so the game's own release threw
// our Link at about 1/35 of its throw; and the one SetLinearVelocity after the release never flew a Player (given in
// all 4 throws, 0.3 m each). Since carry-fable c1cc27651 the Lifter's owner (the carrier's real Player here) is put
// on its player's place and facing every frame, so the set-up's vector already points the carrier's way (its heading
// and the measure's agree within 0.1 deg in all 4 throws). So: the game's vector is KEPT, its sizes never changed; only
// its heading is turned to the carrier game's measured one (the same on both screens when the carrier turns while it
// throws), and only when that measure is a throw with a clear flat part. Nothing else gives our Link a speed.
inline constexpr float kThrowHeadingMinSpeed = 1.5f;  // m/s flat: under it the measure names no heading (kept: the game's)
inline constexpr float kThrowVectorMinFlat = 1.0f;    // game units: under it the set-up wrote no forward part (kept)
// The vector the Lifter throws our Link with: `game` as the set-up wrote it, `measured` the carrier game's (m/s).
inline Vec3 ThrowVector(const Vec3& game, const Vec3& measured) {
    if (!std::isfinite(game[0]) || !std::isfinite(game[1]) || !std::isfinite(game[2])) return game;
    if (!ThrowVelocityUsable(measured)) return game;
    const float flat = std::sqrt(game[0] * game[0] + game[2] * game[2]);
    const float heading = std::sqrt(measured[0] * measured[0] + measured[2] * measured[2]);
    if (flat < kThrowVectorMinFlat || heading < kThrowHeadingMinSpeed) return game;
    return Vec3{measured[0] / heading * flat, game[1], measured[2] / heading * flat};
}
// interactions-smooth P5 (design 6, Phase 5): the throw's ORIGIN. The carrier's game throws its copy of us from ITS
// Link's hands at the let-go (the mark's place, LIFT_PLACE.position = the Lifter's release_). Our Link is thrown from
// OUR copy of the carrier's hands, and that copy is drawn D (CoopShowDelay::Us) behind the carrier's game while the
// mark comes L after the let-go: our Link starts where the carrier was D - L before its throw (LAN: ~95 ms; online
// ~90-200 ms). Walking (1.4-3 m/s) that is 0.1-0.3 m, running (~6 m/s) 0.5-1.2 m: both copies fly the same game
// throw, so ours lands that far from where the carrier's screen shows it (the 'thrown copy eased X m' of P1).
// The flight time is the game's (its up part is kept), so the flat distance flown is linear in the flat part:
// throw-fable's thrown children flew 5.6-7.2 m (mid 6.4 m) from the set-up's flat 120 units (throw-dist-fable, all
// 4 throws: flat 120.0, up 170.0). The gap is added to the flat part as gap / kThrowMetresPerFlatUnit: the same
// flight, its landing moved by the gap. Under kThrowOriginMinM: noise (nothing). Over kThrowOriginMaxM: no walk
// drift (a lag spike, a teleport): nothing, logged.
inline constexpr float kThrowMetresPerFlatUnit = 6.4f / 120.0f;  // metres flown per flat game unit (throw-fable)
inline constexpr float kThrowOriginMinM = 0.1f;
inline constexpr float kThrowOriginMaxM = 2.0f;
// The flat gap (y 0) from our Link's place at the throw to the carrier's hands at its let-go, when it is a walk drift.
inline std::optional<Vec3> ThrowOriginGap(const Vec3& from, const Vec3& ours) {
    const Vec3 gap{from[0] - ours[0], 0.0f, from[2] - ours[2]};
    if (!std::isfinite(gap[0]) || !std::isfinite(gap[2])) return std::nullopt;
    const float m = std::sqrt(gap[0] * gap[0] + gap[2] * gap[2]);
    if (m < kThrowOriginMinM || m > kThrowOriginMaxM) return std::nullopt;
    return gap;
}
// The throw vector (game units) whose landing is moved by the flat gap (metres); up kept. A vector with no flat part
// (kThrowVectorMinFlat: the set-up wrote no forward throw) or not finite: kept.
inline Vec3 ThrowVectorFrom(const Vec3& thrown, const Vec3& gap) {
    if (!std::isfinite(thrown[0]) || !std::isfinite(thrown[1]) || !std::isfinite(thrown[2])) return thrown;
    if (std::sqrt(thrown[0] * thrown[0] + thrown[2] * thrown[2]) < kThrowVectorMinFlat) return thrown;
    return Vec3{thrown[0] + gap[0] / kThrowMetresPerFlatUnit, thrown[1], thrown[2] + gap[2] / kThrowMetresPerFlatUnit};
}
// The angle (degrees, 0..180) between the flat parts of two vectors; 0 when either has none.
inline float FlatAngleDeg(const Vec3& a, const Vec3& b) {
    const float la = std::sqrt(a[0] * a[0] + a[2] * a[2]);
    const float lb = std::sqrt(b[0] * b[0] + b[2] * b[2]);
    if (!(la > 1e-4f) || !(lb > 1e-4f)) return 0.0f;
    const float c = std::clamp((a[0] * b[0] + a[2] * b[2]) / (la * lb), -1.0f, 1.0f);
    return std::acos(c) * 57.29578f;
}
// The steps of one throw of our real Link, one call each (ThirdHoldCall), while the Lifter still holds it.
class SelfThrow {
public:
    enum class Do : std::uint8_t { nothing, game_throw, kind, set, note, reset };
    // `held`: the Lifter holds our Link now (read fresh); `params`: its params pointer is set.
    Do Frame(bool held, bool params) {
        if (!held || step_ >= 5) return Do::nothing;
        if (step_ >= 1 && !params) {
            step_ = 5;  // no params: no kind to read; the caller's let-go drops it
            return Do::nothing;
        }
        ++step_;
        return static_cast<Do>(step_);
    }
    bool Started() const { return step_ != 0; }
    bool Refused() const { return step_ >= 2; }  // the game's own throw said no (a step after it was needed)
    void Reset() { step_ = 0; }

private:
    std::uint8_t step_ = 0;
};
// throw-up-fable-2 (owner rc0130-cand cd044db67: "throwing just sends straight up"). The game's throw of a Liftable is
// ONE rigid-body velocity (its thrown state, main+0x2f9a490 -> main+0x12dbe0: reports/throw-up-fable.md section 2). A
// Player keeps that speed only while its own action AI is in the air: on the ground its controller's wanted speed
// (0 with the sticks off) is put over the flat part. A held Link sits on the head of the carrier's real Player (A
// 11119: 4 cm flat, 1.14 m above it), and that body stayed there through the throw, so the released Link stood on it
// at once: B shows 'Land' before any 'Fall' at every release, and A 13020 names the landing 0.52 m ABOVE the hands
// with our Liftable still in its thrown state 6: the up part flew, the flat part was gone. So the frame the carrier's
// Lifter lets go of our thrown Link, that real Player is taken out from under it (the park every real Player has:
// above its place, its look donor stands in, whose body is never our carrier's floor: row 399) and kept there until
// the throw is over. `was`: kept clear last frame; `carrier_thrown`: it is our carrier and our carry is thrown;
// `released_now`: its Lifter let go of our Link in this throw, this frame.
inline bool ThrownClear(bool was, bool carrier_thrown, bool released_now) {
    return carrier_thrown && (was || released_now);
}
// The calls of one throw of our Link (the game's throw, kind, set-up, note, reset, then the setter of the park above):
// it starts only on a director frame with room for all of them, so the let-go and the park are never a frame apart.
inline constexpr int kThrowCalls = 6;
inline bool ThrowFits(int calls_made, int calls_a_frame) { return calls_made + kThrowCalls <= calls_a_frame; }
// The log-only trace of a throw (reports/throw-up-fable.md section 4): lines said after each release, one a frame.
inline constexpr std::uint32_t kThrowTraceFrames = 45;
// carry-hold-rc13 (row 430): frames a real Player is live on its place after an unpark before its Lifter is asked to
// lift (the unpark's put and its landing first: rc13 B 7210 -> 7214 'was Land', the game's drop at 7219).
inline constexpr std::uint32_t kCarrierReadyFrames = 12;
// carry-held-grav (Coordinator #233 (a)): lines said after each take of our Link (Director::ThirdHoldCall).
inline constexpr std::uint32_t kTakeLogFrames = 15;
// Whether a carrier's Lifter may be asked to lift: not a real Player (a puppet's own), or a real Player not parked and
// live on its place kCarrierReadyFrames since its unpark. Only the park/unpark blocks it, never what it plays (review
// carry-rca-rc13: the carry's own 'LiftReady' made the Player's settle true every frame, so no lift was ever called).
inline bool CarrierReady(bool native, bool parked, std::uint32_t live_frames) {
    return !native || (!parked && live_frames >= kCarrierReadyFrames);
}
// fix-carry-npc-horizontal-0144-3 (dauro: "the player is in the player's right hand and just floating there
// horizontally"): the game's Lifter pins the held body at Ruto's offset from the CARRIER's hand bone (Weapon_R),
// with that hand's orientation; overhead and upright only while the carrier's arms are in Pose_Ruto. A Character
// Select carrier's real Player (or a character puppet) takes no bones (Director::HolderTakesPose / PoseFrame: none
// of its player's poses come, design-fix-501 2.4, and its skeleton is the character's), so its arms come ONLY from
// the game's own AS: 'CommonUpper' with its player's carry variables (CarrierPoseCall). Those were asked only once
// the Lifter held (third_last_held), so the bind and lift ran on a carrier with its arms down: the body on the right
// hand, lying. Row 501 F1 (object_hold::ArmsReady) is now the player carry's too for such a carrier: ARMING (the
// carry variables written, 'CommonUpper' asked) before the bind, which waits (no try spent) until the arms show and
// the variables read back, or object_hold::kArmsFirstFrames passed. Every screen calls this one path: the held
// player's (our Link, kSelf) and a third game's (a donor). A Link carrier is unchanged (its player's poses come).
// fix-playable-npc-carry-0152: a character whose player's poses fit its body (CoopPose::Fits) takes them now and does
// not wait here either; this stays the way for one whose poses do not fit.
inline bool CarrierArmsFirst(bool character) { return character; }
// Whether this frame's bind waits for the arms: wanted, not held yet, the carrier ready (else 'busy' waits anyway),
// arms first for it, and not yet ready ('arms_ready': object_hold::ArmsReady's answer), and no link cell bound.
inline bool ArmsWait(bool want, bool held, bool busy, bool arms_first, bool arms_ready, bool bound) {
    return want && !held && !busy && arms_first && !arms_ready && !bound;
}
// warp-while-carried (lane 209, a boss intro): a real Player is parked 500 m above its place (Director::NewFrame) when
// its player is in a cutscene, we are in one (our warp, door, void-out), it is in a crawlspace, or for an action. What
// its Lifter holds follows its hand, so a park under a hold took our Link up with it (y 92 -> 587), then the let-go
// dropped it from there. So the let-go comes BEFORE the park. In our own event no let-go call may be made (row 448,
// release::WaitsForEvent): the real Player then stays on its place, hidden, until the event ends or the scene goes.
// `holds`: its Lifter held a player or a thing when last read, or a take is under way (its link cell is bound).
// `parked`: already up there (it took nothing: CarrierReady); the park goes on.
enum class ParkStep : std::uint8_t { park, let_go_first, stay };
inline ParkStep ParkOf(bool parked, bool holds, bool our_event) {
    if (parked || !holds) return ParkStep::park;
    return our_event ? ParkStep::stay : ParkStep::let_go_first;
}
// Whether the carrier's hold is still wanted, for its own part: not while its park waits for the let-go, and never held
// while parked (a take answered on the frame of the park).
inline bool HoldKept(ParkStep step, bool parked, bool held) {
    return step != ParkStep::let_go_first && !(parked && held);
}
}  // namespace third_hold

// throw-c (owner on rc0130-cand 988aa6111: "throw still does not work ... an invisible wall blocking the player from
// going forward"; offline/owner-rc0130-988a-snap-0324 hookshot_log-B, 4 throws: the game's throw velocity is on the
// thrown Link's rigid body, v17c (5.90 8.95 -2.26), the up part flies its whole arc, the flat part halves every frame
// from f2 and its controller's wanted speed reads 0.00 on every frame).
// Why: a Player is not a free rigid body. Its character controller steers the body's FLAT speed to its mover's wanted
// direction x speed ([cct+0x28]+0x1c0 / +0x1d8) every step; the up part is not the mover's. Every Player action
// writes that mover through ONE function, main+0x9352f0(work, &dir f32x3, s0 = speed per frame: stored x 60, capped
// at main+0x3e41004 = 0.926), 86 direct callers plus main+0x9339f0 (169) and main+0x9351f0 (126) which end in it.
// Fall (verb 33) writes it every frame at main+0x27da9b0: the controller's own forward direction and a speed that is 0
// for a Link that did not run into the fall. So the game's thrown state (Liftable state 6, main+0x2f9a490) sets a
// rigid-body speed once and Fall's mover eats its flat part: a pot or a Cucco has no such mover and flies.
// How the game itself throws a Player (Like Like, Morpha, Bongo Bongo: ExecutePlayerReleaseRestraint, the node at
// main+0x28015f0): main+0x973520 reads the throw's velocity, then main+0x9339f0(work, its flat length) gives it to
// the SAME mover (main+0x9352f0) on every frame of the node. That is the launch this does, through the same function:
// every director frame of the game's own thrown state, our Link's mover is given the flat part of the game's own
// throw velocity (Liftable+0x17c, m/s: its heading is the carrier's, its length the Lifter's throw), and the wrap of
// main+0x9352f0 the downed crawl already uses (Hookshot patch 0056, HOS_COOP_WRAP_STEER_MOVE) skips the game's own
// writes for our Link's work meanwhile, so Fall cannot zero it in any frame order. The thrown state over (the game's
// own landing): one stop through the mover and it is the game's again. Nothing of ours writes a place or a body.
namespace thrown_fly {
inline constexpr std::uint64_t kMoverSet = 0x9352f0;      // main+ (work, &dir, s0 speed per frame)
inline constexpr std::uint64_t kWork = 0x358;             // component table -> the Player's work (main+0x944e50)
inline constexpr std::uint64_t kLiftable = 0x2c0;         // component table -> its Liftable (main+0x2e5142c)
inline constexpr std::uint64_t kLiftableState = 0x2c;     // u32; 6 = thrown (main+0x5ef97c)
inline constexpr std::uint32_t kStateThrown = 6;
inline constexpr std::uint64_t kThrownVelocity = 0x17c;   // f32x3 m/s, what the thrown state gives the body
inline constexpr float kFramesPerS = 60.0f;               // the mover's own x 60 (main+0x935428)
inline constexpr float kMaxPerFrame = 0.9258333f;         // main+0x3e41004 (the mover's own cap)
inline constexpr float kMinFlatMps = 0.25f;               // under this the throw has no flat part to keep (a drop)
// Frames a throw waits for the game's thrown state and its velocity before it is left to the game (said once).
inline constexpr std::uint32_t kWaitFrames = 20;

struct Move {
    std::array<float, 3> dir{};  // on the ground, length 1
    float speed = 0;             // per frame (the mover's own unit)
};
// The mover's move for the game's throw velocity (m/s), or nothing (no flat part, not a number). Pure.
inline std::optional<Move> MoveFor(const std::array<float, 3>& v) {
    const float flat = std::sqrt(v[0] * v[0] + v[2] * v[2]);
    if (!std::isfinite(flat) || !std::isfinite(v[1]) || flat < kMinFlatMps) return std::nullopt;
    Move m;
    m.dir = {v[0] / flat, 0.0f, v[2] / flat};
    m.speed = std::min(flat / kFramesPerS, kMaxPerFrame);
    return m;
}

enum class Phase : std::uint8_t { idle, waiting, flying, done };
enum class Do : std::uint8_t { nothing, fly, stop, gave_up };
// One director frame. `throw_on`: our Link is thrown by this carrier and the throw is not over (ThrownClear);
// `thrown_state`: our Link's Liftable is in the game's thrown state; `has_move`: a move is known (MoveFor, kept for
// the throw once taken). fly: give the mover this frame; stop: one stop (speed 0), the mover is the game's again.
inline Do Step(Phase& phase, std::uint32_t& waited, bool throw_on, bool thrown_state, bool has_move) {
    if (!throw_on) {
        const bool was = phase == Phase::flying;
        phase = Phase::idle;
        waited = 0;
        return was ? Do::stop : Do::nothing;
    }
    if (phase == Phase::idle) {
        phase = Phase::waiting;
        waited = 0;
    }
    if (phase == Phase::waiting) {
        if (thrown_state && has_move) {
            phase = Phase::flying;
            return Do::fly;
        }
        if (++waited >= kWaitFrames) {
            phase = Phase::done;
            return Do::gave_up;
        }
        return Do::nothing;
    }
    if (phase == Phase::flying) {
        if (thrown_state) return Do::fly;
        phase = Phase::done;  // (the game's own landing ended its thrown state)
        return Do::stop;
    }
    return Do::nothing;
}

// The wrap's answer (HOS_COOP_WRAP_STEER_MOVE, a game thread, main+0x9352f0 runs for every mover), lock-free: skip
// the game's own mover write `work`, `dir` (its x0, x1) because it is our flying Link's and not our own call. A flight
// not renewed within kFreshUs is not ours any more (a load, a pause), so nothing is skipped for a reused work.
class Mover {
public:
    static constexpr std::uint64_t kFreshUs = 100'000;
    void Renew(std::uint64_t work, std::uint64_t dir, std::uint64_t now_us) noexcept {
        dir_.store(dir, std::memory_order_release);
        at_us_.store(now_us == 0 ? 1 : now_us, std::memory_order_release);
        work_.store(work, std::memory_order_release);
    }
    void Clear() noexcept { work_.store(0, std::memory_order_release); }
    std::uint64_t Work() const noexcept { return work_.load(std::memory_order_acquire); }
    bool Skip(std::uint64_t work, std::uint64_t dir, std::uint64_t now_us) const noexcept {
        const std::uint64_t ours = work_.load(std::memory_order_acquire);
        if (ours == 0 || work != ours || dir == dir_.load(std::memory_order_acquire)) return false;
        const std::uint64_t at = at_us_.load(std::memory_order_acquire);
        return now_us >= at && now_us - at <= kFreshUs;
    }

private:
    std::atomic<std::uint64_t> work_{0};
    std::atomic<std::uint64_t> dir_{0};
    std::atomic<std::uint64_t> at_us_{0};
};
inline Mover& TheMover() {
    static Mover mover;
    return mover;
}
}  // namespace thrown_fly
// carry-fable-5 (LiftGateStep, coop_objects.cpp): whether our Link's Liftable is offered for a pick-up (halfword
// +0x276 bit 2). `carry_on`: our co-op carry is on (asked yes, or thrown); `lifter_holds`: the carrier's Lifter holds
// our Link now. Open only until the take: a Lifter in its carry resets when the held Liftable is still offered
// (main+0x2e51cf0, after 5 frames), which dropped every player carry of rc0130 0931c9bff 8 frames after its take.
inline bool LiftGateOpen(bool carry_on, bool lifter_holds) {
    return carry_on && !lifter_holds;
}
// review-c123-35: whether a carrier's Lifter holds player p's donor, from the carrier slot's own evidence, never from a
// mark the director must refresh (a slot may get no call for several frames under the call budget): the carrier slot
// is a live real Player, it carries p, its Lifter held p's donor when last read, and its let-go calls did not run out.
// Every end of the carrier (its slot deleted or no longer real, gave up, the carry over and let go) makes it false.
inline bool CarrierHolds(bool live_real_player, std::uint8_t carries, std::uint8_t p, bool last_read_held, bool gave_up) {
    return live_real_player && p != 0 && carries == p && last_read_held && !gave_up;
}
inline bool LinkGateOk(std::uint64_t actor, std::uint64_t record_actor, std::uint32_t record_generation,
                       std::uint32_t actor_generation) {
    return actor != 0 && record_actor == actor && record_generation == actor_generation &&
           actor_generation != 0xffffffffu;
}
// What the link gate read of one actor, and why it fails when it does (fix-carry-gate-line-0145: the line said only
// "the link gate failed", also for a vtable not read). `vtables`: both link vtables came from the GOT; `read`: the
// actor's record and both generations were read.
struct LinkGate {
    bool vtables = false;
    bool read = false;
    std::uint64_t actor = 0, record_actor = 0;
    std::uint32_t record_generation = 0, actor_generation = 0;

    bool Ok() const {
        return vtables && read && LinkGateOk(actor, record_actor, record_generation, actor_generation);
    }
    // "" when it passes. Always with the word 'failed': a lasting one is a problem line of the report.
    std::string Why() const {
        if (Ok()) return {};
        const std::string failed = "the link gate failed: ";
        if (!vtables) return failed + "the link vtables not read";
        if (actor == 0) return failed + "no actor";
        if (!read) return failed + "its record not read";
        if (record_actor != actor) {
            char at[24];
            std::snprintf(at, sizeof(at), "%#llx", static_cast<unsigned long long>(record_actor));
            return failed + "its record names " + (record_actor == 0 ? "no actor" : std::string("another actor ") + at);
        }
        if (actor_generation == 0xffffffffu) return failed + "the actor has no generation (gone)";
        return failed + "its record has generation " + std::to_string(record_generation) + ", the actor " +
               std::to_string(actor_generation);
    }
};
// When a hold or ride that cannot be made is said (fix-carry-gate-line-0145). It was said on its first bad frame, so one
// frame of a donor just made or replaced said a fallback that was over the next frame; and a player carry's 'said' mark
// was cleared by the same frame's end (nothing bound), so a lasting one was said every frame. Now: once a carry (`key`:
// who or what is carried, 0 none), when it has failed for `lasts` director frames in a row; once more when it can be
// made after that. `waiting`: neither (the donor is going, the old one is let go first): the count starts again.
enum class HoldState : std::uint8_t { waiting, ok, failing };
inline constexpr int kFallbackFrames = 60;     // about 1 s
inline constexpr int kOurFallbackFrames = 30;  // our own Link: said before the Victim frees it (kNoHoldUs), at 30 fps too
class FallbackWatch {
public:
    enum class Say : std::uint8_t { nothing, failed, recovered };
    // `frame`: the director's frame number (asked several times in one frame, it counts once).
    Say Frame(std::uint64_t frame, std::uint64_t key, HoldState state, int lasts = kFallbackFrames) {
        if (key != key_) {
            *this = FallbackWatch{};
            key_ = key;
        }
        if (key == 0) return Say::nothing;
        if (state != HoldState::failing) {
            if (!said_) frames_ = 0;
            if (state == HoldState::waiting || !said_ || recovered_) return Say::nothing;
            recovered_ = true;
            return Say::recovered;
        }
        if (recovered_ || (frames_ > 0 && frame == last_)) return Say::nothing;
        last_ = frame;
        if (frames_ < std::numeric_limits<int>::max()) ++frames_;  // (a failure kept for a whole session: no overflow)
        if (said_ || frames_ < lasts) return Say::nothing;
        said_ = true;
        return Say::failed;
    }
    int Frames() const { return frames_; }  // failing frames in a row (kept once said: the recovered line's number)

private:
    std::uint64_t key_ = 0, last_ = 0;
    int frames_ = 0;
    bool said_ = false, recovered_ = false;
};
// A player carry's frame (Director::ThirdHoldCall): a donor going (to be deleted or parked, let go first on purpose) is
// no failure, nor is the old one let go before a new one is taken (`same` false).
inline HoldState ThirdHoldState(bool same, bool going, bool lifter_read, bool gate) {
    if (!same || going) return HoldState::waiting;
    return lifter_read && gate ? HoldState::ok : HoldState::failing;
}
class ThirdHold {
public:
    enum class Do : std::uint8_t {
        nothing,
        bind,          // write the link cell, call third_hold::kBind(cell, donor, 0)
        lift,          // call third_hold::kLift(lifter, cell, &name, 1)
        unbind,        // base vtable, call third_hold::kUnbind(cell) (always the frame after a lift, or a bind unused)
        let_go,        // call release::kLetGo(lifter, 1): the carry is over and the Lifter still holds the donor
        lift_gave_up,  // kLiftTries lifts and it is still not held: no more tries this carry (say it once)
        gave_up,       // release::kTries let-go calls and it still holds it: left to the game (say it once)
    };
    // One director frame of the carrier's real Player. `want`: the carry is held now, both copies live and the link
    // gate passed; `held`: its Lifter holds THIS donor (HeldOf this_copy); `other`: it holds something else.
    // carry-hold-rc13 (row 430): `busy`: not held, and a lift now cannot take (the carrier still parked or settling
    // from its unpark, or its Lifter's state not 0: the game's try step main+0x2e50570 returns at once unless
    // Lifter+0x2b0 == 0): wait, no try is spent (rc13 B 7217-7223: 4 tries burnt in 8 frames right after the game's
    // drop, then nothing for the rest of the carry).
    Do Frame(bool want, bool held, bool other, bool busy = false) {
        if (cell_ == Cell::used || (cell_ == Cell::bound && (!want || held || other || busy))) {
            cell_ = Cell::empty;
            return Do::unbind;  // as the game's caller: the link let go right after its call (or a bind unused)
        }
        if (want) {
            let_go_tries_ = 0;
            if (held) {
                lift_tries_ = 0;
                return Do::nothing;
            }
            if (other || busy || lift_tries_ > third_hold::kLiftTries) return Do::nothing;
            if (lift_tries_ == third_hold::kLiftTries) {
                ++lift_tries_;
                return Do::lift_gave_up;
            }
            if (cell_ == Cell::empty) {
                cell_ = Cell::bound;
                return Do::bind;
            }
            ++lift_tries_;
            cell_ = Cell::used;
            return Do::lift;
        }
        lift_tries_ = 0;
        if (!held) {
            let_go_tries_ = 0;
            return Do::nothing;
        }
        if (let_go_tries_ < release::kTries) {
            ++let_go_tries_;
            return Do::let_go;
        }
        if (let_go_tries_ == release::kTries) {
            ++let_go_tries_;
            return Do::gave_up;
        }
        return Do::nothing;
    }
    bool Bound() const { return cell_ != Cell::empty; }  // the link cell is bound: unbind owed
    bool GaveUp() const { return let_go_tries_ > release::kTries; }  // the let-go calls ran out: no longer ours
    int LetGoTries() const { return let_go_tries_; }

private:
    enum class Cell : std::uint8_t { empty, bound, used };
    Cell cell_ = Cell::empty;
    int lift_tries_ = 0;
    int let_go_tries_ = 0;
};

// review-c123-35 nit (B #210): a slot's third-carry state (a carrier's ThirdHold, the player it carries, its gate line
// said, its Lifter's last read; a donor's going flag) belongs to the slot's LIVE actor. A slot that is not live, by
// any end (gone, freed and its address reused as our Link, deleted, re-made), keeps none, so its next carry starts
// clean: one place, Director::Frame's slot loop, for every slot not live (never per caller). The link cell is ours
// (the slot block) and the unbind only writes generation -1 (a weak link, no count kept), so a bound cell forgotten
// owes the game nothing; the next bind writes it whole.
inline void ForgetThirdCarry(ThirdHold& hold, std::uint8_t& carried, FallbackWatch& gate_watch, bool& last_held,
                             bool& going) {
    hold = ThirdHold{};
    carried = 0;
    gate_watch = FallbackWatch{};
    last_held = false;
    going = false;
}

// Row 414 (owner rc9: "Cucco still falls through player on the other players screens"; "Something is inherently wrong
// with showing other players holding things"; reports/remote-hold-414.md). On the game of a player who does NOT hold
// it, a held thing (a cucco or Ruto copy, a pot or rock another game carries) was held by nothing: the game ran it as a
// free actor (its own AI, e.g. the cucco's airborne 'Flap', gravity, physics) and we teleported it to the holder's
// sampled place each frame; the same frame's AI + physics step moved it again before the draw, so it sank through the
// holder and snapped back (rc9 B 19678: copy 0x104fabd490 'Lifted' while its own AI was 'Flap'; row 385's speed clear
// ran, 19532). The one hold that was right is the third game's player carry (ThirdHold): the holder's real Player's
// own Lifter holds the thing. object_hold makes every held thing so: the holder's real Player's Lifter holds our
// copy of what its player holds (the same bind/lift/unbind/let-go steps, ThirdHold), and no place of ours is
// written to it while it does (Skip).
namespace object_hold {
inline constexpr std::size_t kPlayers = 32;
// The holder's sample shows the carry itself, not its throw: a throw lets go at once (the game's own drop) and the
// owner's flight samples move the copy from there.
inline bool HoldCommand(std::string_view command) {
    return command.size() > 4 && command.substr(0, 4) == "Lift" && command.find("Throw") == std::string_view::npos;
}
// One director frame of player p's real Player: hold `candidate` (our actor p holds on its own screen, from the pose
// paths: 0 none) while p's sample is in the carry, its Lifter is not busy with a player carry (`third_busy`:
// ThirdHoldCall owns the Lifter and the link cell then) and the actor's link gate passed.
// Owner rc0130 583195d6f (22:14 UTC 2026-12-02, reports/carry-rca-owner-rc0130.md: "cucco sinks but not as much.
// carry animation stops immediately"): the sample is Lift* only for the pick-up (LiftUp / LiftPut); while a Cucco is
// carried its player's slot-0 command is an ordinary stand or move (main verb 1, sub Lift 43). Keyed on the Lift*
// command, OUR let-go dropped it 1-2 frames after every take (A 11789 -> 11797), and the copy went back to the
// teleports with its own AI and gravity between them. `candidate` already is the hold itself (the owner's pose
// stream names what its player holds, 0 once it is put down): held for as long as it is set, whatever the command;
// only a throw lets go at once (the game's own drop; the owner's flight samples move the copy from there).
inline bool Wanted(std::uint64_t candidate, std::string_view command, bool third_busy, bool gate) {
    return candidate != 0 && command.find("Throw") == std::string_view::npos && !third_busy && gate;
}
// The pose paths: a copy some holder's Lifter holds (as last read) is the game's: no teleport, no speed write.
inline bool Skip(std::uint64_t actor, const std::array<std::uint64_t, kPlayers>& natively_held) {
    if (actor == 0) return false;
    for (const std::uint64_t a : natively_held) {
        if (a == actor) return true;
    }
    return false;
}
// Bombs (coop_spawn, row 414 step 2): another player's held bomb is held by that player's real Player's Lifter too,
// only when the actor in the hands is liftable. The pack's held stand-in (CoopShot_Bomb: the bomb's model and
// animations only, no physics, life or liftable; tools/puppet_pack/build.py) is not, so while that player's real
// Player can hold (ObjectHoldReady) the copy in the hands is the game's own Item_Bomb; else the stand-in, placed as
// before (a game's own bomb teleported each frame with no hold would fall between two places).
inline constexpr bool kHeldBombStandInLiftable = false;
inline bool HeldBombIsGameBomb(bool held, bool holder_ready) {
    return held && holder_ready && !kHeldBombStandInLiftable;
}
// A held bomb copy is its holder's candidate (SetBombHolders) while it is live and the game's own bomb.
inline bool BombCandidate(bool held, bool live, bool stand_in) { return held && live && !stand_in; }
// A copy a Lifter holds is not deleted under it: the holder's Lifter lets go first (the game's own drop, asked the
// next director frame once it is no longer the candidate); at most kLetGoWaitMs, then deleted anyway.
inline constexpr std::uint64_t kLetGoWaitMs = 200;
inline bool DeleteWaits(bool natively_held, std::uint64_t waited_ms) { return natively_held && waited_ms < kLetGoWaitMs; }

// Row 501 (owner 12-04: "when I held a bomb it would appear in my right hand instead of in both hands";
// reports/design-fix-501.md). The game pins a held thing to the hand bone the frame its Lifter takes it, while the
// arms come later, from 'CommonUpper' once the carry variables read back as the carry: every frame in between (and
// every frame the game put its own LiftableType 8 back) the thing sat on one hand with the arm down.
// F1, arms first: a wanted, not yet held candidate is ARMING: the carry variables are written and 'CommonUpper' asked
// (CarrierPoseCall) before the Lifter's bind/lift steps, which wait (ThirdHold busy: no try spent) until the walk
// layer shows and every carry variable reads back as its player's, or kArmsFirstFrames passed (then it lifts anyway,
// said once a carry). Until the lift the copy follows its owner's places on today's pre-take path (coop_spawn: the
// followed place + setter of a copy no Lifter holds; review-0140-o R2). Not for a player carry (ThirdHoldCall).
inline constexpr int kArmsFirstFrames = 20;
inline bool ArmsReady(bool shows, bool vars_kept, int frames_arming) {
    return (shows && vars_kept) || frames_arming >= kArmsFirstFrames;
}
// F3b, one hold per carry: a holder's candidate stays the bomb copy it has while that copy is still a live held bomb
// of the holder this frame (`current_still_held`); a second held bomb of the same holder does not replace it (owner
// 0140b G2 97657-97881: two held at once, the last slot won each frame, 4 takes and drops in 3.8 s). `offered`: this
// frame's first held bomb of the holder (0 none).
inline std::uint64_t KeepCandidate(std::uint64_t current, bool current_still_held, std::uint64_t offered) {
    return current != 0 && current_still_held ? current : offered;
}
// F3a: a holder with a held bomb copy in its hands (`in_hands`: the game's bomb or its stand-in, with bomb_holders'
// gates: review-0140-o R3) is their real Player for the whole hold, also standing still, when its donor takes no
// bones: a Character Select character, or a player whose poses do not come. A Link player whose poses come keeps its
// donor (Way A: its bones show the hold); so does a character whose poses fit (CoopPose::Fits: `character` false).
inline bool BombHolderReal(bool in_hands, bool character, bool poses_come) {
    return in_hands && (character || !poses_come);
}
// F3a (design-fix-501 F3 a2): the stand-in or game-bomb choice is made at create (HeldBombIsGameBomb) and was never
// made again when the holder turned ready, so a bomb pulled standing still kept the stand-in (no Lifter can hold it)
// for the whole hold. A held copy live as the stand-in whose holder is ready now (and that is not being removed,
// exploding or taken) is made again once as the game's Item_Bomb. Never back the other way.
inline bool RemakeAsGameBomb(bool held, bool stand_in_live, bool holder_ready, bool removed_or_taking) {
    return held && stand_in_live && holder_ready && !removed_or_taking;
}
}  // namespace object_hold

// - The nearest one: the game takes the liftable thing nearest to our Link, so of our liftable copies only the one
//   we drew nearest to him can be it; another copy moved beside it at the same time is not this lift. `others`: the
//   other liftable copies' drawn places. A tie counts as nearest.
inline bool NearestCopy(const Vec3& drawn, const std::vector<Vec3>& others, const Vec3& our_link) {
    const float mine = Distance(drawn, our_link);
    for (const auto& o : others) {
        if (Distance(o, our_link) < mine) return false;
    }
    return true;
}

// lift-model (each claim on a carried thing is numbered): a message names the same lift as ours, or one
// of them is not numbered (0: a game before the number; it matches any, as before).
inline bool SameLift(std::uint16_t message, std::uint16_t ours) { return message == 0 || ours == 0 || message == ours; }

// One copy of another player's Link as the director left it this frame: where it drew the copy last, and
// where the game had it when the director came back (before its write), if read.
// lift-throw-0131 / row 419 (owner: "The player should literally be lifted and thrown"): the carrier's game sends
// no speed, arc or place for a throw. Its ONE flying place (the hands) only tells the thrown player's game that it was
// a throw (not a set-down): there the carrier's real Player copy throws our real Link by the game's own throw, and
// our Link flies by its own Fall (gravity, walls, ceilings, floor, water) until it lands (Victim).
// Only a THROW is a throw: main verb 46 seen at any frame of this lift from the hold on, up to the landed place, with no
// Put 49, sub LiftDrop 26, pick or carry seen after it (row 507 B, design-fix-507 3B: the latch threw_; last verb wins).
// A set-down (Put 49) and a drop by a hit (sub LiftDrop 26) stay the game's own place, as before.
// interactions-smooth P1: the throw mark goes on the FIRST frame the latch threw_ is set with the let-go known (the
// let-go frame or later), its velocity our Link's flat facing x kMarkSpeed (the thrown game's ThrowVector takes only its
// heading; the game's own throw sizes stay), sent on kMarkRepeat frames (the same lift) so one lost packet loses no throw.
inline constexpr float kMarkSpeed = 2.0f;  // m/s: over kThrowHeadingMinSpeed, inside ThrowVelocityUsable
inline constexpr int kMarkRepeat = 4;
// Our facing not read on the mark frame only: the old carry-fable S3 measure (the copy's move over at least this long
// after the let-go, two 60 fps frames) names the heading for that throw.
inline constexpr std::uint64_t kThrowMeasureUs = 30'000;
// carry-smooth-0121 (a), the director's ReleaseLeft only (Director: our Link's main verb said Throw on the copy's let-go
// frame or this soon before it). The Lifter's throw no longer has a time window (row 507 B: the latch threw_).
inline constexpr std::uint64_t kThrowLeftUs = 300'000;

// Our Link's facing, flat (x, z) and of length 1, from its rotation (x, y, z, w): a Link faces its rotation's column 2
// (coop_local_view.h: actor +0x328 "it faces column 2"). Nothing when it faces straight up or down or is not finite.
inline std::optional<Vec3> FlatFacing(const std::array<float, 4>& q) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float fx = 2.0f * (x * z + w * y);
    const float fz = 1.0f - 2.0f * (x * x + y * y);
    const float len = std::hypot(fx, fz);
    if (!std::isfinite(len) || len < 1e-3f) return std::nullopt;
    return Vec3{fx / len, 0.0f, fz / len};
}

// lift-view-0131: an actor's flat facing from its rotation rows (actor +0x328, 3x3 row-major as the Mover writes it:
// coop_objects_sync.cpp MatOf), column 2 like FlatFacing. Nothing: facing straight up or down, or not finite.
inline std::optional<Vec3> FlatFacingOfRows(const std::array<float, 9>& m) {
    const float len = std::hypot(m[2], m[8]);
    if (!std::isfinite(len) || len < 1e-3f) return std::nullopt;
    return Vec3{m[2] / len, 0.0f, m[8] / len};
}


inline Vec3 RightOf(const Vec3& facing) {
    return Vec3{facing[2], 0.0f, -facing[0]};
}
// The copy's place and facing on the lifter's game in the lifter's frame. Nothing: the lifter's facing not read.
// The copy's facing not read: it faces as the lifter (forward).
inline std::optional<proto::LiftHold> HoldOf(const Vec3& copy_at, const std::optional<Vec3>& copy_facing,
                                             const Vec3& lifter_at, const std::optional<Vec3>& lifter_facing) {
    if (!lifter_facing) return std::nullopt;
    const Vec3& f = *lifter_facing;
    const Vec3 r = RightOf(f);
    const Vec3 d{copy_at[0] - lifter_at[0], copy_at[1] - lifter_at[1], copy_at[2] - lifter_at[2]};
    proto::LiftHold h;
    h.offset = Vec3{d[0] * r[0] + d[2] * r[2], d[1], d[0] * f[0] + d[2] * f[2]};
    if (copy_facing) {
        const Vec3& c = *copy_facing;
        const float x = c[0] * r[0] + c[2] * r[2];
        const float z = c[0] * f[0] + c[2] * f[2];
        const float len = std::hypot(x, z);
        if (std::isfinite(len) && len >= 1e-3f) h.facing = Vec3{x / len, 0.0f, z / len};
    }
    for (const float v : h.offset) {
        if (!std::isfinite(v)) return std::nullopt;
    }
    return h;
}

struct CopyView {
    std::uint8_t number = 0;
    Vec3 drawn{};
    std::optional<Vec3> game{};
    bool aged = false;  // its player's presence says child or adult now; not known: no (never asked then)
    // Row 312 round 6: the director left it to the game on its last frame (LiftYield or the Lifter's hold). Only
    // such a copy is asked for: LiftYield's checks (PickUpStarts, MovedTowardUs, NearestCopy) run on the director's
    // own frame, the same frame as the copy's place and our Link's verbs; the glue runs on another thread.
    bool left = false;
    // Row 312 round 7: whether our Link's Lifter holds THIS copy (HeldOf), as the director read it; nothing: not read.
    std::optional<bool> held;
};

// The lifter's side: at most one lift at a time.
class Lifter {
public:
    enum class State { idle, asking, holding, flying };
    struct Out {
        std::optional<proto::LiftAsk> ask;
        std::optional<proto::LiftPlace> place;
        // A copy rose as a lift would but our Link's own animation said no lift: not asked (the probe logs it).
        std::uint8_t rose_alone = 0;
        // Row 312 round 6: a copy moved while our Link lifts, but the director did not leave it to the game (not
        // this lift's thing: LiftYield's pick-up start, toward and nearest checks): not asked.
        std::uint8_t not_this = 0;
        // Row 312 round 8: while our Link lifts, a copy the director left to the game, or our Link's Lifter holds,
        // was not asked for this frame for `skip_why` (a silent skip before: rc17q had no line at all). Said once
        // per copy and reason until our Link's lift is over.
        std::uint8_t skipped = 0;
        const char* skip_why = nullptr;
        // lift-throw-0131-2 / row 419: our Link threw it this frame (out.place is the throw's flying place: the
        // hands; its velocity is the mark: our facing's heading, interactions-smooth P1).
        bool thrown = false;
        // interactions-smooth P1: out.place is a repeat of the throw mark (2nd to kMarkRepeat-th), not a new throw.
        bool repeat = false;
        // interactions-smooth P1: the mark's heading is the copy's measured move (our facing was not read).
        bool measured = false;
    };

    // Our Link's own lift state this frame, set before Frame. Row 312 round 5: from its action verbs (OurLift, read
    // by the director); nothing: the verbs not read (the old animation-name gate then says picking or nothing, and
    // the carry ends only by the copy's place). Not set: no lift.
    void SetOurLift(std::optional<OurLift> lift) { our_lift_ = lift; }
    void SetOurLinkLifts(bool lifts) { our_lift_ = std::nullopt; anim_lifts_ = lifts; }
    // lift-throw-0131: our Link throws now (main verb 46 Throw).
    // Row 507 B (N1): `same_read`: from the same director read as SetOurLift's verb (tests: yes).
    void SetOurThrow(bool throwing, bool same_read = true) {
        throwing_ = throwing;
        throw_same_read_ = same_read;
    }
    // interactions-smooth P1: our Link's flat facing this frame (FlatFacing of its rotation; nothing: not read).
    void SetOurFacing(std::optional<Vec3> facing) { our_facing_ = facing; }
    bool OurLinkLiftsNow() const { return our_lift_ ? Lifts(*our_lift_) : anim_lifts_; }
    // Our Link's own lift is still going on by its verbs (not known: no).
    bool LiftGoesOn() const { return our_lift_ && *our_lift_ != OurLift::none; }

    Out Frame(const Vec3& our_link, const std::vector<CopyView>& copies, std::uint64_t now_us) {
        Out out;
        // interactions-smooth P1: the throw mark again (same place, same lift) while no new lift started.
        std::optional<proto::LiftPlace> repeat;
        if (mark_left_ > 0) {
            if (state_ == State::idle && mark_ && SameLift(mark_->lift, lift_)) {
                repeat = mark_;
                --mark_left_;
            } else {
                mark_left_ = 0;
            }
        }
        const CopyView* mine = nullptr;
        for (const auto& c : copies) {
            if (c.number == who_ && who_ != 0) mine = &c;
        }
        switch (state_) {
        case State::idle:
            Watch(our_link, copies, now_us, out);
            break;
        case State::asking:
            if (now_us - since_us_ >= kAnswerWaitUs || mine == nullptr || !mine->aged) {
                Drop();  // no answer, the copy is gone, or its age is not known now: the director places it again
            }
            break;
        case State::holding:
        case State::flying:
            if (mine == nullptr || !mine->game || !mine->aged) {
                // Its age not known any more (the lifted game frees itself too): let go there.
                // The copy is gone (they left, a load): the last place we had ends the lift.
                // Row 402 (rc7 A 9020-9091, lift 2: 'P2 landed at -119.00 97.83 58.68' = the hands, while our verbs
                // said carrying and our Lifter still held the copy (A 9086)): a frame with no copy, no game place or
                // no age word (the glue's list is empty on a frame with no reading or scene) ended a real carry, and
                // the carried player was let go at the hands, straight down through us. Only kLostUs running ends it.
                if (lost_us_ == 0) lost_us_ = now_us == 0 ? 1 : now_us;
                if (now_us - lost_us_ < kLostUs) break;
                if (last_) out.place = Place(proto::LiftPhase::landed, *last_);
                Drop();
                break;
            }
            lost_us_ = 0;
            Carry(our_link, *mine->game, mine->held, now_us, out);
            break;
        }
        // A refused or ended copy is asked again only once the game lets it down.
        // (std::erase_if, never an erase by index: gcc 15 -O3 could not see an index erase's bounds, rc17r RED)
        std::erase_if(blocked_, [&](std::uint8_t number) {
            const CopyView* c = nullptr;
            for (const auto& v : copies) {
                if (v.number == number) c = &v;
            }
            // Down again (placed where we draw it) once our Link's own lift is over: one ask per lift, not one per
            // frame of a refused press.
            return c == nullptr || !c->game || (Distance(*c->game, c->drawn) < kMovedM / 2 && !LiftGoesOn());
        });
        if (repeat) {
            if (!out.place && !out.ask && state_ == State::idle && SameLift(repeat->lift, lift_)) {
                out.place = repeat;
                out.thrown = true;
                out.repeat = true;
            } else {
                mark_left_ = 0;  // a new ask or lift: its own places now
            }
        }
        return out;
    }

    // The lifted game's answer (or the server's not_sharing). False: not for our lift now (another player's, or
    // lift-model: an older lift's, e.g. the `freed` of the last lift arriving after this ask).
    bool Answer(const proto::LiftAnswer& a, std::uint64_t now_us) {
        if (a.player_number != who_ || who_ == 0) return false;
        if (!SameLift(a.lift, lift_)) return false;
        if (state_ == State::asking && a.refusal == proto::LiftRefusal::none) {
            state_ = State::holding;
            since_us_ = now_us;
            carried_.reset();
            picked_ = false;
            return true;
        }
        if (a.refusal != proto::LiftRefusal::none) {
            last_refusal_ = a.refusal;
            Drop();
        }
        return true;
    }
    // The number of our lift now (0: none asked yet).
    std::uint16_t Lift() const { return state_ == State::idle ? 0 : lift_; }

    // The copy the director leaves to the game (asking, holding or flying); 0 none.
    std::uint8_t Held() const { return state_ == State::idle ? 0 : who_; }
    State Now() const { return state_; }
    std::optional<proto::LiftRefusal> LastRefusal() const { return last_refusal_; }
    bool Blocked(std::uint8_t number) const {
        for (auto b : blocked_) {
            if (b == number) return true;
        }
        return false;
    }
    // carry-edge-0121: our own Link went down (downed, out, dead, spectating) while asking, holding or flying: the lift
    // ends here (a landed place at the last place we had, so the lifted game ends it at once); the director then sees
    // no hold and lets the game drop the copy by its own let-go (LetGoFirst) if its Lifter still holds it. Nothing:
    // no lift going on. warp-held-softlock: the same end for our own map change (the name is the first use's).
    std::optional<proto::LiftPlace> EndOurDown() {
        if (state_ == State::idle) return std::nullopt;
        std::optional<proto::LiftPlace> p;
        if (last_) p = Place(proto::LiftPhase::landed, *last_);
        Drop();
        return p;
    }
    // (lift-model: the lift count goes on over a reset, so a late answer to a lift before it is never taken.)
    void Reset() {
        const std::uint16_t count = count_;
        *this = Lifter{};
        count_ = count;
    }

private:
    std::uint16_t NextLift() {
        if (++count_ == 0) count_ = 1;  // 0 is "not numbered"
        return count_;
    }

    struct Carried {
        float flat = 0.0f;    // from our Link, across
        float height = 0.0f;  // over our Link
    };

    // Round 8: a skip of a copy our Link's lift is on (left to the game, or held by our Link's Lifter), said once
    // per copy and reason while our Link lifts.
    void Skip(const CopyView& c, const char* why, Out& out) {
        if (c.number == 0 || !OurLinkLiftsNow() || !(c.left || c.held.value_or(false))) return;
        const char*& said = skip_said_[c.number];
        if (said == why) return;
        said = why;
        if (out.skipped == 0) {
            out.skipped = c.number;
            out.skip_why = why;
        }
    }

    void Watch(const Vec3& our_link, const std::vector<CopyView>& copies, std::uint64_t now_us, Out& out) {
        if (!OurLinkLiftsNow()) skip_said_.clear();  // a new lift says its skips again
        for (const auto& c : copies) {
            int& n = rising_[c.number];
            if (!c.aged) {
                n = 0;  // age not known (a join, first samples): no ask, no probe line
                Skip(c, "its age not known by its presence", out);
                continue;
            }
            // Row 312 round 5: moved by the game (any direction: the standing press moved it across into the hands,
            // 1.136 m in rc17o, not up by kRiseM), within our Link's reach, while our Link's own verbs lift.
            // Row 378: or the director left it to the game because our Link's Lifter holds THIS copy (LiftYield's
            // `taken`): the game's own word, before any move (the move may come frames later, or never while we wait).
            const bool taken = c.left && c.held.value_or(false);
            const bool rose = taken || (c.game && Distance(*c.game, c.drawn) >= kMovedM &&
                                        Distance(*c.game, our_link) <= kReachM);
            if (rose && !OurLinkLiftsNow()) {
                // Raised, but not by our Link's own lift (a platform, a step, a push): never an ask.
                if (n >= 0 && c.number != 0) out.rose_alone = c.number;
                n = -1;  // logged once per rise
                continue;
            }
            if (rose && n <= 0 && !c.left) {
                // Round 6: moved while our Link lifts, but not as its thing: never an ask for this move.
                if (n >= 0 && c.number != 0) out.not_this = c.number;
                n = -1;
                continue;
            }
            n = rose ? std::max(n, 0) + 1 : 0;
            if (!rose) {
                Skip(c, !c.game                                    ? "the game's place not read"
                        : Distance(*c.game, c.drawn) < kMovedM      ? "not moved from where we drew it"
                                                                    : "out of our Link's reach",
                     out);
                continue;
            }
            if (Blocked(c.number)) {
                Skip(c, "asked already in this lift (refused or ended): not until it is down again", out);
                continue;
            }
            if (!c.held.value_or(true)) {
                Skip(c, "our Link's Lifter does not hold it (yet)", out);
                continue;
            }
            // Round 7: asked only once the game's Lifter holds THIS copy (when read); until then it waits.
            if (n >= kRiseFrames && c.number != 0) {
                state_ = State::asking;
                threw_ = false;  // row 507 B R3: a latch never crosses to another lift
                who_ = c.number;
                since_us_ = now_us;
                last_ = c.game;
                lift_ = NextLift();
                out.ask = proto::LiftAsk{proto::kPlayerSelf, c.number, lift_};
                rising_.clear();
                return;
            }
        }
    }

    void Carry(const Vec3& our_link, const Vec3& at, std::optional<bool> held, std::uint64_t now_us, Out& out) {
        const Carried now{Flat(at, our_link), at[1] - our_link[1]};
        // Row 507 B R1 (design-fix-507 3B): the throw latch, holding and flying. Throw 46: set. A Put 49 or sub
        // LiftDrop 26 read with the throw word of the same read (N1): cleared (last release verb wins). Picking or
        // carrying again: cleared (the game still or again holds: its throw did not let go), and flying, no late
        // throw for this lift any more. No lift verb, or the verbs not read: kept (the latch). Before, the verb had
        // to be read within 300 ms of the let-go: a 46 over before the measure frame (L1) or read late (L2)
        // fell to the set-down path ("adult couldn't throw child", row 507).
        if (throwing_) {
            threw_ = true;
        } else if (our_lift_ == OurLift::releasing) {
            if (throw_same_read_) threw_ = false;
        } else if (our_lift_ == OurLift::picking || our_lift_ == OurLift::carrying) {
            threw_ = false;
            if (state_ == State::flying) release_.reset();
        }
        if (state_ == State::holding) {
            // Row 312 round 5: the carried place is taken once our Link carries it (sub Lift), not during the
            // pick-up, where the copy is still low in front (a set-down from there would never be lower by
            // kReleaseM). Verbs not read: the first held frame, as before.
            if (our_lift_ == OurLift::picking) {
                carried_ = now;
                picked_ = true;
            } else if (picked_ || !carried_) {
                carried_ = now;  // the first frame in the hands after the pick-up (or the first held frame)
                picked_ = false;
            }
            // The game let go: our Link's own lift is over (no lift verb: thrown and done, put down, dropped by a
            // hit), or the copy left the hands by its place (the verbs not read, or a frame ahead of them).
            // Round 7: the game's Lifter no longer holds it (state back to 0, id -1: thrown, set down, dropped).
            // Row 402: while our Link's verbs are read, the game's own words (the verbs, its Lifter's held id) end the
            // carry; the place (our reading and the copy's place come from two threads) decides only when the verbs
            // are not read.
            const bool let_go = our_lift_ == OurLift::none || (held == false && our_lift_ != OurLift::picking);
            const bool moved_off =
                !our_lift_ && (now.flat > carried_->flat + kReleaseM || now.height < carried_->height - kReleaseM);
            if (let_go || moved_off) {
                state_ = State::flying;  // out of our Link's hands: thrown, or set down
                since_us_ = now_us;
                still_ = 0;
                release_ = at;  // lift-throw-0131: the hands
                release_us_ = now_us;
            } else {
                out.place = Place(proto::LiftPhase::held, at);
                last_ = at;
                return;
            }
        }
        // lift-throw-0131-2 / row 419: a throw: the flying place at the hands with a velocity (the mark). The thrown
        // game's Lifter throws its Link by the game's own throw; the velocity names only the heading (ThrowVector).
        // interactions-smooth P1: sent on the FIRST frame with the let-go known (release_) and the latch set (the
        // let-go frame, or later when 46 is read late: row 507 B), no 30 ms wait: velocity = our facing x kMarkSpeed.
        // Our facing not read: the old measure (the copy's move since the let-go, at least kThrowMeasureUs).
        // Until the latch, the places stay plain flying ones (still held there). Our lift is over: the copy
        // follows the thrown player's own samples again; the mark is repeated on the next kMarkRepeat-1 frames.
        if (release_ && threw_) {  // row 507 B R2: the latch, up to the landed place (Drop clears it)
            out.place = Place(proto::LiftPhase::flying, *release_);
            if (our_facing_) {
                out.place->velocity = Vec3{(*our_facing_)[0] * kMarkSpeed, 0.0f, (*our_facing_)[2] * kMarkSpeed};
            } else {
                const std::uint64_t dt = now_us - release_us_;
                if (dt < kThrowMeasureUs) {
                    out.place = Place(proto::LiftPhase::flying, at);
                    last_ = at;
                    return;
                }
                const float s = static_cast<float>(dt) / 1e6f;
                out.place->velocity = Vec3{(at[0] - (*release_)[0]) / s, (at[1] - (*release_)[1]) / s,
                                           (at[2] - (*release_)[2]) / s};
                out.measured = true;
            }
            out.thrown = true;
            mark_ = out.place;
            mark_left_ = kMarkRepeat - 1;
            Drop();
            return;
        }
        // carry-walk-fable (owner rc0130 3d547c248: "drop someone and try to pick them up again immediately"): put
        // down and picked up again before the old lift's landed place (the copy at rest kRestFrames, or
        // kFlightMaxUs): our Link's main verb is PreLift again and its Lifter holds THIS copy. The old lift ends now
        // (its landed place) and the new one is asked the same frame; before, the old lift's places went on, its
        // landed place let the carried game go while our Link held the copy, and the copy was blocked for the rest
        // of our Link's lift (Drop).
        if (state_ == State::flying && our_lift_ == OurLift::picking && held.value_or(false)) {
            const std::uint8_t who = who_;
            out.place = Place(proto::LiftPhase::landed, at);
            Drop();
            std::erase(blocked_, who);
            state_ = State::asking;
            who_ = who;
            since_us_ = now_us;
            last_ = at;
            lift_ = NextLift();
            out.ask = proto::LiftAsk{proto::kPlayerSelf, who, lift_};
            return;
        }
        // Flying: on until it rests.
        still_ = last_ && Distance(at, *last_) < kRestM ? still_ + 1 : 0;
        last_ = at;
        if (still_ >= kRestFrames || now_us - since_us_ >= kFlightMaxUs) {
            out.place = Place(proto::LiftPhase::landed, at);
            Drop();
            return;
        }
        out.place = Place(proto::LiftPhase::flying, at);
    }

    proto::LiftPlace Place(proto::LiftPhase phase, const Vec3& at) const {
        return proto::LiftPlace{proto::kPlayerSelf, who_, phase, at, lift_, {}, {}};
    }

    void Drop() {
        threw_ = false;  // row 507 B R3
        if (who_ != 0 && !Blocked(who_)) blocked_.push_back(who_);
        lost_us_ = 0;
        state_ = State::idle;
        who_ = 0;
        carried_.reset();
        last_.reset();
        still_ = 0;
        rising_.clear();
        release_.reset();
        release_us_ = 0;
    }

    State state_ = State::idle;
    std::uint8_t who_ = 0;
    std::uint16_t lift_ = 0;   // lift-model: the number of the lift asked last
    std::uint16_t count_ = 0;  // the last number given
    std::uint64_t since_us_ = 0;
    std::optional<Carried> carried_;
    bool picked_ = false;  // the carried place was last taken during the pick-up
    std::optional<Vec3> last_;
    int still_ = 0;
    std::map<std::uint8_t, int> rising_;
    std::map<std::uint8_t, const char*> skip_said_;  // round 8: the last skip said per copy in this lift
    std::vector<std::uint8_t> blocked_;
    std::optional<proto::LiftRefusal> last_refusal_;
    std::optional<OurLift> our_lift_;
    bool anim_lifts_ = false;
    bool throwing_ = false;            // lift-throw-0131 (SetOurThrow)
    bool throw_same_read_ = true;      // row 507 B N1: throwing_ from the same read as our_lift_
    bool threw_ = false;               // row 507 B: the throw latch (Carry R1)
    std::optional<Vec3> release_;      // the let-go: the hands' place ...
    std::uint64_t release_us_ = 0;     // ... and when
    std::optional<Vec3> our_facing_;   // interactions-smooth P1 (SetOurFacing)
    std::optional<proto::LiftPlace> mark_;  // interactions-smooth P1: the last throw mark ...
    int mark_left_ = 0;                     // ... and how many repeats are still owed
    std::uint64_t lost_us_ = 0;        // row 402: since when the carried copy is missing (0: it is not)
};

// Row 312 (lift-child-312-4, -5): the director's side of the game's own lift, one per copy it draws.
// rc17n: after the 'Pick Up' press the game moved the copy into our Link's hands and the director put it straight
// back the same frame (its body drive warps a copy whose place differs from ours through the game's setter), so the
// game's lift lost the copy and our Link stood. Round 4 left the copy to the game from the first frame it ROSE kRiseM,
// for kLiftLagUs unless our Link's MAIN animation said a lift. rc17o showed both keys wrong:
// - standing (A's log 'P66 snap 1.136 m (show)', no 'lift:' line): the pick-up moves the copy ACROSS into the hands
//   at first, not up by kRiseM, so nothing was left to the game;
// - downed ('the game raised it 0.32 m ... left to the game' -> "animation 'Wait' is no lift" -> 'placed again'):
//   the game's lift is the Player's SUB action slot (verb Lift 43; the main slot runs PreLift 42, then Wait / Walk),
//   so the main animation never names a lift, and a 300 ms stall ate the 100 ms grace anyway.
// So the key is the game's own state, read by the director on the same frame as the copy's place: our Link's action
// verbs (OurLift). A liftable copy (LiftableCopy) the game MOVED kMovedM from where we drew it, within kReachM of our
// Link, while our Link picks up or carries (Lifts), is left to the game: no place, setter or pose of ours, and its
// last drawn place stays the floor the move is measured from. It stays left while our Link's lift goes on (picking,
// carrying, letting go) until the Lifter holds it (SetGameHolds, as before), and ends when our Link's lift is over
// with no hold, after kYieldMaxFrames frames with no hold (never asked: blocked, no session), or when the Lifter's
// hold ends (a refusal, the lift done): spent then until our Link's lift is over and the copy is down, so a refused
// copy is put back and not held on, and one press asks once. A copy moved by anything else (a platform, a push, a
// settle) while our Link does not lift is placed as always. Verbs not read (no BSA found): the old animation gate,
// with kLiftLagFrames frames for it to be said. Counted in director frames, not time: a frame stall is one frame.
inline constexpr int kLiftLagFrames = 6;       // verbs not read: frames for our Link's animation to say the lift
inline constexpr int kYieldMaxFrames = 150;    // ~2.5 s: the Lifter asks after kRiseFrames, answered in kAnswerWaitUs
inline constexpr std::uint64_t kLiftLagUs = 100'000;   // (round 4; unused, kept for old notes)
inline constexpr std::uint64_t kYieldMaxUs = 500'000;  // (round 4; unused)

class LiftYield {
public:
    // One director frame. `game`: where the game had the copy (before any write of ours); `drawn`: where the
    // director drew it last; `our_link`: our Link's feet; `lift`: our Link's own lift from its verbs (nothing: not
    // read, then `anim_lifts`, the old animation gate); `held`: the Lifter holds this copy (SetGameHolds).
    // Round 6: `before`: our Link's lift on the director frame before (PickUpStarts); `nearest`: no other liftable
    // copy was drawn nearer to our Link (NearestCopy). A move begins to be left to the game only at a pick-up's
    // start, toward our Link (MovedTowardUs), on the nearest copy. True: leave the copy to the game this frame.
    // Round 7: `game_held`: what our Link's Lifter holds (HeldOf); nothing: not read (round 6's checks alone). It
    // confirms the move: another thing held never starts or ends the yield; THIS copy held confirms it; nothing held
    // is allowed while our Link picks up and for kRiseFrames, then the yield is undone.
    bool Frame(const std::optional<Vec3>& game, const Vec3& drawn, const std::optional<Vec3>& our_link,
               std::optional<OurLift> lift, std::optional<OurLift> before, bool anim_lifts, bool held,
               bool nearest, std::optional<HeldBy> game_held = std::nullopt, bool known_no = false) {
        yielding_ = false;
        known_no_ = false;
        const bool lifting = lift ? *lift != OurLift::none : anim_lifts;  // our Link's lift goes on
        const bool starts = lift ? Lifts(*lift) : anim_lifts;            // it may take something now
        if (held) {
            was_held_ = true;
            frames_ = -1;
            return false;  // the hold itself leaves it to the game
        }
        if (was_held_) {
            was_held_ = false;
            spent_ = true;  relift_ = false;  // the Lifter let go (refused, ended): its word stands until the copy is down
        }
        const bool moved = game && Distance(*game, drawn) >= kMovedM;
        if ((!game || Distance(*game, drawn) < kMovedM / 2) && !(lift && lifting)) {
            spent_ = false;  relift_ = false;  // down again and our Link's lift over (or not read): a new lift may begin
        }
        const bool near = moved && our_link && Distance(*game, *our_link) <= kReachM;
        // Row 378 (owner, rc17s: "sometimes it picks up for a frame"): the game's Lifter takes the copy on the pick-up
        // frame, BEFORE it moves it (A's log: 'holds this copy' then, the same frame, 'still holds this copy as it is
        // placed again: the game lets go first'; the move 0.32 m came frames later, if at all). Waiting for the move
        // left the copy 'not kept', so LetGoFirst called the game's own drop on the very frame of the take and every
        // carry ended at 'carrying -> no lift'. The Lifter holding THIS copy while our Link's lift goes on is the
        // game's own word that our lift took it: it starts and keeps the yield with no move (a refused or ended lift
        // is still spent, so it is let go).
        // carry-hold-rc13 (row 431, owner rc13: "the other player gets pushed back when I try grabbing them"): a spent
        // lift's word stands only for the press that spent it. Once our Link's lift (verbs read) was over, the game's
        // own take of THIS copy at a new press is that new lift, whether or not the copy is "down" (rc13 A
        // 8909-9036: after a carry the copy stood against our Link, never within kMovedM / 2 of where we drew it, so
        // every new take was dropped on its own frame and the copy put back: the shove).
        if (spent_ && lift && !lifting) relift_ = true;
        const bool taken = game_held == HeldBy::this_copy && lifting && (!spent_ || relift_);
        if (taken && spent_) {
            spent_ = false;
            relift_ = false;
        }
        if (!taken && (!near || spent_)) {
            frames_ = -1;
            return false;
        }
        // interactions-smooth P3 (KnownRefusal): `known_no`: its player's game is KNOWN to refuse this lift now. A yield
        // never STARTS then: the copy is placed again (no rise, no ask; the game's Lifter lets go by LetGoFirst). A
        // yield already running is never cut by it (the lift's own rules end it).
        if (frames_ < 0 && known_no) {
            known_no_ = true;
            return false;
        }
        if (frames_ < 0 && !taken) {
            if (lift && !starts) return false;  // moved while our Link does not take anything: not our lift
            // Round 6: not this lift's thing: our Link already carried something the frame before (a pot), the
            // copy moved away from him, or another copy is nearer. Placed again; a new move may be tried.
            if (lift && !PickUpStarts(before)) return false;
            if (!nearest || !MovedTowardUs(*game, drawn, *our_link)) return false;
            if (game_held == HeldBy::other) return false;  // round 7: our Link's Lifter holds another thing
        }
        if (frames_ < 0) {
            frames_ = 0;
            confirmed_ = false;
        }
        ++frames_;
        if (game_held) {
            // Round 7: the game's own word on THIS copy.
            const bool picking = lift == OurLift::picking;
            if (*game_held == HeldBy::this_copy) {
                confirmed_ = true;
            } else if (*game_held == HeldBy::other || confirmed_ || (!picking && frames_ > kRiseFrames)) {
                spent_ = true;  relift_ = false;  // another thing taken, let go, or never taken: placed again
                frames_ = -1;
                confirmed_ = false;
                return false;
            }
        }
        const bool ours = lift ? lifting : (anim_lifts || frames_ <= kLiftLagFrames);
        if (!ours || frames_ > kYieldMaxFrames) {
            spent_ = true;  relift_ = false;  // our Link's lift ended with no hold, or never asked for (blocked, no session)
            frames_ = -1;
            return false;
        }
        yielding_ = true;
        return true;
    }
    bool Yielding() const { return yielding_; }
    bool Confirmed() const { return confirmed_; }  // round 7: the game's Lifter held THIS copy in this yield
    // interactions-smooth P3: this frame a yield would have been tried but its player's game is known to refuse.
    bool KnownNo() const { return known_no_; }

private:
    int frames_ = -1;  // frames left to the game since the move began; -1 none
    bool confirmed_ = false;
    bool spent_ = false;
    bool relift_ = false;  // carry-hold-rc13: spent, and our Link's lift was over since: a new take is a new lift
    bool was_held_ = false;
    bool yielding_ = false;
    bool known_no_ = false;
};

// interactions-smooth P3 (design-interactions-smooth Phase 3, r2 C4): what the lifter's game already KNOWS of one
// player whose copy our Link's lift may take. Only a KNOWN value refuses; anything not known yet (a join, first
// samples, a game that never answered) is today's path: asked, and put back on a refusal.
inline constexpr std::uint64_t kKnownNotSharingUs = 5'000'000;  // a not_sharing answer counts this long (LIFT_SHARE's period)
struct KnownOfCopy {
    std::optional<std::uint8_t> status;  // its presence's PLAYER_STATUS flags; nothing: not known
    bool dbno_out = false;               // its DBNO state is out or watching (downed is liftable, row 317)
    bool dbno_downed = false;            // its DBNO state is downed (its dead bit is that down then, not a death)
    std::optional<float> distance;       // its presence place to our Link's feet, both in one place; nothing: not known
    bool other_place = false;            // its presence is known in another place than ours
    std::uint64_t not_sharing_us = 0;    // when its game (or the server for it) last answered not_sharing; 0: never
};
// The refusal Victim::Ask (or the server) would give, in Victim::Ask's order, from known values only; none: ask.
inline proto::LiftRefusal KnownRefusal(const KnownOfCopy& k, std::uint64_t now_us) {
    if (k.not_sharing_us != 0 && now_us >= k.not_sharing_us && now_us - k.not_sharing_us < kKnownNotSharingUs) {
        return proto::LiftRefusal::not_sharing;
    }
    if (k.dbno_out) return proto::LiftRefusal::down;
    if (k.status) {
        if ((*k.status & proto::status::dead) != 0 && !k.dbno_downed) return proto::LiftRefusal::down;
        if ((*k.status & (proto::status::away & ~proto::status::dead)) != 0) return proto::LiftRefusal::event;
    }
    if (k.other_place || (k.distance && *k.distance > kFarM)) return proto::LiftRefusal::too_far;
    return proto::LiftRefusal::none;
}
inline const char* KnownRefusalText(proto::LiftRefusal r) {
    switch (r) {
    case proto::LiftRefusal::not_young: return "its age not read";
    case proto::LiftRefusal::not_sharing: return "its game answered: cannot be carried";
    case proto::LiftRefusal::down: return "down by its DBNO state or status";
    case proto::LiftRefusal::event: return "in an event, a load, a menu or paused by its status";
    case proto::LiftRefusal::too_far: return "too far by its presence";
    default: return "known to refuse";
    }
}

// carry-edge-0121 (Race mode, docs/world.md): LIFT_ASK / LIFT_ANSWER / LIFT_PLACE / LIFT_SHARE are race_private (a racer
// sends none and drops those that come), so in a race nobody is asked and nobody can be lifted: the lift glue runs as
// not connected (no copy left to the game's lift: our Link's pick-up of a copy stops at once, as for any copy that
// is not liftable, instead of rising into the hands and being put back after kAnswerWaitUs).
inline bool LiftsShared(bool connected, bool race) { return connected && !race; }

// carry-smooth-0121 (a): the copy our Link THREW, on our (the carrier's) screen. Our Link's Lifter throws the copy by
// the game's own throw, the frame it lets go. Its player's samples still show them in our copy's hands then: their game
// throws them only when our throw mark reaches it, and those places come back show-delay late (latency + show delay,
// >= CoopShowDelay::kFloorUs). Placed from that frame on (the director's setter is the game's teleport) the copy was
// pulled out of the game's own throw back into the hands, held there, then flown again on the samples' arc. So the
// game's own throw keeps it: it stays left to the game (no place, turn or setter of ours, as while held) while the game
// flies it, and is handed back once the game has it at rest (landed: kRestFrames frames moving less than kRestM).
// interactions-smooth P1 (ReleaseLeft, was ThrowLeft; owner 2026-12-07: "throwing a player is still a bit laggy"): it
// never waits on samples that keep moving (before: up to kThrowRestWaitMs 600 ms sitting, then a jump). Once the copy
// rests it is handed back on the FIRST of: (a) the samples within kThrowHandM (caught_up: as before); (b) the samples
// at rest (kRestFrames under kRestM) out of the hands (> kMovedM from the let-go place); (c) the samples' flight over:
// out of the hands and their up/down speed (Target::velocity) under kLandVy for kLandFrames (no velocity: skipped);
// (d) kHandBackWaitMs after the copy's rest. (b)-(d) EASE (the director eases the copy from the game's place to the
// samples over kHandEaseMs; ReleaseEases), never a teleport. Guards: the game never flew it (at rest within kMovedM of
// the let-go: handed back at once); kThrowLeftMaxMs; the place not read: at once.
inline constexpr float kThrowHandM = 0.35f;                 // samples this near the landed copy: handed back
inline constexpr float kLandVy = 0.5f;                      // m/s: the samples' up/down speed under it ...
inline constexpr int kLandFrames = 4;                       // ... this many frames running: their flight is over
inline constexpr std::uint64_t kHandBackWaitMs = 600;       // landed, samples elsewhere: handed back after this
inline constexpr std::uint64_t kHandEaseMs = 200;           // (b)-(d): the hand-back eases over this
inline constexpr std::uint64_t kThrowLeftMaxMs = 3000;      // a thrown copy is left to the game at most this long

class ReleaseLeft {
public:
    enum class End { none, caught_up, not_flown, samples_rest, samples_landed, wait, cap, not_read };

    // The frame our Link's Lifter let go of this copy by a throw; `game`: where the game had it.
    void Start(const std::optional<Vec3>& game, std::uint64_t now_ms) {
        Reset();
        if (!game) {
            ended_ = End::not_read;
            return;
        }
        active_ = true;
        from_ = *game;
        last_ = *game;
        since_ms_ = now_ms;
    }

    // One director frame. `game`: where the game has the copy (before any write of ours); `target`: where its player's
    // samples put it now, `velocity` their speed (Target::velocity; nothing: not known). True: still left to the game
    // this frame. False: handed back (Ended() says why, once; ReleaseEases(Ended()): eased, not set).
    bool Frame(const std::optional<Vec3>& game, const Vec3& target, const std::optional<Vec3>& velocity,
               std::uint64_t now_ms) {
        if (!active_) return false;
        if (!game) return Stop(End::not_read);
        flown_ = std::max(flown_, Distance(*game, from_));
        still_ = Distance(*game, last_) < kRestM ? still_ + 1 : 0;
        last_ = *game;
        // The samples: out of the hands, at rest, or with their flight over.
        const bool out = Distance(target, from_) > kMovedM;
        samples_still_ = samples_seen_ && Distance(target, samples_last_) < kRestM ? samples_still_ + 1 : 0;
        samples_seen_ = true;
        samples_last_ = target;
        samples_low_ = velocity && std::isfinite((*velocity)[1]) && std::fabs((*velocity)[1]) < kLandVy
                           ? samples_low_ + 1
                           : 0;
        if (now_ms - std::min(now_ms, since_ms_) >= kThrowLeftMaxMs) return Stop(End::cap);
        if (still_ < kRestFrames) {
            rest_ms_ = 0;
            return true;  // the game's throw still moves it
        }
        if (flown_ < kMovedM) return Stop(End::not_flown);
        if (Distance(target, *game) <= kThrowHandM) return Stop(End::caught_up);
        if (out && samples_still_ >= kRestFrames) return Stop(End::samples_rest);
        if (out && samples_low_ >= kLandFrames) return Stop(End::samples_landed);
        if (rest_ms_ == 0) rest_ms_ = std::max<std::uint64_t>(now_ms, 1);
        if (now_ms - std::min(now_ms, rest_ms_) >= kHandBackWaitMs) return Stop(End::wait);
        return true;
    }

    bool Active() const { return active_; }
    End Ended() const { return ended_; }
    float Flown() const { return flown_; }
    void Reset() { *this = ReleaseLeft{}; }

private:
    bool Stop(End why) {
        active_ = false;
        ended_ = why;
        return false;
    }

    bool active_ = false;
    End ended_ = End::none;
    Vec3 from_{};
    Vec3 last_{};
    float flown_ = 0.0f;
    int still_ = 0;
    // A flag and a value, not std::optional<Vec3>: g++ 13 -O2 reads Reset()'s copy of an empty optional's array as a
    // use of uninitialized memory (-Werror=uninitialized, fix-v4-17-red); every byte here is set.
    bool samples_seen_ = false;
    Vec3 samples_last_{};
    int samples_still_ = 0;
    int samples_low_ = 0;
    std::uint64_t since_ms_ = 0;
    std::uint64_t rest_ms_ = 0;
};

// interactions-smooth P1: a hand-back the director eases (kHandEaseMs from the game's place), not sets.
inline bool ReleaseEases(ReleaseLeft::End e) {
    return e == ReleaseLeft::End::samples_rest || e == ReleaseLeft::End::samples_landed || e == ReleaseLeft::End::wait;
}

inline const char* ReleaseLeftText(ReleaseLeft::End e) {
    switch (e) {
    case ReleaseLeft::End::caught_up: return "landed and its samples caught up";
    case ReleaseLeft::End::not_flown: return "the game did not fly it";
    case ReleaseLeft::End::samples_rest: return "rest";
    case ReleaseLeft::End::samples_landed: return "landed";
    case ReleaseLeft::End::wait: return "wait";
    case ReleaseLeft::End::cap: return "the time cap";
    case ReleaseLeft::End::not_read: return "its place not read";
    case ReleaseLeft::End::none: break;
    }
    return "-";
}

// carry-fable S2 (coord reports/carry-fable.md; carry-design-b MERGED PLAN, probe coop_carry_seat_probe.h on branch
// carry-seat-p0): on the LIFTED player's own game their real Link RIDES a seat on the carrier's copy, by the game's own
// Rider/Ridable (as Link rides Morpha's tentacle or a Like Like: the game replaces his main body while he rides, so
// nothing of his falls, and the seat owner needs no AI). The game's Lifter never held a real Link for longer than ~3
// frames there (rc14: B 6495 take -> 6512 released -> 6513 Fall, every lift): a Player is no carried thing.
// The game's ride, read in main:
// - AINB node OneShotPlayerRideOnLastRiddenAnimal, execute main+0x290f260: rider = [[player+0x270]+0x3a8]
//   (main+0x11dc750: component slot 117), then main+0x2e9d5c0(rider, link*, 1, 0, [main+0x4c7e618]).
//   The Player's own ReactionEaten action (main+0x27f7358) calls the same function the same way.
// - It returns 0 unless the link resolves to an actor with a Ridable at [[actor+0x270]+0x3a0] (slot 116): the
//   puppet pack's RidableRef (tools/puppet_pack/build.py add_carry_seat), bone Weapon_R, the Lifter's own bind bone.
//   fix-crash-evidence-0144: only a pack made with --puppet-carry-seat has it (the probe's); the kit's pack has none.
// - Its 2nd int is a mode: the Rider's message handler main+0x2e9fa60 maps three message kinds to modes 1, 2, 3.
//   Mode 1 (the one we use) copies the ridable's link into rider+0x20 (main+0x2e9d880-888), sets the state
//   [rider+0x38] = 1 (0x2e9e1d0 -> 0x2ea0170), the seat [+0x3c] and the mode [+0x44], and returns 1: the ride is
//   taken IN the call. Mode 3 is a third ride kind (it needs the other link at rider+0x180, else returns 0 at
//   0x2e9d604-614), never a get-off (fix-epona-seat-p3-drop-0144: the old reads took it for one).
// - The game's own "is riding" (main+0x11dc770, also 0x2ea0420): state [rider+0x38] == 1 AND the link at rider+0x20
//   valid: [rider+0x28] the record (+0x40 the ridden actor), [rider+0x30] its generation (-1: none). Nothing of
//   mode 1 writes rider+0x180..0x190 (those were read before: a ride never showed, 'pending' for ever).
// - The game's get-off: main+0x11de7d0(rider, 1, 1) (17 of its 26 callers pass 1, 1): with state 1 it frees the seat
//   (0x11e05c4), clears rider+0x20 and sets state 0 (0x11e05d8).
namespace seat {
inline constexpr std::uint64_t kRide = 0x2e9d5c0;         // (Rider*, link*, int mode, int seat, x4 = [kRideArgGot])
inline constexpr std::uint64_t kRideArgGot = 0x4c7e618;   // every caller loads x4 from this cell
inline constexpr std::uint64_t kComponentRider = 0x3a8;   // [actor+0x270]+0x3a8
inline constexpr std::uint64_t kComponentRidable = 0x3a0; // [actor+0x270]+0x3a0 (checked by kRide)
inline constexpr std::uint64_t kRiderRecord = 0x28;       // the ridden link (rider+0x20): its record (+0x40 the actor)
inline constexpr std::uint64_t kRiderGeneration = 0x30;   // the ridden link's generation, u32, -1: riding nothing
inline constexpr std::uint64_t kRecordActor = 0x40;
inline constexpr std::uint32_t kNoGeneration = 0xffffffffu;
inline constexpr std::int32_t kModeRide = 1;
inline constexpr std::uint64_t kGetOff = 0x11de7d0;  // the game's get-off: (Rider*, 1, 1)
inline constexpr std::uint64_t kGetOffArg = 1;
inline constexpr std::int32_t kSeat = 0;    // the pack's seat 0 (Morpha's tentacle type); seat 1: the Like Like's
inline constexpr std::uint64_t kRiderState = 0x38;  // u32: 0 rides nothing, 1 riding (set by a taken ride call)
inline constexpr std::uint32_t kRiderRiding = 1;
inline constexpr int kRideTries = 4;        // ride calls a carry, each only while the Rider is idle (state 0)
inline constexpr int kRideWaitFrames = 3;   // state 1 without the host ridden: said after this many frames
// The game's own "is riding" (main+0x11dc770): state 1 and the ridden link's generation valid.
inline constexpr bool RidesAny(std::uint32_t state, std::uint32_t generation) {
    return state == kRiderRiding && generation != kNoGeneration;
}
inline constexpr int kEndWaitFrames = 300;  // the copy's delete waits this long for a Rider that is not idle
inline constexpr int kOffEveryFrames = 30;  // the get-off is asked again this often while still riding ...
inline constexpr int kOffTries = 4;         // ... this many times; then said once (the game keeps it)

// KILL SWITCH (P0b, 2026-12-02 22:10 UTC, offline/carry-seat-p0/seat0-215955 game-out-A 3973-4050): ONE ride call
// on the pack's seat, no unbind, crashed the game ~1 s later with the Rider riding (read as 'pending' then; 0xC0000005, write of guest
// 0x3d). So the ride call itself is not safe as built, and the seat ride is OFF: no ride call is ever made, and a
// player lift is the row-419 hold again (ThirdHoldCall's self path, the carrier shown by their real Player).
// LICHII_COOP_CARRY_SEAT=0 or 1 turns it on with that seat, for the probe runs only. Unset or anything else: off.
inline std::optional<std::int32_t> SeatOfEnv(const char* v) {
    if (v == nullptr || (v[0] != '0' && v[0] != '1') || v[1] != '\0') return std::nullopt;
    return v[0] - '0';
}
}  // namespace seat

// The steps of one seat ride, one Frame() a game frame of the director, on the slot of the carrier's copy.
// `want`: our Link's carry is held now and the host is a live copy with a Ridable; `riding_host` / `riding_any`: our
// Rider rides the host / anything now (seat::RidesAny: state 1 and the link at rider+0x20 valid; riding_host: that
// link names the host); `idle`: the Rider's state ([rider+0x38]) is 0; `busy`: no first call this frame.
// fix-epona-seat-p3-drop-0144 (rca-epona-seat-p3-drop-0144): the ride call seats IN the call (state 1 and the link at
// rider+0x20 the same frame). P0's "asynchronous mount" (carry-seat-p0, 2026-12-02) and P3's 121 'pending' frames were
// the wrong field read ([rider+0x190]): the Rider rode all along. P0 then called again at state 1 (the call's entry
// 0x2e9d5f0 takes another path then) and unbound the cell under a riding Rider; the game crashed. So:
// - no pending state: after ONE ride call the Rider rides the host the next frame (mounted);
// - state 1 without the host ridden: rides another actor (or our call took another way): no call of ours, ever, while
//   the state is 1; said once after kRideWaitFrames;
// - state 0 after a call: refused, called again while kRideTries last;
// - the cell is NEVER unbound while the Rider is not idle after a call of ours: the ride's end asks the game's get-off
//   (main+0x11de7d0, again every kOffEveryFrames, kOffTries times) and unbinds only at state 0, riding nothing.
//   A cell no call of ours used (RideTries 0) is unbound at once: the Rider never had it.
// bind -> ride -> [held] -> get_off -> unbind.
class SeatRide {
public:
    enum class Do : std::uint8_t {
        nothing,
        bind,
        ride,
        get_off,
        unbind,
        ride_gave_up,  // refused kRideTries times, or state 1 on another ride for kRideWaitFrames: said once
        off_gave_up,   // kOffTries get-off calls and it still rides: said once
    };

    Do Frame(bool want, bool riding_host, bool riding_any, bool idle = true, bool busy = false) {
        mounted_ = false;
        got_off_ = false;
        if (want) {
            off_frames_ = 0;
            off_tries_ = 0;
            off_said_ = false;
            if (riding_host) {
                mounted_ = !rode_;
                rode_ = true;
                wait_frames_ = 0;
                return Do::nothing;
            }
            if (!bound_) {
                if (busy) return Do::nothing;
                bound_ = true;
                return Do::bind;
            }
            if (!idle) {
                // State 1, the host not ridden: another ride (never a call of ours while it lasts); said once.
                if (++wait_frames_ > seat::kRideWaitFrames) {
                    return std::exchange(ride_said_, true) ? Do::nothing : Do::ride_gave_up;
                }
                return Do::nothing;
            }
            wait_frames_ = 0;
            if (ride_tries_ >= seat::kRideTries) {
                return std::exchange(ride_said_, true) ? Do::nothing : Do::ride_gave_up;
            }
            if (busy) return Do::nothing;
            ++ride_tries_;
            wait_frames_ = 0;
            return Do::ride;
        }
        // The carry is over here (set down, thrown, freed, the host going): off the seat, then the cell.
        if (riding_any && ride_tries_ > 0 && !off_said_) {
            if (off_frames_ >= seat::kOffEveryFrames * seat::kOffTries) {
                off_said_ = true;  // (still riding: the cell stays bound, below)
                return Do::off_gave_up;
            }
            if (off_frames_++ % seat::kOffEveryFrames != 0) return Do::nothing;
            ++off_tries_;
            return Do::get_off;
        }
        if (!bound_) {
            *this = SeatRide{};
            return Do::nothing;
        }
        // Never unbound while the Rider is not idle after a call of ours: the get-off above is waited for, a ride the
        // game keeps after our get-off calls keeps the cell.
        if (ride_tries_ > 0 && (!idle || riding_any)) {
            ++end_wait_frames_;
            return Do::nothing;
        }
        const bool rode = rode_;
        *this = SeatRide{};
        got_off_ = rode;
        return Do::unbind;
    }

    bool Bound() const { return bound_; }
    bool Rode() const { return rode_; }  // our Rider rode the host in this carry
    int RideTries() const { return ride_tries_; }
    int OffTries() const { return off_tries_; }
    int WaitFrames() const { return wait_frames_; }  // frames at state 1 with the host not ridden
    // The copy's delete or re-make waits for the unbind, but not for ever (a Rider that never goes idle).
    bool HoldsDelete() const { return bound_ && end_wait_frames_ < seat::kEndWaitFrames; }
    // Read after Frame(): this frame our Rider first rode the host / the ride that had held is over (the unbind).
    bool Mounted() const { return mounted_; }
    bool GotOff() const { return got_off_; }
    void Reset() { *this = SeatRide{}; }

private:
    bool bound_ = false, rode_ = false, ride_said_ = false, off_said_ = false, got_off_ = false, mounted_ = false;
    int ride_tries_ = 0, wait_frames_ = 0, off_tries_ = 0, off_frames_ = 0, end_wait_frames_ = 0;
};

// Our own game, as the lifted side sees it.
struct Local {
    std::uint8_t self = 0;
    bool event = false;     // our Link in an event, a load or a menu (PLAYER_STATUS away bits but dead)
    bool down = false;      // dead, life 0, out or watching (spectating): never lifted. Row 317: NOT a Link
                            // down but not out (`downed`): that one may be lifted and carried to safety
    bool downed = false;    // down but not out (row 317): lifted like any Link, struggles free too (row 312)
    bool lifting = false;   // our Link holds another player's copy (Lifter::Held)
    bool aged = false;      // our Link's age is read now, child or adult (PlayerReading::age); not read: no
    std::optional<Vec3> our_link;
    std::optional<std::int32_t> main_verb;  // row 419: our Link's own main action verb (Fall in the air); not read: none
    // carry-edge-0121: whether the carrier copy's own Lifter holds our real Link now (CoopPuppet::OurLinkLifterHeld);
    // not known (tests that do not model it): no check.
    std::optional<bool> lifter_holds;
    // Row 438 (player: "when i pick up someone it only picks up on my screen then drops them"): whether this game can
    // hold our real Link in a carrier's hands at all: a carrier is held only by its real Player copy here
    // (Director::ThirdHoldCall: LICHII_COOP_NATIVE_PLAYER on, CoopNativePlayerGame::On) or by the seat ride
    // (CarrySeat). With neither (the kit's default since native-off-0130) a yes was always freed kNoHoldUs later
    // (repro-lift-0130n-1 B 11096 -> 11156): our input off for nothing, the carrier's Link dropping the copy.
    // No: refused at once (not_sharing). Not known (tests that do not model it): no check.
    std::optional<bool> can_hold;
    // carry-form (owner 12-04: "the carry prompt should go away when you're a form"): our player is an enemy form
    // (CoopEnemyFormsGame::OurFormOn): never lifted (busy). A Heroes vs Villains spirit too (FormedForLift).
    bool formed = false;
    // warp-held-softlock: a map change of our game waits or runs (CoopTeleport::Leaving): no new lift (event).
    bool leaving = false;
    // fix-carry-hookshot-pull (design-carry-free-actions N6 b): our Link's hook state as the game's own query gives it
    // (hook_state::kTryGet), read only while carried with HookshotShoot as the main verb; not read: none.
    std::optional<std::int32_t> hook_state;
};

// Local::formed: our player is an enemy form from its start, or a Heroes vs Villains spirit (CoopHvSpiritGame::Active:
// our Link hidden, no-hit and flying with gravity 0; on the others' games their copy of him is parked as for a form,
// CoopPuppet::HideFormed). Neither is lifted nor lifts: a carrier's hold would fight the flight.
inline bool FormedForLift(bool form_started, bool hv_spirit) {
    return form_started || hv_spirit;
}

// Row 511 G1 (design-fix-511 E4): what this game has of ONE asking carrier, as the puppet director last saw it
// (CoopPuppet::CarrierHere): no live real Player of theirs (only a look donor, or none: bodies held, its create
// failed, not made yet), a real Player whose Lifter did not read, or a real Player with its Lifter (parked is fine).
enum class CarrierHere : std::uint8_t { none = 0, no_lifter = 1, ready = 2 };

// Row 511 G1: why our Link cannot be held in THIS carrier's hands here (none: it can). A yes is only given when the
// hold can happen: else the carrier saw a 2 s carry that was never taken, and the copy snapped back to the pick-up
// spot on our `freed` (tributoo log.3 67157-67292; velvet log.1 3802 bodies held, 4778-4931; husky log.2 6 of 6).
enum class HoldBlock : std::uint8_t {
    none,
    native_off,         // real Players off here (row 438): other players are puppets, nothing holds our Link
    bodies_held,        // no real Player of the carrier because the module holds player bodies (SetCreatesHeld)
    no_carrier,         // no live real Player of the carrier here (only a look donor, or none yet)
    carrier_no_lifter,  // its real Player's Lifter does not read
    no_liftable,        // our Link has no Liftable (a mod's Player_Child or Player_Adult pack without the LiftableRef)
    carrier_failed,     // the carrier's real Player (Link's or its character's) failed here: its puppet stands in for now
};

// The rule. `seat`: the carry seat ride is on (needs neither the Lifter nor the Liftable). `liftable` unset: not read
// yet (solo, tests): no check, as before.
// fix-carry-refused-custom-models-0144: `carrier_failed` (CoopPuppet::NativeFailWhy has words for the carrier): with no
// real Player of the carrier here, the refusal says that one failed (and the log why), not 'no real Player'.
inline HoldBlock CanHold(bool native_on, CarrierHere carrier, bool bodies_held, std::optional<bool> liftable,
                         bool seat, bool carrier_failed = false) {
    if (seat) return HoldBlock::none;
    if (!native_on) return HoldBlock::native_off;
    if (carrier == CarrierHere::none) {
        if (bodies_held) return HoldBlock::bodies_held;
        return carrier_failed ? HoldBlock::carrier_failed : HoldBlock::no_carrier;
    }
    if (carrier == CarrierHere::no_lifter) return HoldBlock::carrier_no_lifter;
    if (liftable.has_value() && !*liftable) return HoldBlock::no_liftable;
    return HoldBlock::none;
}

inline const char* HoldBlockText(HoldBlock b) {
    switch (b) {
    case HoldBlock::none: return "can be held";
    case HoldBlock::native_off:
        return "other players are puppets here (real Players off: LICHII_COOP_NATIVE_PLAYER) and the carry seat is off";
    case HoldBlock::bodies_held: return "our game holds player bodies (restart the game)";
    case HoldBlock::no_carrier: return "our game has no real Player of the carrier";
    case HoldBlock::carrier_no_lifter: return "the carrier's real Player here has no Lifter read";
    case HoldBlock::no_liftable: return "our Link has no Liftable (a mod's Player_Child or Player_Adult pack)";
    case HoldBlock::carrier_failed:
        return "the carrier's real Player failed in our game, so its puppet stands in (tried again at our next zone load)";
    }
    return "?";
}

// carry-edge-0121: held (not thrown), our real Link must be in the carrier copy's hands: nothing of ours moves it
// (row 419), so a hold the carrier copy's Lifter never took (no real Player copy of the carrier here, its Lifter not
// read, the link gate failed, kLiftTries refused) or lost (that copy hit on our game: the game's own drop, deleted
// or parked) would leave our Link standing with its input off. No hold this long since the yes or since it was last
// held: freed (the carrier is told, as any freed).
inline constexpr std::uint64_t kNoHoldUs = 2'000'000;

// The lifted player's side: our game decides.
class Victim {
public:
    // Row 419 (owner: "The player should literally be lifted and thrown"): nothing here moves our Link. The carrier's
    // real Player copy holds it with its own Lifter (CoopPuppet::SetOurCarry), and throws it by the game's own throw.
    struct Step {
        bool input_off = false;                    // our Link's own input check answers "off"
        std::optional<proto::LiftAnswer> freed;    // the lift ended here: tell the lifter
        bool struggled = false;                    // freed by the player's own struggle
        bool not_held = false;                     // carry-edge-0121: freed, the carrier copy's Lifter did not hold us
        bool let_go = false;                       // warp-held-softlock: freed for our own map change (LetGo)
        bool hooked = false;                       // fix-carry-hookshot-pull: freed, our hookshot bit (HookPulls)
        // Thrown, `flying` every frame of the flight (the game's own throw flies our Link); `released` the frame the
        // game's own fall ended (our Link's main verb went Fall, then something else: it landed), or kThrownMaxUs.
        bool flying = false;
        bool released = false;
        // throw-fable-2: flying and out of the carrier's hands: our Link's BUTTONS reach it again (the game's own
        // jump attack out of Fall); the sticks stay off with `input_off` (the throw is not steered).
        bool buttons = false;
        bool attacking = false;  // flying in the game's own JumpAttack (its landing ends the flight)
        // interactions-smooth P3 (design N3): the first frame of this lift the carrier copy's Lifter holds our Link:
        // the time since our yes (the ask's arrival). Said once a lift.
        std::optional<std::uint64_t> held_after_us;
    };

    // A LIFT_ASK; `lifter_at` is the lifter's Link as presence has it in our place, either era (unset: not known, or
    // another place: refused too_far).
    proto::LiftAnswer Ask(const proto::LiftAsk& m, const Local& local, const std::optional<Vec3>& lifter_at,
                          std::uint64_t now_us) {
        proto::LiftAnswer a{proto::kPlayerSelf, m.player_number, proto::LiftRefusal::none, m.lift};
        if (m.lifted != local.self || m.player_number == local.self || m.player_number == 0) {
            a.refusal = proto::LiftRefusal::busy;  // not for us (the server names us; kept for safety)
        } else if (local.formed) {
            a.refusal = proto::LiftRefusal::busy;  // carry-form: our player is an enemy form (owner 12-04)
        } else if (!local.aged) {
            a.refusal = proto::LiftRefusal::not_young;  // our age not read (any age is lifted: owner 2026-12-14)
        } else if (local.can_hold.has_value() && !*local.can_hold) {
            a.refusal = proto::LiftRefusal::not_sharing;  // row 438: nothing here can hold our Link
        } else if (by_ != 0 && by_ != m.player_number && !thrown_) {
            a.refusal = proto::LiftRefusal::busy;  // in another player's hands (thrown: out of them, may be caught)
        } else if (by_ == 0 && free_us_ != 0 && now_us >= free_us_ && now_us - free_us_ < kFreeGraceUs) {
            a.refusal = proto::LiftRefusal::busy;  // just struggled (or hooked) free: not caught again at once
        } else if (local.lifting) {
            a.refusal = proto::LiftRefusal::busy;
        } else if (local.down) {
            a.refusal = proto::LiftRefusal::down;
        } else if (local.event || local.leaving || !local.our_link) {
            a.refusal = proto::LiftRefusal::event;
        } else if (!lifter_at || Distance(*lifter_at, *local.our_link) > kFarM) {
            a.refusal = proto::LiftRefusal::too_far;
        }
        if (a.refusal == proto::LiftRefusal::none) {
            by_ = m.player_number;
            lift_ = m.lift;
            place_us_ = now_us;
            hold_us_ = now_us;
            ask_us_ = now_us;      // interactions-smooth P3: the ask -> hold time (Step::held_after_us)
            held_said_ = false;
            landed_ = false;
            let_go_ = false;
            meter_ = 0.0f;
            meter_us_ = now_us;
            // carry-walk-fable (owner rc0130 3d547c248: "Carrying doesnt work if you drop someone and try to pick them
            // up again immediately"; B 17789 -> 17877 -> 18064: lift 4 thrown, never seen landed, lift 5 answered yes
            // while still `thrown_`, so Frame stayed in the old flight: OurCarry thrown, the carrier's Lifter never
            // asked to take our Link, and kThrownMaxUs ended lift 5 with no answer). A yes starts a NEW lift: held,
            // nothing of the lift before it (its throw, its fall, its velocity) is left.
            thrown_ = false;
            fell_ = false;
            ResetLanding();
            thrown_us_ = 0;
            held_last_ = true;
            held_at_throw_ = true;
            got_off_ = false;
            out_us_ = 0;
            throw_velocity_ = Vec3{};
            throw_from_.reset();
        }
        return a;
    }

    // A LIFT_PLACE: only the lifter's, only while lifted.
    void Place(const proto::LiftPlace& m, std::uint64_t now_us) {
        if (by_ == 0 || m.player_number != by_ || m.lifted == 0) return;
        if (!SameLift(m.lift, lift_)) return;  // lift-model: a place of an older lift (its late 'landed')
        // lift-throw-0131-2: thrown, our own game flies our Link: no place is put on it any more (the carrier sends
        // none; a late one is not taken).
        if (thrown_) return;
        if (m.phase == proto::LiftPhase::flying && m.velocity) {
            // Row 419: the carrier threw (a throw's place carries the velocity field as the mark; its value names only
            // the heading, ThrowVector: the carrier's facing x kMarkSpeed, interactions-smooth P1): the carrier copy's
            // Lifter throws our Link by the game's own throw. A repeat of the mark returns above (thrown_). A flying
            // place without it is a set-down on its way to its landed place: still held until then.
            thrown_ = true;
            fell_ = false;
            ResetLanding();
            thrown_us_ = now_us;
            held_at_throw_ = held_last_;
            throw_velocity_ = *m.velocity;  // the mark's velocity: its heading only (ThrowVector)
            throw_from_ = m.position;       // interactions-smooth P5: the carrier's hands at its let-go
            return;
        }
        place_us_ = now_us;
        landed_ = m.phase == proto::LiftPhase::landed;
    }

    // The new presses and pushes our player made since the last call (while lifted: else nothing).
    void Struggle(int presses, std::uint64_t now_us) {
        if (by_ == 0 || landed_ || thrown_) return;
        if (now_us > meter_us_) {
            meter_ -= kStruggleDrainPerS * static_cast<float>(now_us - meter_us_) / 1e6f;
        }
        meter_us_ = std::max(meter_us_, now_us);
        meter_ = std::max(0.0f, meter_ + static_cast<float>(std::max(presses, 0)));
    }
    float Meter() const { return meter_; }

    // warp-held-softlock: a map change of ours waits: held in the hands, the next Frame frees us (the lifter is told).
    // Never needed thrown (the landing ends it) or with no lift.
    void LetGo() { let_go_ = Carried(); }

    Step Frame(const Local& local, std::uint64_t now_us) {
        Step s;
        if (by_ == 0) return s;
        if (landed_) {
            End();  // set down: the carrier copy's Lifter let go (the game's drop); our Link is its own
            return s;
        }
        if (thrown_) {
            // Row 419: the game's own throw flies our Link. It ends on the game's own landing: our Link's main verb
            // was Fall and is now another (Land, Wait, Swim, ...). A down, an event, age not read or kThrownMaxUs (a guard
            // only) end it where it is. No answer either way (the carrier let go already).
            if (now_us - thrown_us_ >= kThrownMaxUs || !local.aged || local.down || local.event || !local.our_link) {
                End();
                return s;
            }
            // carry-hold-rc13 (row 430): the carrier copy's Lifter did not hold our Link when the throw came (the
            // game's own throw needs the hold: Director::ThirdHoldCall), so nothing flies it: our Link is its own at
            // once (rc13 B 7300 -> 7484: input off 4 s for a throw that never happened here, and the next lift
            // refused as busy meanwhile). No answer (the carrier let go already).
            if (!held_at_throw_) {
                s.not_held = true;
                End();
                return s;
            }
            s.flying = true;
            // throw-fable-2: the game's own jump attack out of the fall is still the flight (in the air until its
            // own landing: Land, Wait, Swim, Slide by the JumpAttack scheduler).
            s.attacking = local.main_verb && *local.main_verb == verb::kJumpAttack;
            if (local.main_verb && (*local.main_verb == verb::kFall || s.attacking)) {
                fell_ = true;
                off_fall_us_ = 0;
            } else if (fell_ && local.main_verb) {
                if (LandedNow(now_us)) {
                    s.released = true;  // landed by the game's own fall (row 460: its thrown state over, or held)
                    End();
                    return s;
                }
            } else if (!fell_ && got_off_ && now_us - thrown_us_ >= kThrownNoFallUs) {
                // carry-fable S2: off the seat (the game's get-off put our Link on a safe spot) and never in Fall:
                // it stands already; no kThrownMaxUs wait with its input off.
                s.released = true;
                End();
                return s;
            }
            // carry-walk-fable (owner rc0130 3d547c248, B 17796 -> 18064: lift 4's throw let our Link down where it
            // stood, its animation 'Land' at once and its main verb never Fall, so its input stayed off for
            // kThrownMaxUs = 4 s): out of the carrier's hands (read: no), its verb read and never Fall or JumpAttack
            // for kThrownNoFallUs since it left them: it stands already, its own at once.
            const bool out = local.lifter_holds.has_value() && !*local.lifter_holds;
            if (!out) {
                out_us_ = 0;
            } else if (out_us_ == 0) {
                out_us_ = now_us == 0 ? 1 : now_us;
            }
            if (!fell_ && out && local.main_verb && now_us - out_us_ >= kThrownNoFallUs) {
                s.released = true;
                End();
                return s;
            }
            s.input_off = true;  // as in the hands: the throw is not steered
            s.buttons = local.lifter_holds.has_value() && !*local.lifter_holds;  // out of the hands (known only)
            return s;
        }
        held_last_ = local.lifter_holds.value_or(true);
        if (held_last_) hold_us_ = now_us;
        if (!held_said_ && local.lifter_holds.value_or(false)) {
            held_said_ = true;  // interactions-smooth P3 (N3): known held, once a lift
            s.held_after_us = now_us >= ask_us_ ? now_us - ask_us_ : 0;
        }
        proto::LiftRefusal why = proto::LiftRefusal::none;
        if (!local.aged) {
            why = proto::LiftRefusal::not_young;  // our age not read while lifted: free, our Link falls by its own
        } else if (local.down || local.event || !local.our_link) {
            why = proto::LiftRefusal::freed;
        } else if (now_us - place_us_ >= kPlaceWaitUs) {
            why = proto::LiftRefusal::freed;
        } else if (now_us > hold_us_ && now_us - hold_us_ >= kNoHoldUs) {
            why = proto::LiftRefusal::freed;  // carry-edge-0121: the carrier copy's Lifter does not hold our Link
            s.not_held = true;
        } else if (meter_ >= kStruggleFull) {
            why = proto::LiftRefusal::freed;  // struggled free
            s.struggled = true;
            free_us_ = now_us;
        } else if (let_go_) {
            why = proto::LiftRefusal::freed;
            s.let_go = true;
        } else if (HookPulls(local.main_verb, local.hook_state)) {
            // fix-carry-hookshot-pull: our hookshot bit a target; the game pulls our Link to it (inside HookshotShoot).
            // Freed as a struggle (the carrier is told, the same regrab guard), so the pull is not held in the hands.
            why = proto::LiftRefusal::freed;
            s.hooked = true;
            free_us_ = now_us;
        }
        if (why != proto::LiftRefusal::none) {
            s.freed = proto::LiftAnswer{proto::kPlayerSelf, by_, why, lift_};
            End();
            return s;
        }
        s.input_off = true;
        return s;
    }

    std::uint8_t By() const { return by_; }
    std::uint16_t Lift() const { return by_ == 0 ? 0 : lift_; }
    // Lifted now (asked yes, not ended), not thrown (in the hands: HeldFree's "carried").
    bool Carried() const { return by_ != 0 && !thrown_; }
    // lift-throw-0131-2: thrown, flying now.
    bool Thrown() const { return by_ != 0 && thrown_; }
    // carry-fable S3: the velocity of the throw (the carrier game's measure), while thrown.
    std::optional<Vec3> ThrowVelocity() const { return Thrown() ? std::optional<Vec3>(throw_velocity_) : std::nullopt; }
    // interactions-smooth P5: where the carrier's game let go of its copy of us (the mark's place), while thrown.
    std::optional<Vec3> ThrowFrom() const { return Thrown() ? throw_from_ : std::nullopt; }
    // carry-fable S2: the director's word that our Link is off the seat after a throw (CoopPuppet::OurLinkGotOff).
    void SetGotOff(bool off) { got_off_ = off && by_ != 0 && thrown_; }
    // Row 460: the director's read of our thrown Link's Liftable state (CoopPuppet::OurLinkThrownState).
    void SetThrownState(ThrownState state) { thrown_state_ = by_ != 0 && thrown_ ? state : ThrownState::unseen; }
    void Reset() { *this = Victim{}; }

private:
    void End() {
        by_ = 0;
        landed_ = false;
        let_go_ = false;
        meter_ = 0.0f;
        thrown_ = false;
        fell_ = false;
        ResetLanding();
        held_last_ = true;
        held_at_throw_ = true;
        got_off_ = false;
        out_us_ = 0;
        throw_velocity_ = Vec3{};
        throw_from_.reset();
    }
    void ResetLanding() {
        thrown_state_ = ThrownState::unseen;
        off_fall_us_ = 0;
    }
    // Row 460: the verb is off Fall now; whether it is the landing (not the throw's first-frame Land blip).
    bool LandedNow(std::uint64_t now_us) {
        if (off_fall_us_ == 0) off_fall_us_ = now_us == 0 ? 1 : now_us;
        return thrown_state_ == ThrownState::over || now_us - off_fall_us_ >= kLandHoldUs;
    }

    std::uint8_t by_ = 0;
    std::uint16_t lift_ = 0;  // lift-model: the number of the lift we took
    std::uint64_t place_us_ = 0;
    std::uint64_t hold_us_ = 0;    // carry-edge-0121: the yes, or the last frame the carrier copy's Lifter held us
    std::uint64_t ask_us_ = 0;     // interactions-smooth P3: this lift's yes
    bool held_said_ = true;        // interactions-smooth P3: Step::held_after_us given in this lift
    bool landed_ = false;
    bool let_go_ = false;          // warp-held-softlock: LetGo
    float meter_ = 0.0f;           // the struggle (Struggle)
    std::uint64_t meter_us_ = 0;
    std::uint64_t free_us_ = 0;    // when our Link last struggled free (0 never)
    bool thrown_ = false;          // row 419: thrown (Place flying); the game's own throw flies our Link
    bool fell_ = false;            // row 419: our Link's main verb was Fall since the throw
    ThrownState thrown_state_ = ThrownState::unseen;  // row 460: the game's own thrown state (SetThrownState)
    std::uint64_t off_fall_us_ = 0;  // row 460: after Fall, since when the verb is off Fall (0: not)
    std::uint64_t thrown_us_ = 0;
    // carry-hold-rc13: whether the carrier copy's Lifter held our Link on the last held frame (not known: yes), and
    // so when the throw came.
    bool held_last_ = true;
    bool held_at_throw_ = true;
    bool got_off_ = false;         // carry-fable S2: off the seat since the throw (SetGotOff)
    std::uint64_t out_us_ = 0;     // carry-walk-fable: thrown, since when out of the carrier's hands (0: not, not known)
    Vec3 throw_velocity_{};        // carry-fable S3: the throw's measured velocity (Place)
    std::optional<Vec3> throw_from_;  // interactions-smooth P5: the mark's place (Place)
};

// lift-model-b (third games): a game that neither lifts nor is lifted sees another pair's lift by the server's
// copies of its places and its end (server on_lift). Per lifted player: who holds them, since the first held place,
// until the lift ends: a landed place, an answer that ends it (freed or any refusal), no place for kPlaceWaitUs, either
// player gone or its age not known now (Forget), our own Link in it (that game's Lifter/Victim decide), the scene
// changed or the connection reset (Reset). A newer lift number replaces an older one; an older one's late place is
// ignored (SameLift).
class Watcher {
public:
    struct Carry {
        std::uint8_t lifter = 0;
        std::uint8_t lifted = 0;
        std::uint16_t lift = 0;
        proto::LiftPhase phase = proto::LiftPhase::held;
        Vec3 at{};
        std::uint64_t place_us = 0;
    };

    // A LIFT_PLACE copy (player_number: the lifter, written in by the server). `self`: our own number.
    void Place(const proto::LiftPlace& m, std::uint8_t self, std::uint64_t now_us) {
        const std::uint8_t lifter = m.player_number, lifted = m.lifted;
        if (lifter == 0 || lifted == 0 || lifter == lifted || lifter == self || lifted == self) return;
        Carry* c = Find(lifted);
        if (m.phase == proto::LiftPhase::landed) {
            if (c != nullptr && c->lifter == lifter && SameLift(m.lift, c->lift)) Erase(lifted);
            return;
        }
        if (c != nullptr && c->lifter == lifter && !SameLift(m.lift, c->lift) && Older(m.lift, c->lift)) return;
        if (c == nullptr) {
            if (m.phase != proto::LiftPhase::held) return;  // a lift is seen from its first held place
            // One lift per player: a lifter is never lifted, a lifted player never lifts (Victim/Lifter rules).
            // rc17r RED (gcc 15 -O3 -Werror=stringop-overflow, Build 46569187628): an erase by index in a loop, then
            // push_back, was inlined with bounds gcc could not see; one std::erase_if, then the push.
            std::erase_if(carries_, [&](const Carry& k) {
                return k.lifted == lifter || k.lifter == lifted || k.lifter == lifter;
            });
            carries_.push_back(Carry{});
            c = &carries_.back();
        }
        c->lifter = lifter;
        c->lifted = lifted;
        c->lift = m.lift;
        c->phase = m.phase;
        c->at = m.position;
        c->place_us = now_us;
    }

    // A LIFT_ANSWER copy (player_number: the lifted, lifter: the lifter): any refusal ends that lift.
    void Answer(const proto::LiftAnswer& m) {
        if (m.refusal == proto::LiftRefusal::none) return;
        const Carry* c = Find(m.player_number);
        if (c != nullptr && c->lifter == m.lifter && SameLift(m.lift, c->lift)) Erase(m.player_number);
    }

    // Each frame: a lift with no place for kPlaceWaitUs ended (the lifter's game stopped sending: it let go, left,
    // or lost the connection).
    void Frame(std::uint64_t now_us) {
        std::erase_if(carries_, [&](const Carry& k) {
            return now_us > k.place_us && now_us - k.place_us >= kPlaceWaitUs;
        });
    }

    // A player left, changed scene, or its age is not known now: every lift they are in ends.
    void Forget(std::uint8_t player) {
        std::erase_if(carries_, [&](const Carry& k) { return k.lifter == player || k.lifted == player; });
    }

    const std::vector<Carry>& Carries() const { return carries_; }
    // Who holds `lifted` (0: nobody we see).
    std::uint8_t HolderOf(std::uint8_t lifted) const {
        for (const auto& c : carries_) {
            if (c.lifted == lifted) return c.lifter;
        }
        return 0;
    }
    void Reset() { carries_.clear(); }

private:
    // Lift numbers wrap (u16); a number 1..0x7fff behind ours is older. 0 (not numbered) is never older.
    static bool Older(std::uint16_t a, std::uint16_t b) {
        return a != 0 && b != 0 && static_cast<std::uint16_t>(b - a) != 0 && static_cast<std::uint16_t>(b - a) < 0x8000;
    }
    Carry* Find(std::uint8_t lifted) {
        for (auto& c : carries_) {
            if (c.lifted == lifted) return &c;
        }
        return nullptr;
    }
    // (one carry per lifted player: Place keeps it so)
    void Erase(std::uint8_t lifted) {
        std::erase_if(carries_, [&](const Carry& k) { return k.lifted == lifted; });
    }
    std::vector<Carry> carries_;
};

// interactions-smooth P2 (design-interactions-smooth r3; owner 2026-12-07: "all multiplayer interactions need to be
// smoother"): the lifter's game sends its set-down's LANDED place on the frame it lets go, so the place reaches us
// after the latency L while our copy of the lifter is drawn D (CoopShowDelay::Us, the shown pose's age) behind its
// game, L < D: taken at once, our Link (or a third game's copy of the lifted) left the copy's hands D - L before the
// copy shows the let-go, a small drop from hand height mid-lowering. One pending landed per lifter, held until the
// copy SHOWS the let-go. Two clock domains, kept apart: the mark and the shown time are SERVER time (mark: the server
// time of the lifter's newest buffered sample when the landed came, the let-go frame +-1; shown: server now - D, the
// time Collect draws the copy at); the cap is STEADY time (arrival + D, D clamped to kMaxShowUs, the presence
// show-delay cap), for no samples or stopped samples. Due at whichever comes first. A landed whose let-go is already
// shown (the late rest landed) is due at once: one rule. Fallback: every place due at once (the r2 behaviour).
class ShownLetGo {
public:
    // coop/presence ShowDelay::kMaxUs: D is the shown pose's age, which grows when the lifter's samples stall.
    static constexpr std::uint64_t kMaxShowUs = 600'000;
    static_assert(kMaxShowUs < kPlaceWaitUs, "a held landed must be due before the lift ends for want of a place");

    struct Due {
        proto::LiftPlace place;
        std::uint64_t held_us = 0;  // steady time it waited
        bool by_mark = false;       // the copy showed the let-go (false: the cap)
    };

    // A landed place of this lifter arrived (steady now_us); a newer one replaces the pending one.
    void Hold(const proto::LiftPlace& place, std::optional<std::uint64_t> mark_server_us, std::uint64_t now_us,
              std::uint64_t show_delay_us) {
        place_ = place;
        mark_us_ = mark_server_us;
        at_us_ = now_us;
        cap_us_ = now_us + (std::min)(show_delay_us, kMaxShowUs);
    }

    // Each frame: the held place once the copy shows the let-go (shown_server_us: server now - D; none: not known)
    // or the cap passed (now_us: steady). It is handed out once.
    std::optional<Due> Take(std::optional<std::uint64_t> shown_server_us, std::uint64_t now_us) {
        if (!place_) return std::nullopt;
        const bool by_mark = mark_us_ && shown_server_us && *shown_server_us >= *mark_us_;
        if (!by_mark && now_us < cap_us_) return std::nullopt;
        Due d{*place_, now_us > at_us_ ? now_us - at_us_ : 0, by_mark};
        Clear();
        return d;
    }

    bool Pending() const { return place_.has_value(); }
    void Clear() {
        place_.reset();
        mark_us_.reset();
        at_us_ = cap_us_ = 0;
    }

private:
    std::optional<proto::LiftPlace> place_;
    std::optional<std::uint64_t> mark_us_;
    std::uint64_t at_us_ = 0;
    std::uint64_t cap_us_ = 0;
};

// lift-anim-0131 (owner 2026-12-01: "get the native hold animation in too ... built like how the game holds Ruto").
// How a lift is SHOWN on our screen, from what this game knows of every lift in it:
// - `carried`, bit n: player n is carried now (held or thrown, until landed): its copy plays the AS command its
//   samples name (design-carry-free-actions P3: what the carried Link really plays; an older build's Eaten), never
//   its bones. Cause (owner-final2, rc 6ed24e5e6): the full-body pose copy (coop_pose) wins over the AS commands,
//   and the carried player's own Link, put on the lifter's places, plays Fall / Slide ('carried: our own Link plays
//   ...'), so every copy of him flailed in those bones and the carried pose was never played. Our own copy held by
//   our Lifter (`we_hold`, holding or flying) and every lift a third game watches (`watched`) are carried.
// - `our_carrier`: the player carrying our Link (`carried_by`, Victim::By). Their copy is shown by their look donor
//   (a puppet), which takes their bones: the game's own Ruto carry their Link plays on their screen (Lift_Up_Ruto,
//   Pose_Ruto / _Run, Lift_Put_Ruto, Lift_Throw_Ruto). Their real Player copy takes no bones (Director::PoseFrame
//   skips native slots) and runs its own AI on their pad, which holds nothing here: it walked arms down.
struct LiftShown {
    std::uint32_t carried = 0;
    std::uint8_t our_carrier = 0;
    bool operator==(const LiftShown&) const = default;
};
inline LiftShown ShownOfLifts(std::uint8_t we_hold, std::uint8_t carried_by,
                              const std::vector<Watcher::Carry>& watched) {
    LiftShown out;
    const auto mark = [&out](std::uint8_t n) {
        if (n != 0 && n < 32) out.carried |= 1u << n;
    };
    mark(we_hold);
    for (const auto& c : watched) mark(c.lifted);
    out.our_carrier = carried_by;
    return out;
}

// History (row 419 removed this: no gravity 0, no puts; carried_gravity below is kept only for row 385's held
// copies' call checks). lift-hold-0131 (owner 2026-12-01, final rc 6ed24e5e6: "they don't stay in hand, they fall through you and teleport
// back to your hand"; "just have it built like how the game holds Ruto"). The carried game's log (owner-final2 A,
// lift 1-4) shows our own Link playing Fall / Slide / Fall ... Land through every carry: each LIFT_PLACE puts our Link
// in the carrier's hands with the game's setter (PlaceOurLink, the Mover), and between two places its own character
// controller pulls it down. A Liftable the game carries (Ruto) does not fall: the Lifter holds it and nothing pulls it
// out of the hands. Our Link is a Player, not a Liftable, so the hold is the same in effect: while a lift places our
// Link (held, and flying until the landed place: Victim keeps our input off exactly then), its character
// controller's gravity scale is 0, given through the game's own call (the controller's vtable slot 0x1f0, the call
// the director already gives the parked real Player copies: Director::NativeGravity, proven in game, owner-final2 B
// 'real Player gravity scale 0 (parked)'); renewed each frame while lifted (the game may set its own), 1 again once
// the lift ends by any way (landed, freed, struggled, an event, the places stopped, disconnect: all end input-off),
// so our Link falls and lands by its own controller only then. Chain (coop_move_probe.h, CoopMoveProbe::addr):
// [[[[[actor+0x270]+0x50]+0x20]+0x10]+8] = the controller; vtable slot 0x1f0 = SetGravityScale(cct, s0).
namespace carried_gravity {
inline constexpr std::array<std::uint64_t, 5> kChain{0x270, 0x50, 0x20, 0x10, 8};  // actor -> character controller
inline constexpr std::uint64_t kSlotSetGravityScale = 0x1f0;
// Main's text end and data range (CoopPuppet::addr kMainTextEnd / kMainDataStart / kMainEnd): only a vtable in main's
// data and a function in main's text is called.
inline constexpr std::uint64_t kMainTextEnd = 0x3c47000;
inline constexpr std::uint64_t kMainDataStart = 0x484d000;
inline constexpr std::uint64_t kMainEnd = 0x4ea0000;
}  // namespace carried_gravity


// carry-held-grav (Coordinator #233 fallback (b), owner rc14 13994a4a1: the held player's game takes our Link, then
// drops it ~3 frames later, B 6495 -> 6512 'released' -> 6513 'Fall', with nothing of ours moving either player):
// while the carrier copy's Lifter HOLDS our real Link (and only then: never thrown, never before the take), our Link's
// character controller's gravity scale is 0 through the game's own SetGravityScale (carried_gravity, the call
// lift-hold-0131 gave and the director gives parked real Players: NativeGravity), renewed each frame; 1 again the
// frame the hold ends by any way, so the game's throw and every drop fall by its own controller. Its stick and buttons
// are already off while held (OurInputOff: hookshot's real pad read, coop_hookshot.cpp).
// - Only a DIFFERENT non-zero actor (a load, a scene) starts again at the game's own 1; our Link not read (0) keeps
//   what was given to the actor we know, so a hold that ends in that gap still puts 1 back.
// - The scale the game holds is the one last GIVEN: a call not made is asked again next frame.
inline bool HeldGravityWanted(bool carried, bool lifter_holds) { return carried && lifter_holds; }
// Row 461 (owner: "When I first lifted the other player the player voided out."; design-fix-460-461 section 3): a Link
// in another player's hands is not falling, so its own PreAbyss (the void-out reaction) is not taken while held.
// Only that verb: Fall / Land / Swim keep running (the throw's first frames and `fell_` depend on them). Out of the
// hands (thrown, set down, dropped) the game's PreAbyss runs as before.
inline bool HeldSkipsVerb(bool held_in_hands, std::int32_t main_verb) {
    return held_in_hands && main_verb == verb::kPreAbyss;
}

// design-carry-free-actions P1: free actions in the hands. While the carrier's Lifter holds our Link (HeldFree), our
// Link's own main-slot move/air asks on the action-verb wrap (coop_hookshot.cpp, wrap 5) become the game's own Wait, so
// the held Link stays in Wait, whose own children start every item, attack and the shield (Player.scheduler.wait:
// BasicAttack, RangedAttack, UseItem, Crouch, HookshotShoot, PlayMusic, ...). The game's Fall scheduler has no item
// child, which is why a held Link (gravity 0, main verb Fall) could use nothing. The pad site lets the buttons and the
// camera stick through and zeroes only the move stick; the struggle reads the move stick's four directions only.
// kHeldMoveVerbs (design section 3.1): each moves Link, grabs a ledge/wall, rides, or is an air/slope/water state.
inline constexpr std::array<std::int32_t, 28> kHeldMoveVerbs{
    1,                   // Walk
    4, 8, 10, 13,        // Run, SideStep, BackFlip, Jump (SideStep/BackFlip/Jump are A while targeting)
    18,                  // WaterDive (-> Wait: the Lifter keeps us out of the water)
    24, 28,              // Ride, GetOff
    25, 29, 68, 70, 71,  // CliffHold, CliffHoldJump, Clamber, Climb, ClimbLadder
    32,                  // Land (-> Wait: the grounded state we want; Land only replays a landing)
    33, 34, 35, 36, 82,  // Fall, SlippingDown, Slide, SlideLand, AnimalGlide (held: gravity 0 at the hold point)
    84,                  // Swim (-> Wait)
    66,                  // LockOnMove (taken under LockOnWait 65 / Wait 40: the lock-on stays, never walks)
    99, 105, 114, 118,   // Rolling, OpenDoor, JumpAttack, DodgeAttack (thrown: HeldFree is false, JumpAttack passes)
    175, 234, 253,       // GrabPushPull, Crawl, StepOn
};
inline constexpr bool HeldMoveVerb(std::int32_t v) {
    for (const std::int32_t m : kHeldMoveVerbs) {
        if (m == v) return true;
    }
    return false;
}
enum class HeldAsk : std::uint8_t {
    pass,     // not a move verb: the game's own ask goes on (items, attacks, shield, Wait, throw/put, damage, ...)
    taken,    // a move verb while the main verb is already Wait (LockOnMove: also LockOnWait): answered as taken
    to_wait,  // a move verb otherwise: the request is rewritten in place to Wait (RequestToWait) and let through
};
// asked: the main-slot request's verb; main_now: our Link's main-slot verb before it (ActionVerbAt(bsa, 0)).
inline constexpr HeldAsk HeldVerb(std::int32_t asked, std::int32_t main_now) {
    if (!HeldMoveVerb(asked)) return HeldAsk::pass;
    if (main_now == verb::kWait) return HeldAsk::taken;
    if (asked == verb::kLockOnMove && main_now == verb::kLockOnWait) return HeldAsk::taken;
    return HeldAsk::to_wait;
}
// The action request's words the rewrite touches (CoopBossNative::addr; coop_hookshot.cpp static_asserts they agree).
namespace held_request {
inline constexpr std::size_t kSize = 0x60;
inline constexpr std::size_t kPlaces = 0x00;   // 3 x Vec3; the first float NaN: no place
inline constexpr std::size_t kHasPlug = 0x40;  // byte 1: the plug pointer at 0x38 names the places
inline constexpr std::size_t kVerb = 0x4c;     // s32
inline constexpr std::size_t kFlags = 0x50;    // u16
inline constexpr std::uint16_t kStartOver = 0x100;
}  // namespace held_request
// The request rewritten to the game's own Wait: verb 40, no plug, no start-over, no place (the rest as the game made it:
// slot, kinds, asking node).
template <std::size_t N>
inline void RequestToWait(std::array<std::uint8_t, N>& r) {
    static_assert(N >= held_request::kSize);
    namespace q = held_request;
    const std::int32_t wait = verb::kWait;
    std::memcpy(r.data() + q::kVerb, &wait, sizeof wait);
    r[q::kHasPlug] = 0;
    std::uint16_t flags = 0;
    std::memcpy(&flags, r.data() + q::kFlags, sizeof flags);
    flags = static_cast<std::uint16_t>(flags & ~q::kStartOver);
    std::memcpy(r.data() + q::kFlags, &flags, sizeof flags);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(r.data() + q::kPlaces, &nan, sizeof nan);
}
// HeldFree's rule (CoopLiftPlayerGame::HeldFree, plus the hookshot sites' menu term): held in the hands (input off by
// the lift, carried, not thrown/flying, the buttons not handed back for a throw's jump attack), not down, and no game
// menu over a running world (that menu still zeroes everything: CoopPauseWorld::OurInputOff). Always on: the kill
// switch LICHII_COOP_CARRY_FREE=0 of P1-P2 is removed (design-carry-free-actions P3).
inline constexpr bool HeldFreeRule(bool input_off, bool flight_buttons, bool carried, bool flying, bool down,
                                   bool menu_off) {
    return input_off && !flight_buttons && carried && !flying && !down && !menu_off;
}
// The first-person aim fallback (design N5; LICHII_COOP_CARRY_FREE_AIMSTICK=1, off by default): the move stick passes
// while our Link aims (RangedAttack 121, HookshotShoot 5). Its place stays pinned (Lifter + gravity 0, moves denied).
inline constexpr bool AimStickPass(bool aimstick_on, bool held_free, std::int32_t main_now) {
    return aimstick_on && held_free && (main_now == verb::kRangedAttack || main_now == verb::kHookshotShoot);
}
// What the pad site zeroes for our Link while its input is off (true = zeroed).
struct HeldPad {
    bool buttons = true;
    bool move_stick = true;    // s0/s1
    bool camera_stick = true;  // s12/s11
    bool operator==(const HeldPad&) const = default;
};
inline constexpr HeldPad PadWhileOff(bool menu_off, bool flight_buttons, bool held_free, bool aim_pass) {
    if (menu_off) return HeldPad{true, true, true};  // a game menu over a running world: the pad works the menu
    if (held_free) return HeldPad{false, !aim_pass, false};
    // throw-fable-2: thrown and out of the hands, the buttons reach it (the game's own jump attack out of Fall)
    return HeldPad{!flight_buttons, true, true};
}
// fix-quickswitch-camera-0144: what the pad site zeroes for our Link: PadWhileOff's answer while its input is off
// (`ours_off`), nothing otherwise; the camera stick also while a game screen reads that stick for itself
// (`camera_off`: CoopPauseWorld::CameraInputOff, the R item choice), so the camera does not turn with its cursor.
inline constexpr HeldPad PadSiteOff(bool ours_off, HeldPad while_off, bool camera_off) {
    HeldPad p = ours_off ? while_off : HeldPad{false, false, false};
    p.camera_stick = p.camera_stick || camera_off;
    return p;
}
// Break free (Victim::Struggle): the pad bits that count as struggle presses (hos_coop_pad's bits, coop_pause_tab.h:
// A 0, B 1, X 2, Y 3, stick left 16, up 17, right 18, down 19; coop_hookshot.cpp static_asserts them). Held free: the
// move stick only (the buttons are the items now), and none while the stick aims (review B1): the aim fallback, or
// "Aim with the left stick" swapping it (design-n64-aim-stick-0152; the caller ors CoopAimStick::OurSwapActive in).
inline constexpr std::uint64_t kStruggleFaceBits = 0xfull;
inline constexpr std::uint64_t kStruggleStickBits = 0xfull << 16;
inline constexpr std::uint64_t StruggleMask(bool held_free, bool aim_pass) {
    if (!held_free) return kStruggleFaceBits | kStruggleStickBits;
    return aim_pass ? 0 : kStruggleStickBits;
}
class HeldGravity {
public:
    std::optional<float> Frame(bool held, std::uint64_t link) {
        if (link == 0) return std::nullopt;
        if (link != link_) {
            link_ = link;
            applied_ = 1.0f;
        }
        if (held) return 0.0f;              // renewed every held frame (the game may set its own)
        if (applied_ != 1.0f) return 1.0f;  // the hold is over: its own controller again
        return std::nullopt;
    }
    void Given(float scale) { applied_ = scale; }  // the call for `scale` on the current actor was made
    float Applied() const { return applied_; }

private:
    std::uint64_t link_ = 0;
    float applied_ = 1.0f;
};

// Rows 435/436 (owner rc0130: "cucco sinks"; Coordinator #234 22:31: freeze the held copy while held): a copy its
// owner holds that is NOT yet (or not) held by a Lifter here is teleported to its owner's places with its speed
// cleared (row 385, Mover::StillCall). Between two teleports its own controller's gravity still pulled it, and a
// Cucco in the air answers with its 'Flap' fall: low in the hands. So a copy whose speed is cleared through the
// proven controller class (the Cucco's is the Player's, main+0x4c34f10: owner-rc0130 A 10504) also gets gravity
// scale 0 by that controller's own SetGravityScale (the call HeldGravity gives our Link), once; kQuietFrames after
// its last clear (thrown, put down, taken by a Lifter here, which holds it by the game's own carry) it gets 1 back.
// One call a frame at most (the caller's rule); kMax copies at once (more: those keep their gravity, as before).
class HeldCopyGravity {
public:
    static constexpr std::uint32_t kQuietFrames = 6;
    static constexpr std::size_t kMax = 16;
    struct Want {
        std::uint64_t actor = 0;
        float scale = 1.0f;
    };
    // The Mover cleared this copy's speed this frame (a held copy on the proven controller class).
    void Stilled(std::uint64_t actor) {
        if (actor == 0) return;
        for (auto& e : entries_) {
            if (e.actor == actor) {
                e.quiet = 0;
                return;
            }
        }
        if (entries_.size() < kMax) entries_.push_back(StilledCopy{actor, 0, false});
    }
    // Once a frame: the call to make, if any. 0 first (a copy just stilled that still has its gravity), then 1 for a
    // copy not stilled for kQuietFrames; a copy never given 0 is forgotten without a call.
    std::optional<Want> Frame() {
        std::optional<Want> want;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it->quiet < kQuietFrames) ++it->quiet;
            if (it->quiet >= kQuietFrames && !it->off) {
                it = entries_.erase(it);
                continue;
            }
            if (!it->off) {
                if (!want || want->scale != 0.0f) want = Want{it->actor, 0.0f};
            } else if (it->quiet >= kQuietFrames && !want) {
                want = Want{it->actor, 1.0f};
            }
            ++it;
        }
        return want;
    }
    // The call for `want` was made.
    void Given(const Want& want) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->actor != want.actor) continue;
            if (want.scale == 0.0f) {
                it->off = true;
            } else {
                entries_.erase(it);
            }
            return;
        }
    }
    // The copy is gone (deleted, its controller not the proven class any more): nothing is owed to it.
    void Gone(std::uint64_t actor) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->actor == actor) {
                entries_.erase(it);
                return;
            }
        }
    }
    void Reset() { entries_.clear(); }  // a new game process
    std::size_t Size() const { return entries_.size(); }

private:
    struct StilledCopy {
        std::uint64_t actor = 0;
        std::uint32_t quiet = 0;
        bool off = false;
    };
    std::vector<StilledCopy> entries_;
};

// The call's checks: a vtable in main's data and a function in main's text, 4-byte aligned (as NativeGravity).
inline bool GravityCallOk(std::uint64_t main, std::uint64_t vtable, std::uint64_t function) {
    namespace g = carried_gravity;
    return main != 0 && vtable >= main + g::kMainDataStart && vtable < main + g::kMainEnd && function >= main &&
           function < main + g::kMainTextEnd && (function & 3) == 0;
}

// Row 385 (held copies only; row 419: never our own Link): a copy's velocity, through its controller's own
// SetLinearVelocity (the call of the game's ExecutePhysicsCctSetLinearVelocityMps, main+0x278be90). Only the proven
// code is called: the controller's slot 0x78 must be main+0x539cd0 (the Player controller class, vtable
// main+0x4c34f10); any other class is not called (said once). x1 points at 3 x f32 in a block of the game's malloc
// (main+0x14c6c90, as CoopLogicSet / CoopBossNative), made once.
namespace thrown_velocity {
inline constexpr std::uint64_t kSlotSetLinearVelocity = 0x78;
inline constexpr std::uint64_t kSetLinearVelocity = 0x539cd0;  // main+
inline constexpr std::uint64_t kControllerVtable = 0x4c34f10;  // main+ (the class of the proof)
inline constexpr std::uint64_t kMalloc = 0x14c6c90;            // main+, as coop_logic_set.h
inline constexpr std::uint64_t kBlockSize = 16;
}  // namespace thrown_velocity

// The velocity call's checks: GravityCallOk, and the controller's slot is the proven SetLinearVelocity.
inline bool VelocityCallOk(std::uint64_t main, std::uint64_t vtable, std::uint64_t function) {
    return GravityCallOk(main, vtable, function) && function == main + thrown_velocity::kSetLinearVelocity;
}


// Row 385 part 3: a copy whose owner holds it (its owner's slot-0 animation is the lifted one: Lifted, Act_LiftRest,
// CoopSensorClaim::Carried) or a world object another game moves (WORLD_MOVE: carried or thrown pots and rocks) is
// teleported each frame by the same setter: its speed is cleared after that teleport too, by the same call, only on
// the proven controller class (VelocityCallOk); another class is said once with its vtable (main+offset) so the rc
// log names the class to prove. `still`: the copy's place says it is held / followed; the answer: clear its speed.
inline bool HeldCopyStill(bool still, std::uint64_t main, std::uint64_t vtable, std::uint64_t function) {
    return still && VelocityCallOk(main, vtable, function);
}

// Row 385 part 3 (carry-fall-385-3): a held copy that is NOT a Player (cucco, pot, bomb, boulder) has no character
// controller: its body is a rigid body. Its speed is cleared by the game's own call of the AINB node
// OneShotPhysicsRigidBodySetVelocityMps (read in dump/main.plain; name main+0x3cf03a1, its name getter main+0x2907ed0;
// the node's work = its vtable slot 0x138 = main+0x973f30):
//   actor = [[[node+8]+8]+0x1f0] (main+0xc70e70); body = [[[actor+0x270]+0x50]+0x20]+0x190 (main+0x973fc0);
//   main+0x12dbe0(body, &vec3, 0) (its NaN message names "next_linear_velocity"), then
//   main+0x12b790(body, &vec3) ("next_angular_velocity").
// The function is called directly (not through a vtable), as the node does, so only the body is checked: its chain
// reads and its vtable lies in main's data (a live object of main's class). (main+0x3abc560, the earlier lead, is a
// base method shared by 1264 AINB node classes, not the rigid body's.)
namespace rigid_body_velocity {
inline constexpr std::array<std::uint64_t, 4> kChain{0x270, 0x50, 0x20, 0x190};  // actor -> its rigid body
inline constexpr std::uint64_t kSetNextLinearVelocity = 0x12dbe0;                 // main+ (body, const vec3*, 0)
}  // namespace rigid_body_velocity

inline bool RigidBodyStillOk(bool still, std::uint64_t main, std::uint64_t body, std::uint64_t body_vtable) {
    namespace g = carried_gravity;
    return still && main != 0 && body != 0 && body_vtable >= main + g::kMainDataStart &&
           body_vtable < main + g::kMainEnd;
}

// Row 408 (owner rc8: "stuck in a frozen animation when moving around"; owner rule: "after a player is dropped or thrown
// there should be no lasting effects lingering"). The ONE end-of-lift judge, used by every end path on both games: set
// down, a throw's landing, a drop on damage, freed, the game's own unasked grab and let-go, the carrier warping or
// changing scene, a disconnect. It is keyed on the lift's own signals, not on how the lift ended. `Frame(in_lift, now)`
// each frame: true on the ONE frame a lift that touched it is over for `quiet_ms` (no lift signal at all in that time,
// so a one-frame gap between two threads' signals mid-carry never ends it), and the caller then puts back everything
// the lift set (the end-of-lift reset). A copy (Director, coop_puppet.cpp): made again fresh, which is its exact
// pre-lift state (rc8 A 5716-31110: the copy played normally before the first lift; after it the carry twin's AS, not
// the pose copy, was drawn: A 36212-36608 Move at speed blend 0 = a frozen slide). Our Link (coop_lift_player_game.cpp
// EndOurLift): input, the carried flag and prompt, the carrier copy's hold (row 419: nothing of ours moves it).
// A new lift before the reset ran (`in_lift` again) starts the wait again; Reset() forgets all (a new actor, a load).
class AfterLift {
public:
    explicit AfterLift(std::uint64_t quiet_ms = 0) : quiet_ms_(quiet_ms) {}
    bool Frame(bool in_lift, std::uint64_t now) {
        if (in_lift) {
            touched_ = true;
            last_ = now;
            return false;
        }
        if (!touched_ || now < last_ || now - last_ < quiet_ms_) return false;
        touched_ = false;
        return true;
    }
    bool Touched() const { return touched_; }
    void Reset() { touched_ = false; last_ = 0; }

private:
    std::uint64_t quiet_ms_ = 0;
    bool touched_ = false;
    std::uint64_t last_ = 0;
};
// Row 408 (Coordinator #226: no blink, rows 394/395/404): the fresh copy is made HIDDEN beside the old one (a spare
// slot, parked out of sight as a look donor is) and swapped in on one frame: that frame the new actor is drawn where
// the old one was and the old one is parked out of sight (row 423, FreshOldGoes), so there is never a frame with no
// copy drawn and never one with two. Swapped once the spare is live and parked for kFreshParkedFrames
// (the game drew it once, its AS and pose copy running) and wears what the copy wears, or after kFreshDressMaxFrames
// anyway (its gear goes on as any copy's does). A new lift first: the spare is dropped (hidden: nothing seen).
inline constexpr std::uint32_t kFreshParkedFrames = 10;
inline constexpr std::uint32_t kFreshDressMaxFrames = 120;
// Row 423 (rc11 owner: 'a moving puppet splits and shows two puppets at a moment'): from the swap frame on the old actor
// is NOT drawn at the copy's place. 021a1fe8b drew it there kFreshOverlapFrames = 2 frames more (its pose frozen, the
// new one posed: two models at one place while the player moves) and then deleted it where it stood (drawn there,
// frozen, until the game removed it). Now it is parked out of sight that very frame, as a hidden look donor is (the
// new one is drawn at the copy's place the same frame, as a stand-in donor is shown on its swap frame: one copy drawn
// every frame), and deleted once it was parked kFreshOldHideFrames and its body's park setter call was made (or after
// kFreshOldHideMaxFrames anyway), so it goes unseen.
inline constexpr std::uint32_t kFreshOldHideFrames = 2;
inline constexpr std::uint32_t kFreshOldHideMaxFrames = 30;
inline bool FreshOldGoes(std::uint32_t hidden_frames, bool body_park_owed) {
    return hidden_frames >= kFreshOldHideFrames && (!body_park_owed || hidden_frames >= kFreshOldHideMaxFrames);
}
inline bool FreshSwapNow(bool copy_live, bool spare_live_parked, std::uint32_t parked_frames, bool worn_same) {
    return copy_live && spare_live_parked && parked_frames >= kFreshParkedFrames &&
           (worn_same || parked_frames >= kFreshDressMaxFrames);
}

// Row 408: our Link is in a lift this frame (AfterLift's `in_lift` for the glue): lifted, held, thrown and flying, or
// its input off.
inline bool OurLinkInLift(const Victim& v, const Victim::Step& s) {
    return v.By() != 0 || v.Carried() || s.input_off || s.flying;
}


// fix-carry-npc-horizontal-0144 (dauro 12-16: "when someone pickups a npc character, the person getting held looks
// completely horizontal"). Not reproduced from code: a Link copy and a Character Select character's copy take the same
// lift (Ruto's LiftableParam: LiftPosOffset/PutPosOffset, LiftRotationFrame 5, no bone or rotation of the held body's
// own), and while carried neither takes bones (CoopPose::AsShown: its AS plays its player's sampled command, 'Wait'
// held). What differs for a character copy is its model (Snail's NPC rig, IsRetarget sets) and that the director writes
// its player's AS variables on it (row 307: InAir, InWater, LiftableType ...), which a Link copy never takes. The probe
// says which one tips the body: the body's matrix (a tilt here, the game's or our write) or its pose (no tilt, the AS).
namespace held_probe {
inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kLeanDeg = 15.0f;  // the body's up axis this far off world up: leaning
inline constexpr float kFlatDeg = 60.0f;  // ... this far: lying (the owner's "completely horizontal")
inline std::optional<float> TiltOfUp(float x, float y, float z) {
    const float len = std::sqrt(x * x + y * y + z * z);
    if (!std::isfinite(len) || len < 1e-3f) return std::nullopt;
    return std::acos(std::clamp(y / len, -1.0f, 1.0f)) * 180.0f / kPi;
}
// An actor's tilt from its rotation rows (+0x328, row-major 3x3 as the Mover writes it): its up axis is column 1.
inline std::optional<float> TiltOfRows(const std::array<float, 9>& m) { return TiltOfUp(m[1], m[4], m[7]); }
// The same from a rotation quaternion (x, y, z, w; PlayerReading::rotation): (0, 1, 0) turned by it.
inline std::optional<float> TiltOfQuat(const std::array<float, 4>& q) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    return TiltOfUp(2.0f * (x * y - w * z), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + w * x));
}
inline const char* TiltWord(std::optional<float> deg) {
    if (!deg) return "tilt not read";
    return *deg >= kFlatDeg ? "lying (its matrix is tipped)" : *deg >= kLeanDeg ? "leaning" : "upright";
}
// When a probe line is due: the hold starting, the tilt word or the AS command changing (at most one a kGapMs), and
// once when it ends. Pure (tests).
class Watch {
public:
    static constexpr std::uint64_t kGapMs = 250;
    enum class Say : std::uint8_t { nothing, start, change, end };
    Say Frame(bool held, std::optional<float> tilt, std::string_view slot0, std::uint64_t now_ms) {
        if (!held) {
            const bool was = held_;
            held_ = false;
            return was ? Say::end : Say::nothing;
        }
        const std::string key = std::string(TiltWord(tilt)) + "|" + std::string(slot0);
        if (!held_) {
            held_ = true;
            key_ = key;
            said_ms_ = now_ms;
            return Say::start;
        }
        if (key == key_ || now_ms - std::min(now_ms, said_ms_) < kGapMs) return Say::nothing;
        key_ = key;
        said_ms_ = now_ms;
        return Say::change;
    }

private:
    bool held_ = false;
    std::string key_;
    std::uint64_t said_ms_ = 0;
};
// fix-carry-npc-horizontal-0144-2 (round 2, the owner bug loop's probable cause; the probe above stays to tell it):
// whether a copy's AS takes its player's sampled AS variables (row 307 Writer) now. A Link copy never does (its pose
// copy shows its player's blend). A Character Select character's copy does, EXCEPT while carried
// (CoopPose::AsShown): then, as its bones already are not, nothing of ours drives its AS but its player's command, so
// it shows the carried stand exactly as a Link copy does. Why (Player_Child.root.asb, the AS both copies run, walked
// node by node): the carried player's own game samples its Link held off the ground, so InAir is expected to arrive 1
// (and LinearVelXZ the carrier's walk) for the whole hold (the probe line prints it), and the commands a carried player plays read it: WeaponEquipOn /
// Off (+Upper), GuardNayru / GuardBreak, DamageS, DamageLStand, Knockback, WallOff, GrabEd and more pick their AIR
// variants on InAir; Move, Land, Rolling, SlippingDown pick swim/water ones on InWater; 'Wait' itself reads neither
// InAir nor a lying clip (1618 nodes: InWater only picks a Wait_Service_LookAround variant, LiftableType 8 the
// empty-handed stand). A Link copy keeps its ground values there. Once the carry ends its writes go on from its
// player's samples (the Writer writes what differs), so nothing is left behind.
inline bool CopyTakesAsVars(bool character_copy, bool carried) { return character_copy && !carried; }
}  // namespace held_probe

} // namespace CoopLiftPlayer
