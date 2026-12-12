// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms (row 342, docs/enemy-forms.md): the player turns into an enemy kind (phase 1: the Stalchild) and
// back into Link. This file is the pure part (no game memory): the switch, the game's verb and attention numbers the
// form uses, the forms button hold (the left stick held in), the pad-to-move driver and the rules that turn the player back into Link. The
// glue (making the form actor through the copy director, asking its moves through the game's "request action
// verb", carrying the hidden Link) uses it.
//
// Numbers, each from the game itself:
// - Action verbs are one enum for every actor (the BSA's table of 282 verbs, CoopBossNative::addr::kActionVerbCount).
//   Its names, in enum order, are a run of strings in the game's main (decompressed main, file offset 0x3eea566:
//   "None", "Walk", "WalkBackwards", ...). Checked against every verb number our merged code already proved in a
//   game: Walk 1, Land 32, Fall 33, Wait 40, Swim 84 (coop_dbno_body.h verb::), BasicAttack 112 (Ganondorf,
//   coop_objects_sync.h), InterruptSmallHit 134, InterruptDie 141, Crawl 234. The Stalchild's own fight AI
//   (Enemy_Stalchild_LandBattle.actionseq.root.ainb, ExecuteBSAInvokeActionVerbWithArgs) asks 1, 40, 96 and 112.
// - The attention ActionType (what the player's A press would do, the player work's do action at +0x1850,
//   coop_dbno_body.h kWorkDoAction) is the enum whose names follow in the same main ("None", "Talk", "Awake",
//   "Lift", "OpenDoor", ...): Crawl is 14 there, the value issue 337 proved in a game.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_enemy_forms_kinds.h"
#include "coop_form_drive.h"

namespace CoopEnemyForms {

// THE ONE SWITCH (forms-off-0131, OWNER 2026-12-01 on rc cf2afc107: "Swapping to playable enemies is really broken
// and shouldn't be included"): enemy forms are OUT of 0.13.0. While kBuilt is false nothing of them runs in any kit:
// no forms button hold or swap strip (the pad goes to the game as with forms off), no kill gate (no counter read, no
// unlock line, LICHII_COOP_FORMS_ALL ignored), no PLAYER_FORM/FORM_MOVES/KILL_CREDIT sent, and those messages from a
// peer on an older build are dropped unread (coop_form_copies_game.cpp OnEvent). No env var or coop-options.ini line
// turns it back on. The code is kept for the redo (owner row 342: full control, no AI, a proper menu,
// reports/forms-design-342.md) on branch forms-342-next.
// The redo's builds: the CMake option COOP_ENEMY_FORMS_BUILT (default OFF; lichii/hook/core.cmake for the emulator,
// hookshot/CMakeLists.txt for the module) defines COOP_ENEMY_FORMS_BUILT=1; a kit made from such a module carries
// hookshot\ENEMY-FORMS.txt (make_kit_hookshot.ps1, from the build's CMakeCache) and its pack gets --enemy-forms
// (kit-paths.ps1 Get-KitFormsPackArgs, hookshot-build.ps1). The normal kit has
// neither. The redo's last phase (P-ON) turns the option ON by default.
#ifndef COOP_ENEMY_FORMS_BUILT
#define COOP_ENEMY_FORMS_BUILT 0
#endif
inline constexpr bool kBuilt = COOP_ENEMY_FORMS_BUILT != 0;

// forms-default-off-0140 (owner 2026-12-09: "enemy transformations off by default, turned on in the mods tab"): the
// switch is the Mods tab's "Enemy forms" toggle (`tab_on`: hookshot/src/coop_forms_switch.h, default off; in co-op the
// host's value). LICHII_COOP_ENEMY_FORMS overrides it for lanes and tests: "0" off, "1" or "on" on; unset, empty or any
// other value: the tab's. Without kBuilt: off, whatever either says. (`built` is for the unit tests of the rule only.)
constexpr bool SwitchOn(const char* env_value, bool tab_on, bool built = kBuilt) {
    if (!built) {
        return false;
    }
    if (env_value != nullptr && std::string_view(env_value) == "0") {
        return false;
    }
    if (env_value != nullptr && (std::string_view(env_value) == "1" || std::string_view(env_value) == "on")) {
        return true;
    }
    return tab_on;
}
// Heroes vs Villains (docs/heroes-villains.md "Steps (B)", fix-hv-forms): the mode owns its forms. A possession's
// form (CoopEnemyFormsGame::StartFor, asked by the Villain's take) runs from the ask to its end whatever the switch
// says; only the player's own forms (the left stick press, the strip) go by it. Without kBuilt: no form at all.
constexpr bool FormRuns(bool switch_on, bool possession, bool built = kBuilt) {
    return built && (switch_on || possession);
}
// The Mods tab's value as the module last read it (start, a change, the host's value coming or going): any thread.
// False until the module sets it (the emulator's own runs, a test: off unless the variable says "1").
void SetTabSwitch(bool on) noexcept;
bool TabSwitch() noexcept;

// The game's action verbs a form asks (see the top).
namespace verb {
inline constexpr std::int32_t kWalk = 1;
inline constexpr std::int32_t kRun = 4;
inline constexpr std::int32_t kTurn = 22;
inline constexpr std::int32_t kWait = 40;
inline constexpr std::int32_t kAppear = 95;
inline constexpr std::int32_t kDisappear = 96;
inline constexpr std::int32_t kBasicAttack = 112;
inline constexpr std::int32_t kInterruptSmallHit = 134;
inline constexpr std::int32_t kInterruptDie = 141;
inline constexpr std::int32_t kInterruptDrown = 157;  // (asked of a body in deep water: Kind::drowns)
}  // namespace verb

// The attention ActionType values (see the top). The ones that send a form back to Link (owner: doors, ladders and
// crawlspaces; the design adds talking and the game's other openings, which a form cannot do).
namespace action {
inline constexpr std::uint32_t kNone = 0;
inline constexpr std::uint32_t kTalk = 1;
inline constexpr std::uint32_t kOpenDoor = 4;
inline constexpr std::uint32_t kOpenShutter = 5;
inline constexpr std::uint32_t kCrawl = 14;
inline constexpr std::uint32_t kOpenForEvent = 20;
inline constexpr std::uint32_t kTalkOnRide = 29;
inline constexpr std::uint32_t kClimb = 30;
inline constexpr std::uint32_t kOpen = 33;
}  // namespace action
constexpr bool SendsBackToLink(std::uint32_t do_action) {
    switch (do_action) {
    case action::kTalk:
    case action::kOpenDoor:
    case action::kOpenShutter:
    case action::kCrawl:
    case action::kOpenForEvent:
    case action::kTalkOnRide:
    case action::kClimb:
    case action::kOpen:
        return true;
    default:
        return false;
    }
}
// carry-form (owner 12-04: "the carry prompt should go away when you're a form"): while a form is on, the game's
// action prompt of Link's hidden picker names an A he cannot do (A is the form's own), so it is hidden (patch 0062's
// no-prompt word, CoopLiftPrompt::SetFormHides), except the actions whose A sends back to Link.
constexpr bool HidesPrompt(bool form_on, std::uint32_t do_action) { return form_on && !SendsBackToLink(do_action); }

// The forms (tools/puppet_pack/enemy_forms.py FORMS: the enemy, the pack's actor made from it).
struct Form {
    std::string_view enemy;
    std::string_view actor;
};
// One per kind (coop_enemy_forms_kinds.h kKinds, the same order).
inline constexpr std::array<Form, kKinds.size()> kForms = [] {
    std::array<Form, kKinds.size()> out{};
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
        out[i] = Form{kKinds[i].enemy, kKinds[i].actor};
    }
    return out;
}();
// The form actor to make for `enemy`, only when the installed pack has it (coop_puppet.json "forms"); none: the
// player stays plain Link (an old pack, a pack made with forms off, a kind with no form).
std::optional<std::string_view> FormActorFor(std::string_view enemy, const std::set<std::string>& pack_forms);
// Heroes vs Villains (docs/heroes-villains.md "One team"): the Villain variant of a form actor, the form with the
// enemy's own affiliation (tools/puppet_pack/enemy_forms.py villain_name): "CoopForm_Stalchild" ->
// "CoopFormVillain_Stalchild". A name that is not a form's comes back as it is.
inline std::string VillainActor(std::string_view form_actor) {
    constexpr std::string_view kForm = "CoopForm_";
    if (!form_actor.starts_with(kForm)) return std::string(form_actor);
    return "CoopFormVillain_" + std::string(form_actor.substr(kForm.size()));
}
// The pack's "forms" list from the manifest text (coop_puppet.json); none or not a list of names: empty.
std::set<std::string> PackFormsIn(std::string_view manifest);

