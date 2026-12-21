// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms in co-op (row 342 P3, docs/enemy-forms.md "Co-op"): the other players see the real enemy where a
// player in a form is, moving and attacking with that enemy's own animations. The pure rules; the game's side is
// coop_form_copies_game.h. Tested in tests/lichii/form_copies_test.cpp.
//
// - The form's game (Sender) says its player's form (PLAYER_FORM: on/off, epoch, enemy kind, scene) on each change,
//   every kPlayerFormRepeatMs while on and after a player joins, and every move its driver asked that the game TOOK
//   (FORM_MOVES: the newest kMaxBossChanges, seq per epoch), at each new move and every kMovesRepeatMs.
// - Every other game (Copies) makes its copy of that form, the pack's CoopFormCopy_<X> (the form without its
//   SensorHit: it gives and takes no hit, tools/puppet_pack/enemy_forms.py make_copy_variant), at that player's
//   sampled place, while the latest PLAYER_FORM is on, fresh (kStaleMs), in our own scene and our pack has the copy.
//   The copy asks the sender's moves again through the game's request action verb, each after its own newest once,
//   in order; a copy that starts (it was made, late join, a new epoch) or missed more than the message holds starts
//   from the newest move (OBJECT_SAMPLE component 20's rule). A copy not made within kMakeMs is given up for that
//   epoch (logged): the player's Link copy stays shown.
// - That player's Link copy is hidden only while the copy is LIVE (HideLinkOf): never a player nobody sees.
// - An older game knows neither type (it drops them, docs/protocol.md): it keeps showing the player's Link copy at
//   the form's place (the form's game carries its Link there). A game whose pack has no copy does the same.
// - Forms off (LICHII_COOP_ENEMY_FORMS=0) or no session: nothing sent, nothing made.
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopFormSwapEffect {
enum class Emit : std::uint8_t;  // coop_form_swap_effect.h (none = 0)
}

