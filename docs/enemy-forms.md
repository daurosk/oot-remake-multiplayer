# Enemy forms: play as the enemies you beat

Status: ON again for 0.13.2 (owner 2026-12-03: "throw in everything you have built for 0.14.0 including playable
enemies"). Out of 0.13.0 and 0.13.1 (forms-off-0131, owner 2026-12-01). The redo (full control, no enemy AI, the native swap screen,
icons) is in: the CMake option `COOP_ENEMY_FORMS_BUILT` (lichii/hook/core.cmake, hookshot/CMakeLists.txt) now defaults
to ON, so `CoopEnemyForms::kBuilt` is `true` and the kit's pack is made with `--enemy-forms`. Forms are off until the player turns
them on: Mods > Enemy forms (**experimental**, off by default; in co-op the host's switch is everyone's, no restart; after leaving, your own again) turns them on; `LICHII_COOP_ENEMY_FORMS` `0` / `1` overrides it for test runs.

## The goal

A player can turn into any kind of enemy they have killed, with that enemy's own moves, animations and abilities,
and back into Link. The choice is a strip like the game's R item choice, opened by holding another button, with a
picture of each enemy. In co-op the others see the real enemy, moving and attacking exactly as on the owner's game.

Owner's decisions (2026-11-29): normal enemies first, then mini-bosses, bosses last; while in a form you have Link's
hearts; doors, ladders and crawlspaces turn you back into Link. The forms button is the left stick held in (owner
12-04; it was D-pad Down, which the Randomizer now uses to switch boots: design-ootrr-buttons); on the keyboard it is
the left stick press key (Longshot's default: Ctrl).

## What the game gives us (read from the romfs and our merged code)

- **Every enemy's AI is split in two.** A brain (`<Enemy>.brain.root.ainb`) picks a brain verb (the phase: land
  battle, wait, return home). The BSA scheduler (`BSA/SchedulerParam/<Enemy>`) maps each brain verb to an
  action-sequence container (`Enemy_Stalchild_LandBattle`: the fight; `EnemyBase_EventAIAndHidden`: events and
  hiding), whose AI asks for action verbs: the moves of `<Enemy>.action.root.ainb` (Stalchild: `Walk`,
  `WalkWander`, `BasicAttack`, `Appear`, `Disappear`, `Wait`, and the hit reactions `InterruptSmallHit`,
  `InterruptDie`). A brain verb with no container is a normal case (the Stalchild's brain sets Wait and
  ReturnToHome, which have none).
- **The moves are asked through one game function**, `request action verb` main+0xc08f0, which native boss sync
  already wraps (Hookshot patch 0013, wrap 5) and calls for boss copies with the owner's moves
  (`lichii/hook/coop_boss_native.h`). The same call, asked from the pad, moves a form.
- **The game has an enemy compendium**: 113 `Enemy_*_Dictionary` actors, each with a museum pose and framing
  (`EnemyDictionaryParam`: `ASName`, `CharacterBoundingRadius`, `CharacterBoundingSphereOfs`, ...) and a
  `PictureBookParam` (`ActorNameShort`, `LocationShort`, `ValidItemShort`), shown by the `EnemyInfo_00` layout.
  It has **no 2D pictures of enemies** (`UI/Tex/Icon`: items, armour, weapons only), so the strip's pictures are
  drawn by the puppet pack from each enemy's own model, framed as the museum frames it (phase 2).
- **The item choice** is `UIShortCutScreen` (docs/game-ui.md, list `N_SlideList_00`); the form strip uses its layout.

## The plan: the real enemy body, Link kept as the anchor

