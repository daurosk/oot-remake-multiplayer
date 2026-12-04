// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms (row 342, docs/enemy-forms.md): the kinds a player can turn into, one row each: the enemy, the pack's
// form actor made from it (tools/puppet_pack/enemy_forms.py KINDS, the same rows: tests/test_enemy_forms.py checks
// them against this file) and the driver's verb map, i.e. which of the enemy's own moves the pad asks.
//
// Every verb here is one the enemy's own AI asks, proven at pack time from the player's own romfs by
// enemy_forms.check_form (asked_verbs): an ActionVerb parameter of its AI files (its pack, and the AI.Global files its
// BSAParam roots and action-sequence containers name: the ask nodes ExecuteBSAInvokeActionVerbWithArgs and its verb
// checks) or a container ActionSeq's own ActionVerb / ApproachMoveActionVerb (murmur3 of the verb's name). The same
// check proves its action root (BSAParam ActionSlotMainAin) has a command for each and its fight AI names an ask node;
// a kind that fails is left out of the pack, so FormActorFor never makes it. Verb numbers: the game's action verb
// enum (coop_enemy_forms.h top), its names in decompressed main at file offset 0x3eea566: 1 Walk, 3 Strafe, 4 Run,
// 9 BackStep, 10 BackFlip, 13 Jump, 22 Turn, 40 Wait, 72 LookAround, 95 Appear, 96 Disappear, 112 BasicAttack,
// 116 RushAttack, 118 DodgeAttack (P4: coord reports/forms-kinds-342-p4-tools/verbnames.json, the same enum read).
//
// Each kind's asked verbs (the dump romfs, read 2026-11-29):
// - Stalchild: 1, 40, 95, 96, 112 (its pack: Enemy_Stalchild_LandBattle.actionseq.root and the RangeKeepMove's
//   ApproachMoveActionVerb Walk). Run 4 is asked by none of its AI, but row 0 stays exactly as P1 shipped it in
//   0.13.0 (A #105): its Run is kept (enemy_forms.py P1_KEPT: checked against its action root only).
// - Moblin (spear): 1, 22, 40, 72, 116, 118 (LandBattle = one ActionSeq_Simple, AI.Global Simple.actionseq.root,
//   verb murmur3 3836558207 = "RushAttack"; its pack's Enemy_Moblin_Patrol_Turn.actionseq.root 72, 22, 1; 118 in its
//   AI). No Run: the stick walks only.
// - Stalfos: 3, 4, 8, 9, 13, 22, 40, 78, 80, 95, 112 (AI.Global Enemy_Stalfos_LandBattle.actionseq.root, 14 ask
//   nodes). No Walk: the stick runs.
// - Wolfos: 1, 4, 9, 10, 13, 22, 31, 40, 80, 95, 112, 174, 188, 202 (AI.Global Enemy_Wolfos_LandBattle, 19 nodes).
// - Not a kind: the Moblin with club (Enemy_Moblin_Club): its AI asks only 40, 73, 112, no Walk or Run.
// P4 (forms-kinds-p4, the dump romfs read 2026-11-30; each passes check_form, with this many ask nodes in its fight
// AI): the moves its own AI asks that its action root has as a plain command (reports/forms-kinds-342-p4-tools
// p4-scan.txt); the rows map only a walk, an attack and at most two more of them.
// - Dinolfos (11): Walk, Run, Jump, BackStep, RushAttack (also Strafe, SideStep, Turn, Appear, Uproar ...).
// - Iron Knuckle (black, 8): Walk, Run, BasicAttack, DodgeAttack (also Sit, StandUp, Turn).
// - Like Like (3): Walk, BasicAttack (also Flee). Torch Slug (2): Walk, Run, BasicAttack (also Flee, Summon, Turn).
// - ReDead, Gibdo (15 each): Walk, BasicAttack (also Crouch, Sit, Stand, Tired, TurnAround; no Run asked).
// - Not kinds (yet): Lizalfos (Enemy_Lizalfos has no Enemy_Lizalfos_Name label in ActorMsg/Enemy.msbt and no
//   museum entry, so the strip has no game name for it); Tektite (no attack verb), Keese/Bubble/Peahat (flying),
//   Octorok/Deku Baba/Freezard/Amos/Scrub/Skulltula (no Walk or Run asked), Leever (no attack), Beamos (no BSA).
// P5 (forms-kinds-p5, the dump romfs read 2026-11-30, the same scan): 93 Dive, 117 SpinAttack (verbnames.json).
// - Iron Knuckle silver, white (8 each): the black one's moves. White Wolfos (19): the Wolfos' moves.
// - Dodongo (13): Walk, BasicAttack, SpinAttack (also Discover, Eat, Turn; no Run asked).
// - Baby Dodongo (8): Walk, BasicAttack, Dive, Appear (also Eat, Turn).
// - Not kinds (P5): Big Leever (asks Run, RushAttack, Disappear, Appear, but none of its AI asks Wait, the move
//   the driver asks when the stick is let go: check_form fails), Stalfos_Weak (the game names it "Stalfos" and it
//   asks the Stalfos' moves: a second Stalfos slot), Stalfos_ForChild and Stalchild_Big (no _Name label; their
//   kills count as Stalfos / Stalchild), Biri and Poe (floating: the flying camera rule), Floormaster and Gohma
//   Larva (no attack asked), Dead Hand (no Walk or Run), Stinger and Shell Blade (water), Bari, Skullwalltula, Tentacle (no ask node), Anubis, Spike, Shabom, Tailpasaran,
//   Flying Pot (no BSA), the mid-bosses (after P4 in the design).
// P6 (forms-kinds-p6, the dump romfs read 2026-11-29: the scan of all 341 Enemy_* packs, then check_form on the
// rows; coord reports/forms-kinds-342-p6-tools): 114 JumpAttack (verbnames.json).
// - Freezard (5): Run, BasicAttack, Disappear, Appear (also PreLaunch, Turn, ForceReturnHome; no Walk asked). P4's
//   "no Walk or Run asked" for it was wrong: its AI asks Run. A sinks and rises as the Stalchild's does.
// - Lizalfos (Enemy_MiddleBoss_Lizalfos, 17): Walk, Run, BasicAttack, Jump (also Strafe, Turn, Provoke ...). The
//   game's only Lizalfos with a _Name label ("Lizalfos") and a museum entry; plain Enemy_Lizalfos has neither (P4).
// - Blue Tektite, Red Tektite (10 each): Walk, Run, Jump (also Discover, Turn; no attack asked, no JumpAttack):
//   B asks the jump, its only move toward a foe.
// - Not kinds (P6): Gerudo Thief (Run, BasicAttack, JumpAttack, but none of its AI asks Wait: check_form fails), Iron
//   Knuckle (Nabooru) (the black one's moves; a fourth "Iron Knuckle" slot, with no _Name label in EUde), Big Octo
//   (Walk, SpinAttack, Jump; 5.5 m and bound to its water arena), Dark Link and Flare Dancer (no attack asked), Poe
//   Meg and the other Poes, Bubbles, Keese, Guay (floating: the flying camera rule), Stinger (water), the bosses.
// P7 (forms-kinds-p7, the dump romfs read 2026-11-30: P5/P6's left-out kinds again; coord
// reports/forms-kinds-342-p7-tools p7scan.py, p7names.py, p7model.py, p7verbfiles.py, p7risky.py): 117 SpinAttack.
// - Big Octo (3): Walk, SpinAttack, Jump (also TurnAround, Warp). Its arena's water is not its move: its Walk is the
//   game's own; 5.5 m wide (the camera distance is still not applied, as for every kind).
// - New pack rule (review-a105-6): a kind whose kept AI starts an event or writes the save's GameData is left out
//   (enemy_forms.py FORM_REFUSED_NODES). It leaves out Iron Knuckle (Nabooru) (its brain root: BossCommon.StartEvent)
//   and the Gerudo Thief (its brain root: BossCommon.StartEvent; its InterruptDie: OneShotSetNonStructGameDataBool),
//   though both ask their moves (the Thief asks no Wait: its fight AI asks Search 73 instead). No shipped kind has
//   such a node.
// - Still not kinds (P7): Big Leever (asks only Run, RushAttack, Disappear, Appear: no stand-still move to ask on
//   let go), Dark Link (no attack asked: its swings come from mirroring Link, no AI asks them), Flare Dancer (no
//   attack asked; its fire is the second actor _FireBody, whose RideFireBody_* moves no AI asks), Poe Meg (no Walk
//   or Run asked), the floaters that do pass (Poe, Keese, Bubbles, Guay: Walk, BasicAttack, Wait) and the water
//   ones (Stinger: Walk, BasicAttack, Wait): Link is put on the form's own place every frame
//   (coop_enemy_forms_game.cpp, the setter), so a hovering form holds Link in the air and a water form puts him in
//   deep water (a form ends there); they wait for a cited ground/water rule for Link's place. Biri (no Wait asked),
//   Peahat (no attack), Shell Blade (Swim only), Octorok/Skulltula/Amos/Deku Baba (no Walk or Run asked).
// Every kind is held in the fight brain verb LandBattle (860217336, kDrivenBrainVerb), whose AI names the node our
// moves are asked with. Every ask node passes a TargetPos (the node's input of that name, same files): the moves get
// a place ahead of the form (`places`), where the enemy's AI puts its foe. Variations (SideStep:Left, Jump:ToBehind)
// are not asked: only verbs with a plain command.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace CoopEnemyForms {