// Hold the forms button: one toggle once it has been held kHoldMs; it must be let go before the next one.
class HoldToggle {
public:
    static constexpr std::uint64_t kHoldMs = 500;
    // True once per hold, at the frame the hold reaches kHoldMs.
    bool Step(bool held, std::uint64_t now_ms);
    void Reset() { since_ms_.reset(), fired_ = false; }
    bool Started() const { return since_ms_.has_value(); }

private:
    std::optional<std::uint64_t> since_ms_;
    bool fired_ = false;
};

// The forms button (the left stick pressed in, design-ootrr-buttons 2.5: the D-pad is the game's and OOTRR's) while
// the game's banner cannot show the strip. Only while `armed` (StickArmed: a form could start now, or one is on) a
// hold is counted, and the toggle fires once it has lasted HoldToggle::kHoldMs; an armed hold is kept from the game
// from its first read until let go, also when arming ends under it (no game action reads the press in free play; an
// event reads a held press as "hide the text box", design-ootrr-buttons B0). Not armed (a menu, an event, adult Link,
// a pack without the form, forms off): as it comes, held too, never a toggle. R3 (design-ootrr-buttons 4.3): the right
// stick pressed in (`stick_r`) before the toggle makes the whole hold the game's (OOTRR's Spawn enemies chord), never
// a toggle. One Step per pad read.
class StickButton {
public:
    struct Out {
        bool toggle = false;   // the hold reached HoldToggle::kHoldMs this read
        bool to_game = false;  // the game gets the stick press this read
    };
    Out Step(bool held, std::uint64_t now_ms, bool armed = true, bool stick_r = false);

private:
    HoldToggle hold_;
    bool fired_ = false;  // this hold toggled (or began unarmed): not counted again until let go
    bool ours_ = false;   // this hold is kept from the game (began or went on armed), until let go
    bool game_ = false;   // this hold began unarmed (or R3): the game's until let go
};

// Whether the forms button is ours to watch now (StickButton's `armed`), the module frame's view: a form is on, or one could
// start (forms on, the pack has the form, in play, no event, no menu, and Link a living child: from the caller's read
// once it runs, before that from the module's own reading of the player, solo too: its age and, in a session, the
// objects walk's life; unknown parts arm it, the first hold then reads him).
struct ArmWorld {
    bool form_on = false;
    bool switch_on = true;
    bool form_in_pack = false;
    // forms-gate-342: the player killed enough of this kind on this save (CoopEnemyFormsUnlock::Unlocked: its number,
    // design-form-unlock-counts).
    bool killed = true;
    bool in_play = false;
    bool event = false;
    bool menu = false;
    bool link_known = false;
    bool child = false;
    bool adult_ok = false;  // the chosen kind takes adult Link too (AgeFits)
    std::optional<std::int32_t> link_life;
    // design-fix-496 F1 (row 497): our Link is downed (CoopDbno::OurState() not up: down but not out holds his life at
    // 1, so the life alone reads him alive). No form is on: not armed, the stick press is the game's.
    bool downed = false;
    // Before the caller knows Link (link_known false): the player reading's age and life, when the module has them.
    std::optional<bool> reading_adult;
    std::optional<std::int32_t> reading_life;
};
bool StickArmed(const ArmWorld& w);

// One frame of what the Driver needs (design-form-move P1: the enemy walks itself, Link is carried on it). The
// player's stick steers the body through the kind's own Walk / Run (Link gets no left stick while a form is on); the
// buttons ask its abilities.
// design-form-actions-all P1: the stick's direction at an R press (Driver picks the kind's hop by it).
enum class Dir : std::uint8_t { none, back, left, right, forward };
// The direction of the left stick (`x`, `y`: -1..1, y up = forward on the screen, as the game's pad gives it; the
// stick is already the camera's frame): none under kDirMin, else the larger axis wins (a tie: forward / back).
inline constexpr float kDirMin = 0.5f;
Dir DirFor(float x, float y);
std::string_view DirName(Dir d);

// The variation names the rows ask (design fact F3: the request's plug), each once, in a fixed order: the caller
// writes them once into its request block (after the 0x60 request bytes, kVariantSlotSize each, never moved: the
// game may keep a plug pointer, coop_boss_native.h kVariantSlots) and points a variant ask at its slot.
inline constexpr std::size_t kMaxVariants = 16;
struct VariantTable {
    std::array<std::string_view, kMaxVariants> names{};
    std::size_t count = 0;
};
inline constexpr VariantTable kVariants = [] {
    VariantTable t;
    auto add = [&t](const Ask& a) {
        if (a.variant.empty()) {
            return;
        }
        for (std::size_t i = 0; i < t.count; ++i) {
            if (t.names[i] == a.variant) {
                return;
            }
        }
        t.names[t.count++] = a.variant;  // (more than kMaxVariants: a compile error, out of the array)
    };
    for (const Kind& k : kKinds) {
        for (const Ask* a : {&k.attack, &k.attack2, &k.special, &k.jump, &k.evade, &k.evade_back, &k.evade_left,
                             &k.evade_right, &k.evade_fwd}) {
            add(*a);
        }
        for (const Pose& p : k.poses) {
            add(p.ask);
            add(p.leave);
        }
    }
    return t;
}();
// The slot of `name` in kVariants (none: not a row's variation, never asked).
constexpr std::optional<std::size_t> VariantIndex(std::string_view name) {
    for (std::size_t i = 0; i < kVariants.count; ++i) {
        if (kVariants.names[i] == name) {
            return i;
        }
    }
    return std::nullopt;
}