namespace CoopFormCopies {

namespace proto = coop::protocol;

inline constexpr std::string_view kEnemyPrefix = "Enemy_";
inline constexpr std::string_view kFormPrefix = "CoopForm_";
inline constexpr std::string_view kCopyPrefix = "CoopFormCopy_";
// design-form-attack A3m (Part C mechanism 2): the copy a VICTIM's game shows of a formed player while PvP is on for
// them: the pack's CoopFormFoe_<X> (enemy_forms.make_foe_variant, phase A3p): the form's files with the enemy's own
// attack authoring kept (EnemyAttack sensors, their collection narrowed to the game's Player-only HitToPlayer, the
// enemy's SensorHitRef and affiliation) and its target sensors NoHit. Repeating the sender's moves, its swing is the
// enemy's own swing on our real Link: hearts, guard, flinch, grab, all the game's. No amount of ours, no strike.
inline constexpr std::string_view kFoePrefix = "CoopFormFoe_";

// The copy actor of an enemy kind (Enemy_Stalchild -> CoopFormCopy_Stalchild), as the pack names it
// (enemy_forms.copy_name of CoopForm_<X>); none for a name that is not Enemy_<X>.
std::optional<std::string> CopyActorFor(std::string_view kind);
// design-form-attack A3m step 1: the copy to show of `kind` now. `pvp_on`: PvP is on for that player as for their
// _Pvp body (CoopPvpNativeGame::Wants: the session's PvP, our glue + pack, their PVP_NATIVE, up). The Foe
// (CoopFormFoe_<X>) when PvP is on and `pack` has it; else the plain copy when `pack` has it; else none (their Link
// copy stays). A kind with no Foe in the pack (Enemy_LikeLike: enemy_forms FOE_REFUSED) shows its plain copy.
std::optional<std::string> CopyActorFor(std::string_view kind, bool pvp_on, const std::set<std::string>& pack);
// Heroes vs Villains (docs/heroes-villains.md "The spirit"): a spirit's PLAYER_FORM kind and the fairy shown for it
// (tools/puppet_pack/spirit_fairy.py). CopyActorFor gives the fairy for that kind when the pack lists it (no Foe, no
// FORM_MOVES); a pack without it shows the player's Link. Placed LiftFor metres over the player's place.
inline constexpr std::string_view kSpiritKind = "Obj_Fairy";
inline constexpr std::string_view kSpiritActor = "CoopSpiritFairy";
inline std::optional<std::string> SpiritActorFor(std::string_view kind) {
    if (kind != kSpiritKind) return std::nullopt;
    return std::string(kSpiritActor);
}
inline float LiftFor(std::string_view actor) { return actor == kSpiritActor ? 1.0f : 0.0f; }
// An enemy's copy has a BSA (its brain): live once that is read, and the caller moves it. The spirit's fairy is
// stripped of it (docs/heroes-villains.md "The spirit": BSARef out): live once its actor is there, and the copy
// director puts it at the Villain's place each frame (Copy::place), as it does our own fairy.
inline bool HasBsa(std::string_view actor) { return actor != kSpiritActor; }
// Whether the others' form copies are shown: the host's Enemy forms switch, or Heroes vs Villains (its spirits are sent as
// forms and are drawn as copies, whatever the switch: with it off, which is the default, the Villain's Link stayed
// drawn under the fairy).
inline constexpr bool CopiesOn(bool forms_switch, bool hv_on) { return forms_switch || hv_on; }
// fix-hv-link-never-shown-0143 (row 942, phase V2 other screens): the players whose Link copy is hidden here. `by_copies`:
// Copies::HideLinkOf (a live form copy, or the bridge). With Heroes vs Villains on, every Villain (`villains`, from the
// side book: SIDE_STATE) too, whatever their copy's state: before, a Villain's Link copy was drawn on each arrival and
// late join until their fairy or form copy was made (Copies::Delay), and for good when it was never made. Mode off:
// `by_copies` only (unchanged).
inline std::set<std::uint8_t> HideLinkWithSides(std::set<std::uint8_t> by_copies, bool hv_on,
                                                const std::set<std::uint8_t>& villains) {
    if (hv_on) by_copies.insert(villains.begin(), villains.end());
    return by_copies;
}
// R6 (2026-12-09): the players whose tag and map mark count their copy as live. A player in HideLinkOf (`formed`) has
// their Link copy hidden, so it is not in CoopPuppet::LivePuppets (`live`), yet they are shown here as their form's copy
// (an enemy, or a Villain's spirit fairy): without this their name tag was dropped as "no live copy" (row 352).
inline std::uint32_t TagLiveMask(std::uint32_t live, const std::set<std::uint8_t>& formed) {
    for (const std::uint8_t n : formed) {
        if (n < 32) live |= 1u << n;
    }
    return live;
}
bool IsFoeActor(std::string_view actor);
// The copy actors the installed pack has, from its manifest (coop_puppet.json "forms": tools/puppet_pack/build.py
// lists each form's copy beside it, and its Foe from phase A3p): only the copies of kinds the hook knows
// (CoopEnemyForms::kForms), so a kind reaches the others only once it is listed there and its pack has passed the
// pack's checks.
std::set<std::string> PackCopiesIn(std::string_view manifest);

// design-form-attack A3m step 1b (review-0140-e change 1, fact C15): which body lists a copy's clear walks. A plain
// copy: both (entities and sensors: it gives and takes no hit and pushes nobody). A Foe: the ENTITY list only; its
// sensors stay as the pack made them (attack sensors live, target sensors NoHit by A3p (c)).
inline bool ClearsSensors(bool is_foe) {
    return !is_foe;
}

// design-form-attack A3m step 1c (review-0140-e change 3, facts C17 + C18): a Foe copy our Link RIDES (the game's own
// grab: the Player rides the enemy, C2) is never deleted or remade under him: deleting under a Rider that is not idle
// crashed the game (C18). Whatever asks for its delete (PvP off, kind change, back to Link, the player left or
// changed scene, a remake), the delete is HELD while our Rider rides this copy, and after that while the Rider rides
// nothing but is not idle yet (the release landing); the copy is asked Wait ONCE (its grab module ends by its own exit:
// the game's own release, NC3) and takes no other ask. Then the held delete runs once. Still held after
// kHoldLongFrames (the game's longest hold is the kind's MaxRestraintFrame, ReDead 360): said once, the copy stays
// (no forced delete, no ride call of ours).
struct RiderView {
    bool rides_this = false;  // rides_any and the ridden actor ([[rider+0x28]+0x40]) is this copy
    bool rides_any = false;   // [rider+0x38] 1 and [rider+0x30] != -1 (CoopPuppet::ReadRider)
    bool idle = false;        // [rider+0x38] == 0
};
struct Hold {
    bool held = false;
    bool wait_asked = false;
    std::uint32_t frames = 0;
};
enum class HoldStep : std::uint8_t {
    none,      // no delete wanted (or not a Foe): nothing to do
    run,       // the delete / remake runs now (never held, or released: Hold::frames says how long it was held)
    hold,      // held this frame
    hold_wait, // held, and the copy is asked Wait now (once a hold)
    hold_long, // held for kHoldLongFrames now: said once (the copy stays)
};
inline constexpr std::uint32_t kHoldLongFrames = 420;
// One frame of a copy's delete. `delete_wanted`: something asks for this copy's delete / remake now.
HoldStep HoldDelete(Hold& h, bool delete_wanted, const RiderView& rider);

// The copy's own AI asks the game keeps running (falling, landing, its hit reactions, death), as for our own form
// (coop_enemy_forms_game.cpp WorldVerb: Land 32, Fall 33, InterruptSmallHit, InterruptDie). Every other own ask of a
// copy is answered as taken and never runs: only the sender's moves move it.
bool WorldVerb(std::int32_t verb);

// fix-form-copy-reactions-0143: the form's own reactions reach the others' copies. The game asks them on our form
// itself (OnRequest leaves every LeftToGame verb to it), never our pad, so they were never among the moves taken
// (FORM_MOVES): a hit, flinch, knock-down, freeze or death on our form showed nothing on the copy until it went.
// Now each one the form's main slot takes is one more move in the same FORM_MOVES list (no new type, protocol as
// is) and the copy asks it once, in order. Sent: every Interrupt* verb (CoopEnemyFormsGame::kInterruptVerbs) but the
// restraint rides (44 / 45 / 127: they need the other body, the grab's own path carries those). Never Land / Fall: the
// copy is placed every frame with no world contact (layer mask 0), so a sent Fall would have no ground to end on.
bool SentReaction(std::int32_t verb);
// The game's world-verb asks of our form as OnRequest counts them: (count << 32) | the newest asked verb.
inline constexpr std::uint64_t PackAsk(std::uint32_t count, std::int32_t verb) {
    return (std::uint64_t{count} << 32) | static_cast<std::uint32_t>(verb);
}
// One more ask of verb in word (PackAsk): count + 1 and verb the newest, in one compare-exchange, so two asks at the
// same moment from two game threads each add their 1 (a load then a store lost one: design-thread-audit-part2 F1).
// No lock, no wait.
inline void CountAsk(std::atomic<std::uint64_t>& word, std::int32_t verb) noexcept {
    std::uint64_t before = word.load(std::memory_order_relaxed);
    while (!word.compare_exchange_weak(before, PackAsk(static_cast<std::uint32_t>(before >> 32) + 1, verb),
                                       std::memory_order_acq_rel, std::memory_order_relaxed)) {
    }
}
// Once a frame the form's main slot is read (its verb: slot), after it the asks so far (asks, PackAsk: the game's
// ask runs our OnRequest before it stores the slot, so the ask that put a verb there is already counted). left:
// the kind leaves that verb to the game (CoopEnemyFormsGame::LeftToGame, so InterruptDrown only for a kind that
// drowns). The reaction to send now, once: the slot entered a SentReaction verb, or the game asked the verb the slot
// holds again (a second hit of the same reaction). Nothing after InterruptDie (the death is the form's last move).
class Reactions {
public:
    std::optional<std::int32_t> Step(std::int32_t slot, bool left, std::uint64_t asks);
    void Reset() { *this = Reactions{}; }

private:
    std::optional<std::int32_t> last_;
    std::uint64_t asks_ = 0;
    bool died_ = false;
};
// fix-form-copy-reactions-0143, PvP on: a hit on their Foe copy (their hit body here) already shows on it here: the
// game's own reaction to our strike, or ReplayOnCopy's for another player's (the copy's own SmallHit ask, left to the
// game: WorldVerb). The form's reaction to that same hit comes back in FORM_MOVES a round trip later; asked too, the
// Foe would flinch twice. So a sent hit reaction is skipped on a Foe whose own reaction ran within kFoeOwnReactionMs
// (own_ms: the newest such ask, nothing: none): one body shows it, never both. A plain copy (no hit body) and a sent
// InterruptDie (a Foe's Life is held here, it never dies of its own) are never skipped.
inline constexpr std::uint64_t kFoeOwnReactionMs = 1000;
bool SkipSentReaction(bool foe, std::int32_t verb, std::optional<std::uint64_t> own_ms, std::uint64_t now_ms);

// The copy pushes nobody and nothing (review-a105-3): every rigid body of its physics lists gets layer mask 0 through
// the game's own layer-mask setter main+0x15b3a0(body, mask), as the game's ExecutePhysicsChangeRigidBodyEnableLayer-
// MaskByLayerHitMaskEntity node does it (its enter, main+0xdccd70, reads the mask at body+0x120 only when body+0x68 is
// 0 and no change is pending: [body+0x60]+0x100 bit 14), walking the lists as OneshotChangeForceNoHitMode main+0x295f0d0
// does ([[actor+0x270]+0x50]+0x20: entities s32 n +0x18, list +0x20; sensors s32 n +0x38, list +0x40; each entry [+8] a
// group of s32 n +0x10, 0x18-byte items at +0x18, the body at item +8). Cited in P1 f876719d1 (our Link's bodies then).
// The copy is never given its masks back (it is deleted, never shown as a body again); with no world contact it is
// put on its player's sampled place every frame (the anchor Link stands on the form's place on the form's game).
struct Body {
    std::uint64_t body = 0;
    std::uint64_t mask = 0;  // body+0x120
    bool settled = false;    // no pending change (the node's own read rule)
};
// The bodies to set to mask 0 now: each with a layer on and settled, each once; an unsettled one waits a frame.
std::vector<std::uint64_t> BodiesToClear(const std::vector<Body>& now);

// design-form-move P1: the copy takes its player's WHOLE transform (place AND facing), every frame, on every screen.
// The sampled rotation (coop_puppet.h Remote::rotation, a quaternion) becomes rows by CoopPuppet::QuatToMatrix, the
// conversion the puppets already use for Pose (coop_puppet.cpp Director plan: t.rotation = QuatToMatrix(*r.rotation)).
// The actor's transform as the game's setter main+kSetMatrix(actor, 0) applies it: place +0x31c (3 f32), rotation
// rows +0x328 (9 f32, rows of 3) (coop_form_anchor.cpp: one +0x31c..+0x34b transform). The engine's pending transform
// +0x358 / +0x364 (coop_puppet.h kActorPositionRequest / kActorRotationRequest).
using Rows = std::array<float, 9>;
using Place = std::array<float, 3>;
inline constexpr std::uint64_t kSnapPosition = 0x31c;
inline constexpr std::uint64_t kSnapRotation = 0x328;
inline constexpr std::uint64_t kSnapPositionPending = 0x358;
inline constexpr std::uint64_t kSnapRotationPending = 0x364;
inline constexpr float kSnapPlaceM = 0.01f;  // put on its player's place when farther than this
inline constexpr float kSnapRowEps = 0.001f;  // and when any row value differs by more than this
// Rows usable: present and all nine finite (rows not finite: place only).
bool RowsUsable(const std::optional<Rows>& rows);
// What to write this frame: the place when over kSnapPlaceM off; the rows too (when usable) when the place is
// written or any row differs from the copy's own by over kSnapRowEps (its own unread: differs). Nothing: no set.
struct SnapPlan {
    bool place = false;  // write +0x31c
    bool rows = false;   // write +0x328 (+ the pending transform, N3)
};
std::optional<SnapPlan> SnapNow(const Place& at, const std::optional<Rows>& rows_at, const Place& target,
                                const std::optional<Rows>& rows_want);
// The writes of `plan` through `write` (the game guest; a fake in the tests): the place, then the rows, then (N3)
// the pending transform. true = written: the caller makes the ONE kSetMatrix call. false = the place write failed.
using WriteFn = std::function<bool(std::uint64_t at, const void* data, std::size_t size)>;
bool WriteSnap(const WriteFn& write, std::uint64_t actor, const SnapPlan& plan, const Place& target,
               const std::optional<Rows>& rows_want);
// design-form-move N3 (unproven extra, REMOVED in this one function when the next play's "follow: off ... gap" max is
// still over 0.3 m or no smaller): the same place and rows to the engine's pending transform.
void WritePendingTransform(const WriteFn& write, std::uint64_t actor, const Place& target, const Rows& rows);
// For the log: the facing yaw in degrees of rows (their forward, column z, on the ground plane).
float YawDegrees(const Rows& rows);

// design-form-move round 5 P2 (2): the lead of a repeated walk, the same 4 m as the form's own ask (P1 kLeadM: over
// every kind's DistanceSuccess 0..2 m, fact 19, so the move never arrives while the verb is held).
inline constexpr float kRepeatLeadM = 4.0f;
// A kind's locomotion verbs (CoopEnemyForms::Kind walk / run) and whether its move is a hop (Tektites, fact 19).
struct Loco {
    std::int32_t walk = 0;
    std::int32_t run = 0;
    bool hop = false;
};
// design-form-move round 5 P2 (2), gate G6 / M2b: the copy's own step between two sets is a DESIGN QUESTION when its max
// is over 1.5 x the kind's native speed x the frame time (1/30 s; the gate's example: a Wolfos run is 0.33 m a frame).
// Until P1's per-kind native table is on this base the fastest kind's speed is used for every kind (review-0140-d-2
// P2-1): the Wolfos run, 10.0 m/s (design-form-move appendix / design-form-kinds-a section 2) -> 0.5 m.
inline constexpr float kGapFrameS = 1.0f / 30.0f;
inline constexpr float kGapNativeMaxMps = 10.0f;
float GapBoundM(float native_mps = kGapNativeMaxMps);
// The received verb is a walk the copy leads each frame (RepeatNow's `lead`): the kind's walk or run, and not a hop
// kind; never a variation of it (review-0140-j: the ReDead / Gibdo scream Walk:Paralysis is an ability).
// design-forms-487 R1 (6): EVERY received verb is now repeated each frame (Wait and abilities too, as the forming
// player's own carry-on asks them); this only says whether the repeat's place is the walk's lead.
bool RepeatsEachFrame(std::int32_t verb, const Loco& kind, std::string_view variant = {});
// `m` metres ahead of `at` along the facing of `rows` (its forward's flat yaw atan2(rows[2], rows[8]), as the form's
// caller reads Link's facing); rows unusable or with no flat forward: `at`.
Place LeadPlace(const Place& at, const std::optional<Rows>& rows, float m);

// fix-owner5c-u9 (owner5c 8c): the ReDead / Gibdo scream of a formed player's Foe copy. The scream is the game's own
// sensor attack (Redead.action.sleepparalysis: ExecuteSensorHitSetupAttack) on the AI's TARGET (row 230,
// coop_objects_sync.h IsScreamer: an AI targets only its own game's Link). A copy is asked with no AI node
// (kCopyNode): it has no target, so its scream plays and freezes nobody. Our game gives our Link the scream's own hit
// instead (row 230's path, CoopObjects::HurtOurLinkNative, no life: the Player's own SleepParalysis reaction) when
// our Link stands in the scream's reach. A scream ask: the kind's enemy is a screamer and the move is its variant
// Paralysis (coop_enemy_forms_kinds.h special: Walk 1 + "Paralysis").
inline constexpr std::string_view kScreamVariant = "Paralysis";
bool IsScreamAsk(std::string_view enemy, const proto::FormMove& move);
// RedeadParam ParalysisEnableDistMax 5.5 m and ParalysisEnableAngleDiff 45 degrees, one floor 2.5 m: the numbers of
// coop_objects_sync.h kScreamReachM / kScreamAngleDeg / kScreamHighM (checked equal in coop_form_copies_game.cpp).
inline constexpr float kScreamReachM = 5.5f;
inline constexpr float kScreamHighM = 2.5f;
inline constexpr float kScreamAngleDeg = 45.0f;
enum class ScreamReach : std::uint8_t { in, far, other_floor, behind, unknown };
// Whether our Link at `link` is in the scream of a copy at `copy` facing along `rows` (its forward (rows[2],
// rows[8]), as LeadPlace; rows unusable: the distance only, as row 230's InScreamReach with no facing).
ScreamReach ScreamReaches(const Place& copy, const std::optional<Rows>& rows, const Place& link);
std::string_view ScreamReachName(ScreamReach r);

// KILL_CREDIT received: the counter to credit when it is for us (`self`, our player number; 0 not known: none) and
// `counter_of` names one for the dead enemy (CoopEnemyFormsUnlock::CounterFor: a variant folds to the kind it counts).
std::optional<std::uint32_t> CreditFor(const proto::KillCredit& m, std::uint8_t self,
                                       const std::function<std::optional<std::uint32_t>(std::string_view)>& counter_of);

// design-form-damage D3 step 3: a formed player's Foe copy hit our Link (`on_form` false) or our own form in our game:
// the game's own hit, counted by our game from its copy of that enemy's AttackParam (no number of ours). The amount is
// what the Life step took, `life_after` our Link's (or our form's) life after it, `strength` the record's strength word
// (the reaction bytes, for the owner check against design-form-damage-appendix "Numbers").
// design-owner5c-u10: why a Foe's touch took nothing (sum <= 0): our Link (or form) was already down (life 0), its guard
// was on, or the game gave no damage (its invincible frames after a hit).
enum class FoeMiss : std::uint8_t { downed, guard, no_damage };
FoeMiss FoeMissWhy(std::optional<std::int32_t> life_before, bool guard_on);
struct FoeHit {
    std::uint8_t player = 0;  // the formed player whose Foe it is
    std::int32_t amount = 0;
    std::optional<std::int32_t> life_after;
    std::uint32_t strength = 0;
    bool on_form = false;
    std::optional<FoeMiss> miss;  // design-owner5c-u10: the touch took nothing, and why
    std::int32_t verb = 0;  // fix-owner8-form-attacks: the move its Foe copy was asked last at the hit (0: unknown)
};
// fix-owner8-form-attacks (owner 12-09: "Ice attacks dont freeze"): the state a Foe copy's hit that took life puts on our
// Link, from the enemy's own AttackParam DamageElements (its romfs pack, GameBalance/AttackParam; the element names are
// murmur3 hashes: Frozen 2817341698, Fire 1305706849, SleepParalysis 3077636742, Bomb 3237216321):
// - Enemy_Wolfos_White: both attacks Frozen (its claws); Enemy_Freezard: its breath (BasicAttack 112, the attack
//   'フリザドの氷ブレス') Frozen, its body's touch none;
// - Enemy_TorchSlug: both attacks Fire; Enemy_Dodongo: its breath (BasicAttack 112) Fire, its bite Bomb and its tail
//   none;
// - Enemy_ReDead / Enemy_Gibdo: the scream SleepParalysis (no life: asked at the scream, Caller::Scream), the grab none;
// - Bomb (Dodongo, Baby Dodongo bites) and every other kind: plain damage, no state.
enum class HitStatus : std::uint8_t { none, frozen, burning };
HitStatus HitStatusOf(std::string_view enemy, std::int32_t verb);
// test-owner-fix-revert-proof-0141: the Foe hit that holds our Link in that state (coop_form_copies_game.cpp
// NoteFoeStepHit, fix-owner8-form-attacks), moved here unchanged: HitStatusOf for a hit that landed (no miss), took
// life, struck our Link (not our form) and left him alive; none otherwise.
HitStatus HeldStatusOf(const FoeHit& h, std::string_view kind);
std::string_view HitStatusName(HitStatus s);
// The PVP_HURT it sends (attacker = that player; died at life 0: a form's last life downs our Link, D1): none for a
// hit that took nothing or names no player, except a guarded touch (design-owner5c-u10): amount 0, flags guarded, so
// the attacker's game knows its swing was guarded.
std::optional<proto::PvpHurt> HurtOf(const FoeHit& h);
// "form foe: P2's Enemy_IronKnuckle hit our Link: 12 quarters, strength 0x..., life 4" (`kind` empty: not known).
std::string FoeHitLine(const FoeHit& h, std::string_view kind);
// design-owner5c-u10 L3: "form foe: P2's Enemy_Lizalfos touched our Link: sum 0 (guard)".
std::string FoeMissLine(const FoeHit& h, std::string_view kind);

// The form's game: what to send.
class Sender {
public:
    static constexpr std::uint64_t kMovesRepeatMs = 200;
    struct Ours {
        bool on = false;
        std::uint32_t epoch = 0;  // our form Session's epoch (0: none yet)
        std::string kind;         // the enemy (ef::kForms[i].enemy)
        std::string scene;
    };
    struct Out {
        std::optional<proto::PlayerForm> form;
        std::optional<proto::FormMoves> moves;
    };
    // A move our form's game took (the request action verb's answer kActionTaken) in `epoch`, with its variation
    // (design-form-actions-all P2: the request's plug name; empty: the plain command).
    void Taken(std::uint32_t epoch, const proto::BossAction& action, std::string_view variant = {});
    std::uint32_t Seq() const { return moves_.seq; }  // the newest taken move's seq (0 none this epoch)
    // Once a frame in a session. `resend`: a player joined (they hear our form now).
    Out Tick(const Ours& ours, bool resend, std::uint64_t now_ms);
    void Reset();

private:
    std::optional<proto::PlayerForm> sent_;  // the last PLAYER_FORM sent
    std::uint64_t sent_ms_ = 0;
    std::uint32_t moves_epoch_ = 0;
    proto::FormMoves moves_;
    std::uint32_t moves_sent_seq_ = 0;
    std::uint64_t moves_sent_ms_ = 0;
};

// Every other game: the others' forms.
class Copies {
public:
    static constexpr std::uint64_t kStaleMs = 12000;  // no PLAYER_FORM this long: off (two repeats lost, and some)
    static constexpr std::uint64_t kMakeMs = 4000;    // a wanted copy not live this long: given up for its epoch
                                                      // (in this scene of theirs and ours; the game side's Delay
                                                      // holds it while the director still makes or queues it)
    static constexpr std::uint64_t kBridgeOffMs = 750;  // a shown form's off: Link kept hidden this long for a next form
    // A live copy lost here while its form is on (killed on our screen): Link kept hidden this long for the off.
    // The owner's form plays its whole death first (about 1.5 s), so the off comes late (R4, 2026-12-09).
    static constexpr std::uint64_t kLostHoldMs = 3000;
    // `off_hold_ms`: how long a shown form's off keeps the Link hidden for a next form. A Heroes vs Villains Villain
    // is never shown as Link (a form or its spirit), so its game passes kLostHoldMs (R4, 2026-12-09); a running hold
    // is never shortened by an off.
    void Form(const proto::PlayerForm& m, std::uint64_t now_ms, std::uint64_t off_hold_ms = kBridgeOffMs);
    void Moves(const proto::FormMoves& m);
    void Forget(std::uint8_t player);  // PLAYER_LEFT
    void Clear();

