// Squadala co-op: row 342 P-ANCHOR (reports/forms-design-342.md section 3): our real Link while the player is in an
// enemy form. He stays in the world (hearts, items, the save, "the player" for scenes, the camera and Navi) but:
// - hidden (his model bits, ef::BodyHide, and his gear pieces, CoopCharColours::HideGear),
// - taking no hit on his sensor bodies (the game's no-hit state, ef::NoHit),
// - his BODY no longer touching the form: the Character entity layer (the layer every enemy body is on) cleared from
//   each ENTITY body's layer mask by the game's own layer-mask setter, kept masks given back on leave (EntityOff);
//   every other layer is kept (ground, floor switches' player check), and his SENSOR bodies are kept, so loading
//   zones, exits and doors still see him,
// - his character controller in the game's own "Free" move state (MoveState), so it neither falls nor snaps,
// - put on the form's place each frame (the form's actor place = its ground point; no height added) by the
//   physics-aware setter (CoopPuppet::addr::kSetMatrix).
// Why: with his entity bodies on, his body and the form's overlap on one spot and push each other every physics step;
// he was put back the next frame and the camera, which follows him, shook (design section 3, case A).
//
// Every address below cites the game function it was read from (dump/generated/main, lifted main.plain).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_char_colours.h"
#include "coop_enemy_forms.h"
#include "coop_puppet.h"