1. **The form actor** (`tools/puppet_pack/enemy_forms.py`, `build.py --enemy-forms`, on by default: the kit's pack passes it):
   `CoopForm_<Enemy>` is the enemy's own pack with its ActorParam merged and: its scheduler is the enemy's whole
   one (row 342 rc17f: every brain verb keeps its own container, so the form's own first verb never runs without the
   container the game gives it; it must hold the fight, `Enemy_Stalchild_LandBattle`, brain verb LandBattle: the game's BrainVerb enum number 12 at run time, 860217336 only in the bgyml files); the fight's AI names the node our moves are asked with, and none of its own moves ever runs;
   the player's affiliation (enemies take it for a foe, its attacks hit enemies); no `ActorGameDataSetting` (never
   in the save) and no `DropRef`. No AI file of ours (issue 198: actors with an AI root we made were refused).
2. **The driver** (module): each frame, the pad to one action request through main+0xc08f0, the request the
   game's own action sequences build (`CoopBossNative::RequestFromAction`): stick to `Walk` toward a place ahead,
   B to `BasicAttack`, A to `Disappear` / `Appear`.
3. **The anchor**: the real Link stays in the world, hidden and without a body, put on the form's place each frame
   by the physics-aware setter (main+0x4c6580). He keeps the hearts, items, save, camera ("the player") and the
   scene's loading. A hit on the form goes to Link's hearts through the game's own hit path (the hit replay).
4. **Back to Link**: the form button, Link's death, the form's own death, a door, a ladder or ivy, a crawlspace, a
   loading zone, a talk, an event, deep water, a void out. The form is deleted through the game's delete request
   and Link shown at its place.

## Phases (each ends with an rc check by the owner)

| Phase | What | Owner sees |
|---|---|---|
| 1 | The Stalchild playable alone, behind a switch | as child in Hyrule Field at night: become a Stalchild, walk, swing, sink and rise, kill a Stalchild, lose Link's hearts when hit, a loading zone makes you Link again |
| 2 | The strip (game's item-choice look, pictures from the enemies' models), unlocks = kinds you killed (per save, the game's own kill record), 2-3 more ground enemies | the strip with Link and the enemies you killed, each with its picture and name |
| 3 | Co-op: the others see the real enemy (the owner's moves asked again on their copy, as boss copies), its shots and effects, kill credit to the killer; older games see Link | two games: one player is a Moblin, the other sees the Moblin swing with the same animation |
| 4 | More families: flying, water, turrets, wall walkers; then mini-bosses | each new one in the strip |

## The game's numbers the form uses (read from the game's main and romfs, P1 step 2)

- **Action verbs are one enum for every actor** (282 verbs). Their names, in enum order, are a run of strings in the
  game's main (decompressed main, file offset 0x3eea566: `None`, `Walk`, `WalkBackwards`, ...). Checked against every
  verb our merged code already proved in a game: Walk 1, Land 32, Fall 33, Wait 40, Swim 84, BasicAttack 112,
  InterruptSmallHit 134, InterruptDie 141, Crawl 234. The Stalchild's: Walk 1, Run 4, Turn 22, Wait 40, Appear 95,
  Disappear 96, BasicAttack 112 (its own fight AI asks 1, 40, 96 and 112). (An actor's own action root lists its
  commands in another order: the Stalchild's starts BasicAttack, Appear, Disappear; that order is not the verb.)
- **What A would do** (the player work's do action, `kWorkDoAction`) is the attention ActionType enum, whose names
  follow in the same main: Talk 1, OpenDoor 4, OpenShutter 5, Crawl 14 (issue 337's proven value), OpenForEvent 20,
  TalkOnRide 29, Climb 30, Open 33. While Link is carried under the form, A pressed at any of these sends the player back to Link (the prompt alone does not: design-forms-control-452 P2).
- **Hold the left stick in** (0.5 s) to open the forms menu (design-ootrr-buttons, owner 12-04: "holding the left
  stick down"). The D-pad stays the game's and the Randomizer's (D-pad Up held: next mask or Lens; D-pad Down held:
  other boots): no D-pad button is ours unless the forms menu is open. The game itself reads the left stick press only
  in events (hold it to hide the text box); there it is the game's as it comes. Armed (free play, a form to take or one
  on), the press is kept from the game from its first read until let go. A tap does nothing. Holding the right stick in
  too (the Randomizer's Spawn enemies chord) never opens the menu. On the keyboard: the key bound to the left stick
  press (Longshot's default Ctrl; with Longshot's Sprint row on, the pad's stick press is Sprint and only that key
  opens it). Without the swap strip (P1, no native banner) the same hold turns into the form and back.
  The strip shows while the stick stays held in, as the game's own R item choice (row 467, owner 12-04: "like how it
  works with equipment swap"): the right stick (the free thumb), the left stick or D-pad Left/Right move the cursor
  (held: repeats after 400 ms, then every 150 ms); letting go takes the slot under the cursor (no move = no change as
  plain Link). In a form the menu opens on Link: hold, then let go or A = back to Link. A also takes, B closes. While it
  is open A, B, the D-pad and both sticks reach neither Link, the form nor the camera.
- The pure part (switch, numbers, hold, pad-to-move, back-to-Link rules) is `lichii/hook/coop_enemy_forms.h`, tested
  in `tests/lichii/enemy_forms_test.cpp`. Forms are OFF by default (Mods > Enemy forms
  turns them on, `hookshot/src/coop_forms_switch.*`); a pack without the form actor keeps plain Link. The module finds the form actors in the
  `coop_puppet.json` of each mod folder where the game reads the pack (`lichii/hook/coop_pack_dir.h`: Longshot 4
  `<profile>/mods`, Longshot v3 `mods/contents/<title id>`); 0.14.0-rc1 looked in the v3 folder on Longshot 4 too, so
  the menu never opened.

## How it runs (P1 step 2b, `lichii/hook/coop_enemy_forms_game.h`)

Off by default: Mods > Enemy forms (off by default; in co-op the host's switch is everyone's, no restart; after leaving, your own again) turns them on; `LICHII_COOP_ENEMY_FORMS` `0` / `1` overrides it for test runs. The kit's pack is always made with `--enemy-forms` (kit-paths.ps1 `Get-KitPackArgs`, the Linux
kit's build.sh, the emulator's puppet-pack.ps1), so turning them on needs no new pack. Solo and in a session
alike (nothing needs Host or Join).

- **The left stick held in** (the pad hook, after down but not out; without the strip): held 0.5 s turns into the
  chosen kind and back. An armed press is kept from the game until let go. A menu, an event, adult Link: the press is
  only the game's. The D-pad is never ours here.
- **The form** is made by the copy director (`SetForms`, key bit 59) as the game's own actor of the pack's
  `CoopForm_Stalchild`, at Link's place; the director deletes it when the player is back to Link.
- **Its moves**: its fight brain verb (`Enemy_Stalchild_LandBattle`) is set (again each second until a node is known)
  and the brain verb wrap refuses the form's own brain changing it (its brain would go to Wait or ReturnToHome, which
  have no container); the action verb wrap learns the node from the fight AI's first ask (as a boss copy's own last
  ask) and answers every one of its own asks as taken, never run (falls, landings, hit reactions and death still
  run). Before 0.13.0 rc3 the event container was the one set: its only AI
  (`EnemyCommon.Brain.EventAIAndHidden.module.ainb`) asks no move, so no node came and every form went back to Link
  after 4 s + 3 s. The pad's moves (stick: Walk/Run toward 2 m ahead on the
  camera's ground, the stick's sides from the drawn frame's camera as the bridge's `move`; B or Y: BasicAttack;
  A: Disappear/Appear) go through the game's request action verb with that node.
- **Link**: hidden (his body by the bit the game's own AI setter ExecuteModelSetVisible changes, actor+0x4ac 0x800000
  (main+0x2737e50), with his shown bit; his gear pieces as Equipment Hidden does; on leave only the bits we cleared
  are set again; the word changed with an atomic set/clear as the game's ldset/ldclr), his own actor takes no hit (the
  game's own no-hit state on his sensor bodies, as its invincibility after a hit sets it: our own requester bit in the
  actor's no-hit map and main+0x158d40; only our bit cleared on leave), so a hit reaches his hearts only through the
  form's loss; his layers and contacts are kept (loading zones, doors and water still see him; he can still push), his
  pad kept from him (only the pause
  buttons and the camera stick), and put on the form's place each frame by the physics-aware setter, so the camera,
  loading zones and his do action follow the form.
- **Back to Link** (Link shown again where the form was): the hold again, a loading zone, an event, Link's death, a
  A at a door/ladder/crawlspace/talk prompt under Link, the form gone, and every missing part: no form actor in the pack, the
  create not done in 4 s, no node from its AI within 3 s more. Each is one `coop: enemy form:` log line.
- **Link's hearts** (owner): the form's own Life takes the game's hits (its reactions play); each frame what it lost is
  taken off Link (in a session as the game's own hit on Link, `HurtOurLink`, so down but not out and PvP see it; solo
  his life word is written and the HUD refreshed) and the form's life is put back (first raised to 1000, the kept
  value its base). The form never dies of its own life: Link at 0 ends it and the game's death (or a down) runs.
- Not built: taking Link's body off (no setter of the game's is cited yet; the two may push each other: the owner's
  rc check).

## The kinds (P2, `lichii/hook/coop_enemy_forms_kinds.h`, `tools/puppet_pack/enemy_forms.py` KINDS)

One row per kind, the same in both files (a test checks them against each other). Every move is one the enemy's own
AI asks (verb numbers from the game's action verb enum, see above), sent with a place ahead of the form, where the
enemy's AI puts its foe (each ask node's `TargetPos`): along the stick, else the last walk's way, else the camera's
forward.

| Kind (form actor) | Who | Stick | B / Y | A | R | Verbs its own AI asks (romfs) |
|---|---|---|---|---|---|---|
| Stalchild (`CoopForm_Stalchild`) | child | Walk, Run | BasicAttack | Disappear / Appear (sink, rise) | - | 1, 40, 95, 96, 112 |
| Moblin (`CoopForm_Moblin`) | both | Walk | RushAttack | DodgeAttack | - | 1, 22, 40, 72, 116, 118 |
| Stalfos (`CoopForm_Stalfos`) | both | Run | BasicAttack | Jump | BackStep | 3, 4, 8, 9, 13, 22, 40, 78, 80, 95, 112 |
| Wolfos (`CoopForm_Wolfos`) | both | Walk, Run | BasicAttack | Jump | BackFlip | 1, 4, 9, 10, 13, 22, 31, 40, 80, 95, 112, ... |

### The jump button and the status effects (owner 12-09, fix-owner8-form-attacks)

Owner: "All jumps/ jump attacks should be mapped to the jump button. jump takes priority if a form has both. just set
the jump attack to smth else." A is every form's jump. The plain Jump of the Stalfos, both Wolfos, the Dinolfos and the
Lizalfos needs a target (its AI module works out a place behind the target actor), so A asks it only while ZL holds a
target; without one A asks the kind's own jump that needs none:

| Kind | A, no target | A, ZL on a target | the jump attack (not on A) |
|---|---|---|---|
| Stalfos | JumpAttack:Chance (its only jump without a target) | Jump | ZR JumpAttack:Chance |
| Wolfos, White Wolfos | StepJump (also R + forward) | Jump | ZR Jump:ToBehind (target) |
| Dinolfos, Lizalfos | StepJump (also R + forward) | Jump | Lizalfos: ZR Jump:Bend (target) |
| Tektite blue, red | Jump (its first big jump) | Jump | B / Y (the hop that hits) |
| Big Octo | Jump | Jump | - |
| Torch Slug | BasicAttack (its leap, also B / Y) | BasicAttack | - |

Stalchild, Baby Dodongo and Freezard keep A as their sink / rise; the other kinds have no jump.

A formed player's attacks put the enemy's own status on the player they hit (PvP on, the victim's Foe copy), as the
enemy's AttackParam element says: the White Wolfos' claws and the Freezard's breath FREEZE (the Player's own
`Frozen`, 65 frames, out of it by `BreakFrozen`), the Torch Slug's attacks and the Dodongo's breath BURN (`Combust`,
65 frames), the ReDead / Gibdo scream PARALYSES (`SleepParalysis`, 210 frames, no heart lost; within 5.5 m, 45
degrees of its facing, one floor). Each is held as the Deku Nut's stun is (`coop_pvp_stun.h` Reaction): a hit ends
it early, as in the game. Dodongo and Baby Dodongo bites (Bomb) and every other attack only take hearts.

The Stalchild stays exactly as P1 shipped it: its Run is kept although none of its AI asks Run
(`enemy_forms.P1_KEPT`, checked against its action root only). The Moblin with club is not a kind: its AI asks only Wait, Search and BasicAttack, so nothing it asks moves it.

Every kind is held in the same fight brain verb (LandBattle: the game's BrainVerb enum number 12, which the hook sets;
860217336 is its murmur3, as the SchedulerParam bgyml files name it, and never a brain verb at run time: forcing it
crashed every form, rc17f/rc17j). The pack makes a kind only when the player's own romfs shows it can be driven
(`enemy_forms.check_form`):
- its own brain root (BSAParam BrainAinPath) handles LandBattle: every SelectorBSABrainVerbUpdater of it has a case 12
  (`ainb.brain_verb_cases`; any other verb takes the selector's OTHER child, an Alert node a release game never builds);
- every move (and Wait) is asked by the enemy's own AI (`asked_verbs`: the ActionVerb parameters of its AI files, in
  its pack or in the newest `Pack/AI.Global.Product.<n>.pack.zs`, and its containers' own verbs);
- its action root (BSAParam `ActionSlotMainAin`) has a plain command for each;
- its LandBattle container has an AI with an `ExecuteBSAInvokeActionVerbWithArgs` node.

A kind that fails is left out of the pack, so the hook never makes it. Row 0 (the Stalchild) is the kind made until a
kind is chosen (`CoopEnemyFormsGame::ChooseKind`, for the swap strip). A chosen kind for both ages arms the forms button
for adult Link too. The museum's framing radius per kind (`camera_radius_m`) sizes the form camera (row 458,
`lichii/hook/coop_form_camera.h`): in the gameplay view hook (`hos_coop_view`, patch 0019) the game's own eye and target
are stretched, target raised by h and eye pushed back by k along the game's own line (k = radius / 2 m, 1 to 2.6;
h = 0.35 per metre over 2 m, up to 1.2 m), gliding over 0.4 s on swap in and out. Link-sized kinds (2 m and under) and
Link keep the game's camera exactly; near a wall (the game's own eye under 3.5 m from the target) less is added, none
at 1.5 m; an event or cutscene gives the game's camera back at once. Each form logs one `form camera:` line (its
factors and the game's own distance). Leave rules are the same for every kind.