    struct Want {
        std::uint8_t player = 0;
        std::uint32_t epoch = 0;
        std::string actor;  // CoopFormCopy_<X>, or CoopFormFoe_<X> (A3m: PvP on for that player)
        bool foe = false;   // actor is the Foe
        bool operator==(const Want&) const = default;
    };
    // Once a frame: the copies to have now. `scene` our scene (none: no copy), `pack` the installed pack's form and
    // copy actors (coop_puppet.json "forms"), `pvp` the players PvP is on for (A3m: their copy is the Foe when the
    // pack has it). A PvP switch changes the wanted actor: that copy is remade as a kind change is (its own make
    // time). `gave_up` gets the players given up this call (for a log line).
    std::vector<Want> Plan(const std::optional<std::string>& scene, const std::set<std::string>& pack,
                           std::uint64_t now_ms, std::vector<Want>* gave_up = nullptr,
                           const std::set<std::uint8_t>& pvp = {});
    // The game's side: whether `player`'s copy of `epoch` is on our actor list now.
    void Live(std::uint8_t player, std::uint32_t epoch, bool live, std::uint64_t now_ms = 0);
    // A3m step 1c: `player`'s new copy waits for their held Foe copy's delete (HoldDelete): its make time starts
    // again each frame of the hold, so a hold is never taken for a copy the game failed to make.
    void Delay(std::uint8_t player, std::uint64_t now_ms);
    // design-form-grab phase 1 step 2: while `player`'s Foe copy holds our Link (the game's own grab: our Rider rides
    // it, CoopFormGrab::Held), their incoming moves are kept (the newest only, as always) and not asked, and the copy
    // is not placed (the game side reads Held(player)). After the hold its first ask is the newest move only (restart):
    // nothing it missed while holding is replayed.
    void HoldBack(std::uint8_t player, bool on);
    bool Held(std::uint8_t player) const;
    // The players whose Link copy is hidden now: their form's copy is wanted and live.
    std::set<std::uint8_t> HideLinkOf() const;
    // One line on why `player`'s Link is (not) hidden now: form, copy and hold state (the "shown again" reason).
    std::string Explain(std::uint8_t player, std::uint64_t now_ms) const;
    // design-forms-native-463 P1 (c, review A1): the enemy kind (PLAYER_FORM's `kind`, "Enemy_Wolfos") `player` is in
    // now by their latest PLAYER_FORM; nothing when they are their Link (off, or never heard).
    std::optional<std::string> FormKindOf(std::uint8_t player) const;

