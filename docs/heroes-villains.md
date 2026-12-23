# Heroes vs Villains (in Squadala!, unfinished)

Status (2026-12-13): a host option since 0.14.1; from 0.15.0 it starts from one setup page with a checklist. It is
covered by unit tests only and has not been proven in a game. It is off unless the host turns it on. Points marked
**[game]** below can only be proven by a game run.

**Turning it on (0.15.0):** the title's Host a game > Heroes vs Villains, or Game rules > Game modes > Heroes vs Villains
in a session. One page, three parts turned by its Page row:

- **The setup:** the mode (Off / Ready to start / Running), Place (the whole world, or a dungeon this save has entered:
  on Start everyone goes to its entrance), the level, Rules (Casual, Hunt, Match or Custom; More rules holds every value)
  and **Start**. Turning the mode on only gets it ready: nothing changes in the game until the host presses Start. Start
  stays grey, with the first reason as its help, until every check passes; then it puts the mode in force for everyone at
  once and every log and chat gets one `hv setup:` line with every value. Running, the row is Stop. Alone, Test alone
  starts it anyway.
- **The players:** Sides (Players pick or Host assigns) and each player's Hero or Villain.
- **The checklist:** what the server checks for each player: the puppet pack (the spirit and every kind it can take),
  the mods (the same as the host's), the randomizer seed and the co-op release, and for the game Race mode off and at
  least one Hero and one Villain. Your own lines come first and say what to change ("Your mods differ: open the Mods
  tab", "Your puppet pack is older: run Update"); the chat says each once too. A red line never removes anyone.
  **Copy setup** (last row) puts the `hv setup:` line on the clipboard: paste it with a report, so the setup can be
  played again the same way.

It cannot be on together with Race mode. A guest sees the same page with the host's values, fixed. Solo play never
needs the page. The host can also type `/hv start`, `/hv start alone` or `/hv stop`.

**What a player can do** (the spirit's climbing and text boxes, the hidden Link and the longer kind list are in from
0.14.3):

- Pick a side with the Your side row on that page or `/side villain` / `/side hero`, unless the host assigns sides.
  Pick before the host's Start too (it needs a Hero and a Villain): until then a Villain plays on as a Hero.
- As a Villain, fly as a fairy spirit (X rises, B sinks), take an enemy by running into it, fight the Heroes with the
  enemy's own moves, and leave it with one press of the forms button. Enemy forms does not need to be on.
- Take 46 kinds (five up to 0.14.2, 14 in 0.14.3, 37 in 0.15.0, 46 from 0.15.2; `kHvKinds`): Stalchild, Moblin, club
  Moblin, Stalfos, Wolfos, White Wolfos, Dinolfos, Iron Knuckle (black, silver and white), Like Like, Torch Slug,
  ReDead, Gibdo, Dodongo, baby Dodongo, Freezard, blue and red Tektite,
  Keese (plain, fire and ice), Guay, Bubble (blue, white, red, green and big green), Poe, the Poe sisters Amy, Beth and Joelle, Sharp, Flat,
  Biri, Bari, Floormaster, Gohma Larva, Armos, Octorok, Deku Baba, Stinger, Shell Blade, Skullwalltula, Skulltula and
  Dead Hand.
- As a spirit, climb ladders, vines and crawlspaces and close text boxes; picking a side with a Hero in the scene moves
  nobody.
- As a spirit with Malice (the meter, `/malice`), press Y or type `/raise` within 6 m of an enemy: one more of it rises
  beside it (0.15.2, not yet seen in a game).
- Play free or in rounds (`/round` says the time left or who won), with the host's values on the Game modes pages.

**Open:**

- Bosses and mini-bosses cannot be taken (the Lizalfos, Big Octo, Dark Link, Meg and Nabooru's Iron Knuckle ones
  too), nor the enemy kinds that are no forms kind.
- Invasion and Dungeon-entrance spawn are designs only.

## The idea

A session mode in which each player is a **Hero** or a **Villain**. Heroes play the game as in co-op. A Villain has
no body of their own in the fight: they fly around as a fairy spirit, fly into a live enemy and take control
of it (**possess** it), and use that enemy's own moves to attack the Heroes. When the enemy dies, the Villain is
thrown out and flies into another one.

## What it builds on (already in the code)

Most of the mode is already built for other features. The new part is small: sides, the spirit, and taking a world
enemy instead of making a new one.

| Need | Existing piece | Where |
|---|---|---|
| A player drives an enemy's body with the pad, with the enemy's own moves and animations | Enemy forms: `CoopForm_<X>`, held in its fight brain verb (LandBattle, 12), moves asked through the game's request action verb (main+0xc08f0) from the pad | [enemy-forms.md](enemy-forms.md), `coop_enemy_forms*.{h,cpp}`, `coop_enemy_forms_kinds.h` (20 kinds) |
| The player's own Link while in the enemy | The form anchor: Link hidden, no hit on his sensors, pad kept from him, carried to the form's place each frame by the physics-aware setter (main+0x4c6580), so loading zones, doors and the camera follow | `coop_form_anchor.h`, enemy-forms.md "How it runs" |
| Camera on a large enemy | The form camera (museum radius per kind) | `coop_form_camera.h` |
| Others see the enemy move as the driver moves it | `PLAYER_FORM` (570), `FORM_MOVES` (571): each game makes `CoopFormCopy_<X>` and asks it the same moves | protocol.md "Enemy forms", `coop_form_copies*.{h,cpp}` |
| The possessed enemy's attacks hurt a Hero, with the game's own guard, flinch, grab | With PvP on, the victim's game shows the Foe copy `CoopFormFoe_<X>`: the enemy's own attack sensors, aimed at the Player only; the hit is the game's own on the victim's real Link, then `PVP_HURT` (design-form-attack A3m, design-form-damage D3) | `coop_form_copies.h` (`kFoePrefix`, `HurtOf`), `coop_puppet.h` `FoeBodies` |
| A Hero's attack hurts the possessed enemy | A PvP strike (540) on a formed player goes to the form's own Life, never Link's hearts (design-form-damage D1, `ApplyPathB` `form_life`) | `coop_pvp_native.h`, protocol.md "PvP on real bodies" |
| The enemy is one game's, and copies follow it | Object ownership: owner epoch, hand-over with state, "only the owner removes", fight lock | [objects.md](objects.md) "Enemies", protocol 21 |
| A setting the host owns | `PVP_MODE` (241) pattern; `MOD_SETTINGS` keys (race mode `coop/race`) | protocol.md "PvP", "Mods" |
| A Hero down, revived, or out | Down but not out (470-479) | protocol.md "Down but not out" |

So: a Villain in a possessed enemy is a formed player with PvP on. The mode adds sides, a filter on who may hurt
whom, the spirit, and the hand-over between the real enemy and the form.

## Possession: how it works in the game

### Choice: the form takes the enemy's place, the real enemy waits hidden under it

Two ways were weighed:

- **A. Drive the world enemy itself** (the forms technique applied to the placed actor). Its life, drops and death
  are naturally the game's. But its copies on the Heroes' games are plain object copies whose own AI still runs
  (objects.md "Copies": holding a copy's AI is not built), so a copy could swing on its own at a Hero; and its attacks
  on the Villain's game land on puppets, which have no body (objects.md "Damage"). None of the forms work (Foe
  copies, form life, copies of moves) would apply.
- **B. The form takes the enemy's place** (chosen). Every hit path is the proven forms one. The real enemy stays
  alive and owned by the Villain, hidden and harmless, left where it was taken; it is put at the form's place and
  shown again, or killed for real there, when the possession ends, so its death, drops, kill counter and any
  room-clear wait are the game's own.

### Steps (B)

1. **Take** (human 2026-12-08: touch to possess, no menu). The spirit flies into a live enemy of a possessable kind:
   its place within the touch reach of the enemy's (flat distance at most the kind's museum radius
   `camera_radius_m` + 0.5 m, height within 2 m) for 0.2 s in a row. The game sends `POSSESS_ASK` (582). The server
   checks the rules (below; its range check is 4 m, for lag),
   moves the enemy to the Villain with the existing hand-over (state carried, epoch +1), locks its owner, and sends
   `POSSESS_STATE` (583) possessed to everyone.
2. **The Villain's game** (now the owner):
   - starts its form of the enemy's kind (kill gate skipped in this mode) at the enemy's place, not Link's, whatever
     Mods > Enemy forms says (the mode owns its forms: `CoopEnemyForms::FormRuns`; the switch still decides the
     player's own forms, the left stick press and the strip); the form's
     Life is set to the enemy's life plus the host's bonus life (a share of the enemy's own max life, both in that
     enemy's own Life units; human answer 8), each as the difficulty has them (`coop_hv_life.h`): a plain enemy's hits
     are shrunk by the difficulty, a form's are not, so the form is given the longer life and is never weaker than the
     enemy left alone. A form's hits on Heroes are PvP hits and ignore the difficulty's damage for now (to be judged in
     a game run). The form is the Villain variant (below, "One team");
   - hides the real enemy and makes it harmless: first choice, its brain verb set to the one whose container is
     `EnemyBase_EventAIAndHidden` (the game's own "hidden during an event" state; its AI asks no move, enemy-forms.md
     rc3) **[game]**; fallback, the bits the form anchor uses on Link (model shown bit actor+0x4ac 0x800000, our
     requester bit in the no-hit map) **[game]: do they also stop its attack sensors?**;
   - carries the hidden real enemy with the form: whenever they are apart it is put at the form's place with the
     physics-aware setter (main+0x4c6580), so it stays loaded as far as the form walks and dies or comes back there
     (no leash, human 2026-12-08) **[game, U10]**. A form that never starts (5 s, for example with Enemy forms off)
     puts the enemy back where it was taken, never at the spirit's place (lane NEXT2-114: a Moblin put under the floor).
   - Link: the form anchor as today (hidden, no hit, carried).
3. **Every other game** hides its copy of that enemy the same way (from `POSSESS_STATE`, object id) and shows the
   Villain's Foe copy (PvP is on between the two sides, below). Its Link copy of the Villain stays hidden (it already is
   for a formed player, `HideFormed`).
4. **Release** (the forms button again, a loading zone, an event, a door/ladder/crawlspace, the Villain leaving, the
   host turning the mode off, a side switch): the real enemy is put at the form's place with the form's life less the
   bonus, back in its own units (the bonus is spent first; at most its life at the take, at least 1), shown, its brain verb
   given back; the form is deleted; the Villain is a spirit again at that place. `POSSESS_STATE` released. The owner
   lock ends: normal ownership rules from there (the hand-back hold of 15 s applies as for any change).
5. **The form's life runs out** (a Hero's strikes): the Villain's game shows the real enemy at the form's place and
   takes its life to 0 through the game's hit path, so the game runs the death (animation, drops, kill counter, room
   clear) **[game]**; the owner's `OBJECT_REMOVE` dead then removes the copies as today. `POSSESS_STATE` died, with
   the Hero whose strike took the last life; the Villain's game sends `KILL_CREDIT` (572) to that Hero, as for any
   enemy one game owns and another kills. The Villain is not hurt: thrown out as a spirit, possess cooldown starts.
   (Forms today down Link when the form dies, design-form-damage D1; in this mode that leave is the eject instead.)