namespace CoopFormAnchor {

namespace addr {
// Link's physics: [[actor+0x270]+0x50]+0x20 = his body lists, as the game's OneshotChangeForceNoHitMode
// (main+0x295f0d0) walks them: entities s32 n +0x18, list +0x20; sensors s32 n +0x38, list +0x40; each entry [+8] a
// group of s32 n at +0x10, 0x18-byte items at +0x18, the body at item +8 (cited in f876719d1, review-c123-27 OK).
inline constexpr std::uint64_t kComponentPhysics = 0x50;
inline constexpr std::uint64_t kPhysicsBodies = 0x20;
inline constexpr std::uint64_t kEntityCount = 0x18, kEntityList = 0x20;
inline constexpr std::uint64_t kSensorCount = 0x38, kSensorList = 0x40;
inline constexpr std::int32_t kMaxBodyList = 64;  // (a sanity bound for the read)
// Exits / areas see Link by his SENSOR Player_ForArea (Player_Base.pack Phive/RigidBodySensorParam/Player_ForArea,
// LayerSensor Player); his entity bodies are Player_ElasticBody* / CharacterMatterRigidBodyParam Player*
// (LayerEntity Player): reports/native-player-0121-4.md "Where the rest really lives". Only entities go off.

// The game's layer-mask setter main+0x15b3a0(body, u64 mask): for each layer bit 0..22, set in the mask = enabled
// (body+0x98 |= bit, body+0xa0 &= ~bit), clear = disabled (the other way), then body+0x100 |= 0x4000 (a change
// pending, applied by the physics step). Mask 0 = no layer on: the body touches nothing.
// The node ExecutePhysicsChangeRigidBodyEnableLayerMaskByLayerHitMaskEntity (name main+0x3da2fd0, GetName
// main+0x278c990) enter main+0xdccd70 keeps the body's mask u64 body+0x120, read so only when body+0x68 is 0 and no
// change is pending ([body+0x60] 0, or [[body+0x60]+0x100] bit 14 clear), and its leave main+0xc64250 gives it back.
inline constexpr std::uint64_t kLayerMaskSetter = 0x15b3a0;
inline constexpr std::uint64_t kBodyMask = 0x120;
inline constexpr std::uint64_t kBodyPendingA = 0x68;
inline constexpr std::uint64_t kBodyPendingB = 0x60;
inline constexpr std::uint64_t kBodyPendingFlags = 0x100;
inline constexpr std::uint64_t kBodyPendingBit = 1ull << 14;

// Entity layer indices = the bits of a body's layer mask: Bootup.Nin_Ounce_NVN2.pack Phive/Config/PhiveConfig.byml
// LayerEntityCollection (0 Object, 1 SmallObject, 2 GroundObject, 3 Player, 4 Character, ... 21 CameraAlphaCtrlCheck;
// 22 layers, inside the setter's bits 0..22); its LayerHitMaskEntityCollection values use the same bits (Default
// 0x3fffff = all 22, HitOnlyPlayer 0x208008 = Player|CustomReceiver|CameraAlphaCtrlCheck). Every form's enemy body is
// LayerEntity Character (Enemy_Stalchild_Body, Enemy_Stalfos_Body_0/1, Enemy_Wolfos_Body_0, Enemy_Octorok_MainBody,
// Enemy_Keese Enemy_Base, Enemy_Moblin_Club: their RigidBodyEntityParam), Link's are Player (Player, PlayerWeight,
// Player_ElasticBody*). Only Character goes off: Link's body stops touching the form (and every other Character body:
// enemies, NPCs), and keeps the rest. Why not all layers (f876719d1's mask 0): floor switches see the player by an
// ENTITY body (Obj_StepSwitch_A_01 SwitchStep_CheckPlayerOn: LayerEntity SmallObject, EnableLayerHitMask
// HitOnlyPlayer), so mask 0 would hide Link from them. Doors and zones see him by SENSOR layers only (their sensors'
// LayerHitMaskSensor bits are LayerSensorCollection's: HitToPlayer 0x80004 = sensor Player|CustomReceiver,
// HitToPlayerAndAnimal 0x80024, door Tgt FilterAttack), so they never needed his entity bodies.
inline constexpr std::uint64_t kLayerCharacter = 4;
inline constexpr std::uint64_t kCharacterBit = 1ull << kLayerCharacter;
// design-forms-0433 F4 (row 476): the same table's index 3 = Player, the layer Link's entity bodies are on. Many forms
// have an entity body whose mask is HitOnlyPlayer (0x208008: Enemy_Wolfos_Body_0, Enemy_LikeLike_SmallBody, Iron
// Knuckle Body_2/3, Stalfos Body_1, Lizalfos_AntiOverlapPlayer ...; pack scan reports/design-form-move-tools/
// forms0433_layers.py): it still asks to hit our hidden Link, who is set inside the form every frame (push + shake).
// While our form is live the Anchor takes this bit off the FORM's entity bodies.
inline constexpr std::uint64_t kEntityLayerPlayer = 3;
inline constexpr std::uint64_t kPlayerBit = 1ull << kEntityLayerPlayer;
// A body's layer as the game's per-body layer setter main+0x8d53c0(body, layer) reads it before it writes (dump
// generated/main/c_051.cpp f_71008d53c0): a change pending ([body+0x60] set and its +0x100 bit 12) -> the u32 at
// [body+0x60]+0x90, else [[body+0x150]+8] & 0x3f. Layer numbers: PhiveConfig LayerSensorCollection ([7] PlayerAttack,
// [8] EnemyAttack, [2] Player, [3] Enemy; design-form-attack A4 / 3c, read in the romfs' Bootup pack 12-04). Read only,
// for the log (design-form-attack A1 steps 4 and 4c).
inline constexpr std::uint64_t kBodyLayerInfo = 0x150, kBodyLayerInfoLayer = 8;
inline constexpr std::uint32_t kBodyLayerBits = 0x3f;
inline constexpr std::uint64_t kBodyPendingLayer = 0x90;
inline constexpr std::uint64_t kBodyPendingLayerBit = 1ull << 12;
inline constexpr std::uint32_t kLayerPlayerAttack = 7, kLayerEnemyAttack = 8, kLayerPlayer = 2, kLayerEnemy = 3;

// The game's no-hit setter main+0x158d40(body, flag) (ef::NoHit has the citations).
inline constexpr std::uint64_t kNoHitSetter = 0x158d40;
// design-fix-492 F1 (rows 492/495/488): Link's ENTITY bodies no-hit too while he is hidden in a form. The game's
// OneshotChangeForceNoHitMode main+0x295f0d0 does the same with IsChangeEntity: it walks the ENTITY list first
// (lists+0x18 n / +0x20 list, dump/generated/main/c_237.cpp f_710295f0d0 :42949-42957, setter call :43008 at
// 0x710295f268), then the sensor list (+0x38 / +0x40, :43048-43056, setter call :43107), each body through the map at
// [[actor+0x270]+0x240] (ef::NoHit).
// The setter only queues the flag (c_007.cpp f_7100158d40 :35496: under the body lock +0x38 it puts the value in the
// pending change [body+0x60]: u32 +0xf8 bit 0, then +0x100 |= bit 19); the physics step moves it to body+0x70 bit 11.
// What the flag does (read R1, fix-492): the physics pair/query filter drops a body with bit 11 for every query whose
// config byte +0x4c has bit 3 (c_008.cpp f_7100166850 :4708-4710, f_710016dba0 :17747-17749 / :17981-17983, beside the
// active bit 6 and the +0x120 mask test; bodies on layer 14 / 18 exempt). Read back the frame after (reviewer cond. 2).
inline constexpr std::uint64_t kBodyFlags = 0x70;
inline constexpr std::uint64_t kBodyNoHitBit = 1ull << 11;
inline constexpr std::uint64_t kBodyPendingNoHit = 0xf8;           // u32 in [body+0x60], bit 0 = the queued flag
inline constexpr std::uint64_t kBodyPendingNoHitBit = 1ull << 19;  // [[body+0x60]+0x100]: a no-hit change queued
// design-fix-492 F1b: our FORM's main body (its first entity body on entity layer Character) put on entity layer Player
// by the game's per-body layer setter main+0x8d53c0(body, layer) (c_051.cpp f_71008d53c0; read rule kBodyLayerInfo
// above), so floor switches (SwitchStep_CheckPlayerOn: EnableLayerHitMask HitOnlyPlayer) see the form as they saw Link.
// ON (fix-form-switch; was off by Coordinator #263 / review-0140-n for "a new push source on the form"). What pairs
// with a body on entity layer Player, and why none of it pushes the form at rest:
// - our hidden Link (layer Player, his PlayerWeight mask FilterWaterCharacter 0x38bedf HAS the Player bit): with F1b on
//   his entity bodies lose the Player bit too (kLinkOffBits), and the form's lose it by F4, so neither side's mask asks
//   for the other's layer (a one-sided or a two-sided mask test alike), on top of F1's no-hit;
// - real enemies' HitOnlyPlayer / AntiOverlapPlayer bodies: they push the form only when it walks into them, as they
//   push Link (the native reading of "the form is the player"; the form's Character body met them before too);
// - other players' Links: they bump the form as they bump Link.
// The body asked is the first entity body on entity layer Character whose mask has SmallObject (kSmallObjectBit: the
// floor switch's own layer, Obj_StepSwitch SwitchStep_CheckPlayerOn LayerEntity SmallObject), else the first one on
// Character. The setter takes ENTITY indices for entity bodies: it reads the field [[body+0x150]+8] & 0x3f, which reads
// 4 (Character, entity table) on the form's body before we call it, and the read-back proves the change (else F1a).
// Off: a formed player presses no floor switch (F1a).
inline constexpr std::uint64_t kBodyLayerSetter = 0x8d53c0;
inline constexpr bool kFormPressesSwitches = true;
inline constexpr std::uint64_t kSmallObjectBit = 1ull << 1;
// Link's entity bodies while hidden: the Character bit off (the form's layer), and with F1b the Player bit (the form's
// main body's layer then) off too; every kept mask is given back on leave.
constexpr std::uint64_t LinkOffBits(bool form_presses_switches) {
    return kCharacterBit | (form_presses_switches ? kPlayerBit : 0);
}
inline constexpr int kReadBackFrames = 30;  // frames F1's read-back / F1b's layer check wait before they log anyway

// The node ExecutePhysicsSetCharacterMoveStateFree: name main+0x3ccb64f, GetName main+0x2791340 (vtable slot at
// main+0x49bb608; file 0x49b9958), enter (GetName slot +0x50) main+0x2791100, leave (+0x60) main+0x27912a0, which
// calls main+0x2791210 when its param byte [[node+0x20]] is 1. Both take the node's actor [[[node+8]+8]+0x1f0] and
// its controller [[[[actor+0x270]+0x50]+0x20]+0x10]+8 (0: nothing done), the controller's move-state machine
// m = [controller+0x48]: the state now s32 m+0x58 (3 states, at m+0x40), the one before s32 m+0x5c.
// enter: state now not 2 -> the old state's exit (its vtable +0x38), its s32 +0x14 and byte +0x18 cleared,
//        m+0x5c = old, m+0x58 = 2 (Free). Writes the node's own result word node+0x18 and byte node+0x1f.
// leave (main+0x2791210): state now not 0 -> the same exit, m+0x58 = 0 (on the ground).
inline constexpr std::uint64_t kFreeEnter = 0x2791100;
inline constexpr std::uint64_t kFreeLeave = 0x2791210;
inline constexpr std::uint64_t kNodeActor = 0x1f0;
inline constexpr std::uint64_t kCct = 0x10, kCctController = 0x8;
inline constexpr std::uint64_t kControllerStates = 0x48, kStateNow = 0x58;
inline constexpr std::int32_t kStateGround = 0, kStateFree = 2;

// An actor's u32 id ([actor+0x18], what ActorLink::Set main+0x2bc440 stores and the Navi manager's target id holds);
// -1 none. design-fix-493-2 phase 1: the lock-on cursor manager's link ([main+0x4e24b28]+0xb38) is NOT read here any
// more: it is "the actor the cursor works from" (our own Link by default, the last target after a lock), never
// "locked now" (game1 7735/9702), so every form was aimed at itself.
inline constexpr std::uint64_t kActorId = 0x18;
inline constexpr std::uint32_t kNoLock = 0xffffffffu;
}  // namespace addr

// Case B check: our lock-on names our own form (the form's id read, the lock set and not none).
inline bool SelfLock(std::uint32_t lock_id, std::uint32_t form_id) {
    return lock_id != addr::kNoLock && lock_id == form_id;
}

// design-fix-493-2 phase 1 (section 2): a lock is live this frame only when our own Navi's "locking on" XLink property
// (CoopNaviState::kLockingOn, read with no session check: CoopFairy::OwnLockingOn) is 1 AND her manager's target id
// (CoopNaviState::NaviTarget navi_id, Navi manager + 0xa78) is set; the target is that id. Unread LockingOn (no Navi,
// a load) or unread / none id: no lock.
inline std::optional<std::uint32_t> LiveLock(std::optional<std::int32_t> locking_on, std::uint32_t navi_id) {
    if (!locking_on || *locking_on == 0 || navi_id == addr::kNoLock) return std::nullopt;
    return navi_id;
}

// design-fix-493-2 10.4 + 11.4 (row 493 phase 2 GATE LOG, read only, nothing changes in play): our Link's attention
// receiver recv = [[link+0x270]+0x158] as one line, to name which gate empties his lock-on list while formed:
// `anchor attn: f <n> req464 <actor+0x464> flags1bc <recv+0x1bc> t180 <recv+0x180> all <+0x28> cat1 <+0x3c>
//  starts <11 s32 +0x38..+0x60> lock <+0x78> valid <k> rec0 <record+0x20> st <record+0x40> cmd <+0xc8> res <+0xcc>
//  state <m+0x58> nohit <n> placed <0|1>`; `recv none` when the receiver is unread. `state` nullopt prints `-`.
// rec0/st: the first lock node's record when lock >= 1, else the first category-1 entry's, else `-`.
std::string AttnLine(CoopPuppet::Guest& guest, std::uint64_t link, int frame, std::optional<std::int32_t> state,
                     std::size_t nohit, bool placed);
// G1 (actor+0x464 & 0xC4): the actor's request tree (+0x468; key:mask, at most 12, coop_puppet.cpp's walker) as text.
std::string RequestList(CoopPuppet::Guest& guest, std::uint64_t actor);
// The line's throttle: frames -1 (the last frame as Link, stashed) to 5 of a spell, then every 60th frame (at most
// 10 of those a spell), first kSpells spells of a session (an Anchor's life; a new game does not reset it).
struct AttnLog {
    static constexpr int kSpells = 3, kEarly = 5, kEvery = 60, kLate = 10;
    // owner8 form control (D1 N5 without the stagger, coordinator Q1): every kDenseEvery frames up to kDenseTo too.
    static constexpr int kDenseEvery = 5, kDenseTo = 70;
    int spells = 0;
    int frame = -1;  // this spell's frame (-1: not in a logged spell)
    int late = 0;    // every-60 lines this spell
    bool reqs_said = false;
    std::string before;  // the last frame as Link, for f -1
};

// Link's entity bodies off the Character layer (mask & ~kCharacterBit) and back: f876719d1's reviewed BodyOff rules,
// on the entity list only. design-forms-0433 F4: the bit is a constructor value (kCharacterBit for Link; kPlayerBit
// for our form's own entity bodies).
class EntityOff {
public:
    explicit EntityOff(std::uint64_t bit = addr::kCharacterBit) : bit_(bit) {}
    std::uint64_t Bit() const { return bit_; }
    struct Body {
        std::uint64_t body = 0;
        std::uint64_t mask = 0;  // body+0x120
        bool settled = false;    // no pending change (the node's own read rule)
    };
    using Set = std::pair<std::uint64_t, std::uint64_t>;  // (body, mask): one setter call
    // A frame in the form: the bodies read now; the calls to make now (each settled body with the Character layer on:
    // its mask kept and set without it; a body the game turned it on again in between keeps its newer mask as the
    // one given back).
    std::vector<Set> Off(const std::vector<Body>& now);
    // Leaving: the bodies read now; the calls giving back each kept mask to a body still listed and still at the mask
    // we set (one the game set itself in between keeps the game's). Nothing kept afterwards.
    std::vector<Set> Back(const std::vector<Body>& now);
    std::size_t Kept() const { return kept_.size(); }
    void Reset() { kept_.clear(); }

private:
    std::uint64_t bit_;
    std::vector<Set> kept_;
};

// design-form-attack A1 step 4 (read only, for the owner's log; no behaviour). Free functions; the Anchor logs it
// once per form from Anchor::Hide (fable-gate-0140c M5):
// - an actor's sensor bodies (its physics' sensor list, walked as the entity list);
std::vector<std::uint64_t> SensorBodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor);
// - each body's live layer as the game's layer setter reads it (addr::kBodyLayerInfo); none when any read fails;
std::optional<std::vector<std::uint32_t>> SensorLayers(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& bodies);
// - the line, e.g. "follow: the form's sensor layers: 2 2 7 7 7 (3 attack sensors on PlayerAttack, 2 target sensors
//   on Player)"; any still on EnemyAttack or Enemy are named (the pack edit did not reach the body);
std::string SensorLayersLine(const std::vector<std::uint32_t>& layers);
// - all three for `form`: the line once its sensor bodies are there and read, else none (try again next frame).
std::optional<std::string> FormSensorLayersNote(CoopPuppet::Guest& guest, std::uint64_t form);

