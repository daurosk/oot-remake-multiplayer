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
// a place ahead of the form (`places`), where the enemy's AI puts its foe.
// design-form-actions-all phase 1 (coord reports/design-form-actions-all.md 4.3, its appendix T1 = these rows): every
// button is a ROLE, the same on every kind, and asks one command of the kind's own action root by verb number and,
// where the command has one, its VARIATION name (the request's plug: the game runs `<verb's name>:<plug>`, design
// fact F3, as the boss copies ask Twinrova's 'Ice' since row 222). Y / B = the plain main attack; X = a second swing;
// ZR = the special; A = jump (or the hide pair); R = a hop by the stick (none: evade; back: evade_back, else evade;
// left / right: evade_left / evade_right; forward: evade_fwd); L = the next pose of `poses` (a pose with a `leave`
// toggles with it). An empty Ask (verb 0) does nothing. `root_only`: the command is in the kind's action root but
// none of its AI asks that verb (design N3; enemy_forms.check_form then checks the root only); verbs per kind as
// coord reports/design-form-actions-all-tools/actscan.txt "asked:". `needs_target`: asked only while ZL holds a
// target and the form's Target slot 0 takes its place (phase 3, Driver::Aimed): those moves work out a place behind
// the target actor (appendix T2 c (2), A3).
// Verb numbers (appendix T1 head, verbnames.json): 8 SideStep, 12 Crouch, 21 TurnAround, 23 Warp, 31 StepJump, 39 Eat,
// 48 Stretch, 51 Discover, 73 Search, 78 Uproar, 80 Provoke, 85 StandUp, 89 Cower, 102 Summon, 113 LargeAttack,
// 114 JumpAttack, 117 SpinAttack, 179 PreLaunch, 180 ConsecutiveAttack, 189 Sit, 190 Stand, 215 Tired.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace CoopEnemyForms {

// Which Link may turn into the kind (the Stalchild: the child's night enemy, P1's rule; the others are met by both).
enum class Age : std::uint8_t { child, any };

// One ask of the kind's action root (design-form-actions-all P1 step 1): its verb, its variation (empty: the plain
// command), and the two marks above. verb 0: the button does nothing on this kind.
struct Ask {
    std::int32_t verb = 0;
    std::string_view variant{};
    bool root_only = false;
    bool needs_target = false;
    constexpr bool Empty() const { return verb == 0; }
    constexpr bool operator==(const Ask&) const = default;
};
// A pose (L) and the move that leaves it (StandUp / Stand; empty: the pose is a plain clip, nothing to leave).
struct Pose {
    Ask ask{};
    Ask leave{};
    constexpr bool operator==(const Pose&) const = default;
};
inline constexpr std::size_t kMaxPoses = 5;