### Dungeons and room waits (human answer 5: dungeons on in the MVP)

A dungeon room that waits for its enemies ("defeat all enemies" doors, chests that appear, shutters) counts them in
its own logic. Possession never takes the real enemy out of that count:

- the real enemy stays alive and loaded the whole time (hidden, where it was taken), so the room keeps waiting while it is
  possessed, as it would for any live enemy;
- it dies only by the game's own death (step 5), so the room's wait sees the same death it sees when a Hero kills
  an enemy no one possessed: shutters open, the chest appears, the room's clear flag is set by the game;
- it never leaves its room: a door, a shutter, a ladder or a loading zone releases the possession first (the forms'
  leave rules), so the enemy is put back in its room. Inside a dungeon room no distance ends it (no leash, below): the room's own
  walls and doors hold the form in;
- a room the game has already cleared has no live enemy to take.

Probe step U7 checks this in a real room before the MVP stands on it.

### One team: real enemies fight beside the possessed one (human answer 7)

Real enemies never attack a possessed enemy; they keep going for the Heroes. A plain form has the player's
affiliation (`AffiliationRef` of the player's ActorParam, `enemy_forms.py`), so enemies take it for a foe. So:

- **A third variant per kind, `CoopFormVillain_<X>`**: the form (the same driver, verbs and anchor) with the
  enemy's own `AffiliationRef` and `AttentionSenderRef`, as the Foe keeps them (`FOE_KEEP_COMPONENTS`). Real enemies
  see one of their own and ignore it; the Hero copies (the player's affiliation) stay their foes. `enemy_forms.py`
  makes it next to the Foe (`make_villain_variant`), with the form's own `SensorHitParam` (`IsThroughSameAffiliation`
  false, so a Hero's PvP strike still lands on it). Possession starts the Villain variant, never the plain form.
- **The Villain's hidden Link** (carried under the form) must not draw enemies either: its perception emitter is
  turned off for the possession, else enemies swing at the form's place for him **[game, U8]**. Fallback: the spirit
  and the anchored Link take no hit already, so the only cost is enemies circling the form.
- **Other games**: they show the Foe copy, which already has the enemy's affiliation, so their own enemies (the ones
  they own) ignore it the same way.
- A Hero's hit lands on the Villain variant through PvP (design-form-damage D1); an enemy's stray hit on it is
  refused by the affiliation (an enemy's attack passes through its own affiliation).

### The spirit: a fairy (human 2026-12-08)

While a Villain possesses nothing they are a **fairy**: the game's healing fairy (`Obj_Fairy`), flying. Every player
sees it. Nobody can do anything to it.

It is built as the forms are, with one difference: in a form the pad drives the enemy's actor and Link is carried
under it; here **Link leads and the fairy follows**. Link's own controller is what has the proven walls and floors,
loads dungeon rooms around him, takes loading zones and holds the camera; the fairy's own AI would only wander.

- **Link**: hidden on every game as a formed player's is (our own screen: the form anchor's hide; the others: the Link
  copy parked by `HideFormed` while the fairy copy is live), no hit on his sensors, and the server drops every PvP
  strike or hit from a Villain who is not possessing. Enemies' perception of him is off (as U8; **[game]**, else they
  chase him, harmless since he takes no hit).
- **The fairy actor** (`tools/puppet_pack`, MVP step 3): `CoopSpiritFairy`, the game's own `Obj_Fairy` pack kept to its
  model, animation, effects and sounds. Taken out of its ActorParam, so there is nothing to interact with
  **[game, U13]**:
  - `AttentionSenderRef` (its touch pickup `Item_Touch`, the bottle's aim, looking at it) and `TargetRef`: no
    Z-target, no talk, no pickup;
  - `CaptureRef`, `PouchContentRef`: it cannot be bottled;
  - `SensorHitRef`: no hit either way, no heal;
  - `PhysicsRef`: no body, so no collision with players, weapons or items;
  - `BSARef`, `PerceptionEmitterRef`, `PerceptionReceiverRef`: no AI of its own, unseen by enemies;
  - `ActorGameDataSetting`, `GameLifeConditionRef`: never in the save, never culled by its own rules.

  If the stripped actor cannot be made or will not load, the other players' Navi actor (`Dm_Npc_Navi`, puppet.md
  "Fairy": no AI, nothing to touch) is the stand-in.
- **On every game**: put at the Villain's place (1 m up) each frame, our own from our Link and the others' from the
  sampled place, the same path the enemy forms' copies use: `PLAYER_FORM` with the kind `Obj_Fairy`, no `FORM_MOVES`.
  It has no Foe variant, so PvP has nothing to hit. When the spirit ends by going back to Link (a Hero again) the
  spirit itself says the fairy off (`PLAYER_FORM` off) once: with Enemy forms off nothing else does, and the others
  would keep the Link hidden behind a fairy that is gone (`CoopHvSpirit::FairyOursStep`). Into an enemy, the form's own
  `PLAYER_FORM` takes over.
- **Colour**: the healing fairy has no colour parameter (`ObjFairyParam` holds only its flying heights), so a Villain's
  fairy looks like any other. A colour of its own would need painted texture copies, as the Navi colours are made
  (puppet.md "Fairy"); not built.
- **Look** (host option "Spirit look", human 2026-12-08): **Fairy** (default), the above, or **Navi**: no fairy actor
  is made; the others see the Villain's puppet with its body hidden and its Navi shown in a Villain colour (the dark
  preset), and the Villain sees their own Navi with Link hidden. The games' only **[game, U21]**.
- **The pad**: the stick flies, **X rises, B sinks**, the camera stick, Z-target, the pause buttons and the forms button
  (hop, below). Y, R items and the shield are kept from the game. A is let through only at a ladder, climb or crawl
  prompt, so a spirit never talks, opens, lifts or picks up: a Villain changes no story flag and no item.