// owner8 form control P3 (design-owner8-form-control D1 section 3 P3, fact 11): while formed, our Link's attention
// list is empty ("all 0" on 37 of 38 `anchor attn` lines = gate G3 with nothing seen, design-fix-493-2 s11.1/11.4).
// Of the three Anchor steps that can make the game stop seeing him (place set, entity layers, sensor no-hit), the
// sensor no-hit is the one taken from code: the no-hit flag drops a body from EVERY physics pair and query whose
// config byte +0x4c has bit 3 (c_008.cpp f_7100166850 :4708-4710, f_710016dba0 :17747-17749; addr::kBodyNoHitBit),
// and it was set on ALL his sensor bodies, so a contact/query-fed list loses every category at once (what "all 0"
// shows; a range or line test would keep far/near targets apart). The place set leaves him on the player's own spot
// among the same targets (a range test passes there), and the entity layers change only ENTITY masks (the Character
// bit; sensors and queries of other layers untouched). Kept purpose: he takes no hit. Enemy attacks (EnemyAttack)
// hit the sensor layer Player (addr::kLayerPlayer, the form's own "target sensors on Player", design-form-attack
// A4), so the no-hit stays on his Player-layer sensors and on any whose layer is unread; his sensors on any other
// layer (the attention receiver's, if it is a sensor) keep their hit. The other two steps stay as they were: if the
// `anchor attn` lines still read `all 0`, the next round takes the place set (`placed 1` on the same lines), then the
// entity layers. Pure.
inline bool SensorNoHit(std::optional<std::uint32_t> layer) {
    return !layer || *layer == addr::kLayerPlayer;
}