// Which Link may turn into the kind (the Stalchild: the child's night enemy, P1's rule; the others are met by both).
enum class Age : std::uint8_t { child, any };
// What A does: `hide` asks a_verb (sink) and, sunk, a_back (rise), the stick and B doing nothing while sunk (the
// Stalchild's Disappear/Appear); `move` asks a_verb as one more move, like B.
enum class APress : std::uint8_t { hide, move };

// A move's length (design-forms-native-463 P2 (4)): an ability plays for its kind's frame count, then the locomotion
// Link's speed wants is asked. The counts are CHOICES, not game values: the old attack_ms / a_ms / r_ms of each row
// (before 5274b3734) at 60 frames a second (900 ms -> 54, 1000 -> 60, 1200 -> 72, 1500 -> 90, 1800 -> 108, 800 -> 48,
// 0 for a button the kind has no move on). Phase 3 replaces them with the game's own end of an action (N1).
struct Kind {
    std::string_view enemy;
    std::string_view actor;
    Age age = Age::any;
    std::int32_t walk = 1;         // the stick under Driver::kRunStick (design-form-move P1 (3); a hop kind: its hop)
    std::int32_t run = 0;          // the stick from Driver::kRunStick (0: `walk` at every stick length)
    std::int32_t attack = 0;       // B or Y
    APress a_press = APress::move;
    std::int32_t a_verb = 0;       // A (0: nothing)
    std::int32_t a_back = 0;       // A while sunk (hide only)
    std::int32_t r_verb = 0;       // R (0: nothing)
    bool places = true;            // attack, A and R are asked with a place (false: no place, P1's Stalchild):
                                   // the lock-on target, else Driver::kAbilityAheadM ahead of Link's facing
    float reach_m = 2.0f;          // the kind's reach (design-forms-native-463 A1: the victim's reach rule)
    // The museum's framing radius (the kind's Enemy_*_Dictionary EnemyDictionaryParam CharacterBoundingRadius):
    // the form camera's size (row 458, coop_form_camera.h FromRadius: big forms stretch the game's view back and up).
    float camera_radius_m = 0;
    // design-forms-control-452 P4 (review A2): the move asked first when the form is made, in the frame Link is hidden
    // (Appear 95: the form rises into view instead of popping in). Set only where the kind's own AI asks 95 and its
    // action root has it (the asked-verb lists at the top: Stalchild, Stalfos, Wolfos and White Wolfos, Dinolfos, Baby
    // Dodongo, Freezard); 0: nothing asked first.
    std::int32_t appear = 0;
    std::uint64_t attack_frames = 0;  // B or Y's move plays this many frames (a CHOICE, above)
    std::uint64_t a_frames = 0;       // A's move (a hide kind: its sink and its rise each)
    std::uint64_t r_frames = 0;       // R's move
    // design-form-move P1 (3) C3: the kind's move is one whole hop (Tektite: plain Run = its Jump module, one hop per
    // ask, design fact 19), so the stick asks `walk` as an ability (once, ended by the animation) and never per frame.
    bool hop = false;
};