## The kill gate (P2, `lichii/hook/coop_enemy_forms_unlock.h`)

- A form is offered only for a kind killed enough times on this save: its own number (design-form-unlock-counts,
  `lichii/hook/coop_form_thresholds.inc`, written from the romfs by `tools/puppet_pack/form_thresholds.py`): how
  common the kind is in the game's placement files sets it, from Stalchild 50 (made all night in Hyrule Field) and
  Blue Tektite 30 down to Iron Knuckle and Big Octo 3 (rule: endless maker 50 | supply >= 60: 30 | 30-59: 20 |
  20-29: 12 | 12-19: 8 | 6-11: 5 | 3-5: 4 | 1-2: 3; a kind whose every placement is the game's `NoRespawn` needs at
  most its supply). The record is the game's own, for its enemy book: the saved
  Int `DefeatedEnemyNum.<actor>` (GameDataList: 134 of them; the BoolExp `HaveDefeatedEnemy_<actor>` is "that Int
  > 0"). Another save has its own kills, a new save has none, solo too.
- Which counter an enemy raises is in its own EnemyCommonParam (`DefeatedNumGameDataHash`, with
  `IsIncrementDefeatedNumOnDeath`), reached through its ActorParam's `GameParameterTableRef`. Variants name their base
  kind's (Enemy_Stalchild_Big -> Enemy_Stalchild, Enemy_Stalfos_ForChild -> Enemy_Stalfos, Enemy_Keese_Truth ->
  Enemy_Keese). `tools/puppet_pack/defeat_counters.py` writes that table from the romfs
  (`coop_enemy_defeat_counters.inc`, 126 actors).