// A move's length (design-forms-native-463 P2 (4)): an ability plays for its kind's frame count, then the locomotion
// Link's speed wants is asked. The counts are CHOICES, not game values: the old attack_ms / a_ms / r_ms of each row
// (before 5274b3734) at 60 frames a second (900 ms -> 54, 1000 -> 60, 1200 -> 72, 1500 -> 90, 1800 -> 108, 800 -> 48,
// 0 for a button the kind had no move on). design-form-actions-all P1 (DESIGN QUESTION 02:39, ruled ACCEPT): kept
// unchanged until design-form-move's runner ends moves without them; Y, X and ZR play attack_frames, A a_frames, R and
// L r_frames, and a 0 count plays attack_frames (CountFor: no new numbers).
struct Kind {
    std::string_view enemy;
    std::string_view actor;
    Age age = Age::any;
    std::int32_t walk = 1;         // the stick under Driver::kRunStick (design-form-move P1 (3); a hop kind: its hop)
    std::int32_t run = 0;          // the stick from Driver::kRunStick (0: `walk` at every stick length)
    Ask attack{};                  // Y or B: the main attack
    Ask attack2{};                 // X: the second swing
    Ask special{};                 // ZR
    Ask jump{};                    // A (a hide kind: unused, A is the hide pair)
    // fix-owner8-form-attacks (owner 12-09: "All jumps/ jump attacks should be mapped to the jump button. jump takes
    // priority if a form has both. just set the jump attack to smth else."): A while no lock-on target holds the slot
    // `jump` needs. The plain Jump of the Stalfos, the Wolfos, the Dinolfos and the Lizalfos is class T (appendix T2 c:
    // EnemyCommon.common.CalcAngledPosBehindTarget reads the Target slot actor): asked blind it never left the slot's
    // Wait (owner 12-09 game 1: "verb 13 command none (rest clips only), 288 frames ... clips: Wait"). So A asks the
    // plain Jump only with ZL on a target, else this: the kind's own jump with no target (StepJump 31, a hop to the
    // place), or, on the Stalfos which has none, its jump attack (JumpAttack:Chance, also its ZR).
    Ask jump_free{};
    // The hide pair (a burrower): A sinks (`sink`) and, sunk, rises (`rise`), the stick and every other button doing
    // nothing while sunk (the Stalchild's Disappear/Appear). 0: not a burrower.
    std::int32_t sink = 0;
    std::int32_t rise = 0;
    Ask evade{};                   // R, stick at rest (or back with no evade_back)
    Ask evade_back{};              // R + stick back
    Ask evade_left{};              // R + stick left
    Ask evade_right{};             // R + stick right
    Ask evade_fwd{};               // R + stick forward
    std::array<Pose, kMaxPoses> poses{};  // L, one per tap in order (empty ones end the list)
    bool places = true;            // the moves are asked with a place (false: no place, P1's Stalchild):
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
    std::uint64_t attack_frames = 0;  // Y, X, ZR's move plays this many frames (a CHOICE, above)
    std::uint64_t a_frames = 0;       // A's move (a hide kind: its sink and its rise each)
    std::uint64_t r_frames = 0;       // R's and L's move
    // design-form-move P1 (3) C3: the kind's move is one whole hop (Tektite: plain Run = its Jump module, one hop per
    // ask, design fact 19), so the stick asks `walk` as an ability (once, ended by the animation) and never per frame.
    bool hop = false;
    // owner8 form control P1 (design-owner8-form-control-2 (a1)): the kind's own move turns it (Big Octo's circle), so
    // the stick never heads its controller; it still stops at rest. Hop kinds (`hop`) are never headed either.
    bool head_off = false;
    // The most the head is turned off the body's facing in a frame, degrees (CoopFormDrive::Step); 0 = the default
    // CoopFormDrive::kTurnDegPerFrame (no kind's own in-range angle is read yet).
    float turn_deg = 0.0f;
    // The kind's action root has an InterruptDrown (157) move. Its InterruptSeqParam's IsDrownWhenInWater has the
    // game ask that move of a body in water deeper than DrownWaterDepth (1.6 m for most enemies). Of the 20 rows only
    // the Stalchild's root has the move; on the others (the Moblin, Wolfos, Stalfos, Dinolfos, Freezard, Iron
    // Knuckles, Lizalfos) the ask sat in the slot with nothing to play and the game refused every Walk under it, so
    // the form stood still in a stream. OnRequest answers that ask as a stray when false (LeftToGame).
    bool drowns = false;
    constexpr bool Hides() const { return sink != 0; }
    constexpr std::size_t PoseCount() const {
        std::size_t n = 0;
        while (n < poses.size() && !poses[n].ask.Empty()) {
            ++n;
        }
        return n;
    }
};

