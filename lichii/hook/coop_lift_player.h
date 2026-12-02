// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: one player lifts, carries, throws or sets down another (docs/native-puppets.md,
// "Lifting another player"; docs/protocol.md, "Player lift"). The rules only, without any game or network
// code (tests/lichii/lift_player_test.cpp); coop_lift_player_game.cpp is the glue.
//
// - Owner rule (2026-11-19): only a YOUNG (child) Link can be lifted, carried as Link carries Ruto in Jabu-Jabu;
//   any lifter age may lift him (the game's own lift rules decide; no lifter-age code here). Gated on every side:
//   the pack gives only the child copies (CoopPuppet_Child*) a LiftableRef, the Lifter asks only for a copy whose
//   player presence says child (CopyView::young, re-checked every frame), the server refuses an ask to a player
//   whose last sample is not child (not_young), and the lifted game refuses (Local::young) and, lifted, frees
//   itself the moment its Link is not child any more (not_young): its Link is its own again and falls by its own
//   character controller, the game's own drop.
// - The lift itself is the game's own: the child copy built with the pack switch --puppet-liftable has a
//   LiftableRef, Ruto's (Npc_Zora_Ruto_Child_001's LiftableParam: her LiftableType, offsets and weight), so our
//   Link's own lifter picks it up, carries it and throws or sets it down with the game's Ruto set (Player AS:
//   Lift_Ready_Ruto, Lift_Up_Ruto, Pose_Ruto / _Run / _Caution, Lift_Put_Ruto, Lift_Throw_Ruto).
// - The carried Link's pose: Ruto's own carried pose (her clip Act_LiftRest_Wait). While lifted, the lifted game
//   sends kCarriedPose ("Eaten") as its Link's animation (CarriedAnimation), so every copy of it plays that
//   command. On a young copy built with --puppet-liftable, "Eaten" plays Ruto's clip retargeted on Link's skeleton
//   (the copy's own AS root, tools/puppet_pack/asb_carry.py); where that AS could not be made, the copy plays
//   Link's own Eaten (a Like Like's hold), the fallback. Our own Link on our own screen is held in the same
//   "Eaten" on its slot 0 while carried (lift-anim-0131, coop_carried_pose.h: its own action AI's Fall / Slide are
//   skipped, as the downed lying pose); solo play is untouched; CarriedPose logs what slot 0 shows (UNKNOWN 7).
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
//   the places stop for kPlaceWaitUs (the lifter left or lost the copy), or after kMaxHeldUs (it wriggles free).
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
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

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
}  // namespace verb
inline constexpr std::size_t kMainSlot = 0;
inline constexpr std::size_t kSubSlot = 1;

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
// Whether a copy's actor can be lifted by the game at all: the pack gives Ruto's LiftableRef only to the young
// copies (CoopPuppet_Child*), never to their no-lift twins (build.py nolift_name: "_NoLift") nor to a real Player
// stand-in. Only those are left to the game's lift (LiftYield); any other copy is placed as always.
inline bool LiftableCopy(std::string_view actor) {
    return actor.starts_with("CoopPuppet_Child") && actor.find("_NoLift") == std::string_view::npos;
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
inline constexpr std::uint64_t kMaxHeldUs = 15'000'000;    // lifted this long: wriggles free
inline constexpr std::uint64_t kThrownMaxUs = 4'000'000;  // lift-throw-0131-2: a thrown flight ends by this (ThrowLaunch::kMaxUs)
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

// The carried Link's pose on every copy (see the top): the AS command "Eaten" from frame 0 at rate 1 (the director
// sets the frame once and plays on at the rate, so the loop runs, not frame 0 held). On a young copy's own carry
// AS its clips are Ruto's Act_LiftRest_Wait; else Link's own Eaten_F / Eaten_B (Player_Child_01_Animation).
// UNKNOWN in game: that it plays so (docs/native-puppets.md, phase 3 probes, UNKNOWN 7).
inline constexpr std::string_view kCarriedPose = "Eaten";
inline constexpr float kCarriedRate = 1.0f;  // played on (looped)
inline proto::Animation CarriedAnimation() {
    return proto::Animation{std::string(kCarriedPose), 0.0f, kCarriedRate};
}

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
// Row 312 round 7 (hot-lift-0130's finding 1, each site read again in our dump): the game's own record of what our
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

// lift-hot-model (Heroes of Time: a replica leaves a puppet's hands only by the game's own drop, its door D3b): the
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

// lift-hot-model-b step 2 (third games): while another pair's carry is held, the carrier's real Player's own Lifter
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
}  // namespace third_hold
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
    Do Frame(bool want, bool held, bool other) {
        if (cell_ == Cell::used || (cell_ == Cell::bound && (!want || held || other))) {
            cell_ = Cell::empty;
            return Do::unbind;  // as the game's caller: the link let go right after its call (or a bind unused)
        }
        if (want) {
            let_go_tries_ = 0;
            if (held) {
                lift_tries_ = 0;
                return Do::nothing;
            }
            if (other || lift_tries_ > third_hold::kLiftTries) return Do::nothing;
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
inline void ForgetThirdCarry(ThirdHold& hold, std::uint8_t& carried, bool& gate_said, bool& last_held, bool& going) {
    hold = ThirdHold{};
    carried = 0;
    gate_said = false;
    last_held = false;
    going = false;
}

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

// lift-hot-model (Heroes of Time numbers each claim on a carried thing): a message names the same lift as ours, or one
// of them is not numbered (0: a game before the number; it matches any, as before).
inline bool SameLift(std::uint16_t message, std::uint16_t ours) { return message == 0 || ours == 0 || message == ours; }

// One copy of another player's Link as the director left it this frame: where it drew the copy last, and
// where the game had it when the director came back (before its write), if read.
// lift-throw-0131 (owner 2026-12-01 on rc 6ed24e5e6: "Throwing them doesn't send them anywhere, they just fall right
// where you are"; "just have it built like how the game holds Ruto"). The owner's B log (owner-final2 game-out-B
// 891575-891648): main verb 46 Throw ('letting go'), 'flying at -119.24 97.93 58.90', 'landed at -119.10 96.68 58.86',
// with B's own Link at -119.41 96.66 58.94: the copy dropped from the hands to the carrier's feet, nothing forward.
// Root cause: the game's throw hands the thrown thing a speed, and the THROWN thing's own AI flies it; nothing of the
// throw ever reached the carried player's real Link (its game only put it on the copy's places, and the copy's Free
// body takes no speed). How the game flies a thrown Ruto (Npc_Zora_Ruto_Child_001 pack,
// AI/NpcZoraRutoChild.action.InterruptThrown.module.ainb): QueryLiftableGetLastCalcedThrownVelocity, then
// ExecutePhysicsCctSetForwardSpeedMps + ExecutePhysicsSetForwardDir on her own character controller; her controller
// then moves her with its own gravity and collision until InterruptThrownToOnGround.
// lift-throw-0131-2: the same on the carried game, on its own Link's controller (read from main, dump/main.plain):
// - ExecutePhysicsCctSetLinearVelocityMps's execute (main+0x278be90; its name main+0x3d22ae6) walks
//   [[[[[actor+0x270]+0x50]+0x20]+0x10]+8] (carried_gravity::kChain) to the controller and calls its vtable slot
//   0x78 with x1 = the velocity (3 x f32). The Player controller's class (vtable main+0x4c34f10: its slot 0x70 is
//   main+0x539df0, the SetForwardSpeed ExecutePhysicsCctSetForwardSpeedMps main+0x278bcc0 inlines for that class;
//   its slot 0x1f0 is main+0x38941e0, the SetGravityScale CarriedGravity gives) has slot 0x78 = main+0x539cd0:
//   SetMoveDir (slot 0x50, main+0x539e20: the unit direction at [cct+0x28]+0x1c0), then SetForwardSpeed (slot 0x70:
//   the length at [cct+0x28]+0x1d8).
// - The Player's own fall (ExecutePlayerFall, update main+0x92c6d0) reads that forward speed every frame (slot 0x68
//   main+0x13d480), slows it by its own air drag (main+0x92c4e0) and moves along [cct+0x28]+0x1c0 (the mover
//   main+0x9352f0): a Link handed this velocity flies on in its own Fall, with its own gravity, walls, ceilings,
//   floor, water and void, as a thrown Ruto does.
// So the carrier sends ONE flying place (the hands) with the throw's velocity and lets go (its copy follows the
// thrown player's own samples again); the carried game puts its Link there, gives gravity 1 and this velocity
// (ThrowLaunch) until its own Fall has it, and the lift ends at its own landing (Victim).
// - Speed: Player_Base / Player_Child Game/PlayerLifterParam/Player.game__component__PlayerLifterParam.bgyml,
//   LiftThrowParams.Default (the child's own file inherits it): ImpulseBasedThrowSpdForwardMps 120, over the thrown
//   thing's weight, Ruto's LiftableParam (Npc_Zora_Ruto_Child_001 Component/LiftableParam/NpcZoraRutoChild)
//   WeightForCalcThrowPower 19, which is the copy's own (build.py add_liftable). NOT proven: that the game's speed is
//   the impulse over this weight (the director logs the Lifter's own throw words at each throw: a log settles it).
//   Its ImpulseBasedThrowSpeedYMps 170 (the up part) is not sent: a thrown Ruto is given a forward speed and dir only.
// - Only a THROW (main verb 46, seen at the let-go or within kLatchUs after it) flies. A set-down (Put 49) and a drop
//   by a hit (sub LiftDrop 26) stay the game's own place, as before: the copy lands where the hands let it go.
namespace throw_arc {
inline constexpr float kImpulseForward = 120.0f;  // PlayerLifterParam LiftThrowParams.Default.ImpulseBasedThrowSpdForwardMps
inline constexpr float kWeight = 19.0f;           // Ruto's LiftableParam WeightForCalcThrowPower (the copy's)
inline constexpr float kSpeedMps = kImpulseForward / kWeight;  // about 6.3 m/s forward
inline constexpr std::uint64_t kLatchUs = 300'000;  // the throw verb seen this soon after the let-go still throws
}  // namespace throw_arc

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

// One throw as the carrier sent it: from the hands, at this velocity (flat, throw_arc::kSpeedMps long).
struct Throw {
    Vec3 from{};
    Vec3 velocity{};
};

// Row 384 (owner on rc4 af49748f8: "throwing a carried player does not work"). The owner's rc4 A log (the thrown
// game, game-out-A 10140-10156, 10454-10466, 10607-10625, every throw): 'P2 threw our Link: it flies from
// -94.63 98.76 51.45 at 5.78 0.00 -2.55 m/s', then 'our thrown Link's own flight is over (main verb 32, 2 velocity
// gives)': our Link's Fall ended in Land (verb 32) after two frames, from 1.3 m above the ground (B's next pick-up:
// 'P1 held at -94.44 97.41 51.26', 0.2 m from the throw's start: it dropped at the carrier's feet). A free fall from
// that height lasts about 0.5 s; two frames means a floor right under the hands: the carrier's own copy (its body,
// CoopPuppet 'has a body', drawn under the place the carried game held our Link in; the carried Link stood on it
// playing 'Slide' through the carry, game-out-A 9725 / 10143). A thrown Ruto never lands on her lifter (the game's
// lift keeps the two apart); our Link is a Player and collides with the copy. So the flight starts kThrowClearM
// ahead of the hands along the throw (past the carrier's body and ours side by side), where the Fall has air under
// it and the forward speed carries our Link on as the game's thrown Ruto. A throw with no flat velocity starts at
// the hands, as before.
inline constexpr float kThrowClearM = 0.6f;
inline Vec3 ThrowStart(const Throw& t) {
    const float len = std::hypot(t.velocity[0], t.velocity[2]);
    if (!std::isfinite(len) || len < 1e-3f) return t.from;
    const Vec3 at{t.from[0] + t.velocity[0] / len * kThrowClearM, t.from[1],
                  t.from[2] + t.velocity[2] / len * kThrowClearM};
    for (const float v : at) {
        if (!std::isfinite(v)) return t.from;
    }
    return at;
}

// lift-view-0131 (row 382, owner on rc1: "on their screen ... they are floating off to the side"). The carried game put
// its Link at the WORLD place the carrier's game had the copy (LIFT_PLACE position), but it draws the carrier where the
// carrier's samples were a show delay ago (CoopShowDelay, coop/presence show_delay.hpp: kMarginUs 60 ms over the
// samples' ages), turned its own way (the Mover kept our Link's own facing). So while the carrier walks our Link is ahead
// of the carrier we see by its speed times that delay, and faces wherever it faced at the pick-up. Owner-final3 B (the
// carried game) lift 27: our Link 0.39-0.44 m ahead of P1 along P1's walk (game-out-B 243476 on).
// The place is sent in the carrier's own frame (HoldOf, proto::LiftHold) and put on the carrier as WE draw it
// (OnCarrier): the same hands on both screens, whatever the delay, the age or the walk.
// A flat frame from a facing (x, 0, z) of length 1: right, up, forward. right = (z, 0, -x), as long as the inverse
// below uses the same one (OnCarrier), any handedness gives back the same place.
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
// Our Link's place and facing in the carrier's hands as we draw the carrier (at, facing: its shown place and flat facing).
struct OnHands {
    Vec3 at{};
    Vec3 facing{};
};
inline OnHands OnCarrier(const proto::LiftHold& h, const Vec3& carrier_at, const Vec3& carrier_facing) {
    const Vec3& f = carrier_facing;
    const Vec3 r = RightOf(f);
    OnHands o;
    o.at = Vec3{carrier_at[0] + r[0] * h.offset[0] + f[0] * h.offset[2], carrier_at[1] + h.offset[1],
                carrier_at[2] + r[2] * h.offset[0] + f[2] * h.offset[2]};
    o.facing = Vec3{r[0] * h.facing[0] + f[0] * h.facing[2], 0.0f, r[2] * h.facing[0] + f[2] * h.facing[2]};
    return o;
}

struct CopyView {
    std::uint8_t number = 0;
    Vec3 drawn{};
    std::optional<Vec3> game{};
    bool young = false;  // its player's presence says child now; not known: no (only a young Link is lifted)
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
        // lift-throw-0131-2: our Link threw it this frame (out.place is the throw's flying place, with velocity).
        std::optional<Throw> thrown;
    };

    // Our Link's own lift state this frame, set before Frame. Row 312 round 5: from its action verbs (OurLift, read
    // by the director); nothing: the verbs not read (the old animation-name gate then says picking or nothing, and
    // the carry ends only by the copy's place). Not set: no lift.
    void SetOurLift(std::optional<OurLift> lift) { our_lift_ = lift; }
    void SetOurLinkLifts(bool lifts) { our_lift_ = std::nullopt; anim_lifts_ = lifts; }
    // lift-throw-0131: our Link throws now (main verb 46 Throw), and where it faces (FlatFacing; nothing: not read).
    void SetOurThrow(bool throwing, std::optional<Vec3> facing) {
        throwing_ = throwing;
        facing_ = facing;
    }
    bool OurLinkLiftsNow() const { return our_lift_ ? Lifts(*our_lift_) : anim_lifts_; }
    // Our Link's own lift is still going on by its verbs (not known: no).
    bool LiftGoesOn() const { return our_lift_ && *our_lift_ != OurLift::none; }

    Out Frame(const Vec3& our_link, const std::vector<CopyView>& copies, std::uint64_t now_us) {
        Out out;
        const CopyView* mine = nullptr;
        for (const auto& c : copies) {
            if (c.number == who_ && who_ != 0) mine = &c;
        }
        switch (state_) {
        case State::idle:
            Watch(our_link, copies, now_us, out);
            break;
        case State::asking:
            if (now_us - since_us_ >= kAnswerWaitUs || mine == nullptr || !mine->young) {
                Drop();  // no answer, the copy is gone, or it is not young now: the director places it again
            }
            break;
        case State::holding:
        case State::flying:
            if (mine == nullptr || !mine->game || !mine->young) {
                // Not young any more (grown up while carried; the lifted game frees itself too): let go there.
                // The copy is gone (they left, a load): the last place we had ends the lift.
                if (last_) out.place = Place(proto::LiftPhase::landed, *last_);
                Drop();
                break;
            }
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
        return out;
    }

    // The lifted game's answer (or the server's not_sharing). False: not for our lift now (another player's, or
    // lift-hot-model: an older lift's, e.g. the `freed` of the last lift arriving after this ask).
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
    // (lift-hot-model: the lift count goes on over a reset, so a late answer to a lift before it is never taken.)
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
            if (!c.young) {
                n = 0;  // an adult (or age not known) is never lifted: no ask, no probe line
                Skip(c, "not a young Link by its presence (age not known, or adult)", out);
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
            const bool let_go = our_lift_ == OurLift::none || (held == false && our_lift_ != OurLift::picking);
            if (let_go || now.flat > carried_->flat + kReleaseM || now.height < carried_->height - kReleaseM) {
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
        // lift-throw-0131-2: a throw (its verb at the let-go or just after): one flying place, the hands, with the
        // throw's velocity; the thrown game flies its own Link from there (ThrowLaunch) and ends the lift itself at
        // its landing. Our lift is over: the copy follows the thrown player's own samples again.
        if (release_ && throwing_ && facing_ && now_us - release_us_ <= throw_arc::kLatchUs) {
            const Throw t{*release_, Vec3{(*facing_)[0] * throw_arc::kSpeedMps, 0.0f,
                                          (*facing_)[2] * throw_arc::kSpeedMps}};
            out.place = Place(proto::LiftPhase::flying, t.from);
            out.place->velocity = t.velocity;
            out.thrown = t;
            Drop();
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
        if (who_ != 0 && !Blocked(who_)) blocked_.push_back(who_);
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
    std::uint16_t lift_ = 0;   // lift-hot-model: the number of the lift asked last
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
    std::optional<Vec3> facing_;
    std::optional<Vec3> release_;      // the let-go: the hands' place ...
    std::uint64_t release_us_ = 0;     // ... and when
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
               bool nearest, std::optional<HeldBy> game_held = std::nullopt) {
        yielding_ = false;
        const bool lifting = lift ? *lift != OurLift::none : anim_lifts;  // our Link's lift goes on
        const bool starts = lift ? Lifts(*lift) : anim_lifts;            // it may take something now
        if (held) {
            was_held_ = true;
            frames_ = -1;
            return false;  // the hold itself leaves it to the game
        }
        if (was_held_) {
            was_held_ = false;
            spent_ = true;  // the Lifter let go (refused, ended): its word stands until the copy is down
        }
        const bool moved = game && Distance(*game, drawn) >= kMovedM;
        if ((!game || Distance(*game, drawn) < kMovedM / 2) && !(lift && lifting)) {
            spent_ = false;  // down again and our Link's lift over (or not read): a new lift may begin
        }
        const bool near = moved && our_link && Distance(*game, *our_link) <= kReachM;
        // Row 378 (owner, rc17s: "sometimes it picks up for a frame"): the game's Lifter takes the copy on the pick-up
        // frame, BEFORE it moves it (A's log: 'holds this copy' then, the same frame, 'still holds this copy as it is
        // placed again: the game lets go first'; the move 0.32 m came frames later, if at all). Waiting for the move
        // left the copy 'not kept', so LetGoFirst called the game's own drop on the very frame of the take and every
        // carry ended at 'carrying -> no lift'. The Lifter holding THIS copy while our Link's lift goes on is the
        // game's own word that our lift took it: it starts and keeps the yield with no move (a refused or ended lift
        // is still spent, so it is let go).
        const bool taken = game_held == HeldBy::this_copy && lifting && !spent_;
        if (!taken && (!near || spent_)) {
            frames_ = -1;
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
                spent_ = true;  // another thing taken, let go, or never taken: placed again
                frames_ = -1;
                confirmed_ = false;
                return false;
            }
        }
        const bool ours = lift ? lifting : (anim_lifts || frames_ <= kLiftLagFrames);
        if (!ours || frames_ > kYieldMaxFrames) {
            spent_ = true;  // our Link's lift ended with no hold, or never asked for (blocked, no session)
            frames_ = -1;
            return false;
        }
        yielding_ = true;
        return true;
    }
    bool Yielding() const { return yielding_; }
    bool Confirmed() const { return confirmed_; }  // round 7: the game's Lifter held THIS copy in this yield

private:
    int frames_ = -1;  // frames left to the game since the move began; -1 none
    bool confirmed_ = false;
    bool spent_ = false;
    bool was_held_ = false;
    bool yielding_ = false;
};

// Our own game, as the lifted side sees it.
struct Local {
    std::uint8_t self = 0;
    bool event = false;     // our Link in an event, a load or a menu (PLAYER_STATUS away bits but dead)
    bool down = false;      // dead, life 0, out or watching (spectating): never lifted. Row 317: NOT a Link
                            // down but not out (`downed`): that one may be lifted and carried to safety
    bool downed = false;    // down but not out (row 317): lifted like any young Link, struggles free too (row 312)
    bool lifting = false;   // our Link holds another player's copy (Lifter::Held)
    bool young = false;     // our Link is child now (PlayerReading::age); not read: no
    std::optional<Vec3> our_link;
};

// The lifted player's side: our game decides.
class Victim {
public:
    struct Step {
        std::optional<Vec3> put;                   // our Link's place this frame
        bool input_off = false;                    // our Link's own input check answers "off"
        std::optional<proto::LiftAnswer> freed;    // the lift ended here: tell the lifter
        bool struggled = false;                    // freed by the player's own struggle
        // lift-throw-0131-2: thrown. `launch` on the throw's first frame (put is its place, the hands): our Link is
        // handed the velocity (ThrowLaunch); `flying` every frame of the flight, until our Link's own landing.
        std::optional<Throw> launch;
        bool flying = false;
        // lift-view-0131: held, our Link's facing (flat) as the carrier's copy holds it on our screen; nothing: keep
        // our Link's own (no carrier pose, or a place without a hold).
        std::optional<Vec3> facing;
    };

    // A LIFT_ASK; `lifter_at` is the lifter's Link as presence has it in our place, either era (unset: not known, or
    // another place: refused too_far).
    proto::LiftAnswer Ask(const proto::LiftAsk& m, const Local& local, const std::optional<Vec3>& lifter_at,
                          std::uint64_t now_us) {
        proto::LiftAnswer a{proto::kPlayerSelf, m.player_number, proto::LiftRefusal::none, m.lift};
        if (m.lifted != local.self || m.player_number == local.self || m.player_number == 0) {
            a.refusal = proto::LiftRefusal::busy;  // not for us (the server names us; kept for safety)
        } else if (!local.young) {
            a.refusal = proto::LiftRefusal::not_young;  // only a young Link is lifted (owner rule)
        } else if (by_ != 0 && by_ != m.player_number) {
            a.refusal = proto::LiftRefusal::busy;
        } else if (by_ == 0 && free_us_ != 0 && now_us >= free_us_ && now_us - free_us_ < kFreeGraceUs) {
            a.refusal = proto::LiftRefusal::busy;  // just struggled free: not caught again at once
        } else if (local.lifting) {
            a.refusal = proto::LiftRefusal::busy;
        } else if (local.down) {
            a.refusal = proto::LiftRefusal::down;
        } else if (local.event || !local.our_link) {
            a.refusal = proto::LiftRefusal::event;
        } else if (!lifter_at || Distance(*lifter_at, *local.our_link) > kFarM) {
            a.refusal = proto::LiftRefusal::too_far;
        }
        if (a.refusal == proto::LiftRefusal::none) {
            by_ = m.player_number;
            lift_ = m.lift;
            since_us_ = now_us;
            place_us_ = now_us;
            at_.reset();
            hold_.reset();
            landed_ = false;
            meter_ = 0.0f;
            meter_us_ = now_us;
        }
        return a;
    }

    // A LIFT_PLACE: only the lifter's, only while lifted.
    void Place(const proto::LiftPlace& m, std::uint64_t now_us) {
        if (by_ == 0 || m.player_number != by_ || m.lifted == 0) return;
        if (!SameLift(m.lift, lift_)) return;  // lift-hot-model: a place of an older lift (its late 'landed')
        // lift-throw-0131-2: thrown, our own game flies our Link: no place is put on it any more (the carrier sends
        // none; a late one is not taken).
        if (thrown_) return;
        if (m.phase == proto::LiftPhase::flying && m.velocity) {
            thrown_ = Throw{m.position, *m.velocity};
            thrown_us_ = now_us;
            launched_ = false;
            thrown_landed_ = false;
            at_ = m.position;
            return;
        }
        at_ = m.position;
        hold_ = m.phase == proto::LiftPhase::held ? m.hold : std::nullopt;  // lift-view-0131
        place_us_ = now_us;
        landed_ = m.phase == proto::LiftPhase::landed;
    }

    // lift-view-0131: the carrier as we draw it this frame (its shown place and flat facing; CoopPuppet::Collect),
    // set before each Frame. Nothing: not drawn or not read here (the place is put as sent).
    void ShowCarrier(const std::optional<Vec3>& at, const std::optional<Vec3>& facing) {
        carrier_at_ = at;
        carrier_facing_ = facing;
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

    Step Frame(const Local& local, std::uint64_t now_us) {
        Step s;
        if (by_ == 0) return s;
        if (landed_) {
            s.put = at_;  // the last place, then our Link is its own
            End();
            return s;
        }
        if (thrown_) {
            // lift-throw-0131-2: the flight is our game's own. It ends at our Link's landing (ThrowLanded: its Fall
            // is over), or by kThrownMaxUs, a down, an event, or grown up: no answer (the carrier let go already).
            if (thrown_landed_ || now_us - thrown_us_ >= kThrownMaxUs || !local.young || local.down || local.event ||
                !local.our_link) {
                End();
                return s;
            }
            s.input_off = true;  // as in the hands: the throw is not steered
            s.flying = true;
            if (!launched_) {
                launched_ = true;
                s.put = ThrowStart(*thrown_);  // row 384: clear of the carrier's body, not on it
                s.launch = *thrown_;
            }
            return s;
        }
        proto::LiftRefusal why = proto::LiftRefusal::none;
        if (!local.young) {
            why = proto::LiftRefusal::not_young;  // grown up while lifted: free, our Link falls by its own
        } else if (local.down || local.event || !local.our_link) {
            why = proto::LiftRefusal::freed;
        } else if (now_us - place_us_ >= kPlaceWaitUs || now_us - since_us_ >= kMaxHeldUs) {
            why = proto::LiftRefusal::freed;
        } else if (meter_ >= kStruggleFull) {
            why = proto::LiftRefusal::freed;  // struggled free
            s.struggled = true;
            free_us_ = now_us;
        }
        if (why != proto::LiftRefusal::none) {
            s.freed = proto::LiftAnswer{proto::kPlayerSelf, by_, why, lift_};
            End();
            return s;
        }
        s.put = at_;
        // lift-view-0131: held, in the hands of the carrier as we draw it (the world place leads it by the show
        // delay). Flying and landed stay the world places: the landing is where the carrier's game let it rest.
        if (hold_ && carrier_at_ && carrier_facing_) {
            const OnHands o = OnCarrier(*hold_, *carrier_at_, *carrier_facing_);
            s.put = o.at;
            s.facing = o.facing;
        }
        s.input_off = true;
        return s;
    }

    std::uint8_t By() const { return by_; }
    std::uint16_t Lift() const { return by_ == 0 ? 0 : lift_; }
    // lift-view-0131: the last place as the carrier's game had it (world), for the log. Nothing: none yet.
    const std::optional<Vec3>& WorldPlace() const { return at_; }
    // Lifted now (asked yes, not ended), not thrown: our Link's samples carry CarriedAnimation. Thrown, they carry
    // our Link's own flight (its Fall), which the carrier's copy follows.
    bool Carried() const { return by_ != 0 && !thrown_; }
    // lift-throw-0131-2: thrown, flying now.
    bool Thrown() const { return by_ != 0 && thrown_.has_value(); }
    // Our Link's own Fall is over (ThrowLaunch): the thrown flight ends on the next Frame.
    void ThrowLanded() {
        if (thrown_) thrown_landed_ = true;
    }
    void Reset() { *this = Victim{}; }

private:
    void End() {
        by_ = 0;
        at_.reset();
        hold_.reset();
        landed_ = false;
        meter_ = 0.0f;
        thrown_.reset();
        launched_ = false;
        thrown_landed_ = false;
    }

    std::uint8_t by_ = 0;
    std::uint16_t lift_ = 0;  // lift-hot-model: the number of the lift we took
    std::uint64_t since_us_ = 0;
    std::uint64_t place_us_ = 0;
    std::optional<Vec3> at_;
    std::optional<proto::LiftHold> hold_;  // lift-view-0131: the last held place's hold (Place)
    std::optional<Vec3> carrier_at_;       // lift-view-0131: ShowCarrier
    std::optional<Vec3> carrier_facing_;
    bool landed_ = false;
    float meter_ = 0.0f;           // the struggle (Struggle)
    std::uint64_t meter_us_ = 0;
    std::uint64_t free_us_ = 0;    // when our Link last struggled free (0 never)
    std::optional<Throw> thrown_;  // lift-throw-0131-2: the throw we fly (Place)
    std::uint64_t thrown_us_ = 0;
    bool launched_ = false;
    bool thrown_landed_ = false;
};

// lift-hot-model-b (third games): a game that neither lifts nor is lifted sees another pair's lift by the server's
// copies of its places and its end (server on_lift). Per lifted player: who holds them, since the first held place,
// until the lift ends: a landed place, an answer that ends it (freed or any refusal), no place for kPlaceWaitUs, either
// player gone or not a young Link now (Forget), our own Link in it (that game's Lifter/Victim decide), the scene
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

    // A player left, changed scene, or is not a young Link now: every lift they are in ends.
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

// lift-anim-0131 (owner 2026-12-01: "get the native hold animation in too ... built like how the game holds Ruto").
// How a lift is SHOWN on our screen, from what this game knows of every lift in it:
// - `carried`, bit n: player n is carried now (held or thrown, until landed): its copy plays the AS command its
//   samples name (CarriedAnimation: Ruto's carried pose on a _Carry twin, Link's own Eaten on a plain copy), never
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

// lift-hold-0131 (owner 2026-12-01, final rc 6ed24e5e6: "they don't stay in hand, they fall through you and teleport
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

class CarriedGravity {
public:
    // One frame of the caller: `lifted`: a lift places our Link now (OurInputOff); `link`: our Link's actor (0: not
    // read this frame). The scale to give this frame, or nothing. The caller reports a call it made with Given();
    // a call it could not make changes nothing, so the same scale is asked again next frame (review-b213-2).
    // - Only a DIFFERENT non-zero actor (a load, a scene) starts again at the game's own 1. Our Link not read for a
    //   while (the walk's 1500 ms stale gap, link 0) keeps what was given to the actor we know, so a lift that ends
    //   in that gap still puts 1 back once the same actor is read again.
    // - The scale the game holds is the one last GIVEN (applied_): 0 given then a failed renewal is still 0, and a
    //   failed restore of 1 is asked again every frame until it is made.
    std::optional<float> Frame(bool lifted, std::uint64_t link) {
        if (link == 0) return std::nullopt;
        if (link != link_) {
            link_ = link;
            applied_ = 1.0f;
        }
        if (lifted) return 0.0f;                    // renewed every lifted frame
        if (applied_ != 1.0f) return 1.0f;          // the lift is over: our Link falls by its own controller again
        return std::nullopt;
    }
    // The call for `scale` on the current actor was made.
    void Given(float scale) { applied_ = scale; }
    float Applied() const { return applied_; }

private:
    std::uint64_t link_ = 0;
    float applied_ = 1.0f;
};

// The call's checks: a vtable in main's data and a function in main's text, 4-byte aligned (as NativeGravity).
inline bool GravityCallOk(std::uint64_t main, std::uint64_t vtable, std::uint64_t function) {
    namespace g = carried_gravity;
    return main != 0 && vtable >= main + g::kMainDataStart && vtable < main + g::kMainEnd && function >= main &&
           function < main + g::kMainTextEnd && (function & 3) == 0;
}

// lift-throw-0131-2 (the throw_arc comment above): the thrown Link's velocity, through its controller's own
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

// The calc thread's side of a throw: when to hand our Link the velocity, and when its own flight is over.
// - From the throw's first frame, the velocity is given every frame (the game's carried state, the place and the
//   gravity change may set its forward speed on the way) until kFallGives gives are made while our Link's main verb
//   is Fall (two: the Fall's own first frame may run after our first give): from then the Player's own Fall carries
//   it (its drag, gravity, collision). At most kMaxGives gives.
// - Landed: our Link was in Fall and its main verb is something else now (Land, Wait, Swim, a ledge grab: the
//   game's own end of the fall), or kMaxUs passed (verbs not read).
class ThrowLaunch {
public:
    static constexpr int kMaxGives = 30;                // about half a second of frames
    static constexpr int kFallGives = 2;
    static constexpr std::uint64_t kMaxUs = 4'000'000;  // a throw's flight at most (then our Link is its own)
    struct Out {
        std::optional<Vec3> give;  // hand our Link this velocity now (then Given)
        bool landed = false;       // its flight is over (once per throw)
    };
    // `id`: the throw (0: none); `verb`: our Link's main action verb this frame (nothing: not read).
    Out Frame(std::uint32_t id, const Vec3& velocity, std::optional<std::int32_t> verb, std::uint64_t now_us) {
        Out o;
        if (id != id_) {
            id_ = id;
            start_us_ = now_us;
            gives_ = 0;
            falling_ = false;
            fall_gives_ = 0;
            over_ = false;
        }
        if (id == 0 || over_) return o;
        const bool fall = verb && *verb == verb::kFall;
        if (fall) {
            falling_ = true;
        } else if (falling_ || now_us - start_us_ >= kMaxUs) {
            over_ = true;
            o.landed = true;
            return o;
        }
        if (fall_gives_ < kFallGives && gives_ < kMaxGives) {
            o.give = velocity;
            in_fall_ = fall;
        }
        return o;
    }
    // The give of this frame was made.
    void Given() {
        ++gives_;
        if (in_fall_) ++fall_gives_;
    }
    int Gives() const { return gives_; }

private:
    std::uint32_t id_ = 0;
    std::uint64_t start_us_ = 0;
    int gives_ = 0;
    bool falling_ = false;
    int fall_gives_ = 0;
    bool in_fall_ = false;
    bool over_ = false;
};

// The velocity call's checks: GravityCallOk, and the controller's slot is the proven SetLinearVelocity.
inline bool VelocityCallOk(std::uint64_t main, std::uint64_t vtable, std::uint64_t function) {
    return GravityCallOk(main, vtable, function) && function == main + thrown_velocity::kSetLinearVelocity;
}

} // namespace CoopLiftPlayer