- The game raises the counter in its death procedure: main+0x2de8210 calls 0xf06de0, which sets the component's bit
  0x800 when the death's param bool +0x99 is 1; 0x94ba80 then reads the param's +0x157 (IsIncrementDefeatedNumOnDeath)
  and +0xf0 (the hash) and adds 1 through main+0x1100a00. No step checks who killed the enemy, so a kill made while
  in a form counts as the player's with no help of ours.
- Until a kind's counter reaches its number it cannot be taken: the menu (hold the left stick in) still lists it after
  the unlocked kinds with its count ("Stalchild  0/50"; kinds not killed yet last), so a save with nothing killed
  opens the menu on Link and shows what to beat; a pick of such a slot does nothing, and a start is refused
  (`not now: not enough kills of this kind on this save yet`). With no form in the menu at all (no count read, or
  the pack has none) the left stick press stays the game's.
  Counters are read every 500 ms; the log says `unlocked kinds (kills/needed on this save): Enemy_Wolfos 8/8, ...`
  on each change. With every form open (the default) the load's `form unlock notice: baseline` line also lists where
  each kind not yet earned stands (`would unlock at: Enemy_Wolfos 2/8, ...`).
- A kill that lands in another game (an enemy that game owns, killed by our hit) raises that game's counter, not
  ours: that game sends KILL_CREDIT (forms-sync-342) and `CoopEnemyFormsUnlock::Credit` sets it 0 -> 1 here through
  the Int's queued set, only while it is 0 (a copy's own death here already counts; a credit twice writes once). That
  is the only save change of ours. Credits still waiting when the save leaves (title, load) are dropped.