    // design-form-swap-effect-0143 phase 2: the swap swirl on each other player's Link copy, decided here from what
    // this game already knows (nothing is sent). Once a frame after Live: per player, at most one of
    // - in: the first Want of an epoch while their Link copy is shown, when that epoch's PLAYER_FORM on was first heard
    //   at most kSwapFreshMs ago (a repeat heard on a late join or our scene change in: quiet), not `quiet_starts` (our
    //   session just began) and not a `quiet_players` one (a Heroes vs Villains Villain);
    // - cover: the copy's first live frame more than CoopFormSwapEffect::kCoverMs after that in;
    // - out: the frame their Link copy is shown again (HideLinkOf drops them: the off's bridge ran out, given up), or
    //   a new epoch wanted while it is still hidden (their switch: this out, and no in for the next body).
    // Quiet ends (no out): a Villain, a live copy lost here (its kLostHoldMs hold), stale, their form in another
    // scene, the copy given up, or their newest move of that epoch InterruptDie (their death). PLAYER_LEFT forgets.
    static constexpr std::uint64_t kSwapFreshMs = 1000;
    struct Swap {
        std::uint8_t player = 0;
        CoopFormSwapEffect::Emit emit{};  // (none)
        bool went_live = false;           // their copy's first live frame this step
        std::uint64_t live_after_ms = 0;  // ... this long after its want
        bool quiet_end = false;           // the Link copy shown again (or a switch) with a quiet reason: no out
    };
    std::vector<Swap> SwapStep(const std::optional<std::string>& scene, std::uint64_t now_ms, bool quiet_starts,
                               const std::set<std::uint8_t>& quiet_players);

