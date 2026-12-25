# Enemy forms: play as the enemies you beat

Status: built into Squadala!, **off by default** and **experimental**. Mods > Enemy forms turns it on (in co-op the
host's switch is everyone's, no restart; after leaving, your own again); `LICHII_COOP_ENEMY_FORMS` `0` / `1` overrides
it for test runs. The CMake option `COOP_ENEMY_FORMS_BUILT` (lichii/hook/core.cmake, hookshot/CMakeLists.txt) is ON by
default, and the kit's pack is made with `--enemy-forms`. Forms first shipped on in 0.13.2 (0.13.0 and 0.13.1 were
made without them). This page describes 0.14.2; what is newer says so.

## The goal

A player can turn into any kind of enemy they have killed, with that enemy's own moves, animations and abilities,
and back into Link. The choice is a strip like the game's R item choice, opened by holding another button, with a
picture of each enemy. In co-op the others see the real enemy, moving and attacking exactly as on the owner's game.

Owner's decisions (2026-11-29): normal enemies first, then mini-bosses, bosses last; while in a form you have Link's
hearts; doors, ladders and crawlspaces turn you back into Link. The forms button is the left stick held in (owner
12-04; it was D-pad Down, which the Randomizer now uses to switch boots: design-ootrr-buttons), or the right stick held
in: **Mods > Enemy forms > Forms button**, each player's own (design-form-buttons-0143; pick Right stick when Longshot's
Sprint row has the pad's left stick press). On the keyboard it is the key of that stick press (Longshot's defaults:
Ctrl for the left, C for the right).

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

1. **The form actor** (`tools/puppet_pack/enemy_forms.py` `build_form`, `build.py --enemy-forms`, which the kit's pack
   passes): `CoopForm_<Enemy>` is the enemy's own pack **with no enemy AI**. Its scheduler has no brain verb, so no
   action-sequence container and none of the enemy's fight, wander or event AI runs, and its brain root is the player's
   own, copied as it is. It keeps the enemy's model, action root and hit reactions, takes the player's affiliation
   (enemies take it for a foe), and has no `ActorGameDataSetting` (never in the save) and no `DropRef`. No AI file of
   ours (issue 198: actors with an AI root we made were refused).
