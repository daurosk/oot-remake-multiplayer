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
// - Not a kind: the Moblin with club (Enemy_Moblin_Club): its AI asks only 40, 73, 112, no Walk or Run (a turret
//   since design-form-kinds-families-0143 phase 4: its stick turns it, below).
// P4 (forms-kinds-p4, the dump romfs read 2026-11-30; each passes check_form, with this many ask nodes in its fight
// AI): the moves its own AI asks that its action root has as a plain command (reports/forms-kinds-342-p4-tools
// p4-scan.txt); the rows map only a walk, an attack and at most two more of them.
// - Dinolfos (11): Walk, Run, Jump, BackStep, RushAttack (also Strafe, SideStep, Turn, Appear, Uproar ...).
// - Iron Knuckle (black, 8): Walk, Run, BasicAttack, DodgeAttack (also Sit, StandUp, Turn).
// - Like Like (3): Walk, BasicAttack (also Flee). Torch Slug (2): Walk, Run, BasicAttack (also Flee, Summon, Turn).
// - ReDead, Gibdo (15 each): Walk, BasicAttack (also Crouch, Sit, Stand, Tired, TurnAround; no Run asked).
// - Not kinds (yet): Lizalfos (Enemy_Lizalfos has no Enemy_Lizalfos_Name label in ActorMsg/Enemy.msbt and no
//   museum entry, so the strip has no game name for it); Tektite (no attack verb), Bubble/Peahat (see the families
//   below), Octorok/Deku Baba/Freezard/Amos/Scrub/Skulltula (no Walk or Run asked), Leever (no attack), Beamos (no BSA).
// P5 (forms-kinds-p5, the dump romfs read 2026-11-30, the same scan): 93 Dive, 117 SpinAttack (verbnames.json).
// - Iron Knuckle silver, white (8 each): the black one's moves. White Wolfos (19): the Wolfos' moves.
// - Dodongo (13): Walk, BasicAttack, SpinAttack (also Discover, Eat, Turn; no Run asked).
// - Baby Dodongo (8): Walk, BasicAttack, Dive, Appear (also Eat, Turn).
// - Not kinds (P5): Big Leever (asks Run, RushAttack, Disappear, Appear, but none of its AI asks Wait, the move
//   the driver asks when the stick is let go: check_form fails), Stalfos_Weak (the game names it "Stalfos" and it
//   asks the Stalfos' moves: a second Stalfos slot), Stalfos_ForChild and Stalchild_Big (no _Name label; their
//   kills count as Stalfos / Stalchild), Biri and Poe (floaters: design-form-kinds-families phase 2), Floormaster and Gohma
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
//   Meg and the other Poes, Bubbles (design-form-kinds-families-0143 phases 2, 7; Keese and Guay are phase 1's rows
//   below), Stinger (water), the bosses.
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
//   let go), Dark Link (no attack asked: its swings come from mirroring Link, no AI asks them), Flare Dancer (its
//   attacks are the second actor _FireBody's: phase 6 of design-forms-missing-kinds-0152 below), Poe Meg (no Walk
//   or Run asked), the water ones (Stinger: Walk, BasicAttack, Wait: a water form puts Link in deep water, design-form-
//   kinds-families-0143 phase 5, N6). Biri (no Wait asked),
//   Peahat (no attack), Shell Blade (Swim only), Octorok/Skulltula/Amos/Deku Baba (no Walk or Run asked).
//   (These lists are history: design-form-kinds-families-0143 phases 1-7 made most of them rows by its later rules
//   (root_only, turrets, shots, guesses); each phase's note below says which, and why the rest stay out.)
// design-form-kinds-families-0143 phase 1 (coord reports/design-form-kinds-families-0143.md + appendix A; the dump
// romfs read 2026-12-13): the flyers Keese, Fire Keese, Ice Keese, Guay. Their own AI asks Walk 1, BasicAttack 112 and
// Wait 40; their Walk module flies them (ExecutePhysicsSetForwardDirY; the Keese's also SetMoveUpDir) and Wait hovers,
// so nothing of ours sets a height: the stick's place is asked at the body's own height (Driver::Lead), and the carried
// Link is in the game's Free move state at the body's place (coop_form_anchor.h), so a flyer needs no rule of its own
// (the old "Link held in the air" reason no longer holds). Not mapped: Land 32 (a world verb), Fly 7, the Fire
// Keese's Metamorphose 201 (none of the kept AI asks it: left to the game), Guay's Disappear 96 (its module deletes
// the actor: enemy_forms.py FORM_FATAL_NODES). Camera radius: each Enemy_<X>_Dictionary (Keese x3 1.3, Guay 1.5).
// design-form-kinds-families-0143 phase 2 (appendix B; the dump romfs read 2026-12-13): the floaters Blue, White and
// Red Bubble, Poe, Biri. Walk 1 is asked by each one's AI and its module keeps the body at its own height
// (ExecuteFloatingMovement, ExecuteFloatingUpAndDown, ExecuteEnemyBiriMove). Asked (asked_verbs): Bubble Blue / White
// 1, 40, 112, 169 (Dash:Patrol); Red 1, 40, 114, 169 (no BasicAttack asked); Poe 1, 40, 100, 112; Biri 1, 13, 112,
// Wait only in its root (REST_ROOT_ONLY). Their reactions (InterruptAbyssFall 156,
// InterruptSpecialAction01 47, ...) are all in kInterruptVerbs already (check_form names none unknown). Not mapped:
// Vanish 101 (Bubbles and Poe: the Poe's reaches OneShotDeathRequestDeath), Fly 7, Appear 95 (asked by the Bubbles'
// and Biri's AI: the Appear ask of new rows is design-form-swap-effect's). Camera radius: each Enemy_<X>_Dictionary
// (Bubble Blue / White 1.4, Red 1.5 and Biri 1.4 through $parent, Poe 1.8). Bari was left out here (it splits into Biris
// on death, an ActorHolder of its own); design-forms-missing-kinds-0152 phase 3 below has it, without the holder.
// design-form-kinds-families-0143 phase 3 (appendix C; the dump romfs read 2026-12-13): the ground kinds the old rules
// left out, reached by root_only moves (design F3: in the action root, asked by none of the kind's AI). Asked
// (asked_verbs): Floormaster Walk 1, Run 4, Wait 40, Hide 92, Appear 95; Gohma Larva Walk 1, Wait 40; Armos Wait 40,
// Rest 262, GetUp 90. Root only: Floormaster RushAttack 116, Gohma Larva BasicAttack 112 (its leap,
// ExecuteJumpToTarget), Armos BattleRun 203 (its hop, ExecuteAmosJumpAction) and BasicAttack 112. The Armos' Rest
// (the statue, OneShotBSAChangeForm) is its L pose, left by its GetUp. Floormaster has NO hide pair: its Hide reaches
// OneShotDeathRequestDeath (its divide into small hands; enemy_forms.py FORM_FATAL_NODES refuses it). Leever and Big
// Leever are left out: check_form refuses them (no EnemyAttack body sensor: their ControllerSet has only Tgt and
// Chemical sensors), and their Disappear ends the actor (OneShotActorSleepThis). Camera radius: each
// Enemy_<X>_Dictionary (Floormaster 1.9, Gohma Larva 1.7, Armos 2.0).
// design-form-kinds-families-0143 phase 4 (appendix D; the dump romfs read 2026-12-16): the shooters and turrets.
// Asked (asked_verbs): Octorok 112, 92, 40, 90, 38; Moblin with club 112, 73, 40; Green Bubble 1, 112, 169, 40; Deku
// Baba 22, 112, 93, 40. Root only: the Octorok's and the club's Turn 22 (their stick: a turret never walks, design Q3).
// Shots (Shooter, enemy_forms.py FORM_SHOTS, R3): Octorok_Bullet (AttackAll: kept), Enemy_MoblinClub_ShockWave and
// Bubble_Green_Bullet_Aura (EnemyAttack -> PlayerAttack). Peahat is left out: check_form refuses it (no EnemyAttack
// body sensor, as the Leevers); Skull Kid stays a candidate (no Walk asked). Camera radius: each Enemy_<X>_Dictionary
// (Octorok 2.1, club 3.6, Green Bubble 1.4, Deku Baba 2.0).
// design-form-kinds-families-0143 phase 5 (appendix E; the dump romfs read 2026-12-16): the water kinds. Asked: Stinger
// Walk 1, BasicAttack 112, Dive 93, JumpOut 91, WaterJump 168, Wait 40; Shell Blade Swim 84, BasicAttack 112, Wait 40.
// Both pass check_form; no mapped move reaches a node that ends the actor (R2). Not read (N6): either made on land and
// its carried Link under water; built by the guess rule (owner 12-08), each logs kWaterGuess once per form. The
// Stinger's A is its hide pair Dive / JumpOut (both asked). Camera radius: Enemy_<X>_Dictionary (Stinger 1.5, Shell
// Blade 1.9).
// design-form-kinds-families-0143 phase 6 (appendix F; the dump romfs read 2026-12-16): the wall and thread kinds.
// Asked: Skullwalltula BasicAttack 112, Flee 11, LockOnWait 65, Struggle 183, Wait 40; Skulltula BasicAttack 112,
// GetOff 28, LockOnWait 65, StandUp 85, Wait 40. Neither asks a walk: as turrets (design Q3) the stick asks the
// root's Turn 22 (root only), L its LockOnWait. Both pass check_form. Not read (N5): their attack and turn modules
// (ExecuteSkullwalltulaAttackMove, QuerySkullwalltulaFrontWallCheck) work on a body made at Link's feet, off its wall
// or thread; built by the guess rule, each logs kWallGuess once per form. Camera radius: Enemy_<X>_Dictionary
// (Skullwalltula 1.3, Skulltula 2.2).
// design-form-kinds-families-0143 phase 7 (appendix G; the dump romfs read 2026-12-16): the mini-bosses. Dark Link
// asks Walk 1, Dash 169, Rolling 99, LockOnMove 66, Wait 40, Hide 92, Appear 95; its swings are root only (no AI asks
// them: it mirrors Link): BasicAttack 112, Charge 67, JumpAttack 114, SideStep 8, BackFlip 10. Its sword and shield
// come with its own EquipmentUser (kept by the form). Poe Meg asks BasicAttack, Appear, Disappear, Provoke 80, Cower
// 89, Wait; Walk is root only. Her Disappear is not mapped: it splits her into MegDummy copies (her ActorHolder),
// which would exist on the owner's game only. Amy, Beth, Joelle ask Walk, BasicAttack, Transform 100, Wait: the Poe's
// row. All pass check_form. Not read: that a root-only swing or walk plays when asked (phase 7's read; the game code
// is not on this PC); built by the guess rule, Dark Link and Meg log kRootGuess once per form. Camera radius:
// Enemy_<X>_Dictionary (Dark Link 1.5, Meg 1.5, Amy 1.4, Beth 1.5, Joelle 1.5).
// design-forms-missing-kinds-0152 phase 2 (the 1.1.1 romfs read 2026-12-22): Sharp and Flat ask Walk 1, BasicAttack 112,
// Transform 100, Wait 40: the Poe's row; Vanish 101 is never mapped (OneShotDeathRequestDeath). Camera radius: each
// Enemy_<X>_Dictionary (Sharp 2.2, Flat 2.3).
// - Not kinds: Big Poe (its ControllerSet has only a Tgt sensor and it has no Shooter: its BasicAttack can hurt nobody)
//   and the field Poe, Enemy_Poe_Hyrule (only a Tgt sensor too; its one attack is Strafe 3, which shoots
//   PoeHyrule_Bullet_FireBall: that shot's body meets ground, objects and players only, so a form's would never hit an
//   enemy). check_form refuses both ("no EnemyAttack sensor").
// design-forms-missing-kinds-0152 phase 3 (the 1.1.1 romfs and main read 2026-12-22): the Big Green Bubble asks Walk 1,
// Dash 169, Tired 215, Wait 40; its BasicAttack 112, RushAttack 116 and JumpAttack 114 are root only (kRootGuess); its one
// attack body is a sensor (no shot, unlike the Green Bubble). The Bari asks Walk 1, BasicAttack 112, Disappear 96,
// Appear 95, Shout 207, Wait 40; its Disappear only shuts its hurt sensor, so it is a hide pair. Its Shout is a pose: it
// moves the attack sensors to layer 18, NoHit, while it plays (OneShotSensorHitRequestChangeAtLayer), so it hurts nobody.
// Its split into three Biris is dropped (enemy_forms.py FORM_DROP_HOLDER). Camera radius: each Enemy_<X>_Dictionary (Big
// Green Bubble 2.2, Bari 2.1).
// - Not a kind: the Skull Kid. It has no attack body, only its shot SkullKid_Bullet, and by the code read a form's shot
//   would not hurt an enemy (not seen in a game): OneShotShooterShoot (main+0x29408a0) hands the shot its LayerSensor
//   input, which its AI leaves at 8, EnemyAttack; the shot keeps it (main+0x2eb2ca8, main+0x3036fd8) and the hit setup
//   takes any layer but 18 over the pack's own (main+0x8d32a8, main+0x8d33c0); EnemyReceipt's mask (42487489) has no bit
//   8. Not read to the end: two shot states take the shooter's side instead (main+0x303aa00, a player's is 7), and whether
//   this bullet uses one. (Its Run has no clip in its AS: a row of it would only walk.)
// design-forms-missing-kinds-0152 phase 4 (the 1.1.1 romfs and main read 2026-12-22): Dead Hand's AI asks BasicAttack 112,
// StandUp 85, Wait 40 (also Dive, Flee, Hide, Turn, Appear); its Walk 1 and Walk:Crouch are root only (kRootGuess). Its bite's
// body is a sensor (AtkHead). Never mapped: Appear 95, whose module writes the save (OneShotSetGameDataBool). Only that
// command reaches the write, and an ask on a form that is not ours never runs (OnRequest), so the pack takes the row
// (enemy_forms.py R-reach). So no hide pair: it would not come back up without Appear. Its hands (ActorHolder) are dropped.
// Asked with no ZL target its bite and crouch are safe by the code: QueryIsBadConditionTargetActor (main+0x2a2a860) and
// QueryTargetGetTargetPosActor (main+0x2af1aa0) answer an empty slot without reading it, and
// QueryEnemyCheckEnableAttackFromPerceptionData (main+0x29ec8b0) tests the dropped perception receiver for null.
// - Not a kind: the Mad Scrub. It has no attack body, only its shot ScrubDeku_DekuNut, shot as the Skull Kid's is
//   (OneShotShooterShoot's LayerSensor input left at 8, EnemyAttack; the nut's own sensor is EnemyAttack too): the same
//   reading, the same open point. If a form's shot is seen to hurt an enemy, both can join.
// design-forms-missing-kinds-0152 phase 5 (the 1.1.1 romfs and main read 2026-12-22; nothing seen in a game): no row.
// - Not a kind: Leever, Big Leever. Their touch does hurt (an entity attack: SensorHitParam IsUseAlwaysEntityAt), but their
//   Run works on sand only: its module asks QueryPhysicsIsMaterialContactToSphere (main+0x2abb860: does the body touch
//   ground that is not Sand), and then it plays Repel with no speed. Off sand a form would bounce in place, and they have
//   no walk clip to use instead. Their Disappear ends the actor (OneShotActorSleepThis).
// - Not a kind (open): Peahat. It has real attack bodies (Head, Kick, Tail), but on layer AttackAll, not EnemyAttack: a form
//   needs a rule that takes those (enemy_forms.py attack_plan), and its Foe and Villain too. Not read: what a plain Wait 40
//   does to it in the air (EnemyCommon.action.wait.module has no nodes). Its larvae are a shot: the Skull Kid's point.
// design-forms-missing-kinds-0152 phase 6 (the 1.1.1 romfs and main read 2026-12-22; nothing seen in a game): no row.
// - Not a kind: Flare Dancer. It is two actors. The core has no attack body and no entity attack, so it can hurt nothing
//   (check_form refuses it). All its attacks are the fire body's (Enemy_MiddleBoss_FlareDancer_FireBody: a body on
//   EnemyAttack, an entity attack, two fireballs), which has no action root: it is moved by its own AI. The core's
//   RideFireBody_Run does hand it the place we ask, but its run goes round a centre: QueryFlareDancerFireBodyCalcCircle-
//   MoveDir (main+0x29fade0) heads for centre + radius at an angle that grows every frame, and uses our place only once,
//   for a first radius. The centre (MoveCenterPos) is set once, when the core gets on. So the stick could not steer it.
//   Its fireballs also leave as the Skull Kid's shot does (LayerSensor 8, EnemyAttack).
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
    // Dodongo, Freezard; design-form-swap-effect-0143 phase 3, fact 11: Torch Slug, Gibdo, Lizalfos, whose action roots
    // have the Appear command their own AI asks, checked at pack time by tools/puppet_pack/enemy_forms.py's rows);
    // 0: nothing asked first.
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
    // design-form-kinds-families-0143 phase 1: a flyer (its own module keeps it off the ground). Log only: the caller's
    // "form air:" line (N1's check); nothing is driven by it.
    bool air = false;
    // design-form-kinds-families-0143 phases 4-7 (guess rule, owner 12-08): the row rests on a game fact not read
    // (design N4-N6, phase 7): the caller logs this once per form ("form <family> guess: ..., confirmed by <line>,
    // overturned by <line>"); empty: nothing guessed. Log only.
    std::string_view guess{};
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
// design-form-kinds-families-0143 phase 4 (N4, not read: the generated main is not on this PC): a shooter's attack
// asked with no target actor (ZL free: the place ahead only) still shoots (OneShotShooterShoot), and its Shooter makes
// the shot the pack names (CoopFormShot_<X>). Confirmed by "form move: slot B verb 112 asked and taken" with the shot seen leaving
// the body; overturned by the move ending with no shot (then: needs_target on the attack, a row change).
inline constexpr std::string_view kShotGuess =
    "form shot guess: verb 112 asked blind shoots the pack's CoopFormShot (N4); confirmed by 'form move: slot B verb "
    "112 asked and taken' with a shot seen, overturned by no shot (then the attack needs a ZL target)";