- With the forms off (Mods > Enemy forms, or `LICHII_COOP_ENEMY_FORMS=0`) nothing is read or written.
- Every form open (first forms build, owner 2026-12-04): with the forms on, every kind is offered from the start, no
  kill needed, and nothing is written to the save (the log says `unlocked kinds (all forms open, no kill needed; ...)`).
  `LICHII_COOP_FORMS_ALL=0` (or `off`) keeps the kill gate above (its tests). With the forms off nothing changes.
- Owner kits, every form unlocked in the save itself: `tools/autotest/forms_unlock_saves.py ROOT [ROOT ...]` (games
  closed) raises each kind's counter in every `slot_NN/progress.sav` under ROOT to its kind's number (never lowers
  one; a second run changes nothing) after a copy to `ROOT/forms-unlock-backup/<time>/`. ROOT is a Longshot 4 kit
  home (`profile*/saves/save*/...`) or a Longshot 3 game (`user/save/...`); `--check` only reports.

## Co-op: the others see the enemy (P3, `lichii/hook/coop_form_copies.h`, `coop_form_copies_game.h`)

- **Our form, sent.** While our form is live and driven, our game sends `PLAYER_FORM` (on, the Session's epoch, the
  enemy kind, the scene) on each change, every 5 s and after a player joins, and `FORM_MOVES`: every move our form's
  game took (the request action verb answered taken), the newest 8 of the epoch, at each new one and 5 times a
  second (docs/protocol.md "Enemy forms"). Back to Link: `PLAYER_FORM` off, once. Solo or forms off: nothing sent.
  Our place in `PLAYER_SAMPLE` is the form's own place while it is live, never our hidden Link's (he stands 0.35 m
  ahead of the form, and while ZL is held up to 2.5 m ahead for the lock-on): the others put our form's copy on that
  place every frame, so a ZL press no longer throws the copy forward (fix-form-target-player-0142).