struct Pad {
    bool attack = false;   // B or Y, this frame's press
    bool attack2 = false;  // X, this frame's press (design-form-actions-all P1)
    bool special = false;  // ZR, this frame's press
    bool sink = false;     // A, this frame's press
    bool evade = false;    // R, this frame's press
    bool pose = false;     // L, this frame's press
    Dir dir = Dir::none;   // the left stick's direction at this frame's R press (DirFor)
    // design-form-move P1 (2): the PLAYER's left stick length this pad read, 0..1 (hypot of stick[0..1] / kStickMax,
    // taken in OnPad before Link is given stick 0; 0 while the swap strip has the stick). It picks Walk / Run / Wait
    // (Driver::WantFor).
    float stick = 0;
    // design-form-move P1 (3): the world yaw (atan2(x, z)) the stick points to: the camera's yaw (the flat direction of
    // the last view's T - E, CoopFormCamera::ViewYaw) turned by the stick's angle on screen (MoveYaw). None: unread
    // (no locomotion is asked: a place on the body is the zero-length direction of design N1).
    std::optional<float> stick_yaw;
    // The form's own place this frame (actor +0x31c, read before the Anchor puts Link on it): the walk's place goes
    // kLeadM from here. None: unread (no locomotion asked).
    std::optional<std::array<float, 3>> body_at;
    // owner8 form control P1 (review rule B1): the BODY's own facing this frame, radians atan2(x, z) of its rotation rows'
    // forward (as facing_yaw, but the form's rows, not Link's). None: unread (no head call; the place goes along the stick).
    std::optional<float> body_facing_yaw;
    // design-form-move P1 (3) M3: the player's stick is not ours to steer with this frame: the swap strip, the pause
    // menu, text, a cutscene / event, no game. The want is Wait (asked once while the slot holds our walk or run).
    bool no_input = false;
    // design-form-move P1 (5): the form's own animation this frame (CoopPuppet::Director::PlayingCommand / PlayingFrame:
    // its AS controller's slot-0 command and frame); none: unread (the ability then ends by the kind's count).
    std::optional<std::string> anim_command;
    std::optional<float> anim_frame;
    // design-forms-0433 F1 (2): anim_command is one of the form's rest clips this frame (the caller's per-form set of
    // slot-0 commands seen while no move plays: Wait / Walk / Run / turn clips, seeded with "Wait"). A move is over when,
    // from kAnimMinFrames, its command was a non-rest one at least once since the ask and is a rest one now.
    bool anim_rest = false;
    // design-forms-0433 F1 (4): slot 0's record result word reads 2 or 3 (finished) this frame: the move ends too.
    bool result_done = false;
    // design-forms-487 R1 / B2: slot 0's record result word this frame (none: unread); any value but 4 ("not read
    // this update") shows the move is stepped.
    std::optional<std::uint32_t> result_word;
    // design-forms-487 P1: the game's own "current command finished" answer for slot 0 this frame
    // (CoopPuppet::Director::PlayingFinished, main+0x815660's read); none: unread. A move ends when it read false
    // at least once since the ask and reads true now (from kAnimMinFrames).
    std::optional<bool> anim_done;
    // Link's place (actor +0x31c) and facing: the world yaw atan2(x, z) of his rotation rows' forward
    // (atan2(rows[2], rows[8]), as coop_objects.cpp's pivot reads a yaw and coop_boss_game.cpp's test face writes
    // one). Link is carried on the body with its rows, so these are the body's of the last set. They aim abilities.
    std::array<float, 3> link_at{};
    std::optional<float> facing_yaw;
    // Link's lock-on target's place (design-forms-control-452 P3): an attack, A or R move goes at it.
    std::optional<std::array<float, 3>> lock_at;
    // design-forms-pvp-hit P2: a PvP strike on our form was applied since the last frame (CoopEnemyFormsGame::
    // AskReaction): the body's small-hit reaction (verb::kInterruptSmallHit) is asked, as the game asks it of a hit
    // enemy, ahead of any press or locomotion.
    bool hit = false;
    // design-form-actions-all P3 (appendix A3 step 3): the form's Target slot 0 (the slot the NEEDS TARGET modules read)
    // already holds a place this frame, so the caller can write the lock-on target's place into it at the ask. A
    // needs_target Ask is asked only with this AND lock_at (Driver::Aimed); the caller writes before it asks.
    bool target_slot = false;
};
// One move for the form's main action slot.
struct Move {
    std::int32_t verb = verb::kWait;
    // design-form-actions-all P1: the command's variation (the request's plug, F3); empty: the plain command.
    std::string_view variant{};
    // The place the move goes to or faces (the request's first place); none for Wait.
    std::optional<std::array<float, 3>> place;
    bool start_over = false;  // CoopBossNative::addr::kReqStartOver: a repeated press of the same move
    // design-form-move P1 (4), fact 2: a locomotion ask (Walk / Run / Wait) is asked as the game's own AI asks, with
    // "changed" 0 (the request function's x2): the same verb again only stores the new place; a different verb starts
    // by itself (fact 4). Abilities (and a hop) stay "changed" 1.
    bool changed = true;
    bool operator==(const Move&) const = default;
};
// The form's main action slot as the game holds it this frame (coop_boss_native.h ActionVerbAt(bsa, 0)).
struct Slot {
    std::int32_t verb = verb::kWait;
    // A move the game asks itself on the form: a hit reaction, Fall, Land (CoopEnemyFormsGame::WorldVerb).
    bool world = false;
};