// The rows (tools/puppet_pack/enemy_forms.py KINDS, the same asks: tests/test_enemy_forms.py). Row 0 is the default
// kind (P1's Stalchild, unchanged); the others are made only once a kind is chosen (CoopEnemyFormsGame::ChooseKind).
// The asks: coord reports/design-form-actions-all-appendix.md T1, one row each, in its column order.
inline constexpr std::array<Kind, 20> kKinds{{
    // design-form-move P1 (3) R1: run 0 (its AS has no Run clip, design-form-kinds-a R1).
    {.enemy = "Enemy_Stalchild", .actor = "CoopForm_Stalchild", .age = Age::child, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .sink = 96, .rise = 95,
     .places = false, .reach_m = 2.0f, .camera_radius_m = 2.3f, .appear = 95,
     .attack_frames = 54, .a_frames = 72, .r_frames = 0, .drowns = true},
    {.enemy = "Enemy_Moblin", .actor = "CoopForm_Moblin", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 116}, .special = {.verb = 118},
     .poses = {{{.ask = {.verb = 72}}}},
     .places = true, .reach_m = 4.0f, .camera_radius_m = 3.8f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    {.enemy = "Enemy_Stalfos", .actor = "CoopForm_Stalfos", .age = Age::any, .walk = 4, .run = 0,
     .attack = {.verb = 112}, .attack2 = {.verb = 180, .root_only = true},
     .special = {.verb = 114, .variant = "Chance", .root_only = true}, .jump = {.verb = 13, .needs_target = true},
     .jump_free = {.verb = 114, .variant = "Chance", .root_only = true},
     .evade = {.verb = 9}, .evade_left = {.verb = 8, .variant = "Left"}, .evade_right = {.verb = 8, .variant = "Right"},
     .poses = {{{.ask = {.verb = 80}}, {.ask = {.verb = 78, .variant = "Appear"}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.5f, .appear = 95,
     .attack_frames = 72, .a_frames = 72, .r_frames = 48},
    {.enemy = "Enemy_Wolfos", .actor = "CoopForm_Wolfos", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 112}, .special = {.verb = 13, .variant = "ToBehind", .needs_target = true},
     .jump = {.verb = 13, .needs_target = true}, .jump_free = {.verb = 31},
     .evade = {.verb = 9}, .evade_back = {.verb = 10}, .evade_fwd = {.verb = 31},
     .poses = {{{.ask = {.verb = 80}}, {.ask = {.verb = 73, .root_only = true}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.0f, .appear = 95,
     .attack_frames = 60, .a_frames = 72, .r_frames = 54},
    // P4 (forms-kinds-p4). (Move times: the game's own, P2.) Camera radius from each
    // Enemy_<X>_Dictionary EnemyDictionaryParam CharacterBoundingRadius.
    // The Dinolfos: Y is its plain swing (as its sibling the Lizalfos), ZR its charge (T1 slot rule).
    {.enemy = "Enemy_Dinolfos", .actor = "CoopForm_Dinolfos", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 112, .root_only = true}, .attack2 = {.verb = 112, .variant = "Fast", .root_only = true},
     .special = {.verb = 116}, .jump = {.verb = 13, .needs_target = true},
     .jump_free = {.verb = 31, .root_only = true},
     .evade = {.verb = 9}, .evade_left = {.verb = 8, .variant = "Left"}, .evade_right = {.verb = 8, .variant = "Right"},
     .evade_fwd = {.verb = 31, .root_only = true},
     .poses = {{{.ask = {.verb = 78}}, {.ask = {.verb = 72}}, {.ask = {.verb = 89, .root_only = true}}}},
     .places = true, .reach_m = 4.0f, .camera_radius_m = 2.0f, .appear = 95,
     .attack_frames = 90, .a_frames = 72, .r_frames = 48},
    {.enemy = "Enemy_IronKnuckle_Black", .actor = "CoopForm_IronKnuckle_Black", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 112}, .attack2 = {.verb = 113, .root_only = true}, .special = {.verb = 118},
     .poses = {{{.ask = {.verb = 189}, .leave = {.verb = 85}}}},
     .places = true, .reach_m = 2.5f, .camera_radius_m = 3.8f, .appear = 0,
     .attack_frames = 108, .a_frames = 108, .r_frames = 0},
    {.enemy = "Enemy_LikeLike", .actor = "CoopForm_LikeLike", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // design-form-move P1 (3) R2: walk = Run 4, run 0 (its Walk is a wander, not steered; design-form-kinds-a R2).
    // fix-owner8-form-attacks: its attack is its leap (appendix T1), its only jump attack and no jump: on A too.
    {.enemy = "Enemy_TorchSlug", .actor = "CoopForm_TorchSlug", .age = Age::any, .walk = 4, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 102}, .jump = {.verb = 112},
     .poses = {{{.ask = {.verb = 51}}}},
     .places = true, .reach_m = 1.5f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 60, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_ReDead", .actor = "CoopForm_ReDead", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 1, .variant = "Paralysis"},
     .poses = {{{.ask = {.verb = 12}}, {.ask = {.verb = 189}, .leave = {.verb = 190}}, {.ask = {.verb = 215}}}},
     .places = true, .reach_m = 1.5f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_Gibdo", .actor = "CoopForm_Gibdo", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 1, .variant = "Paralysis"},
     .poses = {{{.ask = {.verb = 12}}, {.ask = {.verb = 189}, .leave = {.verb = 190}}, {.ask = {.verb = 215}}}},
     .places = true, .reach_m = 1.5f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // P5 (forms-kinds-p5). (Move times: the game's own, P2.) Camera radius as P4.
    {.enemy = "Enemy_IronKnuckle_Silver", .actor = "CoopForm_IronKnuckle_Silver", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 112}, .attack2 = {.verb = 113, .root_only = true}, .special = {.verb = 118},
     .poses = {{{.ask = {.verb = 189}, .leave = {.verb = 85}}}},
     .places = true, .reach_m = 2.5f, .camera_radius_m = 2.8f, .appear = 0,
     .attack_frames = 108, .a_frames = 108, .r_frames = 0},
    {.enemy = "Enemy_IronKnuckle_White", .actor = "CoopForm_IronKnuckle_White", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 112}, .attack2 = {.verb = 113, .root_only = true}, .special = {.verb = 118},
     .poses = {{{.ask = {.verb = 189}, .leave = {.verb = 85}}}},
     .places = true, .reach_m = 2.5f, .camera_radius_m = 3.5f, .appear = 0,
     .attack_frames = 108, .a_frames = 108, .r_frames = 0},
    {.enemy = "Enemy_Wolfos_White", .actor = "CoopForm_Wolfos_White", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 112}, .special = {.verb = 13, .variant = "ToBehind", .needs_target = true},
     .jump = {.verb = 13, .needs_target = true}, .jump_free = {.verb = 31},
     .evade = {.verb = 9}, .evade_back = {.verb = 10}, .evade_fwd = {.verb = 31},
     .poses = {{{.ask = {.verb = 80}}, {.ask = {.verb = 73, .root_only = true}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.2f, .appear = 95,
     .attack_frames = 60, .a_frames = 72, .r_frames = 54},
    {.enemy = "Enemy_Dodongo", .actor = "CoopForm_Dodongo", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .attack2 = {.verb = 117},
     .poses = {{{.ask = {.verb = 51}}, {.ask = {.verb = 39}}}},
     .places = true, .reach_m = 3.0f, .camera_radius_m = 2.2f, .appear = 0,
     .attack_frames = 108, .a_frames = 90, .r_frames = 0},
    // A burrower: A sinks (Dive) and, sunk, rises (Appear), as P1's Stalchild; Y / B is asked with a place.
    {.enemy = "Enemy_BabyDodongo", .actor = "CoopForm_BabyDodongo", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .sink = 93, .rise = 95,
     .poses = {{{.ask = {.verb = 39}}}},
     .places = true, .reach_m = 1.5f, .camera_radius_m = 1.4f, .appear = 95,
     .attack_frames = 60, .a_frames = 72, .r_frames = 0},
    // P6 (forms-kinds-p6). (Move times: the game's own, P2.) Camera radius as P4.
    // Freezard: no Walk asked, the stick runs; A sinks (Disappear) and, sunk, rises (Appear); Y / B is the breath.
    {.enemy = "Enemy_Freezard", .actor = "CoopForm_Freezard", .age = Age::any, .walk = 4, .run = 0,
     .attack = {.verb = 112}, .sink = 96, .rise = 95,
     .poses = {{{.ask = {.verb = 179}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.6f, .appear = 95,
     .attack_frames = 90, .a_frames = 72, .r_frames = 0},
    {.enemy = "Enemy_MiddleBoss_Lizalfos", .actor = "CoopForm_MiddleBoss_Lizalfos", .age = Age::any, .walk = 1,
     .run = 4, .attack = {.verb = 112}, .attack2 = {.verb = 112, .variant = "Fast"},
     .special = {.verb = 13, .variant = "Bend", .needs_target = true}, .jump = {.verb = 13, .needs_target = true},
     .jump_free = {.verb = 31, .root_only = true}, .evade_fwd = {.verb = 31, .root_only = true},
     .poses = {{{.ask = {.verb = 80}}, {.ask = {.verb = 78, .root_only = true}}, {.ask = {.verb = 48}},
                {.ask = {.verb = 89}}, {.ask = {.verb = 72}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.3f, .appear = 0,
     .attack_frames = 72, .a_frames = 72, .r_frames = 0},
    // Tektites: their commands are not what their names say (appendix T2 a): Walk runs its JumpAttack module (the hop
    // that hits: Y / B), Jump its first big jump (A). design-form-move P1 (3) C3: walk = Run 4 (plain Run = one hop,
    // fact 19), run 0, `hop`: the stick asks the hop as an ability.
    {.enemy = "Enemy_Tektite_Blue", .actor = "CoopForm_Tektite_Blue", .age = Age::any, .walk = 4, .run = 0,
     .attack = {.verb = 1}, .jump = {.verb = 13},
     .poses = {{{.ask = {.verb = 51}}}},
     .places = true, .reach_m = 3.0f, .camera_radius_m = 1.7f, .appear = 0,
     .attack_frames = 72, .a_frames = 0, .r_frames = 0, .hop = true},
    {.enemy = "Enemy_Tektite_Red", .actor = "CoopForm_Tektite_Red", .age = Age::any, .walk = 4, .run = 0,
     .attack = {.verb = 1}, .jump = {.verb = 13},
     .poses = {{{.ask = {.verb = 51}}}},
     .places = true, .reach_m = 3.0f, .camera_radius_m = 1.75f, .appear = 0,
     .attack_frames = 72, .a_frames = 0, .r_frames = 0, .hop = true},
    // P7 (forms-kinds-p7). (Move times: the game's own, P2.) Camera radius as P4.
    // Big Octo: no Run asked, the stick walks; Y / B spins (SpinAttack), A jumps.
    {.enemy = "Enemy_MiddleBoss_BigOcto", .actor = "CoopForm_MiddleBoss_BigOcto", .age = Age::any, .walk = 1,
     .run = 0, .attack = {.verb = 117}, .special = {.verb = 23, .needs_target = true}, .jump = {.verb = 13},
     .poses = {{{.ask = {.verb = 21}}}},
     .places = true, .reach_m = 4.0f, .camera_radius_m = 5.5f, .appear = 0,
     .attack_frames = 108, .a_frames = 90, .r_frames = 0, .head_off = true},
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