- **Z-target a player in a form.** While ZL is held and nothing is locked yet, our hidden Link stands outside the
  form's body (its radius + 0.25 m, at most 2.5 m) along its facing, because the lock-on looks from him. A player
  closer than that in front of the form would be behind him, so when a player our lock-on can take (PvP on, their
  copy up, in our scene) stands ahead of the form inside that distance, he stands half-way to the nearest one
  instead, as he does on a live lock. The hold's `anchor lock: zl` line says which player was offered.
- **Their form, shown.** Every other game makes the pack's `CoopFormCopy_<X>` (made beside each form by
  `build.py --enemy-forms`: the form's own files without `SensorHitRef`, so it neither gives nor takes a hit: the
  form's game already landed each hit, and hits on the form are its own game's) at that player's sampled place,
  through the copy director (`SetFormCopies`, key bit 58), while their latest `PLAYER_FORM` is on, heard in the last
  12 s, in our own scene, and our pack has that copy. The copy is held in its fight brain verb (as our own form)
  until its own AI asks a move, which names the node; then each of their moves after its newest is asked once, in
  order, through the game's request action verb with that node (as boss copies). A copy that starts or missed more
  than 8 starts from the newest move. Its own AI's other asks are answered as taken; the world's (fall, land, its hit
  reactions, death) stay the game's. It pushes nobody: every rigid body of it gets layer mask 0 through the
  game's own layer-mask setter (main+0x15b3a0, as the game's ExecutePhysicsChangeRigidBodyEnableLayerMask... node),
  so with no world contact of its own it is put on their sampled place every frame by the game's setter.