// The controller's Free move state: the call to make this frame.
class MoveState {
public:
    enum class Do : std::uint8_t { none, free, back };
    // `in_form`: the form is live; `now`: the state read now (none: unread, nothing done).
    // In the form: Free asked while the state is not Free (asked again if the game changes it back). A state that was
    // Free before our first ask is the game's: never given back by us. Leaving: back to the ground only when we set
    // Free and it is still Free (a state the game changed itself is left as it is).
    Do Step(bool in_form, std::optional<std::int32_t> now);
    bool Ours() const { return ours_; }
    void Reset() {
        ours_ = false;
        seen_ = false;
    }

private:
    bool ours_ = false;  // we set Free in this spell
    bool seen_ = false;  // the first state of this spell was read
};

// fix-493 (rows 456/493, reports/fix-493-ztarget.md R2.4 as amended by R3.1-R3.4 and R4.1-R4.3): the GROUND WINDOW.
// Cause under test (C1): our hidden Link's controller in the game's Free move state may keep his lock-on from finding a
// target. While the player stands still in a form with nothing targeted, the Anchor gives his controller back to the
// ground move state (kFreeLeave) and stops putting him on the form (no kSetMatrix: Link and form stand still, nothing
// fights); any input closes it again (Free asked by MoveState's own path, kSetMatrix resumes once Free reads back).
// The winner line ('anchor lock: ground window f<n>: navi target <id> after <k> frames' / '... no target in <k>
// frames') names whether C1 is the cause. The window needs form_ != 0 AND MoveState::Ours() (a Free the game set is
// never touched; a Link with no form, downed or not, never has one), and Link only ever gets pad::LinkInForm bits and
// stick 0 in a form (coop_enemy_forms_game.h pad::LinkInForm, .cpp OnPad's return), the window's eaten reads included.
// One frame's inputs (all read by the Anchor or its caller this frame).
struct GroundIn {
    int formed = 0;                         // frames this form has been live (1 on its first)
    bool ours = false;                      // MoveState::Ours(): we set Free this spell
    std::optional<std::int32_t> state;      // Link's controller move state now (none: unread)
    std::optional<std::uint32_t> navi_id;   // Navi manager's target id (addr::kNoLock none; none: unread)
    std::optional<int> neutral_reads;       // the pad side's neutral reads in a row (none: not given this frame)
    std::uint8_t pad_close = 0;             // the pad side saw input while the window was on (kPad*)
    std::optional<std::uint64_t> pad_reads; // the pad side's read count (none: not given this frame)
    std::optional<float> drift_m;           // Link off the form's place, flat (none: unread)
    std::optional<float> drop_m;            // how far Link's y is under the form's (none: unread)
};
class GroundWindow {
public:
    enum class Do : std::uint8_t { none, open, hold, close };
    static constexpr int kFormedFrames = 60;    // R3.2: the form live >= 60 frames
    static constexpr int kNeutralReads = 30;    // R3.2: the pad neutral 30 reads in a row
    static constexpr int kPadQuietFrames = 10;  // R3.3 "the pad side unread": no new pad read for this many frames
    static constexpr int kCloseFrames = 30;     // review-4 note: no Free read back this long after a close: uneaten
    static constexpr float kDriftM = 0.30f, kDropM = 0.5f;  // R3.3 guards
    static constexpr std::uint8_t kPadButton = 1, kPadStick = 2;  // GroundIn::pad_close
    Do Step(const GroundIn& in);
    // The open's ground-state call could not be made (its node write failed): off and latched in the same frame.
    void OpenFailed();
    // Form end / swap / game or Link change (R4.2): off, nothing eaten, no call, no latch.
    void Clear();
    bool On() const { return on_; }
    // After a close, until Free reads back (or kCloseFrames): the pad stays eaten, Link is not set on the form.
    bool Closing() const { return closing_; }
    bool Latched() const { return latched_; }
    const char* Why() const { return why_; }
    int Frames() const { return frames_; }
    std::optional<std::uint32_t> Target() const { return target_; }
    // The Navi target first seen this window, once (for the winner line).
    std::optional<std::uint32_t> TakeNewTarget() { return std::exchange(new_target_, std::nullopt); }
    // The close ran out of kCloseFrames with no Free read (logged once).
    bool TakeCloseTimedOut() { return std::exchange(close_timed_out_, false); }

private:
    bool on_ = false, closing_ = false, latched_ = false, close_timed_out_ = false;
    const char* why_ = "";
    int frames_ = 0, close_wait_ = 0, pad_quiet_ = 0;
    std::uint64_t last_pad_ = 0;
    std::optional<std::uint32_t> target_, new_target_;
};