- **The spirit yields** (design-hv-villain-world-0143 V1, rows 941 942; `CoopHvSpirit::Yield`): while the game owns
  our Link the spirit takes its hands off. In an event or a menu (a text box, a pickup's text, a shop, the pause menu)
  the whole pad but the forms button goes to the game, so the text closes with A or B. A at a ladder, vine or
  crawlspace prompt starts Link's own climb or crawl: his controller leaves the Free move state, his gravity is 1 and no
  speed of ours is written, and the fairy rides along with hidden Link until he has stood on the ground again for 10
  frames (or 1 s when the climb never started; a void-out ends it at once). Link stays hidden and no-hit throughout.
  The log says "hv spirit: yield on (event_or_menu | act)" and "yield off".
- **Buttons line**: becoming a spirit puts "Spirit: stick flies, X up, B down, A at a ladder or crawlspace, left stick
  press hops to a Hero" in the chat (not again within 30 s). Stairs and ledges do not lift a spirit by themselves: X
  rises.

### The spirit's movement (human decisions 2026-12-08)

The pure rules are built (`lichii/hook/coop_hv_spirit.{h,cpp}`, `tests/lichii/hv_spirit_test.cpp`); the game glue that
feeds them is MVP step 3.

1. **It starts beside a Hero**: on picking Villain with no Hero in our scene, after being thrown out (its enemy died)
   and so also when that happens far from the Heroes. A pick with a Hero in our scene moves nobody: the new spirit stays
   where it stands (Q3 of design-hv-villain-world-0143; a move into another dungeon room loaded it and the room left
   was made again, its enemies back). Each side change logs one "hv side: now ...; moved ...; difficulty count a -> b;
   enemies live n / m" line 2 s after it. It is moved beside the nearest Hero in the same place, else the lowest player number,
   by the path down but not out uses to put a player up beside a teammate (`CoopTeleport::Beside`, which `/teleport`
   uses too). Within 8 m of a Hero already, nothing moves. A move the game refuses (the Hero is in a cutscene or a boss
   fight, or is the other age) is tried again after 2 s. With teleport off for the session the spirit stays where it
   is. Leaving an enemy on purpose does not move it.
2. **Hop**: the forms button (the left stick pressed in, or the right one: Mods > Enemy forms > Forms button) moves the spirit to the next Hero by player number, the order the
   down-but-not-out spectator uses. Downed Heroes and Heroes of the other age are passed over. The host sets the wait
   between hops (3 s; 0 is none).
3. **Flight**: free in all directions, 7 m/s along the camera's ground and 4 m/s up or down. Walls, floors and
   ceilings stay solid, because it is Link's own controller that flies: its gravity scale is 0 (the game's
   `SetGravityScale`, as for a carried player), its controller is in the game's Free move state as under a form (issue
   415: in the ground state the game kept him on the floor and X and B did nothing) and its speed is set each frame,
   X and B as its y **[game, U14]**. Let go, the speed's y is 0 and the height stays. Asking to move (stick, X or B)
   while making less than a quarter of that way for 1.5 s logs one "hv spirit: stuck at" line, sliding along a wall
   included. A load is no end of the spirit: our fairy stays put for the others until it really ends.
   Gravity is the game's again in an enemy, on a ladder or crawl, and as a Hero.
4. **Falls cost nothing**: flying into a void, lava or deep water never takes life from a spirit (its life is put
   back) or a Villain life (the server counts only beaten enemies), and it goes back to a Hero **[game, U11]**.
5. **Through doors, not walls**: a fairy that flies into any door (plain, locked, barred, a shutter, a cleared-room
   door) comes out on its other side. The door does not open, no key is used and no flag or door state changes on any
   game: nothing is asked of the door, our Link is only put 1.8 m past its middle (`CoopBoss::MoveLink`). The room
   beyond loads as for Link, because the game loads rooms around him and that move is the one `/teleport` already
   uses into another dungeon room **[game, U15]**. Crawlspaces and ladders are used as Link uses them.