- **Kills.** An enemy one game owns, killed by another player's hit (their `DAMAGE` takes it from above 0 to 0), dies
  in the owner's game, so only that game's kill record goes up: it sends `KILL_CREDIT` (the enemy's name) and the
  killer's game raises its own record for that kind (CoopEnemyFormsUnlock::Credit, 0 -> 1 only), once per enemy.
- **Their Link copy** is hidden (parked, as a downed player's) only while their copy is live, so nobody is ever shown
  as nothing. A copy not made within 4 s is given up for that form (said in the log): their Link copy stays.
- **Older games** know neither type and keep showing that player's Link copy, at the form's place (the form's game
  carries its Link there). A game whose pack has no copy does the same.
- Only kinds whose copy is in the pack's forms list (and that the hook knows) are ever shown as a copy.

## Sounds (design-form-sound, `lichii/hook/coop_link_sound.h` "Form sounds")
- The form's sounds come from the body itself: its own action, AS node and clip start them through the game's sound link system, on our screen from the form body and on the others' from its copy (same actor and sound user), so they are in step with the animation each player sees. No wire message, no sound table of ours.
- While our Link is inside, his own sounds and effects are answered by the emit wrap (not played, not sent); the low-health beep, heart and Lens sounds stay. Back to Link: his sounds return at once.
- A move that is cut short or frozen loses the sounds after that point: that is a move / attack fix, never a started sound.

## UNKNOWNs (phase 1 settles each and cites it)

- That a form with no fight container stands still until asked, and walks and attacks when asked.
- The game's own way to hide Link and take his body away while kept alive (candidates: the AI node
  `ExecutePhysicsSetCharacterMoveStateFree`, our spectate code's model switch).
- Whether a form far from its home is deleted (`SweepOutRef`, `GameLifeCondition`).
- Whether the form camera's wall rule (1.5 m / 2 m) keeps the eye out of walls in tight rooms (row 458 phase 1: from
  the owner's play and the logged distances); whether a kill by a form counts as the Player's for rewards checked by killer
  (Gold Skulltula tokens, Big Poes: their own AI checks the attacker; the kill counter does not, above).
- Which item or action the game gives the d-pad's bottom slot (`N_Down_00`); every press reaches it at once, so a hold
  that turns the player also does that once at its start.
- That the fight AI asks a move with no foe in sight (its node is learnt at its first ask; none within 7 s: back to Link
  with `the form's AI named no node`).
- P3: that the enemy's own attack moves run on an actor without `SensorHitRef` (the copy) with no fault (the puppets
  have none, but run no enemy attack); and that the copy's fight AI asks a move, as our own form's (it names the node).

## Moves end when the game says (design-forms-control-452 P2)
- A move the pad asks (attack, A, R) plays until the game moves the form's main action slot on: its verb is seen in
  the slot, then another (Wait, a hit reaction, Fall). Nothing is asked meanwhile, so a slow frame rate never cuts a
  move. A move never seen ending is over after 120 game frames. A press made in the last 20 frames of a move plays
  right after it; a hit reaction plays whole. Each end is one `form move: verb V played F frames, ended by ...` line.
- A held walk is asked again every 6 frames (or at once on a turn), its place 2 m plus a second at the form's own
  speed ahead, so it never stops and goes.