// A node for the Free node's functions: they read only [[[node+8]+8]+0x1f0] (the actor) and write node+0x18 (u32)
// and node+0x1f (byte). Laid out in one game block at `at`: node at +0, its +8 -> at+0x40, whose +8 -> at+0x80,
// whose +0x1f0 = the actor.
struct FakeNode {
    static constexpr std::size_t kSize = 0x280;
    static std::array<std::uint8_t, kSize> Build(std::uint64_t at, std::uint64_t actor);
};

// The whole anchor, driven by the forms caller one game call at a time (as CoopEnemyFormsGame's Caller::Next):
// Begin once a frame, then Next until it gives none, Answer after each call it gave.
class Anchor {
public:
    using SayFn = std::function<void(const std::string&)>;
    // fix-493: the ground window's pad side (window on, close pending), told on every change (the caller stores it
    // for its pad thread, coop_enemy_forms_game.cpp OnPad). Called before the open's call is returned.
    using GroundOutFn = std::function<void(bool on, bool closing)>;
    explicit Anchor(SayFn say, GroundOutFn ground_out = {}) : say_(std::move(say)), ground_out_(std::move(ground_out)) {}

    // A new frame. `main` 0: no game (all ours dropped). `link`: our Link's actor (0 none: his bodies went with him,
    // nothing of ours is called on them). `form`: the live form's actor (0: none, Link given back), `form_at` its
    // place (actor +0x31c). `form_rows`: the form's 3x3 rotation rows (actor +0x328, CoopPuppet::addr::kActorRotation),
    // copied onto Link with the place so he faces as the form does (design-forms-control-452 P3 facing, 12-03: the
    // setter takes the whole +0x31c..+0x34b transform); none or not finite: the place only. `keep_hidden`
    // (design-form-unlock-counts phase 4, form to form): with no form, a Link hidden by the last form stays hidden (no
    // Show: no "anchor: off") until the next form is live; never hides a Link that is shown.
    void Begin(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t form,
               const std::array<float, 3>& form_at, const std::optional<std::array<float, 9>>& form_rows = std::nullopt,
               bool keep_hidden = false);
    // Heroes vs Villains spirit (coop_hv_spirit_game.h): a new frame with no form. `hide`: our Link hidden and no-hit
    // as under a form (Hide), with no move state or placing; false: shown again (Show). Next then gives its calls.
    void BeginHidden(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, bool hide);
    // The next game call this frame (none: nothing more this frame).
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest);
    void Answer(std::uint64_t result);
    bool Hidden() const { return hidden_; }
    // Our lock-on target this frame (set in Begin while a form is on, from the live lock SetLiveLock gave): the target
    // actor's id; none when no live lock, or it names our own form or our own hidden Link (logged).
    // design-forms-control-452 P3, design-fix-493-2 phase 1.
    std::optional<std::uint32_t> LockTarget() const { return lock_; }
    // design-fix-493-2 phase 1: the live lock (LiveLock) for the NEXT Begin, from its caller; consumed by that Begin
    // (not set: no lock). Begin drops it when it names our own form or our own hidden Link.
    void SetLiveLock(std::optional<std::uint32_t> id) { live_lock_ = id; }
    // fix-493 R3.2: Navi's manager target id this frame (addr::kNoLock: none), read with the live lock; consumed by
    // the next Begin (not set: unread, the window does not open).
    void SetNaviTarget(std::uint32_t navi_id) { navi_set_ = navi_id; }
    // fix-493 R3.3: the pad side this frame (neutral reads in a row, input seen while on, the read count); consumed
    // by the next Begin (not set: the pad side unread).
    struct GroundPad {
        int neutral_reads = 0;
        std::uint8_t close = 0;
        std::uint64_t reads = 0;
    };
    void SetGroundPad(const GroundPad& pad) { pad_set_ = pad; }
    const GroundWindow& Ground() const { return ground_; }
    bool FreeOurs() const { return state_.Ours(); }  // MoveState::Ours() (fix-493 pins)
    // design-form-move P1 (7), N3's check: how far Link was off the body before each set (his place read in Begin,
    // the frame after a set, against the form's place), logged at each form's end ("anchor: Link off the body ...").
    struct Gap {
        std::uint64_t frames = 0;
        float sum_m = 0;
        float max_m = 0;
    };
    const Gap& GapNow() const { return gap_; }
    // design-forms-487 P0 (row 488, read only, for the "form loco: DRIFT" line): an actor's entity bodies with their
    // masks and pending state as the node reads them (Entities), and our Link's controller move state s32 [m+0x58]
    // (StateNow; 2 = Free). Nothing is written or called.
    static std::vector<EntityOff::Body> BodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
        return Entities(guest, actor);
    }
    std::optional<std::int32_t> LinkState(CoopPuppet::Guest& guest) const { return StateNow(guest); }
    // design-fix-492 F1b: whether our form's main body goes on entity layer Player (addr::kFormPressesSwitches; the
    // unit test turns it on).
    // (before the first frame only: Link's off bits follow it, addr::LinkOffBits)
    void SetFormPressesSwitches(bool on) {
        form_presses_switches_ = on;
        entities_ = EntityOff{addr::LinkOffBits(on)};
    }
    // design-fix-492 F1: how many of Link's entity bodies hold our no-hit now (map bit or set directly).
    std::size_t EntityNoHitCount() const { return entity_no_hit_.Count() + entity_direct_.size(); }