// The body's moves (design-form-move P1 (3)-(5)). Pure, counted in game frames (never wall-clock). Called once a
// frame the form is live; gives the frame's ONE result: ask a move (verb + place), ask Wait, or nothing.
// - Locomotion: Wait at or under kStickDeadZone (at once, no hold); else the kind's `run` (kinds with one) from
//   kRunStick, left again only under kWalkStick; else its `walk`. A Walk <-> Run switch counts after kHoldFrames.
//   While no ability plays and the slot holds no world verb, a Walk / Run want is asked EVERY frame with changed 0 and
//   a place kLeadM from the body along Pad::stick_yaw: the enemy's own module turns, moves and animates it.
// - M3: a frame whose result is not a locomotion ask while the slot holds the kind's walk or run verb asks Wait; the
//   first frame at rest asks Wait unless the slot already holds it. Every "no input" state comes through here
//   (Pad::no_input).
// - Hop kinds (Kind::hop, C3): the stick asks `walk` as an ability (once, place kLeadM along the stick), ended by
//   the runner; the stick still held then asks the next hop. M3 does not apply while a hop plays.
// - Abilities (design-form-actions-all P1): a press asks the row's Ask of its button (Y/B attack, X attack2, ZR
//   special, A jump or the hide pair, R the hop of the stick's direction, L the next pose), its verb and variation
//   (start_over when the same verb and variation repeats), at the lock-on target or kAbilityAheadM ahead of Link's
//   facing; an empty Ask does nothing (no other button's move put there); a needs_target Ask is asked only while
//   Aimed (P3: ZL holds a target and the Target slot can take its place), else that press does nothing; an Ask the game refused is never asked again for this form (kActionNoSlot excepted).
//   No locomotion asked meanwhile. The runner (AnimEnd, design-forms-0433 F1) ends it when the form's own animation
//   is back on a rest clip (Pad::anim_rest) after a non-rest one, or the result word says finished, never before
//   kAnimMinFrames; else the kind's count (CountFor) ends it (unread animation: the caller logs "form anim: UNREAD").
//   The frame it ends the stick's want is asked. One press made while a move plays is kept for its end when
//   at most kPressKeepFrames old.
// - Poses: each L tap asks the next pose of the row (wrapping); a taken pose with a `leave` holds the body posed:
//   nothing is asked while the stick rests, and the next L, any other button or a stick want first asks the leave;
//   the other button's move is asked at the leave's end (whatever its age), the locomotion likewise.
class Driver {
public:
    // The kind's verb map (coop_enemy_forms_kinds.h); the default is row 0, P1's Stalchild.
    explicit Driver(const Kind& kind = kKinds[0]) : kind_(&kind) {}
    const Kind& kind() const { return *kind_; }
    // design-form-move P1 (3): the stick lengths and the lead, all in this one place. kRunStick: the game picks Link's
    // own run from a stick length of 0.75 (design fact 11: docs/puppet.md row 380, AS/Player_Child.root.asb command
    // 295 `Move`; coop_as_vars.h LeftStickLength). kWalkStick (gate KA3, a tuning value): Run is left only under it,
    // so a stick resting at 0.75 cannot flip. kStickDeadZone (N6): the module's existing stick-length dead zone,
    // CoopDbno::Body::Crawl::kCrawlTurnDeadZone (checked equal in coop_enemy_forms_game.cpp). kLeadM (a tuning value):
    // the walk's place ahead of the body; over every kind's DistanceSuccess (0 to 2.0 m, fact 19), so the move never
    // arrives while the stick is held.
    static constexpr float kRunStick = 0.75f;
    static constexpr float kWalkStick = 0.60f;
    static constexpr float kStickDeadZone = 0.25f;
    static constexpr float kLeadM = 4.0f;
    static_assert(kStickDeadZone < kWalkStick && kWalkStick < kRunStick);
    static constexpr std::uint64_t kHoldFrames = 4;
    static constexpr float kAbilityAheadM = 2.0f;
    // design-forms-0433 F1: an ability's end from the form's own animation: back to a rest clip (Pad::anim_rest) after
    // a non-rest one, or the result word 2 / 3 (Pad::result_done); never before kAnimMinFrames; the kind's count is
    // the upper bound. (The old "frame held 3 calls" / "frame went back" / "command changed" ends are gone: the slot-0
    // frame does not advance on form bodies, 46 of 46 moves of the 04:33 playtest were cut at 12 frames by it.)
    static constexpr std::uint64_t kAnimMinFrames = 12;
    // design-forms-487 P1 (4) + review-0140-l B1: a move's upper bound is its kind's plain count. The game's finished
    // flag (Pad::anim_done) ends it first: after a false read, true on kClipSettleFrames frames with no change of
    // command (P1 step 8: a move's next clip comes within a frame or two).
    static constexpr std::uint64_t kClipSettleFrames = 2;
    // design-owner5c-u8 (2): a move whose flag reads false now (a clip still playing: the owner's logs cut
    // NoWeaponAttack / WeaponAttackBack / Dinolfos Appear with 'clip done no') is bound by this many times the count;
    // flag unread or true: the plain count. (The R1 restart guard is gone: every press is carried on.)
    static constexpr std::uint64_t kHoldBoundTimes = 4;
    // P1 step 8: the commands a move's end line lists (at most).
    static constexpr std::size_t kClipsKept = 6;
    // P1 step 8: a change of slot 0's command while a move plays (for the caller's "clip A -> B" line).
    struct ClipChange {
        std::string from;
        std::string to;
        std::uint64_t frame = 0;  // the move's frame
    };
    // The newest change since the last call, taken once (none: no change).
    std::optional<ClipChange> TakeClipChange() { return std::exchange(clip_change_, std::nullopt); }
    // design-form-actions-all P3 (built): a needs_target Ask may be asked; the gate is the runtime one (Aimed).
    static constexpr bool kTargetSlotLive = true;
    // P3: a needs_target Ask may be asked this frame: ZL holds a target and the caller can write its place into the
    // form's Target slot 0 (Pad::target_slot).
    static bool Aimed(const Pad& pad) { return kTargetSlotLive && pad.target_slot && pad.lock_at.has_value(); }
    // A press made while a move plays is asked when it ends, if it is at most this old.
    static constexpr std::uint64_t kPressKeepFrames = 20;
    // The made form's Appear plays this many frames (a CHOICE: 1200 ms, the a_ms the Appear kinds had, at 60 a second).
    static constexpr std::uint64_t kAppearFrames = 72;
    // design-forms-pvp-hit P2: a PvP hit's reaction (kInterruptSmallHit) plays this many frames, every kind (a CHOICE
    // like kAppearFrames: the kinds table has no hit column; 500 ms at 60 a second), no locomotion asked meanwhile.
    static constexpr std::uint64_t kHitFrames = 30;
    // The locomotion verb the player's stick length wants (no hold applied); `now`: the held want (Run is left only
    // under kWalkStick).
    std::int32_t WantFor(float stick, std::int32_t now = verb::kWait) const;
    // `frame`: the caller's count, raised once a frame. `slot`: the main slot now (none: unread).
    std::optional<Move> Step(const Pad& pad, std::uint64_t frame, std::optional<Slot> slot = std::nullopt);
    // owner8 form control P1: what the form's controller is told this frame (set by Step; none on every busy frame).
    CoopFormDrive::Out Drive() const { return drive_; }
    // The game's answer to the last asked move (taken, or busy: an ability is asked again next frame; a locomotion
    // ask is asked anyway next frame), in the frame it was asked.
    void Answer(bool taken, std::uint64_t frame);
    // Any other answer (design-forms-native-463 review: the game's refusal): the move is dropped, nothing asked again
    // for it; a refused locomotion verb counts as asked (Wait is not asked again every frame).
    // `lasting` false (review-0140-g on design-form-actions-all P1): the answer is a momentary one (kActionNoSlot: the
    // slot has no record this frame; a missing command answers taken, coop_boss_native.h kActionTaken's note): the ask
    // is dropped but its button stays live (not remembered as refused, the pose list not moved on).
    void Refused(bool lasting = true);
    bool Sunk() const { return sunk_; }
    bool Posed() const { return posed_.has_value(); }
    std::size_t PoseIndex() const { return pose_; }
    bool Playing() const { return playing_.has_value(); }
    // design-forms-487 R1 (1): the last Step's move is the playing move asked again (carry-on: start_over off, changed
    // 0); the caller sends nothing to the others for it and its answer is no new move.
    bool AskedCarryOn() const { return carry_asked_; }
    // design-owner5c-u8 (4): the variation of the slot's last TAKEN ask (empty: a plain ask, or none yet). The rest-clip
    // learner counts only frames under a plain ask (a Walk:Paralysis scream holds the walk verb, not a rest clip).
    std::string_view SlotVariant() const { return slot_variant_; }
    // design-owner5c-u8 (5): a lasting refusal of Wait stopped it being asked every frame (log only).
    bool WaitRefused() const { return wait_refused_; }
    // The move the last Step gave was a locomotion ask (Walk / Run / Wait).
    bool AskedLocomotion() const { return asked_ && asked_frames_ == 0; }
    // The form was just made (design-forms-control-452 P4): the next Step asks the kind's Appear first (Kind::appear),
    // which then plays kAppearFrames like any ability.
    void Start() { appear_due_ = kind_->appear != 0; }
    // design-forms-pvp-hit P2: the game refused the kind's small-hit reaction (its action root has no
    // InterruptSmallHit; any answer but taken or busy): a later Pad::hit asks nothing, the hearts still drop. Never
    // asked again for this form (each form has its own Driver).
    bool HitRefused() const { return hit_refused_; }
    // An ability that ended (for the caller's "form anim" line), taken once.
    // What ended it (design-forms-0433 F1): back to a rest clip, the result word (2 / 3), the kind's count (upper
    // bound, an unread animation, a hit reaction's kHitFrames), or a hit cut it; design-forms-487 P1: the game's own
    // "current command finished" flag (clip).
    enum class EndBy : std::uint8_t { rest, result, count, hit, clip };
    struct Ended {
        std::int32_t verb = 0;
        std::string_view variant{};
        std::uint64_t frames = 0;
        bool seen = false;  // its verb was seen in the slot while it played
        EndBy by = EndBy::count;
        std::optional<std::string> command;  // its first non-rest command (none: unread or only rest clips seen)
        std::optional<float> frame;          // the slot-0 frame read last (log only)
        bool unread = false;  // the animation was never read while it played (the count ended it: "form anim: UNREAD")
        // design-forms-487 P1 (6): the finished flag's last read (none: never read) and the move's frame it first read
        // false (none: never).
        std::optional<bool> clip_done;
        std::optional<std::uint64_t> first_not_done;
        std::vector<std::string> clips;  // P1 step 8: slot 0's commands while it played, in turn (at most kClipsKept)
        std::uint64_t asks = 0;      // R1 (7): its asks taken (the first and each carry-on)
        bool carry_refused = false;  // R1 (1): a carry-on ask was answered other than taken (once a move)
        // design-owner5c-u8 (8): at its end the bound was kHoldBoundTimes x (flag false now), else 1 x; and "stepped"
        // (a clip change or a result word other than 4; log only).
        bool held_bound = false;
        bool stepped = false;
    };
    std::optional<Ended> TakeEnded() { return std::exchange(ended_, std::nullopt); }

public:
    // The buttons (design-form-actions-all 4.3: a slot is a role, the same on every kind).
    enum class Button : std::uint8_t { attack, attack2, special, jump, evade, pose };
    static std::string_view ButtonName(Button b);
    // The row's Ask of button `b` (R: by `dir`; L: the current pose; A on a hide kind: none, the hide pair is A's);
    // none: empty, needs a target and not `aimed` (P3: Aimed(pad)), or refused by the game for this form.
    std::optional<Ask> AskOf(Button b, Dir dir, bool aimed = false) const;
    // The frames a move of button `b` plays (Kind counts, a 0 count: attack_frames; at least 1).
    std::uint64_t CountFor(Button b) const;
    // The button of the last asked ability (for the caller's "form move: slot S" line); none: not a button's.
    std::optional<Button> AskedButton() const { return asked_button_; }
    // fix-form-attack-direction-0141: where the player aims an attack, at its press (AimFor), kept while it plays;
    // none: no aimed ability asked (locomotion, a hit, Appear, R's evade, L's pose) or nothing read to aim by. The
    // caller sets the hidden Link (the enemy's own attack target) along it, so the move goes where the player aimed.
    std::optional<float> AimYaw() const { return aim_yaw_; }
    enum class AimBy : std::uint8_t { none, lock, stick, facing };
    AimBy AimSource() const { return aim_by_; }
    static std::string_view AimName(AimBy by);
    // The aim of an attack pressed now: at the lock-on target (its bearing from the body); else the stick's world yaw
    // when it is held past kStickDeadZone (and ours to read); else the body's own facing (Link's when the body's is
    // unread). Yaw atan2(x, z), radians.
    static std::pair<std::optional<float>, AimBy> AimFor(const Pad& pad);
    // P3: the last asked ability is a needs_target Ask (the caller writes the lock-on place into Target slot 0 first,
    // and drops the ask if that write did not land: Refused(false)).
    bool AskedNeedsTarget() const { return asked_needs_target_; }

private:
    std::optional<Move> Ability(const Ask& a, std::uint64_t frames, const Pad& pad);
    std::optional<Move> PressFor(Button b, Dir dir, const Pad& pad);
    bool Refuses(const Ask& a) const;
    std::optional<Move> Locomotion(std::int32_t want, std::optional<std::array<float, 3>> place);
    std::optional<Move> Rest(const std::optional<Slot>& slot);
    std::array<float, 3> Ahead(const Pad& pad, float m, std::optional<float> yaw = std::nullopt) const;
    // The walk's place: kLeadM from the body along the stick (none: the body's place or the stick's yaw unread).
    static std::optional<std::array<float, 3>> Lead(const Pad& pad);
    const Kind* kind_;
    std::optional<Move> asked_;          // last asked, not answered yet
    std::uint64_t asked_frames_ = 0;     // ... an ability's frames (0: a locomotion ask)
    std::optional<Move> retry_;          // busy ability: asked again
    std::uint64_t retry_frames_ = 0;
    std::int32_t last_ability_ = 0;      // the last taken ability (a repeat starts over) ...
    std::string_view last_variant_{};    // ... and its variation
    std::optional<Button> asked_button_;  // the button of the ability asked (none: locomotion, Appear, a hit)
    std::optional<float> aim_yaw_;        // fix-form-attack-direction-0141: the aimed ability's yaw (AimYaw)
    AimBy aim_by_ = AimBy::none;
    bool asked_needs_target_ = false;    // ... it is a needs_target Ask (P3)
    std::optional<Ask> asked_leave_;     // the asked move is a pose with this leave
    bool asked_pose_ = false;            // the asked move is L's pose (the index moves on once answered)
    std::optional<Ask> posed_;           // a taken pose holds the body: its leave
    std::vector<std::pair<std::int32_t, std::string_view>> refused_;  // asks the game refused (this form)
    std::size_t pose_ = 0;               // the next pose L asks
    std::int32_t loco_ = 0;              // the last taken (or refused) locomotion verb (0: none since an ability)
    std::int32_t want_ = verb::kWait;    // the held want
    std::int32_t raw_ = verb::kWait;     // the want of the last frames, not held long enough yet
    std::uint64_t raw_from_ = 0;
    struct Play {
        std::int32_t verb = 0;
        std::string_view variant{};
        std::uint64_t from = 0;    // the frame it was taken
        std::uint64_t frames = 0;  // the kind's count (the upper bound)
        bool seen = false;
        bool hit = false;          // a hit reaction: kHitFrames by its count
        // design-forms-0433 F1: the form's animation while it plays.
        std::optional<std::string> command;  // its first non-rest command (log only)
        std::optional<float> last_frame;     // the frame read last call (log only)
        bool left_rest = false;              // a non-rest command was seen since the ask
        bool read = false;                   // the animation was read at least once (else "UNREAD")
        // design-forms-487 P1: the game's finished flag while it plays.
        std::optional<bool> done_last;               // its last read (log only)
        std::optional<std::uint64_t> first_not_done;  // the frame it first read false (the clip end is armed)
        std::optional<std::uint64_t> done_from;       // armed and true since this frame, no command change since
        std::optional<std::string> clip_now;          // P1 step 8: slot 0's command last read
        std::vector<std::string> clips;               // ... each command in turn (at most kClipsKept)
        std::optional<ClipChange> change;             // ... this frame's change (moved to clip_change_ by Step)
        bool done_seen = false;                       // the armed flag read true at least once (R1 (5))
        bool stepped = false;  // B2: a clip change or a result word not 4 (log only, design-owner5c-u8 (2))
        // design-forms-487 R1 (1): the move as first asked (re-asked each frame with start_over off, changed 0).
        std::optional<Move> carry;
        std::uint64_t asks = 0;
        bool carry_refused = false;
    };
    // The end of the ability that plays, this frame (none: it plays on). Pure in `now` and the pad's animation read.
    static std::optional<EndBy> AnimEnd(Play& now, const Pad& pad, std::uint64_t frames);
    // design-owner5c-u8 (2): the game's flag read false last (its clip still plays): bound kHoldBoundTimes x.
    static bool HeldBound(const Play& p) { return p.done_last && !*p.done_last; }
    // design-owner5c-u8 (3): the slot holds `verb` from a taken ask of another variation (a new root node).
    bool VariantSwitch(std::int32_t verb, std::string_view variant) const;
    std::optional<Play> playing_;
    std::optional<Ended> ended_;
    bool carry_asked_ = false;  // R1 (1): AskedCarryOn
    std::int32_t slot_verb_ = 0;        // design-owner5c-u8 (3): the slot's last TAKEN ask (0: none this form) ...
    std::string_view slot_variant_{};   // ... and its variation
    std::optional<ClipChange> clip_change_;
    struct Kept {
        Button button = Button::attack;
        std::uint64_t frame = 0;
        Dir dir = Dir::none;
    };
    std::optional<Kept> kept_;   // the newest press made while a move played
    std::optional<Kept> after_;  // a press that asked a pose's leave first: asked at the leave's end
    bool sunk_ = false;
    CoopFormDrive::Out drive_;  // owner8 form control P1: this frame's controller want (Step)
    bool appear_due_ = false;   // Start: Appear asked next
    bool hit_refused_ = false;  // design-forms-pvp-hit P2: HitRefused
    bool wait_refused_ = false;  // the game refused our Wait for good: not asked every frame (until a taken locomotion)
    std::uint64_t step_frame_ = 0;  // the last Step's frame (a refusal comes in that frame)
};

