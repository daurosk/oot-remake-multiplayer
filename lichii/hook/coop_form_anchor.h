// Squadala co-op: design-forms-native-463 P2 "Link drives, the body follows" (rows 465, 464). While the player is in
// an enemy form our real Link stays the game's player in every way but looks: his own character controller, stick,
// camera, lock-on, falls, ledges, doors and loading zones run untouched (nothing of ours moves him, his bodies and
// his move state are the game's). He is only
// - hidden (his model bits, ef::BodyHide, and his gear pieces, CoopCharColours::HideGear),
// - taking no hit on his sensor bodies (the game's no-hit state, ef::NoHit): the form's body takes the hits.
// The FORM is treated as our own copy (design fact 4, as coop_form_copies_game.cpp treats the others' copies): its
// ENTITY bodies set to layer mask 0 by the game's layer-mask setter (CoopFormCopies::BodiesToClear; its sensor
// bodies, the attack sensors among them, are kept: it must hit and be hit), and each frame its whole transform set
// to Link's (position +0x31c, rotation rows +0x328, design fact 5) by ONE physics-aware setter call on the form
// (CoopPuppet::addr::kSetMatrix). It never moves itself into a place we follow; nothing is ever put on Link.
// Replaces design-forms-control-452 P1's Anchor (Link put on the form each frame, his entity bodies off the
// Character layer, his controller in the Free move state): that made the body the mover and Link + camera followed
// it a frame late at an uneven rate (the owner's "camera still shakes", design-forms-native-463 fact 3).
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
#include "coop_form_copies.h"
#include "coop_puppet.h"

namespace CoopFormAnchor {

namespace addr {
// An actor's physics (Link's sensors, the form's entities): [[actor+0x270]+0x50]+0x20 = its body lists, as the game's OneshotChangeForceNoHitMode
// (main+0x295f0d0) walks them: entities s32 n +0x18, list +0x20; sensors s32 n +0x38, list +0x40; each entry [+8] a
// group of s32 n at +0x10, 0x18-byte items at +0x18, the body at item +8 (cited in f876719d1, review-c123-27 OK).
inline constexpr std::uint64_t kComponentPhysics = 0x50;
inline constexpr std::uint64_t kPhysicsBodies = 0x20;
inline constexpr std::uint64_t kEntityCount = 0x18, kEntityList = 0x20;
inline constexpr std::uint64_t kSensorCount = 0x38, kSensorList = 0x40;
inline constexpr std::int32_t kMaxBodyList = 64;  // (a sanity bound for the read)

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

// The form's physics bodies as BodiesToClear takes them: its ENTITY list only (design-forms-native-463 section 7: the
// form keeps its sensors, its attack sensors among them), each read as the layer-mask node reads it.
struct FormBodies {
    std::vector<CoopFormCopies::Body> entities;
    std::int32_t sensors = 0;  // its sensor list's count (kept; for the log)
};

// design-form-attack A1 step 4 (read only, for the owner's log; no behaviour). Free functions so whichever class
// keeps the form (the Follow today, round 3's Anchor: fable-gate-0140c M5) logs it once per form:
// - an actor's sensor bodies (its physics' sensor list, walked as the entity list);
std::vector<std::uint64_t> SensorBodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor);
// - each body's live layer as the game's layer setter reads it (addr::kBodyLayerInfo); none when any read fails;
std::optional<std::vector<std::uint32_t>> SensorLayers(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& bodies);
// - the line, e.g. "follow: the form's sensor layers: 2 2 7 7 7 (3 attack sensors on PlayerAttack, 2 target sensors
//   on Player)"; any still on EnemyAttack or Enemy are named (the pack edit did not reach the body);
std::string SensorLayersLine(const std::vector<std::uint32_t>& layers);
// - all three for `form`: the line once its sensor bodies are there and read, else none (try again next frame).
std::optional<std::string> FormSensorLayersNote(CoopPuppet::Guest& guest, std::uint64_t form);

// Link drives, the body follows (top of this file), driven by the forms caller one game call at a time (as
// CoopEnemyFormsGame's Caller::Next): Begin once a frame, then Next until it gives none, Answer after each call it gave.
class Follow {
public:
    using SayFn = std::function<void(const std::string&)>;
    explicit Follow(SayFn say) : say_(std::move(say)) {}