private:
    enum class Pending : std::uint8_t { none, malloc, call };
    struct Slot {
        std::uint64_t body = 0;
        std::uint64_t value_at = 0;
        bool entity = false;  // design-fix-492 F1: one of Link's entity bodies (else a sensor body)
    };
    // Link's sensor bodies and `entity_bodies` that are keys in his no-hit map, each with its value's address.
    std::vector<Slot> NoHitSlots(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& entity_bodies) const;
    // design-fix-492 F1: Link's entity bodies no-hit while hidden (the calls), their read-back, and their leave.
    void EntityNoHit(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& bodies, const std::vector<Slot>& slots);
    void EntityNoHitReadBack(CoopPuppet::Guest& guest);
    void EntityHitAgain(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& bodies,
                        const std::vector<Slot>& slots);
    // design-fix-492 F1b (behind form_presses_switches_): our form's main body on entity layer Player.
    void FormOnPlayerLayer(CoopPuppet::Guest& guest, const std::vector<EntityOff::Body>& form_bodies);
    // An actor's ENTITY bodies (Link's, or design-forms-0433 F4 our form's), each with its mask as the node reads it.
    static std::vector<EntityOff::Body> Entities(CoopPuppet::Guest& guest, std::uint64_t actor);
    std::optional<std::int32_t> StateNow(CoopPuppet::Guest& guest) const;
    void CheckSelfLock(CoopPuppet::Guest& guest, std::optional<std::uint32_t> live_id);
    void Hide(CoopPuppet::Guest& guest);
    void Show(CoopPuppet::Guest& guest);
    void Drop();
    // A read the anchor needs failed: logged once a spell by name (design-forms-control-452 P1, N2's check).
    void Failed(std::uint32_t bit, const char* what);
    static constexpr std::uint32_t kFailFlags = 1, kFailSensors = 2, kFailEntities = 4, kFailState = 8;
    CoopCharColours::Game GameOf(CoopPuppet::Guest& guest) const;
    std::optional<CoopPuppet::Call> FreeCall(CoopPuppet::Guest& guest, std::uint64_t function);
    // fix-493: one ground window step this frame (its lines logged), the pad side told of changes, and off (why).
    GroundWindow::Do GroundStep(CoopPuppet::Guest& guest, std::optional<std::int32_t> state);
    void GroundPublish();
    void GroundOff(const char* why);
    void GroundNoTarget();

    SayFn say_;
    GroundOutFn ground_out_;
    GroundWindow ground_;
    int formed_ = 0;  // frames the current form has been live
    std::optional<std::uint32_t> navi_set_, navi_;  // SetNaviTarget, and this frame's
    std::optional<GroundPad> pad_set_, pad_;         // SetGroundPad, and this frame's
    bool out_on_ = false, out_closing_ = false;      // what the pad side was last told
    std::uint64_t main_ = 0, link_ = 0, form_ = 0;
    std::array<float, 3> form_at_{};
    std::optional<std::array<float, 9>> form_rows_;
    std::uint64_t block_ = 0;  // the fake node's game block (kept: freed with the game; dropped when main_ changes)
    Pending pending_ = Pending::none;
    bool malloc_tried_ = false, placed_ = false, state_done_ = false;
    Gap gap_;
    bool hidden_ = false;
    int frees_ = 0;  // Free asks made (logged: the first few; more than one a spell = the game set it back)
    bool layers_said_ = false;  // this form's sensor layers were logged (SensorLayersLine)
    bool link_layers_said_ = false;  // owner8 P3: Link's sensor layers / which kept their hit, once a spell
    int self_locks_ = 0;  // frames the live lock named our own form or Link this spell (logged: the first and every 600th)
    std::uint32_t failed_ = 0;  // kFail* bits already logged this spell
    std::optional<std::uint32_t> lock_;  // LockTarget
    std::optional<std::uint32_t> live_lock_;  // SetLiveLock, for the next Begin
    AttnLog attn_;  // design-fix-493-2 11.4 gate log (AttnLine)
    CoopEnemyForms::BodyHide body_;
    CoopEnemyForms::NoHit no_hit_;
    EntityOff entities_{addr::LinkOffBits(addr::kFormPressesSwitches)};
    // design-forms-0433 F4: our form's own entity bodies off the Player layer, every frame while it is live; nothing
    // given back (the form actor is deleted at its end); reset at each form change.
    EntityOff form_entities_{addr::kPlayerBit};
    bool form_entities_said_ = false;  // this form's "off the Player layer" line was logged
    // design-fix-492 F1: Link's entity bodies under our no-hit this spell: keys of his no-hit map (our bit, the map's
    // bookkeeping: a game requester's bit is never cleared by us, a game clear never drops ours), and bodies that are no
    // key, set directly (kept here, given back on leave unless the map then holds a game requester's bit for them).
    CoopEnemyForms::NoHit entity_no_hit_;
    std::vector<std::uint64_t> entity_direct_;
    bool entity_said_ = false;  // this spell's "entity bodies no-hit while hidden" line
    int read_back_ = 0;         // frames since the first entity no-hit call of this spell (0: none; -1: read-back logged)
    // design-fix-492 F1b
    bool form_presses_switches_ = addr::kFormPressesSwitches;
    std::uint64_t switch_body_ = 0;  // the form body asked onto layer Player (0 none this form)
    std::uint32_t switch_was_ = 0;   // its layer before
    bool switch_small_ = true;       // its mask has the SmallObject bit (the switch's layer)
    int switch_wait_ = 0;            // frames since the ask (-1: the result was logged)
    MoveState state_;
    std::vector<CoopCharColours::GearPiece> gear_;
    std::vector<CoopPuppet::Call> calls_;  // the setter calls still to make this frame
};

// The forms caller's order in a frame (design-forms-control-452 P1): every call the Anchor has first, then the
// caller's own (its request block, the move). It remembers whether the call the game is making is the Anchor's, so
// the answer goes back to the right one. The Anchor is the only owner of our Link while a form is on: the caller
// never hides, no-hits or places him itself.
class FirstAnchor {
public:
    explicit FirstAnchor(Anchor& anchor) : anchor_(anchor) {}
    // After a game call: true when it was the Anchor's (its answer given to it).
    bool Answered(std::uint64_t result) {
        if (!std::exchange(waiting_, false)) {
            return false;
        }
        anchor_.Answer(result);
        return true;
    }
    // The Anchor's next call this frame (none: the caller's own may follow).
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest) {
        auto c = anchor_.Next(guest);
        waiting_ = c.has_value();
        return c;
    }

private:
    Anchor& anchor_;
    bool waiting_ = false;
};

}  // namespace CoopFormAnchor