// design-form-kinds-families-0143 phase 5 (N6, not read): a water kind made on land (at Link's feet) still moves by its
// own Walk / Swim. Confirmed by "form loco:" lines with a body speed above 0; overturned by "form loco: STALLED" or a
// body speed of 0 (then: the kind is made only in water, design-form-world-parity's rule, a row change).
inline constexpr std::string_view kWaterGuess =
    "form water guess: a water kind made on land moves by its own Walk / Swim (N6); confirmed by 'form loco:' with "
    "body speed above 0, overturned by 'form loco: STALLED' or speed 0 (then it is made only in water)";

// design-form-kinds-families-0143 phase 6 (N5, not read): a wall / thread body made on the ground (at Link's feet) still
// turns and bites. Confirmed by "form move: slot B verb 112 asked and taken" and the bite seen; overturned by the ask
// refused or the body falling or stalling (then: not kinds, said here, design phase 6's fallback).
inline constexpr std::string_view kWallGuess =
    "form wall guess: a wall / thread body made on the ground turns and bites (N5); confirmed by 'form move: slot B "
    "verb 112 asked and taken' with a bite seen, overturned by it refused or the body falling (then not kinds)";

// design-form-kinds-families-0143 phase 7 (not read): a root-only move no AI of the kind asks (Dark Link's swings, Poe
// Meg's Walk) plays when we ask it. Confirmed by "form move: slot B verb 112 asked and taken" with the swing seen;
// overturned by it refused or ending at once (then: the row is out, design phase 7's fallback).
inline constexpr std::string_view kRootGuess =
    "form root guess: a root-only move no AI asks plays when asked (phase 7); confirmed by 'form move: slot B verb "
    "112 asked and taken' with the swing seen, overturned by it refused or ending at once (then the row is out)";