// design-form-move P1 (4): which taken asks the others' copies hear (CoopFormCopiesGame::OurMoveTaken): every ability
// (a press is a new move), a locomotion verb only when it differs from the last one sent, never a per-frame repeat.
// review-0140-j (design-form-actions-all P2): keyed on the verb AND its variation: the ReDead / Gibdo scream (ZR) is
// Walk:Paralysis, the same verb as their walk, so the plain Walk after it is a change and is sent.
class SentVerb {
public:
    bool Take(std::int32_t verb, bool locomotion, std::string_view variant = {}) {
        if (locomotion && last_ && last_->first == verb && last_->second == variant) {
            return false;
        }
        last_.emplace(verb, std::string(variant));
        return true;
    }
    void Reset() { last_.reset(); }

private:
    std::optional<std::pair<std::int32_t, std::string>> last_;
};

// design-form-move N9: a move that ended by itself under a held stick. Stepped once a frame by the caller with
// whether the slot holds our walk / run verb while the stick is held (`ours_held`) and the body's ground speed
// (m/s, log only: its place change over game frames at 60 a second). True ONCE when that has held kFrames frames in a
// row at or under kStillMps (the caller's "form loco: STALLED kind K" line); any other frame starts it again.
class Stall {
public:
    static constexpr std::uint64_t kFrames = 30;
    static constexpr float kStillMps = 0.05f;
    bool Step(bool ours_held, float speed_mps) {
        if (!ours_held || !(speed_mps <= kStillMps)) {
            frames_ = 0;
            return false;
        }
        return ++frames_ == kFrames;
    }

private:
    std::uint64_t frames_ = 0;
};

// design-form-move P1 (2): the player's stick length, 0..1, from the pad's raw stick (`full`: its full deflection,
// CoopEnemyFormsGame pad::kStickMax). Not a number or no full: 0.
float StickLength(std::int32_t x, std::int32_t y, float full);
// design-forms-487 P0 (row 488, log only): the compass angle in degrees, 0..360, of a flat step (dx along world x, dz
// along world z), in the yaw convention of this file (atan2(x, z): 0 = +z, 90 = +x). None: shorter than kBearingMinM
// or not finite.
inline constexpr float kBearingMinM = 0.001f;
std::optional<float> BearingDeg(float dx, float dz);
// The yaw of a 3x3 rotation's forward (rows[2] = sin, rows[8] = cos, as Link's facing is read) in the same degrees.
std::optional<float> FacingDeg(const std::array<float, 9>& rows);