// The rows (tools/puppet_pack/enemy_forms.py KINDS). Row 0 is the default kind (P1's Stalchild, unchanged); the
// others are made only once a kind is chosen (CoopEnemyFormsGame::ChooseKind, the swap strip's pick).
inline constexpr std::array<Kind, 20> kKinds{{
    // design-form-move P1 (3) R1: run 0 (its AS has no Run clip, design-form-kinds-a R1).
    {.enemy = "Enemy_Stalchild", .actor = "CoopForm_Stalchild", .age = Age::child, .walk = 1, .run = 0,
     .attack = 112, .a_press = APress::hide, .a_verb = 96, .a_back = 95,
     .r_verb = 0, .places = false, .reach_m = 2.0f, .camera_radius_m = 2.3f, .appear = 95,
     .attack_frames = 54, .a_frames = 72, .r_frames = 0},
    {.enemy = "Enemy_Moblin", .actor = "CoopForm_Moblin", .age = Age::any, .walk = 1, .run = 0,
     .attack = 116, .a_press = APress::move, .a_verb = 118, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 4.0f, .camera_radius_m = 3.8f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    {.enemy = "Enemy_Stalfos", .actor = "CoopForm_Stalfos", .age = Age::any, .walk = 4, .run = 0,
     .attack = 112, .a_press = APress::move, .a_verb = 13, .a_back = 0,
     .r_verb = 9, .places = true, .reach_m = 2.0f, .camera_radius_m = 2.5f, .appear = 95,
     .attack_frames = 72, .a_frames = 72, .r_frames = 48},
    {.enemy = "Enemy_Wolfos", .actor = "CoopForm_Wolfos", .age = Age::any, .walk = 1, .run = 4,
     .attack = 112, .a_press = APress::move, .a_verb = 13, .a_back = 0,
     .r_verb = 10, .places = true, .reach_m = 2.0f, .camera_radius_m = 2.0f, .appear = 95,
     .attack_frames = 60, .a_frames = 72, .r_frames = 54},
    // P4 (forms-kinds-p4). (Move times: the game's own, P2.) Camera radius from each
    // Enemy_<X>_Dictionary EnemyDictionaryParam CharacterBoundingRadius.
    {.enemy = "Enemy_Dinolfos", .actor = "CoopForm_Dinolfos", .age = Age::any, .walk = 1, .run = 4,
     .attack = 116, .a_press = APress::move, .a_verb = 13, .a_back = 0,
     .r_verb = 9, .places = true, .reach_m = 4.0f, .camera_radius_m = 2.0f, .appear = 95,
     .attack_frames = 90, .a_frames = 72, .r_frames = 48},
    {.enemy = "Enemy_IronKnuckle_Black", .actor = "CoopForm_IronKnuckle_Black", .age = Age::any, .walk = 1, .run = 4,
     .attack = 112, .a_press = APress::move, .a_verb = 118, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 2.5f, .camera_radius_m = 3.8f, .appear = 0,
     .attack_frames = 108, .a_frames = 108, .r_frames = 0},
    {.enemy = "Enemy_LikeLike", .actor = "CoopForm_LikeLike", .age = Age::any, .walk = 1, .run = 0,
     .attack = 112, .a_press = APress::move, .a_verb = 0, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 2.0f, .camera_radius_m = 2.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // design-form-move P1 (3) R2: walk = Run 4, run 0 (its Walk is a wander, not steered; design-form-kinds-a R2).
    {.enemy = "Enemy_TorchSlug", .actor = "CoopForm_TorchSlug", .age = Age::any, .walk = 4, .run = 0,
     .attack = 112, .a_press = APress::move, .a_verb = 0, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 1.5f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 60, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_ReDead", .actor = "CoopForm_ReDead", .age = Age::any, .walk = 1, .run = 0,
     .attack = 112, .a_press = APress::move, .a_verb = 0, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 1.5f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_Gibdo", .actor = "CoopForm_Gibdo", .age = Age::any, .walk = 1, .run = 0,
     .attack = 112, .a_press = APress::move, .a_verb = 0, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 1.5f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // P5 (forms-kinds-p5). (Move times: the game's own, P2.) Camera radius as P4.
    {.enemy = "Enemy_IronKnuckle_Silver", .actor = "CoopForm_IronKnuckle_Silver", .age = Age::any, .walk = 1, .run = 4,
     .attack = 112, .a_press = APress::move, .a_verb = 118, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 2.5f, .camera_radius_m = 2.8f, .appear = 0,
     .attack_frames = 108, .a_frames = 108, .r_frames = 0},
    {.enemy = "Enemy_IronKnuckle_White", .actor = "CoopForm_IronKnuckle_White", .age = Age::any, .walk = 1, .run = 4,
     .attack = 112, .a_press = APress::move, .a_verb = 118, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 2.5f, .camera_radius_m = 3.5f, .appear = 0,
     .attack_frames = 108, .a_frames = 108, .r_frames = 0},
    {.enemy = "Enemy_Wolfos_White", .actor = "CoopForm_Wolfos_White", .age = Age::any, .walk = 1, .run = 4,
     .attack = 112, .a_press = APress::move, .a_verb = 13, .a_back = 0,
     .r_verb = 10, .places = true, .reach_m = 2.0f, .camera_radius_m = 2.2f, .appear = 95,
     .attack_frames = 60, .a_frames = 72, .r_frames = 54},
    {.enemy = "Enemy_Dodongo", .actor = "CoopForm_Dodongo", .age = Age::any, .walk = 1, .run = 0,
     .attack = 112, .a_press = APress::move, .a_verb = 117, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 3.0f, .camera_radius_m = 2.2f, .appear = 0,
     .attack_frames = 108, .a_frames = 90, .r_frames = 0},
    // A burrower: A sinks (Dive) and, sunk, rises (Appear), as P1's Stalchild; B is asked with a place.
    {.enemy = "Enemy_BabyDodongo", .actor = "CoopForm_BabyDodongo", .age = Age::any, .walk = 1, .run = 0,
     .attack = 112, .a_press = APress::hide, .a_verb = 93, .a_back = 95,
     .r_verb = 0, .places = true, .reach_m = 1.5f, .camera_radius_m = 1.4f, .appear = 95,
     .attack_frames = 60, .a_frames = 72, .r_frames = 0},
    // P6 (forms-kinds-p6). (Move times: the game's own, P2.) Camera radius as P4.
    // Freezard: no Walk asked, the stick runs; A sinks (Disappear) and, sunk, rises (Appear); B is the breath.
    {.enemy = "Enemy_Freezard", .actor = "CoopForm_Freezard", .age = Age::any, .walk = 4, .run = 0,
     .attack = 112, .a_press = APress::hide, .a_verb = 96, .a_back = 95,
     .r_verb = 0, .places = true, .reach_m = 2.0f, .camera_radius_m = 1.6f, .appear = 95,
     .attack_frames = 90, .a_frames = 72, .r_frames = 0},
    {.enemy = "Enemy_MiddleBoss_Lizalfos", .actor = "CoopForm_MiddleBoss_Lizalfos", .age = Age::any, .walk = 1,
     .run = 4, .attack = 112, .a_press = APress::move, .a_verb = 13, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 2.0f, .camera_radius_m = 2.3f, .appear = 0,
     .attack_frames = 72, .a_frames = 72, .r_frames = 0},
    // Tektites: no attack asked; B asks the jump (toward the place ahead), A does nothing. design-form-move P1 (3) C3:
    // walk = Run 4 (plain Run = one hop, fact 19), run 0, `hop`: the stick asks the hop as an ability (their Walk is
    // an attack hop at a foe: a button's, design-form-actions-all).
    {.enemy = "Enemy_Tektite_Blue", .actor = "CoopForm_Tektite_Blue", .age = Age::any, .walk = 4, .run = 0,
     .attack = 13, .a_press = APress::move, .a_verb = 0, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 3.0f, .camera_radius_m = 1.7f, .appear = 0,
     .attack_frames = 72, .a_frames = 0, .r_frames = 0, .hop = true},
    {.enemy = "Enemy_Tektite_Red", .actor = "CoopForm_Tektite_Red", .age = Age::any, .walk = 4, .run = 0,
     .attack = 13, .a_press = APress::move, .a_verb = 0, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 3.0f, .camera_radius_m = 1.75f, .appear = 0,
     .attack_frames = 72, .a_frames = 0, .r_frames = 0, .hop = true},
    // P7 (forms-kinds-p7). (Move times: the game's own, P2.) Camera radius as P4.
    // Big Octo: no Run asked, the stick walks; B spins (SpinAttack), A jumps.
    {.enemy = "Enemy_MiddleBoss_BigOcto", .actor = "CoopForm_MiddleBoss_BigOcto", .age = Age::any, .walk = 1,
     .run = 0, .attack = 117, .a_press = APress::move, .a_verb = 13, .a_back = 0,
     .r_verb = 0, .places = true, .reach_m = 4.0f, .camera_radius_m = 5.5f, .appear = 0,
     .attack_frames = 108, .a_frames = 90, .r_frames = 0},
}};

// The row of form actor `actor` (none: not a kind).
constexpr const Kind* KindOf(std::string_view actor) {
    for (const Kind& k : kKinds) {
        if (k.actor == actor) {
            return &k;
        }
    }
    return nullptr;
}

constexpr bool AgeFits(const Kind& k, bool child) { return k.age == Age::any || child; }

}  // namespace CoopEnemyForms