inline constexpr std::array<Kind, 50> kKinds{{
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
     .places = true, .reach_m = 1.5f, .camera_radius_m = 1.4f, .appear = 95,
     .attack_frames = 60, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_ReDead", .actor = "CoopForm_ReDead", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 1, .variant = "Paralysis"},
     .poses = {{{.ask = {.verb = 12}}, {.ask = {.verb = 189}, .leave = {.verb = 190}}, {.ask = {.verb = 215}}}},
     .places = true, .reach_m = 1.5f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_Gibdo", .actor = "CoopForm_Gibdo", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 1, .variant = "Paralysis"},
     .poses = {{{.ask = {.verb = 12}}, {.ask = {.verb = 189}, .leave = {.verb = 190}}, {.ask = {.verb = 215}}}},
     .places = true, .reach_m = 1.5f, .camera_radius_m = 2.0f, .appear = 95,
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
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.3f, .appear = 95,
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
    // design-form-kinds-families-0143 phase 1: the flyers (appendix A). The stick asks Walk (its module flies it), Y / B
    // the swoop (BasicAttack, asked with a place); no A, X, ZR, R or L (Guay's PreparatoryOperation01 only if the owner
    // asks for it). Move times: the game's own, 90 frames when unread (a CHOICE, as the rows above).
    {.enemy = "Enemy_Keese", .actor = "CoopForm_Keese", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.3f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .air = true},
    {.enemy = "Enemy_Keese_Fire", .actor = "CoopForm_Keese_Fire", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.3f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .air = true},
    {.enemy = "Enemy_Keese_Ice", .actor = "CoopForm_Keese_Ice", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.3f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .air = true},
    {.enemy = "Enemy_Guay", .actor = "CoopForm_Guay", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .air = true},
    // design-form-kinds-families-0143 phase 2: the floaters (appendix B). The stick asks Walk (its module keeps the
    // body at its own floating height); no A on a Bubble, ZR its Dash:Patrol (the dash that hurts). Not air rows (no
    // "form air:" line: N1 is the flyers' check). Move times: 90 frames when unread (a CHOICE, as the rows above).
    {.enemy = "Enemy_Bubble_Blue", .actor = "CoopForm_Bubble_Blue", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 169, .variant = "Patrol"},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_Bubble_White", .actor = "CoopForm_Bubble_White", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 169, .variant = "Patrol"},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // Red Bubble: JumpAttack 114 is the only attack its AI asks (no BasicAttack asked); also on A (owner 12-09: every
    // jump attack is on the jump button, fix-owner8-form-attacks).
    {.enemy = "Enemy_Bubble_Red", .actor = "CoopForm_Bubble_Red", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 114}, .special = {.verb = 169, .variant = "Patrol"}, .jump = {.verb = 114},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    // Poe: A = Transform 100 (its fade, invincible while faded: ExecutePoeBaseEnableInvincible). Never Vanish 101: its
    // tree reaches OneShotDeathRequestDeath (enemy_forms.py FORM_FATAL_NODES). Its lantern (ActorHolder,
    // Weapon_PoeCantera) is a component the form keeps.
    {.enemy = "Enemy_Poe", .actor = "CoopForm_Poe", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 100},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.8f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    // Biri: none of its AI asks Wait, the rest move: its root has it (enemy_forms.py REST_ROOT_ONLY, R1). A = Jump 13.
    {.enemy = "Enemy_Biri", .actor = "CoopForm_Biri", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 13},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    // design-form-kinds-families-0143 phase 3: the ground kinds the old rules left out (appendix C), each attack a
    // root_only command. No A on any of them (Floormaster's Hide ends the actor). Move times: 90 frames when unread (a
    // CHOICE, as the rows above).
    {.enemy = "Enemy_Floormaster", .actor = "CoopForm_Floormaster", .age = Age::any, .walk = 1, .run = 4,
     .attack = {.verb = 116, .root_only = true},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.9f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    {.enemy = "Enemy_Gohma_Larva", .actor = "CoopForm_Gohma_Larva", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112, .root_only = true},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.7f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // Armos: the stick asks BattleRun 203 (root only; its hop, ExecuteAmosAdvancedMove + ExecuteAmosJumpAction), asked
    // every frame as any walk (a CHOICE: no `hop`, which is the Tektite's one-hop-per-ask Run, design-form-move fact
    // 19; unread for the Armos). L: Rest 262 (the statue), left by GetUp 90 (both asked by its AI).
    {.enemy = "Enemy_Amos", .actor = "CoopForm_Amos", .age = Age::any, .walk = 203, .run = 0,
     .attack = {.verb = 112, .root_only = true},
     .poses = {{{.ask = {.verb = 262}, .leave = {.verb = 90}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0},
    // design-form-kinds-families-0143 phase 4: the shooters and turrets (appendix D). A turret's stick asks its own Turn
    // 22 (it never walks: design Q3; root-only on the Octorok and the Moblin with club, enemy_forms.py KINDS). The
    // Octorok's, the club's and the Green Bubble's attack is a shot their Shooter makes: the pack names the form's own
    // shot (enemy_forms.py FORM_SHOTS, R3), nothing here. Move times: 90 frames when unread (a CHOICE, as above).
    // Octorok: A hides (Hide 92) and, hidden, A rises it (Wait 40: its root has no Appear; appendix D).
    {.enemy = "Enemy_Octorok", .actor = "CoopForm_Octorok", .age = Age::any, .walk = 22, .run = 0,
     .attack = {.verb = 112}, .sink = 92, .rise = 40,
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.1f, .appear = 0,
     .attack_frames = 90, .a_frames = 72, .r_frames = 0, .guess = kShotGuess},
    // Moblin with club: L its Search 73 (asked by its AI); Y / B the club's slam and its shock wave.
    {.enemy = "Enemy_Moblin_Club", .actor = "CoopForm_Moblin_Club", .age = Age::any, .walk = 22, .run = 0,
     .attack = {.verb = 112},
     .poses = {{{.ask = {.verb = 73}}}},
     .places = true, .reach_m = 4.0f, .camera_radius_m = 3.6f, .appear = 0,
     .attack_frames = 108, .a_frames = 0, .r_frames = 0, .guess = kShotGuess},
    // Green Bubble: as the Blue and White ones (Walk, ZR Dash:Patrol); Y / B its aura shot.
    {.enemy = "Enemy_Bubble_Green", .actor = "CoopForm_Bubble_Green", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .special = {.verb = 169, .variant = "Patrol"},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .guess = kShotGuess},
    // Deku Baba: its bite is a body sensor (no shot); A its Dive 93 (asked; ExecuteInvincible).
    {.enemy = "Enemy_Dekubaba", .actor = "CoopForm_Dekubaba", .age = Age::any, .walk = 22, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 93},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.0f, .appear = 0,
     .attack_frames = 90, .a_frames = 72, .r_frames = 0},
    // design-form-kinds-families-0143 phase 5: the water kinds (appendix E; N6 guessed, kWaterGuess). Stinger: Walk, Y
    // BasicAttack, A its hide pair Dive 93 / JumpOut 91. Shell Blade: its stick is its own Swim 84 (asked; no Walk).
    {.enemy = "Enemy_Stinger", .actor = "CoopForm_Stinger", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .sink = 93, .rise = 91,
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 72, .r_frames = 0, .guess = kWaterGuess},
    {.enemy = "Enemy_ShellBlade", .actor = "CoopForm_ShellBlade", .age = Age::any, .walk = 84, .run = 0,
     .attack = {.verb = 112},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.9f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .guess = kWaterGuess},
    // design-form-kinds-families-0143 phase 6: the wall and thread kinds (appendix F; N5 guessed, kWallGuess). Turrets:
    // the stick their root's Turn 22, Y / B BasicAttack, L LockOnWait 65 (asked).
    {.enemy = "Enemy_Skullwalltula", .actor = "CoopForm_Skullwalltula", .age = Age::any, .walk = 22, .run = 0,
     .attack = {.verb = 112},
     .poses = {{{.ask = {.verb = 65}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.3f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .guess = kWallGuess},
    {.enemy = "Enemy_Skulltula", .actor = "CoopForm_Skulltula", .age = Age::any, .walk = 22, .run = 0,
     .attack = {.verb = 112},
     .poses = {{{.ask = {.verb = 65}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.2f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .guess = kWallGuess},
    // design-form-kinds-families-0143 phase 7: the mini-bosses (appendix G). Dark Link: Walk, ZR Dash (asked); Y / B
    // BasicAttack, X Charge, A JumpAttack (every jump attack on A), R BackFlip at rest or back, SideStep:Left / :Right
    // (all root only, kRootGuess), R forward its Rolling (asked).
    {.enemy = "Enemy_MiddleBoss_DarkLink", .actor = "CoopForm_MiddleBoss_DarkLink", .age = Age::any, .walk = 1,
     .run = 0, .attack = {.verb = 112, .root_only = true}, .attack2 = {.verb = 67, .root_only = true},
     .special = {.verb = 169}, .jump = {.verb = 114, .root_only = true},
     .evade = {.verb = 10, .root_only = true}, .evade_left = {.verb = 8, .variant = "Left", .root_only = true},
     .evade_right = {.verb = 8, .variant = "Right", .root_only = true}, .evade_fwd = {.verb = 99},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 60, .guess = kRootGuess},
    // Poe Meg: Walk root only (kRootGuess), Y / B BasicAttack, L Provoke, Cower. No A: her Disappear makes her dummies.
    {.enemy = "Enemy_MiddleBoss_Poe_Meg", .actor = "CoopForm_MiddleBoss_Poe_Meg", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .poses = {{{.ask = {.verb = 80}}, {.ask = {.verb = 89}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 0, .guess = kRootGuess},
    // Amy, Beth, Joelle: the Poe's row (Walk, BasicAttack, A Transform: the fade), all asked.
    {.enemy = "Enemy_Poe_Amy", .actor = "CoopForm_Poe_Amy", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 100},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.4f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    {.enemy = "Enemy_Poe_Beth", .actor = "CoopForm_Poe_Beth", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 100},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    {.enemy = "Enemy_Poe_Joelle", .actor = "CoopForm_Poe_Joelle", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 100},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 1.5f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    // design-forms-missing-kinds-0152 phase 2: Sharp and Flat, the Poe's row (all asked).
    {.enemy = "Enemy_Poe_Sharp", .actor = "CoopForm_Poe_Sharp", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 100},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.2f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    {.enemy = "Enemy_Poe_Flat", .actor = "CoopForm_Poe_Flat", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .jump = {.verb = 100},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.3f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 0},
    // design-forms-missing-kinds-0152 phase 3. Big Green Bubble: Y / B BasicAttack, X RushAttack, A JumpAttack (owner
    // 12-09: every jump attack is on the jump button), ZR its Dash:Patrol, L its Tired. Move times: 90 frames when unread
    // (a CHOICE, as the rows above).
    {.enemy = "Enemy_Bubble_Green_Big", .actor = "CoopForm_Bubble_Green_Big", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112, .root_only = true}, .attack2 = {.verb = 116, .root_only = true},
     .special = {.verb = 169, .variant = "Patrol"}, .jump = {.verb = 114, .root_only = true},
     .poses = {{{.ask = {.verb = 215}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.2f, .appear = 0,
     .attack_frames = 90, .a_frames = 90, .r_frames = 60, .guess = kRootGuess},
    // Bari: A its hide pair Disappear / Appear, L its Shout; made with its Appear (it drops into view).
    {.enemy = "Enemy_Bari", .actor = "CoopForm_Bari", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112}, .sink = 96, .rise = 95,
     .poses = {{{.ask = {.verb = 207}}}},
     .places = true, .reach_m = 2.0f, .camera_radius_m = 2.1f, .appear = 95,
     .attack_frames = 90, .a_frames = 72, .r_frames = 60},
    // design-forms-missing-kinds-0152 phase 4. Dead Hand: Y / B its bite, L Walk:Crouch (its neck comes down as it creeps
    // on), the next L StandUp. No A (its rise writes the save). reach: its bite's AttackAnimMaxDistance 3.8 m
    // (DeadHandParam). r_frames: StandUp lifts the neck 0.013 a frame (AttackBeforeChaseAnimRateSpeed), 77 frames.
    {.enemy = "Enemy_DeadHand", .actor = "CoopForm_DeadHand", .age = Age::any, .walk = 1, .run = 0,
     .attack = {.verb = 112},
     .poses = {{{.ask = {.verb = 1, .variant = "Crouch", .root_only = true}, .leave = {.verb = 85}}}},
     .places = true, .reach_m = 3.8f, .camera_radius_m = 3.2f, .appear = 0,
     .attack_frames = 90, .a_frames = 0, .r_frames = 80, .guess = kRootGuess},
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