    // A new frame. `main` 0: no game (all ours dropped). `link`: our Link's actor (0 none: his bodies went with him,
    // nothing of ours is called on them). `form`: the live form's actor (0: none, Link shown again). Reads Link's
    // transform now (position +0x31c, 12 bytes; rotation rows +0x328, 36 bytes); not read or not finite: the form is
    // not set this frame. `keep_hidden` (design-form-unlock-counts phase 4, form to form): with no form, a Link hidden
    // by the last form stays hidden (no Show: no "follow: off") until the next form is live; never hides a Link that
    // is shown.
    void Begin(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t form,
               bool keep_hidden = false);
    // The next game call this frame (none: nothing more this frame): Link's no-hit calls, the form's body clears,
    // then the ONE setter call on the form.
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest);
    void Answer(std::uint64_t result);
    bool Hidden() const { return hidden_; }
    // Our Link's lock-on target this frame (read in Begin while a form is on): the target actor's id; none when no
    // lock, unread, or the lock names our own form (case B, logged). design-forms-control-452 P3.
    std::optional<std::uint32_t> LockTarget() const { return lock_; }
    // The form's entity bodies set to layer mask 0 this form (the log's count; the test's "cleared once").
    std::size_t Cleared() const { return cleared_.size(); }
    // The brief's NOTE (review-0140-b): the body may lead Link by one frame's step when its walk module updates after
    // our write. The flat gap between the form's place read at Begin (before this frame's set) and Link's, over the
    // frames after a set: logged per form ("follow: off ...").
    struct Gap {
        std::uint64_t frames = 0;
        float sum_m = 0;
        float max_m = 0;
    };
    const Gap& GapNow() const { return gap_; }

private:
    struct Slot {
        std::uint64_t body = 0;
        std::uint64_t value_at = 0;
    };
    std::vector<Slot> NoHitSlots(CoopPuppet::Guest& guest) const;
    FormBodies BodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor) const;
    void CheckSelfLock(CoopPuppet::Guest& guest);
    void Hide(CoopPuppet::Guest& guest);
    void Show(CoopPuppet::Guest& guest);
    void ClearForm(CoopPuppet::Guest& guest);
    void NoteGap(CoopPuppet::Guest& guest);
    void Drop();
    // A read the follow needs failed: logged once a spell by name (design-forms-control-452 P1, N2's check).
    void Failed(std::uint32_t bit, const char* what);
    static constexpr std::uint32_t kFailFlags = 1, kFailSensors = 2, kFailForm = 4, kFailLink = 8;
    CoopCharColours::Game GameOf(CoopPuppet::Guest& guest) const;

    SayFn say_;
    std::uint64_t main_ = 0, link_ = 0, form_ = 0;
    std::optional<std::array<float, 3>> link_at_;  // Link's transform this frame (finite), with link_rows_
    std::array<float, 9> link_rows_{};
    bool pending_ = false;
    bool placed_ = false;       // this frame's setter call was given
    bool placed_last_ = false;  // ... and last frame's (the gap counts only after a set)
    bool hidden_ = false;
    bool bodies_said_ = false;  // this form's body counts were logged
    bool layers_said_ = false;  // this form's sensor layers were logged (SensorLayersLine)
    int self_locks_ = 0;  // frames our lock-on named our own form this spell (logged: the first and every 600th)
    std::uint32_t failed_ = 0;  // kFail* bits already logged this spell
    std::optional<std::uint32_t> lock_;  // LockTarget
    std::vector<std::uint64_t> cleared_;  // this form's entity bodies we set to mask 0
    Gap gap_;
    CoopEnemyForms::BodyHide body_;
    CoopEnemyForms::NoHit no_hit_;
    std::vector<CoopCharColours::GearPiece> gear_;
    std::vector<CoopPuppet::Call> calls_;  // the calls still to make this frame (before the setter)
};

// The forms caller's order in a frame: every call the Follow has first, then the caller's own (its request block,
// the move). It remembers whether the call the game is making is the Follow's, so the answer goes back to the right
// one. The Follow is the only owner of our Link's looks while a form is on: the caller never hides or no-hits him.
class FirstFollow {
public:
    explicit FirstFollow(Follow& follow) : follow_(follow) {}
    // After a game call: true when it was the Follow's (its answer given to it).
    bool Answered(std::uint64_t result) {
        if (!std::exchange(waiting_, false)) {
            return false;
        }
        follow_.Answer(result);
        return true;
    }
    // The Follow's next call this frame (none: the caller's own may follow).
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest) {
        auto c = follow_.Next(guest);
        waiting_ = c.has_value();
        return c;
    }

private:
    Follow& follow_;
    bool waiting_ = false;
};

}  // namespace CoopFormAnchor