    struct Next {
        std::vector<proto::FormMove> moves;  // to ask in this order
        bool restart = false;                // started from the newest move (fresh copy, or missed some)
    };
    // The moves `player`'s copy of `epoch` asks after `done` (the seq of its newest asked move, 0 none).
    Next After(std::uint8_t player, std::uint32_t epoch, std::uint32_t done) const;
    // design-forms-control-452 P4: of After's moves (in order), the one the copy asks now. Nothing older than (or as
    // old as) the newest move it asked (`done`), and a Walk / Run / Wait is skipped when a newer move that is not one
    // follows: a late walk never cuts a newer attack, and the copy plays each move the form's game played whole (that
    // game asks nothing while its move plays, then its Wait or walk comes as the next seq).
    static std::optional<proto::FormMove> ToAsk(const std::vector<proto::FormMove>& moves, std::uint32_t done);
    // design-forms-native-463 P1 (a): what a copy asks now. A copy has no AI (it is the form's pack, no brain), so it
    // asks with no AI node, as the game's own node-less ask and our own form do (kCopyNode = CoopEnemyFormsGame::
    // kNoNode, main+0xc3290 -> main+0xc08f0): no node learnt, no brain verb set first. Live and a move to ask
    // (ToAsk): asked on that frame; `changed` is the move's own.
    static constexpr std::uint64_t kCopyNode = 0;
    struct Ask {
        proto::FormMove move;
        std::uint64_t node = kCopyNode;
        bool changed = false;
    };
    static std::optional<Ask> AskNow(bool live, const std::vector<proto::FormMove>& moves, std::uint32_t done);
    // fix-form-puppet-mirror-0144: AskNow's move waits for the body shown. The copy's body (its pose track) and place
    // (its sample) are shown CoopShowDelay::Us(player) late, but a FORM_MOVES move was asked the frame it came, so the
    // swing's sound, effect and Foe hit led the swing seen by 2-4 frames. AskClock stamps each move the frame it is
    // first seen (Copies::After's moves; a new epoch or a copy started again forgets the stamps, so a copy starting
    // from the newest move waits once too); a move is due once AskWaitMs (that delay, at most kAskWaitCapMs) has
    // passed since its stamp. Order kept and one a frame as before (the second of two moves that came in one frame
    // was stamped with the first: it goes the frame after it, not a delay later); until then the previous move's
    // each-frame repeat runs on (RepeatNow). Not held: the grab path (coop_form_grab.h, Copies::HoldBack), HoldDelete;
    // SkipSentReaction is judged at the ask. Reactions wait the same (their body shows as late).
    static constexpr std::uint64_t kAskWaitCapMs = 250;
    static std::uint64_t AskWaitMs(std::uint64_t show_delay_us);
    class AskClock {
    public:
        // Each frame, before AskNow: the moves Copies::After gave, the copy's epoch and its newest move asked (done).
        void See(std::uint32_t epoch, std::uint32_t done, const std::vector<proto::FormMove>& moves, std::uint64_t now_ms);
        // Whether move seq may be asked now (wait_ms: AskWaitMs). A seq not seen yet is stamped now.
        bool Due(std::uint32_t seq, std::uint64_t now_ms, std::uint64_t wait_ms);
        // How long seq has waited since its stamp (0: not stamped).
        std::uint64_t WaitedMs(std::uint32_t seq, std::uint64_t now_ms) const;