// The stick on the ground as the game's camera sees it: the world yaw (atan2(x, z)) the stick
// points to and its length (0..1). `clip_from_world` is the drawn frame's matrix (CoopCamera::Frame, row-major):
// forward is where clip w grows (row 3), right where clip x grows (row 0), the same axes the play-test bridge's
// `move` turns a world yaw into the stick with (hookshot/src/coop_playtest_core.cpp MoveAxes, proven in game), so
// the stick's sides are the screen's. None: no usable camera.
struct Stick {
    float yaw = 0;
    float length = 0;
};
std::optional<Stick> StickOnGround(const std::array<float, 16>& clip_from_world, float stick_x, float stick_y);
// design-form-move P1 (3): the world yaw the stick points to for the walk's place: `view_yaw` (the camera's yaw, the
// flat direction of the last view's T - E, design fact 10) turned by the stick's angle on screen, that angle taken
// from StickOnGround on the drawn frame (its yaw for the stick less its yaw for straight up), so the stick's sides
// are the screen's as for the crawl. No view yaw: StickOnGround's yaw alone. No usable frame: none.
std::optional<float> MoveYaw(std::optional<float> view_yaw, const std::optional<std::array<float, 16>>& clip_from_world,
                             float stick_x, float stick_y);

// Why a form ends (always back to Link, at the form's place).
enum class Leave : std::uint8_t {
    none,
    not_made,     // the form actor was not made in time (Session::kMakeMs), or the game refused it
    no_driver,    // the form is there but its AI never named a node to ask moves with (Session::kNodeMs)
    button,       // the forms button hold again
    link_dead,    // Link's life 0 (his own death and game over play)
    form_gone,    // the form actor went (deleted by the game, fell out of the world)
    do_action,    // A pressed at a door, a ladder or ivy, a crawlspace, a talk (SendsBackToLink)
    event,        // an event or cutscene started
    scene,        // a loading zone or any scene change
    void_out,     // Link's own void respawn
    switch_off,   // the host turned forms off, or the switch
    form_dead,    // design-form-damage D1: the form's own life ran out and its death ended (Link down, as any killing hit)
};
std::string_view LeaveName(Leave l);
// design-form-damage D1: a form that died owes Link's lethal loss, but not a Heroes vs Villains possession's (the
// Villain is not hurt: docs/heroes-villains.md step 5; the taken enemy dies in its place).
constexpr bool OwesLethalLoss(Leave l, bool possession) {
    return l == Leave::form_dead && !possession;
}
// Heroes vs Villains: the player's own end of a possession (the forms button, a strip pick) waits while a hit on the
// form is under 3 s old (`until`: the hit's time + 3 s). An end the game asks (EndForm: a gone enemy, the server) is
// never held.
inline constexpr std::uint64_t kPossessNoLeaveMs = 3000;  // (the server's HeroesVillains::kLeaveHitUs)
constexpr bool PressHeld(bool possession, bool asked_end, std::uint64_t now_ms, std::uint64_t until_ms) {
    return possession && !asked_end && now_ms < until_ms;
}
struct World {
    bool toggle = false;
    std::optional<std::int32_t> link_life;
    bool form_live = true;
    std::uint32_t do_action = action::kNone;
    // A pressed this frame: a do-action prompt alone never ends the form (design-forms-control-452 P2 (8): the
    // Moblin ended by itself walking past Market people), only A at it, as Link's own A would act.
    bool a_pressed = false;
    bool event = false;
    bool scene_changed = false;
    bool void_out = false;
    bool switch_on = true;
    // design-form-damage D1 (FormLife): the form's own life reached 0 (`form_died`) and its death is over
    // (`form_die_done`: the actor went, its Die verb ended, or FormLife::kDieMostMs passed). From the death on no
    // button, A or form-gone ends it any other way: only switch off, Link's own death, or form_dead (a void, a scene
    // change or an event mid-death end it as form_dead too: the death cannot finish there).
    bool form_died = false;
    bool form_die_done = false;
    // design-fix-496 F4 (row 497): our Link was downed while the form is on (his own death reached him: the DBNO
    // guard holds his life at 1, so `link_life` never reads 0). Ends it as link_dead, but not during form_died.
    bool link_downed = false;
};
Leave LeaveFor(const World& w);

// The starting rules: a form starts only from plain play (no event, no menu, alive, on the ground, a child for the
// Stalchild: the game's Stalchild is the child's night enemy; an adult keeps Link until a later phase picks forms
// for him).
struct StartWorld {
    bool switch_on = true;
    bool form_in_pack = false;
    // forms-gate-342: the player killed enough of this kind on this save (the game's DefeatedEnemyNum.<kind> at or
    // above its number, CoopEnemyFormsUnlock::NeededFor).
    bool killed = true;
    bool event = false;
    bool menu = false;
    bool on_ground = true;
    bool child = true;
    bool adult_ok = false;  // the chosen kind takes adult Link too (AgeFits)
    std::optional<std::int32_t> link_life;
    // carry-form (owner 12-04): our Link holds something (his own lift verbs: a pot, a rock, a cucco, a player's
    // copy) / another player carries or threw our Link (CoopLiftPlayerGame::OurInputOff or Carried).
    bool lifting = false;
    bool carried = false;
    // design-form-grab phase 1 (4.4 "a held Link cannot swap", n4): our Link's Rider rides something that is not a
    // horse (a Foe copy's grab, a real ReDead / Like Like, Morpha's tentacle): the game holds him, a swap would leave
    // the Rider on a seat with no Link (coop_enemy_forms_game.cpp reads the Rider, solo too: CoopFormGrab::HeldRiding).
    bool held_riding = false;
    // design-pvp-nut-stun gate S2: our Link is held by a PvP stun (a Deku Nut, the boomerang, the hookshot:
    // CoopPvpStunGame::On()): the forms button (holding the left stick in) starts no form, so a swap is no way out.
    bool stunned = false;
    // design-fix-496 F1 (row 497): our Link is downed (CoopDbno::OurState() not up; up solo and with DBNO off).
    bool downed = false;
    // design-fix-496 F3 (row 497): Link's lethal loss is owed (a form left with form_dead and LethalLoss has not given
    // it yet): a form now would hide Link and the loss would land whenever that form ends. Refused as `dead`.
    bool dying = false;
    // fix-form-held-pack-0141 (row 576): the module holds every create of the chosen kind's actor this run
    // (CoopPuppet::CreateHeld: a randomizer seed's size table being checked or made again, another mod's size table, an
    // actor table without the pack's rows: coop_rando.h HoldPack). The form would never be made (Link frozen kMakeMs,
    // then Leave::not_made): no swap starts, and the chat says why (CoopEnemyFormsGame::TakeHeldRefusal).
    bool pack_held = false;
};
enum class NoStart : std::uint8_t {
    none, switch_off, not_in_pack, not_killed, event, menu, in_air, adult, dead, carrying, carried, held, stunned,
    downed, pack_held
};
NoStart CanStart(const StartWorld& w);
std::string_view NoStartName(NoStart n);

// design-fix-496 F3 (row 497): the swap strip's pick is dropped (no toggle, no restart, no switch) while the form that
// is on is dying (its life 0, the Die playing: World::form_died) or while Link's lethal loss is owed (StartWorld::dying).
inline bool PickDropped(bool form_on, bool form_died, bool loss_owed) {
    return (form_on && form_died) || loss_owed;
}
// A death (the form's or Link's) ends a pending form-to-form restart and the switch: nothing picked before it starts.
inline bool DeathEndsRestart(Leave l) {
    return l == Leave::form_dead || l == Leave::link_dead;
}