2. **The driver** (module): each frame, the pad to one action request through main+0xc08f0 with no AI node, as the
   game asks one itself (`CoopEnemyFormsGame::kNoNode`). The stick asks the kind's walk or run, the buttons its
   attacks and other moves ([The kinds](#the-kinds-p2-lichiihookcoop_enemy_forms_kindsh-toolspuppet_packenemy_formspy-kinds)).
3. **The anchor**: the real Link stays in the world, hidden, taking no hit, and is put on the form's place each frame
   by the physics-aware setter (main+0x4c6580). He keeps the save, the camera ("the player") and the scene's loading.
   The form carries his hearts while it is on ([Hearts](#hearts)).
4. **Back to Link**: the list is under [Leaving a form](#leaving-a-form). The form is deleted through the game's delete
   request and Link shown at its place. After a loading zone the same enemy is taken again on arrival (below).

## Phases (each ends with an rc check by the owner)

| Phase | What | Owner sees | Shipped |
|---|---|---|---|
| 1 | The Stalchild playable alone, behind a switch | as child in Hyrule Field at night: become a Stalchild, walk, swing, sink and rise, kill a Stalchild, lose hearts when hit, a loading zone makes you Link again | 0.13.2 |
| 2 | The strip (game's item-choice look, pictures from the enemies' models), unlocks = kinds you killed (per save, the game's own kill record), 2-3 more ground enemies | the strip with Link and the enemies you killed, each with its picture and name | 0.13.2 (names only); every form open by default since 0.14.0; each enemy's picture in the swap screen's slots 0.15.0 |
| 3 | Co-op: the others see the real enemy (the owner's moves asked again on their copy, as boss copies), its shots and effects, kill credit to the killer; older games see Link | two games: one player is a Moblin, the other sees the Moblin swing with the same animation | 0.13.2 |
| 4 | More families: flying, water, turrets, wall walkers; then mini-bosses | each new one in the strip | in part: 0.13.2 has 20 kinds, two of them mini-bosses (Lizalfos, Big Octo); 0.15.0 adds the flyers (Keese x3, Guay), the floaters (Bubble x3, Poe, Biri) and Floormaster, Gohma Larva, Armos, the shooters and turrets (Octorok, Moblin with club, Green Bubble, Deku Baba), the water kinds (Stinger, Shell Blade), the wall and thread kinds (Skullwalltula, Skulltula) and the mini-bosses Dark Link, Poe Meg and the Poe sisters Amy, Beth, Joelle |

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
- **Hold the forms button in** (0.5 s) to open the forms menu (design-ootrr-buttons, owner 12-04: "holding the left
  stick down"). The forms button is the left stick press, or the right stick press when **Forms button** says so
  (design-form-buttons-0143); below, "the stick" is the chosen one and "the other stick" the one not chosen. The D-pad stays the game's and the Randomizer's (D-pad Up held: next mask or Lens; D-pad Down held:
  other boots): no D-pad button is ours unless the forms menu is open. The game itself reads the left stick press only
  in events (hold it to hide the text box); there it is the game's as it comes. Armed (free play, a form to take or one
  on), the press is kept from the game from its first read until let go. A tap does nothing, except with the right stick
  chosen: a tap is still the game's Reset Camera (given for 100 ms after the let go; the log says
  `forms button: tap passed` once a start). Holding the other stick in too (the Randomizer's Spawn enemies chord)
  never opens the menu. On the keyboard: the key bound to that stick press (Longshot's defaults Ctrl / C; with
  Longshot's Sprint row on, the pad's left stick press is Sprint: only the key opens it, or pick Right stick). While
  the chat box has text in it the forms button is not watched (its key types); an open empty box changes nothing. Without the swap strip (P1, no native banner) the same hold turns into the form and back.
  The strip is the swap screen (the game's item choice look: the slot row with each enemy's picture, Link's slot a frame
  for now, and the name under the cursor at the bottom). Its old one-line stand-in on the game's banner at the top of
  the screen shows only with a pack that has no swap screen, or while the screen failed to open (0.15.0).
  The strip shows while the stick stays held in, as the game's own R item choice (row 467, owner 12-04: "like how it
  works with equipment swap"): the right stick (the free thumb), the left stick or D-pad Left/Right move the cursor
  (held: repeats after 400 ms, then every 150 ms); letting go takes the slot under the cursor. As plain Link the menu
  opens on the last form used (else the first one), so hold and let go takes that form. In a form it opens on Link:
  hold, then let go or A = back to Link. A also takes, B closes. While it
  is open A, B, the D-pad and both sticks reach neither Link, the form nor the camera.
- The pure part (switch, numbers, hold, pad-to-move, back-to-Link rules) is `lichii/hook/coop_enemy_forms.h`, tested
  in `tests/lichii/enemy_forms_test.cpp`. Forms are OFF by default (Mods > Enemy forms
  turns them on, `hookshot/src/coop_forms_switch.*`); a pack without the form actor keeps plain Link. The module finds the form actors in the
  `coop_puppet.json` of each mod folder where the game reads the pack (`lichii/hook/coop_pack_dir.h`: Longshot 4
  `<profile>/mods`, Longshot v3 `mods/contents/<title id>`); 0.14.0-rc1 looked in the v3 folder on Longshot 4 too, so
  the menu never opened.

## How it runs (P1 step 2b, `lichii/hook/coop_enemy_forms_game.h`)

Off by default: Mods > Enemy forms turns it on (see the status above). The kit's pack is always made with
`--enemy-forms` (kit-paths.ps1 `Get-KitPackArgs`, the Linux kit's build.sh, the emulator's puppet-pack.ps1), so turning
them on needs no new pack. Solo and in a session alike (nothing needs Host or Join).

- **The forms button held in**: the forms menu (above). An armed press is kept from the game until let go. In a menu
  or an event the press is only the game's. The D-pad is never ours while the menu is closed, and in a form all four
  D-pad buttons do nothing (Navi, the ocarina, masks and boots would change or end what the hidden Link does).
- **Beside a downed teammate** (down but not out): the revive button is **B**. Held in a form, the ring fills and the
  form stands still (no move, no attack; the camera, ZL and the pause buttons stay), as a nut's stun holds it; the log
  says `held still: reviving` once a hold. While the revive hold counts the forms button is not watched. With the
  forms menu open there, B closes the menu and does not start the ring.
- **The form** is made by the copy director (`SetForms`, key bit 59) as the game's own actor of the pack's
  `CoopForm_<Enemy>`, at Link's place; the director deletes it when the player is back to Link. From one form straight
  to another, Link stays hidden between the two.
- **When a form does not start**: an event or a menu, Link dead or downed, carried by another player or carrying
  something, held by an enemy's grab, stunned by PvP, Link not in plain play on the ground (next point), a Stalchild as
  adult Link, a pack without that form, a form the Randomizer holds back for this run, or, with the kill gate on, too
  few kills of the kind. A pick refused for one of these says why in one chat line, solo too ("You can't change form
  while you hold something."). Picked while in another form, a refused form leaves the player in the form they are in.
- **Only from the ground** (`LinkStateOf`, Link's main action verb as the game has it now): refused while he rides a
  horse (also by his Rider), climbs, hangs from a ledge or clambers, is in a crawlspace, swims or dives, is in the air or
  sliding, or is in the middle of an action (the hookshot, an aim, the Ocarina, the fishing rod, a pushed block, a door,
  an item). He goes on with what he was doing. Shielding, locking on, rolling and the sword are ground play. Any verb not
  in the table starts as before. Not asked from one form to another, nor for a Heroes vs Villains possession. The log
  names it: `not now: swimming (link verb 84, state S)`.
- **Its moves**: the form has no AI, so the pad's moves are asked with no AI node on the main action slot. The form's
  own other asks are answered as taken and never run; falls, landings, hit reactions and death still run. The left
  stick walks the enemy (Walk; Run from a stick length of 0.75 on the kinds that have both, left again under 0.60;
  nothing under 0.25), asked every frame toward a place 4 m ahead on the camera's ground, so the enemy turns, moves and
  animates itself. A kind with only a run runs at any stick length, and a Tektite makes one hop per ask. The buttons
  are in the table below.
- **A move plays to its end**: an attack or other move is over when the form's animation says so (back on a rest clip,
  or the game's own "finished"), never before 12 game frames. If the animation does not say, the kind's own frame count
  ends it (48 to 108), four times that while its clip is still playing. A press made in the last 20 frames plays right
  after it. A hit reaction from a player's hit takes 30 frames. Nothing else is asked meanwhile. A hit reaction the
  game asks itself, or a bounce off a guard, is over when the game says it finished, or when nothing has run it for
  10 frames; the form then walks and attacks again. A freeze, a stun or a knock-down ends only when the game says so.
- **Aim**: an attack or a jump goes at the lock-on target, else where the stick points, else where the form faces.
  While ZL is held in a form with nothing locked, a player in reach (PvP on) goes before the stick (newer than 0.14.3).

### Link

- His body is hidden (the bit the game's own AI setter ExecuteModelSetVisible changes, actor+0x4ac 0x800000
  (main+0x2737e50), with his shown bit; his gear pieces as Equipment Hidden does), and on leave only the bits we
  cleared are set again. His bodies take no hit (the game's own no-hit state, as its invincibility after a hit sets
  it, main+0x158d40), so hits land on the form. His bodies are off the form's collision layers and he is in the Free
  move state, so he and the form do not push each other. The form presses floor switches as Link does.
- He is put on the form's whole transform each frame, so the camera, loading zones and his do action follow the form.
  He stands 0.35 m ahead of the form (along the aim while an attack plays: the enemy's attacks turn to him).
- While a form is on, Link gets only the pause buttons (+, -), the camera stick and ZL.
- **ZL** (lock-on): while it is held and nothing is locked, Link stands outside the form's body (the kind's radius
  + 0.25 m, at most 2.5 m), because the lock-on looks from him (since 0.14.1). The press reaches the game only once
  he has stood out there 2 frames (at most 150 ms after it), so the game's own lock-on sees a filled target list on the
  press; letting go of ZL reaches it at once (newer than 0.14.2). The hold's `anchor lock: zl` line says when the game
  got ZL, Link's target list then, what the game locked (cursor, Navi, whose body) and the nearest enemy.
  An enemy closer than that distance in front of the form would be behind him, so on the press (until the game gets
  ZL) the nearest enemy ahead inside it is offered as a player is: he stands half-way to it (newer than 0.14.2; the
  line says `enemy <name> ... Link half-way to it`). Doors, loading zones and areas see Link by his Player-layer sensor,
  which takes no hit the whole time he is hidden, also while he stands out; the line's `area sensors no-hit <set>/<all>`
  checks it on the frames he stood out.
  A swap with ZL held keeps a lock the game already holds (newer than 0.15.0 rc 3): turning from Link into a form, or
  from one form into another, while ZL stays down and something is locked no longer lets go of ZL for the lead-in, so
  the lock, Navi's mark and the camera stay on that target (`swap with ZL held: the game's lock-on kept` in the log).
  With nothing locked (or a lock on our own body) the swap is a new press for the new form, as before.
- **Navi** follows the form (her wait place is taken from the form's root, not the hidden Link's). Her wait place's
  mode and facing still come from the hidden Link, so newer than 0.14.3 a form that runs over 2 m/s records 90 frames
  in a row (at most 2 a form, 6 a session; `navi chop:` lines, ten frames a line) and ends with one verdict line
  naming what moved unevenly: her mode, her facing, her target, or her own step. A fix is turned on for that form kind
  only for a cause its burst showed: her mode held at the one she has by the form standing still, the form's own
  facing, or the form's own root at her call; each override is the game's own Navi manager word and is put back when
  the form ends, swaps or Link is shown again. Without a form nothing is read or written.

### Hearts

- The form carries **the player's own hearts**: on its first frames it takes Link's life and max into its own Life
  (since 0.14.0). The game's hits, flinches and death run on the form. If Link's life cannot be read, the form keeps the
  enemy's own life.
- The heart row shows the form's hearts where Hookshot can hand them to the game's gauge; elsewhere it keeps Link's.
- A form that ends alive gives Link his life moved by what the form lost or gained (at least 1 quarter).
- A form whose life runs out plays its death, then Link loses his whole life, as from any killing hit (down but not
  out, or the game's own death).
- In co-op the others' HUD shows the form's life and max (`PLAYER_LIFE`, `lichii/hook/coop_hud.cpp`).

### Leaving a form

Link is shown again where the form was. Each end is one `coop: enemy form: back to Link: <why>, link verb N, state S` log
line (the hidden Link's main verb and his controller's move state: 0 ground, 2 Free, which is ours under a form).

Nothing waits for ground: from there the game's own judgment takes him, the same for every end:

| Where the form ends | What the game does with Link |
|---|---|
| Ground | He stands (Wait) |
| Deep water | He swims; with the Iron Boots on he sinks |
| In the air | He falls and lands, with the game's fall damage |
| Over a pit | He falls into the game's own void respawn (which place it picks after a form is not checked yet) |
| A steep slope | He slides |

- The forms menu (Link), or the hold itself where there is no menu to show.
- **A** at a door, a ladder or ivy, a crawlspace, a talk or an opening (a prompt alone never ends the form).
- An event or a cutscene; a loading zone or any other scene change.
- Link's life at 0, or Link downed; the form's own life running out.
- Forms turned off.
- The form actor gone, or not made within 4 s.

- **Kept over a loading zone** (design-form-keep-over-load-0143, Phase 1): a form ended by a scene change (or by its
  actor going, a void out or an event, when a load follows within 2 s) is owed again: the old Link stays hidden, the
  arriving Link is hidden from the frame he is found, and 10 frames after the start rules allow it the same kind is
  started as a press would start it (a new form, at Link's place). Link is shown again if nothing is live 3 s after he
  was found, or at once when an event, a menu or another wait (he swims, climbs, rides) comes first (the kind stays
  owed); a drop to the ground on arrival keeps him hidden. One try: a refused or failed start leaves plain Link. Never owed after the button, a pick, death, downed, the form's death, the switch off or
  a Heroes vs Villains possession; dropped at the title, after 60 s with no reading, on any forms input (the button,
  the strip, a pick), and when the new place refuses the kind (age, kills, the randomizer's held pack, with its chat
  line). Log lines: `form end facts`, `owed again`, `taken again`, `not taken again`, `after act`, `keep guess`.
- **Back after an event** (Phase 2): an event or cutscene that ended the form is played by Link (never hidden); 20
  frames after it ends (chained events: once, after the last) the same kind is started as a press would start it. A
  load during the event (a loading zone's walk) makes it the loading-zone case above. Every event, long or short.
- **Back after Link's own act** (Phase 3): after A at a door, a ladder or ivy, a crawlspace or a talk, Link does it;
  once he is on the ground with another prompt (or none) for 20 frames, the same kind is started again. A door into
  another scene is the loading-zone case. Not over within 30 s (text boxes and the door's own scene not counted):
  dropped. `LICHII_COOP_FORM_KEEP_ACTS=0` turns this off (doors then stay Link's until the player picks again).

## The kinds (P2, `lichii/hook/coop_enemy_forms_kinds.h`, `tools/puppet_pack/enemy_forms.py` KINDS)

50 kinds, one row each, the same in both files (a test checks them against each other). Each button asks one command of
the enemy's own action root (most are ones its own AI asks; a few are only in the action root). Moves are asked with a
place ahead of the form, or at the lock-on target, where the enemy's AI puts its foe (each ask node's `TargetPos`); the
Stalchild's take none.

Stick: the left stick. B/Y: the main attack. X: a second attack. A: jump, or sink and rise. R: a hop, by where the stick
points. ZR: special. L: a pose, one per tap in order. "-": the button does nothing. "Status": what its attacks do to a
player in PvP besides taking hearts.

| Kind (form actor `CoopForm_...`) | Who | Stick | B / Y | X | A | R | ZR | L | Status |
|---|---|---|---|---|---|---|---|---|---|
| Stalchild (`Stalchild`) | child | Walk | BasicAttack | - | Disappear / Appear (sink, rise) | - | - | - | - |
| Moblin (`Moblin`) | both | Walk | RushAttack | - | - | - | DodgeAttack | LookAround | - |
| Stalfos (`Stalfos`) | both | Run | BasicAttack | ConsecutiveAttack | JumpAttack:Chance; on a ZL target Jump | at rest or back BackStep; left, right SideStep | JumpAttack:Chance | Provoke, Uproar:Appear | - |
| Wolfos (`Wolfos`) | both | Walk, Run | BasicAttack | - | StepJump; on a ZL target Jump | at rest BackStep; back BackFlip; forward StepJump | Jump:ToBehind (ZL target) | Provoke, Search | - |
| Dinolfos (`Dinolfos`) | both | Walk, Run | BasicAttack | BasicAttack:Fast | StepJump; on a ZL target Jump | at rest or back BackStep; left, right SideStep; forward StepJump | RushAttack | Uproar, LookAround, Cower | - |
| Iron Knuckle, black (`IronKnuckle_Black`) | both | Walk, Run | BasicAttack | LargeAttack | - | - | DodgeAttack | Sit (next L stands up) | - |
| Like Like (`LikeLike`) | both | Walk | BasicAttack | - | - | - | - | - | - |
| Torch Slug (`TorchSlug`) | both | Run | BasicAttack (its leap) | - | BasicAttack | - | Summon | Discover | burns |
| ReDead (`ReDead`) | both | Walk | BasicAttack | - | - | - | Walk:Paralysis (scream) | Crouch, Sit (next L stands), Tired | scream paralyses |
| Gibdo (`Gibdo`) | both | Walk | BasicAttack | - | - | - | Walk:Paralysis (scream) | Crouch, Sit (next L stands), Tired | scream paralyses |
| Iron Knuckle, silver (`IronKnuckle_Silver`) | both | Walk, Run | BasicAttack | LargeAttack | - | - | DodgeAttack | Sit (next L stands up) | - |
| Iron Knuckle, white (`IronKnuckle_White`) | both | Walk, Run | BasicAttack | LargeAttack | - | - | DodgeAttack | Sit (next L stands up) | - |
| White Wolfos (`Wolfos_White`) | both | Walk, Run | BasicAttack | - | StepJump; on a ZL target Jump | at rest BackStep; back BackFlip; forward StepJump | Jump:ToBehind (ZL target) | Provoke, Search | freezes |
| Dodongo (`Dodongo`) | both | Walk | BasicAttack (breath) | SpinAttack | - | - | - | Discover, Eat | breath burns |
| Baby Dodongo (`BabyDodongo`) | both | Walk | BasicAttack | - | Dive / Appear (sink, rise) | - | - | Eat | - |
| Freezard (`Freezard`) | both | Run | BasicAttack (breath) | - | Disappear / Appear (sink, rise) | - | - | PreLaunch | breath freezes |
| Lizalfos (`MiddleBoss_Lizalfos`) | both | Walk, Run | BasicAttack | BasicAttack:Fast | StepJump; on a ZL target Jump | forward StepJump | Jump:Bend (ZL target) | Provoke, Uproar, Stretch, Cower, LookAround | - |
| Blue Tektite (`Tektite_Blue`) | both | one hop at a time | Walk (the hop that hits) | - | Jump | - | - | Discover | - |
| Red Tektite (`Tektite_Red`) | both | one hop at a time | Walk (the hop that hits) | - | Jump | - | - | Discover | - |
| Big Octo (`MiddleBoss_BigOcto`) | both | Walk | SpinAttack | - | Jump | - | Warp (ZL target) | TurnAround | - |
| Keese (`Keese`) | both | Walk (flies) | BasicAttack (the swoop) | - | - | - | - | - | - |
| Fire Keese (`Keese_Fire`) | both | Walk (flies) | BasicAttack (the swoop) | - | - | - | - | - | burns |
| Ice Keese (`Keese_Ice`) | both | Walk (flies) | BasicAttack (the swoop) | - | - | - | - | - | freezes |
| Guay (`Guay`) | both | Walk (flies) | BasicAttack (the swoop) | - | - | - | - | - | - |
| Blue Bubble (`Bubble_Blue`) | both | Walk (floats) | BasicAttack | - | - | - | Dash:Patrol | - | as its AttackParam |
| White Bubble (`Bubble_White`) | both | Walk (floats) | BasicAttack | - | - | - | Dash:Patrol | - | as its AttackParam |
| Red Bubble (`Bubble_Red`) | both | Walk (floats) | JumpAttack | - | JumpAttack | - | Dash:Patrol | - | as its AttackParam |
| Poe (`Poe`) | both | Walk (floats) | BasicAttack | - | Transform (fades out and back) | - | - | - | - |
| Biri (`Biri`) | both | Walk (floats) | BasicAttack | - | Jump | - | - | - | as its AttackParam |
| Floormaster (`Floormaster`) | both | Walk, Run | RushAttack (root only) | - | - | - | - | - | - |
| Gohma Larva (`Gohma_Larva`) | both | Walk | BasicAttack (its leap; root only) | - | - | - | - | - | - |
| Armos (`Amos`) | both | BattleRun (its hop; root only) | BasicAttack (root only) | - | - | - | - | Rest (the statue), left by GetUp | - |
| Octorok (`Octorok`) | both | Turn (root only; never walks) | BasicAttack (its nut) | - | Hide / Wait (sink, rise) | - | - | - | - |
| Moblin with club (`Moblin_Club`) | both | Turn (root only; never walks) | BasicAttack (the slam and its shock wave) | - | - | - | - | Search | - |
| Green Bubble (`Bubble_Green`) | both | Walk (floats) | BasicAttack (its aura shot) | - | - | - | Dash:Patrol | - | as its AttackParam |
| Deku Baba (`Dekubaba`) | both | Turn (never walks) | BasicAttack (the bite) | - | Dive | - | - | - | - |
| Stinger (`Stinger`) | both | Walk | BasicAttack | - | Dive / JumpOut (sink, rise) | - | - | - | - |
| Shell Blade (`ShellBlade`) | both | Swim | BasicAttack | - | - | - | - | - | - |
| Skullwalltula (`Skullwalltula`) | both | Turn (root only; never walks) | BasicAttack | - | - | - | - | LockOnWait | - |
| Skulltula (`Skulltula`) | both | Turn (root only; never walks) | BasicAttack | - | - | - | - | LockOnWait | - |
| Dark Link (`MiddleBoss_DarkLink`) | both | Walk | BasicAttack (root only) | Charge (root only) | JumpAttack (root only) | at rest or back BackFlip; left, right SideStep:Left / :Right (root only); forward Rolling | Dash | - | - |
| Meg (`MiddleBoss_Poe_Meg`) | both | Walk (root only) | BasicAttack | - | - | - | - | Provoke, Cower | - |
| Amy (`Poe_Amy`) | both | Walk (floats) | BasicAttack | - | Transform (fades out and back) | - | - | - | - |
| Beth (`Poe_Beth`) | both | Walk (floats) | BasicAttack | - | Transform (fades out and back) | - | - | - | - |
| Joelle (`Poe_Joelle`) | both | Walk (floats) | BasicAttack | - | Transform (fades out and back) | - | - | - | - |
| Sharp (`Poe_Sharp`) | both | Walk (floats) | BasicAttack | - | Transform (fades out and back) | - | - | - | - |
| Flat (`Poe_Flat`) | both | Walk (floats) | BasicAttack | - | Transform (fades out and back) | - | - | - | - |
| Big Green Bubble (`Bubble_Green_Big`) | both | Walk (floats) | BasicAttack (root only) | RushAttack (root only) | JumpAttack (root only) | - | Dash:Patrol | Tired | two attributes in its AttackParam, not named yet |
| Bari (`Bari`) | both | Walk (floats) | BasicAttack | - | Disappear / Appear (hides, drops back in) | - | - | Shout | shocks |
| Dead Hand (`DeadHand`) | both | Walk (root only) | BasicAttack (the bite) | - | - | - | - | Walk:Crouch (root only; next L is StandUp) | - |

A Tektite's B or Y pressed during a travelling hop is asked when that hop ends.

The flyers (design-form-kinds-families-0143 phase 1): the enemy's own Walk module flies it and its Wait hovers; the
stick asks Walk toward a place ahead at the body's own height, so nothing of ours sets a height and there is no up /
down button. Link rides at the body's place in the game's Free move state; swapping back in mid-air drops him and the
game's own fall applies. While a flyer is the form the log has a `form air:` line once a second (its first 30, then
every 10 s): the body's height over where it was made, the slot verb and the commanded speed. Not asked: Land, Fly,
the Fire Keese's Metamorphose (left to the game), and Guay's Disappear: its module deletes the actor. The pack refuses
any row whose mapped command reaches a node that ends the actor (`enemy_forms.py` FORM_FATAL_NODES: DeleteThisActor,
ActorSleepThis, DeathRequestDeath, followed through every link and module); the Stalchild's Disappear and the Baby
Dodongo's Dive reach one too and are kept as they shipped (FATAL_KEPT).

The floaters (design-form-kinds-families-0143 phase 2): the enemy's own Walk module keeps the body at its own floating
height (the Bubbles' and the Poe's floating movement, the Biri's own move); nothing of ours sets a height. The Red
Bubble's attack is its JumpAttack (the only attack its AI asks), also on A (every jump attack is on the jump button). The Poe's A is its Transform (its fade, invincible
while faded); its Vanish is never asked (it reaches DeathRequestDeath). Its lantern is the Poe's own held actor, kept
by the form. None of the Biri's AI asks Wait, the move asked when the stick is let go; its action root has it, so the
pack takes it as root-only for the kinds in `enemy_forms.py` REST_ROOT_ONLY (the Biri; the hook still asks Wait).

The ground kinds the old rules left out (design-form-kinds-families-0143 phase 3): Floormaster, Gohma Larva and Armos,
each attacking with a command of its action root that none of its AI asks (root only). The Floormaster has no hide
pair: its Hide (the divide into small hands) reaches DeathRequestDeath, so the pack refuses it. The Armos's stick asks
its BattleRun (its hop) and L its Rest (it turns to stone), left by its GetUp. The Leever and the Big Leever are not
kinds: their spin hurts through no EnemyAttack body sensor (the pack's attack rule refuses them), it moves on sand only
(see phase 5 of design-forms-missing-kinds-0152 below), and their Disappear ends the actor.

The shooters and turrets (design-form-kinds-families-0143 phase 4): a turret never walks, as in the game; its stick
asks its own Turn (root only on the Octorok and the Moblin with club), and the player swaps back to move. The
Octorok's, the club's and the Green Bubble's attack is a shot their own Shooter makes (`enemy_forms.py` FORM_SHOTS,
R3): the form's ShooterParam names its own shot `CoopFormShot_<X>`, re-authored as the form's body is (PlayerAttack;
the Octorok's nut is AttackAll and keeps it), the copy's names `CoopFormShotCopy_<X>` (no SensorHitRef: it hits
nothing), the Foe and the Villain keep the enemy's own Shooter. Not read in the game code (design N4): that a shot
asked with no ZL target still leaves; the log says it once per form (`form shot guess:`). The Peahat is not a kind
(no EnemyAttack body sensor; see below).

The water kinds (design-form-kinds-families-0143 phase 5): the Stinger walks and hides with its own Dive / JumpOut,
the Shell Blade travels with its own Swim; each maps only what its own AI asks. Not read (design N6): that either
moves when made on land at Link's feet; the log says it once per form (`form water guess:`), and `form loco:` (body
speed) confirms or overturns it. If it is overturned the kinds are made only in water (design-form-world-parity).

The wall and thread kinds (design-form-kinds-families-0143 phase 6): turrets like the Octorok; the stick asks the
root's Turn, Y / B the bite, L the LockOnWait their AI asks. Not read (design N5): that their own modules turn and bite
with the body off its wall or thread; the log says it once per form (`form wall guess:`).

The mini-bosses (design-form-kinds-families-0143 phase 7): Dark Link's swings are in its action root but no AI asks
them (it mirrors Link), so they are asked root only; its sword and shield are its own EquipmentUser, kept by the form.
Meg's Walk is root only; her Disappear is not mapped (it splits her into dummies, which would be on the owner's game
only). Amy, Beth and Joelle have the Poe's row. Not read: that a root-only move plays when asked; Dark Link and Meg
say it once per form (`form root guess:`). Dark Link and Meg are mini-bosses: not Heroes vs Villains kinds yet.

The composer brothers (design-forms-missing-kinds-0152 phase 2): Sharp and Flat have the Poe's row. The Big Poe and the
field Poe (`Poe_Hyrule`) are no kinds: neither has an attack body of its own. The Big Poe has no shot either. The field
Poe only throws a fireball, and that fireball's body meets ground, objects and players, never an enemy.

The Big Green Bubble and the Bari (design-forms-missing-kinds-0152 phase 3): the Big Green Bubble's three attacks are in
its action root, asked by none of its AI (`form root guess:`). A real Bari splits into three Biris when it dies; a form
does not (`enemy_forms.py` FORM_DROP_HOLDER), because they would be real enemies on one player's game only. Its Shout is
a pose: the game switches its attack sensors off while it plays. The Skull Kid is no kind: its only attack is a shot, and
by the game's code an enemy's shot leaves on the enemies' attack layer (`OneShotShooterShoot`'s LayerSensor input), so a
form's needles would hurt players and no enemy. That was read, not seen in a game.

Dead Hand (design-forms-missing-kinds-0152 phase 4): it bites, and L brings its neck down as it creeps on (the next L
stands it up). It cannot sink: only its Appear brings it back up, and that move writes the save (it marks the fight as
seen), so no button asks it. The pack used to leave out every enemy with a save write or an event start in its action
layer. Now it leaves one out only when a form can reach it (`enemy_forms.py` refused_nodes, R-reach): by a button, a hit
reaction, a landing or a file another part of the form runs. The hook answers every other ask on a form as taken and
never runs it (`OnRequest`). Its hands stay with the real one (FORM_DROP_HOLDER). Its Walk and Walk:Crouch are root only
(`form root guess:`). The Mad Scrub is no kind for the Skull Kid's reason: its only attack is its nut, shot the same way.

No Leever and no Peahat (design-forms-missing-kinds-0152 phase 5, read from the game's files and code, not seen in a
game). A Leever's touch does hurt, by an entity attack (its SensorHitParam's IsUseAlwaysEntityAt), but its Run checks the
ground: when the body touches anything that is not sand it bounces in place with no speed. It has no walk clip to use
instead, so off sand the form could not move. The Peahat has attack bodies (head, kick, tail), but on the layer AttackAll,
where every kind so far has EnemyAttack. It could join with a pack rule that takes that layer, for the form, its Foe and
its Villain, once it is known what it does in the air when the stick is let go.

No Flare Dancer (design-forms-missing-kinds-0152 phase 6, read from the game's files and code, not seen in a game). It is
two actors: a small core and the fire body it rides. The core alone can run and jump but has nothing that hurts. The fire
body has all the attacks, and it runs in a circle round the place where the core got on: the game reads the place the core
asks for only once, to choose a first radius. The stick could not steer it. The Flare Dancer stays the one enemy of the
Trial, bosses aside, that a player cannot turn into.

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
| Red Bubble | JumpAttack (also B / Y) | JumpAttack | - |
| Biri | Jump | Jump | - |

Stalchild, Baby Dodongo and Freezard keep A as their sink / rise; the Poe's A is its Transform (its fade); the other kinds have no jump.

A formed player's attacks put the enemy's own status on the player they hit (PvP on, the victim's Foe copy), as the
enemy's AttackParam element says: the White Wolfos' claws and the Freezard's breath FREEZE (the Player's own
`Frozen`, 65 frames, out of it by `BreakFrozen`), the Torch Slug's attacks and the Dodongo's breath BURN (`Combust`,
65 frames), the ReDead / Gibdo scream PARALYSES (`SleepParalysis`, 210 frames, no heart lost; within 5.5 m, 45
degrees of its facing, one floor). Each is held as the Deku Nut's stun is (`coop_pvp_stun.h` Reaction): a hit ends
it early, as in the game. Every other attack, the Dodongo's spin and the Baby
Dodongo's bite among them, only takes hearts.

The Stalchild has no Run (its animations have no run clip), and no X, R, ZR or L. The Moblin with club is not a kind:
its AI asks only Wait, Search and BasicAttack, so nothing it asks moves it.

The pack makes a kind only when the player's own romfs shows it can be driven
(`enemy_forms.check_form`, checked on the enemy's own
files, before the form drops its AI):
- its SchedulerParam uses no custom scheduler (an AI root);
- its action root (BSAParam `ActionSlotMainAin`) has a command for each of the kind's moves, by its full name
  (`Verb` or `Verb:Variation`);
- each move (and Wait) is asked by the enemy's own AI, but for those taken from the action root only (`asked_verbs`:
  the ActionVerb parameters of its AI files, in its pack or in the newest `Pack/AI.Global.Product.<n>.pack.zs`, and its
  containers' own verbs);
- its hit reactions are ones the module knows, its attack is a body sensor, and nothing the form keeps starts an event
  or writes the save's GameData.

A kind that fails is left out of the pack, so the hook never makes it. Row 0 (the Stalchild) is the kind made until a
kind is chosen (`CoopEnemyFormsGame::ChooseKind`, for the swap strip). A chosen kind for both ages arms the forms button
for adult Link too.

### The form camera (row 458, `lichii/hook/coop_form_camera.h`)

The museum's framing radius per kind (`camera_radius_m`) sizes the form camera (row 458,
`lichii/hook/coop_form_camera.h`): in the gameplay view hook (`hos_coop_view`, patch 0019) the game's own eye and target
are stretched, target raised by h and eye pushed back by k along the game's own line (k = radius / 2 m, 1 to 2.6;
h = 0.35 per metre over 2 m, up to 1.2 m), gliding over 0.4 s on swap in and out. Link-sized kinds (2 m and under) and
Link keep the game's camera exactly; near a wall (the game's own eye under 3.5 m from the target) less is added, none
at 1.5 m; an event or cutscene gives the game's camera back at once. Each form logs one `form camera:` line (its
factors and the game's own distance). The view is also moved onto the form's body. Leave rules are the
same for every kind. A ZL lock-on keeps the stretch (phase 2, a guess until the owner's check: the game's own lock
framing, scaled); `LICHII_COOP_FORM_CAMERA_LOCK_EASE=1` glides the factors back to 1 while a lock is on. Each lock's
start and end logs `form camera: lock-on on/off` with the factors used.
While a form holds a lock-on, the game's lock-on view (which looks from the hidden Link, who stands out toward the
target) is also turned to the body's own bearing to the target before it is moved onto the body, so the camera no
longer wobbles while the form moves (newer than 0.14.3); the move onto the body allows 4.5 m (was 3 m, which a capped
ZL hold on the run passed). The form's `form view:` line ends with `lock turn mean/max deg` when it turned.
With no ZL hold the view moves by the body's own step from the place hidden Link was put from, not by his 0.35 m lead,
which turns with the form: the camera follows a moving form as smoothly as it follows Link (newer than 0.15.0 rc 7).

## The kill gate (P2, `lichii/hook/coop_enemy_forms_unlock.h`)

**Every form is open by default** (since 0.14.0): with the forms on, every kind is offered from the start, no kill
needed, and nothing is written to the save for it (the log says `unlocked kinds (all forms open, no kill needed; ...)`).
`LICHII_COOP_FORMS_ALL=0` (or `off`) turns the kill gate below on. The kill counting and the co-op kill credit below
run with the forms on, whether the gate is on or not.

- With the gate on, a form is offered only for a kind killed enough times on this save: its own number (design-form-unlock-counts,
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
- Look-alikes count for the kind they look like (design-forms-missing-kinds-0152 R-alias, `kAliases` in
  `coop_enemy_forms_unlock.h`): the weak Stalfos (`Enemy_Stalfos_Weak`, the game calls it "Stalfos") for the Stalfos,
  the plain Lizalfos for the Lizalfos kind (`MiddleBoss_Lizalfos`), the withered Deku Baba for the Deku Baba. The game
  keeps each one's own counter, so a kind's kills are its own counter plus its look-alikes', against the kind's own
  number; the menu's count and the unlock notice show that sum. Who gets the kill is unchanged.
- The game raises the counter in its death procedure: main+0x2de8210 calls 0xf06de0, which sets the component's bit
  0x800 when the death's param bool +0x99 is 1; 0x94ba80 then reads the param's +0x157 (IsIncrementDefeatedNumOnDeath)
  and +0xf0 (the hash) and adds 1 through main+0x1100a00. No step checks who killed the enemy, so a kill made while
  in a form counts as the player's with no help of ours.
- Until a kind's counter reaches its number it cannot be taken: the menu (hold the forms button) still lists it after
  the unlocked kinds with its count ("Stalchild  0/50"; kinds not killed yet last), so a save with nothing killed
  opens the menu on Link and shows what to beat; a pick of such a slot does nothing, and a start is refused
  (`not now: not enough kills of this kind on this save yet`). With no form in the menu at all (no count read, or
  the pack has none) the forms button's press stays the game's.
  Counters are read every 500 ms; the log says `unlocked kinds (kills/needed on this save): Enemy_Wolfos 8/8, ...`
  on each change. With every form open (the default) the load's `form unlock notice: baseline` line also lists where
  each kind not yet earned stands (`would unlock at: Enemy_Wolfos 2/8, ...`).
- A kill that lands in another game (an enemy that game owns, killed by our hit) raises that game's counter, not
  ours: that game sends KILL_CREDIT (forms-sync-342) and `CoopEnemyFormsUnlock::Credit` writes it here through the
  Int's queued set. With the count gate (Hookshot patch 0070, `coop_kill_gate.h`) each credit adds 1, and neither a
  copy's death here nor the owner game's own count of a kill credited away counts, so a credit is the only count of
  that death; a dungeon boss, a mini-boss the game keeps dead, and Dead Hand (`kSharedKills`, fought like one), is credited to
  every player in the scene, and no kill counts in the Boss Rush hall. Without the gate (the Lichii emulator, an older Hookshot) a credit writes 1 only while the counter is 0. That is the only save change of
  ours. Credits still waiting when the save leaves (title, load) are dropped.
  A credit lost with a link is not lost for good (fix-kill-credit-sent-once-0153, `coop_kill_owed.h`): the enemy's
  game keeps each kill it owes, by the player's name, and sends it again as `KILL_OWED` until that player's game, back
  in its save, answers that it has it; each kill has a number, so it counts once however many messages arrive. It is
  kept while that game runs and stays in the same session (a kill that can be made again: about 6 minutes with that
  player there and no answer, as for a split-screen player). With the forms off no kill is owed. Who gets a kill is as before: a player whose link was
  already gone (no place heard for 5 s) when a shared boss died was not in the scene and gets none.
- With the forms off (Mods > Enemy forms, or `LICHII_COOP_ENEMY_FORMS=0`) nothing is read or written, but for a shared
  kill (`SharedKill`: every dungeon boss, a mini-boss the game keeps dead) another player's hit made: a counter still at 0 becomes 1, so the boss
  is beaten in every save of the room (fix-seed-tracker-marks-0153). It goes once (no `KILL_OWED`) and unlocks nothing.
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
  place every frame, so a ZL press no longer throws the copy forward (fix-form-target-player-0142, newer than 0.14.2).
- **Z-target a player in a form.** While ZL is held and nothing is locked yet, our hidden Link stands outside the
  form's body (its radius + 0.25 m, at most 2.5 m) along its facing, because the lock-on looks from him. A player
  closer than that in front of the form would be behind him, so when a player our lock-on can take (PvP on, their
  copy up, in our scene) stands ahead of the form inside that distance, he stands half-way to the nearest one
  instead, as he does on a live lock (newer than 0.14.2). The hold's `anchor lock: zl` line says which player was offered.
  Since Navi's own pick stays empty in a form, the hold names the player itself: their body in our Link's lock-on list
  turns the Navi override on for them, and ZL reaches the game only after that (at most 150 ms after the press), so the
  game's lock meets them as a target. While ZL is held our hidden Link faces a live lock's target, else the way the form
  faced at the press, and stands on the line to the target (else along that press facing), so the camera stays steady
  instead of following the form's turns; with no live lock he never turns to the player, whose bearing flips as the form
  runs past them (newer than 0.15.0 rc 7). The hold line adds `hold player`,
  `override ... frames before pass`, `aim` and `view max` (newer than 0.14.3).
- **Their form, shown.** Every other game makes the pack's `CoopFormCopy_<X>` (made beside each form by
  `build.py --enemy-forms`: the form's own files without `SensorHitRef`, so it neither gives nor takes a hit: the
  form's game already landed each hit, and hits on the form are its own game's) at that player's sampled place,
  through the copy director (`SetFormCopies`, key bit 58), while their latest `PLAYER_FORM` is on, heard in the last
  12 s, in our own scene, and our pack has that copy. The copy has no AI: each of their moves after its newest is asked
  once, in order, through the game's request action verb with no AI node (as our own form). Each is asked once the
  copy's body shows it (fix-form-puppet-mirror-0144, `Copies::AskClock`): the body (its pose track) and place (its
  sample) are shown the player's show delay late (`CoopShowDelay`, at least 60 ms), so a move asked the frame it came
  played its sound, effect and Foe hit 2-4 frames before the swing seen. A move waits that delay (at most 250 ms) from
  the frame it was first seen, one a frame and in order (two that came together go on two frames running); the last
  move's each-frame repeat runs on until then; reactions wait the same; the grab path and HoldDelete do not wait.
  The ask line says `... asked (slot was <n>, after <ms> ms)`.
  Every 600 sets the gap line says `form copy: player <n> gap at each set: own step max .., mean ..; sample travel
  max .., mean ..; over <k> sets (own step bound 0.50 m)`: the own step is the copy's place now vs the place the last
  set wrote (its own module's move), the sample travel the new sample vs that set; the bound applies to the own step. A copy that starts or
  missed more than 8 starts from the newest move. Its own other asks are answered as taken; the world's (fall, land,
  its hit reactions, death) stay the game's. It pushes nobody: every rigid body of it gets layer mask 0 through the
  game's own layer-mask setter (main+0x15b3a0, as the game's ExecutePhysicsChangeRigidBodyEnableLayerMask... node),
  so with no world contact of its own it is put on their sampled place every frame by the game's setter.
- **With PvP on**, the victim's game shows the **Foe copy** `CoopFormFoe_<X>` instead: the form's files with the
  enemy's own attack sensors, aimed at the player only, so a formed player's swing is the game's own hit on the
  victim's Link, with its guard and flinch. A formed ReDead or Gibdo can **grab** through the game's own grab (the
  bites, the mash prompt and the release are the game's; `lichii/hook/coop_form_grab.h`), and the scream is judged by
  the victim's game. The Like Like's Foe swallows and spits a player and keeps none of their gear
  (design-form-grab phase 3). A PvP hit on a formed player goes to the form's Life.
  The older hit message (`PVP_HIT`, from a game that has no body of the player yet) does too. A copy that went, because
  its player was not heard for a while, is made again when that player is heard again in the same form.
- **Heroes vs Villains** ([heroes-villains.md](heroes-villains.md)) uses forms: a possessed enemy is a
  form of the enemy's kind (the `CoopFormVillain_<X>` variant), whatever the forms switch says, with no kill gate.
- **Kills.** An enemy one game owns, killed by another player's hit (their `DAMAGE` takes it from above 0 to 0), dies
  in the owner's game, so only that game's kill record goes up: it sends `KILL_CREDIT` (the enemy's name) and the
  killer's game raises its own record for that kind (CoopEnemyFormsUnlock::Credit, see the kill
  gate), once per enemy.
- **Their Link copy** is hidden (parked, as a downed player's) only while their copy is live, so nobody is ever shown
  as nothing. A copy not made within 4 s is given up for that form (said in the log): their Link copy stays.
- **Older games** know neither type and keep showing that player's Link copy, at the form's place (the form's game
  carries its Link there). A game whose pack has no copy does the same.
- Only kinds whose copy is in the pack's forms list (and that the hook knows) are ever shown as a copy.

## Sounds (design-form-sound, `lichii/hook/coop_link_sound.h` "Form sounds")
- The form's sounds come from the body itself: its own action, AS node and clip start them through the game's sound link system, on our screen from the form body and on the others' from its copy (same actor and sound user), so they are in step with the animation each player sees. No wire message, no sound table of ours.
- While our Link is inside, his own sounds and effects are answered by the emit wrap (not played, not sent); the low-health beep, heart and Lens sounds stay. Back to Link: his sounds return at once.
- A move that is cut short or frozen loses the sounds after that point: that is a move / attack fix, never a started sound.

## The swap effect (design-form-swap-effect-0143, `lichii/hook/coop_form_swap_effect.h`)

Turning into a form and back plays the game's own Farore's Wind warp: the key `FaroreWind_Warp` of Link's own effect
user and the sounds `Magic_Farore_WarpStart` (in) / `Magic_Farore_WarpEnd` (out) of his sound user, started with the
game's own search (main+0x43db00) and emit (main+0x440630) from one block of the game's malloc, stopped with the game's
handle kill after `kEffectMaxMs` (3 s) at most. Nothing is added to the pack or the romfs and nothing is sent.

- In: the frame the body is asked (Link still shown); the swirl once more at the body's first live frame when that came
  more than `kCoverMs` (0.5 s) later (no second sound).
- Out: the frame Link is shown again, only for the player's own ends (the forms button, a strip pick of Link, A at a
  door / ladder / talk: `EffectLeave`). A death, event, scene change, void-out, the switch off, a form not made or gone
  end quietly.
- Form to form (a strip pick of another kind): one out at the old body's end; the next body starts without an in.
- A Heroes vs Villains possession's start and end are quiet; a restore after a load calls `QuietNextStart` first.
- The emit wrap lets our own swap emits through the form mute and never catches them for LINK_EFFECT / LINK_SOUND
  (`CoopLinkSound::InSwapBlock`); the game's own Farore's Wind on our Link is caught and sent as before.
- Every other screen (phase 2, `Copies::SwapStep`, `coop_form_copies_game.cpp`): the same swirl + sound on that
  player's Link copy, decided from what the game already knows (PLAYER_FORM and its copy; nothing new is sent): in at
  the first want of an epoch heard at most `kSwapFreshMs` (1 s) before, while their Link copy is shown; the swirl
  again at a copy live more than 0.5 s later; out the frame their Link copy is shown again; their switch (a new epoch
  while the Link copy is hidden by the last body or its bridge) is one out and no in. Quiet: our session's first 5 s
  (a late join), a form heard long before its want (our scene change in), a Heroes vs Villains Villain, a copy lost
  here, stale, their form in another scene, a copy given up, their last move InterruptDie. Lines `form copy: player N
  swap effect <in|out>`, and the started line names whether the Link copy was shown or parked (design N4).
- The kinds' own moves (phase 3): ten kinds rise with their own Appear (95) as the form is made (Torch Slug, Gibdo and
  Lizalfos joined the seven before; their pack rows list Appear, so the pack check proves the command and its ask).
  The three sinking kinds (Stalchild, Baby Dodongo, Freezard) sink into the ground first on a forms-button or strip
  leave (the Session's leaving state: the Driver asks Kind::sink as A does, the pad is ignored, the leave follows when
  the sink ended, at most the kind's a_frames after its attack_frames, a move that still plays first; a form-to-form
  switch's 3 s hold counts from the old form's end); already sunk, a possession, A at a door and every other
  end (death, event, scene, void, switch) leave at once. The others see the sink through FORM_MOVES as any move.
- Log lines (`coop: enemy form: ...`): `swap effect in (<kind>)`, `swap effect out (<leave>)`, `swap effect: <kind>
  live N ms after its ask`, `swap effect <in|out>: 'FaroreWind_Warp' started on our Link (handle H)`, how long the key
  played by itself (`ended by itself after F frame(s)` / `stopped after 3000 ms`), and `'<key>' not in <user>` once
  per user when a key is missing.

## Open questions

- Whether a form far from its home is deleted (`SweepOutRef`, `GameLifeCondition`; the form keeps the enemy's).
- A void out has no rule of its own for a form, and neither has deep water (only the Stalchild has the game's drown
  move).
- Whether the form camera's wall rule (1.5 m / 2 m) keeps the eye out of walls in tight rooms (row 458 phase 1: from
  the owner's play and the logged distances).
- Whether a kill by a form counts as the Player's for rewards checked by killer (Gold Skulltula tokens, Big Poes: their
  own AI checks the attacker; the kill counter does not, above).
- Whether every enemy's attack move runs with no fault on the plain copy, which has no `SensorHitRef`.