    private:
        std::uint32_t epoch_ = 0, done_ = 0;
        std::map<std::uint32_t, std::uint64_t> seen_ms_;
    };
    // design-form-move round 5 P2 (2): the copy repeats the verb as the game's own AI asks (fact 1-2). A received
    // locomotion verb (the kind's walk or run; not a hop kind's, whose move is one whole hop, fact 19) is asked once by
    // AskNow, then again EVERY frame until the next FORM_MOVES verb, with changed 0, no start-over flag and the place
    // kRepeatLeadM ahead of the copy along its player's sampled facing (LeadPlace): only the place is updated, the
    // copy's own module moves and animates it. design-forms-487 R1 (6): Wait and abilities are repeated too (`lead`
    // false): the same verb, plug and places as received, no start-over, changed 0, until the next verb. Nothing while
    // the copy's slot holds a world verb (WorldVerb), nor while it is not live.
    static std::optional<Ask> RepeatNow(bool live, const std::optional<proto::FormMove>& repeat,
                                        std::optional<std::int32_t> slot, const Place& at,
                                        const std::optional<Rows>& rows, bool lead = true);
    // fix-form-copy-reactions-0143: the repeat a fresh ask leaves (RepeatNow's repeat): none for verb 0 and for a
    // reaction (SentReaction: asked once, never again when it ends). RepeatNow also asks nothing while the slot holds
    // a reaction.
    static std::optional<proto::FormMove> RepeatOf(const proto::FormMove& asked);
    // fix-form-copy-reactions-0143: the player's copy of that epoch asked InterruptDie. It plays the kind's own death
    // to its end; once it is gone (Live false: the game's death took it, or anything else) it is not made again for
    // that epoch, so their Link copy shows (downed) after it, never a second death. A new epoch is made as always.
    // R2 (combined with NEXT2-15 R4): that death is final, so neither the copy going nor the off holds their Link
    // hidden; a Villain's (never shown as Link: its Form passes kLostHoldMs) keeps the R4 hold for the spirit's form.
    // A lost copy or an off without a sent death keeps the R4 hold as before.
    void Died(std::uint8_t player, std::uint32_t epoch);

private:
    struct Player {
        std::optional<proto::PlayerForm> form;
        std::uint64_t heard_ms = 0;
        std::optional<proto::FormMoves> moves;  // the newest of the newest epoch heard
        bool wanted = false;
        std::string wanted_actor;     // the actor wanted (a PvP switch changes it: made again)
        std::uint64_t wanted_ms = 0;  // since when (this epoch, this scene, this actor)
        std::uint32_t given_up = 0;   // the epoch given up (0 none)
        std::string given_up_scene;   // our scene when it was (fix-hv-spirit-415-0141: another scene of ours asks again)
        bool live = false;
        bool bridge = false;          // a shown form went straight to another: Link kept hidden until it is made
        std::uint64_t bridge_until = 0;  // (an off's bridge ends here unless a new form comes first)
        bool held = false;            // HoldBack on: no ask, no place
        std::uint32_t held_newest = 0;  // the newest move's seq when the hold ended (After restarts below it)
        std::uint32_t held_epoch = 0;
        std::uint32_t died_epoch = 0;  // fix-form-copy-reactions-0143: the epoch whose copy asked its death (0 none)
        bool died_gone = false;        // ... and that copy is gone since: not made again for it
        // fix-form-copy-reactions-0143-r2: the last Form's off hold was longer than kBridgeOffMs (a Heroes vs
        // Villains Villain, never shown as Link): a sent death keeps the R4 hold for the spirit's form.
        bool never_link = false;
        // design-form-swap-effect-0143 phase 2 (SwapStep):
        std::uint32_t heard_epoch = 0;     // the newest epoch whose PLAYER_FORM on was heard, and when first
        std::uint64_t heard_epoch_ms = 0;
        std::uint32_t swap_epoch = 0;      // the body the swirl follows (0 none)
        bool swap_in = false;              // ... its start showed the in (a late live re-covers)
        bool swap_live_seen = false;
        std::uint64_t swap_asked_ms = 0;
        bool swap_hidden = false;          // their Link copy hidden at the last step
        bool swap_lost = false;            // a live copy lost here (Live's kLostHoldMs hold): its end is quiet
    };
    // fix-form-copy-reactions-0143-r2: a sent death of that epoch is final (no next form comes: the Link copy shows
    // at once, no R4 hold) unless the player is never shown as Link (off_hold_ms over kBridgeOffMs: a Villain).
    static bool DeathFinal(const Player& p, std::uint32_t epoch, std::uint64_t off_hold_ms);
    std::map<std::uint8_t, Player> players_;
};

// Row 4 (a), NEXT2-30: on the victim's game a Foe copy swings only at a target its own Target component holds. When
// the copy is asked the charge (RushAttack, verb 116), our own Link goes into its Target slots, as the game's own AI
// fills them: the slot's ActorLink (slot+8: unit +0x10, id +0x18) through the game's ActorLink::Set (main+0x2bc440,
// which keeps the actor's ref count), then its kind (+0x12a: 2 = an actor), its affiliation (+0xdf: 3 = Player), its
// place (+0xe0) and its flags (+0x120, bit 0x2: it holds a place). Component [[actor+0x270]+0x418], 16 slots of 0x130
// from +0x28 (CoopBrainState::addr, row 361); kind / affiliation / id as CoopNaviPos::addr reads them (design-fix-494).
// The Moblin's RushAttack AI reads TargetSlot 1, 0, 0 (puppet_pack ainb int_params): slots 0 and 1 both get it.
namespace aim {
inline constexpr std::uint64_t kSlots = 0x28;
inline constexpr std::uint64_t kSlotSize = 0x130;
inline constexpr std::uint32_t kSlotCount = 16;
inline constexpr std::uint64_t kSlotLink = 0x8;
inline constexpr std::uint64_t kSlotActorId = 0x18;  // = kSlotLink + the link's id (+0x10)
inline constexpr std::uint64_t kSlotAffiliation = 0xdf;
inline constexpr std::uint64_t kSlotPlace = 0xe0;
inline constexpr std::uint64_t kSlotFlags = 0x120;
inline constexpr std::uint64_t kSlotKind = 0x12a;
inline constexpr std::uint32_t kHasPlace = 0x2;
inline constexpr std::uint8_t kActorKind = 2;
inline constexpr std::uint8_t kPlayer = 3;
inline constexpr std::array<std::uint32_t, 2> kAimSlots{0, 1};
inline constexpr std::int32_t kRushAttack = 116;  // (CoopEnemyForms::verb::kRushAttack, checked equal in the glue)
inline constexpr float kReachM = 8.0f;            // (the form's own aim reach, CoopEnemyFormsGame kFoeReachM)
inline constexpr float kMaxDyM = 5.0f;            // (ef::NearestFoe's: a parked body 500 m up is not aimed at)
}  // namespace aim

// The addresses of slot `n` of a Target component at `component` (none: no component or no such slot).
struct AimSlot {
    std::uint64_t slot = 0, link = 0, actor_id = 0, affiliation = 0, place = 0, flags = 0, kind = 0;
};
inline std::optional<AimSlot> AimSlotAt(std::uint64_t component, std::uint32_t n) {
    if (component == 0 || component == ~std::uint64_t{0} || n >= aim::kSlotCount) return std::nullopt;
    AimSlot a;
    a.slot = component + aim::kSlots + n * aim::kSlotSize;
    a.link = a.slot + aim::kSlotLink;
    a.actor_id = a.slot + aim::kSlotActorId;
    a.affiliation = a.slot + aim::kSlotAffiliation;
    a.place = a.slot + aim::kSlotPlace;
    a.flags = a.slot + aim::kSlotFlags;
    a.kind = a.slot + aim::kSlotKind;
    return a;
}
// Whether a Foe copy asked `verb` aims at our Link: the charge, and our Link within the form's reach of the copy (the
// ground distance; not more than kMaxDyM above or below).
inline bool AimsAtUs(std::int32_t verb, bool foe, const Place& copy_at, const Place& link_at) {
    if (!foe || verb != aim::kRushAttack) return false;
    const float dx = link_at[0] - copy_at[0], dy = link_at[1] - copy_at[1], dz = link_at[2] - copy_at[2];
    return std::isfinite(dx + dy + dz) && dy * dy <= aim::kMaxDyM * aim::kMaxDyM &&
           dx * dx + dz * dz <= aim::kReachM * aim::kReachM;
}
// Whether the slot's link must be set again: it names another actor (or none) or is not an actor slot.
inline bool AimLinkStale(std::uint32_t slot_id, std::uint8_t slot_kind, std::uint32_t link_id) {
    return slot_id != link_id || slot_kind != aim::kActorKind;
}

// design-form-moblin-rush-wall-0143: the charge with no actor ahead (a wall, open ground). The Moblin's RushAttack runs to
// Target slot 1's PLACE (its AINB [13] QueryTargetGetTargetInfoPosition, TargetSlot 1 -> MoveTargetPos, read once at the
// module's start), so that slot (and slot 0, which drops a stale actor) gets the rush place the way the game's own
// OneShotTargetSetFromPosAndRot (main+0x891a00, no rotation) puts one: the slot clear main+0x891ca0 (x0 the slot, w1 0,
// w2 0: it releases the slot's ActorLink and resets every field), then +0x124 = 0 (u32), kind +0x12a = 1 (a place),
// place +0xe0 (3 f32), a second vector +0x110 (3 f32, the node's; zero here) and the flags byte +0x120: (b & 0xfc) | 2.
namespace aim {
inline constexpr std::uint64_t kTargetSlotClear = 0x891ca0;  // main+: (slot, 0, 0), called by main+0x891a00
inline constexpr std::uint64_t kSlotValid = 0x124;
inline constexpr std::uint64_t kSlotVelocity = 0x110;
inline constexpr std::uint8_t kPlaceKind = 1;
inline constexpr std::uint8_t kPlaceFlagsMask = 0x3;  // (bit 0 has a rotation, bit 1 has a place)
}  // namespace aim
// The charge's place target: only verb 116, only a finite place (none: no write, the old run on the spot).
inline std::optional<Place> RushPlace(std::int32_t verb, const std::optional<Place>& place) {
    if (verb != aim::kRushAttack || !place) return std::nullopt;
    const Place& p = *place;
    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return std::nullopt;
    return p;
}
// What one Target slot needs for the place WANT: nothing (it holds exactly this place, as a place), the game's clear
// (once per slot per charge: never a call a frame), or the field writes after that clear.
enum class PlaceStep : std::uint8_t { done, clear, write };
inline PlaceStep AimPlaceStep(std::uint8_t slot_kind, std::uint8_t slot_flags, const Place& slot_place, const Place& want,
                              bool cleared) {
    if (slot_kind == aim::kPlaceKind && (slot_flags & aim::kPlaceFlagsMask) == aim::kHasPlace &&
        std::memcmp(slot_place.data(), want.data(), sizeof want) == 0) {
        return PlaceStep::done;
    }
    return cleared ? PlaceStep::write : PlaceStep::clear;
}
// The writes OneShotTargetSetFromPosAndRot makes after its clear (no rotation): Guest is CoopPuppet::Guest (or a fake).
template <class Guest>
bool PutRushPlace(Guest& guest, const AimSlot& s, const Place& place) {
    const std::uint32_t valid = 0;
    const std::uint8_t kind = aim::kPlaceKind;
    const Place none{};
    std::uint8_t flags = 0;
    if (!guest.Read(s.flags, &flags, sizeof flags)) return false;
    flags = static_cast<std::uint8_t>((flags & ~aim::kPlaceFlagsMask) | aim::kHasPlace);
    return guest.Write(s.slot + aim::kSlotValid, &valid, sizeof valid) && guest.Write(s.kind, &kind, sizeof kind) &&
           guest.Write(s.place, place.data(), sizeof place) &&
           guest.Write(s.slot + aim::kSlotVelocity, none.data(), sizeof none) &&
           guest.Write(s.flags, &flags, sizeof flags);
}

// fix-form-copy-tag-marker-0143: where player N is shown here, for everything the other players see or hear "at" them
// (the name tag, the minimap dot, the voice, a Navi locked on them, Teleport to them). While their form's copy is live
// (Copies::HideLinkOf: their Link copy is hidden, parked out of sight) it is the copy: its place (the player's sampled
// place, the copy's snap target) and a head height from the kind's framing radius (Kind::camera_radius_m, never below
// Link's own), so the tag sits over a big kind; else today's answer (the player's network place, Link's head).
struct ShownCopy {
    Place place{};     // the live copy's place (its snap target this frame)
    std::string kind;  // its player's enemy kind (PLAYER_FORM's kind, "Enemy_Dodongo"); "" not known
};
struct Shown {
    Place place{};
    float head_m = 0.0f;  // the top over `place`, metres (the name tag floats just over it)
    bool copy = false;    // from the form copy (else the Link answer as given)
};
// The kind's framing radius (Kind::camera_radius_m) of enemy `enemy`; 0 for a name that is no kind.
float RadiusOfKind(std::string_view enemy);
// The head height over a live copy of `enemy`: its framing radius, never below `link_head` (an unknown kind: Link's).
float HeadOfKind(std::string_view enemy, float link_head);
// `copy` live: its place and HeadOfKind; none (not live, forms off, no copy in our pack, an older peer): `link` and
// `link_head` as they are.
Shown ShownAt(const std::optional<ShownCopy>& copy, const Place& link, float link_head);
// Teleport to a formed player: beside their copy, not inside it: `radius` metres from `them` on the ground plane
// toward `us` (straight +x when we stand on their place), at their height. radius <= 0: `them` as it is.
Place Beside(const Place& them, const Place& us, float radius);
// The one log line on a change of where player N is shown from: "form copy: player N shown place from <copy|link>".
// A player first seen from Link says nothing (today's answer); Forget a player who left.
class ShownFrom {
public:
    // fix-hv-issue-400-0152: from a copy, the line also names the tag spot (at: the copy's place, head: the tag's
    // height over it), so a player log proves where a formed player's or a Villain spirit's tag stands.
    std::optional<std::string> Note(std::uint8_t player, bool copy, const std::optional<Place>& at = std::nullopt,
                                    float head = 0.0f);
    void Forget(std::uint8_t player) { copy_.erase(player); }

private:
    std::map<std::uint8_t, bool> copy_;
};

}  // namespace CoopFormCopies