// design-form-damage D1 (owner 12-03 06:09 "Their hp uses their native hp"; 12-04 02:18 "when you die as a form you
// become link and get in the down but not out state"): the form's Life component keeps the enemy's DamageParameters and
// reactions; the game's hits take it. Its life and max are our Link's (FormHearts, fix-form-hp-swap-0141), not the enemy's.
// Each frame the caller reads the life and max ([life + 0x1c10] + 8, [life + 0x1c18] + 8: coop_objects.cpp kLifeValue /
// kLifeMax, the same words read for our Link) and steps this. At life 0 the game's own death of that enemy plays
// (kInterruptDie, asked by the game: coop_enemy_forms_game.h kInterruptVerbs); the death is over when the actor went,
// when its Die verb (seen in the main action slot) ended, or kDieMostMs after the life reached 0 (design-form-attack
// NC7's fallback: a death that never ends still ends the form). Then the form leaves with Leave::form_dead and Link
// takes one lethal loss of his whole life (the caller: HurtOurLink with the walk, else the life word). Reads only.
class FormLife {
public:
    static constexpr std::uint64_t kDieMostMs = 6000;
    struct Out {
        std::optional<std::int32_t> life;  // this frame's (none: not read; the last read is kept in Life())
        std::int32_t max = 0;              // the form's max (0: not known yet)
        bool first = false;       // the first read of this form (its "form life:" line, N8's check)
        bool max_from_life = false;  // the max word did not read (or read <= 0): the first life read stands for it (N8)
        bool lost = false;        // the life went down this frame (by `lost_by`)
        std::int32_t lost_by = 0;
        std::int32_t before = 0;  // the life before this frame's loss
        bool died_now = false;    // the life reached 0 this frame
        bool done_now = false;    // the death ended this frame (by `done_by`)
        const char* done_by = "";
    };
    // `life`, `max`: this frame's words (none: not read). `verb`: the form's main action slot verb (none: not read).
    // `present`: the form actor is still on the actor list.
    Out Step(std::optional<std::int32_t> life, std::optional<std::int32_t> max, std::optional<std::int32_t> verb,
             bool present, std::uint64_t now_ms);
    bool Died() const { return died_; }
    bool Done() const { return done_; }
    std::optional<std::int32_t> Life() const { return life_; }
    std::int32_t Max() const { return max_; }
    void Reset() { *this = FormLife{}; }

private:
    std::optional<std::int32_t> life_;
    std::int32_t max_ = 0;
    bool died_ = false;
    bool done_ = false;
    bool die_seen_ = false;
    std::uint64_t died_ms_ = 0;
};

// fix-form-hp-swap-0141 (owner 12-03 06:0x "Their hp uses their native hp"; 12-10 07:5x "hp is still jacked up when
// you swap to a form"): a form carries the player's OWN hearts. D1 gave it the enemy's life (a Wolfos 9 = 2 1/4 hearts on
// a 20-heart row, a Stalchild half a heart). Life counts in one unit for both (design-form-damage D3: a quarter heart),
// so on the form's first life read the caller writes our Link's life and max into the form's Life (Take, then Held with
// the read-back). The game's own hits, flinches and death still run on the form (FormLife); its death is Link's lethal
// loss as before. At an end without a death, Back gives Link's life moved by what the form lost or gained since.
class FormHearts {
public:
    struct Pair {
        std::int32_t life = 0;
        std::int32_t max = 0;
    };
    static constexpr int kTakeFrames = 30;  // first reads of a form that wait for Link's pair before giving up
    // Each life read of the form until it took (or gave up): the pair to write into the form's Life, or none (asked
    // already, or Link's pair not known: tried again for kTakeFrames reads, then the form keeps the enemy's own life).
    std::optional<Pair> Take(std::optional<Pair> link) {
        if (asked_) return std::nullopt;
        if (!link || link->life <= 0 || link->max <= 0) {
            if (++tries_ >= kTakeFrames) asked_ = true;
            return std::nullopt;
        }
        asked_ = true;
        taken_ = std::min(link->life, link->max);
        max_ = link->max;
        return Pair{*taken_, link->max};
    }
    static constexpr int kKeepWrites = 5;
    // Each later read after a take: the form's max word back on another value (the enemy's own set-up wrote its
    // MaxLife again) -> the pair to write once more (the form's last life `last`, at most the max); at most
    // kKeepWrites times a form, then the form keeps what the game set (Held(false): no hand-back).
    std::optional<Pair> Keep(std::optional<std::int32_t> max_now, std::optional<std::int32_t> last) {
        if (!taken_ || !max_now || *max_now == max_) return std::nullopt;
        if (++keeps_ > kKeepWrites) {
            taken_.reset();
            return std::nullopt;
        }
        return Pair{std::clamp(last.value_or(*taken_), std::int32_t{1}, max_), max_};
    }
    // The written pair read back from the form: held or not (not: the form keeps its own life, no hand-back).
    void Held(bool held) {
        if (!held) taken_.reset();
    }
    bool Asked() const { return asked_; }
    bool Taken() const { return taken_.has_value(); }
    std::optional<std::int32_t> TakenLife() const { return taken_; }
    // The form's end with its last life read `form`: Link's life to write (his life now `link_now` of `link_max`
    // moved by what the form lost or gained since it took his, at least 1), or none (no take, a death: Link's lethal
    // loss is its own path, no read, or no change).
    std::optional<std::int32_t> Back(std::optional<std::int32_t> form, bool died, std::int32_t link_now,
                                     std::int32_t link_max) const {
        if (!taken_ || died || !form || *form <= 0 || link_now <= 0 || link_max <= 0) return std::nullopt;
        const std::int32_t want = std::clamp(link_now + (*form - *taken_), std::int32_t{1}, link_max);
        if (want == link_now) return std::nullopt;
        return want;
    }
    void Reset() { *this = FormHearts{}; }

private:
    bool asked_ = false;
    int tries_ = 0;
    int keeps_ = 0;
    std::int32_t max_ = 0;
    std::optional<std::int32_t> taken_;
};

// design-form-damage D1 step 3 (design-oncall-0140-2 G1): from the form's death on the caller asks it nothing (no walk,
// run, attack, ability) and drops the presses, so no asked move replaces the game's Die and a life-0 form never walks.
inline bool FormMayMove(const FormLife& life) { return !life.Died(); }

// design-form-damage D1 step 3: when the dead form's Link takes his lethal loss. The form left with Leave::form_dead
// (Dead); the loss waits until the Follow shows Link again (his no-hit bit off: coop_form_anchor.h Follow::Show) and
// kShownFrames caller frames have passed (Show's no-hit calls ran), then Due gives true once.
class LethalLoss {
public:
    static constexpr int kShownFrames = 2;
    void Dead() { wanted_ = true, frames_ = 0; }
    // One caller frame: `link_shown` = no form drawn on Link (Follow::Hidden false) and our Link known.
    bool Due(bool link_shown) {
        if (!wanted_) return false;
        if (!link_shown) {
            frames_ = 0;
            return false;
        }
        if (++frames_ < kShownFrames) return false;
        wanted_ = false;
        return true;
    }
    bool Wanted() const { return wanted_; }
    void Reset() { *this = LethalLoss{}; }

private:
    bool wanted_ = false;
    int frames_ = 0;
};

// Link's body hidden while in a form, by the bit the game's own AI setter changes: ExecuteModelSetVisible's execute
// (main+0x2737e50; its twin main+0x28ddf10) takes the node's actor [[[node+8]+8]+0x1f0] and, for its input IsVisible
// (string main+0x3d7070b, the node's only input), ldset (true) / ldclr (false) 0x800000 on the word actor+0x4ac. The
// old shown bit 0x10000 (proven on gear pieces, coop_char_colours.h) is cleared with it. Only the bits WE cleared are
// set again on leave: a bit the game itself had off (an event hid him) stays as the game left it. The word is changed
// with an atomic set/clear (Guest::Fetch32), as the game's ldset/ldclr, so a game bit set in between is never lost.
class BodyHide {
public:
    static constexpr std::uint32_t kModelVisibleBit = 0x800000;  // ExecuteModelSetVisible's IsVisible
    static constexpr std::uint32_t kShownBit = 0x10000;          // CoopCharColours::kShownBit
    static constexpr std::uint32_t kBits = kModelVisibleBit | kShownBit;
    // Each frame of hiding kBits are cleared; `before` is the word just before that clear (our bits: those it had on).
    void Hidden(std::uint32_t before) { ours_ |= before & kBits; }
    // Leaving: the bits to set again (only ours), and nothing of ours left.
    std::uint32_t Back() { return std::exchange(ours_, 0u); }
    std::uint32_t Ours() const { return ours_; }
    void Reset() { ours_ = 0; }

private:
    std::uint32_t ours_ = 0;
};