6. **Boss rooms** (the coordinator's default, for the human to change): a boss door lets a fairy in only while a Hero is
   past it (`BOSS_ROOM`: their intro started or their fight is on, not only near the room), so a Villain never gets
   there first; out of the room it always lets it through. A fairy in a boss room, past its door, with no Hero in it (a
   way in with no door, or the Heroes left) is moved to a Hero. Jabu-Jabu's door makes Barinade by its own event: until
   our game has made it, that door holds, as for the other co-op moves (`CoopBoss::MayMoveIn`). The door is told by
   its place (`CoopHvSpiritGame::BossRoomBehind`).

### Names and the Lens (human decisions 2026-12-08)

Name tags are the game's balloons, drawn over everything: no wall test, so every tag already shows through walls.
- **Villains see Hero names** (on): off, a Villain's screen has no Hero name tags. The minimap's player marks stay.
- **Show Villain names** (After first hit): when a Hero sees who is in an enemy. **Always**: named over it from the
  take, as any player. **After first hit**: once a hit has landed between that Villain and a Hero, either way, until
  the Villain leaves the enemy. **Never**. Until then a Hero sees neither that Villain's tag nor its map mark, except
  while the Hero looks through the Lens of Truth (U17). Spirits are named and Villains see each other either way.
- Both are rules of each game (`CoopHvSide::TagShown`, `MapShown`); the server does not read them, it only says in
  `POSSESS_STATE` that a hit has landed (`revealed`).

### Camera

The form camera as for forms (museum radius per kind, the game's own camera for Link-sized kinds). The spirit has the
game's normal camera, on its hidden Link.

### First kinds

The possessable kinds (`kHvKinds`, coop/protocol heroes_villains.hpp) are the forms kinds whose Foe copy in the pack
swings its attacks (`enemy_forms.py` KINDS, Foe from `make_foe_variant`), but for the mini-bosses: 46 from 0.15.2
(design-hv-villain-world-0143 V3; the Iron Knuckles and the Like Like joined in design-forms-missing-kinds-0152
phase 1, Sharp and Flat in phase 2, the Big Green Bubble and the Bari in phase 3, Dead Hand in phase 4;
`tools/puppet_pack/tests/test_hv_kinds.py` keeps the list in step with KINDS). MVP: five. A Villain touching any other live enemy is told in the chat: "Not taken: <name> (not a
kind a Villain takes)", once per enemy per 5 s.

| Kind | Why | Where to meet it |
|---|---|---|
| **Stalchild** (MVP) | The first form, the most run; endless spawns at night, so a Villain always has a body | Hyrule Field, child, night |
| **Moblin** (MVP) | Big, readable attacks (rush, dodge); both ages | Sacred Forest Meadow (child), Lost Woods |
| Stalfos, Wolfos, Dinolfos (MVP), Iron Knuckles | Already kinds; good duel enemies; the dungeon cases | Stalfos, Wolfos, Dinolfos in the MVP (dungeons on); Iron Knuckles from 0.15.2 |
| White Wolfos, Tektites, Dodongos, Freezard, Torch Slug, Gibdo, ReDead | Already kinds; ReDead and Gibdo grab (design-form-grab) | Phase 3 (0.14.3) |

Hard or not possible now, and why:

- **Deku Scrub, Peahat** and any other kind not in `kHvKinds`: not takeable.
- **Like Like**: in `kHvKinds` from 0.15.2. Its Foe swallows and spits a Hero with its own AttackParam (design-form-grab
  phase 3); a pack whose Like Like AttackParam is not as read keeps the old rule (its Foe swings no attack, the build
  says so).
- **Bosses and mini-bosses**: groups with parts, the boss room move (`BOSS_ROOM`), boss native sync, intros and
  cutscenes, and the dungeon's own flags. Never in the MVP; mini-bosses (two are form kinds) only behind a host
  setting later.
- **Gerudo Thief and any kind whose AI writes the save or starts an event**: left out of the pack already (review-a105-6).

## Rules

### Sides (human answer 4: the host sets the numbers, switching is easy)

- The host turns the mode on (host setting, below). Off: nothing of this runs, the session is plain co-op.
- The host sets how many Villains the session has (the Villains setting); everyone else is a Hero. By default it is
  Automatic: one for every two Heroes (players / 3, at least one). A player leaving puts no Villain out; the number
  is applied at a pick, a change of the host's values and a round's end.
- A player switches side at any time, with one press: the Side row in the Co-op settings page or the Hookshot
  overlay, or the `/side` chat command (`/side`, `/side hero`, `/side villain`). The server decides: a switch to
  Villain past the host's number is refused (banner: "All Villain places are taken"). A switch while possessing
  releases first; a downed Hero switches once revived or respawned.
- **Sides: Players pick / Host assigns** (default Players pick). With Host assigns the server refuses a player's own
  pick (the Side row and `/side`: "The host picks the sides.") and the host puts each player on a side: a row per
  player in Game modes (the last pages) or `/side <name> hero|villain`. The host's picks go past the Villains
  number, and apply in a running round too; sides are otherwise locked while it runs. A downed Hero switches once
  up. New players still join as Heroes. Back on Players pick, the number counts again (in a round, at its end).
- New players join as Heroes. When the host lowers the number, the newest Villains become Heroes.
- Mode off: every Villain is a Hero again, every possession released.
- The automatic difficulty counts the Heroes only: a Villain adds no enemy life, damage or copies.

### Taking, leaving and switching a mob

- **Take**: run into an enemy of a possessable kind (touch reach above). Refused (reason in `POSSESS_STATE`; the
  Villain gets one chat line naming the reason and the wait left, "Not taken: Enemy_Moblin (wait after the last take,
  2.5 s left)", and the log says the reason's number and name) when: not a Villain, the mode is off, cooldown, the enemy is not a possessable kind, is a boss, a
  group member or root, is already possessed, is dead, is in another scene, is more than 4 m away (the server's allowance
  for lag), or the Villain is paused, loading, down or in an event, or is in a boss room whose fight runs (nothing
  there is takeable), or the enemy is within "No takes near a Hero" metres (6) of a Hero
  in its scene (the server measures it), or the enemy is engaged (Ambush protection, below). A refused enemy is not
  asked again for 2 s.
- **Ambush protection** (human decision): the host's rules for how fair a take is.
  - "Ambush protection" off: an engaged enemy may be taken (that refusal never applies).
  - "Counts as engaged": *Noticed any player* (default): it fought (hit, hitting, or its own game says so) within the
    "Fight lock time" (12 s), or a Hero's copy of it targets them. *Chasing a Hero*: it targets a Hero now, or did
    within that time. The server knows both from what the games already send.
  - "Takeover warning" and "Takeover wind-up" are the games': a sound (and a glow) on the enemy when it is taken
    (U19), and the taken enemy holding still before the Villain moves it (U20). They do nothing until the possession
    glue is built.
- **Shielded Heroes** (human 2026-12-08): a Hero who is downed, in a text box, event, menu or load, dead, or less than
  the "Respawn grace" (5 s) back up or alive again takes no Villain's hit (the server drops it), and with "Protect weak
  Heroes" on no enemy within 6 m of them is taken, even with "No takes near a Hero" off.
- **Malice** (host option, human 2026-12-08, "Malice spawns" on): a Villain's meter, held by the server, that pays
  for raising one more enemy beside a live one ("The Malice raise" below). Taking an
  enemy stays free. One raise is 100 points; a Villain holds at most three. A new Villain, and every Villain at a
  round's start, has the "Starting raises" (1). It grows by time (one raise in "A raise by time", 120 s; 0 off), when
  the Villain's enemy dies, in it or within 10 s of being left ("Malice for a loss", 50 %), and for each hit that lands
  on a Hero ("Malice for a hit", 25 %, at most once a second). The Villain's meter and the ask to raise are types 600 and 601.
- Only a calm enemy is taken: Villains set up ahead of the Heroes, not in the middle of a fight. For the game glue:
  an enemy must not notice a Villain's spirit, or it counts as in a fight.
- **Leave**: one press of the forms button (the left stick pressed in, or the right one: Forms button): the enemy is let go at once and the Villain is a
  spirit. Keep it held (half a second) to go to the nearest Hero as one action. The forms' leave rules end it too
  (loading zone, event, door, ladder, crawlspace, talk prompt, deep water, void out). The enemy goes back to its own
  AI where the form stood. The game sends such a leave as reason 14 (forced), which the server always takes; reason 0
  is the Villain's own press only.
- **No leaving to dodge a loss** (human 2026-12-08): the press does nothing for 3 s after a hit on the enemy (the
  server refuses such a leave too and answers `possessed`), and an enemy that dies within 10 s of being left costs the
  Villain the life as if they had been in it.
- **No leash** (human 2026-12-08): a Villain chases the Heroes as far as they like within a scene, which matters most
  in the overworld. A new scene or an event ends the possession, and in a dungeon so does another room (a door, a
  shutter, a crawl: the room's actors unload).
- The player is told twice: a chat line on becoming a Villain, and a row on the Commands page.
- **Switch**: leave, hop if wanted, run into another. A wait before the next take after a leave (default 3 s) and after
  an eject (default 10 s, the "Respawn time" row). Neither holds the hop back.
- **The mob dies**: eject, cooldown, the kill is the Hero's (above).

### Winning and losing (human answers 3, part 2)

The point: Heroes play the game against smarter enemies; Villains win by taking the Heroes out. The host's **Match
type** (key `hv_rounds`) says which of two:

- **Open world** (default): the Heroes play through the game, the Villains try to stop them. No score, no clock.
  - **The Heroes win** by beating the last boss: every player, Villains too, gets one banner, "The Heroes beat the
    game!", once per match. The sign is the one New Game+ uses (`coop_ngplus.cpp`): the last boss's death seen live, or
    the save's played flag going up while the file is played. The server also takes it from the boss's death itself
    (`BOSS_SCENE` outro_start from a game in `FinalBattleField`), so a guest's kill counts at once with the host far
    away. A save that is already finished shows nothing, nor does
    beating the boss again after a reload, nor joining later.
  - **The Villains stop the Heroes** only when the host set a number of Hero respawns: no Hero is up and none has a
    respawn left. Everyone gets the banner "The Villains stopped the Heroes!" with the Game Over. The match stays on:
    the Heroes go on from their save, and the respawns are full again once one of them is up.

  A Hero taken out respawns by down but not out as today (spectate,
  then up beside a teammate); a Villain whose enemy dies is ejected and takes another after the cooldown. Hero
  respawns and Villain lives are unlimited unless the host sets a number; a player past their number spectates
  (Hero: DBNO state 3 with no respawn; Villain: a spirit that cannot take an enemy) until the host turns the mode
  off and on, or a round starts.
- **Rounds** (optional, good for dungeons): the host starts a round (`/round` or the Start round row). Every Hero
  has the Hero respawns, every Villain the Villain lives. A round ends:
  - **Villains win** when no Hero is up and none has a respawn left (all downed or spectating with 0 left);
  - **Heroes win** at the round goal: *Survive* (the round length runs out with a Hero up; default) or *Banish*
    (every Villain has used every life);
  - the length runs out with no Hero up, or under *Banish*: Villains win;
  - the host stops it (`/round stop`) or turns Rounds off, or the last Villain leaves the game: no winner.
  A player whose connection drops keeps their side, lives and respawns for 30 s (their enemy is let go at once) and
  still counts for the round's end; back in that time they play on, else it is a leave. While they are gone they earn
  no Malice, their time outside the round's area stands still, and they are no Hero up when the length runs out.
  A round starts only with a Villain in. While it runs nobody changes sides: a pick, or a lowered number of Villains,
  takes effect when it ends.
  At the end, one banner line to all with the winner; every possession is released, downed and spectating Heroes come
  up beside a Hero (the DBNO respawn path), lives and respawns refill, and the next round waits for the host.
- **Bound to one area** (rounds only, host option, off; human 2026-12-08): the round belongs to the scene the host
  starts it in (a dungeon's boss room is a room of the same scene). A Hero outside it for 30 seconds on end is out of
  the round (it counts as no Hero up, and they cannot return to it); a Villain can take only enemies inside it (the
  refusal is the "event or boss room" one). Villains are not made to stay.
- **Swap sides** (rounds only, host option, off): when a round ends with a winner, the same number of Villain places
  goes to the players who were Villain least recently (never first; ties by player number), so two rounds make two
  halves. A switch asked for during the round is dropped. Not with Sides: Host assigns, and not after a stopped round.
- **Hero rewards** (host options, each on, each its own switch; human 2026-12-08):
  - **Hearts for a banish**: when the enemy a Villain is in dies, Heroes within 20 m of it get 3 hearts back, with the
    game's own heart sound, each in their own game **[game, U22]**.
  - **Round score**: the server counts who beat a Villain's enemy and how often each Hero was taken out, and sends
    `HV_SCORE` after the round's end; the chat shows it under the winner.
  - **Banners and fanfares**: one of the match's settings, set by the host for everyone. In Open world the win
    and the loss go by it: off, they are in the chat's history and not on the banner (`CoopHvSideGame::BannerOff`).
    Not built: a sound of its own, and a banner for a banish and for a round's end **[game, U23]**.
- **Infection** (rounds only, host setting, off by default; human 2026-12-08): a Hero who is taken out joins the
  Villains and starts as a spirit beside the Heroes. Taken out: spectating with no respawn left (a downed Hero with
  none left may still be revived before that); with Hero respawns 0, the downing itself. Villains win when no Hero is
  left; the Heroes win by the round goal as above. The infected take no place from the Villains number, spend the
  Villain lives like any Villain, and are Heroes again when the round ends (one who had asked to be a Villain next
  round stays one). A player who joins mid-round is a Hero. A round does not start with every player a Villain. The
  taken out player's own game gets them up at once (`coop_dbno.h`: a Villain is never down).
- **Down but not out with Villains**: Villains are never counted as "up" (a spirit revives nobody and is no one to
  come up beside). When every Hero is down at once, DBNO's out (state 2, every game's Game Over) is kept in Open world
  only if no Hero has a respawn left: a Hero with one comes back at the entrance after three seconds with nobody up
  (the last Hero up is downed too, not killed), and a Hero with none waits for them, a minute at most. With Hero
  respawns unlimited there is no such Game Over in Open world. In a round, the round ends with Villains winning instead of the Game Over, and
  everyone comes back up (rule in `coop_dbno.h`, a pure change with its test).
- Counting is the server's: it sees each `DBNO_STATE` (a Hero's move to spectating spends a respawn) and each
  `POSSESS_STATE` died (spends a Villain life), and sends `ROUND_STATE` (584).

### Hurting whom

- With the mode on, PvP is on between the two sides: Villain (possessing) to Hero, Hero to possessed Villain.
  The PvP switch does not need to be on: the games run PvP hits while the mode is on (`CoopPvp::HitsOn`), and the
  switch keeps its own value for when the mode goes off. Shields and stuns (a Deku Nut,
  a possessed enemy's scream) work between two players who may hit each other, as with PvP on.
  With the mode on the sides alone decide, PvP switch on or off (`CoopHvSide::PvpFor`, as the server).
- Hero to Hero: off unless the host's friendly fire setting is on (human answer 6). Villain to Villain: never.
- A spirit gives and takes no hit.
- The server enforces it (as it enforces PvP off today): `PVP_STRIKE` (540) and `PVP_HIT` (242) between players of
  the same side (Heroes with friendly fire on excepted), or from or to a spirit, are dropped and counted.
- Heroes downed by a Villain use down but not out as today; a Villain revives nobody.

### Host settings (both menus: Co-op settings rows and the Hookshot overlay)

| Setting | Default | Range |
|---|---|---|
| Heroes vs Villains | off | on / off |
| Villains (how many) | Automatic: 1 per 2 Heroes | Automatic, 1 to 15 |
| Villain lives (enemies a Villain may lose) | unlimited | 1 to 20, unlimited |
| Hero respawns | unlimited (Open world), 3 (Rounds) | 0 to 20, unlimited |
| Bonus life of a possessed enemy (on top of the difficulty's life) | 100 % | 0 to 400 % of the enemy's own max life |
| Hero friendly fire | off | on / off |
| Match type | Open world | Open world / Rounds |
| Round goal | Survive | Survive / Banish |
| Round length | 10 min | 2 to 60 min |
| Infection (in a round, a Hero taken out joins the Villains) | off | on / off |
| Respawn time (the wait after a loss) | 10 s | 0 to 60 s |
| Wait after leaving an enemy | 3 s | 0 to 30 s |
| Wait between hops | 3 s | 0 to 30 s |
| No takes near a Hero | 6 m | 0 (off) to 30 m |
| Ambush protection | on | on / off |
| Fight lock time | 12 s | 0 to 30 s |
| Counts as engaged | Noticed any player | Noticed any player / Chasing a Hero |
| Protect weak Heroes (no take near a downed, talking, away or just-back Hero) | on | on / off |
| Respawn grace | 5 s | 0 to 10 s |
| Takeover warning | Sound | Off / Sound / Sound + glow |
| Takeover wind-up | 0 s | 0 to 3 s |
| Spirit look | Fairy | Fairy / Navi |
| Bound to one area (rounds) | off | on / off |
| Swap sides (rounds) | off | on / off |
| Hearts for a banish | on | on / off |
| Round score | on | on / off |
| Banners and fanfares | on | on / off |
| Malice spawns | on | on / off |
| Starting raises | 1 | 0 to 3 |
| A raise by time | 120 s | 0 (off) to 600 s |
| Malice for a loss | 50 % | 0 to 200 % of a raise |
| Malice for a hit | 25 % | 0 to 100 % of a raise |
| Villains see Hero names (through walls) | on | on / off |
| Show Villain names | After first hit | Always / After first hit / Never |
| Sides | Players pick | Players pick / Host assigns |

A **Preset** row sets all of them but the mode and Sides at once (the menus only, no key of its own; it reads
"Custom" when the values are none of these). **Casual**: the defaults. **Hunt**: bonus life 150 %, respawn time 5 s,
Hero respawns 5, 2 starting raises, a raise every 60 s. **Match**: Match type Rounds (survive, 10 minutes). Villain
lives stay unlimited in all three.

They go as `MOD_SETTINGS` keys under `coop` (`heroes_villains`, `hv_villains`, `hv_villain_lives`,
`hv_hero_respawns`, `hv_bonus_pct`, `hv_friendly_fire`, `hv_rounds`, `hv_round_goal`, `hv_round_min`, `hv_eject_s`,
`hv_leave_s`, `hv_hop_s`, `hv_near_m`, `hv_see_heroes`, `hv_show_names`, `hv_sides` (`pick` / `host`), `hv_infection` (`on` / `off`), `hv_ambush`, `hv_lock_s`,
`hv_engaged` (`noticed` / `chasing`), `hv_protect`, `hv_grace_s`, `hv_warn` (`off` / `sound` / `glow`),
`hv_windup_s`, `hv_malice` (`off`, or `start,seconds,loss%,hit%` in one key: other mods share the list), `hv_more` (comma-separated
words for the newer switches: `navi`, `area`, `swap`, `norefill`, `noscore`,
`nofanfare`); the two counts take the text `unlimited` or a number, so 0 Hero respawns stays "none"; a value out of
range is clamped, one that is not a number keeps the default; parsing in `coop/protocol/heroes_villains.hpp`), the
same path race mode uses, so no message of their own. The
server holds the session's values and resets them when the session empties. A change while a round runs takes effect
at the next round (turning the mode or Rounds off ends it at once). Only the host may change them, and only the
host may start or stop a round. Race mode and Heroes vs Villains are never both on: each menu row is fixed while the
other is on, and the server keeps the mode off in a race.

In the menus (built, `coop_pause_menu.cpp` HvLines, shared by the - menu and Hookshot's overlay): Game rules has a
"Game modes" row (value Off, Race or Heroes vs Villains) that opens one page, Game modes: Race mode and the Heroes vs
Villains toggle. While Heroes vs Villains is on the page has pages of rows, turned by a "Page" row first
(Find a game's; Match type is the first row under it, on page 1; in Open world page 3 and the other Rounds rows are
left out): page 1 Preset, Your side (in a game; every player's own pick, as `/side switch`), Villains, Villain
lives; page 2 Hero respawns, Friendly fire, Bonus life, Respawn time, Wait after leaving, Wait between hops (each in seconds); page 3, with Match type
Rounds only, Round goal, Round length and the host's Start round / Stop round (as `/round start` and `/round stop`); page 4
with rounds on Infection, Bound to one area and Swap sides, then Hearts for a banish, Round score (Rounds only), Banners and fanfares; page 5 Spirit look, the name rows, Takeover warning and Takeover wind-up; page 6 Ambush protection, Fight lock time, Counts as engaged (the two
hidden while it is off), No takes near a Hero, Protect weak Heroes and Respawn grace; page 7 the Malice rows (only "Malice spawns" while it is
off); page 8 Sides, and for a host who assigns them one Hero / Villain row per player,
five a page (more players add pages). So no page passes 7 rows. Race mode moved from Game rules into Game modes (an existing
menu changed: to be agreed in review).

Chat commands (built, `lichii/hook/coop_hv_side.{h,cpp}` the pure part, `coop_hv_side_game.cpp` the network):
`/side` says your side; `/side hero`, `/side villain`, `/side switch` send `SIDE_PICK`; the host's
`/side <name> hero|villain` (or `/side #<number> ...`) sends `SIDE_SET`; `/round` says the round;
the host's `/round start` and `/round stop` send `ROUND_STATE`. The server's `SIDE_STATE` and `ROUND_STATE` come back
as chat lines (your side, another player's change, a refusal's reason, a round's start, its last minute, its end and
winner, a stop). The Commands page lists them. The host's own values are kept in `coop-options.ini` (only the ones that differ from the defaults);
`lichii/hook/coop_hv_mode.{h,cpp}` holds the ones in force (the host's choice while hosting, what the host told a
guest) and adds them to the shared `MOD_SETTINGS` list. A guest sees the host's values, fixed. Split-screen seats do
not take part yet.

### Bosses, cutscenes, dungeons and shared progress

- **Bosses**: never possessed, and while a boss fight runs nothing in that room is takeable. Elsewhere in the dungeon
  the normal rules hold. Entering a boss room releases a possession (game part, not built).
- **Later, not in the first build** (human 2026-12-08): taking over the minions a boss spawns mid-fight, Gohma's larvae
  (`Enemy_Gohma_Larva`) and King Dodongo's babies (`Enemy_BabyDodongo`). A minion is made on one game and shared by a
  made id ([dungeons-boss.md](dungeons-boss.md) "Minions"), and nobody has seen a Villain take such an object yet.
- **Cutscenes and events**: any event on the Villain's game releases the possession (the forms' event rule). A spirit
  watches events as any player.
- **Dungeons**: on (human answer 5); the room waits are kept by "Dungeons and room waits" above.
- **Shared progress** (human answer 2): Villains stay party members of the shared save and change no progress. A
  spirit cannot talk, open, lift or use items (pad rules above), and a form writes nothing to the save (no
  `ActorGameDataSetting`, forms rule). Enemy deaths are real deaths, so kill counters and room clears follow the
  game. The only save change of the mode is `KILL_CREDIT` (already the forms' one), and only on a Hero's game. The
  kill gate of forms is skipped for possession and writes nothing.

## Protocol

Types **580 to 585 and 588 used, 586, 587 and 589 kept** for this mode (free on integrate-0140-v4: 575-579 horse hits, 615 emotes; claimed in this
design, renumber if another branch takes them first). 588 is the round score.

| Type | Name | Channel | Sent by | Body |
|---|---|---|---|---|
| 580 | `SIDE_PICK` | 0 | client | `u8` side (0 Hero, 1 Villain, 2 the other side; others refused). A player's ask (the Side row or `/side`) |
| 581 | `SIDE_STATE` | 0 | server | `u8` count (0 to 16), then per player `u8` player (1 to 16), `u8` side, `u8` reason (0 taken, 1 all Villain places taken, 2 mode off, 3 downed, 4 the host lowered the number, 5 a round runs: at its end, 6 the host assigns the sides, 7 Infection: taken out in a round). Sent to all on each change, and to a player at join. The session's truth |
| 582 | `POSSESS_ASK` | 0 | client | `u8` player field, object id (10 bytes), kind (string 1 to 64, the enemy's actor name), 3 x `f32` the enemy's place (finite), `u16` the enemy's life at the take |
| 583 | `POSSESS_STATE` | 0 | both | `u8` player field (the Villain), object id, `u16` epoch (the object's owner epoch after the take), `u8` state (0 released, 1 possessed, 2 died, 3 refused; others refused), `u8` reason (refused: 1 not a Villain, 2 mode off, 3 cooldown, 4 kind, 5 boss or group, 6 taken, 7 dead or gone, 8 range, 9 event or boss room, 10 too far from the take place (release), 11 no Villain life left; else 0), `u8` killer (died: the Hero, 1 to 16; else 0), `u16` cooldown left in tenths. From the server to all on take and refusal (refusal to the asker only); from the owner's game on release and death, relayed to all |
| 584 | `ROUND_STATE` | 0 | both | `u8` state (0 none, 1 running, 2 ended; from a client: 1 start, 0 stop, the host only, others refused), `u8` winner (0 none, 1 Heroes, 2 Villains), `u8` goal (0 Survive, 1 Banish), `u16` seconds left (0 to 3600), `u8` count (0 to 16), then per player `u8` player (1 to 16), `u8` left (Hero respawns or Villain lives; 255 unlimited). From the server to all on start, on each count change, at the end and every 10 s while running; to a player at join |
| 585 | `SIDE_SET` | 0 | client | `u8` player (1 to 16, whom), `u8` side (0, 1, 2 the other). From the host while the host assigns; else dropped |
| 588 | `HV_SCORE` | 0 | server | `u8` count (0 to 16), then per player `u8` player (each once), `u8` banished, `u8` taken out. To all after a round's end |

Owner-authoritative: the server decides sides, the take (rules, the owner lock) and the PvP filter. The Villain's game
(the enemy's owner) decides release and death and the form's life, as it decides its enemy today; every other game
only hides or shows its copy from `POSSESS_STATE` and shows the Foe from `PLAYER_FORM`.

Server state per session: side per player, the possession per Villain (object id, epoch, since), cooldown end per
Villain, the round (state, goal, end time, each player's count left); dropped on leave (a Villain leaving: the object goes back to the normal owner rules, its hidden copies shown
again on `POSSESS_STATE` released sent by the server for the leaver).

**Version**: protocol 24 (22 is part_orders', 23 PR #363's difficulty). An older game would skip 580-585 and 588 and so keep showing, and fighting, the hidden
enemy while the Villain's form attacks it; and an older server would not filter PvP by side. Both must refuse each
other at `HELLO`. (Released since
0.14.1, in protocol 25.)

## UI (the game's own only)

| Piece | Game pane / texture / sound |
|---|---|
| Side pick | The `/side` chat command (chat box, as `/teleport`), and a Choice row "Side: Hero / Villain" on the co-op settings page (`CoopMenu_00` rows, the game's `Pa_Button_` / `Pa_List_` parts as the PvP row) and the same row in the Hookshot overlay. The game's move and decide sounds |
| Host settings | Game rules > Game modes: Toggle and Choice rows (`CoopMenu_00` rows, the game's `Pa_Button_` / `Pa_List_` parts as the PvP row), both menus |
| Mob take | Nothing on screen: the spirit flies into the enemy; a refusal is one line on the banner `SimpleInfo_00` (`W_Bg_00`, `T_Text_00`) |
| Possessed / ejected / released, side changes | One banner line each (`SimpleInfo_00`) |
| HUD marker: who is a Villain | Later: the player block of the co-op HUD (protocol 251's HUD) shows the side as text in its name line; no new texture. MVP: the banner at each side change |
| The form's life | The game's heart gauge as forms show it (`coop_life_gauge.h` FormGauge) |

## MVP (phase 2 of this work)

The smallest playable slice (human answers 2026-12-08): host setting on/off, the host's number of Villains, Stalchild
and Moblin plus the dungeon kinds that already have a form and a Foe (Stalfos, Wolfos, Dinolfos), overworld and
dungeons, touch to possess, the Villain variant (one team with the real enemies), Open world and the optional rounds,
every host option above (Villain lives, Hero respawns, bonus life, friendly fire, round goal and length).

0. **Probe run** (one module-only kit, one game, solo, behind `LICHII_COOP_HV_PROBE=1`; the human runs it): settles
   U1 to U5 and U7 below (U8 needs the Villain variant in the pack: checked with the MVP). Nothing else is built
   on a guess. Code: `lichii/hook/coop_hv_probe.{h,cpp}` (log lines `coop: hv probe:`), touch rules in
   `coop_heroes_villains.h`. The take runs into a live Stalchild, Moblin, Stalfos, Wolfos or Dinolfos for 0.2 s;
   the form starts at Link's place (a touch away). `LICHII_COOP_HV_PROBE=kill` kills the enemy on every release,
   so U4 and U7 are seen without a second player.
1. **Protocol and server** (`server/heroes_villains.{hpp,cpp}`, glue in `server/session.cpp`): types 580-585 and 588, protocol 24, the settings from `MOD_SETTINGS`, side pick and the host's
   number, the possess rules and owner lock, the side filter on 540 and 242, leave handling.
   Tests: `tests/protocol/codec_test.cpp` (each message round trip and every refused field),
   `tests/server/heroes_villains_test.cpp` and the last case of `tests/server/session_test.cpp` (the number, mode off resets sides, every refusal reason, the
   lock keeps the owner against the chase / hit / distance rules, release ends the lock, a leaver's possession is
   released, strikes dropped same side / spirit, kept with friendly fire on).
2. **Hook pure rules** (`lichii/hook/coop_heroes_villains.h`): touch reach and its 0.2 s, eligibility of a target,
   the spirit's pad filter by do action, release triggers (a change of place), life hand-over with the bonus (enemy life to form,
   form life back, bonus spent first), eject and its credit, cooldowns, `/side` parsing.
   Test: `tests/lichii/heroes_villains_test.cpp`. The spirit's movement is in `coop_hv_spirit.{h,cpp}`.
3. **Game glue** (`coop_heroes_villains_game.cpp`, and `CoopSpiritFairy` in the pack): the spirit fairy (Link hidden
   and flown, no hit, pad, doors; the fairy on every game), the take (form at the
   enemy's place, hide the real enemy and carry it with the form), copies hidden from `POSSESS_STATE`, release, death.
   Built (2026-12-08): a Villain's touch (the probe's 0.2 s rule) sends `POSSESS_ASK` with the enemy's object id;
   on "possessed" the enemy gets brain verb 62 and `CoopEnemyFormsGame::StartFor(kind, villain, at)` makes
   `CoopFormVillain_<X>` at the enemy's place; the hidden enemy is carried with the form. The form's end puts it at
   the form's place with its old verb and sends "released"; the form's death kills it there through the game's hit
   path and sends "died" with the last player who struck the form within 5 s (`CoopHvGame::NoteFormHit`). A release
   the server turns down (a hit just before it) is sent again each second. Every other game sets brain verb 62 on
   its copy of that object id while it is possessed and its old verb after. The form's Life is
   the enemy's plus Bonus life, never the Villain's hearts, and what is left of the enemy's own goes back to it at a
   release (`coop_hv_life.h`, log "hv life:"). Pure part: `coop_hv_possess.h`, test `tests/lichii/hv_possess_test.cpp`.
   The pack: `tools/puppet_pack/enemy_forms.py` (`make_villain_variant`) and `spirit_fairy.py`.
4. **Rounds**: `ROUND_STATE` in the server (counts from `DBNO_STATE` and `POSSESS_STATE`, the goal, the length), the
   DBNO rule change, `/round`. Tests: in the session test (each way a round ends, counts, refill) and
   `tests/lichii/dbno_test.cpp` (Villains not up; a round's all-down is no Game Over).
5. **UI**: the side row and host rows in both menus, `/side` and `/round` on the Commands page, banner lines.
6. Docs: this file (from design to built), protocol.md (580-585 and 588, version 23), sync-coverage.md (possessed enemies),
   play-online.md (the mode), known-issues.md.

**Check in game** (MVP, two games, both child, Hyrule Field at night):

1. Host turns the mode on; B picks Villain (Side row); both see a fairy where B was, and no Link.
2. B flies near a Stalchild without touching it, and A swings, shoots and uses an empty bottle on the fairy and holds
   Z at it: no hit, no catch, no target, no heal.
3. B runs into a Stalchild: B is the Stalchild; on A the Stalchild stands where it was and moves as B moves it; only
   one Stalchild there on both screens.
4. B's swing hits A: A's hearts drop, flinch, A's shield blocks it from the front.
5. A kills B's Stalchild (it takes more hits than a plain one: the bonus): it dies on both screens, drops as a
   Stalchild does; B is a spirit again; B cannot take a new one for 10 s (banner).
6. B takes another, then leaves with one press of the left stick: the Stalchild walks on by itself on both screens.
7. `/side` on B: B is a Hero again, sees and is seen as Link.
8. Dungeon: in a room whose bars wait on its Stalfos (Forest Temple, adult) B takes the last Stalfos, A kills it: the bars open on
   both screens.
9. One team: B takes a Stalchild next to two others: they keep going for A, never for B.
10. Rounds on, Hero respawns 1, length 2 min: A is taken out twice: the banner says the Villains won; A comes back
    up; the next `/round` starts with the counts full.
11. Desync case (the rule exception): a third game C joins while B possesses and a round runs: C sees the
    Stalchild, not B's Link, and the round's time left.
12. Away: A opens a text box (reads a sign) next to B's Stalchild: B's swing does not hurt A and B cannot take an
    enemy within 6 m of A. This shows that a text box sets the status bit the server reads (`in_cutscene`).
13. U4, death and drops: in step 5, watch the Stalchild B possessed: its whole death animation plays where B's form
    fell (not where B took it), it drops what a Stalchild drops, on both screens, once. B's log has `coop: hv: died:`
    with `killer P1`.
14. U7, shut while hidden: Forest Temple, adult, a room whose bars wait on its enemies; kill all but the last
    Stalfos; B takes it: the bars stay shut while it is hidden (on both screens); A kills B's form: the bars open.
15. U8, one team: B takes a Stalchild next to two others for 30 s: the two never turn on B's form, and A's sword
    still hurts B's form (its life drops on B's screen).
16. U13, the fairy: B picks Villain on Hyrule Field: on both screens a fairy shows where B is, stays at B's place,
    and moves on A's screen when B flies; no plain Link of B on either screen.
17. U14 and U15, flight: B as a spirit: the stick flies along the camera, X rises, B sinks, B does not fall; Y, R,
    items and the shield do nothing; A acts only where Link would crawl or climb. Back to Hero: B falls again.
18. U13 hop: B presses the left stick: B appears beside A; a second press within the host's hop wait
    moves nobody and prints `Hop: wait N s`; with no Hero to go to, `Hop: no Hero to go to right now`.
19. U12 doors: B flies into a closed `Obj_Door*` or a shutter: B is on the other side (log `coop: hv spirit:`).
20. Spirit code: `lichii/hook/coop_hv_spirit_game.{h,cpp}` (pad filter, flight, hop, doors, the fairy copy 1 m up;
    test `tests/lichii/hv_spirit_test.cpp`). A boss door that holds says
    `coop: hv spirit: boss door: held (no Hero past it)`, at most once in 5 s.

### The Malice raise

Built (design-hv-open-options-0152 M1 and M2, 0.15.2), not yet run in a game. Code: `lichii/hook/coop_hv_raise.h` (the
model, the spot, the ask, the made list; test `tests/lichii/hv_raise_test.cpp`), `coop_heroes_villains_game.cpp`
(`AskRaise`, `OnRaiseWalk`), `coop_objects.cpp` (`PlanRaised`). Log lines: `coop: hv: hv raise: ...`.

- **Ask**: Y as a spirit, or `/raise`. The model is the nearest living shared enemy of a kind a Villain takes, within 6 m
  of the spirit, that no other Villain is in. The new one rises 1.5 m from it toward the spirit, at the model's height,
  so its kind is loaded and the floor is one the game stands that kind on. Not a model: the Skullwalltula (on a wall)
  and the Poe sisters (each is a step of the temple's puzzle).
- **Server rules** (as a take): a Villain, the mode and "Malice spawns" on, 100 points, not in a boss room whose fight
  runs, inside the area of an area-bound round, no Hero within "No takes near a Hero" of the place.
- **Messages** (600 to 604 kept; bodies in [protocol.md](protocol.md)): 600 `MALICE_STATE`, server to the Villain, the
  points and the answer. 601 `RAISE_ASK`, client, kind and place (at most 8 m from the asker, one a second); the points
  drop only when the server allows the raise. An answer after 3 s, or in another scene, makes nothing; an enemy the game
  has not made in 4 s is given up (the points stay spent).
- **Made** by the Villain's game with the game's own create, as Difficulty's extra enemies, and shared as its made object;
  the others make their copy. Its id has bit 41 set (`Sync::kRaisedBit`), so no game takes it for the twin of a spawn of
  its own (row 348). It is a plain enemy then: its own AI, drops and kill count, any owner.
- **Not taken as it rises**: the spirit has to leave it once and fly into it again.
- **Writes no save of its own**: it has no placement. A room's `Obj_EnemyCounter` counts its own linked placements only, so
  a shut door should not wait for it (read from the game's data for the extras; not seen with a raise).

## Design only (not built)

### Round options

Both asked for are built, as host options (see "Winning and losing"):

- **Swap sides** each round: `hv_more` word `swap`, the "Swap sides" row.
- **Infection** (a downed Hero becomes a Villain, the last Hero up wins): `hv_infection`, the "Infection" row. A Hero
  joins the Villains once taken out for good (with Hero respawns 0, at the downing). With the Survive goal the Heroes
  left at the end win; the mode names no single winner. A "last Hero standing" winner would be one more `HV_SCORE`
  field, not asked for yet.

### Invasion (a later phase)

In plain co-op (the mode off), a Villain place opens now and then.

- Host options: **Invasions** (off), **How often** (every 15 minutes on average, 5 to 60), **How long** (5 minutes).
- The server opens the place and says so to all. The first player to ask for Villain (the Side row or `/side villain`)
  takes it; nobody is made to. Not during a race, a boss fight or an event, and not with fewer than 2 players.
- The invader plays by this design's Villain rules with one Villain life; everyone else is a Hero, and only the
  invader and the Heroes can hurt each other. Shared progress is untouched.
- It ends when the time runs out, the life is used or the invader leaves; they are a Hero again where they were.
- Needs no probe of its own: it is the mode switched on for one player. It does need two `SideReason` values (open,
  closed): releases already have this protocol, so they need a new protocol number.

### Dungeon-entrance spawn

When a Villain is a spirit, or has just been ejected, in a dungeon, they may instead pick a mob from a list and start
as it at the dungeon's entrance. Host option "Entrance spawn" (off). The usual wait after a loss applies.

- **Penalty**: they walk from the start. No hop applies to a spawned mob (leaving it ends it).
- **Room changes**: the mob is made again at the Villain's place on each room change, with its health kept. (A taken
  enemy is let go at a door; a spawned one is not.)
- **Doors**: it passes only doors the Heroes have already opened, never a locked one, and uses no key.
- **Clears**: it never counts toward a room's "defeat all enemies" wait, and it saves and drops nothing (as the
  Difficulty's extras).
- **Finding the Heroes**: the minimap's player markers, which are already there.
- **Loading**: a kind needs its object loaded in that scene. Own kinds have it; an extra may not (U25), and one that
  does not is left off the list.

The list is the dungeon's own enemies that have a form and a Foe, plus one or two extras with its theme. Proposed
(own enemies from the original game, to be checked against what each scene loads):

| Dungeon | Own enemies | Extras |
|---|---|---|
| Inside the Deku Tree | Deku Baba, Deku Scrub, Skulltula, Gohma larva | Stalchild, Mad Scrub |
| Dodongo's Cavern | Dodongo, baby Dodongo, Lizalfos, Keese, Beamos, Armos | Dinolfos |
| Inside Jabu-Jabu's Belly | Biri, Bari, Shabom, Stinger, Tailpasaran, Octorok | Like Like |
| Forest Temple | Stalfos, Skulltula, Green Bubble, Deku Baba, Floormaster | Wolfos, Moblin |
| Fire Temple | Torch Slug, Fire Keese, Like Like | Dinolfos, Lizalfos |
| Water Temple | Blue Tektite, Shell Blade, Spike, Stinger, Like Like | Lizalfos |
| Shadow Temple | ReDead, Gibdo, Stalfos, Keese, Floormaster, Like Like | Stalchild |
| Spirit Temple | Lizalfos, Anubis, Armos, Beamos, Iron Knuckle, Like Like | Stalfos, Dinolfos |
| Bottom of the Well | ReDead, Gibdo, Floormaster, Keese, Green Bubble | Stalchild |
| Ice Cavern | White Wolfos, Freezard, Ice Keese | Stalfos |
| Gerudo Training Ground | Stalfos, Dinolfos, White Wolfos, Like Like, Beamos | Moblin |
| Inside Ganon's Castle | Stalfos, Dinolfos, Keese, Like Like, Armos, Beamos | Moblin, Wolfos |

## Later phases

| Phase | What | Check in game |
|---|---|---|
| 3 | More kinds (all form kinds with a Foe), side and counts on the HUD player block | Each kind once |
| 4 | Turret driver (Deku Baba, Octorok, Deku Scrub), flying kinds after forms phase 4, mini-bosses behind a setting | Each kind once |

## UNKNOWNs (game runs only; the probe settles U1-U5, U7 and U8)

- **U1**: setting a placed enemy's brain verb to its event/hidden one hides it and stops its AI asking moves, with no
  fault; and giving the old verb back resumes it.
- **U2**: the hidden enemy's attack sensors give no hit (else the fallback bits, and their effect on attack sensors).
- **U3**: a form made at a place other than Link's (the anchor jumps there) starts and is driven as today.
- **U4**: an enemy shown and taken to life 0 by our game's hit path in the same frame runs its whole death (drops,
  kill counter).
- **U5**: a hidden enemy stays loaded while its form is far from where it was taken (see U10).
- **U6**: real enemies attacking the possessed form (it has the player's affiliation): fun or a problem (owner call).
- **U7**: a dungeon room's "defeat all enemies" wait keeps waiting while its last enemy is hidden, and opens on its
  death through U4's path.
- **U8**: the Villain variant (the enemy's affiliation) is ignored by real enemies and still takes a Hero's PvP
  strike; and the anchored Link with its perception emitter off draws no enemy.
- **U9**: later (boss minions are not in the first build): a Villain can take one on every screen.
- **U10**: the carried enemy is not culled or despawned far from its home (a Stalchild far from Link or at daybreak, an
  enemy that walks back home), moving it hidden does not upset its AI when it is handed back, and it stays where the
  form left it (the default; if it runs home or breaks, it goes home instead).
- **U11**: a spirit's fall or void-out: the life written back holds, the game puts Link on solid ground before the move
  to a Hero, and a spirit with little life left never gets a Game Over.
- **U12**: which actors are the doors (candidates `Obj_Door_*`, `Obj_SwitchShutter_*`): the fairy's door pass finds
  a plain, a locked, a barred and a boss door by name and takes its middle and facing from the actor; a boss door is
  told by its place (`CoopLiveEvents::BossDoors`).
- **U13**: the stripped `Obj_Fairy` actor loads and shows, stays where it is put, and moves on the other games; nothing
  can hit, target, catch, bottle or talk to it, it gives no heal and it pushes nobody.
- **U14**: flight: with gravity scale 0 and its speed set each frame, Link rises, sinks and flies, and walls, floors and
  ceilings still hold him (the one speed set tried on a thrown player never flew it, so this may need another call);
  no fall damage or odd camera after it.
- **U15**: a door pass loads the room beyond (floor and walls there, nothing to fall through) and the door stays shut
  and locked for the Heroes, with the same small keys.
- **U17**: our Lens of Truth, read from the sounds the game starts on our Link (`GlassTruth_On`, `_MP_On`, the `_Off`
  ones): which play when it is put on, taken off, when magic runs out and on a load; the log must show on and off in step
  with the screen.
- **U18**: a Villain's name tag sits over the possessed enemy on a Hero's screen; with "Show Villain names" on Never it and
  the map mark are gone, and come back with the Lens.
- **U19**: which of the game's own sounds fits "an enemy was taken", and which of its effects reads as a glow, and
  starting each on another game's enemy actor (the sound and effect calls puppets already use).
- **U20**: a taken enemy can be held still for the wind-up (its AI and animation) and let go again, in the Villain's
  game and on the others.
- **U21**: the Navi look: a puppet's body can be hidden while its Navi stays shown in the Villain colour, and Navi
  follows a flying, hidden Link closely enough to read as the spirit, on the others and on the Villain's own screen.
- **U22**: giving a Hero hearts from the module (the game's own heart gain, as a picked-up heart does), and which of
  the game's sounds goes with it.
- **U23**: the game's own banner (`SimpleInfo_00`, the form unlock notice's feed) for a banish and a round's end, and a
  fanfare that does not stop the area's music for long.
- **U24**: the Malice raise: the module makes an enemy of a kind already placed in the room, the other games make it
  from the made id, it saves nothing, and the room's "defeat all enemies" wait does not see it.
- **U25**: entrance spawn: which of the extras' objects each dungeon scene has loaded, and making a mob at the entrance
  and again at the Villain's place after a room change.
- **U26**: reading from the module whether a door has been opened (and is not locked), so a spawned mob passes just
  those.

## Human answers (2026-12-08)

1. Spirit: an unseen spirit that runs into a mob to take it over (touch to possess, not a menu pick).
2. Villains stay in the shared save and cannot change progress.
3. Free play.
4. The host sets how many Villains; players switch side easily at any time.
5. Dungeons on from the start; the room-clear case is solved in the MVP.
6. Hero friendly fire off by default, host toggle.
7. No: real enemies do not attack a possessed enemy; they fight beside it against the Heroes ("One team").
8. The enemy's own life plus a host-set bonus life.
9. Yes: the kill counts for the Hero who landed it.
10. Purpose: Heroes fight smarter enemies while they play; Villains win by taking the Heroes out.
11. An optional round mode (good for dungeons) next to Open world (first called free play); host options for Villain lives, Hero respawns,
    the number of Villains, friendly fire, bonus life, rounds on/off with goal and length.
12. The spirit is a fairy and flies (it replaces the unseen spirit of answer 1).
13. The fairy passes through doors, not walls, without opening or unlocking them.
14. Villain fairies are seen by every player and cannot be hit, targeted, caught or interacted with.
15. No takeover within a few metres of a Hero (6 m, a host setting) or in a Hero's sight. Later the same day the sight part
    was replaced: no takeover of an enemy that is in a fight or has noticed a player.
16. The Lens of Truth shows possessed mobs.
17. Villains see Heroes' name tags through walls (a host setting, on).
18. "Show Villain names": a host setting: Always, After first hit (the default) or Never.
