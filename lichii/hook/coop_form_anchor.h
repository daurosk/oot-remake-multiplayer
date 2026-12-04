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

// Our Link's lock-on target (design section 3 case B, "Link locks on to his own form"): the game keeps it in ONE
// place, the ActorLink at +0xb38 of the lock-on (cursor) manager [main+0x4e24b28]; link+0x10 = the target actor's u32
// id ([actor+0x18], stored by ActorLink::Set main+0x2bc440), -1 none (the manager's test main+0x210018). Read from
// main in reports/target-cam-382-2.md, the same values as coop_pvp_native.h kCursorManagerSlot..kActorId (in use by
// coop_objects.cpp's lock hand-over). Read only: no cited call clears a lock, so a self lock is logged, not undone.
inline constexpr std::uint64_t kLockManagerSlot = 0x4e24b28;
inline constexpr std::uint64_t kLockLink = 0xb38, kLockLinkId = 0x10;
inline constexpr std::uint64_t kActorId = 0x18;
inline constexpr std::uint32_t kNoLock = 0xffffffffu;
}  // namespace addr

// Case B check: our lock-on names our own form (the form's id read, the lock set and not none).
inline bool SelfLock(std::uint32_t lock_id, std::uint32_t form_id) {
    return lock_id != addr::kNoLock && lock_id == form_id;
}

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
    explicit Anchor(SayFn say) : say_(std::move(say)) {}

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
    // The next game call this frame (none: nothing more this frame).
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest);
    void Answer(std::uint64_t result);
    bool Hidden() const { return hidden_; }
    // Our Link's lock-on target this frame (read in Begin while a form is on): the target actor's id; none when no
    // lock, unread, or the lock names our own form (case B, logged). design-forms-control-452 P3.
    std::optional<std::uint32_t> LockTarget() const { return lock_; }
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

private:
    enum class Pending : std::uint8_t { none, malloc, call };
    struct Slot {
        std::uint64_t body = 0;
        std::uint64_t value_at = 0;
    };
    std::vector<Slot> NoHitSlots(CoopPuppet::Guest& guest) const;
    // An actor's ENTITY bodies (Link's, or design-forms-0433 F4 our form's), each with its mask as the node reads it.
    static std::vector<EntityOff::Body> Entities(CoopPuppet::Guest& guest, std::uint64_t actor);
    std::optional<std::int32_t> StateNow(CoopPuppet::Guest& guest) const;
    void CheckSelfLock(CoopPuppet::Guest& guest);
    void Hide(CoopPuppet::Guest& guest);
    void Show(CoopPuppet::Guest& guest);
    void Drop();
    // A read the anchor needs failed: logged once a spell by name (design-forms-control-452 P1, N2's check).
    void Failed(std::uint32_t bit, const char* what);
    static constexpr std::uint32_t kFailFlags = 1, kFailSensors = 2, kFailEntities = 4, kFailState = 8;
    CoopCharColours::Game GameOf(CoopPuppet::Guest& guest) const;
    std::optional<CoopPuppet::Call> FreeCall(CoopPuppet::Guest& guest, std::uint64_t function);

    SayFn say_;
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
    int self_locks_ = 0;  // frames our lock-on named our own form this spell (logged: the first and every 600th)
    std::uint32_t failed_ = 0;  // kFail* bits already logged this spell
    std::optional<std::uint32_t> lock_;  // LockTarget
    CoopEnemyForms::BodyHide body_;
    CoopEnemyForms::NoHit no_hit_;
    EntityOff entities_;
    // design-forms-0433 F4: our form's own entity bodies off the Player layer, every frame while it is live; nothing
    // given back (the form actor is deleted at its end); reset at each form change.
    EntityOff form_entities_{addr::kPlayerBit};
    bool form_entities_said_ = false;  // this form's "off the Player layer" line was logged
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