// Link's own actor takes no hit while in a form (the form's own Life takes the hits, FormLife), by the game's
// own no-hit state of a body. main+0x158d40(body, flag) sets a body's no-hit flag (body+0x70 bit 11, under the body's
// lock +0x38). Each actor keeps a map of its bodies, [[actor+0x270]+0x240] (CoopBossNative::addr kComponentNoHit: u64
// keys +0x20, u32 values +0x28, s32 slots +0x34), whose value is a set of requester bits: OneshotChangeForceNoHitMode
// (main+0x295f0d0) uses bit 0, the Life component's own invincibility after a hit (main+0x8d72c0) bit 1 on the bodies
// of the sensor list ([[[actor+0x270]+0x50]+0x20]: s32 n +0x38, list +0x40; each entry [+8] a group of s32 n at
// +0x10, 0x18-byte items at +0x18, the body at item +8). Both call main+0x158d40(body, 1) when a value leaves 0 and
// (body, 0) when it comes back to 0. We do the same with our own bit on every body of Link's sensor list, as the
// game's invincibility does (a player still takes loading zones and doors then: his layers and contacts are kept).
class NoHit {
public:
    static constexpr std::uint32_t kOurBit = 0x80000000u;  // (the game's requesters: bit 0, bit 1)
    // Our bit was just set on the body's value; `before` is the value before. True: the value left 0, call
    // main+0x158d40(body, 1) now, as the game does.
    bool Marked(std::uint64_t body, std::uint32_t before);
    bool Ours(std::uint64_t body) const;
    // Our bit was just cleared; `before` is the value before. True: our bit was all that held it, call
    // main+0x158d40(body, 0) now.
    static bool Unmarked(std::uint32_t before) { return (before & kOurBit) != 0 && (before & ~kOurBit) == 0; }
    std::size_t Count() const { return ours_.size(); }
    const std::vector<std::uint64_t>& Bodies() const { return ours_; }  // (design-fix-492 F1's read-back)
    void Reset() { ours_.clear(); }

private:
    std::vector<std::uint64_t> ours_;
};

// design-fix-492 step 4 (read only): the stray asks OnRequest answers "taken" on our form (asks that are not ours and
// not a world verb: an AI the pack kept, or the game's node-less ask of a slot), counted by verb from any thread, so the
// log says whether anything asks moves on the form at rest. Line: every kEveryFrames frames when the count rose,
// "form stray asks: N (verb V x n, ...)" (the most-asked kListed verbs first).
class StrayAsks {
public:
    static constexpr std::size_t kVerbs = 320;  // (a verb at or above it is counted as "other")
    static constexpr std::uint64_t kEveryFrames = 600;
    static constexpr std::size_t kListed = 6;
    void Count(std::int64_t verb);
    std::uint64_t Total() const { return total_.load(std::memory_order_relaxed); }
    // The caller's frame: the line when `frame` is a multiple of kEveryFrames and the total rose since the last line.
    std::optional<std::string> Line(std::uint64_t frame);
    // A new form: the counts start again.
    void Reset();

private:
    std::array<std::atomic<std::uint32_t>, kVerbs + 1> by_verb_{};
    std::atomic<std::uint64_t> total_{0};
    std::uint64_t said_ = 0;
};

// The present thread's rules, one Step a module frame: when the form is wanted (the copy director makes it at Link's
// place) and when the player is back to Link. Every part missing ends in plain Link: a form not made within kMakeMs,
// a form whose own AI named no node to ask with within kNodeMs (no move could be asked: the boss copies' rule, a
// move with no node is dropped), the form gone, the switch off.
class Session {
public:
    static constexpr std::uint64_t kMakeMs = 4000;
    static constexpr std::uint64_t kNodeMs = 3000;
    struct In {
        bool toggle = false;            // StickButton's toggle since the last Step
        StartWorld start;               // (its link_life, event, menu, child also used to leave)
        std::optional<std::string> scene;
        std::array<float, 3> link{};    // Link's place (the form is made there)
        bool link_known = false;        // Link read this frame (false: a load, the title: nothing starts)
        bool form_live = false;         // the director made the form and it is on the actor list
        bool node = false;              // a node of the form's own AI is known
        std::uint32_t do_action = action::kNone;
        bool a_pressed = false;         // A pressed since the last Step (World::a_pressed)
        bool form_died = false;         // design-form-damage D1 (World::form_died / form_die_done, FormLife)
        bool form_die_done = false;
    };
    struct Out {
        bool want = false;              // the form copy is wanted (keep it / make it)
        std::uint64_t epoch = 0;        // a new one for each form made (the copy's key)
        std::array<float, 3> at{};      // where it is made
        Leave left = Leave::none;       // this Step ended the form
        NoStart refused = NoStart::none;  // this Step's toggle was refused
    };
    Out Step(const In& in, std::uint64_t now_ms);
    bool On() const { return state_ != State::off; }

private:
    enum class State : std::uint8_t { off, making, live };
    State state_ = State::off;
    std::uint64_t since_ms_ = 0;
    std::uint64_t epoch_ = 0;
    std::array<float, 3> at_{};
    std::optional<std::string> scene_;
};

// The game's brain verb as the BSA keeps it (s32 at BSA+0x28, set by main+0x6733b0): an index of the game's BrainVerb
// enum, NOT the murmur3 of its name. Its names are in decompressed main at file offset 0x3eefbd0, in enum order
// ("None", "Wait", "WaitAtCamp", ...: LandBattle is the 13th, so 12; SpringOutAppear 56, EventAIAndHidden 62), and
// the game's own setter calls pass such small numbers (main+0x2619ad4 0xf, +0x2b51444 0x24, +0x2b5ad8c 0xb). The
// romfs bgyml files (SchedulerParam BrainVerbs) store the same enum as murmur3 of the name (LandBattle 860217336:
// tools/puppet_pack/enemy_forms.py FIGHT_BRAIN_VERB); that number is never a brain verb at run time.
inline constexpr std::int32_t kFightBrainVerb = 12;  // LandBattle (enemy_forms.py FIGHT_BRAIN_VERB_ENUM)

// rc17f + rc17j crash (every form, own and copy; forms-crash-342-3): our caller forced 860217336 (LandBattle's murmur3)
// into the BSA. Every form's brain root (its BSAParam BrainAinPath) walks a SelectorBSABrainVerbUpdater whose cases are
// enum numbers (Wolfos: 1, 18, 12, 16, 44, 62, 56); a verb outside them takes its __CHILD_ENUM_OTHER child, an Alert
// node (type 10, "unexpected brain verb") that a release game never builds: the node walker f_800e98c0 read the
// instance's node array past its end (count = file nodes - 1), took slot 0 and walked a null node (null read +0x1f,
// write +0x18). The pack makes a kind only when its own brain root has a kFightBrainVerb case
// (enemy_forms.check_form, from the player's romfs), and we never set any other verb. Rules for the form and copies:
// - our caller sets kFightBrainVerb only once the form's own brain chose its first verb (`now` != 0: before that its
//   BSA is still being set up) and while it is not in it already;
// - the form's (copy's) own brain verb change is refused only while it is in kFightBrainVerb (its own changes before
//   that are the game's, every one a case of its brain root);
// - its ask node is learnt only from an ask made in kFightBrainVerb (Wolfos' first verb, SpringOutAppear, asks Appear
//   95 from its own container: rc17j learnt that node, not the fight's).
inline bool RefuseOwnBrainVerb(bool ours, bool own_call, std::int32_t now) {
    return ours && !own_call && now == kFightBrainVerb;
}
inline bool SetDrivenBrainVerbNow(std::int32_t now) {
    return now != 0 && now != kFightBrainVerb;
}
inline bool LearnsNodeIn(std::optional<std::int32_t> brain) {
    return brain == kFightBrainVerb;
}

// Row 510 F2 (design-fix-510 'DESIGN 2026-12-06' C): no live form while our Link is gone (no game, or our Link not on
// the actor list: a load, a death, a scene change while a form is on). NewFrame's two early exits cleared the form
// body only, so OurFormOn / FormActor / FormLife and the emit wrap's form check (coop_hookshot) said "in a form" until
// the next full frame with a Link: ~1 s of our Link's sounds answered as the form's after a load, the lift seeing a
// form, PvP and enemy shots reading a stale body. `S`: the game glue's Shared (its atomics of these names).
template <typename S>
void ClearFormShared(S& s) {
    s.form_live.store(false, std::memory_order_release);
    s.form_bsa.store(0, std::memory_order_release);
    s.form_actor.store(0, std::memory_order_release);
    s.form_life.store(0, std::memory_order_release);
    s.form_life_now.store(-1, std::memory_order_release);
}

}  // namespace CoopEnemyForms
